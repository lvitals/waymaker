/*
 * linebreak.c -- where a line of text may end: the Unicode Line Breaking
 * Algorithm (UAX #14, revision 53, Unicode 16)
 *
 * The text is first made into units: LB1 resolves the classes the rules
 * do not use (AI, SG and XX as AL, SA as CM or AL, CJ as NS or ID), LB9
 * joins a character and the combining marks and joiners after it into
 * one unit with the base's class and properties, LB10 makes the marks
 * left alone AL. No line breaks inside a unit; between two units the
 * rules are tried in their order, the first that says something wins.
 * What a rule needs to see before the pair (spaces skipped, a number's
 * separators, the regional indicators of a flag) is counted once, so
 * every text costs one pass however its spaces or digits run.
 *
 * CSS Text 3 tailors it by line-break and word-break (5.2, 5.3).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "linebreakP.h"

#include "webbaseP.h"

#define HYPHEN 0x2010			/* LB20a: U+2010 HYPHEN, of class BA */
#define DOTTED_CIRCLE 0x25CC		/* LB28a: standing for a missing base */
#define LATIN_CAPITAL_A 0x41		/* LB10: what a lone mark is taken as */

/* CSS Text 3, 5.3: the iteration marks line-break: loose lets lines start with */
static const unsigned iterationMarks[] = { 0x3005, 0x303B, 0x309D, 0x309E, 0x30FD, 0x30FE };

W_LineBreakClass W_LineBreakClassOf(unsigned cp, unsigned *flags)
{
	int lo = 0, hi = W_LineBreakRangeCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		const W_LineBreakRange *r = &W_LineBreakRanges[mid];

		if (cp < r->lo)
			hi = mid - 1;
		else if (cp > r->hi)
			lo = mid + 1;
		else {
			if (flags)
				*flags = r->flags;
			return (W_LineBreakClass)r->cls;
		}
	}
	if (flags)
		*flags = 0;
	return W_LB_AL;
}

/* a unit: a character and the marks LB9 joins to it */
typedef struct {
	int start;			/* its first character */
	unsigned char cls;		/* as the rules see it */
	unsigned char flags;
	unsigned cp;			/* the base character */
	unsigned char endsInJoiner;	/* its last character is a ZWJ (LB8a) */
} Unit;

static int isIterationMark(unsigned cp)
{
	for (size_t i = 0; i < sizeof(iterationMarks) / sizeof(iterationMarks[0]); i++)
		if (iterationMarks[i] == cp)
			return 1;
	return 0;
}

/* LB1 and the tailorings of CSS: the class a character is taken as */
static W_LineBreakClass resolve(unsigned cp, unsigned *flags, W_LineBreakStrictness strictness, W_WordBreak wordBreak)
{
	W_LineBreakClass c = W_LineBreakClassOf(cp, flags);

	switch (c) {
	case W_LB_AI:
	case W_LB_SG:
	case W_LB_XX:
		c = W_LB_AL;
		break;
	case W_LB_SA:
		c = (*flags & W_LB_MARK) ? W_LB_CM : W_LB_AL;
		break;
	case W_LB_CJ:
		c = strictness == W_LineBreakStrict ? W_LB_NS : W_LB_ID;
		break;
	default:
		break;
	}
	if (strictness == W_LineBreakLoose && c == W_LB_NS && isIterationMark(cp))
		c = W_LB_ID;
	if (strictness == W_LineBreakLoose && c == W_LB_IN)
		c = W_LB_ID;
	if (wordBreak == W_WordBreakAll && (c == W_LB_AL || c == W_LB_HL || c == W_LB_NU))
		c = W_LB_ID;
	if (wordBreak == W_WordBreakKeepAll
	    && (c == W_LB_ID || c == W_LB_H2 || c == W_LB_H3 || c == W_LB_JL || c == W_LB_JV || c == W_LB_JT))
		c = W_LB_AL;
	return c;
}

static int isHardBreak(int c)
{
	return c == W_LB_BK || c == W_LB_CR || c == W_LB_LF || c == W_LB_NL;
}

static int isAlphabetic(int c)
{
	return c == W_LB_AL || c == W_LB_HL;
}

static int isKorean(int c)
{
	return c == W_LB_JL || c == W_LB_JV || c == W_LB_JT || c == W_LB_H2 || c == W_LB_H3;
}

/* LB28a: AK, a dotted circle or AS */
static int isAksara(const Unit *u)
{
	return u->cls == W_LB_AK || u->cls == W_LB_AS || u->cp == DOTTED_CIRCLE;
}

static int eastAsian(const Unit *u)
{
	return (u->flags & W_LB_EAST_ASIAN) != 0;
}

/* what is counted before each unit, so no rule looks back more than a step */
typedef struct {
	int beforeSpaces;		/* the last unit at or before it that is no SP; -1 none */
	unsigned char number;		/* it ends NU (SY | IS)* (LB25) */
	int regional;			/* how many RI run up to it (LB30a) */
} Context;

/* the opportunity between units p and p + 1 (n), by LB4 to LB31 */
static W_BreakOpportunity between(const Unit *u, const Context *x, int count, int p)
{
	int n = p + 1;
	int a = u[p].cls, b = u[n].cls;
	int q = x[p].beforeSpaces;	/* the last unit before the spaces that end at p */
	int qc = q >= 0 ? u[q].cls : -1;
	int before = p > 0 ? u[p - 1].cls : -1;	/* -1: sot */
	int after = n + 1 < count ? u[n + 1].cls : -1;	/* -1: eot */

	/* LB4, LB5 */
	if (a == W_LB_BK)
		return W_BreakMandatory;
	if (a == W_LB_CR && b == W_LB_LF)
		return W_BreakProhibited;
	if (a == W_LB_CR || a == W_LB_LF || a == W_LB_NL)
		return W_BreakMandatory;
	/* LB6, LB7 */
	if (isHardBreak(b) || b == W_LB_SP || b == W_LB_ZW)
		return W_BreakProhibited;
	/* LB8: ZW SP* ÷ */
	if (qc == W_LB_ZW)
		return W_BreakAllowed;
	/* LB8a */
	if (u[p].endsInJoiner)
		return W_BreakProhibited;
	/* LB11, LB12, LB12a */
	if (a == W_LB_WJ || b == W_LB_WJ || a == W_LB_GL)
		return W_BreakProhibited;
	if (b == W_LB_GL && a != W_LB_SP && a != W_LB_BA && a != W_LB_HY)
		return W_BreakProhibited;
	/* LB13 */
	if (b == W_LB_CL || b == W_LB_CP || b == W_LB_EX || b == W_LB_SY)
		return W_BreakProhibited;
	/* LB14: OP SP* × */
	if (qc == W_LB_OP)
		return W_BreakProhibited;
	/* LB15a: (sot | BK | CR | LF | NL | OP | QU | GL | SP | ZW) [\p{Pi}&QU] SP* × */
	if (qc == W_LB_QU && (u[q].flags & W_LB_INITIAL)) {
		int c = q > 0 ? u[q - 1].cls : -1;

		if (c < 0 || isHardBreak(c) || c == W_LB_OP || c == W_LB_QU || c == W_LB_GL || c == W_LB_SP
		    || c == W_LB_ZW)
			return W_BreakProhibited;
	}
	/* LB15b: × [\p{Pf}&QU] ( SP | GL | WJ | CL | QU | CP | EX | IS | SY | BK | CR | LF | NL | ZW | eot) */
	if (b == W_LB_QU && (u[n].flags & W_LB_FINAL)
	    && (after < 0 || after == W_LB_SP || after == W_LB_GL || after == W_LB_WJ || after == W_LB_CL
		|| after == W_LB_QU || after == W_LB_CP || after == W_LB_EX || after == W_LB_IS || after == W_LB_SY
		|| isHardBreak(after) || after == W_LB_ZW))
		return W_BreakProhibited;
	/* LB15c, LB15d */
	if (a == W_LB_SP && b == W_LB_IS && after == W_LB_NU)
		return W_BreakAllowed;
	if (b == W_LB_IS)
		return W_BreakProhibited;
	/* LB16, LB17 */
	if ((qc == W_LB_CL || qc == W_LB_CP) && b == W_LB_NS)
		return W_BreakProhibited;
	if (qc == W_LB_B2 && b == W_LB_B2)
		return W_BreakProhibited;
	/* LB18 */
	if (a == W_LB_SP)
		return W_BreakAllowed;
	/* LB19 */
	if (b == W_LB_QU && !(u[n].flags & W_LB_INITIAL))
		return W_BreakProhibited;
	if (a == W_LB_QU && !(u[p].flags & W_LB_FINAL))
		return W_BreakProhibited;
	/* LB19a */
	if (b == W_LB_QU && (!eastAsian(&u[p]) || after < 0 || !eastAsian(&u[n + 1])))
		return W_BreakProhibited;
	if (a == W_LB_QU && (!eastAsian(&u[n]) || before < 0 || !eastAsian(&u[p - 1])))
		return W_BreakProhibited;
	/* LB20 */
	if (a == W_LB_CB || b == W_LB_CB)
		return W_BreakAllowed;
	/* LB20a: ( sot | BK | CR | LF | NL | SP | ZW | CB | GL ) ( HY | [‐] ) × AL */
	if ((a == W_LB_HY || u[p].cp == HYPHEN) && b == W_LB_AL
	    && (before < 0 || isHardBreak(before) || before == W_LB_SP || before == W_LB_ZW || before == W_LB_CB
		|| before == W_LB_GL))
		return W_BreakProhibited;
	/* LB21 */
	if (b == W_LB_BA || b == W_LB_HY || b == W_LB_NS || a == W_LB_BB)
		return W_BreakProhibited;
	/* LB21a: HL (HY | [ BA - $EastAsian ]) × [^HL] */
	if (before == W_LB_HL && (a == W_LB_HY || (a == W_LB_BA && !eastAsian(&u[p]))) && b != W_LB_HL)
		return W_BreakProhibited;
	/* LB21b, LB22 */
	if ((a == W_LB_SY && b == W_LB_HL) || b == W_LB_IN)
		return W_BreakProhibited;
	/* LB23, LB23a, LB24 */
	if ((isAlphabetic(a) && b == W_LB_NU) || (a == W_LB_NU && isAlphabetic(b)))
		return W_BreakProhibited;
	if (a == W_LB_PR && (b == W_LB_ID || b == W_LB_EB || b == W_LB_EM))
		return W_BreakProhibited;
	if ((a == W_LB_ID || a == W_LB_EB || a == W_LB_EM) && b == W_LB_PO)
		return W_BreakProhibited;
	if (((a == W_LB_PR || a == W_LB_PO) && isAlphabetic(b)) || (isAlphabetic(a) && (b == W_LB_PR || b == W_LB_PO)))
		return W_BreakProhibited;
	/* LB25 */
	if (b == W_LB_PO || b == W_LB_PR) {
		if ((a == W_LB_CL || a == W_LB_CP) && p > 0 && x[p - 1].number)
			return W_BreakProhibited;
		if (x[p].number)
			return W_BreakProhibited;
	}
	if (a == W_LB_PO || a == W_LB_PR) {
		if (b == W_LB_NU || (b == W_LB_OP && after == W_LB_NU))
			return W_BreakProhibited;
		if (b == W_LB_OP && after == W_LB_IS && n + 2 < count && u[n + 2].cls == W_LB_NU)
			return W_BreakProhibited;
	}
	if ((a == W_LB_HY || a == W_LB_IS) && b == W_LB_NU)
		return W_BreakProhibited;
	if (b == W_LB_NU && x[p].number)
		return W_BreakProhibited;
	/* LB26, LB27 */
	if (a == W_LB_JL && (b == W_LB_JL || b == W_LB_JV || b == W_LB_H2 || b == W_LB_H3))
		return W_BreakProhibited;
	if ((a == W_LB_JV || a == W_LB_H2) && (b == W_LB_JV || b == W_LB_JT))
		return W_BreakProhibited;
	if ((a == W_LB_JT || a == W_LB_H3) && b == W_LB_JT)
		return W_BreakProhibited;
	if ((isKorean(a) && b == W_LB_PO) || (a == W_LB_PR && isKorean(b)))
		return W_BreakProhibited;
	/* LB28 */
	if (isAlphabetic(a) && isAlphabetic(b))
		return W_BreakProhibited;
	/* LB28a */
	if (a == W_LB_AP && isAksara(&u[n]))
		return W_BreakProhibited;
	if (isAksara(&u[p]) && (b == W_LB_VF || b == W_LB_VI))
		return W_BreakProhibited;
	if (a == W_LB_VI && p > 0 && isAksara(&u[p - 1]) && (b == W_LB_AK || u[n].cp == DOTTED_CIRCLE))
		return W_BreakProhibited;
	if (isAksara(&u[p]) && isAksara(&u[n]) && after == W_LB_VF)
		return W_BreakProhibited;
	/* LB29, LB30 */
	if (a == W_LB_IS && isAlphabetic(b))
		return W_BreakProhibited;
	if ((isAlphabetic(a) || a == W_LB_NU) && b == W_LB_OP && !eastAsian(&u[n]))
		return W_BreakProhibited;
	if (a == W_LB_CP && !eastAsian(&u[p]) && (isAlphabetic(b) || b == W_LB_NU))
		return W_BreakProhibited;
	/* LB30a: an odd number of RI before */
	if (a == W_LB_RI && b == W_LB_RI && x[p].regional % 2 == 1)
		return W_BreakProhibited;
	/* LB30b */
	if (b == W_LB_EM && (a == W_LB_EB || (u[p].flags & W_LB_UNASSIGNED_PICTOGRAPH)))
		return W_BreakProhibited;
	/* LB31 */
	return W_BreakAllowed;
}

/* line-break: anywhere: only the hard breaks (LB4 to LB6) and the units themselves hold */
static W_BreakOpportunity anywhere(const Unit *u, int p)
{
	int a = u[p].cls, b = u[p + 1].cls;

	if (a == W_LB_BK || (a == W_LB_CR && b != W_LB_LF) || a == W_LB_LF || a == W_LB_NL)
		return W_BreakMandatory;
	if (isHardBreak(b) || u[p].endsInJoiner)
		return W_BreakProhibited;
	return W_BreakAllowed;
}

void W_FindLineBreaks(const unsigned *text, int count, W_LineBreakStrictness strictness, W_WordBreak wordBreak,
		      unsigned char *breaks)
{
	Unit *u;
	Context *x;
	int units = 0;

	if (count <= 0) {
		breaks[0] = W_BreakMandatory;
		return;
	}
	u = SX_Alloc(sizeof(Unit) * count);
	x = SX_Alloc(sizeof(Context) * count);
	for (int i = 0; i < count; i++) {
		unsigned flags;
		W_LineBreakClass c = resolve(text[i], &flags, strictness, wordBreak);

		breaks[i] = W_BreakProhibited;
		/* LB9: a mark or a joiner after anything but a hard break, a space or ZW is part of it */
		if ((c == W_LB_CM || c == W_LB_ZWJ) && units > 0) {
			int base = u[units - 1].cls;

			if (!isHardBreak(base) && base != W_LB_SP && base != W_LB_ZW) {
				u[units - 1].endsInJoiner = c == W_LB_ZWJ;
				continue;
			}
		}
		u[units].start = i;
		u[units].endsInJoiner = c == W_LB_ZWJ;
		/* LB10: a mark left alone is taken as "A" */
		if (c == W_LB_CM || c == W_LB_ZWJ) {
			c = W_LB_AL;
			flags = 0;
			u[units].cp = LATIN_CAPITAL_A;
		} else
			u[units].cp = text[i];
		u[units].cls = c;
		u[units].flags = flags;
		units++;
	}
	for (int k = 0; k < units; k++) {
		int c = u[k].cls;

		x[k].beforeSpaces = c != W_LB_SP ? k : k > 0 ? x[k - 1].beforeSpaces : -1;
		x[k].number = c == W_LB_NU || ((c == W_LB_SY || c == W_LB_IS) && k > 0 && x[k - 1].number);
		x[k].regional = c == W_LB_RI ? (k > 0 ? x[k - 1].regional : 0) + 1 : 0;
	}
	for (int k = 0; k + 1 < units; k++)
		breaks[u[k + 1].start] = strictness == W_LineBreakAnywhere ? anywhere(u, k) : between(u, x, units, k);
	breaks[0] = W_BreakProhibited;
	breaks[count] = W_BreakMandatory;
	SX_Free(u);
	SX_Free(x);
}
