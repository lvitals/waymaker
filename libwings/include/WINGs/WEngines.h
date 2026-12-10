/*
 * WEngines.h -- libwings and the engines: Sextant (the web) and Quill (the documents)
 *
 * Sextant and Quill build on the C library alone: what depends on where
 * they run they ask of a platform (Sextant/SXPlatform.h), and what they
 * draw they describe to a graphics context (Sextant/SXGraphics.h). This
 * is libwings' side of them, joined inside libwings.so (src/engines/):
 *
 * - the platform: the fonts of its font database, local files, the
 *   colors of its palette, the pictures wraster reads (their formats and
 *   sizes, a picture turned, a page drawn as one), the bidi classes of
 *   WBidi.h, its deflate and CRC-32 (WCompress.h). A program of libwings
 *   hands it to the engines:
 *
 *     QLDocument *doc = QLOpenDocument("book.cbz", WMSextantPlatform(), &status);
 *
 * - the pages in pixels: a page of a document drawn into an RImage by
 *   libwings' rasterizer, and a page made from an RImage;
 * - the thumbnails of the file panel drawn by Quill.
 *
 * The widgets are WDocumentView.h (a Quill document) and WWebView.h (a
 * page of Sextant).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WENGINES_H_
#define _WENGINES_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <Quill/Quill.h>
#include <Sextant/SXPlatform.h>
#include <wraster.h>

/* the platform of libwings, one for the life of the program (never freed) */
const SXPlatform *WMSextantPlatform(void);

/*
 * A page drawn on white paper, pixelsPerPoint device pixels for each
 * point (1: 72 dpi, the page's own size; 96/72: a screen at 100%). A
 * new image (RReleaseImage); NULL and *status on failure.
 */
RImage *WMRenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, QLDocumentStatus *status);
/* a page drawn as large as fits in maxWidth x maxHeight pixels, its proportions kept: thumbnails */
RImage *WMRenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight,
				  QLDocumentStatus *status);

/* a page made of an RImage, stored as PNG, put before page at (QLInsertDocumentImage) */
QLDocumentStatus WMInsertDocumentRImage(QLDocument *doc, int at, RImage *image);

/*
 * The thumbnails of the file panel drawn by Quill too, for the documents
 * it reads (their first page): once, at the program's start. Without
 * it, documents get theirs from the installed thumbnailers.
 */
void WMReadDocumentThumbnails(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
