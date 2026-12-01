/*
 * vkeyboard.c -- a keyboard on the screen (WVirtualKeyboard.h)
 *
 * The rows are lists of keys in units of a letter's width, each row 14.5
 * units wide; the keys take their share of the width and of the height
 * under the bar. Pages: the letters, the accented letters or the symbols
 * in their place (rows 2 to 4); the first and the last rows are the same
 * on all of them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <WINGs/WVirtualKeyboard.h>
#include <WINGs/WBackend.h>

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* X keysyms of the keys that type no letter */
#define SYM_BACKSPACE 0xff08
#define SYM_TAB 0xff09
#define SYM_RETURN 0xff0d
#define SYM_ESCAPE 0xff1b
#define SYM_LEFT 0xff51
#define SYM_UP 0xff52
#define SYM_RIGHT 0xff53
#define SYM_DOWN 0xff54

#define ROW_UNITS 14.5f
#define ROWS 5
#define MAX_KEYS 80

enum { PAGE_LETTERS, PAGE_ACCENTS, PAGE_SYMBOLS, PAGES };

typedef struct {
	WMVKKind kind;
	const char *label, *shiftLabel;
	unsigned sym, shiftSym;
	float units;
} KeyDef;

#define CH(l, sl, s, ss) { WMVKChar, l, sl, s, ss, 1.0f }
#define SP(k, l, w) { k, l, l, 0, 0, w }

/* the first row: numbers and their symbols */
static const KeyDef numbersUS[] = {
	CH("`", "~", '`', '~'), CH("1", "!", '1', '!'), CH("2", "@", '2', '@'), CH("3", "#", '3', '#'),
	CH("4", "$", '4', '$'), CH("5", "%", '5', '%'), CH("6", "^", '6', '^'), CH("7", "&", '7', '&'),
	CH("8", "*", '8', '*'), CH("9", "(", '9', '('), CH("0", ")", '0', ')'), CH("-", "_", '-', '_'),
	CH("=", "+", '=', '+'), SP(WMVKBackspace, "⌫", 1.5f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef lettersTop[] = {
	SP(WMVKTab, "Tab", 1.5f), CH("q", "Q", 'q', 'Q'), CH("w", "W", 'w', 'W'), CH("e", "E", 'e', 'E'),
	CH("r", "R", 'r', 'R'), CH("t", "T", 't', 'T'), CH("y", "Y", 'y', 'Y'), CH("u", "U", 'u', 'U'),
	CH("i", "I", 'i', 'I'), CH("o", "O", 'o', 'O'), CH("p", "P", 'p', 'P'), CH("[", "{", '[', '{'),
	CH("]", "}", ']', '}'), CH("\\", "|", '\\', '|'), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef lettersMiddleUS[] = {
	SP(WMVKEscape, "Esc", 1.75f), CH("a", "A", 'a', 'A'), CH("s", "S", 's', 'S'), CH("d", "D", 'd', 'D'),
	CH("f", "F", 'f', 'F'), CH("g", "G", 'g', 'G'), CH("h", "H", 'h', 'H'), CH("j", "J", 'j', 'J'),
	CH("k", "K", 'k', 'K'), CH("l", "L", 'l', 'L'), CH(";", ":", ';', ':'), CH("'", "\"", '\'', '"'),
	SP(WMVKEnter, "Enter", 1.75f), { 0, NULL, NULL, 0, 0, 0 }
};

/* br: ç beside l, as ABNT2 (; and : go to the row under it, with / and ?) */
static const KeyDef lettersMiddleBR[] = {
	SP(WMVKEscape, "Esc", 1.75f), CH("a", "A", 'a', 'A'), CH("s", "S", 's', 'S'), CH("d", "D", 'd', 'D'),
	CH("f", "F", 'f', 'F'), CH("g", "G", 'g', 'G'), CH("h", "H", 'h', 'H'), CH("j", "J", 'j', 'J'),
	CH("k", "K", 'k', 'K'), CH("l", "L", 'l', 'L'), CH("ç", "Ç", 0xe7, 0xc7), CH("'", "\"", '\'', '"'),
	SP(WMVKEnter, "Enter", 1.75f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef lettersBottomUS[] = {
	SP(WMVKShift, "⇧", 2.25f), CH("z", "Z", 'z', 'Z'), CH("x", "X", 'x', 'X'), CH("c", "C", 'c', 'C'),
	CH("v", "V", 'v', 'V'), CH("b", "B", 'b', 'B'), CH("n", "N", 'n', 'N'), CH("m", "M", 'm', 'M'),
	CH(",", "<", ',', '<'), CH(".", ">", '.', '>'), CH("/", "?", '/', '?'), SP(WMVKUp, "↑", 1.0f),
	SP(WMVKShift, "⇧", 1.25f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef lettersBottomBR[] = {
	SP(WMVKShift, "⇧", 2.25f), CH("z", "Z", 'z', 'Z'), CH("x", "X", 'x', 'X'), CH("c", "C", 'c', 'C'),
	CH("v", "V", 'v', 'V'), CH("b", "B", 'b', 'B'), CH("n", "N", 'n', 'N'), CH("m", "M", 'm', 'M'),
	CH(",", "<", ',', '<'), CH(".", ">", '.', '>'), CH(";", ":", ';', ':'), SP(WMVKUp, "↑", 1.0f),
	CH("/", "?", '/', '?'), { 0, NULL, NULL, 0, 0, 0 }
};

/* the accented letters, in the place of the letters */
static const KeyDef accentsTop[] = {
	SP(WMVKTab, "Tab", 1.5f), CH("á", "Á", 0xe1, 0xc1), CH("é", "É", 0xe9, 0xc9),
	CH("í", "Í", 0xed, 0xcd), CH("ó", "Ó", 0xf3, 0xd3), CH("ú", "Ú", 0xfa, 0xda),
	CH("à", "À", 0xe0, 0xc0), CH("è", "È", 0xe8, 0xc8), CH("ì", "Ì", 0xec, 0xcc),
	CH("ò", "Ò", 0xf2, 0xd2), CH("ù", "Ù", 0xf9, 0xd9), CH("ç", "Ç", 0xe7, 0xc7),
	CH("ñ", "Ñ", 0xf1, 0xd1), CH("\\", "|", '\\', '|'), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef accentsMiddle[] = {
	SP(WMVKEscape, "Esc", 1.75f), CH("â", "Â", 0xe2, 0xc2), CH("ê", "Ê", 0xea, 0xca),
	CH("î", "Î", 0xee, 0xce), CH("ô", "Ô", 0xf4, 0xd4), CH("û", "Û", 0xfb, 0xdb),
	CH("ã", "Ã", 0xe3, 0xc3), CH("õ", "Õ", 0xf5, 0xd5), CH("ä", "Ä", 0xe4, 0xc4),
	CH("ë", "Ë", 0xeb, 0xcb), CH("ï", "Ï", 0xef, 0xcf), CH("ö", "Ö", 0xf6, 0xd6),
	SP(WMVKEnter, "Enter", 1.75f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef accentsBottom[] = {
	SP(WMVKShift, "⇧", 2.25f), CH("ü", "Ü", 0xfc, 0xdc), CH("ß", "ß", 0xdf, 0xdf),
	CH("«", "«", 0xab, 0xab), CH("»", "»", 0xbb, 0xbb), CH("¿", "¿", 0xbf, 0xbf),
	CH("¡", "¡", 0xa1, 0xa1), CH("°", "°", 0xb0, 0xb0), CH(",", "<", ',', '<'),
	CH(".", ">", '.', '>'), CH("/", "?", '/', '?'), SP(WMVKUp, "↑", 1.0f), SP(WMVKShift, "⇧", 1.25f),
	{ 0, NULL, NULL, 0, 0, 0 }
};

/* the symbols, one tap each, in the place of the letters */
#define SY(l, s) CH(l, l, s, s)
static const KeyDef symbolsTop[] = {
	SP(WMVKTab, "Tab", 1.5f), SY("!", '!'), SY("@", '@'), SY("#", '#'), SY("$", '$'), SY("%", '%'),
	SY("^", '^'), SY("&", '&'), SY("*", '*'), SY("(", '('), SY(")", ')'), SY("_", '_'), SY("+", '+'),
	SY("=", '='), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef symbolsMiddle[] = {
	SP(WMVKEscape, "Esc", 1.75f), SY("[", '['), SY("]", ']'), SY("{", '{'), SY("}", '}'), SY("<", '<'),
	SY(">", '>'), SY("\\", '\\'), SY("|", '|'), SY("/", '/'), SY("?", '?'), SY("-", '-'),
	SP(WMVKEnter, "Enter", 1.75f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef symbolsBottom[] = {
	SP(WMVKShift, "⇧", 2.25f), SY("`", '`'), SY("~", '~'), SY(";", ';'), SY(":", ':'), SY("'", '\''),
	SY("\"", '"'), SY(",", ','), SY(".", '.'), SY("€", 0x20ac), SY("£", 0xa3), SP(WMVKUp, "↑", 1.0f),
	SP(WMVKShift, "⇧", 1.25f), { 0, NULL, NULL, 0, 0, 0 }
};

static const KeyDef controls[] = {
	SP(WMVKControl, "Ctrl", 1.25f), SP(WMVKAlt, "Alt", 1.25f), SP(WMVKSymbols, "?#", 1.25f),
	SP(WMVKAccents, "áé", 1.25f), SP(WMVKSpace, "", 5.0f), SP(WMVKLeft, "←", 1.0f), SP(WMVKDown, "↓", 1.0f),
	SP(WMVKRight, "→", 1.0f), SP(WMVKHide, "⌨↓", 1.5f), { 0, NULL, NULL, 0, 0, 0 }
};

typedef struct {
	const KeyDef *def;
	int row;
	WMRect box;
} Key;

struct WMVirtualKeyboard {
	Bool br;
	const KeyDef *rows[PAGES][ROWS];	/* [page][row] */
	Key keys[MAX_KEYS];
	int count;
	int width, height, handle;
	int pressed;
	Bool shift, caps, control, alt;
	int page;
};

static void place(WMVirtualKeyboard *kb)
{
	int page = kb->page, r, i;
	int gap = kb->width >= 600 ? 4 : 3, top = kb->handle, rowH;

	kb->count = 0;
	if (kb->width <= 0 || kb->height <= top)
		return;
	rowH = (kb->height - top - gap) / ROWS;
	for (r = 0; r < ROWS; r++) {
		const KeyDef *d = kb->rows[page][r];
		float unit = (float)(kb->width - gap) / ROW_UNITS, x = (float)gap;

		for (i = 0; d[i].label && kb->count < MAX_KEYS; i++) {
			Key *k = &kb->keys[kb->count++];
			float w = d[i].units * unit;

			k->def = &d[i];
			k->row = r;
			k->box.pos.x = (int)(x + 0.5f);
			k->box.pos.y = top + r * rowH + gap;
			k->box.size.width = (unsigned)((int)(x + w + 0.5f) - k->box.pos.x - gap);
			k->box.size.height = (unsigned)(rowH - gap);
			x += w;
		}
	}
}

WMVirtualKeyboard *WMCreateVirtualKeyboard(const char *layout)
{
	WMVirtualKeyboard *kb = calloc(1, sizeof(*kb));
	int i;

	if (kb == NULL)
		return NULL;
	kb->br = layout && strncasecmp(layout, "br", 2) == 0;
	kb->rows[PAGE_LETTERS][1] = lettersTop;
	kb->rows[PAGE_LETTERS][2] = kb->br ? lettersMiddleBR : lettersMiddleUS;
	kb->rows[PAGE_LETTERS][3] = kb->br ? lettersBottomBR : lettersBottomUS;
	kb->rows[PAGE_ACCENTS][1] = accentsTop;
	kb->rows[PAGE_ACCENTS][2] = accentsMiddle;
	kb->rows[PAGE_ACCENTS][3] = accentsBottom;
	kb->rows[PAGE_SYMBOLS][1] = symbolsTop;
	kb->rows[PAGE_SYMBOLS][2] = symbolsMiddle;
	kb->rows[PAGE_SYMBOLS][3] = symbolsBottom;
	for (i = 0; i < PAGES; i++) {
		kb->rows[i][0] = numbersUS;
		kb->rows[i][4] = controls;
	}
	kb->pressed = -1;
	return kb;
}

void WMDestroyVirtualKeyboard(WMVirtualKeyboard *kb)
{
	free(kb);
}

void WMVirtualKeyboardPreferredSize(int screenWidth, int screenHeight, int *width, int *height)
{
	int w = screenWidth < 1000 ? screenWidth : 1000, h = w * 2 / 5;

	if (h > screenHeight * 2 / 5)
		h = screenHeight * 2 / 5;	/* a wide, low screen: room left above it */
	if (h < 160)
		h = 160;
	*width = w;
	*height = h;
}

void WMVirtualKeyboardSetSize(WMVirtualKeyboard *kb, int width, int height)
{
	kb->width = width;
	kb->height = height;
	kb->handle = height / 14 < 14 ? 14 : height / 14;
	place(kb);
}

void WMVirtualKeyboardGetSize(WMVirtualKeyboard *kb, int *width, int *height)
{
	*width = kb->width;
	*height = kb->height;
}

int WMVirtualKeyboardKeyAt(WMVirtualKeyboard *kb, int x, int y)
{
	int i, best = -1, bestD = 0;

	if (y < kb->handle || x < 0 || y < 0 || x >= kb->width || y >= kb->height)
		return -1;
	/* the key under it, else the nearest of its row (a finger between two keys) */
	for (i = 0; i < kb->count; i++) {
		WMRect b = kb->keys[i].box;
		int dx = x < b.pos.x ? b.pos.x - x : x >= b.pos.x + (int)b.size.width ? x - (b.pos.x + (int)b.size.width - 1) : 0;
		int dy = y < b.pos.y ? b.pos.y - y : y >= b.pos.y + (int)b.size.height ? y - (b.pos.y + (int)b.size.height - 1) : 0;
		int d = dx * dx + dy * dy;

		if (d == 0)
			return i;
		if (best < 0 || d < bestD) {
			best = i;
			bestD = d;
		}
	}
	return bestD <= 8 * 8 ? best : -1;
}

Bool WMVirtualKeyboardInHandle(WMVirtualKeyboard *kb, int x, int y)
{
	return x >= 0 && x < kb->width && y >= 0 && y < kb->handle;
}

int WMVirtualKeyboardKeyCount(WMVirtualKeyboard *kb)
{
	return kb->count;
}

static const KeyDef *def_of(WMVirtualKeyboard *kb, int key)
{
	return key >= 0 && key < kb->count ? kb->keys[key].def : NULL;
}

WMVKKind WMVirtualKeyboardKeyKind(WMVirtualKeyboard *kb, int key)
{
	const KeyDef *d = def_of(kb, key);

	return d ? d->kind : WMVKChar;
}

WMRect WMVirtualKeyboardKeyBox(WMVirtualKeyboard *kb, int key)
{
	WMRect none = { { 0, 0 }, { 0, 0 } };

	return key >= 0 && key < kb->count ? kb->keys[key].box : none;
}

/* a letter: small and capital */
static Bool is_letter(const KeyDef *d)
{
	return d->sym != d->shiftSym && ((d->sym >= 'a' && d->sym <= 'z') || d->sym >= 0xc0);
}

/* Shift or Caps Lock: the shifted symbol of letters; Caps Lock leaves the others as they are */
static Bool upper(WMVirtualKeyboard *kb, const KeyDef *d)
{
	return kb->shift || (kb->caps && is_letter(d));
}

const char *WMVirtualKeyboardKeyLabel(WMVirtualKeyboard *kb, int key)
{
	const KeyDef *d = def_of(kb, key);

	if (d == NULL)
		return "";
	if (d->kind == WMVKAccents)
		return kb->page == PAGE_ACCENTS ? "abc" : d->label;
	if (d->kind == WMVKSymbols)
		return kb->page == PAGE_SYMBOLS ? "abc" : d->label;
	return d->kind == WMVKChar && upper(kb, d) ? d->shiftLabel : d->label;
}

void WMVirtualKeyboardPress(WMVirtualKeyboard *kb, int key)
{
	kb->pressed = key >= 0 && key < kb->count ? key : -1;
}

void WMVirtualKeyboardCancel(WMVirtualKeyboard *kb)
{
	kb->pressed = -1;
}

static unsigned mods_of(WMVirtualKeyboard *kb)
{
	return (kb->control ? WMVKModControl : 0) | (kb->alt ? WMVKModAlt : 0);
}

/* what a key sends, the modifiers held as they are */
static Bool output_of(WMVirtualKeyboard *kb, const KeyDef *d, WMVKOutput *out)
{
	memset(out, 0, sizeof(*out));
	out->mods = mods_of(kb);
	switch (d->kind) {
	case WMVKChar:
		out->keysym = upper(kb, d) ? d->shiftSym : d->sym;
		return True;
	case WMVKSpace:
		out->keysym = ' ';
		return True;
	case WMVKBackspace:
		out->keysym = SYM_BACKSPACE;
		return True;
	case WMVKEnter:
		out->keysym = SYM_RETURN;
		return True;
	case WMVKTab:
		out->keysym = SYM_TAB;
		out->mods |= kb->shift ? WMVKModShift : 0;	/* Shift+Tab: back */
		return True;
	case WMVKEscape:
		out->keysym = SYM_ESCAPE;
		return True;
	case WMVKLeft:
		out->keysym = SYM_LEFT;
		break;
	case WMVKRight:
		out->keysym = SYM_RIGHT;
		break;
	case WMVKUp:
		out->keysym = SYM_UP;
		break;
	case WMVKDown:
		out->keysym = SYM_DOWN;
		break;
	case WMVKHide:
		out->hide = True;
		return True;
	default:
		return False;
	}
	out->mods |= kb->shift ? WMVKModShift : 0;	/* Shift+arrows: a selection */
	return True;
}

Bool WMVirtualKeyboardRelease(WMVirtualKeyboard *kb, WMVKOutput *out)
{
	const KeyDef *d = def_of(kb, kb->pressed);
	Bool sent;

	kb->pressed = -1;
	if (d == NULL)
		return False;
	switch (d->kind) {
	case WMVKShift:
		/* off, on for a letter, Caps Lock, off */
		if (kb->caps)
			kb->caps = kb->shift = False;
		else if (kb->shift) {
			kb->shift = False;
			kb->caps = True;
		} else
			kb->shift = True;
		return False;
	case WMVKControl:
		kb->control = !kb->control;
		return False;
	case WMVKAlt:
		kb->alt = !kb->alt;
		return False;
	case WMVKAccents:
	case WMVKSymbols: {
		int page = d->kind == WMVKAccents ? PAGE_ACCENTS : PAGE_SYMBOLS;

		kb->page = kb->page == page ? PAGE_LETTERS : page;
		place(kb);
		return False;
	}
	default:
		break;
	}
	sent = output_of(kb, d, out);
	/* held for one key */
	kb->shift = False;
	kb->control = kb->alt = False;
	return sent;
}

Bool WMVirtualKeyboardKeyRepeats(WMVirtualKeyboard *kb, int key)
{
	const KeyDef *d = def_of(kb, key);

	return d && (d->kind == WMVKBackspace || d->kind == WMVKSpace || d->kind == WMVKLeft ||
		     d->kind == WMVKRight || d->kind == WMVKUp || d->kind == WMVKDown);
}

Bool WMVirtualKeyboardRepeat(WMVirtualKeyboard *kb, WMVKOutput *out)
{
	const KeyDef *d = def_of(kb, kb->pressed);

	if (d == NULL || !WMVirtualKeyboardKeyRepeats(kb, kb->pressed))
		return False;
	return output_of(kb, d, out);
}

Bool WMVirtualKeyboardShifted(WMVirtualKeyboard *kb)
{
	return kb->shift;
}

Bool WMVirtualKeyboardCapsLock(WMVirtualKeyboard *kb)
{
	return kb->caps;
}

Bool WMVirtualKeyboardAccents(WMVirtualKeyboard *kb)
{
	return kb->page == PAGE_ACCENTS;
}

Bool WMVirtualKeyboardSymbols(WMVirtualKeyboard *kb)
{
	return kb->page == PAGE_SYMBOLS;
}

void WMVirtualKeyboardReset(WMVirtualKeyboard *kb)
{
	int page = kb->page;

	kb->shift = kb->caps = kb->control = kb->alt = False;
	kb->page = PAGE_LETTERS;
	kb->pressed = -1;
	if (page != PAGE_LETTERS)
		place(kb);
}

static int add_sym(unsigned *syms, int n, int max, unsigned s)
{
	int i;

	if (s == 0)
		return n;
	for (i = 0; i < n; i++)
		if (syms[i] == s)
			return n;
	if (n < max)
		syms[n++] = s;
	return n;
}

int WMVirtualKeyboardKeysyms(WMVirtualKeyboard *kb, unsigned *keysyms, int max)
{
	static const unsigned others[] = { ' ', SYM_BACKSPACE, SYM_RETURN, SYM_TAB, SYM_ESCAPE, SYM_LEFT,
					   SYM_RIGHT, SYM_UP, SYM_DOWN };
	int n = 0, p, r, i;

	for (p = 0; p < PAGES; p++)
		for (r = 0; r < ROWS; r++)
			for (i = 0; kb->rows[p][r][i].label; i++) {
				n = add_sym(keysyms, n, max, kb->rows[p][r][i].sym);
				n = add_sym(keysyms, n, max, kb->rows[p][r][i].shiftSym);
			}
	for (i = 0; i < (int)(sizeof(others) / sizeof(others[0])); i++)
		n = add_sym(keysyms, n, max, others[i]);
	return n;
}

/* --- drawing ------------------------------------------------------------------------- */

static Bool lit(WMVirtualKeyboard *kb, const KeyDef *d)
{
	switch (d->kind) {
	case WMVKShift:
		return kb->shift || kb->caps;
	case WMVKControl:
		return kb->control;
	case WMVKAlt:
		return kb->alt;
	case WMVKAccents:
		return kb->page == PAGE_ACCENTS;
	case WMVKSymbols:
		return kb->page == PAGE_SYMBOLS;
	default:
		return False;
	}
}

void WMPaintVirtualKeyboard(WMScreen *scr, WMVirtualKeyboard *kb, uint32_t *pixels, size_t stride)
{
	WMPainter *p;
	WMColor *back, *face, *special, *ink, *accent, *accentInk, *grip;
	WMFont *font, *small;
	int i, keyH = kb->count > 0 ? (int)kb->keys[0].box.size.height : 32;

	if (kb->width <= 0 || kb->height <= 0)
		return;
	p = WMCreateImagePainter(scr, pixels, (unsigned)kb->width, (unsigned)kb->height, (unsigned)(stride / 4), 1.0);
	if (p == NULL)
		return;
	back = WMDarkGrayColor(scr);
	face = WMGrayColor(scr);
	special = WMGrayColor(scr);	/* the theme's: dark themes too */
	ink = WMTextColor(scr);
	accent = WMAccentColor(scr);
	accentInk = WMWhiteColor(scr);
	grip = WMCreateRGBColor(scr, 0xc0c0, 0xc0c0, 0xc8c8, True);
	font = WMSystemFontOfSize(scr, keyH * 2 / 5 < 10 ? 10 : keyH * 2 / 5);
	small = WMSystemFontOfSize(scr, keyH * 3 / 10 < 9 ? 9 : keyH * 3 / 10);

	/* the back, raised as a panel of Window Maker; the bar at the top with its grip */
	WMPaintFillRect(p, back, 0, 0, (unsigned)kb->width, (unsigned)kb->height);
	WMPaintRelief(p, 0, 0, (unsigned)kb->width, (unsigned)kb->height, WRRaised);
	WMPaintCapsule(p, grip, kb->width / 2.0 - 24, kb->handle / 2.0, kb->width / 2.0 + 24, kb->handle / 2.0, 2.0);

	for (i = 0; i < kb->count; i++) {
		const KeyDef *d = kb->keys[i].def;
		WMRect b = kb->keys[i].box;
		Bool on = lit(kb, d), down = i == kb->pressed;
		const char *label = WMVirtualKeyboardKeyLabel(kb, i);
		WMFont *f = d->kind == WMVKChar ? font : small;
		WMColor *fill = on ? accent : d->kind == WMVKChar || d->kind == WMVKSpace ? face : special;
		int len = (int)strlen(label), tw, th;

		WMPaintFillRect(p, fill, b.pos.x, b.pos.y, b.size.width, b.size.height);
		WMPaintRelief(p, b.pos.x, b.pos.y, b.size.width, b.size.height, down ? WRSunken : WRRaised);
		if (len == 0)
			continue;
		tw = WMWidthOfString(f, label, len);
		th = (int)WMFontHeight(f);
		WMPaintString(p, f, on ? accentInk : ink, b.pos.x + ((int)b.size.width - tw) / 2 + (down ? 1 : 0),
			      b.pos.y + ((int)b.size.height - th) / 2 + (down ? 1 : 0), label, len);
		/* a symbol that types another with Shift (1 and !): that one small in its corner */
		if (d->kind == WMVKChar && d->sym != d->shiftSym && !is_letter(d) && !kb->shift) {
			int hl = (int)strlen(d->shiftLabel);

			WMPaintString(p, small, on ? accentInk : ink, b.pos.x + 3 + (down ? 1 : 0), b.pos.y + 1 + (down ? 1 : 0),
				      d->shiftLabel, hl);
		}
	}
	/* Caps Lock: a bar under the arrow of both Shift keys */
	if (kb->caps)
		for (i = 0; i < kb->count; i++)
			if (kb->keys[i].def->kind == WMVKShift) {
				WMRect b = kb->keys[i].box;

				WMPaintFillRect(p, accentInk, b.pos.x + (int)b.size.width / 2 - 8,
						b.pos.y + (int)b.size.height - 6, 16, 2);
			}
	WMReleaseFont(font);
	WMReleaseFont(small);
	WMReleaseColor(back);
	WMReleaseColor(face);
	WMReleaseColor(special);
	WMReleaseColor(ink);
	WMReleaseColor(accent);
	WMReleaseColor(accentInk);
	WMReleaseColor(grip);
	WMDestroyPainter(p);
}
