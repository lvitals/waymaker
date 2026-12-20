/*
 * grapheme.c -- grapheme clusters (Unicode Standard Annex #29): what a
 * reader takes for one character, an e and its accent, a flag of two
 * regional indicators, an emoji of several joined by ZWJ, a Hangul
 * syllable of jamo, an Indic conjunct. The cursor of the text widgets
 * moves over them and Backspace takes one away.
 *
 * The rules GB3 to GB999 are followed as written, on the properties of
 * graphemeclass.c (made by tools/gengrapheme).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "grapheme.h"

typedef struct {
	unsigned char gcb, pictographic, incb;
} Props;

#define DIRECT_CODE_POINTS 0x800	/* the scripts of most text: looked up once, then read */

static Props searchProps(unsigned cp)
{
	Props p = { W_GCB_OTHER, 0, W_INCB_NONE };
	int lo = 0, hi = W_GraphemeRangeCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		const W_GraphemeRange *r = &W_GraphemeRanges[mid];

		if (cp < r->lo) {
			hi = mid - 1;
		} else if (cp > r->hi) {
			lo = mid + 1;
		} else {
			p.gcb = r->gcb;
			p.pictographic = r->pictographic;
			p.incb = r->incb;
			break;
		}
	}
	return p;
}

static Props propsOf(unsigned cp)
{
	static Props direct[DIRECT_CODE_POINTS];
	static Bool filled;

	if (cp >= DIRECT_CODE_POINTS)
		return searchProps(cp);
	if (!filled) {
		for (unsigned c = 0; c < DIRECT_CODE_POINTS; c++)
			direct[c] = searchProps(c);
		filled = True;
	}
	return direct[cp];
}

/* what has been seen of the cluster so far, for the rules that look further back than one character */
typedef struct {
	int regional;	/* regional indicators in a row before (GB12, GB13) */
	int emoji;	/* 1: a pictograph then Extend*; 2: and then a ZWJ (GB11) */
	int conjunct;	/* 1: an InCB consonant then InCB Extend or Linker; 2: a Linker among them (GB9c) */
} Context;

static Bool isControl(int gcb)
{
	return gcb == W_GCB_CR || gcb == W_GCB_LF || gcb == W_GCB_CONTROL;
}

/* whether a boundary is between a character of prev and one of cur */
static Bool breaks(Props prev, Props cur, const Context *c)
{
	if (prev.gcb == W_GCB_CR && cur.gcb == W_GCB_LF)
		return False;	/* GB3 */
	if (isControl(prev.gcb) || isControl(cur.gcb))
		return True;	/* GB4, GB5 */
	if (prev.gcb == W_GCB_L &&
	    (cur.gcb == W_GCB_L || cur.gcb == W_GCB_V || cur.gcb == W_GCB_LV || cur.gcb == W_GCB_LVT))
		return False;	/* GB6 */
	if ((prev.gcb == W_GCB_LV || prev.gcb == W_GCB_V) && (cur.gcb == W_GCB_V || cur.gcb == W_GCB_T))
		return False;	/* GB7 */
	if ((prev.gcb == W_GCB_LVT || prev.gcb == W_GCB_T) && cur.gcb == W_GCB_T)
		return False;	/* GB8 */
	if (cur.gcb == W_GCB_EXTEND || cur.gcb == W_GCB_ZWJ || cur.gcb == W_GCB_SPACING_MARK)
		return False;	/* GB9, GB9a */
	if (prev.gcb == W_GCB_PREPEND)
		return False;	/* GB9b */
	if (c->conjunct == 2 && cur.incb == W_INCB_CONSONANT)
		return False;	/* GB9c */
	if (prev.gcb == W_GCB_ZWJ && c->emoji == 2 && cur.pictographic)
		return False;	/* GB11 */
	if (prev.gcb == W_GCB_RI && cur.gcb == W_GCB_RI && c->regional % 2 == 1)
		return False;	/* GB12, GB13 */
	return True;	/* GB999 */
}

static void advance(Context *c, Props cur)
{
	c->regional = cur.gcb == W_GCB_RI ? c->regional + 1 : 0;
	if (cur.pictographic)
		c->emoji = 1;
	else if (c->emoji == 1 && cur.gcb == W_GCB_EXTEND)
		c->emoji = 1;
	else if (c->emoji == 1 && cur.gcb == W_GCB_ZWJ)
		c->emoji = 2;
	else
		c->emoji = 0;
	if (cur.incb == W_INCB_CONSONANT)
		c->conjunct = 1;
	else if (c->conjunct && cur.incb == W_INCB_LINKER)
		c->conjunct = 2;
	else if (!(c->conjunct && cur.incb == W_INCB_EXTEND))
		c->conjunct = 0;
}

int wutf8_next_grapheme(const char *s, size_t len)
{
	Context c = { 0, 0, 0 };
	unsigned cp;
	Props prev;
	size_t pos;

	if (len == 0)
		return 0;
	pos = (size_t)wutf8_decode(s, len, &cp);
	prev = propsOf(cp);
	advance(&c, prev);
	while (pos < len) {
		int n = wutf8_decode(s + pos, len - pos, &cp);
		Props cur = propsOf(cp);

		if (breaks(prev, cur, &c))
			break;
		advance(&c, cur);
		prev = cur;
		pos += (size_t)n;
	}
	return (int)pos;
}

/* a boundary at or before pos to start from: after a control character (GB4), not a CR before
 * an LF (GB3), or the start; the bytes up to limit are there */
static size_t safeStart(const char *s, size_t pos, size_t limit)
{
	while (pos > 0) {
		unsigned char b = (unsigned char)s[pos - 1];

		if ((b < 0x20 || b == 0x7F) && !(b == '\r' && pos < limit && s[pos] == '\n'))
			return pos;
		pos--;
	}
	return 0;
}

int W_GraphemeStart(const char *s, int len, int pos)
{
	size_t at, start;

	if (pos <= 0)
		return 0;
	if (pos >= len)
		return len;
	start = safeStart(s, (size_t)pos, (size_t)len);
	for (at = start; at < (size_t)pos;) {
		size_t next = at + (size_t)wutf8_next_grapheme(s + at, (size_t)len - at);

		if (next > (size_t)pos)
			break;
		at = next;
	}
	return (int)at;
}

int wutf8_prev_grapheme(const char *s, size_t pos)
{
	size_t at, start, last;

	if (pos == 0)
		return 0;
	start = safeStart(s, pos - 1, pos);
	/* the boundary just before pos: clusters from a sure one, up to pos (itself one) */
	for (at = last = start; at < pos;) {
		last = at;
		at += (size_t)wutf8_next_grapheme(s + at, pos - at);
	}
	return (int)(pos - last);
}
