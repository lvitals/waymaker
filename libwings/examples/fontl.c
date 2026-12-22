/*
 * fontl.c -- font lister: the characters of the system font, 256 at a time
 *
 * Inspired by Window Maker's (Alfredo K. Kojima). A 16x16 grid labelled by hex digits, a large preview of the chosen
 * character with its code in decimal, hex, octal and UTF-8, and paging
 * through Unicode. The window is made of boxes: the grid and the preview
 * share the room there is, and their characters grow with them.
 *
 *   fontl                        on Wayland
 *   fontl -snapshot FILE [WxH]   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdint.h>
#include <stdio.h>

#define LAST_PAGE 0x2ff		/* up to U+2FFFF */
#define PREVIEW_CELLS 7		/* the preview asks for the room of so many cells a side */

static WMScreen *scr;
static WMButton *cells[256];
static WMLabel *rowHeads[16];
static WMLabel *pageLabel, *preview;
static WMLabel *codeValue, *decimalValue, *hexValue, *octalValue, *utf8Value;
static int textSize, cellSize;	/* the system font in pixels, and the smallest cell for it */
static unsigned page = 0;	/* first code point of the page, divided by 256 */
static int current = 'A';	/* selected cell in the page */

static int printable(unsigned c)
{
	return c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0) && !(c >= 0xd800 && c < 0xe000);
}

/* the character in UTF-8, empty for a control; its length */
static int encode(unsigned c, char glyph[8])
{
	int n = printable(c) ? wutf8_encode(c, glyph) : 0;

	glyph[n] = 0;
	return n;
}

static void setValue(WMLabel *label, const char *format, unsigned value)
{
	char buf[32];

	snprintf(buf, sizeof(buf), format, value);
	WMSetLabelText(label, buf);
}

static void showInfo(void)
{
	unsigned c = page * 256 + (unsigned)current;
	char glyph[8], utf8[32] = "(control)";
	int n = encode(c, glyph), i, len = 0;

	WMSetLabelText(preview, glyph);
	for (i = 0; i < n; i++)
		len += snprintf(utf8 + len, sizeof(utf8) - (size_t)len, "%s%02X", i ? " " : "",
				(unsigned char)glyph[i]);
	setValue(codeValue, "U+%04X", c);
	setValue(decimalValue, "%u", c);
	setValue(hexValue, "0x%X", c);
	setValue(octalValue, "0%o", c);
	WMSetLabelText(utf8Value, utf8);
}

static void showPage(void)
{
	char buf[64];
	int i;

	snprintf(buf, sizeof(buf), "U+%04X \xe2\x80\x93 U+%04X", page * 256, page * 256 + 255);
	WMSetLabelText(pageLabel, buf);
	for (i = 0; i < 16; i++)
		setValue(rowHeads[i], "%X", page * 16 + (unsigned)i);
	for (i = 0; i < 256; i++) {
		encode(page * 256 + (unsigned)i, buf);
		WMSetButtonText(cells[i], buf);
	}
	showInfo();
}

static void cellClick(WMWidget *self, void *data)
{
	(void)self;
	current = (int)(intptr_t)data;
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
	else
		return;
	showPage();
}

/* the cells are all alike: the first one tells the size of their characters */
static void cellResized(WMWidget *self, void *data)
{
	static int shown;
	int side = (int)WMIN(WMWidgetWidth(self), WMWidgetHeight(self));
	int size = WMAX(textSize, textSize * side / cellSize), i;
	WMFont *font;

	(void)data;
	if (size == shown)
		return;
	shown = size;
	font = WMSystemFontOfSize(scr, size);
	for (i = 0; i < 256; i++)
		WMSetButtonFont(cells[i], font);
	WMReleaseFont(font);
}

static void previewResized(WMWidget *self, void *data)
{
	int side = (int)WMIN(WMWidgetWidth(self), WMWidgetHeight(self));
	WMFont *font = WMSystemFontOfSize(scr, WMAX(textSize, side * 5 / 8));

	(void)data;
	WMSetLabelFont(preview, font);
	WMReleaseFont(font);
}

/* < U+0000 - U+00FF > */
static void pageBar(WMBox *column)
{
	WMBox *row = WMAddBoxRow(column, False);

	WMAddBoxWidget(row, WMCreateButtonWithText(row, WBTMomentaryPush, "\xe2\x97\x80", pageClick,
						   (void *)(intptr_t)-1), False, True);
	pageLabel = WMCreateLabel(row);
	WMSetLabelTextAlignment(pageLabel, WACenter);
	WMSetLabelRelief(pageLabel, WRSunken);
	WMAddBoxWidget(row, pageLabel, True, True);
	WMAddBoxWidget(row, WMCreateButtonWithText(row, WBTMomentaryPush, "\xe2\x96\xb6", pageClick,
						   (void *)(intptr_t)1), False, True);
}

static WMLabel *header(WMBox *grid, WMFont *font, WMAlignment alignment, int column, int row)
{
	WMLabel *l = WMCreateLabel(grid);

	WMSetLabelFont(l, font);
	WMSetLabelTextAlignment(l, alignment);
	WMSetLayoutCell(l, column, row, 1, 1);
	WMSetLayoutAlign(l, WMLayoutAlignFill, WMLayoutAlignFill);
	WMAddBoxChild(grid, l);
	return l;
}

/* the characters, under the column headers 0..F and beside the row headers */
static void characterGrid(WMBox *column)
{
	WMBox *grid = WMCreateGridBox(column, 17);
	WMFont *font = WMBoldSystemFontOfSize(scr, textSize - 1);
	int i;

	WMSetBoxSpacing(grid, 0);
	for (i = 0; i < 16; i++) {
		setValue(header(grid, font, WACenter, i + 1, 0), "%X", (unsigned)i);
		rowHeads[i] = header(grid, font, WARight, 0, i + 1);
		/* as wide on every page: up to four digits */
		WMSetLayoutSize(rowHeads[i], WMLettersWidth(font, 5), WMLayoutNatural);
	}
	WMReleaseFont(font);

	for (i = 0; i < 256; i++) {
		WMButton *b = WMCreateCustomButton(grid, WBBStateLightMask | WBBStatePushMask);

		WMSetButtonAction(b, cellClick, (void *)(intptr_t)i);
		if (i > 0)
			WMGroupButtons(cells[0], b);
		/* a given size: the cells stay alike whatever characters they show */
		WMSetLayoutSize(b, cellSize, cellSize);
		WMSetLayoutCell(b, i % 16 + 1, i / 16 + 1, 1, 1);
		WMSetLayoutExpand(b, True, True);
		WMSetLayoutAlign(b, WMLayoutAlignFill, WMLayoutAlignFill);
		WMAddBoxChild(grid, b);
		cells[i] = b;
	}
	WMSetButtonSelected(cells[current], True);
	WMSetWidgetResizeAction(cells[0], cellResized, NULL);
	WMAddBoxWidget(column, grid, True, True);
}

static WMLabel *infoRow(WMBox *column, const char *name, WMFont *font)
{
	WMLabel *value = WMCreateLabel(column);

	WMSetLabelFont(value, font);
	/* the longest value, four bytes of UTF-8: the column keeps its width */
	WMSetLayoutSize(value, WMLettersWidth(font, 12), WMLayoutNatural);
	WMAddFormRow(column, name, (WMWidget *)value, True);
	return value;
}

/* the selected character, large, and its codes */
static void characterInfo(WMBox *column)
{
	WMFont *mono = WMMonospaceFontOfSize(scr, textSize);
	WMColor *white = WMWhiteColor(scr);

	preview = WMCreateLabel(column);
	WMSetLabelTextAlignment(preview, WACenter);
	WMSetLabelRelief(preview, WRSunken);
	WMSetWidgetBackgroundColor(preview, white);
	WMReleaseColor(white);
	WMAddBoxWidget(column, preview, True, True);
	WMSetWidgetPreferredSize(preview, (unsigned)(PREVIEW_CELLS * cellSize), (unsigned)(PREVIEW_CELLS * cellSize));
	WMSetWidgetResizeAction(preview, previewResized, NULL);

	codeValue = infoRow(column, "Unicode", mono);
	decimalValue = infoRow(column, "Decimal", mono);
	hexValue = infoRow(column, "Hex", mono);
	octalValue = infoRow(column, "Octal", mono);
	utf8Value = infoRow(column, "UTF-8", mono);
	WMReleaseFont(mono);
}

int main(int argc, char **argv)
{
	WMWindow *win;
	WMBox *row, *column;
	WMFont *font;

	WMInitializeApplication("FontView", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	font = WMDefaultSystemFont(scr);
	textSize = WMFontPixelSize(font);
	cellSize = (int)WMFontHeight(font) + WMControlPadding;
	WMReleaseFont(font);

	win = WMCreateWindow(scr, "main");
	WMSetWindowTitle(win, "Font Chars");
	WMSetWindowCloseAction(win, WMQuitAction, NULL);

	row = WMAddBoxRow(WMCreateWindowBox(win), True);
	WMSetBoxSpacing(row, WMLargeSpacing);
	column = WMAddBoxColumn(row, True);
	pageBar(column);
	characterGrid(column);
	characterInfo(WMAddBoxColumn(row, True));

	showPage();
	return WMRunWindow(win);
}
