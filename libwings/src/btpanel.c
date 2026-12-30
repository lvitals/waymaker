/*
 * btpanel.c -- the Bluetooth Settings (WBtPanel.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define STATE_LETTERS 6	/* a state word ("On", "Off"): about this many letters */
#define INFO_LETTERS 12	/* a line of information: at least this many letters, more as there is room */
#define LIST_ROWS 3	/* the devices: this many rows at least */
#define SMALLER_TEXT 2	/* the panel's small text: this much under the user's size */
#define ROW_INSET 8	/* what a row of the list shows: clear of its right edge */
#define DOT_X 12	/* a device's dot: its center from the row's left */
#define DOT_R 4
#define NAME_X 26	/* its name, after the dot */
#define LINE_INSET 2	/* the name at the top of the row, the kind at the bottom */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WBtPanel.h"
#include "WINGs/WBtConf.h"
#include "WINGs/WCmdJob.h"
#include "servicewatch.h"
#include <WINGs/WCmdRun.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define WIN_W 480
#define WIN_H 444
#define ROW_H 34
#define BUTTON_H 26
#define REST_MS 3000	/* BlueZ read again when it says something changed, no sooner than this after the last time */
#define SEARCH_SECONDS "20"	/* a search for devices lasts that long */
/*
 * bluetoothctl --timeout runs until the end of it even when the command was answered
 * long before: the pairing done, the window would wait for nothing. The commands run
 * without it, ending with BlueZ's answer, and a job that hangs is ended after that long.
 */
#define PAIR_LIMIT_MS 90000	/* BlueZ gives up on a code not typed in 30 seconds */
#define CONNECT_LIMIT_MS 40000

static struct {
	WMScreen *scr;
	WMWindow *win;	/* its own window, NULL inside another program's */
	WMWindow *owner;	/* the window its questions are asked over */
	WMWidget *host;	/* what it is drawn in: win, or the frame it was given */
	WMBox *box;	/* the rows, filling host */
	int quitOnClose;
	WMFont *font, *bold, *small;

	WMButton *power, *visible;
	WMLabel *state, *heading;
	WMList *list;
	WMButton *connect, *disconnect, *remove, *search;
	WMLabel *info, *status;
	WMButton *close;

	BtState st, shown;
	int haveShown;
	W_ServiceWatch *watch;	/* BlueZ, while the panel is shown */
	WMHandlerID jobLimit;	/* ends the job that hangs */
	int jobTimedOut;
	pid_t searchPid;	/* bluetoothctl scan on, while it searches */
	int searchFd;	/* a pipe it holds: its end is the search's */
	WMHandlerID searchInput;

	char what[160];	/* what the job running does */
	char addr[20], name[128];	/* the device it is about */
	char icon[48];	/* its picture (freedesktop name), for the panels about it */
	int pairing;	/* the job pairs: trusted and connected next */
	int settingUp;	/* paired here: how it ended is told in a panel, not only in the status */
	int canceled;	/* the pairing was canceled here: nothing to tell */

	WMDBus *agentBus;	/* BlueZ's agent: its questions while pairing */
	WMHandlerID agentInput;
	WMDBusMessage *question;	/* the agent call a panel answers */
	WMAlertPanel *questionAlert;
	WMInputPanel *questionInput;
} bp;

static void refresh(void);
static void update_buttons(void);
static void agent_start(void);
static void agent_stop(void);
static void code_hide(void);

static void copy(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

static void set_status(const char *fmt, const char *arg)
{
	char text[300];

	snprintf(text, sizeof(text), fmt, arg ? arg : "");
	if (bp.status)
		WMSetLabelText(bp.status, text);
}

/* bluetoothctl's answer: worked, or why not (its "Failed to ..." line) */
static int worked(int status, const char *out, char *why, size_t size)
{
	const char *p = out ? out : "", *bad = NULL;
	static const char *const failures[] = { "Failed", "failed", "org.bluez.Error", "not available", "No default" };
	size_t i, n;

	for (i = 0; i < sizeof(failures) / sizeof(failures[0]) && bad == NULL; i++)
		bad = strstr(p, failures[i]);
	if (status == 0 && bad == NULL)
		return 1;
	if (bad) {
		/* the start of its line */
		while (bad > p && bad[-1] != '\n')
			bad--;
		p = bad;
	}
	while (*p == ' ' || *p == '\n' || *p == '\t')
		p++;
	n = strcspn(p, "\n");
	if (n >= size)
		n = size - 1;
	memcpy(why, p, n);
	why[n] = 0;
	if (n == 0)
		copy(why, size, "it did not work");
	return 0;
}

static const BtDevice *selected(void)
{
	int row = bp.list ? WMGetListSelectedItemRow(bp.list) : -1;

	return row >= 0 && row < bp.shown.ndev ? &bp.shown.dev[row] : NULL;
}

/* --- bluetoothctl in the background ------------------------------------------ */

typedef void Done(int ok, const char *why);
static Done *pendingDone;
static Done paired;

static void job_ended(int status, char *out, void *data)
{
	Done *done = pendingDone;
	char why[200];
	int ok = worked(status, out, why, sizeof(why));

	(void)data;
	pendingDone = NULL;
	if (bp.jobLimit) {
		WMDeleteTimerHandler(bp.jobLimit);
		bp.jobLimit = NULL;
	}
	if (bp.jobTimedOut) {
		bp.jobTimedOut = 0;
		ok = 0;
		copy(why, sizeof(why), _("there was no answer in time"));
	}
	if (done)
		done(ok, why);
	refresh();
}

static void job_too_long(void *data)
{
	(void)data;
	bp.jobLimit = NULL;
	bp.jobTimedOut = 1;
	cmdjob_stop();	/* job_ended, as if it had ended */
}

/* bluetoothctl args, in the background; what is shown meanwhile ("Connecting to %s") */
static int job_start(const char *what, const char *arg, const char *const *args, Done *done)
{
	if (cmdjob_busy()) {
		set_status(_("Wait: %s"), bp.what);
		return 0;
	}
	pendingDone = done;
	if (!cmdjob_start("bluetoothctl", args, job_ended, NULL)) {
		pendingDone = NULL;
		set_status("%s", _("bluetoothctl could not be run"));
		return 0;
	}
	snprintf(bp.what, sizeof(bp.what), what, arg ? arg : "");
	bp.jobTimedOut = 0;
	bp.jobLimit = WMAddTimerHandler(done == paired ? PAIR_LIMIT_MS : CONNECT_LIMIT_MS, job_too_long, NULL);
	set_status("%s...", bp.what);
	update_buttons();
	return 1;
}

static void said(int ok, const char *why)
{
	if (ok)
		set_status("%s", _("Done"));
	else
		set_status(_("It did not work: %s"), why);
}

/* --- the adapter ------------------------------------------------------------------- */

static void power_toggle(WMWidget *self, void *data)
{
	int on = WMGetButtonSelected(bp.power) == 1;
	const char *args[] = { "power", on ? "on" : "off", NULL };

	(void)self;
	(void)data;
	if (on && bp.st.rfkilled && cmd_have("rfkill")) {
		/* a key or airplane mode turned it off: let it on again first */
		const char *unblock[] = { "unblock", "bluetooth", NULL };
		int status;

		free(cmd_run("rfkill", unblock, 1, &status));
	}
	if (!job_start(on ? _("%sTurning Bluetooth on") : _("%sTurning Bluetooth off"), "", args, said))
		WMSetButtonSelected(bp.power, !on);
}

static void visible_toggle(WMWidget *self, void *data)
{
	int on = WMGetButtonSelected(bp.visible) == 1;
	const char *args[] = { "discoverable", on ? "on" : "off", NULL };

	(void)self;
	(void)data;
	if (!job_start(on ? _("%sMaking it visible") : _("%sHiding it"), "", args, said))
		WMSetButtonSelected(bp.visible, !on);
}

int btpanel_searching(void)
{
	return bp.searchPid > 0;
}

static void stop_search(void)
{
	if (!btpanel_searching())
		return;
	kill(bp.searchPid, SIGTERM);
	while (waitpid(bp.searchPid, NULL, 0) < 0 && errno == EINTR)
		;
	WMDeleteInputHandler(bp.searchInput);
	close(bp.searchFd);
	bp.searchPid = 0;
}

/* bluetoothctl left (its timeout, or it could not search), and its end of the pipe closed */
static void search_ended(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	stop_search();
	refresh();
}

/*
 * The search runs beside the jobs (a device found can be set up while it
 * goes on): bluetoothctl scan on for SEARCH_SECONDS; when it leaves, BlueZ
 * stops the discovery it asked.
 */
static void search(WMWidget *self, void *data)
{
	pid_t pid;
	int fd[2];

	(void)self;
	(void)data;
	if (btpanel_searching()) {
		stop_search();
		set_status("%s", _("Search stopped"));
		update_buttons();
		return;
	}
	if (pipe(fd) != 0)
		return;
	fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);

		if (null >= 0) {
			dup2(null, 0);
			dup2(null, 1);
			dup2(null, 2);
		}
		cmd_child_env();
		execlp("bluetoothctl", "bluetoothctl", "--timeout", SEARCH_SECONDS, "scan", "on", (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (pid > 0) {
		bp.searchPid = pid;
		bp.searchFd = fd[0];
		bp.searchInput = WMAddInputHandler(fd[0], WIReadMask, search_ended, NULL);
		set_status("%s", _("Searching for devices..."));
	} else {
		close(fd[0]);
	}
	update_buttons();
}

/* --- BlueZ's agent -------------------------------------------------------------- */

/*
 * Pairing asks things of an agent: a mouse or headphones only whether to
 * go on (RequestAuthorization), a phone to confirm the number both show,
 * a keyboard to have a number typed on it, an old device a PIN code.
 * While the panel is shown it is the default agent of BlueZ, on the
 * system bus (org.bluez.Agent1); closing the connection unregisters it.
 * What the user did not start here is asked in a panel.
 */
#define AGENT_PATH "/org/waymaker/BluetoothAgent"
#define AGENT_REJECTED "org.bluez.Error.Rejected"
#define AGENT_CANCELED "org.bluez.Error.Canceled"

/* /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF: AA:BB:CC:DD:EE:FF */
static void device_addr(const char *path, char *addr, size_t size)
{
	const char *dev = path ? strstr(path, "/dev_") : NULL;
	size_t i;

	copy(addr, size, dev ? dev + 5 : "");
	for (i = 0; addr[i]; i++)
		if (addr[i] == '_')
			addr[i] = ':';
}

/* its name as the list shows it, else its address */
static void device_name(const char *path, char *name, size_t size)
{
	char addr[20];
	int i;

	device_addr(path, addr, sizeof(addr));
	for (i = 0; i < bp.st.ndev; i++)
		if (strcasecmp(bp.st.dev[i].addr, addr) == 0) {
			copy(name, size, bp.st.dev[i].name);
			return;
		}
	copy(name, size, addr);
}

/* the picture of the device at that path (freedesktop name), "" when not known */
static const char *device_icon(const char *path)
{
	char addr[20];
	int i;

	device_addr(path, addr, sizeof(addr));
	for (i = 0; i < bp.st.ndev; i++)
		if (strcasecmp(bp.st.dev[i].addr, addr) == 0)
			return bp.st.dev[i].icon;
	return "";
}

/* the one being paired from here: what it asks was asked for */
static int pairing_this(const char *path)
{
	char addr[20];

	device_addr(path, addr, sizeof(addr));
	return bp.pairing && strcasecmp(addr, bp.addr) == 0;
}

static const char *arg_string(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

/* the question answered: a value of that signature, an empty return, or an error */
static void answer(const char *error, const char *signature, const char *value)
{
	WMDBusMessage *call = bp.question;

	bp.question = NULL;
	bp.questionAlert = NULL;
	bp.questionInput = NULL;
	if (call == NULL)
		return;
	if (error) {
		WMDBusReplyError(bp.agentBus, call, error, "");
	} else if (signature) {
		WMPropList *v = WMCreatePLString(value), *args = WMCreatePLArray(v, NULL);

		WMDBusReply(bp.agentBus, call, signature, args);
		WMReleasePropList(args);
		WMReleasePropList(v);
	} else {
		WMDBusReply(bp.agentBus, call, "", NULL);
	}
	WMDBusFreeMessage(call);
}

/* the panel asking it goes away unanswered (BlueZ canceled, the settings closed) */
static void dismiss_question(void)
{
	/* a button pushed already: its answer is on its way, it goes by itself */
	if (bp.questionAlert && bp.questionAlert->result == WAPRError)
		WMDestroyAlertPanel(bp.questionAlert);
	else if (bp.questionAlert)
		bp.questionAlert->done = NULL;
	if (bp.questionInput && bp.questionInput->result == WAPRError)
		WMDestroyInputPanel(bp.questionInput);
	else if (bp.questionInput)
		bp.questionInput->done = NULL;
	answer(AGENT_CANCELED, NULL, NULL);
}

static void alert_answered(WMAlertPanel *panel, int result, void *data)
{
	(void)data;
	if (panel != bp.questionAlert)
		return;
	answer(result == WAPRDefault ? NULL : AGENT_REJECTED, NULL, NULL);
}

static void device_picture(WMAlertPanel *panel, const char *icon);

/* the same on a question to type the answer of */
static void input_picture(WMInputPanel *panel, const char *icon)
{
	if (!(icon && *icon && WMSetInputPanelIconName(panel, icon)))
		WMSetInputPanelIconName(panel, "bluetooth");
}

/* asked about the device: its picture on the question, as on the others about it */
static void ask(const char *title, const char *msg, const char *yes, const char *no, const char *icon)
{
	bp.questionAlert = WMShowAlertPanel(bp.scr, bp.owner, title, msg, yes, no, NULL, alert_answered, NULL);
	device_picture(bp.questionAlert, icon);
}

static void pin_typed(WMInputPanel *panel, const char *text, void *data)
{
	(void)data;
	if (panel != bp.questionInput)
		return;
	if (text == NULL || *text == 0)
		answer(AGENT_REJECTED, NULL, NULL);
	else
		answer(NULL, "s", text);
}

static void passkey_typed(WMInputPanel *panel, const char *text, void *data)
{
	char *end = NULL;
	unsigned long n = text ? strtoul(text, &end, 10) : 0;

	(void)data;
	if (panel != bp.questionInput)
		return;
	if (text == NULL || end == text || *end != 0 || n > 999999) {
		answer(AGENT_REJECTED, NULL, NULL);
	} else {
		char value[16];

		snprintf(value, sizeof(value), "%lu", n);
		answer(NULL, "u", value);
	}
}

/* --- the code typed on a keyboard ---------------------------------------------- */

/*
 * A keyboard is paired by typing on it the number shown here, then Enter.
 * The number is shown large, a box for each digit; as BlueZ tells how many
 * were typed (DisplayPasskey again, at each key) the boxes typed are filled,
 * the next one is outlined, and the Enter key lights up when its turn comes.
 * Most keyboards (Bluetooth LE ones) never tell: then the time left to type
 * it is counted down instead, as the pairing ends without it.
 */
#define CODE_SECONDS 30	/* what the pairing waits for the code (the protocol's timeout) */
#define CODE_W 460
#define CODE_H 262
#define DIGIT_W 44
#define DIGIT_H 58
#define DIGIT_FONT 30
#define DIGIT_PAD 8	/* above and under the drawn code */
#define DIGIT_GAP 8
#define ENTER_PAD 14	/* the Enter key drawn after the digits: its word and this much each side */
#define ENTER_MIN_PAD 10	/* at least a digit's box and this much */
#define BOX_EDGE 1	/* a digit's box: its edge */
#define BOX_EDGE_NEXT 3	/* the one to type next: thicker */
#define CODE_MARGIN 16	/* around the pairing code's window */

static struct {
	WMWindow *win;
	WMView *digits;
	WMLabel *heading, *msg, *hint;
	WMButton *cancel;
	WMFont *big, *key;
	char code[16];
	char addr[20];
	int entered;	/* how many digits were typed; -1: not told (a PIN code) */
	int told;	/* the keyboard told of a key typed: the digits are followed */
	int left;	/* seconds left to type it */
	WMHandlerID timer;
} kc;

/* a box: its border `t` thick, its face inside */
static void code_box(WMPainter *p, WMColor *border, WMColor *face, int x, int y, int w, int h, int t)
{
	WMPaintFillRect(p, border, x, y, (unsigned)w, (unsigned)h);
	WMPaintFillRect(p, face, x + t, y + t, (unsigned)(w - 2 * t), (unsigned)(h - 2 * t));
}

static void code_text(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, int h, const char *s)
{
	int tw = WMWidthOfString(font, s, (int)strlen(s));

	WMPaintString(p, font, color, x + (w - tw) / 2, y + (h - (int)WMFontHeight(font)) / 2, s, (int)strlen(s));
}

static void paint_code(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);
	WMColor *accent = WMAccentColor(bp.scr), *base = WMBaseColor(bp.scr), *text = WMTextColor(bp.scr),
		*onAccent = WMSelectedTextColor(bp.scr), *line = WMSeparatorColor(bp.scr);
	const char *enter = _("Enter");
	int n = (int)strlen(kc.code), i, x, y, total, enterW;

	(void)data;
	WMPaintFillRect(p, WMGetWidgetBackgroundColor(kc.win), 0, 0, size.width, size.height);
	enterW = WMWidthOfString(kc.key, enter, (int)strlen(enter)) + 2 * ENTER_PAD;
	if (enterW < DIGIT_W + 2 * ENTER_MIN_PAD)
		enterW = DIGIT_W + 2 * ENTER_MIN_PAD;
	total = n * (DIGIT_W + DIGIT_GAP) + DIGIT_GAP + enterW;
	x = ((int)size.width - total) / 2;
	y = ((int)size.height - DIGIT_H) / 2;
	for (i = 0; i < n; i++, x += DIGIT_W + DIGIT_GAP) {
		char digit[2] = { kc.code[i], 0 };
		int typed = kc.told && kc.entered > i, next = kc.told && kc.entered == i;

		if (typed)
			code_box(p, accent, accent, x, y, DIGIT_W, DIGIT_H, 0);
		else
			code_box(p, next ? accent : line, base, x, y, DIGIT_W, DIGIT_H, next ? BOX_EDGE_NEXT : BOX_EDGE);
		code_text(p, kc.big, typed ? onAccent : text, x, y, DIGIT_W, DIGIT_H, digit);
	}
	/* the Enter key, its turn when every digit was typed */
	x += DIGIT_GAP;
	if (kc.told && kc.entered >= n) {
		code_box(p, accent, accent, x, y, enterW, DIGIT_H, 0);
		code_text(p, kc.key, onAccent, x, y, enterW, DIGIT_H, enter);
	} else {
		code_box(p, line, base, x, y, enterW, DIGIT_H, 1);
		code_text(p, kc.key, text, x, y, enterW, DIGIT_H, enter);
	}
	WMReleaseColor(accent);
	WMReleaseColor(base);
	WMReleaseColor(text);
	WMReleaseColor(onAccent);
	WMReleaseColor(line);
}

static void code_hide(void)
{
	if (kc.win == NULL)
		return;
	if (kc.timer)
		WMDeleteTimerHandler(kc.timer);
	WMUnmapWidget(kc.win);
	WMDestroyWidget(kc.win);
	WMReleaseFont(kc.big);
	WMReleaseFont(kc.key);
	memset(&kc, 0, sizeof(kc));
}

/* out of the button's own handler: its window goes away */
static void code_canceled(void *data)
{
	char addr[20];

	(void)data;
	copy(addr, sizeof(addr), kc.addr);
	code_hide();
	bp.canceled = 1;
	if (bt_valid_addr(addr)) {
		const char *args[] = { "cancel-pairing", addr, NULL };
		int status;

		free(cmd_run("bluetoothctl", args, 0, &status));
	}
}

static void code_cancel(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	WMAddIdleHandler(code_canceled, NULL);
}

static void code_key(WMEvent *event, void *data)
{
	(void)data;
	if (event->keysym == WK_Escape && kc.cancel)
		WMPerformButtonClick(kc.cancel);
}

static void code_create(void)
{
	WMWindow *owner = bp.owner;
	WMColor *dim;
	WMBox *content, *row;
	int m = CODE_MARGIN;

	kc.win = owner ? WMCreatePanelWithStyleForWindow(owner, "pairCode", WMTitledWindowMask) :
		WMCreateWindowWithStyle(bp.scr, "pairCode", WMTitledWindowMask);
	WMSetWindowTitle(kc.win, _("Pair Device"));
	WMSetWindowLevel(kc.win, WMModalPanelWindowLevel);
	WMResizeWidget(kc.win, CODE_W, CODE_H);
	kc.big = WMBoldSystemFontOfSize(bp.scr, DIGIT_FONT);	/* fits DIGIT_W x DIGIT_H */
	kc.key = WMBoldSystemFontOfSize(bp.scr, WMFontPixelSize(bp.font) + 1);

	/* a column of boxes: what to do, the device's words, the code drawn, a hint, Cancel at the right */
	content = WMCreateWindowBox(kc.win);
	WMSetBoxBorderWidth(content, (unsigned)m);
	WMSetBoxSpacing(content, WMCompactSpacing);
	kc.heading = WMCreateLabel(content);
	WMSetLabelFont(kc.heading, kc.key);
	WMSetLabelTextAlignment(kc.heading, WACenter);
	WMSetLabelText(kc.heading, _("Type this code on the keyboard"));
	WMAddBoxWidget(content, kc.heading, False, True);

	kc.msg = WMCreateLabel(content);
	WMSetLabelWraps(kc.msg, True);
	WMSetLabelTextAlignment(kc.msg, WACenter);
	WMSetWidgetPreferredSize(kc.msg, (unsigned)WMLettersWidth(bp.font, WMFieldLetters), 0);
	WMAddBoxWidget(content, kc.msg, False, True);

	kc.digits = WMCreateView(WMWidgetView(content), NULL);
	WMSetViewPaintProc(kc.digits, paint_code, NULL);
	WMResizeView(kc.digits, CODE_W - 2 * m, DIGIT_H + 2 * DIGIT_PAD);	/* a drawing: its own size */
	WMAddBoxSubview(content, kc.digits, True, True, DIGIT_H + 2 * DIGIT_PAD, 0, 0);

	kc.hint = WMCreateLabel(content);
	WMSetLabelFont(kc.hint, bp.small);
	dim = WMSecondaryTextColor(bp.scr);
	WMSetLabelTextColor(kc.hint, dim);
	WMReleaseColor(dim);
	WMSetLabelTextAlignment(kc.hint, WACenter);
	WMSetLabelWraps(kc.hint, True);
	WMSetWidgetPreferredSize(kc.hint, (unsigned)WMLettersWidth(bp.font, WMFieldLetters), 0);
	WMAddBoxWidget(content, kc.hint, False, True);

	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	kc.cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(kc.cancel, _("Cancel"));
	WMSetButtonAction(kc.cancel, code_cancel, NULL);
	WMSetWidgetPreferredSize(kc.cancel, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(kc.cancel)), BUTTON_H);
	WMAddBoxWidget(row, kc.cancel, False, False);
	WMAddBoxWidget(content, row, False, True);

	WMCreateEventHandler(WMWidgetView(kc.win), KeyPressMask, code_key, NULL);
	WMRealizeWidget(kc.win);
	WMMapSubwidgets(kc.win);
	WMMapView(kc.digits);
	if (owner) {
		/* over the settings, in their middle */
		WMView *ov = WMWidgetView(owner);
		WMPoint pt = WMGetViewScreenPosition(ov);
		WMSize os = WMGetViewSize(ov);

		WMSetWindowInitialPosition(kc.win, pt.x + ((int)os.width - CODE_W) / 2,
					   pt.y + ((int)os.height - CODE_H) / 2);
	}
	WMMapWidget(kc.win);
}

static void code_hint(void)
{
	int n = (int)strlen(kc.code);
	char text[200];

	if (kc.told && kc.entered >= n) {
		WMSetLabelText(kc.hint, _("Now press Enter on the keyboard."));
	} else if (kc.told) {
		WMSetLabelText(kc.hint, _("Keep typing..."));
	} else if (kc.left > 0) {
		/* the keyboard does not tell what is typed: the time left is what is known */
		snprintf(text, sizeof(text), _("Waiting for the keyboard: %d seconds left"), kc.left);
		WMSetLabelText(kc.hint, text);
	} else {
		WMSetLabelText(kc.hint, _("Waiting for the keyboard..."));
	}
}

static void code_tick(void *data)
{
	(void)data;
	if (kc.left > 0)
		kc.left--;
	code_hint();
}

/* shown, or brought up to date as the digits are typed */
static void code_show(const char *path, const char *name, const char *code, int entered)
{
	char msg[300];

	if (kc.win == NULL) {
		code_create();
		kc.left = CODE_SECONDS;
		kc.timer = WMAddPersistentTimerHandler(1000, code_tick, NULL);
	}
	copy(kc.code, sizeof(kc.code), code);
	device_addr(path, kc.addr, sizeof(kc.addr));
	kc.entered = entered;
	if (entered > 0)
		kc.told = 1;
	if (entered < 0) {
		/* a PIN code: typed at its own pace, nothing to follow */
		snprintf(msg, sizeof(msg), _("To pair \"%s\", type these numbers on it, then press Enter."), name);
	} else {
		snprintf(msg, sizeof(msg),
			 _("To pair \"%s\", type these numbers on it, then press Enter. The keyboard may not show "
			   "anything while they are typed."), name);
	}
	WMSetLabelText(kc.msg, msg);
	code_hint();
	WMRedisplayView(kc.digits);
	WMRaiseWidget(kc.win);
}

static void agent_call(WMDBusMessage *call)
{
	const char *member = WMDBusMessageMember(call), *iface = WMDBusMessageInterface(call);
	WMPropList *args;
	char name[128], msg[400];

	if (iface == NULL || strcmp(iface, "org.bluez.Agent1") != 0 || member == NULL) {
		WMDBusReplyError(bp.agentBus, call, "org.freedesktop.DBus.Error.UnknownMethod", "");
		WMDBusFreeMessage(call);
		return;
	}
	if (strcmp(member, "Cancel") == 0 || strcmp(member, "Release") == 0) {
		dismiss_question();
		code_hide();
		WMDBusReply(bp.agentBus, call, "", NULL);
		WMDBusFreeMessage(call);
		return;
	}
	if (bp.question) {
		/* one question at a time */
		WMDBusReplyError(bp.agentBus, call, AGENT_REJECTED, "");
		WMDBusFreeMessage(call);
		return;
	}
	args = WMDBusMessageArguments(call);
	device_name(arg_string(args, 0), name, sizeof(name));
	bp.question = call;
	if (strcmp(member, "RequestAuthorization") == 0 || strcmp(member, "AuthorizeService") == 0) {
		/* pairing with nothing to compare (a mouse), or a service of a device not trusted */
		if (pairing_this(arg_string(args, 0))) {
			answer(NULL, NULL, NULL);
		} else {
			snprintf(msg, sizeof(msg), _("\"%s\" wants to connect to this computer. Allow it?"), name);
			ask(_("Bluetooth"), msg, _("Allow"), _("Deny"), device_icon(arg_string(args, 0)));
		}
	} else if (strcmp(member, "RequestConfirmation") == 0) {
		snprintf(msg, sizeof(msg), _("Does \"%s\" show the number %06lu?"), name,
			 strtoul(arg_string(args, 1), NULL, 10));
		ask(_("Pair Device"), msg, _("Pair"), _("Cancel"), device_icon(arg_string(args, 0)));
	} else if (strcmp(member, "RequestPinCode") == 0) {
		snprintf(msg, sizeof(msg), _("Type the PIN code of \"%s\" (often 0000 or 1234):"), name);
		bp.questionInput = WMShowInputPanel(bp.scr, bp.owner, _("Pair Device"), msg, "", _("Pair"), _("Cancel"),
						    pin_typed, NULL);
		input_picture(bp.questionInput, device_icon(arg_string(args, 0)));
	} else if (strcmp(member, "RequestPasskey") == 0) {
		snprintf(msg, sizeof(msg), _("Type the number \"%s\" shows:"), name);
		bp.questionInput = WMShowInputPanel(bp.scr, bp.owner, _("Pair Device"), msg, "", _("Pair"), _("Cancel"),
						    passkey_typed, NULL);
		input_picture(bp.questionInput, device_icon(arg_string(args, 0)));
	} else if (strcmp(member, "DisplayPasskey") == 0 || strcmp(member, "DisplayPinCode") == 0) {
		/* a keyboard: the number typed on it, then Enter; told again at each key typed */
		char code[16];
		int entered = -1;

		if (strcmp(member, "DisplayPasskey") == 0) {
			snprintf(code, sizeof(code), "%06lu", strtoul(arg_string(args, 1), NULL, 10) % 1000000);
			entered = (int)strtoul(arg_string(args, 2), NULL, 10);
		} else {
			copy(code, sizeof(code), arg_string(args, 1));
		}
		snprintf(msg, sizeof(msg), _("Type %s on \"%s\", then Enter"), code, name);
		if (bp.status)
			WMSetLabelText(bp.status, msg);
		code_show(arg_string(args, 0), name, code, entered);
		answer(NULL, NULL, NULL);
	} else {
		answer("org.freedesktop.DBus.Error.UnknownMethod", NULL, NULL);
	}
	if (args)
		WMReleasePropList(args);
}

static void agent_readable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(bp.agentBus);

		if (m == NULL) {
			agent_stop();	/* the bus is gone */
			return;
		}
		if (WMDBusMessageIsCall(m) && WMDBusMessagePath(m) && strcmp(WMDBusMessagePath(m), AGENT_PATH) == 0) {
			agent_call(m);	/* it keeps the call until it is answered */
			continue;
		}
		if (WMDBusMessageIsError(m))
			fprintf(stderr, "waybluetooth: BlueZ did not take the agent\n");
		WMDBusFreeMessage(m);
	} while (bp.agentBus && WMDBusQueued(bp.agentBus));
}

static void agent_start(void)
{
	WMPropList *path, *caps, *args;

	if (bp.agentBus)
		return;
	bp.agentBus = WMDBusOpenSystem();
	if (bp.agentBus == NULL)
		return;
	path = WMCreatePLString(AGENT_PATH);
	caps = WMCreatePLString("KeyboardDisplay");	/* it shows numbers and has them typed */
	args = WMCreatePLArray(path, caps, NULL);
	WMDBusCall(bp.agentBus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", "os", args);
	WMReleasePropList(args);
	args = WMCreatePLArray(path, NULL);
	WMDBusCall(bp.agentBus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", "o", args);
	WMReleasePropList(args);
	WMReleasePropList(caps);
	WMReleasePropList(path);
	bp.agentInput = WMAddInputHandler(WMDBusFD(bp.agentBus), WIReadMask, agent_readable, NULL);
}

static void agent_stop(void)
{
	if (bp.agentBus == NULL)
		return;
	dismiss_question();
	code_hide();
	if (bp.agentInput) {
		WMDeleteInputHandler(bp.agentInput);
		bp.agentInput = NULL;
	}
	WMDBusClose(bp.agentBus);	/* BlueZ unregisters the agent of a client that left */
	bp.agentBus = NULL;
}

/* --- the devices ----------------------------------------------------------------- */

/* the device's own picture on a panel about it, not the application's */
static void device_picture(WMAlertPanel *panel, const char *icon)
{
	WMPixmap *pix = icon && *icon ? WMCreatePixmapFromIconName(bp.scr, icon, WMPanelIconSize) : NULL;

	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(bp.scr, "bluetooth", WMPanelIconSize);
	if (panel && pix)
		WMSetLabelImage(panel->iLbl, pix);
	if (pix)
		WMReleasePixmap(pix);
}

/* how setting it up ended, said in a panel over the settings */
static void tell(const char *title, const char *fmt, const char *why)
{
	char msg[400];

	snprintf(msg, sizeof(msg), fmt, bp.name, why ? why : "");
	device_picture(WMShowAlertPanel(bp.scr, bp.owner, title, msg, _("OK"), NULL, NULL, NULL, NULL), bp.icon);
}

static void connected(int ok, const char *why)
{
	int setup = bp.settingUp;

	bp.settingUp = 0;
	/* a keyboard or a mouse is connected by the pairing itself already */
	if (!ok && strstr(why, "AlreadyConnected"))
		ok = 1;
	if (ok) {
		set_status(_("Connected to %s"), bp.name);
		if (setup)
			tell(_("Device Connected"), _("\"%s\" is connected and ready to use."), NULL);
	} else {
		set_status(_("Could not connect: %s"), why);
		if (setup)
			tell(_("Could Not Connect"), _("\"%s\" was paired, but could not connect: %s"), why);
	}
}

static void connect_now(void)
{
	const char *args[] = { "connect", bp.addr, NULL };

	job_start(_("Connecting to %s"), bp.name, args, connected);
}

/*
 * A device may pair under another address than the one it was found at (a keyboard
 * that tells its own one while pairing): BlueZ has it there, the one asked for is
 * gone. What follows (trust, connect, the selection) goes to the device paired.
 */
static void follow_address(void)
{
	static BtState now;
	int i, found = -1;

	bt_read(&now);
	for (i = 0; i < now.ndev; i++) {
		if (strcasecmp(now.dev[i].addr, bp.addr) == 0)
			return;	/* still there */
		if (now.dev[i].paired && strcmp(now.dev[i].name, bp.name) == 0 && found < 0)
			found = i;
	}
	if (found >= 0)
		copy(bp.addr, sizeof(bp.addr), now.dev[found].addr);
}

static void paired(int ok, const char *why)
{
	const char *trust[] = { "trust", bp.addr, NULL };
	int status, canceled = bp.canceled;

	bp.pairing = 0;
	bp.canceled = 0;
	code_hide();	/* typed and Enter pressed, or not in time */
	if (!ok) {
		bp.settingUp = 0;
		set_status(_("Could not pair: %s"), why);
		if (!canceled)
			tell(_("Could Not Pair"), _("\"%s\" could not be paired: %s"), why);
		return;
	}
	follow_address();
	set_status(_("Paired with %s"), bp.name);
	/* trusted: it may connect by itself from now on, without asking each time */
	free(cmd_run("bluetoothctl", trust, 0, &status));
	connect_now();
}

static void connect_device(WMWidget *self, void *data)
{
	const BtDevice *d = selected();

	(void)self;
	(void)data;
	if (d == NULL || d->connected || !bt_valid_addr(d->addr))
		return;
	copy(bp.addr, sizeof(bp.addr), d->addr);
	copy(bp.name, sizeof(bp.name), d->name);
	copy(bp.icon, sizeof(bp.icon), d->icon);
	bp.settingUp = 0;
	bp.canceled = 0;
	if (d->paired) {
		connect_now();
		return;
	}
	{
		/* paired first: what BlueZ asks meanwhile, the panel's agent answers */
		const char *args[] = { "pair", bp.addr, NULL };

		agent_start();
		bp.pairing = job_start(_("Pairing with %s"), bp.name, args, paired);
		bp.settingUp = bp.pairing;
	}
}

static void disconnect_device(WMWidget *self, void *data)
{
	const BtDevice *d = selected();

	(void)self;
	(void)data;
	if (d == NULL || !d->connected || !bt_valid_addr(d->addr))
		return;
	copy(bp.addr, sizeof(bp.addr), d->addr);
	copy(bp.name, sizeof(bp.name), d->name);
	{
		const char *args[] = { "disconnect", bp.addr, NULL };

		job_start(_("Disconnecting %s"), bp.name, args, said);
	}
}

static void remove_answer(WMAlertPanel *panel, int result, void *data)
{
	const char *args[] = { "remove", bp.addr, NULL };

	(void)panel;
	(void)data;
	if (result == WAPRDefault && bt_valid_addr(bp.addr))
		job_start(_("Removing %s"), bp.name, args, said);
}

static void remove_device(WMWidget *self, void *data)
{
	const BtDevice *d = selected();
	char msg[300];

	(void)self;
	(void)data;
	if (d == NULL)
		return;
	copy(bp.addr, sizeof(bp.addr), d->addr);
	copy(bp.name, sizeof(bp.name), d->name);
	snprintf(msg, sizeof(msg), _("Remove \"%s\"? It will have to be set up again to be used."), d->name);
	device_picture(WMShowAlertPanel(bp.scr, bp.owner, _("Remove Device"), msg, _("Remove"), _("Cancel"), NULL,
					remove_answer, NULL), d->icon);
}

/* --- the list drawn ---------------------------------------------------------------- */

static WMColor *ink(int state, int dim)
{
	if (state & WLDSSelected)
		return WMSelectedTextColor(bp.scr);
	return dim ? WMDisabledTextColor(bp.scr) : WMTextColor(bp.scr);
}

static void text_at(WMPainter *p, WMFont *font, WMColor *color, int x, int y, const char *s)
{
	WMPaintString(p, font, color, x, y, s, (int)strlen(s));
}

static void draw_device(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	const BtDevice *d = index < bp.shown.ndev ? &bp.shown.dev[index] : NULL;
	WMColor *back = (state & WLDSSelected) ? WMSelectedColor(bp.scr) : NULL, *main, *dim, *dotc;
	int x = r->pos.x, y = r->pos.y, h = (int)r->size.height, right = x + (int)r->size.width - ROW_INSET, w;
	char line[160];

	(void)text;
	WMPaintFillRect(p, back ? back : WMGetWidgetBackgroundColor(list), x, y, r->size.width, r->size.height);
	if (back)
		WMReleaseColor(back);
	if (d == NULL)
		return;
	main = ink(state, 0);
	dim = ink(state, 1);
	/* a dot, lit (the accent) when connected */
	dotc = d->connected ? ((state & WLDSSelected) ? WMSelectedTextColor(bp.scr) : WMAccentColor(bp.scr)) :
		WMDisabledTextColor(bp.scr);
	WMPaintCapsule(p, dotc, x + DOT_X, y + h / 2.0, x + DOT_X, y + h / 2.0, DOT_R);
	WMReleaseColor(dotc);
	/* the name, its kind under it */
	text_at(p, d->connected ? bp.bold : bp.font, main, x + NAME_X, y + LINE_INSET, d->name);
	text_at(p, bp.small, dim, x + NAME_X, y + h - (int)WMFontHeight(bp.small) - LINE_INSET, _(bt_kind(d->icon)));
	/* its state on the right */
	if (d->connected && d->battery >= 0)
		snprintf(line, sizeof(line), _("Connected   %d%%"), d->battery);
	else
		snprintf(line, sizeof(line), "%s", d->connected ? _("Connected") : d->paired ? _("Not connected") : _("Not set up"));
	w = WMWidthOfString(bp.small, line, (int)strlen(line));
	text_at(p, bp.small, d->connected ? main : dim, right - w, y + (h - (int)WMFontHeight(bp.small)) / 2, line);
	WMReleaseColor(main);
	WMReleaseColor(dim);
}

/* --- what is shown ---------------------------------------------------------------- */

static void show_info(void)
{
	const BtDevice *d = selected();
	char text[400], battery[32] = "";

	if (d == NULL) {
		WMSetLabelText(bp.info, bp.shown.ndev ? "" :
			       _("No devices yet. Put the device in pairing mode, then Search."));
		return;
	}
	if (d->battery >= 0)
		snprintf(battery, sizeof(battery), _("     Battery  %d%%"), d->battery);
	snprintf(text, sizeof(text), _("%s  (%s)\nAddress  %s%s\n%s%s%s"), d->name, _(bt_kind(d->icon)), d->addr, battery,
		 d->paired ? _("Paired") : _("Not paired"), d->trusted ? _(", trusted") : "", d->blocked ? _(", blocked") : "");
	WMSetLabelText(bp.info, text);
}

static void show_state(void)
{
	char text[200];

	if (!bp.st.present) {
		WMSetLabelText(bp.state, cmd_have("bluetoothctl") ? _("No Bluetooth adapter (or bluetoothd not running)") :
			       _("bluetoothctl is not installed (BlueZ)"));
		WMSetButtonText(bp.visible, _("Visible"));
		return;
	}
	snprintf(text, sizeof(text), _("Visible as \"%s\""), bp.st.alias);
	WMSetButtonText(bp.visible, text);
	if (!bp.st.powered)
		WMSetLabelText(bp.state, bp.st.rfkilled ? _("Off (blocked by a key or airplane mode)") : _("Off"));
	else if (btpanel_searching() || bp.st.discovering)
		WMSetLabelText(bp.state, _("Searching for devices..."));
	else
		WMSetLabelText(bp.state, _("On"));
}

static void update_buttons(void)
{
	const BtDevice *d = selected();
	int on = bp.st.present && bp.st.powered, busy = cmdjob_busy();

	if (bp.host == NULL)
		return;	/* the page it was in is gone */

	WMSetButtonEnabled(bp.power, bp.st.present && !busy);
	WMSetButtonEnabled(bp.visible, on && !busy);
	WMSetButtonEnabled(bp.connect, on && d && !d->connected && !busy);
	WMSetButtonEnabled(bp.disconnect, on && d && d->connected && !busy);
	WMSetButtonEnabled(bp.remove, bp.st.present && d && (d->paired || d->trusted) && !busy);
	WMSetButtonEnabled(bp.search, on);
	WMSetButtonText(bp.search, btpanel_searching() ? _("Stop") : _("Search"));
}

/* the list again, the device chosen kept (known by its address) and the scroll */
static void fill_list(void)
{
	Bool chosen = selected() != NULL;
	int i;

	bp.shown = bp.st;
	bp.haveShown = 1;
	WMBeginListUpdate(bp.list);
	WMClearList(bp.list);
	for (i = 0; i < bp.shown.ndev; i++)
		WMSetListItemKey(WMAddListItem(bp.list, bp.shown.dev[i].name), bp.shown.dev[i].addr);
	WMEndListUpdate(bp.list);
	/* the one chosen went to another address (paired under its own): chosen there */
	for (i = 0; i < bp.shown.ndev && chosen && WMGetListSelectedItemRow(bp.list) < 0; i++)
		if (strcmp(bp.shown.dev[i].addr, bp.addr) == 0)
			WMSelectListItem(bp.list, i);
}

static void refresh(void)
{
	if (bp.host == NULL)
		return;
	bt_read(&bp.st);
	if (!bp.haveShown || memcmp(&bp.st, &bp.shown, sizeof(bp.st)) != 0)
		fill_list();
	WMSetButtonSelected(bp.power, bp.st.powered);
	WMSetButtonSelected(bp.visible, bp.st.discoverable);
	show_state();
	show_info();
	update_buttons();
}

static void service_changed(void *data)
{
	(void)data;
	refresh();	/* also while a job runs: what a search finds comes in */
}

static void follow_service(int on)
{
	if (!on) {
		W_UnwatchService(bp.watch);
		bp.watch = NULL;
	} else if (bp.watch == NULL) {
		bp.watch = W_WatchService("org.bluez", REST_MS, service_changed, NULL);
	}
}

static void selection_changed(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	show_info();
	update_buttons();
}

static void close_window(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	stop_search();
	agent_stop();
	if (bp.quitOnClose)
		exit(EXIT_SUCCESS);
	follow_service(0);
	WMUnmapWidget(bp.win);
}

/* --- the window ----------------------------------------------------------------- */

static WMButton *button(const char *text, WMAction *action)
{
	WMButton *b = WMCreateButton(bp.host, WBTMomentaryPush);

	WMSetButtonText(b, text);
	WMSetButtonAction(b, action, NULL);
	return b;
}

static WMLabel *label(WMFont *font)
{
	WMLabel *l = WMCreateLabel(bp.host);

	WMSetLabelWraps(l, True);
	WMSetLabelTextAlignment(l, WALeft);
	if (font)
		WMSetLabelFont(l, font);
	return l;
}


/* everything placed for the size of the window (resized, maximized): the list takes the room */
/* the boxes at the host's size */
static void relayout(void)
{
	if (bp.box == NULL)
		return;
	if (bp.win == NULL && bp.list) {
		/* in another program's page: at least WMConnectionListHeight, growing with the page by
		 * the room the rest of the panel leaves (more devices shown when maximized) */
		int listH = (int)WMGetWidgetPreferredSize(bp.list).height;
		int rest = (int)WMGetWidgetPreferredSize(bp.box).height - listH;
		int h = WMAX(WMConnectionListHeight, (int)WMWidgetHeight(bp.host) - rest);

		if (h != listH)
			WMSetWidgetPreferredSize(bp.list, (unsigned)WMLettersWidth(bp.font, WMListLetters), (unsigned)h);
	}
	WMResizeWidget(bp.box, WMWidgetWidth(bp.host), WMWidgetHeight(bp.host));
	WMRelayoutBox(bp.box);
}

static void window_resized(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	relayout();
}

/* the switches, the list and the buttons, in the language of the session */
/* a button 84 wide at least, wider when its text needs it */
static WMButton *sized(WMButton *b)
{
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(b)), BUTTON_H);
	return b;
}

/*
 * Rows of libwings' boxes: the switch and the state, Visible, the devices
 * taking the height, their buttons (Search at the right), what the device
 * is, the status and Close; measured from their texts.
 */
static void create_contents(void)
{
	WMBox *row;

	if (bp.win)
		WMSetWindowTitle(bp.win, _("Bluetooth Settings"));
	bp.box = WMCreateColumnBox(bp.host);
	WMSetBoxSpacing(bp.box, WMCompactSpacing);
	/* in another program's page: the margin of the network panel's pages (their box's border and
	 * their inset in the tab), so the lists of both line up */
	WMSetBoxBorderWidth(bp.box, bp.win ? WMLargeSpacing : WMDefaultSpacing + 2);
	WMSetViewExpandsToParent(WMWidgetView(bp.box), 0, 0, 0, 0);
	WMMapWidget(bp.box);

	row = WMCreateRowBox(bp.box);
	bp.power = WMCreateButton(bp.host, WBTSlideSwitch);
	WMSetButtonText(bp.power, _("Bluetooth"));
	WMSetButtonAction(bp.power, power_toggle, NULL);
	WMAddBoxWidget(row, bp.power, False, False);
	bp.state = label(bp.bold);
	WMSetLabelTextAlignment(bp.state, WARight);
	WMSetWidgetPreferredSize(bp.state, (unsigned)WMLettersWidth(bp.font, STATE_LETTERS), 0);
	WMAddBoxWidget(row, bp.state, True, True);
	WMAddBoxWidget(bp.box, row, False, True);
	bp.visible = WMCreateButton(bp.host, WBTSlideSwitch);
	WMSetButtonText(bp.visible, _("Visible"));
	WMSetButtonAction(bp.visible, visible_toggle, NULL);
	WMSetBalloonTextForView(_("Other devices can find this computer while it is on"), WMWidgetView(bp.visible));
	WMAddBoxWidget(bp.box, bp.visible, False, True);
	WMAddBoxSpace(bp.box, WMSmallSpacing, False);
	bp.heading = label(bp.bold);
	WMSetLabelText(bp.heading, _("Devices"));
	WMAddBoxWidget(bp.box, bp.heading, False, True);

	bp.list = WMCreateList(bp.host);
	WMSetListUserDrawProc(bp.list, draw_device);
	WMSetListUserDrawItemHeight(bp.list, ROW_H);
	WMSetListAction(bp.list, selection_changed, NULL);
	WMSetListDoubleAction(bp.list, connect_device, NULL);
	/* its own window: the list takes the height there is; in another program's page as tall
	 * as the network panel's lists */
	WMSetWidgetPreferredSize(bp.list, (unsigned)WMLettersWidth(bp.font, WMListLetters),
				 bp.win ? LIST_ROWS * ROW_H : WMConnectionListHeight);
	WMAddBoxWidget(bp.box, bp.list, bp.win != NULL, True);

	row = WMCreateRowBox(bp.box);
	WMSetBoxSpacing(row, WMCompactSpacing);
	bp.connect = sized(button(_("Connect"), connect_device));
	WMAddBoxWidget(row, bp.connect, False, False);
	bp.disconnect = sized(button(_("Disconnect"), disconnect_device));
	WMAddBoxWidget(row, bp.disconnect, False, False);
	bp.remove = sized(button(_("Remove"), remove_device));
	WMAddBoxWidget(row, bp.remove, False, False);
	WMAddBoxSpace(row, 0, True);
	bp.search = sized(button(_("Search"), search));
	{
		static char tip[96];

		snprintf(tip, sizeof(tip), _("Look for devices in pairing mode for %s seconds"), SEARCH_SECONDS);
		WMSetBalloonTextForView(tip, WMWidgetView(bp.search));
	}
	WMAddBoxWidget(row, bp.search, False, False);
	WMAddBoxWidget(bp.box, row, False, True);
	bp.info = label(bp.font);
	WMSetWidgetPreferredSize(bp.info, (unsigned)WMLettersWidth(bp.font, INFO_LETTERS), 0);
	WMAddBoxWidget(bp.box, bp.info, False, True);

	row = WMCreateRowBox(bp.box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	bp.status = label(bp.small);
	WMSetWidgetPreferredSize(bp.status, (unsigned)WMLettersWidth(bp.font, INFO_LETTERS), 0);
	WMAddBoxWidget(row, bp.status, True, True);
	bp.close = bp.win ? sized(button(_("Close"), close_window)) : NULL;
	if (bp.close)
		WMAddBoxWidget(row, bp.close, False, False);
	WMAddBoxWidget(bp.box, row, False, True);
	relayout();
}

static WMHandlerID remakeTimer;

/*
 * Another language saved in WPrefs, or other system fonts (libwings posted it): the
 * same window, its contents made again in it; the devices shown again.
 */
static void remake_contents(void *data)
{
	(void)data;
	remakeTimer = NULL;
	if (bp.win == NULL)
		return;
	WMDestroyWidget(bp.box);	/* every row and widget of it */
	bp.box = NULL;
	bp.status = NULL;
	create_contents();
	WMRealizeWidget(bp.win);
	WMMapSubwidgets(bp.win);
	bp.haveShown = 0;	/* the list filled again */
	refresh();
}

/* the language and the fonts change together: made again once */
static void texts_changed(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	if (remakeTimer == NULL)
		remakeTimer = WMAddTimerHandler(0, remake_contents, NULL);
}

static void make_fonts(void)
{
	if (bp.font)
		return;
	/* the user's text size; the small text a step under it */
	{
		WMFont *sys = WMDefaultSystemFont(bp.scr);
		int textSize = WMFontPixelSize(sys);

		WMReleaseFont(sys);
		bp.font = WMSystemFontOfSize(bp.scr, textSize);
		bp.bold = WMBoldSystemFontOfSize(bp.scr, textSize);
		bp.small = WMSystemFontOfSize(bp.scr, textSize - SMALLER_TEXT);
	}
}

static void create_window(void)
{
	make_fonts();
	bp.win = WMCreateWindow(bp.scr, "WayBluetoothSettings");
	bp.owner = bp.win;
	bp.host = (WMWidget *)bp.win;
	WMResizeWidget(bp.win, WIN_W, WIN_H);
	WMSetWindowMinSize(bp.win, WIN_W, WIN_H);	/* larger as wanted: maximized, everything follows */
	WMSetWindowCloseAction(bp.win, close_window, NULL);
	create_contents();
	WMSetViewNotifySizeChanges(WMWidgetView(bp.win), True);
	WMAddNotificationObserver(window_resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(bp.win));
	WMAddNotificationObserver(texts_changed, &bp, WMLanguageDidChangeNotification, NULL);
	WMAddNotificationObserver(texts_changed, &bp, WMSystemFontsDidChangeNotification, NULL);
	WMRealizeWidget(bp.win);
	WMMapSubwidgets(bp.win);
}

void btpanel_show(WMScreen *scr, int quit_on_close)
{
	bp.scr = scr;
	bp.quitOnClose = quit_on_close;
	if (bp.win == NULL)
		create_window();
	follow_service(1);	/* before the first look: nothing missed between */
	refresh();
	agent_start();
	WMMapWidget(bp.win);
	WMRaiseWidget(bp.win);
}

/* one window at a time: a second waybluetooth --settings leaves */
static int single_instance(void)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[512];
	int fd;

	snprintf(path, sizeof(path), "%s/waybluetooth-settings.lock", dir && *dir ? dir : "/tmp");
	fd = open(path, O_RDWR | O_CREAT, 0600);
	if (fd < 0)
		return 1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	return lockf(fd, F_TLOCK, 0) == 0;	/* kept open (and locked) while it runs */
}

int btpanel_main(int argc, char **argv)
{
	WMScreen *scr;

	if (!single_instance()) {
		fprintf(stderr, "waybluetooth: the Bluetooth Settings are open already\n");
		return EXIT_SUCCESS;
	}
	signal(SIGPIPE, SIG_IGN);
	WMInitializeApplication("WayBluetoothSettings", &argc, argv);
	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fprintf(stderr, "waybluetooth: cannot open the display\n");
		return EXIT_FAILURE;
	}
	/* a dockapp's settings: the tabs of the preferences (WPrefs) */
	WMSetDefaultTabViewType(scr, WTTopTabsUnderline);
	btpanel_show(scr, 1);
	WMScreenMainLoop(scr);
	return EXIT_SUCCESS;
}

/* --- inside another program (a page of WPrefs) ------------------------------------ */

void btpanel_embed(WMScreen *scr, WMWindow *owner, WMWidget *host)
{
	if (bp.win)
		return;	/* the window of its own is open in this program */
	bp.scr = scr;
	bp.owner = owner;
	bp.host = host;
	bp.quitOnClose = 0;
	bp.haveShown = 0;
	make_fonts();
	create_contents();
	WMMapSubwidgets(bp.host);
}

void btpanel_layout(void)
{
	if (bp.host && !bp.win)
		relayout();
}

void btpanel_active(int on)
{
	if (bp.host == NULL || bp.win)
		return;
	if (!on) {
		stop_search();
		agent_stop();
		follow_service(0);
		return;
	}
	follow_service(1);	/* before the first look: nothing missed between */
	refresh();
	agent_start();
}

void btpanel_release(void)
{
	if (bp.win)
		return;
	btpanel_active(0);
	bp.host = NULL;
	bp.status = NULL;
	bp.list = NULL;
}
