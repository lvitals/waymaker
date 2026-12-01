/*
 * xkbmap.h -- reading the XKB keymaps Wayland compositors send
 *
 * The compositor sends a complete keymap in the XKB text format
 * (xkb_keycodes, xkb_types, xkb_compat, xkb_symbols). This module reads
 * the parts a client needs to turn key codes and modifier state into
 * keysyms and text: key names, key types (modifier combinations -> shift
 * levels) and the symbols of each key per group. Dead keys are composed
 * with the following key.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_XKBMAP_H
#define W_XKBMAP_H

#include <stddef.h>

typedef struct {
	const char *name;
	unsigned long sym;
} W_KeysymName;

typedef struct {
	unsigned long sym;
	unsigned long ucs;
} W_KeysymUcs;

extern const W_KeysymName W_KeysymNames[];
extern const int W_KeysymNameCount;
extern const W_KeysymUcs W_KeysymUcsTable[];
extern const int W_KeysymUcsCount;

/* real modifier bits, in the order of the core protocol and xkbcommon */
enum {
	XKBM_SHIFT = 1 << 0,
	XKBM_LOCK = 1 << 1,
	XKBM_CONTROL = 1 << 2,
	XKBM_MOD1 = 1 << 3,
	XKBM_MOD2 = 1 << 4,
	XKBM_MOD3 = 1 << 5,
	XKBM_MOD4 = 1 << 6,
	XKBM_MOD5 = 1 << 7
};

typedef struct W_XkbKeymap W_XkbKeymap;

W_XkbKeymap *W_XkbParseKeymap(const char *text, size_t length);
void W_XkbFreeKeymap(W_XkbKeymap *km);

/* keysym of an evdev key code (Wayland key + 8) */
unsigned long W_XkbKeysym(W_XkbKeymap *km, unsigned keycode, unsigned mods, unsigned group);
int W_XkbIsModifierKey(unsigned long keysym);

/* keysym -> Unicode code point (0 if the keysym has no text) */
unsigned long W_KeysymToUcs(unsigned long keysym);
unsigned long W_KeysymFromName(const char *name);

/*
 * Dead key composition. Feed every pressed keysym; returns the code point
 * to emit (0 for nothing, e.g. a dead key waiting for the next one). A key
 * the dead key does not compose with comes after the dead key's sign, as
 * in GNOME ("T gives "T): that sign is left in prefix, to emit first.
 */
typedef struct {
	unsigned long pendingDead;
	unsigned long prefix;	/* emitted before the code point returned; 0 none */
} W_XkbComposeState;

unsigned long W_XkbCompose(W_XkbComposeState *st, unsigned long keysym);

#endif
