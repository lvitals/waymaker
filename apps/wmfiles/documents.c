/*
 * documents.c -- the thumbnails of documents, drawn by Quill
 *
 * The covers of the documents and books Quill reads (Quill/QLThumbnail.h)
 * shown in the views of wmfiles and in its file panels: Quill is added as
 * a reader of thumbnails (WMAddThumbnailReader), asked before the
 * installed thumbnailers, so no program is run for them.
 *
 * Quill asks the system, through the platform it is given
 * (Sextant/SXPlatform.h), for what it does not do itself: the deflate
 * and CRC-32 of the archives books are kept in (libwings' WCompress.h)
 * and the pictures of their pages (wraster: their format, their size,
 * their pixels).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documents.h"

#include <WINGs/WCompress.h>
#include <WINGs/WINGs.h>
#include <wraster.h>

#include <Quill/QLThumbnail.h>

#include <stdlib.h>
#include <string.h>

static unsigned char *inflate(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize,
			      size_t *consumed)
{
	(void)data;
	return WMInflate(bytes, size, maxOut, outSize, consumed);
}

static unsigned char *inflatePrefix(void *data, const void *bytes, size_t size, size_t count, size_t *outSize)
{
	(void)data;
	return WMInflatePrefix(bytes, size, count, outSize);
}

static uint32_t crc32(void *data, uint32_t crc, const void *bytes, size_t size)
{
	(void)data;
	return WMCrc32(crc, bytes, size);
}

/* the formats wraster tells: their names are the platform's ("PNG", "JPEG"...), static strings */
static const char *imageFormat(void *data, const unsigned char *bytes, size_t size)
{
	(void)data;
	return RGetImageDataFormat(bytes, size);
}

/* an SVG's size from its root, the others' in pixels from their header */
static int imageSize(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
		     double *ratio)
{
	const char *format = RGetImageDataFormat(bytes, size);
	int w, h;

	(void)data;
	if (format == NULL)
		return 0;
	if (strcmp(format, "SVG") == 0)
		return RGetSVGDataSize((const char *)bytes, size, width, height, ratio);
	if (!RGetImageDataSize(bytes, size, &w, &h) || w <= 0 || h <= 0)
		return 0;
	*width = w;
	*height = h;
	*ratio = (double)w / h;
	return 1;
}

/* an RImage's pixels as RGBA, malloc'ed */
static unsigned char *rgbaOf(const RImage *image)
{
	size_t count = (size_t)image->width * (size_t)image->height;
	unsigned char *rgba = malloc(count * 4);

	if (rgba == NULL)
		return NULL;
	if (image->format == RRGBAFormat) {
		memcpy(rgba, image->data, count * 4);
		return rgba;
	}
	for (size_t i = 0; i < count; i++) {
		memcpy(rgba + 4 * i, image->data + 3 * i, 3);
		rgba[4 * i + 3] = 255;
	}
	return rgba;
}

/* the pictures wraster decodes; an SVG drawn at the size asked for */
static unsigned char *decodeImage(void *data, const unsigned char *bytes, size_t size, int width, int height,
				  double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	const char *format = RGetImageDataFormat(bytes, size);
	RImage *image;
	unsigned char *rgba;
	int w, h;

	(void)data;
	if (format == NULL)
		return NULL;
	*scalable = strcmp(format, "SVG") == 0;
	if (*scalable)
		image = RRenderSVG((const char *)bytes, size, width, height);
	else if (RGetImageDataSize(bytes, size, &w, &h) && (double)w * h > maxPixels)
		return NULL;
	else
		image = RDecodeImageData(bytes, size);
	if (image == NULL)
		return NULL;
	rgba = rgbaOf(image);
	*outWidth = (int)image->width;
	*outHeight = (int)image->height;
	RReleaseImage(image);
	return rgba;
}

static const SXPlatform platform = {
	.inflate = inflate,
	.inflatePrefix = inflatePrefix,
	.crc32 = crc32,
	.imageFormat = imageFormat,
	.imageSize = imageSize,
	.decodeImage = decodeImage,
};

static Bool reads(const char *path, const char *type)
{
	return QLReadsDocumentFile(path, type) ? True : False;
}

/* a document's first page, a book's cover, as large as fits in pixels x pixels */
static RImage *draw(const char *path, int pixels)
{
	int width, height;
	unsigned char *rgba = QLDocumentThumbnail(path, pixels, &platform, &width, &height);
	RImage *image = rgba ? RCreateImage((unsigned)width, (unsigned)height, 1) : NULL;

	if (image)
		memcpy(image->data, rgba, (size_t)width * (size_t)height * 4);
	free(rgba);
	return image;
}

static const WMThumbnailReader documentReader = { reads, draw };

void ReadDocumentThumbnails(void)
{
	WMAddThumbnailReader(&documentReader);
}
