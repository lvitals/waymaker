/*
 * WWebView.h -- WMWebView: a web page laid out by Sextant, scrolled
 *
 * The page of a URL the platform reads (WMSextantPlatform: file: URLs),
 * or of HTML given as text, laid out by the web engine (Sextant/) at
 * the view's width, one CSS pixel a logical pixel, and drawn by the
 * rasterizer of libwings as it comes into sight. A click on a link
 * tells the program (WMSetWebViewLinkAction); with no action set, the
 * view follows it itself. A link to a fragment of the page shown
 * scrolls to it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WWEBVIEW_H
#define WINGS_WWEBVIEW_H

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

typedef struct W_WebView WMWebView;

typedef enum {
	WMWebViewLoaded,	/* a page is shown: its URL and title are new */
} WMWebViewEvent;

typedef void WMWebViewAction(WMWebView *view, WMWebViewEvent event, void *data);
/* a link clicked: its address, resolved */
typedef void WMWebViewLinkAction(WMWebView *view, const char *uri, void *data);

WMWebView *WMCreateWebView(WMWidget *parent);

/* the page url points to, read through the platform; False (the page shown kept) when it cannot be read */
Bool WMLoadWebViewURL(WMWebView *view, const char *url);
/* a page from its text (UTF-8); baseURL what its links and images resolve against (may be NULL) */
void WMSetWebViewHTML(WMWebView *view, const char *html, const char *baseURL);

/* the URL of the page shown, NULL none */
const char *WMGetWebViewURL(WMWebView *view);
/* the page's title (its title element), a new string (wfree); NULL when it has none */
char *WMGetWebViewTitle(WMWebView *view);

void WMSetWebViewAction(WMWebView *view, WMWebViewAction *action, void *data);
/* NULL: the view follows the links itself */
void WMSetWebViewLinkAction(WMWebView *view, WMWebViewLinkAction *action, void *data);

/* the link at a point of the view's content (logical pixels), NULL none; the view keeps the string */
const char *WMGetWebViewLinkAt(WMWebView *view, int x, int y);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
