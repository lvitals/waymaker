/*
 * wslider.c -- WMSlider
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#define GRIP_MIN_KNOB 10	/* a knob this thick or more shows its grip lines */
#define KEY_STEPS 20	/* the arrow keys move a twentieth of the range */
#define DEFAULT_MAX 100
#define DEFAULT_KNOB 20
#define DEFAULT_LENGTH 100	/* until it is placed */
#define DEFAULT_THICKNESS 16
#define DETENT_HOLD 5	/* the pointer this near the detent, pixels: the knob stays on it */
#define DETENT_REACH 15	/* and caught up with the pointer this far from it */

#include <math.h>
#include <stdlib.h>

typedef struct W_Slider {
	W_Class widgetClass;
	W_View *view;

	int minValue, maxValue, value;
	int knobThickness;
	int tickMarks;	/* marks along the track; 0: none */
	int detent;	/* the value the knob holds at (flags.hasDetent) */
	WMAction *action;
	void *clientData;
	WMPixmap *backPixmap;
	struct {
		unsigned int continuous:1;
		unsigned int vertical:1;
		unsigned int dragging:1;
		unsigned int hasDetent:1;
		unsigned int ticksOnly:1;	/* the values of the marks only */
	} flags;
} Slider;

enum { KNOB_PART, DECR_PART, INCR_PART };

static int range(Slider *sPtr)
{
	return sPtr->maxValue > sPtr->minValue ? sPtr->maxValue - sPtr->minValue : 1;
}

/* the value of mark i */
static int tickValue(Slider *sPtr, int i)
{
	return sPtr->minValue + (int)lround((double)i * range(sPtr) / (sPtr->tickMarks - 1));
}

/* with the values of the marks only: the one of the mark nearest value */
static int snapToTick(Slider *sPtr, int value)
{
	if (!sPtr->flags.ticksOnly || sPtr->tickMarks < 2)
		return value;
	return tickValue(sPtr, (int)lround((double)(value - sPtr->minValue) * (sPtr->tickMarks - 1) / range(sPtr)));
}

/* the place of the knob's start for a value, pixels along the track (from its edge) */
static int knobPos(Slider *sPtr, int value)
{
	int len = sPtr->flags.vertical ? (int)sPtr->view->size.height : (int)sPtr->view->size.width;

	return (int)lround((double)(len - 2 - sPtr->knobThickness) * (value - sPtr->minValue) / range(sPtr));
}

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
	uint32_t top, bottom, light, dark, outline;
	double w, h;
	Bool vertical, grip;
} KnobInk;

/*
 * The knob as WINGs': raised, its grip a pair of grooves across the middle;
 * lit from the top, its edges on whole pixels.
 */
static uint32_t shadeKnob(double u, double v, void *data)
{
	const KnobInk *k = data;
	double along = k->vertical ? v : u, across = k->vertical ? u : v;
	double len = k->vertical ? k->h : k->w, thick = k->vertical ? k->w : k->h, mid = len / 2;

	if (u >= k->w - 1 || v >= k->h - 1)
		return k->outline;
	if (u < 1 || v < 1)
		return k->light;
	if (u >= k->w - 2 || v >= k->h - 2)
		return k->dark;
	if (k->grip && across >= 3 && across < thick - 4) {
		if ((along >= mid - 3 && along < mid - 2) || (along >= mid + 1 && along < mid + 2))
			return k->dark;
		if ((along >= mid - 2 && along < mid - 1) || (along >= mid + 2 && along < mid + 3))
			return k->light;
	}
	return mixPixel(k->top, k->bottom, (v - 1) / WMAX(1.0, k->h - 3));
}

static void paintKnob(Slider *sPtr, WMPainter *p, int x0, int y0)
{
	WMScreen *scr = sPtr->view->screen;
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray);
	uint32_t face = W_ColorToPixel(themed ? scr->knob : scr->gray);
	KnobInk k;

	if (sPtr->flags.vertical) {
		k.w = (int)sPtr->view->size.width - 2;
		k.h = sPtr->knobThickness;
	} else {
		k.w = sPtr->knobThickness;
		k.h = (int)sPtr->view->size.height - 2;
	}
	k.vertical = sPtr->flags.vertical;
	k.grip = sPtr->knobThickness >= GRIP_MIN_KNOB;
	k.top = mixPixel(face, 0xffffffffu, 0.35);
	k.bottom = mixPixel(face, 0xff000000u, 0.06);
	k.light = mixPixel(face, 0xffffffffu, 0.75);
	k.dark = mixPixel(face, 0xff000000u, 0.4);
	k.outline = mixPixel(face, 0xff000000u, 0.72);
	if (scr->look.soft) {
		/* a rounded knob, lit from above, its line a shade toward the text */
		double r = W_BezelRadius(scr, W_BezelKnob, (unsigned)k.w, (unsigned)k.h);

		W_PaintRoundRect(p, k.top, k.bottom, x0, y0, k.w, k.h, r);
		W_PaintRoundRectOutline(p, mixPixel(face, W_ColorToPixel(scr->text), 0.35), x0, y0, k.w, k.h, r, 1);
		return;
	}
	W_PaintSmoothShader(p, x0, y0, (int)k.w, (int)k.h, shadeKnob, &k);
}

typedef struct {
	uint32_t base;
} TrackInk;

/* sunken: shaded from the top and left edges */
static uint32_t shadeTrack(double u, double v, void *data)
{
	const TrackInk *t = data;

	return mixPixel(t->base, 0xff000000u, 0.3 * exp(-v / 1.8) + 0.15 * exp(-u / 1.6));
}

static void paintSlider(WMView *view, WMPainter *p, void *data)
{
	Slider *sPtr = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height, pos;

	if (sPtr->backPixmap) {
		WMPaintPixmap(p, sPtr->backPixmap, 1, 1);
	} else {
		TrackInk t;
		uint32_t face = W_ColorToPixel(scr->gray);

		/* a theme's edges are no gray: the face a shade toward the text shows on light and dark */
		t.base = WMIsColorEqualToColor(scr->control, scr->gray) ?
			mixPixel(face, W_ColorToPixel(scr->darkGray), 0.25) :
			mixPixel(face, W_ColorToPixel(scr->text), 0.12);
		W_PaintSmoothShader(p, 0, 0, w, h, shadeTrack, &t);
	}
	/* the soft look: the track a pill under the marks and the knob */
	if (scr->look.soft)
		W_PaintBezel(p, view, W_BezelTrack, 0, 0, (unsigned)w, (unsigned)h, WRSunken);

	if (sPtr->tickMarks >= 2) {
		/*
		 * A short line up from the bottom of the track (from the right, a
		 * vertical one), where the middle of the knob is at that value;
		 * a shade of the track, not a line across it.
		 */
		WMColor *ink = WMIsColorEqualToColor(scr->control, scr->gray) ? scr->darkGray : scr->text;
		int i, mark = WMAX(3, ((sPtr->flags.vertical ? w : h) - 2) / 3);

		for (i = 0; i < sPtr->tickMarks; i++) {
			int c = knobPos(sPtr, tickValue(sPtr, i)) + 1 + sPtr->knobThickness / 2;

			if (sPtr->flags.vertical)
				WMPaintFillRect(p, ink, w - 1 - mark, c, (unsigned)mark, 1);
			else
				WMPaintFillRect(p, ink, c, h - 1 - mark, 1, (unsigned)mark);
		}
	}
	if (sPtr->flags.hasDetent) {
		/* across the track but its edges, fainter than the tick marks */
		int c = knobPos(sPtr, sPtr->detent) + 1 + sPtr->knobThickness / 2;
		uint32_t ink = mixPixel(W_ColorToPixel(scr->gray), W_ColorToPixel(scr->text), 0.45);

		if (sPtr->flags.vertical)
			W_PaintRoundRect(p, ink, ink, 4, c, w - 8, 1, 0);
		else
			W_PaintRoundRect(p, ink, ink, c, 4, 1, h - 8, 0);
	}
	pos = knobPos(sPtr, sPtr->value) + 1;
	if (sPtr->flags.vertical)
		paintKnob(sPtr, p, 1, pos);
	else
		paintKnob(sPtr, p, pos, 1);
	if (!scr->look.soft)
		WMPaintRelief(p, 0, 0, (unsigned)w, (unsigned)h, WRSunken);
}

static int getSliderPart(Slider *sPtr, int x, int y)
{
	WMSize size = sPtr->view->size;
	int p, pos;

	(void)size;
	pos = knobPos(sPtr, sPtr->value);
	if (sPtr->flags.vertical) {
		p = y;
		if (p < pos)
			return INCR_PART;
		if (p > pos + sPtr->knobThickness)
			return DECR_PART;
	} else {
		p = x;
		if (p < pos)
			return DECR_PART;
		if (p > pos + sPtr->knobThickness)
			return INCR_PART;
	}
	return KNOB_PART;
}

/*
 * A light resistance at the detent: the knob stays on it while the pointer is
 * near, then goes faster than the pointer until it is under it again (it never
 * jumps: no value is skipped).
 */
static int holdAtDetent(Slider *sPtr, int at)
{
	int from, d;

	if (!sPtr->flags.hasDetent)
		return at;
	from = knobPos(sPtr, sPtr->detent);
	d = at - from;
	if (abs(d) <= DETENT_HOLD)
		return from;
	if (abs(d) >= DETENT_REACH)
		return at;
	return from + (d > 0 ? 1 : -1) * (abs(d) - DETENT_HOLD) * DETENT_REACH / (DETENT_REACH - DETENT_HOLD);
}

/*
 * The value under the pointer, the middle of the knob on it: the nearest
 * (rounded, not cut down: a value is reached as soon as the pointer is
 * nearer to it than to the one before, not only once past it).
 */
static int valueForMousePoint(Slider *sPtr, int x, int y)
{
	WMSize size = sPtr->view->size;
	int span, at;
	double f;

	if (sPtr->flags.vertical) {
		span = (int)size.height - 2 - sPtr->knobThickness;
		at = y - 1 - sPtr->knobThickness / 2;
	} else {
		span = (int)size.width - 2 - sPtr->knobThickness;
		at = x - 1 - sPtr->knobThickness / 2;
	}
	at = holdAtDetent(sPtr, at);
	if (sPtr->flags.hasDetent && at == knobPos(sPtr, sPtr->detent))
		return sPtr->detent;	/* itself, not the value a pixel rounds to */
	f = span > 0 ? (double)at * (sPtr->maxValue - sPtr->minValue) / span : 0;
	return W_CLAMP((int)lround(f) + sPtr->minValue, sPtr->minValue, sPtr->maxValue);
}

static void setValue(Slider *sPtr, int value, Bool notify)
{
	value = snapToTick(sPtr, W_CLAMP(value, sPtr->minValue, sPtr->maxValue));
	if (value == sPtr->value)
		return;
	sPtr->value = value;
	W_InvalidateView(sPtr->view);
	if (notify && sPtr->action)
		sPtr->action(sPtr, sPtr->clientData);
}

static void handleActionEvents(WMEvent *event, void *data)
{
	Slider *sPtr = data;
	/* mark to mark, with the values of the marks only */
	int step = sPtr->flags.ticksOnly && sPtr->tickMarks >= 2 ?
		WMAX(1, (int)lround((double)range(sPtr) / (sPtr->tickMarks - 1))) : WMAX(1, range(sPtr) / KEY_STEPS);

	switch (event->type) {
	case ButtonPress:
		if (event->button == Button4 || event->button == Button5) {
			int dir = event->button == Button4 ? 1 : -1;

			setValue(sPtr, sPtr->value + (sPtr->flags.vertical ? -dir : dir) * step, True);
			break;
		}
		if (event->button != Button1)
			break;
		if (getSliderPart(sPtr, event->x, event->y) == KNOB_PART) {
			sPtr->flags.dragging = 1;
		} else {
			/* jump to the pointer, as WINGs does */
			setValue(sPtr, valueForMousePoint(sPtr, event->x, event->y), True);
			sPtr->flags.dragging = 1;
		}
		break;
	case ButtonRelease:
		if (sPtr->flags.dragging && !sPtr->flags.continuous && sPtr->action)
			sPtr->action(sPtr, sPtr->clientData);
		sPtr->flags.dragging = 0;
		break;
	case MotionNotify:
		/* the button no longer held: its release went elsewhere */
		if (sPtr->flags.dragging && !(event->state & Button1Mask)) {
			sPtr->flags.dragging = 0;
			if (!sPtr->flags.continuous && sPtr->action)
				sPtr->action(sPtr, sPtr->clientData);
			break;
		}
		if (sPtr->flags.dragging)
			setValue(sPtr, valueForMousePoint(sPtr, event->x, event->y),
				 sPtr->flags.continuous);
		break;
	case KeyPress:
		switch (event->keysym) {
		case WK_Left:
		case WK_Down:
			setValue(sPtr, sPtr->value - step, True);
			break;
		case WK_Right:
		case WK_Up:
			setValue(sPtr, sPtr->value + step, True);
			break;
		case WK_Home:
			setValue(sPtr, sPtr->minValue, True);
			break;
		case WK_End:
			setValue(sPtr, sPtr->maxValue, True);
			break;
		default:
			WMRelayToNextResponder(sPtr->view, event);
			break;
		}
		break;
	}
}

static void willResize(W_ViewDelegate *self, WMView *view, unsigned *width, unsigned *height)
{
	Slider *sPtr = view->self;

	(void)self;
	sPtr->flags.vertical = *width < *height;
}

static W_ViewDelegate sliderDelegate = { NULL, NULL, NULL, NULL, willResize };

static void handleEvents(WMEvent *event, void *data)
{
	Slider *sPtr = data;

	if (event->type == DestroyNotify) {
		WMReleasePixmap(sPtr->backPixmap);
		wfree(sPtr);
	}
}

WMSlider *WMCreateSlider(WMWidget *parent)
{
	Slider *sPtr = wmalloc(sizeof(Slider));

	sPtr->widgetClass = WC_Slider;
	sPtr->view = W_CreateView(W_VIEW(parent));
	sPtr->view->self = sPtr;
	sPtr->view->measure = &measureProcs;
	sPtr->view->delegate = &sliderDelegate;
	sPtr->view->flags.acceptsFocus = 1;
	sPtr->minValue = 0;
	sPtr->maxValue = DEFAULT_MAX;
	sPtr->value = DEFAULT_MAX / 2;
	sPtr->knobThickness = DEFAULT_KNOB;
	sPtr->flags.continuous = 1;
	WMSetViewPaintProc(sPtr->view, paintSlider, sPtr);
	WMCreateEventHandler(sPtr->view, StructureNotifyMask, handleEvents, sPtr);
	WMCreateEventHandler(sPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask |
			     KeyPressMask, handleActionEvents, sPtr);
	W_ResizeView(sPtr->view, DEFAULT_LENGTH, DEFAULT_THICKNESS);
	return sPtr;
}

int WMGetSliderMinValue(WMSlider *sPtr)
{
	return sPtr->minValue;
}

int WMGetSliderMaxValue(WMSlider *sPtr)
{
	return sPtr->maxValue;
}

int WMGetSliderValue(WMSlider *sPtr)
{
	return sPtr->value;
}

void WMSetSliderMinValue(WMSlider *sPtr, int value)
{
	sPtr->minValue = value;
	if (sPtr->value < value)
		sPtr->value = value;
	W_InvalidateView(sPtr->view);
}

void WMSetSliderMaxValue(WMSlider *sPtr, int value)
{
	sPtr->maxValue = value;
	if (sPtr->value > value)
		sPtr->value = value;
	W_InvalidateView(sPtr->view);
}

void WMSetSliderRange(WMSlider *sPtr, int minValue, int maxValue)
{
	WMSetSliderMinValue(sPtr, minValue);
	WMSetSliderMaxValue(sPtr, maxValue);
}

void WMSetSliderValue(WMSlider *sPtr, int value)
{
	setValue(sPtr, value, False);
}

void WMSetSliderContinuous(WMSlider *sPtr, Bool flag)
{
	sPtr->flags.continuous = flag ? 1 : 0;
}

void WMSetSliderAction(WMSlider *sPtr, WMAction *action, void *data)
{
	sPtr->action = action;
	sPtr->clientData = data;
}

void WMSetSliderKnobThickness(WMSlider *sPtr, int thickness)
{
	sPtr->knobThickness = thickness > 0 ? thickness : 1;
	W_InvalidateView(sPtr->view);
}

void WMSetSliderNumberOfTickMarks(WMSlider *sPtr, int count)
{
	sPtr->tickMarks = count >= 2 ? count : 0;
	sPtr->value = snapToTick(sPtr, sPtr->value);
	W_InvalidateView(sPtr->view);
}

int WMGetSliderNumberOfTickMarks(WMSlider *sPtr)
{
	return sPtr->tickMarks;
}

void WMSetSliderAllowsTickMarkValuesOnly(WMSlider *sPtr, Bool flag)
{
	sPtr->flags.ticksOnly = flag ? 1 : 0;
	sPtr->value = snapToTick(sPtr, sPtr->value);
	W_InvalidateView(sPtr->view);
}

void WMSetSliderDetent(WMSlider *sPtr, int value)
{
	value = W_CLAMP(value, sPtr->minValue, sPtr->maxValue);
	if (sPtr->flags.hasDetent && sPtr->detent == value)
		return;
	sPtr->flags.hasDetent = 1;
	sPtr->detent = value;
	W_InvalidateView(sPtr->view);
}

void WMRemoveSliderDetent(WMSlider *sPtr)
{
	sPtr->flags.hasDetent = 0;
	W_InvalidateView(sPtr->view);
}

void WMSetSliderImage(WMSlider *sPtr, WMPixmap *pixmap)
{
	WMRetainPixmap(pixmap);
	WMReleasePixmap(sPtr->backPixmap);
	sPtr->backPixmap = pixmap;
	W_InvalidateView(sPtr->view);
}

static WMSize preferredSize(WMWidget *w)
{
	Slider *sPtr = (Slider *)w;
	WMSize size;

	size.width = sPtr->flags.vertical ? WMSliderThickness : WMSliderLength;
	size.height = sPtr->flags.vertical ? WMSliderLength : WMSliderThickness;
	return size;
}
