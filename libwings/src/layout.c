/*
 * layout.c -- the size a widget needs for what it shows
 *
 * Each widget measures itself through the WMMeasureProcs of its view, set
 * when it is made (WMSetWidgetMeasureProcs for one of a program): labels
 * and buttons from their text in their font and their image, tab views
 * from their largest page, a frame filled by a box from the box, boxes
 * from what they hold. A widget given a size of its own
 * (WMSetWidgetPreferredSize) keeps it; one without procs keeps the size
 * it has. WMBox lays out with these sizes (WMAddBoxWidget) and a
 * window with a layout never gets smaller than its box needs
 * (WMSetWindowLayout, wwindow.c): texts that grow, another language, a
 * larger font move the widgets instead of cutting them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

int WMLettersWidth(WMFont *font, int letters)
{
	return letters * WMWidthOfString(font, "n", 1);
}

void WMSetWidgetMeasureProcs(WMWidget *w, const WMMeasureProcs *procs)
{
	W_VIEW(w)->measure = procs;
}

/* the widget measures itself, or was given a size of its own */
Bool W_WidgetMeasures(WMWidget *w)
{
	W_View *view = W_VIEW(w);
	const WMMeasureProcs *m = view->measure;

	if (view->preferred.width && view->preferred.height)
		return True;
	if (m == NULL || m->preferredSize == NULL)
		return False;
	return m->measures == NULL || m->measures(w);
}

WMSize WMGetWidgetPreferredSize(WMWidget *w)
{
	W_View *view = W_VIEW(w);
	const WMMeasureProcs *m = view->measure;
	WMSize size = view->size;

	if (view->preferred.width && view->preferred.height)
		return view->lastPreferred = view->preferred;
	if (m && m->preferredSize)
		size = m->preferredSize(w);	/* else the size it was given */
	/* one side given, the other measured: a text that wraps as tall as it is at the width given */
	if (view->preferred.width) {
		size.width = view->preferred.width;
		if (!view->preferred.height) {
			int h = W_PreferredHeightForWidth(w, (int)size.width);

			if (h >= 0)
				size.height = (unsigned)h;
		}
	}
	if (view->preferred.height)
		size.height = view->preferred.height;
	view->lastPreferred = size;
	return size;
}

void WMSetWidgetPreferredSize(WMWidget *w, unsigned width, unsigned height)
{
	W_VIEW(w)->preferred.width = width;
	W_VIEW(w)->preferred.height = height;
	W_InvalidateLayout(W_VIEW(w));
}

int W_PreferredHeightForWidth(WMWidget *w, int width)
{
	W_View *view = W_VIEW(w);
	const WMMeasureProcs *m = view->measure;

	if (view->preferred.height || m == NULL || m->heightForWidth == NULL)
		return -1;
	return m->heightForWidth(w, width);
}

/*
 * What a child of a box or a grid needs: its widget measured; one that
 * cannot measure itself (a frame, a drawing area) keeps the size it had when
 * added, never the one its container gave it (else a window made larger could
 * not shrink back); a gap nothing.
 */
static WMSize ownPreferred(W_View *view)
{
	WMSize none = { 0, 0 };

	if (view->layout.spacer)
		return none;
	if (view->self && W_WidgetMeasures(view->self))
		return WMGetWidgetPreferredSize(view->self);
	return view->layout.given;
}

/* the views as wide as the widest of them (WMSetLayoutSameWidth): held by each, gone with the last */
typedef struct W_SameWidth {
	WMArray *views;	/* not retained: each leaves when it is destroyed */
} W_SameWidth;

WMSize W_LayoutChildPreferred(W_View *view)
{
	WMSize size = ownPreferred(view);
	W_View *v;
	WMArrayIterator iter;

	if (view->layout.same == NULL)
		return size;
	WM_ITERATE_ARRAY(view->layout.same->views, v, iter)
		if (v != view && !v->flags.dead && !v->flags.destroying)
			size.width = WMAX(size.width, ownPreferred(v).width);
	return size;
}

/* the boxes of each one of its group again: its width may be another */
static void sameWidthChanged(W_SameWidth *same)
{
	W_View *v;
	WMArrayIterator iter;

	if (same == NULL)
		return;
	WM_ITERATE_ARRAY(same->views, v, iter)
		if (!v->flags.dead && !v->flags.destroying)
			W_BoxChildChanged(v);
}

void W_LeaveSameWidth(W_View *view)
{
	W_SameWidth *same = view->layout.same;

	if (same == NULL)
		return;
	view->layout.same = NULL;
	WMRemoveFromArray(same->views, view);
	if (WMGetArrayItemCount(same->views) == 0) {
		WMFreeArray(same->views);
		wfree(same);
	} else {
		/* the others as wide as the widest of them at the flush: one of them laid out there whatever it
		 * measures, and with it the whole group (W_RunLayout) */
		W_View *other = WMGetFromArray(same->views, 0);

		other->flags.layoutForced = 1;
		W_InvalidateLayout(other);
	}
}

void WMSetLayoutSameWidth(WMWidget *w, WMWidget *as)
{
	W_View *view = W_VIEW(w), *with = as ? W_VIEW(as) : NULL;
	W_SameWidth *left = view->layout.same;

	if (with == view || (with && with->layout.same && with->layout.same == left))
		return;
	/* the ones it leaves: as wide as the widest of the others now (the group gone with its last one) */
	if (left && WMGetArrayItemCount(left->views) == 1)
		left = NULL;
	W_LeaveSameWidth(view);
	sameWidthChanged(left);
	if (with) {
		if (with->layout.same == NULL) {
			with->layout.same = wmalloc(sizeof(W_SameWidth));
			with->layout.same->views = WMCreateArray(4);
			WMAddToArray(with->layout.same->views, with);
		}
		view->layout.same = with->layout.same;
		WMAddToArray(view->layout.same->views, view);
		sameWidthChanged(view->layout.same);
	} else {
		W_BoxChildChanged(view);
	}
}

unsigned WMGetWidgetHeightForWidth(WMWidget *w, unsigned width)
{
	int h = W_WidgetMeasures(w) ? W_PreferredHeightForWidth(w, (int)width) : -1;

	return h >= 0 ? (unsigned)h : WMGetWidgetPreferredSize(w).height;
}

void WMRelayoutBox(WMBox *box)
{
	W_RelayoutBox(box);
}

/* --- a drawing area: a view of one's own (a paint procedure, events) that boxes lay out --- */

typedef struct W_DrawingArea {
	W_Class widgetClass;
	W_View *view;
} DrawingArea;

static void drawingAreaEvents(WMEvent *event, void *data)
{
	if (event->type == DestroyNotify)
		wfree(data);
}

WMWidget *WMCreateDrawingArea(WMWidget *parent)
{
	static int widgetClass;
	DrawingArea *a = wmalloc(sizeof(DrawingArea));

	if (widgetClass == 0)
		widgetClass = W_RegisterUserWidget();
	a->widgetClass = (W_Class)widgetClass;
	a->view = W_CreateView(W_VIEW(parent));
	a->view->self = a;
	WMCreateEventHandler(a->view, StructureNotifyMask, drawingAreaEvents, a);
	return a;
}

/* --- layout by invalidation: queued, checked once per flush, laid out where a size changed ------- */

static void releaseQueued(void *view)
{
	W_ReleaseView(view);
}

void W_BeginLayout(WMScreen *scr)
{
	scr->layoutDepth++;
}

void W_EndLayout(WMScreen *scr)
{
	scr->layoutDepth--;
}

/* held by its window itself (what the window lays out) */
static Bool inWindow(W_View *v)
{
	return v->parent && v->parent->self && W_CLASS(v->parent->self) == WC_Window;
}

/*
 * What a parent measures comes from the widgets in it (a box, a frame it
 * fills): not one given its size (WMSetWidgetPreferredSize), nor one that
 * places what is in it itself (a browser's columns), whose children's sizes
 * move nothing.
 */
static Bool readsChildren(W_View *parent)
{
	const WMMeasureProcs *m = parent->measure;

	if (parent->preferred.width && parent->preferred.height)
		return False;
	return m && m->preferredSize && (m->measures == NULL || m->measures(parent->self));
}

void W_InvalidateLayout(W_View *view)
{
	WMScreen *scr = view->screen;
	W_View *parent = view->parent;

	if (scr->layoutDepth > 0 || view->flags.layoutQueued || view->flags.dead || view->flags.destroying)
		return;
	/* only what something holding it measures from (readsChildren) or its window moves anything */
	if (parent == NULL || parent->self == NULL || (!readsChildren(parent) && !inWindow(view)))
		return;
	if (scr->layoutQueue == NULL)
		scr->layoutQueue = WMCreateArrayWithDestructor(8, releaseQueued);
	view->flags.layoutQueued = 1;
	WMAddToArray(scr->layoutQueue, W_RetainView(view));
}

/*
 * What it needs is no longer what it was measured at: its size, or its height
 * at its width. Held by its window, only more height than it has: a window
 * larger than it needs is not one to lay out again.
 */
static Bool needsChanged(W_View *v)
{
	WMSize was = v->lastPreferred, now;
	int h;

	if (v->self == NULL || !W_WidgetMeasures(v->self))
		return False;
	now = WMGetWidgetPreferredSize(v->self);
	if (now.width != was.width || now.height != was.height)
		return True;
	h = W_PreferredHeightForWidth(v->self, (int)v->size.width);
	if (inWindow(v))
		return h > (int)v->size.height;
	return h >= 0 && h != (int)v->size.height;
}

static void relayoutTop(W_View *top)
{
	if (top->self && W_CLASS(top->self) == WC_Window)
		WMRelayoutWindow((WMWindow *)top->self);
	else
		W_RelayoutBoxesIn(top);
}

/*
 * What a changed view lays out again: up to its window through what measures
 * from what it holds; or, held by what does not (a page, a tab, a frame of
 * its own size), only what is in that
 */
static void schedule(W_View *v, WMArray *tops, WMArray *roots)
{
	W_View *root = v, *top;

	while (!inWindow(root) && root->parent && root->parent->self && readsChildren(root->parent))
		root = root->parent;
	if (!inWindow(root) && root->parent && !root->flags.topLevel) {
		if (WMGetFirstInArray(roots, root) == WM_NOTFOUND)
			WMAddToArray(roots, W_RetainView(root));
	} else if ((top = W_TopLevelOfView(v)) != NULL && WMGetFirstInArray(tops, top) == WM_NOTFOUND) {
		WMAddToArray(tops, top);
	}
}

void W_RunLayout(WMScreen *scr)
{
	WMArray *queue = scr->layoutQueue, *tops, *roots;
	W_View *v, *top;
	WMArrayIterator iter;

	if (queue == NULL || WMGetArrayItemCount(queue) == 0)
		return;
	scr->layoutQueue = NULL;
	tops = WMCreateArray(4);
	roots = WMCreateArrayWithDestructor(4, releaseQueued);
	WM_ITERATE_ARRAY(queue, v, iter) {
		v->flags.layoutQueued = 0;
		if (v->flags.dead || v->flags.destroying || (!v->flags.layoutForced && !needsChanged(v))) {
			v->flags.layoutForced = 0;
			continue;
		}
		v->flags.layoutForced = 0;
		if (v->layout.same) {
			W_View *m;
			WMArrayIterator mi;

			/* the others of its group too, wherever they are */
			WM_ITERATE_ARRAY(v->layout.same->views, m, mi)
				if (!m->flags.dead && !m->flags.destroying)
					schedule(m, tops, roots);
		} else {
			schedule(v, tops, roots);
		}
	}
	WMFreeArray(queue);
	WM_ITERATE_ARRAY(tops, top, iter)
		relayoutTop(top);
	WM_ITERATE_ARRAY(roots, v, iter)
		W_RelayoutBoxRoot(v);
	WMFreeArray(tops);
	WMFreeArray(roots);
}
