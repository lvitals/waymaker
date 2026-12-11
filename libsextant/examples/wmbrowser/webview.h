/*
 * webview.h -- a web page laid out by Sextant, scrolled: the widget of wmbrowser (webview.c)
 *
 * The page of a URL (file:, http: and https:, fetch.h), or
 * of HTML given as text, laid out by the web engine (Sextant/) at the
 * view's width, one CSS pixel a logical pixel at zoom 1 (a zoom of 2: a
 * CSS pixel two logical pixels, the page laid out at half the width, as
 * a browser's zoom changes the viewport the page sees), and drawn by Sextant's
 * raster device as it comes into sight. A click on a link tells the
 * program (SetWebViewLinkAction); with no action set, the view follows
 * it itself. A link to a fragment of the page shown scrolls to it.
 *
 * A widget of the program's own, made with libwings' public API for
 * custom widgets (W_RegisterUserWidget, WMCreateView).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_WEBVIEW_H
#define WMBROWSER_WEBVIEW_H

#include <WINGs/WINGs.h>

typedef struct WebView WebView;

typedef enum {
	WebViewLoaded,		/* a page is shown: its URL and title are new */
	WebViewFailed,		/* the page asked for could not be shown: GetWebViewError says why */
	WebViewDone		/* the page and all it points to have come (or failed): nothing is coming */
} WebViewEvent;

typedef void WebViewAction(WebView *view, WebViewEvent event, void *data);
/* a link clicked: its address, resolved */
typedef void WebViewLinkAction(WebView *view, const char *uri, void *data);

WebView *CreateWebView(WMWidget *parent);

/*
 * The page url points to (a file:, http: or https: URL, fetch.h), shown
 * at the URL it came from after redirections; the page shown is kept
 * until then. A file is read at once; a page of the network comes in
 * the background, told by WebViewLoaded or WebViewFailed. False when it
 * cannot even be asked for or, for a file, read: error (may be NULL)
 * then says why.
 */
Bool LoadWebViewURL(WebView *view, const char *url, const char **error);
/*
 * The page shown asked for again, and all it points to, kept where it is
 * scrolled to; told as LoadWebViewURL tells. False when there is no page
 * of a URL shown, or as LoadWebViewURL.
 */
Bool ReloadWebView(WebView *view, const char **error);
/* what is coming no longer awaited: the page asked for, and what the page shown points to */
void StopWebView(WebView *view);
/* the loads still coming (the page, what it points to) and a layout waiting for what came; 0: all done */
int GetWebViewPending(WebView *view);
/* the URL of the page asked for and still coming, NULL none */
const char *GetWebViewLoadingURL(WebView *view);
/* why the last page asked for could not be shown (WebViewFailed); NULL when it was */
const char *GetWebViewError(WebView *view);
/* a page from its text (UTF-8); baseURL what its links and images resolve against (may be NULL) */
void SetWebViewHTML(WebView *view, const char *html, const char *baseURL);

/* the URL of the page shown, NULL none */
const char *GetWebViewURL(WebView *view);
/* the page's title (its title element), a new string (wfree); NULL when it has none */
char *GetWebViewTitle(WebView *view);

void SetWebViewAction(WebView *view, WebViewAction *action, void *data);
/* NULL: the view follows the links itself */
void SetWebViewLinkAction(WebView *view, WebViewLinkAction *action, void *data);

/*
 * Logical pixels a CSS pixel, 1 at first, kept from page to page; taken
 * within WEBVIEW_MIN_ZOOM and WEBVIEW_MAX_ZOOM. The page is laid out again
 * and the same part of it kept in sight.
 */
#define WEBVIEW_MIN_ZOOM 0.25
#define WEBVIEW_MAX_ZOOM 5.0
void SetWebViewZoom(WebView *view, double zoom);
double GetWebViewZoom(WebView *view);

/* the page scrolled to x, y (logical pixels of its content), as far as it goes */
void ScrollWebViewTo(WebView *view, int x, int y);

/* the link at a point of the view's content (logical pixels), NULL none; the view keeps the string */
const char *GetWebViewLinkAt(WebView *view, int x, int y);

#endif
