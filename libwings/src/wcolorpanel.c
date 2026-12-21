/*
 * wcolorpanel.c -- the color panel
 *
 * Modes, as in WINGs: color wheel, gray scale, RGB, CMYK, HSB, custom
 * palette (an image to pick from, loadable from a file) and a list of
 * named colors. Sliders show live gradients. The magnifying glass picks a
 * color from the screen through the backend. An opacity slider applies
 * to every mode.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "rasterP.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* the smallest panel; it grows (resized, maximized, zoomed) around a centered column */
#define PWIDTH 300
#define PHEIGHT 398
#define MAX_COLUMN 560	/* the column of controls is at most this wide */
#define SLIDER_H 18
#define FIELD_W 52
#define SLIDER_MIN_W 80	/* a channel's slider: the least it shrinks to */
#define MODE_BUTTON 34	/* a mode button: its picture and a border */
#define MODE_BUTTON_MAX 72	/* and no wider than this as the panel widens */
#define WELL_W 60	/* the color chosen */
#define WELL_H 50
#define MAGNIFY_W 52	/* the magnifier beside it */
#define HEX_LETTERS 8	/* "#RRGGBB": room for so many letters */
#define PALETTE_MIN_H 40	/* the palette image: at least this tall */
#define MODE_GAP 1	/* between the mode buttons: a line, they read as one bar */
#define WHEEL_MIN 60	/* the smallest the wheel gets */
#define WHEEL_SLIDER_GAP 28	/* between the wheel and its brightness slider */
#define WHEEL_SLIDER_W 22	/* the brightness slider, across */
#define WHEEL_MARGIN 6	/* the wheel clear of the mode area's top and bottom */
#define MODE_COUNT 7	/* wheel, gray, RGB, CMYK, HSB, palette, list */
#define MODE_AREA_MIN 200	/* the mode area, and the wheel at first: at least this, both ways */
#define MARK_SIZE 7	/* the mark of the color on the wheel (odd: centered on it) */
#define KNOB 8	/* the sliders' knob */
#define COLOR_ROW_H 20	/* a row of the list of named colors */
#define SWATCH_W 20	/* its swatch */
#define SWATCH_INSET 2	/* clear of the row's edges */
#define SWATCH_TEXT_GAP 6	/* between the swatch and the name */

typedef enum { CPRgb, CPCmyk, CPHsb, CPGray, CPCount } SliderSet;

struct W_ColorPanel {
	WMWindow *win;
	WMButton *modeButtons[MODE_COUNT];
	WMColorWell *colorWell;
	WMButton *magnifyButton;
	WMFrame *modeFrames[MODE_COUNT];
	WMFrame *modeArea;	/* where the frame of the mode shown fills */
	WMBox *setBoxes[CPCount];	/* the slider rows of each set */

	/* wheel */
	WMView *wheelView;	/* the view of wheelArea */
	WMWidget *wheelArea;
	WMBox *wheelBox;	/* the wheel and its slider, centered in the mode area */
	RImage *wheelImage;
	WMPixmap *wheelPixmap;
	int wheelBrightness;
	WMSlider *wheelBrightnessSlider;
	int wheelSize;

	/* slider modes */
	WMSlider *sliders[CPCount][4];
	WMTextField *fields[CPCount][4];
	WMLabel *labels[CPCount][4];

	/* palette */
	WMView *paletteView;
	RImage *paletteImage;
	WMPixmap *palettePixmap;
	WMButton *paletteLoadButton;
	RImage *paletteSource;	/* a loaded image, scaled to the palette area */

	/* color list */
	WMList *colorList;

	WMSlider *alphaSlider;
	WMTextField *alphaField;
	WMTextField *hexField;
	WMLabel *hexLabel, *alphaLabel;
	int rows[CPCount];	/* slider rows of each set */

	RColor color;	/* current color, alpha included */
	RHSVColor hsv;	/* kept separately so hue survives gray colors */
	WMColorPanelMode mode;
	WMAction2 *action;
	void *clientData;
	Bool updating;
	Bool picking;
};

static void setColorInternal(WMColorPanel *panel, const RColor *c, const RHSVColor *hsv,
			     Bool notify);

/* ------------------------------------------------------------------ */
/* Rendering helpers                                                  */
/* ------------------------------------------------------------------ */

/*
 * The wheel image is rendered when painted, so a resize, which changes the
 * size many times in a row, only renders the size that gets shown.
 */
#define WHEEL_DARK 26	/* the brightness under which a hue does not show (a tenth) */

static void staleWheel(WMColorPanel *panel)
{
	WMReleasePixmap(panel->wheelPixmap);
	panel->wheelPixmap = NULL;
	if (panel->wheelView)
		W_InvalidateView(panel->wheelView);
}

static void renderWheel(WMColorPanel *panel)
{
	int x, y, r = panel->wheelSize / 2;

	if (panel->wheelImage && panel->wheelImage->width != panel->wheelSize) {
		RReleaseImage(panel->wheelImage);
		panel->wheelImage = NULL;
	}
	if (panel->wheelImage == NULL)
		panel->wheelImage = RCreateImage(panel->wheelSize, panel->wheelSize, 1);
	for (y = 0; y < panel->wheelSize; y++) {
		unsigned char *px = panel->wheelImage->data + (size_t)y * panel->wheelSize * 4;

		for (x = 0; x < panel->wheelSize; x++, px += 4) {
			double dx = x - r + 0.5, dy = y - r + 0.5, d = sqrt(dx * dx + dy * dy);
			RColor c;

			if (d > r) {
				px[0] = px[1] = px[2] = px[3] = 0;
				continue;
			} else {
				RHSVColor hsv;
				double a = atan2(-dy, dx) * 180.0 / 3.14159265358979;

				if (a < 0)
					a += 360.0;
				hsv.hue = (unsigned short)((int)a % 360);
				hsv.saturation = (unsigned char)(d * 255.0 / r);
				/* the hues always at full brightness: from black (or near it) a hue can be seen
				 * and chosen; the brightness is the slider's, the color chosen the well's */
				hsv.value = 255;
				RHSVtoRGB(&hsv, &c);
				/* soft edge */
				c.alpha = d > r - 1 ? (unsigned char)((r - d) * 255) : 255;
			}
			px[0] = c.red;
			px[1] = c.green;
			px[2] = c.blue;
			px[3] = c.alpha;
		}
	}
	WMReleasePixmap(panel->wheelPixmap);
	panel->wheelPixmap = WMCreatePixmapFromRImage(WMWidgetScreen(panel->win), panel->wheelImage, 0);
}

static void paintWheel(WMView *view, WMPainter *p, void *data)
{
	WMColorPanel *panel = data;
	int r = panel->wheelSize / 2;
	double a = panel->hsv.hue * 3.14159265358979 / 180.0;
	int cx = r + (int)(cos(a) * panel->hsv.saturation * r / 255.0);
	int cy = r - (int)(sin(a) * panel->hsv.saturation * r / 255.0);
	WMScreen *scr = view->screen;

	if (panel->wheelPixmap == NULL)
		renderWheel(panel);
	WMPaintPixmap(p, panel->wheelPixmap, 0, 0);
	/* the selection mark */
	WMPaintRect(p, scr->black, cx - MARK_SIZE / 2, cy - MARK_SIZE / 2, MARK_SIZE, MARK_SIZE);
	WMPaintRect(p, scr->white, cx - MARK_SIZE / 2 + 1, cy - MARK_SIZE / 2 + 1, MARK_SIZE - 2, MARK_SIZE - 2);
}

static void wheelEvents(WMEvent *ev, void *data)
{
	WMColorPanel *panel = data;
	int r = panel->wheelSize / 2;

	if ((ev->type == ButtonPress && ev->button == Button1) ||
	    (ev->type == MotionNotify && (ev->state & Button1Mask))) {
		double dx = ev->x - r + 0.5, dy = ev->y - r + 0.5, d = sqrt(dx * dx + dy * dy);
		double a = atan2(-dy, dx) * 180.0 / 3.14159265358979;
		RHSVColor hsv = panel->hsv;
		RColor c;

		if (a < 0)
			a += 360.0;
		if (d > r)
			d = r;
		hsv.hue = (unsigned short)((int)a % 360);
		hsv.saturation = (unsigned char)(d * 255.0 / r);
		/* from black, or too dark for a hue to show: the hue chosen at full brightness */
		if (panel->wheelBrightness < WHEEL_DARK)
			panel->wheelBrightness = 255;
		hsv.value = (unsigned char)panel->wheelBrightness;
		RHSVtoRGB(&hsv, &c);
		c.alpha = panel->color.alpha;
		setColorInternal(panel, &c, &hsv, True);
	}
}

/* gradient image for a slider: the color with one component swept */
typedef void ColorAt(WMColorPanel *panel, int index, double t, RColor *out);

static void setSliderGradient(WMColorPanel *panel, WMSlider *s, int index, ColorAt *f)
{
	int w = (int)WMWidgetWidth(s) - 2, h = (int)WMWidgetHeight(s) - 2, i, j;
	Bool vertical = h > w;
	int n = vertical ? h : w, m = vertical ? w : h;
	RImage *img;
	WMPixmap *pix;

	if (w <= 0 || h <= 0)
		return;
	img = RCreateImage((unsigned)w, (unsigned)h, 0);
	/* t runs from the minimum end of the slider (left, or top) to the maximum end */
	for (i = 0; i < n; i++) {
		RColor c;

		f(panel, index, (double)i / (double)WMAX(1, n - 1), &c);
		for (j = 0; j < m; j++)
			ROperatePixel(img, RClearOperation, vertical ? j : i, vertical ? i : j, &c);
	}
	pix = WMCreatePixmapFromRImage(WMWidgetScreen(s), img, 0);
	WMSetSliderImage(s, pix);
	WMReleasePixmap(pix);
	RReleaseImage(img);
}

static void rgbAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	*out = panel->color;
	out->alpha = 255;
	if (index == 0)
		out->red = (unsigned char)(t * 255);
	else if (index == 1)
		out->green = (unsigned char)(t * 255);
	else
		out->blue = (unsigned char)(t * 255);
}

static void cmykToRgb(double c, double m, double y, double k, RColor *out)
{
	out->red = (unsigned char)(255.0 * (1 - c) * (1 - k) + 0.5);
	out->green = (unsigned char)(255.0 * (1 - m) * (1 - k) + 0.5);
	out->blue = (unsigned char)(255.0 * (1 - y) * (1 - k) + 0.5);
	out->alpha = 255;
}

static void rgbToCmyk(const RColor *c, double v[4])
{
	double r = c->red / 255.0, g = c->green / 255.0, b = c->blue / 255.0;
	double k = 1 - WMAX(r, WMAX(g, b));

	v[3] = k;
	if (k >= 1.0) {
		v[0] = v[1] = v[2] = 0;
		return;
	}
	v[0] = (1 - r - k) / (1 - k);
	v[1] = (1 - g - k) / (1 - k);
	v[2] = (1 - b - k) / (1 - k);
}

static void cmykAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	double v[4];

	rgbToCmyk(&panel->color, v);
	v[index] = t;
	cmykToRgb(v[0], v[1], v[2], v[3], out);
}

static void hsbAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	RHSVColor hsv = panel->hsv;

	if (index == 0) {
		hsv.hue = (unsigned short)(t * 359);
		hsv.saturation = 255;
		hsv.value = 255;
	} else if (index == 1) {
		hsv.saturation = (unsigned char)(t * 255);
	} else {
		hsv.value = (unsigned char)(t * 255);
	}
	RHSVtoRGB(&hsv, out);
}

/* the wheel brightness slider: bright at the top (value 0), black at the bottom */
static void brightnessAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	RHSVColor hsv = panel->hsv;

	(void)index;
	hsv.value = (unsigned char)((1.0 - t) * 255 + 0.5);
	RHSVtoRGB(&hsv, out);
}

/* opacity: from the panel gray (transparent) to the opaque color */
static void alphaAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	(void)index;
	out->red = (unsigned char)(0xae + (panel->color.red - 0xae) * t);
	out->green = (unsigned char)(0xaa + (panel->color.green - 0xaa) * t);
	out->blue = (unsigned char)(0xae + (panel->color.blue - 0xae) * t);
	out->alpha = 255;
}

static void grayAt(WMColorPanel *panel, int index, double t, RColor *out)
{
	(void)panel;
	(void)index;
	out->red = out->green = out->blue = (unsigned char)(t * 255);
	out->alpha = 255;
}

/* ------------------------------------------------------------------ */
/* Synchronizing the controls                                         */
/* ------------------------------------------------------------------ */

static void setField(WMTextField *f, int value)
{
	char buf[16];

	snprintf(buf, sizeof(buf), "%d", value);
	WMSetTextFieldText(f, buf);
}

/* the gradients of the visible sliders; a mode catches up when it is selected */
static void updateGradients(WMColorPanel *panel)
{
	static ColorAt *const at[CPCount] = { rgbAt, cmykAt, hsbAt, grayAt };
	SliderSet set;
	int i;

	switch (panel->mode) {
	case WMRGBModeColorPanel:
		set = CPRgb;
		break;
	case WMCMYKModeColorPanel:
		set = CPCmyk;
		break;
	case WMHSBModeColorPanel:
		set = CPHsb;
		break;
	case WMGrayModeColorPanel:
		set = CPGray;
		break;
	default:
		set = CPCount;
		break;
	}
	for (i = 0; set != CPCount && i < panel->rows[set]; i++)
		setSliderGradient(panel, panel->sliders[set][i], i, at[set]);
	if (panel->mode == WMWheelModeColorPanel)
		setSliderGradient(panel, panel->wheelBrightnessSlider, 0, brightnessAt);
	setSliderGradient(panel, panel->alphaSlider, 0, alphaAt);
}

static void updateControls(WMColorPanel *panel)
{
	double cmyk[4];
	int gray, i;

	panel->updating = True;
	/* RGB */
	WMSetSliderValue(panel->sliders[CPRgb][0], panel->color.red);
	WMSetSliderValue(panel->sliders[CPRgb][1], panel->color.green);
	WMSetSliderValue(panel->sliders[CPRgb][2], panel->color.blue);
	for (i = 0; i < 3; i++) {
		setField(panel->fields[CPRgb][i], WMGetSliderValue(panel->sliders[CPRgb][i]));
	}
	/* CMYK, in percent */
	rgbToCmyk(&panel->color, cmyk);
	for (i = 0; i < 4; i++) {
		WMSetSliderValue(panel->sliders[CPCmyk][i], (int)(cmyk[i] * 100 + 0.5));
		setField(panel->fields[CPCmyk][i], (int)(cmyk[i] * 100 + 0.5));
	}
	/* HSB */
	WMSetSliderValue(panel->sliders[CPHsb][0], panel->hsv.hue);
	WMSetSliderValue(panel->sliders[CPHsb][1], panel->hsv.saturation * 100 / 255);
	WMSetSliderValue(panel->sliders[CPHsb][2], panel->hsv.value * 100 / 255);
	for (i = 0; i < 3; i++) {
		setField(panel->fields[CPHsb][i], WMGetSliderValue(panel->sliders[CPHsb][i]));
	}
	/* gray, in percent of brightness */
	gray = (panel->color.red * 30 + panel->color.green * 59 + panel->color.blue * 11) / 255;
	WMSetSliderValue(panel->sliders[CPGray][0], gray);
	setField(panel->fields[CPGray][0], gray);
	/* wheel */
	WMSetSliderValue(panel->wheelBrightnessSlider, 255 - panel->hsv.value);
	panel->wheelBrightness = panel->hsv.value;
	W_InvalidateView(panel->wheelView);
	/* opacity */
	WMSetSliderValue(panel->alphaSlider, panel->color.alpha);
	setField(panel->alphaField, panel->color.alpha);
	{
		char hex[16];

		snprintf(hex, sizeof(hex), "#%02X%02X%02X", panel->color.red, panel->color.green,
			 panel->color.blue);
		WMSetTextFieldText(panel->hexField, hex);
	}
	updateGradients(panel);
	panel->updating = False;
}

static void setColorInternal(WMColorPanel *panel, const RColor *c, const RHSVColor *hsv,
			     Bool notify)
{
	WMColor *color;

	panel->color = *c;
	if (hsv)
		panel->hsv = *hsv;
	else
		RRGBtoHSV(c, &panel->hsv);
	color = WMCreateColorWithRColor(WMWidgetScreen(panel->win), &panel->color);
	WMSetColorWellColor(panel->colorWell, color);
	WMReleaseColor(color);
	updateControls(panel);
	if (notify) {
		if (panel->action)
			panel->action(panel, panel->clientData);
		WMPostNotificationName(WMColorPanelColorChangedNotification, panel, NULL);
	}
}

/* ------------------------------------------------------------------ */
/* Control callbacks                                                  */
/* ------------------------------------------------------------------ */

static SliderSet setOfSlider(WMColorPanel *panel, WMWidget *w, int *index)
{
	int s, i;

	for (s = 0; s < CPCount; s++)
		for (i = 0; i < 4; i++)
			if (panel->sliders[s][i] == w || panel->fields[s][i] == w) {
				*index = i;
				return (SliderSet)s;
			}
	*index = -1;
	return CPCount;
}

static void applySliders(WMColorPanel *panel, SliderSet set)
{
	RColor c = panel->color;
	RHSVColor hsv;

	switch (set) {
	case CPRgb:
		c.red = (unsigned char)WMGetSliderValue(panel->sliders[CPRgb][0]);
		c.green = (unsigned char)WMGetSliderValue(panel->sliders[CPRgb][1]);
		c.blue = (unsigned char)WMGetSliderValue(panel->sliders[CPRgb][2]);
		setColorInternal(panel, &c, NULL, True);
		break;
	case CPCmyk:
		cmykToRgb(WMGetSliderValue(panel->sliders[CPCmyk][0]) / 100.0,
			  WMGetSliderValue(panel->sliders[CPCmyk][1]) / 100.0,
			  WMGetSliderValue(panel->sliders[CPCmyk][2]) / 100.0,
			  WMGetSliderValue(panel->sliders[CPCmyk][3]) / 100.0, &c);
		c.alpha = panel->color.alpha;
		setColorInternal(panel, &c, NULL, True);
		break;
	case CPHsb:
		hsv.hue = (unsigned short)WMGetSliderValue(panel->sliders[CPHsb][0]);
		hsv.saturation = (unsigned char)(WMGetSliderValue(panel->sliders[CPHsb][1]) * 255 / 100);
		hsv.value = (unsigned char)(WMGetSliderValue(panel->sliders[CPHsb][2]) * 255 / 100);
		RHSVtoRGB(&hsv, &c);
		c.alpha = panel->color.alpha;
		setColorInternal(panel, &c, &hsv, True);
		break;
	case CPGray:
		c.red = c.green = c.blue =
			(unsigned char)(WMGetSliderValue(panel->sliders[CPGray][0]) * 255 / 100);
		setColorInternal(panel, &c, NULL, True);
		break;
	default:
		break;
	}
}

static void sliderMoved(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	int index;
	SliderSet set = setOfSlider(panel, w, &index);

	if (panel->updating)
		return;
	applySliders(panel, set);
}

static void fieldChanged(void *observer, WMNotification *notif)
{
	WMColorPanel *panel = observer;
	WMTextField *f = WMGetNotificationObject(notif);
	int index;
	SliderSet set = setOfSlider(panel, f, &index);
	char *text;

	if (panel->updating)
		return;
	if ((intptr_t)WMGetNotificationClientData(notif) == WMIllegalTextMovement)
		return;
	if (f == panel->alphaField || f == panel->hexField) {
		RColor c = panel->color;

		text = WMGetTextFieldText(f);
		if (f == panel->alphaField) {
			c.alpha = (unsigned char)W_CLAMP(atoi(text), 0, 255);
			wfree(text);
			setColorInternal(panel, &c, &panel->hsv, True);
		} else if (RParseColor(text, &c)) {
			wfree(text);
			c.alpha = panel->color.alpha;
			setColorInternal(panel, &c, NULL, True);
		} else {
			wfree(text);
			WMBell(WMWidgetScreen(panel->win));
			updateControls(panel);	/* back to the current color */
		}
		return;
	}
	if (set == CPCount)
		return;
	text = WMGetTextFieldText(f);
	WMSetSliderValue(panel->sliders[set][index], atoi(text));
	wfree(text);
	applySliders(panel, set);
}

static void alphaMoved(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	RColor c = panel->color;

	if (panel->updating)
		return;
	c.alpha = (unsigned char)WMGetSliderValue(w);
	setColorInternal(panel, &c, &panel->hsv, True);
}

static void brightnessMoved(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	RHSVColor hsv = panel->hsv;
	RColor c;

	if (panel->updating)
		return;
	hsv.value = (unsigned char)(255 - WMGetSliderValue(w));
	panel->wheelBrightness = hsv.value;
	RHSVtoRGB(&hsv, &c);
	c.alpha = panel->color.alpha;
	setColorInternal(panel, &c, &hsv, True);
}

/* --- palette ------------------------------------------------------------ */

/* the palette at the size of its view: a loaded image scaled, else hues */
static void makePalette(WMColorPanel *panel)
{
	WMSize size = WMGetViewSize(panel->paletteView);
	int w = WMAX(1, (int)size.width), h = WMAX(1, (int)size.height), x, y;

	RReleaseImage(panel->paletteImage);
	if (panel->paletteSource) {
		panel->paletteImage = RSmoothScaleImage(panel->paletteSource, (unsigned)w, (unsigned)h);
		WMReleasePixmap(panel->palettePixmap);
		panel->palettePixmap = panel->paletteImage ?
			WMCreatePixmapFromRImage(WMWidgetScreen(panel->win), panel->paletteImage, 0) : NULL;
		return;
	}
	panel->paletteImage = RCreateImage((unsigned)w, (unsigned)h, 0);
	/* hue across, brightness down the upper half, saturation down the lower half */
	for (y = 0; y < h; y++) {
		unsigned char *px = panel->paletteImage->data + (size_t)y * w * 3;

		for (x = 0; x < w; x++, px += 3) {
			RHSVColor hsv;
			RColor c;

			hsv.hue = (unsigned short)(x * 359 / WMAX(1, w - 1));
			if (y < h / 2) {
				hsv.saturation = 255;
				hsv.value = (unsigned char)(80 + y * 175 / WMAX(1, h / 2));
			} else {
				hsv.value = 255;
				hsv.saturation = (unsigned char)(255 - (y - h / 2) * 255 / WMAX(1, h - h / 2));
			}
			RHSVtoRGB(&hsv, &c);
			px[0] = c.red;
			px[1] = c.green;
			px[2] = c.blue;
		}
	}
	WMReleasePixmap(panel->palettePixmap);
	panel->palettePixmap = WMCreatePixmapFromRImage(WMWidgetScreen(panel->win), panel->paletteImage, 0);
}

/* rendered when painted or picked from, at the size the view has then */
static void ensurePalette(WMColorPanel *panel)
{
	WMSize size = WMGetViewSize(panel->paletteView);
	RImage *img = panel->paletteImage;

	if (img == NULL || panel->palettePixmap == NULL ||
	    img->width != WMAX(1, (int)size.width) || img->height != WMAX(1, (int)size.height))
		makePalette(panel);
}

static void paintPalette(WMView *view, WMPainter *p, void *data)
{
	WMColorPanel *panel = data;

	ensurePalette(panel);
	if (panel->palettePixmap)
		WMPaintPixmap(p, panel->palettePixmap, 0, 0);
	W_PaintBezel(p, view, W_BezelCard, 0, 0, view->size.width, view->size.height, WRSunken);
}

static void paletteEvents(WMEvent *ev, void *data)
{
	WMColorPanel *panel = data;

	if ((ev->type == ButtonPress && ev->button == Button1) ||
	    (ev->type == MotionNotify && (ev->state & Button1Mask))) {
		RColor c;

		ensurePalette(panel);
		if (panel->paletteImage && RGetPixel(panel->paletteImage, ev->x, ev->y, &c)) {
			c.alpha = panel->color.alpha;
			setColorInternal(panel, &c, NULL, True);
		}
	}
}

static void loadPalette(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	WMOpenPanel *op = WMGetOpenPanel(WMWidgetScreen(panel->win));

	(void)w;
	if (WMRunModalFilePanelForDirectory(op, panel->win, NULL, NULL, NULL)) {
		char *path = WMGetFilePanelFileName(op);
		RImage *img = RLoadImage(path, 0);

		if (img) {
			RReleaseImage(panel->paletteSource);
			panel->paletteSource = img;
			makePalette(panel);
			W_InvalidateView(panel->paletteView);
		} else {
			char *msg = wstrprintf(_("Could not load %s: %s"), path, RMessageForError(RErrorCode));

			WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "image-load-error", _("Error"),
						    msg, _("OK"), NULL, NULL);
			wfree(msg);
		}
		wfree(path);
	}
}

/* --- color list ---------------------------------------------------------- */

static void paintColorItem(WMList *lPtr, int index, WMPainter *p, char *text, int state,
			   WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(lPtr);
	const RNamedColor *nc = &R_NamedColors[index];
	RColor c = { nc->red, nc->green, nc->blue, 255 };
	WMColor *swatch = WMCreateColorWithRColor(scr, &c);
	int x = rect->pos.x, y = rect->pos.y, h = (int)rect->size.height;

	WMPaintFillRect(p, (state & WLDSSelected) ? scr->selected : scr->gray, x, y, rect->size.width,
			rect->size.height);
	WMPaintFillRect(p, swatch, x + SWATCH_INSET, y + SWATCH_INSET, SWATCH_W, (unsigned)WMAX(1, h - 2 * SWATCH_INSET));
	WMPaintRect(p, scr->black, x + SWATCH_INSET, y + SWATCH_INSET, SWATCH_W, (unsigned)WMAX(1, h - 2 * SWATCH_INSET));
	WMPaintString(p, scr->normalFont, (state & WLDSSelected) ? scr->selectedText : scr->text, x + SWATCH_INSET + SWATCH_W + SWATCH_TEXT_GAP, y + (h - (int)WMFontHeight(scr->normalFont)) / 2,
		      text, -1);
	WMReleaseColor(swatch);
}

static void colorListClick(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	int row = WMGetListSelectedItemRow(w);

	if (row >= 0 && row < R_NamedColorCount) {
		RColor c = { R_NamedColors[row].red, R_NamedColors[row].green, R_NamedColors[row].blue,
			     panel->color.alpha };

		setColorInternal(panel, &c, NULL, True);
	}
}

/* --- magnifier ------------------------------------------------------------ */

static void pickEvents(WMEvent *ev, void *data)
{
	WMColorPanel *panel = data;
	WMScreen *scr = WMWidgetScreen(panel->win);
	RColor c;

	if (!panel->picking || ev->type != ButtonPress)
		return;
	panel->picking = False;
	WMSetButtonSelected(panel->magnifyButton, False);
	if (scr->backend->ops->grabScreenColor &&
	    scr->backend->ops->grabScreenColor(scr->backend, ev->x_root, ev->y_root, &c)) {
		c.alpha = panel->color.alpha;
		setColorInternal(panel, &c, NULL, True);
	}
}

static void magnifyClick(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	WMScreen *scr = WMWidgetScreen(panel->win);

	if (scr->backend->ops->grabScreenColor == NULL) {
		WMBell(scr);
		WMSetButtonSelected(w, False);
		return;
	}
	/* the next click picks; the pointer grab of the toolkit sends it here */
	panel->picking = WMGetButtonSelected(w) ? True : False;
}

/* the picking click may land on any of our surfaces */
static WMEventHook *previousHook = NULL;

static int pickHook(WMEvent *ev)
{
	WMScreen *scr = W_DefaultScreen();
	WMColorPanel *panel = scr ? scr->sharedColorPanel : NULL;

	if (panel && panel->picking && ev->type == ButtonPress && ev->window &&
	    ev->window != WMWidgetView(panel->win)) {
		ev->x_root = ev->window->pos.x + ev->x;
		ev->y_root = ev->window->pos.y + ev->y;
		pickEvents(ev, panel);
		return 1;
	}
	return previousHook ? previousHook(ev) : 0;
}

/* ------------------------------------------------------------------ */
/* Construction                                                       */
/* ------------------------------------------------------------------ */

static void selectMode(WMColorPanel *panel, WMColorPanelMode mode)
{
	int i;

	panel->mode = mode;
	for (i = 0; i < MODE_COUNT; i++) {
		if (i == (int)mode - 1) {
			WMMapWidget(panel->modeFrames[i]);
			WMSetButtonSelected(panel->modeButtons[i], True);
		} else {
			WMUnmapWidget(panel->modeFrames[i]);
		}
	}
	updateGradients(panel);
}

static void modeClick(WMWidget *w, void *data)
{
	WMColorPanel *panel = data;
	int i;

	for (i = 0; i < MODE_COUNT; i++)
		if (panel->modeButtons[i] == w)
			selectMode(panel, (WMColorPanelMode)(i + 1));
}

/* a row of a slider set: its name, then the slider taking the width and its value beside it */
static void makeSliderRow(WMColorPanel *panel, SliderSet set, int index, WMFrame *frame,
			  const char *label, int max)
{
	WMBox *rows = panel->setBoxes[set], *row;
	WMLabel *l;
	WMSlider *s;
	WMTextField *f;

	(void)frame;
	l = WMCreateLabel(rows);
	WMSetLabelText(l, label);
	WMAddBoxWidget(rows, l, False, True);
	row = WMCreateRowBox(rows);
	s = WMCreateSlider(row);
	WMSetSliderMaxValue(s, max);
	WMSetSliderKnobThickness(s, KNOB);
	WMSetSliderAction(s, sliderMoved, panel);
	WMSetWidgetPreferredSize(s, SLIDER_MIN_W, SLIDER_H);
	WMAddBoxWidget(row, s, True, False);
	f = WMCreateTextField(row);
	WMSetWidgetPreferredSize(f, FIELD_W, 0);
	WMAddNotificationObserver(fieldChanged, panel, WMTextDidEndEditingNotification, f);
	WMAddBoxWidget(row, f, False, False);
	WMAddBoxWidget(rows, row, False, True);
	if (index + 1 < 4)
		WMAddBoxSpace(rows, WMSmallSpacing, False);
	panel->labels[set][index] = l;
	panel->sliders[set][index] = s;
	panel->fields[set][index] = f;
	panel->rows[set] = index + 1;
}

/* the names of the sliders of each set, in English */
static const char *const sliderNames[CPCount][4] = {
	[CPRgb] = { N_("Red"), N_("Green"), N_("Blue") },
	[CPCmyk] = { N_("Cyan"), N_("Magenta"), N_("Yellow"), N_("Black") },
	[CPHsb] = { N_("Hue"), N_("Saturation"), N_("Brightness") },
	[CPGray] = { N_("Brightness") },
};
static const char *const modeNames[MODE_COUNT] = {
	N_("Gray scale"), N_("RGB"), N_("CMYK"), N_("Hue, saturation, brightness"),
	N_("Custom palette"), N_("Named colors"), N_("Color wheel")
};

static void measureModes(WMColorPanel *panel);
static void placeWheel(WMColorPanel *panel);

/* the texts of the panel in the language of the session: made, and when it changes */
static void setTexts(WMColorPanel *panel)
{
	int set, i;

	WMSetWindowTitle(panel->win, _("Colors"));
	for (i = 0; i < MODE_COUNT; i++)
		WMSetBalloonTextForView(_(modeNames[i]), WMWidgetView(panel->modeButtons[i]));
	WMSetBalloonTextForView(_("Pick a color from the screen"), WMWidgetView(panel->magnifyButton));
	WMSetLabelText(panel->hexLabel, _("Hex"));
	for (set = 0; set < CPCount; set++)
		for (i = 0; i < panel->rows[set]; i++)
			WMSetLabelText(panel->labels[set][i], _(sliderNames[set][i]));
	WMSetButtonText(panel->paletteLoadButton, _("Load Image..."));
	WMSetBalloonTextForView(_("Brightness"), WMWidgetView(panel->wheelBrightnessSlider));
	WMSetLabelText(panel->alphaLabel, _("Opacity"));
	measureModes(panel);	/* the window laid out at the flush; the wheel follows its area (wheelResized) */
}

static void languageChanged(void *self, WMNotification *n)
{
	(void)n;
	setTexts(self);
}

/* a mode's frame fills the mode area (one shows at a time); a slider set lays its rows in a column */
static WMFrame *modeFrame(WMColorPanel *panel, int set)
{
	WMFrame *f = WMCreateFrame(panel->modeArea);

	WMSetFrameRelief(f, WRFlat);
	WMSetViewExpandsToParent(WMWidgetView(f), 0, 0, 0, 0);
	if (set >= 0) {
		panel->setBoxes[set] = WMCreateColumnBox(f);
		WMSetBoxSpacing(panel->setBoxes[set], WMTightSpacing);
		WMSetViewExpandsToParent(WMWidgetView(panel->setBoxes[set]), 0, 0, 0, 0);
		WMMapWidget(panel->setBoxes[set]);
	}
	return f;
}

/*
 * The mode area as large as its largest mode needs (the CMYK rows, their
 * names in this language), so the window is never smaller than that.
 */
static void measureModes(WMColorPanel *panel)
{
	unsigned w = MODE_AREA_MIN, h = MODE_AREA_MIN;
	int set;

	for (set = 0; set < CPCount; set++) {
		WMSize need = WMGetWidgetPreferredSize(panel->setBoxes[set]);

		w = WMAX(w, need.width);
		h = WMAX(h, need.height);
	}
	WMSetWidgetPreferredSize(panel->modeArea, w, h);
}

/*
 * The wheel, the one thing drawn at a place of its own: a square as large
 * as the mode area allows, centered, its brightness slider beside it. Each
 * time the layout gives its box another size (wheelResized), whatever the
 * cause: a resize, another language, a larger font.
 */
static void placeWheel(WMColorPanel *panel)
{
	WMSize area = WMGetViewSize(WMWidgetView(panel->modeArea));
	int wheel = WMAX(WHEEL_MIN, WMIN((int)area.width - WHEEL_SLIDER_GAP - WHEEL_SLIDER_W,
					 (int)area.height - 2 * WHEEL_MARGIN));

	/* the box centers them; the wheel as large as that */
	WMSetWidgetPreferredSize(panel->wheelArea, (unsigned)wheel, (unsigned)wheel);
	WMSetWidgetPreferredSize(panel->wheelBrightnessSlider, WHEEL_SLIDER_W, (unsigned)wheel);
	WMRelayoutBox(panel->wheelBox);
	if (wheel != panel->wheelSize) {
		panel->wheelSize = wheel;
		staleWheel(panel);
	}
}

static void wheelResized(WMWidget *w, void *data)
{
	(void)w;
	placeWheel(data);
}

static void panelResized(void *self, WMNotification *notif)
{
	WMColorPanel *panel = self;

	(void)notif;
	updateControls(panel);	/* the slider gradients at their new sizes */
}


static void freeShared(void *data)
{
	WMFreeColorPanel(data);
}

static void closeAction(WMWidget *w, void *data)
{
	(void)w;
	WMCloseColorPanel(data);
}

WMColorPanel *WMGetColorPanel(WMScreen *scr)
{
	WMColorPanel *panel;
	WMPixmap *icons[MODE_COUNT];
	int i;
	WMFrame *f;
	WMBox *outer, *col, *row;
	RColor white = { 255, 255, 255, 255 };

	if (scr->sharedColorPanel)
		return scr->sharedColorPanel;
	panel = wmalloc(sizeof(WMColorPanel));
	scr->sharedColorPanel = panel;
	panel->win = WMCreateWindowWithStyle(scr, "colorPanel", WMTitledWindowMask |
					     WMClosableWindowMask | WMMiniaturizableWindowMask | WMResizableWindowMask);
	WMResizeWidget(panel->win, PWIDTH, PHEIGHT);
	panel->wheelSize = MODE_AREA_MIN;
	WMSetWindowTitle(panel->win, _("Colors"));
	WMSetWindowCloseAction(panel->win, closeAction, panel);
	panel->wheelBrightness = 255;

	/*
	 * A column of controls, as wide as the window up to MAX_COLUMN and
	 * centered in it: the modes, the color and the picker, its hex, the
	 * mode's own controls taking the height left, the opacity.
	 */
	outer = WMCreateRowBox(panel->win);
	WMSetBoxBorderWidth(outer, WMCompactSpacing);
	WMSetBoxSpacing(outer, 0);
	WMSetWindowLayout(panel->win, outer);
	WMAddBoxSpace(outer, 0, True);
	col = WMCreateColumnBox(outer);
	WMSetBoxSpacing(col, WMCompactSpacing);
	WMAddBoxSubview(outer, WMWidgetView(col), True, True, WMBoxNaturalSize, MAX_COLUMN, 0);
	WMMapWidget(col);
	WMAddBoxSpace(outer, 0, True);

	icons[0] = scr->grayIcon;
	icons[1] = scr->rgbIcon;
	icons[2] = scr->cmykIcon;
	icons[3] = scr->hsbIcon;
	icons[4] = scr->customPaletteIcon;
	icons[5] = scr->colorListIcon;
	icons[6] = scr->wheelIcon;
	row = WMCreateRowBox(col);
	WMSetBoxSpacing(row, MODE_GAP);
	for (i = 0; i < MODE_COUNT; i++) {
		WMButton *b = WMCreateButton(row, WBTOnOff);

		WMSetBalloonTextForView(_(modeNames[i]), WMWidgetView(b));
		WMSetButtonImagePosition(b, WIPImageOnly);
		WMSetButtonImage(b, icons[i]);
		WMSetButtonAction(b, modeClick, panel);
		if (i > 0)
			WMGroupButtons(panel->modeButtons[0], b);
		panel->modeButtons[i] = b;
	}
	/* from left to right as in WINGs, the wheel first; sharing the row up to 72 each, centered */
	{
		static const int order[MODE_COUNT] = { 6, 0, 1, 2, 3, 4, 5 };

		WMAddBoxSpace(row, 0, True);
		for (i = 0; i < MODE_COUNT; i++) {
			WMButton *b = panel->modeButtons[order[i]];

			WMSetWidgetPreferredSize(b, MODE_BUTTON, MODE_BUTTON);
			WMAddBoxSubview(row, WMWidgetView(b), True, True, WMBoxNaturalSize, MODE_BUTTON_MAX, 0);
			WMMapWidget(b);
		}
		WMAddBoxSpace(row, 0, True);
	}
	WMAddBoxWidget(col, row, False, True);

	row = WMCreateRowBox(col);
	panel->colorWell = WMCreateColorWell(row);
	WMSetColorWellBordered(panel->colorWell, False);
	WMSetWidgetPreferredSize(panel->colorWell, WELL_W, WELL_H);
	WMAddBoxWidget(row, panel->colorWell, True, True);
	panel->magnifyButton = WMCreateButton(row, WBTOnOff);
	WMSetButtonImagePosition(panel->magnifyButton, WIPImageOnly);
	WMSetButtonImage(panel->magnifyButton, scr->magnifyIcon);
	WMSetButtonAction(panel->magnifyButton, magnifyClick, panel);
	WMSetBalloonTextForView(_("Pick a color from the screen"), WMWidgetView(panel->magnifyButton));
	WMSetWidgetPreferredSize(panel->magnifyButton, MAGNIFY_W, WELL_H);
	WMAddBoxWidget(row, panel->magnifyButton, False, True);
	WMAddBoxWidget(col, row, False, True);

	/* the color as text: #RRGGBB, or any X11 color name */
	row = WMCreateRowBox(col);
	panel->hexLabel = WMCreateLabel(row);
	WMSetLabelText(panel->hexLabel, _("Hex"));
	WMAddBoxWidget(row, panel->hexLabel, False, False);
	panel->hexField = WMCreateTextField(row);
	WMSetWidgetPreferredSize(panel->hexField, (unsigned)WMLettersWidth(WMWidgetScreen(panel->win)->normalFont, HEX_LETTERS) + 2 * WMFieldPadding, 0);
	WMAddNotificationObserver(fieldChanged, panel, WMTextDidEndEditingNotification, panel->hexField);
	WMSetBalloonTextForView("#RRGGBB or a color name", WMWidgetView(panel->hexField));
	WMAddBoxWidget(row, panel->hexField, False, False);
	WMAddBoxWidget(col, row, False, True);

	panel->modeArea = WMCreateFrame(col);
	WMSetFrameRelief(panel->modeArea, WRFlat);

	/* gray */
	f = panel->modeFrames[WMGrayModeColorPanel - 1] = modeFrame(panel, CPGray);
	makeSliderRow(panel, CPGray, 0, f, _(sliderNames[CPGray][0]), 100);
	/* RGB */
	f = panel->modeFrames[WMRGBModeColorPanel - 1] = modeFrame(panel, CPRgb);
	makeSliderRow(panel, CPRgb, 0, f, _(sliderNames[CPRgb][0]), 255);
	makeSliderRow(panel, CPRgb, 1, f, _(sliderNames[CPRgb][1]), 255);
	makeSliderRow(panel, CPRgb, 2, f, _(sliderNames[CPRgb][2]), 255);
	/* CMYK */
	f = panel->modeFrames[WMCMYKModeColorPanel - 1] = modeFrame(panel, CPCmyk);
	makeSliderRow(panel, CPCmyk, 0, f, _(sliderNames[CPCmyk][0]), 100);
	makeSliderRow(panel, CPCmyk, 1, f, _(sliderNames[CPCmyk][1]), 100);
	makeSliderRow(panel, CPCmyk, 2, f, _(sliderNames[CPCmyk][2]), 100);
	makeSliderRow(panel, CPCmyk, 3, f, _(sliderNames[CPCmyk][3]), 100);
	/* HSB */
	f = panel->modeFrames[WMHSBModeColorPanel - 1] = modeFrame(panel, CPHsb);
	makeSliderRow(panel, CPHsb, 0, f, _(sliderNames[CPHsb][0]), 359);
	makeSliderRow(panel, CPHsb, 1, f, _(sliderNames[CPHsb][1]), 100);
	makeSliderRow(panel, CPHsb, 2, f, _(sliderNames[CPHsb][2]), 100);
	/* custom palette: the palette taking the room, the button under it */
	f = panel->modeFrames[WMCustomPaletteModeColorPanel - 1] = modeFrame(panel, -1);
	{
		WMBox *pal = WMCreateColumnBox(f);

		WMSetViewExpandsToParent(WMWidgetView(pal), 0, 0, 0, 0);
		WMMapWidget(pal);
		panel->paletteView = WMCreateView(WMWidgetView(pal), NULL);
		WMSetViewPaintProc(panel->paletteView, paintPalette, panel);
		WMCreateEventHandler(panel->paletteView, ButtonPressMask | ButtonMotionMask, paletteEvents, panel);
		WMMapView(panel->paletteView);
		WMAddBoxSubview(pal, panel->paletteView, True, True, PALETTE_MIN_H, 0, 0);
		panel->paletteLoadButton = WMCreateButton(pal, WBTMomentaryPush);
		WMSetButtonText(panel->paletteLoadButton, _("Load Image..."));
		WMSetButtonAction(panel->paletteLoadButton, loadPalette, panel);
		WMAddBoxWidget(pal, panel->paletteLoadButton, False, False);
	}
	/* color list */
	f = panel->modeFrames[WMColorListModeColorPanel - 1] = modeFrame(panel, -1);
	panel->colorList = WMCreateList(f);
	WMSetListUserDrawProc(panel->colorList, paintColorItem);
	WMSetListUserDrawItemHeight(panel->colorList, COLOR_ROW_H);
	for (i = 0; i < R_NamedColorCount; i++)
		WMAddListItem(panel->colorList, R_NamedColors[i].name);
	WMSetListAction(panel->colorList, colorListClick, panel);
	WMSetViewExpandsToParent(WMWidgetView(panel->colorList), 0, 0, 0, 0);
	/* wheel: placed by placeWheel */
	f = panel->modeFrames[WMWheelModeColorPanel - 1] = modeFrame(panel, -1);
	/* the wheel and its brightness slider in a row, centered both ways (placeWheel sizes them) */
	panel->wheelBox = WMCreateRowBox(f);
	WMSetBoxSpacing(panel->wheelBox, 0);
	WMSetViewExpandsToParent(WMWidgetView(panel->wheelBox), 0, 0, 0, 0);
	WMMapWidget(panel->wheelBox);
	WMSetWidgetResizeAction(panel->wheelBox, wheelResized, panel);
	WMAddBoxSpace(panel->wheelBox, 0, True);
	panel->wheelArea = WMCreateDrawingArea((WMWidget *)panel->wheelBox);
	panel->wheelView = WMWidgetView(panel->wheelArea);
	WMSetViewTransparent(panel->wheelView, True);
	WMSetViewPaintProc(panel->wheelView, paintWheel, panel);
	WMCreateEventHandler(panel->wheelView, ButtonPressMask | ButtonMotionMask, wheelEvents, panel);
	WMAddBoxWidget(panel->wheelBox, panel->wheelArea, False, False);
	WMAddBoxSpace(panel->wheelBox, WHEEL_SLIDER_GAP, False);
	panel->wheelBrightnessSlider = WMCreateSlider(panel->wheelBox);
	WMSetBalloonTextForView(_("Brightness"), WMWidgetView(panel->wheelBrightnessSlider));
	WMSetSliderMaxValue(panel->wheelBrightnessSlider, 255);
	WMSetSliderKnobThickness(panel->wheelBrightnessSlider, KNOB);
	WMSetSliderAction(panel->wheelBrightnessSlider, brightnessMoved, panel);
	WMAddBoxWidget(panel->wheelBox, panel->wheelBrightnessSlider, False, False);
	WMAddBoxSpace(panel->wheelBox, 0, True);

	for (i = 0; i < MODE_COUNT; i++)
		WMMapSubwidgets(panel->modeFrames[i]);
	measureModes(panel);
	WMAddBoxWidget(col, panel->modeArea, True, True);

	/* opacity */
	panel->alphaLabel = WMCreateLabel(col);
	WMSetLabelText(panel->alphaLabel, _("Opacity"));
	WMAddBoxWidget(col, panel->alphaLabel, False, True);
	row = WMCreateRowBox(col);
	panel->alphaSlider = WMCreateSlider(row);
	WMSetSliderMaxValue(panel->alphaSlider, 255);
	WMSetSliderKnobThickness(panel->alphaSlider, KNOB);
	WMSetSliderAction(panel->alphaSlider, alphaMoved, panel);
	WMSetWidgetPreferredSize(panel->alphaSlider, SLIDER_MIN_W, SLIDER_H);
	WMAddBoxWidget(row, panel->alphaSlider, True, False);
	panel->alphaField = WMCreateTextField(row);
	WMSetWidgetPreferredSize(panel->alphaField, FIELD_W, 0);
	WMAddNotificationObserver(fieldChanged, panel, WMTextDidEndEditingNotification, panel->alphaField);
	WMAddBoxWidget(row, panel->alphaField, False, False);
	WMAddBoxWidget(col, row, False, True);

	panel->wheelSize = 0;	/* rendered by the first placement, when the window is laid out */
	WMSetViewNotifySizeChanges(WMWidgetView(panel->win), True);
	WMAddNotificationObserver(panelResized, panel, WMViewSizeDidChangeNotification, WMWidgetView(panel->win));
	WMAddNotificationObserver(languageChanged, panel, WMLanguageDidChangeNotification, NULL);

	WMRealizeWidget(panel->win);
	WMMapSubwidgets(panel->win);
	selectMode(panel, WMWheelModeColorPanel);
	setColorInternal(panel, &white, NULL, False);
	WMCreateEventHandler(WMWidgetView(panel->win), ButtonPressMask, pickEvents, panel);
	previousHook = WMHookEventHandler(pickHook);
	W_AddScreenCleanup(scr, freeShared, panel);
	return panel;
}

void WMFreeColorPanel(WMColorPanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);

	if (scr->sharedColorPanel == panel)
		scr->sharedColorPanel = NULL;
	W_RemoveScreenCleanup(scr, panel);
	WMHookEventHandler(previousHook);
	previousHook = NULL;
	WMRemoveNotificationObserver(panel);
	WMUnmapWidget(panel->win);
	WMPostNotificationName(WMColorPanelDidCloseNotification, panel, NULL);
	WMDestroyWidget(panel->win);
	RReleaseImage(panel->wheelImage);
	WMReleasePixmap(panel->wheelPixmap);
	RReleaseImage(panel->paletteImage);
	RReleaseImage(panel->paletteSource);
	WMReleasePixmap(panel->palettePixmap);
	wfree(panel);
}

void WMShowColorPanel(WMColorPanel *panel)
{
	WMMapWidget(panel->win);
}

void WMCloseColorPanel(WMColorPanel *panel)
{
	WMUnmapWidget(panel->win);
	WMPostNotificationName(WMColorPanelDidCloseNotification, panel, NULL);
}

void WMSetColorPanelColor(WMColorPanel *panel, WMColor *color)
{
	RColor c = WMGetRColorFromColor(color);

	setColorInternal(panel, &c, NULL, False);
}

WMColor *WMGetColorPanelColor(WMColorPanel *panel)
{
	return WMGetColorWellColor(panel->colorWell);
}

void WMSetColorPanelPickerMode(WMColorPanel *panel, WMColorPanelMode mode)
{
	if (mode >= WMGrayModeColorPanel && mode <= WMWheelModeColorPanel)
		selectMode(panel, mode);
}

WMColorPanelMode WMGetColorPanelPickerMode(WMColorPanel *panel)
{
	return panel->mode;
}

void WMSetColorPanelAction(WMColorPanel *panel, WMAction2 *action, void *data)
{
	panel->action = action;
	panel->clientData = data;
}

WMWindow *WMGetColorPanelWindow(WMColorPanel *panel)
{
	return panel->win;
}
