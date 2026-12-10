/*
 * documentP.h -- the inside of the document engine: format handlers and devices
 *
 * A format is a handler: a struct QLDocumentFormat that describes it and
 * holds its operations. document.c keeps the table of handlers, tells a
 * file's format, checks every argument and the format's capabilities, and
 * calls the handler only with what is valid (a page in range, a field the
 * format keeps). A handler never sees a QLDocument it does not own,
 * except the source given to its writer, which it reads through the
 * public API (Quill.h) like any program.
 *
 * Drawing: a handler draws a page through a SXDevice (SXGraphics.h),
 * whatever the device makes of it (pixels, text, a file of another format).
 *
 * To add a format, see docs/libquill/en, "A new format": a file
 * src/formats/<format>.c that defines its handler, its name in the
 * table of document.c, its tests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef QUILL_DOCUMENTP_H
#define QUILL_DOCUMENTP_H

#include <Quill/QLArchive.h>
#include <Quill/Quill.h>


/* ------------------------------------------------------------------ */
/* Telling the format                                                 */
/* ------------------------------------------------------------------ */

/* how sure a handler is that a file is its own; the highest wins, the file name breaks ties */
typedef enum {
	QL_DocNoMatch,
	QL_DocMatchName,		/* only the extension says so */
	QL_DocMatchContainer,	/* a generic container holding the right things (a ZIP of pictures) */
	QL_DocMatchSignature	/* a signature of its own (%PDF-, an EPUB's mimetype) */
} QL_DocMatch;

/* the bytes at the start of a file every probe sees */
#define QL_DOC_PROBE_HEAD 4096

/* a file being told: what a probe and an open may look at */
typedef struct {
	const char *path;
	const SXPlatform *platform;	/* the document's (QLOpenDocument), for the archive */
	const unsigned char *head;	/* the first headSize bytes */
	size_t headSize;
	/* the file opened as an archive: once, when first asked, for every probe */
	QLArchive *archive;
	int archiveTried;
} QL_DocProbe;

/* the file as an archive (owned by the probe), NULL when it is not one */
QLArchive *QL_DocProbeArchive(QL_DocProbe *probe);
/* the archive handed over to the caller (an open that keeps it); NULL when it is not one */
QLArchive *QL_DocProbeTakeArchive(QL_DocProbe *probe);
/* the file name ends with one of the format's extensions */
int QL_DocProbeHasExtension(const QL_DocProbe *probe, const QLDocumentFormat *format);

/* ------------------------------------------------------------------ */
/* Handlers                                                           */
/* ------------------------------------------------------------------ */

/* a page that is one picture: its encoded bytes (the handler's, valid until the document changes) */
typedef struct {
	const unsigned char *data;
	size_t size;
	const char *format;	/* as the platform's imageFormat names it: "PNG", "JPEG"... */
} QL_PageImage;

#define QL_DOC_FIELD_BIT(field) (1u << (field))

struct QLDocumentFormat {
	const char *name;
	const char *description;	/* English, marked N_(): the program that shows it translates it */
	const char *mimeType;
	const char *const *extensions;
	unsigned capabilities;
	unsigned fields;	/* QL_DOC_FIELD_BIT of each field it keeps */

	/* how sure it is the file is its own */
	QL_DocMatch (*probe)(QL_DocProbe *probe);
	/* the document's state made from the file */
	QLDocumentStatus (*open)(QL_DocProbe *probe, void **state);
	/* a new, empty document (QLDocumentCanWrite), with the platform it was created with (may be NULL) */
	QLDocumentStatus (*create)(const SXPlatform *platform, void **state);
	void (*close)(void *state);

	int (*pageCount)(void *state);
	QLDocumentStatus (*pageSize)(void *state, int page, QLDocumentSize *size);
	QLDocumentStatus (*renderPage)(void *state, int page, SXDevice *device);
	/* the picture a page is, when it is one (may be NULL: no page is) */
	int (*pageImage)(void *state, int page, QL_PageImage *image);

	/*
	 * QLDocumentCanEditPages; at and from/to already checked. A page
	 * taken out is the handler's own (everything it is: picture, its
	 * metadata, its rotation), kept by the history of edits to be put
	 * back by undo or redo, freed when it no longer can be.
	 */
	QLDocumentStatus (*insertImage)(void *state, int at, const QL_PageImage *image);
	void *(*takePage)(void *state, int page);	/* NULL: out of memory */
	QLDocumentStatus (*putPage)(void *state, int at, void *page);
	void (*freePage)(void *page);
	QLDocumentStatus (*movePage)(void *state, int from, int to);
	/* turned quarterTurns (1 to 3) quarters clockwise; may be NULL: pages are not turned */
	QLDocumentStatus (*rotatePage)(void *state, int page, int quarterTurns);

	const char *(*metadata)(void *state, QLDocumentField field);
	/* QLDocumentCanEditMetadata; value NULL removes the field */
	QLDocumentStatus (*setMetadata)(void *state, QLDocumentField field, const char *value);

	/* source, of any format, written to path in this one (QLDocumentCanWrite) */
	QLDocumentStatus (*write)(QLDocument *source, const char *path, const QLDocumentSaveOptions *options);

	/* the outline (may be NULL: the format has none); index already checked, the title the handler's */
	int (*outlineCount)(void *state);
	void (*outlineItem)(void *state, int index, QLDocumentOutlineItem *item);
};

/* the handlers (document.c lists them) */
extern const QLDocumentFormat QL_ComicZipFormat, QL_ComicTarFormat, QL_Comic7zFormat;

/* for a writer: the state of a source of its own format, NULL for another format */
void *QL_DocumentState(QLDocument *doc, const QLDocumentFormat *format);
/* the platform the document was opened or created with (may be NULL): for the archives it writes */
const SXPlatform *QL_DocumentPlatform(QLDocument *doc);
/*
 * For a writer: page drawn as a picture at pixelsPerPoint, its pixels
 * encoded by the platform (encodeImage), malloc'ed, *size bytes, *format
 * its format; NULL and *status when it cannot be
 * (QLDocumentErrorUnsupported: the platform encodes no pictures).
 */
unsigned char *QL_DocumentPagePicture(QLDocument *doc, int page, double pixelsPerPoint, size_t *size,
				      const char **format, QLDocumentStatus *status);
/* for a writer: the picture a page of any document is, when it is one */
int QL_DocumentPageImage(QLDocument *doc, int page, QL_PageImage *image);
/* the status of an archive operation as a document's */
QLDocumentStatus QL_DocStatusOfArchive(QLArchiveStatus status);

#endif
