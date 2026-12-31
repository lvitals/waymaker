/*
 * painter.c -- software rendering into premultiplied ARGB32 buffers
 *
 * Replaces the Xlib/Xft drawing of WINGs. All coordinates given to the
 * public functions are relative to the view being painted; output is
 * clipped to the current clip rectangle.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "grapheme.h"
#include "bidi.h"
#include "shape.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

static WMRect intersect(WMRect a, WMRect b)
{
	int x1 = WMAX(a.pos.x, b.pos.x), y1 = WMAX(a.pos.y, b.pos.y);
	int x2 = WMIN(a.pos.x + (int)a.size.width, b.pos.x + (int)b.size.width);
	int y2 = WMIN(a.pos.y + (int)a.size.height, b.pos.y + (int)b.size.height);
	WMRect r;

	r.pos.x = x1;
	r.pos.y = y1;
	r.size.width = x2 > x1 ? (unsigned)(x2 - x1) : 0;
	r.size.height = y2 > y1 ? (unsigned)(y2 - y1) : 0;
	return r;
}

void W_InitPainterForScaledImage(WMPainter *p, WMScreen *scr, uint32_t *pixels, unsigned width,
				 unsigned height, unsigned stride, double scale)
{
	memset(p, 0, sizeof(*p));
	p->screen = scr;
	p->pixels = pixels;
	p->width = width;
	p->height = height;
	p->stride = stride;
	p->scale = scale > 0 ? scale : 1.0;
	p->opacity = 255;
	p->clip = wmkrect(0, 0, width, height);
}

void W_InitPainterForImage(WMPainter *p, WMScreen *scr, uint32_t *pixels, unsigned width,
			   unsigned height)
{
	W_InitPainterForScaledImage(p, scr, pixels, width, height, width, 1.0);
}

void W_InitPainterForSurface(WMPainter *p, WMScreen *scr, WMSurface *surface)
{
	double zoom = surface->view ? W_ViewZoom(surface->view) : 1.0;
	unsigned w = surface->width, h = surface->height;

	if (zoom != 1.0 && surface->view) {
		/* painted in view units, at the output scale times the zoom */
		w = surface->view->size.width;
		h = surface->view->size.height;
	}
	W_InitPainterForScaledImage(p, scr, surface->pixels, w, h, surface->stride,
				    (surface->scale > 0 ? surface->scale : 1.0) * zoom);
	p->devWidth = surface->pixelWidth ? surface->pixelWidth : W_ScaledLength(surface->width, surface->scale);
	p->devHeight = surface->pixelHeight ? surface->pixelHeight : W_ScaledLength(surface->height, surface->scale);
}

unsigned W_ScaledLength(unsigned length, double scale)
{
	if (scale <= 0 || scale == 1.0)
		return length;
	return (unsigned)floor(length * scale + 0.5);
}

/*
 * Logical coordinates map to device pixels by rounding; a logical
 * rectangle covers [dev(x), dev(x + w)), so neighbours tile exactly at
 * any scale.
 */
int W_PainterDevice(const WMPainter *p, int v)
{
	if (p->scale == 1.0)
		return v;
	return (int)floor(v * p->scale + 0.5);
}

void W_PainterSetOrigin(WMPainter *p, int ox, int oy)
{
	p->ox = ox;
	p->oy = oy;
}

WMScreen *WMPainterScreen(WMPainter *p)
{
	return p->screen;
}

void WMPainterPushClip(WMPainter *p, int x, int y, unsigned width, unsigned height)
{
	if (p->clipDepth < W_MAX_CLIP_DEPTH)
		p->clipStack[p->clipDepth] = p->clip;
	p->clipDepth++;
	p->clip = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, width, height));
}

void WMPainterPopClip(WMPainter *p)
{
	if (p->clipDepth <= 0)
		return;
	p->clipDepth--;
	if (p->clipDepth < W_MAX_CLIP_DEPTH)
		p->clip = p->clipStack[p->clipDepth];
}

/* --- pixel level ------------------------------------------------------ */

static inline uint32_t blendOver(uint32_t dst, uint32_t src)
{
	unsigned sa = src >> 24, inv;
	unsigned a, r, g, b;

	if (sa == 255)
		return src;
	if (sa == 0)
		return dst;
	inv = 255 - sa;
	a = sa + ((dst >> 24) * inv + 127) / 255;
	r = ((src >> 16) & 0xff) + (((dst >> 16) & 0xff) * inv + 127) / 255;
	g = ((src >> 8) & 0xff) + (((dst >> 8) & 0xff) * inv + 127) / 255;
	b = (src & 0xff) + ((dst & 0xff) * inv + 127) / 255;
	return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

/* scales a premultiplied pixel by coverage 0-255 */
static inline uint32_t scalePixel(uint32_t px, unsigned cov)
{
	unsigned a = ((px >> 24) * cov + 127) / 255;
	unsigned r = (((px >> 16) & 0xff) * cov + 127) / 255;
	unsigned g = (((px >> 8) & 0xff) * cov + 127) / 255;
	unsigned b = ((px & 0xff) * cov + 127) / 255;

	return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static inline Bool inClip(WMPainter *p, int sx, int sy)
{
	return sx >= p->clip.pos.x && sy >= p->clip.pos.y &&
		sx < p->clip.pos.x + (int)p->clip.size.width &&
		sy < p->clip.pos.y + (int)p->clip.size.height;
}

/* the device rectangle of a logical one, already clipped */
static void deviceRect(WMPainter *p, WMRect r, int *x0, int *y0, int *x1, int *y1)
{
	*x0 = W_PainterDevice(p, r.pos.x);
	*y0 = W_PainterDevice(p, r.pos.y);
	*x1 = W_PainterDevice(p, r.pos.x + (int)r.size.width);
	*y1 = W_PainterDevice(p, r.pos.y + (int)r.size.height);
	/* with a zoom the logical size may round one device pixel past the buffer */
	if (p->devWidth && *x1 > (int)p->devWidth)
		*x1 = (int)p->devWidth;
	if (p->devHeight && *y1 > (int)p->devHeight)
		*y1 = (int)p->devHeight;
	if (*x0 < 0)
		*x0 = 0;
	if (*y0 < 0)
		*y0 = 0;
}

static void fillDevice(WMPainter *p, WMRect r, uint32_t px, Bool replace)
{
	int x0, y0, x1, y1, i, j;

	if (!replace && p->opacity < 255)
		px = scalePixel(px, p->opacity);
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	for (j = y0; j < y1; j++) {
		uint32_t *row = p->pixels + (size_t)j * p->stride;

		if (replace || (px >> 24) == 255) {
			for (i = x0; i < x1; i++)
				row[i] = px;
		} else {
			for (i = x0; i < x1; i++)
				row[i] = blendOver(row[i], px);
		}
	}
}

static void plot(WMPainter *p, int x, int y, uint32_t px)
{
	int sx = x + p->ox, sy = y + p->oy;

	if (!inClip(p, sx, sy))
		return;
	if (p->scale == 1.0) {
		if (p->opacity < 255)
			px = scalePixel(px, p->opacity);
		p->pixels[(size_t)sy * p->stride + (size_t)sx] =
			blendOver(p->pixels[(size_t)sy * p->stride + (size_t)sx], px);
		return;
	}
	fillDevice(p, wmkrect(sx, sy, 1, 1), px, False);
}

static void fillPixel(WMPainter *p, int x, int y, unsigned w, unsigned h, uint32_t px)
{
	fillDevice(p, intersect(p->clip, wmkrect(x + p->ox, y + p->oy, w, h)), px, False);
}

/* a of 255 parts of px and the rest of under, each channel */
static inline uint32_t mixParts(uint32_t under, uint32_t px, unsigned a)
{
	uint32_t rb = (px & 0xff00ff) * a + (under & 0xff00ff) * (255 - a) + 0x800080;
	uint32_t ag = ((px >> 8) & 0xff00ff) * a + ((under >> 8) & 0xff00ff) * (255 - a) + 0x800080;

	rb = ((rb + ((rb >> 8) & 0xff00ff)) >> 8) & 0xff00ff;
	ag = (ag + ((ag >> 8) & 0xff00ff)) & 0xff00ff00;
	return ag | rb;
}

struct W_Group {
	int x0, y0, x1, y1;	/* device pixels */
	uint32_t under[];
};

W_Group *W_BeginGroup(WMPainter *p)
{
	int x0, y0, x1, y1, y;
	size_t w;
	W_Group *g;

	deviceRect(p, p->clip, &x0, &y0, &x1, &y1);
	if (x1 <= x0 || y1 <= y0)
		return NULL;
	w = (size_t)(x1 - x0);
	g = wmalloc(sizeof(*g) + w * (size_t)(y1 - y0) * sizeof(uint32_t));
	g->x0 = x0;
	g->y0 = y0;
	g->x1 = x1;
	g->y1 = y1;
	for (y = y0; y < y1; y++)
		memcpy(g->under + (size_t)(y - y0) * w, p->pixels + (size_t)y * p->stride + x0, w * sizeof(uint32_t));
	return g;
}

void W_EndGroup(WMPainter *p, W_Group *g, unsigned opacity)
{
	const uint32_t *under;
	int x, y;

	if (g == NULL)
		return;
	under = g->under;
	for (y = g->y0; y < g->y1; y++) {
		uint32_t *row = p->pixels + (size_t)y * p->stride;

		for (x = g->x0; x < g->x1; x++, under++)
			if (row[x] != *under)
				row[x] = mixParts(*under, row[x], opacity);
	}
	wfree(g);
}

void W_PaintSetRect(WMPainter *p, int x, int y, unsigned width, unsigned height, uint32_t pixel)
{
	fillDevice(p, intersect(p->clip, wmkrect(x + p->ox, y + p->oy, width, height)), pixel, True);
}

/* --- shapes ------------------------------------------------------------ */

void WMPaintFillRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height)
{
	if (color == NULL || width == 0 || height == 0)
		return;
	fillPixel(p, x, y, width, height, W_ColorToPixel(color));
}

void WMPaintPoint(WMPainter *p, WMColor *color, int x, int y)
{
	plot(p, x, y, W_ColorToPixel(color));
}

void WMPaintLine(WMPainter *p, WMColor *color, int x1, int y1, int x2, int y2)
{
	uint32_t px = W_ColorToPixel(color);
	int dx, dy, sx, sy, err;

	if (y1 == y2) {
		if (x1 > x2) {
			int t = x1;

			x1 = x2;
			x2 = t;
		}
		fillPixel(p, x1, y1, (unsigned)(x2 - x1 + 1), 1, px);
		return;
	}
	if (x1 == x2) {
		if (y1 > y2) {
			int t = y1;

			y1 = y2;
			y2 = t;
		}
		fillPixel(p, x1, y1, 1, (unsigned)(y2 - y1 + 1), px);
		return;
	}
	dx = x2 > x1 ? x2 - x1 : x1 - x2;
	dy = -(y2 > y1 ? y2 - y1 : y1 - y2);
	sx = x1 < x2 ? 1 : -1;
	sy = y1 < y2 ? 1 : -1;
	err = dx + dy;
	for (;;) {
		int e2 = 2 * err;

		plot(p, x1, y1, px);
		if (x1 == x2 && y1 == y2)
			break;
		if (e2 >= dy) {
			err += dy;
			x1 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y1 += sy;
		}
	}
}

void WMPaintRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height)
{
	if (width == 0 || height == 0)
		return;
	WMPaintLine(p, color, x, y, x + (int)width - 1, y);
	WMPaintLine(p, color, x, y + (int)height - 1, x + (int)width - 1, y + (int)height - 1);
	WMPaintLine(p, color, x, y, x, y + (int)height - 1);
	WMPaintLine(p, color, x + (int)width - 1, y, x + (int)width - 1, y + (int)height - 1);
}

void W_PaintReliefWithColors(WMPainter *p, int x, int y, unsigned width, unsigned height,
			     WMReliefType relief, WMColor *black, WMColor *dark, WMColor *light,
			     WMColor *white)
{
	WMColor *bgc, *wgc, *lgc, *dgc;
	int w = (int)width, h = (int)height;

	if (width == 0 || height == 0)
		return;

	switch (relief) {
	case WRSimple:
		WMPaintRect(p, black, x, y, width, height);
		return;
	case WRRaised:
		bgc = black;
		dgc = dark;
		wgc = white;
		lgc = light;
		break;
	case WRSunken:
		wgc = dark;
		lgc = black;
		bgc = white;
		dgc = light;
		break;
	case WRPushed:
		lgc = wgc = black;
		dgc = bgc = white;
		break;
	case WRRidge:
		lgc = bgc = dark;
		dgc = wgc = white;
		break;
	case WRGroove:
		wgc = dgc = dark;
		lgc = bgc = white;
		break;
	default:
		return;
	}

	/* the same line order and extents as W_DrawReliefWithGC */
	WMPaintLine(p, wgc, x, y, x + w - 1, y);
	if (w > 2 && relief != WRRaised && relief != WRPushed)
		WMPaintLine(p, lgc, x + 1, y + 1, x + w - 3, y + 1);
	WMPaintLine(p, wgc, x, y, x, y + h - 1);
	if (h > 2 && relief != WRRaised && relief != WRPushed)
		WMPaintLine(p, lgc, x + 1, y + 1, x + 1, y + h - 3);

	WMPaintLine(p, bgc, x, y + h - 1, x + w - 1, y + h - 1);
	if (w > 2 && relief != WRPushed)
		WMPaintLine(p, dgc, x + 1, y + h - 2, x + w - 2, y + h - 2);
	WMPaintLine(p, bgc, x + w - 1, y, x + w - 1, y + h - 1);
	if (h > 2 && relief != WRPushed)
		WMPaintLine(p, dgc, x + w - 2, y + 1, x + w - 2, y + h - 2);
}

void WMPaintRelief(WMPainter *p, int x, int y, unsigned width, unsigned height,
		   WMReliefType relief)
{
	WMScreen *scr = p->screen;

	W_PaintReliefWithColors(p, x, y, width, height, relief, scr->black, scr->darkGray,
				scr->gray, scr->white);
}

/* 50% checker pattern, used for disabled and "mixed" states */
void WMPaintStipple(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height)
{
	uint32_t px = W_ColorToPixel(color);
	int i, j;

	for (j = 0; j < (int)height; j++)
		for (i = 0; i < (int)width; i++)
			if (((x + i) + (y + j)) % 2 == 1)	/* the 0xaa,0x55 bitmap of WINGs */
				plot(p, x + i, y + j, px);
}

/* the soft look's focus: a ring of the accent along the inside of a rounded rectangle */
void W_PaintFocusRing(WMPainter *p, int x, int y, unsigned width, unsigned height, double radius)
{
	W_PaintRoundRectOutline(p, W_ScalePixel(W_ColorToPixel(p->screen->accent), 0.75), x, y, width, height,
				radius, 2);
}

/* Dotted rectangle marking keyboard focus, in the mark of the palette (black, a gray with a theme). */
void W_PaintFocusRect(WMPainter *p, int x, int y, unsigned width, unsigned height)
{
	uint32_t px = W_ColorToPixel(p->screen->mark);
	int i;

	if (p->screen->look.soft) {
		W_PaintFocusRing(p, x, y, width, height, WMInterfaceCornerRadius(p->screen, WICSmall));
		return;
	}
	for (i = 0; i < (int)width; i += 2) {
		plot(p, x + i, y, px);
		plot(p, x + i, y + (int)height - 1, px);
	}
	for (i = 0; i < (int)height; i += 2) {
		plot(p, x, y + i, px);
		plot(p, x + (int)width - 1, y + i, px);
	}
}

/* Filled triangle: direction 0 up, 1 down, 2 left, 3 right. */
void W_PaintTriangle(WMPainter *p, WMColor *color, int x, int y, int size, int direction)
{
	int i;

	for (i = 0; i < size; i++) {
		int len = 2 * (size - i) - 1;

		switch (direction) {
		case 0:
			WMPaintLine(p, color, x + i, y + size - 1 - i, x + i + len - 1, y + size - 1 - i);
			break;
		case 1:
			WMPaintLine(p, color, x + i, y + i, x + i + len - 1, y + i);
			break;
		case 2:
			WMPaintLine(p, color, x + size - 1 - i, y + i, x + size - 1 - i, y + i + len - 1);
			break;
		default:
			WMPaintLine(p, color, x + i, y + i, x + i, y + i + len - 1);
			break;
		}
	}
}

void WMPaintColorSwatch(WMPainter *p, WMColor *color, int x, int y, unsigned width,
			unsigned height)
{
	if (color->alpha < 0xffff) {
		/* checkerboard under translucent colors */
		WMColor *light = WMCreateRGBColor(p->screen, 0xffff, 0xffff, 0xffff, True);
		WMColor *dark = WMCreateRGBColor(p->screen, 0xcccc, 0xcccc, 0xcccc, True);
		int i, j;

		for (j = 0; j < (int)height; j += 4)
			for (i = 0; i < (int)width; i += 4)
				WMPaintFillRect(p, ((i + j) / 4) % 2 ? dark : light, x + i, y + j,
						(unsigned)WMIN(4, (int)width - i), (unsigned)WMIN(4, (int)height - j));
		WMReleaseColor(light);
		WMReleaseColor(dark);
	}
	WMPaintFillRect(p, color, x, y, width, height);
}

/* --- images ----------------------------------------------------------- */

/* the pixel (x, y) of an image, premultiplied: r, g, b, a */
static void imagePixel(const RImage *img, int bpp, int x, int y, unsigned out[4])
{
	const unsigned char *s = img->data + ((size_t)y * (size_t)img->width + (size_t)x) * (size_t)bpp;
	unsigned a = bpp == 4 ? s[3] : 255;

	out[0] = s[0] * a;
	out[1] = s[1] * a;
	out[2] = s[2] * a;
	out[3] = a;
}

/*
 * The image at (u, v) of its area [sx, sx + width) x [sy, sy + height),
 * between its four nearest pixels (bilinear), premultiplied ARGB: a
 * picture at a zoom keeps its lines even instead of doubling some pixels
 * and not others.
 */
static uint32_t sampleImage(const RImage *img, int bpp, int sx, int sy, int width, int height, double u, double v)
{
	int x0 = (int)floor(u), y0 = (int)floor(v), x1, y1, k;
	double fx = u - x0, fy = v - y0, w00, w10, w01, w11, c[4];
	unsigned p00[4], p10[4], p01[4], p11[4];

	x1 = x0 + 1;
	y1 = y0 + 1;
	x0 = x0 < sx ? sx : x0 >= sx + width ? sx + width - 1 : x0;
	x1 = x1 < sx ? sx : x1 >= sx + width ? sx + width - 1 : x1;
	y0 = y0 < sy ? sy : y0 >= sy + height ? sy + height - 1 : y0;
	y1 = y1 < sy ? sy : y1 >= sy + height ? sy + height - 1 : y1;
	imagePixel(img, bpp, x0, y0, p00);
	imagePixel(img, bpp, x1, y0, p10);
	imagePixel(img, bpp, x0, y1, p01);
	imagePixel(img, bpp, x1, y1, p11);
	w00 = (1 - fx) * (1 - fy);
	w10 = fx * (1 - fy);
	w01 = (1 - fx) * fy;
	w11 = fx * fy;
	for (k = 0; k < 4; k++)
		c[k] = p00[k] * w00 + p10[k] * w10 + p01[k] * w01 + p11[k] * w11;
	/* the colors were multiplied by the alpha (0..255) once: back to 0..255 */
	return (uint32_t)(c[3] + 0.5) << 24 | (uint32_t)(c[0] / 255 + 0.5) << 16 | (uint32_t)(c[1] / 255 + 0.5) << 8 |
	       (uint32_t)(c[2] / 255 + 0.5);
}

/*
 * Blends the area (sx, sy, width, height) of an image at (x, y). At a
 * scale other than 1 each device pixel is taken between the image's
 * nearest pixels (bilinear).
 */
static void blitImage(WMPainter *p, RImage *img, int sx, int sy, unsigned width, unsigned height,
		      int x, int y)
{
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	int x0, y0, x1, y1, dx0, dy0, i, j;
	WMRect r;

	if (sx < 0) {
		x -= sx;
		width = (unsigned)WMAX(0, (int)width + sx);
		sx = 0;
	}
	if (sy < 0) {
		y -= sy;
		height = (unsigned)WMAX(0, (int)height + sy);
		sy = 0;
	}
	if (sx + (int)width > img->width)
		width = (unsigned)WMAX(0, img->width - sx);
	if (sy + (int)height > img->height)
		height = (unsigned)WMAX(0, img->height - sy);
	r = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, width, height));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	dx0 = W_PainterDevice(p, x + p->ox);	/* device position of image pixel (sx, sy) */
	dy0 = W_PainterDevice(p, y + p->oy);

	if (p->scale != 1.0) {
		for (j = y0; j < y1; j++) {
			uint32_t *d = p->pixels + (size_t)j * p->stride;
			double v = sy + (j - dy0 + 0.5) / p->scale - 0.5;

			for (i = x0; i < x1; i++) {
				uint32_t px = sampleImage(img, bpp, sx, sy, (int)width, (int)height,
							  sx + (i - dx0 + 0.5) / p->scale - 0.5, v);

				if ((px >> 24) == 0)
					continue;
				if (p->opacity < 255)
					px = scalePixel(px, p->opacity);
				d[i] = (px >> 24) == 255 ? px : blendOver(d[i], px);
			}
		}
		return;
	}
	for (j = y0; j < y1; j++) {
		int srcY = sy + (p->scale == 1.0 ? j - dy0 : (int)((j - dy0 + 0.5) / p->scale));
		uint32_t *d = p->pixels + (size_t)j * p->stride;

		if (srcY >= sy + (int)height)
			srcY = sy + (int)height - 1;
		for (i = x0; i < x1; i++) {
			int srcX = sx + (p->scale == 1.0 ? i - dx0 : (int)((i - dx0 + 0.5) / p->scale));
			const unsigned char *s;
			unsigned a;

			if (srcX >= sx + (int)width)
				srcX = sx + (int)width - 1;
			s = img->data + ((size_t)srcY * (size_t)img->width + (size_t)srcX) * (size_t)bpp;
			a = bpp == 4 ? s[3] : 255;
			if (a == 0)
				continue;
			if (p->opacity < 255)
				a = a * p->opacity / 255;
			if (a == 255)
				d[i] = 0xff000000u | ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2];	/* opaque: nothing to blend */
			else
				d[i] = blendOver(d[i], W_RGBAToPixel(s[0], s[1], s[2], a));
		}
	}
}

void WMPaintPixmapArea(WMPainter *p, WMPixmap *pixmap, int sx, int sy, unsigned width,
		       unsigned height, int x, int y)
{
	if (pixmap == NULL)
		return;
	blitImage(p, pixmap->image, sx, sy, width, height, x, y);
}

void W_PaintBarePixmap(WMPainter *p, WMPixmap *pixmap, int x, int y)
{
	if (pixmap == NULL)
		return;
	if (pixmap->draw) {
		pixmap->draw(p, x, y, pixmap->drawData);
		return;
	}
	/* at a zoom or a scale: made again at the size it takes there, painted one to one */
	if (p->scale != 1.0 && pixmap->render) {
		unsigned dw = W_ScaledLength((unsigned)pixmap->image->width, p->scale);
		unsigned dh = W_ScaledLength((unsigned)pixmap->image->height, p->scale);
		const uint32_t *px = W_PixmapAtDeviceSize(pixmap, dw, dh);

		if (px) {
			WMPaintDeviceARGB(p, px, dw, dh, dw, x, y);
			return;
		}
	}
	WMPaintPixmapArea(p, pixmap, 0, 0, (unsigned)pixmap->image->width,
			  (unsigned)pixmap->image->height, x, y);
}

/* --- the outline of the icons --- */

#define OUTLINE_ALPHA 0.45	/* as the docks' (docktile.c) */

/*
 * The line around the icon at the painter's scale: its shape spread by a
 * logical pixel, less the shape itself. Kept by the pixmap until it is
 * painted at another scale.
 */
static Bool makeOutline(WMPixmap *pix, double scale)
{
	unsigned lw = (unsigned)pix->image->width, lh = (unsigned)pix->image->height;
	int iw = (int)W_ScaledLength(lw, scale), ih = (int)W_ScaledLength(lh, scale);
	int r = WMAX(1, (int)floor(scale + 0.5)), w = iw + 2 * r, h = ih + 2 * r, i, j, di, dj;
	uint32_t *shape;
	WMPainter p;

	if (pix->outline && pix->outlineScale == scale)
		return True;
	free(pix->outline);
	pix->outline = NULL;
	if (iw <= 0 || ih <= 0 || iw > 2048 || ih > 2048)
		return False;
	shape = calloc((size_t)iw * (size_t)ih, sizeof(uint32_t));
	pix->outline = calloc((size_t)w * (size_t)h, 1);
	if (shape == NULL || pix->outline == NULL) {
		free(shape);
		free(pix->outline);
		pix->outline = NULL;
		return False;
	}
	W_InitPainterForScaledImage(&p, pix->screen, shape, lw, lh, (unsigned)iw, scale);
	p.devWidth = (unsigned)iw;
	p.devHeight = (unsigned)ih;
	W_PaintBarePixmap(&p, pix, 0, 0);
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++) {
			int x = i - r, y = j - r, own = 0;
			double spread = 0;

			if (x >= 0 && y >= 0 && x < iw && y < ih)
				own = (int)(shape[y * iw + x] >> 24);
			for (dj = -r; own < 255 && dj <= r; dj++)
				for (di = -r; di <= r; di++) {
					double near = r + 1 - sqrt(di * di + dj * dj), a;

					if (near <= 0 || x + di < 0 || y + dj < 0 || x + di >= iw || y + dj >= ih)
						continue;
					a = (shape[(y + dj) * iw + x + di] >> 24) * WMIN(near, 1.0);
					if (a > spread)
						spread = a;
				}
			if (spread > own)
				pix->outline[j * w + i] = (unsigned char)(spread - own);
		}
	free(shape);
	pix->outlineW = w;
	pix->outlineH = h;
	pix->outlineR = r;
	pix->outlineScale = scale;
	return True;
}

/* the line of an icon going to (x, y), when what is painted there is light on the whole */
static void paintOutline(WMPainter *p, WMPixmap *pix, int x, int y)
{
	int x0, y0, x1, y1, dx, dy, i, j;
	double sum = 0;
	long n = 0;
	WMRect r;

	if (!W_IconOutlineEnabled() || !makeOutline(pix, p->scale))
		return;
	/* a logical pixel more at each side: where the line goes */
	r = intersect(p->clip, wmkrect(x + p->ox - 1, y + p->oy - 1, (unsigned)pix->image->width + 2,
				       (unsigned)pix->image->height + 2));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	dx = W_PainterDevice(p, x + p->ox) - pix->outlineR;
	dy = W_PainterDevice(p, y + p->oy) - pix->outlineR;
	x0 = WMAX(x0, dx);
	y0 = WMAX(y0, dy);
	x1 = WMIN(x1, dx + pix->outlineW);
	y1 = WMIN(y1, dy + pix->outlineH);
	for (j = y0; j < y1; j++)
		for (i = x0; i < x1; i++) {
			uint32_t d = p->pixels[(size_t)j * p->stride + (size_t)i];

			if (pix->outline[(j - dy) * pix->outlineW + i - dx] == 0)
				continue;
			/* premultiplied: what is not painted yet counts as dark */
			sum += 0.2126 * ((d >> 16) & 0xff) + 0.7152 * ((d >> 8) & 0xff) + 0.0722 * (d & 0xff);
			n++;
		}
	if (n == 0 || sum / (double)n <= 0.5 * 255)
		return;
	for (j = y0; j < y1; j++)
		for (i = x0; i < x1; i++) {
			unsigned a = pix->outline[(j - dy) * pix->outlineW + i - dx];
			uint32_t *d = p->pixels + (size_t)j * p->stride + i;

			a = (unsigned)(a * OUTLINE_ALPHA * p->opacity / 255 + 0.5);
			if (a)
				*d = blendOver(*d, (uint32_t)a << 24);
		}
}

void WMPaintPixmap(WMPainter *p, WMPixmap *pixmap, int x, int y)
{
	if (pixmap == NULL)
		return;
	if (pixmap->outlined)
		paintOutline(p, pixmap, x, y);
	W_PaintBarePixmap(p, pixmap, x, y);
}

void WMPaintRImage(WMPainter *p, RImage *image, int x, int y)
{
	if (image == NULL)
		return;
	blitImage(p, image, 0, 0, (unsigned)image->width, (unsigned)image->height, x, y);
}

/*
 * Pixels already in the painter's own format, premultiplied ARGB32: no
 * conversion, the opaque ones copied (a canvas drawn by the program).
 */
void WMPaintARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height, unsigned stride,
		 int x, int y)
{
	int x0, y0, x1, y1, dx0, dy0, i, j;
	WMRect r;

	if (pixels == NULL || width == 0 || height == 0)
		return;
	r = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, width, height));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	dx0 = W_PainterDevice(p, x + p->ox);
	dy0 = W_PainterDevice(p, y + p->oy);
	for (j = y0; j < y1; j++) {
		int srcY = p->scale == 1.0 ? j - dy0 : (int)((j - dy0 + 0.5) / p->scale);
		uint32_t *d = p->pixels + (size_t)j * p->stride;
		const uint32_t *s;

		if (srcY >= (int)height)
			srcY = (int)height - 1;
		s = pixels + (size_t)srcY * stride;
		for (i = x0; i < x1; i++) {
			int srcX = p->scale == 1.0 ? i - dx0 : (int)((i - dx0 + 0.5) / p->scale);
			uint32_t v;

			if (srcX >= (int)width)
				srcX = (int)width - 1;
			v = s[srcX];
			if (p->opacity < 255) {
				unsigned o = p->opacity;

				v = ((((v >> 24) * o / 255) << 24)) | ((((v >> 16) & 0xff) * o / 255) << 16) |
				    ((((v >> 8) & 0xff) * o / 255) << 8) | ((v & 0xff) * o / 255);
			}
			d[i] = blendOver(d[i], v);
		}
	}
}

void WMPaintScaledARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height, unsigned stride,
		       int x, int y, unsigned dstWidth, unsigned dstHeight)
{
	int x0, y0, x1, y1, dx0, dy0, dx1, dy1, i, j;
	WMRect r;

	if (pixels == NULL || width == 0 || height == 0 || dstWidth == 0 || dstHeight == 0)
		return;
	r = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, dstWidth, dstHeight));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	dx0 = W_PainterDevice(p, x + p->ox);
	dy0 = W_PainterDevice(p, y + p->oy);
	dx1 = W_PainterDevice(p, x + p->ox + (int)dstWidth);
	dy1 = W_PainterDevice(p, y + p->oy + (int)dstHeight);
	if (dx1 <= dx0 || dy1 <= dy0)
		return;
	for (j = y0; j < y1; j++) {
		long srcY = (long)(j - dy0) * (long)height / (dy1 - dy0);
		uint32_t *d = p->pixels + (size_t)j * p->stride;
		const uint32_t *s;

		if (srcY >= (long)height)
			srcY = (long)height - 1;
		s = pixels + (size_t)srcY * stride;
		for (i = x0; i < x1; i++) {
			long srcX = (long)(i - dx0) * (long)width / (dx1 - dx0);
			uint32_t v;

			if (srcX >= (long)width)
				srcX = (long)width - 1;
			v = s[srcX];
			if (p->opacity < 255) {
				unsigned o = p->opacity;

				v = ((((v >> 24) * o / 255) << 24)) | ((((v >> 16) & 0xff) * o / 255) << 16) |
				    ((((v >> 8) & 0xff) * o / 255) << 8) | ((v & 0xff) * o / 255);
			}
			d[i] = blendOver(d[i], v);
		}
	}
}

double WMPainterDeviceScale(WMPainter *p)
{
	return p->scale;
}

/*
 * Pixels drawn at the device's resolution (the view's size times
 * WMPainterDeviceScale), copied one to one from (x, y) in view units: a
 * picture of the program's own stays sharp at any output scale or zoom.
 */
void WMPaintDeviceARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height,
		       unsigned stride, int x, int y)
{
	int x0, y0, x1, y1, dx0, dy0, i, j;
	unsigned lw, lh;
	WMRect r;

	if (pixels == NULL || width == 0 || height == 0)
		return;
	lw = (unsigned)ceil(width / p->scale);
	lh = (unsigned)ceil(height / p->scale);
	r = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, lw, lh));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &x0, &y0, &x1, &y1);
	dx0 = W_PainterDevice(p, x + p->ox);
	dy0 = W_PainterDevice(p, y + p->oy);
	for (j = y0; j < y1; j++) {
		uint32_t *d = p->pixels + (size_t)j * p->stride;
		const uint32_t *s;

		if (j - dy0 < 0 || j - dy0 >= (int)height)
			continue;
		s = pixels + (size_t)(j - dy0) * stride;
		for (i = x0; i < x1; i++) {
			uint32_t v;

			if (i - dx0 < 0 || i - dx0 >= (int)width)
				continue;
			v = s[i - dx0];
			if (p->opacity < 255) {
				unsigned o = p->opacity;

				v = ((((v >> 24) * o / 255) << 24)) | ((((v >> 16) & 0xff) * o / 255) << 16) |
				    ((((v >> 8) & 0xff) * o / 255) << 8) | ((v & 0xff) * o / 255);
			}
			d[i] = blendOver(d[i], v);
		}
	}
}

/* --- text -------------------------------------------------------------- */

void W_PaintGlyphs(WMPainter *p, WMFont *font, uint32_t color, int x, int baseline,
		   const char *text, int length)
{
	WMFont *f = W_ScaledFont(font, p->scale);
	int i, pen = W_PainterDevice(p, x + p->ox), base = W_PainterDevice(p, baseline + p->oy);
	int cx0, cy0, cx1, cy1;
	W_ShapedLine line;

	/* shaped (ligatures, the forms of Arabic letters) and in the order drawn (shape.c) */
	W_ShapeLine(f, text, length, &line);
	deviceRect(p, p->clip, &cx0, &cy0, &cx1, &cy1);
	for (i = 0; i < line.count; i++) {
		const W_Glyph *g = line.glyphs[i].glyph;

		if (g == NULL)
			continue;
		if (g->width > 0 && g->height > 0) {
			const unsigned char *alpha = g->alpha;
			int gx = pen + line.glyphs[i].x + line.glyphs[i].xOffset + g->xOffset;
			int gy = base - line.glyphs[i].yOffset + g->yOffset;
			int row, col;

			for (row = 0; row < g->height; row++) {
				int sy = gy + row;

				if (sy < cy0 || sy >= cy1)
					continue;
				for (col = 0; col < g->width; col++) {
					unsigned cov = alpha[row * g->width + col];
					int sx = gx + col;
					uint32_t *d;

					if (p->opacity < 255)
						cov = cov * p->opacity / 255;
					if (cov == 0 || sx < cx0 || sx >= cx1)
						continue;
					d = p->pixels + (size_t)sy * p->stride + (size_t)sx;
					if (g->argb) {
						/* a color glyph keeps its colors, whatever the text color */
						uint32_t px = g->argb[row * g->width + col];

						*d = blendOver(*d, p->opacity < 255 ? scalePixel(px, p->opacity) : px);
					} else {
						*d = blendOver(*d, scalePixel(color, cov));
					}
				}
			}
		}
	}
	W_FreeShapedLine(&line);
}

void WMPaintString(WMPainter *p, WMFont *font, WMColor *color, int x, int y,
		   const char *text, int length)
{
	if (text == NULL || font == NULL)
		return;
	if (length < 0)
		length = (int)strlen(text);
	W_PaintGlyphs(p, font, W_ColorToPixel(color), x, y + font->ascent, text, length);
}

/* a pixel's ring of outline around each letter: the text read over anything */
void WMPaintOutlinedString(WMPainter *p, WMFont *font, WMColor *color, WMColor *outline, int x, int y,
			   const char *text, int length)
{
	static const signed char ring[8][2] = { { -1, -1 }, { 0, -1 }, { 1, -1 }, { -1, 0 },
						{ 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };
	uint32_t px;
	int i;

	if (text == NULL || font == NULL)
		return;
	if (length < 0)
		length = (int)strlen(text);
	px = W_ColorToPixel(outline);
	for (i = 0; i < 8; i++)
		W_PaintGlyphs(p, font, px, x + ring[i][0], y + ring[i][1] + font->ascent, text, length);
	W_PaintGlyphs(p, font, W_ColorToPixel(color), x, y + font->ascent, text, length);
}

void WMPaintImageString(WMPainter *p, WMFont *font, WMColor *color, WMColor *background,
			int x, int y, const char *text, int length)
{
	if (length < 0)
		length = (int)strlen(text);
	WMPaintFillRect(p, background, x, y, (unsigned)WMWidthOfString(font, text, length),
			WMFontHeight(font));
	WMPaintString(p, font, color, x, y, text, length);
}

static int findNextWord(const char *text, int limit)
{
	int pos, len;

	len = (int)strcspn(text, " \t\n\r");
	pos = len + (int)strspn(text + len, " \t\n\r");
	if (pos > limit)
		pos = limit;
	return pos;
}

/* Bytes of `text` that fit in one line of `width` pixels (from wmisc.c). */
static int fitText(const char *text, WMFont *font, int width, int wrap)
{
	int i, w, beforecrlf, word1, word2;

	beforecrlf = (int)strcspn(text, "\n");
	if (!wrap || beforecrlf == 0)
		return beforecrlf;

	w = WMWidthOfString(font, text, beforecrlf);
	if (w <= width)
		return beforecrlf;

	word1 = 0;
	for (;;) {
		word2 = word1 + findNextWord(text + word1, beforecrlf - word1);
		if (word2 >= beforecrlf)
			break;
		w = WMWidthOfString(font, text, word2);
		if (w > width)
			break;
		word1 = word2;
	}

	i = word1;
	while (i < word2) {
		int next_i = i + wutf8_next(text + i, (size_t)(word2 - i));

		w = WMWidthOfString(font, text, next_i);
		if (w > width)
			break;
		i = next_i;
	}

	if (!isspace((unsigned char)text[i]) && word1 > 0) {
		i = word1;
	} else if (isspace((unsigned char)text[i]) && i < beforecrlf) {
		i++;
	}
	if (i == 0)	/* a single glyph wider than the line: keep progress */
		i = wutf8_next(text, (size_t)beforecrlf);
	return i;
}

int WMGetTextHeight(WMFont *font, const char *text, int width, Bool wrap)
{
	const char *ptr = text;
	int count, length = (int)strlen(text), h = 0, fheight = (int)WMFontHeight(font);

	while (length > 0) {
		count = fitText(ptr, font, width, wrap);
		h += fheight;
		if (isspace((unsigned char)ptr[count]))
			count++;
		ptr += count;
		length -= count;
	}
	return h;
}

void WMPaintText(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int width,
		 WMAlignment alignment, Bool wrap, const char *text, int length)
{
	const char *ptr = text;
	int fheight = (int)WMFontHeight(font);

	if (length < 0)
		length = (int)strlen(text);
	/* text written from right to left starts at the right: its natural side */
	if ((alignment == WALeft || alignment == WAJustified) && W_BidiNeeded(text, length) &&
	    W_BidiParagraphLevel(text, length) == 1)
		alignment = WARight;
	while (length > 0) {
		int count = fitText(ptr, font, width, wrap), lineWidth, lineX;

		if (count > length)
			count = length;
		lineWidth = WMWidthOfString(font, ptr, count);
		if (alignment == WALeft || alignment == WAJustified)
			lineX = x;
		else if (alignment == WARight)
			lineX = x + width - lineWidth;
		else
			lineX = x + (width - lineWidth) / 2;

		WMPaintString(p, font, color, lineX, y, ptr, count);

		if (wrap && ptr[count] != '\n')
			y += fheight;
		while (count < length && ptr[count] == '\n') {
			y += fheight;
			count++;
		}
		ptr += count;
		length -= count;
	}
}

int W_PaintFittingString(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *s)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	int len = (int)strlen(s), fit = 0, i = 0, ew;
	char *line;

	if (w <= 0 || len == 0)
		return 0;
	if (WMWidthOfString(font, s, len) <= w) {
		WMPaintString(p, font, color, x, y, s, len);
		return WMWidthOfString(font, s, len);
	}
	ew = WMWidthOfString(font, ellipsis, 3);
	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(s + i, (size_t)(len - i), &cp);

		if (n <= 0 || WMWidthOfString(font, s, i + n) > w - ew)
			break;
		i += n;
		fit = i;
	}
	line = wmalloc((size_t)fit + 4);
	memcpy(line, s, (size_t)fit);
	memcpy(line + fit, ellipsis, 4);
	WMPaintString(p, font, color, x, y, line, fit + 3);
	wfree(line);
	return WMWidthOfString(font, s, fit) + ew;
}

char *W_ElidedMiddle(WMFont *font, const char *text, int width)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	int len = (int)strlen(text), lo = 0, hi = len - 1;
	char *best;

	if (WMWidthOfString(font, text, len) <= width)
		return wstrdup(text);
	best = wstrdup(ellipsis);
	/* the most bytes kept that fit, half at each side, whole characters */
	while (lo < hi) {
		int keep = (lo + hi + 1) / 2;
		int head = W_GraphemeStart(text, len, keep / 2), tail = W_GraphemeStart(text, len, len - (keep - keep / 2));
		char *out = wstrprintf("%.*s%s%s", head, text, ellipsis, text + tail);

		if (WMWidthOfString(font, out, (int)strlen(out)) <= width) {
			wfree(best);
			best = out;
			lo = keep;
		} else {
			wfree(out);
			hi = keep - 1;
		}
	}
	return best;
}

void W_PaintTextAndImage(WMPainter *p, WMView *view, int wrap, WMColor *textColor,
			 WMFont *font, WMReliefType relief, W_BezelKind kind, const char *text,
			 WMAlignment alignment, WMPixmap *image, WMImagePosition position,
			 WMColor *backColor, int ofs)
{
	int ix, iy, x, y, w, h;
	int vw = (int)view->size.width, vh = (int)view->size.height;

	if (backColor)
		WMPaintFillRect(p, backColor, 0, 0, view->size.width, view->size.height);
	/* the soft look: a button's face lit from above (its corners rounded by the bezel, last) */
	if (view->screen->look.soft && kind == W_BezelButton && relief != WRFlat) {
		WMColor *own = backColor ? backColor : W_ViewPaintedBy(view)->backColor;
		uint32_t face = W_ColorToPixel(own ? own : view->screen->gray);

		W_PaintRoundRect(p, W_MixPixels(face, 0xffffffffu, 0.3), face, 0, 0, view->size.width, view->size.height,
				 W_BezelRadius(view->screen, kind, view->size.width, view->size.height));
	}

	if (relief == WRFlat) {
		x = 0;
		y = 0;
		w = vw;
		h = vh;
	} else {
		x = W_RELIEF_LEAD;
		y = W_RELIEF_LEAD;
		w = vw - W_RELIEF_SIZE;
		h = vh - W_RELIEF_SIZE;
	}

	if (position != WIPNoImage && image != NULL) {
		int iw = image->image->width, ih = image->image->height;

		switch (position) {
		case WIPOverlaps:
		case WIPImageOnly:
			ix = (vw - iw) / 2;
			iy = (vh - ih) / 2;
			break;
		case WIPLeft:
			ix = x;
			iy = y + (h - ih) / 2;
			x = x + iw + W_IMAGE_GAP;
			y = 0;
			w -= iw + W_IMAGE_GAP;
			break;
		case WIPRight:
			/* clear of the relief at the right edge */
			ix = vw - iw - x - W_IMAGE_RIGHT_GAP;
			iy = y + (h - ih) / 2;
			w -= iw + W_IMAGE_GAP + W_IMAGE_RIGHT_GAP;
			break;
		case WIPBelow:
			ix = (vw - iw) / 2;
			iy = h - ih;
			y = 0;
			h -= ih;
			break;
		case WIPAbove:
		default:
			ix = (vw - iw) / 2;
			iy = y;
			y = ih;
			h -= ih;
			break;
		}
		WMPaintPixmap(p, image, ix + ofs, iy + ofs);
	}

	if (position != WIPImageOnly && text != NULL && font != NULL) {
		int textHeight = WMGetTextHeight(font, text, w - 2 * W_TEXT_INSET, wrap);

		WMPaintText(p, font, textColor, x + ofs + W_TEXT_INSET, y + ofs + (h - textHeight) / 2,
			    w - 2 * W_TEXT_INSET,
			    alignment, wrap, text, (int)strlen(text));
	}

	W_PaintViewBezel(p, view, kind, 0, 0, view->size.width, view->size.height, relief);
}

/* Fills a polygon with the even-odd rule, sampling pixel centers. */
void W_PaintFillPolygon(WMPainter *p, WMColor *color, const WMPoint *pts, int n)
{
	int minY = pts[0].y, maxY = pts[0].y, i, y;
	uint32_t px = W_ColorToPixel(color);

	for (i = 1; i < n; i++) {
		minY = WMIN(minY, pts[i].y);
		maxY = WMAX(maxY, pts[i].y);
	}
	for (y = minY; y < maxY; y++) {
		double cy = y + 0.5, xs[64];
		int count = 0, a, b;

		for (i = 0; i < n && count < 64; i++) {
			const WMPoint *p0 = &pts[i], *p1 = &pts[(i + 1) % n];

			if ((p0->y <= cy && p1->y > cy) || (p1->y <= cy && p0->y > cy))
				xs[count++] = p0->x + (cy - p0->y) * (p1->x - p0->x) / (double)(p1->y - p0->y);
		}
		/* sort the crossings (few of them) */
		for (a = 1; a < count; a++)
			for (b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
				double t = xs[b];

				xs[b] = xs[b - 1];
				xs[b - 1] = t;
			}
		for (a = 0; a + 1 < count; a += 2) {
			int x0 = (int)(xs[a] + 0.5), x1 = (int)(xs[a + 1] + 0.5);

			if (x1 > x0)
				fillPixel(p, x0, y, (unsigned)(x1 - x0), 1, px);
		}
	}
}

WMRect WMPainterGetClip(WMPainter *p)
{
	WMRect r = p->clip;

	r.pos.x -= p->ox;
	r.pos.y -= p->oy;
	return r;
}

/*
 * Antialiased segment with round caps, `radius` thick on each side; a
 * disc when both ends meet. Logical coordinates, fractions allowed; the
 * coverage is computed per device pixel, so it stays smooth at any scale.
 */
void W_PaintCapsule(WMPainter *p, uint32_t color, double x0, double y0, double x1, double y1,
		    double radius)
{
	double s = p->scale;
	double ax = (x0 + p->ox) * s, ay = (y0 + p->oy) * s, bx = (x1 + p->ox) * s, by = (y1 + p->oy) * s;
	double r = radius * s, dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
	int cx0, cy0, cx1, cy1, px0, py0, px1, py1, x, y;

	deviceRect(p, p->clip, &cx0, &cy0, &cx1, &cy1);
	px0 = WMAX(cx0, (int)floor(WMIN(ax, bx) - r - 1));
	py0 = WMAX(cy0, (int)floor(WMIN(ay, by) - r - 1));
	px1 = WMIN(cx1, (int)ceil(WMAX(ax, bx) + r + 1));
	py1 = WMIN(cy1, (int)ceil(WMAX(ay, by) + r + 1));
	for (y = py0; y < py1; y++)
		for (x = px0; x < px1; x++) {
			double qx = x + 0.5 - ax, qy = y + 0.5 - ay, t = 0, ex, ey, cov;
			uint32_t *d;

			if (len2 > 0) {
				t = (qx * dx + qy * dy) / len2;
				t = t < 0 ? 0 : t > 1 ? 1 : t;
			}
			ex = qx - t * dx;
			ey = qy - t * dy;
			cov = r + 0.5 - sqrt(ex * ex + ey * ey);
			if (cov <= 0)
				continue;
			if (cov > 1)
				cov = 1;
			d = p->pixels + (size_t)y * p->stride + (size_t)x;
			*d = blendOver(*d, scalePixel(color, (unsigned)(cov * p->opacity + 0.5)));
		}
}

void WMPaintTriangle(WMPainter *p, WMColor *color, double x0, double y0, double x1, double y1, double x2,
		     double y2)
{
	double xy[6] = { x0, y0, x1, y1, x2, y2 };
	uint32_t c;

	if (color == NULL)
		return;
	c = W_ColorToPixel(color);
	W_PaintSmoothPolygon(p, xy, 3, c, c, 0, 0);
}

void WMPaintCapsule(WMPainter *p, WMColor *color, double x0, double y0, double x1, double y1,
		    double radius)
{
	if (color)
		W_PaintCapsule(p, W_ColorToPixel(color), x0, y0, x1, y1, radius);
}

void WMPainterSetOpacity(WMPainter *p, float opacity)
{
	p->opacity = opacity <= 0 ? 0 : opacity >= 1 ? 255 : (unsigned)(opacity * 255 + 0.5f);
}

float WMPainterGetOpacity(WMPainter *p)
{
	return p->opacity / 255.0f;
}

static uint32_t mixPixels(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	int shift;

	t = t < 0 ? 0 : t > 1 ? 1 : t;
	for (shift = 0; shift < 32; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

static Bool insidePolygon(const double *xy, int n, double x, double y)
{
	Bool in = False;
	int i, j;

	for (i = 0, j = n - 1; i < n; j = i++) {
		double xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];

		if ((yi > y) != (yj > y) && x < xi + (y - yi) * (xj - xi) / (yj - yi))
			in = !in;
	}
	return in;
}

/*
 * A polygon with smooth edges, at the resolution of the device: each pixel
 * covered in part (4 x 4 samples) blends in by how much. Points are view
 * units (x, y pairs, fractions allowed); the color goes from top at y0 to
 * bottom at y1.
 */
void W_PaintSmoothPolygon(WMPainter *p, const double *xy, int n, uint32_t top, uint32_t bottom, double y0,
			  double y1)
{
	double s = p->scale, minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9, dev[2 * 16];
	int cx0, cy0, cx1, cy1, px0, py0, px1, py1, x, y, i;

	if (n < 3 || n > 16)
		return;
	for (i = 0; i < n; i++) {
		dev[2 * i] = (xy[2 * i] + p->ox) * s;
		dev[2 * i + 1] = (xy[2 * i + 1] + p->oy) * s;
		minX = WMIN(minX, dev[2 * i]);
		maxX = WMAX(maxX, dev[2 * i]);
		minY = WMIN(minY, dev[2 * i + 1]);
		maxY = WMAX(maxY, dev[2 * i + 1]);
	}
	deviceRect(p, p->clip, &cx0, &cy0, &cx1, &cy1);
	px0 = WMAX(cx0, (int)floor(minX));
	py0 = WMAX(cy0, (int)floor(minY));
	px1 = WMIN(cx1, (int)ceil(maxX));
	py1 = WMIN(cy1, (int)ceil(maxY));
	for (y = py0; y < py1; y++) {
		double t = y1 > y0 ? ((y + 0.5) / s - p->oy - y0) / (y1 - y0) : 0;
		uint32_t color = mixPixels(top, bottom, t);

		for (x = px0; x < px1; x++) {
			int hits = 0, sx, sy;
			uint32_t *d;

			for (sy = 0; sy < 4; sy++)
				for (sx = 0; sx < 4; sx++)
					hits += insidePolygon(dev, n, x + (sx + 0.5) / 4.0, y + (sy + 0.5) / 4.0);
			if (hits == 0)
				continue;
			d = p->pixels + (size_t)y * p->stride + (size_t)x;
			*d = blendOver(*d, scalePixel(color, (unsigned)(hits * p->opacity / 16)));
		}
	}
}

/*
 * A sunken disc smoothed at the device's scale: its rim (a logical pixel)
 * from the shadow at the top left to the light at the bottom right, the
 * bowl between the dark and the light more softly.
 */
void W_PaintSunkenDisc(WMPainter *p, double cx, double cy, double r, const uint32_t tones[4])
{
	double s = p->scale, dcx = (cx + p->ox) * s, dcy = (cy + p->oy) * s, dr = r * s;
	double inner = 1.0 - WMAX(1.0, s) / dr;
	int cx0, cy0, cx1, cy1, px0, py0, px1, py1, x, y;

	if (dr <= 0)
		return;
	deviceRect(p, p->clip, &cx0, &cy0, &cx1, &cy1);
	px0 = WMAX(cx0, (int)floor(dcx - dr));
	py0 = WMAX(cy0, (int)floor(dcy - dr));
	px1 = WMIN(cx1, (int)ceil(dcx + dr));
	py1 = WMIN(cy1, (int)ceil(dcy + dr));
	for (y = py0; y < py1; y++) {
		for (x = px0; x < px1; x++) {
			double sum[4] = { 0, 0, 0, 0 };
			int hits = 0, sx, sy, k;
			uint32_t color = 0, *d;

			for (sy = 0; sy < 4; sy++) {
				for (sx = 0; sx < 4; sx++) {
					double dx = (x + (sx + 0.5) / 4.0 - dcx) / dr, dy = (y + (sy + 0.5) / 4.0 - dcy) / dr;
					double d2 = dx * dx + dy * dy, v = (dx + dy) / sqrt(2.0);
					int rim = d2 > inner * inner;
					uint32_t c;

					if (d2 > 1.0)
						continue;
					if (v >= 0)
						c = mixPixels(tones[1], tones[0], rim ? v * 1.6 : v * 0.9);
					else
						c = mixPixels(tones[1], rim ? tones[3] : tones[2], rim ? -v * 1.6 : -v * 0.8);
					for (k = 0; k < 4; k++)
						sum[k] += (c >> (8 * k)) & 0xff;
					hits++;
				}
			}
			if (hits == 0)
				continue;
			for (k = 0; k < 4; k++)
				color |= (uint32_t)(sum[k] / hits + 0.5) << (8 * k);
			d = p->pixels + (size_t)y * p->stride + (size_t)x;
			*d = blendOver(*d, scalePixel(color, (unsigned)(hits * p->opacity / 16)));
		}
	}
}

static void paintShaded(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data, int n);

void W_PaintShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data)
{
	paintShaded(p, x, y, width, height, shade, data, 4);
}

void W_PaintSmoothShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data)
{
	paintShaded(p, x, y, width, height, shade, data, 1);
}

/* n x n samples per device pixel */
static void paintShaded(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data, int n)
{
	double s = p->scale;
	int cx0, cy0, cx1, cy1, px0, py0, px1, py1, dx, dy;
	WMRect r;

	if (width <= 0 || height <= 0)
		return;
	r = intersect(p->clip, wmkrect(x + p->ox, y + p->oy, (unsigned)width, (unsigned)height));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &cx0, &cy0, &cx1, &cy1);
	px0 = cx0;
	py0 = cy0;
	px1 = cx1;
	py1 = cy1;
	for (dy = py0; dy < py1; dy++) {
		for (dx = px0; dx < px1; dx++) {
			double sum[4] = { 0, 0, 0, 0 };
			uint32_t color = 0, *d;
			int sx, sy, k;

			for (sy = 0; sy < n; sy++) {
				for (sx = 0; sx < n; sx++) {
					double u = (dx + (sx + 0.5) / n) / s - p->ox - x;
					double v = (dy + (sy + 0.5) / n) / s - p->oy - y;
					uint32_t c = shade(u, v, data);

					for (k = 0; k < 4; k++)
						sum[k] += (c >> (8 * k)) & 0xff;
				}
			}
			for (k = 0; k < 4; k++)
				color |= (uint32_t)(sum[k] / (n * n) + 0.5) << (8 * k);
			if ((color >> 24) == 0)
				continue;
			d = p->pixels + (size_t)dy * p->stride + (size_t)dx;
			*d = blendOver(*d, p->opacity >= 255 ? color : scalePixel(color, p->opacity));
		}
	}
}

/*
 * W_PaintShader through a cache of the device pixels: shaded again only
 * when the scale, the rounding of the position to device pixels or the key
 * (the colors the shader depends on) change.
 */
void W_PaintCachedShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade,
			 void *data, W_ShaderCache *cache, uint32_t key)
{
	double s = p->scale;
	int lx = x + p->ox, ly = y + p->oy;
	int d0x = W_PainterDevice(p, lx), d0y = W_PainterDevice(p, ly);
	int dw = W_PainterDevice(p, lx + width) - d0x, dh = W_PainterDevice(p, ly + height) - d0y;
	double ex = d0x - lx * s, ey = d0y - ly * s;
	int cx0, cy0, cx1, cy1, i, j;
	WMRect r;

	if (width <= 0 || height <= 0 || dw <= 0 || dh <= 0)
		return;
	if (cache->pixels == NULL || cache->scale != s || cache->ex != ex || cache->ey != ey ||
	    cache->width != dw || cache->height != dh || cache->key != key) {
		cache->pixels = wrealloc(cache->pixels, (size_t)dw * (size_t)dh * sizeof(uint32_t));
		cache->scale = s;
		cache->ex = ex;
		cache->ey = ey;
		cache->width = dw;
		cache->height = dh;
		cache->key = key;
		for (j = 0; j < dh; j++) {
			for (i = 0; i < dw; i++) {
				double sum[4] = { 0, 0, 0, 0 };
				uint32_t color = 0;
				int sx, sy, k;

				for (sy = 0; sy < 4; sy++) {
					for (sx = 0; sx < 4; sx++) {
						uint32_t c = shade((i + ex + (sx + 0.5) / 4) / s,
								   (j + ey + (sy + 0.5) / 4) / s, data);

						for (k = 0; k < 4; k++)
							sum[k] += (c >> (8 * k)) & 0xff;
					}
				}
				for (k = 0; k < 4; k++)
					color |= (uint32_t)(sum[k] / 16 + 0.5) << (8 * k);
				cache->pixels[(size_t)j * dw + i] = color;
			}
		}
	}
	r = intersect(p->clip, wmkrect(lx, ly, (unsigned)width, (unsigned)height));
	if (r.size.width == 0 || r.size.height == 0)
		return;
	deviceRect(p, r, &cx0, &cy0, &cx1, &cy1);
	for (j = WMAX(cy0, d0y); j < WMIN(cy1, d0y + dh); j++) {
		const uint32_t *src = cache->pixels + (size_t)(j - d0y) * dw - d0x;
		uint32_t *d = p->pixels + (size_t)j * p->stride;

		for (i = WMAX(cx0, d0x); i < WMIN(cx1, d0x + dw); i++) {
			uint32_t color = src[i];

			if ((color >> 24) == 0)
				continue;
			d[i] = blendOver(d[i], p->opacity >= 255 ? color : scalePixel(color, p->opacity));
		}
	}
}

void W_PaintBlendRect(WMPainter *p, int x, int y, unsigned width, unsigned height, uint32_t pixel)
{
	fillPixel(p, x, y, width, height, pixel);
}

/* --- painters on pixels of the caller --------------------------------- */

WMPainter *WMCreateImagePainter(WMScreen *scr, uint32_t *pixels, unsigned width, unsigned height,
				unsigned stride, double scale)
{
	WMPainter *p = wmalloc(sizeof(WMPainter));

	W_InitPainterForScaledImage(p, scr, pixels, width, height, stride, scale);
	p->devWidth = W_ScaledLength(width, scale);
	p->devHeight = W_ScaledLength(height, scale);
	return p;
}

void WMDestroyPainter(WMPainter *painter)
{
	wfree(painter);
}

void WMPaintReliefWithColors(WMPainter *p, int x, int y, unsigned width, unsigned height,
			     WMReliefType relief, WMColor *black, WMColor *dark, WMColor *light, WMColor *white)
{
	W_PaintReliefWithColors(p, x, y, width, height, relief, black, dark, light, white);
}

/* --- views in colors of their own ------------------------------------------ */

static W_View *paintedBy(W_View *view)
{
	while (view && view->flags.transparent && view->parent)
		view = view->parent;
	return view;
}

Bool W_ViewHasOwnColor(W_View *view)
{
	WMScreen *scr = view->screen;

	view = paintedBy(view);
	return scr->themed && view && view->backColor && !view->backImage && view->backColor != scr->gray &&
	       view->backColor != scr->control && view->backColor != scr->base;
}

WMColor *W_ViewTextColor(W_View *view)
{
	WMScreen *scr = view->screen;
	WMColor *c;

	if (!W_ViewHasOwnColor(view))
		return scr->text;
	c = paintedBy(view)->backColor;
	return (c->red >> 8) * 299 + (c->green >> 8) * 587 + (c->blue >> 8) * 114 < 128 * 1000 ? scr->nextWhite
												: scr->nextBlack;
}

void W_PaintViewRelief(WMPainter *p, W_View *view, int x, int y, unsigned width, unsigned height,
		       WMReliefType relief)
{
	WMScreen *scr = view->screen;

	if (W_ViewHasOwnColor(view))
		W_PaintReliefWithColors(p, x, y, width, height, relief, scr->nextBlack, scr->nextDarkGray,
					paintedBy(view)->backColor, scr->nextWhite);
	else
		WMPaintRelief(p, x, y, width, height, relief);
}

/* --- rounded rectangles (the soft look) -------------------------------- */

/*
 * How much of the device pixel centered at (px, py) a rectangle with
 * rounded corners covers, 0 to 1: its signed distance, half a pixel of
 * smoothing on each side of the edge. All in device pixels.
 */
static double roundCoverage(double px, double py, double cx, double cy, double hw, double hh, double r)
{
	double qx = fabs(px - cx) - (hw - r), qy = fabs(py - cy) - (hh - r);
	double ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
	double d = sqrt(ox * ox + oy * oy) + WMIN(WMAX(qx, qy), 0.0) - r;

	return d <= -0.5 ? 1.0 : d >= 0.5 ? 0.0 : 0.5 - d;
}

typedef struct {
	double cx, cy, hw, hh, r;
} RoundShape;

/* a logical rectangle (fractions allowed) and its radius, in device pixels */
static Bool roundShape(WMPainter *p, double x, double y, double w, double h, double r, RoundShape *s)
{
	double sc = p->scale;

	if (w <= 0 || h <= 0)
		return False;
	s->hw = w * sc / 2;
	s->hh = h * sc / 2;
	s->cx = (x + p->ox) * sc + s->hw;
	s->cy = (y + p->oy) * sc + s->hh;
	s->r = W_CLAMP(r * sc, 0, WMIN(s->hw, s->hh));
	return True;
}

/* the device pixels of a shape, clipped: False when none */
static Bool roundBounds(WMPainter *p, const RoundShape *s, double grow, int *x0, int *y0, int *x1, int *y1)
{
	int cx0, cy0, cx1, cy1;

	deviceRect(p, p->clip, &cx0, &cy0, &cx1, &cy1);
	*x0 = WMAX(cx0, (int)floor(s->cx - s->hw - grow));
	*y0 = WMAX(cy0, (int)floor(s->cy - s->hh - grow));
	*x1 = WMIN(cx1, (int)ceil(s->cx + s->hw + grow));
	*y1 = WMIN(cy1, (int)ceil(s->cy + s->hh + grow));
	return *x0 < *x1 && *y0 < *y1;
}

static inline void blendCoverage(WMPainter *p, int x, int y, uint32_t color, double cov)
{
	uint32_t *d;

	if (cov <= 0)
		return;
	d = p->pixels + (size_t)y * p->stride + (size_t)x;
	*d = blendOver(*d, scalePixel(color, (unsigned)(W_CLAMP(cov, 0, 1) * p->opacity + 0.5)));
}

/*
 * A rectangle with rounded corners, filled from `top` at its top to
 * `bottom` at its bottom (premultiplied pixels; the same for one color).
 */
void W_PaintRoundRect(WMPainter *p, uint32_t top, uint32_t bottom, double x, double y, double w, double h,
		      double r)
{
	RoundShape s;
	int x0, y0, x1, y1, i, j;

	if (!roundShape(p, x, y, w, h, r, &s) || !roundBounds(p, &s, 1, &x0, &y0, &x1, &y1))
		return;
	for (j = y0; j < y1; j++) {
		double t = (j + 0.5 - (s.cy - s.hh)) / (2 * s.hh);
		uint32_t color = top == bottom ? top : mixPixels(top, bottom, t);

		for (i = x0; i < x1; i++)
			blendCoverage(p, i, j, color, roundCoverage(i + 0.5, j + 0.5, s.cx, s.cy, s.hw, s.hh, s.r));
	}
}

/* the line along the inside of a rounded rectangle, `width` logical pixels wide */
void W_PaintRoundRectOutline(WMPainter *p, uint32_t color, double x, double y, double w, double h, double r,
			     double width)
{
	RoundShape s;
	double in;
	int x0, y0, x1, y1, i, j;

	if (width <= 0 || !roundShape(p, x, y, w, h, r, &s) || !roundBounds(p, &s, 1, &x0, &y0, &x1, &y1))
		return;
	in = width * p->scale;
	for (j = y0; j < y1; j++) {
		for (i = x0; i < x1; i++) {
			double outer = roundCoverage(i + 0.5, j + 0.5, s.cx, s.cy, s.hw, s.hh, s.r);
			double inner = 0;

			if (outer <= 0)
				continue;
			if (s.hw > in && s.hh > in)
				inner = roundCoverage(i + 0.5, j + 0.5, s.cx, s.cy, s.hw - in, s.hh - in,
						      WMAX(s.r - in, 0));
			blendCoverage(p, i, j, color, outer - inner);
		}
	}
}

/*
 * The four corners of a rectangle outside its rounding, in `color`: what
 * was painted there (a face, a border of the classic size) gives way to
 * the color behind the shape.
 */
void W_PaintRoundCorners(WMPainter *p, uint32_t color, double x, double y, double w, double h, double r)
{
	RoundShape s;
	int x0, y0, x1, y1, i, j, k;

	if (!roundShape(p, x, y, w, h, r, &s) || s.r <= 0 || !roundBounds(p, &s, 0, &x0, &y0, &x1, &y1))
		return;
	for (k = 0; k < 4; k++) {
		/* each corner's square of side r */
		double sx = k & 1 ? s.cx + s.hw - s.r : s.cx - s.hw, sy = k & 2 ? s.cy + s.hh - s.r : s.cy - s.hh;
		int a0 = WMAX(x0, (int)floor(sx)), b0 = WMAX(y0, (int)floor(sy));
		int a1 = WMIN(x1, (int)ceil(sx + s.r)), b1 = WMIN(y1, (int)ceil(sy + s.r));

		for (j = b0; j < b1; j++)
			for (i = a0; i < a1; i++)
				blendCoverage(p, i, j, color, 1.0 - roundCoverage(i + 0.5, j + 0.5, s.cx, s.cy, s.hw, s.hh, s.r));
	}
}

void WMPaintRoundRect(WMPainter *p, WMColor *color, double x, double y, double width, double height, double radius)
{
	uint32_t c;

	if (color == NULL)
		return;
	c = W_ColorToPixel(color);
	W_PaintRoundRect(p, c, c, x, y, width, height, radius);
}

void WMPaintRoundRectOutline(WMPainter *p, WMColor *color, double x, double y, double width, double height,
			     double radius, double lineWidth)
{
	if (color)
		W_PaintRoundRectOutline(p, W_ColorToPixel(color), x, y, width, height, radius, lineWidth);
}

uint32_t W_MixPixels(uint32_t a, uint32_t b, double t)
{
	return mixPixels(a, b, t);
}

uint32_t W_ScalePixel(uint32_t px, double alpha)
{
	return scalePixel(px, (unsigned)(W_CLAMP(alpha, 0, 1) * 255 + 0.5));
}

/* the view whose color shows under a view drawn transparent */
W_View *W_ViewPaintedBy(W_View *view)
{
	return paintedBy(view);
}

/*
 * The four corners of a rectangle outside its rounding made transparent:
 * a surface of its own (a frame's bar, a menu) shows what is under it
 * there. A rectangle reaching past the painter rounds only the corners
 * inside it.
 */
void W_ClearRoundCorners(WMPainter *p, double x, double y, double w, double h, double r)
{
	RoundShape s;
	int x0, y0, x1, y1, i, j, k;

	if (!roundShape(p, x, y, w, h, r, &s) || s.r <= 0 || !roundBounds(p, &s, 0, &x0, &y0, &x1, &y1))
		return;
	for (k = 0; k < 4; k++) {
		double sx = k & 1 ? s.cx + s.hw - s.r : s.cx - s.hw, sy = k & 2 ? s.cy + s.hh - s.r : s.cy - s.hh;
		int a0 = WMAX(x0, (int)floor(sx)), b0 = WMAX(y0, (int)floor(sy));
		int a1 = WMIN(x1, (int)ceil(sx + s.r)), b1 = WMIN(y1, (int)ceil(sy + s.r));

		for (j = b0; j < b1; j++) {
			for (i = a0; i < a1; i++) {
				double cov = roundCoverage(i + 0.5, j + 0.5, s.cx, s.cy, s.hw, s.hh, s.r);
				uint32_t *d = p->pixels + (size_t)j * p->stride + (size_t)i;

				if (cov < 1)
					*d = scalePixel(*d, (unsigned)(cov * 255 + 0.5));
			}
		}
	}
}


/*
 * What lies under the corners of a rounded view, kept before it paints and
 * put back after outside its curve: the view inside another shows what is
 * behind it there (a picture, a gradient), not one color.
 */
struct W_RoundCorners {
	RoundShape s;
	int x0[4], y0[4], x1[4], y1[4];
	uint32_t *px;
};

W_RoundCorners *W_SaveRoundCorners(WMPainter *p, double w, double h, double r)
{
	W_RoundCorners *c;
	int x0, y0, x1, y1, k, i, j;
	size_t n = 0;
	RoundShape s;

	if (!roundShape(p, 0, 0, w, h, r, &s) || s.r <= 0 || !roundBounds(p, &s, 0, &x0, &y0, &x1, &y1))
		return NULL;
	c = wmalloc(sizeof(*c));
	c->s = s;
	for (k = 0; k < 4; k++) {
		double sx = k & 1 ? s.cx + s.hw - s.r : s.cx - s.hw, sy = k & 2 ? s.cy + s.hh - s.r : s.cy - s.hh;

		c->x0[k] = WMAX(x0, (int)floor(sx));
		c->y0[k] = WMAX(y0, (int)floor(sy));
		c->x1[k] = WMAX(c->x0[k], WMIN(x1, (int)ceil(sx + s.r)));
		c->y1[k] = WMAX(c->y0[k], WMIN(y1, (int)ceil(sy + s.r)));
		n += (size_t)(c->x1[k] - c->x0[k]) * (size_t)(c->y1[k] - c->y0[k]);
	}
	c->px = wmalloc(n ? n * sizeof(uint32_t) : 1);
	n = 0;
	for (k = 0; k < 4; k++)
		for (j = c->y0[k]; j < c->y1[k]; j++)
			for (i = c->x0[k]; i < c->x1[k]; i++)
				c->px[n++] = p->pixels[(size_t)j * p->stride + (size_t)i];
	return c;
}

void W_RestoreRoundCorners(WMPainter *p, W_RoundCorners *c)
{
	const RoundShape *s;
	int k, i, j;
	size_t n = 0;

	if (c == NULL)
		return;
	s = &c->s;
	for (k = 0; k < 4; k++) {
		for (j = c->y0[k]; j < c->y1[k]; j++) {
			for (i = c->x0[k]; i < c->x1[k]; i++, n++) {
				double cov = roundCoverage(i + 0.5, j + 0.5, s->cx, s->cy, s->hw, s->hh, s->r);
				uint32_t *d = p->pixels + (size_t)j * p->stride + (size_t)i;

				if (cov <= 0)
					*d = c->px[n];
				else if (cov < 1)
					*d = W_MixPixels(c->px[n], *d, cov);
			}
		}
	}
	wfree(c->px);
	wfree(c);
}

/*
 * The shadow of a window with corners of radius r, for the compositor to cut
 * in pieces (WBackend.h): a size x size picture, the window's shape the
 * middle of it, extent pixels from each side; black falling off from its
 * edge as a gaussian, alpha at the edge, nothing at extent pixels; nothing
 * under the shape itself (a window drawn translucent stays clear). Drawn
 * once per radius and depth, not per frame.
 */
void WMPaintWindowShadow(uint32_t *pixels, int size, size_t stride, int extent, double r, double alpha)
{
	double c = size / 2.0, h = c - extent, sigma = extent / 2.5;
	int x, y;

	if (extent <= 0 || h <= 0)
		return;
	r = WMIN(r, h);
	for (y = 0; y < size; y++) {
		uint32_t *row = pixels + (size_t)y * stride;

		for (x = 0; x < size; x++) {
			double qx = fabs(x + 0.5 - c) - (h - r), qy = fabs(y + 0.5 - c) - (h - r);
			double ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
			double d = sqrt(ox * ox + oy * oy) + WMIN(WMAX(qx, qy), 0.0) - r;
			double outside = d <= -0.5 ? 0 : d >= 0.5 ? 1 : d + 0.5;
			double a = alpha * exp(-(d > 0 ? d * d : 0) / (2 * sigma * sigma)) * outside;

			if (d >= extent)
				a = 0;
			row[x] = (uint32_t)(a * 255 + 0.5) << 24;	/* black, premultiplied */
		}
	}
}

/* the pixels of the rectangle made the color, its alpha too: not blended over what was there
 * (a translucent background, painted again and again, stays as translucent) */
void WMPaintSetRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height)
{
	if (color == NULL || width == 0 || height == 0)
		return;
	W_PaintSetRect(p, x, y, width, height, W_ColorToPixel(color));
}
