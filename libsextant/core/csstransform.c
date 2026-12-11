/*
 * csstransform.c -- the transforms of CSS (CSS Transforms 1 and 2)
 *
 * transform, translate, rotate and scale, as computed, made into the
 * matrix that maps a box's coordinates to its parent's: the functions
 * of transform composed left to right (Transforms 1, 7), after the
 * individual properties in the order translate, rotate, scale
 * (Transforms 2, 6), all about the transform-origin (Transforms 1, 6),
 * a point of the border box, its reference box.
 *
 * The 3D functions are composed in 4x4 and flattened (Transforms 2,
 * 4: a flat rendering context): what is left is where the plane z = 0
 * lands, without perspective, which only moves points off that plane.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "csslayoutP.h"

#include <math.h>
#include <string.h>
#include <strings.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* a 4x4 matrix for column vectors, m[row][column] */
typedef struct {
	double m[4][4];
} Matrix;

static Matrix identity(void)
{
	Matrix r;

	memset(&r, 0, sizeof(r));
	for (int i = 0; i < 4; i++)
		r.m[i][i] = 1;
	return r;
}

/* a then b: b applied first */
static Matrix multiply(const Matrix *a, const Matrix *b)
{
	Matrix r;

	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++) {
			double s = 0;

			for (int k = 0; k < 4; k++)
				s += a->m[i][k] * b->m[k][j];
			r.m[i][j] = s;
		}
	return r;
}

static void then(Matrix *total, const Matrix *next)
{
	*total = multiply(total, next);
}

static Matrix translation(double x, double y, double z)
{
	Matrix r = identity();

	r.m[0][3] = x;
	r.m[1][3] = y;
	r.m[2][3] = z;
	return r;
}

static Matrix scaling(double x, double y, double z)
{
	Matrix r = identity();

	r.m[0][0] = x;
	r.m[1][1] = y;
	r.m[2][2] = z;
	return r;
}

/* about the axis (x, y, z), by radians (Transforms 2, 12: rotate3d()); a zero axis does not rotate */
static Matrix rotation(double x, double y, double z, double a)
{
	Matrix r = identity();
	double length = sqrt(x * x + y * y + z * z), c = cos(a), s = sin(a), t = 1 - c;

	if (length == 0)
		return r;
	x /= length, y /= length, z /= length;
	r.m[0][0] = c + x * x * t;
	r.m[0][1] = x * y * t - z * s;
	r.m[0][2] = x * z * t + y * s;
	r.m[1][0] = y * x * t + z * s;
	r.m[1][1] = c + y * y * t;
	r.m[1][2] = y * z * t - x * s;
	r.m[2][0] = z * x * t - y * s;
	r.m[2][1] = z * y * t + x * s;
	r.m[2][2] = c + z * z * t;
	return r;
}

static Matrix skewing(double ax, double ay)
{
	Matrix r = identity();

	r.m[0][1] = tan(ax);
	r.m[1][0] = tan(ay);
	return r;
}

static int isWord(const W_CSSValue *v, const char *word)
{
	return v->type == W_CSSIdent && strcasecmp(v->text, word) == 0;
}

/* the arguments of a function, commas and whitespace left out: how many, at most max */
static int argumentsOf(const W_CSSValue *function, const W_CSSValue **out, int max)
{
	int n = 0;

	for (int i = 0; i < function->values.count; i++) {
		const W_CSSValue *v = &function->values.items[i];

		if (v->type != W_CSSComma && v->type != W_CSSWhitespace && n < max)
			out[n++] = v;
	}
	return n;
}

/* an angle in radians (a zero alone counts as one) */
static int angleOf(const W_CSSValue *v, double *radians)
{
	static const struct {
		const char *unit;
		double perUnit;
	} units[] = { { "deg", M_PI / 180 }, { "rad", 1 }, { "grad", M_PI / 200 }, { "turn", 2 * M_PI } };

	if (v->type == W_CSSNumber && v->number == 0) {
		*radians = 0;
		return 1;
	}
	if (v->type != W_CSSDimension || v->text == NULL)
		return 0;
	for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++)
		if (strcasecmp(v->text, units[i].unit) == 0) {
			*radians = v->number * units[i].perUnit;
			return 1;
		}
	return 0;
}

/* a <number> or <percentage> as a factor */
static int factorOf(const W_CSSValue *v, double *factor)
{
	if (v->type == W_CSSNumber) {
		*factor = v->number;
		return 1;
	}
	if (v->type == W_CSSPercentage) {
		*factor = v->number / 100;
		return 1;
	}
	return 0;
}

static int numberOf(const W_CSSValue *v, double *n)
{
	if (v->type != W_CSSNumber)
		return 0;
	*n = v->number;
	return 1;
}

/* one transform function (Transforms 1, 13; Transforms 2, 12) for a reference box of w by h; 0 when unknown */
static int functionMatrix(const W_CSSValue *f, double w, double h, Matrix *out)
{
	const W_CSSValue *a[16];
	int n = argumentsOf(f, a, 16);
	double x = 0, y = 0, z = 0, angle = 0;
	const char *name = f->text;

	*out = identity();
	if (strcasecmp(name, "matrix") == 0) {
		double v[6];

		if (n != 6)
			return 0;
		for (int i = 0; i < 6; i++)
			if (!numberOf(a[i], &v[i]))
				return 0;
		out->m[0][0] = v[0], out->m[1][0] = v[1], out->m[0][1] = v[2], out->m[1][1] = v[3];
		out->m[0][3] = v[4], out->m[1][3] = v[5];
		return 1;
	}
	if (strcasecmp(name, "matrix3d") == 0) {
		if (n != 16)
			return 0;
		/* in columns */
		for (int i = 0; i < 16; i++)
			if (!numberOf(a[i], &out->m[i % 4][i / 4]))
				return 0;
		return 1;
	}
	if (strcasecmp(name, "translate") == 0 || strcasecmp(name, "translate3d") == 0) {
		if (n < 1 || !W_CSSLayoutValueInPx(a[0], w, &x) || (n > 1 && !W_CSSLayoutValueInPx(a[1], h, &y))
		    || (n > 2 && !W_CSSLayoutValueInPx(a[2], 0, &z)))
			return 0;
		*out = translation(x, y, z);
		return 1;
	}
	if (strcasecmp(name, "translatex") == 0 || strcasecmp(name, "translatey") == 0
	    || strcasecmp(name, "translatez") == 0) {
		char axis = (char)(name[9] | 0x20);
		double d;

		if (n != 1 || !W_CSSLayoutValueInPx(a[0], axis == 'x' ? w : axis == 'y' ? h : 0, &d))
			return 0;
		*out = translation(axis == 'x' ? d : 0, axis == 'y' ? d : 0, axis == 'z' ? d : 0);
		return 1;
	}
	if (strcasecmp(name, "scale") == 0 || strcasecmp(name, "scale3d") == 0) {
		if (n < 1 || !factorOf(a[0], &x))
			return 0;
		y = x;
		z = 1;
		if ((n > 1 && !factorOf(a[1], &y)) || (n > 2 && !factorOf(a[2], &z)))
			return 0;
		*out = scaling(x, y, z);
		return 1;
	}
	if (strcasecmp(name, "scalex") == 0 || strcasecmp(name, "scaley") == 0 || strcasecmp(name, "scalez") == 0) {
		char axis = (char)(name[5] | 0x20);
		double s;

		if (n != 1 || !factorOf(a[0], &s))
			return 0;
		*out = scaling(axis == 'x' ? s : 1, axis == 'y' ? s : 1, axis == 'z' ? s : 1);
		return 1;
	}
	if (strcasecmp(name, "rotate") == 0 || strcasecmp(name, "rotatez") == 0) {
		if (n != 1 || !angleOf(a[0], &angle))
			return 0;
		*out = rotation(0, 0, 1, angle);
		return 1;
	}
	if (strcasecmp(name, "rotatex") == 0 || strcasecmp(name, "rotatey") == 0) {
		int isX = (name[6] | 0x20) == 'x';

		if (n != 1 || !angleOf(a[0], &angle))
			return 0;
		*out = rotation(isX, !isX, 0, angle);
		return 1;
	}
	if (strcasecmp(name, "rotate3d") == 0) {
		if (n != 4 || !numberOf(a[0], &x) || !numberOf(a[1], &y) || !numberOf(a[2], &z)
		    || !angleOf(a[3], &angle))
			return 0;
		*out = rotation(x, y, z, angle);
		return 1;
	}
	if (strcasecmp(name, "skew") == 0) {
		if (n < 1 || !angleOf(a[0], &x) || (n > 1 && !angleOf(a[1], &y)))
			return 0;
		*out = skewing(x, y);
		return 1;
	}
	if (strcasecmp(name, "skewx") == 0 || strcasecmp(name, "skewy") == 0) {
		if (n != 1 || !angleOf(a[0], &angle))
			return 0;
		*out = (name[4] | 0x20) == 'x' ? skewing(angle, 0) : skewing(0, angle);
		return 1;
	}
	/* perspective() only moves what is off the plane z = 0 */
	return strcasecmp(name, "perspective") == 0;
}

static int isNone(const W_CSSValueList *v)
{
	return v->count == 0 || (v->count == 1 && isWord(&v->items[0], "none"));
}

/* the values of a list, whitespace left out */
static int itemsOf(const W_CSSValueList *v, const W_CSSValue **out, int max)
{
	int n = 0;

	for (int i = 0; i < v->count; i++)
		if (v->items[i].type != W_CSSWhitespace && n < max)
			out[n++] = &v->items[i];
	return n;
}

/* the individual properties (Transforms 2, 5): translate, then rotate, then scale */
static int individual(const W_CSSStyle *style, double w, double h, Matrix *total)
{
	const W_CSSValueList *t = W_CSSLayoutValue(style, W_CSSP_Translate), *r = W_CSSLayoutValue(style, W_CSSP_Rotate),
	    *s = W_CSSLayoutValue(style, W_CSSP_Scale);
	const W_CSSValue *a[4];
	int n, any = 0;

	if (!isNone(t)) {
		double x = 0, y = 0, z = 0;

		n = itemsOf(t, a, 4);
		if (n >= 1 && W_CSSLayoutValueInPx(a[0], w, &x) && (n < 2 || W_CSSLayoutValueInPx(a[1], h, &y))
		    && (n < 3 || W_CSSLayoutValueInPx(a[2], 0, &z))) {
			Matrix m = translation(x, y, z);

			then(total, &m);
		}
		any = 1;
	}
	if (!isNone(r)) {
		double axis[3] = { 0, 0, 1 }, angle = 0;
		int numbers = 0, ok = 1;

		n = itemsOf(r, a, 4);
		/* an angle, and an axis: x, y, z or three numbers */
		for (int i = 0; i < n; i++) {
			if (isWord(a[i], "x") || isWord(a[i], "y") || isWord(a[i], "z")) {
				char c = (char)(a[i]->text[0] | 0x20);

				axis[0] = c == 'x', axis[1] = c == 'y', axis[2] = c == 'z';
			} else if (a[i]->type == W_CSSNumber && n == 4 && numbers < 3) {
				axis[numbers++] = a[i]->number;
			} else if (!angleOf(a[i], &angle)) {
				ok = 0;
			}
		}
		if (ok) {
			Matrix m = rotation(axis[0], axis[1], axis[2], angle);

			then(total, &m);
		}
		any = 1;
	}
	if (!isNone(s)) {
		double f[3] = { 1, 1, 1 };

		n = itemsOf(s, a, 3);
		if (n >= 1 && factorOf(a[0], &f[0]) && (n < 2 || factorOf(a[1], &f[1])) && (n < 3 || factorOf(a[2], &f[2]))) {
			Matrix m;

			if (n == 1)
				f[1] = f[0];
			m = scaling(f[0], f[1], f[2]);
			then(total, &m);
		}
		any = 1;
	}
	return any;
}

static int horizontalWord(const W_CSSValue *v)
{
	return isWord(v, "left") || isWord(v, "right");
}

static int verticalWord(const W_CSSValue *v)
{
	return isWord(v, "top") || isWord(v, "bottom");
}

/* one coordinate of the origin: a keyword's share of size, or a length-percentage of it */
static double originAt(const W_CSSValue *v, double size)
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

/* the transform-origin (Transforms 1, 6) in the reference box of w by h */
static void originOf(const W_CSSStyle *style, double w, double h, double *x, double *y)
{
	const W_CSSValue *a[3];
	int n = itemsOf(W_CSSLayoutValue(style, W_CSSP_TransformOrigin), a, 3);

	*x = w / 2;
	*y = h / 2;
	if (n == 1) {
		if (verticalWord(a[0]))
			*y = originAt(a[0], h);
		else
			*x = originAt(a[0], w);
	} else if (n >= 2) {
		const W_CSSValue *first = a[0], *second = a[1];

		if (verticalWord(first) || horizontalWord(second)) {
			first = a[1];
			second = a[0];
		}
		*x = originAt(first, w);
		*y = originAt(second, h);
	}
}

int W_CSSTransformed(const W_CSSStyle *style)
{
	return !isNone(W_CSSLayoutValue(style, W_CSSP_Transform)) || !isNone(W_CSSLayoutValue(style, W_CSSP_Translate))
	    || !isNone(W_CSSLayoutValue(style, W_CSSP_Rotate)) || !isNone(W_CSSLayoutValue(style, W_CSSP_Scale));
}

int W_CSSTransformMatrix(const W_CSSStyle *style, double x, double y, double w, double h, SXMatrix *out)
{
	const W_CSSValueList *t = W_CSSLayoutValue(style, W_CSSP_Transform);
	Matrix total = identity(), m;
	double ox, oy;
	int any = individual(style, w, h, &total);

	if (!isNone(t)) {
		any = 1;
		for (int i = 0; i < t->count; i++) {
			const W_CSSValue *f = &t->items[i];

			if (f->type == W_CSSWhitespace)
				continue;
			if (f->type != W_CSSFunction || !functionMatrix(f, w, h, &m))
				return 0;	/* not a transform list: none */
			then(&total, &m);
		}
	}
	if (!any)
		return 0;
	originOf(style, w, h, &ox, &oy);
	m = translation(x + ox, y + oy, 0);
	total = multiply(&m, &total);
	m = translation(-(x + ox), -(y + oy), 0);
	then(&total, &m);
	/* flattened: where the plane z = 0 goes */
	out->a = total.m[0][0];
	out->b = total.m[1][0];
	out->c = total.m[0][1];
	out->d = total.m[1][1];
	out->e = total.m[0][3];
	out->f = total.m[1][3];
	return 1;
}
