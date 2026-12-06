/*
 * sixel.c -- the decoder of sixel images
 *
 * A sixel is a column of 6 pixels, one character from '?' (none) to '~'
 * (all), its bits from the top down. The image is drawn in bands of 6
 * rows: '$' back to the start of the band, '-' to the next one. '#n'
 * chooses color register n, '#n;u;a;b;c' defines it (u 1: HLS, 2: RGB,
 * both in 0-100), '!n' repeats the next sixel n times, '"a;b;w;h' gives
 * the aspect and the size (raster attributes). The registers start as
 * the VT340's 16 colors; a color defined is for the pixels drawn after.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sixel.h"

#include <stdlib.h>
#include <string.h>

#define REGISTERS 1024
#define MAX_PARAMS 8

struct SixelDecoder {
	uint32_t *pixels;	/* allocW x allocH */
	int allocW, allocH, maxW, maxH;
	int width, height;	/* reached so far (or given by the raster attributes) */
	int x, band;	/* where the next sixel goes: column, top row of the band / 6 */
	uint32_t color[REGISTERS];
	int current;
	uint32_t background;
	int transparent;
	/* a command being read: # ! " and its numbers */
	char command;
	int params[MAX_PARAMS], nparams;
	int repeat;
};

/* premultiplied ARGB of r, g, b in 0-100 */
static uint32_t percentRGB(int r, int g, int b)
{
	r = r < 0 ? 0 : r > 100 ? 100 : r;
	g = g < 0 ? 0 : g > 100 ? 100 : g;
	b = b < 0 ? 0 : b > 100 ? 100 : b;
	return 0xff000000u | (uint32_t)((r * 255 + 50) / 100) << 16 | (uint32_t)((g * 255 + 50) / 100) << 8 |
		(uint32_t)((b * 255 + 50) / 100);
}

static double hueToRGB(double p, double q, double t)
{
	if (t < 0)
		t += 1;
	if (t > 1)
		t -= 1;
	if (t < 1.0 / 6)
		return p + (q - p) * 6 * t;
	if (t < 0.5)
		return q;
	if (t < 2.0 / 3)
		return p + (q - p) * (2.0 / 3 - t) * 6;
	return p;
}

/* HLS of the sixels: hue 0 is blue (120 red, 240 green); lightness and saturation 0-100 */
static uint32_t hls(int h, int l, int s)
{
	double hh = ((h + 240) % 360) / 360.0, ll = l / 100.0, ss = s / 100.0, q, p;

	if (ss <= 0)
		return percentRGB(l, l, l);
	q = ll < 0.5 ? ll * (1 + ss) : ll + ss - ll * ss;
	p = 2 * ll - q;
	return percentRGB((int)(hueToRGB(p, q, hh + 1.0 / 3) * 100 + 0.5), (int)(hueToRGB(p, q, hh) * 100 + 0.5),
			  (int)(hueToRGB(p, q, hh - 1.0 / 3) * 100 + 0.5));
}

SixelDecoder *sixel_new(int transparent, uint32_t background, int maxWidth, int maxHeight)
{
	static const int vt340[16][3] = {
		{ 0, 0, 0 }, { 20, 20, 80 }, { 80, 13, 13 }, { 20, 80, 20 }, { 80, 20, 80 }, { 20, 80, 80 },
		{ 80, 80, 20 }, { 53, 53, 53 }, { 26, 26, 26 }, { 33, 33, 60 }, { 60, 26, 26 }, { 33, 60, 33 },
		{ 60, 33, 60 }, { 33, 60, 60 }, { 60, 60, 33 }, { 80, 80, 80 }
	};
	SixelDecoder *d = calloc(1, sizeof(*d));
	int i;

	if (d == NULL)
		return NULL;
	for (i = 0; i < REGISTERS; i++)
		d->color[i] = i < 16 ? percentRGB(vt340[i][0], vt340[i][1], vt340[i][2]) : 0xff000000u;
	d->transparent = transparent;
	d->background = transparent ? 0 : background;
	d->maxW = maxWidth;
	d->maxH = maxHeight;
	return d;
}

void sixel_free(SixelDecoder *d)
{
	if (d == NULL)
		return;
	free(d->pixels);
	free(d);
}

/* room for w x h, the new pixels the background; False: past the limits or no memory */
static int grow(SixelDecoder *d, int w, int h)
{
	uint32_t *n;
	int nw = d->allocW, nh = d->allocH, x, y;

	if (w > d->maxW || h > d->maxH)
		return 0;
	if (w <= d->allocW && h <= d->allocH)
		return 1;
	while (nw < w)
		nw = nw ? nw * 2 : 64;
	while (nh < h)
		nh = nh ? nh * 2 : 64;
	if (nw > d->maxW)
		nw = d->maxW;
	if (nh > d->maxH)
		nh = d->maxH;
	n = malloc(sizeof(uint32_t) * (size_t)nw * (size_t)nh);
	if (n == NULL)
		return 0;
	for (y = 0; y < nh; y++)
		for (x = 0; x < nw; x++)
			n[(size_t)y * nw + x] = x < d->allocW && y < d->allocH ? d->pixels[(size_t)y * d->allocW + x] :
				d->background;
	free(d->pixels);
	d->pixels = n;
	d->allocW = nw;
	d->allocH = nh;
	return 1;
}

static void sixel(SixelDecoder *d, int bits, int count)
{
	int top = d->band * 6, i, k;
	uint32_t c = d->color[d->current];

	if (count < 1)
		count = 1;
	if (d->x + count > d->maxW)
		count = d->maxW - d->x;
	if (count <= 0 || !grow(d, d->x + count, top + 6 < d->maxH ? top + 6 : d->maxH)) {
		d->x += count > 0 ? count : 0;
		return;
	}
	for (k = 0; k < 6; k++) {
		uint32_t *row;

		if (!(bits & (1 << k)) || top + k >= d->allocH)
			continue;
		row = d->pixels + (size_t)(top + k) * d->allocW + d->x;
		for (i = 0; i < count; i++)
			row[i] = c;
		if (top + k + 1 > d->height)
			d->height = top + k + 1;
	}
	d->x += count;
	if (bits && d->x > d->width)
		d->width = d->x > d->maxW ? d->maxW : d->x;
}

/* the end of a command's numbers: done */
static void command(SixelDecoder *d)
{
	int *p = d->params;

	switch (d->command) {
	case '#':
		if (d->nparams >= 1 && p[0] >= 0 && p[0] < REGISTERS) {
			d->current = p[0];
			if (d->nparams >= 5)
				d->color[p[0]] = p[1] == 1 ? hls(p[2], p[3], p[4]) : percentRGB(p[2], p[3], p[4]);
		}
		break;
	case '!':
		d->repeat = d->nparams >= 1 ? p[0] : 1;
		break;
	case '"':
		/* aspect a;b, size w;h: the background drawn over it */
		if (d->nparams >= 4 && p[2] > 0 && p[3] > 0) {
			int w = p[2] < d->maxW ? p[2] : d->maxW, h = p[3] < d->maxH ? p[3] : d->maxH;

			if (grow(d, w, h)) {
				if (w > d->width)
					d->width = w;
				if (h > d->height)
					d->height = h;
			}
		}
		break;
	}
	d->command = 0;
}

void sixel_put(SixelDecoder *d, unsigned char c)
{
	if (d->command) {
		if (c >= '0' && c <= '9') {
			if (d->nparams == 0)
				d->nparams = 1;
			if (d->params[d->nparams - 1] < 100000)
				d->params[d->nparams - 1] = d->params[d->nparams - 1] * 10 + (c - '0');
			return;
		}
		if (c == ';') {
			if (d->nparams == 0)
				d->nparams = 1;
			if (d->nparams < MAX_PARAMS)
				d->params[d->nparams++] = 0;
			return;
		}
		command(d);
	}
	if (c >= '?' && c <= '~') {
		sixel(d, c - '?', d->repeat);
		d->repeat = 0;
	} else if (c == '#' || c == '!' || c == '"') {
		d->command = (char)c;
		d->nparams = 0;
		memset(d->params, 0, sizeof(d->params));
	} else if (c == '$') {
		d->x = 0;
	} else if (c == '-') {
		d->x = 0;
		d->band++;
	}
	/* anything else (line breaks the sender put in) is ignored */
}

uint32_t *sixel_finish(SixelDecoder *d, int *width, int *height)
{
	uint32_t *out;
	int y;

	if (d->command)
		command(d);
	*width = d->width;
	*height = d->height;
	if (d->width <= 0 || d->height <= 0 || d->pixels == NULL) {
		sixel_free(d);
		return NULL;
	}
	if (d->width == d->allocW) {
		out = d->pixels;
		d->pixels = NULL;
	} else {
		out = malloc(sizeof(uint32_t) * (size_t)d->width * (size_t)d->height);
		if (out)
			for (y = 0; y < d->height; y++)
				memcpy(out + (size_t)y * d->width, d->pixels + (size_t)y * d->allocW,
				       sizeof(uint32_t) * (size_t)d->width);
	}
	sixel_free(d);
	return out;
}
