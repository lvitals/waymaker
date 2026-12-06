/*
 * event.c -- event dispatch, pointer grabs, crossing events and focus
 *
 * Backends deliver events for a top level view (WMEvent.window) with
 * coordinates relative to it. This file finds the target view, builds the
 * Enter/Leave pairs X used to produce, keeps the implicit pointer grab
 * while buttons are held and routes keys to the focused view.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

int W_DoubleClickDelay = 250;
static WMEventHook *eventHook = NULL;

unsigned long W_CurrentTime(void)
{
	return (unsigned long)wgetmilliseconds();
}

void W_setconf_doubleClickDelay(int value)
{
	W_DoubleClickDelay = value;
}

void WMSetDoubleClickDelay(int milliseconds)
{
	W_DoubleClickDelay = milliseconds;
}

unsigned W_getconf_mouseWheelUp(void)
{
	return Button4;
}

unsigned W_getconf_mouseWheelDown(void)
{
	return Button5;
}

WMEventHook *WMHookEventHandler(WMEventHook *handler)
{
	WMEventHook *old = eventHook;

	eventHook = handler;
	return old;
}

long W_EventMaskForType(int type)
{
	switch (type) {
	case KeyPress:
		return KeyPressMask;
	case KeyRelease:
		return KeyReleaseMask;
	case ButtonPress:
		return ButtonPressMask;
	case ButtonRelease:
		return ButtonReleaseMask;
	case MotionNotify:
		return PointerMotionMask | ButtonMotionMask;
	case EnterNotify:
		return EnterWindowMask;
	case LeaveNotify:
		return LeaveWindowMask;
	case FocusIn:
	case FocusOut:
		return FocusChangeMask;
	case Expose:
		return ExposureMask;
	case DestroyNotify:
	case UnmapNotify:
	case MapNotify:
	case ConfigureNotify:
		return StructureNotifyMask;
	case ClientMessage:
		return ClientMessageMask;
	case TouchBegin:
	case TouchUpdate:
	case TouchEnd:
	case TouchCancel:
		return TouchMask;
	case TextInput:
		return TextInputMask;
	default:
		return 0;
	}
}

/* --- handler registry -------------------------------------------------- */

void WMCreateEventHandler(WMView *view, unsigned long mask, WMEventProc *eventProc,
			  void *clientData)
{
	W_EventHandler *h;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->eventHandlers, h, iter) {
		if (h->proc == eventProc && h->clientData == clientData) {
			h->eventMask |= mask;
			return;
		}
	}
	h = wmalloc(sizeof(W_EventHandler));
	h->eventMask = mask;
	h->proc = eventProc;
	h->clientData = clientData;
	WMAddToArray(view->eventHandlers, h);
}

void WMDeleteEventHandler(WMView *view, unsigned long mask, WMEventProc *eventProc,
			  void *clientData)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(view->eventHandlers); i++) {
		W_EventHandler *h = WMGetFromArray(view->eventHandlers, i);

		if (h->proc == eventProc && h->clientData == clientData) {
			h->eventMask &= ~mask;
			if (h->eventMask == 0)
				WMDeleteFromArray(view->eventHandlers, i);
			return;
		}
	}
}

Bool W_HasEventHandlerFor(W_View *view, int type)
{
	long mask = W_EventMaskForType(type);
	W_EventHandler *h;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->eventHandlers, h, iter) {
		if (h->eventMask & (unsigned long)mask)
			return True;
	}
	return False;
}

void W_CallEventHandlers(W_View *view, WMEvent *event)
{
	long mask = W_EventMaskForType(event->type);
	int i, count;
	W_EventHandler **snapshot;

	if (event->type == MotionNotify) {
		/* ButtonMotionMask only wants motion with a button held */
		mask = PointerMotionMask;
		if (event->state & (Button1Mask | Button2Mask | Button3Mask | Button4Mask | Button5Mask))
			mask |= ButtonMotionMask;
	}
	count = WMGetArrayItemCount(view->eventHandlers);
	if (count == 0)
		return;
	/* handlers may add or remove handlers, or destroy the view */
	snapshot = wmalloc(sizeof(W_EventHandler *) * (size_t)count);
	for (i = 0; i < count; i++) {
		W_EventHandler *h = WMGetFromArray(view->eventHandlers, i);
		W_EventHandler *copy = wmalloc(sizeof(W_EventHandler));

		*copy = *h;
		snapshot[i] = copy;
	}
	W_RetainView(view);
	for (i = 0; i < count; i++) {
		if (!view->flags.dead || event->type == DestroyNotify) {
			if ((snapshot[i]->eventMask & (unsigned long)mask) != 0) {
				/* skip handlers removed by an earlier one */
				W_EventHandler *h;
				WMArrayIterator iter;
				Bool present = False;

				WM_ITERATE_ARRAY(view->eventHandlers, h, iter) {
					if (h->proc == snapshot[i]->proc &&
					    h->clientData == snapshot[i]->clientData)
						present = True;
				}
				if (present)
					snapshot[i]->proc(event, snapshot[i]->clientData);
			}
		}
		wfree(snapshot[i]);
	}
	wfree(snapshot);
	W_ReleaseView(view);
}

void WMSetViewNextResponder(WMView *view, WMView *responder)
{
	view->nextResponder = responder;
}

void WMRelayToNextResponder(WMView *view, WMEvent *event)
{
	W_View *next = view->nextResponder;

	while (next && next->flags.dead)
		next = next->nextResponder;
	if (next == NULL) {
		W_View *top = W_TopLevelOfView(view);

		/* the window handles key equivalents of its buttons */
		if (top && event->type == KeyPress && view != top)
			next = top;
		else
			return;
	}
	{
		WMEvent copy = *event;
		WMPoint a = W_ViewPositionInTopLevel(view), b = W_ViewPositionInTopLevel(next);

		copy.view = next;
		copy.x = event->x + a.x - b.x;
		copy.y = event->y + a.y - b.y;
		if (event->type == KeyPress || event->type == KeyRelease) {
			if (!W_HasEventHandlerFor(next, event->type)) {
				WMRelayToNextResponder(next, &copy);
				return;
			}
		}
		W_CallEventHandlers(next, &copy);
	}
}

/* --- click detection ---------------------------------------------------- */

int WMIsDoubleClick(WMEvent *event)
{
	WMScreen *scr = event->view ? event->view->screen : W_DefaultScreen();

	if (event->type != ButtonPress || scr == NULL)
		return False;
	return scr->lastClickView == event->view && scr->lastClickButton == event->button &&
		event->time - scr->lastClickTime <= (unsigned long)W_DoubleClickDelay;
}

/* --- crossing events ---------------------------------------------------- */

static void sendCrossing(W_View *view, int type, const WMEvent *base, int detail)
{
	WMEvent ev = *base;
	WMPoint pos;

	if (view == NULL || view->flags.dead)
		return;
	pos = W_ViewPositionInTopLevel(view);
	ev.type = type;
	ev.view = view;
	ev.window = W_TopLevelOfView(view);
	if (base->window == ev.window) {
		ev.x = base->x - pos.x;
		ev.y = base->y - pos.y;
	}
	ev.detail = detail;
	if (type == EnterNotify) {
		W_BalloonHandleEnterView(view);
		if (view->surface == NULL && ev.window && ev.window->surface &&
		    view->screen->backend->ops->setCursor)
			view->screen->backend->ops->setCursor(view->screen->backend, ev.window->surface,
							       view->cursor);
	} else {
		W_BalloonHandleLeaveView(view);
	}
	W_CallEventHandlers(view, &ev);
}

/* Moves the "pointer is in" mark from the old view chain to the new one. */
static void updatePointerView(WMScreen *scr, W_View *newView, const WMEvent *base)
{
	W_View *old = scr->pointerView, *v;
	W_View *chainOld[64], *chainNew[64];
	int nOld = 0, nNew = 0, i, j;

	if (old == newView)
		return;
	for (v = old; v && nOld < 64; v = v->parent)
		chainOld[nOld++] = v;
	for (v = newView; v && nNew < 64; v = v->parent)
		chainNew[nNew++] = v;

	/* scr->pointerView owns one reference; `old` keeps its own until the end */
	scr->pointerView = newView;
	if (newView)
		W_RetainView(newView);

	/* leave from the innermost view outward, skipping shared ancestors */
	for (i = 0; i < nOld; i++) {
		Bool shared = False;

		for (j = 0; j < nNew; j++)
			if (chainOld[i] == chainNew[j])
				shared = True;
		if (!shared)
			sendCrossing(chainOld[i], LeaveNotify, base, NotifyNormal);
	}
	for (i = nNew - 1; i >= 0; i--) {
		Bool shared = False;

		for (j = 0; j < nOld; j++)
			if (chainNew[i] == chainOld[j])
				shared = True;
		if (!shared)
			sendCrossing(chainNew[i], EnterNotify, base, NotifyNormal);
	}
	/* back from a child into its parent: no Enter, but the parent's cursor again
	 * (the resize arrows of a border left, over the rest of the titles) */
	if (newView && !newView->flags.dead && newView->surface == NULL) {
		Bool entered = True;

		for (j = 0; j < nOld; j++)
			if (chainOld[j] == newView)
				entered = False;
		if (!entered) {
			W_View *top = W_TopLevelOfView(newView);

			if (top && top->surface && scr->backend->ops->setCursor)
				scr->backend->ops->setCursor(scr->backend, top->surface, newView->cursor);
		}
	}
	if (old)
		W_ReleaseView(old);
}

/* --- focus -------------------------------------------------------------- */

W_View *W_FocusedViewOfToplevel(W_View *view)
{
	W_View *top = W_TopLevelOfView(view);

	return top ? top->focusedView : NULL;
}

Bool W_FocusedViewIsKey(W_View *view)
{
	W_View *top = W_TopLevelOfView(view);

	return top && top->focusedView == view && view->screen->keyWindow == top;
}

static void sendFocus(W_View *view, int type)
{
	WMEvent ev;

	if (view == NULL || view->flags.dead)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.view = view;
	ev.window = W_TopLevelOfView(view);
	ev.time = W_CurrentTime();
	W_CallEventHandlers(view, &ev);
}

void W_SetFocusOfTopLevel(W_View *toplevel, W_View *view)
{
	W_View *old;
	Bool isKey;

	if (toplevel == NULL)
		return;
	old = toplevel->focusedView;
	if (old == view)
		return;
	isKey = toplevel->screen->keyWindow == toplevel;
	toplevel->focusedView = view;
	if (isKey) {
		if (old)
			sendFocus(old, FocusOut);
		if (view && toplevel->focusedView == view)
			sendFocus(view, FocusIn);
	}
	WMPostNotificationName(WMViewFocusDidChangeNotification, toplevel, view);
}

void WMSetFocusToWidget(WMWidget *widget)
{
	W_View *view = W_VIEW(widget);

	W_SetFocusOfTopLevel(W_TopLevelOfView(view), view);
}

void WMSetFocusToView(WMView *view)
{
	W_SetFocusOfTopLevel(W_TopLevelOfView(view), view);
}

WMView *WMGetFocusedView(WMWidget *window)
{
	return W_FocusedViewOfToplevel(W_VIEW(window));
}

void W_SetKeyWindow(WMScreen *scr, W_View *top)
{
	W_View *old = scr->keyWindow;

	if (old == top || (top && top->flags.refusesKeyboard))
		return;
	scr->keyWindow = top;
	if (old && !old->flags.dead && old->focusedView)
		sendFocus(old->focusedView, FocusOut);
	if (old && !old->flags.dead)
		sendFocus(old, FocusOut);
	if (top) {
		sendFocus(top, FocusIn);
		if (top->focusedView && top->focusedView != top)
			sendFocus(top->focusedView, FocusIn);
	}
}

static void collectFocusable(W_View *view, WMArray *list)
{
	W_View *child;
	WMArrayIterator iter;

	if (!view->flags.mapped)
		return;
	if (view->flags.acceptsFocus && !view->flags.topLevel)
		WMAddToArray(list, view);
	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (!child->flags.topLevel)
			collectFocusable(child, list);
	}
}

void W_FocusNext(W_View *view, Bool backwards)
{
	W_View *top = W_TopLevelOfView(view);
	WMArray *list;
	int n, i;

	if (top == NULL)
		return;
	list = WMCreateArray(16);
	collectFocusable(top, list);
	n = WMGetArrayItemCount(list);
	if (n > 0) {
		i = WMFindInArray(list, NULL, top->focusedView);
		if (i == WM_NOTFOUND)
			i = backwards ? 0 : n - 1;
		i = backwards ? (i - 1 + n) % n : (i + 1) % n;
		W_SetFocusOfTopLevel(top, WMGetFromArray(list, i));
	}
	WMFreeArray(list);
}

/* --- bookkeeping --------------------------------------------------------- */

void W_ViewDestroyed(W_View *view)
{
	WMScreen *scr = view->screen;
	W_View *top;

	if (scr->grabView == view)
		scr->grabView = NULL;
	if (scr->lastClickView == view)
		scr->lastClickView = NULL;
	if (scr->pointerView == view || (scr->pointerView && W_IsAncestorOf(view, scr->pointerView))) {
		W_View *p = scr->pointerView;

		scr->pointerView = NULL;
		W_ReleaseView(p);
	}
	if (scr->pointerWindow == view)
		scr->pointerWindow = NULL;
	if (scr->modalView == view) {
		scr->modalView = NULL;
		scr->modalLoop = False;
	}
	top = W_TopLevelOfView(view);
	if (top && top != view && top->focusedView == view)
		top->focusedView = NULL;
	if (scr->keyWindow == view) {
		scr->keyWindow = NULL;
		W_TopLevelUnmapped(view);
	}
}

/* The most recently mapped normal window or panel takes keyboard focus. */
void W_TopLevelMapped(W_View *top)
{
	if (top->surfaceKind == WMSurfaceToplevel || top->surfaceKind == WMSurfacePanel)
		W_SetKeyWindow(top->screen, top);
}

void W_TopLevelUnmapped(W_View *top)
{
	WMScreen *scr = top->screen;
	W_View *v;
	WMArrayIterator iter;

	if (scr->pointerWindow == top)
		scr->pointerWindow = NULL;
	if (scr->grabView && W_TopLevelOfView(scr->grabView) == top)
		scr->grabView = NULL;
	if (scr->pointerView && W_TopLevelOfView(scr->pointerView) == top) {
		W_View *p = scr->pointerView;

		scr->pointerView = NULL;
		W_BalloonHandleLeaveView(p);
		W_ReleaseView(p);
	}
	if (scr->keyWindow != top && scr->keyWindow != NULL)
		return;
	/* give focus back: the owner of a panel, else the last mapped window */
	if (top->ownerView && top->ownerView->flags.mapped && !top->ownerView->flags.dead) {
		W_SetKeyWindow(scr, top->ownerView);
		return;
	}
	WM_ETARETI_ARRAY(scr->topLevels, v, iter) {
		if (v != top && v->flags.mapped && !v->flags.dead && !v->flags.refusesKeyboard &&
		    (v->surfaceKind == WMSurfaceToplevel || v->surfaceKind == WMSurfacePanel)) {
			W_SetKeyWindow(scr, v);
			return;
		}
	}
	W_SetKeyWindow(scr, NULL);
}

void W_SendSyntheticEvent(W_View *view, int type)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.view = view;
	ev.window = W_TopLevelOfView(view);
	ev.time = W_CurrentTime();
	ev.width = (int)view->size.width;
	ev.height = (int)view->size.height;
	W_CallEventHandlers(view, &ev);
}

Bool W_KeyEquivalentMatches(unsigned keysym, unsigned state, unsigned wantSym, unsigned wantMods)
{
	unsigned relevant = ShiftMask | ControlMask | Mod1Mask | Mod4Mask;

	if (wantSym == 0)
		return False;
	if (keysym != wantSym && !(wantSym == WK_Return && keysym == WK_KP_Enter))
		return False;
	return (state & relevant) == (wantMods & relevant);
}

/* --- the modal check ---------------------------------------------------- */

/* While a modal loop runs, input only reaches its window and the popups
 * (menus, balloons) that belong to it. */
static Bool blockedByModal(WMScreen *scr, W_View *top)
{
	W_View *modalTop, *v;

	if (scr->modalView == NULL)
		return False;
	modalTop = W_TopLevelOfView(scr->modalView);
	for (v = top; v; v = v->ownerView)
		if (v == modalTop)
			return False;
	return True;
}

/* --- dispatch ----------------------------------------------------------- */

/* pointer coordinates come in surface units: into view units of a zoomed window */
static void zoomPointer(W_View *top, WMEvent *event)
{
	double z = W_ViewZoom(top);

	if (z == 1.0)
		return;
	event->x = (int)floor(event->x / z);
	event->y = (int)floor(event->y / z);
}

/*
 * As in X, a pointer event goes to the deepest view that selected it:
 * views without a handler for the type pass it on to their parents.
 */
static W_View *propagationTarget(W_View *view, int type)
{
	W_View *v = view;

	while (v && !v->flags.topLevel && !W_HasEventHandlerFor(v, type))
		v = v->parent;
	return v ? v : view;
}

/*
 * The wheel goes to the nearest view that scrolls (a list, a text, a scroll
 * view's content) the way it turns, past the buttons and fields in it; else as
 * other buttons.
 */
static W_View *wheelTarget(W_View *view, unsigned button)
{
	Bool sideways = button == Button6 || button == Button7;
	W_View *v;

	for (v = view; v && !v->flags.topLevel; v = v->parent)
		if (v->flags.handlesWheel && !(sideways ? v->flags.wheelUpDown : v->flags.wheelSideways))
			return v;
	return propagationTarget(view, ButtonPress);
}

static void deliverPointer(WMScreen *scr, W_View *target, WMEvent *event)
{
	WMPoint pos = W_ViewPositionInTopLevel(target);
	W_View *targetTop = W_TopLevelOfView(target);
	WMEvent ev = *event;

	ev.view = target;
	if (targetTop == event->window) {
		ev.x = event->x - pos.x;
		ev.y = event->y - pos.y;
	} else if (targetTop) {
		/* grab across surfaces: convert through screen coordinates (surface units) */
		double z = W_ViewZoom(targetTop);

		ev.x = (int)floor((event->x_root - targetTop->pos.x) / z) - pos.x;
		ev.y = (int)floor((event->y_root - targetTop->pos.y) / z) - pos.y;
	}
	(void)scr;
	W_CallEventHandlers(target, &ev);
}

static void handlePointer(WMScreen *scr, WMEvent *event)
{
	W_View *top = event->window, *target;
	unsigned buttonBit = 0;

	event->x_root = top->pos.x + event->x;
	event->y_root = top->pos.y + event->y;
	zoomPointer(top, event);
	scr->lastX = event->x_root;
	scr->lastY = event->y_root;

	if (W_DragHandleEvent(scr, event))
		return;

	if (event->button >= 1 && event->button <= 5)
		buttonBit = Button1Mask << (event->button - 1);

	if (scr->grabView && !scr->grabView->flags.dead)
		target = scr->grabView;
	else
		target = W_ViewAtPoint(top, event->x, event->y);

	if (event->type == MotionNotify) {
		scr->pointerWindow = top;
		/*
		 * The buttons held no more, their release never came here (let go
		 * over another window): the view that took the press lets the
		 * pointer go, and the clicks go where they are again.
		 */
		if ((scr->buttonState & (Button1Mask | Button2Mask | Button3Mask)) &&
		    !(event->state & (Button1Mask | Button2Mask | Button3Mask))) {
			scr->buttonState &= ~(unsigned)(Button1Mask | Button2Mask | Button3Mask);
			scr->grabView = NULL;
			target = W_ViewAtPoint(top, event->x, event->y);
		}
		if (scr->grabView) {
			/* X still reports crossings of the grab window during a grab */
			W_View *g = scr->grabView, *gtop = W_TopLevelOfView(g);
			WMPoint gp = W_ViewPositionInTopLevel(g);
			double gz = W_ViewZoom(g);
			int gx = (int)floor((event->x_root - (gtop ? gtop->pos.x : 0)) / gz) - gp.x;
			int gy = (int)floor((event->y_root - (gtop ? gtop->pos.y : 0)) / gz) - gp.y;
			Bool inside = gx >= 0 && gy >= 0 && gx < (int)g->size.width && gy < (int)g->size.height;

			if (inside != scr->grabInside) {
				scr->grabInside = inside;
				sendCrossing(g, inside ? EnterNotify : LeaveNotify, event, NotifyGrab);
			}
		}
		if (scr->grabView == NULL) {
			W_View *v;

			updatePointerView(scr, target, event);
			/* the innermost area that scrolls shows where it is */
			for (v = scr->pointerView; v && !v->flags.dead; v = v->parent)
				if (W_ShowOverlayLines(v))
					break;
		}
		if (scr->grabView)
			deliverPointer(scr, scr->grabView, event);
		else if (scr->pointerView != NULL)
			deliverPointer(scr, propagationTarget(target, MotionNotify), event);
		return;
	}

	if (event->type == ButtonPress) {
		if (blockedByModal(scr, W_TopLevelOfView(target))) {
			WMBell(scr);
			return;
		}
		if (scr->grabView == NULL) {
			updatePointerView(scr, target, event);
			target = event->button >= 4 && event->button <= 7 ? wheelTarget(target, event->button) : propagationTarget(target, ButtonPress);
			if (event->button <= 3) {
				scr->grabView = target;
				scr->grabInside = True;
			}
		}
		W_BalloonHide(scr);
		/* clicking a normal window gives it the keyboard */
		if (top->surfaceKind == WMSurfaceToplevel || top->surfaceKind == WMSurfacePanel)
			W_SetKeyWindow(scr, top);
		W_RetainView(target);
		event->view = target;
		deliverPointer(scr, target, event);
		if (event->button <= 3) {
			scr->lastClickTime = event->time;
			scr->lastClickView = target->flags.dead ? NULL : target;
			scr->lastClickButton = event->button;
		}
		W_ReleaseView(target);
		scr->buttonState |= buttonBit;
		return;
	}

	/* ButtonRelease */
	deliverPointer(scr, target, event);
	scr->buttonState &= ~buttonBit;
	if ((scr->buttonState & (Button1Mask | Button2Mask | Button3Mask)) == 0) {
		scr->grabView = NULL;
		if (scr->pointerWindow && !scr->pointerWindow->flags.dead) {
			W_View *top2 = scr->pointerWindow;
			double z2 = W_ViewZoom(top2);

			/* the screen's coordinates are in pixels of the surface: in the window's units at its zoom */
			updatePointerView(scr, W_ViewAtPoint(top2, (int)floor((scr->lastX - top2->pos.x) / z2),
							     (int)floor((scr->lastY - top2->pos.y) / z2)), event);
		}
	}
}

static void handleKey(WMScreen *scr, WMEvent *event)
{
	W_View *top = event->window, *target;

	/* the keys given to a window that never types (a picture on another monitor): the key window's */
	if (top == NULL || (top->flags.refusesKeyboard && scr->keyWindow))
		top = scr->keyWindow;
	if (top == NULL || top->flags.dead)
		return;
	if (blockedByModal(scr, top)) {
		top = W_TopLevelOfView(scr->modalView);
		if (top == NULL)
			return;
	}
	event->window = top;
	target = top->focusedView ? top->focusedView : top;
	event->view = target;

	/* Ctrl + / Ctrl - / Ctrl 0 zoom the window, as in browsers and terminals */
	if (event->type == KeyPress && !target->flags.handlesZoomKeys && W_WindowZoomKey(top, event))
		return;

	/* Tab moves the focus unless the focused widget wants it */
	if (event->type == KeyPress && (event->keysym == WK_Tab || event->keysym == WK_ISO_Left_Tab) &&
	    !target->flags.handlesTab && !(event->state & (ControlMask | Mod1Mask))) {
		W_FocusNext(target, event->keysym == WK_ISO_Left_Tab || (event->state & ShiftMask));
		return;
	}

	if (W_HasEventHandlerFor(target, event->type))
		W_CallEventHandlers(target, event);
	else
		WMRelayToNextResponder(target, event);
}

int WMHandleEvent(WMEvent *event)
{
	WMScreen *scr;
	W_View *top = event->window;

	if (eventHook && eventHook(event))
		return True;

	if (top) {
		if (top->flags.dead)
			return False;
		scr = top->screen;
	} else {
		scr = W_DefaultScreen();
	}
	if (scr == NULL)
		return False;
	if (event->time == 0)
		event->time = W_CurrentTime();
	scr->currentEvent = event;

	switch (event->type) {
	case ButtonPress:
	case ButtonRelease:
	case MotionNotify:
		if (top == NULL)
			return False;
		W_RetainView(top);
		if (W_ViewZoom(top) != 1.0) {
			/* converted to view units on a copy: the caller may send the event again */
			WMEvent zoomed = *event;

			scr->currentEvent = &zoomed;
			handlePointer(scr, &zoomed);
		} else {
			handlePointer(scr, event);
		}
		W_ReleaseView(top);
		break;
	case TouchBegin:
	case TouchUpdate:
	case TouchEnd:
	case TouchCancel:
		if (top == NULL)
			return False;
		W_RetainView(top);
		W_HandleTouch(scr, event);
		W_ReleaseView(top);
		break;
	case LeaveNotify:
		/* the pointer left the surface */
		if (top && scr->grabView == NULL && scr->pointerWindow == top) {
			updatePointerView(scr, NULL, event);
			scr->pointerWindow = NULL;
		}
		break;
	case EnterNotify:
		if (top) {
			WMEvent zoomed = *event;

			scr->pointerWindow = top;
			zoomed.x_root = top->pos.x + event->x;
			zoomed.y_root = top->pos.y + event->y;
			zoomPointer(top, &zoomed);
			scr->currentEvent = &zoomed;
			updatePointerView(scr, W_ViewAtPoint(top, zoomed.x, zoomed.y), &zoomed);
			/*
			 * The backend gives the default cursor as the pointer comes in;
			 * the view under it may be the one it left by (out of the window
			 * while dragging a border: no crossing then), so no Enter puts its
			 * own back: it is put back here
			 */
			if (scr->pointerView && !scr->pointerView->flags.dead && top->surface && scr->backend->ops->setCursor)
				scr->backend->ops->setCursor(scr->backend, top->surface, scr->pointerView->cursor);
		}
		break;
	case KeyPress:
	case KeyRelease:
	case TextInput:	/* as the keys: to the view with the focus */
		handleKey(scr, event);
		break;
	case FocusIn:
		if (top)
			W_SetKeyWindow(scr, top);
		break;
	case FocusOut:
		if (top && scr->keyWindow == top)
			W_SetKeyWindow(scr, NULL);
		break;
	case ConfigureNotify:
		if (top && top->self && ((W_Class *)top->self)[0] == WC_Window) {
			/* a window takes the size in surface units and fits its zoom to it (wwindow.c) */
			event->view = top;
			W_CallEventHandlers(top, event);
		} else if (top) {
			if (event->width > 0 && event->height > 0 && W_ViewZoom(top) != 1.0) {
				/* the backend gives surface units */
				event->width = WMAX(1, (int)floor(event->width / W_ViewZoom(top) + 0.5));
				event->height = WMAX(1, (int)floor(event->height / W_ViewZoom(top) + 0.5));
			}
			if (event->width > 0 && event->height > 0)
				W_ResizeView(top, (unsigned)event->width, (unsigned)event->height);
			event->view = top;
			W_CallEventHandlers(top, event);
		}
		break;
	case Expose:
		if (top)
			W_InvalidateView(top);
		break;
	case ClientMessage:
		if (top) {
			event->view = top;
			W_CallEventHandlers(top, event);
		}
		break;
	default:
		if (top) {
			event->view = top;
			W_CallEventHandlers(top, event);
		}
		break;
	}
	scr->currentEvent = NULL;
	return True;
}
