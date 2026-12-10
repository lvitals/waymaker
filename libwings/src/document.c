/*
 * document.c -- the document engine: the formats, telling them, and the checks around every handler
 *
 * Everything public in WDocument.h goes through here. A call is checked
 * (the document, the page number, the field, the format's capabilities)
 * before its handler sees it, so handlers only deal with valid requests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documentP.h"
#include "rasterdeviceP.h"

#include "quillbaseP.h"

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* the formats, in the order they are listed (and probed: the order breaks no tie, the match does) */
static const WMDocumentFormat *const formats[] = { &W_ComicZipFormat, &W_ComicTarFormat, &W_Comic7zFormat };
#define FORMAT_COUNT ((int)(sizeof(formats) / sizeof(formats[0])))

/* the resolution of print: pages saved as pictures keep their detail on paper */
#define PRINT_PIXELS_PER_INCH 300.0
/* a length that comes out a hair over a whole number of pixels through rounding is that number */
#define PIXEL_ROUNDING_TOLERANCE 1e-6

/* the edits kept to be undone: the oldest are let go past this many (their pages freed) */
#define UNDO_LIMIT 100
#define QUARTER_TURNS 4

typedef enum {
	EditInsert,		/* a page put at page */
	EditRemove,		/* the page at page taken out */
	EditMove,		/* the page at page moved to to */
	EditRotate,		/* the page at page turned turns quarters clockwise; every page when page is -1 */
	EditMetadata		/* field set; value: the value it does not have now (swapped by undo and redo) */
} EditKind;

typedef struct {
	EditKind kind;
	int page, to, turns;
	void *taken;		/* the page out of the document (removed, or its insert undone): the handler's */
	WMDocumentField field;
	char *value;
} Edit;

struct WMDocument {
	const WMDocumentFormat *format;
	void *state;
	char *path;
	const SXPlatform *platform;
	Edit *edits;
	int editCount, editCapacity;
	int done;		/* edits[0] to edits[done - 1] are applied; the others undone, to redo */
	int savedAt;		/* done when last saved (or opened); -1: that state cannot come back */
};

static void setStatus(WMDocumentStatus *status, WMDocumentStatus value)
{
	if (status)
		*status = value;
}

const char *WMDocumentStatusString(WMDocumentStatus status)
{
	switch (status) {
	case WMDocumentOK:
		return N_("No error");
	case WMDocumentErrorOpen:
		return N_("The file cannot be opened");
	case WMDocumentErrorFormat:
		return N_("The file is not a document of a known format");
	case WMDocumentErrorCorrupt:
		return N_("The document is damaged");
	case WMDocumentErrorUnsupported:
		return N_("The document uses something that cannot be read yet");
	case WMDocumentErrorNotAllowed:
		return N_("This format cannot do that");
	case WMDocumentErrorInvalid:
		return N_("Invalid argument");
	case WMDocumentErrorNoMemory:
		return N_("Not enough memory");
	case WMDocumentErrorWrite:
		return N_("The document cannot be written");
	}
	return N_("Unknown error");
}

WMDocumentStatus W_DocStatusOfArchive(WMArchiveStatus status)
{
	switch (status) {
	case WMArchiveOK:
		return WMDocumentOK;
	case WMArchiveErrorOpen:
		return WMDocumentErrorOpen;
	case WMArchiveErrorFormat:
		return WMDocumentErrorFormat;
	case WMArchiveErrorCorrupt:
		return WMDocumentErrorCorrupt;
	case WMArchiveErrorUnsupported:
	case WMArchiveErrorTooLarge:
		return WMDocumentErrorUnsupported;
	case WMArchiveErrorNoMemory:
		return WMDocumentErrorNoMemory;
	case WMArchiveErrorWrite:
		return WMDocumentErrorWrite;
	case WMArchiveErrorInvalid:
		return WMDocumentErrorInvalid;
	}
	return WMDocumentErrorCorrupt;
}

const char *WMDocumentFieldLabel(WMDocumentField field)
{
	switch (field) {
	case WMDocumentTitle:
		return N_("Title");
	case WMDocumentAuthor:
		return N_("Author");
	case WMDocumentSubject:
		return N_("Subject");
	case WMDocumentKeywords:
		return N_("Keywords");
	case WMDocumentPublisher:
		return N_("Publisher");
	case WMDocumentLanguage:
		return N_("Language");
	case WMDocumentDate:
		return N_("Date");
	case WMDocumentCreator:
		return N_("Created with");
	case WMDocumentFieldCount:
		break;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Formats                                                            */
/* ------------------------------------------------------------------ */

int WMDocumentFormatCount(void)
{
	return FORMAT_COUNT;
}

const WMDocumentFormat *WMDocumentFormatAt(int index)
{
	return index >= 0 && index < FORMAT_COUNT ? formats[index] : NULL;
}

const WMDocumentFormat *WMFindDocumentFormat(const char *name)
{
	int i;

	for (i = 0; name && i < FORMAT_COUNT; i++)
		if (strcasecmp(formats[i]->name, name) == 0)
			return formats[i];
	return NULL;
}

/* the extension of a file name, after its last dot (NULL when it has none) */
static const char *extensionOf(const char *fileName)
{
	const char *slash = strrchr(fileName, '/'), *base = slash ? slash + 1 : fileName;
	const char *dot = strrchr(base, '.');

	return dot && dot != base ? dot + 1 : NULL;
}

static int formatHasExtension(const WMDocumentFormat *format, const char *extension)
{
	int i;

	for (i = 0; extension && format->extensions[i]; i++)
		if (strcasecmp(format->extensions[i], extension) == 0)
			return 1;
	return 0;
}

const WMDocumentFormat *WMDocumentFormatForFileName(const char *fileName)
{
	const char *extension = fileName ? extensionOf(fileName) : NULL;
	int i;

	for (i = 0; extension && i < FORMAT_COUNT; i++)
		if (formatHasExtension(formats[i], extension))
			return formats[i];
	return NULL;
}

const WMDocumentFormat *WMDocumentFormatForMimeType(const char *mimeType)
{
	int i;

	for (i = 0; mimeType && i < FORMAT_COUNT; i++)
		if (strcasecmp(formats[i]->mimeType, mimeType) == 0)
			return formats[i];
	return NULL;
}

const char *WMDocumentFormatName(const WMDocumentFormat *format)
{
	return format->name;
}

const char *WMDocumentFormatDescription(const WMDocumentFormat *format)
{
	return format->description;
}

const char *WMDocumentFormatMimeType(const WMDocumentFormat *format)
{
	return format->mimeType;
}

const char *const *WMDocumentFormatExtensions(const WMDocumentFormat *format)
{
	return format->extensions;
}

unsigned WMDocumentFormatCapabilities(const WMDocumentFormat *format)
{
	return format->capabilities;
}

int WMDocumentFormatHasField(const WMDocumentFormat *format, WMDocumentField field)
{
	return (unsigned)field < WMDocumentFieldCount && (format->fields & W_DOC_FIELD_BIT(field)) != 0;
}

/* ------------------------------------------------------------------ */
/* Telling a file's format                                            */
/* ------------------------------------------------------------------ */

WMArchive *W_DocProbeArchive(W_DocProbe *probe)
{
	if (!probe->archiveTried) {
		probe->archiveTried = 1;
		probe->archive = WMOpenArchive(probe->path, probe->platform, NULL);
	}
	return probe->archive;
}

WMArchive *W_DocProbeTakeArchive(W_DocProbe *probe)
{
	WMArchive *archive = W_DocProbeArchive(probe);

	probe->archive = NULL;
	return archive;
}

int W_DocProbeHasExtension(const W_DocProbe *probe, const WMDocumentFormat *format)
{
	return formatHasExtension(format, extensionOf(probe->path));
}

/* the format whose probe is surest, its extension breaking a tie; NULL when none */
static const WMDocumentFormat *tellFormat(W_DocProbe *probe)
{
	const WMDocumentFormat *best = NULL;
	W_DocMatch bestMatch = W_DocNoMatch;
	int bestNamed = 0, i;

	for (i = 0; i < FORMAT_COUNT; i++) {
		W_DocMatch match = formats[i]->probe(probe);
		int named = W_DocProbeHasExtension(probe, formats[i]);

		if (match > bestMatch || (match == bestMatch && match != W_DocNoMatch && named && !bestNamed)) {
			best = formats[i];
			bestMatch = match;
			bestNamed = named;
		}
	}
	return best;
}

static WMDocumentStatus readHead(const char *path, W_DocProbe *probe, unsigned char *head)
{
	struct stat st;
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return WMDocumentErrorOpen;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return WMDocumentErrorOpen;
	}
	n = read(fd, head, W_DOC_PROBE_HEAD);
	close(fd);
	if (n < 0)
		return WMDocumentErrorOpen;
	probe->head = head;
	probe->headSize = (size_t)n;
	return WMDocumentOK;
}

static WMDocument *newDocument(const WMDocumentFormat *format, void *state, const char *path,
			       const SXPlatform *platform)
{
	WMDocument *doc = QL_Alloc(sizeof(WMDocument));

	doc->platform = platform;
	doc->format = format;
	doc->state = state;
	doc->path = path ? QL_Strdup(path) : NULL;
	return doc;
}

WMDocument *WMOpenDocument(const char *path, const SXPlatform *platform, WMDocumentStatus *status)
{
	unsigned char head[W_DOC_PROBE_HEAD];
	W_DocProbe probe;
	const WMDocumentFormat *format;
	WMDocumentStatus result;
	void *state = NULL;

	if (path == NULL) {
		setStatus(status, WMDocumentErrorInvalid);
		return NULL;
	}
	memset(&probe, 0, sizeof(probe));
	probe.path = path;
	probe.platform = platform;
	result = readHead(path, &probe, head);
	if (result != WMDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	format = tellFormat(&probe);
	result = format ? format->open(&probe, &state) : WMDocumentErrorFormat;
	WMCloseArchive(probe.archive);
	setStatus(status, result);
	return result == WMDocumentOK ? newDocument(format, state, path, platform) : NULL;
}

WMDocument *WMCreateDocument(const WMDocumentFormat *format, const SXPlatform *platform, WMDocumentStatus *status)
{
	void *state = NULL;
	WMDocumentStatus result;

	if (format == NULL) {
		setStatus(status, WMDocumentErrorInvalid);
		return NULL;
	}
	if (!(format->capabilities & WMDocumentCanWrite) || format->create == NULL) {
		setStatus(status, WMDocumentErrorNotAllowed);
		return NULL;
	}
	result = format->create(platform, &state);
	setStatus(status, result);
	return result == WMDocumentOK ? newDocument(format, state, NULL, platform) : NULL;
}

void WMCloseDocument(WMDocument *doc)
{
	if (doc == NULL)
		return;
	for (int i = 0; i < doc->editCount; i++) {
		if (doc->edits[i].taken)
			doc->format->freePage(doc->edits[i].taken);
		QL_Free(doc->edits[i].value);
	}
	QL_Free(doc->edits);
	doc->format->close(doc->state);
	QL_Free(doc->path);
	QL_Free(doc);
}

const WMDocumentFormat *WMGetDocumentFormat(WMDocument *doc)
{
	return doc->format;
}

const char *WMGetDocumentPath(WMDocument *doc)
{
	return doc->path;
}

int WMIsDocumentModified(WMDocument *doc)
{
	return doc->done != doc->savedAt;
}

void *W_DocumentState(WMDocument *doc, const WMDocumentFormat *format)
{
	return doc->format == format ? doc->state : NULL;
}

const SXPlatform *W_DocumentPlatform(WMDocument *doc)
{
	return doc->platform;
}

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

int WMDocumentPageCount(WMDocument *doc)
{
	return doc->format->pageCount(doc->state);
}

static int validPage(WMDocument *doc, int page)
{
	return page >= 0 && page < WMDocumentPageCount(doc);
}

WMDocumentStatus WMGetDocumentPageSize(WMDocument *doc, int page, WMDocumentSize *size)
{
	if (!validPage(doc, page))
		return WMDocumentErrorInvalid;
	return doc->format->pageSize(doc->state, page, size);
}

int W_DocumentPageImage(WMDocument *doc, int page, W_PageImage *image)
{
	return validPage(doc, page) && doc->format->pageImage && doc->format->pageImage(doc->state, page, image);
}

/* the pixels a length of points takes, at least one */
static unsigned pixelsFor(double points, double pixelsPerPoint)
{
	double pixels = ceil(points * pixelsPerPoint - PIXEL_ROUNDING_TOLERANCE);

	return pixels < 1 ? 1 : (unsigned)pixels;
}

WMDocumentStatus W_DocRenderPageTo(WMDocument *doc, int page, SXDevice *device)
{
	WMDocumentSize size;
	WMDocumentStatus result = WMGetDocumentPageSize(doc, page, &size);

	return result == WMDocumentOK ? doc->format->renderPage(doc->state, page, device) : result;
}

RImage *WMRenderDocumentPage(WMDocument *doc, int page, double pixelsPerPoint, WMDocumentStatus *status)
{
	WMDocumentSize size;
	WMDocumentStatus result = WMGetDocumentPageSize(doc, page, &size);
	W_RasterDevice raster;
	RImage *image;

	if (result == WMDocumentOK && !(pixelsPerPoint > 0))
		result = WMDocumentErrorInvalid;
	if (result != WMDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	image = RCreateImage(pixelsFor(size.width, pixelsPerPoint), pixelsFor(size.height, pixelsPerPoint), 0);
	if (image == NULL) {
		setStatus(status, WMDocumentErrorNoMemory);
		return NULL;
	}
	W_InitRasterDevice(&raster, image, pixelsPerPoint);
	result = doc->format->renderPage(doc->state, page, &raster.device);
	if (!W_FinishRasterDevice(&raster) && result == WMDocumentOK)
		result = WMDocumentErrorNoMemory;
	setStatus(status, result);
	if (result != WMDocumentOK) {
		RReleaseImage(image);
		return NULL;
	}
	return image;
}

unsigned char *W_DocumentPagePNG(WMDocument *doc, int page, double pixelsPerPoint, size_t *size,
				 WMDocumentStatus *status)
{
	RImage *drawn = WMRenderDocumentPage(doc, page, pixelsPerPoint, status);
	unsigned char *png;

	if (drawn == NULL)
		return NULL;
	png = RSavePNGToMemory(drawn, size);
	RReleaseImage(drawn);
	if (png == NULL)
		setStatus(status, WMDocumentErrorNoMemory);
	return png;
}

RImage *WMRenderDocumentPageToFit(WMDocument *doc, int page, int maxWidth, int maxHeight, WMDocumentStatus *status)
{
	WMDocumentSize size;
	WMDocumentStatus result = WMGetDocumentPageSize(doc, page, &size);

	if (result == WMDocumentOK && (maxWidth <= 0 || maxHeight <= 0 || size.width <= 0 || size.height <= 0))
		result = WMDocumentErrorInvalid;
	if (result != WMDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	return WMRenderDocumentPage(doc, page, fmin(maxWidth / size.width, maxHeight / size.height), status);
}

/* ------------------------------------------------------------------ */
/* The outline                                                        */
/* ------------------------------------------------------------------ */

int WMDocumentOutlineCount(WMDocument *doc)
{
	return doc->format->outlineCount ? doc->format->outlineCount(doc->state) : 0;
}

int WMGetDocumentOutlineItem(WMDocument *doc, int index, WMDocumentOutlineItem *item)
{
	if (index < 0 || index >= WMDocumentOutlineCount(doc))
		return 0;
	memset(item, 0, sizeof(*item));
	item->x = item->y = -1;
	doc->format->outlineItem(doc->state, index, item);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Editing                                                            */
/* ------------------------------------------------------------------ */

static WMDocumentStatus checkCapability(WMDocument *doc, unsigned capability)
{
	return doc->format->capabilities & capability ? WMDocumentOK : WMDocumentErrorNotAllowed;
}

/* ------------------------------------------------------------------ */
/* The history of edits                                               */
/* ------------------------------------------------------------------ */

static void freeEdit(WMDocument *doc, Edit *e)
{
	if (e->taken)
		doc->format->freePage(e->taken);
	QL_Free(e->value);
	memset(e, 0, sizeof(*e));
}

/* an edit just applied, kept to be undone: the ones undone before it cannot be redone any more */
static void record(WMDocument *doc, const Edit *edit)
{
	while (doc->editCount > doc->done)
		freeEdit(doc, &doc->edits[--doc->editCount]);
	if (doc->savedAt > doc->done)
		doc->savedAt = -1;	/* the saved state was among them */
	if (doc->editCount == UNDO_LIMIT) {
		/* the oldest let go: undoing cannot reach the state before it */
		freeEdit(doc, &doc->edits[0]);
		memmove(doc->edits, doc->edits + 1, sizeof(Edit) * (size_t)(doc->editCount - 1));
		doc->editCount--;
		doc->done--;
		doc->savedAt = doc->savedAt > 0 ? doc->savedAt - 1 : -1;
	}
	if (doc->editCount == doc->editCapacity) {
		doc->editCapacity = doc->editCapacity ? doc->editCapacity * 2 : 16;
		doc->edits = QL_Realloc(doc->edits, sizeof(Edit) * (size_t)doc->editCapacity);
	}
	doc->edits[doc->editCount++] = *edit;
	doc->done = doc->editCount;
}

/* the page at page out of the document, kept in *taken; WMDocumentErrorNoMemory when it cannot be */
static WMDocumentStatus takePage(WMDocument *doc, int page, void **taken)
{
	*taken = doc->format->takePage(doc->state, page);
	return *taken ? WMDocumentOK : WMDocumentErrorNoMemory;
}

static WMDocumentStatus putPage(WMDocument *doc, int at, void **taken)
{
	WMDocumentStatus result = doc->format->putPage(doc->state, at, *taken);

	if (result == WMDocumentOK)
		*taken = NULL;
	return result;
}

/* field set to *value, which becomes the value it had */
static WMDocumentStatus swapMetadata(WMDocument *doc, WMDocumentField field, char **value)
{
	const char *now = WMGetDocumentMetadata(doc, field);
	char *was = now ? QL_Strdup(now) : NULL;
	WMDocumentStatus result = doc->format->setMetadata(doc->state, field, *value);

	if (result != WMDocumentOK) {
		QL_Free(was);
		return result;
	}
	QL_Free(*value);
	*value = was;
	return WMDocumentOK;
}

/* the page turned, or every page (page -1) */
static WMDocumentStatus rotatePages(WMDocument *doc, int page, int turns)
{
	WMDocumentStatus result = WMDocumentOK;

	if (page >= 0)
		return doc->format->rotatePage(doc->state, page, turns);
	for (int i = 0; i < WMDocumentPageCount(doc) && result == WMDocumentOK; i++)
		result = doc->format->rotatePage(doc->state, i, turns);
	return result;
}

/* the edit applied again (forward) or taken back */
static WMDocumentStatus apply(WMDocument *doc, Edit *e, int forward)
{
	switch (e->kind) {
	case EditInsert:
		return forward ? putPage(doc, e->page, &e->taken) : takePage(doc, e->page, &e->taken);
	case EditRemove:
		return forward ? takePage(doc, e->page, &e->taken) : putPage(doc, e->page, &e->taken);
	case EditMove:
		return forward ? doc->format->movePage(doc->state, e->page, e->to)
			       : doc->format->movePage(doc->state, e->to, e->page);
	case EditRotate:
		return rotatePages(doc, e->page, forward ? e->turns : QUARTER_TURNS - e->turns);
	case EditMetadata:
		return swapMetadata(doc, e->field, &e->value);
	}
	return WMDocumentErrorInvalid;
}

int WMCanUndoDocument(WMDocument *doc)
{
	return doc->done > 0;
}

int WMCanRedoDocument(WMDocument *doc)
{
	return doc->done < doc->editCount;
}

static const char *editName(const Edit *e)
{
	switch (e->kind) {
	case EditInsert:
		return N_("Insert Page");
	case EditRemove:
		return N_("Remove Page");
	case EditMove:
		return N_("Move Page");
	case EditRotate:
		return e->page < 0 ? N_("Turn Pages") : N_("Turn Page");
	case EditMetadata:
		return N_("Change Properties");
	}
	return NULL;
}

const char *WMDocumentUndoName(WMDocument *doc)
{
	return WMCanUndoDocument(doc) ? editName(&doc->edits[doc->done - 1]) : NULL;
}

const char *WMDocumentRedoName(WMDocument *doc)
{
	return WMCanRedoDocument(doc) ? editName(&doc->edits[doc->done]) : NULL;
}

WMDocumentStatus WMUndoDocument(WMDocument *doc)
{
	WMDocumentStatus result;

	if (!WMCanUndoDocument(doc))
		return WMDocumentErrorInvalid;
	result = apply(doc, &doc->edits[doc->done - 1], 0);
	if (result == WMDocumentOK)
		doc->done--;
	return result;
}

WMDocumentStatus WMRedoDocument(WMDocument *doc)
{
	WMDocumentStatus result;

	if (!WMCanRedoDocument(doc))
		return WMDocumentErrorInvalid;
	result = apply(doc, &doc->edits[doc->done], 1);
	if (result == WMDocumentOK)
		doc->done++;
	return result;
}

/* an edit made and kept: applied, then recorded when it worked */
static WMDocumentStatus edit(WMDocument *doc, Edit *e)
{
	WMDocumentStatus result = apply(doc, e, 1);

	if (result == WMDocumentOK)
		record(doc, e);
	else
		freeEdit(doc, e);
	return result;
}

WMDocumentStatus WMInsertDocumentImage(WMDocument *doc, int at, const void *data, size_t size)
{
	W_PageImage image;
	double width, height, ratio;
	const SXPlatform *platform = doc->platform;
	WMDocumentStatus result = checkCapability(doc, WMDocumentCanEditPages);

	if (result != WMDocumentOK)
		return result;
	if (at < 0 || at > WMDocumentPageCount(doc) || data == NULL)
		return WMDocumentErrorInvalid;
	image.data = data;
	image.size = size;
	/* a picture the platform tells and measures (its drawing device decodes it) */
	if (platform == NULL || platform->imageFormat == NULL || platform->imageSize == NULL)
		return WMDocumentErrorUnsupported;
	image.format = platform->imageFormat(platform->data, data, size);
	if (image.format == NULL || !platform->imageSize(platform->data, data, size, &width, &height, &ratio))
		return WMDocumentErrorUnsupported;
	result = doc->format->insertImage(doc->state, at, &image);
	if (result == WMDocumentOK) {
		Edit e = { .kind = EditInsert, .page = at };

		record(doc, &e);
	}
	return result;
}

/* a whole regular file in memory (malloc'ed), NULL when it cannot be read */
static unsigned char *readFile(const char *path, size_t *size)
{
	struct stat st;
	unsigned char *data = NULL;
	int fd = open(path, O_RDONLY);
	size_t done = 0;

	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size < SIZE_MAX &&
	    (data = malloc((size_t)st.st_size + 1)) != NULL) {
		while (done < (size_t)st.st_size) {
			ssize_t n = read(fd, data + done, (size_t)st.st_size - done);

			if (n <= 0)
				break;
			done += (size_t)n;
		}
		if (done != (size_t)st.st_size) {
			free(data);
			data = NULL;
		}
	}
	close(fd);
	*size = done;
	return data;
}

WMDocumentStatus WMInsertDocumentImageFile(WMDocument *doc, int at, const char *path)
{
	size_t size;
	unsigned char *data = path ? readFile(path, &size) : NULL;
	WMDocumentStatus result;

	if (data == NULL)
		return WMDocumentErrorOpen;
	result = WMInsertDocumentImage(doc, at, data, size);
	free(data);
	return result;
}

WMDocumentStatus WMRemoveDocumentPage(WMDocument *doc, int page)
{
	WMDocumentStatus result = checkCapability(doc, WMDocumentCanEditPages);

	if (result != WMDocumentOK)
		return result;
	if (!validPage(doc, page))
		return WMDocumentErrorInvalid;
	return edit(doc, &(Edit){ .kind = EditRemove, .page = page });
}

WMDocumentStatus WMMoveDocumentPage(WMDocument *doc, int from, int to)
{
	WMDocumentStatus result = checkCapability(doc, WMDocumentCanEditPages);

	if (result != WMDocumentOK)
		return result;
	if (!validPage(doc, from) || !validPage(doc, to))
		return WMDocumentErrorInvalid;
	if (from == to)
		return WMDocumentOK;
	return edit(doc, &(Edit){ .kind = EditMove, .page = from, .to = to });
}

/* page turned, or every page (-1), as one edit */
static WMDocumentStatus rotate(WMDocument *doc, int page, int quarterTurns)
{
	WMDocumentStatus result = checkCapability(doc, WMDocumentCanEditPages);
	int turns = ((quarterTurns % QUARTER_TURNS) + QUARTER_TURNS) % QUARTER_TURNS;

	if (result != WMDocumentOK)
		return result;
	if (page >= 0 ? !validPage(doc, page) : WMDocumentPageCount(doc) == 0)
		return WMDocumentErrorInvalid;
	if (doc->format->rotatePage == NULL)
		return WMDocumentErrorNotAllowed;
	if (turns == 0)
		return WMDocumentOK;
	return edit(doc, &(Edit){ .kind = EditRotate, .page = page, .turns = turns });
}

WMDocumentStatus WMRotateDocumentPage(WMDocument *doc, int page, int quarterTurns)
{
	return page < 0 ? WMDocumentErrorInvalid : rotate(doc, page, quarterTurns);
}

WMDocumentStatus WMRotateDocument(WMDocument *doc, int quarterTurns)
{
	return rotate(doc, -1, quarterTurns);
}

const char *WMGetDocumentMetadata(WMDocument *doc, WMDocumentField field)
{
	if (!WMDocumentFormatHasField(doc->format, field) || doc->format->metadata == NULL)
		return NULL;
	return doc->format->metadata(doc->state, field);
}

WMDocumentStatus WMSetDocumentMetadata(WMDocument *doc, WMDocumentField field, const char *value)
{
	const char *old;
	WMDocumentStatus result = checkCapability(doc, WMDocumentCanEditMetadata);

	if (result != WMDocumentOK)
		return result;
	if ((unsigned)field >= WMDocumentFieldCount)
		return WMDocumentErrorInvalid;
	if (!WMDocumentFormatHasField(doc->format, field))
		return WMDocumentErrorNotAllowed;
	if (value && *value == 0)
		value = NULL;
	old = WMGetDocumentMetadata(doc, field);
	if ((old == NULL && value == NULL) || (old && value && strcmp(old, value) == 0))
		return WMDocumentOK;	/* nothing changes: the document stays as it was */
	return edit(doc, &(Edit){ .kind = EditMetadata, .field = field, .value = value ? QL_Strdup(value) : NULL });
}

/* ------------------------------------------------------------------ */
/* Saving                                                             */
/* ------------------------------------------------------------------ */

void WMDefaultDocumentSaveOptions(WMDocumentSaveOptions *options)
{
	options->compression = SXCompressDefault;
	options->rasterPixelsPerInch = PRINT_PIXELS_PER_INCH;
}

WMDocumentStatus WMSaveDocument(WMDocument *doc, const char *path, const WMDocumentFormat *format)
{
	WMDocumentSaveOptions options;

	WMDefaultDocumentSaveOptions(&options);
	return WMSaveDocumentWithOptions(doc, path, format, &options);
}

WMDocumentStatus WMSaveDocumentWithOptions(WMDocument *doc, const char *path, const WMDocumentFormat *format,
					   const WMDocumentSaveOptions *options)
{
	WMDocumentStatus result;

	if (format == NULL)
		format = doc->format;
	if (path == NULL || *path == 0 || options == NULL || !(options->rasterPixelsPerInch > 0))
		return WMDocumentErrorInvalid;
	if (!(format->capabilities & WMDocumentCanWrite) || format->write == NULL)
		return WMDocumentErrorNotAllowed;
	result = format->write(doc, path, options);
	if (result == WMDocumentOK && format == doc->format) {
		QL_Free(doc->path);
		doc->path = QL_Strdup(path);
		doc->savedAt = doc->done;
	}
	return result;
}
