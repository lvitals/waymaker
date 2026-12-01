/*
 * pin.c -- a picture pinned over the windows, to look at while working (wmshot --pin)
 *
 * A window of the picture alone, at its logical size (within most of the
 * screen), the picture fitted when it is resized. Waymaker keeps it over
 * the other windows (KeepOnTop of its app_id, wmshot-pinned); elsewhere it
 * is a window like the others. Escape, q or a double click closes it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "editor.h"
#include <WINGs/WWaymaker.h>

#include <WINGs/WBackend.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DOUBLE_CLICK_MS 400

typedef struct PinView {
	/* these two fields must come first, in this order */
	int widgetClass;
	WMView *view;
} PinView;

static struct {
	WMScreen *scr;
	WMWindow *win;
	PinView image;
	RImage *picture;
	Canvas *shown;
	unsigned shownW, shownH;
	WMColor *back;
	unsigned long lastClick;
	WMEventHook *nextHook;
} pin;

static void closePin(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

static void paintPin(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);
	double ds = WMPainterDeviceScale(p), k;
	unsigned dw, dh;
	int x, y;

	(void)data;
	WMPaintFillRect(p, pin.back, 0, 0, size.width, size.height);
	k = fmin((double)size.width / pin.picture->width, (double)size.height / pin.picture->height);
	dw = (unsigned)fmax(1, pin.picture->width * k * ds + 0.5);
	dh = (unsigned)fmax(1, pin.picture->height * k * ds + 0.5);
	if (pin.shown == NULL || pin.shownW != dw || pin.shownH != dh) {
		RImage *scaled = (int)dw == pin.picture->width && (int)dh == pin.picture->height ?
					 RRetainImage(pin.picture) :
					 RSmoothScaleImage(pin.picture, dw, dh);

		if (pin.shown)
			canvas_destroy(pin.shown);
		pin.shown = scaled ? paint_canvas_from_image(scaled) : NULL;
		if (scaled)
			RReleaseImage(scaled);
		pin.shownW = dw;
		pin.shownH = dh;
	}
	if (pin.shown == NULL)
		return;
	x = (int)(size.width - pin.picture->width * k) / 2;
	y = (int)(size.height - pin.picture->height * k) / 2;
	WMPaintDeviceARGB(p, pin.shown->pixels, pin.shown->width, pin.shown->height, pin.shown->width, x, y);
}

static void pinEvents(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type == ButtonPress && ev->button == Button1) {
		if (ev->time - pin.lastClick < DOUBLE_CLICK_MS)
			exit(0);
		pin.lastClick = ev->time;
	}
}

static int hook(WMEvent *ev)
{
	if (pin.win && ev->window == WMWidgetView(pin.win) && ev->type == KeyPress &&
	    (ev->keysym == WK_Escape || (ev->text[0] == 'q' && ev->text[1] == 0) ||
	     ((ev->state & ControlMask) && (ev->keysym == 'w' || ev->keysym == 'q'))))
		exit(0);
	return pin.nextHook ? pin.nextHook(ev) : 0;
}

void shot_pin_open(WMScreen *scr, RImage *img, double scale)
{
	unsigned sw = WMScreenWidth(scr), sh = WMScreenHeight(scr), ww, wh;
	const char *ignored = NULL;

	memset(&pin, 0, sizeof(pin));
	pin.scr = scr;
	pin.picture = img;
	pin.back = WMCreateRGBColor(scr, 0x2000, 0x2000, 0x2400, True);
	pin.win = WMCreateWindow(scr, "wmshot-pinned");
	WMSetWindowTitle(pin.win, _("Pinned Screenshot"));
	WMSetWindowCloseAction(pin.win, closePin, NULL);
	pin.image.widgetClass = W_RegisterUserWidget();
	pin.image.view = WMCreateView(WMWidgetView(pin.win), &pin.image);
	WMSetViewPaintProc(pin.image.view, paintPin, NULL);
	WMCreateEventHandler(pin.image.view, ButtonPressMask, pinEvents, NULL);
	{
		WMBox *box = WMCreateWindowBox(pin.win);

		WMSetBoxBorderWidth(box, 0);
		WMSetWidgetPreferredSize(&pin.image, 64, 48);
		WMAddBoxWidget(box, &pin.image, True, True);
	}
	ww = (unsigned)(img->width / (scale > 0 ? scale : 1));
	wh = (unsigned)(img->height / (scale > 0 ? scale : 1));
	if (sw && ww > sw * 6 / 10) {
		wh = wh * (sw * 6 / 10) / ww;
		ww = sw * 6 / 10;
	}
	if (sh && wh > sh * 6 / 10) {
		ww = ww * (sh * 6 / 10) / wh;
		wh = sh * 6 / 10;
	}
	WMResizeWidget(pin.win, ww, wh);
	pin.nextHook = WMHookEventHandler(hook);
	WMRealizeWidget(pin.win);
	WMMapSubwidgets(pin.win);
	WMMapWidget(pin.win);
	WMFlushScreen(scr);
	wm_ask_keep_on_top("wmshot-pinned", &ignored);	/* over the windows, on Waymaker */
}
