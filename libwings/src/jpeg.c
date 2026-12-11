/*
 * jpeg.c -- a JPEG decoder (ITU T.81, JFIF, Adobe, Exif orientation)
 *
 * Huffman-coded JPEG, baseline, extended and progressive, 8-bit samples:
 * gray, YCbCr (any sampling factors), RGB, CMYK and YCCK (Adobe's inverted
 * ones), restart intervals; the orientation of Exif turns the image upright.
 * The arithmetic-coded, lossless and hierarchical variants (seldom met) are
 * not read.
 *
 * Every coefficient is kept until the last scan, then each block is
 * dequantized and turned back (a separable IDCT in floats, each sample
 * the formula's sum in its order, a row's 8 worked side by side so that
 * the compiler may make them one vector), and the colors made.
 * When the image is wanted at an eighth of its size or less (thumbnails),
 * a block's DC alone gives its pixel and the IDCT is skipped.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the zigzag order of the coefficients: natural index of the k-th one */
static const unsigned char zigzag[64 + 16] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
	/* a corrupt run past the end lands here, harmlessly */
	63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63,
};

#define LUT_BITS 9

typedef struct {
	unsigned char lutLen[1 << LUT_BITS];	/* 0: longer than LUT_BITS */
	unsigned char lutSym[1 << LUT_BITS];
	int maxcode[18], mincode[17], valptr[17];
	unsigned char vals[256];
	int present;
} Huffman;

typedef struct {
	int id, h, v, tq, td, ta;
	int bw, bh;	/* blocks across and down, up to whole MCUs */
	int cw, ch;	/* blocks with pixels of the image (non-interleaved scans) */
	short *coef;	/* bw * bh blocks of 64, natural order */
	int pred;	/* the DC predictor */
	unsigned char *pixels;	/* bw * 8 by bh * 8 samples */
} Component;

typedef struct {
	const unsigned char *p, *end;
	unsigned buf;	/* the next bits, from the top one */
	int count, marker;
} Bits;

typedef struct {
	const unsigned char *data, *end;
	unsigned short quant[4][64];	/* natural order */
	Huffman dc[4], ac[4];
	Component comp[4];
	int ncomp, width, height, hmax, vmax, mcux, mcuy;
	int progressive, restart, eobrun, frame;
	int adobe, transform, jfif, orientation;
	Bits bits;
} Decoder;

/* --- bits -------------------------------------------------------------------------- */

static void fill(Bits *b)
{
	while (b->count <= 24) {
		unsigned c = 0;

		if (!b->marker && b->p < b->end) {
			c = *b->p;
			if (c == 0xFF) {
				unsigned next = b->p + 1 < b->end ? b->p[1] : 0xD9;

				if (next == 0) {
					b->p += 2;	/* a stuffed 0xFF */
				} else {
					b->marker = 1;	/* zeros from here, the marker stays */
					c = 0;
				}
			} else {
				b->p++;
			}
		}
		b->buf |= c << (24 - b->count);
		b->count += 8;
	}
}

static int getBits(Bits *b, int n)
{
	unsigned v;

	if (n == 0)
		return 0;
	fill(b);
	v = b->buf >> (32 - n);
	b->buf <<= n;
	b->count -= n;
	return (int)v;
}

static int getBit(Bits *b)
{
	return getBits(b, 1);
}

/* a value of s bits, its sign from the top one (F.12 EXTEND) */
static int extend(Bits *b, int s)
{
	int v;

	if (s == 0)
		return 0;
	if (s > 16)
		return 0;
	v = getBits(b, s);
	return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

static void buildHuffman(Huffman *h, const unsigned char *counts, const unsigned char *vals, int nvals)
{
	int len, i, k = 0, code = 0;

	memset(h, 0, sizeof(*h));
	memcpy(h->vals, vals, (size_t)nvals);
	for (len = 1; len <= 16; len++) {
		h->valptr[len] = k;
		h->mincode[len] = code;
		for (i = 0; i < counts[len - 1]; i++, k++, code++) {
			if (len <= LUT_BITS && k < nvals) {
				int first = code << (LUT_BITS - len), n = 1 << (LUT_BITS - len), j;

				for (j = 0; j < n && first + j < (1 << LUT_BITS); j++) {
					h->lutLen[first + j] = (unsigned char)len;
					h->lutSym[first + j] = vals[k];
				}
			}
		}
		h->maxcode[len] = counts[len - 1] ? code - 1 : -1;
		code <<= 1;
	}
	h->maxcode[17] = 0x7fffffff;
	h->present = 1;
}

static int decodeSymbol(Bits *b, const Huffman *h)
{
	unsigned peek;
	int len;

	fill(b);
	peek = b->buf >> (32 - LUT_BITS);
	if (h->lutLen[peek]) {
		len = h->lutLen[peek];
		b->buf <<= len;
		b->count -= len;
		return h->lutSym[peek];
	}
	for (len = LUT_BITS + 1; len <= 16; len++) {
		int code = (int)(b->buf >> (32 - len));

		if (h->maxcode[len] >= 0 && code <= h->maxcode[len]) {
			int at = h->valptr[len] + code - h->mincode[len];

			b->buf <<= len;
			b->count -= len;
			return at >= 0 && at < 256 ? h->vals[at] : 0;
		}
	}
	b->buf <<= 16;	/* not a code: skip, the image will show it */
	b->count -= 16;
	return 0;
}

/* --- the blocks of a scan ------------------------------------------------------------ */

static void decodeBaseline(Decoder *d, Component *c, short *blk)
{
	Bits *b = &d->bits;
	int t = decodeSymbol(b, &d->dc[c->td]), k;

	c->pred += extend(b, t);
	blk[0] = (short)c->pred;
	for (k = 1; k < 64;) {
		int rs = decodeSymbol(b, &d->ac[c->ta]), r = rs >> 4, s = rs & 15;

		if (s == 0) {
			if (r != 15)
				break;
			k += 16;
		} else {
			k += r;
			if (k > 63)
				break;
			blk[zigzag[k]] = (short)extend(b, s);
			k++;
		}
	}
}

static void decodeDCFirst(Decoder *d, Component *c, short *blk, int al)
{
	Bits *b = &d->bits;
	int t = decodeSymbol(b, &d->dc[c->td]);

	c->pred += extend(b, t);
	blk[0] = (short)(c->pred * (1 << al));
}

static void decodeDCRefine(Decoder *d, short *blk, int al)
{
	if (getBit(&d->bits))
		blk[0] = (short)(blk[0] | (1 << al));
}

static void decodeACFirst(Decoder *d, Component *c, short *blk, int ss, int se, int al)
{
	Bits *b = &d->bits;
	int k = ss;

	if (d->eobrun > 0) {
		d->eobrun--;
		return;
	}
	while (k <= se) {
		int rs = decodeSymbol(b, &d->ac[c->ta]), r = rs >> 4, s = rs & 15;

		if (s == 0) {
			if (r < 15) {
				d->eobrun = (1 << r) - 1;
				if (r)
					d->eobrun += getBits(b, r);
				break;
			}
			k += 16;
		} else {
			k += r;
			if (k > 63)
				break;
			blk[zigzag[k]] = (short)(extend(b, s) * (1 << al));
			k++;
		}
	}
}

static void refine(Bits *b, short *p, int bit)
{
	if (getBit(b) && (*p & bit) == 0) {
		if (*p > 0)
			*p = (short)(*p + bit);
		else
			*p = (short)(*p - bit);
	}
}

static void decodeACRefine(Decoder *d, Component *c, short *blk, int ss, int se, int al)
{
	Bits *b = &d->bits;
	int bit = 1 << al, k = ss;

	if (d->eobrun > 0) {
		d->eobrun--;
		for (k = ss; k <= se; k++)
			if (blk[zigzag[k]] != 0)
				refine(b, &blk[zigzag[k]], bit);
		return;
	}
	while (k <= se) {
		int rs = decodeSymbol(b, &d->ac[c->ta]), r = rs >> 4, s = rs & 15;

		if (s == 0) {
			if (r < 15) {
				d->eobrun = (1 << r) - 1;
				if (r)
					d->eobrun += getBits(b, r);
				r = 64;	/* the rest of the block: only refinements */
			}
		} else {
			s = getBit(b) ? bit : -bit;
		}
		while (k <= se) {
			short *p = &blk[zigzag[k++]];

			if (*p != 0) {
				refine(b, p, bit);
			} else {
				if (r == 0) {
					*p = (short)s;
					break;
				}
				r--;
			}
		}
	}
}

static void decodeBlock(Decoder *d, Component *c, int bx, int by, int ss, int se, int ah, int al)
{
	short *blk = c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;

	if (!d->progressive)
		decodeBaseline(d, c, blk);
	else if (ss == 0)
		ah ? decodeDCRefine(d, blk, al) : decodeDCFirst(d, c, blk, al);
	else
		ah ? decodeACRefine(d, c, blk, ss, se, al) : decodeACFirst(d, c, blk, ss, se, al);
}

/* past the RSTn marker: the predictors and the run start again */
static void restartScan(Decoder *d, Component **sc, int n)
{
	Bits *b = &d->bits;
	int i;

	while (b->p + 1 < b->end && !(b->p[0] == 0xFF && b->p[1] >= 0xD0 && b->p[1] <= 0xD7))
		b->p++;
	if (b->p + 1 < b->end)
		b->p += 2;
	b->buf = 0;
	b->count = 0;
	b->marker = 0;
	d->eobrun = 0;
	for (i = 0; i < n; i++)
		sc[i]->pred = 0;
}

static int decodeScan(Decoder *d, const unsigned char *p, int len)
{
	Component *sc[4];
	int n = p[0], i, ss, se, ah, al, units = 0;

	if (n < 1 || n > 4 || len < 4 + 2 * n)
		return 0;
	for (i = 0; i < n; i++) {
		int id = p[1 + 2 * i], tables = p[2 + 2 * i], j;

		sc[i] = NULL;
		for (j = 0; j < d->ncomp; j++)
			if (d->comp[j].id == id)
				sc[i] = &d->comp[j];
		if (sc[i] == NULL)
			return 0;
		sc[i]->td = (tables >> 4) & 3;
		sc[i]->ta = tables & 3;
		sc[i]->pred = 0;
	}
	ss = p[1 + 2 * n];
	se = p[2 + 2 * n];
	ah = p[3 + 2 * n] >> 4;
	al = p[3 + 2 * n] & 15;
	if (!d->progressive) {
		ss = 0;
		se = 63;
		ah = al = 0;
	}
	if (ss > 63 || se > 63 || ss > se || al > 13)
		return 0;
	d->eobrun = 0;
	d->bits.p = p + len;
	d->bits.end = d->end;
	d->bits.buf = 0;
	d->bits.count = 0;
	d->bits.marker = 0;
	if (n == 1) {
		/* non-interleaved: the blocks of the component that hold pixels, row by row */
		Component *c = sc[0];
		int x, y;

		for (y = 0; y < c->ch; y++)
			for (x = 0; x < c->cw; x++) {
				if (d->restart && units && units % d->restart == 0)
					restartScan(d, sc, n);
				decodeBlock(d, c, x, y, ss, se, ah, al);
				units++;
			}
	} else {
		int mx, my;

		for (my = 0; my < d->mcuy; my++)
			for (mx = 0; mx < d->mcux; mx++) {
				if (d->restart && units && units % d->restart == 0)
					restartScan(d, sc, n);
				for (i = 0; i < n; i++) {
					Component *c = sc[i];
					int x, y;

					for (y = 0; y < c->v; y++)
						for (x = 0; x < c->h; x++)
							decodeBlock(d, c, mx * c->h + x, my * c->v + y, ss, se, ah, al);
				}
				units++;
			}
	}
	return 1;
}

/* --- the samples ------------------------------------------------------------------ */

/*
 * [x][u]: C(u)/2 cos((2x+1)u pi/16), C(0) = 1/sqrt(2), C(u) = 1 otherwise;
 * written out, so that decoding reads it and writes nothing (it may run
 * on any thread). Each value is the float the formula gives, written
 * with the digits that bring it back (tests/test_raster.c decodes JPEGs).
 */
static const float idctTable[8][8] = {
	{ 0.353553385f, 0.490392625f, 0.461939752f, 0.415734798f, 0.353553385f, 0.277785122f, 0.191341713f, 0.0975451618f },
	{ 0.353553385f, 0.415734798f, 0.191341713f, -0.0975451618f, -0.353553385f, -0.490392625f, -0.461939752f, -0.277785122f },
	{ 0.353553385f, 0.277785122f, -0.191341713f, -0.490392625f, -0.353553385f, 0.0975451618f, 0.461939752f, 0.415734798f },
	{ 0.353553385f, 0.0975451618f, -0.461939752f, -0.277785122f, 0.353553385f, 0.415734798f, -0.191341713f, -0.490392625f },
	{ 0.353553385f, -0.0975451618f, -0.461939752f, 0.277785122f, 0.353553385f, -0.415734798f, -0.191341713f, 0.490392625f },
	{ 0.353553385f, -0.277785122f, -0.191341713f, 0.490392625f, -0.353553385f, -0.0975451618f, 0.461939752f, -0.415734798f },
	{ 0.353553385f, -0.415734798f, 0.191341713f, 0.0975451618f, -0.353553385f, 0.490392625f, -0.461939752f, 0.277785122f },
	{ 0.353553385f, -0.490392625f, 0.461939752f, -0.415734798f, 0.353553385f, -0.277785122f, 0.191341713f, -0.0975451618f }
};
/* the same, [u][x]: a frequency's weights at the 8 points in a row, so that a pass reads them in order */
static const float idctColumns[8][8] = {
	{ 0.353553385f, 0.353553385f, 0.353553385f, 0.353553385f, 0.353553385f, 0.353553385f, 0.353553385f, 0.353553385f },
	{ 0.490392625f, 0.415734798f, 0.277785122f, 0.0975451618f, -0.0975451618f, -0.277785122f, -0.415734798f, -0.490392625f },
	{ 0.461939752f, 0.191341713f, -0.191341713f, -0.461939752f, -0.461939752f, -0.191341713f, 0.191341713f, 0.461939752f },
	{ 0.415734798f, -0.0975451618f, -0.490392625f, -0.277785122f, 0.277785122f, 0.490392625f, 0.0975451618f, -0.415734798f },
	{ 0.353553385f, -0.353553385f, -0.353553385f, 0.353553385f, 0.353553385f, -0.353553385f, -0.353553385f, 0.353553385f },
	{ 0.277785122f, -0.490392625f, 0.0975451618f, 0.415734798f, -0.415734798f, -0.0975451618f, 0.490392625f, -0.277785122f },
	{ 0.191341713f, -0.461939752f, 0.461939752f, -0.191341713f, -0.191341713f, 0.461939752f, -0.461939752f, 0.191341713f },
	{ 0.0975451618f, -0.277785122f, 0.415734798f, -0.490392625f, 0.490392625f, -0.415734798f, 0.277785122f, -0.0975451618f }
};
/* a block made half as large (4 samples a side): its lowest frequencies at 4 points, [x][u]: C(u)/2 cos((2x+1)u pi/8) */
static const float idct4Table[4][4] = {
	{ 0.353553385f, 0.461939752f, 0.353553385f, 0.191341713f },
	{ 0.353553385f, 0.191341713f, -0.353553385f, -0.461939752f },
	{ 0.353553385f, -0.191341713f, -0.353553385f, 0.461939752f },
	{ 0.353553385f, -0.461939752f, 0.353553385f, -0.191341713f }
};

/*
 * v + 128 rounded to the nearest integer, ties to even (lrintf's in the
 * default rounding mode), held to 0..255: between 0 and 255 a float plus
 * 2^23, whose step there is 1, is rounded so by the addition itself
 * (without a call to the C library for each sample)
 */
static unsigned char clampSample(float v)
{
	float t = v + 128.0f;

	/* held first (0 and 255 round to themselves), so that a row's samples go without a branch */
	t = t < 0.0f ? 0.0f : t;
	t = t > 255.0f ? 255.0f : t;
	return (unsigned char)(int)((float)(t + 8388608.0f) - 8388608.0f);
}

/*
 * Each sample is the sum of the same products, added in the same order,
 * as the formula written per sample gives it; the sums of a row of 8 are
 * made side by side, so that the compiler may work them in one vector.
 */
static void idctBlock(const short *blk, const unsigned short *q, unsigned char *out, int stride)
{
	float f[64], tmp[64];
	int x, y, u, ac = 0, rows = 0;

	for (u = 0; u < 64; u++) {
		f[u] = (float)blk[u] * (float)q[u];
		if (u && blk[u])
			ac = 1;
	}
	if (!ac) {
		unsigned char v = clampSample(f[0] / 8.0f);

		for (y = 0; y < 8; y++)
			memset(out + y * stride, v, 8);
		return;
	}
	/* the rows: tmp[v][x] = sum over u, up to the last coefficient that is not 0 */
	for (y = 0; y < 8; y++) {
		float s[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
		int last = 7;

		while (last >= 0 && f[y * 8 + last] == 0)
			last--;
		if (last >= 0)
			rows = y + 1;
		for (u = 0; u <= last; u++)
			for (x = 0; x < 8; x++)
				s[x] += idctColumns[u][x] * f[y * 8 + u];
		memcpy(tmp + y * 8, s, sizeof(s));
	}
	/* the columns, without the rows of zeros at the bottom */
	for (y = 0; y < 8; y++) {
		float s[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };

		for (u = 0; u < rows; u++)
			for (x = 0; x < 8; x++)
				s[x] += idctTable[y][u] * tmp[u * 8 + x];
		for (x = 0; x < 8; x++)
			out[y * stride + x] = clampSample(s[x]);
	}
}

/*
 * A block as 4 x 4 samples, half its size: its 4 lowest frequencies each
 * way, what each 2 x 2 of its pixels would average to (libjpeg's scaled
 * decoding), the full block never computed.
 */
static void idctHalf(const short *blk, const unsigned short *q, unsigned char *out, int stride)
{
	float f[16], tmp[16];
	int x, y, u;

	for (y = 0; y < 4; y++)
		for (u = 0; u < 4; u++)
			f[y * 4 + u] = (float)blk[y * 8 + u] * (float)q[y * 8 + u];
	for (y = 0; y < 4; y++)
		for (x = 0; x < 4; x++) {
			float s = 0;

			for (u = 0; u < 4; u++)
				s += idct4Table[x][u] * f[y * 4 + u];
			tmp[y * 4 + x] = s;
		}
	for (x = 0; x < 4; x++)
		for (y = 0; y < 4; y++) {
			float s = 0;

			for (u = 0; u < 4; u++)
				s += idct4Table[y][u] * tmp[u * 4 + x];
			out[y * stride + x] = clampSample(s);
		}
}

/* every block to samples: 8 x 8, or fewer when the image is made smaller (scale 2: 4 x 4; 8: one) */
static int makeSamples(Decoder *d, int scale)
{
	int i;

	for (i = 0; i < d->ncomp; i++) {
		Component *c = &d->comp[i];
		int unit = 8 / scale, stride = c->bw * unit, x, y;

		c->pixels = malloc((size_t)stride * (size_t)(c->bh * unit));
		if (c->pixels == NULL)
			return 0;
		for (y = 0; y < c->bh; y++)
			for (x = 0; x < c->bw; x++) {
				const short *blk = c->coef + ((size_t)y * (size_t)c->bw + (size_t)x) * 64;

				unsigned char *out = c->pixels + (size_t)y * (size_t)unit * (size_t)stride + (size_t)x * (size_t)unit;

				if (unit == 1)
					*out = clampSample((float)blk[0] * (float)d->quant[c->tq][0] / 8.0f);
				else if (unit == 8)
					idctBlock(blk, d->quant[c->tq], out, stride);
				else
					idctHalf(blk, d->quant[c->tq], out, stride);
			}
	}
	return 1;
}

static unsigned char clamp255(int v)
{
	return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* the colors: each component's sample under the pixel (its sampling replicated) */
static RImage *makeImage(Decoder *d, int scale)
{
	int w = (d->width + scale - 1) / scale, h = (d->height + scale - 1) / scale, x, y, i;
	RImage *img = RCreateImage((unsigned)w, (unsigned)h, 0);
	int rgb = d->ncomp == 3 && ((d->adobe && d->transform == 0) ||
				    (d->comp[0].id == 'R' && d->comp[1].id == 'G' && d->comp[2].id == 'B'));
	/* each component's column under each pixel, worked out once */
	int *columns = img ? malloc(sizeof(int) * (size_t)w * (size_t)d->ncomp) : NULL;

	if (columns == NULL) {
		if (img)
			RReleaseImage(img);
		return NULL;
	}
	for (i = 0; i < d->ncomp; i++)
		for (x = 0; x < w; x++)
			columns[i * w + x] = x * d->comp[i].h / d->hmax;
	for (y = 0; y < h; y++) {
		unsigned char *out = img->data + (size_t)y * (size_t)w * 3;
		const unsigned char *rows[4];
		int stride[4];

		for (i = 0; i < d->ncomp; i++) {
			Component *c = &d->comp[i];

			stride[i] = c->bw * (8 / scale);
			rows[i] = c->pixels + (size_t)(y * c->v / d->vmax) * (size_t)stride[i];
		}
		if (d->ncomp == 3 && !rgb) {
			/* YCbCr, the most of them: the same sums as below, without the cases */
			const int *c0 = columns, *c1 = columns + w, *c2 = columns + 2 * w;

			for (x = 0; x < w; x++) {
				int Y = rows[0][c0[x]] << 16, cb = rows[1][c1[x]] - 128, cr = rows[2][c2[x]] - 128;

				out[0] = clamp255((Y + 91881 * cr + 32768) >> 16);
				out[1] = clamp255((Y - 22554 * cb - 46802 * cr + 32768) >> 16);
				out[2] = clamp255((Y + 116130 * cb + 32768) >> 16);
				out += 3;
			}
			continue;
		}
		for (x = 0; x < w; x++) {
			int s[4] = { 0, 0, 0, 255 };

			for (i = 0; i < d->ncomp; i++)
				s[i] = rows[i][columns[i * w + x]];
			if (d->ncomp < 3) {
				out[0] = out[1] = out[2] = (unsigned char)s[0];
			} else if (rgb) {
				out[0] = (unsigned char)s[0];
				out[1] = (unsigned char)s[1];
				out[2] = (unsigned char)s[2];
			} else {
				int Y = s[0] << 16, cb = s[1] - 128, cr = s[2] - 128;
				int r = (Y + 91881 * cr + 32768) >> 16;
				int g = (Y - 22554 * cb - 46802 * cr + 32768) >> 16;
				int b = (Y + 116130 * cb + 32768) >> 16;

				if (d->ncomp == 4 && !(d->adobe && d->transform == 0)) {
					/* YCCK: the CMY came as YCbCr */
					r = 255 - clamp255(r);
					g = 255 - clamp255(g);
					b = 255 - clamp255(b);
				} else if (d->ncomp == 4) {
					r = s[0];
					g = s[1];
					b = s[2];
				}
				if (d->ncomp == 4) {
					/* Adobe's CMYK is stored inverted: the color times the black */
					r = (clamp255(r) * s[3] + 127) / 255;
					g = (clamp255(g) * s[3] + 127) / 255;
					b = (clamp255(b) * s[3] + 127) / 255;
				}
				out[0] = clamp255(r);
				out[1] = clamp255(g);
				out[2] = clamp255(b);
			}
			out += 3;
		}
	}
	free(columns);
	return img;
}

/* Exif's orientation: 1 upright, 2 mirrored, 3 turned 180, 4 flipped, 5-8 with the sides swapped */
static RImage *orient(RImage *img, int o)
{
	unsigned w = img->width, h = img->height, x, y;
	int swap = o >= 5 && o <= 8;
	RImage *out;

	if (o < 2 || o > 8)
		return img;
	out = RCreateImage(swap ? h : w, swap ? w : h, 0);
	if (out == NULL)
		return img;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			unsigned dx, dy;

			switch (o) {
			case 2: dx = w - 1 - x; dy = y; break;
			case 3: dx = w - 1 - x; dy = h - 1 - y; break;
			case 4: dx = x; dy = h - 1 - y; break;
			case 5: dx = y; dy = x; break;
			case 6: dx = h - 1 - y; dy = x; break;
			case 7: dx = h - 1 - y; dy = w - 1 - x; break;
			default: dx = y; dy = w - 1 - x; break;	/* 8 */
			}
			memcpy(out->data + ((size_t)dy * out->width + dx) * 3, img->data + ((size_t)y * w + x) * 3, 3);
		}
	RReleaseImage(img);
	return out;
}

static unsigned rd16(const unsigned char *p, int le)
{
	return le ? (unsigned)(p[0] | p[1] << 8) : (unsigned)(p[0] << 8 | p[1]);
}

static unsigned long rd32(const unsigned char *p, int le)
{
	return le ? (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24 :
		(unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | (unsigned long)p[3];
}

static void readExif(Decoder *d, const unsigned char *p, int len)
{
	const unsigned char *t = p + 6;
	int tl = len - 6, le, i, n;
	unsigned long ifd;

	if (len < 14 || memcmp(p, "Exif\0\0", 6) != 0)
		return;
	if (memcmp(t, "II*\0", 4) == 0)
		le = 1;
	else if (memcmp(t, "MM\0*", 4) == 0)
		le = 0;
	else
		return;
	ifd = rd32(t + 4, le);
	if (ifd + 2 > (unsigned long)tl)
		return;
	n = (int)rd16(t + ifd, le);
	for (i = 0; i < n && ifd + 2 + (unsigned long)(i + 1) * 12 <= (unsigned long)tl; i++) {
		const unsigned char *e = t + ifd + 2 + i * 12;

		if (rd16(e, le) == 0x0112)
			d->orientation = (int)rd16(e + 8, le);
	}
}

/* --- the markers ------------------------------------------------------------------ */

static int readFrame(Decoder *d, const unsigned char *p, int len)
{
	int i;

	if (len < 6 || p[0] != 8 || d->frame)
		return 0;	/* 12-bit samples: not here */
	d->height = (int)rd16(p + 1, 0);
	d->width = (int)rd16(p + 3, 0);
	d->ncomp = p[5];
	if (d->width <= 0 || d->height <= 0 || d->ncomp < 1 || d->ncomp > 4 || len < 6 + 3 * d->ncomp ||
	    (double)d->width * d->height > 400e6)
		return 0;
	d->hmax = d->vmax = 1;
	for (i = 0; i < d->ncomp; i++) {
		Component *c = &d->comp[i];

		c->id = p[6 + 3 * i];
		c->h = p[7 + 3 * i] >> 4;
		c->v = p[7 + 3 * i] & 15;
		c->tq = p[8 + 3 * i] & 3;
		if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4)
			return 0;
		if (c->h > d->hmax)
			d->hmax = c->h;
		if (c->v > d->vmax)
			d->vmax = c->v;
	}
	d->mcux = (d->width + 8 * d->hmax - 1) / (8 * d->hmax);
	d->mcuy = (d->height + 8 * d->vmax - 1) / (8 * d->vmax);
	for (i = 0; i < d->ncomp; i++) {
		Component *c = &d->comp[i];

		c->bw = d->mcux * c->h;
		c->bh = d->mcuy * c->v;
		c->cw = ((d->width * c->h + d->hmax - 1) / d->hmax + 7) / 8;
		c->ch = ((d->height * c->v + d->vmax - 1) / d->vmax + 7) / 8;
		c->coef = calloc((size_t)c->bw * (size_t)c->bh, 64 * sizeof(short));
		if (c->coef == NULL)
			return 0;
	}
	d->frame = 1;
	return 1;
}

static int readQuant(Decoder *d, const unsigned char *p, int len)
{
	while (len > 0) {
		int precision = p[0] >> 4, id = p[0] & 3, k, size = precision ? 129 : 65;

		if (len < size)
			return 0;
		for (k = 0; k < 64; k++)
			d->quant[id][zigzag[k]] = (unsigned short)(precision ? rd16(p + 1 + 2 * k, 0) : p[1 + k]);
		p += size;
		len -= size;
	}
	return 1;
}

static int readHuffman(Decoder *d, const unsigned char *p, int len)
{
	while (len > 17) {
		int cls = p[0] >> 4, id = p[0] & 3, n = 0, k;

		for (k = 0; k < 16; k++)
			n += p[1 + k];
		if (n > 256 || len < 17 + n)
			return 0;
		buildHuffman(cls ? &d->ac[id] : &d->dc[id], p + 1, p + 17, n);
		p += 17 + n;
		len -= 17 + n;
	}
	return 1;
}

/* the next marker after a scan's data (the restart markers belong to it) */
static const unsigned char *afterScan(const unsigned char *p, const unsigned char *end)
{
	while (p + 1 < end) {
		if (p[0] == 0xFF && p[1] != 0 && p[1] != 0xFF && !(p[1] >= 0xD0 && p[1] <= 0xD7))
			return p;
		p++;
	}
	return end;
}

static void freeDecoder(Decoder *d)
{
	int i;

	for (i = 0; i < 4; i++) {
		free(d->comp[i].coef);
		free(d->comp[i].pixels);
	}
}

/*
 * The image of JPEG data; with maxW and maxH (0: no limit) at an eighth of
 * its size when that is still as large as they ask.
 */
/*
 * Made smaller as it is decoded, for maxW x maxH (as shown: turned by its
 * Exif orientation): an eighth when that is enough; half when that is still
 * twice as large, what is made smaller after keeping all its detail (most
 * of the time of decoding is reading the blocks, not computing them: an
 * eighth or a quarter would gain little more); 1: its own size.
 */
static int scaleFor(const Decoder *d, int maxW, int maxH)
{
	int w = d->orientation >= 5 ? d->height : d->width, h = d->orientation >= 5 ? d->width : d->height;

	if (maxW <= 0)
		return 1;
	if (w / 8 >= maxW && (maxH <= 0 || h / 8 >= maxH))
		return 8;
	if (w / 4 >= maxW && (maxH <= 0 || h / 4 >= maxH))
		return 2;
	return 1;
}

RImage *R_DecodeJPEG(const unsigned char *data, size_t size, int maxW, int maxH)
{
	Decoder *d;
	const unsigned char *p = data, *end = data + size;
	RImage *img = NULL;
	int ok = 1, scans = 0, scale;

	if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	d = calloc(1, sizeof(Decoder));
	if (d == NULL) {
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	d->data = data;
	d->end = end;
	p += 2;
	while (ok && p + 4 <= end) {
		int marker, len;

		if (p[0] != 0xFF) {
			p++;	/* garbage between segments */
			continue;
		}
		marker = p[1];
		if (marker == 0xFF) {
			p++;	/* fill bytes */
			continue;
		}
		if (marker == 0xD9)
			break;
		if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
			p += 2;
			continue;
		}
		len = (int)rd16(p + 2, 0);
		if (len < 2 || p + 2 + len > end)
			break;
		switch (marker) {
		case 0xC0:
		case 0xC1:
		case 0xC2:
			d->progressive = marker == 0xC2;
			ok = readFrame(d, p + 4, len - 2);
			break;
		case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB:
		case 0xCD: case 0xCE: case 0xCF:
			ok = 0;	/* lossless, hierarchical, arithmetic */
			break;
		case 0xC4:
			ok = readHuffman(d, p + 4, len - 2);
			break;
		case 0xDB:
			ok = readQuant(d, p + 4, len - 2);
			break;
		case 0xDD:
			d->restart = (int)rd16(p + 4, 0);
			break;
		case 0xE0:
			if (len >= 7 && memcmp(p + 4, "JFIF", 5) == 0)
				d->jfif = 1;
			break;
		case 0xE1:
			readExif(d, p + 4, len - 2);
			break;
		case 0xEE:
			if (len >= 14 && memcmp(p + 4, "Adobe", 5) == 0) {
				d->adobe = 1;
				d->transform = p[4 + 11];
			}
			break;
		case 0xDA:
			if (!d->frame) {
				ok = 0;
				break;
			}
			ok = decodeScan(d, p + 4, len - 2);
			scans++;
			p = ok ? afterScan(d->bits.p, end) : end;
			continue;
		default:
			break;
		}
		p += 2 + len;
	}
	if (d->frame && scans > 0) {
		scale = scaleFor(d, maxW, maxH);
		if (makeSamples(d, scale))
			img = makeImage(d, scale);
		if (img)
			img = orient(img, d->orientation);
		else
			RErrorCode = RERR_NOMEMORY;
	} else {
		RErrorCode = RERR_BADIMAGEFILE;
	}
	freeDecoder(d);
	free(d);
	return img;
}

unsigned char *R_ReadFile(const char *file, size_t *size)
{
	FILE *f = fopen(file, "rb");
	unsigned char *buf = NULL;
	long n;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
	    (buf = malloc((size_t)n)) != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	} else if (buf) {
		*size = (size_t)n;
	}
	fclose(f);
	if (buf == NULL)
		RErrorCode = RERR_READ;
	return buf;
}

RImage *R_LoadJPEG(const char *file, int maxW, int maxH)
{
	size_t size = 0;
	unsigned char *buf = R_ReadFile(file, &size);
	RImage *img;

	if (buf == NULL)
		return NULL;
	img = R_DecodeJPEG(buf, size, maxW, maxH);
	free(buf);
	return img;
}
