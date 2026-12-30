/*
 * wlist.c -- WMList: a scrolling list of text items
 *
 * Layout and behaviour follow WINGs/wlist.c: scroller on the left, sunken
 * border, the palette's selected color under chosen rows, Control toggles, Shift
 * extends, dragging extends (multiple selection) or follows (single), the
 * list auto-scrolls while dragging past its edges, and typing jumps to
 * the first item with the typed prefix. Reorderable, rows are dragged to
 * another place (WMSetListReorderable), what the row shows under the
 * pointer; only into the rows the program says (WMSetListDropProcs),
 * resting on one it opens. Its first row can stay at the
 * top while the others scroll under it (WMSetListFirstRowSticky).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <ctype.h>
#include <stdlib.h>
#include <strings.h>

#define DEFAULT_WIDTH 150
#define DEFAULT_HEIGHT 150
#define SCROLL_DELAY 100
#define TYPEAHEAD_CLEAR_DELAY 700
#define LIT_INSET_X 4
#define LIT_INSET_Y 1
#define LIST_EDGE 2	/* the sunken edge of a list, each side */
#define SCROLLER_SPACE 19	/* the scroller at the left and the line beside it */
#define TOP_INSET 3	/* the first row under the sunken edge */
#define DROP_MARK_W 2	/* where a dragged row goes: a line this thick */
#define DROP_MARK_H 6	/* with a tick this tall at its start */
#define PAGE_FRACTION 3	/* a wheel turn, Page keys while dragging: a third of what shows */
#define DRAG_THRESHOLD 5	/* a press moved this far: a drag */
#define SPRING_DELAY 600	/* ms resting on the row it would go into: the program opens it */
#define GHOST_SHIFT 14	/* the copy carried: this far right of the pointer */
#define GHOST_GAP 6	/* and this far below it */
#define GHOST_OPACITY 0.95f

const char *WMListDidScrollNotification = "WMListDidScrollNotification";
const char *WMListSelectionDidChangeNotification = "WMListSelectionDidChangeNotification";

typedef struct W_List {
	W_Class widgetClass;
	W_View *view;

	WMArray *items;	/* WMListItem* */
	WMArray *selectedItems;	/* WMListItem*, selection order */
	int itemHeight;
	int topItem;
	int topOffset;	/* pixels of topItem above the top: a finger drags it smoothly (touch.c) */
	int fullFitLines;
	int lastClicked;
	int prevItem;

	void *clientData;
	WMAction *action;
	void *doubleClientData;
	WMAction *doubleAction;
	WMListDrawProc *draw;

	WMHandlerID selectID;	/* auto-scroll while selecting */
	WMScroller *vScroller;

	WMListReorderProc *reorder;	/* rows dragged to another place */
	void *reorderData;
	int dragFrom, dragStartY, dragTo;
	int dragX, dragY;	/* where the pointer was last, in the list */
	W_View *ghost;	/* the copy of the row carried under the pointer */
	WMCursorShape wasCursor;
	WMListDropTargetProc *dropTarget;	/* only into rows: the program says which */
	WMListSpringProc *spring;	/* resting on a row: the program opens it */
	WMHandlerID springID;
	int springRow;

	/* WMBeginListUpdate .. WMEndListUpdate: what was chosen and where it was scrolled, restored at the end */
	int updating;	/* nested updates */
	WMArray *kept;	/* KeptItem*: the identities of the rows chosen when it began */
	int keptScroll;
	unsigned int keptTouched:1;	/* the program chose during the update: its choice stands */

	char typeahead[64];
	int typeaheadLen;
	WMHandlerID typeaheadID;

	struct {
		unsigned int allowMultipleSelection:1;
		unsigned int allowEmptySelection:1;
		unsigned int userDrawn:1;
		unsigned int userItemHeight:1;
		unsigned int dontFitAll:1;
		unsigned int buttonPressed:1;
		unsigned int focusHighlight:1;
		unsigned int overlay:1;	/* the scroller over the items (ScrollerVisibility automatic), else in its column */
		unsigned int left:1;	/* the scroller at the left (ScrollerPosition) */
		unsigned int flat:1;	/* no sunken border: the items from edge to edge */
		unsigned int allowInto:1;
		unsigned int dragArmed:1;	/* pressed on a row: a drag if it moves */
		unsigned int dragging:1;
		unsigned int dragInto:1;	/* dragTo is a row to go into, not a gap */
		unsigned int dragEnded:1;	/* the program ended it, the button still down: its release no click */
		unsigned int sticky:1;	/* the first row kept at the top, the others scrolled under it */
	} flags;
} List;

static void updateScroller(List *lPtr);

#define OVERLAY_WIDTH WMScrollerOverlayWidth
#define OVERLAY_LINE 6	/* the thin line it shows, and its gap from the edge */

/* what the line of an overlay scroller takes at the right of the rows: no mark under it */
int W_ListLineRoom(WMList *lPtr)
{
	return lPtr->flags.overlay && !lPtr->flags.left ? OVERLAY_LINE : 0;
}

/* where the items start: inside the sunken border and after the scroller, or at the edge */
static int inset(List *lPtr)
{
	return lPtr->flags.flat ? 0 : 2;
}

static int itemX(List *lPtr)
{
	return lPtr->flags.overlay ? inset(lPtr) : lPtr->flags.left ? SCROLLER_SPACE : LIST_EDGE;
}

/*
 * The background of a row, the same for every list, drawn by the list or by
 * its user: the list's background, and the selection over it -- the whole
 * row inside a sunken border, a band inset from the edges in a flat list or
 * one with the overlay scroller, where no border frames the rows.
 */

static Bool insetSelection(List *lPtr)
{
	return lPtr->flags.flat || lPtr->flags.overlay;
}

static void paintRowBack(List *lPtr, WMPainter *p, Bool selected, int x, int y, int w, int h)
{
	WMScreen *scr = lPtr->view->screen;

	WMPaintFillRect(p, lPtr->view->backColor, x, y, (unsigned)w, (unsigned)h);
	if (!selected)
		return;
	if (scr->look.soft)	/* the soft look: a rounded piece inset from the edges */
		WMPaintRoundRect(p, scr->selected, x + LIT_INSET_X, y + LIT_INSET_Y, WMAX(1, w - 2 * LIT_INSET_X),
				 WMAX(1, h - 2 * LIT_INSET_Y), WMInterfaceCornerRadius(scr, WICSmall));
	else if (insetSelection(lPtr))
		WMPaintFillRect(p, scr->selected, x + LIT_INSET_X, y + LIT_INSET_Y,
				(unsigned)WMAX(1, w - 2 * LIT_INSET_X), (unsigned)WMAX(1, h - 2 * LIT_INSET_Y));
	else
		WMPaintFillRect(p, scr->selected, x, y, (unsigned)w, (unsigned)h);
}

WMColor *W_ListItemTextColor(WMScreen *scr, int state)
{
	if (state & WLDSDisabled)
		return scr->disabledText;
	return (state & WLDSSelected) ? scr->selectedText : scr->text;
}

WMColor *WMListItemTextColor(WMScreen *scr, int state)
{
	return WMRetainColor(W_ListItemTextColor(scr, state));
}

static void releaseItem(void *data)
{
	WMListItem *item = data;

	wfree(item->text);
	wfree(item->key);
	wfree(item);
}

static int scrollPos(List *lPtr);

/* the first row kept at the top: sticky, and the rows scrolled */
static Bool stuck(List *lPtr)
{
	return lPtr->flags.sticky && WMGetArrayItemCount(lPtr->items) > 0 && scrollPos(lPtr) > 0;
}

/* --- painting ------------------------------------------------------- */

/* item i, its row at y */
static void paintItem(List *lPtr, WMPainter *p, int i, int y, int x0, int width, Bool focused)
{
	WMScreen *scr = lPtr->view->screen;
	WMListItem *item = WMGetFromArray(lPtr->items, i);
	/* the row dragged: not lit (its copy carried is it) */
	Bool selected = item->selected && !(lPtr->flags.dragging && i == lPtr->dragFrom);

	if (lPtr->flags.userDrawn) {
		WMRect rect;
		int state = item->uflags;

		rect = wmkrect(x0, y, (unsigned)width, (unsigned)lPtr->itemHeight);
		if (item->disabled)
			state |= WLDSDisabled;
		if (selected)
			state |= WLDSSelected;
		if (item->isBranch)
			state |= WLDSIsBranch;
		if (focused && i == lPtr->lastClicked)
			state |= WLDSFocused;
		WMPainterPushClip(p, x0, y, (unsigned)width, (unsigned)lPtr->itemHeight);
		paintRowBack(lPtr, p, selected, x0, y, width, lPtr->itemHeight);
		if (lPtr->draw)
			lPtr->draw(lPtr, i, p, item->text, state, &rect);
		WMPainterPopClip(p);
	} else {
		int lead = W_TEXT_INSET + (insetSelection(lPtr) || scr->look.soft ? LIT_INSET_X : 0);

		WMPainterPushClip(p, x0, y, (unsigned)width, (unsigned)lPtr->itemHeight);
		paintRowBack(lPtr, p, selected, x0, y, width, lPtr->itemHeight);
		W_PaintFittingString(p, scr->normalFont,
				     W_ListItemTextColor(scr, (item->disabled ? WLDSDisabled : 0) | (selected ? WLDSSelected : 0)),
				     x0 + lead, y, width - 2 * lead, item->text);
		WMPainterPopClip(p);
	}
	if (focused && i == lPtr->lastClicked)
		W_PaintFocusRect(p, x0, y, (unsigned)width, (unsigned)lPtr->itemHeight);
}

/* where row i is drawn: the first one at the top while it stays over the others */
static int rowTop(List *lPtr, int i)
{
	int top = lPtr->flags.flat ? 0 : TOP_INSET;

	if (i == 0 && stuck(lPtr))
		return top;
	return top + (i - lPtr->topItem) * lPtr->itemHeight - lPtr->topOffset;
}

/* a color at an opacity, premultiplied (as the painter blends it) */
static uint32_t translucent(WMColor *c, unsigned a)
{
	uint32_t px = W_ColorToPixel(c);
	unsigned r = ((px >> 16) & 0xff) * a / 255, g = ((px >> 8) & 0xff) * a / 255, b = (px & 0xff) * a / 255;

	return (uint32_t)a << 24 | r << 16 | g << 8 | b;
}

static void paintList(WMView *view, WMPainter *p, void *data)
{
	List *lPtr = data;
	WMScreen *scr = view->screen;
	int count = WMGetArrayItemCount(lPtr->items), i, lim;
	int x0 = itemX(lPtr), in = inset(lPtr);
	int width = lPtr->flags.overlay ? (int)view->size.width - 2 * in : (int)view->size.width - LIST_EDGE - SCROLLER_SPACE;
	/* flat (a sidebar): the lit selection shows where the keyboard is, no dotted rectangle */
	Bool focused = W_FocusedViewIsKey(view) && lPtr->flags.focusHighlight && !lPtr->flags.flat;

	lim = lPtr->fullFitLines + lPtr->flags.dontFitAll + (lPtr->topOffset > 0);
	if (lPtr->topItem + lim > count)
		lim = count - lPtr->topItem;

	if (lPtr->flags.overlay || lPtr->flags.flat)
		WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	WMPainterPushClip(p, in, in, view->size.width - 2 * (unsigned)in, view->size.height - 2 * (unsigned)in);
	for (i = lPtr->topItem; i < lPtr->topItem + lim; i++)
		paintItem(lPtr, p, i, (lPtr->flags.flat ? 0 : TOP_INSET) + (i - lPtr->topItem) * lPtr->itemHeight -
			  lPtr->topOffset, x0, width, focused);
	if (stuck(lPtr)) {	/* the first row over the others, a line under it */
		int y = lPtr->flags.flat ? 0 : TOP_INSET;

		paintItem(lPtr, p, 0, y, x0, width, focused);
		WMPaintFillRect(p, WMSeparatorColor(scr), x0, y + lPtr->itemHeight - 1, (unsigned)width, 1);
	}
	/* a row dragged: its place faded (the copy carried is it), the gap it
	 * would go to, or the row it would go into, lit */
	if (lPtr->flags.dragging && lPtr->dragFrom >= 0 && lPtr->dragFrom < count)
		W_PaintBlendRect(p, x0, rowTop(lPtr, lPtr->dragFrom), (unsigned)width, (unsigned)lPtr->itemHeight,
				 translucent(view->backColor, 150));
	if (lPtr->flags.dragging && lPtr->dragTo >= 0) {
		int y = lPtr->dragTo < count ? rowTop(lPtr, lPtr->dragTo) :
			(lPtr->flags.flat ? 0 : TOP_INSET) + (lPtr->dragTo - lPtr->topItem) * lPtr->itemHeight - lPtr->topOffset;

		if (lPtr->flags.dragInto && lPtr->dropTarget) {
			/* a folder of a tree: lit softly, as a selection inset in its row */
			WMColor *c = WMCreateRGBAColor(scr, WMRedComponentOfColor(scr->selected),
						       WMGreenComponentOfColor(scr->selected),
						       WMBlueComponentOfColor(scr->selected), 0x6000, False);

			WMPaintRoundRect(p, c, x0 + LIT_INSET_X, y + LIT_INSET_Y, WMAX(1, width - 2 * LIT_INSET_X),
					 WMAX(1, lPtr->itemHeight - 2 * LIT_INSET_Y), WMInterfaceCornerRadius(scr, WICSmall));
			WMReleaseColor(c);
		} else if (lPtr->flags.dragInto) {
			W_PaintBlendRect(p, x0, y, (unsigned)width, (unsigned)lPtr->itemHeight, translucent(scr->selected, 70));
			WMPaintFillRect(p, scr->text, x0, y, (unsigned)width, 2);
			WMPaintFillRect(p, scr->text, x0, y + lPtr->itemHeight - 2, (unsigned)width, 2);
			WMPaintFillRect(p, scr->text, x0, y, DROP_MARK_W, (unsigned)lPtr->itemHeight);
			WMPaintFillRect(p, scr->text, x0 + width - DROP_MARK_W, y, DROP_MARK_W, (unsigned)lPtr->itemHeight);
		} else {
			WMPaintFillRect(p, scr->text, x0, y - DROP_MARK_W / 2, (unsigned)width, DROP_MARK_W);
			WMPaintFillRect(p, scr->text, x0, y - DROP_MARK_H / 2, DROP_MARK_W, DROP_MARK_H);
		}
	}
	WMPainterPopClip(p);
	if (!lPtr->flags.flat)
		W_PaintBezel(p, view, W_BezelCard, 0, 0, view->size.width, view->size.height, WRSunken);
}

static void redisplay(List *lPtr)
{
	W_InvalidateView(lPtr->view);
}

/* --- geometry and scrolling ------------------------------------------- */

/* the height the rows are seen in */
static int rowsHeight(List *lPtr)
{
	return (int)lPtr->view->size.height - 2 * inset(lPtr);
}

/* how far the rows scroll, in pixels: the last one at the bottom, the row above it cut when they do not fit */
static int scrollMax(List *lPtr)
{
	int max = WMGetArrayItemCount(lPtr->items) * lPtr->itemHeight - rowsHeight(lPtr);

	return max > 0 ? max : 0;
}

static int scrollPos(List *lPtr)
{
	return lPtr->topItem * lPtr->itemHeight + lPtr->topOffset;
}

/* scrolled to pos pixels, inside 0 .. scrollMax */
static void setScrollPos(List *lPtr, int pos)
{
	int max = scrollMax(lPtr);

	if (pos > max)
		pos = max;
	if (pos < 0 || lPtr->itemHeight <= 0)
		pos = 0;
	lPtr->topItem = lPtr->itemHeight > 0 ? pos / lPtr->itemHeight : 0;
	lPtr->topOffset = lPtr->itemHeight > 0 ? pos % lPtr->itemHeight : 0;
}

static void updateGeometry(List *lPtr)
{
	int h = rowsHeight(lPtr);

	lPtr->fullFitLines = h / lPtr->itemHeight;
	lPtr->flags.dontFitAll = lPtr->fullFitLines * lPtr->itemHeight < h;
	setScrollPos(lPtr, scrollPos(lPtr));	/* taller: no room left under the last row */
	updateScroller(lPtr);
}

static void updateScroller(List *lPtr)
{
	int count = WMGetArrayItemCount(lPtr->items), max = scrollMax(lPtr);

	redisplay(lPtr);
	if (count == 0 || max == 0)
		WMSetScrollerParameters(lPtr->vScroller, 0, 1);
	else
		WMSetScrollerParameters(lPtr->vScroller, (float)scrollPos(lPtr) / (float)max,
					(float)rowsHeight(lPtr) / (float)(count * lPtr->itemHeight));
}

static void scrollByAmount(List *lPtr, int amount)
{
	int pos = scrollPos(lPtr);

	if ((amount < 0 && pos > 0) || (amount > 0 && pos < scrollMax(lPtr))) {
		/* a row cut at the top: going up shows it whole first */
		setScrollPos(lPtr, (lPtr->topItem + amount + (amount < 0 && lPtr->topOffset > 0)) * lPtr->itemHeight);
		updateScroller(lPtr);
		if (lPtr->flags.overlay)
			WMFlashScroller(lPtr->vScroller);
	}
}

/*
 * A finger drags the rows (touch.c): by pixels, the first row partly
 * above the top; the last one at the bottom at most. True if they moved.
 */
static Bool touchScroll(W_View *view, int dx, int dy)
{
	List *lPtr = view->scrollData;
	int h = lPtr->itemHeight, pos = scrollPos(lPtr), max = scrollMax(lPtr), to;

	(void)dx;
	if (dy == 0 || h <= 0 || (dy > 0 && pos >= max) || (dy < 0 && pos <= 0))
		return False;
	to = pos + dy;
	to = dy > 0 ? WMIN(to, max) : WMAX(to, 0);
	lPtr->topItem = to / h;
	lPtr->topOffset = to % h;
	updateScroller(lPtr);
	if (lPtr->flags.overlay)
		WMFlashScroller(lPtr->vScroller);
	WMPostNotificationName(WMListDidScrollNotification, lPtr, NULL);
	return True;
}

static void vScrollCallBack(WMWidget *scroller, void *self)
{
	List *lPtr = self;
	int oldPos = scrollPos(lPtr);

	switch (WMGetScrollerHitPart(scroller)) {
	case WSDecrementLine:
		scrollByAmount(lPtr, -1);
		break;
	case WSIncrementLine:
		scrollByAmount(lPtr, 1);
		break;
	case WSDecrementPage:
		scrollByAmount(lPtr, -lPtr->fullFitLines + (1 - (int)lPtr->flags.dontFitAll) + 1);
		break;
	case WSIncrementPage:
		scrollByAmount(lPtr, lPtr->fullFitLines - (1 - (int)lPtr->flags.dontFitAll) - 1);
		break;
	case WSDecrementWheel:
		scrollByAmount(lPtr, -WMAX(1, lPtr->fullFitLines / PAGE_FRACTION));
		break;
	case WSIncrementWheel:
		scrollByAmount(lPtr, WMAX(1, lPtr->fullFitLines / PAGE_FRACTION));
		break;
	case WSKnob:
		setScrollPos(lPtr, (int)(WMGetScrollerValue(scroller) * (float)scrollMax(lPtr) + 0.5f));
		if (oldPos != scrollPos(lPtr))
			redisplay(lPtr);
		break;
	default:
		break;
	}
	if (scrollPos(lPtr) != oldPos)
		WMPostNotificationName(WMListDidScrollNotification, lPtr, NULL);
}

/* the row whole in sight: at the top when it was above, at the bottom when it was below */
static void makeRowVisible(List *lPtr, int row)
{
	int pos = scrollPos(lPtr), top = row * lPtr->itemHeight, bottom = top + lPtr->itemHeight;
	int over = stuck(lPtr) ? lPtr->itemHeight : 0;	/* the first row over the others */

	if (lPtr->flags.sticky && row == 0 && pos > 0)
		return;	/* in sight always */
	if (top < pos + over)
		setScrollPos(lPtr, lPtr->flags.sticky && row > 0 ? top - lPtr->itemHeight : top);
	else if (bottom > pos + rowsHeight(lPtr))
		setScrollPos(lPtr, bottom - rowsHeight(lPtr));
	else
		return;
	updateScroller(lPtr);
}

/* --- selection ------------------------------------------------------- */

static void selectionChanged(List *lPtr)
{
	if (lPtr->updating)
		return;	/* told once, when the update ends (WMEndListUpdate) */
	redisplay(lPtr);
	WMPostNotificationName(WMListSelectionDidChangeNotification, lPtr, NULL);
}

static void unselectAll(List *lPtr, WMListItem *except)
{
	WMListItem *item;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(lPtr->selectedItems, item, iter) {
		if (item != except)
			item->selected = 0;
	}
	WMEmptyArray(lPtr->selectedItems);
	if (except && except->selected)
		WMAddToArray(lPtr->selectedItems, except);
}

void WMSelectListItem(WMList *lPtr, int row)
{
	WMListItem *item;

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (row >= WMGetArrayItemCount(lPtr->items))
		return;
	if (row < 0) {
		if (!lPtr->flags.allowEmptySelection)
			return;
		unselectAll(lPtr, NULL);
		selectionChanged(lPtr);
		return;
	}
	item = WMGetFromArray(lPtr->items, row);
	if (item->disabled)
		return;
	if (item->selected && WMGetArrayItemCount(lPtr->selectedItems) == 1 &&
	    !lPtr->flags.allowMultipleSelection)
		return;
	if (!lPtr->flags.allowMultipleSelection)
		unselectAll(lPtr, NULL);
	if (!item->selected) {
		item->selected = 1;
		WMAddToArray(lPtr->selectedItems, item);
	}
	lPtr->lastClicked = row;
	makeRowVisible(lPtr, row);
	selectionChanged(lPtr);
}

void WMUnselectListItem(WMList *lPtr, int row)
{
	WMListItem *item = WMGetFromArray(lPtr->items, row);

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (item == NULL || !item->selected)
		return;
	if (!lPtr->flags.allowEmptySelection && WMGetArrayItemCount(lPtr->selectedItems) <= 1)
		return;
	item->selected = 0;
	WMRemoveFromArray(lPtr->selectedItems, item);
	selectionChanged(lPtr);
}

static void toggleItemSelection(List *lPtr, int row)
{
	WMListItem *item = WMGetFromArray(lPtr->items, row);

	if (item && item->selected)
		WMUnselectListItem(lPtr, row);
	else
		WMSelectListItem(lPtr, row);
}

void WMSelectListItemsInRange(WMList *lPtr, WMRange range)
{
	int position = range.position, k = 1, notify = 0, total;

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (!lPtr->flags.allowMultipleSelection)
		return;
	if (range.count == 0)
		return;
	if (range.count < 0) {
		range.count = -range.count;
		k = -1;
	}
	total = WMGetArrayItemCount(lPtr->items);
	for (; range.count > 0 && position >= 0 && position < total; range.count--) {
		WMListItem *item = WMGetFromArray(lPtr->items, position);

		if (!item->selected && !item->disabled) {
			item->selected = 1;
			WMAddToArray(lPtr->selectedItems, item);
			notify = 1;
		}
		position += k;
	}
	if (notify)
		selectionChanged(lPtr);
}

void WMSetListSelectionToRange(WMList *lPtr, WMRange range)
{
	int position = range.position, k = 1, total = WMGetArrayItemCount(lPtr->items);

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (!lPtr->flags.allowMultipleSelection)
		return;
	if (range.count == 0) {
		WMUnselectAllListItems(lPtr);
		return;
	}
	if (range.count < 0) {
		range.count = -range.count;
		k = -1;
	}
	unselectAll(lPtr, NULL);
	for (; range.count > 0 && position >= 0 && position < total; range.count--) {
		WMListItem *item = WMGetFromArray(lPtr->items, position);

		if (!item->disabled) {
			item->selected = 1;
			WMAddToArray(lPtr->selectedItems, item);
		}
		position += k;
	}
	selectionChanged(lPtr);
}

void WMSelectAllListItems(WMList *lPtr)
{
	WMListItem *item;
	WMArrayIterator iter;

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (!lPtr->flags.allowMultipleSelection)
		return;
	WMEmptyArray(lPtr->selectedItems);
	WM_ITERATE_ARRAY(lPtr->items, item, iter) {
		if (!item->disabled) {
			item->selected = 1;
			WMAddToArray(lPtr->selectedItems, item);
		}
	}
	selectionChanged(lPtr);
}

void WMUnselectAllListItems(WMList *lPtr)
{
	WMListItem *keep = NULL;

	if (lPtr->updating)
		lPtr->keptTouched = 1;	/* chosen by the program: its choice stands */
	if (!lPtr->flags.allowEmptySelection && WMGetArrayItemCount(lPtr->selectedItems) > 0)
		keep = WMGetFromArray(lPtr->selectedItems, 0);
	unselectAll(lPtr, keep);
	selectionChanged(lPtr);
}

/* --- items ------------------------------------------------------------- */

WMListItem *WMInsertListItem(WMList *lPtr, int row, const char *text)
{
	WMListItem *item = wmalloc(sizeof(WMListItem));

	item->text = wstrdup(text ? text : "");
	if (row < 0 || row > WMGetArrayItemCount(lPtr->items))
		row = WMGetArrayItemCount(lPtr->items);
	WMInsertInArray(lPtr->items, row, item);
	if (row < lPtr->topItem)
		lPtr->topItem++;
	if (lPtr->lastClicked >= row)
		lPtr->lastClicked++;
	updateScroller(lPtr);
	W_InvalidateLayout(lPtr->view);	/* as wide as its longest text: measured again at the flush */
	return item;
}

void WMRemoveListItem(WMList *lPtr, int row)
{
	WMListItem *item = WMGetFromArray(lPtr->items, row);

	if (item == NULL)
		return;
	if (item->selected)
		WMRemoveFromArray(lPtr->selectedItems, item);
	WMDeleteFromArray(lPtr->items, row);
	if (row < lPtr->topItem)
		lPtr->topItem--;
	setScrollPos(lPtr, scrollPos(lPtr));
	if (lPtr->lastClicked == row)
		lPtr->lastClicked = -1;
	else if (lPtr->lastClicked > row)
		lPtr->lastClicked--;
	updateScroller(lPtr);
	W_InvalidateLayout(lPtr->view);
}

void WMClearList(WMList *lPtr)
{
	int hadSelection = WMGetArrayItemCount(lPtr->selectedItems) > 0;

	WMEmptyArray(lPtr->selectedItems);
	WMEmptyArray(lPtr->items);
	lPtr->topItem = 0;
	lPtr->topOffset = 0;
	lPtr->lastClicked = -1;
	updateScroller(lPtr);
	W_InvalidateLayout(lPtr->view);
	if (hadSelection && !lPtr->updating)
		WMPostNotificationName(WMListSelectionDidChangeNotification, lPtr, NULL);
}

/* --- an update: the rows made again from the program's data, what was chosen kept --------------- */

typedef struct KeptItem {
	char *text;
	char *key;
	void *clientData;
} KeptItem;

static void freeKept(void *data)
{
	KeptItem *k = data;

	wfree(k->text);
	wfree(k->key);
	wfree(k);
}

/* the same row: its key when it had one (that alone), else its data when a row has it still, else its text */
static int findKept(List *lPtr, KeptItem *k, char *taken)
{
	int i, n = WMGetArrayItemCount(lPtr->items);

	if (k->key) {
		for (i = 0; i < n; i++) {
			WMListItem *item = WMGetFromArray(lPtr->items, i);

			if (!taken[i] && item->key && strcmp(item->key, k->key) == 0)
				return i;
		}
		return -1;
	}
	if (k->clientData) {
		for (i = 0; i < n; i++) {
			WMListItem *item = WMGetFromArray(lPtr->items, i);

			if (!taken[i] && item->clientData == k->clientData)
				return i;
		}
	}
	for (i = 0; i < n; i++) {
		WMListItem *item = WMGetFromArray(lPtr->items, i);

		if (!taken[i] && strcmp(item->text, k->text) == 0)
			return i;
	}
	return -1;
}

void WMSetListItemKey(WMListItem *item, const char *key)
{
	wfree(item->key);
	item->key = key ? wstrdup(key) : NULL;
}

void WMBeginListUpdate(WMList *lPtr)
{
	WMListItem *item;
	WMArrayIterator iter;

	if (lPtr->updating++ > 0)
		return;
	lPtr->kept = WMCreateArrayWithDestructor(4, freeKept);
	WM_ITERATE_ARRAY(lPtr->selectedItems, item, iter) {
		KeptItem *k = wmalloc(sizeof(KeptItem));

		k->text = wstrdup(item->text);
		k->key = item->key ? wstrdup(item->key) : NULL;
		k->clientData = item->clientData;
		WMAddToArray(lPtr->kept, k);
	}
	lPtr->keptScroll = scrollPos(lPtr);
	lPtr->keptTouched = 0;
}

void WMEndListUpdate(WMList *lPtr)
{
	int n = WMGetArrayItemCount(lPtr->items), row, changed;
	char *taken;
	KeptItem *k;
	WMListItem *item;
	WMArrayIterator iter;

	if (lPtr->updating == 0 || --lPtr->updating > 0)
		return;
	taken = wmalloc((size_t)WMAX(1, n));
	if (!lPtr->keptTouched) {
		/* the rows chosen before, where they are now; the ones gone are no longer chosen */
		unselectAll(lPtr, NULL);
		WM_ITERATE_ARRAY(lPtr->kept, k, iter) {
			if ((row = findKept(lPtr, k, taken)) < 0)
				continue;
			taken[row] = 1;
			item = WMGetFromArray(lPtr->items, row);
			if (item->disabled)
				continue;
			item->selected = 1;
			WMAddToArray(lPtr->selectedItems, item);
			lPtr->lastClicked = row;
			if (!lPtr->flags.allowMultipleSelection)
				break;
		}
		memset(taken, 0, (size_t)WMAX(1, n));
	}
	/* told only when what is chosen is not what was: the same rows (by identity), as many */
	changed = WMGetArrayItemCount(lPtr->selectedItems) != WMGetArrayItemCount(lPtr->kept);
	WM_ITERATE_ARRAY(lPtr->kept, k, iter) {
		if (changed)
			break;
		if ((row = findKept(lPtr, k, taken)) < 0 || !((WMListItem *)WMGetFromArray(lPtr->items, row))->selected)
			changed = 1;
		else
			taken[row] = 1;
	}
	wfree(taken);
	WMFreeArray(lPtr->kept);
	lPtr->kept = NULL;
	if (lPtr->lastClicked >= n)
		lPtr->lastClicked = -1;
	setScrollPos(lPtr, lPtr->keptScroll);	/* where it was, as far as the rows go now */
	updateScroller(lPtr);
	redisplay(lPtr);
	if (changed)
		WMPostNotificationName(WMListSelectionDidChangeNotification, lPtr, NULL);
}

static int compareItems(const void *a, const void *b)
{
	const WMListItem *x = *(const WMListItem *const *)a, *y = *(const WMListItem *const *)b;

	return strcmp(x->text, y->text);
}

void WMSortListItems(WMList *lPtr)
{
	WMSortArray(lPtr->items, compareItems);
	redisplay(lPtr);
}

void WMSortListItemsWithComparer(WMList *lPtr, WMCompareDataProc *func)
{
	WMSortArray(lPtr->items, func);
	redisplay(lPtr);
}

int WMFindRowOfListItemWithTitle(WMList *lPtr, const char *title)
{
	WMListItem *item;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(lPtr->items, item, iter) {
		if (strcmp(item->text, title) == 0)
			return iter;
	}
	return WLNotFound;
}

WMListItem *WMGetListItem(WMList *lPtr, int row)
{
	return WMGetFromArray(lPtr->items, row);
}

WMArray *WMGetListItems(WMList *lPtr)
{
	return lPtr->items;
}

int WMGetListNumberOfRows(WMList *lPtr)
{
	return WMGetArrayItemCount(lPtr->items);
}

WMArray *WMGetListSelectedItems(WMList *lPtr)
{
	return lPtr->selectedItems;
}

WMListItem *WMGetListSelectedItem(WMList *lPtr)
{
	return WMGetFromArray(lPtr->selectedItems, 0);
}

int WMGetListSelectedItemRow(WMList *lPtr)
{
	WMListItem *item = WMGetFromArray(lPtr->selectedItems, 0);

	return item ? WMFindInArray(lPtr->items, NULL, item) : WLNotFound;
}

void WMSetListUserDrawProc(WMList *lPtr, WMListDrawProc *proc)
{
	lPtr->flags.userDrawn = 1;
	lPtr->draw = proc;
	redisplay(lPtr);
}

void WMSetListUserDrawItemHeight(WMList *lPtr, unsigned short height)
{
	lPtr->flags.userItemHeight = 1;
	lPtr->itemHeight = height > 0 ? height : 1;
	updateGeometry(lPtr);
	W_InvalidateLayout(lPtr->view);	/* its rows as many, taller or lower */
}

int WMGetListItemHeight(WMList *lPtr)
{
	return lPtr->itemHeight;
}

void WMSetListAction(WMList *lPtr, WMAction *action, void *clientData)
{
	lPtr->action = action;
	lPtr->clientData = clientData;
}

void WMSetListDoubleAction(WMList *lPtr, WMAction *action, void *clientData)
{
	lPtr->doubleAction = action;
	lPtr->doubleClientData = clientData;
}

void WMSetListPosition(WMList *lPtr, int row)
{
	setScrollPos(lPtr, row * lPtr->itemHeight);
	updateScroller(lPtr);
}

/* the row whole at the bottom, the one above it cut when the rows do not fit */
void WMSetListBottomPosition(WMList *lPtr, int row)
{
	setScrollPos(lPtr, (row + 1) * lPtr->itemHeight - rowsHeight(lPtr));
	updateScroller(lPtr);
}

int WMGetListPosition(WMList *lPtr)
{
	return lPtr->topItem;
}

void WMSetListAllowMultipleSelection(WMList *lPtr, Bool flag)
{
	lPtr->flags.allowMultipleSelection = flag ? 1 : 0;
}

void WMSetListAllowEmptySelection(WMList *lPtr, Bool flag)
{
	lPtr->flags.allowEmptySelection = flag ? 1 : 0;
}

Bool WMListAllowsMultipleSelection(WMList *lPtr)
{
	return lPtr->flags.allowMultipleSelection;
}

Bool WMListAllowsEmptySelection(WMList *lPtr)
{
	return lPtr->flags.allowEmptySelection;
}

void W_SetListFocusHighlight(WMList *lPtr, Bool flag)
{
	lPtr->flags.focusHighlight = flag ? 1 : 0;
}

/* --- input ------------------------------------------------------------- */

static int getItemIndexAt(List *lPtr, int y)
{
	int top = lPtr->flags.flat ? 0 : 2, index = (y - top + lPtr->topOffset) / lPtr->itemHeight + lPtr->topItem;

	if (stuck(lPtr) && y >= top && y < top + lPtr->itemHeight)
		return 0;	/* the first row, over the others */
	if (y < top || index < 0 || index >= WMGetArrayItemCount(lPtr->items))
		return -1;
	return index;
}

int WMGetListRowAtY(WMList *lPtr, int y)
{
	return getItemIndexAt(lPtr, y);
}

static void callAction(List *lPtr)
{
	if (lPtr->action)
		lPtr->action(lPtr, lPtr->clientData);
}

static void scrollSelecting(List *lPtr, int direction)
{
	int count = WMGetArrayItemCount(lPtr->items), row;

	if (direction > 0) {
		if (scrollPos(lPtr) >= scrollMax(lPtr))
			return;
		setScrollPos(lPtr, (lPtr->topItem + 1) * lPtr->itemHeight);
		row = WMIN(count - 1, (scrollPos(lPtr) + rowsHeight(lPtr) - 1) / lPtr->itemHeight);
	} else {
		if (scrollPos(lPtr) <= 0)
			return;
		setScrollPos(lPtr, (lPtr->topItem - (lPtr->topOffset == 0)) * lPtr->itemHeight);
		row = lPtr->topItem;
	}
	if (lPtr->flags.allowMultipleSelection) {
		WMRange range;

		range.position = lPtr->lastClicked;
		range.count = row >= lPtr->lastClicked ? row - lPtr->lastClicked + 1 :
			row - lPtr->lastClicked - 1;
		WMSetListSelectionToRange(lPtr, range);
	} else {
		WMSelectListItem(lPtr, row);
	}
	updateScroller(lPtr);
}

static void scrollForwardSelecting(void *data)
{
	List *lPtr = data;

	scrollSelecting(lPtr, 1);
	lPtr->selectID = WMAddTimerHandler(SCROLL_DELAY, scrollForwardSelecting, lPtr);
}

static void scrollBackwardSelecting(void *data)
{
	List *lPtr = data;

	scrollSelecting(lPtr, -1);
	lPtr->selectID = WMAddTimerHandler(SCROLL_DELAY, scrollBackwardSelecting, lPtr);
}

static void stopSelectTimer(List *lPtr)
{
	if (lPtr->selectID) {
		WMDeleteTimerHandler(lPtr->selectID);
		lPtr->selectID = NULL;
	}
}

/* moves the selection (and the anchor unless extending) to `row` */
static void moveSelection(List *lPtr, int cur, int newRow, Bool extend)
{
	int count = WMGetArrayItemCount(lPtr->items);

	if (count == 0)
		return;
	newRow = W_CLAMP(newRow, 0, count - 1);
	/* a row that cannot be chosen (a heading) is passed over, the way the move goes; at an end, back */
	{
		int way = newRow < cur ? -1 : 1, r = newRow;

		while (r >= 0 && r < count && ((WMListItem *)WMGetFromArray(lPtr->items, r))->disabled)
			r += way;
		if (r < 0 || r >= count)
			for (r = newRow; r >= 0 && r < count &&
			     ((WMListItem *)WMGetFromArray(lPtr->items, r))->disabled; r -= way)
				;
		if (r < 0 || r >= count)
			return;
		newRow = r;
	}
	if (newRow == cur && WMGetArrayItemCount(lPtr->selectedItems) > 0)
		return;
	if (lPtr->flags.allowMultipleSelection && extend) {
		WMRange range;
		int anchor = lPtr->lastClicked >= 0 ? lPtr->lastClicked : cur;

		range.position = anchor;
		range.count = newRow >= anchor ? newRow - anchor + 1 : newRow - anchor - 1;
		WMSetListSelectionToRange(lPtr, range);
	} else if (lPtr->flags.allowMultipleSelection) {
		WMSetListSelectionToRange(lPtr, wmkrange(newRow, 1));
		lPtr->lastClicked = newRow;
	} else {
		WMSelectListItem(lPtr, newRow);
		lPtr->lastClicked = newRow;
	}
	makeRowVisible(lPtr, newRow);
	callAction(lPtr);
}

static void jumpToFirstItemWithPrefix(List *lPtr, const char *prefix, int len)
{
	WMListItem *item;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(lPtr->items, item, iter) {
		if (strncasecmp(item->text, prefix, (size_t)len) == 0) {
			moveSelection(lPtr, WMGetListSelectedItemRow(lPtr), iter, False);
			return;
		}
	}
}

static void typeaheadTimeout(void *data)
{
	List *lPtr = data;

	lPtr->typeaheadID = NULL;
	lPtr->typeaheadLen = 0;
	lPtr->typeahead[0] = 0;
}

static void handleKey(List *lPtr, WMEvent *event)
{
	int cur = WMGetListSelectedItemRow(lPtr), page = WMAX(1, lPtr->fullFitLines);
	Bool extend = (event->state & ShiftMask) != 0;
	int count = WMGetArrayItemCount(lPtr->items);

	if (lPtr->flags.allowMultipleSelection && WMGetArrayItemCount(lPtr->selectedItems) > 0) {
		WMListItem *last = WMGetFromArray(lPtr->selectedItems,
						  WMGetArrayItemCount(lPtr->selectedItems) - 1);

		cur = WMFindInArray(lPtr->items, NULL, last);
	}
	if (cur == WLNotFound)
		cur = lPtr->topItem - 1;

	if (event->state & (ControlMask | Mod1Mask)) {
		if ((event->state & ControlMask) && (event->keysym == 'a' || event->keysym == 'A'))
			WMSelectAllListItems(lPtr);
		else
			WMRelayToNextResponder(lPtr->view, event);
		return;
	}
	switch (event->keysym) {
	case WK_Up:
	case WK_KP_Up:
		moveSelection(lPtr, cur, cur - 1, extend);
		return;
	case WK_Down:
	case WK_KP_Down:
		moveSelection(lPtr, cur, cur + 1, extend);
		return;
	case WK_Page_Up:
	case WK_KP_Page_Up:
		moveSelection(lPtr, cur, cur - page, extend);
		return;
	case WK_Page_Down:
	case WK_KP_Page_Down:
		moveSelection(lPtr, cur, cur + page, extend);
		return;
	case WK_Home:
	case WK_KP_Home:
		moveSelection(lPtr, cur, 0, extend);
		return;
	case WK_End:
	case WK_KP_End:
		moveSelection(lPtr, cur, count - 1, extend);
		return;
	case WK_Return:
	case WK_KP_Enter:
		if (lPtr->doubleAction && cur >= 0)
			lPtr->doubleAction(lPtr, lPtr->doubleClientData);
		else
			WMRelayToNextResponder(lPtr->view, event);
		return;
	case WK_Escape:
		if (lPtr->typeaheadLen == 0) {
			WMRelayToNextResponder(lPtr->view, event);
			return;
		}
		typeaheadTimeout(lPtr);
		return;
	case WK_BackSpace:
		if (lPtr->typeaheadLen > 0)
			lPtr->typeahead[--lPtr->typeaheadLen] = 0;
		break;
	default:
		if (event->text[0] && event->text[1] == 0 && isalnum((unsigned char)event->text[0])) {
			if (lPtr->typeaheadLen < (int)sizeof(lPtr->typeahead) - 1) {
				lPtr->typeahead[lPtr->typeaheadLen++] = event->text[0];
				lPtr->typeahead[lPtr->typeaheadLen] = 0;
			}
		} else {
			WMRelayToNextResponder(lPtr->view, event);
			return;
		}
		break;
	}
	if (lPtr->typeaheadLen > 0)
		jumpToFirstItemWithPrefix(lPtr, lPtr->typeahead, lPtr->typeaheadLen);
	if (lPtr->typeaheadID)
		WMDeleteTimerHandler(lPtr->typeaheadID);
	lPtr->typeaheadID = lPtr->typeaheadLen > 0 ?
		WMAddTimerHandler(TYPEAHEAD_CLEAR_DELAY, typeaheadTimeout, lPtr) : NULL;
}

/* --- rows moved by dragging ---------------------------------------------- */

void WMSetListReorderable(WMList *lPtr, WMListReorderProc *proc, void *data, Bool allowInto)
{
	lPtr->reorder = proc;
	lPtr->reorderData = data;
	lPtr->flags.allowInto = allowInto ? 1 : 0;
}

void WMSetListDropProcs(WMList *lPtr, WMListDropTargetProc *target, WMListSpringProc *spring)
{
	lPtr->dropTarget = target;
	lPtr->spring = spring;
}

/* where a row dragged to y would go: a gap (before row dragTo) or into a
 * row; only into rows, the one the program says (-1: none) */
static void dragTarget(List *lPtr, int y)
{
	int count = WMGetArrayItemCount(lPtr->items), top = lPtr->flags.flat ? 0 : TOP_INSET, h = lPtr->itemHeight;
	int row, frac;

	lPtr->flags.dragInto = 0;
	if (lPtr->dropTarget) {
		lPtr->dragTo = lPtr->dropTarget(lPtr, lPtr->dragFrom, getItemIndexAt(lPtr, y), lPtr->reorderData);
		if (lPtr->dragTo >= count)
			lPtr->dragTo = -1;
		lPtr->flags.dragInto = lPtr->dragTo >= 0;
		return;
	}
	if (y < top) {
		lPtr->dragTo = lPtr->topItem;
		return;
	}
	row = (y - top + lPtr->topOffset) / h + lPtr->topItem;
	frac = (y - top + lPtr->topOffset) % h;
	if (row >= count) {
		lPtr->dragTo = count;
		return;
	}
	if (lPtr->flags.allowInto && frac >= h / 4 && frac < h - h / 4 && row != lPtr->dragFrom) {
		lPtr->dragTo = row;
		lPtr->flags.dragInto = 1;
		return;
	}
	lPtr->dragTo = frac < h / 2 ? row : row + 1;
}

/* the copy carried: what the row shows (an icon, a name) as the list
 * draws it, with no background, no selection, no frame */
static void paintGhost(WMView *view, WMPainter *p, void *data)
{
	List *lPtr = data;
	WMScreen *scr = view->screen;
	WMListItem *item;
	int w = (int)view->size.width, h = (int)view->size.height;

	if (lPtr->dragFrom < 0 || lPtr->dragFrom >= WMGetArrayItemCount(lPtr->items))
		return;
	item = WMGetFromArray(lPtr->items, lPtr->dragFrom);
	if (lPtr->flags.userDrawn) {
		WMRect rect = wmkrect(0, 0, (unsigned)w, (unsigned)h);
		int state = item->uflags | (item->disabled ? WLDSDisabled : 0) | (item->isBranch ? WLDSIsBranch : 0);

		if (lPtr->draw)
			lPtr->draw(lPtr, lPtr->dragFrom, p, item->text, (state & ~WLDSSelected) | WLDSDragged, &rect);
	} else {
		WMPaintOutlinedString(p, scr->normalFont, W_ListItemTextColor(scr, item->disabled ? WLDSDisabled : 0),
				      lPtr->view->backColor, 1, 0, item->text, (int)strlen(item->text));
	}
}

/* the copy below and right of the pointer (over it at the bottom): the
 * row it is over seen, lit; the pointer saying whether it can go there */
static void moveGhost(List *lPtr)
{
	int height = (int)lPtr->view->size.height, h = lPtr->itemHeight, y = lPtr->dragY + GHOST_GAP;

	W_SetViewCursor(lPtr->view, lPtr->dragTo >= 0 ? WCMove : WCNotAllowed);
	if (lPtr->ghost == NULL)
		return;
	if (y > height - h)
		y = lPtr->dragY - GHOST_GAP - h;
	y = y < 0 ? 0 : y > height - h ? height - h : y;
	W_MoveView(lPtr->ghost, WMAX(lPtr->dragX, 0) + GHOST_SHIFT, y);
	W_RaiseView(lPtr->ghost);	/* over the other widgets on the list */
	W_InvalidateView(lPtr->ghost);
}

static void startGhost(List *lPtr)
{
	int width = (int)lPtr->view->size.width;

	lPtr->wasCursor = lPtr->view->cursor;
	lPtr->ghost = W_CreateView(lPtr->view);
	lPtr->ghost->flags.ignoreMouse = 1;
	W_ResizeView(lPtr->ghost, (unsigned)WMAX(width, 1), (unsigned)lPtr->itemHeight);
	WMSetViewTransparent(lPtr->ghost, True);	/* the rows under it seen around the name */
	WMSetViewPaintProc(lPtr->ghost, paintGhost, lPtr);
	WMSetViewOpacity(lPtr->ghost, GHOST_OPACITY);
	W_MapView(lPtr->ghost);
}

static void stopSpring(List *lPtr)
{
	if (lPtr->springID) {
		WMDeleteTimerHandler(lPtr->springID);
		lPtr->springID = NULL;
	}
	lPtr->springRow = -1;
}

/* the drag over, with no drop: the copy gone, the pointer as it was */
static void endDrag(List *lPtr)
{
	stopSpring(lPtr);
	if (lPtr->ghost) {
		W_DestroyView(lPtr->ghost);
		lPtr->ghost = NULL;
	}
	if (lPtr->flags.dragging)
		W_SetViewCursor(lPtr->view, lPtr->wasCursor);
	lPtr->flags.dragArmed = lPtr->flags.dragging = lPtr->flags.dragInto = 0;
	lPtr->dragTo = -1;
}

static void dragMoved(List *lPtr);

/* rested on the row it would go into: opened by the program, the rows
 * maybe listed again (the one dragged where it is now) */
static void springFired(void *data)
{
	List *lPtr = data;
	int row = lPtr->springRow, from;

	lPtr->springID = NULL;
	if (!lPtr->flags.dragging || lPtr->spring == NULL)
		return;
	from = lPtr->spring(lPtr, lPtr->dragFrom, row, lPtr->reorderData);
	if (from < 0 || from >= WMGetArrayItemCount(lPtr->items)) {
		endDrag(lPtr);
		lPtr->flags.dragEnded = 1;
		redisplay(lPtr);
		return;
	}
	lPtr->dragFrom = from;
	dragMoved(lPtr);
	lPtr->springRow = row;	/* opened: not again until it rests on another */
}

/* the target again where the pointer is, the spring set to the row it would go into */
static void dragMoved(List *lPtr)
{
	int height = (int)lPtr->view->size.height, y = lPtr->dragY;

	dragTarget(lPtr, y < 0 ? 0 : y >= height ? height - 1 : y);
	if (!lPtr->flags.dragInto)
		stopSpring(lPtr);
	else if (lPtr->spring && lPtr->dragTo != lPtr->springRow) {
		stopSpring(lPtr);
		lPtr->springRow = lPtr->dragTo;
		lPtr->springID = WMAddTimerHandler(SPRING_DELAY, springFired, lPtr);
	}
	moveGhost(lPtr);
	redisplay(lPtr);
}

/* the motion of a pressed row: a drag once it moved a few pixels; true while dragging */
static Bool dragMotion(List *lPtr, int x, int y)
{
	int height = (int)lPtr->view->size.height;

	if (!lPtr->flags.dragArmed)
		return False;
	if (!lPtr->flags.dragging) {
		if (abs(y - lPtr->dragStartY) < DRAG_THRESHOLD)
			return False;
		lPtr->flags.dragging = 1;
		stopSelectTimer(lPtr);
		startGhost(lPtr);
	}
	/* past an edge: the list scrolls a row */
	if (y < 0)
		scrollByAmount(lPtr, -1);
	else if (y >= height)
		scrollByAmount(lPtr, 1);
	lPtr->dragX = x;
	lPtr->dragY = y;
	dragMoved(lPtr);
	return True;
}

/* released: the row goes there; true when it was a drag */
static Bool dragRelease(List *lPtr)
{
	Bool was = lPtr->flags.dragging, into = lPtr->flags.dragInto;
	int from = lPtr->dragFrom, to = lPtr->dragTo;

	endDrag(lPtr);
	if (lPtr->flags.dragEnded) {
		lPtr->flags.dragEnded = 0;
		return True;
	}
	if (!was)
		return False;
	redisplay(lPtr);
	if (lPtr->reorder && to >= 0 && (into || (to != from && to != from + 1)))
		lPtr->reorder(lPtr, from, to, into, lPtr->reorderData);
	return True;
}

static void handleActionEvents(WMEvent *event, void *data)
{
	List *lPtr = data;
	int topItem = lPtr->topItem, tmp, height = (int)lPtr->view->size.height;

	switch (event->type) {
	case ButtonRelease:
		if (event->button >= Button4)
			break;
		if (dragRelease(lPtr)) {	/* a row dragged: no selection, no action */
			lPtr->flags.buttonPressed = 0;
			break;
		}
		lPtr->flags.buttonPressed = 0;
		stopSelectTimer(lPtr);
		tmp = getItemIndexAt(lPtr, event->y);
		if (tmp >= 0 && event->button == Button1)
			callAction(lPtr);
		if (!(event->state & ShiftMask) && tmp >= 0)
			lPtr->lastClicked = lPtr->prevItem = tmp;
		break;

	case ButtonPress:
		if (!lPtr->flags.overlay && (lPtr->flags.left ? event->x <= (int)WMWidgetWidth(lPtr->vScroller) :
					     event->x >= WMWidgetView(lPtr->vScroller)->pos.x))
			break;
		if (event->button == Button4 || event->button == Button5) {
			int amount;

			if (event->state & ControlMask)
				amount = lPtr->fullFitLines - (1 - (int)lPtr->flags.dontFitAll) - 1;
			else if (event->state & ShiftMask)
				amount = 1;
			else
				amount = WMAX(1, lPtr->fullFitLines / PAGE_FRACTION);
			scrollByAmount(lPtr, event->button == Button4 ? -amount : amount);
			break;
		}
		if (event->button != Button1)
			break;
		if (lPtr->view->flags.acceptsFocus)
			W_SetFocusOfTopLevel(W_TopLevelOfView(lPtr->view), lPtr->view);
		tmp = getItemIndexAt(lPtr, event->y);
		lPtr->flags.buttonPressed = 1;
		if (tmp >= 0) {
			if (tmp == lPtr->lastClicked && WMIsDoubleClick(event)) {
				WMSelectListItem(lPtr, tmp);
				if (lPtr->doubleAction)
					lPtr->doubleAction(lPtr, lPtr->doubleClientData);
			} else if (!lPtr->flags.allowMultipleSelection) {
				if (event->state & ControlMask)
					toggleItemSelection(lPtr, tmp);
				else
					WMSelectListItem(lPtr, tmp);
			} else if (event->state & ControlMask) {
				toggleItemSelection(lPtr, tmp);
			} else if ((event->state & ShiftMask) && lPtr->lastClicked >= 0 &&
				   WMGetArrayItemCount(lPtr->selectedItems) > 0) {
				WMRange range;

				range.position = lPtr->lastClicked;
				range.count = tmp >= lPtr->lastClicked ? tmp - lPtr->lastClicked + 1 :
					tmp - lPtr->lastClicked - 1;
				WMSetListSelectionToRange(lPtr, range);
			} else {
				WMSetListSelectionToRange(lPtr, wmkrange(tmp, 1));
			}
		}
		if (lPtr->reorder && tmp >= 0 && !(event->state & (ShiftMask | ControlMask))) {
			lPtr->flags.dragArmed = 1;
			lPtr->dragFrom = tmp;
			lPtr->dragStartY = event->y;
			lPtr->dragTo = -1;
		}
		if (!(event->state & ShiftMask) && tmp >= 0)
			lPtr->lastClicked = lPtr->prevItem = tmp;
		break;

	case MotionNotify:
		if (dragMotion(lPtr, event->x, event->y))
			break;
		if (lPtr->selectID && event->y > 0 && event->y < height)
			stopSelectTimer(lPtr);
		if (lPtr->flags.buttonPressed && !lPtr->selectID) {
			if (event->y <= 0) {
				lPtr->selectID = WMAddTimerHandler(SCROLL_DELAY, scrollBackwardSelecting, lPtr);
				break;
			} else if (event->y >= height) {
				lPtr->selectID = WMAddTimerHandler(SCROLL_DELAY, scrollForwardSelecting, lPtr);
				break;
			}
			tmp = getItemIndexAt(lPtr, event->y);
			if (tmp >= 0 && tmp != lPtr->prevItem) {
				if (lPtr->flags.allowMultipleSelection) {
					WMRange range;

					range.position = lPtr->lastClicked;
					range.count = tmp >= lPtr->lastClicked ? tmp - lPtr->lastClicked + 1 :
						tmp - lPtr->lastClicked - 1;
					WMSetListSelectionToRange(lPtr, range);
				} else {
					WMSelectListItem(lPtr, tmp);
				}
			}
			lPtr->prevItem = tmp;
		}
		break;

	case KeyPress:
		handleKey(lPtr, event);
		break;

	case FocusIn:
	case FocusOut:
		redisplay(lPtr);
		break;
	}
	if (lPtr->topItem != topItem)
		WMPostNotificationName(WMListDidScrollNotification, lPtr, NULL);
}

static void didResizeList(W_ViewDelegate *self, WMView *view)
{
	List *lPtr = view->self;

	(void)self;
	if (lPtr->flags.overlay) {
		int in = inset(lPtr);

		WMMoveWidget(lPtr->vScroller, lPtr->flags.left ? in : (int)view->size.width - in - OVERLAY_WIDTH, in);
		WMResizeWidget(lPtr->vScroller, OVERLAY_WIDTH, view->size.height - 2 * (unsigned)in);
	} else {
		WMResizeWidget(lPtr->vScroller, 1, view->size.height - 2);
		WMMoveWidget(lPtr->vScroller, lPtr->flags.left ? 1 : (int)view->size.width - 1 - (int)WMWidgetWidth(lPtr->vScroller), 1);
	}
	updateGeometry(lPtr);
}

static W_ViewDelegate listDelegate = { NULL, NULL, didResizeList, NULL, NULL };

static void handleEvents(WMEvent *event, void *data)
{
	List *lPtr = data;

	if (event->type == DestroyNotify) {
		stopSelectTimer(lPtr);
		stopSpring(lPtr);
		lPtr->ghost = NULL;	/* a child: destroyed with the list */
		if (lPtr->typeaheadID)
			WMDeleteTimerHandler(lPtr->typeaheadID);
		WMRemoveNotificationObserver(lPtr);
		WMFreeArray(lPtr->selectedItems);
		WMFreeArray(lPtr->items);
		if (lPtr->kept)
			WMFreeArray(lPtr->kept);
		wfree(lPtr);
	}
}

/* the scroller where and as the system shows them (ScrollerPosition, ScrollerVisibility) */
static void followSystemScroller(List *lPtr)
{
	WMScreen *scr = lPtr->view->screen;

	lPtr->flags.overlay = W_SCROLLERS_OVERLAY(scr);
	lPtr->flags.left = W_SCROLLERS_LEFT(scr);
	W_SetScrollerShown(lPtr->vScroller, lPtr->flags.overlay, OVERLAY_WIDTH);
	didResizeList(NULL, lPtr->view);
	redisplay(lPtr);
}

static void scrollersChanged(void *observer, WMNotification *n)
{
	(void)n;
	followSystemScroller(observer);
}

WMList *WMCreateList(WMWidget *parent)
{
	List *lPtr = wmalloc(sizeof(List));
	WMScreen *scr = W_VIEW(parent)->screen;

	lPtr->widgetClass = WC_List;
	lPtr->view = W_CreateView(W_VIEW(parent));
	lPtr->view->flags.handlesWheel = lPtr->view->flags.wheelUpDown = 1;
	lPtr->view->scrollBy = touchScroll;
	lPtr->view->scrollData = lPtr;
	lPtr->view->self = lPtr;
	lPtr->view->measure = &measureProcs;
	lPtr->view->delegate = &listDelegate;
	lPtr->view->flags.acceptsFocus = 1;
	lPtr->flags.focusHighlight = 1;
	lPtr->lastClicked = -1;
	lPtr->prevItem = -1;
	lPtr->dragTo = -1;
	lPtr->springRow = -1;
	lPtr->itemHeight = (int)WMFontHeight(scr->normalFont) + 1;
	lPtr->items = WMCreateArrayWithDestructor(4, releaseItem);
	lPtr->selectedItems = WMCreateArray(4);

	WMSetViewPaintProc(lPtr->view, paintList, lPtr);
	WMCreateEventHandler(lPtr->view, StructureNotifyMask, handleEvents, lPtr);
	WMCreateEventHandler(lPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask |
			     KeyPressMask | FocusChangeMask, handleActionEvents, lPtr);

	lPtr->vScroller = WMCreateScroller(lPtr);
	WMMoveWidget(lPtr->vScroller, 1, 1);
	WMSetScrollerArrowsPosition(lPtr->vScroller, WSAMaxEnd);
	WMSetScrollerAction(lPtr->vScroller, vScrollCallBack, lPtr);
	WMMapWidget(lPtr->vScroller);

	W_ResizeView(lPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	followSystemScroller(lPtr);
	WMAddNotificationObserver(scrollersChanged, lPtr, WMScrollerDefaultsDidChangeNotification, scr);
	return lPtr;
}

/* without the sunken border (a sidebar) */
void WMSetListFlat(WMList *lPtr, Bool flag)
{
	lPtr->flags.flat = flag ? 1 : 0;
	didResizeList(NULL, lPtr->view);
	redisplay(lPtr);
}


void WMSetListFirstRowSticky(WMList *lPtr, Bool flag)
{
	lPtr->flags.sticky = flag ? 1 : 0;
	redisplay(lPtr);
}

Bool WMIsListFirstRowStuck(WMList *lPtr)
{
	return stuck(lPtr);
}

/* its longest item (up to about twenty letters, then it scrolls sideways no more: it cuts) beside its
 * scroller, five rows tall: a list usually expands with its column */
static WMSize preferredSize(WMWidget *w)
{
	List *lPtr = (List *)w;
	WMFont *font = lPtr->view->screen->normalFont;
	int widest = 0, cap = WMLettersWidth(font, WMListLetters), i;
	int count = WMGetArrayItemCount(lPtr->items);
	int bar = lPtr->vScroller ? (int)WMWidgetWidth(lPtr->vScroller) : 0;
	WMSize size;

	for (i = 0; i < count; i++) {
		WMListItem *item = WMGetFromArray(lPtr->items, i);

		if (item->text)
			widest = WMAX(widest, WMWidthOfString(font, item->text, (int)strlen(item->text)));
	}
	/* the text inset in its row (LIT_INSET_X each side) and in its cell, the sunken edge around */
	int edge = lPtr->flags.flat ? 0 : 2 * LIST_EDGE;

	size.width = (unsigned)(WMIN(widest, cap) + 2 * (LIT_INSET_X + W_TEXT_INSET) + bar + edge);
	size.height = (unsigned)(WMListVisibleRows * lPtr->itemHeight + edge);
	return size;
}
