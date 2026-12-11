/*
 * test_document.c -- the document engine: formats, comic books, editing, saving, converting
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <Quill/QLArchive.h>
#include <Quill/Quill.h>
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char directory[] = "/tmp/test_document.XXXXXX";

static char *pathIn(const char *name)
{
	size_t n = strlen(directory) + strlen(name) + 2;
	char *path = malloc(n);

	snprintf(path, n, "%s/%s", directory, name);
	return path;
}

/* a picture of one colour, as RGB */
static RImage *solid(unsigned width, unsigned height, unsigned char r, unsigned char g, unsigned char b)
{
	RImage *image = RCreateImage(width, height, 0);
	RColor color;

	color.red = r;
	color.green = g;
	color.blue = b;
	color.alpha = 255;
	RClearImage(image, &color);
	return image;
}

/* the bytes of a pixel: RGB, or RGBA as the pages drawn come */
static size_t channels(const RImage *image)
{
	return image->format == RRGBAFormat ? 4 : 3;
}

/* the red of the middle pixel of a page drawn at its own size */
static int middleRed(QLDocument *doc, int page)
{
	RImage *image = RenderDocumentPage(doc, page, 1.0, NULL);
	int red;

	if (image == NULL)
		return -1;
	red = image->data[((size_t)(image->height / 2) * (size_t)image->width + (size_t)(image->width / 2)) * channels(image)];
	RReleaseImage(image);
	return red;
}

/* a book of three pages: red 96 x 48, green 48 x 96, blue 30 x 30 (CSS pixels) */
static QLDocument *threePages(const QLDocumentFormat *format)
{
	QLDocumentStatus status;
	QLDocument *doc = QLCreateDocument(format, WingsPlatform(NULL), &status);
	RImage *red = solid(96, 48, 200, 0, 0), *green = solid(48, 96, 100, 200, 0), *blue = solid(30, 30, 10, 0, 200);

	CHECK_INT(status, QLDocumentOK);
	CHECK_INT(InsertDocumentRImage(doc, 0, red), QLDocumentOK);
	CHECK_INT(InsertDocumentRImage(doc, 1, green), QLDocumentOK);
	CHECK_INT(InsertDocumentRImage(doc, 2, blue), QLDocumentOK);
	RReleaseImage(red);
	RReleaseImage(green);
	RReleaseImage(blue);
	return doc;
}

static void testFormats(void)
{
	const QLDocumentFormat *cbz = QLFindDocumentFormat("cbz"), *cbt = QLDocumentFormatForFileName("/x/Book.CBT");
	int i;

	CHECK(QLDocumentFormatCount() >= 3);
	CHECK(cbz != NULL);
	CHECK(cbt != NULL);
	CHECK_STR(QLDocumentFormatName(cbz), "CBZ");
	CHECK_STR(QLDocumentFormatExtensions(cbz)[0], "cbz");
	CHECK(QLDocumentFormatForMimeType("application/vnd.comicbook+zip") == cbz);
	CHECK(QLDocumentFormatCapabilities(cbz) & QLDocumentCanWrite);
	CHECK(QLDocumentFormatHasField(cbz, QLDocumentTitle));
	CHECK(!QLDocumentFormatHasField(cbz, QLDocumentCreator));
	CHECK(QLDocumentFormatForFileName("notes.unknown") == NULL);
	CHECK(QLDocumentFormatForFileName("no-extension") == NULL);
	for (i = 0; i < QLDocumentFormatCount(); i++)
		CHECK(QLDocumentFormatDescription(QLDocumentFormatAt(i)) != NULL);
	CHECK(QLDocumentFormatAt(-1) == NULL);
	CHECK(QLDocumentFieldLabel(QLDocumentTitle) != NULL);
}

static void testCreateAndRender(void)
{
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ"));
	QLDocumentSize size;
	RImage *image;
	QLDocumentStatus status;

	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK(QLIsDocumentModified(doc));
	CHECK(QLGetDocumentPath(doc) == NULL);
	/* 96 CSS pixels are an inch: 72 points */
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(size.width == 72.0 && size.height == 36.0);
	image = RenderDocumentPage(doc, 0, 2.0, &status);
	CHECK(image && image->width == 144 && image->height == 72);
	if (image)
		RReleaseImage(image);
	image = RenderDocumentPageToFit(doc, 1, 20, 20, &status);
	CHECK(image && image->width <= 20 && image->height == 20);
	if (image)
		RReleaseImage(image);
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK_INT(middleRed(doc, 1), 100);
	CHECK_INT(middleRed(doc, 2), 10);

	/* out of range */
	CHECK(RenderDocumentPage(doc, 3, 1.0, &status) == NULL);
	CHECK_INT(status, QLDocumentErrorInvalid);
	CHECK(RenderDocumentPage(doc, 0, 0, &status) == NULL);
	CHECK_INT(QLRemoveDocumentPage(doc, -1), QLDocumentErrorInvalid);
	CHECK_INT(QLInsertDocumentImage(doc, 0, "not a picture", 13), QLDocumentErrorUnsupported);

	/* pages of pictures: no text, no links */
	{
		SXText *text = QLGetDocumentPageText(doc, 0, &status);
		SXLinks *links = QLGetDocumentPageLinks(doc, 0, &status);

		CHECK(text != NULL && strcmp(SXTextString(text), "") == 0 && SXTextLength(text) == 0);
		CHECK(links != NULL && SXLinkCount(links) == 0);
		SXFreeText(text);
		SXFreeLinks(links);
		CHECK(QLGetDocumentPageText(doc, 3, &status) == NULL);
		CHECK_INT(status, QLDocumentErrorInvalid);
		CHECK(QLGetDocumentPageLinks(doc, -1, &status) == NULL);
		CHECK_INT(status, QLDocumentErrorInvalid);
	}
	QLCloseDocument(doc);
}

static void testEditPages(void)
{
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ"));

	CHECK_INT(QLMoveDocumentPage(doc, 0, 2), QLDocumentOK);	/* green, blue, red */
	CHECK_INT(middleRed(doc, 0), 100);
	CHECK_INT(middleRed(doc, 2), 200);
	CHECK_INT(QLMoveDocumentPage(doc, 2, 0), QLDocumentOK);	/* red, green, blue */
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK_INT(QLRemoveDocumentPage(doc, 1), QLDocumentOK);	/* red, blue */
	CHECK_INT(QLDocumentPageCount(doc), 2);
	CHECK_INT(middleRed(doc, 1), 10);
	QLCloseDocument(doc);
}

static void testMetadata(void)
{
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ"));

	CHECK(QLGetDocumentMetadata(doc, QLDocumentTitle) == NULL);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentTitle, "Ação & <Aventura>"), QLDocumentOK);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentAuthor, "Ana"), QLDocumentOK);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentDate, "2026-03-07"), QLDocumentOK);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentDate, "March"), QLDocumentErrorInvalid);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentCreator, "x"), QLDocumentErrorNotAllowed);
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentTitle), "Ação & <Aventura>");
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentDate), "2026-03-07");
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentDate, "2025"), QLDocumentOK);
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentDate), "2025");
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentAuthor, NULL), QLDocumentOK);
	CHECK(QLGetDocumentMetadata(doc, QLDocumentAuthor) == NULL);
	QLCloseDocument(doc);
}

static void testSaveAndReopen(void)
{
	char *path = pathIn("book.cbz");
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ")), *again;
	QLDocumentStatus status;

	QLSetDocumentMetadata(doc, QLDocumentTitle, "Ação & <Aventura>");
	QLSetDocumentMetadata(doc, QLDocumentDate, "2026-03-07");
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	CHECK(!QLIsDocumentModified(doc));
	CHECK_STR(QLGetDocumentPath(doc), path);
	QLCloseDocument(doc);

	again = QLOpenDocument(path, WingsPlatform(NULL), &status);
	CHECK_INT(status, QLDocumentOK);
	CHECK(again != NULL);
	if (again == NULL)
		return;
	CHECK_STR(QLDocumentFormatName(QLGetDocumentFormat(again)), "CBZ");
	CHECK_INT(QLDocumentPageCount(again), 3);
	CHECK_INT(middleRed(again, 0), 200);
	CHECK_INT(middleRed(again, 2), 10);
	CHECK_STR(QLGetDocumentMetadata(again, QLDocumentTitle), "Ação & <Aventura>");
	CHECK_STR(QLGetDocumentMetadata(again, QLDocumentDate), "2026-03-07");
	CHECK(!QLIsDocumentModified(again));

	/* edited and saved over itself, while it is open */
	CHECK_INT(QLRemoveDocumentPage(again, 1), QLDocumentOK);
	CHECK(QLIsDocumentModified(again));
	CHECK_INT(QLSaveDocument(again, path, NULL), QLDocumentOK);
	CHECK_INT(middleRed(again, 1), 10);
	QLCloseDocument(again);
	again = QLOpenDocument(path, WingsPlatform(NULL), &status);
	CHECK(again && QLDocumentPageCount(again) == 2);
	if (again)
		QLCloseDocument(again);
	unlink(path);
	free(path);
}

static void testConvert(void)
{
	char *cbz = pathIn("convert.cbz"), *cbt = pathIn("convert.cbt");
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ")), *tar;
	QLDocumentStatus status;

	QLSetDocumentMetadata(doc, QLDocumentAuthor, "Bia");
	CHECK_INT(QLSaveDocument(doc, cbt, QLDocumentFormatForFileName(cbt)), QLDocumentOK);
	CHECK(QLIsDocumentModified(doc));	/* saved in another format: still its own changes unsaved */
	QLCloseDocument(doc);
	tar = QLOpenDocument(cbt, WingsPlatform(NULL), &status);
	CHECK(tar != NULL);
	if (tar) {
		CHECK_STR(QLDocumentFormatName(QLGetDocumentFormat(tar)), "CBT");
		CHECK_INT(QLDocumentPageCount(tar), 3);
		CHECK_INT(middleRed(tar, 1), 100);
		CHECK_STR(QLGetDocumentMetadata(tar, QLDocumentAuthor), "Bia");
		CHECK_INT(QLSaveDocument(tar, cbz, QLFindDocumentFormat("CBZ")), QLDocumentOK);
		QLCloseDocument(tar);
	}
	doc = QLOpenDocument(cbz, WingsPlatform(NULL), &status);
	CHECK(doc && QLDocumentPageCount(doc) == 3);
	if (doc)
		QLCloseDocument(doc);
	unlink(cbz);
	unlink(cbt);
	free(cbz);
	free(cbt);
}

/* the same book through 7z: written, edited in place, reopened, and back to ZIP */
static void testSevenZip(void)
{
	char *cb7 = pathIn("book.cb7"), *cbz = pathIn("back.cbz");
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ")), *seven;
	QLDocumentStatus status;

	CHECK(QLDocumentFormatForFileName("x.cb7") == QLFindDocumentFormat("CB7"));
	QLSetDocumentMetadata(doc, QLDocumentTitle, "Sete");
	CHECK_INT(QLSaveDocument(doc, cb7, QLFindDocumentFormat("CB7")), QLDocumentOK);
	QLCloseDocument(doc);

	seven = QLOpenDocument(cb7, WingsPlatform(NULL), &status);
	CHECK_INT(status, QLDocumentOK);
	if (seven == NULL)
		goto done;
	CHECK_STR(QLDocumentFormatName(QLGetDocumentFormat(seven)), "CB7");
	CHECK_INT(QLDocumentPageCount(seven), 3);
	CHECK_STR(QLGetDocumentMetadata(seven, QLDocumentTitle), "Sete");
	CHECK_INT(middleRed(seven, 1), 100);
	CHECK_INT(QLMoveDocumentPage(seven, 1, 0), QLDocumentOK);
	CHECK_INT(QLSaveDocument(seven, cb7, NULL), QLDocumentOK);	/* over the file it reads from */
	QLCloseDocument(seven);

	seven = QLOpenDocument(cb7, WingsPlatform(NULL), &status);
	CHECK(seven && QLDocumentPageCount(seven) == 3);
	if (seven) {
		CHECK_INT(middleRed(seven, 0), 100);
		CHECK_INT(QLSaveDocument(seven, cbz, QLFindDocumentFormat("CBZ")), QLDocumentOK);
		QLCloseDocument(seven);
	}
	doc = QLOpenDocument(cbz, WingsPlatform(NULL), &status);
	CHECK(doc && QLDocumentPageCount(doc) == 3);
	if (doc) {
		CHECK_INT(middleRed(doc, 0), 100);
		CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentTitle), "Sete");
		QLCloseDocument(doc);
	}
done:
	unlink(cb7);
	unlink(cbz);
	free(cb7);
	free(cbz);
}

/* a book written by another program: pages in folders, natural order, ComicInfo with <Pages>, other files */
static void testForeignBook(void)
{
	char *path = pathIn("foreign.cbz");
	static const char comicInfo[] =
		"<?xml version=\"1.0\"?>\n<ComicInfo><Title>Foreign</Title><Year>1999</Year><Month>4</Month>"
		"<Pages><Page Image=\"0\" Type=\"FrontCover\" Bookmark=\"Cover\"/>"
		"<Page Image=\"2\" Type=\"Story\" Bookmark=\"Chapter 1\"/></Pages></ComicInfo>";
	QLDocumentOutlineItem item;
	RImage *images[3];
	unsigned char *png[3];
	size_t size[3];
	QLArchiveWriter *w;
	QLArchive *a;
	QLDocument *doc;
	QLDocumentStatus status;
	int i, info;
	unsigned char *text;
	size_t textSize;

	images[0] = solid(10, 10, 1, 0, 0);
	images[1] = solid(10, 10, 2, 0, 0);
	images[2] = solid(10, 10, 3, 0, 0);
	for (i = 0; i < 3; i++)
		png[i] = RSavePNGToMemory(images[i], &size[i]);
	w = QLCreateArchiveWriter(path, QLArchiveZip, WingsPlatform(NULL), NULL);
	/* in the archive out of order; their names say: p2, p10, p100 */
	QLAddArchiveFile(w, "book/p100.png", png[2], size[2], QLArchiveStore, 0);
	QLAddArchiveFile(w, "book/p2.png", png[0], size[0], QLArchiveStore, 0);
	QLAddArchiveFile(w, "readme.txt", "hello", 5, QLArchiveCompress, 0);
	QLAddArchiveFile(w, "book/p10.png", png[1], size[1], QLArchiveStore, 0);
	QLAddArchiveFile(w, "ComicInfo.xml", comicInfo, sizeof(comicInfo) - 1, QLArchiveCompress, 0);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);

	doc = QLOpenDocument(path, WingsPlatform(NULL), &status);
	CHECK(doc != NULL);
	if (doc == NULL)
		return;
	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK_INT(middleRed(doc, 0), 1);
	CHECK_INT(middleRed(doc, 1), 2);
	CHECK_INT(middleRed(doc, 2), 3);
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentTitle), "Foreign");
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentDate), "1999-04");
	/* the outline: the pages with a Bookmark */
	CHECK_INT(QLDocumentOutlineCount(doc), 2);
	CHECK(QLGetDocumentOutlineItem(doc, 1, &item) && strcmp(item.title, "Chapter 1") == 0 && item.page == 2);
	CHECK(item.level == 0 && item.y < 0);
	CHECK(!QLGetDocumentOutlineItem(doc, 2, &item));

	/* the last page (a Story) to the front: its <Page> follows it; readme.txt is kept */
	QLMoveDocumentPage(doc, 2, 0);
	CHECK(QLGetDocumentOutlineItem(doc, 0, &item) && strcmp(item.title, "Chapter 1") == 0 && item.page == 0);
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	QLCloseDocument(doc);

	a = QLOpenArchive(path, WingsPlatform(NULL), NULL);
	CHECK(a != NULL);
	if (a) {
		CHECK(QLFindArchiveEntry(a, "readme.txt") >= 0);
		CHECK(QLFindArchiveEntry(a, "1.png") >= 0);	/* renamed: the old names no longer sort right */
		info = QLFindArchiveEntry(a, "ComicInfo.xml");
		text = info >= 0 ? QLReadArchiveEntry(a, info, &textSize, NULL) : NULL;
		CHECK(text != NULL);
		if (text) {
			text = realloc(text, textSize + 1);
			text[textSize] = 0;
			CHECK(strstr((char *)text, "Image=\"0\" Type=\"Story\"") != NULL);
			CHECK(strstr((char *)text, "Image=\"1\" Type=\"FrontCover\"") != NULL);
			CHECK(strstr((char *)text, "<PageCount>3</PageCount>") != NULL);
			CHECK(strstr((char *)text, "<Title>Foreign</Title>") != NULL);
			static const char written[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ComicInfo>\n  <Title>";

			/* one element to a line, two spaces a level */
			CHECK(strncmp((char *)text, written, strlen(written)) == 0);
			CHECK(strstr((char *)text, "\n  <Pages>\n    <Page Image=\"0\"") != NULL);
			CHECK(strstr((char *)text, "</Pages>\n</ComicInfo>\n") != NULL);
			free(text);
		}
		QLCloseArchive(a);
	}
	for (i = 0; i < 3; i++) {
		free(png[i]);
		RReleaseImage(images[i]);
	}
	unlink(path);
	free(path);
}

/* the red of the pixel at (x, y) of a page drawn at its own size */
static int redAt(QLDocument *doc, int page, int x, int y)
{
	RImage *image = RenderDocumentPage(doc, page, 1.0, NULL);
	int red;

	if (image == NULL)
		return -1;
	red = image->data[((size_t)y * (size_t)image->width + (size_t)x) * channels(image)];
	RReleaseImage(image);
	return red;
}

static void testRotate(void)
{
	char *path = pathIn("turned.cbz");
	QLDocumentStatus status;
	QLDocument *doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), WingsPlatform(NULL), &status), *again;
	RImage *halves = RCreateImage(96, 48, 0);
	RColor red = { 250, 0, 0, 255 }, blue = { 0, 0, 250, 255 };
	QLDocumentSize size;

	/* the left half red, the right half blue: 72 x 36 points */
	RClearImage(halves, &blue);
	RFillRectangle(halves, 0, 0, 48, 48, &red);
	CHECK_INT(InsertDocumentRImage(doc, 0, halves), QLDocumentOK);
	RReleaseImage(halves);

	/* a quarter turn clockwise: on its side, the left half at the top */
	CHECK_INT(QLRotateDocumentPage(doc, 0, 1), QLDocumentOK);
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(size.width == 36 && size.height == 72);
	CHECK(redAt(doc, 0, 18, 10) == 250 && redAt(doc, 0, 18, 60) == 0);
	CHECK_STR(QLDocumentUndoName(doc), "Turn Page");
	/* saved turned, read back so */
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	again = QLOpenDocument(path, WingsPlatform(NULL), &status);
	CHECK(again != NULL);
	if (again) {
		CHECK_INT(QLGetDocumentPageSize(again, 0, &size), QLDocumentOK);
		CHECK(size.width == 36 && size.height == 72);
		CHECK(redAt(again, 0, 18, 10) == 250 && redAt(again, 0, 18, 60) == 0);
		/* three more quarters: as it first was */
		CHECK_INT(QLRotateDocumentPage(again, 0, -1), QLDocumentOK);
		CHECK_INT(QLGetDocumentPageSize(again, 0, &size), QLDocumentOK);
		CHECK(size.width == 72 && size.height == 36 && redAt(again, 0, 10, 18) == 250);
		QLCloseDocument(again);
	}
	/* half a turn: the left half at the right */
	CHECK_INT(QLRotateDocumentPage(doc, 0, 1), QLDocumentOK);
	CHECK(redAt(doc, 0, 10, 18) == 0 && redAt(doc, 0, 60, 18) == 250);
	CHECK_INT(QLRotateDocumentPage(doc, 9, 1), QLDocumentErrorInvalid);
	QLCloseDocument(doc);

	/* the whole book turned, one edit undone at once: every page on its side */
	doc = threePages(QLFindDocumentFormat("CBZ"));
	CHECK_INT(QLRotateDocument(doc, 1), QLDocumentOK);
	for (int i = 0; i < 3; i++) {
		QLDocumentSize before;

		CHECK_INT(QLGetDocumentPageSize(doc, i, &size), QLDocumentOK);
		QLUndoDocument(doc);
		CHECK_INT(QLGetDocumentPageSize(doc, i, &before), QLDocumentOK);
		CHECK(size.width == before.height && size.height == before.width);
		QLRedoDocument(doc);
	}
	CHECK_STR(QLDocumentUndoName(doc), "Turn Pages");
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK(!QLCanUndoDocument(doc) || strcmp(QLDocumentUndoName(doc), "Insert Page") == 0);
	QLCloseDocument(doc);
	unlink(path);
	free(path);
}

static void testUndo(void)
{
	char *path = pathIn("undo.cbz");
	QLDocument *doc = threePages(QLFindDocumentFormat("CBZ"));
	QLDocumentStatus status;

	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	QLCloseDocument(doc);
	doc = QLOpenDocument(path, WingsPlatform(NULL), &status);
	if (doc == NULL) {
		CHECK(0);
		return;
	}
	CHECK(!QLIsDocumentModified(doc) && !QLCanUndoDocument(doc) && QLDocumentUndoName(doc) == NULL);

	/* a page removed and brought back as it was */
	CHECK_INT(QLRemoveDocumentPage(doc, 1), QLDocumentOK);
	CHECK(QLIsDocumentModified(doc) && QLDocumentPageCount(doc) == 2);
	CHECK_STR(QLDocumentUndoName(doc), "Remove Page");
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK_INT(middleRed(doc, 1), 100);
	CHECK(!QLIsDocumentModified(doc));	/* as saved again */
	CHECK(QLCanRedoDocument(doc) && strcmp(QLDocumentRedoName(doc), "Remove Page") == 0);
	CHECK_INT(QLRedoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 2);
	CHECK_INT(middleRed(doc, 1), 10);
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);

	/* moves, metadata, an insert: undone the last first */
	CHECK_INT(QLMoveDocumentPage(doc, 0, 2), QLDocumentOK);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentTitle, "Before"), QLDocumentOK);
	CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentTitle, "After"), QLDocumentOK);
	{
		RImage *dark = solid(8, 8, 33, 0, 0);

		CHECK_INT(InsertDocumentRImage(doc, 0, dark), QLDocumentOK);
		RReleaseImage(dark);
	}
	CHECK_INT(QLDocumentPageCount(doc), 4);
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentTitle), "Before");
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK(QLGetDocumentMetadata(doc, QLDocumentTitle) == NULL);
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK(!QLIsDocumentModified(doc));
	/* redone: the insert too */
	while (QLCanRedoDocument(doc))
		CHECK_INT(QLRedoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 4);
	CHECK_INT(middleRed(doc, 0), 33);
	CHECK_STR(QLGetDocumentMetadata(doc, QLDocumentTitle), "After");
	/* a new edit after an undo: nothing to redo any more */
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_INT(QLRemoveDocumentPage(doc, 0), QLDocumentOK);
	CHECK(!QLCanRedoDocument(doc));
	CHECK_INT(QLRedoDocument(doc), QLDocumentErrorInvalid);
	/* saved: unmodified; an undo past the save: modified */
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	CHECK(!QLIsDocumentModified(doc));
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK(QLIsDocumentModified(doc));
	QLCloseDocument(doc);
	unlink(path);
	free(path);
}

/* the platform's turns, counted: the engine asks it, never decodes a picture itself */
static int turnsAsked;

static unsigned char *countedTurn(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				  size_t *outSize)
{
	const SXPlatform *wings = WingsPlatform(NULL);

	(void)data;
	turnsAsked++;
	return wings->turnImage(wings->data, bytes, size, quarterTurns, outSize);
}

static void testPicturesByPlatform(void)
{
	const SXPlatform *wings = WingsPlatform(NULL);
	SXPlatform counted = *wings, archivesOnly = { .inflate = wings->inflate, .deflate = wings->deflate,
						      .crc32 = wings->crc32, .data = wings->data };
	char *path = pathIn("platform.cbz");
	QLDocumentStatus status;
	QLDocument *doc, *again;
	RImage *red = solid(40, 20, 200, 0, 0);
	QLDocumentSize size;

	counted.turnImage = countedTurn;
	doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), &counted, &status);
	CHECK_INT(InsertDocumentRImage(doc, 0, red), QLDocumentOK);
	/* a page turned is turned by the platform when it is saved */
	CHECK_INT(QLRotateDocumentPage(doc, 0, 1), QLDocumentOK);
	CHECK_INT(turnsAsked, 0);
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	CHECK_INT(turnsAsked, 1);
	QLCloseDocument(doc);

	/* without the platform's pictures: no archive is a book, no picture is a page, none is turned */
	CHECK(QLOpenDocument(path, &archivesOnly, &status) == NULL);
	CHECK_INT(status, QLDocumentErrorFormat);
	doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), &archivesOnly, &status);
	CHECK_INT(InsertDocumentRImage(doc, 0, red), QLDocumentErrorUnsupported);
	QLCloseDocument(doc);
	/* told and measured, not turned */
	archivesOnly.imageFormat = wings->imageFormat;
	archivesOnly.imageSize = wings->imageSize;
	again = QLOpenDocument(path, &archivesOnly, &status);
	CHECK(again != NULL);
	if (again) {
		CHECK_INT(QLGetDocumentPageSize(again, 0, &size), QLDocumentOK);
		CHECK(size.width == 15 && size.height == 30);
		CHECK_INT(QLRotateDocumentPage(again, 0, 1), QLDocumentErrorUnsupported);
		QLCloseDocument(again);
	}
	RReleaseImage(red);
	unlink(path);
	free(path);
}

static void testNotADocument(void)
{
	char *path = pathIn("plain.txt"), *zip = pathIn("nopictures.zip");
	FILE *f = fopen(path, "w");
	QLArchiveWriter *w;
	QLDocumentStatus status;

	fputs("just text\n", f);
	fclose(f);
	CHECK(QLOpenDocument(path, WingsPlatform(NULL), &status) == NULL);
	CHECK_INT(status, QLDocumentErrorFormat);
	CHECK(QLOpenDocument("/nonexistent/file.cbz", WingsPlatform(NULL), &status) == NULL);
	CHECK_INT(status, QLDocumentErrorOpen);
	/* a ZIP without pictures is no comic book */
	w = QLCreateArchiveWriter(zip, QLArchiveZip, WingsPlatform(NULL), NULL);
	QLAddArchiveFile(w, "a.txt", "a", 1, QLArchiveStore, 0);
	QLFinishArchiveWriter(w);
	CHECK(QLOpenDocument(zip, WingsPlatform(NULL), &status) == NULL);
	CHECK_INT(status, QLDocumentErrorFormat);
	unlink(path);
	unlink(zip);
	free(path);
	free(zip);
}

int main(void)
{
	/* the messages in English whatever the machine's language: names of edits are compared */
	unsetenv("LC_ALL");
	unsetenv("LC_MESSAGES");
	unsetenv("LANG");
	setenv("XDG_CONFIG_HOME", "/nonexistent", 1);
	if (mkdtemp(directory) == NULL)
		return 1;
	RUN(testFormats);
	RUN(testCreateAndRender);
	RUN(testEditPages);
	RUN(testMetadata);
	RUN(testSaveAndReopen);
	RUN(testConvert);
	RUN(testSevenZip);
	RUN(testForeignBook);
	RUN(testRotate);
	RUN(testPicturesByPlatform);
	RUN(testUndo);
	RUN(testNotADocument);
	rmdir(directory);
	return testsDone();
}
