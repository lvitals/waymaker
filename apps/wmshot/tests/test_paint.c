/*
 * test_paint.c -- the paints over a screenshot: shapes, holes, blur, undo, crop, the
 * highlighter, steps, pixelate, and paints moved, changed and removed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../paint.h"
#include "../../../libwings/tests/test.h"

#include <stdlib.h>
#include <string.h>

#define RED 0xffff0000u

static PaintDoc *whiteDoc(int w, int h)
{
	RImage *img = RCreateImage((unsigned)w, (unsigned)h, 1);
	RColor white = { 255, 255, 255, 255 };

	RClearImage(img, &white);
	return paint_doc_new(img);
}

/* straight ARGB of the rendered pixel */
static uint32_t pixel(PaintDoc *doc, int x, int y)
{
	return canvas_get(paint_doc_render(doc, NULL), x, y);
}

static int isRed(uint32_t c)
{
	return ((c >> 16) & 0xff) > 200 && ((c >> 8) & 0xff) < 60 && (c & 0xff) < 60;
}

static int isWhite(uint32_t c)
{
	return (c & 0xffffff) == 0xffffff;
}

static void testRectangle(void)
{
	PaintDoc *doc = whiteDoc(40, 40);
	Paint *p = paint_new(TOOL_RECTANGLE, RED, 2, 0, 10, 10);

	p->x1 = 30;
	p->y1 = 30;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 10, 20)));	/* on the edge */
	CHECK(isWhite(pixel(doc, 20, 20)));	/* the inside cut out */
	CHECK(isWhite(pixel(doc, 5, 5)));
	p = paint_new(TOOL_RECTANGLE, RED, 2, 1, 15, 15);
	p->x1 = 25;
	p->y1 = 25;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 20, 20)));	/* filled */
	paint_doc_free(doc);
}

static void testEllipse(void)
{
	PaintDoc *doc = whiteDoc(40, 40);
	Paint *p = paint_new(TOOL_ELLIPSE, RED, 2, 0, 5, 5);

	p->x1 = 35;
	p->y1 = 35;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 5, 20)));
	CHECK(isWhite(pixel(doc, 20, 20)));
	CHECK(isWhite(pixel(doc, 6, 6)));	/* outside, in the corner */
	paint_doc_free(doc);
}

/* a translucent stroke crossing itself is laid once */
static void testBrushUnion(void)
{
	PaintDoc *doc = whiteDoc(40, 40);
	Paint *p = paint_new(TOOL_BRUSH, 0x80ff0000u, 4, 0, 5, 20);

	paint_add_point(p, 35, 20);
	paint_add_point(p, 20, 35);
	paint_add_point(p, 20, 5);
	paint_doc_commit(doc, p);
	CHECK_INT(pixel(doc, 20, 20), pixel(doc, 10, 20));
	CHECK(!isWhite(pixel(doc, 10, 20)));
	paint_doc_free(doc);
}

static void testArrowAndLine(void)
{
	PaintDoc *doc = whiteDoc(60, 30);
	Paint *p = paint_new(TOOL_ARROW, RED, 3, 0, 5, 15);

	p->x1 = 55;
	p->y1 = 15;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 20, 15)));
	CHECK(isRed(pixel(doc, 47, 17)));	/* the head is wider than the line */
	CHECK(isWhite(pixel(doc, 20, 22)));
	p = paint_new(TOOL_LINE, RED, 1, 0, 0, 2.5);
	p->x1 = 59;
	p->y1 = 2.5;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 30, 2)));
	paint_doc_free(doc);
}

static void testBlur(void)
{
	PaintDoc *doc = whiteDoc(40, 40);
	Paint *p = paint_new(TOOL_RECTANGLE, 0xff000000u, 1, 1, 0, 0);
	uint32_t before;

	p->x1 = 20;
	p->y1 = 40;
	paint_doc_commit(doc, p);	/* black left half */
	before = pixel(doc, 21, 20);
	CHECK(isWhite(before));
	p = paint_new(TOOL_BLUR, 0, 4, 0, 10, 10);
	p->x1 = 30;
	p->y1 = 30;
	paint_doc_commit(doc, p);
	CHECK(!isWhite(pixel(doc, 21, 20)));	/* the edge softened */
	CHECK(isWhite(pixel(doc, 35, 5)));	/* outside the blur */
	paint_doc_free(doc);
}

static void testUndoRedoClear(void)
{
	PaintDoc *doc = whiteDoc(20, 20);
	Paint *p = paint_new(TOOL_RECTANGLE, RED, 1, 1, 0, 0);

	p->x1 = 20;
	p->y1 = 20;
	paint_doc_commit(doc, p);
	CHECK(isRed(pixel(doc, 10, 10)));
	CHECK(paint_doc_undo(doc));
	CHECK(isWhite(pixel(doc, 10, 10)));
	CHECK(!paint_doc_undo(doc));
	CHECK(paint_doc_redo(doc));
	CHECK(isRed(pixel(doc, 10, 10)));
	CHECK(!paint_doc_redo(doc));
	paint_doc_undo(doc);
	p = paint_new(TOOL_LINE, RED, 1, 0, 0, 0);
	p->x1 = 5;
	paint_doc_commit(doc, p);
	CHECK(!paint_doc_redo(doc));	/* a new paint forgets the undone ones */
	paint_doc_clear(doc);
	CHECK_INT(doc->count, 0);
	CHECK(!paint_doc_undo(doc));
	paint_doc_free(doc);
}

static void testCrop(void)
{
	PaintDoc *doc = whiteDoc(50, 40);
	Paint *p = paint_new(TOOL_CROP, 0, 1, 0, 40.5, 30);
	RImage *img;
	int x, y, w, h;

	CHECK(!paint_doc_crop(doc, &x, &y, &w, &h));
	p->x1 = 10;
	p->y1 = 60;	/* past the edge: cut to it */
	paint_doc_commit(doc, p);
	CHECK(paint_doc_crop(doc, &x, &y, &w, &h));
	CHECK_INT(x, 10);
	CHECK_INT(y, 30);
	CHECK_INT(w, 31);
	CHECK_INT(h, 10);
	img = paint_doc_image(doc, NULL);
	CHECK(img != NULL);
	CHECK_INT(img->width, 31);
	CHECK_INT(img->height, 10);
	RReleaseImage(img);
	paint_doc_free(doc);
}

static void testText(void)
{
	Paint *p = paint_new(TOOL_TEXT, RED, 20, 0, 0, 0);

	CHECK(paint_is_empty(p));
	paint_append_text(p, "ab");
	paint_append_text(p, "\xc3\xa7");	/* ç */
	CHECK_STR(p->text, "ab\xc3\xa7");
	paint_delete_char(p);
	CHECK_STR(p->text, "ab");
	paint_delete_char(p);
	paint_delete_char(p);
	paint_delete_char(p);
	CHECK_STR(p->text, "");
	paint_free(p);
}

/* typed where the caret is, not only at the end */
static void testTextAtCaret(void)
{
	Paint *p = paint_new(TOOL_TEXT, RED, 20, 0, 0, 0);
	size_t at = paint_insert_text(p, 0, "ac");

	CHECK_INT((int)at, 2);
	at = paint_insert_text(p, 1, "\xc3\xa7");	/* ç between a and c */
	CHECK_STR(p->text, "a\xc3\xa7" "c");
	CHECK_INT((int)at, 3);
	CHECK_INT((int)paint_text_prev(p, at), 1);	/* back over both bytes */
	CHECK_INT((int)paint_text_next(p, 1), 3);
	CHECK_INT((int)paint_text_next(p, 4), 4);
	at = paint_delete_back(p, at);
	CHECK_STR(p->text, "ac");
	CHECK_INT((int)at, 1);
	paint_delete_forward(p, at);
	CHECK_STR(p->text, "a");
	paint_delete_forward(p, 1);	/* at the end: nothing */
	CHECK_INT((int)paint_delete_back(p, 0), 0);	/* at the start: nothing */
	CHECK_STR(p->text, "a");
	paint_free(p);
}

static void testEmpty(void)
{
	Paint *p = paint_new(TOOL_RECTANGLE, RED, 1, 0, 3, 3);

	CHECK(paint_is_empty(p));	/* a click without a drag */
	p->x1 = 10;
	CHECK(!paint_is_empty(p));
	paint_free(p);
}

/* a paint replaced (moved) and removed, each undone and redone as one edit */
static void testEditHistory(void)
{
	PaintDoc *doc = whiteDoc(60, 40);
	Paint *p = paint_new(TOOL_RECTANGLE, RED, 2, 1, 5, 5), *moved;

	p->x1 = 15;
	p->y1 = 15;
	paint_doc_commit(doc, p);
	CHECK(paint_doc_hit(doc, NULL, 10, 10, 1) == 0);
	CHECK(paint_doc_hit(doc, NULL, 40, 30, 1) == -1);
	moved = paint_copy(doc->paints[0]);
	paint_move(moved, 30, 20);
	paint_doc_replace(doc, 0, moved);
	CHECK_INT(doc->count, 1);
	CHECK(isWhite(pixel(doc, 10, 10)));
	CHECK(isRed(pixel(doc, 40, 30)));
	CHECK(paint_doc_undo(doc));	/* back where it was */
	CHECK(isRed(pixel(doc, 10, 10)));
	CHECK(isWhite(pixel(doc, 40, 30)));
	CHECK(paint_doc_redo(doc));
	CHECK(isRed(pixel(doc, 40, 30)));
	paint_doc_remove(doc, 0);
	CHECK_INT(doc->count, 0);
	CHECK(isWhite(pixel(doc, 40, 30)));
	CHECK(paint_doc_undo(doc));	/* removed, and back */
	CHECK_INT(doc->count, 1);
	CHECK(isRed(pixel(doc, 40, 30)));
	paint_doc_hide(doc, 0);	/* while it is moved: out of the picture */
	CHECK(isWhite(pixel(doc, 40, 30)));
	paint_doc_hide(doc, -1);
	CHECK(isRed(pixel(doc, 40, 30)));
	paint_doc_free(doc);
}

/* an outlined rectangle is hit on its line, not in its empty middle */
static void testHitOutline(void)
{
	PaintDoc *doc = whiteDoc(60, 60);
	Paint *p = paint_new(TOOL_RECTANGLE, RED, 2, 0, 10, 10);

	p->x1 = 50;
	p->y1 = 50;
	paint_doc_commit(doc, p);
	CHECK(paint_doc_hit(doc, NULL, 10, 30, 2) == 0);
	CHECK(paint_doc_hit(doc, NULL, 30, 30, 2) == -1);
	paint_doc_free(doc);
}

/* steps numbered by their order: undoing the first renumbers the second */
static void testSteps(void)
{
	PaintDoc *doc = whiteDoc(60, 40);
	Paint *a = paint_new(TOOL_STEP, RED, 16, 0, 10, 10), *b;

	CHECK(!paint_is_empty(a));	/* a click lays it */
	CHECK_INT(paint_doc_next_step(doc), 1);
	paint_doc_commit(doc, a);
	b = paint_new(TOOL_STEP, RED, 16, 0, 40, 20);
	CHECK_INT(paint_doc_next_step(doc), 2);
	paint_doc_commit(doc, b);
	paint_doc_render(doc, NULL);
	CHECK_INT(a->number, 1);
	CHECK_INT(b->number, 2);
	CHECK(isRed(pixel(doc, 10, 10)));
	paint_doc_remove(doc, 0);
	paint_doc_render(doc, NULL);
	CHECK_INT(b->number, 1);
	paint_doc_free(doc);
}

/* squares of one color each: a checkerboard of one pixel becomes its average */
static void testPixelate(void)
{
	uint32_t px[16 * 16];
	int x, y;

	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			px[y * 16 + x] = (x + y) % 2 ? 0xffffffffu : 0xff000000u;
	paint_pixelate(px, 16, 16, 0, 0, 16, 16, 4);
	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			if (px[y * 16 + x] != px[0])
				break;
	CHECK_INT(y, 16);
	CHECK(((px[0] >> 8) & 0xff) > 120 && ((px[0] >> 8) & 0xff) < 136);	/* gray */
}

/* the highlighter multiplies: white turns its color, black stays black */
/* a crop marked, applied with Return, a smaller one applied inside it: undone back to the screenshot */
static void testApplyCrop(void)
{
	PaintDoc *doc = whiteDoc(100, 80);
	Paint *line = paint_new(TOOL_LINE, RED, 1, 0, 0, 0), *c;
	RImage *img;
	int x, y, w, h;

	line->x1 = 99;
	line->y1 = 79;
	paint_doc_commit(doc, line);
	CHECK(!paint_doc_apply_crop(doc));	/* no crop to apply */
	c = paint_new(TOOL_CROP, 0, 1, 0, 90, 70);
	c->x1 = 10;
	c->y1 = 10;
	paint_doc_commit(doc, c);
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 0 && y == 0 && w == 100 && h == 80);	/* only marked: all of it shown */
	CHECK_INT(paint_doc_pending_crop(doc), 1);
	CHECK(paint_doc_apply_crop(doc));
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 10 && y == 10 && w == 80 && h == 60);
	CHECK_INT(paint_doc_pending_crop(doc), -1);
	CHECK(!paint_doc_apply_crop(doc));	/* applied already */
	/* another one, partly outside: cut within the first */
	c = paint_new(TOOL_CROP, 0, 1, 0, 0, 0);
	c->x1 = 50;
	c->y1 = 40;
	paint_doc_commit(doc, c);
	CHECK(paint_doc_apply_crop(doc));
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 10 && y == 10 && w == 40 && h == 30);
	img = paint_doc_image(doc, NULL);
	CHECK(img && img->width == 40 && img->height == 30);
	if (img)
		RReleaseImage(img);
	/* undone one step at a time, to the screenshot as it was taken */
	CHECK(paint_doc_undo(doc));	/* the second applied: marked again */
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 10 && y == 10 && w == 80 && h == 60);
	CHECK(paint_doc_undo(doc));	/* the second crop gone */
	CHECK(paint_doc_undo(doc));	/* the first back to marked */
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 0 && y == 0 && w == 100 && h == 80);
	CHECK(paint_doc_undo(doc));	/* the first crop gone */
	CHECK(paint_doc_undo(doc));	/* the line gone */
	CHECK(!paint_doc_undo(doc));
	CHECK_INT(doc->count, 0);
	img = paint_doc_image(doc, NULL);
	CHECK(img && img->width == 100 && img->height == 80);
	if (img)
		RReleaseImage(img);
	/* and all of it again */
	while (paint_doc_redo(doc))
		;
	paint_doc_frame(doc, &x, &y, &w, &h);
	CHECK(x == 10 && y == 10 && w == 40 && h == 30);
	paint_doc_free(doc);
}

/* Clear: every paint gone at once, and back at once */
static void testEraseUndone(void)
{
	PaintDoc *doc = whiteDoc(20, 20);
	int i;

	for (i = 0; i < 3; i++) {
		Paint *p = paint_new(TOOL_RECTANGLE, RED, 1, 1, i * 6, 0);

		p->x1 = i * 6 + 5;
		p->y1 = 19;
		paint_doc_commit(doc, p);
	}
	CHECK(paint_doc_erase(doc));
	CHECK_INT(doc->count, 0);
	CHECK(isWhite(pixel(doc, 1, 10)));
	CHECK(!paint_doc_erase(doc));
	CHECK(paint_doc_undo(doc));	/* the three back in one step */
	CHECK_INT(doc->count, 3);
	CHECK(isRed(pixel(doc, 1, 10)));
	CHECK(paint_doc_redo(doc));
	CHECK_INT(doc->count, 0);
	CHECK(paint_doc_undo(doc));
	CHECK(paint_doc_undo(doc));
	CHECK_INT(doc->count, 2);
	paint_doc_free(doc);
}

static void testHighlight(void)
{
	RImage *img = RCreateImage(40, 20, 1);
	RColor white = { 255, 255, 255, 255 };
	PaintDoc *doc;
	Paint *p;
	int y;

	RClearImage(img, &white);
	for (y = 0; y < 20; y++)	/* a black letter at x 20 */
		memset(img->data + ((size_t)y * 40 + 20) * 4, 0, 3);
	doc = paint_doc_new(img);
	p = paint_new(TOOL_HIGHLIGHT, 0xffffff00u, 12, 0, 2, 10);
	paint_add_point(p, 38, 10);
	paint_doc_commit(doc, p);
	CHECK((pixel(doc, 10, 10) & 0xffffff) == 0xffff00);	/* yellow on white */
	CHECK((pixel(doc, 20, 10) & 0xffffff) == 0x000000);	/* the letter as dark */
	CHECK(isWhite(pixel(doc, 10, 1)));	/* above it, untouched */
	paint_doc_free(doc);
}

int main(void)
{
	RUN(testRectangle);
	RUN(testEllipse);
	RUN(testBrushUnion);
	RUN(testArrowAndLine);
	RUN(testBlur);
	RUN(testUndoRedoClear);
	RUN(testCrop);
	RUN(testApplyCrop);
	RUN(testEraseUndone);
	RUN(testText);
	RUN(testTextAtCaret);
	RUN(testEmpty);
	RUN(testEditHistory);
	RUN(testHitOutline);
	RUN(testSteps);
	RUN(testPixelate);
	RUN(testHighlight);
	return testsDone();
}
