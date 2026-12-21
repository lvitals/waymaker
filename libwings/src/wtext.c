/*
 * wtext.c -- WMText: multi-line rich text view and editor
 *
 * The document is a list of text blocks, as in WINGs/wtext.c. A block
 * holds a run of text with one font, color, underline and script offset,
 * or a graphic (a pixmap or an embedded widget). A block with `first` set
 * starts a paragraph; the paragraph's margins (WMRulerMargins, in ruler
 * coordinates) live in that first block.
 *
 * Positions used by the API are byte offsets in the "model" string: the
 * text of every block, "\n" between paragraphs and U+FFFC (3 bytes) for
 * each graphic. Without graphics it equals WMGetTextStream().
 *
 * Paragraphs are laid out with word wrapping between the margins, tab
 * stops from the ruler (or every 8 spaces), left, right or centered
 * alignment. WAJustified is laid out flush left.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <ctype.h>
#include <stdint.h>
#include <strings.h>

#define DEFAULT_WIDTH 250
#define DEFAULT_HEIGHT 200
#define SCROLLER_WIDTH 20
#define OVERLAY_WIDTH 14	/* a scroller over the text: the thinnest classic knob */
#define RULER_OFFSET 22	/* ruler coordinate of the document's left edge */
#define DOC_MARGIN 4	/* pixels between the view border and the text */
#define TOP_MARGIN 2
#define TEXT_EDGE 2	/* inside a relief */
#define TAB_SPACES 8	/* a tab with no stops: to the next multiple of so many spaces */
#define MIN_LINE_W 10	/* a line is never narrower, whatever the margins */
#define FALLBACK_SPACE 4	/* a font without a space */
#define OBJECT_CHAR "\xef\xbf\xbc"	/* U+FFFC */
#define OBJECT_LEN 3
#define CURSOR_BLINK_ON 600
#define CURSOR_BLINK_OFF 300

typedef struct TextBlock {
	char *text;
	int used;	/* bytes of text */
	WMFont *font;
	WMColor *color;
	WMPixmap *pixmap;
	WMView *widgetView;
	char *description;
	WMRulerMargins *margins;	/* first blocks only */
	int script;
	struct W_Text *owner;
	unsigned int first:1;
	unsigned int underlined:1;
	unsigned int graphic:1;
	unsigned int object:1;
	unsigned int kanji:1;
} TextBlock;

typedef struct {
	int block;
	int off, len;	/* bytes inside the block (graphics: 0, 0) */
	int x, width;
} Frag;

typedef struct {
	int y, height, ascent;
	int firstFrag, nFrags;
	int startPos, endPos;	/* model positions covered (endPos excludes "\n") */
} Line;

typedef struct W_Text {
	W_Class widgetClass;
	W_View *view;
	W_View *docView;

	WMRuler *ruler;
	WMScroller *vScroller;
	WMScroller *hScroller;

	WMArray *blocks;	/* TextBlock* */
	Line *lines;
	int nLines, capLines;
	Frag *frags;
	int nFrags, capFrags;
	int docHeight, docWidth;
	int vpos, hpos;

	WMFont *dFont;
	WMColor *dColor;
	WMColor *selColor;
	WMRulerMargins dMargins;
	WMAlignment alignment;
	WMReliefType relief;

	int insert;	/* insertion point */
	int selAnchor;	/* selection is [min(anchor,insert), max(anchor,insert)) */
	int goalX;	/* for Up/Down */

	WMTextDelegate *delegate;
	WMAction *parser;
	WMAction *writer;
	WMHandlerID timerID;

	struct {
		unsigned int scrollersOverlay:1;	/* thin, over the text (ScrollerVisibility automatic) */
		unsigned int scrollersLeft:1;	/* the vertical one at the left (ScrollerPosition) */
		unsigned int editable:1;
		unsigned int monoFont:1;
		unsigned int ignoresNewline:1;
		unsigned int indentNewLine:1;
		unsigned int frozen:1;
		unsigned int hasRuler:1;
		unsigned int rulerShown:1;
		unsigned int focused:1;
		unsigned int cursorOn:1;
		unsigned int dragging:1;
		unsigned int waitingSelection:1;
		unsigned int underlineNew:1;
	} flags;
} Text;

static void relayout(Text *tPtr);
static void scrollToInsertion(Text *tPtr);

/* ------------------------------------------------------------------ */
/* Blocks                                                             */
/* ------------------------------------------------------------------ */

static WMRulerMargins *copyMargins(const WMRulerMargins *m)
{
	WMRulerMargins *c = wmalloc(sizeof(WMRulerMargins));

	*c = *m;
	c->tabs = m->tabs ? WMCreateArrayWithArray(m->tabs) : NULL;
	return c;
}

static TextBlock *newTextBlock(Text *tPtr, const char *text, int len, WMFont *font, WMColor *color)
{
	TextBlock *tb = wmalloc(sizeof(TextBlock));

	if (len < 0)
		len = text ? (int)strlen(text) : 0;
	tb->text = wmalloc((size_t)len + 1);
	if (len)
		memcpy(tb->text, text, (size_t)len);
	tb->used = len;
	tb->font = WMRetainFont(font ? font : tPtr->dFont);
	tb->color = WMRetainColor(color ? color : tPtr->dColor);
	return tb;
}

static void freeBlock(TextBlock *tb)
{
	wfree(tb->text);
	WMReleaseFont(tb->font);
	WMReleaseColor(tb->color);
	WMReleasePixmap(tb->pixmap);
	wfree(tb->description);
	WMFreeRulerMargins(tb->margins);
	wfree(tb);
}

static TextBlock *blockAt(Text *tPtr, int i)
{
	return WMGetFromArray(tPtr->blocks, i);
}

static int nBlocks(Text *tPtr)
{
	return WMGetArrayItemCount(tPtr->blocks);
}

static int blockLen(TextBlock *tb)
{
	return tb->graphic ? OBJECT_LEN : tb->used;
}

/* model position where block i starts (after its paragraph break) */
static int blockStart(Text *tPtr, int index)
{
	int i, pos = 0;

	for (i = 0; i < index; i++) {
		TextBlock *tb = blockAt(tPtr, i);

		pos += blockLen(tb);
		if (i + 1 < nBlocks(tPtr) && blockAt(tPtr, i + 1)->first)
			pos++;
	}
	return pos;
}

static int modelLength(Text *tPtr)
{
	int n = nBlocks(tPtr);

	return n ? blockStart(tPtr, n - 1) + blockLen(blockAt(tPtr, n - 1)) : 0;
}

/*
 * Block and offset of a position. A position right after a paragraph
 * break belongs to the next block (offset 0); the one before it to the
 * end of the previous block.
 */
static void locate(Text *tPtr, int pos, int *bi, int *off)
{
	int i, start = 0, n = nBlocks(tPtr);

	for (i = 0; i < n; i++) {
		TextBlock *tb = blockAt(tPtr, i);
		int len = blockLen(tb);

		if (pos <= start + len) {
			/* at the end of a block that is followed by a block of the
			 * same paragraph: prefer the start of the next one only if
			 * this block is a graphic */
			if (pos == start + len && tb->graphic && i + 1 < n && !blockAt(tPtr, i + 1)->first) {
				*bi = i + 1;
				*off = 0;
				return;
			}
			*bi = i;
			*off = pos - start;
			return;
		}
		start += len;
		if (i + 1 < n && blockAt(tPtr, i + 1)->first)
			start++;
	}
	*bi = n - 1;
	*off = n ? blockLen(blockAt(tPtr, n - 1)) : 0;
}

static WMRulerMargins *paragraphMargins(Text *tPtr, int bi)
{
	while (bi > 0 && !blockAt(tPtr, bi)->first)
		bi--;
	if (bi >= 0 && bi < nBlocks(tPtr) && blockAt(tPtr, bi)->margins)
		return blockAt(tPtr, bi)->margins;
	return &tPtr->dMargins;
}

static Bool sameAttributes(TextBlock *a, TextBlock *b)
{
	return !a->graphic && !b->graphic && a->font == b->font &&
		WMIsColorEqualToColor(a->color, b->color) && a->underlined == b->underlined &&
		a->script == b->script;
}

/* keeps the block list canonical after an edit */
static void normalize(Text *tPtr)
{
	int i;

	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);

		if (tb->graphic || tb->used > 0)
			continue;
		/* an empty block is only needed for an empty paragraph */
		if (!tb->first && i > 0) {
			WMDeleteFromArray(tPtr->blocks, i);
			freeBlock(tb);
			i--;
		} else if (i + 1 < nBlocks(tPtr) && !blockAt(tPtr, i + 1)->first) {
			TextBlock *next = blockAt(tPtr, i + 1);

			next->first = tb->first;
			if (tb->margins && next->margins == NULL) {
				next->margins = tb->margins;
				tb->margins = NULL;
			}
			WMDeleteFromArray(tPtr->blocks, i);
			freeBlock(tb);
			i--;
		}
	}
	for (i = 0; i + 1 < nBlocks(tPtr); i++) {
		TextBlock *a = blockAt(tPtr, i), *b = blockAt(tPtr, i + 1);

		if (!b->first && sameAttributes(a, b)) {
			a->text = wrealloc(a->text, (size_t)(a->used + b->used + 1));
			memcpy(a->text + a->used, b->text, (size_t)b->used);
			a->used += b->used;
			a->text[a->used] = 0;
			WMDeleteFromArray(tPtr->blocks, i + 1);
			freeBlock(b);
			i--;
		}
	}
	if (nBlocks(tPtr) == 0) {
		TextBlock *tb = newTextBlock(tPtr, "", 0, NULL, NULL);

		tb->first = 1;
		tb->owner = tPtr;
		WMAddToArray(tPtr->blocks, tb);
	}
	blockAt(tPtr, 0)->first = 1;
}

/* splits block bi at off; returns the index of the second half */
static int splitBlock(Text *tPtr, int bi, int off)
{
	TextBlock *tb = blockAt(tPtr, bi), *nb;

	if (tb->graphic)
		return off == 0 ? bi : bi + 1;
	nb = newTextBlock(tPtr, tb->text + off, tb->used - off, tb->font, tb->color);
	nb->underlined = tb->underlined;
	nb->script = tb->script;
	nb->owner = tPtr;
	tb->used = off;
	tb->text[off] = 0;
	WMInsertInArray(tPtr->blocks, bi + 1, nb);
	return bi + 1;
}

/* attributes for new text typed at a position */
static TextBlock *styleAt(Text *tPtr, int bi)
{
	int i;

	for (i = bi; i >= 0; i--)
		if (!blockAt(tPtr, i)->graphic)
			return blockAt(tPtr, i);
	return NULL;
}

/* inserts text without newlines at pos */
static void insertPlain(Text *tPtr, int pos, const char *s, int len)
{
	int bi, off;
	TextBlock *tb;

	if (len <= 0)
		return;
	locate(tPtr, pos, &bi, &off);
	tb = blockAt(tPtr, bi);
	if (tb->graphic) {
		TextBlock *style = styleAt(tPtr, bi);
		TextBlock *nb = newTextBlock(tPtr, s, len, style ? style->font : NULL,
					     style ? style->color : NULL);

		nb->owner = tPtr;
		if (off == 0) {
			nb->first = tb->first;
			nb->margins = tb->margins;
			tb->margins = NULL;
			tb->first = 0;
			WMInsertInArray(tPtr->blocks, bi, nb);
		} else {
			WMInsertInArray(tPtr->blocks, bi + 1, nb);
		}
		return;
	}
	tb->text = wrealloc(tb->text, (size_t)(tb->used + len + 1));
	memmove(tb->text + off + len, tb->text + off, (size_t)(tb->used - off + 1));
	memcpy(tb->text + off, s, (size_t)len);
	tb->used += len;
}

static void insertParagraphBreak(Text *tPtr, int pos)
{
	int bi, off, nbi;
	TextBlock *nb;
	WMRulerMargins *m;

	locate(tPtr, pos, &bi, &off);
	m = paragraphMargins(tPtr, bi);
	if (blockAt(tPtr, bi)->graphic) {
		if (off == 0) {
			TextBlock *g = blockAt(tPtr, bi);
			TextBlock *style = styleAt(tPtr, bi);

			/* an empty paragraph before the graphic */
			nb = newTextBlock(tPtr, "", 0, style ? style->font : NULL, style ? style->color : NULL);
			nb->owner = tPtr;
			nb->first = g->first;
			nb->margins = g->margins;
			g->margins = NULL;
			g->first = 1;
			g->margins = copyMargins(nb->margins ? nb->margins : m);
			WMInsertInArray(tPtr->blocks, bi, nb);
			return;
		}
		nbi = bi + 1;
		{
			TextBlock *style = styleAt(tPtr, bi);

			nb = newTextBlock(tPtr, "", 0, style ? style->font : NULL, style ? style->color : NULL);
		}
		nb->owner = tPtr;
		WMInsertInArray(tPtr->blocks, nbi, nb);
	} else {
		nbi = splitBlock(tPtr, bi, off);
		nb = blockAt(tPtr, nbi);
	}
	nb->first = 1;
	WMFreeRulerMargins(nb->margins);
	nb->margins = copyMargins(tPtr->flags.indentNewLine || m != &tPtr->dMargins ? m : &tPtr->dMargins);
}

static void insertText(Text *tPtr, int pos, const char *s)
{
	while (s && *s) {
		const char *nl = strchr(s, '\n');
		int len = nl ? (int)(nl - s) : (int)strlen(s);

		insertPlain(tPtr, pos, s, len);
		pos += len;
		if (!nl)
			break;
		insertParagraphBreak(tPtr, pos);
		pos++;
		s = nl + 1;
	}
}

static void deleteRange(Text *tPtr, int a, int b)
{
	int i, start = 0;

	if (a > b) {
		int t = a;

		a = b;
		b = t;
	}
	if (a == b)
		return;
	for (i = 0; i < nBlocks(tPtr) && start < b; i++) {
		TextBlock *tb = blockAt(tPtr, i);
		int len, s, e;

		/* the paragraph break before this block */
		if (i > 0 && tb->first) {
			if (start >= a && start < b) {
				tb->first = 0;
				WMFreeRulerMargins(tb->margins);
				tb->margins = NULL;
			}
			start++;
		}
		len = blockLen(tb);
		s = WMAX(a, start) - start;
		e = WMIN(b, start + len) - start;
		if (s < e) {
			if (tb->graphic) {
				if (tb->widgetView)
					W_UnmapView(tb->widgetView);
				WMDeleteFromArray(tPtr->blocks, i);
				if (tb->first && i < nBlocks(tPtr)) {
					TextBlock *next = blockAt(tPtr, i);

					if (!next->first) {
						next->first = 1;
						next->margins = tb->margins;
						tb->margins = NULL;
					}
				}
				tb->owner = NULL;
				freeBlock(tb);
				i--;
				start += len;
				continue;
			}
			memmove(tb->text + s, tb->text + e, (size_t)(tb->used - e + 1));
			tb->used -= e - s;
			start += len;
			continue;
		}
		start += len;
	}
	normalize(tPtr);
}

/* the model string (paragraph breaks and object characters included) */
static char *modelText(Text *tPtr, int a, int b, Bool skipObjects)
{
	WMData *out = WMCreateDataWithCapacity(256);
	int i, pos = 0;
	char zero = 0, *s;

	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);
		int len = blockLen(tb), s0, e0;

		if (i > 0 && tb->first) {
			if (pos >= a && pos < b)
				WMAppendDataBytes(out, "\n", 1);
			pos++;
		}
		s0 = WMAX(a, pos) - pos;
		e0 = WMIN(b, pos + len) - pos;
		if (s0 < e0) {
			if (tb->graphic) {
				if (!skipObjects)
					WMAppendDataBytes(out, OBJECT_CHAR, OBJECT_LEN);
			} else {
				WMAppendDataBytes(out, tb->text + s0, (unsigned)(e0 - s0));
			}
		}
		pos += len;
	}
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

/* ------------------------------------------------------------------ */
/* Layout                                                             */
/* ------------------------------------------------------------------ */

static int docX(int rulerX)
{
	return rulerX - RULER_OFFSET + DOC_MARGIN;
}

static int spaceWidth(WMFont *font)
{
	int w = WMWidthOfString(font, " ", 1);

	return w > 0 ? w : FALLBACK_SPACE;
}

static int nextTabStop(Text *tPtr, WMRulerMargins *m, int x, WMFont *font)
{
	void *tab;
	WMArrayIterator iter;
	int step;

	(void)tPtr;
	if (m->tabs) {
		WM_ITERATE_ARRAY(m->tabs, tab, iter) {
			int tx = docX((int)(intptr_t)tab);

			if (tx > x)
				return tx;
		}
	}
	step = spaceWidth(font) * TAB_SPACES;
	return ((x - DOC_MARGIN) / step + 1) * step + DOC_MARGIN;
}

static void graphicSize(TextBlock *tb, int *w, int *h)
{
	if (tb->pixmap) {
		WMSize s = WMGetPixmapSize(tb->pixmap);

		*w = (int)s.width;
		*h = (int)s.height;
	} else if (tb->widgetView) {
		*w = (int)tb->widgetView->size.width;
		*h = (int)tb->widgetView->size.height;
	} else {
		*w = *h = 0;
	}
}

static Frag *addFrag(Text *tPtr)
{
	if (tPtr->nFrags == tPtr->capFrags) {
		tPtr->capFrags = tPtr->capFrags ? tPtr->capFrags * 2 : 256;
		tPtr->frags = wrealloc(tPtr->frags, sizeof(Frag) * (size_t)tPtr->capFrags);
	}
	memset(&tPtr->frags[tPtr->nFrags], 0, sizeof(Frag));
	return &tPtr->frags[tPtr->nFrags++];
}

static Line *addLine(Text *tPtr)
{
	if (tPtr->nLines == tPtr->capLines) {
		tPtr->capLines = tPtr->capLines ? tPtr->capLines * 2 : 64;
		tPtr->lines = wrealloc(tPtr->lines, sizeof(Line) * (size_t)tPtr->capLines);
	}
	memset(&tPtr->lines[tPtr->nLines], 0, sizeof(Line));
	return &tPtr->lines[tPtr->nLines++];
}

/* width of [off, off+len) of a text block starting at pen x (tabs expand) */
static int measure(Text *tPtr, TextBlock *tb, WMRulerMargins *m, int off, int len, int x)
{
	int i = off, end = off + len, start = x;

	while (i < end) {
		const char *tab = memchr(tb->text + i, '\t', (size_t)(end - i));
		int n = tab ? (int)(tab - (tb->text + i)) : end - i;

		x += WMWidthOfString(tb->font, tb->text + i, n);
		i += n;
		if (tab) {
			x = nextTabStop(tPtr, m, x, tb->font);
			i++;
		}
	}
	return x - start;
}

typedef struct {
	int block, off, len;	/* graphics: len 0 */
	Bool space;	/* spaces and tabs */
} Token;

static void finishLine(Text *tPtr, Line *line, int lineLeft, int limit)
{
	int i, maxAsc = 0, maxDesc = 0, right = lineLeft, shift = 0;

	for (i = line->firstFrag; i < line->firstFrag + line->nFrags; i++) {
		Frag *f = &tPtr->frags[i];
		TextBlock *tb = blockAt(tPtr, f->block);

		if (tb->graphic) {
			int w, h;

			graphicSize(tb, &w, &h);
			maxAsc = WMAX(maxAsc, h);
		} else {
			maxAsc = WMAX(maxAsc, WMFontAscent(tb->font) + WMAX(0, tb->script));
			maxDesc = WMAX(maxDesc, (int)WMFontHeight(tb->font) - WMFontAscent(tb->font) -
				       WMIN(0, tb->script));
		}
		/* trailing spaces do not count for alignment */
		if (!(tb->graphic == 0 && f->len > 0 &&
		      strspn(tb->text + f->off, " \t") == (size_t)f->len))
			right = f->x + f->width;
	}
	if (line->nFrags == 0 || maxAsc + maxDesc == 0) {
		TextBlock *tb = line->nFrags ? blockAt(tPtr, tPtr->frags[line->firstFrag].block) : NULL;
		WMFont *font = tb && !tb->graphic ? tb->font : tPtr->dFont;

		maxAsc = WMFontAscent(font);
		maxDesc = (int)WMFontHeight(font) - maxAsc;
	}
	line->ascent = maxAsc;
	line->height = maxAsc + maxDesc;

	if (tPtr->alignment == WARight)
		shift = limit - right;
	else if (tPtr->alignment == WACenter)
		shift = (limit - right) / 2;
	if (shift > 0)
		for (i = line->firstFrag; i < line->firstFrag + line->nFrags; i++)
			tPtr->frags[i].x += shift;
}

static void layoutParagraph(Text *tPtr, int firstBlock, int lastBlock, int *y, int *pos)
{
	WMRulerMargins *m = paragraphMargins(tPtr, firstBlock);
	int width = (int)tPtr->docView->size.width;
	int limit = m->right > 0 ? WMIN(docX(m->right), width - DOC_MARGIN) : width - DOC_MARGIN;
	int firstX = docX(m->first), bodyX = docX(m->body);
	Token *tokens = NULL;
	int nTok = 0, capTok = 0, t, x;
	Line *line;
	int bi;

	if (limit < firstX + MIN_LINE_W)
		limit = firstX + MIN_LINE_W;

	/* tokens: words, runs of blanks, graphics */
	for (bi = firstBlock; bi <= lastBlock; bi++) {
		TextBlock *tb = blockAt(tPtr, bi);
		int i = 0;

		if (tb->graphic) {
			if (nTok == capTok) {
				capTok = capTok ? capTok * 2 : 64;
				tokens = wrealloc(tokens, sizeof(Token) * (size_t)capTok);
			}
			tokens[nTok].block = bi;
			tokens[nTok].off = 0;
			tokens[nTok].len = 0;
			tokens[nTok].space = False;
			nTok++;
			continue;
		}
		while (i < tb->used) {
			Bool space = tb->text[i] == ' ' || tb->text[i] == '\t';
			int j = i;

			while (j < tb->used && (tb->text[j] == ' ' || tb->text[j] == '\t') == space)
				j++;
			if (nTok == capTok) {
				capTok = capTok ? capTok * 2 : 64;
				tokens = wrealloc(tokens, sizeof(Token) * (size_t)capTok);
			}
			tokens[nTok].block = bi;
			tokens[nTok].off = i;
			tokens[nTok].len = j - i;
			tokens[nTok].space = space;
			nTok++;
			i = j;
		}
	}

	line = addLine(tPtr);
	line->y = *y;
	line->firstFrag = tPtr->nFrags;
	line->startPos = *pos;
	x = firstX;

	for (t = 0; t < nTok; t++) {
		Token *tok = &tokens[t];
		TextBlock *tb = blockAt(tPtr, tok->block);
		int w;

		if (tb->graphic) {
			int gh;

			graphicSize(tb, &w, &gh);
		} else {
			w = measure(tPtr, tb, m, tok->off, tok->len, x);
		}

		if (!tok->space && x + w > limit && line->nFrags > 0) {
			/* wrap before this token */
			finishLine(tPtr, line, x, limit);
			*y += line->height;
			line = addLine(tPtr);
			line->y = *y;
			line->firstFrag = tPtr->nFrags;
			line->startPos = *pos;
			x = bodyX;
			if (!tb->graphic)
				w = measure(tPtr, tb, m, tok->off, tok->len, x);
		}
		if (!tb->graphic && !tok->space && x + w > limit) {
			/* a word longer than the line: break it between characters (grapheme clusters) */
			int off = tok->off, end = tok->off + tok->len;

			while (off < end) {
				int n = 0, cw = 0;

				while (off + n < end) {
					int step = wutf8_next_grapheme(tb->text + off + n, (size_t)(end - off - n));
					int nw = WMWidthOfString(tb->font, tb->text + off, n + step);

					if (x + nw > limit && n > 0)
						break;
					n += step;
					cw = nw;
				}
				{
					Frag *f = addFrag(tPtr);

					f->block = tok->block;
					f->off = off;
					f->len = n;
					f->x = x;
					f->width = cw;
					line->nFrags++;
				}
				*pos += n;
				off += n;
				x += cw;
				if (off < end) {
					line->endPos = *pos;
					finishLine(tPtr, line, x, limit);
					*y += line->height;
					line = addLine(tPtr);
					line->y = *y;
					line->firstFrag = tPtr->nFrags;
					line->startPos = *pos;
					x = bodyX;
				}
			}
			continue;
		}
		{
			Frag *f = NULL;

			/* extend the previous fragment of the same block */
			if (line->nFrags > 0 && !tb->graphic) {
				Frag *prev = &tPtr->frags[tPtr->nFrags - 1];

				if (prev->block == tok->block && prev->off + prev->len == tok->off) {
					prev->len += tok->len;
					prev->width += w;
					f = prev;
				}
			}
			if (f == NULL) {
				f = addFrag(tPtr);
				f->block = tok->block;
				f->off = tok->off;
				f->len = tok->len;
				f->x = x;
				f->width = w;
				line->nFrags++;
			}
		}
		x += w;
		*pos += tb->graphic ? OBJECT_LEN : tok->len;
		line->endPos = *pos;
	}
	if (line->nFrags == 0) {
		/* empty paragraph: keep a fragment for the cursor and its font */
		Frag *f = addFrag(tPtr);

		f->block = firstBlock;
		f->x = firstX;
		line->nFrags = 1;
	}
	line->endPos = *pos;
	finishLine(tPtr, line, x, limit);
	*y += line->height;
	tPtr->docWidth = WMAX(tPtr->docWidth, limit + DOC_MARGIN);
	wfree(tokens);
}

static void updateScrollers(Text *tPtr)
{
	int vh = (int)tPtr->docView->size.height;

	if (tPtr->vScroller) {
		if (tPtr->docHeight <= vh)
			WMSetScrollerParameters(tPtr->vScroller, 0, 1);
		else
			WMSetScrollerParameters(tPtr->vScroller,
						(float)tPtr->vpos / (float)(tPtr->docHeight - vh),
						(float)vh / (float)tPtr->docHeight);
	}
	if (tPtr->hScroller) {
		int vw = (int)tPtr->docView->size.width;

		if (tPtr->docWidth <= vw)
			WMSetScrollerParameters(tPtr->hScroller, 0, 1);
		else
			WMSetScrollerParameters(tPtr->hScroller,
						(float)tPtr->hpos / (float)(tPtr->docWidth - vw),
						(float)vw / (float)tPtr->docWidth);
	}
}

static void placeWidgets(Text *tPtr)
{
	int i, j;

	for (i = 0; i < tPtr->nLines; i++) {
		Line *line = &tPtr->lines[i];

		for (j = line->firstFrag; j < line->firstFrag + line->nFrags; j++) {
			TextBlock *tb = blockAt(tPtr, tPtr->frags[j].block);

			if (tb->widgetView) {
				int w, h;

				graphicSize(tb, &w, &h);
				W_MoveView(tb->widgetView, tPtr->frags[j].x - tPtr->hpos,
					   line->y + line->ascent - h - tPtr->vpos);
				if (!tb->widgetView->flags.mapped)
					W_MapView(tb->widgetView);
			}
		}
	}
}

static void relayout(Text *tPtr)
{
	int i, first = 0, y = TOP_MARGIN, pos = 0;

	if (tPtr->flags.frozen)
		return;
	tPtr->nLines = 0;
	tPtr->nFrags = 0;
	tPtr->docWidth = 0;
	for (i = 1; i <= nBlocks(tPtr); i++) {
		if (i == nBlocks(tPtr) || blockAt(tPtr, i)->first) {
			layoutParagraph(tPtr, first, i - 1, &y, &pos);
			if (i < nBlocks(tPtr))
				pos++;	/* the paragraph break */
			first = i;
		}
	}
	tPtr->docHeight = y + TOP_MARGIN;
	{
		int maxV = WMAX(0, tPtr->docHeight - (int)tPtr->docView->size.height);

		tPtr->vpos = W_CLAMP(tPtr->vpos, 0, maxV);
	}
	placeWidgets(tPtr);
	updateScrollers(tPtr);
	W_InvalidateView(tPtr->docView);
}

/* ------------------------------------------------------------------ */
/* Geometry                                                           */
/* ------------------------------------------------------------------ */

/* x offset of byte `n` inside fragment f */
static int fragOffsetX(Text *tPtr, Frag *f, int n)
{
	TextBlock *tb = blockAt(tPtr, f->block);

	if (tb->graphic)
		return n > 0 ? f->width : 0;
	return measure(tPtr, tb, paragraphMargins(tPtr, f->block), f->off, n, f->x);
}

static int lineOfPosition(Text *tPtr, int pos)
{
	int i;

	for (i = 0; i < tPtr->nLines; i++) {
		Line *l = &tPtr->lines[i];

		if (pos < l->endPos)
			return i;
		if (pos == l->endPos) {
			/* the end of a wrapped line is the start of the next one */
			if (i + 1 < tPtr->nLines && tPtr->lines[i + 1].startPos == pos)
				return i + 1;
			return i;
		}
	}
	return tPtr->nLines - 1;
}

/* document coordinates of the insertion caret for a position */
static void positionToPoint(Text *tPtr, int pos, int *x, int *y, int *h)
{
	int li = lineOfPosition(tPtr, pos), i, p;
	Line *l;

	if (li < 0) {
		*x = DOC_MARGIN;
		*y = TOP_MARGIN;
		*h = (int)WMFontHeight(tPtr->dFont);
		return;
	}
	l = &tPtr->lines[li];
	*y = l->y;
	*h = l->height;
	p = l->startPos;
	*x = tPtr->frags[l->firstFrag].x;
	for (i = l->firstFrag; i < l->firstFrag + l->nFrags; i++) {
		Frag *f = &tPtr->frags[i];
		TextBlock *tb = blockAt(tPtr, f->block);
		int len = tb->graphic ? OBJECT_LEN : f->len;

		if (pos <= p + len) {
			*x = f->x + (tb->graphic ? (pos > p ? f->width : 0) : fragOffsetX(tPtr, f, pos - p));
			return;
		}
		p += len;
		*x = f->x + f->width;
	}
}

static int pointToPosition(Text *tPtr, int x, int y)
{
	int li, i, p;
	Line *l;

	if (tPtr->nLines == 0)
		return 0;
	for (li = 0; li < tPtr->nLines - 1; li++)
		if (y < tPtr->lines[li].y + tPtr->lines[li].height)
			break;
	l = &tPtr->lines[li];
	p = l->startPos;
	for (i = l->firstFrag; i < l->firstFrag + l->nFrags; i++) {
		Frag *f = &tPtr->frags[i];
		TextBlock *tb = blockAt(tPtr, f->block);

		if (tb->graphic) {
			if (x < f->x + f->width / 2)
				return p;
			p += OBJECT_LEN;
			continue;
		}
		if (x < f->x + f->width) {
			int n = 0;

			while (n < f->len) {
				int step = wutf8_next_grapheme(tb->text + f->off + n, (size_t)(f->len - n));
				int a = fragOffsetX(tPtr, f, n), b = fragOffsetX(tPtr, f, n + step);

				if (x < f->x + (a + b) / 2)
					break;
				n += step;
			}
			return p + n;
		}
		p += f->len;
	}
	return l->endPos;
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

static int selStart(Text *tPtr)
{
	return WMIN(tPtr->selAnchor, tPtr->insert);
}

static int selEnd(Text *tPtr)
{
	return WMAX(tPtr->selAnchor, tPtr->insert);
}

static void paintDocument(WMView *view, WMPainter *p, void *data)
{
	Text *tPtr = data;
	WMScreen *scr = view->screen;
	int li, i, ss = selStart(tPtr), se = selEnd(tPtr);
	int top = tPtr->vpos, bottom = tPtr->vpos + (int)view->size.height;

	for (li = 0; li < tPtr->nLines; li++) {
		Line *l = &tPtr->lines[li];
		int p0 = l->startPos, baseline = l->y + l->ascent - tPtr->vpos;

		if (l->y + l->height < top)
			continue;
		if (l->y > bottom)
			break;
		for (i = l->firstFrag; i < l->firstFrag + l->nFrags; i++) {
			Frag *f = &tPtr->frags[i];
			TextBlock *tb = blockAt(tPtr, f->block);
			int len = tb->graphic ? OBJECT_LEN : f->len, fx = f->x - tPtr->hpos;

			/* selection */
			if (ss < se && p0 + len > ss && p0 < se) {
				int a = WMAX(ss, p0) - p0, b = WMIN(se, p0 + len) - p0;
				int xa = tb->graphic ? 0 : fragOffsetX(tPtr, f, a);
				int xb = tb->graphic ? f->width : fragOffsetX(tPtr, f, b);

				WMPaintFillRect(p, tPtr->selColor, fx + xa, l->y - tPtr->vpos,
						(unsigned)WMAX(1, xb - xa), (unsigned)l->height);
			}
			if (tb->graphic) {
				if (tb->pixmap) {
					WMSize s = WMGetPixmapSize(tb->pixmap);

					WMPaintPixmap(p, tb->pixmap, fx, baseline - (int)s.height);
				}
			} else if (f->len > 0) {
				/* draw pieces between tabs at their tab stops */
				int off = f->off, end = f->off + f->len;

				while (off < end) {
					const char *tab = memchr(tb->text + off, '\t', (size_t)(end - off));
					int n = tab ? (int)(tab - (tb->text + off)) : end - off;
					int px = fx + fragOffsetX(tPtr, f, off - f->off);

					if (n > 0)
						W_PaintGlyphs(p, tb->font, W_ColorToPixel(tb->color), px,
							      baseline - tb->script, tb->text + off, n);
					off += n + (tab ? 1 : 0);
				}
				if (tb->underlined)
					WMPaintLine(p, tb->color, fx, baseline + 1, fx + f->width - 1, baseline + 1);
			}
			p0 += len;
		}
	}

	if (tPtr->flags.editable && tPtr->flags.focused && tPtr->flags.cursorOn &&
	    W_FocusedViewIsKey(tPtr->view) && ss == se) {
		int x, y, h;

		positionToPoint(tPtr, tPtr->insert, &x, &y, &h);
		WMPaintLine(p, scr->text, x - tPtr->hpos, y - tPtr->vpos, x - tPtr->hpos,
			    y - tPtr->vpos + h - 1);
	}
}

static void paintText(WMView *view, WMPainter *p, void *data)
{
	Text *tPtr = data;

	if (!view->screen->look.soft)
		WMPaintRelief(p, 0, 0, view->size.width, view->size.height, tPtr->relief);
}

/* the soft look: the border over the document, its rounded corners not covered */
static void overPaintText(WMView *view, WMPainter *p, void *data)
{
	Text *tPtr = data;

	if (view->screen->look.soft)
		W_PaintBezel(p, view, W_BezelCard, 0, 0, view->size.width, view->size.height, tPtr->relief);
}

/* ------------------------------------------------------------------ */
/* Notifications, blinking, scrolling                                 */
/* ------------------------------------------------------------------ */

static void notify(Text *tPtr, const char *name, intptr_t movement)
{
	WMNotification *n = WMCreateNotification(name, tPtr, (void *)movement);

	if (tPtr->delegate) {
		if (name == WMTextDidChangeNotification && tPtr->delegate->didChange)
			tPtr->delegate->didChange(tPtr->delegate, n);
		else if (name == WMTextDidBeginEditingNotification && tPtr->delegate->didBeginEditing)
			tPtr->delegate->didBeginEditing(tPtr->delegate, n);
		else if (name == WMTextDidEndEditingNotification && tPtr->delegate->didEndEditing)
			tPtr->delegate->didEndEditing(tPtr->delegate, n);
	}
	WMPostNotification(n);
	WMReleaseNotification(n);
}

static void blink(void *data)
{
	Text *tPtr = data;

	tPtr->flags.cursorOn = !tPtr->flags.cursorOn;
	tPtr->timerID = WMAddTimerHandler(tPtr->flags.cursorOn ? CURSOR_BLINK_ON : CURSOR_BLINK_OFF,
					  blink, tPtr);
	W_InvalidateView(tPtr->docView);
}

static void stopBlink(Text *tPtr)
{
	if (tPtr->timerID) {
		WMDeleteTimerHandler(tPtr->timerID);
		tPtr->timerID = NULL;
	}
}

static void restartBlink(Text *tPtr)
{
	stopBlink(tPtr);
	tPtr->flags.cursorOn = 1;
	if (tPtr->flags.focused && tPtr->flags.editable)
		tPtr->timerID = WMAddTimerHandler(CURSOR_BLINK_ON, blink, tPtr);
	W_InvalidateView(tPtr->docView);
}

static void setVPos(Text *tPtr, int vpos)
{
	int maxV = WMAX(0, tPtr->docHeight - (int)tPtr->docView->size.height);

	vpos = W_CLAMP(vpos, 0, maxV);
	if (vpos == tPtr->vpos)
		return;
	tPtr->vpos = vpos;
	placeWidgets(tPtr);
	updateScrollers(tPtr);
	W_InvalidateView(tPtr->docView);
}

/* a finger drags the document (touch.c): True if it moved */
static Bool touchScroll(W_View *view, int dx, int dy)
{
	Text *tPtr = view->scrollData;
	int before = tPtr->vpos;

	(void)dx;
	setVPos(tPtr, tPtr->vpos + dy);
	return tPtr->vpos != before;
}

static void scrollToInsertion(Text *tPtr)
{
	int x, y, h, vh = (int)tPtr->docView->size.height;

	if (tPtr->flags.frozen)
		return;
	positionToPoint(tPtr, tPtr->insert, &x, &y, &h);
	if (y < tPtr->vpos)
		setVPos(tPtr, y <= TOP_MARGIN ? 0 : y);
	else if (y + h > tPtr->vpos + vh)
		setVPos(tPtr, y + h - vh);
}

/*
 * The ruler shows the margins under the text: what the paragraphs keep
 * (RULER_OFFSET is the left edge of the text) moved to where the text is
 * drawn, past the scroller and scrolled with it. A right margin of 0 (the
 * width of the view) is shown at the right edge of the text.
 */
static int rulerShift(Text *tPtr)
{
	return tPtr->docView->pos.x - WMWidgetView(tPtr->ruler)->pos.x - tPtr->hpos - RULER_OFFSET + DOC_MARGIN;
}

static int rulerRightEdge(Text *tPtr)
{
	return tPtr->docView->pos.x - WMWidgetView(tPtr->ruler)->pos.x - tPtr->hpos +
	       (int)tPtr->docView->size.width - DOC_MARGIN;
}

static WMArray *shiftedTabs(WMArray *tabs, int by)
{
	WMArray *out;
	int i;

	if (tabs == NULL)
		return NULL;
	out = WMCreateArray(WMGetArrayItemCount(tabs));
	for (i = 0; i < WMGetArrayItemCount(tabs); i++)
		WMAddToArray(out, (void *)((intptr_t)WMGetFromArray(tabs, i) + by));
	return out;
}

static void syncRuler(Text *tPtr)
{
	WMRulerMargins *pm, m;
	int bi, off, shift;

	if (tPtr->ruler == NULL)
		return;
	locate(tPtr, tPtr->insert, &bi, &off);
	pm = paragraphMargins(tPtr, bi);
	shift = rulerShift(tPtr);
	m.left = pm->left + shift;
	m.first = pm->first + shift;
	m.body = pm->body + shift;
	m.right = pm->right > 0 ? WMIN(pm->right + shift, rulerRightEdge(tPtr)) : rulerRightEdge(tPtr);
	m.tabs = shiftedTabs(pm->tabs, shift);
	WMSetRulerOffset(tPtr->ruler, WMAX(0, RULER_OFFSET + shift));
	WMSetRulerMargins(tPtr->ruler, m);
	if (m.tabs)
		WMFreeArray(m.tabs);
}

static void contentChanged(Text *tPtr)
{
	relayout(tPtr);
	scrollToInsertion(tPtr);
	restartBlink(tPtr);
	notify(tPtr, WMTextDidChangeNotification, 0);
}

/* ------------------------------------------------------------------ */
/* Selection ownership and clipboard                                  */
/* ------------------------------------------------------------------ */

static WMData *convertSelection(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	Text *tPtr = cdata;
	char *s;
	WMData *data;

	(void)view;
	(void)sel;
	(void)mime;
	if (selStart(tPtr) == selEnd(tPtr))
		return NULL;
	s = modelText(tPtr, selStart(tPtr), selEnd(tPtr), True);
	data = WMCreateDataWithBytes(s, (unsigned)strlen(s));
	wfree(s);
	return data;
}

static void lostSelection(WMView *view, WMSelectionType sel, void *cdata)
{
	Text *tPtr = cdata;

	(void)view;
	(void)sel;
	if (selStart(tPtr) != selEnd(tPtr)) {
		tPtr->selAnchor = tPtr->insert;
		W_InvalidateView(tPtr->docView);
	}
}

static WMSelectionProcs selectionProcs = { convertSelection, lostSelection, NULL };

static void ownPrimary(Text *tPtr)
{
	if (selStart(tPtr) != selEnd(tPtr))
		WMCreateSelectionHandler(tPtr->view, WMSelectionPrimary, &selectionProcs, tPtr);
}

static Bool deleteSelection(Text *tPtr)
{
	int a = selStart(tPtr), b = selEnd(tPtr);

	if (a == b)
		return False;
	deleteRange(tPtr, a, b);
	tPtr->insert = tPtr->selAnchor = a;
	return True;
}

static void insertAtCursor(Text *tPtr, const char *s)
{
	deleteSelection(tPtr);
	insertText(tPtr, tPtr->insert, s);
	tPtr->insert += (int)strlen(s);
	tPtr->selAnchor = tPtr->insert;
	normalize(tPtr);
}

static void pasteDone(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	Text *tPtr = cdata;
	char *s;

	(void)view;
	(void)sel;
	(void)mime;
	tPtr->flags.waitingSelection = 0;
	if (data == NULL || !tPtr->flags.editable)
		return;
	s = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	insertAtCursor(tPtr, s);
	wfree(s);
	contentChanged(tPtr);
}

static void paste(Text *tPtr, WMSelectionType sel)
{
	if (tPtr->flags.waitingSelection)
		return;
	tPtr->flags.waitingSelection = 1;
	WMRequestSelection(tPtr->view, sel, "text/plain;charset=utf-8", pasteDone, tPtr);
}

static void copySelection(Text *tPtr)
{
	char *s;

	if (selStart(tPtr) == selEnd(tPtr))
		return;
	s = modelText(tPtr, selStart(tPtr), selEnd(tPtr), True);
	WMSetSelectionText(tPtr->view, WMSelectionClipboard, s);
	wfree(s);
}

/* ------------------------------------------------------------------ */
/* Keyboard and mouse                                                 */
/* ------------------------------------------------------------------ */

/* the characters as a reader sees them (grapheme clusters), each block's text apart: a change
 * of font or color is a boundary */
static int prevPos(Text *tPtr, int pos)
{
	int bi, off;
	TextBlock *tb, *pb;

	if (pos <= 0)
		return 0;
	locate(tPtr, pos, &bi, &off);
	tb = blockAt(tPtr, bi);
	if (off > 0)
		return tb->graphic ? pos - off : pos - wutf8_prev_grapheme(tb->text, (size_t)off);
	if (tb->first || bi == 0)
		return pos - 1;	/* the paragraph break */
	pb = blockAt(tPtr, bi - 1);
	if (pb->graphic)
		return pos - OBJECT_LEN;
	return pb->used > 0 ? pos - wutf8_prev_grapheme(pb->text, (size_t)pb->used) : pos - 1;
}

static int nextPos(Text *tPtr, int pos)
{
	int bi, off, total = modelLength(tPtr);
	TextBlock *tb, *nb;

	if (pos >= total)
		return total;
	locate(tPtr, pos, &bi, &off);
	tb = blockAt(tPtr, bi);
	if (off < blockLen(tb))
		return tb->graphic ? pos + OBJECT_LEN - off :
			pos + wutf8_next_grapheme(tb->text + off, (size_t)(tb->used - off));
	if (bi + 1 >= nBlocks(tPtr))
		return total;
	nb = blockAt(tPtr, bi + 1);
	if (nb->first)
		return pos + 1;	/* the paragraph break */
	if (nb->graphic)
		return pos + OBJECT_LEN;
	return nb->used > 0 ? pos + wutf8_next_grapheme(nb->text, (size_t)nb->used) : pos + 1;
}

static Bool isWordChar(Text *tPtr, int pos)
{
	char *s = modelText(tPtr, pos, pos + 1, False);
	Bool r = s[0] && (isalnum((unsigned char)s[0]) || (unsigned char)s[0] >= 0x80 || s[0] == '_');

	wfree(s);
	return r;
}

static int wordBoundary(Text *tPtr, int pos, int dir)
{
	int total = modelLength(tPtr);

	if (dir > 0) {
		while (pos < total && !isWordChar(tPtr, pos))
			pos = nextPos(tPtr, pos);
		while (pos < total && isWordChar(tPtr, pos))
			pos = nextPos(tPtr, pos);
	} else {
		while (pos > 0 && !isWordChar(tPtr, prevPos(tPtr, pos)))
			pos = prevPos(tPtr, pos);
		while (pos > 0 && isWordChar(tPtr, prevPos(tPtr, pos)))
			pos = prevPos(tPtr, pos);
	}
	return pos;
}

static void moveTo(Text *tPtr, int pos, Bool extend, Bool keepGoal)
{
	pos = W_CLAMP(pos, 0, modelLength(tPtr));
	tPtr->insert = pos;
	if (!extend)
		tPtr->selAnchor = pos;
	else
		ownPrimary(tPtr);
	if (!keepGoal) {
		int x, y, h;

		positionToPoint(tPtr, pos, &x, &y, &h);
		tPtr->goalX = x;
	}
	scrollToInsertion(tPtr);
	syncRuler(tPtr);
	restartBlink(tPtr);
}

static void moveVertically(Text *tPtr, int lines, Bool extend)
{
	int li = lineOfPosition(tPtr, tPtr->insert) + lines;
	Line *l;

	li = W_CLAMP(li, 0, tPtr->nLines - 1);
	l = &tPtr->lines[li];
	moveTo(tPtr, pointToPosition(tPtr, tPtr->goalX, l->y + l->height / 2), extend, True);
}

static void handleKey(Text *tPtr, WMEvent *ev)
{
	Bool ctrl = (ev->state & ControlMask) != 0, shift = (ev->state & ShiftMask) != 0;
	int page = WMAX(1, (int)tPtr->docView->size.height / (int)WMFontHeight(tPtr->dFont) - 1);
	int li;

	switch (ev->keysym) {
	case WK_Left:
	case WK_KP_Left:
		if (!shift && selStart(tPtr) != selEnd(tPtr))
			moveTo(tPtr, selStart(tPtr), False, False);
		else
			moveTo(tPtr, ctrl ? wordBoundary(tPtr, tPtr->insert, -1) : prevPos(tPtr, tPtr->insert),
			       shift, False);
		return;
	case WK_Right:
	case WK_KP_Right:
		if (!shift && selStart(tPtr) != selEnd(tPtr))
			moveTo(tPtr, selEnd(tPtr), False, False);
		else
			moveTo(tPtr, ctrl ? wordBoundary(tPtr, tPtr->insert, 1) : nextPos(tPtr, tPtr->insert),
			       shift, False);
		return;
	case WK_Up:
	case WK_KP_Up:
		moveVertically(tPtr, -1, shift);
		return;
	case WK_Down:
	case WK_KP_Down:
		moveVertically(tPtr, 1, shift);
		return;
	case WK_Page_Up:
	case WK_KP_Page_Up:
		moveVertically(tPtr, -page, shift);
		return;
	case WK_Page_Down:
	case WK_KP_Page_Down:
		moveVertically(tPtr, page, shift);
		return;
	case WK_Home:
	case WK_KP_Home:
		li = lineOfPosition(tPtr, tPtr->insert);
		moveTo(tPtr, ctrl || li < 0 ? 0 : tPtr->lines[li].startPos, shift, False);
		return;
	case WK_End:
	case WK_KP_End:
		li = lineOfPosition(tPtr, tPtr->insert);
		moveTo(tPtr, ctrl || li < 0 ? modelLength(tPtr) : tPtr->lines[li].endPos, shift, False);
		return;
	default:
		break;
	}

	/* the clipboard's other keys: Ctrl+Insert copies, Shift+Insert pastes, Shift+Delete cuts */
	if (ev->keysym == WK_Insert && ctrl != shift) {
		if (ctrl)
			copySelection(tPtr);
		else if (tPtr->flags.editable)
			paste(tPtr, WMSelectionClipboard);
		return;
	}
	if ((ev->keysym == WK_Delete || ev->keysym == WK_KP_Delete) && shift && !ctrl && tPtr->flags.editable &&
	    selStart(tPtr) != selEnd(tPtr)) {
		copySelection(tPtr);
		deleteSelection(tPtr);
		contentChanged(tPtr);
		return;
	}

	if (ctrl) {
		switch (ev->keysym) {
		case 'a':
		case 'A':
			tPtr->selAnchor = 0;
			tPtr->insert = modelLength(tPtr);
			ownPrimary(tPtr);
			W_InvalidateView(tPtr->docView);
			return;
		case 'c':
		case 'C':
			copySelection(tPtr);
			return;
		case 'x':
		case 'X':
			if (tPtr->flags.editable && selStart(tPtr) != selEnd(tPtr)) {
				copySelection(tPtr);
				deleteSelection(tPtr);
				contentChanged(tPtr);
			}
			return;
		case 'v':
		case 'V':
			if (tPtr->flags.editable)
				paste(tPtr, WMSelectionClipboard);
			return;
		default:
			WMRelayToNextResponder(tPtr->view, ev);
			return;
		}
	}

	if (!tPtr->flags.editable) {
		WMRelayToNextResponder(tPtr->view, ev);
		return;
	}

	switch (ev->keysym) {
	case WK_BackSpace:
		if (!deleteSelection(tPtr)) {
			int p = prevPos(tPtr, tPtr->insert);

			if (p == tPtr->insert)
				return;
			deleteRange(tPtr, p, tPtr->insert);
			tPtr->insert = tPtr->selAnchor = p;
		}
		contentChanged(tPtr);
		return;
	case WK_Delete:
	case WK_KP_Delete:
		if (!deleteSelection(tPtr)) {
			int n = nextPos(tPtr, tPtr->insert);

			if (n == tPtr->insert)
				return;
			deleteRange(tPtr, tPtr->insert, n);
		}
		contentChanged(tPtr);
		return;
	case WK_Return:
	case WK_KP_Enter:
		if (tPtr->flags.ignoresNewline) {
			notify(tPtr, WMTextDidEndEditingNotification, WMReturnTextMovement);
			WMRelayToNextResponder(tPtr->view, ev);
			return;
		}
		insertAtCursor(tPtr, "\n");
		contentChanged(tPtr);
		syncRuler(tPtr);
		return;
	case WK_Tab:
		insertAtCursor(tPtr, "\t");
		contentChanged(tPtr);
		return;
	case WK_ISO_Left_Tab:
		W_FocusNext(tPtr->view, True);
		return;
	case WK_Escape:
		notify(tPtr, WMTextDidEndEditingNotification, WMEscapeTextMovement);
		WMRelayToNextResponder(tPtr->view, ev);
		return;
	default:
		break;
	}
	if (ev->text[0] && (unsigned char)ev->text[0] >= 0x20 && ev->text[0] != 0x7f &&
	    !(ev->state & Mod1Mask)) {
		insertAtCursor(tPtr, ev->text);
		contentChanged(tPtr);
		return;
	}
	WMRelayToNextResponder(tPtr->view, ev);
}

static void handleDocEvents(WMEvent *ev, void *data)
{
	Text *tPtr = data;
	int pos;

	switch (ev->type) {
	case ButtonPress:
		if (ev->button == Button4 || ev->button == Button5) {
			int step = (int)WMFontHeight(tPtr->dFont) * W_WHEEL_LINES;

			setVPos(tPtr, tPtr->vpos + (ev->button == Button4 ? -step : step));
			break;
		}
		if (tPtr->delegate && tPtr->delegate->shouldBeginEditing && !tPtr->flags.focused &&
		    !tPtr->delegate->shouldBeginEditing(tPtr->delegate, tPtr))
			break;
		W_SetFocusOfTopLevel(W_TopLevelOfView(tPtr->view), tPtr->view);
		pos = pointToPosition(tPtr, ev->x + tPtr->hpos, ev->y + tPtr->vpos);
		if (ev->button == Button2) {
			if (tPtr->flags.editable) {
				moveTo(tPtr, pos, False, False);
				paste(tPtr, WMSelectionPrimary);
			}
			break;
		}
		if (ev->button != Button1)
			break;
		if (WMIsDoubleClick(ev)) {
			tPtr->selAnchor = wordBoundary(tPtr, nextPos(tPtr, pos), -1);
			tPtr->insert = wordBoundary(tPtr, pos, 1);
			ownPrimary(tPtr);
			W_InvalidateView(tPtr->docView);
			break;
		}
		moveTo(tPtr, pos, (ev->state & ShiftMask) != 0, False);
		tPtr->flags.dragging = 1;
		break;
	case MotionNotify:
		if (tPtr->flags.dragging) {
			if (ev->y < 0)
				setVPos(tPtr, tPtr->vpos - (int)WMFontHeight(tPtr->dFont));
			else if (ev->y > (int)tPtr->docView->size.height)
				setVPos(tPtr, tPtr->vpos + (int)WMFontHeight(tPtr->dFont));
			pos = pointToPosition(tPtr, ev->x + tPtr->hpos, ev->y + tPtr->vpos);
			if (pos != tPtr->insert) {
				tPtr->insert = pos;
				W_InvalidateView(tPtr->docView);
			}
		}
		break;
	case ButtonRelease:
		if (tPtr->flags.dragging) {
			tPtr->flags.dragging = 0;
			ownPrimary(tPtr);
			syncRuler(tPtr);
		}
		break;
	}
}

static void handleTextEvents(WMEvent *ev, void *data)
{
	Text *tPtr = data;

	switch (ev->type) {
	case KeyPress:
		handleKey(tPtr, ev);
		break;
	case FocusIn:
		if (!tPtr->flags.focused) {
			tPtr->flags.focused = 1;
			restartBlink(tPtr);
			notify(tPtr, WMTextDidBeginEditingNotification, 0);
		}
		break;
	case FocusOut:
		if (tPtr->flags.focused) {
			tPtr->flags.focused = 0;
			stopBlink(tPtr);
			W_InvalidateView(tPtr->docView);
			notify(tPtr, WMTextDidEndEditingNotification, WMIllegalTextMovement);
		}
		break;
	case ButtonPress:
		if (ev->button == Button4 || ev->button == Button5)
			setVPos(tPtr, tPtr->vpos + (ev->button == Button4 ? -1 : 1) *
				(int)WMFontHeight(tPtr->dFont) * W_WHEEL_LINES);
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Geometry of the widget                                             */
/* ------------------------------------------------------------------ */

static void layoutWidget(Text *tPtr)
{
	int x = 0, y = 0, w = (int)tPtr->view->size.width, h = (int)tPtr->view->size.height;
	int oldH = (int)tPtr->docView->size.height, caretY = -1, cx, cy, ch;

	/* a caret in sight stays where it was in the view, by proportion (a zoom changes the height) */
	if (tPtr->nLines > 0 && !tPtr->flags.frozen) {
		positionToPoint(tPtr, tPtr->insert, &cx, &cy, &ch);
		if (cy + ch > tPtr->vpos && cy < tPtr->vpos + oldH)
			caretY = cy - tPtr->vpos;
	}

	if (tPtr->relief != WRFlat) {
		x = y = TEXT_EDGE;
		w -= 2 * TEXT_EDGE;
		h -= 2 * TEXT_EDGE;
	}
	if (tPtr->ruler) {
		if (tPtr->flags.rulerShown) {
			WMMoveWidget(tPtr->ruler, x, y);
			WMResizeWidget(tPtr->ruler, (unsigned)WMAX(1, w), W_RULER_HEIGHT);
			WMMapWidget(tPtr->ruler);
			y += W_RULER_HEIGHT;
			h -= W_RULER_HEIGHT;
		} else {
			WMUnmapWidget(tPtr->ruler);
		}
	}
	if (tPtr->flags.scrollersOverlay) {
		/* over the text, at its side and bottom, shown under the pointer: the text keeps its room */
		int t = OVERLAY_WIDTH;

		if (tPtr->vScroller) {
			WMMoveWidget(tPtr->vScroller, tPtr->flags.scrollersLeft ? x : x + w - t, y);
			WMResizeWidget(tPtr->vScroller, (unsigned)t, (unsigned)WMAX(1, h - (tPtr->hScroller ? t : 0)));
		}
		if (tPtr->hScroller) {
			WMMoveWidget(tPtr->hScroller, tPtr->flags.scrollersLeft && tPtr->vScroller ? x + t : x, y + h - t);
			WMResizeWidget(tPtr->hScroller, (unsigned)WMAX(1, w - (tPtr->vScroller ? t : 0)), (unsigned)t);
		}
	} else {
		if (tPtr->vScroller) {
			WMMoveWidget(tPtr->vScroller, tPtr->flags.scrollersLeft ? x : x + w - SCROLLER_WIDTH, y);
			WMResizeWidget(tPtr->vScroller, SCROLLER_WIDTH,
				       (unsigned)WMAX(1, h - (tPtr->hScroller ? SCROLLER_WIDTH + 1 : 0)));
			if (tPtr->flags.scrollersLeft)
				x += SCROLLER_WIDTH + 1;
			w -= SCROLLER_WIDTH + 1;
		}
		if (tPtr->hScroller) {
			WMMoveWidget(tPtr->hScroller, x, y + h - SCROLLER_WIDTH);
			WMResizeWidget(tPtr->hScroller, (unsigned)WMAX(1, w), SCROLLER_WIDTH);
			h -= SCROLLER_WIDTH + 1;
		}
	}
	W_MoveView(tPtr->docView, x, y);
	W_ResizeView(tPtr->docView, (unsigned)WMAX(1, w), (unsigned)WMAX(1, h));
	/* the scrollers over the text it was just placed under */
	if (tPtr->flags.scrollersOverlay && tPtr->vScroller)
		W_RaiseView(WMWidgetView(tPtr->vScroller));
	if (tPtr->flags.scrollersOverlay && tPtr->hScroller)
		W_RaiseView(WMWidgetView(tPtr->hScroller));
	relayout(tPtr);
	if (caretY >= 0 && (int)tPtr->docView->size.height != oldH) {
		positionToPoint(tPtr, tPtr->insert, &cx, &cy, &ch);
		setVPos(tPtr, cy - (int)((long)caretY * (int)tPtr->docView->size.height / WMAX(1, oldH)));
		scrollToInsertion(tPtr);
	}
	syncRuler(tPtr);
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	layoutWidget(view->self);
}

static W_ViewDelegate textDelegate = { NULL, NULL, didResize, NULL, NULL };

/* the scrollers where and as the system shows them (ScrollerPosition, ScrollerVisibility) */
static void followSystemScrollers(Text *tPtr)
{
	WMScreen *scr = tPtr->view->screen;

	tPtr->flags.scrollersOverlay = W_SCROLLERS_OVERLAY(scr);
	tPtr->flags.scrollersLeft = W_SCROLLERS_LEFT(scr);
	if (tPtr->vScroller)
		W_SetScrollerShown(tPtr->vScroller, tPtr->flags.scrollersOverlay, OVERLAY_WIDTH);
	if (tPtr->hScroller)
		W_SetScrollerShown(tPtr->hScroller, tPtr->flags.scrollersOverlay, OVERLAY_WIDTH);
	layoutWidget(tPtr);
}

static void scrollersChanged(void *observer, WMNotification *n)
{
	(void)n;
	followSystemScrollers(observer);
}

static void scrollerAction(WMWidget *w, void *data)
{
	Text *tPtr = data;
	Bool vertical = w == tPtr->vScroller;
	int line = (int)WMFontHeight(tPtr->dFont);
	int page = vertical ? (int)tPtr->docView->size.height : (int)tPtr->docView->size.width;
	int pos = vertical ? tPtr->vpos : tPtr->hpos;
	int max = vertical ? tPtr->docHeight - (int)tPtr->docView->size.height :
		tPtr->docWidth - (int)tPtr->docView->size.width;

	switch (WMGetScrollerHitPart(w)) {
	case WSDecrementLine:
		pos -= line;
		break;
	case WSIncrementLine:
		pos += line;
		break;
	case WSDecrementPage:
		pos -= page - line;
		break;
	case WSIncrementPage:
		pos += page - line;
		break;
	case WSDecrementWheel:
		pos -= W_WHEEL_LINES * line;
		break;
	case WSIncrementWheel:
		pos += W_WHEEL_LINES * line;
		break;
	case WSKnob:
		pos = (int)(WMGetScrollerValue(w) * (float)WMAX(0, max));
		break;
	default:
		return;
	}
	if (vertical) {
		setVPos(tPtr, pos);
	} else {
		tPtr->hpos = W_CLAMP(pos, 0, WMAX(0, max));
		placeWidgets(tPtr);
		updateScrollers(tPtr);
		syncRuler(tPtr);
		W_InvalidateView(tPtr->docView);
	}
}

/* margins moved on the ruler apply to the paragraphs of the selection */
static void applyRuler(Text *tPtr, WMRuler *ruler)
{
	WMRulerMargins *m = WMGetRulerMargins(ruler);
	int a, b, off, i, shift = rulerShift(tPtr);
	WMArray *tabs = shiftedTabs(m->tabs, -shift);

	m->right = m->right >= rulerRightEdge(tPtr) - 1 ? 0 : m->right - shift;
	m->left -= shift;
	m->first -= shift;
	m->body -= shift;
	if (m->tabs)
		WMFreeArray(m->tabs);
	m->tabs = tabs;

	locate(tPtr, selStart(tPtr), &a, &off);
	locate(tPtr, selEnd(tPtr), &b, &off);
	while (a > 0 && !blockAt(tPtr, a)->first)
		a--;
	for (i = a; i <= b && i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);

		if (tb->first) {
			WMFreeRulerMargins(tb->margins);
			tb->margins = copyMargins(m);
		}
	}
	WMFreeRulerMargins(m);
	relayout(tPtr);
}

static void rulerMoved(WMWidget *w, void *data)
{
	applyRuler(data, w);
}

static void rulerReleased(WMWidget *w, void *data)
{
	applyRuler(data, w);
	notify(data, WMTextDidChangeNotification, 0);
}

static void handleEvents(WMEvent *ev, void *data)
{
	Text *tPtr = data;

	if (ev->type == DestroyNotify) {
		int i;

		stopBlink(tPtr);
		WMRemoveNotificationObserver(tPtr);
		for (i = 0; i < nBlocks(tPtr); i++)
			freeBlock(blockAt(tPtr, i));
		WMFreeArray(tPtr->blocks);
		wfree(tPtr->lines);
		wfree(tPtr->frags);
		WMReleaseFont(tPtr->dFont);
		WMReleaseColor(tPtr->dColor);
		WMReleaseColor(tPtr->selColor);
		if (tPtr->dMargins.tabs)
			WMFreeArray(tPtr->dMargins.tabs);
		wfree(tPtr);
	}
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

WMText *WMCreateTextForDocumentType(WMWidget *parent, WMAction *parser, WMAction *writer)
{
	Text *tPtr = wmalloc(sizeof(Text));
	WMScreen *scr = W_VIEW(parent)->screen;

	tPtr->widgetClass = WC_Text;
	tPtr->view = W_CreateView(W_VIEW(parent));
	tPtr->view->self = tPtr;
	tPtr->view->measure = &measureProcs;
	tPtr->view->delegate = &textDelegate;
	tPtr->view->flags.acceptsFocus = 1;
	tPtr->view->flags.handlesTab = 1;
	tPtr->docView = W_CreateView(tPtr->view);
	tPtr->docView->cursor = WCText;
	W_SetViewBackgroundColor(tPtr->docView, scr->base);
	W_SetViewBackgroundColor(tPtr->view, scr->base);
	tPtr->docView->flags.mapped = 1;
	tPtr->parser = parser;
	tPtr->writer = writer;
	tPtr->dFont = WMRetainFont(scr->normalFont);
	tPtr->dColor = WMRetainColor(scr->text);
	tPtr->selColor = WMCreateRGBColor(scr, 0xb4b4, 0xc8c8, 0xe6e6, True);
	tPtr->dMargins.left = RULER_OFFSET;
	tPtr->dMargins.first = RULER_OFFSET;
	tPtr->dMargins.body = RULER_OFFSET;
	tPtr->dMargins.right = 0;
	tPtr->relief = WRSunken;
	tPtr->alignment = WALeft;
	tPtr->flags.editable = 1;
	tPtr->blocks = WMCreateArray(16);
	normalize(tPtr);

	WMSetViewPaintProc(tPtr->view, paintText, tPtr);
	W_SetViewOverPaintProc(tPtr->view, overPaintText);
	WMSetViewPaintProc(tPtr->docView, paintDocument, tPtr);
	WMCreateEventHandler(tPtr->view, StructureNotifyMask, handleEvents, tPtr);
	WMCreateEventHandler(tPtr->view, KeyPressMask | FocusChangeMask | ButtonPressMask,
			     handleTextEvents, tPtr);
	tPtr->docView->flags.handlesWheel = 1;
	tPtr->docView->scrollBy = touchScroll;
	tPtr->docView->scrollData = tPtr;
	WMCreateEventHandler(tPtr->docView, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask,
			     handleDocEvents, tPtr);
	tPtr->flags.scrollersOverlay = W_SCROLLERS_OVERLAY(scr);
	tPtr->flags.scrollersLeft = W_SCROLLERS_LEFT(scr);
	WMAddNotificationObserver(scrollersChanged, tPtr, WMScrollerDefaultsDidChangeNotification, scr);
	W_ResizeView(tPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	return tPtr;
}

static WMSize preferredSize(WMWidget *w)
{
	Text *tPtr = (Text *)w;
	WMFont *font = tPtr->dFont ? tPtr->dFont : tPtr->view->screen->normalFont;
	int edge = tPtr->relief == WRFlat ? 0 : 2 * TEXT_EDGE;
	WMSize size;

	size.width = (unsigned)(WMLettersWidth(font, WMWrapMeasureLetters) + edge +
				(tPtr->vScroller ? SCROLLER_WIDTH + 1 : 0));
	size.height = (unsigned)(WMTextVisibleLines * (int)WMFontHeight(font) + edge +
				 (tPtr->hScroller ? SCROLLER_WIDTH + 1 : 0) +
				 (tPtr->flags.rulerShown ? W_RULER_HEIGHT : 0));
	return size;
}

void WMSetTextDelegate(WMText *tPtr, WMTextDelegate *delegate)
{
	tPtr->delegate = delegate;
}

void WMFreezeText(WMText *tPtr)
{
	tPtr->flags.frozen = 1;
}

void WMThawText(WMText *tPtr)
{
	tPtr->flags.frozen = 0;
	relayout(tPtr);
}

int WMScrollText(WMText *tPtr, int amount)
{
	int old = tPtr->vpos;

	setVPos(tPtr, tPtr->vpos + amount);
	return tPtr->vpos != old;
}

int WMPageText(WMText *tPtr, Bool direction)
{
	int page = (int)tPtr->docView->size.height;

	return WMScrollText(tPtr, direction ? page : -page);
}

void WMSetTextHasHorizontalScroller(WMText *tPtr, Bool shouldhave)
{
	if (shouldhave && !tPtr->hScroller) {
		tPtr->hScroller = WMCreateScroller(tPtr);
		WMResizeWidget(tPtr->hScroller, DEFAULT_WIDTH, SCROLLER_WIDTH);
		WMSetScrollerArrowsPosition(tPtr->hScroller, WSAMaxEnd);
		WMSetScrollerAction(tPtr->hScroller, scrollerAction, tPtr);
		W_SetScrollerShown(tPtr->hScroller, tPtr->flags.scrollersOverlay, OVERLAY_WIDTH);
		WMMapWidget(tPtr->hScroller);
	} else if (!shouldhave && tPtr->hScroller) {
		WMDestroyWidget(tPtr->hScroller);
		tPtr->hScroller = NULL;
		tPtr->hpos = 0;
	}
	layoutWidget(tPtr);
}

void WMSetTextHasVerticalScroller(WMText *tPtr, Bool shouldhave)
{
	if (shouldhave && !tPtr->vScroller) {
		tPtr->vScroller = WMCreateScroller(tPtr);
		WMSetScrollerArrowsPosition(tPtr->vScroller, WSAMaxEnd);
		WMSetScrollerAction(tPtr->vScroller, scrollerAction, tPtr);
		W_SetScrollerShown(tPtr->vScroller, tPtr->flags.scrollersOverlay, OVERLAY_WIDTH);
		WMMapWidget(tPtr->vScroller);
	} else if (!shouldhave && tPtr->vScroller) {
		WMDestroyWidget(tPtr->vScroller);
		tPtr->vScroller = NULL;
	}
	layoutWidget(tPtr);
}

void WMSetTextHasRuler(WMText *tPtr, Bool shouldhave)
{
	if (shouldhave && !tPtr->ruler) {
		tPtr->ruler = WMCreateRuler(tPtr);
		WMSetRulerReleaseAction(tPtr->ruler, rulerReleased, tPtr);
		WMSetRulerMoveAction(tPtr->ruler, rulerMoved, tPtr);
		syncRuler(tPtr);
	} else if (!shouldhave && tPtr->ruler) {
		WMDestroyWidget(tPtr->ruler);
		tPtr->ruler = NULL;
		tPtr->flags.rulerShown = 0;
	}
	tPtr->flags.hasRuler = shouldhave ? 1 : 0;
	layoutWidget(tPtr);
}

void WMShowTextRuler(WMText *tPtr, Bool show)
{
	if (show && !tPtr->ruler)
		WMSetTextHasRuler(tPtr, True);
	tPtr->flags.rulerShown = show && tPtr->ruler ? 1 : 0;
	layoutWidget(tPtr);
}

int WMGetTextRulerShown(WMText *tPtr)
{
	return tPtr->flags.rulerShown;
}

void WMSetTextEditable(WMText *tPtr, Bool editable)
{
	tPtr->flags.editable = editable ? 1 : 0;
	if (!editable)
		stopBlink(tPtr);
	W_InvalidateView(tPtr->docView);
}

int WMGetTextEditable(WMText *tPtr)
{
	return tPtr->flags.editable;
}

void WMSetTextUsesMonoFont(WMText *tPtr, Bool mono)
{
	WMScreen *scr = tPtr->view->screen;
	int i;

	tPtr->flags.monoFont = mono ? 1 : 0;
	for (i = -1; i < nBlocks(tPtr); i++) {
		WMFont **slot = i < 0 ? &tPtr->dFont : &blockAt(tPtr, i)->font;
		WMFont *old = *slot, *nf;

		nf = mono ? WMMonospaceFontOfSize(scr, WMFontPixelSize(old)) :
			WMSystemFontOfSize(scr, WMFontPixelSize(old));
		*slot = nf;
		WMReleaseFont(old);
	}
	normalize(tPtr);
	relayout(tPtr);
}

int WMGetTextUsesMonoFont(WMText *tPtr)
{
	return tPtr->flags.monoFont;
}

void WMSetTextIndentNewLines(WMText *tPtr, Bool indent)
{
	tPtr->flags.indentNewLine = indent ? 1 : 0;
}

void WMSetTextIgnoresNewline(WMText *tPtr, Bool ignore)
{
	tPtr->flags.ignoresNewline = ignore ? 1 : 0;
}

int WMGetTextIgnoresNewline(WMText *tPtr)
{
	return tPtr->flags.ignoresNewline;
}

void WMSetTextDefaultFont(WMText *tPtr, WMFont *font)
{
	if (font == NULL)
		return;
	WMRetainFont(font);
	WMReleaseFont(tPtr->dFont);
	tPtr->dFont = font;
	relayout(tPtr);
}

WMFont *WMGetTextDefaultFont(WMText *tPtr)
{
	return tPtr->dFont;
}

void WMSetTextDefaultColor(WMText *tPtr, WMColor *color)
{
	if (color == NULL)
		return;
	WMRetainColor(color);
	WMReleaseColor(tPtr->dColor);
	tPtr->dColor = color;
}

WMColor *WMGetTextDefaultColor(WMText *tPtr)
{
	return tPtr->dColor;
}

void WMSetTextRelief(WMText *tPtr, WMReliefType relief)
{
	tPtr->relief = relief;
	layoutWidget(tPtr);
	W_InvalidateView(tPtr->view);
}

void WMSetTextForegroundColor(WMText *tPtr, WMColor *color)
{
	int i;

	WMSetTextDefaultColor(tPtr, color);
	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);

		WMRetainColor(color);
		WMReleaseColor(tb->color);
		tb->color = color;
	}
	normalize(tPtr);
	relayout(tPtr);
}

void WMSetTextBackgroundColor(WMText *tPtr, WMColor *color)
{
	W_SetViewBackgroundColor(tPtr->docView, color);
	W_SetViewBackgroundColor(tPtr->view, color);
}

void WMSetTextBackgroundPixmap(WMText *tPtr, WMPixmap *pixmap)
{
	W_SetViewBackgroundPixmap(tPtr->docView, pixmap);
}

/*
 * Streams are added as new blocks in the default font and color, one
 * paragraph per line, at block index `index`. Returns the number of
 * blocks added.
 */
static int addStreamBlocks(Text *tPtr, int index, const char *text)
{
	int added = 0;

	for (;;) {
		const char *nl = strchr(text, '\n');
		int len = nl ? (int)(nl - text) : (int)strlen(text);
		TextBlock *tb = newTextBlock(tPtr, text, len, NULL, NULL);

		tb->owner = tPtr;
		tb->first = 1;
		tb->margins = copyMargins(&tPtr->dMargins);
		WMInsertInArray(tPtr->blocks, index + added, tb);
		added++;
		if (!nl)
			break;
		text = nl + 1;
	}
	return added;
}

/* true when the document is the single empty placeholder paragraph */
static Bool isEmptyDocument(Text *tPtr)
{
	return nBlocks(tPtr) == 1 && !blockAt(tPtr, 0)->graphic && blockAt(tPtr, 0)->used == 0;
}

void WMPrependTextStream(WMText *tPtr, const char *text)
{
	if (text == NULL) {
		WMAppendTextStream(tPtr, NULL);
		return;
	}
	if (tPtr->parser) {
		tPtr->parser(tPtr, (void *)text);
	} else {
		int added;

		/* the paragraph break before the old text already exists */
		if (!isEmptyDocument(tPtr) && *text && text[strlen(text) - 1] == '\n') {
			char *copy = wstrndup(text, strlen(text) - 1);

			added = addStreamBlocks(tPtr, 0, copy);
			wfree(copy);
		} else {
			if (isEmptyDocument(tPtr)) {
				freeBlock(blockAt(tPtr, 0));
				WMEmptyArray(tPtr->blocks);
			}
			added = addStreamBlocks(tPtr, 0, text);
		}
		normalize(tPtr);
		tPtr->insert = tPtr->selAnchor = blockStart(tPtr, WMIN(added, nBlocks(tPtr) - 1));
		if (added >= nBlocks(tPtr))
			tPtr->insert = tPtr->selAnchor = modelLength(tPtr);
	}
	relayout(tPtr);
}

void WMAppendTextStream(WMText *tPtr, const char *text)
{
	if (text == NULL) {
		int i;

		/* clears the document */
		for (i = 0; i < nBlocks(tPtr); i++) {
			TextBlock *tb = blockAt(tPtr, i);

			if (tb->widgetView)
				W_UnmapView(tb->widgetView);
			freeBlock(tb);
		}
		WMEmptyArray(tPtr->blocks);
		normalize(tPtr);
		tPtr->insert = tPtr->selAnchor = 0;
		tPtr->vpos = tPtr->hpos = 0;
		relayout(tPtr);
		return;
	}
	if (tPtr->parser) {
		tPtr->parser(tPtr, (void *)text);
	} else {
		/* appended text starts a new paragraph */
		if (isEmptyDocument(tPtr)) {
			freeBlock(blockAt(tPtr, 0));
			WMEmptyArray(tPtr->blocks);
		}
		addStreamBlocks(tPtr, nBlocks(tPtr), text);
		normalize(tPtr);
		tPtr->insert = tPtr->selAnchor = modelLength(tPtr);
	}
	relayout(tPtr);
}

char *WMGetTextStream(WMText *tPtr)
{
	return modelText(tPtr, 0, modelLength(tPtr), True);
}

char *WMGetTextSelectedStream(WMText *tPtr)
{
	return modelText(tPtr, selStart(tPtr), selEnd(tPtr), True);
}

static WMArray *objectsIn(Text *tPtr, int a, int b)
{
	WMArray *objs = WMCreateArray(4);
	int i;

	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);
		int s = blockStart(tPtr, i);

		if (tb->graphic && s + OBJECT_LEN > a && s < b)
			WMAddToArray(objs, tb);
	}
	return objs;
}

WMArray *WMGetTextObjects(WMText *tPtr)
{
	return objectsIn(tPtr, 0, modelLength(tPtr));
}

WMArray *WMGetTextSelectedObjects(WMText *tPtr)
{
	return objectsIn(tPtr, selStart(tPtr), selEnd(tPtr));
}

void WMSetTextSelectionColor(WMText *tPtr, WMColor *color)
{
	int a = selStart(tPtr), b = selEnd(tPtr), i, start;

	if (a == b || color == NULL)
		return;
	/* split at the selection edges, then recolor whole blocks inside */
	{
		int bi, off;

		locate(tPtr, b, &bi, &off);
		if (off > 0 && off < blockLen(blockAt(tPtr, bi)))
			splitBlock(tPtr, bi, off);
		locate(tPtr, a, &bi, &off);
		if (off > 0 && off < blockLen(blockAt(tPtr, bi)))
			splitBlock(tPtr, bi, off);
	}
	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);

		start = blockStart(tPtr, i);
		if (!tb->graphic && start >= a && start + tb->used <= b && tb->used > 0) {
			WMRetainColor(color);
			WMReleaseColor(tb->color);
			tb->color = color;
		}
	}
	normalize(tPtr);
	relayout(tPtr);
}

static TextBlock *selectionStyle(Text *tPtr)
{
	int bi, off;

	locate(tPtr, selStart(tPtr), &bi, &off);
	if (off >= blockLen(blockAt(tPtr, bi)) && bi + 1 < nBlocks(tPtr) && selStart(tPtr) != selEnd(tPtr))
		bi++;
	return styleAt(tPtr, bi);
}

WMColor *WMGetTextSelectionColor(WMText *tPtr)
{
	TextBlock *tb = selectionStyle(tPtr);

	return tb ? tb->color : tPtr->dColor;
}

static void applyToSelection(Text *tPtr, WMFont *font, int underline)
{
	int a = selStart(tPtr), b = selEnd(tPtr), i;

	if (a == b)
		return;
	{
		int bi, off;

		locate(tPtr, b, &bi, &off);
		if (off > 0 && off < blockLen(blockAt(tPtr, bi)))
			splitBlock(tPtr, bi, off);
		locate(tPtr, a, &bi, &off);
		if (off > 0 && off < blockLen(blockAt(tPtr, bi)))
			splitBlock(tPtr, bi, off);
	}
	for (i = 0; i < nBlocks(tPtr); i++) {
		TextBlock *tb = blockAt(tPtr, i);
		int start = blockStart(tPtr, i);

		if (tb->graphic || tb->used == 0 || start < a || start + tb->used > b)
			continue;
		if (font) {
			WMRetainFont(font);
			WMReleaseFont(tb->font);
			tb->font = font;
		}
		if (underline >= 0)
			tb->underlined = underline ? 1 : 0;
	}
	normalize(tPtr);
	relayout(tPtr);
	notify(tPtr, WMTextDidChangeNotification, 0);
}

void WMSetTextSelectionFont(WMText *tPtr, WMFont *font)
{
	if (font)
		applyToSelection(tPtr, font, -1);
}

WMFont *WMGetTextSelectionFont(WMText *tPtr)
{
	TextBlock *tb = selectionStyle(tPtr);

	return tb ? tb->font : tPtr->dFont;
}

void WMSetTextSelectionUnderlined(WMText *tPtr, int underlined)
{
	applyToSelection(tPtr, NULL, underlined ? 1 : 0);
}

int WMGetTextSelectionUnderlined(WMText *tPtr)
{
	TextBlock *tb = selectionStyle(tPtr);

	return tb ? tb->underlined : 0;
}

void WMSetTextAlignment(WMText *tPtr, WMAlignment alignment)
{
	tPtr->alignment = alignment;
	relayout(tPtr);
}

Bool WMFindInTextStream(WMText *tPtr, const char *needle, Bool direction, Bool caseSensitive)
{
	char *text = modelText(tPtr, 0, modelLength(tPtr), False), *found = NULL;
	size_t n = strlen(needle), len = strlen(text);
	int from = direction ? selEnd(tPtr) : selStart(tPtr) - 1;
	long i;

	if (n == 0) {
		wfree(text);
		return False;
	}
	if (direction) {
		for (i = from; i >= 0 && (size_t)i + n <= len; i++)
			if ((caseSensitive ? strncmp(text + i, needle, n) : strncasecmp(text + i, needle, n)) == 0) {
				found = text + i;
				break;
			}
	} else {
		for (i = WMIN((long)from, (long)len - (long)n); i >= 0; i--)
			if ((caseSensitive ? strncmp(text + i, needle, n) : strncasecmp(text + i, needle, n)) == 0) {
				found = text + i;
				break;
			}
	}
	if (found) {
		tPtr->selAnchor = (int)(found - text);
		tPtr->insert = tPtr->selAnchor + (int)n;
		scrollToInsertion(tPtr);
		ownPrimary(tPtr);
		W_InvalidateView(tPtr->docView);
	}
	wfree(text);
	return found != NULL;
}

Bool WMReplaceTextSelection(WMText *tPtr, char *replacement)
{
	if (selStart(tPtr) == selEnd(tPtr))
		return False;
	insertAtCursor(tPtr, replacement ? replacement : "");
	contentChanged(tPtr);
	return True;
}

void WMSelectTextRange(WMText *tPtr, WMRange range)
{
	int total = modelLength(tPtr);

	if (range.count < 0) {
		range.position += range.count;
		range.count = -range.count;
	}
	tPtr->selAnchor = W_CLAMP(range.position, 0, total);
	tPtr->insert = W_CLAMP(range.position + range.count, 0, total);
	ownPrimary(tPtr);
	scrollToInsertion(tPtr);
	W_InvalidateView(tPtr->docView);
}

WMRange WMGetTextSelectedRange(WMText *tPtr)
{
	return wmkrange(selStart(tPtr), selEnd(tPtr) - selStart(tPtr));
}

unsigned WMGetTextInsertionPoint(WMText *tPtr)
{
	return (unsigned)tPtr->insert;
}

void WMSetTextInsertionPoint(WMText *tPtr, unsigned position)
{
	moveTo(tPtr, (int)position, False, False);
}

/* --- text blocks ------------------------------------------------------ */

void *WMCreateTextBlockWithObject(WMText *tPtr, WMWidget *w, const char *description,
				  WMColor *color, unsigned short first, unsigned short kanji)
{
	TextBlock *tb = newTextBlock(tPtr, "", 0, NULL, color);

	tb->graphic = 1;
	tb->object = 1;
	tb->widgetView = W_VIEW(w);
	tb->description = description ? wstrdup(description) : NULL;
	tb->first = first ? 1 : 0;
	tb->kanji = kanji ? 1 : 0;
	/* the widget lives inside the document view */
	if (tb->widgetView->parent != tPtr->docView)
		W_ReparentView(tb->widgetView, tPtr->docView, 0, 0);
	W_UnmapView(tb->widgetView);
	return tb;
}

void *WMCreateTextBlockWithPixmap(WMText *tPtr, WMPixmap *p, const char *description,
				  WMColor *color, unsigned short first, unsigned short kanji)
{
	TextBlock *tb = newTextBlock(tPtr, "", 0, NULL, color);

	tb->graphic = 1;
	tb->pixmap = WMRetainPixmap(p);
	tb->description = description ? wstrdup(description) : NULL;
	tb->first = first ? 1 : 0;
	tb->kanji = kanji ? 1 : 0;
	return tb;
}

void *WMCreateTextBlockWithText(WMText *tPtr, const char *text, WMFont *font, WMColor *color,
				unsigned short first, unsigned short length)
{
	int len = text ? (int)strlen(text) : 0;
	TextBlock *tb;

	if (length > 0 && length < len)
		len = length;
	tb = newTextBlock(tPtr, text, len, font, color);
	tb->first = first ? 1 : 0;
	return tb;
}

void WMSetTextBlockProperties(WMText *tPtr, void *vtb, unsigned int first, unsigned int kanji,
			      unsigned int underlined, int script, WMRulerMargins *margins)
{
	TextBlock *tb = vtb;

	tb->first = first ? 1 : 0;
	tb->kanji = kanji ? 1 : 0;
	tb->underlined = underlined ? 1 : 0;
	tb->script = script;
	if (margins) {
		WMFreeRulerMargins(tb->margins);
		tb->margins = copyMargins(margins);
	}
	if (tb->owner == tPtr) {
		normalize(tPtr);
		relayout(tPtr);
	}
}

void WMGetTextBlockProperties(WMText *tPtr, void *vtb, unsigned int *first, unsigned int *kanji,
			      unsigned int *underlined, int *script, WMRulerMargins *margins)
{
	TextBlock *tb = vtb;

	(void)tPtr;
	if (first)
		*first = tb->first;
	if (kanji)
		*kanji = tb->kanji;
	if (underlined)
		*underlined = tb->underlined;
	if (script)
		*script = tb->script;
	if (margins)
		*margins = tb->margins ? *tb->margins : tPtr->dMargins;
}

static void attachBlock(Text *tPtr, TextBlock *tb, int index)
{
	tb->owner = tPtr;
	if (tb->first && tb->margins == NULL)
		tb->margins = copyMargins(&tPtr->dMargins);
	WMInsertInArray(tPtr->blocks, index, tb);
	/* an empty placeholder paragraph goes away when real content arrives */
	if (nBlocks(tPtr) == 2) {
		int other = index == 0 ? 1 : 0;
		TextBlock *ob = blockAt(tPtr, other);

		if (!ob->graphic && ob->used == 0) {
			WMDeleteFromArray(tPtr->blocks, other);
			if (other == 0) {
				tb->first = 1;
				if (tb->margins == NULL)
					tb->margins = ob->margins;
				else
					WMFreeRulerMargins(ob->margins);
				ob->margins = NULL;
			}
			freeBlock(ob);
		}
	}
	if (tb->first == 0 && WMFindInArray(tPtr->blocks, NULL, tb) == 0)
		tb->first = 1;
}

void WMPrependTextBlock(WMText *tPtr, void *vtb)
{
	TextBlock *tb = vtb, *old = nBlocks(tPtr) ? blockAt(tPtr, 0) : NULL;

	attachBlock(tPtr, tb, 0);
	if (old && old != tb && !tb->first)
		tb->first = 1;
	if (old && WMFindInArray(tPtr->blocks, NULL, old) == 1 && !tb->first)
		old->first = 0;
	normalize(tPtr);
	relayout(tPtr);
}

void WMAppendTextBlock(WMText *tPtr, void *vtb)
{
	attachBlock(tPtr, vtb, nBlocks(tPtr));
	normalize(tPtr);
	tPtr->insert = tPtr->selAnchor = modelLength(tPtr);
	relayout(tPtr);
}

void *WMRemoveTextBlock(WMText *tPtr)
{
	int bi, off;
	TextBlock *tb;

	locate(tPtr, tPtr->insert, &bi, &off);
	tb = blockAt(tPtr, bi);
	if (tb == NULL)
		return NULL;
	WMDeleteFromArray(tPtr->blocks, bi);
	if (tb->first && bi < nBlocks(tPtr) && !blockAt(tPtr, bi)->first) {
		blockAt(tPtr, bi)->first = 1;
		blockAt(tPtr, bi)->margins = tb->margins ? copyMargins(tb->margins) : NULL;
	}
	if (tb->widgetView)
		W_UnmapView(tb->widgetView);
	tb->owner = NULL;
	normalize(tPtr);
	tPtr->insert = tPtr->selAnchor = W_CLAMP(tPtr->insert, 0, modelLength(tPtr));
	relayout(tPtr);
	return tb;
}

void WMDestroyTextBlock(WMText *tPtr, void *vtb)
{
	TextBlock *tb = vtb;

	if (tb->owner == tPtr) {
		WMRemoveFromArray(tPtr->blocks, tb);
		normalize(tPtr);
		relayout(tPtr);
	}
	if (tb->widgetView && tb->widgetView->self)
		WMDestroyWidget(tb->widgetView->self);
	freeBlock(tb);
}
