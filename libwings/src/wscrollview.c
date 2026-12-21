/*
 * wscrollview.c -- WMScrollView: a clipped viewport with scrollers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#define SCROLLER_WIDTH 20
#define DEFAULT_LINE_SCROLL 4	/* pixels, until the content says its line */
#define DEFAULT_WIDTH 200	/* until it is placed */
#define DEFAULT_HEIGHT 100

#define OVERLAY_WIDTH WMScrollerOverlayWidth	/* the thinnest classic knob */

const char *WMScrollViewDidScrollNotification = "WMScrollViewDidScrollNotification";

typedef struct W_ScrollView {
	W_Class widgetClass;
	W_View *view;

	W_View *contentView;
	W_View *viewport;
	WMScroller *vScroller;
	WMScroller *hScroller;
	short lineScroll;
	short pageScroll;
	WMPoint shown;		/* the content's point at the viewport's corner, as last told */
	struct {
		WMReliefType relief;
		unsigned int hasVScroller:1;
		unsigned int hasHScroller:1;
		unsigned int overlay:1;	/* thin scrollers over the content (ScrollerVisibility automatic) */
		unsigned int left:1;	/* the vertical one at the left (ScrollerPosition) */
	} flags;
} ScrollView;

static void applyPosition(ScrollView *sPtr);

static void reorganize(ScrollView *sPtr)
{
	int cx = 0, cy = 0, cw = (int)sPtr->view->size.width, ch = (int)sPtr->view->size.height;

	if (sPtr->flags.relief != WRFlat) {
		cx = 1;
		cy = 1;
		cw -= 2;
		ch -= 2;
	}
	if (sPtr->flags.overlay) {
		/* over the content, at its side, shown under the pointer */
		int t = OVERLAY_WIDTH;

		if (sPtr->flags.hasVScroller) {
			WMMoveWidget(sPtr->vScroller, sPtr->flags.left ? cx : cx + cw - t, cy);
			WMResizeWidget(sPtr->vScroller, (unsigned)t,
				       (unsigned)WMAX(1, ch - (sPtr->flags.hasHScroller ? t : 0)));
			W_RaiseView(WMWidgetView(sPtr->vScroller));
		}
		if (sPtr->flags.hasHScroller) {
			WMMoveWidget(sPtr->hScroller, sPtr->flags.left && sPtr->flags.hasVScroller ? cx + t : cx, cy + ch - t);
			WMResizeWidget(sPtr->hScroller, (unsigned)WMAX(1, cw - (sPtr->flags.hasVScroller ? t : 0)), (unsigned)t);
			W_RaiseView(WMWidgetView(sPtr->hScroller));
		}
	} else if (sPtr->flags.hasVScroller) {
		WMMoveWidget(sPtr->vScroller, sPtr->flags.left ? cx : cx + cw - SCROLLER_WIDTH, cy);
		WMResizeWidget(sPtr->vScroller, SCROLLER_WIDTH,
			       (unsigned)WMAX(1, ch - (sPtr->flags.hasHScroller ? SCROLLER_WIDTH + 1 : 0)));
		if (sPtr->flags.left)
			cx += SCROLLER_WIDTH + 1;
		cw -= SCROLLER_WIDTH + 1;
	}
	if (sPtr->flags.hasHScroller && !sPtr->flags.overlay) {
		WMMoveWidget(sPtr->hScroller, cx, cy + ch - SCROLLER_WIDTH);
		WMResizeWidget(sPtr->hScroller, (unsigned)WMAX(1, cw), SCROLLER_WIDTH);
		ch -= SCROLLER_WIDTH + 1;
	}
	W_MoveView(sPtr->viewport, cx, cy);
	W_ResizeView(sPtr->viewport, (unsigned)WMAX(1, cw), (unsigned)WMAX(1, ch));
	applyPosition(sPtr);
}

/* keeps the content inside the allowed range and updates the scrollers */
static void applyPosition(ScrollView *sPtr)
{
	W_View *c = sPtr->contentView;
	int vw = (int)sPtr->viewport->size.width, vh = (int)sPtr->viewport->size.height;
	int x, y, maxX, maxY;

	if (c == NULL) {
		if (sPtr->vScroller)
			WMSetScrollerParameters(sPtr->vScroller, 0, 1);
		if (sPtr->hScroller)
			WMSetScrollerParameters(sPtr->hScroller, 0, 1);
		return;
	}
	maxX = WMAX(0, (int)c->size.width - vw);
	maxY = WMAX(0, (int)c->size.height - vh);
	x = W_CLAMP(-c->pos.x, 0, maxX);
	y = W_CLAMP(-c->pos.y, 0, maxY);
	W_MoveView(c, -x, -y);
	if (x != sPtr->shown.x || y != sPtr->shown.y) {
		sPtr->shown.x = x;
		sPtr->shown.y = y;
		WMPostNotificationName(WMScrollViewDidScrollNotification, sPtr, NULL);
	}
	if (sPtr->vScroller)
		WMSetScrollerParameters(sPtr->vScroller, maxY ? (float)y / (float)maxY : 0.0f,
					c->size.height ? (float)vh / (float)c->size.height : 1.0f);
	if (sPtr->hScroller)
		WMSetScrollerParameters(sPtr->hScroller, maxX ? (float)x / (float)maxX : 0.0f,
					c->size.width ? (float)vw / (float)c->size.width : 1.0f);
}

static void scrollTo(ScrollView *sPtr, int x, int y)
{
	WMPoint before;

	if (sPtr->contentView == NULL)
		return;
	before = sPtr->contentView->pos;
	W_MoveView(sPtr->contentView, -x, -y);
	applyPosition(sPtr);
	/* an overlay shows where the content went */
	if (sPtr->flags.overlay && sPtr->vScroller && before.y != sPtr->contentView->pos.y)
		WMFlashScroller(sPtr->vScroller);
	if (sPtr->flags.overlay && sPtr->hScroller && before.x != sPtr->contentView->pos.x)
		WMFlashScroller(sPtr->hScroller);
}

static void scrollerAction(WMWidget *w, void *data)
{
	ScrollView *sPtr = data;
	WMScroller *s = w;
	Bool vertical = s == sPtr->vScroller;
	W_View *c = sPtr->contentView;
	int pos, page, max;

	if (c == NULL)
		return;
	pos = vertical ? -c->pos.y : -c->pos.x;
	page = sPtr->pageScroll > 0 ? sPtr->pageScroll :
		(int)(vertical ? sPtr->viewport->size.height : sPtr->viewport->size.width);
	max = vertical ? (int)c->size.height - (int)sPtr->viewport->size.height :
		(int)c->size.width - (int)sPtr->viewport->size.width;
	switch (WMGetScrollerHitPart(s)) {
	case WSDecrementLine:
		pos -= sPtr->lineScroll;
		break;
	case WSIncrementLine:
		pos += sPtr->lineScroll;
		break;
	case WSDecrementPage:
		pos -= page;
		break;
	case WSIncrementPage:
		pos += page;
		break;
	case WSDecrementWheel:
		pos -= sPtr->lineScroll * W_WHEEL_LINES;
		break;
	case WSIncrementWheel:
		pos += sPtr->lineScroll * W_WHEEL_LINES;
		break;
	case WSKnob:
		pos = (int)(WMGetScrollerValue(s) * (float)WMAX(0, max));
		break;
	default:
		return;
	}
	if (vertical)
		scrollTo(sPtr, -c->pos.x, pos);
	else
		scrollTo(sPtr, pos, -c->pos.y);
}

static void paintScrollView(WMView *view, WMPainter *p, void *data)
{
	ScrollView *sPtr = data;

	if (!view->screen->look.soft)
		WMPaintRelief(p, 0, 0, view->size.width, view->size.height, sPtr->flags.relief);
}

/* the soft look: the border over the content, its rounded corners not covered */
static void overPaintScrollView(WMView *view, WMPainter *p, void *data)
{
	ScrollView *sPtr = data;

	if (view->screen->look.soft)
		W_PaintBezel(p, view, W_BezelCard, 0, 0, view->size.width, view->size.height, sPtr->flags.relief);
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	reorganize(view->self);
}

static W_ViewDelegate scrollViewDelegate = { NULL, NULL, didResize, NULL, NULL };

/* a finger drags the content (touch.c): True if it moved */
static Bool touchScroll(W_View *view, int dx, int dy)
{
	ScrollView *sPtr = view->scrollData;
	W_View *c = sPtr->contentView;
	WMPoint before;

	if (c == NULL)
		return False;
	before = c->pos;
	scrollTo(sPtr, -c->pos.x + dx, -c->pos.y + dy);
	return c->pos.x != before.x || c->pos.y != before.y;
}

static void handleWheel(WMEvent *event, void *data)
{
	ScrollView *sPtr = data;
	W_View *c = sPtr->contentView;
	int amount = sPtr->lineScroll * W_WHEEL_LINES;

	if (event->type != ButtonPress || c == NULL)
		return;
	if (event->button == Button4 || event->button == Button5) {
		if (event->state & ShiftMask)
			scrollTo(sPtr, -c->pos.x + (event->button == Button4 ? -amount : amount), -c->pos.y);
		else
			scrollTo(sPtr, -c->pos.x, -c->pos.y + (event->button == Button4 ? -amount : amount));
	} else if (event->button == Button6 || event->button == Button7) {
		scrollTo(sPtr, -c->pos.x + (event->button == Button6 ? -amount : amount), -c->pos.y);
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	ScrollView *sPtr = data;

	if (event->type == DestroyNotify) {
		WMRemoveNotificationObserver(sPtr);
		wfree(sPtr);
	}
}

static void contentResized(void *self, WMNotification *notif)
{
	(void)notif;
	applyPosition(self);
}

static void scrollersChanged(void *observer, WMNotification *n);

WMScrollView *WMCreateScrollView(WMWidget *parent)
{
	ScrollView *sPtr = wmalloc(sizeof(ScrollView));

	sPtr->widgetClass = WC_ScrollView;
	sPtr->view = W_CreateView(W_VIEW(parent));
	sPtr->view->self = sPtr;
	sPtr->view->measure = &measureProcs;
	sPtr->view->delegate = &scrollViewDelegate;
	sPtr->viewport = W_CreateView(sPtr->view);
	sPtr->viewport->flags.handlesWheel = 1;
	sPtr->viewport->scrollBy = touchScroll;
	sPtr->viewport->scrollData = sPtr;
	sPtr->viewport->flags.mapped = 1;
	sPtr->lineScroll = DEFAULT_LINE_SCROLL;
	sPtr->flags.relief = WRSunken;

	WMSetViewPaintProc(sPtr->view, paintScrollView, sPtr);
	W_SetViewOverPaintProc(sPtr->view, overPaintScrollView);
	WMCreateEventHandler(sPtr->view, StructureNotifyMask, handleEvents, sPtr);
	WMCreateEventHandler(sPtr->viewport, ButtonPressMask, handleWheel, sPtr);
	W_ResizeView(sPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	sPtr->flags.overlay = W_SCROLLERS_OVERLAY(sPtr->view->screen);
	sPtr->flags.left = W_SCROLLERS_LEFT(sPtr->view->screen);
	WMAddNotificationObserver(scrollersChanged, sPtr, WMScrollerDefaultsDidChangeNotification, sPtr->view->screen);
	return sPtr;
}

static WMSize preferredSize(WMWidget *w)
{
	ScrollView *sPtr = (ScrollView *)w;
	WMFont *font = sPtr->view->screen->normalFont;
	int edge = sPtr->flags.relief == WRFlat ? 0 : 2;	/* the relief: a line each side (reorganize) */
	int bar = sPtr->flags.overlay ? 0 : SCROLLER_WIDTH + 1;
	WMSize size;

	/* what it holds scrolls: as much of it as a list shows */
	size.width = (unsigned)(WMLettersWidth(font, WMListLetters) + edge + (sPtr->flags.hasVScroller ? bar : 0));
	size.height = (unsigned)(WMListVisibleRows * (int)WMFontHeight(font) + edge +
				 (sPtr->flags.hasHScroller ? bar : 0));
	return size;
}

void WMResizeScrollViewContent(WMScrollView *sPtr, unsigned int width, unsigned int height)
{
	/* resizes the scroll view so that its viewport gets this size */
	unsigned border = sPtr->flags.relief != WRFlat ? 2 : 0;

	W_ResizeView(sPtr->view, width + border + (sPtr->flags.hasVScroller && !sPtr->flags.overlay ? SCROLLER_WIDTH + 1 : 0),
		     height + border + (sPtr->flags.hasHScroller && !sPtr->flags.overlay ? SCROLLER_WIDTH + 1 : 0));
}

void WMSetScrollViewHasHorizontalScroller(WMScrollView *sPtr, Bool flag)
{
	if (flag && !sPtr->hScroller) {
		sPtr->hScroller = WMCreateScroller(sPtr);
		WMSetScrollerArrowsPosition(sPtr->hScroller, WSAMaxEnd);
		WMResizeWidget(sPtr->hScroller, DEFAULT_HEIGHT, SCROLLER_WIDTH);
		WMSetScrollerAction(sPtr->hScroller, scrollerAction, sPtr);
		W_SetScrollerShown(sPtr->hScroller, sPtr->flags.overlay, OVERLAY_WIDTH);
		WMMapWidget(sPtr->hScroller);
	} else if (!flag && sPtr->hScroller) {
		WMDestroyWidget(sPtr->hScroller);
		sPtr->hScroller = NULL;
	}
	sPtr->flags.hasHScroller = flag ? 1 : 0;
	reorganize(sPtr);
}

void WMSetScrollViewHasVerticalScroller(WMScrollView *sPtr, Bool flag)
{
	if (flag && !sPtr->vScroller) {
		sPtr->vScroller = WMCreateScroller(sPtr);
		WMSetScrollerArrowsPosition(sPtr->vScroller, WSAMaxEnd);
		WMSetScrollerAction(sPtr->vScroller, scrollerAction, sPtr);
		W_SetScrollerShown(sPtr->vScroller, sPtr->flags.overlay, OVERLAY_WIDTH);
		WMMapWidget(sPtr->vScroller);
	} else if (!flag && sPtr->vScroller) {
		WMDestroyWidget(sPtr->vScroller);
		sPtr->vScroller = NULL;
	}
	sPtr->flags.hasVScroller = flag ? 1 : 0;
	reorganize(sPtr);
}

void WMSetScrollViewContentView(WMScrollView *sPtr, WMView *view)
{
	if (sPtr->contentView) {
		WMRemoveNotificationObserverWithName(sPtr, WMViewSizeDidChangeNotification,
						     sPtr->contentView);
		W_UnmapView(sPtr->contentView);
	}
	sPtr->contentView = view;
	if (view) {
		W_ReparentView(view, sPtr->viewport, 0, 0);
		WMSetViewNotifySizeChanges(view, True);
		WMAddNotificationObserver(contentResized, sPtr, WMViewSizeDidChangeNotification, view);
		W_MapView(view);
	}
	applyPosition(sPtr);
}

void WMSetScrollViewRelief(WMScrollView *sPtr, WMReliefType type)
{
	sPtr->flags.relief = type;
	reorganize(sPtr);
	W_InvalidateView(sPtr->view);
}

WMRect WMGetScrollViewVisibleRect(WMScrollView *sPtr)
{
	WMRect r;

	r.pos.x = sPtr->contentView ? -sPtr->contentView->pos.x : 0;
	r.pos.y = sPtr->contentView ? -sPtr->contentView->pos.y : 0;
	r.size = sPtr->viewport->size;
	return r;
}

void WMScrollViewScrollPoint(WMScrollView *sPtr, WMPoint point)
{
	scrollTo(sPtr, point.x, point.y);
}

WMScroller *WMGetScrollViewHorizontalScroller(WMScrollView *sPtr)
{
	return sPtr->hScroller;
}

WMScroller *WMGetScrollViewVerticalScroller(WMScrollView *sPtr)
{
	return sPtr->vScroller;
}

void WMSetScrollViewLineScroll(WMScrollView *sPtr, int amount)
{
	sPtr->lineScroll = (short)(amount > 0 ? amount : 1);
}

void WMSetScrollViewPageScroll(WMScrollView *sPtr, int amount)
{
	sPtr->pageScroll = (short)amount;
}

/* the scrollers where and as the system shows them (ScrollerPosition, ScrollerVisibility) */
static void followSystemScrollers(ScrollView *sPtr)
{
	WMScreen *scr = sPtr->view->screen;

	sPtr->flags.overlay = W_SCROLLERS_OVERLAY(scr);
	sPtr->flags.left = W_SCROLLERS_LEFT(scr);
	if (sPtr->vScroller)
		W_SetScrollerShown(sPtr->vScroller, sPtr->flags.overlay, OVERLAY_WIDTH);
	if (sPtr->hScroller)
		W_SetScrollerShown(sPtr->hScroller, sPtr->flags.overlay, OVERLAY_WIDTH);
	reorganize(sPtr);
}

static void scrollersChanged(void *observer, WMNotification *n)
{
	(void)n;
	followSystemScrollers(observer);
}
