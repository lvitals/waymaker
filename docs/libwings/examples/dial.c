/*
 * dial.c -- a widget drawn by the program: a drawing area with a paint
 * procedure, the pointer and the keys, laid out by the boxes
 *
 *   cc -std=c99 -D_XOPEN_SOURCE=700 -I../../../libwings/include -o dial dial.c \
 *      ../../../libwings/libwings.a -lm
 *   ./dial                      on the Wayland session
 *   ./dial -snapshot out.png    the window rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#define DIAL_SIZE 160

typedef struct {
	WMScreen *scr;
	WMWidget *area;
	WMSlider *slider;
	int value;	/* 0 .. 100 */
} Dial;

/* the dial painted: called with the area to repaint clipped in the painter */
static void paintDial(WMView *view, WMPainter *p, void *data)
{
	Dial *d = data;
	WMSize s = WMGetViewSize(view);
	double cx = s.width / 2.0, cy = s.height / 2.0, r = WMIN(s.width, s.height) / 2.0 - 8;
	double a = M_PI * (0.75 + 1.5 * d->value / 100.0);
	/* the colors of the theme and a font: each getter retains, released after */
	WMFont *font = WMBoldSystemFontOfSize(d->scr, 18);
	WMColor *base = WMBaseColor(d->scr), *face = WMSeparatorColor(d->scr), *accent = WMAccentColor(d->scr);
	WMColor *ink = WMTextColor(d->scr);
	char text[8];
	int tw;

	WMPaintFillRect(p, base, 0, 0, s.width, s.height);
	WMPaintRelief(p, 0, 0, s.width, s.height, WRSunken);
	WMPaintCapsule(p, face, cx, cy, cx, cy, r);	/* a disc: both ends at the middle */
	WMPaintCapsule(p, accent, cx, cy, cx + cos(a) * (r - 6), cy + sin(a) * (r - 6), 3);
	snprintf(text, sizeof(text), "%d", d->value);
	tw = WMWidthOfString(font, text, (int)strlen(text));
	WMPaintString(p, font, ink, (int)cx - tw / 2, (int)(cy + r / 2), text, (int)strlen(text));
	WMReleaseColor(base);
	WMReleaseColor(face);
	WMReleaseColor(accent);
	WMReleaseColor(ink);
	WMReleaseFont(font);
}

static void setValue(Dial *d, int value)
{
	d->value = WMAX(0, WMIN(100, value));
	WMSetSliderValue(d->slider, d->value);
	WMRedisplayWidget(d->area);	/* painted again at the next turn of the loop */
}

/* a click or the wheel on the dial */
static void dialPressed(WMEvent *event, void *data)
{
	Dial *d = data;

	if (event->button == Button4)
		setValue(d, d->value + 5);
	else if (event->button == Button5)
		setValue(d, d->value - 5);
	WMSetFocusToWidget(d->area);
}

/* the arrows while it has the focus */
static void dialKey(WMEvent *event, void *data)
{
	Dial *d = data;

	if (event->keysym == WK_Up || event->keysym == WK_Right)
		setValue(d, d->value + 1);
	else if (event->keysym == WK_Down || event->keysym == WK_Left)
		setValue(d, d->value - 1);
}

static void slid(WMWidget *w, void *data)
{
	Dial *d = data;

	d->value = WMGetSliderValue((WMSlider *)w);
	WMRedisplayWidget(d->area);
}

static void closeWindow(WMWidget *w, void *data)
{
	(void)w;
	WMBreakMainLoop(((Dial *)data)->scr);
}

int main(int argc, char **argv)
{
	Dial d;
	WMWindow *win;
	WMBox *content;
	const char *snap = argc > 2 && strcmp(argv[1], "-snapshot") == 0 ? argv[2] : NULL;

	memset(&d, 0, sizeof(d));
	d.value = 40;
	WMInitializeApplication("Dial", &argc, argv);
	d.scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(800, 600)) : WMOpenScreen(NULL);
	if (d.scr == NULL)
		return 1;
	win = WMCreateWindow(d.scr, "dial");
	WMSetWindowTitle(win, "Dial");
	WMSetWindowCloseAction(win, closeWindow, &d);
	content = WMCreateWindowBox(win);

	d.area = WMCreateDrawingArea(content);
	WMSetWidgetPreferredSize(d.area, DIAL_SIZE, DIAL_SIZE);
	WMSetViewPaintProc(WMWidgetView(d.area), paintDial, &d);
	WMSetViewAcceptsFocus(WMWidgetView(d.area), True);
	WMCreateEventHandler(WMWidgetView(d.area), ButtonPressMask, dialPressed, &d);
	WMCreateEventHandler(WMWidgetView(d.area), KeyPressMask, dialKey, &d);
	WMAddBoxWidget(content, d.area, True, True);	/* grows with the window */

	d.slider = WMCreateSlider(content);
	WMSetSliderMinValue(d.slider, 0);
	WMSetSliderMaxValue(d.slider, 100);
	WMSetSliderValue(d.slider, d.value);
	WMSetSliderContinuous(d.slider, True);
	WMSetSliderAction(d.slider, slid, &d);
	WMAddBoxWidget(content, d.slider, False, True);

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		RImage *img;

		WMFlushScreen(d.scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(d.scr);
	return 0;
}
