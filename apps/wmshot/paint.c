/*
 * paint.c -- what is drawn over a screenshot (swappy's paints), and the image they make
 *
 * Every shape is a path of closed contours filled once by the canvas of
 * libwings (anti-aliased, non-zero winding): a stroke is the union of the
 * quads along it and the discs at its points, so a translucent color is
 * laid once where the stroke crosses itself. Contours wound one way add,
 * the other way cut holes (the outline of a rectangle). Texts go through a
 * painter on the same pixels, in the system font or one chosen, with a
 * contrasting outline when asked; blurs and pixelations work on what is
 * under them at that moment, paints before them included; the highlighter
 * multiplies what is under it, so the letters it marks stay dark. Steps
 * are numbered by their order, so undoing one renumbers those after it.
 *
 * Paints are shared by the document and its history (counted references):
 * an edit adds, replaces or removes one, and undo puts back what it was.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "paint.h"

#include <WINGs/WBackend.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the paints ------------------------------------------------------------- */

Paint *paint_new(PaintTool tool, uint32_t color, double size, int fill, double x, double y)
{
	Paint *p = wmalloc(sizeof(Paint));

	memset(p, 0, sizeof(*p));
	p->tool = tool;
	p->color = color;
	p->size = size;
	p->fill = fill;
	p->refs = 1;
	p->x0 = p->x1 = x;
	p->y0 = p->y1 = y;
	if (tool == TOOL_BRUSH || tool == TOOL_HIGHLIGHT)
		paint_add_point(p, x, y);
	if (tool == TOOL_TEXT)
		p->text = wstrdup("");
	return p;
}

void paint_free(Paint *p)
{
	if (p == NULL || --p->refs > 0)
		return;
	wfree(p->points);
	wfree(p->text);
	wfree(p->font);
	wfree(p);
}

Paint *paint_retain(Paint *p)
{
	if (p)
		p->refs++;
	return p;
}

Paint *paint_copy(const Paint *p)
{
	Paint *c = wmalloc(sizeof(Paint));

	*c = *p;
	c->refs = 1;
	c->points = NULL;
	if (p->npoints > 0) {
		c->points = wmalloc((size_t)p->cap * 2 * sizeof(double));
		memcpy(c->points, p->points, (size_t)p->npoints * 2 * sizeof(double));
	}
	c->text = p->text ? wstrdup(p->text) : NULL;
	c->font = p->font ? wstrdup(p->font) : NULL;
	return c;
}

void paint_set_font(Paint *p, const char *font)
{
	wfree(p->font);
	p->font = font && *font ? wstrdup(font) : NULL;
}

void paint_move(Paint *p, double dx, double dy)
{
	int i;

	p->x0 += dx;
	p->y0 += dy;
	p->x1 += dx;
	p->y1 += dy;
	for (i = 0; i < p->npoints; i++) {
		p->points[2 * i] += dx;
		p->points[2 * i + 1] += dy;
	}
}

void paint_add_point(Paint *p, double x, double y)
{
	if (p->npoints == p->cap) {
		p->cap = p->cap ? p->cap * 2 : 64;
		p->points = wrealloc(p->points, (size_t)p->cap * 2 * sizeof(double));
	}
	p->points[2 * p->npoints] = x;
	p->points[2 * p->npoints + 1] = y;
	p->npoints++;
	p->x1 = x;
	p->y1 = y;
}

void paint_append_text(Paint *p, const char *utf8)
{
	char *t;

	if (p->text == NULL || utf8 == NULL || *utf8 == 0)
		return;
	t = wstrconcat(p->text, utf8);
	wfree(p->text);
	p->text = t;
}

void paint_delete_char(Paint *p)
{
	size_t n;

	if (p->text == NULL || (n = strlen(p->text)) == 0)
		return;
	n--;
	while (n > 0 && ((unsigned char)p->text[n] & 0xc0) == 0x80)
		n--;
	p->text[n] = 0;
}

size_t paint_insert_text(Paint *p, size_t at, const char *utf8)
{
	size_t n, add;
	char *t;

	if (p->text == NULL || utf8 == NULL || (add = strlen(utf8)) == 0)
		return at;
	n = strlen(p->text);
	if (at > n)
		at = n;
	t = wmalloc(n + add + 1);
	memcpy(t, p->text, at);
	memcpy(t + at, utf8, add);
	memcpy(t + at + add, p->text + at, n - at + 1);
	wfree(p->text);
	p->text = t;
	return at + add;
}

size_t paint_text_prev(const Paint *p, size_t at)
{
	if (p->text == NULL || at == 0)
		return 0;
	if (at > strlen(p->text))
		at = strlen(p->text);
	do
		at--;
	while (at > 0 && ((unsigned char)p->text[at] & 0xc0) == 0x80);
	return at;
}

size_t paint_text_next(const Paint *p, size_t at)
{
	size_t n = p->text ? strlen(p->text) : 0;

	if (at >= n)
		return n;
	do
		at++;
	while (at < n && ((unsigned char)p->text[at] & 0xc0) == 0x80);
	return at;
}

size_t paint_delete_back(Paint *p, size_t at)
{
	size_t from = paint_text_prev(p, at);

	if (p->text && from < at && at <= strlen(p->text))
		memmove(p->text + from, p->text + at, strlen(p->text + at) + 1);
	return from;
}

void paint_delete_forward(Paint *p, size_t at)
{
	size_t to = paint_text_next(p, at);

	if (p->text && at < to)
		memmove(p->text + at, p->text + to, strlen(p->text + to) + 1);
}

int paint_is_empty(const Paint *p)
{
	switch (p->tool) {
	case TOOL_TEXT:
		return p->text == NULL || p->text[0] == 0;
	case TOOL_BRUSH:
	case TOOL_HIGHLIGHT:
		return p->npoints == 0;
	case TOOL_STEP:
		return 0;	/* a click lays it */
	case TOOL_SELECT:
		return 1;
	default:
		return fabs(p->x1 - p->x0) < 2 && fabs(p->y1 - p->y0) < 2;
	}
}

/* --- the document ----------------------------------------------------------- */

PaintDoc *paint_doc_new(RImage *base)
{
	PaintDoc *doc = wmalloc(sizeof(PaintDoc));

	memset(doc, 0, sizeof(*doc));
	doc->base = base;
	doc->hide = -1;
	return doc;
}

static void dropRendered(PaintDoc *doc)
{
	if (doc->rendered)
		canvas_destroy(doc->rendered);
	doc->rendered = NULL;
}

static void forgetHistory(PaintDoc *doc, int from)
{
	while (doc->nhistory > from) {
		PaintEdit *e = &doc->history[--doc->nhistory];

		paint_free(e->before);
		paint_free(e->after);
	}
	if (doc->done > doc->nhistory)
		doc->done = doc->nhistory;
}

void paint_doc_free(PaintDoc *doc)
{
	if (doc == NULL)
		return;
	paint_doc_clear(doc);
	wfree(doc->paints);
	wfree(doc->history);
	if (doc->base)
		RReleaseImage(doc->base);
	wfree(doc);
}

static void insertAt(PaintDoc *doc, int index, Paint *p)
{
	if (doc->count == doc->cap) {
		doc->cap = doc->cap ? doc->cap * 2 : 32;
		doc->paints = wrealloc(doc->paints, (size_t)doc->cap * sizeof(Paint *));
	}
	memmove(doc->paints + index + 1, doc->paints + index, (size_t)(doc->count - index) * sizeof(Paint *));
	doc->paints[index] = paint_retain(p);
	doc->count++;
}

static void removeAt(PaintDoc *doc, int index)
{
	paint_free(doc->paints[index]);
	memmove(doc->paints + index, doc->paints + index + 1, (size_t)(doc->count - index - 1) * sizeof(Paint *));
	doc->count--;
}

/* the paints as they are after (forward) or before the edit */
static void apply(PaintDoc *doc, const PaintEdit *e, int forward)
{
	Paint *from = forward ? e->before : e->after, *to = forward ? e->after : e->before;

	if (from)
		removeAt(doc, e->index);
	if (to)
		insertAt(doc, e->index, to);
	dropRendered(doc);
}

/* an edit done: on top of those in effect, the undone ones forgotten (takes before and after) */
static void recordIn(PaintDoc *doc, int group, int index, Paint *before, Paint *after)
{
	PaintEdit *e;

	forgetHistory(doc, doc->done);
	if (doc->nhistory == doc->historyCap) {
		doc->historyCap = doc->historyCap ? doc->historyCap * 2 : 32;
		doc->history = wrealloc(doc->history, (size_t)doc->historyCap * sizeof(PaintEdit));
	}
	e = &doc->history[doc->nhistory++];
	e->group = group;
	e->index = index;
	e->before = before;
	e->after = after;
	doc->done = doc->nhistory;
	apply(doc, e, 1);
}

/* an edit of its own: undone alone */
static void record(PaintDoc *doc, int index, Paint *before, Paint *after)
{
	recordIn(doc, ++doc->groups, index, before, after);
}

void paint_doc_commit(PaintDoc *doc, Paint *p)
{
	record(doc, doc->count, NULL, p);
}

void paint_doc_replace(PaintDoc *doc, int index, Paint *p)
{
	if (index < 0 || index >= doc->count) {
		paint_free(p);
		return;
	}
	record(doc, index, paint_retain(doc->paints[index]), p);
}

void paint_doc_remove(PaintDoc *doc, int index)
{
	if (index >= 0 && index < doc->count)
		record(doc, index, paint_retain(doc->paints[index]), NULL);
}

int paint_doc_undo(PaintDoc *doc)
{
	int group;

	if (doc->done == 0)
		return 0;
	group = doc->history[doc->done - 1].group;
	while (doc->done > 0 && doc->history[doc->done - 1].group == group)
		apply(doc, &doc->history[--doc->done], 0);
	return 1;
}

int paint_doc_redo(PaintDoc *doc)
{
	int group;

	if (doc->done == doc->nhistory)
		return 0;
	group = doc->history[doc->done].group;
	while (doc->done < doc->nhistory && doc->history[doc->done].group == group)
		apply(doc, &doc->history[doc->done++], 1);
	return 1;
}

int paint_doc_erase(PaintDoc *doc)
{
	int group = ++doc->groups;

	if (doc->count == 0)
		return 0;
	while (doc->count > 0) {
		int i = doc->count - 1;

		recordIn(doc, group, i, paint_retain(doc->paints[i]), NULL);
	}
	return 1;
}

void paint_doc_clear(PaintDoc *doc)
{
	while (doc->count > 0)
		removeAt(doc, doc->count - 1);
	forgetHistory(doc, 0);
	dropRendered(doc);
}

void paint_doc_hide(PaintDoc *doc, int index)
{
	if (doc->hide != index) {
		doc->hide = index;
		dropRendered(doc);
	}
}

int paint_doc_next_step(const PaintDoc *doc)
{
	int i, n = 1;

	for (i = 0; i < doc->count; i++)
		n += doc->paints[i]->tool == TOOL_STEP;
	return n;
}

void paint_doc_frame(PaintDoc *doc, int *x, int *y, int *w, int *h)
{
	paint_doc_frame_before(doc, doc->count, x, y, w, h);
}

int paint_doc_last_crop(const PaintDoc *doc)
{
	int i;

	for (i = doc->count - 1; i >= 0; i--)
		if (doc->paints[i]->tool == TOOL_CROP)
			return i;
	return -1;
}

void paint_doc_frame_before(PaintDoc *doc, int upto, int *x, int *y, int *w, int *h)
{
	int i;

	for (i = WMIN(upto, doc->count) - 1; i >= 0; i--)
		if (doc->paints[i]->tool == TOOL_CROP && doc->paints[i]->applied) {
			const Paint *p = doc->paints[i];	/* within the image: made so when applied */

			*x = (int)p->x0;
			*y = (int)p->y0;
			*w = (int)p->x1 - *x;
			*h = (int)p->y1 - *y;
			return;
		}
	*x = *y = 0;
	*w = doc->base->width;
	*h = doc->base->height;
}

int paint_doc_pending_crop(const PaintDoc *doc)
{
	int i;

	for (i = doc->count - 1; i >= 0; i--)
		if (doc->paints[i]->tool == TOOL_CROP)
			return doc->paints[i]->applied ? -1 : i;
	return -1;
}

int paint_doc_apply_crop(PaintDoc *doc)
{
	int i = paint_doc_pending_crop(doc), x, y, w, h;
	Paint *c;

	if (i < 0 || !paint_doc_crop(doc, &x, &y, &w, &h))
		return 0;
	c = paint_copy(doc->paints[i]);
	c->x0 = x;
	c->y0 = y;
	c->x1 = x + w;
	c->y1 = y + h;
	c->applied = 1;
	paint_doc_replace(doc, i, c);
	return 1;
}

int paint_doc_crop(PaintDoc *doc, int *x, int *y, int *w, int *h)
{
	int i, fx, fy, fw, fh;

	for (i = doc->count - 1; i >= 0; i--) {
		const Paint *p = doc->paints[i];
		double x0, y0, x1, y1;

		if (p->tool != TOOL_CROP)
			continue;
		paint_doc_frame_before(doc, i, &fx, &fy, &fw, &fh);	/* within the crops before it */
		x0 = fmax(fx, fmin(p->x0, p->x1));
		y0 = fmax(fy, fmin(p->y0, p->y1));
		x1 = fmin(fx + fw, fmax(p->x0, p->x1));
		y1 = fmin(fy + fh, fmax(p->y0, p->y1));
		if (x1 - x0 < 1 || y1 - y0 < 1)
			continue;
		*x = (int)floor(x0);
		*y = (int)floor(y0);
		*w = (int)ceil(x1) - *x;
		*h = (int)ceil(y1) - *y;
		return 1;
	}
	return 0;
}

/* --- pixels ------------------------------------------------------------------- */

Canvas *paint_canvas_from_image(RImage *img)
{
	Canvas *cv = canvas_create((unsigned)img->width, (unsigned)img->height);
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	size_t i, n = (size_t)img->width * (size_t)img->height;
	const unsigned char *s = img->data;

	if (cv == NULL)
		return NULL;
	for (i = 0; i < n; i++, s += bpp) {
		unsigned a = bpp == 4 ? s[3] : 255;

		cv->pixels[i] = (uint32_t)a << 24 | (uint32_t)(s[0] * a / 255) << 16 | (uint32_t)(s[1] * a / 255) << 8 |
				(uint32_t)(s[2] * a / 255);
	}
	return cv;
}

RImage *paint_image_from_canvas(const Canvas *cv)
{
	RImage *img = RCreateImage(cv->width, cv->height, 1);

	if (img)
		canvas_to_rgba(cv, img->data);
	return img;
}

/* one pass of a box blur along a line of n pixels, step apart */
static void blurLine(uint32_t *px, int n, int step, int r, uint32_t *tmp)
{
	unsigned long sum[4] = { 0, 0, 0, 0 };
	int i, c, w = 2 * r + 1;

	for (i = 0; i < n; i++)
		tmp[i] = px[(size_t)i * (size_t)step];
	/* the edge pixels stand for those beyond */
	for (i = -r; i <= r; i++) {
		uint32_t v = tmp[i < 0 ? 0 : i >= n ? n - 1 : i];

		for (c = 0; c < 4; c++)
			sum[c] += (v >> (8 * c)) & 0xff;
	}
	for (i = 0; i < n; i++) {
		uint32_t out = 0, in, gone;

		for (c = 0; c < 4; c++)
			out |= (uint32_t)((sum[c] + (unsigned long)w / 2) / (unsigned long)w) << (8 * c);
		px[(size_t)i * (size_t)step] = out;
		in = tmp[i + r + 1 >= n ? n - 1 : i + r + 1];
		gone = tmp[i - r < 0 ? 0 : i - r];
		for (c = 0; c < 4; c++)
			sum[c] += ((in >> (8 * c)) & 0xff) - ((gone >> (8 * c)) & 0xff);
	}
}

void paint_blur(uint32_t *pixels, int width, int height, int x0, int y0, int x1, int y1, int radius)
{
	int x, y, pass, w, h;
	uint32_t *tmp;

	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > width)
		x1 = width;
	if (y1 > height)
		y1 = height;
	w = x1 - x0;
	h = y1 - y0;
	if (w <= 1 || h <= 1 || radius < 1)
		return;
	tmp = wmalloc((size_t)(w > h ? w : h) * sizeof(uint32_t));
	for (pass = 0; pass < 3; pass++) {
		for (y = y0; y < y1; y++)
			blurLine(pixels + (size_t)y * (size_t)width + (size_t)x0, w, 1, radius, tmp);
		for (x = x0; x < x1; x++)
			blurLine(pixels + (size_t)y0 * (size_t)width + (size_t)x, h, width, radius, tmp);
	}
	wfree(tmp);
}

void paint_pixelate(uint32_t *pixels, int width, int height, int x0, int y0, int x1, int y1, int block)
{
	int bx, by, x, y;

	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > width)
		x1 = width;
	if (y1 > height)
		y1 = height;
	if (block < 2 || x1 <= x0 || y1 <= y0)
		return;
	for (by = y0; by < y1; by += block)
		for (bx = x0; bx < x1; bx += block) {
			int ex = bx + block < x1 ? bx + block : x1, ey = by + block < y1 ? by + block : y1, c;
			unsigned long sum[4] = { 0, 0, 0, 0 }, n = (unsigned long)(ex - bx) * (unsigned long)(ey - by);
			uint32_t avg = 0;

			for (y = by; y < ey; y++)
				for (x = bx; x < ex; x++) {
					uint32_t v = pixels[(size_t)y * (size_t)width + (size_t)x];

					for (c = 0; c < 4; c++)
						sum[c] += (v >> (8 * c)) & 0xff;
				}
			for (c = 0; c < 4; c++)
				avg |= (uint32_t)((sum[c] + n / 2) / n) << (8 * c);
			for (y = by; y < ey; y++)
				for (x = bx; x < ex; x++)
					pixels[(size_t)y * (size_t)width + (size_t)x] = avg;
		}
}

/* --- shapes --------------------------------------------------------------------- */

/* a polygon wound so that it adds (solid) or cuts (a hole) */
static void polygon(Canvas *cv, const double *xy, int n, int solid)
{
	double area = 0;
	int i, reverse;

	for (i = 0; i < n; i++) {
		int j = (i + 1) % n;

		area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
	}
	/* canvas_ellipse(..., 0) winds with a positive area: the same for solid ones */
	reverse = solid ? area < 0 : area > 0;
	for (i = 0; i < n; i++) {
		int k = reverse ? n - 1 - i : i;

		if (i == 0)
			canvas_move_to(cv, xy[2 * k], xy[2 * k + 1]);
		else
			canvas_line_to(cv, xy[2 * k], xy[2 * k + 1]);
	}
	canvas_close_path(cv);
}

static void disc(Canvas *cv, double cx, double cy, double r)
{
	double xy[2 * 64];
	int i, n = (int)fmin(64, fmax(12, r * 2));

	for (i = 0; i < n; i++) {
		double t = 2 * M_PI * i / n;

		xy[2 * i] = cx + r * cos(t);
		xy[2 * i + 1] = cy + r * sin(t);
	}
	polygon(cv, xy, n, 1);
}

/* a segment r thick on each side, its ends square */
static void quad(Canvas *cv, double x0, double y0, double x1, double y1, double r)
{
	double dx = x1 - x0, dy = y1 - y0, len = sqrt(dx * dx + dy * dy), nx, ny, xy[8];

	if (len < 1e-6)
		return;
	nx = -dy / len * r;
	ny = dx / len * r;
	xy[0] = x0 + nx;
	xy[1] = y0 + ny;
	xy[2] = x1 + nx;
	xy[3] = y1 + ny;
	xy[4] = x1 - nx;
	xy[5] = y1 - ny;
	xy[6] = x0 - nx;
	xy[7] = y0 - ny;
	polygon(cv, xy, 4, 1);
}

static void rectContour(Canvas *cv, double x0, double y0, double x1, double y1, int solid)
{
	double xy[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };

	if (x1 - x0 <= 0 || y1 - y0 <= 0)
		return;
	polygon(cv, xy, 4, solid);
}

static void ellipseContour(Canvas *cv, double cx, double cy, double rx, double ry, int solid)
{
	double xy[2 * 128];
	int i, n = (int)fmin(128, fmax(24, (rx + ry)));

	if (rx <= 0 || ry <= 0)
		return;
	for (i = 0; i < n; i++) {
		double t = 2 * M_PI * i / n;

		xy[2 * i] = cx + rx * cos(t);
		xy[2 * i + 1] = cy + ry * sin(t);
	}
	polygon(cv, xy, n, solid);
}

/* --- texts ------------------------------------------------------------------------ */

#define FONT_CACHE 24

WMFont *paint_font(WMScreen *scr, const char *name, int pixels)
{
	static struct {
		WMScreen *scr;
		char *name;
		int size;
		WMFont *font;
	} cache[FONT_CACHE];
	static int next;
	WMFont *named;
	int i;

	if (pixels < 4)
		pixels = 4;
	for (i = 0; i < FONT_CACHE; i++)
		if (cache[i].font && cache[i].scr == scr && cache[i].size == pixels &&
		    ((name == NULL && cache[i].name == NULL) || (name && cache[i].name && strcmp(name, cache[i].name) == 0)))
			return cache[i].font;
	if (cache[next].font)
		WMReleaseFont(cache[next].font);
	wfree(cache[next].name);
	cache[next].scr = scr;
	cache[next].size = pixels;
	cache[next].name = name ? wstrdup(name) : NULL;
	named = name ? WMCreateFont(scr, name) : NULL;
	if (named) {
		/* the family and style of the name, at the size of the text */
		cache[next].font = WMCopyFontWithSize(scr, named, pixels);
		WMReleaseFont(named);
	} else {
		cache[next].font = NULL;
	}
	if (cache[next].font == NULL)
		cache[next].font = WMBoldSystemFontOfSize(scr, pixels);
	i = next;
	next = (next + 1) % FONT_CACHE;
	return cache[i].font;
}

/* black on light colors, white on dark ones */
static uint32_t contrastOf(uint32_t c)
{
	unsigned lum = (((c >> 16) & 0xff) * 299 + ((c >> 8) & 0xff) * 587 + (c & 0xff) * 114) / 1000;

	return (c & 0xff000000u) | (lum > 140 ? 0x000000 : 0xffffff);
}

static WMColor *wmColor(WMScreen *scr, uint32_t c)
{
	return WMCreateRGBAColor(scr, (unsigned short)(((c >> 16) & 0xff) * 257), (unsigned short)(((c >> 8) & 0xff) * 257),
				 (unsigned short)((c & 0xff) * 257), (unsigned short)((c >> 24) * 257), True);
}

uint32_t paint_contrast(uint32_t argb)
{
	return contrastOf(argb);
}

WMColor *paint_color(WMScreen *scr, uint32_t argb)
{
	return wmColor(scr, argb);
}

static void drawLines(WMPainter *painter, WMFont *font, WMColor *color, int x, int y, const char *text)
{
	const char *line, *nl;
	int lineH = (int)WMFontHeight(font);

	for (line = text; line; line = nl ? nl + 1 : NULL, y += lineH) {
		nl = strchr(line, '\n');
		WMPaintString(painter, font, color, x, y, line, nl ? (int)(nl - line) : (int)strlen(line));
	}
}

static void drawText(Canvas *cv, const Paint *p, double k, double ox, double oy, WMScreen *scr)
{
	WMPainter *painter;
	WMFont *font;
	WMColor *color;
	int x, y;

	if (scr == NULL || p->text == NULL || p->text[0] == 0)
		return;
	font = paint_font(scr, p->font, (int)(p->size * k + 0.5));
	if (font == NULL)
		return;
	painter = WMCreateImagePainter(scr, cv->pixels, cv->width, cv->height, cv->width, 1.0);
	x = (int)(p->x0 * k + ox + 0.5);
	y = (int)(p->y0 * k + oy + 0.5);
	if (p->outline) {
		/* the letters laid around themselves in the contrasting color first */
		int o = (int)fmax(1, p->size * k / 14 + 0.5), dx, dy;
		WMColor *edge = wmColor(scr, contrastOf(p->color));

		for (dy = -o; dy <= o; dy++)
			for (dx = -o; dx <= o; dx++)
				if ((dx || dy) && dx * dx + dy * dy <= o * o + 1)
					drawLines(painter, font, edge, x + dx, y + dy, p->text);
		WMReleaseColor(edge);
	}
	color = wmColor(scr, p->color);
	drawLines(painter, font, color, x, y, p->text);
	WMReleaseColor(color);
	WMDestroyPainter(painter);
}

/* the box of a text as it is drawn at scale k */
static void textBox(const Paint *p, WMScreen *scr, double k, double *w, double *h)
{
	WMFont *font = scr ? paint_font(scr, p->font, (int)(p->size * k + 0.5)) : NULL;
	const char *line, *nl;
	int lines = 0, widest = 0;

	*w = *h = 0;
	if (font == NULL || p->text == NULL)
		return;
	for (line = p->text; line; line = nl ? nl + 1 : NULL) {
		int n, lw;

		nl = strchr(line, '\n');
		n = nl ? (int)(nl - line) : (int)strlen(line);
		lw = WMWidthOfString(font, line, n);
		if (lw > widest)
			widest = lw;
		lines++;
	}
	*w = widest / k;
	*h = (double)lines * WMFontHeight(font) / k;
}

/* the highlighter: the stroke multiplies what is under it, so dark letters stay dark */
static void drawHighlight(Canvas *cv, const Paint *p, double k, double ox, double oy, double r)
{
	double lx = 1e18, ly = 1e18, hx = -1e18, hy = -1e18;
	int i, x0, y0, x1, y1, x, y;
	Canvas *mask;

	for (i = 0; i < p->npoints; i++) {
		double px = p->points[2 * i] * k + ox, py = p->points[2 * i + 1] * k + oy;

		lx = fmin(lx, px - r);
		ly = fmin(ly, py - r);
		hx = fmax(hx, px + r);
		hy = fmax(hy, py + r);
	}
	x0 = (int)fmax(0, floor(lx));
	y0 = (int)fmax(0, floor(ly));
	x1 = (int)fmin(cv->width, ceil(hx));
	y1 = (int)fmin(cv->height, ceil(hy));
	if (x1 <= x0 || y1 <= y0)
		return;
	mask = canvas_create((unsigned)(x1 - x0), (unsigned)(y1 - y0));
	if (mask == NULL)
		return;
	for (i = 0; i < p->npoints; i++) {
		double px = p->points[2 * i] * k + ox - x0, py = p->points[2 * i + 1] * k + oy - y0;

		/* a chisel tip: squares along the stroke, a third as wide as tall */
		{
			double xy[8] = { px - r / 3, py - r, px + r / 3, py - r, px + r / 3, py + r, px - r / 3, py + r };

			polygon(mask, xy, 4, 1);
		}
		if (i > 0) {
			double qx = p->points[2 * i - 2] * k + ox - x0, qy = p->points[2 * i - 1] * k + oy - y0;
			double xy[8] = { qx, qy - r, px, py - r, px, py + r, qx, qy + r };
			double xz[8] = { qx - r / 3, qy, px - r / 3, py, px + r / 3, py, qx + r / 3, qy };

			polygon(mask, xy, 4, 1);
			polygon(mask, xz, 4, 1);
		}
	}
	canvas_fill(mask, 0xffffffff);
	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++) {
			unsigned cov = canvas_get(mask, x - x0, y - y0) >> 24, c;
			uint32_t *d = &cv->pixels[(size_t)y * cv->width + (size_t)x], out;

			if (cov == 0)
				continue;
			out = *d & 0xff000000u;
			for (c = 0; c < 3; c++) {
				unsigned v = (*d >> (8 * c)) & 0xff, ink = (p->color >> (8 * c)) & 0xff;
				unsigned f = 255 * (255 - cov) + cov * ink;	/* 255 * the factor */

				out |= (uint32_t)((v * f + 255 * 127) / (255 * 255)) << (8 * c);
			}
			*d = out;
		}
	canvas_destroy(mask);
}

/* a numbered disc, the number in the contrasting color */
static void drawStep(Canvas *cv, const Paint *p, double k, double ox, double oy, WMScreen *scr)
{
	double cx = p->x1 * k + ox, cy = p->y1 * k + oy, r = fmax(6, p->size * k / 2);
	char n[16];

	disc(cv, cx, cy, r);
	canvas_fill(cv, p->color | 0xff000000u);
	if (scr) {
		WMFont *font = paint_font(scr, p->font, (int)(r * 1.15 + 0.5));
		WMPainter *painter = WMCreateImagePainter(scr, cv->pixels, cv->width, cv->height, cv->width, 1.0);
		WMColor *ink = wmColor(scr, contrastOf(p->color | 0xff000000u));
		int len, w, h;

		snprintf(n, sizeof(n), "%d", p->number > 0 ? p->number : 1);
		len = (int)strlen(n);
		w = WMWidthOfString(font, n, len);
		h = (int)WMFontHeight(font);
		WMPaintString(painter, font, ink, (int)(cx - w / 2.0 + 0.5), (int)(cy - h / 2.0 + 0.5), n, len);
		WMReleaseColor(ink);
		WMDestroyPainter(painter);
	}
}

void paint_bounds(const Paint *p, WMScreen *scr, double *x0, double *y0, double *x1, double *y1)
{
	double r = p->size / 2, w, h;
	int i;

	*x0 = fmin(p->x0, p->x1);
	*y0 = fmin(p->y0, p->y1);
	*x1 = fmax(p->x0, p->x1);
	*y1 = fmax(p->y0, p->y1);
	switch (p->tool) {
	case TOOL_BRUSH:
	case TOOL_HIGHLIGHT:
		for (i = 0; i < p->npoints; i++) {
			*x0 = fmin(*x0, p->points[2 * i]);
			*y0 = fmin(*y0, p->points[2 * i + 1]);
			*x1 = fmax(*x1, p->points[2 * i]);
			*y1 = fmax(*y1, p->points[2 * i + 1]);
		}
		break;
	case TOOL_TEXT:
		textBox(p, scr, 1, &w, &h);
		*x0 = p->x0;
		*y0 = p->y0;
		*x1 = p->x0 + w;
		*y1 = p->y0 + h;
		return;
	case TOOL_STEP:
		r = fmax(6, p->size / 2);
		*x0 = *x1 = p->x1;
		*y0 = *y1 = p->y1;
		break;
	case TOOL_ARROW:
		r = fmax(r * 6, 10) * 0.55;
		break;
	case TOOL_BLUR:
	case TOOL_PIXELATE:
	case TOOL_CROP:
		return;	/* the box itself */
	default:
		break;
	}
	*x0 -= r;
	*y0 -= r;
	*x1 += r;
	*y1 += r;
}

/* the distance from (x, y) to the segment (ax, ay)-(bx, by) */
static double segmentDistance(double x, double y, double ax, double ay, double bx, double by)
{
	double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy, t = 0;

	if (len2 > 0)
		t = fmax(0, fmin(1, ((x - ax) * dx + (y - ay) * dy) / len2));
	dx = ax + t * dx - x;
	dy = ay + t * dy - y;
	return sqrt(dx * dx + dy * dy);
}

/* (x, y) on what the paint draws: its line, not the empty inside of an outline */
static int hits(const Paint *p, WMScreen *scr, double x, double y, double slack)
{
	double x0, y0, x1, y1, r = p->size / 2 + slack;
	int i;

	paint_bounds(p, scr, &x0, &y0, &x1, &y1);
	if (x < x0 - slack || x > x1 + slack || y < y0 - slack || y > y1 + slack)
		return 0;
	switch (p->tool) {
	case TOOL_BRUSH:
	case TOOL_HIGHLIGHT:
		for (i = 0; i < p->npoints; i++)
			if (segmentDistance(x, y, p->points[2 * (i > 0 ? i - 1 : 0)], p->points[2 * (i > 0 ? i - 1 : 0) + 1],
					    p->points[2 * i], p->points[2 * i + 1]) <= r)
				return 1;
		return 0;
	case TOOL_LINE:
	case TOOL_ARROW:
		return segmentDistance(x, y, p->x0, p->y0, p->x1, p->y1) <= fmax(r, slack * 2);
	case TOOL_RECTANGLE:
		if (p->fill)
			return 1;
		x0 = fmin(p->x0, p->x1);
		y0 = fmin(p->y0, p->y1);
		x1 = fmax(p->x0, p->x1);
		y1 = fmax(p->y0, p->y1);
		return fabs(x - x0) <= r || fabs(x - x1) <= r || fabs(y - y0) <= r || fabs(y - y1) <= r;
	case TOOL_ELLIPSE: {
		double cx = (p->x0 + p->x1) / 2, cy = (p->y0 + p->y1) / 2;
		double rx = fabs(p->x1 - p->x0) / 2, ry = fabs(p->y1 - p->y0) / 2, d;

		if (rx < 1 || ry < 1)
			return 1;
		d = sqrt((x - cx) * (x - cx) / (rx * rx) + (y - cy) * (y - cy) / (ry * ry));
		return p->fill ? d <= 1 + r / fmin(rx, ry) : fabs(d - 1) * fmin(rx, ry) <= r;
	}
	default:
		return 1;	/* texts, steps, blurs and pixelations: their box */
	}
}

int paint_doc_hit(PaintDoc *doc, WMScreen *scr, double x, double y, double slack)
{
	int i;

	for (i = doc->count - 1; i >= 0; i--)
		if (doc->paints[i]->tool != TOOL_CROP && hits(doc->paints[i], scr, x, y, slack))
			return i;
	return -1;
}

/* --- one paint --------------------------------------------------------------------- */

void paint_draw(Canvas *cv, const Paint *p, double k, double ox, double oy, WMScreen *scr)
{
	double x0 = p->x0 * k + ox, y0 = p->y0 * k + oy, x1 = p->x1 * k + ox, y1 = p->y1 * k + oy;
	double r = fmax(0.5, p->size * k / 2), lx = fmin(x0, x1), ly = fmin(y0, y1), hx = fmax(x0, x1),
	       hy = fmax(y0, y1);
	int i;

	switch (p->tool) {
	case TOOL_BRUSH:
		for (i = 0; i < p->npoints; i++) {
			double px = p->points[2 * i] * k + ox, py = p->points[2 * i + 1] * k + oy;

			disc(cv, px, py, r);
			if (i > 0)
				quad(cv, p->points[2 * i - 2] * k + ox, p->points[2 * i - 1] * k + oy, px, py, r);
		}
		canvas_fill(cv, p->color);
		break;
	case TOOL_LINE:
		quad(cv, x0, y0, x1, y1, r);
		disc(cv, x0, y0, r);
		disc(cv, x1, y1, r);
		canvas_fill(cv, p->color);
		break;
	case TOOL_ARROW: {
		double dx = x1 - x0, dy = y1 - y0, len = sqrt(dx * dx + dy * dy);
		double head = fmax(r * 6, 10 * k), ux, uy, bx, by, xy[6];

		if (len < 1e-6)
			break;
		head = fmin(head, len);
		ux = dx / len;
		uy = dy / len;
		bx = x1 - ux * head;	/* the base of the head */
		by = y1 - uy * head;
		quad(cv, x0, y0, bx + ux * r, by + uy * r, r);
		disc(cv, x0, y0, r);
		xy[0] = x1;
		xy[1] = y1;
		xy[2] = bx - uy * head * 0.55;
		xy[3] = by + ux * head * 0.55;
		xy[4] = bx + uy * head * 0.55;
		xy[5] = by - ux * head * 0.55;
		polygon(cv, xy, 3, 1);
		canvas_fill(cv, p->color);
		break;
	}
	case TOOL_RECTANGLE:
		if (p->fill) {
			rectContour(cv, lx, ly, hx, hy, 1);
		} else {
			/* the line centered on the edges, the inside cut out */
			rectContour(cv, lx - r, ly - r, hx + r, hy + r, 1);
			rectContour(cv, lx + r, ly + r, hx - r, hy - r, 0);
		}
		canvas_fill(cv, p->color);
		break;
	case TOOL_ELLIPSE: {
		double cx = (lx + hx) / 2, cy = (ly + hy) / 2, rx = (hx - lx) / 2, ry = (hy - ly) / 2;

		if (p->fill) {
			ellipseContour(cv, cx, cy, rx, ry, 1);
		} else {
			ellipseContour(cv, cx, cy, rx + r, ry + r, 1);
			ellipseContour(cv, cx, cy, rx - r, ry - r, 0);
		}
		canvas_fill(cv, p->color);
		break;
	}
	case TOOL_BLUR:
		paint_blur(cv->pixels, (int)cv->width, (int)cv->height, (int)floor(lx), (int)floor(ly), (int)ceil(hx),
			   (int)ceil(hy), (int)fmax(1, p->size * k));
		break;
	case TOOL_PIXELATE:
		paint_pixelate(cv->pixels, (int)cv->width, (int)cv->height, (int)floor(lx), (int)floor(ly), (int)ceil(hx),
			       (int)ceil(hy), (int)fmax(2, p->size * k + 0.5));
		break;
	case TOOL_HIGHLIGHT:
		drawHighlight(cv, p, k, ox, oy, r);
		break;
	case TOOL_STEP:
		drawStep(cv, p, k, ox, oy, scr);
		break;
	case TOOL_TEXT:
		drawText(cv, p, k, ox, oy, scr);
		break;
	case TOOL_CROP:
	case TOOL_SELECT:
	case TOOL_COUNT:
		break;	/* the crop cuts the image saved; the editor shows it */
	}
}

/* --- the whole image ---------------------------------------------------------------- */

Canvas *paint_doc_render(PaintDoc *doc, WMScreen *scr)
{
	int i, step;

	if (doc->rendered)
		return doc->rendered;
	doc->rendered = paint_canvas_from_image(doc->base);
	if (doc->rendered == NULL)
		return NULL;
	for (i = 0, step = 0; i < doc->count; i++) {
		if (doc->paints[i]->tool == TOOL_STEP)
			doc->paints[i]->number = ++step;	/* an undone step renumbers the others */
		if (i != doc->hide)
			paint_draw(doc->rendered, doc->paints[i], 1, 0, 0, scr);
	}
	return doc->rendered;
}

RImage *paint_doc_image(PaintDoc *doc, WMScreen *scr)
{
	Canvas *cv = paint_doc_render(doc, scr);
	RImage *all, *part;
	int x, y, w, h;

	if (cv == NULL)
		return NULL;
	all = paint_image_from_canvas(cv);
	if (all == NULL || !paint_doc_crop(doc, &x, &y, &w, &h))
		return all;
	part = RGetSubImage(all, x, y, (unsigned)w, (unsigned)h);
	RReleaseImage(all);
	return part;
}
