/*
 * platform.h -- what docview gives the engines: Sextant's platform on libwings (platform.c, pictures.c)
 *
 * Sextant (the web) and Quill (the documents) build on the C library
 * alone: what depends on where they run they ask of a platform
 * (Sextant/SXPlatform.h), and what they draw they describe to a graphics
 * context whose raster device makes pixels (Sextant/SXRaster.h).
 * libwings knows neither of them. A program that shows their pages
 * gives them a platform made of what it has: this one, of libwings'
 * public API.
 *
 * - the platform (platform.c): the installed fonts of libwings' font
 *   database (WINGs/WSystemFonts.h, WINGs/WFontFile.h), file: URLs, the
 *   colors of the screen's palette, the pictures wraster reads and
 *   writes, the bidi classes of WINGs/WBidi.h, deflate and CRC-32
 *   (WINGs/WCompress.h);
 *
 *     QLDocument *doc = QLOpenDocument("book.cbz", WingsPlatform(scr), &status);
 *
 * - pages as libwings' pictures (pictures.c): a page drawn into an
 *   RImage, and a page made from one.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef DOCVIEW_PLATFORM_H
#define DOCVIEW_PLATFORM_H

#include <Quill/Quill.h>
#include <Sextant/SXPlatform.h>
#include <WINGs/WINGs.h>
#include <wraster.h>

/*
 * The platform, one for the life of the program (never freed). scr
 * gives the system colors, read from its palette as it is when asked;
 * the first call that gives one keeps it (NULL: none yet, the engines'
 * own colors).
 */
const SXPlatform *WingsPlatform(WMScreen *scr);

/* RGBA pixels (as the raster device draws them) as a new RImage; NULL out of memory */
RImage *ImageFromRGBA(const unsigned char *rgba, int width, int height);
/*
 * A page drawn on white paper, pixelsPerPoint device pixels for each
 * point (1: 72 dpi, the page's own size; 96/72: a screen at 100%). A
 * new image (RReleaseImage); NULL and *status on failure.
 */
RImage *RenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, QLDocumentStatus *status);
/* a page drawn as large as fits in maxWidth x maxHeight pixels, its proportions kept: thumbnails */
RImage *RenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight, QLDocumentStatus *status);
/* a page made of an RImage, stored as PNG, put before page at (QLInsertDocumentImage) */
QLDocumentStatus InsertDocumentRImage(QLDocument *doc, int at, RImage *image);

#endif
