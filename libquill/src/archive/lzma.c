/*
 * lzma.c -- LZMA and LZMA2, decoded and encoded
 *
 * LZMA is a dictionary coder: each step is a literal byte, a match (a
 * length and a new distance) or a repeated match (a length and one of the
 * four distances used last). Every bit goes through a binary range coder
 * whose probabilities adapt as it goes; the context of each bit (the
 * state of the last steps, the position, the previous byte) picks its
 * probability. The structure and names follow the LZMA specification of
 * the LZMA SDK (lzma-specification.txt).
 *
 * LZMA2 cuts an LZMA stream into chunks, each either LZMA data or stored
 * bytes, and lets a chunk reset the dictionary, the state or the
 * properties (the xz file format, section 5.3.2, and 7zFormat.txt).
 *
 * The decoder writes into the whole output, which is its dictionary: the
 * caller always knows the size (7z keeps it beside each stream). The
 * encoder finds matches with hash chains over the dictionary, prefers the
 * cheaper repeated distances, and looks one byte ahead from
 * SXCompressDefault up.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Quill/QLArchive.h>	/* the LZMA functions */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* The model                                                          */
/* ------------------------------------------------------------------ */

#define BYTE_BITS 8
#define BYTE_SYMBOLS (1u << BYTE_BITS)

#define PROB_BITS 11		/* a probability is a fraction of 2^11 */
#define PROB_ONE (1u << PROB_BITS)
#define PROB_INITIAL (PROB_ONE / 2)
#define PROB_MOVE_BITS 5	/* how fast a probability adapts */

#define RANGE_SHIFT 24
#define RANGE_TOP (1u << RANGE_SHIFT)	/* below it, the range takes another byte */
#define RANGE_CODER_BYTES 5	/* a zero byte, then the four bytes of the code */

/* the properties byte: (pb * 5 + lp) * 9 + lc */
#define LC_VALUES 9
#define LP_VALUES 5
#define PB_VALUES 5
#define PROPERTIES_LIMIT (PB_VALUES * LP_VALUES * LC_VALUES)
#define DICTIONARY_MIN (1u << 12)	/* the smallest dictionary the SDK writes */

#define STATES 12
#define LITERAL_STATES 7	/* the states below it follow a literal */
#define STATE_MATCH_AFTER_LITERAL 7
#define STATE_REP_AFTER_LITERAL 8
#define STATE_SHORTREP_AFTER_LITERAL 9
#define STATE_MATCH_AFTER_MATCH 10
#define STATE_NONLITERAL_AFTER_MATCH 11
#define REPS 4			/* the distances remembered */

#define POS_BITS_MAX 4
#define POS_STATES_MAX (1u << POS_BITS_MAX)
#define LITERAL_CODER_SIZE 0x300	/* a plain tree of 256 and two matched trees of 256 */

#define LEN_LOW_BITS 3
#define LEN_MID_BITS 3
#define LEN_HIGH_BITS 8
#define LEN_LOW_SYMBOLS (1u << LEN_LOW_BITS)
#define LEN_MID_SYMBOLS (1u << LEN_MID_BITS)
#define LEN_HIGH_SYMBOLS (1u << LEN_HIGH_BITS)
#define MATCH_MIN_LEN 2
#define MATCH_MAX_LEN (MATCH_MIN_LEN + LEN_LOW_SYMBOLS + LEN_MID_SYMBOLS + LEN_HIGH_SYMBOLS - 1)

#define LEN_TO_POS_STATES 4	/* lengths 2, 3, 4 and 5 or more have their own slot trees */
#define POS_SLOT_BITS 6
#define START_POS_MODEL_INDEX 4	/* slots below it are the distance itself */
#define END_POS_MODEL_INDEX 14	/* slots from it on send their middle bits direct */
#define FULL_DISTANCES (1u << (END_POS_MODEL_INDEX >> 1))
#define ALIGN_BITS 4
#define ALIGN_SIZE (1u << ALIGN_BITS)
#define END_MARKER_DISTANCE UINT32_MAX

typedef uint16_t Prob;

typedef struct {
	Prob choice, choice2;
	Prob low[POS_STATES_MAX][LEN_LOW_SYMBOLS];
	Prob mid[POS_STATES_MAX][LEN_MID_SYMBOLS];
	Prob high[LEN_HIGH_SYMBOLS];
} LenModel;

typedef struct {
	unsigned lc, lp, pb;	/* literal context bits, literal position bits, position bits */
} Properties;

typedef struct {
	Properties p;
	Prob isMatch[STATES][POS_STATES_MAX];
	Prob isRep[STATES], isRepG0[STATES], isRepG1[STATES], isRepG2[STATES];
	Prob isRep0Long[STATES][POS_STATES_MAX];
	Prob posSlot[LEN_TO_POS_STATES][1u << POS_SLOT_BITS];
	Prob posSpecial[1 + FULL_DISTANCES - END_POS_MODEL_INDEX];
	Prob align[ALIGN_SIZE];
	LenModel len, repLen;
	Prob *literal;		/* LITERAL_CODER_SIZE for each literal context */
	unsigned state;
	uint32_t rep[REPS];	/* the last distances, less one */
} Coder;

static void fillProbs(Prob *probs, size_t count)
{
	for (size_t i = 0; i < count; i++)
		probs[i] = PROB_INITIAL;
}

#define FILL_PROBS(array) fillProbs((Prob *)(array), sizeof(array) / sizeof(Prob))

static size_t literalProbs(const Properties *p)
{
	return (size_t)LITERAL_CODER_SIZE << (p->lc + p->lp);
}

/* the state, the distances and every probability back to the start */
static void resetCoder(Coder *c)
{
	FILL_PROBS(c->isMatch);
	FILL_PROBS(c->isRep);
	FILL_PROBS(c->isRepG0);
	FILL_PROBS(c->isRepG1);
	FILL_PROBS(c->isRepG2);
	FILL_PROBS(c->isRep0Long);
	FILL_PROBS(c->posSlot);
	FILL_PROBS(c->posSpecial);
	FILL_PROBS(c->align);
	fillProbs((Prob *)&c->len, sizeof c->len / sizeof(Prob));
	fillProbs((Prob *)&c->repLen, sizeof c->repLen / sizeof(Prob));
	fillProbs(c->literal, literalProbs(&c->p));
	c->state = 0;
	memset(c->rep, 0, sizeof c->rep);
}

static int parseProperties(unsigned byte, Properties *p)
{
	if (byte >= PROPERTIES_LIMIT)
		return 0;
	p->lc = byte % LC_VALUES;
	byte /= LC_VALUES;
	p->lp = byte % LP_VALUES;
	p->pb = byte / LP_VALUES;
	return 1;
}

static unsigned stateAfterLiteral(unsigned state)
{
	/* 0-3 stay at 0; 4-9 go back three; 10 and 11 go back six (the specification's UpdateState_Literal) */
	if (state < 4)
		return 0;
	if (state < 10)
		return state - 3;
	return state - 6;
}

static unsigned distanceLenState(unsigned len)
{
	return len < LEN_TO_POS_STATES - 1 ? len : LEN_TO_POS_STATES - 1;
}

/* the literal probabilities of a position, from its low bits and the byte before it */
static Prob *literalContext(Coder *c, size_t position, unsigned previous)
{
	size_t lpMask = ((size_t)1 << c->p.lp) - 1;
	size_t context = ((position & lpMask) << c->p.lc) + (previous >> (BYTE_BITS - c->p.lc));

	return c->literal + LITERAL_CODER_SIZE * context;
}

/* ------------------------------------------------------------------ */
/* Decoding                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned char *in;
	size_t size, at;
	uint32_t range, code;
	int overrun;		/* asked for bytes past the end */
} RangeDecoder;

static int startRangeDecoder(RangeDecoder *rd, const unsigned char *in, size_t size)
{
	if (size < RANGE_CODER_BYTES || in[0] != 0)
		return 0;
	rd->in = in;
	rd->size = size;
	rd->range = UINT32_MAX;
	rd->code = 0;
	for (rd->at = 1; rd->at < RANGE_CODER_BYTES; rd->at++)
		rd->code = (rd->code << BYTE_BITS) | in[rd->at];
	rd->overrun = 0;
	return rd->code != rd->range;
}

static void normalizeDecoder(RangeDecoder *rd)
{
	if (rd->range >= RANGE_TOP)
		return;
	rd->range <<= BYTE_BITS;
	rd->code <<= BYTE_BITS;
	if (rd->at < rd->size)
		rd->code |= rd->in[rd->at++];
	else
		rd->overrun = 1;
}

static unsigned decodeBit(RangeDecoder *rd, Prob *p)
{
	uint32_t bound = (rd->range >> PROB_BITS) * *p;
	unsigned bit;

	if (rd->code < bound) {
		rd->range = bound;
		*p += (PROB_ONE - *p) >> PROB_MOVE_BITS;
		bit = 0;
	} else {
		rd->range -= bound;
		rd->code -= bound;
		*p -= *p >> PROB_MOVE_BITS;
		bit = 1;
	}
	normalizeDecoder(rd);
	return bit;
}

/* bits of even probability, most significant first */
static uint32_t decodeDirect(RangeDecoder *rd, unsigned count)
{
	uint32_t value = 0;

	while (count--) {
		unsigned bit;

		rd->range >>= 1;
		bit = rd->code >= rd->range;
		if (bit)
			rd->code -= rd->range;
		value = (value << 1) | bit;
		normalizeDecoder(rd);
	}
	return value;
}

/* a symbol of `bits` bits through a tree of probabilities, most significant bit first */
static unsigned decodeTree(RangeDecoder *rd, Prob *probs, unsigned bits)
{
	unsigned m = 1;

	for (unsigned i = 0; i < bits; i++)
		m = (m << 1) | decodeBit(rd, &probs[m]);
	return m - (1u << bits);
}

/* the same, least significant bit first */
static unsigned decodeReverse(RangeDecoder *rd, Prob *probs, unsigned bits)
{
	unsigned m = 1, symbol = 0;

	for (unsigned i = 0; i < bits; i++) {
		unsigned bit = decodeBit(rd, &probs[m]);

		m = (m << 1) | bit;
		symbol |= bit << i;
	}
	return symbol;
}

static unsigned decodeLen(RangeDecoder *rd, LenModel *l, unsigned posState)
{
	if (!decodeBit(rd, &l->choice))
		return decodeTree(rd, l->low[posState], LEN_LOW_BITS);
	if (!decodeBit(rd, &l->choice2))
		return LEN_LOW_SYMBOLS + decodeTree(rd, l->mid[posState], LEN_MID_BITS);
	return LEN_LOW_SYMBOLS + LEN_MID_SYMBOLS + decodeTree(rd, l->high, LEN_HIGH_BITS);
}

static uint32_t decodeDistance(RangeDecoder *rd, Coder *c, unsigned len)
{
	unsigned slot = decodeTree(rd, c->posSlot[distanceLenState(len)], POS_SLOT_BITS);
	unsigned footerBits;
	uint32_t distance;

	if (slot < START_POS_MODEL_INDEX)
		return slot;
	footerBits = (slot >> 1) - 1;
	distance = (uint32_t)(2 | (slot & 1)) << footerBits;
	if (slot < END_POS_MODEL_INDEX)
		return distance + decodeReverse(rd, c->posSpecial + distance - slot, footerBits);
	distance += decodeDirect(rd, footerBits - ALIGN_BITS) << ALIGN_BITS;
	return distance + decodeReverse(rd, c->align, ALIGN_BITS);
}

typedef struct {
	unsigned char *data;
	size_t size;		/* all of the output */
	size_t pos;
	size_t start;		/* where the dictionary was last reset */
} Window;

/* symbols decoded until the window reaches `end`; 0 when the stream is damaged */
static int decodeSymbols(Coder *c, RangeDecoder *rd, Window *w, size_t end)
{
	size_t pbMask = ((size_t)1 << c->p.pb) - 1;

	while (w->pos < end) {
		size_t filled = w->pos - w->start;
		unsigned posState = filled & pbMask;
		unsigned state = c->state;
		unsigned len;

		if (rd->overrun)
			return 0;
		if (!decodeBit(rd, &c->isMatch[state][posState])) {
			Prob *probs = literalContext(c, filled, filled ? w->data[w->pos - 1] : 0);
			unsigned symbol = 1;

			if (state >= LITERAL_STATES) {
				unsigned matchByte;

				if (c->rep[0] >= filled)
					return 0;
				matchByte = w->data[w->pos - c->rep[0] - 1];
				do {
					unsigned matchBit = (matchByte >> (BYTE_BITS - 1)) & 1;
					unsigned bit;

					matchByte <<= 1;
					bit = decodeBit(rd, &probs[((1 + matchBit) << BYTE_BITS) + symbol]);
					symbol = (symbol << 1) | bit;
					if (bit != matchBit)
						break;
				} while (symbol < BYTE_SYMBOLS);
			}
			while (symbol < BYTE_SYMBOLS)
				symbol = (symbol << 1) | decodeBit(rd, &probs[symbol]);
			w->data[w->pos++] = (unsigned char)(symbol - BYTE_SYMBOLS);
			c->state = stateAfterLiteral(state);
			continue;
		}
		if (decodeBit(rd, &c->isRep[state])) {
			if (filled == 0)
				return 0;
			if (!decodeBit(rd, &c->isRepG0[state])) {
				if (!decodeBit(rd, &c->isRep0Long[state][posState])) {
					/* a "short rep": one byte at the last distance */
					if (c->rep[0] >= filled)
						return 0;
					c->state = state < LITERAL_STATES ? STATE_SHORTREP_AFTER_LITERAL
									  : STATE_NONLITERAL_AFTER_MATCH;
					w->data[w->pos] = w->data[w->pos - c->rep[0] - 1];
					w->pos++;
					continue;
				}
			} else {
				uint32_t distance;

				if (!decodeBit(rd, &c->isRepG1[state])) {
					distance = c->rep[1];
				} else {
					if (!decodeBit(rd, &c->isRepG2[state])) {
						distance = c->rep[2];
					} else {
						distance = c->rep[3];
						c->rep[3] = c->rep[2];
					}
					c->rep[2] = c->rep[1];
				}
				c->rep[1] = c->rep[0];
				c->rep[0] = distance;
			}
			len = decodeLen(rd, &c->repLen, posState);
			c->state = state < LITERAL_STATES ? STATE_REP_AFTER_LITERAL : STATE_NONLITERAL_AFTER_MATCH;
		} else {
			memmove(c->rep + 1, c->rep, (REPS - 1) * sizeof c->rep[0]);
			len = decodeLen(rd, &c->len, posState);
			c->state = state < LITERAL_STATES ? STATE_MATCH_AFTER_LITERAL : STATE_MATCH_AFTER_MATCH;
			c->rep[0] = decodeDistance(rd, c, len);
			if (c->rep[0] == END_MARKER_DISTANCE)
				return 0;	/* an end marker before the size the caller knows */
		}
		len += MATCH_MIN_LEN;
		if (c->rep[0] >= filled || len > end - w->pos)
			return 0;
		for (unsigned i = 0; i < len; i++, w->pos++)
			w->data[w->pos] = w->data[w->pos - c->rep[0] - 1];
	}
	return !rd->overrun;
}

static unsigned char *newOutput(size_t outSize)
{
	return malloc(outSize ? outSize : 1);
}

unsigned char *QLLzmaDecode(const unsigned char properties[QLLzmaPropertiesSize], const void *data, size_t size,
			    size_t outSize)
{
	Coder c;
	RangeDecoder rd;
	Window w = { NULL, outSize, 0, 0 };
	int ok;

	if (!parseProperties(properties[0], &c.p))
		return NULL;
	if ((w.data = newOutput(outSize)) == NULL)
		return NULL;
	if (outSize == 0)
		return w.data;
	if ((c.literal = malloc(literalProbs(&c.p) * sizeof(Prob))) == NULL) {
		free(w.data);
		return NULL;
	}
	resetCoder(&c);
	ok = startRangeDecoder(&rd, data, size) && decodeSymbols(&c, &rd, &w, outSize);
	free(c.literal);
	if (!ok) {
		free(w.data);
		return NULL;
	}
	return w.data;
}

/* LZMA2 control bytes (xz file format 5.3.2) */
#define LZMA2_END 0x00
#define LZMA2_STORED_DICTIONARY_RESET 0x01
#define LZMA2_STORED 0x02
#define LZMA2_LZMA 0x80
#define LZMA2_RESET_SHIFT 5
#define LZMA2_RESET_MASK 0x03
#define LZMA2_RESET_STATE 1
#define LZMA2_RESET_PROPERTIES 2
#define LZMA2_RESET_DICTIONARY 3
#define LZMA2_UNPACKED_HIGH_MASK 0x1f
#define LZMA2_UNPACKED_HIGH_SHIFT 16
#define LZMA2_STORED_HEADER 2	/* the size less one, most significant byte first */
#define LZMA2_LZMA_HEADER 4	/* the low 16 bits of the unpacked size less one, the packed size less one */
#define LZMA2_LC_LP_MAX 4	/* LZMA2 limits lc + lp */
#define LZMA2_DICTIONARY_PROPERTY_MAX 40

static size_t readBE16(const unsigned char *p)
{
	return ((size_t)p[0] << BYTE_BITS) | p[1];
}

static int decodeLzma2(Coder *c, const unsigned char *in, size_t size, Window *w)
{
	int needDictionary = 1, needProperties = 1;
	size_t at = 0;

	for (;;) {
		unsigned control, reset;
		size_t unpacked, packed;
		RangeDecoder rd;

		if (at >= size)
			return 0;
		control = in[at++];
		if (control == LZMA2_END)
			return w->pos == w->size;
		if (control < LZMA2_LZMA) {
			if (control > LZMA2_STORED)
				return 0;
			if (control == LZMA2_STORED_DICTIONARY_RESET) {
				w->start = w->pos;
				needDictionary = 0;
			} else if (needDictionary) {
				return 0;
			}
			if (size - at < LZMA2_STORED_HEADER)
				return 0;
			unpacked = readBE16(in + at) + 1;
			at += LZMA2_STORED_HEADER;
			if (unpacked > size - at || unpacked > w->size - w->pos)
				return 0;
			memcpy(w->data + w->pos, in + at, unpacked);
			w->pos += unpacked;
			at += unpacked;
			continue;
		}
		if (size - at < LZMA2_LZMA_HEADER)
			return 0;
		unpacked = ((size_t)(control & LZMA2_UNPACKED_HIGH_MASK) << LZMA2_UNPACKED_HIGH_SHIFT)
			   + readBE16(in + at) + 1;
		packed = readBE16(in + at + 2) + 1;
		at += LZMA2_LZMA_HEADER;
		reset = (control >> LZMA2_RESET_SHIFT) & LZMA2_RESET_MASK;
		if (reset == LZMA2_RESET_DICTIONARY) {
			w->start = w->pos;
			needDictionary = 0;
		} else if (needDictionary) {
			return 0;
		}
		if (reset >= LZMA2_RESET_PROPERTIES) {
			if (at >= size || !parseProperties(in[at++], &c->p) || c->p.lc + c->p.lp > LZMA2_LC_LP_MAX)
				return 0;
			needProperties = 0;
		} else if (needProperties) {
			return 0;
		}
		if (reset >= LZMA2_RESET_STATE)
			resetCoder(c);
		if (packed > size - at || unpacked > w->size - w->pos)
			return 0;
		if (!startRangeDecoder(&rd, in + at, packed) || !decodeSymbols(c, &rd, w, w->pos + unpacked))
			return 0;
		at += packed;
	}
}

unsigned char *QLLzma2Decode(unsigned char dictionaryProperty, const void *data, size_t size, size_t outSize)
{
	Coder c;
	Window w = { NULL, outSize, 0, 0 };
	int ok;

	if (dictionaryProperty > LZMA2_DICTIONARY_PROPERTY_MAX)
		return NULL;
	if ((w.data = newOutput(outSize)) == NULL)
		return NULL;
	/* room for the largest literal context LZMA2 allows, since a chunk may change the properties */
	c.p.lc = LZMA2_LC_LP_MAX;
	c.p.lp = 0;
	if ((c.literal = malloc(literalProbs(&c.p) * sizeof(Prob))) == NULL) {
		free(w.data);
		return NULL;
	}
	ok = decodeLzma2(&c, data, size, &w);
	free(c.literal);
	if (!ok) {
		free(w.data);
		return NULL;
	}
	return w.data;
}

/* ------------------------------------------------------------------ */
/* Encoding                                                           */
/* ------------------------------------------------------------------ */

#define SINK_FIRST_CAPACITY 4096
#define LOW_CARRY_SHIFT 32		/* the bit of `low` a carry lands in */
#define LOW_PENDING ((uint32_t)UINT8_MAX << RANGE_SHIFT)	/* a top byte of 0xff may still take a carry */

typedef struct {
	unsigned char *data;
	size_t size, capacity;
	int failed;
} Sink;

static void sinkPut(Sink *s, unsigned char byte)
{
	if (s->failed)
		return;
	if (s->size == s->capacity) {
		size_t capacity = s->capacity ? s->capacity * 2 : SINK_FIRST_CAPACITY;
		unsigned char *grown = realloc(s->data, capacity);

		if (grown == NULL) {
			s->failed = 1;
			return;
		}
		s->data = grown;
		s->capacity = capacity;
	}
	s->data[s->size++] = byte;
}

typedef struct {
	uint64_t low;
	uint32_t range;
	unsigned char cache;	/* the byte held back until no carry can reach it */
	uint64_t cacheSize;	/* that byte and the 0xff bytes after it */
	Sink out;
} RangeEncoder;

static void shiftLow(RangeEncoder *re)
{
	if ((uint32_t)re->low < LOW_PENDING || (re->low >> LOW_CARRY_SHIFT) != 0) {
		unsigned char carry = (unsigned char)(re->low >> LOW_CARRY_SHIFT);
		unsigned char byte = re->cache;

		do {
			sinkPut(&re->out, (unsigned char)(byte + carry));
			byte = UINT8_MAX;
		} while (--re->cacheSize != 0);
		re->cache = (unsigned char)(re->low >> RANGE_SHIFT);
	}
	re->cacheSize++;
	re->low = (re->low & (RANGE_TOP - 1)) << BYTE_BITS;
}

static void normalizeEncoder(RangeEncoder *re)
{
	while (re->range < RANGE_TOP) {
		re->range <<= BYTE_BITS;
		shiftLow(re);
	}
}

static void encodeBit(RangeEncoder *re, Prob *p, unsigned bit)
{
	uint32_t bound = (re->range >> PROB_BITS) * *p;

	if (bit == 0) {
		re->range = bound;
		*p += (PROB_ONE - *p) >> PROB_MOVE_BITS;
	} else {
		re->low += bound;
		re->range -= bound;
		*p -= *p >> PROB_MOVE_BITS;
	}
	normalizeEncoder(re);
}

static void encodeDirect(RangeEncoder *re, uint32_t value, unsigned count)
{
	while (count--) {
		re->range >>= 1;
		if ((value >> count) & 1)
			re->low += re->range;
		normalizeEncoder(re);
	}
}

static void encodeTree(RangeEncoder *re, Prob *probs, unsigned bits, unsigned symbol)
{
	unsigned m = 1;

	while (bits--) {
		unsigned bit = (symbol >> bits) & 1;

		encodeBit(re, &probs[m], bit);
		m = (m << 1) | bit;
	}
}

static void encodeReverse(RangeEncoder *re, Prob *probs, unsigned bits, unsigned symbol)
{
	unsigned m = 1;

	while (bits--) {
		unsigned bit = symbol & 1;

		symbol >>= 1;
		encodeBit(re, &probs[m], bit);
		m = (m << 1) | bit;
	}
}

static void encodeLen(RangeEncoder *re, LenModel *l, unsigned len, unsigned posState)
{
	if (len < LEN_LOW_SYMBOLS) {
		encodeBit(re, &l->choice, 0);
		encodeTree(re, l->low[posState], LEN_LOW_BITS, len);
		return;
	}
	encodeBit(re, &l->choice, 1);
	len -= LEN_LOW_SYMBOLS;
	if (len < LEN_MID_SYMBOLS) {
		encodeBit(re, &l->choice2, 0);
		encodeTree(re, l->mid[posState], LEN_MID_BITS, len);
		return;
	}
	encodeBit(re, &l->choice2, 1);
	encodeTree(re, l->high, LEN_HIGH_BITS, len - LEN_MID_SYMBOLS);
}

static unsigned distanceSlot(uint32_t distance)
{
	unsigned top = 0;

	if (distance < START_POS_MODEL_INDEX)
		return distance;
	while ((distance >> (top + 1)) != 0)
		top++;
	return (top << 1) | ((distance >> (top - 1)) & 1);
}

static void encodeDistance(RangeEncoder *re, Coder *c, uint32_t distance, unsigned len)
{
	unsigned slot = distanceSlot(distance);
	unsigned footerBits;
	uint32_t base, reduced;

	encodeTree(re, c->posSlot[distanceLenState(len)], POS_SLOT_BITS, slot);
	if (slot < START_POS_MODEL_INDEX)
		return;
	footerBits = (slot >> 1) - 1;
	base = (uint32_t)(2 | (slot & 1)) << footerBits;
	reduced = distance - base;
	if (slot < END_POS_MODEL_INDEX) {
		encodeReverse(re, c->posSpecial + base - slot, footerBits, reduced);
		return;
	}
	encodeDirect(re, reduced >> ALIGN_BITS, footerBits - ALIGN_BITS);
	encodeReverse(re, c->align, ALIGN_BITS, reduced & (ALIGN_SIZE - 1));
}

/* the encoder's choice of properties: the LZMA SDK's defaults, good for most data */
#define ENCODER_LC 3
#define ENCODER_LP 0
#define ENCODER_PB 2

#define HASH_BYTES 3		/* matches are found by their first three bytes */
#define HASH_BITS 17
#define HASH_SIZE (1u << HASH_BITS)
#define HASH_MULTIPLIER 2654435761u	/* Knuth's multiplicative hash: 2^32 over the golden ratio */
#define NO_POSITION 0		/* positions are kept plus one */

static const struct {
	uint32_t dictionary;	/* how far back a match may start */
	unsigned chain;		/* candidates tried at each position */
	unsigned niceLength;	/* a match this long ends the search */
	int lookAhead;		/* try the next position before taking a match */
} encoderLevels[] = {
	[SXCompressFastest] = { 1u << 20, 8, 32, 0 },
	[SXCompressDefault] = { 1u << 23, 48, 128, 1 },
	[SXCompressSmallest] = { 1u << 26, 512, MATCH_MAX_LEN, 1 },
};

typedef struct {
	const unsigned char *data;
	size_t size;
	uint32_t *head, *previous;
	uint32_t dictionary;
	unsigned chain, niceLength;
} Finder;

static uint32_t hashAt(const unsigned char *p)
{
	uint32_t key = p[0] | ((uint32_t)p[1] << BYTE_BITS) | ((uint32_t)p[2] << (2 * BYTE_BITS));

	return (key * HASH_MULTIPLIER) >> (32 - HASH_BITS);
}

static void insertPosition(Finder *f, size_t pos)
{
	uint32_t h;

	if (f->size - pos < HASH_BYTES)
		return;
	h = hashAt(f->data + pos);
	f->previous[pos] = f->head[h];
	f->head[h] = (uint32_t)pos + 1;
}

static unsigned longestAt(const Finder *f, size_t pos, size_t from)
{
	size_t limit = f->size - pos < MATCH_MAX_LEN ? f->size - pos : MATCH_MAX_LEN;
	unsigned len = 0;

	while (len < limit && f->data[from + len] == f->data[pos + len])
		len++;
	return len;
}

/* the longest match at pos with a new distance (0 when none of HASH_BYTES); pos is not inserted yet */
static unsigned findMatch(const Finder *f, size_t pos, uint32_t *distance)
{
	size_t limit = f->size - pos < MATCH_MAX_LEN ? f->size - pos : MATCH_MAX_LEN;
	unsigned best = 0, tries = f->chain;
	uint32_t candidate;

	if (f->size - pos < HASH_BYTES)
		return 0;
	candidate = f->head[hashAt(f->data + pos)];
	while (candidate != NO_POSITION && tries--) {
		size_t from = candidate - 1;
		size_t gap = pos - from - 1;

		if (gap >= f->dictionary)
			break;
		if (f->data[from + best] == f->data[pos + best]) {
			unsigned len = longestAt(f, pos, from);

			if (len > best) {
				best = len;
				*distance = (uint32_t)gap;
				if (len >= f->niceLength || len == limit)
					break;
			}
		}
		candidate = f->previous[from];
	}
	return best >= HASH_BYTES ? best : 0;
}

/* the longest match at one of the remembered distances */
static unsigned findRep(const Finder *f, const Coder *c, size_t pos, unsigned *index)
{
	unsigned best = 0;

	for (unsigned i = 0; i < REPS; i++) {
		unsigned len;

		if (c->rep[i] >= pos)
			continue;
		len = longestAt(f, pos, pos - c->rep[i] - 1);
		if (len > best) {
			best = len;
			*index = i;
		}
	}
	return best;
}

static void putLiteral(RangeEncoder *re, Coder *c, const Finder *f, size_t pos)
{
	unsigned posState = pos & ((1u << c->p.pb) - 1);
	Prob *probs = literalContext(c, pos, pos ? f->data[pos - 1] : 0);
	unsigned byte = f->data[pos], symbol = 1;
	int matched = c->state >= LITERAL_STATES;
	unsigned matchByte = matched ? f->data[pos - c->rep[0] - 1] : 0;

	encodeBit(re, &c->isMatch[c->state][posState], 0);
	for (int i = BYTE_BITS - 1; i >= 0; i--) {
		unsigned bit = (byte >> i) & 1;
		Prob *p;

		if (matched) {
			unsigned matchBit = (matchByte >> i) & 1;

			p = &probs[((1 + matchBit) << BYTE_BITS) + symbol];
			matched = matchBit == bit;
		} else {
			p = &probs[symbol];
		}
		encodeBit(re, p, bit);
		symbol = (symbol << 1) | bit;
	}
	c->state = stateAfterLiteral(c->state);
}

static void putShortRep(RangeEncoder *re, Coder *c, size_t pos)
{
	unsigned posState = pos & ((1u << c->p.pb) - 1);

	encodeBit(re, &c->isMatch[c->state][posState], 1);
	encodeBit(re, &c->isRep[c->state], 1);
	encodeBit(re, &c->isRepG0[c->state], 0);
	encodeBit(re, &c->isRep0Long[c->state][posState], 0);
	c->state = c->state < LITERAL_STATES ? STATE_SHORTREP_AFTER_LITERAL : STATE_NONLITERAL_AFTER_MATCH;
}

static void putRep(RangeEncoder *re, Coder *c, size_t pos, unsigned index, unsigned len)
{
	unsigned posState = pos & ((1u << c->p.pb) - 1);
	uint32_t distance = c->rep[index];

	encodeBit(re, &c->isMatch[c->state][posState], 1);
	encodeBit(re, &c->isRep[c->state], 1);
	if (index == 0) {
		encodeBit(re, &c->isRepG0[c->state], 0);
		encodeBit(re, &c->isRep0Long[c->state][posState], 1);
	} else {
		encodeBit(re, &c->isRepG0[c->state], 1);
		if (index == 1) {
			encodeBit(re, &c->isRepG1[c->state], 0);
		} else {
			encodeBit(re, &c->isRepG1[c->state], 1);
			encodeBit(re, &c->isRepG2[c->state], index == REPS - 1);
		}
		memmove(c->rep + 1, c->rep, index * sizeof c->rep[0]);
		c->rep[0] = distance;
	}
	encodeLen(re, &c->repLen, len - MATCH_MIN_LEN, posState);
	c->state = c->state < LITERAL_STATES ? STATE_REP_AFTER_LITERAL : STATE_NONLITERAL_AFTER_MATCH;
}

static void putMatch(RangeEncoder *re, Coder *c, size_t pos, uint32_t distance, unsigned len)
{
	unsigned posState = pos & ((1u << c->p.pb) - 1);

	encodeBit(re, &c->isMatch[c->state][posState], 1);
	encodeBit(re, &c->isRep[c->state], 0);
	encodeLen(re, &c->len, len - MATCH_MIN_LEN, posState);
	encodeDistance(re, c, distance, len - MATCH_MIN_LEN);
	memmove(c->rep + 1, c->rep, (REPS - 1) * sizeof c->rep[0]);
	c->rep[0] = distance;
	c->state = c->state < LITERAL_STATES ? STATE_MATCH_AFTER_LITERAL : STATE_MATCH_AFTER_MATCH;
}

/*
 * A repeated distance costs a few bits where a new one costs many: a rep
 * match one byte shorter than the best new match is still the cheaper.
 */
#define REP_LENGTH_ALLOWANCE 1

static void encodeAll(RangeEncoder *re, Coder *c, Finder *f, int lookAhead)
{
	size_t pos = 0;

	while (pos < f->size) {
		uint32_t distance = 0, nextDistance;
		unsigned repIndex = 0;
		unsigned mainLen = findMatch(f, pos, &distance);
		unsigned repLen = pos ? findRep(f, c, pos, &repIndex) : 0;
		unsigned len;

		insertPosition(f, pos);
		if (repLen >= MATCH_MIN_LEN && repLen + REP_LENGTH_ALLOWANCE >= mainLen) {
			putRep(re, c, pos, repIndex, repLen);
			len = repLen;
		} else if (mainLen != 0 && !(lookAhead && mainLen < f->niceLength && pos + 1 < f->size
					    && findMatch(f, pos + 1, &nextDistance) > mainLen)) {
			putMatch(re, c, pos, distance, mainLen);
			len = mainLen;
		} else if (repIndex == 0 && repLen == 1 && c->state >= LITERAL_STATES) {
			/* after a match the literal at the last distance is likely; the short rep says it in four bits */
			putShortRep(re, c, pos);
			len = 1;
		} else {
			putLiteral(re, c, f, pos);
			len = 1;
		}
		for (unsigned i = 1; i < len; i++)
			insertPosition(f, pos + i);
		pos += len;
	}
}

unsigned char *QLLzmaEncode(const void *data, size_t size, SXCompressLevel level,
			    unsigned char properties[QLLzmaPropertiesSize], size_t *outSize)
{
	Coder c;
	RangeEncoder re = { 0, UINT32_MAX, 0, 1, { NULL, 0, 0, 0 } };
	Finder f = { data, size, NULL, NULL, 0, 0, 0 };
	uint32_t dictionary;

	if ((unsigned)level >= sizeof encoderLevels / sizeof encoderLevels[0])
		level = SXCompressDefault;
	if (size >= UINT32_MAX)
		return NULL;	/* positions are kept in 32 bits */
	c.p.lc = ENCODER_LC;
	c.p.lp = ENCODER_LP;
	c.p.pb = ENCODER_PB;
	f.dictionary = encoderLevels[level].dictionary;
	f.chain = encoderLevels[level].chain;
	f.niceLength = encoderLevels[level].niceLength;
	c.literal = malloc(literalProbs(&c.p) * sizeof(Prob));
	f.head = calloc(HASH_SIZE, sizeof *f.head);
	f.previous = malloc((size ? size : 1) * sizeof *f.previous);
	if (c.literal && f.head && f.previous) {
		resetCoder(&c);
		encodeAll(&re, &c, &f, encoderLevels[level].lookAhead);
		for (int i = 0; i < RANGE_CODER_BYTES; i++)
			shiftLow(&re);
	} else {
		re.out.failed = 1;
	}
	free(c.literal);
	free(f.head);
	free(f.previous);
	if (re.out.failed) {
		free(re.out.data);
		return NULL;
	}

	/* the dictionary written is the one the data needs: a decoder need not reserve more */
	dictionary = size < f.dictionary ? (uint32_t)size : f.dictionary;
	if (dictionary < DICTIONARY_MIN)
		dictionary = DICTIONARY_MIN;
	properties[0] = (unsigned char)((ENCODER_PB * LP_VALUES + ENCODER_LP) * LC_VALUES + ENCODER_LC);
	for (int i = 0; i < QLLzmaPropertiesSize - 1; i++)
		properties[1 + i] = (unsigned char)(dictionary >> (BYTE_BITS * i));
	*outSize = re.out.size;
	return re.out.data;
}
