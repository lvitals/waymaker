/*
 * gradient.c -- gradient rendering (same fixed point stepping as wrlib)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdlib.h>
#include <string.h>

/* A temporary row of `count` RGB pixels. */
static unsigned char *malloc_row(unsigned count)
{
	unsigned char *row = malloc((size_t)count * 3 + 3);

	if (row == NULL)
		abort();
	return row;
}

static void free_row(unsigned char *row)
{
	free(row);
}

/* One row of a linear gradient from c0 to c1, `count` pixels, 16.16 steps. */
static void gradientLine(unsigned char *ptr, unsigned count, const RColor *c0, const RColor *c1)
{
	long r = (long)c0->red * 65536, g = (long)c0->green * 65536, b = (long)c0->blue * 65536;
	long dr = ((long)c1->red - c0->red) * 65536 / (long)count;
	long dg = ((long)c1->green - c0->green) * 65536 / (long)count;
	long db = ((long)c1->blue - c0->blue) * 65536 / (long)count;
	unsigned i;

	for (i = 0; i < count; i++) {
		*ptr++ = (unsigned char)(r >> 16);
		*ptr++ = (unsigned char)(g >> 16);
		*ptr++ = (unsigned char)(b >> 16);
		r += dr;
		g += dg;
		b += db;
	}
}

static RImage *renderH(unsigned width, unsigned height, const RColor *from, const RColor *to)
{
	RImage *image = RCreateImage(width, height, 0);
	unsigned i, line = width * 3;

	if (image == NULL)
		return NULL;
	gradientLine(image->data, width, from, to);
	for (i = 1; i < height; i++)
		memcpy(image->data + (size_t)i * line, image->data, line);
	return image;
}

static RImage *renderV(unsigned width, unsigned height, const RColor *from, const RColor *to)
{
	RImage *image = RCreateImage(width, height, 0);
	unsigned char *column;
	unsigned x, y;

	if (image == NULL)
		return NULL;
	column = malloc_row(height);
	gradientLine(column, height, from, to);
	for (y = 0; y < height; y++) {
		unsigned char *p = image->data + (size_t)y * width * 3;

		for (x = 0; x < width; x++, p += 3)
			memcpy(p, column + y * 3, 3);
	}
	free_row(column);
	return image;
}

static RImage *renderD(unsigned width, unsigned height, const RColor *from, const RColor *to)
{
	RImage *image, *tmp;
	float a, offset = 0.0f;
	unsigned j;

	if (width == 1)
		return renderV(width, height, from, to);
	if (height == 1)
		return renderH(width, height, from, to);

	image = RCreateImage(width, height, 0);
	if (image == NULL)
		return NULL;
	tmp = renderH(2 * width - 1, 1, from, to);
	if (tmp == NULL) {
		RReleaseImage(image);
		return NULL;
	}
	a = ((float)(width - 1)) / ((float)(height - 1));
	for (j = 0; j < height; j++) {
		memcpy(image->data + (size_t)j * width * 3, tmp->data + (size_t)offset * 3, width * 3);
		offset += a;
	}
	RReleaseImage(tmp);
	return image;
}

RImage *RRenderGradient(unsigned width, unsigned height, const RColor *from,
			const RColor *to, int style)
{
	switch (style) {
	case RHorizontalGradient:
		return renderH(width, height, from, to);
	case RVerticalGradient:
		return renderV(width, height, from, to);
	case RDiagonalGradient:
		return renderD(width, height, from, to);
	default:
		RErrorCode = RERR_INTERNAL;
		return NULL;
	}
}

/* Multi color: the length is split evenly between count-1 segments. */
static void multiLine(unsigned char *ptr, unsigned length, RColor **colors, int count)
{
	unsigned width = length / (unsigned)(count - 1);
	unsigned k = 0;
	int i;

	if (width == 0)
		width = 1;
	for (i = 1; i < count && k < length; i++) {
		unsigned n = (i == count - 1) ? length - k : width;

		if (k + n > length)
			n = length - k;
		gradientLine(ptr + k * 3, n, colors[i - 1], colors[i]);
		k += n;
	}
	/* the very last pixel takes the final color, as wrlib does */
	if (length > 0) {
		ptr[(length - 1) * 3] = colors[count - 1]->red;
		ptr[(length - 1) * 3 + 1] = colors[count - 1]->green;
		ptr[(length - 1) * 3 + 2] = colors[count - 1]->blue;
	}
}

RImage *RRenderMultiGradient(unsigned width, unsigned height, RColor **colors, int style)
{
	int count = 0;
	RImage *image;
	unsigned char *line;
	unsigned x, y;

	while (colors[count] != NULL)
		count++;
	if (count == 0) {
		RErrorCode = RERR_INTERNAL;
		return NULL;
	}
	if (count == 1)
		return RRenderGradient(width, height, colors[0], colors[0], style);
	if (count == 2)
		return RRenderGradient(width, height, colors[0], colors[1], style);

	image = RCreateImage(width, height, 0);
	if (image == NULL)
		return NULL;

	switch (style) {
	case RHorizontalGradient:
		multiLine(image->data, width, colors, count);
		for (y = 1; y < height; y++)
			memcpy(image->data + (size_t)y * width * 3, image->data, (size_t)width * 3);
		break;
	case RVerticalGradient:
		line = malloc_row(height);
		multiLine(line, height, colors, count);
		for (y = 0; y < height; y++)
			for (x = 0; x < width; x++)
				memcpy(image->data + ((size_t)y * width + x) * 3, line + y * 3, 3);
		free_row(line);
		break;
	case RDiagonalGradient: {
		unsigned len = 2 * width - 1;
		float a = height > 1 ? ((float)(width - 1)) / ((float)(height - 1)) : 0.0f;
		float offset = 0.0f;

		line = malloc_row(len);
		multiLine(line, len, colors, count);
		for (y = 0; y < height; y++) {
			memcpy(image->data + (size_t)y * width * 3, line + (size_t)offset * 3,
			       (size_t)width * 3);
			offset += a;
		}
		free_row(line);
		break;
	}
	default:
		RReleaseImage(image);
		RErrorCode = RERR_INTERNAL;
		return NULL;
	}
	return image;
}

RImage *RRenderInterwovenGradient(unsigned width, unsigned height, RColor colors1[2],
				  int thickness1, RColor colors2[2], int thickness2)
{
	RImage *image = RCreateImage(width, height, 0);
	unsigned char *a, *b;
	unsigned y;
	int k = 0, which = 0;

	if (image == NULL)
		return NULL;
	if (thickness1 <= 0)
		thickness1 = 1;
	if (thickness2 <= 0)
		thickness2 = 1;
	a = malloc_row(height);
	b = malloc_row(height);
	gradientLine(a, height, &colors1[0], &colors1[1]);
	gradientLine(b, height, &colors2[0], &colors2[1]);
	for (y = 0; y < height; y++) {
		unsigned char *src = which ? b : a;
		unsigned char *p = image->data + (size_t)y * width * 3;
		unsigned x;

		for (x = 0; x < width; x++, p += 3)
			memcpy(p, src + y * 3, 3);
		if (++k >= (which ? thickness2 : thickness1)) {
			k = 0;
			which = !which;
		}
	}
	free_row(a);
	free_row(b);
	return image;
}
