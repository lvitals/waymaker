/*
 * test_webview.c -- the web view of wmbrowser (webview.c), on the headless backend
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

#include "webview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

#define VIEW_WIDTH 400
#define VIEW_HEIGHT 300
#define RED 0xc80000UL
#define GREEN 0x00c800UL
#define BLUE 0x0000c8UL

static char directory[] = "/tmp/test_webview.XXXXXX";
static WMWindow *win;
static WebView *view;
static int loaded, failedLoads, done;
static char *clicked;
static pid_t server;
static int port;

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

static void action(WebView *v, WebViewEvent event, void *data)
{
	(void)v;
	(void)data;
	if (event == WebViewLoaded)
		loaded++;
	else if (event == WebViewFailed)
		failedLoads++;
	else if (event == WebViewDone)
		done++;
}

static void linkAction(WebView *v, const char *uri, void *data)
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
	view = CreateWebView(win);
	WMResizeWidget(view, VIEW_WIDTH, VIEW_HEIGHT);
	SetWebViewAction(view, action, NULL);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	loaded = failedLoads = done = 0;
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
	CHECK(GetWebViewURL(view) == NULL);
	CHECK(LoadWebViewURL(view, firstURI, NULL));
	CHECK_INT(loaded, 1);
	CHECK_STR(GetWebViewURL(view), firstURI);
	title = GetWebViewTitle(view);
	CHECK_STR(title, "The first page");
	wfree(title);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == RED);
	CHECK(tPixel(view, 50, 120) == GREEN);
	/* the links where their blocks are, resolved against the page */
	CHECK(GetWebViewLinkAt(view, 50, 50) != NULL);
	CHECK_STR(GetWebViewLinkAt(view, 50, 50), secondURI);
	CHECK(GetWebViewLinkAt(view, 50, 200) == NULL);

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
	CHECK_STR(GetWebViewURL(view), secondURI);
	CHECK(GetWebViewTitle(view) == NULL);
	CHECK(tPixel(view, 50, 20) == GREEN);

	/* what cannot be read leaves the page shown */
	missing = wfileuri("/nonexistent/missing.html");
	CHECK(!LoadWebViewURL(view, missing, NULL));
	CHECK_STR(GetWebViewURL(view), secondURI);

	/* with an action, the program is told instead */
	CHECK(LoadWebViewURL(view, firstURI, NULL));
	SetWebViewLinkAction(view, linkAction, NULL);
	WMFlushScreen(tScreen);
	tClick(view, 50, 50);
	CHECK_STR(clicked, secondURI);
	CHECK_STR(GetWebViewURL(view), firstURI);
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
	SetWebViewHTML(view, "<body style='margin: 0'><a href='x/y.html' style='display: block; width: 50%; height: 40px;"
			 " background: rgb(0 0 200)'></a>", "https://example.org/a/");
	CHECK_INT(loaded, 1);
	CHECK_STR(GetWebViewURL(view), "https://example.org/a/");
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 10, 10) == BLUE);
	CHECK_STR(GetWebViewLinkAt(view, 10, 10), "https://example.org/a/x/y.html");
	CHECK(tPixel(view, VIEW_WIDTH * 3 / 4, 10) != BLUE);
	/* wider: the block half of the new width */
	WMResizeWidget(win, VIEW_WIDTH * 2, VIEW_HEIGHT);
	WMResizeWidget(view, VIEW_WIDTH * 2, VIEW_HEIGHT);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, VIEW_WIDTH * 3 / 4, 10) == BLUE);
	CHECK(GetWebViewLinkAt(view, VIEW_WIDTH * 3 / 4, 10) != NULL);
	/* none */
	SetWebViewHTML(view, NULL, NULL);
	CHECK(GetWebViewURL(view) == NULL);
	CHECK(GetWebViewLinkAt(view, 10, 10) == NULL);
	/* nothing of a URL shown: nothing to reload */
	CHECK(!ReloadWebView(view, NULL));
	closeView();
}

/* the zoom: a CSS pixel several logical pixels, the page laid out at the width it leaves, links where they show */
static void testZoom(void)
{
	char *firstURI = writePage("first.html", first);

	openView();
	CHECK(GetWebViewZoom(view) == 1);
	CHECK(LoadWebViewURL(view, firstURI, NULL));
	SetWebViewZoom(view, 2);
	CHECK(GetWebViewZoom(view) == 2);
	WMFlushScreen(tScreen);
	/* the red link 100 CSS pixels high, 200 shown; the green one below it */
	CHECK(tPixel(view, 50, 150) == RED);
	CHECK(tPixel(view, 50, 250) == GREEN);
	CHECK(GetWebViewLinkAt(view, 50, 150) != NULL);
	CHECK(GetWebViewLinkAt(view, 50, 350) == NULL);
	/* the link to the fragment scrolls to where it shows at this zoom */
	tClick(view, 50, 250);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == BLUE);
	/* back to 1: the same part of the page kept in sight */
	SetWebViewZoom(view, 1);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == BLUE);
	/* the zoom kept from page to page, taken within its bounds */
	SetWebViewHTML(view, "<body style='margin: 0'><div style='width: 50%; height: 40px; background: rgb(0 0 200)'>",
		       NULL);
	SetWebViewZoom(view, 100);
	CHECK(GetWebViewZoom(view) == WEBVIEW_MAX_ZOOM);
	SetWebViewZoom(view, 0);
	CHECK(GetWebViewZoom(view) == WEBVIEW_MIN_ZOOM);
	SetWebViewZoom(view, 2);
	WMFlushScreen(tScreen);
	/* half of the width laid out is still half of the view; 40 CSS pixels high are 80 */
	CHECK(tPixel(view, VIEW_WIDTH / 4, 70) == BLUE);
	CHECK(tPixel(view, VIEW_WIDTH * 3 / 4, 10) != BLUE);
	closeView();
	wfree(firstURI);
}

/* a file reloaded: read again, the page kept where it was scrolled to */
static void testReload(void)
{
	char *uri = writePage("reload.html", "<body style='margin: 0'>" BLOCK("rgb(200 0 0)", 100) BLOCK("rgb(0 0 200)", 3000));

	openView();
	CHECK(LoadWebViewURL(view, uri, NULL));
	WMSetFocusToWidget(view);
	tKey(win, WK_End, NULL, 0);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == BLUE);
	wfree(writePage("reload.html", "<body style='margin: 0'>" BLOCK("rgb(200 0 0)", 100) BLOCK("rgb(0 200 0)", 3000)));
	CHECK(ReloadWebView(view, NULL));
	CHECK_INT(loaded, 2);
	CHECK_STR(GetWebViewURL(view), uri);
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == GREEN);
	/* loaded, not reloaded: from its top */
	CHECK(LoadWebViewURL(view, uri, NULL));
	WMFlushScreen(tScreen);
	CHECK(tPixel(view, 50, 50) == RED);
	closeView();
	wfree(uri);
}

/* ------------------------------------------------------------------ */
/* Pages of the network, in the background                            */
/* ------------------------------------------------------------------ */

/* a page whose style sheet colours its block blue; the page takes a second to come, the sheet another */
static const char networkPage[] = "<!DOCTYPE html><link rel=stylesheet href='style.css'><title>Net</title>"
				  "<body style='margin: 0'><div class=box style='height: 100px'></div>";
static const char networkStyle[] = ".box { background: rgb(0 0 200) }";

static void reply(int fd, const char *type, const char *body)
{
	char head[160];

	snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n", type,
		 strlen(body));
	if (write(fd, head, strlen(head)) < 0 || write(fd, body, strlen(body)) < 0)
		return;
}

/* a page whose style sheet is not answered the first time it is asked for */
static const char flakyPage[] = "<!DOCTYPE html><link rel=stylesheet href='flaky.css'>"
				"<body style='margin: 0'><div class=box style='height: 100px'></div>";

static void serve(int listener)
{
	int flakyAsked = 0;

	for (;;) {
		int fd = accept(listener, NULL, NULL);
		char request[2048] = "";
		ssize_t n;

		if (fd < 0)
			continue;
		n = read(fd, request, sizeof(request) - 1);
		if (n > 0 && strncmp(request, "GET /page ", 10) == 0) {
			sleep(1);
			reply(fd, "text/html", networkPage);
		} else if (n > 0 && strncmp(request, "GET /style.css ", 15) == 0) {
			sleep(1);
			reply(fd, "text/css", networkStyle);
		} else if (n > 0 && strncmp(request, "GET /flaky ", 11) == 0) {
			reply(fd, "text/html", flakyPage);
		} else if (n > 0 && strncmp(request, "GET /flaky.css ", 15) == 0 && flakyAsked++ > 0) {
			reply(fd, "text/css", networkStyle);
		}
		/* anything else: closed without an answer */
		close(fd);
	}
}

static void startServer(void)
{
	struct sockaddr_in address = { 0 };
	socklen_t length = sizeof(address);
	int listener = socket(AF_INET, SOCK_STREAM, 0);

	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0 || listen(listener, 8) != 0
	    || getsockname(listener, (struct sockaddr *)&address, &length) != 0) {
		perror("test_webview: the server");
		exit(1);
	}
	port = ntohs(address.sin_port);
	server = fork();
	if (server == 0) {
		serve(listener);
		_exit(0);
	}
	close(listener);
}

/* the event loop run until *count reaches want, at most seconds */
static void waitFor(const int *count, int want, int seconds)
{
	time_t until = time(NULL) + seconds;

	while (*count < want && time(NULL) < until)
		WHandleEvents(50);
}

static void testNetwork(void)
{
	char *firstURI = writePage("first.html", first);
	char *page = wstrprintf("http://127.0.0.1:%d/page", port), *nothing = wstrprintf("http://127.0.0.1:%d/none", port);
	struct timespec before, after;
	char *title;

	openView();
	CHECK(LoadWebViewURL(view, firstURI, NULL));
	CHECK_INT(loaded, 1);
	CHECK_INT(done, 1);	/* a file and nothing it points to: all there at once */

	/* asked for: the call returns at once, the page shown kept while the new one comes */
	clock_gettime(CLOCK_MONOTONIC, &before);
	CHECK(LoadWebViewURL(view, page, NULL));
	clock_gettime(CLOCK_MONOTONIC, &after);
	CHECK((after.tv_sec - before.tv_sec) * 1000 + (after.tv_nsec - before.tv_nsec) / 1000000 < 300);
	CHECK_STR(GetWebViewLoadingURL(view), page);
	CHECK_STR(GetWebViewURL(view), firstURI);
	CHECK(GetWebViewPending(view) > 0);
	CHECK(tPixel(view, 50, 50) == RED);

	/* the page comes: shown at once, its style sheet still coming */
	waitFor(&loaded, 2, 10);
	CHECK_INT(loaded, 2);
	CHECK_STR(GetWebViewURL(view), page);
	CHECK(GetWebViewLoadingURL(view) == NULL);
	title = GetWebViewTitle(view);
	CHECK_STR(title, "Net");
	wfree(title);
	CHECK(GetWebViewPending(view) > 0);
	CHECK(tPixel(view, 50, 50) != BLUE);

	/* the style sheet comes: laid out again */
	waitFor(&done, 2, 10);
	CHECK_INT(done, 2);
	CHECK_INT(GetWebViewPending(view), 0);
	CHECK(tPixel(view, 50, 50) == BLUE);

	/* reloaded: asked for again in the background, its style sheet too */
	CHECK(ReloadWebView(view, NULL));
	CHECK_STR(GetWebViewLoadingURL(view), page);
	CHECK_STR(GetWebViewURL(view), page);
	waitFor(&done, 3, 10);
	CHECK_INT(loaded, 3);
	CHECK_INT(GetWebViewPending(view), 0);
	CHECK(tPixel(view, 50, 50) == BLUE);

	/* a server that does not answer: told, the page shown kept */
	CHECK(LoadWebViewURL(view, nothing, NULL));
	waitFor(&failedLoads, 1, 10);
	CHECK_INT(failedLoads, 1);
	CHECK(GetWebViewError(view) != NULL);
	CHECK_STR(GetWebViewURL(view), page);

	/* a style sheet not answered at first: asked again, the page laid out with it */
	{
		char *flaky = wstrprintf("http://127.0.0.1:%d/flaky", port);
		int doneBefore = done;

		CHECK(LoadWebViewURL(view, flaky, NULL));
		waitFor(&done, doneBefore + 1, 15);
		CHECK_INT(GetWebViewPending(view), 0);
		CHECK(tPixel(view, 50, 50) == BLUE);
		wfree(flaky);
	}

	/* stopped: never told */
	CHECK(LoadWebViewURL(view, page, NULL));
	StopWebView(view);
	CHECK(GetWebViewLoadingURL(view) == NULL);
	waitFor(&loaded, 5, 2);
	CHECK_INT(loaded, 4);
	CHECK_INT(failedLoads, 1);

	closeView();
	wfree(firstURI);
	wfree(page);
	wfree(nothing);
}

int main(void)
{
	char *path;

	if (mkdtemp(directory) == NULL)
		return 1;
	signal(SIGPIPE, SIG_IGN);
	startServer();
	tOpenScreen();
	RUN(testPages);
	RUN(testText);
	RUN(testZoom);
	RUN(testReload);
	RUN(testNetwork);
	tCloseScreen();
	kill(server, SIGTERM);
	waitpid(server, NULL, 0);
	path = pathIn("first.html");
	unlink(path);
	wfree(path);
	path = pathIn("second.html");
	unlink(path);
	wfree(path);
	path = pathIn("reload.html");
	unlink(path);
	wfree(path);
	rmdir(directory);
	return testsDone();
}
