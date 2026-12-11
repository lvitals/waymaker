/*
 * csspaint.c -- a laid out document painted through a device
 *
 * In the order of CSS 2.1, appendix E, for boxes in normal flow: the
 * canvas's background (the root's, or the body's: Backgrounds 3,
 * 2.11.2), then each block's background and borders before what it
 * holds; in a line, the backgrounds and borders of its inline boxes,
 * then the text, its decorations (Text Decoration 3: the lines of every
 * decorating box around it), and the atomic inlines on it, each painted
 * as a block of its own; in the flow, the backgrounds of the blocks,
 * then the floats, then the lines (appendix E, 4 to 7). A table (17.5.1)
 * paints its background, then its column groups', columns', row groups'
 * and rows' each behind the cells they hold, then the cells (none for an
 * empty one when empty-cells hides it), then its collapsed borders
 * (17.6.2). The stacking contexts (the root, a positioned box of an
 * integer z-index, a box less than opaque) each paint their negative
 * z-index layers after their background, then the flow, then their
 * positioned boxes and their layers of z-index 0 and above, by z-index
 * then in tree order; opacity paints a stacking context as a group.
 * visibility: hidden paints nothing of the box, its children by their
 * own.
 *
 * Borders (Backgrounds 3, 4): each side a trapezoid whose corners meet
 * the next sides' on the diagonal; double as two bands of a third each;
 * dotted and dashed stroked along the side; groove, ridge, inset and
 * outset in a darker and a lighter shade of their color.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"

#include "domP.h"
#include "urlP.h"
#include "webbaseP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define OBJECT_REPLACEMENT 0xFFFC

/* the user agent's choices where Backgrounds 3 (4.3) leaves them to it */
#define DOUBLE_BANDS 3			/* double: a band, a gap and a band, each a third of the width */
#define DASH_WIDTHS 3			/* dashed: dashes and gaps three widths long */
#define SHADE_DARKER (1.0 / 3)		/* groove, ridge, inset, outset: the dark shade a third darker */
#define FILTER_STEPS 32			/* the most filter functions a box's filter list is drawn with */

/* the word separators justification stretches (as cssinline.c) */
#define SPACE 0x20
#define NO_BREAK_SPACE 0xA0

typedef struct {
	const W_CSSLayout *l;
	SXDevice *device;
	SXMatrix toPage;
	double cullTop, cullBottom;	/* what is wholly above or below is not painted (a page's slice) */
	double scrollX, scrollY;	/* how far the viewport is scrolled: fixed and sticky boxes move with it */
	/* gathering the outlines of text (background-clip: text) instead of painting: into this path, of the runs
	 * in this inline box only when it is not NULL */
	SXPath *outlines;
	const W_CSSInlineBox *outlinesOf;
} Painter;

/*
 * The links of the page (HTML, 4.6.1: an a element with an href is a
 * hyperlink): each box or line fragment of one given to the device as the
 * area it covers on the page, its address resolved against the
 * document's base URL. A device that keeps no links is not asked.
 */
static void addLink(Painter *p, const W_DomNode *node, double x0, double y0, double x1, double y1)
{
	const char *href;
	double xs[4], ys[4];
	SXLink link;
	char *uri = NULL;
	int control;

	if (p->device->ops->addLink == NULL || node == NULL)
		return;
	/* a form's controls too: where they are clicked, leading nowhere */
	control = W_DomIsHTML(node, "input") || W_DomIsHTML(node, "button") || W_DomIsHTML(node, "select")
	    || W_DomIsHTML(node, "textarea");
	if (!control && (!W_DomIsHTML(node, "a") || (href = W_DomAttributeValue(node, "href")) == NULL
			 || (uri = W_ResolveURL(p->l->base, href)) == NULL))
		return;
	SXMatrixApply(p->toPage, x0, y0, &xs[0], &ys[0]);
	SXMatrixApply(p->toPage, x1, y0, &xs[1], &ys[1]);
	SXMatrixApply(p->toPage, x0, y1, &xs[2], &ys[2]);
	SXMatrixApply(p->toPage, x1, y1, &xs[3], &ys[3]);
	link.x0 = fmin(fmin(xs[0], xs[1]), fmin(xs[2], xs[3]));
	link.x1 = fmax(fmax(xs[0], xs[1]), fmax(xs[2], xs[3]));
	link.y0 = fmin(fmin(ys[0], ys[1]), fmin(ys[2], ys[3]));
	link.y1 = fmax(fmax(ys[0], ys[1]), fmax(ys[2], ys[3]));
	link.uri = uri;
	link.page = control ? -1 : 0;
	link.x = link.y = -1;
	link.element = node;
	SXAddLink(p->device, &link);
	SX_Free(uri);
}

/* whether a band of the canvas is outside what is painted */
static int culled(const Painter *p, double top, double bottom)
{
	return bottom <= p->cullTop || top >= p->cullBottom;
}

static double borderWidth(const W_CSSBox *box)
{
	return box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight]
	    + box->border[W_CSSRight];
}

static double borderHeight(const W_CSSBox *box)
{
	return box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom]
	    + box->border[W_CSSBottom];
}

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

static void fillPolygon(Painter *p, const double *points, int count, const double rgba[4])
{
	SXPath path;
	SXPaint paint = SXSolidPaint(rgba[0], rgba[1], rgba[2]);

	if (rgba[3] <= 0)
		return;
	paint.alpha = rgba[3];
	SXInitPath(&path);
	SXPathMoveTo(&path, points[0], points[1]);
	for (int i = 1; i < count; i++)
		SXPathLineTo(&path, points[2 * i], points[2 * i + 1]);
	SXPathClose(&path);
	SXFillPath(p->device, &path, p->toPage, SXFillNonZero, &paint);
	SXFreePath(&path);
}

static void fillRect(Painter *p, double x, double y, double width, double height, const double rgba[4])
{
	double points[8] = { x, y, x + width, y, x + width, y + height, x, y + height };

	if (width > 0 && height > 0)
		fillPolygon(p, points, 4, rgba);
}

/* ------------------------------------------------------------------ */
/* Borders                                                            */
/* ------------------------------------------------------------------ */

static const W_CSSLayoutProperty borderStyles[4] = { W_CSSP_BorderTopStyle, W_CSSP_BorderRightStyle,
	W_CSSP_BorderBottomStyle, W_CSSP_BorderLeftStyle };
static const W_CSSLayoutProperty borderColors[4] = { W_CSSP_BorderTopColor, W_CSSP_BorderRightColor,
	W_CSSP_BorderBottomColor, W_CSSP_BorderLeftColor };

static void shade(const double in[4], double share, double out[4])
{
	for (int i = 0; i < 3; i++)
		out[i] = in[i] * (1 - share);
	out[3] = in[3];
}

/*
 * The band of a side between the fractions a and b of its width (0 the
 * outer edge, 1 the inner), its ends on the corners' diagonals: x0, y0,
 * x1, y1 the border box, w the four widths.
 */
static void sideBand(Painter *p, int side, double x0, double y0, double x1, double y1, const double w[4], double a,
		     double b, const double rgba[4])
{
	double pt[8];
	double ta = w[W_CSSTop] * a, tb = w[W_CSSTop] * b, ra = w[W_CSSRight] * a, rb = w[W_CSSRight] * b;
	double ba = w[W_CSSBottom] * a, bb = w[W_CSSBottom] * b, la = w[W_CSSLeft] * a, lb = w[W_CSSLeft] * b;

	switch (side) {
	case W_CSSTop:
		pt[0] = x0 + la, pt[1] = y0 + ta, pt[2] = x1 - ra, pt[3] = y0 + ta;
		pt[4] = x1 - rb, pt[5] = y0 + tb, pt[6] = x0 + lb, pt[7] = y0 + tb;
		break;
	case W_CSSRight:
		pt[0] = x1 - ra, pt[1] = y0 + ta, pt[2] = x1 - ra, pt[3] = y1 - ba;
		pt[4] = x1 - rb, pt[5] = y1 - bb, pt[6] = x1 - rb, pt[7] = y0 + tb;
		break;
	case W_CSSBottom:
		pt[0] = x1 - ra, pt[1] = y1 - ba, pt[2] = x0 + la, pt[3] = y1 - ba;
		pt[4] = x0 + lb, pt[5] = y1 - bb, pt[6] = x1 - rb, pt[7] = y1 - bb;
		break;
	default:
		pt[0] = x0 + la, pt[1] = y1 - ba, pt[2] = x0 + la, pt[3] = y0 + ta;
		pt[4] = x0 + lb, pt[5] = y0 + tb, pt[6] = x0 + lb, pt[7] = y1 - bb;
		break;
	}
	fillPolygon(p, pt, 4, rgba);
}

/* a dotted or dashed side: its center line stroked */
static void strokeSide(Painter *p, int side, double x0, double y0, double x1, double y1, const double w[4], int dotted,
		       const double rgba[4])
{
	double width = w[side], dash[2];
	SXPath path;
	SXStrokeStyle stroke;
	SXPaint paint = SXSolidPaint(rgba[0], rgba[1], rgba[2]);

	paint.alpha = rgba[3];
	memset(&stroke, 0, sizeof(stroke));
	stroke.width = width;
	stroke.join = SXJoinMiter;
	stroke.miterLimit = 1;
	if (dotted) {
		/* round dots a width apart */
		dash[0] = 0;
		dash[1] = 2 * width;
		stroke.cap = SXCapRound;
	} else {
		dash[0] = dash[1] = DASH_WIDTHS * width;
		stroke.cap = SXCapButt;
	}
	stroke.dash = dash;
	stroke.dashCount = 2;
	SXInitPath(&path);
	switch (side) {
	case W_CSSTop:
		SXPathMoveTo(&path, x0, y0 + width / 2);
		SXPathLineTo(&path, x1, y0 + width / 2);
		break;
	case W_CSSRight:
		SXPathMoveTo(&path, x1 - width / 2, y0);
		SXPathLineTo(&path, x1 - width / 2, y1);
		break;
	case W_CSSBottom:
		SXPathMoveTo(&path, x1, y1 - width / 2);
		SXPathLineTo(&path, x0, y1 - width / 2);
		break;
	default:
		SXPathMoveTo(&path, x0 + width / 2, y1);
		SXPathLineTo(&path, x0 + width / 2, y0);
		break;
	}
	if (dotted) {
		/* the dots inside the side: its ends half a width in */
		stroke.dashOffset = -width / 2;
	}
	SXStrokePath(p->device, &path, p->toPage, &stroke, &paint);
	SXFreePath(&path);
}

/* the borders of a border box; drawn: which sides (an inline box cut across lines has no start or end side);
 * collapsing: a table's collapsed border, where inset is ridge and outset groove (CSS 2.1, 17.6.2.1) */
/* ---- Rounded corners (Backgrounds 3, 5) ---- */

/* the corners' radii, top left, top right, bottom right, bottom left: across (x) and down (y) */
enum { CornerTL, CornerTR, CornerBR, CornerBL };
typedef struct {
	double x[4], y[4];
} Radii;

#define KAPPA 0.5522847498307936	/* a quarter ellipse's control points, as a share of its radius */

/* the radii of a border box w by h; 0 when it has square corners. Too big, they are all reduced by one factor until
 * no two meet past a side (5.5) */
static int radiiOf(const W_CSSStyle *style, double w, double h, Radii *r)
{
	static const W_CSSLayoutProperty corners[4] = { W_CSSP_BorderTopLeftRadius, W_CSSP_BorderTopRightRadius,
							 W_CSSP_BorderBottomRightRadius, W_CSSP_BorderBottomLeftRadius };
	double f = 1, sums[4][2];
	int any = 0;

	for (int i = 0; i < 4; i++) {
		const W_CSSValueList *v = W_CSSLayoutValue(style, corners[i]);
		const W_CSSValue *a[2];
		int n = 0;

		for (int k = 0; k < v->count && n < 2; k++)
			if (v->items[k].type != W_CSSWhitespace)
				a[n++] = &v->items[k];
		r->x[i] = r->y[i] = 0;
		if (n == 0 || !W_CSSLayoutValueInPx(a[0], w, &r->x[i]) || !W_CSSLayoutValueInPx(a[n - 1], h, &r->y[i])
		    || r->x[i] <= 0 || r->y[i] <= 0) {
			r->x[i] = r->y[i] = 0;
			continue;
		}
		any = 1;
	}
	if (!any)
		return 0;
	sums[0][0] = r->x[CornerTL] + r->x[CornerTR], sums[0][1] = w;
	sums[1][0] = r->x[CornerBL] + r->x[CornerBR], sums[1][1] = w;
	sums[2][0] = r->y[CornerTL] + r->y[CornerBL], sums[2][1] = h;
	sums[3][0] = r->y[CornerTR] + r->y[CornerBR], sums[3][1] = h;
	for (int i = 0; i < 4; i++)
		if (sums[i][0] > 0)
			f = fmin(f, sums[i][1] / sums[i][0]);
	for (int i = 0; i < 4; i++)
		r->x[i] *= f, r->y[i] *= f;
	return 1;
}

/* the radii of a curve inside by the widths of its sides (top, right, bottom, left); negative: outside */
static void insetRadii(const Radii *r, const double inset[4], Radii *out)
{
	static const int across[4] = { W_CSSLeft, W_CSSRight, W_CSSRight, W_CSSLeft };
	static const int down[4] = { W_CSSTop, W_CSSTop, W_CSSBottom, W_CSSBottom };

	for (int i = 0; i < 4; i++) {
		int round = r->x[i] > 0 && r->y[i] > 0;

		out->x[i] = round ? fmax(0, r->x[i] - inset[across[i]]) : 0;
		out->y[i] = round ? fmax(0, r->y[i] - inset[down[i]]) : 0;
	}
}

static void addRounded(SXPath *path, double x0, double y0, double x1, double y1, const Radii *r)
{
	const double *rx = r->x, *ry = r->y, k = 1 - KAPPA;

	SXPathMoveTo(path, x0 + rx[CornerTL], y0);
	SXPathLineTo(path, x1 - rx[CornerTR], y0);
	SXPathCubicTo(path, x1 - k * rx[CornerTR], y0, x1, y0 + k * ry[CornerTR], x1, y0 + ry[CornerTR]);
	SXPathLineTo(path, x1, y1 - ry[CornerBR]);
	SXPathCubicTo(path, x1, y1 - k * ry[CornerBR], x1 - k * rx[CornerBR], y1, x1 - rx[CornerBR], y1);
	SXPathLineTo(path, x0 + rx[CornerBL], y1);
	SXPathCubicTo(path, x0 + k * rx[CornerBL], y1, x0, y1 - k * ry[CornerBL], x0, y1 - ry[CornerBL]);
	SXPathLineTo(path, x0, y0 + ry[CornerTL]);
	SXPathCubicTo(path, x0, y0 + k * ry[CornerTL], x0 + k * rx[CornerTL], y0, x0 + rx[CornerTL], y0);
	SXPathClose(path);
}

/* the box x0, y0, x1, y1 of corners r, inside by inset (top, right, bottom, left): its path */
static void addInset(SXPath *path, double x0, double y0, double x1, double y1, const Radii *r, const double inset[4])
{
	Radii in;

	insetRadii(r, inset, &in);
	addRounded(path, x0 + inset[W_CSSLeft], y0 + inset[W_CSSTop], x1 - inset[W_CSSRight], y1 - inset[W_CSSBottom],
		   &in);
}

/* clipped to the rounded box, inside by inset */
static void pushRoundedClip(Painter *p, double x0, double y0, double x1, double y1, const Radii *r,
			    const double inset[4])
{
	SXPath path;

	SXInitPath(&path);
	addInset(&path, x0, y0, x1, y1, r, inset);
	SXPushClip(p->device, &path, p->toPage, SXFillNonZero);
	SXFreePath(&path);
}

/* the band of the border between the shares a and b of its widths in */
static void fillRing(Painter *p, double x0, double y0, double x1, double y1, const double w[4], const Radii *r, double a,
		     double b, const double rgba[4])
{
	double outer[4], inner[4];
	SXPath path;
	SXPaint paint = SXSolidPaint(rgba[0], rgba[1], rgba[2]);

	paint.alpha = rgba[3];
	for (int i = 0; i < 4; i++)
		outer[i] = w[i] * a, inner[i] = w[i] * b;
	SXInitPath(&path);
	addInset(&path, x0, y0, x1, y1, r, outer);
	addInset(&path, x0, y0, x1, y1, r, inner);
	SXFillPath(p->device, &path, p->toPage, SXFillEvenOdd, &paint);
	SXFreePath(&path);
}

/* dots or dashes along the middle of the border */
static void strokeRing(Painter *p, double x0, double y0, double x1, double y1, const double w[4], const Radii *r,
		       double width, int dotted, const double rgba[4])
{
	double middle[4], dash[2];
	SXPath path;
	SXStrokeStyle stroke;
	SXPaint paint = SXSolidPaint(rgba[0], rgba[1], rgba[2]);

	paint.alpha = rgba[3];
	for (int i = 0; i < 4; i++)
		middle[i] = w[i] / 2;
	memset(&stroke, 0, sizeof(stroke));
	stroke.width = width;
	stroke.join = SXJoinRound;
	if (dotted) {
		dash[0] = 0;
		dash[1] = 2 * width;
		stroke.cap = SXCapRound;
	} else {
		dash[0] = dash[1] = DASH_WIDTHS * width;
		stroke.cap = SXCapButt;
	}
	stroke.dash = dash;
	stroke.dashCount = 2;
	SXInitPath(&path);
	addInset(&path, x0, y0, x1, y1, r, middle);
	SXStrokePath(p->device, &path, p->toPage, &stroke, &paint);
	SXFreePath(&path);
}

/* clipped to the part of the box a side's border has: from its corners to the middle, the corners split at 45 degrees */
static void pushSideClip(Painter *p, int side, double x0, double y0, double x1, double y1)
{
	double m = fmin(x1 - x0, y1 - y0) / 2, pts[8];

	switch (side) {
	case W_CSSTop:
		pts[0] = x0, pts[1] = y0, pts[2] = x1, pts[3] = y0, pts[4] = x1 - m, pts[5] = y0 + m, pts[6] = x0 + m,
		pts[7] = y0 + m;
		break;
	case W_CSSRight:
		pts[0] = x1, pts[1] = y0, pts[2] = x1, pts[3] = y1, pts[4] = x1 - m, pts[5] = y1 - m, pts[6] = x1 - m,
		pts[7] = y0 + m;
		break;
	case W_CSSBottom:
		pts[0] = x1, pts[1] = y1, pts[2] = x0, pts[3] = y1, pts[4] = x0 + m, pts[5] = y1 - m, pts[6] = x1 - m,
		pts[7] = y1 - m;
		break;
	default:
		pts[0] = x0, pts[1] = y1, pts[2] = x0, pts[3] = y0, pts[4] = x0 + m, pts[5] = y0 + m, pts[6] = x0 + m,
		pts[7] = y1 - m;
		break;
	}
	{
		SXPath path;

		SXInitPath(&path);
		SXPathMoveTo(&path, pts[0], pts[1]);
		for (int i = 1; i < 4; i++)
			SXPathLineTo(&path, pts[2 * i], pts[2 * i + 1]);
		SXPathClose(&path);
		SXPushClip(p->device, &path, p->toPage, SXFillNonZero);
		SXFreePath(&path);
	}
}

/* one side's border, of style s and color rgba, around the rounded box (all of it when whole: the sides all alike) */
static void paintRoundedSide(Painter *p, int side, const char *s, const double rgba[4], double x0, double y0, double x1,
			     double y1, const double w[4], const Radii *r, int whole)
{
	double dark[4];
	int topLeft = side == W_CSSTop || side == W_CSSLeft;

	shade(rgba, SHADE_DARKER, dark);
	if (!whole)
		pushSideClip(p, side, x0, y0, x1, y1);
	if (strcasecmp(s, "double") == 0 && w[side] >= DOUBLE_BANDS) {
		fillRing(p, x0, y0, x1, y1, w, r, 0, 1.0 / DOUBLE_BANDS, rgba);
		fillRing(p, x0, y0, x1, y1, w, r, 1 - 1.0 / DOUBLE_BANDS, 1, rgba);
	} else if (strcasecmp(s, "dotted") == 0 || strcasecmp(s, "dashed") == 0) {
		strokeRing(p, x0, y0, x1, y1, w, r, w[side], strcasecmp(s, "dotted") == 0, rgba);
	} else if (strcasecmp(s, "inset") == 0 || strcasecmp(s, "outset") == 0) {
		fillRing(p, x0, y0, x1, y1, w, r, 0, 1, topLeft == (strcasecmp(s, "inset") == 0) ? dark : rgba);
	} else if (strcasecmp(s, "groove") == 0 || strcasecmp(s, "ridge") == 0) {
		int groove = strcasecmp(s, "groove") == 0;

		fillRing(p, x0, y0, x1, y1, w, r, 0, 0.5, topLeft == groove ? dark : rgba);
		fillRing(p, x0, y0, x1, y1, w, r, 0.5, 1, topLeft == groove ? rgba : dark);
	} else {
		fillRing(p, x0, y0, x1, y1, w, r, 0, 1, rgba);
	}
	if (!whole)
		SXPopClip(p->device);
}

/* the edges of the box x0, y0, x1, y1 (a border, an outline): r its rounded corners, NULL square */
static void paintEdges(Painter *p, const W_CSSStyle *style, const W_CSSLayoutProperty styles[4],
		       const W_CSSLayoutProperty colors[4], double x0, double y0, double x1, double y1, const double w[4],
		       const int drawn[4], int collapsing, const Radii *r)
{
	const char *styleOf[4];
	double rgbaOf[4][4];
	int shown[4], alike = 1;

	for (int side = 0; side < 4; side++) {
		const char *s = W_CSSLayoutIdent(style, styles[side]);
		double *rgba = rgbaOf[side];

		shown[side] = 0;
		if (collapsing && s && strcasecmp(s, "inset") == 0)
			s = "ridge";
		else if (collapsing && s && strcasecmp(s, "outset") == 0)
			s = "groove";
		if (!drawn[side] || w[side] <= 0 || s == NULL || strcasecmp(s, "none") == 0 || strcasecmp(s, "hidden") == 0)
			continue;
		if (strcasecmp(s, "auto") == 0)
			s = "solid";
		/* an outline of color auto (or invert, where it cannot): currentColor (UI 4, 3.3) */
		if (!W_CSSLayoutColor(p->l, style, colors[side], rgba) && !W_CSSLayoutColor(p->l, style, W_CSSP_Color, rgba))
			continue;
		if (rgba[3] <= 0)
			continue;
		styleOf[side] = s;
		shown[side] = 1;
	}
	for (int side = 1; side < 4; side++)
		if (!shown[0] || !shown[side] || strcasecmp(styleOf[0], styleOf[side]) != 0 || w[0] != w[side]
		    || memcmp(rgbaOf[0], rgbaOf[side], sizeof(rgbaOf[0])) != 0)
			alike = 0;
	for (int side = 0; side < 4; side++) {
		const char *s = styleOf[side];
		const double *rgba = rgbaOf[side];
		double dark[4];
		int topLeft = side == W_CSSTop || side == W_CSSLeft;

		if (!shown[side])
			continue;
		if (r) {
			/* around the corners: all at once when the sides are alike, each in its part of the box otherwise */
			paintRoundedSide(p, side, s, rgba, x0, y0, x1, y1, w, r, alike);
			if (alike)
				break;
			continue;
		}
		shade(rgba, SHADE_DARKER, dark);
		if (strcasecmp(s, "double") == 0 && w[side] >= DOUBLE_BANDS) {
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1.0 / DOUBLE_BANDS, rgba);
			sideBand(p, side, x0, y0, x1, y1, w, 1 - 1.0 / DOUBLE_BANDS, 1, rgba);
		} else if (strcasecmp(s, "dotted") == 0 || strcasecmp(s, "dashed") == 0)
			strokeSide(p, side, x0, y0, x1, y1, w, strcasecmp(s, "dotted") == 0, rgba);
		else if (strcasecmp(s, "inset") == 0)
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, topLeft ? dark : rgba);
		else if (strcasecmp(s, "outset") == 0)
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, topLeft ? rgba : dark);
		else if (strcasecmp(s, "groove") == 0 || strcasecmp(s, "ridge") == 0) {
			int groove = strcasecmp(s, "groove") == 0;

			sideBand(p, side, x0, y0, x1, y1, w, 0, 0.5, topLeft == groove ? dark : rgba);
			sideBand(p, side, x0, y0, x1, y1, w, 0.5, 1, topLeft == groove ? rgba : dark);
		} else
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, rgba);
	}
}

static void paintBorders(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1,
			 const double w[4], const int drawn[4], int collapsing)
{
	Radii r;
	int round = !collapsing && radiiOf(style, x1 - x0, y1 - y0, &r);

	paintEdges(p, style, borderStyles, borderColors, x0, y0, x1, y1, w, drawn, collapsing, round ? &r : NULL);
}

/* the outline (UI 4, 3): outside the border box by outline-offset, outline-width wide, one style and color, its
 * corners the border's grown by as much */
static void paintOutline(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1)
{
	static const W_CSSLayoutProperty styles[4] = { W_CSSP_OutlineStyle, W_CSSP_OutlineStyle, W_CSSP_OutlineStyle,
							W_CSSP_OutlineStyle };
	static const W_CSSLayoutProperty colors[4] = { W_CSSP_OutlineColor, W_CSSP_OutlineColor, W_CSSP_OutlineColor,
							W_CSSP_OutlineColor };
	static const int all[4] = { 1, 1, 1, 1 };
	const char *s = W_CSSLayoutIdent(style, W_CSSP_OutlineStyle);
	int isAuto, round;
	double width = W_CSSLayoutLength(style, W_CSSP_OutlineWidth, 0, &isAuto), out, w[4], grow[4];
	Radii r, grown;

	if (s == NULL || strcasecmp(s, "none") == 0 || width <= 0)
		return;
	out = W_CSSLayoutLength(style, W_CSSP_OutlineOffset, 0, &isAuto) + width;
	w[0] = w[1] = w[2] = w[3] = width;
	grow[0] = grow[1] = grow[2] = grow[3] = -out;
	round = radiiOf(style, x1 - x0, y1 - y0, &r);
	if (round)
		insetRadii(&r, grow, &grown);
	paintEdges(p, style, styles, colors, x0 - out, y0 - out, x1 + out, y1 + out, w, all, 0, round ? &grown : NULL);
}

/* ------------------------------------------------------------------ */
/* Text                                                               */
/* ------------------------------------------------------------------ */

static int visible(const W_CSSStyle *style)
{
	return !identIs(style, W_CSSP_Visibility, "hidden") && !identIs(style, W_CSSP_Visibility, "collapse");
}

/* the decorations a box draws over the text inside it (Text Decoration 3, 2) */
enum { UNDERLINE = 1, OVERLINE = 2, LINE_THROUGH = 4 };

static unsigned decorationLines(const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_TextDecorationLine);
	unsigned lines = 0;

	for (int i = 0; i < v->count; i++) {
		if (v->items[i].type != W_CSSIdent)
			continue;
		if (strcasecmp(v->items[i].text, "underline") == 0)
			lines |= UNDERLINE;
		else if (strcasecmp(v->items[i].text, "overline") == 0)
			lines |= OVERLINE;
		else if (strcasecmp(v->items[i].text, "line-through") == 0)
			lines |= LINE_THROUGH;
	}
	return lines;
}

/* the decorations of one decorating box drawn over a run from x0 to x1 */
static void decorate(Painter *p, const W_CSSStyle *style, const W_CSSGlyphRun *run, double ox, double oy, double x0,
		     double x1)
{
	unsigned lines = decorationLines(style);
	SXFontMetrics t;
	double thickness, rgba[4], offset;
	int autoThickness;

	if (lines == 0 || !W_CSSLayoutColor(p->l, style, W_CSSP_TextDecorationColor, rgba))
		return;
	SXGetFontMetrics(run->font, &t);
	thickness = W_CSSLayoutLength(style, W_CSSP_TextDecorationThickness, run->fontSize, &autoThickness);
	if (autoThickness)
		thickness = t.underlineThickness * run->fontSize;
	/* a font that gives no underline thickness: its strikeout's */
	if (thickness <= 0)
		thickness = (t.strikeoutSize > 0 ? t.strikeoutSize : t.underlineThickness) * run->fontSize;
	if (thickness <= 0)
		return;
	offset = W_CSSLayoutLength(style, W_CSSP_TextUnderlineOffset, run->fontSize, NULL);
	if (lines & UNDERLINE)
		fillRect(p, ox + x0, oy + run->baseline - t.underlinePosition * run->fontSize - thickness / 2 + offset,
			 x1 - x0, thickness, rgba);
	if (lines & OVERLINE)
		fillRect(p, ox + x0, oy + run->baseline - t.ascent * run->fontSize, x1 - x0, thickness, rgba);
	if ((lines & LINE_THROUGH) && t.strikeoutPosition)
		fillRect(p, ox + x0, oy + run->baseline - t.strikeoutPosition * run->fontSize - thickness / 2,
			 x1 - x0, thickness, rgba);
}

/* the outline of a glyph, in ems, put into path through m */
static void addOutline(SXPath *path, const SXPath *glyph, SXMatrix m)
{
	const double *c = glyph->coordinates;
	double x[3], y[3];

	for (int i = 0; i < glyph->verbCount; i++) {
		int n = glyph->verbs[i] == SXVerbCubic ? 3 : glyph->verbs[i] == SXVerbClose ? 0 : 1;

		for (int k = 0; k < n; k++, c += 2)
			SXMatrixApply(m, c[0], c[1], &x[k], &y[k]);
		if (glyph->verbs[i] == SXVerbMove)
			SXPathMoveTo(path, x[0], y[0]);
		else if (glyph->verbs[i] == SXVerbLine)
			SXPathLineTo(path, x[0], y[0]);
		else if (glyph->verbs[i] == SXVerbCubic)
			SXPathCubicTo(path, x[0], y[0], x[1], y[1], x[2], y[2]);
		else
			SXPathClose(path);
	}
}

/* the outlines of a run's glyphs, whatever its color, into the path gathered (Backgrounds 4, 2.1: text) */
static void outlineRun(Painter *p, const W_CSSBox *container, const W_CSSGlyphRun *run, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	const W_CSSInlineBox *b = run->box;
	double x = run->x;

	while (p->outlinesOf && b && b != p->outlinesOf)
		b = b->parent;
	if (b == NULL || !visible(run->box->style) || run->font == NULL)
		return;
	for (int i = run->start; i < run->start + run->count; i++) {
		SXMatrix glyph = { run->fontSize, 0, 0, -run->fontSize, ox + x, oy + run->baseline };
		double advance;
		const SXPath *outline = run->font->ops->glyph(run->font, in->glyphs[i], &advance);

		if (outline)
			addOutline(p->outlines, outline, glyph);
		x += in->advances[i] + ((in->text[i] == SPACE || in->text[i] == NO_BREAK_SPACE) ? run->justify : 0);
	}
}

static void paintRun(Painter *p, const W_CSSBox *container, const W_CSSGlyphRun *run, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	const W_CSSStyle *style = run->box->style;
	double rgba[4], x = run->x;
	SXPaint paint;

	if (p->outlines) {
		outlineRun(p, container, run, ox, oy);
		return;
	}
	if (visible(style) && W_CSSLayoutColor(p->l, style, W_CSSP_Color, rgba) && rgba[3] > 0) {
		paint = SXSolidPaint(rgba[0], rgba[1], rgba[2]);
		paint.alpha = rgba[3];
		for (int i = run->start; i < run->start + run->count; i++) {
			char text[SX_UTF8_MAX + 1];
			/* glyph space: ems, y up, onto CSS px, y down */
			SXMatrix glyph = { run->fontSize, 0, 0, -run->fontSize, ox + x, oy + run->baseline };

			text[SXUtf8Encode(in->text[i], text)] = 0;
			SXFillGlyph(p->device, run->font, in->glyphs[i], SXMatrixMultiply(p->toPage, glyph), &paint, text);
			x += in->advances[i] + ((in->text[i] == SPACE || in->text[i] == NO_BREAK_SPACE) ? run->justify : 0);
		}
	} else
		for (int i = run->start; i < run->start + run->count; i++)
			x += in->advances[i] + ((in->text[i] == SPACE || in->text[i] == NO_BREAK_SPACE) ? run->justify : 0);
	/* the decorations of each decorating box around: its inline boxes, then its blocks up to an atomic one */
	for (const W_CSSInlineBox *b = run->box; b; b = b->parent)
		if (b->node)
			decorate(p, b->style, run, ox, oy, run->x, x);
	for (const W_CSSBox *b = container; b; b = b->parent) {
		if (b->node)
			decorate(p, b->style, run, ox, oy, run->x, x);
		if (b->atomic)
			break;
	}
}

/* ------------------------------------------------------------------ */
/* Boxes                                                              */
/* ------------------------------------------------------------------ */

/* the values of a list's layer (comma separated, Backgrounds 3, 2.2): the list repeated when it has fewer; the
 * whitespace left out */
static int layerValues(const W_CSSValueList *v, int layer, const W_CSSValue **out, int max)
{
	int layers = 1, n = 0, at = 0;

	for (int i = 0; i < v->count; i++)
		layers += v->items[i].type == W_CSSComma;
	layer %= layers;
	for (int i = 0; i < v->count; i++) {
		if (v->items[i].type == W_CSSComma)
			at++;
		else if (at == layer && v->items[i].type != W_CSSWhitespace && n < max)
			out[n++] = &v->items[i];
	}
	return n;
}

static int layerCount(const W_CSSValueList *v)
{
	int layers = 1;

	for (int i = 0; i < v->count; i++)
		layers += v->items[i].type == W_CSSComma;
	return layers;
}

static int isWord(const W_CSSValue *v, const char *word)
{
	return v->type == W_CSSIdent && strcasecmp(v->text, word) == 0;
}

static int startKeyword(const W_CSSValue *v)
{
	return isWord(v, "left") || isWord(v, "top") || isWord(v, "x-start") || isWord(v, "y-start");
}

static int endKeyword(const W_CSSValue *v)
{
	return isWord(v, "right") || isWord(v, "bottom") || isWord(v, "x-end") || isWord(v, "y-end");
}

static int verticalWord(const W_CSSValue *v)
{
	return isWord(v, "top") || isWord(v, "bottom") || isWord(v, "y-start") || isWord(v, "y-end");
}

static int horizontalWord(const W_CSSValue *v)
{
	return isWord(v, "left") || isWord(v, "right") || isWord(v, "x-start") || isWord(v, "x-end");
}

/*
 * Where an object goes along an axis of an area (Values 4, 9.2): free is
 * the area's size less the object's; the part is a keyword, a keyword
 * and an offset from that edge, or an offset (a percentage of free)
 */
static double axisOffset(const W_CSSValue *const *part, int count, double free)
{
	double px = 0;

	if (count == 0 || (count == 1 && isWord(part[0], "center")))
		return free / 2;
	if (count == 2 || startKeyword(part[0]) || endKeyword(part[0])) {
		if (count == 2 && !W_CSSLayoutValueInPx(part[1], free, &px))
			px = 0;
		return endKeyword(part[0]) ? free - px : startKeyword(part[0]) ? px : free / 2;
	}
	return W_CSSLayoutValueInPx(part[0], free, &px) ? px : free / 2;
}

/* a <position> of one to four values (object-position) to where an object goes in an area */
static void positionIn(const W_CSSValue *const *v, int n, double freeX, double freeY, double *x, double *y)
{
	const W_CSSValue *const *px = NULL, *const *py = NULL;
	int nx = 0, ny = 0;

	if (n == 1) {
		if (verticalWord(v[0]))
			py = v, ny = 1;
		else
			px = v, nx = 1;
	} else if (n == 2) {
		int swap = verticalWord(v[0]) || horizontalWord(v[1]);

		px = v + swap, nx = 1;
		py = v + !swap, ny = 1;
	} else {
		for (int i = 0; i < n;) {
			int length = i + 1 < n && v[i + 1]->type != W_CSSIdent ? 2 : 1;

			if (horizontalWord(v[i]))
				px = v + i, nx = length;
			else if (verticalWord(v[i]))
				py = v + i, ny = length;
			i += length;
		}
	}
	*x = axisOffset(px, nx, freeX);
	*y = axisOffset(py, ny, freeY);
}

static void pushRectClip(Painter *p, double x0, double y0, double x1, double y1)
{
	SXPath path;

	SXInitPath(&path);
	SXPathMoveTo(&path, x0, y0);
	SXPathLineTo(&path, x1, y0);
	SXPathLineTo(&path, x1, y1);
	SXPathLineTo(&path, x0, y1);
	SXPathClose(&path);
	SXPushClip(p->device, &path, p->toPage, SXFillNonZero);
	SXFreePath(&path);
}

/* ------------------------------------------------------------------ */
/* Overflow clipping (Overflow 3, 3)                                  */
/* ------------------------------------------------------------------ */

static int overflowShows(const char *value)
{
	return value == NULL || strcasecmp(value, "visible") == 0;
}

/*
 * Whether a box clips what it holds to its padding box, and along which
 * axes: hidden, scroll and auto clip both (the other axis' visible then
 * computes to auto, 3.2), clip only its own. The root's overflow is the
 * viewport's, and so is the body's when the root's is visible (3.3).
 */
static int clipsAxes(const Painter *p, const W_CSSBox *box, int *x, int *y)
{
	const char *ox, *oy;
	const W_CSSBox *root = p->l->root;

	if (box->node == NULL || box == root || box->replaced)
		return 0;
	if (root && box->parent == root && W_DomIsHTML(box->node, "body")
	    && overflowShows(W_CSSLayoutIdent(root->style, W_CSSP_OverflowX))
	    && overflowShows(W_CSSLayoutIdent(root->style, W_CSSP_OverflowY)))
		return 0;
	ox = W_CSSLayoutIdent(box->style, W_CSSP_OverflowX);
	oy = W_CSSLayoutIdent(box->style, W_CSSP_OverflowY);
	*x = !overflowShows(ox);
	*y = !overflowShows(oy);
	if ((*x && strcasecmp(ox, "clip") != 0) || (*y && strcasecmp(oy, "clip") != 0))
		*x = *y = 1;
	return *x || *y;
}

/* what is painted next clipped by the box's padding box when it clips: 1 when it does (popClip then) */
static int pushOverflowClip(Painter *p, const W_CSSBox *box)
{
	int x = 0, y = 0;
	double x0, y0, x1, y1;

	if (!clipsAxes(p, box, &x, &y))
		return 0;
	x0 = box->absX + box->border[W_CSSLeft];
	y0 = box->absY + box->border[W_CSSTop];
	x1 = x0 + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight];
	y1 = y0 + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom];
	/* an axis that does not clip: beyond anything painted, either way */
	if (!x || !y) {
		double big = fmax(p->l->width, p->l->height) * 2 + fabs(box->absX) + fabs(box->absY) + 1;

		if (!x)
			x0 = -big, x1 = big;
		if (!y)
			y0 = -big, y1 = big;
	}
	pushRectClip(p, x0, y0, x1, y1);
	return 1;
}

static void popOverflowClip(Painter *p, int pushed)
{
	if (pushed)
		SXPopClip(p->device);
}

/* the box a box is in for clipping: its containing block when absolutely positioned (NULL: the viewport's) */
static const W_CSSBox *clippedBy(const W_CSSBox *box)
{
	if (box->position == W_CSSPositionAbsolute || box->position == W_CSSPositionFixed)
		return box->position == W_CSSPositionFixed ? NULL : box->containingBlock;
	return box->parent;
}

/* the clips of the boxes a layered box is in, painted apart from their flow: how many pushed */
static int pushAncestorClips(Painter *p, const W_CSSBox *box)
{
	const W_CSSBox *chain[W_CSS_MAX_NESTING];
	int pushed = 0, count = 0;

	for (const W_CSSBox *b = clippedBy(box); b && count < W_CSS_MAX_NESTING; b = clippedBy(b))
		chain[count++] = b;
	/* outermost first */
	while (count > 0)
		pushed += pushOverflowClip(p, chain[--count]);
	return pushed;
}

static void popClips(Painter *p, int count)
{
	while (count-- > 0)
		SXPopClip(p->device);
}

/* an image drawn at a rectangle */
static void drawImageAt(Painter *p, W_CSSImage *image, double x, double y, double width, double height)
{
	SXMatrix place = { width, 0, 0, height, x, y };

	if (width > 0 && height > 0)
		SXDrawImage(p->device, W_CSSImageGraphic(image), SXMatrixMultiply(p->toPage, place), 1, SXBlendNormal);
}

/* what a background layer shows: a loaded image or a gradient (of the style's colors) */
typedef struct {
	W_CSSImage *image;
	const W_CSSValue *gradient;
	const W_CSSStyle *style;
} Source;

static void naturalSize(const Source *s, double *w, double *h, double *ratio)
{
	if (s->image)
		W_CSSImageNaturalSize(s->image, w, h, ratio);
	else
		*w = *h = -1, *ratio = 0;	/* a gradient has none (Images 3, 3) */
}

/* a source drawn at a rectangle: a gradient a fill of it */
static void drawSource(Painter *p, const Source *s, double x, double y, double width, double height)
{
	SXGradient gradient;
	SXMatrix toBox, place = { 1, 0, 0, 1, x, y };
	double solid[4];
	int kind;

	if (s->image) {
		drawImageAt(p, s->image, x, y, width, height);
		return;
	}
	kind = W_CSSGradient(p->l, s->style, s->gradient, width, height, &gradient, &toBox, solid);
	if (kind == 2) {
		fillRect(p, x, y, width, height, solid);
	} else if (kind == 1) {
		SXPaint paint = SXSolidPaint(0, 0, 0);
		double points[8] = { x, y, x + width, y, x + width, y + height, x, y + height };
		SXPath path;

		paint.kind = SXPaintGradient;
		paint.gradient = &gradient;
		paint.paintToPage = SXMatrixMultiply(p->toPage, SXMatrixMultiply(place, toBox));
		SXInitPath(&path);
		SXPathMoveTo(&path, points[0], points[1]);
		for (int i = 1; i < 4; i++)
			SXPathLineTo(&path, points[2 * i], points[2 * i + 1]);
		SXPathClose(&path);
		SXFillPath(p->device, &path, p->toPage, SXFillNonZero, &paint);
		SXFreePath(&path);
	}
}

/*
 * A source as the paint of a tile w x h px repeated over the plane, the
 * tile's space its unit square: an image as it is, a gradient seen
 * through the tile (into *gradient), a gradient of one color a solid
 * paint. 0 when there is nothing to draw.
 */
static int tilePaint(Painter *p, const Source *s, double w, double h, SXGradient *gradient, SXPaint *paint)
{
	SXMatrix toBox;
	double solid[4];
	int kind;

	*paint = SXSolidPaint(0, 0, 0);
	paint->kind = SXPaintPattern;
	if (s->image) {
		paint->tile = W_CSSImageGraphic(s->image);
		return 1;
	}
	if (!(w > 0 && h > 0))
		return 0;
	kind = W_CSSGradient(p->l, s->style, s->gradient, w, h, gradient, &toBox, solid);
	if (kind == 2) {
		*paint = SXSolidPaint(solid[0], solid[1], solid[2]);
		paint->alpha = solid[3];
		return solid[3] > 0;
	}
	if (kind != 1)
		return 0;
	paint->gradient = gradient;
	paint->gradientToTile = SXMatrixMultiply((SXMatrix){ 1 / w, 0, 0, 1 / h, 0, 0 }, toBox);
	return 1;
}

/*
 * The size of a background image (Backgrounds 3, 3.9): background-size's
 * width and height of the positioning area, auto from the image's
 * natural size and ratio; cover and contain its ratio scaled to the
 * area; with no natural size, the area's (Images 3, 5.3)
 */
static void layerSize(const Source *source, const W_CSSValue *const *v, int n, double areaW, double areaH, double *w,
		      double *h, int autoSide[2])
{
	double nw, nh, ratio, given[2];

	autoSide[0] = autoSide[1] = 1;
	naturalSize(source, &nw, &nh, &ratio);
	if (n == 1 && (isWord(v[0], "cover") || isWord(v[0], "contain"))) {
		if (ratio <= 0) {
			*w = areaW, *h = areaH;
			return;
		}
		autoSide[0] = autoSide[1] = 0;
		if ((areaW / areaH > ratio) == isWord(v[0], "cover"))
			*w = areaW, *h = areaW / ratio;
		else
			*h = areaH, *w = areaH * ratio;
		return;
	}
	for (int i = 0; i < n && i < 2; i++)
		if (!isWord(v[i], "auto") && W_CSSLayoutValueInPx(v[i], i ? areaH : areaW, &given[i]))
			autoSide[i] = 0, given[i] = fmax(0, given[i]);
	if (!autoSide[0] && !autoSide[1]) {
		*w = given[0], *h = given[1];
	} else if (!autoSide[0]) {
		*w = given[0];
		*h = ratio > 0 ? given[0] / ratio : nh >= 0 ? nh : areaH;
	} else if (!autoSide[1]) {
		*h = given[1];
		*w = ratio > 0 ? given[1] * ratio : nw >= 0 ? nw : areaW;
	} else if (nw >= 0 && nh >= 0) {
		*w = nw, *h = nh;
	} else if (ratio > 0 && (nw >= 0 || nh >= 0)) {
		*w = nw >= 0 ? nw : nh * ratio;
		*h = nh >= 0 ? nh : nw / ratio;
	} else if (ratio > 0) {
		/* contain */
		if (areaW / areaH > ratio)
			*h = areaH, *w = areaH * ratio;
		else
			*w = areaW, *h = areaW / ratio;
	} else {
		*w = nw >= 0 ? nw : areaW;
		*h = nh >= 0 ? nh : areaH;
	}
}

/* a box's edge (border-box, padding-box, content-box) */
static void boxEdge(const char *which, const double outer[4], const double border[4], const double padding[4],
		    double out[4])
{
	memcpy(out, outer, sizeof(double) * 4);
	if (which && (strcasecmp(which, "padding-box") == 0 || strcasecmp(which, "content-box") == 0)) {
		out[0] += border[W_CSSLeft], out[1] += border[W_CSSTop];
		out[2] -= border[W_CSSRight], out[3] -= border[W_CSSBottom];
		if (strcasecmp(which, "content-box") == 0) {
			out[0] += padding[W_CSSLeft], out[1] += padding[W_CSSTop];
			out[2] -= padding[W_CSSRight], out[3] -= padding[W_CSSBottom];
		}
	}
}

static const char *layerWord(const W_CSSStyle *style, W_CSSLayoutProperty property, int layer)
{
	const W_CSSValue *v[1];

	return layerValues(W_CSSLayoutValue(style, property), layer, v, 1) == 1 && v[0]->type == W_CSSIdent
	    ? v[0]->text : NULL;
}

/* how a layer repeats along each axis (Backgrounds 3, 3.4) */
typedef enum { RepeatOnce, RepeatTile, RepeatSpace, RepeatRound } Repeat;

static void layerRepeat(const W_CSSStyle *style, int layer, Repeat out[2])
{
	static const struct {
		const char *word;
		Repeat r;
	} words[] = { { "repeat", RepeatTile }, { "no-repeat", RepeatOnce }, { "space", RepeatSpace },
		{ "round", RepeatRound } };
	const W_CSSValue *v[2];
	int n = layerValues(W_CSSLayoutValue(style, W_CSSP_BackgroundRepeat), layer, v, 2);

	out[0] = out[1] = RepeatTile;
	if (n == 1 && isWord(v[0], "repeat-x")) {
		out[1] = RepeatOnce;
		return;
	}
	if (n == 1 && isWord(v[0], "repeat-y")) {
		out[0] = RepeatOnce;
		return;
	}
	for (int a = 0; a < 2 && n > 0; a++)
		for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
			if (isWord(v[n == 2 ? a : 0], words[i].word))
				out[a] = words[i].r;
}

/* the most tiles drawn one by one along an axis (space); more are left out */
#define MAX_SPACED_TILES 4096

/*
 * One background image layer: sized and placed in its positioning area
 * (background-origin; the viewport when fixed), repeated, clipped to
 * background-clip's box (or clip when given: the canvas's)
 */
static void paintImageLayer(Painter *p, const W_CSSStyle *style, int layer, const Source *source, const double box[4],
			    const double border[4], const double padding[4], const double *clip)
{
	const W_CSSValue *v[4];
	double area[4], clipBox[4], w, h, pos[2], step[2], start[2], end[2];
	Repeat repeat[2];
	int autoSide[2];
	const char *attachment = layerWord(style, W_CSSP_BackgroundAttachment, layer);
	int n;

	boxEdge(layerWord(style, W_CSSP_BackgroundOrigin, layer), box, border, padding, area);
	if (attachment && strcasecmp(attachment, "fixed") == 0) {
		area[0] = area[1] = 0;
		area[2] = p->l->options.viewportWidth, area[3] = p->l->options.viewportHeight;
	}
	if (clip)
		memcpy(clipBox, clip, sizeof(clipBox));
	else
		boxEdge(layerWord(style, W_CSSP_BackgroundClip, layer), box, border, padding, clipBox);
	/* an empty positioning area still places images of a size of their own (the root's, of no height) */
	if (clipBox[2] <= clipBox[0] || clipBox[3] <= clipBox[1] || area[2] < area[0] || area[3] < area[1])
		return;
	n = layerValues(W_CSSLayoutValue(style, W_CSSP_BackgroundSize), layer, v, 2);
	layerSize(source, v, n, area[2] - area[0], area[3] - area[1], &w, &h, autoSide);
	layerRepeat(style, layer, repeat);
	/* round: as many whole tiles as fit best, the other side kept in ratio when it was auto */
	for (int a = 0; a < 2; a++) {
		double extent = area[2 + a] - area[a], size = a ? h : w;

		if (repeat[a] == RepeatRound && size > 0) {
			double count = fmax(1, round(extent / size)), scaled = extent / count;

			if (a == 0) {
				if (repeat[1] != RepeatRound && autoSide[1])
					h *= scaled / w;
				w = scaled;
			} else {
				if (repeat[0] != RepeatRound && autoSide[0])
					w *= scaled / h;
				h = scaled;
			}
		}
	}
	if (w <= 0 || h <= 0)
		return;
	for (int a = 0; a < 2; a++) {
		int m = layerValues(W_CSSLayoutValue(style, a ? W_CSSP_BackgroundPositionY : W_CSSP_BackgroundPositionX),
				    layer, v, 2);
		double extent = area[2 + a] - area[a], size = a ? h : w;

		pos[a] = area[a] + axisOffset(v, m, extent - size);
		step[a] = size;
		start[a] = pos[a], end[a] = pos[a] + size;
		if (repeat[a] == RepeatSpace) {
			double count = floor(extent / size);

			if (count >= 2) {
				step[a] = size + (extent - count * size) / (count - 1);
				pos[a] = area[a];
			} else {
				repeat[a] = RepeatOnce;
			}
		}
		if (repeat[a] != RepeatOnce) {
			/* the tiles over the clip box, one at the position */
			start[a] = pos[a] - ceil((pos[a] - clipBox[a]) / step[a]) * step[a];
			end[a] = clipBox[2 + a];
		}
	}
	pushRectClip(p, clipBox[0], clipBox[1], clipBox[2], clipBox[3]);
	if (step[0] == w && step[1] == h && (repeat[0] != RepeatOnce || repeat[1] != RepeatOnce)) {
		/* the tiles touch: one pattern over the band they cover */
		SXGradient gradient;
		SXPaint paint;

		if (tilePaint(p, source, w, h, &gradient, &paint)) {
			SXMatrix place = { w, 0, 0, h, pos[0], pos[1] };
			SXPath path;
			double x0 = repeat[0] == RepeatOnce ? pos[0] : clipBox[0];
			double x1 = repeat[0] == RepeatOnce ? pos[0] + w : clipBox[2];
			double y0 = repeat[1] == RepeatOnce ? pos[1] : clipBox[1];
			double y1 = repeat[1] == RepeatOnce ? pos[1] + h : clipBox[3];

			paint.paintToPage = SXMatrixMultiply(p->toPage, place);
			SXInitPath(&path);
			SXPathMoveTo(&path, x0, y0);
			SXPathLineTo(&path, x1, y0);
			SXPathLineTo(&path, x1, y1);
			SXPathLineTo(&path, x0, y1);
			SXPathClose(&path);
			SXFillPath(p->device, &path, p->toPage, SXFillNonZero, &paint);
			SXFreePath(&path);
		}
	} else {
		int drawn = 0;

		for (double y = start[1]; y < end[1] && drawn < MAX_SPACED_TILES; y += step[1])
			for (double x = start[0]; x < end[0] && drawn < MAX_SPACED_TILES; x += step[0], drawn++)
				drawSource(p, source, x, y, w, h);
	}
	SXPopClip(p->device);
}

/* the image of a layer of background-image: a url() this layout has, a gradient; 0 none (or one not drawn) */
static int layerSource(const Painter *p, const W_CSSStyle *style, int layer, Source *s)
{
	const W_CSSValue *v[1];

	memset(s, 0, sizeof(*s));
	s->style = style;
	if (layerValues(W_CSSLayoutValue(style, W_CSSP_BackgroundImage), layer, v, 1) != 1)
		return 0;
	if (v[0]->type == W_CSSURL)
		s->image = W_CSSLayoutImage((W_CSSLayout *)p->l, v[0]->text);
	else if (v[0]->type == W_CSSFunction && strcasecmp(v[0]->text, "url") == 0) {
		for (int i = 0; i < v[0]->values.count && s->image == NULL; i++)
			if (v[0]->values.items[i].type == W_CSSString)
				s->image = W_CSSLayoutImage((W_CSSLayout *)p->l, v[0]->values.items[i].text);
	} else if (v[0]->type == W_CSSFunction && strlen(v[0]->text) > 9
		   && strcasecmp(v[0]->text + strlen(v[0]->text) - 9, "-gradient") == 0) {
		s->gradient = v[0];
	}
	return s->image || s->gradient;
}

/* a layer clipped to the text in its box (Backgrounds 4, 2.1) */
static int clipsText(const W_CSSStyle *style, int layer)
{
	const char *clip = layerWord(style, W_CSSP_BackgroundClip, layer);

	return clip && strcasecmp(clip, "text") == 0;
}

static int anyClipsText(const W_CSSStyle *style)
{
	for (int layer = layerCount(W_CSSLayoutValue(style, W_CSSP_BackgroundImage)) - 1; layer >= 0; layer--)
		if (clipsText(style, layer))
			return 1;
	return 0;
}

/* the image layers of a background, the first on top (Backgrounds 3, 2.2); those clipped to text within text, the
 * outlines of the box's text (none: not painted) */
static void paintImageLayers(Painter *p, const W_CSSStyle *style, const double box[4], const double border[4],
			     const double padding[4], const double *clip, const SXPath *text)
{
	for (int layer = layerCount(W_CSSLayoutValue(style, W_CSSP_BackgroundImage)) - 1; layer >= 0; layer--) {
		Source source;

		if (!layerSource(p, style, layer, &source))
			continue;
		if (!clipsText(style, layer)) {
			paintImageLayer(p, style, layer, &source, box, border, padding, clip);
		} else if (text && text->verbCount) {
			SXPushClip(p->device, text, p->toPage, SXFillNonZero);
			paintImageLayer(p, style, layer, &source, box, border, padding, clip ? clip : box);
			SXPopClip(p->device);
		}
	}
}

/* a background; text the outlines of the text its layers clipped to text are clipped to (NULL: none) */
static void paintBackground(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1,
			    const double border[4], const double padding[4], const SXPath *text)
{
	double rgba[4], box[4] = { x0, y0, x1, y1 }, area[4];
	int last = layerCount(W_CSSLayoutValue(style, W_CSSP_BackgroundImage)) - 1;

	/* the color under the layers, clipped as the last one is (3.10) */
	if (W_CSSLayoutColor(p->l, style, W_CSSP_BackgroundColor, rgba) && rgba[3] > 0) {
		boxEdge(layerWord(style, W_CSSP_BackgroundClip, last), box, border, padding, area);
		if (!clipsText(style, last)) {
			fillRect(p, area[0], area[1], area[2] - area[0], area[3] - area[1], rgba);
		} else if (text && text->verbCount) {
			SXPushClip(p->device, text, p->toPage, SXFillNonZero);
			fillRect(p, area[0], area[1], area[2] - area[0], area[3] - area[1], rgba);
			SXPopClip(p->device);
		}
	}
	paintImageLayers(p, style, box, border, padding, NULL, text);
}

/*
 * A replaced element's content (Images 3, 5.5): its image sized by
 * object-fit in the content box, placed by object-position, clipped to
 * that box
 */
static void paintReplaced(Painter *p, const W_CSSBox *box)
{
	const W_CSSValue *v[4];
	const char *fit = W_CSSLayoutIdent(box->style, W_CSSP_ObjectFit);
	double x = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft];
	double y = box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop];
	double cw = box->width, ch = box->height, nw, nh, ratio, w = cw, h = ch, dx, dy;
	const W_CSSValueList *position = W_CSSLayoutValue(box->style, W_CSSP_ObjectPosition);
	int n;
	Radii r;
	int round;

	if (cw <= 0 || ch <= 0 || culled(p, y, y + ch))
		return;
	/* its content trimmed to the curve of its content edge (Backgrounds 3, 5.3) */
	round = radiiOf(box->style, borderWidth(box), borderHeight(box), &r);
	if (round) {
		double inset[4];

		for (int i = 0; i < 4; i++)
			inset[i] = box->border[i] + box->padding[i];
		pushRoundedClip(p, box->absX, box->absY, box->absX + borderWidth(box), box->absY + borderHeight(box), &r,
				inset);
	}
	W_CSSImageNaturalSize(box->replaced, &nw, &nh, &ratio);
	if (fit && strcasecmp(fit, "fill") != 0 && ratio > 0) {
		int cover = strcasecmp(fit, "cover") == 0;
		/* contain or cover in the box */
		double fw = (cw / ch > ratio) == cover ? cw : ch * ratio, fh = fw / ratio;

		if (strcasecmp(fit, "none") == 0 || strcasecmp(fit, "scale-down") == 0) {
			/* the natural size, what it lacks from the ratio or the box (the default object size) */
			double ow = nw >= 0 ? nw : nh >= 0 ? nh * ratio : fw;
			double oh = nh >= 0 ? nh : nw >= 0 ? nw / ratio : fh;

			if (strcasecmp(fit, "none") == 0 || ow < fw)
				fw = ow, fh = oh;
		}
		w = fw, h = fh;
	} else if (fit && strcasecmp(fit, "none") == 0) {
		w = nw >= 0 ? nw : cw;
		h = nh >= 0 ? nh : ch;
	}
	n = layerValues(position, 0, v, 4);
	positionIn(v, n, cw - w, ch - h, &dx, &dy);
	if (w > cw || h > ch || dx < 0 || dy < 0 || dx + w > cw || dy + h > ch) {
		pushRectClip(p, x, y, x + cw, y + ch);
		drawImageAt(p, box->replaced, x + dx, y + dy, w, h);
		SXPopClip(p->device);
	} else {
		drawImageAt(p, box->replaced, x + dx, y + dy, w, h);
	}
	if (round)
		SXPopClip(p->device);
}

/* ------------------------------------------------------------------ */
/* Tables                                                             */
/* ------------------------------------------------------------------ */

/* a cell with no content (CSS 2.1, 17.6.1.1): white space only makes none */
static int emptyCell(const W_CSSBox *box)
{
	return box->first == NULL && box->inlines == NULL && box->floatCount == 0 && box->outOfFlowCount == 0;
}

/* a box that paints its own background and borders where it is: not a table's wrapper, nor a row, row group or
 * column (painted in their cells), nor a cell empty-cells hides; collapsing, borders are the table's */
static void ownBorders(const Painter *p, const W_CSSBox *box, int *background, int *borders)
{
	const W_CSSTable *t = box->table;

	*borders = box->node != NULL && visible(box->style);
	/* the canvas paints the background of the box it takes it from */
	*background = *borders && box != p->l->canvas;
	switch (box->tablePart) {
	case W_CSSTableWrapper:
	case W_CSSTableRowGroup:
	case W_CSSTableHeaderGroup:
	case W_CSSTableFooterGroup:
	case W_CSSTableRow:
		*background = *borders = 0;
		break;
	case W_CSSTableBox:
		if (t->collapse && t->edgeCount > 0)
			*borders = 0;
		break;
	case W_CSSTableCell:
		if (t && t->collapse)
			*borders = 0;
		else if (identIs(box->style, W_CSSP_EmptyCells, "hide") && emptyCell(box))
			*background = *borders = 0;
		break;
	default:
		break;
	}
}

/* ---- Box shadows (Backgrounds 3, 6) ---- */

#define SHADOWS 32			/* the most shadows of a box drawn */

typedef struct {
	double dx, dy, blur, spread, rgba[4];
	int inset;
} Shadow;

/* the shadows of box-shadow's longhands (Backgrounds 4, 6.1: a list each, a shadow a layer of them, the shorter
 * lists repeated), in the order given (the first on top); how many */
static int shadowsOf(const Painter *p, const W_CSSStyle *style, Shadow *out, int max)
{
	const W_CSSValueList *offsets = W_CSSLayoutValue(style, W_CSSP_BoxShadowOffset);
	const W_CSSValueList *colors = W_CSSLayoutValue(style, W_CSSP_BoxShadowColor);
	const W_CSSValueList *blurs = W_CSSLayoutValue(style, W_CSSP_BoxShadowBlur);
	const W_CSSValueList *spreads = W_CSSLayoutValue(style, W_CSSP_BoxShadowSpread);
	const W_CSSValueList *positions = W_CSSLayoutValue(style, W_CSSP_BoxShadowPosition);
	int layers, n = 0;

	if (offsets->count == 0)
		return 0;
	layers = layerCount(offsets);
	for (int layer = 0; layer < layers && n < max; layer++) {
		Shadow *s = &out[n];
		const W_CSSValue *v[2];
		int k = layerValues(offsets, layer, v, 2);

		memset(s, 0, sizeof(*s));
		/* none: no shadow in this layer */
		if (k == 0 || (k == 1 && v[0]->type == W_CSSIdent) || !W_CSSLayoutValueInPx(v[0], 0, &s->dx)
		    || (k == 2 && !W_CSSLayoutValueInPx(v[1], 0, &s->dy)))
			continue;
		if (k == 1)
			s->dy = s->dx;
		if (layerValues(blurs, layer, v, 1) == 1)
			W_CSSLayoutValueInPx(v[0], 0, &s->blur);
		s->blur = fmax(0, s->blur);
		if (layerValues(spreads, layer, v, 1) == 1)
			W_CSSLayoutValueInPx(v[0], 0, &s->spread);
		s->inset = layerValues(positions, layer, v, 1) == 1 && v[0]->type == W_CSSIdent
		    && strcasecmp(v[0]->text, "inset") == 0;
		if (layerValues(colors, layer, v, 1) == 1) {
			W_CSSValueList single = { (W_CSSValue *)v[0], 1, 1 };

			if (!W_CSSLayoutValueColor(p->l, style, &single, s->rgba))
				continue;
		} else if (!W_CSSLayoutColor(p->l, style, W_CSSP_Color, s->rgba)) {
			continue;
		}
		if (s->rgba[3] > 0)
			n++;
	}
	return n;
}

/* the radii of a shape spread out (or in, negative) from the border box's (6.1.1: by the spread, less where a
 * radius is under it) */
static void spreadRadii(const Radii *r, double spread, Radii *out)
{
	for (int i = 0; i < 4; i++) {
		double rx = r->x[i], ry = r->y[i];

		if (rx <= 0 || ry <= 0 || spread == 0) {
			out->x[i] = rx > 0 && ry > 0 ? fmax(0, rx + spread) : 0;
			out->y[i] = rx > 0 && ry > 0 ? fmax(0, ry + spread) : 0;
			continue;
		}
		if (spread > 0) {
			/* a small radius grows less than the spread (6.1.1, the cubic ratio) */
			double kx = rx / spread < 1 ? 1 + pow(rx / spread - 1, 3) : 1;
			double ky = ry / spread < 1 ? 1 + pow(ry / spread - 1, 3) : 1;

			out->x[i] = rx + spread * kx, out->y[i] = ry + spread * ky;
		} else {
			out->x[i] = fmax(0, rx + spread), out->y[i] = fmax(0, ry + spread);
		}
	}
}

/* one shadow: its shape filled in a group, blurred, clipped to the outside of the border box (outer) or to the
 * padding box (inset) */
static void paintShadow(Painter *p, const Shadow *s, double x0, double y0, double x1, double y1, const double border[4],
			const Radii *r)
{
	static const double none[4];
	SXPaint paint = SXSolidPaint(s->rgba[0], s->rgba[1], s->rgba[2]);
	SXFilter blur;
	SXPath clip, shape;
	Radii shaped, inner;
	double e = s->inset ? -s->spread : s->spread;
	/* past all the shadow reaches: the outside of a shape, for a clip */
	double far = fabs(s->dx) + fabs(s->dy) + fabs(s->spread) + 2 * s->blur + 1;

	paint.alpha = s->rgba[3];
	SXInitPath(&clip);
	SXInitPath(&shape);
	if (s->inset) {
		/* inside the padding box: all but its shape, the padding box shrunk by the spread */
		double pad[4] = { x0 + border[W_CSSLeft], y0 + border[W_CSSTop], x1 - border[W_CSSRight],
				  y1 - border[W_CSSBottom] };

		insetRadii(r, border, &inner);
		addRounded(&clip, pad[0], pad[1], pad[2], pad[3], &inner);
		spreadRadii(&inner, e, &shaped);
		SXPathRectangle(&shape, pad[0] - far, pad[1] - far, pad[2] - pad[0] + 2 * far,
				pad[3] - pad[1] + 2 * far);
		if (pad[2] - pad[0] - 2 * s->spread > 0 && pad[3] - pad[1] - 2 * s->spread > 0)
			addRounded(&shape, pad[0] + s->spread + s->dx, pad[1] + s->spread + s->dy,
				   pad[2] - s->spread + s->dx, pad[3] - s->spread + s->dy, &shaped);
	} else {
		/* outside the border box: a far rectangle with the box taken out */
		SXPathRectangle(&clip, x0 - far, y0 - far, x1 - x0 + 2 * far, y1 - y0 + 2 * far);
		addInset(&clip, x0, y0, x1, y1, r, none);
		spreadRadii(r, e, &shaped);
		if (x1 - x0 + 2 * s->spread > 0 && y1 - y0 + 2 * s->spread > 0)
			addRounded(&shape, x0 - s->spread + s->dx, y0 - s->spread + s->dy, x1 + s->spread + s->dx,
				   y1 + s->spread + s->dy, &shaped);
	}
	SXPushClip(p->device, &clip, p->toPage, SXFillEvenOdd);
	SXBeginGroup(p->device, 1, SXBlendNormal);
	SXFillPath(p->device, &shape, p->toPage, SXFillEvenOdd, &paint);
	if (s->blur > 0) {
		/* the blur radius is twice the standard deviation (6.1.1) */
		memset(&blur, 0, sizeof(blur));
		blur.kind = SXFilterBlur;
		blur.radius = s->blur / 2;
		SXFilterGroup(p->device, &blur, 1, p->toPage);
	}
	SXEndGroup(p->device);
	SXPopClip(p->device);
	SXFreePath(&clip);
	SXFreePath(&shape);
}

/* the box's shadows of one kind (outer: under its background; inset: over it), the last given first */
static void paintShadows(Painter *p, const W_CSSBox *box, double x0, double y0, double x1, double y1, int inset)
{
	Shadow shadows[SHADOWS];
	Radii r;
	int n = shadowsOf(p, box->style, shadows, SHADOWS);

	if (n == 0)
		return;
	if (!radiiOf(box->style, x1 - x0, y1 - y0, &r))
		memset(&r, 0, sizeof(r));
	for (int i = n - 1; i >= 0; i--)
		if (shadows[i].inset == inset)
			paintShadow(p, &shadows[i], x0, y0, x1, y1, box->border, &r);
}

static void paintFloats(Painter *p, const W_CSSBox *box);
static void paintLines(Painter *p, const W_CSSBox *box);
static void paintInline(Painter *p, const W_CSSBox *container, double ox, double oy);

/*
 * The outlines of the text in a box and its in-flow and floated
 * descendants, or (owner not NULL) in one of the inline boxes of its
 * lines: what a background clipped to text shows through (Backgrounds 4,
 * 2.1). Gathered by painting them, nothing drawn.
 */
static void textOutlines(const Painter *p, const W_CSSBox *box, const W_CSSInlineBox *owner, SXPath *path)
{
	Painter q = *p;

	q.outlines = path;
	q.outlinesOf = owner;
	if (owner) {
		paintInline(&q, box, box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft],
			    box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->shift);
		return;
	}
	paintFloats(&q, box);
	paintLines(&q, box);
}

static void paintOwn(Painter *p, const W_CSSBox *box)
{
	if (p->outlines)
		return;
	static const int all[4] = { 1, 1, 1, 1 };
	double x0 = box->absX, y0 = box->absY;
	double x1 = x0 + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight]
	    + box->border[W_CSSRight];
	double y1 = y0 + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom]
	    + box->border[W_CSSBottom];
	int background, borders;

	if (culled(p, y0, y1))
		return;
	ownBorders(p, box, &background, &borders);
	if (background) {
		static const double none[4];
		Radii r;
		int round = radiiOf(box->style, x1 - x0, y1 - y0, &r);

		/* its outer shadows under it, its inset ones over it (Backgrounds 3, 6.1) */
		if (box->node)
			paintShadows(p, box, x0, y0, x1, y1, 0);
		/* inside the corners' curves (Backgrounds 3, 5.3) */
		if (round)
			pushRoundedClip(p, x0, y0, x1, y1, &r, none);
		if (anyClipsText(box->style)) {
			SXPath text;

			SXInitPath(&text);
			textOutlines(p, box, NULL, &text);
			paintBackground(p, box->style, x0, y0, x1, y1, box->border, box->padding, &text);
			SXFreePath(&text);
		} else {
			paintBackground(p, box->style, x0, y0, x1, y1, box->border, box->padding, NULL);
		}
		if (round)
			SXPopClip(p->device);
		if (box->node)
			paintShadows(p, box, x0, y0, x1, y1, 1);
	}
	if (borders)
		paintBorders(p, box->style, x0, y0, x1, y1, box->border, all, 0);
	if (box->node && visible(box->style))
		paintOutline(p, box->style, x0, y0, x1, y1);
	if (visible(box->style))
		addLink(p, box->node, x0, y0, x1, y1);
}

/*
 * The backgrounds of a table's column groups, columns, row groups and
 * rows (17.5.1, layers 2 to 5), each in the cells it holds: under the
 * cells' own, the spacing between them showing the table's
 */
static void paintTableLayers(Painter *p, const W_CSSBox *box)
{
	static const double none[4] = { 0, 0, 0, 0 };
	const W_CSSTable *t = box->table;
	double cx = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft];

	for (int layer = 0; layer < 4; layer++)
		for (int i = 0; i < t->cellCount; i++) {
			const W_CSSGridCell *g = &t->cells[i];
			const W_CSSBox *cell = g->box;
			double x0 = cell->absX, y0 = cell->absY;
			double x1 = x0 + cell->border[W_CSSLeft] + cell->padding[W_CSSLeft] + cell->width
			    + cell->padding[W_CSSRight] + cell->border[W_CSSRight];
			double y1 = y0 + cell->border[W_CSSTop] + cell->padding[W_CSSTop] + cell->height
			    + cell->padding[W_CSSBottom] + cell->border[W_CSSBottom];

			if (layer >= 2) {
				/* the row (group) the cell starts in */
				const W_CSSBox *b = layer == 3 ? cell->parent : cell->parent->parent;

				if (b->node && visible(b->style))
					paintBackground(p, b->style, x0, y0, x1, y1, none, none, NULL);
				continue;
			}
			/* each column the cell spans, over its part of the cell (the spacing between two with the start one) */
			for (int c = g->column; c < g->column + g->columnSpan; c++) {
				const W_CSSBox *b = layer == 0 ? t->columnGroups[c] : t->columns[c];
				int inside = c + 1 < g->column + g->columnSpan;
				double left = cx + t->columnX[c], right = left + t->columnWidth[c];

				if (b == NULL || b->node == NULL || !visible(b->style))
					continue;
				if (inside && t->rtl)
					left = cx + t->columnX[c + 1] + t->columnWidth[c + 1];
				else if (inside)
					right = cx + t->columnX[c + 1];
				paintBackground(p, b->style, fmax(x0, left), y0, fmin(x1, right), y1, none, none, NULL);
			}
		}
}

/* where a grid line of a table is, in its content box */
static double rowLine(const W_CSSTable *t, int r)
{
	return r < t->rowCount ? t->rowY[r] : t->rowY[r - 1] + t->rowHeight[r - 1];
}

static double columnLine(const W_CSSTable *t, int c)
{
	int last = t->columnCount - 1;

	if (t->rtl)
		return c < t->columnCount ? t->columnX[c] + t->columnWidth[c] : t->columnX[last];
	return c < t->columnCount ? t->columnX[c] : t->columnX[last] + t->columnWidth[last];
}

/*
 * The collapsed borders of a table (17.6.2): each run of a grid line in
 * the border that won there, centered on the line; those along the
 * columns reach over the corners by half the widest border across them
 */
static void paintCollapsed(Painter *p, const W_CSSBox *box)
{
	const W_CSSTable *t = box->table;
	double cx = box->absX + box->border[W_CSSLeft], cy = box->absY + box->border[W_CSSTop];

	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < t->edgeCount; i++) {
			const W_CSSTableEdge *e = &t->edges[i];
			double w[4] = { 0, 0, 0, 0 }, x0, y0, x1, y1;
			int drawn[4] = { 0, 0, 0, 0 };

			if (e->horizontal != pass)
				continue;
			w[e->side] = e->width;
			drawn[e->side] = 1;
			if (e->horizontal) {
				double a = columnLine(t, e->from), b = columnLine(t, e->to);

				x0 = cx + fmin(a, b), x1 = cx + fmax(a, b);
				y0 = cy + rowLine(t, e->line) - e->width / 2, y1 = y0 + e->width;
			} else {
				x0 = cx + columnLine(t, e->line) - e->width / 2, x1 = x0 + e->width;
				y0 = cy + rowLine(t, e->from) - t->rowLineWidth[e->from] / 2;
				y1 = cy + rowLine(t, e->to) + t->rowLineWidth[e->to] / 2;
			}
			paintBorders(p, e->style, x0, y0, x1, y1, w, drawn, 1);
		}
}

static void paintFlow(Painter *p, const W_CSSBox *box, int background);
static int layered(const Painter *p, const W_CSSBox *box);

/* how far the relatively positioned inline boxes around (and including) b move it */
static void inlineShift(const W_CSSInlineBox *b, double *dx, double *dy)
{
	*dx = *dy = 0;
	for (; b; b = b->parent)
		*dx += b->rx, *dy += b->ry;
}

static void paintInline(Painter *p, const W_CSSBox *container, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	int atomic = 0;

	for (int l = 0; l < in->lineCount; l++) {
		const W_CSSLine *line = &in->lines[l];

		if (culled(p, oy + line->top, oy + line->top + line->height))
			continue;
		for (int f = line->firstFragment; f < line->firstFragment + line->fragmentCount; f++) {
			const W_CSSInlineFragment *frag = &in->fragments[f];
			const W_CSSInlineBox *b = frag->box;
			double dx, dy, x0, x1, y0, y1;
			int drawn[4] = { 1, frag->last, 1, frag->first };
			double border[4], padding[4];

			if (b->node == NULL || !visible(b->style) || p->outlines)
				continue;
			inlineShift(b, &dx, &dy);
			x0 = ox + dx + frag->x0, x1 = ox + dx + frag->x1;
			y0 = oy + dy + frag->top - b->padding[W_CSSTop] - b->border[W_CSSTop];
			y1 = oy + dy + frag->bottom + b->padding[W_CSSBottom] + b->border[W_CSSBottom];
			memcpy(border, b->border, sizeof(border));
			memcpy(padding, b->padding, sizeof(padding));
			if (!frag->first)
				border[W_CSSLeft] = padding[W_CSSLeft] = 0;
			if (!frag->last)
				border[W_CSSRight] = padding[W_CSSRight] = 0;
			if (anyClipsText(b->style)) {
				SXPath text;

				SXInitPath(&text);
				textOutlines(p, container, b, &text);
				paintBackground(p, b->style, x0, y0, x1, y1, border, padding, &text);
				SXFreePath(&text);
			} else {
				paintBackground(p, b->style, x0, y0, x1, y1, border, padding, NULL);
			}
			paintBorders(p, b->style, x0, y0, x1, y1, border, drawn, 0);
			addLink(p, b->node, x0, y0, x1, y1);
		}
		for (int r = line->firstRun; r < line->firstRun + line->runCount; r++) {
			double dx, dy;

			inlineShift(in->runs[r].box, &dx, &dy);
			paintRun(p, container, &in->runs[r], ox + dx, oy + dy);
		}
	}
	for (int i = 0; i < in->length; i++)
		if (in->text[i] == OBJECT_REPLACEMENT && atomic < in->atomicCount) {
			const W_CSSBox *box = in->atomics[atomic++];

			if (!layered(p, box))
				paintFlow(p, box, 1);
		}
}

/* opacity is a number (or a percentage, computed to one) */
static double opacityOf(const W_CSSBox *box)
{
	const W_CSSValue *o = NULL;

	if (box->node == NULL || box->tablePart == W_CSSTableBox)
		return 1;
	{
		const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_Opacity);

		for (int i = 0; i < v->count; i++)
			if (v->items[i].type == W_CSSNumber)
				o = &v->items[i];
	}
	return o ? fmin(1, fmax(0, o->number)) : 1;
}

/* clipped by clip-path (CSS Masking 1, 5): its own element, not a box made for a table around it */
static int clipped(const W_CSSBox *box)
{
	return box->node != NULL && box->tablePart != W_CSSTableBox && W_CSSClipped(box->style);
}

/* filtered (Filter Effects 1, 5): its own element, not a box made for a table around it */
static int filtered(const W_CSSBox *box)
{
	return box->node != NULL && box->tablePart != W_CSSTableBox && W_CSSFiltered(box->style);
}

/* transformed (Transforms 1, 3): its own element, not a box made for a table around it */
static int transformed(const W_CSSBox *box)
{
	return box->node != NULL && box->tablePart != W_CSSTableBox && W_CSSTransformed(box->style);
}

static int positioned(const W_CSSBox *box)
{
	return box->position != W_CSSPositionStatic;
}

/* a stacking context (CSS 2.1, 9.9.1; Color 4, 3.2 for opacity; Positioned Layout 3, 3.4 and 3.5; Transforms 1, 3):
 * the root, a positioned box of an integer z-index, a fixed or sticky one, a box less than opaque, a transformed one */
static int stackingContext(const Painter *p, const W_CSSBox *box)
{
	return box == p->l->root || (positioned(box) && box->hasZIndex) || box->position == W_CSSPositionFixed
	    || box->position == W_CSSPositionSticky || opacityOf(box) < 1 || transformed(box) || filtered(box)
	    || clipped(box);
}

/* painted in a layer of its stacking context rather than with the flow: positioned, or a stacking context */
static int layered(const Painter *p, const W_CSSBox *box)
{
	return box != p->l->root && (positioned(box) || stackingContext(p, box));
}

/* the floats a box holds: among its blocks, or met in its lines */
static const W_CSSBox *floatAt(const W_CSSBox *box, int i)
{
	if (i < box->floatCount)
		return box->floats[i];
	i -= box->floatCount;
	return box->inlines && i < box->inlines->anchorCount && box->inlines->anchorBox[i]->floating
	    ? box->inlines->anchorBox[i] : NULL;
}

static int floatSlots(const W_CSSBox *box)
{
	return box->floatCount + (box->inlines ? box->inlines->anchorCount : 0);
}

/* the backgrounds and borders of a box (when background) and of the blocks in its flow */
static void paintBlocks(Painter *p, const W_CSSBox *box, int background)
{
	int clipped;

	if (background)
		paintOwn(p, box);
	clipped = pushOverflowClip(p, box);
	if (box->tablePart == W_CSSTableBox && visible(box->style) && !p->outlines)
		paintTableLayers(p, box);
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintBlocks(p, child, 1);
	if (box->tablePart == W_CSSTableBox && box->table->collapse && visible(box->style) && !p->outlines)
		paintCollapsed(p, box);
	popOverflowClip(p, clipped);
}

/* the floats in a box's flow, each painted whole */
static void paintFloats(Painter *p, const W_CSSBox *box)
{
	int clipped = pushOverflowClip(p, box);

	for (int i = 0; i < floatSlots(box); i++) {
		const W_CSSBox *f = floatAt(box, i);

		if (f && !layered(p, f))
			paintFlow(p, f, 1);
	}
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintFloats(p, child);
	popOverflowClip(p, clipped);
}

/* the lines in a box's flow: their inline boxes, text and atomic inlines; the markers */
static void paintLines(Painter *p, const W_CSSBox *box)
{
	int clipped;

	if (box->replaced && visible(box->style) && !p->outlines)
		paintReplaced(p, box);
	clipped = pushOverflowClip(p, box);
	if (box->inlines)
		paintInline(p, box, box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft],
			    box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->shift);
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintLines(p, child);
	popOverflowClip(p, clipped);
	if (box->marker)
		paintFlow(p, box->marker, 1);
}

/* a box and what it holds in the flow, the layered boxes in it left to their layers: the blocks' backgrounds, then
 * the floats, then the lines (CSS 2.1, appendix E, 4 to 7) */
static void paintFlow(Painter *p, const W_CSSBox *box, int background)
{
	paintBlocks(p, box, background);
	paintFloats(p, box);
	paintLines(p, box);
}

/* the layers of a stacking context: the layered boxes in it, not those inside the stacking contexts among them */
typedef struct {
	const W_CSSBox **boxes;
	int count, capacity;
} Layers;

static void addLayer(Layers *s, const W_CSSBox *box)
{
	if (s->count == s->capacity) {
		s->capacity = s->capacity ? s->capacity * 2 : 8;
		s->boxes = SX_Realloc(s->boxes, sizeof(*s->boxes) * s->capacity);
	}
	s->boxes[s->count++] = box;
}

static void collectLayers(const Painter *p, const W_CSSBox *box, Layers *s);

static void collectLayer(const Painter *p, const W_CSSBox *box, Layers *s)
{
	if (layered(p, box))
		addLayer(s, box);
	if (!stackingContext(p, box))
		collectLayers(p, box, s);
}

/* what a box holds: its children, the atomic inlines on its lines, the absolutely positioned boxes from it */
static void collectLayers(const Painter *p, const W_CSSBox *box, Layers *s)
{
	for (const W_CSSBox *child = box->first; child; child = child->next)
		collectLayer(p, child, s);
	for (int i = 0; i < box->outOfFlowCount; i++)
		collectLayer(p, box->outOfFlow[i], s);
	for (int i = 0; i < box->floatCount; i++)
		collectLayer(p, box->floats[i], s);
	if (box->inlines) {
		for (int i = 0; i < box->inlines->atomicCount; i++)
			collectLayer(p, box->inlines->atomics[i], s);
		for (int i = 0; i < box->inlines->anchorCount; i++)
			collectLayer(p, box->inlines->anchorBox[i], s);
	}
}

static int zOf(const W_CSSBox *box)
{
	return positioned(box) && box->hasZIndex ? box->zIndex : 0;
}

/* by z-index, then in tree order */
static int compareLayers(const void *a, const void *b)
{
	const W_CSSBox *x = *(const W_CSSBox *const *)a, *y = *(const W_CSSBox *const *)b;
	int zx = zOf(x), zy = zOf(y);

	if (zx != zy)
		return zx < zy ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order;
}

/*
 * What scrolling moves a layered box by (Positioned Layout 3): a fixed
 * box, laid out in the viewport, goes with it; a sticky one stays where
 * the flow put it until its inset edges meet the viewport's (its sticky
 * view rectangle), then sticks there, never leaving the content box of
 * its containing block (its margin box inside it). The viewport is the
 * scrollport: the boxes of overflow scroll none of their own.
 */
static int insetOf(const W_CSSStyle *style, W_CSSLayoutProperty property, double basis, double *px)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, property);

	return v->count == 1 && v->items[0].type != W_CSSIdent && W_CSSLayoutValueInPx(&v->items[0], basis, px);
}

/* one axis of a sticky box: its border box from start to end, its margins, its containing block's content box from
 * cbStart to cbEnd, the scrollport from viewStart, size long; the insets at the start and end (has*: not auto) */
static double stickOne(double start, double end, double marginStart, double marginEnd, double cbStart, double cbEnd,
		       double viewStart, double size, int hasStart, double insetStart, int hasEnd, double insetEnd)
{
	double shift = 0, s;

	/* past the end edge: moved back, its margin box not out of the start of its containing block */
	if (hasEnd && (s = viewStart + size - insetEnd - end) < 0)
		shift = fmin(0, fmax(s, cbStart - (start - marginStart)));
	/* before the start edge: moved on, not out of the end of its containing block; the start edge wins */
	if (hasStart && (s = viewStart + insetStart - start) > 0)
		shift = fmax(0, fmin(s, cbEnd - (end + marginEnd)));
	return shift;
}

static void scrollShift(const Painter *p, const W_CSSBox *box, double *dx, double *dy)
{
	double vw = p->l->options.viewportWidth, vh = p->l->options.viewportHeight;
	double w, h, cbX0, cbY0, cbX1, cbY1, top, right, bottom, left;
	const W_CSSBox *cb = box->parent;
	int hasTop, hasRight, hasBottom, hasLeft;

	*dx = *dy = 0;
	if (box->position == W_CSSPositionFixed) {
		*dx = p->scrollX;
		*dy = p->scrollY;
		return;
	}
	if (box->position != W_CSSPositionSticky || cb == NULL)
		return;
	w = borderWidth(box);
	h = borderHeight(box);
	cbX0 = cb->absX + cb->border[W_CSSLeft] + cb->padding[W_CSSLeft];
	cbY0 = cb->absY + cb->border[W_CSSTop] + cb->padding[W_CSSTop];
	cbX1 = cbX0 + cb->width;
	cbY1 = cbY0 + cb->height;
	hasTop = insetOf(box->style, W_CSSP_Top, vh, &top);
	hasBottom = insetOf(box->style, W_CSSP_Bottom, vh, &bottom);
	hasLeft = insetOf(box->style, W_CSSP_Left, vw, &left);
	hasRight = insetOf(box->style, W_CSSP_Right, vw, &right);
	*dy = stickOne(box->absY, box->absY + h, box->margin[W_CSSTop], box->margin[W_CSSBottom], cbY0, cbY1,
		       p->scrollY, vh, hasTop, top, hasBottom, bottom);
	*dx = stickOne(box->absX, box->absX + w, box->margin[W_CSSLeft], box->margin[W_CSSRight], cbX0, cbX1,
		       p->scrollX, vw, hasLeft, left, hasRight, right);
}

static void paintLayer(Painter *p, const W_CSSBox *box);

static void paintLayers(Painter *p, const Layers *s, int from, int to)
{
	for (int i = from; i < to; i++) {
		/* apart from their flow: the clips of the boxes they are in */
		int clips = pushAncestorClips(p, s->boxes[i]);
		SXMatrix toPage = p->toPage;
		double dx, dy;

		/* moved by the scroll after the clips of the boxes it is in, which stay */
		scrollShift(p, s->boxes[i], &dx, &dy);
		if (dx != 0 || dy != 0)
			p->toPage = SXMatrixMultiply(toPage, (SXMatrix){ 1, 0, 0, 1, dx, dy });
		if (stackingContext(p, s->boxes[i]))
			paintLayer(p, s->boxes[i]);
		else
			/* positioned, z-index auto: painted as a stacking context would be, its layered boxes in ours */
			paintFlow(p, s->boxes[i], 1);
		p->toPage = toPage;
		popClips(p, clips);
	}
}

/*
 * A stacking context in the order of CSS 2.1, appendix E: its background
 * and borders, its layers of negative z-index, the flow, then its
 * positioned boxes of z-index auto or 0 and its layers of positive
 * z-index, each in tree order. opacity paints it as a group.
 */
static void paintLayer(Painter *p, const W_CSSBox *box)
{
	double opacity = opacityOf(box);
	SXMatrix toPage = p->toPage, transform;
	double cullTop = p->cullTop, cullBottom = p->cullBottom;
	Layers s;
	int zero, positive;
	SXFilter steps[FILTER_STEPS];
	int filters = filtered(box) ? W_CSSFilterSteps(p->l, box->style, steps, FILTER_STEPS) : 0;
	int clip = 0;

	if (opacity <= 0)
		return;
	/* transformed: its coordinates mapped into its parent's; where it lands no band of the canvas says */
	if (transformed(box) && W_CSSTransformMatrix(box->style, box->absX, box->absY, borderWidth(box), borderHeight(box),
						  &transform)) {
		p->toPage = SXMatrixMultiply(toPage, transform);
		p->cullTop = -HUGE_VAL;
		p->cullBottom = HUGE_VAL;
	}
	/* clipped to its clip-path, the box and all it holds (CSS Masking 1, 5) */
	if (clipped(box)) {
		SXPath path;
		SXFillRule rule;

		SXInitPath(&path);
		if (W_CSSClipPath(box, &path, &rule)) {
			SXPushClip(p->device, &path, p->toPage, rule);
			clip = 1;
		}
		SXFreePath(&path);
	}
	/* less than opaque, or filtered: painted as a group, filtered, then put on the page with its opacity */
	if (opacity < 1 || filters > 0)
		SXBeginGroup(p->device, opacity, SXBlendNormal);
	memset(&s, 0, sizeof(s));
	collectLayers(p, box, &s);
	if (s.count > 1)
		qsort(s.boxes, s.count, sizeof(*s.boxes), compareLayers);
	for (zero = 0; zero < s.count && zOf(s.boxes[zero]) < 0; zero++)
		;
	for (positive = zero; positive < s.count && zOf(s.boxes[positive]) == 0; positive++)
		;
	paintOwn(p, box);
	paintLayers(p, &s, 0, zero);
	paintFlow(p, box, 0);
	paintLayers(p, &s, zero, s.count);
	SX_Free(s.boxes);
	if (opacity < 1 || filters > 0) {
		SXFilterGroup(p->device, steps, filters, p->toPage);
		SXEndGroup(p->device);
	}
	if (clip)
		SXPopClip(p->device);
	p->toPage = toPage;
	p->cullTop = cullTop;
	p->cullBottom = cullBottom;
}

static void paintAll(Painter *pp)
{
	Painter p = *pp;
	const W_CSSLayout *l = p.l;

	if (l->canvas) {
		double rgba[4];

		const W_CSSBox *c = l->canvas, *r = l->root ? l->root : c;
		/* its images placed as on the root, even when they are the body's (Backgrounds 3, 2.11.1 and 2.11.2), over the
		 * whole canvas */
		double box[4] = { r->absX, r->absY, 0, 0 }, all[4] = { 0, 0, l->width, l->height };

		box[2] = box[0] + borderWidth(r);
		box[3] = box[1] + borderHeight(r);
		if (W_CSSLayoutColor(l, c->style, W_CSSP_BackgroundColor, rgba))
			fillRect(&p, 0, 0, l->width, l->height, rgba);
		paintImageLayers(&p, c->style, box, r->border, r->padding, all, NULL);
	}
	if (l->root)
		paintLayer(&p, l->root);
}

void W_CSSPaintLayoutScrolled(const W_CSSLayout *l, SXDevice *device, SXMatrix cssToPage, double scrollX,
			      double scrollY)
{
	Painter p;

	memset(&p, 0, sizeof(p));
	p.l = l;
	p.device = device;
	p.toPage = cssToPage;
	p.cullTop = -HUGE_VAL;
	p.cullBottom = HUGE_VAL;
	p.scrollX = scrollX;
	p.scrollY = scrollY;
	paintAll(&p);
}

void W_CSSPaintLayout(const W_CSSLayout *l, SXDevice *device, SXMatrix cssToPage)
{
	W_CSSPaintLayoutScrolled(l, device, cssToPage, 0, 0);
}

/*
 * A page: the layout moved up by the page's top, clipped to its slice
 * (the width of the layout), what lies wholly outside it not painted
 */
void W_CSSPaintPage(const W_CSSLayout *l, const W_CSSPage *page, SXDevice *device, SXMatrix cssToPage)
{
	Painter p;
	SXMatrix up = { 1, 0, 0, 1, 0, -page->top };

	if (page->bottom <= page->top)
		return;
	memset(&p, 0, sizeof(p));
	p.l = l;
	p.device = device;
	p.toPage = SXMatrixMultiply(cssToPage, up);
	p.cullTop = page->top;
	p.cullBottom = page->bottom;
	p.scrollX = p.scrollY = 0;
	pushRectClip(&p, 0, page->top, l->width, page->bottom);
	paintAll(&p);
	SXPopClip(device);
}
