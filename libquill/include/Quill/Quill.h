/*
 * Quill.h -- Quill, the document engine of Waymaker: documents read, edited and created
 *
 * One interface for every format of documents and books: open a file
 * (its format is told by its content), count and draw its pages, change
 * them and their metadata, and save it, in its own format or in another.
 * A program written against this header reads each format the library
 * gains without a change.
 *
 *   QLDocumentStatus status;
 *   QLDocument *doc = QLOpenDocument("book.cbz", platform, &status);
 *
 *   if (doc == NULL) {
 *           fprintf(stderr, "%s\n", QLDocumentStatusString(status));
 *           return;
 *   }
 *   QLDrawDocumentPage(doc, 0, device);   (any SXDevice: pixels, text, links...)
 *   rgba = QLRenderDocumentPage(doc, 0, 2.0, &width, &height, &status);
 *   QLSetDocumentMetadata(doc, QLDocumentTitle, "A title");
 *   QLSaveDocument(doc, "book.cbt", QLDocumentFormatForFileName("book.cbt"));
 *   QLCloseDocument(doc);
 *
 * Quill builds on Sextant, the web engine (its graphics context, its
 * text and link devices, its XML and UTF-8), and on the C library: it
 * never knows a toolkit. What depends on the system comes from the
 * platform given at open or create (Sextant/SXPlatform.h): the
 * compression of the books kept in archives, the formats, sizes and turns
 * of their pictures, their pixels and the pages encoded as pictures. NULL
 * gives the formats that need none. The program that uses Quill gives
 * the platform; pages come out as pixels through Sextant's raster device.
 *
 * Geometry: pages are measured in points, 1/72 of an inch (the unit of
 * PDF and PostScript), from their top left corner, y going down. A page
 * that is a picture without a resolution of its own takes one CSS pixel
 * (1/96 inch) per pixel.
 *
 * Pages are numbered from 0. Strings are UTF-8. A status out argument
 * may be NULL when the caller does not need it. Texts for people
 * (statuses, field labels, format descriptions, undo names) are English:
 * the program that shows them translates them.
 *
 * The guide: docs/libquill/en (docs/libquill/pt-BR).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef QUILL_QUILL_H
#define QUILL_QUILL_H

#include <stddef.h>

#include <Sextant/SXGraphics.h>	/* the device pages are drawn on */
#include <Sextant/SXPlatform.h>	/* the platform, SXCompressLevel */
#include <Sextant/SXRaster.h>	/* pages drawn into pixels */
#include <Sextant/SXText.h>	/* the text and links of a page */

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

typedef struct QLDocument QLDocument;
/* the description of a format; the library's, never freed */
typedef struct QLDocumentFormat QLDocumentFormat;

typedef enum {
	QLDocumentOK,
	QLDocumentErrorOpen,		/* the file cannot be opened or read */
	QLDocumentErrorFormat,		/* no format of the library reads it */
	QLDocumentErrorCorrupt,		/* a file of the format, damaged */
	QLDocumentErrorUnsupported,	/* a part of the file this library does not read yet */
	QLDocumentErrorNotAllowed,	/* the format cannot do that (QLDocumentFormatCapabilities) */
	QLDocumentErrorInvalid,		/* an argument out of range: a page number, a field */
	QLDocumentErrorNoMemory,
	QLDocumentErrorWrite		/* the file cannot be written */
} QLDocumentStatus;

/* the status in words, in English: a program shows its translation */
const char *QLDocumentStatusString(QLDocumentStatus status);

/* ------------------------------------------------------------------ */
/* Geometry                                                           */
/* ------------------------------------------------------------------ */

#define QLDocumentPointsPerInch 72.0
#define QLDocumentCSSPixelsPerInch 96.0

typedef struct {
	double width, height;	/* points */
} QLDocumentSize;

/* a box of a page (its corners, points, y down) is an SXBox, Sextant/SXText.h */

/* ------------------------------------------------------------------ */
/* Formats                                                            */
/* ------------------------------------------------------------------ */

/* what a format can do */
enum {
	QLDocumentCanRead = 1 << 0,
	QLDocumentCanWrite = 1 << 1,		/* a file can be written in it: new documents, conversions */
	QLDocumentCanEditPages = 1 << 2,	/* pages inserted, removed, moved */
	QLDocumentCanEditMetadata = 1 << 3,
	QLDocumentReflowable = 1 << 4		/* the text follows the width it is given (books, web pages) */
};

/* the metadata a document may have */
typedef enum {
	QLDocumentTitle,
	QLDocumentAuthor,
	QLDocumentSubject,	/* a summary, a description */
	QLDocumentKeywords,	/* separated by commas */
	QLDocumentPublisher,
	QLDocumentLanguage,	/* a BCP 47 tag: "pt-BR" */
	QLDocumentDate,		/* ISO 8601: "2026", "2026-12", "2026-12-07" */
	QLDocumentCreator,	/* the program that made it */
	QLDocumentFieldCount
} QLDocumentField;

/* the name of a field, in English (a program shows its translation): for the labels of a form */
const char *QLDocumentFieldLabel(QLDocumentField field);

/* the formats the library knows, 0 to QLDocumentFormatCount - 1 */
int QLDocumentFormatCount(void);
const QLDocumentFormat *QLDocumentFormatAt(int index);
/* by name ("CBZ"), case ignored; NULL when none */
const QLDocumentFormat *QLFindDocumentFormat(const char *name);
/* by the extension of a file name ("a/b.cbz"); NULL when none */
const QLDocumentFormat *QLDocumentFormatForFileName(const char *fileName);
/* by MIME type ("application/vnd.comicbook+zip"); NULL when none */
const QLDocumentFormat *QLDocumentFormatForMimeType(const char *mimeType);

const char *QLDocumentFormatName(const QLDocumentFormat *format);
/* a line for people, in English (a program shows its translation): "Comic book (ZIP)" */
const char *QLDocumentFormatDescription(const QLDocumentFormat *format);
const char *QLDocumentFormatMimeType(const QLDocumentFormat *format);
/* its file name extensions without the dot, NULL ended; the first is the one to give new files */
const char *const *QLDocumentFormatExtensions(const QLDocumentFormat *format);
/* QLDocumentCanRead, QLDocumentCanWrite... ored */
unsigned QLDocumentFormatCapabilities(const QLDocumentFormat *format);
/* the format keeps that field */
int QLDocumentFormatHasField(const QLDocumentFormat *format, QLDocumentField field);

/* ------------------------------------------------------------------ */
/* Documents                                                          */
/* ------------------------------------------------------------------ */

/* a file opened, its format told by its content (its name only breaks ties); NULL and *status on failure */
QLDocument *QLOpenDocument(const char *path, const SXPlatform *platform, QLDocumentStatus *status);
/* a new, empty document of a format that can be written */
QLDocument *QLCreateDocument(const QLDocumentFormat *format, const SXPlatform *platform, QLDocumentStatus *status);
/* closed and freed, saved or not */
void QLCloseDocument(QLDocument *doc);

const QLDocumentFormat *QLGetDocumentFormat(QLDocument *doc);
/* the file it was opened from or last saved to; NULL for a new one never saved */
const char *QLGetDocumentPath(QLDocument *doc);
/* changed since it was opened or last saved */
int QLIsDocumentModified(QLDocument *doc);

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

int QLDocumentPageCount(QLDocument *doc);
QLDocumentStatus QLGetDocumentPageSize(QLDocument *doc, int page, QLDocumentSize *size);
/*
 * The page drawn through device, in page points (the device's
 * pageToDevice takes them to its own): what it draws, its text, its
 * links. A page that is a picture is drawn as one image filling it.
 */
QLDocumentStatus QLDrawDocumentPage(QLDocument *doc, int page, SXDevice *device);
/*
 * The page drawn into pixels on white paper at pixelsPerPoint (Sextant's
 * raster device, Sextant/SXRaster.h: RGBA, 8 bits a channel, alpha not
 * premultiplied, rows top down), malloc'ed, *width x *height of them; its
 * pictures decoded by the document's platform. NULL and *status on
 * failure. To show a page at 100% on a screen, draw it at 96.0 / 72.0
 * pixels a point, times the zoom, times the screen's scale.
 */
unsigned char *QLRenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, int *width, int *height,
				    QLDocumentStatus *status);
/* the same, as large as fits in maxWidth x maxHeight pixels: thumbnails */
unsigned char *QLRenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight, int *width,
					 int *height, QLDocumentStatus *status);

/* ------------------------------------------------------------------ */
/* Text: extraction, search, selection, copy                          */
/* ------------------------------------------------------------------ */

/*
 * The text a page draws, in reading order, with the box of each of its
 * characters (Sextant/SXText.h: search, selection, copy; freed with
 * SXFreeText). A page of pictures has none: an empty string. NULL and
 * *status on failure.
 */
SXText *QLGetDocumentPageText(QLDocument *doc, int page, QLDocumentStatus *status);

/* ------------------------------------------------------------------ */
/* The outline: the document's table of contents                      */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *title;	/* UTF-8 */
	int level;		/* 0 for the top entries, 1 for the ones under them... */
	int page;
	double x, y;		/* the point of the page it begins at, points; negative: the top left */
} QLDocumentOutlineItem;

/* its entries, in the order of the document; 0 when it has none */
int QLDocumentOutlineCount(QLDocument *doc);
/* entry index into *item, its title valid until the document changes; 0 out of range */
int QLGetDocumentOutlineItem(QLDocument *doc, int index, QLDocumentOutlineItem *item);

/* ------------------------------------------------------------------ */
/* Links                                                              */
/* ------------------------------------------------------------------ */

/*
 * The links of a page (Sextant/SXText.h: SXLinkCount, SXLinkAt,
 * SXLinkAtPoint; freed with SXFreeLinks): an SXLink with a uri leads
 * out of the document, one without to a place of its own. NULL and
 * *status on failure.
 */
SXLinks *QLGetDocumentPageLinks(QLDocument *doc, int page, QLDocumentStatus *status);

/* ------------------------------------------------------------------ */
/* Editing (QLDocumentCanEditPages, QLDocumentCanEditMetadata)        */
/* ------------------------------------------------------------------ */

/*
 * A page made of a picture, put before page at (QLDocumentPageCount:
 * at the end). From the bytes of an image file, kept as they are (no
 * new compression), any picture the platform tells and measures; or
 * from a file.
 */
QLDocumentStatus QLInsertDocumentImage(QLDocument *doc, int at, const void *data, size_t size);
QLDocumentStatus QLInsertDocumentImageFile(QLDocument *doc, int at, const char *path);
QLDocumentStatus QLRemoveDocumentPage(QLDocument *doc, int page);
/* page from becomes page to; the pages between move by one */
QLDocumentStatus QLMoveDocumentPage(QLDocument *doc, int from, int to);
/* page turned quarterTurns quarters clockwise (negative: anticlockwise), as it is saved */
QLDocumentStatus QLRotateDocumentPage(QLDocument *doc, int page, int quarterTurns);
/* every page turned so, one edit (one undo): the pages keep reading one after the other */
QLDocumentStatus QLRotateDocument(QLDocument *doc, int quarterTurns);

/*
 * Undo and redo: each edit (pages inserted, removed, moved, turned;
 * metadata) taken back and made again, the last first. An edit made
 * after an undo drops what could be redone. The document is modified
 * when it is not as it was last saved (or opened): undoing back to that
 * point makes it unmodified again.
 */
int QLCanUndoDocument(QLDocument *doc);
int QLCanRedoDocument(QLDocument *doc);
/* what an undo or a redo would do, in English ("Remove Page"; a program shows its translation), for a menu; NULL when none */
const char *QLDocumentUndoName(QLDocument *doc);
const char *QLDocumentRedoName(QLDocument *doc);
QLDocumentStatus QLUndoDocument(QLDocument *doc);
QLDocumentStatus QLRedoDocument(QLDocument *doc);

/* a field's value (the document's, valid until it changes), NULL when it has none */
const char *QLGetDocumentMetadata(QLDocument *doc, QLDocumentField field);
/* a field set (NULL or "" removes it); QLDocumentErrorNotAllowed when the format does not keep it */
QLDocumentStatus QLSetDocumentMetadata(QLDocument *doc, QLDocumentField field, const char *value);

/* ------------------------------------------------------------------ */
/* Saving                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	SXCompressLevel compression;	/* for the formats that compress */
	double rasterPixelsPerInch;	/* pages drawn as pictures to be saved in a format of pictures */
} QLDocumentSaveOptions;

/* the options QLSaveDocument uses: default compression, the resolution of print (300 dpi) */
void QLDefaultDocumentSaveOptions(QLDocumentSaveOptions *options);

/*
 * The document written to path in format (NULL: its own), which must be
 * able to write (QLDocumentCanWrite). Any format the library reads can be
 * saved in any format it writes: what the destination cannot hold is
 * converted (pages drawn as pictures for a comic book) or left out.
 * The file is replaced only once the new one is complete. Saved in its
 * own format, the document then belongs to path and is no longer
 * modified.
 */
QLDocumentStatus QLSaveDocument(QLDocument *doc, const char *path, const QLDocumentFormat *format);
QLDocumentStatus QLSaveDocumentWithOptions(QLDocument *doc, const char *path, const QLDocumentFormat *format,
					   const QLDocumentSaveOptions *options);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
