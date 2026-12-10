/*
 * test_doctext.c -- Sextant's text and link devices (Sextant/SXText.h) with a font of libwings
 *
 * Words are drawn through the text device as a page would draw them, one
 * glyph a character, with the test font (testfont.h): every glyph is its
 * "A", 0.6 em wide, and stands for the character given. The text that
 * comes out, its boxes, search, selection and copy are checked against
 * what the positions make them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "docfontP.h"

#include <Sextant/SXText.h>
#include "testfont.h"

#include <WINGs/WUtil.h>

#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SIZE 10.0			/* points */
#define ADVANCE (TEST_FONT_A_ADVANCE * SIZE)
#define LEFT 72.0
#define TOP 100.0
#define LEADING 12.0			/* 1.2 of the size: the next line of a paragraph */
#define WORD_GAP 3.0			/* 0.3 em: a space */
#define KERN_GAP 0.5			/* 0.05 em: letters closer or farther, no space */

static W_DocFont *font;

/* each character of text a glyph at (x, y) on the baseline, along the page's x; where the last ends */
static double drawWord(SXDevice *d, const char *text, double x, double y, double gap)
{
	size_t at = 0, length = strlen(text);

	while (at < length) {
		int bytes = wutf8_next(text + at, length - at);
		char one[8];
		SXMatrix glyphToPage = { SIZE, 0, 0, -SIZE, x, y };

		memcpy(one, text + at, (size_t)bytes);
		one[bytes] = 0;
		SXFillGlyph(d, W_DocFontHandle(font), TEST_FONT_A, glyphToPage, NULL, one);
		x += ADVANCE + gap;
		at += (size_t)bytes;
	}
	return x - gap;
}

/* the page of the tests: two lines of a paragraph, then another paragraph */
static SXText *samplePage(void)
{
	SXDevice *d = SXNewTextDevice();
	double x;

	x = drawWord(d, "Hello", LEFT, TOP, 0);
	drawWord(d, "world", x + WORD_GAP, TOP, 0);
	drawWord(d, "again", LEFT, TOP + LEADING, 0);
	drawWord(d, "Far", LEFT, TOP + 10 * LEADING, 0);
	return SXFinishTextDevice(d);
}

static void testReadingOrder(void)
{
	SXText *t = samplePage();
	SXBox box;

	CHECK(t != NULL);
	if (t == NULL)
		return;
	CHECK_STR(SXTextString(t), "Hello world\nagain\n\nFar\n");
	CHECK_INT(SXTextLength(t), 23);
	/* the H: its advance wide, from the descent to the ascent (0.8 and 0.2 em: the font gives none) */
	box = SXTextCharBox(t, 0);
	CHECK(box.x0 == LEFT && box.x1 == LEFT + ADVANCE);
	CHECK(fabs(box.y0 - (TOP - 0.8 * SIZE)) < 1e-9 && fabs(box.y1 - (TOP + 0.2 * SIZE)) < 1e-9);
	/* the space put in covers the gap */
	box = SXTextCharBox(t, 5);
	CHECK(fabs(box.x0 - (LEFT + 5 * ADVANCE)) < 1e-9 && fabs(box.x1 - (LEFT + 5 * ADVANCE + WORD_GAP)) < 1e-9);
	CHECK_INT((int)SXTextCharOffset(t, 6), 6);
	SXFreeText(t);
}

static void testSpacing(void)
{
	SXDevice *d = SXNewTextDevice();
	SXText *t;
	double x;

	/* kerned letters stay one word; a space glyph of its own is not doubled */
	x = drawWord(d, "kern", LEFT, TOP, KERN_GAP);
	x = drawWord(d, " ", x + WORD_GAP, TOP, 0);
	x = drawWord(d, "ed", x + WORD_GAP, TOP, 0);
	/* a far column on the same baseline is another line */
	drawWord(d, "column", x + 20 * SIZE, TOP, 0);
	/* a superscript, a little above the baseline, stays on the line */
	drawWord(d, "2", x + 20 * SIZE + 6 * ADVANCE, TOP - 0.3 * SIZE, 0);
	t = SXFinishTextDevice(d);
	CHECK_STR(t ? SXTextString(t) : "", "kern ed\n\ncolumn2\n");
	SXFreeText(t);

	/* a glyph that stands for two characters (a ligature): its box split between them */
	d = SXNewTextDevice();
	SXFillGlyph(d, W_DocFontHandle(font), TEST_FONT_A, (SXMatrix){ SIZE, 0, 0, -SIZE, LEFT, TOP }, NULL, "fi");
	t = SXFinishTextDevice(d);
	CHECK_STR(t ? SXTextString(t) : "", "fi\n");
	if (t) {
		CHECK(fabs(SXTextCharBox(t, 0).x1 - (LEFT + ADVANCE / 2)) < 1e-9);
		CHECK(fabs(SXTextCharBox(t, 1).x0 - (LEFT + ADVANCE / 2)) < 1e-9);
	}
	SXFreeText(t);

	/* text turned a quarter: reading down the page, still one line */
	d = SXNewTextDevice();
	for (int i = 0; i < 4; i++)
		SXFillGlyph(d, W_DocFontHandle(font), TEST_FONT_A, (SXMatrix){ 0, SIZE, SIZE, 0, LEFT, TOP + i * ADVANCE }, NULL,
			       (const char[]){ "down"[i], 0 });
	t = SXFinishTextDevice(d);
	CHECK_STR(t ? SXTextString(t) : "", "down\n");
	SXFreeText(t);

	/* nothing drawn: no text */
	d = SXNewTextDevice();
	t = SXFinishTextDevice(d);
	CHECK(t != NULL);
	CHECK_STR(t ? SXTextString(t) : "?", "");
	SXFreeText(t);
}

static void testSearch(void)
{
	SXText *t = samplePage();
	int length;

	if (t == NULL) {
		CHECK(0);
		return;
	}
	CHECK_INT(SXFindText(t, "world", 0, 0, &length), 6);
	CHECK_INT(length, 5);
	CHECK_INT(SXFindText(t, "WORLD", 0, 0, &length), -1);
	CHECK_INT(SXFindText(t, "WORLD", 0, SXFindIgnoreCase, &length), 6);
	/* a phrase broken across lines */
	CHECK_INT(SXFindText(t, "world again", 0, 0, &length), 6);
	CHECK_INT(length, 11);
	/* whole words */
	CHECK_INT(SXFindText(t, "worl", 0, 0, &length), 6);
	CHECK_INT(SXFindText(t, "worl", 0, SXFindWholeWords, &length), -1);
	/* from a place, forwards and backwards */
	CHECK_INT(SXFindText(t, "a", 0, 0, &length), 12);
	CHECK_INT(SXFindText(t, "a", 13, 0, &length), 14);
	CHECK_INT(SXFindText(t, "a", 14, SXFindBackwards, &length), 12);
	CHECK_INT(SXFindText(t, "a", SXTextLength(t), SXFindBackwards, &length), 20);
	CHECK_INT(SXFindText(t, "", 0, 0, &length), -1);
	CHECK_INT(SXFindText(t, "missing", 0, 0, &length), -1);
	SXFreeText(t);
}

static void testSelection(void)
{
	SXText *t = samplePage();
	SXBox boxes[4];
	int first, count;
	char *copy;

	if (t == NULL) {
		CHECK(0);
		return;
	}
	/* in the e of Hello, the g of again */
	CHECK_INT(SXTextCharAt(t, LEFT + 1.5 * ADVANCE, TOP - 2), 1);
	CHECK_INT(SXTextCharAt(t, LEFT + 1.5 * ADVANCE, TOP + LEADING - 2), 13);
	/* past the end of a line: its last character */
	CHECK_INT(SXTextCharAt(t, LEFT + 40 * ADVANCE, TOP + LEADING - 2), 16);
	SXTextSelect(t, LEFT + 1.5 * ADVANCE, TOP + LEADING - 2, LEFT + 1.5 * ADVANCE, TOP - 2, &first, &count);
	CHECK_INT(first, 1);
	CHECK_INT(count, 13);
	copy = SXCopyText(t, first, count);
	CHECK_STR(copy, "ello world\nag");
	wfree(copy);
	/* the selection's rectangles: one a line */
	CHECK_INT(SXTextRangeBoxes(t, first, count, boxes, 4), 2);
	CHECK(boxes[0].x0 == LEFT + ADVANCE && fabs(boxes[0].x1 - (LEFT + 10 * ADVANCE + WORD_GAP)) < 1e-9);
	CHECK(boxes[1].x0 == LEFT && boxes[1].x1 == LEFT + 2 * ADVANCE);
	CHECK_INT(SXTextRangeBoxes(t, first, count, boxes, 1), 2);	/* how many there are, though only one fits */
	CHECK(SXCopyText(t, 20, 10) == NULL);
	SXFreeText(t);
}

static void testLinks(void)
{
	SXDevice *d = SXNewLinkDevice();
	SXLinks *links;
	char uri[] = "https://example.org/";
	SXLink web = { 10, 10, 110, 30, uri, 0, 0, 0 };
	SXLink page = { 50, 20, 150, 40, NULL, 3, -1, -1 };

	SXAddLink(d, &web);
	SXAddLink(d, &page);
	uri[0] = 'X';		/* the device keeps its own copy */
	links = SXFinishLinkDevice(d);
	CHECK(links != NULL);
	if (links == NULL)
		return;
	CHECK_INT(SXLinkCount(links), 2);
	CHECK_STR(SXLinkAt(links, 0)->uri, "https://example.org/");
	CHECK(SXLinkAtPoint(links, 20, 15) == SXLinkAt(links, 0));
	CHECK(SXLinkAtPoint(links, 60, 25) == SXLinkAt(links, 1));	/* the last drawn on top */
	CHECK(SXLinkAtPoint(links, 200, 200) == NULL);
	CHECK(SXLinkAt(links, 2) == NULL);
	SXFreeLinks(links);
}

int main(void)
{
	unsigned char data[4096];
	size_t size = buildFont(data);

	setlocale(LC_CTYPE, "C.UTF-8");
	font = W_DocOpenFont(data, size, 0);
	if (font == NULL) {
		printf("the test font did not open\n");
		return 1;
	}
	RUN(testReadingOrder);
	RUN(testSpacing);
	RUN(testSearch);
	RUN(testSelection);
	RUN(testLinks);
	W_DocCloseFont(font);
	return testsDone();
}
