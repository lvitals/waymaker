/*
 * documentP.h -- the inside of the document engine: format handlers and devices
 *
 * A format is a handler: a struct WMDocumentFormat that describes it and
 * holds its operations. document.c keeps the table of handlers, tells a
 * file's format, checks every argument and the format's capabilities, and
 * calls the handler only with what is valid (a page in range, a field the
 * format keeps). A handler never sees a WMDocument it does not own,
 * except the source given to its writer, which it reads through the
 * public API (WDocument.h) like any program.
 *
 * Drawing: a handler draws a page through a SXDevice (SXGraphics.h),
 * whatever the device makes of it (pixels, text, a file of another format).
 *
 * To add a format, see docs/libwings/pt-BR/13-documentos.md, "Um formato
 * novo": a file src/doc<format>.c that defines its handler, its name in
 * the table of document.c, its tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_DOCUMENTP_H
#define WINGS_DOCUMENTP_H

#include <WINGs/WArchive.h>
#include <WINGs/WDocument.h>

#include "docfontP.h"

/* ------------------------------------------------------------------ */
/* Telling the format                                                 */
/* ------------------------------------------------------------------ */

/* how sure a handler is that a file is its own; the highest wins, the file name breaks ties */
typedef enum {
	W_DocNoMatch,
	W_DocMatchName,		/* only the extension says so */
	W_DocMatchContainer,	/* a generic container holding the right things (a ZIP of pictures) */
	W_DocMatchSignature	/* a signature of its own (%PDF-, an EPUB's mimetype) */
} W_DocMatch;

/* the bytes at the start of a file every probe sees */
#define W_DOC_PROBE_HEAD 4096

/* a file being told: what a probe and an open may look at */
typedef struct {
	const char *path;
	const SXPlatform *platform;	/* the document's (WMOpenDocument), for the archive */
	const unsigned char *head;	/* the first headSize bytes */
	size_t headSize;
	/* the file opened as an archive: once, when first asked, for every probe */
	WMArchive *archive;
	int archiveTried;
} W_DocProbe;

/* the file as an archive (owned by the probe), NULL when it is not one */
WMArchive *W_DocProbeArchive(W_DocProbe *probe);
/* the archive handed over to the caller (an open that keeps it); NULL when it is not one */
WMArchive *W_DocProbeTakeArchive(W_DocProbe *probe);
/* the file name ends with one of the format's extensions */
int W_DocProbeHasExtension(const W_DocProbe *probe, const WMDocumentFormat *format);

/* the page drawn through device (after the page number is checked) */
WMDocumentStatus W_DocRenderPageTo(WMDocument *doc, int page, SXDevice *device);

/* ------------------------------------------------------------------ */
/* The text and box devices (doctext.c, doclinks.c)                   */
/* ------------------------------------------------------------------ */

/* a device that keeps the text of the glyphs drawn through it; NULL out of memory */
SXDevice *W_NewTextDevice(void);
/* the text it kept, in reading order; the device freed. NULL and *status when memory ran out */
WMDocumentText *W_FinishTextDevice(SXDevice *device, WMDocumentStatus *status);
/* a device that keeps the links given to it */
SXDevice *W_NewBoxDevice(void);
WMDocumentLinks *W_FinishBoxDevice(SXDevice *device, WMDocumentStatus *status);

/* ------------------------------------------------------------------ */
/* Handlers                                                           */
/* ------------------------------------------------------------------ */

/* a page that is one picture: its encoded bytes (the handler's, valid until the document changes) */
typedef struct {
	const unsigned char *data;
	size_t size;
	const char *format;	/* as the platform's imageFormat names it: "PNG", "JPEG"... */
} W_PageImage;

#define W_DOC_FIELD_BIT(field) (1u << (field))

struct WMDocumentFormat {
	const char *name;
	const char *description;	/* English, marked N_(): the program that shows it translates it */
	const char *mimeType;
	const char *const *extensions;
	unsigned capabilities;
	unsigned fields;	/* W_DOC_FIELD_BIT of each field it keeps */

	/* how sure it is the file is its own */
	W_DocMatch (*probe)(W_DocProbe *probe);
	/* the document's state made from the file */
	WMDocumentStatus (*open)(W_DocProbe *probe, void **state);
	/* a new, empty document (WMDocumentCanWrite), with the platform it was created with (may be NULL) */
	WMDocumentStatus (*create)(const SXPlatform *platform, void **state);
	void (*close)(void *state);

	int (*pageCount)(void *state);
	WMDocumentStatus (*pageSize)(void *state, int page, WMDocumentSize *size);
	WMDocumentStatus (*renderPage)(void *state, int page, SXDevice *device);
	/* the picture a page is, when it is one (may be NULL: no page is) */
	int (*pageImage)(void *state, int page, W_PageImage *image);

	/*
	 * WMDocumentCanEditPages; at and from/to already checked. A page
	 * taken out is the handler's own (everything it is: picture, its
	 * metadata, its rotation), kept by the history of edits to be put
	 * back by undo or redo, freed when it no longer can be.
	 */
	WMDocumentStatus (*insertImage)(void *state, int at, const W_PageImage *image);
	void *(*takePage)(void *state, int page);	/* NULL: out of memory */
	WMDocumentStatus (*putPage)(void *state, int at, void *page);
	void (*freePage)(void *page);
	WMDocumentStatus (*movePage)(void *state, int from, int to);
	/* turned quarterTurns (1 to 3) quarters clockwise; may be NULL: pages are not turned */
	WMDocumentStatus (*rotatePage)(void *state, int page, int quarterTurns);

	const char *(*metadata)(void *state, WMDocumentField field);
	/* WMDocumentCanEditMetadata; value NULL removes the field */
	WMDocumentStatus (*setMetadata)(void *state, WMDocumentField field, const char *value);

	/* source, of any format, written to path in this one (WMDocumentCanWrite) */
	WMDocumentStatus (*write)(WMDocument *source, const char *path, const WMDocumentSaveOptions *options);

	/* the outline (may be NULL: the format has none); index already checked, the title the handler's */
	int (*outlineCount)(void *state);
	void (*outlineItem)(void *state, int index, WMDocumentOutlineItem *item);
};

/* the handlers (document.c lists them) */
extern const WMDocumentFormat W_ComicZipFormat, W_ComicTarFormat, W_Comic7zFormat;

/* for a writer: the state of a source of its own format, NULL for another format */
void *W_DocumentState(WMDocument *doc, const WMDocumentFormat *format);
/* the platform the document was opened or created with (may be NULL): for the archives it writes */
const SXPlatform *W_DocumentPlatform(WMDocument *doc);
/*
 * For a writer: page drawn at pixelsPerPoint and encoded as a PNG,
 * malloc'ed, *size bytes; NULL and *status when it cannot be. Drawn and
 * encoded by libwings' raster device and wraster, as WMRenderDocumentPage,
 * until pages are drawn on a device the platform gives (ROADMAP S.5)
 */
unsigned char *W_DocumentPagePNG(WMDocument *doc, int page, double pixelsPerPoint, size_t *size,
				 WMDocumentStatus *status);
/* for a writer: the picture a page of any document is, when it is one */
int W_DocumentPageImage(WMDocument *doc, int page, W_PageImage *image);
/* the status of an archive operation as a document's */
WMDocumentStatus W_DocStatusOfArchive(WMArchiveStatus status);

#endif
