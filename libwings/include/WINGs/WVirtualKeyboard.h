/*
 * WVirtualKeyboard.h -- a keyboard on the screen, for touchscreens
 *
 * The keys, where they are, what a tap on them types, and how they look,
 * drawn into premultiplied ARGB pixels in the colors of the theme and the
 * relief of Window Maker. Who shows it (the compositor) places it, moves
 * it, animates it and sends what it types to the programs; the keyboard
 * only says what to send:
 *
 *   a full keyboard in five rows, numbers and punctuation above the
 *   letters, Tab, Esc, Ctrl, Alt, the arrows, Backspace and Enter (a
 *   terminal needs them); Shift for one letter, twice for Caps Lock; Ctrl
 *   and Alt held for the next key; a page of accented letters (á é ã ç...)
 *   and a page of symbols (! @ # [ ] { } < > ? | ~...), each typed with one
 *   tap, instead of the letters; the symbol a key types with Shift shown in
 *   its corner; a bar over the keys to drag it by, and a key that hides it.
 *
 * Layouts: "us" (the default) and "br" (ç beside l, as ABNT2).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WVIRTUALKEYBOARD_H_
#define _WVIRTUALKEYBOARD_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <stdint.h>

#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WMVirtualKeyboard WMVirtualKeyboard;

/* what a key does */
typedef enum {
	WMVKChar,	/* types its symbol (its shifted one with Shift or Caps Lock) */
	WMVKBackspace,
	WMVKEnter,
	WMVKSpace,
	WMVKTab,
	WMVKEscape,
	WMVKLeft,
	WMVKRight,
	WMVKUp,
	WMVKDown,
	WMVKShift,	/* the next letter in capitals; twice: Caps Lock */
	WMVKControl,	/* held for the next key */
	WMVKAlt,	/* held for the next key */
	WMVKAccents,	/* the accented letters instead of the letters, and back */
	WMVKSymbols,	/* the symbols instead of the letters, and back */
	WMVKHide	/* the keyboard goes away */
} WMVKKind;

/* the modifiers held for a key sent */
enum { WMVKModShift = 1, WMVKModControl = 2, WMVKModAlt = 4 };

/* what a tap on a key sends */
typedef struct {
	unsigned keysym;	/* an X keysym (0: nothing to type) */
	unsigned mods;	/* WMVKMod... held while it is typed */
	Bool hide;	/* the hide key */
} WMVKOutput;

/* "us", "br" or NULL (us); the layout of the keys, unplaced */
WMVirtualKeyboard *WMCreateVirtualKeyboard(const char *layout);
void WMDestroyVirtualKeyboard(WMVirtualKeyboard *kb);

/* a good size for a screen: the whole width of a small one, at most 1000 pixels; about a third of its height */
void WMVirtualKeyboardPreferredSize(int screenWidth, int screenHeight, int *width, int *height);

/* the keys laid out on width x height pixels (the bar to drag it by at the top) */
void WMVirtualKeyboardSetSize(WMVirtualKeyboard *kb, int width, int height);
void WMVirtualKeyboardGetSize(WMVirtualKeyboard *kb, int *width, int *height);

/* the key at x, y of the keyboard, -1 for none (the bar, the gaps) */
int WMVirtualKeyboardKeyAt(WMVirtualKeyboard *kb, int x, int y);
/* the bar at the top to drag it by */
Bool WMVirtualKeyboardInHandle(WMVirtualKeyboard *kb, int x, int y);

int WMVirtualKeyboardKeyCount(WMVirtualKeyboard *kb);
WMVKKind WMVirtualKeyboardKeyKind(WMVirtualKeyboard *kb, int key);
WMRect WMVirtualKeyboardKeyBox(WMVirtualKeyboard *kb, int key);
/* what the key shows now (the page, Shift) */
const char *WMVirtualKeyboardKeyLabel(WMVirtualKeyboard *kb, int key);

/* a finger down on a key: it shows pressed (-1: none pressed) */
void WMVirtualKeyboardPress(WMVirtualKeyboard *kb, int key);
/*
 * The finger up on the key pressed: what it sends (False: nothing, a
 * modifier or the page changed instead). Shift, Ctrl and Alt held for one
 * key are let go after it.
 */
Bool WMVirtualKeyboardRelease(WMVirtualKeyboard *kb, WMVKOutput *out);
/* the finger went elsewhere: nothing pressed, nothing sent */
void WMVirtualKeyboardCancel(WMVirtualKeyboard *kb);
/* the key typed again while held down (Backspace, the arrows, space) */
Bool WMVirtualKeyboardKeyRepeats(WMVirtualKeyboard *kb, int key);
/* what the key held down sends once more (repeating), its modifiers not let go */
Bool WMVirtualKeyboardRepeat(WMVirtualKeyboard *kb, WMVKOutput *out);

Bool WMVirtualKeyboardShifted(WMVirtualKeyboard *kb);
Bool WMVirtualKeyboardCapsLock(WMVirtualKeyboard *kb);
Bool WMVirtualKeyboardAccents(WMVirtualKeyboard *kb);
Bool WMVirtualKeyboardSymbols(WMVirtualKeyboard *kb);
/* Shift, Ctrl, Alt and the page (the letters) back as they were at first */
void WMVirtualKeyboardReset(WMVirtualKeyboard *kb);

/*
 * Every keysym the keyboard can send (every page, shifted or not), each
 * once, for a keymap that has them all; returns how many, at most max.
 */
int WMVirtualKeyboardKeysyms(WMVirtualKeyboard *kb, unsigned *keysyms, int max);

/* the keyboard drawn: its back, the bar, the keys raised (the pressed one sunken, the held modifiers lit) */
void WMPaintVirtualKeyboard(WMScreen *scr, WMVirtualKeyboard *kb, uint32_t *pixels, size_t stride);

/*
 * The keyboard as a widget of a window, for a program that shows it itself
 * (a login screen, a kiosk), whatever the compositor: a tap on a key types
 * into the view that has the focus in the window it is in (or in the
 * window set as its target), as the real keyboard would, key press and
 * release with the modifiers held; Backspace, the arrows and space repeat
 * while held. Fingers and the pointer alike (touch.c makes a click of a tap).
 * Its preferred size is WMVirtualKeyboardPreferredSize for the screen.
 */
typedef struct W_KeyboardView WMKeyboardView;

WMKeyboardView *WMCreateKeyboardView(WMWidget *parent, const char *layout);
/* "us", "br" (NULL: us): the keys laid out again */
void WMSetKeyboardViewLayout(WMKeyboardView *kv, const char *layout);
/* the window whose focused view gets the keys (NULL: the keyboard's own window) */
void WMSetKeyboardViewTarget(WMKeyboardView *kv, WMWidget *window);
/* the hide key pressed (the program unmaps it, or not) */
void WMSetKeyboardViewHideAction(WMKeyboardView *kv, WMAction *action, void *clientData);
/* every key let go: Shift, Ctrl, Alt and the page back to the letters */
void WMResetKeyboardView(WMKeyboardView *kv);
WMVirtualKeyboard *WMGetKeyboardViewKeyboard(WMKeyboardView *kv);
/* what a tap sends, sent: the key pressed and released in the target (tests, a program's own keys) */
void WMKeyboardViewSend(WMKeyboardView *kv, const WMVKOutput *out);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
