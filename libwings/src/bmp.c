/*
 * bmp.c -- BMP pictures decoded natively (rasterP.h)
 *
 * The device-independent bitmap of Windows and OS/2: a 14 byte file
 * header ("BM", where the pixels start), then an information header told
 * by its size (12: OS/2's BITMAPCOREHEADER; 16 and 64: OS/2 2.x; 40:
 * BITMAPINFOHEADER; 52, 56: with the color masks; 108: V4; 124: V5),
 * masks, a color table, the pixels: rows from the bottom up (a negative
 * height: from the top down), each padded to four bytes.
 *
 * 1, 2, 4 and 8 bits a pixel through the color table; 16 and 32 by their
 * masks (5-5-5 and 8-8-8 when none are given); 24 as blue, green, red;
 * RLE8 and RLE4 (runs, absolute runs, end of line, deltas: what they
 * skip is transparent, as browsers show it); a PNG or JPEG inside one,
 * by their own decoders. A 32 bit picture with no alpha mask has its
 * fourth byte taken as alpha only when some pixel is not 0 there: old
 * writers leave it zero.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FILE_HEADER 14
#define CORE_HEADER 12		/* OS/2 1.x: 16 bit width and height, no compression */
#define OS2_SHORT_HEADER 16	/* OS/2 2.x with only the first fields */
#define OS2_HEADER 64		/* OS/2 2.x: its compressions 3 and 4 are Huffman 1D and RLE24, not read */
#define INFO_HEADER 40
#define MASKS_SIZE 12		/* red, green, blue masks after a 40 byte header with BI_BITFIELDS */
#define ALPHA_MASKS_SIZE 16	/* and alpha with BI_ALPHABITFIELDS */
#define V3_HEADER 56		/* the masks inside the header, alpha included */
#define MASKS_AT 40		/* where they are in it */
#define CORE_ENTRY 3		/* a color table entry: blue, green, red (and a reserved byte past the core header) */
#define INFO_ENTRY 4
#define ROW_ALIGNMENT 4
#define MAX_PIXELS ((size_t)1 << 28)

/* biCompression */
enum { BI_RGB, BI_RLE8, BI_RLE4, BI_BITFIELDS, BI_JPEG, BI_PNG, BI_ALPHABITFIELDS };

/* the escapes of RLE8 and RLE4 (a run of 0 pixels then this) */
enum { RLE_END_OF_LINE, RLE_END_OF_BITMAP, RLE_DELTA };

static unsigned le16(const unsigned char *p)
{
	return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static uint32_t le32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

typedef struct {
	uint32_t headerSize, compression, colorsUsed, offset;
	int width, height, topDown, bits;
	uint32_t mask[4];	/* red, green, blue, alpha */
	int hasMasks;
} Header;

static int readHeader(const unsigned char *data, size_t size, Header *h)
{
	const unsigned char *d = data + FILE_HEADER;

	memset(h, 0, sizeof(*h));
	if (size < FILE_HEADER + 4 || data[0] != 'B' || data[1] != 'M')
		return 0;
	h->offset = le32(data + 10);
	h->headerSize = le32(d);
	if (h->headerSize < CORE_HEADER || FILE_HEADER + (size_t)h->headerSize > size)
		return 0;
	if (h->headerSize == CORE_HEADER) {
		h->width = (int)le16(d + 4);
		h->height = (int)le16(d + 6);
		h->bits = (int)le16(d + 10);
	} else {
		int32_t height;

		if (h->headerSize < OS2_SHORT_HEADER)
			return 0;
		h->width = (int32_t)le32(d + 4);
		height = (int32_t)le32(d + 8);
		h->topDown = height < 0;
		if (height == INT32_MIN)
			return 0;
		h->height = height < 0 ? -height : height;
		h->bits = (int)le16(d + 14);
		if (h->headerSize >= INFO_HEADER) {
			h->compression = le32(d + 16);
			h->colorsUsed = le32(d + 32);
		}
		if (h->headerSize == OS2_HEADER && h->compression >= BI_BITFIELDS)
			return 0;
		if (h->headerSize >= MASKS_AT + 12 && (h->compression == BI_BITFIELDS || h->compression == BI_ALPHABITFIELDS)) {
			for (int k = 0; k < 3; k++)
				h->mask[k] = le32(d + MASKS_AT + 4 * k);
			h->hasMasks = 1;
		}
		if (h->headerSize >= V3_HEADER && h->hasMasks)
			h->mask[3] = le32(d + MASKS_AT + 12);
	}
	return h->width > 0 && h->height > 0;
}

int R_BMPSize(const unsigned char *data, size_t size, int *width, int *height)
{
	Header h;

	if (!readHeader(data, size, &h))
		return 0;
	*width = h.width;
	*height = h.height;
	return 1;
}

/* a component by its mask, scaled to eight bits */
static unsigned char component(uint32_t value, uint32_t mask)
{
	int shift = 0;
	uint32_t top;

	if (mask == 0)
		return 0;
	while (!(mask & 1)) {
		mask >>= 1;
		shift++;
	}
	top = mask;
	value = (value >> shift) & mask;
	return (unsigned char)(((uint64_t)value * 255 + top / 2) / top);
}

/* the pixels run-length coded (RLE8, RLE4) into indexes, 0 marking a pixel none of them set */
static void decodeRLE(const unsigned char *p, size_t size, int four, int width, int height, uint16_t *indexes)
{
	size_t at = 0;
	int x = 0, y = 0;

	while (at + 1 < size && y < height) {
		int count = p[at], value = p[at + 1];

		at += 2;
		if (count > 0) {
			for (int i = 0; i < count && x < width; i++, x++)
				indexes[(size_t)y * (size_t)width + (size_t)x] =
					(uint16_t)(1 + (four ? ((i & 1) ? value & 0x0F : value >> 4) : value));
			continue;
		}
		if (value == RLE_END_OF_LINE) {
			x = 0;
			y++;
		} else if (value == RLE_END_OF_BITMAP) {
			break;
		} else if (value == RLE_DELTA) {
			if (at + 1 >= size)
				break;
			x += p[at];
			y += p[at + 1];
			at += 2;
		} else {
			/* an absolute run of value pixels, padded to 16 bits */
			size_t bytes = four ? ((size_t)value + 1) / 2 : (size_t)value;

			if (at + bytes > size)
				break;
			for (int i = 0; i < value && x < width; i++, x++) {
				int v = four ? ((i & 1) ? p[at + (size_t)i / 2] & 0x0F : p[at + (size_t)i / 2] >> 4) : p[at + (size_t)i];

				indexes[(size_t)y * (size_t)width + (size_t)x] = (uint16_t)(1 + v);
			}
			at += (bytes + 1) & ~(size_t)1;
		}
	}
}

RImage *R_DecodeBMP(const unsigned char *data, size_t size)
{
	Header h;
	const unsigned char *table, *pixels;
	size_t entry, colors, tableAt, rowBytes;
	int alphaFromFourth = 0;
	RImage *image;

	if (!readHeader(data, size, &h) || h.offset >= size) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	pixels = data + h.offset;
	if (h.compression == BI_PNG)
		return RCreateImageFromPNGData(pixels, size - h.offset);
	if (h.compression == BI_JPEG)
		return R_DecodeJPEG(pixels, size - h.offset, 0, 0);
	if ((size_t)h.width * (size_t)h.height > MAX_PIXELS
	    || !(h.bits == 1 || h.bits == 2 || h.bits == 4 || h.bits == 8 || h.bits == 16 || h.bits == 24 || h.bits == 32)
	    || (h.compression == BI_RLE8 && h.bits != 8) || (h.compression == BI_RLE4 && h.bits != 4)
	    || h.compression > BI_ALPHABITFIELDS) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	/* the masks after a 40 byte header; the defaults: 5-5-5 and 8-8-8 */
	tableAt = FILE_HEADER + h.headerSize;
	if (h.headerSize == INFO_HEADER && (h.compression == BI_BITFIELDS || h.compression == BI_ALPHABITFIELDS)) {
		size_t n = h.compression == BI_ALPHABITFIELDS ? ALPHA_MASKS_SIZE : MASKS_SIZE;

		if (tableAt + n > size) {
			RErrorCode = RERR_BADIMAGEFILE;
			return NULL;
		}
		for (size_t k = 0; k < n / 4; k++)
			h.mask[k] = le32(data + tableAt + 4 * k);
		h.hasMasks = 1;
		tableAt += n;
	}
	if (!h.hasMasks) {
		if (h.bits == 16) {
			h.mask[0] = 0x7C00;
			h.mask[1] = 0x03E0;
			h.mask[2] = 0x001F;
		} else {
			h.mask[0] = 0x00FF0000;
			h.mask[1] = 0x0000FF00;
			h.mask[2] = 0x000000FF;
		}
	}
	entry = h.headerSize == CORE_HEADER ? CORE_ENTRY : INFO_ENTRY;
	colors = h.bits <= 8 ? (h.colorsUsed && h.colorsUsed < (1u << h.bits) ? h.colorsUsed : (size_t)1 << h.bits) : 0;
	/* a table cut short by where the pixels start keeps what it has */
	if (colors && tableAt + colors * entry > h.offset)
		colors = h.offset > tableAt ? (h.offset - tableAt) / entry : 0;
	table = data + tableAt;
	rowBytes = ((size_t)h.width * (size_t)h.bits + 31) / 32 * ROW_ALIGNMENT;
	if (h.bits == 32 && h.mask[3] == 0 && h.compression == BI_RGB) {
		/* the fourth byte as alpha only when it is not all zero */
		for (int y = 0; y < h.height && !alphaFromFourth; y++) {
			const unsigned char *row = pixels + (size_t)y * rowBytes;

			if ((size_t)(row - data) + rowBytes > size)
				break;
			for (int x = 0; x < h.width; x++)
				if (row[(size_t)x * 4 + 3]) {
					alphaFromFourth = 1;
					break;
				}
		}
		if (alphaFromFourth)
			h.mask[3] = 0xFF000000u;
	}
	image = RCreateImage((unsigned)h.width, (unsigned)h.height, 1);
	if (image == NULL) {
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	memset(image->data, 0, (size_t)h.width * (size_t)h.height * 4);
	if (h.compression == BI_RLE8 || h.compression == BI_RLE4) {
		uint16_t *indexes = calloc((size_t)h.width * (size_t)h.height, sizeof(uint16_t));

		if (indexes == NULL) {
			RReleaseImage(image);
			RErrorCode = RERR_NOMEMORY;
			return NULL;
		}
		decodeRLE(pixels, size - h.offset, h.compression == BI_RLE4, h.width, h.height, indexes);
		for (int y = 0; y < h.height; y++) {
			unsigned char *out = image->data + (size_t)(h.topDown ? y : h.height - 1 - y) * (size_t)h.width * 4;

			for (int x = 0; x < h.width; x++, out += 4) {
				size_t index = indexes[(size_t)y * (size_t)h.width + (size_t)x];

				if (index == 0)
					continue;
				index--;
				if (index < colors) {
					out[0] = table[index * entry + 2];
					out[1] = table[index * entry + 1];
					out[2] = table[index * entry];
				}
				out[3] = 255;
			}
		}
		free(indexes);
		return R_OpaqueToRGB(image);
	}
	for (int y = 0; y < h.height; y++) {
		const unsigned char *row = pixels + (size_t)y * rowBytes;
		unsigned char *out = image->data + (size_t)(h.topDown ? y : h.height - 1 - y) * (size_t)h.width * 4;

		/* a file cut short: the rows it has (the rest transparent) */
		if (h.offset + (size_t)y * rowBytes + rowBytes > size)
			break;
		for (int x = 0; x < h.width; x++, out += 4) {
			if (h.bits <= 8) {
				int perByte = 8 / h.bits, shift = 8 - h.bits * (x % perByte + 1);
				size_t index = (size_t)(row[x / perByte] >> shift) & ((1u << h.bits) - 1);

				if (index < colors) {
					out[0] = table[index * entry + 2];
					out[1] = table[index * entry + 1];
					out[2] = table[index * entry];
				}
				out[3] = 255;
			} else if (h.bits == 24) {
				out[0] = row[(size_t)x * 3 + 2];
				out[1] = row[(size_t)x * 3 + 1];
				out[2] = row[(size_t)x * 3];
				out[3] = 255;
			} else {
				uint32_t v = h.bits == 16 ? le16(row + (size_t)x * 2) : le32(row + (size_t)x * 4);

				out[0] = component(v, h.mask[0]);
				out[1] = component(v, h.mask[1]);
				out[2] = component(v, h.mask[2]);
				out[3] = h.mask[3] ? component(v, h.mask[3]) : 255;
			}
		}
	}
	return R_OpaqueToRGB(image);
}
