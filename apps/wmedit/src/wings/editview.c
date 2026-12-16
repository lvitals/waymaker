/*
 * editview.c -- the text area of wmedit
 *
 * A libwings widget: the margin with the line numbers and the text of the
 * active document, painted in a monospaced font as the text layer lays
 * it out in columns (rows.c), and the scrollers the system's defaults
 * place (the side, over the text or beside it). The keys and the mouse
 * become the text layer's commands; what they change is painted again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "editview.h"

#include <stdlib.h>
#include <string.h>

#define BLINK_TIME	500	/* ms: the cursor on, then off */
#define CLICK_TIME	400	/* ms: a click after another, a double one */
#define DRAG_TIME	50	/* ms: the text scrolled under a drag past an edge */
#define WHEEL_ROWS	3
#define WHEEL_COLS	6
#define RUN_MAX		256	/* the bytes of one string painted at once */

struct EditView {
	int widgetClass;	/* the first two members of every widget */
	WMView *view;

	WMScreen *scr;
	WMView *area;		/* the margin and the text */
	WMScroller *vbar, *hbar;
	Bool hbarShown;
	WMFont *font;
	int cw, ch;		/* a column, a row */
	int digits;		/* of the line numbers; 0: none */
	int textX;		/* where column 0 is (D->left at it) */

	WMColor *text, *back, *dots, *selection, *seltext, *selblur, *selblurtext;
	WMColor *curline, *number, *curnumber, *syntax[HL_COUNT];

	Bool focused, cursorOn;
	WMHandlerID blinkTimer, dragTimer;
	WMHandlerID stepping;	/* a long line's end looked for, a step each idle */
	unsigned long lastClick;
	int clicks, clickX, clickY;
	Bool dragging;
	int dragX, dragY;	/* where the pointer is while dragging */
	Bool ownsPrimary;

	void (*command)(int, void *);
	void *commandData;
	void (*changed)(EditView *, void *);
	void *changedData;
	void (*context)(EditView *, int, int, void *);
	void *contextData;
	void (*zoom)(EditView *, int, void *);
	void *zoomData;
};

static int editClass;

WMColor *EVCreateColour(WMScreen *scr, unsigned long c)
{
	return WMCreateRGBColor(scr, (unsigned short)((c >> 16 & 0xFF) * 257),
				(unsigned short)((c >> 8 & 0xFF) * 257), (unsigned short)((c & 0xFF) * 257), True);
}

static void releaseColours(EditView *ev)
{
	WMColor **all[] = { &ev->text, &ev->back, &ev->dots, &ev->selection, &ev->seltext, &ev->selblur,
			    &ev->selblurtext, &ev->curline, &ev->number, &ev->curnumber };
	size_t i;

	for (i = 0; i < sizeof(all) / sizeof(all[0]); i++)
		if (*all[i]) {
			WMReleaseColor(*all[i]);
			*all[i] = NULL;
		}
	for (i = 0; i < HL_COUNT; i++)
		if (ev->syntax[i]) {
			WMReleaseColor(ev->syntax[i]);
			ev->syntax[i] = NULL;
		}
}

void EVSetPalette(EditView *ev, const struct palette *pal)
{
	int i;

	releaseColours(ev);
	ev->text = EVCreateColour(ev->scr, pal->text);
	ev->back = EVCreateColour(ev->scr, pal->back);
	ev->dots = EVCreateColour(ev->scr, pal->dots);
	ev->selection = EVCreateColour(ev->scr, pal->selection);
	ev->seltext = EVCreateColour(ev->scr, pal->seltext);
	ev->selblur = EVCreateColour(ev->scr, pal->selblur);
	ev->selblurtext = EVCreateColour(ev->scr, pal->selblurtext);
	ev->curline = EVCreateColour(ev->scr, pal->curline);
	ev->number = EVCreateColour(ev->scr, pal->number);
	ev->curnumber = EVCreateColour(ev->scr, pal->curnumber);
	for (i = 0; i < HL_COUNT; i++)
		ev->syntax[i] = EVCreateColour(ev->scr, pal->syntax[i]);
	WMRedisplayView(ev->area);
}

/* ------------------------------------------------------------------ */
/* Layout                                                             */
/* ------------------------------------------------------------------ */

/* the system's monospaced font, as large as its text */
/* the system's monospaced font, as big as its font */
static WMFont *defaultFont(WMScreen *scr)
{
	WMFont *system = WMDefaultSystemFont(scr), *font = WMMonospaceFontOfSize(scr, WMFontPixelSize(system));

	WMReleaseFont(system);
	return font;
}

static void measureFont(EditView *ev)
{
	ev->cw = WMWidthOfString(ev->font, "M", 1);
	ev->ch = (int)WMFontHeight(ev->font);
	if (ev->cw < 1)
		ev->cw = 1;
	if (ev->ch < 1)
		ev->ch = 1;
}

/* the margin as wide as the numbers it shows, a column of space and a line
 * after them; the text half a column clear of it */
static void layoutText(EditView *ev)
{
	WMSize size = WMGetViewSize(ev->area);
	int pad = (ev->cw + 1) / 2;

	view_rows = (int)size.height / ev->ch;
	if (view_rows < 1)
		view_rows = 1;
	ev->digits = docs ? margin_digits() : 0;
	ev->textX = (ev->digits ? (ev->digits + 1) * ev->cw + 1 : 0) + pad;
	view_cols = ((int)size.width - ev->textX - pad) / ev->cw;
	if (view_cols < 2)
		view_cols = 2;
}

/* the horizontal scroller: without Word Wrap, a row wider than the text
 * area or the view scrolled sideways */
static Bool hbarNeeded(void)
{
	return docs && !D->wrap && (D->left > 0 || widest_row(view_rows) > (long)view_cols);
}

/* the text area, the scrollers at the side and the bottom the system says,
 * beside the text or over it */
static void layout(EditView *ev)
{
	WMSize size = WMGetViewSize(ev->view);
	Bool left = WMDefaultScrollersOnLeft(ev->scr), beside = WMDefaultScrollersAlwaysShown(ev->scr);
	int sw = beside ? W_GetScrollerWidth() : WMScrollerOverlayWidth, ax, aw, ah, i;

	/* as the system's lists show theirs; set again (each layout): as it is */
	WMSetScrollerShownAsSystem(ev->vbar, !beside);
	WMSetScrollerShownAsSystem(ev->hbar, !beside);
	for (i = 0; i < 2; i++) {	/* the horizontal one shown: fewer rows; again */
		ax = beside && left ? sw : 0;
		aw = (int)size.width - (beside ? sw : 0);
		ah = (int)size.height - (beside && ev->hbarShown ? sw : 0);
		WMMoveView(ev->area, ax, 0);
		WMResizeView(ev->area, (unsigned)(aw > 1 ? aw : 1), (unsigned)(ah > 1 ? ah : 1));
		layoutText(ev);
		if (hbarNeeded() == ev->hbarShown)
			break;
		ev->hbarShown = !ev->hbarShown;
	}
	WMMoveWidget(ev->vbar, left ? 0 : (int)size.width - sw, 0);
	WMResizeWidget(ev->vbar, (unsigned)sw,
		       (unsigned)WMAX(1, (int)size.height - (ev->hbarShown ? sw : 0)));
	WMMoveWidget(ev->hbar, left ? sw : 0, (int)size.height - sw);
	WMResizeWidget(ev->hbar, (unsigned)WMAX(1, (int)size.width - sw), (unsigned)sw);
	if (ev->hbarShown)
		WMMapWidget(ev->hbar);
	else
		WMUnmapWidget(ev->hbar);
}

/* the scrollers where the view is: by the lines (or the bytes while they
 * are not counted), and by the columns */
static void updateScrollers(EditView *ev)
{
	pos_t pos, total, shown;
	long most;

	if (!docs) {
		WMSetScrollerParameters(ev->vbar, 0, 1);
		return;
	}
	bar_measure(&pos, &total, &shown);
	if (total <= shown)
		WMSetScrollerParameters(ev->vbar, 0, 1);
	else
		WMSetScrollerParameters(ev->vbar, (float)pos / (float)(total - shown), (float)shown / (float)total);
	if (ev->hbarShown) {
		most = widest_row(view_rows);
		if (most < (long)D->left + view_cols)
			most = (long)D->left + view_cols;
		WMSetScrollerParameters(ev->hbar, most > view_cols ? (float)D->left / (float)(most - view_cols) : 0,
					(float)view_cols / (float)most);
	}
}

/* the text shown again where the view is: the text layer moves the view
 * to the cursor itself, after what moves the cursor (a command, a key, a
 * click); the wheel and the scrollers move the view alone */
void EVUpdate(EditView *ev)
{
	layout(ev);
	updateScrollers(ev);
	WMRedisplayView(ev->area);
}

/* the first column shown, within the widest row shown */
static void setLeft(EditView *ev, long left)
{
	long most = widest_row(view_rows) - view_cols + 1;

	if (left > most)
		left = most;
	D->left = left > 0 ? left : 0;
	EVUpdate(ev);
}

static void changed(EditView *ev)
{
	if (ev->changed)
		ev->changed(ev, ev->changedData);
	else
		EVUpdate(ev);
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

/* what a row is painted with */
typedef struct {
	EditView *ev;
	WMPainter *p;
	int y, width;
	pos_t rs, re, nx;	/* the row: its text, the start of the next */
	pos_t s1, s2;	/* the selection, POS_NONE none */
	int hl, guides, ruler;
	Bool curline;
} Row;

static int colX(EditView *ev, long col)
{
	return ev->textX + (int)(col - D->left) * ev->cw;
}

/* an indent guide at column col: a line down the middle of its cell */
static void paintGuide(Row *r, long col)
{
	int x = colX(r->ev, col) + r->ev->cw / 2;

	if (col >= D->left && x < r->width)
		WMPaintLine(r->p, r->ev->dots, x, r->y, x, r->y + r->ev->ch - 1);
}

/* Show Tabs: a line through the cells of a tab, to an arrow at its end */
static void paintTab(Row *r, int x, int cells)
{
	EditView *ev = r->ev;
	int y = r->y + ev->ch / 2, x2 = x + cells * ev->cw - 2, a = WMAX(2, ev->ch / 6);

	WMPaintLine(r->p, ev->dots, x + 1, y, x2, y);
	WMPaintLine(r->p, ev->dots, x2 - a, y - a, x2, y);
	WMPaintLine(r->p, ev->dots, x2 - a, y + a, x2, y);
}

/* the bytes of run[0..n) at x, in colour c */
static void flushRun(Row *r, char *run, int *n, int x, WMColor *c)
{
	if (*n > 0)
		WMPaintString(r->p, r->ev->font, c, x, r->y, run, *n);
	*n = 0;
}

/* the text of a row: its backgrounds first (the selection, the brackets
 * matched), then its characters, in runs of one colour */
static void paintRowText(Row *r, int pass, pos_t from, long col0)
{
	EditView *ev = r->ev;
	char run[RUN_MAX + 8];
	int n = 0, runX = 0, x, w, mk, k;
	WMColor *runColour = NULL, *fg, *bg;
	long col = col0;
	pos_t i;
	rune c;
	Bool sel;

	for (i = from; i < r->re && (x = colX(ev, col)) < r->width; i = buf_next(i)) {
		c = buf_char(i);
		w = charw(i, col);
		mk = D->nmc ? mc_at(i) : 0;
		sel = (i >= r->s1 && i < r->s2) || mk == 1;
		bg = sel ? (ev->focused ? ev->selection : ev->selblur) : in_match(i) ? ev->selblur : NULL;
		fg = sel ? (ev->focused ? ev->seltext : ev->selblurtext) : in_match(i) ? ev->selblurtext :
			ev->syntax[r->hl ? hl_class(i) : HL_TEXT];
		if (pass == 0) {
			if (bg)
				WMPaintFillRect(r->p, bg, x, r->y, (unsigned)(w * ev->cw), (unsigned)ev->ch);
		} else if (c == '\t' || c == ' ') {
			flushRun(r, run, &n, runX, runColour);
			for (k = 0; k < w; k++)	/* its guides */
				if (col + k < r->guides && (col + k) % B->tabsize == 0 && !sel)
					paintGuide(r, col + k);
			if (c == '\t' && D->showtabs)
				paintTab(r, x, w);
		} else if (c < ' ' || c == 127) {
			char mark[8];
			int len = utf8_encode(c == 127 ? 0x2421 : 0x2400 + c, mark);

			flushRun(r, run, &n, runX, runColour);
			WMPaintString(r->p, ev->font, sel ? fg : ev->dots, x, r->y, mark, len);
		} else if (c < 0x80 && w == 1) {
			if (n > 0 && (fg != runColour || n >= RUN_MAX))
				flushRun(r, run, &n, runX, runColour);
			if (n == 0) {
				runX = x;
				runColour = fg;
			}
			run[n++] = (char)c;
		} else {	/* each at its own column: a glyph of another font keeps the grid */
			char one[8];
			int len = utf8_encode(c, one);

			flushRun(r, run, &n, runX, runColour);
			WMPaintString(r->p, ev->font, fg, x, r->y, one, len);
		}
		col += w;
	}
	if (pass == 1)
		flushRun(r, run, &n, runX, runColour);
}

/* the margin of a row: the number of its line, or a dot for a row a long
 * line wrapped to */
static void paintMargin(Row *r, pos_t line, Bool first)
{
	EditView *ev = r->ev;
	char t[24];
	int k, w = ev->digits * ev->cw;

	if (!first) {
		int s = WMAX(2, ev->cw / 4);

		WMPaintFillRect(r->p, ev->dots, w - ev->cw / 2 - s / 2, r->y + ev->ch / 2 - s / 2,
				(unsigned)s, (unsigned)s);
		return;
	}
	if (nm.mode == NUM_NONE)
		return;
	k = line_number(line, t);
	if (k > ev->digits)
		k = ev->digits;
	WMPaintString(r->p, ev->font, nm.dim ? ev->dots : r->curline ? ev->curnumber : ev->number,
		      w - k * ev->cw, r->y, t, k);
}

/* the cursor, a bar before its character (a frame round it in overtype);
 * at the start of the selection the bar stands just outside it, so the
 * first character selected shows whole */
static void paintCursor(Row *r, pos_t at, Bool own)
{
	EditView *ev = r->ev;
	int x = colX(ev, col_of(r->rs, at)), w = WMAX(2, ev->cw / 6);

	if (x < ev->textX - 1 || x >= r->width)
		return;
	if (own && D->overtype) {
		WMPaintRect(r->p, ev->text, x, r->y, (unsigned)ev->cw - 1, (unsigned)ev->ch - 1);
		return;
	}
	if (at == r->s1 && r->s2 != POS_NONE && r->s2 > at)
		x -= w;
	WMPaintFillRect(r->p, ev->text, x, r->y, (unsigned)w, (unsigned)ev->ch);
}

static void paintRow(Row *r, pos_t line)
{
	EditView *ev = r->ev;
	Bool first = r->rs == 0 || BCH(r->rs - 1) == '\n';
	pos_t from = r->rs, len = buf_len(), i;
	long col = 0, end, k;
	int x;

	if (r->curline)
		WMPaintFillRect(r->p, ev->curline, 0, r->y, (unsigned)r->width, (unsigned)ev->ch);
	else if (r->ruler > 0 && r->ruler >= D->left)
		WMPaintFillRect(r->p, ev->curline, colX(ev, r->ruler), r->y, (unsigned)ev->cw, (unsigned)ev->ch);
	if (ev->digits)
		paintMargin(r, line, first);
	r->guides = D->guides && first ? guide_cols(r->rs) : 0;
	if (!D->wrap && D->left > 0)	/* from the first column shown */
		from = seek_col(r->rs, r->re, D->left, &col);
	if (r->hl)
		hl_line(buf_linestart(r->rs), hl_state(r->rs), from);
	paintRowText(r, 0, from, col);
	/* past its end: the selection goes on to the edge when it takes the newline */
	end = row_width(r->rs, r->re);
	x = colX(ev, end);
	if (r->re < r->s2 && r->re >= r->s1 && r->nx != r->re && x < r->width)
		WMPaintFillRect(r->p, ev->focused ? ev->selection : ev->selblur, WMAX(x, ev->textX), r->y,
				(unsigned)(r->width - WMAX(x, ev->textX)), (unsigned)ev->ch);
	paintRowText(r, 1, from, col);
	/* the marks of what is not seen: the line's end, the text's */
	if (x >= ev->textX && x < r->width) {
		const char *mark = NULL;

		if (D->showeol && r->nx == r->re + 1 && !(r->re == r->rs && r->guides > 0))
			mark = "\xe2\x86\xb5";	/* ↵ */
		else if (D->showeof && r->nx == POS_NONE && r->re == len)
			mark = "\xe2\x97\x86";	/* ◆ */
		if (mark)
			WMPaintString(r->p, ev->font, ev->dots, x, r->y, mark, (int)strlen(mark));
	}
	/* a blank line in a block: its guides past its end */
	for (k = (end + B->tabsize - 1) / B->tabsize * B->tabsize; k < r->guides; k += B->tabsize)
		paintGuide(r, k);
	/* the cursors in it */
	if (D->nmc)
		for (i = r->rs; i <= r->re; i = i < r->re ? buf_next(i) : r->re + 1)
			if (mc_at(i) == 2 && i != D->cur)
				paintCursor(r, i, False);
	if (ev->focused && ev->cursorOn && D->cur >= r->rs && (r->nx == POS_NONE || D->cur < r->nx))
		paintCursor(r, D->cur, True);
}

static void stepRows(void *data);

static void paintArea(WMView *view, WMPainter *p, void *data)
{
	EditView *ev = data;
	WMSize size = WMGetViewSize(view);
	pos_t rs, line, len;
	Row r;
	int row;

	WMPaintFillRect(p, ev->back, 0, 0, size.width, size.height);
	if (!docs)
		return;
	layoutText(ev);
	len = buf_len();
	if (D->cur > len)
		D->cur = len;
	if (D->anchor != POS_NONE && D->anchor > len)
		D->anchor = POS_NONE;
	if (D->top > len)
		D->top = len;
	D->top = row_start(D->top);
	if (D->matchbr)
		match_update();
	else
		match_forget();
	memset(&r, 0, sizeof(r));
	r.ev = ev;
	r.p = p;
	r.width = (int)size.width;
	r.s1 = has_sel() ? sel_begin() : POS_NONE;
	r.s2 = has_sel() ? sel_end() : POS_NONE;
	r.hl = hl_prepare(view_rows + 1);
	r.ruler = settings_ruler();
	if (ev->digits)	/* the line between the margin and the text */
		WMPaintLine(p, ev->dots, (ev->digits + 1) * ev->cw, 0, (ev->digits + 1) * ev->cw,
			    (int)size.height);
	rs = D->top;
	line = nm.known ? nm.top : 0;
	for (row = 0; row <= view_rows && rs != POS_NONE; row++) {
		r.rs = rs;
		r.re = row_end_shown(rs, &r.nx);
		r.y = row * ev->ch;
		r.curline = D->curline && buf_linestart(rs) == buf_linestart(D->cur);
		paintRow(&r, line);
		if (r.nx != POS_NONE && r.nx == r.re + 1)
			line++;
		rs = r.nx;
	}
	rows_stale = 0;
	edit_low = POS_NONE;
	if (rows_partial != POS_NONE && ev->stepping == NULL)
		ev->stepping = WMAddIdleHandler(stepRows, ev);
}

/* the end of a long line shown, looked for a step at a time: the rows
 * after it and the horizontal scroller when found */
static void stepRows(void *data)
{
	EditView *ev = data;

	ev->stepping = NULL;
	if (rows_step())
		ev->stepping = WMAddIdleHandler(stepRows, ev);
	else
		EVUpdate(ev);
}

static void paintBackground(WMView *view, WMPainter *p, void *data)
{
	EditView *ev = data;
	WMSize size = WMGetViewSize(view);

	WMPaintFillRect(p, ev->back, 0, 0, size.width, size.height);
}

/* ------------------------------------------------------------------ */
/* The cursor blinking                                                */
/* ------------------------------------------------------------------ */

static void blink(void *data)
{
	EditView *ev = data;

	ev->cursorOn = !ev->cursorOn;
	WMRedisplayView(ev->area);
	ev->blinkTimer = WMAddTimerHandler(BLINK_TIME, blink, ev);
}

/* shown at once after a key or a click, then blinking */
static void restartBlink(EditView *ev)
{
	if (ev->blinkTimer)
		WMDeleteTimerHandler(ev->blinkTimer);
	ev->blinkTimer = NULL;
	ev->cursorOn = True;
	if (ev->focused)
		ev->blinkTimer = WMAddTimerHandler(BLINK_TIME, blink, ev);
}

static void handleFocus(WMEvent *e, void *data)
{
	EditView *ev = data;

	if (e->type != FocusIn && e->type != FocusOut)
		return;
	ev->focused = e->type == FocusIn;
	restartBlink(ev);
	WMRedisplayView(ev->area);
}

/* ------------------------------------------------------------------ */
/* The primary selection                                              */
/* ------------------------------------------------------------------ */

static WMData *convertPrimary(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	char *s;
	WMData *data;

	(void)view;
	(void)sel;
	(void)mime;
	(void)cdata;
	if (!docs || (s = sel_text()) == NULL)
		return NULL;
	data = WMCreateDataWithBytes(s, (unsigned)strlen(s));
	free(s);
	return data;
}

static void lostPrimary(WMView *view, WMSelectionType sel, void *cdata)
{
	EditView *ev = cdata;

	(void)view;
	(void)sel;
	ev->ownsPrimary = False;
}

static WMSelectionProcs primaryProcs = { convertPrimary, lostPrimary, NULL };

/* text selected: the primary selection, what the middle button pastes */
static void ownPrimary(EditView *ev)
{
	if (docs && has_sel() && !ev->ownsPrimary)
		ev->ownsPrimary = WMCreateSelectionHandler(ev->view, WMSelectionPrimary, &primaryProcs, ev);
}

static void pastePrimary(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	EditView *ev = cdata;

	(void)view;
	(void)sel;
	(void)mime;
	if (data == NULL || !docs)
		return;
	text_paste_raw((const char *)WMDataBytes(data), WMGetDataLength(data));
	cursor_visible();
	changed(ev);
}

/* ------------------------------------------------------------------ */
/* The mouse                                                          */
/* ------------------------------------------------------------------ */

/* the offset of the text at x, y of the text area: the nearest place
 * between two characters */
static pos_t offsetAt(EditView *ev, int x, int y)
{
	pos_t rs = D->top, n;
	int row = y < 0 ? 0 : y / ev->ch;
	long col;

	while (row-- > 0) {
		if ((n = row_next(rs)) == POS_NONE)
			return buf_len();
		rs = n;
	}
	col = (x - ev->textX + ev->cw / 2) / ev->cw + D->left;
	if (x < ev->textX)
		col = D->left;
	return at_col(rs, col < 0 ? 0 : col);
}

/* the selection dragged on past an edge: the text scrolls under it */
static void dragScroll(void *data)
{
	EditView *ev = data;
	WMSize size = WMGetViewSize(ev->area);
	int y = ev->dragY;

	ev->dragTimer = NULL;
	if (!ev->dragging || !docs)
		return;
	if (y < 0)
		scroll_rows(-1);
	else if (y >= (int)size.height)
		scroll_rows(1);
	if (!D->wrap && ev->dragX < ev->textX && D->left > 0)
		D->left--;
	else if (!D->wrap && ev->dragX >= (int)size.width)
		D->left++;
	text_drag(offsetAt(ev, ev->dragX, y < 0 ? 0 : y >= (int)size.height ? (int)size.height - 1 : y));
	changed(ev);
	if (y < 0 || y >= (int)size.height || ev->dragX < ev->textX || ev->dragX >= (int)size.width)
		ev->dragTimer = WMAddTimerHandler(DRAG_TIME, dragScroll, ev);
}

static void wheel(EditView *ev, unsigned button, unsigned state)
{
	Bool sideways = button == Button6 || button == Button7 || (state & ShiftMask);
	int dir = button == Button4 || button == Button6 ? -1 : 1;

	if (state & ControlMask) {	/* the zoom of the window */
		if (ev->zoom)
			ev->zoom(ev, -dir, ev->zoomData);
		return;
	}
	if (sideways) {
		if (!D->wrap)
			setLeft(ev, (long)D->left + dir * WHEEL_COLS);
		if (ev->hbarShown)
			WMFlashScroller(ev->hbar);	/* an overlay shows where the view is */
		return;
	}
	scroll_rows(dir * WHEEL_ROWS);
	changed(ev);
	WMFlashScroller(ev->vbar);
}

static void handleMouse(WMEvent *e, void *data)
{
	EditView *ev = data;
	pos_t p;

	if (!docs)
		return;
	switch (e->type) {
	case ButtonPress:
		WMSetFocusToView(ev->view);
		if (e->button >= Button4 && e->button <= Button7) {
			wheel(ev, e->button, e->state);
			return;
		}
		p = offsetAt(ev, e->x, e->y);
		if (e->button == Button2) {	/* the primary selection, there */
			text_point(p);
			WMRequestSelection(ev->view, WMSelectionPrimary, "text/plain;charset=utf-8", pastePrimary, ev);
			break;
		}
		if (e->button == Button3) {
			text_point(p);	/* outside the selection: the cursor there first */
			changed(ev);
			if (ev->context)
				ev->context(ev, e->x_root, e->y_root, ev->contextData);
			return;
		}
		if (e->button != Button1)
			return;
		if (e->time - ev->lastClick < CLICK_TIME && abs(e->x - ev->clickX) < ev->cw &&
		    abs(e->y - ev->clickY) < ev->ch)
			ev->clicks = ev->clicks % 3 + 1;
		else
			ev->clicks = 1;
		ev->lastClick = e->time;
		ev->clickX = e->x;
		ev->clickY = e->y;
		ev->dragging = text_click(p, ev->clicks, (e->state & ShiftMask) != 0, (e->state & Mod1Mask) != 0);
		ev->dragX = e->x;
		ev->dragY = e->y;
		break;
	case MotionNotify:
		if (!ev->dragging || !(e->state & Button1Mask))
			return;
		ev->dragX = e->x;
		ev->dragY = e->y;
		if (ev->dragTimer == NULL)
			dragScroll(ev);
		return;
	case ButtonRelease:
		if (e->button != Button1 || !ev->dragging)
			return;
		ev->dragging = False;
		if (ev->dragTimer) {
			WMDeleteTimerHandler(ev->dragTimer);
			ev->dragTimer = NULL;
		}
		break;
	default:
		return;
	}
	ownPrimary(ev);
	restartBlink(ev);
	changed(ev);
}

static void scrolled(WMWidget *w, void *data)
{
	EditView *ev = data;
	pos_t pos, total, shown;
	long most;

	if (!docs)
		return;
	if (w == ev->hbar) {
		most = widest_row(view_rows);
		if (most < (long)D->left + view_cols)
			most = (long)D->left + view_cols;
		switch (WMGetScrollerHitPart(w)) {
		case WSDecrementLine: case WSDecrementWheel: setLeft(ev, (long)D->left - WHEEL_COLS); break;
		case WSIncrementLine: case WSIncrementWheel: setLeft(ev, (long)D->left + WHEEL_COLS); break;
		case WSDecrementPage: setLeft(ev, (long)D->left - view_cols); break;
		case WSIncrementPage: setLeft(ev, (long)D->left + view_cols); break;
		case WSKnob: setLeft(ev, (long)(WMGetScrollerValue(w) * (float)(most - view_cols) + 0.5f)); break;
		default: break;
		}
		return;
	}
	switch (WMGetScrollerHitPart(w)) {
	case WSDecrementLine: scroll_rows(-1); break;
	case WSIncrementLine: scroll_rows(1); break;
	case WSDecrementWheel: scroll_rows(-WHEEL_ROWS); break;
	case WSIncrementWheel: scroll_rows(WHEEL_ROWS); break;
	case WSDecrementPage: scroll_rows(-(view_rows - 1)); break;
	case WSIncrementPage: scroll_rows(view_rows - 1); break;
	case WSKnob:
	case WSKnobSlot:
		bar_measure(&pos, &total, &shown);
		if (total > shown)
			scroll_to((pos_t)(WMGetScrollerValue(w) * (float)(total - shown) + 0.5f));
		break;
	default:
		return;
	}
	layout(ev);
	updateScrollers(ev);
	WMRedisplayView(ev->area);
	if (ev->changed)
		ev->changed(ev, ev->changedData);
}

/* ------------------------------------------------------------------ */
/* The keys                                                           */
/* ------------------------------------------------------------------ */

/* a keysym as the text layer tells keys: 0 for none */
static unsigned long keyOf(unsigned ks)
{
	switch (ks) {
	case WK_Up: case WK_KP_Up: return KC_UP;
	case WK_Down: case WK_KP_Down: return KC_DOWN;
	case WK_Left: case WK_KP_Left: return KC_LEFT;
	case WK_Right: case WK_KP_Right: return KC_RIGHT;
	case WK_Home: case WK_KP_Home: return KC_HOME;
	case WK_End: case WK_KP_End: return KC_END;
	case WK_Page_Up: case WK_KP_Page_Up: return KC_PGUP;
	case WK_Page_Down: case WK_KP_Page_Down: return KC_PGDN;
	case WK_Insert: return KC_INS;
	case WK_Delete: case WK_KP_Delete: return KC_DEL;
	case WK_BackSpace: return KC_BACKSPACE;
	case WK_Return: case WK_KP_Enter: return KC_ENTER;
	case WK_Tab: case WK_ISO_Left_Tab: return KC_TAB;
	case WK_Escape: return KC_ESC;
	case WK_F1 + 2: return KC_F3;
	}
	if (ks >= 0x1000000)	/* a Unicode keysym */
		return ks - 0x1000000;
	if (ks >= 0x20 && ks < 0x100)	/* Latin-1: the character */
		return ks >= 'a' && ks <= 'z' ? ks - 'a' + 'A' : ks;
	return 0;
}

int EVKeyMods(unsigned state)
{
	return (state & ShiftMask ? KM_SHIFT : 0) | (state & ControlMask ? KM_CTRL : 0) |
		(state & Mod1Mask ? KM_ALT : 0);
}

unsigned long EVKey(unsigned keysym)
{
	return keyOf(keysym);
}

static Bool typedText(WMEvent *e)
{
	unsigned char c = (unsigned char)e->text[0];

	return c >= 0x20 && c != 0x7f && !(e->state & (ControlMask | Mod1Mask));
}

static void handleKey(WMEvent *e, void *data)
{
	EditView *ev = data;
	unsigned long key;
	int mods, t, a;
	Bool typed;

	if (e->type != KeyPress || !docs)
		return;
	key = keyOf(e->keysym);
	mods = EVKeyMods(e->state);
	typed = typedText(e);
	t = key ? key_command(mods, key) : 0;
	a = key ? command_of_key(mods, key) : A_NONE;
	if (!t && !typed && a == A_NONE)
		return;	/* not the editor's */
	/* a key of no command of the text: one cursor again */
	if (D->nmc && !t && !typed && !command_keeps_cursors(a))
		mc_clear();
	if (t) {
		text_do(t);
	} else if (typed) {
		const char *s = e->text;
		int n;

		while (*s) {
			rune c = utf8_decode(s, (int)strlen(s), &n);

			if (c >= 0x20 && c != 0x7f)
				text_type(c);
			s += n > 0 ? n : 1;
		}
	} else if (ev->command) {
		ev->command(a, ev->commandData);
	}
	ownPrimary(ev);
	restartBlink(ev);
	changed(ev);
}

/* ------------------------------------------------------------------ */
/* The widget                                                         */
/* ------------------------------------------------------------------ */

static void didResize(void *self, WMNotification *notif)
{
	EditView *ev = self;

	(void)notif;
	EVUpdate(ev);
}

static void scrollersChanged(void *self, WMNotification *notif)
{
	(void)notif;
	EVUpdate(self);
}

static void handleDestroy(WMEvent *e, void *data)
{
	EditView *ev = data;

	if (e->type != DestroyNotify)
		return;
	if (ev->blinkTimer)
		WMDeleteTimerHandler(ev->blinkTimer);
	if (ev->stepping)
		WMDeleteIdleHandler(ev->stepping);
	if (ev->dragTimer)
		WMDeleteTimerHandler(ev->dragTimer);
	WMRemoveNotificationObserver(ev);
	releaseColours(ev);
	if (ev->font)
		WMReleaseFont(ev->font);
	free(ev);
}

void EVSetFont(EditView *ev, WMFont *font)
{
	if (font == NULL)
		font = defaultFont(ev->scr);
	else
		WMRetainFont(font);
	if (font == NULL)
		return;
	if (ev->font)
		WMReleaseFont(ev->font);
	ev->font = font;
	measureFont(ev);
	rows_forget();
	EVUpdate(ev);
}

WMFont *EVFont(EditView *ev)
{
	return ev->font;
}

EditView *EVCreate(WMWidget *parent)
{
	EditView *ev = calloc(1, sizeof(EditView));
	struct palette pal;

	if (editClass == 0)
		editClass = W_RegisterUserWidget();
	ev->widgetClass = editClass;
	ev->scr = WMWidgetScreen(parent);
	ev->view = WMCreateView(WMWidgetView(parent), ev);
	WMSetViewAcceptsFocus(ev->view, True);
	WMSetViewHandlesTab(ev->view, True);
	WMSetViewPaintProc(ev->view, paintBackground, ev);
	ev->area = WMCreateView(ev->view, NULL);
	WMSetViewPaintProc(ev->area, paintArea, ev);
	WMMapView(ev->area);
	WMSetWidgetCursor(ev, WCText);
	ev->vbar = WMCreateScroller(ev);
	ev->hbar = WMCreateScroller(ev);
	WMResizeWidget(ev->hbar, 100, (unsigned)W_GetScrollerWidth());	/* wider than tall: horizontal */
	WMSetScrollerAction(ev->vbar, scrolled, ev);
	WMSetScrollerAction(ev->hbar, scrolled, ev);
	WMMapWidget(ev->vbar);
	palette_make(&pal, palette_light);
	EVSetPalette(ev, &pal);
	ev->font = defaultFont(ev->scr);
	measureFont(ev);
	ev->cursorOn = True;
	WMCreateEventHandler(ev->view, KeyPressMask, handleKey, ev);
	WMCreateEventHandler(ev->view, FocusChangeMask, handleFocus, ev);
	WMCreateEventHandler(ev->view, StructureNotifyMask, handleDestroy, ev);
	WMCreateEventHandler(ev->area, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, handleMouse, ev);
	WMSetViewNotifySizeChanges(ev->view, True);
	WMAddNotificationObserver(didResize, ev, WMViewSizeDidChangeNotification, ev->view);
	WMAddNotificationObserver(scrollersChanged, ev, WMScrollerDefaultsDidChangeNotification, ev->scr);
	return ev;
}

WMView *EVView(EditView *ev)
{
	return ev->view;
}

void EVSetCommandAction(EditView *ev, void (*action)(int, void *), void *data)
{
	ev->command = action;
	ev->commandData = data;
}

void EVSetChangeAction(EditView *ev, void (*action)(EditView *, void *), void *data)
{
	ev->changed = action;
	ev->changedData = data;
}

void EVSetContextAction(EditView *ev, void (*action)(EditView *, int, int, void *), void *data)
{
	ev->context = action;
	ev->contextData = data;
}

void EVSetZoomAction(EditView *ev, void (*action)(EditView *, int, void *), void *data)
{
	ev->zoom = action;
	ev->zoomData = data;
}

WMPoint EVCursorScreenPosition(EditView *ev)
{
	WMPoint at = WMGetViewScreenPosition(ev->area);
	pos_t rs;
	int row = 0;

	if (!docs)
		return at;
	for (rs = D->top; rs != POS_NONE && row < view_rows; rs = row_next(rs), row++) {
		pos_t nx = row_next(rs);

		if (D->cur >= rs && (nx == POS_NONE || D->cur < nx)) {
			at.x += colX(ev, col_of(rs, D->cur));
			break;
		}
	}
	at.y += (row + 1) * ev->ch;
	return at;
}

void EVCellSize(EditView *ev, int *width, int *height)
{
	*width = ev->cw;
	*height = ev->ch;
}
