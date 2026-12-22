/*
 * test_core.c -- screen, views, painting, events, focus, selections, DnD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"
#include "xkbmap.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void testScreen(void)
{
	WMColor *c;
	WMFont *f;
	WMPixmap *p;

	CHECK(tScreen != NULL);
	CHECK_INT(WMScreenWidth(tScreen), 800);
	CHECK_INT(WMScreenHeight(tScreen), 600);

	c = WMGrayColor(tScreen);
	CHECK_INT(WMColorPixel(c), 0xffaeaaaeUL);
	WMReleaseColor(c);
	c = WMCreateNamedColor(tScreen, "#336699", True);
	CHECK(c != NULL);
	{
		char *d = WMGetColorRGBDescription(c);

		CHECK_STR(d, "#336699");
		wfree(d);
	}
	WMReleaseColor(c);
	CHECK(WMCreateNamedColor(tScreen, "no such color", True) == NULL);

	f = WMDefaultSystemFont(tScreen);
	CHECK(WMFontHeight(f) >= 12 && WMFontHeight(f) <= 16);
	CHECK(WMWidthOfString(f, "WWW", 3) > WMWidthOfString(f, "iii", 3));
	CHECK(WMWidthOfString(f, "ação", -1) == WMWidthOfString(f, "acao", -1) ||
	      WMWidthOfString(f, "ação", -1) > 0);
	WMReleaseFont(f);
	f = WMCreateFont(tScreen, "Mono:pixelsize=14");
	CHECK_INT(WMWidthOfString(f, "iii", 3), WMWidthOfString(f, "WWW", 3));
	WMReleaseFont(f);
	f = WMCreateFont(tScreen, "Sans:bold:size=10");	/* 10pt = 13px at 96 dpi */
	CHECK_INT(WMFontPixelSize(f), 13);
	WMReleaseFont(f);

	p = WMGetSystemPixmap(tScreen, WSIArrowUp);
	CHECK(p != NULL);
	CHECK_INT(WMGetPixmapSize(p).width, 9);
	WMReleasePixmap(p);
	p = WMGetApplicationIconPixmap(tScreen);
	CHECK(p != NULL && WMGetPixmapSize(p).width == 48);
}

static void testFontCoverage(void)
{
	WMFont *mono = WMCreateFont(tScreen, "Mono:pixelsize=14");
	WMFont *big = WMCreateFont(tScreen, "Mono:pixelsize=37");
	WMFont *sans = WMCreateFont(tScreen, "Sans:italic:bold:pixelsize=19");
	int repl = WMWidthOfString(sans, "\xef\xbf\xbd", -1);

	/* any pixel size: outlines are rasterized on demand */
	CHECK_INT(WMFontPixelSize(big), 37);
	CHECK(WMFontHeight(big) > 2 * WMFontHeight(mono) - 4);
	CHECK_INT(WMWidthOfString(mono, "M", 1) * 10, WMWidthOfString(mono, "MMMMMMMMMM", 10));
	/* scripts beyond Latin-1: Greek, Cyrillic, Hebrew, arrows, math, braille */
	CHECK(WMFontHasGlyph(mono, 0x03bb));
	CHECK(WMFontHasGlyph(mono, 0x0436));
	CHECK(WMFontHasGlyph(mono, 0x05d0));
	CHECK(WMFontHasGlyph(mono, 0x21d2));
	CHECK(WMFontHasGlyph(mono, 0x2200));
	CHECK(WMFontHasGlyph(mono, 0x28ff));
	CHECK(WMFontHasGlyph(sans, 0x1ec7));	/* Vietnamese */
	CHECK(!WMFontHasGlyph(mono, 0x4e16));	/* no CJK */
	/* a missing glyph draws the replacement character */
	CHECK(repl > 0);
	CHECK_INT(WMWidthOfString(sans, "\xe4\xb8\x96", -1), repl);
	/* "ação" in bold italic: real glyphs, not replacements */
	CHECK(WMWidthOfString(sans, "\xc3\xa7", -1) != repl);
	WMReleaseFont(mono);
	WMReleaseFont(big);
	WMReleaseFont(sans);
}

static void testConfigureHints(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "hints");
	WMEvent ev;

	WMResizeWidget(win, 100, 100);
	WMSetWindowBaseSize(win, 4, 4);
	WMSetWindowResizeIncrements(win, 8, 16);
	WMRealizeWidget(win);
	memset(&ev, 0, sizeof(ev));
	ev.type = ConfigureNotify;
	ev.window = WMWidgetView(win);
	ev.width = 503;
	ev.height = 301;
	WMHandleEvent(&ev);
	/* a normal resize snaps to the increments */
	CHECK_INT(WMWidgetWidth(win), 500);
	CHECK_INT(WMWidgetHeight(win), 292);
	/* a maximized window takes the size exactly */
	ev.detail = WMConfigureExact;
	ev.width = 1917;
	ev.height = 1033;
	WMHandleEvent(&ev);
	CHECK_INT(WMWidgetWidth(win), 1917);
	CHECK_INT(WMWidgetHeight(win), 1033);
	WMDestroyWidget(win);
}

static void testDecoration(void)
{
	WMDecoration d;
	int th = WMDecorationTitleHeight(tScreen), rh = WMDecorationResizeBarHeight(tScreen);
	unsigned w = 300;
	uint32_t *title = calloc((size_t)w * (size_t)th, 4), *bar = calloc((size_t)w * (size_t)rh, 4);

	memset(&d, 0, sizeof(d));
	d.title = "wterm";
	d.width = w;
	d.focused = True;
	CHECK(th >= 21);	/* Window Maker's height at least */
	CHECK_INT(rh, 8);
	WMPaintDecorationTitle(tScreen, &d, title, w, 1.0);
	WMPaintDecorationResizeBar(tScreen, &d, bar, w, 1.0);
	/* focused: black title bar; the gray resize bar */
	CHECK_INT(title[(size_t)(th / 2) * w + w / 2 - 60] & 0xffffff, 0);
	CHECK_INT(bar[(size_t)(rh / 2) * w + w / 2] & 0xffffff, GRAY);
	/* the default layout: close at the left, minimize and maximize at the right */
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, 8, th / 2), WMDecoAreaClose);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8, th / 2), WMDecoAreaMaximize);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8 - (th - 6) - 2, th / 2), WMDecoAreaMiniaturize);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w / 2, th / 2), WMDecoAreaTitle);
	/* a panel's title bar: the buttons left out are title there */
	d.hidden = (1u << WMDecoButtonMiniaturize) | (1u << WMDecoButtonMaximize);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, 8, th / 2), WMDecoAreaClose);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8, th / 2), WMDecoAreaTitle);
	d.hidden |= 1u << WMDecoButtonClose;
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, 8, th / 2), WMDecoAreaTitle);
	/* a window of one size, no maximize: minimize takes the corner, no gap left there */
	d.hidden = 1u << WMDecoButtonMaximize;
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8, th / 2), WMDecoAreaMiniaturize);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8 - (th - 6) - 2, th / 2), WMDecoAreaTitle);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, 8, th / 2), WMDecoAreaClose);
	/* nor at the left: close left out, nothing there; the right ones keep their corner */
	d.hidden = 1u << WMDecoButtonClose;
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, 8, th / 2), WMDecoAreaTitle);
	CHECK_INT(WMDecorationTitleArea(tScreen, &d, w - 8, th / 2), WMDecoAreaMaximize);
	d.hidden = 0;
	CHECK_INT(WMDecorationResizeBarArea(tScreen, &d, 5), WMDecoAreaResizeLeft);
	CHECK_INT(WMDecorationResizeBarArea(tScreen, &d, w / 2), WMDecoAreaResize);
	CHECK_INT(WMDecorationResizeBarArea(tScreen, &d, w - 5), WMDecoAreaResizeRight);
	/* modern: the symbol of the button under the pointer only (close: its x at its center) */
	{
		WMPainter *p = WMCreateImagePainter(tScreen, title, w, (unsigned)th, w, 1.0);
		double size, gap, pad;
		int cy = th / 2, close, mini;

		WMDecorationButtonMetrics(tScreen, "modern", 0, &size, &gap, &pad);
		close = (int)(pad + size / 2);
		mini = (int)(w - pad - size - gap - size / 2);
		d.hover = True;
		d.hoverButton = WMDecoButtonClose;
		WMPaintDecorationTitlePreview(tScreen, p, 0, 0, &d, "modern", NULL, 0, NULL);
		CHECK(((title[(size_t)cy * w + close] >> 16) & 0xff) < 0x80);	/* the dark x, not the red */
		CHECK_INT(title[(size_t)cy * w + mini] & 0xffffff, 0xfebc2e);	/* plain yellow: no bar */
		d.hoverButton = WMDecoButtonMiniaturize;
		WMPaintDecorationTitlePreview(tScreen, p, 0, 0, &d, "modern", NULL, 0, NULL);
		CHECK_INT(title[(size_t)cy * w + close] & 0xffffff, 0xff5f57);	/* plain red: no x */
		CHECK(((title[(size_t)cy * w + mini] >> 16) & 0xff) < 0xc0);	/* the dark bar, not the yellow */
		d.hover = False;
		d.hoverButton = WMDecoButtonNone;
		WMDestroyPainter(p);
	}
	/* unfocused: the gray title bar */
	d.focused = False;
	WMPaintDecorationTitle(tScreen, &d, title, w, 1.0);
	CHECK_INT(title[(size_t)(th / 2) * w + w / 2 - 60] & 0xffffff, GRAY);
	if (getenv("WINGS_DECO_SNAPSHOT")) {
		RImage *img = RCreateImage(w, (unsigned)(th + rh), 1);
		unsigned i;

		d.focused = True;
		WMPaintDecorationTitle(tScreen, &d, title, w, 1.0);
		for (i = 0; i < w * (unsigned)th; i++) {
			img->data[4 * i] = (title[i] >> 16) & 255;
			img->data[4 * i + 1] = (title[i] >> 8) & 255;
			img->data[4 * i + 2] = title[i] & 255;
			img->data[4 * i + 3] = 255;
		}
		for (i = 0; i < w * (unsigned)rh; i++) {
			img->data[4 * (w * (unsigned)th + i)] = (bar[i] >> 16) & 255;
			img->data[4 * (w * (unsigned)th + i) + 1] = (bar[i] >> 8) & 255;
			img->data[4 * (w * (unsigned)th + i) + 2] = bar[i] & 255;
			img->data[4 * (w * (unsigned)th + i) + 3] = 255;
		}
		RSaveImage(img, getenv("WINGS_DECO_SNAPSHOT"), "PNG");
		RReleaseImage(img);
	}
	free(title);
	free(bar);
}

static void testWindowAndViews(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "test");
	WMFrame *frame;
	WMLabel *label;
	WMSurface *s;
	WMBackend *b = WMScreenBackend(tScreen);
	int surfaces = WMHeadlessSurfaceCount(b);

	WMResizeWidget(win, 200, 100);
	WMSetWindowTitle(win, "Hello");
	frame = WMCreateFrame(win);
	WMMoveWidget(frame, 10, 10);
	WMResizeWidget(frame, 100, 60);
	WMSetFrameTitle(frame, "Group");
	label = WMCreateLabel(frame);
	WMMoveWidget(label, 10, 20);
	WMResizeWidget(label, 80, 20);
	WMSetLabelText(label, "Label");

	WMRealizeWidget(win);
	WMMapSubwidgets(frame);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	CHECK_INT(WMHeadlessSurfaceCount(b), surfaces + 1);
	s = W_ViewSurface(WMWidgetView(win));
	CHECK(s != NULL && s->mapped);
	CHECK_STR(s->title, "Hello");
	CHECK_INT(s->width, 200);

	/* background is the WINGs gray */
	CHECK_INT(tPixel(win, 195, 95), GRAY);
	/* the groove relief of the frame: dark then white */
	CHECK_INT(tPixel(frame, 0, 30), DARK);
	CHECK_INT(tPixel(frame, 1, 30), WHITE);
	/* text was drawn in the label */
	CHECK(tCountNot(label, GRAY) > 20);
	CHECK(WMHeadlessPresentCount(b, s) >= 1);

	/* hit testing */
	CHECK(WMViewAtPoint(WMWidgetView(win), 25, 35) == WMWidgetView(label));
	CHECK(WMViewAtPoint(WMWidgetView(win), 12, 12) == WMWidgetView(frame));
	CHECK(WMViewAtPoint(WMWidgetView(win), 150, 50) == WMWidgetView(win));

	/* unmapped views do not paint nor get hit */
	WMUnmapWidget(label);
	CHECK_INT(tCountNot(label, GRAY), 0);
	CHECK(WMViewAtPoint(WMWidgetView(win), 25, 35) == WMWidgetView(frame));

	/* resizing the window resizes the surface */
	WMResizeWidget(win, 300, 150);
	CHECK_INT(s->width, 300);
	CHECK_INT(tPixel(win, 295, 145), GRAY);

	WMDestroyWidget(win);
	CHECK_INT(WMHeadlessSurfaceCount(b), surfaces);
}

static int clicks;
static void *clickedWith;

static void onClick(WMWidget *self, void *data)
{
	(void)self;
	clicks++;
	clickedWith = data;
}

static void testButtons(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "buttons");
	WMButton *push = WMCreateButton(win, WBTMomentaryPush);
	WMButton *toggle = WMCreateButton(win, WBTToggle);
	WMButton *sw = WMCreateButton(win, WBTSwitch);
	WMButton *r1 = WMCreateButton(win, WBTRadio), *r2 = WMCreateButton(win, WBTRadio);
	WMButton *tri = WMCreateButton(win, WBTTriState);
	unsigned long before;

	WMMoveWidget(push, 10, 10);
	WMSetButtonText(push, "OK");
	WMSetButtonAction(push, onClick, &clicks);
	WMMoveWidget(toggle, 80, 10);
	WMMoveWidget(sw, 10, 40);
	WMMoveWidget(r1, 10, 70);
	WMMoveWidget(r2, 10, 90);
	WMMoveWidget(tri, 10, 120);
	WMGroupButtons(r1, r2);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);

	/* raised relief: white top-left, black bottom-right */
	CHECK_INT(tPixel(push, 0, 0), WHITE);
	CHECK_INT(tPixel(push, 59, 23), BLACK);
	CHECK_INT(tPixel(push, 58, 22), DARK);

	clicks = 0;
	tPress(push, 20, 10, Button1);
	/* momentary push lights up white while held */
	CHECK_INT(tPixel(push, 30, 3), WHITE);
	tRelease(push, 20, 10, Button1);
	CHECK_INT(clicks, 1);
	CHECK(clickedWith == &clicks);
	CHECK_INT(WMGetButtonSelected(push), 0);
	CHECK_INT(tPixel(push, 30, 3), GRAY);

	/* release outside: no click */
	tPress(push, 20, 10, Button1);
	tMotion(push, 200, 10, Button1Mask);
	tRelease(push, 200, 10, Button1);
	CHECK_INT(clicks, 1);
	/* leave and come back while held: click */
	tPress(push, 20, 10, Button1);
	tMotion(push, 200, 10, Button1Mask);
	tMotion(push, 20, 10, Button1Mask);
	tRelease(push, 20, 10, Button1);
	CHECK_INT(clicks, 2);

	tClick(toggle, 5, 5);
	CHECK_INT(WMGetButtonSelected(toggle), 1);
	tClick(toggle, 5, 5);
	CHECK_INT(WMGetButtonSelected(toggle), 0);

	before = tPixel(sw, 8, 8);
	tClick(sw, 5, 5);
	CHECK_INT(WMGetButtonSelected(sw), 1);
	CHECK(tPixel(sw, 8, 8) != before || tCountNot(sw, GRAY) > 0);

	/* stretched across its row: the mark and the text are clicked, the empty rest is not */
	WMSetButtonText(sw, "On");
	WMResizeWidget(sw, 250, 40);
	tClick(sw, 200, 20);
	CHECK_INT(WMGetButtonSelected(sw), 1);
	tClick(sw, 5, 1);
	CHECK_INT(WMGetButtonSelected(sw), 1);
	tClick(sw, 30, 20);	/* the text */
	CHECK_INT(WMGetButtonSelected(sw), 0);
	tClick(sw, 5, 20);	/* the mark */
	CHECK_INT(WMGetButtonSelected(sw), 1);
	WMResizeWidget(sw, 100, 20);

	tClick(r1, 5, 5);
	CHECK_INT(WMGetButtonSelected(r1), 1);
	tClick(r2, 5, 5);
	CHECK_INT(WMGetButtonSelected(r2), 1);
	CHECK_INT(WMGetButtonSelected(r1), 0);
	tClick(r2, 5, 5);	/* radio stays on */
	CHECK_INT(WMGetButtonSelected(r2), 1);

	tClick(tri, 5, 5);
	CHECK_INT(WMGetButtonSelected(tri), 1);
	tClick(tri, 5, 5);
	CHECK_INT(WMGetButtonSelected(tri), -1);
	tClick(tri, 5, 5);
	CHECK_INT(WMGetButtonSelected(tri), 0);

	/* disabled buttons ignore the mouse */
	WMSetButtonEnabled(push, False);
	tClick(push, 20, 10);
	CHECK_INT(clicks, 2);
	WMSetButtonEnabled(push, True);

	/* key equivalent */
	WMSetButtonKeyEquivalent(push, WK_Return, 0);
	tKey(win, WK_Return, "\r", 0);
	CHECK_INT(clicks, 3);
	WMPerformButtonClick(push);
	CHECK_INT(clicks, 4);

	WMDestroyWidget(win);
}

static int focusIns, focusOuts;

static void focusHandler(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type == FocusIn)
		focusIns++;
	else if (ev->type == FocusOut)
		focusOuts++;
}

static unsigned lastKey;

static void keyHandler(WMEvent *ev, void *data)
{
	(void)data;
	lastKey = ev->keysym;
}

static void testFocusAndKeys(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "focus");
	WMView *a = WMCreateView(WMWidgetView(win), NULL), *b = WMCreateView(WMWidgetView(win), NULL);

	WMSetViewAcceptsFocus(a, True);
	WMSetViewAcceptsFocus(b, True);
	WMCreateEventHandler(a, FocusChangeMask | KeyPressMask, focusHandler, NULL);
	WMCreateEventHandler(b, FocusChangeMask, focusHandler, NULL);
	WMCreateEventHandler(a, KeyPressMask, keyHandler, NULL);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);

	focusIns = focusOuts = 0;
	WMSetFocusToView(a);
	CHECK(WMGetFocusedView(win) == a);
	CHECK_INT(focusIns, 1);
	tKey(NULL, 'x', "x", 0);
	CHECK_INT(lastKey, 'x');
	tKey(win, WK_Tab, "\t", 0);
	CHECK(WMGetFocusedView(win) == b);
	CHECK_INT(focusOuts, 1);
	tKey(win, WK_Tab, "\t", ShiftMask);
	CHECK(WMGetFocusedView(win) == a);
	WMDestroyWidget(win);
}

static int modalResult;

static void breakModal(void *data)
{
	modalResult = 1;
	WMBreakModalLoop(data);
}

static void testModalAndTimers(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "modal");

	WMRealizeWidget(win);
	WMMapWidget(win);
	modalResult = 0;
	WMAddTimerHandler(10, breakModal, tScreen);
	WMRunModalLoop(tScreen, WMWidgetView(win));
	CHECK_INT(modalResult, 1);
	WMDestroyWidget(win);
}

static char *pasted;

static void pasteDone(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cd)
{
	(void)view;
	(void)sel;
	(void)mime;
	(void)cd;
	wfree(pasted);
	pasted = data ? wstrndup(WMDataBytes(data), WMGetDataLength(data)) : NULL;
}

static void testSelection(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "sel");
	WMView *v = WMWidgetView(win);
	WMBackend *b = WMScreenBackend(tScreen);
	char *ext;

	WMSetSelectionText(v, WMSelectionClipboard, "copied text");
	WMRequestSelection(v, WMSelectionClipboard, "text/plain;charset=utf-8", pasteDone, NULL);
	CHECK_STR(pasted, "copied text");
	ext = WMHeadlessFetchSelection(b, WMSelectionClipboard, "text/plain");
	CHECK_STR(ext, "copied text");
	wfree(ext);

	/* another client copies something */
	WMHeadlessSetExternalSelection(b, WMSelectionClipboard, "text/plain", "from outside");
	WMRequestSelection(v, WMSelectionClipboard, "text/plain", pasteDone, NULL);
	CHECK_STR(pasted, "from outside");
	wfree(pasted);
	pasted = NULL;
	WMDestroyWidget(win);
}

static int dropped;
static char *droppedText;

static WMArray *srcTypes(WMView *self)
{
	WMArray *a = WMCreateArray(1);

	(void)self;
	WMAddToArray(a, "text/plain");
	return a;
}

static WMDragOperationType srcOp(WMView *self)
{
	(void)self;
	return WDOperationCopy;
}

static WMData *srcFetch(WMView *self, char *type)
{
	(void)self;
	(void)type;
	return WMCreateDataWithBytes("dragged", 7);
}

static void srcEnded(WMView *self, WMPoint *p, Bool deposited)
{
	(void)self;
	(void)p;
	if (deposited)
		dropped += 100;
}

static void dstPerform(WMView *self, WMArray *data, WMArray *ops, WMPoint *where)
{
	WMData *d = WMGetFromArray(data, 0);

	(void)self;
	(void)ops;
	(void)where;
	dropped++;
	wfree(droppedText);
	droppedText = wstrndup(WMDataBytes(d), WMGetDataLength(d));
}

static void testDragAndDrop(void)
{
	static WMDragSourceProcs sprocs = { srcTypes, srcOp, NULL, NULL, NULL, srcEnded, srcFetch };
	static WMDragDestinationProcs dprocs = { NULL, NULL, NULL, NULL, dstPerform, NULL };
	WMWindow *win = WMCreateWindow(tScreen, "dnd");
	WMFrame *src = WMCreateFrame(win), *dst = WMCreateFrame(win);
	WMArray *types = WMCreateArray(1);

	WMMoveWidget(src, 10, 10);
	WMMoveWidget(dst, 100, 10);
	WMSetViewDraggable(WMWidgetView(src), &sprocs, NULL);
	WMAddToArray(types, "text/plain");
	WMRegisterViewForDraggedTypes(WMWidgetView(dst), types);
	WMFreeArray(types);
	WMSetViewDragDestinationProcs(WMWidgetView(dst), &dprocs);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);

	dropped = 0;
	tDrag(src, 5, 5, 105, 5);
	CHECK_INT(dropped, 101);
	CHECK_STR(droppedText, "dragged");
	/* dropping outside of a destination is not a deposit */
	dropped = 0;
	tDrag(src, 5, 5, 60, 80);
	CHECK_INT(dropped, 0);
	wfree(droppedText);
	droppedText = NULL;
	WMDestroyWidget(win);

	/* a scroller inside a source (a file list) drags its knob, not the source */
	{
		WMWindow *w2 = WMCreateWindow(tScreen, "dnd2");
		WMFrame *list = WMCreateFrame(w2);
		WMScroller *sc = WMCreateScroller(list);

		WMResizeWidget(list, 80, 140);
		WMMoveWidget(sc, 0, 0);
		WMResizeWidget(sc, 20, 120);
		WMSetScrollerParameters(sc, 0, 0.05f);
		WMSetViewDraggable(WMWidgetView(list), &sprocs, NULL);
		WMRealizeWidget(w2);
		WMMapSubwidgets(list);
		WMMapSubwidgets(w2);
		WMMapWidget(w2);
		dropped = 0;
		tPress(sc, 10, 2 + 2 * 17 + 8, Button1);
		tMotion(sc, 30, 70, Button1Mask);	/* off the scroller, past the drag threshold */
		CHECK(WMGetScrollerValue(sc) > 0.3f);
		tMotion(sc, 10, 200, Button1Mask);
		CHECK(WMGetScrollerValue(sc) > 0.99f);
		tRelease(sc, 10, 200, Button1);
		CHECK_INT(dropped, 0);
		WMDestroyWidget(w2);
	}
}

static void testBalloon(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "balloon");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush);
	long start;

	WMSetBalloonEnabled(tScreen, True);
	WMSetBalloonDelay(tScreen, 5);
	WMSetBalloonTextForView("Help text", WMWidgetView(b));
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	tMotion(b, 5, 5, 0);
	start = wgetmilliseconds();
	while (!WMIsBalloonVisible(tScreen) && wgetmilliseconds() - start < 500)
		WMProcessEvents(tScreen, 10);
	CHECK(WMIsBalloonVisible(tScreen));
	tMotion(win, 300, 150, 0);
	CHECK(!WMIsBalloonVisible(tScreen));
	WMSetBalloonEnabled(tScreen, False);
	WMDestroyWidget(win);
}

/* the balloon's surface, NULL when none is shown */
static WMSurface *balloonSurface(void)
{
	int i;

	for (i = 0; i < WMHeadlessSurfaceCount(WMScreenBackend(tScreen)); i++) {
		WMSurface *s = WMHeadlessGetSurface(WMScreenBackend(tScreen), i);

		if (s->kind == WMSurfaceTooltip && s->mapped)
			return s;
	}
	return NULL;
}

/* the balloon of a button at y of a window at wy: under it (below), else over it */
static void balloonAt(int wy, int y, Bool below)
{
	WMWindow *win = WMCreateWindow(tScreen, "balloon");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush);
	WMSurface *s;
	long start;

	WMResizeWidget(win, 200, 100);
	WMMoveWidget(b, 20, y);
	WMResizeWidget(b, 40, 24);
	WMSetBalloonEnabled(tScreen, True);
	WMSetBalloonDelay(tScreen, 5);
	WMSetBalloonTextForView("Help text", WMWidgetView(b));
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMoveWidget(win, 100, wy);
	WMMapWidget(win);
	tMotion(b, 5, 5, 0);
	start = wgetmilliseconds();
	while (!WMIsBalloonVisible(tScreen) && wgetmilliseconds() - start < 500)
		WMProcessEvents(tScreen, 10);
	s = balloonSurface();
	CHECK(s != NULL);
	if (s) {
		WMPoint at = WMGetViewScreenPosition(WMWidgetView(b));

		/* the backend is told what it points at: the button */
		CHECK_INT(s->anchor.pos.y, at.y);
		CHECK_INT((int)s->anchor.size.height, 24);
		CHECK(s->anchor.pos.x >= at.x && s->anchor.pos.x < at.x + 40);
		/* never over the button it is about */
		CHECK(s->y >= at.y + 24 || s->y + (int)s->height <= at.y);
		CHECK(below ? s->y >= at.y + 24 : s->y + (int)s->height <= at.y);
	}
	tMotion(win, 150, 90, 0);
	WMSetBalloonEnabled(tScreen, False);
	WMDestroyWidget(win);
}

/* under its view when there is room, over it at the bottom of the screen */
static void testBalloonPlacement(void)
{
	balloonAt(0, 10, True);
	balloonAt(600 - 100, 70, False);
}


/*
 * The palette of a theme: WidgetBackColor... in WMGLOBAL (WPrefs writes
 * them) recolor the widgets already on the screen; without them NeXT's.
 */
static void writeGlobal(const char *text)
{
	char *path = wdefaultspathfordomain("WMGLOBAL");
	FILE *f;

	wmkdirhier(wuserconfigpath());
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	wfree(path);
}

static void testPalette(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "palette");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush);
	WMTextField *t = WMCreateTextField(win);
	char *path;

	WMResizeWidget(win, 200, 100);
	WMResizeWidget(b, 60, 24);
	WMMoveWidget(t, 0, 40);
	WMResizeWidget(t, 100, 22);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	CHECK_INT(tPixel(b, 30, 12), GRAY);
	CHECK_INT(tPixel(t, 50, 3), WHITE);

	/* Adwaita Dark: the face, the fields and the text of the theme, the edges from the face */
	writeGlobal("{ WidgetBackColor = \"#222226\"; WidgetTextColor = \"#ffffff\"; WidgetBaseColor = \"#1d1d20\"; }");
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(tPixel(b, 30, 12), 0x36363aUL);	/* a bordered button a shade over the face */
	CHECK_INT(tPixel(t, 50, 3), 0x1d1d20UL);
	{
		WMColor *text = WMTextColor(tScreen);

		CHECK_INT(WMRedComponentOfColor(text) >> 8, 0xff);
		WMReleaseColor(text);
	}
	CHECK(tPixel(b, 0, 0) != WHITE);	/* the light edge: lighter than the face, not white */
	CHECK(tPixel(b, 0, 0) > 0x222226UL);
	/* the accent under the lit button, white on it */
	tPress(b, 20, 10, Button1);
	CHECK_INT(tPixel(b, 30, 3), 0x3584e4UL);
	tRelease(b, 20, 10, Button1);

	/* colors of the application's own stay: WINGs' white and black, its tile, NeXT's edges and dark text */
	{
		WMLabel *l = WMCreateLabel(win);
		WMColor *white = WMWhiteColor(tScreen), *black = WMBlackColor(tScreen);
		WMFont *big = WMBoldSystemFontOfSize(tScreen, 40);

		CHECK_INT(WMRedComponentOfColor(white) >> 8, 0xff);
		CHECK_INT(WMRedComponentOfColor(black) >> 8, 0);
		WMMoveWidget(l, 110, 0);
		WMResizeWidget(l, 80, 60);
		WMSetLabelFont(l, big);
		WMSetLabelRelief(l, WRSunken);
		WMSetLabelText(l, "\xe2\x96\x88");	/* a full block */
		WMSetLabelTextAlignment(l, WACenter);
		WMSetWidgetBackgroundColor(l, white);
		WMMapWidget(l);
		WMRealizeWidget(l);
		CHECK_INT(tPixel(l, 40, 30), 0x000000UL);	/* the text reads on white */

		CHECK_INT(tPixel(l, 70, 3), WHITE);
		CHECK_INT(tPixel(l, 79, 30), WHITE);	/* NeXT's light edge, not the theme's */
		WMDestroyWidget(l);
		WMReleaseFont(big);
		WMReleaseColor(white);
		WMReleaseColor(black);
	}
	/* the colors of the Qt theme (a KDE scheme here), the shapes of WINGs */
	{
		char *kde = wstrprintf("%s/kdeglobals", getenv("WINGS_TEST_CONFIG"));
		FILE *f = fopen(kde, "w");

		if (f) {
			fputs("[Colors:Window]\nBackgroundNormal=49,54,59\nForegroundNormal=252,252,252\n"
			      "[Colors:View]\nBackgroundNormal=35,38,41\n", f);
			fclose(f);
		}
		unsetenv("QT_QPA_PLATFORMTHEME");
		unsetenv("QT_STYLE_OVERRIDE");
		writeGlobal("{ WidgetColors = qt; }");
		WMReloadWidgetPalette(tScreen);
		CHECK_INT(tPixel(t, 50, 3), 0x232629UL);
		{
			WMColor *face = WMGrayColor(tScreen);

			CHECK_INT(WMRedComponentOfColor(face) >> 8, 0x31);
			CHECK_INT(WMBlueComponentOfColor(face) >> 8, 0x3b);
			WMReleaseColor(face);
		}
		CHECK(tPixel(b, 0, 0) != WHITE);
		unlink(kde);
		wfree(kde);
	}

	/* the theme gone: NeXT's gray again */
	path = wdefaultspathfordomain("WMGLOBAL");
	unlink(path);
	wfree(path);
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(tPixel(b, 30, 12), GRAY);
	CHECK_INT(tPixel(t, 50, 3), WHITE);
	CHECK_INT(tPixel(b, 0, 0), WHITE);
	WMDestroyWidget(win);
}

/* a fractional scale (wp_fractional_scale_v1): the surface's pixels at the device size, rounded,
 * what is in it where its units fall */
static void testFractionalScale(void)
{
	WMWindow *w = WMCreateWindow(tScreen, "scaled");
	WMFrame *f;
	WMColor *red = WMCreateRGBColor(tScreen, 0xffff, 0, 0, True);
	WMSurface *s;
	RImage *img;

	WMResizeWidget(w, 101, 51);
	f = WMCreateFrame(w);
	WMSetFrameRelief(f, WRFlat);
	WMMoveWidget(f, 10, 10);
	WMResizeWidget(f, 20, 20);
	WMSetWidgetBackgroundColor(f, red);
	WMReleaseColor(red);
	WMRealizeWidget(w);
	WMMapSubwidgets(w);
	WMMapWidget(w);
	WMHeadlessSetScale(WMScreenBackend(tScreen), 1.5);
	s = W_ViewSurface(WMWidgetView(w));
	CHECK_INT(s->pixelWidth, 152);	/* 151.5 */
	CHECK_INT(s->pixelHeight, 77);	/* 76.5 */
	img = WMSnapshotWindow(w);
	CHECK(img != NULL);
	if (img) {
		int bpp = img->format == RRGBAFormat ? 4 : 3;

		CHECK_INT(img->width, 152);
		/* the frame from unit 10 to 30: device pixels 15 to 45 */
		CHECK_INT(img->data[(16 * img->width + 16) * bpp], 0xff);
		CHECK_INT(img->data[(44 * img->width + 44) * bpp], 0xff);
		CHECK(img->data[(13 * img->width + 13) * bpp + 1] != 0);	/* the window's face, not red */
		CHECK(img->data[(46 * img->width + 46) * bpp + 1] != 0);
		RReleaseImage(img);
	}
	WMHeadlessSetScale(WMScreenBackend(tScreen), 1.0);
	WMDestroyWidget(w);
}

/* a picture at the device's resolution lands one to one, at any scale */
static void testDeviceARGB(void)
{
	uint32_t dst[8 * 8], src[4 * 4];
	WMPainter *p;
	int i;

	for (i = 0; i < 16; i++)
		src[i] = 0xff000000u | (uint32_t)i;
	memset(dst, 0, sizeof(dst));
	/* 4 x 4 view units at scale 2: 8 x 8 device pixels */
	p = WMCreateImagePainter(tScreen, dst, 4, 4, 8, 2.0);
	CHECK(WMPainterDeviceScale(p) == 2.0);
	WMPaintDeviceARGB(p, src, 4, 4, 4, 1, 1);	/* at unit (1, 1): device (2, 2) */
	CHECK_INT(dst[2 * 8 + 2], 0xff000000u);
	CHECK_INT(dst[2 * 8 + 5], 0xff000003u);
	CHECK_INT(dst[5 * 8 + 5], 0xff00000fu);
	CHECK_INT(dst[1 * 8 + 1], 0);	/* outside: untouched */
	CHECK_INT(dst[6 * 8 + 6], 0);	/* not stretched to 8 x 8 */
	WMDestroyPainter(p);
}

/* lines of every slope end, at both ends, where they were asked to */
static void testLines(void)
{
	static const int lines[][4] = { { 19, 5, 25, 9 }, { 25, 9, 19, 5 }, { 0, 0, 31, 15 }, { 3, 14, 30, 1 },
					{ 10, 0, 12, 15 }, { 31, 2, 0, 3 } };
	uint32_t dst[32 * 16];
	WMColor *c = WMCreateRGBColor(tScreen, 0xffff, 0, 0, True);
	WMPainter *p;
	unsigned i;

	for (i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
		memset(dst, 0, sizeof(dst));
		p = WMCreateImagePainter(tScreen, dst, 32, 16, 32, 1.0);
		WMPaintLine(p, c, lines[i][0], lines[i][1], lines[i][2], lines[i][3]);
		WMDestroyPainter(p);
		CHECK(dst[lines[i][1] * 32 + lines[i][0]] != 0);
		CHECK(dst[lines[i][3] * 32 + lines[i][2]] != 0);
	}
	WMReleaseColor(c);
}

/* the commands of power off, reboot, suspend and hibernate, from what the system has */
static void touch(const char *root, const char *path, const char *text, int exec)
{
	char file[512], dir[512], *slash;
	FILE *f;

	snprintf(file, sizeof(file), "%s%s", root, path);
	snprintf(dir, sizeof(dir), "%s", file);
	for (slash = strchr(dir + strlen(root) + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
		*slash = 0;
		mkdir(dir, 0755);
		*slash = '/';
	}
	if (text == NULL) {
		mkdir(file, 0755);
		return;
	}
	if ((f = fopen(file, "w")) != NULL) {
		fputs(text, f);
		fclose(f);
	}
	if (exec)
		chmod(file, 0755);
}

static void testSessionPower(void)
{
	char root[] = "/tmp/wings-power-XXXXXX", cmd[600];

	if (mkdtemp(root) == NULL) {
		CHECK(0);
		return;
	}
	/* systemd, a kernel that suspends but no swap: no hibernation */
	touch(root, "/usr/bin/systemctl", "#!/bin/sh\n", 1);
	touch(root, "/run/systemd/system", NULL, 0);
	touch(root, "/sys/power/state", "freeze mem disk\n", 0);
	touch(root, "/proc/swaps", "Filename Type Size Used Priority\n", 0);
	W_SetSessionPowerRoot(root, "/usr/bin", "Linux");
	CHECK_STR(WMPowerActionCommand(WMPowerOff), "systemctl poweroff");
	CHECK_STR(WMPowerActionCommand(WMPowerSuspend), "systemctl suspend");
	CHECK(!WMPowerActionAvailable(WMPowerHibernate));
	/* with a swap it can */
	touch(root, "/proc/swaps", "Filename Type Size Used Priority\n/dev/sda2 partition 8G 0 -2\n", 0);
	W_SetSessionPowerRoot(root, "/usr/bin", "Linux");
	CHECK_STR(WMPowerActionCommand(WMPowerHibernate), "systemctl hibernate");

	/* OpenBSD: shutdown -p, zzz and ZZZ */
	touch(root, "/usr/sbin/zzz", "#!/bin/sh\n", 1);
	touch(root, "/usr/sbin/ZZZ", "#!/bin/sh\n", 1);
	W_SetSessionPowerRoot(root, "/usr/sbin", "OpenBSD");
	CHECK_STR(WMPowerActionCommand(WMPowerOff), "shutdown -p now");
	CHECK_STR(WMPowerActionCommand(WMPowerReboot), "shutdown -r now");
	CHECK_STR(WMPowerActionCommand(WMPowerSuspend), "zzz");
	CHECK_STR(WMPowerActionCommand(WMPowerHibernate), "ZZZ");
	/* FreeBSD without zzz: no suspend offered */
	W_SetSessionPowerRoot(root, "/usr/bin", "FreeBSD");
	CHECK_STR(WMPowerActionCommand(WMPowerOff), "shutdown -p now");
	CHECK(!WMPowerActionAvailable(WMPowerSuspend));
	CHECK(!WMPowerActionAvailable(WMPowerHibernate));

	W_SetSessionPowerRoot(NULL, NULL, NULL);
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	CHECK(system(cmd) == 0);
}

/*
 * Dead keys as the system's Compose file: on the international and
 * Brazilian layouts " and ' are dead keys, so the space bar after them
 * types the sign itself (" '), not the accent alone (¨ ´), which is the
 * dead key twice; a letter they do not compose with comes after the sign
 * ("T gives "T, the prefix), and a vowel takes the accent.
 */
static void testDeadKeys(void)
{
	W_XkbComposeState st;

	memset(&st, 0, sizeof(st));
	CHECK_INT(W_XkbCompose(&st, 0xfe57), 0);	/* dead_diaeresis: waits */
	CHECK_INT(W_XkbCompose(&st, ' '), '"');
	CHECK_INT(st.prefix, 0);
	CHECK_INT(W_XkbCompose(&st, 0xfe51), 0);	/* dead_acute */
	CHECK_INT(W_XkbCompose(&st, ' '), '\'');
	CHECK_INT(W_XkbCompose(&st, 0xfe51), 0);
	CHECK_INT(W_XkbCompose(&st, 0xfe51), 0xb4);	/* twice: ´ */
	CHECK_INT(W_XkbCompose(&st, 0xfe57), 0);
	CHECK_INT(W_XkbCompose(&st, 0xfe57), 0xa8);	/* twice: ¨ */
	CHECK_INT(W_XkbCompose(&st, 0xfe51), 0);
	CHECK_INT(W_XkbCompose(&st, 'e'), 0xe9);	/* é */
	CHECK_INT(st.prefix, 0);
	CHECK_INT(W_XkbCompose(&st, 0xfe57), 0);
	CHECK_INT(W_XkbCompose(&st, 'T'), 'T');	/* "T: the quote first */
	CHECK_INT(st.prefix, '"');
	CHECK_INT(W_XkbCompose(&st, 'x'), 'x');	/* and only once */
	CHECK_INT(st.prefix, 0);
	CHECK_INT(W_XkbCompose(&st, 0xfe53), 0);	/* dead_tilde */
	CHECK_INT(W_XkbCompose(&st, ' '), '~');
	CHECK_INT(W_XkbCompose(&st, 0xfe52), 0);	/* dead_circumflex */
	CHECK_INT(W_XkbCompose(&st, 'o'), 0xf4);	/* ô */
}

/* --- what is left for later about a widget dies with it ---------------------- */

static int lateCalls;
static WMLabel *victim;

static void lateCall(void *data)
{
	(void)data;
	lateCalls++;
}

static void lateObserver(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	lateCalls++;
}

/* the first of two timers due together destroys the widget the second one is about */
static void destroyVictim(void *data)
{
	(void)data;
	WMDestroyWidget(victim);
	victim = NULL;
}

/* an idle handler that destroys the widget the next one, in the same batch, is about */
static void destroyVictimIdle(void *data)
{
	destroyVictim(data);
}

static WMHandlerID secondTimer;

static void deleteSecond(void *data)
{
	(void)data;
	WMDeleteTimerHandler(secondTimer);
}

static void testWidgetLeftovers(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMLabel *l = WMCreateLabel(win);
	int i;

	/* timers, idle work, observers and observations of a widget destroyed: never called */
	lateCalls = 0;
	WMAddTimerHandler(1, lateCall, l);
	WMAddIdleHandler(lateCall, l);
	WMAddNotificationObserver(lateObserver, l, "TestLeftover", NULL);
	WMAddNotificationObserver(lateObserver, NULL, "TestLeftover", l);
	WMDestroyWidget(l);
	WMPostNotificationName("TestLeftover", l, NULL);
	for (i = 0; i < 5; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(lateCalls, 0);

	/* two timers due at once: the second, about the widget the first destroys, does not run */
	victim = WMCreateLabel(win);
	WMAddTimerHandler(0, destroyVictim, NULL);
	WMAddTimerHandler(0, lateCall, victim);
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 5);
	CHECK(victim == NULL);
	CHECK_INT(lateCalls, 0);

	/* the same for two idle handlers of one batch */
	victim = WMCreateLabel(win);
	WMAddIdleHandler(destroyVictimIdle, NULL);
	WMAddIdleHandler(lateCall, victim);
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 5);
	CHECK(victim == NULL);
	CHECK_INT(lateCalls, 0);

	/* a timer deleted by the one before it in the same round: not run */
	secondTimer = NULL;
	WMAddTimerHandler(0, deleteSecond, NULL);
	secondTimer = WMAddTimerHandler(0, lateCall, NULL);
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(lateCalls, 0);
	WMDestroyWidget(win);
}

int main(void)
{
	{
		/* a configuration of its own, empty: testPalette writes a WMGLOBAL there */
		static char dir[] = "/tmp/wings-test-XXXXXX";

		setenv("WINGS_TEST_CONFIG", mkdtemp(dir) ? dir : "/nonexistent", 1);
	}
	tOpenScreen();
	RUN(testScreen);
	RUN(testFontCoverage);
	RUN(testConfigureHints);
	RUN(testDecoration);
	RUN(testWindowAndViews);
	RUN(testButtons);
	RUN(testFocusAndKeys);
	RUN(testModalAndTimers);
	RUN(testSelection);
	RUN(testDragAndDrop);
	RUN(testBalloon);
	RUN(testBalloonPlacement);
	RUN(testPalette);
	RUN(testDeviceARGB);
	RUN(testFractionalScale);
	RUN(testLines);
	RUN(testSessionPower);
	RUN(testDeadKeys);
	RUN(testWidgetLeftovers);
	tCloseScreen();
	{
		char *sub = wstrprintf("%s/waymaker", getenv("WINGS_TEST_CONFIG"));

		rmdir(sub);
		rmdir(getenv("WINGS_TEST_CONFIG"));
		wfree(sub);
	}
	return testsDone();
}
