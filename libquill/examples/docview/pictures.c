/*
 * pictures.c -- the pages of the engines as libwings' pictures (RImage), and back (platform.h)
 *
 * Quill draws a page into pixels through Sextant's raster device
 * (QLRenderDocumentPage); here they become an RImage, taken and not
 * copied, which libwings paints. A page made from an RImage is encoded
 * as a PNG, then put in as any image file.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "platform.h"

#include <stdlib.h>
#include <string.h>

RImage *ImageFromRGBA(const unsigned char *rgba, int width, int height)
{
	RImage *image;

	if (rgba == NULL || width <= 0 || height <= 0)
		return NULL;
	image = RCreateImage((unsigned)width, (unsigned)height, 1);
	if (image)
		memcpy(image->data, rgba, (size_t)width * (size_t)height * 4);
	return image;
}

/* Quill's pixels as an RImage, taken, not copied; status set to running out of memory when it cannot be made */
static RImage *pagePicture(unsigned char *rgba, int width, int height, QLDocumentStatus *status)
{
	/* rgba freed with the image, or at once when it cannot be one */
	RImage *image = rgba ? RCreateImageWithData((unsigned)width, (unsigned)height, 1, rgba) : NULL;

	if (rgba && image == NULL && status)
		*status = QLDocumentErrorNoMemory;
	return image;
}

RImage *RenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, QLDocumentStatus *status)
{
	int width = 0, height = 0;
	unsigned char *rgba = QLRenderDocumentPage(doc, page, pixelsPerPoint, &width, &height, status);

	return pagePicture(rgba, width, height, status);
}

RImage *RenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight, QLDocumentStatus *status)
{
	int width = 0, height = 0;
	unsigned char *rgba = QLRenderDocumentPageToFit(doc, page, maxWidth, maxHeight, &width, &height, status);

	return pagePicture(rgba, width, height, status);
}

QLDocumentStatus InsertDocumentRImage(QLDocument *doc, int at, RImage *image)
{
	size_t size;
	unsigned char *png;
	QLDocumentStatus result;

	if (image == NULL)
		return QLDocumentErrorInvalid;
	png = RSavePNGToMemory(image, &size);
	if (png == NULL)
		return QLDocumentErrorNoMemory;
	result = QLInsertDocumentImage(doc, at, png, size);
	free(png);
	return result;
}
