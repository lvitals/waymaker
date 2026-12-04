/*
 * previewview.c -- a file shown as it is, not opened (the finder's
 * preview): its lines in the editor's font and colours, the line of a
 * match in the middle and marked, moved by the wheel
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "previewview.h"

#include <stdlib.h>
#include <string.h>

#define LINE_MAX_	1024	/* the bytes of a line shown */
#define WHEEL_LINES	3

struct PreviewView {
	int widgetClass;	/* the first two members of every widget */
	WMView *view;

	WMScreen *scr;
	WMFont *font;
	int cw, ch;
	WMColor *back, *curline, *dots, *syntax[HL_COUNT];
	char *path;		/* the file shown, or none */
	pos_t line;		/* in the middle */
	Bool mark;		/* it marked */
	long scroll;		/* lines moved by the wheel */
};

static int previewClass;

static void releaseColours(PreviewView *pv)
{
	int i;

	if (pv->back == NULL)
		return;
	WMReleaseColor(pv->back);
	WMReleaseColor(pv->curline);
	WMReleaseColor(pv->dots);
	for (i = 0; i < HL_COUNT; i++)
		WMReleaseColor(pv->syntax[i]);
	pv->back = NULL;
}

void PVSetPalette(PreviewView *pv, const struct palette *pal)
{
	int i;

	releaseColours(pv);
	pv->back = EVCreateColour(pv->scr, pal->back);
	pv->curline = EVCreateColour(pv->scr, pal->curline);
	pv->dots = EVCreateColour(pv->scr, pal->dots);
	for (i = 0; i < HL_COUNT; i++)
		pv->syntax[i] = EVCreateColour(pv->scr, pal->syntax[i]);
	WMRedisplayView(pv->view);
}

void PVSetFont(PreviewView *pv, WMFont *font)
{
	if (pv->font)
		WMReleaseFont(pv->font);
	pv->font = WMRetainFont(font);
	pv->cw = WMWidthOfString(font, "M", 1);
	pv->ch = (int)WMFontHeight(font);
	if (pv->cw < 1)
		pv->cw = 1;
	if (pv->ch < 1)
		pv->ch = 1;
	WMRedisplayView(pv->view);
}

void PVShow(PreviewView *pv, const char *path, pos_t line, Bool mark)
{
	if (path == NULL || pv->path == NULL || strcmp(path, pv->path) != 0 || line != pv->line)
		pv->scroll = 0;	/* another: as it starts */
	free(pv->path);
	pv->path = path ? strdup(path) : NULL;
	if (path == NULL)
		preview_forget();
	pv->line = line;
	pv->mark = mark;
	WMRedisplayView(pv->view);
}

/* the line [ls, le) at y, lexed from the state *lex (shown: not when
 * only lexed) */
static void paintLine(PreviewView *pv, WMPainter *p, int y, pos_t ls, pos_t le, int *lex, Bool cur, Bool shown)
{
	static char text[LINE_MAX_];
	static unsigned char cls[LINE_MAX_];
	int n = (int)(le - ls < LINE_MAX_ ? le - ls : LINE_MAX_), i, k, col = 0, lang = preview_lang();
	int tab = B->tabsize > 0 ? B->tabsize : 4, width = (int)WMGetViewSize(pv->view).width;

	buf_copy(ls, (pos_t)n, text);
	if (syn_has(lang))
		*lex = syn_line(lang, text, n, *lex, cls);
	else
		memset(cls, HL_TEXT, (size_t)n);
	if (!shown)
		return;
	if (cur)
		WMPaintFillRect(p, pv->curline, 0, y, (unsigned)width, (unsigned)pv->ch);
	for (i = 0; i < n && col * pv->cw < width; i += k) {
		unsigned char c = (unsigned char)text[i];

		k = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (i + k > n)
			k = n - i;
		if (c == '\t') {
			col += tab - col % tab;
			continue;
		}
		if (c >= ' ' && c != 127)
			WMPaintString(p, pv->font, pv->syntax[cls[i]], col * pv->cw, y, text + i, k);
		col++;
	}
}

static void paintSaying(PreviewView *pv, WMPainter *p, const char *say)
{
	WMSize size = WMGetViewSize(pv->view);
	int w = WMWidthOfString(pv->font, say, -1);

	WMPaintString(p, pv->font, pv->syntax[HL_COMMENT], ((int)size.width - w) / 2,
		      ((int)size.height - pv->ch) / 2, say, -1);
}

static void paint(WMView *view, WMPainter *p, void *data)
{
	PreviewView *pv = data;
	WMSize size = WMGetViewSize(view);
	struct buf *keep;
	pos_t first, ls, le, i;
	int rows = (int)size.height / pv->ch, row, lex = 0, kind;

	WMPaintFillRect(p, pv->back, 0, 0, size.width, size.height);
	if (pv->path == NULL)
		return;
	kind = preview_load(pv->path);
	if (kind == PV_BINARY) {
		paintSaying(pv, p, _("Binary file"));
		return;
	}
	if (kind != PV_TEXT) {
		paintSaying(pv, p, _("Cannot read the file"));
		return;
	}
	first = preview_first(pv->line, rows, &pv->scroll);
	keep = B;
	B = preview_buf();
	ls = buf_lineoff(first);
	/* the state of the lexer there: from the start, if not too far */
	if (syn_has(preview_lang()) && ls <= PREVIEW_LEX_BACK)
		for (i = 0; i < ls; i = le + 1) {
			le = buf_lineend(i);
			paintLine(pv, p, 0, i, le, &lex, False, False);
		}
	for (row = 0; row <= rows && ls <= buf_len(); row++) {
		le = buf_lineend(ls);
		paintLine(pv, p, row * pv->ch, ls, le, &lex, pv->mark && first + (pos_t)row == pv->line, True);
		if (le >= buf_len())
			break;
		ls = le + 1;
	}
	B = keep;
}

static void handleEvents(WMEvent *e, void *data)
{
	PreviewView *pv = data;

	switch (e->type) {
	case ButtonPress:
		if (e->button == Button4 || e->button == Button5) {
			pv->scroll += e->button == Button4 ? -WHEEL_LINES : WHEEL_LINES;
			WMRedisplayView(pv->view);
		}
		break;
	case DestroyNotify:
		releaseColours(pv);
		if (pv->font)
			WMReleaseFont(pv->font);
		free(pv->path);
		free(pv);
		break;
	}
}

PreviewView *PVCreate(WMWidget *parent)
{
	PreviewView *pv = calloc(1, sizeof(*pv));

	if (pv == NULL)
		return NULL;
	if (previewClass == 0)
		previewClass = W_RegisterUserWidget();
	pv->widgetClass = previewClass;
	pv->view = WMCreateView(WMWidgetView(parent), pv);
	pv->scr = WMWidgetScreen(parent);
	WMSetViewPaintProc(pv->view, paint, pv);
	WMCreateEventHandler(pv->view, ButtonPressMask | StructureNotifyMask, handleEvents, pv);
	return pv;
}
