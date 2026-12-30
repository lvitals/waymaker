/*
 * vectoricons.c -- system pictures drawn as shapes
 *
 * The color panel's mode buttons, its magnifier and the return arrow of
 * default buttons keep the size of WINGs' pictures (their images stay for
 * dimming and for the code that reads them) but are drawn point by point
 * at the scale of the device, sharp on any screen and at any zoom.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define OUTLINE 0xff3c3c3cu
#define CLEAR 0u

/* the lines of text in the pictures: the palette's text, toward the face of the buttons */
static uint32_t lineColor = 0xff4a4a4au;

typedef struct {
	double r, g, b;
} Rgb;

static uint32_t opaque(Rgb c)
{
	return 0xff000000u | (uint32_t)(W_CLAMP(c.r, 0, 1) * 255 + 0.5) << 16 |
		(uint32_t)(W_CLAMP(c.g, 0, 1) * 255 + 0.5) << 8 | (uint32_t)(W_CLAMP(c.b, 0, 1) * 255 + 0.5);
}

static Rgb rgb(uint32_t px)
{
	Rgb c = { ((px >> 16) & 0xff) / 255.0, ((px >> 8) & 0xff) / 255.0, (px & 0xff) / 255.0 };

	return c;
}

static Rgb mix(Rgb a, Rgb b, double t)
{
	Rgb c;

	t = W_CLAMP(t, 0, 1);
	c.r = a.r + (b.r - a.r) * t;
	c.g = a.g + (b.g - a.g) * t;
	c.b = a.b + (b.b - a.b) * t;
	return c;
}

static Rgb hsv(double h, double s, double v)
{
	double f, p, q, t;
	int i;
	Rgb c;

	h = fmod(h, 1.0) * 6.0;
	if (h < 0)
		h += 6.0;
	i = (int)h;
	f = h - i;
	p = v * (1 - s);
	q = v * (1 - s * f);
	t = v * (1 - s * (1 - f));
	switch (i % 6) {
	case 0: c.r = v; c.g = t; c.b = p; break;
	case 1: c.r = q; c.g = v; c.b = p; break;
	case 2: c.r = p; c.g = v; c.b = t; break;
	case 3: c.r = p; c.g = q; c.b = v; break;
	case 4: c.r = t; c.g = p; c.b = v; break;
	default: c.r = v; c.g = p; c.b = q; break;
	}
	return c;
}

static Bool inside(double u, double v, double x0, double y0, double x1, double y1)
{
	return u >= x0 && u < x1 && v >= y0 && v < y1;
}

/* on the one pixel border of a rectangle the point is inside of */
static Bool onBorder(double u, double v, double x0, double y0, double x1, double y1)
{
	return u < x0 + 1 || u >= x1 - 1 || v < y0 + 1 || v >= y1 - 1;
}

/* a slider's track: a horizontal gradient inside a dark line, its knob at t */
static Bool bar(double u, double v, double y0, double y1, Rgb from, Rgb to, double knob, uint32_t *out)
{
	const double x0 = 2, x1 = 38;
	double kx;

	if (!inside(u, v, x0, y0, x1, y1))
		return False;
	if (onBorder(u, v, x0, y0, x1, y1)) {
		*out = OUTLINE;
		return True;
	}
	if (knob >= 0) {
		kx = x0 + 1 + knob * (x1 - x0 - 5);
		if (u >= kx && u < kx + 3) {
			*out = (u < kx + 1 || u >= kx + 2) ? OUTLINE : 0xffe8e8e8u;
			return True;
		}
	}
	*out = opaque(mix(from, to, (u - x0 - 1) / (x1 - x0 - 2)));
	return True;
}

static const Rgb BLACK = { 0, 0, 0 }, WHITE = { 1, 1, 1 };

static uint32_t shadeWheel(double u, double v, void *data)
{
	double dx = u - 12, dy = v - 12, d = sqrt(dx * dx + dy * dy), r = 11;
	Rgb c;

	(void)data;
	if (d > r)
		return CLEAR;
	c = hsv(atan2(-dy, dx) / (2 * M_PI), d / r, 1.0);
	if (d > r - 1)
		c = mix(c, rgb(OUTLINE), 0.75);
	return opaque(c);
}

static uint32_t shadeGray(double u, double v, void *data)
{
	uint32_t out;
	int i, row;

	(void)data;
	if (bar(u, v, 2, 9, WHITE, BLACK, -1, &out))
		return out;
	for (row = 0; row < 2; row++) {
		double y0 = 12 + row * 6;

		for (i = 0; i < 5; i++) {
			double x0 = 3 + i * 7;

			if (inside(u, v, x0, y0, x0 + 6, y0 + 5)) {
				double g = 1.0 - (row * 5 + i) / 9.0;
				Rgb c = { g, g, g };

				return onBorder(u, v, x0, y0, x0 + 6, y0 + 5) ? OUTLINE : opaque(c);
			}
		}
	}
	return CLEAR;
}

static uint32_t shadeRGB(double u, double v, void *data)
{
	static const Rgb R = { 1, 0, 0 }, G = { 0, 0.8, 0 }, B = { 0, 0, 1 };
	uint32_t out;

	(void)data;
	if (bar(u, v, 2, 8, BLACK, R, 0.8, &out) || bar(u, v, 9, 15, BLACK, G, 0.25, &out) ||
	    bar(u, v, 16, 22, BLACK, B, 0.6, &out))
		return out;
	return CLEAR;
}

static uint32_t shadeCMYK(double u, double v, void *data)
{
	static const Rgb C = { 0, 0.9, 1 }, M = { 1, 0, 0.85 }, Y = { 1, 0.95, 0 };
	uint32_t out;

	(void)data;
	if (bar(u, v, 1, 6, WHITE, C, 0.85, &out) || bar(u, v, 7, 12, WHITE, M, 0.15, &out) ||
	    bar(u, v, 13, 18, WHITE, Y, 0.55, &out) || bar(u, v, 19, 24, WHITE, BLACK, 0.3, &out))
		return out;
	return CLEAR;
}

static uint32_t shadeHSB(double u, double v, void *data)
{
	static const Rgb RED = { 1, 0, 0 };
	uint32_t out;

	(void)data;
	if (inside(u, v, 2, 2, 38, 8)) {
		if (onBorder(u, v, 2, 2, 38, 8))
			return OUTLINE;
		if (u >= 34 && u < 37)
			return (u < 35 || u >= 36) ? OUTLINE : 0xffe8e8e8u;
		return opaque(hsv((u - 3) / 34.0, 1, 1));
	}
	if (bar(u, v, 9, 15, WHITE, RED, 0.45, &out) || bar(u, v, 16, 22, BLACK, RED, 0.7, &out))
		return out;
	return CLEAR;
}

/* a picture of the palette's image: hills under a sky with the sun */
static uint32_t shadePalette(double u, double v, void *data)
{
	static const Rgb SKY0 = { 0.16, 0.36, 0.82 }, SKY1 = { 0.62, 0.82, 1.0 };
	static const Rgb SUN = { 1.0, 0.86, 0.2 }, HILL0 = { 0.36, 0.72, 0.22 }, HILL1 = { 0.12, 0.42, 0.1 };
	static const Rgb FAR = { 0.3, 0.55, 0.4 };
	double sx = u - 30, sy = v - 8;

	(void)data;
	if (!inside(u, v, 2, 2, 38, 22))
		return CLEAR;
	if (onBorder(u, v, 2, 2, 38, 22))
		return OUTLINE;
	if (v > 15 + 2.5 * sin(u * 0.32 + 0.6))
		return opaque(mix(HILL0, HILL1, (v - 13) / 9));
	if (v > 12.5 + 2.0 * sin(u * 0.21 + 2.4))
		return opaque(FAR);
	if (sx * sx + sy * sy < 9)
		return opaque(SUN);
	return opaque(mix(SKY0, SKY1, (v - 3) / 12));
}

/* named colors: a swatch and the name's line on each row */
static uint32_t shadeColorList(double u, double v, void *data)
{
	static const Rgb SW[6] = { { 1, 0, 0 }, { 1, 0.9, 0 }, { 0, 0.75, 0 }, { 0, 0.85, 1 }, { 0, 0, 1 },
				   { 0.9, 0, 0.9 } };
	static const double LEN[6] = { 22, 15, 19, 12, 24, 17 };
	int i;

	(void)data;
	for (i = 0; i < 6; i++) {
		double y0 = 1 + i * 4;

		if (inside(u, v, 3, y0, 11, y0 + 3))
			return onBorder(u, v, 3, y0, 11, y0 + 3) && (v < y0 + 0.5 || v >= y0 + 2.5 || u < 3.5 ||
								      u >= 10.5) ? OUTLINE : opaque(SW[i]);
		if (inside(u, v, 13, y0 + 1, 13 + LEN[i], y0 + 2))
			return lineColor;
	}
	return CLEAR;
}

static double segmentDistance(double u, double v, double x0, double y0, double x1, double y1)
{
	double dx = x1 - x0, dy = y1 - y0, t = ((u - x0) * dx + (v - y0) * dy) / (dx * dx + dy * dy);

	t = W_CLAMP(t, 0, 1);
	dx = u - (x0 + t * dx);
	dy = v - (y0 + t * dy);
	return sqrt(dx * dx + dy * dy);
}

/* a magnifying glass: a dark rim, the lens lit at the top left, the handle */
static uint32_t shadeMagnify(double u, double v, void *data)
{
	static const Rgb RIM0 = { 0.55, 0.55, 0.58 }, RIM1 = { 0.12, 0.12, 0.14 };
	static const Rgb GLASS0 = { 0.86, 0.93, 1.0 }, GLASS1 = { 0.45, 0.62, 0.85 };
	static const Rgb GRIP0 = { 0.66, 0.44, 0.22 }, GRIP1 = { 0.38, 0.22, 0.09 };
	double cx = 16, cy = 13, r = 9.5, dx = u - cx, dy = v - cy, d = sqrt(dx * dx + dy * dy);
	double h;

	(void)data;
	if (d <= r) {
		double lit = (-(dx + dy) / (r * sqrt(2.0)) + 1) / 2;

		if (d > r - 2.2)
			return opaque(mix(RIM1, RIM0, lit));
		if (d > r - 2.9)
			return OUTLINE;
		{
			Rgb c = mix(GLASS1, GLASS0, lit);
			double hx = u - (cx - 3), hy = v - (cy - 3);

			if (hx * hx + hy * hy < 4.5)
				c = mix(c, WHITE, 0.7);
			return opaque(c);
		}
	}
	h = segmentDistance(u, v, cx + 7.4, cy + 7.4, 34, 29);
	if (h <= 2.4)
		return h > 1.6 ? OUTLINE : opaque(mix(GRIP0, GRIP1, (u - v + 10) / 20));
	return CLEAR;
}

/* inside a polygon: its fill, the outline within a pixel of its edges */
static Bool polygon(double u, double v, const double *xy, int n, uint32_t fill, uint32_t *out)
{
	Bool in = False;
	double edge = 1e9;
	int i, j;

	for (i = 0, j = n - 1; i < n; j = i++) {
		double xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];

		if ((yi > v) != (yj > v) && u < xi + (v - yi) * (xj - xi) / (yj - yi))
			in = !in;
		edge = WMIN(edge, segmentDistance(u, v, xi, yi, xj, yj));
	}
	if (!in)
		return False;
	*out = edge < 1.0 ? OUTLINE : fill;
	return True;
}

static Bool box(double u, double v, double x0, double y0, double x1, double y1, uint32_t fill, uint32_t *out)
{
	double xy[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };

	return polygon(u, v, xy, 4, fill, out);
}

static uint32_t vgrad(Rgb top, Rgb bottom, double v, double y0, double y1)
{
	return opaque(mix(top, bottom, (v - y0) / (y1 - y0)));
}

/* a house: the roof, its chimney, walls with windows and the door */
static uint32_t shadeHome(double u, double v, void *data)
{
	static const Rgb ROOF0 = { 0.36, 0.58, 0.88 }, ROOF1 = { 0.16, 0.34, 0.64 };
	static const Rgb WALL0 = { 0.97, 0.92, 0.80 }, WALL1 = { 0.84, 0.76, 0.6 };
	static const double roof[] = { 12, 1.5, 23, 11.5, 1, 11.5 };
	uint32_t out;

	(void)data;
	if (box(u, v, 10, 14.5, 14, 22, vgrad((Rgb){ 0.62, 0.4, 0.2 }, (Rgb){ 0.42, 0.25, 0.1 }, v, 14.5, 22), &out) ||
	    box(u, v, 5, 13.5, 9, 17.5, 0xffbfe3ffu, &out) || box(u, v, 15, 13.5, 19, 17.5, 0xffbfe3ffu, &out) ||
	    box(u, v, 3.5, 11, 20.5, 22, vgrad(WALL0, WALL1, v, 11, 22), &out) ||
	    polygon(u, v, roof, 3, vgrad(ROOF0, ROOF1, v, 1.5, 11.5), &out) ||
	    box(u, v, 16, 2.5, 19, 9, 0xff9a4a3au, &out))
		return out;
	return CLEAR;
}

/* a folder with a green plus: a new folder */
static uint32_t shadeCreateDir(double u, double v, void *data)
{
	static const Rgb F0 = { 0.5, 0.74, 0.97 }, F1 = { 0.22, 0.48, 0.82 };
	static const Rgb G0 = { 0.42, 0.8, 0.3 }, G1 = { 0.18, 0.55, 0.12 };
	static const double tab[] = { 1.5, 4, 9, 4, 11, 6.5, 11, 9, 1.5, 9 };
	double dx = u - 17.5, dy = v - 17, d = sqrt(dx * dx + dy * dy);
	uint32_t out;

	(void)data;
	if (d <= 6) {
		if (d > 5)
			return 0xff2a5a1eu;
		if ((fabs(dx) < 1.1 && fabs(dy) < 3.4) || (fabs(dy) < 1.1 && fabs(dx) < 3.4))
			return 0xffffffffu;
		return vgrad(G0, G1, v, 11, 23);
	}
	if (box(u, v, 1.5, 6.5, 22.5, 20.5, vgrad(F0, F1, v, 6.5, 20.5), &out) ||
	    polygon(u, v, tab, 5, vgrad(F0, F1, v, 4, 9), &out))
		return out;
	return CLEAR;
}

/* a metal trash can: the lid and its handle, the body with its ribs */
static uint32_t shadeTrash(double u, double v, void *data)
{
	static const Rgb M0 = { 0.93, 0.93, 0.95 }, M1 = { 0.55, 0.56, 0.6 };
	static const double body[] = { 5, 7.5, 19, 7.5, 17.5, 22.5, 6.5, 22.5 };
	uint32_t out;

	(void)data;
	if (inside(u, v, 9, 1.5, 15, 5) && !inside(u, v, 10, 2.5, 14, 5))
		return OUTLINE;
	if (box(u, v, 3.5, 4.5, 20.5, 8, vgrad(M0, M1, v, 4.5, 8), &out))
		return out;
	if (polygon(u, v, body, 4, 0, &out)) {
		double light = 1 - fabs(u - 10) / 10;

		if (out == OUTLINE)
			return out;
		if (v > 9.5 && v < 20.5 && (fabs(u - 9) < 0.5 || fabs(u - 12) < 0.5 || fabs(u - 15) < 0.5))
			return 0xff707278u;
		return opaque(mix(M1, M0, light));
	}
	return CLEAR;
}

/* --- check boxes and radio buttons ------------------------------------- */

enum { MARK_NONE, MARK_CHECK, MARK_DASH, MARK_DOT };

typedef struct {
	Bool round;	/* a radio button's circle, else a box */
	int mark;
	double size;
	W_ShaderCache cache;
} Switch;

typedef struct {
	const Switch *look;
	Rgb field0, field1, border, mark;
	Bool soft;	/* the soft look: a rounder box, filled with the accent when chosen */
} SwitchInk;

static double roundBoxDistance(double px, double py, double half, double r)
{
	double qx = fabs(px) - half + r, qy = fabs(py) - half + r;
	double ox = WMAX(qx, 0), oy = WMAX(qy, 0);

	return sqrt(ox * ox + oy * oy) + WMIN(WMAX(qx, qy), 0) - r;
}

/* a field in the document's color inside a line, the mark of the state on it */
static uint32_t shadeSwitch(double u, double v, void *data)
{
	const SwitchInk *ink = data;
	const Switch *look = ink->look;
	double s = look->size, c = s / 2, half = c - 1.5, px = u - c, py = v - c, d;

	d = look->round ? sqrt(px * px + py * py) - half : roundBoxDistance(px, py, half, ink->soft ? 4.0 : 2.5);
	if (d > 0)
		return CLEAR;
	switch (look->mark) {
	case MARK_CHECK:
		if (segmentDistance(u, v, s * 0.27, s * 0.5, s * 0.43, s * 0.68) < 1.35 ||
		    segmentDistance(u, v, s * 0.43, s * 0.68, s * 0.75, s * 0.29) < 1.35)
			return opaque(ink->mark);
		break;
	case MARK_DASH:
		if (segmentDistance(u, v, c - s * 0.22, c, c + s * 0.22, c) < 1.25)
			return opaque(ink->mark);
		break;
	case MARK_DOT:
		if (px * px + py * py < (s * 0.2) * (s * 0.2))
			return opaque(ink->mark);
		break;
	default:
		break;
	}
	if (d > -1.0)
		return opaque(ink->border);
	return opaque(mix(ink->field0, ink->field1, (v - 1.5) / (s - 3)));
}

static void drawSwitch(WMPainter *p, int x, int y, void *data)
{
	Switch *look = data;
	WMScreen *scr = p->screen;
	SwitchInk ink;
	Rgb base = rgb(scr ? W_ColorToPixel(scr->base) : 0xffffffffu);
	Rgb text = rgb(scr ? W_ColorToPixel(scr->text) : 0xff000000u);

	ink.look = look;
	ink.field0 = base;
	ink.field1 = mix(base, text, 0.08);
	ink.border = mix(base, text, 0.6);
	ink.mark = rgb(scr ? W_ColorToPixel(scr->mark) : 0xff000000u);
	ink.soft = scr && scr->look.soft;
	if (ink.soft) {
		ink.border = mix(base, text, 0.35);
		if (look->mark != MARK_NONE) {
			/* chosen: the accent, the mark in the light of the field */
			Rgb accent = rgb(W_ColorToPixel(scr->accent));

			ink.field0 = mix(accent, rgb(0xffffffffu), 0.12);
			ink.field1 = accent;
			ink.border = mix(accent, rgb(0xff000000u), 0.2);
			ink.mark = rgb(0xffffffffu);
		}
	}
	W_PaintCachedShader(p, x, y, (int)look->size, (int)look->size, shadeSwitch, &ink,
			    &look->cache, opaque(base) ^ (opaque(text) * 31u) ^ (opaque(ink.mark) * 1009u) ^
			    (opaque(ink.field1) * 7919u) ^ (ink.soft ? 0x5a5a5a5au : 0u));
}

/* --- the sliding switch -------------------------------------------------- */

#define SLIDE_W 30
#define SLIDE_H 16

typedef struct {
	Bool on, dimmed;
	W_ShaderCache cache;
} Slide;

typedef struct {
	Bool on, soft;	/* soft: a pill and a round knob, else square ones */
	Rgb track0, track1, border, knob0, knob1, knobEdge;
} SlideInk;

/* how far outside (inside: negative) a rectangle of that half size and corner, around 0,0 */
static double roundRectDistance(double px, double py, double halfW, double halfH, double r)
{
	double qx = fabs(px) - halfW + r, qy = fabs(py) - halfH + r;
	double ox = WMAX(qx, 0), oy = WMAX(qy, 0);

	return sqrt(ox * ox + oy * oy) + WMIN(WMAX(qx, qy), 0) - r;
}

/* the track, the knob at its right when on */
static uint32_t shadeSlide(double u, double v, void *data)
{
	const SlideInk *ink = data;
	double px = u - SLIDE_W / 2.0, py = v - SLIDE_H / 2.0, t = (v - 1) / (SLIDE_H - 2);
	double d = roundRectDistance(px, py, 14, 7, ink->soft ? 7 : 2.5), k;

	if (d > 0)
		return CLEAR;
	k = roundRectDistance(px - (ink->on ? 7 : -7), py, 5.5, 5.5, ink->soft ? 5.5 : 1.5);
	if (k <= 0)
		return k > -0.8 ? opaque(ink->knobEdge) : opaque(mix(ink->knob0, ink->knob1, t));
	return d > -1.0 ? opaque(ink->border) : opaque(mix(ink->track0, ink->track1, t));
}

static void drawSlide(WMPainter *p, int x, int y, void *data)
{
	Slide *look = data;
	WMScreen *scr = p->screen;
	SlideInk ink;
	Rgb base = rgb(scr ? W_ColorToPixel(scr->base) : 0xffffffffu);
	Rgb text = rgb(scr ? W_ColorToPixel(scr->text) : 0xff000000u);
	Rgb face = rgb(scr ? W_ColorToPixel(scr->gray) : 0xffaeaaaeu), track;

	ink.on = look->on;
	ink.soft = scr && scr->look.soft;
	if (!look->on)
		track = mix(base, text, 0.25);
	else if (scr && (ink.soft || !WMIsColorEqualToColor(scr->control, scr->gray)))
		track = rgb(W_ColorToPixel(scr->accent));
	else	/* the classic palette has no accent: WINGs' dark gray, as the progress indicator */
		track = mix(face, rgb(scr ? W_ColorToPixel(scr->darkGray) : 0xff515551u), 0.85);
	ink.track0 = look->on ? mix(track, WHITE, 0.12) : mix(track, BLACK, 0.06);
	ink.track1 = track;
	ink.border = look->on ? mix(track, BLACK, 0.2) : mix(base, text, 0.4);
	ink.knob0 = WHITE;
	ink.knob1 = mix(WHITE, BLACK, 0.08);
	ink.knobEdge = mix(track, BLACK, 0.25);
	if (look->dimmed) {
		/* toward the face under it: still on or off, not to be moved */
		ink.track0 = mix(ink.track0, face, 0.6);
		ink.track1 = mix(ink.track1, face, 0.6);
		ink.border = mix(ink.border, face, 0.6);
		ink.knob0 = mix(ink.knob0, face, 0.5);
		ink.knob1 = mix(ink.knob1, face, 0.5);
		ink.knobEdge = mix(ink.knobEdge, face, 0.6);
	}
	W_PaintCachedShader(p, x, y, SLIDE_W, SLIDE_H, shadeSlide, &ink, &look->cache,
			    opaque(ink.track1) ^ (opaque(ink.border) * 31u) ^ (opaque(ink.knob0) * 1009u) ^
			    (ink.soft ? 0x5a5a5a5au : 0u));
}

void W_PaintBranchArrow(WMPainter *p, WMColor *color, int x, int y)
{
	uint32_t c = W_ColorToPixel(color);
	double xy[6] = { x + 1.5, y + 0.5, x + 8.0, y + 4.5, x + 1.5, y + 8.5 };

	W_PaintSmoothPolygon(p, xy, 3, c, c, y, y + 9);
}

typedef struct {
	W_Shader *shade;
	int width, height;
	W_ShaderCache cache;
} Icon;

static void drawIcon(WMPainter *p, int x, int y, void *data)
{
	Icon *icon = data;
	WMScreen *scr = p->screen;

	if (scr)
		lineColor = opaque(mix(rgb(W_ColorToPixel(scr->text)), rgb(W_ColorToPixel(scr->control)), 0.3));

	W_PaintCachedShader(p, x, y, icon->width, icon->height, icon->shade, NULL, &icon->cache, lineColor);
}

/* the return key's arrow, solid in the color of the text */
static void drawReturnArrow(WMPainter *p, int x, int y, void *data)
{
	WMScreen *scr = data;
	uint32_t color = W_ColorToPixel(scr->text);
	static const double shape[] = {
		12.5, 0.5, 15.5, 0.5, 15.5, 7.0, 6.5, 7.0, 6.5, 9.5, 1.0, 5.5, 6.5, 1.5, 6.5, 4.0, 12.5, 4.0
	};
	double xy[sizeof(shape) / sizeof(shape[0])];
	size_t i;

	for (i = 0; i < sizeof(shape) / sizeof(shape[0]); i += 2) {
		xy[i] = x + shape[i];
		xy[i + 1] = y + shape[i + 1];
	}
	W_PaintSmoothPolygon(p, xy, (int)(sizeof(xy) / sizeof(xy[0]) / 2), color, color, y, y + 10);
}

static void setDraw(WMPixmap *pix, void (*draw)(WMPainter *, int, int, void *), void *data)
{
	if (pix == NULL)
		return;
	pix->draw = draw;
	pix->drawData = data;
}

void W_InstallVectorIcons(WMScreen *scr)
{
	static Icon wheel = { .shade = shadeWheel, .width = 24, .height = 24 }, gray = { .shade = shadeGray, .width = 40, .height = 24 }, rgbI = { .shade = shadeRGB, .width = 40, .height = 24 };
	static Icon cmyk = { .shade = shadeCMYK, .width = 40, .height = 24 }, hsb = { .shade = shadeHSB, .width = 40, .height = 24 };
	static Icon palette = { .shade = shadePalette, .width = 40, .height = 24 }, list = { .shade = shadeColorList, .width = 40, .height = 24 };
	static Icon magnify = { .shade = shadeMagnify, .width = 40, .height = 32 };
	static Icon home = { .shade = shadeHome, .width = 24, .height = 24 }, createDir = { .shade = shadeCreateDir, .width = 24, .height = 24 }, trash = { .shade = shadeTrash, .width = 24, .height = 24 };

	setDraw(scr->wheelIcon, drawIcon, &wheel);
	setDraw(scr->grayIcon, drawIcon, &gray);
	setDraw(scr->rgbIcon, drawIcon, &rgbI);
	setDraw(scr->cmykIcon, drawIcon, &cmyk);
	setDraw(scr->hsbIcon, drawIcon, &hsb);
	setDraw(scr->customPaletteIcon, drawIcon, &palette);
	setDraw(scr->colorListIcon, drawIcon, &list);
	setDraw(scr->magnifyIcon, drawIcon, &magnify);
	setDraw(scr->homeIcon, drawIcon, &home);
	setDraw(scr->altHomeIcon, drawIcon, &home);
	setDraw(scr->createDirIcon, drawIcon, &createDir);
	setDraw(scr->altCreateDirIcon, drawIcon, &createDir);
	setDraw(scr->trashcanIcon, drawIcon, &trash);
	setDraw(scr->altTrashcanIcon, drawIcon, &trash);
	static Switch checkOff = { .round = False, .mark = MARK_NONE, .size = 16 }, checkOn = { .round = False, .mark = MARK_CHECK, .size = 16 };
	static Switch radioOff = { .round = True, .mark = MARK_NONE, .size = 15 }, radioOn = { .round = True, .mark = MARK_DOT, .size = 15 };
	static Switch triOff = { .round = False, .mark = MARK_NONE, .size = 15 }, triOn = { .round = False, .mark = MARK_CHECK, .size = 15 }, triMixed = { .round = False, .mark = MARK_DASH, .size = 15 };

	setDraw(scr->sysImages[W_SYSIMG_CHECK_OFF], drawSwitch, &checkOff);
	setDraw(scr->sysImages[W_SYSIMG_CHECK_ON], drawSwitch, &checkOn);
	setDraw(scr->sysImages[W_SYSIMG_RADIO_OFF], drawSwitch, &radioOff);
	setDraw(scr->sysImages[W_SYSIMG_RADIO_ON], drawSwitch, &radioOn);
	setDraw(scr->sysImages[W_SYSIMG_TRISTATE_OFF], drawSwitch, &triOff);
	setDraw(scr->sysImages[W_SYSIMG_TRISTATE_ON], drawSwitch, &triOn);
	setDraw(scr->sysImages[W_SYSIMG_TRISTATE_TRI], drawSwitch, &triMixed);
	static Slide slideOff = { .on = False }, slideOn = { .on = True };
	static Slide slideOffDim = { .on = False, .dimmed = True }, slideOnDim = { .on = True, .dimmed = True };

	setDraw(scr->sysImages[W_SYSIMG_SLIDE_OFF], drawSlide, &slideOff);
	setDraw(scr->sysImages[W_SYSIMG_SLIDE_ON], drawSlide, &slideOn);
	setDraw(scr->sysImages[W_SYSIMG_SLIDE_OFF_DIM], drawSlide, &slideOffDim);
	setDraw(scr->sysImages[W_SYSIMG_SLIDE_ON_DIM], drawSlide, &slideOnDim);
	setDraw(scr->sysImages[W_SYSIMG_BUTTON_ARROW], drawReturnArrow, scr);
	setDraw(scr->sysImages[W_SYSIMG_BUTTON_ARROW_PUSHED], drawReturnArrow, scr);
}
