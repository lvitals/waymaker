/*
 * documentview.h -- the pages of a document, scrolled as one: the widget of docview (documentview.c)
 *
 * A widget that shows any document the engine reads (Quill/Quill.h): its
 * pages one under the other, at a zoom or fitted to the width or to a
 * whole page, drawn as they come into sight and kept drawn for a while.
 * Text is selected by dragging (a word by a double click) and copied
 * with Ctrl+C or the primary selection; links are followed by a click,
 * those to a page of the document by the view itself, the others given
 * to the program. Search highlights each match and brings it into sight.
 *
 * The view owns the document it shows. When the document's file changes
 * on disk (an event of its folder: no polling) the view opens it again
 * in place, the page and zoom kept, unless the document has changes of
 * its own not saved: then it only tells the program.
 *
 * Keys, when it has the keyboard focus: Page Up, Page Down and Space a
 * screen, Up and Down a line, Home and End the first and last page,
 * Ctrl+C copy.
 *
 * A widget of the program's own, made with libwings' public API for
 * custom widgets (W_RegisterUserWidget, WMCreateView).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef DOCVIEW_DOCUMENTVIEW_H
#define DOCVIEW_DOCUMENTVIEW_H

#include <WINGs/WINGs.h>
#include <Quill/Quill.h>

typedef struct DocumentView DocumentView;

#define DocumentViewMinZoom 0.1
#define DocumentViewMaxZoom 8.0

/* what the view tells the program (SetDocumentViewAction) */
typedef enum {
	DocumentViewPageChanged,	/* another page is in the middle of the view */
	DocumentViewZoomChanged,
	DocumentViewSelectionChanged,
	DocumentViewReloaded,		/* opened again from its file: GetDocumentViewDocument is a new one */
	DocumentViewFileChanged	/* its file changed, but the document has changes of its own: not opened again */
} DocumentViewEvent;

typedef void DocumentViewAction(DocumentView *view, DocumentViewEvent event, void *data);
/* a link to an address (WMDocumentLinkURI) was clicked */
typedef void DocumentViewLinkAction(DocumentView *view, const char *uri, void *data);

DocumentView *CreateDocumentView(WMWidget *parent);

/* the document shown, NULL for none: the view owns it from now on and closes it when it lets it go */
void SetDocumentViewDocument(DocumentView *view, QLDocument *doc);
QLDocument *GetDocumentViewDocument(DocumentView *view);
/* the document was edited or saved by the program: its pages read again, the page shown kept */
void DocumentViewDocumentChanged(DocumentView *view);

void SetDocumentViewAction(DocumentView *view, DocumentViewAction *action, void *data);
void SetDocumentViewLinkAction(DocumentView *view, DocumentViewLinkAction *action, void *data);

/* the page in the middle of the view */
int GetDocumentViewPage(DocumentView *view);
/* page brought to the top of the view */
void ShowDocumentViewPage(DocumentView *view, int page);
/* the point (x, y) of page, in points, brought to the top left of the view; negative: the page's top */
void ShowDocumentViewPoint(DocumentView *view, int page, double x, double y);
/* a screen down (screens 1) or up (-1) */
void ScrollDocumentViewScreens(DocumentView *view, int screens);

/* 1 shows a page at its size on a screen of 96 pixels an inch */
double GetDocumentViewZoom(DocumentView *view);
void SetDocumentViewZoom(DocumentView *view, double zoom);
/*
 * The zoom made to fit the view, whatever its size becomes; a zoom set
 * (SetDocumentViewZoom) stops fitting. Each page is fitted on its own:
 * a cover scanned larger is shown as wide as the other pages.
 * GetDocumentViewZoom then gives the zoom of the page in the middle.
 */
typedef enum {
	DocumentViewFitNone,		/* the zoom as set */
	DocumentViewFitWidth,		/* each page as wide as the view (the first) */
	DocumentViewFitPage		/* each page whole in the view */
} DocumentViewFit;

DocumentViewFit GetDocumentViewFit(DocumentView *view);
void SetDocumentViewFit(DocumentView *view, DocumentViewFit fit);

/*
 * The next match of needle after the one shown (or from the page in
 * sight), across the pages and round to the first: highlighted and
 * brought into sight. options: SXFindIgnoreCase,
 * SXFindBackwards, SXFindWholeWords. False when there is
 * none.
 */
Bool FindInDocumentView(DocumentView *view, const char *needle, unsigned options);
void ClearDocumentViewFind(DocumentView *view);

/* the text selected, a new string (wfree); NULL when nothing is */
char *GetDocumentViewSelection(DocumentView *view);
void ClearDocumentViewSelection(DocumentView *view);

/* the page under a point of the view (its own coordinates) and the point of that page, in points; False: none */
Bool DocumentViewPagePoint(DocumentView *view, int x, int y, int *page, double *px, double *py);

#endif
