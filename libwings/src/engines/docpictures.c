/*
 * docpictures.c -- the pages of the engines as libwings' pictures (RImage), and back
 *
 * The engines draw through a graphics context (Sextant/SXGraphics.h) and
 * know pictures only as encoded bytes. Here libwings gives them pixels:
 * a page of a Quill document drawn by the raster device into an RImage
 * (WMRenderDocumentPage), the platform's drawPicture (a page drawn and
 * encoded as a PNG, for a book of pictures written from another format),
 * and a page made from an RImage (WMInsertDocumentRImage: encoded as a
 * PNG, then put in as any image file).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterdeviceP.h"

#include <WINGs/WEngines.h>

#include <math.h>
#include <stdlib.h>

/* a length that comes out a hair over a whole number of pixels through rounding is that number */
#define PIXEL_ROUNDING_TOLERANCE 1e-6

/* the pixels a length of points takes, at least one */
static unsigned pixelsFor(double points, double pixelsPerPoint)
{
	double pixels = ceil(points * pixelsPerPoint - PIXEL_ROUNDING_TOLERANCE);

	return pixels < 1 ? 1 : (unsigned)pixels;
}

static void setStatus(QLDocumentStatus *status, QLDocumentStatus value)
{
	if (status)
		*status = value;
}

/* a picture of width x height points drawn by draw on white paper; NULL when draw fails or memory runs out */
static RImage *drawnPicture(double width, double height, double pixelsPerPoint,
			    int (*draw)(void *context, SXDevice *device), void *context, int *noMemory)
{
	RImage *image = RCreateImage(pixelsFor(width, pixelsPerPoint), pixelsFor(height, pixelsPerPoint), 0);
	W_RasterDevice raster;
	int drawn;

	*noMemory = image == NULL;
	if (image == NULL)
		return NULL;
	W_InitRasterDevice(&raster, image, pixelsPerPoint);
	drawn = draw(context, &raster.device);
	if (!W_FinishRasterDevice(&raster) && drawn) {
		drawn = 0;
		*noMemory = 1;
	}
	if (!drawn) {
		RReleaseImage(image);
		return NULL;
	}
	return image;
}

typedef struct {
	QLDocument *doc;
	int page;
	QLDocumentStatus result;
} PageDrawing;

static int drawPageOf(void *context, SXDevice *device)
{
	PageDrawing *d = context;

	d->result = QLDrawDocumentPage(d->doc, d->page, device);
	return d->result == QLDocumentOK;
}

RImage *WMRenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, QLDocumentStatus *status)
{
	QLDocumentSize size;
	PageDrawing drawing = { doc, page, QLGetDocumentPageSize(doc, page, &size) };
	RImage *image;
	int noMemory;

	if (drawing.result == QLDocumentOK && !(pixelsPerPoint > 0))
		drawing.result = QLDocumentErrorInvalid;
	if (drawing.result != QLDocumentOK) {
		setStatus(status, drawing.result);
		return NULL;
	}
	image = drawnPicture(size.width, size.height, pixelsPerPoint, drawPageOf, &drawing, &noMemory);
	setStatus(status, noMemory ? QLDocumentErrorNoMemory : drawing.result);
	return image;
}

RImage *WMRenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight, QLDocumentStatus *status)
{
	QLDocumentSize size;
	QLDocumentStatus result = QLGetDocumentPageSize(doc, page, &size);

	if (result == QLDocumentOK && (maxWidth <= 0 || maxHeight <= 0 || size.width <= 0 || size.height <= 0))
		result = QLDocumentErrorInvalid;
	if (result != QLDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	return WMRenderDocumentPage(doc, page, fmin(maxWidth / size.width, maxHeight / size.height), status);
}

/* the platform's drawPicture (webportwings.c): drawn by the raster device, encoded as a PNG */
unsigned char *W_DrawPicturePNG(void *data, double width, double height, double pixelsPerPoint,
				int (*draw)(void *context, SXDevice *device), void *context, size_t *outSize)
{
	int noMemory;
	RImage *image;
	unsigned char *png;

	(void)data;
	if (!(pixelsPerPoint > 0) || !(width > 0) || !(height > 0))
		return NULL;
	image = drawnPicture(width, height, pixelsPerPoint, draw, context, &noMemory);
	if (image == NULL)
		return NULL;
	png = RSavePNGToMemory(image, outSize);
	RReleaseImage(image);
	return png;
}

QLDocumentStatus WMInsertDocumentRImage(QLDocument *doc, int at, RImage *image)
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
