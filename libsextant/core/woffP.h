/*
 * woffP.h -- the font files a document's @font-face points to, told apart
 * and unpacked (private; woff.c)
 *
 * A TrueType or OpenType file (sfnt) is handed to the platform as it is;
 * a WOFF 1.0 file (W3C, 2012) is unpacked to the sfnt it wraps, its
 * tables inflated by the platform's inflate; a WOFF 2.0 file (W3C, 2024)
 * as well (woff2.c), its tables in one stream decoded by the platform's
 * brotliDecode, the transformed glyf, loca and hmtx rebuilt. A font the
 * platform cannot unpack (no inflate, no brotliDecode) makes a src list go
 * on to its next entry.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WOFFP_H
#define WINGS_WOFFP_H

#include <Sextant/SXPlatform.h>

#include <stddef.h>

/* the largest font file made from a WOFF one: a few bytes of zlib may claim gigabytes */
#define W_FONT_MAX_BYTES ((size_t)64 * 1024 * 1024)

typedef enum { W_FontUnknown, W_FontSFNT, W_FontWOFF, W_FontWOFF2 } W_FontKind;

/* what the bytes of a font file are, by their signature */
W_FontKind W_FontKindOf(const unsigned char *bytes, size_t size);
/* a WOFF 1.0 file unpacked to its sfnt, malloc'ed (SX_Free), *outSize bytes; NULL when it is damaged, too large or
 * the platform does not inflate */
unsigned char *W_UnpackWOFF(const SXPlatform *platform, const unsigned char *bytes, size_t size, size_t *outSize);
/* a WOFF 2.0 file unpacked to its sfnt, malloc'ed (SX_Free), *outSize bytes; NULL when it is damaged, too large, a
 * collection, or the platform does not decode Brotli */
unsigned char *W_UnpackWOFF2(const SXPlatform *platform, const unsigned char *bytes, size_t size, size_t *outSize);

#define W_WOFF2_KNOWN_TAGS 63
#define W_WOFF2_TRIPLETS 128

/* how a glyph point's coordinates are written (WOFF 2.0, 5.2): the bytes with the flag, the bits of x and y in them
 * (x first, the highest first), what is added to each, their signs (-1, 1; 0: not written) */
typedef struct {
	unsigned char bytes, xBits, yBits;
	unsigned short deltaX, deltaY;
	signed char xSign, ySign;
} W_WOFF2Triplet;

/* the tables of woff2data.c, made by tools/genwoff2 from the Recommendation: the known table tags (4.1), the triplet
 * encoding by a point's flag (5.2) */
extern const char W_WOFF2KnownTags[W_WOFF2_KNOWN_TAGS][5];
extern const W_WOFF2Triplet W_WOFF2Triplets[W_WOFF2_TRIPLETS];

#endif
