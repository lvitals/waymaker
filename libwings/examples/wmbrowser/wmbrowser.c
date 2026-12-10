/*
 * wmbrowser.c -- a web page viewer: libwings and Sextant composed
 *
 * Shows a page in a WebView (webview.h, a widget of this program's own
 * made with libwings' public API): laid out by the web engine, Sextant,
 * at the window's width, its links followed with a click. The pages are
 * the files of this computer and of HTTP and HTTPS servers (fetch.h). The address
 * field takes a URL, or the path of a file. Back and Forward walk the pages seen.
 *
 *   PageUp PageDown Space   a screen up or down      Home End   the top or the end
 *   Alt+Left Alt+Right      back, forward            Escape     stop loading
 *
 * Pages of the network come in the background: the window keeps
 * answering, the page shown stays until the new one comes, and the
 * status line says what is loading.
 *
 *   wmbrowser [URL|FILE]                       on Wayland
 *   wmbrowser -snapshot PNG URL|FILE           the window, rendered to a PNG without a display
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* realpath */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include "webview.h"

#include <ctype.h>
#include <signal.h>
#include <time.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_NAME "Web Browser"
#define WINDOW_WIDTH 900	/* the first size; the window is resizable */
#define WINDOW_HEIGHT 680
#define HISTORY 64		/* the pages Back and Forward can walk */
#define SNAPSHOT_SECONDS 60	/* -snapshot: the longest wait for a page and what it points to */

static struct {
	WMScreen *screen;
	WMWindow *window;
	WMButton *back, *forward;
	WMTextField *address;
	WebView *view;
	WMLabel *status;
	/* the pages seen: those before the one shown, and those after it (Back walked) */
	char *before[HISTORY], *after[HISTORY];
	int beforeCount, afterCount;
	WMEventHook *nextHook;
	/* the page asked for, until it is shown or fails: the one it leaves, to remember when it is shown */
	char *asked, *leaving;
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
	app.asked = app.leaving = NULL;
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

/* url asked for; the page shown before it goes into the history, once the new one is shown, when remember */
static Bool go(const char *url, Bool remember)
{
	const char *why;
	char *text;
	Bool ok;

	forgetAsked();
	app.asked = wstrdup(url);
	app.leaving = GetWebViewURL(app.view) ? wstrdup(GetWebViewURL(app.view)) : NULL;
	app.remember = remember;
	ok = LoadWebViewURL(app.view, url, &why);
	if (!ok) {
		failed(url, why);
		forgetAsked();
	} else if (app.asked && GetWebViewLoadingURL(app.view) == NULL) {
		pageShown();	/* a fragment of the page shown: brought into sight at once */
	} else if (app.asked) {
		/* still coming: what is asked for shown in the address field and the status line */
		WMSetTextFieldText(app.address, url);
		text = wstrprintf(_("Loading %s..."), url);
		say(text);
		wfree(text);
	}
	return ok;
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
	go(to, False);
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
	go(to, False);
	wfree(to);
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

/* a URL, or a file's path made its file: URL; a new string */
static char *toURL(const char *text)
{
	char resolved[PATH_MAX];

	if (hasScheme(text))
		return wstrdup(text);
	return wfileuri(realpath(text, resolved) ? resolved : text);
}

static void openPage(const char *text)
{
	char *url = toURL(text);

	go(url, True);
	wfree(url);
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
	go(uri, True);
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

static Bool keyHook(WMEvent *event)
{
	if (event->type == KeyPress && event->keysym == WK_Escape && (app.asked || GetWebViewPending(app.view))) {
		StopWebView(app.view);
		forgetAsked();
		say(_("Stopped"));
		refresh();
		return True;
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
	fprintf(stderr, "usage: %s [URL|FILE]\n       %s -snapshot PNG URL|FILE\n", program, program);
}

int main(int argc, char **argv)
{
	const char *snapshot = NULL, *page = NULL;

	WMInitializeApplication("WMBrowser", &argc, argv);
	/* a server that closes while TLS writes ends that load, not the program */
	signal(SIGPIPE, SIG_IGN);
	if (argc == 4 && strcmp(argv[1], "-snapshot") == 0) {
		snapshot = argv[2];
		page = argv[3];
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
