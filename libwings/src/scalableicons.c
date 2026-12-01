/*
 * scalableicons.c -- icons drawn where they are painted
 *
 * An icon of the theme (or libwings' own) made again at the resolution of
 * the device it is painted on, the output scale times the zoom of the
 * window: sharp at any scale and with large text, never an image of 20
 * pixels stretched. A symbolic one is its shape alone, in the ink of the
 * text of the palette at the moment it is painted: on a dark theme light,
 * on a light one dark, and again when the theme changes, whatever color the
 * theme's file has (GTK recolors its symbolic icons the same way). The
 * image of the pixmap (size x size) stays for what measures it. A symbolic
 * icon libwings draws itself is its own, the same in every theme.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <string.h>

typedef struct {
	WMScreen *scr;
	char *name;
	int size;
	Bool symbolic;	/* the shape alone, in the ink of the text */
	Bool dimmed;	/* for a control disabled */
	/* the picture at the device's resolution, until the scale or the colors change */
	double scale;
	uint32_t key;
	uint32_t *pixels;	/* premultiplied ARGB */
	int width, height;
} ScalableIcon;

/*
 * The picture: a symbolic one libwings draws itself under that name is its
 * own (the same in every theme, a set drawn together), else the theme's
 */
static RImage *renderIcon(const char *name, int size, Bool symbolic, const RIconColors *colors)
{
	if (symbolic && WMHasBuiltinIcon(name))
		return WMRenderBuiltinIconInColors(name, size, colors);
	return W_RenderIconNamed(name, size, colors);
}

static void colorsOf(WMScreen *scr, Bool dimmed, RIconColors *colors)
{
	colors->text = WMGetRColorFromColor(dimmed ? scr->disabledText : scr->text);
	colors->background = WMGetRColorFromColor(scr->gray);
	colors->highlight = WMGetRColorFromColor(scr->selected);
	colors->highlightedText = WMGetRColorFromColor(scr->selectedText);
	colors->accent = WMGetRColorFromColor(scr->accent);
}

static uint32_t keyOf(const RIconColors *c)
{
	const RColor *all[] = { &c->text, &c->background, &c->highlight, &c->highlightedText, &c->accent };
	uint32_t h = 2166136261u;
	size_t i;

	for (i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		h = (h ^ all[i]->red) * 16777619u;
		h = (h ^ all[i]->green) * 16777619u;
		h = (h ^ all[i]->blue) * 16777619u;
	}
	return h;
}

/* the image as premultiplied ARGB; symbolic: every pixel in the ink, its coverage kept */
static uint32_t *toDevicePixels(RImage *img, Bool symbolic, Bool dimmed, RColor ink)
{
	size_t i, n = (size_t)img->width * (size_t)img->height;
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	uint32_t *out = wmalloc(n * sizeof(uint32_t));

	if (dimmed && !symbolic)
		RDimImage(img, 0.5f);
	for (i = 0; i < n; i++) {
		const unsigned char *s = img->data + i * (size_t)bpp;
		unsigned a = bpp == 4 ? s[3] : 255, r = s[0], g = s[1], b = s[2];

		if (symbolic) {
			r = ink.red;
			g = ink.green;
			b = ink.blue;
		}
		out[i] = (uint32_t)a << 24 | (r * a / 255) << 16 | (g * a / 255) << 8 | (b * a / 255);
	}
	return out;
}

static void drawScalable(WMPainter *p, int x, int y, void *data)
{
	ScalableIcon *icon = data;
	double s = WMPainterDeviceScale(p);
	int d = (int)floor(icon->size * (s > 0 ? s : 1.0) + 0.5);
	RIconColors colors;
	uint32_t key;

	colorsOf(icon->scr, icon->dimmed, &colors);
	key = keyOf(&colors);
	if (icon->pixels == NULL || icon->scale != s || icon->key != key) {
		RImage *img = renderIcon(icon->name, d > 0 ? d : 1, icon->symbolic, &colors);

		wfree(icon->pixels);
		icon->pixels = NULL;
		icon->scale = s;
		icon->key = key;
		if (img == NULL)
			return;
		icon->pixels = toDevicePixels(img, icon->symbolic, icon->dimmed, colors.text);
		icon->width = img->width;
		icon->height = img->height;
		RReleaseImage(img);
	}
	WMPaintDeviceARGB(p, icon->pixels, (unsigned)icon->width, (unsigned)icon->height, (unsigned)icon->width, x, y);
}

static void freeScalable(void *data)
{
	ScalableIcon *icon = data;

	wfree(icon->pixels);
	wfree(icon->name);
	wfree(icon);
}

static WMPixmap *createScalable(WMScreen *scr, const char *name, int size, Bool symbolic, Bool dimmed)
{
	ScalableIcon *icon;
	RIconColors colors;
	RImage *img;
	WMPixmap *pix;

	if (scr == NULL || name == NULL || size <= 0)
		return NULL;
	colorsOf(scr, dimmed, &colors);
	img = renderIcon(name, size, symbolic, &colors);
	if (img == NULL)
		return NULL;
	{
		/* the image (for what reads it rather than paints it) as it is drawn at a scale of 1 */
		uint32_t *px = toDevicePixels(img, symbolic, dimmed, colors.text);
		size_t i, n = (size_t)img->width * (size_t)img->height;
		RImage *rgba = RCreateImage((unsigned)img->width, (unsigned)img->height, 1);

		for (i = 0; rgba && i < n; i++) {
			unsigned a = px[i] >> 24;

			rgba->data[i * 4 + 0] = (unsigned char)(a ? ((px[i] >> 16) & 0xff) * 255 / a : 0);
			rgba->data[i * 4 + 1] = (unsigned char)(a ? ((px[i] >> 8) & 0xff) * 255 / a : 0);
			rgba->data[i * 4 + 2] = (unsigned char)(a ? (px[i] & 0xff) * 255 / a : 0);
			rgba->data[i * 4 + 3] = (unsigned char)a;
		}
		wfree(px);
		RReleaseImage(img);
		if (rgba == NULL)
			return NULL;
		pix = WMCreatePixmapFromRImage(scr, rgba, 0);
		RReleaseImage(rgba);
	}
	if (pix == NULL)
		return NULL;
	icon = wmalloc(sizeof(*icon));
	icon->scr = scr;
	icon->name = wstrdup(name);
	icon->size = size;
	icon->symbolic = symbolic;
	icon->dimmed = dimmed;
	pix->outlined = symbolic ? False : True;
	pix->draw = drawScalable;
	pix->drawData = icon;
	pix->freeDraw = freeScalable;
	return pix;
}

WMPixmap *WMCreateScalableIconPixmap(WMScreen *scr, const char *name, int size)
{
	return createScalable(scr, name, size, False, False);
}

WMPixmap *WMCreateSymbolicIconPixmap(WMScreen *scr, const char *name, int size)
{
	return createScalable(scr, name, size, True, False);
}

WMPixmap *W_CreateDimmedPixmap(WMPixmap *pixmap)
{
	ScalableIcon *icon;

	if (pixmap == NULL || pixmap->draw != drawScalable)
		return NULL;
	icon = pixmap->drawData;
	return createScalable(icon->scr, icon->name, icon->size, icon->symbolic, True);
}
