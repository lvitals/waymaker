/*
 * vt.c -- terminal emulation core of wterm
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "vt.h"
#include "sixel.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MAX_PARAMS 32
#define OSC_START 4096
#define MAX_DCS 4096	/* the requests answered are short; longer ones are dropped */
/* DA1: a VT220 (62) with sixels (4) and ANSI colors (22) */
#define DA1 "\033[?62;4;22c"
#define SB_START 1024	/* the first room of an unlimited scrollback, doubled as it fills */
#define POINTER_STACK 16
#define MAX_OSC (1u << 20)	/* the clipboard's base64: some 768 KiB of text */
#define KEY_STACK 8
#define TITLE_STACK 10	/* as xterm */
#define MAX_IMAGES 65535	/* a cell keeps 16 bits */
#define MAX_IMAGE_BYTES ((size_t)256 << 20)	/* the pixels of every picture together */
#define MAX_SIXEL 4096	/* pixels, each side (the kitty protocol's images too) */
#define MAX_APC ((size_t)16 << 20)	/* a chunk of the kitty protocol (they send 4096 bytes each) */
#define KITTY_STORED 64	/* images transmitted to be placed later */

enum { PLACE_SIXEL, PLACE_KITTY, PLACE_STILL };

/* the keys of a command: a=T,f=100,i=1;payload */
typedef struct {
	char a, t, o, d;
	int f, s, v, i, I, p, m, q, c, r, C, x, y, w, h;
} KittyCmd;


#define MAX_LINKS 65535	/* a cell keeps 16 bits */
#define LINK_BUCKETS 1024	/* the kitty keyboard protocol: the flags kept for each screen */

enum {
	ST_GROUND,
	ST_ESC,
	ST_ESC_INTER,	/* ESC followed by an intermediate ( ) * + # % */
	ST_CSI,
	ST_OSC,
	ST_DCS,		/* DCS: kept up to ST, then answered (DECRQSS, XTGETTCAP) */
	ST_DCS_ESC,
	ST_APC,		/* APC: kept up to ST (G: the kitty graphics protocol) */
	ST_APC_ESC,
	ST_SIXEL,	/* DCS ... q: a sixel image, decoded as it comes */
	ST_SIXEL_ESC,
	ST_STRING,	/* SOS, PM, APC: ignored up to ST */
	ST_STRING_ESC,
	ST_OSC_ESC
};

typedef struct {
	int x, y;
	uint32_t fg, bg, ul;
	uint16_t attr;
	int origin;
	int wrapNext;
	char g[4];
	int gl;
} SavedCursor;

struct VT {
	int cols, rows;
	VTLine *mainScreen, *altScreen;	/* arrays of rows lines */
	VTLine *screen;	/* the one in use */
	int altActive;

	VTLine *sb;	/* scrollback ring */
	int sbCap, sbCount, sbHead;
	unsigned long scrolled;	/* lines gone up from the top of the main screen, ever */
	int sbUnlimited;	/* grows instead of dropping its oldest line (sbHead stays 0) */

	int x, y, wrapNext;
	uint32_t fg, bg, ul;
	uint16_t attr;
	int top, bottom;
	unsigned char *tabs;
	char g[4];	/* designated charsets: 'B' ASCII, '0' DEC graphics */
	int gl;	/* 0 = G0, 1 = G1 */
	SavedCursor saved[2];	/* main, alternate */
	/* the kitty keyboard protocol: a stack of flags (VT_KEYS_*) for each
	   screen, main and alternate; the top is in force, none: 0 */
	int keyFlags[2][KEY_STACK], nKeyFlags[2];
	/* OSC 22: the pointer's shapes, the top in force (VT_POINTER_*); none: the terminal chooses */
	unsigned char pointer[POINTER_STACK];
	int nPointer;

	struct {
		int insert, autowrap, origin, appCursor, appKeypad, cursorVisible;
		int bracketed, mouse, mouseSgr, focusEvents, reverse, lnm;
		int cursorBlink, cursorStyle;
		int sync;	/* 2026: a frame being drawn */
	} m;

	int state;
	int params[MAX_PARAMS];
	unsigned char colon[MAX_PARAMS];	/* the parameter followed a ':' */
	int nparams;
	char priv;	/* ? > < = */
	char inter;	/* intermediate byte */
	char *osc;
	size_t oscLen, oscCap;
	int oscST;	/* the string ended with ST (else BEL): its answer too */
	int oscOverflow;	/* longer than MAX_OSC: cut, a clipboard dropped */
	char dcs[MAX_DCS + 1];
	size_t dcsLen;
	int dcsOverflow;
	char *termName;

	/* a line editor reads (bracketed paste on): where it began, and whether its prompt came after it */
	int promptPending, prompted;
	int redrawing;	/* resized while it reads: it writes its prompt again */

	/* OSC 8: links[i - 1] is link i of the cells; a hash of id and
	   address finds one again (the same link on another row) */
	struct VTLink {
		char *id, *uri;	/* uri NULL: a free slot */
		int next;	/* in its bucket, or in the free list; 0: none */
		int mark;
	} *links;
	int nLinks, capLinks, freeLink;
	int linkHash[LINK_BUCKETS];
	unsigned link;	/* the one being written; 0 none */

	uint32_t utf8;
	int utf8Left;
	uint32_t lastChar;
	char *title;
	/* the pictures the cells show: images[i - 1] is picture i */
	struct VTImage {
		uint32_t *pixels;	/* NULL: a free slot */
		int width, height, cellWidth, cellHeight;
		unsigned serial;	/* the order they came in */
		unsigned kittyId;	/* of the kitty protocol: its image's id (0: a sixel, or none given) */
		int mark;
	} *images;
	/* the kitty protocol: images transmitted, by id; a command sent in chunks */
	struct VTKitty {
		unsigned id;
		uint32_t *pixels;
		int width, height;
		unsigned serial;
	} kitty[KITTY_STORED];
	int nKitty;
	KittyCmd kittyCmd;
	int kittyChunked;
	unsigned char *kittyData;
	size_t kittyLen;
	char *apc;
	size_t apcLen, apcCap;
	int apcOverflow;
	int nImages, capImages;
	size_t imageBytes;
	unsigned imageSerial;
	SixelDecoder *sixel;
	char *cwd;	/* OSC 7 */
	uint16_t shellMarks;	/* OSC 133 marks for the next cell written */
	char *titles[TITLE_STACK];	/* CSI 22 t pushed them, CSI 23 t brings them back */
	int nTitles;
	VTCallbacks cb;
};

static void *xmalloc(size_t n);

static char *xstrdup(const char *s)
{
	char *d = xmalloc(strlen(s) + 1);

	strcpy(d, s);
	return d;
}

static void *xmalloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (p == NULL) {
		fputs("wterm: out of memory\n", stderr);
		abort();
	}
	return p;
}

/* ------------------------------------------------------------------ */
/* Lines                                                              */
/* ------------------------------------------------------------------ */

static void blankCells(VTCell *c, int n, uint32_t bg)
{
	int i;

	for (i = 0; i < n; i++) {
		c[i].ch = 0;
		c[i].fg = VT_DEFAULT_FG;
		c[i].ul = VT_DEFAULT_FG;
		c[i].bg = bg;
		c[i].attr = 0;
		c[i].link = 0;
		c[i].image = 0;
		c[i].comb = 0;
	}
}

static void initLine(VTLine *l, int cols)
{
	l->cells = xmalloc(sizeof(VTCell) * (size_t)cols);
	l->width = cols;
	l->wrapped = 0;
	l->mark = 0;
	l->dirty = 1;
	blankCells(l->cells, cols, VT_DEFAULT_BG);
}

static void resizeLine(VTLine *l, int cols)
{
	if (cols > l->width) {
		VTCell *c = realloc(l->cells, sizeof(VTCell) * (size_t)cols);

		if (c == NULL)
			abort();
		blankCells(c + l->width, cols - l->width, VT_DEFAULT_BG);
		l->cells = c;
		l->width = cols;
	}
	l->dirty = 1;
}

static VTLine *newScreen(int cols, int rows)
{
	VTLine *s = xmalloc(sizeof(VTLine) * (size_t)rows);
	int i;

	for (i = 0; i < rows; i++)
		initLine(&s[i], cols);
	return s;
}

static void freeScreen(VTLine *s, int rows)
{
	int i;

	if (s == NULL)
		return;
	for (i = 0; i < rows; i++)
		free(s[i].cells);
	free(s);
}

static VTLine *L(VT *vt, int y)
{
	return &vt->screen[y];
}

static void dirty(VT *vt, int y)
{
	if (y >= 0 && y < vt->rows)
		vt->screen[y].dirty = 1;
}

/* unlimited: room for at least need lines, the oldest first (sbHead 0) */
static void growScrollback(VT *vt, int need)
{
	VTLine *sb;
	int cap = vt->sbCap > 0 ? vt->sbCap : SB_START, i;

	if (need <= vt->sbCap)
		return;
	while (cap < need)
		cap = cap > INT_MAX / 2 ? INT_MAX : cap * 2;
	sb = xmalloc(sizeof(VTLine) * (size_t)cap);
	for (i = 0; i < vt->sbCount; i++)
		sb[i] = vt->sb[(vt->sbHead + i) % vt->sbCap];
	free(vt->sb);
	vt->sb = sb;
	vt->sbCap = cap;
	vt->sbHead = 0;
}

/* pushes a copy of a screen line into the scrollback */
static void pushScrollback(VT *vt, VTLine *line)
{
	VTLine *slot;

	if (vt->sbUnlimited && vt->sbCount == vt->sbCap && vt->sbCount < INT_MAX)
		growScrollback(vt, vt->sbCount + 1);
	if (vt->sbCap == 0)
		return;
	if (vt->sbCount < vt->sbCap) {
		slot = &vt->sb[(vt->sbHead + vt->sbCount) % vt->sbCap];
		vt->sbCount++;
	} else {
		slot = &vt->sb[vt->sbHead];
		vt->sbHead = (vt->sbHead + 1) % vt->sbCap;
	}
	if (slot->cells == NULL || slot->width < line->width) {
		free(slot->cells);
		slot->cells = xmalloc(sizeof(VTCell) * (size_t)line->width);
		slot->width = line->width;
	}
	/* all of it: a row of a picture may be wider than the screen */
	memcpy(slot->cells, line->cells, sizeof(VTCell) * (size_t)line->width);
	if (slot->width > line->width)
		blankCells(slot->cells + line->width, slot->width - line->width, VT_DEFAULT_BG);
	slot->wrapped = line->wrapped;
	slot->mark = line->mark;
}

/* scroll lines [top, bottom] up by n, the scrolled out lines may be saved */
static void scrollUp(VT *vt, int top, int bottom, int n)
{
	int i;

	if (n <= 0)
		return;
	if (n > bottom - top + 1)
		n = bottom - top + 1;
	for (i = 0; i < n; i++) {
		VTLine tmp;
		int k;

		if (!vt->altActive && top == 0) {
			pushScrollback(vt, &vt->screen[top]);
			vt->scrolled++;
		}
		tmp = vt->screen[top];
		for (k = top; k < bottom; k++)
			vt->screen[k] = vt->screen[k + 1];
		vt->screen[bottom] = tmp;
		blankCells(tmp.cells, tmp.width, vt->bg);
		vt->screen[bottom].wrapped = 0;
		vt->screen[bottom].mark = 0;
	}
	for (i = top; i <= bottom; i++)
		dirty(vt, i);
}

static void scrollDown(VT *vt, int top, int bottom, int n)
{
	int i;

	if (n <= 0)
		return;
	if (n > bottom - top + 1)
		n = bottom - top + 1;
	for (i = 0; i < n; i++) {
		VTLine tmp = vt->screen[bottom];
		int k;

		for (k = bottom; k > top; k--)
			vt->screen[k] = vt->screen[k - 1];
		vt->screen[top] = tmp;
		blankCells(tmp.cells, tmp.width, vt->bg);
		vt->screen[top].wrapped = 0;
		vt->screen[top].mark = 0;
	}
	for (i = top; i <= bottom; i++)
		dirty(vt, i);
}

/* ------------------------------------------------------------------ */
/* Creation                                                           */
/* ------------------------------------------------------------------ */

static void resetTabs(VT *vt)
{
	int i;

	for (i = 0; i < vt->cols; i++)
		vt->tabs[i] = (i % 8 == 0 && i > 0);
}

void vt_reset(VT *vt)
{
	int i;

	vt->fg = VT_DEFAULT_FG;
	vt->bg = VT_DEFAULT_BG;
	vt->ul = VT_DEFAULT_FG;
	vt->link = 0;
	vt->attr = 0;
	vt->x = vt->y = vt->wrapNext = 0;
	vt->top = 0;
	vt->bottom = vt->rows - 1;
	memset(&vt->m, 0, sizeof(vt->m));
	vt->m.autowrap = 1;
	vt->m.cursorVisible = 1;
	vt->g[0] = vt->g[1] = vt->g[2] = vt->g[3] = 'B';
	vt->gl = 0;
	vt->promptPending = vt->prompted = vt->redrawing = 0;
	vt->nKeyFlags[0] = vt->nKeyFlags[1] = 0;
	vt->nPointer = 0;
	resetTabs(vt);
	if (vt->altActive) {
		vt->screen = vt->mainScreen;
		vt->altActive = 0;
	}
	for (i = 0; i < vt->rows; i++) {
		blankCells(vt->mainScreen[i].cells, vt->mainScreen[i].width, VT_DEFAULT_BG);
		blankCells(vt->altScreen[i].cells, vt->altScreen[i].width, VT_DEFAULT_BG);
		vt->mainScreen[i].wrapped = vt->altScreen[i].wrapped = 0;
		vt->mainScreen[i].mark = vt->altScreen[i].mark = 0;
	}
	memset(vt->saved, 0, sizeof(vt->saved));
	for (i = 0; i < 2; i++) {
		vt->saved[i].fg = VT_DEFAULT_FG;
		vt->saved[i].ul = VT_DEFAULT_FG;
		vt->saved[i].bg = VT_DEFAULT_BG;
		memcpy(vt->saved[i].g, vt->g, 4);
	}
	vt->state = ST_GROUND;
	vt_mark_all_dirty(vt);
}

VT *vt_new(int cols, int rows, int saveLines, const VTCallbacks *cb)
{
	VT *vt = xmalloc(sizeof(VT));

	if (cols < 2)
		cols = 2;
	if (rows < 1)
		rows = 1;
	vt->cols = cols;
	vt->rows = rows;
	vt->mainScreen = newScreen(cols, rows);
	vt->altScreen = newScreen(cols, rows);
	vt->screen = vt->mainScreen;
	vt->tabs = xmalloc((size_t)cols);
	vt->sbUnlimited = saveLines < 0;
	vt->sbCap = saveLines > 0 ? saveLines : vt->sbUnlimited ? SB_START : 0;
	vt->sb = vt->sbCap ? xmalloc(sizeof(VTLine) * (size_t)vt->sbCap) : NULL;
	vt->oscCap = OSC_START;
	vt->osc = xmalloc(vt->oscCap + 1);
	if (cb)
		vt->cb = *cb;
	vt_reset(vt);
	return vt;
}

void vt_free(VT *vt)
{
	int i;

	if (vt == NULL)
		return;
	freeScreen(vt->mainScreen, vt->rows);
	freeScreen(vt->altScreen, vt->rows);
	for (i = 0; i < vt->sbCap; i++)
		free(vt->sb[i].cells);
	free(vt->sb);
	free(vt->tabs);
	free(vt->osc);
	free(vt->title);
	for (i = 0; i < vt->nImages; i++)
		free(vt->images[i].pixels);
	free(vt->images);
	sixel_free(vt->sixel);
	for (i = 0; i < vt->nKitty; i++)
		free(vt->kitty[i].pixels);
	free(vt->kittyData);
	free(vt->apc);
	free(vt->cwd);
	for (i = 0; i < vt->nTitles; i++)
		free(vt->titles[i]);
	free(vt->termName);
	for (i = 0; i < vt->nLinks; i++) {
		free(vt->links[i].id);
		free(vt->links[i].uri);
	}
	free(vt->links);
	free(vt);
}

static VTLine *resizeScreen(VTLine *s, int oldRows, int cols, int rows)
{
	VTLine *n = xmalloc(sizeof(VTLine) * (size_t)rows);
	int i;

	for (i = 0; i < rows; i++) {
		if (i < oldRows) {
			n[i] = s[i];
			resizeLine(&n[i], cols);
		} else {
			initLine(&n[i], cols);
		}
	}
	for (i = rows; i < oldRows; i++)
		free(s[i].cells);
	free(s);
	return n;
}

/* what every resize ends with: the new size, tabs, margins, cursors in range */
static void finishResize(VT *vt, int cols, int rows)
{
	int i;

	vt->screen = vt->altActive ? vt->altScreen : vt->mainScreen;
	free(vt->tabs);
	vt->cols = cols;
	vt->rows = rows;
	vt->tabs = xmalloc((size_t)cols);
	resetTabs(vt);
	vt->top = 0;
	vt->bottom = rows - 1;
	if (vt->x >= cols)
		vt->x = cols - 1;
	if (vt->y >= rows)
		vt->y = rows - 1;
	for (i = 0; i < 2; i++) {
		if (vt->saved[i].x >= cols)
			vt->saved[i].x = cols - 1;
		if (vt->saved[i].y >= rows)
			vt->saved[i].y = rows - 1;
	}
	vt->wrapNext = 0;
	vt_mark_all_dirty(vt);
}

/* ------------------------------------------------------------------ */
/* Reflow                                                             */
/* ------------------------------------------------------------------ */

/* cells of a line that hold something: text, a colored background, attributes */
static int lineUsed(const VTLine *l, int n)
{
	int i;

	if (n > l->width)
		n = l->width;
	for (i = n - 1; i >= 0; i--)
		if (l->cells[i].ch || l->cells[i].attr || l->cells[i].bg != VT_DEFAULT_BG || l->cells[i].image)
			return i + 1;	/* a part of a picture is as text */
	return 0;
}

typedef struct {
	VTCell *cells;
	int len, cap;
} Logical;

static void appendCells(Logical *lg, const VTCell *c, int n)
{
	if (n <= 0)
		return;
	if (lg->len + n > lg->cap) {
		lg->cap = (lg->len + n) * 2 + 16;
		lg->cells = realloc(lg->cells, sizeof(VTCell) * (size_t)lg->cap);
		if (lg->cells == NULL)
			abort();
	}
	memcpy(lg->cells + lg->len, c, sizeof(VTCell) * (size_t)n);
	lg->len += n;
}

/* a part of a picture among its cells */
static int holdsPicture(const Logical *lg)
{
	int i;

	for (i = 0; i < lg->len; i++)
		if (lg->cells[i].image)
			return 1;
	return 0;
}

typedef struct {
	VTLine *rows;
	int count, cap;
} RowList;

static VTLine *addRow(RowList *rl, int cols)
{
	if (rl->count == rl->cap) {
		rl->cap = rl->cap * 2 + 64;
		rl->rows = realloc(rl->rows, sizeof(VTLine) * (size_t)rl->cap);
		if (rl->rows == NULL)
			abort();
	}
	initLine(&rl->rows[rl->count], cols);
	return &rl->rows[rl->count++];
}

/*
 * Main screen resize with reflow: the scrollback and the screen are
 * joined into logical lines (rows marked as wrapped continue on the next
 * one), cut again at the new width, and the cursor stays on the same
 * character. Rows above the screen go back to the scrollback.
 *
 * A line editor (the shell's) reading writes its prompt and its line again
 * when told of the new size, and counts on the rows they had before: from
 * the cursor's it clears them upwards (or only that one), knowing nothing
 * of the reflow. So they are not reflowed: they are left empty, as many as
 * they were, the cursor on the last one, on rows of their own (an output
 * without a line break at its end was on the same row, and would go).
 */
typedef struct {
	int from, col;	/* where the line editor's text begins: the row (the scrollback's counted), the column */
	int to;	/* its last row */
	int rows;	/* the rows it was told to have */
} Prompt;

static VTLine *lineAt(VT *vt, int i)
{
	return i < vt->sbCount ? &vt->sb[(vt->sbHead + i) % vt->sbCap] : &vt->mainScreen[i - vt->sbCount];
}

/* the text of the line editor around the cursor; 0: none reads */
static int findPrompt(VT *vt, int rows, Prompt *p)
{
	int cur = vt->sbCount + vt->y, last = vt->sbCount + vt->rows - 1, i;

	if (!vt->prompted || vt->altActive)
		return 0;
	p->from = cur;
	if (vt->redrawing)
		/* where it was put by the last resize, whatever it wrote since */
		while (p->from > 0 && !lineAt(vt, p->from)->mark)
			p->from--;
	if (!vt->redrawing || !lineAt(vt, p->from)->mark)
		for (p->from = cur; p->from > 0 && !lineAt(vt, p->from)->mark && lineAt(vt, p->from - 1)->wrapped; )
			p->from--;
	p->col = lineAt(vt, p->from)->mark ? lineAt(vt, p->from)->mark - 1 : 0;
	if (p->col > vt->cols || (p->from == cur && vt->x + vt->wrapNext < p->col))
		return 0;
	for (p->to = cur; p->to < last && lineAt(vt, p->to)->wrapped; )
		p->to++;
	if (p->col > 0) {
		/* it thinks it began at the left side */
		p->rows = ((cur - p->from) * vt->cols + vt->x - p->col) / vt->cols + 1;
	} else {
		/* empty rows over it: it wrote lower than it might; all empty: not written again yet */
		for (i = p->from; i <= cur && lineUsed(lineAt(vt, i), vt->cols) == 0; )
			i++;
		p->rows = cur - (i > cur ? p->from : i) + 1;
	}
	if (p->rows > rows)
		p->rows = rows;
	return 1;
}

static void reflowMain(VT *vt, int cols, int rows)
{
	Logical *lines = NULL;
	int nLines = 0, capLines = 0, keep, i, prevWrapped = 0;
	int curLine = 0, curOff = 0, curRow = 0, curCol = 0, curWrapNext = 0, start;
	RowList out = { NULL, 0, 0 };
	Prompt prompt;
	int editing = findPrompt(vt, rows, &prompt), markLine = -1;

	/* the rows below the cursor that hold nothing are not content */
	keep = vt->y + 1;
	for (i = vt->rows - 1; i > vt->y; i--)
		if (lineUsed(&vt->mainScreen[i], vt->cols) || vt->mainScreen[i].wrapped) {
			keep = i + 1;
			break;
		}
	for (i = 0; i < vt->sbCount + keep; i++) {
		int onScreen = i >= vt->sbCount;
		VTLine *l = onScreen ? &vt->mainScreen[i - vt->sbCount] : &vt->sb[(vt->sbHead + i) % vt->sbCap];
		int n = l->wrapped ? (l->wrapped < l->width ? l->wrapped : l->width) : lineUsed(l, l->width);

		if (editing && i >= prompt.from && i <= prompt.to) {
			int k;

			if (i > prompt.from)
				continue;
			/* what was before it on its row, then its rows, empty */
			if (prompt.col > 0 && prevWrapped && nLines > 0)
				appendCells(&lines[nLines - 1], l->cells, prompt.col);
			lines = realloc(lines, sizeof(Logical) * (size_t)(nLines + prompt.rows + 1));
			if (lines == NULL)
				abort();
			capLines = nLines + prompt.rows + 1;
			if (prompt.col > 0 && !(prevWrapped && nLines > 0)) {
				memset(&lines[nLines++], 0, sizeof(Logical));
				appendCells(&lines[nLines - 1], l->cells, prompt.col);
			}
			markLine = nLines;
			for (k = 0; k < prompt.rows; k++)
				memset(&lines[nLines++], 0, sizeof(Logical));
			curLine = nLines - 1;
			curOff = 0;
			prevWrapped = 0;
			continue;
		}
		if (nLines == 0 || !prevWrapped) {
			if (nLines == capLines) {
				capLines = capLines * 2 + 64;
				lines = realloc(lines, sizeof(Logical) * (size_t)capLines);
				if (lines == NULL)
					abort();
			}
			memset(&lines[nLines++], 0, sizeof(Logical));
		}
		if (onScreen && i - vt->sbCount == vt->y) {
			curLine = nLines - 1;
			curOff = lines[curLine].len + vt->x + (vt->wrapNext ? 1 : 0);
		}
		appendCells(&lines[nLines - 1], l->cells, n);
		prevWrapped = l->wrapped;
	}

	/* cut every logical line at the new width; one holding a picture is not cut, else the
	 * picture would be torn in strips: it stays on its row, wider than the screen, the part
	 * past the right side hidden until the window is wide enough again */
	for (i = 0; i < nLines; i++) {
		Logical *lg = &lines[i];
		int pos = 0, c = 0, whole = holdsPicture(lg);
		VTLine *row = addRow(&out, cols);

		if (whole && lg->len > cols)
			resizeLine(row, lg->len);
		if (i == markLine)
			row->mark = 1;
		while (pos < lg->len) {
			VTCell *cell = &lg->cells[pos];
			int w = (cell->attr & VT_WIDE) ? 2 : 1;

			if (cell->attr & VT_WIDE_CONT) {	/* half of a character cut before */
				pos++;
				continue;
			}
			if (c + w > cols && !whole) {
				row->wrapped = c;	/* a wide character may leave the last cell empty */
				row = addRow(&out, cols);
				c = 0;
			}
			if (i == curLine && pos == curOff) {
				curRow = out.count - 1;
				curCol = c;
			}
			row->cells[c] = *cell;
			if (w == 2 && pos + 1 < lg->len)
				row->cells[c + 1] = lg->cells[pos + 1];
			c += w;
			pos += w;
		}
		if (i == curLine && curOff >= lg->len) {
			/* the cursor after the text: same distance from its end */
			int col = c + (curOff - lg->len);

			curRow = out.count - 1;
			if (whole && col >= cols)
				col = cols;	/* at the right side: the row is not cut */
			while (col > cols) {
				row->wrapped = cols;
				row = addRow(&out, cols);
				curRow = out.count - 1;
				col -= cols;
			}
			if (col == cols) {
				col = cols - 1;
				curWrapNext = 1;
			}
			curCol = col;
		}
		free(lg->cells);
	}
	free(lines);

	/* the last rows go on the screen, with the cursor on it */
	start = out.count > rows ? out.count - rows : 0;
	if (curRow < start)
		start = curRow;
	for (i = 0; i < vt->sbCap; i++) {
		free(vt->sb[i].cells);
		vt->sb[i].cells = NULL;
		vt->sb[i].width = 0;
	}
	vt->sbHead = 0;
	vt->sbCount = 0;
	if (vt->sbUnlimited)
		growScrollback(vt, start);
	for (i = (start > vt->sbCap ? start - vt->sbCap : 0); i < start; i++) {
		vt->sb[vt->sbCount++] = out.rows[i];
		out.rows[i].cells = NULL;
	}
	for (i = 0; i < vt->rows; i++)
		free(vt->mainScreen[i].cells);
	free(vt->mainScreen);
	vt->mainScreen = xmalloc(sizeof(VTLine) * (size_t)rows);
	for (i = 0; i < rows; i++) {
		if (start + i < out.count && start + i < curRow + rows) {
			vt->mainScreen[i] = out.rows[start + i];
			out.rows[start + i].cells = NULL;
		} else {
			initLine(&vt->mainScreen[i], cols);
		}
	}
	for (i = 0; i < out.count; i++)
		free(out.rows[i].cells);
	free(out.rows);
	vt->x = curCol;
	vt->y = curRow - start;
	vt->wrapNext = curWrapNext;
	vt->redrawing = editing;
}

/* the row a line editor writing its prompt again keeps under: the text above is not its */
static int promptTop(VT *vt)
{
	int y;

	if (vt->redrawing && !vt->altActive)
		for (y = vt->y; y >= 0; y--)
			if (vt->mainScreen[y].mark)
				return y;
	return -1;
}

/*
 * A line editor writing its prompt again may clear the whole screen when
 * its rows were more than it could tell: the text above goes to the
 * scrollback instead, and what was left there of the prompt goes.
 */
static void clearForPrompt(VT *vt)
{
	int y, i;

	for (y = vt->rows - 1; y >= 0 && !vt->mainScreen[y].mark; y--)
		;
	if (y > 0) {
		scrollUp(vt, 0, vt->rows - 1, y);
	} else if (y < 0) {
		for (i = vt->sbCount - 1; i >= 0 && !lineAt(vt, i)->mark; i--)
			;
		if (i >= 0)
			vt->sbCount = i;
	}
}

void vt_user_input(VT *vt)
{
	vt->promptPending = 0;
	vt->redrawing = 0;
}

void vt_resize(VT *vt, int cols, int rows)
{
	int shift;

	if (cols < 2)
		cols = 2;
	if (rows < 1)
		rows = 1;
	if (cols == vt->cols && rows == vt->rows)
		return;

	if (!vt->altActive) {
		int wrapNext;

		reflowMain(vt, cols, rows);
		wrapNext = vt->wrapNext;
		vt->altScreen = resizeScreen(vt->altScreen, vt->rows, cols, rows);
		finishResize(vt, cols, rows);
		vt->wrapNext = wrapNext;
		return;
	}

	/* the main screen under the alternate one, with the cursor it will have back */
	{
		int x = vt->x, y = vt->y, wrapNext = vt->wrapNext;

		vt->x = vt->saved[0].x;
		vt->y = vt->saved[0].y;
		vt->wrapNext = vt->saved[0].wrapNext;
		reflowMain(vt, cols, rows);
		vt->saved[0].x = vt->x;
		vt->saved[0].y = vt->y;
		vt->saved[0].wrapNext = vt->wrapNext;
		vt->x = x;
		vt->y = y;
		vt->wrapNext = wrapNext;
	}
	/* the alternate one is not reflowed: its program draws it again */
	if (vt->y >= rows) {
		shift = vt->y - rows + 1;
		scrollUp(vt, 0, vt->rows - 1, shift);
		vt->y -= shift;
	}
	vt->altScreen = resizeScreen(vt->altScreen, vt->rows, cols, rows);
	finishResize(vt, cols, rows);
}

/* ------------------------------------------------------------------ */
/* Queries                                                            */
/* ------------------------------------------------------------------ */

int vt_cols(VT *vt) { return vt->cols; }
int vt_rows(VT *vt) { return vt->rows; }
int vt_app_cursor(VT *vt) { return vt->m.appCursor; }
int vt_app_keypad(VT *vt) { return vt->m.appKeypad; }
int vt_alt_screen(VT *vt) { return vt->altActive; }

int vt_synchronized(VT *vt) { return vt->m.sync; }

int vt_key_flags(VT *vt)
{
	int s = vt->altActive != 0;

	return vt->nKeyFlags[s] ? vt->keyFlags[s][vt->nKeyFlags[s] - 1] : 0;
}
int vt_bracketed_paste(VT *vt) { return vt->m.bracketed; }
int vt_mouse_mode(VT *vt) { return vt->m.mouse; }
int vt_mouse_sgr(VT *vt) { return vt->m.mouseSgr; }
int vt_pointer_shape(VT *vt) { return vt->nPointer > 0 ? vt->pointer[vt->nPointer - 1] : VT_POINTER_NONE; }
int vt_focus_events(VT *vt) { return vt->m.focusEvents; }
int vt_reverse_video(VT *vt) { return vt->m.reverse; }
int vt_cursor_blink(VT *vt) { return vt->m.cursorBlink; }
int vt_cursor_style(VT *vt) { return vt->m.cursorStyle; }
const char *vt_title(VT *vt) { return vt->title; }

int vt_scrollback_count(VT *vt)
{
	return vt->altActive ? 0 : vt->sbCount;
}

unsigned long vt_lines_scrolled(VT *vt)
{
	return vt->scrolled;
}

VTLine *vt_line(VT *vt, int row)
{
	if (row >= 0)
		return row < vt->rows ? &vt->screen[row] : NULL;
	if (vt->altActive || -row > vt->sbCount)
		return NULL;
	return &vt->sb[(vt->sbHead + vt->sbCount + row) % vt->sbCap];
}

void vt_cursor(VT *vt, int *x, int *y, int *visible)
{
	*x = vt->x;
	*y = vt->y;
	*visible = vt->m.cursorVisible;
}

void vt_clear_dirty(VT *vt)
{
	int i;

	for (i = 0; i < vt->rows; i++)
		vt->screen[i].dirty = 0;
}

int vt_any_dirty(VT *vt)
{
	int i;

	for (i = 0; i < vt->rows; i++)
		if (vt->screen[i].dirty)
			return 1;
	return 0;
}

void vt_mark_all_dirty(VT *vt)
{
	int i;

	for (i = 0; i < vt->rows; i++)
		vt->screen[i].dirty = 1;
}

/* ------------------------------------------------------------------ */
/* Output helpers                                                     */
/* ------------------------------------------------------------------ */

static void reply(VT *vt, const char *s)
{
	if (vt->cb.write)
		vt->cb.write(vt->cb.data, s, strlen(s));
}

static void moveTo(VT *vt, int x, int y)
{
	int minY = vt->m.origin ? vt->top : 0, maxY = vt->m.origin ? vt->bottom : vt->rows - 1;

	dirty(vt, vt->y);
	vt->x = x < 0 ? 0 : (x >= vt->cols ? vt->cols - 1 : x);
	vt->y = y < minY ? minY : (y > maxY ? maxY : y);
	vt->wrapNext = 0;
	dirty(vt, vt->y);
}

/* absolute position honouring origin mode */
static void moveToOrigin(VT *vt, int x, int y)
{
	moveTo(vt, x, vt->m.origin ? y + vt->top : y);
}

static void lineFeed(VT *vt)
{
	dirty(vt, vt->y);
	if (vt->y == vt->bottom)
		scrollUp(vt, vt->top, vt->bottom, 1);
	else if (vt->y < vt->rows - 1)
		vt->y++;
	vt->wrapNext = 0;
	dirty(vt, vt->y);
}

static void reverseIndex(VT *vt)
{
	dirty(vt, vt->y);
	if (vt->y == vt->top)
		scrollDown(vt, vt->top, vt->bottom, 1);
	else if (vt->y > 0)
		vt->y--;
	vt->wrapNext = 0;
	dirty(vt, vt->y);
}

static void eraseCells(VT *vt, int y, int x0, int x1)
{
	VTLine *l = L(vt, y);
	int x;

	if (x0 < 0)
		x0 = 0;
	if (x1 >= vt->cols)	/* to the end: the part of a picture past the screen too */
		x1 = l->width;
	for (x = x0; x < x1; x++) {
		l->cells[x].ch = 0;
		l->cells[x].fg = VT_DEFAULT_FG;
		l->cells[x].ul = VT_DEFAULT_FG;
		l->cells[x].bg = vt->bg;
		l->cells[x].attr = 0;
		l->cells[x].link = 0;
		l->cells[x].image = 0;
		l->cells[x].comb = 0;
	}
	/* half of a wide character left at the edges */
	if (x0 > 0 && (l->cells[x0 - 1].attr & VT_WIDE))
		l->cells[x0 - 1].ch = 0, l->cells[x0 - 1].attr &= (uint16_t)~VT_WIDE;
	if (x1 < l->width && (l->cells[x1].attr & VT_WIDE_CONT))
		l->cells[x1].ch = 0, l->cells[x1].attr &= (uint16_t)~VT_WIDE_CONT;
	l->dirty = 1;
}

static uint32_t decGraphics(uint32_t c)
{
	static const uint16_t table[32] = {
		0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1,	/* ` a b c d e f g */
		0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c, 0x23ba,	/* h i j k l m n o */
		0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c,	/* p q r s t u v w */
		0x2502, 0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3, 0x00b7, 0x0020	/* x y z { | } ~ DEL */
	};

	if (c >= 0x60 && c <= 0x7e)
		return table[c - 0x60];
	if (c == 0x5f)
		return ' ';
	return c;
}

static void putChar(VT *vt, uint32_t c)
{
	int w;
	VTLine *l;

	if (vt->g[vt->gl] == '0' && c < 0x80)
		c = decGraphics(c);
	w = vt_wcwidth(c);
	if (w == 0) {
		/* a combining mark goes over the character before the cursor */
		int px = vt->wrapNext ? vt->x : vt->x - 1;

		l = L(vt, vt->y);
		if (px > 0 && (l->cells[px].attr & VT_WIDE_CONT))
			px--;
		if (px >= 0 && l->cells[px].ch && l->cells[px].comb == 0 && c >= 0x300) {
			l->cells[px].comb = c;
			l->dirty = 1;
		}
		return;
	}
	if (w < 0)
		return;
	if (vt->wrapNext && vt->m.autowrap) {
		L(vt, vt->y)->wrapped = vt->cols;
		vt->x = 0;
		lineFeed(vt);
	}
	vt->wrapNext = 0;
	if (w == 2 && vt->x == vt->cols - 1) {
		if (!vt->m.autowrap)
			return;
		eraseCells(vt, vt->y, vt->x, vt->cols);
		L(vt, vt->y)->wrapped = vt->cols - 1;	/* its last cell is not text */
		vt->x = 0;
		lineFeed(vt);
	}
	l = L(vt, vt->y);
	if (vt->promptPending && !vt->altActive) {
		vt->promptPending = 0;
		vt->prompted = 1;
	}
	if (vt->m.insert) {
		memmove(&l->cells[vt->x + w], &l->cells[vt->x],
			sizeof(VTCell) * (size_t)(vt->cols - vt->x - w));
	}
	/* overwriting half of a wide character clears the other half */
	if ((l->cells[vt->x].attr & VT_WIDE_CONT) && vt->x > 0)
		l->cells[vt->x - 1].ch = 0, l->cells[vt->x - 1].attr &= (uint16_t)~VT_WIDE;
	if ((l->cells[vt->x + w - 1].attr & VT_WIDE) && vt->x + w < vt->cols)
		l->cells[vt->x + w].ch = 0, l->cells[vt->x + w].attr &= (uint16_t)~VT_WIDE_CONT;

	l->cells[vt->x].ch = c;
	l->cells[vt->x].fg = vt->fg;
	l->cells[vt->x].ul = vt->ul;
	l->cells[vt->x].bg = vt->bg;
	l->cells[vt->x].attr = (uint16_t)(vt->attr | vt->shellMarks | (w == 2 ? VT_WIDE : 0));
	vt->shellMarks = 0;
	l->cells[vt->x].link = (uint16_t)vt->link;
	l->cells[vt->x].image = 0;
	l->cells[vt->x].comb = 0;
	if (w == 2) {
		l->cells[vt->x + 1].ch = 0;
		l->cells[vt->x + 1].fg = vt->fg;
		l->cells[vt->x + 1].ul = vt->ul;
		l->cells[vt->x + 1].bg = vt->bg;
		l->cells[vt->x + 1].attr = (uint16_t)(vt->attr | VT_WIDE_CONT);
		l->cells[vt->x + 1].link = (uint16_t)vt->link;
		l->cells[vt->x + 1].image = 0;
		l->cells[vt->x + 1].comb = 0;
	}
	l->dirty = 1;
	vt->lastChar = c;
	vt->x += w;
	if (vt->x >= vt->cols) {
		vt->x = vt->cols - 1;
		vt->wrapNext = vt->m.autowrap;
	}
}

static void saveCursor(VT *vt)
{
	SavedCursor *s = &vt->saved[vt->altActive];

	s->x = vt->x;
	s->y = vt->y;
	s->fg = vt->fg;
	s->ul = vt->ul;
	s->bg = vt->bg;
	s->attr = vt->attr;
	s->origin = vt->m.origin;
	s->wrapNext = vt->wrapNext;
	memcpy(s->g, vt->g, 4);
	s->gl = vt->gl;
}

static void restoreCursor(VT *vt)
{
	SavedCursor *s = &vt->saved[vt->altActive];

	vt->fg = s->fg;
	vt->ul = s->ul;
	vt->bg = s->bg;
	vt->attr = s->attr;
	vt->m.origin = s->origin;
	memcpy(vt->g, s->g, 4);
	vt->gl = s->gl;
	moveTo(vt, s->x, s->y);
	vt->wrapNext = s->wrapNext;
}

static void setAltScreen(VT *vt, int on, int clear)
{
	if (on == vt->altActive)
		return;
	vt->altActive = on;
	vt->screen = on ? vt->altScreen : vt->mainScreen;
	if (on && clear) {
		int y;

		for (y = 0; y < vt->rows; y++) {
			blankCells(vt->altScreen[y].cells, vt->altScreen[y].width, vt->bg);
			vt->altScreen[y].wrapped = 0;
		}
	}
	vt_mark_all_dirty(vt);
}

/* ------------------------------------------------------------------ */
/* CSI                                                                */
/* ------------------------------------------------------------------ */

static int param(VT *vt, int i, int def)
{
	if (i >= vt->nparams || vt->params[i] <= 0)
		return def;
	return vt->params[i];
}

static uint32_t extendedColor(VT *vt, int *i)
{
	int k = *i + 1;

	if (k >= vt->nparams)
		return VT_DEFAULT_FG;
	if (vt->params[k] == 5 && k + 1 < vt->nparams) {
		*i = k + 1;
		return (uint32_t)(vt->params[k + 1] & 0xff);
	}
	if (vt->params[k] == 2) {
		/* 38;2;r;g;b or 38:2:cs:r:g:b */
		int start = k + 1;

		if (vt->colon[k + 1 < MAX_PARAMS ? k + 1 : k] && k + 4 < vt->nparams && vt->colon[k + 4])
			start = k + 2;
		if (start + 2 < vt->nparams) {
			*i = start + 2;
			return VT_RGB(vt->params[start] & 0xff, vt->params[start + 1] & 0xff,
				      vt->params[start + 2] & 0xff);
		}
		*i = vt->nparams;
	}
	return VT_DEFAULT_FG;
}

/* SGR 4:style; 0 none, others as VT_UL_SINGLE... plus one */
static void underline(VT *vt, int style)
{
	vt->attr &= (uint16_t)~(VT_UNDERLINE | VT_UL_MASK);
	if (style >= 1 && style <= 5)
		vt->attr |= (uint16_t)(VT_UNDERLINE | (unsigned)(style - 1) << VT_UL_SHIFT);
}

static void sgr(VT *vt)
{
	int i;

	if (vt->nparams == 0) {
		vt->fg = VT_DEFAULT_FG;
		vt->bg = VT_DEFAULT_BG;
		vt->ul = VT_DEFAULT_FG;
		vt->attr = 0;
		return;
	}
	for (i = 0; i < vt->nparams; i++) {
		int p = vt->params[i] < 0 ? 0 : vt->params[i];

		switch (p) {
		case 0:
			vt->fg = VT_DEFAULT_FG;
			vt->bg = VT_DEFAULT_BG;
			vt->ul = VT_DEFAULT_FG;
			vt->attr = 0;
			break;
		case 1: vt->attr |= VT_BOLD; break;
		case 2: vt->attr |= VT_DIM; break;
		case 3: vt->attr |= VT_ITALIC; break;
		case 4:
			/* 4:0 none, 4:1 single, 4:2 double, 4:3 curly, 4:4 dotted, 4:5 dashed */
			if (i + 1 < vt->nparams && vt->colon[i + 1])
				underline(vt, vt->params[++i]);
			else
				underline(vt, 1);
			break;
		case 5:
		case 6: vt->attr |= VT_BLINK; break;
		case 7: vt->attr |= VT_REVERSE; break;
		case 8: vt->attr |= VT_INVISIBLE; break;
		case 9: vt->attr |= VT_STRIKE; break;
		case 21: underline(vt, 2); break;
		case 22: vt->attr &= (uint16_t)~(VT_BOLD | VT_DIM); break;
		case 23: vt->attr &= (uint16_t)~VT_ITALIC; break;
		case 24: underline(vt, 0); break;
		case 25: vt->attr &= (uint16_t)~VT_BLINK; break;
		case 27: vt->attr &= (uint16_t)~VT_REVERSE; break;
		case 28: vt->attr &= (uint16_t)~VT_INVISIBLE; break;
		case 29: vt->attr &= (uint16_t)~VT_STRIKE; break;
		case 38: vt->fg = extendedColor(vt, &i); break;
		case 39: vt->fg = VT_DEFAULT_FG; break;
		case 48: {
			uint32_t c = extendedColor(vt, &i);

			vt->bg = c == VT_DEFAULT_FG ? VT_DEFAULT_BG : c;
			break;
		}
		case 49: vt->bg = VT_DEFAULT_BG; break;
		case 58: vt->ul = extendedColor(vt, &i); break;
		case 59: vt->ul = VT_DEFAULT_FG; break;
		default:
			if (p >= 30 && p <= 37)
				vt->fg = (uint32_t)(p - 30);
			else if (p >= 40 && p <= 47)
				vt->bg = (uint32_t)(p - 40);
			else if (p >= 90 && p <= 97)
				vt->fg = (uint32_t)(p - 90 + 8);
			else if (p >= 100 && p <= 107)
				vt->bg = (uint32_t)(p - 100 + 8);
			break;
		}
	}
}

static void setMode(VT *vt, int on)
{
	int i;

	for (i = 0; i < vt->nparams; i++) {
		int p = vt->params[i];

		if (vt->priv == '?') {
			switch (p) {
			case 1: vt->m.appCursor = on; break;
			case 5:
				vt->m.reverse = on;
				vt_mark_all_dirty(vt);
				break;
			case 6:
				vt->m.origin = on;
				moveToOrigin(vt, 0, 0);
				break;
			case 7: vt->m.autowrap = on; break;
			case 12: vt->m.cursorBlink = on; break;
			case 25:
				vt->m.cursorVisible = on;
				dirty(vt, vt->y);
				break;
			case 9:
			case 1000:
			case 1002:
			case 1003: vt->m.mouse = on ? p : VT_MOUSE_NONE; break;
			case 1004: vt->m.focusEvents = on; break;
			case 1006: vt->m.mouseSgr = on; break;
			case 66: vt->m.appKeypad = on; break;
			case 47:
			case 1047:
				if (!on && p == 1047 && vt->altActive) {
					int y;

					for (y = 0; y < vt->rows; y++)
						blankCells(vt->altScreen[y].cells, vt->altScreen[y].width, VT_DEFAULT_BG);
				}
				setAltScreen(vt, on, 0);
				break;
			case 1048:
				if (on)
					saveCursor(vt);
				else
					restoreCursor(vt);
				break;
			case 1049:
				if (on) {
					saveCursor(vt);
					setAltScreen(vt, 1, 1);
					/* the alternate screen starts with the saved position */
					vt->saved[1] = vt->saved[0];
				} else {
					setAltScreen(vt, 0, 0);
					restoreCursor(vt);
				}
				break;
			case 2026: vt->m.sync = on; break;
			case 2004:
				vt->m.bracketed = on;
				vt->prompted = vt->redrawing = 0;
				vt->promptPending = on && !vt->altActive;
				if (on && !vt->altActive)
					L(vt, vt->y)->mark = vt->x + 1 + (vt->wrapNext ? 1 : 0);
				break;
			default: break;
			}
		} else if (vt->priv == 0) {
			if (p == 4)
				vt->m.insert = on;
			else if (p == 20)
				vt->m.lnm = on;
		}
	}
}

static void deviceStatus(VT *vt)
{
	char buf[64];

	if (vt->priv != 0 && vt->priv != '?')
		return;
	switch (param(vt, 0, 0)) {
	case 5:
		reply(vt, "\033[0n");
		break;
	case 6:
		snprintf(buf, sizeof(buf), "\033[%s%d;%dR", vt->priv == '?' ? "?" : "",
			 (vt->m.origin ? vt->y - vt->top : vt->y) + 1, vt->x + 1);
		reply(vt, buf);
		break;
	default:
		break;
	}
}

/*
 * DECRQM, CSI ? n $ p (a DEC mode) or CSI n $ p (an ANSI one): answered
 * CSI ? n ; state $ y, state 1 set, 2 reset, 0 not known
 */
static void requestMode(VT *vt)
{
	int n = param(vt, 0, 0), state = 0;
	char buf[48];

	if (vt->priv == '?') {
		switch (n) {
		case 1: state = vt->m.appCursor; break;
		case 5: state = vt->m.reverse; break;
		case 6: state = vt->m.origin; break;
		case 7: state = vt->m.autowrap; break;
		case 12: state = vt->m.cursorBlink; break;
		case 25: state = vt->m.cursorVisible; break;
		case 9: case 1000: case 1002: case 1003: state = vt->m.mouse == n; break;
		case 1004: state = vt->m.focusEvents; break;
		case 1006: state = vt->m.mouseSgr; break;
		case 66: state = vt->m.appKeypad; break;
		case 47: case 1047: case 1049: state = vt->altActive != 0; break;
		case 2004: state = vt->m.bracketed; break;
		case 2026: state = vt->m.sync; break;
		default: state = -1; break;
		}
	} else if (vt->priv == 0) {
		state = n == 4 ? vt->m.insert : n == 20 ? vt->m.lnm : -1;
	} else {
		return;
	}
	snprintf(buf, sizeof(buf), "\033[%s%d;%d$y", vt->priv == '?' ? "?" : "", n,
		 state < 0 ? 0 : state ? 1 : 2);
	reply(vt, buf);
}

/* CSI > flags u (pushed), CSI < n u (n popped), CSI = flags ; mode u (set,
 * added, taken away), CSI ? u (asked): the kitty keyboard protocol */
static void keyProtocol(VT *vt)
{
	int s = vt->altActive != 0, *n = &vt->nKeyFlags[s], *f = vt->keyFlags[s];
	int flags = param(vt, 0, 0) & VT_KEYS_ALL, k, mode;
	char buf[32];

	switch (vt->priv) {
	case '>':
		if (*n == KEY_STACK) {	/* full: the oldest goes */
			memmove(f, f + 1, sizeof(int) * (KEY_STACK - 1));
			(*n)--;
		}
		f[(*n)++] = flags;
		break;
	case '<':
		k = param(vt, 0, 1);
		*n = k >= *n ? 0 : *n - k;
		break;
	case '=':
		mode = param(vt, 1, 1);
		if (*n == 0)
			f[(*n)++] = 0;
		k = f[*n - 1];
		f[*n - 1] = mode == 1 ? flags : mode == 2 ? (k | flags) : mode == 3 ? (k & ~flags) : k;
		break;
	case '?':
		snprintf(buf, sizeof(buf), "\033[?%du", vt_key_flags(vt));
		reply(vt, buf);
		break;
	}
}

/*
 * XTSMGRAPHICS, CSI ? item ; action ; value S: read (1) or the most
 * there may be (4) of the color registers (item 1) and of a sixel's size
 * (item 2): the answer CSI ? item ; 0 ; values S; anything else 3 (fails)
 */
static void cellPixels(VT *vt, int *cw, int *ch);

static void graphicsAttributes(VT *vt)
{
	int item = param(vt, 0, 0), action = param(vt, 1, 0);
	char buf[64];

	if (item == 1 && (action == 1 || action == 4)) {
		snprintf(buf, sizeof(buf), "\033[?1;0;%dS", 1024);
	} else if (item == 2 && (action == 1 || action == 4)) {
		int cw, ch, w, h;

		cellPixels(vt, &cw, &ch);
		w = action == 4 ? MAX_SIXEL : vt->cols * cw;
		h = action == 4 ? MAX_SIXEL : vt->rows * ch;
		snprintf(buf, sizeof(buf), "\033[?2;0;%d;%dS", w < MAX_SIXEL ? w : MAX_SIXEL, h < MAX_SIXEL ? h : MAX_SIXEL);
	} else {
		snprintf(buf, sizeof(buf), "\033[?%d;%dS", item, item == 1 || item == 2 ? 3 : 1);
	}
	reply(vt, buf);
}

/*
 * A program's text as the window and the session may take it: valid
 * UTF-8 (what is not, the bytes of a picture sent by cat, as U+FFFD), its
 * control characters left out. A new string.
 */
static char *cleanText(const char *str)
{
	const unsigned char *s = (const unsigned char *)str;
	char *out = xmalloc(strlen(str) * 3 + 1), *d = out;

	while (*s) {
		int n = *s < 0x80 ? 1 : (*s & 0xe0) == 0xc0 ? 2 : (*s & 0xf0) == 0xe0 ? 3 : (*s & 0xf8) == 0xf0 ? 4 : 0;
		uint32_t cp = n == 1 ? *s : n == 2 ? (*s & 0x1fu) : n == 3 ? (*s & 0x0fu) : (*s & 0x07u);
		int k;

		for (k = 1; k < n && (s[k] & 0xc0) == 0x80; k++)
			cp = cp << 6 | (s[k] & 0x3fu);
		if (n == 0 || k < n || (n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) ||
		    cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
			memcpy(d, "\xef\xbf\xbd", 3);	/* U+FFFD for the bytes that are no character */
			d += 3;
			s += k > 1 ? k : 1;
			continue;
		}
		if (cp >= 0x20 && cp != 0x7f && !(cp >= 0x80 && cp < 0xa0)) {
			memcpy(d, s, (size_t)n);
			d += n;
		}
		s += n;
	}
	*d = 0;
	return out;
}

static void setTitle(VT *vt, const char *s)
{
	free(vt->title);
	vt->title = cleanText(s);
	if (vt->cb.title)
		vt->cb.title(vt->cb.data, vt->title);
}

/*
 * XTWINOPS, CSI n t: the title pushed (22) and brought back (23), the
 * sizes told (14 the text area in pixels, 16 a cell, 18 in characters);
 * those that move, resize or raise the window are left to its manager
 */
static void windowOp(VT *vt)
{
	int op = param(vt, 0, 0), w = 0, h = 0, cw = 0, ch = 0, which = param(vt, 1, 0);
	char buf[64];

	switch (op) {
	case 22:
		if (which == 1)
			break;	/* the icon's title alone: not kept */
		if (vt->nTitles == TITLE_STACK) {	/* full: the oldest goes */
			free(vt->titles[0]);
			memmove(vt->titles, vt->titles + 1, sizeof(vt->titles[0]) * (TITLE_STACK - 1));
			vt->nTitles--;
		}
		vt->titles[vt->nTitles++] = xstrdup(vt->title ? vt->title : "");
		break;
	case 23:
		if (which == 1 || vt->nTitles == 0)
			break;
		vt->nTitles--;
		setTitle(vt, vt->titles[vt->nTitles]);
		free(vt->titles[vt->nTitles]);
		break;
	case 14:
	case 16:
		if (vt->cb.pixelSize == NULL)
			break;
		vt->cb.pixelSize(vt->cb.data, &w, &h, &cw, &ch);
		if (op == 14)
			snprintf(buf, sizeof(buf), "\033[4;%d;%dt", h, w);
		else
			snprintf(buf, sizeof(buf), "\033[6;%d;%dt", ch, cw);
		reply(vt, buf);
		break;
	case 18:
		snprintf(buf, sizeof(buf), "\033[8;%d;%dt", vt->rows, vt->cols);
		reply(vt, buf);
		break;
	default:
		break;
	}
}

static void csiDispatch(VT *vt, char final)
{
	int n = param(vt, 0, 1), y;
	VTLine *l = L(vt, vt->y);

	if (vt->inter == ' ' && final == 'q') {	/* DECSCUSR */
		vt->m.cursorStyle = param(vt, 0, 0);
		dirty(vt, vt->y);
		return;
	}
	if (vt->inter == '!' && final == 'p') {	/* DECSTR soft reset */
		vt->m.insert = vt->m.origin = vt->m.appCursor = vt->m.appKeypad = 0;
		vt->m.autowrap = vt->m.cursorVisible = 1;
		vt->top = 0;
		vt->bottom = vt->rows - 1;
		vt->fg = VT_DEFAULT_FG;
		vt->bg = VT_DEFAULT_BG;
		vt->ul = VT_DEFAULT_FG;
		vt->link = 0;
		vt->attr = 0;
		return;
	}
	if (vt->inter == '$' && final == 'p') {	/* DECRQM */
		requestMode(vt);
		return;
	}
	if (vt->inter != 0)
		return;

	switch (final) {
	case '@':	/* ICH */
		if (n > vt->cols - vt->x)
			n = vt->cols - vt->x;
		memmove(&l->cells[vt->x + n], &l->cells[vt->x], sizeof(VTCell) * (size_t)(vt->cols - vt->x - n));
		eraseCells(vt, vt->y, vt->x, vt->x + n);
		break;
	case 'A': {
		int top = promptTop(vt), to = vt->y - n;

		if (to < vt->top && vt->y >= vt->top)
			to = vt->top;
		moveTo(vt, vt->x, to < top ? top : to);
		break;
	}
	case 'B':
	case 'e': moveTo(vt, vt->x, vt->y + n > vt->bottom && vt->y <= vt->bottom ? vt->bottom : vt->y + n); break;
	case 'C':
	case 'a': moveTo(vt, vt->x + n, vt->y); break;
	case 'D': moveTo(vt, vt->x - n, vt->y); break;
	case 'E': moveTo(vt, 0, vt->y + n > vt->bottom && vt->y <= vt->bottom ? vt->bottom : vt->y + n); break;
	case 'F': moveTo(vt, 0, vt->y - n < vt->top && vt->y >= vt->top ? vt->top : vt->y - n); break;
	case 'G':
	case '`': moveTo(vt, n - 1, vt->y); break;
	case 'H':
	case 'f': moveToOrigin(vt, param(vt, 1, 1) - 1, param(vt, 0, 1) - 1); break;
	case 'I':	/* CHT */
		while (n-- > 0) {
			int x = vt->x + 1;

			while (x < vt->cols - 1 && !vt->tabs[x])
				x++;
			moveTo(vt, x, vt->y);
		}
		break;
	case 'Z':	/* CBT */
		while (n-- > 0) {
			int x = vt->x - 1;

			while (x > 0 && !vt->tabs[x])
				x--;
			moveTo(vt, x, vt->y);
		}
		break;
	case 'J':
		switch (param(vt, 0, 0)) {
		case 0:
			eraseCells(vt, vt->y, vt->x, vt->cols);
			l->wrapped = 0;
			for (y = vt->y + 1; y < vt->rows; y++) {
				eraseCells(vt, y, 0, vt->cols);
				L(vt, y)->wrapped = L(vt, y)->mark = 0;
			}
			break;
		case 1:
			eraseCells(vt, vt->y, 0, vt->x + 1);
			for (y = 0; y < vt->y; y++)
				eraseCells(vt, y, 0, vt->cols);
			break;
		case 2:
			if (vt->redrawing && !vt->altActive)
				clearForPrompt(vt);
			for (y = 0; y < vt->rows; y++) {
				eraseCells(vt, y, 0, vt->cols);
				L(vt, y)->wrapped = L(vt, y)->mark = 0;
			}
			if (vt->redrawing && !vt->altActive)
				L(vt, 0)->mark = 1;
			break;
		case 3:
			vt->sbCount = 0;
			vt_mark_all_dirty(vt);
			break;
		}
		break;
	case 'K':
		switch (param(vt, 0, 0)) {
		case 0: eraseCells(vt, vt->y, vt->x, vt->cols); break;
		case 1: eraseCells(vt, vt->y, 0, vt->x + 1); break;
		case 2: eraseCells(vt, vt->y, 0, vt->cols); break;
		}
		if (param(vt, 0, 0) != 1)
			l->wrapped = 0;	/* its end is gone: it goes on no more */
		break;
	case 'L':	/* IL */
		if (vt->y >= vt->top && vt->y <= vt->bottom) {
			scrollDown(vt, vt->y, vt->bottom, n);
			vt->x = 0;
		}
		break;
	case 'M':	/* DL */
		if (vt->y >= vt->top && vt->y <= vt->bottom) {
			int saveAlt = vt->altActive;

			/* deleted lines never go to the scrollback */
			vt->altActive = 1;
			scrollUp(vt, vt->y, vt->bottom, n);
			vt->altActive = saveAlt;
			vt->x = 0;
		}
		break;
	case 'P':	/* DCH */
		if (n > vt->cols - vt->x)
			n = vt->cols - vt->x;
		memmove(&l->cells[vt->x], &l->cells[vt->x + n], sizeof(VTCell) * (size_t)(vt->cols - vt->x - n));
		eraseCells(vt, vt->y, vt->cols - n, vt->cols);
		break;
	case 'S':
		if (vt->priv == '?')
			graphicsAttributes(vt);
		else if (vt->priv == 0)
			scrollUp(vt, vt->top, vt->bottom, n);
		break;
	case 'T':
		if (vt->priv == 0)
			scrollDown(vt, vt->top, vt->bottom, n);
		break;
	case 'X': eraseCells(vt, vt->y, vt->x, vt->x + n); break;
	case 'b':	/* REP */
		if (vt->lastChar)
			while (n-- > 0)
				putChar(vt, vt->lastChar);
		break;
	case 'c':
		if (vt->priv == '>')
			reply(vt, "\033[>85;95;0c");	/* as rxvt-unicode: programs tuned for it stay so */
		else if (vt->priv == 0)
			reply(vt, DA1);
		break;
	case 't':
		if (vt->priv == 0)
			windowOp(vt);
		break;
	case 'q':
		if (vt->priv == '>' && param(vt, 0, 0) == 0)	/* XTVERSION */
			reply(vt, "\033P>|wterm " WTERM_VERSION "\033\\");
		break;
	case 'd': moveToOrigin(vt, vt->x, n - 1); break;
	case 'g':
		if (param(vt, 0, 0) == 0)
			vt->tabs[vt->x] = 0;
		else if (param(vt, 0, 0) == 3)
			memset(vt->tabs, 0, (size_t)vt->cols);
		break;
	case 'h': setMode(vt, 1); break;
	case 'l': setMode(vt, 0); break;
	case 'm':
		if (vt->priv == 0)
			sgr(vt);
		break;
	case 'n': deviceStatus(vt); break;
	case 'r':
		if (vt->priv == 0) {
			int top = param(vt, 0, 1) - 1, bottom = param(vt, 1, vt->rows) - 1;

			if (bottom >= vt->rows)
				bottom = vt->rows - 1;
			if (top < bottom) {
				vt->top = top;
				vt->bottom = bottom;
				moveToOrigin(vt, 0, 0);
			}
		}
		break;
	case 's':
		if (vt->priv == 0)
			saveCursor(vt);
		break;
	case 'u':
		if (vt->priv == 0)
			restoreCursor(vt);
		else
			keyProtocol(vt);
		break;
	default:
		break;	/* t (window ops) and the rest: ignored */
	}
}

/* ------------------------------------------------------------------ */
/* OSC                                                                */
/* ------------------------------------------------------------------ */

static void oscPut(VT *vt, char c)
{
	if (vt->oscLen == vt->oscCap) {
		char *bigger;

		if (vt->oscCap >= MAX_OSC) {
			vt->oscOverflow = 1;
			return;
		}
		bigger = realloc(vt->osc, vt->oscCap * 2 + 1);
		if (bigger == NULL) {
			vt->oscOverflow = 1;
			return;
		}
		vt->osc = bigger;
		vt->oscCap *= 2;
	}
	vt->osc[vt->oscLen++] = c;
}

static int base64Value(unsigned char c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+')
		return 62;
	if (c == '/')
		return 63;
	return -1;
}

/* decoded in place (the text is never longer than its base64); -1: not base64 */
static long base64Decode(char *s)
{
	unsigned long bits = 0;
	int nbits = 0;
	long n = 0;
	char *in;

	for (in = s; *in && *in != '='; in++) {
		int v = base64Value((unsigned char)*in);

		if (v < 0)
			return -1;
		bits = (bits << 6) | (unsigned)v;
		nbits += 6;
		if (nbits >= 8) {
			nbits -= 8;
			s[n++] = (char)((bits >> nbits) & 0xff);
		}
	}
	for (; *in == '='; in++)
		;
	if (*in)
		return -1;
	s[n] = 0;
	return n;
}

/*
 * OSC 52 ; <selections> ; <base64>: c the clipboard, p the primary, s
 * (and none named) the clipboard as well; the others (cut buffers 0-7, q)
 * do not exist here. "?" would read them back to the program: refused, as
 * any program in the terminal could read what was copied elsewhere.
 */
static void oscClipboard(VT *vt, char *s)
{
	char *data = strchr(s, ';'), *w;
	int clip = 0, primary = 0;
	long len;

	if (data == NULL || vt->cb.clipboard == NULL || vt->oscOverflow)
		return;
	*data++ = 0;
	if (strcmp(data, "?") == 0)
		return;
	for (w = s; *w; w++) {
		if (*w == 'c' || *w == 's')
			clip = 1;
		else if (*w == 'p')
			primary = 1;
	}
	if (*s == 0)
		clip = 1;
	if ((!clip && !primary) || (len = base64Decode(data)) <= 0)
		return;
	if (clip)
		vt->cb.clipboard(vt->cb.data, 'c', data, (size_t)len);
	if (primary)
		vt->cb.clipboard(vt->cb.data, 'p', data, (size_t)len);
}

/* the answer to OSC which ; index ; ? (index < 0: none written) */
static void colorReply(VT *vt, int which, int index)
{
	unsigned short rgb[3];
	char buf[64];

	if (vt->cb.getColor == NULL || !vt->cb.getColor(vt->cb.data, which, index < 0 ? 0 : index, rgb))
		return;
	if (index >= 0)
		snprintf(buf, sizeof(buf), "\033]%d;%d;rgb:%04x/%04x/%04x%s", which, index, rgb[0], rgb[1], rgb[2],
			 vt->oscST ? "\033\\" : "\007");
	else
		snprintf(buf, sizeof(buf), "\033]%d;rgb:%04x/%04x/%04x%s", which, rgb[0], rgb[1], rgb[2],
			 vt->oscST ? "\033\\" : "\007");
	reply(vt, buf);
}

static void setColor(VT *vt, int which, int index, const char *spec)
{
	if (vt->cb.setColor)
		vt->cb.setColor(vt->cb.data, which, index, spec);
	vt_mark_all_dirty(vt);
}

/*
 * OSC 4 ; index ; spec ... (the palette), OSC 10 ; spec ; spec ... (the
 * text, then the background, the cursor: xterm's run of the dynamic
 * colors), a spec of ? asked; OSC 104 ; index ... (none: all), 110, 111,
 * 112 back to the configured ones
 */
static int colorOSC(VT *vt, int code, char *s)
{
	char *tok, *save = NULL;
	int index;

	if (s == NULL && code != 104 && (code < 110 || code > 112))
		return code == 4 || (code >= 10 && code <= 12);	/* nothing asked or set */
	if (code == 4) {
		for (tok = strtok_r(s, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
			char *spec = strtok_r(NULL, ";", &save);

			index = atoi(tok);
			if (spec == NULL || index < 0 || index > 255)
				break;
			if (strcmp(spec, "?") == 0)
				colorReply(vt, VT_COLOR_PALETTE, index);
			else
				setColor(vt, VT_COLOR_PALETTE, index, spec);
		}
		return 1;
	}
	if (code >= 10 && code <= 12) {
		for (tok = strtok_r(s, ";", &save); tok && code <= 12; tok = strtok_r(NULL, ";", &save), code++) {
			if (strcmp(tok, "?") == 0)
				colorReply(vt, code, -1);
			else
				setColor(vt, code, 0, tok);
		}
		return 1;
	}
	if (code == 104) {
		if (s == NULL || *s == 0) {
			for (index = 0; index < 256; index++)
				setColor(vt, VT_COLOR_PALETTE, index, NULL);
		} else {
			for (tok = strtok_r(s, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
				index = atoi(tok);
				if (index >= 0 && index <= 255)
					setColor(vt, VT_COLOR_PALETTE, index, NULL);
			}
		}
		return 1;
	}
	if (code >= 110 && code <= 112) {
		setColor(vt, code - 100, 0, NULL);
		return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* OSC 8 links                                                        */
/* ------------------------------------------------------------------ */

static unsigned linkHashOf(const char *id, const char *uri)
{
	unsigned h = 2166136261u;

	for (; *id; id++)
		h = (h ^ (unsigned char)*id) * 16777619u;
	h = (h ^ 0xff) * 16777619u;
	for (; *uri; uri++)
		h = (h ^ (unsigned char)*uri) * 16777619u;
	return h % LINK_BUCKETS;
}

static void markLines(VT *vt, VTLine *l, int n)
{
	int i, x;

	for (i = 0; i < n; i++)
		for (x = 0; l[i].cells && x < l[i].width; x++)
			if (l[i].cells[x].link)
				vt->links[l[i].cells[x].link - 1].mark = 1;
}

/* the links no cell shows any more are dropped, their slots free */
static void collectLinks(VT *vt)
{
	int i;

	for (i = 0; i < vt->nLinks; i++)
		vt->links[i].mark = 0;
	markLines(vt, vt->mainScreen, vt->rows);
	markLines(vt, vt->altScreen, vt->rows);
	for (i = 0; i < vt->sbCount; i++)
		markLines(vt, &vt->sb[(vt->sbHead + i) % vt->sbCap], 1);
	if (vt->link)
		vt->links[vt->link - 1].mark = 1;
	memset(vt->linkHash, 0, sizeof(vt->linkHash));
	vt->freeLink = 0;
	for (i = vt->nLinks - 1; i >= 0; i--) {
		struct VTLink *k = &vt->links[i];

		if (!k->mark) {
			free(k->id);
			free(k->uri);
			k->id = k->uri = NULL;
			k->next = vt->freeLink;
			vt->freeLink = i + 1;
		} else {
			unsigned h = linkHashOf(k->id, k->uri);

			k->next = vt->linkHash[h];
			vt->linkHash[h] = i + 1;
		}
	}
}

/* the number of the link of this id and address, a new one if none; 0: no room */
static unsigned linkFor(VT *vt, const char *id, const char *uri)
{
	unsigned h = linkHashOf(id, uri);
	int i;
	struct VTLink *k;

	for (i = vt->linkHash[h]; i; i = vt->links[i - 1].next)
		if (strcmp(vt->links[i - 1].uri, uri) == 0 && strcmp(vt->links[i - 1].id, id) == 0)
			return (unsigned)i;
	if (vt->freeLink == 0 && vt->nLinks == MAX_LINKS) {
		collectLinks(vt);
		h = linkHashOf(id, uri);
	}
	if (vt->freeLink) {
		i = vt->freeLink;
		vt->freeLink = vt->links[i - 1].next;
	} else if (vt->nLinks < MAX_LINKS) {
		if (vt->nLinks == vt->capLinks) {
			int cap = vt->capLinks ? vt->capLinks * 2 : 64;
			struct VTLink *n = realloc(vt->links, sizeof(*n) * (size_t)cap);

			if (n == NULL)
				return 0;
			vt->links = n;
			vt->capLinks = cap;
		}
		i = ++vt->nLinks;
	} else {
		return 0;
	}
	k = &vt->links[i - 1];
	k->id = xstrdup(id);
	k->uri = xstrdup(uri);
	k->mark = 0;
	k->next = vt->linkHash[h];
	vt->linkHash[h] = i;
	return (unsigned)i;
}

/* the addresses a click may open: the web, mail, files of this computer */
static int linkAllowed(const char *uri)
{
	static const char *const schemes[] = { "http://", "https://", "ftp://", "mailto:" };
	size_t i;

	for (i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++)
		if (strncasecmp(uri, schemes[i], strlen(schemes[i])) == 0)
			return uri[strlen(schemes[i])] != 0;
	if (strncasecmp(uri, "file://", 7) == 0) {
		const char *host = uri + 7, *slash = strchr(host, '/');
		char name[256];
		size_t n = slash ? (size_t)(slash - host) : strlen(host);

		if (slash == NULL)
			return 0;
		if (n == 0 || (n == 9 && strncasecmp(host, "localhost", 9) == 0))
			return 1;
		if (gethostname(name, sizeof(name)) == 0) {
			name[sizeof(name) - 1] = 0;
			return strlen(name) == n && strncasecmp(host, name, n) == 0;
		}
	}
	return 0;
}

/* OSC 8 ; params ; uri: the cells written after it are the link; an empty uri ends it */
static void oscLink(VT *vt, char *s)
{
	char *uri = strchr(s, ';'), *id = "", *p, *save = NULL;

	vt->link = 0;
	if (uri == NULL)
		return;
	*uri++ = 0;
	if (*uri == 0 || !linkAllowed(uri))
		return;
	/* params: key=value pairs separated by ':'; only id counts */
	for (p = strtok_r(s, ":", &save); p; p = strtok_r(NULL, ":", &save))
		if (strncmp(p, "id=", 3) == 0)
			id = p + 3;
	vt->link = linkFor(vt, id, uri);
}

const char *vt_cwd(VT *vt)
{
	return vt->cwd;
}

static int hexDigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = (char)(c | 0x20);
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* OSC 7 ; file://host/path: the shell's folder, if on this computer */
static void oscCwd(VT *vt, const char *uri)
{
	const char *p;
	char *d;

	if (!linkAllowed(uri) || strncasecmp(uri, "file://", 7) != 0)
		return;
	p = strchr(uri + 7, '/');
	free(vt->cwd);
	vt->cwd = d = xmalloc(strlen(p) + 1);
	for (; *p; p++) {
		if (*p == '%' && hexDigit(p[1]) >= 0 && hexDigit(p[2]) >= 0) {
			*d++ = (char)(hexDigit(p[1]) << 4 | hexDigit(p[2]));
			p += 2;
		} else {
			*d++ = *p;
		}
	}
	*d = 0;
}

/* OSC 133 ; A (a prompt begins), C (the output of a command): marked on the next cell written */
static void oscShell(VT *vt, const char *s)
{
	if (*s == 'A')
		vt->shellMarks |= VT_PROMPT_START;
	else if (*s == 'C')
		vt->shellMarks |= VT_OUTPUT_START;
}

/*
 * OSC 9 ; body (not 9 ; n ; ..., the other uses of OSC 9: progress...),
 * OSC 777 ; notify ; title ; body
 */
static void oscNotify(VT *vt, int code, char *s)
{
	char *body;

	if (vt->cb.notify == NULL)
		return;
	if (code == 9) {
		const char *p = s;

		while (*p >= '0' && *p <= '9')
			p++;
		if (p > s && (*p == ';' || *p == 0))
			return;	/* 9;4;state;progress and the like: not a message */
		body = cleanText(s);
		vt->cb.notify(vt->cb.data, NULL, body);
		free(body);
	} else if (strncmp(s, "notify;", 7) == 0) {
		s += 7;
		char *title, *text;

		body = strchr(s, ';');
		if (body)
			*body++ = 0;
		title = cleanText(s);
		text = cleanText(body ? body : "");
		vt->cb.notify(vt->cb.data, title, text);
		free(title);
		free(text);
	}
}

const char *vt_link_uri(VT *vt, unsigned link)
{
	if (link == 0 || link > (unsigned)vt->nLinks)
		return NULL;
	return vt->links[link - 1].uri;
}

/* a pointer's name, as CSS and the cursor themes give them; one not known: the default arrow */
static int pointerShape(const char *name, size_t len)
{
	static const struct {
		const char *name;
		int shape;
	} names[] = {
		{ "default", VT_POINTER_DEFAULT }, { "left_ptr", VT_POINTER_DEFAULT }, { "arrow", VT_POINTER_DEFAULT },
		{ "top_left_arrow", VT_POINTER_DEFAULT },
		{ "text", VT_POINTER_TEXT }, { "xterm", VT_POINTER_TEXT }, { "ibeam", VT_POINTER_TEXT },
		{ "vertical-text", VT_POINTER_TEXT },
		{ "pointer", VT_POINTER_HAND }, { "hand", VT_POINTER_HAND }, { "hand1", VT_POINTER_HAND },
		{ "hand2", VT_POINTER_HAND },
		{ "move", VT_POINTER_MOVE }, { "fleur", VT_POINTER_MOVE }, { "grab", VT_POINTER_MOVE },
		{ "grabbing", VT_POINTER_MOVE }, { "all-scroll", VT_POINTER_MOVE },
		{ "ew-resize", VT_POINTER_RESIZE_H }, { "col-resize", VT_POINTER_RESIZE_H },
		{ "e-resize", VT_POINTER_RESIZE_H }, { "w-resize", VT_POINTER_RESIZE_H },
		{ "sb_h_double_arrow", VT_POINTER_RESIZE_H },
		{ "ns-resize", VT_POINTER_RESIZE_V }, { "row-resize", VT_POINTER_RESIZE_V },
		{ "n-resize", VT_POINTER_RESIZE_V }, { "s-resize", VT_POINTER_RESIZE_V },
		{ "sb_v_double_arrow", VT_POINTER_RESIZE_V },
		{ "wait", VT_POINTER_WAIT }, { "watch", VT_POINTER_WAIT }, { "progress", VT_POINTER_WAIT },
		{ "crosshair", VT_POINTER_CROSSHAIR }, { "cross", VT_POINTER_CROSSHAIR },
		{ "tcross", VT_POINTER_CROSSHAIR }, { "cell", VT_POINTER_CROSSHAIR },
		{ "not-allowed", VT_POINTER_NOT_ALLOWED }, { "no-drop", VT_POINTER_NOT_ALLOWED },
		{ "crossed_circle", VT_POINTER_NOT_ALLOWED }
	};
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (strlen(names[i].name) == len && strncmp(names[i].name, name, len) == 0)
			return names[i].shape;
	return VT_POINTER_DEFAULT;
}

/*
 * OSC 22 ; [=|>|<] name[,name...]: the pointer's shape over the cells. A
 * name alone or after = replaces the one in force, > pushes it, < goes back
 * to the one pushed before; an empty name: the terminal chooses again. Of a
 * list the first name. A query (?) is not answered.
 */
static void oscPointer(VT *vt, const char *s)
{
	char op = '=';
	size_t len;

	if (*s == '=' || *s == '>' || *s == '<')
		op = *s++;
	if (*s == '?')
		return;
	if (op == '<') {
		if (vt->nPointer > 0)
			vt->nPointer--;
		return;
	}
	len = strcspn(s, ",");
	if (op == '=' && vt->nPointer > 0)
		vt->nPointer--;
	if (len == 0) {
		if (op == '=')
			vt->nPointer = 0;
		return;
	}
	if (vt->nPointer == POINTER_STACK)	/* the oldest dropped */
		memmove(vt->pointer, vt->pointer + 1, --vt->nPointer);
	vt->pointer[vt->nPointer++] = (unsigned char)pointerShape(s, len);
}

static void oscDispatch(VT *vt)
{
	char *s = vt->osc, *semi;
	int code;

	s[vt->oscLen] = 0;
	semi = strchr(s, ';');
	if (semi == NULL) {	/* OSC 104, 110... alone */
		colorOSC(vt, atoi(s), NULL);
		return;
	}
	*semi = 0;
	code = atoi(s);
	s = semi + 1;
	if (colorOSC(vt, code, s))
		return;
	if (code == 52) {
		oscClipboard(vt, s);
		return;
	}
	if (code == 8) {
		oscLink(vt, s);
		return;
	}
	if (code == 7) {
		oscCwd(vt, s);
		return;
	}
	if (code == 133) {
		oscShell(vt, s);
		return;
	}
	if (code == 22) {
		oscPointer(vt, s);
		return;
	}
	if (code == 9 || code == 777) {
		oscNotify(vt, code, s);
		return;
	}
	/* a title as long as before the clipboard needed more */
	if (strlen(s) > OSC_START)
		s[OSC_START] = 0;
	if (code == 0 || code == 2)
		setTitle(vt, s);
	if ((code == 0 || code == 1) && vt->cb.iconTitle)
		vt->cb.iconTitle(vt->cb.data, s);
}

/* ------------------------------------------------------------------ */
/* ESC                                                                */
/* ------------------------------------------------------------------ */

static void escDispatch(VT *vt, unsigned char c)
{
	switch (c) {
	case '[':
		vt->state = ST_CSI;
		vt->nparams = 0;
		vt->priv = 0;
		vt->inter = 0;
		memset(vt->params, 0, sizeof(vt->params));
		memset(vt->colon, 0, sizeof(vt->colon));
		vt->params[0] = -1;
		return;
	case ']':
		vt->state = ST_OSC;
		vt->oscLen = 0;
		vt->oscOverflow = 0;
		if (vt->oscCap > OSC_START) {	/* back to its size after a long clipboard */
			char *smaller = realloc(vt->osc, OSC_START + 1);

			if (smaller) {
				vt->osc = smaller;
				vt->oscCap = OSC_START;
			}
		}
		return;
	case 'P':
		vt->dcsLen = 0;
		vt->dcsOverflow = 0;
		vt->state = ST_DCS;
		return;
	case '_':
		vt->apcLen = 0;
		vt->apcOverflow = 0;
		vt->state = ST_APC;
		return;
	case 'X':
	case '^':
		vt->state = ST_STRING;
		return;
	case '(':
	case ')':
	case '*':
	case '+':
	case '#':
	case '%':
		vt->inter = (char)c;
		vt->state = ST_ESC_INTER;
		return;
	case '7': saveCursor(vt); break;
	case '8': restoreCursor(vt); break;
	case 'D': lineFeed(vt); break;
	case 'E':
		vt->x = 0;
		lineFeed(vt);
		break;
	case 'H': vt->tabs[vt->x] = 1; break;
	case 'M': reverseIndex(vt); break;
	case 'c': vt_reset(vt); break;
	case '=': vt->m.appKeypad = 1; break;
	case '>': vt->m.appKeypad = 0; break;
	case 'Z': reply(vt, DA1); break;
	default: break;
	}
	vt->state = ST_GROUND;
}

static void escInterDispatch(VT *vt, unsigned char c)
{
	switch (vt->inter) {
	case '(': vt->g[0] = (char)c; break;
	case ')': vt->g[1] = (char)c; break;
	case '*': vt->g[2] = (char)c; break;
	case '+': vt->g[3] = (char)c; break;
	case '#':
		if (c == '8') {	/* DECALN: fill with E */
			int x, y;

			for (y = 0; y < vt->rows; y++)
				for (x = 0; x < vt->cols; x++) {
					VTCell *cell = &vt->screen[y].cells[x];

					cell->ch = 'E';
					cell->fg = VT_DEFAULT_FG;
					cell->ul = VT_DEFAULT_FG;
					cell->bg = VT_DEFAULT_BG;
					cell->attr = 0;
					cell->link = 0;
					cell->image = 0;
					cell->comb = 0;
				}
			vt_mark_all_dirty(vt);
		}
		break;
	default:
		break;
	}
	vt->state = ST_GROUND;
}

/* ------------------------------------------------------------------ */
/* The parser                                                         */
/* ------------------------------------------------------------------ */

static void control(VT *vt, unsigned char c)
{
	switch (c) {
	case 7:
		if (vt->cb.bell)
			vt->cb.bell(vt->cb.data);
		break;
	case 8:
		if (vt->x > 0)
			moveTo(vt, vt->x - 1, vt->y);
		else
			vt->wrapNext = 0;
		break;
	case 9: {
		int x = vt->x + 1;

		while (x < vt->cols - 1 && !vt->tabs[x])
			x++;
		moveTo(vt, x, vt->y);
		break;
	}
	case 10:
	case 11:
	case 12:
		if (vt->m.lnm)
			vt->x = 0;
		lineFeed(vt);
		break;
	case 13:
		moveTo(vt, 0, vt->y);
		break;
	case 14: vt->gl = 1; break;
	case 15: vt->gl = 0; break;
	default: break;
	}
}

static void ground(VT *vt, unsigned char c)
{
	if (vt->utf8Left > 0) {
		if ((c & 0xc0) == 0x80) {
			vt->utf8 = (vt->utf8 << 6) | (c & 0x3f);
			if (--vt->utf8Left == 0)
				putChar(vt, vt->utf8 > 0x10ffff ? 0xfffd : vt->utf8);
			return;
		}
		vt->utf8Left = 0;
		putChar(vt, 0xfffd);
	}
	if (c < 0x80) {
		putChar(vt, c);
	} else if ((c & 0xe0) == 0xc0) {
		vt->utf8 = c & 0x1f;
		vt->utf8Left = 1;
	} else if ((c & 0xf0) == 0xe0) {
		vt->utf8 = c & 0x0f;
		vt->utf8Left = 2;
	} else if ((c & 0xf8) == 0xf0) {
		vt->utf8 = c & 0x07;
		vt->utf8Left = 3;
	} else {
		putChar(vt, 0xfffd);
	}
}

/* ------------------------------------------------------------------ */
/* Pictures (sixel)                                                   */
/* ------------------------------------------------------------------ */

const uint32_t *vt_image(VT *vt, unsigned image, int *width, int *height, int *cellWidth, int *cellHeight)
{
	struct VTImage *im;

	if (image == 0 || image > (unsigned)vt->nImages || vt->images[image - 1].pixels == NULL)
		return NULL;
	im = &vt->images[image - 1];
	*width = im->width;
	*height = im->height;
	*cellWidth = im->cellWidth;
	*cellHeight = im->cellHeight;
	return im->pixels;
}

/* every line, the screens' and the scrollback's */
static void eachLine(VT *vt, void (*fn)(VT *, VTLine *, void *), void *data)
{
	int i;

	for (i = 0; i < vt->rows; i++) {
		fn(vt, &vt->mainScreen[i], data);
		fn(vt, &vt->altScreen[i], data);
	}
	for (i = 0; i < vt->sbCount; i++)
		fn(vt, &vt->sb[(vt->sbHead + i) % vt->sbCap], data);
}

static void markImages(VT *vt, VTLine *l, void *data)
{
	int x;

	(void)data;
	for (x = 0; l->cells && x < l->width; x++)
		if (l->cells[x].image)
			vt->images[l->cells[x].image - 1].mark = 1;
}

/* the cells that showed a picture dropped show none */
static void unlinkImage(VT *vt, VTLine *l, void *data)
{
	unsigned id = *(unsigned *)data;
	int x;

	(void)vt;
	for (x = 0; l->cells && x < l->width; x++)
		if (l->cells[x].image == id) {
			l->cells[x].image = 0;
			l->dirty = 1;
		}
}

static void dropImage(VT *vt, int i)
{
	vt->imageBytes -= sizeof(uint32_t) * (size_t)vt->images[i].width * (size_t)vt->images[i].height;
	free(vt->images[i].pixels);
	vt->images[i].pixels = NULL;
}

/* the pictures no cell shows any more dropped; True: some were */
static int collectImages(VT *vt)
{
	int i, freed = 0;

	for (i = 0; i < vt->nImages; i++)
		vt->images[i].mark = 0;
	eachLine(vt, markImages, NULL);
	for (i = 0; i < vt->nImages; i++)
		if (vt->images[i].pixels && !vt->images[i].mark) {
			dropImage(vt, i);
			freed = 1;
		}
	return freed;
}

/* the oldest picture dropped, the cells that show it emptied; False: none */
static int dropOldestImage(VT *vt)
{
	int i, oldest = -1;
	unsigned id;

	for (i = 0; i < vt->nImages; i++)
		if (vt->images[i].pixels && (oldest < 0 || vt->images[i].serial < vt->images[oldest].serial))
			oldest = i;
	if (oldest < 0)
		return 0;
	id = (unsigned)oldest + 1;
	eachLine(vt, unlinkImage, &id);
	dropImage(vt, oldest);
	return 1;
}

/* a picture kept (pixels taken): its number, 0 when there is no room (pixels freed) */
static unsigned addImage(VT *vt, uint32_t *pixels, int width, int height, int cellWidth, int cellHeight,
			 unsigned kittyId)
{
	size_t bytes = sizeof(uint32_t) * (size_t)width * (size_t)height;
	int i;

	if (bytes > MAX_IMAGE_BYTES) {
		free(pixels);
		return 0;
	}
	if (vt->imageBytes + bytes > MAX_IMAGE_BYTES)
		collectImages(vt);
	while (vt->imageBytes + bytes > MAX_IMAGE_BYTES && dropOldestImage(vt))
		;
	for (i = 0; i < vt->nImages && vt->images[i].pixels; i++)
		;
	if (i == vt->nImages && vt->nImages == MAX_IMAGES && collectImages(vt))
		for (i = 0; i < vt->nImages && vt->images[i].pixels; i++)
			;
	if (i == vt->nImages) {
		if (vt->nImages == MAX_IMAGES) {
			free(pixels);
			return 0;
		}
		if (vt->nImages == vt->capImages) {
			int cap = vt->capImages ? vt->capImages * 2 : 16;
			struct VTImage *n = realloc(vt->images, sizeof(*n) * (size_t)cap);

			if (n == NULL) {
				free(pixels);
				return 0;
			}
			vt->images = n;
			vt->capImages = cap;
		}
		vt->nImages++;
	}
	vt->images[i].pixels = pixels;
	vt->images[i].width = width;
	vt->images[i].height = height;
	vt->images[i].cellWidth = cellWidth;
	vt->images[i].cellHeight = cellHeight;
	vt->images[i].serial = ++vt->imageSerial;
	vt->images[i].kittyId = kittyId;
	vt->images[i].mark = 0;
	vt->imageBytes += bytes;
	return (unsigned)i + 1;
}

/* the size of a cell in pixels, as the view tells it */
static void cellPixels(VT *vt, int *cw, int *ch)
{
	int w = 0, h = 0;

	*cw = *ch = 0;
	if (vt->cb.pixelSize)
		vt->cb.pixelSize(vt->cb.data, &w, &h, cw, ch);
	if (*cw < 1 || *ch < 1) {
		*cw = 10;
		*ch = 20;
	}
}

/*
 * The picture at the cursor, its cells holding it (the text under them
 * erased), from the cursor's column, scrolled as text is. The cursor
 * then: a sixel's on the row after it, at that column; the kitty
 * protocol's after its last column, on its last row; STILL where it was
 * (the rows below the screen not drawn).
 */
static void placeImage(VT *vt, uint32_t *pixels, int width, int height, unsigned kittyId, int mode)
{
	int cw, ch, cols, rows, r, c, x0 = vt->x, y0 = vt->y;
	unsigned id;

	cellPixels(vt, &cw, &ch);
	id = addImage(vt, pixels, width, height, cw, ch, kittyId);
	if (id == 0)
		return;
	cols = (width + cw - 1) / cw;
	rows = (height + ch - 1) / ch;
	vt->wrapNext = 0;
	for (r = 0; r < rows; r++) {
		VTLine *l;

		if (r > 0) {
			if (mode == PLACE_STILL) {
				if (++vt->y >= vt->rows)
					break;
			} else {
				lineFeed(vt);
			}
		}
		l = L(vt, vt->y);
		for (c = 0; c < cols && x0 + c < vt->cols; c++) {
			VTCell *cell = &l->cells[x0 + c];

			blankCells(cell, 1, VT_DEFAULT_BG);
			cell->image = (uint16_t)id;
			cell->tile = (uint32_t)r << 16 | (uint32_t)c;
		}
		l->dirty = 1;
	}
	if (mode == PLACE_SIXEL) {
		lineFeed(vt);
		vt->x = x0;
	} else if (mode == PLACE_KITTY) {
		vt->x = x0 + cols < vt->cols ? x0 + cols : vt->cols - 1;
	} else {
		vt->x = x0;
		vt->y = y0;
	}
}

/* DCS P1 ; P2 ; P3 q: P2 1 leaves the pixels not drawn transparent, else the background */
static void startSixel(VT *vt)
{
	int p[3] = { 0, 0, 0 }, n = 0;
	unsigned short rgb[3] = { 0, 0, 0 };
	uint32_t background = 0xff000000u;
	const char *s;

	for (s = vt->dcs; *s && *s != 'q' && n < 3; s++) {
		if (*s == ';')
			n++;
		else if (*s >= '0' && *s <= '9')
			p[n] = p[n] * 10 + (*s - '0');
	}
	if (p[1] != 1 && vt->cb.getColor && vt->cb.getColor(vt->cb.data, VT_COLOR_BG, 0, rgb))
		background = 0xff000000u | (uint32_t)(rgb[0] >> 8) << 16 | (uint32_t)(rgb[1] >> 8) << 8 | (rgb[2] >> 8);
	sixel_free(vt->sixel);
	vt->sixel = sixel_new(p[1] == 1, background, MAX_SIXEL, MAX_SIXEL);
	vt->state = vt->sixel ? ST_SIXEL : ST_GROUND;
}

static void finishSixel(VT *vt)
{
	int w, h;
	uint32_t *pixels = sixel_finish(vt->sixel, &w, &h);

	vt->sixel = NULL;
	if (pixels)
		placeImage(vt, pixels, w, h, 0, PLACE_SIXEL);
}

/* ------------------------------------------------------------------ */
/* The kitty graphics protocol (APC G)                               */
/* ------------------------------------------------------------------ */

static void kittyParse(KittyCmd *k, char *keys)
{
	char *tok, *save = NULL;

	memset(k, 0, sizeof(*k));
	k->a = 't';
	k->t = 'd';
	k->f = 32;
	k->d = 'a';
	for (tok = strtok_r(keys, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		char key = tok[0];
		const char *val = tok[1] == '=' ? tok + 2 : "";
		int n = atoi(val);

		switch (key) {
		case 'a': k->a = val[0]; break;
		case 't': k->t = val[0]; break;
		case 'o': k->o = val[0]; break;
		case 'd': k->d = val[0]; break;
		case 'f': k->f = n; break;
		case 's': k->s = n; break;
		case 'v': k->v = n; break;
		case 'i': k->i = n; break;
		case 'I': k->I = n; break;
		case 'p': k->p = n; break;
		case 'm': k->m = n; break;
		case 'q': k->q = n; break;
		case 'c': k->c = n; break;
		case 'r': k->r = n; break;
		case 'C': k->C = n; break;
		case 'x': k->x = n; break;
		case 'y': k->y = n; break;
		case 'w': k->w = n; break;
		case 'h': k->h = n; break;
		default: break;
		}
	}
}

/* the answer: ESC _ G i=id[,I=n][,p=id] ; message ESC \ (quiet: q=1 no OK, q=2 nothing) */
static void kittyReply(VT *vt, const KittyCmd *k, unsigned id, const char *message)
{
	char buf[256];
	int n, ok = strcmp(message, "OK") == 0;

	if ((id == 0 && k->I == 0) || k->q >= 2 || (ok && k->q == 1))
		return;
	n = snprintf(buf, sizeof(buf), "\033_G");
	if (id)
		n += snprintf(buf + n, sizeof(buf) - (size_t)n, "i=%u", id);
	if (k->I)
		n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%sI=%d", id ? "," : "", k->I);
	if (k->p)
		n += snprintf(buf + n, sizeof(buf) - (size_t)n, ",p=%d", k->p);
	snprintf(buf + n, sizeof(buf) - (size_t)n, ";%s\033\\", message);
	reply(vt, buf);
}

static struct VTKitty *kittyFind(VT *vt, unsigned id)
{
	int i;

	for (i = 0; i < vt->nKitty; i++)
		if (vt->kitty[i].id == id)
			return &vt->kitty[i];
	return NULL;
}

static void kittyForget(VT *vt, int i)
{
	free(vt->kitty[i].pixels);
	vt->kitty[i] = vt->kitty[--vt->nKitty];
}

/* an image transmitted kept by its id (one of that id replaced), the oldest going when too many */
static void kittyKeep(VT *vt, unsigned id, uint32_t *pixels, int w, int h)
{
	struct VTKitty *k = kittyFind(vt, id);
	size_t bytes = 0;
	int i, oldest;

	if (k) {
		free(k->pixels);
	} else {
		if (vt->nKitty == KITTY_STORED)
			kittyForget(vt, 0);
		k = &vt->kitty[vt->nKitty++];
	}
	k->id = id;
	k->pixels = pixels;
	k->width = w;
	k->height = h;
	k->serial = ++vt->imageSerial;
	for (;;) {
		bytes = 0;
		oldest = -1;
		for (i = 0; i < vt->nKitty; i++) {
			bytes += sizeof(uint32_t) * (size_t)vt->kitty[i].width * (size_t)vt->kitty[i].height;
			if (vt->kitty[i].id != id && (oldest < 0 || vt->kitty[i].serial < vt->kitty[oldest].serial))
				oldest = i;
		}
		if (bytes <= MAX_IMAGE_BYTES / 2 || oldest < 0)
			break;
		kittyForget(vt, oldest);
	}
}

/* the bytes of a file named by the payload: t=f any, t=t one of the protocol's temporary files (removed after) */
static unsigned char *kittyReadFile(const char *path, char medium, size_t *len)
{
	FILE *f;
	unsigned char *data;
	long size;

	if (medium == 't' && strstr(path, "tty-graphics-protocol") == NULL)
		return NULL;
	f = fopen(path, "rb");
	if (f == NULL)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 || (size_t)size > MAX_IMAGE_BYTES / 2 ||
	    fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	data = malloc((size_t)size);
	if (data && fread(data, 1, (size_t)size, f) != (size_t)size) {
		free(data);
		data = NULL;
	}
	fclose(f);
	if (data && medium == 't')
		remove(path);
	*len = (size_t)size;
	return data;
}

/* the pixels of the data (premultiplied ARGB), or the error the program is told */
static uint32_t *kittyDecode(VT *vt, const KittyCmd *k, unsigned char *data, size_t len, int *w, int *h,
			     const char **error)
{
	unsigned char *raw = data, *inflated = NULL;
	uint32_t *pixels;
	size_t n, i, bpp = k->f == 24 ? 3 : 4;

	*error = "EINVAL:bad format";
	if (k->f != 24 && k->f != 32 && k->f != 100)
		return NULL;
	if (k->f != 100 && (k->s <= 0 || k->v <= 0 || k->s > MAX_SIXEL || k->v > MAX_SIXEL)) {
		*error = "EINVAL:no size";
		return NULL;
	}
	if (k->o == 'z') {
		size_t max = k->f == 100 ? MAX_IMAGE_BYTES / 4 : (size_t)k->s * (size_t)k->v * bpp;

		*error = "EINVAL:bad zlib data";
		if (vt->cb.inflate == NULL || (inflated = vt->cb.inflate(vt->cb.data, data, len, &n, max)) == NULL)
			return NULL;
		raw = inflated;
		len = n;
	}
	if (k->f == 100) {
		*error = "EBADPNG:not a PNG this terminal reads";
		pixels = vt->cb.decodePNG ? vt->cb.decodePNG(vt->cb.data, raw, len, w, h) : NULL;
		if (pixels && (*w > MAX_SIXEL || *h > MAX_SIXEL)) {
			free(pixels);
			pixels = NULL;
		}
		free(inflated);
		return pixels;
	}
	*w = k->s;
	*h = k->v;
	n = (size_t)k->s * (size_t)k->v;
	if (len < n * bpp) {
		*error = "ENODATA:fewer bytes than the size";
		free(inflated);
		return NULL;
	}
	pixels = malloc(sizeof(uint32_t) * n);
	if (pixels)
		for (i = 0; i < n; i++) {
			const unsigned char *s = raw + i * bpp;
			unsigned a = bpp == 4 ? s[3] : 255;

			pixels[i] = (uint32_t)a << 24 | (uint32_t)(s[0] * a / 255) << 16 | (uint32_t)(s[1] * a / 255) << 8 |
				(uint32_t)(s[2] * a / 255);
		}
	free(inflated);
	*error = "ENOMEM";
	return pixels;
}

/* a placement: the part x, y, w, h of the image, c x r cells (one of them from the other's ratio) */
static void kittyPlace(VT *vt, const KittyCmd *k, const uint32_t *src, int sw, int sh)
{
	int x0 = k->x > 0 && k->x < sw ? k->x : 0, y0 = k->y > 0 && k->y < sh ? k->y : 0;
	int w = k->w > 0 && x0 + k->w <= sw ? k->w : sw - x0, h = k->h > 0 && y0 + k->h <= sh ? k->h : sh - y0;
	int cw, ch, dw = w, dh = h, x, y;
	uint32_t *px;

	cellPixels(vt, &cw, &ch);
	if (k->c > 0)
		dw = k->c * cw;
	if (k->r > 0)
		dh = k->r * ch;
	if (k->c > 0 && k->r <= 0)
		dh = (int)((long)h * dw / w);
	else if (k->r > 0 && k->c <= 0)
		dw = (int)((long)w * dh / h);
	if (dw < 1 || dh < 1 || dw > MAX_SIXEL || dh > MAX_SIXEL)
		return;
	px = malloc(sizeof(uint32_t) * (size_t)dw * (size_t)dh);
	if (px == NULL)
		return;
	for (y = 0; y < dh; y++)
		for (x = 0; x < dw; x++)
			px[(size_t)y * dw + x] = src[(size_t)(y0 + (long)y * h / dh) * sw + x0 + (long)x * w / dw];
	placeImage(vt, px, dw, dh, (unsigned)k->i, k->C ? PLACE_STILL : PLACE_KITTY);
}

static void kittyUnlink(VT *vt, VTLine *l, void *data)
{
	unsigned id = *(unsigned *)data;
	int x;

	for (x = 0; l->cells && x < l->width; x++) {
		unsigned im = l->cells[x].image;

		if (im && vt->images[im - 1].pixels && vt->images[im - 1].kittyId &&
		    (id == 0 || vt->images[im - 1].kittyId == id)) {
			l->cells[x].image = 0;
			l->dirty = 1;
		}
	}
}

/* a=d: d=a (all on the screen) or i (by id) taken off; capitals forget the data too */
static void kittyDelete(VT *vt, const KittyCmd *k)
{
	unsigned id = 0;
	int y, i;

	switch (k->d) {
	case 'a':
	case 'A':
		for (y = 0; y < vt->rows; y++)
			kittyUnlink(vt, L(vt, y), &id);
		if (k->d == 'A')
			while (vt->nKitty)
				kittyForget(vt, 0);
		break;
	case 'i':
	case 'I':
		id = (unsigned)k->i;
		if (id == 0)
			break;
		eachLine(vt, kittyUnlink, &id);
		if (k->d == 'I')
			for (i = 0; i < vt->nKitty; i++)
				if (vt->kitty[i].id == id)
					kittyForget(vt, i--);
		break;
	default:	/* by cell, column, row, z-index...: not kept apart here */
		break;
	}
}

/* a command whole (its chunks joined): the data decoded, the action done */
static void kittyRun(VT *vt, KittyCmd *k, unsigned char *data, size_t len)
{
	unsigned char *file = NULL;
	uint32_t *pixels;
	const char *error;
	unsigned id = (unsigned)k->i;
	int w, h;

	if (k->a == 'd') {
		kittyDelete(vt, k);
		return;
	}
	if (k->a == 'p') {
		struct VTKitty *stored = kittyFind(vt, id);

		if (stored == NULL) {
			kittyReply(vt, k, id, "ENOENT:no such image");
			return;
		}
		kittyPlace(vt, k, stored->pixels, stored->width, stored->height);
		kittyReply(vt, k, id, "OK");
		return;
	}
	if (k->a != 't' && k->a != 'T' && k->a != 'q')
		return;
	if (k->t == 'f' || k->t == 't') {
		char *path = malloc(len + 1);
		size_t n;

		if (path == NULL)
			return;
		memcpy(path, data, len);
		path[len] = 0;
		file = kittyReadFile(path, k->t, &n);
		free(path);
		if (file == NULL) {
			kittyReply(vt, k, id, "EBADF:cannot read the file");
			return;
		}
		data = file;
		len = n;
	} else if (k->t != 'd') {
		kittyReply(vt, k, id, "EINVAL:only direct, file and temporary file transmission");
		return;
	}
	if (id == 0 && k->I)
		id = (unsigned)k->I + 0x80000000u;	/* a number of the terminal's for it */
	pixels = kittyDecode(vt, k, data, len, &w, &h, &error);
	free(file);
	if (pixels == NULL) {
		kittyReply(vt, k, (unsigned)k->i, error);
		return;
	}
	if (k->a == 'q') {	/* only whether it would work */
		free(pixels);
		kittyReply(vt, k, (unsigned)k->i, "OK");
		return;
	}
	if (k->a == 'T')
		kittyPlace(vt, k, pixels, w, h);
	if (id)
		kittyKeep(vt, id, pixels, w, h);
	else
		free(pixels);
	kittyReply(vt, k, (unsigned)k->i, "OK");
}

/* APC G keys ; payload ESC \: one chunk (m=1: more follow, their keys only m and q) */
static void kittyGraphics(VT *vt, char *s)
{
	char *payload = strchr(s, ';');
	long n = 0;
	KittyCmd k;

	if (payload)
		*payload++ = 0;
	kittyParse(&k, s);
	if (payload && *payload && (n = base64Decode(payload)) < 0) {
		kittyReply(vt, &k, (unsigned)k.i, "EINVAL:bad base64");
		free(vt->kittyData);
		vt->kittyData = NULL;
		vt->kittyLen = 0;
		vt->kittyChunked = 0;
		return;
	}
	if (vt->kittyChunked) {
		/* a chunk after the first: its data joined, the first's keys in force */
		int more = k.m;

		k = vt->kittyCmd;
		k.m = more;
	} else {
		vt->kittyCmd = k;
		vt->kittyLen = 0;
	}
	if (n > 0) {
		unsigned char *d;

		if (vt->kittyLen + (size_t)n > MAX_IMAGE_BYTES / 2) {
			kittyReply(vt, &k, (unsigned)k.i, "EFBIG:too large");
			free(vt->kittyData);
			vt->kittyData = NULL;
			vt->kittyLen = 0;
			vt->kittyChunked = 0;
			return;
		}
		d = realloc(vt->kittyData, vt->kittyLen + (size_t)n);
		if (d == NULL)
			return;
		memcpy(d + vt->kittyLen, payload, (size_t)n);
		vt->kittyData = d;
		vt->kittyLen += (size_t)n;
	}
	if (k.m == 1) {
		vt->kittyChunked = 1;
		return;
	}
	vt->kittyChunked = 0;
	kittyRun(vt, &k, vt->kittyData, vt->kittyLen);
	free(vt->kittyData);
	vt->kittyData = NULL;
	vt->kittyLen = 0;
}



/* ------------------------------------------------------------------ */
/* DCS: DECRQSS, XTGETTCAP                                            */
/* ------------------------------------------------------------------ */

void vt_set_term_name(VT *vt, const char *name)
{
	free(vt->termName);
	vt->termName = name ? xstrdup(name) : NULL;
}

/* a color of SGR: base 30 (text), 40 (background) or 50 (underline: 58 only) */
static size_t sgrColor(char *d, size_t room, uint32_t c, int base)
{
	if (c == VT_DEFAULT_FG || c == VT_DEFAULT_BG)
		return 0;
	if (VT_IS_RGB(c))
		return (size_t)snprintf(d, room, ";%d:2::%u:%u:%u", base + 8, (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff);
	if (base != 50 && c < 8)
		return (size_t)snprintf(d, room, ";%u", base + c);
	if (base != 50 && c < 16)
		return (size_t)snprintf(d, room, ";%u", base + 60 + c - 8);
	return (size_t)snprintf(d, room, ";%d:5:%u", base + 8, c);
}

/* the graphic rendition in force, as SGR parameters ("0;1;4:3;38:5:200") */
static void sgrString(VT *vt, char *d, size_t room)
{
	static const struct { uint16_t bit; const char *p; } attrs[] = {
		{ VT_BOLD, ";1" }, { VT_DIM, ";2" }, { VT_ITALIC, ";3" }, { VT_BLINK, ";5" },
		{ VT_REVERSE, ";7" }, { VT_INVISIBLE, ";8" }, { VT_STRIKE, ";9" }
	};
	size_t n = 1, i;

	strcpy(d, "0");
	for (i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++)
		if (vt->attr & attrs[i].bit)
			n += (size_t)snprintf(d + n, room - n, "%s", attrs[i].p);
	if (vt->attr & VT_UNDERLINE) {
		unsigned style = VT_UL_STYLE(vt->attr);

		n += style == VT_UL_SINGLE ? (size_t)snprintf(d + n, room - n, ";4") :
			(size_t)snprintf(d + n, room - n, ";4:%u", style + 1);
	}
	n += sgrColor(d + n, room - n, vt->fg, 30);
	n += sgrColor(d + n, room - n, vt->bg, 40);
	if (vt->ul != VT_DEFAULT_FG)
		sgrColor(d + n, room - n, vt->ul, 50);
}

/* DECRQSS, DCS $ q setting ST: SGR (m), the margins (r), the cursor's style (SP q) */
static void requestSetting(VT *vt, const char *what)
{
	char buf[256], val[200];

	if (strcmp(what, "m") == 0) {
		sgrString(vt, val, sizeof(val));
		snprintf(buf, sizeof(buf), "\033P1$r%sm\033\\", val);
	} else if (strcmp(what, "r") == 0) {
		snprintf(buf, sizeof(buf), "\033P1$r%d;%dr\033\\", vt->top + 1, vt->bottom + 1);
	} else if (strcmp(what, " q") == 0) {
		snprintf(buf, sizeof(buf), "\033P1$r%d q\033\\", vt->m.cursorStyle ? vt->m.cursorStyle : 1);
	} else {
		snprintf(buf, sizeof(buf), "\033P0$r\033\\");
	}
	reply(vt, buf);
}

/* the terminfo capabilities a program may ask (XTGETTCAP), their values as sent */
static const char *capability(VT *vt, const char *name)
{
	static const struct { const char *name, *value; } caps[] = {
		{ "Co", "256" },
		{ "colors", "256" },
		{ "RGB", "8/8/8" },
		{ "Smulx", "\033[4:%p1%dm" },
		{ "Setulc", "\033[58:2::%p1%{65536}%/%d:%p1%{256}%/%{255}%&%d:%p1%{255}%&%d%;m" },
		{ "Ms", "\033]52;%p1%s;%p2%s\007" },
		{ "Sync", "\033[?2026%?%p1%{1}%-%tl%eh%;" }
	};
	size_t i;

	if (strcmp(name, "TN") == 0 || strcmp(name, "name") == 0)
		return vt->termName ? vt->termName : "xterm-256color";
	for (i = 0; i < sizeof(caps) / sizeof(caps[0]); i++)
		if (strcmp(name, caps[i].name) == 0)
			return caps[i].value;
	return NULL;
}

/*
 * XTGETTCAP, DCS + q name;name... ST, the names in hex: each answered
 * DCS 1 + r name=value ST (the value in hex), or DCS 0 + r name ST when
 * not known
 */
static void requestCapabilities(VT *vt, char *names)
{
	static const char hex[] = "0123456789ABCDEF";
	char *tok, *save = NULL;

	for (tok = strtok_r(names, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
		char name[64], buf[512];
		const char *value;
		size_t n = 0, len = strlen(tok), k;

		if (len % 2 != 0 || len / 2 >= sizeof(name))
			continue;
		for (k = 0; k < len; k += 2) {
			int hi = hexDigit(tok[k]), lo = hexDigit(tok[k + 1]);

			if (hi < 0 || lo < 0)
				break;
			name[n++] = (char)(hi << 4 | lo);
		}
		if (k < len)
			continue;
		name[n] = 0;
		value = capability(vt, name);
		n = (size_t)snprintf(buf, sizeof(buf), "\033P%d+r%s", value ? 1 : 0, tok);
		if (value) {
			buf[n++] = '=';
			for (; *value && n + 6 < sizeof(buf); value++) {
				buf[n++] = hex[(unsigned char)*value >> 4];
				buf[n++] = hex[(unsigned char)*value & 15];
			}
		}
		snprintf(buf + n, sizeof(buf) - n, "\033\\");
		reply(vt, buf);
	}
}

static void dcsDispatch(VT *vt)
{
	if (strncmp(vt->dcs, "$q", 2) == 0)
		requestSetting(vt, vt->dcs + 2);
	else if (strncmp(vt->dcs, "+q", 2) == 0)
		requestCapabilities(vt, vt->dcs + 2);
}

void vt_write(VT *vt, const char *data, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)data[i];

		/* strings end with BEL or ST and see no controls */
		if (vt->state == ST_OSC) {
			if (c == 7) {
				vt->oscST = 0;
				oscDispatch(vt);
				vt->state = ST_GROUND;
			} else if (c == 27) {
				vt->state = ST_OSC_ESC;
			} else {
				oscPut(vt, (char)c);
			}
			continue;
		}
		if (vt->state == ST_OSC_ESC) {
			vt->oscST = 1;
			oscDispatch(vt);
			vt->state = ST_GROUND;
			if (c != '\\') {
				vt->state = ST_ESC;
				escDispatch(vt, c);
			}
			continue;
		}
		if (vt->state == ST_APC) {
			if (c == 27) {
				vt->state = ST_APC_ESC;
			} else if (c == 24 || c == 26) {
				vt->state = ST_GROUND;
			} else if (vt->apcLen == 0 && c != 'G') {
				vt->state = ST_STRING;	/* not the kitty protocol's: ignored */
			} else if (vt->apcLen + 1 < MAX_APC) {
				if (vt->apcLen + 1 >= vt->apcCap) {
					size_t cap = vt->apcCap ? vt->apcCap * 2 : 4096;
					char *n = realloc(vt->apc, cap);

					if (n == NULL) {
						vt->apcOverflow = 1;
						continue;
					}
					vt->apc = n;
					vt->apcCap = cap;
				}
				vt->apc[vt->apcLen++] = (char)c;
			} else {
				vt->apcOverflow = 1;
			}
			continue;
		}
		if (vt->state == ST_APC_ESC) {
			vt->state = ST_GROUND;
			if (!vt->apcOverflow && vt->apcLen > 0) {
				vt->apc[vt->apcLen] = 0;
				kittyGraphics(vt, vt->apc + 1);
			}
			if (vt->apcCap > 65536) {	/* a large one: its memory back */
				free(vt->apc);
				vt->apc = NULL;
				vt->apcCap = 0;
			}
			vt->apcLen = 0;
			if (c != '\\') {
				vt->state = ST_ESC;
				escDispatch(vt, c);
			}
			continue;
		}
		if (vt->state == ST_SIXEL) {
			if (c == 27) {
				vt->state = ST_SIXEL_ESC;
			} else if (c == 24 || c == 26) {	/* CAN, SUB: dropped */
				sixel_free(vt->sixel);
				vt->sixel = NULL;
				vt->state = ST_GROUND;
			} else {
				sixel_put(vt->sixel, c);
			}
			continue;
		}
		if (vt->state == ST_SIXEL_ESC) {
			finishSixel(vt);
			vt->state = ST_GROUND;
			if (c != '\\') {
				vt->state = ST_ESC;
				escDispatch(vt, c);
			}
			continue;
		}
		if (vt->state == ST_DCS) {
			if (c == 'q' && strspn(vt->dcs, "0123456789;") == vt->dcsLen) {
				vt->dcs[vt->dcsLen] = 0;	/* DCS P1 ; P2 ; P3 q: a sixel image follows */
				startSixel(vt);
				continue;
			}
			if (c == 27) {
				vt->state = ST_DCS_ESC;
			} else if (c == 24 || c == 26) {
				vt->state = ST_GROUND;	/* CAN, SUB: cancelled */
			} else if (vt->dcsLen < MAX_DCS) {
				vt->dcs[vt->dcsLen++] = (char)c;
			} else {
				vt->dcsOverflow = 1;
			}
			continue;
		}
		if (vt->state == ST_DCS_ESC) {
			vt->state = ST_GROUND;
			vt->dcs[vt->dcsLen] = 0;
			if (!vt->dcsOverflow)
				dcsDispatch(vt);
			if (c != '\\') {
				vt->state = ST_ESC;
				escDispatch(vt, c);
			}
			continue;
		}
		if (vt->state == ST_STRING) {
			if (c == 27)
				vt->state = ST_STRING_ESC;
			else if (c == 7)
				vt->state = ST_GROUND;
			continue;
		}
		if (vt->state == ST_STRING_ESC) {
			vt->state = c == '\\' ? ST_GROUND : ST_STRING;
			continue;
		}

		if (c == 27) {
			vt->utf8Left = 0;
			vt->state = ST_ESC;
			continue;
		}
		if (c == 24 || c == 26) {	/* CAN, SUB cancel a sequence */
			vt->state = ST_GROUND;
			continue;
		}
		if (c < 0x20 || c == 0x7f) {
			if (c != 0x7f)
				control(vt, c);
			continue;
		}

		switch (vt->state) {
		case ST_GROUND:
			ground(vt, c);
			break;
		case ST_ESC:
			escDispatch(vt, c);
			break;
		case ST_ESC_INTER:
			escInterDispatch(vt, c);
			break;
		case ST_CSI:
			if (c >= '0' && c <= '9') {
				if (vt->nparams == 0)
					vt->nparams = 1;
				if (vt->params[vt->nparams - 1] < 0)
					vt->params[vt->nparams - 1] = 0;
				if (vt->params[vt->nparams - 1] < 100000)
					vt->params[vt->nparams - 1] = vt->params[vt->nparams - 1] * 10 + (c - '0');
			} else if (c == ';' || c == ':') {
				if (vt->nparams == 0)
					vt->nparams = 1;
				if (vt->nparams < MAX_PARAMS) {
					vt->params[vt->nparams] = -1;
					vt->colon[vt->nparams] = c == ':';
					vt->nparams++;
				}
			} else if (c >= '<' && c <= '?') {
				vt->priv = (char)c;
			} else if (c >= 0x20 && c <= 0x2f) {
				vt->inter = (char)c;
			} else if (c >= 0x40 && c <= 0x7e) {
				if (vt->nparams == 1 && vt->params[0] < 0)
					vt->nparams = 0;
				csiDispatch(vt, (char)c);
				vt->state = ST_GROUND;
			} else {
				vt->state = ST_GROUND;
			}
			break;
		default:
			vt->state = ST_GROUND;
			break;
		}
	}
}
