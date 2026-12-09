/*
 * doctext.c -- the text of a page: the text device, reading order,
 * search, selection and copy
 *
 * The text device keeps what fillGlyph gives it: the characters a glyph
 * stands for, where its origin is on the page, which way its baseline
 * runs, and the box from the font's descent to its ascent along its
 * advance. Nothing is drawn.
 *
 * Reading order is built from the glyphs in the order the page draws
 * them, which is the order of the text in nearly every document: a glyph
 * goes on the current line when it begins near where the line ends,
 * along the same baseline; a space is put in where the gap is as wide as
 * one. A line that begins just below the one before it, within a usual
 * leading and over the same columns, goes on the same block. The
 * distances are in ems of the glyphs, so they hold at every size and for
 * rotated text.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documentP.h"

#include <WINGs/WUtil.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

/* what joins glyphs into lines and lines into blocks, in ems of the glyph */
#define SAME_LINE_OFFSET 0.5	/* a baseline moved less than this is the same baseline (sub- and superscripts too) */
#define LINE_BACKSTEP 0.5	/* a glyph may begin this much before the line's end: kerning, overlaps */
#define LINE_GAP_MAX 3.0	/* farther along the baseline, it is another column */
#define WORD_SPACE 0.2		/* a gap this wide is a space: letters are set far closer, a space is a quarter em */
#define BLOCK_LEADING_MAX 1.6	/* the next line of a paragraph: its baseline within this distance below */
#define SAME_DIRECTION 0.99	/* the cosine above which two baselines run the same way */
#define BLOCK_COLUMN_SLACK 1.0	/* a line of the block begins within this much of the block's extent */

#define REPLACEMENT_CHARACTER 0xFFFD	/* a glyph whose text the page does not give */
#define LINE_END '\n'
#define SPACE ' '

/* ------------------------------------------------------------------ */
/* The text device                                                    */
/* ------------------------------------------------------------------ */

/* a glyph as the page draws it */
typedef struct {
	unsigned *codepoints;		/* what it stands for */
	int count;
	double ox, oy;			/* its origin on the baseline, page points */
	double ax, ay;			/* its advance */
	double ux, uy, dx, dy;		/* from the baseline up to the ascent and down to the descent */
	double size;			/* the length of its em, points */
} Mark;

typedef struct {
	W_DocDevice device;
	Mark *marks;
	int count, capacity;
	int failed;
} TextDevice;

/* the characters of UTF-8 text as code points; how many, -1 out of memory */
static int decodeText(const char *text, unsigned **out)
{
	size_t length = text ? strlen(text) : 0, at = 0;
	int n = 0;

	*out = malloc(sizeof(unsigned) * (length ? length : 1));
	if (*out == NULL)
		return -1;
	if (text == NULL) {
		(*out)[0] = REPLACEMENT_CHARACTER;
		return 1;
	}
	while (at < length) {
		unsigned c;
		int bytes = wutf8_decode(text + at, length - at, &c);

		if (bytes <= 0) {
			c = REPLACEMENT_CHARACTER;
			bytes = 1;
		}
		(*out)[n++] = c;
		at += (size_t)bytes;
	}
	return n;
}

static void textFillGlyph(W_DocDevice *device, SX_Font *font, unsigned glyph, SX_Matrix glyphToPage,
			  const W_DocPaint *paint, const char *text)
{
	TextDevice *td = (TextDevice *)device;
	double advance = 0, ascent, descent;
	SX_FontMetrics metrics;
	Mark m;

	(void)paint;
	SX_FontGlyph(font, glyph, &advance);
	SX_GetFontMetrics(font, &metrics);
	ascent = metrics.ascent;
	descent = metrics.descent;
	m.size = hypot(glyphToPage.c, glyphToPage.d);
	if (td->failed || !(m.size > 0))
		return;
	m.count = decodeText(text, &m.codepoints);
	if (m.count <= 0) {
		td->failed = m.count < 0;
		free(m.codepoints);
		return;
	}
	m.ox = glyphToPage.e;
	m.oy = glyphToPage.f;
	m.ax = glyphToPage.a * advance;
	m.ay = glyphToPage.b * advance;
	m.ux = glyphToPage.c * ascent;
	m.uy = glyphToPage.d * ascent;
	m.dx = glyphToPage.c * descent;
	m.dy = glyphToPage.d * descent;
	if (td->count == td->capacity) {
		int capacity = td->capacity ? td->capacity * 2 : 256;
		Mark *grown = realloc(td->marks, sizeof(Mark) * (size_t)capacity);

		if (grown == NULL) {
			td->failed = 1;
			free(m.codepoints);
			return;
		}
		td->marks = grown;
		td->capacity = capacity;
	}
	td->marks[td->count++] = m;
}

static const W_DocDeviceOps textOps = {
	.fillGlyph = textFillGlyph,
};

/* ------------------------------------------------------------------ */
/* Reading order                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned codepoint;
	WMDocumentRect box;
	int line;
	int drawn;		/* a glyph's, not a space or line end put in */
} Char;

struct WMDocumentText {
	Char *chars;
	int count, capacity;
	char *string;
	size_t *offsets;	/* count + 1 */
	int lines;
	int failed;
};

static int addChar(WMDocumentText *t, unsigned codepoint, WMDocumentRect box, int drawn)
{
	if (t->failed)
		return 0;
	if (t->count == t->capacity) {
		int capacity = t->capacity ? t->capacity * 2 : 256;
		Char *grown = realloc(t->chars, sizeof(Char) * (size_t)capacity);

		if (grown == NULL) {
			t->failed = 1;
			return 0;
		}
		t->chars = grown;
		t->capacity = capacity;
	}
	t->chars[t->count].codepoint = codepoint;
	t->chars[t->count].box = box;
	t->chars[t->count].line = t->lines;
	t->chars[t->count].drawn = drawn;
	t->count++;
	return 1;
}

static void includePoint(WMDocumentRect *r, double x, double y)
{
	r->x0 = fmin(r->x0, x);
	r->y0 = fmin(r->y0, y);
	r->x1 = fmax(r->x1, x);
	r->y1 = fmax(r->y1, y);
}

/* the box of the part of a mark from along a to along b of its advance (0 to 1) */
static WMDocumentRect markBox(const Mark *m, double a, double b)
{
	double x0 = m->ox + m->ax * a, y0 = m->oy + m->ay * a, x1 = m->ox + m->ax * b, y1 = m->oy + m->ay * b;
	WMDocumentRect r = { x0 + m->ux, y0 + m->uy, x0 + m->ux, y0 + m->uy };

	includePoint(&r, x0 + m->dx, y0 + m->dy);
	includePoint(&r, x1 + m->ux, y1 + m->uy);
	includePoint(&r, x1 + m->dx, y1 + m->dy);
	return r;
}

static void unitDirection(const Mark *m, double *x, double *y)
{
	double length = hypot(m->ax, m->ay);

	if (length > 0) {
		*x = m->ax / length;
		*y = m->ay / length;
	} else {
		*x = 1;		/* a glyph of no advance: along the page */
		*y = 0;
	}
}

static void unitUp(const Mark *m, double *x, double *y)
{
	double length = hypot(m->ux - m->dx, m->uy - m->dy);

	if (length > 0) {
		*x = (m->ux - m->dx) / length;
		*y = (m->uy - m->dy) / length;
	} else {
		*x = 0;
		*y = -1;	/* page up */
	}
}

typedef struct {
	const Mark *first, *last;
	double endX, endY;	/* where the line's last glyph ends */
} Line;

/* the gap along the line's baseline from its end to m's origin, and m's offset from that baseline; 0 when m runs
 * another way */
static int placeOnLine(const Line *line, const Mark *m, double *gap, double *offset)
{
	double lx, ly, mx, my, ux, uy;

	unitDirection(line->last, &lx, &ly);
	unitDirection(m, &mx, &my);
	if (lx * mx + ly * my < SAME_DIRECTION)
		return 0;
	unitUp(line->last, &ux, &uy);
	*gap = (m->ox - line->endX) * lx + (m->oy - line->endY) * ly;
	*offset = (m->ox - line->endX) * ux + (m->oy - line->endY) * uy;
	return 1;
}

static int continuesLine(const Line *line, const Mark *m, double *gap)
{
	double offset, size = fmax(line->last->size, m->size);

	return placeOnLine(line, m, gap, &offset) && fabs(offset) < SAME_LINE_OFFSET * size
	       && *gap > -LINE_BACKSTEP * size && *gap < LINE_GAP_MAX * size;
}

/* a line beginning at m goes on the block of the line before it */
static int continuesBlock(const Line *previous, const Mark *m)
{
	double lx, ly, ux, uy, below, startAlong, endAlong, along, size = fmax(previous->first->size, m->size);

	unitDirection(previous->first, &lx, &ly);
	unitUp(previous->first, &ux, &uy);
	if (lx * (m->ax) + ly * (m->ay) < 0)
		return 0;
	below = -((m->ox - previous->first->ox) * ux + (m->oy - previous->first->oy) * uy);
	startAlong = 0;
	endAlong = (previous->endX - previous->first->ox) * lx + (previous->endY - previous->first->oy) * ly;
	along = (m->ox - previous->first->ox) * lx + (m->oy - previous->first->oy) * ly;
	return below > 0 && below < BLOCK_LEADING_MAX * size && along > startAlong - BLOCK_COLUMN_SLACK * size
	       && along < endAlong + BLOCK_COLUMN_SLACK * size;
}

static int isSpaceCode(unsigned c)
{
	return c == SPACE || c == '\t' || c == LINE_END || c == 0xA0;
}

/* a line end after the last character, a box of no width at its right */
static void endLine(WMDocumentText *t)
{
	WMDocumentRect box = { 0, 0, 0, 0 };

	if (t->count > 0) {
		box = t->chars[t->count - 1].box;
		box.x0 = box.x1;
	}
	addChar(t, LINE_END, box, 0);
	t->lines++;
}

static void layOut(WMDocumentText *t, const Mark *marks, int count)
{
	Line line = { NULL, NULL, 0, 0 };

	for (int i = 0; i < count && !t->failed; i++) {
		const Mark *m = &marks[i];
		double gap = 0;

		if (line.first && continuesLine(&line, m, &gap)) {
			unsigned before = t->chars[t->count - 1].codepoint;

			if (gap > WORD_SPACE * fmax(line.last->size, m->size) && !isSpaceCode(before)
			    && !isSpaceCode(m->codepoints[0])) {
				/* the space the gap stands for, covering it */
				WMDocumentRect box = t->chars[t->count - 1].box, next = markBox(m, 0, 0);

				box.x0 = fmin(box.x1, next.x0);
				box.x1 = fmax(box.x1, next.x0);
				addChar(t, SPACE, box, 0);
			}
		} else if (line.first) {
			int sameBlock = continuesBlock(&line, m);

			endLine(t);
			if (!sameBlock)
				endLine(t);	/* a blank line between blocks */
			line.first = NULL;
		}
		if (line.first == NULL)
			line.first = m;
		line.last = m;
		line.endX = m->ox + m->ax;
		line.endY = m->oy + m->ay;
		for (int k = 0; k < m->count; k++)
			addChar(t, m->codepoints[k], markBox(m, (double)k / m->count, (double)(k + 1) / m->count), 1);
	}
	if (line.first)
		endLine(t);
}

/* the string and the offsets of its characters */
static int encode(WMDocumentText *t)
{
	size_t size = 0;

	t->offsets = malloc(sizeof(size_t) * (size_t)(t->count + 1));
	t->string = malloc((size_t)t->count * 4 + 1);
	if (t->offsets == NULL || t->string == NULL)
		return 0;
	for (int i = 0; i < t->count; i++) {
		char bytes[4];
		int n = wutf8_encode(t->chars[i].codepoint, bytes);

		if (n <= 0)
			n = wutf8_encode(REPLACEMENT_CHARACTER, bytes);
		t->offsets[i] = size;
		memcpy(t->string + size, bytes, (size_t)n);
		size += (size_t)n;
	}
	t->offsets[t->count] = size;
	t->string[size] = 0;
	return 1;
}

static void freeMarks(TextDevice *td)
{
	for (int i = 0; i < td->count; i++)
		free(td->marks[i].codepoints);
	free(td->marks);
}

W_DocDevice *W_NewTextDevice(void)
{
	TextDevice *td = calloc(1, sizeof(TextDevice));

	if (td == NULL)
		return NULL;
	td->device.ops = &textOps;
	td->device.pageToDevice = SX_IdentityMatrix;
	return &td->device;
}

WMDocumentText *W_FinishTextDevice(W_DocDevice *device, WMDocumentStatus *status)
{
	TextDevice *td = (TextDevice *)device;
	WMDocumentText *t = NULL;
	WMDocumentStatus result = td->failed ? WMDocumentErrorNoMemory : WMDocumentOK;

	if (result == WMDocumentOK && (t = calloc(1, sizeof(WMDocumentText))) == NULL)
		result = WMDocumentErrorNoMemory;
	if (t) {
		layOut(t, td->marks, td->count);
		if (t->failed || !encode(t)) {
			WMFreeDocumentText(t);
			t = NULL;
			result = WMDocumentErrorNoMemory;
		}
	}
	freeMarks(td);
	free(td);
	if (status)
		*status = result;
	return t;
}

WMDocumentText *WMGetDocumentPageText(WMDocument *doc, int page, WMDocumentStatus *status)
{
	W_DocDevice *device = W_NewTextDevice();
	WMDocumentStatus result;
	WMDocumentText *text;

	if (device == NULL) {
		if (status)
			*status = WMDocumentErrorNoMemory;
		return NULL;
	}
	result = W_DocRenderPageTo(doc, page, device);
	text = W_FinishTextDevice(device, status);
	if (result != WMDocumentOK) {
		WMFreeDocumentText(text);
		text = NULL;
		if (status)
			*status = result;
	}
	return text;
}

void WMFreeDocumentText(WMDocumentText *text)
{
	if (text == NULL)
		return;
	free(text->chars);
	free(text->string);
	free(text->offsets);
	free(text);
}

/* ------------------------------------------------------------------ */
/* Characters                                                         */
/* ------------------------------------------------------------------ */

const char *WMDocumentTextString(WMDocumentText *text)
{
	return text->string;
}

int WMDocumentTextLength(WMDocumentText *text)
{
	return text->count;
}

WMDocumentRect WMDocumentTextCharBox(WMDocumentText *text, int index)
{
	WMDocumentRect none = { 0, 0, 0, 0 };

	return index >= 0 && index < text->count ? text->chars[index].box : none;
}

size_t WMDocumentTextCharOffset(WMDocumentText *text, int index)
{
	if (index < 0)
		return 0;
	return text->offsets[index < text->count ? index : text->count];
}

char *WMCopyDocumentText(WMDocumentText *text, int first, int count)
{
	size_t start, end;
	char *copy;

	if (first < 0 || count < 0 || first + count > text->count)
		return NULL;
	start = text->offsets[first];
	end = text->offsets[first + count];
	copy = wmalloc(end - start + 1);
	memcpy(copy, text->string + start, end - start);
	copy[end - start] = 0;
	return copy;
}

/* ------------------------------------------------------------------ */
/* Search                                                             */
/* ------------------------------------------------------------------ */

static unsigned fold(unsigned c, unsigned options)
{
	return options & WMDocumentFindIgnoreCase ? (unsigned)towlower((wint_t)c) : c;
}

static int isWordCode(unsigned c)
{
	return iswalnum((wint_t)c) || c == '_';
}

static int isBlank(unsigned c)
{
	return isSpaceCode(c) || iswspace((wint_t)c);
}

/* the characters of the text from i that match the needle; 0: no match */
static int matchAt(const WMDocumentText *t, int i, const unsigned *needle, int n, unsigned options)
{
	int j = i;

	for (int k = 0; k < n; k++) {
		if (j >= t->count)
			return 0;
		if (isBlank(needle[k])) {
			/* a run of white space matches any run of it, line ends too */
			if (!isBlank(t->chars[j].codepoint))
				return 0;
			while (k + 1 < n && isBlank(needle[k + 1]))
				k++;
			while (j < t->count && isBlank(t->chars[j].codepoint))
				j++;
			continue;
		}
		if (fold(t->chars[j].codepoint, options) != fold(needle[k], options))
			return 0;
		j++;
	}
	if (options & WMDocumentFindWholeWords) {
		if (i > 0 && isWordCode(t->chars[i - 1].codepoint) && isWordCode(t->chars[i].codepoint))
			return 0;
		if (j < t->count && isWordCode(t->chars[j].codepoint) && isWordCode(t->chars[j - 1].codepoint))
			return 0;
	}
	return j - i;
}

int WMFindDocumentText(WMDocumentText *text, const char *needle, int from, unsigned options, int *length)
{
	unsigned *codes;
	int n, found = -1;

	*length = 0;
	if (needle == NULL || (n = decodeText(needle, &codes)) <= 0) {
		if (needle)
			free(codes);
		return -1;
	}
	if (options & WMDocumentFindBackwards) {
		for (int i = (from > text->count ? text->count : from) - 1; i >= 0 && found < 0; i--)
			if ((*length = matchAt(text, i, codes, n, options)) > 0)
				found = i;
	} else {
		for (int i = from < 0 ? 0 : from; i < text->count && found < 0; i++)
			if ((*length = matchAt(text, i, codes, n, options)) > 0)
				found = i;
	}
	if (found < 0)
		*length = 0;
	free(codes);
	return found;
}

/* ------------------------------------------------------------------ */
/* Selection                                                          */
/* ------------------------------------------------------------------ */

/* how far a point is from a box: 0 inside */
static double distanceTo(const WMDocumentRect *r, double x, double y)
{
	double dx = x < r->x0 ? r->x0 - x : x > r->x1 ? x - r->x1 : 0;
	double dy = y < r->y0 ? r->y0 - y : y > r->y1 ? y - r->y1 : 0;

	return hypot(dx, dy);
}

int WMDocumentTextCharAt(WMDocumentText *text, double x, double y)
{
	int best = -1, onLine = -1;
	double bestDistance = HUGE_VAL, lineDistance = HUGE_VAL;

	for (int i = 0; i < text->count; i++) {
		const Char *c = &text->chars[i];
		double d;

		if (c->codepoint == LINE_END)
			continue;
		d = distanceTo(&c->box, x, y);
		if (d == 0 && c->drawn)
			return i;
		if (d < bestDistance) {
			bestDistance = d;
			best = i;
		}
		/* on the line the point is level with: the nearest along it */
		if (y >= c->box.y0 && y <= c->box.y1 && d < lineDistance) {
			lineDistance = d;
			onLine = i;
		}
	}
	return onLine >= 0 ? onLine : best;
}

void WMDocumentTextSelect(WMDocumentText *text, double x0, double y0, double x1, double y1, int *first, int *count)
{
	int a = WMDocumentTextCharAt(text, x0, y0), b = WMDocumentTextCharAt(text, x1, y1);

	if (a < 0 || b < 0) {
		*first = 0;
		*count = 0;
		return;
	}
	if (a > b) {
		int swap = a;

		a = b;
		b = swap;
	}
	*first = a;
	*count = b - a + 1;
}

int WMDocumentTextRangeBoxes(WMDocumentText *text, int first, int count, WMDocumentRect *boxes, int max)
{
	int n = 0, line = -1;
	WMDocumentRect box = { 0, 0, 0, 0 };

	if (first < 0)
		first = 0;
	for (int i = first; i < first + count && i < text->count; i++) {
		const Char *c = &text->chars[i];

		if (c->codepoint == LINE_END)
			continue;
		if (c->line != line) {
			/* the box of the line before is done */
			if (line >= 0 && n < max)
				boxes[n] = box;
			n += line >= 0;
			line = c->line;
			box = c->box;
		} else {
			includePoint(&box, c->box.x0, c->box.y0);
			includePoint(&box, c->box.x1, c->box.y1);
		}
	}
	if (line >= 0 && n < max)
		boxes[n] = box;
	return n + (line >= 0);
}
