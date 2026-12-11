/*
 * webview.c -- a web page laid out by Sextant, scrolled (webview.h)
 *
 * A scroll view whose content is a canvas as large as the page laid out.
 * The page is laid out (SXLayoutDocument) at the width the view shows,
 * zoom logical pixels a CSS pixel, its media a screen that wide in CSS
 * pixels: a new width or zoom lays it out again, the cascade made again
 * for the new medium. The cascade (the style sheets read, their rules
 * indexed) is kept from one layout to the next while the medium and the
 * sheets stay: a picture that comes only lays the page out again; the
 * sheets themselves are parsed once a page (SXStyleCache). What
 * the canvas is asked to paint is drawn then by Sextant's raster device
 * at the screen's resolution, the layout scaled by the zoom and moved so
 * that the part asked for falls on the pixels made. The links come from
 * the layout painted once into a link device (SXText.h) and are kept until the next layout.
 *
 * Nothing from the network is waited for on the window's thread. A page
 * of http: or https: is fetched in the background (loader.h) and shown
 * when it comes, the one shown kept until then. What a page points to
 * (style sheets, pictures) the engine asks of the view's own copy of the
 * platform, whose load answers from what has come: what has not is
 * fetched in the background and, as it comes, the page is laid out
 * again (once for all that came within RELAYOUT_DELAY, or within the
 * time the last layout took when that was longer: a slow page is not
 * laid out more often than it can be). What could not be read (no answer, a
 * connection cut) is asked for again a little later, a few times. Files are read
 * at once: they are on this computer. A picture is decoded once, on the
 * thread that fetched it. Each layout makes new images of the bytes, lent
 * (viewLoad), not copied, and the view's decodeImage lends them the pixels
 * kept; the engine gives both back (viewRelease).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "webview.h"
#include "platform.h"
#include "fetch.h"
#include "loader.h"
#include "form.h"

#include <Sextant/Sextant.h>

#include <math.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LINE_SCROLL 40		/* what Up, Down and a click on a scroller's arrow move, logical pixels */
#define DRAG_THRESHOLD 3	/* a press that moves more than this is not a click */
#define OPAQUE_ARGB 0xff000000u
/* 8 bits a color component: the screens libwings draws on */
#define SCREEN_COLOR_BITS 8
#define RELAYOUT_DELAY 100	/* ms: what comes within it is laid out once */
/* a resource that could not be read (the network, not an answer of the server) asked again, RETRIES times, the
 * first after RETRY_DELAY ms, each next after twice as long */
#define RETRIES 2
#define RETRY_DELAY 1000
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000
/* the largest picture decoded, in pixels: as Sextant's raster device */
#define MAX_PICTURE_PIXELS (64.0 * 1024 * 1024)

/*
 * Bytes a resource keeps (what was fetched, a picture's pixels decoded
 * once) that the engine reads without a copy, lent until it gives them
 * back (viewReleaseLoaded, viewRelease)
 */
typedef struct {
	unsigned char *data;
	int width, height;	/* a picture's pixels: how many */
	int holders;		/* the resource and each part of the engine that has them */
} Kept;

/* what the page points to, fetched or being fetched */
typedef struct {
	char *url;
	Kept *bytes;		/* NULL: not come, or failed */
	size_t size;
	Load *load;		/* being fetched */
	/* a picture's pixels, decoded once for every layout and every paint (viewDecode) */
	Kept *pixels;		/* NULL: none */
	int askedWidth, askedHeight, scalable;	/* scalable: drawn at the size asked, kept for that size alone */
	int sheet;		/* asked for by the cascade (a style sheet, an @import): its coming makes it again */
	int attempts;		/* asked again after failing this many times */
	int retrying;		/* failed: asked again when the view's retry timer fires */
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
	Kept **held;		/* all the bytes kept, by a resource or by the engine */
	int heldCount;
	/* the page's fonts (@font-face), opened once for all its layouts: the bytes they were opened from */
	struct PageFont {
		unsigned char *bytes;
		size_t size;
		SXFont *font;
	} *fonts;
	int fontCount;
	WMHandlerID relayoutTimer;
	WMHandlerID retryTimer;	/* the resources that failed asked again */
	int relayoutMs;		/* what the last layout took: what comes within it (RELAYOUT_DELAY at least) waits for the next */
	int readingSheets;	/* the cascade is reading the page's style sheets: what it asks for is one */

	SXNode *document;
	char *url;		/* the page's own address, NULL when given as text with none */
	char *base;		/* what its links resolve against */
	SXCascade *cascade;	/* kept from layout to layout while the media and the style sheets stay */
	SXStyleCache *styleCache;	/* the page's style sheets parsed once, for all its cascades */
	double cascadeWidth, cascadeHeight;
	int stylesStale;	/* a style sheet (or what is not a picture) came, or a new page: the cascade made again */
	int onlyPictures;	/* since the last layout only pictures came: its computed styles still hold */
	SXLayout *layout;
	SXLinks *links;		/* where the links are with the page scrolled to linksScroll (fixed and sticky ones move) */
	WMPoint linksScroll;
	double laidWidth;	/* the width shown the layout was made for, logical pixels */
	double laidZoom;	/* and the zoom */
	double zoom;		/* logical pixels a CSS pixel */
	int contentWidth, contentHeight;
	/* a page reloaded: where it was scrolled to, kept when it comes back */
	Bool keepScroll;
	WMPoint kept;

	/* a press of the first button: where, on what */
	Bool pressed;
	int pressX, pressY;
	const SXLink *pressedLink;
	/* the control typed into (form.h): an element of the page shown, NULL none */
	SXNode *focused;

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
	wv->links = NULL;
	wv->layout = NULL;
	wv->pressedLink = NULL;
}

static void dropCascade(WebView *wv)
{
	SXFreeCascade(wv->cascade);
	wv->cascade = NULL;
}

/* the page's style sheets parsed: let go with the page, after its cascade */
static void dropStyleCache(WebView *wv)
{
	SXFreeStyleCache(wv->styleCache);
	wv->styleCache = NULL;
}

/* milliseconds of a clock that only goes forward */
static long monotonicMs(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long)t.tv_sec * MS_PER_SECOND + t.tv_nsec / NS_PER_MS;
}

/* the links of the layout, with the page scrolled as it is shown */
static void makeLinks(WebView *wv)
{
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);
	SXDevice *linkDevice = SXNewLinkDevice();

	SXFreeLinks(wv->links);
	wv->links = NULL;
	wv->linksScroll = visible.pos;
	if (linkDevice == NULL)
		return;
	SXPaintLayoutScrolled(wv->layout, linkDevice, (SXMatrix){ 1, 0, 0, 1, 0, 0 }, visible.pos.x / wv->zoom,
			      visible.pos.y / wv->zoom);
	wv->links = SXFinishLinkDevice(linkDevice);
}

/* the page laid out at the width shown, in CSS pixels at the zoom, the canvas sized to it */
static void relayout(WebView *wv)
{
	long started = monotonicMs();
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);
	const SXPlatform *platform = &wv->platform;
	double width = WMAX(1, (double)visible.size.width / wv->zoom);
	double height = WMAX(1, (double)visible.size.height / wv->zoom);
	double w = 0, h = 0;
	SXLayout *previous = wv->layout;

	/* the layout let go but for its styles, which the next one may take over (SXLayoutOptions.previous) */
	wv->layout = NULL;
	dropLayout(wv);
	wv->laidWidth = (double)visible.size.width;
	wv->laidZoom = wv->zoom;
	if (wv->document) {
		SXCascadeOptions options = { .media = { .type = "screen", .width = width, .height = height,
							.color = SCREEN_COLOR_BITS }, .platform = platform };
		SXLayoutOptions layout = { width, height, wv->base, platform, NULL };

		/* the style sheets parsed once a page: a cascade made again reads them from the page's cache */
		if (wv->styleCache == NULL)
			wv->styleCache = SXNewStyleCache();
		options.cache = wv->styleCache;
		/* the style sheets read and the rules indexed once, while nothing they depend on changes */
		if (wv->cascade == NULL || wv->stylesStale || width != wv->cascadeWidth || height != wv->cascadeHeight) {
			/* its styles the cascade's that goes: freed first */
			SXFreeLayout(previous);
			previous = NULL;
			dropCascade(wv);
			wv->cascade = SXNewCascade(&options);
			SXCascadeAddHTMLStyle(wv->cascade, wv->document);
			wv->readingSheets = 1;
			SXCascadeAddDocumentStyle(wv->cascade, wv->document, wv->base);
			wv->readingSheets = 0;
			wv->cascadeWidth = width;
			wv->cascadeHeight = height;
			wv->stylesStale = 0;
		}
		/* the styles computed again only when what they are computed from may have changed */
		layout.previous = wv->onlyPictures ? previous : NULL;
		if (layout.previous == NULL)
			SXFreeLayout(previous);
		wv->layout = SXLayoutDocument(wv->cascade, wv->document, &layout);
		wv->onlyPictures = 1;
	} else {
		SXFreeLayout(previous);
	}
	if (wv->layout) {
		SXLayoutSize(wv->layout, &w, &h);
		makeLinks(wv);
	}
	wv->contentWidth = WMAX((int)visible.size.width, (int)ceil(w * wv->zoom));
	wv->contentHeight = WMAX((int)visible.size.height, (int)ceil(h * wv->zoom));
	WMResizeView(wv->canvas, (unsigned)wv->contentWidth, (unsigned)wv->contentHeight);
	WMRedisplayView(wv->canvas);
	wv->relayoutMs = (int)(monotonicMs() - started);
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

/*
 * Where text typed into the focused control goes: a line as high as the
 * control's last line, after its text (at its start when the control is
 * empty and shows its placeholder)
 */
static void paintCaret(WebView *wv, WMPainter *p)
{
	SXRect line;
	char *value;
	double x;
	int lines;

	if (wv->focused == NULL || wv->layout == NULL || (lines = SXLayoutLineCount(wv->layout, wv->focused)) == 0
	    || !SXLayoutLine(wv->layout, wv->focused, lines - 1, &line))
		return;
	value = TextControlValue(wv->focused);
	x = value && value[0] ? line.x + line.width : line.x;
	free(value);
	{
		WMColor *black = WMBlackColor(WMPainterScreen(p));

		WMPaintFillRect(p, black, (int)floor(x * wv->zoom), (int)floor(line.y * wv->zoom), 1,
				(unsigned)WMAX(1, ceil(line.height * wv->zoom)));
		WMReleaseColor(black);
	}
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
	WMRect visible;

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
	/* the part asked for moved onto the pixels made: a layout px is zoom of the device's points */
	visible = WMGetScrollViewVisibleRect(wv->scroll);
	SXPaintLayoutScrolled(wv->layout, device, (SXMatrix){ wv->zoom, 0, 0, wv->zoom, -clip.pos.x, -clip.pos.y },
			      visible.pos.x / wv->zoom, visible.pos.y / wv->zoom);
	SXFinishRasterDevice(device);
	pixels = toARGB(rgba, (size_t)width * (size_t)height);
	free(rgba);
	WMPaintDeviceARGB(p, pixels, width, height, width, clip.pos.x, clip.pos.y);
	wfree(pixels);
	paintCaret(wv, p);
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

/* bytes held by their first holder (width x height when pixels); NULL (data freed) out of memory */
static Kept *keepBuffer(WebView *wv, unsigned char *data, int width, int height)
{
	Kept *p = malloc(sizeof(Kept));
	Kept **list = realloc(wv->held, (size_t)(wv->heldCount + 1) * sizeof(Kept *));

	if (list)
		wv->held = list;
	if (p == NULL || list == NULL) {
		free(p);
		free(data);
		return NULL;
	}
	*p = (Kept){ data, width, height, 1 };
	wv->held[wv->heldCount++] = p;
	return p;
}

/* a holder of p gone: the last one frees them */
static void dropBuffer(WebView *wv, Kept *p)
{
	if (p == NULL || --p->holders > 0)
		return;
	for (int i = 0; i < wv->heldCount; i++)
		if (wv->held[i] == p) {
			wv->held[i] = wv->held[--wv->heldCount];
			break;
		}
	free(p->data);
	free(p);
}

static void relayoutSoon(WebView *wv)
{
	if (wv->relayoutTimer == NULL)
		wv->relayoutTimer = WMAddTimerHandler(WMAX(RELAYOUT_DELAY, wv->relayoutMs), relayoutNow, wv);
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
			 void *worked, void *data);

/* the resources that failed asked for again */
static void retryNow(void *data)
{
	WebView *wv = data;

	wv->retryTimer = NULL;
	for (int i = 0; i < wv->resourceCount; i++) {
		Resource *r = &wv->resources[i];

		if (r->retrying) {
			r->retrying = 0;
			r->load = LoadInBackground(r->url, &decodePicture, resourceCame, wv);
		}
	}
}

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
			if (bytes == NULL && r->attempts < RETRIES) {
				/* not read: asked again a little later (a server that did not answer, a connection cut) */
				r->retrying = 1;
				if (wv->retryTimer == NULL)
					wv->retryTimer = WMAddTimerHandler(RETRY_DELAY << r->attempts, retryNow, wv);
				r->attempts++;
				return;
			}
			r->bytes = bytes ? keepBuffer(wv, bytes, 0, 0) : NULL;	/* NULL: failed every time, not asked again */
			r->size = size;
			if (picture) {
				dropBuffer(wv, r->pixels);
				r->pixels = keepBuffer(wv, picture->rgba, picture->width, picture->height);
				r->askedWidth = picture->width;
				r->askedHeight = picture->height;
				r->scalable = 0;
				free(picture);
			}
			if (r->sheet && bytes)
				wv->stylesStale = 1;	/* a style sheet: the cascade reads it */
			if (picture == NULL)
				wv->onlyPictures = 0;	/* a font, a sheet: a style may compute otherwise */
			relayoutSoon(wv);
			return;
		}
	}
	free(bytes);
	if (picture)
		dropPicture(picture);
}

/* the engine's loading: a resource asked for and not come, or to be asked again */
static int viewLoading(void *data, const char *url)
{
	WebView *wv = data;

	for (int i = 0; i < wv->resourceCount; i++)
		if (strcmp(wv->resources[i].url, url) == 0)
			return wv->resources[i].load != NULL || wv->resources[i].retrying;
	return 0;
}

/* the engine's load: files at once, the network from what has come (lent, not copied), the rest asked for */
static unsigned char *viewLoad(void *data, const char *url, size_t *size)
{
	WebView *wv = data;
	Resource *r;

	if (!fromNetwork(url))
		return FetchURL(url, size, NULL, NULL);
	for (int i = 0; i < wv->resourceCount; i++) {
		r = &wv->resources[i];
		if (strcmp(r->url, url) != 0)
			continue;
		r->sheet |= wv->readingSheets;
		if (r->bytes == NULL)
			return NULL;	/* coming, or failed */
		r->bytes->holders++;
		*size = r->size;
		return r->bytes->data;
	}
	wv->resources = wrealloc(wv->resources, (size_t)(wv->resourceCount + 1) * sizeof(Resource));
	r = &wv->resources[wv->resourceCount++];
	memset(r, 0, sizeof(*r));
	r->url = wstrdup(url);
	r->sheet = wv->readingSheets;
	/* what is not a picture of pixels (a style sheet, an SVG) the work leaves as it is */
	r->load = LoadInBackground(url, &decodePicture, resourceCame, wv);
	return NULL;
}

/* the resource whose bytes these are (those viewLoad lent), NULL none */
static Resource *resourceWithBytes(WebView *wv, const unsigned char *bytes, size_t size)
{
	for (int i = 0; i < wv->resourceCount; i++) {
		Resource *r = &wv->resources[i];

		if (r->bytes && r->bytes->data == bytes && r->size == size)
			return r;
	}
	return NULL;
}

/* the engine's decodeImage: the pixels a resource keeps, else decoded by WingsPlatform's and kept; lent, not copied */
static unsigned char *viewDecode(void *data, const unsigned char *bytes, size_t size, int width, int height,
				 double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	WebView *wv = data;
	const SXPlatform *platform = WingsPlatform(NULL);
	Resource *r = resourceWithBytes(wv, bytes, size);
	unsigned char *rgba;

	if (r && r->pixels && (!r->scalable || (r->askedWidth == width && r->askedHeight == height))) {
		*outWidth = r->pixels->width;
		*outHeight = r->pixels->height;
		*scalable = r->scalable;
		r->pixels->holders++;
		return r->pixels->data;
	}
	rgba = platform->decodeImage(platform->data, bytes, size, width, height, maxPixels, outWidth, outHeight,
				     scalable);
	if (r && rgba) {
		dropBuffer(wv, r->pixels);
		r->pixels = keepBuffer(wv, rgba, *outWidth, *outHeight);
		if (r->pixels == NULL)
			return NULL;
		r->pixels->holders++;
		r->askedWidth = width;
		r->askedHeight = height;
		r->scalable = *scalable;
	}
	return rgba;
}

/* the engine's releaseImage and releaseLoaded: what viewDecode and viewLoad lent given back, what they did not
 * keep freed */
static void viewRelease(void *data, unsigned char *bytes)
{
	WebView *wv = data;

	for (int i = 0; i < wv->heldCount; i++)
		if (wv->held[i]->data == bytes) {
			dropBuffer(wv, wv->held[i]);
			return;
		}
	free(bytes);
}

/* what the page pointed to forgotten, what is coming of it no longer awaited */
/* the platform's openFont: a font of the page opened once, the same bytes given the same font */
static SXFont *viewOpenFont(void *data, const unsigned char *bytes, size_t size)
{
	WebView *wv = data;
	const SXPlatform *platform = WingsPlatform(NULL);
	struct PageFont *kept;
	SXFont *font;

	for (int i = 0; i < wv->fontCount; i++)
		if (wv->fonts[i].size == size && memcmp(wv->fonts[i].bytes, bytes, size) == 0)
			return wv->fonts[i].font;
	font = platform->openFont(platform->data, bytes, size);
	if (font == NULL)
		return NULL;
	wv->fonts = wrealloc(wv->fonts, (size_t)(wv->fontCount + 1) * sizeof(*wv->fonts));
	kept = &wv->fonts[wv->fontCount++];
	kept->bytes = wmalloc(size);
	memcpy(kept->bytes, bytes, size);
	kept->size = size;
	kept->font = font;
	return font;
}

/* the platform's closeFont: the page's fonts stay until the page goes (dropFonts) */
static void viewCloseFont(void *data, SXFont *font)
{
	(void)data;
	(void)font;
}

static void dropFonts(WebView *wv)
{
	const SXPlatform *platform = WingsPlatform(NULL);

	for (int i = 0; i < wv->fontCount; i++) {
		platform->closeFont(platform->data, wv->fonts[i].font);
		wfree(wv->fonts[i].bytes);
	}
	wfree(wv->fonts);
	wv->fonts = NULL;
	wv->fontCount = 0;
}

static void dropResources(WebView *wv)
{
	if (wv->retryTimer) {
		WMDeleteTimerHandler(wv->retryTimer);
		wv->retryTimer = NULL;
	}
	for (int i = 0; i < wv->resourceCount; i++) {
		CancelLoad(wv->resources[i].load);
		wfree(wv->resources[i].url);
		dropBuffer(wv, wv->resources[i].bytes);
		dropBuffer(wv, wv->resources[i].pixels);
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

void ScrollWebViewTo(WebView *wv, int x, int y)
{
	scrollTo(wv, x, y);
}

/* the page parsed shown from its top; url its address (may be NULL) */
static void showDocument(WebView *wv, SXNode *document, const char *url)
{
	dropLayout(wv);
	dropCascade(wv);	/* it reads the page that goes */
	dropStyleCache(wv);
	dropResources(wv);
	dropFonts(wv);
	wv->focused = NULL;	/* an element of the page that goes */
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
		scrollTo(wv, 0, (int)lround(box.y * wv->zoom));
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
	if (wv->keepScroll)
		scrollTo(wv, wv->kept.x, wv->kept.y);	/* reloaded: where it was */
	else
		showFragment(wv, info->url);
	wv->keepScroll = False;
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
	if (bytes == NULL || !showBytes(wv, bytes, size, info)) {
		wv->keepScroll = False;
		tell(wv, WebViewFailed);
	}
	FreeFetchInfo(info);
}

/* the page of url asked for; a fragment of the page shown only scrolled to, unless reloading */
static Bool load(WebView *wv, const char *url, Bool reload, const char **error)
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
	if (!reload && showFragment(wv, url))
		return True;
	StopWebView(wv);
	if (reload) {
		WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);

		wv->keepScroll = True;
		wv->kept = visible.pos;
	}
	if (fromNetwork(url)) {
		wv->pageLoad = LoadInBackground(url, NULL, pageCame, wv);
		if (wv->pageLoad == NULL) {
			wv->keepScroll = False;
			if (error)
				*error = "the page cannot be asked for";
			return False;
		}
		wv->asked = wstrdup(url);
		return True;
	}
	bytes = FetchURL(url, &size, &info, &wv->error);
	shown = bytes && showBytes(wv, bytes, size, &info);
	wv->keepScroll = False;
	FreeFetchInfo(&info);
	if (error)
		*error = wv->error;
	return shown;
}

Bool LoadWebViewURL(WebView *wv, const char *url, const char **error)
{
	return load(wv, url, False, error);
}

Bool ReloadWebView(WebView *wv, const char **error)
{
	char *url;
	Bool ok;

	if (wv->url == NULL) {
		if (error)
			*error = NULL;
		return False;
	}
	url = wstrdup(wv->url);	/* the page it belongs to goes */
	ok = load(wv, url, True, error);
	wfree(url);
	return ok;
}

void StopWebView(WebView *wv)
{
	CancelLoad(wv->pageLoad);
	wv->pageLoad = NULL;
	wfree(wv->asked);
	wv->asked = NULL;
	wv->keepScroll = False;
	if (wv->retryTimer) {
		WMDeleteTimerHandler(wv->retryTimer);
		wv->retryTimer = NULL;
	}
	for (int i = 0; i < wv->resourceCount; i++) {
		CancelLoad(wv->resources[i].load);
		wv->resources[i].load = NULL;
		wv->resources[i].retrying = 0;
	}
}

int GetWebViewPending(WebView *wv)
{
	int count = wv->pageLoad != NULL || wv->relayoutTimer != NULL;

	for (int i = 0; i < wv->resourceCount; i++)
		count += wv->resources[i].load != NULL || wv->resources[i].retrying;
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

void SetWebViewZoom(WebView *wv, double zoom)
{
	WMRect visible;
	double x, y;

	if (!(zoom >= WEBVIEW_MIN_ZOOM))
		zoom = WEBVIEW_MIN_ZOOM;	/* NaN too */
	else if (zoom > WEBVIEW_MAX_ZOOM)
		zoom = WEBVIEW_MAX_ZOOM;
	if (zoom == wv->zoom)
		return;
	/* the CSS point at the top left of what shows, kept there */
	visible = WMGetScrollViewVisibleRect(wv->scroll);
	x = visible.pos.x / wv->zoom;
	y = visible.pos.y / wv->zoom;
	wv->zoom = zoom;
	relayout(wv);
	scrollTo(wv, (int)lround(x * zoom), (int)lround(y * zoom));
}

double GetWebViewZoom(WebView *wv)
{
	return wv->zoom;
}

/* ------------------------------------------------------------------ */
/* Links                                                              */
/* ------------------------------------------------------------------ */

static const SXLink *linkAt(WebView *wv, int x, int y)
{
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);

	/* scrolled since they were found: found again where fixed and sticky boxes are now */
	if (wv->layout && (visible.pos.x != wv->linksScroll.x || visible.pos.y != wv->linksScroll.y))
		makeLinks(wv);
	return wv->links ? SXLinkAtPoint(wv->links, x / wv->zoom, y / wv->zoom) : NULL;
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
/* Forms                                                              */
/* ------------------------------------------------------------------ */

/* the focused control's text changed: shown at once, its styles computed again (a selector may read its value) */
static void controlChanged(WebView *wv, const char *value)
{
	SetTextControlValue(wv->focused, value);
	wv->onlyPictures = 0;
	relayout(wv);
}

static void focusControl(WebView *wv, SXNode *control)
{
	if (wv->focused == control)
		return;
	wv->focused = control;
	WMRedisplayView(wv->canvas);
}

/* form submitted by submitter (NULL: by the form itself): the page it leads to followed as a link is */
static void submitForm(WebView *wv, const SXNode *form, const SXNode *submitter)
{
	char *url;

	if (form == NULL || (url = FormSubmissionURL(form, submitter, wv->base, wv->url)) == NULL)
		return;
	followLink(wv, url);
	free(url);
}

/* a control clicked: a text field focused, a submit button submitting its form */
static void controlClicked(WebView *wv, SXNode *control)
{
	if (IsTextControl(control)) {
		focusControl(wv, control);
	} else {
		focusControl(wv, NULL);
		if (IsSubmitButton(control))
			submitForm(wv, FormOwner(control), control);
	}
}

/* how many characters (code points) a UTF-8 text holds */
static long characters(const char *text)
{
	long n = 0;

	for (; *text; text++)
		n += ((unsigned char)*text & 0xC0) != 0x80;
	return n;
}

/*
 * A key typed into the focused control: its text put at the end (as
 * many characters as maxlength allows), Backspace taking the last one
 * away, Enter submitting the form (implicit submission, 4.10.21.2) or
 * breaking a textarea's line, Escape leaving the control. 0 when the key
 * is not the control's (it scrolls the page, say).
 */
static int typedIntoControl(WebView *wv, WMEvent *event)
{
	char *value = TextControlValue(wv->focused), *changed = NULL;
	const char *max = SXElementAttribute(wv->focused, "maxlength");
	int textarea = SXElementIsHTML(wv->focused, "textarea"), used = 1;
	size_t n = value ? strlen(value) : 0;

	if (value == NULL)
		return 0;
	if (event->keysym == WK_Escape) {
		focusControl(wv, NULL);
	} else if ((event->keysym == WK_Return || event->keysym == WK_KP_Enter) && !textarea) {
		const SXNode *form = FormOwner(wv->focused), *button;
		int submits = 0;

		button = form ? FormDefaultButton(form, &submits) : NULL;
		if (submits)
			submitForm(wv, form, button);
	} else if (event->keysym == WK_BackSpace) {
		while (n > 0 && ((unsigned char)value[n - 1] & 0xC0) == 0x80)
			n--;
		if (n > 0) {
			value[n - 1] = 0;
			changed = value;
		}
	} else {
		const char *text = (event->keysym == WK_Return || event->keysym == WK_KP_Enter) ? "\n" : event->text;

		used = text[0] && (unsigned char)text[0] >= 0x20 && text[0] != 0x7F
		    && !(event->state & (ControlMask | Mod1Mask));
		if (text[0] == '\n')
			used = 1;
		if (used && !(max && atol(max) >= 0 && characters(value) + characters(text) > atol(max))) {
			changed = wstrconcat(value, text);
			free(value);
			value = changed;
		}
	}
	if (changed)
		controlChanged(wv, changed);
	free(value);
	return used;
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
			wv->pressedLink->uri ? followLink(wv, wv->pressedLink->uri)
				: controlClicked(wv, (SXNode *)wv->pressedLink->element);
		else if (wv->pressedLink == NULL)
			focusControl(wv, NULL);
		wv->pressedLink = NULL;
		break;
	case MotionNotify: {
		const SXLink *link = linkAt(wv, event->x, event->y);

		/* a hand over a link, a beam over a text field */
		WMSetViewCursor(wv->canvas, link == NULL ? WCDefault : link->uri ? WCPointer
				: IsTextControl(link->element) ? WCText : WCDefault);
		break;
	}
	}
}

static void keyPressed(WebView *wv, WMEvent *event)
{
	WMRect visible = WMGetScrollViewVisibleRect(wv->scroll);
	int screen = WMAX(LINE_SCROLL, (int)visible.size.height - LINE_SCROLL);

	if (wv->focused && typedIntoControl(wv, event))
		return;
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
		dropCascade(wv);
		dropStyleCache(wv);
		dropFonts(wv);	/* after the layout and the cascade that set text in them */
		free(wv->held);	/* none held: the resources and the layout gave them back */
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
	if ((double)visible.size.width != wv->laidWidth || wv->zoom != wv->laidZoom)
		relayout(wv);
}

WebView *CreateWebView(WMWidget *parent)
{
	WebView *wv = wmalloc(sizeof(WebView));

	if (webViewClass == 0)
		webViewClass = W_RegisterUserWidget();
	wv->widgetClass = webViewClass;
	wv->zoom = 1;
	wv->platform = *WingsPlatform(WMWidgetScreen(parent));
	wv->platform.load = viewLoad;
	wv->platform.loading = viewLoading;
	wv->platform.decodeImage = viewDecode;
	wv->platform.releaseImage = viewRelease;
	wv->platform.releaseLoaded = viewRelease;
	wv->platform.openFont = viewOpenFont;
	wv->platform.closeFont = viewCloseFont;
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
