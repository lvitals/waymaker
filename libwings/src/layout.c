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

/* the views as wide as the widest of them (WMSetLayoutSameWidth): held by each, gone with the last */
typedef struct W_SameWidth {
	WMArray *views;	/* not retained: each leaves when it is destroyed */
	unsigned pass;	/* the pass that found the widest (0: none) */
	unsigned width;	/* the widest of them in that pass */
} W_SameWidth;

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

/* --- a layout pass: measure, width to height, arrange ---------------------------------------------- */

static Bool readsChildren(W_View *parent);
static int heightAt(W_View *view, int width);

/* the views of one pass: measured, and given a width, by this pass */
static Bool measuredNow(W_View *view)
{
	return view->screen->layoutDepth > 0 && view->measuredPass == view->screen->layoutPass;
}

/* what the widget needs, from its procs; one side given, the other measured at it */
static WMSize measureOwn(W_View *view)
{
	const WMMeasureProcs *m = view->measure;
	WMSize size = view->size;

	if (view->preferred.width && view->preferred.height)
		return view->preferred;
	if (m && m->preferredSize)
		size = m->preferredSize(view->self);	/* else the size it was given */
	/* one side given, the other measured: a text that wraps as tall as it is at the width given */
	if (view->preferred.width) {
		size.width = view->preferred.width;
		if (!view->preferred.height) {
			int h = heightAt(view, (int)size.width);

			if (h >= 0)
				size.height = (unsigned)h;
		}
	}
	if (view->preferred.height)
		size.height = view->preferred.height;
	return size;
}

/*
 * Phase 1, from the leaves up: the view measured by its procs, which ask for
 * what they read of the widgets in it (a box its widgets, a frame its box;
 * a scroll view nothing of what it scrolls), each measured there. Each view
 * once a pass.
 */
static void measureTree(W_View *view)
{
	if (measuredNow(view))
		return;
	/* its own (one side given: its height at that width, phase 2) */
	view->measuredPass = view->screen->layoutPass;
	view->atWidth = -1;
	view->natural = measureOwn(view);
}

/*
 * Phase 2: how tall at the width it gets, a box giving each of its widgets
 * its width first (its procs). Once a pass for each width it is given.
 */
static int heightAt(W_View *view, int width)
{
	const WMMeasureProcs *m = view->measure;

	if (view->preferred.height || m == NULL || m->heightForWidth == NULL)
		return -1;
	if (measuredNow(view) && view->atWidth == width)
		return view->atHeight;
	measureTree(view);
	view->atHeight = m->heightForWidth(view->self, width);
	view->atWidth = width;
	return view->atHeight;
}

WMSize WMGetWidgetPreferredSize(WMWidget *w)
{
	W_View *view = W_VIEW(w);
	WMSize size;

	W_BeginLayout(view->screen);
	if (W_WidgetMeasures(w)) {
		measureTree(view);
		size = view->natural;
	} else {
		size = measureOwn(view);	/* the size it keeps (no procs): what it has now */
	}
	W_EndLayout(view->screen);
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
	int h;

	if (view->preferred.height || view->measure == NULL || view->measure->heightForWidth == NULL)
		return -1;
	W_BeginLayout(view->screen);
	h = heightAt(view, width);
	W_EndLayout(view->screen);
	return h;
}

/*
 * Changed while a pass runs (a widget shown, a text set by an action the
 * layout called): measured again in it, and what holds it, and the boxes of
 * the others of its width group. Outside a pass the next one measures all.
 */
void W_ForgetMeasure(W_View *view)
{
	W_View *v;

	if (view->screen->layoutDepth == 0)
		return;
	for (v = view; v; v = v->flags.topLevel ? NULL : v->parent)
		v->measuredPass = 0;
	if (view->layout.same) {
		WMArrayIterator iter;
		W_View *m;

		view->layout.same->pass = 0;
		WM_ITERATE_ARRAY(view->layout.same->views, m, iter)
			for (v = m->parent; v; v = v->flags.topLevel ? NULL : v->parent)
				v->measuredPass = 0;
	}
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

WMSize W_LayoutChildPreferred(W_View *view)
{
	WMSize size = ownPreferred(view);
	W_SameWidth *same = view->layout.same;
	WMScreen *scr = view->screen;

	if (same == NULL)
		return size;
	/* the widest once a pass for the whole group, wherever its members are */
	W_BeginLayout(scr);
	if (same->pass != scr->layoutPass) {
		W_View *v;
		WMArrayIterator iter;

		same->width = 0;
		WM_ITERATE_ARRAY(same->views, v, iter)
			if (!v->flags.dead && !v->flags.destroying)
				same->width = WMAX(same->width, ownPreferred(v).width);
		same->pass = scr->layoutPass;
	}
	size.width = WMAX(size.width, same->width);
	W_EndLayout(scr);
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

/* a pass starts at depth 0: nothing it reads was measured by another */
void W_BeginLayout(WMScreen *scr)
{
	if (scr->layoutDepth++ == 0 && ++scr->layoutPass == 0)
		scr->layoutPass = 1;	/* 0 is "measured by none" */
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

	W_ForgetMeasure(view);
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
static Bool needsChanged(W_View *v, WMSize was)
{
	WMSize now;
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

void W_QueueArrange(W_View *root)
{
	WMScreen *scr = root->screen;

	if (root->flags.arrangeQueued || root->flags.dead || root->flags.destroying)
		return;
	if (scr->arrangeQueue == NULL)
		scr->arrangeQueue = WMCreateArrayWithDestructor(8, releaseQueued);
	root->flags.arrangeQueued = 1;
	WMAddToArray(scr->arrangeQueue, W_RetainView(root));
}

/* the boxes changed since the last flush, each outermost one once (one laid out with another: done) */
static void runArranges(WMScreen *scr)
{
	WMArray *queue = scr->arrangeQueue;
	W_View *v;
	WMArrayIterator iter;

	scr->arrangeQueue = NULL;
	WM_ITERATE_ARRAY(queue, v, iter)
		if (v->flags.arrangeQueued) {
			v->flags.arrangeQueued = 0;
			W_RelayoutBoxRoot(v);
		}
	WMFreeArray(queue);
}

/*
 * A size about to be read outside a pass: the boxes changed since the last
 * flush laid out, and a window being made (not shown yet) laid out at the
 * size it has, as they will be when it shows. A window's own size still
 * follows at the flush (W_RunLayout).
 */
void W_SettleLayout(W_View *view)
{
	WMScreen *scr = view->screen;
	W_View *top;

	if (scr->layoutDepth > 0)
		return;
	top = W_TopLevelOfView(view);
	if (scr->arrangeQueue == NULL && !(top && top->flags.layoutPending && !top->flags.mapped))
		return;
	W_BeginLayout(scr);
	while (scr->arrangeQueue)
		runArranges(scr);
	if (top && top->flags.layoutPending && !top->flags.mapped) {
		top->flags.layoutPending = 0;
		W_RelayoutBoxesIn(top);
	}
	W_EndLayout(scr);
}

void W_RunLayout(WMScreen *scr)
{
	WMArray *queue = scr->layoutQueue, *tops, *roots;
	W_View *v, *top;
	WMArrayIterator iter;
	WMSize *was;
	int i = 0;

	if ((queue == NULL || WMGetArrayItemCount(queue) == 0) && scr->arrangeQueue == NULL)
		return;
	scr->layoutQueue = NULL;
	if (queue == NULL)
		queue = WMCreateArray(1);
	/* one pass; what each needed taken before any is measured (measuring a box measures what is in it) */
	W_BeginLayout(scr);
	was = wmalloc(sizeof(WMSize) * (size_t)(WMGetArrayItemCount(queue) + 1));
	WM_ITERATE_ARRAY(queue, v, iter)
		was[i++] = v->natural;
	i = 0;
	/* the boxes changed since the last flush first: then whether their windows need another size */
	while (scr->arrangeQueue)
		runArranges(scr);
	tops = WMCreateArray(4);
	roots = WMCreateArrayWithDestructor(4, releaseQueued);
	WM_ITERATE_ARRAY(queue, v, iter) {
		WMSize before = was[i++];

		v->flags.layoutQueued = 0;
		if (v->flags.dead || v->flags.destroying || (!v->flags.layoutForced && !needsChanged(v, before))) {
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
	wfree(was);
	WM_ITERATE_ARRAY(tops, top, iter)
		relayoutTop(top);
	WM_ITERATE_ARRAY(roots, v, iter)
		W_RelayoutBoxRoot(v);
	WMFreeArray(tops);
	WMFreeArray(roots);
	W_EndLayout(scr);
}
