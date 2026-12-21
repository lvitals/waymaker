/*
 * wmenubar.c -- WMMenuBar: the titles of a window's menus in a row
 *
 * Each title opens its WMMenu under it. A click opens one, a click on it
 * again closes it; with one open, the pointer moving onto another title
 * opens that one instead. From the keyboard: Alt and the letter marked in a
 * title ("&File": F), or F10 for the first, open a menu with its first entry
 * chosen; Left and Right go on to the menus beside (WMSetMenuEdgeAction).
 * The letters are underlined only while Alt is held, or while a menu opened
 * from the keyboard is shown.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <ctype.h>

#define PAD_X	9	/* around a title, at each side */
#define PAD_Y	4	/* above and under the titles */

typedef struct {
	char *title;	/* as shown, the '&' taken out */
	int mnemonic;	/* the byte of title marked by '&', -1: none */
	WMMenu *menu;
	Bool enabled;
	int x, width;	/* where the title is, in the bar */
} BarItem;

typedef struct W_MenuBar {
	W_Class widgetClass;
	W_View *view;
	WMArray *items;	/* BarItem* */
	int open;	/* the item whose menu is shown, -1: none */
	int hover;	/* the title under the pointer, -1: none */
	Bool keyboard;	/* opened from the keyboard: its first entry chosen */
	Bool alt;	/* Alt is held: the letters shown */
} MenuBar;

static void openItem(MenuBar *bar, int index, Bool keyboard);

static WMFont *barFont(MenuBar *bar)
{
	return bar->view->screen->normalFont;
}

static BarItem *itemAt(MenuBar *bar, int index)
{
	return index >= 0 && index < WMGetArrayItemCount(bar->items) ? WMGetFromArray(bar->items, index) : NULL;
}

/* the titles placed from the left, each as wide as its text */
static void layoutItems(MenuBar *bar)
{
	WMFont *font = barFont(bar);
	int i, x = 0;
	BarItem *it;

	for (i = 0; (it = itemAt(bar, i)) != NULL; i++) {
		it->x = x;
		it->width = WMWidthOfString(font, it->title, (int)strlen(it->title)) + 2 * PAD_X;
		x += it->width;
	}
}

static int itemAtPoint(MenuBar *bar, int x)
{
	int i;
	BarItem *it;

	for (i = 0; (it = itemAt(bar, i)) != NULL; i++)
		if (x >= it->x && x < it->x + it->width)
			return i;
	return -1;
}

static void paintBar(WMView *view, WMPainter *p, void *data)
{
	MenuBar *bar = data;
	WMScreen *scr = view->screen;
	WMFont *font = barFont(bar);
	int h = (int)view->size.height, ty = (h - (int)WMFontHeight(font)) / 2, i;
	BarItem *it;
	Bool letters = bar->alt || (bar->open >= 0 && bar->keyboard);

	WMPaintFillRect(p, scr->gray, 0, 0, view->size.width, view->size.height);
	/* a line under the bar: the window's content starts there */
	WMPaintFillRect(p, scr->darkGray, 0, h - 1, view->size.width, 1);
	for (i = 0; (it = itemAt(bar, i)) != NULL; i++) {
		WMColor *ink = !it->enabled ? scr->darkGray : scr->text;

		if (i == bar->open) {
			WMPaintFillRect(p, scr->selected, it->x, 0, (unsigned)it->width, (unsigned)(h - 1));
			ink = scr->selectedText;
		} else if (i == bar->hover && it->enabled) {
			WMPaintFillRect(p, scr->white, it->x, 0, (unsigned)it->width, (unsigned)(h - 1));
		}
		WMPaintString(p, font, ink, it->x + PAD_X, ty, it->title, (int)strlen(it->title));
		if (it->mnemonic >= 0 && letters) {
			int ux = it->x + PAD_X + WMWidthOfString(font, it->title, it->mnemonic);
			int uw = WMWidthOfString(font, it->title + it->mnemonic, 1);

			WMPaintFillRect(p, ink, ux, ty + WMFontAscent(font) + 1, (unsigned)uw, 1);
		}
	}
}

/* the menu shown closed (by a choice, Escape, a click elsewhere): no title open */
static void menuClosed(WMMenu *menu, void *data)
{
	MenuBar *bar = data;
	BarItem *it = itemAt(bar, bar->open);

	if (it && it->menu == menu) {
		bar->open = -1;
		/* the menu had the keys: Alt let go there was not seen */
		bar->alt = False;
		W_InvalidateView(bar->view);
	}
}

/* Left, Right past the edges of the menu shown: the menu beside, from the keyboard */
static void menuEdge(WMMenu *menu, int direction, void *data)
{
	MenuBar *bar = data;
	int n = WMGetArrayItemCount(bar->items), i = bar->open, k;
	BarItem *it = itemAt(bar, i);

	if (it == NULL || it->menu != menu || n < 2)
		return;
	for (k = 1; k < n; k++) {
		int j = ((i + direction * k) % n + n) % n;
		BarItem *next = itemAt(bar, j);

		if (next->enabled) {
			openItem(bar, j, True);
			return;
		}
	}
}

static void closeOpen(MenuBar *bar)
{
	BarItem *it = itemAt(bar, bar->open);

	bar->open = -1;
	if (it && WMIsMenuVisible(it->menu))
		WMCloseMenu(it->menu);
	W_InvalidateView(bar->view);
}

static void openItem(MenuBar *bar, int index, Bool keyboard)
{
	BarItem *it = itemAt(bar, index);
	WMPoint at;

	if (it == NULL || !it->enabled)
		return;
	if (bar->open == index && WMIsMenuVisible(it->menu))
		return;
	closeOpen(bar);
	bar->open = index;
	bar->keyboard = keyboard;
	W_InvalidateView(bar->view);
	/* under the title, on the screen: the bar's units at the zoom of its window */
	at = WMGetViewScreenPosition(bar->view);
	at.x += W_ScreenLength(bar->view, (unsigned)it->x);
	at.y += W_ScreenLength(bar->view, bar->view->size.height);
	if (keyboard)
		WMPopUpMenuForKeyboard(it->menu, bar->view, at.x, at.y);
	else
		WMPopUpMenuFromView(it->menu, bar->view, at.x, at.y);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	MenuBar *bar = data;
	int i;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1)
			break;
		i = itemAtPoint(bar, event->x);
		if (i >= 0 && i == bar->open)
			closeOpen(bar);
		else if (i >= 0)
			openItem(bar, i, False);
		break;
	case MotionNotify:
		i = itemAtPoint(bar, event->x);
		/* with a menu open, the one under the pointer instead */
		if (bar->open >= 0 && i >= 0 && i != bar->open)
			openItem(bar, i, bar->keyboard);
		if (i != bar->hover) {
			bar->hover = i;
			W_InvalidateView(bar->view);
		}
		break;
	case LeaveNotify:
		if (bar->hover >= 0) {
			bar->hover = -1;
			W_InvalidateView(bar->view);
		}
		break;
	}
}

static void freeItem(void *data)
{
	BarItem *it = data;

	wfree(it->title);
	wfree(it);
}

static void handleEvents(WMEvent *event, void *data)
{
	MenuBar *bar = data;

	if (event->type == DestroyNotify) {
		WMFreeArray(bar->items);
		wfree(bar);
	}
}

WMMenuBar *WMCreateMenuBar(WMWidget *parent)
{
	MenuBar *bar = wmalloc(sizeof(MenuBar));
	WMFont *font;

	bar->widgetClass = WC_MenuBar;
	bar->view = W_CreateView(W_VIEW(parent));
	bar->view->self = bar;
	bar->view->measure = &measureProcs;
	bar->items = WMCreateArrayWithDestructor(4, freeItem);
	bar->open = -1;
	bar->hover = -1;
	WMSetViewPaintProc(bar->view, paintBar, bar);
	WMCreateEventHandler(bar->view, StructureNotifyMask, handleEvents, bar);
	WMCreateEventHandler(bar->view, ButtonPressMask | PointerMotionMask | LeaveWindowMask,
			     handleActionEvents, bar);
	font = barFont(bar);
	W_ResizeView(bar->view, W_VIEW(parent)->size.width, WMFontHeight(font) + 2 * PAD_Y + 1);
	return bar;
}

void WMAddMenuBarMenu(WMMenuBar *bar, const char *title, WMMenu *menu)
{
	BarItem *it = wmalloc(sizeof(BarItem));
	const char *amp = strchr(title, '&');

	it->title = wmalloc(strlen(title) + 1);
	it->mnemonic = -1;
	if (amp && amp[1]) {
		size_t n = (size_t)(amp - title);

		memcpy(it->title, title, n);
		strcpy(it->title + n, amp + 1);
		it->mnemonic = (int)n;
	} else {
		strcpy(it->title, title);
	}
	it->menu = menu;
	it->enabled = True;
	WMSetMenuCloseAction(menu, menuClosed, bar);
	WMSetMenuEdgeAction(menu, menuEdge, bar);
	WMAddToArray(bar->items, it);
	layoutItems(bar);
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

int WMGetMenuBarMenuCount(WMMenuBar *bar)
{
	return WMGetArrayItemCount(bar->items);
}

WMMenu *WMGetMenuBarMenuAt(WMMenuBar *bar, int index)
{
	BarItem *it = itemAt(bar, index);

	return it ? it->menu : NULL;
}

void WMSetMenuBarMenuEnabled(WMMenuBar *bar, int index, Bool flag)
{
	BarItem *it = itemAt(bar, index);

	if (it == NULL || it->enabled == flag)
		return;
	it->enabled = flag;
	if (!flag && bar->open == index)
		closeOpen(bar);
	W_InvalidateView(bar->view);
}

void WMOpenMenuBarMenu(WMMenuBar *bar, int index, Bool keyboard)
{
	openItem(bar, index, keyboard);
}

int WMGetMenuBarOpenMenu(WMMenuBar *bar)
{
	return bar->open;
}

Bool WMMenuBarHandleKey(WMMenuBar *bar, WMEvent *event)
{
	int i;
	BarItem *it;
	Bool alt;

	/* Alt held or let go (the keyboard gone elsewhere: let go) */
	if (event->type == FocusOut)
		alt = False;
	else if (event->type != KeyPress && event->type != KeyRelease)
		return False;
	else if (event->keysym == WK_Alt_L || event->keysym == WK_Alt_R)
		alt = event->type == KeyPress;
	else
		alt = (event->state & Mod1Mask) != 0;
	if (alt != bar->alt) {
		bar->alt = alt;
		W_InvalidateView(bar->view);
	}
	if (event->type != KeyPress)
		return False;
	if (event->keysym == WK_F10 && !(event->state & (ShiftMask | ControlMask | Mod1Mask))) {
		for (i = 0; (it = itemAt(bar, i)) != NULL; i++)
			if (it->enabled) {
				openItem(bar, i, True);
				return True;
			}
		return False;
	}
	if ((event->state & (Mod1Mask | ControlMask)) != Mod1Mask || event->keysym >= 0x80)
		return False;
	for (i = 0; (it = itemAt(bar, i)) != NULL; i++) {
		int c;

		if (it->mnemonic < 0 || !it->enabled)
			continue;
		c = (unsigned char)it->title[it->mnemonic];
		if (tolower(c) == tolower((int)event->keysym)) {
			openItem(bar, i, True);
			return True;
		}
	}
	return False;
}

static WMSize preferredSize(WMWidget *w)
{
	MenuBar *bar = (MenuBar *)w;
	BarItem *last = itemAt(bar, WMGetArrayItemCount(bar->items) - 1);
	WMSize size;

	size.width = last ? (unsigned)(last->x + last->width) : 0;
	size.height = WMFontHeight(barFont(bar)) + 2 * PAD_Y + 1;
	return size;
}
