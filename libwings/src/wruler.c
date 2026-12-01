/*
 * wruler.c -- WMRuler: margin and indentation ruler of WMText
 *
 * Drawn like the rulers of word processors (LibreOffice Writer, Word):
 *
 *   - the first line indent, pointing down, above the scale;
 *   - the scale, a band in the color of the page between the margins and
 *     dark outside them,
 *     with a number every unit (an inch: 80 pixels) and ticks between;
 *     dragging the border of the page-colored part moves a margin, the indents
 *     going with the left one; a click in it adds a tab stop ("L" marks,
 *     dragged off the ruler to remove them);
 *   - the body indent and the right margin, pointing up, under
 *     it, and below the body indent a square moving the first line and the
 *     body together.
 *
 * The markers are little buttons drawn smooth (antialiased, at the
 * resolution of the screen) from the face of the palette's buttons, made
 * gray enough on dark palettes to stand out, pushed in while dragged.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MIN_DOC_WIDTH 10
#define BAND_TOP 10	/* the scale */
#define BAND_BOTTOM 24
#define MARK 6	/* half the width of the markers */
#define SQUARE_TOP (BAND_BOTTOM + 9)	/* the square under the body indent */
#define TICK_HALF 5	/* the ticks of the scale: at a half unit, a quarter, an eighth */
#define TICK_QUARTER 3
#define TICK_EIGHTH 1
#define TAB_HIT_H 8	/* a tab stop is grabbed this near: above the band's bottom */
#define TAB_HIT_BEFORE 2	/* before it */
#define TAB_HIT_AFTER 6	/* after it */
#define MARKER_HIT 3	/* a margin marker: this near */
#define DEFAULT_LEFT 22	/* WINGs' margins, in pixels: left, body, the first line, the right */
#define DEFAULT_FIRST 42
#define DEFAULT_RIGHT 502
#define DEFAULT_PIXELS_PER_UNIT 80
#define DEFAULT_WIDTH 400
#define SCALE_FONT 8	/* the numbers of the scale */

typedef struct W_Ruler {
	W_Class widgetClass;
	W_View *view;

	WMRulerMargins margins;	/* tabs: int values stored as pointers, sorted */
	int offset;	/* the left margin cannot go before it */
	int motion;	/* position of the marker being dragged */
	int end;	/* the right margin cannot go after it */
	int pixelsPerUnit;
	int tabIndex;	/* tab being dragged */
	WMFont *font;
	WMAction *moveAction;
	void *moveData;
	WMAction *releaseAction;
	void *releaseData;
	struct {
		unsigned int whichMarker:3;
		unsigned int buttonPressed:1;
	} flags;
} Ruler;

static int compareTabs(const void *a, const void *b)
{
	intptr_t x = *(const intptr_t *)a, y = *(const intptr_t *)b;

	return (x > y) - (x < y);
}

/* the margins with the marker being dragged where it is now */
static WMRulerMargins shownMargins(Ruler *rPtr)
{
	WMRulerMargins m = rPtr->margins;

	if (!rPtr->flags.buttonPressed)
		return m;
	switch (rPtr->flags.whichMarker) {
	case WRulerLeft:
		m.first += rPtr->motion - m.left;
		m.body += rPtr->motion - m.left;
		m.left = rPtr->motion;
		break;
	case WRulerRight:
		m.right = rPtr->motion;
		break;
	case WRulerFirst:
		m.first = rPtr->motion;
		break;
	case WRulerBody:
		m.body = rPtr->motion;
		break;
	case WRulerFirstAndBody:
		m.first += rPtr->motion - m.body;
		m.body = rPtr->motion;
		break;
	default:
		break;
	}
	return m;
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

/*
 * The colors of the markers, from the face of the buttons: on a dark
 * palette lifted to a gray that stands out of the ruler, lighter at the
 * top, inside a darker outline; pushed in, darker at the top instead.
 */
static void markerColors(WMScreen *scr, Bool pushed, uint32_t *top, uint32_t *bottom, uint32_t *outline)
{
	WMColor *faceColor = WMIsColorEqualToColor(scr->control, scr->gray) ? scr->gray : scr->control;
	uint32_t face = W_ColorToPixel(faceColor);
	unsigned lum = (((face >> 16) & 0xff) * 299 + ((face >> 8) & 0xff) * 587 + (face & 0xff) * 114) / 1000;
	Bool dark = lum < 128;

	if (dark)
		face = mixPixel(face, 0xffa4a4a8u, 0.5);
	if (pushed) {
		*top = mixPixel(face, 0xff000000u, 0.18);
		*bottom = face;
	} else {
		*top = mixPixel(face, 0xffffffffu, dark ? 0.25 : 0.5);
		*bottom = mixPixel(face, 0xff000000u, 0.06);
	}
	*outline = mixPixel(face, 0xff000000u, dark ? 0.62 : 0.58);
}

/* a convex polygon moved in by d on every side */
static void insetPolygon(const double *in, int n, double d, double *out)
{
	double area = 0;
	int i;

	for (i = 0; i < n; i++) {
		int j = (i + 1) % n;

		area += in[2 * i] * in[2 * j + 1] - in[2 * j] * in[2 * i + 1];
	}
	if (area < 0)
		d = -d;
	for (i = 0; i < n; i++) {
		int h = (i + n - 1) % n, j = (i + 1) % n;
		/* the sides before and after point i, each moved along its normal */
		double ax = in[2 * h], ay = in[2 * h + 1], bx = in[2 * i], by = in[2 * i + 1];
		double cx = in[2 * j], cy = in[2 * j + 1];
		double l1 = hypot(bx - ax, by - ay), l2 = hypot(cx - bx, cy - by);
		double n1x = -(by - ay) / l1 * d, n1y = (bx - ax) / l1 * d;
		double n2x = -(cy - by) / l2 * d, n2y = (cx - bx) / l2 * d;
		double d1x = bx - ax, d1y = by - ay, d2x = cx - bx, d2y = cy - by;
		double px = ax + n1x, py = ay + n1y, qx = bx + n2x, qy = by + n2y;
		double den = d1x * d2y - d1y * d2x;
		double t = den != 0 ? ((qx - px) * d2y - (qy - py) * d2x) / den : 1;

		out[2 * i] = px + d1x * t;
		out[2 * i + 1] = py + d1y * t;
	}
}

static void paintMarker(WMPainter *p, WMScreen *scr, const double *pts, int n, double y0, double y1, Bool pushed)
{
	uint32_t top, bottom, outline;
	double inner[2 * 8];

	markerColors(scr, pushed, &top, &bottom, &outline);
	W_PaintSmoothPolygon(p, pts, n, outline, outline, y0, y1);
	insetPolygon(pts, n, 1.0, inner);
	W_PaintSmoothPolygon(p, inner, n, top, bottom, y0 + 1, y1 - 1);
}

/* an indent or margin marker: a tab ending in a point at the scale; down: above it */
static void paintHandle(WMPainter *p, WMScreen *scr, int x, Bool down, Bool pushed)
{
	double cx = x + 0.5, w = MARK + 0.5, pts[10];
	double top = down ? 0.5 : BAND_BOTTOM + 0.5, bottom = down ? BAND_TOP + 0.5 : SQUARE_TOP - 1.5;
	double shoulder = down ? bottom - 5 : top + 4.5;

	if (down) {
		double v[10] = { cx - w, top, cx + w, top, cx + w, shoulder, cx, bottom, cx - w, shoulder };

		memcpy(pts, v, sizeof(v));
	} else {
		double v[10] = { cx, top, cx + w, shoulder, cx + w, bottom, cx - w, bottom, cx - w, shoulder };

		memcpy(pts, v, sizeof(v));
	}
	paintMarker(p, scr, pts, 5, top, bottom, pushed);
}

/* the square under the body indent: a small button with cut corners */
static void paintSquare(WMPainter *p, WMScreen *scr, int x, Bool pushed)
{
	double x0 = x - MARK, x1 = x + MARK + 1, y0 = SQUARE_TOP, y1 = W_RULER_HEIGHT - 1, c = 1.5;
	double pts[16] = { x0 + c, y0, x1 - c, y0, x1, y0 + c, x1, y1 - c, x1 - c, y1, x0 + c, y1, x0, y1 - c, x0, y0 + c };

	paintMarker(p, scr, pts, 8, y0, y1, pushed);
}

static void paintRuler(WMView *view, WMPainter *p, void *data)
{
	Ruler *rPtr = data;
	WMScreen *scr = view->screen;
	WMRulerMargins m = shownMargins(rPtr);
	int width = (int)view->size.width, unit = rPtr->pixelsPerUnit, step = WMAX(2, unit / 8);
	int mid = (BAND_TOP + BAND_BOTTOM) / 2, i, first, last, pressed;
	void *tab;
	WMArrayIterator iter;

	rPtr->end = width - 2;
	WMPaintFillRect(p, scr->gray, 0, 0, (unsigned)width, W_RULER_HEIGHT);
	/* the band: dark margins, the text between them in the color of the page */
	WMPaintFillRect(p, scr->darkGray, 0, BAND_TOP, (unsigned)width, BAND_BOTTOM - BAND_TOP);
	if (m.right > m.left) {
		WMPaintFillRect(p, scr->base, m.left, BAND_TOP, (unsigned)(m.right - m.left),
				BAND_BOTTOM - BAND_TOP);
		WMPaintLine(p, scr->white, m.left, BAND_TOP + 1, m.left, BAND_BOTTOM - 1);
		WMPaintLine(p, scr->white, m.right, BAND_TOP + 1, m.right, BAND_BOTTOM - 1);
	}
	WMPaintLine(p, scr->darkGray, 0, BAND_TOP, width, BAND_TOP);
	WMPaintLine(p, scr->white, 0, BAND_BOTTOM, width, BAND_BOTTOM);

	/* the scale, from the left margin both ways */
	first = -(m.left / step) - 1;
	last = (width - m.left) / step + 1;
	for (i = first; i <= last; i++) {
		int x = m.left + i * step;

		if (i == 0)
			continue;
		if (i % 8 == 0) {
			char c[16];
			int n = snprintf(c, sizeof(c), "%d", i < 0 ? -i / 8 : i / 8);
			int tw = WMWidthOfString(rPtr->font, c, n);

			WMPaintString(p, rPtr->font, scr->text, x - tw / 2,
				      mid - (int)WMFontHeight(rPtr->font) / 2, c, n);
		} else {
			int len = i % 4 == 0 ? TICK_HALF : (i % 2 == 0 ? TICK_QUARTER : TICK_EIGHTH);

			WMPaintLine(p, scr->text, x, mid - len / 2, x, mid - len / 2 + len - 1);
		}
	}

	/* tab stops, at the bottom of the band */
	if (m.tabs) {
		int k = 0;

		WM_ITERATE_ARRAY(m.tabs, tab, iter) {
			int tx = (rPtr->flags.buttonPressed && rPtr->flags.whichMarker == WRulerTab &&
				  k == rPtr->tabIndex) ? rPtr->motion : (int)(intptr_t)tab;

			WMPaintLine(p, scr->text, tx, BAND_BOTTOM - 7, tx, BAND_BOTTOM - 2);
			WMPaintLine(p, scr->text, tx, BAND_BOTTOM - 2, tx + 5, BAND_BOTTOM - 2);
			WMPaintLine(p, scr->text, tx + 1, BAND_BOTTOM - 7, tx + 1, BAND_BOTTOM - 3);
			k++;
		}
	}

	/* first line indent above, body indent and right margin below */
	pressed = rPtr->flags.buttonPressed ? (int)rPtr->flags.whichMarker : WRulerNone;
	paintHandle(p, scr, m.first, True, pressed == WRulerFirst || pressed == WRulerFirstAndBody);
	paintHandle(p, scr, m.body, False, pressed == WRulerBody || pressed == WRulerFirstAndBody);
	paintHandle(p, scr, m.right, False, pressed == WRulerRight);
	/* the square under the body indent moves first line and body together */
	paintSquare(p, scr, m.body, pressed == WRulerFirstAndBody);

	/* while dragging, a guide down to the text */
	if (rPtr->flags.buttonPressed && rPtr->flags.whichMarker != WRulerNone &&
	    rPtr->flags.whichMarker != WRulerTab)
		WMPaintLine(p, scr->darkGray, rPtr->motion, BAND_TOP, rPtr->motion, W_RULER_HEIGHT - 1);
	WMPaintLine(p, scr->darkGray, 0, W_RULER_HEIGHT - 1, width, W_RULER_HEIGHT - 1);
}

static Bool near(int x, int at, int slack)
{
	return x >= at - slack && x <= at + slack;
}

static int whichMarker(Ruler *rPtr, int x, int y)
{
	WMRulerMargins *m = &rPtr->margins;
	void *tab;
	WMArrayIterator iter;

	if (y < BAND_TOP) {
		if (near(x, m->first, MARK + 1)) {
			rPtr->motion = m->first;
			return WRulerFirst;
		}
		return WRulerNone;
	}
	if (y <= BAND_BOTTOM) {
		if (m->tabs) {
			int k = 0;

			WM_ITERATE_ARRAY(m->tabs, tab, iter) {
				if (y >= BAND_BOTTOM - TAB_HIT_H && x >= (int)(intptr_t)tab - TAB_HIT_BEFORE &&
				    x <= (int)(intptr_t)tab + TAB_HIT_AFTER) {
					rPtr->tabIndex = k;
					rPtr->motion = (int)(intptr_t)tab;
					return WRulerTab;
				}
				k++;
			}
		}
		if (near(x, m->left, MARKER_HIT)) {
			rPtr->motion = m->left;
			return WRulerLeft;
		}
		if (near(x, m->right, MARKER_HIT)) {
			rPtr->motion = m->right;
			return WRulerRight;
		}
		return WRulerNone;
	}
	if (y >= SQUARE_TOP - 1 && near(x, m->body, MARK + 1)) {
		rPtr->motion = m->body;
		return WRulerFirstAndBody;
	}
	if (near(x, m->body, MARK + 1)) {
		rPtr->motion = m->body;
		return WRulerBody;
	}
	if (near(x, m->right, MARK + 1)) {
		rPtr->motion = m->right;
		return WRulerRight;
	}
	return WRulerNone;
}

/* constrains a dragged marker: the indents stay between the margins */
static int verifyMarkerMove(Ruler *rPtr, int x)
{
	WMRulerMargins *m = &rPtr->margins;
	int limit = m->right - MIN_DOC_WIDTH;

	switch (rPtr->flags.whichMarker) {
	case WRulerLeft:
		return x >= rPtr->offset && WMAX(x, WMAX(m->first + x - m->left, m->body + x - m->left)) <= limit;
	case WRulerRight:
		return x >= WMAX(m->left, WMAX(m->first, m->body)) + MIN_DOC_WIDTH && x <= rPtr->end;
	case WRulerFirst:
	case WRulerBody:
	case WRulerTab:
		return x >= m->left && x <= limit;
	case WRulerFirstAndBody:
		return x >= m->left && m->first + x - m->body >= m->left && x <= limit &&
		       m->first + x - m->body <= limit;
	default:
		return False;
	}
}

static void handleActionEvents(WMEvent *event, void *data)
{
	Ruler *rPtr = data;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1)
			break;
		rPtr->flags.whichMarker = (unsigned)whichMarker(rPtr, event->x, event->y);
		if (rPtr->flags.whichMarker == WRulerNone && event->y >= BAND_TOP && event->y <= BAND_BOTTOM &&
		    event->x > rPtr->margins.left && event->x < rPtr->margins.right) {
			/* a click on the scale adds a tab stop */
			if (rPtr->margins.tabs == NULL)
				rPtr->margins.tabs = WMCreateArray(4);
			WMAddToArray(rPtr->margins.tabs, (void *)(intptr_t)event->x);
			WMSortArray(rPtr->margins.tabs, compareTabs);
			W_InvalidateView(rPtr->view);
			if (rPtr->releaseAction)
				rPtr->releaseAction(rPtr, rPtr->releaseData);
			break;
		}
		rPtr->flags.buttonPressed = 1;
		W_InvalidateView(rPtr->view);
		break;

	case MotionNotify:
		if (rPtr->flags.buttonPressed && rPtr->flags.whichMarker != WRulerNone) {
			int x = event->x;

			/* a dragged marker stops at its limit instead of where the pointer last fitted */
			if (rPtr->flags.whichMarker != WRulerTab && !verifyMarkerMove(rPtr, x)) {
				int lo = rPtr->motion, hi = x, mid;

				if (!verifyMarkerMove(rPtr, lo))
					break;
				while (lo != hi && lo + (hi > lo ? 1 : -1) != hi) {
					mid = lo + (hi - lo) / 2;
					if (verifyMarkerMove(rPtr, mid))
						lo = mid;
					else
						hi = mid;
				}
				x = lo;
			}
			if (x == rPtr->motion)
				break;
			rPtr->motion = x;
			W_InvalidateView(rPtr->view);
			if (rPtr->moveAction)
				rPtr->moveAction(rPtr, rPtr->moveData);
		}
		break;

	case ButtonRelease: {
		WMRulerMargins m;

		if (!rPtr->flags.buttonPressed)
			break;
		m = shownMargins(rPtr);
		rPtr->flags.buttonPressed = 0;
		if (rPtr->flags.whichMarker == WRulerTab) {
			/* dragging a tab off the ruler removes it */
			if (event->y < 0 || event->y >= W_RULER_HEIGHT || !verifyMarkerMove(rPtr, rPtr->motion))
				WMDeleteFromArray(rPtr->margins.tabs, rPtr->tabIndex);
			else
				WMReplaceInArray(rPtr->margins.tabs, rPtr->tabIndex,
						 (void *)(intptr_t)rPtr->motion);
			WMSortArray(rPtr->margins.tabs, compareTabs);
		} else {
			rPtr->margins.left = m.left;
			rPtr->margins.right = m.right;
			rPtr->margins.first = m.first;
			rPtr->margins.body = m.body;
		}
		if (rPtr->releaseAction && rPtr->flags.whichMarker != WRulerNone)
			rPtr->releaseAction(rPtr, rPtr->releaseData);
		W_InvalidateView(rPtr->view);
		break;
	}
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	Ruler *rPtr = data;

	if (event->type == DestroyNotify) {
		if (rPtr->margins.tabs)
			WMFreeArray(rPtr->margins.tabs);
		WMReleaseFont(rPtr->font);
		wfree(rPtr);
	}
}

static void willResize(W_ViewDelegate *self, WMView *view, unsigned *width, unsigned *height)
{
	(void)self;
	(void)view;
	(void)width;
	*height = W_RULER_HEIGHT;
}

static W_ViewDelegate rulerDelegate = { NULL, NULL, NULL, NULL, willResize };

WMRuler *WMCreateRuler(WMWidget *parent)
{
	Ruler *rPtr = wmalloc(sizeof(Ruler));
	unsigned w = WMWidgetWidth(parent);

	rPtr->widgetClass = WC_Ruler;
	rPtr->view = W_CreateView(W_VIEW(parent));
	rPtr->view->self = rPtr;
	rPtr->view->delegate = &rulerDelegate;
	rPtr->offset = DEFAULT_LEFT;
	rPtr->margins.left = DEFAULT_LEFT;
	rPtr->margins.body = DEFAULT_LEFT;
	rPtr->margins.first = DEFAULT_FIRST;
	rPtr->margins.right = w < DEFAULT_RIGHT ? (int)w : DEFAULT_RIGHT;
	rPtr->pixelsPerUnit = DEFAULT_PIXELS_PER_UNIT;
	rPtr->end = rPtr->margins.right;
	rPtr->font = WMSystemFontOfSize(rPtr->view->screen, SCALE_FONT);
	WMSetViewPaintProc(rPtr->view, paintRuler, rPtr);
	WMCreateEventHandler(rPtr->view, StructureNotifyMask, handleEvents, rPtr);
	WMCreateEventHandler(rPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask,
			     handleActionEvents, rPtr);
	W_ResizeView(rPtr->view, w > 0 ? w : DEFAULT_WIDTH, W_RULER_HEIGHT);
	return rPtr;
}

static WMArray *copyTabs(WMArray *tabs)
{
	return tabs ? WMCreateArrayWithArray(tabs) : NULL;
}

WMRulerMargins *WMGetRulerMargins(WMRuler *rPtr)
{
	WMRulerMargins *m = wmalloc(sizeof(WMRulerMargins));

	*m = shownMargins(rPtr);
	m->tabs = copyTabs(rPtr->margins.tabs);
	return m;
}

void WMFreeRulerMargins(WMRulerMargins *margins)
{
	if (margins == NULL)
		return;
	if (margins->tabs)
		WMFreeArray(margins->tabs);
	wfree(margins);
}

void WMSetRulerMargins(WMRuler *rPtr, WMRulerMargins margins)
{
	WMArray *old = rPtr->margins.tabs;

	if (rPtr->flags.buttonPressed)
		return;

	rPtr->margins = margins;
	rPtr->margins.tabs = copyTabs(margins.tabs);
	if (old)
		WMFreeArray(old);
	W_InvalidateView(rPtr->view);
}

Bool WMIsMarginEqualToMargin(WMRulerMargins *a, WMRulerMargins *b)
{
	int i, na, nb;

	if (a == b)
		return True;
	if (a == NULL || b == NULL)
		return False;
	if (a->left != b->left || a->right != b->right || a->first != b->first || a->body != b->body)
		return False;
	na = a->tabs ? WMGetArrayItemCount(a->tabs) : 0;
	nb = b->tabs ? WMGetArrayItemCount(b->tabs) : 0;
	if (na != nb)
		return False;
	for (i = 0; i < na; i++)
		if (WMGetFromArray(a->tabs, i) != WMGetFromArray(b->tabs, i))
			return False;
	return True;
}

int WMGetGrabbedRulerMargin(WMRuler *rPtr)
{
	return rPtr->flags.buttonPressed ? (int)rPtr->flags.whichMarker : WRulerNone;
}

int WMGetReleasedRulerMargin(WMRuler *rPtr)
{
	return (int)rPtr->flags.whichMarker;
}

int WMGetRulerOffset(WMRuler *rPtr)
{
	return rPtr->offset;
}

void WMSetRulerOffset(WMRuler *rPtr, int pixels)
{
	if (pixels < 0 || pixels + MIN_DOC_WIDTH >= (int)rPtr->view->size.width)
		return;
	rPtr->offset = pixels;
	W_InvalidateView(rPtr->view);
}

void WMSetRulerMoveAction(WMRuler *rPtr, WMAction *action, void *clientData)
{
	rPtr->moveAction = action;
	rPtr->moveData = clientData;
}

void WMSetRulerReleaseAction(WMRuler *rPtr, WMAction *action, void *clientData)
{
	rPtr->releaseAction = action;
	rPtr->releaseData = clientData;
}

void WMSetRulerUnits(WMRuler *rPtr, int pixelsPerUnit)
{
	rPtr->pixelsPerUnit = pixelsPerUnit > 0 ? pixelsPerUnit : DEFAULT_PIXELS_PER_UNIT;
	W_InvalidateView(rPtr->view);
}
