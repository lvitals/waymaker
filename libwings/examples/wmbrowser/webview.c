/*
 * webview.c -- a web page laid out by Sextant, scrolled (webview.h)
 *
 * A scroll view whose content is a canvas as large as the page laid out.
 * The page is laid out (SXLayoutDocument) at the width the view shows,
 * one CSS pixel a logical pixel, its media a screen that wide: a new
 * width lays it out again, the cascade made again for the new medium.
 * What the canvas is asked to paint is drawn then by Sextant's raster
 * device at the screen's resolution, the layout moved so that the part asked
 * for falls on the pixels made. The links come from the layout painted
 * once into a link device (SXText.h) and are kept until the next layout.
 *
 * Nothing from the network is waited for on the window's thread. A page
 * of http: or https: is fetched in the background (loader.h) and shown
 * when it comes, the one shown kept until then. What a page points to
 * (style sheets, pictures) the engine asks of the view's own copy of the
 * platform, whose load answers from what has come: what has not is
 * fetched in the background and, as it comes, the page is laid out
 * again (once for all that came within RELAYOUT_DELAY). Files are read
 * at once: they are on this computer. A picture is decoded once, on the
 * thread that fetched it: each layout makes new images of the bytes, the
 * view's decodeImage gives them the pixels kept (viewDecode).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "webview.h"
#include "platform.h"
#include "fetch.h"
#include "loader.h"

#include <Sextant/Sextant.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LINE_SCROLL 40		/* what Up, Down and a click on a scroller's arrow move, logical pixels */
#define DRAG_THRESHOLD 3	/* a press that moves more than this is not a click */
#define OPAQUE_ARGB 0xff000000u
/* 8 bits a color component: the screens libwings draws on */
#define SCREEN_COLOR_BITS 8
#define RELAYOUT_DELAY 100	/* ms: what comes within it is laid out once */
/* the largest picture decoded, in pixels: as Sextant's raster device */
#define MAX_PICTURE_PIXELS (64.0 * 1024 * 1024)

/* what the page points to, fetched or being fetched */
typedef struct {
	char *url;
	unsigned char *bytes;	/* NULL: not come, or failed */
	size_t size;
	Load *load;		/* being fetched */
	/* a picture's pixels, decoded once for every layout and every paint (viewDecode) */
	unsigned char *rgba;
	int width, height;
	int askedWidth, askedHeight, scalable;	/* scalable: drawn at the size asked, kept for that size alone */
} Resource;

struct WebView {
	int widgetClass;	/* the first two members of every widget */
	WMView *view;

	WMScrollView *scroll;
	WMView *canvas;

	SXPlatform platform;	/* WingsPlatform's, its load and decodeImage the view's own */
	Load *pageLoad;		/* the page asked for, coming */
	char *asked;		/* its URL */
	const char *error;	/* why the last page asked for could not be shown */
	Resource *resources;
	int resourceCount;
	WMHandlerID relayoutTimer;

	SXNode *document;
	char *url;		/* the page's own address, NULL when given as text with none */
	char *base;		/* what its links resolve against */
	SXCascade *cascade;
	SXLayout *layout;
	SXLinks *links;
	double laidWidth;	/* the width the layout was made for */
	int contentWidth, contentHeight;

	/* a press of the first button: where, on what */
	Bool pressed;
	int pressX, pressY;
	const SXLink *pressedLink;

	WebViewAction *action;
	void *actionData;
	WebViewLinkAction *linkAction;
	void *linkData;
};

/* the class of the widget, registered with libwings the first time one is made */
static int webViewClass;

/* ------------------------------------------------------------------ */
/* The layout                                                         */
/* ------------------------------------------------------------------ */

static void dropLayout(WebView *wv)
{
	SXFreeLinks(wv->links);
	SXFreeLayout(wv->layout);
	SXFreeCascade(wv->cascade);
	wv->links = NULL;
	wv->layout = NULL;
	wv->cascade = NULL;
	wv->pressedLink = NULL;
}

/* the page laid out at the width shown, the canvas sized to it */
static void relayout(WebView *wv)
{
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);
	const SXPlatform *platform = &wv->platform;
	double width = WMAX(1, (double)visible.size.width), height = WMAX(1, (double)visible.size.height);
	double w = 0, h = 0;
	SXDevice *linkDevice;

	dropLayout(wv);
	wv->laidWidth = width;
	if (wv->document) {
		SXCascadeOptions options = { .media = { .type = "screen", .width = width, .height = height,
							.color = SCREEN_COLOR_BITS }, .platform = platform };
		SXLayoutOptions layout = { width, height, wv->base, platform };

		wv->cascade = SXNewCascade(&options);
		SXCascadeAddHTMLStyle(wv->cascade, wv->document);
		SXCascadeAddDocumentStyle(wv->cascade, wv->document, wv->base);
		wv->layout = SXLayoutDocument(wv->cascade, wv->document, &layout);
	}
	if (wv->layout) {
		SXLayoutSize(wv->layout, &w, &h);
		linkDevice = SXNewLinkDevice();
		if (linkDevice) {
			SXPaintLayout(wv->layout, linkDevice, (SXMatrix){ 1, 0, 0, 1, 0, 0 });
			wv->links = SXFinishLinkDevice(linkDevice);
		}
	}
	wv->contentWidth = WMAX((int)visible.size.width, (int)ceil(w));
	wv->contentHeight = WMAX((int)visible.size.height, (int)ceil(h));
	WMResizeView(wv->canvas, (unsigned)wv->contentWidth, (unsigned)wv->contentHeight);
	WMRedisplayView(wv->canvas);
}

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

/* pixels drawn on paper (opaque) as ARGB */
static uint32_t *toARGB(const unsigned char *rgba, size_t count)
{
	uint32_t *pixels = wmalloc(count * sizeof(uint32_t));

	for (size_t i = 0; i < count; i++, rgba += 4)
		pixels[i] = OPAQUE_ARGB | (uint32_t)rgba[0] << 16 | (uint32_t)rgba[1] << 8 | rgba[2];
	return pixels;
}

static void paintCanvas(WMView *view, WMPainter *p, void *data)
{
	WebView *wv = data;
	WMRect clip = WMPainterGetClip(p);
	double scale = WMPainterDeviceScale(p);
	unsigned width = (unsigned)ceil(clip.size.width * scale), height = (unsigned)ceil(clip.size.height * scale);
	unsigned char *rgba;
	SXDevice *device;
	uint32_t *pixels;

	(void)view;
	if (wv->layout == NULL || width == 0 || height == 0) {
		WMColor *white = WMWhiteColor(WMPainterScreen(p));

		WMPaintFillRect(p, white, clip.pos.x, clip.pos.y, clip.size.width, clip.size.height);
		WMReleaseColor(white);
		return;
	}
	rgba = malloc((size_t)width * (size_t)height * 4);
	device = rgba ? SXNewRasterDevice(rgba, (int)width, (int)height, scale, &wv->platform)
		      : NULL;
	if (device == NULL) {
		free(rgba);
		return;
	}
	/* the part asked for moved onto the pixels made: the layout's px are the device's points */
	SXPaintLayout(wv->layout, device, (SXMatrix){ 1, 0, 0, 1, -clip.pos.x, -clip.pos.y });
	SXFinishRasterDevice(device);
	pixels = toARGB(rgba, (size_t)width * (size_t)height);
	free(rgba);
	WMPaintDeviceARGB(p, pixels, width, height, width, clip.pos.x, clip.pos.y);
	wfree(pixels);
}

/* ------------------------------------------------------------------ */
/* What pages point to                                                */
/* ------------------------------------------------------------------ */

static void tell(WebView *wv, WebViewEvent event)
{
	if (wv->action)
		wv->action(wv, event, wv->actionData);
}

static Bool fromNetwork(const char *url)
{
	return strncasecmp(url, "http:", 5) == 0 || strncasecmp(url, "https:", 6) == 0;
}

/* the page laid out again with what came; told done when nothing more is coming */
static void relayoutNow(void *data)
{
	WebView *wv = data;

	wv->relayoutTimer = NULL;
	relayout(wv);
	if (GetWebViewPending(wv) == 0)
		tell(wv, WebViewDone);
}

static void relayoutSoon(WebView *wv)
{
	if (wv->relayoutTimer == NULL)
		wv->relayoutTimer = WMAddTimerHandler(RELAYOUT_DELAY, relayoutNow, wv);
}

/* a picture's pixels, decoded on the thread that fetched it */
typedef struct {
	unsigned char *rgba;
	int width, height;
} Picture;

static void *decodeOnThread(const unsigned char *bytes, size_t size)
{
	Picture picture = { NULL, 0, 0 }, *made;

	picture.rgba = DecodePicture(bytes, size, MAX_PICTURE_PIXELS, &picture.width, &picture.height);
	if (picture.rgba == NULL || (made = malloc(sizeof(Picture))) == NULL) {
		free(picture.rgba);
		return NULL;
	}
	*made = picture;
	return made;
}

static void dropPicture(void *worked)
{
	Picture *picture = worked;

	free(picture->rgba);
	free(picture);
}

static const LoadWork decodePicture = { decodeOnThread, dropPicture };

static void resourceCame(const char *url, unsigned char *bytes, size_t size, FetchInfo *info, const char *error,
			 void *worked, void *data)
{
	WebView *wv = data;
	Picture *picture = worked;

	(void)error;
	FreeFetchInfo(info);
	for (int i = 0; i < wv->resourceCount; i++) {
		Resource *r = &wv->resources[i];

		if (r->load && strcmp(r->url, url) == 0) {
			r->load = NULL;
			r->bytes = bytes;	/* NULL: failed, and not asked again */
			r->size = size;
			if (picture) {
				r->rgba = picture->rgba;
				r->width = r->askedWidth = picture->width;
				r->height = r->askedHeight = picture->height;
				r->scalable = 0;
				free(picture);
			}
			relayoutSoon(wv);
			return;
		}
	}
	free(bytes);
	if (picture)
		dropPicture(picture);
}

/* the engine's load: files at once, the network from what has come, the rest asked for */
static unsigned char *viewLoad(void *data, const char *url, size_t *size)
{
	WebView *wv = data;
	Resource *r;
	unsigned char *copy;

	if (!fromNetwork(url))
		return FetchURL(url, size, NULL, NULL);
	for (int i = 0; i < wv->resourceCount; i++) {
		r = &wv->resources[i];
		if (strcmp(r->url, url) != 0)
			continue;
		if (r->bytes == NULL || (copy = malloc(r->size + 1)) == NULL)
			return NULL;	/* coming, or failed */
		memcpy(copy, r->bytes, r->size);
		*size = r->size;
		return copy;
	}
	wv->resources = wrealloc(wv->resources, (size_t)(wv->resourceCount + 1) * sizeof(Resource));
	r = &wv->resources[wv->resourceCount++];
	memset(r, 0, sizeof(*r));
	r->url = wstrdup(url);
	/* what is not a picture of pixels (a style sheet, an SVG) the work leaves as it is */
	r->load = LoadInBackground(url, &decodePicture, resourceCame, wv);
	return NULL;
}

/* the resource whose bytes these are, NULL none: the same bytes, not only the same size */
static Resource *resourceWithBytes(WebView *wv, const unsigned char *bytes, size_t size)
{
	for (int i = 0; i < wv->resourceCount; i++) {
		Resource *r = &wv->resources[i];

		if (r->bytes && r->size == size && memcmp(r->bytes, bytes, size) == 0)
			return r;
	}
	return NULL;
}

static unsigned char *copyPixels(const unsigned char *rgba, int width, int height)
{
	size_t n = (size_t)width * (size_t)height * 4;
	unsigned char *copy = malloc(n);

	if (copy)
		memcpy(copy, rgba, n);
	return copy;
}

/* the engine's decodeImage: the pixels a resource keeps, else decoded by WingsPlatform's and kept */
static unsigned char *viewDecode(void *data, const unsigned char *bytes, size_t size, int width, int height,
				 double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	WebView *wv = data;
	const SXPlatform *platform = WingsPlatform(NULL);
	Resource *r = resourceWithBytes(wv, bytes, size);
	unsigned char *rgba;

	if (r && r->rgba && (!r->scalable || (r->askedWidth == width && r->askedHeight == height))) {
		*outWidth = r->width;
		*outHeight = r->height;
		*scalable = r->scalable;
		return copyPixels(r->rgba, r->width, r->height);
	}
	rgba = platform->decodeImage(platform->data, bytes, size, width, height, maxPixels, outWidth, outHeight,
				     scalable);
	if (r && rgba) {
		free(r->rgba);
		r->rgba = copyPixels(rgba, *outWidth, *outHeight);
		r->width = *outWidth;
		r->height = *outHeight;
		r->askedWidth = width;
		r->askedHeight = height;
		r->scalable = *scalable;
	}
	return rgba;
}

/* what the page pointed to forgotten, what is coming of it no longer awaited */
static void dropResources(WebView *wv)
{
	for (int i = 0; i < wv->resourceCount; i++) {
		CancelLoad(wv->resources[i].load);
		wfree(wv->resources[i].url);
		free(wv->resources[i].bytes);
		free(wv->resources[i].rgba);
	}
	wfree(wv->resources);
	wv->resources = NULL;
	wv->resourceCount = 0;
}

/* ------------------------------------------------------------------ */
/* Pages                                                              */
/* ------------------------------------------------------------------ */

static void scrollTo(WebView *wv, int x, int y)
{
	WMScrollViewScrollPoint(wv->scroll, wmkpoint(x, y));
}

/* the page parsed shown from its top; url its address (may be NULL) */
static void showDocument(WebView *wv, SXNode *document, const char *url)
{
	dropLayout(wv);
	dropResources(wv);
	SXFreeNode(wv->document);
	wfree(wv->url);
	free(wv->base);
	wv->document = document;
	wv->url = url ? wstrdup(url) : NULL;
	wv->base = document ? SXDocumentBaseURL(document, url) : NULL;
	relayout(wv);
	scrollTo(wv, 0, 0);
	tell(wv, WebViewLoaded);
	if (GetWebViewPending(wv) == 0)
		tell(wv, WebViewDone);
}

/* the length of url before its fragment */
static size_t withoutFragment(const char *url)
{
	const char *hash = strchr(url, '#');

	return hash ? (size_t)(hash - url) : strlen(url);
}

/* a link to a fragment of the page shown: scrolled to the element it names (HTML, 7.4.6.4); False when it is not one */
static Bool showFragment(WebView *wv, const char *url)
{
	size_t length = withoutFragment(url);
	SXNode *target;
	SXRect box;
	char *name;

	if (wv->url == NULL || url[length] != '#' || length != withoutFragment(wv->url) ||
	    strncmp(url, wv->url, length) != 0)
		return False;
	name = wstrdup(url + length + 1);
	target = name[0] ? SXGetElementById(wv->document, name) : NULL;
	if (target == NULL && name[0]) {
		char *selector = wstrconcat("a[name=\"", name);
		char *quoted = wstrappend(selector, "\"]");

		/* a name with a quote in it is no selector: no such anchor */
		target = strchr(name, '"') ? NULL : SXQuerySelector(wv->document, quoted);
		wfree(quoted);
	}
	wfree(name);
	if (target == NULL)
		scrollTo(wv, 0, 0);	/* the empty fragment, or "top": the top of the page */
	else if (wv->layout && SXLayoutBorderBox(wv->layout, target, &box))
		scrollTo(wv, 0, (int)lround(box.y));
	return True;
}

/* the page parsed and shown; False, wv->error set, when it cannot be */
static Bool showBytes(WebView *wv, unsigned char *bytes, size_t size, FetchInfo *info)
{
	/* no scripts run: noscript shows its content; HTTP's charset comes before a <meta> */
	SXNode *document = SXParseHTMLBytes(bytes, size, info->charset, 0);

	free(bytes);
	if (document == NULL) {
		wv->error = "the page's encoding is not one the engine decodes";
		return False;
	}
	/* where it came from, after the redirections: what its links resolve against */
	showDocument(wv, document, info->url);
	showFragment(wv, info->url);
	return True;
}

static void pageCame(const char *url, unsigned char *bytes, size_t size, FetchInfo *info, const char *error,
		     void *worked, void *data)
{
	WebView *wv = data;

	(void)url;
	(void)worked;
	wv->pageLoad = NULL;
	wfree(wv->asked);
	wv->asked = NULL;
	wv->error = error;
	if (bytes == NULL || !showBytes(wv, bytes, size, info))
		tell(wv, WebViewFailed);
	FreeFetchInfo(info);
}

Bool LoadWebViewURL(WebView *wv, const char *url, const char **error)
{
	unsigned char *bytes;
	size_t size = 0;
	FetchInfo info;
	Bool shown;

	wv->error = NULL;
	if (error)
		*error = NULL;
	if (url == NULL)
		return False;
	if (showFragment(wv, url))
		return True;
	StopWebView(wv);
	if (fromNetwork(url)) {
		wv->pageLoad = LoadInBackground(url, NULL, pageCame, wv);
		if (wv->pageLoad == NULL) {
			if (error)
				*error = "the page cannot be asked for";
			return False;
		}
		wv->asked = wstrdup(url);
		return True;
	}
	bytes = FetchURL(url, &size, &info, &wv->error);
	shown = bytes && showBytes(wv, bytes, size, &info);
	FreeFetchInfo(&info);
	if (error)
		*error = wv->error;
	return shown;
}

void StopWebView(WebView *wv)
{
	CancelLoad(wv->pageLoad);
	wv->pageLoad = NULL;
	wfree(wv->asked);
	wv->asked = NULL;
	for (int i = 0; i < wv->resourceCount; i++) {
		CancelLoad(wv->resources[i].load);
		wv->resources[i].load = NULL;
	}
}

int GetWebViewPending(WebView *wv)
{
	int count = wv->pageLoad != NULL || wv->relayoutTimer != NULL;

	for (int i = 0; i < wv->resourceCount; i++)
		count += wv->resources[i].load != NULL;
	return count;
}

const char *GetWebViewLoadingURL(WebView *wv)
{
	return wv->asked;
}

const char *GetWebViewError(WebView *wv)
{
	return wv->error;
}

void SetWebViewHTML(WebView *wv, const char *html, const char *baseURL)
{
	showDocument(wv, html ? SXParseHTML(html, strlen(html), 0) : NULL, baseURL);
}

const char *GetWebViewURL(WebView *wv)
{
	return wv->url;
}

char *GetWebViewTitle(WebView *wv)
{
	SXNode *title = wv->document ? SXQuerySelector(wv->document, "title") : NULL;
	char *text, *out;
	size_t n = 0;
	Bool space = False;

	if (title == NULL || (text = SXNodeTextContent(title)) == NULL)
		return NULL;
	/* the ASCII white space stripped and collapsed (HTML, 3.1.3, document.title) */
	out = wmalloc(strlen(text) + 1);
	for (const char *s = text; *s; s++) {
		if (strchr(" \t\n\f\r", *s)) {
			space = n > 0;
			continue;
		}
		if (space)
			out[n++] = ' ';
		space = False;
		out[n++] = *s;
	}
	out[n] = 0;
	free(text);
	if (n == 0) {
		wfree(out);
		return NULL;
	}
	return out;
}

void SetWebViewAction(WebView *wv, WebViewAction *action, void *data)
{
	wv->action = action;
	wv->actionData = data;
}

void SetWebViewLinkAction(WebView *wv, WebViewLinkAction *action, void *data)
{
	wv->linkAction = action;
	wv->linkData = data;
}

/* ------------------------------------------------------------------ */
/* Links                                                              */
/* ------------------------------------------------------------------ */

static const SXLink *linkAt(WebView *wv, int x, int y)
{
	return wv->links ? SXLinkAtPoint(wv->links, x, y) : NULL;
}

const char *GetWebViewLinkAt(WebView *wv, int x, int y)
{
	const SXLink *link = linkAt(wv, x, y);

	return link ? link->uri : NULL;
}

static void followLink(WebView *wv, const char *uri)
{
	char *own = wstrdup(uri);	/* the page it belongs to may go */

	if (wv->linkAction)
		wv->linkAction(wv, own, wv->linkData);
	else
		LoadWebViewURL(wv, own, NULL);
	wfree(own);
}

/* ------------------------------------------------------------------ */
/* Events                                                             */
/* ------------------------------------------------------------------ */

static void handleCanvasEvents(WMEvent *event, void *data)
{
	WebView *wv = data;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1)
			break;
		WMSetFocusToWidget(wv);
		wv->pressed = True;
		wv->pressX = event->x;
		wv->pressY = event->y;
		wv->pressedLink = linkAt(wv, event->x, event->y);
		break;
	case ButtonRelease:
		if (event->button != Button1 || !wv->pressed)
			break;
		wv->pressed = False;
		/* a click: on the link pressed, the pointer not moved away */
		if (wv->pressedLink && wv->pressedLink == linkAt(wv, event->x, event->y) &&
		    abs(event->x - wv->pressX) <= DRAG_THRESHOLD && abs(event->y - wv->pressY) <= DRAG_THRESHOLD)
			followLink(wv, wv->pressedLink->uri);
		wv->pressedLink = NULL;
		break;
	case MotionNotify:
		WMSetViewCursor(wv->canvas, linkAt(wv, event->x, event->y) ? WCPointer : WCDefault);
		break;
	}
}

static void keyPressed(WebView *wv, WMEvent *event)
{
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);
	int screen = WMAX(LINE_SCROLL, (int)visible.size.height - LINE_SCROLL);

	switch (event->keysym) {
	case WK_Page_Down:
	case WK_space:
		scrollTo(wv, visible.pos.x, visible.pos.y + screen);
		break;
	case WK_Page_Up:
		scrollTo(wv, visible.pos.x, visible.pos.y - screen);
		break;
	case WK_Down:
		scrollTo(wv, visible.pos.x, visible.pos.y + LINE_SCROLL);
		break;
	case WK_Up:
		scrollTo(wv, visible.pos.x, visible.pos.y - LINE_SCROLL);
		break;
	case WK_Home:
		scrollTo(wv, 0, 0);
		break;
	case WK_End:
		scrollTo(wv, visible.pos.x, wv->contentHeight);
		break;
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	WebView *wv = data;

	if (event->type == KeyPress) {
		keyPressed(wv, event);
	} else if (event->type == DestroyNotify) {
		WMRemoveNotificationObserver(wv);
		StopWebView(wv);
		if (wv->relayoutTimer)
			WMDeleteTimerHandler(wv->relayoutTimer);
		dropResources(wv);
		dropLayout(wv);
		SXFreeNode(wv->document);
		wfree(wv->url);
		free(wv->base);
		wfree(wv);
	}
}

static void didResize(void *self, WMNotification *notification)
{
	WebView *wv = self;
	WMSize size = WMGetViewSize(wv->view);
	WMRect visible;

	(void)notification;
	WMResizeWidget(wv->scroll, size.width, size.height);
	visible = WMGetScrollViewVisibleRect(wv->scroll);
	/* a new width lays the page out again; a new height only shows more of it */
	if ((double)visible.size.width != wv->laidWidth)
		relayout(wv);
}

WebView *CreateWebView(WMWidget *parent)
{
	WebView *wv = wmalloc(sizeof(WebView));

	if (webViewClass == 0)
		webViewClass = W_RegisterUserWidget();
	wv->widgetClass = webViewClass;
	wv->platform = *WingsPlatform(WMWidgetScreen(parent));
	wv->platform.load = viewLoad;
	wv->platform.decodeImage = viewDecode;
	wv->platform.data = wv;
	wv->view = WMCreateView(WMWidgetView(parent), wv);
	WMSetViewAcceptsFocus(wv->view, True);
	WMCreateEventHandler(wv->view, StructureNotifyMask | KeyPressMask, handleEvents, wv);
	WMSetViewNotifySizeChanges(wv->view, True);
	WMAddNotificationObserver(didResize, wv, WMViewSizeDidChangeNotification, wv->view);

	wv->scroll = WMCreateScrollView(wv);
	WMSetScrollViewRelief(wv->scroll, WRFlat);
	WMSetScrollViewHasVerticalScroller(wv->scroll, True);
	WMSetScrollViewHasHorizontalScroller(wv->scroll, True);
	WMSetScrollViewLineScroll(wv->scroll, LINE_SCROLL);
	wv->canvas = WMCreateView(WMWidgetView(wv->scroll), NULL);
	WMSetViewPaintProc(wv->canvas, paintCanvas, wv);
	WMCreateEventHandler(wv->canvas, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, handleCanvasEvents,
			     wv);
	WMSetScrollViewContentView(wv->scroll, wv->canvas);
	WMMapWidget(wv->scroll);
	WMMapView(wv->canvas);
	relayout(wv);
	return wv;
}
