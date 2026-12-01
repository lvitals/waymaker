/*
 * fontl.c -- font lister: the characters of the system font, 256 at a time
 *
 * Port of WINGs/Examples/fontl.c (Alfredo K. Kojima), with a 16x16 grid
 * labelled by hex digits, a large preview of the chosen character with its
 * code in decimal, hex, octal and UTF-8, and paging through Unicode. The
 * grid and the preview grow with the window.
 *
 *   fontl                  on Wayland
 *   fontl -snapshot FILE   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CELL 30			/* smallest size of a character button */
#define GRID_X 34		/* left of the grid: room for the row headers */
#define GRID_Y 56		/* top of the grid: page bar and column headers */
#define SIDE_X (GRID_X + 16 * CELL + 16)
#define SIDE_W 190
#define WIN_W (SIDE_X + SIDE_W + 12)
#define WIN_H (GRID_Y + 16 * CELL + 12)
#define LAST_PAGE 0x2ff		/* up to U+2FFFF */

static WMScreen *scr;
static WMWindow *win;
static WMButton *cells[256], *prevButton, *nextButton;
static WMLabel *rowHeads[16], *colHeads[16];
static WMFont *cellFont, *bigFont;
static WMLabel *pageLabel, *preview, *info;
static unsigned page = 0;	/* first code point of the page, divided by 256 */
static int current = 'A';	/* selected cell in the page */

static int printable(unsigned c)
{
	return c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0) && !(c >= 0xd800 && c < 0xe000);
}

static void showInfo(void)
{
	unsigned c = page * 256 + (unsigned)current;
	char glyph[8], buf[256], utf8[32];
	int n, i, len = 0;

	n = printable(c) ? wutf8_encode(c, glyph) : 0;
	glyph[n] = 0;
	WMSetLabelText(preview, glyph);
	for (i = 0; i < n; i++)
		len += snprintf(utf8 + len, sizeof(utf8) - (size_t)len, "%s%02X", i ? " " : "",
				(unsigned char)glyph[i]);
	if (n == 0)
		snprintf(utf8, sizeof(utf8), "(control)");
	snprintf(buf, sizeof(buf), "U+%04X\n\nDecimal  %u\nHex      0x%X\nOctal    0%o\nUTF-8    %s", c, c,
		 c, c, utf8);
	WMSetLabelText(info, buf);
}

static void showPage(void)
{
	char buf[64];
	int i;

	snprintf(buf, sizeof(buf), "U+%04X \xe2\x80\x93 U+%04X", page * 256, page * 256 + 255);
	WMSetLabelText(pageLabel, buf);
	for (i = 0; i < 16; i++) {
		snprintf(buf, sizeof(buf), "%X", page * 16 + (unsigned)i);
		WMSetLabelText(rowHeads[i], buf);
	}
	for (i = 0; i < 256; i++) {
		unsigned c = page * 256 + (unsigned)i;
		char s[8];
		int n = printable(c) ? wutf8_encode(c, s) : 0;

		s[n] = 0;
		WMSetButtonText(cells[i], s);
	}
	WMSetButtonSelected(cells[current], True);
	showInfo();
}

static void cellClick(WMWidget *self, void *data)
{
	(void)data;
	current = (int)(intptr_t)WMGetHangedData(self);
	showInfo();
}

static void pageClick(WMWidget *self, void *data)
{
	int delta = (int)(intptr_t)data;	/* -1: back, 1: forward */

	(void)self;
	if (delta < 0 && page > 0)
		page--;
	else if (delta > 0 && page < LAST_PAGE)
		page++;
	showPage();
}

static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

static WMLabel *header(WMWindow *win, WMFont *font, const char *text)
{
	WMLabel *l = WMCreateLabel(win);

	WMSetLabelFont(l, font);
	WMSetLabelTextAlignment(l, WACenter);
	WMSetLabelText(l, text);
	return l;
}

static void setFont(WMFont **font, WMFont *f)
{
	if (*font)
		WMReleaseFont(*font);
	*font = f;
}

/* the cells take the largest size that fits, the side panel the width left;
 * the characters grow with their cells */
static void layout(void)
{
	static int fontCell;
	WMSize size = WMGetViewSize(WMWidgetView(win));
	int w = (int)size.width, h = (int)size.height;
	int cell = WMIN((w - GRID_X - 16 - SIDE_W - 12) / 16, (h - GRID_Y - 12) / 16);
	int sideX, sideW, previewH, i;

	if (cell < CELL)
		cell = CELL;
	sideX = GRID_X + 16 * cell + 16;
	sideW = WMAX(SIDE_W, w - sideX - 12);
	previewH = WMAX(150, WMIN(sideW, 16 * cell - 130));
	if (cell != fontCell) {
		fontCell = cell;
		setFont(&cellFont, WMSystemFontOfSize(scr, 16 * cell / CELL));
		for (i = 0; i < 256; i++)
			WMSetButtonFont(cells[i], cellFont);
	}
	setFont(&bigFont, WMSystemFontOfSize(scr, previewH * 96 / 150));
	WMSetLabelFont(preview, bigFont);

	WMMoveWidget(prevButton, GRID_X, 8);
	WMMoveWidget(pageLabel, GRID_X + 36, 8);
	WMResizeWidget(pageLabel, (unsigned)(16 * cell - 72), 24);
	WMMoveWidget(nextButton, GRID_X + 16 * cell - 30, 8);
	for (i = 0; i < 16; i++) {
		WMMoveWidget(colHeads[i], GRID_X + i * cell, GRID_Y - 20);
		WMResizeWidget(colHeads[i], (unsigned)cell, 20);
		WMMoveWidget(rowHeads[i], 0, GRID_Y + i * cell);
		WMResizeWidget(rowHeads[i], GRID_X - 2, (unsigned)cell);
	}
	for (i = 0; i < 256; i++) {
		WMMoveWidget(cells[i], GRID_X + (i % 16) * cell, GRID_Y + (i / 16) * cell);
		WMResizeWidget(cells[i], (unsigned)cell, (unsigned)cell);
	}
	WMMoveWidget(preview, sideX, GRID_Y);
	WMResizeWidget(preview, (unsigned)sideW, (unsigned)previewH);
	WMMoveWidget(info, sideX, GRID_Y + previewH + 10);
	WMResizeWidget(info, (unsigned)sideW, 120);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	layout();
}

int main(int argc, char **argv)
{
	WMButton *b;
	WMFont *headFont, *monoFont;
	const char *snap = NULL;
	int i;

	WMInitializeApplication("FontView", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		exit(1);
	headFont = WMBoldSystemFontOfSize(scr, 11);
	monoFont = WMCreateFont(scr, "Mono:pixelsize=13");
	if (monoFont == NULL)
		monoFont = WMSystemFontOfSize(scr, 13);

	win = WMCreateWindow(scr, "main");
	WMResizeWidget(win, WIN_W, WIN_H);
	WMSetWindowMinSize(win, WIN_W, WIN_H);
	WMSetWindowTitle(win, "Font Chars");
	WMSetWindowCloseAction(win, quit, NULL);

	/* page bar: < U+0000 - U+00FF > */
	b = prevButton = WMCreateButton(win, WBTMomentaryPush);
	WMResizeWidget(b, 30, 24);
	WMSetButtonText(b, "\xe2\x97\x80");
	WMSetButtonAction(b, pageClick, (void *)(intptr_t)-1);
	pageLabel = WMCreateLabel(win);
	WMSetLabelTextAlignment(pageLabel, WACenter);
	WMSetLabelRelief(pageLabel, WRSunken);
	b = nextButton = WMCreateButton(win, WBTMomentaryPush);
	WMResizeWidget(b, 30, 24);
	WMSetButtonText(b, "\xe2\x96\xb6");
	WMSetButtonAction(b, pageClick, (void *)(intptr_t)1);

	/* column headers 0..F, row headers */
	for (i = 0; i < 16; i++) {
		char s[4];

		snprintf(s, sizeof(s), "%X", (unsigned)i);
		colHeads[i] = header(win, headFont, s);
		rowHeads[i] = header(win, headFont, "");
		WMSetLabelTextAlignment(rowHeads[i], WARight);
	}

	for (i = 0; i < 256; i++) {
		b = WMCreateCustomButton(win, WBBStateLightMask | WBBStatePushMask);
		WMSetButtonAction(b, cellClick, NULL);
		WMHangData(b, (void *)(intptr_t)i);
		if (i > 0)
			WMGroupButtons(cells[0], b);
		cells[i] = b;
	}

	/* the selected character, large, and its codes */
	preview = WMCreateLabel(win);
	WMSetLabelTextAlignment(preview, WACenter);
	WMSetLabelRelief(preview, WRSunken);
	{
		WMColor *white = WMWhiteColor(scr);

		WMSetWidgetBackgroundColor(preview, white);
		WMReleaseColor(white);
	}
	info = WMCreateLabel(win);
	WMSetLabelFont(info, monoFont);
	WMSetLabelWraps(info, True);

	layout();
	WMSetButtonFont(prevButton, cellFont);
	WMSetButtonFont(nextButton, cellFont);
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMAddNotificationObserver(resized, NULL, WMWindowZoomDidChangeNotification, win);

	showPage();
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snap);
			return 1;
		}
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
