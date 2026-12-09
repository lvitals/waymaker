/*
 * docthumbnails.c -- the document engine draws the thumbnails of the
 * documents it reads (their first page, a book's cover), in the
 * programs that ask for it
 *
 * libwings makes the thumbnails of the file panel; what it does not read
 * itself it asks its readers for, then the installed thumbnailers. A
 * program that links libwdoc adds the engine as a reader here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDocument.h>
#include <WINGs/WEngines.h>

static Bool readsDocument(const char *path, const char *type)
{
	return WMDocumentFormatForMimeType(type) != NULL || WMDocumentFormatForFileName(path) != NULL;
}

/* a document's first page drawn as large as fits in pixels x pixels; NULL when it cannot be */
static RImage *documentCover(const char *path, int pixels)
{
	WMDocument *doc = WMOpenDocument(path, WMSextantPlatform(), NULL);
	RImage *image = NULL;

	if (doc && WMDocumentPageCount(doc) > 0)
		image = WMRenderDocumentPageToFit(doc, 0, pixels, pixels, NULL);
	WMCloseDocument(doc);
	return image;
}

static const W_ThumbnailReader documentReader = { readsDocument, documentCover };

void WMReadDocumentThumbnails(void)
{
	W_AddThumbnailReader(&documentReader);
}
