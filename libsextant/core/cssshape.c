/*
 * cssshape.c -- the basic shapes of clip-path (CSS Masking 1, 5;
 * CSS Shapes 1, 3)
 *
 * clip-path, as computed, made into the path a box and what it holds
 * are clipped to: inset(), circle(), ellipse() and polygon(), in their
 * reference box (border-box when none is given; margin-, padding- and
 * content-box too), or the reference box alone.
 *
 * Not drawn: url() (an SVG clipPath element), path(), shape(), xywh()
 * and rect(): such a clip-path clips nothing here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "csslayoutP.h"

#include <math.h>
#include <string.h>
#include <strings.h>

#define KAPPA 0.5522847498307936	/* a quarter ellipse's control points, as a share of its radius */

static int isWord(const W_CSSValue *v, const char *word)
{
	return v->type == W_CSSIdent && strcasecmp(v->text, word) == 0;
}

/* the reference box a keyword names, on the canvas: x, y, w, h; 0 when it names none */
static int referenceBox(const W_CSSBox *b, const W_CSSValue *v, double r[4])
{
	double bw = b->border[W_CSSLeft] + b->padding[W_CSSLeft] + b->width + b->padding[W_CSSRight]
	    + b->border[W_CSSRight];
	double bh = b->border[W_CSSTop] + b->padding[W_CSSTop] + b->height + b->padding[W_CSSBottom]
	    + b->border[W_CSSBottom];

	r[0] = b->absX, r[1] = b->absY, r[2] = bw, r[3] = bh;
	if (v == NULL || isWord(v, "border-box") || isWord(v, "stroke-box") || isWord(v, "view-box"))
		return 1;
	if (isWord(v, "margin-box")) {
		r[0] -= b->margin[W_CSSLeft], r[1] -= b->margin[W_CSSTop];
		r[2] += b->margin[W_CSSLeft] + b->margin[W_CSSRight], r[3] += b->margin[W_CSSTop] + b->margin[W_CSSBottom];
		return 1;
	}
	if (isWord(v, "padding-box") || isWord(v, "content-box") || isWord(v, "fill-box")) {
		int content = isWord(v, "content-box");

		r[0] += b->border[W_CSSLeft] + (content ? b->padding[W_CSSLeft] : 0);
		r[1] += b->border[W_CSSTop] + (content ? b->padding[W_CSSTop] : 0);
		r[2] -= b->border[W_CSSLeft] + b->border[W_CSSRight]
		    + (content ? b->padding[W_CSSLeft] + b->padding[W_CSSRight] : 0);
		r[3] -= b->border[W_CSSTop] + b->border[W_CSSBottom]
		    + (content ? b->padding[W_CSSTop] + b->padding[W_CSSBottom] : 0);
		return 1;
	}
	return 0;
}

static int horizontalWord(const W_CSSValue *v)
{
	return isWord(v, "left") || isWord(v, "right");
}

static int verticalWord(const W_CSSValue *v)
{
	return isWord(v, "top") || isWord(v, "bottom");
}

static double at(const W_CSSValue *v, double size)
{
	double px;

	if (isWord(v, "left") || isWord(v, "top"))
		return 0;
	if (isWord(v, "right") || isWord(v, "bottom"))
		return size;
	if (isWord(v, "center"))
		return size / 2;
	return W_CSSLayoutValueInPx(v, size, &px) ? px : size / 2;
}

/* the <position> after "at" (its n values) in a box w by h; the center when left out */
static void positionOf(const W_CSSValue *const *a, int n, double w, double h, double *x, double *y)
{
	*x = w / 2;
	*y = h / 2;
	if (n == 1) {
		if (verticalWord(a[0]))
			*y = at(a[0], h);
		else
			*x = at(a[0], w);
	} else if (n >= 2) {
		const W_CSSValue *first = a[0], *second = a[1];

		if (verticalWord(first) || horizontalWord(second))
			first = a[1], second = a[0];
		*x = at(first, w);
		*y = at(second, h);
		/* four values: an edge keyword and its offset each */
		if (n == 4) {
			double ox, oy;

			*x = W_CSSLayoutValueInPx(a[1], w, &ox) ? (isWord(a[0], "right") ? w - ox : ox) : *x;
			*y = W_CSSLayoutValueInPx(a[3], h, &oy) ? (isWord(a[2], "bottom") ? h - oy : oy) : *y;
		}
	}
}

/* a <shape-radius>: a length-percentage of basis, or the side closest to or farthest from the center along an axis */
static double radiusOf(const W_CSSValue *v, double basis, double center, double size, double other, double otherSize,
		       int circle)
{
	double px, near = fmin(center, size - center), far = fmax(center, size - center);

	if (v == NULL || isWord(v, "closest-side")) {
		return circle ? fmin(near, fmin(other, otherSize - other)) : near;
	}
	if (isWord(v, "farthest-side"))
		return circle ? fmax(far, fmax(other, otherSize - other)) : far;
	return W_CSSLayoutValueInPx(v, basis, &px) && px >= 0 ? px : 0;
}

static void addEllipse(SXPath *path, double cx, double cy, double rx, double ry)
{
	double kx = KAPPA * rx, ky = KAPPA * ry;

	SXPathMoveTo(path, cx + rx, cy);
	SXPathCubicTo(path, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
	SXPathCubicTo(path, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
	SXPathCubicTo(path, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
	SXPathCubicTo(path, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
	SXPathClose(path);
}

#define SHAPE_ARGUMENTS 256

/* the shape function in the box r: its path; 0 when it is none drawn here */
static int shapePath(const W_CSSValue *fn, const double r[4], SXPath *path, SXFillRule *rule)
{
	const W_CSSValue *a[SHAPE_ARGUMENTS];
	int n = 0, atIndex = -1;
	double w = r[2], h = r[3], x, y;

	for (int i = 0; i < fn->values.count && n < SHAPE_ARGUMENTS; i++) {
		const W_CSSValue *v = &fn->values.items[i];

		if (v->type == W_CSSWhitespace)
			continue;
		if (isWord(v, "at") && atIndex < 0)
			atIndex = n;
		a[n++] = v;
	}
	if (strcasecmp(fn->text, "circle") == 0 || strcasecmp(fn->text, "ellipse") == 0) {
		int circle = strcasecmp(fn->text, "circle") == 0, radii = atIndex < 0 ? n : atIndex;

		if (radii > (circle ? 1 : 2))
			return 0;
		positionOf(atIndex < 0 ? a : a + atIndex + 1, atIndex < 0 ? 0 : n - atIndex - 1, w, h, &x, &y);
		if (circle) {
			/* a percentage of the box's diagonal over the square root of two */
			double rr = radiusOf(radii ? a[0] : NULL, sqrt(w * w + h * h) / sqrt(2), x, w, y, h, 1);

			/* the nearest or farthest corner (<radial-extent>, Images 4, 3.2.2) */
			if (radii && (isWord(a[0], "closest-corner") || isWord(a[0], "farthest-corner"))) {
				double dx0 = fmin(x, w - x), dy0 = fmin(y, h - y), dx1 = fmax(x, w - x), dy1 = fmax(y, h - y);

				rr = isWord(a[0], "closest-corner") ? sqrt(dx0 * dx0 + dy0 * dy0) : sqrt(dx1 * dx1 + dy1 * dy1);
			}

			addEllipse(path, r[0] + x, r[1] + y, rr, rr);
		} else {
			double rx = radiusOf(radii ? a[0] : NULL, w, x, w, 0, 0, 0);
			double ry = radiusOf(radii > 1 ? a[1] : NULL, h, y, h, 0, 0, 0);

			addEllipse(path, r[0] + x, r[1] + y, rx, ry);
		}
		return 1;
	}
	if (strcasecmp(fn->text, "polygon") == 0) {
		int i = 0, points = 0;

		*rule = SXFillNonZero;
		if (n > 0 && (isWord(a[0], "evenodd") || isWord(a[0], "nonzero"))) {
			*rule = isWord(a[0], "evenodd") ? SXFillEvenOdd : SXFillNonZero;
			i = n > 1 && a[1]->type == W_CSSComma ? 2 : 1;
		}
		while (i < n) {
			double px, py;

			if (a[i]->type == W_CSSComma) {
				i++;
				continue;
			}
			if (i + 1 >= n || !W_CSSLayoutValueInPx(a[i], w, &px) || !W_CSSLayoutValueInPx(a[i + 1], h, &py))
				return 0;
			if (points++ == 0)
				SXPathMoveTo(path, r[0] + px, r[1] + py);
			else
				SXPathLineTo(path, r[0] + px, r[1] + py);
			i += 2;
		}
		if (points == 0)
			return 0;
		SXPathClose(path);
		return 1;
	}
	if (strcasecmp(fn->text, "inset") == 0) {
		/* top, right, bottom, left by the rule of the sides; the corners rounded left out (square) */
		static const int box[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
		double in[4];
		int count = 0;

		while (count < n && count < 4 && !isWord(a[count], "round"))
			count++;
		if (count == 0)
			return 0;
		for (int s = 0; s < 4; s++)
			if (!W_CSSLayoutValueInPx(a[box[count - 1][s]], s % 2 ? w : h, &in[s]))
				return 0;
		SXPathRectangle(path, r[0] + in[W_CSSLeft], r[1] + in[W_CSSTop], w - in[W_CSSLeft] - in[W_CSSRight],
				h - in[W_CSSTop] - in[W_CSSBottom]);
		return 1;
	}
	return 0;
}

int W_CSSClipped(const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_ClipPath);

	return v->count > 0 && !(v->count == 1 && isWord(&v->items[0], "none"));
}

int W_CSSClipPath(const W_CSSBox *box, SXPath *path, SXFillRule *rule)
{
	const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_ClipPath);
	const W_CSSValue *shape = NULL, *reference = NULL;
	double r[4];

	*rule = SXFillNonZero;
	if (!W_CSSClipped(box->style))
		return 0;
	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *one = &v->items[i];

		if (one->type == W_CSSFunction && shape == NULL)
			shape = one;
		else if (one->type == W_CSSIdent && reference == NULL)
			reference = one;
		else if (one->type != W_CSSWhitespace)
			return 0;
	}
	if (!referenceBox(box, reference, r))
		return 0;
	if (shape == NULL) {
		SXPathRectangle(path, r[0], r[1], r[2], r[3]);
		return 1;
	}
	return shapePath(shape, r, path, rule);
}
