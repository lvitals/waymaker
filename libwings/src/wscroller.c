/*
 * wscroller.c -- WMScroller: NeXT style scroll bar
 *
 * Geometry, hit testing and the "drag from where the knob was grabbed"
 * behaviour follow WINGs/wscroller.c.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

#define SCROLLER_WIDTH 20
#define BUTTON_SIZE (SCROLLER_WIDTH - 4)
#define MIN_CLASSIC_THICKNESS 14	/* the knob, its relief and the 6x6 dimple */
#define AUTOSCROLL_INITIAL_DELAY 200
#define AUTOSCROLL_DELAY 40
#define SLOT_INSET 2	/* the slot inside the black border and its relief */
#define BUTTONS_LEN (2 * (BUTTON_SIZE + SLOT_INSET))	/* both arrows together at one end */
#define ARROW_SIZE 9	/* the arrow drawn in a button */
#define MIN_THICKNESS 4	/* the thinnest a scroller gets */
#define MODERN_KNOB_IDLE 3.0	/* the round knob's radius, at rest */
#define MODERN_KNOB_ACTIVE 4.0	/* under the pointer or dragged */
#define LINE_RADIUS 1.5	/* the thin line an overlay shows over the content */
#define LINE_MARGIN 2	/* from the edge to it */
#define DEFAULT_LENGTH 100	/* along, until it is placed */

const char *WMScrollerDidScrollNotification = "WMScrollerDidScrollNotification";

typedef struct W_Scroller {
	W_Class widgetClass;
	W_View *view;

	float floatValue;
	float knobProportion;
	WMAction *action;
	void *clientData;
	int dragPoint;	/* pointer offset inside the knob */
	WMHandlerID timerID;
	int thickness;	/* width of a vertical scroller */
	/* overlay: drawn over the content, faded in whole under the pointer; a thin line
	 * at the knob's place as the pointer moves over the content or it scrolls */
	float fade, fadeTarget;
	float line, lineTarget;
	int fadeTime, hideDelay;	/* ms */
	WMHandlerID fadeTimer, hideTimer, lineTimer;
	/* WMSetScrollerColors; NULL: the WINGs grays */
	WMColor *troughColor, *troughDark, *knobColor, *knobLight, *knobDark;

	struct {
		WMScrollArrowPosition arrowsPosition;
		WMScrollerPart hitPart;
		unsigned int horizontal:1;
		unsigned int documentFullyVisible:1;
		unsigned int incrDown:1;
		unsigned int decrDown:1;
		unsigned int draggingKnob:1;
		unsigned int modernStyle:1;
		unsigned int overlay:1;
		unsigned int hover:1;
		unsigned int ownStyle:1;	/* WMSetScrollerStyle: the program's, not the system's */
	} flags;
} Scroller;

int W_GetScrollerWidth(void)
{
	return SCROLLER_WIDTH;
}

/* the modern style has no arrows, wherever the application put them */
static WMScrollArrowPosition arrows(Scroller *sPtr)
{
	return sPtr->flags.modernStyle || sPtr->flags.overlay ? WSANone : sPtr->flags.arrowsPosition;
}

static void fadeTo(Scroller *sPtr, float target);
static void scheduleHide(Scroller *sPtr);

static void stopOverlayTimers(Scroller *sPtr);
static int knobLength(Scroller *sPtr)
{
	int length = (sPtr->flags.horizontal ? (int)sPtr->view->size.width :
		      (int)sPtr->view->size.height) - 2 * SLOT_INSET, tmp;

	if (arrows(sPtr) != WSANone)
		length -= 2 * (BUTTON_SIZE + 1);
	tmp = (int)((float)length * sPtr->knobProportion + 0.5f);
	if (tmp < BUTTON_SIZE)
		tmp = BUTTON_SIZE;
	return tmp;
}

/*
 * The arrow is WINGs' 9x9 triangle drawn as a shape, smoothed at the scale
 * of the device: its base on whole pixels, its tip on the middle column.
 * WINGs' tones: black (the palette's mark on a theme), dark gray pushed in.
 */
static void paintArrowShape(WMScreen *scr, WMPainter *p, int x, int y, Bool horizontal, Bool incr,
			    Bool down)
{
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray);
	uint32_t color = W_ColorToPixel(themed ? scr->mark : (down ? scr->darkGray : scr->black));
	double xy[6], x0 = x, y0 = y, x1 = x + ARROW_SIZE, y1 = y + ARROW_SIZE, mid = ARROW_SIZE / 2.0;

	if (!horizontal) {
		xy[0] = x0 + mid; xy[1] = incr ? y1 : y0;
		xy[2] = x0; xy[3] = incr ? y0 : y1;
		xy[4] = x1; xy[5] = incr ? y0 : y1;
	} else {
		xy[0] = incr ? x1 : x0; xy[1] = y0 + mid;
		xy[2] = incr ? x0 : x1; xy[3] = y0;
		xy[4] = incr ? x0 : x1; xy[5] = y1;
	}
	W_PaintSmoothPolygon(p, xy, 3, color, color, y0, y1);
}

static void paintArrow(Scroller *sPtr, WMPainter *p, int part)
{
	WMView *view = sPtr->view;
	WMScreen *scr = view->screen;
	int ofs, down, inset = (BUTTON_SIZE - ARROW_SIZE) / 2;

	if (part == 0) {
		down = sPtr->flags.decrDown;
		if (arrows(sPtr) == WSAMaxEnd)
			ofs = (sPtr->flags.horizontal ? (int)view->size.width : (int)view->size.height) -
				2 * (BUTTON_SIZE + 1) - 1;
		else
			ofs = SLOT_INSET;
	} else {
		down = sPtr->flags.incrDown;
		if (arrows(sPtr) == WSAMaxEnd)
			ofs = (sPtr->flags.horizontal ? (int)view->size.width : (int)view->size.height) -
				BUTTON_SIZE + 1 - (SLOT_INSET + 1);
		else
			ofs = SLOT_INSET + BUTTON_SIZE + 1;
	}

	if (sPtr->flags.horizontal) {
		WMPaintFillRect(p, down ? scr->white : scr->gray, ofs + 1, SLOT_INSET + 1, BUTTON_SIZE - SLOT_INSET,
				BUTTON_SIZE - (SLOT_INSET + 1));
		WMPaintRelief(p, ofs, SLOT_INSET, BUTTON_SIZE, BUTTON_SIZE, WRRaised);
		paintArrowShape(scr, p, ofs + inset, SLOT_INSET + inset, True, part == 1, down);
	} else {
		WMPaintFillRect(p, down ? scr->white : scr->gray, SLOT_INSET + 1, ofs + 1, BUTTON_SIZE - (SLOT_INSET + 1),
				BUTTON_SIZE - SLOT_INSET);
		WMPaintRelief(p, SLOT_INSET, ofs, BUTTON_SIZE, BUTTON_SIZE, WRRaised);
		paintArrowShape(scr, p, SLOT_INSET + inset, ofs + inset, False, part == 1, down);
	}
}

static WMColor *mixColor(WMScreen *scr, WMColor *c, int toward, float amount);

/* a theme's palette: the face of buttons a shade apart from the window's */
static Bool themed(WMScreen *scr)
{
	return !WMIsColorEqualToColor(scr->control, scr->gray);
}

static uint32_t mixPixel(uint32_t a, uint32_t b, double t);

/* an opaque pixel seen through at alpha: premultiplied, as the painter blends it (its channels
 * left whole they overflow into the next one over a light background) */
static uint32_t translucentPixel(uint32_t px, unsigned alpha)
{
	unsigned r = ((px >> 16) & 0xff) * alpha / 255, g = ((px >> 8) & 0xff) * alpha / 255, b = (px & 0xff) * alpha / 255;

	return ((uint32_t)alpha << 24) | (r << 16) | (g << 8) | b;
}

enum { KNOB_NONE, KNOB_BEFORE, KNOB_AFTER };

typedef struct {
	uint32_t base;
	double thick, length;	/* across and along the scroller */
	Bool horizontal;
	int knob;	/* the side of the slot the knob is on */
} Trough;

/*
 * Sunken: a soft shadow from the edge the light comes over (left, or top
 * in a horizontal scroller), a faint light on the other one and the shade
 * the raised knob casts next to it.
 */
static uint32_t shadeTrough(double u, double v, void *data)
{
	const Trough *t = data;
	double across = t->horizontal ? v : u, along = t->horizontal ? u : v;
	double shadow = 0.26 * exp(-across / 1.6), light = 0.12 * exp(-(t->thick - across) / 1.2);
	uint32_t c;

	if (t->knob == KNOB_BEFORE)
		shadow += 0.26 * exp(-along / 2.0);
	else if (t->knob == KNOB_AFTER)
		shadow += 0.1 * exp(-(t->length - along) / 1.5);
	c = mixPixel(t->base, 0xff000000u, WMIN(shadow, 0.6));
	return light > 0.005 ? mixPixel(c, 0xffffffffu, light) : c;
}

static Bool isDarkPixel(uint32_t c)
{
	return (((c >> 16) & 0xff) * 299 + ((c >> 8) & 0xff) * 587 + (c & 0xff) * 114) / 1000 < 128;
}

/* the slot: WINGs' dark gray stipple as its even tone, sunken; or the trough color */
static void paintSlot(Scroller *sPtr, WMPainter *p, int x, int y, int w, int h, int knob)
{
	WMScreen *scr = sPtr->view->screen;
	uint32_t face, dots;
	Trough t;

	if (w <= 0 || h <= 0)
		return;
	if (themed(scr)) {
		RColor f = WMGetRColorFromColor(scr->control);
		Bool isDark = f.red * 299 + f.green * 587 + f.blue * 114 < 128 * 1000;

		face = W_ColorToPixel(scr->gray);
		dots = mixPixel(W_ColorToPixel(scr->control), 0xff000000u, isDark ? 0.45 : 0.4);
	} else if (sPtr->troughColor) {
		face = W_ColorToPixel(sPtr->troughColor);
		dots = W_ColorToPixel(sPtr->troughDark);
	} else {
		face = W_ColorToPixel(scr->gray);
		dots = W_ColorToPixel(scr->darkGray);
	}
	t.base = mixPixel(face, dots, 0.15);
	if (themed(scr) && sPtr->flags.overlay && !isDarkPixel(face) && !isDarkPixel(W_ColorToPixel(scr->knob)))
		/* a light theme: a trough well darker than the knob, as NeXT's */
		t.base = mixPixel(W_ColorToPixel(scr->knob), 0xff000000u, 0.5);
	else if (isDarkPixel(face))
		t.base = mixPixel(t.base, 0xffffffffu, 0.14);
	t.horizontal = sPtr->flags.horizontal;
	t.thick = t.horizontal ? h : w;
	t.length = t.horizontal ? w : h;
	t.knob = knob;
	W_PaintSmoothShader(p, x, y, w, h, shadeTrough, &t);
}

/* the knob: filled and raised, in the knob color and two shades of it */
static void paintKnob(Scroller *sPtr, WMPainter *p, int x, int y, int w, int h)
{
	WMScreen *scr = sPtr->view->screen;

	if (themed(scr) && sPtr->knobColor == NULL) {
		/* raised as WINGs', in the knob's gray of the theme and edges from it */
		WMColor *light = mixColor(scr, scr->knob, 255, 0.5f), *dark = mixColor(scr, scr->knob, 0, 0.35f);
		WMColor *shadow = mixColor(scr, scr->knob, 0, 0.7f);

		WMPaintFillRect(p, scr->knob, x, y, (unsigned)w, (unsigned)h);
		W_PaintReliefWithColors(p, x, y, (unsigned)w, (unsigned)h, WRRaised, shadow, dark, scr->knob, light);
		WMReleaseColor(light);
		WMReleaseColor(dark);
		WMReleaseColor(shadow);
	} else if (sPtr->knobColor) {
		WMPaintFillRect(p, sPtr->knobColor, x, y, (unsigned)w, (unsigned)h);
		W_PaintReliefWithColors(p, x, y, (unsigned)w, (unsigned)h, WRRaised, scr->black, sPtr->knobDark,
					sPtr->knobColor, sPtr->knobLight);
	} else {
		WMPaintFillRect(p, scr->gray, x, y, (unsigned)w, (unsigned)h);
		WMPaintRelief(p, x, y, (unsigned)w, (unsigned)h, WRRaised);
	}
}

static WMColor *mixColor(WMScreen *scr, WMColor *c, int toward, float amount)
{
	RColor rc = WMGetRColorFromColor(c);

	rc.red = (unsigned char)(rc.red + (toward - rc.red) * amount);
	rc.green = (unsigned char)(rc.green + (toward - rc.green) * amount);
	rc.blue = (unsigned char)(rc.blue + (toward - rc.blue) * amount);
	rc.alpha = 255;
	return WMCreateColorWithRColor(scr, &rc);
}

static void releaseColors(Scroller *sPtr)
{
	WMReleaseColor(sPtr->troughColor);
	WMReleaseColor(sPtr->troughDark);
	WMReleaseColor(sPtr->knobColor);
	WMReleaseColor(sPtr->knobLight);
	WMReleaseColor(sPtr->knobDark);
	sPtr->troughColor = sPtr->troughDark = sPtr->knobColor = sPtr->knobLight = sPtr->knobDark = NULL;
}

void WMSetScrollerColors(WMScroller *sPtr, WMColor *trough, WMColor *knob)
{
	WMScreen *scr = sPtr->view->screen;

	releaseColors(sPtr);
	sPtr->troughColor = WMRetainColor(trough);
	if (trough)
		sPtr->troughDark = mixColor(scr, trough, 0, 0.35f);
	if (knob) {
		sPtr->knobColor = WMRetainColor(knob);
		sPtr->knobLight = mixColor(scr, knob, 255, 0.4f);
		sPtr->knobDark = mixColor(scr, knob, 0, 0.4f);
	}
	W_InvalidateView(sPtr->view);
}

/* modern: a flat track and a round knob that darkens under the pointer, in the color of the selection while it is dragged */
static void paintMacScroller(Scroller *sPtr, WMPainter *p)
{
	WMView *view = sPtr->view;
	int w = (int)view->size.width, h = (int)view->size.height;
	int length = (sPtr->flags.horizontal ? w : h) - 2 * SLOT_INSET, knobL, knobP;
	Bool active = sPtr->flags.hover || sPtr->flags.draggingKnob;
	double r = active ? MODERN_KNOB_ACTIVE : MODERN_KNOB_IDLE, across;
	uint32_t knob = active ? 0xff7f7f7fu : 0xffc1c1c1u;
	uint32_t track = sPtr->troughColor ? W_ColorToPixel(sPtr->troughColor) : 0xfffafafau;
	uint32_t edge = 0xffe4e4e4u, hoverTrack = sPtr->troughColor ? track : translucentPixel(0xffdbdbdbu, 0xe0);
	/* a theme, light or dark, and no colors of the program's: the track in the window's color, the knob
	 * between it and the text, as the modern look draws them in either appearance */
	Bool themeColors = themed(view->screen) && sPtr->knobColor == NULL;

	if (themeColors) {
		uint32_t back = W_ColorToPixel(view->screen->gray), ink = W_ColorToPixel(view->screen->text);

		track = back;
		edge = mixPixel(back, ink, 0.12);
		knob = mixPixel(back, ink, active ? 0.6 : 0.35);
		hoverTrack = translucentPixel(mixPixel(back, ink, 0.06), 0xe0);
	} else if (sPtr->knobColor) {
		knob = W_ColorToPixel(active ? sPtr->knobLight : sPtr->knobColor);
	}
	/* held and dragged: in the color of the selection, as what is chosen */
	if (sPtr->flags.draggingKnob)
		knob = W_ColorToPixel(view->screen->selected);

	if (!sPtr->flags.overlay) {
		W_PaintSetRect(p, 0, 0, (unsigned)w, (unsigned)h, track);
		if (sPtr->troughColor && !themeColors)
			;	/* a flat track of that color */
		else if (sPtr->flags.horizontal)
			W_PaintSetRect(p, 0, 0, (unsigned)w, 1, edge);
		else
			W_PaintSetRect(p, 0, 0, 1, (unsigned)h, edge);
	} else if (active) {
		/* an overlay shows its track only under the pointer */
		W_PaintBlendRect(p, 0, 0, (unsigned)w, (unsigned)h, hoverTrack);
	}
	if (sPtr->flags.documentFullyVisible)
		return;
	knobL = knobLength(sPtr);
	knobP = (int)(sPtr->floatValue * (float)(length - knobL));
	if (sPtr->flags.horizontal) {
		across = h / 2.0;
		W_PaintCapsule(p, knob, SLOT_INSET + knobP + r, across, SLOT_INSET + knobP + knobL - r, across, r);
	} else {
		across = w / 2.0;
		W_PaintCapsule(p, knob, across, SLOT_INSET + knobP + r, across, SLOT_INSET + knobP + knobL - r, r);
	}
}

static uint32_t mixPixel(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	int shift;

	for (shift = 0; shift < 32; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

/* WINGs' tones; on a theme from the knob's gray, as its pictures */
void W_PaintDimple(WMScreen *scr, WMPainter *p, int x, int y)
{
	uint32_t tones[4];

	if (WMIsColorEqualToColor(scr->control, scr->gray)) {
		tones[0] = W_ColorToPixel(scr->white);
		tones[1] = W_ColorToPixel(scr->gray);
		tones[2] = W_ColorToPixel(scr->darkGray);
		tones[3] = W_ColorToPixel(scr->black);
	} else {
		uint32_t face = W_ColorToPixel(scr->knob);
		unsigned lum = (((face >> 16) & 0xff) * 299 + ((face >> 8) & 0xff) * 587 + (face & 0xff) * 114) / 1000;
		Bool dark = lum < 128;

		tones[0] = mixPixel(face, 0xffffffffu, dark ? 0.65 : 1.0);
		tones[1] = face;
		tones[2] = mixPixel(face, 0xff000000u, dark ? 0.45 : 0.4);
		tones[3] = mixPixel(face, 0xff000000u, 0.8);
	}
	W_PaintSunkenDisc(p, x + W_DIMPLE_SIZE / 2.0, y + W_DIMPLE_SIZE / 2.0, W_DIMPLE_SIZE / 2.0, tones);
}

static void paintScrollerBody(WMView *view, WMPainter *p, void *data)
{
	Scroller *sPtr = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height;
	int length = (sPtr->flags.horizontal ? w : h) - 2 * SLOT_INSET, ofs = SLOT_INSET;
	int knobP, knobL;
	WMSize ds = { W_DIMPLE_SIZE, W_DIMPLE_SIZE };

	if (sPtr->flags.modernStyle) {
		paintMacScroller(sPtr, p);
		return;
	}
	WMPaintRect(p, scr->black, 0, 0, (unsigned)w, (unsigned)h);

	if (sPtr->flags.documentFullyVisible) {
		paintSlot(sPtr, p, SLOT_INSET, SLOT_INSET, w - 2 * SLOT_INSET, h - 2 * SLOT_INSET, KNOB_NONE);
		return;
	}
	if (arrows(sPtr) == WSAMaxEnd) {
		length -= (BUTTON_SIZE + 1) * 2;
	} else if (arrows(sPtr) == WSAMinEnd) {
		ofs += (BUTTON_SIZE + 1) * 2;
		length -= (BUTTON_SIZE + 1) * 2;
	}
	knobL = knobLength(sPtr);
	knobP = (int)(sPtr->floatValue * (float)(length - knobL));

	if (sPtr->flags.horizontal) {
		if (knobP > 0)
			paintSlot(sPtr, p, ofs, SLOT_INSET, knobP, h - 2 * SLOT_INSET, KNOB_AFTER);
		paintKnob(sPtr, p, ofs + knobP, SLOT_INSET, knobL, h - 2 * SLOT_INSET);
		W_PaintDimple(scr, p, ofs + knobP + (knobL - (int)ds.width - 1) / 2,
			      (h - (int)ds.height - (h >= SCROLLER_WIDTH ? 1 : 0)) / 2);
		if (knobP + knobL < length)
			paintSlot(sPtr, p, ofs + knobP + knobL, SLOT_INSET, length - knobP - knobL, h - 2 * SLOT_INSET, KNOB_BEFORE);
	} else {
		if (knobP > 0)
			paintSlot(sPtr, p, SLOT_INSET, ofs, w - 2 * SLOT_INSET, knobP, KNOB_AFTER);
		paintKnob(sPtr, p, SLOT_INSET, ofs + knobP, w - 2 * SLOT_INSET, knobL);
		/* as WINGs at its 20 pixels; centered in thinner scrollers */
		W_PaintDimple(scr, p, (w - (int)ds.width - (w >= SCROLLER_WIDTH ? 1 : 0)) / 2,
			      ofs + knobP + (knobL - (int)ds.height - 1) / 2);
		if (knobP + knobL < length)
			paintSlot(sPtr, p, SLOT_INSET, ofs + knobP + knobL, w - 2 * SLOT_INSET, length - knobP - knobL, KNOB_BEFORE);
	}
	if (arrows(sPtr) != WSANone) {
		paintArrow(sPtr, p, 0);
		paintArrow(sPtr, p, 1);
	}
}

/* where the knob is, as a line at the edge, in a middle gray: seen on light and dark content */
static void paintLine(Scroller *sPtr, WMPainter *p)
{
	WMView *view = sPtr->view;
	WMScreen *scr = view->screen;
	Bool horizontal = sPtr->flags.horizontal;
	int w = (int)view->size.width, h = (int)view->size.height;
	int length = (horizontal ? w : h) - 2 * SLOT_INSET, knobL = knobLength(sPtr);
	double across = LINE_MARGIN + LINE_RADIUS, from, to;
	uint32_t color;

	if (sPtr->knobColor)
		color = W_ColorToPixel(sPtr->knobColor);
	else
		color = mixPixel(W_ColorToPixel(scr->nextWhite), W_ColorToPixel(scr->nextBlack), 0.5);
	/* by the edge of the parent it is placed at */
	if (horizontal ? 2 * view->pos.y + h >= (int)view->parent->size.height :
	    2 * view->pos.x + w >= (int)view->parent->size.width)
		across = (horizontal ? h : w) - across;
	from = SLOT_INSET + (int)(sPtr->floatValue * (float)(length - knobL)) + LINE_RADIUS;
	to = from + knobL - 2 * LINE_RADIUS;
	if (horizontal)
		W_PaintCapsule(p, color, from, across, to, across, LINE_RADIUS);
	else
		W_PaintCapsule(p, color, across, from, across, to, LINE_RADIUS);
}

static void paintScroller(WMView *view, WMPainter *p, void *data)
{
	Scroller *sPtr = data;
	float opacity;

	if (!sPtr->flags.overlay) {
		paintScrollerBody(view, p, data);
		return;
	}
	if (sPtr->flags.documentFullyVisible)
		return;	/* hidden: the content shows through */
	opacity = WMPainterGetOpacity(p);
	if (sPtr->line > 0 && sPtr->fade < 1) {
		WMPainterSetOpacity(p, opacity * sPtr->line * (1 - sPtr->fade));
		paintLine(sPtr, p);
		WMPainterSetOpacity(p, opacity);
	}
	if (sPtr->fade <= 0)
		return;
	WMPainterSetOpacity(p, opacity * sPtr->fade);
	paintScrollerBody(view, p, data);
	WMPainterSetOpacity(p, opacity);
}

/*
 *     p1  p2           p3           p4   p5   p6
 * |   |   |###########|             |#####|   |   |
 * | < | > |###########|      O      |#####| < | > |
 */
static WMScrollerPart locatePointInScroller(Scroller *sPtr, int x, int y, int alternate)
{
	int width = (int)sPtr->view->size.width, height = (int)sPtr->view->size.height;
	int c = sPtr->flags.horizontal ? x : y;
	int p1, p2, p3, p4, p5, p6, knobL, slotL;

	if (sPtr->flags.documentFullyVisible)
		return WSKnobSlot;

	if (arrows(sPtr) == WSAMinEnd) {
		p1 = SLOT_INSET + BUTTON_SIZE;
		p2 = BUTTONS_LEN;
		slotL = (sPtr->flags.horizontal ? width : height) - BUTTONS_LEN;
		p5 = sPtr->flags.horizontal ? width : height;
		p6 = p5;
	} else if (arrows(sPtr) == WSAMaxEnd) {
		slotL = (sPtr->flags.horizontal ? width : height) - BUTTONS_LEN;
		p6 = (sPtr->flags.horizontal ? width : height) - (SLOT_INSET + BUTTON_SIZE);
		p5 = p6 - (SLOT_INSET + BUTTON_SIZE);
		p1 = p2 = 0;
	} else {
		p1 = p2 = 0;
		slotL = p5 = p6 = sPtr->flags.horizontal ? width : height;
	}
	knobL = knobLength(sPtr);
	p3 = p2 + (int)((float)(slotL - knobL) * sPtr->floatValue);
	p4 = p3 + knobL;

	if (c <= p1)
		return alternate ? WSDecrementPage : WSDecrementLine;
	else if (c <= p2)
		return alternate ? WSIncrementPage : WSIncrementLine;
	else if (c <= p3)
		return WSDecrementPage;
	else if (c <= p4)
		return WSKnob;
	else if (c <= p5)
		return WSIncrementPage;
	else if (c <= p6)
		return alternate ? WSDecrementPage : WSDecrementLine;
	else
		return alternate ? WSIncrementPage : WSIncrementLine;
}

static float floatValueForPoint(Scroller *sPtr, int point)
{
	int slotOfs = SLOT_INSET, knobL;
	int slotLength = (sPtr->flags.horizontal ? (int)sPtr->view->size.width :
			  (int)sPtr->view->size.height) - 2 * SLOT_INSET;
	float position;

	if (arrows(sPtr) == WSAMaxEnd) {
		slotLength -= (BUTTON_SIZE + 1) * 2;
	} else if (arrows(sPtr) == WSAMinEnd) {
		slotOfs += (BUTTON_SIZE + 1) * 2;
		slotLength -= (BUTTON_SIZE + 1) * 2;
	}
	knobL = knobLength(sPtr);
	if (point < slotOfs)
		position = (float)slotOfs;
	else if (point > slotOfs + slotLength - knobL)
		position = (float)(slotOfs + slotLength - knobL);
	else
		position = (float)point;
	if (slotLength - knobL <= 0)
		return 0.0f;
	return (position - (float)slotOfs) / (float)(slotLength - knobL);
}

static void notifyAction(Scroller *sPtr)
{
	if (sPtr->action) {
		sPtr->action(sPtr, sPtr->clientData);
		WMPostNotificationName(WMScrollerDidScrollNotification, sPtr, NULL);
	}
}

static void autoScroll(void *data)
{
	Scroller *sPtr = data;

	notifyAction(sPtr);
	sPtr->timerID = WMAddTimerHandler(AUTOSCROLL_DELAY, autoScroll, sPtr);
}

static void handlePush(Scroller *sPtr, int x, int y, int alternate)
{
	WMScrollerPart part = locatePointInScroller(sPtr, x, y, alternate);
	int doAction = 0;

	sPtr->flags.hitPart = part;
	switch (part) {
	case WSIncrementLine:
		sPtr->flags.incrDown = 1;
		doAction = 1;
		break;
	case WSDecrementLine:
		sPtr->flags.decrDown = 1;
		doAction = 1;
		break;
	case WSIncrementPage:
	case WSDecrementPage:
		doAction = 1;
		break;
	case WSKnob: {
		int buttonsLen = arrows(sPtr) != WSANone ? 2 * (BUTTON_SIZE + 1) : 0;
		int length = (sPtr->flags.horizontal ? (int)sPtr->view->size.width :
			      (int)sPtr->view->size.height) - 2 * SLOT_INSET - buttonsLen;
		int knobP = (int)(sPtr->floatValue * (float)(length - knobLength(sPtr)));

		sPtr->flags.draggingKnob = 1;
		sPtr->dragPoint = sPtr->flags.horizontal ? x : y;
		if (arrows(sPtr) == WSAMinEnd)
			sPtr->dragPoint -= 2 + buttonsLen + knobP;
		else
			sPtr->dragPoint -= 2 + knobP;
		break;
	}
	default:
		break;
	}
	if (doAction)
		notifyAction(sPtr);
}

static void handleMotion(Scroller *sPtr, int x, int y)
{
	if (sPtr->flags.draggingKnob) {
		int point = (sPtr->flags.horizontal ? x : y) - sPtr->dragPoint;

		WMSetScrollerParameters(sPtr, floatValueForPoint(sPtr, point), sPtr->knobProportion);
		notifyAction(sPtr);
	} else {
		WMScrollerPart part = locatePointInScroller(sPtr, x, y, False);

		sPtr->flags.hitPart = part;
		if (part == WSIncrementLine && sPtr->flags.decrDown) {
			sPtr->flags.decrDown = 0;
			sPtr->flags.incrDown = 1;
		} else if (part == WSDecrementLine && sPtr->flags.incrDown) {
			sPtr->flags.incrDown = 0;
			sPtr->flags.decrDown = 1;
		} else if (part != WSIncrementLine && part != WSDecrementLine) {
			sPtr->flags.incrDown = 0;
			sPtr->flags.decrDown = 0;
		}
	}
}

static void stopTimer(Scroller *sPtr)
{
	if (sPtr->timerID) {
		WMDeleteTimerHandler(sPtr->timerID);
		sPtr->timerID = NULL;
	}
}

static void handleActionEvents(WMEvent *event, void *data)
{
	Scroller *sPtr = data;
	int id = sPtr->flags.incrDown, dd = sPtr->flags.decrDown;
	unsigned wheelDecrement, wheelIncrement;

	switch (event->type) {
	case EnterNotify:
		sPtr->flags.hover = 1;
		if (sPtr->flags.overlay) {
			/* the pointer at the edge brings it in */
			if (sPtr->hideTimer)
				WMDeleteTimerHandler(sPtr->hideTimer);
			sPtr->hideTimer = NULL;
			fadeTo(sPtr, 1);
		}
		if (sPtr->flags.modernStyle)
			W_InvalidateView(sPtr->view);
		break;

	case LeaveNotify:
		sPtr->flags.hover = 0;
		if (sPtr->flags.overlay && !sPtr->flags.draggingKnob)
			scheduleHide(sPtr);
		if (sPtr->flags.modernStyle)
			W_InvalidateView(sPtr->view);
		stopTimer(sPtr);
		sPtr->flags.incrDown = 0;
		sPtr->flags.decrDown = 0;
		break;

	case ButtonPress:
		if (sPtr->flags.documentFullyVisible)
			break;
		if (sPtr->flags.horizontal) {
			wheelDecrement = Button6;
			wheelIncrement = Button7;
			if (event->button == Button4 || event->button == Button5) {
				wheelDecrement = Button4;
				wheelIncrement = Button5;
			}
		} else {
			wheelDecrement = Button4;
			wheelIncrement = Button5;
		}
		if (event->button == wheelDecrement || event->button == wheelIncrement) {
			Bool dec = event->button == wheelDecrement;

			if (event->state & ControlMask)
				sPtr->flags.hitPart = dec ? WSDecrementPage : WSIncrementPage;
			else if (event->state & ShiftMask)
				sPtr->flags.hitPart = dec ? WSDecrementLine : WSIncrementLine;
			else
				sPtr->flags.hitPart = dec ? WSDecrementWheel : WSIncrementWheel;
			notifyAction(sPtr);
			WMFlashScroller(sPtr);
		} else if (event->button < Button4 || event->button > Button7) {	/* the wheel the other way: no press */
			handlePush(sPtr, event->x, event->y,
				   (event->state & Mod1Mask) || event->button == Button2);
			if (sPtr->flags.draggingKnob && sPtr->flags.modernStyle)
				W_InvalidateView(sPtr->view);	/* the knob in the selection's color */
			if (sPtr->flags.hitPart == WSIncrementLine || sPtr->flags.hitPart == WSDecrementLine)
				sPtr->timerID = WMAddTimerHandler(AUTOSCROLL_INITIAL_DELAY, autoScroll, sPtr);
		}
		break;

	case ButtonRelease:
		if (sPtr->flags.draggingKnob) {
			notifyAction(sPtr);
			if (sPtr->flags.modernStyle)
				W_InvalidateView(sPtr->view);	/* back to its own color */
		}
		stopTimer(sPtr);
		sPtr->flags.incrDown = 0;
		sPtr->flags.decrDown = 0;
		sPtr->flags.draggingKnob = 0;
		if (sPtr->flags.overlay && !sPtr->flags.hover)
			scheduleHide(sPtr);
		break;

	case MotionNotify:
		handleMotion(sPtr, event->x, event->y);
		if (sPtr->timerID && sPtr->flags.hitPart != WSIncrementLine &&
		    sPtr->flags.hitPart != WSDecrementLine)
			stopTimer(sPtr);
		break;
	}
	if (id != sPtr->flags.incrDown || dd != sPtr->flags.decrDown)
		W_InvalidateView(sPtr->view);
}

static void willResizeScroller(W_ViewDelegate *self, WMView *view, unsigned *width,
			       unsigned *height)
{
	Scroller *sPtr = view->self;

	(void)self;
	if (*width > *height) {
		sPtr->flags.horizontal = 1;
		*height = (unsigned)sPtr->thickness;
	} else {
		sPtr->flags.horizontal = 0;
		*width = (unsigned)sPtr->thickness;
	}
	view->flags.wheelUpDown = !sPtr->flags.horizontal;
}

static W_ViewDelegate scrollerDelegate = { NULL, NULL, NULL, NULL, willResizeScroller };

/* --- overlay scrollers -------------------------------------------------- */

#define FADE_FRAME 16	/* ms */

static float stepToward(float value, float target, float step)
{
	if (value < target)
		return value + step > target ? target : value + step;
	return value - step < target ? target : value - step;
}

static void fadeStep(void *data)
{
	Scroller *sPtr = data;
	float step = sPtr->fadeTime > 0 ? (float)FADE_FRAME / (float)sPtr->fadeTime : 1.0f;

	sPtr->fadeTimer = NULL;
	sPtr->fade = stepToward(sPtr->fade, sPtr->fadeTarget, step);
	sPtr->line = stepToward(sPtr->line, sPtr->lineTarget, step);
	W_InvalidateView(sPtr->view);
	if (sPtr->fade != sPtr->fadeTarget || sPtr->line != sPtr->lineTarget)
		sPtr->fadeTimer = WMAddTimerHandler(FADE_FRAME, fadeStep, sPtr);
}

static void fadeTo(Scroller *sPtr, float target)
{
	if (sPtr->flags.documentFullyVisible)
		target = 0;
	sPtr->fadeTarget = target;
	if (sPtr->fade == target || sPtr->fadeTimer)
		return;
	sPtr->fadeTimer = WMAddTimerHandler(FADE_FRAME, fadeStep, sPtr);
}

static void lineTo(Scroller *sPtr, float target)
{
	sPtr->lineTarget = target;
	if (sPtr->line != target && !sPtr->fadeTimer)
		sPtr->fadeTimer = WMAddTimerHandler(FADE_FRAME, fadeStep, sPtr);
}

static void hideLine(void *data)
{
	Scroller *sPtr = data;

	sPtr->lineTimer = NULL;
	lineTo(sPtr, 0);
}

/* the line, for a moment */
static void showLine(Scroller *sPtr)
{
	if (sPtr->lineTimer)
		WMDeleteTimerHandler(sPtr->lineTimer);
	sPtr->lineTimer = WMAddTimerHandler(sPtr->hideDelay, hideLine, sPtr);
	lineTo(sPtr, 1);
}

/* the pointer moves over view: the overlay scrollers placed on it show their lines;
 * False when it has none with something to scroll */
Bool W_ShowOverlayLines(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;
	Bool any = False;

	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (child->flags.overlayScroller && child->flags.mapped && !child->flags.dead) {
			Scroller *sPtr = child->self;

			if (!sPtr->flags.documentFullyVisible) {
				showLine(sPtr);
				any = True;
			}
		}
	}
	return any;
}

static void hideLater(void *data)
{
	Scroller *sPtr = data;

	sPtr->hideTimer = NULL;
	if (!sPtr->flags.hover && !sPtr->flags.draggingKnob)
		fadeTo(sPtr, 0);
}

static void scheduleHide(Scroller *sPtr)
{
	if (sPtr->hideTimer)
		WMDeleteTimerHandler(sPtr->hideTimer);
	sPtr->hideTimer = WMAddTimerHandler(sPtr->hideDelay, hideLater, sPtr);
}

static void stopOverlayTimers(Scroller *sPtr)
{
	if (sPtr->fadeTimer)
		WMDeleteTimerHandler(sPtr->fadeTimer);
	if (sPtr->hideTimer)
		WMDeleteTimerHandler(sPtr->hideTimer);
	if (sPtr->lineTimer)
		WMDeleteTimerHandler(sPtr->lineTimer);
	sPtr->fadeTimer = sPtr->hideTimer = sPtr->lineTimer = NULL;
}

void WMFlashScroller(WMScroller *sPtr)
{
	if (!sPtr->flags.overlay || sPtr->flags.documentFullyVisible)
		return;
	showLine(sPtr);
	/* already whole: it stays a while longer; only the pointer at the edge brings it in */
	if (sPtr->fadeTarget > 0 && !sPtr->flags.hover)
		scheduleHide(sPtr);
}

void WMSetScrollerOverlay(WMScroller *sPtr, Bool overlay)
{
	/* the same again: as it is (shown, fading, its line), not hidden anew */
	if ((overlay ? 1 : 0) == sPtr->flags.overlay)
		return;
	sPtr->flags.overlay = overlay ? 1 : 0;
	sPtr->view->flags.overlayScroller = sPtr->flags.overlay;
	stopOverlayTimers(sPtr);
	sPtr->fade = sPtr->fadeTarget = overlay ? 0 : 1;
	sPtr->line = sPtr->lineTarget = 0;
	/* an overlay shows what is under it while it fades */
	WMSetViewTransparent(sPtr->view, overlay);
	W_InvalidateView(sPtr->view);
}

Bool WMGetScrollerOverlay(WMScroller *sPtr)
{
	return sPtr->flags.overlay;
}

void WMSetScrollerFadeTimes(WMScroller *sPtr, int fadeMs, int hideDelayMs)
{
	sPtr->fadeTime = fadeMs < 0 ? 0 : fadeMs;
	sPtr->hideDelay = hideDelayMs < 0 ? 0 : hideDelayMs;
}

void WMSetScrollerThickness(WMScroller *sPtr, int pixels)
{
	/* the classic knob keeps its shape: its dimple needs 14 pixels */
	if (!sPtr->flags.modernStyle && pixels < MIN_CLASSIC_THICKNESS)
		pixels = MIN_CLASSIC_THICKNESS;
	if (pixels < MIN_THICKNESS)
		pixels = MIN_THICKNESS;
	sPtr->thickness = pixels;
	if (sPtr->flags.horizontal)
		W_ResizeView(sPtr->view, sPtr->view->size.width, (unsigned)pixels);
	else
		W_ResizeView(sPtr->view, (unsigned)pixels, sPtr->view->size.height);
}

static void handleEvents(WMEvent *event, void *data)
{
	Scroller *sPtr = data;

	if (event->type == DestroyNotify) {
		stopTimer(sPtr);
		stopOverlayTimers(sPtr);
		releaseColors(sPtr);
		wfree(sPtr);
	}
}

WMScroller *WMCreateScroller(WMWidget *parent)
{
	Scroller *sPtr = wmalloc(sizeof(Scroller));

	sPtr->widgetClass = WC_Scroller;
	sPtr->view = W_CreateView(W_VIEW(parent));
	sPtr->view->flags.handlesWheel = 1;
	sPtr->view->self = sPtr;
	sPtr->view->delegate = &scrollerDelegate;
	sPtr->flags.documentFullyVisible = 1;
	sPtr->flags.arrowsPosition = WSAMinEnd;
	sPtr->thickness = SCROLLER_WIDTH;
	sPtr->fade = sPtr->fadeTarget = 1;
	sPtr->fadeTime = WMScrollerFadeTime;
	sPtr->hideDelay = WMScrollerHideDelay;
	sPtr->flags.modernStyle = W_VIEW(parent)->screen->scrollerStyle == WSModernStyle;
	sPtr->knobProportion = 1.0f;
	sPtr->flags.hitPart = WSNoPart;
	WMSetViewPaintProc(sPtr->view, paintScroller, sPtr);
	WMCreateEventHandler(sPtr->view, StructureNotifyMask, handleEvents, sPtr);
	WMCreateEventHandler(sPtr->view, LeaveWindowMask | EnterWindowMask | ButtonReleaseMask |
			     ButtonPressMask | ButtonMotionMask, handleActionEvents, sPtr);
	W_ResizeView(sPtr->view, SCROLLER_WIDTH, DEFAULT_LENGTH);
	return sPtr;
}

void WMSetScrollerArrowsPosition(WMScroller *sPtr, WMScrollArrowPosition position)
{
	sPtr->flags.arrowsPosition = position;
	W_InvalidateView(sPtr->view);
}

void WMSetScrollerParameters(WMScroller *sPtr, float floatValue, float knobProportion)
{
	static const float minKnobProportion = 1.0f / 4096.0f;

	if (floatValue != floatValue)	/* NaN */
		floatValue = 0.0f;
	sPtr->floatValue = W_CLAMP(floatValue, 0.0f, 1.0f);
	if (knobProportion <= minKnobProportion) {
		sPtr->knobProportion = minKnobProportion;
		sPtr->flags.documentFullyVisible = 0;
	} else if (knobProportion >= 1.0f) {
		sPtr->knobProportion = 1.0f;
		sPtr->flags.documentFullyVisible = 1;
	} else {
		sPtr->knobProportion = knobProportion;
		sPtr->flags.documentFullyVisible = 0;
	}
	if (sPtr->flags.overlay && sPtr->flags.documentFullyVisible) {
		/* nothing to scroll: an overlay goes away at once */
		stopOverlayTimers(sPtr);
		sPtr->fade = sPtr->fadeTarget = 0;
		sPtr->line = sPtr->lineTarget = 0;
	}
	W_InvalidateView(sPtr->view);
}

float WMGetScrollerKnobProportion(WMScroller *sPtr)
{
	return sPtr->knobProportion;
}

float WMGetScrollerValue(WMScroller *sPtr)
{
	return sPtr->floatValue;
}

WMScrollerPart WMGetScrollerHitPart(WMScroller *sPtr)
{
	return sPtr->flags.hitPart;
}

void W_ScrollerSetPartHit(WMScroller *sPtr, WMScrollerPart part)
{
	sPtr->flags.hitPart = part;
}

void WMSetScrollerAction(WMScroller *sPtr, WMAction *action, void *clientData)
{
	sPtr->action = action;
	sPtr->clientData = clientData;
}

static void setStyle(Scroller *sPtr, WMScrollerStyle style)
{
	sPtr->flags.modernStyle = style == WSModernStyle;
	if (!sPtr->flags.modernStyle && sPtr->thickness < MIN_CLASSIC_THICKNESS)
		WMSetScrollerThickness(sPtr, MIN_CLASSIC_THICKNESS);
	W_InvalidateView(sPtr->view);
}

void WMSetScrollerStyle(WMScroller *sPtr, WMScrollerStyle style)
{
	sPtr->flags.ownStyle = 1;
	setStyle(sPtr, style);
}

/*
 * A widget's scroller as the system shows them (ScrollerVisibility): thin
 * over the content, faded in under the pointer (overlay), or in its own
 * column at the usual width.
 */
void W_SetScrollerShown(WMScroller *sPtr, Bool overlay, int thin)
{
	if (overlay) {
		WMColor *trough = WMCreateNamedColor(sPtr->view->screen, "#555555", True);

		if (!sPtr->flags.overlay)
			WMSetScrollerOverlay(sPtr, True);
		WMSetScrollerThickness(sPtr, thin);
		WMSetScrollerFadeTimes(sPtr, WMScrollerFadeTime, WMScrollerHideDelay);
		WMSetScrollerColors(sPtr, trough, NULL);
		WMReleaseColor(trough);
		W_RaiseView(sPtr->view);
	} else if (sPtr->flags.overlay) {
		WMSetScrollerOverlay(sPtr, False);
		WMSetScrollerThickness(sPtr, SCROLLER_WIDTH);
		WMSetScrollerColors(sPtr, NULL, NULL);
	}
}

void WMSetScrollerShownAsSystem(WMScroller *sPtr, Bool overlay)
{
	W_SetScrollerShown(sPtr, overlay, WMScrollerOverlayWidth);
}

/* the scrollers under view that follow the system's style, in the screen's now */
static void restyle(W_View *view, WMScrollerStyle style)
{
	W_View *child;
	WMArrayIterator iter;

	if (view->paintProc == paintScroller && view->paintData) {
		Scroller *sPtr = view->paintData;

		if (!sPtr->flags.ownStyle && (sPtr->flags.modernStyle != 0) != (style == WSModernStyle))
			setStyle(sPtr, style);
	}
	if (view->children)
		WM_ITERATE_ARRAY(view->children, child, iter) {
			restyle(child, style);
		}
}

void W_RestyleScrollers(WMScreen *scr)
{
	W_View *top;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		restyle(top, (WMScrollerStyle)scr->scrollerStyle);
	}
}

WMScrollerStyle WMGetScrollerStyle(WMScroller *sPtr)
{
	return sPtr->flags.modernStyle ? WSModernStyle : WSClassicStyle;
}

void WMSetDefaultScrollerStyle(WMScreen *scr, WMScrollerStyle style)
{
	scr->scrollerStyle = (int)style;
}

WMScrollerStyle WMGetDefaultScrollerStyle(WMScreen *scr)
{
	return (WMScrollerStyle)scr->scrollerStyle;
}

Bool WMDefaultScrollersOnLeft(WMScreen *scr)
{
	return scr->scrollersLeft;
}

Bool WMDefaultScrollersAlwaysShown(WMScreen *scr)
{
	return scr->scrollersAlways;
}
