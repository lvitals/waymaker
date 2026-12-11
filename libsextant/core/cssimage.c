/*
 * cssimage.c -- the images a styled document uses
 *
 * Each URL loaded once per layout: a data: URL read here, any other by
 * the caller's loader (W_CSSLayoutOptions.load), resolved first against
 * the document's base URL (its <base href> applied). What it gives is an
 * image when the platform reads it (SXPlatform.imageSize), which also
 * gives its natural dimensions and ratio (CSS Images 3, 5.1) from its
 * header, so that laying out decodes nothing. The bytes are kept and
 * handed to the graphics context as they are (SXImage): the
 * device that draws them decodes them, and renders a vector picture at
 * the size it is drawn at. An <svg> element in
 * HTML (SVG 2, 5.1.2: an outermost svg element) is an image of its own,
 * its subtree written back as XML for the SVG renderer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "urlP.h"

#include "domP.h"
#include "xmlparserP.h"
#include "webbaseP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the deepest inline <svg> written back: deeper elements are left out */
#define MAX_SVG_DEPTH 256

struct W_CSSImage {
	char *url;			/* as it was looked up: absolute when there is a base; NULL an inline <svg> */
	int ok;				/* an image the platform reads */
	unsigned char *data;		/* its bytes, kept for the device that draws them */
	int loaded;			/* ... the platform's load's: given back to it (W_ReleaseLoaded) */
	size_t size;
	SXImage graphic;	/* the image drawn: data, and what a device decoded of it */
	double width, height, ratio;	/* natural: below 0, 0 when none */
	W_DomNode *document;		/* an SVG document <use> elements point into: its bytes parsed, once */
};

/* ---- the table of images by URL ---- */

static unsigned hashURL(const char *s)
{
	unsigned h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static void addToTable(W_CSSLayout *l, W_CSSImage *image)
{
	if ((l->imageCount + 1) * 2 > l->imageSlotCount) {
		W_CSSImage **old = l->imageSlots;
		int oldCount = l->imageSlotCount;

		l->imageSlotCount = l->imageSlotCount ? l->imageSlotCount * 2 : 64;
		l->imageSlots = SX_Alloc(sizeof(W_CSSImage *) * (size_t)l->imageSlotCount);
		for (int i = 0; i < oldCount; i++) {
			unsigned h;

			if (old[i] == NULL)
				continue;
			h = hashURL(old[i]->url) & (unsigned)(l->imageSlotCount - 1);
			while (l->imageSlots[h])
				h = (h + 1) & (unsigned)(l->imageSlotCount - 1);
			l->imageSlots[h] = old[i];
		}
		SX_Free(old);
	}
	{
		unsigned h = hashURL(image->url) & (unsigned)(l->imageSlotCount - 1);

		while (l->imageSlots[h])
			h = (h + 1) & (unsigned)(l->imageSlotCount - 1);
		l->imageSlots[h] = image;
	}
}

static W_CSSImage *findImage(const W_CSSLayout *l, const char *url)
{
	unsigned h;

	if (l->imageSlotCount == 0)
		return NULL;
	h = hashURL(url) & (unsigned)(l->imageSlotCount - 1);
	while (l->imageSlots[h]) {
		if (strcmp(l->imageSlots[h]->url, url) == 0)
			return l->imageSlots[h];
		h = (h + 1) & (unsigned)(l->imageSlotCount - 1);
	}
	return NULL;
}

static void keep(W_CSSLayout *l, W_CSSImage *image)
{
	if (l->imageCount == l->imageCapacity) {
		l->imageCapacity = l->imageCapacity ? l->imageCapacity * 2 : 16;
		l->images = SX_Realloc(l->images, sizeof(W_CSSImage *) * (size_t)l->imageCapacity);
	}
	l->images[l->imageCount++] = image;
}

/* what the bytes are: an image's natural dimensions when the platform reads it */
static void identify(const W_CSSLayout *l, W_CSSImage *image)
{
	const SXPlatform *platform = l->options.platform;

	if (image->data && image->size && platform && platform->imageSize)
		image->ok = platform->imageSize(platform->data, image->data, image->size, &image->width,
						&image->height, &image->ratio);
	if (image->ok) {
		SXInitImage(&image->graphic, image->data, image->size);
	} else {
		W_ReleaseLoaded(platform, image->data, image->loaded);
		image->data = NULL;
	}
}

W_CSSImage *W_CSSLayoutImage(W_CSSLayout *l, const char *url)
{
	W_CSSImage *image;
	char *absolute;

	if (url == NULL || *url == 0)
		return NULL;
	absolute = W_ResolveURL(l->base, url);
	image = findImage(l, absolute);
	if (image) {
		SX_Free(absolute);
		return image->ok ? image : NULL;
	}
	image = SX_Alloc(sizeof(W_CSSImage));
	memset(image, 0, sizeof(*image));
	image->url = absolute;
	image->width = image->height = -1;
	image->data = W_ReadDataURL(absolute, &image->size, NULL);
	if (image->data == NULL && l->options.platform && l->options.platform->load
	    && strncasecmp(absolute, "data:", 5) != 0) {
		image->data = l->options.platform->load(l->options.platform->data, absolute, &image->size);
		image->loaded = image->data != NULL;
	}
	identify(l, image);
	keep(l, image);
	addToTable(l, image);
	return image->ok ? image : NULL;
}

/* ---- the source of an <img>: srcset, sizes, <picture> (HTML, 4.8.4.3) ---- */

static int isSpace(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

/* a length of sizes (a <length>: px, em, rem, vw, vh, vmin, vmax) in px; 0 when it is not one this reads */
static int sizeLength(const char *text, size_t n, const W_CSSMediaEnvironment *media, double *px)
{
	static const struct {
		const char *unit;
		int kind;	/* 0 px, 1 em, 2 vw, 3 vh, 4 vmin, 5 vmax */
	} units[] = { { "px", 0 }, { "rem", 1 }, { "em", 1 }, { "vw", 2 }, { "vh", 3 }, { "vmin", 4 }, { "vmax", 5 } };
	char buffer[64], *end;
	double v, font = media->fontSize > 0 ? media->fontSize : 16;

	if (n == 0 || n >= sizeof(buffer))
		return 0;
	memcpy(buffer, text, n);
	buffer[n] = 0;
	v = strtod(buffer, &end);
	if (end == buffer || v < 0)
		return 0;
	if (*end == 0)
		return v == 0 ? (*px = 0, 1) : 0;	/* a unitless length is only 0 */
	for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++) {
		if (strcasecmp(end, units[i].unit) != 0)
			continue;
		switch (units[i].kind) {
		case 0: *px = v; break;
		case 1: *px = v * font; break;
		case 2: *px = v * media->width / 100; break;
		case 3: *px = v * media->height / 100; break;
		case 4: *px = v * fmin(media->width, media->height) / 100; break;
		default: *px = v * fmax(media->width, media->height) / 100; break;
		}
		return 1;
	}
	return 0;
}

/* the width sizes gives an image (4.8.4.3.12): the length of its first entry whose condition matches, else 100vw */
static double sourceSize(const char *sizes, const W_CSSMediaEnvironment *media)
{
	const char *s = sizes;

	while (s && *s) {
		const char *end = s, *last;
		int depth = 0;
		double px;

		/* one entry: to the comma outside parentheses */
		while (*end && !(*end == ',' && depth == 0)) {
			depth += *end == '(' ? 1 : *end == ')' && depth > 0 ? -1 : 0;
			end++;
		}
		/* its length: the last token, a condition before it */
		last = end;
		while (last > s && isSpace(last[-1]))
			last--;
		{
			const char *start = last;

			while (start > s && !isSpace(start[-1]) && start[-1] != ')')
				start--;
			if (sizeLength(start, (size_t)(last - start), media, &px)) {
				const char *c = s;
				char *condition;
				int matches;

				while (c < start && isSpace(*c))
					c++;
				condition = SX_Strndup(c, (size_t)(start - c));
				matches = condition[0] == 0 || W_CSSMediaTextMatches(condition, media);
				SX_Free(condition);
				if (matches)
					return px;
			}
		}
		s = *end ? end + 1 : end;
	}
	return media->width;
}

/*
 * The candidate of a srcset (4.8.4.3.11) nearest the density wanted
 * (the smallest at or above it, else the largest), a new string; NULL
 * when it has none. A width descriptor's density is its width over the
 * source size (sizes), a candidate without descriptors 1x. src (may be
 * NULL), the img's, is one of 1x when no candidate is 1x or has a width
 * descriptor (4.8.4.3.6, update the source set).
 */
static void consider(const char *url, size_t length, double density, double want, double *bestAbove,
		     double *bestBelow, char **above, char **below)
{
	if (density >= want && density < *bestAbove) {
		*bestAbove = density;
		SX_Free(*above);
		*above = SX_Strndup(url, length);
	} else if (density < want && density > *bestBelow) {
		*bestBelow = density;
		SX_Free(*below);
		*below = SX_Strndup(url, length);
	}
}

static char *pickCandidate(const char *srcset, const char *sizes, const char *src, const W_CSSMediaEnvironment *media,
			   double *density)
{
	const char *s = srcset;
	double want = media->resolution > 0 ? media->resolution : 1, size = -1;
	double bestAbove = HUGE_VAL, bestBelow = -1;
	char *above = NULL, *below = NULL;
	int widthOr1x = 0;

	while (s && *s) {
		const char *url, *urlEnd, *d;
		double candidate = 1;
		int depth = 0;

		while (isSpace(*s) || *s == ',')
			s++;
		if (*s == 0)
			break;
		url = s;
		while (*s && !isSpace(*s))
			s++;
		urlEnd = s;
		/* a URL that ends in commas has no descriptors */
		if (urlEnd[-1] == ',') {
			while (urlEnd > url && urlEnd[-1] == ',')
				urlEnd--;
		} else {
			/* its descriptors: to the comma outside parentheses */
			for (d = s; *s && !(*s == ',' && depth == 0); s++)
				depth += *s == '(' ? 1 : *s == ')' && depth > 0 ? -1 : 0;
			while (d < s) {
				char *end;
				double v;

				while (d < s && isSpace(*d))
					d++;
				v = strtod(d, &end);
				if (end > d && end < s && (*end == 'w' || *end == 'x')) {
					if (*end == 'w') {
						if (size < 0)
							size = sizes ? sourceSize(sizes, media) : media->width;
						candidate = size > 0 ? v / size : 1;
						widthOr1x = 1;
					} else
						candidate = v;
				}
				while (d < s && !isSpace(*d))
					d++;
			}
		}
		if (urlEnd == url)
			continue;
		widthOr1x |= candidate == 1;
		consider(url, (size_t)(urlEnd - url), candidate, want, &bestAbove, &bestBelow, &above, &below);
	}
	if (src && *src && !widthOr1x)
		consider(src, strlen(src), 1, want, &bestAbove, &bestBelow, &above, &below);
	if (above) {
		SX_Free(below);
		*density = bestAbove;
		return above;
	}
	*density = below ? bestBelow : 1;
	return below;
}

/* whether the platform decodes pictures of a MIME type (none named: any) */
static int typeDecoded(const W_CSSLayout *l, const char *type)
{
	const SXPlatform *p = l->options.platform;

	if (type == NULL || p == NULL || p->decodesImageType == NULL)
		return 1;
	while (isSpace(*type))
		type++;
	return *type == 0 || p->decodesImageType(p->data, type);
}

char *W_CSSImageSource(const W_CSSLayout *l, const W_DomNode *img, double *density)
{
	const W_CSSMediaEnvironment *media = W_CSSCascadeMedia(l->cascade);
	const W_DomNode *picture = img->parent;
	const char *src;

	*density = 1;
	/* in a picture: the first source before it that matches, is decoded and has a srcset */
	if (picture && picture->type == W_DomElement && W_DomIsHTML(picture, "picture")) {
		for (const W_DomNode *n = picture->first; n && n != img; n = n->next) {
			const char *srcset, *mediaText;
			char *chosen;

			if (!W_DomIsHTML(n, "source") || (srcset = W_DomAttributeValue(n, "srcset")) == NULL)
				continue;
			mediaText = W_DomAttributeValue(n, "media");
			if (mediaText && !W_CSSMediaTextMatches(mediaText, media))
				continue;
			if (!typeDecoded(l, W_DomAttributeValue(n, "type")))
				continue;
			chosen = pickCandidate(srcset, W_DomAttributeValue(n, "sizes"), NULL, media, density);
			if (chosen)
				return chosen;
		}
	}
	/* its own srcset, src among it */
	src = W_DomAttributeValue(img, "src");
	if (W_DomAttributeValue(img, "srcset")) {
		char *chosen = pickCandidate(W_DomAttributeValue(img, "srcset"), W_DomAttributeValue(img, "sizes"), src,
					     media, density);

		if (chosen)
			return chosen;
	}
	*density = 1;
	return src ? SX_Strdup(src) : NULL;
}

/* ---- an inline <svg>, written back ---- */

typedef struct {
	char *text;
	size_t length, capacity;
} Buffer;

static void put(Buffer *b, const char *s, size_t n)
{
	if (b->length + n + 1 > b->capacity) {
		while (b->length + n + 1 > b->capacity)
			b->capacity = b->capacity ? b->capacity * 2 : 1024;
		b->text = SX_Realloc(b->text, b->capacity);
	}
	memcpy(b->text + b->length, s, n);
	b->length += n;
	b->text[b->length] = 0;
}

static void putString(Buffer *b, const char *s)
{
	put(b, s, strlen(s));
}

/* text escaped for XML: in an attribute value the quote too */
static void putEscaped(Buffer *b, const char *s, size_t n, int attribute)
{
	size_t start = 0;

	for (size_t i = 0; i < n; i++) {
		const char *with = s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;"
		    : attribute && s[i] == '"' ? "&quot;" : NULL;

		if (with) {
			put(b, s + start, i - start);
			putString(b, with);
			start = i + 1;
		}
	}
	put(b, s + start, n - start);
}

/* the href of a <use> (SVG 2, or XLink's) */
static const char *useHref(const W_DomNode *n)
{
	if (n->type != W_DomElement || n->ns != W_DomNamespaceSVG || strcmp(n->name, "use") != 0)
		return NULL;
	for (int i = 0; i < n->attributeCount; i++)
		if (strcmp(n->attributes[i].name, "href") == 0
		    && (n->attributes[i].ns == W_DomAttributeNoNamespace || n->attributes[i].ns == W_DomAttributeXLink))
			return n->attributes[i].value;
	return NULL;
}

/* an element of another document a <use> points to: its fragment, when the href has one and names another document */
static const char *externalFragment(const char *href)
{
	const char *hash = href ? strchr(href, '#') : NULL;

	return hash && hash != href && hash[1] ? hash + 1 : NULL;
}

/* n written as SVG text; defs (the root's, NULL none) what goes first inside it, inherited (the root's, NULL none)
 * attributes it is given */
static void writeSVG(Buffer *b, const W_DomNode *n, int depth, const Buffer *defs, const Buffer *inherited)
{
	if (n->type == W_DomText) {
		putEscaped(b, n->data, n->length, 0);
		return;
	}
	if (n->type != W_DomElement || depth > MAX_SVG_DEPTH)
		return;
	put(b, "<", 1);
	putString(b, n->name);
	if (depth == 0)
		putString(b, " xmlns=\"" W_DOM_SVG_NAMESPACE "\" xmlns:xlink=\"" W_DOM_XLINK_NAMESPACE "\"");
	if (inherited && inherited->length)
		put(b, inherited->text, inherited->length);
	for (int i = 0; i < n->attributeCount; i++) {
		const W_DomAttribute *a = &n->attributes[i];

		if (a->ns == W_DomAttributeXMLNS || (a->ns == W_DomAttributeNoNamespace && strcmp(a->name, "xmlns") == 0))
			continue;
		put(b, " ", 1);
		if (a->ns == W_DomAttributeXLink)
			putString(b, "xlink:");
		else if (a->ns == W_DomAttributeXML)
			putString(b, "xml:");
		putString(b, a->name);
		putString(b, "=\"");
		if (useHref(n) == a->value && externalFragment(a->value)) {
			/* into the defs the other document's element is written in */
			putString(b, "#");
			putEscaped(b, externalFragment(a->value), strlen(externalFragment(a->value)), 1);
		} else {
			putEscaped(b, a->value, strlen(a->value), 1);
		}
		put(b, "\"", 1);
	}
	put(b, ">", 1);
	if (defs && defs->length) {
		putString(b, "<defs>");
		put(b, defs->text, defs->length);
		putString(b, "</defs>");
	}
	for (const W_DomNode *c = n->first; c; c = c->next)
		writeSVG(b, c, depth + 1, NULL, NULL);
	putString(b, "</");
	putString(b, n->name);
	put(b, ">", 1);
}

/* the element of a document with an id, NULL none */
static const W_DomNode *elementWithId(const W_DomNode *n, const char *id, int depth)
{
	const char *own;

	if (depth > MAX_SVG_DEPTH)
		return NULL;
	if (n->type == W_DomElement && (own = W_DomAttributeValue(n, "id")) != NULL && strcmp(own, id) == 0)
		return n;
	for (const W_DomNode *c = n->first; c; c = c->next) {
		const W_DomNode *found = elementWithId(c, id, depth + 1);

		if (found)
			return found;
	}
	return NULL;
}

/*
 * The elements of other documents the <use> elements in an <svg> point to
 * (SVG 2, 5.6), written into defs: each document loaded as images are,
 * parsed once; each element once. Not here yet, they are left out (the
 * layout made when the document comes has them).
 */
static void writeExternal(W_CSSLayout *l, Buffer *defs, const W_DomNode *n, char ***written, int *count, int depth)
{
	const char *href = useHref(n), *fragment = externalFragment(href);

	if (depth > MAX_SVG_DEPTH)
		return;
	if (fragment) {
		char *address = SX_Strndup(href, (size_t)(fragment - 1 - href)), *absolute = W_ResolveURL(l->base, address);
		W_CSSImage *image;
		int seen = 0;

		for (int i = 0; i < *count; i++)
			seen |= strcmp((*written)[i], fragment) == 0;
		W_CSSLayoutImage(l, absolute);
		image = findImage(l, absolute);
		if (!seen && image && image->data && image->document == NULL) {
			W_XMLParseOptions options;

			memset(&options, 0, sizeof(options));
			options.uri = absolute;
			image->document = W_ParseXML(image->data, image->size, &options, NULL);
		}
		if (!seen && image && image->document) {
			const W_DomNode *element = elementWithId(image->document, fragment, 0);

			if (element) {
				writeSVG(defs, element, 1, NULL, NULL);
				*written = SX_Realloc(*written, sizeof(char *) * (size_t)(*count + 1));
				(*written)[(*count)++] = SX_Strdup(fragment);
			}
		}
		SX_Free(address);
		SX_Free(absolute);
	}
	for (const W_DomNode *c = n->first; c; c = c->next)
		writeExternal(l, defs, c, written, count, depth + 1);
}

/*
 * What the page gives an <svg> of it to inherit, and the <svg> itself in
 * its style sheets: its painting properties (SVG 2, 13) and color (for
 * currentColor), computed, as attributes of its root, which inherits
 * them. One it has as an attribute of its own is its own (a presentation
 * attribute, SVG 2, 6.6, over what is inherited).
 */
static void inheritedPaint(Buffer *b, const W_DomNode *svg, const W_CSSStyle *style)
{
	static const char *const names[] = { "color", "fill", "fill-opacity", "fill-rule", "stroke", "stroke-width",
		"stroke-opacity", "stroke-linecap", "stroke-linejoin" };

	if (style == NULL)
		return;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char *value;

		if (W_DomAttributeValue(svg, names[i]))
			continue;
		value = W_CSSStyleValueText(style, names[i]);
		if (value && value[0] && strcmp(value, "initial") != 0) {
			put(b, " ", 1);
			putString(b, names[i]);
			putString(b, "=\"");
			putEscaped(b, value, strlen(value), 1);
			put(b, "\"", 1);
		}
		SX_Free(value);
	}
}

W_CSSImage *W_CSSInlineSVG(
W_CSSLayout *l, const W_DomNode *svg, const W_CSSStyle *style)
{
	W_CSSImage *image = SX_Alloc(sizeof(W_CSSImage));
	Buffer b = { 0 }, defs = { 0 }, inherited = { 0 };
	char **written = NULL;
	int count = 0;

	memset(image, 0, sizeof(*image));
	image->width = image->height = -1;
	writeExternal(l, &defs, svg, &written, &count, 0);
	inheritedPaint(&inherited, svg, style);
	writeSVG(&b, svg, 0, &defs, &inherited);
	SX_Free(inherited.text);
	for (int i = 0; i < count; i++)
		SX_Free(written[i]);
	SX_Free(written);
	SX_Free(defs.text);
	image->data = (unsigned char *)b.text;
	image->size = b.length;
	identify(l, image);
	keep(l, image);
	return image->ok ? image : NULL;
}

/* ---- what is drawn ---- */

void W_CSSImageNaturalSize(const W_CSSImage *image, double *width, double *height, double *ratio)
{
	*width = image->width;
	*height = image->height;
	*ratio = image->ratio;
}

SXImage *W_CSSImageGraphic(W_CSSImage *image)
{
	return &image->graphic;
}

void W_CSSFreeImages(W_CSSLayout *l)
{
	for (int i = 0; i < l->imageCount; i++) {
		W_CSSImage *image = l->images[i];

		SX_Free(image->url);
		SXClearImage(&image->graphic);
		W_FreeDomNode(image->document);
		W_ReleaseLoaded(l->options.platform, image->data, image->loaded);
		SX_Free(image);
	}
	SX_Free(l->images);
	SX_Free(l->imageSlots);
	SX_Free(l->base);
}
