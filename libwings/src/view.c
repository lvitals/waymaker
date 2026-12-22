/*
 * view.c -- WMView: the rectangle tree every widget is built on
 *
 * In WINGs each view was an X window. Here only top level views (windows,
 * panels, menus, balloons, drag icons) own a backend surface; every other
 * view is a rectangle painted into its top level's buffer, and receives
 * input by hit testing.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

const char *WMViewSizeDidChangeNotification = "WMViewSizeDidChangeNotification";
const char *WMWindowZoomDidChangeNotification = "WMWindowZoomDidChangeNotification";
const char *WMViewFocusDidChangeNotification = "WMViewFocusDidChangeNotification";
const char *WMViewRealizedNotification = "WMViewRealizedNotification";

static W_View *createView(WMScreen *screen, W_View *parent)
{
	W_View *view = wmalloc(sizeof(W_View));

	view->screen = screen;
	view->parent = parent;
	view->children = WMCreateArray(4);
	view->eventHandlers = WMCreateArrayWithDestructor(4, wfree);
	view->refCount = 1;
	view->nextResponder = parent;
	view->size.width = 10;
	view->size.height = 10;
	view->cursor = WCDefault;
	if (parent) {
		WMAddToArray(parent->children, view);
		view->backColor = WMRetainColor(screen->gray);
		view->flags.realized = parent->flags.realized;
	}
	return view;
}

W_View *W_CreateView(W_View *parent)
{
	return createView(parent->screen, parent);
}

W_View *W_CreateTopView(WMScreen *screen, WMSurfaceKind kind)
{
	W_View *view = createView(screen, NULL);

	view->flags.topLevel = 1;
	view->surfaceKind = kind;
	view->zoom = screen->defaultZoom > 0 ? screen->defaultZoom : 1.0;
	view->flags.zoomKeys = kind == WMSurfaceToplevel || kind == WMSurfacePanel;
	view->backColor = WMRetainColor(screen->gray);
	WMAddToArray(screen->topLevels, view);
	return view;
}

W_View *W_RetainView(W_View *view)
{
	view->refCount++;
	return view;
}

void W_ReleaseView(W_View *view)
{
	if (--view->refCount > 0)
		return;
	WMFreeArray(view->children);
	WMFreeArray(view->eventHandlers);
	if (view->droppableTypes)
		WMFreeArray(view->droppableTypes);
	WMReleaseColor(view->backColor);
	WMReleasePixmap(view->backImage);
	WMReleasePixmap(view->dragImage);
	wfree(view->balloonText);
	wfree(view->accessibleName);
	wfree(view->foreignParent);
	wfree(view);
}

W_View *W_TopLevelOfView(W_View *view)
{
	while (view && !view->flags.topLevel)
		view = view->parent;
	return view;
}

/* the box of the view in its surface (zoomed, past the margins the surface has around it) */
void WMSetViewTextInput(WMView *view, Bool active, int x, int y, unsigned width, unsigned height)
{
	W_View *top = W_TopLevelOfView(view), *v;
	WMBackend *b = view ? view->screen->backend : NULL;
	double z;

	if (top == NULL || top->surface == NULL || b == NULL || b->ops->textInput == NULL)
		return;
	for (v = view; v && v != top; v = v->parent) {
		x += v->pos.x;
		y += v->pos.y;
	}
	z = top->zoom > 0 ? top->zoom : 1.0;
	b->ops->textInput(b, top->surface, active, (int)((x + top->expandLeft) * z), (int)((y + top->expandTop) * z),
			  (int)(width * z), (int)(height * z));
}

/* the whole view is the cursor's box (a text field) */
void W_ViewTextInput(W_View *view, Bool active)
{
	if (view)
		WMSetViewTextInput(view, active, 0, 0, view->size.width, view->size.height);
}

WMSurface *W_ViewSurface(WMView *view)
{
	W_View *top = W_TopLevelOfView(view);

	return top ? top->surface : NULL;
}

void W_SetSurfaceScale(WMSurface *surface, double scale)
{
	WMBackend *b = surface->backend;

	if (scale <= 0)
		scale = 1.0;
	if (surface->scale == scale)
		return;
	surface->scale = scale;
	if (b->ops->resizeSurface(b, surface, surface->width, surface->height) && surface->view)
		W_InvalidateView(surface->view);
}

Bool W_IsAncestorOf(W_View *ancestor, W_View *view)
{
	while (view) {
		if (view == ancestor)
			return True;
		view = view->parent;
	}
	return False;
}

Bool W_IsViewVisible(W_View *view)
{
	while (view) {
		if (!view->flags.mapped)
			return False;
		if (view->flags.topLevel)
			return view->surface != NULL;
		view = view->parent;
	}
	return False;
}

WMPoint W_ViewPositionInTopLevel(W_View *view)
{
	WMPoint p = { 0, 0 };

	while (view && !view->flags.topLevel) {
		p.x += view->pos.x;
		p.y += view->pos.y;
		view = view->parent;
	}
	return p;
}

/* --- damage ------------------------------------------------------------ */

void W_InvalidateView(W_View *view)
{
	W_View *top = W_TopLevelOfView(view);
	WMPoint pos;
	WMRect r;

	if (top == NULL || view->flags.dead)
		return;
	pos = W_ViewPositionInTopLevel(view);
	r = wmkrect(pos.x, pos.y, view->size.width, view->size.height);
	if (!top->damaged) {
		top->damage = r;
		top->damaged = True;
		W_WakeEventLoop();	/* painted at the next run */
	} else {
		int x1 = WMIN(top->damage.pos.x, r.pos.x), y1 = WMIN(top->damage.pos.y, r.pos.y);
		int x2 = WMAX(top->damage.pos.x + (int)top->damage.size.width, r.pos.x + (int)r.size.width);
		int y2 = WMAX(top->damage.pos.y + (int)top->damage.size.height,
			      r.pos.y + (int)r.size.height);

		top->damage = wmkrect(x1, y1, (unsigned)(x2 - x1), (unsigned)(y2 - y1));
	}
}

void W_RedisplayView(W_View *view)
{
	W_InvalidateView(view);
}

void WMRedisplayViewRect(WMView *view, int x, int y, unsigned width, unsigned height)
{
	W_View *top = W_TopLevelOfView(view);
	WMPoint pos;
	WMRect r;

	if (top == NULL || view->flags.dead || width == 0 || height == 0)
		return;
	pos = W_ViewPositionInTopLevel(view);
	r = wmkrect(pos.x + x, pos.y + y, width, height);
	if (!top->damaged) {
		top->damage = r;
		top->damaged = True;
		W_WakeEventLoop();	/* painted at the next run */
	} else {
		int x1 = WMIN(top->damage.pos.x, r.pos.x), y1 = WMIN(top->damage.pos.y, r.pos.y);
		int x2 = WMAX(top->damage.pos.x + (int)top->damage.size.width, r.pos.x + (int)r.size.width);
		int y2 = WMAX(top->damage.pos.y + (int)top->damage.size.height, r.pos.y + (int)r.size.height);

		top->damage = wmkrect(x1, y1, (unsigned)(x2 - x1), (unsigned)(y2 - y1));
	}
}

/* --- painting ---------------------------------------------------------- */

void W_PaintViewTree(W_View *view, WMPainter *p)
{
	WMPoint origin = { p->ox, p->oy };
	W_View *child;
	WMArrayIterator iter;

	unsigned opacity = p->opacity;

	if (!view->flags.mapped || view->fade == 255)
		return;
	/* a view fading (WMSetViewOpacity): it and what it holds, at its opacity within its parent's */
	if (view->fade)
		p->opacity = p->opacity * (255u - view->fade) / 255u;

	W_RoundCorners *corners = NULL;

	WMPainterPushClip(p, 0, 0, view->size.width, view->size.height);
	if (p->clip.size.width > 0 && p->clip.size.height > 0) {
		/* the soft look, a rounded view inside another: what is behind kept for its corners (square
		 * against its parent's edge, as a bar along it) */
		if (view->roundKind && view->parent && view->screen->look.soft && view->pos.x > 0 && view->pos.y > 0 &&
		    view->pos.x + (int)view->size.width < (int)view->parent->size.width &&
		    view->pos.y + (int)view->size.height < (int)view->parent->size.height) {
			int r = W_BezelRadius(view->screen, (W_BezelKind)(view->roundKind - 1), view->size.width,
					      view->size.height);

			if (r > 0)
				corners = W_SaveRoundCorners(p, view->size.width, view->size.height, r);
		}
		if (!view->flags.transparent) {
			if (view->backImage) {
				/* tiled background pixmap */
				WMSize s = WMGetPixmapSize(view->backImage);
				int x, y;

				for (y = 0; y < (int)view->size.height; y += (int)s.height)
					for (x = 0; x < (int)view->size.width; x += (int)s.width)
						WMPaintPixmap(p, view->backImage, x, y);
			} else if (view->backColor) {
				WMPaintFillRect(p, view->backColor, 0, 0, view->size.width,
						view->size.height);
			}
		}
		if (view->paintProc)
			view->paintProc(view, p, view->paintData);

		WM_ITERATE_ARRAY(view->children, child, iter) {
			if (!child->flags.mapped)
				continue;
			W_PainterSetOrigin(p, origin.x + child->pos.x, origin.y + child->pos.y);
			W_PaintViewTree(child, p);
		}
		W_PainterSetOrigin(p, origin.x, origin.y);
		if (view->overPaintProc)
			view->overPaintProc(view, p, view->paintData);
		W_RestoreRoundCorners(p, corners);
	}
	WMPainterPopClip(p);
	p->opacity = opacity;
}

void W_FlushTopLevel(W_View *top)
{
	WMPainter painter;
	WMRect damage;

	if (!top->damaged || top->surface == NULL || !top->flags.mapped)
		return;
	/* the last picture not shown yet: this one later, with what changes meanwhile */
	if (top->screen->backend->ops->surfaceBusy &&
	    top->screen->backend->ops->surfaceBusy(top->screen->backend, top->surface))
		return;
	damage = top->damage;
	top->damaged = False;

	W_InitPainterForSurface(&painter, top->screen, top->surface);
	/* repaint the damaged area: everything outside it is unchanged */
	painter.clip = damage;
	{
		WMRect full = wmkrect(0, 0, top->size.width, top->size.height);
		int x1 = WMAX(damage.pos.x, 0), y1 = WMAX(damage.pos.y, 0);
		int x2 = WMIN(damage.pos.x + (int)damage.size.width, (int)full.size.width);
		int y2 = WMIN(damage.pos.y + (int)damage.size.height, (int)full.size.height);

		if (x2 <= x1 || y2 <= y1)
			return;
		painter.clip = wmkrect(x1, y1, (unsigned)(x2 - x1), (unsigned)(y2 - y1));
		damage = painter.clip;
	}
	/* a top level surface starts from transparent black */
	W_PaintSetRect(&painter, damage.pos.x, damage.pos.y, damage.size.width, damage.size.height, 0);
	W_PaintViewTree(top, &painter);
	if (W_ViewZoom(top) != 1.0) {
		/* the damage in surface units, rounded outwards */
		double z = W_ViewZoom(top);
		int x1 = (int)floor(damage.pos.x * z), y1 = (int)floor(damage.pos.y * z);
		int x2 = (int)ceil((damage.pos.x + (int)damage.size.width) * z);
		int y2 = (int)ceil((damage.pos.y + (int)damage.size.height) * z);

		x2 = WMIN(x2, (int)top->surface->width);
		y2 = WMIN(y2, (int)top->surface->height);
		damage = wmkrect(x1, y1, (unsigned)WMAX(1, x2 - x1), (unsigned)WMAX(1, y2 - y1));
	}
	top->screen->backend->ops->present(top->screen->backend, top->surface, damage);
}

/* --- realize / map ----------------------------------------------------- */

static void realizeChildren(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;

	view->flags.realized = 1;
	WM_ITERATE_ARRAY(view->children, child, iter) {
		realizeChildren(child);
	}
}

void W_RealizeView(W_View *view)
{
	W_View *top = W_TopLevelOfView(view);
	WMBackend *backend = view->screen->backend;

	if (top == NULL)
		return;
	if (top->surface == NULL) {
		WMSurface *s = wmalloc(sizeof(WMSurface));

		s->backend = backend;
		s->view = top;
		s->kind = top->surfaceKind;
		s->followsPointer = top->followsPointer;
		s->foreignParent = top->foreignParent ? wstrdup(top->foreignParent) : NULL;
		s->fullscreen = top->fullscreen;
		s->fullscreenOutput = top->fullscreenOutput;
		/* menus, balloons and panels take the zoom of their owner */
		if (top->ownerView && W_TopLevelOfView(top->ownerView))
			top->zoom = W_ViewZoom(top->ownerView);
		s->x = top->pos.x;
		s->y = top->pos.y;
		s->width = W_ZoomLength(top->size.width, W_ViewZoom(top));
		s->height = W_ZoomLength(top->size.height, W_ViewZoom(top));
		top->pinnedSurface.width = top->pinnedSurface.height = 0;
		s->level = top->level;
		s->scale = 1.0;
		if (top->ownerView && top->ownerView->surface) {
			s->parent = top->ownerView->surface;
			s->scale = s->parent->scale;	/* menus and panels start at the owner's scale */
		}
		if (!backend->ops->createSurface(backend, s)) {
			werror("the %s backend could not create a %ux%u surface", backend->ops->name,
			       s->width, s->height);
			wfree(s);
			return;
		}
		top->surface = s;
		if (backend->ops->updateSurfaceInfo)
			backend->ops->updateSurfaceInfo(backend, s);
		realizeChildren(top);
		WMPostNotificationName(WMViewRealizedNotification, top, NULL);
	} else {
		realizeChildren(view);
	}
	W_InvalidateView(top);
}

static Bool isLiveBox(W_View *v)
{
	return v && v->self && !v->flags.dead && !v->flags.destroying && W_CLASS(v->self) == WC_Box;
}

/*
 * The outermost view hidden, itself or one holding it, its window too (one
 * being made, not shown yet): NULL when it shows
 */
static W_View *hiddenView(W_View *view)
{
	W_View *hidden = NULL;

	for (; view && !view->flags.topLevel; view = view->parent)
		if (!view->flags.mapped)
			hidden = view;
	if (view && !view->flags.mapped)
		hidden = view;
	return hidden;
}

/*
 * What a box holds changed (a widget added, removed, shown or hidden, its
 * layout parameters) or how it lays them out: the box closes up or makes
 * room (a hidden one takes none). The box's own size may change with it, so
 * the outermost of the boxes holding it is laid out again, and the ones in
 * it, once at the next flush however many changes came before (a size read
 * meanwhile lays it out first, W_SettleLayout); and its window, when that
 * box needs another size now (W_InvalidateLayout).
 * In what is hidden (a page not shown, a tab not chosen, a window being
 * made) nothing is seen of it: the boxes are laid out when it shows, once,
 * not at each widget added to them. During a pass (what the layout itself
 * changes) at once, as the pass goes on.
 */
void W_BoxChanged(W_View *box)
{
	W_View *top = box, *hidden;

	if (!isLiveBox(box))
		return;
	W_ForgetMeasure(box);
	if ((hidden = hiddenView(box)) != NULL) {
		hidden->flags.layoutPending = 1;
		return;
	}
	while (isLiveBox(top->parent))
		top = top->parent;
	if (box->screen->layoutDepth > 0)
		W_RelayoutBox(top->self);
	else
		W_QueueArrange(top);
	W_InvalidateLayout(top);
}

/* a widget of a box shown or hidden, or its layout parameters changed */
void W_BoxChildChanged(W_View *view)
{
	if (!view->flags.destroying)
		W_BoxChanged(view->parent);
}

/* a view whose holder does not measure from it (a page, a tab, a frame of its own size): its boxes again, or
 * when it shows */
void W_RelayoutBoxRoot(W_View *root)
{
	W_View *hidden;

	if (root->flags.dead || root->flags.destroying)
		return;
	if ((hidden = hiddenView(root)) != NULL) {
		hidden->flags.layoutPending = 1;
		return;
	}
	if (isLiveBox(root))
		W_RelayoutBox(root->self);
	else
		W_RelayoutBoxesIn(root);
}

/* a view shown: what was laid out while it was hidden is laid out now */
static void layoutWhenShown(W_View *view)
{
	W_View *hidden;

	if (!view->flags.layoutPending || view->flags.destroying)
		return;
	if ((hidden = hiddenView(view->parent)) != NULL) {
		hidden->flags.layoutPending = 1;	/* still in one hidden: when that shows */
		return;
	}
	view->flags.layoutPending = 0;
	if (isLiveBox(view))
		W_RelayoutBox(view->self);
	else
		W_RelayoutBoxesIn(view);
}

void W_MapView(W_View *view)
{
	if (view->flags.mapped)
		return;
	if (view->flags.topLevel) {
		if (view->surface == NULL)
			W_RealizeView(view);
		if (view->surface == NULL)
			return;
		view->flags.mapped = 1;
		view->surface->mapped = True;
		view->screen->backend->ops->mapSurface(view->screen->backend, view->surface, True);
		W_InvalidateView(view);
		W_TopLevelMapped(view);
		/* what was laid out while it was being made or hidden (a window without a layout of its own) */
		if (view->flags.layoutPending) {
			view->flags.layoutPending = 0;
			W_RelayoutBoxesIn(view);
		}
		return;
	}
	view->flags.mapped = 1;
	W_InvalidateView(view);
	W_SendSyntheticEvent(view, MapNotify);
	W_BoxChildChanged(view);
	layoutWhenShown(view);
}

void W_UnmapView(W_View *view)
{
	if (!view->flags.mapped)
		return;
	view->flags.mapped = 0;
	if (view->flags.topLevel) {
		if (view->surface) {
			view->surface->mapped = False;
			view->screen->backend->ops->mapSurface(view->screen->backend, view->surface, False);
		}
		W_TopLevelUnmapped(view);
	} else {
		if (view->parent)
			W_InvalidateView(view->parent);
		W_SendSyntheticEvent(view, UnmapNotify);
		W_BoxChildChanged(view);
	}
}

void W_MapSubviews(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (!child->flags.topLevel)
			W_MapView(child);
	}
}

void W_UnmapSubviews(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->children, child, iter) {
		W_UnmapView(child);
	}
}

/* --- destroy ----------------------------------------------------------- */

void W_DestroyView(W_View *view)
{
	WMEvent ev;
	void *self = view->self;	/* freed by its DestroyNotify handler: only its address is used after */

	if (view->flags.destroying)
		return;
	view->flags.destroying = 1;
	W_RetainView(view);
	/* one of a box gone: the box closes up at the flush (it leaves the box there, forgetDead) */
	if (!view->flags.topLevel)
		W_BoxChanged(view->parent);
	if (view->flags.layoutQueued && view->screen->layoutQueue) {
		view->flags.layoutQueued = 0;	/* gone: nothing of it to lay out */
		WMRemoveFromArray(view->screen->layoutQueue, view);
		if (WMGetArrayItemCount(view->screen->layoutQueue) == 0) {	/* nothing left to lay out: no queue */
			WMFreeArray(view->screen->layoutQueue);
			view->screen->layoutQueue = NULL;
		}
	}
	if (view->flags.arrangeQueued && view->screen->arrangeQueue) {
		view->flags.arrangeQueued = 0;	/* gone: nothing of it to arrange */
		WMRemoveFromArray(view->screen->arrangeQueue, view);
		if (WMGetArrayItemCount(view->screen->arrangeQueue) == 0) {
			WMFreeArray(view->screen->arrangeQueue);
			view->screen->arrangeQueue = NULL;
		}
	}
	W_LeaveSameWidth(view);	/* the others of its group as wide as the widest of them, not of it */

	/* children first (front to back keeps sibling order irrelevant) */
	while (WMGetArrayItemCount(view->children) > 0) {
		W_View *child = WMGetFromArray(view->children, WMGetArrayItemCount(view->children) - 1);

		if (child->self)
			WMDestroyWidget(child->self);
		else
			W_DestroyView(child);
		/* a widget may keep its view alive; make sure it is detached */
		if (WMGetArrayItemCount(view->children) > 0 &&
		    WMGetFromArray(view->children, WMGetArrayItemCount(view->children) - 1) == child)
			WMRemoveFromArray(view->children, child);
	}

	if (view->flags.mapped && !view->flags.topLevel && view->parent)
		W_InvalidateView(view->parent);

	W_ViewDestroyed(view);	/* focus, grabs, pointer */
	W_DragViewDestroyed(view);
	W_SelectionViewDestroyed(view);
	/*
	 * What was left for later about the view or its widget never comes: its timers and idle
	 * work, the observers it registered and the observations of it (what a program forgot to
	 * remove would otherwise run with a widget freed, or hear of another made at its address).
	 */
	WMDeleteTimerWithClientData(view);
	WMDeleteIdleWithClientData(view);
	if (self) {
		WMDeleteTimerWithClientData(self);
		WMDeleteIdleWithClientData(self);
	}

	memset(&ev, 0, sizeof(ev));
	ev.type = DestroyNotify;
	ev.view = view;
	ev.window = W_TopLevelOfView(view);
	ev.time = W_CurrentTime();
	W_CallEventHandlers(view, &ev);
	WMRemoveNotificationObserver(view);
	W_RemoveObservationsOfObject(view);
	if (self) {
		WMRemoveNotificationObserver(self);
		W_RemoveObservationsOfObject(self);
	}

	if (view->parent) {
		WMRemoveFromArray(view->parent->children, view);
		if (view->parent->focusedView == view)
			view->parent->focusedView = NULL;
	}
	if (view->flags.topLevel) {
		WMRemoveFromArray(view->screen->topLevels, view);
		if (view->surface) {
			view->screen->backend->ops->destroySurface(view->screen->backend, view->surface);
			wfree(view->surface->title);
			wfree(view->surface->foreignParent);
			wfree(view->surface);
			view->surface = NULL;
		}
		/* panels and popups owned by this view lose their owner */
		{
			W_View *other;
			WMArrayIterator iter;

			WM_ITERATE_ARRAY(view->screen->topLevels, other, iter) {
				if (other->ownerView == view)
					other->ownerView = NULL;
			}
		}
	}
	view->flags.dead = 1;
	view->flags.mapped = 0;
	view->parent = NULL;
	view->self = NULL;
	W_ReleaseView(view);	/* the retain above */
	W_ReleaseView(view);	/* the creation reference */
}

/* --- geometry ---------------------------------------------------------- */

/* where a view of this size goes in the room between the offsets; one larger than it: at its start */
static int alignedAt(int align, int start, int room, int size)
{
	if (size < room && align == WMLayoutAlignCenter)
		return start + (room - size) / 2;
	return size < room && align == WMLayoutAlignEnd ? start + room - size : start;
}

/* a view that follows its parent (WMSetViewExpandsToParent, WMSetViewAlignsInParent) put where it goes in it */
static void followParent(W_View *view)
{
	WMSize parent = view->parent->size;
	int w = (int)parent.width - view->expandLeft - view->expandRight;
	int h = (int)parent.height - view->expandTop - view->expandBottom;

	if (view->flags.expandsToParent) {
		W_MoveView(view, view->expandLeft, view->expandTop);
		W_ResizeView(view, (unsigned)WMAX(w, 1), (unsigned)WMAX(h, 1));
	} else {
		W_MoveView(view, alignedAt(view->alignInParent[0], view->expandLeft, w, (int)view->size.width),
			   alignedAt(view->alignInParent[1], view->expandTop, h, (int)view->size.height));
	}
}

static void adjustFollowingChildren(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (child->flags.expandsToParent || child->flags.alignsInParent)
			followParent(child);
	}
}

void W_MoveView(W_View *view, int x, int y)
{
	if (view->delegate && view->delegate->willMove)
		view->delegate->willMove(view->delegate, view, &x, &y);
	if (view->pos.x == x && view->pos.y == y)
		return;
	if (view->flags.topLevel) {
		W_MoveTopLevel(view, x, y);
	} else {
		if (view->flags.mapped && view->parent)
			W_InvalidateView(view->parent);
		view->pos.x = x;
		view->pos.y = y;
		W_InvalidateView(view);
	}
	if (view->delegate && view->delegate->didMove)
		view->delegate->didMove(view->delegate, view);
}

void W_MoveTopLevel(W_View *top, int x, int y)
{
	top->pos.x = x;
	top->pos.y = y;
	if (top->surface) {
		top->surface->x = x;
		top->surface->y = y;
		top->screen->backend->ops->moveSurface(top->screen->backend, top->surface, x, y);
	}
}

void W_ResizeView(W_View *view, unsigned width, unsigned height)
{
	if (view->delegate && view->delegate->willResize)
		view->delegate->willResize(view->delegate, view, &width, &height);
	if (width == 0)
		width = 1;
	if (height == 0)
		height = 1;
	if (view->size.width == width && view->size.height == height)
		return;

	if (!view->flags.topLevel && view->flags.mapped && view->parent)
		W_InvalidateView(view->parent);
	view->size.width = width;
	view->size.height = height;

	if (view->flags.topLevel && view->surface)
		W_UpdateTopLevelSurfaceSize(view);
	W_InvalidateView(view);
	if (view->flags.alignsInParent && view->parent)
		followParent(view);	/* another size: in its place again */
	adjustFollowingChildren(view);

	if (view->delegate && view->delegate->didResize)
		view->delegate->didResize(view->delegate, view);
	if (view->flags.notifySizeChanged)
		WMPostNotificationName(WMViewSizeDidChangeNotification, view, NULL);
	if (view->resizeAction)
		view->resizeAction(view->self, view->resizeData);
}

void W_RaiseView(W_View *view)
{
	if (view->flags.topLevel) {
		if (view->surface && view->screen->backend->ops->raiseSurface)
			view->screen->backend->ops->raiseSurface(view->screen->backend, view->surface);
		return;
	}
	if (view->parent) {
		WMRemoveFromArray(view->parent->children, view);
		WMAddToArray(view->parent->children, view);
		W_InvalidateView(view);
	}
}

void W_LowerView(W_View *view)
{
	if (view->flags.topLevel) {
		if (view->surface && view->screen->backend->ops->lowerSurface)
			view->screen->backend->ops->lowerSurface(view->screen->backend, view->surface);
		return;
	}
	if (view->parent) {
		WMRemoveFromArray(view->parent->children, view);
		WMInsertInArray(view->parent->children, 0, view);
		W_InvalidateView(view->parent);
	}
}

void W_ReparentView(W_View *view, W_View *newParent, int x, int y)
{
	if (view->flags.topLevel || newParent == NULL || W_IsAncestorOf(view, newParent)) {
		wwarning("invalid reparent of a view");
		return;
	}
	if (view->parent && view->parent != newParent && isLiveBox(view->parent))
		W_BoxForgetView(view->parent->self, view);	/* moved out of its box: no longer laid out there */
	if (view->parent) {
		if (view->flags.mapped)
			W_InvalidateView(view->parent);
		WMRemoveFromArray(view->parent->children, view);
		{
			W_View *top = W_TopLevelOfView(view->parent);

			if (top && W_IsAncestorOf(view, top->focusedView))
				top->focusedView = NULL;
		}
	}
	if (view->nextResponder == view->parent)
		view->nextResponder = newParent;
	view->parent = newParent;
	WMAddToArray(newParent->children, view);
	view->pos.x = x;
	view->pos.y = y;
	if (newParent->flags.realized)
		realizeChildren(view);
	W_InvalidateView(view);
}

void W_SetViewBackgroundColor(W_View *view, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(view->backColor);
	view->backColor = color;
	W_InvalidateView(view);
}

void W_SetViewBackgroundPixmap(W_View *view, WMPixmap *pix)
{
	WMRetainPixmap(pix);
	WMReleasePixmap(view->backImage);
	view->backImage = pix;
	W_InvalidateView(view);
}

/* shown at once when the pointer is over the view (a link under it), else when it comes */
void W_SetViewCursor(W_View *view, WMCursorShape cursor)
{
	WMScreen *scr = view->screen;
	W_View *top;

	if (view->cursor == cursor)
		return;
	view->cursor = cursor;
	if (scr && scr->pointerView == view && !view->flags.dead && (top = W_TopLevelOfView(view)) && top->surface &&
	    scr->backend->ops->setCursor)
		scr->backend->ops->setCursor(scr->backend, top->surface, cursor);
}

void WMSetViewCursor(WMView *view, WMCursorShape cursor)
{
	W_SetViewCursor(view, cursor);
}

void W_SetViewTitle(W_View *top, const char *title)
{
	if (top->surface == NULL)
		return;
	wfree(top->surface->title);
	/* the compositor takes only valid UTF-8: a program's title may be anything (a terminal's) */
	top->surface->title = title ? wutf8_valid(title) : NULL;
	if (top->screen->backend->ops->updateSurfaceInfo)
		top->screen->backend->ops->updateSurfaceInfo(top->screen->backend, top->surface);
}

void W_UpdateTopLevelHints(W_View *top)
{
	if (top->surface && top->screen->backend->ops->updateSurfaceInfo)
		top->screen->backend->ops->updateSurfaceInfo(top->screen->backend, top->surface);
}

/* --- hit testing ------------------------------------------------------- */

static W_View *hitTest(W_View *view, int x, int y)
{
	W_View *child;
	WMArrayIterator iter;

	/* front most child first */
	WM_ETARETI_ARRAY(view->children, child, iter) {
		if (!child->flags.mapped || child->flags.topLevel || child->flags.ignoreMouse)
			continue;
		if (x >= child->pos.x && y >= child->pos.y &&
		    x < child->pos.x + (int)child->size.width && y < child->pos.y + (int)child->size.height)
			return hitTest(child, x - child->pos.x, y - child->pos.y);
	}
	return view;
}

W_View *W_ViewAtPoint(W_View *top, int x, int y)
{
	if (x < 0 || y < 0 || x >= (int)top->size.width || y >= (int)top->size.height)
		return top;
	return hitTest(top, x, y);
}

/* ------------------------------------------------------------------ */
/* Public view API                                                    */
/* ------------------------------------------------------------------ */

WMView *WMCreateView(WMView *parent, void *widget)
{
	W_View *view = W_CreateView(parent);

	view->self = widget;
	return view;
}

void WMSetViewPaintProc(WMView *view, WMViewPaintProc *proc, void *clientData)
{
	view->paintProc = proc;
	view->paintData = clientData;
	W_InvalidateView(view);
}

/* drawn over the views inside it: a border they must not cover (the soft look's rounded corners) */
void W_SetViewRoundKind(W_View *view, int kind)
{
	unsigned char k = kind < 0 ? 0 : (unsigned char)(kind + 1);

	if (view->roundKind == k)
		return;
	view->roundKind = k;
	W_InvalidateView(view);
}

void W_SetViewOverPaintProc(WMView *view, WMViewPaintProc *proc)
{
	view->overPaintProc = proc;
	W_InvalidateView(view);
}

void WMSetViewOpacity(WMView *view, float opacity)
{
	unsigned char fade = opacity >= 1 ? 0 : opacity <= 0 ? 255 : (unsigned char)(255 - (unsigned)(opacity * 255 + 0.5f));

	if (fade == view->fade)
		return;
	view->fade = fade;
	W_InvalidateView(view);	/* its area painted again from the top level: what is under it too */
}

float WMGetViewOpacity(WMView *view)
{
	return (255 - view->fade) / 255.0f;
}

void WMSetViewAcceptsFocus(WMView *view, Bool flag)
{
	view->flags.acceptsFocus = flag ? 1 : 0;
}

void WMSetViewHandlesTab(WMView *view, Bool flag)
{
	view->flags.handlesTab = flag ? 1 : 0;
}

void WMSetViewHandlesZoomKeys(WMView *view, Bool flag)
{
	view->flags.handlesZoomKeys = flag ? 1 : 0;
}

void WMSetViewHandlesWheel(WMView *view, Bool flag)
{
	view->flags.handlesWheel = flag ? 1 : 0;
}

void WMSetViewTransparent(WMView *view, Bool flag)
{
	view->flags.transparent = flag ? 1 : 0;
	W_InvalidateView(view);
}

void WMSetViewNotifySizeChanges(WMView *view, Bool flag)
{
	view->flags.notifySizeChanged = flag ? 1 : 0;
}

static void setOffsets(W_View *view, int top, int left, int right, int bottom)
{
	view->expandTop = top;
	view->expandLeft = left;
	view->expandRight = right;
	view->expandBottom = bottom;
	if (view->parent)
		followParent(view);
}

void WMSetViewExpandsToParent(WMView *view, int topOffs, int leftOffs, int rightOffs,
			      int bottomOffs)
{
	view->flags.expandsToParent = 1;
	view->flags.alignsInParent = 0;
	setOffsets(view, topOffs, leftOffs, rightOffs, bottomOffs);
}

void WMSetViewAlignsInParent(WMView *view, WMLayoutAlign horizontal, WMLayoutAlign vertical, int topOffs,
			     int leftOffs, int rightOffs, int bottomOffs)
{
	view->flags.expandsToParent = 0;
	view->flags.alignsInParent = 1;
	view->alignInParent[0] = (unsigned char)horizontal;
	view->alignInParent[1] = (unsigned char)vertical;
	setOffsets(view, topOffs, leftOffs, rightOffs, bottomOffs);
}

/* read by the program: what is pending laid out first (W_SettleLayout) */
WMSize WMGetViewSize(WMView *view)
{
	W_SettleLayout(view);
	return view->size;
}

WMPoint WMGetViewPosition(WMView *view)
{
	W_SettleLayout(view);
	return view->pos;
}

WMPoint WMGetViewScreenPosition(WMView *view)
{
	W_View *top;
	WMPoint p;

	W_SettleLayout(view);
	top = W_TopLevelOfView(view);
	p = W_ViewPositionInTopLevel(view);

	if (top) {
		double z = W_ViewZoom(top);

		/* root coordinates are in surface units */
		p.x = top->pos.x + (int)floor(p.x * z + 0.5);
		p.y = top->pos.y + (int)floor(p.y * z + 0.5);
	}
	return p;
}

/* --- zoom ---------------------------------------------------------------- */

double W_ViewZoom(W_View *view)
{
	W_View *top = view ? W_TopLevelOfView(view) : NULL;

	return top && top->zoom > 0 ? top->zoom : 1.0;
}

unsigned W_ZoomLength(unsigned length, double zoom)
{
	unsigned v;

	if (zoom == 1.0 || zoom <= 0)
		return length;
	v = (unsigned)floor(length * zoom + 0.5);
	return v ? v : 1;
}

void W_UpdateTopLevelSurfaceSize(W_View *top)
{
	WMBackend *b = top->screen->backend;
	WMSurface *s = top->surface;
	unsigned w, h;

	if (s == NULL)
		return;
	if (top->pinnedSurface.width && top->size.width == top->pinnedView.width &&
	    top->size.height == top->pinnedView.height) {
		/* the size the compositor gave: a maximized window never larger than its place */
		w = top->pinnedSurface.width;
		h = top->pinnedSurface.height;
	} else {
		top->pinnedSurface.width = top->pinnedSurface.height = 0;
		w = W_ZoomLength(top->size.width, W_ViewZoom(top));
		h = W_ZoomLength(top->size.height, W_ViewZoom(top));
	}
	/* a new zoom at the same surface size still needs a new buffer of pixels */
	if (b->ops->resizeSurface(b, s, w, h)) {
		s->width = w;
		s->height = h;
	}
	W_InvalidateView(top);
}

double W_FollowOwnerZoom(W_View *top)
{
	double z;

	if (top == NULL || !top->flags.topLevel || top->ownerView == NULL || W_TopLevelOfView(top->ownerView) == NULL)
		return W_ViewZoom(top);
	z = W_ViewZoom(top->ownerView);
	if (fabs(z - (top->zoom > 0 ? top->zoom : 1.0)) > 1e-6) {
		top->zoom = z;
		W_UpdateTopLevelSurfaceSize(top);
	}
	return z;
}

int W_ScreenLength(W_View *view, unsigned length)
{
	double z = W_ViewZoom(view);

	return z == 1.0 ? (int)length : (int)floor(length * z + 0.5);
}

void WMMoveView(WMView *view, int x, int y)
{
	W_MoveView(view, x, y);
}

void WMResizeView(WMView *view, unsigned int width, unsigned int height)
{
	W_ResizeView(view, width, height);
}

void WMMapView(WMView *view)
{
	W_MapView(view);
}

void WMUnmapView(WMView *view)
{
	W_UnmapView(view);
}

void WMDestroyView(WMView *view)
{
	W_DestroyView(view);
}

void WMRedisplayView(WMView *view)
{
	W_InvalidateView(view);
}

WMView *WMGetViewParent(WMView *view)
{
	return view->parent;
}

WMView *WMGetViewTopLevel(WMView *view)
{
	return W_TopLevelOfView(view);
}

WMView *WMViewAtPoint(WMView *topLevel, int x, int y)
{
	return W_ViewAtPoint(topLevel, x, y);
}

WMWidget *WMWidgetOfView(WMView *view)
{
	return view->self;
}
