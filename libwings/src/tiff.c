/*
 * tiff.c -- TIFF pictures decoded natively (rasterP.h)
 *
 * TIFF 6.0 (Adobe, 1992): a header (II little-endian or MM big-endian,
 * 42, the offset of the first image file directory), directories of
 * tagged fields, the pixels in strips or tiles (Section 15), each
 * compressed alone. The first image is read: bilevel, gray, palette, RGB
 * and CMYK (Sections 3 to 6, 16), 1, 2, 4, 8 or 16 bits a sample, chunky
 * or planar (PlanarConfiguration 1 or 2), an extra sample as alpha
 * (associated: premultiplied, or unassociated; Section 18); no
 * compression, PackBits (Section 9), LZW (Section 13, with the
 * horizontal differencing predictor of Section 14; the old LZW of before
 * 6.0, lowest bit first, too) and Deflate (Adobe's, and the earlier
 * code 32946), the last by libwings' inflate (WCompress.h).
 *
 * What it does not read (JPEG, CCITT fax, YCbCr, CIE L*a*b*, floating
 * point samples) is RERR_BADFORMAT: a file of it goes to convert.c, as
 * before. Orientation is not applied, as viewers of the web do not.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <WINGs/WCompress.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 8
#define MAGIC 42
#define ENTRY 12
#define MAX_PIXELS ((size_t)1 << 28)
#define MAX_SAMPLES 16		/* samples a pixel read; more is no picture */

/* the tags read (Section 8 and the extensions) */
enum {
	TAG_IMAGE_WIDTH = 256,
	TAG_IMAGE_LENGTH = 257,
	TAG_BITS_PER_SAMPLE = 258,
	TAG_COMPRESSION = 259,
	TAG_PHOTOMETRIC = 262,
	TAG_FILL_ORDER = 266,
	TAG_STRIP_OFFSETS = 273,
	TAG_SAMPLES_PER_PIXEL = 277,
	TAG_ROWS_PER_STRIP = 278,
	TAG_STRIP_BYTE_COUNTS = 279,
	TAG_PLANAR_CONFIGURATION = 284,
	TAG_PREDICTOR = 317,
	TAG_COLOR_MAP = 320,
	TAG_TILE_WIDTH = 322,
	TAG_TILE_LENGTH = 323,
	TAG_TILE_OFFSETS = 324,
	TAG_TILE_BYTE_COUNTS = 325,
	TAG_EXTRA_SAMPLES = 338,
	TAG_SAMPLE_FORMAT = 339
};

/* the field types (Section 2) and their sizes */
enum { TYPE_BYTE = 1, TYPE_SHORT = 3, TYPE_LONG = 4 };
static const unsigned char typeSize[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };

enum { COMPRESSION_NONE = 1, COMPRESSION_LZW = 5, COMPRESSION_DEFLATE = 8, COMPRESSION_DEFLATE_OLD = 32946,
       COMPRESSION_PACKBITS = 32773 };
enum { WHITE_IS_ZERO = 0, BLACK_IS_ZERO = 1, RGB = 2, PALETTE = 3, SEPARATED = 5 };
enum { PREDICTOR_NONE = 1, PREDICTOR_HORIZONTAL = 2 };
enum { EXTRA_UNSPECIFIED = 0, EXTRA_ASSOCIATED_ALPHA = 1, EXTRA_UNASSOCIATED_ALPHA = 2 };
enum { SAMPLE_UNSIGNED = 1 };
enum { FILL_LOWEST_FIRST = 2 };
enum { CHUNKY = 1, PLANAR = 2 };

/* LZW (Section 13) */
#define LZW_CLEAR 256
#define LZW_END 257
#define LZW_FIRST 258
#define LZW_FIRST_BITS 9
#define LZW_MAX_BITS 12
#define LZW_CODES (1 << LZW_MAX_BITS)
#define PACKBITS_NOP (-128)

typedef struct {
	const unsigned char *data;
	size_t size;
	int big;	/* MM */
} File;

static uint32_t get16(const File *f, size_t at)
{
	const unsigned char *p = f->data + at;

	return f->big ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0];
}

static uint32_t get32(const File *f, size_t at)
{
	const unsigned char *p = f->data + at;

	return f->big ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
		      : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

/* a field: its values (BYTE, SHORT or LONG) */
typedef struct {
	int present;
	uint32_t count;
	size_t at;	/* where its values are */
	int type;
} Field;

static uint32_t value(const File *f, const Field *field, uint32_t i)
{
	if (!field->present || i >= field->count)
		return 0;
	switch (field->type) {
	case TYPE_BYTE:
		return f->data[field->at + i];
	case TYPE_SHORT:
		return get16(f, field->at + (size_t)i * 2);
	default:
		return get32(f, field->at + (size_t)i * 4);
	}
}

typedef struct {
	File f;
	Field width, length, bits, compression, photometric, fillOrder, stripOffsets, samples, rowsPerStrip,
		stripCounts, planar, predictor, colorMap, tileWidth, tileLength, tileOffsets, tileCounts, extra,
		sampleFormat;
} Directory;

static Field *fieldOf(Directory *d, unsigned tag)
{
	switch (tag) {
	case TAG_IMAGE_WIDTH: return &d->width;
	case TAG_IMAGE_LENGTH: return &d->length;
	case TAG_BITS_PER_SAMPLE: return &d->bits;
	case TAG_COMPRESSION: return &d->compression;
	case TAG_PHOTOMETRIC: return &d->photometric;
	case TAG_FILL_ORDER: return &d->fillOrder;
	case TAG_STRIP_OFFSETS: return &d->stripOffsets;
	case TAG_SAMPLES_PER_PIXEL: return &d->samples;
	case TAG_ROWS_PER_STRIP: return &d->rowsPerStrip;
	case TAG_STRIP_BYTE_COUNTS: return &d->stripCounts;
	case TAG_PLANAR_CONFIGURATION: return &d->planar;
	case TAG_PREDICTOR: return &d->predictor;
	case TAG_COLOR_MAP: return &d->colorMap;
	case TAG_TILE_WIDTH: return &d->tileWidth;
	case TAG_TILE_LENGTH: return &d->tileLength;
	case TAG_TILE_OFFSETS: return &d->tileOffsets;
	case TAG_TILE_BYTE_COUNTS: return &d->tileCounts;
	case TAG_EXTRA_SAMPLES: return &d->extra;
	case TAG_SAMPLE_FORMAT: return &d->sampleFormat;
	default: return NULL;
	}
}

/* the first directory's fields; 0 when it is no TIFF file */
static int readDirectory(const unsigned char *data, size_t size, Directory *d)
{
	size_t at;
	unsigned entries;

	memset(d, 0, sizeof(*d));
	if (size < HEADER || !((data[0] == 'I' && data[1] == 'I') || (data[0] == 'M' && data[1] == 'M')))
		return 0;
	d->f = (File){ data, size, data[0] == 'M' };
	if (get16(&d->f, 2) != MAGIC)
		return 0;
	at = get32(&d->f, 4);
	if (at > size - 2 || size < 2)
		return 0;
	entries = get16(&d->f, at);
	at += 2;
	if ((size_t)entries * ENTRY > size - at)
		return 0;
	for (unsigned i = 0; i < entries; i++, at += ENTRY) {
		unsigned tag = get16(&d->f, at), type = get16(&d->f, at + 2);
		uint32_t count = get32(&d->f, at + 4);
		Field *field = fieldOf(d, tag);
		size_t bytes;

		if (field == NULL || !(type == TYPE_BYTE || type == TYPE_SHORT || type == TYPE_LONG) || count == 0)
			continue;
		bytes = (size_t)count * typeSize[type];
		if (bytes / typeSize[type] != count)
			return 0;
		field->present = 1;
		field->count = count;
		field->type = (int)type;
		/* four bytes or fewer are in the entry itself */
		field->at = bytes <= 4 ? at + 8 : get32(&d->f, at + 8);
		if (field->at > size || bytes > size - field->at)
			return 0;
	}
	return value(&d->f, &d->width, 0) > 0 && value(&d->f, &d->length, 0) > 0;
}

int R_TIFFSize(const unsigned char *data, size_t size, int *width, int *height)
{
	Directory d;

	if (!readDirectory(data, size, &d) || value(&d.f, &d.width, 0) > INT32_MAX
	    || value(&d.f, &d.length, 0) > INT32_MAX)
		return 0;
	*width = (int)value(&d.f, &d.width, 0);
	*height = (int)value(&d.f, &d.length, 0);
	return 1;
}

/* LZW codes read highest bit first, the width growing one code early; or, in the old LZW, lowest bit first and on
 * time. The bytes decoded (at most max) */
static size_t lzw(const unsigned char *in, size_t n, unsigned char *out, size_t max)
{
	/* each code's string is already in out, where it was last written: its start and length there (the
	 * string a code adds is the previous one's and the byte after it) */
	uint32_t start[LZW_CODES];
	uint16_t length[LZW_CODES];
	int old = n >= 2 && in[0] == 0 && (in[1] & 1), early = !old;
	int width = LZW_FIRST_BITS, next = LZW_FIRST, previous = -1, count = 0;
	uint32_t bits = 0;
	size_t at = 0, o = 0, previousLength = 0;

	while (o < max) {
		int code;
		size_t from, len;

		while (count < width && at < n) {
			if (old)
				bits |= (uint32_t)in[at++] << count;
			else
				bits = bits << 8 | in[at++];
			count += 8;
		}
		if (count < width)
			break;
		if (old) {
			code = (int)(bits & ((1u << width) - 1));
			bits >>= width;
		} else {
			code = (int)(bits >> (count - width)) & ((1 << width) - 1);
		}
		count -= width;
		if (code == LZW_END)
			break;
		if (code == LZW_CLEAR) {
			width = LZW_FIRST_BITS;
			next = LZW_FIRST;
			previous = -1;
			continue;
		}
		if (previous < 0 && code >= LZW_CLEAR)
			break;
		if (code > next || code >= LZW_CODES)
			break;
		if (code < LZW_CLEAR) {
			out[o] = (unsigned char)code;
			len = 1;
		} else if (code < next) {
			from = start[code];
			len = length[code] < max - o ? length[code] : max - o;
			memcpy(out + o, out + from, len);
		} else {
			/* the code being made: the previous string and its own first byte */
			from = o - previousLength;
			len = previousLength + 1 < max - o ? previousLength + 1 : max - o;
			for (size_t i = 0; i < len; i++)
				out[o + i] = out[from + i];
		}
		if (previous >= 0 && next < LZW_CODES) {
			start[next] = (uint32_t)(o - previousLength);
			length[next] = (uint16_t)(previousLength + 1);
			next++;
		}
		if (next + early >= 1 << width && width < LZW_MAX_BITS)
			width++;
		o += len;
		previousLength = len;
		previous = code;
	}
	return o;
}

/* PackBits (Section 9); the bytes decoded (a chunk cut short keeps its zeros) */
static size_t packBits(const unsigned char *in, size_t n, unsigned char *out, size_t max)
{
	size_t at = 0, o = 0;

	while (at < n && o < max) {
		int c = (signed char)in[at++];

		if (c >= 0) {
			for (int i = 0; i <= c && at < n && o < max; i++)
				out[o++] = in[at++];
		} else if (c != PACKBITS_NOP) {
			if (at >= n)
				break;
			for (int i = 0; i <= -c && o < max; i++)
				out[o++] = in[at];
			at++;
		}
	}
	return o;
}

static unsigned char reversed(unsigned char b)
{
	b = (unsigned char)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
	b = (unsigned char)((b & 0xCC) >> 2 | (b & 0x33) << 2);
	return (unsigned char)((b & 0xAA) >> 1 | (b & 0x55) << 1);
}

/* a sample of a row: bits wide, the i-th of the row, scaled to sixteen bits when scale */
static uint32_t sampleOf(const File *f, const unsigned char *row, size_t i, int bits)
{
	if (bits == 8)
		return row[i];
	if (bits == 16)
		return f->big ? (uint32_t)row[i * 2] << 8 | row[i * 2 + 1] : (uint32_t)row[i * 2 + 1] << 8 | row[i * 2];
	{
		size_t bit = i * (size_t)bits;

		return (uint32_t)(row[bit / 8] >> (8 - bits - (int)(bit % 8))) & ((1u << bits) - 1);
	}
}

static unsigned char to8(uint32_t v, int bits)
{
	uint32_t top = (1u << bits) - 1;

	return (unsigned char)((v * 255 + top / 2) / top);
}

RImage *R_DecodeTIFF(const unsigned char *data, size_t size)
{
	Directory d;
	const File *f = &d.f;
	uint32_t width, height, spp, bits, compression, photometric, planar, predictor, rowsPerStrip;
	uint32_t chunkWidth, chunkHeight, across, down, chunks, colorSamples, alphaKind = EXTRA_UNSPECIFIED;
	size_t planeRowBytes, chunkRowBytes, chunkBytes, planes, chunkSamples;
	const Field *offsets, *counts;
	unsigned char *raw = NULL, *chunk = NULL, *input = NULL;
	RImage *image = NULL;
	int alpha;

	if (!readDirectory(data, size, &d)) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	width = value(f, &d.width, 0);
	height = value(f, &d.length, 0);
	spp = d.samples.present ? value(f, &d.samples, 0) : 1;
	bits = d.bits.present ? value(f, &d.bits, 0) : 1;
	compression = d.compression.present ? value(f, &d.compression, 0) : COMPRESSION_NONE;
	photometric = value(f, &d.photometric, 0);
	planar = d.planar.present ? value(f, &d.planar, 0) : CHUNKY;
	predictor = d.predictor.present ? value(f, &d.predictor, 0) : PREDICTOR_NONE;
	colorSamples = photometric == RGB ? 3 : photometric == SEPARATED ? 4 : 1;
	if (width > INT32_MAX || height > INT32_MAX || (size_t)width * height > MAX_PIXELS) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	/* what is read: every sample of the same unsigned size, the photometric ones known, the compressions */
	for (uint32_t s = 1; s < spp && d.bits.present; s++)
		if (value(f, &d.bits, s < d.bits.count ? s : 0) != bits)
			goto unsupported;
	if (spp < colorSamples || spp > MAX_SAMPLES || !(bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16)
	    || !(photometric <= RGB || photometric == PALETTE || photometric == SEPARATED)
	    || ((photometric == RGB || photometric == SEPARATED) && bits < 8) || (photometric == PALETTE && bits > 8)
	    || (d.sampleFormat.present && value(f, &d.sampleFormat, 0) != SAMPLE_UNSIGNED)
	    || !(compression == COMPRESSION_NONE || compression == COMPRESSION_LZW || compression == COMPRESSION_PACKBITS
		 || compression == COMPRESSION_DEFLATE || compression == COMPRESSION_DEFLATE_OLD)
	    || !(planar == CHUNKY || planar == PLANAR) || !(predictor == PREDICTOR_NONE || (predictor == PREDICTOR_HORIZONTAL && bits >= 8)))
		goto unsupported;
	if (photometric == PALETTE && d.colorMap.count < 3u << bits)
		goto broken;
	if (spp > colorSamples && d.extra.present)
		alphaKind = value(f, &d.extra, 0);
	alpha = alphaKind == EXTRA_ASSOCIATED_ALPHA || alphaKind == EXTRA_UNASSOCIATED_ALPHA;

	/* the chunks: tiles, or strips as wide as the picture */
	if (d.tileWidth.present && d.tileLength.present) {
		chunkWidth = value(f, &d.tileWidth, 0);
		chunkHeight = value(f, &d.tileLength, 0);
		offsets = &d.tileOffsets;
		counts = &d.tileCounts;
	} else {
		rowsPerStrip = d.rowsPerStrip.present ? value(f, &d.rowsPerStrip, 0) : height;
		chunkWidth = width;
		chunkHeight = rowsPerStrip == 0 || rowsPerStrip > height ? height : rowsPerStrip;
		offsets = &d.stripOffsets;
		counts = &d.stripCounts;
	}
	if (chunkWidth == 0 || chunkHeight == 0 || !offsets->present)
		goto broken;
	across = (width + chunkWidth - 1) / chunkWidth;
	down = (height + chunkHeight - 1) / chunkHeight;
	planes = planar == PLANAR ? spp : 1;
	chunkSamples = planar == PLANAR ? 1 : spp;
	chunks = (uint32_t)((size_t)across * down * planes);
	if ((size_t)chunkWidth * chunkHeight > MAX_PIXELS || offsets->count < chunks)
		goto broken;
	planeRowBytes = ((size_t)width * chunkSamples * bits + 7) / 8;
	chunkRowBytes = ((size_t)chunkWidth * chunkSamples * bits + 7) / 8;
	chunkBytes = chunkRowBytes * chunkHeight;
	raw = calloc(planes * height, planeRowBytes);
	chunk = malloc(chunkBytes);
	if (raw == NULL || chunk == NULL) {
		RErrorCode = RERR_NOMEMORY;
		goto done;
	}
	for (uint32_t k = 0; k < chunks; k++) {
		uint32_t plane = k / (across * down), at = k % (across * down), cx = at % across, cy = at / across;
		size_t offset = value(f, offsets, k), length = counts->present ? value(f, counts, k) : size - offset;
		const unsigned char *in;

		if (offset >= size)
			continue;	/* a chunk not in the file: left blank */
		if (length > size - offset)
			length = size - offset;
		in = data + offset;
		if (d.fillOrder.present && value(f, &d.fillOrder, 0) == FILL_LOWEST_FIRST) {
			free(input);
			input = malloc(length ? length : 1);
			if (input == NULL) {
				RErrorCode = RERR_NOMEMORY;
				goto done;
			}
			for (size_t i = 0; i < length; i++)
				input[i] = reversed(in[i]);
			in = input;
		}
		memset(chunk, 0, chunkBytes);
		switch (compression) {
		case COMPRESSION_NONE:
			memcpy(chunk, in, length < chunkBytes ? length : chunkBytes);
			break;
		case COMPRESSION_PACKBITS:
			packBits(in, length, chunk, chunkBytes);
			break;
		case COMPRESSION_LZW:
			lzw(in, length, chunk, chunkBytes);
			break;
		default: {
			size_t n = 0;
			unsigned char *z = WMZlibDecompress(in, length, chunkBytes, &n);

			if (z) {
				memcpy(chunk, z, n);
				free(z);
			}
			break;
		}
		}
		if (predictor == PREDICTOR_HORIZONTAL) {
			size_t step = chunkSamples, perRow = (size_t)chunkWidth * chunkSamples;

			for (uint32_t r = 0; r < chunkHeight; r++) {
				unsigned char *row = chunk + r * chunkRowBytes;

				if (bits == 8) {
					for (size_t i = step; i < perRow; i++)
						row[i] = (unsigned char)(row[i] + row[i - step]);
				} else {
					for (size_t i = step; i < perRow; i++) {
						uint32_t v = (sampleOf(f, row, i, 16) + sampleOf(f, row, i - step, 16)) & 0xFFFF;
						unsigned char *p = row + i * 2;

						p[f->big ? 0 : 1] = (unsigned char)(v >> 8);
						p[f->big ? 1 : 0] = (unsigned char)v;
					}
				}
			}
		}
		/* the chunk's rows into the plane: tiles start on a byte (their widths are multiples of 16) */
		for (uint32_t r = 0; r < chunkHeight && cy * chunkHeight + r < height; r++) {
			size_t from = (size_t)cx * chunkWidth * chunkSamples * bits / 8, n = chunkRowBytes;
			unsigned char *row = raw + ((size_t)plane * height + cy * chunkHeight + r) * planeRowBytes;

			if (from >= planeRowBytes)
				break;
			if (n > planeRowBytes - from)
				n = planeRowBytes - from;
			memcpy(row + from, chunk + r * chunkRowBytes, n);
		}
	}

	image = RCreateImage(width, height, alpha);
	if (image == NULL) {
		RErrorCode = RERR_NOMEMORY;
		goto done;
	}
	if (bits == 8 && planar == CHUNKY && (photometric == RGB || photometric == BLACK_IS_ZERO)
	    && alphaKind != EXTRA_ASSOCIATED_ALPHA) {
		/* the usual picture: its bytes are the colors */
		unsigned char *out = image->data;

		for (uint32_t y = 0; y < height; y++) {
			const unsigned char *p = raw + (size_t)y * planeRowBytes;

			for (uint32_t x = 0; x < width; x++, p += spp) {
				if (photometric == RGB) {
					out[0] = p[0];
					out[1] = p[1];
					out[2] = p[2];
				} else {
					out[0] = out[1] = out[2] = p[0];
				}
				if (alpha)
					out[3] = p[colorSamples];
				out += alpha ? 4 : 3;
			}
		}
		image = R_OpaqueToRGB(image);
		goto done;
	}
	for (uint32_t y = 0; y < height; y++) {
		unsigned char *out = image->data + (size_t)y * width * (alpha ? 4 : 3);

		for (uint32_t x = 0; x < width; x++) {
			uint32_t s[MAX_SAMPLES];
			uint32_t used = colorSamples + (alpha ? 1 : 0);

			for (uint32_t k = 0; k < used; k++) {
				const unsigned char *row = raw + ((size_t)(planar == PLANAR ? k : 0) * height + y) * planeRowBytes;

				s[k] = sampleOf(f, row, planar == PLANAR ? x : (size_t)x * spp + k, (int)bits);
			}
			/* the color at the samples' own precision (the color map's sixteen bits for a palette), alpha undone
			 * there too, then eight bits */
			uint32_t top = (1u << bits) - 1, ctop = photometric == PALETTE ? 0xFFFF : top, v[3];

			switch (photometric) {
			case WHITE_IS_ZERO:
			case BLACK_IS_ZERO:
				v[0] = v[1] = v[2] = photometric == WHITE_IS_ZERO ? top - s[0] : s[0];
				break;
			case PALETTE: {
				size_t n = (size_t)1 << bits;

				/* the color map: all reds, all greens, all blues, sixteen bits each */
				for (int k = 0; k < 3; k++)
					v[k] = value(f, &d.colorMap, (uint32_t)(k * n + s[0]));
				break;
			}
			case SEPARATED:
				for (int i = 0; i < 3; i++)
					v[i] = (uint32_t)((uint64_t)(top - s[i]) * (top - s[3]) / top);
				break;
			default:
				for (int i = 0; i < 3; i++)
					v[i] = s[i];
				break;
			}
			if (alpha && alphaKind == EXTRA_ASSOCIATED_ALPHA && s[colorSamples] > 0) {
				uint64_t a = (uint64_t)s[colorSamples] * ctop / top;

				for (int i = 0; i < 3; i++) {
					uint64_t u = ((uint64_t)v[i] * ctop + a / 2) / a;

					v[i] = (uint32_t)(u > ctop ? ctop : u);
				}
			}
			for (int i = 0; i < 3; i++)
				out[i] = photometric == PALETTE ? to8(v[i], 16) : to8(v[i], (int)bits);
			if (alpha) {
				out[3] = to8(s[colorSamples], (int)bits);
				out += 4;
			} else {
				out += 3;
			}
		}
	}
	image = R_OpaqueToRGB(image);
	goto done;
unsupported:
	RErrorCode = RERR_BADFORMAT;
	goto done;
broken:
	RErrorCode = RERR_BADIMAGEFILE;
done:
	free(raw);
	free(chunk);
	free(input);
	return image;
}
