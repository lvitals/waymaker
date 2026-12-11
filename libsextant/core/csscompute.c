/*
 * csscompute.c -- computed values: canonical units, relative lengths,
 * math functions, colors (CSS Values and Units 4, 4.4 and 10; CSS Color
 * 4, 15)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csscomputeP.h"
#include "csscolorP.h"
#include "cssgrammarP.h"
#include "domP.h"

#include "webbaseP.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif

#define MAX_DEPTH 32

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int sameName(const char *a, const char *b)
{
	while (*a && lowerASCII((unsigned char)*a) == lowerASCII((unsigned char)*b)) {
		a++;
		b++;
	}
	return *a == 0 && *b == 0;
}

/* ------------------------------------------------------------------ */
/* Lengths (Values 4, 6)                                              */
/* ------------------------------------------------------------------ */

int W_CSSLengthInPx(const W_CSSComputeContext *x, double n, const char *unit, double *px)
{
	const char *canonical;
	double factor;
	int kind = W_CSSUnitInfo(unit, &canonical, &factor);
	double vw = x->viewportWidth / 100, vh = x->viewportHeight / 100;
	double cw = x->containerWidth / 100, ch = x->containerHeight / 100;
	const char *u = unit;

	if (kind == 1) {
		if (strcmp(canonical, "px") != 0)
			return 0;
		*px = n * factor;
		return 1;
	}
	if (kind != 2)
		return 0;
	/* the small, large and dynamic viewports are one */
	if ((lowerASCII((unsigned char)u[0]) == 's' || lowerASCII((unsigned char)u[0]) == 'l'
	     || lowerASCII((unsigned char)u[0]) == 'd') && lowerASCII((unsigned char)u[1]) == 'v')
		u++;
	if (sameName(u, "em"))
		*px = n * x->fontSize;
	else if (sameName(u, "rem"))
		*px = n * x->rootFontSize;
	else if (sameName(u, "ex"))
		*px = n * x->ex * x->fontSize;
	else if (sameName(u, "rex"))
		*px = n * x->rootEx * x->rootFontSize;
	else if (sameName(u, "cap"))
		*px = n * x->cap * x->fontSize;
	else if (sameName(u, "rcap"))
		*px = n * x->rootCap * x->rootFontSize;
	else if (sameName(u, "ch"))
		*px = n * x->ch * x->fontSize;
	else if (sameName(u, "rch"))
		*px = n * x->rootCh * x->rootFontSize;
	else if (sameName(u, "ic"))
		*px = n * x->ic * x->fontSize;
	else if (sameName(u, "ric"))
		*px = n * x->rootIc * x->rootFontSize;
	else if (sameName(u, "lh"))
		*px = n * x->lineHeight;
	else if (sameName(u, "rlh"))
		*px = n * x->rootLineHeight;
	else if (sameName(u, "vw"))
		*px = n * vw;
	else if (sameName(u, "vh"))
		*px = n * vh;
	else if (sameName(u, "vi"))
		*px = n * (x->vertical ? vh : vw);
	else if (sameName(u, "vb"))
		*px = n * (x->vertical ? vw : vh);
	else if (sameName(u, "vmin"))
		*px = n * fmin(vw, vh);
	else if (sameName(u, "vmax"))
		*px = n * fmax(vw, vh);
	else if (sameName(u, "cqw"))
		*px = n * cw;
	else if (sameName(u, "cqh"))
		*px = n * ch;
	else if (sameName(u, "cqi"))
		*px = n * (x->vertical ? ch : cw);
	else if (sameName(u, "cqb"))
		*px = n * (x->vertical ? cw : ch);
	else if (sameName(u, "cqmin"))
		*px = n * fmin(cw, ch);
	else if (sameName(u, "cqmax"))
		*px = n * fmax(cw, ch);
	else
		return 0;
	return 1;
}

/* ------------------------------------------------------------------ */
/* Math functions (Values 4, 10)                                      */
/* ------------------------------------------------------------------ */

/* a sum of terms, one per canonical unit: what a calculation is once its values are known (10.9's types) */
enum { SlotNumber, SlotPercent, SlotDb, SlotDeg, SlotDppx, SlotFr, SlotHz, SlotPx, SlotS, SlotSt, SlotCount };

/* after the number and the percentage, by unit in ASCII order (CSSOM's order of a sum's terms) */
static const char *const slotUnits[SlotCount] = { "", "%", "db", "deg", "dppx", "fr", "hz", "px", "s", "st" };

typedef struct {
	double v[SlotCount];
	unsigned used;
} Sum;

typedef struct {
	const W_CSSComputeContext *x;
	const W_CSSValue **items;
	int count, i;
	int depth;
} Expr;

static int evalFunction(const W_CSSComputeContext *x, const W_CSSValue *f, Sum *out, int depth);

static int slotOfUnit(const char *canonical)
{
	for (int s = SlotDb; s < SlotCount; s++)
		if (strcmp(slotUnits[s], canonical) == 0)
			return s;
	return -1;
}

static void setOne(Sum *s, int slot, double v)
{
	memset(s, 0, sizeof(*s));
	s->v[slot] = v;
	s->used = 1u << slot;
}

/* the one slot a sum is in, -1 when it has several (or none) */
static int single(const Sum *s)
{
	for (int k = 0; k < SlotCount; k++)
		if (s->used == 1u << k)
			return k;
	return -1;
}

static int isDelim(const W_CSSValue *v, unsigned c)
{
	return v->type == W_CSSDelim && v->delim == c;
}

static int isMath(const char *name)
{
	static const char *const names[] = {
		"calc", "min", "max", "clamp", "round", "mod", "rem", "sin", "cos", "tan", "asin", "acos", "atan",
		"atan2", "pow", "sqrt", "hypot", "log", "exp", "abs", "sign", "sibling-index", "sibling-count",
	};

	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
		if (sameName(name, names[i]))
			return 1;
	return 0;
}

static int evalSum(Expr *e, Sum *out);

/* a value of a calculation: a number, a dimension, a percentage, a constant, ( ... ), a math function */
static int evalValue(Expr *e, Sum *out)
{
	const W_CSSValue *v;

	if (e->i >= e->count)
		return 0;
	v = e->items[e->i++];
	switch (v->type) {
	case W_CSSNumber:
		setOne(out, SlotNumber, v->number);
		return 1;
	case W_CSSPercentage:
		if (e->x->percentBasis > 0)
			setOne(out, SlotPx, v->number / 100 * e->x->percentBasis);
		else
			setOne(out, SlotPercent, v->number);
		return 1;
	case W_CSSDimension: {
		const char *canonical;
		double factor, px;
		int kind = W_CSSUnitInfo(v->text, &canonical, &factor);

		if (kind == 1) {
			setOne(out, slotOfUnit(canonical), v->number * factor);
			return slotOfUnit(canonical) >= 0;
		}
		if (kind == 2 && W_CSSLengthInPx(e->x, v->number, v->text, &px)) {
			setOne(out, SlotPx, px);
			return 1;
		}
		return 0;
	}
	case W_CSSIdent:
		if (sameName(v->text, "e"))
			setOne(out, SlotNumber, M_E);
		else if (sameName(v->text, "pi"))
			setOne(out, SlotNumber, M_PI);
		else if (sameName(v->text, "infinity"))
			setOne(out, SlotNumber, INFINITY);
		else if (sameName(v->text, "-infinity"))
			setOne(out, SlotNumber, -INFINITY);
		else if (sameName(v->text, "nan"))
			setOne(out, SlotNumber, NAN);
		else
			return 0;
		return 1;
	case W_CSSBlock:
		if (v->bracket == W_CSSOpenParen) {
			Expr inner = { e->x, NULL, 0, 0, e->depth + 1 };
			int ok;

			if (inner.depth > MAX_DEPTH)
				return 0;
			inner.items = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(v->values.count + 1));
			for (int k = 0; k < v->values.count; k++)
				if (v->values.items[k].type != W_CSSWhitespace)
					inner.items[inner.count++] = &v->values.items[k];
			ok = evalSum(&inner, out) && inner.i == inner.count;
			SX_Free(inner.items);
			return ok;
		}
		return 0;
	case W_CSSFunction:
		return evalFunction(e->x, v, out, e->depth + 1);
	default:
		return 0;
	}
}

static int evalProduct(Expr *e, Sum *out)
{
	if (!evalValue(e, out))
		return 0;
	while (e->i < e->count && (isDelim(e->items[e->i], '*') || isDelim(e->items[e->i], '/'))) {
		int divide = isDelim(e->items[e->i], '/');
		Sum r;

		e->i++;
		if (!evalValue(e, &r))
			return 0;
		if (divide || out->used != 1u << SlotNumber) {
			/* x / number, x * number */
			if (r.used != 1u << SlotNumber)
				return 0;
			for (int k = 0; k < SlotCount; k++)
				out->v[k] = divide ? out->v[k] / r.v[SlotNumber] : out->v[k] * r.v[SlotNumber];
		} else {
			/* number * x */
			double n = out->v[SlotNumber];

			*out = r;
			for (int k = 0; k < SlotCount; k++)
				out->v[k] *= n;
		}
	}
	return 1;
}

static int evalSum(Expr *e, Sum *out)
{
	if (!evalProduct(e, out))
		return 0;
	while (e->i < e->count && (isDelim(e->items[e->i], '+') || isDelim(e->items[e->i], '-'))) {
		int minus = isDelim(e->items[e->i], '-');
		Sum r;

		e->i++;
		if (!evalProduct(e, &r))
			return 0;
		for (int k = 0; k < SlotCount; k++)
			out->v[k] += minus ? -r.v[k] : r.v[k];
		out->used |= r.used;
	}
	return 1;
}

/* the arguments of a function, split at commas, each a calculation */
typedef struct {
	Sum sums[64];
	const W_CSSValue *first[64];	/* an argument's first value: a keyword ("none", "nearest") */
	int lone[64];			/* ... that is all of it */
	int count;
} Args;

static int evalArgs(const W_CSSComputeContext *x, const W_CSSValueList *values, Args *a, int depth, int keywords)
{
	int i = 0;

	a->count = 0;
	for (;;) {
		Expr e = { x, NULL, 0, 0, depth };
		int start = i, ok;

		if (a->count == 64)
			return 0;
		while (i < values->count && values->items[i].type != W_CSSComma)
			i++;
		e.items = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(i - start + 1));
		for (int k = start; k < i; k++)
			if (values->items[k].type != W_CSSWhitespace)
				e.items[e.count++] = &values->items[k];
		a->first[a->count] = e.count ? e.items[0] : NULL;
		a->lone[a->count] = e.count == 1;
		if (keywords && e.count == 1 && e.items[0]->type == W_CSSIdent && !isMath(e.items[0]->text)
		    && !sameName(e.items[0]->text, "e") && !sameName(e.items[0]->text, "pi")
		    && !sameName(e.items[0]->text, "infinity") && !sameName(e.items[0]->text, "-infinity")
		    && !sameName(e.items[0]->text, "nan")) {
			memset(&a->sums[a->count], 0, sizeof(Sum));
			ok = 1;
		} else {
			ok = evalSum(&e, &a->sums[a->count]) && e.i == e.count;
		}
		SX_Free(e.items);
		if (!ok)
			return 0;
		a->count++;
		if (i >= values->count)
			return 1;
		i++;
	}
}

/* whether all the arguments (those that are not keywords) are of one slot, *slot */
static int sameSlot(const Args *a, int from, int *slot)
{
	*slot = -1;
	for (int k = from; k < a->count; k++) {
		int s;

		if (a->sums[k].used == 0)
			continue;	/* a keyword */
		s = single(&a->sums[k]);
		if (s < 0 || (*slot >= 0 && s != *slot))
			return 0;
		*slot = s;
	}
	return *slot >= 0;
}

static int isKeyword(const Args *a, int k, const char *name)
{
	return a->lone[k] && a->first[k]->type == W_CSSIdent && sameName(a->first[k]->text, name);
}

static double roundTo(const char *strategy, double a, double b)
{
	double q;

	if (b == 0 || isinf(a))
		return isinf(a) && !isinf(b) && b != 0 ? a : NAN;
	if (isinf(b))
		return strcmp(strategy, "up") == 0 ? (a > 0 ? INFINITY : a == 0 ? a : -0.0)
		       : strcmp(strategy, "down") == 0 ? (a < 0 ? -INFINITY : a == 0 ? a : 0.0)
		       : a < 0 ? -0.0 : 0.0;
	q = a / b;
	if (strcmp(strategy, "up") == 0)
		q = ceil(q);
	else if (strcmp(strategy, "down") == 0)
		q = floor(q);
	else if (strcmp(strategy, "to-zero") == 0)
		q = trunc(q);
	else
		q = floor(q + 0.5);	/* nearest: a half up */
	return q * b;
}

static int evalFunction(const W_CSSComputeContext *x, const W_CSSValue *f, Sum *out, int depth)
{
	const char *name = f->text;
	Args *a;
	int slot, ok = 0;

	if (depth > MAX_DEPTH)
		return 0;
	if (sameName(name, "sibling-index") || sameName(name, "sibling-count")) {
		int index = 0, count = 0;
		int n;

		/* the element's place among its sibling elements, and their count */
		if (x->element && x->element->parent)
			for (const W_DomNode *s = x->element->parent->first; s; s = s->next)
				if (s->type == W_DomElement) {
					count++;
					if (s == x->element)
						index = count;
				}
		n = sameName(name, "sibling-index") ? index : count;

		if (n <= 0)
			return 0;
		setOne(out, SlotNumber, n);
		return 1;
	}
	if (!isMath(name))
		return 0;
	a = SX_Alloc(sizeof(Args));
	if (!evalArgs(x, &f->values, a, depth, sameName(name, "round") || sameName(name, "clamp"))) {
		SX_Free(a);
		return 0;
	}
	if (sameName(name, "calc")) {
		ok = a->count == 1;
		if (ok)
			*out = a->sums[0];
	} else if (sameName(name, "min") || sameName(name, "max")) {
		ok = sameSlot(a, 0, &slot);
		if (ok) {
			double r = a->sums[0].v[slot];

			for (int k = 1; k < a->count; k++)
				r = sameName(name, "min") ? (isnan(r) || a->sums[k].v[slot] < r || isnan(a->sums[k].v[slot])
							      ? a->sums[k].v[slot] : r)
					: (isnan(r) || a->sums[k].v[slot] > r || isnan(a->sums[k].v[slot])
					   ? a->sums[k].v[slot] : r);
			setOne(out, slot, r);
		}
	} else if (sameName(name, "clamp")) {
		ok = a->count == 3 && sameSlot(a, 0, &slot) && a->sums[1].used;
		if (ok) {
			double v = a->sums[1].v[slot];

			if (!isKeyword(a, 2, "none"))
				v = fmin(v, a->sums[2].v[slot]);
			if (!isKeyword(a, 0, "none"))
				v = fmax(v, a->sums[0].v[slot]);
			setOne(out, slot, v);
		}
	} else if (sameName(name, "round")) {
		const char *strategy = "nearest";
		int from = 0;

		if (a->count && a->sums[0].used == 0 && a->lone[0]) {
			strategy = isKeyword(a, 0, "up") ? "up" : isKeyword(a, 0, "down") ? "down"
				   : isKeyword(a, 0, "to-zero") ? "to-zero" : "nearest";
			from = 1;
		}
		ok = a->count - from >= 1 && a->count - from <= 2 && sameSlot(a, from, &slot);
		if (ok) {
			double b = a->count - from == 2 ? a->sums[from + 1].v[slot] : 1;

			setOne(out, slot, roundTo(strategy, a->sums[from].v[slot], b));
		}
	} else if (sameName(name, "mod") || sameName(name, "rem")) {
		ok = a->count == 2 && sameSlot(a, 0, &slot);
		if (ok) {
			double p = a->sums[0].v[slot], q = a->sums[1].v[slot], r;

			if (q == 0 || isinf(p))
				r = NAN;
			else if (isinf(q))
				r = sameName(name, "rem") || (p >= 0) == (q > 0) ? p : NAN;
			else
				r = sameName(name, "mod") ? p - q * floor(p / q) : fmod(p, q);
			setOne(out, slot, r);
		}
	} else if (sameName(name, "sin") || sameName(name, "cos") || sameName(name, "tan")) {
		ok = a->count == 1 && sameSlot(a, 0, &slot) && (slot == SlotNumber || slot == SlotDeg);
		if (ok) {
			double r = slot == SlotDeg ? a->sums[0].v[slot] * M_PI / 180 : a->sums[0].v[slot];

			setOne(out, SlotNumber, sameName(name, "sin") ? sin(r) : sameName(name, "cos") ? cos(r) : tan(r));
		}
	} else if (sameName(name, "asin") || sameName(name, "acos") || sameName(name, "atan")) {
		ok = a->count == 1 && sameSlot(a, 0, &slot) && slot == SlotNumber;
		if (ok) {
			double r = a->sums[0].v[slot];

			setOne(out, SlotDeg,
			       (sameName(name, "asin") ? asin(r) : sameName(name, "acos") ? acos(r) : atan(r)) * 180 / M_PI);
		}
	} else if (sameName(name, "atan2")) {
		ok = a->count == 2 && sameSlot(a, 0, &slot);
		if (ok)
			setOne(out, SlotDeg, atan2(a->sums[0].v[slot], a->sums[1].v[slot]) * 180 / M_PI);
	} else if (sameName(name, "pow") || sameName(name, "log")) {
		ok = (a->count == 2 || (a->count == 1 && sameName(name, "log"))) && sameSlot(a, 0, &slot)
		     && slot == SlotNumber;
		if (ok)
			setOne(out, SlotNumber, sameName(name, "pow") ? pow(a->sums[0].v[0], a->sums[1].v[0])
						: a->count == 1 ? log(a->sums[0].v[0])
						: log(a->sums[0].v[0]) / log(a->sums[1].v[0]));
	} else if (sameName(name, "sqrt") || sameName(name, "exp")) {
		ok = a->count == 1 && sameSlot(a, 0, &slot) && slot == SlotNumber;
		if (ok)
			setOne(out, SlotNumber, sameName(name, "sqrt") ? sqrt(a->sums[0].v[0]) : exp(a->sums[0].v[0]));
	} else if (sameName(name, "hypot")) {
		ok = sameSlot(a, 0, &slot);
		if (ok) {
			double r = 0;

			for (int k = 0; k < a->count; k++)
				r = hypot(r, a->sums[k].v[slot]);
			setOne(out, slot, r);
		}
	} else if (sameName(name, "abs")) {
		ok = a->count == 1 && sameSlot(a, 0, &slot);
		if (ok)
			setOne(out, slot, fabs(a->sums[0].v[slot]));
	} else if (sameName(name, "sign")) {
		ok = a->count == 1 && sameSlot(a, 0, &slot);
		if (ok) {
			double v = a->sums[0].v[slot];

			setOne(out, SlotNumber, v > 0 ? 1 : v < 0 ? -1 : v);
		}
	}
	SX_Free(a);
	return ok;
}

/* ------------------------------------------------------------------ */
/* Values written                                                     */
/* ------------------------------------------------------------------ */

static W_CSSValue *add(W_CSSValueList *list)
{
	if (list->count == list->capacity) {
		list->capacity = list->capacity ? list->capacity * 2 : 8;
		list->items = SX_Realloc(list->items, sizeof(W_CSSValue) * (size_t)list->capacity);
	}
	memset(&list->items[list->count], 0, sizeof(W_CSSValue));
	return &list->items[list->count++];
}

static void addNumeric(W_CSSValueList *list, int slot, double v)
{
	W_CSSValue *t = add(list);

	t->type = slot == SlotNumber ? W_CSSNumber : slot == SlotPercent ? W_CSSPercentage : W_CSSDimension;
	t->number = v == 0 ? 0 : v;	/* no "-0" */
	t->integer = slot == SlotNumber && v == floor(v) && fabs(v) < 1e15;
	if (t->type == W_CSSDimension)
		t->text = SX_Strdup(slotUnits[slot]);
}

static void addSpace(W_CSSValueList *list)
{
	add(list)->type = W_CSSWhitespace;
}

static void addDelim(W_CSSValueList *list, unsigned c)
{
	W_CSSValue *t = add(list);

	t->type = W_CSSDelim;
	t->delim = c;
}

/* a term of a sum: finite, or infinity, -infinity or NaN times one of its unit (10.13) */
static void addTerm(W_CSSValueList *list, int slot, double v)
{
	W_CSSValue *t;

	if (isfinite(v)) {
		addNumeric(list, slot, v);
		return;
	}
	t = add(list);
	t->type = W_CSSIdent;
	t->text = SX_Strdup(isnan(v) ? "NaN" : v > 0 ? "infinity" : "-infinity");
	if (slot != SlotNumber) {
		addSpace(list);
		addDelim(list, '*');
		addSpace(list);
		addNumeric(list, slot, 1);
	}
}

/* a sum as a value: one finite term alone, otherwise calc() of its terms */
static void addSum(W_CSSValueList *list, const Sum *s)
{
	int slot = single(s), first = 1;
	W_CSSValue *f;

	if (s->used == 0) {
		addNumeric(list, SlotNumber, 0);
		return;
	}
	if (slot >= 0 && isfinite(s->v[slot])) {
		addNumeric(list, slot, s->v[slot]);
		return;
	}
	f = add(list);
	f->type = W_CSSFunction;
	f->text = SX_Strdup("calc");
	for (int k = 0; k < SlotCount; k++) {
		double v = s->v[k];

		if (!(s->used & (1u << k)))
			continue;
		if (!first) {
			addSpace(&f->values);
			addDelim(&f->values, v < 0 ? '-' : '+');
			addSpace(&f->values);
			if (v < 0)
				v = -v;
		}
		addTerm(&f->values, k, v);
		first = 0;
	}
}

/* ------------------------------------------------------------------ */
/* Values computed                                                    */
/* ------------------------------------------------------------------ */

static int isColorFunction(const char *name)
{
	static const char *const names[] = {
		"rgb", "rgba", "hsl", "hsla", "hwb", "lab", "lch", "oklab", "oklch", "color", "color-mix",
		"device-cmyk", "light-dark", "contrast-color", "alpha",
	};

	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
		if (sameName(name, names[i]))
			return 1;
	return 0;
}

/* whether computing could change the values */
static int needsWork(const W_CSSComputeContext *x, const W_CSSValueList *in)
{
	for (int i = 0; i < in->count; i++) {
		const W_CSSValue *v = &in->items[i];

		switch (v->type) {
		case W_CSSNumber:
		case W_CSSPercentage:
			if (v->representation || (v->type == W_CSSPercentage && x->percentBasis > 0))
				return 1;
			break;
		case W_CSSDimension:
		case W_CSSFunction:
			return 1;
		case W_CSSBlock:
			if (needsWork(x, &v->values))
				return 1;
			break;
		case W_CSSIdent:
		case W_CSSHash:
			if (x->colors)
				return 1;
			break;
		default:
			break;
		}
	}
	return 0;
}

/* a color in its computed form (Color 4, resolving color values): 1 written to out */
static int computeColor(const W_CSSValue *v, W_CSSValueList *out)
{
	W_CSSColor color;
	char *text;
	W_CSSSource *source;

	memset(&color, 0, sizeof(color));
	if (!W_ParseCSSColorValue(v, &color))
		return 0;
	if (color.type == W_CSSColorCurrent || color.type == W_CSSColorSystem) {
		/* kept as their keyword: what they are is known when used */
		W_CSSValue *t = add(out);

		t->type = W_CSSIdent;
		t->text = SX_Strdup(color.type == W_CSSColorCurrent ? "currentcolor" : v->text);
		W_FreeCSSColor(&color);
		return 1;
	}
	text = W_CSSColorText(&color);
	W_FreeCSSColor(&color);
	source = W_NewCSSSource(text, strlen(text));
	{
		W_CSSValueList values = { 0 };

		W_ParseCSSComponentValues(source, &values);
		for (int i = 0; i < values.count; i++)
			if (values.items[i].type != W_CSSWhitespace || (i > 0 && i < values.count - 1))
				W_CopyCSSValue(add(out), &values.items[i]);
		W_FreeCSSValues(&values);
	}
	W_FreeCSSSource(source);
	SX_Free(text);
	return 1;
}

static void computeList(const W_CSSComputeContext *x, const W_CSSValueList *in, W_CSSValueList *out, int depth);

static void computeOne(const W_CSSComputeContext *x, const W_CSSValue *v, W_CSSValueList *out, int depth)
{
	W_CSSValue *t;

	switch (v->type) {
	case W_CSSNumber:
		addNumeric(out, SlotNumber, v->number);
		out->items[out->count - 1].integer = v->integer;
		return;
	case W_CSSPercentage:
		if (x->percentBasis > 0)
			addNumeric(out, SlotPx, v->number / 100 * x->percentBasis);
		else
			addNumeric(out, SlotPercent, v->number);
		return;
	case W_CSSDimension: {
		const char *canonical;
		double factor, px;
		int kind = W_CSSUnitInfo(v->text, &canonical, &factor);

		if (kind == 1 && slotOfUnit(canonical) >= 0) {
			addNumeric(out, slotOfUnit(canonical), v->number * factor);
			return;
		}
		if (kind == 2 && W_CSSLengthInPx(x, v->number, v->text, &px)) {
			addNumeric(out, SlotPx, px);
			return;
		}
		break;
	}
	case W_CSSIdent:
	case W_CSSHash:
		if (x->colors && computeColor(v, out))
			return;
		break;
	case W_CSSFunction:
		if (depth < MAX_DEPTH && isMath(v->text)) {
			Sum s;

			if (evalFunction(x, v, &s, depth + 1)) {
				addSum(out, &s);
				return;
			}
		} else if (x->colors && isColorFunction(v->text) && computeColor(v, out)) {
			return;
		}
		if (sameName(v->text, "url") || sameName(v->text, "src") || depth >= MAX_DEPTH)
			break;
		t = add(out);
		t->type = W_CSSFunction;
		t->text = SX_Strdup(v->text);
		computeList(x, &v->values, &t->values, depth + 1);
		return;
	case W_CSSBlock:
		if (depth >= MAX_DEPTH)
			break;
		t = add(out);
		t->type = W_CSSBlock;
		t->bracket = v->bracket;
		computeList(x, &v->values, &t->values, depth + 1);
		return;
	default:
		break;
	}
	W_CopyCSSValue(add(out), v);
}

static void computeList(const W_CSSComputeContext *x, const W_CSSValueList *in, W_CSSValueList *out, int depth)
{
	for (int i = 0; i < in->count; i++)
		computeOne(x, &in->items[i], out, depth);
	/* kept as long as the style: no room left for values never added (most lists are of one) */
	if (out->count > 0 && out->capacity > out->count) {
		out->items = SX_Realloc(out->items, sizeof(W_CSSValue) * (size_t)out->count);
		out->capacity = out->count;
	}
}

int W_CSSComputeValues(const W_CSSComputeContext *x, const W_CSSValueList *in, W_CSSValueList *out)
{
	memset(out, 0, sizeof(*out));
	if (!needsWork(x, in))
		return 0;
	computeList(x, in, out, 0);
	return 1;
}

int W_CSSValueInPx(const W_CSSComputeContext *x, const W_CSSValue *v, double *px)
{
	Expr e = { x, &v, 1, 0, 0 };
	Sum s;

	if (!evalValue(&e, &s) || single(&s) != SlotPx)
		return 0;
	*px = s.v[SlotPx];
	return 1;
}
