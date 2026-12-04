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
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

#define DEFAULT_WIDTH 60
/* where paintPopUpButton puts things, and what W_PopUpButtonPreferredSize counts: the text from the
 * left edge, clear of the indicator by a gap, the indicator from the right edge */
#define TEXT_LEAD 6
#define TEXT_TO_INDICATOR 6
#define INDICATOR_EDGE 4
#define DEFAULT_HEIGHT 20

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
	WMPaintRelief(p, 0, 0, (unsigned)w, (unsigned)h, WRRaised);
	indicator = W_SysPixmap(scr, bPtr->flags.pullsDown ? W_SYSIMG_PULLDOWN_INDICATOR :
				W_SYSIMG_POPUP_INDICATOR);
	is = WMGetPixmapSize(indicator);
	if (room)
		paintItemImage(p, WMGetFromArray(bPtr->items, bPtr->selectedItemIndex), TEXT_LEAD, 0, h);
	if (caption) {
		/* left of the indicator: a caption written from right to left ends beside it */
		WMPainterPushClip(p, 2 * W_RELIEF_LEAD, 2 * W_RELIEF_LEAD, (unsigned)(w - 4 * W_RELIEF_LEAD),
				  (unsigned)(h - 4 * W_RELIEF_LEAD));
		WMPaintText(p, scr->normalFont, bPtr->flags.enabled ? scr->text : scr->disabledText, TEXT_LEAD + room,
			    (h - (int)WMFontHeight(scr->normalFont)) / 2,
			    w - TEXT_LEAD - room - TEXT_TO_INDICATOR - (int)is.width - INDICATOR_EDGE, WALeft, False,
			    caption, (int)strlen(caption));
		WMPainterPopClip(p);
	}
	WMPaintPixmap(p, indicator, w - (int)is.width - INDICATOR_EDGE, (h - (int)is.height) / 2);
}

static void paintMenu(WMView *view, WMPainter *p, void *data)
{
	PopUpButton *bPtr = data;
	WMScreen *scr = view->screen;
	int itemHeight = (int)bPtr->view->size.height, width = (int)view->size.width;
	int yo = (itemHeight - (int)WMFontHeight(scr->normalFont)) / 2;
	int i, count = WMGetArrayItemCount(bPtr->items), room = imageRoom(bPtr);

	for (i = 0; i < count; i++) {
		WMMenuItem *item = WMGetFromArray(bPtr->items, i);
		int y = i * itemHeight;
		const char *title = WMGetMenuItemTitle(item);
		Bool hl = i == bPtr->highlightedItem && WMGetMenuItemEnabled(item);

		if (WMMenuItemIsSeparator(item)) {
			WMPaintRelief(p, 0, y, (unsigned)width, (unsigned)itemHeight, WRRaised);
			WMPaintFillRect(p, scr->separator ? scr->separator : scr->darkGray, INDICATOR_EDGE, y + itemHeight / 2,
					(unsigned)(width - 2 * INDICATOR_EDGE), 1);	/* one thin line */
			continue;
		}
		if (hl)
			WMPaintFillRect(p, scr->selected, W_RELIEF_LEAD, y + W_RELIEF_LEAD, (unsigned)(width - W_RELIEF_SIZE), (unsigned)(itemHeight - W_RELIEF_SIZE));
		WMPaintRelief(p, 0, y, (unsigned)width, (unsigned)itemHeight, WRRaised);
		paintItemImage(p, item, TEXT_LEAD, y, itemHeight);
		if (title) {
			WMPainterPushClip(p, 2 * W_RELIEF_LEAD, y, (unsigned)(width - 4 * W_RELIEF_LEAD), (unsigned)itemHeight);
			WMPaintString(p, scr->normalFont, !WMGetMenuItemEnabled(item) ? scr->disabledText : hl ? scr->selectedText :
				      scr->text, TEXT_LEAD + room, y + yo, title, (int)strlen(title));
			WMPainterPopClip(p);
		}
		if (!bPtr->flags.pullsDown && i == bPtr->selectedItemIndex) {
			WMPixmap *ind = W_SysPixmap(scr, W_SYSIMG_POPUP_INDICATOR);
			WMSize is = WMGetPixmapSize(ind);

			WMPaintPixmap(p, ind, width - (int)is.width - INDICATOR_EDGE, y + (itemHeight - (int)is.height) / 2);
		}
	}
}

/* --- menu ------------------------------------------------------------- */

static void closeMenu(PopUpButton *bPtr)
{
	if (!bPtr->flags.menuOpen)
		return;
	bPtr->flags.menuOpen = 0;
	bPtr->flags.stayOpen = 0;
	W_UnmapView(bPtr->menuView);
}

static void openMenu(PopUpButton *bPtr)
{
	int count = WMGetArrayItemCount(bPtr->items), h = (int)bPtr->view->size.height, sh, total;
	WMPoint pos = WMGetViewScreenPosition(bPtr->view);
	WMScreen *scr = bPtr->view->screen;
	int y;

	if (count == 0)
		return;
	/* as wide as the button, or as its items need when that is more (a button made narrow) */
	W_ResizeView(bPtr->menuView, WMAX(bPtr->view->size.width, W_PopUpButtonPreferredSize(bPtr).width), (unsigned)(count * h));
	/* at the zoom of the window (large text): the list as large as the button it opens from;
	 * the screen's coordinates in its pixels (an entry sh high there) */
	bPtr->menuView->ownerView = W_TopLevelOfView(bPtr->view);
	W_FollowOwnerZoom(bPtr->menuView);
	sh = W_ScreenLength(bPtr->view, (unsigned)h);
	total = W_ScreenLength(bPtr->menuView, (unsigned)(count * h));
	if (bPtr->flags.pullsDown || bPtr->selectedItemIndex < 0)
		y = pos.y + (bPtr->flags.pullsDown ? sh : 0);
	else
		y = pos.y - W_ScreenLength(bPtr->view, (unsigned)(bPtr->selectedItemIndex * h));
	/*
	 * Kept on the monitor of the button, where the program knows where its
	 * windows are. Where the compositor places them (a popup from its window,
	 * xdg_positioner), it slides the menu itself: the position here is only
	 * relative to the window, and moving it would take the selected item off
	 * the button.
	 */
	{
		WMBackend *b = WMScreenBackend(scr);

		if (b && b->ops->outputArea) {
			WMRect area = WMGetScreenAreaAt(scr, pos.x + W_ScreenLength(bPtr->view, bPtr->view->size.width) / 2,
							pos.y + sh / 2);
			int top = area.pos.y, bottom = area.pos.y + (int)area.size.height;

			int wide = W_ScreenLength(bPtr->menuView, bPtr->menuView->size.width), right = area.pos.x + (int)area.size.width;

			if (pos.x + wide > right)
				pos.x = WMAX(area.pos.x, right - wide);
			if (y + total > bottom)
				y = bottom - total;
			if (y < top)
				y = top;
		}
	}
	W_MoveView(bPtr->menuView, pos.x, y);
	bPtr->highlightedItem = bPtr->flags.pullsDown ? -1 : bPtr->selectedItemIndex;
	W_MapView(bPtr->menuView);
	W_InvalidateView(bPtr->menuView);
	bPtr->flags.menuOpen = 1;
}

/* item under a point in screen coordinates (pixels of the surfaces), or -1 */
static int itemAtRoot(PopUpButton *bPtr, int rx, int ry)
{
	W_View *m = bPtr->menuView;
	int h = (int)bPtr->view->size.height, i;
	double z = W_ViewZoom(m);
	/* in the list's own units, at its zoom */
	int x = (int)floor((rx - m->pos.x) / z), y = (int)floor((ry - m->pos.y) / z);

	if (!bPtr->flags.menuOpen || h <= 0 || x < 0 || y < 0 || x >= (int)m->size.width ||
	    y >= (int)m->size.height)
		return -1;
	i = y / h;
	return i < WMGetArrayItemCount(bPtr->items) ? i : -1;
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

static void handleActionEvents(WMEvent *event, void *data)
{
	PopUpButton *bPtr = data;
	int idx;

	if (!bPtr->flags.enabled)
		return;
	switch (event->type) {
	case ButtonPress:
		if (event->button == Button4 || event->button == Button5) {
			if (!bPtr->flags.menuOpen && !bPtr->flags.pullsDown) {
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
			idx = itemAtRoot(bPtr, event->x_root, event->y_root);
			if (idx >= 0)
				pick(bPtr, idx);
			else
				closeMenu(bPtr);
			break;
		}
		bPtr->flags.dragged = 0;
		openMenu(bPtr);
		break;

	case MotionNotify:
		if (!bPtr->flags.menuOpen)
			break;
		idx = itemAtRoot(bPtr, event->x_root, event->y_root);
		if (idx != bPtr->highlightedItem) {
			bPtr->flags.dragged = 1;
			bPtr->highlightedItem = idx;
			W_InvalidateView(bPtr->menuView);
		}
		break;

	case ButtonRelease:
		if (event->button != Button1 || !bPtr->flags.menuOpen || bPtr->flags.stayOpen)
			break;
		idx = itemAtRoot(bPtr, event->x_root, event->y_root);
		if (!bPtr->flags.dragged) {
			/* a plain click keeps the menu open */
			bPtr->flags.stayOpen = 1;
			break;
		}
		if (idx >= 0)
			pick(bPtr, idx);
		else
			closeMenu(bPtr);
		break;

	case KeyPress:
		switch (event->keysym) {
		case WK_Up:
		case WK_KP_Up:
			if (bPtr->flags.menuOpen) {
				if (bPtr->highlightedItem > 0)
					bPtr->highlightedItem--;
				W_InvalidateView(bPtr->menuView);
			} else {
				WMSelectPopUpButtonPreviousItem(bPtr);
			}
			break;
		case WK_Down:
		case WK_KP_Down:
			if (bPtr->flags.menuOpen) {
				if (bPtr->highlightedItem < WMGetArrayItemCount(bPtr->items) - 1)
					bPtr->highlightedItem++;
				W_InvalidateView(bPtr->menuView);
			} else {
				WMSelectPopUpButtonNextItem(bPtr);
			}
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
	int idx;

	switch (event->type) {
	case MotionNotify:
		idx = itemAtRoot(bPtr, event->x_root, event->y_root);
		if (idx != bPtr->highlightedItem) {
			bPtr->highlightedItem = idx;
			W_InvalidateView(bPtr->menuView);
		}
		break;
	case ButtonRelease:
		if (event->button == Button1) {
			idx = itemAtRoot(bPtr, event->x_root, event->y_root);
			if (idx >= 0)
				pick(bPtr, idx);
			else
				closeMenu(bPtr);
		}
		break;
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	PopUpButton *bPtr = data;

	if (event->type == DestroyNotify) {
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
	WMCreateEventHandler(bPtr->menuView, ButtonReleaseMask | PointerMotionMask | ButtonMotionMask,
			     handleMenuEvents, bPtr);
	return bPtr;
}

void WMSetPopUpButtonAction(WMPopUpButton *bPtr, WMAction *action, void *clientData)
{
	bPtr->action = action;
	bPtr->clientData = clientData;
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
WMSize W_PopUpButtonPreferredSize(WMWidget *w)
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
