/*
 * jxl.c -- a JPEG XL decoder (ISO/IEC 18181-1), the Modular mode
 *
 * What lossless images are made of, icons first among them: the codestream
 * bare or in its boxes, integer samples of 1 to 16 bits, gray or RGB in
 * sRGB, alpha; the MA trees with every predictor (the weighted one too) and
 * property, ANS and prefix codes, LZ77, the transforms (RCT, palette, delta
 * palette, squeeze), groups, patches, the orientation.
 *
 * The lossy mode (VarDCT, XYB), ICC profiles, animations, layers, splines,
 * noise and the restoration filters are not read here: R_LoadJXL
 * says so with RERR_BADFORMAT, and convert.c reads those.
 *
 * Nothing of a file is trusted: past its end the bits are zeros and the
 * reader remembers it, every index is checked, the sizes are limited.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE (256L << 20)
#define MAX_PIXELS (1L << 27)
#define MAX_CHANNELS 4096	/* a palette of channels, squeezed: far more than images have */
#define MAX_TREE (1 << 22)
#define MAX_FRAMES 64

/* --- bits, the lowest first ------------------------------------------------ */

typedef struct {
	const unsigned char *data;
	size_t size, pos;	/* pos in bits */
	int bad;	/* read past the end, or something that makes no sense */
} Bits;

static uint32_t u(Bits *b, unsigned n)
{
	uint32_t v = 0;
	unsigned got = 0;

	if (n > b->size * 8 - b->pos) {
		b->bad = 1;
		b->pos = b->size * 8;
		return 0;
	}
	while (got < n) {
		unsigned off = (unsigned)(b->pos & 7), take = 8 - off;

		if (take > n - got)
			take = n - got;
		v |= ((uint32_t)(b->data[b->pos >> 3] >> off) & ((1u << take) - 1)) << got;
		got += take;
		b->pos += take;
	}
	return v;
}

/* the next bits without taking them; zeros past the end */
static uint32_t peek(const Bits *b, unsigned n)
{
	Bits c = *b;
	size_t left = b->size * 8 - b->pos;

	return u(&c, n < left ? n : (unsigned)left);
}

static void skip(Bits *b, unsigned n)
{
	if (n > b->size * 8 - b->pos) {
		b->bad = 1;
		b->pos = b->size * 8;
	} else {
		b->pos += n;
	}
}

static void align(Bits *b)
{
	b->pos = (b->pos + 7) & ~(size_t)7;
}

/* U32: two bits choose one of four (bits to read, offset) */
static uint32_t u32(Bits *b, int n0, uint32_t o0, int n1, uint32_t o1, int n2, uint32_t o2, int n3, uint32_t o3)
{
	switch (u(b, 2)) {
	case 0: return o0 + u(b, (unsigned)n0);
	case 1: return o1 + u(b, (unsigned)n1);
	case 2: return o2 + u(b, (unsigned)n2);
	default: return o3 + u(b, (unsigned)n3);
	}
}

static uint32_t uenum(Bits *b)
{
	return u32(b, 0, 0, 0, 1, 4, 2, 6, 18);
}

static uint64_t u64(Bits *b)
{
	uint64_t v;
	unsigned shift = 12;

	switch (u(b, 2)) {
	case 0: return 0;
	case 1: return 1 + u(b, 4);
	case 2: return 17 + u(b, 8);
	}
	v = u(b, 12);
	while (u(b, 1) && !b->bad) {
		if (shift == 60) {
			v |= (uint64_t)u(b, 4) << shift;
			break;
		}
		v |= (uint64_t)u(b, 8) << shift;
		shift += 8;
	}
	return v;
}

static int32_t sign(uint32_t v)
{
	return (int32_t)(v >> 1) ^ -(int32_t)(v & 1);
}

static int floor_log2(uint32_t v)
{
	int n = 0;

	while (v >>= 1)
		n++;
	return n;
}

static int ceil_log2(uint32_t v)
{
	return v <= 1 ? 0 : floor_log2(v - 1) + 1;
}

static void extensions(Bits *b)
{
	uint64_t set = u64(b), total = 0;
	int i;

	for (i = 0; i < 64; i++)
		if (set >> i & 1) {
			uint64_t n = u64(b);

			if (n > b->size * 8 || total > b->size * 8) {
				b->bad = 1;
				return;
			}
			total += n;
		}
	if (total > b->size * 8 - b->pos)
		b->bad = 1;
	else
		b->pos += (size_t)total;
}

/* --- entropy coding: ANS or prefix codes over clusters of contexts ---------- */

#define ANS_BITS 12
#define ANS_TOTAL (1 << ANS_BITS)
#define WINDOW (1u << 20)

typedef struct {
	int split, msb, lsb;	/* a hybrid integer: what of it is in the token */
} IntConfig;

typedef struct {
	uint16_t cutoff, right, offset;
} Alias;

typedef struct {
	IntConfig config;
	/* ANS */
	uint16_t *freq;
	Alias *alias;
	/* prefix: canonical, the symbols by length */
	uint16_t count[16];
	uint16_t *symbols;
	int single;	/* only one symbol: no bits */
} Histogram;

typedef struct {
	int lz77, prefix, log_alpha;
	uint32_t min_symbol, min_length;
	IntConfig length_config;
	int ncontexts, nhist;
	unsigned char *map;
	Histogram *hist;
} Code;

typedef struct {
	const Code *code;
	uint32_t state;
	uint32_t *window;
	uint32_t to_copy, copy_pos, decoded, multiplier;
} Reader;

static void code_free(Code *c)
{
	int i;

	for (i = 0; c->hist && i < c->nhist; i++) {
		free(c->hist[i].freq);
		free(c->hist[i].alias);
		free(c->hist[i].symbols);
	}
	free(c->hist);
	free(c->map);
	memset(c, 0, sizeof(*c));
}

static uint32_t var_u8(Bits *b)
{
	unsigned n;

	if (!u(b, 1))
		return 0;
	n = u(b, 3);
	return n ? u(b, n) + (1u << n) : 1;
}

static uint32_t var_u16(Bits *b)
{
	unsigned n;

	if (!u(b, 1))
		return 0;
	n = u(b, 4);
	return n ? u(b, n) + (1u << n) : 1;
}

static void read_config(Bits *b, IntConfig *c, int log_alpha)
{
	c->split = (int)u(b, (unsigned)ceil_log2((uint32_t)log_alpha + 1));
	c->msb = c->lsb = 0;
	if (c->split > log_alpha) {
		b->bad = 1;
		c->split = 0;
	}
	if (c->split == log_alpha)
		return;
	c->msb = (int)u(b, (unsigned)ceil_log2((uint32_t)c->split + 1));
	if (c->msb > c->split) {
		b->bad = 1;
		c->msb = 0;
	}
	c->lsb = (int)u(b, (unsigned)ceil_log2((uint32_t)(c->split - c->msb) + 1));
	if (c->msb + c->lsb > c->split) {
		b->bad = 1;
		c->lsb = 0;
	}
}

static uint32_t hybrid(Bits *b, const IntConfig *c, uint32_t token)
{
	uint32_t split = 1u << c->split, low, hi, bits;
	unsigned n;

	if (token < split)
		return token;
	n = (unsigned)(c->split - c->msb - c->lsb) + ((token - split) >> (c->msb + c->lsb));
	if (n > 31) {
		b->bad = 1;
		return 0;
	}
	low = token & ((1u << c->lsb) - 1);
	hi = (token >> c->lsb & ((1u << c->msb) - 1)) | 1u << c->msb;
	bits = u(b, n);
	return (uint32_t)((((uint64_t)hi << n | bits) << c->lsb) | low);
}

/* --- prefix codes, as Brotli's */

static int prefix_build(Histogram *h, const unsigned char *len, int n)
{
	int i, l, k = 0, used = 0;
	uint32_t space = 0;

	memset(h->count, 0, sizeof(h->count));
	free(h->symbols);
	h->symbols = calloc((size_t)(n > 0 ? n : 1), sizeof(uint16_t));
	if (h->symbols == NULL)
		return 0;
	for (l = 1; l <= 15; l++)
		for (i = 0; i < n; i++)
			if (len[i] == l) {
				h->symbols[k++] = (uint16_t)i;
				h->count[l]++;
				space += 32768u >> l;
				used++;
			}
	h->single = used <= 1;
	return used <= 1 || space == 32768;
}

static uint32_t prefix_symbol(Bits *b, const Histogram *h)
{
	uint32_t code = 0, first = 0, index = 0;
	int l;

	if (h->single)
		return h->symbols[0];
	for (l = 1; l <= 15; l++) {
		code |= u(b, 1);
		if (code < first + h->count[l])
			return h->symbols[index + (code - first)];
		index += h->count[l];
		first = (first + h->count[l]) << 1;
		code <<= 1;
	}
	b->bad = 1;
	return 0;
}

static int by_value(const void *a, const void *b)
{
	return *(const int *)a - *(const int *)b;
}

static int prefix_read(Bits *b, Histogram *h, int n)
{
	static const unsigned char order[18] = { 1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	static const unsigned char static_len[16] = { 2, 2, 2, 3, 2, 2, 2, 4, 2, 2, 2, 3, 2, 2, 2, 4 };
	static const unsigned char static_sym[16] = { 0, 4, 3, 2, 0, 4, 3, 1, 0, 4, 3, 2, 0, 4, 3, 5 };
	unsigned char *len = calloc((size_t)n, 1), codes[18] = { 0 };
	Histogram lengths;
	int i, ok = 0, kind, space, ncodes = 0, prev = 8, repeat = 0, repeat_len = 0;

	memset(&lengths, 0, sizeof(lengths));
	if (len == NULL)
		return 0;
	if (n == 1) {
		ok = prefix_build(h, len, 1);
		free(len);
		return ok;
	}
	kind = (int)u(b, 2);
	if (kind == 1) {
		int s[4], nsym = (int)u(b, 2) + 1, j;

		for (i = 0; i < nsym; i++) {
			s[i] = (int)u(b, (unsigned)ceil_log2((uint32_t)n));
			if (s[i] >= n)
				goto out;
			for (j = 0; j < i; j++)
				if (s[j] == s[i])
					goto out;
		}
		if (nsym == 1) {
			/* no length: the one symbol there is */
			free(h->symbols);
			h->symbols = calloc(1, sizeof(uint16_t));
			if (h->symbols) {
				h->symbols[0] = (uint16_t)s[0];
				h->single = ok = 1;
			}
			goto out;
		}
		if (nsym == 4 && u(b, 1)) {
			qsort(s + 2, 2, sizeof(int), by_value);
			len[s[0]] = 1;
			len[s[1]] = 2;
			len[s[2]] = len[s[3]] = 3;
		} else if (nsym == 3) {
			len[s[0]] = 1;
			len[s[1]] = len[s[2]] = 2;
		} else {
			for (i = 0; i < nsym; i++)
				len[s[i]] = nsym == 2 ? 1 : 2;
		}
		ok = prefix_build(h, len, n);
		goto out;
	}
	for (i = kind, space = 32; i < 18 && space > 0; i++) {
		uint32_t p = peek(b, 4);

		skip(b, static_len[p]);
		codes[order[i]] = static_sym[p];
		if (static_sym[p]) {
			space -= 32 >> static_sym[p];
			ncodes++;
		}
	}
	if (b->bad || (ncodes != 1 && space != 0) || !prefix_build(&lengths, codes, 18))
		goto out;
	for (i = 0, space = 32768; i < n && space > 0 && !b->bad;) {
		int c = (int)prefix_symbol(b, &lengths);

		if (c < 16) {
			repeat = 0;
			len[i++] = (unsigned char)c;
			if (c) {
				prev = c;
				space -= 32768 >> c;
			}
		} else {
			int extra = c - 14, l = c == 16 ? prev : 0, old, delta;

			if (repeat_len != l) {
				repeat = 0;
				repeat_len = l;
			}
			old = repeat;
			if (repeat > 0)
				repeat = (repeat - 2) << extra;
			repeat += (int)u(b, (unsigned)extra) + 3;
			delta = repeat - old;
			if (delta < 0 || delta > n - i)
				goto out;
			memset(len + i, l, (size_t)delta);
			i += delta;
			if (l)
				space -= delta << (15 - l);
		}
	}
	if (space == 0 && !b->bad)
		ok = prefix_build(h, len, n);
out:
	free(lengths.symbols);
	free(len);
	return ok && !b->bad;
}

/* --- ANS */

static int ans_counts(Bits *b, uint16_t *count, int size)
{
	int logs[260] = { 0 }, same[260] = { 0 };
	int i, n, shift, log, omit = -1, omit_log = -1, total = 0, numsame = 0, prev = 0;

	if (u(b, 1)) {
		int two = (int)u(b, 1), s0 = (int)var_u8(b), s1 = two ? (int)var_u8(b) : 0;

		if (s0 >= size || s1 >= size || (two && s0 == s1))
			return 0;
		if (!two) {
			count[s0] = ANS_TOTAL;
		} else {
			count[s0] = (uint16_t)u(b, ANS_BITS);
			count[s1] = (uint16_t)(ANS_TOTAL - count[s0]);
		}
		return 1;
	}
	if (u(b, 1)) {
		n = (int)var_u8(b) + 1;
		if (n > size)
			return 0;
		for (i = 0; i < n; i++)
			count[i] = (uint16_t)(ANS_TOTAL / n + (i < ANS_TOTAL % n));
		return 1;
	}
	for (log = 0; log < 3 && u(b, 1); log++)
		;
	shift = (int)(u(b, (unsigned)log) | 1u << log) - 1;
	if (shift > ANS_BITS + 1)
		return 0;
	n = (int)var_u8(b) + 3;
	if (n > 258)
		return 0;
	for (i = 0; i < n && !b->bad; i++) {
		/* the codes of the logarithms: seven bits at most */
		uint32_t p = peek(b, 7);
		static const signed char by3[8] = { 10, -1, 7, -1, 6, 8, 9, -1 };
		int sym, len;

		if (by3[p & 7] >= 0)
			sym = by3[p & 7], len = 3;
		else if ((p & 15) != 1)
			len = 4, sym = (p & 15) == 3 ? 3 : (p & 15) == 11 ? 1 : (p & 15) == 7 ? 5 : (p & 15) == 15 ? 2 : 4;
		else if ((p & 31) == 17)
			sym = 0, len = 5;
		else if ((p & 63) == 33)
			sym = 11, len = 6;
		else
			sym = p & 64 ? 13 : 12, len = 7;
		skip(b, (unsigned)len);
		logs[i] = sym;
		if (sym == ANS_BITS + 1) {
			int run = (int)var_u8(b);

			same[i] = run + 5;
			i += run + 3;
			continue;
		}
		if (sym > omit_log) {
			omit_log = sym;
			omit = i;
		}
	}
	if (b->bad || omit < 0 || i > n || (omit + 1 < n && logs[omit + 1] == ANS_BITS + 1))
		return 0;
	for (i = 0; i < n; i++) {
		int c = 0, code = logs[i];

		if (same[i]) {
			numsame = same[i] - 1;
			prev = i > 0 && i - 1 < size ? count[i - 1] : 0;
		}
		if (numsame > 0) {
			c = prev;
			numsame--;
		} else if (i == omit || code == 0) {
			continue;
		} else if (code == 1) {
			c = 1;
		} else {
			int l = code - 1, bits = shift - ((ANS_BITS - l) >> 1);

			bits = bits > l ? l : bits < 0 ? 0 : bits;
			c = (1 << l) + (int)(u(b, (unsigned)bits) << (l - bits));
		}
		if (c && i >= size)
			return 0;
		total += c;
		if (total >= ANS_TOTAL)
			return 0;
		if (i < size)
			count[i] = (uint16_t)c;
	}
	if (omit >= size)
		return 0;
	count[omit] = (uint16_t)(ANS_TOTAL - total);
	return !b->bad;
}

static int alias_build(Histogram *h, int log_alpha)
{
	int size = 1 << log_alpha, entry = ANS_TOTAL >> log_alpha, i, nu = 0, no = 0;
	int cut[256], under[512], over[256], off[256];

	h->alias = calloc((size_t)size, sizeof(Alias));
	if (h->alias == NULL)
		return 0;
	for (i = 0; i < size; i++)
		if (h->freq[i] == ANS_TOTAL) {
			int k;

			for (k = 0; k < size; k++) {
				h->alias[k].right = (uint16_t)i;
				h->alias[k].offset = (uint16_t)(entry * k);
			}
			return 1;
		}
	for (i = 0; i < size; i++) {
		cut[i] = h->freq[i];
		off[i] = 0;
		h->alias[i].right = (uint16_t)i;
		if (cut[i] > entry)
			over[no++] = i;
		else if (cut[i] < entry)
			under[nu++] = i;
	}
	while (no > 0) {
		int o = over[no - 1], v;

		if (nu == 0)
			return 0;
		v = under[--nu];
		cut[o] -= entry - cut[v];
		h->alias[v].right = (uint16_t)o;
		off[v] = cut[o];
		if (cut[o] < entry) {
			no--;
			under[nu++] = o;
		} else if (cut[o] == entry) {
			no--;
		}
	}
	for (i = 0; i < size; i++) {
		if (cut[i] == entry) {
			h->alias[i].right = (uint16_t)i;
			h->alias[i].offset = 0;
			h->alias[i].cutoff = 0;
		} else {
			h->alias[i].offset = (uint16_t)(off[i] - cut[i]);
			h->alias[i].cutoff = (uint16_t)cut[i];
		}
	}
	return 1;
}

static uint32_t symbol(Bits *b, Reader *r, const Histogram *h)
{
	int log_entry;
	uint32_t res, i, pos, s, offset;

	if (r->code->prefix)
		return prefix_symbol(b, h);
	log_entry = ANS_BITS - r->code->log_alpha;
	res = r->state & (ANS_TOTAL - 1);
	i = res >> log_entry;
	pos = res & ((1u << log_entry) - 1);
	if (pos >= h->alias[i].cutoff) {
		s = h->alias[i].right;
		offset = (uint32_t)(uint16_t)(h->alias[i].offset + pos);
	} else {
		s = i;
		offset = pos;
	}
	r->state = h->freq[s] * (r->state >> ANS_BITS) + offset;
	if (r->state < 1u << 16)
		r->state = r->state << 16 | u(b, 16);
	return s;
}

static int reader_start(Bits *b, Reader *r, const Code *c, uint32_t multiplier)
{
	memset(r, 0, sizeof(*r));
	r->code = c;
	r->multiplier = multiplier;
	if (!c->prefix)
		r->state = u(b, 32);
	if (c->lz77) {
		r->window = calloc(WINDOW, sizeof(uint32_t));
		if (r->window == NULL)
			return 0;
	}
	return !b->bad;
}

static int reader_end(Bits *b, Reader *r)
{
	int ok = !b->bad && (r->code->prefix || r->state == 0x130000);

	free(r->window);
	r->window = NULL;
	return ok;
}

/* the near pixels, by how often they are the ones copied */
static const signed char special[120][2] = {
	{ 0, 1 }, { 1, 0 }, { 1, 1 }, { -1, 1 }, { 0, 2 }, { 2, 0 }, { 1, 2 }, { -1, 2 }, { 2, 1 }, { -2, 1 },
	{ 2, 2 }, { -2, 2 }, { 0, 3 }, { 3, 0 }, { 1, 3 }, { -1, 3 }, { 3, 1 }, { -3, 1 }, { 2, 3 }, { -2, 3 },
	{ 3, 2 }, { -3, 2 }, { 0, 4 }, { 4, 0 }, { 1, 4 }, { -1, 4 }, { 4, 1 }, { -4, 1 }, { 3, 3 }, { -3, 3 },
	{ 2, 4 }, { -2, 4 }, { 4, 2 }, { -4, 2 }, { 0, 5 }, { 3, 4 }, { -3, 4 }, { 4, 3 }, { -4, 3 }, { 5, 0 },
	{ 1, 5 }, { -1, 5 }, { 5, 1 }, { -5, 1 }, { 2, 5 }, { -2, 5 }, { 5, 2 }, { -5, 2 }, { 4, 4 }, { -4, 4 },
	{ 3, 5 }, { -3, 5 }, { 5, 3 }, { -5, 3 }, { 0, 6 }, { 6, 0 }, { 1, 6 }, { -1, 6 }, { 6, 1 }, { -6, 1 },
	{ 2, 6 }, { -2, 6 }, { 6, 2 }, { -6, 2 }, { 4, 5 }, { -4, 5 }, { 5, 4 }, { -5, 4 }, { 3, 6 }, { -3, 6 },
	{ 6, 3 }, { -6, 3 }, { 0, 7 }, { 7, 0 }, { 1, 7 }, { -1, 7 }, { 5, 5 }, { -5, 5 }, { 7, 1 }, { -7, 1 },
	{ 4, 6 }, { -4, 6 }, { 6, 4 }, { -6, 4 }, { 2, 7 }, { -2, 7 }, { 7, 2 }, { -7, 2 }, { 3, 7 }, { -3, 7 },
	{ 7, 3 }, { -7, 3 }, { 5, 6 }, { -5, 6 }, { 6, 5 }, { -6, 5 }, { 8, 0 }, { 4, 7 }, { -4, 7 }, { 7, 4 },
	{ -7, 4 }, { 8, 1 }, { 8, 2 }, { 6, 6 }, { -6, 6 }, { 8, 3 }, { 5, 7 }, { -5, 7 }, { 7, 5 }, { -7, 5 },
	{ 8, 4 }, { 6, 7 }, { -6, 7 }, { 7, 6 }, { -7, 6 }, { 8, 5 }, { 7, 7 }, { -7, 7 }, { 8, 6 }, { 8, 7 },
};

static uint32_t read_int(Bits *b, Reader *r, int context)
{
	const Code *c = r->code;
	const Histogram *h = &c->hist[c->map[context]];
	uint32_t token, v;

	if (b->bad)
		return 0;
	if (r->to_copy == 0) {
		token = symbol(b, r, h);
		if (!c->lz77)
			return hybrid(b, &h->config, token);
		if (token < c->min_symbol) {
			v = hybrid(b, &h->config, token);
			r->window[r->decoded++ & (WINDOW - 1)] = v;
			return v;
		} else {
			const Histogram *d = &c->hist[c->map[c->ncontexts - 1]];
			uint32_t distance, n = r->multiplier ? 120 : 0;

			r->to_copy = hybrid(b, &c->length_config, token - c->min_symbol) + c->min_length;
			distance = hybrid(b, &d->config, symbol(b, r, d));
			if (distance < n) {
				int64_t s = special[distance][0] + (int64_t)r->multiplier * special[distance][1];

				distance = s < 1 ? 1 : (uint32_t)s;
			} else {
				distance = distance + 1 - n;
			}
			if (distance > r->decoded)
				distance = r->decoded;
			if (distance > WINDOW)
				distance = WINDOW;
			r->copy_pos = r->decoded - distance;
			if (r->to_copy == 0 || b->bad) {
				b->bad = 1;
				return 0;
			}
		}
	}
	v = r->decoded ? r->window[r->copy_pos++ & (WINDOW - 1)] : 0;
	r->to_copy--;
	r->window[r->decoded++ & (WINDOW - 1)] = v;
	return v;
}

static int code_read(Bits *b, Code *c, int ncontexts, int lz77_allowed);

static int read_map(Bits *b, Code *c)
{
	int i;

	c->nhist = 1;
	if (c->ncontexts == 1)
		return 1;
	if (u(b, 1)) {
		unsigned n = u(b, 2);

		for (i = 0; i < c->ncontexts; i++)
			c->map[i] = (unsigned char)u(b, n);
	} else {
		int mtf = (int)u(b, 1), ok;
		Code inner;
		Reader r;

		if (!code_read(b, &inner, 1, c->ncontexts > 2)) {
			code_free(&inner);
			return 0;
		}
		ok = reader_start(b, &r, &inner, 0);
		for (i = 0; ok && i < c->ncontexts; i++) {
			uint32_t v = read_int(b, &r, 0);

			if (v > 255)
				ok = 0;
			c->map[i] = (unsigned char)v;
		}
		ok = reader_end(b, &r) && ok;
		code_free(&inner);
		if (!ok)
			return 0;
		if (mtf) {
			unsigned char list[256];

			for (i = 0; i < 256; i++)
				list[i] = (unsigned char)i;
			for (i = 0; i < c->ncontexts; i++) {
				int at = c->map[i];
				unsigned char v = list[at];

				c->map[i] = v;
				memmove(list + 1, list, (size_t)at);
				list[0] = v;
			}
		}
	}
	for (i = 0; i < c->ncontexts; i++)
		if (c->map[i] >= c->nhist)
			c->nhist = c->map[i] + 1;
	return !b->bad;
}

static int code_read(Bits *b, Code *c, int ncontexts, int lz77_allowed)
{
	int i;

	memset(c, 0, sizeof(*c));
	c->lz77 = (int)u(b, 1);
	if (c->lz77) {
		if (!lz77_allowed)
			return 0;
		c->min_symbol = u32(b, 0, 224, 0, 512, 0, 4096, 15, 8);
		c->min_length = u32(b, 0, 3, 0, 4, 2, 5, 8, 9);
		read_config(b, &c->length_config, 8);
		ncontexts++;
	}
	c->ncontexts = ncontexts;
	c->map = calloc((size_t)ncontexts, 1);
	if (c->map == NULL || b->bad || !read_map(b, c))
		return 0;
	c->hist = calloc((size_t)c->nhist, sizeof(Histogram));
	if (c->hist == NULL)
		return 0;
	c->prefix = (int)u(b, 1);
	c->log_alpha = c->prefix ? 15 : 5 + (int)u(b, 2);
	for (i = 0; i < c->nhist; i++)
		read_config(b, &c->hist[i].config, c->log_alpha);
	if (c->prefix) {
		int size[256];

		for (i = 0; i < c->nhist; i++) {
			size[i] = (int)var_u16(b) + 1;
			if (size[i] > 32768)
				return 0;
		}
		for (i = 0; i < c->nhist; i++)
			if (b->bad || !prefix_read(b, &c->hist[i], size[i]))
				return 0;
	} else {
		for (i = 0; i < c->nhist; i++) {
			c->hist[i].freq = calloc((size_t)1 << c->log_alpha, sizeof(uint16_t));
			if (c->hist[i].freq == NULL || !ans_counts(b, c->hist[i].freq, 1 << c->log_alpha) ||
			    !alias_build(&c->hist[i], c->log_alpha))
				return 0;
		}
	}
	return !b->bad;
}

/* --- the MA tree ------------------------------------------------------------ */

typedef struct {
	int property;	/* -1: a leaf */
	int32_t split;	/* above it: child, else child + 1 */
	int child;
	int context, predictor;
	int32_t offset;
	uint32_t multiplier;
} Node;

typedef struct {
	Node *node;
	int n, weighted;	/* weighted: its predictor or its property is used */
	int properties;	/* the greatest one, plus one */
	Code code;
} Tree;

static void tree_free(Tree *t)
{
	free(t->node);
	code_free(&t->code);
	memset(t, 0, sizeof(*t));
}

static int tree_read(Bits *b, Tree *t)
{
	Code c;
	Reader r;
	int ok, room = 0, pending = 1, leaves = 0, i;

	memset(t, 0, sizeof(*t));
	memset(&r, 0, sizeof(r));
	ok = code_read(b, &c, 6, 1);
	ok = ok && reader_start(b, &r, &c, 0);
	for (i = 0; ok && i < pending; i++) {
		Node *n;

		if (i >= room) {
			Node *bigger = realloc(t->node, sizeof(Node) * (size_t)(room = room ? room * 2 : 64));

			if (bigger == NULL) {
				ok = 0;
				break;
			}
			t->node = bigger;
		}
		n = &t->node[i];
		memset(n, 0, sizeof(*n));
		t->n = i + 1;
		n->property = (int)(read_int(b, &r, 1) & 0xFFFF) - 1;
		if (n->property < 0) {
			uint32_t log, bits;

			n->predictor = (int)read_int(b, &r, 2);
			n->offset = sign(read_int(b, &r, 3));
			log = read_int(b, &r, 4);
			bits = read_int(b, &r, 5);
			if (n->predictor > 13 || n->predictor < 0 || log > 30 || bits >= (1u << (31 - log)) - 1u)
				ok = 0;
			n->multiplier = log > 30 ? 1 : (bits + 1) << log;
			n->context = leaves++;
			t->weighted |= n->predictor == 6;
		} else {
			n->split = sign(read_int(b, &r, 0));
			n->child = pending;
			pending += 2;
			t->weighted |= n->property == 15;
			if (n->property >= t->properties)
				t->properties = n->property + 1;
			if (n->property > 255 || pending > MAX_TREE)
				ok = 0;
		}
		ok = ok && !b->bad;
	}
	if (r.code)
		ok = reader_end(b, &r) && ok;
	code_free(&c);
	return ok && code_read(b, &t->code, leaves, 1);
}

/* --- channels --------------------------------------------------------------- */

typedef struct {
	int w, h, hshift, vshift;
	int32_t *p;
} Channel;

typedef struct {
	Channel *c;
	int n, meta, room;
} Image;

static int channel_alloc(Channel *c)
{
	if (c->p == NULL)
		c->p = calloc((size_t)c->w * (size_t)c->h + 1, sizeof(int32_t));
	return c->p != NULL;
}

static void image_free(Image *m)
{
	int i;

	for (i = 0; i < m->n; i++)
		free(m->c[i].p);
	free(m->c);
	memset(m, 0, sizeof(*m));
}

static Channel *image_insert(Image *m, int at, int w, int h, int hshift, int vshift)
{
	Channel *c;

	if (m->n >= MAX_CHANNELS || at < 0 || at > m->n)
		return NULL;
	if (m->n == m->room) {
		Channel *bigger = realloc(m->c, sizeof(Channel) * (size_t)(m->room = m->room ? m->room * 2 : 8));

		if (bigger == NULL)
			return NULL;
		m->c = bigger;
	}
	memmove(&m->c[at + 1], &m->c[at], sizeof(Channel) * (size_t)(m->n - at));
	m->n++;
	c = &m->c[at];
	c->w = w;
	c->h = h;
	c->hshift = hshift;
	c->vshift = vshift;
	c->p = NULL;
	return c;
}

static void image_remove(Image *m, int at)
{
	free(m->c[at].p);
	memmove(&m->c[at], &m->c[at + 1], sizeof(Channel) * (size_t)(m->n - at - 1));
	m->n--;
}

/* --- prediction ------------------------------------------------------------- */

typedef struct {
	int p1, p2, p3[5], w[4];
} WPHeader;

typedef struct {
	const WPHeader *h;
	int w;
	uint32_t *errors[4];
	int32_t *error;
	int64_t prediction[4], pred;
} WP;

static int wp_start(WP *s, const WPHeader *h, int w)
{
	int i, ok = 1;

	memset(s, 0, sizeof(*s));
	s->h = h;
	s->w = w;
	for (i = 0; i < 4; i++) {
		s->errors[i] = calloc((size_t)(w + 2) * 2, sizeof(uint32_t));
		ok = ok && s->errors[i];
	}
	s->error = calloc((size_t)(w + 2) * 2, sizeof(int32_t));
	return ok && s->error;
}

static void wp_end(WP *s)
{
	int i;

	for (i = 0; i < 4; i++)
		free(s->errors[i]);
	free(s->error);
}

static int64_t sar(int64_t v, int n)
{
	return v >= 0 ? v >> n : ~(~v >> n);
}

static int64_t abs64(int64_t v)
{
	return v < 0 ? -v : v;
}

static int64_t wp_predict(WP *s, int x, int y, int64_t N, int64_t W, int64_t NE, int64_t NW, int64_t NN, int64_t *property)
{
	int cur = y & 1 ? 0 : s->w + 2, prev = y & 1 ? s->w + 2 : 0, i, log;
	int n = prev + x, ne = x < s->w - 1 ? n + 1 : n, nw = x > 0 ? n - 1 : n;
	int64_t tW = x ? s->error[cur + x - 1] : 0, tN = s->error[n], tNW = s->error[nw], tNE = s->error[ne];
	int64_t sum, best, lo, hi;
	uint32_t weight[4], total = 0;
	const WPHeader *h = s->h;

	for (i = 0; i < 4; i++) {
		uint64_t e = (uint64_t)s->errors[i][n] + s->errors[i][ne] + s->errors[i][nw];
		uint32_t e32 = (uint32_t)e;
		int shift = floor_log2(e32 + 1 ? e32 + 1 : 1) - 5;

		if (shift < 0)
			shift = 0;
		weight[i] = 4 + (uint32_t)(((uint64_t)h->w[i] * ((1u << 24) / ((e32 >> shift) + 1))) >> shift);
	}
	N *= 8, W *= 8, NE *= 8, NW *= 8, NN *= 8;
	best = tW;
	if (abs64(tN) > abs64(best))
		best = tN;
	if (abs64(tNW) > abs64(best))
		best = tNW;
	if (abs64(tNE) > abs64(best))
		best = tNE;
	*property = best;
	sum = tN + tW;
	s->prediction[0] = W + NE - N;
	s->prediction[1] = N - sar((sum + tNE) * h->p1, 5);
	s->prediction[2] = W - sar((sum + tNW) * h->p2, 5);
	s->prediction[3] = N - sar(tNW * h->p3[0] + tN * h->p3[1] + tNE * h->p3[2] + (NN - N) * h->p3[3] +
				   (NW - W) * h->p3[4], 5);
	for (i = 0; i < 4; i++)
		total += weight[i];
	log = floor_log2(total);
	for (i = 0, total = 0; i < 4; i++) {
		weight[i] >>= log - 4;
		total += weight[i];
	}
	sum = (int64_t)(total >> 1) - 1;
	for (i = 0; i < 4; i++)
		sum += s->prediction[i] * (int64_t)weight[i];
	s->pred = sar(sum * (int64_t)((1u << 24) / total), 24);
	if (((tN ^ tW) | (tN ^ tNW)) <= 0) {
		lo = W < N ? W : N;
		hi = W > N ? W : N;
		lo = NE < lo ? NE : lo;
		hi = NE > hi ? NE : hi;
		s->pred = s->pred < lo ? lo : s->pred > hi ? hi : s->pred;
	}
	return sar(s->pred + 3, 3);
}

static void wp_update(WP *s, int x, int y, int64_t v)
{
	int cur = y & 1 ? 0 : s->w + 2, prev = y & 1 ? s->w + 2 : 0, i;

	v *= 8;
	s->error[cur + x] = (int32_t)(s->pred - v);
	for (i = 0; i < 4; i++) {
		uint32_t e = (uint32_t)((abs64(s->prediction[i] - v) + 3) >> 3);

		s->errors[i][cur + x] = e;
		s->errors[i][prev + x + 1] += e;
	}
}

static int64_t gradient(int64_t W, int64_t N, int64_t NW)
{
	int64_t lo = W < N ? W : N, hi = W < N ? N : W, g = W + N - NW;

	return g < lo ? lo : g > hi ? hi : g;
}

typedef struct {
	int64_t W, N, NW, NE, WW, NN, NEE;
} Near;

static void neighbors(const Channel *c, int x, int y, Near *o)
{
	const int32_t *p = c->p + (size_t)y * (size_t)c->w + x;
	int w = c->w;

	o->W = x ? p[-1] : y ? p[-w] : 0;
	o->N = y ? p[-w] : o->W;
	o->NW = x && y ? p[-w - 1] : o->W;
	o->NE = x + 1 < w && y ? p[-w + 1] : o->N;
	o->WW = x > 1 ? p[-2] : o->W;
	o->NN = y > 1 ? p[-2 * w] : o->N;
	o->NEE = x + 2 < w && y ? p[-w + 2] : o->NE;
}

static int64_t predict(int predictor, const Near *o, int64_t weighted)
{
	switch (predictor) {
	case 1: return o->W;
	case 2: return o->N;
	case 3: return (o->W + o->N) / 2;
	case 4: {
		int64_t p = o->W + o->N - o->NW;

		return abs64(p - o->W) < abs64(p - o->N) ? o->W : o->N;
	}
	case 5: return gradient(o->W, o->N, o->NW);
	case 6: return weighted;
	case 7: return o->NE;
	case 8: return o->NW;
	case 9: return o->WW;
	case 10: return (o->W + o->NW) / 2;
	case 11: return (o->N + o->NW) / 2;
	case 12: return (o->N + o->NE) / 2;
	case 13: return (6 * o->N - 2 * o->NN + 7 * o->W + o->WW + o->NEE + 3 * o->NE + 8) / 16;
	}
	return 0;
}

static int decode_channel(Bits *b, Reader *r, const Tree *t, const WPHeader *wp, Image *m, int index, int stream)
{
	Channel *c = &m->c[index];
	int64_t prop[16 + 256];
	const Channel *ref[64];
	int nref = 0, want = t->properties > 16 ? (t->properties - 16 + 3) / 4 : 0, i, x, y;
	WP s;

	for (i = index - 1; i >= 0 && nref < want && nref < 64; i--)
		if (m->c[i].w == c->w && m->c[i].h == c->h && m->c[i].hshift == c->hshift && m->c[i].vshift == c->vshift)
			ref[nref++] = &m->c[i];
	memset(prop, 0, sizeof(prop));
	prop[0] = index;
	prop[1] = stream;
	if (t->weighted && !wp_start(&s, wp, c->w)) {
		wp_end(&s);
		return 0;
	}
	for (y = 0; y < c->h && !b->bad; y++) {
		prop[2] = y;
		prop[9] = 0;
		for (x = 0; x < c->w; x++) {
			const Node *n = t->node;
			int64_t weighted = 0, v;
			Near o;

			neighbors(c, x, y, &o);
			prop[3] = x;
			prop[4] = abs64(o.N);
			prop[5] = abs64(o.W);
			prop[6] = o.N;
			prop[7] = o.W;
			prop[8] = o.W - prop[9];
			prop[9] = o.W + o.N - o.NW;
			prop[10] = o.W - o.NW;
			prop[11] = o.NW - o.N;
			prop[12] = o.N - o.NE;
			prop[13] = o.N - o.NN;
			prop[14] = o.W - o.WW;
			if (t->weighted)
				weighted = wp_predict(&s, x, y, o.N, o.W, o.NE, o.NW, o.NN, &prop[15]);
			for (i = 0; i < nref; i++) {
				const int32_t *p = ref[i]->p + (size_t)y * (size_t)c->w + x;
				int64_t W = x ? p[-1] : 0, N = y ? p[-c->w] : W, NW = x && y ? p[-c->w - 1] : W;
				int64_t d = p[0] - gradient(W, N, NW);

				prop[16 + 4 * i] = abs64(p[0]);
				prop[17 + 4 * i] = p[0];
				prop[18 + 4 * i] = abs64(d);
				prop[19 + 4 * i] = d;
			}
			while (n->property >= 0)
				n = &t->node[prop[n->property] > n->split ? n->child : n->child + 1];
			v = (int64_t)sign(read_int(b, r, n->context)) * n->multiplier + n->offset +
				predict(n->predictor, &o, weighted);
			if (v > INT32_MAX / 2 || v < INT32_MIN / 2) {
				b->bad = 1;
				v = 0;
			}
			c->p[(size_t)y * (size_t)c->w + x] = (int32_t)v;
			if (t->weighted)
				wp_update(&s, x, y, v);
		}
	}
	if (t->weighted)
		wp_end(&s);
	return !b->bad;
}

/* --- transforms -------------------------------------------------------------- */

typedef struct {
	int horizontal, in_place, begin, num;
} Squeeze;

typedef struct {
	int id, begin, type, num, colors, deltas, predictor;
	Squeeze *squeeze;
	int nsqueeze;
} Transform;

static int half_up(int v)
{
	return v / 2 + (v & 1);
}

static int default_squeeze(Transform *t, const Image *m)
{
	int first = m->meta, count = m->n - first, w, h, wide, n = 0;

	t->squeeze = calloc(128, sizeof(Squeeze));
	if (t->squeeze == NULL || count < 1)
		return 0;
	w = m->c[first].w;
	h = m->c[first].h;
	wide = w > h;
	if (count > 2 && m->c[first + 1].w == w && m->c[first + 1].h == h) {
		t->squeeze[n++] = (Squeeze){ 1, 0, first + 1, 2 };
		t->squeeze[n++] = (Squeeze){ 0, 0, first + 1, 2 };
	}
	if (!wide && h > 8) {
		t->squeeze[n++] = (Squeeze){ 0, 1, first, count };
		h = half_up(h);
	}
	while (w > 8 || h > 8) {
		if (w > 8) {
			t->squeeze[n++] = (Squeeze){ 1, 1, first, count };
			w = half_up(w);
		}
		if (h > 8) {
			t->squeeze[n++] = (Squeeze){ 0, 1, first, count };
			h = half_up(h);
		}
	}
	t->nsqueeze = n;
	return 1;
}

/* what a transform makes of the list of channels */
static int transform_apply(Transform *t, Image *m)
{
	int i, k;

	if (t->id == 0) {
		if (t->begin + 3 > m->n || t->type >= 42)
			return 0;
		for (i = 1; i < 3; i++)
			if (m->c[t->begin + i].w != m->c[t->begin].w || m->c[t->begin + i].h != m->c[t->begin].h)
				return 0;
		return t->begin >= m->meta || t->begin + 3 <= m->meta;
	}
	if (t->id == 1) {
		int end = t->begin + t->num;

		if (end > m->n || t->num < 1 || (t->begin < m->meta && end > m->meta))
			return 0;
		for (i = t->begin + 1; i < end; i++)
			if (m->c[i].w != m->c[t->begin].w || m->c[i].h != m->c[t->begin].h)
				return 0;
		m->meta += t->begin < m->meta ? 2 - t->num : 1;
		for (i = end - 1; i > t->begin; i--)
			image_remove(m, i);
		return image_insert(m, 0, t->colors, t->num, -1, -1) != NULL;
	}
	if (t->nsqueeze == 0 && !default_squeeze(t, m))
		return 0;
	for (k = 0; k < t->nsqueeze; k++) {
		const Squeeze *s = &t->squeeze[k];
		int end = s->begin + s->num, offset = s->in_place ? end : m->n;

		if (end > m->n || s->num < 1)
			return 0;
		if (s->begin < m->meta) {
			if (end > m->meta || !s->in_place)
				return 0;
			m->meta += s->num;
		}
		for (i = s->begin; i < end; i++) {
			Channel c = m->c[i];
			int w = c.w, h = c.h;

			if (c.hshift > 30 || c.vshift > 30)
				return 0;
			if (s->horizontal) {
				m->c[i].w = half_up(c.w);
				if (c.hshift >= 0)
					m->c[i].hshift++;
				w = c.w - m->c[i].w;
			} else {
				m->c[i].h = half_up(c.h);
				if (c.vshift >= 0)
					m->c[i].vshift++;
				h = c.h - m->c[i].h;
			}
			if (image_insert(m, offset + i - s->begin, w, h, m->c[i].hshift, m->c[i].vshift) == NULL)
				return 0;
		}
	}
	return 1;
}

static int transform_read(Bits *b, Transform *t, const Image *m)
{
	int i;

	(void)m;
	memset(t, 0, sizeof(*t));
	t->id = (int)u(b, 2);
	if (t->id == 3)
		return 0;
	if (t->id != 2)
		t->begin = (int)u32(b, 3, 0, 6, 8, 10, 72, 13, 1096);
	if (t->id == 0) {
		t->type = (int)u32(b, 0, 6, 2, 0, 4, 2, 6, 10);
	} else if (t->id == 1) {
		t->num = (int)u32(b, 0, 1, 0, 3, 0, 4, 13, 1);
		t->colors = (int)u32(b, 8, 0, 10, 256, 12, 1280, 16, 5376);
		t->deltas = (int)u32(b, 0, 0, 8, 1, 10, 257, 16, 1281);
		t->predictor = (int)u(b, 4);
		if (t->predictor > 13)
			return 0;
	} else {
		t->nsqueeze = (int)u32(b, 0, 0, 4, 1, 6, 9, 8, 41);
		if (t->nsqueeze) {
			t->squeeze = calloc((size_t)t->nsqueeze, sizeof(Squeeze));
			if (t->squeeze == NULL)
				return 0;
		}
		for (i = 0; i < t->nsqueeze; i++) {
			t->squeeze[i].horizontal = (int)u(b, 1);
			t->squeeze[i].in_place = (int)u(b, 1);
			t->squeeze[i].begin = (int)u32(b, 3, 0, 6, 8, 10, 72, 13, 1096);
			t->squeeze[i].num = (int)u32(b, 0, 1, 0, 2, 0, 3, 4, 4);
		}
	}
	return !b->bad;
}

static int32_t wrap(int64_t v)
{
	return (int32_t)(uint32_t)(uint64_t)v;
}

static int inverse_rct(const Transform *t, Image *m)
{
	int perm = t->type / 7, kind = t->type % 7, k;
	Channel *c = &m->c[t->begin];
	size_t i, n;
	int32_t *out[3];

	n = (size_t)c->w * (size_t)c->h;
	for (k = 0; k < 3; k++)
		if (c[k].w != c->w || c[k].h != c->h || !channel_alloc(&c[k]))
			return 0;
	out[0] = c[perm % 3].p;
	out[1] = c[(perm + 1 + perm / 3) % 3].p;
	out[2] = c[(perm + 2 - perm / 3) % 3].p;
	for (i = 0; i < n; i++) {
		int64_t x = c[0].p[i], y = c[1].p[i], z = c[2].p[i];

		if (kind == 6) {
			int64_t tmp = x - sar(z, 1);
			int64_t G = z + tmp, B = tmp - sar(y, 1), R = B + y;

			x = R, y = G, z = B;
		} else {
			if (kind & 1)
				z += x;
			if (kind >> 1 == 1)
				y += x;
			else if (kind >> 1 == 2)
				y += sar(x + z, 1);
		}
		out[0][i] = wrap(x);
		out[1][i] = wrap(y);
		out[2][i] = wrap(z);
	}
	return 1;
}

static const short delta_palette[72][3] = {
	{ 0, 0, 0 }, { 4, 4, 4 }, { 11, 0, 0 }, { 0, 0, -13 }, { 0, -12, 0 }, { -10, -10, -10 }, { -18, -18, -18 },
	{ -27, -27, -27 }, { -18, -18, 0 }, { 0, 0, -32 }, { -32, 0, 0 }, { -37, -37, -37 }, { 0, -32, -32 },
	{ 24, 24, 45 }, { 50, 50, 50 }, { -45, -24, -24 }, { -24, -45, -45 }, { 0, -24, -24 }, { -34, -34, 0 },
	{ -24, 0, -24 }, { -45, -45, -24 }, { 64, 64, 64 }, { -32, 0, -32 }, { 0, -32, 0 }, { -32, 0, 32 },
	{ -24, -45, -24 }, { 45, 24, 45 }, { 24, -24, -45 }, { -45, -24, 24 }, { 80, 80, 80 }, { 64, 0, 0 },
	{ 0, 0, -64 }, { 0, -64, -64 }, { -24, -24, 45 }, { 96, 96, 96 }, { 64, 64, 0 }, { 45, -24, -24 },
	{ 34, -34, 0 }, { 112, 112, 112 }, { 24, -45, -45 }, { 45, 45, -24 }, { 0, -32, 32 }, { 24, -24, 45 },
	{ 0, 96, 96 }, { 45, -24, 24 }, { 24, -45, -24 }, { -24, -45, 24 }, { 0, -64, 0 }, { 96, 0, 0 },
	{ 128, 128, 128 }, { 64, 0, 64 }, { 144, 144, 144 }, { 96, 96, 0 }, { -36, -36, 36 }, { 45, -24, -45 },
	{ 45, -45, -24 }, { 0, 0, -96 }, { 0, 128, 128 }, { 0, 96, 0 }, { 45, 24, -45 }, { -128, 0, 0 },
	{ 24, -45, 24 }, { -45, 24, -45 }, { 64, 0, -64 }, { 64, -64, -64 }, { 96, 0, 96 }, { 45, -45, 24 },
	{ 24, 45, -45 }, { 64, 64, -64 }, { 128, 128, 0 }, { 0, 0, -128 }, { -24, 45, -45 },
};

static int64_t palette_value(const Channel *pal, int64_t index, int c, int depth)
{
	int64_t top = ((int64_t)1 << depth) - 1;

	if (index < 0) {
		int64_t v;

		if (c >= 3)
			return 0;
		index = -(index + 1) % 143;
		v = delta_palette[(index + 1) >> 1][c] * (index & 1 ? 1 : -1);
		return depth > 8 ? v * ((int64_t)1 << (depth - 8)) : v;
	}
	if (index < pal->w)
		return pal->p[(size_t)c * (size_t)pal->w + (size_t)index];
	if (c >= 3)
		return 0;
	index -= pal->w;
	if (index < 64)
		return (index >> (2 * c)) % 4 * top / 4 + ((int64_t)1 << (depth > 3 ? depth - 3 : 0));
	index -= 64;
	for (; c > 0; c--)
		index /= 5;
	return index % 5 * top / 4;
}

static int inverse_palette(const Transform *t, Image *m, const WPHeader *wp, int depth)
{
	Channel pal = m->c[0], *in;
	int at = t->begin + 1, k, x, y, w, h, ok = 1;
	int32_t *index;

	if (at >= m->n || !channel_alloc(&m->c[0]) || !channel_alloc(&m->c[at]))
		return 0;
	pal = m->c[0];
	w = m->c[at].w;
	h = m->c[at].h;
	for (k = 1; k < t->num; k++)
		if ((in = image_insert(m, at + k, w, h, m->c[at].hshift, m->c[at].vshift)) == NULL ||
		    !channel_alloc(in))
			return 0;
	index = malloc(sizeof(int32_t) * ((size_t)w * (size_t)h + 1));
	if (index == NULL)
		return 0;
	memcpy(index, m->c[at].p, sizeof(int32_t) * (size_t)w * (size_t)h);
	for (k = 0; ok && k < t->num; k++) {
		Channel *c = &m->c[at + k];
		int weighted = t->predictor == 6;
		WP s;

		if (weighted && !wp_start(&s, wp, w)) {
			wp_end(&s);
			ok = 0;
			break;
		}
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++) {
				size_t i = (size_t)y * (size_t)w + (size_t)x;
				int64_t v = palette_value(&pal, index[i], k, depth), guess = 0, unused;

				/* a negative index is always a difference */
				if (t->deltas > 0 || t->predictor > 0) {
					Near o;

					neighbors(c, x, y, &o);
					if (weighted)
						guess = wp_predict(&s, x, y, o.N, o.W, o.NE, o.NW, o.NN, &unused);
					if (index[i] < t->deltas)
						v += predict(t->predictor, &o, guess);
				}
				c->p[i] = wrap(v);
				if (weighted)
					wp_update(&s, x, y, c->p[i]);
			}
		if (weighted)
			wp_end(&s);
	}
	free(index);
	image_remove(m, 0);
	m->meta -= t->begin + 1 < m->meta ? 2 - t->num : 1;
	return ok;
}

static int64_t tendency(int64_t B, int64_t a, int64_t n)
{
	int64_t d = 0;

	if (B >= a && a >= n) {
		d = (4 * B - 3 * n - a + 6) / 12;
		if (d - (d & 1) > 2 * (B - a))
			d = 2 * (B - a) + 1;
		if (d + (d & 1) > 2 * (a - n))
			d = 2 * (a - n);
	} else if (B <= a && a <= n) {
		d = (4 * B - 3 * n - a - 6) / 12;
		if (d + (d & 1) < 2 * (B - a))
			d = 2 * (B - a) - 1;
		if (d - (d & 1) < 2 * (a - n))
			d = 2 * (a - n);
	}
	return d;
}

/* two channels, the averages and what is left of the differences, back into one */
static int unsqueeze(Channel *avg, Channel *res, int horizontal)
{
	Channel o = *avg;
	int len, lines, rest, i, k;
	size_t sa, la, sr, lr, so, lo;	/* steps along the line, and between lines */

	if (!channel_alloc(avg) || !channel_alloc(res))
		return 0;
	if (horizontal) {
		o.w += res->w;
		o.hshift -= o.hshift > 0;
		len = avg->w, rest = res->w, lines = avg->h;
		sa = sr = so = 1;
		la = (size_t)avg->w, lr = (size_t)res->w, lo = (size_t)o.w;
		if (res->h != avg->h)
			return 0;
	} else {
		o.h += res->h;
		o.vshift -= o.vshift > 0;
		len = avg->h, rest = res->h, lines = avg->w;
		sa = so = sr = (size_t)avg->w;
		la = lr = lo = 1;
		if (res->w != avg->w)
			return 0;
	}
	if (len - rest != 0 && len - rest != 1)
		return 0;
	o.p = NULL;
	if (!channel_alloc(&o))
		return 0;
	for (k = 0; k < lines; k++) {
		const int32_t *a = avg->p + (size_t)k * la, *r = res->p + (size_t)k * lr;
		int32_t *out = o.p + (size_t)k * lo;

		for (i = 0; i < rest; i++) {
			int64_t v = a[(size_t)i * sa], next = i + 1 < len ? a[(size_t)(i + 1) * sa] : v;
			int64_t before = i ? out[(size_t)(2 * i - 1) * so] : v;
			int64_t d = r[(size_t)i * sr] + tendency(before, v, next), first = v + d / 2;

			out[(size_t)(2 * i) * so] = wrap(first);
			out[(size_t)(2 * i + 1) * so] = wrap(first - d);
		}
		if (len > rest)
			out[(size_t)(2 * rest) * so] = a[(size_t)rest * sa];
	}
	free(avg->p);
	*avg = o;
	return 1;
}

static int inverse_squeeze(const Transform *t, Image *m)
{
	int k, i;

	for (k = t->nsqueeze - 1; k >= 0; k--) {
		const Squeeze *s = &t->squeeze[k];
		int end = s->begin + s->num, offset = s->in_place ? end : m->n - s->num;

		if (offset + s->num > m->n || offset < end)
			return 0;
		if (s->begin < m->meta)
			m->meta -= s->num;
		for (i = 0; i < s->num; i++)
			if (!unsqueeze(&m->c[s->begin + i], &m->c[offset + i], s->horizontal))
				return 0;
		for (i = s->num - 1; i >= 0; i--)
			image_remove(m, offset + i);
	}
	return 1;
}

/* --- a modular bitstream: header, channels ------------------------------------- */

typedef struct {
	WPHeader wp;
	Transform *t;
	int n;
} Header;

static void header_free(Header *h)
{
	int i;

	for (i = 0; i < h->n; i++)
		free(h->t[i].squeeze);
	free(h->t);
	memset(h, 0, sizeof(*h));
}

static int header_undo(Header *h, Image *m, int depth)
{
	int i, ok = 1;

	for (i = h->n - 1; ok && i >= 0; i--)
		ok = h->t[i].id == 0 ? inverse_rct(&h->t[i], m) :
			h->t[i].id == 1 ? inverse_palette(&h->t[i], m, &h->wp, depth) : inverse_squeeze(&h->t[i], m);
	return ok;
}

/* the channels up to limit, the meta ones always; *next: the first one that is not here */
static int modular_read(Bits *b, Image *m, Header *h, const Tree *global, int stream, int limit, int *next)
{
	Tree local;
	Reader r;
	const Tree *t = global;
	int i, use_global, ok = 1, widest = 0;
	long count = 0;

	memset(h, 0, sizeof(*h));
	memset(&local, 0, sizeof(local));
	*next = 0;
	if (m->n == 0)
		return 1;
	use_global = (int)u(b, 1);
	h->wp = (WPHeader){ 16, 10, { 7, 7, 7, 0, 0 }, { 13, 12, 12, 12 } };
	if (!u(b, 1)) {
		h->wp.p1 = (int)u(b, 5);
		h->wp.p2 = (int)u(b, 5);
		for (i = 0; i < 5; i++)
			h->wp.p3[i] = (int)u(b, 5);
		for (i = 0; i < 4; i++)
			h->wp.w[i] = (int)u(b, 4);
	}
	h->n = (int)u32(b, 0, 0, 0, 1, 4, 2, 8, 18);
	if (b->bad)
		h->n = 0;
	h->t = calloc((size_t)h->n + 1, sizeof(Transform));
	if (h->t == NULL) {
		h->n = 0;
		return 0;
	}
	for (i = 0; i < h->n; i++)
		if (!transform_read(b, &h->t[i], m) || !transform_apply(&h->t[i], m))
			return 0;
	for (i = 0; i < m->n; i++) {
		if (i >= m->meta && (m->c[i].w > limit || m->c[i].h > limit))
			break;
		if (m->c[i].w > widest)
			widest = m->c[i].w;
		count += (long)m->c[i].w * m->c[i].h;
		if (count > MAX_PIXELS || (count > 0 && b->bad))
			return 0;
	}
	*next = i;
	if (b->bad)
		return 0;
	if (!use_global) {
		ok = tree_read(b, &local);
		t = &local;
	}
	if (ok && (t == NULL || t->node == NULL))
		ok = 0;
	if (ok) {
		ok = reader_start(b, &r, &t->code, (uint32_t)widest);
		for (i = 0; ok && i < *next; i++) {
			if (m->c[i].w == 0 || m->c[i].h == 0)
				continue;
			ok = channel_alloc(&m->c[i]) && decode_channel(b, &r, t, &h->wp, m, i, stream);
		}
		ok = reader_end(b, &r) && ok;
	}
	tree_free(&local);
	return ok;
}

/* --- the file -------------------------------------------------------------------- */

typedef struct {
	int w, h, orientation, gray, depth, extra, alpha, alpha_depth;	/* alpha: its extra channel, -1 none */
} Info;

/* one picture of the file: the image, or a part kept for its patches */
typedef struct {
	int w, h, group_shift, last, patches;
	int keep;	/* the reference it is, -1: the image itself */
} Frame;

/* a rectangle of a reference, put at x, y */
typedef struct {
	int ref, x0, y0, w, h, x, y, modes;	/* modes: where its channels' are in the list */
} Patch;

typedef struct {
	Patch *p;
	unsigned char *mode;	/* of the colors, then of each extra channel */
	int n, nmodes;
} Patches;

static void read_size(Bits *b, int *w, int *h)
{
	static const int num[8] = { 0, 1, 12, 4, 3, 16, 5, 2 }, den[8] = { 1, 1, 10, 3, 2, 9, 4, 1 };
	int small = (int)u(b, 1);
	uint32_t y = small ? (u(b, 5) + 1) * 8 : u32(b, 9, 1, 13, 1, 18, 1, 30, 1), x, ratio = u(b, 3);

	if (ratio)
		x = (uint32_t)((uint64_t)y * (uint64_t)num[ratio] / (uint64_t)den[ratio]);
	else
		x = small ? (u(b, 5) + 1) * 8 : u32(b, 9, 1, 13, 1, 18, 1, 30, 1);
	*w = x > 1u << 30 ? 0 : (int)x;
	*h = y > 1u << 30 ? 0 : (int)y;
}

/* bits of a sample; 0: floats, or more than are read here */
static int read_depth(Bits *b)
{
	int n;

	if (u(b, 1)) {
		u32(b, 0, 32, 0, 16, 0, 24, 6, 1);
		u(b, 4);
		return 0;
	}
	n = (int)u32(b, 0, 8, 0, 10, 0, 12, 6, 1);
	return n <= 16 ? n : 0;
}

/* sRGB, gray or not; anything else is for convert.c */
static int read_color(Bits *b, Info *in)
{
	uint32_t space;

	if (u(b, 1))
		return 1;
	if (u(b, 1))
		return 0;	/* an ICC profile */
	space = uenum(b);
	in->gray = space == 1;
	if (space > 1 || uenum(b) != 1 || (space == 0 && uenum(b) != 1))
		return 0;
	if (u(b, 1) || uenum(b) != 13)
		return 0;	/* a gamma, another transfer function */
	uenum(b);	/* the rendering intent */
	return 1;
}

static int read_metadata(Bits *b, Info *in)
{
	int i, extra_fields, w, h;

	in->orientation = 1;
	in->alpha = -1;
	if (u(b, 1))
		return 0;	/* the default: XYB */
	extra_fields = (int)u(b, 1);
	if (extra_fields) {
		in->orientation = 1 + (int)u(b, 3);
		if (u(b, 1))
			read_size(b, &w, &h);
		if (u(b, 1))
			return 0;	/* a preview */
		if (u(b, 1))
			return 0;	/* an animation */
	}
	in->depth = read_depth(b);
	u(b, 1);	/* 16-bit buffers are enough */
	in->extra = (int)u32(b, 0, 0, 0, 1, 4, 2, 12, 1);
	if (in->depth == 0 || in->extra > 64)
		return 0;
	for (i = 0; i < in->extra; i++) {
		uint32_t type = 0, n;
		int depth = 8;

		if (!u(b, 1)) {
			type = uenum(b);
			depth = read_depth(b);
			if (u32(b, 0, 0, 0, 3, 0, 4, 3, 1))
				return 0;	/* smaller than the image */
			for (n = u32(b, 0, 0, 4, 0, 5, 16, 10, 48); n > 0 && !b->bad; n--)
				u(b, 8);
			if (type == 0 && u(b, 1))
				return 0;	/* premultiplied */
			if (type == 2)
				return 0;	/* a spot color is painted over */
			if (type == 5)
				u32(b, 0, 1, 2, 0, 4, 3, 8, 19);
		}
		if (depth == 0)
			return 0;
		if (type == 0 && in->alpha < 0) {
			in->alpha = i;
			in->alpha_depth = depth;
		}
	}
	if (u(b, 1))
		return 0;	/* XYB */
	if (!read_color(b, in))
		return 0;
	if (extra_fields && !u(b, 1))
		return 0;	/* tone mapping */
	extensions(b);
	if (!u(b, 1))
		return 0;	/* upsampling of its own */
	return !b->bad;
}

/* the whole image or a reference, as it is: no filter, nothing blended */
static int read_frame(Bits *b, const Info *in, Frame *f)
{
	uint32_t n;
	uint64_t flags;
	int i, type;

	align(b);
	memset(f, 0, sizeof(*f));
	f->w = in->w;
	f->h = in->h;
	f->keep = -1;
	if (u(b, 1))
		return 0;	/* the default: VarDCT */
	type = (int)u(b, 2);
	if ((type != 0 && type != 2) || u(b, 1) != 1)
		return 0;
	flags = u64(b);
	f->patches = (flags & 2) != 0;
	if ((flags & ~(uint64_t)(128 | 2)) != 0 || (f->patches && type != 0))
		return 0;	/* noise, splines */
	if (u(b, 1))
		return 0;	/* YCbCr */
	for (i = 0; i <= in->extra; i++)
		if (u(b, 2))
			return 0;	/* upsampled */
	f->group_shift = (int)u(b, 2);
	if (type == 0) {
		if (u(b, 2))
			return 0;	/* several passes */
		if (u(b, 1))
			return 0;	/* a part of the image */
		for (i = 0; i <= in->extra; i++)
			if (u(b, 2))
				return 0;	/* blended */
		f->last = (int)u(b, 1);
		if (!f->last)
			return 0;	/* layers */
	} else {
		if (u(b, 1)) {
			uint32_t w = u32(b, 8, 0, 11, 256, 14, 2304, 30, 18688);
			uint32_t h = u32(b, 8, 0, 11, 256, 14, 2304, 30, 18688);

			if (w == 0 || h == 0 || w > 1u << 30 || h > MAX_PIXELS / w)
				return 0;
			f->w = (int)w;
			f->h = (int)h;
		}
		f->keep = (int)u(b, 2);
		u(b, 1);	/* before the color transform or after: there is none */
	}
	for (n = u32(b, 0, 0, 4, 0, 5, 16, 10, 48); n > 0 && !b->bad; n--)
		u(b, 8);
	if (u(b, 1) || u(b, 1) || u(b, 2))
		return 0;	/* the restoration filters */
	extensions(b);
	extensions(b);
	return !b->bad;
}

/* the sections, in the order they are read: offsets (bytes) and sizes */
static int read_toc(Bits *b, int n, size_t *offset, size_t *size)
{
	int *order = NULL, i, k, ok = 1;
	size_t at;

	if (u(b, 1)) {
		Code c;
		Reader r;
		uint32_t end, last = 0;

		order = calloc((size_t)n, sizeof(int));
		if (order == NULL)
			return 0;
		memset(&r, 0, sizeof(r));
		ok = code_read(b, &c, 8, 1) && reader_start(b, &r, &c, 0);
#define TOC_CONTEXT(v) (ceil_log2((v) + 1) < 7 ? ceil_log2((v) + 1) : 7)
		end = ok ? read_int(b, &r, TOC_CONTEXT((uint32_t)n)) : 0;
		if (end > (uint32_t)n)
			ok = 0;
		for (i = 0; ok && i < n; i++) {
			last = (uint32_t)i < end ? read_int(b, &r, TOC_CONTEXT(last)) : 0;
			if (last >= (uint32_t)(n - i))
				ok = 0;
			order[i] = (int)last;
		}
		if (r.code)
			ok = reader_end(b, &r) && ok;
		code_free(&c);
		/* a Lehmer code: each one counts those still left */
		if (ok) {
			int *left = malloc(sizeof(int) * (size_t)n);

			if (left == NULL) {
				free(order);
				return 0;
			}
			for (i = 0; i < n; i++)
				left[i] = i;
			for (i = 0; i < n; i++) {
				k = order[i];
				order[i] = left[k];
				memmove(left + k, left + k + 1, sizeof(int) * (size_t)(n - i - k - 1));
			}
			free(left);
		}
	}
	align(b);
	for (i = 0; ok && i < n; i++)
		size[i] = u32(b, 10, 0, 14, 1024, 22, 17408, 30, 4211712);
	align(b);
	at = b->pos >> 3;
	for (i = 0; ok && i < n; i++) {
		offset[i] = at;
		if (size[i] > b->size - at)
			ok = 0;
		else
			at += size[i];
	}
	if (ok && order) {
		/* order[i]: where in the file the i-th section is */
		size_t *o = malloc(sizeof(size_t) * 2 * (size_t)n);

		if (o == NULL)
			ok = 0;
		for (i = 0; o && i < n; i++) {
			o[2 * i] = offset[i];
			o[2 * i + 1] = size[i];
		}
		for (i = 0; o && i < n; i++) {
			offset[i] = o[2 * order[i]];
			size[i] = o[2 * order[i] + 1];
		}
		free(o);
	}
	free(order);
	return ok && !b->bad;
}

/* the part of the channels in a group; what is not decoded in the global section */
static int read_group(Bits *b, Image *m, int first, const Tree *t, int stream, long x0, long y0, long dim, int min,
		      int max, int depth)
{
	Image part;
	Header h;
	int i, k, y, next, ok = 1;
	int *from;

	memset(&part, 0, sizeof(part));
	memset(&h, 0, sizeof(h));
	from = calloc((size_t)m->n + 1, sizeof(int));
	if (from == NULL)
		return 0;
	for (i = first, k = 0; ok && i < m->n; i++) {
		Channel *c = &m->c[i];
		int hs = c->hshift < 0 ? 0 : c->hshift, vs = c->vshift < 0 ? 0 : c->vshift, s = hs < vs ? hs : vs;
		long x = x0 >> hs, yy = y0 >> vs, w = dim >> hs, hh = dim >> vs;

		if (s < min || s > max)
			continue;
		if (w > c->w - x)
			w = c->w - x;
		if (hh > c->h - yy)
			hh = c->h - yy;
		if (w <= 0 || hh <= 0)
			continue;
		ok = image_insert(&part, part.n, (int)w, (int)hh, c->hshift, c->vshift) != NULL && channel_alloc(c);
		from[k++] = i;
	}
	ok = ok && modular_read(b, &part, &h, t, stream, 1 << 30, &next) && header_undo(&h, &part, depth) && part.n == k;
	for (i = 0; ok && i < k; i++) {
		Channel *c = &m->c[from[i]], *p = &part.c[i];
		long x = x0 >> (c->hshift < 0 ? 0 : c->hshift), yy = y0 >> (c->vshift < 0 ? 0 : c->vshift);

		ok = channel_alloc(p) && x + p->w <= c->w && yy + p->h <= c->h;
		for (y = 0; ok && y < p->h; y++)
			memcpy(c->p + (size_t)(yy + y) * (size_t)c->w + (size_t)x, p->p + (size_t)y * (size_t)p->w,
			       sizeof(int32_t) * (size_t)p->w);
	}
	header_free(&h);
	image_free(&part);
	free(from);
	return ok;
}

/* --- patches */

enum { PATCH_COUNT, PATCH_REF, PATCH_SIZE, PATCH_FROM, PATCH_AT, PATCH_MODE, PATCH_OFFSET, PATCH_COPIES, PATCH_ALPHA,
       PATCH_CLAMP, PATCH_CONTEXTS };

static void patches_free(Patches *p)
{
	free(p->p);
	free(p->mode);
	memset(p, 0, sizeof(*p));
}

static int inside(uint32_t at, uint32_t size, int limit)
{
	return size <= (uint32_t)limit && at <= (uint32_t)limit - size;
}

static int patches_read(Bits *b, Patches *l, const Info *in, const Frame *f, const Image *refs, int colors)
{
	Code c;
	Reader r;
	uint32_t refcount, i, k;
	int e, ok, room = 0, modes = 0, each = 1 + in->extra;

	memset(&r, 0, sizeof(r));
	ok = code_read(b, &c, PATCH_CONTEXTS, 1) && reader_start(b, &r, &c, 0);
	refcount = ok ? read_int(b, &r, PATCH_COUNT) : 0;
	for (i = 0; ok && i < refcount; i++) {
		uint32_t ref = read_int(b, &r, PATCH_REF), x0 = read_int(b, &r, PATCH_FROM), y0 = read_int(b, &r, PATCH_FROM);
		uint32_t w = read_int(b, &r, PATCH_SIZE) + 1, h = read_int(b, &r, PATCH_SIZE) + 1;
		uint32_t copies = read_int(b, &r, PATCH_COPIES) + 1;
		int64_t x = 0, y = 0;

		if (b->bad || ref > 3 || refs[ref].n != colors + in->extra || w == 0 || h == 0 ||
		    !inside(x0, w, refs[ref].c[0].w) || !inside(y0, h, refs[ref].c[0].h))
			ok = 0;
		for (k = 0; ok && k < copies; k++) {
			Patch *p;

			if (l->n == room) {
				Patch *bigger;
				unsigned char *more;

				room = room ? room * 2 : 32;
				bigger = room > MAX_TREE ? NULL : realloc(l->p, sizeof(Patch) * (size_t)room);
				if (bigger)
					l->p = bigger;
				more = bigger ? realloc(l->mode, (size_t)room * (size_t)each) : NULL;
				if (more == NULL) {
					ok = 0;
					break;
				}
				l->mode = more;
			}
			if (k == 0) {
				x = read_int(b, &r, PATCH_AT);
				y = read_int(b, &r, PATCH_AT);
			} else {
				x += sign(read_int(b, &r, PATCH_OFFSET));
				y += sign(read_int(b, &r, PATCH_OFFSET));
			}
			if (b->bad || x < 0 || y < 0 || x > f->w || y > f->h || !inside((uint32_t)x, w, f->w) ||
			    !inside((uint32_t)y, h, f->h)) {
				ok = 0;
				break;
			}
			p = &l->p[l->n++];
			*p = (Patch){ (int)ref, (int)x0, (int)y0, (int)w, (int)h, (int)x, (int)y, modes };
			for (e = 0; e < each; e++) {
				uint32_t mode = read_int(b, &r, PATCH_MODE);

				/* none, replace, add: what lossless images have; the rest multiply and blend */
				if (mode > 2)
					ok = 0;
				l->mode[modes++] = (unsigned char)mode;
			}
		}
		ok = ok && !b->bad;
	}
	if (r.code)
		ok = reader_end(b, &r) && ok;
	code_free(&c);
	return ok;
}

static int patches_add(const Patches *l, Image *m, Image *refs, int colors)
{
	int i, k, x, y;

	for (i = 0; i < l->n; i++) {
		const Patch *p = &l->p[i];

		for (k = 0; k < m->n; k++) {
			int mode = l->mode[p->modes + (k < colors ? 0 : 1 + k - colors)];
			Channel *from = &refs[p->ref].c[k], *to = &m->c[k];

			if (mode == 0)
				continue;
			if (!channel_alloc(from) || !channel_alloc(to))
				return 0;
			for (y = 0; y < p->h; y++) {
				const int32_t *s = from->p + (size_t)(p->y0 + y) * (size_t)from->w + p->x0;
				int32_t *d = to->p + (size_t)(p->y + y) * (size_t)to->w + p->x;

				for (x = 0; x < p->w; x++)
					d[x] = mode == 1 ? s[x] : wrap((int64_t)d[x] + s[x]);
			}
		}
	}
	return 1;
}

static int read_image(Bits *b, const Info *in, const Frame *f, Image *refs, Image *m)
{
	long dim = 128L << f->group_shift, lfdim = dim * 8;
	long gw = (f->w + dim - 1) / dim, gh = (f->h + dim - 1) / dim;
	long lw = (f->w + lfdim - 1) / lfdim, lh = (f->h + lfdim - 1) / lfdim, i;
	long n = gw * gh == 1 ? 1 : 2 + lw * lh + gw * gh;
	size_t *offset = calloc((size_t)n, sizeof(size_t)), *size = calloc((size_t)n, sizeof(size_t)), end = 0;
	Tree tree;
	Header h;
	Patches patches;
	int ok, k, next = 0, colors = in->gray ? 1 : 3;
	Bits s = { 0 };

	memset(&tree, 0, sizeof(tree));
	memset(&h, 0, sizeof(h));
	memset(&patches, 0, sizeof(patches));
	ok = offset && size && read_toc(b, (int)n, offset, size);
	for (i = 0; ok && i < n; i++)
		if (offset[i] + size[i] > end)
			end = offset[i] + size[i];
	for (k = 0; ok && k < colors + in->extra; k++)
		ok = image_insert(m, m->n, f->w, f->h, 0, 0) != NULL;
	if (ok) {
		s = (Bits){ b->data + offset[0], size[0], 0, 0 };
		if (f->patches)
			ok = patches_read(&s, &patches, in, f, refs, colors);
		if (!u(&s, 1)) {	/* the quantization of the LF, of no use here */
			u(&s, 16);
			u(&s, 16);
			u(&s, 16);
		}
		if (ok && u(&s, 1))
			ok = tree_read(&s, &tree);
		ok = ok && modular_read(&s, m, &h, &tree, 0, (int)dim, &next);
	}
	/* a single section has the groups in it too, one after the other */
	for (i = 0; ok && i < lw * lh; i++) {
		if (n > 1)
			s = (Bits){ b->data + offset[1 + i], size[1 + i], 0, 0 };
		ok = read_group(&s, m, next, &tree, (int)(1 + lw * lh + i), i % lw * lfdim, i / lw * lfdim, lfdim, 3, 1000,
				in->depth);
	}
	for (i = 0; ok && i < gw * gh; i++) {
		if (n > 1)
			s = (Bits){ b->data + offset[2 + lw * lh + i], size[2 + lw * lh + i], 0, 0 };
		ok = read_group(&s, m, next, &tree, (int)(1 + 3 * lw * lh + 17 + i), i % gw * dim, i / gw * dim, dim, 0, 2,
				in->depth);
	}
	ok = ok && header_undo(&h, m, in->depth) && m->n == colors + in->extra;
	for (k = 0; ok && k < m->n; k++)
		ok = m->c[k].w == f->w && m->c[k].h == f->h;
	ok = ok && patches_add(&patches, m, refs, colors);
	patches_free(&patches);
	header_free(&h);
	tree_free(&tree);
	free(offset);
	free(size);
	b->pos = end * 8;
	return ok;
}

static unsigned char to8(int32_t v, int depth)
{
	int32_t top = (int32_t)((1L << depth) - 1);

	v = v < 0 ? 0 : v > top ? top : v;
	return (unsigned char)(depth == 8 ? v : ((int64_t)v * 255 + top / 2) / top);
}

/* where the pixel x, y of the file goes in the image shown upright */
static void upright(const Info *in, int x, int y, int *ox, int *oy)
{
	int w = in->w, h = in->h;

	switch (in->orientation) {
	case 2: *ox = w - 1 - x, *oy = y; break;
	case 3: *ox = w - 1 - x, *oy = h - 1 - y; break;
	case 4: *ox = x, *oy = h - 1 - y; break;
	case 5: *ox = y, *oy = x; break;
	case 6: *ox = h - 1 - y, *oy = x; break;
	case 7: *ox = h - 1 - y, *oy = w - 1 - x; break;
	case 8: *ox = y, *oy = w - 1 - x; break;
	default: *ox = x, *oy = y;
	}
}

static RImage *make_image(const Info *in, Image *m)
{
	int turned = in->orientation > 4, x, y, k, ox, oy, colors = in->gray ? 1 : 3;
	RImage *img;
	const Channel *a = in->alpha >= 0 ? &m->c[colors + in->alpha] : NULL;

	for (k = 0; k < m->n; k++)
		if (m->c[k].w != in->w || m->c[k].h != in->h || !channel_alloc(&m->c[k]))
			return NULL;
	img = RCreateImage((unsigned)(turned ? in->h : in->w), (unsigned)(turned ? in->w : in->h), a != NULL);
	if (img == NULL)
		return NULL;
	for (y = 0; y < in->h; y++)
		for (x = 0; x < in->w; x++) {
			size_t i = (size_t)y * (size_t)in->w + (size_t)x, bpp = a ? 4 : 3;
			unsigned char *d;

			upright(in, x, y, &ox, &oy);
			d = img->data + ((size_t)oy * (size_t)img->width + (size_t)ox) * bpp;
			for (k = 0; k < 3; k++)
				d[k] = to8(m->c[in->gray ? 0 : k].p[i], in->depth);
			if (a)
				d[3] = to8(a->p[i], in->alpha_depth);
		}
	return img;
}

/* the codestream of a file in boxes, put together in place; 0: none */
static size_t unbox(unsigned char *d, size_t size)
{
	size_t at = 0, out = 0;

	while (size - at >= 8) {
		uint64_t len = (uint32_t)d[at] << 24 | (uint32_t)d[at + 1] << 16 | (uint32_t)d[at + 2] << 8 | d[at + 3];
		size_t head = 8;
		unsigned char type[4];

		memcpy(type, d + at + 4, 4);
		if (len == 1) {
			int i;

			if (size - at < 16)
				return 0;
			for (len = 0, i = 8; i < 16; i++)
				len = len << 8 | d[at + (size_t)i];
			head = 16;
		} else if (len == 0) {
			len = size - at;
		}
		if (len < head || len > size - at)
			return 0;
		if (memcmp(type, "jxlp", 4) == 0)
			head += 4;
		if (memcmp(type, "jxlc", 4) == 0 || memcmp(type, "jxlp", 4) == 0) {
			if (len < head)
				return 0;
			memmove(d + out, d + at + head, (size_t)len - head);
			out += (size_t)len - head;
		}
		at += (size_t)len;
	}
	return out;
}

RImage *R_LoadJXL(const char *file)
{
	FILE *f = fopen(file, "rb");
	unsigned char *data = NULL;
	long size = -1;
	RImage *img = NULL;
	Info in;
	Image m, refs[4];
	Bits b;
	int i;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) == 0)
		size = ftell(f);
	rewind(f);
	if (size > 0 && size <= MAX_FILE)
		data = malloc((size_t)size);
	if (data == NULL || fread(data, 1, (size_t)size, f) != (size_t)size) {
		RErrorCode = size > 0 && data ? RERR_READ : RERR_NOMEMORY;
		free(data);
		fclose(f);
		return NULL;
	}
	fclose(f);
	memset(&in, 0, sizeof(in));
	memset(&m, 0, sizeof(m));
	memset(refs, 0, sizeof(refs));
	if (size >= 12 && memcmp(data, "\0\0\0\x0CJXL \r\n\x87\n", 12) == 0)
		size = (long)unbox(data, (size_t)size);
	RErrorCode = RERR_BADFORMAT;
	b = (Bits){ data, (size_t)size, 0, 0 };
	if (size > 2 && data[0] == 0xFF && data[1] == 0x0A) {
		skip(&b, 16);
		read_size(&b, &in.w, &in.h);
		if (!b.bad && in.w > 0 && in.h > 0 && in.w <= MAX_PIXELS / in.h && read_metadata(&b, &in)) {
			Frame frame;
			int more = 1, frames;

			/* the references the patches come from, then the image */
			for (frames = 0; more && frames < MAX_FRAMES && read_frame(&b, &in, &frame); frames++) {
				Image now;

				memset(&now, 0, sizeof(now));
				if (!read_image(&b, &in, &frame, refs, &now)) {
					RErrorCode = RERR_BADIMAGEFILE;
					image_free(&now);
					break;
				}
				more = !frame.last;
				if (frame.keep >= 0) {
					image_free(&refs[frame.keep]);
					refs[frame.keep] = now;
				} else {
					m = now;
					img = make_image(&in, &m);
				}
			}
		}
	}
	for (i = 0; i < 4; i++)
		image_free(&refs[i]);
	image_free(&m);
	free(data);
	return img;
}
