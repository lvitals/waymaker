/*
 * docktile.c -- the look of Window Maker's docks (WDock.h)
 *
 * The tiles of the Dock and of the appicons (Window Maker's wIconPaint with
 * IconBack, make3Dots and draw_dot of screen.c), the Clip (wClipIconPaint,
 * wClipMakeTile, paintClipButtons of dock.c), and the pictures they show.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WDock.h>
#include <WINGs/WUtil.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <strings.h>

#include "WINGsP.h"

/* the GNUstep logo of Window Maker's main tile, when no icon theme has "waymaker" */
#include "../examples/logo.xpm"

static WMColor *rgba(WMScreen *scr, int r, int g, int b, int a)
{
	return WMCreateRGBAColor(scr, (unsigned short)(r * 257), (unsigned short)(g * 257), (unsigned short)(b * 257),
				 (unsigned short)(a * 257), True);
}

int WMDockIconSize(int tileSize)
{
	return tileSize * 3 / 4;
}

/* --- the tones of a tile ------------------------------------------------------- */

/*
 * Window Maker's white and black edges and dots on its own back (the
 * palette of the widgets, classic or themed, is for the widgets: on a flat
 * IconBack of a theme its edges would not show). With a themed palette the
 * edges come from the tile's own color instead, light and dark enough to be
 * seen on it, light or dark.
 */
typedef struct {
	WMColor *shadow, *dark, *face, *light, *mark;
	WMColor *dotDark, *dotLight;	/* Window Maker's dots, in tones that show on the tile */
	WMColor *rim;	/* on a light tile, a line all around it: its white edge would not show on a light window */
} Tones;

static WMColor *tone(WMScreen *scr, RColor c, RColor toward, float t)
{
	return WMCreateRGBColor(scr, (unsigned short)((c.red + (toward.red - c.red) * t) * 257),
				(unsigned short)((c.green + (toward.green - c.green) * t) * 257),
				(unsigned short)((c.blue + (toward.blue - c.blue) * t) * 257), True);
}

static void tones_of(WMScreen *scr, RImage *back, Tones *k)
{
	const RColor W = { 255, 255, 255, 255 }, B = { 0, 0, 0, 255 };
	/* NeXT's gray: no theme (a light theme has white edges too, its face is not this gray) */
	WMColor *face = WMGrayColor(scr);
	Bool classic = WMRedComponentOfColor(face) >> 8 == 0xae && WMGreenComponentOfColor(face) >> 8 == 0xaa &&
		WMBlueComponentOfColor(face) >> 8 == 0xae;
	unsigned long r = 0, g = 0, b = 0, n = 0;
	RColor c;
	Bool darkBack;
	int i, bpp;

	WMReleaseColor(face);
	if (classic || back == NULL) {
		k->shadow = WMBlackColor(scr);
		k->dark = WMDarkGrayColor(scr);
		k->face = WMGrayColor(scr);
		k->light = WMWhiteColor(scr);
		k->mark = WMWhiteColor(scr);
		k->dotDark = WMBlackColor(scr);
		k->dotLight = WMWhiteColor(scr);
		k->rim = NULL;
		return;
	}
	/* the mean color of the back */
	bpp = back->format == RRGBAFormat ? 4 : 3;
	for (i = 0; i < back->width * back->height; i += 7, n++) {
		r += back->data[i * bpp];
		g += back->data[i * bpp + 1];
		b += back->data[i * bpp + 2];
	}
	c.red = (unsigned char)(r / n);
	c.green = (unsigned char)(g / n);
	c.blue = (unsigned char)(b / n);
	c.alpha = 255;
	darkBack = c.red * 299 + c.green * 587 + c.blue * 114 < 128 * 1000;
	/* the dots, Window Maker's shape in two tones: light grays on a dark tile, dark grays on a light one */
	k->dotDark = darkBack ? tone(scr, c, W, 0.75f) : tone(scr, c, B, 0.7f);
	k->dotLight = darkBack ? tone(scr, c, W, 0.5f) : tone(scr, c, B, 0.45f);
	/* Window Maker's raised edges, as far apart as its white and black: a light gray edge and a
	 * near black shadow on a dark tile, a white edge and dark grays on a light one */
	k->light = tone(scr, c, W, darkBack ? 0.55f : 1.0f);
	k->face = tone(scr, c, W, 0.0f);
	k->dark = tone(scr, c, B, darkBack ? 0.45f : 0.4f);
	k->shadow = tone(scr, c, B, darkBack ? 0.8f : 0.7f);
	/* the running mark: what stands out most on the back */
	k->mark = darkBack ? tone(scr, c, W, 0.75f) : tone(scr, c, B, 0.6f);
	/* the edge of a light tile against a light window or another tile, as a dark tile's shadow is */
	k->rim = darkBack ? NULL : tone(scr, c, B, 0.45f);
}

static void tones_release(Tones *k)
{
	WMReleaseColor(k->shadow);
	WMReleaseColor(k->dark);
	WMReleaseColor(k->face);
	WMReleaseColor(k->light);
	WMReleaseColor(k->mark);
	WMReleaseColor(k->dotDark);
	WMReleaseColor(k->dotLight);
	if (k->rim)
		WMReleaseColor(k->rim);
}

/*
 * Window Maker's dots (make3Dots and draw_dot in screen.c): each 3 x 2
 * pixels, dark at the top left and light at the bottom right, at x 4, 9
 * and 14, 6 pixels above the bottom; three for a docked application that
 * does not run, the first one alone (as its HIDDENDOT) for one that runs.
 */
/*
 * a round dot, its edge smoothed: each pixel as much of it as the disc covers (5x5 samples);
 * nothing at or under the line `below` (the tile's relief)
 */
static void paint_disc(WMPainter *p, WMColor *c, double cx, double cy, double r, int below)
{
	int x, y, sx, sy;

	for (y = (int)floor(cy - r); y <= (int)ceil(cy + r) && y < below; y++)
		for (x = (int)floor(cx - r); x <= (int)ceil(cx + r); x++) {
			int in = 0;

			for (sy = 0; sy < 5; sy++)
				for (sx = 0; sx < 5; sx++) {
					double dx = x + (sx + 0.5) / 5 - cx, dy = y + (sy + 0.5) / 5 - cy;

					in += dx * dx + dy * dy <= r * r;
				}
			if (in == 0)
				continue;
			WMPainterSetOpacity(p, (float)in / 25.0f);
			WMPaintFillRect(p, c, x, y, 1, 1);
		}
	WMPainterSetOpacity(p, 1.0f);
}

/*
 * Window Maker's dots at the bottom left of a docked tile, round: three
 * when its application does not run, one when it runs; engraved (a light
 * edge under and right of each), or lit in the accent color.
 */
/*
 * The soft look: the radius of a tile's outer corners (WMTileRound*), the
 * same at every corner; 0 in the classic look
 */
static double corner_radius(WMScreen *scr, int size)
{
	return scr->look.soft ? WMInterfaceCornerRadius(scr, WICControl) * size / 64.0 : 0;
}

/*
 * The soft look: how far the dots go up so that a rounded corner beside them
 * keeps two pixels and a half off them and their engraving; the same on
 * every tile, so they stay in line (at most 3 / 64 of the tile: a pixel
 * still between them and the icon above)
 */
static double dots_lift(WMScreen *scr, int size)
{
	double m = size / 64.0, cr = corner_radius(scr, size), rd = 1.5 * m, lift;

	for (lift = 0; cr > 0 && lift < 3 * m; lift += 0.25) {
		double y = size - 4.5 * m - lift, x = 5.5 * m;
		int e;
		Bool clear = True;

		for (e = 0; e < 2; e++) {	/* the dot, then its engraving a little right and down */
			double dx = x + 0.6 * m * e, dy = y + 0.6 * m * e;

			if (dx - rd >= cr || dy + rd <= size - cr)
				continue;	/* past the corner's square */
			if (hypot(cr - dx, size - cr - dy) + rd + 2.5 > cr)
				clear = False;
		}
		if (clear)
			return lift;
	}
	return cr > 0 ? 3 * m : 0;
}

#define PRESS_SHIFT 1	/* pressed: the icon and its marks a pixel down and right, sunk in as Window Maker's */

/* shift: pressed, the dots go down and right with the icon (PRESS_SHIFT); their engraving kept off the
 * tile's 2 pixel relief under them, which does not move */
static void paint_dots(WMPainter *p, int size, int count, const Tones *k, WMColor *accent, int shift)
{
	double m = size / 64.0, r = 1.5 * m, y = size - 4.5 * m + shift;	/* in the strip under the icon, clear of it */
	int i;

	y -= dots_lift(p->screen, size);	/* the soft look: off a rounded corner */
	for (i = 0; i < count; i++) {
		double x = (5.5 + 5.0 * i) * m + shift;

		if (accent) {
			paint_disc(p, accent, x, y, r + 0.3 * m, size - 2);
			continue;
		}
		paint_disc(p, k->dotLight, x + 0.6 * m, y + 0.6 * m, r, size - 2);
		paint_disc(p, k->dotDark, x, y, r, size - 2);
	}
}

/* --- the outline of an icon ------------------------------------------------------- */

/*
 * The icon's alpha spread by a pixel (the diagonals a little less: a
 * rounder line), less the icon itself, in black at OUTLINE_ALPHA. Wide, a
 * second, fainter pixel around the first: a large icon, its edges soft,
 * still stands out of a light background.
 */
#define OUTLINE_ALPHA 0.45f
#define OUTLINE_CACHE 256	/* the outlines of icons kept (W_PaintIconOverBack) */

/* how much of a neighbor's alpha reaches a pixel, by their distance (dx, dy) */
static int outlineWeight(int dx, int dy)
{
	int d = dx * dx + dy * dy;

	return d == 0 || d == 1 ? 256 : d == 2 ? 171 : d == 4 ? 96 : d == 5 ? 80 : d == 8 ? 40 : 0;
}

static void paintOutline(WMScreen *scr, uint32_t *pixels, int width, int height, size_t stride, WMPixmap *icon,
			 int x, int y, float alpha, int radius)
{
	WMSize s = WMGetPixmapSize(icon);
	int w = (int)s.width + 2 * radius, h = (int)s.height + 2 * radius, i, j, di, dj;
	uint32_t *shape = calloc((size_t)w * (size_t)h, 4);
	WMPainter *p;

	if (shape == NULL)
		return;
	if (alpha > 1.0f)
		alpha = 1.0f;
	p = WMCreateImagePainter(scr, shape, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	if (p == NULL) {
		free(shape);
		return;
	}
	W_PaintBarePixmap(p, icon, radius, radius);
	WMDestroyPainter(p);
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++) {
			int tx = x - radius + i, ty = y - radius + j, a = (int)(shape[j * w + i] >> 24), spread = 0, k;
			uint32_t *d, c;
			float cover;

			if (tx < 0 || ty < 0 || tx >= width || ty >= height)
				continue;
			for (dj = -radius; dj <= radius; dj++)
				for (di = -radius; di <= radius; di++) {
					int ni = i + di, nj = j + dj, na;

					if (ni < 0 || nj < 0 || ni >= w || nj >= h)
						continue;
					na = (int)(shape[nj * w + ni] >> 24) * outlineWeight(di, dj) / 256;
					if (na > spread)
						spread = na;
				}
			if (spread <= a)
				continue;
			cover = (float)(spread - a) / 255.0f * alpha;
			/* black over the picture, premultiplied: the colors scaled down, the alpha up */
			d = (uint32_t *)((unsigned char *)pixels + (size_t)ty * stride) + tx;
			c = 0;
			for (k = 0; k < 32; k += 8) {
				float ch = (float)((*d >> k) & 0xff);

				ch = k == 24 ? ch + (255.0f - ch) * cover : ch * (1.0f - cover);
				c |= (uint32_t)(ch + 0.5f) << k;
			}
			*d = c;
		}
	free(shape);
}

void WMPaintIconOutline(WMScreen *scr, uint32_t *pixels, int width, int height, size_t stride, WMPixmap *icon,
			int x, int y, float opacity)
{
	paintOutline(scr, pixels, width, height, stride, icon, x, y, OUTLINE_ALPHA * opacity, 1);
}

/*
 * The outlines made, kept: a folder of a thousand files paints the same
 * few icons again at every scroll. By the icon (kept while its outline
 * is) and the strength; all let go of when there are too many.
 */
typedef struct {
	WMPixmap *icon;
	float strength;
	int w, h;
	uint32_t *pixels;
} Outline;

static Outline *outlines;
static int outlineCount;

static uint32_t *cachedOutline(WMScreen *scr, WMPixmap *icon, int w, int h, int r, float strength)
{
	int i;
	Outline *o;

	for (i = 0; i < outlineCount; i++)
		if (outlines[i].icon == icon && outlines[i].strength == strength && outlines[i].w == w && outlines[i].h == h)
			return outlines[i].pixels;
	if (outlineCount >= OUTLINE_CACHE) {
		for (i = 0; i < outlineCount; i++) {
			WMReleasePixmap(outlines[i].icon);
			free(outlines[i].pixels);
		}
		outlineCount = 0;
	}
	if (outlines == NULL)
		outlines = wmalloc(sizeof(Outline) * OUTLINE_CACHE);
	o = &outlines[outlineCount];
	o->pixels = calloc((size_t)w * (size_t)h, 4);
	if (o->pixels == NULL)
		return NULL;
	paintOutline(scr, o->pixels, w, h, (size_t)w * 4, icon, r, r, OUTLINE_ALPHA * strength, r);
	o->icon = WMRetainPixmap(icon);
	o->strength = strength;
	o->w = w;
	o->h = h;
	outlineCount++;
	return o->pixels;
}

Bool W_IconOutlineEnabled(void)
{
	WMPropList *v = W_GetStyleObject("IconOutline");

	return !(v && WMIsPLString(v) && strcasecmp(WMGetFromPLString(v), "NO") == 0);
}

/*
 * An icon at (x, y) of p over the background back: on a light one with the
 * outline the docks give the programs' icons (IconOutline, on unless NO), so
 * that a pale icon shows on a light menu or folder; strength scales it (1:
 * the docks' and the menus'), and from 32 pixels it is two pixels wide. A
 * symbolic icon (name ending in -symbolic, or one of the theme drawn in the
 * ink of the text alone), keeps its own shape.
 */
void W_PaintIconOverBack(WMScreen *scr, WMPainter *p, WMPixmap *icon, const char *name, WMColor *back, float strength,
			 int x, int y)
{
	RColor c;
	Bool on;
	size_t n;

	if (icon == NULL)
		return;
	on = back != NULL && W_IconOutlineEnabled() && !icon->inInk;
	n = name ? strlen(name) : 0;
	if (on && n >= 9 && strcmp(name + n - 9, "-symbolic") == 0)
		on = False;
	if (on) {
		c = WMGetRColorFromColor(back);
		/* a light background: its luminance over the middle */
		on = 0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue > 0.5 * 255;
	}
	if (on) {
		WMSize s = WMGetPixmapSize(icon);
		int r = strength > 1.0f && s.width >= 32 && s.height >= 32 ? 2 : 1;
		int w = (int)s.width + 2 * r, h = (int)s.height + 2 * r;
		uint32_t *line = cachedOutline(scr, icon, w, h, r, strength);

		if (line)
			WMPaintARGB(p, line, (unsigned)w, (unsigned)h, (unsigned)w, x - r, y - r);
	}
	W_PaintBarePixmap(p, icon, x, y);
}

/* --- the glow of the running marks ------------------------------------------------------ */

/*
 * The marks of a running application keep their shape, place and color;
 * behind them and the icon a glow that follows their contour (round around
 * a dot, along a line, all around the square of an outline), in the mark's
 * color (the accent for the application with the focus, which glows more):
 * a 48 pixel tile shows which applications run as well as a 64 one.
 * DockMarkGlow sets how much, 0 to 100; 0: none.
 */
#define MARK_GLOW_DEFAULT 40

static int mark_glow(void)
{
	WMPropList *v = W_GetStyleObject("DockMarkGlow");
	const char *s;
	int n;

	if (v == NULL || !WMIsPLString(v))
		return MARK_GLOW_DEFAULT;
	s = WMGetFromPLString(v);
	/* the names of the first version of the key, kept by WPrefs before it had a slider */
	if (strcasecmp(s, "None") == 0)
		return 0;
	if (strcasecmp(s, "Soft") == 0)
		return 25;
	if (strcasecmp(s, "Medium") == 0)
		return 50;
	if (strcasecmp(s, "Strong") == 0)
		return 75;
	if (*s < '0' || *s > '9')
		return MARK_GLOW_DEFAULT;
	n = atoi(s);
	return n < 0 ? 0 : n > 100 ? 100 : n;
}

/* the pixel d with straight r, g, b over it at alpha a (0 to 1), premultiplied */
static uint32_t blend(uint32_t d, unsigned r, unsigned g, unsigned b, float a)
{
	unsigned ia = (unsigned)(a * 255.0f + 0.5f), c[3] = { b, g, r }, k, out = 0;

	for (k = 0; k < 3; k++) {
		unsigned dc = (d >> (8 * k)) & 0xff;

		out |= ((c[k] * ia + dc * (255 - ia)) / 255 & 0xff) << (8 * k);
	}
	return out | (((d >> 24) + (255 - (d >> 24)) * ia / 255) & 0xff) << 24;
}
/* three of these approach a gaussian */
static void box_blur(float *a, float *tmp, int size, int r)
{
	int x, y, i, n = 2 * r + 1;

	for (y = 0; y < size; y++)
		for (x = 0; x < size; x++) {
			float s = 0;

			for (i = -r; i <= r; i++)
				if (x + i >= 0 && x + i < size)
					s += a[y * size + x + i];
			tmp[y * size + x] = s / (float)n;
		}
	for (y = 0; y < size; y++)
		for (x = 0; x < size; x++) {
			float s = 0;

			for (i = -r; i <= r; i++)
				if (y + i >= 0 && y + i < size)
					s += tmp[(y + i) * size + x];
			a[y * size + x] = s / (float)n;
		}
}

/* the mask spread r pixels as a gaussian, scaled so its brightest point is 1 (a dot glows as a line does) */
static void spread_mask(float *out, const float *mask, float *tmp, int size, int r)
{
	float peak = 0;
	int i, pass, n = size * size;

	memcpy(out, mask, (size_t)n * sizeof(float));
	for (pass = 0; pass < 3; pass++)
		box_blur(out, tmp, size, r);
	for (i = 0; i < n; i++)
		peak = out[i] > peak ? out[i] : peak;
	for (i = 0; i < n && peak > 0; i++)
		out[i] = out[i] / peak > 1 ? 1 : out[i] / peak;
}

/*
 * The glow of the marks (their alpha in mask, size x size) at glow (1 to
 * 100): a tight bright one hugging the contour and a wide soft one, both
 * growing with the value. Inside the tile's 2 pixel relief only: its edges
 * stay as WINGs draws them.
 */
static void paint_mark_glow(uint32_t *pixels, size_t stride, int size, const float *mask, WMColor *color, int glow,
			    Bool focus)
{
	unsigned r = WMRedComponentOfColor(color) >> 8, g = WMGreenComponentOfColor(color) >> 8,
		 b = WMBlueComponentOfColor(color) >> 8;
	size_t n = (size_t)size * (size_t)size;
	float *tight = malloc(n * sizeof(float) * 3), *wide, *tmp, t = glow / 100.0f, m = size / 64.0f;
	float tightAlpha = (t * 2 > 1 ? 1 : t * 2) * (focus ? 0.8f : 0.6f), wideAlpha = t * (focus ? 0.8f : 0.55f);
	int x, y, tr = (int)(m + 0.5f), wr = (int)(m * (1.5f + 3.5f * t) + 0.5f);

	if (tight == NULL)
		return;
	wide = tight + n;
	tmp = wide + n;
	spread_mask(tight, mask, tmp, size, tr < 1 ? 1 : tr);
	spread_mask(wide, mask, tmp, size, wr < 1 ? 1 : wr);
	for (y = 2; y < size - 2; y++) {
		uint32_t *row = (uint32_t *)((unsigned char *)pixels + (size_t)y * stride);

		for (x = 2; x < size - 2; x++) {
			int i = y * size + x;
			/* the two together, as light adds: the brighter wins, the other adds a little */
			float a1 = tight[i] * tightAlpha, a2 = wide[i] * wideAlpha, a = a1 + a2 - a1 * a2;

			if (a > 0.004f)
				row[x] = blend(row[x], r, g, b, a);
		}
	}
	free(tight);
}

/* --- a tile ------------------------------------------------------------------------ */

/*
 * A running application's one mark: a dot, a short line under the icon
 * (its width rounded and centred, clear of the tile's 2 pixel relief at
 * any size), or a line around it; on the tile, or alone for its glow.
 */
/*
 * The line around the icon of a running application: two pixels wide, two
 * in from the edge; at a rounded outer corner (the soft look) along its
 * curve, so the corner does not cut it.
 */
static void paint_outline(WMPainter *p, int size, int flags, WMColor *ink)
{
	static const int corner[4] = { WMTileRoundTopLeft, WMTileRoundTopRight, WMTileRoundBottomLeft,
				       WMTileRoundBottomRight };
	double cr = corner_radius(p->screen, size);
	int side[4], i;

	for (i = 0; i < 4; i++)
		side[i] = (flags & corner[i]) && cr > 2 ? (int)ceil(cr) + 1 : 0;
	if (!(side[0] || side[1] || side[2] || side[3])) {
		WMPaintRect(p, ink, 2, 2, (unsigned)size - 4, (unsigned)size - 4);
		WMPaintRect(p, ink, 3, 3, (unsigned)size - 6, (unsigned)size - 6);
		return;
	}
	/* the square line outside the rounded corners' squares, the curve inside them */
	WMPainterPushClip(p, side[0], 0, (unsigned)(size - side[0] - side[1]), (unsigned)size / 2);
	WMPaintRect(p, ink, 2, 2, (unsigned)size - 4, (unsigned)size - 4);
	WMPaintRect(p, ink, 3, 3, (unsigned)size - 6, (unsigned)size - 6);
	WMPainterPopClip(p);
	WMPainterPushClip(p, side[2], size / 2, (unsigned)(size - side[2] - side[3]), (unsigned)(size - size / 2));
	WMPaintRect(p, ink, 2, 2, (unsigned)size - 4, (unsigned)size - 4);
	WMPaintRect(p, ink, 3, 3, (unsigned)size - 6, (unsigned)size - 6);
	WMPainterPopClip(p);
	WMPainterPushClip(p, 0, side[0], (unsigned)size / 2, (unsigned)(size - side[0] - side[2]));
	WMPaintRect(p, ink, 2, 2, (unsigned)size - 4, (unsigned)size - 4);
	WMPaintRect(p, ink, 3, 3, (unsigned)size - 6, (unsigned)size - 6);
	WMPainterPopClip(p);
	WMPainterPushClip(p, size / 2, side[1], (unsigned)(size - size / 2), (unsigned)(size - side[1] - side[3]));
	WMPaintRect(p, ink, 2, 2, (unsigned)size - 4, (unsigned)size - 4);
	WMPaintRect(p, ink, 3, 3, (unsigned)size - 6, (unsigned)size - 6);
	WMPainterPopClip(p);
	for (i = 0; i < 4; i++) {
		if (!side[i])
			continue;
		WMPainterPushClip(p, (i & 1) ? size - side[i] : 0, (i & 2) ? size - side[i] : 0, (unsigned)side[i],
				  (unsigned)side[i]);
		W_PaintRoundRectOutline(p, W_ColorToPixel(ink), 2, 2, size - 4, size - 4, cr - 2, 2);
		WMPainterPopClip(p);
	}
}

static void paint_running_mark(WMPainter *p, int size, int flags, const Tones *tones, WMColor *accent, WMColor *ink,
			       Bool outline, int shift)
{
	int h = size >= 96 ? 4 : 3, w = (10 * size + 32) / 64, y = WMIN(size - 5 * size / 64, size - 2 - h);

	if (flags & WMTileRunningDot)
		paint_dots(p, size, 1, tones, accent, shift);
	if (flags & WMTileRunningMark)
		WMPaintFillRect(p, ink, (size - w) / 2 + shift, y + shift, (unsigned)w,
				(unsigned)WMIN(h, size - 2 - (y + shift)));	/* off the relief under it */
	/* the line around it follows the tile's edge, which does not move */
	if (outline)
		paint_outline(p, size, flags, ink);
}

/*
 * The soft look: the tiles as in the classic look, only the outer corners of the
 * dock's shape (its two ends) rounded, discreetly; transparent outside the
 * curve. The compositor names them: it knows where the tile is among the others.
 */
/* a tone of the relief moved toward the tile's face by t (0: as it is, 1: the face) */
static WMColor *toward_face(WMScreen *scr, const Tones *k, WMColor *c, double t)
{
	uint32_t px = W_MixPixels(W_ColorToPixel(c), W_ColorToPixel(k->face), t);

	return WMCreateRGBColor(scr, (unsigned short)(((px >> 16) & 0xff) * 257), (unsigned short)(((px >> 8) & 0xff) * 257),
				(unsigned short)((px & 0xff) * 257), True);
}

#define ROUND_CORNERS (WMTileRoundTopLeft | WMTileRoundTopRight | WMTileRoundBottomLeft | WMTileRoundBottomRight)

/*
 * The curve follows the tile's border: its two outer lines (a light tile's
 * rim and white edge, or the relief's lines) taken from the middle of the
 * straight edges; at a corner, the top's or the bottom's on the half of the
 * curve nearer it, the side's on the other half, as the relief's lines meet
 * there (pressed, the bottom's light lines no longer go up the dark left side)
 */
#define ROUND_SIDE_MAX 64	/* the corner's square, at most (a radius of 6 / 64 of a 256 pixel tile: 26) */

static void round_outer_corners(WMPainter *p, uint32_t *pixels, size_t stride, int size, int flags)
{
	static const int corner[4] = { WMTileRoundTopLeft, WMTileRoundTopRight, WMTileRoundBottomLeft,
				       WMTileRoundBottomRight };
	double r = corner_radius(p->screen, size);
	int side = (int)r + 2, i, k, x, y;
	uint32_t line[2][2], edge[2][2];	/* [top, bottom] or [left, right], [outer, inner] */
	uint32_t base[ROUND_SIDE_MAX * ROUND_SIDE_MAX], beside[ROUND_SIDE_MAX * ROUND_SIDE_MAX];
	size_t row = stride / 4;

	if (r < 2 || size < 8 || side > ROUND_SIDE_MAX)
		return;
	for (k = 0; k < 2; k++) {
		line[0][k] = pixels[(size_t)k * row + (size_t)(size / 2)];
		line[1][k] = pixels[(size_t)(size - 1 - k) * row + (size_t)(size / 2)];
		edge[0][k] = pixels[(size_t)(size / 2) * row + (size_t)k];
		edge[1][k] = pixels[(size_t)(size / 2) * row + (size_t)(size - 1 - k)];
	}
	for (i = 0; i < 4; i++) {
		int x0 = (i & 1) ? size - side : 0, y0 = (i & 2) ? size - side : 0;

		if (!(flags & corner[i]))
			continue;
		WMPainterPushClip(p, x0, y0, (unsigned)side, (unsigned)side);
		W_ClearRoundCorners(p, 0, 0, size, size, r);
		for (y = 0; y < side; y++)
			memcpy(base + y * side, pixels + (size_t)(y0 + y) * row + (size_t)x0, (size_t)side * 4);
		/* the side's lines, kept aside; then the top's or the bottom's over the corner as it was */
		W_PaintRoundRectOutline(p, edge[i & 1][1], 1, 1, size - 2, size - 2, r - 1, 1);
		W_PaintRoundRectOutline(p, edge[i & 1][0], 0, 0, size, size, r, 1);
		for (y = 0; y < side; y++) {
			memcpy(beside + y * side, pixels + (size_t)(y0 + y) * row + (size_t)x0, (size_t)side * 4);
			memcpy(pixels + (size_t)(y0 + y) * row + (size_t)x0, base + y * side, (size_t)side * 4);
		}
		W_PaintRoundRectOutline(p, line[i >> 1][1], 1, 1, size - 2, size - 2, r - 1, 1);
		W_PaintRoundRectOutline(p, line[i >> 1][0], 0, 0, size, size, r, 1);
		WMPainterPopClip(p);
		/* nearer the side than the top or the bottom edge: the side's */
		for (y = 0; y < side; y++)
			for (x = 0; x < side; x++) {
				int dx = (i & 1) ? side - 1 - x : x, dy = (i & 2) ? side - 1 - y : y;

				if (dx < dy)
					pixels[(size_t)(y0 + y) * row + (size_t)(x0 + x)] = beside[y * side + x];
			}
	}
}

void WMPaintDockTile(WMScreen *scr, uint32_t *pixels, int size, size_t stride, WMPixmap *icon, int flags)
{
	RColor from = { 0xa6, 0xa6, 0xb6, 255 }, to = { 0x51, 0x55, 0x61, 255 };
	RImage *back;
	WMPainter *p;
	Tones tones;

	if (size <= 0)
		return;
	if (flags & WMTileHover) {
		from.red = from.green = 0xc6;
		from.blue = 0xd6;
		to.red = 0x61;
		to.green = 0x65;
		to.blue = 0x75;
	}
	p = WMCreateImagePainter(scr, pixels, (unsigned)size, (unsigned)size, (unsigned)(stride / 4), 1.0);
	if (p == NULL)
		return;
	/* IconBack of the style; lighter under the pointer */
	back = WMRenderDefaultsTexture("IconBack", (unsigned)size, (unsigned)size);
	if (back && (flags & WMTileHover)) {
		RColor lift = { 32, 32, 40, 255 };

		RLightImage(back, &lift);
	}
	if (back == NULL)
		back = RRenderGradient((unsigned)size, (unsigned)size, &from, &to, RDiagonalGradient);
	tones_of(scr, back, &tones);
	if (back) {
		WMPaintRImage(p, back, 0, 0);
		RReleaseImage(back);
	}
	if (tones.rim && size > 4) {
		/* a thin line all around, one line of relief inside it: its white edge raised, its dark
		 * edge pressed, at the top and the left */
		WMColor *edge = (flags & WMTilePressed) ? tones.dark : tones.light;

		WMPaintRect(p, tones.rim, 0, 0, (unsigned)size, (unsigned)size);
		WMPaintLine(p, edge, 1, 1, size - 2, 1);
		WMPaintLine(p, edge, 1, 1, 1, size - 2);
	} else if (scr->look.soft) {
		/* the soft look: the same relief, its lines nearer the face: the divisions quieter */
		WMColor *shadow = toward_face(scr, &tones, tones.shadow, 0.5), *dark = toward_face(scr, &tones, tones.dark, 0.6);
		WMColor *light = toward_face(scr, &tones, tones.light, 0.55);

		WMPaintReliefWithColors(p, 0, 0, (unsigned)size, (unsigned)size,
					(flags & WMTilePressed) ? WRSunken : WRRaised, shadow, dark, tones.face, light);
		WMReleaseColor(shadow);
		WMReleaseColor(dark);
		WMReleaseColor(light);
	} else
		WMPaintReliefWithColors(p, 0, 0, (unsigned)size, (unsigned)size,
					(flags & WMTilePressed) ? WRSunken : WRRaised, tones.shadow, tones.dark, tones.face,
					tones.light);
	/* the soft look: the outer corners rounded now, under the icon and the marks: nothing of them cut,
	 * the dots where they are on every tile */
	if (scr->look.soft)
		round_outer_corners(p, pixels, stride, size, flags);
	{
		/*
		 * The marks: Window Maker's three dots (docked, not running); a running
		 * application's one mark, a dot, a line under the icon or a line around it
		 * (WMTileRunningDot, WMTileRunningMark, WMTileRunningOutline), in the
		 * theme's accent for the one with the focus (WMTileActive)
		 */
		WMColor *accent = (flags & WMTileActive) ? WMAccentColor(scr) : NULL;
		WMColor *ink = accent ? accent : tones.mark;
		Bool outline = (flags & WMTileRunningOutline) || (accent && !(flags & (WMTileRunningDot | WMTileRunningMark)));
		Bool running = (flags & (WMTileRunningDot | WMTileRunningMark)) || outline;
		/*
		 * The long line under the icon of a docked application not running, its
		 * width rounded and centred, clear of the tile's 2 pixel relief at any
		 * size (5/64 up truncated put it on the relief at 48)
		 */
		int longH = size >= 96 ? 3 : 2, longW = (28 * size + 32) / 64;
		int longY = WMIN(size - 5 * size / 64, size - 3 - longH);
		int glow = running ? mark_glow() : 0;
		int shift = (flags & WMTilePressed) ? PRESS_SHIFT : 0;

		/* the glow of a running application's mark, its contour drawn alone first, behind the icon */
		if (glow > 0) {
			size_t n = (size_t)size * (size_t)size, i;
			uint32_t *layer = calloc(n, 4);
			float *mask = malloc(n * sizeof(float));
			WMPainter *lp = layer && mask ? WMCreateImagePainter(scr, layer, (unsigned)size, (unsigned)size,
									      (unsigned)size, 1.0) : NULL;

			if (lp) {
				paint_running_mark(lp, size, flags, &tones, accent, ink, outline, shift);
				WMDestroyPainter(lp);
				for (i = 0; i < n; i++)
					mask[i] = (float)(layer[i] >> 24) / 255.0f;
				paint_mark_glow(pixels, stride, size, mask, ink, glow, accent != NULL);
			}
			free(layer);
			free(mask);
		}
		if (icon) {
			WMSize s = WMGetPixmapSize(icon);
			/* a mark under it (dots, a line): the icon a little higher, a gap between them */
			int lift = (flags & (WMTileNotRunning | WMTileRunningDot | WMTileRunningMark | WMTileNotRunningLine)) ?
				2 * size / 64 : 0;
			int x = (size - (int)s.width) / 2 + shift, y = (size - (int)s.height) / 2 + shift - lift;
			float opacity = (flags & WMTileDimmed) ? 0.5f : 1.0f;

			if (flags & WMTileOutline)
				WMPaintIconOutline(scr, pixels, size, size, stride, icon, x, y, opacity);
			WMPainterSetOpacity(p, opacity);
			W_PaintBarePixmap(p, icon, x, y);	/* the tile's own outline: WMTileOutline */
			WMPainterSetOpacity(p, 1.0f);
		}
		if (flags & WMTileNotRunning)
			paint_dots(p, size, 3, &tones, NULL, shift);
		if (flags & WMTileNotRunningLine)
			WMPaintFillRect(p, tones.dotDark, (size - longW) / 2 + shift, longY + shift, (unsigned)longW,
					(unsigned)longH);
		paint_running_mark(p, size, flags, &tones, accent, ink, outline, shift);
		if (accent)
			WMReleaseColor(accent);
	}
	tones_release(&tones);
	WMDestroyPainter(p);
}

/* --- the pictures ------------------------------------------------------------------- */

/*
 * Window Maker's paper clip as vectors: drawn lying flat around the middle
 * of its 48x48 box (an outer loop squared at one end, an inner one nested
 * at the other), then turned 36 degrees about that middle as Window
 * Maker's lies, so it stays centred at any size. Its metal a neutral
 * steel, light, between dark edges: it shows on any tile, light or dark.
 */
#define CLIP_OUTER "M3.8 17.5H41A5 5 0 0 1 46 22.5V25.5A5 5 0 0 1 41 30.5H3.8A1.8 1.8 0 0 1 2 28.7V19.3A1.8 1.8 0 0 1 3.8 17.5Z"
#define CLIP_INNER "M14 21H38.5A3 3 0 0 1 38.5 27H26"
#define CLIP_WIRE(stroke, width, extra) \
	"<path d='" CLIP_OUTER "' stroke='" stroke "' stroke-width='" width "'" extra "/>" \
	"<path d='" CLIP_INNER "' stroke='" stroke "' stroke-width='" width "'" extra "/>"

static const char clipSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 48 48'><defs>"
	"<linearGradient id='m' gradientUnits='userSpaceOnUse' x1='2' y1='24' x2='46' y2='24'>"
	"<stop offset='0' stop-color='#b9bccb'/><stop offset='0.45' stop-color='#dfe1ea'/>"
	"<stop offset='1' stop-color='#f6f7fa'/></linearGradient></defs>"
	"<g transform='rotate(-36 24 24)' fill='none' stroke-linecap='round' stroke-linejoin='round'>"
	CLIP_WIRE("#1d1f26", "4", "")
	CLIP_WIRE("url(#m)", "2.2", "")
	CLIP_WIRE("#ffffff", "0.6", " stroke-opacity='0.8' transform='translate(0 -0.35)'")
	"</g></svg>";

static WMPixmap *pixmap_of(WMScreen *scr, RImage *img)
{
	WMPixmap *pix;

	if (img == NULL)
		return NULL;
	pix = WMCreatePixmapFromRImage(scr, img, 0);
	RReleaseImage(img);
	return pix;
}

/*
 * The pictures of the Clip as last rasterized, by their SVG and size: its
 * tile is painted again whenever the pointer goes over it and away, its
 * corners are pressed and let go, and the picture is most of what that
 * costs, the same each time. A few kept, the oldest one making room.
 */
#define SVG_KEPT 4

static struct {
	char *svg;
	int size;
	RImage *image;
} svgKept[SVG_KEPT];
static int svgNext;

static RImage *svg_image(const char *svg, size_t len, int size)
{
	RImage *img;
	int i;

	for (i = 0; i < SVG_KEPT; i++)
		if (svgKept[i].image && svgKept[i].size == size && strlen(svgKept[i].svg) == len &&
		    memcmp(svgKept[i].svg, svg, len) == 0)
			return RRetainImage(svgKept[i].image);
	img = RRenderSVG(svg, len, size, size);
	if (img == NULL)
		return NULL;
	i = svgNext;
	svgNext = (svgNext + 1) % SVG_KEPT;
	if (svgKept[i].image)
		RReleaseImage(svgKept[i].image);
	wfree(svgKept[i].svg);
	svgKept[i].svg = wstrndup(svg, len);
	svgKept[i].size = size;
	svgKept[i].image = RRetainImage(img);
	return img;
}

WMPixmap *WMCreateClipIconPixmap(WMScreen *scr, int size)
{
	return size > 0 ? pixmap_of(scr, svg_image(clipSVG, sizeof(clipSVG) - 1, size)) : NULL;
}

WMPixmap *WMCreateDockLogoPixmap(WMScreen *scr, int size)
{
	/* the SVG of the logo (icons/hicolor/scalable/apps/waymaker.svg), sharp at any size;
	 * the XPM of Window Maker when it is not installed */
	WMPixmap *pix = WMCreatePixmapFromIconName(scr, "waymaker", size);

	return pix ? pix : WMCreatePixmapFromXPMData(scr, GNUSTEP_XPM);
}

/* --- the Clip ------------------------------------------------------------------------ */

#define CLIP_BUTTON_SIZE 23	/* the corners of a 64 pixel tile */

static void fill_triangle(WMPainter *p, WMColor *c, int x0, int y0, int rows, Bool downRight)
{
	int i;

	/* a right triangle of rows rows: its right angle at (x0, y0) */
	for (i = 0; i < rows; i++) {
		if (downRight)	/* top right arrow: rows from y0 down, shrinking toward the right */
			WMPaintLine(p, c, x0 - (rows - 1 - i), y0 + i, x0, y0 + i);
		else		/* bottom left arrow: rows up from y0, shrinking toward the left */
			WMPaintLine(p, c, x0, y0 - i, x0 + (rows - 1 - i), y0 - i);
	}
}

/*
 * The Clip as a grid: an SVG document made for the workspaces there are
 * now, one hollow square each, side by side and touching, filled in as a
 * matrix row after row (2: a row of two, 3: two and one under them, 4: two
 * by two, 5: three and two...); the current one filled. The corners and
 * their arrows are drawn in it too (corners: on the Clip's tile; not for the
 * workspaces alone); the number and the name are text (the
 * SVG renderer has none) painted over it. Coordinates are tenths of a 64
 * pixel tile, integers: no decimal point that a locale could turn into a
 * comma.
 */
static size_t grid_svg(char *svg, size_t size, int current, int count, int pushed, const RColor *c, Bool corners)
{
	char color[8];
	/* what stands out of the ink: the cells of the other workspaces */
	const char *shade = c->red * 299 + c->green * 587 + c->blue * 114 < 128 * 1000 ? "#ffffff" : "#000000";
	size_t n = 0;
	int cols = 1, rows, cell, sw, x0, y0, i;

#define PUT(...)                                                                     \
	do {                                                                         \
		int k = snprintf(svg + n, n < size ? size - n : 0, __VA_ARGS__);     \
		n += k > 0 ? (size_t)k : 0;                                          \
	} while (0)

	snprintf(color, sizeof(color), "#%02x%02x%02x", c->red, c->green, c->blue);
	if (count < 1)
		count = 1;
	while (cols * cols < count)
		cols++;
	rows = (count + cols - 1) / cols;
	/* on the tile, the middle between the corners; alone, the whole picture */
	cell = (corners ? 280 : 600) / (cols > rows ? cols : rows);
	if (cell > (corners ? 160 : 300))
		cell = corners ? 160 : 300;
	sw = cell >= 100 ? 20 : cell >= 60 ? 15 : 10;
	x0 = 320 - cols * cell / 2;
	y0 = 320 - rows * cell / 2;
	PUT("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 640 640'>");
	if (corners) {
		/* the corners: the next workspace (top right), the previous one (bottom left) */
		PUT("<polygon points='410,0 640,0 640,230' fill='%s' fill-opacity='%s'/>", pushed == 1 ? "#ffffff" : color,
		    pushed == 1 ? "0.9" : "0.12");
		PUT("<polygon points='0,410 0,640 230,640' fill='%s' fill-opacity='%s'/>", pushed == 2 ? "#ffffff" : color,
		    pushed == 2 ? "0.9" : "0.12");
		PUT("<path d='M410,0 L640,230 M0,410 L230,640' stroke='%s' stroke-opacity='0.45' stroke-width='10'/>", color);
		PUT("<polygon points='520,40 600,40 600,120' fill='%s'/>", pushed == 1 ? "#000000" : color);
		PUT("<polygon points='40,520 40,600 120,600' fill='%s'/>", pushed == 2 ? "#000000" : color);
	}
	/* the workspaces; on the tile the others' cells a shade apart from it, the lines in the ink alone */
	for (i = 0; i < count; i++) {
		int x = x0 + i % cols * cell, y = y0 + i / cols * cell;
		Bool now = i == current;

		PUT("<rect x='%d' y='%d' width='%d' height='%d' fill='%s' fill-opacity='%s' stroke='%s' "
		    "stroke-width='%d' stroke-linejoin='miter'/>",
		    x, y, cell, cell, corners && !now ? shade : color,
		    now ? (corners ? "0.85" : "0.55") : corners ? "0.2" : "0", color, sw);
	}
	PUT("</svg>");
#undef PUT
	return n < size ? n : 0;
}

/* the workspaces alone, as the grid of the Clip draws them: no tile, no corners, no number */
WMPixmap *WMCreateWorkspaceGridPixmap(WMScreen *scr, int size, int current, int count, const RColor *color)
{
	char svg[16384];
	size_t len;

	if (size <= 0)
		return NULL;
	len = grid_svg(svg, sizeof(svg), current, count, 0, color, False);
	return len ? pixmap_of(scr, svg_image(svg, len, size)) : NULL;
}

/* a workspace name in the room the Clip has for it: as it is when it fits, else cut with an ellipsis */
static char *short_name(WMFont *font, const char *name, int room)
{
	int len = (int)strlen(name), ew;

	if (WMWidthOfString(font, name, len) <= room)
		return NULL;
	ew = WMWidthOfString(font, "\xe2\x80\xa6", 3);
	while (len > 0 && WMWidthOfString(font, name, len) + ew > room)
		len -= WMAX(1, wutf8_prev(name, (size_t)len));
	return wstrprintf("%.*s\xe2\x80\xa6", len, name);
}

void WMPaintClipTile(WMScreen *scr, uint32_t *pixels, int size, size_t stride, const WMClipTile *clip)
{
	int pt = CLIP_BUTTON_SIZE * size / 64, tp = size - 1 - pt, as = pt - 15;
	int pushed = clip->pushed;
	WMColor *black, *white, *dark, *light, *title;
	WMFont *font;
	WMPainter *p;
	char num[16];
	const RColor *rc = &clip->titleColor;
	RColor shown;	/* the title color as it reads on the tile */

	WMPaintDockTile(scr, pixels, size, stride, NULL, clip->flags & (WMTileHover | WMTilePressed | ROUND_CORNERS));
	p = WMCreateImagePainter(scr, pixels, (unsigned)size, (unsigned)size, (unsigned)(stride / 4), 1.0);
	if (p == NULL)
		return;
	black = rgba(scr, 0, 0, 0, 255);
	white = rgba(scr, 255, 255, 255, 255);
	dark = rgba(scr, 0, 0, 0, 60);
	light = rgba(scr, 255, 255, 255, 80);
	{
		/* ClipTitleColor where it reads on the tile under the number, else moved until it does */
		WMColor *c = rgba(scr, rc->red, rc->green, rc->blue, 255);

		title = W_CreateReadableColorOnPixels(scr, c, pixels, stride / 4, 0, 0, size / 2, size / 3);
		WMReleaseColor(c);
		shown.red = (unsigned char)(WMRedComponentOfColor(title) >> 8);
		shown.green = (unsigned char)(WMGreenComponentOfColor(title) >> 8);
		shown.blue = (unsigned char)(WMBlueComponentOfColor(title) >> 8);
		shown.alpha = 255;
	}
	if (clip->style == WMClipGrid) {
		char svg[16384];
		size_t len = grid_svg(svg, sizeof(svg), clip->workspace, clip->count, pushed, &shown, True);
		WMPixmap *pix = len ? pixmap_of(scr, svg_image(svg, len, size)) : NULL;

		if (pix) {
			WMPaintPixmap(p, pix, 0, 0);
			WMReleasePixmap(pix);
		}
	} else {
		/* the paper clip, then the corners: pressed ones white, the diagonals with their bevel */
		WMPixmap *pix = WMCreateClipIconPixmap(scr, WMDockIconSize(size));

		if (pix) {
			WMSize s = WMGetPixmapSize(pix);

			WMPaintPixmap(p, pix, (size - (int)s.width) / 2, (size - (int)s.height) / 2);
			WMReleasePixmap(pix);
		}
		if (pushed == 1)
			fill_triangle(p, white, size - 2, 1, pt - 1, True);
		if (pushed == 2)
			fill_triangle(p, white, 1, size - 2, pt - 1, False);
		WMPaintLine(p, dark, tp, 0, size - 2, pt - 1);
		WMPaintLine(p, black, tp - 1, 0, size - 1, pt + 1);
		WMPaintLine(p, light, tp, 2, size - 3, pt);
		WMPaintLine(p, dark, 2, tp + 2, pt - 2, size - 3);
		WMPaintLine(p, black, 0, tp - 1, pt + 1, size - 1);
		WMPaintLine(p, light, 0, tp - 2, pt + 1, size - 2);
		/* the arrows */
		fill_triangle(p, pushed == 1 ? black : title, size - 6, 5, as, True);
		fill_triangle(p, pushed == 2 ? black : title, 5, size - 6, as, False);
	}
	/*
	 * the number of the workspace in the top left corner, its name along the
	 * bottom: the font and their places as on a tile of 64 pixels, scaled
	 * with the tile
	 */
	font = clip->font ? WMRetainFont(clip->font) : WMBoldSystemFontOfSize(scr, 10);
	if (font && size != 64) {
		int px = (WMFontPixelSize(font) * size + 32) / 64;
		WMFont *scaled = WMCopyFontWithSize(scr, font, px > 1 ? px : 1);

		if (scaled) {
			WMReleaseFont(font);
			font = scaled;
		}
	}
	snprintf(num, sizeof(num), "%d", clip->workspace + 1);
	if (font) {
		WMPaintString(p, font, title, (6 * size + 32) / 64, (5 * size + 32) / 64, num, -1);
		if (clip->showName && clip->name && *clip->name) {
			int room = size - pt - 2;
			char *shown = short_name(font, clip->name, room);

			WMPainterPushClip(p, pt, 0, (unsigned)room, (unsigned)size);
			WMPaintString(p, font, title, pt, size - (int)WMFontHeight(font) - (3 * size + 32) / 64,
				      shown ? shown : clip->name, -1);
			WMPainterPopClip(p);
			free(shown);
		}
		WMReleaseFont(font);
	}
	/* the corners drawn over the tile's cut again, the arcs in its border's lines */
	if (scr->look.soft)
		round_outer_corners(p, pixels, stride, size, clip->flags);
	WMReleaseColor(black);
	WMReleaseColor(white);
	WMReleaseColor(dark);
	WMReleaseColor(light);
	WMReleaseColor(title);
	WMDestroyPainter(p);
}
