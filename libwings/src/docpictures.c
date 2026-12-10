/*
 * docpictures.c -- the documents and libwings' pictures (RImage)
 *
 * The document engine knows pictures only as encoded bytes, told and
 * measured by its platform; an RImage is libwings'. A page made from one
 * is joined here, on libwings' side: the picture encoded as a PNG by
 * wraster, then put in as any image file is (WMInsertDocumentImage).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WDocument.h>

#include <stdlib.h>

WMDocumentStatus WMInsertDocumentRImage(WMDocument *doc, int at, RImage *image)
{
	size_t size;
	unsigned char *png;
	WMDocumentStatus result;

	if (image == NULL)
		return WMDocumentErrorInvalid;
	png = RSavePNGToMemory(image, &size);
	if (png == NULL)
		return WMDocumentErrorNoMemory;
	result = WMInsertDocumentImage(doc, at, png, size);
	free(png);
	return result;
}
