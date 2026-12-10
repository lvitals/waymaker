/*
 * QLThumbnail.h -- the thumbnails of the documents Quill reads
 *
 * What a file manager or a file panel shows for a document: its first
 * page, a book's cover, drawn into pixels as large as fits in a square.
 * The file is told by its content, its MIME type or its name, as
 * QLOpenDocument tells it.
 *
 *   if (QLReadsDocumentFile(path, mimeType)) {
 *           int width, height;
 *           unsigned char *rgba = QLDocumentThumbnail(path, 256, platform, &width, &height);
 *           ...
 *           free(rgba);
 *   }
 *
 * Pixels as Sextant's raster device draws them (Sextant/SXRaster.h):
 * RGBA, 8 bits a channel, alpha not premultiplied, rows top down. The
 * platform (Sextant/SXPlatform.h) decodes the pictures and the archives
 * the document is kept in, as for any document.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef QUILL_QLTHUMBNAIL_H
#define QUILL_QLTHUMBNAIL_H

#include <Sextant/SXPlatform.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* whether the file is of a format Quill reads, by its MIME type (may be NULL) or its name; the file is not read */
int QLReadsDocumentFile(const char *path, const char *mimeType);

/*
 * The thumbnail of the document at path: its first page as large as
 * fits in size x size pixels, its proportions kept, malloc'ed, *width x
 * *height of them. NULL when the file cannot be read as a document, has
 * no page, or memory runs out.
 */
unsigned char *QLDocumentThumbnail(const char *path, int size, const SXPlatform *platform, int *width, int *height);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
