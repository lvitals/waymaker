/*
 * doccomic.c -- comic books: an archive of pictures, one per page (CBZ, CBT, CB7)
 *
 * The pages are the entries that are pictures (told by their content, not
 * their names), in the natural order of their names ("page2" before
 * "page10"), as comic readers sort them. ComicInfo.xml, when there is
 * one, holds the metadata (the ComicInfo 2.0 schema of the Anansi
 * project, which comic readers and taggers share); its <Pages> list
 * describes pages by their position, so it is renumbered when the pages
 * are edited. Every other entry is kept as it is when the book is saved.
 *
 * The pictures are the platform's (SXPlatform.h): their formats and sizes
 * told by it, a page turned turned by it; the drawing device decodes them.
 * Without them no archive is a book.
 *
 * One implementation for every archive format: a format is a handler
 * bound to its WMArchiveFormat (the handlers at the end). Converting
 * between them keeps the entries' names and ComicInfo (comicFamily). CBR
 * joins when the archive layer reads RAR.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documentP.h"
#include <Sextant/SXDOM.h>

#include "quillbaseP.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the bytes of an entry read to tell whether it is a picture (an SVG's root may follow a prologue) */
#define IMAGE_SNIFF_SIZE 1024
/* a picture page measures one CSS pixel per pixel */
#define POINTS_PER_PIXEL (WMDocumentPointsPerInch / WMDocumentCSSPixelsPerInch)
#define FIRST_PAGE_CAPACITY 32
#define QUARTER_TURNS 4
/* a picture without a natural size: the default object size of CSS (CSS Images 3, 5.2), its ratio kept */
#define DEFAULT_PICTURE_WIDTH 300
#define DEFAULT_PICTURE_HEIGHT 150
#define DECIMAL_BASE 10

/* ComicInfo.xml (ComicInfo 2.0, https://anansi-project.github.io/docs/comicinfo/schemas/v2.0) */
#define COMICINFO_NAME "ComicInfo.xml"
#define COMICINFO_ROOT "ComicInfo"
#define COMICINFO_DECLARATION "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
#define XSI_NAMESPACE "http://www.w3.org/2001/XMLSchema-instance"
#define XSD_NAMESPACE "http://www.w3.org/2001/XMLSchema"
#define XMLNS_NAMESPACE "http://www.w3.org/2000/xmlns/"
#define COMICINFO_INDENT 2		/* spaces a level, as the file is written */
#define COMICINFO_PAGES "Pages"
#define COMICINFO_PAGE "Page"
#define COMICINFO_PAGE_IMAGE "Image"
#define COMICINFO_PAGE_BOOKMARK "Bookmark"	/* the title of a page that begins a part: the book's outline */
#define COMICINFO_PAGE_COUNT "PageCount"
#define COMICINFO_YEAR "Year"
#define COMICINFO_MONTH "Month"
#define COMICINFO_DAY "Day"

/* the elements of ComicInfo in the order of the schema's sequence: new ones go to their place */
static const char *const comicInfoOrder[] = {
	"Title", "Series", "Number", "Count", "Volume", "AlternateSeries", "AlternateNumber", "AlternateCount",
	"Summary", "Notes", "Year", "Month", "Day", "Writer", "Penciller", "Inker", "Colorist", "Letterer",
	"CoverArtist", "Editor", "Translator", "Publisher", "Imprint", "Genre", "Tags", "Web", "PageCount",
	"LanguageISO", "Format", "BlackAndWhite", "Manga", "Characters", "Teams", "Locations", "ScanInformation",
	"StoryArc", "StoryArcNumber", "SeriesGroup", "AgeRating", "Pages", "CommunityRating",
	"MainCharacterOrTeam", "Review", "GTIN", NULL
};

/* the fields kept in one element each (the date takes three: Year, Month, Day) */
static const struct {
	WMDocumentField field;
	const char *element;
} comicInfoFields[] = {
	{ WMDocumentTitle, "Title" },
	{ WMDocumentAuthor, "Writer" },
	{ WMDocumentSubject, "Summary" },
	{ WMDocumentKeywords, "Tags" },
	{ WMDocumentPublisher, "Publisher" },
	{ WMDocumentLanguage, "LanguageISO" },
};
#define COMICINFO_FIELD_COUNT (sizeof(comicInfoFields) / sizeof(comicInfoFields[0]))

/* picture formats whose bytes are compressed already: stored in the archive as they are */
static const char *const compressedImageFormats[] = { "PNG", "JPEG", "JXL", "WEBP", "GIF", "AVIF", "HEIC", NULL };

typedef struct {
	char *name;		/* its entry's name; NULL for a page added since (named when saved) */
	int entry;		/* its entry in the archive, -1 for a page added since */
	unsigned char *bytes;	/* the picture's bytes, once read (or given) */
	size_t size;
	const char *format;	/* RGetImageDataFormat's name */
	int width, height;	/* pixels, 0 until known */
	SXNode *info;			/* its <Page> of ComicInfo, taken out of <Pages>, or NULL */
	time_t modified;
	int rotation;		/* quarter turns clockwise, 0 to 3: drawn so, and so saved */
	/* the picture turned, encoded again (made when it is saved, or given out as the page's picture) */
	unsigned char *turned;
	size_t turnedSize;
	const char *turnedFormat;
} ComicPage;

typedef struct {
	const SXPlatform *platform;	/* the document's: the formats, sizes and turns of the pictures */
	WMArchive *archive;	/* the file it was opened from, NULL for a new book */
	ComicPage *pages;
	int count, capacity;
	int *others;		/* the entries kept that are neither pages nor ComicInfo.xml */
	int otherCount;
	SXNode *info;			/* ComicInfo.xml read (an XML document), NULL when there is none or it is not well-formed */
	char *values[WMDocumentFieldCount];	/* what WMGetDocumentMetadata gave last */
} Comic;

/* ------------------------------------------------------------------ */
/* Names                                                              */
/* ------------------------------------------------------------------ */

static const char *baseName(const char *name)
{
	const char *slash = strrchr(name, '/');

	return slash ? slash + 1 : name;
}

/* the natural order: runs of digits compared as numbers, letters with case ignored */
static int naturalCompare(const char *a, const char *b)
{
	while (*a && *b) {
		if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
			const char *ea, *eb;
			size_t la, lb;
			int c;

			while (*a == '0' && isdigit((unsigned char)a[1]))
				a++;
			while (*b == '0' && isdigit((unsigned char)b[1]))
				b++;
			for (ea = a; isdigit((unsigned char)*ea); ea++)
				;
			for (eb = b; isdigit((unsigned char)*eb); eb++)
				;
			la = (size_t)(ea - a);
			lb = (size_t)(eb - b);
			if (la != lb)
				return la < lb ? -1 : 1;
			if ((c = strncmp(a, b, la)) != 0)
				return c;
			a = ea;
			b = eb;
		} else {
			int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);

			if (ca != cb)
				return ca < cb ? -1 : 1;
			a++;
			b++;
		}
	}
	return *a ? 1 : *b ? -1 : 0;
}

static int comparePages(const void *x, const void *y)
{
	const ComicPage *a = x, *b = y;
	int c = naturalCompare(a->name, b->name);

	return c ? c : strcmp(a->name, b->name);
}

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

static ComicPage *newPage(Comic *comic, int at)
{
	if (comic->count == comic->capacity) {
		comic->capacity = comic->capacity ? comic->capacity * 2 : FIRST_PAGE_CAPACITY;
		comic->pages = QL_Realloc(comic->pages, (size_t)comic->capacity * sizeof(ComicPage));
	}
	memmove(comic->pages + at + 1, comic->pages + at, (size_t)(comic->count - at) * sizeof(ComicPage));
	comic->count++;
	memset(&comic->pages[at], 0, sizeof(ComicPage));
	comic->pages[at].entry = -1;
	comic->pages[at].modified = (time_t)-1;
	return &comic->pages[at];
}

static void freePage(ComicPage *page)
{
	QL_Free(page->name);
	free(page->bytes);
	free(page->turned);
	if (page->info)
		SXFreeNode(page->info);
}

/* the page's bytes, read from the archive the first time */
static WMDocumentStatus loadBytes(Comic *comic, ComicPage *page)
{
	WMArchiveStatus status;

	if (page->bytes)
		return WMDocumentOK;
	page->bytes = WMReadArchiveEntry(comic->archive, page->entry, &page->size, &status);
	return W_DocStatusOfArchive(status);
}

/* the natural size of a picture in pixels, by the platform: a missing dimension from the other and the ratio,
 * else the default object size's */
static int pictureSize(const SXPlatform *platform, const unsigned char *bytes, size_t size, int *width, int *height)
{
	double w, h, ratio;

	if (platform == NULL || platform->imageSize == NULL ||
	    !platform->imageSize(platform->data, bytes, size, &w, &h, &ratio))
		return 0;
	if (w <= 0 && h <= 0) {
		w = DEFAULT_PICTURE_WIDTH;
		h = ratio > 0 ? w / ratio : DEFAULT_PICTURE_HEIGHT;
	} else if (w <= 0) {
		w = ratio > 0 ? h * ratio : DEFAULT_PICTURE_WIDTH;
	} else if (h <= 0) {
		h = ratio > 0 ? w / ratio : DEFAULT_PICTURE_HEIGHT;
	}
	*width = w < 1 ? 1 : (int)(w + 0.5);
	*height = h < 1 ? 1 : (int)(h + 0.5);
	return 1;
}

static WMDocumentStatus measure(Comic *comic, ComicPage *page)
{
	WMDocumentStatus result;

	if (page->width > 0)
		return WMDocumentOK;
	if ((result = loadBytes(comic, page)) != WMDocumentOK)
		return result;
	if (!pictureSize(comic->platform, page->bytes, page->size, &page->width, &page->height))
		return WMDocumentErrorUnsupported;
	return WMDocumentOK;
}

/* the picture format of bytes, by the platform; NULL when they are no picture */
static const char *pictureFormat(const SXPlatform *platform, const unsigned char *bytes, size_t size)
{
	if (platform == NULL || platform->imageFormat == NULL)
		return NULL;
	return platform->imageFormat(platform->data, bytes, size);
}

/* the picture format of an archive entry, NULL when it is not a picture */
static const char *entryImageFormat(const SXPlatform *platform, WMArchive *archive, int index)
{
	size_t size;
	unsigned char *head = WMReadArchiveEntryPrefix(archive, index, IMAGE_SNIFF_SIZE, &size, NULL);
	const char *format = head ? pictureFormat(platform, head, size) : NULL;

	free(head);
	return format;
}

/* ------------------------------------------------------------------ */
/* ComicInfo.xml                                                      */
/* ------------------------------------------------------------------ */

static SXNode *infoRoot(Comic *comic)
{
	SXNode *root = comic->info ? SXDocumentElement(comic->info) : NULL;

	return root && strcmp(SXNodeName(root), COMICINFO_ROOT) == 0 ? root : NULL;
}

/* the first child element of parent of that name; NULL when it has none */
static SXNode *childNamed(SXNode *parent, const char *name)
{
	for (SXNode *n = parent ? SXNodeFirstChild(parent) : NULL; n; n = SXNodeNextSibling(n))
		if (SXGetNodeType(n) == SXNodeElement && strcmp(SXNodeName(n), name) == 0)
			return n;
	return NULL;
}

static int schemaPosition(const char *element)
{
	int i;

	for (i = 0; comicInfoOrder[i]; i++)
		if (strcmp(comicInfoOrder[i], element) == 0)
			return i;
	return i;	/* an element of no schema: after them all */
}

/* ComicInfo's root, made when the book has none */
static SXNode *ensureInfoRoot(Comic *comic)
{
	SXNode *root = infoRoot(comic);

	if (root)
		return root;
	if (comic->info)
		SXFreeNode(comic->info);
	comic->info = SXNewDocument(1);
	root = SXNewElement(COMICINFO_ROOT, NULL);
	SXAppendChild(comic->info, root);
	SXSetAttributeNS(root, XMLNS_NAMESPACE, "xmlns:xsi", XSI_NAMESPACE);
	SXSetAttributeNS(root, XMLNS_NAMESPACE, "xmlns:xsd", XSD_NAMESPACE);
	return root;
}

/* an element's text set: its children replaced by it */
static void setText(SXNode *element, const char *value)
{
	while (SXNodeFirstChild(element))
		SXFreeNode(SXNodeFirstChild(element));
	SXAppendChild(element, SXNewText(value, strlen(value)));
}

/* an element's text set (NULL: the element removed), a new element put at its place in the schema */
static void setElement(SXNode *root, const char *name, const char *value)
{
	SXNode *node = childNamed(root, name), *after;
	int position;

	if (value == NULL) {
		if (node)
			SXFreeNode(node);
		return;
	}
	if (node) {
		setText(node, value);
		return;
	}
	position = schemaPosition(name);
	for (after = SXNodeFirstChild(root); after; after = SXNodeNextSibling(after))
		if (SXGetNodeType(after) == SXNodeElement && schemaPosition(SXNodeName(after)) > position)
			break;
	node = SXNewElement(name, NULL);
	setText(node, value);
	SXInsertBefore(root, node, after);
}

/* the <Page> elements given to the pages they describe, <Pages> removed: renumbered when written */
static void takePageInfo(Comic *comic)
{
	SXNode *root = infoRoot(comic), *pages = childNamed(root, COMICINFO_PAGES), *page;

	if (pages == NULL)
		return;
	while ((page = SXNodeFirstChild(pages)) != NULL) {
		const char *image = SXGetNodeType(page) == SXNodeElement ? SXElementAttribute(page, COMICINFO_PAGE_IMAGE)
									    : NULL;
		char *end;
		long index = image ? strtol(image, &end, DECIMAL_BASE) : -1;

		SXRemoveNode(page);
		if (image && *end == 0 && index >= 0 && index < comic->count && comic->pages[index].info == NULL)
			comic->pages[index].info = page;
		else
			SXFreeNode(page);	/* a page the book does not have, or the white space between them */
	}
	SXFreeNode(pages);
}

/* nothing but white space */
static int isBlank(const char *s, size_t length)
{
	for (size_t i = 0; i < length; i++)
		if (!isspace((unsigned char)s[i]))
			return 0;
	return 1;
}

/*
 * An element that holds only elements laid out one child to a line,
 * depth levels in, and the same below it: the white space between them
 * made again. One with text of its own is left as it is.
 */
static void indent(SXNode *element, int depth)
{
	SXNode *n, *next;
	size_t width = (size_t)depth * COMICINFO_INDENT;
	char *line;
	int elements = 0;

	for (n = SXNodeFirstChild(element); n; n = SXNodeNextSibling(n)) {
		size_t length;
		const char *data = SXNodeData(n, &length);

		if (SXGetNodeType(n) == SXNodeElement)
			elements++;
		else if (SXGetNodeType(n) == SXNodeText && !isBlank(data, length))
			return;
	}
	if (elements == 0)
		return;
	for (n = SXNodeFirstChild(element); n; n = next) {
		next = SXNodeNextSibling(n);
		if (SXGetNodeType(n) == SXNodeText)
			SXFreeNode(n);
	}
	/* a line feed, then the children's indentation; the element's own end is less indented */
	line = QL_Alloc(width + COMICINFO_INDENT + 2);
	line[0] = '\n';
	memset(line + 1, ' ', width + COMICINFO_INDENT);
	for (n = SXNodeFirstChild(element); n; n = SXNodeNextSibling(n)) {
		SXInsertBefore(element, SXNewText(line, width + COMICINFO_INDENT + 1), n);
		if (SXGetNodeType(n) == SXNodeElement)
			indent(n, depth + 1);
	}
	SXAppendChild(element, SXNewText(line, width + 1));
	QL_Free(line);
}

static int isDigits(const char *s, size_t length)
{
	size_t i;

	for (i = 0; i < length; i++)
		if (!isdigit((unsigned char)s[i]))
			return 0;
	return length > 0;
}

/* ISO 8601 "YYYY", "YYYY-MM" or "YYYY-MM-DD" into its parts (absent ones NULL) */
static int splitDate(const char *date, char year[8], char month[4], char day[4], int *parts)
{
	static const size_t yearDigits = 4, otherDigits = 2;
	const char *p = date;

	*parts = 0;
	if (strlen(p) < yearDigits || !isDigits(p, yearDigits))
		return 0;
	snprintf(year, 8, "%.4s", p);
	*parts = 1;
	p += yearDigits;
	if (*p == 0)
		return 1;
	if (*p != '-' || strlen(p + 1) < otherDigits || !isDigits(p + 1, otherDigits))
		return 0;
	snprintf(month, 4, "%d", atoi(p + 1));
	*parts = 2;
	p += 1 + otherDigits;
	if (*p == 0)
		return 1;
	if (*p != '-' || strlen(p + 1) != otherDigits || !isDigits(p + 1, otherDigits))
		return 0;
	snprintf(day, 4, "%d", atoi(p + 1));
	*parts = 3;
	return 1;
}

/* an element's text without the white space around it, a new string; NULL when it has none */
static char *elementText(SXNode *root, const char *name)
{
	SXNode *node = childNamed(root, name);
	char *text = node ? SXNodeTextContent(node) : NULL;
	size_t start = 0, end;

	if (text == NULL)
		return NULL;
	end = strlen(text);
	while (start < end && isspace((unsigned char)text[start]))
		start++;
	while (end > start && isspace((unsigned char)text[end - 1]))
		end--;
	if (start == end) {
		free(text);
		return NULL;
	}
	memmove(text, text + start, end - start);
	text[end - start] = 0;
	return text;
}

/* the date of Year, Month and Day as ISO 8601, a new string or NULL */
static char *readDate(SXNode *root)
{
	char *year = elementText(root, COMICINFO_YEAR), *month = elementText(root, COMICINFO_MONTH);
	char *day = elementText(root, COMICINFO_DAY), *date = NULL;

	if (year && month && day)
		date = QL_Strdupf("%s-%02d-%02d", year, atoi(month), atoi(day));
	else if (year && month)
		date = QL_Strdupf("%s-%02d", year, atoi(month));
	else if (year)
		date = QL_Strdup(year);
	free(year);
	free(month);
	free(day);
	return date;
}

static const char *elementOf(WMDocumentField field)
{
	size_t i;

	for (i = 0; i < COMICINFO_FIELD_COUNT; i++)
		if (comicInfoFields[i].field == field)
			return comicInfoFields[i].element;
	return NULL;
}

/* ------------------------------------------------------------------ */
/* The handler                                                        */
/* ------------------------------------------------------------------ */

static Comic *newComic(const SXPlatform *platform)
{
	Comic *comic = QL_Alloc(sizeof(Comic));

	comic->platform = platform;
	return comic;
}

static void comicClose(void *state)
{
	Comic *comic = state;
	int i;

	for (i = 0; i < comic->count; i++)
		freePage(&comic->pages[i]);
	QL_Free(comic->pages);
	QL_Free(comic->others);
	for (i = 0; i < WMDocumentFieldCount; i++)
		QL_Free(comic->values[i]);
	if (comic->info)
		SXFreeNode(comic->info);
	WMCloseArchive(comic->archive);
	QL_Free(comic);
}

static W_DocMatch comicProbe(W_DocProbe *probe, WMArchiveFormat archiveFormat)
{
	WMArchive *archive = W_DocProbeArchive(probe);
	int i;

	if (archive == NULL || WMGetArchiveFormat(archive) != archiveFormat)
		return W_DocNoMatch;
	for (i = 0; i < WMArchiveEntryCount(archive); i++)
		if (WMGetArchiveEntry(archive, i)->kind == WMArchiveEntryFile &&
		    entryImageFormat(probe->platform, archive, i))
			return W_DocMatchContainer;
	return W_DocNoMatch;
}

static WMDocumentStatus readComicInfo(Comic *comic, int entry)
{
	size_t size;
	WMArchiveStatus status;
	unsigned char *text = WMReadArchiveEntry(comic->archive, entry, &size, &status);

	if (text == NULL)
		return W_DocStatusOfArchive(status);
	/* one that is not well-formed is no metadata */
	comic->info = SXParseXML(text, size, NULL, NULL, NULL);
	free(text);
	return WMDocumentOK;
}

static WMDocumentStatus comicOpen(W_DocProbe *probe, void **state)
{
	Comic *comic = newComic(probe->platform);
	int i, infoEntry = -1;
	WMDocumentStatus result = WMDocumentOK;

	comic->archive = W_DocProbeTakeArchive(probe);
	if (comic->archive == NULL) {
		comicClose(comic);
		return WMDocumentErrorFormat;
	}
	comic->others = QL_Alloc((size_t)(WMArchiveEntryCount(comic->archive) + 1) * sizeof(int));
	for (i = 0; i < WMArchiveEntryCount(comic->archive); i++) {
		const WMArchiveEntry *e = WMGetArchiveEntry(comic->archive, i);
		const char *format;

		if (e->kind != WMArchiveEntryFile)
			continue;	/* folders come back with the names of the files in them */
		if (strcasecmp(baseName(e->name), COMICINFO_NAME) == 0 && infoEntry < 0) {
			infoEntry = i;
		} else if ((format = entryImageFormat(comic->platform, comic->archive, i)) != NULL) {
			ComicPage *page = newPage(comic, comic->count);

			page->name = QL_Strdup(e->name);
			page->entry = i;
			page->format = format;
			page->modified = e->modified;
		} else {
			comic->others[comic->otherCount++] = i;
		}
	}
	qsort(comic->pages, (size_t)comic->count, sizeof(ComicPage), comparePages);
	if (infoEntry >= 0)
		result = readComicInfo(comic, infoEntry);
	takePageInfo(comic);
	if (result != WMDocumentOK) {
		comicClose(comic);
		return result;
	}
	*state = comic;
	return WMDocumentOK;
}

static WMDocumentStatus comicCreate(const SXPlatform *platform, void **state)
{
	*state = newComic(platform);
	return WMDocumentOK;
}

static int comicPageCount(void *state)
{
	return ((Comic *)state)->count;
}

static WMDocumentStatus comicPageSize(void *state, int index, WMDocumentSize *size)
{
	Comic *comic = state;
	ComicPage *page = &comic->pages[index];
	WMDocumentStatus result = measure(comic, page);

	if (result != WMDocumentOK)
		return result;
	/* a quarter turn, or three, puts the picture on its side */
	size->width = (page->rotation % 2 ? page->height : page->width) * POINTS_PER_PIXEL;
	size->height = (page->rotation % 2 ? page->width : page->height) * POINTS_PER_PIXEL;
	return WMDocumentOK;
}

/* the outline: the pages ComicInfo gives a Bookmark, in the order of the book */
static const char *bookmarkOf(const ComicPage *page)
{
	const char *title = page->info ? SXElementAttribute(page->info, COMICINFO_PAGE_BOOKMARK) : NULL;

	return title && *title ? title : NULL;
}

static int comicOutlineCount(void *state)
{
	Comic *comic = state;
	int n = 0;

	for (int i = 0; i < comic->count; i++)
		n += bookmarkOf(&comic->pages[i]) != NULL;
	return n;
}

static void comicOutlineItem(void *state, int index, WMDocumentOutlineItem *item)
{
	Comic *comic = state;

	for (int i = 0; i < comic->count; i++) {
		const char *title = bookmarkOf(&comic->pages[i]);

		if (title && index-- == 0) {
			item->title = title;
			item->page = i;
			return;
		}
	}
}

/*
 * The picture fills the page, turned: the map of its unit square (u right,
 * v down) onto a page of y down. w and h are the picture's size in points
 * before it is turned.
 */
static SXMatrix turnedPlacement(double w, double h, int rotation)
{
	switch (rotation) {
	case 1:		/* clockwise: its top edge at the right */
		return (SXMatrix){ 0, w, -h, 0, h, 0 };
	case 2:		/* upside down */
		return (SXMatrix){ -w, 0, 0, -h, w, h };
	case 3:		/* anticlockwise: its top edge at the left */
		return (SXMatrix){ 0, -w, h, 0, 0, w };
	default:
		return (SXMatrix){ w, 0, 0, h, 0, 0 };
	}
}

/* the page's picture turned and encoded again, by the platform (in its format when the platform writes it) */
static WMDocumentStatus turnPicture(Comic *comic, ComicPage *page)
{
	const SXPlatform *platform = comic->platform;
	WMDocumentStatus result;

	if (page->turned)
		return WMDocumentOK;
	if (platform == NULL || platform->turnImage == NULL)
		return WMDocumentErrorUnsupported;
	if ((result = loadBytes(comic, page)) != WMDocumentOK)
		return result;
	page->turned = platform->turnImage(platform->data, page->bytes, page->size, page->rotation, &page->turnedSize);
	if (page->turned == NULL)
		return WMDocumentErrorUnsupported;
	page->turnedFormat = pictureFormat(platform, page->turned, page->turnedSize);
	if (page->turnedFormat == NULL) {
		free(page->turned);
		page->turned = NULL;
		return WMDocumentErrorUnsupported;
	}
	return WMDocumentOK;
}

static WMDocumentStatus comicRenderPage(void *state, int index, SXDevice *device)
{
	Comic *comic = state;
	ComicPage *page = &comic->pages[index];
	WMDocumentStatus result = measure(comic, page);
	SXMatrix placement;
	SXImage image;

	if (result != WMDocumentOK)
		return result;
	/* the picture as it is: the device decodes it (its size read by measure) */
	SXInitImage(&image, page->bytes, page->size);
	placement = turnedPlacement(page->width * POINTS_PER_PIXEL, page->height * POINTS_PER_PIXEL, page->rotation);
	SXDrawImage(device, &image, placement, 1, SXBlendNormal);
	SXClearImage(&image);
	return WMDocumentOK;
}

static int comicPageImage(void *state, int index, W_PageImage *image)
{
	Comic *comic = state;
	ComicPage *page = &comic->pages[index];

	if (page->rotation) {
		if (turnPicture(comic, page) != WMDocumentOK)
			return 0;
		image->data = page->turned;
		image->size = page->turnedSize;
		image->format = page->turnedFormat;
		return 1;
	}
	if (loadBytes(comic, page) != WMDocumentOK)
		return 0;
	image->data = page->bytes;
	image->size = page->size;
	image->format = page->format;
	return 1;
}

static WMDocumentStatus comicInsertImage(void *state, int at, const W_PageImage *image)
{
	Comic *comic = state;
	ComicPage *page = newPage(comic, at);

	page->bytes = QL_Alloc(image->size ? image->size : 1);
	memcpy(page->bytes, image->data, image->size);
	page->size = image->size;
	page->format = image->format;
	return WMDocumentOK;
}

/* a page out of the book, whole: its bytes read first, for the archive may be gone when it comes back */
static void *comicTakePage(void *state, int index)
{
	Comic *comic = state;
	ComicPage *taken;

	if (loadBytes(comic, &comic->pages[index]) != WMDocumentOK || (taken = malloc(sizeof(ComicPage))) == NULL)
		return NULL;
	*taken = comic->pages[index];
	memmove(comic->pages + index, comic->pages + index + 1, (size_t)(comic->count - index - 1) * sizeof(ComicPage));
	comic->count--;
	return taken;
}

static WMDocumentStatus comicPutPage(void *state, int at, void *taken)
{
	Comic *comic = state;

	*newPage(comic, at) = *(ComicPage *)taken;
	free(taken);
	return WMDocumentOK;
}

static void comicFreePage(void *taken)
{
	freePage(taken);
	free(taken);
}

static WMDocumentStatus comicRotatePage(void *state, int index, int quarterTurns)
{
	Comic *comic = state;
	ComicPage *page = &comic->pages[index];

	/* a page turned is saved turned: by the platform */
	if (comic->platform == NULL || comic->platform->turnImage == NULL)
		return WMDocumentErrorUnsupported;
	page->rotation = (page->rotation + quarterTurns) % QUARTER_TURNS;
	free(page->turned);
	page->turned = NULL;
	page->turnedSize = 0;
	return WMDocumentOK;
}

static WMDocumentStatus comicMovePage(void *state, int from, int to)
{
	Comic *comic = state;
	ComicPage moving = comic->pages[from];

	if (from < to)
		memmove(comic->pages + from, comic->pages + from + 1, (size_t)(to - from) * sizeof(ComicPage));
	else
		memmove(comic->pages + to + 1, comic->pages + to, (size_t)(from - to) * sizeof(ComicPage));
	comic->pages[to] = moving;
	return WMDocumentOK;
}

static const char *comicMetadata(void *state, WMDocumentField field)
{
	Comic *comic = state;
	SXNode *root = infoRoot(comic);
	const char *element = elementOf(field);

	QL_Free(comic->values[field]);
	comic->values[field] = NULL;
	if (root == NULL)
		return NULL;
	if (field == WMDocumentDate)
		comic->values[field] = readDate(root);
	else if (element)
		comic->values[field] = elementText(root, element);
	return comic->values[field];
}

static WMDocumentStatus comicSetMetadata(void *state, WMDocumentField field, const char *value)
{
	Comic *comic = state;
	SXNode *root;

	if (field == WMDocumentDate) {
		char year[8], month[4], day[4];
		int parts = 0;

		if (value && !splitDate(value, year, month, day, &parts))
			return WMDocumentErrorInvalid;
		root = ensureInfoRoot(comic);
		setElement(root, COMICINFO_YEAR, value ? year : NULL);
		setElement(root, COMICINFO_MONTH, value && parts > 1 ? month : NULL);
		setElement(root, COMICINFO_DAY, value && parts > 2 ? day : NULL);
		return WMDocumentOK;
	}
	setElement(ensureInfoRoot(comic), elementOf(field), value);
	return WMDocumentOK;
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

static int isCompressedFormat(const char *format)
{
	int i;

	for (i = 0; compressedImageFormats[i]; i++)
		if (strcmp(compressedImageFormats[i], format) == 0)
			return 1;
	return 0;
}

/* the extension of a picture format: its name in lowercase ("PNG": "png") */
static char *extensionFor(const char *format)
{
	char *extension = QL_Strdup(format), *p;

	for (p = extension; *p; p++)
		*p = (char)tolower((unsigned char)*p);
	return extension;
}

/* a page's name kept, its extension that of the format it is written in when that changed (a turned picture) */
static char *nameFor(const char *name, const char *format, const char *original)
{
	const char *dot = strrchr(name, '.');
	char *extension, *renamed;

	if (strcmp(format, original) == 0)
		return QL_Strdup(name);
	extension = extensionFor(format);
	renamed = QL_Strdupf("%.*s.%s", (int)(dot ? dot - name : (int)strlen(name)), name, extension);
	QL_Free(extension);
	return renamed;
}

/* the source is a book of this family whose page names, in natural order, are the page order */
static int namesKeepOrder(Comic *comic)
{
	int i;

	if (comic == NULL)
		return 0;
	for (i = 0; i < comic->count; i++) {
		if (comic->pages[i].name == NULL)
			return 0;
		if (i > 0 && comparePages(&comic->pages[i - 1], &comic->pages[i]) >= 0)
			return 0;
	}
	return 1;
}

static int digitsOf(int n)
{
	int digits = 1;

	while (n >= DECIMAL_BASE) {
		n /= DECIMAL_BASE;
		digits++;
	}
	return digits;
}

/* the ComicInfo.xml text for the book written: its own (pages renumbered), or one made from the source */
static char *comicInfoText(WMDocument *source, Comic *comic, int pageCount)
{
	Comic *made = NULL;
	SXNode *root, *pages;
	char *text, *written, countText[24];
	int i, field, any = 0;

	if (comic == NULL) {
		/* a book of another format: its metadata into a ComicInfo of its own */
		made = newComic(W_DocumentPlatform(source));
		for (field = 0; field < WMDocumentFieldCount; field++) {
			const char *value = WMGetDocumentMetadata(source, (WMDocumentField)field);

			if (value && WMDocumentFormatHasField(&W_ComicZipFormat, (WMDocumentField)field) &&
			    comicSetMetadata(made, (WMDocumentField)field, value) == WMDocumentOK)
				any = 1;
		}
		if (!any) {
			comicClose(made);
			return NULL;
		}
		comic = made;
	}
	root = infoRoot(comic);
	if (root == NULL)
		return NULL;
	snprintf(countText, sizeof(countText), "%d", pageCount);
	setElement(root, COMICINFO_PAGE_COUNT, countText);

	/* <Pages>, each page's <Page> numbered as it is now, put in for the writing and taken back after */
	pages = NULL;
	for (i = 0; i < comic->count; i++) {
		char index[24];

		if (comic->pages[i].info == NULL)
			continue;
		if (pages == NULL) {
			setElement(root, COMICINFO_PAGES, "");
			pages = childNamed(root, COMICINFO_PAGES);
		}
		snprintf(index, sizeof(index), "%d", i);
		SXSetAttribute(comic->pages[i].info, COMICINFO_PAGE_IMAGE, index);
		SXAppendChild(pages, comic->pages[i].info);
	}
	indent(root, 0);
	written = SXSerializeXML(comic->info, NULL);
	text = QL_Strdupf("%s\n%s\n", COMICINFO_DECLARATION, written);
	free(written);
	for (i = 0; i < comic->count; i++)
		if (comic->pages[i].info)
			SXRemoveNode(comic->pages[i].info);
	setElement(root, COMICINFO_PAGES, NULL);
	if (made)
		comicClose(made);
	return text;
}

/* the bytes of page i of any book: its picture, or the page drawn and made a PNG (*owned: free them) */
static WMDocumentStatus pageBytes(WMDocument *source, int i, const WMDocumentSaveOptions *options,
				  W_PageImage *image, unsigned char **owned)
{
	WMDocumentStatus result;

	*owned = NULL;
	if (W_DocumentPageImage(source, i, image))
		return WMDocumentOK;
	*owned = W_DocumentPagePNG(source, i, options->rasterPixelsPerInch / WMDocumentPointsPerInch, &image->size,
				   &result);
	if (*owned == NULL)
		return result;
	image->data = *owned;
	image->format = "PNG";
	return WMDocumentOK;
}

static WMDocumentStatus writePages(WMArchiveWriter *writer, WMDocument *source, Comic *comic,
				   const WMDocumentSaveOptions *options)
{
	int count = WMDocumentPageCount(source), keepNames = namesKeepOrder(comic), i;

	for (i = 0; i < count; i++) {
		W_PageImage image;
		unsigned char *owned;
		char *name;
		/* a page turned is a picture made now */
		time_t modified = comic && !comic->pages[i].rotation ? comic->pages[i].modified : (time_t)-1;
		WMDocumentStatus result = pageBytes(source, i, options, &image, &owned);
		WMArchiveStatus written;

		if (result != WMDocumentOK)
			return result;
		if (keepNames) {
			name = nameFor(comic->pages[i].name, image.format, comic->pages[i].format);
		} else {
			char *extension = extensionFor(image.format);

			name = QL_Strdupf("%0*d.%s", digitsOf(count), i + 1, extension);
			QL_Free(extension);
		}
		written = WMAddArchiveFile(writer, name, image.data, image.size,
					   isCompressedFormat(image.format) ? WMArchiveStore : WMArchiveCompress, modified);
		QL_Free(name);
		free(owned);
		if (written != WMArchiveOK)
			return W_DocStatusOfArchive(written);
	}
	return WMDocumentOK;
}

/* the entries of the source that are neither pages nor its ComicInfo, copied as they are */
static WMDocumentStatus writeOthers(WMArchiveWriter *writer, Comic *comic)
{
	int i;

	for (i = 0; comic && i < comic->otherCount; i++) {
		const WMArchiveEntry *e = WMGetArchiveEntry(comic->archive, comic->others[i]);
		WMArchiveStatus status;
		size_t size;
		unsigned char *bytes = WMReadArchiveEntry(comic->archive, comic->others[i], &size, &status);

		if (bytes == NULL)
			return W_DocStatusOfArchive(status);
		status = WMAddArchiveFile(writer, e->name, bytes, size, WMArchiveCompress, e->modified);
		free(bytes);
		if (status != WMArchiveOK)
			return W_DocStatusOfArchive(status);
	}
	return WMDocumentOK;
}

/* the comic formats: the same book in different archives */
static const WMDocumentFormat *const comicFamily[] = { &W_ComicZipFormat, &W_ComicTarFormat, &W_Comic7zFormat };

static WMDocumentStatus writeComic(WMArchiveFormat archiveFormat, const WMDocumentFormat *format,
				   WMDocument *source, const char *path, const WMDocumentSaveOptions *options)
{
	Comic *comic = W_DocumentState(source, format);
	WMArchiveStatus status;
	WMArchiveWriter *writer;
	WMDocumentStatus result;
	char *info;

	/* a book of another comic format is still a book of this family: its names and ComicInfo kept */
	for (size_t i = 0; comic == NULL && i < sizeof(comicFamily) / sizeof(comicFamily[0]); i++)
		comic = W_DocumentState(source, comicFamily[i]);
	writer = WMCreateArchiveWriter(path, archiveFormat, W_DocumentPlatform(source), &status);
	if (writer == NULL)
		return W_DocStatusOfArchive(status);
	WMSetArchiveWriterLevel(writer, options->compression);

	result = writePages(writer, source, comic, options);
	info = result == WMDocumentOK ? comicInfoText(source, comic, WMDocumentPageCount(source)) : NULL;
	if (info) {
		status = WMAddArchiveFile(writer, COMICINFO_NAME, info, strlen(info), WMArchiveCompress, (time_t)-1);
		free(info);
		result = W_DocStatusOfArchive(status);
	}
	if (result == WMDocumentOK)
		result = writeOthers(writer, comic);
	if (result != WMDocumentOK) {
		WMCancelArchiveWriter(writer);
		return result;
	}
	return W_DocStatusOfArchive(WMFinishArchiveWriter(writer));
}

/* ------------------------------------------------------------------ */
/* The formats                                                        */
/* ------------------------------------------------------------------ */

static W_DocMatch zipProbe(W_DocProbe *probe)
{
	return comicProbe(probe, WMArchiveZip);
}

static W_DocMatch tarProbe(W_DocProbe *probe)
{
	return comicProbe(probe, WMArchiveTar);
}

static W_DocMatch sevenProbe(W_DocProbe *probe)
{
	return comicProbe(probe, WMArchive7z);
}

static WMDocumentStatus zipWrite(WMDocument *source, const char *path, const WMDocumentSaveOptions *options)
{
	return writeComic(WMArchiveZip, &W_ComicZipFormat, source, path, options);
}

static WMDocumentStatus tarWrite(WMDocument *source, const char *path, const WMDocumentSaveOptions *options)
{
	return writeComic(WMArchiveTar, &W_ComicTarFormat, source, path, options);
}

static WMDocumentStatus sevenWrite(WMDocument *source, const char *path, const WMDocumentSaveOptions *options)
{
	return writeComic(WMArchive7z, &W_Comic7zFormat, source, path, options);
}

static const char *const zipExtensions[] = { "cbz", NULL };
static const char *const sevenExtensions[] = { "cb7", NULL };
static const char *const tarExtensions[] = { "cbt", NULL };

#define COMIC_CAPABILITIES (WMDocumentCanRead | WMDocumentCanWrite | WMDocumentCanEditPages | \
			    WMDocumentCanEditMetadata)
#define COMIC_FIELDS (W_DOC_FIELD_BIT(WMDocumentTitle) | W_DOC_FIELD_BIT(WMDocumentAuthor) | \
		      W_DOC_FIELD_BIT(WMDocumentSubject) | W_DOC_FIELD_BIT(WMDocumentKeywords) | \
		      W_DOC_FIELD_BIT(WMDocumentPublisher) | W_DOC_FIELD_BIT(WMDocumentLanguage) | \
		      W_DOC_FIELD_BIT(WMDocumentDate))

const WMDocumentFormat W_ComicZipFormat = {
	"CBZ", N_("Comic book (ZIP)"), "application/vnd.comicbook+zip", zipExtensions,
	COMIC_CAPABILITIES, COMIC_FIELDS,
	zipProbe, comicOpen, comicCreate, comicClose,
	comicPageCount, comicPageSize, comicRenderPage, comicPageImage,
	comicInsertImage, comicTakePage, comicPutPage, comicFreePage, comicMovePage, comicRotatePage,
	comicMetadata, comicSetMetadata, zipWrite,
	comicOutlineCount, comicOutlineItem
};

const WMDocumentFormat W_ComicTarFormat = {
	"CBT", N_("Comic book (tar)"), "application/x-cbt", tarExtensions,
	COMIC_CAPABILITIES, COMIC_FIELDS,
	tarProbe, comicOpen, comicCreate, comicClose,
	comicPageCount, comicPageSize, comicRenderPage, comicPageImage,
	comicInsertImage, comicTakePage, comicPutPage, comicFreePage, comicMovePage, comicRotatePage,
	comicMetadata, comicSetMetadata, tarWrite,
	comicOutlineCount, comicOutlineItem
};

const WMDocumentFormat W_Comic7zFormat = {
	"CB7", N_("Comic book (7z)"), "application/x-cb7", sevenExtensions,
	COMIC_CAPABILITIES, COMIC_FIELDS,
	sevenProbe, comicOpen, comicCreate, comicClose,
	comicPageCount, comicPageSize, comicRenderPage, comicPageImage,
	comicInsertImage, comicTakePage, comicPutPage, comicFreePage, comicMovePage, comicRotatePage,
	comicMetadata, comicSetMetadata, sevenWrite,
	comicOutlineCount, comicOutlineItem
};
