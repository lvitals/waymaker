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
#define THIN_THICKNESS 5	/* a line in a grip, as the file manager's */
#define MIN_SUBVIEW_SIZE 4
#define DEFAULT_SIZE 100	/* until it is placed */

const char *WMSplitViewDidResizeSubviewsNotification = "WMSplitViewDidResizeSubviewsNotification";
const char *WMSplitViewWillResizeSubviewsNotification = "WMSplitViewWillResizeSubviewsNotification";

typedef struct {
	WMView *view;
	int minSize, maxSize;
	int size;
	int pos;
	double share;	/* its part of the length (of the sum of all): kept as the split view is resized */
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
	unsigned int thin:1;	/* a line, not a dimple */
} SplitView;

static int thickness(SplitView *sPtr)
{
	return sPtr->thin ? THIN_THICKNESS : DIVIDER_THICKNESS;
}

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
		pos += s->size + thickness(sPtr);
	}
	W_InvalidateView(sPtr->view);
}

/* the parts of the length from the sizes they have now (a divider dragged, a size set) */
static void takeShares(SplitView *sPtr)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i;

	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);

		s->share = s->size > 0 ? s->size : 0;
	}
}

/*
 * The length shared by the parts each one has: the sizes it went through
 * before (a narrow one, its subviews held at their least) change nothing
 */
static void distribute(SplitView *sPtr)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i, avail, used = 0;
	double total = 0;

	if (count == 0)
		return;
	avail = extent(sPtr) - (count - 1) * thickness(sPtr);
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);

		total += s->share;
	}
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);
		int minSize, maxSize, size;

		getConstraints(sPtr, i, &minSize, &maxSize);
		if (i == count - 1)
			size = avail - used;
		else if (total > 0)
			size = (int)((double)avail * s->share / total);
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
		int pos = s->pos + s->size, mid = pos + thickness(sPtr) / 2;
		WMColor *line = scr->separator ? scr->separator : scr->darkGray;

		if (sPtr->thin && sPtr->vertical)
			WMPaintFillRect(p, line, mid, 0, 1, view->size.height);
		else if (sPtr->thin)
			WMPaintFillRect(p, line, 0, mid, view->size.width, 1);
		else if (sPtr->vertical)
			W_PaintDimple(scr, p, pos + (thickness(sPtr) - (int)ds.width) / 2,
				      ((int)view->size.height - (int)ds.height) / 2);
		else
			W_PaintDimple(scr, p, ((int)view->size.width - (int)ds.width) / 2,
				      pos + (thickness(sPtr) - (int)ds.height) / 2);
	}
}

static int dividerAt(SplitView *sPtr, int x, int y)
{
	int c = sPtr->vertical ? x : y, count = WMGetArrayItemCount(sPtr->subviews), i;

	for (i = 0; i < count - 1; i++) {
		SubviewItem *s = WMGetFromArray(sPtr->subviews, i);
		int pos = s->pos + s->size;

		if (c >= pos && c < pos + thickness(sPtr))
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
	takeShares(sPtr);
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
	s->size = count > 0 ? (extent(sPtr) - count * thickness(sPtr)) / (count + 1) : extent(sPtr);
	s->share = 1;
	if (count > 0) {
		double sum = 0;
		int i;

		for (i = 0; i < count; i++)
			sum += ((SubviewItem *)WMGetFromArray(sPtr->subviews, i))->share;
		s->share = sum > 0 ? sum / count : 1;
	}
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
		((SubviewItem *)WMGetFromArray(sPtr->subviews, i))->share = 1;
	distribute(sPtr);
}

int WMGetSplitViewSubviewSize(WMSplitView *sPtr, int index)
{
	SubviewItem *s = WMGetFromArray(sPtr->subviews, index);

	return s ? s->size : 0;
}

/* subview index this long (within its constraints), the others sharing
 * the rest as they did; a size kept as the split view is resized: its
 * resize proc sets it again */
void WMSetSplitViewSubviewSize(WMSplitView *sPtr, int index, int size)
{
	int count = WMGetArrayItemCount(sPtr->subviews), i, total = 0, avail, used = 0, last = -1;
	int minSize, maxSize;
	SubviewItem *s = WMGetFromArray(sPtr->subviews, index);

	if (s == NULL)
		return;
	getConstraints(sPtr, index, &minSize, &maxSize);
	if (size < minSize)
		size = minSize;
	if (maxSize > 0 && size > maxSize)
		size = maxSize;
	avail = extent(sPtr) - (count - 1) * thickness(sPtr);
	if (count > 1 && size > avail - (count - 1) * MIN_SUBVIEW_SIZE)
		size = avail - (count - 1) * MIN_SUBVIEW_SIZE;
	if (size < 1)
		size = 1;
	s->size = size;
	avail -= size;
	for (i = 0; i < count; i++)
		if (i != index) {
			total += WMAX(((SubviewItem *)WMGetFromArray(sPtr->subviews, i))->size, 0);
			last = i;
		}
	for (i = 0; i < count; i++) {
		SubviewItem *o = WMGetFromArray(sPtr->subviews, i);

		if (i == index)
			continue;
		if (i == last)
			o->size = avail - used;
		else
			o->size = total > 0 ? (int)((long)avail * WMAX(o->size, 0) / total) : avail / (count - 1);
		if (o->size < 1)
			o->size = 1;
		used += o->size;
	}
	takeShares(sPtr);
	applyLayout(sPtr);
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
	return thickness(sPtr);
}

/* the dividers a thin line (the file manager's) instead of a dimple in a gap */
void WMSetSplitViewThinDividers(WMSplitView *sPtr, Bool flag)
{
	sPtr->thin = flag ? 1 : 0;
	distribute(sPtr);
}
