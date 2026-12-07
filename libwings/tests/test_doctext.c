/*
 * test_doctext.c -- the text and box devices (doctext.c, doclinks.c)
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
#include "documentP.h"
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
static double drawWord(W_DocDevice *d, const char *text, double x, double y, double gap)
{
	size_t at = 0, length = strlen(text);

	while (at < length) {
		int bytes = wutf8_next(text + at, length - at);
		char one[8];
		W_Matrix glyphToPage = { SIZE, 0, 0, -SIZE, x, y };

		memcpy(one, text + at, (size_t)bytes);
		one[bytes] = 0;
		W_DocFillGlyph(d, font, TEST_FONT_A, glyphToPage, NULL, one);
		x += ADVANCE + gap;
		at += (size_t)bytes;
	}
	return x - gap;
}

/* the page of the tests: two lines of a paragraph, then another paragraph */
static WMDocumentText *samplePage(void)
{
	W_DocDevice *d = W_NewTextDevice();
	double x;
	WMDocumentStatus status;

	x = drawWord(d, "Hello", LEFT, TOP, 0);
	drawWord(d, "world", x + WORD_GAP, TOP, 0);
	drawWord(d, "again", LEFT, TOP + LEADING, 0);
	drawWord(d, "Far", LEFT, TOP + 10 * LEADING, 0);
	return W_FinishTextDevice(d, &status);
}

static void testReadingOrder(void)
{
	WMDocumentText *t = samplePage();
	WMDocumentRect box;

	CHECK(t != NULL);
	if (t == NULL)
		return;
	CHECK_STR(WMDocumentTextString(t), "Hello world\nagain\n\nFar\n");
	CHECK_INT(WMDocumentTextLength(t), 23);
	/* the H: its advance wide, from the descent to the ascent (0.8 and 0.2 em: the font gives none) */
	box = WMDocumentTextCharBox(t, 0);
	CHECK(box.x0 == LEFT && box.x1 == LEFT + ADVANCE);
	CHECK(fabs(box.y0 - (TOP - 0.8 * SIZE)) < 1e-9 && fabs(box.y1 - (TOP + 0.2 * SIZE)) < 1e-9);
	/* the space put in covers the gap */
	box = WMDocumentTextCharBox(t, 5);
	CHECK(fabs(box.x0 - (LEFT + 5 * ADVANCE)) < 1e-9 && fabs(box.x1 - (LEFT + 5 * ADVANCE + WORD_GAP)) < 1e-9);
	CHECK_INT((int)WMDocumentTextCharOffset(t, 6), 6);
	WMFreeDocumentText(t);
}

static void testSpacing(void)
{
	W_DocDevice *d = W_NewTextDevice();
	WMDocumentText *t;
	double x;
	WMDocumentStatus status;

	/* kerned letters stay one word; a space glyph of its own is not doubled */
	x = drawWord(d, "kern", LEFT, TOP, KERN_GAP);
	x = drawWord(d, " ", x + WORD_GAP, TOP, 0);
	x = drawWord(d, "ed", x + WORD_GAP, TOP, 0);
	/* a far column on the same baseline is another line */
	drawWord(d, "column", x + 20 * SIZE, TOP, 0);
	/* a superscript, a little above the baseline, stays on the line */
	drawWord(d, "2", x + 20 * SIZE + 6 * ADVANCE, TOP - 0.3 * SIZE, 0);
	t = W_FinishTextDevice(d, &status);
	CHECK_STR(t ? WMDocumentTextString(t) : "", "kern ed\n\ncolumn2\n");
	WMFreeDocumentText(t);

	/* a glyph that stands for two characters (a ligature): its box split between them */
	d = W_NewTextDevice();
	W_DocFillGlyph(d, font, TEST_FONT_A, (W_Matrix){ SIZE, 0, 0, -SIZE, LEFT, TOP }, NULL, "fi");
	t = W_FinishTextDevice(d, &status);
	CHECK_STR(t ? WMDocumentTextString(t) : "", "fi\n");
	if (t) {
		CHECK(fabs(WMDocumentTextCharBox(t, 0).x1 - (LEFT + ADVANCE / 2)) < 1e-9);
		CHECK(fabs(WMDocumentTextCharBox(t, 1).x0 - (LEFT + ADVANCE / 2)) < 1e-9);
	}
	WMFreeDocumentText(t);

	/* text turned a quarter: reading down the page, still one line */
	d = W_NewTextDevice();
	for (int i = 0; i < 4; i++)
		W_DocFillGlyph(d, font, TEST_FONT_A, (W_Matrix){ 0, SIZE, SIZE, 0, LEFT, TOP + i * ADVANCE }, NULL,
			       (const char[]){ "down"[i], 0 });
	t = W_FinishTextDevice(d, &status);
	CHECK_STR(t ? WMDocumentTextString(t) : "", "down\n");
	WMFreeDocumentText(t);

	/* nothing drawn: no text */
	d = W_NewTextDevice();
	t = W_FinishTextDevice(d, &status);
	CHECK(t != NULL && status == WMDocumentOK);
	CHECK_STR(t ? WMDocumentTextString(t) : "?", "");
	WMFreeDocumentText(t);
}

static void testSearch(void)
{
	WMDocumentText *t = samplePage();
	int length;

	if (t == NULL) {
		CHECK(0);
		return;
	}
	CHECK_INT(WMFindDocumentText(t, "world", 0, 0, &length), 6);
	CHECK_INT(length, 5);
	CHECK_INT(WMFindDocumentText(t, "WORLD", 0, 0, &length), -1);
	CHECK_INT(WMFindDocumentText(t, "WORLD", 0, WMDocumentFindIgnoreCase, &length), 6);
	/* a phrase broken across lines */
	CHECK_INT(WMFindDocumentText(t, "world again", 0, 0, &length), 6);
	CHECK_INT(length, 11);
	/* whole words */
	CHECK_INT(WMFindDocumentText(t, "worl", 0, 0, &length), 6);
	CHECK_INT(WMFindDocumentText(t, "worl", 0, WMDocumentFindWholeWords, &length), -1);
	/* from a place, forwards and backwards */
	CHECK_INT(WMFindDocumentText(t, "a", 0, 0, &length), 12);
	CHECK_INT(WMFindDocumentText(t, "a", 13, 0, &length), 14);
	CHECK_INT(WMFindDocumentText(t, "a", 14, WMDocumentFindBackwards, &length), 12);
	CHECK_INT(WMFindDocumentText(t, "a", WMDocumentTextLength(t), WMDocumentFindBackwards, &length), 20);
	CHECK_INT(WMFindDocumentText(t, "", 0, 0, &length), -1);
	CHECK_INT(WMFindDocumentText(t, "missing", 0, 0, &length), -1);
	WMFreeDocumentText(t);
}

static void testSelection(void)
{
	WMDocumentText *t = samplePage();
	WMDocumentRect boxes[4];
	int first, count;
	char *copy;

	if (t == NULL) {
		CHECK(0);
		return;
	}
	/* in the e of Hello, the g of again */
	CHECK_INT(WMDocumentTextCharAt(t, LEFT + 1.5 * ADVANCE, TOP - 2), 1);
	CHECK_INT(WMDocumentTextCharAt(t, LEFT + 1.5 * ADVANCE, TOP + LEADING - 2), 13);
	/* past the end of a line: its last character */
	CHECK_INT(WMDocumentTextCharAt(t, LEFT + 40 * ADVANCE, TOP + LEADING - 2), 16);
	WMDocumentTextSelect(t, LEFT + 1.5 * ADVANCE, TOP + LEADING - 2, LEFT + 1.5 * ADVANCE, TOP - 2, &first, &count);
	CHECK_INT(first, 1);
	CHECK_INT(count, 13);
	copy = WMCopyDocumentText(t, first, count);
	CHECK_STR(copy, "ello world\nag");
	wfree(copy);
	/* the selection's rectangles: one a line */
	CHECK_INT(WMDocumentTextRangeBoxes(t, first, count, boxes, 4), 2);
	CHECK(boxes[0].x0 == LEFT + ADVANCE && fabs(boxes[0].x1 - (LEFT + 10 * ADVANCE + WORD_GAP)) < 1e-9);
	CHECK(boxes[1].x0 == LEFT && boxes[1].x1 == LEFT + 2 * ADVANCE);
	CHECK_INT(WMDocumentTextRangeBoxes(t, first, count, boxes, 1), 2);	/* how many there are, though only one fits */
	CHECK(WMCopyDocumentText(t, 20, 10) == NULL);
	WMFreeDocumentText(t);
}

static void testLinks(void)
{
	W_DocDevice *d = W_NewBoxDevice();
	WMDocumentLinks *links;
	WMDocumentStatus status;
	char uri[] = "https://example.org/";
	WMDocumentLink web = { { 10, 10, 110, 30 }, WMDocumentLinkURI, uri, 0, 0, 0 };
	WMDocumentLink page = { { 50, 20, 150, 40 }, WMDocumentLinkPage, NULL, 3, -1, -1 };

	W_DocAddLink(d, &web);
	W_DocAddLink(d, &page);
	uri[0] = 'X';		/* the device keeps its own copy */
	links = W_FinishBoxDevice(d, &status);
	CHECK(links != NULL && status == WMDocumentOK);
	if (links == NULL)
		return;
	CHECK_INT(WMDocumentLinkCount(links), 2);
	CHECK_STR(WMDocumentLinkAt(links, 0)->uri, "https://example.org/");
	CHECK(WMDocumentLinkAtPoint(links, 20, 15) == WMDocumentLinkAt(links, 0));
	CHECK(WMDocumentLinkAtPoint(links, 60, 25) == WMDocumentLinkAt(links, 1));	/* the last drawn on top */
	CHECK(WMDocumentLinkAtPoint(links, 200, 200) == NULL);
	CHECK(WMDocumentLinkAt(links, 2) == NULL);
	WMFreeDocumentLinks(links);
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
