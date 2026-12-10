/*
 * test_quill.c -- Quill by its public API alone, on the test platform of its tree
 *
 * The formats, a book made, drawn, saved in the three archives and read
 * back, its metadata, pages turned, undo, the archives themselves, and
 * what is refused without a platform. The pictures are the test
 * platform's (testplatform.h); the pixels and the real platform are
 * libwings' tests (test_document, test_archive).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "testplatform.h"

#include <Quill/QLArchive.h>
#include <Quill/Quill.h>
#include <Quill/QLThumbnail.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NEAR(a, b) (fabs((a) - (b)) < 1e-6)
/* a picture's pixel is a CSS pixel: 3/4 of a point */
#define POINTS(pixels) ((pixels) * 72.0 / 96.0)

static char directory[] = "/tmp/test_quill.XXXXXX";

static char *pathIn(const char *name)
{
	size_t n = strlen(directory) + strlen(name) + 2;
	char *path = malloc(n);

	snprintf(path, n, "%s/%s", directory, name);
	return path;
}

static QLDocumentStatus insertPicture(QLDocument *doc, int at, int width, int height, unsigned char color)
{
	unsigned char *picture = testPicture(width, height, color);
	QLDocumentStatus status = QLInsertDocumentImage(doc, at, picture, TPIC_SIZE);

	free(picture);
	return status;
}

/* a book of three pages: 40 x 20, 20 x 40, 10 x 10 pixels */
static QLDocument *threePages(const char *format)
{
	QLDocumentStatus status;
	QLDocument *doc = QLCreateDocument(QLFindDocumentFormat(format), &testPlatform, &status);

	CHECK_INT(status, QLDocumentOK);
	CHECK_INT(insertPicture(doc, 0, 40, 20, 1), QLDocumentOK);
	CHECK_INT(insertPicture(doc, 1, 20, 40, 2), QLDocumentOK);
	CHECK_INT(insertPicture(doc, 2, 10, 10, 3), QLDocumentOK);
	return doc;
}

static void testFormats(void)
{
	const QLDocumentFormat *cbz = QLFindDocumentFormat("cbz");

	CHECK(QLDocumentFormatCount() >= 3);
	CHECK(cbz != NULL && QLDocumentFormatAt(0) != NULL);
	CHECK_STR(QLDocumentFormatName(cbz), "CBZ");
	CHECK_STR(QLDocumentFormatExtensions(cbz)[0], "cbz");
	CHECK(QLDocumentFormatForFileName("a/b.cbt") == QLFindDocumentFormat("CBT"));
	CHECK(QLDocumentFormatForMimeType(QLDocumentFormatMimeType(cbz)) == cbz);
	CHECK(QLDocumentFormatCapabilities(cbz) & QLDocumentCanWrite);
	CHECK(QLDocumentFormatHasField(cbz, QLDocumentTitle));
	CHECK(QLFindDocumentFormat("nothing") == NULL);
	CHECK_STR(QLDocumentStatusString(QLDocumentErrorFormat), "The file is not a document of a known format");
}

/* the device a page is drawn on: it counts the images */
typedef struct {
	SXDevice device;
	int images;
} CountingDevice;

static void countImage(SXDevice *device, SXImage *image, SXMatrix placement, double alpha, SXBlendMode blend)
{
	(void)image;
	(void)placement;
	(void)alpha;
	(void)blend;
	((CountingDevice *)device)->images++;
}

static const SXDeviceOps countingOps = { .drawImage = countImage };

static void testDraw(void)
{
	QLDocument *doc = threePages("CBZ");
	CountingDevice device = { { &countingOps, { 1, 0, 0, 1, 0, 0 } }, 0 };
	QLDocumentSize size;
	SXText *text;
	SXLinks *links;
	QLDocumentStatus status;

	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(NEAR(size.width, POINTS(40)) && NEAR(size.height, POINTS(20)));
	CHECK_INT(QLGetDocumentPageSize(doc, 3, &size), QLDocumentErrorInvalid);
	/* a page of a picture: one image */
	CHECK_INT(QLDrawDocumentPage(doc, 1, &device.device), QLDocumentOK);
	CHECK_INT(device.images, 1);
	CHECK_INT(QLDrawDocumentPage(doc, 9, &device.device), QLDocumentErrorInvalid);
	/* no text, no links */
	text = QLGetDocumentPageText(doc, 0, &status);
	CHECK(text != NULL && status == QLDocumentOK);
	CHECK_STR(text ? SXTextString(text) : NULL, "");
	SXFreeText(text);
	links = QLGetDocumentPageLinks(doc, 0, &status);
	CHECK(links != NULL && SXLinkCount(links) == 0);
	SXFreeLinks(links);
	QLCloseDocument(doc);
}

/* pages into pixels: a page of a picture at one pixel a CSS pixel is that picture */
static void testRender(void)
{
	QLDocument *doc = threePages("CBZ");
	QLDocumentStatus status;
	unsigned char *rgba;
	int width = 0, height = 0;

	rgba = QLRenderDocumentPage(doc, 0, 96.0 / 72.0, &width, &height, &status);
	CHECK(rgba != NULL && status == QLDocumentOK);
	CHECK_INT(width, 40);
	CHECK_INT(height, 20);
	if (rgba) {
		CHECK_INT(rgba[0], 1);
		CHECK_INT(rgba[4 * (40 * 20 - 1)], 1);
		CHECK_INT(rgba[3], 255);
	}
	free(rgba);
	/* as large as fits: 20 x 40 into 10 x 10 is 5 x 10 */
	rgba = QLRenderDocumentPageToFit(doc, 1, 10, 10, &width, &height, &status);
	CHECK(rgba != NULL && status == QLDocumentOK);
	CHECK_INT(width, 5);
	CHECK_INT(height, 10);
	if (rgba)
		CHECK_INT(rgba[0], 2);
	free(rgba);
	CHECK(QLRenderDocumentPage(doc, 7, 1, &width, &height, &status) == NULL);
	CHECK_INT(status, QLDocumentErrorInvalid);
	CHECK(QLRenderDocumentPage(doc, 0, 0, &width, &height, &status) == NULL);
	CHECK_INT(status, QLDocumentErrorInvalid);
	QLCloseDocument(doc);
}

/* the thumbnail of a document file: its first page as large as fits */
static void testThumbnail(void)
{
	QLDocument *doc = threePages("CBZ");
	char *path = pathIn("thumbnail.cbz");
	unsigned char *rgba;
	int width = 0, height = 0;

	CHECK_INT(QLSaveDocument(doc, path, QLFindDocumentFormat("CBZ")), QLDocumentOK);
	QLCloseDocument(doc);
	CHECK(QLReadsDocumentFile(path, NULL));
	CHECK(QLReadsDocumentFile("no name", QLDocumentFormatMimeType(QLFindDocumentFormat("CBT"))));
	CHECK(!QLReadsDocumentFile("notes.txt", "text/plain"));
	rgba = QLDocumentThumbnail(path, 10, &testPlatform, &width, &height);
	CHECK(rgba != NULL);
	CHECK_INT(width, 10);
	CHECK_INT(height, 5);
	if (rgba)
		CHECK_INT(rgba[0], 1);
	free(rgba);
	CHECK(QLDocumentThumbnail(path, 0, &testPlatform, &width, &height) == NULL);
	unlink(path);
	CHECK(QLDocumentThumbnail(path, 10, &testPlatform, &width, &height) == NULL);
	free(path);
}

static void testSaveAndReopen(void)
{
	const char *formats[] = { "CBZ", "CBT", "CB7" };

	for (int i = 0; i < 3; i++) {
		char name[32];
		char *path;
		QLDocument *doc = threePages(formats[i]), *again;
		QLDocumentStatus status;
		QLDocumentSize size;

		snprintf(name, sizeof(name), "book.%s", QLDocumentFormatExtensions(QLFindDocumentFormat(formats[i]))[0]);
		path = pathIn(name);
		CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentTitle, "A title"), QLDocumentOK);
		CHECK_INT(QLSetDocumentMetadata(doc, QLDocumentAuthor, "Someone"), QLDocumentOK);
		CHECK(QLIsDocumentModified(doc));
		CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
		CHECK(!QLIsDocumentModified(doc));
		CHECK_STR(QLGetDocumentPath(doc), path);
		QLCloseDocument(doc);

		again = QLOpenDocument(path, &testPlatform, &status);
		CHECK_INT(status, QLDocumentOK);
		CHECK(again != NULL);
		if (again) {
			CHECK(QLGetDocumentFormat(again) == QLFindDocumentFormat(formats[i]));
			CHECK_INT(QLDocumentPageCount(again), 3);
			CHECK_STR(QLGetDocumentMetadata(again, QLDocumentTitle), "A title");
			CHECK_STR(QLGetDocumentMetadata(again, QLDocumentAuthor), "Someone");
			CHECK_INT(QLGetDocumentPageSize(again, 1, &size), QLDocumentOK);
			CHECK(NEAR(size.width, POINTS(20)) && NEAR(size.height, POINTS(40)));
			QLCloseDocument(again);
		}
		unlink(path);
		free(path);
	}
}

static void testRotate(void)
{
	char *path = pathIn("turned.cbz");
	QLDocument *doc = threePages("CBZ"), *again;
	QLDocumentStatus status;
	QLDocumentSize size;

	testTurns = 0;
	CHECK_INT(QLRotateDocumentPage(doc, 0, 1), QLDocumentOK);
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(NEAR(size.width, POINTS(20)) && NEAR(size.height, POINTS(40)));
	CHECK_STR(QLDocumentUndoName(doc), "Turn Page");
	/* turned by the platform when saved, and read back turned */
	CHECK_INT(testTurns, 0);
	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	CHECK_INT(testTurns, 1);
	again = QLOpenDocument(path, &testPlatform, &status);
	CHECK(again != NULL);
	if (again) {
		CHECK_INT(QLGetDocumentPageSize(again, 0, &size), QLDocumentOK);
		CHECK(NEAR(size.width, POINTS(20)) && NEAR(size.height, POINTS(40)));
		QLCloseDocument(again);
	}
	/* the whole book: one edit */
	CHECK_INT(QLRotateDocument(doc, -1), QLDocumentOK);
	CHECK_STR(QLDocumentUndoName(doc), "Turn Pages");
	QLCloseDocument(doc);
	unlink(path);
	free(path);
}

static void testUndo(void)
{
	QLDocument *doc = threePages("CBZ");
	QLDocumentSize size;

	CHECK_INT(QLRemoveDocumentPage(doc, 0), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 2);
	CHECK_STR(QLDocumentUndoName(doc), "Remove Page");
	CHECK_INT(QLUndoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 3);
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(NEAR(size.width, POINTS(40)));
	CHECK(QLCanRedoDocument(doc));
	CHECK_STR(QLDocumentRedoName(doc), "Remove Page");
	CHECK_INT(QLRedoDocument(doc), QLDocumentOK);
	CHECK_INT(QLDocumentPageCount(doc), 2);
	CHECK_INT(QLMoveDocumentPage(doc, 1, 0), QLDocumentOK);
	CHECK_INT(QLGetDocumentPageSize(doc, 0, &size), QLDocumentOK);
	CHECK(NEAR(size.width, POINTS(10)));
	CHECK_STR(QLDocumentUndoName(doc), "Move Page");
	QLCloseDocument(doc);
}

static void testArchives(void)
{
	char *path = pathIn("plain.zip");
	QLArchiveStatus status;
	QLArchiveWriter *w = QLCreateArchiveWriter(path, QLArchiveZip, &testPlatform, &status);
	QLArchive *a;
	unsigned char *bytes;
	size_t size;
	int i;

	CHECK(w != NULL);
	if (w == NULL) {
		free(path);
		return;
	}
	CHECK_INT(QLAddArchiveDirectory(w, "folder/", (time_t)-1), QLArchiveOK);
	/* compression asked, none on this platform: stored */
	CHECK_INT(QLAddArchiveFile(w, "folder/a.txt", "hello", 5, QLArchiveCompress, (time_t)-1), QLArchiveOK);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);
	a = QLOpenArchive(path, &testPlatform, &status);
	CHECK(a != NULL);
	if (a) {
		CHECK_INT(QLGetArchiveFormat(a), QLArchiveZip);
		CHECK_INT(QLArchiveEntryCount(a), 2);
		i = QLFindArchiveEntry(a, "folder/a.txt");
		CHECK(i >= 0);
		bytes = QLReadArchiveEntry(a, i, &size, &status);
		CHECK(bytes != NULL && size == 5 && memcmp(bytes, "hello", 5) == 0);
		CHECK(QLGetArchiveEntry(a, i)->storedSize == 5);
		free(bytes);
		QLCloseArchive(a);
	}
	/* ZIP needs the platform's CRC-32 */
	CHECK(QLOpenArchive(path, NULL, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorUnsupported);
	CHECK_STR(QLArchiveFormatName(QLArchiveTar), "tar");
	unlink(path);
	free(path);
}

static void testWithoutPlatform(void)
{
	char *path = pathIn("noplatform.cbt");
	QLDocumentStatus status;
	QLDocument *doc = threePages("CBT");
	SXPlatform noPictures = { .crc32 = testCrc32 };

	CHECK_INT(QLSaveDocument(doc, path, NULL), QLDocumentOK);
	QLCloseDocument(doc);
	/* no picture told: no archive is a book */
	CHECK(QLOpenDocument(path, NULL, &status) == NULL);
	CHECK_INT(status, QLDocumentErrorFormat);
	CHECK(QLOpenDocument(path, &noPictures, &status) == NULL);
	doc = QLCreateDocument(QLFindDocumentFormat("CBT"), NULL, &status);
	CHECK(doc != NULL);
	if (doc) {
		CHECK_INT(insertPicture(doc, 0, 4, 4, 0), QLDocumentErrorUnsupported);
		QLCloseDocument(doc);
	}
	unlink(path);
	free(path);
}

int main(void)
{
	if (mkdtemp(directory) == NULL)
		return 1;
	RUN(testFormats);
	RUN(testDraw);
	RUN(testRender);
	RUN(testThumbnail);
	RUN(testSaveAndReopen);
	RUN(testRotate);
	RUN(testUndo);
	RUN(testArchives);
	RUN(testWithoutPlatform);
	rmdir(directory);
	return testsDone();
}
