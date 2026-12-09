/*
 * cssimage.c -- the images a styled document uses
 *
 * Each URL loaded once per layout: a data: URL read here, any other by
 * the caller's loader (W_CSSLayoutOptions.load), resolved first against
 * the document's base URL (its <base href> applied). What it gives is an
 * image when it is PNG, JPEG or SVG (wraster's decoders); its natural
 * dimensions and ratio (CSS Images 3, 5.1) come from the PNG and JPEG
 * headers or from the SVG root, so that laying out decodes nothing. A
 * raster image is decoded when first painted and kept; an SVG one is
 * rendered at the size it is painted at, each time. An <svg> element in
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

/*
 * The largest image decoded: a PNG or JPEG whose header says more pixels
 * is taken as broken (a few bytes may ask for gigabytes); a photograph
 * of a current camera fits
 */
#define MAX_IMAGE_PIXELS (64.0 * 1024 * 1024)
/* the largest SVG rendering, in pixels: the renderer works in floats, 16 bytes a pixel; larger ones scaled up */
#define MAX_SVG_PIXELS (4.0 * 1024 * 1024)
/* the deepest inline <svg> written back: deeper elements are left out */
#define MAX_SVG_DEPTH 256

struct W_CSSImage {
	char *url;			/* as it was looked up: absolute when there is a base; NULL an inline <svg> */
	int ok;				/* an image this layout can draw */
	int svg;
	unsigned char *data;		/* an SVG's text (kept: rendered at each size); a raster image's until decoded */
	size_t size;
	RImage *raster;
	int decoded;			/* decoding was tried */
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

/* what the bytes are: an image's natural dimensions when it is one this layout draws */
static void identify(W_CSSImage *image)
{
	char *format;

	if (image->data == NULL || image->size == 0)
		return;
	format = RGetImageDataFormat(image->data, image->size);
	if (format == NULL)
		return;
	if (strcmp(format, "SVG") == 0) {
		image->svg = 1;
		image->ok = RGetSVGDataSize((const char *)image->data, image->size, &image->width, &image->height,
					    &image->ratio);
	} else if (strcmp(format, "PNG") == 0 || strcmp(format, "JPEG") == 0) {
		int w, h;

		if (RGetImageDataSize(image->data, image->size, &w, &h) && w > 0 && h > 0
		    && (double)w * h <= MAX_IMAGE_PIXELS) {
			image->ok = 1;
			image->width = w;
			image->height = h;
			image->ratio = (double)w / h;
		}
	}
	if (!image->ok) {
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
	if (image->data == NULL && l->options.load && strncasecmp(absolute, "data:", 5) != 0)
		image->data = l->options.load(l->options.data, absolute, &image->size);
	identify(image);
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
	identify(image);
	keep(l, image);
	return image->ok ? image : NULL;
}

/* ---- pixels ---- */

void W_CSSImageNaturalSize(const W_CSSImage *image, double *width, double *height, double *ratio)
{
	*width = image->width;
	*height = image->height;
	*ratio = image->ratio;
}

int W_CSSImageIsVector(const W_CSSImage *image)
{
	return image->svg;
}

RImage *W_CSSImagePixels(W_CSSImage *image, double width, double height)
{
	if (!image->svg) {
		if (!image->decoded) {
			image->decoded = 1;
			image->raster = RDecodeImageData(image->data, image->size);
			SX_Free(image->data);
			image->data = NULL;
		}
		return image->raster ? RRetainImage(image->raster) : NULL;
	}
	if (!(width >= 1 && height >= 1))
		return NULL;
	if (width * height > MAX_SVG_PIXELS) {
		double s = sqrt(MAX_SVG_PIXELS / (width * height));

		width *= s;
		height *= s;
	}
	return RRenderSVG((const char *)image->data, image->size, (int)fmax(1, ceil(width)), (int)fmax(1, ceil(height)));
}

void W_CSSFreeImages(W_CSSLayout *l)
{
	for (int i = 0; i < l->imageCount; i++) {
		W_CSSImage *image = l->images[i];

		SX_Free(image->url);
		SX_Free(image->data);
		if (image->raster)
			RReleaseImage(image->raster);
		SX_Free(image);
	}
	SX_Free(l->images);
	SX_Free(l->imageSlots);
	SX_Free(l->base);
}
