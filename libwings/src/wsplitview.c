/*
 * wsplitview.c -- WMSplitView: subviews separated by draggable dividers
 *
 * "Vertical" follows WINGs: the dividers are vertical lines and the
 * subviews sit side by side.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#define DIVIDER_THICKNESS 8
#define MIN_SUBVIEW_SIZE 4
#define DEFAULT_SIZE 100	/* until it is placed */

const char *WMSplitViewDidResizeSubviewsNotification = "WMSplitViewDidResizeSubviewsNotification";
const char *WMSplitViewWillResizeSubviewsNotification = "WMSplitViewWillResizeSubviewsNotification";

typedef struct {
	WMView *view;
	int minSize, maxSize;
	int size;
	int pos;
} SubviewItem;

typedef struct W_SplitView {
	W_Class widgetClass;
	W_View *view;
	WMArray *subviews;	/* SubviewItem* */
	WMSplitViewConstrainProc *constrainProc;
	WMSplitViewResizeSubviewsProc *resizeSubviewsProc;
	int dragging;	/* divider index being dragged, -1 */
	int dragOffset;
	unsigned int vertical:1;
} SplitView;

static int extent(SplitView *sPtr)
{
	return sPtr->vertical ? (int)sPtr->view->size.width : (int)sPtr->view->size.height;
}

static int crossExtent(SplitView *sPtr)
{
	return sPtr->vertical ? (int)sPtr->view->size.height : (int)sPtr->view->size.width;
}

static void getConstraints(SplitView *sPtr, int index, int *minSize, int *maxSize)
{
	*minSize = MIN_SUBVIEW_SIZE;
	*maxSize = -1;
	if (sPtr->constrainProc)
		sPtr->constrainProc(sPtr, index, minSize, maxSize);
	if (*minSize < 1)
		*minSize = 1;
}

/* places the subviews according to their stored sizes */
static void applyLayout(SplitView *sPtr)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i, pos = 0;

	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);

		s->pos = pos;
		if (sPtr->vertical) {
			W_MoveView(s->view, pos, 0);
			W_ResizeView(s->view, (unsigned)WMAX(1, s->size), (unsigned)crossExtent(sPtr));
		} else {
			W_MoveView(s->view, 0, pos);
			W_ResizeView(s->view, (unsigned)crossExtent(sPtr), (unsigned)WMAX(1, s->size));
		}
		pos += s->size + DIVIDER_THICKNESS;
	}
	W_InvalidateView(sPtr->view);
}

/* distributes the available length proportionally to the current sizes */
static void distribute(SplitView *sPtr)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i, total = 0, avail, used = 0;

	if (count == 0)
		return;
	avail = extent(sPtr) - (count - 1) * DIVIDER_THICKNESS;
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);

		total += s->size > 0 ? s->size : 0;
	}
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);
		int minSize, maxSize, size;

		getConstraints(sPtr, i, &minSize, &maxSize);
		if (i == count - 1)
			size = avail - used;
		else if (total > 0)
			size = (int)((long)avail * (s->size > 0 ? s->size : 0) / total);
		else
			size = avail / count;
		if (size < minSize)
			size = minSize;
		if (maxSize > 0 && size > maxSize)
			size = maxSize;
		s->size = size;
		used += size;
	}
	applyLayout(sPtr);
}

static void paintSplitView(WMView *view, WMPainter *p, void *data)
{
	SplitView *sPtr = data;
	WMScreen *scr = view->screen;
	WMSize ds = { W_DIMPLE_SIZE, W_DIMPLE_SIZE };
	int count = WMGetArrayItemCount(sPtr->subviews), i;

	for (i = 0; i < count - 1; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);
		int pos = s->pos + s->size;

		if (sPtr->vertical)
			W_PaintDimple(scr, p, pos + (DIVIDER_THICKNESS - (int)ds.width) / 2,
				      ((int)view->size.height - (int)ds.height) / 2);
		else
			W_PaintDimple(scr, p, ((int)view->size.width - (int)ds.width) / 2,
				      pos + (DIVIDER_THICKNESS - (int)ds.height) / 2);
	}
}

static int dividerAt(SplitView *sPtr, int x, int y)
{
	int c = sPtr->vertical ? x : y, count = WMGetArrayItemCount(sPtr->subviews), i;

	for (i = 0; i < count - 1; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);
		int pos = s->pos + s->size;

		if (c >= pos && c < pos + DIVIDER_THICKNESS)
			return i;
	}
	return -1;
}

static void moveDivider(SplitView *sPtr, int index, int newPos)
{
	SubviewItem *a = WMGetFromArray(sPtr->subviews, index);
	SubviewItem *b = WMGetFromArray(sPtr->subviews, index + 1);
	int aMin, aMax, bMin, bMax, total = a->size + b->size, newA = newPos - a->pos;

	getConstraints(sPtr, index, &aMin, &aMax);
	getConstraints(sPtr, index + 1, &bMin, &bMax);
	if (newA < aMin)
		newA = aMin;
	if (aMax > 0 && newA > aMax)
		newA = aMax;
	if (total - newA < bMin)
		newA = total - bMin;
	if (bMax > 0 && total - newA > bMax)
		newA = total - bMax;
	if (newA < 1 || total - newA < 1 || newA == a->size)
		return;
	WMPostNotificationName(WMSplitViewWillResizeSubviewsNotification, sPtr, NULL);
	a->size = newA;
	b->size = total - newA;
	applyLayout(sPtr);
	WMPostNotificationName(WMSplitViewDidResizeSubviewsNotification, sPtr, NULL);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	SplitView *sPtr = data;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1)
			break;
		sPtr->dragging = dividerAt(sPtr, event->x, event->y);
		if (sPtr->dragging >= 0) {
			SubviewItem *s = WMGetFromArray(sPtr->subviews, sPtr->dragging);

			sPtr->dragOffset = (sPtr->vertical ? event->x : event->y) - (s->pos + s->size);
		}
		break;
	case MotionNotify:
		if (sPtr->dragging >= 0)
			moveDivider(sPtr, sPtr->dragging,
				    (sPtr->vertical ? event->x : event->y) - sPtr->dragOffset);
		break;
	case ButtonRelease:
		sPtr->dragging = -1;
		break;
	}
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	SplitView *sPtr = view->self;

	(void)self;
	if (sPtr->resizeSubviewsProc)
		sPtr->resizeSubviewsProc(sPtr, view->size.width, view->size.height);
	else
		distribute(sPtr);
}

static W_ViewDelegate splitDelegate = { NULL, NULL, didResize, NULL, NULL };

static void handleEvents(WMEvent *event, void *data)
{
	SplitView *sPtr = data;

	if (event->type == DestroyNotify) {
		WMFreeArray(sPtr->subviews);
		wfree(sPtr);
	}
}

WMSplitView *WMCreateSplitView(WMWidget *parent)
{
	SplitView *sPtr = wmalloc(sizeof(SplitView));

	sPtr->widgetClass = WC_SplitView;
	sPtr->view = W_CreateView(W_VIEW(parent));
	sPtr->view->self = sPtr;
	sPtr->view->delegate = &splitDelegate;
	sPtr->subviews = WMCreateArrayWithDestructor(4, wfree);
	sPtr->dragging = -1;
	WMSetViewPaintProc(sPtr->view, paintSplitView, sPtr);
	WMCreateEventHandler(sPtr->view, StructureNotifyMask, handleEvents, sPtr);
	WMCreateEventHandler(sPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask,
			     handleActionEvents, sPtr);
	W_ResizeView(sPtr->view, DEFAULT_SIZE, DEFAULT_SIZE);
	return sPtr;
}

Bool WMGetSplitViewVertical(WMSplitView *sPtr)
{
	return sPtr->vertical;
}

void WMSetSplitViewVertical(WMSplitView *sPtr, Bool flag)
{
	sPtr->vertical = flag ? 1 : 0;
	sPtr->view->cursor = flag ? WCResizeH : WCResizeV;
	distribute(sPtr);
}

int WMGetSplitViewSubviewsCount(WMSplitView *sPtr)
{
	return WMGetArrayItemCount(sPtr->subviews);
}

WMView *WMGetSplitViewSubviewAt(WMSplitView *sPtr, int index)
{
	SubviewItem *s = WMGetFromArray(sPtr->subviews, index);

	return s ? s->view : NULL;
}

void WMAddSplitViewSubview(WMSplitView *sPtr, WMView *subview)
{
	SubviewItem *s = wmalloc(sizeof(SubviewItem));
	int count = WMGetArrayItemCount(sPtr->subviews);

	s->view = subview;
	/* a new subview gets an equal share */
	s->size = count > 0 ? (extent(sPtr) - count * DIVIDER_THICKNESS) / (count + 1) : extent(sPtr);
	if (subview->parent != sPtr->view)
		W_ReparentView(subview, sPtr->view, 0, 0);
	WMAddToArray(sPtr->subviews, s);
	W_MapView(subview);
	distribute(sPtr);
}

static int matchView(const void *item, const void *view)
{
	return ((const SubviewItem *)item)->view == view;
}

void WMRemoveSplitViewSubview(WMSplitView *sPtr, WMView *view)
{
	WMRemoveFromArrayMatching(sPtr->subviews, matchView, view);
	distribute(sPtr);
}

void WMRemoveSplitViewSubviewAt(WMSplitView *sPtr, int index)
{
	WMDeleteFromArray(sPtr->subviews, index);
	distribute(sPtr);
}

void WMAdjustSplitViewSubviews(WMSplitView *sPtr)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i;

	/* equal sizes */
	for (i = 0; i < count; i++)
		((SubviewItem *)WMGetFromArray(sPtr->subviews, i))->size = 1;
	distribute(sPtr);
}

void WMSetSplitViewConstrainProc(WMSplitView *sPtr, WMSplitViewConstrainProc *proc)
{
	sPtr->constrainProc = proc;
}

void WMSetSplitViewResizeSubviewsProc(WMSplitView *sPtr, WMSplitViewResizeSubviewsProc *proc)
{
	sPtr->resizeSubviewsProc = proc;
}

int WMGetSplitViewDividerThickness(WMSplitView *sPtr)
{
	(void)sPtr;
	return DIVIDER_THICKNESS;
}
