/*
 * WAccessibility.h -- what a program does for people who see, hear or type
 * differently: the accessibility menu of a login screen, of any program
 *
 *   High contrast    the widgets in black and white, their shapes as they
 *                    are (NeXT's reliefs, checks and knobs), only the
 *                    colors changed;
 *   Visual alerts    WMBell flashes the windows instead of only beeping;
 *   Sticky keys      Shift, Control, Alt and Super pressed and let go stay
 *                    held for the next key (twice: locked until pressed
 *                    again), for typing a shortcut one key at a time;
 *   Slow keys        a key counts only when held down for a while: keys
 *                    brushed by mistake type nothing;
 *   Bounce keys      a key pressed again too soon after it was let go is
 *                    ignored: a hand that shakes types a letter once;
 *   Screen reader    what gets the keyboard focus said aloud (its name,
 *                    what it is, its text: "Password, secure text field"),
 *                    and whatever the program says with WMSpeak; through
 *                    the speech programs of the system, nothing linked:
 *                    spd-say (speech-dispatcher), espeak-ng or espeak.
 *
 * The keys are filtered in the program's own event dispatch (an event hook
 * installed once, chained to the one there was), so they work under any
 * compositor; the compositor's own keyboard settings are not touched.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WACCESSIBILITY_H_
#define _WACCESSIBILITY_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the widgets in black and white (every window of the program, at once) */
void WMSetHighContrast(WMScreen *scr, Bool flag);
Bool WMGetHighContrast(WMScreen *scr);

/* WMBell flashes every window of the program in the colors turned around for a moment */
void WMSetVisualBell(WMScreen *scr, Bool flag);
Bool WMGetVisualBell(WMScreen *scr);
/* the flash alone (what WMBell does then) */
void WMFlashScreen(WMScreen *scr);

/* --- the keys -------------------------------------------------------- */

void WMSetStickyKeys(Bool flag);
Bool WMGetStickyKeys(void);
/* the modifiers sticky keys hold now for the next key (ShiftMask, ControlMask, Mod1Mask, Mod4Mask) */
unsigned WMGetStickyModifiers(void);
/* what is held only for the next key, and what is locked */
unsigned WMGetStickyLockedModifiers(void);

#define WMDefaultSlowKeysDelay 300	/* ms a key is held down before it types */
#define WMDefaultBounceKeysDelay 300	/* ms after a key is let go that it is ignored */

/* 0: off; else the milliseconds a key is held before it counts */
void WMSetSlowKeys(int delay);
int WMGetSlowKeys(void);
/* 0: off; else the milliseconds after a key is let go that the same key is ignored */
void WMSetBounceKeys(int delay);
int WMGetBounceKeys(void);

/*
 * The filter of the keys alone, without the dispatch (tests, a program with
 * an event loop of its own): the event as it should go on, False when it is
 * swallowed. Slow keys answer False for a press and deliver it later
 * through WMHandleEvent, from a timer.
 */
Bool WMFilterAccessKeyEvent(WMEvent *event);

/* --- speech and the screen reader ----------------------------------- */

/* a speech program is installed (spd-say, espeak-ng, espeak) */
Bool WMSpeechAvailable(void);
/* the text said, in the language of the program; interrupt: what was being said stops */
void WMSpeak(const char *text, Bool interrupt);
/* what is being said stops */
void WMStopSpeaking(void);

/* what gets the focus is said, its name, its kind and its text */
void WMSetScreenReader(WMScreen *scr, Bool flag);
Bool WMGetScreenReader(WMScreen *scr);
/* the name the screen reader says for a widget with no text of its own (an image button, a field) */
void WMSetWidgetAccessibleName(WMWidget *w, const char *name);
const char *WMGetWidgetAccessibleName(WMWidget *w);
/* what the screen reader says of it: "Sign In, button"; new string */
char *WMDescribeWidget(WMWidget *w);

/* tests: the program run to speak (argv[0], NULL: looked for in PATH) and nothing else; the last text said */
void W_SetSpeechProgram(const char *program);
const char *W_LastSpokenText(void);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
