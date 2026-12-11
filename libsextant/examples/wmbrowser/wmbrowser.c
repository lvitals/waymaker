/*
 * wmbrowser.c -- a web page viewer: libwings and Sextant composed
 *
 * Shows a page in a WebView (webview.h, a widget of this program's own
 * made with libwings' public API): laid out by the web engine, Sextant,
 * at the window's width, its links followed with a click. The pages are
 * the files of this computer and of HTTP and HTTPS servers (fetch.h). The address
 * field takes a URL, the path of a file, or a server's name without its scheme
 * ("example.org/a"), asked for by https: and, when that cannot be read, by http:. Back and Forward walk the pages seen,
 * Reload asks for the page shown again.
 *
 *   PageUp PageDown Space   a screen up or down      Home End   the top or the end
 *   Alt+Left Alt+Right      back, forward            Escape     stop loading
 *   Ctrl+R                  reload                   Ctrl+Plus Ctrl+Minus Ctrl+0   zoom in, out, back to 100%
 *
 * Pages of the network come in the background: the window keeps
 * answering, the page shown stays until the new one comes, and the
 * status line says what is loading.
 *
 *   wmbrowser [URL|FILE]                       on Wayland
 *   wmbrowser -snapshot PNG URL|FILE [Y]       the window, rendered to a PNG without a display (the page
 *                                              scrolled Y pixels down)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* realpath */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include "fetch.h"
#include "webview.h"

#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <time.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
#include <malloc.h>	/* mallopt */
#endif

#define APP_NAME "Web Browser"
/*
 * The size from which the C library maps each block of its own (glibc's
 * default, 128 KiB), kept: glibc raises it to every mapped block freed (up
 * to 32 MiB), after which the pictures decoded and freed on the loads'
 * threads stay in their arenas, never given back to the system
 */
#define MMAP_THRESHOLD (128 * 1024)
#define WINDOW_WIDTH 900	/* the first size; the window is resizable */
#define WINDOW_HEIGHT 680
#define HISTORY 64		/* the pages Back and Forward can walk */
#define SNAPSHOT_SECONDS 60	/* -snapshot: the longest wait for a page and what it points to */

static struct {
	WMScreen *screen;
	WMWindow *window;
	WMButton *back, *forward, *reload;
	WMTextField *address;
	WebView *view;
	WMLabel *status;
	/* the pages seen: those before the one shown, and those after it (Back walked) */
	char *before[HISTORY], *after[HISTORY];
	int beforeCount, afterCount;
	WMEventHook *nextHook;
	/* the page asked for, until it is shown or fails: the one it leaves, to remember when it is shown */
	char *asked, *leaving;
	/* the http: URL to ask for when app.asked, the https: one a typed name made, cannot be read */
	char *fallback;
	Bool remember;
} app;

/* ------------------------------------------------------------------ */
/* History                                                            */
/* ------------------------------------------------------------------ */

static void push(char **list, int *count, const char *url)
{
	if (*count == HISTORY) {
		wfree(list[0]);
		memmove(list, list + 1, (HISTORY - 1) * sizeof(char *));
		(*count)--;
	}
	list[(*count)++] = wstrdup(url);
}

static void clearList(char **list, int *count)
{
	while (*count > 0)
		wfree(list[--*count]);
}

static void refresh(void)
{
	const char *url = GetWebViewURL(app.view);
	char *title = GetWebViewTitle(app.view);
	char *windowTitle = wstrprintf("%s - %s", title ? title : (url ? url : _("New Page")), _(APP_NAME));

	WMSetWindowTitle(app.window, windowTitle);
	WMSetTextFieldText(app.address, url ? url : "");
	WMSetButtonEnabled(app.back, app.beforeCount > 0);
	WMSetButtonEnabled(app.forward, app.afterCount > 0);
	WMSetButtonEnabled(app.reload, url != NULL);
	wfree(windowTitle);
	wfree(title);
}

static void say(const char *text)
{
	WMSetLabelText(app.status, text);
}

static void forgetAsked(void)
{
	wfree(app.asked);
	wfree(app.leaving);
	wfree(app.fallback);
	app.asked = app.leaving = app.fallback = NULL;
}

static void failed(const char *url, const char *why)
{
	char *text = why ? wstrprintf(_("%s cannot be read: %s"), url, why) : wstrprintf(_("%s cannot be read"), url);

	say(text);
	wfree(text);
}

/* the page asked for, shown: the one it left goes into the history when it was to be remembered */
static void pageShown(void)
{
	if (app.remember && app.leaving) {
		push(app.before, &app.beforeCount, app.leaving);
		clearList(app.after, &app.afterCount);
	}
	forgetAsked();
	say("");
	refresh();
}

static Bool go(const char *url, const char *fallback, Bool remember);

/* app.asked could not be read: its http: URL asked for instead, remembered as it was to be */
static Bool fallBack(void)
{
	char *url = app.fallback;
	Bool ok;

	app.fallback = NULL;
	ok = go(url, NULL, app.remember);
	wfree(url);
	return ok;
}

static void viewTold(WebView *view, WebViewEvent event, void *data)
{
	(void)data;
	switch (event) {
	case WebViewLoaded:
		if (app.asked)
			pageShown();
		else
			refresh();
		break;
	case WebViewFailed:
		if (app.asked && app.fallback) {
			fallBack();
			break;
		}
		if (app.asked)
			failed(app.asked, GetWebViewError(view));
		forgetAsked();
		refresh();
		break;
	case WebViewDone:
		say("");
		break;
	}
}

/* what LoadWebViewURL or ReloadWebView answered for app.asked: failed, shown at once, or coming */
static Bool answered(Bool ok, const char *why)
{
	char *text;

	if (!ok && app.fallback) {
		return fallBack();
	} else if (!ok) {
		failed(app.asked, why);
		forgetAsked();
	} else if (app.asked && GetWebViewLoadingURL(app.view) == NULL) {
		pageShown();	/* a file, or a fragment of the page shown: there at once */
	} else if (app.asked) {
		/* still coming: what is asked for shown in the address field and the status line */
		WMSetTextFieldText(app.address, app.asked);
		text = wstrprintf(_("Loading %s..."), app.asked);
		say(text);
		wfree(text);
	}
	return ok;
}

/*
 * url asked for, and fallback (NULL none) when it cannot be read; the
 * page shown before it goes into the history, once the new one is
 * shown, when remember
 */
static Bool go(const char *url, const char *fallback, Bool remember)
{
	const char *why;

	forgetAsked();
	app.asked = wstrdup(url);
	app.fallback = fallback ? wstrdup(fallback) : NULL;
	app.leaving = GetWebViewURL(app.view) ? wstrdup(GetWebViewURL(app.view)) : NULL;
	app.remember = remember;
	return answered(LoadWebViewURL(app.view, url, &why), why);
}

/* the page shown asked for again; the history as it is */
static void reload(void)
{
	const char *why;

	if (GetWebViewURL(app.view) == NULL)
		return;
	forgetAsked();
	app.asked = wstrdup(GetWebViewURL(app.view));
	app.remember = False;
	answered(ReloadWebView(app.view, &why), why);
}

static void goBack(void)
{
	const char *url = GetWebViewURL(app.view);
	char *to;

	if (app.beforeCount == 0)
		return;
	to = app.before[--app.beforeCount];
	if (url)
		push(app.after, &app.afterCount, url);
	go(to, NULL, False);
	wfree(to);
}

static void goForward(void)
{
	const char *url = GetWebViewURL(app.view);
	char *to;

	if (app.afterCount == 0)
		return;
	to = app.after[--app.afterCount];
	if (url)
		push(app.before, &app.beforeCount, url);
	go(to, NULL, False);
	wfree(to);
}

/* ------------------------------------------------------------------ */
/* Zoom                                                               */
/* ------------------------------------------------------------------ */

/* the zooms Ctrl+Plus and Ctrl+Minus step through, within WEBVIEW_MIN_ZOOM and WEBVIEW_MAX_ZOOM */
static const double zoomSteps[] = { 0.25, 0.33, 0.5, 0.67, 0.8, 0.9, 1, 1.1, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5 };
#define ZOOM_STEPS (int)(sizeof(zoomSteps) / sizeof(zoomSteps[0]))

static void zoomTo(double zoom)
{
	char *text;

	SetWebViewZoom(app.view, zoom);
	text = wstrprintf(_("Zoom %d%%"), (int)lround(GetWebViewZoom(app.view) * 100));
	say(text);
	wfree(text);
}

/* the next step in (direction 1) or out (-1) from the zoom shown, which need not be a step */
static void zoomStep(int direction)
{
	double zoom = GetWebViewZoom(app.view);

	if (direction > 0) {
		for (int i = 0; i < ZOOM_STEPS; i++)
			if (zoomSteps[i] > zoom) {
				zoomTo(zoomSteps[i]);
				return;
			}
	} else {
		for (int i = ZOOM_STEPS - 1; i >= 0; i--)
			if (zoomSteps[i] < zoom) {
				zoomTo(zoomSteps[i]);
				return;
			}
	}
}

/* ------------------------------------------------------------------ */
/* What was typed                                                     */
/* ------------------------------------------------------------------ */

/* whether text begins with a URL scheme and its colon (RFC 3986, 3.1) */
static Bool hasScheme(const char *text)
{
	const char *s = text;

	if (!isalpha((unsigned char)*s))
		return False;
	while (isalnum((unsigned char)*s) || *s == '+' || *s == '-' || *s == '.')
		s++;
	return *s == ':';
}

/*
 * What was typed, as a URL (a new string): a URL as it is; a file that
 * exists, its file: URL; a server's name without a scheme, its https:
 * URL, and its http: one in *fallback (else NULL) for when that cannot
 * be read; anything else, a file's path.
 */
static char *toURL(const char *typed, char **fallback)
{
	char resolved[PATH_MAX];
	char *text = wtrimspace(typed), *url = GuessWebURL(text, fallback), *path;

	if (url == NULL && hasScheme(text))
		return text;
	path = realpath(text, resolved);
	if (url == NULL || path) {
		wfree(url);
		if (fallback) {
			wfree(*fallback);
			*fallback = NULL;
		}
		url = wfileuri(path ? path : text);
	}
	wfree(text);
	return url;
}

static void openPage(const char *text)
{
	char *fallback, *url = toURL(text, &fallback);

	go(url, fallback, True);
	wfree(url);
	wfree(fallback);
}

static void addressEnded(void *self, WMNotification *notification)
{
	char *text;

	(void)self;
	if ((intptr_t)WMGetNotificationClientData(notification) != WMReturnTextMovement)
		return;
	text = WMGetTextFieldText(app.address);
	if (text && text[0])
		openPage(text);
	wfree(text);
}

/* ------------------------------------------------------------------ */
/* The window                                                         */
/* ------------------------------------------------------------------ */

static void linkClicked(WebView *view, const char *uri, void *data)
{
	(void)view;
	(void)data;
	go(uri, NULL, True);
}

static void backPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	goBack();
}

static void forwardPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	goForward();
}

static void reloadPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	reload();
}

static Bool keyHook(WMEvent *event)
{
	if (event->type == KeyPress && event->keysym == WK_Escape && (app.asked || GetWebViewPending(app.view))) {
		StopWebView(app.view);
		forgetAsked();
		say(_("Stopped"));
		refresh();
		return True;
	}
	if (event->type == KeyPress && (event->state & ControlMask)) {
		switch (event->keysym) {
		case 'r':
		case 'R':
			reload();
			return True;
		case '+':
		case '=':	/* the key of + without Shift */
		case WK_KP_Add:
			zoomStep(1);
			return True;
		case '-':
		case WK_KP_Subtract:
			zoomStep(-1);
			return True;
		case '0':
			zoomTo(1);
			return True;
		}
	}
	if (event->type == KeyPress && (event->state & Mod1Mask)) {
		if (event->keysym == WK_Left) {
			goBack();
			return True;
		}
		if (event->keysym == WK_Right) {
			goForward();
			return True;
		}
	}
	return app.nextHook ? app.nextHook(event) : False;
}

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

static WMButton *toolButton(WMBox *bar, const char *label, const char *balloon, WMAction *action)
{
	WMButton *b = WMCreateButton(bar, WBTMomentaryPush);

	WMSetButtonText(b, label);
	WMSetButtonAction(b, action, NULL);
	WMSetBalloonTextForView(balloon, WMWidgetView(b));
	WMAddBoxWidget(bar, b, False, False);
	return b;
}

static void buildWindow(void)
{
	WMBox *content, *bar;

	app.window = WMCreateWindow(app.screen, "wmbrowser");
	WMSetWindowCloseAction(app.window, quit, NULL);
	content = WMCreateWindowBox(app.window);

	bar = WMCreateRowBox(content);
	app.back = toolButton(bar, "\xe2\x97\x80", _("Back"), backPushed);
	app.forward = toolButton(bar, "\xe2\x96\xb6", _("Forward"), forwardPushed);
	app.reload = toolButton(bar, "\xe2\x86\xbb", _("Reload"), reloadPushed);
	app.address = WMCreateTextField(bar);
	WMSetTextFieldPlaceholder(app.address, _("Address or file"));
	WMAddNotificationObserver(addressEnded, NULL, WMTextDidEndEditingNotification, app.address);
	WMAddBoxWidget(bar, app.address, True, True);
	WMAddBoxWidget(content, bar, False, True);

	app.view = CreateWebView(content);
	SetWebViewLinkAction(app.view, linkClicked, NULL);
	SetWebViewAction(app.view, viewTold, NULL);
	WMAddBoxWidget(content, app.view, True, True);

	app.status = WMCreateLabel(content);
	WMSetLabelRelief(app.status, WRSunken);
	WMAddBoxWidget(content, app.status, False, True);
}

static void showWindow(void)
{
	WMRealizeWidget(app.window);
	WMResizeWidget(app.window, WINDOW_WIDTH, WINDOW_HEIGHT);
	WMMapSubwidgets(app.window);
	WMMapWidget(app.window);
	app.nextHook = WMHookEventHandler(keyHook);
}

static void usage(const char *program)
{
	fprintf(stderr, "usage: %s [URL|FILE]\n       %s -snapshot PNG URL|FILE [Y]\n", program, program);
}

int main(int argc, char **argv)
{
	const char *snapshot = NULL, *page = NULL;
	int scrollY = 0;

#ifdef M_MMAP_THRESHOLD
	mallopt(M_MMAP_THRESHOLD, MMAP_THRESHOLD);
#endif
	WMInitializeApplication("WMBrowser", &argc, argv);
	/* a server that closes while TLS writes ends that load, not the program */
	signal(SIGPIPE, SIG_IGN);
	if ((argc == 4 || argc == 5) && strcmp(argv[1], "-snapshot") == 0) {
		snapshot = argv[2];
		page = argv[3];
		if (argc == 5)
			scrollY = atoi(argv[4]);
	} else if (argc == 2 && argv[1][0] != '-') {
		page = argv[1];
	} else if (argc != 1) {
		usage(argv[0]);
		return 1;
	}

	app.screen = snapshot ? WMCreateScreen(WMCreateHeadlessBackend(WINDOW_WIDTH, WINDOW_HEIGHT)) : WMOpenScreen(NULL);
	if (app.screen == NULL)
		return 1;
	buildWindow();
	showWindow();
	refresh();
	if (page)
		openPage(page);

	if (snapshot) {
		RImage *image;
		time_t until = time(NULL) + SNAPSHOT_SECONDS;

		/* the page and what it points to, as they come */
		while (GetWebViewPending(app.view) > 0 && time(NULL) < until)
			WHandleEvents(100);
		ScrollWebViewTo(app.view, 0, scrollY);
		WMFlushScreen(app.screen);
		image = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(app.window)));
		if (image == NULL || !RSaveImage(image, snapshot, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snapshot);
			return 1;
		}
		RReleaseImage(image);
		return 0;
	}
	WMScreenMainLoop(app.screen);
	return 0;
}
