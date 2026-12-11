/*
 * raster.c -- RImage lifetime, pixel access, drawing and compositing
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__)
__thread int RErrorCode = RERR_NONE;
#else
int RErrorCode = RERR_NONE;
#endif

const char *RMessageForError(int errorCode)
{
	switch (errorCode) {
	case RERR_NONE:
		return "no error";
	case RERR_OPEN:
		return "could not open file";
	case RERR_READ:
		return "error reading from file";
	case RERR_WRITE:
		return "error writing to file";
	case RERR_NOMEMORY:
		return "out of memory";
	case RERR_BADIMAGEFILE:
		return "invalid or corrupted image file";
	case RERR_BADFORMAT:
		return "the image format in the file is not supported";
	case RERR_BADINDEX:
		return "image index out of range";
	default:
		return "internal error";
	}
}

RImage *RCreateImage(unsigned width, unsigned height, int alpha)
{
	RImage *image;
	size_t size;

	if (width == 0 || height == 0 || width > 32767 || height > 32767) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	image = calloc(1, sizeof(RImage));
	if (image == NULL) {
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	image->width = (int)width;
	image->height = (int)height;
	image->format = alpha ? RRGBAFormat : RRGBFormat;
	image->refCount = 1;
	size = (size_t)width * height * (alpha ? 4 : 3);
	image->data = calloc(1, size);
	if (image->data == NULL) {
		free(image);
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	return image;
}

RImage *RCreateImageFromData(unsigned width, unsigned height, int alpha,
			     const unsigned char *data)
{
	RImage *image = RCreateImage(width, height, alpha);

	if (image && data)
		memcpy(image->data, data, (size_t)width * height * (alpha ? 4 : 3));
	return image;
}

RImage *RRetainImage(RImage *image)
{
	if (image)
		image->refCount++;
	return image;
}

RImage *RCreateImageWithData(unsigned width, unsigned height, int alpha, unsigned char *data)
{
	RImage *image;

	if (data == NULL || width == 0 || height == 0 || width > 32767 || height > 32767) {
		free(data);
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	image = calloc(1, sizeof(RImage));
	if (image == NULL) {
		free(data);
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	image->width = (int)width;
	image->height = (int)height;
	image->format = alpha ? RRGBAFormat : RRGBFormat;
	image->refCount = 1;
	image->data = data;
	return image;
}

unsigned char *RReleaseImageTakingData(RImage *image)
{
	unsigned char *data;
	size_t size;

	if (image == NULL)
		return NULL;
	if (image->refCount == 1) {
		data = image->data;
		free(image);
		return data;
	}
	size = (size_t)image->width * (size_t)image->height * (image->format == RRGBAFormat ? 4 : 3);
	data = malloc(size);
	if (data)
		memcpy(data, image->data, size);
	else
		RErrorCode = RERR_NOMEMORY;
	RReleaseImage(image);
	return data;
}

void RReleaseImage(RImage *image)
{
	if (image == NULL)
		return;
	if (--image->refCount > 0)
		return;
	free(image->data);
	free(image);
}

RImage *RCloneImage(RImage *image)
{
	RImage *copy;

	if (image == NULL)
		return NULL;
	copy = RCreateImageFromData((unsigned)image->width, (unsigned)image->height,
				    image->format == RRGBAFormat, image->data);
	if (copy)
		copy->background = image->background;
	return copy;
}

RImage *RGetSubImage(RImage *image, int x, int y, unsigned width, unsigned height)
{
	RImage *sub;
	int bpp, row;

	if (x < 0 || y < 0 || x >= image->width || y >= image->height)
		return NULL;
	if (x + (int)width > image->width)
		width = (unsigned)(image->width - x);
	if (y + (int)height > image->height)
		height = (unsigned)(image->height - y);
	sub = RCreateImage(width, height, image->format == RRGBAFormat);
	if (sub == NULL)
		return NULL;
	bpp = R_BPP(image);
	for (row = 0; row < (int)height; row++)
		memcpy(sub->data + (size_t)row * width * (unsigned)bpp,
		       image->data + ((size_t)(y + row) * (size_t)image->width + (size_t)x) * (size_t)bpp,
		       (size_t)width * (size_t)bpp);
	sub->background = image->background;
	return sub;
}

int RImageHasAlpha(const RImage *image)
{
	return image->format == RRGBAFormat;
}

void RSetImageBackground(RImage *image, const RColor *color)
{
	image->background = *color;
}

/* --- pixels ------------------------------------------------------------- */

int RGetPixel(RImage *image, int x, int y, RColor *color)
{
	unsigned char *p;

	if (x < 0 || y < 0 || x >= image->width || y >= image->height)
		return 0;
	p = image->data + ((size_t)y * (size_t)image->width + (size_t)x) * (size_t)R_BPP(image);
	color->red = p[0];
	color->green = p[1];
	color->blue = p[2];
	color->alpha = image->format == RRGBAFormat ? p[3] : 255;
	return 1;
}

static void blendPixel(unsigned char *p, int hasAlpha, const RColor *c, int alpha)
{
	if (alpha >= 255) {
		p[0] = c->red;
		p[1] = c->green;
		p[2] = c->blue;
		if (hasAlpha)
			p[3] = 255;
		return;
	}
	if (alpha <= 0)
		return;
	if (hasAlpha && p[3] < 255) {
		/* source-over with straight (non premultiplied) alpha */
		int da = p[3];
		int oa = alpha + da * (255 - alpha) / 255;

		if (oa == 0)
			return;
		p[0] = (unsigned char)((c->red * alpha + p[0] * da * (255 - alpha) / 255) / oa);
		p[1] = (unsigned char)((c->green * alpha + p[1] * da * (255 - alpha) / 255) / oa);
		p[2] = (unsigned char)((c->blue * alpha + p[2] * da * (255 - alpha) / 255) / oa);
		p[3] = (unsigned char)oa;
		return;
	}
	p[0] = (unsigned char)((c->red * alpha + p[0] * (255 - alpha)) / 255);
	p[1] = (unsigned char)((c->green * alpha + p[1] * (255 - alpha)) / 255);
	p[2] = (unsigned char)((c->blue * alpha + p[2] * (255 - alpha)) / 255);
}

static int clampByte(int v)
{
	return v < 0 ? 0 : (v > 255 ? 255 : v);
}

void ROperatePixel(RImage *image, int operation, int x, int y, const RColor *c)
{
	unsigned char *p;
	int hasAlpha;

	if (x < 0 || y < 0 || x >= image->width || y >= image->height)
		return;
	hasAlpha = image->format == RRGBAFormat;
	p = image->data + ((size_t)y * (size_t)image->width + (size_t)x) * (size_t)R_BPP(image);

	switch (operation) {
	case RClearOperation:
		p[0] = c->red;
		p[1] = c->green;
		p[2] = c->blue;
		if (hasAlpha)
			p[3] = c->alpha;
		break;
	case RCopyOperation:
	case RNormalOperation:
		blendPixel(p, hasAlpha, c, c->alpha);
		break;
	case RAddOperation:
		p[0] = (unsigned char)clampByte(p[0] + c->red);
		p[1] = (unsigned char)clampByte(p[1] + c->green);
		p[2] = (unsigned char)clampByte(p[2] + c->blue);
		if (hasAlpha)
			p[3] = (unsigned char)clampByte(p[3] + c->alpha);
		break;
	case RSubtractOperation:
		p[0] = (unsigned char)clampByte(p[0] - c->red);
		p[1] = (unsigned char)clampByte(p[1] - c->green);
		p[2] = (unsigned char)clampByte(p[2] - c->blue);
		if (hasAlpha)
			p[3] = (unsigned char)clampByte(p[3] - c->alpha);
		break;
	}
}

void RPutPixel(RImage *image, int x, int y, const RColor *color)
{
	ROperatePixel(image, RCopyOperation, x, y, color);
}

void ROperatePixels(RImage *image, int operation, const RPoint *points, int npoints,
		    int mode, const RColor *color)
{
	int i, x = 0, y = 0;

	for (i = 0; i < npoints; i++) {
		if (mode == RCoordinatesFromPrevious && i > 0) {
			x += points[i].x;
			y += points[i].y;
		} else {
			x = points[i].x;
			y = points[i].y;
		}
		ROperatePixel(image, operation, x, y, color);
	}
}

void RPutPixels(RImage *image, const RPoint *points, int npoints, int mode, const RColor *color)
{
	ROperatePixels(image, RCopyOperation, points, npoints, mode, color);
}

/* Bresenham; the last point is drawn. */
int ROperateLine(RImage *image, int operation, int x0, int y0, int x1, int y1,
		 const RColor *color)
{
	int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;

	for (;;) {
		ROperatePixel(image, operation, x0, y0, color);
		if (x0 == x1 && y0 == y1)
			break;
		if (2 * err >= dy) {
			err += dy;
			x0 += sx;
		}
		if (2 * err <= dx) {
			err += dx;
			y0 += sy;
		}
	}
	return 1;
}

int RDrawLine(RImage *image, int x0, int y0, int x1, int y1, const RColor *color)
{
	return ROperateLine(image, RCopyOperation, x0, y0, x1, y1, color);
}

void ROperateLines(RImage *image, int operation, const RPoint *points, int npoints,
		   int mode, const RColor *color)
{
	int i, x0, y0, x1, y1;

	if (npoints < 2)
		return;
	x0 = points[0].x;
	y0 = points[0].y;
	for (i = 1; i < npoints; i++) {
		if (mode == RCoordinatesFromPrevious) {
			x1 = x0 + points[i].x;
			y1 = y0 + points[i].y;
		} else {
			x1 = points[i].x;
			y1 = points[i].y;
		}
		ROperateLine(image, operation, x0, y0, x1, y1, color);
		x0 = x1;
		y0 = y1;
	}
}

void RDrawLines(RImage *image, const RPoint *points, int npoints, int mode, const RColor *color)
{
	ROperateLines(image, RCopyOperation, points, npoints, mode, color);
}

void RDrawSegments(RImage *image, const RSegment *segs, int nsegs, const RColor *color)
{
	int i;

	for (i = 0; i < nsegs; i++)
		RDrawLine(image, segs[i].x1, segs[i].y1, segs[i].x2, segs[i].y2, color);
}

void ROperateRectangle(RImage *image, int operation, int x0, int y0, int x1, int y1,
		       const RColor *color)
{
	int x, y;

	if (x0 > x1) {
		x = x0;
		x0 = x1;
		x1 = x;
	}
	if (y0 > y1) {
		y = y0;
		y0 = y1;
		y1 = y;
	}
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 >= image->width)
		x1 = image->width - 1;
	if (y1 >= image->height)
		y1 = image->height - 1;
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++)
			ROperatePixel(image, operation, x, y, color);
}

void RFillRectangle(RImage *image, int x, int y, unsigned width, unsigned height,
		    const RColor *color)
{
	if (width == 0 || height == 0)
		return;
	ROperateRectangle(image, RClearOperation, x, y, x + (int)width - 1, y + (int)height - 1,
			  color);
}

void RClearImage(RImage *image, const RColor *color)
{
	size_t i, n = (size_t)image->width * (size_t)image->height;
	unsigned char *p = image->data;

	if (image->format == RRGBAFormat) {
		for (i = 0; i < n; i++, p += 4) {
			p[0] = color->red;
			p[1] = color->green;
			p[2] = color->blue;
			p[3] = color->alpha;
		}
	} else {
		for (i = 0; i < n; i++, p += 3) {
			p[0] = color->red;
			p[1] = color->green;
			p[2] = color->blue;
		}
	}
}

void RFillImage(RImage *image, const RColor *color)
{
	size_t i, n = (size_t)image->width * (size_t)image->height;
	int bpp = R_BPP(image);
	unsigned char *p = image->data;

	for (i = 0; i < n; i++, p += bpp)
		blendPixel(p, bpp == 4, color, color->alpha);
}

/* --- compositing --------------------------------------------------------- */

void RCombineAreaWithOpaqueness(RImage *image, RImage *src, int sx, int sy,
				unsigned width, unsigned height, int dx, int dy, int opaqueness)
{
	int x, y, w = (int)width, h = (int)height;
	int dbpp = R_BPP(image), sbpp = R_BPP(src);
	int dHasAlpha = image->format == RRGBAFormat;

	/* clip against source and destination */
	if (sx < 0) {
		dx -= sx;
		w += sx;
		sx = 0;
	}
	if (sy < 0) {
		dy -= sy;
		h += sy;
		sy = 0;
	}
	if (dx < 0) {
		sx -= dx;
		w += dx;
		dx = 0;
	}
	if (dy < 0) {
		sy -= dy;
		h += dy;
		dy = 0;
	}
	if (sx + w > src->width)
		w = src->width - sx;
	if (sy + h > src->height)
		h = src->height - sy;
	if (dx + w > image->width)
		w = image->width - dx;
	if (dy + h > image->height)
		h = image->height - dy;
	if (w <= 0 || h <= 0)
		return;

	for (y = 0; y < h; y++) {
		unsigned char *s = src->data + ((size_t)(sy + y) * (size_t)src->width + (size_t)sx) * (size_t)sbpp;
		unsigned char *d = image->data +
			((size_t)(dy + y) * (size_t)image->width + (size_t)dx) * (size_t)dbpp;

		for (x = 0; x < w; x++, s += sbpp, d += dbpp) {
			RColor c;
			int a = sbpp == 4 ? s[3] : 255;

			c.red = s[0];
			c.green = s[1];
			c.blue = s[2];
			blendPixel(d, dHasAlpha, &c, a * opaqueness / 255);
		}
	}
}

void RCombineArea(RImage *image, RImage *src, int sx, int sy, unsigned width,
		  unsigned height, int dx, int dy)
{
	RCombineAreaWithOpaqueness(image, src, sx, sy, width, height, dx, dy, 255);
}

void RCopyArea(RImage *image, RImage *src, int sx, int sy, unsigned width,
	       unsigned height, int dx, int dy)
{
	int x, y, w = (int)width, h = (int)height;

	if (sx < 0) {
		dx -= sx;
		w += sx;
		sx = 0;
	}
	if (sy < 0) {
		dy -= sy;
		h += sy;
		sy = 0;
	}
	if (dx < 0) {
		sx -= dx;
		w += dx;
		dx = 0;
	}
	if (dy < 0) {
		sy -= dy;
		h += dy;
		dy = 0;
	}
	if (sx + w > src->width)
		w = src->width - sx;
	if (sy + h > src->height)
		h = src->height - sy;
	if (dx + w > image->width)
		w = image->width - dx;
	if (dy + h > image->height)
		h = image->height - dy;
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			RColor c;

			if (RGetPixel(src, sx + x, sy + y, &c))
				ROperatePixel(image, RClearOperation, dx + x, dy + y, &c);
		}
	}
}

void RCombineImages(RImage *image, RImage *src)
{
	RCombineArea(image, src, 0, 0, (unsigned)src->width, (unsigned)src->height, 0, 0);
}

void RCombineImagesWithOpaqueness(RImage *image, RImage *src, int opaqueness)
{
	RCombineAreaWithOpaqueness(image, src, 0, 0, (unsigned)src->width,
				   (unsigned)src->height, 0, 0, opaqueness);
}

void RCombineImageWithColor(RImage *image, const RColor *color)
{
	size_t i, n = (size_t)image->width * (size_t)image->height;
	unsigned char *p = image->data;

	if (image->format != RRGBAFormat)
		return;
	for (i = 0; i < n; i++, p += 4) {
		int a = p[3];

		p[0] = (unsigned char)((p[0] * a + color->red * (255 - a)) / 255);
		p[1] = (unsigned char)((p[1] * a + color->green * (255 - a)) / 255);
		p[2] = (unsigned char)((p[2] * a + color->blue * (255 - a)) / 255);
		p[3] = 255;
	}
}

void RLightImage(RImage *image, const RColor *color)
{
	size_t i, n = (size_t)image->width * (size_t)image->height;
	int bpp = R_BPP(image);
	unsigned char *p = image->data;

	for (i = 0; i < n; i++, p += bpp) {
		p[0] = (unsigned char)clampByte(p[0] + (color->red * (255 - p[0])) / 255);
		p[1] = (unsigned char)clampByte(p[1] + (color->green * (255 - p[1])) / 255);
		p[2] = (unsigned char)clampByte(p[2] + (color->blue * (255 - p[2])) / 255);
	}
}

void RDimImage(RImage *image, float amount)
{
	size_t i, n = (size_t)image->width * (size_t)image->height;
	int bpp = R_BPP(image);
	unsigned char *p = image->data;
	int k = (int)(amount * 256.0f);

	if (k < 0)
		k = 0;
	if (k > 256)
		k = 256;
	for (i = 0; i < n; i++, p += bpp) {
		int gray = (p[0] * 77 + p[1] * 151 + p[2] * 28) >> 8;
		int c;

		/* move toward a light gray, like disabled icons in WINGs */
		gray = (gray + 0xae) / 2;
		for (c = 0; c < 3; c++)
			p[c] = (unsigned char)((p[c] * (256 - k) + gray * k) >> 8);
	}
}

int RBevelImage(RImage *image, int bevel_type)
{
	RColor light, dark, black;
	int w = image->width, h = image->height;

	if (w < 3 || h < 3)
		return 0;
	light.red = light.green = light.blue = 80;
	light.alpha = 0;
	dark.red = dark.green = dark.blue = 40;
	dark.alpha = 0;
	black.red = black.green = black.blue = 0;
	black.alpha = 255;

	if (bevel_type > 0) {
		ROperateLine(image, RAddOperation, 0, 0, w - 1, 0, &light);
		ROperateLine(image, RAddOperation, 0, 1, 0, h - 1, &light);
		ROperateLine(image, RSubtractOperation, 1, h - 2, w - 2, h - 2, &dark);
		ROperateLine(image, RSubtractOperation, w - 2, 1, w - 2, h - 3, &dark);
		RDrawLine(image, 0, h - 1, w - 1, h - 1, &black);
		RDrawLine(image, w - 1, 0, w - 1, h - 2, &black);
		if (bevel_type >= RBEV_RAISED2) {
			ROperateLine(image, RAddOperation, 1, 1, w - 3, 1, &light);
			ROperateLine(image, RAddOperation, 1, 2, 1, h - 3, &light);
		}
		if (bevel_type == RBEV_RAISED3) {
			ROperateLine(image, RSubtractOperation, 2, h - 3, w - 3, h - 3, &dark);
			ROperateLine(image, RSubtractOperation, w - 3, 2, w - 3, h - 4, &dark);
		}
	} else {
		ROperateLine(image, RSubtractOperation, 0, 0, w - 2, 0, &dark);
		ROperateLine(image, RSubtractOperation, 0, 1, 0, h - 2, &dark);
		ROperateLine(image, RAddOperation, 0, h - 1, w - 1, h - 1, &light);
		ROperateLine(image, RAddOperation, w - 1, 0, w - 1, h - 2, &light);
	}
	return 1;
}
