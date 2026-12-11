/*
 * htmlhints.c -- the presentational hints of HTML given in prose
 *
 * HTML Standard, 15: what attributes such as bgcolor, width, cellpadding,
 * <font size> or hspace say of an element's style, as CSS declarations
 * for the cascade; the rules of the user agent level given in prose (the
 * margin collapsing quirks, the th of 15.3.8); and the microsyntaxes they
 * are read by (2.3.4, 2.3.6). The hints given as CSS are in the user
 * agent style sheet (htmlstyle.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "htmlstyleP.h"
#include "csscolorP.h"

#include "webbaseP.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

/* the largest a parsed integer may be: what the standard's reflecting IDL attributes hold (long) */
#define MAX_INTEGER 2147483647L
/* the legacy color's limits (2.3.6) */
#define LEGACY_COLOR_LENGTH 128
#define LEGACY_COMPONENT_LENGTH 8
/* the body's margin when its attributes give none (15.3.2), in px */
#define BODY_MARGIN 8
/* fraction digits a CSS number is written with */
#define NUMBER_DIGITS 6

static int isWhitespace(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

static int isDigit(int c)
{
	return c >= '0' && c <= '9';
}

static int hexValue(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int sameName(const char *a, const char *b)
{
	if (a == NULL)
		return 0;
	for (; *a && *b; a++, b++)
		if (lowerASCII((unsigned char)*a) != lowerASCII((unsigned char)*b))
			return 0;
	return *a == *b;
}

/* ------------------------------------------------------------------ */
/* Microsyntaxes                                                      */
/* ------------------------------------------------------------------ */

int W_HTMLParseInteger(const char *text, long *value)
{
	const char *p = text;
	int negative = 0;
	long n = 0;

	if (p == NULL)
		return 0;
	while (isWhitespace((unsigned char)*p))
		p++;
	if (*p == '-') {
		negative = 1;
		p++;
	} else if (*p == '+')
		p++;
	if (!isDigit((unsigned char)*p))
		return 0;
	for (; isDigit((unsigned char)*p); p++) {
		n = n * 10 + (*p - '0');
		if (n > MAX_INTEGER)
			return 0;
	}
	*value = negative ? -n : n;
	return 1;
}

int W_HTMLParseNonNegativeInteger(const char *text, long *value)
{
	long n;

	if (!W_HTMLParseInteger(text, &n) || n < 0)
		return 0;
	*value = n;
	return 1;
}

int W_HTMLParseDimension(const char *text, double *value, int *percentage)
{
	const char *p = text;
	double n = 0;

	if (p == NULL)
		return 0;
	while (isWhitespace((unsigned char)*p))
		p++;
	if (!isDigit((unsigned char)*p))
		return 0;
	for (; isDigit((unsigned char)*p); p++)
		n = n * 10 + (*p - '0');
	*percentage = 0;
	if (*p == '.') {
		p++;
		if (isDigit((unsigned char)*p)) {
			double divisor = 1;

			for (; isDigit((unsigned char)*p); p++) {
				divisor *= 10;
				n += (*p - '0') / divisor;
			}
		}
	}
	/* the current dimension value */
	*percentage = *p == '%';
	*value = n;
	return 1;
}

int W_HTMLParseNonzeroDimension(const char *text, double *value, int *percentage)
{
	return W_HTMLParseDimension(text, value, percentage) && *value != 0;
}

/* the next code point of UTF-8 text (one that is not valid: a byte of its own) */
static unsigned nextCodePoint(const unsigned char **p)
{
	const unsigned char *s = *p;
	unsigned c = *s;
	int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;

	for (int i = 1; i <= extra; i++) {
		if ((s[i] & 0xC0) != 0x80) {
			extra = 0;
			break;
		}
	}
	if (extra) {
		c &= 0x3F >> extra;
		for (int i = 1; i <= extra; i++)
			c = (c << 6) | (s[i] & 0x3F);
	}
	*p = s + 1 + extra;
	return c;
}

int W_HTMLParseLegacyColor(const char *text, unsigned char rgb[3])
{
	const unsigned char *p, *end;
	char input[LEGACY_COLOR_LENGTH + 3];	/* and the zeros that make it a multiple of three */
	int n = 0, length;

	if (text == NULL || *text == 0)
		return 0;
	p = (const unsigned char *)text;
	end = p + strlen(text);
	while (p < end && isWhitespace(*p))
		p++;
	while (end > p && isWhitespace(end[-1]))
		end--;
	{
		char name[32];
		size_t k = (size_t)(end - p);

		if (k < sizeof(name)) {
			memcpy(name, p, k);
			name[k] = 0;
			if (sameName(name, "transparent"))
				return 0;
			if (W_CSSNamedColor(name, rgb))
				return 1;
			if (k == 4 && name[0] == '#' && hexValue(name[1]) >= 0 && hexValue(name[2]) >= 0
			    && hexValue(name[3]) >= 0) {
				for (int i = 0; i < 3; i++)
					rgb[i] = (unsigned char)(hexValue(name[i + 1]) * 17);
				return 1;
			}
		}
	}
	/* code points past U+FFFF as "00", the first 128 characters, the "#" off, what is not a hex digit a "0" */
	while (p < end && n < LEGACY_COLOR_LENGTH) {
		unsigned c = nextCodePoint(&p);

		if (c > 0xFFFF) {
			input[n++] = '0';
			if (n < LEGACY_COLOR_LENGTH)
				input[n++] = '0';
		} else
			input[n++] = c < 0x80 && hexValue((int)c) >= 0 ? (char)c : (c == '#' ? '#' : '0');
	}
	if (n > 0 && input[0] == '#') {
		memmove(input, input + 1, (size_t)--n);
	}
	for (int i = 0; i < n; i++)
		if (hexValue(input[i]) < 0)
			input[i] = '0';
	while (n == 0 || n % 3)
		input[n++] = '0';
	length = n / 3;
	{
		const char *component[3] = { input, input + length, input + 2 * length };

		if (length > LEGACY_COMPONENT_LENGTH) {
			for (int i = 0; i < 3; i++)
				component[i] += length - LEGACY_COMPONENT_LENGTH;
			length = LEGACY_COMPONENT_LENGTH;
		}
		while (length > 2 && component[0][0] == '0' && component[1][0] == '0' && component[2][0] == '0') {
			for (int i = 0; i < 3; i++)
				component[i]++;
			length--;
		}
		if (length > 2)
			length = 2;
		for (int i = 0; i < 3; i++) {
			int v = 0;

			for (int k = 0; k < length; k++)
				v = v * 16 + hexValue(component[i][k]);
			rgb[i] = (unsigned char)v;
		}
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Writing the declarations                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	void (*add)(void *data, const char *property, const char *value);
	void *data;
} Out;

/* a number in CSS (no locale's decimal point): its integer part and up to NUMBER_DIGITS fraction digits */
static void writeNumber(char *buffer, size_t size, double n, const char *unit)
{
	long scale = 1, whole, fraction;
	int digits = NUMBER_DIGITS;

	for (int i = 0; i < NUMBER_DIGITS; i++)
		scale *= 10;
	if (n < 0)
		n = 0;
	whole = (long)n;
	fraction = (long)((n - (double)whole) * (double)scale + 0.5);
	if (fraction >= scale) {
		whole++;
		fraction -= scale;
	}
	while (digits > 0 && fraction && fraction % 10 == 0) {
		fraction /= 10;
		digits--;
	}
	if (fraction)
		snprintf(buffer, size, "%ld.%0*ld%s", whole, digits, fraction, unit);
	else
		snprintf(buffer, size, "%ld%s", whole, unit);
}

static void add(const Out *o, const char *property, const char *value)
{
	o->add(o->data, property, value);
}

/* the properties (NULL ended) set to value */
static void addAll(const Out *o, const char *const *properties, const char *value)
{
	for (; *properties; properties++)
		add(o, *properties, value);
}

static void addPixels(const Out *o, const char *const *properties, double px)
{
	char value[64];

	writeNumber(value, sizeof(value), px, "px");
	addAll(o, properties, value);
}

static const char *const marginTopBottom[] = { "margin-top", "margin-bottom", NULL };
static const char *const marginLeftRight[] = { "margin-left", "margin-right", NULL };
static const char *const borderWidths[] = {
	"border-top-width", "border-right-width", "border-bottom-width", "border-left-width", NULL
};
static const char *const borderStyles[] = {
	"border-top-style", "border-right-style", "border-bottom-style", "border-left-style", NULL
};
static const char *const borderColors[] = {
	"border-top-color", "border-right-color", "border-bottom-color", "border-left-color", NULL
};
static const char *const paddings[] = { "padding-top", "padding-right", "padding-bottom", "padding-left", NULL };

/* "maps to the pixel length property" (15.2) */
static void mapPixelLength(const Out *o, const W_DomNode *e, const char *attribute, const char *const *properties)
{
	long n;

	if (W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, attribute), &n))
		addPixels(o, properties, (double)n);
}

/* "maps to the dimension property", "(ignoring zero)" */
static void mapDimension(const Out *o, const W_DomNode *e, const char *attribute, int ignoringZero,
			 const char *const *properties)
{
	const char *text = W_DomAttributeValue(e, attribute);
	double n;
	int percentage;
	char value[64];

	if (!(ignoringZero ? W_HTMLParseNonzeroDimension(text, &n, &percentage)
	      : W_HTMLParseDimension(text, &n, &percentage)))
		return;
	writeNumber(value, sizeof(value), n, percentage ? "%" : "px");
	addAll(o, properties, value);
}

static void mapDimensionTo(const Out *o, const W_DomNode *e, const char *attribute, int ignoringZero,
			   const char *property)
{
	const char *properties[] = { property, NULL };

	mapDimension(o, e, attribute, ignoringZero, properties);
}

/* width and height "map to the aspect-ratio property" (integers), or "(using dimension rules)" */
static void mapAspectRatio(const Out *o, const W_DomNode *e, int dimensionRules)
{
	const char *w = W_DomAttributeValue(e, "width"), *h = W_DomAttributeValue(e, "height");
	double x, y;
	char value[160], a[64], b[64];

	if (w == NULL || h == NULL)
		return;
	if (dimensionRules) {
		int px, py;

		if (!W_HTMLParseDimension(w, &x, &px) || !W_HTMLParseDimension(h, &y, &py) || px || py)
			return;
	} else {
		long nx, ny;

		if (!W_HTMLParseNonNegativeInteger(w, &nx) || !W_HTMLParseNonNegativeInteger(h, &ny))
			return;
		x = (double)nx;
		y = (double)ny;
	}
	writeNumber(a, sizeof(a), x, "");
	writeNumber(b, sizeof(b), y, "");
	snprintf(value, sizeof(value), "auto %s / %s", a, b);
	add(o, "aspect-ratio", value);
}

/* a legacy color attribute setting properties */
static void mapLegacyColor(const Out *o, const W_DomNode *e, const char *attribute, const char *const *properties)
{
	unsigned char rgb[3];
	char value[16];

	if (!W_HTMLParseLegacyColor(W_DomAttributeValue(e, attribute), rgb))
		return;
	snprintf(value, sizeof(value), "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
	addAll(o, properties, value);
}

static void mapLegacyColorTo(const Out *o, const W_DomNode *e, const char *attribute, const char *property)
{
	const char *properties[] = { property, NULL };

	mapLegacyColor(o, e, attribute, properties);
}

/* a background attribute set to a non-empty value: background-image, the URL as a CSS string */
static void mapBackground(const Out *o, const W_DomNode *e)
{
	const char *url = W_DomAttributeValue(e, "background");
	char *value, *v;

	if (url == NULL || *url == 0)
		return;
	v = value = SX_Alloc(strlen(url) * 4 + 8);
	v += sprintf(v, "url(\"");
	for (const char *s = url; *s; s++) {
		if (*s == '"' || *s == '\\')
			*v++ = '\\', *v++ = *s;
		else if (*s == '\n' || *s == '\r' || *s == '\f')
			v += sprintf(v, "\\%x ", (unsigned)*s);
		else
			*v++ = *s;
	}
	strcpy(v, "\")");
	add(o, "background-image", value);
	SX_Free(value);
}

/* an align attribute's "center"/"middle", "left", "right", "justify" as text-align */
static void mapTextAlign(const Out *o, const W_DomNode *e)
{
	const char *align = W_DomAttributeValue(e, "align");

	if (sameName(align, "center") || sameName(align, "middle"))
		add(o, "text-align", "center");
	else if (sameName(align, "left"))
		add(o, "text-align", "left");
	else if (sameName(align, "right"))
		add(o, "text-align", "right");
	else if (sameName(align, "justify"))
		add(o, "text-align", "justify");
}

/* ------------------------------------------------------------------ */
/* The hints, element by element                                      */
/* ------------------------------------------------------------------ */

static const W_DomNode *parentElement(const W_DomNode *n)
{
	return n && n->parent && n->parent->type == W_DomElement ? n->parent : NULL;
}

/* the table a cell is in (its row's parent, or the section that is) */
static const W_DomNode *cellTable(const W_DomNode *cell)
{
	const W_DomNode *row = parentElement(cell), *up;

	if (!W_DomIsHTML(row, "tr") || (up = parentElement(row)) == NULL)
		return NULL;
	if (W_DomIsHTML(up, "table"))
		return up;
	if (W_DomIsHTML(up, "thead") || W_DomIsHTML(up, "tbody") || W_DomIsHTML(up, "tfoot")) {
		up = parentElement(up);
		return W_DomIsHTML(up, "table") ? up : NULL;
	}
	return NULL;
}

static int isImageButton(const W_DomNode *e)
{
	return W_DomIsHTML(e, "input") && sameName(W_DomAttributeValue(e, "type"), "image");
}

/* the body's margins (15.3.2): the first of the attributes that exists, 8px when none does or it is not read */
static void bodyMargin(const Out *o, const W_DomNode *e, const char *first, const char *second,
		       const char *const *properties)
{
	const char *text = W_DomAttributeValue(e, first);
	long n;

	if (text == NULL)
		text = W_DomAttributeValue(e, second);
	addPixels(o, properties, text && W_HTMLParseNonNegativeInteger(text, &n) ? (double)n : BODY_MARGIN);
}

/* the rules for parsing a legacy font size (15.3.4) */
static void fontSize(const Out *o, const W_DomNode *e)
{
	static const char *const keywords[] = {
		"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"
	};
	const char *p = W_DomAttributeValue(e, "size");
	int mode = 0;
	long value = 0;

	if (p == NULL)
		return;
	while (isWhitespace((unsigned char)*p))
		p++;
	if (*p == 0)
		return;
	if (*p == '+' || *p == '-')
		mode = *p++;
	if (!isDigit((unsigned char)*p))
		return;
	for (; isDigit((unsigned char)*p); p++)
		if (value < 100)
			value = value * 10 + (*p - '0');
	if (mode == '+')
		value += 3;
	else if (mode == '-')
		value = 3 - value;
	if (value > 7)
		value = 7;
	if (value < 1)
		value = 1;
	add(o, "font-size", keywords[value - 1]);
}

/* the ol's start and reversed as counter-reset (15.3.7) */
static void listStart(const Out *o, const W_DomNode *e)
{
	const char *start = W_DomAttributeValue(e, "start");
	int reversed = W_DomAttributeValue(e, "reversed") != NULL;
	long value = 0;
	int has = start && W_HTMLParseInteger(start, &value);
	char text[64];

	if (reversed) {
		if (has)
			snprintf(text, sizeof(text), "reversed(list-item) %ld", value + 1);
		else
			snprintf(text, sizeof(text), "reversed(list-item)");
	} else if (has)
		snprintf(text, sizeof(text), "list-item %ld", value - 1);
	else
		return;
	add(o, "counter-reset", text);
}

static void tableHints(const Out *o, const W_DomNode *e, int quirks)
{
	if (W_DomIsHTML(e, "table")) {
		const char *border = W_DomAttributeValue(e, "border");

		mapPixelLength(o, e, "cellspacing", (const char *const[]){ "border-spacing", NULL });
		mapDimensionTo(o, e, "height", 0, "height");
		mapDimensionTo(o, e, "width", 1, "width");
		mapLegacyColor(o, e, "bordercolor", borderColors);
		if (border) {
			long n;

			addPixels(o, borderWidths, W_HTMLParseNonNegativeInteger(border, &n) ? (double)n : 1);
		}
	} else if (W_DomIsHTML(e, "col")) {
		mapDimensionTo(o, e, "width", 0, "width");
	} else if (W_DomIsHTML(e, "thead") || W_DomIsHTML(e, "tbody") || W_DomIsHTML(e, "tfoot")
		   || W_DomIsHTML(e, "tr")) {
		mapDimensionTo(o, e, "height", 0, "height");
	} else if (W_DomIsHTML(e, "td") || W_DomIsHTML(e, "th")) {
		const W_DomNode *table = cellTable(e);
		double n;
		int percentage;

		if (table)
			mapPixelLength(o, table, "cellpadding", paddings);
		mapDimensionTo(o, e, "height", 1, "height");
		mapDimensionTo(o, e, "width", 1, "width");
		if (quirks && W_DomAttributeValue(e, "nowrap")
		    && W_HTMLParseNonzeroDimension(W_DomAttributeValue(e, "width"), &n, &percentage) && !percentage)
			add(o, "white-space", "normal");
	} else
		return;
	if (!W_DomIsHTML(e, "table") && !W_DomIsHTML(e, "col"))
		mapTextAlign(o, e);
	if (!W_DomIsHTML(e, "col")) {
		mapBackground(o, e);
		mapLegacyColorTo(o, e, "bgcolor", "background-color");
	}
}

static void hrHints(const Out *o, const W_DomNode *e)
{
	int shaded = W_DomAttributeValue(e, "color") == NULL && W_DomAttributeValue(e, "noshade") == NULL;
	long size;

	if (W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, "size"), &size)) {
		if (!shaded)
			addPixels(o, borderWidths, (double)size / 2);
		else if (size == 1)
			add(o, "border-bottom-width", "0");
		else if (size > 1)
			addPixels(o, (const char *const[]){ "height", NULL }, (double)(size - 2));
	}
	mapDimensionTo(o, e, "width", 0, "width");
	mapLegacyColorTo(o, e, "color", "color");
}

/* 15.4.3 and the marquee's (15.5.13) */
static void embeddedHints(const Out *o, const W_DomNode *e)
{
	int image = isImageButton(e);
	int img = W_DomIsHTML(e, "img"), object = W_DomIsHTML(e, "object"), embed = W_DomIsHTML(e, "embed");
	int video = W_DomIsHTML(e, "video"), iframe = W_DomIsHTML(e, "iframe"), marquee = W_DomIsHTML(e, "marquee");

	if (embed || img || object || image || marquee) {
		mapDimension(o, e, "hspace", 0, marginLeftRight);
		mapDimension(o, e, "vspace", 0, marginTopBottom);
	}
	if (iframe) {
		const char *frameborder = W_DomAttributeValue(e, "frameborder");
		long n;

		if (frameborder && (!W_HTMLParseInteger(frameborder, &n) || n == 0))
			addAll(o, borderWidths, "0");
	}
	if (img || object || image) {
		long n;

		if (W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, "border"), &n) && n > 0) {
			addPixels(o, borderWidths, (double)n);
			addAll(o, borderStyles, "solid");
		}
	}
	if (img || embed || iframe || object || video || image || marquee) {
		mapDimensionTo(o, e, "width", 0, "width");
		mapDimensionTo(o, e, "height", 0, "height");
	}
	if (img || video || image)
		mapAspectRatio(o, e, 1);
	if (W_DomIsHTML(e, "canvas"))
		mapAspectRatio(o, e, 0);
	if (marquee)
		mapLegacyColorTo(o, e, "bgcolor", "background-color");
}

/*
 * An attribute that sizes a widget in characters or lines (the size of a
 * text field, the cols and rows of a textarea: 15.5.15, 15.5.16), as a
 * hint for property: so many of unit (ch, the average character's width
 * the standard asks for as the font gives it to CSS; lh, the line's
 * height), when it is a number above zero
 */
static void characterSize(const Out *o, const W_DomNode *e, const char *attribute, const char *property,
			  const char *unit)
{
	long n;
	char value[64];

	if (!W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, attribute), &n) || n == 0)
		return;
	snprintf(value, sizeof(value), "%ld%s", n > 100000 ? 100000 : n, unit);
	add(o, property, value);
}

int W_HTMLTextEntry(const char *type)
{
	static const char *const others[] = { "hidden", "checkbox", "radio", "file", "submit", "image", "reset",
					      "button", "range", "color" };

	/* the states that show a line of text; a missing or invalid value is the Text state (4.10.5) */
	for (size_t i = 0; type && i < sizeof(others) / sizeof(others[0]); i++)
		if (sameName(type, others[i]))
			return 0;
	return 1;
}

int W_HTMLButton(const W_DomNode *e)
{
	const char *type = W_DomAttributeValue(e, "type");

	return W_DomIsHTML(e, "button")
	    || (W_DomIsHTML(e, "input") && type
		&& (sameName(type, "submit") || sameName(type, "reset") || sameName(type, "button")));
}

void W_HTMLPresentationalHints(const W_DomNode *e, int quirks,
			       void (*addHint)(void *data, const char *property, const char *value), void *data)
{
	Out o = { addHint, data };

	if (e == NULL || e->type != W_DomElement || e->ns != W_DomNamespaceHTML)
		return;
	if (W_DomIsHTML(e, "body")) {
		bodyMargin(&o, e, "marginheight", "topmargin", marginTopBottom);
		bodyMargin(&o, e, "marginwidth", "leftmargin", marginLeftRight);
		mapBackground(&o, e);
		mapLegacyColorTo(&o, e, "bgcolor", "background-color");
		mapLegacyColorTo(&o, e, "text", "color");
	} else if (W_DomIsHTML(e, "center")) {
		add(&o, "text-align", "center");
	} else if (W_DomIsHTML(e, "div")) {
		mapTextAlign(&o, e);
	} else if (W_DomIsHTML(e, "font")) {
		const char *face = W_DomAttributeValue(e, "face");

		mapLegacyColorTo(&o, e, "color", "color");
		if (face)
			add(&o, "font-family", face);
		fontSize(&o, e);
	} else if (W_DomIsHTML(e, "li")) {
		long value;
		char text[64];

		if (W_HTMLParseInteger(W_DomAttributeValue(e, "value"), &value)) {
			snprintf(text, sizeof(text), "list-item %ld", value);
			add(&o, "counter-set", text);
		}
	} else if (W_DomIsHTML(e, "ol")) {
		listStart(&o, e);
	} else if (W_DomIsHTML(e, "hr")) {
		hrHints(&o, e);
	} else if (W_DomIsHTML(e, "textarea")) {
		if (sameName(W_DomAttributeValue(e, "wrap"), "off"))
			add(&o, "white-space", "pre");
		characterSize(&o, e, "cols", "width", "ch");
		characterSize(&o, e, "rows", "height", "lh");
	} else if (W_DomIsHTML(e, "input") && W_HTMLTextEntry(W_DomAttributeValue(e, "type"))) {
		characterSize(&o, e, "size", "width", "ch");
	}
	tableHints(&o, e, quirks);
	embeddedHints(&o, e);
}

/* ------------------------------------------------------------------ */
/* Rules of the user agent level in prose                             */
/* ------------------------------------------------------------------ */

/* a text node that is not inter-element whitespace, or an element */
static int substantial(const W_DomNode *n)
{
	if (n->type == W_DomElement)
		return 1;
	if (n->type != W_DomText)
		return 0;
	for (size_t i = 0; i < n->length; i++)
		if (!isWhitespace((unsigned char)n->data[i]))
			return 1;
	return 0;
}

static int blank(const W_DomNode *e)
{
	for (const W_DomNode *k = e->first; k; k = k->next)
		if (substantial(k))
			return 0;
	return 1;
}

static int hasDefaultMargins(const W_DomNode *e)
{
	static const char *const names[] = {
		"blockquote", "dir", "dl", "h1", "h2", "h3", "h4", "h5", "h6", "listing", "menu", "ol", "p",
		"plaintext", "pre", "ul", "xmp"
	};

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (W_DomIsHTML(e, names[i]))
			return 1;
	return 0;
}

/* the margin collapsing quirks (15.3.9) */
static void marginQuirks(const Out *o, const W_DomNode *e)
{
	const W_DomNode *parent = parentElement(e);
	int inCell = W_DomIsHTML(parent, "td") || W_DomIsHTML(parent, "th");
	int before = 0, after = 0;

	if (!(inCell || W_DomIsHTML(parent, "body")))
		return;
	for (const W_DomNode *k = e->previous; k && !before; k = k->previous)
		before = substantial(k);
	for (const W_DomNode *k = e->next; k && !after; k = k->next)
		after = substantial(k);
	if (hasDefaultMargins(e)) {
		if (!before) {
			add(o, "margin-block-start", "0");
			if (blank(e))
				add(o, "margin-block-end", "0");
		}
		if (inCell && !after && blank(e))
			add(o, "margin-block-start", "0");
	}
	if (inCell && !after && W_DomIsHTML(e, "p"))
		add(o, "margin-block-end", "0");
}

/* each side's border: its width, style and color */
static void widgetBorder(const Out *o, const char *width, const char *style, const char *color)
{
	static const char *const sides[] = { "top", "right", "bottom", "left" };
	char property[32];

	for (int i = 0; i < 4; i++) {
		snprintf(property, sizeof(property), "border-%s-width", sides[i]);
		add(o, property, width);
		snprintf(property, sizeof(property), "border-%s-style", sides[i]);
		add(o, property, style);
		snprintf(property, sizeof(property), "border-%s-color", sides[i]);
		add(o, property, color);
	}
}

static void widgetPadding(const Out *o, const char *vertical, const char *horizontal)
{
	add(o, "padding-top", vertical);
	add(o, "padding-bottom", vertical);
	add(o, "padding-left", horizontal);
	add(o, "padding-right", horizontal);
}

/*
 * The look of a widget, which the standard leaves to the user agent
 * (appearance: auto; 15.5): a field sunk into the page, in the system's
 * field colors; a button raised from it, in the system's button colors;
 * their edges in the color the system gives buttons' borders. Rules of
 * the user agent level, so that any of the author's takes their place.
 * And the sizes the standard gives text fields and textareas without
 * their attributes (15.5.15, 15.5.16): 20 characters wide, 2 lines high.
 */
static void widgetDefaults(const Out *o, const W_DomNode *e)
{
	int input = W_DomIsHTML(e, "input"), textarea = W_DomIsHTML(e, "textarea");
	const char *type = input ? W_DomAttributeValue(e, "type") : NULL;
	long n;

	if (W_HTMLButton(e)) {
		widgetBorder(o, "2px", "outset", "ButtonBorder");
		widgetPadding(o, "1px", "6px");
		add(o, "background-color", "ButtonFace");
		add(o, "color", "ButtonText");
	} else if ((input && W_HTMLTextEntry(type)) || textarea) {
		widgetBorder(o, textarea ? "1px" : "2px", textarea ? "solid" : "inset", "ButtonBorder");
		widgetPadding(o, textarea ? "2px" : "1px", "2px");
		add(o, "background-color", "Field");
		add(o, "color", "FieldText");
		add(o, "cursor", "text");
		if (!W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, textarea ? "cols" : "size"), &n) || n == 0)
			add(o, "width", "20ch");
		if (textarea && (!W_HTMLParseNonNegativeInteger(W_DomAttributeValue(e, "rows"), &n) || n == 0))
			add(o, "height", "2lh");
		if (textarea)
			add(o, "font-family", "monospace");
	} else if (W_DomIsHTML(e, "select")) {
		widgetBorder(o, "1px", "solid", "ButtonBorder");
		add(o, "background-color", "Field");
		add(o, "color", "FieldText");
	}
}

void W_HTMLElementDefaults(const W_DomNode *e, int quirks, int parentTextAlignInitial,
			   void (*addRule)(void *data, const char *property, const char *value), void *data)
{
	Out o = { addRule, data };

	if (e == NULL || e->type != W_DomElement || e->ns != W_DomNamespaceHTML)
		return;
	if (quirks)
		marginQuirks(&o, e);
	if (W_DomIsHTML(e, "th") && parentTextAlignInitial)
		add(&o, "text-align", "center");
	widgetDefaults(&o, e);
}

/* the side an element aligns its descendants to (15.3.3, 15.3.8), 0 none */
static int aligns(const W_DomNode *e)
{
	static const char *const tableParts[] = { "thead", "tbody", "tfoot", "tr", "td", "th" };
	const char *align;
	int applies = W_DomIsHTML(e, "div");

	if (W_DomIsHTML(e, "center"))
		return 'c';
	for (size_t i = 0; !applies && i < sizeof(tableParts) / sizeof(tableParts[0]); i++)
		applies = W_DomIsHTML(e, tableParts[i]);
	if (!applies || (align = W_DomAttributeValue(e, "align")) == NULL)
		return 0;
	if (sameName(align, "center") || sameName(align, "middle"))
		return 'c';
	if (sameName(align, "right"))
		return 'r';
	if (sameName(align, "left") || sameName(align, "justify"))
		return 'l';
	return 0;
}

int W_HTMLDescendantAlignment(const W_DomNode *e)
{
	if (e == NULL || e->type != W_DomElement || (e->ns == W_DomNamespaceHTML && W_DomAttributeValue(e, "align")))
		return 0;
	for (e = parentElement(e); e; e = parentElement(e)) {
		int side = aligns(e);

		if (side)
			return side;
	}
	return 0;
}

int W_HTMLTableBorderNonZero(const W_DomNode *e)
{
	const char *border;
	long n;

	while (e && !W_DomIsHTML(e, "table"))
		e = parentElement(e);
	if (e == NULL || (border = W_DomAttributeValue(e, "border")) == NULL)
		return 0;
	return !W_HTMLParseNonNegativeInteger(border, &n) || n != 0;
}
