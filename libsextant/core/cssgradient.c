/*
 * cssgradient.c -- the gradient images of CSS (CSS Images 3, 3)
 *
 * linear-gradient(), radial-gradient() and their repeating forms, as
 * computed, made into the gradients the devices paint (pathP.h) for a
 * box of a size: the gradient line or ray placed and sized (3.1.1,
 * 3.2.2), the color stops' positions fixed up (3.5.3), stops outside the
 * line by moving its ends, a repeating one's stops rotated to start at
 * its ends. An ellipse is a circle scaled along y.
 *
 * Not drawn: conic-gradient() (no device gradient of its kind); color
 * interpolation hints (the stops on either side meet halfway).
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
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

/* a stop as the value gives it, its position in px along the line or ray */
typedef struct {
	double rgba[4];
	double position;
	int positioned;
} Stop;

static int isWord(const W_CSSValue *v, const char *word)
{
	return v->type == W_CSSIdent && strcasecmp(v->text, word) == 0;
}

/* the arguments of a function split at its commas, whitespace left out: group g's items, how many */
static int argument(const W_CSSValue *function, int g, const W_CSSValue **out, int max)
{
	int at = 0, n = 0;

	for (int i = 0; i < function->values.count; i++) {
		const W_CSSValue *v = &function->values.items[i];

		if (v->type == W_CSSComma)
			at++;
		else if (at == g && v->type != W_CSSWhitespace && n < max)
			out[n++] = v;
	}
	return n;
}

static int arguments(const W_CSSValue *function)
{
	int groups = 1;

	for (int i = 0; i < function->values.count; i++)
		groups += function->values.items[i].type == W_CSSComma;
	return groups;
}

/* an angle in radians; 0 when it is none */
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

/*
 * The stops from argument first on (3.5.3): a color and up to two
 * positions each (two: two stops), percentages of length; a lone
 * position (a hint) left out. Then the fix-up: the first at 0 and the
 * last at length when not given, none before the one before it, the
 * ones not given spread evenly between their neighbors.
 */
static int readStops(const W_CSSLayout *l, const W_CSSStyle *style, const W_CSSValue *function, int first,
		     double length, Stop *stops, int max)
{
	int n = 0, groups = arguments(function);
	double highest;

	for (int g = first; g < groups; g++) {
		const W_CSSValue *v[3];
		int count = argument(function, g, v, 3);
		W_CSSValueList color = { 0 };
		double rgba[4];

		if (count == 0)
			return 0;
		color.items = (W_CSSValue *)v[0];
		color.count = 1;
		if (!W_CSSLayoutValueColor(l, style, &color, rgba)) {
			double px;

			/* a hint between two stops */
			if (count == 1 && W_CSSLayoutValueInPx(v[0], length, &px) && g > first && g + 1 < groups)
				continue;
			return 0;
		}
		for (int k = 0; k < (count > 1 ? count - 1 : 1) && n < max; k++, n++) {
			memcpy(stops[n].rgba, rgba, sizeof(rgba));
			stops[n].positioned = count > 1 && W_CSSLayoutValueInPx(v[1 + k], length, &stops[n].position);
		}
	}
	if (n == 0)
		return 0;
	if (!stops[0].positioned)
		stops[0].position = 0, stops[0].positioned = 1;
	if (!stops[n - 1].positioned)
		stops[n - 1].position = length, stops[n - 1].positioned = 1;
	highest = stops[0].position;
	for (int i = 1; i < n; i++)
		if (stops[i].positioned) {
			if (stops[i].position < highest)
				stops[i].position = highest;
			highest = stops[i].position;
		}
	for (int i = 1; i < n; i++)
		if (!stops[i].positioned) {
			int j = i;

			while (!stops[j].positioned)
				j++;
			for (int k = i; k < j; k++) {
				stops[k].position = stops[i - 1].position
				    + (stops[j].position - stops[i - 1].position) * (k - i + 1) / (j - i + 1);
				stops[k].positioned = 1;
			}
			i = j;
		}
	return n;
}

static SX_Color colorOf(const double rgba[4])
{
	SX_Color c = { (float)rgba[0], (float)rgba[1], (float)rgba[2], (float)rgba[3] };

	return c;
}

/* the color the stops give at a position (between the two around it) */
static void colorAt(const Stop *s, int n, double position, double rgba[4])
{
	int i = 0;

	while (i + 1 < n && s[i + 1].position <= position)
		i++;
	if (i + 1 >= n || position <= s[i].position) {
		memcpy(rgba, s[i].rgba, sizeof(double) * 4);
		return;
	}
	for (int c = 0; c < 4; c++) {
		double t = (position - s[i].position) / (s[i + 1].position - s[i].position);

		rgba[c] = s[i].rgba[c] + (s[i + 1].rgba[c] - s[i].rgba[c]) * t;
	}
}

static void addStop(SX_Gradient *g, double offset, const double rgba[4])
{
	if (g->stopCount < SX_GRADIENT_STOPS_MAX) {
		g->stops[g->stopCount].offset = fmin(1, fmax(0, offset));
		g->stops[g->stopCount].color = colorOf(rgba);
		g->stopCount++;
	}
}

/*
 * The stops of a repeating gradient made one period from 0 to the
 * period, those past the period wrapped round to its start, for a ray
 * that cannot start elsewhere
 */
static void rotateStops(const Stop *s, int n, double period, SX_Gradient *g)
{
	double shift = floor(s[0].position / period) * period, rgba[4];
	Stop moved[SX_GRADIENT_STOPS_MAX];

	for (int i = 0; i < n; i++) {
		moved[i] = s[i];
		moved[i].position -= shift;
	}
	colorAt(moved, n, period, rgba);
	addStop(g, 0, rgba);
	for (int i = 0; i < n; i++)
		if (moved[i].position > period)
			addStop(g, (moved[i].position - period) / period, moved[i].rgba);
	for (int i = 0; i < n; i++)
		if (moved[i].position <= period)
			addStop(g, moved[i].position / period, moved[i].rgba);
	addStop(g, 1, rgba);
}

/* the stops between first and last on the line, as offsets 0 to 1 */
static void lineStops(const Stop *s, int n, SX_Gradient *g)
{
	double first = s[0].position, span = s[n - 1].position - first;

	for (int i = 0; i < n; i++)
		addStop(g, span > 0 ? (s[i].position - first) / span : i == n - 1, s[i].rgba);
}

/* the size of a radial gradient's ending shape (3.2.2): rx and ry; 0 when the value is not one */
static int radialSize(const W_CSSValue *const *v, int n, double cx, double cy, double w, double h, double *rx,
		      double *ry)
{
	double sideX = fmin(cx, w - cx), sideY = fmin(cy, h - cy);
	double farX = fmax(cx, w - cx), farY = fmax(cy, h - cy);
	const char *extent = "farthest-corner";
	int circle = 0, ellipse = 0, lengths = 0;
	const W_CSSValue *length[2] = { NULL, NULL };

	for (int i = 0; i < n; i++) {
		if (isWord(v[i], "circle"))
			circle = 1;
		else if (isWord(v[i], "ellipse"))
			ellipse = 1;
		else if (v[i]->type == W_CSSIdent)
			extent = v[i]->text;
		else if (lengths < 2)
			length[lengths++] = v[i];
		else
			return 0;
	}
	if (strcasecmp(extent, "closest-side") != 0 && strcasecmp(extent, "farthest-side") != 0
	    && strcasecmp(extent, "closest-corner") != 0 && strcasecmp(extent, "farthest-corner") != 0)
		return 0;
	if (lengths == 1 && !ellipse)
		circle = 1;
	if (lengths > 0) {
		if (!W_CSSLayoutValueInPx(length[0], w, rx) || *rx < 0)
			return 0;
		*ry = *rx;
		if (lengths == 2 && (!W_CSSLayoutValueInPx(length[1], h, ry) || *ry < 0))
			return 0;
		return 1;
	}
	if (circle) {
		if (strcasecmp(extent, "closest-side") == 0)
			*rx = fmin(sideX, sideY);
		else if (strcasecmp(extent, "farthest-side") == 0)
			*rx = fmax(farX, farY);
		else if (strcasecmp(extent, "closest-corner") == 0)
			*rx = hypot(sideX, sideY);
		else
			*rx = hypot(farX, farY);
		*ry = *rx;
		return 1;
	}
	/* an ellipse: its sides' ratio, through the corner for the corner keywords */
	if (strcasecmp(extent, "closest-side") == 0)
		*rx = sideX, *ry = sideY;
	else if (strcasecmp(extent, "farthest-side") == 0)
		*rx = farX, *ry = farY;
	else if (strcasecmp(extent, "closest-corner") == 0)
		*rx = sideX * M_SQRT2, *ry = sideY * M_SQRT2;
	else
		*rx = farX * M_SQRT2, *ry = farY * M_SQRT2;
	return 1;
}

static int startWord(const W_CSSValue *v)
{
	return isWord(v, "left") || isWord(v, "top");
}

static int endWord(const W_CSSValue *v)
{
	return isWord(v, "right") || isWord(v, "bottom");
}

static int verticalWord(const W_CSSValue *v)
{
	return isWord(v, "top") || isWord(v, "bottom");
}

/* along an axis of the box: a keyword, a keyword and an offset, an offset */
static double axisAt(const W_CSSValue *const *part, int count, double size)
{
	double px = 0;

	if (count == 0 || isWord(part[0], "center"))
		return size / 2;
	if (count == 2 && W_CSSLayoutValueInPx(part[1], size, &px))
		return endWord(part[0]) ? size - px : px;
	if (startWord(part[0]))
		return 0;
	if (endWord(part[0]))
		return size;
	return W_CSSLayoutValueInPx(part[0], size, &px) ? px : size / 2;
}

/* the center "at <position>" gives (Values 4, 9.2) in a box */
static void centerOf(const W_CSSValue *const *v, int n, double w, double h, double *cx, double *cy)
{
	const W_CSSValue *const *px = NULL, *const *py = NULL;
	int nx = 0, ny = 0;

	if (n == 1) {
		if (verticalWord(v[0]))
			py = v, ny = 1;
		else
			px = v, nx = 1;
	} else if (n == 2) {
		int swap = verticalWord(v[0]) || isWord(v[1], "left") || isWord(v[1], "right");

		px = v + swap, nx = 1;
		py = v + !swap, ny = 1;
	} else if (n == 4) {
		int swap = verticalWord(v[0]);

		px = v + 2 * swap, nx = 2;
		py = v + 2 * !swap, ny = 2;
	}
	*cx = axisAt(px, nx, w);
	*cy = axisAt(py, ny, h);
}

int W_CSSGradient(const W_CSSLayout *l, const W_CSSStyle *style, const W_CSSValue *image, double w, double h,
		  SX_Gradient *g, SX_Matrix *toBox, double solid[4])
{
	Stop stops[SX_GRADIENT_STOPS_MAX];
	const W_CSSValue *v[8];
	int repeating, radial, n, first = 1, count;
	double length;

	if (image->type != W_CSSFunction || w <= 0 || h <= 0)
		return 0;
	repeating = strncasecmp(image->text, "repeating-", 10) == 0;
	radial = strcasecmp(image->text + (repeating ? 10 : 0), "radial-gradient") == 0;
	if (!radial && strcasecmp(image->text + (repeating ? 10 : 0), "linear-gradient") != 0)
		return 0;
	memset(g, 0, sizeof(*g));
	*toBox = SX_IdentityMatrix;
	g->spread = repeating ? SX_SpreadRepeat : SX_SpreadPad;
	count = argument(image, 0, v, 8);

	if (!radial) {
		/* the gradient line (3.1.1): through the center, as long as the box seen along its angle */
		double angle = M_PI, dx, dy;

		if (count >= 2 && isWord(v[0], "to")) {
			double sx = 0, sy = 0;

			for (int i = 1; i < count; i++) {
				if (isWord(v[i], "left") || isWord(v[i], "right"))
					sx = isWord(v[i], "right") ? 1 : -1;
				else if (isWord(v[i], "top") || isWord(v[i], "bottom"))
					sy = isWord(v[i], "bottom") ? 1 : -1;
			}
			/* a corner: the line at a right angle to the diagonal between the two corners beside it */
			angle = sx && sy ? atan2(sx * h, -sy * w) : atan2(sx, -sy);
		} else if (count == 1 && angleOf(v[0], &angle)) {
			/* angle */
		} else {
			first = 0;
		}
		dx = sin(angle), dy = -cos(angle);
		length = fabs(w * dx) + fabs(h * dy);
		n = readStops(l, style, image, first, length, stops, SX_GRADIENT_STOPS_MAX);
		if (n == 0)
			return 0;
		{
			double sx = w / 2 - dx * length / 2, sy = h / 2 - dy * length / 2;
			double a = stops[0].position, b = stops[n - 1].position;

			if (repeating && b - a <= 0) {
				/* no period: its colors averaged (3.4) */
				memset(solid, 0, sizeof(double) * 4);
				for (int i = 0; i < n; i++)
					for (int c = 0; c < 4; c++)
						solid[c] += stops[i].rgba[c] / n;
				return 2;
			}
			if (b - a <= 0)
				b = a + 1e-6;
			g->x1 = sx + dx * a, g->y1 = sy + dy * a;
			g->x2 = sx + dx * b, g->y2 = sy + dy * b;
			lineStops(stops, n, g);
		}
		return 1;
	}

	{
		/* the ending shape (3.2): [shape || size] [at <position>] */
		double cx = w / 2, cy = h / 2, rx, ry;
		int at = count;

		for (int i = 0; i < count; i++)
			if (isWord(v[i], "at"))
				at = i;
		if (at < count)
			centerOf(v + at + 1, count - at - 1, w, h, &cx, &cy);
		if (count > 0 && !radialSize(v, at, cx, cy, w, h, &rx, &ry)) {
			first = 0;
			cx = w / 2, cy = h / 2;
			radialSize(v, 0, cx, cy, w, h, &rx, &ry);
		} else if (count == 0) {
			first = 0;
			radialSize(v, 0, cx, cy, w, h, &rx, &ry);
		}
		n = readStops(l, style, image, first, rx, stops, SX_GRADIENT_STOPS_MAX);
		if (n == 0)
			return 0;
		if (rx <= 0 || ry <= 0 || (repeating && stops[n - 1].position - stops[0].position <= 0)) {
			/* nothing to spread over: the last color (3.2.3, degenerate), or the average */
			memcpy(solid, stops[n - 1].rgba, sizeof(double) * 4);
			if (repeating) {
				memset(solid, 0, sizeof(double) * 4);
				for (int i = 0; i < n; i++)
					for (int c = 0; c < 4; c++)
						solid[c] += stops[i].rgba[c] / n;
			}
			return 2;
		}
		/* stops before the center are not on the ray: from its start on */
		for (int i = 0; i < n && !repeating; i++)
			if (stops[i].position < 0) {
				double rgba[4];

				colorAt(stops, n, 0, rgba);
				memcpy(stops[i].rgba, rgba, sizeof(rgba));
				stops[i].position = 0;
			}
		g->radial = 1;
		g->cx = g->fx = cx;
		g->cy = g->fy = cy;
		if (repeating) {
			g->r = stops[n - 1].position - stops[0].position;
			rotateStops(stops, n, g->r, g);
		} else {
			double last = stops[n - 1].position;

			g->r = last > 0 ? last : 1e-6;
			for (int i = 0; i < n; i++)
				addStop(g, stops[i].position / g->r, stops[i].rgba);
		}
		/* an ellipse: the circle of radius rx scaled along y about the center */
		toBox->d = ry / rx;
		toBox->f = cy - cy * ry / rx;
		return 1;
	}
}
