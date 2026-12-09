/*
 * wdocumentview.c -- WMDocumentView: the pages of a document, scrolled as one
 *
 * A scroll view whose content is a canvas as tall as all the pages, one
 * under the other with a gap around each. A page is drawn by the engine
 * (WMRenderDocumentPage) when it comes into sight, at the screen's
 * resolution, and kept among the last CACHED_PAGES drawn. Its text and
 * links (WMGetDocumentPageText, WMGetDocumentPageLinks) are read the
 * first time the pointer or a search needs them and kept until the
 * document changes.
 *
 * Coordinates: the canvas is in logical pixels; a page's points become
 * them by the zoom times the CSS reference resolution, so zoom 1 shows a
 * page at its printed size on a screen of 96 pixels an inch.
 *
 * The file is watched through its folder (WMWatchFolder): editors save
 * by writing the file or by renaming a new one onto it, and both come as
 * a change of its name there. The file's identity (device, inode, size,
 * time) as last read tells a real change from the view's own saves.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <WINGs/WDocumentView.h>
#include <WINGs/WEngines.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wctype.h>

#define PAGE_GAP 12		/* logical pixels between pages and around them */
#define SHADOW_OFFSET 2		/* the shadow under a page */
#define CACHED_PAGES 16		/* pages kept drawn; the least recently painted are dropped first */
#define LINE_SCROLL 40		/* what Up, Down and a click on a scroller's arrow move, logical pixels */
#define DRAG_THRESHOLD 3	/* a press that moves more than this is a drag, not a click */
/* how much of the paper a highlight hides: the text shows through */
#define SELECTION_ALPHA 0x5000
#define MATCH_ALPHA 0x7000
/* a page whose size cannot be read takes the place of ISO 216 A4 (210 x 297 mm), in points */
#define PLACEHOLDER_PAGE_WIDTH 595.28
#define PLACEHOLDER_PAGE_HEIGHT 841.89
/* zoom 1 shows a page at its size on a screen of the CSS reference resolution */
#define SCREEN_PIXELS_PER_POINT (WMDocumentCSSPixelsPerInch / WMDocumentPointsPerInch)
#define OPAQUE_ARGB 0xff000000u
#define FULL_ALPHA 0xffff
#define MAX_HIGHLIGHT_BOXES 64	/* the lines of one selection or match painted */

/* a page drawn at a resolution, ready to paint */
typedef struct {
	int page;
	double pixelsPerPoint;
	uint32_t *pixels;
	unsigned width, height;
	unsigned long lastUse;
} CachedPage;

/* what a file was when it was read: a change on disk is a change of these */
typedef struct {
	dev_t device;
	ino_t inode;
	off_t size;
	struct timespec modified;
	Bool exists;
} FileIdentity;

typedef struct W_DocumentView {
	W_Class widgetClass;
	W_View *view;

	WMScrollView *scroll;
	W_View *canvas;

	WMDocument *doc;
	/* the layout: every page's size in points, its zoom and its top in the canvas */
	WMDocumentSize *sizes;
	double *pageZoom;	/* the zoom set; when fitting, each page's own, so that each one fits */
	int *pageTop;
	int pageCount, contentWidth, contentHeight;
	double zoom;
	WMDocumentViewFit fit;
	int shownPage;		/* the page last told (WMDocumentViewPageChanged) */

	CachedPage cache[CACHED_PAGES];
	unsigned long paintClock;
	WMDocumentText **texts;		/* a page's text, read when first needed */
	WMDocumentLinks **links;

	/* the selection: characters of one page */
	int selectionPage, selectionFirst, selectionCount;
	/* a press of the first button: where, on what */
	Bool pressed, dragging;
	int pressX, pressY, pressPage;
	double anchorX, anchorY;	/* the point of the page pressed, points */
	const WMDocumentLink *pressedLink;

	/* the match of the last search */
	int matchPage, matchFirst, matchLength;

	/* the file, watched */
	char *path;
	W_FolderWatch *watch;
	FileIdentity known;

	WMDocumentViewAction *action;
	void *actionData;
	WMDocumentViewLinkAction *linkAction;
	void *linkData;
} DocumentView;

static void relayout(DocumentView *dv);

/* ------------------------------------------------------------------ */
/* What is kept of the pages                                          */
/* ------------------------------------------------------------------ */

static void dropCache(DocumentView *dv)
{
	for (int i = 0; i < CACHED_PAGES; i++) {
		wfree(dv->cache[i].pixels);
		memset(&dv->cache[i], 0, sizeof(CachedPage));
	}
}

static void dropPageContents(DocumentView *dv)
{
	for (int i = 0; i < dv->pageCount; i++) {
		WMFreeDocumentText(dv->texts ? dv->texts[i] : NULL);
		WMFreeDocumentLinks(dv->links ? dv->links[i] : NULL);
	}
	wfree(dv->texts);
	wfree(dv->links);
	dv->texts = NULL;
	dv->links = NULL;
	dv->pressedLink = NULL;
}

/* an RImage drawn on paper (opaque) as ARGB pixels */
static uint32_t *toARGB(RImage *image)
{
	int bpp = image->format == RRGBAFormat ? 4 : 3;
	size_t count = (size_t)image->width * (size_t)image->height;
	uint32_t *pixels = wmalloc(count * sizeof(uint32_t));
	const unsigned char *s = image->data;

	for (size_t i = 0; i < count; i++, s += bpp)
		pixels[i] = OPAQUE_ARGB | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
	return pixels;
}

/* page drawn at pixelsPerPoint: from the cache, else drawn now in the slot used longest ago */
static CachedPage *drawnPage(DocumentView *dv, int page, double pixelsPerPoint, WMDocumentStatus *status)
{
	CachedPage *slot = &dv->cache[0];
	RImage *image;

	*status = WMDocumentOK;
	for (int i = 0; i < CACHED_PAGES; i++) {
		CachedPage *c = &dv->cache[i];

		if (c->pixels && c->page == page && c->pixelsPerPoint == pixelsPerPoint) {
			c->lastUse = ++dv->paintClock;
			return c;
		}
		if (c->lastUse < slot->lastUse)
			slot = c;
	}
	image = WMRenderDocumentPage(dv->doc, page, pixelsPerPoint, status);
	if (image == NULL)
		return NULL;
	wfree(slot->pixels);
	slot->page = page;
	slot->pixelsPerPoint = pixelsPerPoint;
	slot->pixels = toARGB(image);
	slot->width = (unsigned)image->width;
	slot->height = (unsigned)image->height;
	slot->lastUse = ++dv->paintClock;
	RReleaseImage(image);
	return slot;
}

static WMDocumentText *pageText(DocumentView *dv, int page)
{
	if (dv->doc == NULL || page < 0 || page >= dv->pageCount)
		return NULL;
	if (dv->texts == NULL)
		dv->texts = wmalloc(sizeof(WMDocumentText *) * (size_t)dv->pageCount);
	if (dv->texts[page] == NULL)
		dv->texts[page] = WMGetDocumentPageText(dv->doc, page, NULL);
	return dv->texts[page];
}

static WMDocumentLinks *pageLinks(DocumentView *dv, int page)
{
	if (dv->doc == NULL || page < 0 || page >= dv->pageCount)
		return NULL;
	if (dv->links == NULL)
		dv->links = wmalloc(sizeof(WMDocumentLinks *) * (size_t)dv->pageCount);
	if (dv->links[page] == NULL)
		dv->links[page] = WMGetDocumentPageLinks(dv->doc, page, NULL);
	return dv->links[page];
}

/* ------------------------------------------------------------------ */
/* Layout                                                             */
/* ------------------------------------------------------------------ */

/* how many logical pixels a point of page is */
static double pixelsPerPoint(const DocumentView *dv, int page)
{
	return dv->pageZoom[page] * SCREEN_PIXELS_PER_POINT;
}

static int pageWidthPixels(const DocumentView *dv, int page)
{
	return (int)lround(dv->sizes[page].width * pixelsPerPoint(dv, page));
}

static int pageHeightPixels(const DocumentView *dv, int page)
{
	return (int)lround(dv->sizes[page].height * pixelsPerPoint(dv, page));
}

static int pageLeft(const DocumentView *dv, int page)
{
	return (dv->contentWidth - pageWidthPixels(dv, page)) / 2;
}

/* every page's size in points, the ones that cannot be read as the placeholder */
static void measurePages(DocumentView *dv)
{
	wfree(dv->sizes);
	wfree(dv->pageZoom);
	wfree(dv->pageTop);
	dv->pageCount = dv->doc ? WMDocumentPageCount(dv->doc) : 0;
	dv->sizes = wmalloc((size_t)(dv->pageCount + 1) * sizeof(WMDocumentSize));
	dv->pageZoom = wmalloc((size_t)(dv->pageCount + 1) * sizeof(double));
	dv->pageTop = wmalloc((size_t)(dv->pageCount + 1) * sizeof(int));
	for (int i = 0; i < dv->pageCount; i++) {
		if (WMGetDocumentPageSize(dv->doc, i, &dv->sizes[i]) != WMDocumentOK) {
			dv->sizes[i].width = PLACEHOLDER_PAGE_WIDTH;
			dv->sizes[i].height = PLACEHOLDER_PAGE_HEIGHT;
		}
	}
}

static double clampZoom(double zoom)
{
	return fmax(WMDocumentViewMinZoom, fmin(WMDocumentViewMaxZoom, zoom));
}


static void tell(DocumentView *dv, WMDocumentViewEvent event)
{
	if (dv->action)
		dv->action(dv, event, dv->actionData);
}

/*
 * The zoom that makes page fit: as wide as the view, and with a whole
 * page also as tall. Each page its own: pages of one book are often of
 * different sizes (a cover scanned larger, a spread across two pages),
 * and each is shown fitted all the same.
 */
static double fittedZoom(const DocumentView *dv, WMRect visible, int page)
{
	double width = ((int)visible.size.width - 2 * PAGE_GAP) / (dv->sizes[page].width * SCREEN_PIXELS_PER_POINT);
	double height = ((int)visible.size.height - 2 * PAGE_GAP) / (dv->sizes[page].height * SCREEN_PIXELS_PER_POINT);

	return clampZoom(dv->fit == WMDocumentViewFitPage ? fmin(width, height) : width);
}

/* the pages placed at their zoom (fitted to the view's size, or the one set), the canvas sized to them */
static void relayout(DocumentView *dv)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);
	int y = PAGE_GAP, widest = 0;

	for (int i = 0; i < dv->pageCount; i++)
		dv->pageZoom[i] = dv->fit != WMDocumentViewFitNone ? fittedZoom(dv, visible, i) : dv->zoom;
	for (int i = 0; i < dv->pageCount; i++) {
		dv->pageTop[i] = y;
		y += pageHeightPixels(dv, i) + PAGE_GAP;
		widest = WMAX(widest, pageWidthPixels(dv, i));
	}
	dv->contentWidth = WMAX((int)visible.size.width, widest + 2 * PAGE_GAP);
	dv->contentHeight = WMAX((int)visible.size.height, y);
	W_ResizeView(dv->canvas, (unsigned)dv->contentWidth, (unsigned)dv->contentHeight);
	W_InvalidateView(dv->canvas);
}

/* the page at a height of the canvas: the one whose gap above it or body it is in */
static int pageAtHeight(const DocumentView *dv, int y)
{
	for (int i = dv->pageCount - 1; i > 0; i--)
		if (dv->pageTop[i] - PAGE_GAP / 2 <= y)
			return i;
	return 0;
}

int WMGetDocumentViewPage(WMDocumentView *dv)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);

	return dv->pageCount ? pageAtHeight(dv, visible.pos.y + (int)visible.size.height / 2) : 0;
}

static void scrollTo(DocumentView *dv, int x, int y)
{
	WMScrollViewScrollPoint(dv->scroll, wmkpoint(x, y));
}

void WMShowDocumentViewPoint(WMDocumentView *dv, int page, double x, double y)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);
	int left, top;

	if (dv->pageCount == 0)
		return;
	page = WMAX(0, WMIN(dv->pageCount - 1, page));
	left = x < 0 ? visible.pos.x : pageLeft(dv, page) + (int)lround(x * pixelsPerPoint(dv, page));
	top = y < 0 ? dv->pageTop[page] - PAGE_GAP : dv->pageTop[page] + (int)lround(y * pixelsPerPoint(dv, page));
	scrollTo(dv, left, top);
}

void WMShowDocumentViewPage(WMDocumentView *dv, int page)
{
	WMShowDocumentViewPoint(dv, page, -1, -1);
}

void WMScrollDocumentViewScreens(WMDocumentView *dv, int screens)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);

	scrollTo(dv, visible.pos.x, visible.pos.y + screens * ((int)visible.size.height - PAGE_GAP));
}

/*
 * What is in the middle of the view, as a page and the point of it in
 * points: a new layout brings it back to the middle.
 */
static void middlePoint(const DocumentView *dv, int *page, double *x, double *y)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);
	int cx = visible.pos.x + (int)visible.size.width / 2, cy = visible.pos.y + (int)visible.size.height / 2;

	*page = dv->pageCount ? pageAtHeight(dv, cy) : 0;
	*x = dv->pageCount ? (cx - pageLeft(dv, *page)) / pixelsPerPoint(dv, *page) : 0;
	*y = dv->pageCount ? (cy - dv->pageTop[*page]) / pixelsPerPoint(dv, *page) : 0;
}

static void centreOn(DocumentView *dv, int page, double x, double y)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);

	if (dv->pageCount == 0)
		return;
	scrollTo(dv, pageLeft(dv, page) + (int)lround(x * pixelsPerPoint(dv, page)) - (int)visible.size.width / 2,
		 dv->pageTop[page] + (int)lround(y * pixelsPerPoint(dv, page)) - (int)visible.size.height / 2);
}

/* the place kept across a new layout: a whole page fitted shows the page in the middle; else that point stays */
static void keepPlace(DocumentView *dv, int page, double x, double y)
{
	if (dv->fit == WMDocumentViewFitPage)
		WMShowDocumentViewPage(dv, page);
	else
		centreOn(dv, page, x, y);
}

/* a new zoom, what is in the middle of the view staying there */
static void applyZoom(DocumentView *dv, WMDocumentViewFit fit, double zoom)
{
	int page;
	double x, y, before = WMGetDocumentViewZoom(dv);
	WMDocumentViewFit fitBefore = dv->fit;

	middlePoint(dv, &page, &x, &y);
	dv->fit = fit;
	dv->zoom = clampZoom(zoom);
	relayout(dv);
	keepPlace(dv, page, x, y);
	if (WMGetDocumentViewZoom(dv) != before || dv->fit != fitBefore)
		tell(dv, WMDocumentViewZoomChanged);
}

/* the zoom set, or when fitting the one of the page in the middle */
double WMGetDocumentViewZoom(WMDocumentView *dv)
{
	if (dv->fit != WMDocumentViewFitNone && dv->pageCount)
		return dv->pageZoom[WMGetDocumentViewPage(dv)];
	return dv->zoom;
}

void WMSetDocumentViewZoom(WMDocumentView *dv, double zoom)
{
	applyZoom(dv, WMDocumentViewFitNone, zoom);
}

WMDocumentViewFit WMGetDocumentViewFit(WMDocumentView *dv)
{
	return dv->fit;
}

void WMSetDocumentViewFit(WMDocumentView *dv, WMDocumentViewFit fit)
{
	applyZoom(dv, fit, dv->zoom);
}

/* ------------------------------------------------------------------ */
/* Points                                                             */
/* ------------------------------------------------------------------ */

/* the page under a point of the canvas, and the point of the page; False outside every page */
static Bool canvasToPage(const DocumentView *dv, int x, int y, int *page, double *px, double *py)
{
	for (int i = 0; i < dv->pageCount; i++) {
		int left = pageLeft(dv, i), top = dv->pageTop[i];

		if (x >= left && x < left + pageWidthPixels(dv, i) && y >= top && y < top + pageHeightPixels(dv, i)) {
			*page = i;
			*px = (x - left) / pixelsPerPoint(dv, i);
			*py = (y - top) / pixelsPerPoint(dv, i);
			return True;
		}
	}
	return False;
}

/* a point of the canvas on a given page, past its edges too */
static void canvasToPageOf(const DocumentView *dv, int page, int x, int y, double *px, double *py)
{
	*px = (x - pageLeft(dv, page)) / pixelsPerPoint(dv, page);
	*py = (y - dv->pageTop[page]) / pixelsPerPoint(dv, page);
}

Bool WMDocumentViewPagePoint(WMDocumentView *dv, int x, int y, int *page, double *px, double *py)
{
	WMPoint view = WMGetViewScreenPosition(dv->view), canvas = WMGetViewScreenPosition(dv->canvas);

	return canvasToPage(dv, x + view.x - canvas.x, y + view.y - canvas.y, page, px, py);
}

/* a rectangle of a page in the canvas */
static WMRect pageRectToCanvas(const DocumentView *dv, int page, const WMDocumentRect *r)
{
	double ppp = pixelsPerPoint(dv, page);
	int x0 = pageLeft(dv, page) + (int)floor(r->x0 * ppp), y0 = dv->pageTop[page] + (int)floor(r->y0 * ppp);
	int x1 = pageLeft(dv, page) + (int)ceil(r->x1 * ppp), y1 = dv->pageTop[page] + (int)ceil(r->y1 * ppp);

	return wmkrect(x0, y0, (unsigned)WMAX(1, x1 - x0), (unsigned)WMAX(1, y1 - y0));
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

/* the accent of the palette, alpha as given: a highlight over the paper */
static WMColor *highlight(WMScreen *scr, unsigned short alpha)
{
	return WMCreateRGBAColor(scr, WMRedComponentOfColor(scr->accent), WMGreenComponentOfColor(scr->accent),
				 WMBlueComponentOfColor(scr->accent), alpha, True);
}

static void paintRange(DocumentView *dv, WMPainter *p, WMColor *color, int page, int first, int count, Bool outline)
{
	WMDocumentText *text = pageText(dv, page);
	WMDocumentRect boxes[MAX_HIGHLIGHT_BOXES];
	int n;

	if (text == NULL || count <= 0)
		return;
	n = WMIN(MAX_HIGHLIGHT_BOXES, WMDocumentTextRangeBoxes(text, first, count, boxes, MAX_HIGHLIGHT_BOXES));
	for (int i = 0; i < n; i++) {
		WMRect r = pageRectToCanvas(dv, page, &boxes[i]);

		WMPaintFillRect(p, color, r.pos.x, r.pos.y, r.size.width, r.size.height);
		if (outline)
			WMPaintRect(p, dv->view->screen->accent, r.pos.x, r.pos.y, r.size.width, r.size.height);
	}
}

static void paintCanvas(WMView *view, WMPainter *p, void *data)
{
	DocumentView *dv = data;
	WMScreen *scr = view->screen;
	WMSize size = WMGetViewSize(view);
	WMRect clip = WMPainterGetClip(p);
	double deviceScale = WMPainterDeviceScale(p);

	WMPaintFillRect(p, scr->darkGray, 0, 0, size.width, size.height);
	for (int i = 0; i < dv->pageCount; i++) {
		int x = pageLeft(dv, i), y = dv->pageTop[i], w = pageWidthPixels(dv, i), h = pageHeightPixels(dv, i);
		WMDocumentStatus status;
		CachedPage *drawn;

		if (y + h + SHADOW_OFFSET < clip.pos.y || y > clip.pos.y + (int)clip.size.height)
			continue;
		WMPaintFillRect(p, scr->black, x + SHADOW_OFFSET, y + SHADOW_OFFSET, (unsigned)w, (unsigned)h);
		drawn = drawnPage(dv, i, pixelsPerPoint(dv, i) * deviceScale, &status);
		if (drawn) {
			WMPaintDeviceARGB(p, drawn->pixels, drawn->width, drawn->height, drawn->width, x, y);
		} else {
			const char *why = _(WMDocumentStatusString(status));
			WMFont *font = scr->normalFont;

			WMPaintFillRect(p, scr->white, x, y, (unsigned)w, (unsigned)h);
			WMPaintText(p, font, scr->text, x, y + (h - (int)WMFontHeight(font)) / 2, w, WACenter, True, why,
				    (int)strlen(why));
		}
		if (i == dv->selectionPage) {
			WMColor *c = highlight(scr, SELECTION_ALPHA);

			paintRange(dv, p, c, i, dv->selectionFirst, dv->selectionCount, False);
			WMReleaseColor(c);
		}
		if (i == dv->matchPage) {
			WMColor *c = highlight(scr, MATCH_ALPHA);

			paintRange(dv, p, c, i, dv->matchFirst, dv->matchLength, True);
			WMReleaseColor(c);
		}
	}
}

/* ------------------------------------------------------------------ */
/* Selection                                                          */
/* ------------------------------------------------------------------ */

static void setSelection(DocumentView *dv, int page, int first, int count)
{
	if (count <= 0)
		page = -1;
	if (page == dv->selectionPage && first == dv->selectionFirst && count == dv->selectionCount)
		return;
	dv->selectionPage = page;
	dv->selectionFirst = page < 0 ? 0 : first;
	dv->selectionCount = page < 0 ? 0 : count;
	W_InvalidateView(dv->canvas);
	tell(dv, WMDocumentViewSelectionChanged);
}

char *WMGetDocumentViewSelection(WMDocumentView *dv)
{
	WMDocumentText *text = dv->selectionPage >= 0 ? pageText(dv, dv->selectionPage) : NULL;

	return text ? WMCopyDocumentText(text, dv->selectionFirst, dv->selectionCount) : NULL;
}

void WMClearDocumentViewSelection(WMDocumentView *dv)
{
	setSelection(dv, -1, 0, 0);
}

/* the selection offered as the primary selection (what a middle click pastes) */
static void offerSelection(DocumentView *dv, WMSelectionType which)
{
	char *text = WMGetDocumentViewSelection(dv);

	if (text) {
		WMSetSelectionText(dv->canvas, which, text);
		wfree(text);
	}
}

static unsigned codeAt(WMDocumentText *text, int index)
{
	const char *s = WMDocumentTextString(text);
	size_t at = WMDocumentTextCharOffset(text, index), end = WMDocumentTextCharOffset(text, index + 1);
	unsigned c = 0;

	if (end > at)
		wutf8_decode(s + at, end - at, &c);
	return c;
}

/* a double click: the word under the point */
static void selectWord(DocumentView *dv, int page, double x, double y)
{
	WMDocumentText *text = pageText(dv, page);
	int at = text ? WMDocumentTextCharAt(text, x, y) : -1, first, last, n;

	if (at < 0 || !iswalnum((wint_t)codeAt(text, at)))
		return;
	n = WMDocumentTextLength(text);
	for (first = at; first > 0 && iswalnum((wint_t)codeAt(text, first - 1)); first--)
		;
	for (last = at; last + 1 < n && iswalnum((wint_t)codeAt(text, last + 1)); last++)
		;
	setSelection(dv, page, first, last - first + 1);
	offerSelection(dv, WMSelectionPrimary);
}

/* ------------------------------------------------------------------ */
/* Search                                                             */
/* ------------------------------------------------------------------ */

void WMClearDocumentViewFind(WMDocumentView *dv)
{
	if (dv->matchPage >= 0)
		W_InvalidateView(dv->canvas);
	dv->matchPage = -1;
	dv->matchFirst = dv->matchLength = 0;
}

/* the match brought into sight: its first line in the middle of the view */
static void showMatch(DocumentView *dv)
{
	WMDocumentText *text = pageText(dv, dv->matchPage);
	WMDocumentRect box;

	if (text == NULL || WMDocumentTextRangeBoxes(text, dv->matchFirst, dv->matchLength, &box, 1) == 0)
		return;
	centreOn(dv, dv->matchPage, (box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2);
}

Bool WMFindInDocumentView(WMDocumentView *dv, const char *needle, unsigned options)
{
	Bool backwards = (options & WMDocumentFindBackwards) != 0;
	int start, from;

	if (dv->pageCount == 0 || needle == NULL || *needle == 0) {
		WMClearDocumentViewFind(dv);
		return False;
	}
	/* from the match shown, past it; else from the page in sight */
	if (dv->matchPage >= 0) {
		start = dv->matchPage;
		from = backwards ? dv->matchFirst : dv->matchFirst + dv->matchLength;
	} else {
		start = WMGetDocumentViewPage(dv);
		from = backwards ? -1 : 0;
	}
	/* every page once, round the document, and the first one again for what lies before from */
	for (int k = 0; k <= dv->pageCount; k++) {
		int page = ((start + (backwards ? -k : k)) % dv->pageCount + dv->pageCount) % dv->pageCount;
		WMDocumentText *text = pageText(dv, page);
		int length, at;

		if (text == NULL)
			continue;
		if (k > 0 || from < 0)
			from = backwards ? WMDocumentTextLength(text) : 0;
		at = WMFindDocumentText(text, needle, from, options, &length);
		if (at >= 0) {
			W_InvalidateView(dv->canvas);
			dv->matchPage = page;
			dv->matchFirst = at;
			dv->matchLength = length;
			showMatch(dv);
			return True;
		}
	}
	WMClearDocumentViewFind(dv);
	return False;
}

/* ------------------------------------------------------------------ */
/* Pointer and keys                                                   */
/* ------------------------------------------------------------------ */

/* the link under a point of the canvas; NULL for none */
static const WMDocumentLink *linkAt(DocumentView *dv, int x, int y)
{
	int page;
	double px, py;
	WMDocumentLinks *links;

	if (!canvasToPage(dv, x, y, &page, &px, &py) || (links = pageLinks(dv, page)) == NULL)
		return NULL;
	return WMDocumentLinkAtPoint(links, px, py);
}

static void followLink(DocumentView *dv, const WMDocumentLink *link)
{
	if (link->kind == WMDocumentLinkPage)
		WMShowDocumentViewPoint(dv, link->page, link->x, link->y);
	else if (link->uri && dv->linkAction)
		dv->linkAction(dv, link->uri, dv->linkData);
}

/* the cursor for what is under the pointer: a hand over a link, a beam over text */
static void updateCursor(DocumentView *dv, int x, int y)
{
	int page;
	double px, py;
	WMCursorShape shape = WCDefault;

	if (linkAt(dv, x, y)) {
		shape = WCPointer;
	} else if (canvasToPage(dv, x, y, &page, &px, &py)) {
		WMDocumentText *text = pageText(dv, page);
		int at = text ? WMDocumentTextCharAt(text, px, py) : -1;

		if (at >= 0) {
			WMDocumentRect box = WMDocumentTextCharBox(text, at);

			if (px >= box.x0 && px <= box.x1 && py >= box.y0 && py <= box.y1)
				shape = WCText;
		}
	}
	WMSetViewCursor(dv->canvas, shape);
}

static void pressed(DocumentView *dv, WMEvent *event)
{
	int page;
	double px, py;

	if (dv->view->flags.acceptsFocus)
		W_SetFocusOfTopLevel(W_TopLevelOfView(dv->view), dv->view);
	dv->pressed = True;
	dv->dragging = False;
	dv->pressX = event->x;
	dv->pressY = event->y;
	dv->pressedLink = linkAt(dv, event->x, event->y);
	dv->pressPage = -1;
	if (canvasToPage(dv, event->x, event->y, &page, &px, &py)) {
		dv->pressPage = page;
		dv->anchorX = px;
		dv->anchorY = py;
		if (WMIsDoubleClick(event)) {
			selectWord(dv, page, px, py);
			dv->pressed = False;
		}
	}
}

static void dragged(DocumentView *dv, WMEvent *event)
{
	WMDocumentText *text;
	double px, py;
	int first, count;

	if (!dv->dragging && abs(event->x - dv->pressX) <= DRAG_THRESHOLD && abs(event->y - dv->pressY) <= DRAG_THRESHOLD)
		return;
	dv->dragging = True;
	dv->pressedLink = NULL;
	if (dv->pressPage < 0 || (text = pageText(dv, dv->pressPage)) == NULL)
		return;
	/* the selection stays on the page the drag began on */
	canvasToPageOf(dv, dv->pressPage, event->x, event->y, &px, &py);
	WMDocumentTextSelect(text, dv->anchorX, dv->anchorY, px, py, &first, &count);
	setSelection(dv, dv->pressPage, first, count);
}

static void released(DocumentView *dv, WMEvent *event)
{
	if (!dv->pressed)
		return;
	dv->pressed = False;
	if (dv->dragging) {
		offerSelection(dv, WMSelectionPrimary);
		return;
	}
	/* a click: a link followed, else the selection let go */
	if (dv->pressedLink && dv->pressedLink == linkAt(dv, event->x, event->y))
		followLink(dv, dv->pressedLink);
	else
		WMClearDocumentViewSelection(dv);
	dv->pressedLink = NULL;
}

static void handleCanvasEvents(WMEvent *event, void *data)
{
	DocumentView *dv = data;

	switch (event->type) {
	case ButtonPress:
		if (event->button == Button1)
			pressed(dv, event);
		break;
	case ButtonRelease:
		if (event->button == Button1)
			released(dv, event);
		break;
	case MotionNotify:
		if (dv->pressed && (event->state & Button1Mask))
			dragged(dv, event);
		else
			updateCursor(dv, event->x, event->y);
		break;
	}
}

static void keyPressed(DocumentView *dv, WMEvent *event)
{
	WMRect visible = WMGetScrollViewVisibleRect(dv->scroll);

	if (event->state & ControlMask) {
		/* the keysym of a Latin-1 letter is its code */
		if (event->keysym == 'c' || event->keysym == 'C')
			offerSelection(dv, WMSelectionClipboard);
		return;
	}
	switch (event->keysym) {
	case WK_Page_Down:
	case WK_space:
		WMScrollDocumentViewScreens(dv, 1);
		break;
	case WK_Page_Up:
		WMScrollDocumentViewScreens(dv, -1);
		break;
	case WK_Down:
		scrollTo(dv, visible.pos.x, visible.pos.y + LINE_SCROLL);
		break;
	case WK_Up:
		scrollTo(dv, visible.pos.x, visible.pos.y - LINE_SCROLL);
		break;
	case WK_Home:
		WMShowDocumentViewPage(dv, 0);
		break;
	case WK_End:
		WMShowDocumentViewPage(dv, dv->pageCount - 1);
		break;
	}
}

/* ------------------------------------------------------------------ */
/* The file                                                           */
/* ------------------------------------------------------------------ */

static FileIdentity identityOf(const char *path)
{
	FileIdentity id;
	struct stat st;

	memset(&id, 0, sizeof(id));
	if (path && stat(path, &st) == 0) {
		id.device = st.st_dev;
		id.inode = st.st_ino;
		id.size = st.st_size;
		id.modified = st.st_mtim;
		id.exists = True;
	}
	return id;
}

static Bool sameFile(const FileIdentity *a, const FileIdentity *b)
{
	return a->exists == b->exists && a->device == b->device && a->inode == b->inode && a->size == b->size
	       && a->modified.tv_sec == b->modified.tv_sec && a->modified.tv_nsec == b->modified.tv_nsec;
}

static void showDocument(DocumentView *dv, WMDocument *doc, int page, double x, double y, Bool centred);
static void watchFile(DocumentView *dv);

/* the document opened again from its file, in place */
static void reload(DocumentView *dv)
{
	WMDocument *fresh = WMOpenDocument(dv->path, WMSextantPlatform(), NULL);
	int page;
	double x, y;

	if (fresh == NULL)
		return;		/* written halfway: the end of the writing is another event */
	middlePoint(dv, &page, &x, &y);
	showDocument(dv, fresh, page, x, y, True);
	tell(dv, WMDocumentViewReloaded);
}

static const char *baseName(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash ? slash + 1 : path;
}

static void folderChanged(const char *dir, const char *name, int what, void *data)
{
	DocumentView *dv = data;
	FileIdentity now;

	(void)dir;
	if (name == NULL || strcmp(name, baseName(dv->path)) != 0 || (what != W_FOLDER_ADDED && what != W_FOLDER_CHANGED))
		return;
	now = identityOf(dv->path);
	if (!now.exists || sameFile(&now, &dv->known))
		return;		/* gone for a moment (a rename coming), or the view's own reading */
	dv->known = now;
	if (WMIsDocumentModified(dv->doc))
		tell(dv, WMDocumentViewFileChanged);
	else
		reload(dv);
}

static void unwatchFile(DocumentView *dv)
{
	if (dv->watch)
		W_UnwatchFolder(dv->watch);
	dv->watch = NULL;
	wfree(dv->path);
	dv->path = NULL;
}

/* the document's file watched through its folder, its identity noted */
static void watchFile(DocumentView *dv)
{
	const char *path = dv->doc ? WMGetDocumentPath(dv->doc) : NULL;
	char *dir;

	if (path && dv->path && strcmp(path, dv->path) == 0) {
		dv->known = identityOf(dv->path);
		return;		/* the same file: the same watch */
	}
	unwatchFile(dv);
	if (path == NULL)
		return;
	dv->path = wstrdup(path);
	dv->known = identityOf(path);
	dir = strrchr(dv->path, '/') ? wstrndup(dv->path, (size_t)(strrchr(dv->path, '/') - dv->path)) : wstrdup(".");
	dv->watch = W_WatchFolder(*dir ? dir : "/", folderChanged, dv);
	wfree(dir);
}

/* ------------------------------------------------------------------ */
/* The document                                                       */
/* ------------------------------------------------------------------ */

static void forgetPages(DocumentView *dv)
{
	dropCache(dv);
	dropPageContents(dv);
	dv->selectionPage = dv->matchPage = -1;
	dv->selectionCount = dv->matchLength = 0;
	dv->pressed = False;
}

/* doc shown (the one before closed unless it is the same), what was at the point (page, x, y) brought back */
static void showDocument(DocumentView *dv, WMDocument *doc, int page, double x, double y, Bool centred)
{
	forgetPages(dv);
	if (doc != dv->doc) {
		WMCloseDocument(dv->doc);
		dv->doc = doc;
	}
	measurePages(dv);
	relayout(dv);
	if (centred)
		centreOn(dv, WMIN(page, WMAX(0, dv->pageCount - 1)), x, y);
	else
		WMShowDocumentViewPage(dv, page);
	watchFile(dv);
	dv->shownPage = WMGetDocumentViewPage(dv);
}

void WMSetDocumentViewDocument(WMDocumentView *dv, WMDocument *doc)
{
	showDocument(dv, doc, 0, 0, 0, False);
}

WMDocument *WMGetDocumentViewDocument(WMDocumentView *dv)
{
	return dv->doc;
}

void WMDocumentViewDocumentChanged(WMDocumentView *dv)
{
	int page;
	double x, y;

	middlePoint(dv, &page, &x, &y);
	showDocument(dv, dv->doc, page, x, y, True);
}

void WMSetDocumentViewAction(WMDocumentView *dv, WMDocumentViewAction *action, void *data)
{
	dv->action = action;
	dv->actionData = data;
}

void WMSetDocumentViewLinkAction(WMDocumentView *dv, WMDocumentViewLinkAction *action, void *data)
{
	dv->linkAction = action;
	dv->linkData = data;
}

/* ------------------------------------------------------------------ */
/* The widget                                                         */
/* ------------------------------------------------------------------ */

static void scrolled(void *self, WMNotification *notification)
{
	DocumentView *dv = self;
	int page = WMGetDocumentViewPage(dv);

	(void)notification;
	if (page != dv->shownPage) {
		dv->shownPage = page;
		tell(dv, WMDocumentViewPageChanged);
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	DocumentView *dv = data;

	if (event->type == KeyPress) {
		keyPressed(dv, event);
	} else if (event->type == DestroyNotify) {
		WMRemoveNotificationObserver(dv);
		unwatchFile(dv);
		forgetPages(dv);
		WMCloseDocument(dv->doc);
		wfree(dv->sizes);
		wfree(dv->pageZoom);
		wfree(dv->pageTop);
		wfree(dv);
	}
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	DocumentView *dv = view->self;
	int page;
	double x, y;

	(void)self;
	middlePoint(dv, &page, &x, &y);
	WMResizeWidget(dv->scroll, view->size.width, view->size.height);
	relayout(dv);
	if (dv->fit != WMDocumentViewFitNone)
		keepPlace(dv, page, x, y);
}

static W_ViewDelegate documentViewDelegate = { NULL, NULL, didResize, NULL, NULL };

WMDocumentView *WMCreateDocumentView(WMWidget *parent)
{
	DocumentView *dv = wmalloc(sizeof(DocumentView));

	dv->widgetClass = WC_DocumentView;
	dv->view = W_CreateView(W_VIEW(parent));
	dv->view->self = dv;
	dv->view->delegate = &documentViewDelegate;
	dv->view->flags.acceptsFocus = 1;
	dv->zoom = 1;
	dv->fit = WMDocumentViewFitWidth;
	dv->selectionPage = dv->matchPage = dv->pressPage = -1;
	WMCreateEventHandler(dv->view, StructureNotifyMask | KeyPressMask, handleEvents, dv);

	dv->scroll = WMCreateScrollView(dv);
	WMSetScrollViewRelief(dv->scroll, WRFlat);
	WMSetScrollViewHasVerticalScroller(dv->scroll, True);
	WMSetScrollViewHasHorizontalScroller(dv->scroll, True);
	WMSetScrollViewLineScroll(dv->scroll, LINE_SCROLL);
	dv->canvas = W_CreateView(WMWidgetView(dv->scroll));
	WMSetViewPaintProc(dv->canvas, paintCanvas, dv);
	WMCreateEventHandler(dv->canvas, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, handleCanvasEvents,
			     dv);
	WMSetScrollViewContentView(dv->scroll, dv->canvas);
	WMAddNotificationObserver(scrolled, dv, WMScrollViewDidScrollNotification, dv->scroll);
	WMMapWidget(dv->scroll);
	W_MapView(dv->canvas);
	measurePages(dv);
	return dv;
}
