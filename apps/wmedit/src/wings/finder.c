/*
 * finder.c -- Open File in Project, Search in Project and Go to File in
 * wmedit: the
 * quick open, docked at the top of the window over the editor (not a
 * window of its own), as wide as the window allows and as tall as its
 * results: the query with the count beside it, the results (the
 * project's files that match it, or the lines of their text), each with
 * its icon, its name, then the folder it is in; a search of the text
 * shows the line chosen under them.  It follows the window as it is
 * resized or zoomed, and closes when the focus leaves it.  The work (the
 * walk, the match, the search) is the text layer's finder, done while the
 * program is idle; Go to File lists the open documents instead, the
 * active one first, matched as the project's files are.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include "previewview.h"
#include "../core/path.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SHOWN	1000	/* the results listed at most (the count says all) */
#define ROWS	12	/* the rows seen at most */
#define PAD	6	/* around the parts, in the window's units */
#define ICON	16
#define PREVIEW_LINES 9

static struct {
	WMFrame *frame;
	WMTextField *query;
	WMList *list;
	WMLabel *count;
	PreviewView *preview;
	WMFont *font;
	int mode;
	int listed;		/* the results in the list */
	Bool stale;		/* the list to fill again */
	Bool closing;		/* closed when the program is idle (the focus left it) */
	/* Go to File: the documents matching the query, the best first */
	struct doc *doc[SHOWN];
	int ndoc;
	char root[PATH_MAX_];	/* the project's, its documents shown from it */
} f;

static void layout(void);
static void closeSoon(void);

/* ------------------------------------------------------------------ */
/* The results                                                        */
/* ------------------------------------------------------------------ */

/* the documents' part: still open (one may have been closed since) */
static Bool docOpen(const struct doc *d)
{
	int i;

	for (i = 0; i < ndocs; i++)
		if (doc_nth(i) == d)
			return True;
	return False;
}

/* a document's path as shown and matched: from the project's root when
 * it is in it, else whole; an untitled one, its name */
static const char *docShown(const struct doc *d)
{
	size_t n = strlen(f.root);

	if (d->path == NULL)
		return d->name;
	if (n > 0 && fs_within(d->path, f.root)) {
		const char *s = d->path + n;

		while (issep(*s))
			s++;
		return s;
	}
	return d->path;
}

/* the documents matching the query: the best first, else in their order
 * (the active one, then the one before it...) */
static void matchDocs(const char *query)
{
	int score[SHOWN], i, j, sc, all = !fz_set(query);
	struct doc *d;

	f.ndoc = 0;
	for (i = 0; i < ndocs && f.ndoc < SHOWN; i++) {
		const char *s;

		d = doc_nth(i);
		s = docShown(d);
		sc = all ? 0 : fz_score(s, (int)strlen(s));
		if (sc < 0)
			continue;
		for (j = f.ndoc; j > 0 && score[j - 1] < sc; j--) {
			score[j] = score[j - 1];
			f.doc[j] = f.doc[j - 1];
		}
		score[j] = sc;
		f.doc[j] = d;
		f.ndoc++;
	}
}

static int resultCount(void)
{
	return f.mode == FINDER_DOCS ? f.ndoc : finder_count();
}

static void showPreview(void)
{
	char path[PATH_MAX_];
	int row = WMGetListSelectedItemRow(f.list);
	const struct result *r;

	if (f.preview == NULL)
		return;
	if (row < 0 || row >= finder_count()) {
		PVShow(f.preview, NULL, 0, False);
		return;
	}
	r = finder_result(row);
	finder_path(r->file, path, sizeof(path));
	PVShow(f.preview, path, r->line, True);
}

/* a result: its icon, its name (and line), the folder it is in, dimmer */
static void drawRow(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	const struct result *r;
	const char *rel, *name;
	WMColor *ink = WMListItemTextColor(scr, state);
	WMColor *dim = WMListItemTextColor(scr, state & WLDSSelected ? state : state | WLDSDisabled);
	WMPixmap *icon;
	char shown[PATH_MAX_ + 24];
	int h = (int)rect->size.height, fh = (int)WMFontHeight(f.font), y = rect->pos.y + (h - fh) / 2;
	int x = rect->pos.x + PAD, len;

	(void)l;
	(void)text;
	if (index < 0 || index >= resultCount())
		return;
	if (f.mode == FINDER_DOCS) {
		if (!docOpen(f.doc[index]))
			return;
		r = NULL;
		rel = docShown(f.doc[index]);
	} else {
		r = finder_result(index);
		rel = walk_path(r->file);
	}
	name = path_last(rel);
	if ((icon = icons_pixmap(name, 0, 0, ICON)) != NULL)
		WMPaintPixmap(p, icon, x, rect->pos.y + (h - ICON) / 2);
	x += ICON + PAD;
	if (f.mode == FINDER_TEXT)
		snprintf(shown, sizeof shown, "%s:%ld", name, (long)r->line + 1);
	else
		snprintf(shown, sizeof shown, "%s", name);
	WMPaintString(p, f.font, ink, x, y, shown, (int)strlen(shown));
	x += WMWidthOfString(f.font, shown, (int)strlen(shown)) + 2 * PAD;
	len = (int)(name - rel);
	while (len > 0 && (rel[len - 1] == '/' || rel[len - 1] == '\\'))
		len--;
	if (len > 0)
		WMPaintString(p, f.font, dim, x, y, rel, len);
}

static void fillList(void)
{
	char text[96];
	int n = resultCount(), i, keep = WMGetListSelectedItemRow(f.list);

	if (n > SHOWN)
		n = SHOWN;
	WMClearList(f.list);
	for (i = 0; i < n; i++)	/* typed to: its name */
		WMAddListItem(f.list, path_last(f.mode == FINDER_DOCS ? docShown(f.doc[i]) :
						walk_path(finder_result(i)->file)));
	if (f.mode == FINDER_DOCS)	/* the best */
		keep = 0;
	if (n > 0)
		WMSelectListItem(f.list, keep >= 0 && keep < n ? keep : 0);
	f.listed = n;
	f.stale = False;
	if (f.mode == FINDER_DOCS)
		snprintf(text, sizeof(text), _("%d of %d files"), f.ndoc, ndocs);
	else if (finder_bad())
		snprintf(text, sizeof text, "%s", finder_bad());
	else if (f.mode == FINDER_FILES)
		snprintf(text, sizeof(text), _("%d of %d files"), finder_count(), walk_count());
	else
		snprintf(text, sizeof(text), _("%d lines"), finder_count());
	WMSetLabelText(f.count, text);
	layout();	/* as tall as its results, the count as wide as it says */
	showPreview();
}

static int keyWaits(void)
{
	return WMScreenPending(scr);
}

static void closePanel(void);

void finder_idle(void)
{
	int had = finder_count();

	if (f.closing) {
		closePanel();
		return;
	}
	if (f.frame == NULL)
		return;
	if (f.mode == FINDER_DOCS) {
		if (f.stale)
			fillList();
		return;
	}
	if (finder_mode() == FINDER_NONE)
		return;
	if (finder_busy())
		finder_work(keyWaits);
	if (f.stale || finder_count() != had || (f.listed < SHOWN && finder_count() != f.listed))
		fillList();
}

/* ------------------------------------------------------------------ */
/* Docked at the top                                                  */
/* ------------------------------------------------------------------ */

/*
 * Over the editor, under the menu bar, in the middle of the window: as
 * wide as 3/5 of it (more on a narrow one), the rows it has up to ROWS.
 */
static void layout(void)
{
	int ww = (int)WMWidgetWidth(win), wh = (int)WMWidgetHeight(win);
	int top = (int)WMWidgetHeight(menus_bar()) + PAD;
	int w = ww * 3 / 5, fieldH = (int)WMWidgetHeight(f.query), rowH = WMGetListItemHeight(f.list);
	int rows = f.listed < 1 ? 1 : f.listed > ROWS ? ROWS : f.listed;
	int countW, listH = rows * rowH + 4, previewH = 0, ch = 0, cw, h, y;
	char *text = WMGetLabelText(f.count);

	if (w < 520)
		w = 520;
	if (w > 900)
		w = 900;
	if (w > ww - 2 * PAD)
		w = ww - 2 * PAD;
	countW = text && *text ? WMWidthOfString(f.font, text, (int)strlen(text)) + 2 * PAD : 0;
	if (countW > w / 2)
		countW = w / 2;
	if (f.preview) {
		EVCellSize(editor, &cw, &ch);
		previewH = PREVIEW_LINES * ch;
	}
	h = PAD + fieldH + PAD + listH + (f.preview ? PAD + previewH : 0) + PAD;
	if (h > wh - top - PAD) {	/* a low window: fewer rows */
		listH -= h - (wh - top - PAD);
		if (listH < rowH + 4)
			listH = rowH + 4;
		h = PAD + fieldH + PAD + listH + (f.preview ? PAD + previewH : 0) + PAD;
	}
	WMMoveWidget(f.frame, (ww - w) / 2, top);
	WMResizeWidget(f.frame, (unsigned)w, (unsigned)h);
	WMMoveWidget(f.query, PAD, PAD);
	WMResizeWidget(f.query, (unsigned)(w - 2 * PAD - countW), (unsigned)fieldH);
	WMMoveWidget(f.count, w - PAD - countW, PAD);
	WMResizeWidget(f.count, (unsigned)(countW > 0 ? countW : 1), (unsigned)fieldH);
	y = PAD + fieldH + PAD;
	WMMoveWidget(f.list, PAD, y);
	WMResizeWidget(f.list, (unsigned)(w - 2 * PAD), (unsigned)listH);
	if (f.preview) {
		y += listH + PAD;
		WMMoveWidget(f.preview, PAD, y);
		WMResizeWidget(f.preview, (unsigned)(w - 2 * PAD), (unsigned)previewH);
	}
	WMRaiseWidget(f.frame);
}

static void windowResized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (f.frame)
		layout();
}

static Bool isOurs(WMView *v)
{
	WMView *mine = f.frame ? WMWidgetView(f.frame) : NULL;

	for (; v && mine; v = WMGetViewParent(v))
		if (v == mine)
			return True;
	return False;
}

/* the focus left it (a click in the text, the side bar): closed, once
 * the event that moved the focus is done */
static void focusChanged(void *self, WMNotification *notif)
{
	(void)self;
	if (f.frame == NULL || f.closing || WMGetNotificationObject(notif) != WMWidgetView(win))
		return;
	if (!isOurs(WMGetFocusedView(win)))
		closeSoon();
}

static void closePanel(void)
{
	Bool hadFocus;

	if (f.frame == NULL)
		return;
	hadFocus = isOurs(WMGetFocusedView(win));
	finder_stop();
	WMRemoveNotificationObserver(&f);
	WMDestroyWidget(f.frame);
	memset(&f, 0, sizeof(f));
	preview_forget();
	if (hadFocus)
		WMSetFocusToView(EVView(editor));
}

/* hidden now, destroyed when the program is idle: not from within the
 * handlers of its own widgets (Enter, Escape, a double click) */
static void closeSoon(void)
{
	if (f.frame == NULL || f.closing)
		return;
	f.closing = True;
	if (isOurs(WMGetFocusedView(win)))
		WMSetFocusToView(EVView(editor));
	WMUnmapWidget(f.frame);
	app_work();
}

static void openSelected(void)
{
	int row = WMGetListSelectedItemRow(f.list);

	if (row < 0 || f.closing)
		return;
	if (f.mode == FINDER_DOCS) {
		if (row < f.ndoc && docOpen(f.doc[row]))
			doc_activate(f.doc[row]);
	} else
		finder_open_result(row);	/* an error is said */
	closeSoon();
	WMSetFocusToView(EVView(editor));
	app_update();
}

static void queryChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	char *text = WMGetTextFieldText(f.query);

	(void)self;
	(void)notif;
	if (f.mode == FINDER_DOCS)
		matchDocs(text ? text : "");
	else
		finder_query(text ? text : "");
	free(text);
	f.stale = True;
	app_work();
}

static void queryEnded(WMTextFieldDelegate *self, WMNotification *notif)
{
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	(void)self;
	if (movement == WMReturnTextMovement)
		openSelected();
	else if (movement == WMEscapeTextMovement)
		closeSoon();
}

static WMTextFieldDelegate delegate = { NULL, NULL, queryChanged, queryEnded, NULL, NULL };

/* Up, Down, Page Up and Page Down in the query: through the results */
static void queryKey(WMEvent *e, void *data)
{
	int row = WMGetListSelectedItemRow(f.list), page = ROWS - 1, top;

	(void)data;
	if (e->type != KeyPress || f.listed == 0)
		return;
	switch (e->keysym) {
	case WK_Up:
		row--;
		break;
	case WK_Down:
		row++;
		break;
	case WK_Page_Up:
		row -= page;
		break;
	case WK_Page_Down:
		row += page;
		break;
	default:
		return;
	}
	row = row < 0 ? 0 : row >= f.listed ? f.listed - 1 : row;
	WMSelectListItem(f.list, row);
	top = WMGetListPosition(f.list);
	if (row < top)
		WMSetListPosition(f.list, row);
	else if (row >= top + ROWS)
		WMSetListPosition(f.list, row - ROWS + 1);
	showPreview();
}

/* a click on a result opens it (in a search of the text it shows it: a
 * double click opens it) */
static void listClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (f.preview)
		showPreview();
	else
		openSelected();
}

static void listDouble(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	openSelected();
}

void finder_show(int mode)
{
	struct palette pal;
	int fh;

	if (f.frame && !f.closing && f.mode == mode) {	/* asked again: closed, as a switch */
		closeSoon();
		return;
	}
	closePanel();
	f.mode = mode;
	f.font = WMDefaultSystemFont(scr);
	fh = (int)WMFontHeight(f.font);
	f.frame = WMCreateFrame(win);
	WMSetFrameRelief(f.frame, WRRaised);
	f.query = WMCreateTextField(f.frame);
	WMSetTextFieldPlaceholder(f.query, mode == FINDER_FILES ? _("Search files by name") :
				  mode == FINDER_DOCS ? _("Search the open files by name") :
				  _("Search the text of the project (a regular expression)"));
	WMSetTextFieldDelegate(f.query, &delegate);
	WMCreateEventHandler(WMWidgetView(f.query), KeyPressMask, queryKey, NULL);
	f.count = WMCreateLabel(f.frame);
	WMSetLabelTextAlignment(f.count, WARight);
	WMSetLabelTextColor(f.count, WMSecondaryTextColor(scr));
	f.list = WMCreateList(f.frame);
	WMSetListFlat(f.list, True);
	WMSetListUserDrawProc(f.list, drawRow);
	WMSetListUserDrawItemHeight(f.list, (unsigned short)((fh > ICON ? fh : ICON) + 6));
	WMSetListAction(f.list, listClicked, NULL);
	WMSetListDoubleAction(f.list, listDouble, NULL);
	if (mode == FINDER_TEXT) {
		f.preview = PVCreate(f.frame);
		PVSetFont(f.preview, EVFont(editor));
		app_palette(&pal);
		PVSetPalette(f.preview, &pal);
	}
	layout();
	WMRealizeWidget(f.frame);
	WMMapSubwidgets(f.frame);
	WMMapWidget(f.frame);
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);	/* resized, zoomed: laid out again */
	WMAddNotificationObserver(windowResized, &f, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMAddNotificationObserver(focusChanged, &f, WMViewFocusDidChangeNotification, NULL);
	WMSetFocusToWidget(f.query);
	if (mode == FINDER_DOCS) {
		project_root(f.root, sizeof f.root);
		matchDocs("");
		fillList();
		if (f.listed > 1)	/* the one before the active */
			WMSelectListItem(f.list, 1);
	} else {
		finder_start(mode);
		finder_query("");
		f.stale = True;
	}
	app_work();
}

Bool finder_shown(void)
{
	return f.frame != NULL && !f.closing;
}

/* for the tests: the quick open's parts (NULL: not shown) */
WMFrame *finder_frame(void)
{
	return f.frame;
}

WMTextField *finder_query_field(void)
{
	return f.query;
}

WMList *finder_list(void)
{
	return f.list;
}

WMLabel *finder_count_label(void)
{
	return f.count;
}
