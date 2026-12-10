/*
 * woffP.h -- the font files a document's @font-face points to, told apart
 * and unpacked (private; woff.c)
 *
 * A TrueType or OpenType file (sfnt) is handed to the platform as it is;
 * a WOFF 1.0 file (W3C, 2012) is unpacked to the sfnt it wraps, its
 * tables inflated by the platform's inflate. WOFF 2.0 (Brotli and the
 * transformed glyf and loca) is told apart and not read: a src list goes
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

#endif
