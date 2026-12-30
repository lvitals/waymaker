/*
 * wpopupbutton.c -- WMPopUpButton: pop up and pull down menus
 *
 * Pressing the button opens the menu (a popup surface) placed so that the
 * selected item lies over the button; dragging highlights items and
 * releasing over one selects it, as in WINGs. A click that does not move
 * leaves the menu open; the next click picks an item or closes it.
 * Keyboard: Up/Down change the selection, Space/Return open the menu.
 * An item with a pixmap (WMSetMenuItemPixmap) shows it before its title,
 * in the menu and on the button; the titles of the others line up after
 * the room the widest pixmap takes.
 * A menu taller than the window it opens from (on its monitor) shows as
 * many rows as the window holds and scrolls:
 * an arrow at its top or foot where more items lie that way (the pointer
 * held over it scrolls), the wheel or two fingers over it, and the keys,
 * which bring the highlighted item into sight (Page Up/Down, Home/End too).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <math.h>

#define DEFAULT_WIDTH 60
/* where paintPopUpButton puts things, and what W_PopUpButtonPreferredSize counts: the text from the
 * left edge, clear of the indicator by a gap, the indicator from the right edge */
#define TEXT_LEAD 6
#define TEXT_TO_INDICATOR 6
#define INDICATOR_EDGE 4
#define CHEVRON 3	/* the soft look: the half width of the chevrons of the indicator */
#define CHECK_ROOM 18	/* the soft look: a column at the left of the menu for the check of the item chosen */
#define DEFAULT_HEIGHT 20
#define MIN_ROWS 3		/* a scrolling menu: an arrow at each end and an item between */
#define MIN_SPAN_ROWS 10	/* the rows a menu may show from a window shorter than them */
#define WHEEL_ROWS 3		/* rows one notch of the wheel scrolls */
#define AUTOSCROLL_MS 50	/* a row each time while the pointer is over an arrow */
/* what a row of the menu shows when not an item */
#define ROW_UP (-2)
#define ROW_DOWN (-3)

typedef struct W_PopUpButton {
	W_Class widgetClass;
	W_View *view;

	void *clientData;
	WMAction *action;
	char *caption;
	WMArray *items;	/* WMMenuItem* */
	int selectedItemIndex;
	int highlightedItem;
	W_View *menuView;
	int firstItem;		/* the item in the menu's first row (scrolled) */
	int visibleRows;	/* the rows the menu shows: all its items, or as many as fit */
	int autoScroll;		/* -1, 1: the pointer is over an arrow; 0: not */
	int touchRest;		/* what two fingers moved under a row */
	WMHandlerID scrollTimer;
	struct {
		unsigned int pullsDown:1;
		unsigned int enabled:1;
		unsigned int insideMenu:1;
		unsigned int menuOpen:1;
		unsigned int stayOpen:1;	/* opened by a click that did not drag */
		unsigned int dragged:1;
	} flags;
} PopUpButton;

/* the room before the titles: the widest pixmap of the items and a gap, 0 when none has one */
#define IMAGE_GAP 4

static int imageRoom(PopUpButton *bPtr)
{
	int i, count = WMGetArrayItemCount(bPtr->items), widest = 0;

	for (i = 0; i < count; i++) {
		WMPixmap *pix = WMGetMenuItemPixmap(WMGetFromArray(bPtr->items, i));

		if (pix)
			widest = WMAX(widest, (int)WMGetPixmapSize(pix).width);
	}
	return widest ? widest + IMAGE_GAP : 0;
}

static void paintItemImage(WMPainter *p, WMMenuItem *item, int x, int y, int h)
{
	WMPixmap *pix = item ? WMGetMenuItemPixmap(item) : NULL;

	if (pix)
		WMPaintPixmap(p, pix, x, y + (h - (int)WMGetPixmapSize(pix).height) / 2);
}

static void paintPopUpButton(WMView *view, WMPainter *p, void *data)
{
	PopUpButton *bPtr = data;
	WMScreen *scr = view->screen;
	const char *caption = bPtr->caption;
	WMPixmap *indicator;
	WMSize is;
	int w = (int)view->size.width, h = (int)view->size.height, room = imageRoom(bPtr);

	if (!bPtr->flags.pullsDown && bPtr->selectedItemIndex >= 0)
		caption = WMGetPopUpButtonItem(bPtr, bPtr->selectedItemIndex);
	else
		room = 0;
	if (!WMIsColorEqualToColor(scr->control, scr->gray))
		WMPaintFillRect(p, scr->control, 0, 0, (unsigned)w, (unsigned)h);	/* a theme: a shade apart */
	if (scr->look.soft) {
		/* a button's face lit from above */
		uint32_t face = W_ColorToPixel(scr->control);

		W_PaintRoundRect(p, W_MixPixels(face, 0xffffffffu, 0.3), face, 0, 0, w, h,
				 W_BezelRadius(scr, W_BezelPopUp, (unsigned)w, (unsigned)h));
	}
	W_PaintBezel(p, view, W_BezelPopUp, 0, 0, (unsigned)w, (unsigned)h, WRRaised);
	indicator = W_SysPixmap(scr, bPtr->flags.pullsDown ? W_SYSIMG_PULLDOWN_INDICATOR :
				W_SYSIMG_POPUP_INDICATOR);
	is = WMGetPixmapSize(indicator);
	if (room)
		paintItemImage(p, WMGetFromArray(bPtr->items, bPtr->selectedItemIndex), TEXT_LEAD, 0, h);
	if (caption) {
		WMColor *ink = bPtr->flags.enabled ? scr->text : scr->disabledText;
		int textW = w - TEXT_LEAD - room - TEXT_TO_INDICATOR - (int)is.width - INDICATOR_EDGE;
		int textY = (h - (int)WMFontHeight(scr->normalFont)) / 2;

		/* left of the indicator, cut with an ellipsis when it is wider: a caption written from right to left ends beside it */
		WMPainterPushClip(p, 2 * W_RELIEF_LEAD, 2 * W_RELIEF_LEAD, (unsigned)(w - 4 * W_RELIEF_LEAD),
				  (unsigned)(h - 4 * W_RELIEF_LEAD));
		if (WMWidthOfString(scr->normalFont, caption, (int)strlen(caption)) > textW)
			W_PaintFittingString(p, scr->normalFont, ink, TEXT_LEAD + room, textY, textW, caption);
		else
			WMPaintText(p, scr->normalFont, ink, TEXT_LEAD + room, textY, textW, WALeft, False, caption,
				    (int)strlen(caption));
		WMPainterPopClip(p);
	}
	if (scr->look.soft) {
		/* chevrons in the indicator's place: up and down to choose, down to pull */
		WMColor *ink = bPtr->flags.enabled ? scr->text : scr->disabledText;
		double cx = w - is.width / 2.0 - INDICATOR_EDGE, cy = h / 2.0, a = CHEVRON;

		if (!bPtr->flags.pullsDown) {
			WMPaintCapsule(p, ink, cx - a, cy - 1.5, cx, cy - 1.5 - a, 0.7);
			WMPaintCapsule(p, ink, cx, cy - 1.5 - a, cx + a, cy - 1.5, 0.7);
			cy += 1.5;
		} else {
			cy -= a / 2;
		}
		WMPaintCapsule(p, ink, cx - a, cy, cx, cy + a, 0.7);
		WMPaintCapsule(p, ink, cx, cy + a, cx + a, cy, 0.7);
		return;
	}
	WMPaintPixmap(p, indicator, w - (int)is.width - INDICATOR_EDGE, (h - (int)is.height) / 2);
}

/* --- scrolling ------------------------------------------------------- */

static int itemCount(PopUpButton *bPtr)
{
	return WMGetArrayItemCount(bPtr->items);
}

static Bool hasUpArrow(PopUpButton *bPtr)
{
	return bPtr->visibleRows < itemCount(bPtr) && bPtr->firstItem > 0;
}

static Bool hasDownArrow(PopUpButton *bPtr)
{
	return bPtr->visibleRows < itemCount(bPtr) && bPtr->firstItem + bPtr->visibleRows < itemCount(bPtr);
}

/* what row r of the menu shows: the index of an item, ROW_UP or ROW_DOWN */
static int rowContent(PopUpButton *bPtr, int r)
{
	if (r == 0 && hasUpArrow(bPtr))
		return ROW_UP;
	if (r == bPtr->visibleRows - 1 && hasDownArrow(bPtr))
		return ROW_DOWN;
	return bPtr->firstItem + r;
}

static void setFirstItem(PopUpButton *bPtr, int first)
{
	int max = WMAX(0, itemCount(bPtr) - bPtr->visibleRows);

	first = WMAX(0, WMIN(first, max));
	if (first != bPtr->firstItem) {
		bPtr->firstItem = first;
		W_InvalidateView(bPtr->menuView);
	}
}

/* scrolled so that an item shows whole, not under an arrow */
static void revealItem(PopUpButton *bPtr, int index)
{
	int count = itemCount(bPtr), rows = bPtr->visibleRows;

	if (index < 0 || index >= count || rows >= count)
		return;
	if (index < bPtr->firstItem + (hasUpArrow(bPtr) ? 1 : 0))
		setFirstItem(bPtr, index > 0 ? index - 1 : 0);
	else if (index > bPtr->firstItem + rows - 1 - (hasDownArrow(bPtr) ? 1 : 0))
		setFirstItem(bPtr, index - rows + 1 + (index < count - 1 ? 1 : 0));
}

static void paintArrow(WMPainter *p, WMScreen *scr, int index, int y, int width, int itemHeight)
{
	WMPixmap *arrow = W_SysPixmap(scr, index);
	WMSize as = WMGetPixmapSize(arrow);

	if (!scr->look.soft)	/* the soft look: rows without borders */
		WMPaintRelief(p, 0, y, (unsigned)width, (unsigned)itemHeight, WRRaised);
	WMPaintPixmap(p, arrow, (width - (int)as.width) / 2, y + (itemHeight - (int)as.height) / 2);
}

/* the soft look: the menu's column for the check, at the left of its text (a pop up, not a pull down) */
static int checkRoom(PopUpButton *bPtr)
{
	return bPtr->view->screen->look.soft && !bPtr->flags.pullsDown ? CHECK_ROOM : 0;
}

/* a check mark, as the soft look marks the item chosen, centered on cx, cy */
static void paintCheck(WMPainter *p, WMColor *ink, double cx, double cy)
{
	WMPaintCapsule(p, ink, cx - 4, cy, cx - 1.2, cy + 3, 0.9);
	WMPaintCapsule(p, ink, cx - 1.2, cy + 3, cx + 4, cy - 3.5, 0.9);
}

static void paintMenu(WMView *view, WMPainter *p, void *data)
{
	PopUpButton *bPtr = data;
	WMScreen *scr = view->screen;
	int itemHeight = (int)bPtr->view->size.height, width = (int)view->size.width;
	int yo = (itemHeight - (int)WMFontHeight(scr->normalFont)) / 2;
	int r, cr = checkRoom(bPtr), room = imageRoom(bPtr);

	for (r = 0; r < bPtr->visibleRows; r++) {
		int i = rowContent(bPtr, r), y = r * itemHeight;
		WMMenuItem *item;
		const char *title;
		Bool hl;

		if (i == ROW_UP || i == ROW_DOWN) {
			paintArrow(p, scr, i == ROW_UP ? W_SYSIMG_ARROW_UP : W_SYSIMG_ARROW_DOWN, y, width, itemHeight);
			continue;
		}
		item = WMGetFromArray(bPtr->items, i);
		if (item == NULL)
			continue;
		title = WMGetMenuItemTitle(item);
		hl = i == bPtr->highlightedItem && WMGetMenuItemEnabled(item);

		if (WMMenuItemIsSeparator(item)) {
			if (!scr->look.soft)
				WMPaintRelief(p, 0, y, (unsigned)width, (unsigned)itemHeight, WRRaised);
			WMPaintFillRect(p, scr->separator ? scr->separator : scr->darkGray, INDICATOR_EDGE, y + itemHeight / 2,
					(unsigned)(width - 2 * INDICATOR_EDGE), 1);	/* one thin line */
			continue;
		}
		if (scr->look.soft) {
			/* the lit row fills it whole, side to side */
			if (hl)
				WMPaintFillRect(p, scr->selected, 0, y, (unsigned)width, (unsigned)itemHeight);
		} else {
			if (hl)
				WMPaintFillRect(p, scr->selected, W_RELIEF_LEAD, y + W_RELIEF_LEAD, (unsigned)(width - W_RELIEF_SIZE), (unsigned)(itemHeight - W_RELIEF_SIZE));
			WMPaintRelief(p, 0, y, (unsigned)width, (unsigned)itemHeight, WRRaised);
		}
		paintItemImage(p, item, TEXT_LEAD + cr, y, itemHeight);
		if (title) {
			WMPainterPushClip(p, 2 * W_RELIEF_LEAD, y, (unsigned)(width - 4 * W_RELIEF_LEAD), (unsigned)itemHeight);
			WMPaintString(p, scr->normalFont, !WMGetMenuItemEnabled(item) ? scr->disabledText : hl ? scr->selectedText :
				      scr->text, TEXT_LEAD + cr + room, y + yo, title, (int)strlen(title));
			WMPainterPopClip(p);
		}
		if (cr && i == bPtr->selectedItemIndex) {
			paintCheck(p, hl ? scr->selectedText : scr->text, (TEXT_LEAD + cr) / 2.0 + 1, y + itemHeight / 2.0);
		} else if (!bPtr->flags.pullsDown && i == bPtr->selectedItemIndex) {
			WMPixmap *ind = W_SysPixmap(scr, W_SYSIMG_POPUP_INDICATOR);
			WMSize is = WMGetPixmapSize(ind);

			WMPaintPixmap(p, ind, width - (int)is.width - INDICATOR_EDGE, y + (itemHeight - (int)is.height) / 2);
		}
	}
	if (scr->look.soft)
		W_PaintBezel(p, view, W_BezelPanel, 0, 0, view->size.width, view->size.height, WRRaised);
}

/* --- menu ------------------------------------------------------------- */

static void stopAutoScroll(PopUpButton *bPtr)
{
	bPtr->autoScroll = 0;
	if (bPtr->scrollTimer)
		WMDeleteTimerHandler(bPtr->scrollTimer);
	bPtr->scrollTimer = NULL;
}

static void closeMenu(PopUpButton *bPtr)
{
	stopAutoScroll(bPtr);
	if (!bPtr->flags.menuOpen)
		return;
	bPtr->flags.menuOpen = 0;
	bPtr->flags.stayOpen = 0;
	W_UnmapView(bPtr->menuView);
}

/* where the program knows the monitors and places its popups itself (else the compositor does) */
static Bool knowsMonitors(WMScreen *scr)
{
	WMBackend *b = WMScreenBackend(scr);

	return b && b->ops->outputArea;
}

/*
 * The span of the screen the menu keeps to: the window it opens from, so
 * that it never covers more than the window does, and, where the program
 * knows the monitors, its part on the button's monitor. A small window
 * (a dialog) lends it a little more, around the button: MIN_SPAN_ROWS rows.
 * Where the compositor places the popup it slides it into the usable part
 * of the output, where the window is: a menu no taller than it fits whole.
 */
static void menuSpan(PopUpButton *bPtr, WMRect area, int row, int buttonY, int buttonH, int *top, int *bottom)
{
	W_View *win = W_TopLevelOfView(bPtr->view);
	WMScreen *scr = bPtr->view->screen;
	int t = area.pos.y, b = area.pos.y + (int)area.size.height, least;

	if (win) {
		WMPoint wp = WMGetViewScreenPosition(win);

		t = wp.y;
		b = wp.y + W_ScreenLength(win, win->size.height);
		if (knowsMonitors(scr)) {
			t = WMAX(t, area.pos.y);
			b = WMIN(b, area.pos.y + (int)area.size.height);
		}
	}
	least = WMIN(MIN_SPAN_ROWS * row, (int)area.size.height);
	if (b - t < least) {
		/* around the button */
		t = buttonY + buttonH / 2 - least / 2;
		b = t + least;
		if (knowsMonitors(scr)) {
			if (b > area.pos.y + (int)area.size.height) {
				b = area.pos.y + (int)area.size.height;
				t = b - least;
			}
			if (t < area.pos.y) {
				t = area.pos.y;
				b = t + least;
			}
		}
	}
	*top = t;
	*bottom = b;
}

static void openMenu(PopUpButton *bPtr)
{
	int count = itemCount(bPtr), h = (int)bPtr->view->size.height, sh, total, row, rows;
	WMPoint pos = WMGetViewScreenPosition(bPtr->view);
	WMScreen *scr = bPtr->view->screen;
	unsigned width = WMAX(bPtr->view->size.width, preferredSize(bPtr).width);
	WMRect area;
	int y, spanTop, spanBottom;

	if (count == 0 || h <= 0)
		return;
	/* the soft look: the column of the check at the left, out of the button, its text over the button's */
	width += (unsigned)checkRoom(bPtr);
	pos.x -= W_ScreenLength(bPtr->view, (unsigned)checkRoom(bPtr));
	/* as wide as the button, or as its items need when that is more (a button made narrow) */
	W_ResizeView(bPtr->menuView, width, (unsigned)(count * h));
	/* at the zoom of the window (large text): the list as large as the button it opens from;
	 * the screen's coordinates in its pixels (an entry sh high there) */
	bPtr->menuView->ownerView = W_TopLevelOfView(bPtr->view);
	W_FollowOwnerZoom(bPtr->menuView);
	sh = W_ScreenLength(bPtr->view, (unsigned)h);
	/* the monitor of the button: where it is known, else the screen */
	area = WMGetScreenAreaAt(scr, pos.x + W_ScreenLength(bPtr->view, bPtr->view->size.width) / 2, pos.y + sh / 2);
	row = WMAX(1, W_ScreenLength(bPtr->menuView, (unsigned)h));
	menuSpan(bPtr, area, row, pos.y, sh, &spanTop, &spanBottom);
	/* as many rows as the span holds: the others scroll */
	rows = count;
	if (count * row > spanBottom - spanTop)
		rows = WMIN(count, WMAX(MIN_ROWS, (spanBottom - spanTop) / row));
	bPtr->visibleRows = rows;
	bPtr->firstItem = 0;
	bPtr->touchRest = 0;
	bPtr->highlightedItem = bPtr->flags.pullsDown ? -1 : bPtr->selectedItemIndex;
	if (rows < count && bPtr->highlightedItem >= 0) {
		/*
		 * The selected item over the button: whole rows above it as the
		 * span has room for there, and from it down as many as it has below
		 */
		int roomAbove = WMAX(0, (pos.y - spanTop) / row);
		int roomBelow = WMAX(1, (spanBottom - pos.y) / row);
		int above;

		rows = WMIN(rows, WMAX(MIN_ROWS, roomAbove + roomBelow));
		bPtr->visibleRows = rows;
		above = WMAX(rows - roomBelow, WMIN(rows / 2, roomAbove));
		setFirstItem(bPtr, bPtr->highlightedItem - above);
		revealItem(bPtr, bPtr->highlightedItem);
	}
	W_ResizeView(bPtr->menuView, width, (unsigned)(rows * h));
	total = W_ScreenLength(bPtr->menuView, (unsigned)(rows * h));
	if (bPtr->flags.pullsDown || bPtr->selectedItemIndex < 0)
		y = pos.y + (bPtr->flags.pullsDown ? sh : 0);
	else
		y = pos.y - W_ScreenLength(bPtr->view, (unsigned)((bPtr->selectedItemIndex - bPtr->firstItem) * h));
	/*
	 * A menu that scrolls stays in its span (the selected item over the
	 * button when it can). Kept on the monitor of the button, where the
	 * program knows where its windows are. Where the compositor places them
	 * (a popup from its window, xdg_positioner), it slides the menu itself.
	 */
	if (rows < count) {
		if (y + total > spanBottom)
			y = spanBottom - total;
		if (y < spanTop)
			y = spanTop;
	}
	if (knowsMonitors(scr)) {
		int top = area.pos.y, bottom = area.pos.y + (int)area.size.height;
		int wide = W_ScreenLength(bPtr->menuView, bPtr->menuView->size.width), right = area.pos.x + (int)area.size.width;

		if (pos.x + wide > right)
			pos.x = WMAX(area.pos.x, right - wide);
		if (pos.x < area.pos.x)
			pos.x = area.pos.x;	/* the column of the check out of the button, not off the monitor */
		if (y + total > bottom)
			y = bottom - total;
		if (y < top)
			y = top;
	}
	W_MoveView(bPtr->menuView, pos.x, y);
	W_MapView(bPtr->menuView);
	W_InvalidateView(bPtr->menuView);
	bPtr->flags.menuOpen = 1;
}

/* what the row under a point in screen coordinates (pixels of the surfaces) shows: an item,
 * ROW_UP, ROW_DOWN; -1: no row */
static int rowAtRoot(PopUpButton *bPtr, int rx, int ry)
{
	W_View *m = bPtr->menuView;
	int h = (int)bPtr->view->size.height, r;
	double z = W_ViewZoom(m);
	/* in the list's own units, at its zoom */
	int x = (int)floor((rx - m->pos.x) / z), y = (int)floor((ry - m->pos.y) / z);

	if (!bPtr->flags.menuOpen || h <= 0 || x < 0 || y < 0 || x >= (int)m->size.width ||
	    y >= (int)m->size.height)
		return -1;
	r = y / h;
	if (r >= bPtr->visibleRows)
		return -1;
	r = rowContent(bPtr, r);
	return r < itemCount(bPtr) ? r : -1;
}

static void autoScrollStep(void *data)
{
	PopUpButton *bPtr = data;
	int before = bPtr->firstItem;

	bPtr->scrollTimer = NULL;
	if (!bPtr->flags.menuOpen || bPtr->autoScroll == 0)
		return;
	setFirstItem(bPtr, bPtr->firstItem + bPtr->autoScroll);
	/* at the end its arrow is gone: an item in its place, highlighted at the next motion */
	if (bPtr->firstItem == before || (bPtr->autoScroll < 0 ? !hasUpArrow(bPtr) : !hasDownArrow(bPtr))) {
		bPtr->autoScroll = 0;
		return;
	}
	bPtr->scrollTimer = WMAddTimerHandler(AUTOSCROLL_MS, autoScrollStep, bPtr);
}

/* the pointer at a point of the screen: the item under it highlighted, an arrow scrolling; True if it changed */
static Bool trackPointer(PopUpButton *bPtr, int rx, int ry)
{
	int r = rowAtRoot(bPtr, rx, ry), idx = r >= 0 ? r : -1;
	int dir = r == ROW_UP ? -1 : r == ROW_DOWN ? 1 : 0;

	if (dir == 0)
		stopAutoScroll(bPtr);
	else if (bPtr->autoScroll != dir) {
		stopAutoScroll(bPtr);
		bPtr->autoScroll = dir;
		bPtr->scrollTimer = WMAddTimerHandler(AUTOSCROLL_MS, autoScrollStep, bPtr);
	}
	if (idx == bPtr->highlightedItem)
		return False;
	bPtr->highlightedItem = idx;
	W_InvalidateView(bPtr->menuView);
	return True;
}

/* the wheel over the open menu: it scrolls, the item now under the pointer highlighted */
static void wheelMenu(PopUpButton *bPtr, WMEvent *event)
{
	setFirstItem(bPtr, bPtr->firstItem + (event->button == Button4 ? -WHEEL_ROWS : WHEEL_ROWS));
	trackPointer(bPtr, event->x_root, event->y_root);
}

/* two fingers on the open menu (touch.c): dy in the menu's units, a row each item's height */
static Bool touchScrollMenu(W_View *view, int dx, int dy)
{
	PopUpButton *bPtr = view->scrollData;
	int h = (int)bPtr->view->size.height, before = bPtr->firstItem, rows;

	(void)dx;
	if (!bPtr->flags.menuOpen || h <= 0 || dy == 0)
		return False;
	bPtr->touchRest += dy;
	rows = bPtr->touchRest / h;
	bPtr->touchRest -= rows * h;
	setFirstItem(bPtr, bPtr->firstItem + rows);
	return bPtr->firstItem != before || rows == 0;
}

/* the highlight moved by the keys: an enabled item, in sight */
static void moveHighlight(PopUpButton *bPtr, int to)
{
	int count = itemCount(bPtr);

	if (count == 0)
		return;
	to = WMAX(0, WMIN(to, count - 1));
	bPtr->highlightedItem = to;
	revealItem(bPtr, to);
	W_InvalidateView(bPtr->menuView);
}

static void pick(PopUpButton *bPtr, int index)
{
	WMMenuItem *item = WMGetFromArray(bPtr->items, index);

	closeMenu(bPtr);
	if (item == NULL || !WMGetMenuItemEnabled(item) || WMMenuItemIsSeparator(item))
		return;
	if (!bPtr->flags.pullsDown) {
		bPtr->selectedItemIndex = index;
		W_InvalidateView(bPtr->view);
	}
	if (WMGetMenuItemAction(item))
		WMGetMenuItemAction(item)(bPtr, WMGetMenuItemData(item));
	if (bPtr->action)
		bPtr->action(bPtr, bPtr->clientData);
}

/* a click or a release at a point: the item there picked; on an arrow the menu stays open, it scrolls */
static void releaseAt(PopUpButton *bPtr, int rx, int ry)
{
	int r = rowAtRoot(bPtr, rx, ry);

	if (r == ROW_UP || r == ROW_DOWN)
		bPtr->flags.stayOpen = 1;
	else if (r >= 0)
		pick(bPtr, r);
	else
		closeMenu(bPtr);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	PopUpButton *bPtr = data;

	if (!bPtr->flags.enabled)
		return;
	switch (event->type) {
	case ButtonPress:
		if (event->button == Button4 || event->button == Button5) {
			if (bPtr->flags.menuOpen)
				wheelMenu(bPtr, event);
			else if (!bPtr->flags.pullsDown) {
				if (event->button == Button4)
					WMSelectPopUpButtonPreviousItem(bPtr);
				else
					WMSelectPopUpButtonNextItem(bPtr);
			}
			break;
		}
		if (event->button != Button1)
			break;
		if (bPtr->flags.menuOpen && bPtr->flags.stayOpen) {
			/* second click of a click-to-open sequence */
			releaseAt(bPtr, event->x_root, event->y_root);
			break;
		}
		bPtr->flags.dragged = 0;
		openMenu(bPtr);
		break;

	case MotionNotify:
		if (!bPtr->flags.menuOpen)
			break;
		if (trackPointer(bPtr, event->x_root, event->y_root))
			bPtr->flags.dragged = 1;
		break;

	case ButtonRelease:
		if (event->button != Button1 || !bPtr->flags.menuOpen || bPtr->flags.stayOpen)
			break;
		if (!bPtr->flags.dragged) {
			/* a plain click keeps the menu open */
			bPtr->flags.stayOpen = 1;
			break;
		}
		releaseAt(bPtr, event->x_root, event->y_root);
		break;

	case KeyPress:
		switch (event->keysym) {
		case WK_Up:
		case WK_KP_Up:
			if (bPtr->flags.menuOpen) {
				moveHighlight(bPtr, bPtr->highlightedItem > 0 ? bPtr->highlightedItem - 1 : 0);
			} else {
				WMSelectPopUpButtonPreviousItem(bPtr);
			}
			break;
		case WK_Down:
		case WK_KP_Down:
			if (bPtr->flags.menuOpen) {
				moveHighlight(bPtr, bPtr->highlightedItem + 1);
			} else {
				WMSelectPopUpButtonNextItem(bPtr);
			}
			break;
		case WK_Page_Up:
		case WK_Page_Down:
			if (bPtr->flags.menuOpen) {
				int page = WMAX(1, bPtr->visibleRows - 2);

				moveHighlight(bPtr, WMAX(bPtr->highlightedItem, 0) + (event->keysym == WK_Page_Up ? -page : page));
			} else {
				WMRelayToNextResponder(bPtr->view, event);
			}
			break;
		case WK_Home:
		case WK_End:
			if (bPtr->flags.menuOpen)
				moveHighlight(bPtr, event->keysym == WK_Home ? 0 : itemCount(bPtr) - 1);
			else
				WMRelayToNextResponder(bPtr->view, event);
			break;
		case WK_space:
		case WK_Return:
		case WK_KP_Enter:
			if (bPtr->flags.menuOpen) {
				if (bPtr->highlightedItem >= 0)
					pick(bPtr, bPtr->highlightedItem);
				else
					closeMenu(bPtr);
			} else {
				openMenu(bPtr);
				bPtr->flags.stayOpen = 1;
			}
			break;
		case WK_Escape:
			if (bPtr->flags.menuOpen)
				closeMenu(bPtr);
			else
				WMRelayToNextResponder(bPtr->view, event);
			break;
		default:
			WMRelayToNextResponder(bPtr->view, event);
			break;
		}
		break;

	case FocusOut:
		closeMenu(bPtr);
		break;
	}
}

/* clicks on the open menu surface (click-to-open mode) */
static void handleMenuEvents(WMEvent *event, void *data)
{
	PopUpButton *bPtr = data;

	switch (event->type) {
	case MotionNotify:
		trackPointer(bPtr, event->x_root, event->y_root);
		break;
	case ButtonPress:
		if (event->button == Button4 || event->button == Button5)
			wheelMenu(bPtr, event);
		break;
	case ButtonRelease:
		if (event->button == Button1)
			releaseAt(bPtr, event->x_root, event->y_root);
		break;
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	PopUpButton *bPtr = data;

	if (event->type == DestroyNotify) {
		stopAutoScroll(bPtr);
		if (bPtr->menuView) {
			W_View *m = bPtr->menuView;

			/* the screen may have destroyed it already: we hold a reference */
			bPtr->menuView = NULL;
			W_DestroyView(m);
			W_ReleaseView(m);
		}
		WMFreeArray(bPtr->items);
		wfree(bPtr->caption);
		wfree(bPtr);
	} else if (event->type == UnmapNotify) {
		closeMenu(bPtr);
	}
}

static void destroyMenuItem(void *item)
{
	WMDestroyMenuItem(item);
}

WMPopUpButton *WMCreatePopUpButton(WMWidget *parent)
{
	PopUpButton *bPtr = wmalloc(sizeof(PopUpButton));
	WMScreen *scr = W_VIEW(parent)->screen;

	bPtr->widgetClass = WC_PopUpButton;
	bPtr->view = W_CreateView(W_VIEW(parent));
	bPtr->view->self = bPtr;
	bPtr->view->measure = &measureProcs;
	bPtr->view->flags.acceptsFocus = 1;
	bPtr->caption = wstrdup("");
	bPtr->flags.enabled = 1;
	bPtr->items = WMCreateArrayWithDestructor(4, destroyMenuItem);
	bPtr->selectedItemIndex = -1;
	bPtr->highlightedItem = -1;

	WMSetViewPaintProc(bPtr->view, paintPopUpButton, bPtr);
	WMCreateEventHandler(bPtr->view, StructureNotifyMask, handleEvents, bPtr);
	WMCreateEventHandler(bPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask |
			     KeyPressMask | FocusChangeMask, handleActionEvents, bPtr);
	W_ResizeView(bPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);

	bPtr->menuView = W_CreateTopView(scr, WMSurfacePopup);
	W_RetainView(bPtr->menuView);
	bPtr->menuView->level = WMPopUpWindowLevel;
	W_ResizeView(bPtr->menuView, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	WMSetViewPaintProc(bPtr->menuView, paintMenu, bPtr);
	bPtr->menuView->scrollBy = touchScrollMenu;
	bPtr->menuView->scrollData = bPtr;
	WMCreateEventHandler(bPtr->menuView, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | ButtonMotionMask,
			     handleMenuEvents, bPtr);
	return bPtr;
}

void WMSetPopUpButtonAction(WMPopUpButton *bPtr, WMAction *action, void *clientData)
{
	bPtr->action = action;
	bPtr->clientData = clientData;
}

void WMAddPopUpButtonItems(WMPopUpButton *bPtr, const char *const *titles, int count)
{
	int i;

	for (i = 0; i < count; i++)
		WMAddPopUpButtonItem(bPtr, titles[i]);
	W_InvalidateLayout(bPtr->view);
}

void WMSetPopUpButtonPullsDown(WMPopUpButton *bPtr, Bool flag)
{
	bPtr->flags.pullsDown = flag ? 1 : 0;
	if (flag)
		bPtr->selectedItemIndex = -1;
	W_InvalidateView(bPtr->view);
}

WMMenuItem *WMAddPopUpButtonItem(WMPopUpButton *bPtr, const char *title)
{
	return WMInsertPopUpButtonItem(bPtr, -1, title);
}

WMMenuItem *WMInsertPopUpButtonItem(WMPopUpButton *bPtr, int index, const char *title)
{
	WMMenuItem *item = WMCreateMenuItem();

	WMSetMenuItemTitle(item, title);
	if (index < 0 || index > WMGetArrayItemCount(bPtr->items))
		index = WMGetArrayItemCount(bPtr->items);
	WMInsertInArray(bPtr->items, index, item);
	if (bPtr->selectedItemIndex >= index)
		bPtr->selectedItemIndex++;
	W_InvalidateView(bPtr->view);
	W_InvalidateLayout(bPtr->view);
	return item;
}

void WMRemovePopUpButtonItem(WMPopUpButton *bPtr, int index)
{
	if (index < 0 || index >= WMGetArrayItemCount(bPtr->items))
		return;
	WMDeleteFromArray(bPtr->items, index);
	if (bPtr->selectedItemIndex == index)
		bPtr->selectedItemIndex = -1;
	else if (bPtr->selectedItemIndex > index)
		bPtr->selectedItemIndex--;
	W_InvalidateView(bPtr->view);
	W_InvalidateLayout(bPtr->view);
}

void WMSetPopUpButtonItemEnabled(WMPopUpButton *bPtr, int index, Bool flag)
{
	WMMenuItem *item = WMGetFromArray(bPtr->items, index);

	if (item)
		WMSetMenuItemEnabled(item, flag);
}

Bool WMGetPopUpButtonItemEnabled(WMPopUpButton *bPtr, int index)
{
	WMMenuItem *item = WMGetFromArray(bPtr->items, index);

	return item ? WMGetMenuItemEnabled(item) : False;
}

void WMSetPopUpButtonSelectedItem(WMPopUpButton *bPtr, int index)
{
	if (index >= WMGetArrayItemCount(bPtr->items))
		index = -1;
	bPtr->selectedItemIndex = index < 0 ? -1 : index;
	W_InvalidateView(bPtr->view);
}

int WMGetPopUpButtonSelectedItem(WMPopUpButton *bPtr)
{
	return bPtr->flags.pullsDown ? -1 : bPtr->selectedItemIndex;
}

void WMSetPopUpButtonText(WMPopUpButton *bPtr, const char *text)
{
	wfree(bPtr->caption);
	bPtr->caption = text ? wstrdup(text) : NULL;
	W_InvalidateView(bPtr->view);
	W_InvalidateLayout(bPtr->view);
}

char *WMGetPopUpButtonItem(WMPopUpButton *bPtr, int index)
{
	WMMenuItem *item = WMGetFromArray(bPtr->items, index);

	return item ? WMGetMenuItemTitle(item) : NULL;
}

WMMenuItem *WMGetPopUpButtonMenuItem(WMPopUpButton *bPtr, int index)
{
	return WMGetFromArray(bPtr->items, index);
}

int WMGetPopUpButtonNumberOfItems(WMPopUpButton *bPtr)
{
	return WMGetArrayItemCount(bPtr->items);
}

void WMSetPopUpButtonEnabled(WMPopUpButton *bPtr, Bool flag)
{
	bPtr->flags.enabled = flag ? 1 : 0;
	if (!flag)
		closeMenu(bPtr);
	W_InvalidateView(bPtr->view);
}

Bool WMGetPopUpButtonEnabled(WMPopUpButton *bPtr)
{
	return bPtr->flags.enabled;
}

static int selectStep(PopUpButton *bPtr, int step)
{
	int count = WMGetArrayItemCount(bPtr->items), i = bPtr->selectedItemIndex;

	if (bPtr->flags.pullsDown || count == 0)
		return -1;
	for (;;) {
		WMMenuItem *item;

		i += step;
		if (i < 0 || i >= count)
			return -1;
		item = WMGetFromArray(bPtr->items, i);
		if (WMGetMenuItemEnabled(item) && !WMMenuItemIsSeparator(item))
			break;
	}
	bPtr->selectedItemIndex = i;
	W_InvalidateView(bPtr->view);
	if (bPtr->action)
		bPtr->action(bPtr, bPtr->clientData);
	return i;
}

int WMSelectPopUpButtonPreviousItem(WMPopUpButton *bPtr)
{
	return selectStep(bPtr, -1);
}

int WMSelectPopUpButtonNextItem(WMPopUpButton *bPtr)
{
	return selectStep(bPtr, 1);
}

Bool WMIsPopUpButtonMenuVisible(WMPopUpButton *bPtr)
{
	return bPtr->flags.menuOpen;
}

/* the widest of its items (and its caption) beside the indicator */
static WMSize preferredSize(WMWidget *w)
{
	PopUpButton *bPtr = (PopUpButton *)w;
	WMScreen *scr = bPtr->view->screen;
	WMSize is = WMGetPixmapSize(W_SysPixmap(scr, bPtr->flags.pullsDown ? W_SYSIMG_PULLDOWN_INDICATOR :
							   W_SYSIMG_POPUP_INDICATOR));
	int widest = bPtr->caption ? WMWidthOfString(scr->normalFont, bPtr->caption, (int)strlen(bPtr->caption)) : 0;
	int i, count = WMGetArrayItemCount(bPtr->items);
	WMSize size;

	for (i = 0; i < count; i++) {
		const char *t = WMGetPopUpButtonItem(bPtr, i);

		if (t)
			widest = WMAX(widest, WMWidthOfString(scr->normalFont, t, (int)strlen(t)));
	}
	size.width = (unsigned)(TEXT_LEAD + imageRoom(bPtr) + widest + TEXT_TO_INDICATOR + (int)is.width + INDICATOR_EDGE);
	size.height = (unsigned)WMAX((int)WMFontHeight(scr->normalFont) + WMControlPadding,
				     (int)is.height + 2 * INDICATOR_EDGE);
	for (i = 0; i < count; i++) {
		WMPixmap *pix = WMGetMenuItemPixmap(WMGetFromArray(bPtr->items, i));

		if (pix)
			size.height = (unsigned)WMAX((int)size.height, (int)WMGetPixmapSize(pix).height + 4);
	}
	return size;
}
