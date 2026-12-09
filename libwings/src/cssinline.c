/*
 * cssinline.c -- the lines of an inline formatting context
 *
 * The text of a block container (white space already processed by
 * csslayout.c) measured in the fonts its styles choose, each character
 * its glyph, with letter-spacing and word-spacing (Text 3, 7); broken
 * into lines (CSS Inline 3, CSS 2.1 9.4.2) where UAX #14 lets it
 * (linebreak.c), tailored by line-break and word-break, not between two
 * characters that both do not wrap (text-wrap-mode), and anywhere
 * overflow-wrap lets a word that does not fit be cut; the spaces at the
 * start of a line removed, those at its end removed or hanging (Text 3,
 * 4.1.2). Each line box holds the root inline box's strut and the inline
 * boxes and atomic inlines on it, aligned on the baseline by
 * alignment-baseline and baseline-shift (vertical-align; CSS 2.1
 * 10.8.1, Inline 3), each inline box as tall as its line-height with the
 * half-leading above and below its content area; then by text-align,
 * text-align-last and text-indent along the line (Text 3, 6, 8). A line
 * is as wide as the floats beside its top leave it (CSS 2.1, 9.5), and
 * goes below them when its content does not fit there; a float met in
 * a line is placed on it when it fits beside what the line already has,
 * else below the line.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "linebreakP.h"

#include "webbaseP.h"

#include <float.h>
#include <math.h>
#include <string.h>
#include <strings.h>

#define OBJECT_REPLACEMENT 0xFFFC
#define SPACE 0x20
#define NO_BREAK_SPACE 0xA0
/* the word separators that word-spacing widens and justification stretches (Text 3, 7.1) */
#define ETHIOPIC_WORDSPACE 0x1361
#define AEGEAN_WORD_SEPARATOR_LINE 0x10100
#define AEGEAN_WORD_SEPARATOR_DOT 0x10101
#define PHOENICIAN_WORD_SEPARATOR 0x1091F
#define USARITIC_WORD_DIVIDER 0x1039F
/* the share of a font's height a line takes when the font gives no line gap: none */
#define NO_LINE_GAP 0

void W_CSSFreeInline(W_CSSInline *in)
{
	if (in == NULL)
		return;
	SX_Free(in->text);
	SX_Free(in->flags);
	SX_Free(in->glyphs);
	SX_Free(in->fonts);
	SX_Free(in->advances);
	SX_Free(in->owner);
	SX_Free(in->boxes);
	SX_Free(in->atomics);
	SX_Free(in->lines);
	SX_Free(in->runs);
	SX_Free(in->fragments);
	SX_Free(in->edges);
	SX_Free(in->anchorIndex);
	SX_Free(in->anchorBox);
	SX_Free(in);
}

static int isWordSeparator(unsigned cp);

/* the line a run is on */
static const W_CSSLine *lineOfRun(const W_CSSInline *in, int run)
{
	for (int l = 0; l < in->lineCount; l++)
		if (run >= in->lines[l].firstRun && run < in->lines[l].firstRun + in->lines[l].runCount)
			return &in->lines[l];
	return NULL;
}

void W_CSSInlinePoint(const W_CSSInline *in, int index, int blockLevel, double *x, double *y)
{
	const W_CSSLine *line = NULL;

	*x = *y = 0;
	/* the run that holds the character, or the first after it (spaces removed at a line's start hold none) */
	for (int r = 0; r < in->runCount; r++) {
		const W_CSSGlyphRun *run = &in->runs[r];

		if (index > run->start + run->count)
			continue;
		line = lineOfRun(in, r);
		*x = run->x;
		for (int i = run->start; i < index && i < run->start + run->count; i++)
			*x += in->advances[i] + (isWordSeparator(in->text[i]) ? run->justify : 0);
		break;
	}
	/* after every run: the end of the last line */
	if (line == NULL && in->lineCount > 0) {
		line = &in->lines[in->lineCount - 1];
		*x = line->left + line->width;
	}
	if (line)
		*y = blockLevel ? line->top + line->height : line->top;
	if (blockLevel)
		*x = 0;
}

static int isWordSeparator(unsigned cp)
{
	return cp == SPACE || cp == NO_BREAK_SPACE || cp == ETHIOPIC_WORDSPACE || cp == AEGEAN_WORD_SEPARATOR_LINE
	    || cp == AEGEAN_WORD_SEPARATOR_DOT || cp == USARITIC_WORD_DIVIDER || cp == PHOENICIAN_WORD_SEPARATOR;
}

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

/* ------------------------------------------------------------------ */
/* Fonts and measures                                                 */
/* ------------------------------------------------------------------ */

/* what an inline box's first available font says, in px */
typedef struct {
	double ascent, descent;		/* above the baseline, below it (positive) */
	double lineGap, xHeight;
	double subscript, superscript;	/* how far sub and super move the baseline */
	double fontSize;
} FontMetrics;

static void fontMetrics(W_CSSLayout *l, const W_CSSStyle *style, FontMetrics *m)
{
	unsigned glyph;
	W_DocFont *font = l->options.font(l->options.data, style, SPACE, &glyph);

	memset(m, 0, sizeof(*m));
	m->fontSize = W_CSSLayoutFontSize(style);
	if (font) {
		W_FontFile *file = W_DocFontFile(font);
		W_FontTypography t;
		double em = W_FontFileUnitsPerEm(file), ascent, descent;

		W_DocFontMetrics(font, &ascent, &descent);
		m->ascent = ascent * m->fontSize;
		m->descent = -descent * m->fontSize;
		W_FontFileTypography(file, &t);
		if (em > 0) {
			m->lineGap = t.lineGap / em * m->fontSize;
			m->xHeight = t.xHeight / em * m->fontSize;
			m->subscript = t.subscriptOffset / em * m->fontSize;
			m->superscript = t.superscriptOffset / em * m->fontSize;
		}
	} else {
		/* no font at all: the em box, on its bottom */
		m->ascent = m->fontSize;
		m->lineGap = NO_LINE_GAP;
	}
}

/* the used line-height of an inline box (CSS 2.1 10.8.1; Inline 3, 4.2): normal from its font */
static double lineHeightOf(const W_CSSStyle *style, const FontMetrics *m)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_LineHeight);

	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *one = &v->items[i];

		if (one->type == W_CSSNumber)
			return one->number * m->fontSize;
		if (one->type == W_CSSIdent)
			return m->ascent + m->descent + m->lineGap;
	}
	return W_CSSLayoutLength(style, W_CSSP_LineHeight, m->fontSize, NULL);
}

/* the glyph and advance of each character (atomic inlines and tabs later) */
static void measure(W_CSSLayout *l, W_CSSInline *in)
{
	const W_CSSStyle *last = NULL;
	double fontSize = 0, letterSpacing = 0, wordSpacing = 0;

	in->glyphs = SX_Realloc(in->glyphs, sizeof(unsigned) * (in->length + 1));
	in->fonts = SX_Realloc(in->fonts, sizeof(W_DocFont *) * (in->length + 1));
	in->advances = SX_Realloc(in->advances, sizeof(double) * (in->length + 1));
	for (int i = 0; i < in->length; i++) {
		const W_CSSStyle *style = in->owner[i]->style;
		unsigned cp = in->text[i];
		double advance = 0;

		in->fonts[i] = NULL;
		in->glyphs[i] = 0;
		in->advances[i] = 0;
		if (cp == OBJECT_REPLACEMENT || (in->flags[i] & (W_CSS_CHAR_FORCED | W_CSS_CHAR_TAB)))
			continue;
		if (style != last) {
			fontSize = W_CSSLayoutFontSize(style);
			letterSpacing = W_CSSLayoutLength(style, W_CSSP_LetterSpacing, fontSize, NULL);
			wordSpacing = W_CSSLayoutLength(style, W_CSSP_WordSpacing, fontSize, NULL);
			last = style;
		}
		in->fonts[i] = l->options.font(l->options.data, style, cp, &in->glyphs[i]);
		if (in->fonts[i] && W_DocFontGlyph(in->fonts[i], in->glyphs[i], &advance) == NULL)
			W_DocFontGlyph(in->fonts[i], in->glyphs[i], &advance);
		in->advances[i] = advance * fontSize + letterSpacing + (isWordSeparator(cp) ? wordSpacing : 0);
	}
}

/* the advance of a preserved tab at x from the line start (Text 3, 4.2: tab-size) */
static double tabAdvance(W_CSSLayout *l, const W_CSSStyle *style, double x)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_TabSize);
	double fontSize = W_CSSLayoutFontSize(style), stop = 0, space = 0;
	unsigned glyph;
	W_DocFont *font = l->options.font(l->options.data, style, SPACE, &glyph);

	if (font && W_DocFontGlyph(font, glyph, &space) == NULL)
		W_DocFontGlyph(font, glyph, &space);
	space = space * fontSize + W_CSSLayoutLength(style, W_CSSP_LetterSpacing, fontSize, NULL)
	    + W_CSSLayoutLength(style, W_CSSP_WordSpacing, fontSize, NULL);
	for (int i = 0; i < v->count; i++)
		if (v->items[i].type == W_CSSNumber)
			stop = v->items[i].number * space;
	if (stop == 0)
		stop = W_CSSLayoutLength(style, W_CSSP_TabSize, 0, NULL);
	if (stop <= 0)
		return 0;
	/* a tab that would advance less than half a space goes to the stop after */
	{
		double next = (floor(x / stop) + 1) * stop;

		if (next - x < space / 2)
			next += stop;
		return next - x;
	}
}

/* the horizontal margins, borders and paddings of the inline boxes, percentages of the container's width */
static void inlineEdges(W_CSSInline *in, double containingWidth)
{
	static const W_CSSLayoutProperty margins[4] = { W_CSSP_MarginTop, W_CSSP_MarginRight, W_CSSP_MarginBottom,
		W_CSSP_MarginLeft };
	static const W_CSSLayoutProperty paddings[4] = { W_CSSP_PaddingTop, W_CSSP_PaddingRight, W_CSSP_PaddingBottom,
		W_CSSP_PaddingLeft };
	static const W_CSSLayoutProperty widths[4] = { W_CSSP_BorderTopWidth, W_CSSP_BorderRightWidth,
		W_CSSP_BorderBottomWidth, W_CSSP_BorderLeftWidth };

	for (int b = 0; b < in->boxCount; b++) {
		W_CSSInlineBox *box = in->boxes[b];

		for (int i = 0; i < 4; i++) {
			if (box->node == NULL) {
				box->margin[i] = box->border[i] = box->padding[i] = 0;
				continue;
			}
			box->margin[i] = W_CSSLayoutLength(box->style, margins[i], containingWidth, NULL);
			box->padding[i] = fmax(0, W_CSSLayoutLength(box->style, paddings[i], containingWidth, NULL));
			box->border[i] = W_CSSLayoutLength(box->style, widths[i], 0, NULL);
		}
	}
}

static double startSide(const W_CSSInlineBox *b)
{
	return b->noStart ? 0 : b->margin[W_CSSLeft] + b->border[W_CSSLeft] + b->padding[W_CSSLeft];
}

static double endSide(const W_CSSInlineBox *b)
{
	return b->noEnd ? 0 : b->margin[W_CSSRight] + b->border[W_CSSRight] + b->padding[W_CSSRight];
}

/*
 * The room the edges at each position take: closing[p] those that close
 * before any box opens at p (they stay on the line that ends at p),
 * opening[p] the rest (they go with the line that starts at p).
 */
static void edgeWidths(const W_CSSInline *in, double *closing, double *opening)
{
	int e = 0;

	for (int p = 0; p <= in->length; p++) {
		int opened = 0;

		closing[p] = opening[p] = 0;
		for (; e < in->edgeCount && in->edges[e].position == p; e++) {
			const W_CSSEdge *edge = &in->edges[e];

			if (edge->open) {
				opened = 1;
				opening[p] += startSide(edge->box);
			} else if (opened)
				opening[p] += endSide(edge->box);
			else
				closing[p] += endSide(edge->box);
		}
	}
}

/* the opportunities to break: UAX #14 tailored by the container's line-break and word-break, then text-wrap-mode */
static void findBreaks(const W_CSSInline *in, const W_CSSStyle *container, unsigned char *breaks, int anywhere)
{
	const char *lb = W_CSSLayoutIdent(container, W_CSSP_LineBreak), *wb = W_CSSLayoutIdent(container, W_CSSP_WordBreak);
	W_LineBreakStrictness strictness = W_LineBreakNormal;
	W_WordBreak wordBreak = W_WordBreakNormal;

	if (lb && strcasecmp(lb, "strict") == 0)
		strictness = W_LineBreakStrict;
	else if (lb && strcasecmp(lb, "loose") == 0)
		strictness = W_LineBreakLoose;
	else if ((lb && strcasecmp(lb, "anywhere") == 0) || anywhere)
		strictness = W_LineBreakAnywhere;
	if (wb && strcasecmp(wb, "break-all") == 0)
		wordBreak = W_WordBreakAll;
	else if (wb && strcasecmp(wb, "keep-all") == 0)
		wordBreak = W_WordBreakKeepAll;
	W_FindLineBreaks(in->text, in->length, strictness, wordBreak, breaks);
	for (int i = 1; i < in->length; i++)
		if (breaks[i] == W_BreakAllowed && !(in->flags[i - 1] & W_CSS_CHAR_FORCED)
		    && identIs(in->owner[i - 1]->style, W_CSSP_TextWrapMode, "nowrap")
		    && identIs(in->owner[i]->style, W_CSSP_TextWrapMode, "nowrap"))
			breaks[i] = W_BreakProhibited;
}

/* the container lets a word that does not fit be cut (overflow-wrap: anywhere, break-word; word-break: break-word) */
static int mayCutWords(const W_CSSStyle *container)
{
	return identIs(container, W_CSSP_OverflowWrap, "anywhere") || identIs(container, W_CSSP_OverflowWrap, "break-word")
	    || identIs(container, W_CSSP_WordBreak, "break-word");
}

/* the width of a space that hangs or goes at the end of a line */
static int trailingSpace(const W_CSSInline *in, int i)
{
	return in->flags[i] & (W_CSS_CHAR_COLLAPSIBLE | W_CSS_CHAR_HANGS);
}

/* ------------------------------------------------------------------ */
/* Intrinsic widths                                                   */
/* ------------------------------------------------------------------ */

void W_CSSInlineIntrinsicWidths(W_CSSLayout *l, W_CSSBox *container, double *min, double *max)
{
	W_CSSInline *in = container->inlines;
	unsigned char *breaks = SX_Alloc(in->length + 1);
	double *closing = SX_Alloc(sizeof(double) * (in->length + 1)), *opening = SX_Alloc(sizeof(double) * (in->length + 1));
	double word = 0, line = 0, trailing = 0;
	int atomic = 0;

	measure(l, in);
	inlineEdges(in, 0);
	edgeWidths(in, closing, opening);
	findBreaks(in, container->style, breaks, 0);
	*min = *max = 0;
	line = word = opening[0];
	for (int i = 0; i < in->length; i++) {
		double advance = in->advances[i];

		if (i > 0) {
			if (breaks[i] != W_BreakProhibited) {
				*min = fmax(*min, word + closing[i] - trailing);
				word = 0;
			}
			if (breaks[i] == W_BreakMandatory) {
				*max = fmax(*max, line + closing[i] - trailing);
				line = 0;
			}
			word += closing[i] + opening[i];
			line += closing[i] + opening[i];
		}
		if (in->text[i] == OBJECT_REPLACEMENT && atomic < in->atomicCount) {
			double amin, amax;

			W_CSSIntrinsicWidths(l, in->atomics[atomic++], &amin, &amax);
			*min = fmax(*min, amin);
			word += amin;
			line += amax;
			trailing = 0;
			continue;
		}
		if (in->flags[i] & W_CSS_CHAR_TAB)
			advance = tabAdvance(l, in->owner[i]->style, line);
		trailing = trailingSpace(in, i) ? trailing + advance : 0;
		word += advance;
		line += advance;
	}
	*min = fmax(*min, word + closing[in->length] - trailing);
	*max = fmax(*max, line + closing[in->length] - trailing);
	*max = fmax(*max, *min);
	SX_Free(breaks);
	SX_Free(closing);
	SX_Free(opening);
}

/* ------------------------------------------------------------------ */
/* Lines                                                              */
/* ------------------------------------------------------------------ */

static W_CSSGlyphRun *addRun(W_CSSInline *in)
{
	if (in->runCount == in->runCapacity) {
		in->runCapacity = in->runCapacity ? in->runCapacity * 2 : 16;
		in->runs = SX_Realloc(in->runs, sizeof(W_CSSGlyphRun) * in->runCapacity);
	}
	memset(&in->runs[in->runCount], 0, sizeof(W_CSSGlyphRun));
	return &in->runs[in->runCount++];
}

static int addFragment(W_CSSInline *in, W_CSSInlineBox *box, double x0, int first)
{
	W_CSSInlineFragment *f;

	if (in->fragmentCount == in->fragmentCapacity) {
		in->fragmentCapacity = in->fragmentCapacity ? in->fragmentCapacity * 2 : 16;
		in->fragments = SX_Realloc(in->fragments, sizeof(W_CSSInlineFragment) * in->fragmentCapacity);
	}
	f = &in->fragments[in->fragmentCount];
	memset(f, 0, sizeof(*f));
	f->box = box;
	f->x0 = x0;
	f->first = first;
	return in->fragmentCount++;
}

/* how a box sits on its line: its top and bottom above the root's baseline (up positive), its baseline */
typedef struct {
	double up, top, bottom;
	int lineRelative;		/* 1 top, 2 bottom, 3 center of the line box */
} Alignment;

/* the vertical position of a box of style, metrics m, against its parent's baseline (Inline 3, 4.3, 4.4) */
static double shiftOf(const W_CSSStyle *style, const FontMetrics *m, double lineHeight, const FontMetrics *parent,
		      int *lineRelative)
{
	const char *alignment = W_CSSLayoutIdent(style, W_CSSP_AlignmentBaseline);
	const char *shift = W_CSSLayoutIdent(style, W_CSSP_BaselineShift);
	double half = (lineHeight - (m->ascent + m->descent)) / 2, up = 0;

	*lineRelative = 0;
	if (alignment) {
		if (strcasecmp(alignment, "text-top") == 0)
			up = parent->ascent - (m->ascent + half);
		else if (strcasecmp(alignment, "text-bottom") == 0)
			up = -parent->descent + (m->descent + half);
		else if (strcasecmp(alignment, "middle") == 0)
			up = parent->xHeight / 2 - (m->ascent - m->descent) / 2;
		else if (strcasecmp(alignment, "central") == 0)
			up = (parent->ascent - parent->descent) / 2 - (m->ascent - m->descent) / 2;
	}
	if (shift) {
		if (strcasecmp(shift, "sub") == 0)
			up -= parent->subscript;
		else if (strcasecmp(shift, "super") == 0)
			up += parent->superscript;
		else if (strcasecmp(shift, "top") == 0)
			*lineRelative = 1;
		else if (strcasecmp(shift, "bottom") == 0)
			*lineRelative = 2;
		else if (strcasecmp(shift, "center") == 0)
			*lineRelative = 3;
	} else
		up += W_CSSLayoutLength(style, W_CSSP_BaselineShift, lineHeight, NULL);
	return up;
}

/* what is known of each inline box while a line is built */
typedef struct {
	FontMetrics m;
	double lineHeight;
	int measured;
} BoxMetrics;

static BoxMetrics *metricsOf(W_CSSLayout *l, const W_CSSInline *in, BoxMetrics *all, const W_CSSInlineBox *box)
{
	for (int b = 0; b < in->boxCount; b++)
		if (in->boxes[b] == box) {
			if (!all[b].measured) {
				fontMetrics(l, box->style, &all[b].m);
				all[b].lineHeight = lineHeightOf(box->style, &all[b].m);
				all[b].measured = 1;
			}
			return &all[b];
		}
	return &all[0];
}

/* the alignment of an inline box (fragment) or the root, its parent's already known */
static void alignBox(W_CSSLayout *l, const W_CSSInline *in, BoxMetrics *all, const W_CSSInlineBox *box,
		     double parentUp, Alignment *a)
{
	BoxMetrics *bm = metricsOf(l, in, all, box);
	double half = (bm->lineHeight - (bm->m.ascent + bm->m.descent)) / 2;

	a->up = parentUp;
	a->lineRelative = 0;
	if (box->parent)
		a->up += shiftOf(box->style, &bm->m, bm->lineHeight, &metricsOf(l, in, all, box->parent)->m,
				 &a->lineRelative);
	a->top = a->up + bm->m.ascent + half;
	a->bottom = a->up - bm->m.descent - half;
}

/* the up of a box on the line: the alignments made so far hold its parent's */
static double upOf(const W_CSSInline *in, const Alignment *aligns, const int *fragmentOf, const W_CSSInlineBox *box,
		   int firstFragment)
{
	for (int f = in->fragmentCount - 1; f >= firstFragment; f--)
		if (in->fragments[f].box == box)
			return aligns[fragmentOf[f - firstFragment]].up;
	return 0;
}

typedef struct {
	int start, end;			/* the characters on the line */
	int contentEnd;			/* without the spaces that go or hang at its end */
	int forced;			/* it ends with a forced break */
	double indent;
} LineSpan;

/* the line's boxes laid out: runs, fragments, atomics; returns the line's natural width */
static void buildLine(W_CSSLayout *l, W_CSSBox *container, const LineSpan *span, W_CSSInlineBox **stack, int *depth,
		      int *edge, int *atomic, double offset, double justify, W_CSSLine *line, BoxMetrics *metrics)
{
	W_CSSInline *in = container->inlines;
	double x = offset + span->indent;
	W_CSSGlyphRun *run = NULL;
	int firstFragment = in->fragmentCount, fragmentCount;
	int open[W_CSS_MAX_NESTING];
	Alignment *aligns;
	int *fragmentOf, alignCount = 0;
	double lineTop, lineBottom;
	Alignment root;
	int *atomicChar = SX_Alloc(sizeof(int) * (in->atomicCount + 1)), firstAtomic = *atomic, atomics;

	line->firstRun = in->runCount;
	line->firstFragment = in->fragmentCount;
	/* the boxes still open from the lines before */
	for (int d = 0; d < *depth; d++)
		open[d] = addFragment(in, stack[d], x, 0);
	for (int i = span->start; i <= span->end; i++) {
		/* the edges at i: at the line's end only those that close before anything opens */
		while (*edge < in->edgeCount && in->edges[*edge].position <= i) {
			const W_CSSEdge *e = &in->edges[*edge];

			if (i == span->end && i < in->length && e->open)
				break;
			if (e->open) {
				x += e->box->noStart ? 0 : e->box->margin[W_CSSLeft];
				if (*depth < W_CSS_MAX_NESTING) {
					stack[*depth] = e->box;
					open[*depth] = addFragment(in, e->box, x, !e->box->noStart);
					(*depth)++;
				}
				x += startSide(e->box) - (e->box->noStart ? 0 : e->box->margin[W_CSSLeft]);
			} else {
				for (int d = *depth - 1; d >= 0; d--)
					if (stack[d] == e->box) {
						W_CSSInlineFragment *f = &in->fragments[open[d]];

						x += e->box->noEnd ? 0 : e->box->padding[W_CSSRight] + e->box->border[W_CSSRight];
						f->x1 = x;
						f->last = !e->box->noEnd;
						x += e->box->noEnd ? 0 : e->box->margin[W_CSSRight];
						memmove(stack + d, stack + d + 1, sizeof(W_CSSInlineBox *) * (*depth - d - 1));
						memmove(open + d, open + d + 1, sizeof(int) * (*depth - d - 1));
						(*depth)--;
						break;
					}
			}
			(*edge)++;
			run = NULL;
		}
		if (i == span->end)
			break;
		if (in->text[i] == OBJECT_REPLACEMENT && *atomic < in->atomicCount) {
			W_CSSBox *box = in->atomics[*atomic];

			atomicChar[(*atomic)++ - firstAtomic] = i;
			box->x = x + box->margin[W_CSSLeft];
			x += in->advances[i];
			run = NULL;
			continue;
		}
		if (i >= span->contentEnd || (in->flags[i] & W_CSS_CHAR_FORCED) || in->fonts[i] == NULL) {
			if (i < span->contentEnd)
				x += in->advances[i];
			run = NULL;
			continue;
		}
		if (run == NULL || run->font != in->fonts[i] || run->box != in->owner[i]) {
			run = addRun(in);
			run->box = in->owner[i];
			run->font = in->fonts[i];
			run->x = x;
			run->fontSize = W_CSSLayoutFontSize(in->owner[i]->style);
			run->start = i;
			run->justify = justify;
		}
		run->count = i + 1 - run->start;
		x += in->advances[i] + (isWordSeparator(in->text[i]) ? justify : 0);
	}
	for (int d = 0; d < *depth; d++)
		in->fragments[open[d]].x1 = x;
	atomics = *atomic - firstAtomic;
	line->runCount = in->runCount - line->firstRun;
	fragmentCount = line->fragmentCount = in->fragmentCount - line->firstFragment;

	/* vertical: the root's strut, then each fragment (parents before children), then the atomics */
	aligns = SX_Alloc(sizeof(Alignment) * (fragmentCount + atomics + 1));
	fragmentOf = SX_Alloc(sizeof(int) * (fragmentCount + 1));
	alignBox(l, in, metrics, in->boxes[0], 0, &root);
	lineTop = root.top;
	lineBottom = root.bottom;
	for (int f = 0; f < fragmentCount; f++) {
		const W_CSSInlineBox *box = in->fragments[firstFragment + f].box;
		double parentUp = box->parent ? upOf(in, aligns, fragmentOf, box->parent, firstFragment) : 0;

		/* fragments are made in the order their boxes open: a parent's alignment is known (or is the root's, 0) */
		alignBox(l, in, metrics, box, parentUp, &aligns[alignCount]);
		fragmentOf[f] = alignCount++;
	}
	for (int k = 0; k < atomics; k++) {
		W_CSSBox *box = in->atomics[firstAtomic + k];
		const W_CSSInlineBox *owner = in->owner[atomicChar[k]];
		double height = box->margin[W_CSSTop] + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height
		    + box->padding[W_CSSBottom] + box->border[W_CSSBottom] + box->margin[W_CSSBottom];
		Alignment *al = &aligns[alignCount++];
		FontMetrics m;
		int relative;

		/* its margin box, on its baseline */
		memset(&m, 0, sizeof(m));
		m.ascent = box->baseline;
		m.descent = height - box->baseline;
		m.fontSize = W_CSSLayoutFontSize(box->style);
		al->up = (owner == in->boxes[0] ? 0 : upOf(in, aligns, fragmentOf, owner, firstFragment))
		    + shiftOf(box->style, &m, height, &metricsOf(l, in, metrics, owner)->m, &relative);
		al->lineRelative = relative;
		al->top = al->up + m.ascent;
		al->bottom = al->up - m.descent;
	}

	for (int a = 0; a < alignCount; a++)
		if (!aligns[a].lineRelative) {
			lineTop = fmax(lineTop, aligns[a].top);
			lineBottom = fmin(lineBottom, aligns[a].bottom);
		}
	for (int a = 0; a < alignCount; a++) {
		double h = aligns[a].top - aligns[a].bottom;

		if (aligns[a].lineRelative == 1 && lineTop - h < lineBottom)
			lineBottom = lineTop - h;
		else if (aligns[a].lineRelative == 2 && lineBottom + h > lineTop)
			lineTop = lineBottom + h;
		else if (aligns[a].lineRelative == 3 && lineTop - lineBottom < h) {
			double grow = (h - (lineTop - lineBottom)) / 2;

			lineTop += grow;
			lineBottom -= grow;
		}
	}
	for (int a = 0; a < alignCount; a++) {
		double h = aligns[a].top - aligns[a].bottom, delta = 0;

		if (aligns[a].lineRelative == 1)
			delta = lineTop - aligns[a].top;
		else if (aligns[a].lineRelative == 2)
			delta = lineBottom - aligns[a].bottom;
		else if (aligns[a].lineRelative == 3)
			delta = (lineTop + lineBottom) / 2 - (aligns[a].top - h / 2);
		aligns[a].up += delta;
		aligns[a].top += delta;
		aligns[a].bottom += delta;
	}
	line->height = lineTop - lineBottom;
	line->baseline = lineTop;
	/* everything placed against the line's top, y down */
	for (int f = 0; f < fragmentCount; f++) {
		W_CSSInlineFragment *frag = &in->fragments[firstFragment + f];
		const Alignment *al = &aligns[fragmentOf[f]];
		const FontMetrics *m = &metricsOf(l, in, metrics, frag->box)->m;

		frag->baseline = line->top + lineTop - al->up;
		frag->top = frag->baseline - m->ascent;
		frag->bottom = frag->baseline + m->descent;
	}
	for (int r = line->firstRun; r < in->runCount; r++) {
		W_CSSGlyphRun *gr = &in->runs[r];
		double up = gr->box == in->boxes[0] ? root.up : upOf(in, aligns, fragmentOf, gr->box, firstFragment);

		gr->baseline = line->top + lineTop - up;
	}
	for (int k = 0; k < atomics; k++) {
		W_CSSBox *box = in->atomics[firstAtomic + k];

		box->y = line->top + lineTop - aligns[fragmentCount + k].top + box->margin[W_CSSTop];
	}

	SX_Free(atomicChar);
	SX_Free(aligns);
	SX_Free(fragmentOf);
}

/* where the line's content starts (text-align, text-align-last; Text 3, 6.1, 6.2), and what justification adds */
static double alignLine(const W_CSSStyle *style, const W_CSSInline *in, const LineSpan *span, double width,
			double available, int lastLine, double *justify)
{
	const char *all = W_CSSLayoutIdent(style, W_CSSP_TextAlignAll), *last = W_CSSLayoutIdent(style, W_CSSP_TextAlignLast);
	const char *align = all ? all : "start";
	int rtl = identIs(style, W_CSSP_Direction, "rtl");
	double room = available - width;

	*justify = 0;
	if (lastLine || span->forced) {
		if (last && strcasecmp(last, "auto") != 0)
			align = last;
		else if (strcasecmp(align, "justify") == 0)
			align = "start";
	}
	if (strcasecmp(align, "justify") == 0) {
		int separators = 0;

		for (int i = span->start; i < span->contentEnd; i++)
			if (isWordSeparator(in->text[i]))
				separators++;
		if (separators > 0 && room > 0)
			*justify = room / separators;
		align = "start";
	}
	if (strcasecmp(align, "match-parent") == 0)
		align = "start";
	if (room <= 0)
		return 0;
	if (strcasecmp(align, "center") == 0)
		return room / 2;
	if (strcasecmp(align, "right") == 0 || (strcasecmp(align, "start") == 0 && rtl)
	    || (strcasecmp(align, "end") == 0 && !rtl))
		return room;
	return 0;
}

void W_CSSLayoutInline(W_CSSLayout *l, W_CSSBox *container, double top)
{
	W_CSSInline *in = container->inlines;
	int n = in->length;
	unsigned char *breaks = SX_Alloc(n + 1), *cuts = NULL;
	double *closing = SX_Alloc(sizeof(double) * (n + 1)), *opening = SX_Alloc(sizeof(double) * (n + 1));
	double width = container->width;
	double indent = W_CSSLayoutLength(container->style, W_CSSP_TextIndent, width, NULL);
	int lineCapacity = 0, pos = 0, atomic = 0, edge = 0, depth = 0, buildAtomic = 0;
	W_CSSInlineBox *stack[W_CSS_MAX_NESTING];
	BoxMetrics *metrics = SX_Alloc(sizeof(BoxMetrics) * in->boxCount);
	double cursor = top;
	/* the floats: where the lines are in their block formatting context, those met in a line that wait below it */
	double originX = container->bfcX, originY = container->bfcY;
	W_CSSBox **waiting = SX_Alloc(sizeof(W_CSSBox *) * (in->anchorCount + 1));
	int anchor = 0, waitingCount = 0;

	memset(metrics, 0, sizeof(BoxMetrics) * in->boxCount);
	in->lineCount = in->runCount = in->fragmentCount = 0;
	measure(l, in);
	inlineEdges(in, width);
	edgeWidths(in, closing, opening);
	findBreaks(in, container->style, breaks, 0);
	if (mayCutWords(container->style)) {
		cuts = SX_Alloc(n + 1);
		findBreaks(in, container->style, cuts, 1);
	}
	for (int i = 0; i < n; i++)
		if (in->text[i] == OBJECT_REPLACEMENT && atomic < in->atomicCount) {
			W_CSSBox *box = in->atomics[atomic++];

			W_CSSLayoutAtomic(l, box, width, width);
			in->advances[i] = box->margin[W_CSSLeft] + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width
			    + box->padding[W_CSSRight] + box->border[W_CSSRight] + box->margin[W_CSSRight];
		}
	while (pos < n) {
		LineSpan span;
		int candidate = -1, end = -1, contentEnd, narrowed;
		double x, available, bandLeft, bandRight, below;

		/* the collapsible spaces at the start of a line go (Text 3, 4.1.2) */
		while (pos < n && (in->flags[pos] & W_CSS_CHAR_COLLAPSIBLE))
			pos++;
		if (pos >= n)
			break;
		span.indent = in->lineCount == 0 ? indent : 0;
		/* the room the floats leave the line */
		narrowed = W_CSSFloatBand(l, originY + cursor, 0, originX, originX + width, &bandLeft, &bandRight);
		available = bandRight - bandLeft - span.indent;
		x = opening[pos];
		for (int i = pos; i < n; i++) {
			/* a float met: on this line when it fits beside what the line has, else below it */
			while (anchor < in->anchorCount && in->anchorIndex[anchor] <= i) {
				W_CSSBox *a = in->anchorBox[anchor++];

				if (!a->floating)
					continue;
				if (W_CSSPlaceFloat(l, a, originX, originY, width, originY + cursor, i > pos ? x : 0)) {
					narrowed = W_CSSFloatBand(l, originY + cursor, 0, originX, originX + width, &bandLeft,
								  &bandRight);
					available = bandRight - bandLeft - span.indent;
				} else
					waiting[waitingCount++] = a;
			}
			if (i > pos) {
				if (breaks[i] == W_BreakMandatory) {
					end = i;
					break;
				}
				if (breaks[i] == W_BreakAllowed)
					candidate = i;
				x += closing[i] + opening[i];
			}
			if (in->flags[i] & W_CSS_CHAR_TAB)
				in->advances[i] = tabAdvance(l, in->owner[i]->style, x);
			x += in->advances[i];
			/* a space at the end hangs or goes: it never makes the line too long */
			if (trailingSpace(in, i))
				continue;
			if (x > available + width * DBL_EPSILON && !(in->flags[i] & W_CSS_CHAR_FORCED)) {
				if (candidate > pos) {
					end = candidate;
					break;
				}
				if (cuts && i > pos && cuts[i] == W_BreakAllowed) {
					end = i;
					break;
				}
			}
		}
		if (end < 0)
			end = n;
		/* the spaces at the end go or hang */
		contentEnd = end;
		while (contentEnd > pos && trailingSpace(in, contentEnd - 1))
			contentEnd--;
		span.start = pos;
		span.end = end;
		span.contentEnd = contentEnd;
		span.forced = end < n && breaks[end] == W_BreakMandatory;
		{
			double natural = opening[pos], justify, offset;
			W_CSSLine *line;

			for (int i = pos; i < contentEnd; i++)
				natural += (i > pos ? closing[i] + opening[i] : 0) + in->advances[i];
			natural += closing[contentEnd] + span.indent;
			/* too long beside the floats: below them, where there is more room */
			if (narrowed && natural > bandRight - bandLeft + width * DBL_EPSILON
			    && (below = W_CSSFloatNextBottom(l, originY + cursor)) > originY + cursor) {
				cursor = below - originY;
				continue;
			}
			if (in->lineCount == lineCapacity) {
				lineCapacity = lineCapacity ? lineCapacity * 2 : 8;
				in->lines = SX_Realloc(in->lines, sizeof(W_CSSLine) * lineCapacity);
			}
			line = &in->lines[in->lineCount++];
			memset(line, 0, sizeof(*line));
			line->top = cursor;
			offset = alignLine(container->style, in, &span, natural, bandRight - bandLeft, end >= n, &justify)
			    + bandLeft - originX;
			buildLine(l, container, &span, stack, &depth, &edge, &buildAtomic, offset, justify, line, metrics);
			line->left = offset;
			line->width = natural + (justify > 0 ? bandRight - bandLeft - natural : 0);
			cursor += line->height;
		}
		pos = end;
		for (int k = 0; k < waitingCount; k++)
			W_CSSPlaceFloat(l, waiting[k], originX, originY, width, originY + cursor, 0);
		waitingCount = 0;
	}
	/* the floats after the last line: beside it when they fit, else below */
	for (; anchor < in->anchorCount; anchor++) {
		W_CSSBox *a = in->anchorBox[anchor];
		const W_CSSLine *last = in->lineCount > 0 ? &in->lines[in->lineCount - 1] : NULL;

		if (a->floating && (last == NULL || !W_CSSPlaceFloat(l, a, originX, originY, width, originY + last->top,
								      last->width)))
			W_CSSPlaceFloat(l, a, originX, originY, width, originY + cursor, 0);
	}
	SX_Free(waiting);
	SX_Free(metrics);
	SX_Free(breaks);
	SX_Free(cuts);
	SX_Free(closing);
	SX_Free(opening);
}
