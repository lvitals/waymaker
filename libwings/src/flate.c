/*
 * flate.c -- CRC-32, Adler-32, deflate and inflate (RFC 1950, RFC 1951)
 *
 * Inflate reads the bits through a 64 bit buffer and decodes the Huffman
 * codes of up to FAST_BITS bits with one table lookup, the longer ones
 * with the canonical code walk of RFC 1951 3.2.2.
 *
 * Deflate finds repeated strings with hash chains over a 32 KiB window
 * (lazy matching from WMCompressDefault up), gathers the symbols of a
 * block, and writes each block in the cheapest of its three kinds:
 * stored, fixed codes or dynamic codes. Dynamic code lengths come from a
 * Huffman tree limited to the longest length deflate allows (the
 * overflow is moved down as zlib does it).
 *
 * The tables of lengths and distances are those of RFC 1951 3.2.5; the
 * fixed codes those of 3.2.6.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCompress.h>

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Checksums                                                          */
/* ------------------------------------------------------------------ */

#define CRC32_POLYNOMIAL 0xedb88320u	/* ISO 3309, bits reversed */
#define BYTE_VALUES 256
#define ADLER32_MODULUS 65521u	/* the largest prime below 65536 */
#define ADLER32_RUN 5552	/* the most bytes summed before a 32 bit sum can overflow (zlib's NMAX) */

static uint32_t crcTable[BYTE_VALUES];
static int crcTableReady;

static void makeCrcTable(void)
{
	uint32_t n;
	int bit;

	for (n = 0; n < BYTE_VALUES; n++) {
		uint32_t c = n;

		for (bit = 0; bit < 8; bit++)
			c = (c & 1) ? CRC32_POLYNOMIAL ^ (c >> 1) : c >> 1;
		crcTable[n] = c;
	}
	crcTableReady = 1;
}

uint32_t WMCrc32(uint32_t crc, const void *data, size_t size)
{
	const unsigned char *p = data;
	size_t i;

	if (!crcTableReady)
		makeCrcTable();
	crc = ~crc;
	for (i = 0; i < size; i++)
		crc = crcTable[(crc ^ p[i]) & 0xffu] ^ (crc >> 8);
	return ~crc;
}

uint32_t WMAdler32(uint32_t adler, const void *data, size_t size)
{
	const unsigned char *p = data;
	uint32_t a = adler & 0xffffu, b = adler >> 16;

	while (size > 0) {
		size_t run = size < ADLER32_RUN ? size : ADLER32_RUN;

		size -= run;
		while (run--) {
			a += *p++;
			b += a;
		}
		a %= ADLER32_MODULUS;
		b %= ADLER32_MODULUS;
	}
	return (b << 16) | a;
}

/* ------------------------------------------------------------------ */
/* The tables of RFC 1951                                             */
/* ------------------------------------------------------------------ */

#define MAX_CODE_BITS 15	/* the longest Huffman code */
#define MAX_CODE_LENGTH_BITS 7	/* the longest code of the code length alphabet */
#define LITERALS 256
#define END_OF_BLOCK 256
#define FIRST_LENGTH_CODE 257
#define LENGTH_CODES 29
#define LITLEN_CODES 286	/* literals, end of block, lengths */
#define FIXED_LITLEN_CODES 288	/* the fixed code also has two that never occur */
#define DIST_CODES 30
#define CODE_LENGTH_CODES 19
#define MIN_MATCH 3
#define MAX_MATCH 258
#define WINDOW_SIZE 32768
#define STORED_BLOCK_MAX 65535
#define BLOCK_STORED 0
#define BLOCK_FIXED 1
#define BLOCK_DYNAMIC 2
#define BLOCK_HEADER_BITS 3	/* BFINAL and BTYPE */

/* the code length alphabet: 16 repeats the last length, 17 and 18 repeat zero */
#define REPEAT_PREVIOUS 16
#define REPEAT_ZERO_SHORT 17
#define REPEAT_ZERO_LONG 18
#define REPEAT_PREVIOUS_MIN 3
#define REPEAT_PREVIOUS_MAX 6
#define REPEAT_ZERO_SHORT_MIN 3
#define REPEAT_ZERO_SHORT_MAX 10
#define REPEAT_ZERO_LONG_MIN 11
#define REPEAT_ZERO_LONG_MAX 138

static const unsigned short lengthBase[LENGTH_CODES] = {
	3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
	35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const unsigned char lengthExtra[LENGTH_CODES] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const unsigned short distBase[DIST_CODES] = {
	1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
	257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const unsigned char distExtra[DIST_CODES] = {
	0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};
/* the order the code length code lengths are sent in */
static const unsigned char codeLengthOrder[CODE_LENGTH_CODES] = {
	16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

/* the fixed literal/length code lengths, range by range (3.2.6) */
static const struct {
	unsigned short last;	/* the last symbol of the range */
	unsigned char bits;
} fixedLitLenRanges[] = { { 143, 8 }, { 255, 9 }, { 279, 7 }, { 287, 8 } };
#define FIXED_DIST_BITS 5

static void fixedLengths(unsigned char *litlen, unsigned char *dist)
{
	unsigned symbol = 0;
	size_t r;

	for (r = 0; r < sizeof(fixedLitLenRanges) / sizeof(fixedLitLenRanges[0]); r++)
		for (; symbol <= fixedLitLenRanges[r].last; symbol++)
			litlen[symbol] = fixedLitLenRanges[r].bits;
	for (symbol = 0; symbol < DIST_CODES; symbol++)
		dist[symbol] = FIXED_DIST_BITS;
}

/* a growing output buffer; failed once memory ran out */
typedef struct {
	unsigned char *data;
	size_t size, capacity;
	size_t limit;	/* 0: none */
	int failed;
} Output;

#define OUTPUT_FIRST_CAPACITY 4096

static int reserve(Output *o, size_t more)
{
	size_t capacity;
	unsigned char *grown;

	if (o->failed)
		return 0;
	if (o->size + more <= o->capacity)
		return 1;
	capacity = o->capacity ? o->capacity : OUTPUT_FIRST_CAPACITY;
	while (capacity < o->size + more)
		capacity *= 2;
	grown = realloc(o->data, capacity);
	if (grown == NULL) {
		o->failed = 1;
		return 0;
	}
	o->data = grown;
	o->capacity = capacity;
	return 1;
}

/* the buffer handed over (a valid pointer even when empty), or NULL after a failure */
static unsigned char *finishOutput(Output *o, size_t *size)
{
	if (o->failed) {
		free(o->data);
		return NULL;
	}
	if (o->data == NULL && (o->data = malloc(1)) == NULL)
		return NULL;
	*size = o->size;
	return o->data;
}

/* ------------------------------------------------------------------ */
/* Inflate                                                            */
/* ------------------------------------------------------------------ */

#define FAST_BITS 9	/* codes this long or shorter are decoded by one lookup */
#define FAST_SIZE (1u << FAST_BITS)
#define BIT_BUFFER_BITS 64
#define BYTE_BITS 8

typedef struct {
	unsigned short counts[MAX_CODE_BITS + 1];	/* codes of each length */
	unsigned short symbols[FIXED_LITLEN_CODES];	/* the symbols in code order */
	/* the codes of at most FAST_BITS, by their first FAST_BITS bits as read: symbol and length, 0 none */
	unsigned short fastSymbol[FAST_SIZE];
	unsigned char fastLength[FAST_SIZE];
} Decoder;

typedef struct {
	const unsigned char *in;
	size_t inSize, inPos;
	uint64_t bits;
	int bitCount;
	int paddingBits;	/* zero bits added past the end of the input, never to be taken */
	Output out;
	size_t stopAt;	/* WMInflatePrefix: stop once this much is out (0: never) */
	int error;
} Inflater;

static void refill(Inflater *s)
{
	while (s->bitCount <= BIT_BUFFER_BITS - BYTE_BITS) {
		uint64_t byte = 0;

		if (s->inPos < s->inSize)
			byte = s->in[s->inPos++];
		else
			s->paddingBits += BYTE_BITS;
		s->bits |= byte << s->bitCount;
		s->bitCount += BYTE_BITS;
	}
}

static unsigned peekBits(Inflater *s, int n)
{
	if (s->bitCount < n)
		refill(s);
	return (unsigned)(s->bits & ((1u << n) - 1));
}

static void dropBits(Inflater *s, int n)
{
	s->bits >>= n;
	s->bitCount -= n;
	if (s->bitCount < s->paddingBits)
		s->error = 1;	/* read past the end of the input */
}

static unsigned getBits(Inflater *s, int n)
{
	unsigned v;

	if (n == 0)
		return 0;
	v = peekBits(s, n);
	dropBits(s, n);
	return v;
}

static unsigned reverseBits(unsigned code, int length)
{
	unsigned r = 0;

	while (length--) {
		r = (r << 1) | (code & 1);
		code >>= 1;
	}
	return r;
}

/* the decoder of a canonical code given by its lengths; 0 when they are not a code */
static int buildDecoder(Decoder *d, const unsigned char *lengths, int n)
{
	unsigned short offsets[MAX_CODE_BITS + 1];
	unsigned code = 0;
	int i, len, left = 1;

	memset(d->counts, 0, sizeof(d->counts));
	memset(d->fastLength, 0, sizeof(d->fastLength));
	for (i = 0; i < n; i++)
		d->counts[lengths[i]]++;
	d->counts[0] = 0;
	for (len = 1; len <= MAX_CODE_BITS; len++) {
		left <<= 1;
		left -= d->counts[len];
		if (left < 0)
			return 0;	/* more codes than the lengths allow */
	}
	offsets[1] = 0;
	for (len = 1; len < MAX_CODE_BITS; len++)
		offsets[len + 1] = (unsigned short)(offsets[len] + d->counts[len]);
	for (i = 0; i < n; i++)
		if (lengths[i])
			d->symbols[offsets[lengths[i]]++] = (unsigned short)i;

	/* the short codes into the table: every entry whose first bits are the code */
	for (len = 1, i = 0; len <= FAST_BITS; len++) {
		int k;

		for (k = 0; k < d->counts[len]; k++, i++, code++) {
			unsigned entry;

			for (entry = reverseBits(code, len); entry < FAST_SIZE; entry += 1u << len) {
				d->fastSymbol[entry] = d->symbols[i];
				d->fastLength[entry] = (unsigned char)len;
			}
		}
		code <<= 1;
	}
	return 1;
}

/* the next symbol, -1 on a damaged stream */
static int decodeSymbol(Inflater *s, const Decoder *d)
{
	unsigned peek = peekBits(s, FAST_BITS);
	int code = 0, first = 0, index = 0, len;

	if (d->fastLength[peek]) {
		dropBits(s, d->fastLength[peek]);
		return s->error ? -1 : d->fastSymbol[peek];
	}
	/* a longer code: walked bit by bit (RFC 1951 3.2.2, codes in canonical order) */
	for (len = 1; len <= MAX_CODE_BITS; len++) {
		int count = d->counts[len];

		code |= (int)getBits(s, 1);
		if (s->error)
			return -1;
		if (code - count < first)
			return d->symbols[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	s->error = 1;
	return -1;
}

static int putByte(Inflater *s, unsigned char byte)
{
	if (s->out.limit && s->out.size >= s->out.limit) {
		s->error = 1;
		return 0;
	}
	if (!reserve(&s->out, 1)) {
		s->error = 1;
		return 0;
	}
	s->out.data[s->out.size++] = byte;
	return 1;
}

static int stopped(const Inflater *s)
{
	return s->stopAt && s->out.size >= s->stopAt;
}

static int inflateCodes(Inflater *s, const Decoder *litlen, const Decoder *dist)
{
	while (!stopped(s)) {
		int symbol = decodeSymbol(s, litlen);

		if (symbol < 0)
			return 0;
		if (symbol < LITERALS) {
			if (!putByte(s, (unsigned char)symbol))
				return 0;
		} else if (symbol == END_OF_BLOCK) {
			return 1;
		} else {
			int length, distance, code = symbol - FIRST_LENGTH_CODE;
			size_t from;

			if (code >= LENGTH_CODES)
				return 0;
			length = lengthBase[code] + (int)getBits(s, lengthExtra[code]);
			code = decodeSymbol(s, dist);
			if (code < 0 || code >= DIST_CODES)
				return 0;
			distance = distBase[code] + (int)getBits(s, distExtra[code]);
			if (s->error || (size_t)distance > s->out.size)
				return 0;
			from = s->out.size - (size_t)distance;
			while (length--)
				if (!putByte(s, s->out.data[from++]))
					return 0;
		}
	}
	return 1;
}

static int inflateStored(Inflater *s)
{
	unsigned length, complement;

	dropBits(s, s->bitCount % BYTE_BITS);	/* to the next byte boundary */
	length = getBits(s, 16);
	complement = getBits(s, 16);
	if (s->error || (length ^ 0xffffu) != complement)
		return 0;
	while (length-- && !stopped(s))
		if (!putByte(s, (unsigned char)getBits(s, BYTE_BITS)) || s->error)
			return 0;
	return 1;
}

static int inflateFixed(Inflater *s)
{
	static Decoder litlen, dist;
	static int ready;

	if (!ready) {
		unsigned char litlenLengths[FIXED_LITLEN_CODES], distLengths[DIST_CODES];

		fixedLengths(litlenLengths, distLengths);
		buildDecoder(&litlen, litlenLengths, FIXED_LITLEN_CODES);
		buildDecoder(&dist, distLengths, DIST_CODES);
		ready = 1;
	}
	return inflateCodes(s, &litlen, &dist);
}

static int inflateDynamic(Inflater *s)
{
	unsigned char lengths[LITLEN_CODES + DIST_CODES];
	Decoder codeLengths, litlen, dist;
	int nLitLen, nDist, nCodeLengths, i;

	nLitLen = (int)getBits(s, 5) + FIRST_LENGTH_CODE;
	nDist = (int)getBits(s, 5) + 1;
	nCodeLengths = (int)getBits(s, 4) + 4;
	if (s->error || nLitLen > LITLEN_CODES || nDist > DIST_CODES)
		return 0;
	memset(lengths, 0, sizeof(lengths));
	for (i = 0; i < nCodeLengths; i++)
		lengths[codeLengthOrder[i]] = (unsigned char)getBits(s, 3);
	if (!buildDecoder(&codeLengths, lengths, CODE_LENGTH_CODES))
		return 0;

	memset(lengths, 0, sizeof(lengths));
	for (i = 0; i < nLitLen + nDist;) {
		int symbol = decodeSymbol(s, &codeLengths), repeat, value = 0;

		if (symbol < 0)
			return 0;
		if (symbol < REPEAT_PREVIOUS) {
			lengths[i++] = (unsigned char)symbol;
			continue;
		}
		if (symbol == REPEAT_PREVIOUS) {
			if (i == 0)
				return 0;
			value = lengths[i - 1];
			repeat = REPEAT_PREVIOUS_MIN + (int)getBits(s, 2);
		} else if (symbol == REPEAT_ZERO_SHORT) {
			repeat = REPEAT_ZERO_SHORT_MIN + (int)getBits(s, 3);
		} else {
			repeat = REPEAT_ZERO_LONG_MIN + (int)getBits(s, 7);
		}
		if (s->error || i + repeat > nLitLen + nDist)
			return 0;
		while (repeat--)
			lengths[i++] = (unsigned char)value;
	}
	if (lengths[END_OF_BLOCK] == 0)
		return 0;
	if (!buildDecoder(&litlen, lengths, nLitLen) || !buildDecoder(&dist, lengths + nLitLen, nDist))
		return 0;
	return inflateCodes(s, &litlen, &dist);
}

/* the blocks of a stream until the last one (or until stopAt): 1 when all went well */
static int inflateBlocks(Inflater *s)
{
	int last;

	do {
		int ok, type;

		last = (int)getBits(s, 1);
		type = (int)getBits(s, 2);
		if (s->error)
			return 0;
		switch (type) {
		case BLOCK_STORED:
			ok = inflateStored(s);
			break;
		case BLOCK_FIXED:
			ok = inflateFixed(s);
			break;
		case BLOCK_DYNAMIC:
			ok = inflateDynamic(s);
			break;
		default:
			ok = 0;
		}
		if (!ok || s->error)
			return 0;
	} while (!last && !stopped(s));
	return 1;
}

/* the input bytes the stream took: those read less the whole bytes still in the bit buffer */
static size_t inputTaken(const Inflater *s)
{
	return s->inPos - (size_t)((s->bitCount - s->paddingBits) / BYTE_BITS);
}

unsigned char *WMInflate(const void *data, size_t size, size_t maxOut, size_t *outSize, size_t *consumed)
{
	Inflater s;

	memset(&s, 0, sizeof(s));
	s.in = data;
	s.inSize = size;
	s.out.limit = maxOut;
	if (!inflateBlocks(&s)) {
		free(s.out.data);
		return NULL;
	}
	if (consumed)
		*consumed = inputTaken(&s);
	return finishOutput(&s.out, outSize);
}

unsigned char *WMInflatePrefix(const void *data, size_t size, size_t count, size_t *outSize)
{
	Inflater s;

	memset(&s, 0, sizeof(s));
	s.in = data;
	s.inSize = size;
	s.stopAt = count;
	if (count == 0 || !inflateBlocks(&s)) {
		free(s.out.data);
		return NULL;
	}
	if (s.out.size > count)
		s.out.size = count;	/* a match may run past it */
	return finishOutput(&s.out, outSize);
}

/* ------------------------------------------------------------------ */
/* zlib streams                                                       */
/* ------------------------------------------------------------------ */

#define ZLIB_HEADER_SIZE 2
#define ZLIB_TRAILER_SIZE 4	/* the Adler-32, most significant byte first */
#define ZLIB_METHOD_DEFLATE 8
#define ZLIB_METHOD_MASK 0x0f
#define ZLIB_WINDOW_32K 7	/* CINFO: log2 of the window less 8 */
#define ZLIB_PRESET_DICTIONARY 0x20
#define ZLIB_CHECK_MODULUS 31	/* the header, as a 16 bit number, is a multiple of it */
#define ZLIB_LEVEL_SHIFT 6	/* FLEVEL, a hint for recompressors */

static uint32_t readBE32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void writeBE32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

unsigned char *WMZlibDecompress(const void *data, size_t size, size_t maxOut, size_t *outSize)
{
	const unsigned char *in = data;
	unsigned char *out;
	size_t consumed, produced;

	if (size < ZLIB_HEADER_SIZE + ZLIB_TRAILER_SIZE || (in[0] & ZLIB_METHOD_MASK) != ZLIB_METHOD_DEFLATE ||
	    ((unsigned)in[0] << 8 | in[1]) % ZLIB_CHECK_MODULUS != 0 || (in[1] & ZLIB_PRESET_DICTIONARY))
		return NULL;
	out = WMInflate(in + ZLIB_HEADER_SIZE, size - ZLIB_HEADER_SIZE, maxOut, &produced, &consumed);
	if (out == NULL)
		return NULL;
	if (ZLIB_HEADER_SIZE + consumed + ZLIB_TRAILER_SIZE > size ||
	    readBE32(in + ZLIB_HEADER_SIZE + consumed) != WMAdler32(WMAdler32Initial, out, produced)) {
		free(out);
		return NULL;
	}
	*outSize = produced;
	return out;
}

/* ------------------------------------------------------------------ */
/* Deflate: finding repeated strings                                  */
/* ------------------------------------------------------------------ */

#define HASH_BITS 15
#define HASH_SIZE (1u << HASH_BITS)
#define HASH_SHIFT 5	/* three shifts move a byte out of the hash: 3 * 5 >= HASH_BITS */
#define WINDOW_MASK (WINDOW_SIZE - 1)
#define NO_POSITION ((size_t)-1)
/* symbols gathered before a block is written: large enough for good codes, small enough to adapt */
#define BLOCK_SYMBOLS 16384

/* the search of a level (the values of zlib's levels 1, 6 and 9) */
typedef struct {
	int maxChain;	/* earlier strings of the same hash tried */
	int niceLength;	/* a match this long ends the search */
	int lazyLimit;	/* a match shorter than this is checked against the one a byte later (0: never) */
} SearchParameters;

static const SearchParameters searchOfLevel[] = {
	[WMCompressFastest] = { 4, 8, 0 },
	[WMCompressDefault] = { 128, 128, 16 },
	[WMCompressSmallest] = { 4096, MAX_MATCH, MAX_MATCH },
};

/* a symbol of a block: a literal (distance 0) or a match */
typedef struct {
	unsigned short litOrLength;
	unsigned short distance;
} Symbol;

typedef struct {
	const unsigned char *in;
	size_t size;
	SearchParameters search;
	size_t head[HASH_SIZE];
	size_t prev[WINDOW_SIZE];
	Symbol symbols[BLOCK_SYMBOLS];
	int symbolCount;
	size_t blockStart;	/* the first input byte of the block being gathered */
	size_t storedFrom;	/* blocks found cheapest stored, joined until another kind comes (NO_POSITION: none) */
	/* output */
	Output out;
	uint64_t bits;
	int bitCount;
} Deflater;

static unsigned hashAt(const unsigned char *p)
{
	return (((unsigned)p[0] << (2 * HASH_SHIFT)) ^ ((unsigned)p[1] << HASH_SHIFT) ^ p[2]) & (HASH_SIZE - 1);
}

static void insertString(Deflater *d, size_t pos)
{
	unsigned h;

	if (pos + MIN_MATCH > d->size)
		return;
	h = hashAt(d->in + pos);
	d->prev[pos & WINDOW_MASK] = d->head[h];
	d->head[h] = pos;
}

/* the longest earlier string matching the one at pos: its length (0: none of MIN_MATCH) and distance */
static int longestMatch(const Deflater *d, size_t pos, int *distance)
{
	size_t candidate, limit = d->size - pos < MAX_MATCH ? d->size - pos : MAX_MATCH;
	int chain = d->search.maxChain, best = 0;

	if (limit < MIN_MATCH)
		return 0;
	candidate = d->head[hashAt(d->in + pos)];
	while (candidate != NO_POSITION && candidate < pos && pos - candidate <= WINDOW_SIZE && chain-- > 0) {
		const unsigned char *a = d->in + pos, *b = d->in + candidate;
		size_t next;

		if (b[best] == a[best]) {	/* only a longer match matters: test its last byte first */
			size_t n = 0;

			while (n < limit && a[n] == b[n])
				n++;
			if ((int)n > best) {
				best = (int)n;
				*distance = (int)(pos - candidate);
				if (best >= d->search.niceLength || (size_t)best == limit)
					break;
			}
		}
		next = d->prev[candidate & WINDOW_MASK];
		if (next >= candidate)
			break;	/* a slot already reused by a later string */
		candidate = next;
	}
	return best >= MIN_MATCH ? best : 0;
}

/* ------------------------------------------------------------------ */
/* Deflate: Huffman codes                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	uint32_t frequency;
	unsigned short symbol;
} Leaf;

static int compareLeaves(const void *a, const void *b)
{
	const Leaf *x = a, *y = b;

	if (x->frequency != y->frequency)
		return x->frequency < y->frequency ? -1 : 1;
	return (int)x->symbol - (int)y->symbol;
}

/*
 * The code lengths (at most maxBits) of a Huffman code for n symbols of
 * the frequencies given. At least two symbols get a code, as zlib makes
 * sure, so that every decoder accepts the code.
 */
static void buildLengths(const uint32_t *frequencies, int n, int maxBits, unsigned char *lengths)
{
	Leaf leaves[FIXED_LITLEN_CODES];
	uint32_t weight[2 * FIXED_LITLEN_CODES];
	int parent[2 * FIXED_LITLEN_CODES], depth[2 * FIXED_LITLEN_CODES];
	int bitCount[MAX_CODE_BITS + 1];
	int count = 0, i, nextLeaf, nextNode, node, overflow = 0, bits;

	memset(lengths, 0, (size_t)n);
	for (i = 0; i < n; i++)
		if (frequencies[i]) {
			leaves[count].frequency = frequencies[i];
			leaves[count++].symbol = (unsigned short)i;
		}
	for (i = 0; count < 2 && i < n; i++)
		if (frequencies[i] == 0) {	/* too few used: an unused symbol gets a code too */
			leaves[count].frequency = 1;
			leaves[count++].symbol = (unsigned short)i;
		}
	qsort(leaves, (size_t)count, sizeof(Leaf), compareLeaves);

	/* the tree by the two queue method: leaves (sorted) and the nodes made from them (made in order) */
	for (i = 0; i < count; i++)
		weight[i] = leaves[i].frequency;
	nextLeaf = 0;
	nextNode = count;
	for (node = count; node < 2 * count - 1; node++) {
		int pick;

		for (pick = 0; pick < 2; pick++) {
			int child;

			if (nextLeaf < count && (nextNode >= node || weight[nextLeaf] <= weight[nextNode]))
				child = nextLeaf++;
			else
				child = nextNode++;
			parent[child] = node;
			weight[node] = pick ? weight[node] + weight[child] : weight[child];
		}
	}
	depth[2 * count - 2] = 0;
	for (node = 2 * count - 3; node >= 0; node--)
		depth[node] = depth[parent[node]] + 1;

	/* lengths over maxBits cut down, the codes that freed moved down a level (zlib's gen_bitlen) */
	memset(bitCount, 0, sizeof(bitCount));
	for (i = 0; i < count; i++) {
		if (depth[i] > maxBits) {
			depth[i] = maxBits;
			overflow++;
		}
		bitCount[depth[i]]++;
	}
	while (overflow > 0) {
		bits = maxBits - 1;
		while (bitCount[bits] == 0)
			bits--;
		bitCount[bits]--;
		bitCount[bits + 1] += 2;
		bitCount[maxBits]--;
		overflow -= 2;
	}
	/* the longest codes to the least frequent symbols */
	for (bits = maxBits, i = 0; bits > 0; bits--)
		for (node = bitCount[bits]; node > 0; node--)
			lengths[leaves[i++].symbol] = (unsigned char)bits;
}

/* the canonical codes of lengths, bits reversed as deflate sends them first bit first */
static void buildCodes(const unsigned char *lengths, int n, unsigned short *codes)
{
	unsigned short bitCount[MAX_CODE_BITS + 1], nextCode[MAX_CODE_BITS + 1];
	unsigned code = 0;
	int i, bits;

	memset(bitCount, 0, sizeof(bitCount));
	for (i = 0; i < n; i++)
		bitCount[lengths[i]]++;
	bitCount[0] = 0;
	for (bits = 1; bits <= MAX_CODE_BITS; bits++) {
		code = (code + bitCount[bits - 1]) << 1;
		nextCode[bits] = (unsigned short)code;
	}
	for (i = 0; i < n; i++)
		if (lengths[i])
			codes[i] = (unsigned short)reverseBits(nextCode[lengths[i]]++, lengths[i]);
}

/* ------------------------------------------------------------------ */
/* Deflate: writing blocks                                            */
/* ------------------------------------------------------------------ */

static void putBits(Deflater *d, unsigned value, int count)
{
	d->bits |= (uint64_t)value << d->bitCount;
	d->bitCount += count;
	while (d->bitCount >= BYTE_BITS) {
		if (reserve(&d->out, 1))
			d->out.data[d->out.size++] = (unsigned char)d->bits;
		d->bits >>= BYTE_BITS;
		d->bitCount -= BYTE_BITS;
	}
}

static void alignToByte(Deflater *d)
{
	if (d->bitCount > 0)
		putBits(d, 0, BYTE_BITS - d->bitCount);
}

static int lengthCode(int length)
{
	int code = LENGTH_CODES - 1;

	while (lengthBase[code] > length)
		code--;
	return code;
}

static int distanceCode(int distance)
{
	int low = 0, high = DIST_CODES - 1;

	while (low < high) {	/* the last base not above distance */
		int middle = (low + high + 1) / 2;

		if (distBase[middle] <= distance)
			low = middle;
		else
			high = middle - 1;
	}
	return low;
}

/* the codes a block is written with */
typedef struct {
	unsigned char litlenLengths[FIXED_LITLEN_CODES], distLengths[DIST_CODES];
	unsigned short litlenCodes[FIXED_LITLEN_CODES], distCodes[DIST_CODES];
} BlockCodes;

static void prepareCodes(BlockCodes *c)
{
	buildCodes(c->litlenLengths, FIXED_LITLEN_CODES, c->litlenCodes);
	buildCodes(c->distLengths, DIST_CODES, c->distCodes);
}

/* the bits the symbols of the block take with these codes */
static size_t symbolBits(const Deflater *d, const BlockCodes *c)
{
	size_t total = c->litlenLengths[END_OF_BLOCK];
	int i;

	for (i = 0; i < d->symbolCount; i++) {
		const Symbol *s = &d->symbols[i];

		if (s->distance == 0) {
			total += c->litlenLengths[s->litOrLength];
		} else {
			int lc = lengthCode(s->litOrLength), dc = distanceCode(s->distance);

			total += c->litlenLengths[FIRST_LENGTH_CODE + lc] + lengthExtra[lc];
			total += c->distLengths[dc] + distExtra[dc];
		}
	}
	return total;
}

static void writeSymbols(Deflater *d, const BlockCodes *c)
{
	int i;

	for (i = 0; i < d->symbolCount; i++) {
		const Symbol *s = &d->symbols[i];

		if (s->distance == 0) {
			putBits(d, c->litlenCodes[s->litOrLength], c->litlenLengths[s->litOrLength]);
		} else {
			int lc = lengthCode(s->litOrLength), dc = distanceCode(s->distance);

			putBits(d, c->litlenCodes[FIRST_LENGTH_CODE + lc], c->litlenLengths[FIRST_LENGTH_CODE + lc]);
			putBits(d, (unsigned)(s->litOrLength - lengthBase[lc]), lengthExtra[lc]);
			putBits(d, c->distCodes[dc], c->distLengths[dc]);
			putBits(d, (unsigned)(s->distance - distBase[dc]), distExtra[dc]);
		}
	}
	putBits(d, c->litlenCodes[END_OF_BLOCK], c->litlenLengths[END_OF_BLOCK]);
}

/* one run of the code length alphabet: a symbol and the value of its extra bits */
typedef struct {
	unsigned char symbol, extra;
} LengthRun;

/* the lengths of both codes, run length coded with symbols 16, 17 and 18 */
static int encodeLengths(const unsigned char *lengths, int n, LengthRun *runs)
{
	int i = 0, count = 0;

	while (i < n) {
		int value = lengths[i], run = 1;

		while (i + run < n && lengths[i + run] == value)
			run++;
		if (value == 0 && run >= REPEAT_ZERO_SHORT_MIN) {
			int take = run < REPEAT_ZERO_LONG_MAX ? run : REPEAT_ZERO_LONG_MAX;

			if (take >= REPEAT_ZERO_LONG_MIN) {
				runs[count].symbol = REPEAT_ZERO_LONG;
				runs[count++].extra = (unsigned char)(take - REPEAT_ZERO_LONG_MIN);
			} else {
				runs[count].symbol = REPEAT_ZERO_SHORT;
				runs[count++].extra = (unsigned char)(take - REPEAT_ZERO_SHORT_MIN);
			}
			i += take;
		} else if (value != 0 && run > REPEAT_PREVIOUS_MIN) {
			/* the length once, then repeats of it */
			int take = run - 1 < REPEAT_PREVIOUS_MAX ? run - 1 : REPEAT_PREVIOUS_MAX;

			runs[count].symbol = (unsigned char)value;
			runs[count++].extra = 0;
			runs[count].symbol = REPEAT_PREVIOUS;
			runs[count++].extra = (unsigned char)(take - REPEAT_PREVIOUS_MIN);
			i += 1 + take;
		} else {
			runs[count].symbol = (unsigned char)value;
			runs[count++].extra = 0;
			i++;
		}
	}
	return count;
}

static int repeatExtraBits(int symbol)
{
	switch (symbol) {
	case REPEAT_PREVIOUS:
		return 2;
	case REPEAT_ZERO_SHORT:
		return 3;
	case REPEAT_ZERO_LONG:
		return 7;
	default:
		return 0;
	}
}

/* everything a dynamic block's header holds */
typedef struct {
	int nLitLen, nDist, nCodeLengths;
	LengthRun runs[LITLEN_CODES + DIST_CODES];
	int runCount;
	unsigned char codeLengthLengths[CODE_LENGTH_CODES];
	unsigned short codeLengthCodes[CODE_LENGTH_CODES];
} DynamicHeader;

/* the dynamic codes of the block and the header that sends them; its size in bits */
static size_t planDynamic(const Deflater *d, BlockCodes *c, DynamicHeader *h)
{
	uint32_t litlenFreq[FIXED_LITLEN_CODES] = { 0 }, distFreq[DIST_CODES] = { 0 };
	uint32_t codeLengthFreq[CODE_LENGTH_CODES] = { 0 };
	unsigned char both[LITLEN_CODES + DIST_CODES];
	size_t bits;
	int i;

	for (i = 0; i < d->symbolCount; i++) {
		const Symbol *s = &d->symbols[i];

		if (s->distance == 0) {
			litlenFreq[s->litOrLength]++;
		} else {
			litlenFreq[FIRST_LENGTH_CODE + lengthCode(s->litOrLength)]++;
			distFreq[distanceCode(s->distance)]++;
		}
	}
	litlenFreq[END_OF_BLOCK] = 1;
	memset(c->litlenLengths, 0, sizeof(c->litlenLengths));
	buildLengths(litlenFreq, LITLEN_CODES, MAX_CODE_BITS, c->litlenLengths);
	buildLengths(distFreq, DIST_CODES, MAX_CODE_BITS, c->distLengths);
	prepareCodes(c);

	for (h->nLitLen = LITLEN_CODES; h->nLitLen > FIRST_LENGTH_CODE && c->litlenLengths[h->nLitLen - 1] == 0;)
		h->nLitLen--;
	for (h->nDist = DIST_CODES; h->nDist > 1 && c->distLengths[h->nDist - 1] == 0;)
		h->nDist--;
	memcpy(both, c->litlenLengths, (size_t)h->nLitLen);
	memcpy(both + h->nLitLen, c->distLengths, (size_t)h->nDist);
	h->runCount = encodeLengths(both, h->nLitLen + h->nDist, h->runs);
	for (i = 0; i < h->runCount; i++)
		codeLengthFreq[h->runs[i].symbol]++;
	buildLengths(codeLengthFreq, CODE_LENGTH_CODES, MAX_CODE_LENGTH_BITS, h->codeLengthLengths);
	buildCodes(h->codeLengthLengths, CODE_LENGTH_CODES, h->codeLengthCodes);
	for (h->nCodeLengths = CODE_LENGTH_CODES;
	     h->nCodeLengths > 4 && h->codeLengthLengths[codeLengthOrder[h->nCodeLengths - 1]] == 0;)
		h->nCodeLengths--;

	bits = 5 + 5 + 4 + 3 * (size_t)h->nCodeLengths;	/* HLIT, HDIST, HCLEN and the code length code */
	for (i = 0; i < h->runCount; i++)
		bits += h->codeLengthLengths[h->runs[i].symbol] + (size_t)repeatExtraBits(h->runs[i].symbol);
	return bits;
}

static void writeDynamicHeader(Deflater *d, const DynamicHeader *h)
{
	int i;

	putBits(d, (unsigned)(h->nLitLen - FIRST_LENGTH_CODE), 5);
	putBits(d, (unsigned)(h->nDist - 1), 5);
	putBits(d, (unsigned)(h->nCodeLengths - 4), 4);
	for (i = 0; i < h->nCodeLengths; i++)
		putBits(d, h->codeLengthLengths[codeLengthOrder[i]], 3);
	for (i = 0; i < h->runCount; i++) {
		const LengthRun *r = &h->runs[i];

		putBits(d, h->codeLengthCodes[r->symbol], h->codeLengthLengths[r->symbol]);
		putBits(d, r->extra, repeatExtraBits(r->symbol));
	}
}

static void writeStored(Deflater *d, size_t start, size_t end, int final)
{
	do {
		size_t n = end - start < STORED_BLOCK_MAX ? end - start : STORED_BLOCK_MAX;
		int last = final && start + n == end;

		putBits(d, (unsigned)last, 1);
		putBits(d, BLOCK_STORED, 2);
		alignToByte(d);
		putBits(d, (unsigned)n, 16);
		putBits(d, (unsigned)n ^ 0xffffu, 16);
		if (reserve(&d->out, n)) {
			memcpy(d->out.data + d->out.size, d->in + start, n);
			d->out.size += n;
		}
		start += n;
	} while (start < end);
}

/* the stored blocks kept back, up to end */
static void flushStored(Deflater *d, size_t end, int final)
{
	if (d->storedFrom == NO_POSITION)
		return;
	writeStored(d, d->storedFrom, end, final);
	d->storedFrom = NO_POSITION;
}

/* the gathered symbols written as one block (several if stored), of the cheapest kind */
static void writeBlock(Deflater *d, size_t end, int final)
{
	static BlockCodes fixed;
	static int fixedReady;
	BlockCodes dynamic;
	DynamicHeader header;
	size_t dynamicBits, fixedBits, storedBits, rawBytes = end - d->blockStart;
	size_t storedBlocks = rawBytes / STORED_BLOCK_MAX + 1;

	if (!fixedReady) {
		fixedLengths(fixed.litlenLengths, fixed.distLengths);
		prepareCodes(&fixed);
		fixedReady = 1;
	}
	dynamicBits = BLOCK_HEADER_BITS + planDynamic(d, &dynamic, &header) + symbolBits(d, &dynamic);
	fixedBits = BLOCK_HEADER_BITS + symbolBits(d, &fixed);
	/* each stored block: its header, up to a byte of alignment, LEN and NLEN, the bytes */
	storedBits = storedBlocks * (BLOCK_HEADER_BITS + (BYTE_BITS - 1) + 32) + rawBytes * BYTE_BITS;

	if (storedBits < dynamicBits && storedBits < fixedBits) {
		/* kept back: stored blocks side by side are written as one run of 64 KiB blocks */
		if (d->storedFrom == NO_POSITION)
			d->storedFrom = d->blockStart;
		if (final)
			flushStored(d, end, 1);
	} else {
		flushStored(d, d->blockStart, 0);
		putBits(d, (unsigned)final, 1);
		if (fixedBits <= dynamicBits) {
			putBits(d, BLOCK_FIXED, 2);
			writeSymbols(d, &fixed);
		} else {
			putBits(d, BLOCK_DYNAMIC, 2);
			writeDynamicHeader(d, &header);
			writeSymbols(d, &dynamic);
		}
	}
	d->symbolCount = 0;
	d->blockStart = end;
}

static void addSymbol(Deflater *d, int litOrLength, int distance)
{
	d->symbols[d->symbolCount].litOrLength = (unsigned short)litOrLength;
	d->symbols[d->symbolCount].distance = (unsigned short)distance;
	d->symbolCount++;
}

unsigned char *WMDeflate(const void *data, size_t size, WMCompressLevel level, size_t *outSize)
{
	Deflater *d = malloc(sizeof(Deflater));
	unsigned char *result;
	size_t pos = 0, i;

	if (d == NULL)
		return NULL;
	if ((unsigned)level >= sizeof(searchOfLevel) / sizeof(searchOfLevel[0]))
		level = WMCompressDefault;
	memset(&d->out, 0, sizeof(d->out));
	d->in = data;
	d->size = size;
	d->search = searchOfLevel[level];
	d->symbolCount = 0;
	d->blockStart = 0;
	d->storedFrom = NO_POSITION;
	d->bits = 0;
	d->bitCount = 0;
	for (i = 0; i < HASH_SIZE; i++)
		d->head[i] = NO_POSITION;

	while (pos < size) {
		int distance = 0, length = longestMatch(d, pos, &distance);

		if (length && length < d->search.lazyLimit && pos + 1 < size) {
			int laterDistance = 0, later;

			insertString(d, pos);
			later = longestMatch(d, pos + 1, &laterDistance);
			if (later > length) {
				addSymbol(d, d->in[pos], 0);	/* the better match starts a byte later */
				pos++;
				length = 0;
			} else {
				for (i = 1; i < (size_t)length; i++)
					insertString(d, pos + i);
				addSymbol(d, length, distance);
				pos += (size_t)length;
			}
		} else if (length) {
			for (i = 0; i < (size_t)length; i++)
				insertString(d, pos + i);
			addSymbol(d, length, distance);
			pos += (size_t)length;
		} else {
			insertString(d, pos);
			addSymbol(d, d->in[pos], 0);
			pos++;
		}
		if (d->symbolCount == BLOCK_SYMBOLS)
			writeBlock(d, pos, pos == size);
	}
	if (d->symbolCount > 0 || size == 0)
		writeBlock(d, pos, 1);
	alignToByte(d);
	result = finishOutput(&d->out, outSize);
	free(d);
	return result;
}

unsigned char *WMZlibCompress(const void *data, size_t size, WMCompressLevel level, size_t *outSize)
{
	/* FLEVEL by level: 0 fastest, 2 default, 3 smallest */
	static const unsigned char levelHint[] = {
		[WMCompressFastest] = 0, [WMCompressDefault] = 2, [WMCompressSmallest] = 3
	};
	unsigned char *deflated, *out;
	size_t deflatedSize;
	unsigned header;

	if ((unsigned)level >= sizeof(levelHint))
		level = WMCompressDefault;
	deflated = WMDeflate(data, size, level, &deflatedSize);
	if (deflated == NULL)
		return NULL;
	out = malloc(ZLIB_HEADER_SIZE + deflatedSize + ZLIB_TRAILER_SIZE);
	if (out == NULL) {
		free(deflated);
		return NULL;
	}
	header = (ZLIB_WINDOW_32K << 12) | (ZLIB_METHOD_DEFLATE << 8) | ((unsigned)levelHint[level] << ZLIB_LEVEL_SHIFT);
	header += (ZLIB_CHECK_MODULUS - header % ZLIB_CHECK_MODULUS) % ZLIB_CHECK_MODULUS;
	out[0] = (unsigned char)(header >> 8);
	out[1] = (unsigned char)header;
	memcpy(out + ZLIB_HEADER_SIZE, deflated, deflatedSize);
	writeBE32(out + ZLIB_HEADER_SIZE + deflatedSize, WMAdler32(WMAdler32Initial, data, size));
	free(deflated);
	*outSize = ZLIB_HEADER_SIZE + deflatedSize + ZLIB_TRAILER_SIZE;
	return out;
}
