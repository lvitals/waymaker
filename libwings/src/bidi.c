/*
 * bidi.c -- the Unicode Bidirectional Algorithm (UAX #9)
 *
 * Text is kept and edited in logical order, the order it is typed and
 * read; Hebrew and Arabic are drawn from right to left, the digits and
 * Latin words inside them from left to right. W_PaintGlyphs draws a line
 * through W_BidiLayout when W_BidiNeeded says it holds such letters, so
 * every label, button, menu and title follows; the text field places its
 * caret and selection with W_BidiCaretX and W_BidiOffsetAtX.
 *
 * What is done: the paragraph level (P2, P3), the explicit embeddings,
 * overrides and isolates (X1-X9), the weak types (W1-W7), the neutral
 * types (N1, N2), the implicit levels (I1, I2), the reset of whitespace
 * (L1), the reordering (L2) and the mirrored glyphs (L4). Simplified: the
 * rules run on each level run rather than on isolating run sequences (the
 * same unless a line holds isolates), and the bracket pairs (N0) are left
 * to N1 and N2, which place them right when their content has one
 * direction. The controls themselves (LRM, RLE, PDI...) are not drawn.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "bidi.h"

#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 125

W_BidiClass W_BidiClassOf(unsigned cp)
{
	int lo = 0, hi = W_BidiRangeCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (cp < W_BidiRanges[mid].lo)
			hi = mid - 1;
		else if (cp > W_BidiRanges[mid].hi)
			lo = mid + 1;
		else
			return (W_BidiClass)W_BidiRanges[mid].cls;
	}
	return W_BIDI_L;
}

Bool W_IsBidiControl(unsigned cp)
{
	return cp == 0x200E || cp == 0x200F || cp == 0x061C || (cp >= 0x202A && cp <= 0x202E) ||
	       (cp >= 0x2066 && cp <= 0x2069);
}

Bool W_BidiNeeded(const char *text, int length)
{
	int i = 0;

	if (text == NULL)
		return False;
	if (length < 0)
		length = (int)strlen(text);
	while (i < length) {
		unsigned cp;
		int n;
		W_BidiClass c;

		/* below U+0590 (the first Hebrew letter: 0xD6 0x90) nothing is from right to left */
		if ((unsigned char)text[i] < 0xD6) {
			i++;
			continue;
		}
		n = wutf8_decode(text + i, (size_t)(length - i), &cp);
		if (n <= 0)
			break;
		i += n;
		c = W_BidiClassOf(cp);
		if (c == W_BIDI_R || c == W_BIDI_AL || c == W_BIDI_AN || c == W_BIDI_RLE || c == W_BIDI_RLO ||
		    c == W_BIDI_RLI || c == W_BIDI_FSI || cp == 0x200F)
			return True;
	}
	return False;
}

/* the mirrored glyphs (BidiMirroring.txt): the pairs used in text */
static const unsigned short mirrorPairs[][2] = {
	{ 0x0028, 0x0029 }, { 0x003C, 0x003E }, { 0x005B, 0x005D }, { 0x007B, 0x007D }, { 0x00AB, 0x00BB },
	{ 0x0F3A, 0x0F3B }, { 0x0F3C, 0x0F3D }, { 0x169B, 0x169C }, { 0x2039, 0x203A }, { 0x2045, 0x2046 },
	{ 0x207D, 0x207E }, { 0x208D, 0x208E }, { 0x2208, 0x220B }, { 0x2209, 0x220C }, { 0x220A, 0x220D },
	{ 0x2215, 0x29F5 }, { 0x223C, 0x223D }, { 0x2243, 0x22CD }, { 0x2252, 0x2253 }, { 0x2254, 0x2255 },
	{ 0x2264, 0x2265 }, { 0x2266, 0x2267 }, { 0x2268, 0x2269 }, { 0x226A, 0x226B }, { 0x226E, 0x226F },
	{ 0x2270, 0x2271 }, { 0x2272, 0x2273 }, { 0x2274, 0x2275 }, { 0x2276, 0x2277 }, { 0x2278, 0x2279 },
	{ 0x227A, 0x227B }, { 0x227C, 0x227D }, { 0x227E, 0x227F }, { 0x2280, 0x2281 }, { 0x2282, 0x2283 },
	{ 0x2284, 0x2285 }, { 0x2286, 0x2287 }, { 0x2288, 0x2289 }, { 0x228A, 0x228B }, { 0x228F, 0x2290 },
	{ 0x2291, 0x2292 }, { 0x22A2, 0x22A3 }, { 0x22B0, 0x22B1 }, { 0x22B2, 0x22B3 }, { 0x22B4, 0x22B5 },
	{ 0x22B6, 0x22B7 }, { 0x22C9, 0x22CA }, { 0x22CB, 0x22CC }, { 0x22D0, 0x22D1 }, { 0x22D6, 0x22D7 },
	{ 0x22D8, 0x22D9 }, { 0x22DA, 0x22DB }, { 0x22DC, 0x22DD }, { 0x22DE, 0x22DF }, { 0x22E0, 0x22E1 },
	{ 0x22E2, 0x22E3 }, { 0x22E4, 0x22E5 }, { 0x22E6, 0x22E7 }, { 0x22E8, 0x22E9 }, { 0x22EA, 0x22EB },
	{ 0x22EC, 0x22ED }, { 0x22F0, 0x22F1 }, { 0x2308, 0x2309 }, { 0x230A, 0x230B }, { 0x2329, 0x232A },
	{ 0x2768, 0x2769 }, { 0x276A, 0x276B }, { 0x276C, 0x276D }, { 0x276E, 0x276F }, { 0x2770, 0x2771 },
	{ 0x2772, 0x2773 }, { 0x2774, 0x2775 }, { 0x27C3, 0x27C4 }, { 0x27C5, 0x27C6 }, { 0x27E6, 0x27E7 },
	{ 0x27E8, 0x27E9 }, { 0x27EA, 0x27EB }, { 0x27EC, 0x27ED }, { 0x27EE, 0x27EF }, { 0x2983, 0x2984 },
	{ 0x2985, 0x2986 }, { 0x2987, 0x2988 }, { 0x2989, 0x298A }, { 0x298B, 0x298C }, { 0x2993, 0x2994 },
	{ 0x2995, 0x2996 }, { 0x2997, 0x2998 }, { 0x29FC, 0x29FD }, { 0x2E02, 0x2E03 }, { 0x2E04, 0x2E05 },
	{ 0x2E09, 0x2E0A }, { 0x2E0C, 0x2E0D }, { 0x2E1C, 0x2E1D }, { 0x2E20, 0x2E21 }, { 0x2E22, 0x2E23 },
	{ 0x2E24, 0x2E25 }, { 0x2E26, 0x2E27 }, { 0x2E28, 0x2E29 }, { 0x3008, 0x3009 }, { 0x300A, 0x300B },
	{ 0x300C, 0x300D }, { 0x300E, 0x300F }, { 0x3010, 0x3011 }, { 0x3014, 0x3015 }, { 0x3016, 0x3017 },
	{ 0x3018, 0x3019 }, { 0x301A, 0x301B }, { 0xFE59, 0xFE5A }, { 0xFE5B, 0xFE5C }, { 0xFE5D, 0xFE5E },
	{ 0xFE64, 0xFE65 }, { 0xFF08, 0xFF09 }, { 0xFF1C, 0xFF1E }, { 0xFF3B, 0xFF3D }, { 0xFF5B, 0xFF5D },
	{ 0xFF5F, 0xFF60 }, { 0xFF62, 0xFF63 },
};

static unsigned mirrored(unsigned cp)
{
	size_t i;

	for (i = 0; i < sizeof(mirrorPairs) / sizeof(mirrorPairs[0]); i++) {
		if (mirrorPairs[i][0] == cp)
			return mirrorPairs[i][1];
		if (mirrorPairs[i][1] == cp)
			return mirrorPairs[i][0];
	}
	return cp;
}

static Bool isNeutral(W_BidiClass c)
{
	return c == W_BIDI_B || c == W_BIDI_S || c == W_BIDI_WS || c == W_BIDI_ON || c == W_BIDI_LRI ||
	       c == W_BIDI_RLI || c == W_BIDI_FSI || c == W_BIDI_PDI;
}

static Bool isIsolateInitiator(W_BidiClass c)
{
	return c == W_BIDI_LRI || c == W_BIDI_RLI || c == W_BIDI_FSI;
}

/* removed by X9: the embeddings, overrides and boundary neutrals */
static Bool isRemoved(W_BidiClass c)
{
	return c == W_BIDI_RLE || c == W_BIDI_LRE || c == W_BIDI_RLO || c == W_BIDI_LRO || c == W_BIDI_PDF ||
	       c == W_BIDI_BN;
}

/* P2, P3 on cls[from, to): -1 when there is no strong letter outside isolates */
static int firstStrong(const unsigned char *cls, int from, int to)
{
	int i, depth = 0;

	for (i = from; i < to; i++) {
		W_BidiClass c = (W_BidiClass)cls[i];

		if (isIsolateInitiator(c)) {
			depth++;
		} else if (c == W_BIDI_PDI) {
			if (depth > 0)
				depth--;
			else if (from > 0)
				return -1;	/* the end of the isolate whose direction is asked */
		} else if (depth == 0 && c == W_BIDI_L) {
			return 0;
		} else if (depth == 0 && (c == W_BIDI_R || c == W_BIDI_AL)) {
			return 1;
		}
	}
	return -1;
}

static int sessionLevel(void)
{
	return WMLanguageIsRightToLeft() ? 1 : 0;
}

/* the code points of the text and their classes */
typedef struct {
	int n;
	unsigned *cp;
	int *off, *len;
	unsigned char *cls, *type, *level;
} Text;

static void decode(const char *text, int length, Text *t)
{
	int i = 0;

	t->n = 0;
	t->cp = wmalloc(sizeof(unsigned) * (size_t)(length + 1));
	t->off = wmalloc(sizeof(int) * (size_t)(length + 1));
	t->len = wmalloc(sizeof(int) * (size_t)(length + 1));
	t->cls = wmalloc((size_t)length + 1);
	t->type = wmalloc((size_t)length + 1);
	t->level = wmalloc((size_t)length + 1);
	while (i < length) {
		unsigned cp;
		int n = wutf8_decode(text + i, (size_t)(length - i), &cp);

		if (n <= 0)
			break;
		t->cp[t->n] = cp;
		t->off[t->n] = i;
		t->len[t->n] = n;
		t->cls[t->n] = (unsigned char)W_BidiClassOf(cp);
		t->n++;
		i += n;
	}
}

static void freeText(Text *t)
{
	wfree(t->cp);
	wfree(t->off);
	wfree(t->len);
	wfree(t->cls);
	wfree(t->type);
	wfree(t->level);
}

int W_BidiParagraphLevel(const char *text, int length)
{
	Text t;
	int level;

	if (text == NULL)
		return sessionLevel();
	if (length < 0)
		length = (int)strlen(text);
	decode(text, length, &t);
	level = firstStrong(t.cls, 0, t.n);
	freeText(&t);
	return level < 0 ? sessionLevel() : level;
}

/* X1-X8: the explicit levels; type[] gets the overrides, the removed ones BN */
static void explicitLevels(Text *t, int base)
{
	struct {
		unsigned char level, override, isolate;	/* override: 0, or W_BIDI_L / W_BIDI_R + 1 */
	} stack[MAX_DEPTH + 2];
	int sp = 0, overflowIsolate = 0, overflowEmbedding = 0, validIsolate = 0, i;

	stack[0].level = (unsigned char)base;
	stack[0].override = 0;
	stack[0].isolate = 0;
	for (i = 0; i < t->n; i++) {
		W_BidiClass c = (W_BidiClass)t->cls[i];
		int top = stack[sp].level, next;

		t->type[i] = (unsigned char)c;
		switch (c) {
		case W_BIDI_RLE:
		case W_BIDI_LRE:
		case W_BIDI_RLO:
		case W_BIDI_LRO:
			next = (c == W_BIDI_RLE || c == W_BIDI_RLO) ? (top + 1) | 1 : (top + 2) & ~1;
			if (next <= MAX_DEPTH && overflowIsolate == 0 && overflowEmbedding == 0) {
				sp++;
				stack[sp].level = (unsigned char)next;
				stack[sp].override = c == W_BIDI_RLO ? W_BIDI_R + 1 : c == W_BIDI_LRO ? W_BIDI_L + 1 : 0;
				stack[sp].isolate = 0;
			} else if (overflowIsolate == 0) {
				overflowEmbedding++;
			}
			t->level[i] = (unsigned char)top;
			t->type[i] = W_BIDI_BN;
			break;
		case W_BIDI_RLI:
		case W_BIDI_LRI:
		case W_BIDI_FSI: {
			Bool rtl = c == W_BIDI_RLI;

			if (c == W_BIDI_FSI)
				rtl = firstStrong(t->cls, i + 1, t->n) == 1;
			t->level[i] = (unsigned char)top;
			if (stack[sp].override)
				t->type[i] = (unsigned char)(stack[sp].override - 1);
			next = rtl ? (top + 1) | 1 : (top + 2) & ~1;
			if (next <= MAX_DEPTH && overflowIsolate == 0 && overflowEmbedding == 0) {
				validIsolate++;
				sp++;
				stack[sp].level = (unsigned char)next;
				stack[sp].override = 0;
				stack[sp].isolate = 1;
			} else {
				overflowIsolate++;
			}
			break;
		}
		case W_BIDI_PDI:
			if (overflowIsolate > 0) {
				overflowIsolate--;
			} else if (validIsolate > 0) {
				overflowEmbedding = 0;
				while (sp > 0 && !stack[sp].isolate)
					sp--;
				if (sp > 0)
					sp--;
				validIsolate--;
			}
			t->level[i] = stack[sp].level;
			if (stack[sp].override)
				t->type[i] = (unsigned char)(stack[sp].override - 1);
			break;
		case W_BIDI_PDF:
			if (overflowIsolate == 0) {
				if (overflowEmbedding > 0)
					overflowEmbedding--;
				else if (sp > 0 && !stack[sp].isolate)
					sp--;
			}
			t->level[i] = (unsigned char)top;
			t->type[i] = W_BIDI_BN;
			break;
		case W_BIDI_B:
			t->level[i] = (unsigned char)base;
			break;
		case W_BIDI_BN:
			t->level[i] = (unsigned char)top;
			break;
		default:
			t->level[i] = (unsigned char)top;
			if (stack[sp].override)
				t->type[i] = (unsigned char)(stack[sp].override - 1);
			break;
		}
	}
}

/* W1-W7, N1, N2, I1, I2 on one level run: idx[] the code points kept, in order */
static void resolveRun(Text *t, const int *idx, int count, W_BidiClass sos, W_BidiClass eos)
{
	unsigned char *ty = wmalloc((size_t)count + 1);
	int level = t->level[idx[0]], k, j;
	W_BidiClass last, e = (level & 1) ? W_BIDI_R : W_BIDI_L;

	for (k = 0; k < count; k++)
		ty[k] = t->type[idx[k]];
	/* W1 */
	for (k = 0; k < count; k++)
		if (ty[k] == W_BIDI_NSM)
			ty[k] = k == 0 ? (unsigned char)sos :
				(isIsolateInitiator((W_BidiClass)ty[k - 1]) || ty[k - 1] == W_BIDI_PDI) ? W_BIDI_ON : ty[k - 1];
	/* W2, W3 */
	last = sos;
	for (k = 0; k < count; k++) {
		if (ty[k] == W_BIDI_L || ty[k] == W_BIDI_R || ty[k] == W_BIDI_AL)
			last = (W_BidiClass)ty[k];
		else if (ty[k] == W_BIDI_EN && last == W_BIDI_AL)
			ty[k] = W_BIDI_AN;
	}
	for (k = 0; k < count; k++)
		if (ty[k] == W_BIDI_AL)
			ty[k] = W_BIDI_R;
	/* W4 */
	for (k = 1; k + 1 < count; k++) {
		if (ty[k] == W_BIDI_ES && ty[k - 1] == W_BIDI_EN && ty[k + 1] == W_BIDI_EN)
			ty[k] = W_BIDI_EN;
		else if (ty[k] == W_BIDI_CS && ty[k - 1] == W_BIDI_EN && ty[k + 1] == W_BIDI_EN)
			ty[k] = W_BIDI_EN;
		else if (ty[k] == W_BIDI_CS && ty[k - 1] == W_BIDI_AN && ty[k + 1] == W_BIDI_AN)
			ty[k] = W_BIDI_AN;
	}
	/* W5 */
	for (k = 0; k < count; k++) {
		if (ty[k] != W_BIDI_ET)
			continue;
		for (j = k; j < count && ty[j] == W_BIDI_ET; j++)
			;
		if ((k > 0 && ty[k - 1] == W_BIDI_EN) || (j < count && ty[j] == W_BIDI_EN))
			memset(ty + k, W_BIDI_EN, (size_t)(j - k));
		k = j - 1;
	}
	/* W6 */
	for (k = 0; k < count; k++)
		if (ty[k] == W_BIDI_ES || ty[k] == W_BIDI_ET || ty[k] == W_BIDI_CS)
			ty[k] = W_BIDI_ON;
	/* W7 */
	last = sos;
	for (k = 0; k < count; k++) {
		if (ty[k] == W_BIDI_L || ty[k] == W_BIDI_R)
			last = (W_BidiClass)ty[k];
		else if (ty[k] == W_BIDI_EN && last == W_BIDI_L)
			ty[k] = W_BIDI_L;
	}
	/* N1, N2: the numbers count as R */
	for (k = 0; k < count; k++) {
		W_BidiClass before, after, d;

		if (!isNeutral((W_BidiClass)ty[k]))
			continue;
		for (j = k; j < count && isNeutral((W_BidiClass)ty[j]); j++)
			;
		before = k == 0 ? sos : ty[k - 1] == W_BIDI_L ? W_BIDI_L : W_BIDI_R;
		after = j == count ? eos : ty[j] == W_BIDI_L ? W_BIDI_L : W_BIDI_R;
		d = before == after ? before : e;
		memset(ty + k, d, (size_t)(j - k));
		k = j - 1;
	}
	/* I1, I2 */
	for (k = 0; k < count; k++) {
		int l = level;

		if (!(level & 1))
			l += ty[k] == W_BIDI_R ? 1 : (ty[k] == W_BIDI_AN || ty[k] == W_BIDI_EN) ? 2 : 0;
		else
			l += (ty[k] == W_BIDI_L || ty[k] == W_BIDI_EN || ty[k] == W_BIDI_AN) ? 1 : 0;
		t->level[idx[k]] = (unsigned char)l;
		t->type[idx[k]] = ty[k];
	}
	wfree(ty);
}

void W_BidiLayout(const char *text, int length, int baseLevel, W_BidiLine *line)
{
	Text t;
	int *kept, nkept = 0, i, k, maxLevel = 0, minOdd = 255, *order, n;

	memset(line, 0, sizeof(*line));
	if (text == NULL)
		return;
	if (length < 0)
		length = (int)strlen(text);
	decode(text, length, &t);
	if (baseLevel < 0) {
		baseLevel = firstStrong(t.cls, 0, t.n);
		if (baseLevel < 0)
			baseLevel = sessionLevel();
	}
	line->baseLevel = baseLevel;
	explicitLevels(&t, baseLevel);

	/* X9, X10: the level runs of what is kept */
	kept = wmalloc(sizeof(int) * (size_t)(t.n + 1));
	for (i = 0; i < t.n; i++)
		if (!isRemoved((W_BidiClass)t.type[i]))
			kept[nkept++] = i;
	for (k = 0; k < nkept;) {
		int level = t.level[kept[k]], end = k, prev, next;
		W_BidiClass sos, eos;

		while (end < nkept && t.level[kept[end]] == level)
			end++;
		prev = k > 0 ? t.level[kept[k - 1]] : baseLevel;
		next = end < nkept && !isIsolateInitiator((W_BidiClass)t.cls[kept[end - 1]]) ? t.level[kept[end]] : baseLevel;
		sos = ((prev > level ? prev : level) & 1) ? W_BIDI_R : W_BIDI_L;
		eos = ((next > level ? next : level) & 1) ? W_BIDI_R : W_BIDI_L;
		resolveRun(&t, kept + k, end - k, sos, eos);
		k = end;
	}
	/* the removed ones take the level of the one before them */
	for (i = 0; i < t.n; i++)
		if (isRemoved((W_BidiClass)t.type[i]))
			t.level[i] = i > 0 ? t.level[i - 1] : (unsigned char)baseLevel;
	wfree(kept);

	/* L1: separators, and the whitespace before them and at the end, at the paragraph's level */
	for (i = t.n - 1, k = 1; i >= 0; i--) {
		W_BidiClass c = (W_BidiClass)t.cls[i];

		if (c == W_BIDI_S || c == W_BIDI_B) {
			t.level[i] = (unsigned char)baseLevel;
			k = 1;
		} else if (k && (c == W_BIDI_WS || isIsolateInitiator(c) || c == W_BIDI_PDI || isRemoved(c))) {
			t.level[i] = (unsigned char)baseLevel;
		} else {
			k = 0;
		}
	}

	/* L2: the order drawn, the controls left out */
	order = wmalloc(sizeof(int) * (size_t)(t.n + 1));
	for (i = 0, n = 0; i < t.n; i++) {
		if (W_IsBidiControl(t.cp[i]))
			continue;
		order[n++] = i;
		if (t.level[i] > maxLevel)
			maxLevel = t.level[i];
		if ((t.level[i] & 1) && t.level[i] < minOdd)
			minOdd = t.level[i];
	}
	for (k = maxLevel; k >= minOdd && k > 0; k--)
		for (i = 0; i < n;) {
			int j = i;

			if (t.level[order[i]] < k) {
				i++;
				continue;
			}
			while (j < n && t.level[order[j]] >= k)
				j++;
			{
				int a = i, b = j - 1;

				while (a < b) {
					int tmp = order[a];

					order[a++] = order[b];
					order[b--] = tmp;
				}
			}
			i = j;
		}

	line->count = n;
	line->cp = wmalloc(sizeof(unsigned) * (size_t)(n + 1));
	line->offset = wmalloc(sizeof(int) * (size_t)(n + 1));
	line->bytes = wmalloc(sizeof(int) * (size_t)(n + 1));
	line->level = wmalloc((size_t)n + 1);
	for (k = 0; k < n; k++) {
		i = order[k];
		/* L4 */
		line->cp[k] = (t.level[i] & 1) ? mirrored(t.cp[i]) : t.cp[i];
		line->offset[k] = t.off[i];
		line->bytes[k] = t.len[i];
		line->level[k] = t.level[i];
	}
	wfree(order);
	freeText(&t);
}

void W_BidiFree(W_BidiLine *line)
{
	wfree(line->cp);
	wfree(line->offset);
	wfree(line->bytes);
	wfree(line->level);
	memset(line, 0, sizeof(*line));
}

static int advanceOf(WMFont *font, unsigned cp)
{
	const W_Glyph *g;

	if (cp == '\t')
		cp = ' ';
	g = W_FontGlyph(font, cp);
	return g ? g->advance : 0;
}

int W_BidiCaretX(WMFont *font, const char *text, int length, int pos)
{
	W_BidiLine line;
	int k, x = 0, found = -1, at = 0, after = -1;

	if (text == NULL || font == NULL)
		return 0;
	if (length < 0)
		length = (int)strlen(text);
	if (!W_BidiNeeded(text, length))
		return WMWidthOfString(font, text, pos < length ? pos : length);
	W_BidiLayout(text, length, -1, &line);
	for (k = 0; k < line.count; k++) {
		int w = advanceOf(font, line.cp[k]);

		/* the caret follows the letter before it: at its end in its direction */
		if (line.offset[k] + line.bytes[k] == pos)
			found = (line.level[k] & 1) ? x : x + w;
		if (line.offset[k] == pos)
			after = (line.level[k] & 1) ? x + w : x;
		at = x += w;
	}
	if (found < 0)
		found = after >= 0 ? after : (line.baseLevel ? 0 : at);
	if (line.count == 0)
		found = 0;
	W_BidiFree(&line);
	return found;
}

int W_BidiOffsetAtX(WMFont *font, const char *text, int length, int x)
{
	W_BidiLine line;
	int k, pen = 0, best;

	if (text == NULL || font == NULL)
		return 0;
	if (length < 0)
		length = (int)strlen(text);
	W_BidiLayout(text, length, -1, &line);
	best = line.count == 0 ? 0 : -1;
	for (k = 0; k < line.count && best < 0; k++) {
		int w = advanceOf(font, line.cp[k]);
		Bool rtl = line.level[k] & 1, leftHalf = x < pen + w / 2;

		if (x < pen + w || k == line.count - 1) {
			if (x >= pen + w)	/* past the last one */
				leftHalf = False;
			if (x < 0 && k == 0)
				leftHalf = True;
			best = leftHalf == !rtl ? line.offset[k] : line.offset[k] + line.bytes[k];
		}
		pen += w;
	}
	W_BidiFree(&line);
	return best < 0 ? length : best;
}
