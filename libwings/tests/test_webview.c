/*
 * test_webview.c -- WMWebView (src/engines/wwebview.c), on the headless backend
 *
 * Pages of blocks of one colour each are shown, so what the view paints
 * is told by the colour of a pixel; their links are blocks too. A click
 * on one follows it, by the view itself or by the program's action; a
 * link to a fragment scrolls the page.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"

#include <WINGs/WWebView.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VIEW_WIDTH 400
#define VIEW_HEIGHT 300
#define RED 0xc80000UL
#define GREEN 0x00c800UL
#define BLUE 0x0000c8UL

static char directory[] = "/tmp/test_webview.XXXXXX";
static WMWindow *win;
static WMWebView *view;
static int loaded;
static char *clicked;

#define BLOCK(color, height) "<div style='height: " #height "px; background: " color "'></div>"

/* the first page: a red link to the second, a link down to a blue block far below */
static const char first[] =
	"<!DOCTYPE html><title>  The\n first  page </title><body style='margin: 0'>"
	"<a href='second.html' style='display: block; height: 100px; background: rgb(200 0 0)'></a>"
	"<a href='#far' style='display: block; height: 50px; background: rgb(0 200 0)'></a>"
	BLOCK("white", 2000) "<div id=far style='height: 400px; background: rgb(0 0 200)'></div>";
static const char second[] = "<!DOCTYPE html><body style='margin: 0; background: rgb(0 200 0)'>" BLOCK("rgb(0 200 0)", 50);

static char *pathIn(const char *name)
{
	return wstrprintf("%s/%s", directory, name);
}

static char *writePage(const char *name, const char *text)
{
	char *path = pathIn(name), *uri;
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	uri = wfileuri(path);
	wfree(path);
	return uri;
}

static void action(WMWebView *v, WMWebViewEvent event, void *data)
{
	(void)v;
	(void)data;
	if (event == WMWebViewLoaded)
		loaded++;
}

static void linkAction(WMWebView *v, const char *uri, void *data)
{
	(void)v;
	(void)data;
	wfree(clicked);
	clicked = wstrdup(uri);
}

static void openView(void)
{
	win = WMCreateWindow(tScreen, "test");
	WMResizeWidget(win, VIEW_WIDTH, VIEW_HEIGHT);
	view = WMCreateWebView(win);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	WMSetWebViewAction(view, action, NULL);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	loaded = 0;
}

static void closeView(void)
{
	WMDestroyWidget(win);
	win = NULL;
	view = NULL;
}

static void testPages(void)
{
	char *firstURI = writePage("first.html", first), *secondURI = writePage("second.html", second);
	char *title, *missing;

	openView();
	CHECK(WMGetWebViewURL(view) == NULL);
	CHECK(WMLoadWebViewURL(view, firstURI));
	CHECK_INT(loaded, 1);
	CHECK_STR(WMGetWebViewURL(view), firstURI);
	title = WMGetWebViewTitle(view);
	CHECK_STR(title, "The first page");
	wfree(title);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == RED);
	CHECK(tPixel(view, 50, 120) == GREEN);
	/* the links where their blocks are, resolved against the page */
	CHECK(WMGetWebViewLinkAt(view, 50, 50) != NULL);
	CHECK_STR(WMGetWebViewLinkAt(view, 50, 50), secondURI);
	CHECK(WMGetWebViewLinkAt(view, 50, 200) == NULL);

	/* a link to a fragment of the page: scrolled to it, no new page */
	tClick(view, 50, 120);
	WMFlushScreen(tScreen);
	CHECK_INT(loaded, 1);
	CHECK(tPixel(view, 50, 50) == BLUE);
	/* Home back to the top */
	WMSetFocusToWidget(view);
	tKey(win, WK_Home, NULL, 0);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == RED);

	/* the view follows a link itself */
	tClick(view, 50, 50);
	WMFlushScreen(tScreen);
	CHECK_INT(loaded, 2);
	CHECK_STR(WMGetWebViewURL(view), secondURI);
	CHECK(WMGetWebViewTitle(view) == NULL);
	CHECK(tPixel(view, 50, 20) == GREEN);

	/* what cannot be read leaves the page shown */
	missing = wfileuri("/nonexistent/missing.html");
	CHECK(!WMLoadWebViewURL(view, missing));
	CHECK_STR(WMGetWebViewURL(view), secondURI);

	/* with an action, the program is told instead */
	CHECK(WMLoadWebViewURL(view, firstURI));
	WMSetWebViewLinkAction(view, linkAction, NULL);
	WMFlushScreen(tScreen);
	tClick(view, 50, 50);
	CHECK_STR(clicked, secondURI);
	CHECK_STR(WMGetWebViewURL(view), firstURI);
	closeView();
	wfree(missing);
	wfree(clicked);
	clicked = NULL;
	wfree(firstURI);
	wfree(secondURI);
}

/* HTML given as text; its links resolved against the base given; a new width lays it out again */
static void testText(void)
{
	openView();
	WMSetWebViewHTML(view, "<body style='margin: 0'><a href='x/y.html' style='display: block; width: 50%; height: 40px;"
			 " background: rgb(0 0 200)'></a>", "https://example.org/a/");
	CHECK_INT(loaded, 1);
	CHECK_STR(WMGetWebViewURL(view), "https://example.org/a/");
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 10, 10) == BLUE);
	CHECK_STR(WMGetWebViewLinkAt(view, 10, 10), "https://example.org/a/x/y.html");
	CHECK(tPixel(view, VIEW_WIDTH * 3 / 4, 10) != BLUE);
	/* wider: the block half of the new width */
	WMResizeWidget(win, VIEW_WIDTH * 2, VIEW_HEIGHT);
	WMResizeWidget(view, VIEW_WIDTH * 2, VIEW_HEIGHT);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, VIEW_WIDTH * 3 / 4, 10) == BLUE);
	CHECK(WMGetWebViewLinkAt(view, VIEW_WIDTH * 3 / 4, 10) != NULL);
	/* none */
	WMSetWebViewHTML(view, NULL, NULL);
	CHECK(WMGetWebViewURL(view) == NULL);
	CHECK(WMGetWebViewLinkAt(view, 10, 10) == NULL);
	closeView();
}

int main(void)
{
	char *path;

	if (mkdtemp(directory) == NULL)
		return 1;
	tOpenScreen();
	RUN(testPages);
	RUN(testText);
	tCloseScreen();
	path = pathIn("first.html");
	unlink(path);
	wfree(path);
	path = pathIn("second.html");
	unlink(path);
	wfree(path);
	rmdir(directory);
	return testsDone();
}
