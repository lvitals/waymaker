/*
 * diffview.c -- a file's changes (the Explorer's Open Changes): what
 * git's index keeps of it at the left, the file as it is now at the
 * right (the document's text, when it is open), side by side in place
 * of the text, a line of one beside the same line of the other.  The
 * lines removed on red at the left, those added on green at the right,
 * the part of a line that changed darker; a gap where a side has no
 * line.  At the right edge the changes of the whole file, in small, a
 * click there goes to them.  No git run: the index and its objects read
 * by the text layer (vcs.c, objects.c), the lines compared by diff.c.
 *
 * It follows the file as it changes: its folder and git's are watched
 * (inotify, through libwings), the comparison made again when the file
 * is written or the index is (git add, a commit), where it was kept.
 *
 * The line between the two sides is dragged to give one more room (the
 * pointer over it the resize cursor); the parts kept while the program
 * runs.
 *
 * The keys: the arrows, Page Up and Down, Home and End move; F7 and
 * Alt+Down the next change, Shift+F7 and Alt+Up the one before; Enter
 * (or a double click) the text at that line; Esc closes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include <WINGs/WDesktop.h>	/* WMWatchFolder */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WHEEL_ROWS 3
#define RULER 14	/* the changes in small, at the right edge */
#define PADX 6
#define CLICK_TIME 400
#define GRIP 4		/* the divider caught this far from it */
#define SIDE_MIN 12	/* the columns of text a side keeps at least */

static struct {
	WMView *view;
	WMFont *font, *bold;
	int cw, ch;
	struct palette pal;
	WMColor *back, *text, *number, *line, *head, *gap, *delLine, *delPart, *addLine, *addPart,
		*delMark, *addMark, *syntax[HL_COUNT];
	Bool shown;
	struct doc *doc;	/* the one compared (the active one when shown) */
	char path[PATH_MAX_ + 2], name[PATH_MAX_ + 2];
	char *a, *b;		/* the texts: kept by the index, now */
	size_t an, bn;
	struct diff d;
	int *alex, *blex;	/* the state of the lexer at each line's start */
	int lang;
	int top, left, cur;	/* the first row shown, the first column; the row chosen */
	int adds, dels;
	unsigned long lastClick;
	struct doc *active;	/* the active document when shown: another, closed */
	Bool dragRuler;
	Bool dragSplit;		/* the divider dragged */
	double split;		/* the left side's part of the width (0: a half) */
	Bool overClose;		/* the pointer over the close button */
	WMCursorShape cursor;
	struct W_FolderWatch *fileWatch, *indexWatch;	/* the file's folder, git's */
	char indexName[64];	/* the index's name in its folder */
	WMHandlerID again;	/* the comparison made again, when idle */
} S;

/* ------------------------------------------------------------------ */
/* The colours                                                        */
/* ------------------------------------------------------------------ */

static void releaseColours(void)
{
	WMColor **all[] = { &S.back, &S.text, &S.number, &S.line, &S.head, &S.gap, &S.delLine, &S.delPart,
			    &S.addLine, &S.addPart, &S.delMark, &S.addMark };
	size_t i;

	for (i = 0; i < sizeof all / sizeof all[0]; i++)
		if (*all[i]) {
			WMReleaseColor(*all[i]);
			*all[i] = NULL;
		}
	for (i = 0; i < HL_COUNT; i++)
		if (S.syntax[i]) {
			WMReleaseColor(S.syntax[i]);
			S.syntax[i] = NULL;
		}
}

/* the editor's palette: red and green of its light or dark half, as its
 * base is */
static void makeColours(void)
{
	const unsigned long *half;
	unsigned long red, green, back;
	int i;

	releaseColours();
	app_palette(&S.pal);
	back = S.pal.back;
	half = colour_light(back) ? palette_light : palette_dark;
	red = half[PAL_RED];
	green = half[PAL_GREEN];
	S.back = EVCreateColour(scr, back);
	S.text = EVCreateColour(scr, S.pal.text);
	S.number = EVCreateColour(scr, S.pal.number);
	S.line = EVCreateColour(scr, colour_blend(S.pal.text, back, 1, 6));
	S.head = EVCreateColour(scr, colour_blend(S.pal.text, back, 1, 14));
	S.gap = EVCreateColour(scr, colour_blend(S.pal.text, back, 1, 10));
	S.delLine = EVCreateColour(scr, colour_blend(red, back, 1, 6));
	S.delPart = EVCreateColour(scr, colour_blend(red, back, 2, 5));
	S.addLine = EVCreateColour(scr, colour_blend(green, back, 1, 6));
	S.addPart = EVCreateColour(scr, colour_blend(green, back, 2, 5));
	S.delMark = EVCreateColour(scr, red);
	S.addMark = EVCreateColour(scr, green);
	for (i = 0; i < HL_COUNT; i++)
		S.syntax[i] = EVCreateColour(scr, S.pal.syntax[i]);
}

void diffview_apply_settings(void)
{
	WMFont *font;

	if (S.view == NULL)
		return;
	font = EVFont(editor);
	if (font && font != S.font) {
		if (S.font)
			WMReleaseFont(S.font);
		S.font = WMRetainFont(font);
	}
	if (S.font) {
		S.cw = WMWidthOfString(S.font, "M", 1);
		S.ch = (int)WMFontHeight(S.font);
	}
	if (S.cw < 1)
		S.cw = 1;
	if (S.ch < 1)
		S.ch = 1;
	if (S.bold)
		WMReleaseFont(S.bold);
	S.bold = WMBoldSystemFontOfSize(scr, app_text_px() * 9 / 10);
	makeColours();
	if (S.shown)
		WMRedisplayView(S.view);
}

/* ------------------------------------------------------------------ */
/* The texts                                                          */
/* ------------------------------------------------------------------ */

static void forget(void)
{
	diff_free(&S.d);
	free(S.a);
	free(S.b);
	free(S.alex);
	free(S.blex);
	S.a = S.b = NULL;
	S.alex = S.blex = NULL;
	S.an = S.bn = 0;
}

/* the state of the lexer at the start of each line of a side */
static int *lexStates(const struct diff_text *t)
{
	int *st = malloc(((size_t)t->nlines + 1) * sizeof *st), i, s = 0;

	if (st == NULL)
		return NULL;
	for (i = 0; i < t->nlines; i++) {
		st[i] = s;
		if (syn_has(S.lang))
			s = syn_line(S.lang, t->s + t->start[i], (int)t->len[i], s, NULL);
	}
	st[t->nlines] = s;
	return st;
}

/* the text of document d (all of it), malloc'ed */
static char *docText(struct doc *d, size_t *n)
{
	struct buf *keep = B;
	char *p;

	B = DBUF(d);
	*n = (size_t)buf_len();
	if ((p = malloc(*n + 1)) != NULL)
		buf_copy(0, (pos_t)*n, p);
	B = keep;
	return p;
}

static char *fileText(const char *path, size_t *n)
{
	int h = file_open(path, 0), k;
	pos_t size;
	char *p;
	size_t got = 0;

	if (h < 0)
		return NULL;
	size = file_size(h);
	if (size == POS_NONE || (p = malloc((size_t)size + 1)) == NULL) {
		file_close(h);
		return NULL;
	}
	while (got < (size_t)size && (k = file_read(h, p + got, (size_t)size - got > (1 << 20) ? 1 << 20 :
						    (int)((size_t)size - got))) > 0)
		got += (size_t)k;
	file_close(h);
	*n = got;
	return p;
}

static Bool binary(const char *s, size_t n)
{
	return memchr(s, 0, n < 8000 ? n : 8000) != NULL;
}

/* the texts read and compared: 0 if they could not be (said) */
static Bool load(void)
{
	char top[PATH_MAX_ + 2];
	int i;

	forget();
	if (!vcs_top(S.path, top) || !vcs_open(top)) {
		error("Not in a git repository: ", S.path);
		return False;
	}
	S.a = (char *)vcs_blob(S.path + strlen(top), &S.an);
	if (S.a == NULL && vcs_status(S.path + strlen(top), 0) != VCS_UNTRACKED) {
		error("The version git keeps could not be read: ", S.path);
		return False;
	}
	if (S.a == NULL)	/* new: all of it added */
		S.a = calloc(1, 1);
	/* the document's text when it has changes not saved, else the file's */
	S.b = S.doc && buf_dirty(DBUF(S.doc)) ? docText(S.doc, &S.bn) : fileText(S.path, &S.bn);
	if (S.a == NULL || S.b == NULL) {
		error("The file could not be read: ", S.path);
		forget();
		return False;
	}
	if (binary(S.a, S.an) || binary(S.b, S.bn)) {
		error("A binary file: its changes are not shown: ", S.path);
		forget();
		return False;
	}
	if (!diff_make(&S.d, S.a, S.an, S.b, S.bn)) {
		error("Out of memory", 0);
		forget();
		return False;
	}
	S.lang = lang_detect(S.path);
	S.alex = lexStates(&S.d.a);
	S.blex = lexStates(&S.d.b);
	S.adds = S.dels = 0;
	for (i = 0; i < S.d.nrows; i++)
		if (S.d.row[i].changed) {
			S.adds += S.d.row[i].b >= 0;
			S.dels += S.d.row[i].a >= 0;
		}
	return True;
}

/* ------------------------------------------------------------------ */
/* Drawn                                                              */
/* ------------------------------------------------------------------ */

static int headHeight(void)
{
	return S.ch + 8;
}

static int rowsShown(void)
{
	int h = (int)WMGetViewSize(S.view).height - headHeight();

	return h > 0 ? h / S.ch : 0;
}

static int digits(int n)
{
	int k = 1;

	while (n >= 10)
		n /= 10, k++;
	return k;
}

/* the width of a side's line numbers */
static int gutter(void)
{
	int n = S.d.a.nlines > S.d.b.nlines ? S.d.a.nlines : S.d.b.nlines;

	return (digits(n) + 1) * S.cw + PADX;
}

/* the left side's width: its part of the width, each side with room for some text */
static int leftWidth(void)
{
	int width = (int)WMGetViewSize(S.view).width - RULER, least = gutter() + (SIDE_MIN + 1) * S.cw;
	int half = (int)(width * (S.split > 0 ? S.split : 0.5));

	if (half > width - least)
		half = width - least;
	if (half < least)
		half = least;
	return half < width ? half : width / 2;
}

/* where a side starts and how wide it is (0 the left, 1 the right) */
static void sideBox(int side, int *x, int *w)
{
	int width = (int)WMGetViewSize(S.view).width - RULER, half = leftWidth();

	*x = side ? half + 1 : 0;
	*w = side ? width - half - 1 : half;
}

/* the bytes of line i of t that differ from line j of u: [*s, *e) */
static void changedPart(const struct diff_text *t, int i, const struct diff_text *u, int j, size_t *s, size_t *e)
{
	const char *p = t->s + t->start[i], *q = u->s + u->start[j];
	size_t n = t->len[i], m = u->len[j], pre = 0, suf = 0;

	while (pre < n && pre < m && p[pre] == q[pre])
		pre++;
	while (suf < n - pre && suf < m - pre && p[n - 1 - suf] == q[m - 1 - suf])
		suf++;
	while (pre > 0 && ((unsigned char)p[pre] & 0xC0) == 0x80)	/* at the start of a character */
		pre--;
	*s = pre;
	*e = n - suf;
}

/* a gap: dotted, as the side has no line there */
static void paintGap(WMPainter *p, int x, int y, int w)
{
	WMPaintFillRect(p, S.back, x, y, (unsigned)w, (unsigned)S.ch);
	WMPaintStipple(p, S.gap, x, y, (unsigned)w, (unsigned)S.ch);
}

/* line i of side t at y (row r of the diff) */
static void paintLine(WMPainter *p, int side, int r, int y)
{
	static unsigned char *cls;
	static size_t clsCap;
	const struct diff_row *row = &S.d.row[r];
	const struct diff_text *t = side ? &S.d.b : &S.d.a, *u = side ? &S.d.a : &S.d.b;
	int i = side ? row->b : row->a, j = side ? row->a : row->b, *lex = side ? S.blex : S.alex;
	int x, w, g = gutter(), tx, col, tab = B && B->tabsize > 0 ? B->tabsize : 4;
	size_t k, n, ps = 0, pe = 0, step;
	const char *s;
	char num[24];
	WMColor *lineBack = row->changed ? (side ? S.addLine : S.delLine) : S.back;

	sideBox(side, &x, &w);
	if (i < 0) {
		paintGap(p, x, y, w);
		return;
	}
	WMPaintFillRect(p, lineBack, x, y, (unsigned)w, (unsigned)S.ch);
	if (r == S.cur)
		WMPaintFillRect(p, S.line, x, y, 3, (unsigned)S.ch);
	snprintf(num, sizeof num, "%d", i + 1);
	WMPaintString(p, S.font, S.number, x + g - PADX - (int)strlen(num) * S.cw, y, num, (int)strlen(num));
	if (row->changed)
		WMPaintString(p, S.font, side ? S.addMark : S.delMark, x + g - S.cw / 2, y, side ? "+" : "-", 1);
	s = t->s + t->start[i];
	n = t->len[i];
	if (n > clsCap) {
		unsigned char *c = realloc(cls, n + 64);

		if (c == NULL)
			return;
		cls = c;
		clsCap = n + 64;
	}
	if (syn_has(S.lang) && lex)
		syn_line(S.lang, s, (int)n, lex[i], cls);
	else
		memset(cls, HL_TEXT, n);
	if (row->changed && j >= 0)
		changedPart(t, i, u, j, &ps, &pe);
	tx = x + g + S.cw;
	WMPainterPushClip(p, tx, y, (unsigned)(w - (tx - x)), (unsigned)S.ch);
	for (k = 0, col = 0; k < n; k += step) {
		unsigned char c = (unsigned char)s[k];
		int cx;

		step = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (k + step > n)
			step = n - k;
		if (c == '\t') {
			int to = col + tab - col % tab;

			if (k >= ps && k < pe && to > S.left)
				WMPaintFillRect(p, side ? S.addPart : S.delPart, tx + (col - S.left) * S.cw, y,
						(unsigned)((to - col) * S.cw), (unsigned)S.ch);
			col = to;
			continue;
		}
		cx = tx + (col - S.left) * S.cw;
		if (col >= S.left) {
			if (cx > x + w)
				break;
			if (k >= ps && k < pe)
				WMPaintFillRect(p, side ? S.addPart : S.delPart, cx, y, (unsigned)S.cw, (unsigned)S.ch);
			if (c >= ' ' && c != 127)
				WMPaintString(p, S.font, S.syntax[cls[k] < HL_COUNT ? cls[k] : HL_TEXT], cx, y, s + k,
					      (int)step);
		}
		col++;
	}
	WMPainterPopClip(p);
}

/* the changes of all the file, in small, at the right edge */
static void paintRuler(WMPainter *p, int y0, int h)
{
	int x = (int)WMGetViewSize(S.view).width - RULER, r, n = S.d.nrows, shown = rowsShown();

	WMPaintFillRect(p, S.head, x, y0, RULER, (unsigned)h);
	WMPaintLine(p, S.gap, x, y0, x, y0 + h);
	if (n == 0)
		return;
	if (shown < n) {	/* where the view is */
		int ty = y0 + (int)((long)S.top * h / n), th = (int)((long)shown * h / n);

		WMPaintFillRect(p, S.line, x + 1, ty, RULER - 1, (unsigned)(th > 2 ? th : 2));
	}
	for (r = 0; r < n; r++) {
		const struct diff_row *row = &S.d.row[r];
		int ry, rh;

		if (!row->changed)
			continue;
		ry = y0 + (int)((long)r * h / n);
		rh = y0 + (int)((long)(r + 1) * h / n) - ry;
		rh = rh > 2 ? rh : 2;
		if (row->a >= 0)
			WMPaintFillRect(p, S.delMark, x + 2, ry, RULER / 2 - 2, (unsigned)rh);
		if (row->b >= 0)
			WMPaintFillRect(p, S.addMark, x + RULER / 2, ry, RULER / 2 - 2, (unsigned)rh);
	}
}

/* the close button, at the right of the heading: a square as high as it */
static void closeBox(int *x, int *y, int *size)
{
	int hh = headHeight();

	*size = hh - 6;
	*x = (int)WMGetViewSize(S.view).width - *size - 3;
	*y = 3;
}

static void paintClose(WMPainter *p)
{
	int x, y, n;
	double c, cy, k;

	closeBox(&x, &y, &n);
	if (S.overClose)
		WMPaintRoundRect(p, S.line, x, y, n, n, 4);
	c = x + n / 2.0;
	cy = y + n / 2.0;
	k = n / 5.0;
	WMPaintCapsule(p, S.text, c - k, cy - k, c + k, cy + k, 0.8);
	WMPaintCapsule(p, S.text, c - k, cy + k, c + k, cy - k, 0.8);
}

static void paintHead(WMPainter *p)
{
	char s[PATH_MAX_ + 64];
	int x, w, hh = headHeight(), fh = S.bold ? (int)WMFontHeight(S.bold) : S.ch, ty = (hh - fh) / 2;
	WMFont *f = S.bold ? S.bold : S.font;
	int width = (int)WMGetViewSize(S.view).width;

	WMPaintFillRect(p, S.head, 0, 0, (unsigned)width, (unsigned)hh);
	WMPaintLine(p, S.gap, 0, hh - 1, width, hh - 1);
	sideBox(0, &x, &w);
	snprintf(s, sizeof s, "%s (%s)", S.name, _("Index"));
	WMPaintString(p, f, S.text, x + PADX, ty, s, -1);
	snprintf(s, sizeof s, "\xe2\x88\x92%d", S.dels);
	WMPaintString(p, f, S.delMark, x + w - PADX - WMWidthOfString(f, s, -1), ty, s, -1);
	sideBox(1, &x, &w);
	snprintf(s, sizeof s, "%s (%s)", S.name, _("Working Tree"));
	WMPaintString(p, f, S.text, x + PADX, ty, s, -1);
	{
		int cx, cy, cn;

		closeBox(&cx, &cy, &cn);
		w = cx - x - PADX;	/* before the close button */
	}
	snprintf(s, sizeof s, "+%d", S.adds);
	WMPaintString(p, f, S.addMark, x + w - PADX - WMWidthOfString(f, s, -1), ty, s, -1);
	paintClose(p);
}

static void paint(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);
	int hh = headHeight(), rows = rowsShown(), r, x, w;

	(void)data;
	if (S.back == NULL)
		return;
	WMPaintFillRect(p, S.back, 0, 0, size.width, size.height);
	paintHead(p);
	for (r = 0; r <= rows && S.top + r < S.d.nrows; r++) {
		paintLine(p, 0, S.top + r, hh + r * S.ch);
		paintLine(p, 1, S.top + r, hh + r * S.ch);
	}
	if (S.d.nrows == 0) {
		const char *say = _("No changes");

		WMPaintString(p, S.font, S.syntax[HL_COMMENT], ((int)size.width - WMWidthOfString(S.font, say, -1)) / 2,
			      hh + S.ch, say, -1);
	}
	sideBox(1, &x, &w);
	WMPaintLine(p, S.dragSplit ? S.text : S.gap, x - 1, 0, x - 1, (int)size.height);
	paintRuler(p, hh, (int)size.height - hh);
}

/* ------------------------------------------------------------------ */
/* Moved                                                              */
/* ------------------------------------------------------------------ */

static void scrollTo(int top)
{
	int most = S.d.nrows - rowsShown();

	if (top > most)
		top = most;
	if (top < 0)
		top = 0;
	S.top = top;
	WMRedisplayView(S.view);
}

/* row r chosen, shown */
static void choose(int r)
{
	int rows = rowsShown();

	if (r >= S.d.nrows)
		r = S.d.nrows - 1;
	if (r < 0)
		r = 0;
	S.cur = r;
	if (r < S.top)
		scrollTo(r);
	else if (rows > 0 && r >= S.top + rows)
		scrollTo(r - rows + 1);
	else
		WMRedisplayView(S.view);
}

/* the next change after the row chosen (dir 1), or the one before (-1):
 * shown with some lines before it */
static void nextChange(int dir)
{
	int r = S.cur, n = S.d.nrows;

	if (n == 0)
		return;
	if (dir > 0) {
		while (r < n && S.d.row[r].changed)	/* past this one */
			r++;
		while (r < n && !S.d.row[r].changed)
			r++;
		if (r >= n)	/* none after: the first */
			for (r = 0; r < n && !S.d.row[r].changed; r++)
				;
	} else {
		while (r > 0 && S.d.row[r].changed)
			r--;
		while (r > 0 && !S.d.row[r].changed)
			r--;
		if (r <= 0 && !S.d.row[0].changed)	/* none before: the last */
			for (r = n - 1; r > 0 && !S.d.row[r].changed; r--)
				;
		while (r > 0 && S.d.row[r - 1].changed)	/* its start */
			r--;
	}
	if (r >= n || !S.d.row[r].changed)
		return;
	S.cur = r;
	scrollTo(r - rowsShown() / 3);
}

/* the text, at the line of row r (the nearest one of the file as it is) */
static void openAt(int r)
{
	int line = 0, k;

	if (S.doc == NULL && !doc_open(S.path)) {	/* an error is said */
		app_update();
		return;
	}
	for (k = r; k >= 0 && k < S.d.nrows; k--)
		if (S.d.row[k].b >= 0) {
			line = S.d.row[k].b;
			break;
		}
	diffview_hide();
	if (docs) {
		cmd_goto((pos_t)line, 0);
		cursor_visible();
	}
	app_update();
}

/* ------------------------------------------------------------------ */
/* Events                                                             */
/* ------------------------------------------------------------------ */

static int rowAt(int y)
{
	return y < headHeight() ? -1 : S.top + (y - headHeight()) / S.ch;
}

static void rulerAt(int y)
{
	int hh = headHeight(), h = (int)WMGetViewSize(S.view).height - hh;

	if (h <= 0 || S.d.nrows == 0)
		return;
	scrollTo((int)((long)(y - hh) * S.d.nrows / h) - rowsShown() / 2);
}

static void handleKey(WMEvent *e, void *data)
{
	unsigned long key;
	int mods, rows = rowsShown();

	(void)data;
	if (e->type != KeyPress || !S.shown)
		return;
	key = EVKey(e->keysym);
	mods = EVKeyMods(e->state);
	if (e->keysym == WK_F1 + 6) {	/* F7 */
		nextChange(mods & KM_SHIFT ? -1 : 1);
		return;
	}
	switch (key) {
	case KC_ESC: diffview_hide(); app_update(); break;
	case KC_ENTER: openAt(S.cur); break;
	case KC_UP:
		if (mods & KM_ALT)
			nextChange(-1);
		else
			choose(S.cur - 1);
		break;
	case KC_DOWN:
		if (mods & KM_ALT)
			nextChange(1);
		else
			choose(S.cur + 1);
		break;
	case KC_PGUP: choose(S.cur - rows); break;
	case KC_PGDN: choose(S.cur + rows); break;
	case KC_HOME: choose(0); break;
	case KC_END: choose(S.d.nrows - 1); break;
	case KC_LEFT: S.left = S.left > 4 ? S.left - 4 : 0; WMRedisplayView(S.view); break;
	case KC_RIGHT: S.left += 4; WMRedisplayView(S.view); break;
	}
}

/* the pointer at x, y over the divider, over the close button */
static Bool atDivider(int x)
{
	int dx, w;

	sideBox(1, &dx, &w);
	return x >= dx - 1 - GRIP && x <= dx - 1 + GRIP;
}

static Bool atClose(int x, int y)
{
	int cx, cy, n;

	closeBox(&cx, &cy, &n);
	return x >= cx && x < cx + n && y >= cy && y < cy + n;
}

/* the pointer moved without a button: its cursor, the close button lit */
static void hover(int x, int y, Bool inside)
{
	Bool close = inside && atClose(x, y);
	WMCursorShape c = inside && !close && atDivider(x) ? WCResizeH : WCDefault;

	if (c != S.cursor) {
		S.cursor = c;
		WMSetViewCursor(S.view, c);
	}
	if (close != S.overClose) {
		S.overClose = close;
		WMRedisplayView(S.view);
	}
}

/* the divider where the pointer is */
static void splitAt(int x)
{
	int width = (int)WMGetViewSize(S.view).width - RULER;

	if (width > 0) {
		S.split = (double)x / width;
		WMRedisplayView(S.view);
	}
}

static void handleMouse(WMEvent *e, void *data)
{
	int width = (int)WMGetViewSize(S.view).width;

	(void)data;
	if (!S.shown)
		return;
	switch (e->type) {
	case ButtonPress:
		WMSetFocusToView(S.view);
		if (e->button == Button4 || e->button == Button5) {
			if (e->state & ShiftMask) {
				S.left += e->button == Button4 ? -4 : 4;
				if (S.left < 0)
					S.left = 0;
				WMRedisplayView(S.view);
			} else
				scrollTo(S.top + (e->button == Button4 ? -WHEEL_ROWS : WHEEL_ROWS));
			return;
		}
		if (e->button == Button6 || e->button == Button7) {
			S.left += e->button == Button6 ? -4 : 4;
			if (S.left < 0)
				S.left = 0;
			WMRedisplayView(S.view);
			return;
		}
		if (e->button != Button1)
			return;
		if (atClose(e->x, e->y)) {
			diffview_hide();
			app_update();
			return;
		}
		if (atDivider(e->x)) {
			S.dragSplit = True;
			WMRedisplayView(S.view);
			return;
		}
		if (e->x >= width - RULER && e->y >= headHeight()) {
			S.dragRuler = True;
			rulerAt(e->y);
			return;
		}
		if (rowAt(e->y) >= 0 && rowAt(e->y) < S.d.nrows) {
			int r = rowAt(e->y);

			if (r == S.cur && e->time - S.lastClick < CLICK_TIME) {
				openAt(r);
				return;
			}
			S.lastClick = e->time;
			choose(r);
		}
		break;
	case MotionNotify:
		if (S.dragSplit)
			splitAt(e->x);
		else if (S.dragRuler)
			rulerAt(e->y);
		else
			hover(e->x, e->y, True);
		break;
	case LeaveNotify:
		if (!S.dragSplit)
			hover(0, 0, False);
		break;
	case ButtonRelease:
		if (S.dragSplit) {
			S.dragSplit = False;
			WMRedisplayView(S.view);
		}
		S.dragRuler = False;
		hover(e->x, e->y, True);
		break;
	}
}

static void didResize(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (S.shown)
		scrollTo(S.top);
}

/* ------------------------------------------------------------------ */
/* Followed                                                           */
/* ------------------------------------------------------------------ */

/* the comparison made again, the view where it was */
static void compareAgain(void *data)
{
	int top = S.top, cur = S.cur, left = S.left;

	(void)data;
	S.again = NULL;
	if (!S.shown)
		return;
	if (!load()) {	/* the file gone, or not to be read: said */
		diffview_hide();
		app_update();
		return;
	}
	S.left = left;
	S.cur = cur < S.d.nrows ? cur : S.d.nrows - 1;
	if (S.cur < 0)
		S.cur = 0;
	scrollTo(top);
}

static void folderChanged(const char *dir, const char *name, int what, void *data)
{
	Bool index = data != NULL;

	(void)dir;
	if (!S.shown || name == NULL)
		return;
	(void)what;
	if (strcmp(name, index ? S.indexName : path_last(S.path)) != 0)
		return;
	if (S.again == NULL)	/* many events of one write: once */
		S.again = WMAddIdleHandler(compareAgain, NULL);
}

static void unwatch(void)
{
	if (S.fileWatch)
		WMUnwatchFolder(S.fileWatch);
	if (S.indexWatch)
		WMUnwatchFolder(S.indexWatch);
	S.fileWatch = S.indexWatch = NULL;
	if (S.again) {
		WMDeleteIdleHandler(S.again);
		S.again = NULL;
	}
}

/* the file's folder watched, and the folder of git's index */
static void watch(void)
{
	char dir[PATH_MAX_ + 2];
	const char *index = vcs_index_path();

	unwatch();
	fs_parent(S.path, dir);
	S.fileWatch = WMWatchFolder(dir, folderChanged, NULL);
	if (index[0] && strlen(path_last(index)) < sizeof S.indexName) {
		strcpy(S.indexName, path_last(index));
		fs_parent(index, dir);
		S.indexWatch = WMWatchFolder(dir, folderChanged, S.indexName);
	}
}

/* ------------------------------------------------------------------ */
/* Shown, hidden                                                      */
/* ------------------------------------------------------------------ */

WMView *diffview_create(WMWidget *parent)
{
	S.view = WMCreateView(WMWidgetView(parent), NULL);
	WMSetViewPaintProc(S.view, paint, NULL);
	WMCreateEventHandler(S.view, KeyPressMask, handleKey, NULL);
	WMCreateEventHandler(S.view, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask, handleMouse, NULL);
	WMSetViewNotifySizeChanges(S.view, True);
	WMAddNotificationObserver(didResize, NULL, WMViewSizeDidChangeNotification, S.view);
	return S.view;
}

Bool diffview_show(const char *path)
{
	struct doc *d;

	if (S.view == NULL || strlen(path) >= sizeof S.path)
		return False;
	strcpy(S.path, path);
	strcpy(S.name, path_last(path));
	S.doc = NULL;
	for (d = docs; d; d = d->next)	/* open: its text, as it is now */
		if (d->path && strcmp(d->path, path) == 0) {
			S.doc = d;
			break;
		}
	if (S.doc && S.doc != docs)
		doc_activate(S.doc);
	if (S.back == NULL)
		diffview_apply_settings();
	if (!load()) {
		app_update();
		return False;
	}
	S.top = S.left = S.cur = 0;
	S.shown = True;
	S.active = docs;
	watch();
	app_show_diff(True);
	nextChange(1);	/* the first change */
	if (S.d.nrows > 0 && !S.d.row[S.cur].changed)
		S.cur = 0;
	WMSetFocusToView(S.view);
	WMRedisplayView(S.view);
	return True;
}

void diffview_hide(void)
{
	if (!S.shown)
		return;
	S.shown = False;
	unwatch();
	forget();
	app_show_diff(False);
}

Bool diffview_shown(void)
{
	return S.shown;
}

/* after a change: another document active, the changes not of it */
void diffview_update(void)
{
	if (S.shown && docs != S.active)
		diffview_hide();
}

/* the lines added and removed shown, for the tests */
void diffview_counts(int *adds, int *dels)
{
	*adds = S.shown ? S.adds : 0;
	*dels = S.shown ? S.dels : 0;
}

/* the divider's x in the view, for the tests */
int diffview_divider(void)
{
	int x, w;

	sideBox(1, &x, &w);
	return x - 1;
}

WMView *diffview_view(void)
{
	return S.view;
}
