/*
 * prefixP.h -- bits read lowest first, and canonical prefix codes over
 * them, the codes' own bits read first bit first (as deflate's): what the
 * lossless WebP (webp.c) and Brotli (brotli.c) are read with (private;
 * prefix.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WRASTER_PREFIXP_H
#define WRASTER_PREFIXP_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	const unsigned char *data;
	size_t size, at;	/* the next byte to take in */
	uint64_t bits;		/* taken in, not read: the low ones first */
	int count;
	int failed;		/* read past the end */
} W_BitReader;

/* more bytes taken in (zeros past the end, failed once well past it) */
void W_FillBits(W_BitReader *br);
/* the next n bits (n at most 32), the first read lowest */
unsigned W_ReadBits(W_BitReader *br, int n);

#define CODE_MAX_LENGTH 15
#define TABLE_BITS 8

/* a canonical prefix code: the symbols of each length in order, decoded by the first bits through a table */
typedef struct {
	int single;		/* -1, or the one symbol: decoded with no bit */
	unsigned short table[1 << TABLE_BITS];	/* by the next TABLE_BITS bits: symbol << 4 | length; 0: longer */
	int count[CODE_MAX_LENGTH + 1];
	int first[CODE_MAX_LENGTH + 1];	/* the first code of each length */
	int offset[CODE_MAX_LENGTH + 1];	/* where its symbols start in sorted */
	unsigned short *sorted;
} W_PrefixCode;

/* the code of the lengths of an alphabet (one length alone: its symbol read with no bit); 0 when they make no
 * complete code. Its memory: W_FreePrefixCode, built or not */
int W_BuildPrefixCode(W_PrefixCode *code, const unsigned char *lengths, int alphabet);
void W_FreePrefixCode(W_PrefixCode *code);
int W_ReadSymbol(W_BitReader *br, const W_PrefixCode *code);

#endif
