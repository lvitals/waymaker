/*
 * decoration.c -- the Window Maker frame: title bar, buttons, resize bar
 *
 * One drawing for every place a frame appears: the client side frame of
 * the Wayland backend (when the compositor does not decorate) and the
 * server side frames of the Waymaker compositor. Both read the same
 * settings, from WMGLOBAL or the application domain:
 *
 *   TitleBarStyle = classic;                  classic or modern
 *   TitleBarButtons = "close:minimize,maximize";   left:right
 *   TitleBarButtonSize = 14;                  modern: the round buttons, in pixels
 *   TitleBarFont = "Sans:bold";  TitleBarFontSize = 14;  TitleBarHeight = 25;
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MIN_TITLE_HEIGHT 21	/* Window Maker's; it grows with the font */
#define RESIZEBAR_HEIGHT 8
#define GRIP_WIDTH 28
#define DEFAULT_TITLE_HEIGHT 25	/* TitleBarHeight unset or out of range */
#define MAX_TITLE_HEIGHT 96
#define DEFAULT_TITLE_FONT 14	/* TitleBarFontSize unset or out of range */
#define MIN_TITLE_FONT 6
#define MAX_TITLE_FONT 72
#define TITLE_PAD 6	/* a title bar: at least its line of text and this much */
#define TITLE_EDGE 4	/* the title clear of the buttons, of the ends */
#define MODERN_BUTTON 14	/* TitleBarButtonSize unset: the round buttons (12 is common) */
#define MIN_MODERN_BUTTON 10
#define MAX_MODERN_BUTTON 32

static int buttonKind(const char *name, size_t len)
{
	if (len == 5 && strncmp(name, "close", 5) == 0)
		return WMDecoButtonClose;
	if ((len == 8 && strncmp(name, "minimize", 8) == 0) || (len == 11 && strncmp(name, "miniaturize", 11) == 0))
		return WMDecoButtonMiniaturize;
	if ((len == 8 && strncmp(name, "maximize", 8) == 0) || (len == 4 && strncmp(name, "zoom", 4) == 0))
		return WMDecoButtonMaximize;
	return 0;
}

static void parseButtonLayout(W_DecoConfig *dc, const char *spec)
{
	int side = 0;
	const char *s = spec;

	dc->nLeft = dc->nRight = 0;
	while (*s) {
		size_t len = strcspn(s, ",:");
		int kind = buttonKind(s, len), i, dup = 0;

		for (i = 0; i < dc->nLeft; i++)
			dup |= dc->left[i] == kind;
		for (i = 0; i < dc->nRight; i++)
			dup |= dc->right[i] == kind;
		if (kind && !dup) {
			if (side == 0)
				dc->left[dc->nLeft++] = kind;
			else
				dc->right[dc->nRight++] = kind;
		}
		s += len;
		if (*s == ':')
			side = 1;
		if (*s)
			s++;
	}
}

/* the settings, read once per screen */
/* TitleJustify: -1 left, 1 right, 0 centered (also when not set) */
static int justifyOf(const char *j)
{
	return j && strcasecmp(j, "left") == 0 ? -1 : j && strcasecmp(j, "right") == 0 ? 1 : 0;
}

static W_DecoConfig *config(WMScreen *scr)
{
	W_DecoConfig *dc = &scr->deco;
	WMUserDefaults *ud;
	const char *style, *layout, *family;
	int size, h, min;
	char *name;

	if (dc->loaded)
		return dc;
	dc->loaded = True;
	ud = WMGetStandardUserDefaults();
	style = ud ? WMGetUDStringForKey(ud, "TitleBarStyle") : NULL;
	layout = ud ? WMGetUDStringForKey(ud, "TitleBarButtons") : NULL;
	dc->modern = style && *style ? strcasecmp(style, "modern") == 0 : scr->look.soft;	/* unset: as InterfaceStyle */
	dc->modernSize = ud && WMGetUDObjectForKey(ud, "TitleBarButtonSize") ?
		WMGetUDIntegerForKey(ud, "TitleBarButtonSize") : MODERN_BUTTON;
	if (dc->modernSize < MIN_MODERN_BUTTON || dc->modernSize > MAX_MODERN_BUTTON)
		dc->modernSize = MODERN_BUTTON;
	parseButtonLayout(dc, layout ? layout : "close:minimize,maximize");

	family = ud ? WMGetUDStringForKey(ud, "TitleBarFont") : NULL;
	size = ud && WMGetUDObjectForKey(ud, "TitleBarFontSize") ? WMGetUDIntegerForKey(ud, "TitleBarFontSize") : DEFAULT_TITLE_FONT;
	if (family == NULL || *family == 0)
		family = "Sans:bold";
	if (size < MIN_TITLE_FONT || size > MAX_TITLE_FONT)
		size = DEFAULT_TITLE_FONT;
	name = strstr(family, "size=") ? wstrdup(family) : wstrprintf("%s:pixelsize=%d", family, size);
	dc->font = WMCreateFont(scr, name);
	wfree(name);
	if (dc->font == NULL)
		dc->font = WMRetainFont(scr->boldFont);

	h = ud && WMGetUDObjectForKey(ud, "TitleBarHeight") ? WMGetUDIntegerForKey(ud, "TitleBarHeight") : DEFAULT_TITLE_HEIGHT;
	min = (int)WMFontHeight(dc->font) + TITLE_PAD;
	if (h < MIN_TITLE_HEIGHT || h > MAX_TITLE_HEIGHT)
		h = DEFAULT_TITLE_HEIGHT;
	dc->titleColor[0] = WMCreateDefaultsColor(scr, "UTitleColor", scr->black);
	dc->titleColor[1] = WMCreateDefaultsColor(scr, "FTitleColor", scr->white);
	dc->titleColor[2] = WMCreateDefaultsColor(scr, "PTitleColor", NULL);
	/* the lines around the bars (Window Maker's FrameBorderColor...): only when the style names them */
	dc->border[0] = WMCreateDefaultsColor(scr, "FrameBorderColor", NULL);
	dc->border[1] = WMCreateDefaultsColor(scr, "FrameFocusedBorderColor", NULL);
	dc->border[2] = WMCreateDefaultsColor(scr, "FrameSelectedBorderColor", NULL);
	{
		const char *j = ud ? WMGetUDStringForKey(ud, "TitleJustify") : NULL;

		dc->justify = justifyOf(j);
	}
	dc->titleHeight = h < min ? min : h;
	return dc;
}

void W_ReleaseDecorations(WMScreen *scr)
{
	WMReleaseFont(scr->deco.font);
	if (scr->deco.titleColor[0])
		WMReleaseColor(scr->deco.titleColor[0]);
	if (scr->deco.titleColor[1])
		WMReleaseColor(scr->deco.titleColor[1]);
	if (scr->deco.titleColor[2])
		WMReleaseColor(scr->deco.titleColor[2]);
	if (scr->deco.border[0])
		WMReleaseColor(scr->deco.border[0]);
	if (scr->deco.border[1])
		WMReleaseColor(scr->deco.border[1]);
	if (scr->deco.border[2])
		WMReleaseColor(scr->deco.border[2]);
	memset(&scr->deco, 0, sizeof(scr->deco));
}

int WMDecorationTitleHeight(WMScreen *scr)
{
	return config(scr)->titleHeight;
}

int WMDecorationResizeBarHeight(WMScreen *scr)
{
	(void)scr;
	return RESIZEBAR_HEIGHT;
}

Bool WMDecorationRepaintsOnHover(WMScreen *scr)
{
	return config(scr)->modern;	/* the symbols of the round buttons show under the pointer */
}

/* --- geometry -------------------------------------------------------------- */

static void buttonMetrics(W_DecoConfig *dc, double *size, double *gap, double *pad)
{
	if (dc->modern) {
		/* large enough for a finger on a touchscreen; smaller in a low bar */
		*size = dc->titleHeight - 6 < dc->modernSize ? dc->titleHeight - 6 : dc->modernSize;
		*gap = 8;
		*pad = 9;
	} else {
		*size = dc->titleHeight - 6;	/* 15 in a 21 pixel bar, as Window Maker */
		*gap = 2;
		*pad = 3;
	}
}

/* the buttons of a side shown on this window (those left out take no room) */
static int shownLeft(W_DecoConfig *dc, const WMDecoration *d)
{
	int i, n = 0;

	for (i = 0; i < dc->nLeft; i++)
		n += !(d->hidden & (1u << dc->left[i]));
	return n;
}

static int shownRight(W_DecoConfig *dc, const WMDecoration *d)
{
	int i, n = 0;

	for (i = 0; i < dc->nRight; i++)
		n += !(d->hidden & (1u << dc->right[i]));
	return n;
}

/*
 * Top left corner of a button; False when the layout does not show it.
 * The buttons shown close up toward their corner: one left out (no
 * maximize on a window of one size) leaves no gap.
 */
static Bool buttonPosition(W_DecoConfig *dc, const WMDecoration *d, int kind, double *x, double *y)
{
	double size, gap, pad;
	int i, at = 0;

	if (d->hidden & (1u << kind))
		return False;
	buttonMetrics(dc, &size, &gap, &pad);
	*y = (dc->titleHeight - size) / 2;
	for (i = 0; i < dc->nLeft; i++) {
		if (dc->left[i] == kind) {
			*x = pad + at * (size + gap);	/* at: the shown ones before it, from the left corner */
			return True;
		}
		at += !(d->hidden & (1u << dc->left[i]));
	}
	for (i = dc->nRight - 1, at = 0; i >= 0; i--) {
		if (dc->right[i] == kind) {
			*x = d->width - pad - size - at * (size + gap);	/* at: the shown ones after it, from the right corner */
			return True;
		}
		at += !(d->hidden & (1u << dc->right[i]));
	}
	return False;
}

int WMDecorationTitleArea(WMScreen *scr, const WMDecoration *d, double px, double py)
{
	W_DecoConfig *dc = config(scr);
	double size, gap, pad, x, y;
	int kind;

	buttonMetrics(dc, &size, &gap, &pad);
	/* a button takes the bar's height and half the gaps beside it: easier to hit, with a finger too */
	for (kind = WMDecoButtonMiniaturize; kind <= WMDecoButtonMaximize; kind++)
		if (buttonPosition(dc, d, kind, &x, &y) && px >= x - WMAX(2, gap / 2) && px < x + size + WMAX(2, gap / 2) &&
		    py >= 0 && py < dc->titleHeight)
			return kind == WMDecoButtonMiniaturize ? WMDecoAreaMiniaturize :
				kind == WMDecoButtonClose ? WMDecoAreaClose : WMDecoAreaMaximize;
	return WMDecoAreaTitle;
}

int WMDecorationResizeBarArea(WMScreen *scr, const WMDecoration *d, double px)
{
	(void)scr;
	if (px < GRIP_WIDTH)
		return WMDecoAreaResizeLeft;
	if (px >= (double)d->width - GRIP_WIDTH)
		return WMDecoAreaResizeRight;
	return WMDecoAreaResize;
}

/* --- painting -------------------------------------------------------------- */

static uint32_t opaque(uint32_t rgb)
{
	return 0xff000000u | rgb;
}

static uint32_t darker(uint32_t rgb)
{
	return opaque((((rgb >> 16) & 0xff) * 4 / 5) << 16 | (((rgb >> 8) & 0xff) * 4 / 5) << 8 |
		      (rgb & 0xff) * 4 / 5);
}

/* modern: red, yellow and green discs; the symbols show while the pointer is over them */
static void paintMacButton(const WMDecoration *d, WMPainter *p, int kind, double x, double y, double size)
{
	static const uint32_t fill[4] = { 0, 0xfebc2e, 0xff5f57, 0x28c840 };
	static const uint32_t edge[4] = { 0, 0xdea123, 0xe0443e, 0x1dad2b };
	static const uint32_t ink[4] = { 0, 0x985712, 0x4d0000, 0x006500 };
	double c = size / 2, cx = x + c, cy = y + c, k = c / 6;	/* the symbols drawn for 12 pixels, scaled */
	Bool lit = d->focused || d->hover;
	uint32_t f = lit ? fill[kind] : 0xd6d6d6, e = lit ? edge[kind] : 0xbdbdbd;

	if (d->pressed == kind) {
		f = darker(f);
		e = darker(e);
	}
	W_PaintCapsule(p, opaque(e), cx, cy, cx, cy, c);
	W_PaintCapsule(p, opaque(f), cx, cy, cx, cy, c - 0.75);
	/* the symbol of the button under the pointer only, each its own */
	if (!d->hover || (d->hoverButton != WMDecoButtonNone && d->hoverButton != kind))
		return;
	switch (kind) {
	case WMDecoButtonClose:
		W_PaintCapsule(p, opaque(ink[kind]), cx - 2.4 * k, cy - 2.4 * k, cx + 2.4 * k, cy + 2.4 * k, 0.65 * k);
		W_PaintCapsule(p, opaque(ink[kind]), cx - 2.4 * k, cy + 2.4 * k, cx + 2.4 * k, cy - 2.4 * k, 0.65 * k);
		break;
	case WMDecoButtonMiniaturize:
		W_PaintCapsule(p, opaque(ink[kind]), cx - 3.2 * k, cy, cx + 3.2 * k, cy, 0.7 * k);
		break;
	default:
		if (d->maximized) {	/* restore: two arrows pointing in */
			W_PaintCapsule(p, opaque(ink[kind]), cx - 3 * k, cy - 0.6 * k, cx - 0.6 * k, cy - 0.6 * k, 0.6 * k);
			W_PaintCapsule(p, opaque(ink[kind]), cx - 0.6 * k, cy - 3 * k, cx - 0.6 * k, cy - 0.6 * k, 0.6 * k);
			W_PaintCapsule(p, opaque(ink[kind]), cx + 0.6 * k, cy + 0.6 * k, cx + 3 * k, cy + 0.6 * k, 0.6 * k);
			W_PaintCapsule(p, opaque(ink[kind]), cx + 0.6 * k, cy + 0.6 * k, cx + 0.6 * k, cy + 3 * k, 0.6 * k);
		} else {
			W_PaintCapsule(p, opaque(ink[kind]), cx - 3.2 * k, cy, cx + 3.2 * k, cy, 0.7 * k);
			W_PaintCapsule(p, opaque(ink[kind]), cx, cy - 3.2 * k, cx, cy + 3.2 * k, 0.7 * k);
		}
		break;
	}
}

/* classic: raised square buttons with black symbols (the text of the palette) */
static void paintWMakerButton(WMScreen *scr, WMPainter *p, int kind, int x, int y, int s, Bool pushed, Bool maximized)
{
	uint32_t black = W_ColorToPixel(scr->text);	/* the ink of the palette: black, white on a dark one */
	/* the symbols scale with the button: 15 pixels is the Window Maker size */
	int in = (s * 4 + 7) / 15, bar = s >= 19 ? 3 : 2;
	double pen = s >= 19 ? 1.1 : 0.9, dd = in + 0.5;

	WMPaintFillRect(p, pushed ? scr->white : scr->control, x, y, (unsigned)s, (unsigned)s);
	WMPaintRelief(p, x, y, (unsigned)s, (unsigned)s, pushed ? WRPushed : WRRaised);
	switch (kind) {
	case WMDecoButtonClose:
		W_PaintCapsule(p, black, x + dd, y + dd, x + s - dd, y + s - dd, pen);
		W_PaintCapsule(p, black, x + dd, y + s - dd, x + s - dd, y + dd, pen);
		break;
	case WMDecoButtonMiniaturize:	/* a bar: minimize */
		WMPaintFillRect(p, scr->text, x + in, y + s - in - bar, (unsigned)(s - 2 * in), (unsigned)bar);
		break;
	default:	/* a square: maximize; two squares: restore */
		if (maximized) {
			int q = (s - 2 * in) * 2 / 3 + 1, o = s - 2 * in - q;

			WMPaintRect(p, scr->text, x + in + o, y + in, (unsigned)q, (unsigned)q);
			WMPaintFillRect(p, pushed ? scr->white : scr->control, x + in, y + in + o, (unsigned)q, (unsigned)q);
			WMPaintRect(p, scr->text, x + in, y + in + o, (unsigned)q, (unsigned)q);
		} else {
			WMPaintRect(p, scr->text, x + in, y + in, (unsigned)(s - 2 * in), (unsigned)(s - 2 * in));
			if (s >= 19)	/* a heavier top edge, as a title bar */
				WMPaintLine(p, scr->text, x + in, y + in + 1, x + s - in - 1, y + in + 1);
		}
		break;
	}
}

/* the close button of the title bars, elsewhere (a torn off menu): the same drawing */
void W_PaintCloseButton(WMScreen *scr, WMPainter *p, int x, int y, int size, Bool pushed)
{
	W_DecoConfig *dc = config(scr);

	if (dc->modern) {
		/* the round close button of the title bars, as on a focused window; its symbol while
		 * pressed (a menu follows no pointer over it); no larger than theirs, centered */
		WMDecoration d;
		double s = WMIN(size, dc->modernSize);

		memset(&d, 0, sizeof(d));
		d.focused = True;
		d.hover = pushed;
		d.hoverButton = WMDecoButtonClose;
		d.pressed = pushed ? WMDecoButtonClose : WMDecoButtonNone;
		paintMacButton(&d, p, WMDecoButtonClose, x + (size - s) / 2, y + (size - s) / 2, s);
		return;
	}
	paintWMakerButton(scr, p, WMDecoButtonClose, x, y, size, pushed, False);
}

/*
 * The selection color of a group of windows (WMDecoration.group): the
 * selection color itself for none, else its strength and lightness at
 * another hue, each group the golden angle (137.5 degrees) further round
 * the circle from the one before (WMDecorationGroupHue), so that any
 * number of groups keep apart, the groups next to each other far apart.
 * A gray or white selection color takes a strength first, for
 * the hues to show. Kept for the next frames: a few at a time.
 */
#define GROUP_COLORS 16

int WMDecorationGroupHue(int group)
{
	return (int)((long long)group * 137508 / 1000 % 360);
}

static WMColor *groupColor(WMScreen *scr, WMColor *base, int group)
{
	static struct {
		RColor base;
		int group;
		WMColor *color;
	} cache[GROUP_COLORS];
	static int next;
	RColor rc, out;
	RHSVColor hsv;
	WMColor *c;
	int i;

	if (base == NULL || group <= 0)
		return base;
	rc = WMGetRColorFromColor(base);
	for (i = 0; i < GROUP_COLORS; i++)
		if (cache[i].color && cache[i].group == group && cache[i].base.red == rc.red &&
		    cache[i].base.green == rc.green && cache[i].base.blue == rc.blue)
			return cache[i].color;
	RRGBtoHSV(&rc, &hsv);
	if (hsv.saturation < 96) {
		hsv.saturation = 160;
		if (hsv.value < 128)
			hsv.value = 200;
	}
	hsv.hue = (unsigned short)((hsv.hue + WMDecorationGroupHue(group)) % 360);
	RHSVtoRGB(&hsv, &out);
	out.alpha = 255;
	c = WMCreateColorWithRColor(scr, &out);
	if (cache[next].color)
		WMReleaseColor(cache[next].color);
	cache[next].base = rc;
	cache[next].group = group;
	cache[next].color = c;
	next = (next + 1) % GROUP_COLORS;
	return c;
}

WMColor *WMDecorationGroupColor(WMScreen *scr, int group)
{
	W_DecoConfig *dc = config(scr);

	return groupColor(scr, scr->themed ? scr->selected : dc->border[2] ? dc->border[2] : scr->white, group);
}

#define SELECTED_WIDTH 3	/* a selected window's outline: seen at a glance among the others */

/*
 * The line around the bars. Under a theme of widget colors none (the theme
 * draws the window; whatever an older style left in FrameBorderColor is not
 * used), the theme's selection color around the selected ones only.
 * Without a theme, Window Maker's FrameBorderColor, FrameFocusedBorderColor
 * and FrameSelectedBorderColor, when the style names them. A selected
 * window's, SELECTED_WIDTH pixels thick along the outer edges of the bar.
 */
static void paintBorder(WMScreen *scr, W_DecoConfig *dc, const WMDecoration *d, WMPainter *p, int h, Bool top)
{
	WMColor *c;
	int width = d->selected ? SELECTED_WIDTH : 1, w = (int)d->width, i;

	if (scr->themed)
		c = d->selected ? groupColor(scr, scr->selected, d->group) : NULL;
	else
		c = d->selected && dc->border[2] ? groupColor(scr, dc->border[2], d->group) : d->focused && dc->border[1] ? dc->border[1] :
			dc->border[0];
	if (scr->look.soft) {
		/*
		 * The soft look: the outer corners of the frame rounded, the top ones
		 * on the title bar, the bottom ones on the resize bar; the border along
		 * them. The shape reaches past the bar on the window's side.
		 * Maximized: square against the screen's edges, no outline but a
		 * selected window's (square, as below).
		 */
		double r, y;

		if (d->maximized && !d->selected)
			return;
		r = WMIN(WMInterfaceCornerRadius(scr, WICWindow), h);
		y = top ? 0 : -2 * r;

		if (!d->maximized) {
			W_ClearRoundCorners(p, 0, y, d->width, h + 2 * r, r);
			if (c)
				W_PaintRoundRectOutline(p, W_ColorToPixel(c), 0, y, d->width, h + 2 * r, r, width);
			return;
		}
	}
	if (c == NULL)
		return;
	if (width == 1) {
		WMPaintRect(p, c, 0, 0, d->width, (unsigned)h);
		return;
	}
	for (i = 0; i < width; i++) {
		WMPaintLine(p, c, i, 0, i, h - 1);
		WMPaintLine(p, c, w - 1 - i, 0, w - 1 - i, h - 1);
		WMPaintLine(p, c, 0, top ? i : h - 1 - i, w - 1, top ? i : h - 1 - i);
	}
	WMPaintLine(p, c, 0, top ? h - 1 : 0, w - 1, top ? h - 1 : 0);
}

/*
 * The sides of the frame along the window: one line of the border color,
 * outside the window. The bars are drawn this much wider on each side and
 * their outer columns are of the same line: one outline from the top of the
 * title bar down to the bottom of the resize bar.
 */
#define SIDE_WIDTH 1

int WMDecorationSideWidth(WMScreen *scr)
{
	(void)scr;
	return SIDE_WIDTH;
}

int WMDecorationSelectedWidth(WMScreen *scr)
{
	(void)scr;
	return SELECTED_WIDTH;
}

/*
 * The color of the outline. Under a theme, its shadow (the dark edge of the
 * reliefs), its selection color around the selected windows; without one,
 * Window Maker's FrameBorderColor, FrameFocusedBorderColor and
 * FrameSelectedBorderColor, black when the style does not name them.
 */
static WMColor *sideColor(WMScreen *scr, const WMDecoration *d)
{
	W_DecoConfig *dc = config(scr);

	if (scr->themed)
		return d->selected ? groupColor(scr, scr->selected, d->group) : scr->darkGray;
	return d->selected && dc->border[2] ? groupColor(scr, dc->border[2], d->group) : d->focused && dc->border[1] ? dc->border[1] :
		dc->border[0] ? dc->border[0] : scr->black;
}

RColor WMDecorationSideColor(WMScreen *scr, const WMDecoration *d)
{
	RColor rc = WMGetRColorFromColor(sideColor(scr, d));

	rc.alpha = 255;
	return rc;
}

/*
 * The relief of a bar, raised. With sides along the window, its top and
 * bottom edges only, its outer columns of the color of the sides under them.
 */
static void paintBarRelief(WMScreen *scr, const WMDecoration *d, WMPainter *p, int h, Bool top)
{
	int w = (int)d->width;
	WMColor *c = sideColor(scr, d);

	if (scr->look.soft) {
		/* the soft look: no edges, a thin line where the bar meets the window; the sides as theirs */
		uint32_t line = W_MixPixels(W_ColorToPixel(scr->gray), W_ColorToPixel(scr->text), 0.25);

		W_PaintBlendRect(p, 0, top ? h - 1 : 0, d->width, 1, line);
		if (d->sides && w >= 2 * SIDE_WIDTH + 2) {
			WMPaintFillRect(p, c, 0, 0, SIDE_WIDTH, (unsigned)h);
			WMPaintFillRect(p, c, w - SIDE_WIDTH, 0, SIDE_WIDTH, (unsigned)h);
		}
		return;
	}
	if (!d->sides || w < 2 * SIDE_WIDTH + 2) {
		WMPaintRelief(p, 0, 0, d->width, (unsigned)h, WRRaised);
		return;
	}
	/* the top and bottom edges only: the face reaches the outline, as the window below it */
	WMPaintLine(p, scr->white, SIDE_WIDTH, 0, w - SIDE_WIDTH - 1, 0);
	WMPaintLine(p, scr->darkGray, SIDE_WIDTH, h - 2, w - SIDE_WIDTH - 1, h - 2);
	WMPaintLine(p, scr->black, SIDE_WIDTH, h - 1, w - SIDE_WIDTH - 1, h - 1);
	WMPaintFillRect(p, c, 0, 0, SIDE_WIDTH, (unsigned)h);
	WMPaintFillRect(p, c, w - SIDE_WIDTH, 0, SIDE_WIDTH, (unsigned)h);
}

void WMPaintDecorationTitle(WMScreen *scr, const WMDecoration *d, uint32_t *pixels, unsigned stride,
			    double scale)
{
	W_DecoConfig *dc = config(scr);
	WMPainter p;
	/* the owner of the focused dialog: PTitleBack, PTitleColor when the style has them */
	Bool owner = !d->focused && d->ownerFocused && W_GetStyleObject("PTitleBack") != NULL;
	WMColor *back = d->focused ? scr->black : scr->gray;
	WMColor *text = owner && dc->titleColor[2] ? dc->titleColor[2] :
		dc->titleColor[d->focused ? 1 : 0] ? dc->titleColor[d->focused ? 1 : 0] :
		(d->focused ? scr->white : scr->black);

	/* a theme of widget colors without a style of title bars: as Waymaker's own themes (Adwaita,
	 * Breeze...), the focused bar a shade apart from the face, the text of the theme on it; the
	 * unfocused one the face, its text dimmed. NeXT's black and gray read badly on a dark face */
	if (scr->themed) {
		if (text == scr->white || text == scr->black)
			text = d->focused ? scr->text : scr->disabledText;
		back = d->focused ? scr->control : scr->gray;
	}
	RImage *texture;
	int th = dc->titleHeight, w = (int)d->width, kind, left, right, tx, tw;
	const char *title = d->title ? d->title : "";
	double x, y, size, gap, pad;

	W_InitPainterForScaledImage(&p, scr, pixels, d->width, (unsigned)th, stride, scale);
	/* the texture of the style (FTitleBack, UTitleBack), else the classic solid ones; raised */
	texture = WMRenderDefaultsTexture(d->focused ? "FTitleBack" : owner ? "PTitleBack" : "UTitleBack", d->width, (unsigned)th);
	if (texture) {
		WMPaintRImage(&p, texture, 0, 0);
	} else {
		WMPaintFillRect(&p, back, 0, 0, d->width, (unsigned)th);
	}
	paintBarRelief(scr, d, &p, th, True);
	buttonMetrics(dc, &size, &gap, &pad);
	for (kind = WMDecoButtonMiniaturize; kind <= WMDecoButtonMaximize; kind++) {
		if (!buttonPosition(dc, d, kind, &x, &y))
			continue;
		if (dc->modern)
			paintMacButton(d, &p, kind, x, y, size);
		else
			paintWMakerButton(scr, &p, kind, (int)x, (int)y, (int)size, d->pressed == kind, d->maximized);
	}
	/* the title centered on the window, kept between the buttons */
	left = shownLeft(dc, d) ? (int)(pad + shownLeft(dc, d) * (size + gap)) : TITLE_EDGE;
	right = w - (shownRight(dc, d) ? (int)(pad + shownRight(dc, d) * (size + gap)) : TITLE_EDGE);
	tw = WMWidthOfString(dc->font, title, -1);
	tx = dc->justify < 0 ? left + TITLE_EDGE : dc->justify > 0 ? right - tw - TITLE_EDGE : (w - tw) / 2;
	if (tx + tw > right)
		tx = right - tw;
	if (tx < left)
		tx = left;
	WMPainterPushClip(&p, left, 0, (unsigned)WMAX(1, right - left), (unsigned)th);
	{
		/* the style's color where it reads on its texture there, else moved until it does */
		WMColor *ink = texture ? WMCreateReadableColor(scr, text, texture, tx, 0, tw, th)
				       : WMCreateReadableColorOn(scr, text, back);

		WMPaintString(&p, dc->font, ink, tx, (th - (int)WMFontHeight(dc->font)) / 2, title, -1);
		WMReleaseColor(ink);
	}
	if (texture)
		RReleaseImage(texture);
	WMPainterPopClip(&p);
	if (d->selected && !scr->themed && dc->border[2] == NULL) {
		/* selected: a white border inside the title bar, as the selected frames of Window Maker (a
		 * group's: of its color) */
		WMColor *in = groupColor(scr, scr->white, d->group);

		WMPaintRect(&p, in, 0, 0, d->width, (unsigned)th);
		WMPaintRect(&p, in, 1, 1, d->width - 2, (unsigned)th - 2);
	}
	paintBorder(scr, dc, d, &p, th, True);
}

void WMPaintDecorationResizeBar(WMScreen *scr, const WMDecoration *d, uint32_t *pixels, unsigned stride,
				double scale)
{
	WMPainter p;
	int rh = RESIZEBAR_HEIGHT, w = (int)d->width;

	W_InitPainterForScaledImage(&p, scr, pixels, d->width, (unsigned)rh, stride, scale);
	{
		RImage *texture = WMRenderDefaultsTexture("ResizebarBack", d->width, (unsigned)rh);

		if (texture) {
			WMPaintRImage(&p, texture, 0, 0);
			RReleaseImage(texture);
		} else {
			WMPaintFillRect(&p, scr->gray, 0, 0, d->width, (unsigned)rh);
		}
	}
	paintBarRelief(scr, d, &p, rh, False);
	if (!scr->look.soft) {
		/* the two grips; the soft look has none */
		WMPaintLine(&p, scr->darkGray, GRIP_WIDTH, 1, GRIP_WIDTH, rh - 2);
		WMPaintLine(&p, scr->white, GRIP_WIDTH + 1, 1, GRIP_WIDTH + 1, rh - 2);
		WMPaintLine(&p, scr->darkGray, w - GRIP_WIDTH - 2, 1, w - GRIP_WIDTH - 2, rh - 2);
		WMPaintLine(&p, scr->white, w - GRIP_WIDTH - 1, 1, w - GRIP_WIDTH - 1, rh - 2);
	}
	paintBorder(scr, config(scr), d, &p, rh, False);
}

/* --- a layout not saved: the preview of an editor ---------------------------- */

typedef struct {
	Bool modern;
	int modernSize;
	int left[3], nLeft, right[3], nRight;
	int justify;
} SavedLayout;

/* the style and the buttons given in place of the configured ones until restoreLayout (NULL: kept) */
static W_DecoConfig *withLayout(WMScreen *scr, const char *style, const char *buttons, int size, SavedLayout *saved)
{
	W_DecoConfig *dc = config(scr);

	saved->modern = dc->modern;
	saved->modernSize = dc->modernSize;
	memcpy(saved->left, dc->left, sizeof(saved->left));
	memcpy(saved->right, dc->right, sizeof(saved->right));
	saved->nLeft = dc->nLeft;
	saved->nRight = dc->nRight;
	saved->justify = dc->justify;
	if (style)
		dc->modern = strcasecmp(style, "modern") == 0;
	if (buttons)
		parseButtonLayout(dc, buttons);
	if (size >= MIN_MODERN_BUTTON && size <= MAX_MODERN_BUTTON)
		dc->modernSize = size;
	return dc;
}

static void restoreLayout(W_DecoConfig *dc, const SavedLayout *saved)
{
	dc->modern = saved->modern;
	dc->modernSize = saved->modernSize;
	memcpy(dc->left, saved->left, sizeof(saved->left));
	memcpy(dc->right, saved->right, sizeof(saved->right));
	dc->nLeft = saved->nLeft;
	dc->nRight = saved->nRight;
	dc->justify = saved->justify;
}

/* a title bar of d->width x WMDecorationTitleHeight() at x, y of a painter, as it would be with that style, those buttons
 * and the title placed so (TitleJustify) */
void WMPaintDecorationTitlePreview(WMScreen *scr, WMPainter *p, int x, int y, const WMDecoration *d, const char *style,
				   const char *buttons, int size, const char *justify)
{
	SavedLayout saved;
	W_DecoConfig *dc = withLayout(scr, style, buttons, size, &saved);

	if (justify)
		dc->justify = justifyOf(justify);
	unsigned w = d->width ? d->width : 1, h = (unsigned)dc->titleHeight;
	/* drawn at the painter's scale (an output scale, a zoom) and copied one to one: sharp */
	double scale = WMPainterDeviceScale(p);
	unsigned dw = W_ScaledLength(w, scale), dh = W_ScaledLength(h, scale);
	uint32_t *pixels = wmalloc(sizeof(uint32_t) * dw * dh);

	WMPaintDecorationTitle(scr, d, pixels, dw, scale);
	WMPaintDeviceARGB(p, pixels, dw, dh, dw, x, y);
	wfree(pixels);
	restoreLayout(dc, &saved);
}

/* the button under a point of such a title bar (WMDecoButton*), WMDecoButtonNone: none */
int WMDecorationButtonAtPreview(WMScreen *scr, const WMDecoration *d, const char *style, const char *buttons,
				int size, double x, double y)
{
	SavedLayout saved;
	W_DecoConfig *dc = withLayout(scr, style, buttons, size, &saved);
	int area = WMDecorationTitleArea(scr, d, x, y);

	restoreLayout(dc, &saved);
	return area == WMDecoAreaMiniaturize ? WMDecoButtonMiniaturize : area == WMDecoAreaClose ? WMDecoButtonClose :
		area == WMDecoAreaMaximize ? WMDecoButtonMaximize : WMDecoButtonNone;
}

/* how large the buttons of a style are, the gap between them, the space at the ends of the bar */
void WMDecorationButtonMetrics(WMScreen *scr, const char *style, int buttonSize, double *size, double *gap, double *pad)
{
	SavedLayout saved;
	W_DecoConfig *dc = withLayout(scr, style, NULL, buttonSize, &saved);

	buttonMetrics(dc, size, gap, pad);
	restoreLayout(dc, &saved);
}

/* the style changed (a theme was loaded): read again at the next paint */
void WMReloadDecorationStyle(WMScreen *scr)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (ud)
		WMSynchronizeUserDefaults(ud);
	W_ReleaseDecorations(scr);
}

/* another font for the title bars (Window Maker's WindowTitleFont); NULL: as configured */
void WMSetDecorationFont(WMScreen *scr, const char *name)
{
	W_DecoConfig *dc = config(scr);
	WMFont *font = name && *name ? WMCreateFont(scr, name) : NULL;
	int min;

	if (font == NULL)
		return;
	WMReleaseFont(dc->font);
	dc->font = font;
	min = (int)WMFontHeight(dc->font) + TITLE_PAD;
	if (dc->titleHeight < min)
		dc->titleHeight = min;
}

/* the title does not fit between the buttons (Window Maker's WindowTitleBalloons shows it whole) */
Bool WMDecorationTitleTruncated(WMScreen *scr, const WMDecoration *d)
{
	W_DecoConfig *dc = config(scr);
	double size, gap, pad;
	int left, right;

	if (d->title == NULL || dc->font == NULL)
		return False;
	buttonMetrics(dc, &size, &gap, &pad);
	left = shownLeft(dc, d) ? (int)(pad + shownLeft(dc, d) * (size + gap)) : TITLE_EDGE;
	right = (int)d->width - (shownRight(dc, d) ? (int)(pad + shownRight(dc, d) * (size + gap)) : TITLE_EDGE);
	return WMWidthOfString(dc->font, d->title, -1) > right - left - 2 * TITLE_EDGE;
}
