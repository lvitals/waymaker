/*
 * headless.c -- an in-memory backend
 *
 * Surfaces are plain buffers, input comes from a queue filled with
 * WMHeadlessQueueEvent() (or directly through WMHandleEvent()), and the
 * "other clients" of the selection protocol are simulated by a small
 * table. Tests and offline tools (screenshots, documentation images) use
 * it; nothing in it is a stub.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
	WMSurface *surface;
	unsigned presents;
} HSurface;

typedef struct {
	unsigned width, height;
	WMArray *surfaces;	/* HSurface*, stacking order (bottom first) */
	WMEvent *queue;
	int queueLen, queueCap, queueHead;
	unsigned bells;
	WMCursorShape cursor;
	Bool textInput;	/* an input method asked for, at the cursor's box textRect */
	int textRect[4];
	/* external selection contents: [selection] mime -> text */
	char *extMime[2];
	char *extText[2];
	/* what we published: the mime types offered */
	WMArray *published[2];
	double scale;	/* of new top level surfaces */
	WMRect *outputs;	/* WMHeadlessSetOutputs; NULL: one */
	int outputCount;
} Headless;

static Headless *H(WMBackend *b)
{
	return b->data;
}

static HSurface *findSurface(Headless *h, WMSurface *s)
{
	HSurface *hs;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(h->surfaces, hs, iter) {
		if (hs->surface == s)
			return hs;
	}
	return NULL;
}

static void hDestroy(WMBackend *b)
{
	Headless *h = H(b);
	int i;

	WMFreeArray(h->surfaces);
	free(h->queue);
	free(h->outputs);
	for (i = 0; i < 2; i++) {
		wfree(h->extMime[i]);
		wfree(h->extText[i]);
		if (h->published[i])
			WMFreeArray(h->published[i]);
	}
	wfree(h);
	wfree(b);
}

static void hScreenSize(WMBackend *b, unsigned *w, unsigned *hh)
{
	*w = H(b)->width;
	*hh = H(b)->height;
}

static Bool allocPixels(WMSurface *s, unsigned w, unsigned h)
{
	unsigned pw = W_ScaledLength(w, s->scale), ph = W_ScaledLength(h, s->scale);
	uint32_t *pixels = calloc(pw && ph ? (size_t)pw * ph : 1, sizeof(uint32_t));

	if (pixels == NULL)
		return False;
	free(s->pixels);
	s->pixels = pixels;
	s->width = w;
	s->height = h;
	s->pixelWidth = pw;
	s->pixelHeight = ph;
	s->stride = pw;
	return True;
}

static Bool hCreateSurface(WMBackend *b, WMSurface *s)
{
	HSurface *hs;

	if (s->parent == NULL && H(b)->scale > 0)
		s->scale = H(b)->scale;
	if (!allocPixels(s, s->width, s->height))
		return False;
	hs = wmalloc(sizeof(HSurface));
	hs->surface = s;
	WMAddToArray(H(b)->surfaces, hs);
	return True;
}

static void hDestroySurface(WMBackend *b, WMSurface *s)
{
	HSurface *hs = findSurface(H(b), s);

	if (hs) {
		WMRemoveFromArray(H(b)->surfaces, hs);
		wfree(hs);
	}
	free(s->pixels);
	s->pixels = NULL;
}

static Bool hResizeSurface(WMBackend *b, WMSurface *s, unsigned w, unsigned h)
{
	(void)b;
	return allocPixels(s, w, h);
}

static void hMoveSurface(WMBackend *b, WMSurface *s, int x, int y)
{
	(void)b;
	s->x = x;
	s->y = y;
}

static void hMapSurface(WMBackend *b, WMSurface *s, Bool mapped)
{
	HSurface *hs = findSurface(H(b), s);

	s->mapped = mapped;
	/* newly mapped surfaces go on top, as a compositor would place them */
	if (hs && mapped) {
		WMRemoveFromArray(H(b)->surfaces, hs);
		WMAddToArray(H(b)->surfaces, hs);
	}
}

static void hRaiseSurface(WMBackend *b, WMSurface *s)
{
	HSurface *hs = findSurface(H(b), s);

	if (hs) {
		WMRemoveFromArray(H(b)->surfaces, hs);
		WMAddToArray(H(b)->surfaces, hs);
	}
}

static void hLowerSurface(WMBackend *b, WMSurface *s)
{
	HSurface *hs = findSurface(H(b), s);

	if (hs) {
		WMRemoveFromArray(H(b)->surfaces, hs);
		WMInsertInArray(H(b)->surfaces, 0, hs);
	}
}

static void hUpdateInfo(WMBackend *b, WMSurface *s)
{
	(void)b;
	(void)s;	/* title and hints live in the WMSurface itself */
}

static void hPresent(WMBackend *b, WMSurface *s, WMRect damage)
{
	HSurface *hs = findSurface(H(b), s);

	(void)damage;
	if (hs)
		hs->presents++;
}

static void hSetCursor(WMBackend *b, WMSurface *s, WMCursorShape cursor)
{
	(void)s;
	H(b)->cursor = cursor;
}

static void hTextInput(WMBackend *b, WMSurface *s, Bool active, int x, int y, int width, int height)
{
	Headless *h = H(b);

	(void)s;
	h->textInput = active;
	h->textRect[0] = x;
	h->textRect[1] = y;
	h->textRect[2] = width;
	h->textRect[3] = height;
}

static void hBell(WMBackend *b)
{
	H(b)->bells++;
}

static Bool hDispatch(WMBackend *b, int timeout_ms)
{
	Headless *h = H(b);
	Bool did = False;

	(void)timeout_ms;	/* the queue never fills up by itself */
	while (h->queueHead < h->queueLen) {
		WMEvent ev = h->queue[h->queueHead++];

		WMHandleEvent(&ev);
		did = True;
	}
	h->queueHead = h->queueLen = 0;
	return did;
}

static int hPending(WMBackend *b)
{
	return H(b)->queueLen - H(b)->queueHead;
}

static void hSetSelection(WMBackend *b, WMSelectionType sel, WMArray *mimeTypes)
{
	Headless *h = H(b);
	char *m;
	WMArrayIterator iter;

	if (h->published[sel])
		WMFreeArray(h->published[sel]);
	h->published[sel] = WMCreateArrayWithDestructor(4, wfree);
	WM_ITERATE_ARRAY(mimeTypes, m, iter) {
		WMAddToArray(h->published[sel], wstrdup(m));
	}
	/* we own it now; what other clients had is gone */
	wfree(h->extMime[sel]);
	wfree(h->extText[sel]);
	h->extMime[sel] = h->extText[sel] = NULL;
}

static void hClearSelection(WMBackend *b, WMSelectionType sel)
{
	Headless *h = H(b);

	if (h->published[sel]) {
		WMFreeArray(h->published[sel]);
		h->published[sel] = NULL;
	}
}

static Bool hRequestSelection(WMBackend *b, WMSelectionType sel, const char *mime, void *request)
{
	Headless *h = H(b);
	WMData *data = NULL;

	if (h->extText[sel] && (strcmp(mime, h->extMime[sel]) == 0 ||
				(strncmp(mime, "text/plain", 10) == 0 &&
				 strncmp(h->extMime[sel], "text/plain", 10) == 0)))
		data = WMCreateDataWithBytes(h->extText[sel], (unsigned)strlen(h->extText[sel]));
	W_DeliverSelectionData(request, data);
	if (data)
		WMReleaseData(data);
	return True;
}

static Bool hGrabScreenColor(WMBackend *b, int x, int y, RColor *color)
{
	WMSurface *s = WMHeadlessSurfaceAt(b, x, y);
	uint32_t px;
	unsigned a;

	if (s == NULL) {
		/* the desktop color of WMHeadlessSnapshotScreen */
		color->red = 0x50;
		color->green = 0x50;
		color->blue = 0x70;
		color->alpha = 255;
		return True;
	}
	px = WMHeadlessPixel(s, x - s->x, y - s->y);
	a = px >> 24;
	color->alpha = 255;
	color->red = (unsigned char)(a ? (((px >> 16) & 0xff) * 255 + a / 2) / a : 0);
	color->green = (unsigned char)(a ? (((px >> 8) & 0xff) * 255 + a / 2) / a : 0);
	color->blue = (unsigned char)(a ? ((px & 0xff) * 255 + a / 2) / a : 0);
	return True;
}

static int hOutputCount(WMBackend *b)
{
	return H(b)->outputCount > 0 ? H(b)->outputCount : 1;
}

/* the output with the point, else the nearest one */
static Bool hOutputArea(WMBackend *b, int x, int y, WMRect *area)
{
	Headless *h = H(b);
	long best = -1;
	int i;

	for (i = 0; i < h->outputCount; i++) {
		WMRect *r = &h->outputs[i];
		long dx = x < r->pos.x ? r->pos.x - x : x >= r->pos.x + (int)r->size.width ?
			x - (r->pos.x + (int)r->size.width - 1) : 0;
		long dy = y < r->pos.y ? r->pos.y - y : y >= r->pos.y + (int)r->size.height ?
			y - (r->pos.y + (int)r->size.height - 1) : 0;
		long d = dx * dx + dy * dy;

		if (best < 0 || d < best) {
			best = d;
			*area = *r;
		}
	}
	return best >= 0 ? True : False;
}

static const WMBackendOps headlessOps = {
	"headless",
	hDestroy,
	hScreenSize,
	hCreateSurface,
	hDestroySurface,
	hResizeSurface,
	hMoveSurface,
	hMapSurface,
	hRaiseSurface,
	hLowerSurface,
	hUpdateInfo,
	hPresent,
	hSetCursor,
	hBell,
	hDispatch,
	hPending,
	hSetSelection,
	hClearSelection,
	hRequestSelection,
	hGrabScreenColor,
	NULL,	/* beginMove: the toolkit moves surfaces itself */
	NULL,	/* inhibitShortcuts: no compositor */
	NULL,	/* startDrag: nothing outside */
	hOutputCount,
	hOutputArea,
	hTextInput,
	NULL,	/* setActivationToken: no compositor */
	NULL	/* surfaceBusy: painted at once */
};

WMBackend *WMCreateHeadlessBackend(unsigned width, unsigned height)
{
	WMBackend *b = wmalloc(sizeof(WMBackend));
	Headless *h = wmalloc(sizeof(Headless));

	h->width = width ? width : 1024;
	h->height = height ? height : 768;
	h->surfaces = WMCreateArray(8);
	b->ops = &headlessOps;
	b->data = h;
	return b;
}

void WMHeadlessQueueEvent(WMBackend *b, const WMEvent *event)
{
	Headless *h = H(b);

	if (h->queueLen == h->queueCap) {
		h->queueCap = h->queueCap ? h->queueCap * 2 : 32;
		h->queue = realloc(h->queue, sizeof(WMEvent) * (size_t)h->queueCap);
		if (h->queue == NULL)
			wfatal("out of memory");
	}
	h->queue[h->queueLen++] = *event;
}

int WMHeadlessQueuedEvents(WMBackend *b)
{
	return hPending(b);
}

int WMHeadlessSurfaceCount(WMBackend *b)
{
	return WMGetArrayItemCount(H(b)->surfaces);
}

WMSurface *WMHeadlessGetSurface(WMBackend *b, int index)
{
	HSurface *hs = WMGetFromArray(H(b)->surfaces, index);

	return hs ? hs->surface : NULL;
}

WMSurface *WMHeadlessSurfaceAt(WMBackend *b, int x, int y)
{
	HSurface *hs;
	WMArrayIterator iter;

	WM_ETARETI_ARRAY(H(b)->surfaces, hs, iter) {
		WMSurface *s = hs->surface;

		if (s->mapped && x >= s->x && y >= s->y && x < s->x + (int)s->width &&
		    y < s->y + (int)s->height)
			return s;
	}
	return NULL;
}

unsigned WMHeadlessPresentCount(WMBackend *b, WMSurface *s)
{
	HSurface *hs = findSurface(H(b), s);

	return hs ? hs->presents : 0;
}

unsigned WMHeadlessBellCount(WMBackend *b)
{
	return H(b)->bells;
}

WMCursorShape WMHeadlessCursor(WMBackend *b)
{
	return H(b)->cursor;
}

Bool WMHeadlessTextInput(WMBackend *b, int rect[4])
{
	if (rect)
		memcpy(rect, H(b)->textRect, sizeof(H(b)->textRect));
	return H(b)->textInput;
}

void WMHeadlessSetExternalSelection(WMBackend *b, WMSelectionType sel, const char *mime,
				    const char *text)
{
	Headless *h = H(b);

	wfree(h->extMime[sel]);
	wfree(h->extText[sel]);
	h->extMime[sel] = mime ? wstrdup(mime) : NULL;
	h->extText[sel] = text ? wstrdup(text) : NULL;
	if (h->published[sel]) {
		WMFreeArray(h->published[sel]);
		h->published[sel] = NULL;
	}
	/* another client took the selection */
	if (b->screen && text)
		W_LoseSelection(b->screen, sel);
}

char *WMHeadlessFetchSelection(WMBackend *b, WMSelectionType sel, const char *mime)
{
	Headless *h = H(b);
	WMData *data;
	char *text;

	if (h->published[sel] == NULL || b->screen == NULL)
		return NULL;
	data = W_ConvertSelection(b->screen, sel, mime);
	if (data == NULL)
		return NULL;
	text = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	WMReleaseData(data);
	return text;
}

uint32_t WMHeadlessPixel(WMSurface *s, int x, int y)
{
	if (s == NULL || x < 0 || y < 0 || x >= (int)s->width || y >= (int)s->height)
		return 0;
	/* the top left device pixel of the logical one */
	x = (int)W_ScaledLength((unsigned)x, s->scale);
	y = (int)W_ScaledLength((unsigned)y, s->scale);
	return s->pixels[(size_t)y * s->stride + (size_t)x];
}

static void unpremultiply(uint32_t px, RColor *c)
{
	unsigned a = px >> 24;

	c->alpha = (unsigned char)a;
	if (a == 0) {
		c->red = c->green = c->blue = 0;
	} else {
		c->red = (unsigned char)((((px >> 16) & 0xff) * 255 + a / 2) / a);
		c->green = (unsigned char)((((px >> 8) & 0xff) * 255 + a / 2) / a);
		c->blue = (unsigned char)(((px & 0xff) * 255 + a / 2) / a);
	}
}

RImage *WMHeadlessSnapshotSurface(WMSurface *s)
{
	RImage *img = RCreateImage(s->pixelWidth, s->pixelHeight, 1);
	unsigned x, y;

	if (img == NULL)
		return NULL;
	for (y = 0; y < s->pixelHeight; y++)
		for (x = 0; x < s->pixelWidth; x++) {
			RColor c;

			unpremultiply(s->pixels[(size_t)y * s->stride + x], &c);
			ROperatePixel(img, RClearOperation, (int)x, (int)y, &c);
		}
	return img;
}

RImage *WMHeadlessSnapshotScreen(WMBackend *b)
{
	Headless *h = H(b);
	RImage *img = RCreateImage(h->width, h->height, 0);
	RColor desktop = { 0x50, 0x50, 0x70, 255 };
	HSurface *hs;
	WMArrayIterator iter;

	if (img == NULL)
		return NULL;
	RClearImage(img, &desktop);
	WM_ITERATE_ARRAY(h->surfaces, hs, iter) {
		RImage *simg;

		if (!hs->surface->mapped)
			continue;
		simg = WMHeadlessSnapshotSurface(hs->surface);
		if (simg) {
			RCombineArea(img, simg, 0, 0, (unsigned)simg->width, (unsigned)simg->height,
				     hs->surface->x, hs->surface->y);
			RReleaseImage(simg);
		}
	}
	return img;
}

void WMHeadlessSetScale(WMBackend *b, double scale)
{
	HSurface *hs;
	WMArrayIterator iter;

	H(b)->scale = scale;
	WM_ITERATE_ARRAY(H(b)->surfaces, hs, iter) {
		W_SetSurfaceScale(hs->surface, scale);
	}
}

void WMHeadlessSetOutputs(WMBackend *b, const WMRect *outputs, int count)
{
	Headless *h = H(b);

	free(h->outputs);
	h->outputs = NULL;
	h->outputCount = 0;
	if (outputs == NULL || count <= 0)
		return;
	h->outputs = wmalloc(sizeof(WMRect) * (size_t)count);
	memcpy(h->outputs, outputs, sizeof(WMRect) * (size_t)count);
	h->outputCount = count;
}
