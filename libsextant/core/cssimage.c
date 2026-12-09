/*
 * cssimage.c -- the images a styled document uses
 *
 * Each URL loaded once per layout: a data: URL read here, any other by
 * the caller's loader (W_CSSLayoutOptions.load), resolved first against
 * the document's base URL (its <base href> applied). What it gives is an
 * image when the platform reads it (W_WebPlatform.imageSize), which also
 * gives its natural dimensions and ratio (CSS Images 3, 5.1) from its
 * header, so that laying out decodes nothing. The bytes are kept and
 * handed to the graphics context as they are (W_GraphicsImage): the
 * device that draws them decodes them, and renders a vector picture at
 * the size it is drawn at. An <svg> element in
 * HTML (SVG 2, 5.1.2: an outermost svg element) is an image of its own,
 * its subtree written back as XML for the SVG renderer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "urlP.h"

#include "webbaseP.h"
#include <math.h>
#include <string.h>
#include <strings.h>

/* the deepest inline <svg> written back: deeper elements are left out */
#define MAX_SVG_DEPTH 256

struct W_CSSImage {
	char *url;			/* as it was looked up: absolute when there is a base; NULL an inline <svg> */
	int ok;				/* an image the platform reads */
	unsigned char *data;		/* its bytes, kept for the device that draws them */
	size_t size;
	W_GraphicsImage graphic;	/* the image drawn: data, and what a device decoded of it */
	double width, height, ratio;	/* natural: below 0, 0 when none */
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
	const W_WebPlatform *platform = l->options.platform;

	if (image->data && image->size && platform && platform->imageSize)
		image->ok = platform->imageSize(platform->data, image->data, image->size, &image->width,
						&image->height, &image->ratio);
	if (image->ok) {
		W_InitGraphicsImage(&image->graphic, image->data, image->size);
	} else {
		SX_Free(image->data);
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
	    && strncasecmp(absolute, "data:", 5) != 0)
		image->data = l->options.platform->load(l->options.platform->data, absolute, &image->size);
	identify(l, image);
	keep(l, image);
	addToTable(l, image);
	return image->ok ? image : NULL;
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

static void writeSVG(Buffer *b, const W_DomNode *n, int depth)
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
		putEscaped(b, a->value, strlen(a->value), 1);
		put(b, "\"", 1);
	}
	put(b, ">", 1);
	for (const W_DomNode *c = n->first; c; c = c->next)
		writeSVG(b, c, depth + 1);
	putString(b, "</");
	putString(b, n->name);
	put(b, ">", 1);
}

W_CSSImage *W_CSSInlineSVG(W_CSSLayout *l, const W_DomNode *svg)
{
	W_CSSImage *image = SX_Alloc(sizeof(W_CSSImage));
	Buffer b = { 0 };

	memset(image, 0, sizeof(*image));
	image->width = image->height = -1;
	writeSVG(&b, svg, 0);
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

W_GraphicsImage *W_CSSImageGraphic(W_CSSImage *image)
{
	return &image->graphic;
}

void W_CSSFreeImages(W_CSSLayout *l)
{
	for (int i = 0; i < l->imageCount; i++) {
		W_CSSImage *image = l->images[i];

		SX_Free(image->url);
		W_ClearGraphicsImage(&image->graphic);
		SX_Free(image->data);
		SX_Free(image);
	}
	SX_Free(l->images);
	SX_Free(l->imageSlots);
	SX_Free(l->base);
}
