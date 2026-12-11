/*
 * cssfilter.c -- the filter functions of CSS (Filter Effects 1, 13)
 *
 * filter, as computed, made into the steps a device filters a group
 * with (SXFilter): grayscale(), sepia(), saturate(), hue-rotate(),
 * invert(), opacity(), brightness() and contrast() as the color
 * matrices of their equivalents (13.2), blur() and drop-shadow() as a
 * Gaussian blur and a shadow. The matrices act on sRGB values.
 *
 * Not drawn: url() filters (an SVG filter element): a list holding one
 * is no filter here.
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

static int isWord(const W_CSSValue *v, const char *word)
{
	return v->type == W_CSSIdent && strcasecmp(v->text, word) == 0;
}

/* the arguments of a function, whitespace and commas left out */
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

/* a <number> or <percentage> amount, def when left out; 0 when it is neither */
static int amountOf(const W_CSSValue *const *a, int n, double def, double *amount)
{
	if (n == 0) {
		*amount = def;
		return 1;
	}
	if (n != 1)
		return 0;
	if (a[0]->type == W_CSSNumber)
		*amount = a[0]->number;
	else if (a[0]->type == W_CSSPercentage)
		*amount = a[0]->number / 100;
	else
		return 0;
	return *amount >= 0;
}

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

/* a matrix acting on r, g, b by the 3x3 m, alpha kept, offset o added to r, g and b */
static void colorStep(SXFilter *f, const double m[9], double o)
{
	memset(f, 0, sizeof(*f));
	f->kind = SXFilterColorMatrix;
	for (int row = 0; row < 3; row++) {
		for (int c = 0; c < 3; c++)
			f->matrix[row * 5 + c] = m[row * 3 + c];
		f->matrix[row * 5 + 4] = o;
	}
	f->matrix[18] = 1;
}

/* the step of one filter function; 0 when it is none this draws */
static int functionStep(const W_CSSLayout *l, const W_CSSStyle *style, const W_CSSValue *fn, SXFilter *f)
{
	const W_CSSValue *a[4];
	int n = argumentsOf(fn, a, 4);
	const char *name = fn->text;
	double s = 1;

	if (strcasecmp(name, "grayscale") == 0 || strcasecmp(name, "sepia") == 0 || strcasecmp(name, "invert") == 0
	    || strcasecmp(name, "opacity") == 0) {
		if (!amountOf(a, n, 1, &s))
			return 0;
		s = fmin(s, 1);
	} else if (strcasecmp(name, "brightness") == 0 || strcasecmp(name, "contrast") == 0
		   || strcasecmp(name, "saturate") == 0) {
		if (!amountOf(a, n, 1, &s))
			return 0;
	}
	if (strcasecmp(name, "grayscale") == 0) {
		double k = 1 - s, m[9] = { 0.2126 + 0.7874 * k, 0.7152 - 0.7152 * k, 0.0722 - 0.0722 * k,
					   0.2126 - 0.2126 * k, 0.7152 + 0.2848 * k, 0.0722 - 0.0722 * k,
					   0.2126 - 0.2126 * k, 0.7152 - 0.7152 * k, 0.0722 + 0.9278 * k };

		colorStep(f, m, 0);
	} else if (strcasecmp(name, "sepia") == 0) {
		double k = 1 - s, m[9] = { 0.393 + 0.607 * k, 0.769 - 0.769 * k, 0.189 - 0.189 * k,
					   0.349 - 0.349 * k, 0.686 + 0.314 * k, 0.168 - 0.168 * k,
					   0.272 - 0.272 * k, 0.534 - 0.534 * k, 0.131 + 0.869 * k };

		colorStep(f, m, 0);
	} else if (strcasecmp(name, "saturate") == 0) {
		double m[9] = { 0.213 + 0.787 * s, 0.715 - 0.715 * s, 0.072 - 0.072 * s,
				0.213 - 0.213 * s, 0.715 + 0.285 * s, 0.072 - 0.072 * s,
				0.213 - 0.213 * s, 0.715 - 0.715 * s, 0.072 + 0.928 * s };

		colorStep(f, m, 0);
	} else if (strcasecmp(name, "hue-rotate") == 0) {
		double t = 0, c, si;

		if (n > 1 || (n == 1 && !angleOf(a[0], &t)))
			return 0;
		c = cos(t), si = sin(t);
		{
			double m[9] = { 0.213 + c * 0.787 - si * 0.213, 0.715 - c * 0.715 - si * 0.715,
					0.072 - c * 0.072 + si * 0.928, 0.213 - c * 0.213 + si * 0.143,
					0.715 + c * 0.285 + si * 0.140, 0.072 - c * 0.072 - si * 0.283,
					0.213 - c * 0.213 - si * 0.787, 0.715 - c * 0.715 + si * 0.715,
					0.072 + c * 0.928 + si * 0.072 };

			colorStep(f, m, 0);
		}
	} else if (strcasecmp(name, "invert") == 0) {
		double m[9] = { 1 - 2 * s, 0, 0, 0, 1 - 2 * s, 0, 0, 0, 1 - 2 * s };

		colorStep(f, m, s);
	} else if (strcasecmp(name, "brightness") == 0) {
		double m[9] = { s, 0, 0, 0, s, 0, 0, 0, s };

		colorStep(f, m, 0);
	} else if (strcasecmp(name, "contrast") == 0) {
		double m[9] = { s, 0, 0, 0, s, 0, 0, 0, s };

		colorStep(f, m, 0.5 - 0.5 * s);
	} else if (strcasecmp(name, "opacity") == 0) {
		static const double m[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

		colorStep(f, m, 0);
		f->matrix[18] = s;
	} else if (strcasecmp(name, "blur") == 0) {
		memset(f, 0, sizeof(*f));
		f->kind = SXFilterBlur;
		if (n > 1 || (n == 1 && (!W_CSSLayoutValueInPx(a[0], 0, &f->radius) || f->radius < 0)))
			return 0;
	} else if (strcasecmp(name, "drop-shadow") == 0) {
		/* a color and two or three lengths, in either order; the color currentColor when left out */
		double lengths[3] = { 0, 0, 0 }, rgba[4];
		int count = 0, colored = 0;

		memset(f, 0, sizeof(*f));
		f->kind = SXFilterShadow;
		for (int i = 0; i < n; i++) {
			double px;

			if (count < 3 && W_CSSLayoutValueInPx(a[i], 0, &px)) {
				lengths[count++] = px;
			} else {
				W_CSSValueList one = { (W_CSSValue *)a[i], 1, 1 };

				if (colored || !W_CSSLayoutValueColor(l, style, &one, rgba))
					return 0;
				colored = 1;
			}
		}
		if (count < 2 || lengths[2] < 0)
			return 0;
		if (!colored && !W_CSSLayoutColor(l, style, W_CSSP_Color, rgba))
			rgba[0] = rgba[1] = rgba[2] = 0, rgba[3] = 1;
		f->dx = lengths[0];
		f->dy = lengths[1];
		/* the blur radius is twice the standard deviation (13.2, drop-shadow()) */
		f->radius = lengths[2] / 2;
		f->color = (SXColor) { (float)rgba[0], (float)rgba[1], (float)rgba[2], (float)rgba[3] };
	} else {
		return 0;
	}
	return 1;
}

int W_CSSFiltered(const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_Filter);

	return v->count > 0 && !(v->count == 1 && isWord(&v->items[0], "none"));
}

int W_CSSFilterSteps(const W_CSSLayout *l, const W_CSSStyle *style, SXFilter *steps, int max)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_Filter);
	int n = 0;

	if (!W_CSSFiltered(style))
		return 0;
	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *fn = &v->items[i];

		if (fn->type == W_CSSWhitespace)
			continue;
		if (fn->type != W_CSSFunction || n == max || !functionStep(l, style, fn, &steps[n]))
			return 0;
		n++;
	}
	return n;
}
