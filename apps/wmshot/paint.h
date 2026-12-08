/*
 * paint.h -- what is drawn over a screenshot (swappy's paints), and the image they make
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMSHOT_PAINT_H
#define WMSHOT_PAINT_H

#include <stdint.h>
#include <WINGs/WINGs.h>
#include <WINGs/WCanvas.h>

typedef enum {
	TOOL_BRUSH,
	TOOL_TEXT,
	TOOL_RECTANGLE,
	TOOL_ELLIPSE,
	TOOL_ARROW,
	TOOL_LINE,
	TOOL_BLUR,
	TOOL_CROP,
	TOOL_HIGHLIGHT,	/* a wide marker under the text: it darkens, never covers */
	TOOL_STEP,	/* a numbered disc: 1, 2, 3... in the order they were laid */
	TOOL_PIXELATE,	/* squares of the average color */
	TOOL_SELECT,	/* not a paint: chooses one to move, change or delete */
	TOOL_COUNT
} PaintTool;

typedef struct Paint {
	PaintTool tool;
	uint32_t color;	/* straight ARGB */
	double size;	/* the line, in pixels of the image; the text's height */
	int fill;	/* rectangle, ellipse: filled */
	double x0, y0, x1, y1;	/* where it started and ended, pixels of the image */
	double *points;	/* brush: x, y pairs */
	int npoints, cap;
	char *text;	/* text: UTF-8, lines split by '\n' */
	char *font;	/* text, step: a font's name ("Serif:bold"); NULL: the bold system font */
	int outline;	/* text: a contrasting edge around the letters, readable on any background */
	int number;	/* step: its number, given by the order of the steps (paint_doc_render) */
	int applied;	/* crop: the image cut to it (Enter), shown alone; else only marked */
	int refs;	/* the document and its history share paints */
} Paint;

/* one change of the document, undone and redone: added, replaced or removed at index */
typedef struct PaintEdit {
	int index;
	int group;	/* the edits of one action (a clear) share it: undone and redone together */
	Paint *before;	/* NULL: added */
	Paint *after;	/* NULL: removed */
} PaintEdit;

typedef struct PaintDoc {
	RImage *base;	/* the screenshot, RGBA */
	Paint **paints;	/* drawn, in order */
	int count, cap;
	PaintEdit *history;	/* every change; the first `done` are in effect, the others undone */
	int nhistory, done, historyCap, groups;
	Canvas *rendered;	/* base and paints, kept until they change */
	int hide;	/* a paint left out of the render (being moved or typed again); -1: none */
} PaintDoc;

PaintDoc *paint_doc_new(RImage *base);	/* takes base */
void paint_doc_free(PaintDoc *doc);

Paint *paint_new(PaintTool tool, uint32_t color, double size, int fill, double x, double y);
void paint_free(Paint *p);	/* one reference less: freed with the last */
Paint *paint_retain(Paint *p);
Paint *paint_copy(const Paint *p);	/* a new paint like p, its own reference */
void paint_set_font(Paint *p, const char *font);
void paint_move(Paint *p, double dx, double dy);
/* the box it covers, in pixels of the image (lines and texts with their thickness) */
void paint_bounds(const Paint *p, WMScreen *scr, double *x0, double *y0, double *x1, double *y1);
void paint_add_point(Paint *p, double x, double y);
void paint_append_text(Paint *p, const char *utf8);
void paint_delete_char(Paint *p);	/* the last character (UTF-8) */
/* the text edited at a byte offset (on a character's start): where the caret goes after */
size_t paint_insert_text(Paint *p, size_t at, const char *utf8);
size_t paint_delete_back(Paint *p, size_t at);	/* the character before at */
void paint_delete_forward(Paint *p, size_t at);	/* the character at at */
/* the start of the character before at, after the one at at */
size_t paint_text_prev(const Paint *p, size_t at);
size_t paint_text_next(const Paint *p, size_t at);
/* nothing to draw: a click without a drag, an empty text */
int paint_is_empty(const Paint *p);

/* a paint done: on top, the undone ones forgotten (takes p) */
void paint_doc_commit(PaintDoc *doc, Paint *p);
/* the paint at index replaced by p (moved, its color changed...), undone as one (takes p) */
void paint_doc_replace(PaintDoc *doc, int index, Paint *p);
void paint_doc_remove(PaintDoc *doc, int index);
int paint_doc_undo(PaintDoc *doc);	/* False: nothing to undo */
int paint_doc_redo(PaintDoc *doc);
void paint_doc_clear(PaintDoc *doc);	/* every paint gone, and the history: no undo */
int paint_doc_erase(PaintDoc *doc);	/* every paint gone, one action undone at once; False: none */
/* the topmost paint under (x, y), within slack pixels of the image; -1: none */
int paint_doc_hit(PaintDoc *doc, WMScreen *scr, double x, double y, double slack);
/* the number the next step takes */
int paint_doc_next_step(const PaintDoc *doc);
/* the paint at index left out of the render (-1: none), while it is moved or typed again */
void paint_doc_hide(PaintDoc *doc, int index);

/* the crop in effect (the last crop paint, within the applied one): False when none */
int paint_doc_crop(PaintDoc *doc, int *x, int *y, int *w, int *h);
/* the part of the image shown: the last applied crop, or all of it */
void paint_doc_frame(PaintDoc *doc, int *x, int *y, int *w, int *h);
/* the same of the paints before upto: the part a crop at upto is made in */
void paint_doc_frame_before(PaintDoc *doc, int upto, int *x, int *y, int *w, int *h);
/* the last crop, marked or applied: its index; -1: none */
int paint_doc_last_crop(const PaintDoc *doc);
/* the last crop, if only marked: index in doc->paints; -1: none */
int paint_doc_pending_crop(const PaintDoc *doc);
/* that crop applied, as an edit undone like any: False when there is none to apply */
int paint_doc_apply_crop(PaintDoc *doc);

/*
 * The screenshot with its paints at its own size (the crop not applied):
 * kept in doc->rendered until a change. scr draws the texts (NULL: none).
 */
Canvas *paint_doc_render(PaintDoc *doc, WMScreen *scr);
/* the image to save: the paints over it, cut to the crop; new */
RImage *paint_doc_image(PaintDoc *doc, WMScreen *scr);

/*
 * One paint drawn into cv, its coordinates multiplied by k and moved by
 * (ox, oy): the canvas of the window shows the image smaller or larger.
 */
void paint_draw(Canvas *cv, const Paint *p, double k, double ox, double oy, WMScreen *scr);

/* the font a text of this height is drawn with: name NULL the bold system font
 * (retained by the cache: do not release) */
WMFont *paint_font(WMScreen *scr, const char *name, int pixels);
/* black or white, whichever stands out on argb (its alpha kept) */
uint32_t paint_contrast(uint32_t argb);
/* a color of the toolkit for straight ARGB: the caller releases it */
WMColor *paint_color(WMScreen *scr, uint32_t argb);

/* squares of side `block`, each of the average of its pixels, within the box */
void paint_pixelate(uint32_t *pixels, int width, int height, int x0, int y0, int x1, int y1, int block);

/* premultiplied ARGB of the canvas <-> RGBA of an RImage */
Canvas *paint_canvas_from_image(RImage *img);
RImage *paint_image_from_canvas(const Canvas *cv);

/* the blur of a box of pixels (premultiplied ARGB), three box blurs: near a gaussian */
void paint_blur(uint32_t *pixels, int width, int height, int x0, int y0, int x1, int y1, int radius);

#endif
