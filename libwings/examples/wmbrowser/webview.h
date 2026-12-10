/*
 * webview.h -- a web page laid out by Sextant, scrolled: the widget of wmbrowser (webview.c)
 *
 * The page of a URL (file:, http: and https:, fetch.h), or
 * of HTML given as text, laid out by the web engine (Sextant/) at the
 * view's width, one CSS pixel a logical pixel, and drawn by Sextant's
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
} WebViewEvent;

typedef void WebViewAction(WebView *view, WebViewEvent event, void *data);
/* a link clicked: its address, resolved */
typedef void WebViewLinkAction(WebView *view, const char *uri, void *data);

WebView *CreateWebView(WMWidget *parent);

/*
 * The page url points to (a file:, http: or https: URL, fetch.h), shown at the
 * URL it came from after redirections. False (the page shown kept) when
 * it cannot be read; error (may be NULL) then says why.
 */
Bool LoadWebViewURL(WebView *view, const char *url, const char **error);
/* a page from its text (UTF-8); baseURL what its links and images resolve against (may be NULL) */
void SetWebViewHTML(WebView *view, const char *html, const char *baseURL);

/* the URL of the page shown, NULL none */
const char *GetWebViewURL(WebView *view);
/* the page's title (its title element), a new string (wfree); NULL when it has none */
char *GetWebViewTitle(WebView *view);

void SetWebViewAction(WebView *view, WebViewAction *action, void *data);
/* NULL: the view follows the links itself */
void SetWebViewLinkAction(WebView *view, WebViewLinkAction *action, void *data);

/* the link at a point of the view's content (logical pixels), NULL none; the view keeps the string */
const char *GetWebViewLinkAt(WebView *view, int x, int y);

#endif
