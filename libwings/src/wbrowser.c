/*
 * wbrowser.c -- WMBrowser: NeXT style column browser
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#define DEFAULT_WIDTH 305
#define DEFAULT_HEIGHT 200
#define TITLE_HEIGHT 20
#define COLUMN_SPACING 4
#define TITLE_SPACING 2
#define SCROLLER_WIDTH 20
#define OVERLAY_WIDTH 14	/* the scrollers over the content, as those of lists and scroll views */
#define TITLE_PAD 6	/* a column's title: its line of text and this much */
#define COLUMN_MIN 10	/* a column: at least this, both ways */
#define CELL_INSET 4	/* a title's, a row's text: clear of the edges by this */

typedef struct W_Browser {
	W_Class widgetClass;
	W_View *view;

	WMList **columns;
	char **titles;
	int columnCount;	/* allocated */
	int usedColumnCount;
	int maxVisibleColumns;
	int firstVisibleColumn;
	int selectedColumn;
	WMSize columnSize;
	char *pathSeparator;
	WMScroller *scroller;
	WMAction *action;
	void *clientData;
	WMAction *doubleAction;
	void *doubleClientData;
	WMBrowserDelegate *delegate;
	WMListItem *lastItem;
	int lastSelCount;
	WMFont *titleFont;	/* NULL: the system's bold font */
	struct {
		unsigned int isTitled:1;
		unsigned int allowMultipleSelection:1;
		unsigned int allowEmptySelection:1;
		unsigned int hasScroller:1;
		unsigned int overlay:1;	/* its scroller over the columns (ScrollerVisibility automatic), as the columns' */
		unsigned int loadingColumn:1;
	} flags;
} Browser;

static void scrollToColumn(Browser *bPtr, int column, Bool updateScroller);
static void removeColumn(Browser *bPtr, int column);

static WMFont *titleFont(Browser *bPtr)
{
	return bPtr->titleFont ? bPtr->titleFont : bPtr->view->screen->boldFont;
}

static int titleHeight(Browser *bPtr)
{
	return WMAX(TITLE_HEIGHT, (int)WMFontHeight(titleFont(bPtr)) + TITLE_PAD);
}

static int listY(Browser *bPtr)
{
	return bPtr->flags.isTitled ? titleHeight(bPtr) + TITLE_SPACING : 0;
}

static void computeColumnSize(Browser *bPtr)
{
	int w = (int)bPtr->view->size.width, h = (int)bPtr->view->size.height;

	bPtr->columnSize.width = (unsigned)WMAX(COLUMN_MIN, (w - (bPtr->maxVisibleColumns - 1) * COLUMN_SPACING) /
					       bPtr->maxVisibleColumns);
	h -= listY(bPtr);
	if (bPtr->flags.hasScroller && !bPtr->flags.overlay)
		h -= SCROLLER_WIDTH + COLUMN_SPACING;
	bPtr->columnSize.height = (unsigned)WMAX(COLUMN_MIN, h);
}

/* the title of a column, shortened with "..." when it does not fit */
static uint32_t mixPixel(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	int shift;

	for (shift = 0; shift < 32; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

/*
 * WINGs' white on dark gray; on a theme, whose edges are no white and dark
 * gray, the palette's text on the face of the buttons a shade toward it.
 */
static void drawTitle(Browser *bPtr, WMPainter *p, int column)
{
	WMScreen *scr = bPtr->view->screen;
	WMFont *font = titleFont(bPtr);
	int x = (column - bPtr->firstVisibleColumn) * ((int)bPtr->columnSize.width + COLUMN_SPACING);
	int widthC = (int)bPtr->columnSize.width - 2 * CELL_INSET, th = titleHeight(bPtr);
	const char *title = column < bPtr->usedColumnCount ? bPtr->titles[column] : NULL;
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray);

	if (themed)
		W_PaintBlendRect(p, x, 0, bPtr->columnSize.width, (unsigned)th,
				 mixPixel(W_ColorToPixel(scr->control), W_ColorToPixel(scr->text), 0.14));
	else
		WMPaintFillRect(p, scr->darkGray, x, 0, bPtr->columnSize.width, (unsigned)th);
	W_PaintBezel(p, bPtr->view, W_BezelField, x, 0, bPtr->columnSize.width, (unsigned)th, WRSunken);
	if (title) {
		char *buf = wstrdup(title);
		int len = (int)strlen(buf);

		if (WMWidthOfString(font, buf, len) > widthC) {
			int dots = WMWidthOfString(font, "...", 3);

			while (len > 0 && WMWidthOfString(font, buf, len) + dots > widthC)
				len -= wutf8_prev(buf, (size_t)len);
			buf[len] = 0;
			buf = wstrappend(buf, "...");
			len = (int)strlen(buf);
		}
		WMPaintText(p, font, themed ? scr->text : scr->white, x, (th - (int)WMFontHeight(font)) / 2,
			    (int)bPtr->columnSize.width, WACenter, False, buf, len);
		wfree(buf);
	}
}

static void paintBrowser(WMView *view, WMPainter *p, void *data)
{
	Browser *bPtr = data;
	int i;

	if (bPtr->flags.isTitled)
		for (i = 0; i < bPtr->maxVisibleColumns; i++)
			drawTitle(bPtr, p, i + bPtr->firstVisibleColumn);
	if (bPtr->flags.hasScroller && !bPtr->flags.overlay)
		W_PaintBezel(p, view, W_BezelCard, 0, (int)view->size.height - SCROLLER_WIDTH - 2, view->size.width,
			      SCROLLER_WIDTH + 2, WRSunken);
}

/* rows: text and the branch arrow, as in the WINGs browser */
static void paintItem(WMList *lPtr, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(lPtr);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	int width = w - 2 * CELL_INSET;

	(void)index;
	if (state & WLDSIsBranch) {
		width -= W_BRANCH_ARROW_SIZE + CELL_INSET + W_ListLineRoom(lPtr);
		W_PaintBranchArrow(p, W_ListItemTextColor(scr, state & ~WLDSDisabled),
				   x + w - W_BRANCH_ARROW_SIZE - CELL_INSET - W_ListLineRoom(lPtr), y + (h - W_BRANCH_ARROW_SIZE) / 2);
	}
	if (text) {
		WMPainterPushClip(p, x + CELL_INSET, y, (unsigned)WMAX(1, width), (unsigned)h);
		WMPaintString(p, scr->normalFont, W_ListItemTextColor(scr, state),
			      x + CELL_INSET, y + (h - (int)WMFontHeight(scr->normalFont)) / 2, text, -1);
		WMPainterPopClip(p);
	}
	if (state & WLDSFocused)
		W_PaintFocusRect(p, x, y, (unsigned)w, (unsigned)h);
}

static void loadColumn(Browser *bPtr, int column)
{
	if (bPtr->delegate == NULL || bPtr->delegate->createRowsForColumn == NULL)
		return;
	bPtr->flags.loadingColumn = 1;
	bPtr->delegate->createRowsForColumn(bPtr->delegate, bPtr, column, bPtr->columns[column]);
	bPtr->flags.loadingColumn = 0;
	if (bPtr->delegate->titleOfColumn) {
		char *title = bPtr->delegate->titleOfColumn(bPtr->delegate, bPtr, column);

		wfree(bPtr->titles[column]);
		bPtr->titles[column] = title ? wstrdup(title) : NULL;
	}
	W_InvalidateView(bPtr->view);
}

static int columnOfList(Browser *bPtr, WMList *lPtr)
{
	int i;

	for (i = 0; i < bPtr->columnCount; i++)
		if (bPtr->columns[i] == lPtr)
			return i;
	return -1;
}

static void openSelection(Browser *bPtr, int column)
{
	WMList *lPtr = bPtr->columns[column];
	WMListItem *item = WMGetListSelectedItem(lPtr);
	int selNo = WMGetArrayItemCount(WMGetListSelectedItems(lPtr)), first;

	bPtr->selectedColumn = selNo > 0 ? column : column - 1;
	removeColumn(bPtr, column + 1);
	if (item && item->isBranch && selNo == 1)
		WMAddBrowserColumn(bPtr);
	first = bPtr->usedColumnCount < bPtr->maxVisibleColumns ? 0 :
		bPtr->usedColumnCount - bPtr->maxVisibleColumns;
	scrollToColumn(bPtr, first, True);
	if (item && item->isBranch && selNo == 1)
		loadColumn(bPtr, bPtr->usedColumnCount - 1);
}

static void listCallback(WMWidget *self, void *clientData)
{
	Browser *bPtr = clientData;
	WMList *lPtr = self;
	int column = columnOfList(bPtr, lPtr);
	WMListItem *item = WMGetListSelectedItem(lPtr);
	int selNo = WMGetArrayItemCount(WMGetListSelectedItems(lPtr));

	if (column < 0)
		return;
	if (bPtr->lastItem != item || bPtr->lastSelCount != selNo || column != bPtr->selectedColumn)
		openSelection(bPtr, column);
	bPtr->lastItem = item;
	bPtr->lastSelCount = selNo;
	if (bPtr->action)
		bPtr->action(bPtr, bPtr->clientData);
}

static void listDoubleCallback(WMWidget *self, void *clientData)
{
	Browser *bPtr = clientData;

	(void)self;
	if (bPtr->doubleAction)
		bPtr->doubleAction(bPtr, bPtr->doubleClientData);
}

static void scrollToColumn(Browser *bPtr, int column, Bool updateScroller)
{
	int i, x = 0, notify = column != bPtr->firstVisibleColumn;

	if (column < 0)
		column = 0;
	if (notify && bPtr->delegate && bPtr->delegate->willScroll)
		bPtr->delegate->willScroll(bPtr->delegate, bPtr);
	bPtr->firstVisibleColumn = column;
	for (i = 0; i < bPtr->columnCount; i++) {
		WMList *l = bPtr->columns[i];

		if (i >= column && i < column + bPtr->maxVisibleColumns) {
			WMMoveWidget(l, x, listY(bPtr));
			if (i < bPtr->usedColumnCount)
				WMMapWidget(l);
			else
				WMUnmapWidget(l);
			x += (int)bPtr->columnSize.width + COLUMN_SPACING;
		} else {
			WMUnmapWidget(l);
		}
	}
	if (bPtr->scroller && bPtr->flags.overlay) {
		/* nothing to scroll to: the rows under it take the pointer */
		if (bPtr->flags.hasScroller && bPtr->usedColumnCount > bPtr->maxVisibleColumns)
			WMMapWidget(bPtr->scroller);
		else
			WMUnmapWidget(bPtr->scroller);
	}
	if (updateScroller && bPtr->scroller) {
		if (bPtr->usedColumnCount > bPtr->maxVisibleColumns)
			WMSetScrollerParameters(bPtr->scroller,
						(float)bPtr->firstVisibleColumn /
						(float)(bPtr->usedColumnCount - bPtr->maxVisibleColumns),
						(float)bPtr->maxVisibleColumns / (float)bPtr->usedColumnCount);
		else
			WMSetScrollerParameters(bPtr->scroller, 0, 1);
	}
	if (notify && bPtr->scroller)
		WMFlashScroller(bPtr->scroller);
	W_InvalidateView(bPtr->view);
	if (notify && bPtr->delegate && bPtr->delegate->didScroll)
		bPtr->delegate->didScroll(bPtr->delegate, bPtr);
}

void WMScrollBrowserToColumn(WMBrowser *bPtr, int column, Bool updateScroller)
{
	scrollToColumn(bPtr, column, updateScroller);
}

static void scrollCallback(WMWidget *scroller, void *self)
{
	Browser *bPtr = self;
	int newFirst = bPtr->firstVisibleColumn;
	int max = WMAX(0, bPtr->usedColumnCount - bPtr->maxVisibleColumns);

	switch (WMGetScrollerHitPart(scroller)) {
	case WSDecrementLine:
	case WSDecrementWheel:
		newFirst--;
		break;
	case WSIncrementLine:
	case WSIncrementWheel:
		newFirst++;
		break;
	case WSDecrementPage:
		newFirst -= bPtr->maxVisibleColumns;
		break;
	case WSIncrementPage:
		newFirst += bPtr->maxVisibleColumns;
		break;
	case WSKnob:
		newFirst = (int)(WMGetScrollerValue(scroller) * (float)max + 0.5f);
		break;
	default:
		return;
	}
	newFirst = W_CLAMP(newFirst, 0, max);
	if (newFirst != bPtr->firstVisibleColumn)
		scrollToColumn(bPtr, newFirst, WMGetScrollerHitPart(scroller) != WSKnob);
}

static void removeColumn(Browser *bPtr, int column)
{
	int i;

	if (column >= bPtr->usedColumnCount)
		return;
	for (i = column; i < bPtr->usedColumnCount; i++) {
		WMClearList(bPtr->columns[i]);
		wfree(bPtr->titles[i]);
		bPtr->titles[i] = NULL;
		WMUnmapWidget(bPtr->columns[i]);
	}
	bPtr->usedColumnCount = column;
	if (bPtr->selectedColumn >= column)
		bPtr->selectedColumn = column - 1;
	W_InvalidateView(bPtr->view);
}

static void layout(Browser *bPtr)
{
	int i;

	computeColumnSize(bPtr);
	for (i = 0; i < bPtr->columnCount; i++)
		WMResizeWidget(bPtr->columns[i], bPtr->columnSize.width, bPtr->columnSize.height);
	if (bPtr->scroller && bPtr->flags.overlay) {
		/* over the columns, at their bottom */
		WMMoveWidget(bPtr->scroller, 0, (int)bPtr->view->size.height - OVERLAY_WIDTH);
		WMResizeWidget(bPtr->scroller, bPtr->view->size.width, OVERLAY_WIDTH);
		W_RaiseView(WMWidgetView(bPtr->scroller));
	} else if (bPtr->scroller) {
		WMMoveWidget(bPtr->scroller, 1, (int)bPtr->view->size.height - SCROLLER_WIDTH - 1);
		WMResizeWidget(bPtr->scroller, bPtr->view->size.width - 2, SCROLLER_WIDTH);
	}
	scrollToColumn(bPtr, bPtr->firstVisibleColumn, True);
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	layout(view->self);
}

static W_ViewDelegate browserDelegate = { NULL, NULL, didResize, NULL, NULL };

static void handleEvents(WMEvent *event, void *data)
{
	Browser *bPtr = data;

	if (event->type == DestroyNotify) {
		int i;

		WMRemoveNotificationObserver(bPtr);
		for (i = 0; i < bPtr->columnCount; i++)
			wfree(bPtr->titles[i]);
		wfree(bPtr->titles);
		wfree(bPtr->columns);
		wfree(bPtr->pathSeparator);
		if (bPtr->titleFont)
			WMReleaseFont(bPtr->titleFont);
		wfree(bPtr);
	}
}

/* the wheel turned sideways over the columns, wherever on them: a column each notch */
static void handleWheel(WMEvent *event, void *data)
{
	Browser *bPtr = data;
	int max = WMAX(0, bPtr->usedColumnCount - bPtr->maxVisibleColumns), first;

	if (event->type != ButtonPress || (event->button != Button6 && event->button != Button7))
		return;
	first = W_CLAMP(bPtr->firstVisibleColumn + (event->button == Button6 ? -1 : 1), 0, max);
	if (first != bPtr->firstVisibleColumn)
		scrollToColumn(bPtr, first, True);
}

static void relayKeys(WMEvent *event, void *data)
{
	Browser *bPtr = data;
	int column = bPtr->selectedColumn;

	/* Left/Right move between columns */
	if (event->type != KeyPress)
		return;
	if (event->keysym == WK_Left && column > 0) {
		WMSetFocusToWidget(bPtr->columns[column - 1]);
		openSelection(bPtr, column - 1);
	} else if (event->keysym == WK_Right && column + 1 < bPtr->usedColumnCount) {
		WMList *next = bPtr->columns[column + 1];

		WMSetFocusToWidget(next);
		if (WMGetListNumberOfRows(next) > 0 && WMGetListSelectedItemRow(next) < 0) {
			WMSelectListItem(next, 0);
			listCallback(next, bPtr);
		}
	} else {
		WMRelayToNextResponder(bPtr->view, event);
	}
}

static void followSystemScroller(Browser *bPtr);
static void scrollersChanged(void *observer, WMNotification *n);

WMBrowser *WMCreateBrowser(WMWidget *parent)
{
	Browser *bPtr = wmalloc(sizeof(Browser));
	int i;

	bPtr->widgetClass = WC_Browser;
	bPtr->view = W_CreateView(W_VIEW(parent));
	bPtr->view->self = bPtr;
	bPtr->view->delegate = &browserDelegate;
	bPtr->flags.isTitled = 1;
	bPtr->flags.hasScroller = 1;
	bPtr->maxVisibleColumns = 2;
	bPtr->pathSeparator = wstrdup("/");
	bPtr->selectedColumn = -1;
	bPtr->view->size.width = DEFAULT_WIDTH;
	bPtr->view->size.height = DEFAULT_HEIGHT;

	WMSetViewPaintProc(bPtr->view, paintBrowser, bPtr);
	WMCreateEventHandler(bPtr->view, StructureNotifyMask, handleEvents, bPtr);
	WMCreateEventHandler(bPtr->view, KeyPressMask, relayKeys, bPtr);
	WMCreateEventHandler(bPtr->view, ButtonPressMask, handleWheel, bPtr);
	bPtr->view->flags.handlesWheel = bPtr->view->flags.wheelSideways = 1;

	computeColumnSize(bPtr);
	bPtr->scroller = WMCreateScroller(bPtr);
	WMSetScrollerAction(bPtr->scroller, scrollCallback, bPtr);
	WMSetScrollerArrowsPosition(bPtr->scroller, WSAMinEnd);
	WMMapWidget(bPtr->scroller);

	for (i = 0; i < bPtr->maxVisibleColumns; i++)
		WMAddBrowserColumn(bPtr);
	bPtr->usedColumnCount = 0;
	followSystemScroller(bPtr);
	WMAddNotificationObserver(scrollersChanged, bPtr, WMScrollerDefaultsDidChangeNotification, bPtr->view->screen);
	return bPtr;
}

int WMAddBrowserColumn(WMBrowser *bPtr)
{
	WMList *list;
	int index;

	if (bPtr->usedColumnCount < bPtr->columnCount)
		return bPtr->usedColumnCount++;

	index = bPtr->columnCount++;
	bPtr->usedColumnCount++;
	bPtr->columns = wrealloc(bPtr->columns, sizeof(WMList *) * (size_t)bPtr->columnCount);
	bPtr->titles = wrealloc(bPtr->titles, sizeof(char *) * (size_t)bPtr->columnCount);
	bPtr->titles[index] = NULL;
	list = WMCreateList(bPtr);
	WMSetListAllowMultipleSelection(list, bPtr->flags.allowMultipleSelection);
	WMSetListAllowEmptySelection(list, bPtr->flags.allowEmptySelection);
	WMSetListAction(list, listCallback, bPtr);
	WMSetListDoubleAction(list, listDoubleCallback, bPtr);
	WMSetListUserDrawProc(list, paintItem);
	WMResizeWidget(list, bPtr->columnSize.width, bPtr->columnSize.height);
	WMSetViewNextResponder(WMWidgetView(list), bPtr->view);
	bPtr->columns[index] = list;
	if (bPtr->flags.overlay)
		W_RaiseView(WMWidgetView(bPtr->scroller));	/* over the new column too */
	return index;
}

void WMLoadBrowserColumnZero(WMBrowser *bPtr)
{
	removeColumn(bPtr, 0);
	WMAddBrowserColumn(bPtr);
	loadColumn(bPtr, 0);
	bPtr->lastItem = NULL;
	bPtr->lastSelCount = 0;
	scrollToColumn(bPtr, 0, True);
}

void WMRemoveBrowserItem(WMBrowser *bPtr, int column, int row)
{
	WMList *list;

	if (column < 0 || column >= bPtr->usedColumnCount)
		return;
	list = bPtr->columns[column];
	if (row < 0 || row >= WMGetListNumberOfRows(list))
		return;
	if (WMGetListSelectedItemRow(list) == row)
		removeColumn(bPtr, column + 1);
	WMRemoveListItem(list, row);
}

void WMSetBrowserMaxVisibleColumns(WMBrowser *bPtr, int columns)
{
	if (columns < 1)
		columns = 1;
	while (bPtr->columnCount < columns) {
		int used = bPtr->usedColumnCount;

		bPtr->usedColumnCount = bPtr->columnCount;
		WMAddBrowserColumn(bPtr);
		bPtr->usedColumnCount = used;
	}
	bPtr->maxVisibleColumns = columns;
	/* the deepest column stays in sight; no empty columns past it when it fits */
	if (bPtr->firstVisibleColumn > WMAX(0, bPtr->usedColumnCount - columns) ||
	    bPtr->usedColumnCount > bPtr->firstVisibleColumn + columns)
		bPtr->firstVisibleColumn = WMAX(0, bPtr->usedColumnCount - columns);
	layout(bPtr);
}

int WMGetBrowserMaxVisibleColumns(WMBrowser *bPtr)
{
	return bPtr->maxVisibleColumns;
}

void WMSetBrowserColumnTitle(WMBrowser *bPtr, int column, const char *title)
{
	if (column < 0 || column >= bPtr->columnCount)
		return;
	wfree(bPtr->titles[column]);
	bPtr->titles[column] = title ? wstrdup(title) : NULL;
	W_InvalidateView(bPtr->view);
}

WMListItem *WMInsertBrowserItem(WMBrowser *bPtr, int column, int row, const char *text,
				Bool isBranch)
{
	WMListItem *item;

	if (column < 0 || column >= bPtr->usedColumnCount)
		return NULL;
	item = WMInsertListItem(bPtr->columns[column], row, text);
	item->isBranch = isBranch ? 1 : 0;
	return item;
}

void WMSortBrowserColumn(WMBrowser *bPtr, int column)
{
	if (column >= 0 && column < bPtr->usedColumnCount)
		WMSortListItems(bPtr->columns[column]);
}

void WMSortBrowserColumnWithComparer(WMBrowser *bPtr, int column, WMCompareDataProc *func)
{
	if (column >= 0 && column < bPtr->usedColumnCount)
		WMSortListItemsWithComparer(bPtr->columns[column], func);
}

char *WMGetBrowserPathToColumn(WMBrowser *bPtr, int column)
{
	char *path = wstrdup("");
	int i;

	if (column >= bPtr->usedColumnCount)
		column = bPtr->usedColumnCount - 1;
	for (i = 0; i <= column; i++) {
		WMListItem *item = WMGetListSelectedItem(bPtr->columns[i]);

		if (item == NULL)
			break;
		path = wstrappend(path, bPtr->pathSeparator);
		path = wstrappend(path, item->text);
	}
	if (*path == 0 && column < 0) {
		wfree(path);
		return wstrdup(bPtr->pathSeparator);
	}
	return path;
}

char *WMGetBrowserPath(WMBrowser *bPtr)
{
	return WMGetBrowserPathToColumn(bPtr, bPtr->usedColumnCount - 1);
}

WMArray *WMGetBrowserPaths(WMBrowser *bPtr)
{
	WMArray *paths = WMCreateArrayWithDestructor(4, wfree);
	int column = bPtr->selectedColumn;
	WMArray *selected;
	WMListItem *item;
	WMArrayIterator iter;
	char *prefix;

	if (column < 0) {
		WMAddToArray(paths, wstrdup(bPtr->pathSeparator));
		return paths;
	}
	prefix = WMGetBrowserPathToColumn(bPtr, column - 1);
	if (column == 0) {
		wfree(prefix);
		prefix = wstrdup("");
	}
	selected = WMGetListSelectedItems(bPtr->columns[column]);
	WM_ITERATE_ARRAY(selected, item, iter) {
		char *p = wstrconcat(prefix, bPtr->pathSeparator);

		p = wstrappend(p, item->text);
		WMAddToArray(paths, p);
	}
	wfree(prefix);
	return paths;
}

char *WMSetBrowserPath(WMBrowser *bPtr, char *path)
{
	char *copy, *tok, *rest;
	int column = 0;
	size_t seplen = strlen(bPtr->pathSeparator);

	WMLoadBrowserColumnZero(bPtr);
	if (path == NULL)
		return NULL;
	copy = wstrdup(path);
	rest = copy;
	while (*rest) {
		int row;
		char *end;

		while (strncmp(rest, bPtr->pathSeparator, seplen) == 0)
			rest += seplen;
		if (*rest == 0)
			break;
		end = strstr(rest, bPtr->pathSeparator);
		if (end)
			*end = 0;
		tok = rest;
		row = column < bPtr->usedColumnCount ?
			WMFindRowOfListItemWithTitle(bPtr->columns[column], tok) : -1;
		if (row < 0) {
			/* what could not be found */
			char *left;

			if (end)
				*end = bPtr->pathSeparator[0];
			left = path + (tok - copy);
			wfree(copy);
			return left;
		}
		WMSelectListItem(bPtr->columns[column], row);
		openSelection(bPtr, column);
		column++;
		rest = end ? end + seplen : tok + strlen(tok);
	}
	wfree(copy);
	return NULL;
}

void WMSetBrowserAction(WMBrowser *bPtr, WMAction *action, void *clientData)
{
	bPtr->action = action;
	bPtr->clientData = clientData;
}

void WMSetBrowserDoubleAction(WMBrowser *bPtr, WMAction *action, void *clientData)
{
	bPtr->doubleAction = action;
	bPtr->doubleClientData = clientData;
}

WMListItem *WMGetBrowserSelectedItemInColumn(WMBrowser *bPtr, int column)
{
	if (column < 0 || column >= bPtr->usedColumnCount)
		return NULL;
	return WMGetListSelectedItem(bPtr->columns[column]);
}

int WMGetBrowserFirstVisibleColumn(WMBrowser *bPtr)
{
	return bPtr->firstVisibleColumn;
}

int WMGetBrowserSelectedColumn(WMBrowser *bPtr)
{
	return bPtr->selectedColumn;
}

int WMGetBrowserSelectedRowInColumn(WMBrowser *bPtr, int column)
{
	if (column < 0 || column >= bPtr->usedColumnCount)
		return -1;
	return WMGetListSelectedItemRow(bPtr->columns[column]);
}

int WMGetBrowserNumberOfColumns(WMBrowser *bPtr)
{
	return bPtr->usedColumnCount;
}

WMList *WMGetBrowserListInColumn(WMBrowser *bPtr, int column)
{
	if (column < 0 || column >= bPtr->usedColumnCount)
		return NULL;
	return bPtr->columns[column];
}

void WMSetBrowserDelegate(WMBrowser *bPtr, WMBrowserDelegate *delegate)
{
	bPtr->delegate = delegate;
}

void WMSetBrowserAllowMultipleSelection(WMBrowser *bPtr, Bool flag)
{
	int i;

	bPtr->flags.allowMultipleSelection = flag ? 1 : 0;
	for (i = 0; i < bPtr->columnCount; i++)
		WMSetListAllowMultipleSelection(bPtr->columns[i], flag);
}

void WMSetBrowserAllowEmptySelection(WMBrowser *bPtr, Bool flag)
{
	int i;

	bPtr->flags.allowEmptySelection = flag ? 1 : 0;
	for (i = 0; i < bPtr->columnCount; i++)
		WMSetListAllowEmptySelection(bPtr->columns[i], flag);
}

Bool WMBrowserAllowsMultipleSelection(WMBrowser *bPtr)
{
	return bPtr->flags.allowMultipleSelection;
}

Bool WMBrowserAllowsEmptySelection(WMBrowser *bPtr)
{
	return bPtr->flags.allowEmptySelection;
}

void WMSetBrowserPathSeparator(WMBrowser *bPtr, const char *separator)
{
	wfree(bPtr->pathSeparator);
	bPtr->pathSeparator = wstrdup(separator && *separator ? separator : "/");
}

void WMSetBrowserTitled(WMBrowser *bPtr, Bool flag)
{
	bPtr->flags.isTitled = flag ? 1 : 0;
	layout(bPtr);
}

void WMSetBrowserTitleFont(WMBrowser *bPtr, WMFont *font)
{
	if (font)
		WMRetainFont(font);
	if (bPtr->titleFont)
		WMReleaseFont(bPtr->titleFont);
	bPtr->titleFont = font;
	layout(bPtr);
}

/* its scroller as the system shows them (ScrollerVisibility); the columns, lists, follow it by themselves */
static void followSystemScroller(Browser *bPtr)
{
	bPtr->flags.overlay = W_SCROLLERS_OVERLAY(bPtr->view->screen);
	W_SetScrollerShown(bPtr->scroller, bPtr->flags.overlay, OVERLAY_WIDTH);
	if (!bPtr->flags.overlay && bPtr->flags.hasScroller)
		WMMapWidget(bPtr->scroller);
	layout(bPtr);
	W_InvalidateView(bPtr->view);
}

static void scrollersChanged(void *observer, WMNotification *n)
{
	(void)n;
	followSystemScroller(observer);
}

void WMSetBrowserHasScroller(WMBrowser *bPtr, int hasScroller)
{
	bPtr->flags.hasScroller = hasScroller ? 1 : 0;
	if (hasScroller)
		WMMapWidget(bPtr->scroller);
	else
		WMUnmapWidget(bPtr->scroller);
	layout(bPtr);
}
