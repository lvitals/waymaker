/*
 * test_documentview.c -- the document view of docview (documentview.c), on the headless backend
 *
 * A comic book of pages of one colour each is shown, so what the view
 * paints is told by the colour of a pixel. The file is replaced on disk
 * the way editors save (a new file renamed onto it) and the folder's
 * changes read: the view opens it again, or only tells when the document
 * has changes of its own.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"

#include "documentview.h"
#include "platform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VIEW_WIDTH 400
#define VIEW_HEIGHT 300
#define PAGE_GAP 12		/* the view's gap around pages */
#define RED 0xc80000UL
#define GREEN 0x00c800UL

static char directory[] = "/tmp/test_documentview.XXXXXX";
static WMWindow *win;
static DocumentView *view;
static int told[DocumentViewFileChanged + 1];

static char *pathIn(const char *name)
{
	return wstrprintf("%s/%s", directory, name);
}

/* the changes of the folders watched, read: they are ready once the file is written */
static void readFolderChanges(void)
{
	while (WHandleEvents(50))
		;
}

static void action(DocumentView *v, DocumentViewEvent event, void *data)
{
	(void)v;
	(void)data;
	told[event]++;
}

static RImage *solid(unsigned width, unsigned height, unsigned char r, unsigned char g, unsigned char b)
{
	RImage *image = RCreateImage(width, height, 0);
	RColor color = { r, g, b, 255 };

	RClearImage(image, &color);
	return image;
}

/* a book of count pages, each 300 x 400 pixels: red, then green, alternating; saved at path */
static void writeBook(const char *path, int count)
{
	QLDocument *doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), WingsPlatform(NULL), NULL);
	RImage *red = solid(300, 400, 0xc8, 0, 0), *green = solid(300, 400, 0, 0xc8, 0);
	char *temporary = wstrprintf("%s.new", path);

	for (int i = 0; i < count; i++)
		InsertDocumentRImage(doc, i, i % 2 ? green : red);
	CHECK_INT(QLSaveDocument(doc, temporary, NULL), QLDocumentOK);
	/* as editors save: a new file renamed onto the old one */
	CHECK(rename(temporary, path) == 0);
	QLCloseDocument(doc);
	RReleaseImage(red);
	RReleaseImage(green);
	wfree(temporary);
}

static void openView(const char *path)
{
	win = WMCreateWindow(tScreen, "test");
	WMResizeWidget(win, VIEW_WIDTH, VIEW_HEIGHT);
	view = CreateDocumentView(win);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	SetDocumentViewAction(view, action, NULL);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	SetDocumentViewDocument(view, QLOpenDocument(path, WingsPlatform(NULL), NULL));
	WMFlushScreen(tScreen);
	memset(told, 0, sizeof(told));
}

static void closeView(void)
{
	WMDestroyWidget(win);
	win = NULL;
	view = NULL;
}

static void testLayout(void)
{
	char *path = pathIn("layout.cbz");
	int page;
	double x, y, zoom;

	writeBook(path, 3);
	openView(path);
	CHECK(GetDocumentViewDocument(view) != NULL);
	CHECK(GetDocumentViewFit(view) == DocumentViewFitWidth);
	/* fitted: the widest page as wide as the view's width less the gaps (less the scroller) */
	zoom = GetDocumentViewZoom(view);
	CHECK(zoom > 0 && 300 * zoom <= VIEW_WIDTH - 2 * PAGE_GAP + 1 && 300 * zoom > 0.5 * VIEW_WIDTH);
	CHECK_INT(GetDocumentViewPage(view), 0);
	/* the first page is red, the background around it is not */
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 20) == RED);
	CHECK(tPixel(view, 2, 2) != RED);
	/* a point of the view on the page: its points (300 pixels are 225 points) */
	CHECK(DocumentViewPagePoint(view, VIEW_WIDTH / 2, PAGE_GAP + 10, &page, &x, &y));
	CHECK_INT(page, 0);
	CHECK(fabs(x - 112.5) < 3 && y >= 0 && y < 10);
	CHECK(!DocumentViewPagePoint(view, 1, 1, &page, &x, &y));

	/* to the second page: green in sight, the program told */
	ShowDocumentViewPage(view, 1);
	CHECK_INT(GetDocumentViewPage(view), 1);
	CHECK(told[DocumentViewPageChanged] > 0);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT / 2) == GREEN);

	/* a zoom of its own: no longer fitted, the page in the middle kept */
	SetDocumentViewZoom(view, 0.5);
	CHECK(GetDocumentViewFit(view) == DocumentViewFitNone);
	CHECK(GetDocumentViewZoom(view) == 0.5);
	CHECK(told[DocumentViewZoomChanged] > 0);
	CHECK_INT(GetDocumentViewPage(view), 1);
	SetDocumentViewZoom(view, 1000);
	CHECK(GetDocumentViewZoom(view) == DocumentViewMaxZoom);
	SetDocumentViewFit(view, DocumentViewFitWidth);
	CHECK(fabs(GetDocumentViewZoom(view) - zoom) < 1e-9);
	/* a whole page: the view is wider than tall, so the height decides; the page in the middle at the top */
	ShowDocumentViewPage(view, 1);
	SetDocumentViewFit(view, DocumentViewFitPage);
	CHECK(GetDocumentViewZoom(view) < zoom);
	CHECK(400 * GetDocumentViewZoom(view) <= VIEW_HEIGHT - 2 * PAGE_GAP + 1);
	CHECK_INT(GetDocumentViewPage(view), 1);
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT - PAGE_GAP - 3) == GREEN);
	/* the window resized: still a whole page */
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT / 2);
	CHECK(400 * GetDocumentViewZoom(view) <= VIEW_HEIGHT / 2 - 2 * PAGE_GAP + 1);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	SetDocumentViewFit(view, DocumentViewFitWidth);

	/* keys, with the focus: End to the last page, Home back */
	WMSetFocusToWidget(view);
	tKey(win, WK_End, NULL, 0);
	CHECK_INT(GetDocumentViewPage(view), 2);
	tKey(win, WK_Home, NULL, 0);
	CHECK_INT(GetDocumentViewPage(view), 0);
	tKey(win, WK_Page_Down, NULL, 0);
	CHECK(GetDocumentViewPage(view) >= 0);

	/* pictures have no text: nothing found, nothing selected */
	CHECK(!FindInDocumentView(view, "anything", 0));
	tDrag(view, VIEW_WIDTH / 2 - 40, PAGE_GAP + 20, VIEW_WIDTH / 2 + 40, PAGE_GAP + 80);
	CHECK(GetDocumentViewSelection(view) == NULL);
	closeView();
	unlink(path);
	wfree(path);
}

static void testReload(void)
{
	char *path = pathIn("reload.cbz");
	QLDocument *before;

	writeBook(path, 2);
	openView(path);
	before = GetDocumentViewDocument(view);
	ShowDocumentViewPage(view, 1);

	/* replaced on disk: opened again, the page kept */
	writeBook(path, 4);
	readFolderChanges();
	CHECK(told[DocumentViewReloaded] == 1);
	CHECK(GetDocumentViewDocument(view) != before);
	CHECK_INT(QLDocumentPageCount(GetDocumentViewDocument(view)), 4);
	CHECK_INT(GetDocumentViewPage(view), 1);

	/* the program's own save: no reload */
	memset(told, 0, sizeof(told));
	CHECK_INT(QLRemoveDocumentPage(GetDocumentViewDocument(view), 3), QLDocumentOK);
	CHECK_INT(QLSaveDocument(GetDocumentViewDocument(view), path, NULL), QLDocumentOK);
	DocumentViewDocumentChanged(view);
	readFolderChanges();
	CHECK_INT(told[DocumentViewReloaded], 0);
	CHECK_INT(QLDocumentPageCount(GetDocumentViewDocument(view)), 3);

	/* changes of its own not saved: only told */
	before = GetDocumentViewDocument(view);
	CHECK_INT(QLRemoveDocumentPage(before, 2), QLDocumentOK);
	DocumentViewDocumentChanged(view);
	writeBook(path, 5);
	readFolderChanges();
	CHECK_INT(told[DocumentViewReloaded], 0);
	CHECK_INT(told[DocumentViewFileChanged], 1);
	CHECK(GetDocumentViewDocument(view) == before);
	CHECK_INT(QLDocumentPageCount(before), 2);
	closeView();
	unlink(path);
	wfree(path);
}

/* pages of different sizes (a cover scanned at twice the size of the others): each fitted on its own */
static void testPagesOfSizes(void)
{
	char *path = pathIn("sizes.cbz"), *temporary = pathIn("sizes.new.cbz");
	QLDocument *doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), WingsPlatform(NULL), NULL);
	RImage *cover = solid(600, 800, 0xc8, 0, 0), *page = solid(300, 400, 0, 0xc8, 0);
	double zoom;

	InsertDocumentRImage(doc, 0, cover);
	InsertDocumentRImage(doc, 1, page);
	CHECK_INT(QLSaveDocument(doc, temporary, NULL), QLDocumentOK);
	CHECK(rename(temporary, path) == 0);
	QLCloseDocument(doc);
	RReleaseImage(cover);
	RReleaseImage(page);
	openView(path);
	zoom = GetDocumentViewZoom(view);
	/* the second page as wide as the cover: green at both sides of the view, near the gaps */
	ShowDocumentViewPage(view, 1);
	CHECK(fabs(GetDocumentViewZoom(view) - 2 * zoom) < 1e-6);
	CHECK(tPixel(view, PAGE_GAP + 3, VIEW_HEIGHT / 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2 + 100, VIEW_HEIGHT / 2) == GREEN);
	/* a whole page: the second one fills the height too */
	SetDocumentViewFit(view, DocumentViewFitPage);
	CHECK_INT(GetDocumentViewPage(view), 1);
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT - PAGE_GAP - 3) == GREEN);
	/* a zoom of its own: every page at it, the cover twice as wide again */
	SetDocumentViewZoom(view, 0.5);
	CHECK(GetDocumentViewZoom(view) == 0.5);
	closeView();
	unlink(path);
	wfree(path);
	wfree(temporary);
}

static void testNoDocument(void)
{
	char *path = pathIn("none.cbz");

	writeBook(path, 1);
	openView(path);
	SetDocumentViewDocument(view, NULL);
	CHECK(GetDocumentViewDocument(view) == NULL);
	CHECK_INT(GetDocumentViewPage(view), 0);
	ShowDocumentViewPage(view, 3);
	CHECK(!FindInDocumentView(view, "x", 0));
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT / 2) != RED);
	closeView();
	unlink(path);
	wfree(path);
}

int main(void)
{
	if (mkdtemp(directory) == NULL)
		return 1;
	tOpenScreen();
	RUN(testLayout);
	RUN(testReload);
	RUN(testPagesOfSizes);
	RUN(testNoDocument);
	tCloseScreen();
	rmdir(directory);
	return testsDone();
}
