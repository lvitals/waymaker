/*
 * test_document.c -- the document engine: formats, comic books, editing, saving, converting
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <WINGs/WArchive.h>
#include <WINGs/WDocument.h>
#include <WINGs/WEngines.h>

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

/* the red of the middle pixel of a page drawn at its own size */
static int middleRed(WMDocument *doc, int page)
{
	RImage *image = WMRenderDocumentPage(doc, page, 1.0, NULL);
	int red;

	if (image == NULL)
		return -1;
	red = image->data[((size_t)(image->height / 2) * (size_t)image->width + (size_t)(image->width / 2)) * 3];
	RReleaseImage(image);
	return red;
}

/* a book of three pages: red 96 x 48, green 48 x 96, blue 30 x 30 (CSS pixels) */
static WMDocument *threePages(const WMDocumentFormat *format)
{
	WMDocumentStatus status;
	WMDocument *doc = WMCreateDocument(format, WMSextantPlatform(), &status);
	RImage *red = solid(96, 48, 200, 0, 0), *green = solid(48, 96, 100, 200, 0), *blue = solid(30, 30, 10, 0, 200);

	CHECK_INT(status, WMDocumentOK);
	CHECK_INT(WMInsertDocumentRImage(doc, 0, red), WMDocumentOK);
	CHECK_INT(WMInsertDocumentRImage(doc, 1, green), WMDocumentOK);
	CHECK_INT(WMInsertDocumentRImage(doc, 2, blue), WMDocumentOK);
	RReleaseImage(red);
	RReleaseImage(green);
	RReleaseImage(blue);
	return doc;
}

static void testFormats(void)
{
	const WMDocumentFormat *cbz = WMFindDocumentFormat("cbz"), *cbt = WMDocumentFormatForFileName("/x/Book.CBT");
	int i;

	CHECK(WMDocumentFormatCount() >= 3);
	CHECK(cbz != NULL);
	CHECK(cbt != NULL);
	CHECK_STR(WMDocumentFormatName(cbz), "CBZ");
	CHECK_STR(WMDocumentFormatExtensions(cbz)[0], "cbz");
	CHECK(WMDocumentFormatForMimeType("application/vnd.comicbook+zip") == cbz);
	CHECK(WMDocumentFormatCapabilities(cbz) & WMDocumentCanWrite);
	CHECK(WMDocumentFormatHasField(cbz, WMDocumentTitle));
	CHECK(!WMDocumentFormatHasField(cbz, WMDocumentCreator));
	CHECK(WMDocumentFormatForFileName("notes.unknown") == NULL);
	CHECK(WMDocumentFormatForFileName("no-extension") == NULL);
	for (i = 0; i < WMDocumentFormatCount(); i++)
		CHECK(WMDocumentFormatDescription(WMDocumentFormatAt(i)) != NULL);
	CHECK(WMDocumentFormatAt(-1) == NULL);
	CHECK(WMDocumentFieldLabel(WMDocumentTitle) != NULL);
}

static void testCreateAndRender(void)
{
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ"));
	WMDocumentSize size;
	RImage *image;
	WMDocumentStatus status;

	CHECK_INT(WMDocumentPageCount(doc), 3);
	CHECK(WMIsDocumentModified(doc));
	CHECK(WMGetDocumentPath(doc) == NULL);
	/* 96 CSS pixels are an inch: 72 points */
	CHECK_INT(WMGetDocumentPageSize(doc, 0, &size), WMDocumentOK);
	CHECK(size.width == 72.0 && size.height == 36.0);
	image = WMRenderDocumentPage(doc, 0, 2.0, &status);
	CHECK(image && image->width == 144 && image->height == 72);
	if (image)
		RReleaseImage(image);
	image = WMRenderDocumentPageToFit(doc, 1, 20, 20, &status);
	CHECK(image && image->width <= 20 && image->height == 20);
	if (image)
		RReleaseImage(image);
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK_INT(middleRed(doc, 1), 100);
	CHECK_INT(middleRed(doc, 2), 10);

	/* out of range */
	CHECK(WMRenderDocumentPage(doc, 3, 1.0, &status) == NULL);
	CHECK_INT(status, WMDocumentErrorInvalid);
	CHECK(WMRenderDocumentPage(doc, 0, 0, &status) == NULL);
	CHECK_INT(WMRemoveDocumentPage(doc, -1), WMDocumentErrorInvalid);
	CHECK_INT(WMInsertDocumentImage(doc, 0, "not a picture", 13), WMDocumentErrorUnsupported);

	/* pages of pictures: no text, no links */
	{
		WMDocumentText *text = WMGetDocumentPageText(doc, 0, &status);
		WMDocumentLinks *links = WMGetDocumentPageLinks(doc, 0, &status);

		CHECK(text != NULL && strcmp(WMDocumentTextString(text), "") == 0 && WMDocumentTextLength(text) == 0);
		CHECK(links != NULL && WMDocumentLinkCount(links) == 0);
		WMFreeDocumentText(text);
		WMFreeDocumentLinks(links);
		CHECK(WMGetDocumentPageText(doc, 3, &status) == NULL);
		CHECK_INT(status, WMDocumentErrorInvalid);
		CHECK(WMGetDocumentPageLinks(doc, -1, &status) == NULL);
		CHECK_INT(status, WMDocumentErrorInvalid);
	}
	WMCloseDocument(doc);
}

static void testEditPages(void)
{
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ"));

	CHECK_INT(WMMoveDocumentPage(doc, 0, 2), WMDocumentOK);	/* green, blue, red */
	CHECK_INT(middleRed(doc, 0), 100);
	CHECK_INT(middleRed(doc, 2), 200);
	CHECK_INT(WMMoveDocumentPage(doc, 2, 0), WMDocumentOK);	/* red, green, blue */
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK_INT(WMRemoveDocumentPage(doc, 1), WMDocumentOK);	/* red, blue */
	CHECK_INT(WMDocumentPageCount(doc), 2);
	CHECK_INT(middleRed(doc, 1), 10);
	WMCloseDocument(doc);
}

static void testMetadata(void)
{
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ"));

	CHECK(WMGetDocumentMetadata(doc, WMDocumentTitle) == NULL);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentTitle, "Ação & <Aventura>"), WMDocumentOK);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentAuthor, "Ana"), WMDocumentOK);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentDate, "2026-03-07"), WMDocumentOK);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentDate, "March"), WMDocumentErrorInvalid);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentCreator, "x"), WMDocumentErrorNotAllowed);
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentTitle), "Ação & <Aventura>");
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentDate), "2026-03-07");
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentDate, "2025"), WMDocumentOK);
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentDate), "2025");
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentAuthor, NULL), WMDocumentOK);
	CHECK(WMGetDocumentMetadata(doc, WMDocumentAuthor) == NULL);
	WMCloseDocument(doc);
}

static void testSaveAndReopen(void)
{
	char *path = pathIn("book.cbz");
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ")), *again;
	WMDocumentStatus status;

	WMSetDocumentMetadata(doc, WMDocumentTitle, "Ação & <Aventura>");
	WMSetDocumentMetadata(doc, WMDocumentDate, "2026-03-07");
	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	CHECK(!WMIsDocumentModified(doc));
	CHECK_STR(WMGetDocumentPath(doc), path);
	WMCloseDocument(doc);

	again = WMOpenDocument(path, WMSextantPlatform(), &status);
	CHECK_INT(status, WMDocumentOK);
	CHECK(again != NULL);
	if (again == NULL)
		return;
	CHECK_STR(WMDocumentFormatName(WMGetDocumentFormat(again)), "CBZ");
	CHECK_INT(WMDocumentPageCount(again), 3);
	CHECK_INT(middleRed(again, 0), 200);
	CHECK_INT(middleRed(again, 2), 10);
	CHECK_STR(WMGetDocumentMetadata(again, WMDocumentTitle), "Ação & <Aventura>");
	CHECK_STR(WMGetDocumentMetadata(again, WMDocumentDate), "2026-03-07");
	CHECK(!WMIsDocumentModified(again));

	/* edited and saved over itself, while it is open */
	CHECK_INT(WMRemoveDocumentPage(again, 1), WMDocumentOK);
	CHECK(WMIsDocumentModified(again));
	CHECK_INT(WMSaveDocument(again, path, NULL), WMDocumentOK);
	CHECK_INT(middleRed(again, 1), 10);
	WMCloseDocument(again);
	again = WMOpenDocument(path, WMSextantPlatform(), &status);
	CHECK(again && WMDocumentPageCount(again) == 2);
	if (again)
		WMCloseDocument(again);
	unlink(path);
	free(path);
}

static void testConvert(void)
{
	char *cbz = pathIn("convert.cbz"), *cbt = pathIn("convert.cbt");
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ")), *tar;
	WMDocumentStatus status;

	WMSetDocumentMetadata(doc, WMDocumentAuthor, "Bia");
	CHECK_INT(WMSaveDocument(doc, cbt, WMDocumentFormatForFileName(cbt)), WMDocumentOK);
	CHECK(WMIsDocumentModified(doc));	/* saved in another format: still its own changes unsaved */
	WMCloseDocument(doc);
	tar = WMOpenDocument(cbt, WMSextantPlatform(), &status);
	CHECK(tar != NULL);
	if (tar) {
		CHECK_STR(WMDocumentFormatName(WMGetDocumentFormat(tar)), "CBT");
		CHECK_INT(WMDocumentPageCount(tar), 3);
		CHECK_INT(middleRed(tar, 1), 100);
		CHECK_STR(WMGetDocumentMetadata(tar, WMDocumentAuthor), "Bia");
		CHECK_INT(WMSaveDocument(tar, cbz, WMFindDocumentFormat("CBZ")), WMDocumentOK);
		WMCloseDocument(tar);
	}
	doc = WMOpenDocument(cbz, WMSextantPlatform(), &status);
	CHECK(doc && WMDocumentPageCount(doc) == 3);
	if (doc)
		WMCloseDocument(doc);
	unlink(cbz);
	unlink(cbt);
	free(cbz);
	free(cbt);
}

/* the same book through 7z: written, edited in place, reopened, and back to ZIP */
static void testSevenZip(void)
{
	char *cb7 = pathIn("book.cb7"), *cbz = pathIn("back.cbz");
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ")), *seven;
	WMDocumentStatus status;

	CHECK(WMDocumentFormatForFileName("x.cb7") == WMFindDocumentFormat("CB7"));
	WMSetDocumentMetadata(doc, WMDocumentTitle, "Sete");
	CHECK_INT(WMSaveDocument(doc, cb7, WMFindDocumentFormat("CB7")), WMDocumentOK);
	WMCloseDocument(doc);

	seven = WMOpenDocument(cb7, WMSextantPlatform(), &status);
	CHECK_INT(status, WMDocumentOK);
	if (seven == NULL)
		goto done;
	CHECK_STR(WMDocumentFormatName(WMGetDocumentFormat(seven)), "CB7");
	CHECK_INT(WMDocumentPageCount(seven), 3);
	CHECK_STR(WMGetDocumentMetadata(seven, WMDocumentTitle), "Sete");
	CHECK_INT(middleRed(seven, 1), 100);
	CHECK_INT(WMMoveDocumentPage(seven, 1, 0), WMDocumentOK);
	CHECK_INT(WMSaveDocument(seven, cb7, NULL), WMDocumentOK);	/* over the file it reads from */
	WMCloseDocument(seven);

	seven = WMOpenDocument(cb7, WMSextantPlatform(), &status);
	CHECK(seven && WMDocumentPageCount(seven) == 3);
	if (seven) {
		CHECK_INT(middleRed(seven, 0), 100);
		CHECK_INT(WMSaveDocument(seven, cbz, WMFindDocumentFormat("CBZ")), WMDocumentOK);
		WMCloseDocument(seven);
	}
	doc = WMOpenDocument(cbz, WMSextantPlatform(), &status);
	CHECK(doc && WMDocumentPageCount(doc) == 3);
	if (doc) {
		CHECK_INT(middleRed(doc, 0), 100);
		CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentTitle), "Sete");
		WMCloseDocument(doc);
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
	WMDocumentOutlineItem item;
	RImage *images[3];
	unsigned char *png[3];
	size_t size[3];
	WMArchiveWriter *w;
	WMArchive *a;
	WMDocument *doc;
	WMDocumentStatus status;
	int i, info;
	unsigned char *text;
	size_t textSize;

	images[0] = solid(10, 10, 1, 0, 0);
	images[1] = solid(10, 10, 2, 0, 0);
	images[2] = solid(10, 10, 3, 0, 0);
	for (i = 0; i < 3; i++)
		png[i] = RSavePNGToMemory(images[i], &size[i]);
	w = WMCreateArchiveWriter(path, WMArchiveZip, WMSextantPlatform(), NULL);
	/* in the archive out of order; their names say: p2, p10, p100 */
	WMAddArchiveFile(w, "book/p100.png", png[2], size[2], WMArchiveStore, 0);
	WMAddArchiveFile(w, "book/p2.png", png[0], size[0], WMArchiveStore, 0);
	WMAddArchiveFile(w, "readme.txt", "hello", 5, WMArchiveCompress, 0);
	WMAddArchiveFile(w, "book/p10.png", png[1], size[1], WMArchiveStore, 0);
	WMAddArchiveFile(w, "ComicInfo.xml", comicInfo, sizeof(comicInfo) - 1, WMArchiveCompress, 0);
	CHECK_INT(WMFinishArchiveWriter(w), WMArchiveOK);

	doc = WMOpenDocument(path, WMSextantPlatform(), &status);
	CHECK(doc != NULL);
	if (doc == NULL)
		return;
	CHECK_INT(WMDocumentPageCount(doc), 3);
	CHECK_INT(middleRed(doc, 0), 1);
	CHECK_INT(middleRed(doc, 1), 2);
	CHECK_INT(middleRed(doc, 2), 3);
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentTitle), "Foreign");
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentDate), "1999-04");
	/* the outline: the pages with a Bookmark */
	CHECK_INT(WMDocumentOutlineCount(doc), 2);
	CHECK(WMGetDocumentOutlineItem(doc, 1, &item) && strcmp(item.title, "Chapter 1") == 0 && item.page == 2);
	CHECK(item.level == 0 && item.y < 0);
	CHECK(!WMGetDocumentOutlineItem(doc, 2, &item));

	/* the last page (a Story) to the front: its <Page> follows it; readme.txt is kept */
	WMMoveDocumentPage(doc, 2, 0);
	CHECK(WMGetDocumentOutlineItem(doc, 0, &item) && strcmp(item.title, "Chapter 1") == 0 && item.page == 0);
	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	WMCloseDocument(doc);

	a = WMOpenArchive(path, WMSextantPlatform(), NULL);
	CHECK(a != NULL);
	if (a) {
		CHECK(WMFindArchiveEntry(a, "readme.txt") >= 0);
		CHECK(WMFindArchiveEntry(a, "1.png") >= 0);	/* renamed: the old names no longer sort right */
		info = WMFindArchiveEntry(a, "ComicInfo.xml");
		text = info >= 0 ? WMReadArchiveEntry(a, info, &textSize, NULL) : NULL;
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
		WMCloseArchive(a);
	}
	for (i = 0; i < 3; i++) {
		free(png[i]);
		RReleaseImage(images[i]);
	}
	unlink(path);
	free(path);
}

/* the red of the pixel at (x, y) of a page drawn at its own size */
static int redAt(WMDocument *doc, int page, int x, int y)
{
	RImage *image = WMRenderDocumentPage(doc, page, 1.0, NULL);
	int red;

	if (image == NULL)
		return -1;
	red = image->data[((size_t)y * (size_t)image->width + (size_t)x) * 3];
	RReleaseImage(image);
	return red;
}

static void testRotate(void)
{
	char *path = pathIn("turned.cbz");
	WMDocumentStatus status;
	WMDocument *doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), WMSextantPlatform(), &status), *again;
	RImage *halves = RCreateImage(96, 48, 0);
	RColor red = { 250, 0, 0, 255 }, blue = { 0, 0, 250, 255 };
	WMDocumentSize size;

	/* the left half red, the right half blue: 72 x 36 points */
	RClearImage(halves, &blue);
	RFillRectangle(halves, 0, 0, 48, 48, &red);
	CHECK_INT(WMInsertDocumentRImage(doc, 0, halves), WMDocumentOK);
	RReleaseImage(halves);

	/* a quarter turn clockwise: on its side, the left half at the top */
	CHECK_INT(WMRotateDocumentPage(doc, 0, 1), WMDocumentOK);
	CHECK_INT(WMGetDocumentPageSize(doc, 0, &size), WMDocumentOK);
	CHECK(size.width == 36 && size.height == 72);
	CHECK(redAt(doc, 0, 18, 10) == 250 && redAt(doc, 0, 18, 60) == 0);
	CHECK_STR(WMDocumentUndoName(doc), "Turn Page");
	/* saved turned, read back so */
	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	again = WMOpenDocument(path, WMSextantPlatform(), &status);
	CHECK(again != NULL);
	if (again) {
		CHECK_INT(WMGetDocumentPageSize(again, 0, &size), WMDocumentOK);
		CHECK(size.width == 36 && size.height == 72);
		CHECK(redAt(again, 0, 18, 10) == 250 && redAt(again, 0, 18, 60) == 0);
		/* three more quarters: as it first was */
		CHECK_INT(WMRotateDocumentPage(again, 0, -1), WMDocumentOK);
		CHECK_INT(WMGetDocumentPageSize(again, 0, &size), WMDocumentOK);
		CHECK(size.width == 72 && size.height == 36 && redAt(again, 0, 10, 18) == 250);
		WMCloseDocument(again);
	}
	/* half a turn: the left half at the right */
	CHECK_INT(WMRotateDocumentPage(doc, 0, 1), WMDocumentOK);
	CHECK(redAt(doc, 0, 10, 18) == 0 && redAt(doc, 0, 60, 18) == 250);
	CHECK_INT(WMRotateDocumentPage(doc, 9, 1), WMDocumentErrorInvalid);
	WMCloseDocument(doc);

	/* the whole book turned, one edit undone at once: every page on its side */
	doc = threePages(WMFindDocumentFormat("CBZ"));
	CHECK_INT(WMRotateDocument(doc, 1), WMDocumentOK);
	for (int i = 0; i < 3; i++) {
		WMDocumentSize before;

		CHECK_INT(WMGetDocumentPageSize(doc, i, &size), WMDocumentOK);
		WMUndoDocument(doc);
		CHECK_INT(WMGetDocumentPageSize(doc, i, &before), WMDocumentOK);
		CHECK(size.width == before.height && size.height == before.width);
		WMRedoDocument(doc);
	}
	CHECK_STR(WMDocumentUndoName(doc), "Turn Pages");
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK(!WMCanUndoDocument(doc) || strcmp(WMDocumentUndoName(doc), "Insert Page") == 0);
	WMCloseDocument(doc);
	unlink(path);
	free(path);
}

static void testUndo(void)
{
	char *path = pathIn("undo.cbz");
	WMDocument *doc = threePages(WMFindDocumentFormat("CBZ"));
	WMDocumentStatus status;

	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	WMCloseDocument(doc);
	doc = WMOpenDocument(path, WMSextantPlatform(), &status);
	if (doc == NULL) {
		CHECK(0);
		return;
	}
	CHECK(!WMIsDocumentModified(doc) && !WMCanUndoDocument(doc) && WMDocumentUndoName(doc) == NULL);

	/* a page removed and brought back as it was */
	CHECK_INT(WMRemoveDocumentPage(doc, 1), WMDocumentOK);
	CHECK(WMIsDocumentModified(doc) && WMDocumentPageCount(doc) == 2);
	CHECK_STR(WMDocumentUndoName(doc), "Remove Page");
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK_INT(WMDocumentPageCount(doc), 3);
	CHECK_INT(middleRed(doc, 1), 100);
	CHECK(!WMIsDocumentModified(doc));	/* as saved again */
	CHECK(WMCanRedoDocument(doc) && strcmp(WMDocumentRedoName(doc), "Remove Page") == 0);
	CHECK_INT(WMRedoDocument(doc), WMDocumentOK);
	CHECK_INT(WMDocumentPageCount(doc), 2);
	CHECK_INT(middleRed(doc, 1), 10);
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);

	/* moves, metadata, an insert: undone the last first */
	CHECK_INT(WMMoveDocumentPage(doc, 0, 2), WMDocumentOK);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentTitle, "Before"), WMDocumentOK);
	CHECK_INT(WMSetDocumentMetadata(doc, WMDocumentTitle, "After"), WMDocumentOK);
	{
		RImage *dark = solid(8, 8, 33, 0, 0);

		CHECK_INT(WMInsertDocumentRImage(doc, 0, dark), WMDocumentOK);
		RReleaseImage(dark);
	}
	CHECK_INT(WMDocumentPageCount(doc), 4);
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK_INT(WMDocumentPageCount(doc), 3);
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentTitle), "Before");
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK(WMGetDocumentMetadata(doc, WMDocumentTitle) == NULL);
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK_INT(middleRed(doc, 0), 200);
	CHECK(!WMIsDocumentModified(doc));
	/* redone: the insert too */
	while (WMCanRedoDocument(doc))
		CHECK_INT(WMRedoDocument(doc), WMDocumentOK);
	CHECK_INT(WMDocumentPageCount(doc), 4);
	CHECK_INT(middleRed(doc, 0), 33);
	CHECK_STR(WMGetDocumentMetadata(doc, WMDocumentTitle), "After");
	/* a new edit after an undo: nothing to redo any more */
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK_INT(WMRemoveDocumentPage(doc, 0), WMDocumentOK);
	CHECK(!WMCanRedoDocument(doc));
	CHECK_INT(WMRedoDocument(doc), WMDocumentErrorInvalid);
	/* saved: unmodified; an undo past the save: modified */
	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	CHECK(!WMIsDocumentModified(doc));
	CHECK_INT(WMUndoDocument(doc), WMDocumentOK);
	CHECK(WMIsDocumentModified(doc));
	WMCloseDocument(doc);
	unlink(path);
	free(path);
}

/* the platform's turns, counted: the engine asks it, never decodes a picture itself */
static int turnsAsked;

static unsigned char *countedTurn(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				  size_t *outSize)
{
	const SXPlatform *wings = WMSextantPlatform();

	(void)data;
	turnsAsked++;
	return wings->turnImage(wings->data, bytes, size, quarterTurns, outSize);
}

static void testPicturesByPlatform(void)
{
	const SXPlatform *wings = WMSextantPlatform();
	SXPlatform counted = *wings, archivesOnly = { .inflate = wings->inflate, .deflate = wings->deflate,
						      .crc32 = wings->crc32, .data = wings->data };
	char *path = pathIn("platform.cbz");
	WMDocumentStatus status;
	WMDocument *doc, *again;
	RImage *red = solid(40, 20, 200, 0, 0);
	WMDocumentSize size;

	counted.turnImage = countedTurn;
	doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), &counted, &status);
	CHECK_INT(WMInsertDocumentRImage(doc, 0, red), WMDocumentOK);
	/* a page turned is turned by the platform when it is saved */
	CHECK_INT(WMRotateDocumentPage(doc, 0, 1), WMDocumentOK);
	CHECK_INT(turnsAsked, 0);
	CHECK_INT(WMSaveDocument(doc, path, NULL), WMDocumentOK);
	CHECK_INT(turnsAsked, 1);
	WMCloseDocument(doc);

	/* without the platform's pictures: no archive is a book, no picture is a page, none is turned */
	CHECK(WMOpenDocument(path, &archivesOnly, &status) == NULL);
	CHECK_INT(status, WMDocumentErrorFormat);
	doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), &archivesOnly, &status);
	CHECK_INT(WMInsertDocumentRImage(doc, 0, red), WMDocumentErrorUnsupported);
	WMCloseDocument(doc);
	/* told and measured, not turned */
	archivesOnly.imageFormat = wings->imageFormat;
	archivesOnly.imageSize = wings->imageSize;
	again = WMOpenDocument(path, &archivesOnly, &status);
	CHECK(again != NULL);
	if (again) {
		CHECK_INT(WMGetDocumentPageSize(again, 0, &size), WMDocumentOK);
		CHECK(size.width == 15 && size.height == 30);
		CHECK_INT(WMRotateDocumentPage(again, 0, 1), WMDocumentErrorUnsupported);
		WMCloseDocument(again);
	}
	RReleaseImage(red);
	unlink(path);
	free(path);
}

static void testNotADocument(void)
{
	char *path = pathIn("plain.txt"), *zip = pathIn("nopictures.zip");
	FILE *f = fopen(path, "w");
	WMArchiveWriter *w;
	WMDocumentStatus status;

	fputs("just text\n", f);
	fclose(f);
	CHECK(WMOpenDocument(path, WMSextantPlatform(), &status) == NULL);
	CHECK_INT(status, WMDocumentErrorFormat);
	CHECK(WMOpenDocument("/nonexistent/file.cbz", WMSextantPlatform(), &status) == NULL);
	CHECK_INT(status, WMDocumentErrorOpen);
	/* a ZIP without pictures is no comic book */
	w = WMCreateArchiveWriter(zip, WMArchiveZip, WMSextantPlatform(), NULL);
	WMAddArchiveFile(w, "a.txt", "a", 1, WMArchiveStore, 0);
	WMFinishArchiveWriter(w);
	CHECK(WMOpenDocument(zip, WMSextantPlatform(), &status) == NULL);
	CHECK_INT(status, WMDocumentErrorFormat);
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
