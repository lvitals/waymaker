/*
 * wwindow.c -- WMWindow and panels
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

typedef struct W_Window {
	W_Class widgetClass;
	W_View *view;

	struct W_Window *owner;
	char *title;
	char *miniTitle;
	WMPixmap *miniImage;
	WMAction *closeAction;
	void *closeData;
	int style;
	int level;
	WMPoint ppos, upos;
	WMSize minSize, maxSize, baseSize, resizeIncrement;
	WMSize userMinSize;	/* WMSetWindowMinSize; minSize also holds what the layout needs */
	WMBox *layout;	/* WMSetWindowLayout: the box that fills the window */
	int minAspectX, minAspectY, maxAspectX, maxAspectY;
	double wantedZoom;	/* WMSetWindowZoom; the view's zoom is smaller when the window is too small for it */
	struct {
		unsigned int setPPos:1;
		unsigned int setUPos:1;
		unsigned int setAspect:1;
		unsigned int documentEdited:1;
		unsigned int constrained:1;	/* maximized, fullscreen or tiled: the compositor sets its size */
		unsigned int fixedSize:1;	/* WMSetWindowFixedSize: the size of what it shows, no other */
	} flags;
} _Window;

#define DEFAULT_WIDTH 400
#define DEFAULT_HEIGHT 180

static void handleEvents(WMEvent *event, void *data);
static void realizeObserver(void *self, WMNotification *notif);

static WMWindow *createWindow(WMScreen *screen, const char *name, int style, _Window *owner)
{
	_Window *win = wmalloc(sizeof(_Window));

	win->widgetClass = WC_Window;
	win->view = W_CreateTopView(screen, owner ? WMSurfacePanel : WMSurfaceToplevel);
	win->view->self = win;
	win->view->ownerView = owner ? owner->view : NULL;
	win->owner = owner;
	win->style = style;
	win->title = name ? wstrdup(name) : NULL;
	win->level = owner ? WMModalPanelWindowLevel : WMNormalWindowLevel;
	win->view->level = win->level;
	W_ResizeView(win->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	win->wantedZoom = win->view->zoom > 0 ? win->view->zoom : 1.0;
	WMCreateEventHandler(win->view, KeyPressMask | StructureNotifyMask | ClientMessageMask,
			     handleEvents, win);
	WMAddNotificationObserver(realizeObserver, win, WMViewRealizedNotification, win->view);
	return win;
}

WMWindow *WMCreateWindow(WMScreen *screen, const char *name)
{
	return WMCreateWindowWithStyle(screen, name, WMTitledWindowMask | WMClosableWindowMask |
				       WMMiniaturizableWindowMask | WMResizableWindowMask);
}

WMWindow *WMCreateWindowWithStyle(WMScreen *screen, const char *name, int style)
{
	return createWindow(screen, name, style, NULL);
}

WMWindow *WMCreateDockAppWindow(WMScreen *screen, const char *name)
{
	WMWindow *win = createWindow(screen, name, WMBorderlessWindowMask, NULL);

	win->view->surfaceKind = WMSurfaceDockApp;
	win->view->flags.zoomKeys = 0;
	return win;
}

void WMSetWindowFullscreen(WMWindow *win, Bool flag)
{
	win->view->fullscreen = flag;
}

void WMSetWindowFullscreenOutput(WMWindow *win, int output)
{
	win->view->fullscreen = True;
	win->view->fullscreenOutput = output;
	/* shown already: asked again, on that monitor now */
	if (win->view->surface) {
		win->view->surface->fullscreen = True;
		win->view->surface->fullscreenOutput = output;
		win->view->surface->fullscreenAsked++;	/* the same number can be another monitor now */
		W_UpdateTopLevelHints(win->view);
	}
}

void WMSetWindowRefusesKeyboard(WMWindow *win, Bool flag)
{
	win->view->flags.refusesKeyboard = flag ? 1 : 0;
}

void WMSetWindowForeignParent(WMWindow *win, const char *handle)
{
	WMSurface *s = win->view->surface;

	wfree(win->view->foreignParent);
	win->view->foreignParent = handle && *handle ? wstrdup(handle) : NULL;
	if (s) {
		/* realized: it takes the parent when it is shown */
		wfree(s->foreignParent);
		s->foreignParent = win->view->foreignParent ? wstrdup(win->view->foreignParent) : NULL;
	}
}

void WMSetDockAppFollowsPointer(WMWindow *win, Bool flag)
{
	win->view->followsPointer = flag;
}

Bool WMIsWindowDocked(WMWindow *win)
{
	WMSurface *s = win->view->surface;

	return s && s->kind == WMSurfaceDockApp && s->docked;
}

WMWindow *WMCreatePanelWithStyleForWindow(WMWindow *owner, const char *name, int style)
{
	return createWindow(W_VIEW(owner)->screen, name, style, owner);
}

WMWindow *WMCreatePanelForWindow(WMWindow *owner, const char *name)
{
	return WMCreatePanelWithStyleForWindow(owner, name, WMTitledWindowMask |
					       WMClosableWindowMask | WMResizableWindowMask);
}

void WMChangePanelOwner(WMWindow *win, WMWindow *newOwner)
{
	win->owner = newOwner;
	win->view->ownerView = newOwner ? newOwner->view : NULL;
	win->view->surfaceKind = newOwner ? WMSurfacePanel : WMSurfaceToplevel;
	if (win->view->surface) {
		win->view->surface->parent = newOwner && newOwner->view->surface ? newOwner->view->surface : NULL;
		win->view->surface->kind = win->view->surfaceKind;
		W_UpdateTopLevelHints(win->view);
	}
}

#define MIN_ZOOM 0.5
#define MAX_ZOOM 4.0

/* the window grows and shrinks with its zoom: one that asked for it, or one of a single size
 * (WMSetWindowFixedSize: its content at a larger zoom needs a larger window, at a smaller one leaves no room empty) */
static Bool zoomResizes(_Window *win)
{
	return (win->view->flags.zoomResizes || win->flags.fixedSize) && !win->flags.constrained;
}

/*
 * The window keeps its size on the screen and its content is laid out again
 * at a new zoom (the default); only a window that asked for it, or of one
 * size, and is not maximized, fullscreen or tiled, grows and shrinks with
 * its zoom.
 */
static Bool zoomReflows(_Window *win)
{
	return !zoomResizes(win);
}

/* the size hints in surface units, as the backend sees them */
static void surfaceHints(_Window *win, unsigned *minW, unsigned *minH, unsigned *maxW, unsigned *maxH)
{
	double z = win->view->zoom > 0 ? win->view->zoom : 1.0, zmin = z, zmax = z;

	if (zoomReflows(win)) {
		/* zooming in does not make the window larger: its content gets a smaller zoom
		 * where the window is too small for it (fittingZoom) */
		zmax = win->wantedZoom > 0 ? win->wantedZoom : 1.0;
		zmin = WMIN(zmax, 1.0);
	}
	*minW = win->minSize.width ? W_ZoomLength(win->minSize.width, zmin) : 0;
	*minH = win->minSize.height ? W_ZoomLength(win->minSize.height, zmin) : 0;
	*maxW = win->maxSize.width ? W_ZoomLength(win->maxSize.width, zmax) : 0;
	*maxH = win->maxSize.height ? W_ZoomLength(win->maxSize.height, zmax) : 0;
	if (win->flags.fixedSize) {
		/* one size: its smallest and largest the same (the compositor offers no resizing nor maximizing) */
		if (win->layout == NULL) {
			*minW = W_ZoomLength(win->view->size.width, z);
			*minH = W_ZoomLength(win->view->size.height, z);
		}
		*maxW = *minW;
		*maxH = *minH;
	}
}

static void updateHints(_Window *win)
{
	WMSurface *s = win->view->surface;

	if (s == NULL)
		return;
	surfaceHints(win, &s->minWidth, &s->minHeight, &s->maxWidth, &s->maxHeight);
	s->level = win->level;
	s->titled = (win->style & WMTitledWindowMask) != 0;
	s->closable = (win->style & WMClosableWindowMask) != 0;
	s->fixedSize = win->flags.fixedSize;
	wfree(s->title);
	s->title = win->title ? wstrdup(win->title) : NULL;
	W_UpdateTopLevelHints(win->view);
}

static void relayout(_Window *win);

/* another zoom: told to the observers and to the window's resize action (a zoom at its smallest size
 * changes no size) */
static void postZoomed(_Window *win)
{
	WMPostNotificationName(WMWindowZoomDidChangeNotification, win, NULL);
	if (win->view->resizeAction)
		win->view->resizeAction(win, win->view->resizeData);
}
static void takeSurfaceSize(_Window *win, unsigned sw, unsigned sh);
static void willResize(W_ViewDelegate *self, WMView *view, unsigned *width, unsigned *height);

/* the owner zoomed while the panel is open: the panel too */
static void ownerZoomed(void *self, WMNotification *notif)
{
	_Window *win = self;

	(void)notif;
	if (win->owner)
		WMSetWindowZoom(win, win->owner->wantedZoom > 0 ? win->owner->wantedZoom : 1.0);
}

static void realizeObserver(void *self, WMNotification *notif)
{
	_Window *win = self;

	(void)notif;
	/*
	 * A panel opens at the zoom of its owner (view.c gave it that one): the
	 * zoom it keeps when it is resized, as if asked for, and the one it follows.
	 */
	if (win->owner && W_TopLevelOfView(win->owner->view)) {
		win->wantedZoom = win->owner->wantedZoom > 0 ? win->owner->wantedZoom : W_ViewZoom(win->view);
		WMAddNotificationObserver(ownerZoomed, win, WMWindowZoomDidChangeNotification, win->owner);
	}
	if (win->layout)
		relayout(win);	/* the texts and fonts are known by now */
	updateHints(win);
}

void WMSetWindowTitle(WMWindow *win, const char *title)
{
	wfree(win->title);
	win->title = title ? wstrdup(title) : NULL;
	W_SetViewTitle(win->view, title);
}

char *WMGetWindowTitle(WMWindow *win)
{
	return win->title;
}

void WMSetWindowMiniwindowTitle(WMWindow *win, const char *title)
{
	wfree(win->miniTitle);
	win->miniTitle = title ? wstrdup(title) : NULL;
}

void WMSetWindowMiniwindowImage(WMWindow *win, RImage *image)
{
	WMReleasePixmap(win->miniImage);
	win->miniImage = image ? WMCreatePixmapFromRImage(win->view->screen, image, 0) : NULL;
}

void WMSetWindowMiniwindowPixmap(WMWindow *win, WMPixmap *pixmap)
{
	WMRetainPixmap(pixmap);
	WMReleasePixmap(win->miniImage);
	win->miniImage = pixmap;
}

void WMSetWindowCloseAction(WMWindow *win, WMAction *action, void *clientData)
{
	win->closeAction = action;
	win->closeData = clientData;
}

void WMSetWindowInitialPosition(WMWindow *win, int x, int y)
{
	win->flags.setPPos = 1;
	win->ppos.x = x;
	win->ppos.y = y;
	W_MoveView(win->view, x, y);
}

void WMSetWindowUserPosition(WMWindow *win, int x, int y)
{
	win->flags.setUPos = 1;
	win->upos.x = x;
	win->upos.y = y;
	W_MoveView(win->view, x, y);
}

void WMSetWindowAspectRatio(WMWindow *win, int minX, int minY, int maxX, int maxY)
{
	win->flags.setAspect = 1;
	win->minAspectX = minX;
	win->minAspectY = minY;
	win->maxAspectX = maxX;
	win->maxAspectY = maxY;
}

void WMSetWindowMaxSize(WMWindow *win, unsigned width, unsigned height)
{
	win->maxSize.width = width;
	win->maxSize.height = height;
	updateHints(win);
}

/*
 * A window of one size, that of what it shows (its box, WMSetWindowLayout):
 * fitted to it again when it changes, smaller too, so no room is left
 * empty; the compositor is told its smallest and largest are the same,
 * and offers neither resizing nor maximizing; its zoom (Ctrl + - 0)
 * makes it larger or smaller with what it shows. Only for popups looked
 * at briefly, however much they show (an alert, a password asked, the
 * progress of a job, a text to read that scrolls); not for a window
 * people work in for long, resize or keep moving: there more room or
 * maximizing is theirs to choose.
 */
void WMSetWindowFixedSize(WMWindow *win, Bool flag)
{
	win->flags.fixedSize = flag ? 1 : 0;
	if (win->layout) {
		relayout(win);
		return;
	}
	updateHints(win);
}

void WMSetWindowMinSize(WMWindow *win, unsigned width, unsigned height)
{
	win->userMinSize.width = width;
	win->userMinSize.height = height;
	if (win->layout) {
		relayout(win);
		return;
	}
	win->minSize.width = width;
	win->minSize.height = height;
	updateHints(win);
}

/* --- responsive windows: a box fills the window, the window never smaller than it needs --- */

/*
 * The minimum is the larger of the program's and the box's; the window
 * grows to it when smaller; the box (expanding to the window) is laid out
 * again, its rows and columns measured from what they show now.
 */
Bool WMGetWindowBounds(WMWindow *win, unsigned *width, unsigned *height);

static void relayout(_Window *win)
{
	WMSize need, cur = win->view->size;
	unsigned w, h;

	/* one pass: what it needs measured once, for its minimum and for its box */
	W_BeginLayout(win->view->screen);
	need = WMGetWidgetPreferredSize(win->layout);
	win->minSize.width = WMAX(win->userMinSize.width, need.width);
	win->minSize.height = WMAX(win->userMinSize.height, need.height);
	if (win->flags.fixedSize && !win->flags.constrained) {
		/* one size: what it shows, its texts wrapped at that width; smaller too, no room left empty */
		int fh = W_WidgetMeasures(win->layout) ? W_PreferredHeightForWidth(win->layout, (int)win->minSize.width) : -1;

		if (fh > 0)
			win->minSize.height = WMAX(win->userMinSize.height, (unsigned)fh);
		w = win->minSize.width;
		h = win->minSize.height;
	} else {
		w = WMAX(cur.width, win->minSize.width);
		h = WMAX(cur.height, win->minSize.height);
	}
	{
		/*
		 * Never grown past the room the compositor has (a small screen):
		 * the parts that expand give some back instead
		 */
		unsigned bw, bh;

		if (!win->flags.constrained && WMGetWindowBounds(win, &bw, &bh)) {
			win->minSize.width = WMIN(win->minSize.width, bw);
			win->minSize.height = WMIN(win->minSize.height, bh);
			if (w > cur.width)
				w = WMAX(cur.width, WMIN(w, bw));
			if (h > cur.height)
				h = WMAX(cur.height, WMIN(h, bh));
		}
	}
	if ((w != cur.width || h != cur.height) && win->flags.constrained && win->view->surface &&
	    win->view->pinnedSurface.width) {
		/* a maximized window cannot grow: its content takes a smaller zoom */
		takeSurfaceSize(win, win->view->pinnedSurface.width, win->view->pinnedSurface.height);
	} else if (w != cur.width || h != cur.height) {
		WMResizeWidget(win, w, h);
	}
	W_RelayoutBox(win->layout);
	win->view->flags.layoutPending = 0;	/* what was waiting for it to show: laid out now */
	updateHints(win);
	W_EndLayout(win->view->screen);
}

static void fontsChanged(void *self, WMNotification *notif)
{
	_Window *win = self;

	(void)notif;
	if (win->layout)
		relayout(win);
}

/* the program cannot make it smaller than its content either (the compositor holds to the hints) */
static void willResize(W_ViewDelegate *self, WMView *view, unsigned *width, unsigned *height)
{
	_Window *win = self->data;

	(void)view;
	if (win->layout == NULL)
		return;
	if (win->flags.fixedSize && !win->flags.constrained) {
		/* one size: a size from elsewhere (a configure) not taken */
		*width = win->minSize.width;
		*height = win->minSize.height;
		return;
	}
	*width = WMAX(*width, win->minSize.width);
	*height = WMAX(*height, win->minSize.height);
}

void WMSetWindowLayout(WMWindow *win, WMBox *box)
{
	if (win->view->delegate == NULL) {
		W_ViewDelegate *d = wmalloc(sizeof(W_ViewDelegate));

		memset(d, 0, sizeof(*d));
		d->data = win;
		d->willResize = willResize;
		win->view->delegate = d;	/* freed with the window */
	}
	if (win->layout == NULL) {
		WMAddNotificationObserver(fontsChanged, win, WMSystemFontsDidChangeNotification, NULL);
		WMAddNotificationObserver(fontsChanged, win, WMLanguageDidChangeNotification, NULL);
	}
	win->layout = box;
	WMSetViewExpandsToParent(WMWidgetView(box), 0, 0, 0, 0);
	relayout(win);
}

void WMRelayoutWindow(WMWindow *win)
{
	if (win->layout)
		relayout(win);
}

void WMFitWindow(WMWindow *win)
{
	WMSize need;
	int h;

	if (win->layout == NULL)
		return;
	/* one pass: its box measured once, for the size and for the layout at it */
	W_BeginLayout(win->view->screen);
	need = WMGetWidgetPreferredSize(win->layout);
	h = W_WidgetMeasures(win->layout) ? W_PreferredHeightForWidth(win->layout, (int)need.width) : -1;
	/* the minimum first: the old one (more shown then) would keep it from getting smaller (willResize) */
	win->minSize.width = WMAX(need.width, win->userMinSize.width);
	win->minSize.height = WMAX(h >= 0 ? (unsigned)h : need.height, win->userMinSize.height);
	WMResizeWidget(win, win->minSize.width, win->minSize.height);
	relayout(win);
	W_EndLayout(win->view->screen);
}

WMBox *WMCreateWindowBox(WMWindow *win)
{
	WMBox *box = WMCreateColumnBox(win);

	WMSetBoxBorderWidth(box, WMDefaultMargin);
	WMSetBoxSpacing(box, WMDefaultSpacing);
	WMSetWindowLayout(win, box);
	return box;
}

void WMSetWindowBaseSize(WMWindow *win, unsigned width, unsigned height)
{
	win->baseSize.width = width;
	win->baseSize.height = height;
}

void WMSetWindowResizeIncrements(WMWindow *win, unsigned wIncr, unsigned hIncr)
{
	win->resizeIncrement.width = wIncr;
	win->resizeIncrement.height = hIncr;
}

/* --- zoom ----------------------------------------------------------------- */

/*
 * The zoom the content gets in a surface of this size: the one asked for, or
 * smaller when the window at that zoom would be smaller than its minimum (the
 * content never laid out past the window's edges), never under MIN_ZOOM.
 */
static double fittingZoom(_Window *win, unsigned sw, unsigned sh)
{
	double want = win->wantedZoom > 0 ? win->wantedZoom : 1.0, z = want;

	if (win->minSize.width)
		z = WMIN(z, (double)sw / win->minSize.width);
	if (win->minSize.height)
		z = WMIN(z, (double)sh / win->minSize.height);
	if (z < want)
		z = floor(z * 100.0) / 100.0;	/* steady while the size changes by a pixel */
	return WMAX(z, MIN_ZOOM);
}

/*
 * The window takes the size of its surface (surface units: what the
 * compositor gave it, or has now): the surface keeps exactly that size, the
 * content gets the zoom that fits in it and is laid out at the size in view
 * units it then has (rounded up: no strip left unpainted at the edges).
 */
static void takeSurfaceSize(_Window *win, unsigned sw, unsigned sh)
{
	W_View *view = win->view;
	double old = view->zoom > 0 ? view->zoom : 1.0, z = fittingZoom(win, sw, sh);
	unsigned vw = (unsigned)WMAX(1, (int)ceil(sw / z - 1e-6));
	unsigned vh = (unsigned)WMAX(1, (int)ceil(sh / z - 1e-6));
	Bool zoomed = fabs(z - old) > 1e-6;

	view->zoom = z;
	view->pinnedSurface.width = sw;
	view->pinnedSurface.height = sh;
	view->pinnedView.width = vw;
	view->pinnedView.height = vh;
	if (vw != view->size.width || vh != view->size.height)
		W_ResizeView(view, vw, vh);
	else if (zoomed || (view->surface && (view->surface->width != sw || view->surface->height != sh)))
		W_UpdateTopLevelSurfaceSize(view);
	if (zoomed) {
		updateHints(win);
		postZoomed(win);
	}
}

void WMSetWindowZoom(WMWindow *win, double zoom)
{
	W_View *view = win->view;
	double old = view->zoom > 0 ? view->zoom : 1.0;

	if (zoom < MIN_ZOOM)
		zoom = MIN_ZOOM;
	if (zoom > MAX_ZOOM)
		zoom = MAX_ZOOM;
	if (zoom > old && zoomResizes(win) && view->surface && view->surface->boundsWidth > 0 &&
	    view->surface->boundsHeight > 0 && view->size.width > 0 && view->size.height > 0) {
		/* growing with its zoom: no larger than the room the compositor has (a small screen) */
		double fit = WMIN((double)view->surface->boundsWidth / view->size.width,
				  (double)view->surface->boundsHeight / view->size.height);

		if (zoom > fit)
			zoom = WMAX(old, fit);
	}
	if (fabs(zoom - win->wantedZoom) < 1e-6 && fabs(zoom - old) < 1e-6)
		return;
	win->wantedZoom = zoom;
	if (zoomReflows(win) && view->surface) {
		/* the window keeps its size: only its content gets larger or smaller */
		takeSurfaceSize(win, view->surface->width, view->surface->height);
		updateHints(win);
		return;
	}
	if (fabs(zoom - old) < 1e-6)
		return;
	view->zoom = zoom;
	if (zoomResizes(win)) {
		/* the content keeps its layout and the window grows or shrinks
		 * (not a maximized one: the compositor keeps its size) */
		W_UpdateTopLevelSurfaceSize(view);
	} else {
		/* the window keeps its size and the content lays itself out again */
		int w = (int)floor(view->size.width * old / zoom + 0.5);
		int h = (int)floor(view->size.height * old / zoom + 0.5);

		if (win->minSize.width && w < (int)win->minSize.width)
			w = (int)win->minSize.width;
		if (win->minSize.height && h < (int)win->minSize.height)
			h = (int)win->minSize.height;
		if (win->maxSize.width && w > (int)win->maxSize.width)
			w = (int)win->maxSize.width;
		if (win->maxSize.height && h > (int)win->maxSize.height)
			h = (int)win->maxSize.height;
		if ((unsigned)w != view->size.width || (unsigned)h != view->size.height)
			W_ResizeView(view, (unsigned)WMAX(1, w), (unsigned)WMAX(1, h));
		else
			W_UpdateTopLevelSurfaceSize(view);
	}
	updateHints(win);
	postZoomed(win);
}

double WMGetWindowZoom(WMWindow *win)
{
	return win->view->zoom > 0 ? win->view->zoom : 1.0;
}

/* the largest size the compositor has room for (the usable part of the screen), in the window's
 * units; False when it did not say */
Bool WMGetWindowBounds(WMWindow *win, unsigned *width, unsigned *height)
{
	WMSurface *s = win->view->surface;
	double z = win->view->zoom > 0 ? win->view->zoom : 1.0;

	if (s == NULL || s->boundsWidth <= 0 || s->boundsHeight <= 0)
		return False;
	*width = (unsigned)(s->boundsWidth / z);
	*height = (unsigned)(s->boundsHeight / z);
	return True;
}

/* maximized, fullscreen or tiled: the compositor sets its size (not one to remember) */
Bool WMIsWindowSizeImposed(WMWindow *win)
{
	return win->flags.constrained ? True : False;
}

void WMSetWindowZoomEnabled(WMWindow *win, Bool flag)
{
	win->view->flags.zoomKeys = flag ? 1 : 0;
}

void WMSetWindowZoomResizesWindow(WMWindow *win, Bool flag)
{
	win->view->flags.zoomResizes = flag ? 1 : 0;
}

/* the usual steps of browsers; direction 0 goes back to the default */
static double nextZoom(double zoom, int direction, double def)
{
	static const double steps[] = { 0.5, 0.67, 0.75, 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0,
		2.5, 3.0, 4.0 };
	int n = (int)(sizeof(steps) / sizeof(steps[0])), i;

	if (direction == 0)
		return def;
	if (direction > 0) {
		for (i = 0; i < n && steps[i] <= zoom + 1e-6; i++)
			;
		return i < n ? steps[i] : steps[n - 1];
	}
	for (i = n - 1; i >= 0 && steps[i] >= zoom - 1e-6; i--)
		;
	return i >= 0 ? steps[i] : steps[0];
}

Bool W_WindowZoomKey(W_View *top, WMEvent *event)
{
	int direction;
	_Window *win;

	if (!top->flags.zoomKeys || top->self == NULL || ((W_Class *)top->self)[0] != WC_Window)
		return False;
	if ((event->state & ControlMask) == 0 || (event->state & Mod1Mask))
		return False;
	switch (event->keysym) {
	case 0x2b:	/* plus */
	case 0x3d:	/* equal: the same key without Shift */
	case 0xffab:	/* KP_Add */
		direction = 1;
		break;
	case 0x2d:	/* minus */
	case 0x5f:	/* underscore: the same key with Shift */
	case 0xffad:	/* KP_Subtract */
		direction = -1;
		break;
	case 0x30:	/* 0 */
	case 0xffb0:	/* KP_0 */
	case 0xff9e:	/* KP_Insert: KP_0 without NumLock */
		direction = 0;
		break;
	default:
		return False;
	}
	win = top->self;
	WMSetWindowZoom(win, nextZoom(WMGetWindowZoom(win), direction,
				      top->screen->defaultZoom > 0 ? top->screen->defaultZoom : 1.0));
	return True;
}

void WMSetWindowLevel(WMWindow *win, int level)
{
	win->level = level;
	win->view->level = level;
	updateHints(win);
}

void WMSetWindowDocumentEdited(WMWindow *win, Bool flag)
{
	win->flags.documentEdited = flag ? 1 : 0;
}

int WMGetWindowStyle(WMWindow *win)
{
	return win->style;
}

void WMCloseWindow(WMWindow *win)
{
	W_UnmapView(win->view);
}

/* Resizes requested by the backend are clamped to the size hints. */
static void clampSize(_Window *win, int *w, int *h)
{
	if (win->minSize.width && *w < (int)win->minSize.width)
		*w = (int)win->minSize.width;
	if (win->minSize.height && *h < (int)win->minSize.height)
		*h = (int)win->minSize.height;
	if (win->maxSize.width && *w > (int)win->maxSize.width)
		*w = (int)win->maxSize.width;
	if (win->maxSize.height && *h > (int)win->maxSize.height)
		*h = (int)win->maxSize.height;
	if (win->resizeIncrement.width > 1)
		*w -= (*w - (int)win->baseSize.width) % (int)win->resizeIncrement.width;
	if (win->resizeIncrement.height > 1)
		*h -= (*h - (int)win->baseSize.height) % (int)win->resizeIncrement.height;
}

static void handleEvents(WMEvent *event, void *data)
{
	_Window *win = data;

	switch (event->type) {
	case ClientMessage:
		if (event->detail == WMWindowCloseRequest && win->closeAction)
			win->closeAction(win, win->closeData);
		break;
	case ConfigureNotify:
		/* the size comes in surface units (event.c) */
		if (event->width > 0 && event->height > 0) {
			int w = event->width, h = event->height;
			Bool was = win->flags.constrained;

			win->flags.constrained = event->detail == WMConfigureExact;
			if (was != win->flags.constrained)
				updateHints(win);
			if (zoomReflows(win)) {
				/* a maximized window takes the size it is given, not a multiple of the increments */
				if (!win->flags.constrained) {
					unsigned minW, minH, maxW, maxH;

					if (win->view->zoom == 1.0 && win->wantedZoom == 1.0) {
						clampSize(win, &w, &h);
					} else {
						surfaceHints(win, &minW, &minH, &maxW, &maxH);
						if (minW && w < (int)minW)
							w = (int)minW;
						if (minH && h < (int)minH)
							h = (int)minH;
						if (maxW && w > (int)maxW)
							w = (int)maxW;
						if (maxH && h > (int)maxH)
							h = (int)maxH;
					}
				}
				takeSurfaceSize(win, (unsigned)w, (unsigned)h);
			} else {
				/* a window that grows with its zoom: back at the zoom asked for */
				double z = win->wantedZoom > 0 ? win->wantedZoom : 1.0;
				Bool zoomed = fabs(z - win->view->zoom) > 1e-6;

				win->view->zoom = z;
				win->view->pinnedSurface.width = win->view->pinnedSurface.height = 0;
				w = WMAX(1, (int)floor(w / z + 0.5));
				h = WMAX(1, (int)floor(h / z + 0.5));
				clampSize(win, &w, &h);
				if ((unsigned)w != win->view->size.width || (unsigned)h != win->view->size.height)
					W_ResizeView(win->view, (unsigned)w, (unsigned)h);
				else if (zoomed)
					W_UpdateTopLevelSurfaceSize(win->view);
				if (zoomed) {
					updateHints(win);
					postZoomed(win);
				}
			}
		}
		break;
	case KeyPress:
		W_HandleButtonKeyEquivalent(win->view, event);
		break;
	case DestroyNotify:
		WMRemoveNotificationObserver(win);
		if (win->layout && win->view->delegate && win->view->delegate->willResize == willResize) {
			wfree(win->view->delegate);
			win->view->delegate = NULL;
		}
		wfree(win->title);
		wfree(win->miniTitle);
		WMReleasePixmap(win->miniImage);
		wfree(win);
		break;
	default:
		break;
	}
}

/* the keys the compositor keeps for itself come to this window too (a key being captured) */
void WMSetWindowInhibitsShortcuts(WMWindow *win, Bool flag)
{
	WMSurface *s = W_ViewSurface(win->view);
	WMBackend *b = WMWidgetScreen(win)->backend;

	if (s && b->ops->inhibitShortcuts)
		b->ops->inhibitShortcuts(b, s, flag);
}

void WMSetNextWindowActivationToken(WMScreen *scr, const char *token)
{
	WMBackend *b = scr->backend;

	if (b && b->ops->setActivationToken)
		b->ops->setActivationToken(b, token);
}

/* the next of the usual steps (direction 1 or -1), 1.0 for direction 0: for a zoom of one's own */
double WMNextZoomStep(double zoom, int direction)
{
	return nextZoom(zoom, direction, 1.0);
}

/* Ctrl + / Ctrl - / Ctrl 0 (the keys of the window zoom): 1, -1, 0; 2 for another key */
int WMZoomKeyDirection(const WMEvent *event)
{
	if (event->type != KeyPress || (event->state & ControlMask) == 0 || (event->state & Mod1Mask))
		return 2;
	switch (event->keysym) {
	case 0x2b: case 0x3d: case 0xffab:
		return 1;
	case 0x2d: case 0x5f: case 0xffad:
		return -1;
	case 0x30: case 0xffb0: case 0xff9e:
		return 0;
	default:
		return 2;
	}
}
