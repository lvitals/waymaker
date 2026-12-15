/*
 * dragdrop.c -- drag and drop between views of the application
 *
 * Same protocol as WINGs (dragsource.c / dragdestination.c): the source
 * view offers MIME types and an operation, the destination picks the
 * operation and the types it needs, and the data is fetched from the
 * source when it is dropped. The drag icon is a WMSurfaceDragIcon top
 * level that follows the pointer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#define DRAG_THRESHOLD 4
#define DRAG_ICON_GAP 12	/* the drag's icon this far right of and below the pointer */

static int abs_int(int v)
{
	return v < 0 ? -v : v;
}

struct W_DragOperationItem {
	WMDragOperationType type;
	char *text;
};

struct W_DragState {
	W_View *pressView;	/* draggable view under the last button 1 press */
	int pressX, pressY;	/* screen coordinates */
	Bool active;
	W_View *source;
	W_View *icon;
	int iconDX, iconDY;	/* pointer offset inside the icon */
	W_View *dest;
	WMArray *sourceTypes;	/* char*, owned by the source procs */
	WMDragOperationType wanted;
	WMDragOperationType allowed;
	unsigned dropState;	/* the modifiers held when it was dropped */
	int x, y;	/* where it is, in root coordinates */
	Bool external;
	Bool incoming;	/* another program's drag over our windows (W_DragExternalEnter) */
	WMData *(*fetch)(void *ctx, const char *type);	/* its data, from the backend */
	void *fetchCtx;	/* carried on by the compositor: out of the program's windows */
};

static W_DragState *dragState(WMScreen *scr)
{
	if (scr->drag == NULL)
		scr->drag = wmalloc(sizeof(W_DragState));
	return scr->drag;
}

/* --- operation items ------------------------------------------------- */

static void freeOperationItem(void *data)
{
	WMDragOperationItem *item = data;

	wfree(item->text);
	wfree(item);
}

WMArray *WMCreateDragOperationArray(int initialSize)
{
	return WMCreateArrayWithDestructor(initialSize, freeOperationItem);
}

WMDragOperationItem *WMCreateDragOperationItem(WMDragOperationType type, char *text)
{
	WMDragOperationItem *item = wmalloc(sizeof(WMDragOperationItem));

	item->type = type;
	item->text = wstrdup(text);
	return item;
}

WMDragOperationType WMGetDragOperationItemType(WMDragOperationItem *item)
{
	return item->type;
}

char *WMGetDragOperationItemText(WMDragOperationItem *item)
{
	return item->text;
}

/* --- source side ------------------------------------------------------ */

void WMSetViewDragImage(WMView *view, WMPixmap *dragImage)
{
	WMRetainPixmap(dragImage);
	WMReleasePixmap(view->dragImage);
	view->dragImage = dragImage;
}

void WMReleaseViewDragImage(WMView *view)
{
	WMReleasePixmap(view->dragImage);
	view->dragImage = NULL;
}

void WMSetViewDragSourceProcs(WMView *view, WMDragSourceProcs *procs)
{
	view->dragSourceProcs = procs;
}

void WMSetViewDraggable(WMView *view, WMDragSourceProcs *procs, WMPixmap *dragImage)
{
	view->flags.draggable = 1;
	view->dragSourceProcs = procs;
	WMSetViewDragImage(view, dragImage);
}

void WMUnsetViewDraggable(WMView *view)
{
	view->flags.draggable = 0;
	view->dragSourceProcs = NULL;
	WMReleaseViewDragImage(view);
}

Bool WMIsDraggingFromView(WMView *view)
{
	W_DragState *d = view->screen->drag;

	return d && d->active && d->source == view;
}

static void paintIcon(WMView *view, WMPainter *p, void *data)
{
	(void)data;
	if (view->backImage == NULL && view->self == NULL) {
		/* no image: a small framed square */
		W_PaintBezel(p, view, W_BezelPanel, 0, 0, view->size.width, view->size.height, WRRaised);
	}
}

void WMDragImageFromView(WMView *view, WMEvent *event)
{
	WMScreen *scr = view->screen;
	W_DragState *d = dragState(scr);
	WMDragSourceProcs *procs = view->dragSourceProcs;
	WMPoint point;
	WMSize size = { 24, 24 };

	if (d->active || procs == NULL)
		return;
	d->active = True;
	d->source = W_RetainView(view);
	d->sourceTypes = procs->dropDataTypes ? procs->dropDataTypes(view) : NULL;
	d->wanted = procs->wantedDropOperation ? procs->wantedDropOperation(view) : WDOperationCopy;
	d->allowed = WDOperationNone;
	d->dest = NULL;
	point.x = event->x_root;
	point.y = event->y_root;
	/* the source sets its picture first: the icon below is made of it */
	if (procs->beganDrag)
		procs->beganDrag(view, &point);

	if (view->dragImage)
		size = WMGetPixmapSize(view->dragImage);
	d->icon = W_CreateTopView(scr, WMSurfaceDragIcon);
	W_RetainView(d->icon);	/* survives the screen destroying its top levels */
	d->icon->flags.ignoreMouse = 1;
	d->icon->flags.transparent = view->dragImage != NULL;
	d->icon->ownerView = W_TopLevelOfView(view);
	if (view->dragImage)
		W_SetViewBackgroundPixmap(d->icon, view->dragImage);
	WMSetViewPaintProc(d->icon, paintIcon, NULL);
	/* below and right of the pointer: what it is over stays in sight */
	d->iconDX = -DRAG_ICON_GAP;
	d->iconDY = -DRAG_ICON_GAP;
	(void)size;
	W_ResizeView(d->icon, size.width, size.height);
	W_MoveView(d->icon, event->x_root - d->iconDX, event->y_root - d->iconDY);
	W_MapView(d->icon);
}

/* --- destination side ------------------------------------------------- */

void WMRegisterViewForDraggedTypes(WMView *view, WMArray *acceptedTypes)
{
	char *type;
	WMArrayIterator iter;

	if (view->droppableTypes)
		WMFreeArray(view->droppableTypes);
	view->droppableTypes = WMCreateArrayWithDestructor(4, wfree);
	WM_ITERATE_ARRAY(acceptedTypes, type, iter) {
		WMAddToArray(view->droppableTypes, wstrdup(type));
	}
}

void WMUnregisterViewDraggedTypes(WMView *view)
{
	if (view->droppableTypes)
		WMFreeArray(view->droppableTypes);
	view->droppableTypes = NULL;
}

void WMSetViewDragDestinationProcs(WMView *view, WMDragDestinationProcs *procs)
{
	view->dragDestinationProcs = procs;
}

static Bool acceptsAnyType(W_View *view, WMArray *types)
{
	char *t, *a;
	WMArrayIterator i1, i2;

	if (view->droppableTypes == NULL || view->dragDestinationProcs == NULL)
		return False;
	WM_ITERATE_ARRAY(types, t, i1) {
		WM_ITERATE_ARRAY(view->droppableTypes, a, i2) {
			if (strcmp(t, a) == 0)
				return True;
		}
	}
	return False;
}

/* Destination under a screen point: front most top level, deepest view
 * that accepts one of the offered types. */
static W_View *destinationAt(WMScreen *scr, int x, int y)
{
	W_View *top, *v;
	W_DragState *d = scr->drag;
	WMArrayIterator iter;

	WM_ETARETI_ARRAY(scr->topLevels, top, iter) {
		if (!top->flags.mapped || top->surfaceKind == WMSurfaceDragIcon ||
		    top->surfaceKind == WMSurfaceTooltip)
			continue;
		if (x < top->pos.x || y < top->pos.y || x >= top->pos.x + (int)top->size.width ||
		    y >= top->pos.y + (int)top->size.height)
			continue;
		for (v = W_ViewAtPoint(top, x - top->pos.x, y - top->pos.y); v; v = v->parent)
			if (d->sourceTypes && acceptsAnyType(v, d->sourceTypes))
				return v;
		return NULL;
	}
	return NULL;
}

static void leaveDestination(W_DragState *d)
{
	if (d->dest) {
		if (d->dest->dragDestinationProcs && d->dest->dragDestinationProcs->concludeDragOperation &&
		    !d->dest->flags.dead)
			d->dest->dragDestinationProcs->concludeDragOperation(d->dest);
		W_ReleaseView(d->dest);
		d->dest = NULL;
	}
	d->allowed = WDOperationNone;
}

static void setDestination(WMScreen *scr, W_View *dest);

static void updateDestination(WMScreen *scr, int x, int y)
{
	scr->drag->x = x;
	scr->drag->y = y;
	setDestination(scr, destinationAt(scr, x, y));
}

static void setDestination(WMScreen *scr, W_View *dest)
{
	W_DragState *d = scr->drag;

	if (dest != d->dest) {
		leaveDestination(d);
		if (dest) {
			WMDragDestinationProcs *procs = dest->dragDestinationProcs;

			d->dest = W_RetainView(dest);
			if (procs->prepareForDragOperation)
				procs->prepareForDragOperation(dest);
		}
	}
	if (d->dest) {
		WMDragDestinationProcs *procs = d->dest->dragDestinationProcs;

		d->allowed = procs->allowedOperation ?
			procs->allowedOperation(d->dest, d->wanted, d->sourceTypes) : d->wanted;
		if (d->allowed != WDOperationNone && d->source && d->source->dragSourceProcs->acceptDropOperation &&
		    !d->source->dragSourceProcs->acceptDropOperation(d->source, d->allowed))
			d->allowed = WDOperationNone;
	}
	if (d->icon && scr->backend->ops->setCursor && d->icon->surface)
		scr->backend->ops->setCursor(scr->backend, d->icon->surface,
					     d->allowed == WDOperationNone ? WCNotAllowed : WCDefault);
}

static void releaseData(void *data)
{
	if (data)
		WMReleaseData(data);
}

static Bool performDrop(WMScreen *scr, WMPoint point)
{
	W_DragState *d = scr->drag;
	WMDragDestinationProcs *procs;
	WMArray *wanted, *dropData, *operations;
	char *type;
	WMArrayIterator iter;
	Bool ok = False;

	if (d->dest == NULL || d->allowed == WDOperationNone || d->dest->flags.dead)
		return False;
	procs = d->dest->dragDestinationProcs;
	wanted = procs->requiredDataTypes ?
		procs->requiredDataTypes(d->dest, d->allowed, d->sourceTypes) : d->sourceTypes;
	dropData = WMCreateArrayWithDestructor(4, releaseData);
	WM_ITERATE_ARRAY(wanted, type, iter) {
		WMData *data = NULL;

		if (d->source && d->source->dragSourceProcs->fetchDragData)
			data = d->source->dragSourceProcs->fetchDragData(d->source, type);
		else if (d->source == NULL && d->fetch)
			data = d->fetch(d->fetchCtx, type);
		WMAddToArray(dropData, data);
	}
	if (!procs->inspectDropData || procs->inspectDropData(d->dest, dropData)) {
		WMPoint local = point;
		WMPoint p = WMGetViewScreenPosition(d->dest);

		local.x -= p.x;
		local.y -= p.y;
		operations = WMCreateDragOperationArray(1);
		WMAddToArray(operations, WMCreateDragOperationItem(d->allowed, ""));
		if (procs->performDragOperation)
			procs->performDragOperation(d->dest, dropData, operations, &local);
		WMFreeArray(operations);
		ok = True;
	}
	WMFreeArray(dropData);
	if (wanted != d->sourceTypes && wanted)
		WMFreeArray(wanted);
	return ok;
}

static void endDrag(WMScreen *scr, WMPoint point, Bool deposited)
{
	W_DragState *d = scr->drag;
	W_View *source = d->source;

	leaveDestination(d);
	if (d->icon) {
		W_DestroyView(d->icon);
		W_ReleaseView(d->icon);
		d->icon = NULL;
	}
	d->active = False;
	d->source = NULL;
	if (d->sourceTypes) {
		WMFreeArray(d->sourceTypes);
		d->sourceTypes = NULL;
	}
	if (source) {
		if (!source->flags.dead && source->dragSourceProcs && source->dragSourceProcs->endedDrag)
			source->dragSourceProcs->endedDrag(source, &point, deposited);
		W_ReleaseView(source);
	}
}

/*
 * Out of the window it began in, with the button still down: when the
 * backend can, the compositor carries the drag on to other programs (the
 * dock, a file manager); the data is fetched from the source as before.
 */
static Bool handOver(WMScreen *scr, WMEvent *event)
{
	W_DragState *d = scr->drag;
	WMBackend *b = scr->backend;
	WMSurface *origin;
	RImage *img;
	uint32_t *pixels = NULL;
	unsigned w = 0, h = 0, i;
	Bool ok;

	/*
	 * From its first move, inside the window too: the compositor shows its
	 * icon over every window, and gives it back to ours under it as any
	 * program's (W_DragExternalEnter...), with the data from here.
	 */
	if (b->ops->startDrag == NULL || d->sourceTypes == NULL || event->window == NULL)
		return False;
	origin = W_ViewSurface(W_TopLevelOfView(d->source));
	if (origin == NULL)
		return False;
	img = d->source->dragImage ? d->source->dragImage->image : NULL;
	if (img) {
		w = img->width;
		h = img->height;
		pixels = wmalloc(sizeof(uint32_t) * w * h);
		for (i = 0; i < w * h; i++) {
			const unsigned char *p = img->data + (size_t)i * 4;
			unsigned a = p[3];

			/* premultiplied ARGB, as the compositor expects */
			pixels[i] = (uint32_t)a << 24 | (uint32_t)(p[0] * a / 255) << 16 | (uint32_t)(p[1] * a / 255) << 8 |
				(uint32_t)(p[2] * a / 255);
		}
	}
	ok = b->ops->startDrag(b, origin, d->sourceTypes, pixels, w, h, d->iconDX, d->iconDY);
	wfree(pixels);
	if (!ok)
		return False;
	/* ours no more: the icon goes, no destination of ours, the source waits for the end */
	leaveDestination(d);
	if (d->icon) {
		W_DestroyView(d->icon);
		W_ReleaseView(d->icon);
		d->icon = NULL;
	}
	d->external = True;
	scr->grabView = NULL;
	scr->buttonState = 0;
	return True;
}

/* the compositor asks for the data of a drag that left the program */
WMData *W_DragFetchExternal(WMScreen *scr, char *type)
{
	W_DragState *d = scr->drag;

	if (d == NULL || !d->external || d->source == NULL || d->source->flags.dead ||
	    d->source->dragSourceProcs == NULL || d->source->dragSourceProcs->fetchDragData == NULL)
		return NULL;
	return d->source->dragSourceProcs->fetchDragData(d->source, type);
}

/* that drag is over: dropped somewhere (deposited) or cancelled */
void W_DragExternalEnded(WMScreen *scr, Bool deposited)
{
	W_DragState *d = scr->drag;
	WMPoint p = { 0, 0 };

	if (d == NULL || !d->external)
		return;
	d->external = False;
	endDrag(scr, p, deposited);
}

Bool W_DragHandleEvent(WMScreen *scr, WMEvent *event)
{
	W_DragState *d = dragState(scr);
	int rx = event->x_root, ry = event->y_root;

	if (d->active && d->external)
		return False;	/* the compositor has it */
	if (d->active) {
		WMPoint point;

		point.x = rx;
		point.y = ry;
		switch (event->type) {
		case MotionNotify:
			if (handOver(scr, event))
				return True;
			if (d->icon)
				W_MoveView(d->icon, rx - d->iconDX, ry - d->iconDY);
			updateDestination(scr, rx, ry);
			return True;
		case ButtonRelease:
			d->dropState = event->state;
			updateDestination(scr, rx, ry);
			{
				Bool deposited = performDrop(scr, point);

				endDrag(scr, point, deposited);
			}
			scr->grabView = NULL;
			scr->buttonState = 0;
			return True;
		default:
			return True;
		}
	}

	if (event->type == ButtonPress && event->button == Button1) {
		W_View *v = W_ViewAtPoint(event->window, event->x, event->y);

		/* a control inside the source (a list's scroller) takes its own press */
		while (v && !v->flags.draggable) {
			if (W_HasEventHandlerFor(v, ButtonPress)) {
				v = NULL;
				break;
			}
			v = v->parent;
		}
		if (d->pressView)
			W_ReleaseView(d->pressView);
		d->pressView = v ? W_RetainView(v) : NULL;
		d->pressX = rx;
		d->pressY = ry;
	} else if (event->type == MotionNotify && d->pressView && (event->state & Button1Mask)) {
		if (abs_int(rx - d->pressX) > DRAG_THRESHOLD || abs_int(ry - d->pressY) > DRAG_THRESHOLD) {
			W_View *v = d->pressView;
			WMEvent start = *event;

			d->pressView = NULL;
			if (!v->flags.dead && v->flags.draggable) {
				/* the source no longer gets the pointer: cancel its grab */
				scr->grabView = NULL;
				WMDragImageFromView(v, &start);
				updateDestination(scr, rx, ry);
			}
			W_ReleaseView(v);
			return d->active;
		}
	} else if (event->type == ButtonRelease && d->pressView) {
		W_ReleaseView(d->pressView);
		d->pressView = NULL;
	}
	return False;
}

void W_DragViewDestroyed(W_View *view)
{
	W_DragState *d = view->screen->drag;

	if (d == NULL)
		return;
	if (d->pressView == view) {
		W_ReleaseView(d->pressView);
		d->pressView = NULL;
	}
	if (d->active && d->source == view) {
		WMPoint p = { 0, 0 };

		endDrag(view->screen, p, False);
	}
	if (d->dest == view) {
		W_ReleaseView(d->dest);
		d->dest = NULL;
		d->allowed = WDOperationNone;
	}
}

void W_ReleaseDrag(WMScreen *scr)
{
	W_DragState *d = scr->drag;

	if (d == NULL)
		return;
	if (d->active) {
		WMPoint p = { 0, 0 };

		endDrag(scr, p, False);
	}
	if (d->pressView)
		W_ReleaseView(d->pressView);
	wfree(d);
	scr->drag = NULL;
}

/* the modifiers (ShiftMask, ControlMask...) held at the last drop, for its destination */
unsigned W_DragDropState(WMScreen *scr)
{
	return scr->drag ? scr->drag->dropState : 0;
}

/* --- the drags of other programs, carried by the compositor over our windows --- */

/* the deepest view of top at x, y (its coordinates) that takes one of the types offered */
static W_View *destinationIn(W_DragState *d, W_View *top, int x, int y)
{
	W_View *v;

	if (top == NULL || d->sourceTypes == NULL)
		return NULL;
	for (v = W_ViewAtPoint(top, x, y); v; v = v->parent)
		if (acceptsAnyType(v, d->sourceTypes))
			return v;
	return NULL;
}

/* another program's drag comes over the window top, offering those MIME types (copied) */
void W_DragExternalEnter(WMScreen *scr, W_View *top, WMArray *types)
{
	W_DragState *d = dragState(scr);
	char *t;
	WMArrayIterator iter;

	(void)top;
	W_DragExternalLeave(scr);
	d->incoming = True;
	if (d->active)
		return;	/* ours, carried by the compositor to another of our windows: its types and data are here */
	d->wanted = WDOperationCopy;
	d->sourceTypes = WMCreateArrayWithDestructor(4, wfree);
	WM_ITERATE_ARRAY(types, t, iter)
		WMAddToArray(d->sourceTypes, wstrdup(t));
}

/* it moved to x, y of top: what its destination there would do with it (None: no taker) */
WMDragOperationType W_DragExternalMotion(WMScreen *scr, W_View *top, int x, int y)
{
	W_DragState *d = dragState(scr);

	if (!d->incoming)
		return WDOperationNone;
	d->x = top->pos.x + x;
	d->y = top->pos.y + y;
	setDestination(scr, destinationIn(d, top, x, y));
	return d->allowed;
}

void W_DragExternalLeave(WMScreen *scr)
{
	W_DragState *d = dragState(scr);

	if (!d->incoming)
		return;
	leaveDestination(d);
	if (d->sourceTypes && !d->active) {
		WMFreeArray(d->sourceTypes);
		d->sourceTypes = NULL;
	}
	d->incoming = False;
	d->fetch = NULL;
	d->fetchCtx = NULL;
}

/*
 * Dropped at x, y of top with the modifiers mods held: its destination
 * gets the data, fetched by fetch; True when one took it.
 */
Bool W_DragExternalDrop(WMScreen *scr, W_View *top, int x, int y, unsigned mods,
			WMData *(*fetch)(void *ctx, const char *type), void *ctx)
{
	W_DragState *d = dragState(scr);
	WMPoint point;
	Bool ok;

	if (!d->incoming)
		return False;
	d->x = top->pos.x + x;
	d->y = top->pos.y + y;
	setDestination(scr, destinationIn(d, top, x, y));
	d->dropState = mods;
	d->fetch = fetch;
	d->fetchCtx = ctx;
	point.x = top->pos.x + x;
	point.y = top->pos.y + y;
	ok = performDrop(scr, point);
	W_DragExternalLeave(scr);
	return ok;
}

/* where a drag over view is now, in its coordinates (for the destination to show what it would go into) */
WMPoint WMGetDragLocationInView(WMView *view)
{
	W_DragState *d = dragState(view->screen);
	WMPoint at = WMGetViewScreenPosition(view);

	at.x = d->x - at.x;
	at.y = d->y - at.y;
	return at;
}

/* the press on a draggable view is not a drag's (the view draws a selection rectangle with it) */
void W_DragForgetPress(WMScreen *scr)
{
	W_DragState *d = dragState(scr);

	if (d->pressView) {
		W_ReleaseView(d->pressView);
		d->pressView = NULL;
	}
}
