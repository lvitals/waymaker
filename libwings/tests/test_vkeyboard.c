/*
 * test_vkeyboard.c -- the keyboard on the screen (WVirtualKeyboard.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WVirtualKeyboard.h>
#include <WINGs/WBackend.h>

#include <stdlib.h>
#include <string.h>

#include "test.h"
#include "testui.h"

/* the key whose label is text, -1 when none */
static int key_labelled(WMVirtualKeyboard *kb, const char *text)
{
	int i;

	for (i = 0; i < WMVirtualKeyboardKeyCount(kb); i++)
		if (strcmp(WMVirtualKeyboardKeyLabel(kb, i), text) == 0)
			return i;
	return -1;
}

static int key_of(WMVirtualKeyboard *kb, WMVKKind kind)
{
	int i;

	for (i = 0; i < WMVirtualKeyboardKeyCount(kb); i++)
		if (WMVirtualKeyboardKeyKind(kb, i) == kind)
			return i;
	return -1;
}

/* a tap in the middle of a key: what it sent (0: nothing) */
static unsigned tap(WMVirtualKeyboard *kb, int key, unsigned *mods)
{
	WMRect b = WMVirtualKeyboardKeyBox(kb, key);
	WMVKOutput out;

	WMVirtualKeyboardPress(kb, WMVirtualKeyboardKeyAt(kb, b.pos.x + (int)b.size.width / 2,
							   b.pos.y + (int)b.size.height / 2));
	if (!WMVirtualKeyboardRelease(kb, &out))
		return 0;
	if (mods)
		*mods = out.mods;
	return out.hide ? 1 : out.keysym;
}

/* the keys inside it, apart, in five rows filling the width */
static void testLayout(void)
{
	WMVirtualKeyboard *kb = WMCreateVirtualKeyboard(NULL);
	int w, h, i, j, n;

	WMVirtualKeyboardPreferredSize(1024, 600, &w, &h);
	CHECK(w == 1000 && h <= 600 * 2 / 5 && h >= 160);
	WMVirtualKeyboardPreferredSize(800, 1280, &w, &h);
	CHECK_INT(w, 800);
	WMVirtualKeyboardSetSize(kb, 1000, 320);
	n = WMVirtualKeyboardKeyCount(kb);
	CHECK(n > 55);
	for (i = 0; i < n; i++) {
		WMRect a = WMVirtualKeyboardKeyBox(kb, i);

		CHECK(a.pos.x >= 0 && a.pos.y >= 0 && a.pos.x + (int)a.size.width <= 1000 &&
		      a.pos.y + (int)a.size.height <= 320 && a.size.width > 20 && a.size.height > 20);
		for (j = i + 1; j < n; j++) {
			WMRect b = WMVirtualKeyboardKeyBox(kb, j);

			CHECK(a.pos.x + (int)a.size.width <= b.pos.x || b.pos.x + (int)b.size.width <= a.pos.x ||
			      a.pos.y + (int)a.size.height <= b.pos.y || b.pos.y + (int)b.size.height <= a.pos.y);
		}
		/* the middle of a key is that key */
		CHECK_INT(WMVirtualKeyboardKeyAt(kb, a.pos.x + (int)a.size.width / 2, a.pos.y + (int)a.size.height / 2), i);
	}
	/* the bar at the top is no key, it drags */
	CHECK_INT(WMVirtualKeyboardKeyAt(kb, 500, 2), -1);
	CHECK(WMVirtualKeyboardInHandle(kb, 500, 2));
	CHECK(!WMVirtualKeyboardInHandle(kb, 500, 200));
	WMDestroyVirtualKeyboard(kb);
}

/* letters, Shift once, Shift twice (Caps Lock), Ctrl held for one key, the hide key */
static void testTyping(void)
{
	WMVirtualKeyboard *kb = WMCreateVirtualKeyboard("us");
	int shift, ctrl;
	unsigned mods = 0;

	WMVirtualKeyboardSetSize(kb, 1000, 320);
	shift = key_of(kb, WMVKShift);
	ctrl = key_of(kb, WMVKControl);
	CHECK_INT(tap(kb, key_labelled(kb, "a"), NULL), 'a');
	CHECK_INT(tap(kb, key_labelled(kb, "1"), NULL), '1');
	/* Shift: one capital, then small again */
	CHECK_INT(tap(kb, shift, NULL), 0);
	CHECK(WMVirtualKeyboardShifted(kb));
	CHECK_INT(tap(kb, key_labelled(kb, "A"), NULL), 'A');
	CHECK(!WMVirtualKeyboardShifted(kb));
	CHECK_INT(tap(kb, key_labelled(kb, "a"), NULL), 'a');
	/* twice: Caps Lock, the letters stay capitals, the digits do not shift */
	tap(kb, shift, NULL);
	tap(kb, shift, NULL);
	CHECK(WMVirtualKeyboardCapsLock(kb));
	CHECK_INT(tap(kb, key_labelled(kb, "B"), NULL), 'B');
	CHECK_INT(tap(kb, key_labelled(kb, "C"), NULL), 'C');
	CHECK_INT(tap(kb, key_labelled(kb, "2"), NULL), '2');
	tap(kb, shift, NULL);
	CHECK(!WMVirtualKeyboardCapsLock(kb));
	/* Ctrl+c, then nothing held */
	tap(kb, ctrl, NULL);
	CHECK_INT(tap(kb, key_labelled(kb, "c"), &mods), 'c');
	CHECK_INT((int)mods, WMVKModControl);
	CHECK_INT(tap(kb, key_labelled(kb, "c"), &mods), 'c');
	CHECK_INT((int)mods, 0);
	/* the others */
	CHECK_INT(tap(kb, key_of(kb, WMVKBackspace), NULL), 0xff08);
	CHECK_INT(tap(kb, key_of(kb, WMVKEnter), NULL), 0xff0d);
	CHECK_INT(tap(kb, key_of(kb, WMVKSpace), NULL), ' ');
	CHECK_INT(tap(kb, key_of(kb, WMVKHide), NULL), 1);
	CHECK(WMVirtualKeyboardKeyRepeats(kb, key_of(kb, WMVKBackspace)));
	CHECK(!WMVirtualKeyboardKeyRepeats(kb, key_labelled(kb, "a")));
	/* pressed, then the finger elsewhere: nothing */
	WMVirtualKeyboardPress(kb, key_labelled(kb, "a"));
	WMVirtualKeyboardCancel(kb);
	{
		WMVKOutput out;

		CHECK(!WMVirtualKeyboardRelease(kb, &out));
	}
	WMDestroyVirtualKeyboard(kb);
}

/* the accents in the place of the letters and back; br has ç beside l */
static void testAccentsAndBR(void)
{
	WMVirtualKeyboard *kb = WMCreateVirtualKeyboard("br");
	unsigned syms[256];
	int n, i, hasC = 0, hasA = 0;

	WMVirtualKeyboardSetSize(kb, 800, 300);
	CHECK(key_labelled(kb, "\u00e7") >= 0);
	CHECK(key_labelled(kb, "\u00e1") < 0);
	tap(kb, key_of(kb, WMVKAccents), NULL);
	CHECK(WMVirtualKeyboardAccents(kb));
	CHECK_INT(tap(kb, key_labelled(kb, "\u00e3"), NULL), 0xe3);
	tap(kb, key_of(kb, WMVKShift), NULL);
	CHECK_INT(tap(kb, key_labelled(kb, "\u00c9"), NULL), 0xc9);
	tap(kb, key_of(kb, WMVKAccents), NULL);
	CHECK(!WMVirtualKeyboardAccents(kb));
	CHECK(key_labelled(kb, "q") >= 0);
	/* every symbol it sends, once each */
	n = WMVirtualKeyboardKeysyms(kb, syms, 256);
	CHECK(n > 80);
	for (i = 0; i < n; i++) {
		hasC |= syms[i] == 0xe7;
		hasA |= syms[i] == 0xe3;
	}
	CHECK(hasC && hasA);
	WMVirtualKeyboardReset(kb);
	CHECK(!WMVirtualKeyboardAccents(kb) && !WMVirtualKeyboardShifted(kb));
	WMDestroyVirtualKeyboard(kb);
}

/* the symbols page: each with one tap, no Shift; Shift on the number row types the others too */
static void testSymbols(void)
{
	static const char *wanted = "!@#$%^&*()_+=[]{}<>\\|/?-`~;:'\",.";
	WMVirtualKeyboard *kb = WMCreateVirtualKeyboard("br");
	unsigned syms[256];
	char label[2] = { 0, 0 };
	int i, n, j;

	WMVirtualKeyboardSetSize(kb, 1000, 320);
	/* with Shift on the number row and punctuation */
	tap(kb, key_of(kb, WMVKShift), NULL);
	CHECK_INT(tap(kb, key_labelled(kb, "!"), NULL), '!');
	tap(kb, key_of(kb, WMVKShift), NULL);
	CHECK_INT(tap(kb, key_labelled(kb, "?"), NULL), '?');
	/* the page */
	tap(kb, key_of(kb, WMVKSymbols), NULL);
	CHECK(WMVirtualKeyboardSymbols(kb) && !WMVirtualKeyboardAccents(kb));
	for (i = 0; wanted[i]; i++) {
		unsigned mods = 1;

		label[0] = wanted[i];
		CHECK(key_labelled(kb, label) >= 0);
		CHECK_INT(tap(kb, key_labelled(kb, label), &mods), wanted[i]);
		CHECK_INT((int)mods, 0);
		CHECK(WMVirtualKeyboardSymbols(kb));	/* the page stays */
	}
	CHECK_INT(tap(kb, key_labelled(kb, "\u20ac"), NULL), 0x20ac);
	/* from the symbols to the accents, and back to the letters */
	tap(kb, key_of(kb, WMVKAccents), NULL);
	CHECK(WMVirtualKeyboardAccents(kb) && !WMVirtualKeyboardSymbols(kb));
	tap(kb, key_of(kb, WMVKAccents), NULL);
	CHECK(key_labelled(kb, "q") >= 0);
	tap(kb, key_of(kb, WMVKSymbols), NULL);
	WMVirtualKeyboardReset(kb);
	CHECK(!WMVirtualKeyboardSymbols(kb) && key_labelled(kb, "q") >= 0);
	/* every one in the keymap */
	n = WMVirtualKeyboardKeysyms(kb, syms, 256);
	for (i = 0; wanted[i]; i++) {
		for (j = 0; j < n && syms[j] != (unsigned char)wanted[i]; j++)
			;
		CHECK(j < n);
	}
	WMDestroyVirtualKeyboard(kb);
}

/* drawn: the keys stand out from the back, the pressed one changes */
static void testPaint(void)
{
	WMVirtualKeyboard *kb = WMCreateVirtualKeyboard(NULL);
	uint32_t *a = calloc(600 * 240, 4), *b = calloc(600 * 240, 4);
	WMRect k;
	int key, x, y, differ = 0;

	WMVirtualKeyboardSetSize(kb, 600, 240);
	WMPaintVirtualKeyboard(tScreen, kb, a, 600 * 4);
	CHECK((a[120 * 600 + 300] >> 24) == 0xff);	/* opaque */
	key = key_labelled(kb, "g");
	k = WMVirtualKeyboardKeyBox(kb, key);
	WMVirtualKeyboardPress(kb, key);
	WMPaintVirtualKeyboard(tScreen, kb, b, 600 * 4);
	for (y = k.pos.y; y < k.pos.y + (int)k.size.height; y++)
		for (x = k.pos.x; x < k.pos.x + (int)k.size.width; x++)
			differ += a[y * 600 + x] != b[y * 600 + x];
	CHECK(differ > 10);
	free(a);
	free(b);
	WMDestroyVirtualKeyboard(kb);
}

int main(void)
{
	tOpenScreen();
	RUN(testLayout);
	RUN(testTyping);
	RUN(testAccentsAndBR);
	RUN(testSymbols);
	RUN(testPaint);
	tCloseScreen();
	return testsDone();
}
