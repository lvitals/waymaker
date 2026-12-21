/*
 * wprogressindicator.c -- WMProgressIndicator
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#define METER_INSET 2	/* the meter inside its sunken edge */
#define TICK_EVERY 5.0	/* a tick each so many percent */
#define TICK_LONG 6	/* every other one long */
#define TICK_SHORT 3
#define DEFAULT_WIDTH 276
#define DEFAULT_HEIGHT 16

#include <math.h>

typedef struct W_ProgressIndicator {
	W_Class widgetClass;
	W_View *view;
	int value, minValue, maxValue;
} ProgressIndicator;

/* the drawing of WINGs/wprogressindicator.c: stippled bar with tick marks */
static uint32_t mixPixel(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	int shift;

	t = t < 0 ? 0 : t > 1 ? 1 : t;
	for (shift = 0; shift < 32; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

typedef struct {
	uint32_t track, fill, fillTop, fillEdge, tickOnTrack, tickOnFill;
	double unit;	/* pixels per percent */
	int fillW, h;
} MeterInk;

/*
 * A sunken track, the part done filled solid (the accent of a theme, WINGs'
 * dark gray in the classic palette) and a tick every 5%, a long one every
 * 10%, in a tone that shows on what is under it.
 */
static uint32_t shadeMeter(double u, double v, void *data)
{
	const MeterInk *m = data;
	Bool filled = u < m->fillW;
	int k = (int)floor(u / (TICK_EVERY * m->unit) + 0.5), tx = (int)(k * TICK_EVERY * m->unit);
	uint32_t c;

	if (k > 0 && u >= tx && u < tx + 1 && v >= m->h - (k % 2 == 0 ? TICK_LONG : TICK_SHORT))
		return filled ? m->tickOnFill : m->tickOnTrack;
	if (filled) {
		if (u >= m->fillW - 1)
			return m->fillEdge;
		return mixPixel(m->fillTop, m->fill, v / WMAX(1, m->h - 1));
	}
	c = mixPixel(m->track, 0xff000000u, 0.22 * exp(-v / 1.6));
	return c;
}

static void paintProgressIndicator(WMView *view, WMPainter *p, void *data)
{
	ProgressIndicator *pPtr = data;
	WMScreen *scr = view->screen;
	int sw = (int)view->size.width, sh = (int)view->size.height, perc = 0;
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray);
	uint32_t face = W_ColorToPixel(scr->gray), text = W_ColorToPixel(scr->text);
	MeterInk m;

	if (pPtr->maxValue > pPtr->minValue)
		perc = (pPtr->value - pPtr->minValue) * 100 / (pPtr->maxValue - pPtr->minValue);
	perc = W_CLAMP(perc, 0, 100);
	m.unit = (double)(sw - 2 * METER_INSET) / 100.0;
	m.fillW = (int)(perc * m.unit + 0.5);
	m.h = sh - 2 * METER_INSET;
	if (themed) {
		m.track = mixPixel(face, text, 0.12);
		m.fill = W_ColorToPixel(scr->accent);
	} else {
		m.track = mixPixel(face, W_ColorToPixel(scr->darkGray), 0.2);
		m.fill = mixPixel(face, W_ColorToPixel(scr->darkGray), 0.85);
	}
	m.fillTop = mixPixel(m.fill, 0xffffffffu, 0.28);
	m.fillEdge = mixPixel(m.fill, 0xff000000u, 0.35);
	m.tickOnFill = mixPixel(m.fill, 0xffffffffu, 0.6);
	m.tickOnTrack = mixPixel(m.track, text, 0.5);
	if (scr->look.soft) {
		/* the soft look: a pill, the part done a pill of the accent inside it */
		double r = sh / 2.0, in = METER_INSET;
		uint32_t fill = W_ColorToPixel(scr->accent);

		W_PaintRoundRect(p, m.track, m.track, 0, 0, sw, sh, r);
		if (m.fillW > 0)
			W_PaintRoundRect(p, mixPixel(fill, 0xffffffffu, 0.2), fill, in, in, WMAX(m.fillW, m.h), m.h,
					 m.h / 2.0);
		W_PaintBezel(p, view, W_BezelTrack, 0, 0, (unsigned)sw, (unsigned)sh, WRSunken);
		return;
	}
	W_PaintSmoothShader(p, METER_INSET, METER_INSET, sw - 2 * METER_INSET, sh - 2 * METER_INSET, shadeMeter, &m);
	W_PaintBezel(p, view, W_BezelTrack, 0, 0, (unsigned)sw, (unsigned)sh, WRSunken);
}

static void handleEvents(WMEvent *event, void *data)
{
	if (event->type == DestroyNotify)
		wfree(data);
}

WMProgressIndicator *WMCreateProgressIndicator(WMWidget *parent)
{
	ProgressIndicator *pPtr = wmalloc(sizeof(ProgressIndicator));

	pPtr->widgetClass = WC_ProgressIndicator;
	pPtr->view = W_CreateView(W_VIEW(parent));
	pPtr->view->self = pPtr;
	pPtr->view->measure = &measureProcs;
	pPtr->maxValue = 100;
	WMSetViewPaintProc(pPtr->view, paintProgressIndicator, pPtr);
	WMCreateEventHandler(pPtr->view, StructureNotifyMask, handleEvents, pPtr);
	W_ResizeView(pPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	return pPtr;
}

static WMSize preferredSize(WMWidget *w)
{
	WMSize size;

	(void)w;
	size.width = WMProgressLength;
	size.height = WMProgressThickness;
	return size;
}

void WMSetProgressIndicatorMinValue(WMProgressIndicator *pPtr, int value)
{
	pPtr->minValue = value;
	if (pPtr->value < value)
		pPtr->value = value;
	W_InvalidateView(pPtr->view);
}

void WMSetProgressIndicatorMaxValue(WMProgressIndicator *pPtr, int value)
{
	pPtr->maxValue = value;
	if (pPtr->value > value)
		pPtr->value = value;
	W_InvalidateView(pPtr->view);
}

void WMSetProgressIndicatorValue(WMProgressIndicator *pPtr, int value)
{
	pPtr->value = W_CLAMP(value, pPtr->minValue, pPtr->maxValue);
	W_InvalidateView(pPtr->view);
}

int WMGetProgressIndicatorMinValue(WMProgressIndicator *pPtr)
{
	return pPtr->minValue;
}

int WMGetProgressIndicatorMaxValue(WMProgressIndicator *pPtr)
{
	return pPtr->maxValue;
}

int WMGetProgressIndicatorValue(WMProgressIndicator *pPtr)
{
	return pPtr->value;
}
