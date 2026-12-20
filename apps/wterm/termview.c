/*
 * termview.c -- the terminal widget of wterm
 *
 * A libwings widget made of a NeXT style scroller and the text area. It
 * paints the cells of the emulator with the built-in monospace font,
 * draws box drawing and block characters itself so they join across
 * cells, and turns keys, mouse and selections into what the program on
 * the pty expects (xterm encodings, as rxvt-unicode also sends them).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "termview.h"
#include <WINGs/WDesktop.h>
#include "vt.h"
#include "pty.h"

#include <ctype.h>
#include <wctype.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#define SCROLLER_WIDTH 20
#define RGB_CACHE 64
#define BLINK_TIME 500
#define SYNC_TIMEOUT 150	/* ms a frame (mode 2026) may hold the painting back */

struct TermView {
	int widgetClass;	/* the first two members of every widget */
	WMView *view;

	WMScreen *scr;
	WMView *textView;
	WMScroller *scroller;
	VT *vt;
	TermConfig cfg;

	WMFont *baseFont;	/* as configured */
	char *fontName;	/* its name in the configuration (NULL: the system monospace) */
	WMFont *fonts[4];	/* regular, bold, italic, bold italic at the current size */
	int fontSize, defaultFontSize;
	void (*resizeAction)(TermView *, unsigned, unsigned, void *);
	struct {
		unsigned mods, keysym;
	} keys[TV_ACTION_COUNT][TV_MAX_KEYS];
	int nKeys[TV_ACTION_COUNT];
	WMColor *hlBg, *hlFg;	/* selection colors, NULL: reverse video */
	void *resizeData;
	int cw, ch, ascent;
	WMColor *palette[256];
	WMColor *fg, *bg, *cursorColor;
	/* as configured: what a program's change goes back to (OSC 104, 110...) */
	WMColor *basePalette[256];
	WMColor *baseFg, *baseBg, *baseCursor;
	WMColor *bgSeen;	/* the background at cfg.opacity: NULL, opaque */
	struct {
		uint32_t rgb;
		WMColor *color;
	} rgbCache[RGB_CACHE];
	int rgbNext;

	int pty;
	int ptyCols, ptyRows, ptyCw, ptyCh;	/* the size the pty was last given */
	pid_t child;
	WMHandlerID ptyHandler;
	WMHandlerID writeHandler;	/* what is queued for the program goes when the pty takes it */
	char *outBuf;
	size_t outLen, outOff, outCap;
	int viewOffset;	/* lines scrolled back */

	/* selection, in vt_line() rows */
	Bool selecting, hasSelection;
	int selAnchorRow, selAnchorCol, selRow, selCol;
	int selMode;	/* 1 char, 2 word, 3 line */
	unsigned long lastClickTime;
	int clickCount;
	char *selectionText;
	WMArray *pastedFiles;	/* the images pasted: files removed with the terminal */
	WMMenu *menu;	/* the right button's: Copy (with a selection), Paste, Select All, Preferences */
	char *menuUri;	/* the link the menu opened on: Open Link, Copy Link */
	Bool menuOutput;	/* it opened on the output of a command (OSC 133): Select Command Output */
	int outR0, outC0, outR1, outC1;
	void (*newWindowAction)(TermView *, const char *, void *);
	void *newWindowData;
	WMDBus *bus;	/* the session's, for the notifications (OSC 9, 777) */
	WMHandlerID busHandler;
	/* the link under the pointer: an OSC 8 one (link, its cells) or an
	   address found in the text (rows r0 to r1, columns c0 of r0 to c1 of
	   r1); underlined, opened with Ctrl and a click */
	struct {
		char *uri;	/* NULL: none */
		unsigned link;
		int r0, c0, r1, c1;
	} hover;
	/* the search of the scrollback and the screen: a bar over the text,
	   the matches (rows of vt_line, sorted), the one shown selected */
	struct {
		WMBox *bar;
		WMTextField *field;
		WMButton *matchCase;
		WMLabel *result;
		WMTextFieldDelegate delegate;
		struct TVMatch {
			int r0, c0, r1, c1;	/* c1 its last cell */
		} *m;
		int n, cap, current;
		Bool stale;	/* the text changed: looked for again at the next step */
	} find;
	/* an input method: the text it composes (shown at the cursor, not yet the program's),
	   its cursor in bytes (-1: hidden); the cursor's box it was told last */
	char *preedit;
	int preeditCursor;
	int imeRect[4];
	int pointerX, pointerY;
	Bool pointerIn;
	Bool ctrlHeld;	/* the links show only with Ctrl held, as they open with it */
	Bool shiftHeld;	/* the mouse selects with Shift held, even when the program takes it */
	WMCursorShape pointerShape;	/* the text view's, set last */
	void (*prefsAction)(TermView *, void *);
	void *prefsData;

	Bool focused, cursorOn, visualFlash;
	Bool textShown;	/* the blinking text's phase: off hides it */
	Bool scrollerShown;
	WMHandlerID blinkTimer, flashTimer, textBlinkTimer;
	WMHandlerID syncTimer;	/* mode 2026 left on too long: painted anyway */
	unsigned lastMouseButton;
	int lastMouseRow, lastMouseCol;	/* last motion reported */

	void (*titleAction)(TermView *, const char *, void *);
	void *titleData;
};

static int termClass = 0;

/*
 * What goes to the program is queued when the pty takes no more (a long
 * paste into a program that answers with as much output): written as it
 * takes it (a write handler), while what it prints is still read. A
 * blocking write here once hung wterm and the program on each other.
 */
static void ptyFlush(TermView *tv);

static void ptyWritable(int fd, int mask, void *data)
{
	(void)fd;
	if (mask & WIWriteMask)
		ptyFlush(data);
}

static void ptyFlush(TermView *tv)
{
	while (tv->outLen > tv->outOff && tv->pty >= 0) {
		ssize_t n = write(tv->pty, tv->outBuf + tv->outOff, tv->outLen - tv->outOff);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			if (tv->writeHandler == NULL)
				tv->writeHandler = WMAddInputHandler(tv->pty, WIWriteMask, ptyWritable, tv);
			return;
		}
		if (n <= 0)
			break;	/* the program is gone: what is left is dropped */
		tv->outOff += (size_t)n;
	}
	tv->outLen = tv->outOff = 0;
	if (tv->writeHandler) {
		WMDeleteInputHandler(tv->writeHandler);
		tv->writeHandler = NULL;
	}
}

static void ptyWrite(TermView *tv, const char *s, size_t len)
{
	if (tv->pty < 0 || len == 0)
		return;
	if (tv->outOff > 0 && tv->outOff == tv->outLen)
		tv->outLen = tv->outOff = 0;
	if (tv->outLen + len > tv->outCap) {
		size_t cap = tv->outCap ? tv->outCap : 4096;

		/* what was written already goes first */
		if (tv->outOff > 0) {
			memmove(tv->outBuf, tv->outBuf + tv->outOff, tv->outLen - tv->outOff);
			tv->outLen -= tv->outOff;
			tv->outOff = 0;
		}
		while (cap < tv->outLen + len)
			cap *= 2;
		if (cap != tv->outCap) {
			tv->outBuf = wrealloc(tv->outBuf, cap);
			tv->outCap = cap;
		}
	}
	memcpy(tv->outBuf + tv->outLen, s, len);
	tv->outLen += len;
	if (tv->writeHandler == NULL)	/* else it goes when the pty takes it */
		ptyFlush(tv);
}

static void ptyWriteStr(TermView *tv, const char *s)
{
	vt_user_input(tv->vt);
	ptyWrite(tv, s, strlen(s));
}

/* ------------------------------------------------------------------ */
/* Colors                                                             */
/* ------------------------------------------------------------------ */

const char *const TVDefaultColors[16] = {
	/* the rxvt-unicode palette */
	"#000000", "#cd0000", "#00cd00", "#cdcd00", "#0000cd", "#cd00cd", "#00cdcd", "#faebd7",
	"#404040", "#ff0000", "#00ff00", "#ffff00", "#0000ff", "#ff00ff", "#00ffff", "#ffffff"
};

static WMColor *namedColor(WMScreen *scr, const char *name, const char *fallback)
{
	WMColor *c = name ? WMCreateNamedColor(scr, name, True) : NULL;

	if (c == NULL)
		c = WMCreateNamedColor(scr, fallback, True);
	return c;
}

/* the colors of a configuration; the strings are read here, never kept */
static void makePalette(TermView *tv, const TermConfig *cfg)
{
	WMScreen *scr = tv->scr;
	int i;

	for (i = 0; i < 16; i++)
		tv->palette[i] = namedColor(scr, cfg->colors[i], TVDefaultColors[i]);
	/* the xterm 6x6x6 cube and gray ramp */
	for (i = 16; i < 232; i++) {
		static const int level[6] = { 0, 95, 135, 175, 215, 255 };
		int n = i - 16;

		tv->palette[i] = WMCreateRGBColor(scr, (unsigned short)(level[n / 36] * 257),
						  (unsigned short)(level[(n / 6) % 6] * 257),
						  (unsigned short)(level[n % 6] * 257), True);
	}
	for (i = 232; i < 256; i++) {
		int v = 8 + (i - 232) * 10;

		tv->palette[i] = WMCreateRGBColor(scr, (unsigned short)(v * 257), (unsigned short)(v * 257),
						  (unsigned short)(v * 257), True);
	}
	tv->fg = namedColor(scr, cfg->foreground, "#e5e5e5");
	tv->bg = namedColor(scr, cfg->background, "black");
	tv->cursorColor = cfg->cursorColor ? namedColor(scr, cfg->cursorColor, "#e5e5e5") : NULL;
	tv->hlBg = cfg->highlightColor ? WMCreateNamedColor(scr, cfg->highlightColor, True) : NULL;
	tv->hlFg = cfg->highlightTextColor ? WMCreateNamedColor(scr, cfg->highlightTextColor, True) : NULL;
	for (i = 0; i < 256; i++)
		tv->basePalette[i] = WMRetainColor(tv->palette[i]);
	tv->baseFg = WMRetainColor(tv->fg);
	tv->baseBg = WMRetainColor(tv->bg);
	tv->baseCursor = WMRetainColor(tv->cursorColor);
	if (cfg->opacity > 0 && cfg->opacity < 100) {
		int o = WMAX(cfg->opacity, 50);	/* never so little that what is behind gets in the way of the text */

		tv->bgSeen = WMCreateRGBAColor(scr, WMRedComponentOfColor(tv->bg), WMGreenComponentOfColor(tv->bg),
					       WMBlueComponentOfColor(tv->bg), (unsigned short)(o * 65535 / 100), True);
	}
}

static void releasePalette(TermView *tv)
{
	int i;

	for (i = 0; i < 256; i++) {
		WMReleaseColor(tv->palette[i]);
		WMReleaseColor(tv->basePalette[i]);
		tv->palette[i] = tv->basePalette[i] = NULL;
	}
	WMReleaseColor(tv->baseFg);
	WMReleaseColor(tv->baseBg);
	WMReleaseColor(tv->baseCursor);
	tv->baseFg = tv->baseBg = tv->baseCursor = NULL;
	WMReleaseColor(tv->fg);
	WMReleaseColor(tv->bg);
	WMReleaseColor(tv->cursorColor);
	WMReleaseColor(tv->hlBg);
	WMReleaseColor(tv->hlFg);
	WMReleaseColor(tv->bgSeen);
	tv->bgSeen = NULL;
	tv->fg = tv->bg = tv->cursorColor = tv->hlBg = tv->hlFg = NULL;
}

static WMColor *colorOf(TermView *tv, uint32_t c, Bool isFg)
{
	int i;

	if (c == VT_DEFAULT_FG)
		return vt_reverse_video(tv->vt) ? tv->bg : tv->fg;
	if (c == VT_DEFAULT_BG)
		return vt_reverse_video(tv->vt) ? tv->fg : tv->bg;
	if (c < 256)
		return tv->palette[c];
	for (i = 0; i < RGB_CACHE; i++)
		if (tv->rgbCache[i].color && tv->rgbCache[i].rgb == c)
			return tv->rgbCache[i].color;
	i = tv->rgbNext;
	tv->rgbNext = (tv->rgbNext + 1) % RGB_CACHE;
	WMReleaseColor(tv->rgbCache[i].color);
	tv->rgbCache[i].rgb = c;
	tv->rgbCache[i].color = WMCreateRGBColor(tv->scr, (unsigned short)(((c >> 16) & 0xff) * 257),
						 (unsigned short)(((c >> 8) & 0xff) * 257),
						 (unsigned short)((c & 0xff) * 257), True);
	(void)isFg;
	return tv->rgbCache[i].color;
}

/* ------------------------------------------------------------------ */
/* Geometry                                                           */
/* ------------------------------------------------------------------ */

static int textX(TermView *tv)
{
	return tv->cfg.border;
}

static void cellAt(TermView *tv, int px, int py, int *row, int *col)
{
	int c = (px - textX(tv)) / tv->cw, r = (py - tv->cfg.border) / tv->ch;

	if (px < textX(tv))
		c = 0;
	if (py < tv->cfg.border)
		r = py < 0 ? -1 : 0;
	if (c >= vt_cols(tv->vt))
		c = vt_cols(tv->vt) - 1;
	*col = c < 0 ? 0 : c;
	*row = r;
}

void TVCellSize(TermView *tv, int *width, int *height)
{
	*width = tv->cw;
	*height = tv->ch;
}

/* the scroll bar's width; it takes space from the text only when pinned */
static int scrollBarWidth(TermView *tv)
{
	if (tv->cfg.scrollBarWidth > 0)
		return tv->cfg.scrollBarWidth;
	if (tv->cfg.scrollBarPinned)
		return SCROLLER_WIDTH;
	/* over the text: the thinnest classic knob that keeps its shape */
	return tv->cfg.scrollStyle && strcmp(tv->cfg.scrollStyle, "modern") == 0 ? 10 : 14;
}

static int reservedWidth(TermView *tv)
{
	return tv->cfg.scrollBar && tv->cfg.scrollBarPinned ? scrollBarWidth(tv) : 0;
}

void TVSizeForCells(TermView *tv, int cols, int rows, unsigned *width, unsigned *height)
{
	*width = (unsigned)(cols * tv->cw + 2 * tv->cfg.border + reservedWidth(tv));
	*height = (unsigned)(rows * tv->ch + 2 * tv->cfg.border);
}

WMView *TVView(TermView *tv)
{
	return tv->view;
}

static void updateScroller(TermView *tv)
{
	int sb = vt_scrollback_count(tv->vt), rows = vt_rows(tv->vt);

	if (tv->scroller == NULL)
		return;
	/* only when there is something to scroll: never for full screen programs
	 * (editors, pagers: the alternate screen has no scrollback) */
	if (tv->cfg.scrollBarPinned && tv->cfg.scrollBarAutoHide) {
		Bool show = sb > 0;

		if (show != tv->scrollerShown) {
			tv->scrollerShown = show;
			if (show)
				WMMapWidget(tv->scroller);
			else
				WMUnmapWidget(tv->scroller);
			WMRedisplayView(tv->view);
		}
	}
	if (sb == 0)
		WMSetScrollerParameters(tv->scroller, 0, 1);
	else
		WMSetScrollerParameters(tv->scroller, (float)(sb - tv->viewOffset) / (float)sb,
					(float)rows / (float)(rows + sb));
}

static void redrawAll(TermView *tv)
{
	vt_mark_all_dirty(tv->vt);
	WMRedisplayView(tv->textView);
}

/* repaints the rows the emulator marked */
static void redrawDirty(TermView *tv)
{
	int r, rows = vt_rows(tv->vt);

	if (tv->viewOffset != 0) {
		/* scrolled back: rows move as output comes; repaint all */
		if (vt_any_dirty(tv->vt))
			WMRedisplayView(tv->textView);
		return;
	}
	for (r = 0; r < rows; r++) {
		VTLine *l = vt_line(tv->vt, r);

		if (l && l->dirty)
			WMRedisplayViewRect(tv->textView, 0, tv->cfg.border + r * tv->ch,
					    WMGetViewSize(tv->textView).width, (unsigned)tv->ch);
	}
}

static void updateHover(TermView *tv);
static void updateTextInput(TermView *tv);

static void scrollView(TermView *tv, int offset)
{
	int max = vt_scrollback_count(tv->vt);

	if (offset < 0)
		offset = 0;
	if (offset > max)
		offset = max;
	if (offset == tv->viewOffset)
		return;
	tv->viewOffset = offset;
	updateScroller(tv);
	if (tv->scroller && !tv->cfg.scrollBarPinned)
		WMFlashScroller(tv->scroller);	/* the overlay shows where the view is */
	if (tv->pointerIn)
		updateHover(tv);
	updateTextInput(tv);
	redrawAll(tv);
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

/* the cell is part of the link under the pointer */
static Bool hovered(TermView *tv, VTCell *cell, int row, int col)
{
	if (tv->hover.uri == NULL)
		return False;
	if (tv->hover.link)
		return cell->link == tv->hover.link;
	if (row < tv->hover.r0 || row > tv->hover.r1)
		return False;
	return !(row == tv->hover.r0 && col < tv->hover.c0) && !(row == tv->hover.r1 && col > tv->hover.c1);
}

/* the cell is part of a match of the search (they are sorted and apart) */
static Bool inMatch(TermView *tv, int row, int col)
{
	int lo = 0, hi = tv->find.n - 1, at = -1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		struct TVMatch *m = &tv->find.m[mid];

		if (m->r0 < row || (m->r0 == row && m->c0 <= col)) {
			at = mid;
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	if (at < 0)
		return False;
	return tv->find.m[at].r1 > row || (tv->find.m[at].r1 == row && tv->find.m[at].c1 >= col);
}

static Bool selected(TermView *tv, int row, int col)
{
	int r0, c0, r1, c1;

	if (!tv->hasSelection)
		return False;
	if (tv->selAnchorRow < tv->selRow || (tv->selAnchorRow == tv->selRow && tv->selAnchorCol <= tv->selCol)) {
		r0 = tv->selAnchorRow;
		c0 = tv->selAnchorCol;
		r1 = tv->selRow;
		c1 = tv->selCol;
	} else {
		r0 = tv->selRow;
		c0 = tv->selCol;
		r1 = tv->selAnchorRow;
		c1 = tv->selAnchorCol;
	}
	if (row < r0 || row > r1)
		return False;
	if (row == r0 && col < c0)
		return False;
	if (row == r1 && col > c1)
		return False;
	return True;
}

/*
 * Box drawing (U+2500-257F) and block elements (U+2580-259F), drawn with
 * lines and rectangles so neighbouring cells join without gaps.
 */
static Bool paintBoxChar(TermView *tv, WMPainter *p, WMColor *c, uint32_t ch, int x, int y)
{
	int w = tv->cw, h = tv->ch, mx = x + w / 2, my = y + h / 2;
	int l = 0, r = 0, u = 0, d = 0;	/* line weights: 1 light, 2 heavy, 3 double */

	if (ch >= 0x2580 && ch <= 0x259f) {
		switch (ch) {
		case 0x2580: WMPaintFillRect(p, c, x, y, (unsigned)w, (unsigned)(h / 2)); return True;
		case 0x2584: WMPaintFillRect(p, c, x, my, (unsigned)w, (unsigned)(h - h / 2)); return True;
		case 0x2588: WMPaintFillRect(p, c, x, y, (unsigned)w, (unsigned)h); return True;
		case 0x258c: WMPaintFillRect(p, c, x, y, (unsigned)(w / 2), (unsigned)h); return True;
		case 0x2590: WMPaintFillRect(p, c, mx, y, (unsigned)(w - w / 2), (unsigned)h); return True;
		case 0x2591:
		case 0x2592:
		case 0x2593: {
			int i, j, step = ch == 0x2591 ? 4 : ch == 0x2592 ? 2 : 1;

			for (j = 0; j < h; j++)
				for (i = 0; i < w; i++)
					if (ch == 0x2593 ? ((i + j) % 4 != 0) : ((i + j) % step == 0 && (step != 4 || j % 2 == 0)))
						WMPaintPoint(p, c, x + i, y + j);
			return True;
		}
		default:
			if (ch >= 0x2581 && ch <= 0x2587) {	/* lower eighths */
				int eh = h * (int)(ch - 0x2580) / 8;

				WMPaintFillRect(p, c, x, y + h - eh, (unsigned)w, (unsigned)eh);
				return True;
			}
			if (ch >= 0x2589 && ch <= 0x258f) {	/* left eighths */
				int ew = w * (int)(0x2590 - ch) / 8;

				WMPaintFillRect(p, c, x, y, (unsigned)ew, (unsigned)h);
				return True;
			}
			return False;
		}
	}
	if (ch < 0x2500 || ch > 0x257f)
		return False;
	switch (ch) {
	case 0x2500: l = r = 1; break;
	case 0x2501: l = r = 2; break;
	case 0x2502: u = d = 1; break;
	case 0x2503: u = d = 2; break;
	case 0x250c: r = d = 1; break;
	case 0x250f: r = d = 2; break;
	case 0x2510: l = d = 1; break;
	case 0x2513: l = d = 2; break;
	case 0x2514: r = u = 1; break;
	case 0x2517: r = u = 2; break;
	case 0x2518: l = u = 1; break;
	case 0x251b: l = u = 2; break;
	case 0x251c: u = d = r = 1; break;
	case 0x2523: u = d = r = 2; break;
	case 0x2524: u = d = l = 1; break;
	case 0x252b: u = d = l = 2; break;
	case 0x252c: l = r = d = 1; break;
	case 0x2533: l = r = d = 2; break;
	case 0x2534: l = r = u = 1; break;
	case 0x253b: l = r = u = 2; break;
	case 0x253c: l = r = u = d = 1; break;
	case 0x254b: l = r = u = d = 2; break;
	case 0x2550: l = r = 3; break;
	case 0x2551: u = d = 3; break;
	case 0x2554: r = d = 3; break;
	case 0x2557: l = d = 3; break;
	case 0x255a: r = u = 3; break;
	case 0x255d: l = u = 3; break;
	case 0x2560: u = d = r = 3; break;
	case 0x2563: u = d = l = 3; break;
	case 0x2566: l = r = d = 3; break;
	case 0x2569: l = r = u = 3; break;
	case 0x256c: l = r = u = d = 3; break;
	case 0x256d: r = d = 1; break;	/* rounded corners drawn square */
	case 0x256e: l = d = 1; break;
	case 0x256f: l = u = 1; break;
	case 0x2570: r = u = 1; break;
	case 0x2574: l = 1; break;
	case 0x2575: u = 1; break;
	case 0x2576: r = 1; break;
	case 0x2577: d = 1; break;
	default:
		return False;
	}
#define HLINE(x0, x1, wgt) \
	do { \
		if ((wgt) == 3) { \
			WMPaintLine(p, c, (x0), my - 1, (x1), my - 1); \
			WMPaintLine(p, c, (x0), my + 1, (x1), my + 1); \
		} else { \
			WMPaintLine(p, c, (x0), my, (x1), my); \
			if ((wgt) == 2) \
				WMPaintLine(p, c, (x0), my + 1, (x1), my + 1); \
		} \
	} while (0)
#define VLINE(y0, y1, wgt) \
	do { \
		if ((wgt) == 3) { \
			WMPaintLine(p, c, mx - 1, (y0), mx - 1, (y1)); \
			WMPaintLine(p, c, mx + 1, (y0), mx + 1, (y1)); \
		} else { \
			WMPaintLine(p, c, mx, (y0), mx, (y1)); \
			if ((wgt) == 2) \
				WMPaintLine(p, c, mx + 1, (y0), mx + 1, (y1)); \
		} \
	} while (0)
	if (l)
		HLINE(x, mx + (l == 3 ? 1 : 0), l);
	if (r)
		HLINE(mx - (r == 3 ? 1 : 0), x + w - 1, r);
	if (u)
		VLINE(y, my + (u == 3 ? 1 : 0), u);
	if (d)
		VLINE(my - (d == 3 ? 1 : 0), y + h - 1, d);
#undef HLINE
#undef VLINE
	return True;
}

/* the program's cursor style (DECSCUSR), or cursorShape when it set none */
static int cursorStyle(TermView *tv)
{
	int s = vt_cursor_style(tv->vt);

	if (s != 0)
		return s;
	return tv->cfg.cursorShape == 1 ? 4 : tv->cfg.cursorShape == 2 ? 6 : 2;
}

/*
 * SGR 4:1 to 4:5 under a cell of w pixels at x, y: single, double, curly,
 * dotted, dashed. The patterns follow x in the row, so they run on
 * unbroken across cells.
 */
static void paintUnderline(TermView *tv, WMPainter *p, WMColor *c, int style, int x, int y, int w)
{
	int base = y + tv->ascent + 1, i;
	int last = y + tv->ch - 1;	/* the lowest row of the cell */

	switch (style) {
	case VT_UL_DOUBLE:
		if (base + 2 > last)
			base = last - 2;
		WMPaintFillRect(p, c, x, base, (unsigned)w, 1);
		WMPaintFillRect(p, c, x, base + 2, (unsigned)w, 1);
		break;
	case VT_UL_CURLY: {
		/* a wave of a cell's width, 3 rows high */
		double period = tv->cw > 4 ? tv->cw : 4;

		if (base + 2 > last)
			base = last - 2;
		for (i = 0; i < w; i++) {
			double s = sin(2.0 * M_PI * (x + i) / period);

			WMPaintFillRect(p, c, x + i, base + 1 - (int)lround(s), 1, 1);
		}
		break;
	}
	case VT_UL_DOTTED:
		for (i = 0; i < w; i++)
			if (((x + i) & 1) == 0)
				WMPaintFillRect(p, c, x + i, base, 1, 1);
		break;
	case VT_UL_DASHED: {
		int dash = tv->cw / 3 > 2 ? tv->cw / 3 : 2;

		for (i = 0; i < w; i++)
			if (((x + i) / dash) % 2 == 0)
				WMPaintFillRect(p, c, x + i, base, 1, 1);
		break;
	}
	default:
		WMPaintFillRect(p, c, x, base, (unsigned)w, 1);
		break;
	}
}

/* the part of a picture a cell shows, at the size cells have now */
static void paintImageTile(TermView *tv, WMPainter *p, VTCell *cell, int x, int y)
{
	int w, h, cw, ch, tx = (int)(cell->tile & 0xffff), ty = (int)(cell->tile >> 16), sx, sy, sw, sh;
	const uint32_t *px = vt_image(tv->vt, cell->image, &w, &h, &cw, &ch);

	if (px == NULL)
		return;
	sx = tx * cw;
	sy = ty * ch;
	if (sx >= w || sy >= h)
		return;
	sw = w - sx < cw ? w - sx : cw;
	sh = h - sy < ch ? h - sy : ch;
	WMPaintScaledARGB(p, px + (size_t)sy * (size_t)w + (size_t)sx, (unsigned)sw, (unsigned)sh, (unsigned)w, x, y,
			  (unsigned)((sw * tv->cw + cw - 1) / cw), (unsigned)((sh * tv->ch + ch - 1) / ch));
}

static void paintCell(TermView *tv, WMPainter *p, VTCell *cell, int row, int col, int x, int y,
		      Bool isCursor)
{
	WMColor *fgc, *bgc;
	uint32_t fg = cell->fg, bg = cell->bg;
	int width = (cell->attr & VT_WIDE) ? 2 : 1;
	Bool reverse = (cell->attr & VT_REVERSE) != 0;
	Bool hidden = (cell->attr & VT_INVISIBLE) || ((cell->attr & VT_BLINK) && !tv->textShown);

	if ((cell->attr & VT_BOLD) && fg < 8 && tv->cfg.boldIsBright)
		fg += 8;	/* bold brightens the first 8 colors, as xterm */
	fgc = colorOf(tv, fg, True);
	bgc = colorOf(tv, bg, False);
	if (selected(tv, row, col)) {
		if (tv->hlBg) {	/* highlightColor, highlightTextColor */
			bgc = tv->hlBg;
			if (tv->hlFg)
				fgc = tv->hlFg;
		} else {
			reverse = !reverse;
		}
	} else if (inMatch(tv, row, col)) {
		/* the other matches of the search: as a marker pen */
		bgc = tv->palette[11];
		fgc = tv->palette[0];
		reverse = False;
	}
	if (tv->visualFlash)
		reverse = !reverse;
	if (reverse) {
		WMColor *t = fgc;

		fgc = bgc;
		bgc = t;
	}
	if (isCursor && tv->focused && tv->cursorOn && cursorStyle(tv) <= 2) {
		/* block cursor */
		bgc = tv->cursorColor ? tv->cursorColor : fgc;
		fgc = reverse ? colorOf(tv, VT_DEFAULT_FG, True) : colorOf(tv, bg, False);
		if (fgc == bgc)
			fgc = tv->bg;
	}
	if (bgc == tv->bg && tv->bgSeen)
		WMPaintSetRect(p, tv->bgSeen, x, y, (unsigned)(tv->cw * width), (unsigned)tv->ch);
	else
		WMPaintFillRect(p, bgc, x, y, (unsigned)(tv->cw * width), (unsigned)tv->ch);
	if (cell->image)
		paintImageTile(tv, p, cell, x, y);
	if (cell->ch && cell->ch != ' ' && !hidden) {
		if (!paintBoxChar(tv, p, fgc, cell->ch, x, y)) {
			char buf[8];
			int n = wutf8_encode(cell->ch, buf);
			WMFont *f = tv->fonts[((cell->attr & VT_BOLD) ? 1 : 0) | ((cell->attr & VT_ITALIC) ? 2 : 0)];

			if (cell->attr & VT_DIM) {
				RColor rc = WMGetRColorFromColor(fgc), rb = WMGetRColorFromColor(bgc);
				WMColor *dim;

				rc.red = (unsigned char)((rc.red + rb.red) / 2);
				rc.green = (unsigned char)((rc.green + rb.green) / 2);
				rc.blue = (unsigned char)((rc.blue + rb.blue) / 2);
				dim = WMCreateColorWithRColor(tv->scr, &rc);
				WMPaintString(p, f, dim, x, y, buf, n);
				WMReleaseColor(dim);
			} else {
				WMPaintString(p, f, fgc, x, y, buf, n);
			}
			if (cell->comb && WMFontHasGlyph(f, cell->comb)) {
				/* combining marks have no advance: drawn over the base */
				n = wutf8_encode(cell->comb, buf);
				WMPaintString(p, f, fgc, x + tv->cw * width, y, buf, n);
			}
		}
	}
	if ((cell->attr & VT_UNDERLINE) && !hidden)
		paintUnderline(tv, p, cell->ul == VT_DEFAULT_FG ? fgc : colorOf(tv, cell->ul, True),
			       (int)VT_UL_STYLE(cell->attr), x, y, tv->cw * width);
	if (!hidden && !(cell->attr & VT_UNDERLINE) && hovered(tv, cell, row, col))
		paintUnderline(tv, p, fgc, VT_UL_SINGLE, x, y, tv->cw * width);
	if ((cell->attr & VT_STRIKE) && !hidden)
		WMPaintLine(p, fgc, x, y + tv->ch / 2, x + tv->cw * width - 1, y + tv->ch / 2);
	if (isCursor && tv->cursorOn) {
		WMColor *cc = tv->cursorColor ? tv->cursorColor : colorOf(tv, VT_DEFAULT_FG, True);
		int style = cursorStyle(tv);

		if (!tv->focused)
			WMPaintRect(p, cc, x, y, (unsigned)(tv->cw * width), (unsigned)tv->ch);
		else if (style == 3 || style == 4)
			WMPaintFillRect(p, cc, x, y + tv->ch - 2, (unsigned)(tv->cw * width), 2);
		else if (style == 5 || style == 6)
			WMPaintFillRect(p, cc, x, y, 2, (unsigned)tv->ch);
	}
}

/* the widget behind the text and the scroller: the terminal background */
static void startTextBlink(TermView *tv);

static void paintBackground(WMView *view, WMPainter *p, void *data)
{
	TermView *tv = data;
	WMSize size = WMGetViewSize(view);

	WMColor *bg = colorOf(tv, VT_DEFAULT_BG, False);

	if (bg == tv->bg && tv->bgSeen)
		WMPaintSetRect(p, tv->bgSeen, 0, 0, size.width, size.height);	/* see-through: not blended over the window */
	else
		WMPaintFillRect(p, bg, 0, 0, size.width, size.height);
}

/*
 * The text an input method composes, over the cells from the cursor on
 * (cut at the row's end), underlined, its own cursor a bar: the program
 * gets it only when written
 */
static void paintPreedit(TermView *tv, WMPainter *p)
{
	int cx, cy, cvis, x, col, n, k, cols = vt_cols(tv->vt), barX = -1;
	const char *s;
	uint32_t cp;
	WMFont *f = tv->fonts[0];
	WMColor *fg = colorOf(tv, VT_DEFAULT_FG, True), *bg = colorOf(tv, VT_DEFAULT_BG, False);

	if (tv->preedit == NULL || tv->viewOffset != 0)
		return;
	vt_cursor(tv->vt, &cx, &cy, &cvis);
	col = cx;
	x = textX(tv) + col * tv->cw;
	for (s = tv->preedit; *s && (k = wutf8_decode(s, strlen(s), &cp)) > 0; s += k) {
		int w = vt_wcwidth(cp) == 2 ? 2 : 1, y = tv->cfg.border + cy * tv->ch;

		if (tv->preeditCursor == (int)(s - tv->preedit))
			barX = x;
		if (col + w > cols)
			break;
		WMPaintFillRect(p, bg, x, y, (unsigned)(tv->cw * w), (unsigned)tv->ch);
		n = k;
		WMPaintString(p, f, fg, x, y, s, n);
		paintUnderline(tv, p, fg, VT_UL_SINGLE, x, y, tv->cw * w);
		x += tv->cw * w;
		col += w;
	}
	if (tv->preeditCursor == (int)(s - tv->preedit))
		barX = x;
	if (barX >= 0)
		WMPaintFillRect(p, tv->cursorColor ? tv->cursorColor : fg, barX, tv->cfg.border + cy * tv->ch, 2,
				(unsigned)tv->ch);
}

static void paintText(WMView *view, WMPainter *p, void *data)
{
	TermView *tv = data;
	WMRect clip = WMPainterGetClip(p);
	WMSize size = WMGetViewSize(view);
	int rows = vt_rows(tv->vt), cols = vt_cols(tv->vt), r, c;
	int cx, cy, cvis;
	Bool blinking = False;
	/* a row is painted only if the clip takes it whole: a part (the
	 * cursor's cell, the scroller's strip) leaves the rest to paint */
	Bool wholeRows = clip.pos.x <= textX(tv) && clip.pos.x + (int)clip.size.width >= textX(tv) + cols * tv->cw;
	int firstRow = (clip.pos.y - tv->cfg.border) / tv->ch;
	int lastRow = (clip.pos.y + (int)clip.size.height - 1 - tv->cfg.border) / tv->ch;

	vt_cursor(tv->vt, &cx, &cy, &cvis);
	/* the borders and the area below the last row */
	WMPaintFillRect(p, colorOf(tv, VT_DEFAULT_BG, False), 0, 0, size.width, (unsigned)tv->cfg.border);
	WMPaintFillRect(p, colorOf(tv, VT_DEFAULT_BG, False), 0, tv->cfg.border + rows * tv->ch, size.width,
			size.height);
	WMPaintFillRect(p, colorOf(tv, VT_DEFAULT_BG, False), 0, 0, (unsigned)tv->cfg.border, size.height);
	WMPaintFillRect(p, colorOf(tv, VT_DEFAULT_BG, False), textX(tv) + cols * tv->cw, 0, size.width,
			size.height);

	if (firstRow < 0)
		firstRow = 0;
	for (r = firstRow; r < rows && r <= lastRow; r++) {
		int lineRow = r - tv->viewOffset;
		VTLine *l = vt_line(tv->vt, lineRow);
		int y = tv->cfg.border + r * tv->ch;

		if (l == NULL) {
			WMPaintFillRect(p, colorOf(tv, VT_DEFAULT_BG, False), textX(tv), y,
					(unsigned)(cols * tv->cw), (unsigned)tv->ch);
			continue;
		}
		for (c = 0; c < cols; c++) {
			VTCell blank = { 0, VT_DEFAULT_FG, VT_DEFAULT_BG, 0, 0, 0, VT_DEFAULT_FG, 0, 0 };
			VTCell *cell = c < l->width ? &l->cells[c] : &blank;

			if (cell->attr & VT_WIDE_CONT)
				continue;
			if (cell->attr & VT_BLINK)
				blinking = True;
			paintCell(tv, p, cell, lineRow, c, textX(tv) + c * tv->cw, y,
				  cvis && tv->viewOffset == 0 && r == cy && c == cx);
		}
		if (wholeRows && y >= clip.pos.y && y + tv->ch <= clip.pos.y + (int)clip.size.height)
			l->dirty = 0;
	}
	if (blinking)
		startTextBlink(tv);
	paintPreedit(tv, p);
}

/* ------------------------------------------------------------------ */
/* Selection                                                          */
/* ------------------------------------------------------------------ */

/* the characters that end a word: cutchars, as in rxvt-unicode */
static Bool isWordChar(TermView *tv, uint32_t c)
{
	return c != 0 && c != ' ' && !(c < 0x80 && strchr(tv->cfg.cutChars, (int)c));
}

static void extendToWords(TermView *tv, int *r0, int *c0, int *r1, int *c1)
{
	VTLine *l = vt_line(tv->vt, *r0);

	while (l && *c0 > 0 && isWordChar(tv, l->cells[*c0 - 1].ch) && isWordChar(tv, l->cells[*c0].ch))
		(*c0)--;
	l = vt_line(tv->vt, *r1);
	while (l && *c1 < vt_cols(tv->vt) - 1 && isWordChar(tv, l->cells[*c1 + 1].ch) && isWordChar(tv, l->cells[*c1].ch))
		(*c1)++;
}

static void normalizeSelection(TermView *tv)
{
	int r0 = tv->selAnchorRow, c0 = tv->selAnchorCol, r1 = tv->selRow, c1 = tv->selCol;

	if (r0 > r1 || (r0 == r1 && c0 > c1)) {
		int t;

		t = r0, r0 = r1, r1 = t;
		t = c0, c0 = c1, c1 = t;
	}
	if (tv->selMode == 2) {
		extendToWords(tv, &r0, &c0, &r1, &c1);
	} else if (tv->selMode == 3) {
		c0 = 0;
		c1 = vt_cols(tv->vt) - 1;
	}
	tv->selAnchorRow = r0;
	tv->selAnchorCol = c0;
	tv->selRow = r1;
	tv->selCol = c1;
}

static char *selectionString(TermView *tv)
{
	WMData *out = WMCreateDataWithCapacity(256);
	int r, c;
	char zero = 0, *s;

	for (r = tv->selAnchorRow; r <= tv->selRow; r++) {
		VTLine *l = vt_line(tv->vt, r);
		int from = r == tv->selAnchorRow ? tv->selAnchorCol : 0;
		int to = r == tv->selRow ? tv->selCol : vt_cols(tv->vt) - 1;
		unsigned lineStart = WMGetDataLength(out), end;

		if (l == NULL)
			continue;
		for (c = from; c <= to && c < l->width; c++) {
			char buf[8];
			int n;

			if (l->cells[c].attr & VT_WIDE_CONT)
				continue;
			n = wutf8_encode(l->cells[c].ch ? l->cells[c].ch : ' ', buf);
			WMAppendDataBytes(out, buf, (unsigned)n);
			if (l->cells[c].comb) {
				n = wutf8_encode(l->cells[c].comb, buf);
				WMAppendDataBytes(out, buf, (unsigned)n);
			}
		}
		/* no trailing blanks; a line break unless the line wrapped */
		end = WMGetDataLength(out);
		while (end > lineStart && ((const char *)WMDataBytes(out))[end - 1] == ' ')
			end--;
		WMSetDataLength(out, end);
		if (r < tv->selRow && !(l->wrapped && to == vt_cols(tv->vt) - 1))
			WMAppendDataBytes(out, "\n", 1);
	}
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

static WMData *convertSelection(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	TermView *tv = cdata;

	(void)view;
	(void)sel;
	(void)mime;
	if (tv->selectionText == NULL)
		return NULL;
	return WMCreateDataWithBytes(tv->selectionText, (unsigned)strlen(tv->selectionText));
}

static void lostSelection(WMView *view, WMSelectionType sel, void *cdata)
{
	TermView *tv = cdata;

	(void)view;
	if (sel == WMSelectionPrimary && tv->hasSelection) {
		tv->hasSelection = False;
		redrawAll(tv);
	}
}

static WMSelectionProcs selectionProcs = { convertSelection, lostSelection, NULL };

static void ownSelection(TermView *tv)
{
	wfree(tv->selectionText);
	tv->selectionText = selectionString(tv);
	if (*tv->selectionText)
		WMCreateSelectionHandler(tv->view, WMSelectionPrimary, &selectionProcs, tv);
}

/*
 * The selection is of a text, not of a place: the rows moved up by the
 * lines the screen scrolled, and the highlight taken off once its text is
 * gone (past the top of the scrollback) or no longer the one selected
 * (written over, erased, a resize that cut it otherwise). What was copied
 * stays to be pasted.
 */
static void followSelection(TermView *tv, unsigned long scrolled, Bool reflowed)
{
	char *now;

	if (!tv->hasSelection)
		return;
	tv->selAnchorRow -= (int)scrolled;
	tv->selRow -= (int)scrolled;
	if (tv->selecting)	/* still being made: the pointer's row follows when it moves */
		return;
	if (tv->selAnchorRow < -vt_scrollback_count(tv->vt)) {
		tv->hasSelection = False;
		redrawAll(tv);
		return;
	}
	/* in the scrollback before as now: its text did not change (a reflow moves it all) */
	if (tv->selectionText == NULL || (!reflowed && tv->selRow + (int)scrolled < 0))
		return;
	now = selectionString(tv);
	if (strcmp(now, tv->selectionText) != 0) {
		tv->hasSelection = False;
		redrawAll(tv);
	}
	wfree(now);
}

static void pasteText(TermView *tv, char *s)
{
	size_t i;

	for (i = 0; s[i]; i++)
		if (s[i] == '\n')
			s[i] = '\r';
	if (vt_bracketed_paste(tv->vt))
		ptyWriteStr(tv, "\033[200~");
	ptyWriteStr(tv, s);
	if (vt_bracketed_paste(tv->vt))
		ptyWriteStr(tv, "\033[201~");
}

/*
 * A terminal takes only text: an image on the clipboard (a screenshot) is
 * put in a file of the session's runtime directory and its path pasted, as
 * a file copied in the file manager is. The types in order of preference.
 */
static const struct {
	const char *mime, *extension;
} imageTypes[] = {
	{ "image/png", "png" }, { "image/jpeg", "jpg" }, { "image/webp", "webp" },
	{ "image/gif", "gif" }, { "image/bmp", "bmp" }
};

#define IMAGE_TYPES (sizeof(imageTypes) / sizeof(imageTypes[0]))

/* the image in a file only its user reads: its path (new), NULL when it cannot be written */
static char *imageFile(WMData *data, const char *extension)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR"), *p = WMDataBytes(data);
	char *path = wstrprintf("%s/wterm-XXXXXX", runtime && *runtime ? runtime : "/tmp"), *named;
	size_t left = WMGetDataLength(data);
	int fd = mkstemp(path);

	if (fd < 0) {
		wfree(path);
		return NULL;
	}
	while (left > 0) {
		ssize_t n = write(fd, p, left);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		p += n;
		left -= (size_t)n;
	}
	/* programs know an image by its extension */
	named = wstrprintf("%s.%s", path, extension);
	if (close(fd) != 0 || left > 0 || rename(path, named) != 0) {
		unlink(path);
		wfree(named);
		named = NULL;
	}
	wfree(path);
	return named;
}

/* not of this type: the next one asked (a type not offered answers at once) */
static void pasteImage(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	TermView *tv = cdata;
	size_t i;
	char *path;

	for (i = 0; i < IMAGE_TYPES && strcmp(imageTypes[i].mime, mime) != 0; i++)
		;
	if (i == IMAGE_TYPES)
		return;
	if (data == NULL) {
		if (i + 1 < IMAGE_TYPES)
			WMRequestSelection(view, sel, imageTypes[i + 1].mime, pasteImage, tv);
		return;
	}
	path = imageFile(data, imageTypes[i].extension);
	if (path == NULL) {
		WMBell(tv->scr);
		return;
	}
	if (tv->pastedFiles == NULL)
		tv->pastedFiles = WMCreateArrayWithDestructor(4, wfree);
	WMAddToArray(tv->pastedFiles, path);
	pasteText(tv, path);
}

static void pasteData(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	TermView *tv = cdata;
	char *s;

	(void)mime;
	if (data == NULL) {
		if (sel == WMSelectionClipboard)
			WMRequestSelection(view, sel, imageTypes[0].mime, pasteImage, tv);
		return;
	}
	s = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	pasteText(tv, s);
	wfree(s);
}

static void paste(TermView *tv, WMSelectionType sel)
{
	WMRequestSelection(tv->view, sel, "text/plain;charset=utf-8", pasteData, tv);
}

/* ------------------------------------------------------------------ */
/* Mouse                                                              */
/* ------------------------------------------------------------------ */

static void reportMouse(TermView *tv, int button, Bool release, Bool motion, unsigned state,
			int row, int col)
{
	char buf[64];
	int code = button;

	if (state & ShiftMask)
		code += 4;
	if (state & Mod1Mask)
		code += 8;
	if (state & ControlMask)
		code += 16;
	if (motion)
		code += 32;
	if (vt_mouse_sgr(tv->vt)) {
		snprintf(buf, sizeof(buf), "\033[<%d;%d;%d%c", code, col + 1, row + 1, release ? 'm' : 'M');
	} else {
		if (release)
			code = (code & ~3) | 3;
		if (col > 222 || row > 222)
			return;
		snprintf(buf, sizeof(buf), "\033[M%c%c%c", 32 + code, 32 + col + 1, 32 + row + 1);
	}
	ptyWriteStr(tv, buf);
}

static int mouseButtonCode(unsigned button)
{
	switch (button) {
	case Button1: return 0;
	case Button2: return 1;
	case Button3: return 2;
	case Button4: return 64;
	case Button5: return 65;
	case Button6: return 66;
	case Button7: return 67;
	default: return 3;
	}
}

/* ------------------------------------------------------------------ */
/* Links: OSC 8 and the addresses in the text                         */
/* ------------------------------------------------------------------ */

#define LINK_ROWS 16	/* rows of a wrapped line searched for an address */

/* a character of an address: no blank, control, quote or bracket of the text around it */
static Bool urlChar(uint32_t c)
{
	return c > 0x20 && c != 0x7f && (c >= 0x80 || !strchr("<>\"'`{}|\\^", (int)c));
}

/* the text at i spells the scheme (lowercase), any case */
static Bool schemeAt(const uint32_t *text, int n, int i, const char *scheme)
{
	for (; *scheme; scheme++, i++)
		if (i >= n || text[i] >= 0x80 || (uint32_t)tolower((int)text[i]) != (uint32_t)*scheme)
			return False;
	return True;
}

/*
 * The address in the text around a cell (the rows of its wrapped line):
 * http, https, ftp, file (of this computer) and mailto. The punctuation
 * that ends a sentence, and a closing bracket not opened in it, are not
 * part of it. A new string, NULL if none; its cells from r0, c0 to r1, c1.
 */
static char *urlAt(TermView *tv, int row, int col, int *r0, int *c0, int *r1, int *c1)
{
	static const char *const schemes[] = { "https://", "http://", "ftp://", "file:///", "mailto:" };
	uint32_t text[LINK_ROWS * 512];
	short rowOf[LINK_ROWS * 512], colOf[LINK_ROWS * 512];
	int first = row, last = row, n = 0, at = -1, r, i, s;
	VTLine *l;

	while (row - first < LINK_ROWS / 2 && (l = vt_line(tv->vt, first - 1)) && l->wrapped)
		first--;
	while (last - first < LINK_ROWS - 1 && (l = vt_line(tv->vt, last)) && l->wrapped && vt_line(tv->vt, last + 1))
		last++;
	for (r = first; r <= last; r++) {
		int width;

		l = vt_line(tv->vt, r);
		width = l->wrapped ? l->wrapped : l->width;
		if (width > l->width)
			width = l->width;
		for (i = 0; i < width && n < (int)(sizeof(text) / sizeof(text[0])); i++) {
			if (l->cells[i].attr & VT_WIDE_CONT) {
				if (r == row && i == col)
					at = n - 1;
				continue;
			}
			if (r == row && i == col)
				at = n;
			text[n] = l->cells[i].ch ? l->cells[i].ch : ' ';
			rowOf[n] = (short)(r - first);
			colOf[n] = (short)i;
			n++;
		}
	}
	if (at < 0 || !urlChar(text[at]))
		return NULL;
	/* back to where the address starts: the run of its characters */
	for (s = at; s > 0 && urlChar(text[s - 1]); s--)
		;
	for (; s <= at; s++) {
		size_t k;

		if (s > 0 && text[s - 1] < 0x80 && isalnum((int)text[s - 1]))
			continue;
		for (k = 0; k < sizeof(schemes) / sizeof(schemes[0]); k++) {
			int e, len = (int)strlen(schemes[k]), open = 0;
			char *uri, *d;

			if (!schemeAt(text, n, s, schemes[k]))
				continue;
			for (e = s + len; e < n && urlChar(text[e]); e++)
				;
			/* a sentence's end; brackets closed but not opened in it */
			for (i = s; i < e; i++) {
				if (text[i] == '(' || text[i] == '[')
					open++;
				else if ((text[i] == ')' || text[i] == ']') && --open < 0) {
					e = i;
					break;
				}
			}
			while (e > s + len && strchr(".,;:!?", (int)(text[e - 1] < 0x80 ? text[e - 1] : 'x')))
				e--;
			if (e <= s + len || at >= e)
				break;
			uri = wmalloc((size_t)(e - s) * 4 + 1);
			for (d = uri, i = s; i < e; i++)
				d += wutf8_encode(text[i], d);
			*d = 0;
			*r0 = first + rowOf[s];
			*c0 = colOf[s];
			*r1 = first + rowOf[e - 1];
			*c1 = colOf[e - 1];
			if (vt_line(tv->vt, *r1)->cells[*c1].attr & VT_WIDE)
				(*c1)++;	/* the second half of a wide character too */
			return uri;
		}
	}
	return NULL;
}

/* the link at a cell of the screen as shown: its address as the hover keeps it; False: none */
static Bool linkAtCell(TermView *tv, int row, int col, char **uri, unsigned *link, int *r0, int *c0, int *r1,
		       int *c1)
{
	VTLine *l;

	*uri = NULL;
	*link = 0;
	if (row < 0 || row >= vt_rows(tv->vt) || col < 0 || col >= vt_cols(tv->vt))
		return False;
	row -= tv->viewOffset;
	l = vt_line(tv->vt, row);
	if (l == NULL || col >= l->width)
		return False;
	if (l->cells[col].link && vt_link_uri(tv->vt, l->cells[col].link)) {
		*link = l->cells[col].link;
		*uri = wstrdup(vt_link_uri(tv->vt, *link));
		*r0 = *r1 = row;
		*c0 = *c1 = col;
		return True;
	}
	*uri = urlAt(tv, row, col, r0, c0, r1, c1);
	return *uri != NULL;
}

/* the same at a point of the text view */
static Bool linkAtPoint(TermView *tv, int x, int y, char **uri, unsigned *link, int *r0, int *c0, int *r1,
			int *c1)
{
	int row, col;

	*uri = NULL;
	*link = 0;
	if (x < textX(tv) || x >= textX(tv) + vt_cols(tv->vt) * tv->cw)
		return False;
	cellAt(tv, x, y, &row, &col);
	return linkAtCell(tv, row, col, uri, link, r0, c0, r1, c1);
}

Bool TVCellSelected(TermView *tv, int row, int col)
{
	return selected(tv, row, col);
}

char *TVLinkAtCell(TermView *tv, int row, int col)
{
	char *uri;
	unsigned link;
	int r0, c0, r1, c1;

	linkAtCell(tv, row, col, &uri, &link, &r0, &c0, &r1, &c1);
	return uri;
}

/*
 * Whether the pointer is over text, or over the row where what is typed
 * goes (the cursor's): a row up to its last character, the cursor's row
 * whole. Empty rows, the empty end of a row, the border: none of them.
 */
static Bool blankCell(VTCell *c);

static Bool pointerOverText(TermView *tv)
{
	int px = tv->pointerX - textX(tv), py = tv->pointerY - tv->cfg.border;
	int row, col, x, cx, cy, cvis;
	VTLine *l;

	if (!tv->pointerIn || px < 0 || py < 0)
		return False;
	col = px / tv->cw;
	row = py / tv->ch;
	if (col >= vt_cols(tv->vt) || row >= vt_rows(tv->vt))
		return False;
	row -= tv->viewOffset;
	vt_cursor(tv->vt, &cx, &cy, &cvis);
	if (cvis && row == cy)
		return True;
	l = vt_line(tv->vt, row);
	if (l == NULL)
		return False;
	if (l->wrapped)	/* it goes on in the next row: filled to its end */
		return True;
	for (x = l->width - 1; x >= 0 && blankCell(&l->cells[x]); x--)
		;
	return col <= x;
}

/*
 * The pointer over the text: the hand over a link; when the mouse selects
 * (no program takes it, or Shift is held), the text's I-beam over the text
 * and the row being typed, the arrow over the empty rest; else the shape
 * the program asked for (OSC 22), or the arrow of a program that takes the
 * mouse and says no more: it draws its own menus and lists.
 */
static void updatePointerShape(TermView *tv)
{
	static const WMCursorShape shapes[] = {
		[VT_POINTER_DEFAULT] = WCDefault, [VT_POINTER_TEXT] = WCText, [VT_POINTER_HAND] = WCPointer,
		[VT_POINTER_MOVE] = WCMove, [VT_POINTER_RESIZE_H] = WCResizeH, [VT_POINTER_RESIZE_V] = WCResizeV,
		[VT_POINTER_WAIT] = WCWait, [VT_POINTER_CROSSHAIR] = WCCrosshair,
		[VT_POINTER_NOT_ALLOWED] = WCNotAllowed
	};
	int asked = vt_pointer_shape(tv->vt);
	Bool reported = vt_mouse_mode(tv->vt) != VT_MOUSE_NONE;
	WMCursorShape shape;

	if (tv->hover.uri)
		shape = WCPointer;
	else if (tv->selecting)
		shape = WCText;
	else if (reported && tv->shiftHeld)
		shape = pointerOverText(tv) ? WCText : WCDefault;
	else if (asked != VT_POINTER_NONE)
		shape = shapes[asked];
	else if (reported)
		shape = WCDefault;
	else
		shape = pointerOverText(tv) ? WCText : WCDefault;
	if (shape != tv->pointerShape) {
		tv->pointerShape = shape;
		WMSetViewCursor(tv->textView, shape);
	}
}

/* the link under the pointer found again: as it moves, as the text changes, as Ctrl is held or let go */
static void updateHover(TermView *tv)
{
	char *uri = NULL;
	unsigned link = 0;
	int r0 = 0, c0 = 0, r1 = 0, c1 = 0;

	if (tv->pointerIn && tv->ctrlHeld && !tv->selecting)
		linkAtPoint(tv, tv->pointerX, tv->pointerY, &uri, &link, &r0, &c0, &r1, &c1);
	if ((uri == NULL) == (tv->hover.uri == NULL) &&
	    (uri == NULL || (strcmp(uri, tv->hover.uri) == 0 && link == tv->hover.link &&
			     (link || (r0 == tv->hover.r0 && c0 == tv->hover.c0 && r1 == tv->hover.r1 && c1 == tv->hover.c1))))) {
		wfree(uri);
		updatePointerShape(tv);
		return;
	}
	wfree(tv->hover.uri);
	tv->hover.uri = uri;
	tv->hover.link = link;
	tv->hover.r0 = r0;
	tv->hover.c0 = c0;
	tv->hover.r1 = r1;
	tv->hover.c1 = c1;
	/* the hand of a link, as in a browser: the text's view is the one under the pointer */
	updatePointerShape(tv);
	WMSetBalloonTextForView(uri, tv->textView);	/* the address, before it is opened */
	redrawAll(tv);
}

/* the address opened as the desktop opens it (WMOpenURI); said when none opens it */
static void openUri(TermView *tv, const char *uri)
{
	WMOpenURI(tv->scr, NULL, uri);
}

/* ------------------------------------------------------------------ */
/* The marks of the shell (OSC 133), notifications                   */
/* ------------------------------------------------------------------ */

/* the first row of the scrollback (none on the alternate screen) */
static int firstRow(TermView *tv)
{
	return vt_alt_screen(tv->vt) ? 0 : -vt_scrollback_count(tv->vt);
}

static Bool rowHas(TermView *tv, int row, unsigned mark)
{
	VTLine *l = vt_line(tv->vt, row);
	int x;

	for (x = 0; l && x < l->width; x++)
		if (l->cells[x].attr & mark)
			return True;
	return False;
}

/* the view at the prompt before the rows in sight (dir -1) or after the top one (1) */
static void jumpToPrompt(TermView *tv, int dir)
{
	int r = -tv->viewOffset + dir, top = firstRow(tv), rows = vt_rows(tv->vt);

	for (; r >= top && r < rows; r += dir)
		if (rowHas(tv, r, VT_PROMPT_START)) {
			scrollView(tv, r < 0 ? -r : 0);	/* that row at the top */
			return;
		}
}

static Bool blankCell(VTCell *c)
{
	return c->ch == 0 || c->ch == ' ';
}

/*
 * The output of the command around a row: from where it began (C) to
 * before the next prompt (A), or the last text when it runs still, its
 * blank end left out. False on a prompt, or where no mark was written.
 */
static Bool commandOutputAt(TermView *tv, int row, int *r0, int *c0, int *r1, int *c1)
{
	int top = firstRow(tv), rows = vt_rows(tv->vt), r, x, er = rows - 1, ec;
	VTLine *l;

	for (r = row; r >= top; r--) {
		l = vt_line(tv->vt, r);
		for (x = l ? l->width - 1 : -1; x >= 0; x--) {
			if (l->cells[x].attr & VT_PROMPT_START)
				return False;
			if (l->cells[x].attr & VT_OUTPUT_START)
				goto start;
		}
	}
	return False;
start:
	*r0 = r;
	*c0 = x;
	ec = vt_cols(tv->vt) - 1;
	for (r = *r0; r < rows; r++) {
		l = vt_line(tv->vt, r);
		for (x = r == *r0 ? *c0 + 1 : 0; l && x < l->width; x++)
			if (l->cells[x].attr & VT_PROMPT_START) {
				er = r;
				ec = x - 1;
				goto end;
			}
	}
end:
	/* back over the blanks at its end */
	for (;;) {
		if (ec < 0) {
			if (--er < *r0)
				return False;
			l = vt_line(tv->vt, er);
			ec = l->width - 1;
			continue;
		}
		l = vt_line(tv->vt, er);
		if (er < *r0 || (er == *r0 && ec < *c0))
			return False;
		if (ec < l->width && !blankCell(&l->cells[ec]))
			break;
		ec--;
	}
	*r1 = er;
	*c1 = ec;
	return True;
}

static void busInput(int fd, int mask, void *data)
{
	TermView *tv = data;

	(void)fd;
	(void)mask;
	do {
		WMDBusMessage *m = WMDBusRead(tv->bus);

		if (m == NULL) {	/* the bus went away */
			WMDeleteInputHandler(tv->busHandler);
			tv->busHandler = NULL;
			WMDBusClose(tv->bus);
			tv->bus = NULL;
			return;
		}
		WMDBusFreeMessage(m);	/* the replies: nothing waits for them */
	} while (WMDBusQueued(tv->bus));
}

static void addString(WMPropList *array, const char *s)
{
	WMPropList *p = WMCreatePLString(s);

	WMAddToPLArray(array, p);
	WMReleasePropList(p);
}

/* OSC 9, OSC 777: told by the notification service of the session while the window is not in front */
static void onNotify(void *data, const char *title, const char *body)
{
	TermView *tv = data;
	WMPropList *args, *actions, *hints;

	if (tv->focused)
		return;
	if (tv->bus == NULL) {
		tv->bus = WMDBusOpenSession();
		if (tv->bus == NULL)
			return;
		tv->busHandler = WMAddInputHandler(WMDBusFD(tv->bus), WIReadMask, busInput, tv);
	}
	args = WMCreatePLArray(NULL);
	actions = WMCreatePLArray(NULL);
	hints = WMCreatePLDictionary(NULL, NULL);
	addString(args, "wterm");	/* app_name */
	addString(args, "0");		/* replaces_id */
	addString(args, "wterm");	/* app_icon */
	addString(args, title && *title ? title : vt_title(tv->vt) && *vt_title(tv->vt) ? vt_title(tv->vt) : "wterm");
	addString(args, body);
	WMAddToPLArray(args, actions);
	WMAddToPLArray(args, hints);
	addString(args, "-1");		/* the server's time */
	WMDBusCall(tv->bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
		   "org.freedesktop.Notifications", "Notify", "susssasa{sv}i", args);
	WMReleasePropList(actions);
	WMReleasePropList(hints);
	WMReleasePropList(args);
}

void TVSetNewWindowAction(TermView *tv, void (*action)(TermView *tv, const char *dir, void *data), void *data)
{
	tv->newWindowAction = action;
	tv->newWindowData = data;
}

/* a new window, in the folder the shell said it is in (OSC 7) */
static void newWindow(TermView *tv)
{
	if (tv->newWindowAction)
		tv->newWindowAction(tv, vt_cwd(tv->vt), tv->newWindowData);
}

/* ------------------------------------------------------------------ */
/* Find                                                               */
/* ------------------------------------------------------------------ */

static uint32_t foldCase(uint32_t c, Bool matchCase)
{
	if (matchCase)
		return c;
	return c < 0x80 ? (uint32_t)tolower((int)c) : (uint32_t)towlower((wint_t)c);
}

static void addMatch(TermView *tv, int r0, int c0, int r1, int c1)
{
	if (tv->find.n == tv->find.cap) {
		tv->find.cap = tv->find.cap ? tv->find.cap * 2 : 64;
		tv->find.m = wrealloc(tv->find.m, sizeof(*tv->find.m) * (size_t)tv->find.cap);
	}
	tv->find.m[tv->find.n].r0 = r0;
	tv->find.m[tv->find.n].c0 = c0;
	tv->find.m[tv->find.n].r1 = r1;
	tv->find.m[tv->find.n].c1 = c1;
	tv->find.n++;
}

/*
 * The matches of the field's text in the scrollback and the screen, each
 * line as it was written (its rows joined where it wrapped): a text cut
 * by the edge of the window is found too. Apart, from the top down.
 */
static void findMatches(TermView *tv)
{
	char *s = WMGetTextFieldText(tv->find.field);
	Bool mc = WMGetButtonSelected(tv->find.matchCase);
	uint32_t *needle, *text = NULL, cp;
	int *rowOf = NULL, *colOf = NULL;
	int nn = 0, cap = 0, rows = vt_rows(tv->vt), r, i, k;
	const char *p;

	tv->find.n = 0;
	tv->find.current = -1;
	tv->find.stale = False;
	if (s == NULL || *s == 0) {
		wfree(s);
		return;
	}
	needle = wmalloc(sizeof(uint32_t) * (strlen(s) + 1));
	for (p = s; *p && (k = wutf8_decode(p, strlen(p), &cp)) > 0; p += k)
		needle[nn++] = foldCase(cp, mc);
	wfree(s);
	r = vt_alt_screen(tv->vt) ? 0 : -vt_scrollback_count(tv->vt);
	while (r < rows && nn > 0) {
		int n = 0;
		VTLine *l;

		/* a line: its rows while they wrap */
		while (r < rows && (l = vt_line(tv->vt, r)) != NULL) {
			int width = l->wrapped && l->wrapped < l->width ? l->wrapped : l->width, x;

			if (n + width > cap) {
				cap = (n + width) * 2;
				text = wrealloc(text, sizeof(*text) * (size_t)cap);
				rowOf = wrealloc(rowOf, sizeof(*rowOf) * (size_t)cap);
				colOf = wrealloc(colOf, sizeof(*colOf) * (size_t)cap);
			}
			for (x = 0; x < width; x++) {
				if (l->cells[x].attr & VT_WIDE_CONT)
					continue;
				text[n] = foldCase(l->cells[x].ch ? l->cells[x].ch : ' ', mc);
				rowOf[n] = r;
				colOf[n] = x;
				n++;
			}
			r++;
			if (!l->wrapped)
				break;
		}
		if (n == 0 && r < rows && vt_line(tv->vt, r) == NULL)
			r++;	/* no such row */
		for (i = 0; i + nn <= n; i++) {
			int last, c1;

			if (memcmp(text + i, needle, sizeof(*needle) * (size_t)nn) != 0)
				continue;
			last = i + nn - 1;
			c1 = colOf[last];
			if (vt_line(tv->vt, rowOf[last])->cells[c1].attr & VT_WIDE)
				c1++;
			addMatch(tv, rowOf[i], colOf[i], rowOf[last], c1);
			i = last;
		}
	}
	wfree(needle);
	wfree(text);
	wfree(rowOf);
	wfree(colOf);
}

/* the match i selected (Copy takes it) and in sight: "3 of 12" */
static void showMatch(TermView *tv, int i)
{
	struct TVMatch *m = &tv->find.m[i];
	int rows = vt_rows(tv->vt);
	char buf[64];

	tv->find.current = i;
	tv->selAnchorRow = m->r0;
	tv->selAnchorCol = m->c0;
	tv->selRow = m->r1;
	tv->selCol = m->c1;
	tv->selMode = 1;
	tv->selecting = False;
	tv->hasSelection = True;
	ownSelection(tv);
	if (m->r0 < -tv->viewOffset || m->r1 > rows - 1 - tv->viewOffset)
		scrollView(tv, rows / 2 - m->r0);	/* in the middle */
	snprintf(buf, sizeof(buf), _("%d of %d"), i + 1, tv->find.n);
	WMSetLabelText(tv->find.result, buf);
	redrawAll(tv);
}

/* the previous match (dir -1: up, older) or the next one; the first from the rows in sight */
static void findStep(TermView *tv, int dir)
{
	int i, n, rows = vt_rows(tv->vt);
	char *s;

	if (tv->find.stale || tv->find.n == 0)
		findMatches(tv);
	n = tv->find.n;
	if (n == 0) {
		s = WMGetTextFieldText(tv->find.field);
		WMSetLabelText(tv->find.result, s && *s ? _("Not found") : "");
		wfree(s);
		redrawAll(tv);
		return;
	}
	if (tv->find.current >= 0) {
		i = (tv->find.current + dir + n) % n;
	} else if (dir < 0) {
		for (i = n - 1; i >= 0 && tv->find.m[i].r0 > rows - 1 - tv->viewOffset; i--)
			;
		if (i < 0)
			i = n - 1;
	} else {
		for (i = 0; i < n && tv->find.m[i].r0 < -tv->viewOffset; i++)
			;
		if (i >= n)
			i = 0;
	}
	showMatch(tv, i);
}

static void hideFind(TermView *tv)
{
	WMUnmapWidget(tv->find.bar);
	tv->find.n = 0;
	WMSetFocusToView(tv->view);
	redrawAll(tv);
}

static void findChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	TermView *tv = self->data;

	(void)notif;
	findMatches(tv);	/* from the rows in sight again, as it is typed */
	findStep(tv, -1);
}

static void findEnded(WMTextFieldDelegate *self, WMNotification *notif)
{
	TermView *tv = self->data;
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	if (movement == WMEscapeTextMovement)
		hideFind(tv);
	else if (movement == WMReturnTextMovement)
		findStep(tv, -1);	/* up: the scrollback is searched back */
}

static void findPrevious(WMWidget *w, void *data)
{
	(void)w;
	findStep(data, -1);
}

static void findNext(WMWidget *w, void *data)
{
	(void)w;
	findStep(data, 1);
}

static void findCaseSwitched(WMWidget *w, void *data)
{
	TermView *tv = data;

	(void)w;
	findMatches(tv);
	findStep(tv, -1);
}

static void findClose(WMWidget *w, void *data)
{
	(void)w;
	hideFind(data);
}

static WMButton *findButton(TermView *tv, const char *title, WMButtonType type, WMAction *action)
{
	WMButton *b = WMCreateButton(tv->find.bar, type);

	WMSetButtonText(b, title);
	WMSetButtonAction(b, action, tv);
	WMAddBoxWidget(tv->find.bar, b, False, False);
	return b;
}

/* at the top of the text, on the right: the window keeps its size */
static void placeFind(TermView *tv)
{
	WMSize size = WMGetViewSize(tv->view), pref;
	int right = tv->cfg.scrollBarRight ? reservedWidth(tv) : 0, w;

	if (tv->find.bar == NULL || !WMWidgetIsMapped(tv->find.bar))
		return;
	pref = WMGetWidgetPreferredSize(tv->find.bar);
	w = (int)pref.width;
	if (w > (int)size.width - right)
		w = (int)size.width - right;
	WMMoveWidget(tv->find.bar, (int)size.width - right - w, 0);
	WMResizeWidget(tv->find.bar, (unsigned)(w > 1 ? w : 1), pref.height);
	WMRelayoutBox(tv->find.bar);
}

/* [what] Previous Next [] Match Case  3 of 12  Close */
static void createFind(TermView *tv)
{
	WMFont *font = WMDefaultSystemFont(tv->scr);
	char widest[64];
	int w, wn;

	tv->find.bar = WMCreateRowBox(tv);
	WMSetBoxBorderWidth(tv->find.bar, WMSmallSpacing);
	WMSetBoxSpacing(tv->find.bar, WMSmallSpacing);
	tv->find.field = WMCreateTextField(tv->find.bar);
	WMSetWidgetPreferredSize(tv->find.field, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
	WMAddBoxWidget(tv->find.bar, tv->find.field, True, True);
	tv->find.delegate.data = tv;
	tv->find.delegate.didChange = findChanged;
	tv->find.delegate.didEndEditing = findEnded;
	WMSetTextFieldDelegate(tv->find.field, &tv->find.delegate);
	findButton(tv, _("Previous"), WBTMomentaryPush, findPrevious);
	findButton(tv, _("Next"), WBTMomentaryPush, findNext);
	tv->find.matchCase = findButton(tv, _("Match Case"), WBTSwitch, findCaseSwitched);
	tv->find.result = WMCreateLabel(tv->find.bar);
	/* as wide as its longest text: the bar keeps its size as it changes */
	snprintf(widest, sizeof(widest), _("%d of %d"), 88888, 88888);
	w = WMWidthOfString(font, widest, -1);
	wn = WMWidthOfString(font, _("Not found"), -1);
	WMSetWidgetPreferredSize(tv->find.result, (unsigned)(w > wn ? w : wn), 0);
	WMAddBoxWidget(tv->find.bar, tv->find.result, False, False);
	findButton(tv, _("Close"), WBTMomentaryPush, findClose);
	WMMapSubwidgets(tv->find.bar);
	WMReleaseFont(font);
}

/* Ctrl+Shift+F: the bar shown, the selection (one line) in its field */
static void showFind(TermView *tv)
{
	if (tv->find.bar == NULL)
		createFind(tv);
	if (tv->hasSelection && tv->selectionText && *tv->selectionText && !strchr(tv->selectionText, '\n') &&
	    strlen(tv->selectionText) < 256)
		WMSetTextFieldText(tv->find.field, tv->selectionText);
	WMMapWidget(tv->find.bar);
	placeFind(tv);
	WMSetFocusToWidget(tv->find.field);
	WMSelectTextFieldRange(tv->find.field, wmkrange(0, 1 << 20));
	tv->find.stale = True;
	findStep(tv, -1);
}

Bool TVFindShown(TermView *tv)
{
	return tv->find.bar && WMWidgetIsMapped(tv->find.bar);
}

/* ------------------------------------------------------------------ */
/* Select All and the menu of the right button                        */
/* ------------------------------------------------------------------ */

static Bool lineBlank(VTLine *l)
{
	int c;

	for (c = 0; l && c < l->width; c++)
		if (l->cells[c].ch != 0 && l->cells[c].ch != ' ')
			return False;
	return True;
}

/* the scrollback and the screen, down to the last line with text */
static void selectAll(TermView *tv)
{
	int top = -vt_scrollback_count(tv->vt), last = vt_rows(tv->vt) - 1;

	while (last > top && lineBlank(vt_line(tv->vt, last)))
		last--;
	tv->selAnchorRow = top;
	tv->selAnchorCol = 0;
	tv->selRow = last;
	tv->selCol = vt_cols(tv->vt) - 1;
	tv->selMode = 1;
	tv->selecting = False;
	tv->hasSelection = True;
	ownSelection(tv);
	redrawAll(tv);
}

static void runAction(TermView *tv, int action);

static void menuCopy(WMWidget *self, void *data)
{
	(void)self;
	runAction(data, TV_COPY);
}

static void menuPaste(WMWidget *self, void *data)
{
	(void)self;
	runAction(data, TV_PASTE);
}

static void menuSelectAll(WMWidget *self, void *data)
{
	(void)self;
	selectAll(data);
}

static void menuPreferences(WMWidget *self, void *data)
{
	TermView *tv = data;

	(void)self;
	if (tv->prefsAction)
		tv->prefsAction(tv, tv->prefsData);
}

void TVSetPreferencesAction(TermView *tv, void (*action)(TermView *tv, void *data), void *data)
{
	tv->prefsAction = action;
	tv->prefsData = data;
}

int TVScrolledBack(TermView *tv)
{
	return tv->viewOffset;
}

static void selectOutput(TermView *tv)
{
	tv->selAnchorRow = tv->outR0;
	tv->selAnchorCol = tv->outC0;
	tv->selRow = tv->outR1;
	tv->selCol = tv->outC1;
	tv->selMode = 1;
	tv->selecting = False;
	tv->hasSelection = True;
	ownSelection(tv);
	redrawAll(tv);
}

Bool TVSelectCommandOutput(TermView *tv, int row)
{
	if (row < 0 || row >= vt_rows(tv->vt) ||
	    !commandOutputAt(tv, row - tv->viewOffset, &tv->outR0, &tv->outC0, &tv->outR1, &tv->outC1))
		return False;
	selectOutput(tv);
	return True;
}

static void menuSelectOutput(WMWidget *self, void *data)
{
	(void)self;
	selectOutput(data);
}

static void menuNewWindow(WMWidget *self, void *data)
{
	(void)self;
	newWindow(data);
}

static void menuOpenLink(WMWidget *self, void *data)
{
	TermView *tv = data;

	(void)self;
	if (tv->menuUri)
		openUri(tv, tv->menuUri);
}

static void menuCopyLink(WMWidget *self, void *data)
{
	TermView *tv = data;

	(void)self;
	if (tv->menuUri)
		WMSetSelectionText(tv->view, WMSelectionClipboard, tv->menuUri);
}

/* made each time it opens: Copy only with text selected, the link's items on a link */
static void fillMenu(WMMenu *menu, void *data)
{
	TermView *tv = data;
	WMMenuItem *item;

	WMRemoveAllMenuItems(menu);
	if (tv->menuUri) {
		item = WMAddMenuItem(menu, _("Open Link"), menuOpenLink, tv);
		WMSetMenuItemIconName(menu, item, "web-browser");
		item = WMAddMenuItem(menu, _("Copy Link"), menuCopyLink, tv);
		WMSetMenuItemIconName(menu, item, "edit-copy");
		WMAddMenuSeparator(menu);
	}
	if (tv->hasSelection && tv->selectionText && *tv->selectionText) {
		item = WMAddMenuItem(menu, _("Copy"), menuCopy, tv);
		WMSetMenuItemIconName(menu, item, "edit-copy");
	}
	item = WMAddMenuItem(menu, _("Paste"), menuPaste, tv);
	WMSetMenuItemIconName(menu, item, "edit-paste");
	item = WMAddMenuItem(menu, _("Select All"), menuSelectAll, tv);
	WMSetMenuItemIconName(menu, item, "edit-select-all");
	if (tv->menuOutput)
		WMAddMenuItem(menu, _("Select Command Output"), menuSelectOutput, tv);
	if (tv->newWindowAction) {
		WMAddMenuSeparator(menu);
		item = WMAddMenuItem(menu, _("New Window"), menuNewWindow, tv);
		WMSetMenuItemIconName(menu, item, "window-new");
	}
	if (tv->prefsAction) {
		WMAddMenuSeparator(menu);
		item = WMAddMenuItem(menu, _("Preferences..."), menuPreferences, tv);
		WMSetMenuItemIconName(menu, item, "preferences-system");
	}
}

/* at the pointer, x and y in the text view */
static void showMenu(TermView *tv, int x, int y)
{
	WMPoint at = WMGetViewScreenPosition(tv->textView);
	unsigned link;
	int r0, c0, r1, c1;

	int row, col;

	wfree(tv->menuUri);
	linkAtPoint(tv, x, y, &tv->menuUri, &link, &r0, &c0, &r1, &c1);
	cellAt(tv, x, y, &row, &col);
	tv->menuOutput = row >= 0 && row < vt_rows(tv->vt) &&
		commandOutputAt(tv, row - tv->viewOffset, &tv->outR0, &tv->outC0, &tv->outR1, &tv->outC1);
	if (tv->menu == NULL) {
		tv->menu = WMCreateMenu(tv->scr, NULL);
		WMSetMenuFillAction(tv->menu, fillMenu, tv);
	}
	WMPopUpMenuFromView(tv->menu, tv->textView, at.x + x, at.y + y);
}

static void handleMouse(WMEvent *ev, void *data)
{
	TermView *tv = data;
	int row, col, mode = vt_mouse_mode(tv->vt);
	/*
	 * Shift with the right button (without Ctrl) is the program's when it
	 * takes the mouse: its menus may change with Shift held. Shift with
	 * the others is the terminal's (selecting, Ctrl+Shift: a link, the
	 * menu).
	 */
	Bool shiftRight = (ev->state & (ShiftMask | ControlMask)) == ShiftMask &&
		(ev->type == MotionNotify ? (ev->state & (Button1Mask | Button2Mask | Button3Mask)) == Button3Mask :
		 ev->button == Button3);
	Bool report = mode != VT_MOUSE_NONE && (!(ev->state & ShiftMask) || shiftRight);

	cellAt(tv, ev->x, ev->y, &row, &col);
	if (ev->type == LeaveNotify) {
		tv->pointerIn = False;
		updateHover(tv);
		return;
	}
	tv->pointerX = ev->x;
	tv->pointerY = ev->y;
	tv->pointerIn = True;
	tv->ctrlHeld = (ev->state & ControlMask) != 0;
	tv->shiftHeld = (ev->state & ShiftMask) != 0;
	switch (ev->type) {
	case ButtonPress:
		WMSetFocusToView(tv->view);
		if (ev->button == Button1 && (ev->state & ControlMask) && (!report || (ev->state & ShiftMask))) {
			char *uri;
			unsigned link;
			int r0, c0, r1, c1;

			/* Ctrl and a click: the link opened (with Shift when the program takes the mouse) */
			if (linkAtPoint(tv, ev->x, ev->y, &uri, &link, &r0, &c0, &r1, &c1)) {
				openUri(tv, uri);
				wfree(uri);
				break;
			}
		}
		if (report) {
			if (row >= 0 && row < vt_rows(tv->vt))
				reportMouse(tv, mouseButtonCode(ev->button), False, False, ev->state, row, col);
			tv->lastMouseButton = ev->button;
			break;
		}
		if (ev->button == Button4 || ev->button == Button5) {
			if (vt_alt_screen(tv->vt)) {
				/* full screen programs scroll with the arrow keys */
				const char *key = ev->button == Button4 ?
					(vt_app_cursor(tv->vt) ? "\033OA" : "\033[A") :
					(vt_app_cursor(tv->vt) ? "\033OB" : "\033[B");
				int i;

				for (i = 0; i < tv->cfg.wheelScrollLines; i++)
					ptyWriteStr(tv, key);
			} else {
				int step = (ev->state & ShiftMask) ? vt_rows(tv->vt) - 1 :
					(ev->state & ControlMask) ? 1 : tv->cfg.wheelScrollLines;

				scrollView(tv, tv->viewOffset + (ev->button == Button4 ? step : -step));
			}
			break;
		}
		if (ev->button == Button2) {
			paste(tv, WMSelectionPrimary);
			break;
		}
		if (ev->button == Button1) {
			int lineRow = row - tv->viewOffset;

			if (ev->time - tv->lastClickTime < 300)
				tv->clickCount = tv->clickCount % 3 + 1;
			else
				tv->clickCount = 1;
			tv->lastClickTime = ev->time;
			if ((ev->state & ShiftMask) && tv->hasSelection && !report) {
				/* extend the selection, as rxvt-unicode with the right button */
				tv->selRow = lineRow;
				tv->selCol = col;
			} else {
				tv->selAnchorRow = tv->selRow = lineRow;
				tv->selAnchorCol = tv->selCol = col;
			}
			tv->selMode = tv->clickCount;
			tv->hasSelection = tv->clickCount > 1;
			tv->selecting = True;
			if (tv->hasSelection) {
				normalizeSelection(tv);
				ownSelection(tv);
			}
			redrawAll(tv);
		} else if (ev->button == Button3 && !((ev->state & ShiftMask) && tv->hasSelection &&
						       mode == VT_MOUSE_NONE)) {
			/* the menu (with Ctrl+Shift when the program takes the mouse) */
			showMenu(tv, ev->x, ev->y);
		} else if (ev->button == Button3) {
			/* Shift: the selection extended to here, as rxvt-unicode's right button */
			tv->selRow = row - tv->viewOffset;
			tv->selCol = col;
			normalizeSelection(tv);
			ownSelection(tv);
			redrawAll(tv);
		}
		break;

	case MotionNotify:
		updateHover(tv);
		if (report && ((mode == VT_MOUSE_BUTTON && (ev->state & (Button1Mask | Button2Mask | Button3Mask))) ||
			       mode == VT_MOUSE_ANY)) {
			int b = (ev->state & Button1Mask) ? 0 : (ev->state & Button2Mask) ? 1 :
				(ev->state & Button3Mask) ? 2 : 3;

			if (row >= 0 && row < vt_rows(tv->vt) &&
			    (row != tv->lastMouseRow || col != tv->lastMouseCol)) {
				/* once per cell, as xterm */
				tv->lastMouseRow = row;
				tv->lastMouseCol = col;
				reportMouse(tv, b, False, True, ev->state, row, col);
			}
			break;
		}
		if (tv->selecting && (ev->state & Button1Mask)) {
			/* dragging past the edges scrolls back or forward */
			if (ev->y < 0)
				scrollView(tv, tv->viewOffset + 1);
			else if (ev->y > (int)WMGetViewSize(tv->textView).height)
				scrollView(tv, tv->viewOffset - 1);
			if (row < 0)
				row = 0;
			if (row >= vt_rows(tv->vt))
				row = vt_rows(tv->vt) - 1;
			tv->selRow = row - tv->viewOffset;
			tv->selCol = col;
			tv->hasSelection = True;
			if (tv->selMode > 1) {
				int ar = tv->selAnchorRow, ac = tv->selAnchorCol;

				normalizeSelection(tv);
				tv->selAnchorRow = ar;
				tv->selAnchorCol = ac;
			}
			redrawAll(tv);
		}
		break;

	case ButtonRelease:
		if (report && mode != VT_MOUSE_X10) {
			if (ev->button != Button4 && ev->button != Button5 && row >= 0 && row < vt_rows(tv->vt))
				reportMouse(tv, mouseButtonCode(ev->button), True, False, ev->state, row, col);
			break;
		}
		if (ev->button == Button1 && tv->selecting) {
			tv->selecting = False;
			if (tv->hasSelection) {
				normalizeSelection(tv);
				ownSelection(tv);
				redrawAll(tv);
			}
		}
		break;
	}
}

static void scrollerAction(WMWidget *w, void *data)
{
	TermView *tv = data;
	int sb = vt_scrollback_count(tv->vt), rows = vt_rows(tv->vt);

	switch (WMGetScrollerHitPart(w)) {
	case WSDecrementLine: scrollView(tv, tv->viewOffset + 1); break;
	case WSIncrementLine: scrollView(tv, tv->viewOffset - 1); break;
	case WSDecrementPage: scrollView(tv, tv->viewOffset + rows - 1); break;
	case WSIncrementPage: scrollView(tv, tv->viewOffset - rows + 1); break;
	case WSDecrementWheel: scrollView(tv, tv->viewOffset + tv->cfg.wheelScrollLines); break;
	case WSIncrementWheel: scrollView(tv, tv->viewOffset - tv->cfg.wheelScrollLines); break;
	case WSKnob:
		tv->viewOffset = sb - (int)(WMGetScrollerValue(w) * (float)sb + 0.5f);
		redrawAll(tv);
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Keyboard                                                           */
/* ------------------------------------------------------------------ */

/* xterm modifier parameter: 1 + shift + 2*alt + 4*ctrl */
static int modParam(unsigned state)
{
	int m = 1;

	if (state & ShiftMask)
		m += 1;
	if (state & Mod1Mask)
		m += 2;
	if (state & ControlMask)
		m += 4;
	return m;
}

/*
 * The kitty keyboard protocol, as far as a program asks for it (CSI > flags
 * u, vt.c): CSI code ; modifiers:event ; text u for the keys it encodes so,
 * CSI 1 ; modifiers:event A... and CSI n ; modifiers:event ~ for the others;
 * modifiers 1 + Shift 1, Alt 2, Ctrl 4, Super 8; event 1 pressed (left
 * out), 3 let go. With VT_KEYS_ESCAPES every key is told so, the modifier
 * keys too (Alt alone: a menu bar shows its letters). False: the key is
 * sent as without it.
 */
static int kittyMods(unsigned state)
{
	return modParam(state) + ((state & Mod4Mask) ? 8 : 0);
}

/* a modifier key: its code in the protocol, 0 none */
static unsigned modifierCode(unsigned ks)
{
	switch (ks) {
	case WK_Shift_L: return 57441;
	case WK_Control_L: return 57442;
	case WK_Alt_L: return 57443;
	case WK_Super_L: return 57444;
	case WK_Shift_R: return 57447;
	case WK_Control_R: return 57448;
	case WK_Alt_R: return 57449;
	case WK_Super_L + 1: return 57450;	/* Super_R */
	case 0xffe5: return 57358;		/* Caps_Lock */
	}
	return 0;
}

/* the final letter of a key told as CSI 1 ; m X, or its number as CSI n ; m ~ */
static Bool functionalKey(unsigned ks, char *letter, int *tilde)
{
	static const struct { unsigned ks; char letter; int tilde; } keys[] = {
		{ WK_Up, 'A', 0 }, { WK_KP_Up, 'A', 0 }, { WK_Down, 'B', 0 }, { WK_KP_Down, 'B', 0 },
		{ WK_Right, 'C', 0 }, { WK_KP_Right, 'C', 0 }, { WK_Left, 'D', 0 }, { WK_KP_Left, 'D', 0 },
		{ WK_Home, 'H', 0 }, { WK_KP_Home, 'H', 0 }, { WK_End, 'F', 0 }, { WK_KP_End, 'F', 0 },
		{ WK_F1, 'P', 0 }, { WK_F1 + 1, 'Q', 0 }, { WK_F1 + 2, 'R', 0 }, { WK_F1 + 3, 'S', 0 },
		{ WK_Insert, 0, 2 }, { WK_Delete, 0, 3 }, { WK_KP_Delete, 0, 3 },
		{ WK_Page_Up, 0, 5 }, { WK_KP_Page_Up, 0, 5 }, { WK_Page_Down, 0, 6 }, { WK_KP_Page_Down, 0, 6 },
		{ WK_F1 + 4, 0, 15 }, { WK_F1 + 5, 0, 17 }, { WK_F1 + 6, 0, 18 }, { WK_F1 + 7, 0, 19 },
		{ WK_F1 + 8, 0, 20 }, { WK_F1 + 9, 0, 21 }, { WK_F1 + 10, 0, 23 }, { WK_F1 + 11, 0, 24 },
	};
	size_t i;

	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].ks == ks) {
			*letter = keys[i].letter;
			*tilde = keys[i].tilde;
			return True;
		}
	return False;
}

/* the keys of the keypad and of the media, with their codes in the protocol (all keys as escapes) */
static unsigned keypadOrMediaCode(unsigned ks)
{
	static const struct { unsigned ks, code; } keys[] = {
		{ 0xffb0, 57399 }, { 0xffb1, 57400 }, { 0xffb2, 57401 }, { 0xffb3, 57402 }, { 0xffb4, 57403 },
		{ 0xffb5, 57404 }, { 0xffb6, 57405 }, { 0xffb7, 57406 }, { 0xffb8, 57407 }, { 0xffb9, 57408 },
		{ 0xffae, 57409 }, { 0xffaf, 57410 }, { 0xffaa, 57411 }, { 0xffad, 57412 }, { 0xffab, 57413 },
		{ WK_KP_Enter, 57414 }, { 0xffbd, 57415 }, { 0xffac, 57416 },
		{ WK_KP_Left, 57417 }, { WK_KP_Right, 57418 }, { WK_KP_Up, 57419 }, { WK_KP_Down, 57420 },
		{ WK_KP_Page_Up, 57421 }, { WK_KP_Page_Down, 57422 }, { WK_KP_Home, 57423 }, { WK_KP_End, 57424 },
		{ 0xff9e, 57425 }, { WK_KP_Delete, 57426 }, { 0xff9d, 57427 },
		/* XF86Audio...: play, pause, stop, previous, next, rewind, forward, record, volume */
		{ 0x1008ff14, 57428 }, { 0x1008ff31, 57429 }, { 0x1008ff15, 57432 }, { 0x1008ff97, 57433 },
		{ 0x1008ff3e, 57434 }, { 0x1008ff17, 57435 }, { 0x1008ff16, 57436 }, { 0x1008ff1c, 57437 },
		{ 0x1008ff11, 57438 }, { 0x1008ff13, 57439 }, { 0x1008ff12, 57440 },
	};
	size_t i;

	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].ks == ks)
			return keys[i].code;
	return 0;
}

/* the character of a keysym, a letter in small; 0 none */
static unsigned keyCode(unsigned ks)
{
	if (ks >= 'A' && ks <= 'Z')
		return ks + 32;
	if (ks >= 0x20 && ks < 0x7f)
		return ks;
	return WMKeysymToUnicode(ks);
}

/*
 * A key as the kitty keyboard protocol tells it, with the flags the
 * program asked for: CSI code[:shifted] ; mods[:event] [; text] u, the
 * event 2 a repeat, 3 a release. False: the key goes as without it.
 */
static Bool kittyKey(TermView *tv, const WMEvent *ev, const char *text)
{
	unsigned ks = ev->keysym, state = ev->state;
	Bool release = ev->type == KeyRelease;
	int flags = vt_key_flags(tv->vt), mods = kittyMods(state), tilde = 0, n;
	Bool all = (flags & VT_KEYS_ESCAPES) != 0, events = (flags & VT_KEYS_EVENTS) != 0;
	Bool repeat = !release && ev->detail == WMKeyRepeated && events;
	unsigned code = 0, shifted = 0, cp;
	char buf[128], letter = 0, evs[8] = "";

	if (flags == 0 || (release && !events))
		return False;
	if (release)
		strcpy(evs, ":3");
	else if (repeat)
		strcpy(evs, ":2");
	if ((code = modifierCode(ks)) != 0) {
		if (!all)
			return False;
	} else if (all && (code = keypadOrMediaCode(ks)) != 0) {
		/* its own code, the keypad's text with it */
	} else if (functionalKey(ks, &letter, &tilde)) {
		if (!release && !repeat)
			return False;	/* pressed: as without it (CSI 1 ; m A, CSI n ; m ~) */
		if (letter)
			snprintf(buf, sizeof(buf), "\033[1;%d%s%c", mods, evs, letter);
		else
			snprintf(buf, sizeof(buf), "\033[%d;%d%s~", tilde, mods, evs);
		ptyWriteStr(tv, buf);
		return True;
	} else if (ks == WK_Return || ks == WK_KP_Enter || ks == WK_Tab || ks == WK_ISO_Left_Tab ||
		   ks == WK_BackSpace) {
		if (!all)
			return False;
		code = ks == WK_BackSpace ? 127 : ks == WK_Tab || ks == WK_ISO_Left_Tab ? 9 : 13;
	} else if (ks == WK_Escape) {
		if (release && !all)
			return False;
		code = 27;
	} else {
		/* a key of text: the key without Shift ('1' for '!', 'a' for 'A'), what it typed the shifted one */
		code = keyCode(ev->baseKeysym ? ev->baseKeysym : ks);
		if (code == 0 && text && (unsigned char)text[0] >= 0x20 && wutf8_decode(text, strlen(text), &cp) > 0)
			code = cp;
		if (code == 0)
			return False;
		if ((state & ShiftMask) && (shifted = keyCode(ks)) == code)
			shifted = 0;
		if (!all && (release || !(state & (ControlMask | Mod1Mask))))
			return False;	/* only Alt and Ctrl with it need telling apart */
	}
	n = snprintf(buf, sizeof(buf), "\033[%u", code);
	if ((flags & VT_KEYS_ALTERNATES) && shifted)
		n += snprintf(buf + n, sizeof(buf) - (size_t)n, ":%u", shifted);
	if (mods != 1 || evs[0])
		n += snprintf(buf + n, sizeof(buf) - (size_t)n, ";%d%s", mods, evs);
	/* its text, as code points */
	if ((flags & VT_KEYS_TEXT) && !release && text && (unsigned char)text[0] >= 0x20 &&
	    !(state & ControlMask) && n < (int)sizeof(buf) - 20) {
		const char *p = text;
		int k, first = 1;

		if (mods == 1 && !evs[0])
			n += snprintf(buf + n, sizeof(buf) - (size_t)n, ";1");
		while (*p && (k = wutf8_decode(p, strlen(p), &cp)) > 0 && n < (int)sizeof(buf) - 12) {
			n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%c%u", first ? ';' : ':', cp);
			first = 0;
			p += k;
		}
	}
	snprintf(buf + n, sizeof(buf) - (size_t)n, "u");
	ptyWriteStr(tv, buf);
	return True;
}

static Bool specialKey(TermView *tv, unsigned keysym, unsigned state)
{
	char buf[32];
	int mod = modParam(state);
	Bool app = vt_app_cursor(tv->vt);
	const char *seq = NULL;
	char letter = 0;
	int tilde = 0;

	switch (keysym) {
	case WK_Up: case WK_KP_Up: letter = 'A'; break;
	case WK_Down: case WK_KP_Down: letter = 'B'; break;
	case WK_Right: case WK_KP_Right: letter = 'C'; break;
	case WK_Left: case WK_KP_Left: letter = 'D'; break;
	case WK_Home: case WK_KP_Home: letter = 'H'; break;
	case WK_End: case WK_KP_End: letter = 'F'; break;
	case WK_Insert: tilde = 2; break;
	case WK_Delete: case WK_KP_Delete: tilde = 3; break;
	case WK_Page_Up: case WK_KP_Page_Up: tilde = 5; break;
	case WK_Page_Down: case WK_KP_Page_Down: tilde = 6; break;
	case WK_F1: letter = 'P'; break;
	case WK_F1 + 1: letter = 'Q'; break;
	case WK_F1 + 2: letter = 'R'; break;
	case WK_F1 + 3: letter = 'S'; break;
	case WK_F1 + 4: tilde = 15; break;
	case WK_F1 + 5: tilde = 17; break;
	case WK_F1 + 6: tilde = 18; break;
	case WK_F1 + 7: tilde = 19; break;
	case WK_F1 + 8: tilde = 20; break;
	case WK_F1 + 9: tilde = 21; break;
	case WK_F1 + 10: tilde = 23; break;
	case WK_F1 + 11: tilde = 24; break;
	case WK_BackSpace:
		seq = (state & ControlMask) ? "\010" : "\177";
		if (state & Mod1Mask)
			ptyWriteStr(tv, "\033");
		break;
	case WK_Tab:
		seq = (state & ShiftMask) ? "\033[Z" : "\t";
		break;
	case WK_ISO_Left_Tab: seq = "\033[Z"; break;
	case WK_Return:
	case WK_KP_Enter:
		if (state & Mod1Mask)
			ptyWriteStr(tv, "\033");
		seq = "\r";
		break;
	case WK_Escape: seq = "\033"; break;
	default:
		return False;
	}
	if (seq) {
		ptyWriteStr(tv, seq);
		return True;
	}
	if (letter) {
		Bool fkey = letter >= 'P' && letter <= 'S';

		if (mod > 1)
			snprintf(buf, sizeof(buf), "\033[1;%d%c", mod, letter);
		else if (app || fkey)
			snprintf(buf, sizeof(buf), "\033O%c", letter);
		else
			snprintf(buf, sizeof(buf), "\033[%c", letter);
	} else {
		if (mod > 1)
			snprintf(buf, sizeof(buf), "\033[%d;%d~", tilde, mod);
		else
			snprintf(buf, sizeof(buf), "\033[%d~", tilde);
	}
	ptyWriteStr(tv, buf);
	return True;
}

/* ------------------------------------------------------------------ */
/* Key bindings                                                       */
/* ------------------------------------------------------------------ */

const char *const TVActionNames[TV_ACTION_COUNT] = {
	"keyCopy", "keyPaste", "keyPastePrimary", "keyZoomIn", "keyZoomOut", "keyZoomReset",
	"keyScrollPageUp", "keyScrollPageDown", "keyScrollLineUp", "keyScrollLineDown", "keySelectAll",
	"keyFind", "keyNewWindow", "keyPreviousPrompt", "keyNextPrompt"
};

const char *const TVDefaultKeys[TV_ACTION_COUNT] = {
	"Ctrl+Shift+C Ctrl+Alt+C",
	"Ctrl+Shift+V Ctrl+Alt+V",
	"Shift+Insert",
	"Ctrl+plus Ctrl+equal Ctrl+KP_Add",
	"Ctrl+minus Ctrl+underscore Ctrl+KP_Subtract",
	"Ctrl+0 Ctrl+KP_0 Ctrl+KP_Insert",
	"Shift+Page_Up",
	"Shift+Page_Down",
	"Shift+Up",
	"Shift+Down",
	"Ctrl+Shift+A",
	"Ctrl+Shift+F",
	"Ctrl+Shift+N",
	"Ctrl+Shift+Up",
	"Ctrl+Shift+Down"
};

#define BIND_MODS (ShiftMask | ControlMask | Mod1Mask | Mod4Mask)

static unsigned foldKey(unsigned ks)
{
	return ks >= 'A' && ks <= 'Z' ? ks + 32 : ks;
}

/* "Ctrl+Shift+C Ctrl+Alt+C": bindings separated by spaces */
static void parseBindings(TermView *tv, int action, const char *spec)
{
	char *copy = wstrdup(spec), *save = NULL, *tok;

	tv->nKeys[action] = 0;
	for (tok = strtok_r(copy, " \t,", &save); tok && tv->nKeys[action] < TV_MAX_KEYS;
	     tok = strtok_r(NULL, " \t,", &save)) {
		unsigned mods = 0, ks = 0;
		char *part = tok, *plus;

		for (;;) {
			/* a trailing "+" is the plus key: "Ctrl++" */
			plus = strchr(part, '+');
			if (plus == NULL || plus[1] == 0) {
				ks = WMKeysymForName(part);
				break;
			}
			*plus = 0;
			if (strcasecmp(part, "Ctrl") == 0 || strcasecmp(part, "Control") == 0)
				mods |= ControlMask;
			else if (strcasecmp(part, "Shift") == 0)
				mods |= ShiftMask;
			else if (strcasecmp(part, "Alt") == 0 || strcasecmp(part, "Meta") == 0 ||
				 strcasecmp(part, "Mod1") == 0)
				mods |= Mod1Mask;
			else if (strcasecmp(part, "Super") == 0 || strcasecmp(part, "Mod4") == 0)
				mods |= Mod4Mask;
			else
				fprintf(stderr, "wterm: unknown modifier \"%s\" in %s\n", part, TVActionNames[action]);
			part = plus + 1;
		}
		if (ks == 0) {
			fprintf(stderr, "wterm: unknown key \"%s\" in %s\n", part, TVActionNames[action]);
			continue;
		}
		tv->keys[action][tv->nKeys[action]].mods = mods;
		tv->keys[action][tv->nKeys[action]].keysym = foldKey(ks);
		tv->nKeys[action]++;
	}
	wfree(copy);
}

/* the action bound to a key event, or -1 */
static int boundAction(TermView *tv, unsigned ks, unsigned state)
{
	unsigned mods = state & BIND_MODS;
	int a, i;

	ks = foldKey(ks);
	for (a = 0; a < TV_ACTION_COUNT; a++)
		for (i = 0; i < tv->nKeys[a]; i++) {
			unsigned want = tv->keys[a][i].mods;
			/* symbols typed with Shift ("plus") match without naming it */
			unsigned have = (!(want & ShiftMask) && ks >= 0x20 && ks < 0x7f && !(ks >= 'a' && ks <= 'z')) ?
				(mods & ~(unsigned)ShiftMask) : mods;

			if (tv->keys[a][i].keysym == ks && have == want)
				return a;
		}
	return -1;
}

static void zoom(TermView *tv, int direction);
static void showFind(TermView *tv);

static void runAction(TermView *tv, int action)
{
	int rows = vt_rows(tv->vt);

	switch (action) {
	case TV_COPY:
		if (tv->hasSelection && tv->selectionText)
			WMSetSelectionText(tv->view, WMSelectionClipboard, tv->selectionText);
		break;
	case TV_PASTE:
		paste(tv, WMSelectionClipboard);
		break;
	case TV_PASTE_PRIMARY:
		paste(tv, WMSelectionPrimary);
		break;
	case TV_ZOOM_IN:
		zoom(tv, 1);
		break;
	case TV_ZOOM_OUT:
		zoom(tv, -1);
		break;
	case TV_ZOOM_RESET:
		zoom(tv, 0);
		break;
	case TV_SCROLL_PAGE_UP:
		scrollView(tv, tv->viewOffset + rows - 1);
		break;
	case TV_SCROLL_PAGE_DOWN:
		scrollView(tv, tv->viewOffset - rows + 1);
		break;
	case TV_SCROLL_LINE_UP:
		scrollView(tv, tv->viewOffset + 1);
		break;
	case TV_SELECT_ALL:
		selectAll(tv);
		break;
	case TV_FIND:
		showFind(tv);
		break;
	case TV_NEW_WINDOW:
		newWindow(tv);
		break;
	case TV_PREVIOUS_PROMPT:
		jumpToPrompt(tv, -1);
		break;
	case TV_NEXT_PROMPT:
		jumpToPrompt(tv, 1);
		break;
	default:
		scrollView(tv, tv->viewOffset - 1);
		break;
	}
}

static void handleKey(WMEvent *ev, void *data)
{
	TermView *tv = data;
	unsigned ks = ev->keysym, st = ev->state;
	Bool ctrl = (st & ControlMask) != 0, alt = (st & Mod1Mask) != 0;

	{
		/* Ctrl held over a link shows it (the hand, underlined) */
		Bool held = ks == WK_Control_L || ks == WK_Control_R ? ev->type == KeyPress : (st & ControlMask) != 0;

		Bool shift = ks == WK_Shift_L || ks == WK_Shift_R ? ev->type == KeyPress : (st & ShiftMask) != 0;

		if (held != tv->ctrlHeld || shift != tv->shiftHeld) {
			tv->ctrlHeld = held;
			tv->shiftHeld = shift;
			updateHover(tv);
		}
	}
	if (ev->type == KeyRelease) {	/* told only if a program asked for it */
		kittyKey(tv, ev, NULL);
		return;
	}
	if (ev->type != KeyPress)
		return;
	if (ks == WK_Shift_L || ks == WK_Shift_R || ks == WK_Control_L || ks == WK_Control_R ||
	    ks == WK_Alt_L || ks == WK_Alt_R || ks == WK_Super_L || ks == 0xffe5 /* Caps_Lock */ ||
	    ks == 0xfe03 /* ISO_Level3_Shift */) {
		kittyKey(tv, ev, NULL);
		return;
	}

	/* the configurable bindings (keyCopy, keyZoomIn...) come first */
	{
		int action = boundAction(tv, ks, st);

		if (action >= 0) {
			runAction(tv, action);
			return;
		}
	}

	if (tv->cfg.scrollTtyKeypress)
		scrollView(tv, 0);
	if (kittyKey(tv, ev, ev->text)) {
		vt_user_input(tv->vt);
		return;
	}
	if (specialKey(tv, ks, st))
		return;

	if (ev->text[0]) {
		/* control characters and Alt as an ESC prefix (meta8 off) */
		if (alt)
			ptyWriteStr(tv, "\033");
		ptyWriteStr(tv, ev->text);
	} else if (ctrl && ks < 0x80) {
		char c = 0;

		if (ks == ' ' || ks == '2' || ks == '@')
			c = 0;
		else if (ks >= '3' && ks <= '7')
			c = (char)(0x1b + (ks - '3'));
		else if (ks == '8' || ks == '?')
			c = 0x7f;
		else if (ks == '/')
			c = 0x1f;
		else
			return;
		if (alt)
			ptyWriteStr(tv, "\033");
		vt_user_input(tv->vt);
		ptyWrite(tv, &c, 1);
	}
}

/* ------------------------------------------------------------------ */
/* Focus, blinking, bell                                              */
/* ------------------------------------------------------------------ */

static void redrawCursor(TermView *tv)
{
	int x, y, vis;

	vt_cursor(tv->vt, &x, &y, &vis);
	WMRedisplayViewRect(tv->textView, textX(tv) + x * tv->cw, tv->cfg.border + y * tv->ch,
			    (unsigned)(2 * tv->cw), (unsigned)tv->ch);
}

static void blink(void *data)
{
	TermView *tv = data;

	tv->blinkTimer = NULL;
	tv->cursorOn = !tv->cursorOn;
	redrawCursor(tv);
	if (tv->focused && (tv->cfg.cursorBlink || vt_cursor_blink(tv->vt) ||
			    (cursorStyle(tv) & 1)))
		tv->blinkTimer = WMAddTimerHandler(tv->cfg.cursorBlinkTime, blink, tv);
	else
		tv->cursorOn = True;
}

/*
 * Text with SGR 5 (blink) shows and hides at the cursor's period. The
 * timer runs only while such text is on the screen: painting it starts
 * the timer, and a tick that finds none left stops it, the text shown.
 */
static void textBlink(void *data)
{
	TermView *tv = data;
	int r, c, rows = vt_rows(tv->vt);
	Bool any = False;

	tv->textBlinkTimer = NULL;
	tv->textShown = !tv->textShown;
	for (r = 0; r < rows; r++) {
		VTLine *l = vt_line(tv->vt, r - tv->viewOffset);

		for (c = 0; l && c < l->width; c++)
			if (l->cells[c].attr & VT_BLINK)
				break;
		if (l == NULL || c == l->width)
			continue;
		any = True;
		WMRedisplayViewRect(tv->textView, 0, tv->cfg.border + r * tv->ch,
				    WMGetViewSize(tv->textView).width, (unsigned)tv->ch);
	}
	if (any)
		tv->textBlinkTimer = WMAddTimerHandler(tv->cfg.cursorBlinkTime, textBlink, tv);
	else
		tv->textShown = True;
}

static void startTextBlink(TermView *tv)
{
	if (tv->textBlinkTimer == NULL)
		tv->textBlinkTimer = WMAddTimerHandler(tv->cfg.cursorBlinkTime, textBlink, tv);
}

static void restartBlink(TermView *tv)
{
	if (tv->blinkTimer)
		WMDeleteTimerHandler(tv->blinkTimer);
	tv->blinkTimer = NULL;
	tv->cursorOn = True;
	if (tv->focused && (tv->cfg.cursorBlink || vt_cursor_blink(tv->vt) || (cursorStyle(tv) & 1)))
		tv->blinkTimer = WMAddTimerHandler(tv->cfg.cursorBlinkTime, blink, tv);
	redrawCursor(tv);
}

/* the input method told where the cursor is (its candidates near it), as it moves; off without the focus */
static void updateTextInput(TermView *tv)
{
	int cx, cy, cvis, r[4];

	if (!tv->focused) {
		if (tv->imeRect[2]) {
			WMSetViewTextInput(tv->textView, False, 0, 0, 0, 0);
			memset(tv->imeRect, 0, sizeof(tv->imeRect));
		}
		return;
	}
	vt_cursor(tv->vt, &cx, &cy, &cvis);
	r[0] = textX(tv) + cx * tv->cw;
	r[1] = tv->cfg.border + (cy + tv->viewOffset) * tv->ch;
	r[2] = tv->cw;
	r[3] = tv->ch;
	if (memcmp(r, tv->imeRect, sizeof(r)) == 0)
		return;
	memcpy(tv->imeRect, r, sizeof(r));
	WMSetViewTextInput(tv->textView, True, r[0], r[1], (unsigned)r[2], (unsigned)r[3]);
}

/* the input method: its text written goes to the program as typed; the one composed is shown */
static void handleTextInput(WMEvent *ev, void *data)
{
	TermView *tv = data;

	if (ev->type != TextInput || ev->string == NULL)
		return;
	if (ev->detail == WMTextInputCommit) {
		if (*ev->string) {
			if (tv->cfg.scrollTtyKeypress)
				scrollView(tv, 0);
			ptyWriteStr(tv, ev->string);
		}
	} else if (ev->detail == WMTextInputPreedit) {
		wfree(tv->preedit);
		tv->preedit = *ev->string ? wstrdup(ev->string) : NULL;
		tv->preeditCursor = ev->cursorBegin;
		redrawAll(tv);
	}
}

static void handleFocus(WMEvent *ev, void *data)
{
	TermView *tv = data;

	if (ev->type == FocusIn) {
		tv->focused = True;
		if (vt_focus_events(tv->vt))
			ptyWriteStr(tv, "\033[I");
	} else if (ev->type == FocusOut) {
		tv->focused = False;
		if (tv->preedit) {	/* the input method lets it go */
			wfree(tv->preedit);
			tv->preedit = NULL;
			redrawAll(tv);
		}
		if (tv->ctrlHeld || tv->shiftHeld) {	/* their release goes elsewhere */
			tv->ctrlHeld = tv->shiftHeld = False;
			updateHover(tv);
		}
		if (vt_focus_events(tv->vt))
			ptyWriteStr(tv, "\033[O");
	}
	restartBlink(tv);
	updateTextInput(tv);
}

static void endFlash(void *data)
{
	TermView *tv = data;

	tv->flashTimer = NULL;
	tv->visualFlash = False;
	redrawAll(tv);
}

static void onBell(void *data)
{
	TermView *tv = data;

	if (tv->cfg.visualBell) {
		if (tv->flashTimer == NULL) {
			tv->visualFlash = True;
			redrawAll(tv);
			tv->flashTimer = WMAddTimerHandler(80, endFlash, tv);
		}
	} else {
		WMBell(tv->scr);
	}
}

static void onTitle(void *data, const char *title)
{
	TermView *tv = data;

	if (tv->titleAction)
		tv->titleAction(tv, title, tv->titleData);
}

/* OSC 52: what the program copied, put where it asked (the text up to a NUL) */
/* the color of OSC 4 (index), 10, 11, 12: where it is kept, and the
 * configured one */
static WMColor **colorSlot(TermView *tv, int which, int index, WMColor ***base)
{
	switch (which) {
	case VT_COLOR_PALETTE:
		if (index < 0 || index > 255)
			return NULL;
		*base = &tv->basePalette[index];
		return &tv->palette[index];
	case VT_COLOR_FG: *base = &tv->baseFg; return &tv->fg;
	case VT_COLOR_BG: *base = &tv->baseBg; return &tv->bg;
	case VT_COLOR_CURSOR: *base = &tv->baseCursor; return &tv->cursorColor;
	}
	return NULL;
}

/* the kitty protocol's PNG, premultiplied ARGB as the pictures are kept */
static uint32_t *onDecodePNG(void *data, const unsigned char *png, size_t len, int *width, int *height)
{
	RImage *img = RCreateImageFromPNGData(png, len);
	uint32_t *px;
	size_t i, n;
	int bpp;

	(void)data;
	if (img == NULL)
		return NULL;
	bpp = img->format == RRGBAFormat ? 4 : 3;
	n = (size_t)img->width * (size_t)img->height;
	px = malloc(sizeof(uint32_t) * (n ? n : 1));
	if (px)
		for (i = 0; i < n; i++) {
			const unsigned char *s = img->data + i * (size_t)bpp;
			unsigned a = bpp == 4 ? s[3] : 255;

			px[i] = (uint32_t)a << 24 | (uint32_t)(s[0] * a / 255) << 16 | (uint32_t)(s[1] * a / 255) << 8 |
				(uint32_t)(s[2] * a / 255);
		}
	*width = img->width;
	*height = img->height;
	RReleaseImage(img);
	return px;
}

static unsigned char *onInflate(void *data, const unsigned char *in, size_t len, size_t *outLen, size_t maxOut)
{
	(void)data;
	return RZlibDecode(in, len, outLen, maxOut);
}

static void onPixelSize(void *data, int *width, int *height, int *cellWidth, int *cellHeight)
{
	TermView *tv = data;

	*cellWidth = tv->cw;
	*cellHeight = tv->ch;
	*width = vt_cols(tv->vt) * tv->cw;
	*height = vt_rows(tv->vt) * tv->ch;
}

static int onGetColor(void *data, int which, int index, unsigned short rgb[3])
{
	TermView *tv = data;
	WMColor **base, **slot = colorSlot(tv, which, index, &base), *c;

	if (slot == NULL)
		return 0;
	c = *slot ? *slot : tv->fg;	/* no cursor color: the text's */
	rgb[0] = WMRedComponentOfColor(c);
	rgb[1] = WMGreenComponentOfColor(c);
	rgb[2] = WMBlueComponentOfColor(c);
	return 1;
}

static void onSetColor(void *data, int which, int index, const char *spec)
{
	TermView *tv = data;
	WMColor **base, **slot = colorSlot(tv, which, index, &base), *c;

	if (slot == NULL)
		return;
	c = spec ? WMCreateNamedColor(tv->scr, spec, True) : WMRetainColor(*base);
	if (spec && c == NULL)
		return;	/* not a color: as it was */
	WMReleaseColor(*slot);
	*slot = c;
	WMRedisplayView(tv->view);	/* the border too (the background) */
	redrawAll(tv);
}

static void onClipboard(void *data, char which, const char *text, size_t len)
{
	TermView *tv = data;

	(void)len;
	WMSetSelectionText(tv->view, which == 'p' ? WMSelectionPrimary : WMSelectionClipboard, text);
}

static void onAnswer(void *data, const char *bytes, size_t len)
{
	TermView *tv = data;

	/* asked by no program that reads them (the bytes of a binary file shown): dropped */
	if (tv->pty >= 0 && !pty_reads_answers(tv->pty))
		return;
	ptyWrite(tv, bytes, len);
}

void TVSetTitleAction(TermView *tv, void (*action)(TermView *, const char *, void *), void *data)
{
	tv->titleAction = action;
	tv->titleData = data;
}

/* ------------------------------------------------------------------ */
/* The pty                                                            */
/* ------------------------------------------------------------------ */

static void childExited(TermView *tv)
{
	int status;

	if (tv->ptyHandler)
		WMDeleteInputHandler(tv->ptyHandler);
	tv->ptyHandler = NULL;
	if (tv->writeHandler)
		WMDeleteInputHandler(tv->writeHandler);
	tv->writeHandler = NULL;
	tv->outLen = tv->outOff = 0;
	close(tv->pty);
	tv->pty = -1;
	if (tv->child > 0)
		waitpid(tv->child, &status, 0);
	tv->child = -1;
	if (!tv->cfg.hold)
		exit(0);
}

/* the frame mode 2026 held back for too long: painted (a program that
 * never turns it off does not freeze the window) */
static void syncTimeout(void *data)
{
	TermView *tv = data;

	tv->syncTimer = NULL;
	redrawDirty(tv);
}

/* the output read: painted, or held while a frame is drawn (mode 2026) */
static void paintOutput(TermView *tv)
{
	if (vt_synchronized(tv->vt)) {
		if (tv->syncTimer == NULL)
			tv->syncTimer = WMAddTimerHandler(SYNC_TIMEOUT, syncTimeout, tv);
		return;
	}
	if (tv->syncTimer) {
		WMDeleteTimerHandler(tv->syncTimer);
		tv->syncTimer = NULL;
	}
	redrawDirty(tv);
}

static void ptyInput(int fd, int mask, void *data)
{
	TermView *tv = data;
	char buf[65536];
	ssize_t n;

	(void)mask;
	n = read(fd, buf, sizeof(buf));
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {	/* EIO when the slave side is closed */
		childExited(tv);
		return;
	}
	{
		int before = vt_scrollback_count(tv->vt), wasAlt = vt_alt_screen(tv->vt);
		unsigned long scrolled = vt_lines_scrolled(tv->vt);

		vt_write(tv->vt, buf, (size_t)n);
		scrolled = vt_lines_scrolled(tv->vt) - scrolled;
		if (tv->viewOffset > 0) {
			if (tv->cfg.scrollTtyOutput) {
				tv->viewOffset = 0;
				vt_mark_all_dirty(tv->vt);
			} else {
				/* stay on the same text while new lines arrive (a full scrollback too) */
				tv->viewOffset += (int)scrolled;
				if (tv->viewOffset > vt_scrollback_count(tv->vt))
					tv->viewOffset = vt_scrollback_count(tv->vt);
			}
		}
		followSelection(tv, scrolled, False);
		if (vt_scrollback_count(tv->vt) != before || vt_alt_screen(tv->vt) != wasAlt)
			updateScroller(tv);
	}
	tv->cursorOn = True;
	if (tv->find.n > 0) {	/* the rows moved: looked for again at the next step */
		tv->find.n = 0;
		tv->find.stale = True;
	}
	if (tv->pointerIn)
		updateHover(tv);
	else	/* a mode or a shape asked: shown when the pointer comes in */
		updatePointerShape(tv);
	paintOutput(tv);
	updateTextInput(tv);
}

Bool TVStart(TermView *tv)
{
	tv->pty = pty_spawn(tv->cfg.command, tv->cfg.termName ? tv->cfg.termName : "xterm-256color",
			    tv->cfg.cwd, tv->cfg.loginShell, vt_cols(tv->vt), vt_rows(tv->vt),
			    vt_cols(tv->vt) * tv->cw, vt_rows(tv->vt) * tv->ch, &tv->child);
	if (tv->pty < 0)
		return False;
	tv->ptyCols = vt_cols(tv->vt);
	tv->ptyRows = vt_rows(tv->vt);
	tv->ptyCw = tv->cw;
	tv->ptyCh = tv->ch;
	/* never blocks: a long paste is queued (ptyWrite) while the output is read */
	fcntl(tv->pty, F_SETFL, fcntl(tv->pty, F_GETFL) | O_NONBLOCK);
	tv->ptyHandler = WMAddInputHandler(tv->pty, WIReadMask, ptyInput, tv);
	return True;
}

/* ------------------------------------------------------------------ */
/* Construction and layout                                            */
/* ------------------------------------------------------------------ */

/* the four faces at a pixel size; the cell is the advance of "M" by the line height */
static void setFonts(TermView *tv, int size)
{
	static const WMFontStyle styles[4] = { 0, WFBold, WFItalic, WFBold | WFItalic };
	WMFont *base = WMCopyFontWithSize(tv->scr, tv->baseFont, size);
	int i;

	if (base == NULL)
		return;
	for (i = 0; i < 4; i++) {
		WMReleaseFont(tv->fonts[i]);
		tv->fonts[i] = i == 0 ? WMRetainFont(base) : WMCopyFontWithStyle(tv->scr, base, styles[i]);
		if (tv->fonts[i] == NULL)
			tv->fonts[i] = WMRetainFont(base);
	}
	WMReleaseFont(base);
	tv->fontSize = size;
	tv->cw = WMWidthOfString(tv->fonts[0], "M", 1);
	tv->ch = (int)WMFontHeight(tv->fonts[0]);
	tv->ascent = WMFontAscent(tv->fonts[0]);
	if (tv->cw < 1)
		tv->cw = 1;
}

static void layout(TermView *tv);

void TVSetFontSize(TermView *tv, int size)
{
	unsigned w, h;

	if (size < 6)
		size = 6;
	if (size > 96)
		size = 96;
	if (size == tv->fontSize)
		return;
	setFonts(tv, size);
	/* the window keeps its size: the same area holds more or fewer cells */
	TVSizeForCells(tv, vt_cols(tv->vt), vt_rows(tv->vt), &w, &h);
	if (tv->resizeAction)
		tv->resizeAction(tv, w, h, tv->resizeData);
	layout(tv);
}

int TVFontSize(TermView *tv)
{
	return tv->fontSize;
}

/* Ctrl + / Ctrl - / Ctrl 0: the usual steps of terminal zoom */
static void zoom(TermView *tv, int direction)
{
	static const int steps[] = { 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 26, 28, 32,
		36, 40, 44, 48, 56, 64, 72, 80, 96 };
	int n = (int)(sizeof(steps) / sizeof(steps[0])), i, size = tv->fontSize;

	if (direction == 0) {
		size = tv->defaultFontSize;
	} else if (direction > 0) {
		for (i = 0; i < n && steps[i] <= tv->fontSize; i++)
			;
		size = i < n ? steps[i] : steps[n - 1];
	} else {
		for (i = n - 1; i >= 0 && steps[i] >= tv->fontSize; i--)
			;
		size = i >= 0 ? steps[i] : steps[0];
	}
	TVSetFontSize(tv, size);
}

void TVSetResizeAction(TermView *tv, void (*action)(TermView *tv, unsigned width, unsigned height,
						    void *data), void *data)
{
	tv->resizeAction = action;
	tv->resizeData = data;
}

/* the size of the pty, in cells and pixels: the program learns it (SIGWINCH) */
static void setPtySize(TermView *tv)
{
	tv->ptyCols = vt_cols(tv->vt);
	tv->ptyRows = vt_rows(tv->vt);
	tv->ptyCw = tv->cw;
	tv->ptyCh = tv->ch;
	pty_set_size(tv->pty, tv->ptyCols, tv->ptyRows, tv->ptyCols * tv->cw, tv->ptyRows * tv->ch);
}

static void layout(TermView *tv)
{
	WMSize size = WMGetViewSize(tv->view);
	int sw = reservedWidth(tv), bw = scrollBarWidth(tv);
	int tw = (int)size.width - sw, cols, rows;

	if (tv->scroller) {
		/* pinned beside the text, or over its edge */
		WMMoveWidget(tv->scroller, tv->cfg.scrollBarRight ? (int)size.width - bw : 0, 0);
		WMResizeWidget(tv->scroller, (unsigned)bw, size.height);
	}
	placeFind(tv);
	WMMoveView(tv->textView, tv->cfg.scrollBarRight ? 0 : sw, 0);
	WMResizeView(tv->textView, (unsigned)(tw > 1 ? tw : 1), size.height);
	cols = (tw - 2 * tv->cfg.border) / tv->cw;
	rows = ((int)size.height - 2 * tv->cfg.border) / tv->ch;
	if (cols < 2)
		cols = 2;
	if (rows < 1)
		rows = 1;
	if (cols != vt_cols(tv->vt) || rows != vt_rows(tv->vt)) {
		vt_resize(tv->vt, cols, rows);
		if (tv->viewOffset > vt_scrollback_count(tv->vt))
			tv->viewOffset = vt_scrollback_count(tv->vt);
		followSelection(tv, 0, True);
		updateScroller(tv);
	}
	/* the cells, or only their pixels (a zoom that keeps the cells): told to the program */
	if (tv->pty >= 0 && (cols != tv->ptyCols || rows != tv->ptyRows || tv->cw != tv->ptyCw || tv->ch != tv->ptyCh))
		setPtySize(tv);
	redrawAll(tv);
}

static void didResize(void *self, WMNotification *notif)
{
	(void)notif;
	layout(self);
}

static void handleDestroy(WMEvent *ev, void *data)
{
	TermView *tv = data;
	int i;

	if (ev->type != DestroyNotify)
		return;
	if (tv->ptyHandler)
		WMDeleteInputHandler(tv->ptyHandler);
	if (tv->writeHandler)
		WMDeleteInputHandler(tv->writeHandler);
	wfree(tv->outBuf);
	if (tv->pty >= 0)
		close(tv->pty);
	if (tv->child > 0)
		kill(tv->child, SIGHUP);
	if (tv->blinkTimer)
		WMDeleteTimerHandler(tv->blinkTimer);
	if (tv->flashTimer)
		WMDeleteTimerHandler(tv->flashTimer);
	if (tv->textBlinkTimer)
		WMDeleteTimerHandler(tv->textBlinkTimer);
	if (tv->syncTimer)
		WMDeleteTimerHandler(tv->syncTimer);
	if (tv->busHandler)
		WMDeleteInputHandler(tv->busHandler);
	if (tv->bus)
		WMDBusClose(tv->bus);
	WMRemoveNotificationObserver(tv);
	vt_free(tv->vt);
	wfree(tv->hover.uri);
	wfree(tv->menuUri);
	wfree(tv->find.m);
	wfree(tv->preedit);
	releasePalette(tv);
	for (i = 0; i < RGB_CACHE; i++)
		WMReleaseColor(tv->rgbCache[i].color);
	for (i = 0; i < 4; i++)
		WMReleaseFont(tv->fonts[i]);
	WMReleaseFont(tv->baseFont);
	wfree(tv->fontName);
	if (tv->menu)
		WMDestroyMenu(tv->menu);
	wfree(tv->selectionText);
	if (tv->pastedFiles) {
		for (i = 0; i < WMGetArrayItemCount(tv->pastedFiles); i++)
			unlink(WMGetFromArray(tv->pastedFiles, i));
		WMFreeArray(tv->pastedFiles);
	}
	free(tv);
}

/* the scroll bar as configured (none without scrollBar) */
static void makeScroller(TermView *tv)
{
	WMScreen *scr = tv->scr;
	WMColor *trough, *knob;

	tv->scrollerShown = False;
	if (!tv->cfg.scrollBar)
		return;
	tv->scroller = WMCreateScroller(tv);
	WMSetScrollerArrowsPosition(tv->scroller, WSAMinEnd);
	if (tv->cfg.scrollStyle)
		WMSetScrollerStyle(tv->scroller, strcmp(tv->cfg.scrollStyle, "modern") == 0 ? WSModernStyle : WSClassicStyle);
	WMSetScrollerAction(tv->scroller, scrollerAction, tv);
	WMSetScrollerThickness(tv->scroller, scrollBarWidth(tv));
	/* a dark trough so the knob stands out; both configurable */
	trough = namedColor(scr, tv->cfg.troughColor, "#555555");
	knob = tv->cfg.scrollColor ? WMCreateNamedColor(scr, tv->cfg.scrollColor, True) : NULL;
	WMSetScrollerColors(tv->scroller, trough, knob);
	WMReleaseColor(trough);
	WMReleaseColor(knob);
	if (!tv->cfg.scrollBarPinned) {
		/* over the text, hidden until the pointer reaches the edge or the text scrolls */
		WMSetScrollerOverlay(tv->scroller, True);
		WMSetScrollerFadeTimes(tv->scroller, tv->cfg.scrollBarFadeTime > 0 ? tv->cfg.scrollBarFadeTime : 150,
				       tv->cfg.scrollBarHideDelay > 0 ? tv->cfg.scrollBarHideDelay : 800);
		WMMapWidget(tv->scroller);
		tv->scrollerShown = True;
	} else if (!tv->cfg.scrollBarAutoHide) {
		/* pinned; with scrollBarAutoHide it appears with the first scrollback line */
		WMMapWidget(tv->scroller);
		tv->scrollerShown = True;
	}
}

static Bool sameString(const char *a, const char *b)
{
	return a == b || (a && b && strcmp(a, b) == 0);
}

/*
 * Another configuration for a terminal that runs (the Preferences panel):
 * the font, the colors, the cursor, the bell and the scroll bar change at
 * once; the window keeps its size and holds more or fewer cells. What only
 * matters at the start (the program, the size in cells, the scrollback
 * length) stays. No string of cfg is kept but the scroll bar's colors.
 */
/* the system's scroll bars (WMGLOBAL, WPrefs) in place of the terminal's own: their side, style and showing */
static void systemScrollBar(TermView *tv)
{
	if (!tv->cfg.scrollBarSystem)
		return;
	tv->cfg.scrollBarRight = !WMDefaultScrollersOnLeft(tv->scr);
	tv->cfg.scrollStyle = WMGetDefaultScrollerStyle(tv->scr) == WSModernStyle ? "modern" : "classic";
	tv->cfg.scrollBarPinned = WMDefaultScrollersAlwaysShown(tv->scr);
}

void TVApplyConfig(TermView *tv, const TermConfig *cfg)
{
	TermConfig old = tv->cfg;
	Bool fontChanged = !sameString(cfg->font, tv->fontName);
	Bool scrollerChanged;
	unsigned w, h;

	tv->cfg.boldIsBright = cfg->boldIsBright;
	tv->cfg.cursorShape = cfg->cursorShape;
	tv->cfg.cursorBlink = cfg->cursorBlink;
	tv->cfg.cursorBlinkTime = cfg->cursorBlinkTime > 0 ? cfg->cursorBlinkTime : BLINK_TIME;
	tv->cfg.visualBell = cfg->visualBell;
	tv->cfg.scrollTtyOutput = cfg->scrollTtyOutput;
	tv->cfg.scrollTtyKeypress = cfg->scrollTtyKeypress;
	tv->cfg.wheelScrollLines = cfg->wheelScrollLines > 0 ? cfg->wheelScrollLines : 3;
	tv->cfg.border = cfg->border >= 0 ? cfg->border : 0;
	tv->cfg.scrollBar = cfg->scrollBar;
	tv->cfg.scrollBarRight = cfg->scrollBarRight;
	tv->cfg.scrollBarPinned = cfg->scrollBarPinned;
	tv->cfg.scrollBarAutoHide = cfg->scrollBarAutoHide;
	tv->cfg.scrollBarWidth = cfg->scrollBarWidth;
	tv->cfg.scrollStyle = cfg->scrollStyle && strcmp(cfg->scrollStyle, "modern") == 0 ? "modern" :
		cfg->scrollStyle ? "classic" : NULL;
	tv->cfg.scrollBarSystem = cfg->scrollBarSystem;
	systemScrollBar(tv);
	scrollerChanged = old.scrollBar != tv->cfg.scrollBar || old.scrollBarPinned != tv->cfg.scrollBarPinned ||
		old.scrollBarAutoHide != tv->cfg.scrollBarAutoHide || old.scrollBarWidth != tv->cfg.scrollBarWidth ||
		!sameString(old.scrollStyle, tv->cfg.scrollStyle);

	releasePalette(tv);
	makePalette(tv, cfg);

	if (fontChanged) {
		WMFont *base = WMCreateFont(tv->scr, cfg->font ? cfg->font : "monospace:pixelsize=15");

		if (base) {
			WMReleaseFont(tv->baseFont);
			tv->baseFont = base;
			tv->defaultFontSize = WMFontPixelSize(base);
			tv->fontSize = 0;
		}
		wfree(tv->fontName);
		tv->fontName = cfg->font ? wstrdup(cfg->font) : NULL;
	}
	/* a font of its own makes the zoom start again from its size */
	if (fontChanged || old.border != tv->cfg.border)
		setFonts(tv, fontChanged ? tv->defaultFontSize : tv->fontSize);

	if (scrollerChanged && tv->scroller) {
		WMDestroyWidget(tv->scroller);
		tv->scroller = NULL;
	}
	if (scrollerChanged)
		makeScroller(tv);
	/* the size hints follow the cells; the window keeps its size */
	TVSizeForCells(tv, vt_cols(tv->vt), vt_rows(tv->vt), &w, &h);
	if (tv->resizeAction)
		tv->resizeAction(tv, w, h, tv->resizeData);
	layout(tv);
	updateScroller(tv);
	restartBlink(tv);
	WMRedisplayView(tv->view);
}

TermView *TVCreate(WMWidget *parent, const TermConfig *cfg)
{
	TermView *tv = calloc(1, sizeof(TermView));
	WMScreen *scr = WMWidgetScreen(parent);
	VTCallbacks cb;
	unsigned w, h;

	if (termClass == 0)
		termClass = W_RegisterUserWidget();
	tv->widgetClass = termClass;
	tv->scr = scr;
	tv->cfg = *cfg;
	tv->cfg.scrollStyle = cfg->scrollStyle && strcmp(cfg->scrollStyle, "modern") == 0 ? "modern" : cfg->scrollStyle ? "classic" : NULL;
	systemScrollBar(tv);
	if (tv->cfg.wheelScrollLines <= 0)
		tv->cfg.wheelScrollLines = 3;
	if (tv->cfg.cursorBlinkTime <= 0)
		tv->cfg.cursorBlinkTime = BLINK_TIME;
	if (tv->cfg.cutChars == NULL)
		tv->cfg.cutChars = TV_DEFAULT_CUTCHARS;
	{
		int a;

		for (a = 0; a < TV_ACTION_COUNT; a++)
			parseBindings(tv, a, cfg->keys[a] ? cfg->keys[a] : TVDefaultKeys[a]);
	}
	tv->pty = -1;
	tv->cursorOn = True;
	tv->textShown = True;

	/* the system monospace font (the built-in FreeMono when none is installed) */
	tv->baseFont = WMCreateFont(scr, cfg->font ? cfg->font : "monospace:pixelsize=15");
	tv->fontName = cfg->font ? wstrdup(cfg->font) : NULL;
	tv->cfg.font = NULL;	/* fontName is kept instead */
	if (tv->baseFont == NULL)
		tv->baseFont = WMMonospaceFontOfSize(scr, 14);
	tv->defaultFontSize = WMFontPixelSize(tv->baseFont);
	setFonts(tv, tv->defaultFontSize);

	memset(&cb, 0, sizeof(cb));
	cb.data = tv;
	cb.write = onAnswer;
	cb.title = onTitle;
	cb.bell = onBell;
	cb.clipboard = onClipboard;
	cb.getColor = onGetColor;
	cb.pixelSize = onPixelSize;
	cb.decodePNG = onDecodePNG;
	cb.inflate = onInflate;
	cb.notify = onNotify;
	cb.setColor = onSetColor;
	tv->vt = vt_new(cfg->cols > 0 ? cfg->cols : 80, cfg->rows > 0 ? cfg->rows : 24,
			 cfg->unlimitedScrollback ? -1 : cfg->saveLines, &cb);
	makePalette(tv, cfg);
	vt_set_term_name(tv->vt, tv->cfg.termName ? tv->cfg.termName : "xterm-256color");

	tv->view = WMCreateView(WMWidgetView(parent), tv);
	WMSetViewAcceptsFocus(tv->view, True);
	WMSetViewHandlesTab(tv->view, True);
	/* Ctrl + / Ctrl - / Ctrl 0 change the font size, not the window zoom */
	WMSetViewHandlesZoomKeys(tv->view, True);
	WMSetViewTransparent(tv->view, True);
	WMSetViewPaintProc(tv->view, paintBackground, tv);	/* under a hidden scroller */
	tv->textView = WMCreateView(tv->view, NULL);
	WMSetViewPaintProc(tv->textView, paintText, tv);
	WMSetViewTransparent(tv->textView, True);
	WMSetWidgetCursor(tv, WCDefault);
	WMSetViewCursor(tv->textView, WCDefault);
	tv->pointerShape = WCDefault;
	WMMapView(tv->textView);
	makeScroller(tv);
	WMCreateEventHandler(tv->view, KeyPressMask | KeyReleaseMask, handleKey, tv);
	WMCreateEventHandler(tv->view, FocusChangeMask, handleFocus, tv);
	WMCreateEventHandler(tv->view, TextInputMask, handleTextInput, tv);
	WMCreateEventHandler(tv->view, StructureNotifyMask, handleDestroy, tv);
	WMCreateEventHandler(tv->textView, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask | PointerMotionMask |
			     LeaveWindowMask,
			     handleMouse, tv);
	WMSetViewNotifySizeChanges(tv->view, True);
	WMAddNotificationObserver(didResize, tv, WMViewSizeDidChangeNotification, tv->view);

	TVSizeForCells(tv, vt_cols(tv->vt), vt_rows(tv->vt), &w, &h);
	WMResizeView(tv->view, w, h);
	layout(tv);
	return tv;
}

struct VT *TVTerminal(TermView *tv)
{
	return tv->vt;
}
