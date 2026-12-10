/*
 * gif.c -- GIF pictures decoded natively (rasterP.h)
 *
 * Graphics Interchange Format 89a (CompuServe, 1990; 87a is its subset):
 * a logical screen (its size, a global color table), then blocks: image
 * descriptors (a frame's place and size, a local color table, interlace)
 * each followed by its LZW data in sub-blocks, and extensions, of which
 * the Graphic Control Extension (23) gives the next frame's transparent
 * index. The first frame is drawn on the logical screen, transparent
 * where it does not cover it: an animation shows its first frame, as an
 * <img> does when it does not animate.
 *
 * The LZW (Appendix F): variable-length codes read lowest bit first, from
 * the minimum code size plus one to 12 bits, a clear code and an end code
 * after the literal ones; once the table is full the codes keep 12 bits
 * and nothing more is added until a clear (the "deferred clear" encoders
 * use). A stream that ends early leaves the rest of the frame
 * transparent, as browsers show a picture still coming.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 6		/* "GIF87a" or "GIF89a" */
#define SCREEN_DESCRIPTOR 7
#define IMAGE_DESCRIPTOR 9	/* after its separator */
#define IMAGE_SEPARATOR 0x2C
#define EXTENSION_INTRODUCER 0x21
#define TRAILER 0x3B
#define GRAPHIC_CONTROL 0xF9
#define GRAPHIC_CONTROL_SIZE 4
#define COLOR_TABLE_FLAG 0x80	/* in the screen's and the image's packed fields */
#define COLOR_TABLE_SIZE 0x07	/* 2 << size entries */
#define INTERLACE_FLAG 0x40
#define TRANSPARENT_FLAG 0x01	/* in the Graphic Control Extension's packed field */
#define LZW_MAX_BITS 12
#define LZW_CODES (1 << LZW_MAX_BITS)
#define LZW_MIN_SIZE_MAX 8	/* at most eight bits a pixel */
#define MAX_PIXELS ((size_t)1 << 28)

/* the four passes of an interlaced image (Appendix E): first row and step */
static const unsigned char passStart[] = { 0, 4, 2, 1 };
static const unsigned char passStep[] = { 8, 8, 4, 2 };

static unsigned le16(const unsigned char *p)
{
	return (unsigned)p[0] | (unsigned)p[1] << 8;
}

int R_GIFSize(const unsigned char *data, size_t size, int *width, int *height)
{
	if (size < HEADER + SCREEN_DESCRIPTOR || memcmp(data, "GIF8", 4) != 0)
		return 0;
	*width = (int)le16(data + HEADER);
	*height = (int)le16(data + HEADER + 2);
	return *width > 0 && *height > 0;
}

/* the data sub-blocks of an image read as one stream of bits, lowest first */
typedef struct {
	const unsigned char *data;
	size_t size, at;	/* the next byte of the file */
	size_t left;		/* of the current sub-block */
	uint32_t bits;
	int count;
	int ended;		/* the terminator or the end of the file reached */
} Blocks;

static int readCode(Blocks *b, int width)
{
	while (b->count < width) {
		if (b->left == 0) {
			if (b->ended || b->at >= b->size || b->data[b->at] == 0) {
				b->ended = 1;
				return -1;
			}
			b->left = b->data[b->at++];
		}
		if (b->at >= b->size) {
			b->ended = 1;
			return -1;
		}
		b->bits |= (uint32_t)b->data[b->at++] << b->count;
		b->count += 8;
		b->left--;
	}
	{
		int code = (int)(b->bits & ((1u << width) - 1));

		b->bits >>= width;
		b->count -= width;
		return code;
	}
}

/* past the sub-blocks at *at (to the byte after their terminator) */
static void skipBlocks(const unsigned char *data, size_t size, size_t *at)
{
	while (*at < size && data[*at] != 0)
		*at += 1 + (size_t)data[*at];
	if (*at < size)
		(*at)++;
}

/* the LZW data of a frame: its pixels' indexes into out, in the order written; the count decoded */
static size_t decodeLZW(Blocks *b, int minSize, unsigned char *out, size_t count)
{
	uint16_t prefix[LZW_CODES];
	unsigned char suffix[LZW_CODES], first[LZW_CODES], stack[LZW_CODES];
	int clear = 1 << minSize, end = clear + 1, next = clear + 2, width = minSize + 1, previous = -1;
	size_t n = 0;

	for (int c = 0; c < clear; c++) {
		suffix[c] = (unsigned char)c;
		first[c] = (unsigned char)c;
		prefix[c] = 0;
	}
	while (n < count) {
		int code = readCode(b, width), top = 0, c;

		if (code < 0 || code == end)
			break;
		if (code == clear) {
			next = clear + 2;
			width = minSize + 1;
			previous = -1;
			continue;
		}
		if (previous < 0) {
			if (code >= clear)
				break;	/* the first code after a clear is a literal */
			out[n++] = (unsigned char)code;
			previous = code;
			continue;
		}
		if (code > next || (code == next && next >= LZW_CODES))
			break;
		/* the string of code (of previous and its own first byte when it is the one being made) */
		c = code == next ? previous : code;
		if (code == next)
			stack[top++] = first[previous];
		while (c >= clear) {
			stack[top++] = suffix[c];
			c = prefix[c];
		}
		stack[top++] = (unsigned char)c;
		if (next < LZW_CODES) {
			prefix[next] = (uint16_t)previous;
			suffix[next] = (unsigned char)c;
			first[next] = first[previous];
			next++;
			if (next == 1 << width && width < LZW_MAX_BITS)
				width++;
		}
		while (top > 0 && n < count)
			out[n++] = stack[--top];
		previous = code;
	}
	return n;
}

RImage *R_DecodeGIF(const unsigned char *data, size_t size)
{
	const unsigned char *globalTable = NULL;
	int globalColors = 0, transparent = -1, screenWidth, screenHeight;
	size_t at;

	if (size < HEADER + SCREEN_DESCRIPTOR || memcmp(data, "GIF8", 4) != 0) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	screenWidth = (int)le16(data + HEADER);
	screenHeight = (int)le16(data + HEADER + 2);
	at = HEADER + SCREEN_DESCRIPTOR;
	if (data[HEADER + 4] & COLOR_TABLE_FLAG) {
		globalColors = 2 << (data[HEADER + 4] & COLOR_TABLE_SIZE);
		if (at + (size_t)globalColors * 3 > size)
			goto broken;
		globalTable = data + at;
		at += (size_t)globalColors * 3;
	}
	while (at < size) {
		int block = data[at++];

		if (block == EXTENSION_INTRODUCER) {
			if (at >= size)
				break;
			if (data[at] == GRAPHIC_CONTROL && at + 2 + GRAPHIC_CONTROL_SIZE <= size
			    && data[at + 1] == GRAPHIC_CONTROL_SIZE)
				transparent = (data[at + 2] & TRANSPARENT_FLAG) ? data[at + 5] : -1;
			at++;
			skipBlocks(data, size, &at);
		} else if (block == IMAGE_SEPARATOR) {
			const unsigned char *d = data + at, *table = globalTable;
			int left, top, width, height, colors = globalColors, minSize, interlaced;
			unsigned char *indexes;
			RImage *image;
			size_t decoded;
			Blocks b;

			if (at + IMAGE_DESCRIPTOR > size)
				goto broken;
			left = (int)le16(d);
			top = (int)le16(d + 2);
			width = (int)le16(d + 4);
			height = (int)le16(d + 6);
			interlaced = (d[8] & INTERLACE_FLAG) != 0;
			at += IMAGE_DESCRIPTOR;
			if (d[8] & COLOR_TABLE_FLAG) {
				colors = 2 << (d[8] & COLOR_TABLE_SIZE);
				if (at + (size_t)colors * 3 > size)
					goto broken;
				table = data + at;
				at += (size_t)colors * 3;
			}
			/* a screen of no size: the frame's own (as browsers take it) */
			if (screenWidth == 0 || screenHeight == 0) {
				screenWidth = left + width;
				screenHeight = top + height;
			}
			if (at >= size || width == 0 || height == 0 || screenWidth == 0 || screenHeight == 0
			    || (size_t)screenWidth * (size_t)screenHeight > MAX_PIXELS
			    || (size_t)width * (size_t)height > MAX_PIXELS)
				goto broken;
			minSize = data[at++];
			if (minSize < 1 || minSize > LZW_MIN_SIZE_MAX)
				goto broken;
			indexes = malloc((size_t)width * (size_t)height);
			image = RCreateImage((unsigned)screenWidth, (unsigned)screenHeight, 1);
			if (indexes == NULL || image == NULL) {
				free(indexes);
				if (image)
					RReleaseImage(image);
				RErrorCode = RERR_NOMEMORY;
				return NULL;
			}
			memset(image->data, 0, (size_t)screenWidth * (size_t)screenHeight * 4);
			b = (Blocks){ .data = data, .size = size, .at = at };
			decoded = decodeLZW(&b, minSize, indexes, (size_t)width * (size_t)height);
			/* the rows in the order written: the passes of an interlaced image */
			for (size_t i = 0, pass = 0, row = 0; i < decoded; i += (size_t)width) {
				int y;

				if (interlaced) {
					while (pass < sizeof(passStart) && passStart[pass] + row * passStep[pass] >= (size_t)height) {
						pass++;
						row = 0;
					}
					if (pass == sizeof(passStart))
						break;
					y = (int)(passStart[pass] + row * passStep[pass]);
				} else {
					y = (int)row;
				}
				row++;
				if (top + y >= screenHeight)
					continue;
				for (int x = 0; x < width && i + (size_t)x < decoded && left + x < screenWidth; x++) {
					int index = indexes[i + (size_t)x];
					unsigned char *p = image->data + ((size_t)(top + y) * (size_t)screenWidth + (size_t)(left + x)) * 4;

					if (index == transparent)
						continue;
					/* an index past the table (or no table): black, as decoders show it */
					if (table && index < colors) {
						p[0] = table[index * 3];
						p[1] = table[index * 3 + 1];
						p[2] = table[index * 3 + 2];
					}
					p[3] = 255;
				}
			}
			free(indexes);
			return R_OpaqueToRGB(image);
		} else {
			break;	/* the trailer, or a block of no kind known */
		}
	}
broken:
	RErrorCode = RERR_BADIMAGEFILE;
	return NULL;
}
