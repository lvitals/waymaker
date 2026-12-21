/*
 * wcolorwell.c -- WMColorWell: shows a color, edits it with the color panel
 *
 * Clicking a well activates it and opens the shared color panel; changes
 * in the panel go to the active well. Colors can be dragged out of a well
 * and dropped on another (type "application/X-color", text "#rrggbbaa").
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <stdio.h>
#include <stdlib.h>

#define COLOR_TYPE "application/X-color"
#define SWATCH_INSET 2	/* the color inside its sunken edge */
#define WELL_BORDER 8	/* a bordered well: the button around the color */
#define DEFAULT_WIDTH 60
#define DEFAULT_HEIGHT 30
#define DRAG_SWATCH 16	/* the color under the pointer while dragged */

const char *WMColorPanelColorChangedNotification = "WMColorPanelColorChangedNotification";
const char *WMColorPanelDidCloseNotification = "WMColorPanelDidCloseNotification";

typedef struct W_ColorWell {
	W_Class widgetClass;
	W_View *view;
	W_View *colorView;
	WMColor *color;
	WMAction *action;
	void *clientData;
	WMPoint ipoint;
	struct {
		unsigned int active:1;
		unsigned int bordered:1;
	} flags;
} ColorWell;

static WMArray *dropTypes(WMView *self);
static WMDragOperationType wantedDropOperation(WMView *self);
static void beganDrag(WMView *self, WMPoint *point);
static void endedDrag(WMView *self, WMPoint *point, Bool deposited);
static WMData *fetchDragData(WMView *self, char *type);
static WMDragSourceProcs dragSourceProcs = {
	dropTypes, wantedDropOperation, NULL, NULL, beganDrag, endedDrag, fetchDragData
};

static WMArray *requiredDataTypes(WMView *self, WMDragOperationType request, WMArray *sourceTypes);
static WMDragOperationType allowedOperation(WMView *self, WMDragOperationType request,
					    WMArray *sourceTypes);
static void performDragOperation(WMView *self, WMArray *dropData, WMArray *operations,
				 WMPoint *dropLocation);
static WMDragDestinationProcs dragDestinationProcs = {
	NULL, requiredDataTypes, allowedOperation, NULL, performDragOperation, NULL
};

static ColorWell *activeWell = NULL;

static void paintColorWell(WMView *view, WMPainter *p, void *data)
{
	ColorWell *cPtr = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height;

	if (cPtr->flags.bordered) {
		if (cPtr->flags.active)
			WMPaintFillRect(p, scr->white, 1, 1, (unsigned)(w - 2), (unsigned)(h - 2));
		W_PaintBezel(p, view, W_BezelWell, 0, 0, (unsigned)w, (unsigned)h, cPtr->flags.active ? WRSunken : WRRaised);
	}
}

static void paintColorView(WMView *view, WMPainter *p, void *data)
{
	ColorWell *cPtr = data;

	if (cPtr->color)
		WMPaintColorSwatch(p, cPtr->color, SWATCH_INSET, SWATCH_INSET, view->size.width - 2 * SWATCH_INSET, view->size.height - 2 * SWATCH_INSET);
	W_PaintBezel(p, view, W_BezelField, 0, 0, view->size.width, view->size.height, WRSunken);
}

static void layout(ColorWell *cPtr)
{
	int bw = cPtr->flags.bordered ? WELL_BORDER : 0;
	int w = (int)cPtr->view->size.width - 2 * bw, h = (int)cPtr->view->size.height - 2 * bw;

	W_MoveView(cPtr->colorView, bw, bw);
	W_ResizeView(cPtr->colorView, (unsigned)WMAX(1, w), (unsigned)WMAX(1, h));
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	layout(view->self);
}

static W_ViewDelegate wellDelegate = { NULL, NULL, didResize, NULL, NULL };

static void colorChangedObserver(void *data, WMNotification *notification)
{
	ColorWell *cPtr = data;
	WMColorPanel *panel = WMGetNotificationObject(notification);

	if (!cPtr->flags.active || activeWell != cPtr)
		return;
	WMSetColorWellColor(cPtr, WMGetColorPanelColor(panel));
	if (cPtr->action)
		cPtr->action(cPtr, cPtr->clientData);
}

static void deactivate(ColorWell *cPtr)
{
	cPtr->flags.active = 0;
	if (activeWell == cPtr)
		activeWell = NULL;
	W_InvalidateView(cPtr->view);
}

/* the panel closed: the well that opened it pops back up */
static void panelClosedObserver(void *data, WMNotification *notification)
{
	ColorWell *cPtr = data;

	(void)notification;
	if (cPtr->flags.active)
		deactivate(cPtr);
}

static void activate(ColorWell *cPtr)
{
	WMColorPanel *panel = WMGetColorPanel(cPtr->view->screen);

	if (activeWell && activeWell != cPtr)
		deactivate(activeWell);
	cPtr->flags.active = 1;
	activeWell = cPtr;
	W_InvalidateView(cPtr->view);
	if (cPtr->color)
		WMSetColorPanelColor(panel, cPtr->color);
	WMShowColorPanel(panel);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	ColorWell *cPtr = data;

	if (event->type == ButtonPress && event->button == Button1) {
		cPtr->ipoint.x = event->x_root;
		cPtr->ipoint.y = event->y_root;
	} else if (event->type == ButtonRelease && event->button == Button1 &&
		   !WMIsDraggingFromView(cPtr->colorView) && cPtr->flags.bordered) {
		if (cPtr->flags.active)
			deactivate(cPtr);
		else
			activate(cPtr);
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	ColorWell *cPtr = data;

	if (event->type == DestroyNotify) {
		if (activeWell == cPtr)
			activeWell = NULL;
		WMRemoveNotificationObserver(cPtr);
		WMReleaseColor(cPtr->color);
		wfree(cPtr);
	}
}

WMColorWell *WMCreateColorWell(WMWidget *parent)
{
	ColorWell *cPtr = wmalloc(sizeof(ColorWell));
	WMArray *types;

	cPtr->widgetClass = WC_ColorWell;
	cPtr->view = W_CreateView(W_VIEW(parent));
	cPtr->view->self = cPtr;
	cPtr->view->measure = &measureProcs;
	cPtr->view->delegate = &wellDelegate;
	cPtr->colorView = W_CreateView(cPtr->view);
	cPtr->colorView->flags.transparent = 0;
	cPtr->flags.bordered = 1;
	cPtr->color = WMBlackColor(cPtr->view->screen);

	WMSetViewPaintProc(cPtr->view, paintColorWell, cPtr);
	WMSetViewPaintProc(cPtr->colorView, paintColorView, cPtr);
	WMCreateEventHandler(cPtr->view, StructureNotifyMask, handleEvents, cPtr);
	WMCreateEventHandler(cPtr->view, ButtonPressMask | ButtonReleaseMask, handleActionEvents, cPtr);
	WMCreateEventHandler(cPtr->colorView, ButtonPressMask | ButtonReleaseMask,
			     handleActionEvents, cPtr);

	WMSetViewDraggable(cPtr->colorView, &dragSourceProcs, NULL);
	types = WMCreateArray(1);
	WMAddToArray(types, COLOR_TYPE);
	WMRegisterViewForDraggedTypes(cPtr->view, types);
	WMRegisterViewForDraggedTypes(cPtr->colorView, types);
	WMFreeArray(types);
	WMSetViewDragDestinationProcs(cPtr->view, &dragDestinationProcs);
	WMSetViewDragDestinationProcs(cPtr->colorView, &dragDestinationProcs);

	WMAddNotificationObserver(colorChangedObserver, cPtr, WMColorPanelColorChangedNotification, NULL);
	WMAddNotificationObserver(panelClosedObserver, cPtr, WMColorPanelDidCloseNotification, NULL);
	W_ResizeView(cPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	W_MapView(cPtr->colorView);
	return cPtr;
}

static WMSize preferredSize(WMWidget *w)
{
	WMSize size;

	(void)w;
	size.width = WMColorWellWidth;
	size.height = WMColorWellHeight;
	return size;
}

void WMSetColorWellColor(WMColorWell *cPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(cPtr->color);
	cPtr->color = color;
	W_InvalidateView(cPtr->colorView);
}

WMColor *WMGetColorWellColor(WMColorWell *cPtr)
{
	return cPtr->color;
}

void WMSetColorWellBordered(WMColorWell *cPtr, Bool flag)
{
	cPtr->flags.bordered = flag ? 1 : 0;
	layout(cPtr);
	W_InvalidateView(cPtr->view);
}

void WSetColorWellBordered(WMColorWell *cPtr, Bool flag)
{
	WMSetColorWellBordered(cPtr, flag);
}

void WMSetColorWellAction(WMColorWell *cPtr, WMAction *action, void *data)
{
	cPtr->action = action;
	cPtr->clientData = data;
}

/* --- drag and drop ---------------------------------------------------- */

static ColorWell *wellOfView(WMView *view)
{
	return view->self ? view->self : view->parent->self;
}

static WMArray *dropTypes(WMView *self)
{
	WMArray *types = WMCreateArray(1);

	(void)self;
	WMAddToArray(types, COLOR_TYPE);
	return types;
}

static WMDragOperationType wantedDropOperation(WMView *self)
{
	(void)self;
	return WDOperationCopy;
}

static void beganDrag(WMView *self, WMPoint *point)
{
	ColorWell *cPtr = wellOfView(self);
	WMPixmap *swatch = WMCreatePixmap(self->screen, DRAG_SWATCH, DRAG_SWATCH, 32, False);
	RColor c = WMGetRColorFromColor(cPtr->color);

	(void)point;
	RClearImage(WMGetPixmapRImage(swatch), &c);
	RBevelImage(WMGetPixmapRImage(swatch), RBEV_RAISED);
	WMSetViewDragImage(self, swatch);
	WMReleasePixmap(swatch);
}

static void endedDrag(WMView *self, WMPoint *point, Bool deposited)
{
	(void)self;
	(void)point;
	(void)deposited;
}

static WMData *fetchDragData(WMView *self, char *type)
{
	ColorWell *cPtr = wellOfView(self);
	char buf[16];

	(void)type;
	snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", cPtr->color->red >> 8, cPtr->color->green >> 8,
		 cPtr->color->blue >> 8, cPtr->color->alpha >> 8);
	return WMCreateDataWithBytes(buf, (unsigned)strlen(buf));
}

static WMArray *requiredDataTypes(WMView *self, WMDragOperationType request, WMArray *sourceTypes)
{
	WMArray *types = WMCreateArray(1);

	(void)self;
	(void)request;
	(void)sourceTypes;
	WMAddToArray(types, COLOR_TYPE);
	return types;
}

static WMDragOperationType allowedOperation(WMView *self, WMDragOperationType request,
					    WMArray *sourceTypes)
{
	(void)request;
	(void)sourceTypes;
	/* dropping a well's color on itself does nothing */
	if (WMIsDraggingFromView(((ColorWell *)wellOfView(self))->colorView))
		return WDOperationNone;
	return WDOperationCopy;
}

static void performDragOperation(WMView *self, WMArray *dropData, WMArray *operations,
				 WMPoint *dropLocation)
{
	ColorWell *cPtr = wellOfView(self);
	WMData *data = WMGetFromArray(dropData, 0);
	char *text;
	RColor c;

	(void)operations;
	(void)dropLocation;
	if (data == NULL)
		return;
	text = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	if (strlen(text) == 9) {
		unsigned long v = strtoul(text + 1, NULL, 16);

		c.red = (unsigned char)(v >> 24);
		c.green = (unsigned char)(v >> 16);
		c.blue = (unsigned char)(v >> 8);
		c.alpha = (unsigned char)v;
	} else if (!RParseColor(text, &c)) {
		wfree(text);
		return;
	}
	wfree(text);
	{
		WMColor *color = WMCreateColorWithRColor(self->screen, &c);

		WMSetColorWellColor(cPtr, color);
		WMReleaseColor(color);
	}
	if (cPtr->action)
		cPtr->action(cPtr, cPtr->clientData);
}
