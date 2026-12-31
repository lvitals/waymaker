/*
 * wdm-greeter -- the login screen of Waymaker, a libwings program
 *
 * What a login screen has, in the look of WINGs:
 *
 *   - the people of the computer, with their pictures and full names
 *     (WAccounts.h), "Not listed?" to type a name; or no list at all
 *     (DisableUserList);
 *   - the password asked as PAM asks it, a fingerprint or a smart card
 *     when they are enabled (a choice of the way when there are several),
 *     an expired password changed there, the messages of PAM shown;
 *     Caps Lock on said; the eye at the end of the field shows the
 *     password or hides it; back to the list after AllowedFailures wrong
 *     attempts;
 *   - the session (Waymaker or any other installed), the language (icons at
 *     the left of the bar, their menus) and the keyboard layout to log in
 *     with, each person's last ones chosen at first; the layout is the one
 *     of the person's Waymaker (KeyboardLayout), and it is the compositor's
 *     at once: the password typed as the person types;
 *   - the keyboard everywhere: Tab and Shift+Tab from one control to the
 *     next, the arrows in the list, Return chooses, Escape back to the list,
 *     F12 the power menu, F11 the accessibility one, Super+Space the next
 *     layout; the power button asks to power off when Waymaker's
 *     PowerButtonAction says Interactive (the compositor gives it to us);
 *   - the banner, the logo, the computer's name; the clock and the date;
 *     the battery (only a computer that has one: its level, the mains or
 *     not); the power menu (suspend, hibernate, restart, power off) unless
 *     DisableRestartButtons, each asked first in a panel of its own (its
 *     icon, the question, Cancel and the action) that takes the place of the
 *     login, one fading into the other; a timed login counting down;
 *   - the accessibility menu (WAccessibility.h): high contrast, large
 *     text, the screen reader, the screen keyboard, visual alerts, sticky,
 *     slow and bounce keys; Super+Alt+S turns the screen reader on or
 *     off, Super+Alt+8 the large text, Super+Alt+K the screen keyboard;
 *     what is chosen stays for the next time (WDMGreeter), but sticky, slow
 *     and bounce keys only while the screen shows (the settings turn them on);
 *   - the list and the password: one fades into the other, each as tall
 *     as what it shows and in the middle, the one coming rising a little; the screen
 *     keyboard slides up from the bottom, the panel rising with it;
 *   - the keyboard on the screen (WMKeyboardView), shown when the screen
 *     is touched (ScreenKeyboard = Touch), always, or never; fingers work
 *     everywhere (libwings' touch.c);
 *   - the background of the desktop (the WorkspaceBack the person chose in
 *     Waymaker) and the theme of their programs (the colors and the fonts
 *     of WMGLOBAL), those of the person highlighted in the list or chosen,
 *     else of the one who logged in last, changed as soon as another one
 *     is; or the background of the settings (Background).
 *
 * It only asks and tells: the daemon (wdm) authenticates and starts the
 * session; when it does, this program is ended with its compositor.
 *
 *   wdm-greeter                 under the daemon (WDM_SOCKET)
 *   wdm-greeter --nested        in a window (wdm --nested)
 *   wdm-greeter --demo          in a window, without a daemon: the password is "demo"
 *   wdm-greeter -snapshot FILE [WxH [USER]]   drawn off screen to a PNG (tests); USER: the password asked,
 *                               :suspend :hibernate :restart :poweroff: that question asked
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wdm.h"

#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>
#include <WINGs/WAccessibility.h>
#include <WINGs/WAccounts.h>
#include <WINGs/WCmdRun.h>
#include <WINGs/WPowerSupply.h>
#include <WINGs/WVirtualKeyboard.h>

#include <ctype.h>
#include <dirent.h>
#include <locale.h>
#include <stdint.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WINDOW_W 1024	/* --nested, --demo: a window of this size */
#define WINDOW_H 720
#define PANEL_LETTERS 42	/* the panels' width (the list, the password, a power action): letters of the font */
#define CHOICE_LETTERS 14	/* Cancel and Sign In: at least this wide */
#define EYE_SIZE 16	/* the eye at the end of the password */
#define FRAME_MS 16	/* a frame of the animations */
#define MONITORS_SETTLE_MS 100	/* a monitor plugged in is several changes in a row: placed once after them */
#define OTHERS_LATE_MS 2000	/* the other monitors' backgrounds at the latest after this */
#define PANEL_FADE_MS 240	/* the list and the password: one fades into the other */
#define LEAVE_FADE_MS 300	/* signed in: the panel and the bar fade out */
#define BACK_FADE_MS 450	/* another person's background: it fades in over the one before */
#define THEME_FADE_MS 360	/* another person's theme: the panels fade out, and in again in its colors */
#define PANEL_RISE 18	/* the panel coming rises this much as it appears */
#define KEYBOARD_SLIDE_MS 260	/* the screen keyboard slides up from the bottom, and down */
#define AVATAR_SIZE 56	/* in the list */
#define AVATAR_LARGE 96	/* beside the password */
#define POWER_ICON_SIZE 64	/* the action asked: suspend, restart... */
#define POWER_ACTIONS 4	/* suspend, hibernate, restart, power off */
#define LOGO_SIZE 64
#define TITLE_PIXELS 20	/* the computer's name */
#define PERSON_PIXELS 16	/* a person's name in the list */
#define NAME_PIXELS 22	/* the person's name beside the password */
#define CLOCK_PIXELS 16
#define TEXT_LARGER 0.15	/* the text of the login screen: this much larger than the desktop's */
#define TEXT_LARGER_MIN 2	/* and at least these pixels */
#define DEFAULT_FONT_SIZE 12	/* libwings' own, without DefaultFontSize */
#define BAR_INSET 2	/* the bar's widgets inside its relief by this */
#define BATTERY_W 20	/* the battery drawn in the bar: its body */
#define BATTERY_H 10
#define BATTERY_TIP 2	/* its tip, at the right */
#define BOLT_W 7	/* the lightning of a battery charging, at its left */
#define BATTERY_LOW 15	/* at or under this percent: drawn red */
#define ROW_PADDING 6
#define ROW_HEIGHT (AVATAR_SIZE + 2 * ROW_PADDING)
#define LIST_ROWS 1	/* the list at most this many rows high, and half of the next one: the others scroll */
#define CLOCK_INTERVAL 1000
#define BATTERY_INTERVAL 30000
#define TIMED_INTERVAL 1000
#define LARGE_TEXT_ZOOM 1.5
#define ICON_SIZE 20
#define MAX_TEXT 256
#define MAX_BANNER 4096
#define MAX_LAYOUTS 16
#define MAX_LANGUAGES 256
#define LAYOUT_SEPARATORS ", "
#define DEMO_PASSWORD "demo"
#define DEFAULT_BACKGROUND "(solid, \"#505075\")"
#define UTF8_SUFFIXES ".utf8 .UTF-8"
#define PERCENT_UNKNOWN UINT64_MAX
#define SNAPSHOT_ROUNDS 4	/* event loop turns before a snapshot: the demo's prompt arrives */

extern const WMCatalog WDMCatalogs[];

int wdm_debugging;

void wdm_log(const char *fmt, ...)
{
	va_list ap;

	fputs("wdm-greeter: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

void wdm_debug(const char *fmt, ...)
{
	(void)fmt;
}

typedef struct {
	WMUserAccount *account;
	WMPixmap *avatar, *large;
} Person;

typedef enum { MODE_DAEMON, MODE_NESTED, MODE_DEMO, MODE_SNAPSHOT } Mode;

enum { A11Y_CONTRAST, A11Y_LARGE, A11Y_READER, A11Y_KEYBOARD, A11Y_VISUAL, A11Y_STICKY, A11Y_SLOW, A11Y_BOUNCE, A11Y_COUNT };

static const char *const a11yKeys[A11Y_COUNT] = { "HighContrast", "LargeText", "ScreenReader", "ScreenKeyboard",
						   "VisualAlerts", "StickyKeys", "SlowKeys", "BounceKeys" };
static const char *const a11yTitles[A11Y_COUNT] = { N_("High Contrast"), N_("Large Text"), N_("Screen Reader"),
						     N_("Screen Keyboard"), N_("Visual Alerts"), N_("Sticky Keys"),
						     N_("Slow Keys"), N_("Bounce Keys") };

static const char *const methods[] = { "password", "fingerprint", "smartcard" };
static const char *const methodKeys[] = { "EnablePasswordAuthentication", "EnableFingerprintAuthentication",
					   "EnableSmartcardAuthentication" };
static const char *const methodTitles[] = { N_("Password"), N_("Fingerprint"), N_("Smart Card") };
#define NMETHODS ((int)(sizeof(methods) / sizeof(methods[0])))

/* a window of the background (the login's, another monitor's): its picture at its size */
typedef struct {
	WMFrame *frame;
	WMPixmap *now;	/* of backTexture */
	WMPixmap *before;	/* of the person before, fading out under now (backT < 1) */
	unsigned w, h;
	unsigned gen;	/* the backGen now was made for */
} Back;

static struct {
	Mode mode;
	WMScreen *scr;
	WMWindow *win;
	WMFrame *back;
	WMPropList *backTexture;
	unsigned backGen;	/* backTexture's: made again in each window when it changes */
	double backT;	/* the fade from the background before to backTexture's: 0 ... 1 done */
	WMPropList *theme;	/* the person's (users/NAME/Theme), worn over our own WMGLOBAL; NULL: ours */
	WMPropList *nextTheme;	/* fading to it: worn when the panels are out of sight */
	Bool themeWaits;	/* nextTheme is to be worn (it may be NULL: ours) */
	double themeOut;	/* how far the panels and the bar faded out for another theme: 0 ... 1 */

	/* the top bar */
	WMFrame *bar;
	WMButton *sessionBtn, *languageBtn, *a11yBtn, *powerBtn, *keyboardBtn;
	WMMenu *sessionMenu, *languageMenu;
	WMLabel *clock;
	WMWidget *battery;	/* drawn: its level, charging or not, the percent */
	int batteryPercent;	/* -1: no battery known */
	Bool batteryCharging;
	WMPopUpButton *layoutPop;
	WMMenu *a11yMenu, *powerMenu;
	PowerSupply *power;

	/* the list */
	WMFrame *listPanel;
	WMBox *barBox;	/* the bar's: what is at its left, the clock, what is at its right */
	WMBox *listBox;
	WMLabel *logo, *title, *banner, *timedLabel;
	WMList *list;
	WMFont *personFont;	/* the names in the list */
	WMButton *notListed;

	/* the password */
	WMFrame *authPanel;
	WMBox *authBox;
	WMLabel *avatar, *name, *prompt, *note;
	WMTextField *field;
	WMButton *backBtn, *signIn;
	WMPopUpButton *methodPop;

	/* the power action asked: in the place of the login, until confirmed or cancelled */
	WMFrame *powerPanel;
	WMBox *powerBox;
	WMLabel *powerIcon, *powerTitle, *powerText;
	WMButton *powerCancel, *powerOk;
	int powerAsked;	/* powers[]: the one asked */
	WMFrame *powerReturn;	/* the panel it took the place of */
	WMMenuItem *a11yItems[A11Y_COUNT];	/* the accessibility menu's, by A11Y_ (NULL: not offered) */
	WMMenuItem *powerItems[POWER_ACTIONS];	/* the power menu's, by powers[] (NULL: not offered) */
	Bool revealed;	/* the password shown (the eye at the end of the field) */
	int session;	/* the session chosen (g.sessions), -1: none */
	int language;	/* the language chosen: 0 the system's, else g.languages[language - 1] */
	char *choicesOf;	/* whose last session and language were chosen */

	WMKeyboardView *keyboard;
	Bool keyboardShown, touched;
	Bool othersPending;	/* the other monitors' backgrounds: made once the login window has the keyboard */
	WMHandlerID othersTimer;
	WMHandlerID monitorsTimer;	/* the monitors changed: the windows placed again soon */
	/* the other monitors' windows (the background alone) and where they are; the login's monitor */
#define MAX_OTHERS 16
	WMWindow *others[MAX_OTHERS];
	int otherOutput[MAX_OTHERS], nothers, loginOutput;
	Back backs[1 + MAX_OTHERS];	/* [0]: the login's, then the other monitors' */
	int nbacks;
	double keyboardT;	/* how much of the keyboard is up: 0 hidden ... 1 all of it */
	double keyboardFrom, keyboardTo;
	WMFrame *current, *leaving;	/* the panel shown, the one fading out */
	double panelT;	/* how far the panel shown came in: 0 ... 1 */
	WMPixmap *unknownAvatar;	/* someone typing a name: not known yet */
	/* where relayout put things, for the animations to move them */
	unsigned barH, panelW, kbW, kbH;

	WMArray *people;	/* Person */
	WMArray *sessions;	/* WDMSession */
	char *languages[MAX_LANGUAGES];
	int nlanguages;
	char *layouts[MAX_LAYOUTS];	/* XKB layout names */
	char *variants[MAX_LAYOUTS];	/* and their variants ("" none) */
	int nlayouts;
	int methodIndex[NMETHODS];	/* the pop-up's items -> methods */
	int nmethods;

	int person;	/* the one chosen, -1: typed ("Not listed?") */
	char typedUser[MAX_TEXT];
	Bool asking, secret, authenticated, starting;
	Bool answerPending;	/* Return before the question came: answered when it comes */
	Bool asked;	/* PAM asked or said something in this attempt (a fingerprint reader only says) */
	Bool refused;	/* the attempt failed before asking anything: tried again with Sign In, not at once */
	char promptText[MAX_TEXT];	/* PAM's question, on the line over the field */
	char questionText[MAX_TEXT];	/* what PAM asks after the password (a new one...): in the place of promptText */
	Bool askedSecret;	/* the password of this attempt was asked: what follows takes the place of its question */
	char noteText[MAX_TEXT];	/* what PAM or we said: under the field until something is typed */
	Bool noteError, capsOn;
	int failures;
	int timedLeft;
	WMHandlerID timedTimer;

	int fd;
	WDMReader in;
	WMHandlerID input;
	WMUserDefaults *prefs;	/* WDMGreeter: the accessibility chosen */
	Bool a11y[A11Y_COUNT];
	WMEventHook *previousHook;
} g = { .fd = -1, .person = -1 };

/* --- the messages to the daemon ------------------------------------------------------- */

static void handleLine(char **f, int n);
static void relayout(void);
static void chooseLayout(const char *user);
static void makeOtherScreens(void);
static void selectChoices(const char *user);
static void showEye(void);
static Bool touchKeyboard(void);

static void demoSend(const char *const *f, int n);

static void sendMessage(const char *first, ...)
{
	const char *fields[WDM_MAX_FIELDS];
	int n = 0;
	va_list ap;

	va_start(ap, first);
	for (fields[n] = first; fields[n] && n + 1 < WDM_MAX_FIELDS;)
		fields[++n] = va_arg(ap, const char *);
	va_end(ap);
	if (g.mode == MODE_DEMO || g.mode == MODE_SNAPSHOT) {
		demoSend(fields, n);
		return;
	}
	if (g.fd >= 0 && wdm_sendv(g.fd, fields, n) != 0) {
		wdm_log("the login manager is gone");
		exit(1);
	}
}

static void readDaemon(int fd, int mask, void *data)
{
	char *f[WDM_MAX_FIELDS];
	int n;

	(void)mask;
	(void)data;
	if (wdm_read(fd, &g.in) < 0) {
		/* the daemon ended us (a session starts) or is gone */
		exit(0);
	}
	while ((n = wdm_next(&g.in, f, WDM_MAX_FIELDS)) > 0)
		handleLine(f, n);
}

static Bool connectDaemon(void)
{
	const char *path = getenv(WDM_SOCKET_ENV);
	struct sockaddr_un addr;

	if (path == NULL || strlen(path) >= sizeof(addr.sun_path))
		return False;
	g.fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (g.fd < 0)
		return False;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	if (connect(g.fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(g.fd);
		g.fd = -1;
		return False;
	}
	g.input = WMAddInputHandler(g.fd, WIReadMask, readDaemon, NULL);
	return True;
}

/* --demo: a daemon of its own, the password "demo" */
static void demoReply(void *data)
{
	char *text = data, *f[WDM_MAX_FIELDS];
	int n;
	WDMReader r;

	memset(&r, 0, sizeof(r));
	snprintf(r.buf, sizeof(r.buf), "%s\n", text);
	r.len = strlen(r.buf);
	wfree(text);
	if ((n = wdm_next(&r, f, WDM_MAX_FIELDS)) > 0)
		handleLine(f, n);
}

static void demoQueue(const char *a, const char *b)
{
	WMAddTimerHandler(0, demoReply, b ? wstrprintf("%s\t%s", a, b) : wstrdup(a));
}

static void demoSend(const char *const *f, int n)
{
	if (strcmp(f[0], WDM_MSG_BEGIN) == 0 && n >= 3) {
		if (*f[2])
			demoQueue(WDM_MSG_SECRET, _("Password:"));
		else
			demoQueue(WDM_MSG_PROMPT, _("Username:"));
	} else if (strcmp(f[0], WDM_MSG_ANSWER) == 0 && n >= 2) {
		if (g.secret && strcmp(f[1], DEMO_PASSWORD) == 0) {
			demoQueue(WDM_MSG_OK, g.person >= 0 ? ((Person *)WMGetFromArray(g.people, g.person))->account->name
							   : g.typedUser);
		} else if (!g.secret) {
			snprintf(g.typedUser, sizeof(g.typedUser), "%s", f[1]);
			demoQueue(WDM_MSG_SECRET, _("Password:"));
		} else {
			demoQueue(WDM_MSG_FAILED, _("Authentication failure"));
		}
	} else if (strcmp(f[0], WDM_MSG_START) == 0) {
		wdm_log("demo: would start session %s (language \"%s\", layout \"%s\")", f[1], f[2], f[3]);
		if (g.mode == MODE_DEMO)
			exit(0);
	}
}

/* --- the settings of the screen, the accessibility kept ----------------------------------- */

/*
 * Sticky, slow and bounce keys change what typing does: chosen on the
 * screen they last while it shows, never kept for the next one (a password
 * typed at the usual speed would lose its keys there, with nothing to say
 * why). Only the settings (WDM) turn them on from the start.
 */
static Bool a11yKept(int which)
{
	return which != A11Y_STICKY && which != A11Y_SLOW && which != A11Y_BOUNCE;
}

static void saveA11y(void)
{
	int i;

	if (g.prefs == NULL)
		return;
	for (i = 0; i < A11Y_COUNT; i++)
		if (a11yKept(i))
			WMSetUDBoolForKey(g.prefs, g.a11y[i], a11yKeys[i]);
	WMSaveUserDefaults(g.prefs);
}

static void loadA11y(void)
{
	const char *state = getenv(WDM_STATE_ENV);
	char *path = state && *state ? wstrprintf("%s/%s", state, WDM_GREETER_DOMAIN) : wdefaultspathfordomain(WDM_GREETER_DOMAIN);
	int i;
	Bool stale = False;

	g.prefs = g.mode == MODE_SNAPSHOT ? NULL : WMGetDefaultsFromPath(path);
	wfree(path);
	for (i = 0; i < A11Y_COUNT; i++) {
		if (g.prefs && !a11yKept(i) && WMGetUDObjectForKey(g.prefs, a11yKeys[i])) {
			WMRemoveUDObjectForKey(g.prefs, a11yKeys[i]);	/* kept by an older wdm: gone */
			stale = True;
		}
		if (g.prefs && a11yKept(i) && WMGetUDObjectForKey(g.prefs, a11yKeys[i]))
			g.a11y[i] = WMGetUDBoolForKey(g.prefs, a11yKeys[i]);
		else if (i == A11Y_KEYBOARD)
			g.a11y[i] = strcasecmp(wdm_string("ScreenKeyboard"), "Always") == 0;
		else
			g.a11y[i] = wdm_bool(a11yKeys[i]);
	}
	if (stale)
		WMSaveUserDefaults(g.prefs);
}

/* --- the background and the theme of the person ---------------------------------------- */

/* a file the daemon copied for the person (users/NAME/...), NULL when there is none */
static WMPropList *userShared(const char *user, const char *file)
{
	char *dir = user ? wdm_user_dir(user, 0) : NULL, *path;
	WMPropList *pl;

	if (dir == NULL)
		return NULL;
	path = wstrprintf("%s/%s", dir, file);
	pl = WMReadPropListFromFile(path);
	wfree(path);
	wfree(dir);
	return pl;
}

static void fadeBackground(void);
static void fadeTheme(WMPropList *theme);

static WMPropList *userBackground(const char *user)
{
	return userShared(user, WDM_USER_BACKGROUND);
}

/* the settings' own, else the person's desktop, else the last one's, else a color */
static void chooseBackground(const char *user)
{
	const char *fixed = wdm_string("Background");
	WMPropList *texture = NULL;
	char *last;

	if (*fixed)
		texture = WMCreatePropListFromDescription(fixed);
	if (texture == NULL)
		texture = userBackground(user);
	if (texture == NULL && (last = wdm_last_user()) != NULL) {
		texture = userBackground(last);
		wfree(last);
	}
	if (texture == NULL)
		texture = WMCreatePropListFromDescription(DEFAULT_BACKGROUND);
	if (g.backTexture && texture && WMIsPropListEqualTo(g.backTexture, texture)) {
		WMReleasePropList(texture);
		return;
	}
	if (g.backTexture)
		WMReleasePropList(g.backTexture);
	g.backTexture = texture;
	g.backGen++;
	fadeBackground();
}

/*
 * The theme worn, its text a little larger than on the desktop (read from
 * far, typed on with a finger): the size of the person's fonts (their
 * DefaultFontSize, else the system's) by TEXT_LARGER. A new dictionary.
 */
static WMPropList *largerText(WMPropList *theme)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMPropList *dict = theme ? WMDeepCopyPropList(theme) : WMCreatePLDictionary(NULL, NULL), *key, *value;
	int size, larger;
	char text[16];

	WMSetUDGlobalOverrides(ud, theme);	/* the size as the person's desktop has it */
	size = WMGetUDObjectForKey(ud, "DefaultFontSize") ? WMGetUDIntegerForKey(ud, "DefaultFontSize") : 0;
	if (size <= 0)
		size = DEFAULT_FONT_SIZE;
	larger = (int)(size * TEXT_LARGER + 0.5);
	snprintf(text, sizeof(text), "%d", size + (larger > TEXT_LARGER_MIN ? larger : TEXT_LARGER_MIN));
	key = WMCreatePLString("DefaultFontSize");
	value = WMCreatePLString(text);
	WMPutInPLDictionary(dict, key, value);
	WMReleasePropList(key);
	WMReleasePropList(value);
	return dict;
}

/*
 * The look of the person's programs: their colors and fonts over the
 * login screen's own, at once (no file written). Nobody chosen: the one
 * who logged in last. Someone without a theme of their own: the default
 * one, as their desktop has it.
 */
/* the theme worn now (taken: released with the next one), its colors and fonts on every widget */
static void wearTheme(WMPropList *theme)
{
	WMPropList *larger;

	if (g.theme)
		WMReleasePropList(g.theme);
	g.theme = theme;
	larger = largerText(theme);
	WMSetUDGlobalOverrides(WMGetStandardUserDefaults(), larger);
	WMReleasePropList(larger);
	if (g.scr)
		WMReloadWidgetTheme(g.scr);	/* the colors, the fonts; the language chosen here stays */
	if (g.field)
		showEye();	/* the eye in the new ink */
}

static Bool sameTheme(WMPropList *a, WMPropList *b)
{
	return a == b || (a && b && WMIsPropListEqualTo(a, b));
}

/*
 * Another person's theme: the panels fade out in the colors they have and
 * in again in the new ones, the theme worn while they are out of sight.
 * The first one (before anything is drawn) at once.
 */
static void chooseTheme(const char *user)
{
	static Bool worn;	/* a theme worn already (the first: ours, its text larger) */
	WMPropList *theme = NULL;
	char *last = NULL;

	if (user == NULL)
		user = last = wdm_last_user();
	if (user)
		theme = userShared(user, WDM_USER_THEME);
	wfree(last);
	if (theme && !WMIsPLDictionary(theme)) {
		WMReleasePropList(theme);
		theme = NULL;
	}
	if (!worn) {
		worn = True;
		wearTheme(theme);
		return;
	}
	if (sameTheme(theme, g.themeWaits ? g.nextTheme : g.theme)) {
		if (theme)
			WMReleasePropList(theme);
		return;
	}
	fadeTheme(theme);
}

/* the person's background, theme and keyboard: the screen as their desktop looks, the keys as they type */
static void choosePerson(const char *user)
{
	chooseTheme(user);
	chooseBackground(user);
	chooseLayout(user);
	selectChoices(user);
}

/*
 * The background drawn at a size, kept in the cache ($XDG_CACHE_HOME or
 * ~/.cache/wdm-greeter, the greeter user's): a desktop picture of 20
 * megapixels takes seconds to read, its copy at the screen's size a few
 * milliseconds. Named by the texture, the date and the size of its file
 * and the size asked; the oldest ones go past BACK_CACHE_MAX.
 */
#define BACK_CACHE_MAX 16

static uint64_t fnv(uint64_t h, const void *data, size_t n)
{
	const unsigned char *b = data;

	while (n--)
		h = (h ^ *b++) * 0x100000001b3ULL;
	return h;
}

static char *backCacheDir(void)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");

	if (cache && *cache)
		return wstrprintf("%s/wdm-greeter", cache);
	return home && *home ? wstrprintf("%s/.cache/wdm-greeter", home) : NULL;
}

static void pruneBackCache(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char *oldest = NULL;
	time_t oldestTime = 0;
	int count = 0;

	while (d && (e = readdir(d)) != NULL) {
		char *path;
		struct stat st;

		if (strncmp(e->d_name, "back-", 5) != 0)
			continue;
		path = wstrprintf("%s/%s", dir, e->d_name);
		if (stat(path, &st) == 0) {
			count++;
			if (oldest == NULL || st.st_atime < oldestTime) {
				wfree(oldest);
				oldest = wstrdup(path);
				oldestTime = st.st_atime;
			}
		}
		wfree(path);
	}
	if (d)
		closedir(d);
	if (count > BACK_CACHE_MAX && oldest)
		unlink(oldest);
	wfree(oldest);
}

static RImage *renderBackground(WMPropList *texture, unsigned w, unsigned h)
{
	char *desc, *dir, *path, *tmp;
	const char *file = WMIsPLArray(texture) && WMGetPropListItemCount(texture) > 1 &&
		WMIsPLString(WMGetFromPLArray(texture, 1)) ? WMGetFromPLString(WMGetFromPLArray(texture, 1)) : NULL;
	uint64_t hash;
	struct stat st;
	RImage *img;

	if (g.mode == MODE_SNAPSHOT || (dir = backCacheDir()) == NULL)
		return WMRenderTexture(texture, w, h);
	desc = WMGetPropListDescription(texture, False);
	hash = fnv(0xcbf29ce484222325ULL, desc, strlen(desc));
	wfree(desc);
	if (file && *file == '/' && stat(file, &st) == 0) {
		hash = fnv(hash, &st.st_mtime, sizeof(st.st_mtime));
		hash = fnv(hash, &st.st_size, sizeof(st.st_size));
	}
	path = wstrprintf("%s/back-%016llx-%ux%u.pam", dir, (unsigned long long)hash, w, h);
	img = access(path, R_OK) == 0 ? RLoadImage(path, 0) : NULL;
	if (img == NULL || img->width != (int)w || img->height != (int)h) {
		if (img)
			RReleaseImage(img);
		img = WMRenderTexture(texture, w, h);
		if (img) {
			char *parent = wstrprintf("%s/..", dir);

			mkdir(parent, 0700);
			mkdir(dir, 0700);
			wfree(parent);
			tmp = wstrprintf("%s.%ld.part", path, (long)getpid());
			if (RSaveImage(img, tmp, "PAM"))
				rename(tmp, path);
			else
				unlink(tmp);
			wfree(tmp);
			pruneBackCache(dir);
		}
	}
	wfree(path);
	wfree(dir);
	return img;
}

/*
 * The picture of a window of the background made, when backTexture changed
 * or its size did. Another person's: the one before kept (before) while it
 * fades out under the new one, made before the fade starts (a picture of
 * megapixels takes its time: not in the time of the fade).
 */
static void makeBack(Back *b, unsigned width, unsigned height)
{
	RImage *img;

	if (g.backTexture == NULL || (b->now && b->gen == g.backGen && b->w == width && b->h == height))
		return;
	if (b->gen != g.backGen && b->now && g.backT < 1) {
		if (b->before)
			WMReleasePixmap(b->before);
		b->before = b->now;
	} else if (b->now) {
		WMReleasePixmap(b->now);
	}
	b->now = NULL;
	img = renderBackground(g.backTexture, width, height);
	b->now = img ? WMCreatePixmapFromRImage(g.scr, img, 0) : NULL;
	if (img)
		RReleaseImage(img);
	b->w = width;
	b->h = height;
	b->gen = g.backGen;
}

static void paintBack(WMView *view, WMPainter *p, void *data)
{
	Back *b = data;
	WMSize size = WMGetViewSize(view);
	float opacity = WMPainterGetOpacity(p);

	makeBack(b, size.width, size.height);
	/* the one before under it, the new one over it as opaque as the fade got */
	if (b->before && g.backT < 1) {
		WMPaintPixmap(p, b->before, 0, 0);
		WMPainterSetOpacity(p, opacity * (float)g.backT);
	}
	if (b->now)
		WMPaintPixmap(p, b->now, 0, 0);
	else
		WMPaintFillRect(p, WMDarkGrayColor(g.scr), 0, 0, size.width, size.height);
	WMPainterSetOpacity(p, opacity);
}

/* --- the people ----------------------------------------------------------------------- */

static void readPeople(void)
{
	WMArray *accounts = WMReadUserAccounts(getenv("WDM_PASSWD"), 0);
	int i;
	char *faces = wstrprintf("%s/faces", wdm_state_dir());

	/* the pictures the daemon copied from the people's homes, which this program cannot read */
	WMSetUserPictureFolder(faces);
	wfree(faces);

	g.people = WMCreateArray(8);
	for (i = 0; i < WMGetArrayItemCount(accounts); i++) {
		WMUserAccount *a = WMGetFromArray(accounts, i);
		Person *p;

		if (wdm_list_has("ExcludeUsers", a->name) ||
		    (*wdm_string("IncludeUsers") && !wdm_list_has("IncludeUsers", a->name))) {
			WMFreeUserAccount(a);
			continue;
		}
		p = wmalloc(sizeof(*p));
		p->account = a;
		p->avatar = WMCreateUserAccountPixmap(g.scr, a, AVATAR_SIZE);
		p->large = WMCreateUserAccountPixmap(g.scr, a, AVATAR_LARGE);
		WMAddToArray(g.people, p);
	}
	WMFreeArray(accounts);	/* the accounts kept by the people */
}

static const char *personName(int i)
{
	return i >= 0 && i < WMGetArrayItemCount(g.people) ? ((Person *)WMGetFromArray(g.people, i))->account->name : NULL;
}

/* a mix of two colors: k of b over a */
static RColor mixColor(RColor a, RColor b, double k)
{
	RColor c;

	c.red = (unsigned char)(a.red + (b.red - a.red) * k + 0.5);
	c.green = (unsigned char)(a.green + (b.green - a.green) * k + 0.5);
	c.blue = (unsigned char)(a.blue + (b.blue - a.blue) * k + 0.5);
	c.alpha = 255;
	return c;
}

static int luma(RColor c)
{
	return (c.red * 299 + c.green * 587 + c.blue * 114) / 1000;
}

/*
 * The person highlighted in the list, in harmony with the panel: the row
 * tinted with the theme's selection color (a little more on a dark theme,
 * where a light tint shows less), a bar of that color at its left edge
 * and a thin line around it; the names in the text's own ink, as readable
 * as on any row. Made again only when the theme's colors change.
 */
static void selectionColors(WMColor **fill, WMColor **edge, WMColor **bar)
{
	static WMColor *cFill, *cEdge, *cBar;
	static RColor lastBack, lastSel;
	WMColor *backColor = WMGetWidgetBackgroundColor(g.list);
	RColor back = WMGetRColorFromColor(backColor ? backColor : WMBaseColor(g.scr));
	RColor sel = WMGetRColorFromColor(WMSelectedColor(g.scr));

	if (cFill == NULL || memcmp(&back, &lastBack, sizeof(back)) != 0 || memcmp(&sel, &lastSel, sizeof(sel)) != 0) {
		Bool dark = luma(back) < 128;
		RColor f = mixColor(back, sel, dark ? 0.30 : 0.16), e = mixColor(back, sel, dark ? 0.60 : 0.45);

		if (cFill) {
			WMReleaseColor(cFill);
			WMReleaseColor(cEdge);
			WMReleaseColor(cBar);
		}
		cFill = WMCreateRGBColor(g.scr, (unsigned short)(f.red << 8), (unsigned short)(f.green << 8),
					 (unsigned short)(f.blue << 8), True);
		cEdge = WMCreateRGBColor(g.scr, (unsigned short)(e.red << 8), (unsigned short)(e.green << 8),
					 (unsigned short)(e.blue << 8), True);
		cBar = WMCreateRGBColor(g.scr, (unsigned short)(sel.red << 8), (unsigned short)(sel.green << 8),
					(unsigned short)(sel.blue << 8), True);
		lastBack = back;
		lastSel = sel;
	}
	*fill = cFill;
	*edge = cEdge;
	*bar = cBar;
}

#define SELECTION_BAR 4	/* the bar at the left of the person highlighted */

static void paintPerson(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	Person *person = index < WMGetArrayItemCount(g.people) ? WMGetFromArray(g.people, index) : NULL;
	WMFont *bold = g.personFont ? g.personFont : WMDefaultBoldSystemFont(g.scr), *font = WMDefaultSystemFont(g.scr);
	WMColor *ink = WMTextColor(g.scr);
	int x = rect->pos.x + ROW_PADDING + SELECTION_BAR + 3, top, lines;

	(void)list;
	if (person == NULL)
		return;
	if (state & WLDSSelected) {
		/* over the list's own selection: a tint, its bar and its line, not a block of color */
		WMColor *fill, *edge, *bar;
		int rx = rect->pos.x + 1, ry = rect->pos.y + 1;
		unsigned rw = rect->size.width > 2 ? rect->size.width - 2 : 1, rh = rect->size.height > 2 ? rect->size.height - 2 : 1;

		selectionColors(&fill, &edge, &bar);
		WMPaintFillRect(p, WMGetWidgetBackgroundColor(g.list) ? WMGetWidgetBackgroundColor(g.list) : WMBaseColor(g.scr),
				rect->pos.x, rect->pos.y, rect->size.width, rect->size.height);
		WMPaintFillRect(p, fill, rx, ry, rw, rh);
		WMPaintRect(p, edge, rx, ry, rw, rh);
		/* inside the line and the keyboard's dotted rectangle, apart from both */
		WMPaintFillRect(p, bar, rx + 3, ry + ROW_PADDING, SELECTION_BAR,
				rh > (unsigned)(2 * ROW_PADDING) ? rh - 2 * ROW_PADDING : rh);
	}
	if (person->avatar) {
		WMPaintPixmap(p, person->avatar, x, rect->pos.y + ((int)rect->size.height - AVATAR_SIZE) / 2);
		WMPaintRelief(p, x, rect->pos.y + ((int)rect->size.height - AVATAR_SIZE) / 2, AVATAR_SIZE, AVATAR_SIZE, WRSunken);
	}
	x += AVATAR_SIZE + WMLargeSpacing;
	lines = (int)WMFontHeight(bold) + WMTightSpacing + (int)WMFontHeight(font);
	top = rect->pos.y + ((int)rect->size.height - lines) / 2;
	WMPaintString(p, bold, ink, x, top, text, (int)strlen(text));
	WMPaintString(p, font, WMSecondaryTextColor(g.scr), x,
		      top + (int)WMFontHeight(bold) + WMTightSpacing,
		      person->account->name, (int)strlen(person->account->name));
}

/* --- the sessions, the languages, the layouts ---------------------------------------- */

static int sessionIndex(const char *id)
{
	int i;

	for (i = 0; id && i < WMGetArrayItemCount(g.sessions); i++)
		if (strcmp(((WDMSession *)WMGetFromArray(g.sessions, i))->id, id) == 0)
			return i;
	return -1;
}

static void readLanguages(void)
{
	const char *const args[] = { "-a", NULL };
	char *out = cmd_run("locale", args, 0, NULL), *line, *save = NULL;

	g.nlanguages = 0;
	for (line = out ? strtok_r(out, "\n", &save) : NULL; line && g.nlanguages < MAX_LANGUAGES;
	     line = strtok_r(NULL, "\n", &save)) {
		const char *dot = strchr(line, '.');

		/* the UTF-8 ones of a country: pt_BR.utf8, de_DE.UTF-8 */
		if (dot && strchr(line, '_') && (strcasecmp(dot, ".utf8") == 0 || strcasecmp(dot, ".UTF-8") == 0))
			g.languages[g.nlanguages++] = wstrdup(line);
	}
	wfree(out);
}

/* the XKB names of a keymap: letters, digits and _ - + ( ) : only (a person's file is theirs) */
static Bool xkbName(const char *s)
{
	for (; s && *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("_-+():", *s))
			return False;
	return s != NULL;
}

/* the item of the pop-up: "br", or "br (abnt2)" */
static char *layoutTitle(int i)
{
	return *g.variants[i] ? wstrprintf("%s (%s)", g.layouts[i], g.variants[i]) : wstrdup(g.layouts[i]);
}

/* a layout and its variant among those offered (added when missing); its index, -1: none */
static int addLayout(const char *layout, const char *variant)
{
	int i;

	if (layout == NULL || *layout == 0 || !xkbName(layout) || !xkbName(variant ? variant : ""))
		return -1;
	if (variant == NULL)
		variant = "";
	for (i = 0; i < g.nlayouts; i++)
		if (strcmp(g.layouts[i], layout) == 0 && strcmp(g.variants[i], variant) == 0)
			return i;
	if (g.nlayouts >= MAX_LAYOUTS)
		return -1;
	g.layouts[g.nlayouts] = wstrdup(layout);
	g.variants[g.nlayouts] = wstrdup(variant);
	if (g.layoutPop) {
		char *title = layoutTitle(g.nlayouts);

		WMAddPopUpButtonItem(g.layoutPop, title);
		wfree(title);
	}
	return g.nlayouts++;
}

/* the n-th of a list separated by commas ("br,us"), empty ones counted; new string, NULL past the end */
static char *nthOf(const char *list, int n)
{
	const char *start = list, *comma;

	for (; list && n > 0; n--) {
		if ((comma = strchr(start, ',')) == NULL)
			return NULL;
		start = comma + 1;
	}
	if (list == NULL)
		return NULL;
	comma = strchr(start, ',');
	return wstrndup(start, comma ? (size_t)(comma - start) : strlen(start));
}

/* each layout of the lists, with the variant at the same place; the index of the first, -1: none */
static int addLayouts(const char *layouts, const char *variants)
{
	int i, first = -1;
	char *layout, *variant, *p;

	for (i = 0; (layout = nthOf(layouts, i)) != NULL; i++) {
		/* the separators of KeyboardLayouts in the settings: spaces too */
		for (p = strtok(layout, LAYOUT_SEPARATORS); p; p = strtok(NULL, LAYOUT_SEPARATORS)) {
			int k;

			variant = nthOf(variants, i);
			k = addLayout(p, variant ? variant : "");
			wfree(variant);
			if (first < 0)
				first = k;
		}
		wfree(layout);
	}
	return first;
}

static void readLayouts(void)
{
	const char *mine = getenv("XKB_DEFAULT_LAYOUT");
	char *system = wdm_system_keyboard(WDM_XKB_LAYOUT), *variant = wdm_system_keyboard(WDM_XKB_VARIANT);

	g.nlayouts = 0;
	/* the system's first (the keyboard as it is), then the others offered */
	if (mine && *mine)
		addLayouts(mine, getenv("XKB_DEFAULT_VARIANT"));
	if (system)
		addLayouts(system, variant);
	wfree(system);
	wfree(variant);
	addLayouts(wdm_string("KeyboardLayouts"), NULL);
	if (g.nlayouts == 0)
		addLayout("us", "");
}

/* the keyboard on the screen knows "us" and "br": the others type as us */
static const char *screenLayout(const char *layout)
{
	return layout && strcmp(layout, "br") == 0 ? "br" : "us";
}

static const char *selectedLayout(void)
{
	int i = g.layoutPop ? WMGetPopUpButtonSelectedItem(g.layoutPop) : 0;

	return i >= 0 && i < g.nlayouts ? g.layouts[i] : "";
}

static void putKey(WMPropList *dict, const char *key, const char *value, Bool *changed)
{
	WMPropList *k = WMCreatePLString(key), *old = WMGetFromPLDictionary(dict, k);

	if (old == NULL || !WMIsPLString(old) || strcmp(WMGetFromPLString(old), value) != 0) {
		WMPropList *v = WMCreatePLString(value);

		WMPutInPLDictionary(dict, k, v);
		WMReleasePropList(v);
		*changed = True;
	}
	WMReleasePropList(k);
}

/*
 * The layout chosen is the keyboard's at once: the screen keyboard's, and
 * under the daemon the compositor's (Waymaker reads KeyboardLayout and
 * KeyboardVariant of its preferences, the login screen's own, again when
 * they change): the password is typed as the person types it.
 */
static void applyLayout(void)
{
	int i = g.layoutPop ? WMGetPopUpButtonSelectedItem(g.layoutPop) : -1;
	const char *config = getenv("XDG_CONFIG_HOME");
	char *dir, *path;
	WMPropList *prefs;
	Bool changed = False;

	if (i < 0 || i >= g.nlayouts)
		return;
	if (g.keyboard)
		WMSetKeyboardViewLayout(g.keyboard, screenLayout(g.layouts[i]));
	/* nested and demo: the desktop's keyboard is the person's own, never changed from here */
	if (g.mode != MODE_DAEMON || config == NULL || *config == 0)
		return;
	dir = wstrprintf("%s/waymaker", config);
	mkdir(dir, 0700);
	path = wstrprintf("%s/Waymaker", dir);
	prefs = WMReadPropListFromFile(path);
	if (prefs == NULL || !WMIsPLDictionary(prefs)) {
		if (prefs)
			WMReleasePropList(prefs);
		prefs = WMCreatePLDictionary(NULL, NULL);
	}
	putKey(prefs, "KeyboardLayout", g.layouts[i], &changed);
	putKey(prefs, "KeyboardVariant", g.variants[i], &changed);
	if (changed && !WMWritePropListToFile(prefs, path))
		wdm_log("cannot write %s", path);
	WMReleasePropList(prefs);
	wfree(path);
	wfree(dir);
}

/*
 * The keyboard of the person: the first layout of their Waymaker
 * (KeyboardLayout, as the daemon copied it), else the one they logged in
 * with last time, else the system's. Nobody: the system's.
 */
static void chooseLayout(const char *user)
{
	WMPropList *keyboard = user ? userShared(user, WDM_USER_KEYBOARD) : NULL;
	int i = -1;

	if (keyboard && WMIsPLDictionary(keyboard)) {
		WMPropList *k = WMCreatePLString("Layout"), *layout = WMGetFromPLDictionary(keyboard, k), *variant;

		WMReleasePropList(k);
		k = WMCreatePLString("Variant");
		variant = WMGetFromPLDictionary(keyboard, k);
		WMReleasePropList(k);
		if (layout && WMIsPLString(layout))
			i = addLayouts(WMGetFromPLString(layout),
				       variant && WMIsPLString(variant) ? WMGetFromPLString(variant) : NULL);
	}
	if (keyboard)
		WMReleasePropList(keyboard);
	if (i < 0 && user) {
		char *last = wdm_user_state(user, "Layout");
		int k;

		for (k = 0; last && k < g.nlayouts && i < 0; k++)
			if (strcmp(g.layouts[k], last) == 0)
				i = k;
		wfree(last);
	}
	if (g.layoutPop) {
		WMSetPopUpButtonSelectedItem(g.layoutPop, i >= 0 ? i : 0);
		relayout();
	}
	applyLayout();
}

static const char *selectedLanguage(void)
{
	int i = g.language - 1;	/* 0: the system's */

	return i >= 0 && i < g.nlanguages ? g.languages[i] : "";
}

static const char *selectedSession(void)
{
	int i = g.session;

	return i >= 0 && i < WMGetArrayItemCount(g.sessions) ? ((WDMSession *)WMGetFromArray(g.sessions, i))->id : "";
}

/* --- speech ------------------------------------------------------------------------------ */

static void say(const char *text)
{
	if (g.a11y[A11Y_READER] && text && *text)
		WMSpeak(text, False);
}

/* --- the layout of the screen --------------------------------------------------------------- */

/* --- the animations ------------------------------------------------------------------------- */

typedef struct {
	long start;
	int duration;
	WMHandlerID timer;
	void (*step)(double t);	/* t: 0 ... 1, eased */
	void (*done)(void);
	double (*ease)(double t);	/* NULL: easeOut */
} Animation;

static Animation panelAnim, keyboardAnim;

static long nowMs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* fast at first, slowing down to rest */
static double easeOut(double t)
{
	return 1 - (1 - t) * (1 - t) * (1 - t);
}

/* slow at both ends: a fade seen to begin and to end */
static double easeBoth(double t)
{
	return t * t * (3 - 2 * t);
}

static Animation leaveAnim = { .ease = easeBoth };

static void animationTick(void *data)
{
	Animation *a = data;
	double t = a->duration > 0 ? (double)(nowMs() - a->start) / a->duration : 1;

	a->timer = NULL;
	if (t >= 1)
		t = 1;
	a->step(a->ease ? a->ease(t) : easeOut(t));
	if (t >= 1) {
		if (a->done)
			a->done();
		return;
	}
	a->timer = WMAddTimerHandler(FRAME_MS, animationTick, a);
}

/* one still running: at its end at once */
static void animationFinish(Animation *a)
{
	if (a->timer == NULL)
		return;
	WMDeleteTimerHandler(a->timer);
	a->timer = NULL;
	a->step(1);
	if (a->done)
		a->done();
}

/* off screen (the tests' pictures): at the end at once */
static void animationStart(Animation *a, int duration, void (*step)(double), void (*done)(void))
{
	animationFinish(a);
	a->step = step;
	a->done = done;
	a->duration = g.mode == MODE_SNAPSHOT ? 0 : duration;
	a->start = nowMs();
	animationTick(a);
}

/* --- another person's look: the background and the theme fade ---------------------------- */

static Animation backAnim, themeAnim;

static void backStep(double t)
{
	int i;

	g.backT = t;
	for (i = 0; i < g.nbacks; i++)
		if (g.backs[i].frame)
			WMRedisplayWidget(g.backs[i].frame);
}

static void backDone(void)
{
	int i;

	g.backT = 1;
	for (i = 0; i < g.nbacks; i++)
		if (g.backs[i].before) {
			WMReleasePixmap(g.backs[i].before);
			g.backs[i].before = NULL;
		}
}

/*
 * backTexture changed: in each window of the background the new picture
 * fades in over the one before. A window that showed nothing yet, or no
 * window at all yet: at once.
 */
static void fadeBackground(void)
{
	Bool shown = False;
	int i;

	animationFinish(&backAnim);
	for (i = 0; i < g.nbacks; i++)
		shown = shown || g.backs[i].now;
	if (!shown) {
		g.backT = 1;
		for (i = 0; i < g.nbacks; i++)
			if (g.backs[i].frame)
				WMRedisplayWidget(g.backs[i].frame);
		return;
	}
	g.backT = 0;
	for (i = 0; i < g.nbacks; i++)
		if (g.backs[i].frame && g.backs[i].now) {
			WMView *v = WMWidgetView(g.backs[i].frame);

			makeBack(&g.backs[i], WMGetViewSize(v).width, WMGetViewSize(v).height);
		}
	animationStart(&backAnim, BACK_FADE_MS, backStep, backDone);
}

/*
 * The opacity of the panels and the bar, of the two fades at once: the
 * panel coming in (panelT) and the one going (1 - panelT), both times what
 * the fade of another theme leaves (1 - themeOut). Neither ends the other:
 * a click on a person changes the panel and the theme together.
 */
static void showOpacities(void)
{
	float look = (float)(1 - g.themeOut);

	if (g.current)
		WMSetViewOpacity(WMWidgetView(g.current), look * (float)g.panelT);
	if (g.leaving)
		WMSetViewOpacity(WMWidgetView(g.leaving), look * (float)(1 - g.panelT));
	if (g.bar)
		WMSetViewOpacity(WMWidgetView(g.bar), look);
}

/* out over the first half, the theme worn there, in again over the second */
static void themeStep(double t)
{
	if (t >= 0.5 && g.themeWaits) {
		g.themeWaits = False;
		wearTheme(g.nextTheme);
		g.nextTheme = NULL;
	}
	g.themeOut = t < 0.5 ? 2 * t : 2 - 2 * t;
	showOpacities();
}

static void themeDone(void)
{
	g.themeOut = 0;
	showOpacities();
}

/*
 * Another person's theme (taken). The panels still going out: the new one
 * takes the place of the one that was to come, the fade goes on (going
 * down the list, only the last one is worn); else a fade of its own.
 */
static void fadeTheme(WMPropList *theme)
{
	if (themeAnim.timer && g.themeWaits) {
		if (g.nextTheme)
			WMReleasePropList(g.nextTheme);
		g.nextTheme = theme;
		return;
	}
	animationFinish(&themeAnim);
	if (g.current == NULL || !WMWidgetIsMapped(g.current)) {
		wearTheme(theme);
		return;
	}
	g.nextTheme = theme;
	g.themeWaits = True;
	animationStart(&themeAnim, THEME_FADE_MS, themeStep, themeDone);
}

/* a panel in the middle of what the bar and the keyboard (keyboardH of it) leave, lower by what it has still to rise */
static void placePanel(WMFrame *panel, int keyboardH, int rise)
{
	WMSetViewAlignsInParent(WMWidgetView(panel), WMLayoutAlignCenter, WMLayoutAlignCenter,
				(int)g.barH + WMDefaultMargin + rise, 0, 0, keyboardH + WMDefaultMargin - rise);
}

/*
 * Where the keyboard and the panels are, as far as the animations got: the
 * keyboard up by keyboardT of its height, the panels in the middle of what
 * it leaves, the one coming in lower by what it has still to rise.
 */
static void place(void)
{
	int up = 0;

	if (WMWidgetIsMapped(g.keyboard)) {
		up = (int)(g.kbH * g.keyboardT + 0.5);
		WMSetViewAlignsInParent(WMWidgetView(g.keyboard), WMLayoutAlignCenter, WMLayoutAlignEnd, 0, 0, 0,
					up - (int)g.kbH);
	}
	if (g.leaving)
		placePanel(g.leaving, up, 0);
	if (g.current)
		placePanel(g.current, up, (int)((1 - g.panelT) * PANEL_RISE + 0.5));
}

static void panelStep(double t)
{
	g.panelT = t;
	showOpacities();
	place();
}

static void panelDone(void)
{
	if (g.leaving) {
		WMUnmapWidget(g.leaving);
		WMSetViewOpacity(WMWidgetView(g.leaving), 1);
		g.leaving = NULL;
	}
	g.panelT = 1;
	showOpacities();
}

/* the list or the password: the other fades out where it is while this one fades in, rising a little */
static void switchPanel(WMFrame *panel)
{
	animationFinish(&panelAnim);
	if (panel == g.current && WMWidgetIsMapped(panel))
		return;
	g.leaving = g.current && g.current != panel && WMWidgetIsMapped(g.current) ? g.current : NULL;
	g.current = panel;
	g.panelT = 0;
	WMSetViewOpacity(WMWidgetView(panel), 0);
	WMMapWidget(panel);
	WMRaiseWidget(panel);
	if (WMWidgetIsMapped(g.keyboard))
		WMRaiseWidget(g.keyboard);
	relayout();
	animationStart(&panelAnim, PANEL_FADE_MS, panelStep, panelDone);
}

/* a panel as tall as what it shows needs at this width */
static void fitPanel(WMFrame *panel, WMBox *box, unsigned width)
{
	WMResizeWidget(panel, width, WMGetWidgetHeightForWidth(box, width - 2 * WMDefaultMargin) + 2 * WMDefaultMargin);
	WMRelayoutBox(box);	/* also when only what is inside changed */
}

/*
 * The list as many rows high as there are people (one at least), at most
 * LIST_ROWS and half of the next, the row cut showing that the list goes
 * on; at most what leaves its panel inside maxHeight. The rest scroll, the
 * scroller over the rows at the right shown only under the pointer.
 */
static void sizeList(unsigned width, unsigned maxHeight)
{
	int people = WMGetArrayItemCount(g.people), height, fit, others;

	/* the panel without the rows: at one row, less that row */
	WMSetWidgetPreferredSize(g.list, 0, (unsigned)(ROW_HEIGHT + WMSmallSpacing));
	others = (int)WMGetWidgetHeightForWidth(g.listBox, width - 2 * WMDefaultMargin) + 2 * WMDefaultMargin -
		 ROW_HEIGHT;
	height = people > LIST_ROWS ? LIST_ROWS * ROW_HEIGHT + ROW_HEIGHT / 2 : people * ROW_HEIGHT;
	fit = (int)maxHeight - others;
	if (height > fit)
		height = fit;
	if (height < ROW_HEIGHT)
		height = ROW_HEIGHT;
	WMSetWidgetPreferredSize(g.list, 0, (unsigned)(height + WMSmallSpacing));
}

/* the person highlighted whole in the list, also once it is lower: not in the row cut at the bottom */
static void showChosenRow(void)
{
	int row = WMGetListSelectedItemRow(g.list), top = WMGetListPosition(g.list);
	int whole = (int)WMWidgetHeight(g.list) / ROW_HEIGHT;

	if (row < 0)
		return;
	if (row < top)
		WMSetListPosition(g.list, row);
	else if (whole > 0 && row >= top + whole)
		WMSetListBottomPosition(g.list, row);
}

/* two widgets one over the other, as wide as each other: the wider one's width, at least min */
static void sameWidth(WMWidget *a, WMWidget *b, unsigned min)
{
	WMSize sa, sb;
	unsigned width;

	WMSetWidgetPreferredSize(a, 0, 0);	/* measured again: another language, another font */
	WMSetWidgetPreferredSize(b, 0, 0);
	sa = WMGetWidgetPreferredSize(a);
	sb = WMGetWidgetPreferredSize(b);
	width = sa.width > sb.width ? sa.width : sb.width;
	if (width < min)
		width = min;
	WMSetWidgetPreferredSize(a, width, 0);
	WMSetWidgetPreferredSize(b, width, 0);
}

static unsigned batteryWidth(void);

static void relayout(void)
{
	unsigned w, h, barH, inner, lineH, panelW;
	WMFont *font = WMDefaultSystemFont(g.scr), *clockFont = WMGetLabelFont(g.clock);
	WMButton *const icons[] = { g.sessionBtn, g.languageBtn, g.a11yBtn, g.keyboardBtn, g.powerBtn };
	size_t i;

	if (g.win == NULL || g.listPanel == NULL || g.authPanel == NULL || g.powerPanel == NULL || g.keyboard == NULL)
		return;	/* still being made */
	w = WMWidgetWidth(g.win);
	h = WMWidgetHeight(g.win);
	/* the bar: its tallest line (the clock's, an icon) and a control's padding, its widgets inside its relief */
	lineH = WMFontHeight(font);
	if (clockFont && WMFontHeight(clockFont) > lineH)
		lineH = WMFontHeight(clockFont);
	if (lineH < ICON_SIZE)
		lineH = ICON_SIZE;
	inner = lineH + WMControlPadding / 2;
	barH = inner + 2 * BAR_INSET;
	for (i = 0; i < sizeof(icons) / sizeof(icons[0]); i++)
		WMSetWidgetPreferredSize(icons[i], inner, inner);	/* square */
	if (WMWidgetIsMapped(g.battery))
		WMSetWidgetPreferredSize(g.battery, batteryWidth(), inner);
	WMResizeWidget(g.bar, w, barH);
	WMRelayoutBox(g.barBox);

	/* the keyboard at the bottom (as far up as it slid), the panels in the middle of what is left */
	if (WMWidgetIsMapped(g.keyboard)) {
		int pw, ph;

		WMVirtualKeyboardPreferredSize((int)w, (int)h, &pw, &ph);
		g.kbW = (unsigned)pw;
		g.kbH = (unsigned)ph;
		WMResizeWidget(g.keyboard, g.kbW, g.kbH);
	}
	sameWidth(g.backBtn, g.signIn, (unsigned)WMLettersWidth(font, CHOICE_LETTERS));
	sameWidth(g.powerCancel, g.powerOk, (unsigned)WMLettersWidth(font, CHOICE_LETTERS));
	/* the panels of one width, each of its own height */
	panelW = (unsigned)WMLettersWidth(font, PANEL_LETTERS) + 2 * WMDefaultMargin;
	if (panelW > w - 2 * WMDefaultMargin)
		panelW = w - 2 * WMDefaultMargin;
	fitPanel(g.authPanel, g.authBox, panelW);
	sizeList(panelW, h - barH - 2 * WMDefaultMargin);
	fitPanel(g.listPanel, g.listBox, panelW);
	showChosenRow();
	fitPanel(g.powerPanel, g.powerBox, panelW);
	g.barH = barH;
	g.panelW = panelW;
	place();
}

static void sizeChanged(void *observer, WMNotification *notification)
{
	(void)observer;
	(void)notification;
	relayout();
}

/* --- the screen keyboard ---------------------------------------------------------------- */

static void keyboardStep(double t)
{
	g.keyboardT = g.keyboardFrom + (g.keyboardTo - g.keyboardFrom) * t;
	place();
}

static void keyboardDone(void)
{
	if (!g.keyboardShown)
		WMUnmapWidget(g.keyboard);
}

/* the keyboard slides up from the bottom of the screen, the panel rising with it; down again to hide */
static void showKeyboard(Bool flag)
{
	if (g.keyboard == NULL || g.keyboardShown == flag)
		return;
	animationFinish(&keyboardAnim);
	g.keyboardShown = flag;
	if (flag) {
		WMResetKeyboardView(g.keyboard);
		g.keyboardT = 0;
		WMMapWidget(g.keyboard);
		WMRaiseWidget(g.keyboard);
		relayout();	/* its size, from below the screen */
	}
	g.keyboardFrom = g.keyboardT;
	g.keyboardTo = flag ? 1 : 0;
	animationStart(&keyboardAnim, KEYBOARD_SLIDE_MS, keyboardStep, keyboardDone);
}

static void keyboardHidden(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showKeyboard(False);
}

static void toggleKeyboard(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showKeyboard(!g.keyboardShown);
	if (g.field && g.current == g.authPanel)
		WMSetFocusToWidget(g.field);
}

/* --- the two panels ---------------------------------------------------------------------- */

static void resetTimed(void);

static WMColor *errorColor(void);

/*
 * Over the field what it is for, always there: the password, then what PAM
 * asks after it (the new one, again). Under it: what was said (a failure,
 * in red) until something is typed, else Caps Lock on (in red) while the
 * password is typed. Empty they keep one line, nothing moves when a short
 * text comes; a longer one makes the panel taller.
 */
static void showPrompt(void)
{
	const char *prompt, *note;
	Bool red = *g.noteText ? g.noteError : g.capsOn;

	if (g.prompt == NULL || g.note == NULL)
		return;	/* still being made */
	prompt = *g.questionText ? g.questionText : g.promptText;
	note = *g.noteText ? g.noteText : g.capsOn ? _("Caps Lock is on.") : "";
	WMSetLabelText(g.prompt, *prompt ? prompt : " ");
	WMSetLabelText(g.note, *note ? note : " ");
	WMSetLabelTextColor(g.note, red ? errorColor() : WMTextColor(g.scr));
	relayout();
}

static void setPrompt(const char *text)
{
	snprintf(g.promptText, sizeof(g.promptText), "%s", text ? text : "");
	g.questionText[0] = 0;
	showPrompt();
}

/* PAM's question: the first ones (the name, the password) are kept, for another try; any after them is in their place */
static void setQuestion(const char *text)
{
	if (!g.askedSecret) {
		g.askedSecret = g.secret;
		setPrompt(text);
		return;
	}
	snprintf(g.questionText, sizeof(g.questionText), "%s", text);
	showPrompt();
}

static void clearNotes(void)
{
	g.noteText[0] = 0;
	g.questionText[0] = 0;
	g.capsOn = False;
	showPrompt();
}

/* the row of the one who logged in last, else the first: the arrows and Return work at once */
static int lastPersonRow(void)
{
	char *last = wdm_last_user();
	int i, row = WMGetArrayItemCount(g.people) > 0 ? 0 : -1;

	for (i = 0; last && i < WMGetArrayItemCount(g.people); i++)
		if (strcmp(personName(i), last) == 0)
			row = i;
	wfree(last);
	return row;
}

static void showList(void)
{
	int row = WMGetListSelectedItemRow(g.list);

	g.asking = g.authenticated = g.starting = False;
	g.person = -1;
	clearNotes();
	switchPanel(g.listPanel);
	if (row < 0)
		row = lastPersonRow();
	if (row >= 0) {
		WMSelectListItem(g.list, row);
		WMSetListPosition(g.list, row);
	}
	choosePerson(row >= 0 ? personName(row) : NULL);
	relayout();
	WMSetFocusToWidget(g.list);
	resetTimed();
}

/*
 * The color of what went wrong: a red that reads on the panel, dark on a
 * light theme and light on a dark one (the accent, often a pale blue, does
 * not say "error")
 */
static WMColor *errorColor(void)
{
	static WMColor *dark, *light;
	RColor base = WMGetRColorFromColor(WMBaseColor(g.scr));
	int luma = (base.red * 299 + base.green * 587 + base.blue * 114) / 1000;

	if (luma >= 128) {
		if (dark == NULL)
			dark = WMCreateRGBColor(g.scr, 0xb0 << 8, 0x10 << 8, 0x10 << 8, True);
		return dark;
	}
	if (light == NULL)
		light = WMCreateRGBColor(g.scr, 0xff << 8, 0x7b << 8, 0x72 << 8, True);
	return light;
}

static void setMessage(const char *text, Bool error)
{
	snprintf(g.noteText, sizeof(g.noteText), "%s", text ? text : "");
	g.noteError = error;
	showPrompt();
	say(text);
	if (error && *text)
		WMBell(g.scr);
}

/*
 * Signed in, the session coming: nothing more to type. While PAM is only
 * preparing its question (the attempt starting, the pause after a wrong
 * password) the field stays as it is: what is typed meanwhile is kept, a
 * Return answers as soon as the question comes, never a key lost.
 */
static void setWaiting(Bool waiting)
{
	WMSetTextFieldEditable(g.field, !waiting);
	WMSetButtonEnabled(g.signIn, !waiting);
}

static Bool passwordMethod(void)
{
	int m = WMGetPopUpButtonSelectedItem(g.methodPop);

	return m < 0 || m >= g.nmethods || g.methodIndex[m] == 0;
}

/*
 * A new attempt: the field emptied when fresh (another person, another way
 * of signing in), else kept (typed again after a wrong password, while PAM
 * waits). Until PAM asks, what is typed for a person of the list is their
 * password: hidden; a name typed ("Not listed?") is shown.
 */
static void begin(Bool fresh)
{
	int m = WMGetPopUpButtonSelectedItem(g.methodPop);
	const char *method = m >= 0 && m < g.nmethods ? methods[g.methodIndex[m]] : methods[0];
	const char *user = g.person >= 0 ? personName(g.person) : "";

	g.asking = False;
	g.asked = False;
	g.refused = False;
	g.authenticated = False;
	g.askedSecret = False;
	g.questionText[0] = 0;
	showPrompt();
	setWaiting(False);	/* typed on at once: kept until PAM asks */
	if (fresh) {
		g.answerPending = False;
		WMSetTextFieldText(g.field, "");
		g.secret = g.person >= 0 && passwordMethod();
		setPrompt("");
		showEye();
	}
	sendMessage(WDM_MSG_BEGIN, method, user, NULL);
}

/* the item chosen marked in a menu of the bar (its indicator), the others not */
static void markChoice(WMMenu *menu, int chosen)
{
	int i;

	if (menu == NULL)
		return;
	for (i = 0; i < WMGetMenuItemCount(menu); i++)
		WMSetMenuItemState(WMGetMenuItemAt(menu, i), i == chosen);
	WMMenuChanged(menu);
}

/* the buttons of the bar say what they choose: "Session: Waymaker" */
static void describeChoices(void)
{
	const char *session = g.session >= 0 && g.session < WMGetArrayItemCount(g.sessions) ?
		((WDMSession *)WMGetFromArray(g.sessions, g.session))->name : "";
	const char *language = g.language > 0 ? g.languages[g.language - 1] : _("Language of the system");
	char *text;

	if (g.sessionBtn == NULL)
		return;
	text = wstrprintf("%s: %s", _("Session"), session);
	WMSetBalloonTextForView(text, WMWidgetView(g.sessionBtn));
	WMSetWidgetAccessibleName(g.sessionBtn, text);
	wfree(text);
	text = wstrprintf("%s: %s", _("Language"), language);
	WMSetBalloonTextForView(text, WMWidgetView(g.languageBtn));
	WMSetWidgetAccessibleName(g.languageBtn, text);
	wfree(text);
}

static void applyLanguage(void);

/*
 * The person's last session and language (else the settings' session, the
 * system's language), once for each person highlighted: what is chosen
 * in the bar for them afterwards stays until another one is.
 */
static void selectChoices(const char *user)
{
	char *session, *lang;
	int i, language = 0;

	if (user && g.choicesOf && strcmp(user, g.choicesOf) == 0)
		return;
	wfree(g.choicesOf);
	g.choicesOf = user ? wstrdup(user) : NULL;
	session = user ? wdm_user_state(user, "Session") : NULL;
	if (session == NULL && user)
		session = WMUserAccountServiceValue(user, "Session");
	i = sessionIndex(session);
	if (i < 0)
		i = sessionIndex(wdm_string("DefaultSession"));
	g.session = i >= 0 ? i : (WMGetArrayItemCount(g.sessions) > 0 ? 0 : -1);
	markChoice(g.sessionMenu, g.session);
	wfree(session);
	lang = user ? wdm_user_state(user, "Language") : NULL;
	for (i = 0; lang && i < g.nlanguages; i++)
		if (strcmp(g.languages[i], lang) == 0)
			language = i + 1;
	wfree(lang);
	if (language != g.language) {
		g.language = language;
		applyLanguage();
	}
	markChoice(g.languageMenu, g.language);
	describeChoices();
}

static void showAuth(int person)
{
	Person *p = person >= 0 ? WMGetFromArray(g.people, person) : NULL;

	if (g.timedTimer) {
		WMDeleteTimerHandler(g.timedTimer);
		g.timedTimer = NULL;
	}
	/* the same person again (the second click of a double one): what is typed stays, the attempt goes on */
	if (person >= 0 && person == g.person && g.current == g.authPanel && !g.starting) {
		WMSetFocusToWidget(g.field);
		return;
	}
	g.person = person;
	g.typedUser[0] = 0;
	g.failures = 0;
	/* the picture and the name keep their room, empty for a name typed */
	WMSetLabelImage(g.avatar, p && p->large ? p->large : g.unknownAvatar);
	WMSetLabelText(g.name, p ? p->account->realName : "");
	clearNotes();
	g.revealed = False;	/* each time hidden again */
	choosePerson(p ? p->account->name : NULL);
	switchPanel(g.authPanel);
	/* a finger chose the person (a touchscreen): the keyboard on the screen comes with the password */
	if (g.touched && touchKeyboard())
		showKeyboard(True);
	relayout();
	WMSetFocusToWidget(g.field);
	if (p)
		say(p->account->realName);
	begin(True);
}

/* Return or a double click on a row: that person's password */
static void personChosen(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(g.list);

	(void)w;
	(void)data;
	if (row >= 0 && g.current == g.listPanel)	/* not the list fading out */
		showAuth(row);
}

/* a click (or a tap) on a row: the password at once; the arrows only highlight */
static void listClicked(WMEvent *event, void *data)
{
	int row;

	(void)data;
	if (event->type != ButtonRelease || event->button != Button1)
		return;
	row = WMGetListRowAtY(g.list, event->y);
	if (row >= 0 && row == WMGetListSelectedItemRow(g.list) && g.current == g.listPanel)
		showAuth(row);
}

/* a row highlighted (the arrows, a click): that person's background and theme at once */
static void personHighlighted(void *observer, WMNotification *notification)
{
	int row;

	(void)observer;
	(void)notification;
	if (g.list == NULL || g.current != g.listPanel)
		return;
	row = WMGetListSelectedItemRow(g.list);
	choosePerson(row >= 0 ? personName(row) : NULL);
}

static void notListed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showAuth(-1);
}

static void cancel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	sendMessage(WDM_MSG_CANCEL, NULL);
	if (wdm_bool("DisableUserList")) {
		showAuth(-1);
		return;
	}
	WMSelectListItem(g.list, -1);
	showList();
}

static void submit(WMWidget *w, void *data)
{
	char *text = WMGetTextFieldText(g.field);

	(void)w;
	(void)data;
	if (g.authenticated || g.starting)
		goto done;
	if (g.refused)
		begin(False);	/* again, the text typed meanwhile answering its first question */
	if (!g.asking) {
		/* PAM has not asked yet: the answer goes when it does, the text stays meanwhile */
		g.answerPending = True;
		goto done;
	}
	g.answerPending = False;
	if (!g.secret && g.person < 0)
		snprintf(g.typedUser, sizeof(g.typedUser), "%s", text ? text : "");
	g.asking = False;
	sendMessage(WDM_MSG_ANSWER, text ? text : "", NULL);
	WMSetTextFieldText(g.field, "");
	/* what is typed until the next question (a password, most often): hidden */
	if (!g.secret) {
		g.secret = True;
		showEye();
	}
done:
	if (text) {
		wdm_wipe(text);
		wfree(text);
	}
}

static void methodChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	sendMessage(WDM_MSG_CANCEL, NULL);
	begin(True);
}


static void layoutChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	applyLayout();
	relayout();	/* another title: the pop-up's width */
}

/*
 * The eye at the end of the password: open, a click shows what is typed;
 * struck through, a click hides it again. Drawn in the field's ink (the
 * theme's symbolic icon, else the Waymaker icons'). Not there when what is
 * asked is not secret.
 */
static void eyeClicked(WMWidget *w, void *data);

static void showEye(void)
{
	/* symbolic: in the ink of the field's text whatever the theme, sharp at any zoom */
	WMPixmap *eye = g.secret ? WMCreateSymbolicIconPixmap(g.scr, g.revealed ? "view-conceal-symbolic" :
							      "view-reveal-symbolic", EYE_SIZE) : NULL;

	WMSetTextFieldIcon(g.field, WTFIconEnd, eye, eye ? eyeClicked : NULL, NULL);
	if (eye)
		WMReleasePixmap(eye);
	WMSetTextFieldSecure(g.field, g.secret && !g.revealed);
}

static void eyeClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	g.revealed = !g.revealed;
	showEye();
	say(g.revealed ? _("Password shown") : _("Password hidden"));
	WMSetFocusToWidget(g.field);
}

static void fieldEnded(struct WMTextFieldDelegate *self, WMNotification *notification)
{
	(void)self;
	if ((long)(intptr_t)WMGetNotificationClientData(notification) == WMReturnTextMovement)
		submit(NULL, NULL);
}

/* typed again: what was said goes away */
static void fieldChanged(struct WMTextFieldDelegate *self, WMNotification *notification)
{
	(void)self;
	(void)notification;
	if (*g.noteText && !g.starting) {
		g.noteText[0] = 0;
		showPrompt();
	}
}

static WMTextFieldDelegate fieldDelegate = { NULL, NULL, fieldChanged, fieldEnded, NULL, NULL };

/* Caps Lock said while the password is typed */
static void fieldKey(WMEvent *event, void *data)
{
	(void)data;
	if (event->type != KeyPress)
		return;
	{
		Bool caps = g.secret && (event->state & LockMask);

		if (caps != g.capsOn) {
			g.capsOn = caps;
			showPrompt();
		}
	}
}

/*
 * What PAM says, in English ("Password: ", "Authentication failure"): in
 * the language chosen when the catalog knows it, without the space PAM
 * leaves after a question
 */
static const char *pamText(const char *text)
{
	static char buf[MAX_TEXT];
	size_t n;

	snprintf(buf, sizeof(buf), "%s", text ? text : "");
	for (n = strlen(buf); n > 0 && isspace((unsigned char)buf[n - 1]); n--)
		buf[n - 1] = 0;
	return _(buf);
}

/* --- the session coming -------------------------------------------------------------------- */

static void leaveStep(double t)
{
	WMSetViewOpacity(WMWidgetView(g.bar), (float)(1 - t));
	if (g.current)
		WMSetViewOpacity(WMWidgetView(g.current), (float)(1 - t));
}

static void startSession(void)
{
	sendMessage(WDM_MSG_START, selectedSession(), selectedLanguage(), selectedLayout(), NULL);
}

static void leaveDone(void)
{
	WMUnmapWidget(g.bar);
	if (g.current)
		WMUnmapWidget(g.current);
	startSession();
}

/*
 * Signed in: the panel and the bar fade out, the background alone stays
 * (the person's desktop picture) until the session shows its own, on the
 * terminal the daemon gave it; then the daemon ends us. The session is
 * asked for once they are gone: with some seat managers its terminal is
 * shown at once, and the fade would stop halfway on the screen.
 */
static void leaveForSession(void)
{
	animationFinish(&themeAnim);
	animationFinish(&backAnim);
	animationFinish(&panelAnim);
	showKeyboard(False);
	animationStart(&leaveAnim, LEAVE_FADE_MS, leaveStep, leaveDone);
}

/* --- what the daemon says ---------------------------------------------------------------- */

static void handleLine(char **f, int n)
{
	if ((strcmp(f[0], WDM_MSG_SECRET) == 0 || strcmp(f[0], WDM_MSG_PROMPT) == 0) && n >= 2) {
		g.secret = strcmp(f[0], WDM_MSG_SECRET) == 0;
		g.asking = True;
		g.asked = True;
		setQuestion(pamText(f[1]));
		WMSetWidgetAccessibleName(g.field, pamText(f[1]));
		showEye();
		setWaiting(False);
		WMSetFocusToWidget(g.field);
		relayout();
		say(pamText(f[1]));
		if (g.answerPending)
			submit(NULL, NULL);	/* Return came first: the answer typed before the question */
	} else if ((strcmp(f[0], WDM_MSG_INFO) == 0 || strcmp(f[0], WDM_MSG_ERROR) == 0) && n >= 2) {
		g.asked = True;
		setMessage(pamText(f[1]), strcmp(f[0], WDM_MSG_ERROR) == 0);
	} else if (strcmp(f[0], WDM_MSG_OK) == 0 && n >= 2) {
		g.authenticated = True;
		g.starting = True;
		setWaiting(True);
		setMessage(_("Starting the session\xe2\x80\xa6"), False);
		if (g.mode != MODE_SNAPSHOT)
			leaveForSession();
		else
			startSession();
	} else if (strcmp(f[0], WDM_MSG_FAILED) == 0) {
		/* PAM's words in English (its generic failure: ours), in the language chosen when known */
		const char *why = n >= 2 && *f[1] && strcmp(f[1], "Authentication failure") != 0 ? pamText(f[1])
										 : _("Sign-in failed. Try again.");

		if (!g.asked) {
			/*
			 * Refused before PAM asked or said anything (a nested test, another
			 * person): at once again it would be refused again and again
			 * until the list came back. Said; again with Sign In.
			 */
			setMessage(why, True);
			setWaiting(False);
			g.refused = True;
			return;
		}
		g.failures++;
		if (g.failures >= wdm_int("AllowedFailures") && !wdm_bool("DisableUserList")) {
			showList();
			setMessage("", False);
			return;
		}
		setMessage(why, True);
		begin(False);
	}
}

/* --- the timed login ------------------------------------------------------------------- */

static int timedPerson(void)
{
	int i;

	if (!wdm_bool("TimedLoginEnable"))
		return -1;
	for (i = 0; i < WMGetArrayItemCount(g.people); i++)
		if (strcmp(personName(i), wdm_string("TimedLogin")) == 0)
			return i;
	return -1;
}

static void timedTick(void *data)
{
	int person = timedPerson();
	char text[MAX_TEXT];

	(void)data;
	g.timedTimer = NULL;
	if (person < 0 || g.current != g.listPanel)
		return;
	if (--g.timedLeft <= 0) {
		const char *user = personName(person);
		char *session = wdm_user_state(user, "Session"), *lang = wdm_user_state(user, "Language");

		WMSetLabelText(g.timedLabel, _("Signing in\xe2\x80\xa6"));
		sendMessage(WDM_MSG_TIMED, user, session ? session : wdm_string("DefaultSession"), lang ? lang : "",
			    selectedLayout(), NULL);
		wfree(session);
		wfree(lang);
		return;
	}
	snprintf(text, sizeof(text), _("%s will be signed in automatically in %d seconds."),
		 ((Person *)WMGetFromArray(g.people, person))->account->realName, g.timedLeft);
	WMSetLabelText(g.timedLabel, text);
	g.timedTimer = WMAddTimerHandler(TIMED_INTERVAL, timedTick, NULL);
}

static void resetTimed(void)
{
	if (g.timedTimer) {
		WMDeleteTimerHandler(g.timedTimer);
		g.timedTimer = NULL;
	}
	if (timedPerson() < 0 || g.mode == MODE_SNAPSHOT) {
		WMUnmapWidget(g.timedLabel);
		return;
	}
	g.timedLeft = wdm_int("TimedLoginDelay") + 1;
	WMMapWidget(g.timedLabel);
	timedTick(NULL);
}

/* --- the top bar ---------------------------------------------------------------------- */

static void tickClock(void *data)
{
	char text[MAX_TEXT], format[MAX_TEXT];
	time_t now = time(NULL);
	struct tm tm;

	(void)data;
	localtime_r(&now, &tm);
	snprintf(format, sizeof(format), "%s%s", wdm_bool("ClockShowDate") ? "%a %e %b  " : "",
		 wdm_bool("Clock24Hour") ? (wdm_bool("ClockShowSeconds") ? "%H:%M:%S" : "%H:%M")
					 : (wdm_bool("ClockShowSeconds") ? "%I:%M:%S %p" : "%I:%M %p"));
	strftime(text, sizeof(text), format, &tm);
	WMSetLabelText(g.clock, text);
}

/* the battery in the bar: [lightning] [body, filled to its level][tip] 80% */
static unsigned batteryWidth(void)
{
	char text[16];

	if (g.batteryPercent < 0)
		return 0;
	snprintf(text, sizeof(text), "%d%%", g.batteryPercent);
	return (g.batteryCharging ? BOLT_W + WMSmallSpacing : 0) + BATTERY_W + BATTERY_TIP + WMSmallSpacing +
		(unsigned)WMWidthOfString(WMDefaultSystemFont(g.scr), text, (int)strlen(text));
}

static void paintBattery(WMView *view, WMPainter *p, void *data)
{
	static WMColor *low;
	WMSize size = WMGetViewSize(view);
	WMFont *font = WMDefaultSystemFont(g.scr);
	WMColor *ink = WMTextColor(g.scr);
	int x = 0, y = ((int)size.height - BATTERY_H) / 2, level;
	char text[16];

	(void)data;
	if (g.batteryPercent < 0)
		return;
	if (low == NULL)
		low = WMCreateRGBColor(g.scr, 0xd000, 0x2800, 0x2800, True);
	if (g.batteryCharging) {
		/* a lightning: down from the top right, across, down to the bottom left */
		double cx = x + BOLT_W / 2.0, top = y - 1, bottom = y + BATTERY_H + 1, mid = (top + bottom) / 2;

		WMPaintCapsule(p, ink, cx + 2, top, cx - 2.5, mid + 0.5, 0.8);
		WMPaintCapsule(p, ink, cx - 2.5, mid + 0.5, cx + 2.5, mid - 0.5, 0.8);
		WMPaintCapsule(p, ink, cx + 2.5, mid - 0.5, cx - 2, bottom, 0.8);
		x += BOLT_W + WMSmallSpacing;
	}
	WMPaintRect(p, ink, x, y, BATTERY_W, BATTERY_H);
	WMPaintFillRect(p, ink, x + BATTERY_W, y + BATTERY_H / 4, BATTERY_TIP, BATTERY_H - 2 * (BATTERY_H / 4));
	level = (BATTERY_W - 4) * g.batteryPercent / 100;
	if (level < 1 && g.batteryPercent > 0)
		level = 1;
	if (level > 0)
		WMPaintFillRect(p, g.batteryPercent <= BATTERY_LOW && !g.batteryCharging ? low : ink, x + 2, y + 2,
				(unsigned)level, BATTERY_H - 4);
	x += BATTERY_W + BATTERY_TIP + WMSmallSpacing;
	snprintf(text, sizeof(text), "%d%%", g.batteryPercent);
	WMPaintString(p, font, ink, x, ((int)size.height - (int)WMFontHeight(font)) / 2, text, (int)strlen(text));
}

/* the computer's battery, when it has one: its level, on the mains or not; nothing shown otherwise */
static void readBattery(void *data)
{
	int percent = -1;
	Bool charging = False;
	size_t i;

	(void)data;
	if (g.power) {
		power_supply_read(g.power);
		for (i = 0; i < g.power->nbatteries; i++)
			if (g.power->batteries[i].capacity != PERCENT_UNKNOWN) {
				const Battery *b = &g.power->batteries[i];

				percent = b->capacity > 100 ? 100 : (int)b->capacity;
				charging = b->status == BATTERY_CHARGING ||
					((b->status == BATTERY_FULL || b->status == BATTERY_NOT_CHARGING) &&
					 power_supply_status(g.power) == ADAPTER_ONLINE);
				break;
			}
	}
	if (percent == g.batteryPercent && charging == g.batteryCharging && g.battery &&
	    WMWidgetIsMapped(g.battery) == (percent >= 0))
		return;
	g.batteryPercent = percent;
	g.batteryCharging = charging;
	if (g.battery == NULL)
		return;
	if (percent >= 0) {
		char *text = wstrprintf(charging ? _("Battery: %d%%, charging") : _("Battery: %d%%"), percent);

		WMSetBalloonTextForView(text, WMWidgetView(g.battery));
		WMSetWidgetAccessibleName(g.battery, text);
		wfree(text);
		WMMapWidget(g.battery);
		WMRedisplayWidget(g.battery);
	} else {
		WMUnmapWidget(g.battery);
	}
	relayout();
}

/*
 * Done by the daemon, as root: the greeter's own user may not (on the BSDs
 * shutdown(8) is for root and the operator group, and /sbin is not in its
 * PATH); the daemon checks it against the settings itself.
 */
static void runPower(WMPowerAction action)
{
	static const char *const names[] = WDM_POWER_NAMES;

	if ((unsigned)action >= sizeof(names) / sizeof(names[0]) || !WMPowerActionAvailable(action) ||
	    g.mode != MODE_DAEMON)
		return;
	sendMessage(WDM_MSG_POWER, names[action], NULL);
}

/*
 * The power actions: each asked first, in a panel that takes the place of
 * the login (the list or the password fading out as it fades in): its
 * icon, the question, Cancel and the action. Return does it, Escape or
 * Cancel brings the login back as it was.
 */
static const struct {
	WMPowerAction action;
	const char *item, *icon, *title, *question, *button, *snapshot;
} powers[POWER_ACTIONS] = {
	{ WMPowerSuspend, N_("Suspend\xe2\x80\xa6"), "system-suspend", N_("Suspend"), N_("Suspend the computer?"),
	  N_("Suspend"), ":suspend" },
	{ WMPowerHibernate, N_("Hibernate\xe2\x80\xa6"), "system-hibernate", N_("Hibernate"),
	  N_("Hibernate the computer?"), N_("Hibernate"), ":hibernate" },
	{ WMPowerReboot, N_("Restart\xe2\x80\xa6"), "system-reboot", N_("Restart"), N_("Restart the computer?"),
	  N_("Restart"), ":restart" },
	{ WMPowerOff, N_("Power Off\xe2\x80\xa6"), "system-shutdown", N_("Power Off"), N_("Power off the computer?"),
	  N_("Power Off"), ":poweroff" },
};
#define NPOWERS POWER_ACTIONS

/* the texts of the action asked, in the language chosen */
static void fillPower(void)
{
	int i = g.powerAsked;

	if (g.powerPanel == NULL || i < 0 || i >= NPOWERS)
		return;
	WMSetLabelText(g.powerTitle, _(powers[i].title));
	WMSetLabelText(g.powerText, _(powers[i].question));
	WMSetButtonText(g.powerCancel, _("Cancel"));
	WMSetButtonText(g.powerOk, _(powers[i].button));
	WMSetWidgetAccessibleName(g.powerOk, _(powers[i].button));
}

static void showPower(int i)
{
	WMPixmap *icon;

	if (i < 0 || i >= NPOWERS || g.powerPanel == NULL)
		return;
	if (g.timedTimer) {
		WMDeleteTimerHandler(g.timedTimer);	/* no login behind the question */
		g.timedTimer = NULL;
	}
	g.powerAsked = i;
	icon = WMCreateScalableIconPixmap(g.scr, powers[i].icon, POWER_ICON_SIZE);	/* sharp with large text */
	WMSetLabelImage(g.powerIcon, icon);
	if (icon)
		WMReleasePixmap(icon);
	fillPower();
	if (g.current != g.powerPanel)
		g.powerReturn = g.current;
	switchPanel(g.powerPanel);
	relayout();
	WMSetFocusToWidget(g.powerOk);
	say(_(powers[i].question));
}

/* the login back as it was: the list, or the password being typed */
static void closePower(void)
{
	WMFrame *back = g.powerReturn ? g.powerReturn : g.listPanel;

	if (g.current != g.powerPanel)
		return;
	g.powerReturn = NULL;
	switchPanel(back);
	if (back == g.authPanel) {
		WMSetFocusToWidget(g.field);
	} else {
		WMSetFocusToWidget(g.list);
		resetTimed();
	}
}

static void powerCancelled(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	closePower();
}

static void powerConfirmed(WMWidget *w, void *data)
{
	int i = g.powerAsked;

	(void)w;
	(void)data;
	if (g.current != g.powerPanel || i < 0 || i >= NPOWERS)
		return;
	/* the login back: what is seen when the computer wakes up, or until it goes off */
	closePower();
	runPower(powers[i].action);
}

/*
 * The power button (PowerButtonAction = Interactive in the Waymaker of the
 * one who logged in last): asked as Power Off of the menu, when offered
 */
static void askPowerOff(void)
{
	int i;

	if (!WMGetButtonEnabled(g.powerBtn))
		return;
	for (i = 0; i < NPOWERS; i++)
		if (powers[i].action == WMPowerOff && g.powerItems[i])
			showPower(i);
}

static void powerChosen(WMWidget *w, void *data)
{
	(void)w;
	showPower((int)(intptr_t)data);
}

/* a menu of the bar under its button; not while its copy is torn off on the screen: one of each */
static void popUpUnder(WMMenu *menu, WMButton *button)
{
	/* the screen's coordinates: in its pixels, the button as tall there as the zoom (large text) makes it */
	WMPoint p = WMGetViewScreenPosition(WMWidgetView(button));
	int below = (int)(WMWidgetHeight(button) * WMGetWindowZoom(g.win) + 0.5);

	if (menu == NULL || WMGetTornOffCopy(menu) || !WMGetButtonEnabled(button))
		return;
	WMPopUpMenu(menu, button, p.x, p.y + below);
}

/* the button of a menu of the bar, unusable while the menu's copy is torn off */
typedef struct {
	WMButton *button;
	Bool disabled;	/* by the copy torn off (not by what it offers) */
} BarMenu;

static void barMenuTorn(WMMenu *menu, Bool torn, void *data)
{
	BarMenu *b = data;

	(void)menu;
	if (torn && WMGetButtonEnabled(b->button)) {
		WMSetButtonEnabled(b->button, False);
		b->disabled = True;
	} else if (!torn && b->disabled) {
		WMSetButtonEnabled(b->button, True);
		b->disabled = False;
	}
}

static void watchTearOff(WMMenu *menu, WMButton *button)
{
	BarMenu *b = wmalloc(sizeof(*b));

	b->button = button;
	b->disabled = False;
	WMSetMenuTearOffAction(menu, barMenuTorn, b);
}

static void openPower(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	popUpUnder(g.powerMenu, g.powerBtn);
}

/* --- accessibility --------------------------------------------------------------------------- */

static void applyA11y(void)
{
	WMSetHighContrast(g.scr, g.a11y[A11Y_CONTRAST]);
	WMSetWindowZoom(g.win, g.a11y[A11Y_LARGE] ? LARGE_TEXT_ZOOM : 1.0);
	WMSetScreenReader(g.scr, g.a11y[A11Y_READER]);
	WMSetVisualBell(g.scr, g.a11y[A11Y_VISUAL]);
	WMSetStickyKeys(g.a11y[A11Y_STICKY]);
	WMSetSlowKeys(g.a11y[A11Y_SLOW] ? WMDefaultSlowKeysDelay : 0);
	WMSetBounceKeys(g.a11y[A11Y_BOUNCE] ? WMDefaultBounceKeysDelay : 0);
	showKeyboard(g.a11y[A11Y_KEYBOARD]);
	if (g.a11yMenu) {
		int i;

		/* by item: the screen reader is not offered without speech, the others after it move up */
		for (i = 0; i < A11Y_COUNT; i++)
			if (g.a11yItems[i])
				WMSetMenuItemState(g.a11yItems[i], g.a11y[i]);
		WMMenuChanged(g.a11yMenu);
	}
	relayout();
}

static void toggleA11y(int which)
{
	g.a11y[which] = !g.a11y[which];
	applyA11y();
	saveA11y();
	if (which == A11Y_READER) {
		if (g.a11y[which])
			WMSpeak(_("Screen reader on"), True);
		else
			WMStopSpeaking();
	} else {
		char *text = wstrprintf("%s: %s", _(a11yTitles[which]), g.a11y[which] ? _("on") : _("off"));

		say(text);
		wfree(text);
	}
}

static void a11yChosen(WMWidget *w, void *data)
{
	(void)w;
	toggleA11y((int)(intptr_t)data);
}

static void openA11y(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	popUpUnder(g.a11yMenu, g.a11yBtn);
}

/* Super+Space: the next keyboard layout, as Waymaker's ToggleKbdModeKey */
static void nextLayout(void)
{
	int i;

	if (g.nlayouts < 2)
		return;
	i = (WMGetPopUpButtonSelectedItem(g.layoutPop) + 1) % g.nlayouts;
	WMSetPopUpButtonSelectedItem(g.layoutPop, i);
	applyLayout();
	relayout();
	say(g.layouts[i]);
}

/*
 * The keys of the login screen, on its window (a menu open has its own):
 * Escape back to the list (from a power question: the login as it was),
 * F12 the power menu and F11 the accessibility
 * one (the two menus of the bar, as F12 and F11 open Waymaker's two),
 * Super+Space the next layout. Tab goes from one control to the next,
 * Shift+Tab back; the arrows move in the list, Return chooses.
 */
static Bool screenKey(WMEvent *event)
{
	unsigned mods = event->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);

	if (g.win == NULL || event->window != WMWidgetView(g.win))
		return False;
	if (event->keysym == WK_Escape && mods == 0 && g.current == g.powerPanel) {
		closePower();
		return True;
	}
	if (event->keysym == WK_Escape && mods == 0 && g.current == g.authPanel) {
		if (!wdm_bool("DisableUserList") && WMGetArrayItemCount(g.people) > 0) {
			cancel(NULL, NULL);
			return True;
		}
		return False;
	}
	if (event->keysym == WK_F12 && mods == 0 && WMGetButtonEnabled(g.powerBtn)) {
		openPower(NULL, NULL);
		return True;
	}
	if (event->keysym == WK_F11 && mods == 0) {
		openA11y(NULL, NULL);
		return True;
	}
	if (event->keysym == WK_XF86PowerOff) {
		askPowerOff();
		return True;
	}
	if (event->keysym == WK_space && mods == Mod4Mask) {
		nextLayout();
		return True;
	}
	return False;
}

/*
 * Before anything else: a touch shows the screen keyboard (Touch), any
 * activity resets the timed login, the accessibility keys, the keys of
 * the screen.
 */
/*
 * LoginMonitor = Primary (the default): the bar and the login stay on the
 * primary monitor. LoginMonitor = Pointer: the pointer (or a finger) on another monitor,
 * the bar and the login go there. The login's window and that monitor's
 * background swap places: the keys stay with the login, and four monitors
 * side by side or one over the other are the same.
 */
static Bool followPointer(void)
{
	return strcasecmp(wdm_string("LoginMonitor"), "Pointer") == 0;
}

static void loginFollows(WMEvent *event)
{
	int i, out;

	/*
	 * Coming in, never moving or clicking there: once they swapped places
	 * the pointer's events go on to the background it came into until the
	 * compositor looks again, and the login would swap back
	 */
	if (event->type != EnterNotify && event->type != TouchBegin)
		return;
	if (g.win == NULL || g.nothers == 0 || g.mode != MODE_DAEMON || !followPointer())
		return;
	for (i = 0; i < g.nothers; i++)
		if (event->window == WMWidgetView(g.others[i]))
			break;
	if (i == g.nothers)
		return;	/* on the login's monitor already */
	out = g.otherOutput[i];
	g.otherOutput[i] = g.loginOutput;
	WMSetWindowFullscreenOutput(g.win, out);
	WMSetWindowFullscreenOutput(g.others[i], g.loginOutput);
	g.loginOutput = out;
}

/* ScreenKeyboard = Touch (or Always): the keyboard on the screen comes to a finger */
static Bool touchKeyboard(void)
{
	return strcasecmp(wdm_string("ScreenKeyboard"), "Never") != 0;
}

/* a finger on the password's field (the event's coordinates: in the pixels of the login's window) */
static Bool touchedField(WMEvent *event)
{
	WMPoint f, w;
	double z;
	int x, y;

	if (g.field == NULL || g.win == NULL || event->window != WMWidgetView(g.win) || !WMWidgetIsMapped(g.field))
		return False;
	f = WMGetViewScreenPosition(WMWidgetView(g.field));
	w = WMGetViewScreenPosition(WMWidgetView(g.win));
	z = WMGetWindowZoom(g.win);
	x = event->x - (f.x - w.x);
	y = event->y - (f.y - w.y);
	return x >= 0 && y >= 0 && x < (int)(WMWidgetWidth(g.field) * z + 0.5) && y < (int)(WMWidgetHeight(g.field) * z + 0.5);
}

static int hook(WMEvent *event)
{
	/* the login window has the keyboard: the backgrounds of the other monitors can come, after it */
	if (event->type == FocusIn && g.othersPending)
		makeOtherScreens();
	loginFollows(event);
	/* signed in, the session coming: nothing more to do here */
	if (g.starting && (event->type == KeyPress || event->type == ButtonPress || event->type == TouchBegin))
		return 1;
	if (event->type == TouchBegin && touchKeyboard()) {
		/* the first touch: the keyboard with the password from now on; a finger on the field: there again */
		Bool first = !g.touched;

		g.touched = True;
		if (g.current == g.authPanel && (first || touchedField(event)))
			showKeyboard(True);
	}
	if ((event->type == KeyPress || event->type == ButtonPress || event->type == TouchBegin) && g.timedTimer &&
	    g.current == g.listPanel)
		resetTimed();
	if (event->type == KeyPress && (event->state & (Mod4Mask | Mod1Mask)) == (Mod4Mask | Mod1Mask)) {
		switch (event->keysym) {
		case 's':
		case 'S':
			toggleA11y(A11Y_READER);
			return 1;
		case '8':
			toggleA11y(A11Y_LARGE);
			return 1;
		case 'k':
		case 'K':
			toggleA11y(A11Y_KEYBOARD);
			return 1;
		default:
			break;
		}
	}
	if (event->type == KeyPress && screenKey(event))
		return 1;
	return g.previousHook ? g.previousHook(event) : 0;
}

/* --- the texts, in the language chosen ----------------------------------------------------- */

/* the menus of the bar in the language chosen: their titles, the system's language */
static void fillChoiceMenus(void)
{
	if (g.sessionMenu) {
		WMSetMenuTitle(g.sessionMenu, _("Session"));
		WMMenuChanged(g.sessionMenu);
	}
	if (g.languageMenu && WMGetMenuItemCount(g.languageMenu) > 0) {
		WMSetMenuTitle(g.languageMenu, _("Language"));
		WMSetMenuItemTitle(WMGetMenuItemAt(g.languageMenu, 0), _("Language of the system"));
		WMMenuChanged(g.languageMenu);
	}
	describeChoices();
}

static void applyTexts(void)
{
	char host[MAX_TEXT];
	int i;

	if (gethostname(host, sizeof(host)) != 0)
		host[0] = 0;
	host[sizeof(host) - 1] = 0;
	WMSetLabelText(g.title, *host ? host : _("Welcome"));
	WMSetButtonText(g.notListed, _("Not listed?"));
	WMSetButtonText(g.backBtn, _("Cancel"));
	WMSetButtonText(g.signIn, _("Sign In"));
	WMSetWidgetAccessibleName(g.a11yBtn, _("Accessibility"));
	WMSetWidgetAccessibleName(g.powerBtn, _("Power"));
	WMSetWidgetAccessibleName(g.keyboardBtn, _("Screen Keyboard"));
	WMSetWidgetAccessibleName(g.list, _("Users"));
	WMSetBalloonTextForView(_("Accessibility"), WMWidgetView(g.a11yBtn));
	WMSetBalloonTextForView(_("Power"), WMWidgetView(g.powerBtn));
	WMSetBalloonTextForView(_("Screen Keyboard"), WMWidgetView(g.keyboardBtn));
	WMSetBalloonTextForView(_("Keyboard layout"), WMWidgetView(g.layoutPop));
	WMSetBalloonTextForView(_("Way of signing in"), WMWidgetView(g.methodPop));
	fillChoiceMenus();
	for (i = 0; i < g.nmethods; i++)
		WMSetMenuItemTitle(WMGetPopUpButtonMenuItem(g.methodPop, i), _(methodTitles[g.methodIndex[i]]));
	if (g.a11yMenu) {
		WMSetMenuTitle(g.a11yMenu, _("Accessibility"));
		for (i = 0; i < A11Y_COUNT; i++)
			if (g.a11yItems[i])
				WMSetMenuItemTitle(g.a11yItems[i], _(a11yTitles[i]));
		WMMenuChanged(g.a11yMenu);
	}
	for (i = 0; i < NPOWERS; i++)
		if (g.powerItems[i])
			WMSetMenuItemTitle(g.powerItems[i], _(powers[i].item));
	if (g.powerMenu)
		WMMenuChanged(g.powerMenu);
	fillPower();
	tickClock(NULL);
	relayout();
}

/* the login screen in the language chosen, as the session will be */
static void applyLanguage(void)
{
	const char *lang = selectedLanguage();

	WMSetLanguage(*lang ? lang : (*wdm_string("Language") ? wdm_string("Language") : NULL));
	setlocale(LC_TIME, *lang ? lang : "");
	if (g.win)
		applyTexts();
}

static void languageChosen(WMWidget *w, void *data)
{
	(void)w;
	g.language = (int)(intptr_t)data;
	markChoice(g.languageMenu, g.language);
	applyLanguage();
	say(g.language > 0 ? g.languages[g.language - 1] : _("Language of the system"));
}

static void sessionChosen(WMWidget *w, void *data)
{
	(void)w;
	g.session = (int)(intptr_t)data;
	markChoice(g.sessionMenu, g.session);
	describeChoices();
	if (g.session >= 0 && g.session < WMGetArrayItemCount(g.sessions))
		say(((WDMSession *)WMGetFromArray(g.sessions, g.session))->name);
}

static void openSession(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	popUpUnder(g.sessionMenu, g.sessionBtn);
}

static void openLanguage(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	popUpUnder(g.languageMenu, g.languageBtn);
}

static void languageNotified(void *observer, WMNotification *notification)
{
	(void)observer;
	(void)notification;
	applyTexts();
}

/* --- making the screen ------------------------------------------------------------------- */

/*
 * A button of the bar: a symbolic icon, its shape in the ink of the text of
 * the theme worn at the moment it is drawn (light on a dark theme, dark on a
 * light one, as soon as another person's theme comes), drawn at the
 * resolution of the screen and of the zoom (large text): sharp, never an
 * image stretched; dimmed in the ink of disabled text.
 */
static WMButton *iconButton(WMWidget *parent, const char *icon, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);
	WMPixmap *pix = WMCreateSymbolicIconPixmap(g.scr, icon, ICON_SIZE);

	WMSetButtonImageDimsWhenDisabled(b, True);
	if (pix) {
		WMSetButtonImage(b, pix);
		WMSetButtonImagePosition(b, WIPImageOnly);
		WMReleasePixmap(pix);
	}
	WMSetButtonAction(b, action, NULL);
	WMSetViewAcceptsFocus(WMWidgetView(b), True);	/* Tab reaches it, Space or Return press it */
	return b;
}

/* a push button of the panels, reached with Tab as the fields are */
static WMButton *pushButton(WMWidget *parent, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);

	WMSetButtonAction(b, action, NULL);
	WMSetViewAcceptsFocus(WMWidgetView(b), True);
	return b;
}

static WMLabel *wrappedLabel(WMWidget *parent)
{
	WMLabel *l = WMCreateLabel(parent);

	WMSetLabelWraps(l, True);
	WMSetLabelTextAlignment(l, WACenter);
	return l;
}

static char *bannerText(void)
{
	const char *path = wdm_string("BannerMessagePath");

	if (!wdm_bool("BannerMessageEnable"))
		return NULL;
	if (*path) {
		FILE *f = fopen(path, "r");
		char *text = wmalloc(MAX_BANNER + 1);
		size_t n = f ? fread(text, 1, MAX_BANNER, f) : 0;

		if (f)
			fclose(f);
		text[n] = 0;
		if (n)
			return text;
		wfree(text);
	}
	return *wdm_string("BannerMessageText") ? wstrdup(wdm_string("BannerMessageText")) : NULL;
}

static void makeBar(void)
{
	WMBox *left, *right;
	int i, k;

	g.bar = WMCreateFrame(g.back);
	WMSetFrameRelief(g.bar, WRRaised);
	/* its two sides as wide as each other: the clock between them in the middle of the screen */
	g.barBox = WMCreateRowBox(g.bar);
	WMSetViewExpandsToParent(WMWidgetView(g.barBox), BAR_INSET, WMDefaultSpacing, WMDefaultSpacing, BAR_INSET);
	left = WMCreateRowBox(g.barBox);
	WMSetBoxSpacing(left, WMSmallSpacing);
	g.clock = WMCreateLabel(g.barBox);
	right = WMCreateRowBox(g.barBox);
	WMSetBoxSpacing(right, WMSmallSpacing);
	WMSetLayoutSameWidth(right, left);
	WMAddBoxWidget(g.barBox, left, False, True);
	WMAddBoxWidget(g.barBox, g.clock, True, True);
	WMAddBoxWidget(g.barBox, right, False, True);
	/* the session and the language to log in with, at the left: icons, their menus marking the one chosen */
	g.sessionBtn = iconButton(left, "user-desktop-symbolic", openSession);
	g.sessionMenu = WMCreateMenu(g.scr, _("Session"));
	WMSetMenuShowsIndicators(g.sessionMenu, True);
	for (k = 0; k < WMGetArrayItemCount(g.sessions); k++)
		WMAddMenuItem(g.sessionMenu, ((WDMSession *)WMGetFromArray(g.sessions, k))->name, sessionChosen,
			      (void *)(intptr_t)k);
	if (WMGetArrayItemCount(g.sessions) < 2)
		WMSetButtonEnabled(g.sessionBtn, False);	/* nothing else to choose */
	g.languageBtn = iconButton(left, "preferences-desktop-locale-symbolic", openLanguage);
	g.languageMenu = WMCreateMenu(g.scr, _("Language"));
	WMSetMenuShowsIndicators(g.languageMenu, True);
	WMAddMenuItem(g.languageMenu, _("Language of the system"), languageChosen, (void *)(intptr_t)0);
	for (k = 0; k < g.nlanguages; k++)
		WMAddMenuItem(g.languageMenu, g.languages[k], languageChosen, (void *)(intptr_t)(k + 1));
	g.session = -1;
	g.a11yBtn = iconButton(left, "preferences-desktop-accessibility-symbolic", openA11y);
	g.keyboardBtn = iconButton(left, "input-keyboard-symbolic", toggleKeyboard);
	g.layoutPop = WMCreatePopUpButton(left);
	for (k = 0; k < g.nlayouts; k++) {
		char *title = layoutTitle(k);

		WMAddPopUpButtonItem(g.layoutPop, title);
		wfree(title);
	}
	WMSetPopUpButtonSelectedItem(g.layoutPop, 0);
	WMSetPopUpButtonAction(g.layoutPop, layoutChanged, NULL);
	WMSetLabelFont(g.clock, WMBoldSystemFontOfSize(g.scr, CLOCK_PIXELS));
	WMSetLabelTextAlignment(g.clock, WACenter);
	g.battery = WMCreateDrawingArea(right);
	WMSetViewPaintProc(WMWidgetView(g.battery), paintBattery, NULL);
	g.powerBtn = iconButton(right, "system-shutdown-symbolic", openPower);
	WMAddBoxWidget(left, g.sessionBtn, False, True);
	WMAddBoxWidget(left, g.languageBtn, False, True);
	WMAddBoxSpace(left, WMSmallSpacing, False);
	WMAddBoxWidget(left, g.a11yBtn, False, True);
	WMAddBoxWidget(left, g.keyboardBtn, False, True);
	WMAddBoxWidget(left, g.layoutPop, False, True);
	WMAddBoxSpace(right, 0, True);
	WMAddBoxWidget(right, g.battery, False, True);
	WMAddBoxSpace(right, WMSmallSpacing, False);
	WMAddBoxWidget(right, g.powerBtn, False, True);
	WMMapSubwidgets(left);
	WMMapSubwidgets(right);
	WMMapSubwidgets(g.barBox);

	g.powerMenu = WMCreateMenu(g.scr, NULL);
	for (i = 0; i < NPOWERS; i++) {
		WMMenuItem *item;

		if (!WMPowerActionAvailable(powers[i].action))
			continue;
		if (wdm_bool("DisableRestartButtons") && (powers[i].action == WMPowerReboot || powers[i].action == WMPowerOff))
			continue;
		item = WMAddMenuItem(g.powerMenu, _(powers[i].item), powerChosen, (void *)(intptr_t)i);
		WMSetMenuItemIconName(g.powerMenu, item, powers[i].icon);
		g.powerItems[i] = item;
	}
	if (WMGetMenuItemCount(g.powerMenu) == 0 || g.mode != MODE_DAEMON)
		WMSetButtonEnabled(g.powerBtn, False);	/* nested and demo: never the real computer */

	g.a11yMenu = WMCreateMenu(g.scr, _("Accessibility"));
	WMSetMenuShowsIndicators(g.a11yMenu, True);
	for (k = 0; k < A11Y_COUNT; k++) {
		WMMenuItem *item;

		if (k == A11Y_READER && !WMSpeechAvailable())
			continue;
		item = WMAddMenuItem(g.a11yMenu, _(a11yTitles[k]), a11yChosen, (void *)(intptr_t)k);
		g.a11yItems[k] = item;
	}

	/* each menu of the bar once on the screen: its button unusable while it is torn off */
	watchTearOff(g.sessionMenu, g.sessionBtn);
	watchTearOff(g.languageMenu, g.languageBtn);
	watchTearOff(g.a11yMenu, g.a11yBtn);
	watchTearOff(g.powerMenu, g.powerBtn);

	/* the battery: only a computer that has one (a mouse's is not the computer's) */
	g.batteryPercent = -1;
	g.power = g.mode == MODE_SNAPSHOT ? NULL : power_supply_create(POWER_SUPPLY_DIR);
	if (g.power && g.power->nbatteries == 0) {
		power_supply_destroy(g.power);
		g.power = NULL;
	}
	if (g.power)
		WMAddPersistentTimerHandler(BATTERY_INTERVAL, readBattery, NULL);
	tickClock(NULL);
	WMAddPersistentTimerHandler(CLOCK_INTERVAL, tickClock, NULL);
}

/* a panel: a raised frame and the column that fills it */
static WMBox *makePanel(WMFrame **panel)
{
	WMBox *box;

	*panel = WMCreateFrame(g.back);
	WMSetFrameRelief(*panel, WRRaised);
	box = WMCreateColumnBox(*panel);
	WMSetViewExpandsToParent(WMWidgetView(box), WMDefaultMargin, WMDefaultMargin, WMDefaultMargin,
				 WMDefaultMargin);
	WMSetBoxSpacing(box, WMLargeSpacing);
	return box;
}

/*
 * A dialog (the password, a power action): the picture at the left, the
 * title and what is added to info beside it; under them Cancel at the
 * left, what is added to buttons and the action at the right (endDialog).
 */
typedef struct Dialog {
	WMBox *box, *top, *info, *buttons;
	WMLabel *picture, *title;
	WMButton *cancel;
} Dialog;

static Dialog beginDialog(WMFrame **panel, unsigned pictureSize, WMAction *cancelled)
{
	Dialog d;

	d.box = makePanel(panel);
	d.top = WMCreateRowBox(d.box);
	WMSetBoxSpacing(d.top, WMDefaultMargin);
	d.picture = WMCreateLabel(d.top);
	WMSetLabelImagePosition(d.picture, WIPImageOnly);
	WMSetWidgetPreferredSize(d.picture, pictureSize, pictureSize);
	WMAddBoxWidget(d.top, d.picture, False, False);
	d.info = WMCreateColumnBox(d.top);
	WMSetBoxSpacing(d.info, WMSmallSpacing);
	d.title = WMCreateLabel(d.info);
	WMSetLabelFont(d.title, WMBoldSystemFontOfSize(g.scr, NAME_PIXELS));
	WMAddBoxWidget(d.info, d.title, False, True);
	WMAddBoxWidget(d.top, d.info, True, False);	/* in the middle of the picture's height */
	WMAddBoxWidget(d.box, d.top, False, True);
	d.buttons = WMCreateRowBox(d.box);
	d.cancel = pushButton(d.buttons, cancelled);
	WMAddBoxWidget(d.buttons, d.cancel, False, True);
	WMAddBoxSpace(d.buttons, 0, True);
	WMAddBoxWidget(d.box, d.buttons, False, True);
	return d;
}

/* a text of the dialog, under the title: whole, on as many lines as it needs */
static WMLabel *dialogText(Dialog *d)
{
	WMLabel *l = WMCreateLabel(d->info);

	WMSetLabelWraps(l, True);
	WMAddBoxWidget(d->info, l, False, True);
	return l;
}

/* the last button, the one Return presses; the dialog's widgets shown */
static WMButton *endDialog(Dialog *d, WMAction *action)
{
	WMButton *ok = pushButton(d->buttons, action);

	WMSetButtonImageDefault(ok);
	WMAddBoxWidget(d->buttons, ok, False, True);
	WMMapSubwidgets(d->info);
	WMMapSubwidgets(d->top);
	WMMapSubwidgets(d->buttons);
	WMMapSubwidgets(d->box);
	WMMapWidget(d->box);
	return ok;
}

static void makeListPanel(void)
{
	char *banner = bannerText();
	const char *logo = wdm_string("Logo");
	int k;

	g.listBox = makePanel(&g.listPanel);
	g.personFont = WMBoldSystemFontOfSize(g.scr, PERSON_PIXELS);
	g.logo = WMCreateLabel(g.listBox);
	WMSetLabelImagePosition(g.logo, WIPImageOnly);
	if (*logo) {
		RImage *img = RLoadImageAtSize(logo, LOGO_SIZE, LOGO_SIZE);

		if (img) {
			WMPixmap *pix = WMCreatePixmapFromRImage(g.scr, img, 0);

			WMSetLabelImage(g.logo, pix);
			WMReleasePixmap(pix);
			RReleaseImage(img);
			WMAddBoxWidget(g.listBox, g.logo, False, True);
		}
	}
	g.title = WMCreateLabel(g.listBox);
	WMSetLabelFont(g.title, WMBoldSystemFontOfSize(g.scr, TITLE_PIXELS));
	WMSetLabelTextAlignment(g.title, WACenter);
	WMAddBoxWidget(g.listBox, g.title, False, True);
	g.banner = wrappedLabel(g.listBox);
	if (banner) {
		WMSetLabelText(g.banner, banner);
		WMAddBoxWidget(g.listBox, g.banner, False, True);
		wfree(banner);
	}
	g.list = WMCreateList(g.listBox);
	WMSetListUserDrawProc(g.list, paintPerson);
	WMSetListUserDrawItemHeight(g.list, ROW_HEIGHT);
	/* Return or a double click: the password; a click on the row highlighted too (listClicked) */
	WMSetListDoubleAction(g.list, personChosen, NULL);
	WMCreateEventHandler(WMWidgetView(g.list), ButtonReleaseMask, listClicked, NULL);
	for (k = 0; k < WMGetArrayItemCount(g.people); k++)
		WMAddListItem(g.list, ((Person *)WMGetFromArray(g.people, k))->account->realName);
	/* as high as the rows that fit on the screen (sizeList) */
	WMSetWidgetPreferredSize(g.list, 0, (unsigned)(ROW_HEIGHT + WMSmallSpacing));
	WMAddBoxWidget(g.listBox, g.list, True, True);
	g.timedLabel = wrappedLabel(g.listBox);
	WMAddBoxWidget(g.listBox, g.timedLabel, False, True);
	{
		/* "Not listed?": a button of its own, at the middle */
		WMBox *row = WMCreateRowBox(g.listBox);

		WMAddBoxSpace(row, 0, True);
		g.notListed = pushButton(row, notListed);
		WMAddBoxWidget(row, g.notListed, False, True);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(g.listBox, row, False, True);
		WMMapSubwidgets(row);
	}
	WMMapSubwidgets(g.listBox);
	WMMapWidget(g.listBox);
}

/*
 * The password, wide and low: the picture at the left, the name, what is
 * asked and the field beside it (the eye at its end); under them Cancel at
 * the left, the way of signing in (when there are several) and Sign In at
 * the right. The session and the language are in the bar.
 */
static void makeAuthPanel(void)
{
	Dialog d;
	int i;

	d = beginDialog(&g.authPanel, AVATAR_LARGE, cancel);
	g.authBox = d.box;
	g.avatar = d.picture;
	g.name = d.title;
	g.backBtn = d.cancel;
	{
		/* someone typing a name ("Not listed?"): a person's outline on a gray square, as the
		 * pictures of the people are (the Waymaker icons have it) */
		g.unknownAvatar = WMCreatePixmapFromIconName(g.scr, "wdm-avatar-unknown", AVATAR_LARGE);
	}
	g.prompt = dialogText(&d);	/* PAM's question */
	g.field = WMCreateTextField(d.info);
	WMSetTextFieldDelegate(g.field, &fieldDelegate);
	WMCreateEventHandler(WMWidgetView(g.field), KeyPressMask, fieldKey, NULL);
	WMAddBoxWidget(d.info, g.field, False, True);
	g.note = dialogText(&d);	/* what is said */

	g.methodPop = WMCreatePopUpButton(d.buttons);
	for (i = 0; i < NMETHODS; i++)
		if (wdm_bool(methodKeys[i])) {
			g.methodIndex[g.nmethods++] = i;
			WMAddPopUpButtonItem(g.methodPop, _(methodTitles[i]));
		}
	if (g.nmethods == 0) {
		g.methodIndex[g.nmethods++] = 0;	/* none enabled: the password still */
		WMAddPopUpButtonItem(g.methodPop, _(methodTitles[0]));
	}
	WMSetPopUpButtonSelectedItem(g.methodPop, 0);
	WMSetPopUpButtonAction(g.methodPop, methodChanged, NULL);
	if (g.nmethods > 1)
		WMAddBoxWidget(d.buttons, g.methodPop, False, True);
	g.signIn = endDialog(&d, submit);
	if (g.nmethods < 2)
		WMUnmapWidget(g.methodPop);
}

/*
 * The question of a power action, in the place of the login: its icon at
 * the left, what it is and the question beside it; under them Cancel at
 * the left and the action at the right, as the password's buttons.
 */
static void makePowerPanel(void)
{
	Dialog d = beginDialog(&g.powerPanel, POWER_ICON_SIZE, powerCancelled);

	g.powerAsked = -1;
	g.powerBox = d.box;
	g.powerIcon = d.picture;
	g.powerTitle = d.title;
	g.powerCancel = d.cancel;
	g.powerText = dialogText(&d);
	g.powerOk = endDialog(&d, powerConfirmed);
}

/*
 * The window's close button (--nested, --demo: a window of the desktop):
 * the attempt given up, the login screen ends, and wdm --nested with it.
 * Under the daemon it is the whole screen, without a close button.
 */
static void windowClosed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (g.mode == MODE_DAEMON)
		return;
	sendMessage(WDM_MSG_CANCEL, NULL);
	exit(0);
}

static void makeScreen(Bool fullscreen)
{
	g.win = WMCreateWindowWithStyle(g.scr, "wdm-greeter", fullscreen ? WMBorderlessWindowMask
								 : WMTitledWindowMask | WMResizableWindowMask);
	WMSetWindowTitle(g.win, _("Login"));
	WMSetWindowCloseAction(g.win, windowClosed, NULL);
	if (fullscreen) {
		WMSetWindowFullscreen(g.win, True);
		/* the first monitor (the primary one), the backgrounds on the others: never two on one, covering the login */
		if (WMScreenOutputCount(g.scr) > 1) {
			WMSetWindowFullscreenOutput(g.win, 1);
			g.loginOutput = 1;
		}
	}
	WMResizeWidget(g.win, fullscreen ? WMScreenWidth(g.scr) : WINDOW_W, fullscreen ? WMScreenHeight(g.scr) : WINDOW_H);
	WMSetWindowZoomEnabled(g.win, True);
	g.back = WMCreateFrame(g.win);
	WMSetFrameRelief(g.back, WRFlat);
	WMSetViewExpandsToParent(WMWidgetView(g.back), 0, 0, 0, 0);
	g.backs[0].frame = g.back;
	g.nbacks = 1;
	WMSetViewPaintProc(WMWidgetView(g.back), paintBack, &g.backs[0]);
	makeBar();
	makeListPanel();
	makeAuthPanel();
	makePowerPanel();
	g.keyboard = WMCreateKeyboardView(g.back, screenLayout(g.nlayouts > 0 ? g.layouts[0] : NULL));
	WMSetKeyboardViewHideAction(g.keyboard, keyboardHidden, NULL);
	WMSetKeyboardViewTarget(g.keyboard, g.win);

	WMRealizeWidget(g.win);
	WMMapSubwidgets(g.bar);
	WMUnmapWidget(g.battery);	/* until a battery is read */
	readBattery(NULL);
	WMMapWidget(g.back);
	WMMapWidget(g.bar);
	WMUnmapWidget(g.keyboard);
	WMSetViewNotifySizeChanges(WMWidgetView(g.win), True);
	WMAddNotificationObserver(sizeChanged, NULL, WMViewSizeDidChangeNotification, WMWidgetView(g.win));
	WMAddNotificationObserver(sizeChanged, NULL, WMWindowZoomDidChangeNotification, g.win);
	WMAddNotificationObserver(languageNotified, NULL, WMLanguageDidChangeNotification, NULL);
	/* another person's fonts: the panels sized for them */
	WMAddNotificationObserver(sizeChanged, NULL, WMSystemFontsDidChangeNotification, NULL);
	WMAddNotificationObserver(personHighlighted, NULL, WMListSelectionDidChangeNotification, g.list);
	applyTexts();
	WMMapWidget(g.win);
	WMUnmapWidget(g.powerPanel);
	if (wdm_bool("DisableUserList") || WMGetArrayItemCount(g.people) == 0) {
		WMUnmapWidget(g.listPanel);
		resetTimed();	/* no room for the timed login's line when there is none, as with the list */
		showAuth(-1);
	} else {
		WMUnmapWidget(g.authPanel);
		showList();
	}
	applyA11y();
}

static void othersLate(void *data)
{
	(void)data;
	g.othersTimer = NULL;
	makeOtherScreens();
}

/* the other monitors: the background alone */
static void makeOtherScreens(void)
{
	int i;

	if (!g.othersPending)
		return;
	g.othersPending = False;
	if (g.othersTimer) {
		WMDeleteTimerHandler(g.othersTimer);
		g.othersTimer = NULL;
	}

	for (i = g.nothers + 2; i <= WMScreenOutputCount(g.scr) && g.nothers < MAX_OTHERS; i++) {
		WMWindow *w = WMCreateWindowWithStyle(g.scr, "wdm-background", WMBorderlessWindowMask);
		WMFrame *f;

		g.others[g.nothers] = w;
		g.otherOutput[g.nothers++] = i;
		WMSetWindowFullscreen(w, True);
		WMSetWindowFullscreenOutput(w, i);
		WMSetWindowRefusesKeyboard(w, True);	/* the keys stay on the login, wherever one clicks */
		f = WMCreateFrame(w);
		WMSetViewExpandsToParent(WMWidgetView(f), 0, 0, 0, 0);
		g.backs[g.nbacks].frame = f;
		WMSetViewPaintProc(WMWidgetView(f), paintBack, &g.backs[g.nbacks++]);
		WMRealizeWidget(w);
		WMMapSubwidgets(w);
		WMMapWidget(w);
	}
}

/* the last of the other monitors' backgrounds goes */
static void dropOtherScreen(void)
{
	Back *b = &g.backs[--g.nbacks];

	WMDestroyWidget(g.others[--g.nothers]);
	if (b->now)
		WMReleasePixmap(b->now);
	if (b->before)
		WMReleasePixmap(b->before);
	memset(b, 0, sizeof(*b));
}

/*
 * A monitor plugged in, unplugged or turned on after the login screen came
 * up (one behind a USB-C dock comes seconds later), or the primary one now
 * listed first: the login on the primary monitor, a background on each of
 * the others. With LoginMonitor = Pointer the pointer takes it from there.
 */
static void placeScreens(void *data)
{
	int i, count = WMScreenOutputCount(g.scr);

	(void)data;
	g.monitorsTimer = NULL;
	while (g.nothers > 0 && g.nothers > count - 1)
		dropOtherScreen();
	g.loginOutput = 1;
	WMSetWindowFullscreenOutput(g.win, 1);
	for (i = 0; i < g.nothers; i++) {
		g.otherOutput[i] = i + 2;
		WMSetWindowFullscreenOutput(g.others[i], i + 2);
	}
	/* still waiting for the login's window (othersPending): made then, for the monitors there are */
	if (!g.othersPending && g.nothers < count - 1) {
		g.othersPending = True;
		makeOtherScreens();
	}
}

static void monitorsChanged(void *observer, WMNotification *notification)
{
	(void)observer;
	(void)notification;
	if (g.monitorsTimer)
		WMDeleteTimerHandler(g.monitorsTimer);
	g.monitorsTimer = WMAddTimerHandler(MONITORS_SETTLE_MS, placeScreens, NULL);
}

int main(int argc, char **argv)
{
	const char *snap = NULL, *snapUser = NULL;
	unsigned snapW = WINDOW_W, snapH = WINDOW_H;
	Bool fullscreen;
	int i;

	WMInitializeApplication("wdm-greeter", &argc, argv);
	WMAddCatalogs(WDMCatalogs);
	g.mode = MODE_DAEMON;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--nested") == 0)
			g.mode = MODE_NESTED;
		else if (strcmp(argv[i], "--demo") == 0)
			g.mode = MODE_DEMO;
		else if (strcmp(argv[i], "-snapshot") == 0 && i + 1 < argc) {
			snap = argv[++i];
			if (i + 1 < argc && sscanf(argv[i + 1], "%ux%u", &snapW, &snapH) == 2)
				i++;
			if (i + 1 < argc)
				snapUser = argv[++i];	/* the password asked of this one */
		} else {
			fprintf(stderr, "usage: wdm-greeter [--nested | --demo | -snapshot FILE [WxH [USER | :suspend | "
					":hibernate | :restart | :poweroff]]]\n");
			return 2;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);	/* the power commands: not waited for */
	wdm_config_load();
	setlocale(LC_TIME, "");
	if (*wdm_string("Language") && getenv("LANG") == NULL)
		WMSetLanguage(wdm_string("Language"));
	if (snap) {
		g.mode = MODE_SNAPSHOT;
		g.scr = WMCreateScreen(WMCreateHeadlessBackend(snapW, snapH));
		if (g.scr == NULL)
			return 1;
	} else {
		g.scr = WMOpenScreen(NULL);
		if (g.scr == NULL) {
			wdm_log("no Wayland display");
			return 1;
		}
		if ((g.mode == MODE_DAEMON || g.mode == MODE_NESTED) && !connectDaemon()) {
			wdm_log("no login manager (%s)", getenv(WDM_SOCKET_ENV) ? getenv(WDM_SOCKET_ENV) : "WDM_SOCKET unset");
			return 1;
		}
	}
	/* its menus torn off stay over the login screen, placed and dragged by it, whatever the compositor */
	WMSetMenusTearOffInside(g.scr, True);
	loadA11y();
	readPeople();
	chooseTheme(NULL);	/* the last one's look before anything is drawn */
	g.sessions = wdm_sessions(wdm_bool("WaylandEnable"), wdm_bool("XorgEnable"));
	readLanguages();
	readLayouts();
	g.previousHook = WMHookEventHandler(hook);
	fullscreen = g.mode == MODE_DAEMON;
	makeScreen(fullscreen);
	if (fullscreen)
		WMAddNotificationObserver(monitorsChanged, NULL, WMScreenOutputsDidChangeNotification, g.scr);
	/*
	 * The other monitors once the login window is shown and has the
	 * keyboard: made with it, one of them could be shown first and keep the
	 * keyboard, nothing typed or clicked reaching the login. Late: anyway.
	 */
	if (fullscreen && WMScreenOutputCount(g.scr) > 1) {
		g.othersPending = True;
		g.othersTimer = WMAddTimerHandler(OTHERS_LATE_MS, othersLate, NULL);
	}
	if (snap) {
		RImage *img;

		for (i = 0; snapUser && i < WMGetArrayItemCount(g.people); i++)
			if (strcmp(personName(i), snapUser) == 0)
				showAuth(i);
		for (i = 0; snapUser && i < NPOWERS; i++)
			if (strcmp(powers[i].snapshot, snapUser) == 0)
				showPower(i);
		for (i = 0; i < SNAPSHOT_ROUNDS; i++)
			WMProcessEvents(g.scr, 0);	/* the demo's answers */
		WMFlushScreen(g.scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(g.win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(g.scr);
	return 0;
}
