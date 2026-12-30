/*
 * accessibility.c -- high contrast, visual alerts, the keys made easier,
 * the screen reader (WAccessibility.h)
 *
 * The colors are the palette's (screen.c): high contrast and the flash of a
 * visual alert are two more ways of making it, the shapes untouched.
 *
 * The keys go through an event hook installed the first time a key option
 * is turned on (the hook there was is called after it): sticky keys add
 * the latched modifiers to the next key, slow keys hold a press back until
 * the key has been down long enough and then deliver it, bounce keys drop
 * a press that comes too soon after the same key was let go.
 *
 * Speech runs a program of the system, never linked: spd-say, else
 * espeak-ng, else espeak, with the language of the program; the screen
 * reader says what gets the focus (WMViewFocusDidChangeNotification).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WAccessibility.h>
#include <WINGs/WCmdRun.h>

#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FLASH_MS 180	/* how long a visual alert turns the colors around */
#define REAP_INTERVAL 500	/* ms between looks at a speech program that ended */

/* --- colors ------------------------------------------------------------ */

void WMSetHighContrast(WMScreen *scr, Bool flag)
{
	if (scr == NULL || scr->highContrast == (flag != 0))
		return;
	scr->highContrast = flag != 0;
	W_ApplyPalette(scr);
}

Bool WMGetHighContrast(WMScreen *scr)
{
	return scr && scr->highContrast;
}

void WMSetVisualBell(WMScreen *scr, Bool flag)
{
	if (scr)
		scr->visualBell = flag != 0;
}

Bool WMGetVisualBell(WMScreen *scr)
{
	return scr && scr->visualBell;
}

static void flashEnd(void *data)
{
	WMScreen *scr = data;

	scr->flashing = False;
	W_ApplyPalette(scr);
}

void WMFlashScreen(WMScreen *scr)
{
	if (scr == NULL || scr->flashing)
		return;
	scr->flashing = True;
	W_ApplyPalette(scr);
	WMAddTimerHandler(FLASH_MS, flashEnd, scr);
}

/* --- the keys ------------------------------------------------------------ */

static struct {
	Bool sticky;
	unsigned latched, locked;
	unsigned downMod;	/* the modifier pressed now, alone so far */
	Bool chord;	/* another key while it was down: an ordinary shortcut */
	int slow, bounce;
	/* slow keys: the press held back */
	Bool pending;
	WMEvent pendingEvent;
	WMHandlerID pendingTimer;
	unsigned acceptedKey;	/* down long enough: its repeats and its release go on */
	/* bounce keys */
	unsigned lastKey;
	long lastRelease;
	unsigned bouncedKey;	/* its release is dropped too */
	Bool hooked, reinjecting;
	WMEventHook *previous;
} keys;

static long nowMs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static unsigned modifierOf(unsigned keysym)
{
	switch (keysym) {
	case WK_Shift_L:
	case WK_Shift_R:
		return ShiftMask;
	case WK_Control_L:
	case WK_Control_R:
		return ControlMask;
	case WK_Alt_L:
	case WK_Alt_R:
	case 0xffe7:	/* Meta_L */
	case 0xffe8:	/* Meta_R */
		return Mod1Mask;
	case WK_Super_L:
	case 0xffec:	/* Super_R */
		return Mod4Mask;
	default:
		return 0;
	}
}

static int hook(WMEvent *event)
{
	if ((event->type == KeyPress || event->type == KeyRelease) && !keys.reinjecting &&
	    !WMFilterAccessKeyEvent(event))
		return 1;
	return keys.previous ? keys.previous(event) : 0;
}

static void installHook(void)
{
	if (keys.hooked)
		return;
	keys.hooked = True;
	keys.previous = WMHookEventHandler(hook);
}

void WMSetStickyKeys(Bool flag)
{
	keys.sticky = flag != 0;
	keys.latched = keys.locked = keys.downMod = 0;
	if (keys.sticky)
		installHook();
}

Bool WMGetStickyKeys(void)
{
	return keys.sticky;
}

unsigned WMGetStickyModifiers(void)
{
	return keys.latched | keys.locked;
}

unsigned WMGetStickyLockedModifiers(void)
{
	return keys.locked;
}

static void dropPending(void)
{
	if (keys.pendingTimer)
		WMDeleteTimerHandler(keys.pendingTimer);
	keys.pendingTimer = NULL;
	if (keys.pending && keys.pendingEvent.window)
		W_ReleaseView(keys.pendingEvent.window);
	keys.pending = False;
}

void WMSetSlowKeys(int delay)
{
	keys.slow = delay > 0 ? delay : 0;
	dropPending();
	keys.acceptedKey = 0;
	if (keys.slow)
		installHook();
}

int WMGetSlowKeys(void)
{
	return keys.slow;
}

void WMSetBounceKeys(int delay)
{
	keys.bounce = delay > 0 ? delay : 0;
	keys.lastKey = keys.bouncedKey = 0;
	if (keys.bounce)
		installHook();
}

int WMGetBounceKeys(void)
{
	return keys.bounce;
}

/* the press held long enough: it goes on now */
static void slowAccept(void *data)
{
	WMEvent ev = keys.pendingEvent;
	W_View *window = ev.window;

	(void)data;
	keys.pendingTimer = NULL;
	keys.pending = False;
	keys.acceptedKey = ev.keysym;
	if (window && window->flags.dead) {
		W_ReleaseView(window);
		return;
	}
	ev.time = 0;
	keys.reinjecting = True;
	WMFilterAccessKeyEvent(&ev);	/* sticky keys still apply */
	WMHandleEvent(&ev);
	keys.reinjecting = False;
	if (window)
		W_ReleaseView(window);
}

/* sticky keys on a key that goes on: the latched modifiers added, then let go */
static Bool stickyFilter(WMEvent *event)
{
	unsigned mod = modifierOf(event->keysym);

	if (mod) {
		if (event->type == KeyPress) {
			if (keys.downMod != mod)
				keys.chord = False;
			keys.downMod = mod;
		} else if (keys.downMod == mod) {
			if (!keys.chord) {
				/* alone: latched; again: locked; once more: free */
				if (keys.locked & mod)
					keys.locked &= ~mod;
				else if (keys.latched & mod) {
					keys.latched &= ~mod;
					keys.locked |= mod;
				} else
					keys.latched |= mod;
			}
			keys.downMod = 0;
			keys.chord = False;
		}
		return True;
	}
	if (event->type == KeyPress) {
		unsigned add = keys.latched | keys.locked;

		if (keys.downMod)
			keys.chord = True;
		if (add) {
			event->state |= add;
			/* a letter typed with Shift held by sticky keys comes in capitals */
			if ((add & ShiftMask) && event->text[0] && event->text[1] == 0 && islower((unsigned char)event->text[0])) {
				event->text[0] = (char)toupper((unsigned char)event->text[0]);
				if (event->keysym >= 'a' && event->keysym <= 'z')
					event->keysym = (unsigned)toupper((int)event->keysym);
			}
			/* Control held: the key is a shortcut, it types nothing */
			if (add & (ControlMask | Mod1Mask | Mod4Mask))
				event->text[0] = 0;
		}
		keys.latched = 0;
	}
	return True;
}

Bool WMFilterAccessKeyEvent(WMEvent *event)
{
	if (event->type != KeyPress && event->type != KeyRelease)
		return True;
	/* bounce keys: the same key again too soon */
	if (keys.bounce && !keys.reinjecting) {
		if (event->type == KeyPress) {
			if (event->keysym == keys.lastKey && nowMs() - keys.lastRelease < keys.bounce &&
			    keys.bouncedKey != event->keysym) {
				keys.bouncedKey = event->keysym;
				return False;
			}
			if (keys.bouncedKey == event->keysym)
				return False;	/* its repeats */
		} else {
			if (keys.bouncedKey == event->keysym) {
				keys.bouncedKey = 0;
				return False;
			}
			keys.lastKey = event->keysym;
			keys.lastRelease = nowMs();
		}
	}
	/* slow keys: a press counts once the key has been down long enough */
	if (keys.slow && !keys.reinjecting) {
		if (event->type == KeyPress) {
			if (keys.acceptedKey == event->keysym)
				goto pass;	/* held: its repeats */
			if (keys.pending && keys.pendingEvent.keysym == event->keysym)
				return False;
			dropPending();
			keys.acceptedKey = 0;
			keys.pending = True;
			keys.pendingEvent = *event;
			if (event->window)
				W_RetainView(event->window);
			keys.pendingTimer = WMAddTimerHandler(keys.slow, slowAccept, NULL);
			return False;
		}
		if (keys.pending && keys.pendingEvent.keysym == event->keysym) {
			dropPending();	/* let go too soon: nothing typed */
			return False;
		}
		if (keys.acceptedKey == event->keysym)
			keys.acceptedKey = 0;
	}
pass:
	if (keys.sticky && !(keys.reinjecting && event->type == KeyRelease))
		return stickyFilter(event);
	return True;
}

/* --- speech ---------------------------------------------------------------- */

static struct {
	char *program;	/* W_SetSpeechProgram */
	char *last;
	pid_t pid;	/* espeak saying something: killed to interrupt */
	WMHandlerID reaper;
} speech;

void W_SetSpeechProgram(const char *program)
{
	wfree(speech.program);
	speech.program = program ? wstrdup(program) : NULL;
}

const char *W_LastSpokenText(void)
{
	return speech.last;
}

static const char *speechProgram(void)
{
	static const char *const programs[] = { "spd-say", "espeak-ng", "espeak" };
	size_t i;

	if (speech.program)
		return speech.program;
	for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
		if (cmd_have(programs[i]))
			return programs[i];
	return NULL;
}

Bool WMSpeechAvailable(void)
{
	return speechProgram() != NULL;
}

static void reap(void *data)
{
	(void)data;
	speech.reaper = NULL;
	if (speech.pid > 0) {
		if (waitpid(speech.pid, NULL, WNOHANG) == 0) {
			speech.reaper = WMAddTimerHandler(REAP_INTERVAL, reap, NULL);
			return;
		}
		speech.pid = 0;
	}
}

static pid_t run(const char *program, char *const argv[])
{
	pid_t pid = fork();

	if (pid == 0) {
		int fd;

		/* quiet, and the speech never on the program's own terminal */
		fd = open("/dev/null", O_RDWR);
		if (fd >= 0) {
			dup2(fd, 0);
			dup2(fd, 1);
			dup2(fd, 2);
			if (fd > 2)
				close(fd);
		}
		setsid();
		execvp(program, argv);
		_exit(127);
	}
	return pid;
}

/* the language as speech programs know it: "pt", "pt-br", "en-us" */
static void voiceOf(char *out, size_t size, Bool withCountry)
{
	const char *lang = WMGetLanguage();
	size_t i, n = 0;

	if (lang == NULL || *lang == 0 || strcmp(lang, "C") == 0 || strcmp(lang, "POSIX") == 0)
		lang = "en";
	for (i = 0; lang[i] && lang[i] != '.' && lang[i] != '@' && n + 1 < size; i++) {
		if (lang[i] == '_') {
			if (!withCountry)
				break;
			out[n++] = '-';
		} else {
			out[n++] = (char)tolower((unsigned char)lang[i]);
		}
	}
	out[n] = 0;
}

void WMStopSpeaking(void)
{
	const char *program = speechProgram();

	if (speech.pid > 0) {
		kill(-speech.pid, SIGTERM);
		waitpid(speech.pid, NULL, 0);
		speech.pid = 0;
	}
	if (program && strcmp(program, "spd-say") == 0 && speech.program == NULL) {
		char *argv[] = { "spd-say", "-C", NULL };
		pid_t pid = run("spd-say", argv);

		if (pid > 0)
			waitpid(pid, NULL, 0);
	}
}

void WMSpeak(const char *text, Bool interrupt)
{
	const char *program = speechProgram();
	char voice[32], *copy;
	pid_t pid;

	if (text == NULL || *text == 0)
		return;
	wfree(speech.last);
	speech.last = wstrdup(text);
	if (program == NULL)
		return;
	if (interrupt)
		WMStopSpeaking();
	else
		reap(NULL);
	copy = wstrdup(text);
	if (speech.program) {
		char *argv[] = { speech.program, copy, NULL };

		pid = run(program, argv);
	} else if (strcmp(program, "spd-say") == 0) {
		char *argv[] = { "spd-say", "-l", voice, "--", copy, NULL };

		voiceOf(voice, sizeof(voice), False);
		pid = run(program, argv);
	} else {
		char *argv[] = { (char *)program, "-v", voice, "--", copy, NULL };

		/* espeak-ng knows pt-br, en-us...; a language alone otherwise */
		voiceOf(voice, sizeof(voice), strncmp(WMGetLanguage() ? WMGetLanguage() : "", "pt_BR", 5) == 0 ||
						     strncmp(WMGetLanguage() ? WMGetLanguage() : "", "en_US", 5) == 0);
		pid = run(program, argv);
	}
	wfree(copy);
	if (pid > 0) {
		if (speech.pid > 0)
			waitpid(speech.pid, NULL, WNOHANG);
		speech.pid = pid;
		if (speech.reaper == NULL)
			speech.reaper = WMAddTimerHandler(REAP_INTERVAL, reap, NULL);
	}
}

/* --- the screen reader ------------------------------------------------------ */

void WMSetWidgetAccessibleName(WMWidget *w, const char *name)
{
	W_View *view = W_VIEW(w);

	wfree(view->accessibleName);
	view->accessibleName = name && *name ? wstrdup(name) : NULL;
}

const char *WMGetWidgetAccessibleName(WMWidget *w)
{
	return W_VIEW(w)->accessibleName;
}

static void append(char **out, const char *text)
{
	char *s;

	if (text == NULL || *text == 0)
		return;
	s = *out ? wstrprintf("%s, %s", *out, text) : wstrdup(text);
	wfree(*out);
	*out = s;
}

static char *describeView(W_View *view)
{
	char *out = NULL;

	if (view == NULL)
		return NULL;
	if (view->accessibleName)
		append(&out, view->accessibleName);
	if (view->self == NULL)
		return out ? out : (view->balloonText ? wstrdup(view->balloonText) : NULL);
	switch (W_CLASS(view->self)) {
	case WC_Button: {
		WMButton *b = view->self;
		WMButtonType type = W_ButtonType(b);
		char *text = WMGetButtonText(b);

		if (view->accessibleName == NULL)
			append(&out, text ? text : view->balloonText);
		if (type == WBTSwitch || type == WBTTriState) {
			append(&out, _("check box"));
			append(&out, WMGetButtonSelected(b) ? _("checked") : _("not checked"));
		} else if (type == WBTSlideSwitch) {
			append(&out, _("switch"));
			append(&out, WMGetButtonSelected(b) ? _("on") : _("off"));
		} else if (type == WBTRadio) {
			append(&out, _("radio button"));
			append(&out, WMGetButtonSelected(b) ? _("selected") : _("not selected"));
		} else if (type == WBTToggle || type == WBTPushOnPushOff || type == WBTOnOff) {
			append(&out, _("toggle button"));
			append(&out, WMGetButtonSelected(b) ? _("on") : _("off"));
		} else {
			append(&out, _("button"));
		}
		if (!WMGetButtonEnabled(b))
			append(&out, _("unavailable"));
		break;
	}
	case WC_TextField: {
		WMTextField *t = view->self;

		if (view->accessibleName == NULL)
			append(&out, WMGetTextFieldPlaceholder(t));
		if (W_TextFieldIsSecure(t)) {
			append(&out, _("secure text field"));
		} else {
			char *text = WMGetTextFieldText(t);

			append(&out, _("text field"));
			append(&out, text);
			wfree(text);
		}
		break;
	}
	case WC_PopUpButton: {
		WMPopUpButton *p = view->self;
		int i = WMGetPopUpButtonSelectedItem(p);

		append(&out, _("pop-up button"));
		if (i >= 0)
			append(&out, WMGetPopUpButtonItem(p, i));
		break;
	}
	case WC_List: {
		WMListItem *item = WMGetListSelectedItem(view->self);

		append(&out, _("list"));
		if (item)
			append(&out, item->text);
		break;
	}
	case WC_Label:
		if (view->accessibleName == NULL)
			append(&out, WMGetLabelText(view->self));
		break;
	case WC_Slider: {
		char n[32];

		snprintf(n, sizeof(n), "%d", WMGetSliderValue(view->self));
		append(&out, _("slider"));
		append(&out, n);
		break;
	}
	default:
		if (out == NULL && view->balloonText)
			append(&out, view->balloonText);
		break;
	}
	return out;
}

char *WMDescribeWidget(WMWidget *w)
{
	return w ? describeView(W_VIEW(w)) : NULL;
}

static void focusChanged(void *observer, WMNotification *notification)
{
	WMScreen *scr = observer;
	W_View *view = WMGetNotificationClientData(notification);
	char *text;

	if (!scr->screenReader || view == NULL || view->screen != scr)
		return;
	text = describeView(view);
	if (text)
		WMSpeak(text, True);
	wfree(text);
}

void WMSetScreenReader(WMScreen *scr, Bool flag)
{
	if (scr == NULL || scr->screenReader == (flag != 0))
		return;
	scr->screenReader = flag != 0;
	if (flag)
		WMAddNotificationObserver(focusChanged, scr, WMViewFocusDidChangeNotification, NULL);
	else {
		WMRemoveNotificationObserverWithName(scr, WMViewFocusDidChangeNotification, NULL);
		WMStopSpeaking();
	}
}

Bool WMGetScreenReader(WMScreen *scr)
{
	return scr && scr->screenReader;
}
