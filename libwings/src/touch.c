/*
 * touch.c -- the fingers of a touchscreen
 *
 * The backend gives TouchBegin, TouchUpdate, TouchEnd and TouchCancel for
 * a top level view (WMEvent.window, coordinates in surface units, as the
 * pointer's), one finger each (WMEvent.touchId). As Qt's touch events:
 *
 *   - a view that selected TouchMask (it or a parent of the view under the
 *     finger) gets the finger as it is, from its begin to its end;
 *   - else the toolkit does what fingers do (as GTK's defaults, and Qt's
 *     mouse events made from the touches with QScroller):
 *       . on what scrolls (a view with scrollBy: lists, texts, scroll
 *         views): the finger drags the content (the other way with
 *         TouchscreenNaturalScrolling NO), flung it goes on and slows
 *         down; a tap is a click; held still (LONG_PRESS) it is the left
 *         button pressed, to select or to drag;
 *       . on the rest (buttons, fields, sliders, scrollers, and what in a
 *         scrolling view follows a drag itself: ButtonMotionMask): the left
 *         button, pressed at once; held still, the right button instead
 *         (a context menu);
 *       . a second finger before the first pressed or dragged: the two
 *         scroll, the way TouchscreenNaturalScrolling (WMGLOBAL, YES: the
 *         content follows the fingers) says; what has no scrollBy gets the
 *         wheel's buttons.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <string.h>

#define MAX_FINGERS 10
#define SLOP 10.0	/* surface pixels a finger moves before it drags */
#define LONG_PRESS 500	/* ms held still */
#define WHEEL_STEP 10.0	/* pixels of two fingers that are one notch of the wheel */
#define VELOCITY_WINDOW 80	/* ms of motion the speed of a fling is taken from */
#define FLING_MIN 0.3	/* pixels per ms: slower, no fling */
#define FLING_STOP 0.02
#define FLING_DECAY 0.95	/* per frame */
#define FRAME_MS 16
#define NSAMPLES 32
#define OUTSIDE -100000	/* a release away from every view: the press does nothing */

typedef struct {
	Bool used;
	int id;
	W_View *top;	/* retained */
	W_View *raw;	/* retained: the view that takes it as it is (TouchMask) */
	Bool inGesture;	/* one of the fingers of the gesture */
	double x, y;	/* surface units, in top */
} Finger;

typedef enum {
	G_NONE,
	G_WAIT,	/* on what scrolls: a tap, a drag or a long press? */
	G_PAN,	/* dragging the content */
	G_LEFT,	/* the left button pressed */
	G_TWO,	/* two fingers scrolling */
	G_DONE	/* over, until every finger of it is up */
} GState;

static struct {
	Finger fingers[MAX_FINGERS];
	GState state;
	W_View *top;	/* retained: where the gesture is */
	W_View *scroll;	/* retained: what it scrolls (scrollBy), or NULL */
	double downX, downY;	/* the first finger, surface units */
	unsigned long downTime;
	Bool moved;	/* the left button: dragged past SLOP */
	WMHandlerID longTimer;
	double lastX, lastY;	/* the finger (or the middle of two) last time */
	double restX, restY;	/* what scrollBy did not take yet (under a pixel) */
	Bool natural;
	double wheel[2];	/* two fingers on what has no scrollBy */
	/* where the content was when (view units, the sum given to scrollBy), for the speed */
	struct {
		unsigned long t;
		double x, y;
	} samples[NSAMPLES];
	int nsamples;
	double posX, posY;
	/* the time of the events (the compositor's clock) against ours, for timers */
	unsigned long lastTime, lastLocal;
	/* flung */
	W_View *fling;	/* retained */
	double vx, vy, flingRestX, flingRestY;
	WMHandlerID flingTimer;
} T;

static void setRef(W_View **slot, W_View *v)
{
	if (v)
		W_RetainView(v);
	if (*slot)
		W_ReleaseView(*slot);
	*slot = v;
}

/* now, on the clock of the events */
static unsigned long eventNow(void)
{
	return T.lastTime + (W_CurrentTime() - T.lastLocal);
}

static W_View *viewAt(W_View *top, double x, double y)
{
	double z = W_ViewZoom(top);

	return W_ViewAtPoint(top, (int)floor(x / z), (int)floor(y / z));
}

/* the view that selected the fingers as they are, if one did */
static W_View *rawTarget(W_View *v)
{
	for (; v; v = v->parent) {
		if (W_HasEventHandlerFor(v, TouchBegin))
			return v;
		if (v->flags.topLevel)
			break;
	}
	return NULL;
}

static Bool followsDrags(W_View *v)
{
	W_EventHandler *h;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(v->eventHandlers, h, iter) {
		if (h->eventMask & ButtonMotionMask)
			return True;
	}
	return False;
}

/* what a finger drags the content of: the nearest that scrolls, unless what is under it follows drags */
static W_View *scrollTarget(W_View *v)
{
	for (; v; v = v->parent) {
		if (v->scrollBy && !v->flags.dead)
			return v;
		if (followsDrags(v) || v->flags.topLevel)
			break;
	}
	return NULL;
}

/* --- the pointer the fingers make ------------------------------------------------------- */

static void sendPointer(int type, unsigned button, double x, double y, unsigned state, unsigned long time)
{
	WMEvent ev;

	if (T.top == NULL || T.top->flags.dead)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = T.top;
	ev.time = time ? time : 1;
	ev.x = (int)floor(x);
	ev.y = (int)floor(y);
	ev.button = button;
	ev.state = state;
	WMHandleEvent(&ev);
}

static void click(unsigned button, double x, double y, unsigned long time)
{
	unsigned mask = button <= 5 ? Button1Mask << (button - 1) : 0;

	sendPointer(ButtonPress, button, x, y, 0, time);
	sendPointer(ButtonRelease, button, x, y, mask, time);
}

/* the left button taken away from what it pressed (it leaves it) and let go: it does nothing */
static void cancelLeft(unsigned long time)
{
	sendPointer(MotionNotify, 0, OUTSIDE, OUTSIDE, Button1Mask, time);
	sendPointer(ButtonRelease, Button1, OUTSIDE, OUTSIDE, Button1Mask, time);
}

/* --- scrolling ----------------------------------------------------------------------------- */

/* dx, dy view units, as scrollBy takes them; the fractions kept for the next time */
static Bool scrollView(W_View *v, double dx, double dy, double *restX, double *restY)
{
	double fx = dx + *restX, fy = dy + *restY;
	int ix = (int)fx, iy = (int)fy;

	*restX = fx - ix;
	*restY = fy - iy;
	if (ix == 0 && iy == 0)
		return True;
	return v->scrollBy(v, ix, iy);
}

static void sample(unsigned long t)
{
	if (T.nsamples == NSAMPLES) {
		memmove(T.samples, T.samples + 1, sizeof(T.samples[0]) * (NSAMPLES - 1));
		T.nsamples--;
	}
	T.samples[T.nsamples].t = t;
	T.samples[T.nsamples].x = T.posX;
	T.samples[T.nsamples].y = T.posY;
	T.nsamples++;
}

/* the content dragged by dx, dy surface pixels (the content goes as they say) */
static void dragContent(double dx, double dy, unsigned long time)
{
	double z = T.top ? W_ViewZoom(T.top) : 1.0;

	if (T.scroll == NULL || T.scroll->flags.dead)
		return;
	scrollView(T.scroll, -dx / z, -dy / z, &T.restX, &T.restY);
	T.posX -= dx / z;
	T.posY -= dy / z;
	sample(time);
}

/* two fingers on what has no scrollBy: the wheel's buttons, a notch each WHEEL_STEP */
static void wheelBy(double dx, double dy, unsigned long time)
{
	double d[2] = { dy, dx };
	int axis;

	for (axis = 0; axis < 2; axis++) {
		/* positive: down (Button5) or right (Button7), as the content going up or left */
		T.wheel[axis] += T.natural ? -d[axis] : d[axis];
		while (fabs(T.wheel[axis]) >= WHEEL_STEP) {
			Bool more = T.wheel[axis] > 0;
			unsigned b = axis == 0 ? (more ? Button5 : Button4) : (more ? 7 : 6);

			click(b, T.lastX, T.lastY, time);
			T.wheel[axis] += more ? -WHEEL_STEP : WHEEL_STEP;
		}
	}
}

static void stopFling(void)
{
	if (T.flingTimer)
		WMDeleteTimerHandler(T.flingTimer);
	T.flingTimer = NULL;
	setRef(&T.fling, NULL);
}

static void flingStep(void *data)
{
	(void)data;
	if (T.fling == NULL || T.fling->flags.dead ||
	    !scrollView(T.fling, T.vx * FRAME_MS, T.vy * FRAME_MS, &T.flingRestX, &T.flingRestY)) {
		stopFling();	/* at the end */
		return;
	}
	T.vx *= FLING_DECAY;
	T.vy *= FLING_DECAY;
	if (fabs(T.vx) < FLING_STOP && fabs(T.vy) < FLING_STOP)
		stopFling();
}

/* let go while dragging: as fast as the last VELOCITY_WINDOW ms, it goes on and slows down */
static void maybeFling(unsigned long time)
{
	int i = T.nsamples - 1, first = i;
	double dt;

	if (T.scroll == NULL || T.scroll->flags.dead || T.nsamples < 2)
		return;
	while (first > 0 && time - T.samples[first - 1].t <= VELOCITY_WINDOW)
		first--;
	dt = (double)(T.samples[i].t - T.samples[first].t);
	if (first == i || dt <= 0 || time - T.samples[i].t > VELOCITY_WINDOW)
		return;	/* it stopped before it was let go */
	T.vx = (T.samples[i].x - T.samples[first].x) / dt;
	T.vy = (T.samples[i].y - T.samples[first].y) / dt;
	if (hypot(T.vx, T.vy) < FLING_MIN)
		return;
	stopFling();
	setRef(&T.fling, T.scroll);
	T.flingRestX = T.flingRestY = 0;
	T.flingTimer = WMAddPersistentTimerHandler(FRAME_MS, flingStep, NULL);
}

/*
 * TouchscreenNaturalScrolling, as WPrefs left it in WMGLOBAL (YES when not
 * there): the content follows the fingers (one dragging, two scrolling), or
 * goes the other way, as a wheel turned the way they go. The compositor
 * reads it too, for its own dock and menus and the programs without touch.
 */
Bool WMTouchscreenNaturalScrolling(void)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (ud == NULL)
		return True;
	W_ReloadGlobalDefaults(ud);
	if (WMGetUDObjectForKey(ud, "TouchscreenNaturalScrolling") == NULL)
		return True;
	return WMGetUDBoolForKey(ud, "TouchscreenNaturalScrolling");
}

/* --- the gesture --------------------------------------------------------------------------- */

static void stopLongTimer(void)
{
	if (T.longTimer)
		WMDeleteTimerHandler(T.longTimer);
	T.longTimer = NULL;
}

static Finger *primaryFinger(void)
{
	int i;

	for (i = 0; i < MAX_FINGERS; i++)
		if (T.fingers[i].used && T.fingers[i].inGesture)
			return &T.fingers[i];
	return NULL;
}

/* held still */
static void longPress(void *data)
{
	Finger *f = primaryFinger();
	unsigned long now = eventNow();

	(void)data;
	T.longTimer = NULL;
	if (f == NULL)
		return;
	if (T.state == G_WAIT) {
		/* on what scrolls: the left button, to select or to drag */
		T.state = G_LEFT;
		T.moved = True;	/* no right button after this */
		sendPointer(ButtonPress, Button1, f->x, f->y, 0, now);
	} else if (T.state == G_LEFT && !T.moved) {
		/* elsewhere: the right button instead of the left (a context menu) */
		cancelLeft(now);
		click(Button3, f->x, f->y, now);
		T.state = G_DONE;
	}
}

static void endGesture(void)
{
	int i;

	stopLongTimer();
	for (i = 0; i < MAX_FINGERS; i++)
		T.fingers[i].inGesture = False;
	T.state = G_NONE;
	T.nsamples = 0;
	setRef(&T.scroll, NULL);
	setRef(&T.top, NULL);
}

static void startGesture(Finger *f, unsigned long time)
{
	W_View *target = viewAt(f->top, f->x, f->y);

	stopFling();	/* a finger stops what was flung */
	f->inGesture = True;
	setRef(&T.top, f->top);
	setRef(&T.scroll, scrollTarget(target));
	T.natural = WMTouchscreenNaturalScrolling();
	T.downX = T.lastX = f->x;
	T.downY = T.lastY = f->y;
	T.downTime = time;
	T.moved = False;
	T.restX = T.restY = 0;
	T.posX = T.posY = 0;
	T.nsamples = 0;
	sample(time);
	if (T.scroll) {
		T.state = G_WAIT;
	} else {
		T.state = G_LEFT;
		sendPointer(ButtonPress, Button1, f->x, f->y, 0, time);
	}
	T.longTimer = WMAddTimerHandler(LONG_PRESS, longPress, NULL);
}

static void middle(double *x, double *y)
{
	int i, n = 0;

	*x = *y = 0;
	for (i = 0; i < MAX_FINGERS; i++)
		if (T.fingers[i].used && T.fingers[i].inGesture) {
			*x += T.fingers[i].x;
			*y += T.fingers[i].y;
			n++;
		}
	if (n) {
		*x /= n;
		*y /= n;
	}
}

/* a second finger: the two scroll (the first has not pressed nor dragged anything of its own) */
static Bool startTwo(Finger *f, unsigned long time)
{
	if (f->top != T.top)
		return False;
	if (!(T.state == G_WAIT || T.state == G_PAN || (T.state == G_LEFT && !T.moved)))
		return False;
	stopLongTimer();
	if (T.state == G_LEFT)
		cancelLeft(time);
	f->inGesture = True;
	T.state = G_TWO;
	T.natural = WMTouchscreenNaturalScrolling();
	T.wheel[0] = T.wheel[1] = 0;
	middle(&T.lastX, &T.lastY);
	if (T.scroll == NULL)
		setRef(&T.scroll, scrollTarget(viewAt(T.top, T.lastX, T.lastY)));
	T.nsamples = 0;
	sample(time);
	return True;
}

static void moved(Finger *f, unsigned long time)
{
	double mx, my;

	switch (T.state) {
	case G_WAIT:
	case G_PAN:
		if (T.state == G_WAIT) {
			if (hypot(f->x - T.downX, f->y - T.downY) < SLOP)
				break;
			stopLongTimer();
			T.state = G_PAN;	/* from where it went down: the content under the finger */
		}
		{
			/* natural: the content follows the finger; else the other way, as a wheel */
			double s = T.natural ? 1.0 : -1.0;

			dragContent(s * (f->x - T.lastX), s * (f->y - T.lastY), time);
		}
		T.lastX = f->x;
		T.lastY = f->y;
		break;
	case G_LEFT:
		if (hypot(f->x - T.downX, f->y - T.downY) >= SLOP)
			T.moved = True;
		sendPointer(MotionNotify, 0, f->x, f->y, Button1Mask, time);
		break;
	case G_TWO:
		middle(&mx, &my);
		if (T.scroll && !T.scroll->flags.dead) {
			/* natural: the content follows the fingers; else the other way, as a wheel */
			double s = T.natural ? 1.0 : -1.0;

			dragContent(s * (mx - T.lastX), s * (my - T.lastY), time);
		} else {
			wheelBy(mx - T.lastX, my - T.lastY, time);
		}
		T.lastX = mx;
		T.lastY = my;
		break;
	default:
		break;
	}
}

static void lifted(Finger *f, unsigned long time)
{
	switch (T.state) {
	case G_WAIT:
		/* a tap: a click where it went down */
		stopLongTimer();
		click(Button1, T.downX, T.downY, T.downTime);
		break;
	case G_PAN:
	case G_TWO:
		maybeFling(time);
		break;
	case G_LEFT:
		sendPointer(ButtonRelease, Button1, f->x, f->y, Button1Mask, time);
		break;
	default:
		break;
	}
	f->inGesture = False;
	if (T.state == G_TWO || T.state == G_DONE) {
		/* the other finger of two scrolls nothing more: it waits to go up */
		if (primaryFinger() != NULL) {
			stopLongTimer();
			T.state = G_DONE;
			return;
		}
	}
	endGesture();
}

/* the compositor took the fingers back: nothing they did stays pressed */
static void cancelled(unsigned long time)
{
	if (T.state == G_LEFT)
		cancelLeft(time);
	endGesture();
}

/* --- the fingers as they are ----------------------------------------------------------------- */

static void deliverRaw(Finger *f, int type, unsigned long time)
{
	WMPoint pos;
	double z;
	WMEvent ev;

	if (f->raw == NULL || f->raw->flags.dead || f->top->flags.dead)
		return;
	pos = W_ViewPositionInTopLevel(f->raw);
	z = W_ViewZoom(f->top);
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = f->top;
	ev.view = f->raw;
	ev.time = time;
	ev.touchId = f->id;
	ev.x_root = f->top->pos.x + (int)f->x;
	ev.y_root = f->top->pos.y + (int)f->y;
	ev.x = (int)floor(f->x / z) - pos.x;
	ev.y = (int)floor(f->y / z) - pos.y;
	W_CallEventHandlers(f->raw, &ev);
}

static Finger *fingerOf(int id)
{
	int i;

	for (i = 0; i < MAX_FINGERS; i++)
		if (T.fingers[i].used && T.fingers[i].id == id)
			return &T.fingers[i];
	return NULL;
}

static void release(Finger *f)
{
	setRef(&f->raw, NULL);
	setRef(&f->top, NULL);
	memset(f, 0, sizeof(*f));
}

void W_HandleTouch(WMScreen *scr, WMEvent *event)
{
	W_View *top = event->window;
	Finger *f = fingerOf(event->touchId);
	int i;

	(void)scr;
	T.lastTime = event->time;
	T.lastLocal = W_CurrentTime();

	if (event->type == TouchCancel) {
		/* every finger: the compositor cancels them all */
		for (i = 0; i < MAX_FINGERS; i++)
			if (T.fingers[i].used) {
				if (T.fingers[i].raw)
					deliverRaw(&T.fingers[i], TouchCancel, event->time);
			}
		cancelled(event->time);
		for (i = 0; i < MAX_FINGERS; i++)
			if (T.fingers[i].used)
				release(&T.fingers[i]);
		return;
	}

	if (event->type == TouchBegin) {
		W_View *target;

		if (f != NULL || top == NULL)
			return;	/* the same finger twice: the backend lost one */
		for (i = 0; i < MAX_FINGERS && T.fingers[i].used; i++)
			;
		if (i == MAX_FINGERS)
			return;
		f = &T.fingers[i];
		f->used = True;
		f->id = event->touchId;
		setRef(&f->top, top);
		f->x = event->x;
		f->y = event->y;
		target = viewAt(top, f->x, f->y);
		setRef(&f->raw, rawTarget(target));
		if (f->raw) {
			deliverRaw(f, TouchBegin, event->time);
			return;
		}
		if (T.state == G_NONE)
			startGesture(f, event->time);
		else if (T.state != G_DONE && primaryFinger() != NULL)
			startTwo(f, event->time);	/* False: a third finger, or one elsewhere, does nothing */
		return;
	}

	if (f == NULL)
		return;
	if (event->type == TouchUpdate) {
		f->x = event->x;
		f->y = event->y;
		if (f->raw)
			deliverRaw(f, TouchUpdate, event->time);
		else if (f->inGesture)
			moved(f, event->time);
		return;
	}

	/* TouchEnd */
	if (f->raw)
		deliverRaw(f, TouchEnd, event->time);
	else if (f->inGesture)
		lifted(f, event->time);
	release(f);
}

/*
 * The wheel or two fingers over a top level view at x, y (its units): the
 * nearest view there that scrolls (scrollBy) moves dx, dy, as scrollBy
 * takes them (positive: what is further right and down comes). The
 * compositor's menus and panels take the wheel this way. True when one did.
 */
Bool WMScrollViewAt(WMView *top, int x, int y, int dx, int dy)
{
	W_View *v;

	if (top == NULL || top->flags.dead || (dx == 0 && dy == 0))
		return False;
	for (v = W_ViewAtPoint(top, x, y); v; v = v->parent) {
		if (v->scrollBy && !v->flags.dead)
			return v->scrollBy(v, dx, dy);
		if (v->flags.topLevel)
			break;
	}
	return False;
}
