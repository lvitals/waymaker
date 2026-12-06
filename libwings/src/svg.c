/*
 * svg.c -- an SVG renderer for icons
 *
 * Enough of SVG 1.1 / SVG Tiny for the icon themes of current desktops:
 * an XML reader with entities and CDATA; style from presentation
 * attributes, the style attribute and <style> sheets with type, class and
 * id selectors, the sheet "current-color-scheme" of KDE icon themes in the
 * colors given (RIconColors); <svg> with viewBox and preserveAspectRatio, <g>, <use>,
 * <defs>, <symbol>, <path> with every command and elliptical arcs,
 * <rect> (rounded), <circle>, <ellipse>, <line>, <polyline>, <polygon>;
 * transforms; fill and stroke with joins, caps, miter limit and dashes;
 * linear and radial gradients (units, transform, spread, href); group
 * opacity, clipPath and luminance masks through layers; filters of
 * feFlood, feColorMatrix, feOffset, feGaussianBlur (a three pass box
 * blur), feComposite, feBlend and feMerge (drop shadows); <image> of a
 * PNG embedded as a data: URI. Text and other filter primitives are
 * skipped.
 *
 * Paths are flattened in device space and filled by a scanline rasterizer
 * with exact horizontal coverage and 5 subscanlines per pixel, nonzero or
 * even-odd. Output is a straight alpha RGBA RImage.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"
#include "xmlP.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* wraster does not depend on WUtil: its own boolean */
typedef int Bool;
#define True 1
#define False 0

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SUBSCAN 5	/* subscanlines per pixel */
#define MAX_DEPTH 32

/* ------------------------------------------------------------------ */
/* XML                                                                */
/* ------------------------------------------------------------------ */

static void *xalloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (p == NULL)
		abort();
	return p;
}

static char *xstrndup(const char *s, size_t n)
{
	char *d = xalloc(n + 1);

	memcpy(d, s, n);
	return d;
}

#define freeNode W_XMLFree

/* the <svg> element of a document (xml.c), detached; NULL when there is none */
static XNode *parseXML(const char *s, size_t len)
{
	XNode *doc = W_XMLParse(s, len), *root = NULL;
	int k;

	for (k = 0; k < doc->nKids && root == NULL; k++)
		if (strcmp(doc->kids[k]->name, "svg") == 0 || strstr(doc->kids[k]->name, ":svg"))
			root = doc->kids[k];
	if (root)
		W_XMLDetach(root);
	W_XMLFree(doc);
	return root;
}

/* local name: "svg:path" -> "path" */
static const char *localName(const char *name)
{
	const char *c = strchr(name, ':');

	return c ? c + 1 : name;
}

static const char *attr(XNode *n, const char *name)
{
	int i;

	for (i = 0; i < n->nAttrs; i++) {
		const char *a = n->attrs[2 * i];

		if (strcmp(a, name) == 0)
			return n->attrs[2 * i + 1];
		/* xlink:href and href */
		if (strcmp(name, "href") == 0 && strcmp(localName(a), "href") == 0)
			return n->attrs[2 * i + 1];
	}
	return NULL;
}

static Bool isElement(XNode *n, const char *name)
{
	return strcmp(localName(n->name), name) == 0;
}

/* ------------------------------------------------------------------ */
/* CSS                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	char *selector;	/* one simple selector: "path", ".c1", "#id", "path.c1" */
	char *decls;
	int specificity, order;
} CssRule;

typedef struct {
	CssRule *rules;
	int nRules, cap;
	XNode *root;
	XNode **ids;	/* elements with an id, for url(#id) and href */
	int nIds, capIds;
	const RIconColors *colors;	/* the sheet "current-color-scheme" made of them, else the file's */
	Bool painted, inInk;	/* something drawn; all of it in colors->text (the icon follows the text) */
} Doc;

static char *trimCopy(const char *s, size_t n)
{
	while (n && isspace((unsigned char)*s))
		s++, n--;
	while (n && isspace((unsigned char)s[n - 1]))
		n--;
	return xstrndup(s, n);
}

static void addStyleSheet(Doc *d, const char *css)
{
	const char *p = css;

	while (*p) {
		const char *open = strchr(p, '{'), *close;
		const char *s;

		if (open == NULL)
			break;
		close = strchr(open, '}');
		if (close == NULL)
			break;
		/* comma separated selectors share the declarations */
		for (s = p; s < open;) {
			const char *e = s;
			char *sel;

			while (e < open && *e != ',')
				e++;
			sel = trimCopy(s, (size_t)(e - s));
			if (*sel && !strchr(sel, ' ') && !strchr(sel, '>') && !strchr(sel, ':')) {
				CssRule *r;

				if (d->nRules == d->cap) {
					d->cap = d->cap ? d->cap * 2 : 8;
					d->rules = realloc(d->rules, sizeof(CssRule) * (size_t)d->cap);
					if (d->rules == NULL)
						abort();
				}
				r = &d->rules[d->nRules];
				r->selector = sel;
				r->decls = trimCopy(open + 1, (size_t)(close - open - 1));
				r->specificity = strchr(sel, '#') ? 100 : strchr(sel, '.') ? 10 : 1;
				r->order = d->nRules++;
			} else {
				free(sel);
			}
			s = e < open ? e + 1 : e;
		}
		p = close + 1;
	}
}

static Bool hasClass(XNode *n, const char *cls, size_t len)
{
	const char *c = attr(n, "class");

	while (c && *c) {
		const char *e;

		while (isspace((unsigned char)*c))
			c++;
		e = c;
		while (*e && !isspace((unsigned char)*e))
			e++;
		if ((size_t)(e - c) == len && strncmp(c, cls, len) == 0)
			return True;
		c = e;
	}
	return False;
}

static Bool selectorMatches(XNode *n, const char *sel)
{
	const char *dot = strchr(sel, '.'), *hash = strchr(sel, '#');
	size_t typeLen = strcspn(sel, ".#");

	if (typeLen > 0 && !(typeLen == 1 && sel[0] == '*') &&
	    (strlen(localName(n->name)) != typeLen || strncmp(localName(n->name), sel, typeLen) != 0))
		return False;
	if (dot && !hasClass(n, dot + 1, strcspn(dot + 1, ".#")))
		return False;
	if (hash) {
		const char *id = attr(n, "id");
		size_t l = strcspn(hash + 1, ".#");

		if (id == NULL || strlen(id) != l || strncmp(id, hash + 1, l) != 0)
			return False;
	}
	return True;
}

/* the value of prop in a "a: b; c: d" declaration list, copied into buf */
static Bool declValue(const char *decls, const char *prop, char *buf, size_t size)
{
	const char *p = decls;
	size_t plen = strlen(prop);

	while (p && *p) {
		const char *colon, *semi;

		while (isspace((unsigned char)*p) || *p == ';')
			p++;
		colon = strchr(p, ':');
		if (colon == NULL)
			return False;
		semi = strchr(colon, ';');
		if (semi == NULL)
			semi = colon + strlen(colon);
		{
			const char *ke = colon;

			while (ke > p && isspace((unsigned char)ke[-1]))
				ke--;
			if ((size_t)(ke - p) == plen && strncmp(p, prop, plen) == 0) {
				char *v = trimCopy(colon + 1, (size_t)(semi - colon - 1));
				char *imp = strstr(v, "!important");

				if (imp)
					*imp = 0;
				snprintf(buf, size, "%s", v);
				free(v);
				{
					/* trailing spaces left by !important */
					size_t l = strlen(buf);

					while (l && isspace((unsigned char)buf[l - 1]))
						buf[--l] = 0;
				}
				return True;
			}
		}
		p = *semi ? semi + 1 : semi;
	}
	return False;
}

/* a property set on the element itself: style attribute, sheet, presentation attribute */
static Bool ownProp(Doc *d, XNode *n, const char *prop, char *buf, size_t size)
{
	const char *style = attr(n, "style"), *a;
	int i, best = -1, bestSpec = -1;

	if (style && declValue(style, prop, buf, size))
		return True;
	for (i = 0; i < d->nRules; i++) {
		CssRule *r = &d->rules[i];
		char tmp[256];

		/* the most specific rule, the later one among equals */
		if (r->specificity >= bestSpec && selectorMatches(n, r->selector) &&
		    declValue(r->decls, prop, tmp, sizeof(tmp))) {
			best = i;
			bestSpec = r->specificity;
		}
	}
	if (best >= 0)
		return declValue(d->rules[best].decls, prop, buf, size);
	a = attr(n, prop);
	if (a) {
		snprintf(buf, size, "%s", a);
		return True;
	}
	return False;
}

/*
 * The sheet "current-color-scheme" of the icon themes made for KDE in the
 * colors of the place the icon is drawn on: the file's own rules, then
 * those of the classes given, which win over them (the later rule).
 */
static void colorSchemeSheet(Doc *d, const char *own)
{
	const RIconColors *c = d->colors;
	const struct {
		const char *cls;
		const RColor *color;
	} classes[] = {
		{ "Text", &c->text },
		{ "Background", &c->background },
		{ "Highlight", &c->highlight },
		{ "HighlightedText", &c->highlightedText },
		{ "Accent", &c->accent },
	};
	char sheet[512];
	size_t i, n = 0;

	addStyleSheet(d, own);
	for (i = 0; i < sizeof(classes) / sizeof(classes[0]) && n < sizeof(sheet); i++)
		n += (size_t)snprintf(sheet + n, sizeof(sheet) - n, ".ColorScheme-%s { color:#%02x%02x%02x; }\n",
				      classes[i].cls, classes[i].color->red, classes[i].color->green,
				      classes[i].color->blue);
	addStyleSheet(d, sheet);
}

static void collectIds(Doc *d, XNode *n)
{
	int i;

	if (attr(n, "id")) {
		if (d->nIds == d->capIds) {
			d->capIds = d->capIds ? d->capIds * 2 : 32;
			d->ids = realloc(d->ids, sizeof(XNode *) * (size_t)d->capIds);
			if (d->ids == NULL)
				abort();
		}
		d->ids[d->nIds++] = n;
	}
	if (isElement(n, "style") && n->text) {
		const char *id = attr(n, "id");

		if (d->colors && id && strcmp(id, "current-color-scheme") == 0)
			colorSchemeSheet(d, n->text);
		else
			addStyleSheet(d, n->text);
	}
	for (i = 0; i < n->nKids; i++)
		collectIds(d, n->kids[i]);
}

/* "#id" or "url(#id)" or "url('#id')" */
static XNode *lookupRef(Doc *d, const char *ref)
{
	char id[256];
	const char *h;
	size_t n;
	int i;

	if (ref == NULL || (h = strchr(ref, '#')) == NULL)
		return NULL;
	h++;
	n = strcspn(h, ")'\" ");
	if (n >= sizeof(id))
		return NULL;
	memcpy(id, h, n);
	id[n] = 0;
	for (i = 0; i < d->nIds; i++)
		if (strcmp(attr(d->ids[i], "id"), id) == 0)
			return d->ids[i];
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Values                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	double a, b, c, d, e, f;	/* x' = a x + c y + e, y' = b x + d y + f */
} Matrix;

static const Matrix identity = { 1, 0, 0, 1, 0, 0 };

static Matrix mul(Matrix m, Matrix n)	/* m then n applied first: m * n */
{
	Matrix r;

	r.a = m.a * n.a + m.c * n.b;
	r.b = m.b * n.a + m.d * n.b;
	r.c = m.a * n.c + m.c * n.d;
	r.d = m.b * n.c + m.d * n.d;
	r.e = m.a * n.e + m.c * n.f + m.e;
	r.f = m.b * n.e + m.d * n.f + m.f;
	return r;
}

static Matrix invert(Matrix m)
{
	double det = m.a * m.d - m.b * m.c;
	Matrix r;

	if (fabs(det) < 1e-12)
		return identity;
	r.a = m.d / det;
	r.b = -m.b / det;
	r.c = -m.c / det;
	r.d = m.a / det;
	r.e = (m.c * m.f - m.d * m.e) / det;
	r.f = (m.b * m.e - m.a * m.f) / det;
	return r;
}

static void apply(Matrix m, double x, double y, double *ox, double *oy)
{
	*ox = m.a * x + m.c * y + m.e;
	*oy = m.b * x + m.d * y + m.f;
}

static const char *skipSep(const char *s)
{
	while (*s && (isspace((unsigned char)*s) || *s == ','))
		s++;
	return s;
}

/* a number at s; *ok false when there is none */
static double number(const char **s, Bool *ok)
{
	char *end;
	double v;

	*s = skipSep(*s);
	v = strtod(*s, &end);
	*ok = end != *s;
	if (*ok)
		*s = end;
	return v;
}

/* a length: px, pt, pc, mm, cm, in, em (16px), % of ref */
static double length(const char *s, double ref)
{
	char *end;
	double v;

	if (s == NULL)
		return 0;
	v = strtod(s, &end);
	while (isspace((unsigned char)*end))
		end++;
	if (*end == '%')
		return v * ref / 100.0;
	if (strncmp(end, "pt", 2) == 0)
		return v * 4.0 / 3.0;
	if (strncmp(end, "pc", 2) == 0)
		return v * 16.0;
	if (strncmp(end, "mm", 2) == 0)
		return v * 96.0 / 25.4;
	if (strncmp(end, "cm", 2) == 0)
		return v * 96.0 / 2.54;
	if (strncmp(end, "in", 2) == 0)
		return v * 96.0;
	if (strncmp(end, "em", 2) == 0)
		return v * 16.0;
	return v;
}

static Matrix parseTransform(const char *s)
{
	Matrix m = identity;

	while (s && *s) {
		const char *open;
		double v[6];
		int n = 0;
		Matrix t = identity;
		Bool ok;

		s = skipSep(s);
		open = strchr(s, '(');
		if (open == NULL)
			break;
		{
			const char *p = open + 1;

			while (n < 6) {
				double x = number(&p, &ok);

				if (!ok)
					break;
				v[n++] = x;
			}
		}
		if (strncmp(s, "matrix", 6) == 0 && n == 6) {
			t.a = v[0];
			t.b = v[1];
			t.c = v[2];
			t.d = v[3];
			t.e = v[4];
			t.f = v[5];
		} else if (strncmp(s, "translate", 9) == 0 && n >= 1) {
			t.e = v[0];
			t.f = n > 1 ? v[1] : 0;
		} else if (strncmp(s, "scale", 5) == 0 && n >= 1) {
			t.a = v[0];
			t.d = n > 1 ? v[1] : v[0];
		} else if (strncmp(s, "rotate", 6) == 0 && n >= 1) {
			double r = v[0] * M_PI / 180.0, cs = cos(r), sn = sin(r);

			t.a = cs;
			t.b = sn;
			t.c = -sn;
			t.d = cs;
			if (n == 3) {
				Matrix a = identity, b = identity;

				a.e = v[1];
				a.f = v[2];
				b.e = -v[1];
				b.f = -v[2];
				t = mul(mul(a, t), b);
			}
		} else if (strncmp(s, "skewX", 5) == 0 && n >= 1) {
			t.c = tan(v[0] * M_PI / 180.0);
		} else if (strncmp(s, "skewY", 5) == 0 && n >= 1) {
			t.b = tan(v[0] * M_PI / 180.0);
		}
		m = mul(m, t);
		s = strchr(open, ')');
		if (s)
			s++;
	}
	return m;
}

typedef struct {
	float r, g, b, a;
} Color;

/* the SVG names that differ from X11's */
static const struct {
	const char *name;
	unsigned rgb;
} svgNames[] = {
	{ "green", 0x008000 }, { "grey", 0x808080 }, { "gray", 0x808080 }, { "maroon", 0x800000 },
	{ "purple", 0x800080 }, { "darkgrey", 0xa9a9a9 }, { "lightgrey", 0xd3d3d3 },
};

static Bool parseColor(const char *s, Color *c)
{
	RColor rc;
	size_t i;

	while (isspace((unsigned char)*s))
		s++;
	c->a = 1;
	if (s[0] == '#') {
		unsigned long v;
		size_t n = strspn(s + 1, "0123456789abcdefABCDEF");

		v = strtoul(s + 1, NULL, 16);
		if (n == 3 || n == 4) {
			unsigned r = 0, g = 0, b = 0, a = 15;

			if (n == 4) {
				a = (unsigned)(v & 15);
				v >>= 4;
			}
			r = (unsigned)(v >> 8) & 15;
			g = (unsigned)(v >> 4) & 15;
			b = (unsigned)v & 15;
			c->r = r * 17 / 255.0f;
			c->g = g * 17 / 255.0f;
			c->b = b * 17 / 255.0f;
			c->a = a * 17 / 255.0f;
			return True;
		}
		if (n == 6 || n == 8) {
			if (n == 8) {
				c->a = (v & 255) / 255.0f;
				v >>= 8;
			}
			c->r = ((v >> 16) & 255) / 255.0f;
			c->g = ((v >> 8) & 255) / 255.0f;
			c->b = (v & 255) / 255.0f;
			return True;
		}
		return False;
	}
	if (strncasecmp(s, "rgb", 3) == 0) {
		const char *p = strchr(s, '(');
		double v[4] = { 0, 0, 0, 1 };
		int k;

		if (p == NULL)
			return False;
		p++;
		for (k = 0; k < 4; k++) {
			char *end;

			while (isspace((unsigned char)*p) || *p == ',' || *p == '/')
				p++;
			v[k] = strtod(p, &end);
			if (end == p)
				break;
			if (*end == '%')
				v[k] = k < 3 ? v[k] * 2.55 : v[k] / 100.0, end++;
			p = end;
		}
		c->r = (float)(v[0] / 255.0);
		c->g = (float)(v[1] / 255.0);
		c->b = (float)(v[2] / 255.0);
		c->a = (float)v[3];
		return True;
	}
	for (i = 0; i < sizeof(svgNames) / sizeof(svgNames[0]); i++)
		if (strcasecmp(s, svgNames[i].name) == 0) {
			c->r = ((svgNames[i].rgb >> 16) & 255) / 255.0f;
			c->g = ((svgNames[i].rgb >> 8) & 255) / 255.0f;
			c->b = (svgNames[i].rgb & 255) / 255.0f;
			return True;
		}
	if (strcasecmp(s, "transparent") == 0) {
		c->r = c->g = c->b = c->a = 0;
		return True;
	}
	if (RParseColor(s, &rc)) {
		c->r = rc.red / 255.0f;
		c->g = rc.green / 255.0f;
		c->b = rc.blue / 255.0f;
		return True;
	}
	return False;
}

/* ------------------------------------------------------------------ */
/* Style                                                              */
/* ------------------------------------------------------------------ */

enum { PAINT_NONE, PAINT_COLOR, PAINT_REF };

typedef struct {
	int type;
	Color color;
	XNode *ref;	/* gradient */
} Paint;

typedef struct {
	Paint fill, stroke;
	float fillOpacity, strokeOpacity;
	double strokeWidth, miterLimit;
	int lineCap, lineJoin;	/* 0 butt/miter, 1 round, 2 square/bevel */
	Bool evenOdd, clipEvenOdd;
	Color color;	/* currentColor */
	double dash[16], dashOffset;
	int nDash;
	Bool hidden;
} Style;

static Bool getProp(Doc *d, XNode *n, const char *prop, char *buf, size_t size)
{
	return ownProp(d, n, prop, buf, size);
}

static void parsePaint(Doc *d, const char *v, Paint *p, const Style *st)
{
	while (isspace((unsigned char)*v))
		v++;
	if (strcmp(v, "none") == 0) {
		p->type = PAINT_NONE;
	} else if (strcmp(v, "currentColor") == 0) {
		p->type = PAINT_COLOR;
		p->color = st->color;
	} else if (strncmp(v, "url(", 4) == 0) {
		XNode *ref = lookupRef(d, v);

		if (ref) {
			p->type = PAINT_REF;
			p->ref = ref;
		} else {
			/* the fallback color after the url */
			const char *close = strchr(v, ')');

			if (close && parseColor(close + 1, &p->color))
				p->type = PAINT_COLOR;
			else
				p->type = PAINT_NONE;
		}
	} else if (strcmp(v, "inherit") != 0 && parseColor(v, &p->color)) {
		p->type = PAINT_COLOR;
	}
}

static float clamp01(double v)
{
	return v < 0 ? 0.0f : v > 1 ? 1.0f : (float)v;
}

static double opacityValue(const char *v)
{
	char *end;
	double o = strtod(v, &end);

	if (*end == '%')
		o /= 100.0;
	return clamp01(o);
}

/* the inherited style of the parent updated by n's own properties */
static void computeStyle(Doc *d, XNode *n, Style *st)
{
	char v[512];

	if (getProp(d, n, "color", v, sizeof(v)))
		parseColor(v, &st->color);
	if (getProp(d, n, "fill", v, sizeof(v)))
		parsePaint(d, v, &st->fill, st);
	if (getProp(d, n, "stroke", v, sizeof(v)))
		parsePaint(d, v, &st->stroke, st);
	if (getProp(d, n, "fill-opacity", v, sizeof(v)))
		st->fillOpacity = (float)opacityValue(v);
	if (getProp(d, n, "stroke-opacity", v, sizeof(v)))
		st->strokeOpacity = (float)opacityValue(v);
	if (getProp(d, n, "stroke-width", v, sizeof(v)))
		st->strokeWidth = length(v, 1);
	if (getProp(d, n, "stroke-miterlimit", v, sizeof(v)))
		st->miterLimit = atof(v);
	if (getProp(d, n, "stroke-linecap", v, sizeof(v)))
		st->lineCap = strcmp(v, "round") == 0 ? 1 : strcmp(v, "square") == 0 ? 2 : 0;
	if (getProp(d, n, "stroke-linejoin", v, sizeof(v)))
		st->lineJoin = strcmp(v, "round") == 0 ? 1 : strcmp(v, "bevel") == 0 ? 2 : 0;
	if (getProp(d, n, "fill-rule", v, sizeof(v)))
		st->evenOdd = strcmp(v, "evenodd") == 0;
	if (getProp(d, n, "clip-rule", v, sizeof(v)))
		st->clipEvenOdd = strcmp(v, "evenodd") == 0;
	if (getProp(d, n, "stroke-dasharray", v, sizeof(v))) {
		const char *p = v;
		Bool ok;

		st->nDash = 0;
		if (strcmp(v, "none") != 0)
			while (st->nDash < 16) {
				double x = number(&p, &ok);

				if (!ok)
					break;
				st->dash[st->nDash++] = x;
			}
		if (st->nDash % 2 == 1 && st->nDash < 8) {	/* an odd list repeats */
			int k, n0 = st->nDash;

			for (k = 0; k < n0; k++)
				st->dash[st->nDash++] = st->dash[k];
		}
	}
	if (getProp(d, n, "stroke-dashoffset", v, sizeof(v)))
		st->dashOffset = atof(v);
	if (getProp(d, n, "visibility", v, sizeof(v)))
		st->hidden = strcmp(v, "hidden") == 0 || strcmp(v, "collapse") == 0;
}

/* ------------------------------------------------------------------ */
/* Geometry                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	double *pts;	/* x, y pairs in device space */
	int n, cap;
	Bool closed;
} Contour;

typedef struct {
	Contour *c;
	int n, cap;
	Matrix m;	/* user -> device */
	double tol;	/* flattening tolerance, device pixels */
	double ux, uy;	/* current point, user space */
	double sx, sy;	/* subpath start, user space */
	double minx, miny, maxx, maxy;	/* bounding box, user space */
	Bool any;
} Shape;

static void bbox(Shape *s, double x, double y)
{
	if (!s->any) {
		s->minx = s->maxx = x;
		s->miny = s->maxy = y;
		s->any = True;
		return;
	}
	if (x < s->minx)
		s->minx = x;
	if (x > s->maxx)
		s->maxx = x;
	if (y < s->miny)
		s->miny = y;
	if (y > s->maxy)
		s->maxy = y;
}

static void addPoint(Contour *c, double x, double y)
{
	if (c->n > 0 && fabs(c->pts[2 * c->n - 2] - x) < 1e-9 && fabs(c->pts[2 * c->n - 1] - y) < 1e-9)
		return;
	if (c->n == c->cap) {
		c->cap = c->cap ? c->cap * 2 : 16;
		c->pts = realloc(c->pts, sizeof(double) * 2 * (size_t)c->cap);
		if (c->pts == NULL)
			abort();
	}
	c->pts[2 * c->n] = x;
	c->pts[2 * c->n + 1] = y;
	c->n++;
}

static Contour *newContour(Shape *s)
{
	if (s->n == s->cap) {
		s->cap = s->cap ? s->cap * 2 : 8;
		s->c = realloc(s->c, sizeof(Contour) * (size_t)s->cap);
		if (s->c == NULL)
			abort();
	}
	memset(&s->c[s->n], 0, sizeof(Contour));
	return &s->c[s->n++];
}

static void freeShape(Shape *s)
{
	int i;

	for (i = 0; i < s->n; i++)
		free(s->c[i].pts);
	free(s->c);
	s->c = NULL;
	s->n = s->cap = 0;
}

static void moveTo(Shape *s, double x, double y)
{
	double dx, dy;
	Contour *c = newContour(s);

	apply(s->m, x, y, &dx, &dy);
	addPoint(c, dx, dy);
	s->ux = s->sx = x;
	s->uy = s->sy = y;
	bbox(s, x, y);
}

static Contour *current(Shape *s)
{
	if (s->n == 0)
		moveTo(s, s->ux, s->uy);
	return &s->c[s->n - 1];
}

static void lineTo(Shape *s, double x, double y)
{
	double dx, dy;

	apply(s->m, x, y, &dx, &dy);
	addPoint(current(s), dx, dy);
	s->ux = x;
	s->uy = y;
	bbox(s, x, y);
}

static void cubicTo(Shape *s, double x1, double y1, double x2, double y2, double x3, double y3)
{
	double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y, len;
	int n, i;
	Contour *c = current(s);

	apply(s->m, s->ux, s->uy, &p0x, &p0y);
	apply(s->m, x1, y1, &p1x, &p1y);
	apply(s->m, x2, y2, &p2x, &p2y);
	apply(s->m, x3, y3, &p3x, &p3y);
	len = hypot(p1x - p0x, p1y - p0y) + hypot(p2x - p1x, p2y - p1y) + hypot(p3x - p2x, p3y - p2y);
	n = (int)(sqrt(len / s->tol) * 1.5) + 1;
	if (n > 200)
		n = 200;
	for (i = 1; i <= n; i++) {
		double t = (double)i / n, u = 1 - t;

		addPoint(c, u * u * u * p0x + 3 * u * u * t * p1x + 3 * u * t * t * p2x + t * t * t * p3x,
			 u * u * u * p0y + 3 * u * u * t * p1y + 3 * u * t * t * p2y + t * t * t * p3y);
	}
	bbox(s, x1, y1);
	bbox(s, x2, y2);
	bbox(s, x3, y3);
	s->ux = x3;
	s->uy = y3;
}

static void quadTo(Shape *s, double qx, double qy, double x, double y)
{
	cubicTo(s, s->ux + 2.0 / 3.0 * (qx - s->ux), s->uy + 2.0 / 3.0 * (qy - s->uy), x + 2.0 / 3.0 * (qx - x),
		y + 2.0 / 3.0 * (qy - y), x, y);
}

static void closePath(Shape *s)
{
	if (s->n > 0) {
		s->c[s->n - 1].closed = True;
		s->ux = s->sx;
		s->uy = s->sy;
	}
}

/* the endpoint arc of SVG, as cubic pieces of at most 90 degrees */
static void arcTo(Shape *s, double rx, double ry, double angle, int large, int sweep, double x, double y)
{
	double x0 = s->ux, y0 = s->uy, phi = angle * M_PI / 180.0, cp = cos(phi), sp = sin(phi);
	double dx = (x0 - x) / 2, dy = (y0 - y) / 2;
	double x1p = cp * dx + sp * dy, y1p = -sp * dx + cp * dy;
	double lambda, coef, cxp, cyp, cx, cy, th1, dth;
	int segs, i;

	rx = fabs(rx);
	ry = fabs(ry);
	if (rx < 1e-9 || ry < 1e-9 || (x0 == x && y0 == y)) {
		lineTo(s, x, y);
		return;
	}
	lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
	if (lambda > 1) {
		rx *= sqrt(lambda);
		ry *= sqrt(lambda);
	}
	{
		double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
		double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;

		coef = den > 0 && num > 0 ? sqrt(num / den) : 0;
		if (large == sweep)
			coef = -coef;
	}
	cxp = coef * rx * y1p / ry;
	cyp = -coef * ry * x1p / rx;
	cx = cp * cxp - sp * cyp + (x0 + x) / 2;
	cy = sp * cxp + cp * cyp + (y0 + y) / 2;
	th1 = atan2((y1p - cyp) / ry, (x1p - cxp) / rx);
	dth = atan2((-y1p - cyp) / ry, (-x1p - cxp) / rx) - th1;
	if (sweep && dth < 0)
		dth += 2 * M_PI;
	else if (!sweep && dth > 0)
		dth -= 2 * M_PI;
	segs = (int)ceil(fabs(dth) / (M_PI / 2));
	if (segs < 1)
		segs = 1;
	for (i = 0; i < segs; i++) {
		double a0 = th1 + dth * i / segs, a1 = th1 + dth * (i + 1) / segs;
		double k = 4.0 / 3.0 * tan((a1 - a0) / 4);
		double c0 = cos(a0), s0 = sin(a0), c1 = cos(a1), s1 = sin(a1);
		double e0x = rx * c0, e0y = ry * s0, e1x = rx * c1, e1y = ry * s1;
		double q1x = e0x - k * rx * s0, q1y = e0y + k * ry * c0;
		double q2x = e1x + k * rx * s1, q2y = e1y - k * ry * c1;

		cubicTo(s, cx + cp * q1x - sp * q1y, cy + sp * q1x + cp * q1y, cx + cp * q2x - sp * q2y,
			cy + sp * q2x + cp * q2y, cx + cp * e1x - sp * e1y, cy + sp * e1x + cp * e1y);
	}
	s->ux = x;
	s->uy = y;
}

static void parsePath(Shape *s, const char *d)
{
	char cmd = 0, prev = 0;
	double cpx = 0, cpy = 0;	/* the reflected control point */
	const char *p = d;
	Bool ok;

	while (*p) {
		double v[7];
		int need, k;
		Bool rel;

		p = skipSep(p);
		if (*p == 0)
			break;
		if (isalpha((unsigned char)*p)) {
			cmd = *p++;
		} else if (cmd == 0) {
			break;
		}
		rel = islower((unsigned char)cmd) != 0;
		switch (toupper((unsigned char)cmd)) {
		case 'Z':
			closePath(s);
			prev = 'Z';
			cmd = 0;	/* no implicit repeat */
			continue;
		case 'M': case 'L': case 'T': need = 2; break;
		case 'H': case 'V': need = 1; break;
		case 'C': need = 6; break;
		case 'S': case 'Q': need = 4; break;
		case 'A': need = 7; break;
		default: return;
		}
		for (k = 0; k < need; k++) {
			if (toupper((unsigned char)cmd) == 'A' && (k == 3 || k == 4)) {
				/* flags can be written without separators: "a1 1 0 011 1" */
				p = skipSep(p);
				if (*p != '0' && *p != '1')
					return;
				v[k] = *p++ - '0';
				continue;
			}
			v[k] = number(&p, &ok);
			if (!ok)
				return;
		}
		{
			double ox = rel ? s->ux : 0, oy = rel ? s->uy : 0;

			switch (toupper((unsigned char)cmd)) {
			case 'M':
				moveTo(s, ox + v[0], oy + v[1]);
				cmd = rel ? 'l' : 'L';	/* more pairs are lines */
				cpx = s->ux;
				cpy = s->uy;
				break;
			case 'L':
				lineTo(s, ox + v[0], oy + v[1]);
				break;
			case 'H':
				lineTo(s, ox + v[0], s->uy);
				break;
			case 'V':
				lineTo(s, s->ux, oy + v[0]);
				break;
			case 'C':
				cubicTo(s, ox + v[0], oy + v[1], ox + v[2], oy + v[3], ox + v[4], oy + v[5]);
				cpx = ox + v[2];
				cpy = oy + v[3];
				break;
			case 'S': {
				double x1 = strchr("CcSs", prev) ? 2 * s->ux - cpx : s->ux;
				double y1 = strchr("CcSs", prev) ? 2 * s->uy - cpy : s->uy;

				cubicTo(s, x1, y1, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
				cpx = ox + v[0];
				cpy = oy + v[1];
				break;
			}
			case 'Q':
				quadTo(s, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
				cpx = ox + v[0];
				cpy = oy + v[1];
				break;
			case 'T': {
				double qx = strchr("QqTt", prev) ? 2 * s->ux - cpx : s->ux;
				double qy = strchr("QqTt", prev) ? 2 * s->uy - cpy : s->uy;

				quadTo(s, qx, qy, ox + v[0], oy + v[1]);
				cpx = qx;
				cpy = qy;
				break;
			}
			case 'A':
				arcTo(s, v[0], v[1], v[2], (int)v[3], (int)v[4], ox + v[5], oy + v[6]);
				break;
			}
		}
		prev = cmd;
		if (!strchr("CcSsQqTt", prev)) {
			cpx = s->ux;
			cpy = s->uy;
		}
	}
}

static void ellipse(Shape *s, double cx, double cy, double rx, double ry)
{
	if (rx <= 0 || ry <= 0)
		return;
	moveTo(s, cx + rx, cy);
	arcTo(s, rx, ry, 0, 0, 1, cx, cy + ry);
	arcTo(s, rx, ry, 0, 0, 1, cx - rx, cy);
	arcTo(s, rx, ry, 0, 0, 1, cx, cy - ry);
	arcTo(s, rx, ry, 0, 0, 1, cx + rx, cy);
	closePath(s);
}

static void points(Shape *s, const char *list, Bool close)
{
	const char *p = list;
	Bool ok, first = True;

	while (p && *p) {
		double x = number(&p, &ok), y;

		if (!ok)
			break;
		y = number(&p, &ok);
		if (!ok)
			break;
		if (first)
			moveTo(s, x, y);
		else
			lineTo(s, x, y);
		first = False;
	}
	if (close && !first)
		closePath(s);
}

/* builds the geometry of a shape element; False if it is not one */
static Bool buildShape(XNode *n, Shape *s, double vw, double vh)
{
	const char *name = localName(n->name);

	if (strcmp(name, "path") == 0) {
		const char *d = attr(n, "d");

		if (d)
			parsePath(s, d);
	} else if (strcmp(name, "rect") == 0) {
		double x = length(attr(n, "x"), vw), y = length(attr(n, "y"), vh);
		double w = length(attr(n, "width"), vw), h = length(attr(n, "height"), vh);
		const char *ra = attr(n, "rx"), *rb = attr(n, "ry");
		double rx = ra ? length(ra, vw) : -1, ry = rb ? length(rb, vh) : -1;

		if (w <= 0 || h <= 0)
			return True;
		if (rx < 0)
			rx = ry;
		if (ry < 0)
			ry = rx;
		if (rx < 0)
			rx = ry = 0;
		if (rx > w / 2)
			rx = w / 2;
		if (ry > h / 2)
			ry = h / 2;
		if (rx <= 0 || ry <= 0) {
			moveTo(s, x, y);
			lineTo(s, x + w, y);
			lineTo(s, x + w, y + h);
			lineTo(s, x, y + h);
		} else {
			moveTo(s, x + rx, y);
			lineTo(s, x + w - rx, y);
			arcTo(s, rx, ry, 0, 0, 1, x + w, y + ry);
			lineTo(s, x + w, y + h - ry);
			arcTo(s, rx, ry, 0, 0, 1, x + w - rx, y + h);
			lineTo(s, x + rx, y + h);
			arcTo(s, rx, ry, 0, 0, 1, x, y + h - ry);
			lineTo(s, x, y + ry);
			arcTo(s, rx, ry, 0, 0, 1, x + rx, y);
		}
		closePath(s);
	} else if (strcmp(name, "circle") == 0) {
		double r = length(attr(n, "r"), sqrt((vw * vw + vh * vh) / 2));

		ellipse(s, length(attr(n, "cx"), vw), length(attr(n, "cy"), vh), r, r);
	} else if (strcmp(name, "ellipse") == 0) {
		ellipse(s, length(attr(n, "cx"), vw), length(attr(n, "cy"), vh), length(attr(n, "rx"), vw),
			length(attr(n, "ry"), vh));
	} else if (strcmp(name, "line") == 0) {
		moveTo(s, length(attr(n, "x1"), vw), length(attr(n, "y1"), vh));
		lineTo(s, length(attr(n, "x2"), vw), length(attr(n, "y2"), vh));
	} else if (strcmp(name, "polyline") == 0) {
		points(s, attr(n, "points"), False);
	} else if (strcmp(name, "polygon") == 0) {
		points(s, attr(n, "points"), True);
	} else {
		return False;
	}
	return True;
}

/* ------------------------------------------------------------------ */
/* Stroking                                                           */
/* ------------------------------------------------------------------ */

static void orientedPolygon(Shape *out, const double *xy, int n)
{
	double area = 0;
	int i;
	Contour *c = newContour(out);

	for (i = 0; i < n; i++) {
		int j = (i + 1) % n;

		area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
	}
	/* every piece turns the same way, so nonzero filling joins them */
	if (area < 0)
		for (i = n - 1; i >= 0; i--)
			addPoint(c, xy[2 * i], xy[2 * i + 1]);
	else
		for (i = 0; i < n; i++)
			addPoint(c, xy[2 * i], xy[2 * i + 1]);
	c->closed = True;
}

static void disc(Shape *out, double x, double y, double r)
{
	int n = (int)(r * 2) + 8, i;
	double *xy;

	if (n > 64)
		n = 64;
	xy = xalloc(sizeof(double) * 2 * (size_t)n);
	for (i = 0; i < n; i++) {
		xy[2 * i] = x + r * cos(2 * M_PI * i / n);
		xy[2 * i + 1] = y + r * sin(2 * M_PI * i / n);
	}
	orientedPolygon(out, xy, n);
	free(xy);
}

static void segment(Shape *out, double x0, double y0, double x1, double y1, double hw, int capStart, int capEnd)
{
	double dx = x1 - x0, dy = y1 - y0, len = hypot(dx, dy), nx, ny, ex0 = 0, ey0 = 0, ex1 = 0, ey1 = 0;
	double q[8];

	if (len < 1e-9)
		return;
	nx = -dy / len * hw;
	ny = dx / len * hw;
	if (capStart == 2) {
		ex0 = -dx / len * hw;
		ey0 = -dy / len * hw;
	}
	if (capEnd == 2) {
		ex1 = dx / len * hw;
		ey1 = dy / len * hw;
	}
	q[0] = x0 + nx + ex0;
	q[1] = y0 + ny + ey0;
	q[2] = x1 + nx + ex1;
	q[3] = y1 + ny + ey1;
	q[4] = x1 - nx + ex1;
	q[5] = y1 - ny + ey1;
	q[6] = x0 - nx + ex0;
	q[7] = y0 - ny + ey0;
	orientedPolygon(out, q, 4);
}

static void join(Shape *out, const double *a, const double *b, const double *c, double hw, int kind, double miter)
{
	double d1x = b[0] - a[0], d1y = b[1] - a[1], d2x = c[0] - b[0], d2y = c[1] - b[1];
	double l1 = hypot(d1x, d1y), l2 = hypot(d2x, d2y), cross, n1x, n1y, n2x, n2y;
	double tri[8];

	if (l1 < 1e-9 || l2 < 1e-9)
		return;
	if (kind == 1) {
		disc(out, b[0], b[1], hw);
		return;
	}
	cross = d1x * d2y - d1y * d2x;
	n1x = -d1y / l1 * hw;
	n1y = d1x / l1 * hw;
	n2x = -d2y / l2 * hw;
	n2y = d2x / l2 * hw;
	if (cross > 0) {	/* the outer side is the other one */
		n1x = -n1x;
		n1y = -n1y;
		n2x = -n2x;
		n2y = -n2y;
	}
	tri[0] = b[0];
	tri[1] = b[1];
	tri[2] = b[0] + n1x;
	tri[3] = b[1] + n1y;
	if (kind == 0) {
		/* miter: the tip where the outer edges meet, within the limit;
		 * the ratio of miter length to width is 1 / sin(inner angle / 2) */
		double cosT = (d1x * d2x + d1y * d2y) / (l1 * l2), half = sqrt((1 + cosT) / 2);

		if (half > 1e-6 && 1 / half <= miter) {
			double mx = n1x + n2x, my = n1y + n2y, ml = hypot(mx, my), len = hw / half;

			if (ml > 1e-9) {
				tri[4] = b[0] + mx / ml * len;
				tri[5] = b[1] + my / ml * len;
				tri[6] = b[0] + n2x;
				tri[7] = b[1] + n2y;
				orientedPolygon(out, tri, 4);
				return;
			}
		}
	}
	tri[4] = b[0] + n2x;
	tri[5] = b[1] + n2y;
	orientedPolygon(out, tri, 3);
}

/* the outline of a polyline as pieces filled nonzero */
static void strokePolyline(Shape *out, const double *p, int n, Bool closed, double hw, int cap, int joinKind,
			   double miter)
{
	int i, segs = closed ? n : n - 1;

	if (n == 1) {
		if (cap == 1)
			disc(out, p[0], p[1], hw);
		else if (cap == 2) {
			double q[8] = { p[0] - hw, p[1] - hw, p[0] + hw, p[1] - hw, p[0] + hw, p[1] + hw, p[0] - hw, p[1] + hw };

			orientedPolygon(out, q, 4);
		}
		return;
	}
	for (i = 0; i < segs; i++) {
		const double *a = p + 2 * i, *b = p + 2 * ((i + 1) % n);

		segment(out, a[0], a[1], b[0], b[1], hw, !closed && i == 0 ? cap : 0,
			!closed && i == segs - 1 ? cap : 0);
	}
	for (i = closed ? 0 : 1; i < (closed ? n : n - 1); i++)
		join(out, p + 2 * ((i + n - 1) % n), p + 2 * i, p + 2 * ((i + 1) % n), hw, joinKind, miter);
	if (!closed && cap == 1) {
		disc(out, p[0], p[1], hw);
		disc(out, p[2 * n - 2], p[2 * n - 1], hw);
	}
}

/* splits a contour by the dash pattern (device lengths) */
static void dashContour(Shape *out, const Contour *c, const double *dash, int nDash, double offset, double hw,
			int cap, int joinKind, double miter)
{
	double total = 0, pos;
	int k = 0, i, segs = c->closed ? c->n : c->n - 1;
	Bool on = True;
	double *run = xalloc(sizeof(double) * 2 * (size_t)(c->n + 2) * 2);
	int nr = 0;

	for (i = 0; i < nDash; i++)
		total += dash[i];
	if (total <= 0) {
		free(run);
		return;
	}
	pos = fmod(offset, total);
	if (pos < 0)
		pos += total;
	while (pos >= dash[k]) {
		pos -= dash[k];
		k = (k + 1) % nDash;
		on = !on;
	}
	pos = dash[k] - pos;	/* left in the current dash */
	if (on) {
		run[nr++] = c->pts[0];
		run[nr++] = c->pts[1];
	}
	for (i = 0; i < segs; i++) {
		double x0 = c->pts[2 * i], y0 = c->pts[2 * i + 1];
		double x1 = c->pts[2 * ((i + 1) % c->n)], y1 = c->pts[2 * ((i + 1) % c->n) + 1];
		double len = hypot(x1 - x0, y1 - y0), done = 0;

		while (len - done > pos) {
			double t = (done + pos) / len, x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;

			if (on) {
				run[nr++] = x;
				run[nr++] = y;
				strokePolyline(out, run, nr / 2, False, hw, cap, joinKind, miter);
				nr = 0;
			} else {
				nr = 0;
				run[nr++] = x;
				run[nr++] = y;
			}
			done += pos;
			k = (k + 1) % nDash;
			on = !on;
			pos = dash[k];
		}
		pos -= len - done;
		if (on) {
			if (nr >= 2 * (c->n + 2) * 2 - 2) {
				strokePolyline(out, run, nr / 2, False, hw, cap, joinKind, miter);
				run[0] = run[nr - 2];
				run[1] = run[nr - 1];
				nr = 2;
			}
			run[nr++] = x1;
			run[nr++] = y1;
		}
	}
	if (on && nr >= 4)
		strokePolyline(out, run, nr / 2, False, hw, cap, joinKind, miter);
	free(run);
}

/* ------------------------------------------------------------------ */
/* Canvas and rasterizer                                              */
/* ------------------------------------------------------------------ */

typedef struct {
	int w, h;
	float *px;	/* premultiplied RGBA */
} Canvas;

static Canvas *newCanvas(int w, int h)
{
	Canvas *c = xalloc(sizeof(Canvas));

	c->w = w;
	c->h = h;
	c->px = xalloc(sizeof(float) * 4 * (size_t)w * (size_t)h);
	return c;
}

static void freeCanvas(Canvas *c)
{
	if (c) {
		free(c->px);
		free(c);
	}
}

typedef struct {
	double x0, y0, x1, y1;
	int dir;
} Edge;

/* coverage (0-1) of every pixel of the shape, nonzero or even-odd */
static float *rasterize(const Shape *s, int w, int h, Bool evenOdd, int *rowMin, int *rowMax)
{
	Edge *edges;
	int ne = 0, cap = 64, i, y, k;
	float *cov = xalloc(sizeof(float) * (size_t)w * (size_t)h);
	double *xs;
	int *dirs;
	double ymin = 1e30, ymax = -1e30;

	edges = xalloc(sizeof(Edge) * (size_t)cap);
	for (i = 0; i < s->n; i++) {
		const Contour *c = &s->c[i];
		int j;

		if (c->n < 2)
			continue;
		for (j = 0; j < c->n; j++) {
			double x0 = c->pts[2 * j], y0 = c->pts[2 * j + 1];
			double x1 = c->pts[2 * ((j + 1) % c->n)], y1 = c->pts[2 * ((j + 1) % c->n) + 1];

			/* filling closes every contour */
			if (y0 == y1)
				continue;
			if (ne == cap) {
				cap *= 2;
				edges = realloc(edges, sizeof(Edge) * (size_t)cap);
				if (edges == NULL)
					abort();
			}
			if (y0 < y1) {
				edges[ne].x0 = x0;
				edges[ne].y0 = y0;
				edges[ne].x1 = x1;
				edges[ne].y1 = y1;
				edges[ne].dir = 1;
			} else {
				edges[ne].x0 = x1;
				edges[ne].y0 = y1;
				edges[ne].x1 = x0;
				edges[ne].y1 = y0;
				edges[ne].dir = -1;
			}
			if (edges[ne].y0 < ymin)
				ymin = edges[ne].y0;
			if (edges[ne].y1 > ymax)
				ymax = edges[ne].y1;
			ne++;
		}
	}
	*rowMin = (int)floor(ymin);
	*rowMax = (int)ceil(ymax);
	if (*rowMin < 0)
		*rowMin = 0;
	if (*rowMax > h)
		*rowMax = h;
	xs = xalloc(sizeof(double) * (size_t)(ne + 1));
	dirs = xalloc(sizeof(int) * (size_t)(ne + 1));
	for (y = *rowMin; y < *rowMax; y++) {
		float *row = cov + (size_t)y * (size_t)w;

		for (k = 0; k < SUBSCAN; k++) {
			double sy = y + (k + 0.5) / SUBSCAN;
			int n = 0, a, b, wind = 0;

			for (i = 0; i < ne; i++) {
				const Edge *e = &edges[i];

				if (sy < e->y0 || sy >= e->y1)
					continue;
				xs[n] = e->x0 + (e->x1 - e->x0) * (sy - e->y0) / (e->y1 - e->y0);
				dirs[n] = e->dir;
				n++;
			}
			/* insertion sort: few crossings per line */
			for (a = 1; a < n; a++)
				for (b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
					double t = xs[b];
					int td = dirs[b];

					xs[b] = xs[b - 1];
					xs[b - 1] = t;
					dirs[b] = dirs[b - 1];
					dirs[b - 1] = td;
				}
			for (a = 0; a + 1 <= n; a++) {
				Bool inside;

				wind += dirs[a];
				inside = evenOdd ? (wind & 1) != 0 : wind != 0;
				if (inside && a + 1 < n) {
					double xa = xs[a] < 0 ? 0 : xs[a], xb = xs[a + 1] > w ? w : xs[a + 1];
					int pa, pb, p;

					if (xb <= xa)
						continue;
					pa = (int)xa;
					pb = (int)xb;
					if (pa == pb) {
						row[pa] += (float)((xb - xa) / SUBSCAN);
						continue;
					}
					row[pa] += (float)((pa + 1 - xa) / SUBSCAN);
					for (p = pa + 1; p < pb; p++)
						row[p] += 1.0f / SUBSCAN;
					if (pb < w)
						row[pb] += (float)((xb - pb) / SUBSCAN);
				}
			}
		}
	}
	free(xs);
	free(dirs);
	free(edges);
	return cov;
}

/* --- gradients ----------------------------------------------------------- */

typedef struct {
	double offset;
	Color color;	/* straight alpha */
} Stop;

typedef struct {
	Bool radial;
	Bool userSpace;
	double x1, y1, x2, y2;	/* linear */
	double cx, cy, r, fx, fy;	/* radial */
	Matrix transform;
	int spread;	/* 0 pad, 1 reflect, 2 repeat */
	Stop stops[64];
	int nStops;
} Gradient;

static void gradientStops(Doc *d, XNode *g, Gradient *gr, int depth)
{
	int i;

	for (i = 0; i < g->nKids && gr->nStops < 64; i++) {
		XNode *s = g->kids[i];
		char v[256];
		Stop *st;

		if (!isElement(s, "stop"))
			continue;
		st = &gr->stops[gr->nStops++];
		st->offset = 0;
		if (getProp(d, s, "offset", v, sizeof(v)))
			st->offset = opacityValue(v);
		st->color.r = st->color.g = st->color.b = 0;
		st->color.a = 1;
		if (getProp(d, s, "stop-color", v, sizeof(v)))
			parseColor(v, &st->color);
		if (getProp(d, s, "stop-opacity", v, sizeof(v)))
			st->color.a *= (float)opacityValue(v);
		if (gr->nStops > 1 && st->offset < gr->stops[gr->nStops - 2].offset)
			st->offset = gr->stops[gr->nStops - 2].offset;
	}
	if (gr->nStops == 0 && depth < 8) {
		XNode *ref = lookupRef(d, attr(g, "href"));

		if (ref)
			gradientStops(d, ref, gr, depth + 1);
	}
}

/* attributes of a gradient, inherited through href */
static const char *gradAttr(Doc *d, XNode *g, const char *name)
{
	int depth = 0;

	while (g && depth++ < 8) {
		const char *v = attr(g, name);

		if (v)
			return v;
		g = lookupRef(d, attr(g, "href"));
	}
	return NULL;
}

static void loadGradient(Doc *d, XNode *g, Gradient *gr)
{
	const char *v;
	Bool bb;

	memset(gr, 0, sizeof(*gr));
	gr->radial = isElement(g, "radialGradient");
	v = gradAttr(d, g, "gradientUnits");
	gr->userSpace = v && strcmp(v, "userSpaceOnUse") == 0;
	bb = !gr->userSpace;
	v = gradAttr(d, g, "gradientTransform");
	gr->transform = v ? parseTransform(v) : identity;
	v = gradAttr(d, g, "spreadMethod");
	gr->spread = v && strcmp(v, "reflect") == 0 ? 1 : v && strcmp(v, "repeat") == 0 ? 2 : 0;
#define GA(name, def) ((v = gradAttr(d, g, name)) != NULL ? length(v, bb ? 1 : 100) : (def))
	if (gr->radial) {
		gr->cx = GA("cx", bb ? 0.5 : 50);
		gr->cy = GA("cy", bb ? 0.5 : 50);
		gr->r = GA("r", bb ? 0.5 : 50);
		gr->fx = gradAttr(d, g, "fx") ? GA("fx", 0) : gr->cx;
		gr->fy = gradAttr(d, g, "fy") ? GA("fy", 0) : gr->cy;
	} else {
		gr->x1 = GA("x1", 0);
		gr->y1 = GA("y1", 0);
		gr->x2 = GA("x2", bb ? 1 : 100);
		gr->y2 = GA("y2", 0);
	}
#undef GA
	/* percentages in objectBoundingBox units are fractions */
	gradientStops(d, g, gr, 0);
}

static Color stopColor(const Gradient *g, double t)
{
	int i;

	if (g->spread == 2)
		t = t - floor(t);
	else if (g->spread == 1) {
		t = fmod(fabs(t), 2.0);
		if (t > 1)
			t = 2 - t;
	}
	if (t <= g->stops[0].offset)
		return g->stops[0].color;
	for (i = 1; i < g->nStops; i++)
		if (t <= g->stops[i].offset) {
			const Stop *a = &g->stops[i - 1], *b = &g->stops[i];
			double span = b->offset - a->offset, f = span > 0 ? (t - a->offset) / span : 1;
			Color c;

			c.r = (float)(a->color.r + (b->color.r - a->color.r) * f);
			c.g = (float)(a->color.g + (b->color.g - a->color.g) * f);
			c.b = (float)(a->color.b + (b->color.b - a->color.b) * f);
			c.a = (float)(a->color.a + (b->color.a - a->color.a) * f);
			return c;
		}
	return g->stops[g->nStops - 1].color;
}

static double gradientT(const Gradient *g, double x, double y)
{
	if (!g->radial) {
		double dx = g->x2 - g->x1, dy = g->y2 - g->y1, l2 = dx * dx + dy * dy;

		return l2 > 0 ? ((x - g->x1) * dx + (y - g->y1) * dy) / l2 : 0;
	}
	{
		/* the circle through the point, from the focal point toward it */
		double fx = g->fx, fy = g->fy, cdx = g->cx - fx, cdy = g->cy - fy;
		double pdx = x - fx, pdy = y - fy, r = g->r;
		double a = pdx * pdx + pdy * pdy, b, c, disc2, s;

		if (r <= 0)
			return 1;
		if (cdx * cdx + cdy * cdy > r * r * 0.998) {	/* focal point at the edge: bring it inside */
			double k = r * 0.998 / sqrt(cdx * cdx + cdy * cdy);

			fx = g->cx - cdx * k;
			fy = g->cy - cdy * k;
			cdx = g->cx - fx;
			cdy = g->cy - fy;
			pdx = x - fx;
			pdy = y - fy;
			a = pdx * pdx + pdy * pdy;
		}
		if (a < 1e-12)
			return 0;
		b = -2 * (pdx * cdx + pdy * cdy);
		c = cdx * cdx + cdy * cdy - r * r;
		disc2 = b * b - 4 * a * c;
		if (disc2 < 0)
			disc2 = 0;
		s = (-b + sqrt(disc2)) / (2 * a);	/* the point is at 1/s of the way to the circle */
		return s > 0 ? 1 / s : 1;
	}
}

/* --- painting -------------------------------------------------------- */

typedef struct {
	Paint *paint;
	float opacity;
	Gradient grad;
	Matrix toGrad;	/* device -> gradient space */
} Fill;

static Bool setupFill(Doc *d, Fill *f, Paint *p, float opacity, const Shape *s, Matrix ctm)
{
	f->paint = p;
	f->opacity = opacity;
	if (p->type == PAINT_REF) {
		Matrix m;

		if (!isElement(p->ref, "linearGradient") && !isElement(p->ref, "radialGradient"))
			return False;	/* patterns: not drawn */
		loadGradient(d, p->ref, &f->grad);
		if (f->grad.nStops == 0)
			return False;
		if (f->grad.nStops == 1) {	/* one stop: a solid color */
			p->type = PAINT_COLOR;
			p->color = f->grad.stops[0].color;
			return True;
		}
		m = ctm;
		if (!f->grad.userSpace) {
			Matrix bb = identity;
			double w = s->maxx - s->minx, h = s->maxy - s->miny;

			if (w <= 0 || h <= 0)
				return False;
			bb.a = w;
			bb.d = h;
			bb.e = s->minx;
			bb.f = s->miny;
			m = mul(m, bb);
		}
		m = mul(m, f->grad.transform);
		f->toGrad = invert(m);
	}
	return True;
}

/* a fill or a stroke drawn: in the ink of the text given, or not (another color, a gradient) */
static void notePaint(Doc *d, const Paint *p)
{
	const RColor *t = d->colors ? &d->colors->text : NULL;

	d->painted = True;
	if (t == NULL || p->type != PAINT_COLOR || fabs(p->color.r * 255 - t->red) > 0.5 ||
	    fabs(p->color.g * 255 - t->green) > 0.5 || fabs(p->color.b * 255 - t->blue) > 0.5)
		d->inInk = False;
}

static void paintCoverage(Canvas *cv, const float *cov, int r0, int r1, Fill *f)
{
	int x, y;

	for (y = r0; y < r1; y++)
		for (x = 0; x < cv->w; x++) {
			float c = cov[(size_t)y * (size_t)cv->w + (size_t)x], a;
			Color col;
			float *d;

			if (c <= 0.0005f)
				continue;
			if (c > 1)
				c = 1;
			if (f->paint->type == PAINT_COLOR) {
				col = f->paint->color;
			} else {
				double gx, gy;

				apply(f->toGrad, x + 0.5, y + 0.5, &gx, &gy);
				col = stopColor(&f->grad, gradientT(&f->grad, gx, gy));
			}
			a = col.a * f->opacity * c;
			if (a <= 0)
				continue;
			d = cv->px + 4 * ((size_t)y * (size_t)cv->w + (size_t)x);
			d[0] = col.r * a + d[0] * (1 - a);
			d[1] = col.g * a + d[1] * (1 - a);
			d[2] = col.b * a + d[2] * (1 - a);
			d[3] = a + d[3] * (1 - a);
		}
}

/* ------------------------------------------------------------------ */
/* Rendering                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	Doc *doc;
	int w, h;
	double vw, vh;	/* viewBox size, for percentages */
	int depth;
} Ctx;

static void renderNode(Ctx *ctx, XNode *n, Canvas *cv, Matrix ctm, Style st);

static void drawShape(Ctx *ctx, XNode *n, Canvas *cv, Matrix ctm, Style *st)
{
	Shape s;
	double scale = sqrt(fabs(ctm.a * ctm.d - ctm.b * ctm.c));
	int r0, r1;

	memset(&s, 0, sizeof(s));
	s.m = ctm;
	s.tol = 0.15;
	if (!buildShape(n, &s, ctx->vw, ctx->vh) || s.n == 0) {
		freeShape(&s);
		return;
	}
	if (st->fill.type != PAINT_NONE && st->fillOpacity > 0 && !isElement(n, "line")) {
		Fill f;
		Paint p = st->fill;

		if (setupFill(ctx->doc, &f, &p, st->fillOpacity, &s, ctm)) {
			float *cov = rasterize(&s, cv->w, cv->h, st->evenOdd, &r0, &r1);

			notePaint(ctx->doc, &p);

			paintCoverage(cv, cov, r0, r1, &f);
			free(cov);
		}
	}
	if (st->stroke.type != PAINT_NONE && st->strokeOpacity > 0 && st->strokeWidth > 0) {
		Shape out;
		Fill f;
		Paint p = st->stroke;
		double hw = st->strokeWidth * scale / 2;
		int i;

		memset(&out, 0, sizeof(out));
		if (hw < 0.25)	/* hairlines stay visible, as renderers do */
			hw = 0.25;
		for (i = 0; i < s.n; i++) {
			if (st->nDash > 0) {
				double dash[16];
				int k;
				Bool any = False;

				for (k = 0; k < st->nDash; k++) {
					dash[k] = st->dash[k] * scale;
					any |= dash[k] > 0;
				}
				if (any) {
					dashContour(&out, &s.c[i], dash, st->nDash, st->dashOffset * scale, hw, st->lineCap,
						    st->lineJoin, st->miterLimit);
					continue;
				}
			}
			strokePolyline(&out, s.c[i].pts, s.c[i].n, s.c[i].closed, hw, st->lineCap, st->lineJoin,
				       st->miterLimit);
		}
		out.minx = s.minx;
		out.miny = s.miny;
		out.maxx = s.maxx;
		out.maxy = s.maxy;
		if (out.n && setupFill(ctx->doc, &f, &p, st->strokeOpacity, &out, ctm)) {
			float *cov = rasterize(&out, cv->w, cv->h, False, &r0, &r1);

			notePaint(ctx->doc, &p);
			paintCoverage(cv, cov, r0, r1, &f);
			free(cov);
		}
		freeShape(&out);
	}
	freeShape(&s);
}

/* --- <image>: a picture embedded as a data: URI (PNG) ------------------------ */

static int base64Value(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+' || c == '-')
		return 62;
	if (c == '/' || c == '_')
		return 63;
	return -1;
}

/* the bytes of base64 text (spaces and line ends skipped), malloc'ed; NULL: none */
static unsigned char *base64Decode(const char *s, size_t *size)
{
	unsigned char *out = xalloc(strlen(s) / 4 * 3 + 3);
	unsigned acc = 0;
	int bits = 0, v;
	size_t n = 0;

	for (; *s && *s != '='; s++) {
		if ((v = base64Value((unsigned char)*s)) < 0)
			continue;	/* spaces, line ends */
		acc = (acc << 6) | (unsigned)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out[n++] = (unsigned char)((acc >> bits) & 0xff);
		}
	}
	*size = n;
	if (n == 0) {
		free(out);
		return NULL;
	}
	return out;
}

/* the picture of an href "data:image/png;base64,...": NULL for another (a file is not read) */
static RImage *embeddedImage(const char *href)
{
	const char *comma;
	unsigned char *bytes;
	size_t size;
	RImage *img;

	while (href && isspace((unsigned char)*href))
		href++;
	if (href == NULL || strncmp(href, "data:", 5) != 0 || (comma = strchr(href, ',')) == NULL)
		return NULL;
	if (strncmp(href + 5, "image/png", 9) != 0 || !strstr(href, ";base64") || strstr(href, ";base64") > comma)
		return NULL;
	if ((bytes = base64Decode(comma + 1, &size)) == NULL)
		return NULL;
	img = RCreateImageFromPNGData(bytes, size);
	free(bytes);
	return img;
}

/* a pixel of the picture, premultiplied, 0-1 (outside: clear) */
static void imagePixel(const RImage *img, int x, int y, float out[4])
{
	const unsigned char *p;
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	float a;

	if (x < 0 || y < 0 || x >= (int)img->width || y >= (int)img->height) {
		out[0] = out[1] = out[2] = out[3] = 0;
		return;
	}
	p = img->data + ((size_t)y * img->width + (size_t)x) * (size_t)bpp;
	a = bpp == 4 ? p[3] / 255.0f : 1.0f;
	out[0] = p[0] / 255.0f * a;
	out[1] = p[1] / 255.0f * a;
	out[2] = p[2] / 255.0f * a;
	out[3] = a;
}

/* the picture at (u, v) of its pixels, between its four nearest (bilinear) */
static void sampleImage(const RImage *img, double u, double v, float out[4])
{
	int x0 = (int)floor(u - 0.5), y0 = (int)floor(v - 0.5), k;
	float fx = (float)(u - 0.5 - x0), fy = (float)(v - 0.5 - y0), p[4][4];

	/* the edges repeated: a picture drawn whole keeps its border */
	imagePixel(img, x0 < 0 ? 0 : x0, y0 < 0 ? 0 : y0, p[0]);
	imagePixel(img, x0 + 1 >= (int)img->width ? x0 : x0 + 1, y0 < 0 ? 0 : y0, p[1]);
	imagePixel(img, x0 < 0 ? 0 : x0, y0 + 1 >= (int)img->height ? y0 : y0 + 1, p[2]);
	imagePixel(img, x0 + 1 >= (int)img->width ? x0 : x0 + 1, y0 + 1 >= (int)img->height ? y0 : y0 + 1, p[3]);
	for (k = 0; k < 4; k++)
		out[k] = (p[0][k] * (1 - fx) + p[1][k] * fx) * (1 - fy) + (p[2][k] * (1 - fx) + p[3][k] * fx) * fy;
}

/*
 * <image x y width height preserveAspectRatio href>: the picture placed in
 * its box (xMidYMid meet unless the attribute says otherwise; none
 * stretches it; slice fills the box, cut at it), sampled at every device
 * pixel, several times a pixel when it is made smaller
 */
static void drawImage(Ctx *ctx, XNode *n, Canvas *cv, Matrix ctm)
{
	RImage *img = embeddedImage(attr(n, "href"));
	double x, y, w, h, iw, ih, sx, sy, ox, oy, minx = 1e30, miny = 1e30, maxx = -1e30, maxy = -1e30, det;
	const char *par = attr(n, "preserveAspectRatio");
	Matrix m, inv;
	int i, px, py, sub, x0, y0, x1, y1;

	if (img == NULL)
		return;
	iw = img->width;
	ih = img->height;
	x = length(attr(n, "x"), ctx->vw);
	y = length(attr(n, "y"), ctx->vh);
	w = attr(n, "width") ? length(attr(n, "width"), ctx->vw) : iw;
	h = attr(n, "height") ? length(attr(n, "height"), ctx->vh) : ih;
	if (w <= 0 || h <= 0) {
		RReleaseImage(img);
		return;
	}
	sx = w / iw;
	sy = h / ih;
	ox = x;
	oy = y;
	if (par == NULL || strncmp(par, "none", 4) != 0) {
		/* the alignment: xMin, xMid (default), xMax and the same for y */
		Bool slice = par && strstr(par, "slice") != NULL;
		double sc = slice ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
		double ax = par && strstr(par, "xMin") ? 0 : par && strstr(par, "xMax") ? 1 : 0.5;
		double ay = par && strstr(par, "YMin") ? 0 : par && strstr(par, "YMax") ? 1 : 0.5;

		ox = x + (w - iw * sc) * ax;
		oy = y + (h - ih * sc) * ay;
		sx = sy = sc;
	}
	/* picture pixels -> device */
	m = ctm;
	{
		Matrix place = identity;

		place.a = sx;
		place.d = sy;
		place.e = ox;
		place.f = oy;
		m = mul(m, place);
	}
	det = m.a * m.d - m.b * m.c;
	if (fabs(det) < 1e-12) {
		RReleaseImage(img);
		return;
	}
	inv = invert(m);
	/* the box (the picture cut at it: slice) on the device */
	for (i = 0; i < 4; i++) {
		double bx = i & 1 ? x + w : x, by = i & 2 ? y + h : y, dx, dy;

		apply(ctm, bx, by, &dx, &dy);
		minx = dx < minx ? dx : minx;
		miny = dy < miny ? dy : miny;
		maxx = dx > maxx ? dx : maxx;
		maxy = dy > maxy ? dy : maxy;
	}
	x0 = minx < 0 ? 0 : (int)floor(minx);
	y0 = miny < 0 ? 0 : (int)floor(miny);
	x1 = maxx > cv->w ? cv->w : (int)ceil(maxx);
	y1 = maxy > cv->h ? cv->h : (int)ceil(maxy);
	/* several samples a device pixel when the picture is made smaller */
	sub = (int)ceil(1.0 / sqrt(fabs(det)));
	sub = sub < 1 ? 1 : sub > 8 ? 8 : sub;
	{
		Matrix boxInv = invert(ctm);

		for (py = y0; py < y1; py++)
			for (px = x0; px < x1; px++) {
				float acc[4] = { 0, 0, 0, 0 }, smp[4], *d;
				int a, b, k;

				for (b = 0; b < sub; b++)
					for (a = 0; a < sub; a++) {
						double dx = px + (a + 0.5) / sub, dy = py + (b + 0.5) / sub, u, v, bx, by;

						apply(boxInv, dx, dy, &bx, &by);
						if (bx < x || by < y || bx > x + w || by > y + h)
							continue;	/* outside the box */
						apply(inv, dx, dy, &u, &v);
						if (u < 0 || v < 0 || u > iw || v > ih)
							continue;	/* outside the picture (meet) */
						sampleImage(img, u, v, smp);
						for (k = 0; k < 4; k++)
							acc[k] += smp[k];
					}
				if (acc[3] <= 0)
					continue;
				for (k = 0; k < 4; k++)
					acc[k] /= (float)(sub * sub);
				d = cv->px + 4 * ((size_t)py * (size_t)cv->w + (size_t)px);
				d[0] = acc[0] + d[0] * (1 - acc[3]);
				d[1] = acc[1] + d[1] * (1 - acc[3]);
				d[2] = acc[2] + d[2] * (1 - acc[3]);
				d[3] = acc[3] + d[3] * (1 - acc[3]);
			}
	}
	/* its own colors: an icon with a picture is not one drawn in the ink of the text */
	ctx->doc->painted = True;
	ctx->doc->inInk = False;
	RReleaseImage(img);
}

/* the clip of a clipPath as a coverage mask, 0-1 per pixel */
static float *clipMask(Ctx *ctx, XNode *clip, Matrix ctm, Style st, int w, int h)
{
	float *mask = xalloc(sizeof(float) * (size_t)w * (size_t)h);
	const char *units = attr(clip, "clipPathUnits");
	const char *tr = attr(clip, "transform");
	int i;

	(void)units;
	if (tr)
		ctm = mul(ctm, parseTransform(tr));
	for (i = 0; i < clip->nKids; i++) {
		XNode *k = clip->kids[i];
		Shape s;
		Style ks = st;
		Matrix m = ctm;
		const char *kt = attr(k, "transform");
		int r0, r1, j;
		float *cov;

		if (isElement(k, "use")) {
			XNode *ref = lookupRef(ctx->doc, attr(k, "href"));

			if (ref == NULL)
				continue;
			m = mul(m, parseTransform(attr(k, "transform")));
			{
				Matrix t = identity;

				t.e = length(attr(k, "x"), ctx->vw);
				t.f = length(attr(k, "y"), ctx->vh);
				m = mul(m, t);
			}
			k = ref;
			kt = attr(k, "transform");
		}
		if (kt)
			m = mul(m, parseTransform(kt));
		computeStyle(ctx->doc, k, &ks);
		memset(&s, 0, sizeof(s));
		s.m = m;
		s.tol = 0.15;
		if (!buildShape(k, &s, ctx->vw, ctx->vh) || s.n == 0) {
			freeShape(&s);
			continue;
		}
		cov = rasterize(&s, w, h, ks.clipEvenOdd, &r0, &r1);
		for (j = 0; j < w * h; j++)
			if (cov[j] > mask[j])
				mask[j] = cov[j] > 1 ? 1 : cov[j];
		free(cov);
		freeShape(&s);
	}
	return mask;
}

/* a luminance mask: the mask content rendered, then 0.2126 R + 0.7152 G + 0.0722 B times alpha */
static float *luminanceMask(Ctx *ctx, XNode *mask, Matrix ctm, int w, int h)
{
	Canvas *mc = newCanvas(w, h);
	float *m = xalloc(sizeof(float) * (size_t)w * (size_t)h);
	Style st;
	int i;

	memset(&st, 0, sizeof(st));
	st.fill.type = PAINT_COLOR;
	st.fill.color.a = 1;
	st.fillOpacity = st.strokeOpacity = 1;
	st.strokeWidth = 1;
	st.miterLimit = 4;
	st.color.a = 1;
	for (i = 0; i < mask->nKids; i++)
		renderNode(ctx, mask->kids[i], mc, ctm, st);
	for (i = 0; i < w * h; i++) {
		float *p = mc->px + 4 * (size_t)i;

		/* premultiplied: the luminance already carries the alpha */
		m[i] = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
	}
	freeCanvas(mc);
	return m;
}

/* three box blurs approximate a gaussian of deviation sigma (pixels) */
static void blurCanvas(Canvas *c, double sigma)
{
	int pass, ch, x, y, w = c->w, h = c->h;
	int r = (int)floor(sigma * sqrt(12.0 / 3 + 1) / 2 + 0.5);
	float *tmp;

	if (r < 1)
		return;
	tmp = xalloc(sizeof(float) * 4 * (size_t)(w > h ? w : h));
	for (pass = 0; pass < 3; pass++) {
		for (y = 0; y < h; y++) {
			float *row = c->px + 4 * (size_t)y * (size_t)w;

			for (ch = 0; ch < 4; ch++) {
				double acc = 0;

				for (x = -r; x <= r; x++)
					acc += x >= 0 && x < w ? row[4 * x + ch] : 0;
				for (x = 0; x < w; x++) {
					tmp[4 * x + ch] = (float)(acc / (2 * r + 1));
					if (x + r + 1 < w)
						acc += row[4 * (x + r + 1) + ch];
					if (x - r >= 0)
						acc -= row[4 * (x - r) + ch];
				}
			}
			memcpy(row, tmp, sizeof(float) * 4 * (size_t)w);
		}
		for (x = 0; x < w; x++) {
			for (ch = 0; ch < 4; ch++) {
				double acc = 0;

				for (y = -r; y <= r; y++)
					acc += y >= 0 && y < h ? c->px[4 * ((size_t)y * (size_t)w + (size_t)x) + ch] : 0;
				for (y = 0; y < h; y++) {
					tmp[4 * y + ch] = (float)(acc / (2 * r + 1));
					if (y + r + 1 < h)
						acc += c->px[4 * ((size_t)(y + r + 1) * (size_t)w + (size_t)x) + ch];
					if (y - r >= 0)
						acc -= c->px[4 * ((size_t)(y - r) * (size_t)w + (size_t)x) + ch];
				}
			}
			for (y = 0; y < h; y++)
				memcpy(c->px + 4 * ((size_t)y * (size_t)w + (size_t)x), tmp + 4 * y, sizeof(float) * 4);
		}
	}
	free(tmp);
}

/*
 * Filters: their primitives in order, each from its inputs (in, in2:
 * SourceGraphic, SourceAlpha, the result of an earlier one by its name,
 * else the one before) to its result: feFlood, feColorMatrix (matrix,
 * saturate, hueRotate, luminanceToAlpha), feOffset, feGaussianBlur,
 * feComposite (over, in, out, atop, xor, arithmetic), feBlend (normal,
 * multiply, screen, darken, lighten), feMerge. The drop shadows of the
 * icon themes (the shape over its blurred, moved alpha) so. Another
 * primitive passes its input on. Lengths in the user space of the element.
 */
#define MAX_RESULTS 16

typedef struct {
	Canvas *source, *alpha, *previous;
	char *names[MAX_RESULTS];
	Canvas *canvases[MAX_RESULTS];
	int count;
} FilterRun;

static Canvas *copyCanvas(const Canvas *c)
{
	Canvas *n = newCanvas(c->w, c->h);

	memcpy(n->px, c->px, sizeof(float) * 4 * (size_t)c->w * (size_t)c->h);
	return n;
}

/* an input by its name (not owned) */
static Canvas *filterInput(FilterRun *r, const char *in)
{
	int i;

	if (in == NULL || *in == 0)
		return r->previous;
	if (strcmp(in, "SourceGraphic") == 0)
		return r->source;
	if (strcmp(in, "SourceAlpha") == 0) {
		if (r->alpha == NULL) {
			size_t k, n = (size_t)r->source->w * (size_t)r->source->h;

			r->alpha = newCanvas(r->source->w, r->source->h);
			for (k = 0; k < n; k++)
				r->alpha->px[4 * k + 3] = r->source->px[4 * k + 3];
		}
		return r->alpha;
	}
	for (i = r->count - 1; i >= 0; i--)
		if (r->names[i] && strcmp(r->names[i], in) == 0)
			return r->canvases[i];
	/* BackgroundImage and what is not known: clear */
	return NULL;
}

/* a over b (premultiplied) into out */
static void overPixel(const float *a, const float *b, float *out)
{
	int k;

	for (k = 0; k < 4; k++)
		out[k] = a[k] + b[k] * (1 - a[3]);
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void colorMatrix(Canvas *c, XNode *fe)
{
	const char *type = attr(fe, "type"), *values = attr(fe, "values");
	double m[20] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
	size_t k, n = (size_t)c->w * (size_t)c->h;
	int i;

	if (type == NULL || strcmp(type, "matrix") == 0) {
		const char *p = values;

		for (i = 0; p && i < 20; i++) {
			char *end;
			double v;

			while (*p && (isspace((unsigned char)*p) || *p == ','))
				p++;
			v = strtod(p, &end);
			if (end == p)
				break;
			m[i] = v;
			p = end;
		}
	} else if (strcmp(type, "saturate") == 0) {
		double sv = values ? atof(values) : 1;

		m[0] = 0.213 + 0.787 * sv; m[1] = 0.715 - 0.715 * sv; m[2] = 0.072 - 0.072 * sv;
		m[5] = 0.213 - 0.213 * sv; m[6] = 0.715 + 0.285 * sv; m[7] = 0.072 - 0.072 * sv;
		m[10] = 0.213 - 0.213 * sv; m[11] = 0.715 - 0.715 * sv; m[12] = 0.072 + 0.928 * sv;
	} else if (strcmp(type, "hueRotate") == 0) {
		double a = (values ? atof(values) : 0) * M_PI / 180, cs = cos(a), sn = sin(a);

		m[0] = 0.213 + cs * 0.787 - sn * 0.213; m[1] = 0.715 - cs * 0.715 - sn * 0.715;
		m[2] = 0.072 - cs * 0.072 + sn * 0.928;
		m[5] = 0.213 - cs * 0.213 + sn * 0.143; m[6] = 0.715 + cs * 0.285 + sn * 0.140;
		m[7] = 0.072 - cs * 0.072 - sn * 0.283;
		m[10] = 0.213 - cs * 0.213 - sn * 0.787; m[11] = 0.715 - cs * 0.715 + sn * 0.715;
		m[12] = 0.072 + cs * 0.928 + sn * 0.072;
	} else if (strcmp(type, "luminanceToAlpha") == 0) {
		memset(m, 0, sizeof(m));
		m[15] = 0.2125;
		m[16] = 0.7154;
		m[17] = 0.0721;
	}
	for (k = 0; k < n; k++) {
		float *p = c->px + 4 * k, a = p[3], u[4], o[4];

		/* on the colors themselves, not premultiplied */
		for (i = 0; i < 3; i++)
			u[i] = a > 0 ? p[i] / a : 0;
		u[3] = a;
		for (i = 0; i < 4; i++)
			o[i] = clampf((float)(m[5 * i] * u[0] + m[5 * i + 1] * u[1] + m[5 * i + 2] * u[2] +
					      m[5 * i + 3] * u[3] + m[5 * i + 4]), 0, 1);
		for (i = 0; i < 3; i++)
			p[i] = o[i] * o[3];
		p[3] = o[3];
	}
}

/* moved by (dx, dy) device pixels, the nearest whole pixel */
static void offsetCanvas(Canvas *c, double dx, double dy)
{
	int ox = (int)floor(dx + 0.5), oy = (int)floor(dy + 0.5), x, y;
	Canvas *src;

	if (ox == 0 && oy == 0)
		return;
	src = copyCanvas(c);
	memset(c->px, 0, sizeof(float) * 4 * (size_t)c->w * (size_t)c->h);
	for (y = 0; y < c->h; y++)
		for (x = 0; x < c->w; x++) {
			int sx = x - ox, sy = y - oy;

			if (sx >= 0 && sy >= 0 && sx < c->w && sy < c->h)
				memcpy(c->px + 4 * ((size_t)y * (size_t)c->w + (size_t)x),
				       src->px + 4 * ((size_t)sy * (size_t)c->w + (size_t)sx), sizeof(float) * 4);
		}
	freeCanvas(src);
}

static void compositeCanvas(Canvas *out, const Canvas *a, const Canvas *b, XNode *fe)
{
	const char *op = attr(fe, "operator");
	double k1 = 0, k2 = 0, k3 = 0, k4 = 0;
	size_t i, n = (size_t)out->w * (size_t)out->h;
	static const float clear[4] = { 0, 0, 0, 0 };

	if (op && strcmp(op, "arithmetic") == 0) {
		k1 = attr(fe, "k1") ? atof(attr(fe, "k1")) : 0;
		k2 = attr(fe, "k2") ? atof(attr(fe, "k2")) : 0;
		k3 = attr(fe, "k3") ? atof(attr(fe, "k3")) : 0;
		k4 = attr(fe, "k4") ? atof(attr(fe, "k4")) : 0;
	}
	for (i = 0; i < n; i++) {
		const float *pa = a ? a->px + 4 * i : clear, *pb = b ? b->px + 4 * i : clear;
		float *o = out->px + 4 * i;
		int k;

		for (k = 0; k < 4; k++) {
			float v;

			if (op == NULL || strcmp(op, "over") == 0)
				v = pa[k] + pb[k] * (1 - pa[3]);
			else if (strcmp(op, "in") == 0)
				v = pa[k] * pb[3];
			else if (strcmp(op, "out") == 0)
				v = pa[k] * (1 - pb[3]);
			else if (strcmp(op, "atop") == 0)
				v = pa[k] * pb[3] + pb[k] * (1 - pa[3]);
			else if (strcmp(op, "xor") == 0)
				v = pa[k] * (1 - pb[3]) + pb[k] * (1 - pa[3]);
			else if (strcmp(op, "arithmetic") == 0)
				v = (float)(k1 * pa[k] * pb[k] + k2 * pa[k] + k3 * pb[k] + k4);
			else
				v = pa[k] + pb[k] * (1 - pa[3]);
			o[k] = clampf(v, 0, 1);
		}
		for (k = 0; k < 3; k++)
			o[k] = o[k] > o[3] ? o[3] : o[k];
	}
}

/* in over in2 in a mode (premultiplied: the formulas of Compositing and Blending) */
static void blendCanvas(Canvas *out, const Canvas *a, const Canvas *b, const char *mode)
{
	size_t i, n = (size_t)out->w * (size_t)out->h;
	static const float clear[4] = { 0, 0, 0, 0 };

	for (i = 0; i < n; i++) {
		const float *s = a ? a->px + 4 * i : clear, *d = b ? b->px + 4 * i : clear;
		float *o = out->px + 4 * i;
		int k;

		for (k = 0; k < 3; k++) {
			float cs = s[k], cb = d[k], mixed;

			if (mode && strcmp(mode, "multiply") == 0)
				mixed = cs * cb;
			else if (mode && strcmp(mode, "screen") == 0)
				mixed = cs * d[3] + cb * s[3] - cs * cb;
			else if (mode && strcmp(mode, "darken") == 0)
				mixed = cs * d[3] < cb * s[3] ? cs * d[3] : cb * s[3];
			else if (mode && strcmp(mode, "lighten") == 0)
				mixed = cs * d[3] > cb * s[3] ? cs * d[3] : cb * s[3];
			else
				mixed = cs * d[3];	/* normal */
			o[k] = clampf(mixed + cs * (1 - d[3]) + cb * (1 - s[3]), 0, 1);
		}
		o[3] = s[3] + d[3] * (1 - s[3]);
	}
}

static void applyFilter(Ctx *ctx, XNode *filter, Canvas *cv, Matrix ctm)
{
	double scale = sqrt(fabs(ctm.a * ctm.d - ctm.b * ctm.c));
	FilterRun r;
	int i;

	memset(&r, 0, sizeof(r));
	r.source = copyCanvas(cv);
	r.previous = r.source;
	for (i = 0; i < filter->nKids; i++) {
		XNode *fe = filter->kids[i];
		const char *name = localName(fe->name), *result = attr(fe, "result");
		Canvas *in = filterInput(&r, attr(fe, "in")), *out;

		if (strncmp(name, "fe", 2) != 0)
			continue;
		out = newCanvas(cv->w, cv->h);
		if (strcmp(name, "feFlood") == 0) {
			char v[128];
			Color c = { 0, 0, 0, 1 };
			float op = 1;
			size_t k, n = (size_t)cv->w * (size_t)cv->h;

			if (getProp(ctx->doc, fe, "flood-color", v, sizeof(v)))
				parseColor(v, &c);
			if (getProp(ctx->doc, fe, "flood-opacity", v, sizeof(v)))
				op = (float)opacityValue(v);
			op *= c.a;
			for (k = 0; k < n && op > 0; k++) {
				out->px[4 * k] = c.r * op;
				out->px[4 * k + 1] = c.g * op;
				out->px[4 * k + 2] = c.b * op;
				out->px[4 * k + 3] = op;
			}
		} else if (strcmp(name, "feMerge") == 0) {
			int j;

			for (j = 0; j < fe->nKids; j++) {
				Canvas *m = isElement(fe->kids[j], "feMergeNode") ? filterInput(&r, attr(fe->kids[j], "in")) : NULL;
				size_t k, n = (size_t)cv->w * (size_t)cv->h;

				for (k = 0; m && k < n; k++)
					overPixel(m->px + 4 * k, out->px + 4 * k, out->px + 4 * k);
			}
		} else if (strcmp(name, "feComposite") == 0) {
			compositeCanvas(out, in, filterInput(&r, attr(fe, "in2")), fe);
		} else if (strcmp(name, "feBlend") == 0) {
			blendCanvas(out, in, filterInput(&r, attr(fe, "in2")), attr(fe, "mode"));
		} else {
			if (in)
				memcpy(out->px, in->px, sizeof(float) * 4 * (size_t)cv->w * (size_t)cv->h);
			if (strcmp(name, "feColorMatrix") == 0) {
				colorMatrix(out, fe);
			} else if (strcmp(name, "feOffset") == 0) {
				double dx = attr(fe, "dx") ? atof(attr(fe, "dx")) : 0, dy = attr(fe, "dy") ? atof(attr(fe, "dy")) : 0;

				offsetCanvas(out, ctm.a * dx + ctm.c * dy, ctm.b * dx + ctm.d * dy);
			} else if (strcmp(name, "feGaussianBlur") == 0) {
				const char *sd = attr(fe, "stdDeviation");

				if (sd)
					blurCanvas(out, atof(sd) * scale);
			}
		}
		if (r.count < MAX_RESULTS) {
			r.names[r.count] = result ? strdup(result) : NULL;
			r.canvases[r.count++] = out;
		} else {
			freeCanvas(r.canvases[MAX_RESULTS - 1]);
			free(r.names[MAX_RESULTS - 1]);
			r.names[MAX_RESULTS - 1] = result ? strdup(result) : NULL;
			r.canvases[MAX_RESULTS - 1] = out;
		}
		r.previous = out;
	}
	memcpy(cv->px, r.previous->px, sizeof(float) * 4 * (size_t)cv->w * (size_t)cv->h);
	for (i = 0; i < r.count; i++) {
		freeCanvas(r.canvases[i]);
		free(r.names[i]);
	}
	freeCanvas(r.alpha);
	freeCanvas(r.source);
}

static void renderChildren(Ctx *ctx, XNode *n, Canvas *cv, Matrix ctm, Style st)
{
	int i;

	for (i = 0; i < n->nKids; i++)
		renderNode(ctx, n->kids[i], cv, ctm, st);
}

static void renderNode(Ctx *ctx, XNode *n, Canvas *cv, Matrix ctm, Style st)
{
	const char *name = localName(n->name);
	char v[512];
	double opacity = 1;
	XNode *clip = NULL, *mask = NULL, *filter = NULL;
	Canvas *target = cv;

	if (ctx->depth > MAX_DEPTH)
		return;
	/* what is never drawn directly */
	if (strcmp(name, "defs") == 0 || strcmp(name, "clipPath") == 0 || strcmp(name, "mask") == 0 ||
	    strcmp(name, "linearGradient") == 0 || strcmp(name, "radialGradient") == 0 ||
	    strcmp(name, "symbol") == 0 || strcmp(name, "style") == 0 || strcmp(name, "title") == 0 ||
	    strcmp(name, "desc") == 0 || strcmp(name, "metadata") == 0 || strcmp(name, "filter") == 0 ||
	    strcmp(name, "pattern") == 0 || strcmp(name, "marker") == 0 || strcmp(name, "text") == 0 ||
	    (strchr(n->name, ':') && strncmp(n->name, "svg:", 4) != 0))
		return;
	if (getProp(ctx->doc, n, "display", v, sizeof(v)) && strcmp(v, "none") == 0)
		return;
	{
		const char *tr = attr(n, "transform");

		if (tr)
			ctm = mul(ctm, parseTransform(tr));
	}
	computeStyle(ctx->doc, n, &st);
	if (getProp(ctx->doc, n, "opacity", v, sizeof(v)))
		opacity = opacityValue(v);
	if (opacity <= 0)
		return;
	if (getProp(ctx->doc, n, "clip-path", v, sizeof(v)) && strncmp(v, "url(", 4) == 0)
		clip = lookupRef(ctx->doc, v);
	if (getProp(ctx->doc, n, "mask", v, sizeof(v)) && strncmp(v, "url(", 4) == 0)
		mask = lookupRef(ctx->doc, v);
	if (getProp(ctx->doc, n, "filter", v, sizeof(v)) && strncmp(v, "url(", 4) == 0)
		filter = lookupRef(ctx->doc, v);
	/* a layer when the element is composited as a whole */
	if (opacity < 1 || clip || mask || filter)
		target = newCanvas(cv->w, cv->h);
	ctx->depth++;
	if (strcmp(name, "g") == 0 || strcmp(name, "svg") == 0 || strcmp(name, "a") == 0 ||
	    strcmp(name, "switch") == 0) {
		Matrix m = ctm;

		if (strcmp(name, "svg") == 0 && n->parent) {	/* a nested viewport: its position */
			Matrix t = identity;

			t.e = length(attr(n, "x"), ctx->vw);
			t.f = length(attr(n, "y"), ctx->vh);
			m = mul(m, t);
		}
		renderChildren(ctx, n, target, m, st);
	} else if (strcmp(name, "use") == 0) {
		XNode *ref = lookupRef(ctx->doc, attr(n, "href"));

		if (ref && ctx->depth < 16) {
			Matrix t = identity;

			t.e = length(attr(n, "x"), ctx->vw);
			t.f = length(attr(n, "y"), ctx->vh);
			if (isElement(ref, "symbol"))
				renderChildren(ctx, ref, target, mul(ctm, t), st);
			else {
				/* the referenced element, styled as a child of <use> */
				Style rs = st;

				renderNode(ctx, ref, target, mul(ctm, t), rs);
			}
		}
	} else if (strcmp(name, "image") == 0) {
		if (!st.hidden)
			drawImage(ctx, n, target, ctm);
	} else if (!st.hidden) {
		drawShape(ctx, n, target, ctm, &st);
	}
	ctx->depth--;
	if (target != cv) {
		int i, w = cv->w, h = cv->h;
		float *cm = clip ? clipMask(ctx, clip, ctm, st, w, h) : NULL;
		float *mm = mask ? luminanceMask(ctx, mask, ctm, w, h) : NULL;

		if (filter)
			applyFilter(ctx, filter, target, ctm);
		for (i = 0; i < w * h; i++) {
			float *s = target->px + 4 * (size_t)i, *d = cv->px + 4 * (size_t)i;
			float k = (float)opacity * (cm ? cm[i] : 1) * (mm ? mm[i] : 1), a = s[3] * k;

			if (a <= 0)
				continue;
			d[0] = s[0] * k + d[0] * (1 - a);
			d[1] = s[1] * k + d[1] * (1 - a);
			d[2] = s[2] * k + d[2] * (1 - a);
			d[3] = a + d[3] * (1 - a);
		}
		free(cm);
		free(mm);
		freeCanvas(target);
	}
}

/* ------------------------------------------------------------------ */
/* Entry points                                                       */
/* ------------------------------------------------------------------ */

/* the natural size of a document: width/height, else the viewBox, else 16 */
static void naturalSize(XNode *root, double *w, double *h, double vb[4], Bool *haveVB)
{
	const char *vbs = attr(root, "viewBox"), *ws = attr(root, "width"), *hs = attr(root, "height");
	const char *p = vbs;
	Bool ok = True;
	int i;

	*haveVB = False;
	if (vbs) {
		for (i = 0; i < 4 && ok; i++)
			vb[i] = number(&p, &ok);
		*haveVB = ok && vb[2] > 0 && vb[3] > 0;
	}
	*w = ws && !strchr(ws, '%') ? length(ws, 0) : *haveVB ? vb[2] : 16;
	*h = hs && !strchr(hs, '%') ? length(hs, 0) : *haveVB ? vb[3] : 16;
	if (*w <= 0)
		*w = *haveVB ? vb[2] : 16;
	if (*h <= 0)
		*h = *haveVB ? vb[3] : 16;
}

RImage *RRenderSVG(const char *data, size_t len, int width, int height)
{
	return RRenderSVGWithColors(data, len, width, height, NULL);
}

RImage *RRenderSVGWithColors(const char *data, size_t len, int width, int height, const RIconColors *colors)
{
	return RRenderSVGInColors(data, len, width, height, colors, NULL);
}

RImage *RRenderSVGInColors(const char *data, size_t len, int width, int height, const RIconColors *colors, int *inInk)
{
	XNode *root;
	Doc doc;
	Ctx ctx;
	Canvas *cv;
	Style st;
	Matrix m = identity;
	double nw, nh, vb[4];
	Bool haveVB;
	RImage *img;
	int i;

	if (inInk)
		*inInk = 0;
	root = parseXML(data, len);
	if (root == NULL) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	naturalSize(root, &nw, &nh, vb, &haveVB);
	if (width <= 0 && height <= 0) {
		width = (int)ceil(nw);
		height = (int)ceil(nh);
	} else if (width <= 0) {
		width = (int)ceil(height * nw / nh);
	} else if (height <= 0) {
		height = (int)ceil(width * nh / nw);
	}
	if (width < 1 || height < 1 || width > 8192 || height > 8192) {
		freeNode(root);
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	if (!haveVB) {
		vb[0] = vb[1] = 0;
		vb[2] = nw;
		vb[3] = nh;
	}
	{
		/* preserveAspectRatio xMidYMid meet (the default; "none" stretches) */
		const char *par = attr(root, "preserveAspectRatio");
		double sx = width / vb[2], sy = height / vb[3];

		if (par && strncmp(par, "none", 4) == 0) {
			m.a = sx;
			m.d = sy;
			m.e = -vb[0] * sx;
			m.f = -vb[1] * sy;
		} else {
			double s = sx < sy ? sx : sy;

			m.a = m.d = s;
			m.e = (width - vb[2] * s) / 2 - vb[0] * s;
			m.f = (height - vb[3] * s) / 2 - vb[1] * s;
		}
	}
	memset(&doc, 0, sizeof(doc));
	doc.root = root;
	doc.colors = colors;
	doc.inInk = True;
	collectIds(&doc, root);
	memset(&ctx, 0, sizeof(ctx));
	ctx.doc = &doc;
	ctx.w = width;
	ctx.h = height;
	ctx.vw = vb[2];
	ctx.vh = vb[3];
	memset(&st, 0, sizeof(st));
	st.fill.type = PAINT_COLOR;	/* black */
	st.fill.color.a = 1;
	st.stroke.type = PAINT_NONE;
	st.fillOpacity = st.strokeOpacity = 1;
	st.strokeWidth = 1;
	st.miterLimit = 4;
	st.color.a = 1;
	cv = newCanvas(width, height);
	renderNode(&ctx, root, cv, m, st);

	img = RCreateImage((unsigned)width, (unsigned)height, 1);
	if (img) {
		for (i = 0; i < width * height; i++) {
			float *p = cv->px + 4 * (size_t)i;
			unsigned char *o = img->data + 4 * (size_t)i;
			float a = p[3] > 1 ? 1 : p[3];

			if (a <= 0) {
				o[0] = o[1] = o[2] = o[3] = 0;
				continue;
			}
			o[0] = (unsigned char)(clamp01(p[0] / a) * 255 + 0.5f);
			o[1] = (unsigned char)(clamp01(p[1] / a) * 255 + 0.5f);
			o[2] = (unsigned char)(clamp01(p[2] / a) * 255 + 0.5f);
			o[3] = (unsigned char)(a * 255 + 0.5f);
		}
	}
	freeCanvas(cv);
	if (inInk)
		*inInk = doc.painted && doc.inInk;
	for (i = 0; i < doc.nRules; i++) {
		free(doc.rules[i].selector);
		free(doc.rules[i].decls);
	}
	free(doc.rules);
	free(doc.ids);
	freeNode(root);
	return img;
}

RImage *RLoadSVG(const char *file, int width, int height)
{
	return RLoadSVGWithColors(file, width, height, NULL);
}

RImage *RLoadSVGWithColors(const char *file, int width, int height, const RIconColors *colors)
{
	return RLoadSVGInColors(file, width, height, colors, NULL);
}

RImage *RLoadSVGInColors(const char *file, int width, int height, const RIconColors *colors, int *inInk)
{
	FILE *f = fopen(file, "rb");
	char *data;
	long len;
	RImage *img;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0 || len > (64L << 20)) {
		fclose(f);
		RErrorCode = RERR_READ;
		return NULL;
	}
	data = xalloc((size_t)len + 1);
	if (fread(data, 1, (size_t)len, f) != (size_t)len) {
		fclose(f);
		free(data);
		RErrorCode = RERR_READ;
		return NULL;
	}
	fclose(f);
	img = RRenderSVGInColors(data, (size_t)len, width, height, colors, inInk);
	free(data);
	return img;
}
