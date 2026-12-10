/*
 * document.c -- the document engine: the formats, telling them, and the checks around every handler
 *
 * Everything public in Quill.h goes through here. A call is checked
 * (the document, the page number, the field, the format's capabilities)
 * before its handler sees it, so handlers only deal with valid requests.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documentP.h"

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
static const QLDocumentFormat *const formats[] = { &QL_ComicZipFormat, &QL_ComicTarFormat, &QL_Comic7zFormat };
#define FORMAT_COUNT ((int)(sizeof(formats) / sizeof(formats[0])))

/* the resolution of print: pages saved as pictures keep their detail on paper */
#define PRINT_PIXELS_PER_INCH 300.0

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
	QLDocumentField field;
	char *value;
} Edit;

struct QLDocument {
	const QLDocumentFormat *format;
	void *state;
	char *path;
	const SXPlatform *platform;
	Edit *edits;
	int editCount, editCapacity;
	int done;		/* edits[0] to edits[done - 1] are applied; the others undone, to redo */
	int savedAt;		/* done when last saved (or opened); -1: that state cannot come back */
};

static void setStatus(QLDocumentStatus *status, QLDocumentStatus value)
{
	if (status)
		*status = value;
}

const char *QLDocumentStatusString(QLDocumentStatus status)
{
	switch (status) {
	case QLDocumentOK:
		return N_("No error");
	case QLDocumentErrorOpen:
		return N_("The file cannot be opened");
	case QLDocumentErrorFormat:
		return N_("The file is not a document of a known format");
	case QLDocumentErrorCorrupt:
		return N_("The document is damaged");
	case QLDocumentErrorUnsupported:
		return N_("The document uses something that cannot be read yet");
	case QLDocumentErrorNotAllowed:
		return N_("This format cannot do that");
	case QLDocumentErrorInvalid:
		return N_("Invalid argument");
	case QLDocumentErrorNoMemory:
		return N_("Not enough memory");
	case QLDocumentErrorWrite:
		return N_("The document cannot be written");
	}
	return N_("Unknown error");
}

QLDocumentStatus QL_DocStatusOfArchive(QLArchiveStatus status)
{
	switch (status) {
	case QLArchiveOK:
		return QLDocumentOK;
	case QLArchiveErrorOpen:
		return QLDocumentErrorOpen;
	case QLArchiveErrorFormat:
		return QLDocumentErrorFormat;
	case QLArchiveErrorCorrupt:
		return QLDocumentErrorCorrupt;
	case QLArchiveErrorUnsupported:
	case QLArchiveErrorTooLarge:
		return QLDocumentErrorUnsupported;
	case QLArchiveErrorNoMemory:
		return QLDocumentErrorNoMemory;
	case QLArchiveErrorWrite:
		return QLDocumentErrorWrite;
	case QLArchiveErrorInvalid:
		return QLDocumentErrorInvalid;
	}
	return QLDocumentErrorCorrupt;
}

const char *QLDocumentFieldLabel(QLDocumentField field)
{
	switch (field) {
	case QLDocumentTitle:
		return N_("Title");
	case QLDocumentAuthor:
		return N_("Author");
	case QLDocumentSubject:
		return N_("Subject");
	case QLDocumentKeywords:
		return N_("Keywords");
	case QLDocumentPublisher:
		return N_("Publisher");
	case QLDocumentLanguage:
		return N_("Language");
	case QLDocumentDate:
		return N_("Date");
	case QLDocumentCreator:
		return N_("Created with");
	case QLDocumentFieldCount:
		break;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Formats                                                            */
/* ------------------------------------------------------------------ */

int QLDocumentFormatCount(void)
{
	return FORMAT_COUNT;
}

const QLDocumentFormat *QLDocumentFormatAt(int index)
{
	return index >= 0 && index < FORMAT_COUNT ? formats[index] : NULL;
}

const QLDocumentFormat *QLFindDocumentFormat(const char *name)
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

static int formatHasExtension(const QLDocumentFormat *format, const char *extension)
{
	int i;

	for (i = 0; extension && format->extensions[i]; i++)
		if (strcasecmp(format->extensions[i], extension) == 0)
			return 1;
	return 0;
}

const QLDocumentFormat *QLDocumentFormatForFileName(const char *fileName)
{
	const char *extension = fileName ? extensionOf(fileName) : NULL;
	int i;

	for (i = 0; extension && i < FORMAT_COUNT; i++)
		if (formatHasExtension(formats[i], extension))
			return formats[i];
	return NULL;
}

const QLDocumentFormat *QLDocumentFormatForMimeType(const char *mimeType)
{
	int i;

	for (i = 0; mimeType && i < FORMAT_COUNT; i++)
		if (strcasecmp(formats[i]->mimeType, mimeType) == 0)
			return formats[i];
	return NULL;
}

const char *QLDocumentFormatName(const QLDocumentFormat *format)
{
	return format->name;
}

const char *QLDocumentFormatDescription(const QLDocumentFormat *format)
{
	return format->description;
}

const char *QLDocumentFormatMimeType(const QLDocumentFormat *format)
{
	return format->mimeType;
}

const char *const *QLDocumentFormatExtensions(const QLDocumentFormat *format)
{
	return format->extensions;
}

unsigned QLDocumentFormatCapabilities(const QLDocumentFormat *format)
{
	return format->capabilities;
}

int QLDocumentFormatHasField(const QLDocumentFormat *format, QLDocumentField field)
{
	return (unsigned)field < QLDocumentFieldCount && (format->fields & QL_DOC_FIELD_BIT(field)) != 0;
}

/* ------------------------------------------------------------------ */
/* Telling a file's format                                            */
/* ------------------------------------------------------------------ */

QLArchive *QL_DocProbeArchive(QL_DocProbe *probe)
{
	if (!probe->archiveTried) {
		probe->archiveTried = 1;
		probe->archive = QLOpenArchive(probe->path, probe->platform, NULL);
	}
	return probe->archive;
}

QLArchive *QL_DocProbeTakeArchive(QL_DocProbe *probe)
{
	QLArchive *archive = QL_DocProbeArchive(probe);

	probe->archive = NULL;
	return archive;
}

int QL_DocProbeHasExtension(const QL_DocProbe *probe, const QLDocumentFormat *format)
{
	return formatHasExtension(format, extensionOf(probe->path));
}

/* the format whose probe is surest, its extension breaking a tie; NULL when none */
static const QLDocumentFormat *tellFormat(QL_DocProbe *probe)
{
	const QLDocumentFormat *best = NULL;
	QL_DocMatch bestMatch = QL_DocNoMatch;
	int bestNamed = 0, i;

	for (i = 0; i < FORMAT_COUNT; i++) {
		QL_DocMatch match = formats[i]->probe(probe);
		int named = QL_DocProbeHasExtension(probe, formats[i]);

		if (match > bestMatch || (match == bestMatch && match != QL_DocNoMatch && named && !bestNamed)) {
			best = formats[i];
			bestMatch = match;
			bestNamed = named;
		}
	}
	return best;
}

static QLDocumentStatus readHead(const char *path, QL_DocProbe *probe, unsigned char *head)
{
	struct stat st;
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return QLDocumentErrorOpen;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return QLDocumentErrorOpen;
	}
	n = read(fd, head, QL_DOC_PROBE_HEAD);
	close(fd);
	if (n < 0)
		return QLDocumentErrorOpen;
	probe->head = head;
	probe->headSize = (size_t)n;
	return QLDocumentOK;
}

static QLDocument *newDocument(const QLDocumentFormat *format, void *state, const char *path,
			       const SXPlatform *platform)
{
	QLDocument *doc = QL_Alloc(sizeof(QLDocument));

	doc->platform = platform;
	doc->format = format;
	doc->state = state;
	doc->path = path ? QL_Strdup(path) : NULL;
	return doc;
}

QLDocument *QLOpenDocument(const char *path, const SXPlatform *platform, QLDocumentStatus *status)
{
	unsigned char head[QL_DOC_PROBE_HEAD];
	QL_DocProbe probe;
	const QLDocumentFormat *format;
	QLDocumentStatus result;
	void *state = NULL;

	if (path == NULL) {
		setStatus(status, QLDocumentErrorInvalid);
		return NULL;
	}
	memset(&probe, 0, sizeof(probe));
	probe.path = path;
	probe.platform = platform;
	result = readHead(path, &probe, head);
	if (result != QLDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	format = tellFormat(&probe);
	result = format ? format->open(&probe, &state) : QLDocumentErrorFormat;
	QLCloseArchive(probe.archive);
	setStatus(status, result);
	return result == QLDocumentOK ? newDocument(format, state, path, platform) : NULL;
}

QLDocument *QLCreateDocument(const QLDocumentFormat *format, const SXPlatform *platform, QLDocumentStatus *status)
{
	void *state = NULL;
	QLDocumentStatus result;

	if (format == NULL) {
		setStatus(status, QLDocumentErrorInvalid);
		return NULL;
	}
	if (!(format->capabilities & QLDocumentCanWrite) || format->create == NULL) {
		setStatus(status, QLDocumentErrorNotAllowed);
		return NULL;
	}
	result = format->create(platform, &state);
	setStatus(status, result);
	return result == QLDocumentOK ? newDocument(format, state, NULL, platform) : NULL;
}

void QLCloseDocument(QLDocument *doc)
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

const QLDocumentFormat *QLGetDocumentFormat(QLDocument *doc)
{
	return doc->format;
}

const char *QLGetDocumentPath(QLDocument *doc)
{
	return doc->path;
}

int QLIsDocumentModified(QLDocument *doc)
{
	return doc->done != doc->savedAt;
}

void *QL_DocumentState(QLDocument *doc, const QLDocumentFormat *format)
{
	return doc->format == format ? doc->state : NULL;
}

const SXPlatform *QL_DocumentPlatform(QLDocument *doc)
{
	return doc->platform;
}

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

int QLDocumentPageCount(QLDocument *doc)
{
	return doc->format->pageCount(doc->state);
}

static int validPage(QLDocument *doc, int page)
{
	return page >= 0 && page < QLDocumentPageCount(doc);
}

QLDocumentStatus QLGetDocumentPageSize(QLDocument *doc, int page, QLDocumentSize *size)
{
	if (!validPage(doc, page))
		return QLDocumentErrorInvalid;
	return doc->format->pageSize(doc->state, page, size);
}

int QL_DocumentPageImage(QLDocument *doc, int page, QL_PageImage *image)
{
	return validPage(doc, page) && doc->format->pageImage && doc->format->pageImage(doc->state, page, image);
}

QLDocumentStatus QLDrawDocumentPage(QLDocument *doc, int page, SXDevice *device)
{
	QLDocumentSize size;
	QLDocumentStatus result = device ? QLGetDocumentPageSize(doc, page, &size) : QLDocumentErrorInvalid;

	return result == QLDocumentOK ? doc->format->renderPage(doc->state, page, device) : result;
}

unsigned char *QLRenderDocumentPage(QLDocument *doc, int page, double pixelsPerPoint, int *width, int *height,
				    QLDocumentStatus *status)
{
	QLDocumentSize size;
	QLDocumentStatus result = QLGetDocumentPageSize(doc, page, &size);
	unsigned char *rgba = NULL;
	SXDevice *device = NULL;
	int w, h;

	if (result == QLDocumentOK && !SXRasterSize(size.width, size.height, pixelsPerPoint, &w, &h))
		result = QLDocumentErrorInvalid;
	if (result == QLDocumentOK) {
		rgba = malloc((size_t)w * (size_t)h * 4);
		device = rgba ? SXNewRasterDevice(rgba, w, h, pixelsPerPoint, doc->platform) : NULL;
		if (device == NULL)
			result = QLDocumentErrorNoMemory;
	}
	if (result == QLDocumentOK) {
		result = QLDrawDocumentPage(doc, page, device);
		if (!SXFinishRasterDevice(device) && result == QLDocumentOK)
			result = QLDocumentErrorNoMemory;
	} else if (device) {
		SXFinishRasterDevice(device);
	}
	setStatus(status, result);
	if (result != QLDocumentOK) {
		free(rgba);
		return NULL;
	}
	*width = w;
	*height = h;
	return rgba;
}

unsigned char *QLRenderDocumentPageToFit(QLDocument *doc, int page, int maxWidth, int maxHeight, int *width,
					 int *height, QLDocumentStatus *status)
{
	QLDocumentSize size;
	QLDocumentStatus result = QLGetDocumentPageSize(doc, page, &size);

	if (result == QLDocumentOK && (maxWidth <= 0 || maxHeight <= 0 || size.width <= 0 || size.height <= 0))
		result = QLDocumentErrorInvalid;
	if (result != QLDocumentOK) {
		setStatus(status, result);
		return NULL;
	}
	return QLRenderDocumentPage(doc, page, fmin(maxWidth / size.width, maxHeight / size.height), width, height,
				    status);
}

unsigned char *QL_DocumentPagePicture(QLDocument *doc, int page, double pixelsPerPoint, size_t *size,
				      const char **format, QLDocumentStatus *status)
{
	const SXPlatform *platform = doc->platform;
	QLDocumentStatus result = QLDocumentOK;
	unsigned char *rgba, *picture;
	int width, height;

	if (platform == NULL || platform->encodeImage == NULL || platform->imageFormat == NULL) {
		setStatus(status, QLDocumentErrorUnsupported);
		return NULL;
	}
	rgba = QLRenderDocumentPage(doc, page, pixelsPerPoint, &width, &height, &result);
	if (rgba == NULL) {
		setStatus(status, result);
		return NULL;
	}
	picture = platform->encodeImage(platform->data, rgba, width, height, size);
	free(rgba);
	if (picture == NULL)
		result = QLDocumentErrorNoMemory;
	else if ((*format = platform->imageFormat(platform->data, picture, *size)) == NULL) {
		free(picture);
		picture = NULL;
		result = QLDocumentErrorUnsupported;
	}
	setStatus(status, result);
	return picture;
}

/* ------------------------------------------------------------------ */
/* Text and links: the devices of Sextant                             */
/* ------------------------------------------------------------------ */

SXText *QLGetDocumentPageText(QLDocument *doc, int page, QLDocumentStatus *status)
{
	SXDevice *device = SXNewTextDevice();
	QLDocumentStatus result;
	SXText *text;

	if (device == NULL) {
		setStatus(status, QLDocumentErrorNoMemory);
		return NULL;
	}
	result = QLDrawDocumentPage(doc, page, device);
	text = SXFinishTextDevice(device);
	if (result == QLDocumentOK && text == NULL)
		result = QLDocumentErrorNoMemory;
	if (result != QLDocumentOK) {
		SXFreeText(text);
		text = NULL;
	}
	setStatus(status, result);
	return text;
}

SXLinks *QLGetDocumentPageLinks(QLDocument *doc, int page, QLDocumentStatus *status)
{
	SXDevice *device = SXNewLinkDevice();
	QLDocumentStatus result;
	SXLinks *links;

	if (device == NULL) {
		setStatus(status, QLDocumentErrorNoMemory);
		return NULL;
	}
	result = QLDrawDocumentPage(doc, page, device);
	links = SXFinishLinkDevice(device);
	if (result == QLDocumentOK && links == NULL)
		result = QLDocumentErrorNoMemory;
	if (result != QLDocumentOK) {
		SXFreeLinks(links);
		links = NULL;
	}
	setStatus(status, result);
	return links;
}

/* ------------------------------------------------------------------ */
/* The outline                                                        */
/* ------------------------------------------------------------------ */

int QLDocumentOutlineCount(QLDocument *doc)
{
	return doc->format->outlineCount ? doc->format->outlineCount(doc->state) : 0;
}

int QLGetDocumentOutlineItem(QLDocument *doc, int index, QLDocumentOutlineItem *item)
{
	if (index < 0 || index >= QLDocumentOutlineCount(doc))
		return 0;
	memset(item, 0, sizeof(*item));
	item->x = item->y = -1;
	doc->format->outlineItem(doc->state, index, item);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Editing                                                            */
/* ------------------------------------------------------------------ */

static QLDocumentStatus checkCapability(QLDocument *doc, unsigned capability)
{
	return doc->format->capabilities & capability ? QLDocumentOK : QLDocumentErrorNotAllowed;
}

/* ------------------------------------------------------------------ */
/* The history of edits                                               */
/* ------------------------------------------------------------------ */

static void freeEdit(QLDocument *doc, Edit *e)
{
	if (e->taken)
		doc->format->freePage(e->taken);
	QL_Free(e->value);
	memset(e, 0, sizeof(*e));
}

/* an edit just applied, kept to be undone: the ones undone before it cannot be redone any more */
static void record(QLDocument *doc, const Edit *edit)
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

/* the page at page out of the document, kept in *taken; QLDocumentErrorNoMemory when it cannot be */
static QLDocumentStatus takePage(QLDocument *doc, int page, void **taken)
{
	*taken = doc->format->takePage(doc->state, page);
	return *taken ? QLDocumentOK : QLDocumentErrorNoMemory;
}

static QLDocumentStatus putPage(QLDocument *doc, int at, void **taken)
{
	QLDocumentStatus result = doc->format->putPage(doc->state, at, *taken);

	if (result == QLDocumentOK)
		*taken = NULL;
	return result;
}

/* field set to *value, which becomes the value it had */
static QLDocumentStatus swapMetadata(QLDocument *doc, QLDocumentField field, char **value)
{
	const char *now = QLGetDocumentMetadata(doc, field);
	char *was = now ? QL_Strdup(now) : NULL;
	QLDocumentStatus result = doc->format->setMetadata(doc->state, field, *value);

	if (result != QLDocumentOK) {
		QL_Free(was);
		return result;
	}
	QL_Free(*value);
	*value = was;
	return QLDocumentOK;
}

/* the page turned, or every page (page -1) */
static QLDocumentStatus rotatePages(QLDocument *doc, int page, int turns)
{
	QLDocumentStatus result = QLDocumentOK;

	if (page >= 0)
		return doc->format->rotatePage(doc->state, page, turns);
	for (int i = 0; i < QLDocumentPageCount(doc) && result == QLDocumentOK; i++)
		result = doc->format->rotatePage(doc->state, i, turns);
	return result;
}

/* the edit applied again (forward) or taken back */
static QLDocumentStatus apply(QLDocument *doc, Edit *e, int forward)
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
	return QLDocumentErrorInvalid;
}

int QLCanUndoDocument(QLDocument *doc)
{
	return doc->done > 0;
}

int QLCanRedoDocument(QLDocument *doc)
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

const char *QLDocumentUndoName(QLDocument *doc)
{
	return QLCanUndoDocument(doc) ? editName(&doc->edits[doc->done - 1]) : NULL;
}

const char *QLDocumentRedoName(QLDocument *doc)
{
	return QLCanRedoDocument(doc) ? editName(&doc->edits[doc->done]) : NULL;
}

QLDocumentStatus QLUndoDocument(QLDocument *doc)
{
	QLDocumentStatus result;

	if (!QLCanUndoDocument(doc))
		return QLDocumentErrorInvalid;
	result = apply(doc, &doc->edits[doc->done - 1], 0);
	if (result == QLDocumentOK)
		doc->done--;
	return result;
}

QLDocumentStatus QLRedoDocument(QLDocument *doc)
{
	QLDocumentStatus result;

	if (!QLCanRedoDocument(doc))
		return QLDocumentErrorInvalid;
	result = apply(doc, &doc->edits[doc->done], 1);
	if (result == QLDocumentOK)
		doc->done++;
	return result;
}

/* an edit made and kept: applied, then recorded when it worked */
static QLDocumentStatus edit(QLDocument *doc, Edit *e)
{
	QLDocumentStatus result = apply(doc, e, 1);

	if (result == QLDocumentOK)
		record(doc, e);
	else
		freeEdit(doc, e);
	return result;
}

QLDocumentStatus QLInsertDocumentImage(QLDocument *doc, int at, const void *data, size_t size)
{
	QL_PageImage image;
	double width, height, ratio;
	const SXPlatform *platform = doc->platform;
	QLDocumentStatus result = checkCapability(doc, QLDocumentCanEditPages);

	if (result != QLDocumentOK)
		return result;
	if (at < 0 || at > QLDocumentPageCount(doc) || data == NULL)
		return QLDocumentErrorInvalid;
	image.data = data;
	image.size = size;
	/* a picture the platform tells and measures (its drawing device decodes it) */
	if (platform == NULL || platform->imageFormat == NULL || platform->imageSize == NULL)
		return QLDocumentErrorUnsupported;
	image.format = platform->imageFormat(platform->data, data, size);
	if (image.format == NULL || !platform->imageSize(platform->data, data, size, &width, &height, &ratio))
		return QLDocumentErrorUnsupported;
	result = doc->format->insertImage(doc->state, at, &image);
	if (result == QLDocumentOK) {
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

QLDocumentStatus QLInsertDocumentImageFile(QLDocument *doc, int at, const char *path)
{
	size_t size;
	unsigned char *data = path ? readFile(path, &size) : NULL;
	QLDocumentStatus result;

	if (data == NULL)
		return QLDocumentErrorOpen;
	result = QLInsertDocumentImage(doc, at, data, size);
	free(data);
	return result;
}

QLDocumentStatus QLRemoveDocumentPage(QLDocument *doc, int page)
{
	QLDocumentStatus result = checkCapability(doc, QLDocumentCanEditPages);

	if (result != QLDocumentOK)
		return result;
	if (!validPage(doc, page))
		return QLDocumentErrorInvalid;
	return edit(doc, &(Edit){ .kind = EditRemove, .page = page });
}

QLDocumentStatus QLMoveDocumentPage(QLDocument *doc, int from, int to)
{
	QLDocumentStatus result = checkCapability(doc, QLDocumentCanEditPages);

	if (result != QLDocumentOK)
		return result;
	if (!validPage(doc, from) || !validPage(doc, to))
		return QLDocumentErrorInvalid;
	if (from == to)
		return QLDocumentOK;
	return edit(doc, &(Edit){ .kind = EditMove, .page = from, .to = to });
}

/* page turned, or every page (-1), as one edit */
static QLDocumentStatus rotate(QLDocument *doc, int page, int quarterTurns)
{
	QLDocumentStatus result = checkCapability(doc, QLDocumentCanEditPages);
	int turns = ((quarterTurns % QUARTER_TURNS) + QUARTER_TURNS) % QUARTER_TURNS;

	if (result != QLDocumentOK)
		return result;
	if (page >= 0 ? !validPage(doc, page) : QLDocumentPageCount(doc) == 0)
		return QLDocumentErrorInvalid;
	if (doc->format->rotatePage == NULL)
		return QLDocumentErrorNotAllowed;
	if (turns == 0)
		return QLDocumentOK;
	return edit(doc, &(Edit){ .kind = EditRotate, .page = page, .turns = turns });
}

QLDocumentStatus QLRotateDocumentPage(QLDocument *doc, int page, int quarterTurns)
{
	return page < 0 ? QLDocumentErrorInvalid : rotate(doc, page, quarterTurns);
}

QLDocumentStatus QLRotateDocument(QLDocument *doc, int quarterTurns)
{
	return rotate(doc, -1, quarterTurns);
}

const char *QLGetDocumentMetadata(QLDocument *doc, QLDocumentField field)
{
	if (!QLDocumentFormatHasField(doc->format, field) || doc->format->metadata == NULL)
		return NULL;
	return doc->format->metadata(doc->state, field);
}

QLDocumentStatus QLSetDocumentMetadata(QLDocument *doc, QLDocumentField field, const char *value)
{
	const char *old;
	QLDocumentStatus result = checkCapability(doc, QLDocumentCanEditMetadata);

	if (result != QLDocumentOK)
		return result;
	if ((unsigned)field >= QLDocumentFieldCount)
		return QLDocumentErrorInvalid;
	if (!QLDocumentFormatHasField(doc->format, field))
		return QLDocumentErrorNotAllowed;
	if (value && *value == 0)
		value = NULL;
	old = QLGetDocumentMetadata(doc, field);
	if ((old == NULL && value == NULL) || (old && value && strcmp(old, value) == 0))
		return QLDocumentOK;	/* nothing changes: the document stays as it was */
	return edit(doc, &(Edit){ .kind = EditMetadata, .field = field, .value = value ? QL_Strdup(value) : NULL });
}

/* ------------------------------------------------------------------ */
/* Saving                                                             */
/* ------------------------------------------------------------------ */

void QLDefaultDocumentSaveOptions(QLDocumentSaveOptions *options)
{
	options->compression = SXCompressDefault;
	options->rasterPixelsPerInch = PRINT_PIXELS_PER_INCH;
}

QLDocumentStatus QLSaveDocument(QLDocument *doc, const char *path, const QLDocumentFormat *format)
{
	QLDocumentSaveOptions options;

	QLDefaultDocumentSaveOptions(&options);
	return QLSaveDocumentWithOptions(doc, path, format, &options);
}

QLDocumentStatus QLSaveDocumentWithOptions(QLDocument *doc, const char *path, const QLDocumentFormat *format,
					   const QLDocumentSaveOptions *options)
{
	QLDocumentStatus result;

	if (format == NULL)
		format = doc->format;
	if (path == NULL || *path == 0 || options == NULL || !(options->rasterPixelsPerInch > 0))
		return QLDocumentErrorInvalid;
	if (!(format->capabilities & QLDocumentCanWrite) || format->write == NULL)
		return QLDocumentErrorNotAllowed;
	result = format->write(doc, path, options);
	if (result == QLDocumentOK && format == doc->format) {
		QL_Free(doc->path);
		doc->path = QL_Strdup(path);
		doc->savedAt = doc->done;
	}
	return result;
}
