/*
 * wmenueditor.c -- WMMenuEditor: menus edited where they are drawn
 *
 * As the menu editor of Window Maker's WPrefs.app (editmenu.c): the menu
 * shows as it shows on the screen -- the same drawing (wmenu.c), the
 * theme's textures, fonts and colors -- its open submenus to the right of
 * their entries, each one a step further, as Window Maker cascades them.
 * A click chooses an entry (or a title) and opens the submenu it has;
 * pressing an entry and dragging it moves it: a copy of it follows the
 * pointer, its place is left hollow, and a line shows the gap it would go
 * to, in any of the menus shown; let go away from the menus, it stays
 * where it was (the copy fades there to say so); the menus the program
 * says do not take it are dimmed, and the same; resting on an entry with a
 * submenu opens it, its middle drops into it. The program keeps the
 * menus: it is told what was chosen and moved, and makes the menus again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_OPEN 16
#define MARGIN 8
#define DRAG_DISTANCE 5
#define SPRING_DELAY 500	/* ms resting on an entry with a submenu while dragging: it opens */
#define SCROLLER_W 14	/* as the overlay scroller of wterm and of lists */
#define LINE_STEP 40	/* the scrollers' arrows move this much; a page, the view less this */
#define WHEEL_STEP 48	/* a wheel turn */
#define DROP_LINE 4	/* where a dragged entry goes: a line this thick */
#define DROP_CAP 4	/* the line's ends: marks this much taller on each side */
#define GHOST_SHIFT 14	/* the copy carried: this far right of where it was taken, the gap seen beside it */
#define GHOST_OPAQUE 0.9f	/* the copy over a menu: where it is let go it goes */
#define GHOST_FADED 0.45f	/* the copy away from the menus: let go, it goes back */
#define EDGE_SCROLL 16	/* dragged this near an edge: the view scrolls this much */
#define DEFAULT_SIZE 300	/* until it is placed */

typedef struct W_MenuEditor {
	W_Class widgetClass;
	W_View *view;

	WMMenu *open[MAX_OPEN];	/* the root, then each submenu open */
	W_View *views[MAX_OPEN];
	int cx[MAX_OPEN], cy[MAX_OPEN];	/* where each one is in the content (all the menus) */
	int nopen;
	int selMenu, selIndex;	/* chosen: in open[selMenu], an entry or -1 for the title; selMenu -1: none */
	int sx, sy;	/* the content scrolled: the part of it shown */
	int contentW, contentH;
	WMScroller *hs, *vs;	/* over the menus at the edges, shown under the pointer (as wterm's) */

	WMMenuEditorSelectProc *selectProc;
	void *selectData;
	WMMenuEditorMoveProc *moveProc;
	void *moveData;
	WMMenuEditorAcceptProc *acceptProc;
	void *acceptData;

	Bool pressed, dragging, dropInto;
	Bool moving;	/* the move proc told: the menus made again stay as they were seen */
	int pressMenu, pressIndex, pressX, pressY;
	int grabX, grabY;	/* where in the entry it was taken */
	W_View *ghost;	/* the copy of the entry carried, over the menus */
	int dropMenu, dropIndex;	/* the gap (before dropIndex) or the entry (dropInto) */
	WMHandlerID spring;
	int springMenu, springIndex;
} MenuEditor;

static void menuEvents(WMEvent *ev, void *data);
static void paintMenuView(WMView *view, WMPainter *p, void *data);

/* --- the menus shown ---------------------------------------------------------- */

static int indexOf(MenuEditor *e, W_View *v)
{
	int i;

	for (i = 0; i < e->nopen; i++)
		if (e->views[i] == v)
			return i;
	return -1;
}

static void closeFrom(MenuEditor *e, int level)
{
	while (e->nopen > level) {
		int i = --e->nopen;

		W_MenuSetHighlight(e->open[i], -1);
		/* destroyed (its creation reference), then let go by the menu (the last one) */
		W_DestroyView(e->views[i]);
		W_MenuDetachView(e->open[i]);
		e->open[i] = NULL;
		e->views[i] = NULL;
	}
	if (e->selMenu >= e->nopen)
		e->selMenu = -1;
}

/* the scrollers when the menus do not fit: at the system's side, over them (faded in under the pointer) or always shown */
static void updateScrollers(MenuEditor *e)
{
	int W = (int)e->view->size.width, H = (int)e->view->size.height;
	Bool needH = e->contentW > W, needV = e->contentH > H, left = W_SCROLLERS_LEFT(e->view->screen);

	if (e->vs == NULL || e->hs == NULL)
		return;	/* not made yet */
	if (needV) {
		W_MoveView(W_VIEW(e->vs), left ? 0 : W - SCROLLER_W, 0);
		W_ResizeView(W_VIEW(e->vs), SCROLLER_W, (unsigned)(H - (needH ? SCROLLER_W : 0)));
		WMSetScrollerParameters(e->vs, (float)e->sy / (float)(e->contentH - H), (float)H / (float)e->contentH);
		W_MapView(W_VIEW(e->vs));
		W_RaiseView(W_VIEW(e->vs));
	} else {
		W_UnmapView(W_VIEW(e->vs));
	}
	if (needH) {
		W_MoveView(W_VIEW(e->hs), left && needV ? SCROLLER_W : 0, H - SCROLLER_W);
		W_ResizeView(W_VIEW(e->hs), (unsigned)(W - (needV ? SCROLLER_W : 0)), SCROLLER_W);
		WMSetScrollerParameters(e->hs, (float)e->sx / (float)(e->contentW - W), (float)W / (float)e->contentW);
		W_MapView(W_VIEW(e->hs));
		W_RaiseView(W_VIEW(e->hs));
	} else {
		W_UnmapView(W_VIEW(e->hs));
	}
}

/* the part of the menus shown: kept inside them, the menus moved to it */
static void scrollTo(MenuEditor *e, int sx, int sy)
{
	int W = (int)e->view->size.width, H = (int)e->view->size.height, i;

	if (sx > e->contentW - W)
		sx = e->contentW - W;
	if (sy > e->contentH - H)
		sy = e->contentH - H;
	e->sx = sx < 0 ? 0 : sx;
	e->sy = sy < 0 ? 0 : sy;
	for (i = 0; i < e->nopen; i++)
		W_MoveView(e->views[i], e->cx[i] - e->sx, e->cy[i] - e->sy);
	updateScrollers(e);
	W_InvalidateView(e->view);
}

static void scrollBy(MenuEditor *e, int dx, int dy)
{
	scrollTo(e, e->sx + dx, e->sy + dy);
	WMFlashScroller(dx ? e->hs : e->vs);
}

/* a finger drags the menus (touch.c): True if they moved */
static Bool touchScroll(W_View *view, int dx, int dy)
{
	MenuEditor *e = view->scrollData;
	int sx = e->sx, sy = e->sy;

	scrollTo(e, e->sx + dx, e->sy + dy);
	return e->sx != sx || e->sy != sy;
}

/*
 * Each menu beside the entry that opened it, its title level with the
 * entry, as Window Maker opens submenus, in the content the scrollers move
 * over; reveal: scrolled so that the last menu opened shows.
 */
static void place(MenuEditor *e, Bool reveal)
{
	int i, x = MARGIN, W = (int)e->view->size.width, H = (int)e->view->size.height, sx = e->sx, sy = e->sy;

	e->contentW = e->contentH = 0;
	for (i = 0; i < e->nopen; i++) {
		WMMenu *m = e->open[i];
		W_View *v = e->views[i];
		int y;

		W_MenuLayout(m);
		if (i == 0) {
			y = MARGIN;
		} else {
			WMMenu *parent = e->open[i - 1];
			int k;

			for (k = 0; k < WMGetMenuItemCount(parent); k++)
				if (WMGetMenuItemSubmenu(WMGetMenuItemAt(parent, k)) == m)
					break;
			y = e->cy[i - 1] + W_MenuItemTop(parent, k) - W_MenuTitleHeight(m);
			if (y < MARGIN)
				y = MARGIN;
		}
		e->cx[i] = x;
		e->cy[i] = y;
		x += (int)v->size.width + 2;	/* the submenu beside it, as on the screen */
		if (x + MARGIN > e->contentW)
			e->contentW = x + MARGIN;
		if (y + (int)v->size.height + MARGIN > e->contentH)
			e->contentH = y + (int)v->size.height + MARGIN;
	}
	if (reveal && e->nopen > 0) {
		int last = e->nopen - 1, r = e->cx[last] + (int)e->views[last]->size.width + MARGIN;
		int b = e->cy[last] + (int)e->views[last]->size.height + MARGIN;

		if (r - sx > W)
			sx = r - W;
		if (e->cx[last] - MARGIN < sx)
			sx = e->cx[last] - MARGIN;
		/* its title, and as much of it as fits */
		if (b - sy > H)
			sy = b - H;
		if (e->cy[last] - MARGIN < sy)
			sy = e->cy[last] - MARGIN;
	}
	scrollTo(e, sx, sy);
}

static void scrolled(WMWidget *w, void *data)
{
	MenuEditor *e = data;
	WMScroller *s = (WMScroller *)w;
	Bool hor = s == e->hs;
	int range = hor ? e->contentW - (int)e->view->size.width : e->contentH - (int)e->view->size.height;
	int page = hor ? (int)e->view->size.width - LINE_STEP : (int)e->view->size.height - LINE_STEP, d = 0;

	switch (WMGetScrollerHitPart(s)) {
	case WSDecrementLine:
	case WSDecrementWheel:
		d = -LINE_STEP;
		break;
	case WSIncrementLine:
	case WSIncrementWheel:
		d = LINE_STEP;
		break;
	case WSDecrementPage:
		d = -page;
		break;
	case WSIncrementPage:
		d = page;
		break;
	case WSKnob:
	case WSKnobSlot: {
		int to = (int)(WMGetScrollerValue(s) * (float)range + 0.5f);

		if (hor)
			scrollTo(e, to, e->sy);
		else
			scrollTo(e, e->sx, to);
		return;
	}
	default:
		return;
	}
	scrollBy(e, hor ? d : 0, hor ? 0 : d);
}

/* the wheel over the menus or between them: up and down, with Shift left and right */
static void wheel(MenuEditor *e, WMEvent *ev)
{
	int d = ev->button == Button4 ? -WHEEL_STEP : WHEEL_STEP;

	if (ev->state & ShiftMask)
		scrollBy(e, d, 0);
	else
		scrollBy(e, 0, d);
}

static void openMenu(MenuEditor *e, WMMenu *m)
{
	W_View *v;

	if (e->nopen >= MAX_OPEN)
		return;
	v = W_CreateView(e->view);
	e->open[e->nopen] = m;
	e->views[e->nopen] = v;
	e->nopen++;
	v->flags.handlesWheel = 1;
	v->scrollBy = touchScroll;
	v->scrollData = e;
	W_MenuAttachView(m, v);
	/* drawn as on the screen, with the gap of a drag over it */
	WMSetViewPaintProc(v, paintMenuView, e);
	WMCreateEventHandler(v, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, menuEvents, e);
	W_MapView(v);	/* shown with the editor */
}

/* the submenu of an entry of the menu at level shown, those after it closed */
static void openSubmenuOf(MenuEditor *e, int level, int index)
{
	WMMenu *sub = index >= 0 ? WMGetMenuItemSubmenu(WMGetMenuItemAt(e->open[level], index)) : NULL;

	if (level + 1 < e->nopen && e->open[level + 1] == sub)
		return;
	if (sub == NULL && level + 1 >= e->nopen)
		return;	/* nothing to open nor to close: the menus stay where they are scrolled */
	closeFrom(e, level + 1);
	if (sub)
		openMenu(e, sub);
	place(e, sub != NULL);	/* a new submenu: brought into view */
}

/* the entry chosen (or the title) inside the part shown: scrolled as little as it takes */
static void showChosen(MenuEditor *e)
{
	int W = (int)e->view->size.width, H = (int)e->view->size.height, sx = e->sx, sy = e->sy, top, h, left, w;
	WMMenu *m;

	if (e->selMenu < 0 || e->selMenu >= e->nopen)
		return;
	m = e->open[e->selMenu];
	top = e->cy[e->selMenu] + (e->selIndex >= 0 ? W_MenuItemTop(m, e->selIndex) : 0);
	h = e->selIndex >= 0 ? W_MenuItemHeight(m, e->selIndex) : W_MenuTitleHeight(m);
	left = e->cx[e->selMenu];
	w = (int)e->views[e->selMenu]->size.width;
	if (top + h + MARGIN - sy > H)
		sy = top + h + MARGIN - H;
	if (top - MARGIN < sy)
		sy = top - MARGIN;
	if (left + w + MARGIN - sx > W)
		sx = left + w + MARGIN - W;
	if (left - MARGIN < sx)
		sx = left - MARGIN;
	if (sx != e->sx || sy != e->sy)
		scrollTo(e, sx, sy);
}

static void choose(MenuEditor *e, int level, int index, Bool notify)
{
	int i;

	for (i = 0; i < e->nopen; i++)
		W_MenuSetHighlight(e->open[i], -1);
	/* the entries leading to it stay lit, as the path of open submenus on the screen */
	for (i = 0; i < level && i + 1 < e->nopen; i++) {
		int k;

		for (k = 0; k < WMGetMenuItemCount(e->open[i]); k++)
			if (WMGetMenuItemSubmenu(WMGetMenuItemAt(e->open[i], k)) == e->open[i + 1])
				W_MenuSetHighlight(e->open[i], k);
	}
	e->selMenu = level;
	e->selIndex = index;
	if (level >= 0 && index >= 0)
		W_MenuSetHighlight(e->open[level], index);
	if (notify && e->selectProc)
		e->selectProc(e, level >= 0 ? e->open[level] : NULL, index, e->selectData);
}

/* --- dragging -------------------------------------------------------------------- */

static void stopSpring(MenuEditor *e)
{
	if (e->spring) {
		WMDeleteTimerHandler(e->spring);
		e->spring = NULL;
	}
}

static void springOpen(void *data)
{
	MenuEditor *e = data;

	e->spring = NULL;
	if (e->dragging && e->springMenu < e->nopen) {
		openSubmenuOf(e, e->springMenu, e->springIndex);
		if (e->ghost)
			W_RaiseView(e->ghost);
	}
}

/* the menu under a point of the editor, the last (front) one first */
static int menuAtPoint(MenuEditor *e, int x, int y, int *mx, int *my)
{
	int i;

	for (i = e->nopen - 1; i >= 0; i--) {
		W_View *v = e->views[i];

		if (x >= v->pos.x && x < v->pos.x + (int)v->size.width && y >= v->pos.y &&
		    y < v->pos.y + (int)v->size.height) {
			*mx = x - v->pos.x;
			*my = y - v->pos.y;
			return i;
		}
	}
	return -1;
}

/* whether a menu takes the entry dragged (the program's say; any menu without one) */
static Bool takes(MenuEditor *e, WMMenu *to)
{
	if (to == NULL || e->pressMenu >= e->nopen)
		return False;
	return e->acceptProc == NULL ||
	       e->acceptProc(e, e->open[e->pressMenu], e->pressIndex, to, e->acceptData);
}

/* the submenu of an entry, NULL for none */
static WMMenu *submenuAt(WMMenu *m, int index)
{
	return index >= 0 && index < WMGetMenuItemCount(m) ? WMGetMenuItemSubmenu(WMGetMenuItemAt(m, index)) : NULL;
}

/* a pixel of a color at an opacity, premultiplied (as the painter blends them) */
static uint32_t translucent(WMColor *c, unsigned a)
{
	uint32_t px = W_ColorToPixel(c);
	unsigned r = ((px >> 16) & 0xff) * a / 255, g = ((px >> 8) & 0xff) * a / 255, b = (px & 0xff) * a / 255;

	return (uint32_t)a << 24 | r << 16 | g << 8 | b;
}

/* the copy carried: the entry as its menu draws it, framed */
static void paintGhost(WMView *view, WMPainter *p, void *data)
{
	MenuEditor *e = data;
	int ox = p->ox, oy = p->oy, w = (int)view->size.width, h = (int)view->size.height;
	WMMenu *m;

	if (e->pressMenu >= e->nopen)
		return;
	m = e->open[e->pressMenu];
	W_PainterSetOrigin(p, ox, oy - W_MenuItemTop(m, e->pressIndex));
	W_PaintMenu(e->views[e->pressMenu], p, m);
	W_PainterSetOrigin(p, ox, oy);
	WMPaintFillRect(p, view->screen->black, 0, 0, (unsigned)w, 1);
	WMPaintFillRect(p, view->screen->black, 0, h - 1, (unsigned)w, 1);
	WMPaintFillRect(p, view->screen->black, 0, 0, 1, (unsigned)h);
	WMPaintFillRect(p, view->screen->black, w - 1, 0, 1, (unsigned)h);
}

static void moveGhost(MenuEditor *e, int x, int y)
{
	if (e->ghost == NULL)
		return;
	W_MoveView(e->ghost, x - e->grabX + GHOST_SHIFT, y - e->grabY);
	WMSetViewOpacity(e->ghost, e->dropMenu >= 0 ? GHOST_OPAQUE : GHOST_FADED);
	W_RaiseView(e->ghost);	/* over a submenu opened under it */
}

static void startGhost(MenuEditor *e)
{
	W_View *src;
	WMMenu *m;

	if (e->ghost || e->pressMenu >= e->nopen)
		return;
	src = e->views[e->pressMenu];
	m = e->open[e->pressMenu];
	e->grabX = e->pressX - src->pos.x;
	e->grabY = e->pressY - src->pos.y - W_MenuItemTop(m, e->pressIndex);
	e->ghost = W_CreateView(e->view);
	W_ResizeView(e->ghost, src->size.width, (unsigned)W_MenuItemHeight(m, e->pressIndex));
	WMSetViewPaintProc(e->ghost, paintGhost, e);
	W_MapView(e->ghost);
}

static void endGhost(MenuEditor *e)
{
	if (e->ghost == NULL)
		return;
	W_UnmapView(e->ghost);
	W_DestroyView(e->ghost);
	e->ghost = NULL;
	W_InvalidateView(e->view);
}

static void dragOver(MenuEditor *e, int x, int y)
{
	int mx, my, level = menuAtPoint(e, x, y, &mx, &my), idx, top, h;
	WMMenu *m;

	e->dropMenu = -1;
	e->dropInto = False;
	if (level < 0) {
		stopSpring(e);
		W_InvalidateView(e->view);
		return;
	}
	m = e->open[level];
	idx = W_MenuItemAt(m, mx, my);
	if (!takes(e, m)) {
		/* a menu that does not take it: nothing shown, let go there it goes back; resting on
		 * an entry whose submenu does take it opens that */
		WMMenu *sub = submenuAt(m, idx);

		if (sub && takes(e, sub)) {
			if (!e->spring || e->springMenu != level || e->springIndex != idx) {
				stopSpring(e);
				e->springMenu = level;
				e->springIndex = idx;
				e->spring = WMAddTimerHandler(SPRING_DELAY, springOpen, e);
			}
		} else {
			stopSpring(e);
		}
		for (idx = 0; idx < e->nopen; idx++)
			W_InvalidateView(e->views[idx]);
		return;
	}
	if (idx < 0) {
		/* the title: the top of the menu; below the entries: its end */
		idx = my < W_MenuTitleHeight(m) ? 0 : WMGetMenuItemCount(m);
		e->dropMenu = level;
		e->dropIndex = idx;
		stopSpring(e);
		W_InvalidateView(e->views[level]);
		return;
	}
	top = W_MenuItemTop(m, idx);
	h = W_MenuItemHeight(m, idx);
	e->dropMenu = level;
	if (WMGetMenuItemSubmenu(WMGetMenuItemAt(m, idx)) && takes(e, submenuAt(m, idx)) &&
	    my >= top + h / 4 && my < top + h - h / 4 && !(level == e->pressMenu && idx == e->pressIndex)) {
		/* into a submenu; resting there opens it */
		e->dropInto = True;
		e->dropIndex = idx;
		if (!e->spring || e->springMenu != level || e->springIndex != idx) {
			stopSpring(e);
			e->springMenu = level;
			e->springIndex = idx;
			e->spring = WMAddTimerHandler(SPRING_DELAY, springOpen, e);
		}
	} else {
		stopSpring(e);
		e->dropIndex = my < top + h / 2 ? idx : idx + 1;
	}
	for (idx = 0; idx < e->nopen; idx++)
		W_InvalidateView(e->views[idx]);
}

static void dropIt(MenuEditor *e)
{
	WMMenu *from, *to;
	int at;

	stopSpring(e);
	if (e->dropMenu < 0 || e->pressMenu >= e->nopen)
		return;
	from = e->open[e->pressMenu];
	to = e->open[e->dropMenu];
	at = e->dropIndex;
	if (e->dropInto) {
		to = WMGetMenuItemSubmenu(WMGetMenuItemAt(to, e->dropIndex));
		at = WMGetMenuItemCount(to);
	}
	if (!takes(e, to))
		return;
	/* where it is: no move */
	if (to == from && (at == e->pressIndex || at == e->pressIndex + 1))
		return;
	/* a submenu into itself or into one of its own submenus */
	{
		WMMenu *moved = WMGetMenuItemSubmenu(WMGetMenuItemAt(from, e->pressIndex));
		int i;

		for (i = 0; moved && i < e->nopen; i++)
			if (e->open[i] == moved && (to == moved || i <= e->dropMenu))
				return;
	}
	if (e->moveProc) {
		e->moving = True;
		e->moveProc(e, from, e->pressIndex, to, at, e->moveData);
		e->moving = False;
	}
}

/* the gap a dragged entry would go to, over the menu drawn */
static void paintMenuView(WMView *view, WMPainter *p, void *data)
{
	MenuEditor *e = data;
	int level = indexOf(e, view), w = (int)view->size.width;
	WMMenu *m;

	if (level < 0)
		return;
	m = e->open[level];
	W_PaintMenu(view, p, m);
	if (!e->dragging)
		return;
	{
		/* what does not take the entry carried, dimmed: a menu that does not (but its entries
		 * whose submenus do), an entry whose submenu does not in one that does */
		Bool menuTakes = takes(e, m);
		uint32_t dim = translucent(view->screen->gray, 190);
		int i, n = WMGetMenuItemCount(m);

		if (!menuTakes)
			W_PaintBlendRect(p, 0, 0, (unsigned)w, (unsigned)W_MenuTitleHeight(m), dim);
		for (i = 0; i < n; i++) {
			WMMenu *sub = submenuAt(m, i);
			Bool lit = sub ? takes(e, sub) : menuTakes;

			if (!lit && !(level == e->pressMenu && i == e->pressIndex))
				W_PaintBlendRect(p, 0, W_MenuItemTop(m, i), (unsigned)w, (unsigned)W_MenuItemHeight(m, i), dim);
		}
	}
	if (level == e->pressMenu && e->pressIndex < WMGetMenuItemCount(m)) {
		/* the entry carried away: its place hollow */
		int y = W_MenuItemTop(m, e->pressIndex), h = W_MenuItemHeight(m, e->pressIndex);

		W_PaintBlendRect(p, 0, y, (unsigned)w, (unsigned)h, translucent(view->screen->darkGray, 170));
		W_PaintBezel(p, view, W_BezelCard, 0, y, (unsigned)w, (unsigned)h, WRSunken);
	}
	if (e->dropMenu != level)
		return;
	if (e->dropInto) {
		int y = W_MenuItemTop(m, e->dropIndex), h = W_MenuItemHeight(m, e->dropIndex);

		W_PaintBlendRect(p, 0, y, (unsigned)w, (unsigned)h, translucent(view->screen->white, 90));
		WMPaintFillRect(p, view->screen->black, 0, y, (unsigned)w, 2);
		WMPaintFillRect(p, view->screen->black, 0, y + h - 2, (unsigned)w, 2);
		WMPaintFillRect(p, view->screen->black, 0, y, 2, (unsigned)h);
		WMPaintFillRect(p, view->screen->black, w - 2, y, 2, (unsigned)h);
	} else {
		int y = e->dropIndex < WMGetMenuItemCount(m) ? W_MenuItemTop(m, e->dropIndex) :
			(int)view->size.height;

		if (y > (int)view->size.height - DROP_LINE / 2 - DROP_CAP)
			y = (int)view->size.height - DROP_LINE / 2 - DROP_CAP;
		/* a bar, with marks at its ends, outlined in white so it reads on any texture */
		WMPaintFillRect(p, view->screen->white, 0, y - DROP_LINE / 2 - 1, (unsigned)w, DROP_LINE + 2);
		WMPaintFillRect(p, view->screen->white, 0, y - DROP_LINE / 2 - DROP_CAP - 1, 4, DROP_LINE + 2 * DROP_CAP + 2);
		WMPaintFillRect(p, view->screen->white, w - 4, y - DROP_LINE / 2 - DROP_CAP - 1, 4, DROP_LINE + 2 * DROP_CAP + 2);
		WMPaintFillRect(p, view->screen->black, 0, y - DROP_LINE / 2, (unsigned)w, DROP_LINE);
		WMPaintFillRect(p, view->screen->black, 0, y - DROP_LINE / 2 - DROP_CAP, 3, DROP_LINE + 2 * DROP_CAP);
		WMPaintFillRect(p, view->screen->black, w - 3, y - DROP_LINE / 2 - DROP_CAP, 3, DROP_LINE + 2 * DROP_CAP);
	}
}

/* --- events -------------------------------------------------------------------- */

static void menuEvents(WMEvent *ev, void *data)
{
	MenuEditor *e = data;
	int level = indexOf(e, ev->view), x, y, idx;
	WMMenu *m;

	if (level < 0)
		return;
	m = e->open[level];
	x = e->views[level]->pos.x + ev->x;
	y = e->views[level]->pos.y + ev->y;
	switch (ev->type) {
	case ButtonPress:
		if (ev->button == Button4 || ev->button == Button5) {
			wheel(e, ev);
			break;
		}
		if (ev->button != Button1)
			break;
		idx = W_MenuItemAt(m, ev->x, ev->y);
		if (ev->y < W_MenuTitleHeight(m) && ev->y >= 0) {
			closeFrom(e, level + 1);
			place(e, False);
			choose(e, level, -1, True);
			break;
		}
		if (idx < 0)
			break;
		/* its submenu opened on release, as a click: not when it is pressed to be dragged
		 * (the menus would shift under it); the others stay open, it may be dragged to them */
		choose(e, level, idx, True);
		e->pressed = True;
		e->pressMenu = level;
		e->pressIndex = idx;
		e->pressX = x;
		e->pressY = y;
		break;
	case MotionNotify:
		if (!e->pressed)
			break;
		if (!e->dragging && abs(x - e->pressX) + abs(y - e->pressY) < DRAG_DISTANCE)
			break;
		if (!e->dragging) {
			e->dragging = True;
			startGhost(e);
		}
		/* near an edge: the menus scroll under the entry carried */
		if (x < EDGE_SCROLL || x > (int)e->view->size.width - EDGE_SCROLL || y < EDGE_SCROLL || y > (int)e->view->size.height - EDGE_SCROLL) {
			scrollBy(e, x < EDGE_SCROLL ? -EDGE_SCROLL : x > (int)e->view->size.width - EDGE_SCROLL ? EDGE_SCROLL : 0,
				 y < EDGE_SCROLL ? -EDGE_SCROLL : y > (int)e->view->size.height - EDGE_SCROLL ? EDGE_SCROLL : 0);
		}
		dragOver(e, x, y);
		moveGhost(e, x, y);
		break;
	case ButtonRelease:
		if (ev->button != Button1)
			break;
		if (e->dragging) {
			e->dragging = False;
			endGhost(e);
			dropIt(e);
			for (idx = 0; idx < e->nopen; idx++)
				W_InvalidateView(e->views[idx]);
		} else if (e->pressed && e->pressMenu < e->nopen) {
			/* a click: the submenus of other entries closed */
			openSubmenuOf(e, e->pressMenu, e->pressIndex);
			choose(e, e->pressMenu, e->pressIndex, False);
			showChosen(e);
		}
		e->pressed = False;
		stopSpring(e);
		break;
	}
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	place(view->self, False);
}

static W_ViewDelegate editorDelegate = { NULL, NULL, didResize, NULL, NULL };

static void paintEditor(WMView *view, WMPainter *p, void *data)
{
	(void)data;
	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
}

static void editorEvents(WMEvent *ev, void *data)
{
	MenuEditor *e = data;

	if (ev->type == DestroyNotify) {
		WMRemoveNotificationObserver(e);
		stopSpring(e);
		e->ghost = NULL;	/* a child: destroyed with the editor */
		closeFrom(e, 0);
		wfree(e);
	}
}

/* --- the API --------------------------------------------------------------------- */

/* as the system shows them (ScrollerVisibility), as thin either way */
static void scrollerShown(MenuEditor *e, WMScroller *s)
{
	Bool overlay = W_SCROLLERS_OVERLAY(e->view->screen);

	W_SetScrollerShown(s, overlay, SCROLLER_W);
	if (!overlay)
		WMSetScrollerThickness(s, SCROLLER_W);
}

static WMScroller *editorScroller(MenuEditor *e, unsigned w, unsigned h)
{
	WMScroller *s = WMCreateScroller(e);

	W_ResizeView(W_VIEW(s), w, h);	/* its orientation: the longer side */
	scrollerShown(e, s);
	WMSetScrollerAction(s, scrolled, e);
	return s;
}

/* ScrollerPosition, ScrollerVisibility changed (WPrefs) */
static void scrollersChanged(void *observer, WMNotification *n)
{
	MenuEditor *e = observer;

	(void)n;
	scrollerShown(e, e->vs);
	scrollerShown(e, e->hs);
	updateScrollers(e);
}

/* the wheel between the menus */
static void editorInput(WMEvent *ev, void *data)
{
	if (ev->type == ButtonPress && (ev->button == Button4 || ev->button == Button5))
		wheel(data, ev);
}

WMMenuEditor *WMCreateMenuEditor(WMWidget *parent)
{
	MenuEditor *e = wmalloc(sizeof(MenuEditor));

	e->widgetClass = WC_MenuEditor;
	e->view = W_CreateView(W_VIEW(parent));
	e->view->self = e;
	e->view->delegate = &editorDelegate;
	e->selMenu = -1;
	e->dropMenu = -1;
	WMSetViewPaintProc(e->view, paintEditor, e);
	WMCreateEventHandler(e->view, StructureNotifyMask, editorEvents, e);
	WMCreateEventHandler(e->view, ButtonPressMask, editorInput, e);
	e->view->flags.handlesWheel = 1;
	e->view->scrollBy = touchScroll;
	e->view->scrollData = e;
	W_ResizeView(e->view, DEFAULT_SIZE, DEFAULT_SIZE);
	e->vs = editorScroller(e, SCROLLER_W, DEFAULT_SIZE);
	e->hs = editorScroller(e, DEFAULT_SIZE, SCROLLER_W);
	WMAddNotificationObserver(scrollersChanged, e, WMScrollerDefaultsDidChangeNotification, e->view->screen);
	return e;
}

/*
 * The menu shown (its open submenus closed). Set the new one before the old
 * one is destroyed: the editor lets go of the old one's views here.
 */
void WMSetMenuEditorMenu(WMMenuEditor *e, WMMenu *root)
{
	stopSpring(e);
	endGhost(e);
	e->pressed = e->dragging = False;
	closeFrom(e, 0);
	e->selMenu = -1;
	if (!e->moving)	/* made again after a move: scrolled where it was */
		e->sx = e->sy = 0;
	if (root) {
		openMenu(e, root);
	}
	place(e, False);
}

/* the path from the root to a menu: levels filled, their count; 0 when it is not there */
static int pathTo(WMMenu *from, WMMenu *target, WMMenu **path, int depth)
{
	int i;

	if (depth >= MAX_OPEN)
		return 0;
	path[depth] = from;
	if (from == target)
		return depth + 1;
	for (i = 0; i < WMGetMenuItemCount(from); i++) {
		WMMenu *sub = WMGetMenuItemSubmenu(WMGetMenuItemAt(from, i));
		int n;

		if (sub && (n = pathTo(sub, target, path, depth + 1)) > 0)
			return n;
	}
	return 0;
}

/*
 * An entry chosen (index -1: the menu's title), its menu and the menus
 * leading to it opened, the submenu of the entry too. Not told to the
 * select proc.
 */
void WMMenuEditorSelect(WMMenuEditor *e, WMMenu *menu, int index)
{
	WMMenu *path[MAX_OPEN];
	int n, i;

	if (e->nopen == 0 || menu == NULL || (n = pathTo(e->open[0], menu, path, 0)) == 0) {
		closeFrom(e, 1);
		place(e, False);
		choose(e, -1, -1, False);
		return;
	}
	closeFrom(e, 1);
	for (i = 1; i < n; i++)
		openMenu(e, path[i]);
	/* its submenu opened too; not an entry just moved: the menus stay as they were seen,
	 * scrolled only as far as it takes to show it */
	if (!e->moving && index >= 0 && index < WMGetMenuItemCount(menu) &&
	    WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, index))) {
		openMenu(e, WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, index)));
	}
	place(e, !e->moving);
	choose(e, n - 1, index, False);
	showChosen(e);
}

WMMenu *WMGetMenuEditorSelectedMenu(WMMenuEditor *e)
{
	return e->selMenu >= 0 && e->selMenu < e->nopen ? e->open[e->selMenu] : NULL;
}

int WMGetMenuEditorSelectedIndex(WMMenuEditor *e)
{
	return e->selMenu >= 0 ? e->selIndex : -1;
}

int WMGetMenuEditorOpenCount(WMMenuEditor *e)
{
	return e->nopen;
}

void WMSetMenuEditorSelectAction(WMMenuEditor *e, WMMenuEditorSelectProc *proc, void *data)
{
	e->selectProc = proc;
	e->selectData = data;
}

void WMSetMenuEditorMoveAction(WMMenuEditor *e, WMMenuEditorMoveProc *proc, void *data)
{
	e->moveProc = proc;
	e->moveData = data;
}

void WMSetMenuEditorAcceptAction(WMMenuEditor *e, WMMenuEditorAcceptProc *proc, void *data)
{
	e->acceptProc = proc;
	e->acceptData = data;
}

/* the menus drawn again (an entry renamed, an icon changed): laid out and placed again */
void WMMenuEditorRefresh(WMMenuEditor *e)
{
	int i;

	for (i = 0; i < e->nopen; i++)
		W_InvalidateView(e->views[i]);
	place(e, False);
}
