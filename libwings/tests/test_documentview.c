/*
 * test_documentview.c -- WMDocumentView (wdocumentview.c), on the headless backend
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
#include "WINGsP.h"

#include <WINGs/WDocumentView.h>
#include <WINGs/WEngines.h>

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
static WMDocumentView *view;
static int told[WMDocumentViewFileChanged + 1];

static char *pathIn(const char *name)
{
	return wstrprintf("%s/%s", directory, name);
}

static void action(WMDocumentView *v, WMDocumentViewEvent event, void *data)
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
	WMDocument *doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), WMSextantPlatform(), NULL);
	RImage *red = solid(300, 400, 0xc8, 0, 0), *green = solid(300, 400, 0, 0xc8, 0);
	char *temporary = wstrprintf("%s.new", path);

	for (int i = 0; i < count; i++)
		WMInsertDocumentRImage(doc, i, i % 2 ? green : red);
	CHECK_INT(WMSaveDocument(doc, temporary, NULL), WMDocumentOK);
	/* as editors save: a new file renamed onto the old one */
	CHECK(rename(temporary, path) == 0);
	WMCloseDocument(doc);
	RReleaseImage(red);
	RReleaseImage(green);
	wfree(temporary);
}

static void openView(const char *path)
{
	win = WMCreateWindow(tScreen, "test");
	WMResizeWidget(win, VIEW_WIDTH, VIEW_HEIGHT);
	view = WMCreateDocumentView(win);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	WMSetDocumentViewAction(view, action, NULL);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetDocumentViewDocument(view, WMOpenDocument(path, WMSextantPlatform(), NULL));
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
	CHECK(WMGetDocumentViewDocument(view) != NULL);
	CHECK(WMGetDocumentViewFit(view) == WMDocumentViewFitWidth);
	/* fitted: the widest page as wide as the view's width less the gaps (less the scroller) */
	zoom = WMGetDocumentViewZoom(view);
	CHECK(zoom > 0 && 300 * zoom <= VIEW_WIDTH - 2 * PAGE_GAP + 1 && 300 * zoom > 0.5 * VIEW_WIDTH);
	CHECK_INT(WMGetDocumentViewPage(view), 0);
	/* the first page is red, the background around it is not */
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 20) == RED);
	CHECK(tPixel(view, 2, 2) != RED);
	/* a point of the view on the page: its points (300 pixels are 225 points) */
	CHECK(WMDocumentViewPagePoint(view, VIEW_WIDTH / 2, PAGE_GAP + 10, &page, &x, &y));
	CHECK_INT(page, 0);
	CHECK(fabs(x - 112.5) < 3 && y >= 0 && y < 10);
	CHECK(!WMDocumentViewPagePoint(view, 1, 1, &page, &x, &y));

	/* to the second page: green in sight, the program told */
	WMShowDocumentViewPage(view, 1);
	CHECK_INT(WMGetDocumentViewPage(view), 1);
	CHECK(told[WMDocumentViewPageChanged] > 0);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT / 2) == GREEN);

	/* a zoom of its own: no longer fitted, the page in the middle kept */
	WMSetDocumentViewZoom(view, 0.5);
	CHECK(WMGetDocumentViewFit(view) == WMDocumentViewFitNone);
	CHECK(WMGetDocumentViewZoom(view) == 0.5);
	CHECK(told[WMDocumentViewZoomChanged] > 0);
	CHECK_INT(WMGetDocumentViewPage(view), 1);
	WMSetDocumentViewZoom(view, 1000);
	CHECK(WMGetDocumentViewZoom(view) == WMDocumentViewMaxZoom);
	WMSetDocumentViewFit(view, WMDocumentViewFitWidth);
	CHECK(fabs(WMGetDocumentViewZoom(view) - zoom) < 1e-9);
	/* a whole page: the view is wider than tall, so the height decides; the page in the middle at the top */
	WMShowDocumentViewPage(view, 1);
	WMSetDocumentViewFit(view, WMDocumentViewFitPage);
	CHECK(WMGetDocumentViewZoom(view) < zoom);
	CHECK(400 * WMGetDocumentViewZoom(view) <= VIEW_HEIGHT - 2 * PAGE_GAP + 1);
	CHECK_INT(WMGetDocumentViewPage(view), 1);
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT - PAGE_GAP - 3) == GREEN);
	/* the window resized: still a whole page */
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT / 2);
	CHECK(400 * WMGetDocumentViewZoom(view) <= VIEW_HEIGHT / 2 - 2 * PAGE_GAP + 1);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	WMSetDocumentViewFit(view, WMDocumentViewFitWidth);

	/* keys, with the focus: End to the last page, Home back */
	WMSetFocusToWidget(view);
	tKey(win, WK_End, NULL, 0);
	CHECK_INT(WMGetDocumentViewPage(view), 2);
	tKey(win, WK_Home, NULL, 0);
	CHECK_INT(WMGetDocumentViewPage(view), 0);
	tKey(win, WK_Page_Down, NULL, 0);
	CHECK(WMGetDocumentViewPage(view) >= 0);

	/* pictures have no text: nothing found, nothing selected */
	CHECK(!WMFindInDocumentView(view, "anything", 0));
	tDrag(view, VIEW_WIDTH / 2 - 40, PAGE_GAP + 20, VIEW_WIDTH / 2 + 40, PAGE_GAP + 80);
	CHECK(WMGetDocumentViewSelection(view) == NULL);
	closeView();
	unlink(path);
	wfree(path);
}

static void testReload(void)
{
	char *path = pathIn("reload.cbz");
	WMDocument *before;

	writeBook(path, 2);
	openView(path);
	before = WMGetDocumentViewDocument(view);
	WMShowDocumentViewPage(view, 1);

	/* replaced on disk: opened again, the page kept */
	writeBook(path, 4);
	W_ReadFolderChanges();
	CHECK(told[WMDocumentViewReloaded] == 1);
	CHECK(WMGetDocumentViewDocument(view) != before);
	CHECK_INT(WMDocumentPageCount(WMGetDocumentViewDocument(view)), 4);
	CHECK_INT(WMGetDocumentViewPage(view), 1);

	/* the program's own save: no reload */
	memset(told, 0, sizeof(told));
	CHECK_INT(WMRemoveDocumentPage(WMGetDocumentViewDocument(view), 3), WMDocumentOK);
	CHECK_INT(WMSaveDocument(WMGetDocumentViewDocument(view), path, NULL), WMDocumentOK);
	WMDocumentViewDocumentChanged(view);
	W_ReadFolderChanges();
	CHECK_INT(told[WMDocumentViewReloaded], 0);
	CHECK_INT(WMDocumentPageCount(WMGetDocumentViewDocument(view)), 3);

	/* changes of its own not saved: only told */
	before = WMGetDocumentViewDocument(view);
	CHECK_INT(WMRemoveDocumentPage(before, 2), WMDocumentOK);
	WMDocumentViewDocumentChanged(view);
	writeBook(path, 5);
	W_ReadFolderChanges();
	CHECK_INT(told[WMDocumentViewReloaded], 0);
	CHECK_INT(told[WMDocumentViewFileChanged], 1);
	CHECK(WMGetDocumentViewDocument(view) == before);
	CHECK_INT(WMDocumentPageCount(before), 2);
	closeView();
	unlink(path);
	wfree(path);
}

/* pages of different sizes (a cover scanned at twice the size of the others): each fitted on its own */
static void testPagesOfSizes(void)
{
	char *path = pathIn("sizes.cbz"), *temporary = pathIn("sizes.new.cbz");
	WMDocument *doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), WMSextantPlatform(), NULL);
	RImage *cover = solid(600, 800, 0xc8, 0, 0), *page = solid(300, 400, 0, 0xc8, 0);
	double zoom;

	WMInsertDocumentRImage(doc, 0, cover);
	WMInsertDocumentRImage(doc, 1, page);
	CHECK_INT(WMSaveDocument(doc, temporary, NULL), WMDocumentOK);
	CHECK(rename(temporary, path) == 0);
	WMCloseDocument(doc);
	RReleaseImage(cover);
	RReleaseImage(page);
	openView(path);
	zoom = WMGetDocumentViewZoom(view);
	/* the second page as wide as the cover: green at both sides of the view, near the gaps */
	WMShowDocumentViewPage(view, 1);
	CHECK(fabs(WMGetDocumentViewZoom(view) - 2 * zoom) < 1e-6);
	CHECK(tPixel(view, PAGE_GAP + 3, VIEW_HEIGHT / 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2 + 100, VIEW_HEIGHT / 2) == GREEN);
	/* a whole page: the second one fills the height too */
	WMSetDocumentViewFit(view, WMDocumentViewFitPage);
	CHECK_INT(WMGetDocumentViewPage(view), 1);
	CHECK(tPixel(view, VIEW_WIDTH / 2, PAGE_GAP + 2) == GREEN);
	CHECK(tPixel(view, VIEW_WIDTH / 2, VIEW_HEIGHT - PAGE_GAP - 3) == GREEN);
	/* a zoom of its own: every page at it, the cover twice as wide again */
	WMSetDocumentViewZoom(view, 0.5);
	CHECK(WMGetDocumentViewZoom(view) == 0.5);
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
	WMSetDocumentViewDocument(view, NULL);
	CHECK(WMGetDocumentViewDocument(view) == NULL);
	CHECK_INT(WMGetDocumentViewPage(view), 0);
	WMShowDocumentViewPage(view, 3);
	CHECK(!WMFindInDocumentView(view, "x", 0));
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
