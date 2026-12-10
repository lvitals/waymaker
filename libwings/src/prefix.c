/*
 * prefix.c -- bits read lowest first and canonical prefix codes (prefixP.h):
 * what the lossless WebP (webp.c) and Brotli (brotli.c) read their data with
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "prefixP.h"

#include <stdlib.h>
#include <string.h>


void W_FillBits(W_BitReader *br)
{
	while (br->count <= 56) {
		uint64_t byte = 0;

		if (br->at < br->size)
			byte = br->data[br->at];
		else if (br->at > br->size + 8)
			br->failed = 1;
		br->at++;
		br->bits |= byte << br->count;
		br->count += 8;
	}
}

unsigned W_ReadBits(W_BitReader *br, int n)
{
	unsigned v;

	if (n == 0)
		return 0;
	if (br->count < n)
		W_FillBits(br);
	v = (unsigned)(br->bits & (((uint64_t)1 << n) - 1));
	br->bits >>= n;
	br->count -= n;
	return v;
}



static unsigned reverseBits(unsigned code, int length)
{
	unsigned r = 0;

	for (int i = 0; i < length; i++, code >>= 1)
		r = r << 1 | (code & 1);
	return r;
}

/* the code of the lengths of an alphabet; 0 when they make no complete code */
int W_BuildPrefixCode(W_PrefixCode *c, const unsigned char *lengths, int alphabet)
{
	int code = 0, used = 0, last = -1, left;

	memset(c->count, 0, sizeof(c->count));
	memset(c->table, 0, sizeof(c->table));
	c->single = -1;
	c->sorted = calloc((size_t)alphabet, sizeof(unsigned short));
	if (c->sorted == NULL)
		return 0;
	for (int s = 0; s < alphabet; s++)
		if (lengths[s]) {
			c->count[lengths[s]]++;
			used++;
			last = s;
		}
	if (used == 0)
		return 0;
	if (used == 1) {
		c->single = last;	/* one leaf: no bit is read for it */
		return 1;
	}
	/* complete: the lengths fill the tree exactly (Kraft) */
	left = 1;
	for (int l = 1; l <= CODE_MAX_LENGTH; l++) {
		left = left * 2 - c->count[l];
		if (left < 0)
			return 0;
	}
	if (left != 0)
		return 0;
	for (int l = 1, at = 0; l <= CODE_MAX_LENGTH; l++) {
		c->first[l] = code;
		c->offset[l] = at;
		at += c->count[l];
		code = (code + c->count[l]) << 1;
	}
	{
		int next[CODE_MAX_LENGTH + 1];

		memcpy(next, c->offset, sizeof(next));
		for (int s = 0; s < alphabet; s++)
			if (lengths[s])
				c->sorted[next[lengths[s]]++] = (unsigned short)s;
	}
	/* the short codes in the table, by their bits as read (the code's first bit lowest) */
	for (int l = 1; l <= TABLE_BITS; l++)
		for (int k = 0; k < c->count[l]; k++) {
			unsigned bits = reverseBits((unsigned)(c->first[l] + k), l);
			unsigned short entry = (unsigned short)(c->sorted[c->offset[l] + k] << 4 | l);

			for (unsigned fillBits = bits; fillBits < (1u << TABLE_BITS); fillBits += 1u << l)
				c->table[fillBits] = entry;
		}
	return 1;
}

void W_FreePrefixCode(W_PrefixCode *c)
{
	free(c->sorted);
	c->sorted = NULL;
}

int W_ReadSymbol(W_BitReader *br, const W_PrefixCode *c)
{
	unsigned short entry;
	int code = 0;

	if (c->single >= 0)
		return c->single;
	if (br->count < CODE_MAX_LENGTH)
		W_FillBits(br);
	entry = c->table[br->bits & ((1u << TABLE_BITS) - 1)];
	if (entry) {
		W_ReadBits(br, entry & 0xf);
		return entry >> 4;
	}
	/* longer: bit by bit, the code's first bit first */
	for (int l = 1; l <= CODE_MAX_LENGTH; l++) {
		code = code << 1 | (int)W_ReadBits(br, 1);
		if (code - c->first[l] < c->count[l])
			return c->sorted[c->offset[l] + code - c->first[l]];
	}
	br->failed = 1;
	return 0;
}

