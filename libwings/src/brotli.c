/*
 * brotli.c -- the Brotli compressed data format decoded (RFC 7932):
 * WMBrotliDecode (WCompress.h)
 *
 * A stream is a window size and meta-blocks. A meta-block is stored,
 * metadata (skipped) or compressed: its prefix codes, then commands,
 * each a run of literals and a copy, from the bytes before or from the
 * static dictionary (8), through the word transforms. Literals and
 * distances pick their prefix code by a context, the last bytes or the
 * copy's length, through a context map; each of the three kinds is cut
 * in blocks of a type. The whole result is kept in memory: a copy reads
 * it at most the window's size back.
 *
 * Every count and code read is checked against what the format allows,
 * and the result against maxOut: a broken or hostile stream ends in
 * NULL, never in a read or write out of bounds. The tables are the
 * specification's own (brotlidata.c, made by tools/genbrotli).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCompress.h>
#include "brotliP.h"
#include "prefixP.h"

#include <stdlib.h>
#include <string.h>

#define LITERALS 256			/* the literal alphabet (3.3) */
#define COMMANDS 704			/* the insert-and-copy length alphabet (3.3) */
#define IMPLICIT_DISTANCE_CODES 128	/* commands below: the last distance again (5) */
#define DISTANCE_SHORT 16		/* distance codes of the last distances (4) */
#define DISTANCE_BITS_MAX 24		/* extra bits of a distance, at most (4) */
#define LITERAL_CONTEXTS 64		/* context IDs of literals (7.1) */
#define DISTANCE_CONTEXTS 4		/* context IDs of distances (7.2) */
#define BLOCK_TYPE_SYMBOLS 2		/* the block type codes before the types themselves (6) */
#define TYPES_MAX 256			/* block types and prefix trees, at most (9.2) */
#define NO_SWITCH 16777216u		/* the block count of a kind with one type (10) */
#define SIMPLE_CODE 1			/* HSKIP of a simple prefix code (3.4) */
#define SIMPLE_SYMBOLS_MAX 4
#define CODE_SPACE 32			/* the code length code's lengths fill 32 >> length (3.5) */
#define LENGTH_SPACE 32768		/* the code lengths fill 32768 >> length (3.5) */
#define REPEAT_PREVIOUS 16		/* code length symbols (3.5) */
#define REPEAT_ZERO 17
#define FIRST_PREVIOUS_LENGTH 8
#define DICTIONARY_LENGTH_MIN 4		/* the dictionary's word lengths (8) */
#define DICTIONARY_LENGTH_MAX 24
#define TRANSFORMED_MAX 38		/* a transformed word, its terminating zero included (8) */
#define FERMENT_FIRST 1			/* the elementary transforms (brotliP.h) */
#define FERMENT_ALL 2
#define OMIT_FIRST_1 3
#define OMIT_LAST_1 12
#define FIRST_CAPACITY 4096

/* the context modes (7.1) */
enum { MODE_LSB6, MODE_MSB6, MODE_UTF8, MODE_SIGNED };

/* the blocks of a kind (literals, commands, distances): their types, the current one and its count left (6) */
typedef struct {
	int types;
	int current, previous;
	size_t left;
	W_PrefixCode typeCode, countCode;
} Blocks;

typedef struct {
	W_BitReader br;
	unsigned char *out;
	size_t size, capacity, maxOut;
	size_t window;			/* the farthest a copy reaches back: (1 << WBITS) - 16 */
	unsigned ring[W_BROTLI_RING];	/* the last distances, the last at ring[last] */
	int last;
	unsigned dictionaryOffset[DICTIONARY_LENGTH_MAX + 2];	/* DOFFSET (8) */
	int failed;
} Brotli;

static int readBit(Brotli *b)
{
	return (int)W_ReadBits(&b->br, 1);
}

/* the bits read so far */
static size_t bitPosition(const Brotli *b)
{
	return b->br.at * 8 - (size_t)b->br.count;
}

/* to the next byte boundary: the bits skipped must be zeros */
static int alignToByte(Brotli *b)
{
	int skip = b->br.count % 8;

	return W_ReadBits(&b->br, skip) == 0;
}

/* n bytes taken straight from the data, past the bits taken in (after alignToByte) */
static int readBytes(Brotli *b, unsigned char *to, size_t n)
{
	size_t at = bitPosition(b) / 8;

	if (at > b->br.size || b->br.size - at < n)
		return 0;
	if (to)
		memcpy(to, b->br.data + at, n);
	b->br.at = at + n;
	b->br.bits = 0;
	b->br.count = 0;
	return 1;
}

/* room for n more bytes of the result, within maxOut */
static int reserve(Brotli *b, size_t n)
{
	size_t need;

	if (n > SIZE_MAX - b->size || (b->maxOut && b->size + n > b->maxOut))
		return 0;
	need = b->size + n;
	if (need > b->capacity) {
		size_t capacity = b->capacity ? b->capacity : FIRST_CAPACITY;
		unsigned char *out;

		while (capacity < need)
			capacity = capacity > SIZE_MAX / 2 ? need : capacity * 2;
		out = realloc(b->out, capacity);
		if (out == NULL)
			return 0;
		b->out = out;
		b->capacity = capacity;
	}
	return 1;
}

/* WBITS (9.1); 0 when the pattern is the invalid one */
static int readWindowBits(Brotli *b)
{
	int n;

	if (readBit(b) == 0)
		return 16;
	n = (int)W_ReadBits(&b->br, 3);
	if (n)
		return 17 + n;
	n = (int)W_ReadBits(&b->br, 3);
	if (n == 1)
		return 0;
	return n ? 8 + n : 17;
}

/* NBLTYPES and NTREES: 1 to 256 (9.2) */
static int readCount(Brotli *b)
{
	int n;

	if (readBit(b) == 0)
		return 1;
	n = (int)W_ReadBits(&b->br, 3);
	if (n == 0)
		return 2;
	return (1 << n) + (int)W_ReadBits(&b->br, n) + 1;
}

/* the smallest number of bits holding the symbols of an alphabet (3.4) */
static int alphabetBits(int alphabet)
{
	int bits = 0;

	while ((1 << bits) < alphabet)
		bits++;
	return bits;
}

/* a prefix code over an alphabet (3.4, 3.5); 0 when it is broken. Freed by W_FreePrefixCode, read or not */
static int readPrefixCode(Brotli *b, W_PrefixCode *code, int alphabet, const W_PrefixCode *fixed)
{
	unsigned char *lengths = calloc((size_t)alphabet, 1);
	int hskip = (int)W_ReadBits(&b->br, 2), ok = 0;

	code->sorted = NULL;
	if (lengths == NULL)
		return 0;
	if (hskip == SIMPLE_CODE) {
		int count = (int)W_ReadBits(&b->br, 2) + 1, bits = alphabetBits(alphabet);
		int symbols[SIMPLE_SYMBOLS_MAX];
		static const unsigned char simple[SIMPLE_SYMBOLS_MAX][SIMPLE_SYMBOLS_MAX] = {
			{ 1 }, { 1, 1 }, { 1, 2, 2 }, { 2, 2, 2, 2 }
		};
		static const unsigned char selected[SIMPLE_SYMBOLS_MAX] = { 1, 2, 3, 3 };

		for (int i = 0; i < count; i++) {
			symbols[i] = (int)W_ReadBits(&b->br, bits);
			if (symbols[i] >= alphabet)
				goto done;
			for (int k = 0; k < i; k++)
				if (symbols[k] == symbols[i])
					goto done;
		}
		{
			const unsigned char *l = count == SIMPLE_SYMBOLS_MAX && readBit(b) ? selected : simple[count - 1];

			for (int i = 0; i < count; i++)
				lengths[symbols[i]] = l[i];
		}
	} else {
		unsigned char codeLengths[W_BROTLI_CODE_LENGTHS] = { 0 };
		W_PrefixCode lengthCode = { .sorted = NULL };
		int space = CODE_SPACE, nonzero = 0, symbol = 0, previous = FIRST_PREVIOUS_LENGTH;
		int repeat = 0, repeatLength = 0, room = LENGTH_SPACE;

		for (int i = hskip; i < W_BROTLI_CODE_LENGTHS && space > 0; i++) {
			int l = W_ReadSymbol(&b->br, fixed);	/* the fixed code of 3.5 */

			codeLengths[W_BrotliCodeLengthOrder[i]] = (unsigned char)l;
			if (l) {
				space -= CODE_SPACE >> l;
				nonzero++;
			}
		}
		if ((nonzero != 1 && space != 0) || !W_BuildPrefixCode(&lengthCode, codeLengths, W_BROTLI_CODE_LENGTHS)) {
			W_FreePrefixCode(&lengthCode);
			goto done;
		}
		while (symbol < alphabet && room > 0 && !b->br.failed) {
			int c = W_ReadSymbol(&b->br, &lengthCode);

			if (c < REPEAT_PREVIOUS) {
				lengths[symbol++] = (unsigned char)c;
				repeat = 0;
				if (c) {
					previous = c;
					room -= LENGTH_SPACE >> c;
				}
			} else {
				int extra = c == REPEAT_PREVIOUS ? 2 : 3, length = c == REPEAT_PREVIOUS ? previous : 0;
				int before, more;

				if (repeatLength != length) {
					repeat = 0;
					repeatLength = length;
				}
				before = repeat;
				if (repeat > 0)
					repeat = (repeat - 2) << extra;
				repeat += (int)W_ReadBits(&b->br, extra) + 3;
				more = repeat - before;
				if (more > alphabet - symbol) {
					W_FreePrefixCode(&lengthCode);
					goto done;
				}
				memset(lengths + symbol, length, (size_t)more);
				symbol += more;
				if (length)
					room -= more * (LENGTH_SPACE >> length);
			}
		}
		W_FreePrefixCode(&lengthCode);
		if (room != 0)
			goto done;
	}
	ok = W_BuildPrefixCode(code, lengths, alphabet);
done:
	free(lengths);
	return ok && !b->br.failed;
}

/* a block count (6) */
static size_t readBlockCount(Brotli *b, const W_PrefixCode *code)
{
	int c = W_ReadSymbol(&b->br, code);

	return W_BrotliBlockBase[c] + W_ReadBits(&b->br, W_BrotliBlockExtra[c]);
}

/* the blocks of a kind, from the meta-block header (9.2) */
static int readBlocks(Brotli *b, Blocks *k, const W_PrefixCode *fixed)
{
	k->types = readCount(b);
	k->current = 0;
	k->previous = 1;
	k->left = NO_SWITCH;
	if (k->types < 2)
		return 1;
	if (!readPrefixCode(b, &k->typeCode, k->types + BLOCK_TYPE_SYMBOLS, fixed)
	    || !readPrefixCode(b, &k->countCode, W_BROTLI_BLOCK_CODES, fixed))
		return 0;
	k->left = readBlockCount(b, &k->countCode);
	return 1;
}

static void freeBlocks(Blocks *k)
{
	W_FreePrefixCode(&k->typeCode);
	W_FreePrefixCode(&k->countCode);
}

/* the next block of a kind when the current one is done (6) */
static void nextBlock(Brotli *b, Blocks *k)
{
	int symbol, type;

	if (k->types < 2)
		return;
	if (k->left) {
		k->left--;
		return;
	}
	symbol = W_ReadSymbol(&b->br, &k->typeCode);
	type = symbol == 0 ? k->previous : symbol == 1 ? k->current + 1 : symbol - BLOCK_TYPE_SYMBOLS;
	if (type >= k->types)
		type -= k->types;
	k->previous = k->current;
	k->current = type;
	k->left = readBlockCount(b, &k->countCode) - 1;
}

/* a context map of size values below trees (7.3); 0 when broken */
static int readContextMap(Brotli *b, unsigned char *map, size_t size, int trees, const W_PrefixCode *fixed)
{
	W_PrefixCode code = { .sorted = NULL };
	int runMax = 0;
	size_t i = 0;

	if (trees < 2) {
		memset(map, 0, size);
		return 1;
	}
	if (readBit(b))
		runMax = (int)W_ReadBits(&b->br, 4) + 1;
	if (!readPrefixCode(b, &code, trees + runMax, fixed)) {
		W_FreePrefixCode(&code);
		return 0;
	}
	while (i < size && !b->br.failed) {
		int s = W_ReadSymbol(&b->br, &code);

		if (s == 0) {
			map[i++] = 0;
		} else if (s <= runMax) {
			size_t run = ((size_t)1 << s) + W_ReadBits(&b->br, s);

			if (run > size - i) {
				W_FreePrefixCode(&code);
				return 0;
			}
			memset(map + i, 0, run);
			i += run;
		} else {
			map[i++] = (unsigned char)(s - runMax);
		}
	}
	W_FreePrefixCode(&code);
	if (readBit(b)) {
		/* the inverse move-to-front transform (7.3) */
		unsigned char mtf[TYPES_MAX];

		for (int k = 0; k < TYPES_MAX; k++)
			mtf[k] = (unsigned char)k;
		for (i = 0; i < size; i++) {
			int index = map[i];
			unsigned char value = mtf[index];

			map[i] = value;
			memmove(mtf + 1, mtf, (size_t)index);
			mtf[0] = value;
		}
	}
	for (i = 0; i < size; i++)
		if (map[i] >= trees)
			return 0;
	return !b->br.failed;
}

/* the context ID of the next literal (7.1) */
static int literalContext(const Brotli *b, int mode)
{
	int p1 = b->size > 0 ? b->out[b->size - 1] : 0, p2 = b->size > 1 ? b->out[b->size - 2] : 0;

	switch (mode) {
	case MODE_LSB6:
		return p1 & (LITERAL_CONTEXTS - 1);
	case MODE_MSB6:
		return p1 >> 2;
	case MODE_UTF8:
		return W_BrotliLut0[p1] | W_BrotliLut1[p2];
	default:
		return W_BrotliLut2[p1] << 3 | W_BrotliLut2[p2];
	}
}

/* Ferment (8): a letter of a word to upper case; the bytes of its character */
static int ferment(unsigned char *word, int length, int at)
{
	if (word[at] < 192) {
		if (word[at] >= 'a' && word[at] <= 'z')
			word[at] ^= 32;
		return 1;
	}
	if (word[at] < 224) {
		if (at + 1 < length)
			word[at + 1] ^= 32;
		return 2;
	}
	if (at + 2 < length)
		word[at + 2] ^= 5;
	return 3;
}

/* a word of the static dictionary, transformed, at the end of the result (8); 0 when the reference is invalid or
 * the word goes past the meta-block's end */
static int dictionaryWord(Brotli *b, int length, size_t wordId, size_t end)
{
	unsigned char word[TRANSFORMED_MAX];
	const W_BrotliTransform *t;
	const char *s;
	int bits, n = 0, from, to, type;
	size_t index, transform;

	if (length < DICTIONARY_LENGTH_MIN || length > DICTIONARY_LENGTH_MAX)
		return 0;
	bits = W_BrotliNDBits[length];
	index = wordId & (((size_t)1 << bits) - 1);
	transform = wordId >> bits;
	if (transform >= W_BROTLI_TRANSFORMS)
		return 0;
	t = &W_BrotliTransforms[transform];
	type = t->type;
	from = type >= OMIT_FIRST_1 && type < OMIT_LAST_1 ? type - OMIT_FIRST_1 + 1 : 0;
	to = type >= OMIT_LAST_1 ? length - (type - OMIT_LAST_1 + 1) : length;
	for (s = W_BrotliTransformStrings + t->prefix; *s; s++)
		word[n++] = (unsigned char)*s;
	{
		const unsigned char *base = W_BrotliDictionary + b->dictionaryOffset[length] + index * (size_t)length;
		int start = n;

		for (int i = from; i < to; i++)
			word[n++] = base[i];
		if (type == FERMENT_FIRST && n > start)
			ferment(word + start, n - start, 0);
		else if (type == FERMENT_ALL)
			for (int i = 0; i < n - start;)
				i += ferment(word + start, n - start, i);
	}
	for (s = W_BrotliTransformStrings + t->suffix; *s; s++)
		word[n++] = (unsigned char)*s;
	if ((size_t)n > end - b->size || !reserve(b, (size_t)n))
		return 0;
	memcpy(b->out + b->size, word, (size_t)n);
	b->size += (size_t)n;
	return 1;
}

/* the commands of a compressed meta-block of length bytes (9.2, 9.3); 0 when broken */
static int compressedMetaBlock(Brotli *b, size_t length, const W_PrefixCode *fixed)
{
	Blocks kinds[3] = { { .typeCode = { .sorted = NULL }, .countCode = { .sorted = NULL } },
			    { .typeCode = { .sorted = NULL }, .countCode = { .sorted = NULL } },
			    { .typeCode = { .sorted = NULL }, .countCode = { .sorted = NULL } } };
	Blocks *literals = &kinds[0], *commands = &kinds[1], *distances = &kinds[2];
	unsigned char modes[TYPES_MAX], *literalMap = NULL, *distanceMap = NULL;
	W_PrefixCode *literalCodes = NULL, *commandCodes = NULL, *distanceCodes = NULL;
	int literalTrees = 0, distanceTrees = 0, postfix, direct, distanceAlphabet, ok = 0;
	size_t end = b->size + length;

	for (int k = 0; k < 3; k++)
		if (!readBlocks(b, &kinds[k], fixed))
			goto done;
	postfix = (int)W_ReadBits(&b->br, 2);
	direct = (int)W_ReadBits(&b->br, 4) << postfix;
	/* 16 + NDIRECT + (48 << NPOSTFIX): two codes per extra bit count, for each postfix (4) */
	distanceAlphabet = DISTANCE_SHORT + direct + (DISTANCE_BITS_MAX * 2 << postfix);
	for (int t = 0; t < literals->types; t++)
		modes[t] = (unsigned char)W_ReadBits(&b->br, 2);
	literalTrees = readCount(b);
	literalMap = malloc((size_t)literals->types * LITERAL_CONTEXTS);
	if (literalMap == NULL
	    || !readContextMap(b, literalMap, (size_t)literals->types * LITERAL_CONTEXTS, literalTrees, fixed))
		goto done;
	distanceTrees = readCount(b);
	distanceMap = malloc((size_t)distances->types * DISTANCE_CONTEXTS);
	if (distanceMap == NULL
	    || !readContextMap(b, distanceMap, (size_t)distances->types * DISTANCE_CONTEXTS, distanceTrees, fixed))
		goto done;
	literalCodes = calloc((size_t)literalTrees, sizeof(W_PrefixCode));
	commandCodes = calloc((size_t)commands->types, sizeof(W_PrefixCode));
	distanceCodes = calloc((size_t)distanceTrees, sizeof(W_PrefixCode));
	if (literalCodes == NULL || commandCodes == NULL || distanceCodes == NULL)
		goto done;
	for (int t = 0; t < literalTrees; t++)
		if (!readPrefixCode(b, &literalCodes[t], LITERALS, fixed))
			goto done;
	for (int t = 0; t < commands->types; t++)
		if (!readPrefixCode(b, &commandCodes[t], COMMANDS, fixed))
			goto done;
	for (int t = 0; t < distanceTrees; t++)
		if (!readPrefixCode(b, &distanceCodes[t], distanceAlphabet, fixed))
			goto done;
	if (!reserve(b, length))
		goto done;

	while (b->size < end) {
		int command, cell, insertCode, copyCode, copy;
		size_t insert, distance, reach;

		if (b->br.failed)
			goto done;
		nextBlock(b, commands);
		command = W_ReadSymbol(&b->br, &commandCodes[commands->current]);
		cell = command >> 6;
		insertCode = W_BrotliCellInsert[cell] + (command >> 3 & 7);
		copyCode = W_BrotliCellCopy[cell] + (command & 7);
		insert = W_BrotliInsertBase[insertCode] + W_ReadBits(&b->br, W_BrotliInsertExtra[insertCode]);
		copy = (int)(W_BrotliCopyBase[copyCode] + W_ReadBits(&b->br, W_BrotliCopyExtra[copyCode]));
		if (insert > end - b->size)
			goto done;
		for (size_t i = 0; i < insert; i++) {
			const unsigned char *map;

			nextBlock(b, literals);
			map = literalMap + (size_t)literals->current * LITERAL_CONTEXTS;
			b->out[b->size] = (unsigned char)W_ReadSymbol(
				&b->br, &literalCodes[map[literalContext(b, modes[literals->current])]]);
			b->size++;
		}
		if (b->size == end)
			break;	/* the copy of the last command is ignored (9.3) */
		reach = b->size < b->window ? b->size : b->window;
		if (command < IMPLICIT_DISTANCE_CODES) {
			distance = b->ring[b->last];
		} else {
			int context = copy > DISTANCE_CONTEXTS + 1 ? DISTANCE_CONTEXTS - 1 : copy - 2, code;
			const unsigned char *map;

			nextBlock(b, distances);
			map = distanceMap + (size_t)distances->current * DISTANCE_CONTEXTS;
			code = W_ReadSymbol(&b->br, &distanceCodes[map[context]]);
			if (code < DISTANCE_SHORT) {
				long d = (long)b->ring[(b->last - W_BrotliShortBack[code] + W_BROTLI_RING) % W_BROTLI_RING]
					 + W_BrotliShortDelta[code];

				if (d <= 0)
					goto done;
				distance = (size_t)d;
			} else if (code < DISTANCE_SHORT + direct) {
				distance = (size_t)(code - DISTANCE_SHORT + 1);
			} else {
				int c = code - direct - DISTANCE_SHORT, bits = 1 + (c >> (postfix + 1));
				size_t high = (size_t)(c >> postfix), low = (size_t)(c & ((1 << postfix) - 1));
				size_t offset = ((2 + (high & 1)) << bits) - 4;

				distance = ((offset + W_ReadBits(&b->br, bits)) << postfix) + low + (size_t)direct + 1;
			}
			/* a distance read, not the last one again nor a word of the dictionary, is remembered */
			if (code != 0 && distance <= reach) {
				b->last = (b->last + 1) % W_BROTLI_RING;
				b->ring[b->last] = (unsigned)distance;
			}
		}
		if (distance > reach) {
			if (!dictionaryWord(b, copy, distance - reach - 1, end))
				goto done;
			continue;
		}
		if ((size_t)copy > end - b->size)
			goto done;
		{
			unsigned char *to = b->out + b->size;
			const unsigned char *from = to - distance;

			if (distance >= (size_t)copy)
				memcpy(to, from, (size_t)copy);
			else
				for (int i = 0; i < copy; i++)
					to[i] = from[i];
			b->size += (size_t)copy;
		}
	}
	ok = !b->br.failed;
done:
	for (int k = 0; k < 3; k++)
		freeBlocks(&kinds[k]);
	for (int t = 0; literalCodes && t < literalTrees; t++)
		W_FreePrefixCode(&literalCodes[t]);
	for (int t = 0; commandCodes && t < commands->types; t++)
		W_FreePrefixCode(&commandCodes[t]);
	for (int t = 0; distanceCodes && t < distanceTrees; t++)
		W_FreePrefixCode(&distanceCodes[t]);
	free(literalCodes);
	free(commandCodes);
	free(distanceCodes);
	free(literalMap);
	free(distanceMap);
	return ok;
}

/* the meta-blocks (9.2, 10); 0 when broken */
static int decode(Brotli *b, const W_PrefixCode *fixed)
{
	int wbits = readWindowBits(b), last = 0;

	if (wbits == 0)
		return 0;
	b->window = ((size_t)1 << wbits) - 16;
	while (!last) {
		int nibbles;
		size_t length = 0;

		if (b->br.failed)
			return 0;
		last = readBit(b);
		if (last && readBit(b))
			break;	/* ISLASTEMPTY */
		nibbles = (int)W_ReadBits(&b->br, 2);
		if (nibbles == 3) {
			/* metadata: skipped */
			int bytes;
			size_t skip = 0;

			if (readBit(b))
				return 0;
			bytes = (int)W_ReadBits(&b->br, 2);
			for (int i = 0; i < bytes; i++) {
				size_t byte = W_ReadBits(&b->br, 8);

				if (i + 1 == bytes && bytes > 1 && byte == 0)
					return 0;
				skip |= byte << (8 * i);
			}
			if (bytes)
				skip++;
			if (!alignToByte(b) || !readBytes(b, NULL, skip))
				return 0;
			continue;
		}
		nibbles += 4;
		for (int i = 0; i < nibbles; i++) {
			size_t nibble = W_ReadBits(&b->br, 4);

			if (i + 1 == nibbles && nibbles > 4 && nibble == 0)
				return 0;
			length |= nibble << (4 * i);
		}
		length++;
		if (!last && readBit(b)) {
			/* stored */
			if (!alignToByte(b) || !reserve(b, length) || !readBytes(b, b->out + b->size, length))
				return 0;
			b->size += length;
			continue;
		}
		if (!compressedMetaBlock(b, length, fixed))
			return 0;
	}
	/* the stream must be whole: nothing read past its end, the last byte's fill bits zeros */
	if (b->br.failed || bitPosition(b) > b->br.size * 8)
		return 0;
	return W_ReadBits(&b->br, b->br.count % 8) == 0;
}

unsigned char *WMBrotliDecode(const void *data, size_t size, size_t maxOut, size_t *outSize)
{
	Brotli b = { .br = { .data = data, .size = size }, .maxOut = maxOut };
	W_PrefixCode fixed = { .sorted = NULL };
	int ok;

	b.dictionaryOffset[0] = 0;
	for (int l = 0; l <= DICTIONARY_LENGTH_MAX; l++)
		b.dictionaryOffset[l + 1] =
			b.dictionaryOffset[l] + (l < DICTIONARY_LENGTH_MIN ? 0 : (unsigned)l << W_BrotliNDBits[l]);
	for (int i = 0; i < W_BROTLI_RING; i++)
		b.ring[i] = W_BrotliFirstDistances[i];
	b.last = W_BROTLI_RING - 1;
	ok = W_BuildPrefixCode(&fixed, W_BrotliCodeLengthLengths, W_BROTLI_CODE_LENGTH_SYMBOLS) && decode(&b, &fixed);
	W_FreePrefixCode(&fixed);
	if (!ok) {
		free(b.out);
		return NULL;
	}
	if (b.out == NULL)
		b.out = malloc(1);
	*outSize = b.size;
	return b.out;
}
