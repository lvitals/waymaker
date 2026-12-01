/*
 * jpegsave.c -- a JPEG encoder (ITU T.81 baseline, JFIF)
 *
 * Huffman-coded baseline JPEG, 8-bit samples, the tables of Annex K: the
 * luminance and the two chrominances at full resolution (4:4:4), so the
 * small coloured letters of a screenshot keep their edges. The quality is
 * the scale libjpeg gives to the tables of Annex K (1-100, 75 its default).
 * A translucent pixel is laid over black, as grim's JPEG does.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wraster.h"
#include "rasterP.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const unsigned char zigzag[64] = {
	0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
	41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
	30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* Annex K.1, in the natural order */
static const unsigned char lumaQ[64] = {
	16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
	14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
	18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
	49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99
};
static const unsigned char chromaQ[64] = {
	17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
	99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99
};

/* Annex K.3: the counts of the codes of each length (1-16), then the values */
static const unsigned char dcLumaBits[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const unsigned char dcLumaVal[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char dcChromaBits[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const unsigned char dcChromaVal[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char acLumaBits[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const unsigned char acLumaVal[162] = {
	0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
	0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
	0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
	0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
	0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
	0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
	0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
	0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
	0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
};
static const unsigned char acChromaBits[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const unsigned char acChromaVal[162] = {
	0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
	0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
	0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
	0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
	0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
	0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
	0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
	0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
	0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
};

typedef struct {
	unsigned short code[256];
	unsigned char size[256];
} HuffTable;

typedef struct {
	unsigned char *data;
	size_t size, cap;
	int failed;
	unsigned long bits;	/* waiting to be written, the oldest highest */
	int nbits;
} Out;

static void put(Out *o, const void *bytes, size_t n)
{
	if (o->failed)
		return;
	if (o->size + n > o->cap) {
		size_t cap = o->cap ? o->cap * 2 : 65536;
		unsigned char *d;

		while (cap < o->size + n)
			cap *= 2;
		d = realloc(o->data, cap);
		if (d == NULL) {
			o->failed = 1;
			return;
		}
		o->data = d;
		o->cap = cap;
	}
	memcpy(o->data + o->size, bytes, n);
	o->size += n;
}

static void put8(Out *o, unsigned v)
{
	unsigned char b = (unsigned char)v;

	put(o, &b, 1);
}

static void put16(Out *o, unsigned v)
{
	put8(o, v >> 8);
	put8(o, v & 0xff);
}

/* the bits of the entropy-coded data, a 0 stuffed after each 0xff */
static void putBits(Out *o, unsigned value, int n)
{
	o->bits = (o->bits << n) | (value & ((1u << n) - 1));
	o->nbits += n;
	while (o->nbits >= 8) {
		unsigned b = (unsigned)(o->bits >> (o->nbits - 8)) & 0xff;

		put8(o, b);
		if (b == 0xff)
			put8(o, 0);
		o->nbits -= 8;
	}
}

static void flushBits(Out *o)
{
	if (o->nbits > 0)
		putBits(o, 0x7f, 8 - o->nbits);	/* padded with ones */
	o->bits = 0;
	o->nbits = 0;
}

static void buildHuff(HuffTable *t, const unsigned char *bits, const unsigned char *vals)
{
	unsigned code = 0;
	int len, i, k = 0;

	memset(t, 0, sizeof(*t));
	for (len = 1; len <= 16; len++) {
		for (i = 0; i < bits[len - 1]; i++, k++) {
			t->code[vals[k]] = (unsigned short)code++;
			t->size[vals[k]] = (unsigned char)len;
		}
		code <<= 1;
	}
}

static void scaleTable(const unsigned char *base, int quality, unsigned char *out)
{
	int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality, i;

	for (i = 0; i < 64; i++) {
		int v = (base[i] * scale + 50) / 100;

		out[i] = (unsigned char)(v < 1 ? 1 : v > 255 ? 255 : v);
	}
}

/* the DCT of a block of 8x8 samples (centered on 0), separable */
static void fdct(const float *in, float *out)
{
	static float c[8][8];
	static int ready;
	float tmp[64];
	int u, x, y;

	if (!ready) {
		for (u = 0; u < 8; u++)
			for (x = 0; x < 8; x++)
				c[u][x] = (float)((u == 0 ? sqrt(0.125) : 0.5) * cos((2 * x + 1) * u * M_PI / 16));
		ready = 1;
	}
	for (y = 0; y < 8; y++)
		for (u = 0; u < 8; u++) {
			float s = 0;

			for (x = 0; x < 8; x++)
				s += c[u][x] * in[y * 8 + x];
			tmp[y * 8 + u] = s;
		}
	for (u = 0; u < 8; u++)
		for (x = 0; x < 8; x++) {
			float s = 0;

			for (y = 0; y < 8; y++)
				s += c[u][y] * tmp[y * 8 + x];
			out[u * 8 + x] = s;
		}
}

static int bitCount(int v)
{
	int n = 0;

	if (v < 0)
		v = -v;
	while (v) {
		n++;
		v >>= 1;
	}
	return n;
}

static void encodeBlock(Out *o, const float *samples, const unsigned char *q, int *dc, const HuffTable *dct,
			const HuffTable *act)
{
	float coef[64];
	int z[64], i, run = 0, diff, n;

	fdct(samples, coef);
	for (i = 0; i < 64; i++) {
		float v = coef[zigzag[i]] / q[zigzag[i]];

		z[i] = (int)(v < 0 ? v - 0.5f : v + 0.5f);
	}
	diff = z[0] - *dc;
	*dc = z[0];
	n = bitCount(diff);
	putBits(o, dct->code[n], dct->size[n]);
	if (n)
		putBits(o, (unsigned)(diff < 0 ? diff - 1 : diff), n);
	for (i = 1; i < 64; i++) {
		if (z[i] == 0) {
			run++;
			continue;
		}
		while (run > 15) {
			putBits(o, act->code[0xf0], act->size[0xf0]);	/* sixteen zeros */
			run -= 16;
		}
		n = bitCount(z[i]);
		putBits(o, act->code[(run << 4) | n], act->size[(run << 4) | n]);
		putBits(o, (unsigned)(z[i] < 0 ? z[i] - 1 : z[i]), n);
		run = 0;
	}
	if (run)
		putBits(o, act->code[0], act->size[0]);	/* the end of the block */
}

static void putQuant(Out *o, int id, const unsigned char *q)
{
	int i;

	put16(o, 0xffdb);
	put16(o, 67);
	put8(o, (unsigned)id);
	for (i = 0; i < 64; i++)
		put8(o, q[zigzag[i]]);
}

static void putHuff(Out *o, int klass, int id, const unsigned char *bits, const unsigned char *vals, int nvals)
{
	put16(o, 0xffc4);
	put16(o, (unsigned)(3 + 16 + nvals));
	put8(o, (unsigned)(klass << 4 | id));
	put(o, bits, 16);
	put(o, vals, (size_t)nvals);
}

unsigned char *RSaveJPEGToMemory(RImage *image, int quality, size_t *size)
{
	static const unsigned char jfif[] = { 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
	unsigned char q[2][64];
	HuffTable dcL, dcC, acL, acC;
	Out o;
	int bpp = image->format == RRGBAFormat ? 4 : 3, w = image->width, h = image->height;
	int bx, by, x, y, c, dc[3] = { 0, 0, 0 };
	float block[3][64];

	if (w <= 0 || h <= 0 || w > 65535 || h > 65535) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	if (quality < 1)
		quality = 1;
	if (quality > 100)
		quality = 100;
	memset(&o, 0, sizeof(o));
	scaleTable(lumaQ, quality, q[0]);
	scaleTable(chromaQ, quality, q[1]);
	buildHuff(&dcL, dcLumaBits, dcLumaVal);
	buildHuff(&dcC, dcChromaBits, dcChromaVal);
	buildHuff(&acL, acLumaBits, acLumaVal);
	buildHuff(&acC, acChromaBits, acChromaVal);

	put16(&o, 0xffd8);
	put16(&o, 0xffe0);
	put16(&o, 2 + sizeof(jfif));
	put(&o, jfif, sizeof(jfif));
	putQuant(&o, 0, q[0]);
	putQuant(&o, 1, q[1]);
	put16(&o, 0xffc0);	/* baseline, three components at full resolution */
	put16(&o, 17);
	put8(&o, 8);
	put16(&o, (unsigned)h);
	put16(&o, (unsigned)w);
	put8(&o, 3);
	for (c = 0; c < 3; c++) {
		put8(&o, (unsigned)c + 1);
		put8(&o, 0x11);
		put8(&o, c ? 1 : 0);
	}
	putHuff(&o, 0, 0, dcLumaBits, dcLumaVal, 12);
	putHuff(&o, 1, 0, acLumaBits, acLumaVal, 162);
	putHuff(&o, 0, 1, dcChromaBits, dcChromaVal, 12);
	putHuff(&o, 1, 1, acChromaBits, acChromaVal, 162);
	put16(&o, 0xffda);
	put16(&o, 12);
	put8(&o, 3);
	for (c = 0; c < 3; c++) {
		put8(&o, (unsigned)c + 1);
		put8(&o, c ? 0x11 : 0x00);
	}
	put8(&o, 0);
	put8(&o, 63);
	put8(&o, 0);

	for (by = 0; by < h; by += 8)
		for (bx = 0; bx < w; bx += 8) {
			for (y = 0; y < 8; y++)
				for (x = 0; x < 8; x++) {
					/* the last row and column repeated past the edges */
					int sx = bx + x < w ? bx + x : w - 1, sy = by + y < h ? by + y : h - 1;
					const unsigned char *p = image->data + ((size_t)sy * (size_t)w + (size_t)sx) * (size_t)bpp;
					float a = bpp == 4 ? p[3] / 255.0f : 1.0f;
					float r = p[0] * a, g = p[1] * a, b = p[2] * a;

					block[0][y * 8 + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128;
					block[1][y * 8 + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
					block[2][y * 8 + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
				}
			encodeBlock(&o, block[0], q[0], &dc[0], &dcL, &acL);
			encodeBlock(&o, block[1], q[1], &dc[1], &dcC, &acC);
			encodeBlock(&o, block[2], q[1], &dc[2], &dcC, &acC);
		}
	flushBits(&o);
	put16(&o, 0xffd9);
	if (o.failed) {
		free(o.data);
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	*size = o.size;
	return o.data;
}

int R_SaveJPEG(RImage *image, const char *file, int quality)
{
	size_t size = 0;
	unsigned char *data = RSaveJPEGToMemory(image, quality, &size);
	FILE *f;
	int ok;

	if (data == NULL)
		return 0;
	f = fopen(file, "wb");
	if (f == NULL) {
		free(data);
		RErrorCode = RERR_OPEN;
		return 0;
	}
	ok = fwrite(data, 1, size, f) == size;
	if (fclose(f) != 0)
		ok = 0;
	free(data);
	if (!ok)
		RErrorCode = RERR_WRITE;
	return ok;
}
