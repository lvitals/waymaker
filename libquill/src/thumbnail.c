/*
 * thumbnail.c -- the thumbnails of the documents Quill reads (Quill/QLThumbnail.h)
 *
 * A document opened as any other, its first page drawn by Sextant's
 * raster device as large as fits.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Quill/QLThumbnail.h>
#include <Quill/Quill.h>

#include <stddef.h>

int QLReadsDocumentFile(const char *path, const char *mimeType)
{
	return (mimeType && QLDocumentFormatForMimeType(mimeType) != NULL)
	    || (path && QLDocumentFormatForFileName(path) != NULL);
}

unsigned char *QLDocumentThumbnail(const char *path, int size, const SXPlatform *platform, int *width, int *height)
{
	QLDocument *doc;
	unsigned char *rgba = NULL;

	if (path == NULL || size <= 0)
		return NULL;
	doc = QLOpenDocument(path, platform, NULL);
	if (doc && QLDocumentPageCount(doc) > 0)
		rgba = QLRenderDocumentPageToFit(doc, 0, size, size, width, height, NULL);
	QLCloseDocument(doc);
	return rgba;
}
