/*
 * docklook.c -- the look of a dockapp: palettes, the styles of its digits (WDockLook.h)
 *
 * Every style draws in the same box: a digit height tall, its bottom on the
 * baseline, so a dockapp lays out its display once and any style fills it.
 * Segments are those of WSegment.h; dots a 5 x 7 matrix (the characters of
 * the LCD controllers' ROM); the system font's glyphs are laid into the
 * canvas at its scale; fine strokes are drawn digits of rounded lines and
 * arcs. Digits are as wide as each other in every style, so a time that
 * changes does not move.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <WINGs/WDockLook.h>
#include <WINGs/WSegment.h>
#include <WINGs/WDesktop.h>	/* WMWatchFolder */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* --- the palettes ---------------------------------------------------------- */

typedef struct {
	const char *name, *title;
	uint32_t lit, back, accent;
	uint32_t unlit, dim, faint;	/* 0: mixed from the three */
} PaletteDef;

#define THEME_PALETTE 9	/* the theme's face, text and accent */
#define THEME_LIGHT 10	/* the theme's accent on a light face: the theme's when it is light */
#define THEME_DARK 11	/* on a dark one */

static const PaletteDef palettes[] = {
	/* the VFD the dockapps had from the start: its traces as they were */
	{ "Cyan", N_("Cyan"), 0xff55ffffu, 0xff111111u, 0xffffaa22u, 0xff0a2525u, 0xff1d6a6au, 0xff114444u },
	{ "Amber", N_("Amber"), 0xffffb43cu, 0xff15100au, 0xffff6a4du, 0, 0, 0 },
	{ "Red", N_("Red LED"), 0xffff4a3au, 0xff120808u, 0xffffc94au, 0, 0, 0 },
	{ "Green", N_("Phosphor"), 0xff5cff8au, 0xff08110bu, 0xffd9ff5cu, 0, 0, 0 },
	{ "Blue", N_("Ice"), 0xff7cc4ffu, 0xff0b1220u, 0xffff9fcfu, 0, 0, 0 },
	{ "Violet", N_("Violet"), 0xffc7a2ffu, 0xff120d1du, 0xff6fe8c8u, 0, 0, 0 },
	{ "Graphite", N_("Graphite"), 0xfff2f2f2u, 0xff1c1c1eu, 0xff4ea3ffu, 0, 0, 0 },
	{ "LCD", N_("LCD"), 0xff22301cu, 0xffa3b18fu, 0xff7a2a12u, 0, 0, 0 },
	{ "Paper", N_("Paper"), 0xff2a2a2au, 0xfff2efe8u, 0xffc8452cu, 0, 0, 0 },
	/* the text, the face and the accent of the theme of the screen */
	{ "Theme", N_("Theme"), 0xfff2f2f2u, 0xff1c1c1eu, 0xff4ea3ffu, 0, 0, 0 },
	{ "ThemeLight", N_("Theme, light"), 0xff1d1d1fu, 0xfff2f2f4u, 0xff2a6fdbu, 0, 0, 0 },
	{ "ThemeDark", N_("Theme, dark"), 0xffececefu, 0xff1f1f23u, 0xff4ea3ffu, 0, 0, 0 },
};

#define NPALETTES ((int)(sizeof(palettes) / sizeof(palettes[0])))

static const char *const digitNames[WMDockDigitsCount] = { "Segments", "Dots", "Text", "Fine" };
static const char *const digitTitles[WMDockDigitsCount] = { N_("Segments"), N_("Dot matrix"), N_("System font"),
							    N_("Fine") };

int WMDockPaletteCount(void)
{
	return NPALETTES;
}

const char *WMDockPaletteName(int index)
{
	return index >= 0 && index < NPALETTES ? palettes[index].name : "Custom";
}

const char *WMDockPaletteTitle(int index)
{
	return index >= 0 && index < NPALETTES ? palettes[index].title : N_("Your own");
}

int WMDockPaletteByName(const char *name)
{
	int i;

	for (i = 0; name && i < NPALETTES; i++)
		if (strcasecmp(name, palettes[i].name) == 0)
			return i;
	return WMDockPaletteCustom;
}

/* t of the way from a to b */
static uint32_t mix(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0xff000000u;
	int shift;

	for (shift = 0; shift <= 16; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

/* the lightness of a color, 0 to 1 */
static double lightness(uint32_t argb)
{
	return (0.2126 * (argb >> 16 & 0xff) + 0.7152 * (argb >> 8 & 0xff) + 0.0722 * (argb & 0xff)) / 255.0;
}

void WMMakeDockPalette(uint32_t lit, uint32_t back, uint32_t accent, WMDockPalette *c)
{
	Bool light = lightness(back) > 0.5;

	c->lit = lit | 0xff000000u;
	c->back = back | 0xff000000u;
	c->accent = accent | 0xff000000u;
	/* dark ink on a light face fades fast: its shades nearer the ink to be read */
	c->unlit = mix(c->back, c->lit, light ? 0.07 : 0.10);
	c->dim = mix(c->back, c->lit, light ? 0.72 : 0.38);
	c->faint = mix(c->back, c->lit, light ? 0.42 : 0.24);
}

Bool WMDockPaletteIsTheme(int index)
{
	return index == THEME_PALETTE || index == THEME_LIGHT || index == THEME_DARK;
}

static uint32_t argbOf(WMColor *c)
{
	return 0xff000000u | (uint32_t)(WMRedComponentOfColor(c) >> 8) << 16 |
	       (uint32_t)(WMGreenComponentOfColor(c) >> 8) << 8 | (uint32_t)(WMBlueComponentOfColor(c) >> 8);
}

/* the accent, darker on a light face (lighter on a dark one) until it is read on it */
static uint32_t readableAccent(uint32_t accent, uint32_t face)
{
	Bool light = lightness(face) > 0.5;
	uint32_t to = light ? 0xff000000u : 0xffffffffu;
	int i;

	for (i = 0; i < 10 && fabs(lightness(accent) - lightness(face)) < 0.35; i++)
		accent = mix(accent, to, 0.15);
	return accent;
}

void WMGetDockPalette(WMScreen *scr, int index, WMDockPalette *c)
{
	const PaletteDef *d = &palettes[index >= 0 && index < NPALETTES ? index : 0];

	if (index == THEME_PALETTE && scr) {
		/* the widgets' face, their text and the accent, darker (or lighter) until it is read on the face */
		uint32_t face = argbOf(WMGrayColor(scr));

		WMMakeDockPalette(argbOf(WMTextColor(scr)), face, readableAccent(argbOf(WMAccentColor(scr)), face), c);
		return;
	}
	if ((index == THEME_LIGHT || index == THEME_DARK) && scr) {
		/* the theme's face and text when the theme is as light (or dark) as asked; else the
		 * neutral ones of the table; the theme's accent always */
		uint32_t face = argbOf(WMGrayColor(scr)), ink = argbOf(WMTextColor(scr));
		Bool themeLight = lightness(face) > 0.5;

		if (themeLight != (index == THEME_LIGHT)) {
			face = d->back;
			ink = d->lit;
		}
		WMMakeDockPalette(ink, face, readableAccent(argbOf(WMAccentColor(scr)), face), c);
		return;
	}
	WMMakeDockPalette(d->lit, d->back, d->accent, c);
	if (d->unlit)
		c->unlit = d->unlit;
	if (d->dim)
		c->dim = d->dim;
	if (d->faint)
		c->faint = d->faint;
}

const char *WMDockDigitsName(WMDockDigits digits)
{
	return digits < WMDockDigitsCount ? digitNames[digits] : digitNames[0];
}

const char *WMDockDigitsTitle(WMDockDigits digits)
{
	return digits < WMDockDigitsCount ? digitTitles[digits] : digitTitles[0];
}

void WMDefaultDockLook(WMDockLook *look)
{
	look->palette = 0;
	look->digits = WMDockDigitsSegments;
	WMGetDockPalette(NULL, 0, &look->colors);
}

static Bool parseColor(const char *s, uint32_t *argb)
{
	unsigned long v;
	char *end;

	if (s == NULL || *s != '#' || strlen(s) != 7)
		return False;
	v = strtoul(s + 1, &end, 16);
	if (*end)
		return False;
	*argb = 0xff000000u | (uint32_t)v;
	return True;
}

void WMReadDockLook(WMScreen *scr, WMUserDefaults *db, WMDockLook *look)
{
	char *name;
	int i;

	WMDefaultDockLook(look);
	if (db == NULL)
		return;
	name = WMGetUDStringForKey(db, "Digits");
	for (i = 0; name && i < WMDockDigitsCount; i++)
		if (strcasecmp(name, digitNames[i]) == 0)
			look->digits = (WMDockDigits)i;
	name = WMGetUDStringForKey(db, "Palette");
	if (name == NULL)
		return;
	look->palette = WMDockPaletteByName(name);
	if (WMGetUDStringForKey(db, "Digits") == NULL && WMDockPaletteIsTheme(look->palette))
		look->digits = WMDockDigitsText;	/* the theme's look: its font too, unless chosen otherwise */
	if (look->palette != WMDockPaletteCustom) {
		WMGetDockPalette(scr, look->palette, &look->colors);
	} else {
		uint32_t lit = look->colors.lit, back = look->colors.back, accent = look->colors.accent;

		parseColor(WMGetUDStringForKey(db, "LitColor"), &lit);
		parseColor(WMGetUDStringForKey(db, "BackColor"), &back);
		parseColor(WMGetUDStringForKey(db, "AccentColor"), &accent);
		WMMakeDockPalette(lit, back, accent, &look->colors);
	}
}

static void putColor(WMUserDefaults *db, const char *key, uint32_t argb)
{
	char text[8];

	snprintf(text, sizeof(text), "#%06x", (unsigned)(argb & 0xffffffu));
	WMSetUDStringForKey(db, text, key);
}

void WMWriteDockLook(WMUserDefaults *db, const WMDockLook *look)
{
	if (db == NULL)
		return;
	WMSetUDStringForKey(db, WMDockPaletteName(look->palette), "Palette");
	WMSetUDStringForKey(db, WMDockDigitsName(look->digits), "Digits");
	if (look->palette == WMDockPaletteCustom) {
		putColor(db, "LitColor", look->colors.lit);
		putColor(db, "BackColor", look->colors.back);
		putColor(db, "AccentColor", look->colors.accent);
	} else {
		WMRemoveUDObjectForKey(db, "LitColor");
		WMRemoveUDObjectForKey(db, "BackColor");
		WMRemoveUDObjectForKey(db, "AccentColor");
	}
}

/* --- drawing the characters ------------------------------------------------- */

typedef struct {
	Canvas *cv;	/* NULL: measured only */
	WMScreen *scr;
	WMDockDigits digits;
	double h;	/* a digit's height */
	double k;	/* canvas pixels per unit */
	uint32_t on, off;
	Bool draw;
	WMFont *font;	/* the system font at the digits' height (Text, letters of Fine) */
	double fontDigit;	/* the advance of a digit of it, in units */
	Bool regular;	/* the font's regular weight for Text too: text read in a window, not a display */
} Ctx;

/* the 5 x 7 dots of a character: a row each, its 5 bits from the left (16 the leftmost) */
static const unsigned char *dotRows(unsigned c)
{
	static const unsigned char digits[10][7] = {
		{ 0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e }, { 0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e },
		{ 0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f }, { 0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e },
		{ 0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02 }, { 0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e },
		{ 0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e }, { 0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
		{ 0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e }, { 0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c },
	};
	static const unsigned char letters[26][7] = {
		{ 0x0e, 0x11, 0x11, 0x11, 0x1f, 0x11, 0x11 }, { 0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e },
		{ 0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e }, { 0x1c, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1c },
		{ 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f }, { 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10 },
		{ 0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f }, { 0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 },
		{ 0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e }, { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c },
		{ 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f },
		{ 0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11 }, { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 },
		{ 0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e }, { 0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10 },
		{ 0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d }, { 0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11 },
		{ 0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e }, { 0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },
		{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e }, { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04 },
		{ 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a }, { 0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11 },
		{ 0x11, 0x11, 0x11, 0x0a, 0x04, 0x04, 0x04 }, { 0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f },
	};
	static const unsigned char minus[7] = { 0, 0, 0, 0x1f, 0, 0, 0 };
	static const unsigned char slash[7] = { 0, 0x01, 0x02, 0x04, 0x08, 0x10, 0 };
	static const unsigned char percent[7] = { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 };
	static const unsigned char plus[7] = { 0, 0x04, 0x04, 0x1f, 0x04, 0x04, 0 };
	static const unsigned char blank[7] = { 0 };
	static const unsigned char less[7] = { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 };
	static const unsigned char greater[7] = { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 };
	static const unsigned char equal[7] = { 0, 0, 0x1f, 0, 0x1f, 0, 0 };
	static const unsigned char lparen[7] = { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 };
	static const unsigned char rparen[7] = { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 };
	static const unsigned char bang[7] = { 0x04, 0x04, 0x04, 0x04, 0x04, 0, 0x04 };
	static const unsigned char question[7] = { 0x0e, 0x11, 0x01, 0x02, 0x04, 0, 0x04 };
	static const unsigned char hash[7] = { 0x0a, 0x0a, 0x1f, 0x0a, 0x1f, 0x0a, 0x0a };
	static const unsigned char under[7] = { 0, 0, 0, 0, 0, 0, 0x1f };
	static const unsigned char comma[7] = { 0, 0, 0, 0, 0x0c, 0x04, 0x08 };
	static const unsigned char quote[7] = { 0x0c, 0x04, 0x08, 0, 0, 0, 0 };
	static const unsigned char star[7] = { 0, 0x04, 0x15, 0x0e, 0x15, 0x04, 0 };
	static const unsigned char amp[7] = { 0x0c, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0d };

	if (c >= '0' && c <= '9')
		return digits[c - '0'];
	if (c >= 'a' && c <= 'z')
		c -= 'a' - 'A';
	if (c >= 'A' && c <= 'Z')
		return letters[c - 'A'];
	switch (c) {
	case '-': return minus;
	case '/': return slash;
	case '%': return percent;
	case '+': return plus;
	case ' ': return blank;
	case '<': return less;
	case '>': return greater;
	case '=': return equal;
	case '(': return lparen;
	case ')': return rparen;
	case '!': return bang;
	case '?': return question;
	case '#': return hash;
	case '_': return under;
	case ',': return comma;
	case '\'': return quote;
	case '*': return star;
	case '&': return amp;
	default: return NULL;
	}
}

/* a dot of the matrix at the centre of its cell, row and column in pitches */
static void dotAt(Ctx *c, double x, double top, double col, double row, double pitch)
{
	canvas_ellipse(c->cv, x + (col + 0.5) * pitch, top + (row + 0.5) * pitch, pitch * 0.4, pitch * 0.4, 1);
}

static double dotsChar(Ctx *c, unsigned ch, double x, double base)
{
	double q = c->h / 7, top = base - c->h;
	const unsigned char *rows;
	int r, col, pass;

	if (ch == ':' || ch == '.') {
		if (c->draw) {
			canvas_clear_path(c->cv);
			if (ch == ':') {
				dotAt(c, x, top, 0, 1.5, q);
				dotAt(c, x, top, 0, 4.5, q);
			} else {
				dotAt(c, x, top, 0, 6, q);
			}
			canvas_fill(c->cv, c->on);
		}
		return 2 * q;
	}
	if (ch == ' ')
		return 6 * q;
	rows = dotRows(ch);
	if (rows == NULL || ch == ' ')
		return 6 * q;
	if (c->draw)
		for (pass = 0; pass < 2; pass++) {
			uint32_t color = pass ? c->on : c->off;

			if (color == 0)
				continue;
			canvas_clear_path(c->cv);
			for (r = 0; r < 7; r++)
				for (col = 0; col < 5; col++)
					if (((rows[r] >> (4 - col)) & 1) == (unsigned)pass)
						dotAt(c, x, top, col, r, q);
			canvas_fill(c->cv, color);
		}
	return 6 * q;
}

/* segments: those of the dockapps' VFD, a little heavier, the digits seven, the letters fourteen */
static SegmentParam segParam(const Ctx *c)
{
	SegmentParam p = segment_param_scaled(&segment_param_8x12, c->h / 11.35);

	p.width *= 1.35;
	return p;
}

static double segmentsChar(Ctx *c, unsigned ch, double x, double base)
{
	SegmentParam p = segParam(c);
	double k = c->h / 11.35, glyph = p.hlength + p.width, sp = 2.0 * k;

	if (ch == ':' || ch == '.') {
		if (c->draw) {
			canvas_clear_path(c->cv);
			if (ch == ':') {
				canvas_rectangle(c->cv, x + sp * 0.5, base - c->h * 0.72, p.width, p.width);
				canvas_rectangle(c->cv, x + sp * 0.5, base - c->h * 0.3, p.width, p.width);
			} else {
				canvas_rectangle(c->cv, x + sp * 0.5, base - p.width, p.width, p.width);
			}
			canvas_fill(c->cv, c->on);
		}
		return p.width + sp;
	}
	if (ch == ' ')
		return glyph + sp;
	if (ch == '%') {
		if (c->draw) {
			canvas_clear_path(c->cv);
			canvas_rectangle(c->cv, x, base - c->h, p.width * 1.4, p.width * 1.4);
			canvas_rectangle(c->cv, x + glyph - p.width * 1.4, base - p.width * 1.4, p.width * 1.4, p.width * 1.4);
			canvas_fill(c->cv, c->on);
			segment_alpha(c->cv, &p, x, base, c->on, 0, '/');
		}
		return glyph + sp;
	}
	if (c->draw && (ch == '-' || ch == '_')) {
		segment_char(c->cv, &p, x, base, c->on, c->off, (char)ch);	/* as the digits: seven */
		return glyph + sp;
	}
	if (c->draw) {
		if (ch >= '0' && ch <= '9')
			segment_digit(c->cv, &p, x, base, c->on, c->off, ch - '0');
		else
			segment_alpha(c->cv, &p, x, base, c->on, c->off, (char)ch);
	}
	return glyph + sp;
}

/* --- the system font, laid into the canvas ---------------------------------- */

/*
 * The system font at the height of a digit: made once for each size (the
 * windows of the dockapps draw hundreds of characters a frame), forgotten
 * when the system fonts change.
 */
#define FONT_CACHE 16

static struct {
	WMScreen *scr;
	Bool bold;
	int size;
	WMFont *font;
} fontCache[FONT_CACHE];
static int fontNext;
static double digitRatio[2];	/* a digit's height of the font's size, regular and bold; 0: not measured */
static WMScreen *ratioScreen;
static Bool observing;

static void forgetMasks(void);

static void forgetFonts(void *observer, WMNotification *n)
{
	int i;

	(void)observer;
	(void)n;
	for (i = 0; i < FONT_CACHE; i++) {
		if (fontCache[i].font)
			WMReleaseFont(fontCache[i].font);
		fontCache[i].font = NULL;
	}
	digitRatio[0] = digitRatio[1] = 0;
	forgetMasks();	/* drawn with the fonts gone */
}

static WMFont *fontFor(WMScreen *scr, double pixels, Bool bold)
{
	int size, i;
	WMFont *font;

	if (!observing) {
		WMAddNotificationObserver(forgetFonts, NULL, WMSystemFontsDidChangeNotification, NULL);
		observing = True;
	}
	if (ratioScreen != scr) {
		digitRatio[0] = digitRatio[1] = 0;
		ratioScreen = scr;
	}
	if (digitRatio[bold ? 1 : 0] <= 0) {
		WMFont *ref = bold ? WMBoldSystemFontOfSize(scr, 100) : WMSystemFontOfSize(scr, 100);
		const W_Glyph *g = ref ? W_FontGlyph(ref, '0') : NULL;

		digitRatio[bold ? 1 : 0] = g && g->height > 0 ? g->height / 100.0 : 0.72;
		if (ref)
			WMReleaseFont(ref);
	}
	size = (int)(pixels / digitRatio[bold ? 1 : 0] + 0.5);
	if (size < 4)
		size = 4;
	for (i = 0; i < FONT_CACHE; i++)
		if (fontCache[i].font && fontCache[i].scr == scr && fontCache[i].bold == bold && fontCache[i].size == size)
			return WMRetainFont(fontCache[i].font);
	font = bold ? WMBoldSystemFontOfSize(scr, size) : WMSystemFontOfSize(scr, size);
	if (font == NULL)
		return NULL;
	if (fontCache[fontNext].font)
		WMReleaseFont(fontCache[fontNext].font);
	fontCache[fontNext].scr = scr;
	fontCache[fontNext].bold = bold;
	fontCache[fontNext].size = size;
	fontCache[fontNext].font = WMRetainFont(font);
	fontNext = (fontNext + 1) % FONT_CACHE;
	return font;
}

/* a glyph of the font, its pen at x (units) on base: the advance in units */
static double fontGlyph(Ctx *c, unsigned cp, double x, double base, double cell)
{
	const W_Glyph *g = c->font ? W_FontGlyph(c->font, cp) : NULL;
	double adv;
	int row, col, px, py;

	if (g == NULL)
		return c->h * 0.5;
	adv = g->advance / c->k;
	if (cell > 0)
		x += (cell - adv) / 2;	/* a digit in the middle of a digit's width */
	if (c->draw && g->alpha) {
		double ox = c->cv->scale > 0 ? c->cv->offsetX : 0, oy = c->cv->scale > 0 ? c->cv->offsetY : 0;

		px = (int)floor(x * c->k + ox + 0.5) + g->xOffset;
		py = (int)floor(base * c->k + oy + 0.5) + g->yOffset;
		for (row = 0; row < g->height; row++)
			for (col = 0; col < g->width; col++) {
				unsigned a = g->alpha[row * g->width + col];

				if (a)
					canvas_blend(c->cv, px + col, py + row, c->on, a / 255.0);
			}
	}
	return cell > 0 ? cell : adv;
}

static double textChar(Ctx *c, unsigned cp, double x, double base)
{
	return fontGlyph(c, cp, x, base, cp >= '0' && cp <= '9' ? c->fontDigit : 0);
}

/* --- fine strokes ----------------------------------------------------------- */

typedef struct {
	Ctx *c;
	double x0, y0, w, hh;	/* the box the middles of the strokes keep in */
	double sw;	/* the stroke */
	double px, py;	/* the last point of a polyline, NAN: none */
} Pen;

static void capsule(Pen *p, double ax, double ay, double bx, double by)
{
	double dx = bx - ax, dy = by - ay, len = sqrt(dx * dx + dy * dy), nx, ny;

	if (len > 1e-6) {
		/* every contour turning the same way: the non-zero rule makes them one shape */
		nx = -dy / len * p->sw / 2;
		ny = dx / len * p->sw / 2;
		canvas_move_to(p->c->cv, ax + nx, ay + ny);
		canvas_line_to(p->c->cv, bx + nx, by + ny);
		canvas_line_to(p->c->cv, bx - nx, by - ny);
		canvas_line_to(p->c->cv, ax - nx, ay - ny);
		canvas_close_path(p->c->cv);
	}
	canvas_ellipse(p->c->cv, bx, by, p->sw / 2, p->sw / 2, 1);
}

/* to (u, v) of the box (0 to 1 across and down), from the last point; first: only moved there */
static void penTo(Pen *p, double u, double v, int first)
{
	double x = p->x0 + u * p->w, y = p->y0 + v * p->hh;

	if (first || isnan(p->px))
		canvas_ellipse(p->c->cv, x, y, p->sw / 2, p->sw / 2, 1);
	else
		capsule(p, p->px, p->py, x, y);
	p->px = x;
	p->py = y;
}

static void line(Pen *p, double u0, double v0, double u1, double v1)
{
	penTo(p, u0, v0, 1);
	penTo(p, u1, v1, 0);
}

/* an arc round (cu, cv) of radius r (of the width), from a0 to a1 degrees (clockwise, 0 at the right);
 * joined: from the last point */
static void arc(Pen *p, double cu, double cv, double r, double a0, double a1, int joined)
{
	double rv = r * p->w / p->hh;
	int i, n = (int)(fabs(a1 - a0) / 9) + 2;

	for (i = 0; i <= n; i++) {
		double a = (a0 + (a1 - a0) * i / n) * M_PI / 180;

		penTo(p, cu + r * cos(a), cv + rv * sin(a), i == 0 && !joined);
	}
}

static double fineWidth(const Ctx *c)
{
	return c->h * 0.56;
}

static double fineChar(Ctx *c, unsigned ch, double x, double base)
{
	double w = fineWidth(c), gap = c->h * 0.17, sw = c->h * 0.095, minw = 1.0 / c->k;
	Pen p;
	double rho, S, rt, rb;

	if (sw < minw)
		sw = minw;
	if (!((ch >= '0' && ch <= '9') || ch == ':' || ch == '.' || ch == '-' || ch == '/' || ch == '%' || ch == ' '))
		return c->font ? fontGlyph(c, ch, x, base, 0) : segmentsChar(c, ch, x, base);
	if (ch == ':' || ch == '.')
		w = sw * 1.6;
	if (ch == ' ')
		return w * 0.6 + gap;
	if (!c->draw)
		return w + gap;
	p.c = c;
	p.sw = sw;
	p.x0 = x + sw / 2;
	p.y0 = base - c->h + sw / 2;
	p.w = w - sw;
	p.hh = c->h - sw;
	p.px = p.py = NAN;
	rho = p.w / p.hh;	/* a radius of the width, down the box */
	S = 1 / (2 * rho);	/* two loops as tall as the box: their radii add up to it */
	rb = S * 0.53 < 0.5 ? S * 0.53 : 0.5;
	rt = S - rb < rb ? S - rb : rb;
	canvas_clear_path(c->cv);
	switch (ch) {
	case '0':
		arc(&p, 0.5, 0.5 * rho, 0.5, 180, 360, 0);
		arc(&p, 0.5, 1 - 0.5 * rho, 0.5, 0, 180, 1);
		penTo(&p, 0, 0.5 * rho, 0);
		break;
	case '1':
		line(&p, 0.2, 0.22, 0.6, 0);
		penTo(&p, 0.6, 1, 0);
		break;
	case '2':
		arc(&p, 0.5, 0.5 * rho, 0.5, 195, 385, 0);
		penTo(&p, 0, 1, 0);
		penTo(&p, 1, 1, 0);
		break;
	case '3':
		arc(&p, 0.5, rt * rho, rt, 205, 450, 0);
		arc(&p, 0.5, 1 - rb * rho, rb, 270, 515, 1);
		break;
	case '4':
		penTo(&p, 0.74, 1, 1);
		penTo(&p, 0.74, 0, 0);
		penTo(&p, 0, 0.68, 0);
		penTo(&p, 1, 0.68, 0);
		break;
	case '5': {
		double r = 0.5, cv = 1 - r * rho, a = 228 * M_PI / 180;

		penTo(&p, 0.92, 0, 1);
		penTo(&p, 0.16, 0, 0);
		penTo(&p, 0.5 + r * cos(a) * 1.0, cv + r * rho * sin(a), 0);
		arc(&p, 0.5, cv, r, 228, 510, 1);
		break;
	}
	case '6':
		arc(&p, 0.5, 1 - 0.5 * rho, 0.5, 0, 360, 0);
		line(&p, 0.02, 1 - 0.5 * rho - 0.15 * rho, 0.66, 0);
		break;
	case '7':
		penTo(&p, 0, 0, 1);
		penTo(&p, 1, 0, 0);
		penTo(&p, 0.36, 1, 0);
		break;
	case '8':
		arc(&p, 0.5, rt * rho, rt, 0, 360, 0);
		arc(&p, 0.5, 1 - rb * rho, rb, 0, 360, 0);
		break;
	case '9':
		arc(&p, 0.5, 0.5 * rho, 0.5, 0, 360, 0);
		line(&p, 0.98, 0.5 * rho + 0.15 * rho, 0.34, 1);
		break;
	case ':':
		canvas_ellipse(c->cv, x + w / 2, base - c->h * 0.7, sw * 0.8, sw * 0.8, 1);
		canvas_ellipse(c->cv, x + w / 2, base - c->h * 0.28, sw * 0.8, sw * 0.8, 1);
		break;
	case '.':
		canvas_ellipse(c->cv, x + w / 2, base - sw * 0.8, sw * 0.8, sw * 0.8, 1);
		break;
	case '-':
		line(&p, 0.12, 0.56, 0.88, 0.56);
		break;
	case '/':
		line(&p, 0.95, 0, 0.05, 1);
		break;
	case '%':
		arc(&p, 0.2, 0.15, 0.2, 0, 360, 0);
		arc(&p, 0.8, 0.85, 0.2, 0, 360, 0);
		line(&p, 0.95, 0, 0.05, 1);
		break;
	}
	canvas_fill(c->cv, c->on);
	return w + gap;
}

/* --- strings ---------------------------------------------------------------- */

static void ctxInitWeight(Ctx *c, Canvas *cv, WMScreen *scr, WMDockDigits digits, double h, uint32_t on, uint32_t off,
			  Bool draw, Bool regular)
{
	memset(c, 0, sizeof(*c));
	c->regular = regular;
	c->cv = cv;
	c->scr = scr;
	c->digits = digits < WMDockDigitsCount ? digits : WMDockDigitsSegments;
	c->h = h;
	c->k = cv && cv->scale > 0 ? cv->scale : 1;
	c->on = on;
	c->off = off;
	c->draw = draw && cv != NULL;
	if (c->digits == WMDockDigitsText && scr == NULL)
		c->digits = WMDockDigitsFine;
	if (scr && (c->digits == WMDockDigitsText || c->digits == WMDockDigitsFine) && h * c->k >= 3) {
		c->font = fontFor(scr, h * c->k, c->digits == WMDockDigitsText && !c->regular);
		if (c->font) {
			int i;

			for (i = '0'; i <= '9'; i++) {
				const W_Glyph *g = W_FontGlyph(c->font, (unsigned)i);

				if (g && g->advance / c->k > c->fontDigit)
					c->fontDigit = g->advance / c->k;
			}
		}
	}
}

/* --- the characters drawn once ----------------------------------------------------------
 *
 * A dot matrix or fine strokes fill tens of shapes a character: a window of
 * the month or the Matrix' rain on a screen, hundreds of them a frame, would
 * fill them every frame. Each is filled once for its style, size and weight,
 * on a canvas of its own, its coverage kept; then only the coverage is laid,
 * in the color asked, the pen on a whole pixel.
 */
#define MASKS 2048
#define MASK_PROBES 8

typedef struct {
	unsigned cp;
	unsigned char digits, regular, used;
	int size;	/* the height in 1/8 device pixels */
	WMFont *font;	/* the font it was drawn with (not retained: a key only) */
	int left, top, width, height;	/* the coverage's box, from the pen */
	unsigned char *alpha;
} Mask;

static Mask masks[MASKS];

static void forgetMasks(void)
{
	int i;

	for (i = 0; i < MASKS; i++) {
		free(masks[i].alpha);
		masks[i].alpha = NULL;
		masks[i].used = 0;
	}
}

static double charAt(Ctx *c, unsigned cp, double x, double base);

/* the coverage of a character, filled now if not yet */
static const Mask *maskOf(Ctx *c, unsigned cp)
{
	int size = (int)floor(c->h * c->k * 8 + 0.5), i, slot = -1;
	unsigned hash = (cp * 2654435761u) ^ ((unsigned)size * 40503u) ^ ((unsigned)c->digits << 3) ^ (unsigned)c->regular;
	int padX, padTop, padBottom, w, h, x0, y0, x1, y1, row, col;
	Canvas *cv;
	Ctx m;
	double adv;
	Mask *k;

	for (i = 0; i < MASK_PROBES; i++) {
		k = &masks[(hash + (unsigned)i) % MASKS];
		if (!k->used) {
			if (slot < 0)
				slot = (int)((hash + (unsigned)i) % MASKS);
			continue;
		}
		if (k->cp == cp && k->size == size && k->digits == c->digits && k->regular == c->regular &&
		    k->font == c->font)
			return k;
	}
	if (slot < 0)
		slot = (int)(hash % MASKS);	/* all taken: the first goes */
	k = &masks[slot];
	free(k->alpha);
	memset(k, 0, sizeof(*k));

	/* the character on a canvas of its own, white, its pen at (padX, padTop) */
	m = *c;
	m.draw = False;
	adv = charAt(&m, cp, 0, 0);
	padX = (int)ceil(c->h * c->k * 0.6) + 2;
	padTop = (int)ceil(c->h * c->k * 1.4) + 2;
	padBottom = (int)ceil(c->h * c->k * 0.6) + 2;
	w = (int)ceil(adv * c->k) + 2 * padX;
	h = padTop + padBottom;
	if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (cv = canvas_create((unsigned)w, (unsigned)h)) == NULL)
		return NULL;
	canvas_set_scale(cv, c->k, padX, padTop);
	m.cv = cv;
	m.on = 0xffffffffu;
	m.off = 0;
	m.draw = True;
	charAt(&m, cp, 0, 0);

	/* only what it covers kept */
	x0 = w, y0 = h, x1 = -1, y1 = -1;
	for (row = 0; row < h; row++)
		for (col = 0; col < w; col++)
			if (cv->pixels[(size_t)row * (unsigned)w + (unsigned)col] >> 24) {
				x0 = col < x0 ? col : x0;
				x1 = col > x1 ? col : x1;
				y0 = row < y0 ? row : y0;
				y1 = row > y1 ? row : y1;
			}
	k->cp = cp;
	k->size = size;
	k->digits = (unsigned char)c->digits;
	k->regular = (unsigned char)c->regular;
	k->font = c->font;
	k->used = 1;
	if (x1 >= x0) {
		k->left = x0 - padX;
		k->top = y0 - padTop;
		k->width = x1 - x0 + 1;
		k->height = y1 - y0 + 1;
		k->alpha = malloc((size_t)k->width * (size_t)k->height);
		if (k->alpha == NULL) {
			k->width = k->height = 0;
		} else {
			for (row = 0; row < k->height; row++)
				for (col = 0; col < k->width; col++)
					k->alpha[row * k->width + col] =
						(unsigned char)(cv->pixels[(size_t)(y0 + row) * (unsigned)w + (unsigned)(x0 + col)] >> 24);
		}
	}
	canvas_destroy(cv);
	return k;
}

/* a character at its pen: from the masks when its style fills shapes, as it is drawn otherwise */
static double drawChar(Ctx *c, unsigned cp, double x, double base)
{
	Ctx m;
	const Mask *k;
	double adv, ox, oy;
	int px, py, row, col;

	if (!c->draw || c->digits == WMDockDigitsSegments || c->digits == WMDockDigitsText ||
	    (c->digits == WMDockDigitsDots && (c->off >> 24) != 0) || cp == ' ')
		return charAt(c, cp, x, base);
	m = *c;
	m.draw = False;
	adv = charAt(&m, cp, x, base);
	k = maskOf(c, cp);
	if (k == NULL)
		return charAt(c, cp, x, base);
	ox = c->cv->scale > 0 ? c->cv->offsetX : 0;
	oy = c->cv->scale > 0 ? c->cv->offsetY : 0;
	px = (int)floor(x * c->k + ox + 0.5) + k->left;
	py = (int)floor(base * c->k + oy + 0.5) + k->top;
	for (row = 0; row < k->height; row++)
		for (col = 0; col < k->width; col++) {
			unsigned a = k->alpha[row * k->width + col];

			if (a)
				canvas_blend(c->cv, px + col, py + row, c->on, a / 255.0);
		}
	return adv;
}

/* one character of the style, as drawn by hand */
static double charAt(Ctx *c, unsigned cp, double x, double base)
{
	switch (c->digits) {
	case WMDockDigitsDots:
		return dotsChar(c, cp, x, base);
	case WMDockDigitsText:
		return textChar(c, cp, x, base);
	case WMDockDigitsFine:
		return fineChar(c, cp, x, base);
	default:
		return segmentsChar(c, cp, x, base);
	}
}

static void ctxInit(Ctx *c, Canvas *cv, WMScreen *scr, WMDockDigits digits, double h, uint32_t on, uint32_t off,
		    Bool draw)
{
	ctxInitWeight(c, cv, scr, digits, h, on, off, draw, False);
}

/* the letters of Latin-1 without their accents, from U+00C0 */
static const char latin1Base[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYTSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYTY";

static double ctxString(Ctx *c, double x, double base, const char *text)
{
	double x0 = x;
	size_t i = 0, len = text ? strlen(text) : 0;

	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(text + i, len - i, &cp);

		if (n <= 0)
			break;
		i += (size_t)n;
		if (cp >= 0xc0 && cp <= 0xff && c->digits != WMDockDigitsText && c->digits != WMDockDigitsFine)
			cp = (unsigned char)latin1Base[cp - 0xc0];	/* SÁB as segments and dots show it: SAB */
		if (cp >= 0x80) {
			/* beyond ASCII (an accented weekday): the system font draws it, if there is one */
			if (c->font == NULL && c->scr)
				c->font = fontFor(c->scr, c->h * c->k, c->digits == WMDockDigitsText && !c->regular);
			x += c->font ? fontGlyph(c, cp, x, base, 0) : c->h * 0.5;
			continue;
		}
		x += drawChar(c, cp, x, base);
	}
	return x - x0;
}

/* the gap after the last character is not the text's */
static double trailing(const Ctx *c)
{
	switch (c->digits) {
	case WMDockDigitsDots:
		return c->h / 7;
	case WMDockDigitsFine:
		return c->h * 0.17;
	case WMDockDigitsText:
		return 0;
	default:
		return 2.0 * c->h / 11.35;
	}
}

static void ctxEnd(Ctx *c)
{
	if (c->font)
		WMReleaseFont(c->font);
	c->font = NULL;
}

double WMDockLookString(Canvas *cv, WMScreen *scr, WMDockDigits digits, double x, double baseline, double height,
			uint32_t on, uint32_t off, const char *text, Bool draw)
{
	Ctx c;
	double w;

	ctxInit(&c, cv, scr, digits, height, on, off, draw);
	w = ctxString(&c, x, baseline, text);
	if (w > 0)
		w -= trailing(&c);
	ctxEnd(&c);
	return w;
}

void WMDockLookStringCentred(Canvas *cv, WMScreen *scr, WMDockDigits digits, double cx, double baseline,
			     double height, uint32_t on, uint32_t off, const char *text)
{
	double w = WMDockLookString(cv, scr, digits, 0, baseline, height, on, off, text, False);

	WMDockLookString(cv, scr, digits, cx - w / 2, baseline, height, on, off, text, True);
}

/* a font's capitals look larger than segments as tall: the text of the cells this much of their height */
#define CELLS_FONT_SCALE 0.84

double WMDockLookCellsWidth(WMScreen *scr, WMDockDigits digits, double height, const char *text)
{
	Ctx c;
	double w;

	if (scr == NULL || (digits != WMDockDigitsText && digits != WMDockDigitsFine) || text == NULL)
		return -1;
	ctxInitWeight(&c, NULL, scr, digits, height * CELLS_FONT_SCALE, 0, 0, False, True);
	w = ctxString(&c, 0, 0, text) - trailing(&c);
	ctxEnd(&c);
	return w;
}

void WMDockLookCells(Canvas *cv, WMScreen *scr, WMDockDigits digits, double x, double baseline, double height,
		     double cell, double advance, int align, uint32_t on, uint32_t off, const char *text)
{
	size_t i = 0, len = text ? strlen(text) : 0;
	Ctx c;

	if (cv == NULL || len == 0)
		return;
	if ((digits == WMDockDigitsText || digits == WMDockDigitsFine) && scr) {
		/* a font's text: as one reads it, its own widths, regular as the windows'; in the room the
		 * cells had, smaller when wider, at their left, middle or right */
		double room, w, h = height * CELLS_FONT_SCALE;
		size_t chars = 0;

		for (i = 0; i < len; i++)
			chars += ((unsigned char)text[i] & 0xc0) != 0x80;
		room = (double)chars * advance - (advance - cell) * 0.3;	/* most of the last gap too */
		ctxInitWeight(&c, cv, scr, digits, h, on, off, False, True);
		w = ctxString(&c, 0, baseline, text) - trailing(&c);
		ctxEnd(&c);
		if (w > room && w > 0) {
			h = h * room / w;
			w = room;
		}
		x += align < 0 ? 0 : align > 0 ? room - w : (room - w) / 2;
		baseline -= (height - h) / 2;	/* smaller: in the middle of the height the cells had */
		ctxInitWeight(&c, cv, scr, digits, h, on, off, True, True);
		ctxString(&c, x, baseline, text);
		ctxEnd(&c);
		return;
	}
	i = 0;
	ctxInit(&c, cv, scr, digits, height, on, off, False);
	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(text + i, len - i, &cp);
		char one[8];
		double w;

		if (n <= 0 || n >= (int)sizeof(one))
			break;
		memcpy(one, text + i, (size_t)n);
		one[n] = 0;
		i += (size_t)n;
		if (cp != ' ' && cv) {
			c.draw = False;
			w = ctxString(&c, 0, baseline, one) - trailing(&c);
			if (w > cell && w > 0) {
				/* wider than its cell (an M in dots, a W of the font): smaller, in the middle of it */
				Ctx s;

				ctxInit(&s, cv, scr, digits, height * cell / w, on, off, True);
				ctxString(&s, x, baseline, one);
				ctxEnd(&s);
			} else {
				c.draw = True;
				ctxString(&c, x + (cell - w) / 2, baseline, one);
			}
		}
		x += advance;
	}
	ctxEnd(&c);
}

double WMDockLookFitHeight(WMScreen *scr, WMDockDigits digits, const char *text, double width, double height)
{
	double w = WMDockLookString(NULL, scr, digits, 0, 0, 100, 0, 0, text, False);
	double h = w > 0 ? 100 * width / w : height;

	return h < height ? h : height;
}

/* --- a sample, as a choice shows it --------------------------------------------- */

void WMDrawDockLookSample(Canvas *cv, WMScreen *scr, const WMDockLook *look, const char *text)
{
	double w = canvas_width(cv), h = canvas_height(cv), m = h * 0.12, dh;

	canvas_fill_rect(cv, 0, 0, w, h, look->colors.back);
	canvas_bezel(cv, 0, 0, w, h, 1, 0);
	dh = WMDockLookFitHeight(scr, look->digits, text, w - 2.6 * m, h - 2.4 * m);
	WMDockLookStringCentred(cv, scr, look->digits, w / 2, (h + dh) / 2, dh, look->colors.lit, look->colors.unlit,
				text);
}

/* --- a domain followed -------------------------------------------------------------- */

struct W_DomainWatch {
	struct W_FolderWatch *folder;
	char *name;
	void (*changed)(void *data);
	void *data;
};

static void domainChanged(const char *dir, const char *name, int what, void *data)
{
	WMDomainWatch *w = data;

	(void)dir;
	if (name && strcmp(name, w->name) == 0 && (what == WMFolderAdded || what == WMFolderChanged))
		w->changed(w->data);
}

WMDomainWatch *WMWatchDefaultsDomain(const char *domain, void (*changed)(void *data), void *data)
{
	char *path = wdefaultspathfordomain(domain), *slash;
	WMDomainWatch *w;

	if (path == NULL)
		return NULL;
	slash = strrchr(path, '/');
	if (slash == NULL) {
		wfree(path);
		return NULL;
	}
	w = wmalloc(sizeof(*w));
	w->name = wstrdup(slash + 1);
	w->changed = changed;
	w->data = data;
	*slash = 0;
	mkdir(path, 0700);	/* the dockapp's first run: WPrefs writes it there later */
	w->folder = WMWatchFolder(path, domainChanged, w);
	wfree(path);
	if (w->folder == NULL) {
		wfree(w->name);
		wfree(w);
		return NULL;
	}
	return w;
}

void WMUnwatchDefaultsDomain(WMDomainWatch *w)
{
	if (w == NULL)
		return;
	WMUnwatchFolder(w->folder);
	wfree(w->name);
	wfree(w);
}
