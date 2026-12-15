/*
 * wosd.c -- the on-screen display of a level (volume, brightness)
 *
 * A capsule with the symbol of what changed, a bar of the level and its
 * percentage, drawn by the caller (a compositor) into a clear area. It
 * wears the style of the menu titles, as the theme gives them:
 *
 *   MenuTitleBack   the texture of the capsule (solid, gradient, image...)
 *   MenuTitleColor  the symbol, the bar and the number; the track of the
 *                   bar and the outline the same, faint
 *
 * Without a style, the menu titles' own look: black with white on the
 * classic palette, the face of the controls and the text of the palette
 * on a themed one. Muted, the symbol, the bar and the number are dimmed.
 * The countdown (a screenshot taken in a few seconds) is the same capsule
 * with a text and the seconds left in large digits.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MIN_HEIGHT 52
#define ICON 24	/* the box of the symbol */
#define PAD 18
#define BAR 170	/* the length of the bar */
#define MUTED 0.55f	/* the opacity of what is dimmed */
#define FAINT 70	/* the alpha of the track and the outline */
#define PAD_Y 14	/* above and under the line of text */
#define ICON_GAP 14	/* between the symbol and the bar */
#define NUMBER_GAP 12	/* between the bar and the number */
#define BAR_RADIUS 3	/* the bar: a capsule this thick each side of its line */
#define FALLBACK_NUMBER_W 24	/* with no font: the room of "100" */
#define FALLBACK_FONT_H 14
#define PI 3.14159265358979323846

static unsigned numberWidth(WMFont *font)
{
	return font ? (unsigned)WMWidthOfString(font, "100", 3) : FALLBACK_NUMBER_W;
}

WMSize WMOSDSize(WMScreen *scr, WMFont *font)
{
	WMSize s;
	unsigned fh = font ? WMFontHeight(font) : FALLBACK_FONT_H;

	(void)scr;
	s.height = WMAX(MIN_HEIGHT, fh + 2 * PAD_Y);
	s.width = PAD + ICON + ICON_GAP + BAR + NUMBER_GAP + numberWidth(font) + PAD;
	return s;
}

/* how much of the device pixel at x, y the capsule from x0 to x1 on the row cy covers */
static double capsuleCover(double x, double y, double x0, double x1, double cy, double r)
{
	double nx = x < x0 ? x0 : x > x1 ? x1 : x, dx = x - nx, dy = y - cy;
	double c = r + 0.5 - sqrt(dx * dx + dy * dy);

	return c <= 0 ? 0 : c >= 1 ? 1 : c;
}

static uint32_t addPixels(uint32_t a, uint32_t b)
{
	uint32_t out = 0;
	int shift;

	for (shift = 0; shift < 32; shift += 8) {
		unsigned c = ((a >> shift) & 0xff) + ((b >> shift) & 0xff);

		out |= (uint32_t)(c > 255 ? 255 : c) << shift;
	}
	return out;
}

static uint32_t scaled(uint32_t px, double f)
{
	unsigned k = (unsigned)(f * 255 + 0.5);

	return ((((px >> 24) & 0xff) * k + 127) / 255) << 24 | ((((px >> 16) & 0xff) * k + 127) / 255) << 16 |
	       ((((px >> 8) & 0xff) * k + 127) / 255) << 8 | (((px & 0xff) * k + 127) / 255);
}

/*
 * What was painted in the rectangle cut to the capsule, and its outline
 * around it: per device pixel, so the edges stay smooth at any scale.
 */
static void cutToCapsule(WMPainter *p, int width, int height, uint32_t outline)
{
	double s = p->scale, r = height / 2.0;
	double x0 = (p->ox + r) * s, x1 = (p->ox + width - r) * s, cy = (p->oy + r) * s;
	double inner = (r - 1.5) * s, outer = (r - 0.5) * s;
	int dx0 = W_PainterDevice(p, p->ox), dy0 = W_PainterDevice(p, p->oy);
	int dx1 = W_PainterDevice(p, p->ox + width), dy1 = W_PainterDevice(p, p->oy + height), x, y;
	uint32_t ring = scaled(outline, p->opacity / 255.0);

	if (p->devWidth && dx1 > (int)p->devWidth)
		dx1 = (int)p->devWidth;
	if (p->devHeight && dy1 > (int)p->devHeight)
		dy1 = (int)p->devHeight;
	for (y = dy0 < 0 ? 0 : dy0; y < dy1; y++)
		for (x = dx0 < 0 ? 0 : dx0; x < dx1; x++) {
			uint32_t *d = p->pixels + (size_t)y * p->stride + (size_t)x;
			double in = capsuleCover(x + 0.5, y + 0.5, x0, x1, cy, inner);
			double out = capsuleCover(x + 0.5, y + 0.5, x0, x1, cy, outer);

			*d = addPixels(scaled(*d, in), scaled(ring, out > in ? out - in : 0));
		}
}

/* an arc of radius r around cx, cy from angle a0 to a1 (radians, 0 to the right, down positive) */
static void arc(WMPainter *p, WMColor *ink, double cx, double cy, double r, double a0, double a1, double pen)
{
	int i, n = 10;

	for (i = 0; i < n; i++) {
		double t0 = a0 + (a1 - a0) * i / n, t1 = a0 + (a1 - a0) * (i + 1) / n;

		WMPaintCapsule(p, ink, cx + r * cos(t0), cy + r * sin(t0), cx + r * cos(t1), cy + r * sin(t1), pen);
	}
}

/* a loudspeaker: the box and the cone opening to the right */
static void speaker(WMPainter *p, WMColor *ink, int x, int y)
{
	int row;

	WMPaintFillRect(p, ink, x + 2, y + 9, 5, 6);
	for (row = 4; row <= 20; row++) {
		/* the cone: from the box (rows 9 to 15) out to rows 4 to 20 at x + 11 */
		double in = row < 9 ? (9 - row) / 5.0 : row > 15 ? (row - 15) / 5.0 : 0;
		int left = x + 7 + (int)(in * 4 + 0.5);

		WMPaintFillRect(p, ink, left, y + row, (unsigned)(x + 11 - left), 1);
	}
	WMPaintCapsule(p, ink, x + 7, y + 9, x + 11, y + 4.5, 0.5);
	WMPaintCapsule(p, ink, x + 7, y + 15, x + 11, y + 19.5, 0.5);
}

/* the symbol of what changed in a box of ICON at x, y */
static void symbol(WMPainter *p, WMColor *ink, WMOSDKind kind, int percent, Bool muted, int x, int y)
{
	double cx = x + ICON / 2.0, cy = y + ICON / 2.0;
	int i;

	switch (kind) {
	case WMOSDVolume:
		speaker(p, ink, x, y);
		if (muted) {
			WMPaintCapsule(p, ink, x + 15, y + 9, x + 21, y + 15, 1.0);
			WMPaintCapsule(p, ink, x + 15, y + 15, x + 21, y + 9, 1.0);
			break;
		}
		/* a wave for each third of the volume */
		for (i = 0; i < 3; i++)
			if (percent > i * 34 || (i == 0 && percent > 0))
				arc(p, ink, x + 11, cy, 4.5 + i * 3.6, -0.85, 0.85, 0.9);
		break;
	case WMOSDMicrophone:
		WMPaintCapsule(p, ink, cx, y + 5, cx, y + 11, 3.2);
		arc(p, ink, cx, y + 11, 6, 0, PI, 0.9);
		WMPaintCapsule(p, ink, cx, y + 17, cx, y + 20.5, 0.9);
		WMPaintCapsule(p, ink, cx - 3.5, y + 20.5, cx + 3.5, y + 20.5, 0.9);
		if (muted)
			WMPaintCapsule(p, ink, x + 4, y + 3, x + 20, y + 21, 1.0);
		break;
	case WMOSDBrightness:
		/* a sun: the disc and eight rays */
		WMPaintCapsule(p, ink, cx, cy, cx, cy, 4.2);
		for (i = 0; i < 8; i++) {
			double a = i * PI / 4;

			WMPaintCapsule(p, ink, cx + 7 * cos(a), cy + 7 * sin(a), cx + 9.6 * cos(a), cy + 9.6 * sin(a), 0.9);
		}
		break;
	case WMOSDKeyboardLight:
		/* a keyboard, light going up from it */
		WMPaintRect(p, ink, x + 2, y + 13, 20, 9);
		WMPaintRect(p, ink, x + 3, y + 14, 18, 7);
		WMPaintFillRect(p, ink, x + 7, y + 18, 10, 2);
		for (i = 0; i < 3; i++) {
			double a = -PI / 2 + (i - 1) * PI / 4;

			WMPaintCapsule(p, ink, cx + 4 * cos(a), y + 11 + 4 * sin(a), cx + 8.5 * cos(a), y + 11 + 8.5 * sin(a),
				       0.9);
		}
		break;
	}
}

static WMColor *faint(WMScreen *scr, WMColor *color)
{
	return WMCreateRGBAColor(scr, WMRedComponentOfColor(color), WMGreenComponentOfColor(color),
				 WMBlueComponentOfColor(color), FAINT * 257, True);
}

/* the style's ink where it reads on its texture, else moved until it does; its track after it */
static void readable(WMScreen *scr, WMColor **ink, WMColor **track, RImage *texture, int width, int height)
{
	WMColor *c = WMCreateReadableColor(scr, *ink, texture, 0, 0, width, height);

	WMReleaseColor(*ink);
	*ink = c;
	WMReleaseColor(*track);
	*track = faint(scr, c);
}

/*
 * The back of an on-screen display (the texture taken, released): the menu
 * title's, its ink where it reads on it; in the soft look the panels'
 * colors, the text on the base
 */
static void paintBack(WMPainter *p, WMScreen *scr, WMColor **ink, WMColor **track, RImage *texture, int width,
		      int height)
{
	if (scr->look.soft) {
		WMReleaseColor(*ink);
		WMReleaseColor(*track);
		*ink = WMRetainColor(scr->text);
		*track = faint(scr, *ink);
		WMPaintFillRect(p, scr->base, 0, 0, (unsigned)width, (unsigned)height);
	} else if (texture) {
		WMPaintRImage(p, texture, 0, 0);
		readable(scr, ink, track, texture, width, height);
	} else {
		WMPaintFillRect(p, scr->themed ? scr->control : scr->black, 0, 0, (unsigned)width, (unsigned)height);
	}
	if (texture)
		RReleaseImage(texture);
}

void WMPaintOSD(WMPainter *p, WMScreen *scr, WMFont *font, WMOSDKind kind, int percent, Bool muted, int width,
		int height)
{
	Bool th = scr->themed;
	WMColor *ink = WMCreateDefaultsColor(scr, "MenuTitleColor", th ? scr->text : scr->white);
	WMColor *track = faint(scr, ink);
	RImage *texture = WMRenderDefaultsTexture("MenuTitleBack", (unsigned)width, (unsigned)height);
	float opacity = WMPainterGetOpacity(p);
	int bar0 = PAD + ICON + ICON_GAP, bar1 = width - PAD - (int)numberWidth(font) - NUMBER_GAP;
	char num[8];

	percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
	paintBack(p, scr, &ink, &track, texture, width, height);
	cutToCapsule(p, width, height, W_ColorToPixel(track));

	WMPaintCapsule(p, track, bar0, height / 2.0, bar1, height / 2.0, BAR_RADIUS);
	if (muted)
		WMPainterSetOpacity(p, opacity * MUTED);
	symbol(p, ink, kind, percent, muted, PAD, (height - ICON) / 2);
	if (percent > 0)
		WMPaintCapsule(p, scr->look.soft ? scr->accent : ink, bar0, height / 2.0,
			       bar0 + (bar1 - bar0) * percent / 100.0, height / 2.0, BAR_RADIUS);	/* soft: the level in the accent */
	if (font) {
		snprintf(num, sizeof(num), "%d", percent);
		WMPaintString(p, font, ink, width - PAD - WMWidthOfString(font, num, (int)strlen(num)),
			      (height - (int)WMFontHeight(font)) / 2, num, -1);
	}
	WMPainterSetOpacity(p, opacity);
	WMReleaseColor(track);
	WMReleaseColor(ink);
}

WMSize WMOSDCountdownSize(WMScreen *scr, WMFont *font, WMFont *digits, const char *text)
{
	WMSize s;
	unsigned th = font ? WMFontHeight(font) : FALLBACK_FONT_H, dh = digits ? WMFontHeight(digits) : th;
	int tw = font && text ? WMWidthOfString(font, text, (int)strlen(text)) : 0;
	int dw = digits ? WMWidthOfString(digits, "00", 2) : FALLBACK_NUMBER_W;

	(void)scr;
	s.height = WMAX(MIN_HEIGHT, WMAX(th, dh) + 2 * PAD_Y);
	s.width = (unsigned)(PAD + s.height / 2 + tw + (tw ? NUMBER_GAP : 0) + dw + s.height / 2 + PAD);
	return s;
}

void WMPaintOSDCountdown(WMPainter *p, WMScreen *scr, WMFont *font, WMFont *digits, const char *text, int number,
			 int width, int height)
{
	Bool th = scr->themed;
	WMColor *ink = WMCreateDefaultsColor(scr, "MenuTitleColor", th ? scr->text : scr->white);
	WMColor *track = faint(scr, ink);
	RImage *texture = WMRenderDefaultsTexture("MenuTitleBack", (unsigned)width, (unsigned)height);
	int x = PAD + height / 2;
	char num[16];

	paintBack(p, scr, &ink, &track, texture, width, height);
	cutToCapsule(p, width, height, W_ColorToPixel(track));
	if (font && text && *text) {
		WMPaintString(p, font, ink, x, (height - (int)WMFontHeight(font)) / 2, text, -1);
		x += WMWidthOfString(font, text, (int)strlen(text)) + NUMBER_GAP;
	}
	if (digits) {
		snprintf(num, sizeof(num), "%d", number);
		WMPaintString(p, digits, ink, width - PAD - height / 2 - WMWidthOfString(digits, num, (int)strlen(num)),
			      (height - (int)WMFontHeight(digits)) / 2, num, -1);
	}
	WMReleaseColor(track);
	WMReleaseColor(ink);
}
