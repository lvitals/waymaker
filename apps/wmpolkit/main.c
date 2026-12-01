/*
 * wmpolkit -- the authentication agent of Waymaker's session, on libwings
 *
 * When a program asks for something only an administrator may do (pkexec,
 * a new account in WPrefs, a printer, a disk...), polkit asks the agent of
 * the session to have someone authenticate: this program. It registers on
 * the system bus for the session it runs in (its logind session) and
 * answers BeginAuthentication with a panel: what is asked and by whom, who
 * authenticates (one of the identities polkit accepts: the person, else an
 * administrator), the password. The password itself is never checked here:
 * polkit's own helper does it (PAM, as root) and tells polkit; the agent
 * only passes the conversation between the panel and the helper:
 *
 *   /run/polkit/agent-helper.socket (polkit 126 and later, socket
 *   activated): "USER\nCOOKIE\n" written to it; else the helper run
 *   (polkit-agent-helper-1 USER) with "COOKIE\n" on its input. It answers
 *   in lines: "PAM_PROMPT_ECHO_OFF text", "PAM_PROMPT_ECHO_ON text",
 *   "PAM_ERROR_MSG text", "PAM_TEXT_INFO text" (the text C-escaped),
 *   "SUCCESS", "FAILURE"; an answer is a line of its own.
 *
 * A wrong password says so and asks again; Cancel, or polkit cancelling
 * (CancelAuthentication), ends it. Polkit may ask again while one is going
 * on (two programs at once): the new one waits its turn, the one being
 * answered is never cancelled for it. The panel has libwings'
 * accessibility and its zoom; the screen keyboard is the session's own,
 * coming with the focus in the field.
 *
 *   wmpolkit     run in the session (autostart), until the session ends
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include <WINGs/WINGs.h>
#include <WINGs/WAccessibility.h>
#include <WINGs/WAccounts.h>

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define AUTHORITY "org.freedesktop.PolicyKit1"
#define AUTHORITY_PATH "/org/freedesktop/PolicyKit1/Authority"
#define AUTHORITY_IFACE "org.freedesktop.PolicyKit1.Authority"
#define AGENT_IFACE "org.freedesktop.PolicyKit1.AuthenticationAgent"
#define AGENT_PATH "/org/waymaker/PolicyKit1/AuthenticationAgent"
#define ERROR_CANCELLED "org.freedesktop.PolicyKit1.Error.Cancelled"
#define ERROR_FAILED "org.freedesktop.PolicyKit1.Error.Failed"
#define LOGIN1 "org.freedesktop.login1"
#define LOGIN1_PATH "/org/freedesktop/login1"
#define HELPER_SOCKET "/run/polkit/agent-helper.socket"
#define HELPER_PATHS { "/usr/lib/polkit-1/polkit-agent-helper-1", "/usr/libexec/polkit-agent-helper-1", \
		       "/usr/local/lib/polkit-1/polkit-agent-helper-1", "/usr/local/libexec/polkit-agent-helper-1" }
#define PROMPT_OFF "PAM_PROMPT_ECHO_OFF "
#define PROMPT_ON "PAM_PROMPT_ECHO_ON "
#define ERROR_MSG "PAM_ERROR_MSG "
#define TEXT_INFO "PAM_TEXT_INFO "
#define MAX_LINE 4096
#define MAX_IDENTITIES 32
#define MAX_WAITING 16	/* authentications waiting their turn */
#define WHO_PICTURE_SIZE 40	/* the picture of who authenticates */
#define PANEL_LETTERS 46	/* the panel's width, in letters: the message wraps at it */
#define INFO_SCALE_NUM 5	/* the error said 5/4 of the text's size, bold */
#define INFO_SCALE_DEN 4
#define ERROR_RED 0xc000, 0x1800, 0x1800
#define ROOT_UID 0

extern const WMCatalog WMPolkitCatalogs[];

typedef struct {
	char *name;
	long uid;
} Identity;

static struct {
	WMScreen *scr;
	WMDBus *bus;
	/* the authentication going on (polkit asks one at a time per agent) */
	WMDBusMessage *call;
	char *cookie;
	WMDBusMessage *waiting[MAX_WAITING];	/* BeginAuthentication asked meanwhile, oldest first */
	int nwaiting;
	Identity ids[MAX_IDENTITIES];
	int nids;
	int helperIn, helperOut;	/* to and from the helper (one socket: the same) */
	pid_t helper;
	WMHandlerID helperInput;
	char line[MAX_LINE];
	size_t lineLen;
	Bool asking;	/* a prompt waits for the field */
	Bool failed;	/* the last attempt was refused */
	/* the panel */
	WMWindow *win;
	WMBox *box;
	WMLabel *message, *prompt, *info;
	WMPopUpButton *who;	/* who authenticates, when polkit accepts more than one */
	WMLabel *whoPicture, *whoCaption, *whoName;	/* always shown: who it is */
	WMTextField *field;
	WMButton *ok, *cancel;
	WMFont *infoFont;
	WMColor *errorColor;
} a = { .helperIn = -1, .helperOut = -1 };

static void endHelper(void);
static void startHelper(void);
static void nextWaiting(void);
static void makePanel(void);

/* --- the helper's lines ---------------------------------------------------------- */

/* the C escapes undone (\n \t \\ \" \ooo), in place */
static void unescape(char *s)
{
	char *d = s;

	while (*s) {
		if (*s != '\\' || s[1] == 0) {
			*d++ = *s++;
			continue;
		}
		s++;
		if (*s >= '0' && *s <= '7') {
			int v = 0, k;

			for (k = 0; k < 3 && *s >= '0' && *s <= '7'; k++)
				v = v * 8 + (*s++ - '0');
			*d++ = (char)v;
			continue;
		}
		switch (*s) {
		case 'n':
			*d++ = '\n';
			break;
		case 't':
			*d++ = '\t';
			break;
		case 'r':
			*d++ = '\r';
			break;
		case 'b':
			*d++ = '\b';
			break;
		case 'f':
			*d++ = '\f';
			break;
		default:
			*d++ = *s;
			break;
		}
		s++;
	}
	*d = 0;
}

static void wipe(char *s, size_t n)
{
	volatile char *p = s;

	while (n-- > 0)
		*p++ = 0;
}

/*
 * The panel made anew for each authentication and destroyed after it: a
 * new window each time, at the size of what it shows (not as large as it
 * was made the last time, nor maximized); destroyed once the event that
 * ended it (a button of the panel itself) is over.
 */
static void destroyPanel(void *data)
{
	WMWindow *win = data;

	WMDestroyWidget(win);
}

static void closePanel(void)
{
	if (a.win == NULL)
		return;
	WMSetTextFieldText(a.field, "");
	WMUnmapWidget(a.win);
	WMAddIdleHandler(destroyPanel, a.win);
	a.win = NULL;
	a.box = NULL;
	a.message = a.prompt = a.info = NULL;
	a.who = NULL;
	a.whoPicture = a.whoCaption = a.whoName = NULL;
	a.field = NULL;
	a.ok = a.cancel = NULL;
	WMReleaseFont(a.infoFont);
	WMReleaseColor(a.errorColor);
	a.infoFont = NULL;
	a.errorColor = NULL;
}

static void finish(Bool success, const char *error)
{
	endHelper();
	if (a.call) {
		if (success)
			WMDBusReply(a.bus, a.call, "", NULL);
		else
			WMDBusReplyError(a.bus, a.call, error ? error : ERROR_CANCELLED,
					 error ? _("The authentication failed.") : _("The authentication was cancelled."));
		WMDBusFreeMessage(a.call);
		a.call = NULL;
	}
	wfree(a.cookie);
	a.cookie = NULL;
	closePanel();
	nextWaiting();
}

static void setInfo(const char *text, Bool error)
{
	if (a.win == NULL)
		return;
	WMSetLabelText(a.info, text);
	WMSetLabelTextColor(a.info, error ? a.errorColor : WMTextColor(a.scr));
	/* shown only with something to say: no empty line under the field */
	if (text && *text)
		WMMapWidget(a.info);
	else
		WMUnmapWidget(a.info);
	WMRelayoutWindow(a.win);
	if (WMGetScreenReader(a.scr) && text && *text)
		WMSpeak(text, False);
}

static void helperLine(char *line)
{
	unescape(line);
	if (strncmp(line, PROMPT_OFF, strlen(PROMPT_OFF)) == 0 || strncmp(line, PROMPT_ON, strlen(PROMPT_ON)) == 0) {
		Bool secret = strncmp(line, PROMPT_OFF, strlen(PROMPT_OFF)) == 0;
		const char *text = line + strlen(secret ? PROMPT_OFF : PROMPT_ON);

		WMSetLabelText(a.prompt, text);
		WMSetTextFieldSecure(a.field, secret);
		WMSetTextFieldEditable(a.field, True);
		WMSetButtonEnabled(a.ok, True);
		WMSetWidgetAccessibleName(a.field, text);
		a.asking = True;
		WMSetFocusToWidget(a.field);
		WMRelayoutWindow(a.win);
	} else if (strncmp(line, ERROR_MSG, strlen(ERROR_MSG)) == 0) {
		setInfo(line + strlen(ERROR_MSG), True);
	} else if (strncmp(line, TEXT_INFO, strlen(TEXT_INFO)) == 0) {
		setInfo(line + strlen(TEXT_INFO), False);
	} else if (strncmp(line, "SUCCESS", strlen("SUCCESS")) == 0) {
		finish(True, NULL);
	} else if (strncmp(line, "FAILURE", strlen("FAILURE")) == 0) {
		/* refused: said, and asked again */
		endHelper();
		a.failed = True;
		setInfo(_("Sorry, that didn\xe2\x80\x99t work. Please try again."), True);
		WMBell(a.scr);
		startHelper();
	} else {
		endHelper();
		finish(False, ERROR_FAILED);
	}
}

static void readHelper(int fd, int mask, void *data)
{
	char buf[MAX_LINE];
	ssize_t n;
	size_t i;

	(void)mask;
	(void)data;
	n = read(fd, buf, sizeof(buf));
	if (n <= 0) {
		/* it ended without a word: as a refusal */
		if (a.call) {
			endHelper();
			setInfo(_("The authentication could not be done."), True);
		}
		return;
	}
	for (i = 0; i < (size_t)n; i++) {
		if (buf[i] == '\n') {
			a.line[a.lineLen] = 0;
			a.lineLen = 0;
			helperLine(a.line);
			if (a.helperOut < 0)
				break;	/* ended by that line */
		} else if (a.lineLen + 1 < sizeof(a.line)) {
			a.line[a.lineLen++] = buf[i];
		}
	}
	wipe(buf, sizeof(buf));
}

static const char *chosenUser(void)
{
	int i = WMGetPopUpButtonSelectedItem(a.who);

	return i >= 0 && i < a.nids ? a.ids[i].name : NULL;
}

static int writeAll(int fd, const char *s, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, s, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		s += w;
		n -= (size_t)w;
	}
	return 0;
}

/* the helper started for the person chosen: through polkit's socket, else run */
static void startHelper(void)
{
	static const char *const paths[] = HELPER_PATHS;
	const char *user = chosenUser();
	struct sockaddr_un addr;
	int fd;
	size_t i;

	endHelper();
	a.asking = False;
	WMSetTextFieldEditable(a.field, False);
	WMSetButtonEnabled(a.ok, False);
	if (user == NULL || a.cookie == NULL)
		return;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", HELPER_SOCKET);
	if (fd >= 0 && access(HELPER_SOCKET, F_OK) == 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		if (writeAll(fd, user, strlen(user)) == 0 && writeAll(fd, "\n", 1) == 0 &&
		    writeAll(fd, a.cookie, strlen(a.cookie)) == 0 && writeAll(fd, "\n", 1) == 0) {
			a.helperIn = a.helperOut = fd;
			a.helperInput = WMAddInputHandler(fd, WIReadMask, readHelper, NULL);
			return;
		}
	}
	if (fd >= 0)
		close(fd);
	/* the setuid helper of older polkits */
	for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		int in[2], out[2];

		if (access(paths[i], X_OK) != 0)
			continue;
		if (pipe(in) != 0)
			break;
		if (pipe(out) != 0) {
			close(in[0]);
			close(in[1]);
			break;
		}
		a.helper = fork();
		if (a.helper == 0) {
			dup2(in[0], STDIN_FILENO);
			dup2(out[1], STDOUT_FILENO);
			close(in[0]);
			close(in[1]);
			close(out[0]);
			close(out[1]);
			execl(paths[i], paths[i], user, (char *)NULL);
			_exit(127);
		}
		close(in[0]);
		close(out[1]);
		fcntl(in[1], F_SETFD, FD_CLOEXEC);
		fcntl(out[0], F_SETFD, FD_CLOEXEC);
		a.helperIn = in[1];
		a.helperOut = out[0];
		if (writeAll(a.helperIn, a.cookie, strlen(a.cookie)) != 0 || writeAll(a.helperIn, "\n", 1) != 0) {
			endHelper();
			break;
		}
		a.helperInput = WMAddInputHandler(a.helperOut, WIReadMask, readHelper, NULL);
		return;
	}
	setInfo(_("polkit's helper is not there: the authentication cannot be done."), True);
}

static void endHelper(void)
{
	if (a.helperInput)
		WMDeleteInputHandler(a.helperInput);
	a.helperInput = NULL;
	if (a.helperIn >= 0 && a.helperIn != a.helperOut)
		close(a.helperIn);
	if (a.helperOut >= 0)
		close(a.helperOut);
	a.helperIn = a.helperOut = -1;
	if (a.helper > 0) {
		kill(a.helper, SIGTERM);
		while (waitpid(a.helper, NULL, 0) < 0 && errno == EINTR)
			;
	}
	a.helper = 0;
	a.lineLen = 0;
	wipe(a.line, sizeof(a.line));
}

/* --- the panel ----------------------------------------------------------------------- */

static void answer(WMWidget *w, void *data)
{
	char *text = WMGetTextFieldText(a.field);

	(void)w;
	(void)data;
	if (a.asking && a.helperIn >= 0) {
		a.asking = False;
		WMSetTextFieldEditable(a.field, False);
		WMSetButtonEnabled(a.ok, False);
		setInfo(_("Checking\xe2\x80\xa6"), False);
		if (writeAll(a.helperIn, text ? text : "", text ? strlen(text) : 0) != 0 || writeAll(a.helperIn, "\n", 1) != 0)
			setInfo(_("The authentication could not be done."), True);
	}
	if (text) {
		wipe(text, strlen(text));
		wfree(text);
	}
	WMSetTextFieldText(a.field, "");
}

static void cancel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	finish(False, NULL);
}

static void showWho(void);

static void whoChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showWho();
	setInfo("", False);
	startHelper();
}

static void fieldEnded(struct WMTextFieldDelegate *self, WMNotification *notification)
{
	(void)self;
	if ((long)(intptr_t)WMGetNotificationClientData(notification) == WMReturnTextMovement)
		answer(NULL, NULL);
}

static WMTextFieldDelegate fieldDelegate = { NULL, NULL, NULL, fieldEnded, NULL, NULL };

static void closeRequested(WMWidget *w, void *data)
{
	cancel(w, data);
}

static void makePanel(void)
{
	WMBox *row, *text;
	WMFont *font = WMDefaultSystemFont(a.scr);
	int size = WMFontPixelSize(font);

	a.win = WMCreateWindowWithStyle(a.scr, "wmpolkit", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowTitle(a.win, _("Authentication Required"));
	WMSetWindowLevel(a.win, WMModalPanelWindowLevel);
	WMSetWindowCloseAction(a.win, closeRequested, NULL);
	a.box = WMCreateWindowBox(a.win);

	/*
	 * What is asked, first: the action the program wants (the window's
	 * title already says an authentication is needed, so no title nor
	 * picture of its own here: the picture is the one of who authenticates)
	 */
	a.message = WMCreateLabel(a.box);
	WMSetLabelWraps(a.message, True);
	WMSetWidgetPreferredSize(a.message, (unsigned)WMLettersWidth(font, PANEL_LETTERS), 0);
	WMAddBoxWidget(a.box, a.message, False, True);

	/* who authenticates: the picture, then the name (a chooser when there are several) */
	row = WMCreateRowBox(a.box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	a.whoPicture = WMCreateLabel(row);
	WMSetLabelImagePosition(a.whoPicture, WIPImageOnly);
	WMSetWidgetPreferredSize(a.whoPicture, WHO_PICTURE_SIZE, WHO_PICTURE_SIZE);
	WMAddBoxWidget(row, a.whoPicture, False, False);
	text = WMCreateColumnBox(row);
	a.whoCaption = WMCreateLabel(text);
	WMSetLabelText(a.whoCaption, _("Authenticating as"));
	WMSetLabelTextColor(a.whoCaption, WMSecondaryTextColor(a.scr));
	WMAddBoxWidget(text, a.whoCaption, False, True);
	a.whoName = WMCreateLabel(text);
	WMSetLabelFont(a.whoName, WMBoldSystemFontOfSize(a.scr, size));
	WMAddBoxWidget(text, a.whoName, False, True);
	a.who = WMCreatePopUpButton(text);
	WMSetPopUpButtonAction(a.who, whoChanged, NULL);
	WMSetBalloonTextForView(_("Who authenticates"), WMWidgetView(a.who));
	WMSetWidgetAccessibleName(a.who, _("Authenticating as"));
	WMAddBoxWidget(text, a.who, False, True);
	WMMapSubwidgets(text);
	WMAddBoxWidget(row, text, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(a.box, row, False, True);
	a.prompt = WMCreateLabel(a.box);
	WMSetLabelFont(a.prompt, WMBoldSystemFontOfSize(a.scr, size));
	WMAddBoxWidget(a.box, a.prompt, False, True);
	a.field = WMCreateTextField(a.box);
	WMSetTextFieldSecure(a.field, True);
	WMSetTextFieldDelegate(a.field, &fieldDelegate);
	WMAddBoxWidget(a.box, a.field, False, True);
	a.info = WMCreateLabel(a.box);
	WMSetLabelWraps(a.info, True);
	WMSetWidgetPreferredSize(a.info, 1, 0);	/* wrapped at the window's width: a long message makes it taller, not wider */
	a.infoFont = WMBoldSystemFontOfSize(a.scr, size * INFO_SCALE_NUM / INFO_SCALE_DEN);
	WMSetLabelFont(a.info, a.infoFont);
	a.errorColor = WMCreateRGBColor(a.scr, ERROR_RED, True);
	WMAddBoxWidget(a.box, a.info, False, True);

	row = WMCreateRowBox(a.box);
	WMAddBoxSpace(row, 0, True);
	a.cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(a.cancel, _("Cancel"));
	WMSetButtonAction(a.cancel, cancel, NULL);
	WMSetButtonKeyEquivalent(a.cancel, WK_Escape, 0);
	WMAddBoxWidget(row, a.cancel, False, False);
	a.ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(a.ok, _("Authenticate"));
	WMSetButtonImageDefault(a.ok);
	WMSetButtonAction(a.ok, answer, NULL);
	WMAddBoxWidget(row, a.ok, False, False);
	WMAddBoxWidget(a.box, row, False, True);
	WMMapSubwidgets(row);

	/* one size, that of what it asks: fitted again as its lines change (the question, a message, who) */
	WMSetWindowFixedSize(a.win, True);
	WMSetWindowLayout(a.win, a.box);
	WMRealizeWidget(a.win);
	WMMapSubwidgets(a.box);
	WMMapWidget(a.box);	/* the box itself: else the window shows empty */
	WMReleaseFont(font);
}

/* --- polkit's calls ------------------------------------------------------------------ */

static const char *plText(WMPropList *array, int i)
{
	WMPropList *v = array && WMIsPLArray(array) && i < WMGetPropListItemCount(array) ? WMGetFromPLArray(array, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/* the identities polkit accepts: a(sa{sv}), the unix-user ones */
static void readIdentities(WMPropList *list)
{
	int i;

	for (i = 0; i < a.nids; i++)
		wfree(a.ids[i].name);
	a.nids = 0;
	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list) && a.nids < MAX_IDENTITIES; i++) {
		WMPropList *id = WMGetFromPLArray(list, i), *details, *key, *uid;
		const char *kind = plText(id, 0);
		struct passwd *pw;

		if (kind == NULL || strcmp(kind, "unix-user") != 0)
			continue;
		details = WMGetPropListItemCount(id) > 1 ? WMGetFromPLArray(id, 1) : NULL;
		if (details == NULL || !WMIsPLDictionary(details))
			continue;
		key = WMCreatePLString("uid");
		uid = WMGetFromPLDictionary(details, key);
		WMReleasePropList(key);
		if (uid == NULL || !WMIsPLString(uid))
			continue;
		pw = getpwuid((uid_t)strtol(WMGetFromPLString(uid), NULL, 10));
		if (pw == NULL)
			continue;
		a.ids[a.nids].name = wstrdup(pw->pw_name);
		a.ids[a.nids++].uid = (long)pw->pw_uid;
	}
}

static void fillWho(void)
{
	int i, me = -1;

	while (WMGetPopUpButtonNumberOfItems(a.who) > 0)
		WMRemovePopUpButtonItem(a.who, 0);
	for (i = 0; i < a.nids; i++) {
		struct passwd *pw = getpwnam(a.ids[i].name);
		size_t n = pw && pw->pw_gecos ? strcspn(pw->pw_gecos, ",") : 0;
		char title[256];

		if (a.ids[i].uid == ROOT_UID)
			snprintf(title, sizeof(title), "%s (root)", _("Administrator"));
		else if (n > 0)
			snprintf(title, sizeof(title), "%.*s (%s)", (int)n, pw->pw_gecos, a.ids[i].name);
		else
			snprintf(title, sizeof(title), "%s", a.ids[i].name);
		WMAddPopUpButtonItem(a.who, title);
		if (a.ids[i].uid == (long)getuid())
			me = i;
	}
	/* the person themself when polkit accepts them, else the first administrator */
	WMSetPopUpButtonSelectedItem(a.who, me >= 0 ? me : 0);
	/* one: said; several: chosen */
	if (a.nids > 1) {
		WMMapWidget(a.who);
		WMUnmapWidget(a.whoName);
	} else {
		WMUnmapWidget(a.who);
		WMMapWidget(a.whoName);
	}
	showWho();
}

/* the one chosen: their picture (else their initials) and their name */
static void showWho(void)
{
	int i = WMGetPopUpButtonSelectedItem(a.who);
	WMUserAccount *account = i >= 0 && i < a.nids ? WMGetUserAccount(NULL, a.ids[i].name) : NULL;
	WMPixmap *pix = account ? WMCreateUserAccountPixmap(a.scr, account, WHO_PICTURE_SIZE) : NULL;

	WMSetLabelImage(a.whoPicture, pix);
	if (pix)
		WMReleasePixmap(pix);
	if (account && i >= 0)
		WMSetLabelText(a.whoName, WMGetPopUpButtonItem(a.who, i));
	WMFreeUserAccount(account);
	if (a.win)
		WMRelayoutWindow(a.win);
}

static void begin(WMDBusMessage *msg, WMPropList *args)
{
	/* the action id (0) and its icon (2): not shown; the picture is who authenticates */
	const char *message = plText(args, 1);
	const char *cookie = plText(args, 4);

	if (a.call) {
		/* one at a time: the new one waits for the one going on */
		if (a.nwaiting < MAX_WAITING) {
			a.waiting[a.nwaiting++] = msg;
		} else {
			WMDBusReplyError(a.bus, msg, ERROR_FAILED, _("Too many authentications at once."));
			WMDBusFreeMessage(msg);
		}
		return;
	}
	if (cookie == NULL) {
		WMDBusReplyError(a.bus, msg, ERROR_FAILED, "no cookie");
		WMDBusFreeMessage(msg);
		nextWaiting();
		return;
	}
	readIdentities(WMGetPropListItemCount(args) > 5 ? WMGetFromPLArray(args, 5) : NULL);
	if (a.nids == 0) {
		WMDBusReplyError(a.bus, msg, ERROR_FAILED, _("No one may authenticate for this."));
		WMDBusFreeMessage(msg);
		nextWaiting();
		return;
	}
	a.call = msg;
	a.cookie = wstrdup(cookie);
	makePanel();
	a.failed = False;
	WMSetLabelText(a.message, message && *message ? message : _("An application wants to do something that needs "
								     "an administrator's permission."));
	fillWho();
	WMSetLabelText(a.prompt, "");
	setInfo("", False);
	WMFitWindow(a.win);	/* measured first with the chooser of who shown, the message unwrapped */
	WMMapWidget(a.win);
	WMSetFocusToWidget(a.field);
	if (WMGetScreenReader(a.scr))
		WMSpeak(WMGetLabelText(a.message), True);
	startHelper();
}

/* the next one waiting, its turn come */
static void nextWaiting(void)
{
	WMDBusMessage *msg;
	WMPropList *args;

	if (a.call || a.nwaiting == 0)
		return;
	msg = a.waiting[0];
	memmove(a.waiting, a.waiting + 1, (size_t)--a.nwaiting * sizeof(a.waiting[0]));
	args = WMDBusMessageArguments(msg);
	begin(msg, args);
	if (args)
		WMReleasePropList(args);
}

/* polkit cancelled one still waiting: it is answered so and forgotten */
static void cancelWaiting(const char *cookie)
{
	int i;

	for (i = 0; i < a.nwaiting; i++) {
		WMPropList *args = WMDBusMessageArguments(a.waiting[i]);
		const char *c = plText(args, 4);
		Bool same = c && strcmp(c, cookie) == 0;

		if (args)
			WMReleasePropList(args);
		if (!same)
			continue;
		WMDBusReplyError(a.bus, a.waiting[i], ERROR_CANCELLED, _("The authentication was cancelled."));
		WMDBusFreeMessage(a.waiting[i]);
		memmove(a.waiting + i, a.waiting + i + 1, (size_t)(a.nwaiting - i - 1) * sizeof(a.waiting[0]));
		a.nwaiting--;
		return;
	}
}

static void readBus(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *msg = WMDBusRead(a.bus);
		const char *member, *iface;
		WMPropList *args;

		if (msg == NULL) {
			fprintf(stderr, "wmpolkit: the system bus is gone\n");
			exit(1);
		}
		member = WMDBusMessageMember(msg);
		iface = WMDBusMessageInterface(msg);
		if (!WMDBusMessageIsCall(msg) || member == NULL || (iface && strcmp(iface, AGENT_IFACE) != 0)) {
			WMDBusFreeMessage(msg);
			continue;
		}
		args = WMDBusMessageArguments(msg);
		if (strcmp(member, "BeginAuthentication") == 0) {
			begin(msg, args);	/* the message kept: answered when it is over */
		} else if (strcmp(member, "CancelAuthentication") == 0) {
			const char *cookie = plText(args, 0);

			if (a.call && cookie && a.cookie && strcmp(cookie, a.cookie) == 0)
				finish(False, NULL);
			else if (cookie)
				cancelWaiting(cookie);
			WMDBusReply(a.bus, msg, "", NULL);
			WMDBusFreeMessage(msg);
		} else {
			WMDBusReplyError(a.bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
			WMDBusFreeMessage(msg);
		}
		if (args)
			WMReleasePropList(args);
	} while (WMDBusQueued(a.bus) > 0);
}

/* a call to another service and its answer's arguments (new), NULL on an error */
static WMPropList *callAndWait(const char *dest, const char *path, const char *iface, const char *member,
			       const char *signature, WMPropList *args, char **error)
{
	unsigned serial = WMDBusCall(a.bus, dest, path, iface, member, signature, args);

	while (serial) {
		WMDBusMessage *msg = WMDBusRead(a.bus);
		WMPropList *out;

		if (msg == NULL)
			return NULL;
		if (WMDBusMessageReplySerial(msg) != serial) {
			WMDBusFreeMessage(msg);	/* nothing is asked of us before we are registered */
			continue;
		}
		out = WMDBusMessageArguments(msg);
		if (WMDBusMessageIsError(msg)) {
			if (error)
				*error = wstrdup(plText(out, 0) ? plText(out, 0) : "");
			if (out)
				WMReleasePropList(out);
			WMDBusFreeMessage(msg);
			return NULL;
		}
		WMDBusFreeMessage(msg);
		return out ? out : WMCreatePLArray(NULL);
	}
	return NULL;
}

/* the logind session this program runs in: XDG_SESSION_ID, else logind's answer for our process */
static char *sessionId(void)
{
	const char *env = getenv("XDG_SESSION_ID");
	WMPropList *args, *out;
	char pid[32], *path = NULL, *id = NULL;

	if (env && *env)
		return wstrdup(env);
	snprintf(pid, sizeof(pid), "%ld", (long)getpid());
	args = WMCreatePLArray(WMCreatePLString(pid), NULL);
	out = callAndWait(LOGIN1, LOGIN1_PATH, "org.freedesktop.login1.Manager", "GetSessionByPID", "u", args, NULL);
	WMReleasePropList(args);
	if (out && plText(out, 0))
		path = wstrdup(plText(out, 0));
	if (out)
		WMReleasePropList(out);
	if (path == NULL)
		return NULL;
	args = WMCreatePLArray(WMCreatePLString("org.freedesktop.login1.Session"), WMCreatePLString("Id"), NULL);
	out = callAndWait(LOGIN1, path, "org.freedesktop.DBus.Properties", "Get", "ss", args, NULL);
	WMReleasePropList(args);
	if (out && plText(out, 0))
		id = wstrdup(plText(out, 0));
	if (out)
		WMReleasePropList(out);
	wfree(path);
	return id;
}

static Bool registerAgent(void)
{
	char *id = sessionId(), *error = NULL;
	const char *lang = getenv("LANG");
	WMPropList *subject, *details, *args, *out;

	if (id == NULL) {
		fprintf(stderr, "wmpolkit: not in a logind session (no XDG_SESSION_ID)\n");
		return False;
	}
	details = WMCreatePLDictionary(WMCreatePLString("session-id"), WMCreatePLString(id), NULL);
	subject = WMCreatePLArray(WMCreatePLString("unix-session"), details, NULL);
	args = WMCreatePLArray(subject, WMCreatePLString(lang && *lang ? lang : "C"), WMCreatePLString(AGENT_PATH), NULL);
	out = callAndWait(AUTHORITY, AUTHORITY_PATH, AUTHORITY_IFACE, "RegisterAuthenticationAgent", "(sa{sv})ss", args,
			  &error);
	WMReleasePropList(args);
	wfree(id);
	if (out == NULL) {
		fprintf(stderr, "wmpolkit: polkit refused the agent: %s\n", error ? error : "no answer");
		wfree(error);
		return False;
	}
	WMReleasePropList(out);
	return True;
}

int main(int argc, char **argv)
{
	WMInitializeApplication("wmpolkit", &argc, argv);
	WMAddCatalogs(WMPolkitCatalogs);
	if (argc > 1) {
		fprintf(stderr, "usage: wmpolkit\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	a.scr = WMOpenScreen(NULL);
	if (a.scr == NULL) {
		fprintf(stderr, "wmpolkit: no Wayland display\n");
		return 1;
	}
	a.bus = WMDBusOpenSystem();
	if (a.bus == NULL) {
		fprintf(stderr, "wmpolkit: no system bus\n");
		return 1;
	}
	if (!registerAgent())
		return 1;
	WMAddInputHandler(WMDBusFD(a.bus), WIReadMask, readBus, NULL);
	WMScreenMainLoop(a.scr);
	return 0;
}
