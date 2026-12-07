/*
 * png.c -- self-contained PNG reader and writer
 *
 * Reader: every color type (gray, RGB, palette, gray+alpha, RGBA), bit
 * depths 1-16, tRNS transparency and Adam7 interlacing.
 *
 * Writer: 8 bit RGB or RGBA, each row with the filter that leaves the
 * smallest sum of its bytes (the heuristic of the PNG specification,
 * 12.8), compressed by deflate (flate.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <WINGs/WCompress.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned char *RZlibDecode(const unsigned char *in, size_t inLen, size_t *outLen, size_t maxOut)
{
	return WMZlibDecompress(in, inLen, maxOut, outLen);
}

/* ------------------------------------------------------------------ */
/* PNG decoding                                                       */
/* ------------------------------------------------------------------ */

static unsigned long be32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
		((unsigned long)p[2] << 8) | p[3];
}

static int paeth(int a, int b, int c)
{
	int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);

	if (pa <= pb && pa <= pc)
		return a;
	if (pb <= pc)
		return b;
	return c;
}

static int unfilter(unsigned char *data, size_t rowBytes, unsigned rows, int bpp)
{
	unsigned y;
	size_t x;
	unsigned char *prev = NULL;

	for (y = 0; y < rows; y++) {
		unsigned char *row = data + y * (rowBytes + 1);
		int type = row[0];
		unsigned char *cur = row + 1;

		for (x = 0; x < rowBytes; x++) {
			int a = x >= (size_t)bpp ? cur[x - (size_t)bpp] : 0;
			int b = prev ? prev[x] : 0;
			int c = (prev && x >= (size_t)bpp) ? prev[x - (size_t)bpp] : 0;

			switch (type) {
			case 0:
				break;
			case 1:
				cur[x] = (unsigned char)(cur[x] + a);
				break;
			case 2:
				cur[x] = (unsigned char)(cur[x] + b);
				break;
			case 3:
				cur[x] = (unsigned char)(cur[x] + ((a + b) >> 1));
				break;
			case 4:
				cur[x] = (unsigned char)(cur[x] + paeth(a, b, c));
				break;
			default:
				return 0;
			}
		}
		prev = cur;
	}
	return 1;
}

typedef struct {
	unsigned width, height;
	int depth, colorType;
	unsigned char palette[256][4];
	int paletteSize;
	int hasTrns;
	unsigned trnsGray, trnsR, trnsG, trnsB;
} PNGInfo;

static int channelsOf(int colorType)
{
	switch (colorType) {
	case 0: return 1;
	case 2: return 3;
	case 3: return 1;
	case 4: return 2;
	case 6: return 4;
	default: return 0;
	}
}

/* Sample `index` of a row at the given bit depth. */
static unsigned sampleAt(const unsigned char *row, size_t index, int depth)
{
	switch (depth) {
	case 16:
		return ((unsigned)row[index * 2] << 8) | row[index * 2 + 1];
	case 8:
		return row[index];
	default: {
		size_t bit = index * (size_t)depth;
		int shift = 8 - depth - (int)(bit % 8);

		return (row[bit / 8] >> shift) & ((1u << depth) - 1);
	}
	}
}

static unsigned char scaleSample(unsigned v, int depth)
{
	switch (depth) {
	case 1: return (unsigned char)(v ? 255 : 0);
	case 2: return (unsigned char)(v * 85);
	case 4: return (unsigned char)(v * 17);
	case 16: return (unsigned char)(v >> 8);
	default: return (unsigned char)v;
	}
}

static void storePixel(RImage *img, const PNGInfo *info, const unsigned char *row,
		       unsigned col, unsigned x, unsigned y)
{
	unsigned char *d = img->data + ((size_t)y * info->width + x) * 4;
	int ch = channelsOf(info->colorType), dep = info->depth;
	size_t base = (size_t)col * (size_t)ch;
	unsigned v, r, g, b;

	switch (info->colorType) {
	case 0:
		v = sampleAt(row, base, dep);
		d[0] = d[1] = d[2] = scaleSample(v, dep);
		d[3] = (info->hasTrns && v == info->trnsGray) ? 0 : 255;
		break;
	case 2:
		r = sampleAt(row, base, dep);
		g = sampleAt(row, base + 1, dep);
		b = sampleAt(row, base + 2, dep);
		d[0] = scaleSample(r, dep);
		d[1] = scaleSample(g, dep);
		d[2] = scaleSample(b, dep);
		d[3] = (info->hasTrns && r == info->trnsR && g == info->trnsG && b == info->trnsB) ? 0 : 255;
		break;
	case 3:
		v = sampleAt(row, base, dep);
		if ((int)v >= info->paletteSize)
			v = 0;
		memcpy(d, info->palette[v], 4);
		break;
	case 4:
		d[0] = d[1] = d[2] = scaleSample(sampleAt(row, base, dep), dep);
		d[3] = scaleSample(sampleAt(row, base + 1, dep), dep);
		break;
	case 6:
		d[0] = scaleSample(sampleAt(row, base, dep), dep);
		d[1] = scaleSample(sampleAt(row, base + 1, dep), dep);
		d[2] = scaleSample(sampleAt(row, base + 2, dep), dep);
		d[3] = scaleSample(sampleAt(row, base + 3, dep), dep);
		break;
	}
}

static RImage *decodePNG(const unsigned char *buf, size_t size)
{
	static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	PNGInfo info;
	unsigned char *idat = NULL, *raw;
	size_t idatLen = 0, rawLen, pos = 8;
	RImage *img = NULL;
	int interlace = 0, ch, bitsPerPixel, bpp, seenHeader = 0, i;

	memset(&info, 0, sizeof(info));
	if (size < 8 || memcmp(buf, sig, 8) != 0) {
		RErrorCode = RERR_BADFORMAT;
		return NULL;
	}

	while (pos + 12 <= size) {
		unsigned long len = be32(buf + pos);
		const unsigned char *type = buf + pos + 4, *data = buf + pos + 8;

		if (len > size - pos - 12)
			goto bad;
		if (WMCrc32(WMCrc32Initial, type, len + 4) != be32(data + len))
			goto bad;

		if (memcmp(type, "IHDR", 4) == 0) {
			if (len != 13)
				goto bad;
			info.width = (unsigned)be32(data);
			info.height = (unsigned)be32(data + 4);
			info.depth = data[8];
			info.colorType = data[9];
			interlace = data[12];
			if (data[10] != 0 || data[11] != 0 || interlace > 1 || channelsOf(info.colorType) == 0)
				goto bad;
			seenHeader = 1;
		} else if (memcmp(type, "PLTE", 4) == 0) {
			info.paletteSize = (int)(len / 3);
			if (info.paletteSize > 256)
				goto bad;
			for (i = 0; i < info.paletteSize; i++) {
				info.palette[i][0] = data[i * 3];
				info.palette[i][1] = data[i * 3 + 1];
				info.palette[i][2] = data[i * 3 + 2];
				info.palette[i][3] = 255;
			}
		} else if (memcmp(type, "tRNS", 4) == 0) {
			info.hasTrns = 1;
			if (info.colorType == 3) {
				for (i = 0; i < (int)len && i < 256; i++)
					info.palette[i][3] = data[i];
			} else if (info.colorType == 0 && len >= 2) {
				info.trnsGray = ((unsigned)data[0] << 8) | data[1];
			} else if (info.colorType == 2 && len >= 6) {
				info.trnsR = ((unsigned)data[0] << 8) | data[1];
				info.trnsG = ((unsigned)data[2] << 8) | data[3];
				info.trnsB = ((unsigned)data[4] << 8) | data[5];
			}
		} else if (memcmp(type, "IDAT", 4) == 0) {
			unsigned char *n = realloc(idat, idatLen + len + 1);

			if (n == NULL) {
				RErrorCode = RERR_NOMEMORY;
				free(idat);
				return NULL;
			}
			idat = n;
			memcpy(idat + idatLen, data, len);
			idatLen += len;
		} else if (memcmp(type, "IEND", 4) == 0) {
			break;
		} else if (!(type[0] & 0x20)) {
			goto bad;	/* unknown critical chunk */
		}
		pos += len + 12;
	}
	if (!seenHeader || idat == NULL)
		goto bad;

	raw = WMZlibDecompress(idat, idatLen, 0, &rawLen);
	free(idat);
	idat = NULL;
	if (raw == NULL)
		goto bad;

	ch = channelsOf(info.colorType);
	bitsPerPixel = ch * info.depth;
	bpp = (bitsPerPixel + 7) / 8;
	img = RCreateImage(info.width, info.height, 1);
	if (img == NULL) {
		free(raw);
		return NULL;
	}

	if (!interlace) {
		size_t rowBytes = ((size_t)info.width * (size_t)bitsPerPixel + 7) / 8;
		unsigned x, y;

		if (rawLen < (rowBytes + 1) * info.height || !unfilter(raw, rowBytes, info.height, bpp)) {
			free(raw);
			RReleaseImage(img);
			goto bad;
		}
		for (y = 0; y < info.height; y++) {
			const unsigned char *row = raw + y * (rowBytes + 1) + 1;

			for (x = 0; x < info.width; x++)
				storePixel(img, &info, row, x, x, y);
		}
	} else {
		static const int sx[7] = { 0, 4, 0, 2, 0, 1, 0 }, sy[7] = { 0, 0, 4, 0, 2, 0, 1 };
		static const int dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, dy[7] = { 8, 8, 8, 4, 4, 2, 2 };
		size_t off = 0;
		int pass;

		for (pass = 0; pass < 7; pass++) {
			unsigned pw = (info.width + (unsigned)(dx[pass] - sx[pass] - 1)) / (unsigned)dx[pass];
			unsigned ph = (info.height + (unsigned)(dy[pass] - sy[pass] - 1)) / (unsigned)dy[pass];
			size_t rowBytes = ((size_t)pw * (size_t)bitsPerPixel + 7) / 8;
			unsigned x, y;

			if (pw == 0 || ph == 0)
				continue;
			if (off + (rowBytes + 1) * ph > rawLen || !unfilter(raw + off, rowBytes, ph, bpp)) {
				free(raw);
				RReleaseImage(img);
				goto bad;
			}
			for (y = 0; y < ph; y++) {
				const unsigned char *row = raw + off + y * (rowBytes + 1) + 1;

				for (x = 0; x < pw; x++)
					storePixel(img, &info, row, x, (unsigned)sx[pass] + x * (unsigned)dx[pass],
						   (unsigned)sy[pass] + y * (unsigned)dy[pass]);
			}
			off += (rowBytes + 1) * ph;
		}
	}
	free(raw);
	return img;

bad:
	free(idat);
	RErrorCode = RERR_BADIMAGEFILE;
	return NULL;
}

RImage *RCreateImageFromPNGData(const unsigned char *data, size_t size)
{
	return decodePNG(data, size);
}

RImage *R_LoadPNG(const char *file)
{
	FILE *f = fopen(file, "rb");
	unsigned char *buf = NULL;
	size_t len = 0, cap = 0, n;
	RImage *img;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			unsigned char *nb;

			cap = cap ? cap * 2 : 65536;
			nb = realloc(buf, cap);
			if (nb == NULL) {
				free(buf);
				fclose(f);
				RErrorCode = RERR_NOMEMORY;
				return NULL;
			}
			buf = nb;
		}
		n = fread(buf + len, 1, cap - len, f);
		if (n == 0)
			break;
		len += n;
	}
	if (ferror(f)) {
		free(buf);
		fclose(f);
		RErrorCode = RERR_READ;
		return NULL;
	}
	fclose(f);
	img = decodePNG(buf, len);
	free(buf);
	return img;
}

/* ------------------------------------------------------------------ */
/* PNG encoding                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned char *data;
	size_t len, cap;
	int failed;
} Buffer;

static void bufPut(Buffer *b, const void *p, size_t n)
{
	if (b->failed)
		return;
	if (b->len + n > b->cap) {
		size_t ncap = b->cap ? b->cap : 4096;
		unsigned char *nd;

		while (ncap < b->len + n)
			ncap *= 2;
		nd = realloc(b->data, ncap);
		if (nd == NULL) {
			b->failed = 1;
			return;
		}
		b->data = nd;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

static void putBE32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void writeChunk(Buffer *out, const char *type, const unsigned char *data, size_t len)
{
	unsigned char hdr[8], crcb[4];
	uint32_t crc;

	putBE32(hdr, (unsigned long)len);
	memcpy(hdr + 4, type, 4);
	bufPut(out, hdr, 8);
	if (len)
		bufPut(out, data, len);
	crc = WMCrc32(WMCrc32Initial, type, 4);
	crc = WMCrc32(crc, data, len);
	putBE32(crcb, crc);
	bufPut(out, crcb, 4);
}

/* the filter types of PNG (specification 9.2) */
enum { FilterNone, FilterSub, FilterUp, FilterAverage, FilterPaeth, FilterTypes };

/* row filtered with type into out (rowBytes bytes); prior is the row above (zeros for the first) */
static void filterRow(int type, const unsigned char *row, const unsigned char *prior, size_t rowBytes, int bpp,
		      unsigned char *out)
{
	size_t i;

	for (i = 0; i < rowBytes; i++) {
		int left = i >= (size_t)bpp ? row[i - (size_t)bpp] : 0;
		int upLeft = i >= (size_t)bpp ? prior[i - (size_t)bpp] : 0;
		int predicted;

		switch (type) {
		case FilterSub:
			predicted = left;
			break;
		case FilterUp:
			predicted = prior[i];
			break;
		case FilterAverage:
			predicted = (left + prior[i]) / 2;
			break;
		case FilterPaeth:
			predicted = paeth(left, prior[i], upLeft);
			break;
		default:
			predicted = 0;
		}
		out[i] = (unsigned char)(row[i] - predicted);
	}
}

/* the sum of the filtered bytes as signed values: the smaller, the better it compresses (12.8) */
static unsigned long filteredCost(const unsigned char *bytes, size_t n)
{
	unsigned long sum = 0;
	size_t i;

	for (i = 0; i < n; i++)
		sum += bytes[i] < 128 ? bytes[i] : 256u - bytes[i];
	return sum;
}

/* the rows of image, each led by the filter type that suits it best; NULL without memory */
static unsigned char *filteredRows(RImage *image, size_t *size)
{
	int bpp = R_BPP(image), y, type;
	size_t rowBytes = (size_t)image->width * (size_t)bpp;
	unsigned char *raw = malloc((rowBytes + 1) * (size_t)image->height), *zero = calloc(rowBytes ? rowBytes : 1, 1);
	unsigned char *trial = malloc(rowBytes ? rowBytes : 1);

	if (raw == NULL || zero == NULL || trial == NULL) {
		free(raw);
		free(zero);
		free(trial);
		return NULL;
	}
	for (y = 0; y < image->height; y++) {
		const unsigned char *row = image->data + (size_t)y * rowBytes;
		const unsigned char *prior = y ? row - rowBytes : zero;
		unsigned char *out = raw + (size_t)y * (rowBytes + 1);
		unsigned long best = 0;

		for (type = FilterNone; type < FilterTypes; type++) {
			unsigned long cost;

			filterRow(type, row, prior, rowBytes, bpp, trial);
			cost = filteredCost(trial, rowBytes);
			if (type == FilterNone || cost < best) {
				best = cost;
				out[0] = (unsigned char)type;
				memcpy(out + 1, trial, rowBytes);
			}
		}
	}
	free(zero);
	free(trial);
	*size = (rowBytes + 1) * (size_t)image->height;
	return raw;
}

/* the text chunks the next PNG written gets (RSavePNGWithText) */
static const char *const *pngTextKeys, *const *pngTextValues;

unsigned char *RSavePNGToMemory(RImage *image, size_t *size)
{
	static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	int bpp = R_BPP(image);
	size_t rawLen;
	unsigned char *raw, ihdr[13];
	Buffer z = { NULL, 0, 0, 0 }, out = { NULL, 0, 0, 0 };

	raw = filteredRows(image, &rawLen);
	z.data = raw ? WMZlibCompress(raw, rawLen, WMCompressDefault, &z.len) : NULL;
	free(raw);
	if (z.data == NULL) {
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	bufPut(&out, sig, 8);
	putBE32(ihdr, (unsigned long)image->width);
	putBE32(ihdr + 4, (unsigned long)image->height);
	ihdr[8] = 8;
	ihdr[9] = bpp == 4 ? 6 : 2;
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	writeChunk(&out, "IHDR", ihdr, 13);
	{
		/* key, a zero, text: tEXt chunks (the thumbnails' Thumb::URI, Thumb::MTime) */
		int i;

		for (i = 0; pngTextKeys && pngTextKeys[i]; i++) {
			size_t kn = strlen(pngTextKeys[i]), vn = strlen(pngTextValues[i]);
			unsigned char *t = malloc(kn + 1 + vn);

			if (t == NULL)
				continue;
			memcpy(t, pngTextKeys[i], kn);
			t[kn] = 0;
			memcpy(t + kn + 1, pngTextValues[i], vn);
			writeChunk(&out, "tEXt", t, kn + 1 + vn);
			free(t);
		}
	}
	writeChunk(&out, "IDAT", z.data, z.len);
	writeChunk(&out, "IEND", NULL, 0);
	free(z.data);

	if (z.failed || out.failed) {
		free(out.data);
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	*size = out.len;
	return out.data;
}

int R_SavePNG(RImage *image, const char *file)
{
	size_t len;
	unsigned char *data = RSavePNGToMemory(image, &len);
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
	ok = fwrite(data, 1, len, f) == len;
	if (fclose(f) != 0)
		ok = 0;
	free(data);
	if (!ok)
		RErrorCode = RERR_WRITE;
	return ok;
}

/* a PNG with text chunks too (keys and values NULL ended) */
int RSavePNGWithText(RImage *image, const char *file, const char *const *keys, const char *const *values)
{
	int ok;

	pngTextKeys = keys;
	pngTextValues = values;
	ok = R_SavePNG(image, file);
	pngTextKeys = pngTextValues = NULL;
	return ok;
}

/* the text of a tEXt chunk of a PNG file (key), new; NULL when it has none */
char *RPNGText(const char *file, const char *key)
{
	FILE *f = fopen(file, "rb");
	unsigned char head[8];
	size_t kn = strlen(key);
	char *found = NULL;

	if (f == NULL)
		return NULL;
	if (fread(head, 1, 8, f) != 8 || memcmp(head, "\211PNG\r\n\032\n", 8) != 0) {
		fclose(f);
		return NULL;
	}
	while (found == NULL && fread(head, 1, 8, f) == 8) {
		unsigned long len = (unsigned long)head[0] << 24 | (unsigned long)head[1] << 16 | (unsigned long)head[2] << 8 | head[3];

		if (memcmp(head + 4, "IDAT", 4) == 0 || memcmp(head + 4, "IEND", 4) == 0 || len > 1 << 20)
			break;	/* the text chunks come before the picture */
		if (memcmp(head + 4, "tEXt", 4) == 0) {
			char *data = malloc(len + 1);

			if (data == NULL || fread(data, 1, len, f) != len) {
				free(data);
				break;
			}
			data[len] = 0;
			if (len > kn && memcmp(data, key, kn) == 0 && data[kn] == 0) {
				size_t vn = len - kn - 1;

				found = malloc(vn + 1);
				if (found) {
					memcpy(found, data + kn + 1, vn);
					found[vn] = 0;
				}
			}
			free(data);
			if (fseek(f, 4, SEEK_CUR) != 0)
				break;
		} else if (fseek(f, (long)len + 4, SEEK_CUR) != 0) {
			break;
		}
	}
	fclose(f);
	return found;
}
