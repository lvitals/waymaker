/*
 * brotliP.h -- the tables of Brotli's decoder (private; brotli.c, its
 * tables brotlidata.c made by tools/genbrotli from RFC 7932)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_BROTLIP_H
#define WINGS_BROTLIP_H

#define W_BROTLI_DICTIONARY_SIZE 122784
#define W_BROTLI_TRANSFORMS 121

/* a word transform (Appendix B): its prefix and suffix (offsets in W_BrotliTransformStrings, each ended by a 0),
 * its elementary transform (0 Identity, 1 FermentFirst, 2 FermentAll, 3 to 11 OmitFirst1 to 9, 12 to 20
 * OmitLast1 to 9) */
typedef struct {
	unsigned short prefix;
	unsigned char type;
	unsigned short suffix;
} W_BrotliTransform;

extern const unsigned char W_BrotliLut0[256], W_BrotliLut1[256], W_BrotliLut2[256];
extern const unsigned char W_BrotliNDBits[25];
extern const unsigned char W_BrotliDictionary[W_BROTLI_DICTIONARY_SIZE];
extern const char W_BrotliTransformStrings[];
extern const W_BrotliTransform W_BrotliTransforms[W_BROTLI_TRANSFORMS];

#define W_BROTLI_INSERT_CODES 24
#define W_BROTLI_COPY_CODES 24
#define W_BROTLI_BLOCK_CODES 26
#define W_BROTLI_CELLS 11
#define W_BROTLI_SHORT_CODES 16
#define W_BROTLI_RING 4
#define W_BROTLI_CODE_LENGTHS 18
#define W_BROTLI_CODE_LENGTH_SYMBOLS 6

/* the length codes (5, 6): the first length of each, and its extra bits */
extern const unsigned W_BrotliInsertBase[W_BROTLI_INSERT_CODES], W_BrotliCopyBase[W_BROTLI_COPY_CODES];
extern const unsigned W_BrotliBlockBase[W_BROTLI_BLOCK_CODES];
extern const unsigned char W_BrotliInsertExtra[W_BROTLI_INSERT_CODES], W_BrotliCopyExtra[W_BROTLI_COPY_CODES];
extern const unsigned char W_BrotliBlockExtra[W_BROTLI_BLOCK_CODES];
/* by an insert-and-copy length code / 64: its first insert and copy length codes (5) */
extern const unsigned char W_BrotliCellInsert[W_BROTLI_CELLS], W_BrotliCellCopy[W_BROTLI_CELLS];
/* the distance codes 0 to 15 (4): which last distance (0 the last), plus what */
extern const unsigned char W_BrotliShortBack[W_BROTLI_SHORT_CODES];
extern const signed char W_BrotliShortDelta[W_BROTLI_SHORT_CODES];
/* the last distances at the start of the stream, the fourth-to-last first (4) */
extern const unsigned char W_BrotliFirstDistances[W_BROTLI_RING];
/* the code of the code lengths (3.5): the order its lengths come in, its own code lengths */
extern const unsigned char W_BrotliCodeLengthOrder[W_BROTLI_CODE_LENGTHS];
extern const unsigned char W_BrotliCodeLengthLengths[W_BROTLI_CODE_LENGTH_SYMBOLS];

#endif
