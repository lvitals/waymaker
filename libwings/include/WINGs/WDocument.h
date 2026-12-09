/*
 * WDocument.h -- the document engine of libwings: documents read, edited and created
 *
 * One interface for every format of documents and books: open a file
 * (its format is told by its content), count and draw its pages, change
 * them and their metadata, and save it, in its own format or in another.
 * A program written against this header reads each format the library
 * gains without a change.
 *
 *   WMDocumentStatus status;
 *   WMDocument *doc = WMOpenDocument("book.cbz", WMSextantPlatform(), &status);   (WEngines.h)
 *
 *   if (doc == NULL) {
 *           fprintf(stderr, "%s\n", _(WMDocumentStatusString(status)));
 *           return;
 *   }
 *   RImage *page = WMRenderDocumentPage(doc, 0, 2.0, &status);   (2 pixels a point: 144 dpi)
 *   WMSetDocumentMetadata(doc, WMDocumentTitle, "A title");
 *   WMSaveDocument(doc, "book.cbt", WMDocumentFormatForFileName("book.cbt"));
 *   WMCloseDocument(doc);
 *
 * Geometry: pages are measured in points, 1/72 of an inch (the unit of
 * PDF and PostScript), from their top left corner, y going down. A page
 * that is a picture without a resolution of its own takes one CSS pixel
 * (1/96 inch) per pixel.
 *
 * What depends on the system comes from the platform given at open or
 * create (Sextant/SXPlatform.h; libwings gives WMSextantPlatform(),
 * WEngines.h): the compression of the books kept in archives. NULL gives
 * the formats that need none.
 *
 * Pages are numbered from 0. Strings are UTF-8. A status out argument
 * may be NULL when the caller does not need it.
 *
 * The guide: docs/libwings/pt-BR/13-documentos.md (en/13-documents.md).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCUMENT_H_
#define _WDOCUMENT_H_

#include <stddef.h>

#include <Sextant/SXPlatform.h>	/* the platform, SXCompressLevel */
#include <wraster.h>

typedef struct WMDocument WMDocument;
/* the description of a format; the library's, never freed */
typedef struct WMDocumentFormat WMDocumentFormat;

typedef enum {
	WMDocumentOK,
	WMDocumentErrorOpen,		/* the file cannot be opened or read */
	WMDocumentErrorFormat,		/* no format of the library reads it */
	WMDocumentErrorCorrupt,		/* a file of the format, damaged */
	WMDocumentErrorUnsupported,	/* a part of the file this library does not read yet */
	WMDocumentErrorNotAllowed,	/* the format cannot do that (WMDocumentFormatCapabilities) */
	WMDocumentErrorInvalid,		/* an argument out of range: a page number, a field */
	WMDocumentErrorNoMemory,
	WMDocumentErrorWrite		/* the file cannot be written */
} WMDocumentStatus;

/* the status in words, in English: a program shows _(it), the translations are in libwings' catalog */
const char *WMDocumentStatusString(WMDocumentStatus status);

/* ------------------------------------------------------------------ */
/* Geometry                                                           */
/* ------------------------------------------------------------------ */

#define WMDocumentPointsPerInch 72.0
#define WMDocumentCSSPixelsPerInch 96.0

typedef struct {
	double width, height;	/* points */
} WMDocumentSize;

/* a rectangle of a page: points, from its top left corner, y down */
typedef struct {
	double x0, y0, x1, y1;
} WMDocumentRect;

/* ------------------------------------------------------------------ */
/* Formats                                                            */
/* ------------------------------------------------------------------ */

/* what a format can do */
enum {
	WMDocumentCanRead = 1 << 0,
	WMDocumentCanWrite = 1 << 1,		/* a file can be written in it: new documents, conversions */
	WMDocumentCanEditPages = 1 << 2,	/* pages inserted, removed, moved */
	WMDocumentCanEditMetadata = 1 << 3,
	WMDocumentReflowable = 1 << 4		/* the text follows the width it is given (books, web pages) */
};

/* the metadata a document may have */
typedef enum {
	WMDocumentTitle,
	WMDocumentAuthor,
	WMDocumentSubject,	/* a summary, a description */
	WMDocumentKeywords,	/* separated by commas */
	WMDocumentPublisher,
	WMDocumentLanguage,	/* a BCP 47 tag: "pt-BR" */
	WMDocumentDate,		/* ISO 8601: "2026", "2026-12", "2026-12-07" */
	WMDocumentCreator,	/* the program that made it */
	WMDocumentFieldCount
} WMDocumentField;

/* the name of a field, in English (a program shows _(it)): for the labels of a form */
const char *WMDocumentFieldLabel(WMDocumentField field);

/* the formats the library knows, 0 to WMDocumentFormatCount - 1 */
int WMDocumentFormatCount(void);
const WMDocumentFormat *WMDocumentFormatAt(int index);
/* by name ("CBZ"), case ignored; NULL when none */
const WMDocumentFormat *WMFindDocumentFormat(const char *name);
/* by the extension of a file name ("a/b.cbz"); NULL when none */
const WMDocumentFormat *WMDocumentFormatForFileName(const char *fileName);
/* by MIME type ("application/vnd.comicbook+zip"); NULL when none */
const WMDocumentFormat *WMDocumentFormatForMimeType(const char *mimeType);

const char *WMDocumentFormatName(const WMDocumentFormat *format);
/* a line for people, in English (a program shows _(it)): "Comic book (ZIP)" */
const char *WMDocumentFormatDescription(const WMDocumentFormat *format);
const char *WMDocumentFormatMimeType(const WMDocumentFormat *format);
/* its file name extensions without the dot, NULL ended; the first is the one to give new files */
const char *const *WMDocumentFormatExtensions(const WMDocumentFormat *format);
/* WMDocumentCanRead, WMDocumentCanWrite... ored */
unsigned WMDocumentFormatCapabilities(const WMDocumentFormat *format);
/* the format keeps that field */
int WMDocumentFormatHasField(const WMDocumentFormat *format, WMDocumentField field);

/* ------------------------------------------------------------------ */
/* Documents                                                          */
/* ------------------------------------------------------------------ */

/* a file opened, its format told by its content (its name only breaks ties); NULL and *status on failure */
WMDocument *WMOpenDocument(const char *path, const SXPlatform *platform, WMDocumentStatus *status);
/* a new, empty document of a format that can be written */
WMDocument *WMCreateDocument(const WMDocumentFormat *format, const SXPlatform *platform, WMDocumentStatus *status);
/* closed and freed, saved or not */
void WMCloseDocument(WMDocument *doc);

const WMDocumentFormat *WMGetDocumentFormat(WMDocument *doc);
/* the file it was opened from or last saved to; NULL for a new one never saved */
const char *WMGetDocumentPath(WMDocument *doc);
/* changed since it was opened or last saved */
int WMIsDocumentModified(WMDocument *doc);

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

int WMDocumentPageCount(WMDocument *doc);
WMDocumentStatus WMGetDocumentPageSize(WMDocument *doc, int page, WMDocumentSize *size);
/*
 * A page drawn on white paper, pixelsPerPoint device pixels for each
 * point (1: 72 dpi, the page's own size; 96/72: a screen at 100%). A
 * new image (RReleaseImage); NULL and *status on failure.
 */
RImage *WMRenderDocumentPage(WMDocument *doc, int page, double pixelsPerPoint, WMDocumentStatus *status);
/* a page drawn as large as fits in maxWidth x maxHeight pixels, its proportions kept: thumbnails */
RImage *WMRenderDocumentPageToFit(WMDocument *doc, int page, int maxWidth, int maxHeight,
				  WMDocumentStatus *status);

/*
 * The thumbnails of the file panel drawn by the engine too, for the
 * documents it reads (their first page): once, at the program's start.
 * Without it, documents get theirs from the installed thumbnailers.
 */
void WMReadDocumentThumbnails(void);

/* ------------------------------------------------------------------ */
/* Text: extraction, search, selection, copy                          */
/* ------------------------------------------------------------------ */

/*
 * The text a page draws, as a string in reading order and the box of
 * each of its characters. Characters on one baseline make a line, a
 * space put where a gap between them is as wide as one; lines close
 * together make a block. Each line ends with "\n", each block but the
 * last with one more. A page of pictures has none: an empty string.
 *
 * Characters are counted from 0 in code points, not bytes. The ones the
 * page does not draw (the spaces and line ends put in) have a box of no
 * width where they stand.
 */
typedef struct WMDocumentText WMDocumentText;

/* NULL and *status on failure */
WMDocumentText *WMGetDocumentPageText(WMDocument *doc, int page, WMDocumentStatus *status);
void WMFreeDocumentText(WMDocumentText *text);

/* the text, UTF-8, valid until the text is freed */
const char *WMDocumentTextString(WMDocumentText *text);
int WMDocumentTextLength(WMDocumentText *text);	/* characters */
WMDocumentRect WMDocumentTextCharBox(WMDocumentText *text, int index);
/* where character index begins in the string, in bytes; the string's length for index == length */
size_t WMDocumentTextCharOffset(WMDocumentText *text, int index);
/* characters first to first + count - 1 as a new string (wfree); NULL when out of range */
char *WMCopyDocumentText(WMDocumentText *text, int first, int count);

enum {
	WMDocumentFindIgnoreCase = 1 << 0,
	WMDocumentFindBackwards = 1 << 1,	/* the last match that begins before from */
	WMDocumentFindWholeWords = 1 << 2	/* a match neither begins nor ends inside a word */
};

/*
 * The first character of the next match of needle (UTF-8) at or after
 * character from, or of the last one before it with
 * WMDocumentFindBackwards; *length its characters. -1 when there is
 * none. The line ends of the text match any white space of the needle,
 * so a phrase broken across lines is found.
 */
int WMFindDocumentText(WMDocumentText *text, const char *needle, int from, unsigned options, int *length);

/* the character at the point (points), or the nearest on its line, or the nearest of all; -1 for no text */
int WMDocumentTextCharAt(WMDocumentText *text, double x, double y);
/*
 * The selection a drag from (x0, y0) to (x1, y1) makes, in reading
 * order: *first and *count characters (0 when there is no text).
 */
void WMDocumentTextSelect(WMDocumentText *text, double x0, double y0, double x1, double y1, int *first, int *count);
/*
 * The rectangles that cover characters first to first + count - 1, one
 * for the part on each line, into boxes (at most max); how many there
 * are in all. To highlight a match or a selection.
 */
int WMDocumentTextRangeBoxes(WMDocumentText *text, int first, int count, WMDocumentRect *boxes, int max);

/* ------------------------------------------------------------------ */
/* The outline: the document's table of contents                      */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *title;	/* UTF-8 */
	int level;		/* 0 for the top entries, 1 for the ones under them... */
	int page;
	double x, y;		/* the point of the page it begins at, points; negative: the top left */
} WMDocumentOutlineItem;

/* its entries, in the order of the document; 0 when it has none */
int WMDocumentOutlineCount(WMDocument *doc);
/* entry index into *item, its title valid until the document changes; 0 out of range */
int WMGetDocumentOutlineItem(WMDocument *doc, int index, WMDocumentOutlineItem *item);

/* ------------------------------------------------------------------ */
/* Links                                                              */
/* ------------------------------------------------------------------ */

typedef enum {
	WMDocumentLinkURI,	/* a web address, a mail address, a file */
	WMDocumentLinkPage	/* a page of the document */
} WMDocumentLinkKind;

typedef struct {
	WMDocumentRect area;	/* where it is clicked */
	WMDocumentLinkKind kind;
	const char *uri;	/* WMDocumentLinkURI */
	int page;		/* WMDocumentLinkPage: the page */
	double x, y;		/* and the point of it to show, points; negative: the top left */
} WMDocumentLink;

typedef struct WMDocumentLinks WMDocumentLinks;

/* the links of a page; NULL and *status on failure */
WMDocumentLinks *WMGetDocumentPageLinks(WMDocument *doc, int page, WMDocumentStatus *status);
void WMFreeDocumentLinks(WMDocumentLinks *links);
int WMDocumentLinkCount(WMDocumentLinks *links);
/* valid until the links are freed */
const WMDocumentLink *WMDocumentLinkAt(WMDocumentLinks *links, int index);
/* the link under the point (points), the last drawn when they overlap; NULL for none */
const WMDocumentLink *WMDocumentLinkAtPoint(WMDocumentLinks *links, double x, double y);

/* ------------------------------------------------------------------ */
/* Editing (WMDocumentCanEditPages, WMDocumentCanEditMetadata)        */
/* ------------------------------------------------------------------ */

/*
 * A page made of a picture, put before page at (WMDocumentPageCount:
 * at the end). From the bytes of an image file, kept as they are (no
 * new compression); from a file; or from an RImage, stored as PNG.
 */
WMDocumentStatus WMInsertDocumentImage(WMDocument *doc, int at, const void *data, size_t size);
WMDocumentStatus WMInsertDocumentImageFile(WMDocument *doc, int at, const char *path);
WMDocumentStatus WMInsertDocumentRImage(WMDocument *doc, int at, RImage *image);
WMDocumentStatus WMRemoveDocumentPage(WMDocument *doc, int page);
/* page from becomes page to; the pages between move by one */
WMDocumentStatus WMMoveDocumentPage(WMDocument *doc, int from, int to);
/* page turned quarterTurns quarters clockwise (negative: anticlockwise), as it is saved */
WMDocumentStatus WMRotateDocumentPage(WMDocument *doc, int page, int quarterTurns);
/* every page turned so, one edit (one undo): the pages keep reading one after the other */
WMDocumentStatus WMRotateDocument(WMDocument *doc, int quarterTurns);

/*
 * Undo and redo: each edit (pages inserted, removed, moved, turned;
 * metadata) taken back and made again, the last first. An edit made
 * after an undo drops what could be redone. The document is modified
 * when it is not as it was last saved (or opened): undoing back to that
 * point makes it unmodified again.
 */
int WMCanUndoDocument(WMDocument *doc);
int WMCanRedoDocument(WMDocument *doc);
/* what an undo or a redo would do, in English ("Remove Page"; a program shows _(it)), for a menu; NULL when none */
const char *WMDocumentUndoName(WMDocument *doc);
const char *WMDocumentRedoName(WMDocument *doc);
WMDocumentStatus WMUndoDocument(WMDocument *doc);
WMDocumentStatus WMRedoDocument(WMDocument *doc);

/* a field's value (the document's, valid until it changes), NULL when it has none */
const char *WMGetDocumentMetadata(WMDocument *doc, WMDocumentField field);
/* a field set (NULL or "" removes it); WMDocumentErrorNotAllowed when the format does not keep it */
WMDocumentStatus WMSetDocumentMetadata(WMDocument *doc, WMDocumentField field, const char *value);

/* ------------------------------------------------------------------ */
/* Saving                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	SXCompressLevel compression;	/* for the formats that compress */
	double rasterPixelsPerInch;	/* pages drawn as pictures to be saved in a format of pictures */
} WMDocumentSaveOptions;

/* the options WMSaveDocument uses: default compression, the resolution of print (300 dpi) */
void WMDefaultDocumentSaveOptions(WMDocumentSaveOptions *options);

/*
 * The document written to path in format (NULL: its own), which must be
 * able to write (WMDocumentCanWrite). Any format the library reads can be
 * saved in any format it writes: what the destination cannot hold is
 * converted (pages drawn as pictures for a comic book) or left out.
 * The file is replaced only once the new one is complete. Saved in its
 * own format, the document then belongs to path and is no longer
 * modified.
 */
WMDocumentStatus WMSaveDocument(WMDocument *doc, const char *path, const WMDocumentFormat *format);
WMDocumentStatus WMSaveDocumentWithOptions(WMDocument *doc, const char *path, const WMDocumentFormat *format,
					   const WMDocumentSaveOptions *options);

#endif
