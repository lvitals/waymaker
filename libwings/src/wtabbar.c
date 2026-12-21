/*
 * wtabbar.c -- WMTabBar: the tabs of the documents a window has open, in a
 * row over them
 *
 * Each tab: its icon, its title (a detail after it, dimmer: what tells two
 * of one name apart) and its close button; a changed one shows a dot
 * there until the pointer comes over it.  The one selected is drawn in the
 * base colour, joined to what it shows under it; the others in the face,
 * apart by thin lines.  A click selects a tab, the close button (or the
 * middle button) asks to close it, a tab dragged along the row moves in
 * it.  Too many for the width: the row scrolls (the wheel), the one
 * selected kept in sight, a thin bar under them saying where it is.  A
 * tab may have a tip of its own, shown in a balloon while the pointer
 * rests on it (a document's whole path).
 *
 * The bar does not close a tab itself: the program is asked (it may have
 * to save first) and removes it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <stdlib.h>

#define PAD_L	10	/* before the icon */
#define PAD_R	6	/* after the close button */
#define GAP	6	/* between the parts of a tab */
#define ICON	16
#define CLOSE	20	/* the close button's square */
#define PAD_Y	5	/* above and under the text */
#define TITLE_MAX 260	/* a longer title (and detail) ends in an ellipsis */
#define DRAG_START 5	/* the pointer moved this far: the tab dragged */
#define WHEEL_STEP 48
#define SCROLL_H 3	/* the bar saying where the row is scrolled */

typedef struct {
	char *title, *detail, *tip;
	WMPixmap *icon;
	void *data;
	Bool modified;
	int x, width;	/* in the row, before it is scrolled */
} TabItem;

typedef struct W_TabBar {
	W_Class widgetClass;
	W_View *view;
	TabItem **items;
	int count, cap;
	int selected;	/* -1: none */
	int hover;	/* the tab under the pointer, -1: none */
	Bool hoverClose;	/* on its close button */
	int pressed;	/* the close button pressed (released on it: closed), -1: none */
	int scroll;	/* the row moved left this far */
	int dragging;	/* the tab dragged, -1: none */
	int grabX;	/* where it was taken, in the tab */
	int pressX, dragX;	/* the press; the tab's left edge as it is dragged */
	Bool armed;	/* a tab pressed: dragged once the pointer moves far enough */
	WMFont *font;
	WMTabBarAction *action, *closeAction;
	void *actionData, *closeData;
	WMTabBarMoveAction *moveAction;
	void *moveData;
} TabBar;

static WMFont *barFont(TabBar *bar)
{
	return bar->font ? bar->font : bar->view->screen->normalFont;
}

static TabItem *itemAt(TabBar *bar, int index)
{
	return index >= 0 && index < bar->count ? bar->items[index] : NULL;
}

static int textWidth(WMFont *font, const char *s)
{
	return s && *s ? WMWidthOfString(font, s, (int)strlen(s)) : 0;
}

static int rowWidth(TabBar *bar)
{
	TabItem *last = itemAt(bar, bar->count - 1);

	return last ? last->x + last->width : 0;
}

static int maxScroll(TabBar *bar)
{
	int over = rowWidth(bar) - (int)bar->view->size.width;

	return over > 0 ? over : 0;
}

static void clampScroll(TabBar *bar)
{
	int max = maxScroll(bar);

	if (bar->scroll > max)
		bar->scroll = max;
	if (bar->scroll < 0)
		bar->scroll = 0;
}

/* each tab as wide as what it shows (its title, its detail at most
 * TITLE_MAX), from the left */
static void layoutItems(TabBar *bar)
{
	WMFont *font = barFont(bar);
	int i, x = 0, tw;
	TabItem *it;

	for (i = 0; i < bar->count; i++) {
		it = bar->items[i];
		tw = textWidth(font, it->title);
		if (it->detail && *it->detail)
			tw += GAP + textWidth(font, it->detail);
		if (tw > TITLE_MAX)
			tw = TITLE_MAX;
		it->x = x;
		it->width = PAD_L + ICON + GAP + tw + GAP + CLOSE + PAD_R;
		x += it->width;
	}
	clampScroll(bar);
}

/* the selected tab in sight, all of it */
static void showSelected(TabBar *bar)
{
	TabItem *it = itemAt(bar, bar->selected);
	int w = (int)bar->view->size.width;

	if (it == NULL)
		return;
	if (it->x < bar->scroll)
		bar->scroll = it->x;
	else if (it->x + it->width > bar->scroll + w)
		bar->scroll = it->x + it->width - w;
	clampScroll(bar);
}

/* the tab at x of the view (-1: none); *onClose: on its close button */
static int itemAtPoint(TabBar *bar, int x, int y, Bool *onClose)
{
	int i, h = (int)bar->view->size.height, cx, cy;
	TabItem *it;

	*onClose = False;
	x += bar->scroll;
	for (i = 0; i < bar->count; i++) {
		it = bar->items[i];
		if (x < it->x || x >= it->x + it->width)
			continue;
		cx = it->x + it->width - PAD_R - CLOSE;
		cy = (h - CLOSE) / 2;
		*onClose = x >= cx && x < cx + CLOSE && y >= cy && y < cy + CLOSE;
		return i;
	}
	return -1;
}

/* s in w at most, ended by an ellipsis when it is longer: its width */
static int paintFitting(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *s)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	int len = (int)strlen(s), fit = 0, i = 0, ew;
	char *line;

	if (w <= 0 || len == 0)
		return 0;
	if (WMWidthOfString(font, s, len) <= w) {
		WMPaintString(p, font, color, x, y, s, len);
		return WMWidthOfString(font, s, len);
	}
	ew = WMWidthOfString(font, ellipsis, 3);
	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(s + i, (size_t)(len - i), &cp);

		if (n <= 0 || WMWidthOfString(font, s, i + n) > w - ew)
			break;
		i += n;
		fit = i;
	}
	line = wmalloc((size_t)fit + 4);
	memcpy(line, s, (size_t)fit);
	memcpy(line + fit, ellipsis, 4);
	WMPaintString(p, font, color, x, y, line, fit + 3);
	wfree(line);
	return WMWidthOfString(font, s, fit) + ew;
}

/* a colour over the face, a little of the text's in it (the pointer over a tab, its close button) */
static WMColor *tint(WMScreen *scr, unsigned short alpha)
{
	return WMCreateRGBAColor(scr, WMRedComponentOfColor(scr->text), WMGreenComponentOfColor(scr->text),
				 WMBlueComponentOfColor(scr->text), alpha, False);
}

static void paintItem(TabBar *bar, WMPainter *p, int i, int x)
{
	WMScreen *scr = bar->view->screen;
	WMFont *font = barFont(bar);
	TabItem *it = bar->items[i];
	int h = (int)bar->view->size.height, fh = (int)WMFontHeight(font), ty = (h - fh) / 2;
	int tx = x + PAD_L + ICON + GAP, tw = it->width - PAD_L - ICON - GAP - GAP - CLOSE - PAD_R;
	int cx = x + it->width - PAD_R - CLOSE, cy = (h - CLOSE) / 2, used;
	Bool selected = i == bar->selected, over = i == bar->hover;
	WMColor *ink = selected ? scr->text : (scr->secondaryText ? scr->secondaryText : scr->text);
	WMColor *dim = scr->secondaryText ? scr->secondaryText : scr->disabledText;

	if (selected) {
		WMPaintFillRect(p, scr->base, x, 0, (unsigned)it->width, (unsigned)h);
	} else {
		WMPaintFillRect(p, bar->view->backColor, x, 0, (unsigned)it->width, (unsigned)h);
		if (over && bar->dragging < 0) {
			WMColor *c = tint(scr, 0x0c00);

			WMPaintFillRect(p, c, x, 0, (unsigned)it->width, (unsigned)h);
			WMReleaseColor(c);
		}
		/* the line under the row: not under the one selected */
		WMPaintFillRect(p, scr->separator, x, h - 1, (unsigned)it->width, 1);
	}
	/* a thin line at its right: the tabs apart */
	WMPaintFillRect(p, scr->separator, x + it->width - 1, 0, 1, (unsigned)(selected ? h : h - 1));
	if (it->icon) {
		WMSize s = WMGetPixmapSize(it->icon);

		WMPaintPixmap(p, it->icon, x + PAD_L + (ICON - (int)s.width) / 2, (h - (int)s.height) / 2);
	}
	used = paintFitting(p, font, ink, tx, ty, tw, it->title);
	if (it->detail && *it->detail && used + GAP < tw)
		paintFitting(p, font, dim, tx + used + GAP, ty, tw - used - GAP, it->detail);
	/* the close button: on the one selected and under the pointer; a dot
	 * on a changed one, the button when the pointer is over it */
	if (selected || over || it->modified) {
		double mx = cx + CLOSE / 2.0, my = cy + CLOSE / 2.0, r = 4;

		if (over && bar->hoverClose) {
			WMColor *c = tint(scr, i == bar->pressed ? 0x3000 : 0x1c00);

			WMPaintCapsule(p, c, mx, my, mx, my, CLOSE / 2.0);
			WMReleaseColor(c);
		}
		if (it->modified && !(over && bar->hoverClose)) {
			WMPaintCapsule(p, ink, mx, my, mx, my, r);
		} else {
			WMPaintCapsule(p, ink, mx - r, my - r, mx + r, my + r, 0.65);
			WMPaintCapsule(p, ink, mx - r, my + r, mx + r, my - r, 0.65);
		}
	}
}

static void paintBar(WMView *view, WMPainter *p, void *data)
{
	TabBar *bar = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height, i, row = rowWidth(bar);

	WMPaintFillRect(p, view->backColor, 0, 0, (unsigned)w, (unsigned)h);
	if (row - bar->scroll < w)	/* the line under the row, past its last tab */
		WMPaintFillRect(p, scr->separator, row - bar->scroll, h - 1, (unsigned)(w - row + bar->scroll), 1);
	for (i = 0; i < bar->count; i++)
		if (i != bar->dragging)
			paintItem(bar, p, i, bar->items[i]->x - bar->scroll);
	if (bar->dragging >= 0)	/* over the others, where the pointer has it */
		paintItem(bar, p, bar->dragging, bar->dragX - bar->scroll);
	if (row > w) {	/* where the row is scrolled */
		WMColor *c = tint(scr, 0x3000);
		int kw = w * w / row, kx = (int)((long)bar->scroll * (w - kw) / (row - w));

		WMPaintFillRect(p, c, kx, h - SCROLL_H, (unsigned)kw, SCROLL_H);
		WMReleaseColor(c);
	}
}

/* the balloon of the tab under the pointer (none: no balloon), shown
 * after the delay of balloons when it changes */
static void setTip(TabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);
	const char *tip = it && bar->dragging < 0 ? it->tip : NULL;
	const char *was = bar->view->balloonText;

	if ((tip == NULL && was == NULL) || (tip && was && strcmp(tip, was) == 0))
		return;
	W_BalloonHandleLeaveView(bar->view);
	WMSetBalloonTextForView(tip, bar->view);
	if (tip)
		W_BalloonHandleEnterView(bar->view);
}

static void setHover(TabBar *bar, int index, Bool onClose)
{
	if (index != bar->hover)
		setTip(bar, index);
	if (index == bar->hover && onClose == bar->hoverClose)
		return;
	bar->hover = index;
	bar->hoverClose = onClose;
	W_InvalidateView(bar->view);
}

/* the tab dragged to x: it takes the place of those it passes the middle of */
static void dragTo(TabBar *bar, int x)
{
	TabItem *it = bar->items[bar->dragging];
	int from = bar->dragging, to = from, mid;

	bar->dragX = x + bar->scroll - bar->grabX;
	if (bar->dragX < 0)
		bar->dragX = 0;
	if (bar->dragX > rowWidth(bar) - it->width)
		bar->dragX = rowWidth(bar) - it->width;
	mid = bar->dragX + it->width / 2;
	while (to > 0 && mid < bar->items[to - 1]->x + bar->items[to - 1]->width / 2)
		to--;
	while (to < bar->count - 1 && mid > bar->items[to + 1]->x + bar->items[to + 1]->width / 2)
		to++;
	if (to != from) {
		WMMoveTabBarItem(bar, from, to);
		bar->dragging = to;
		if (bar->moveAction)
			bar->moveAction(bar, from, to, bar->moveData);
	}
	W_InvalidateView(bar->view);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	TabBar *bar = data;
	Bool onClose;
	int i;

	switch (event->type) {
	case ButtonPress:
		if (event->button == Button4 || event->button == Button6 || event->button == Button5 ||
		    event->button == Button7) {
			bar->scroll += event->button == Button4 || event->button == Button6 ? -WHEEL_STEP : WHEEL_STEP;
			clampScroll(bar);
			W_InvalidateView(bar->view);
			i = itemAtPoint(bar, event->x, event->y, &onClose);
			setHover(bar, i, onClose);
			break;
		}
		i = itemAtPoint(bar, event->x, event->y, &onClose);
		W_BalloonHandleLeaveView(bar->view);	/* a click: the balloon goes */
		if (i < 0)
			break;
		if (event->button == Button2) {
			if (bar->closeAction)
				bar->closeAction(bar, i, bar->closeData);
		} else if (event->button == Button1 && onClose) {
			bar->pressed = i;
			W_InvalidateView(bar->view);
		} else if (event->button == Button1) {
			bar->armed = True;
			bar->pressX = event->x;
			bar->grabX = event->x + bar->scroll - bar->items[i]->x;
			if (i != bar->selected) {
				WMSelectTabBarItem(bar, i);
				if (bar->action)
					bar->action(bar, i, bar->actionData);
			}
		}
		break;
	case ButtonRelease:
		if (event->button != Button1)
			break;
		i = itemAtPoint(bar, event->x, event->y, &onClose);
		if (bar->pressed >= 0) {
			int was = bar->pressed;

			bar->pressed = -1;
			W_InvalidateView(bar->view);
			if (i == was && onClose && bar->closeAction)
				bar->closeAction(bar, i, bar->closeData);
		}
		if (bar->dragging >= 0) {
			bar->dragging = -1;
			showSelected(bar);
			W_InvalidateView(bar->view);
		}
		bar->armed = False;
		i = itemAtPoint(bar, event->x, event->y, &onClose);
		setHover(bar, i, onClose);
		break;
	case MotionNotify:
		if (bar->armed && (event->state & Button1Mask) && bar->dragging < 0 &&
		    abs(event->x - bar->pressX) >= DRAG_START && bar->count > 1 && bar->selected >= 0)
			bar->dragging = bar->selected;
		if (bar->dragging >= 0) {
			dragTo(bar, event->x);
			break;
		}
		i = itemAtPoint(bar, event->x, event->y, &onClose);
		setHover(bar, i, onClose);
		break;
	case LeaveNotify:
		if (bar->dragging < 0)
			setHover(bar, -1, False);
		break;
	}
}

static void freeItem(TabItem *it)
{
	wfree(it->title);
	wfree(it->detail);
	wfree(it->tip);
	if (it->icon)
		WMReleasePixmap(it->icon);
	wfree(it);
}

static void handleEvents(WMEvent *event, void *data)
{
	TabBar *bar = data;
	int i;

	if (event->type == DestroyNotify) {
		for (i = 0; i < bar->count; i++)
			freeItem(bar->items[i]);
		wfree(bar->items);
		if (bar->font)
			WMReleaseFont(bar->font);
		wfree(bar);
	}
}

/* resized: the selected tab still in sight */
static void didResize(W_ViewDelegate *self, WMView *view)
{
	TabBar *bar = view->self;

	(void)self;
	clampScroll(bar);
	showSelected(bar);
}

static W_ViewDelegate tabBarDelegate = { NULL, NULL, didResize, NULL, NULL };

static unsigned barHeight(TabBar *bar)
{
	unsigned fh = WMFontHeight(barFont(bar));

	return (fh > ICON ? fh : ICON) + 2 * PAD_Y;
}

WMTabBar *WMCreateTabBar(WMWidget *parent)
{
	TabBar *bar = wmalloc(sizeof(TabBar));

	bar->widgetClass = WC_TabBar;
	bar->view = W_CreateView(W_VIEW(parent));
	bar->view->self = bar;
	bar->view->measure = &measureProcs;
	bar->view->delegate = &tabBarDelegate;
	bar->selected = bar->hover = bar->pressed = bar->dragging = -1;
	WMSetViewPaintProc(bar->view, paintBar, bar);
	WMCreateEventHandler(bar->view, StructureNotifyMask, handleEvents, bar);
	WMCreateEventHandler(bar->view, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask,
			     handleActionEvents, bar);
	W_ResizeView(bar->view, W_VIEW(parent)->size.width, barHeight(bar));
	return bar;
}

void WMSetTabBarFont(WMTabBar *bar, WMFont *font)
{
	if (font)
		WMRetainFont(font);
	if (bar->font)
		WMReleaseFont(bar->font);
	bar->font = font;
	layoutItems(bar);
	W_ResizeView(bar->view, bar->view->size.width, barHeight(bar));
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

int WMInsertTabBarItem(WMTabBar *bar, int index, const char *title)
{
	TabItem *it = wmalloc(sizeof(TabItem));

	if (index < 0 || index > bar->count)
		index = bar->count;
	if (bar->count == bar->cap) {
		bar->cap = bar->cap ? 2 * bar->cap : 8;
		bar->items = wrealloc(bar->items, (size_t)bar->cap * sizeof(TabItem *));
	}
	memmove(bar->items + index + 1, bar->items + index, (size_t)(bar->count - index) * sizeof(TabItem *));
	it->title = wstrdup(title ? title : "");
	bar->items[index] = it;
	bar->count++;
	if (bar->selected >= index)
		bar->selected++;
	layoutItems(bar);
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
	return index;
}

int WMAddTabBarItem(WMTabBar *bar, const char *title)
{
	return WMInsertTabBarItem(bar, bar->count, title);
}

void WMRemoveTabBarItem(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL)
		return;
	freeItem(it);
	memmove(bar->items + index, bar->items + index + 1, (size_t)(bar->count - index - 1) * sizeof(TabItem *));
	bar->count--;
	if (bar->selected == index)
		bar->selected = -1;
	else if (bar->selected > index)
		bar->selected--;
	bar->hover = bar->pressed = bar->dragging = -1;
	bar->armed = False;
	setTip(bar, -1);
	layoutItems(bar);
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

void WMRemoveAllTabBarItems(WMTabBar *bar)
{
	while (bar->count > 0)
		WMRemoveTabBarItem(bar, bar->count - 1);
	bar->scroll = 0;
	W_InvalidateLayout(bar->view);
}

void WMMoveTabBarItem(WMTabBar *bar, int from, int to)
{
	TabItem *it = itemAt(bar, from);
	int sel = bar->selected;

	if (it == NULL || to < 0 || to >= bar->count || to == from)
		return;
	if (from < to)
		memmove(bar->items + from, bar->items + from + 1, (size_t)(to - from) * sizeof(TabItem *));
	else
		memmove(bar->items + to + 1, bar->items + to, (size_t)(from - to) * sizeof(TabItem *));
	bar->items[to] = it;
	if (sel == from)
		bar->selected = to;
	else if (from < to && sel > from && sel <= to)
		bar->selected--;
	else if (from > to && sel >= to && sel < from)
		bar->selected++;
	layoutItems(bar);
	W_InvalidateView(bar->view);
}

int WMGetTabBarItemCount(WMTabBar *bar)
{
	return bar->count;
}

void WMSetTabBarItemTitle(WMTabBar *bar, int index, const char *title)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL || strcmp(it->title, title ? title : "") == 0)
		return;
	wfree(it->title);
	it->title = wstrdup(title ? title : "");
	layoutItems(bar);
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

const char *WMGetTabBarItemTitle(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	return it ? it->title : NULL;
}

void WMSetTabBarItemDetail(WMTabBar *bar, int index, const char *detail)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL)
		return;
	if (detail && *detail == 0)
		detail = NULL;
	if ((it->detail == NULL && detail == NULL) || (it->detail && detail && strcmp(it->detail, detail) == 0))
		return;
	wfree(it->detail);
	it->detail = detail ? wstrdup(detail) : NULL;
	layoutItems(bar);
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

const char *WMGetTabBarItemDetail(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	return it ? it->detail : NULL;
}

void WMSetTabBarItemToolTip(WMTabBar *bar, int index, const char *tip)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL)
		return;
	if (tip && *tip == 0)
		tip = NULL;
	if ((it->tip == NULL && tip == NULL) || (it->tip && tip && strcmp(it->tip, tip) == 0))
		return;
	wfree(it->tip);
	it->tip = tip ? wstrdup(tip) : NULL;
	if (index == bar->hover) {	/* the pointer on it: the balloon says it */
		bar->hover = -1;
		setTip(bar, -1);
		bar->hover = index;
		setTip(bar, index);
	}
}

const char *WMGetTabBarItemToolTip(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	return it ? it->tip : NULL;
}

void WMSetTabBarItemImage(WMTabBar *bar, int index, WMPixmap *image)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL || it->icon == image)
		return;
	if (image)
		WMRetainPixmap(image);
	if (it->icon)
		WMReleasePixmap(it->icon);
	it->icon = image;
	W_InvalidateView(bar->view);
	W_InvalidateLayout(bar->view);
}

void WMSetTabBarItemModified(WMTabBar *bar, int index, Bool flag)
{
	TabItem *it = itemAt(bar, index);

	if (it == NULL || it->modified == (flag != False))
		return;
	it->modified = flag != False;
	W_InvalidateView(bar->view);
}

Bool WMGetTabBarItemModified(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	return it ? it->modified : False;
}

void WMSetTabBarItemData(WMTabBar *bar, int index, void *data)
{
	TabItem *it = itemAt(bar, index);

	if (it)
		it->data = data;
}

void *WMGetTabBarItemData(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);

	return it ? it->data : NULL;
}

int WMFindTabBarItemWithData(WMTabBar *bar, void *data)
{
	int i;

	for (i = 0; i < bar->count; i++)
		if (bar->items[i]->data == data)
			return i;
	return -1;
}

void WMSelectTabBarItem(WMTabBar *bar, int index)
{
	if (index < -1 || index >= bar->count)
		index = -1;
	if (index != bar->selected) {
		bar->selected = index;
		W_InvalidateView(bar->view);
	}
	showSelected(bar);
}

int WMGetTabBarSelectedItem(WMTabBar *bar)
{
	return bar->selected;
}

void WMSetTabBarAction(WMTabBar *bar, WMTabBarAction *action, void *data)
{
	bar->action = action;
	bar->actionData = data;
}

void WMSetTabBarCloseAction(WMTabBar *bar, WMTabBarAction *action, void *data)
{
	bar->closeAction = action;
	bar->closeData = data;
}

void WMSetTabBarMoveAction(WMTabBar *bar, WMTabBarMoveAction *action, void *data)
{
	bar->moveAction = action;
	bar->moveData = data;
}

WMRect WMGetTabBarItemRect(WMTabBar *bar, int index)
{
	TabItem *it = itemAt(bar, index);
	WMRect r = { { 0, 0 }, { 0, 0 } };

	if (it) {
		r.pos.x = it->x - bar->scroll;
		r.size.width = (unsigned)it->width;
		r.size.height = bar->view->size.height;
	}
	return r;
}

static WMSize preferredSize(WMWidget *w)
{
	TabBar *bar = (TabBar *)w;
	WMSize size;

	size.width = (unsigned)rowWidth(bar);
	size.height = barHeight(bar);
	return size;
}
