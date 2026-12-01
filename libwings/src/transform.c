/*
 * transform.c -- scaling, rotation, flipping, tiling and centering
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/*
 * wrlib offered several reconstruction filters. Here every filter type
 * selects the same area-average/bilinear resampler below; the call is kept
 * so existing configuration (SmoothWorkspaceBack filters) stays valid.
 */
void RSetSmoothScaleFilter(int type)
{
	(void)type;
}

/* Nearest neighbour, 16.16 fixed point like wrlib. */
RImage *RScaleImage(RImage *src, unsigned newWidth, unsigned newHeight)
{
	RImage *img;
	int bpp = R_BPP(src);
	unsigned x, y;
	unsigned long dx, dy, py;

	if (newWidth == (unsigned)src->width && newHeight == (unsigned)src->height)
		return RCloneImage(src);
	img = RCreateImage(newWidth, newHeight, src->format == RRGBAFormat);
	if (img == NULL)
		return NULL;
	dx = ((unsigned long)src->width << 16) / newWidth;
	dy = ((unsigned long)src->height << 16) / newHeight;
	py = 0;
	for (y = 0; y < newHeight; y++, py += dy) {
		const unsigned char *srow = src->data + (size_t)(py >> 16) * (size_t)src->width * (size_t)bpp;
		unsigned char *d = img->data + (size_t)y * newWidth * (size_t)bpp;
		unsigned long px = 0;

		for (x = 0; x < newWidth; x++, px += dx, d += bpp)
			memcpy(d, srow + (px >> 16) * (unsigned long)bpp, (size_t)bpp);
	}
	img->background = src->background;
	return img;
}

/*
 * Smooth scaling, one axis at a time. Along an axis that shrinks every
 * destination pixel averages the source pixels it covers (area filter);
 * along one that grows it interpolates the two nearest (bilinear). Colour is
 * weighted by alpha so transparent pixels do not darken their neighbours.
 */
typedef struct {
	int taps;	/* room per destination pixel */
	int *count;	/* [n] taps used by each destination pixel */
	int *index;	/* [n * taps] source pixels */
	float *weight;	/* [n * taps] summing to 1 for each destination pixel */
} Axis;

static int makeAxis(Axis *ax, int srcN, int dstN)
{
	double scale = (double)srcN / dstN;
	int i, k;

	ax->taps = scale > 1.0 ? (int)ceil(scale) + 1 : 2;
	ax->count = malloc(sizeof(int) * (size_t)dstN);
	ax->index = malloc(sizeof(int) * (size_t)dstN * (size_t)ax->taps);
	ax->weight = malloc(sizeof(float) * (size_t)dstN * (size_t)ax->taps);
	if (ax->count == NULL || ax->index == NULL || ax->weight == NULL)
		return 0;
	for (i = 0; i < dstN; i++) {
		int *idx = ax->index + i * ax->taps;
		float *w = ax->weight + i * ax->taps;

		for (k = 0; k < ax->taps; k++) {
			idx[k] = 0;
			w[k] = 0;
		}
		if (scale > 1.0) {
			double x0 = i * scale, x1 = (i + 1) * scale, sum = 0;
			int first = (int)x0, n = 0;

			for (k = first; k < (int)ceil(x1) && k < srcN && n < ax->taps; k++, n++) {
				idx[n] = k;
				w[n] = (float)(fmin(x1, k + 1.0) - fmax(x0, (double)k));
				sum += w[n];
			}
			for (k = 0; k < n && sum > 0; k++)
				w[k] = (float)(w[k] / sum);
			ax->count[i] = n;
		} else {
			double f = (i + 0.5) * scale - 0.5;
			int i0 = (int)floor(f);
			float t = (float)(f - i0);

			idx[0] = i0 < 0 ? 0 : (i0 >= srcN ? srcN - 1 : i0);
			idx[1] = i0 + 1 < 0 ? 0 : (i0 + 1 >= srcN ? srcN - 1 : i0 + 1);
			w[0] = 1.0f - t;
			w[1] = t;
			ax->count[i] = 2;
		}
	}
	return 1;
}

static void freeAxis(Axis *ax)
{
	if (ax->count)
		free(ax->count);
	if (ax->index)
		free(ax->index);
	if (ax->weight)
		free(ax->weight);
}

RImage *RSmoothScaleImage(RImage *src, unsigned newWidth, unsigned newHeight)
{
	RImage *img;
	int bpp = R_BPP(src), hasAlpha = src->format == RRGBAFormat;
	int dw = (int)newWidth, dh = (int)newHeight, x, y, k;
	Axis ax = { 0, NULL, NULL, NULL }, ay = { 0, NULL, NULL, NULL };
	float *rows;	/* the source rows scaled horizontally: premultiplied r, g, b and alpha */

	if (dw <= 0 || dh <= 0)
		return NULL;
	img = RCreateImage(newWidth, newHeight, hasAlpha);
	rows = malloc(sizeof(float) * 4 * (size_t)dw * (size_t)src->height);
	if (img == NULL || rows == NULL || !makeAxis(&ax, src->width, dw) || !makeAxis(&ay, src->height, dh)) {
		if (img)
			RReleaseImage(img);
		if (rows)
			free(rows);
		freeAxis(&ax);
		freeAxis(&ay);
		return NULL;
	}

	for (y = 0; y < src->height; y++) {
		const unsigned char *srow = src->data + (size_t)y * (size_t)src->width * (size_t)bpp;
		float *out = rows + (size_t)y * (size_t)dw * 4;

		for (x = 0; x < dw; x++, out += 4) {
			const int *idx = ax.index + x * ax.taps;
			const float *w = ax.weight + x * ax.taps;
			float r = 0, g = 0, b = 0, a = 0;

			for (k = 0; k < ax.count[x]; k++) {
				const unsigned char *s = srow + (size_t)idx[k] * (size_t)bpp;
				float wa = hasAlpha ? w[k] * s[3] * (1.0f / 255.0f) : w[k];

				r += s[0] * wa;
				g += s[1] * wa;
				b += s[2] * wa;
				a += wa;
			}
			out[0] = r;
			out[1] = g;
			out[2] = b;
			out[3] = a;
		}
	}

	for (y = 0; y < dh; y++) {
		const int *idx = ay.index + y * ay.taps;
		const float *w = ay.weight + y * ay.taps;
		unsigned char *d = img->data + (size_t)y * (size_t)dw * (size_t)bpp;

		for (x = 0; x < dw; x++, d += bpp) {
			float acc[4] = { 0, 0, 0, 0 };
			int c;

			for (k = 0; k < ay.count[y]; k++) {
				const float *s = rows + ((size_t)idx[k] * (size_t)dw + (size_t)x) * 4;

				for (c = 0; c < 4; c++)
					acc[c] += s[c] * w[k];
			}
			for (c = 0; c < 3; c++) {
				float v = acc[3] > 0 ? acc[c] / acc[3] : 0;

				d[c] = (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v + 0.5f));
			}
			if (hasAlpha) {
				float v = 255.0f * acc[3];

				d[3] = (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v + 0.5f));
			}
		}
	}

	free(rows);
	freeAxis(&ax);
	freeAxis(&ay);
	img->background = src->background;
	return img;
}

static RImage *rotate90(RImage *src, int quarter)
{
	int bpp = R_BPP(src), x, y;
	int nw = (quarter % 2) ? src->height : src->width;
	int nh = (quarter % 2) ? src->width : src->height;
	RImage *img = RCreateImage((unsigned)nw, (unsigned)nh, src->format == RRGBAFormat);

	if (img == NULL)
		return NULL;
	for (y = 0; y < src->height; y++) {
		for (x = 0; x < src->width; x++) {
			int dx, dy;

			switch (quarter) {
			case 1:	/* 90 degrees counter-clockwise, as wrlib */
				dx = y;
				dy = src->width - 1 - x;
				break;
			case 2:
				dx = src->width - 1 - x;
				dy = src->height - 1 - y;
				break;
			default:	/* 270 */
				dx = src->height - 1 - y;
				dy = x;
				break;
			}
			memcpy(img->data + ((size_t)dy * (size_t)nw + (size_t)dx) * (size_t)bpp,
			       src->data + ((size_t)y * (size_t)src->width + (size_t)x) * (size_t)bpp,
			       (size_t)bpp);
		}
	}
	return img;
}

RImage *RRotateImage(RImage *image, float angle)
{
	double rad, c, s;
	int nw, nh, x, y;
	RImage *img;
	float a = fmodf(angle, 360.0f);

	if (a < 0)
		a += 360.0f;
	if (a == 0.0f)
		return RCloneImage(image);
	if (a == 90.0f)
		return rotate90(image, 1);
	if (a == 180.0f)
		return rotate90(image, 2);
	if (a == 270.0f)
		return rotate90(image, 3);

	/* arbitrary angle: inverse mapping with bilinear sampling, transparent corners */
	rad = a * 3.14159265358979323846 / 180.0;
	c = cos(rad);
	s = sin(rad);
	nw = (int)ceil(fabs(image->width * c) + fabs(image->height * s));
	nh = (int)ceil(fabs(image->width * s) + fabs(image->height * c));
	img = RCreateImage((unsigned)nw, (unsigned)nh, 1);
	if (img == NULL)
		return NULL;
	for (y = 0; y < nh; y++) {
		for (x = 0; x < nw; x++) {
			double rx = x - nw / 2.0 + 0.5, ry = y - nh / 2.0 + 0.5;
			/* counter-clockwise rotation of the image = clockwise of the sample */
			double sxp = rx * c - ry * s + image->width / 2.0 - 0.5;
			double syp = rx * s + ry * c + image->height / 2.0 - 0.5;
			int ix = (int)floor(sxp), iy = (int)floor(syp), k, ch;
			double tx = sxp - ix, ty = syp - iy, acc[4] = { 0, 0, 0, 0 };
			unsigned char *d = img->data + ((size_t)y * (size_t)nw + (size_t)x) * 4;

			for (k = 0; k < 4; k++) {
				int px = ix + (k & 1), py = iy + (k >> 1);
				double w = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? ty : 1 - ty);
				RColor col;

				if (!RGetPixel(image, px, py, &col))
					continue;
				acc[0] += col.red * w * col.alpha;
				acc[1] += col.green * w * col.alpha;
				acc[2] += col.blue * w * col.alpha;
				acc[3] += col.alpha * w;
			}
			for (ch = 0; ch < 3; ch++)
				d[ch] = (unsigned char)(acc[3] > 0 ? acc[ch] / acc[3] + 0.5 > 255 ? 255 : acc[ch] / acc[3] + 0.5 : 0);
			d[3] = (unsigned char)(acc[3] + 0.5 > 255 ? 255 : acc[3] + 0.5);
		}
	}
	return img;
}

RImage *RFlipImage(RImage *src, int mode)
{
	int bpp = R_BPP(src), x, y;
	RImage *img = RCreateImage((unsigned)src->width, (unsigned)src->height,
				   src->format == RRGBAFormat);

	if (img == NULL)
		return NULL;
	for (y = 0; y < src->height; y++) {
		for (x = 0; x < src->width; x++) {
			int dx = (mode & RHorizontalFlip) ? src->width - 1 - x : x;
			int dy = (mode & RVerticalFlip) ? src->height - 1 - y : y;

			memcpy(img->data + ((size_t)dy * (size_t)src->width + (size_t)dx) * (size_t)bpp,
			       src->data + ((size_t)y * (size_t)src->width + (size_t)x) * (size_t)bpp,
			       (size_t)bpp);
		}
	}
	return img;
}

RImage *RMakeTiledImage(RImage *tile, unsigned width, unsigned height)
{
	RImage *img = RCreateImage(width, height, tile->format == RRGBAFormat);
	int bpp = R_BPP(tile);
	unsigned x, y;

	if (img == NULL)
		return NULL;
	for (y = 0; y < height; y++) {
		const unsigned char *srow = tile->data +
			(size_t)(y % (unsigned)tile->height) * (size_t)tile->width * (size_t)bpp;
		unsigned char *d = img->data + (size_t)y * width * (size_t)bpp;

		for (x = 0; x < width; x += (unsigned)tile->width) {
			unsigned n = width - x < (unsigned)tile->width ? width - x : (unsigned)tile->width;

			memcpy(d + (size_t)x * (size_t)bpp, srow, (size_t)n * (size_t)bpp);
		}
	}
	return img;
}

RImage *RMakeCenteredImage(RImage *image, unsigned width, unsigned height, const RColor *color)
{
	RImage *img = RCreateImage(width, height, 0);
	int x, y;

	if (img == NULL)
		return NULL;
	RClearImage(img, color);
	x = ((int)width - image->width) / 2;
	y = ((int)height - image->height) / 2;
	RCombineArea(img, image, 0, 0, (unsigned)image->width, (unsigned)image->height, x, y);
	return img;
}
