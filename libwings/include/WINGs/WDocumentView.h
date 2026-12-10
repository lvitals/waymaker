/*
 * WDocumentView.h -- WMDocumentView: the pages of a document, scrolled as one
 *
 * A widget that shows any document the engine reads (Quill/Quill.h): its
 * pages one under the other, at a zoom or fitted to the width or to a
 * whole page, drawn as
 * they come into sight and kept drawn for a while. Text is selected by
 * dragging (a word by a double click) and copied with Ctrl+C or the
 * primary selection; links are followed by a click, those to a page of
 * the document by the view itself, the others given to the program.
 * Search highlights each match and brings it into sight.
 *
 * The view owns the document it shows. When the document's file changes
 * on disk (an inotify event of its folder: no polling) the view opens it
 * again in place, the page and zoom kept, unless the document has
 * changes of its own not saved: then it only tells the program.
 *
 * Keys, when it has the keyboard focus: Page Up, Page Down and Space a
 * screen, Up and Down a line, Home and End the first and last page,
 * Ctrl+C copy.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCUMENTVIEW_H_
#define _WDOCUMENTVIEW_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>
#include <Quill/Quill.h>

typedef struct W_DocumentView WMDocumentView;

#define WMDocumentViewMinZoom 0.1
#define WMDocumentViewMaxZoom 8.0

/* what the view tells the program (WMSetDocumentViewAction) */
typedef enum {
	WMDocumentViewPageChanged,	/* another page is in the middle of the view */
	WMDocumentViewZoomChanged,
	WMDocumentViewSelectionChanged,
	WMDocumentViewReloaded,		/* opened again from its file: WMGetDocumentViewDocument is a new one */
	WMDocumentViewFileChanged	/* its file changed, but the document has changes of its own: not opened again */
} WMDocumentViewEvent;

typedef void WMDocumentViewAction(WMDocumentView *view, WMDocumentViewEvent event, void *data);
/* a link to an address (WMDocumentLinkURI) was clicked */
typedef void WMDocumentViewLinkAction(WMDocumentView *view, const char *uri, void *data);

WMDocumentView *WMCreateDocumentView(WMWidget *parent);

/* the document shown, NULL for none: the view owns it from now on and closes it when it lets it go */
void WMSetDocumentViewDocument(WMDocumentView *view, QLDocument *doc);
QLDocument *WMGetDocumentViewDocument(WMDocumentView *view);
/* the document was edited or saved by the program: its pages read again, the page shown kept */
void WMDocumentViewDocumentChanged(WMDocumentView *view);

void WMSetDocumentViewAction(WMDocumentView *view, WMDocumentViewAction *action, void *data);
void WMSetDocumentViewLinkAction(WMDocumentView *view, WMDocumentViewLinkAction *action, void *data);

/* the page in the middle of the view */
int WMGetDocumentViewPage(WMDocumentView *view);
/* page brought to the top of the view */
void WMShowDocumentViewPage(WMDocumentView *view, int page);
/* the point (x, y) of page, in points, brought to the top left of the view; negative: the page's top */
void WMShowDocumentViewPoint(WMDocumentView *view, int page, double x, double y);
/* a screen down (screens 1) or up (-1) */
void WMScrollDocumentViewScreens(WMDocumentView *view, int screens);

/* 1 shows a page at its size on a screen of 96 pixels an inch */
double WMGetDocumentViewZoom(WMDocumentView *view);
void WMSetDocumentViewZoom(WMDocumentView *view, double zoom);
/*
 * The zoom made to fit the view, whatever its size becomes; a zoom set
 * (WMSetDocumentViewZoom) stops fitting. Each page is fitted on its own:
 * a cover scanned larger is shown as wide as the other pages.
 * WMGetDocumentViewZoom then gives the zoom of the page in the middle.
 */
typedef enum {
	WMDocumentViewFitNone,		/* the zoom as set */
	WMDocumentViewFitWidth,		/* each page as wide as the view (the first) */
	WMDocumentViewFitPage		/* each page whole in the view */
} WMDocumentViewFit;

WMDocumentViewFit WMGetDocumentViewFit(WMDocumentView *view);
void WMSetDocumentViewFit(WMDocumentView *view, WMDocumentViewFit fit);

/*
 * The next match of needle after the one shown (or from the page in
 * sight), across the pages and round to the first: highlighted and
 * brought into sight. options: SXFindIgnoreCase,
 * SXFindBackwards, SXFindWholeWords. False when there is
 * none.
 */
Bool WMFindInDocumentView(WMDocumentView *view, const char *needle, unsigned options);
void WMClearDocumentViewFind(WMDocumentView *view);

/* the text selected, a new string (wfree); NULL when nothing is */
char *WMGetDocumentViewSelection(WMDocumentView *view);
void WMClearDocumentViewSelection(WMDocumentView *view);

/* the page under a point of the view (its own coordinates) and the point of that page, in points; False: none */
Bool WMDocumentViewPagePoint(WMDocumentView *view, int x, int y, int *page, double *px, double *py);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
