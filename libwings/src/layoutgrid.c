/*
 * layoutgrid.c -- a grid: widgets in rows and columns
 *
 * The layout manager of a grid box (WMCreateGridBox). It knows only the
 * views it places and the grid they are in (W_GridSpec), never the box.
 *
 * Each widget takes the next free cell, row by row, or the one it was
 * given (WMSetLayoutCell), spanning columns and rows. A column is as wide
 * as the widest of its widgets, a row as tall as the tallest at the width
 * its columns give it (a text that wraps); a widget spanning several gets
 * what it lacks shared among them. The room left goes to the columns and
 * the rows holding a widget that expands that way; with less room than
 * they need, those give it back in proportion to their size. A homogeneous
 * grid shares the room alike. Columns and rows where nothing shows take
 * no room and no spacing.
 *
 * In its cell a widget fills or takes its own size (WMSetLayoutAlign); by
 * default at the left, centered up and down, as in a row of a form.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

typedef struct {
	W_View *view;
	int col, row, cspan, rspan;
	Bool shown;
} Cell;

typedef struct {
	const W_GridSpec *spec;
	Cell *cells;
	int count, cols, rows;
} Grid;

static Bool shownIn(W_View *v)
{
	return v->layout.spacer || v->layout.sized || v->flags.mapped;
}

static int needWidth(W_View *v)
{
	if (v->layout.sized & 1u)
		return v->layout.size[0];
	return (int)W_LayoutChildPreferred(v).width;
}

/* its height at this width (<= 0: its preferred height) */
static int needHeight(W_View *v, int width)
{
	int h;

	if (v->layout.sized & 2u)
		return v->layout.size[1];
	if (width > 0 && !(v->layout.sized & 1u) && !v->layout.spacer && v->self && W_WidgetMeasures(v->self) &&
	    (h = W_PreferredHeightForWidth(v->self, width)) >= 0)
		return h;
	return (int)W_LayoutChildPreferred(v).height;
}

/* --- the cells -------------------------------------------------------------------------------- */

static Bool isFree(unsigned char *taken, int rows, int cols, int col, int row, int cspan, int rspan)
{
	int r, c;

	for (r = row; r < row + rspan; r++)
		for (c = col; c < col + cspan; c++)
			if (r < rows && taken[r * cols + c])
				return False;
	return True;
}

/* the cells of the widgets: the one given, or the next free one row by row */
static void place(Grid *g, WMArray *children)
{
	int n = WMGetArrayItemCount(children), i, cursor = 0, cap = 0, rows = 0;
	unsigned char *taken = NULL;

	g->cols = WMAX(1, g->spec->columns);
	g->cells = wmalloc(sizeof(Cell) * (size_t)WMAX(1, n));
	g->count = 0;
	for (i = 0; i < n; i++) {
		W_View *v = WMGetFromArray(children, i);
		Cell *c = &g->cells[g->count];
		int need;

		if (v->flags.dead)
			continue;
		c->view = v;
		c->cspan = WMIN(g->cols, WMAX(1, v->layout.span[0]));
		c->rspan = WMAX(1, v->layout.span[1]);
		c->shown = shownIn(v);
		if (v->layout.cellSet) {
			c->col = WMIN(WMAX(0, v->layout.cell[0]), g->cols - c->cspan);
			c->row = WMAX(0, v->layout.cell[1]);
		} else {
			for (;; cursor++) {
				c->col = cursor % g->cols;
				c->row = cursor / g->cols;
				if (c->col + c->cspan <= g->cols &&
				    isFree(taken, rows, g->cols, c->col, c->row, c->cspan, c->rspan))
					break;
			}
			cursor += c->cspan;
		}
		need = c->row + c->rspan;
		if (need > cap) {
			int old = cap;

			cap = WMAX(need, 2 * cap);
			taken = wrealloc(taken, (size_t)(cap * g->cols));
			memset(taken + old * g->cols, 0, (size_t)((cap - old) * g->cols));
		}
		rows = WMAX(rows, need);
		{
			int r, k;

			for (r = c->row; r < c->row + c->rspan; r++)
				for (k = c->col; k < c->col + c->cspan; k++)
					taken[r * g->cols + k] = 1;
		}
		g->count++;
	}
	g->rows = rows;
	wfree(taken);
}

/* --- the sizes of the columns and the rows ----------------------------------------------------- */

/* the tracks (columns: axis 0, rows: 1) where something shows, and the ones that expand */
static void marks(Grid *g, int axis, unsigned char *used, unsigned char *expand)
{
	int i, k, n = axis == 0 ? g->cols : g->rows;

	memset(used, 0, (size_t)n);
	memset(expand, 0, (size_t)n);
	for (i = 0; i < g->count; i++) {
		Cell *c = &g->cells[i];
		int start = axis == 0 ? c->col : c->row, span = axis == 0 ? c->cspan : c->rspan;

		if (!c->shown)
			continue;
		for (k = start; k < start + span; k++) {
			used[k] = 1;
			if (c->view->layout.expand & (1u << axis))
				expand[k] = 1;
		}
	}
}

static int gaps(const unsigned char *used, int n, int spacing)
{
	int k, count = 0;

	for (k = 0; k < n; k++)
		count += used[k];
	return count > 1 ? (count - 1) * spacing : 0;
}

/* the space a cell has over its tracks, the spacing between the ones used included */
static int spanned(const int *sizes, const unsigned char *used, int start, int span, int spacing)
{
	int k, total = 0, count = 0;

	for (k = start; k < start + span; k++) {
		if (!used[k])
			continue;
		total += sizes[k];
		count++;
	}
	return total + (count > 1 ? (count - 1) * spacing : 0);
}

/*
 * What each track needs: the widgets in it alone, then the ones spanning
 * several, what they lack shared among their tracks. Rows measure their
 * widgets at the width their columns give them (colSizes; NULL: preferred).
 */
static void needs(Grid *g, int axis, const unsigned char *used, const int *colSizes, const unsigned char *colUsed,
		  int *sizes)
{
	int i, k, n = axis == 0 ? g->cols : g->rows, spacing = g->spec->spacing, largest = 0, pass;

	memset(sizes, 0, sizeof(int) * (size_t)n);
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < g->count; i++) {
			Cell *c = &g->cells[i];
			int start = axis == 0 ? c->col : c->row, span = axis == 0 ? c->cspan : c->rspan, need, have, k2;

			if (!c->shown || (pass == 0) != (span == 1))
				continue;
			if (axis == 0)
				need = needWidth(c->view);
			else
				need = needHeight(c->view, colSizes ? spanned(colSizes, colUsed, c->col, c->cspan, spacing) : 0);
			have = spanned(sizes, used, start, span, spacing);
			if (need <= have)
				continue;
			for (k2 = 0, k = start; k < start + span; k++)
				k2 += used[k];
			if (k2 > 0) {
				int each = (need - have) / k2, rest = (need - have) % k2;

				for (k = start; k < start + span; k++)
					if (used[k])
						sizes[k] += each + (rest-- > 0 ? 1 : 0);
			}
		}
	}
	if (g->spec->homogeneous) {
		for (k = 0; k < n; k++)
			if (used[k])
				largest = WMAX(largest, sizes[k]);
		for (k = 0; k < n; k++)
			sizes[k] = used[k] ? largest : 0;
	}
}

/* the tracks in `total` (the room inside the grid): their needs, the rest to the ones that expand */
static void share(int *sizes, int n, const unsigned char *used, const unsigned char *expand, int total, int spacing,
		  Bool homogeneous)
{
	int k, room = total - gaps(used, n, spacing), count = 0, sum = 0, flexible = 0, extra;

	for (k = 0; k < n; k++) {
		if (!used[k])
			continue;
		count++;
		sum += sizes[k];
		if (expand[k]) {
			flexible += sizes[k];
		}
	}
	if (count == 0)
		return;
	if (homogeneous) {
		int each = room / count, rest = room % count;

		for (k = 0; k < n; k++)
			if (used[k])
				sizes[k] = WMAX(1, each + (rest-- > 0 ? 1 : 0));
		return;
	}
	extra = room - sum;
	if (extra > 0) {
		int growing = 0, each, rest;

		for (k = 0; k < n; k++)
			growing += used[k] && expand[k];
		if (growing == 0)
			return;
		each = extra / growing;
		rest = extra % growing;
		for (k = 0; k < n; k++)
			if (used[k] && expand[k])
				sizes[k] += each + (rest-- > 0 ? 1 : 0);
	} else if (extra < 0 && flexible > 0) {
		int deficit = WMIN(-extra, flexible - 1), taken = 0, last = -1, cut;

		for (k = 0; k < n; k++) {
			if (!used[k] || !expand[k] || sizes[k] <= 0)
				continue;
			cut = (int)((long)deficit * sizes[k] / flexible);
			sizes[k] -= cut;
			taken += cut;
			last = k;
		}
		if (last >= 0)
			sizes[last] = WMAX(1, sizes[last] - (deficit - taken));
	}
}

/* the columns at this inner width and the rows at those columns; the total height returned */
static int lay(Grid *g, int innerWidth, int *colSizes, int *rowSizes, unsigned char *colUsed, unsigned char *rowUsed)
{
	unsigned char *colExpand = wmalloc((size_t)g->cols), *rowExpand = wmalloc((size_t)WMAX(1, g->rows));
	int k, height = 0;

	marks(g, 0, colUsed, colExpand);
	marks(g, 1, rowUsed, rowExpand);
	needs(g, 0, colUsed, NULL, NULL, colSizes);
	if (innerWidth >= 0)
		share(colSizes, g->cols, colUsed, colExpand, innerWidth, g->spec->spacing, g->spec->homogeneous);
	needs(g, 1, rowUsed, innerWidth >= 0 ? colSizes : NULL, colUsed, rowSizes);
	for (k = 0; k < g->rows; k++)
		height += rowUsed[k] ? rowSizes[k] : 0;
	wfree(colExpand);
	wfree(rowExpand);
	return height + gaps(rowUsed, g->rows, g->spec->spacing);
}

typedef struct {
	Grid g;
	int *colSizes, *rowSizes;
	unsigned char *colUsed, *rowUsed;
} Layout;

static void begin(Layout *l, WMArray *children, const W_GridSpec *spec)
{
	l->g.spec = spec;
	place(&l->g, children);
	l->colSizes = wmalloc(sizeof(int) * (size_t)l->g.cols);
	l->rowSizes = wmalloc(sizeof(int) * (size_t)WMAX(1, l->g.rows));
	l->colUsed = wmalloc((size_t)l->g.cols);
	l->rowUsed = wmalloc((size_t)WMAX(1, l->g.rows));
}

static void end(Layout *l)
{
	wfree(l->g.cells);
	wfree(l->colSizes);
	wfree(l->rowSizes);
	wfree(l->colUsed);
	wfree(l->rowUsed);
}

WMSize W_GridPreferredSize(WMArray *children, const W_GridSpec *spec)
{
	Layout l;
	WMSize size;
	int k, width = 0, height;

	begin(&l, children, spec);
	height = lay(&l.g, -1, l.colSizes, l.rowSizes, l.colUsed, l.rowUsed);
	for (k = 0; k < l.g.cols; k++)
		width += l.colUsed[k] ? l.colSizes[k] : 0;
	width += gaps(l.colUsed, l.g.cols, spec->spacing);
	size.width = (unsigned)WMAX(1, width + 2 * spec->border);
	size.height = (unsigned)WMAX(1, height + 2 * spec->border);
	end(&l);
	return size;
}

int W_GridHeightForWidth(WMArray *children, const W_GridSpec *spec, int width)
{
	Layout l;
	int height;

	begin(&l, children, spec);
	height = lay(&l.g, WMAX(1, width - 2 * spec->border), l.colSizes, l.rowSizes, l.colUsed, l.rowUsed);
	end(&l);
	return height + 2 * spec->border;
}

static int trackStart(const int *sizes, const unsigned char *used, int index, int border, int spacing)
{
	int k, pos = border;

	for (k = 0; k < index; k++)
		if (used[k])
			pos += sizes[k] + spacing;
	return pos;
}

/* its own size in the cell, or the whole cell, where the alignment puts it */
static void alignIn(int align, Bool across, int room, int want, int *pos, int *size)
{
	if (align == WMLayoutAlignFill || want <= 0 || want >= room) {
		*size = room;
		return;
	}
	if (align == WMLayoutAlignDefault)
		align = across ? WMLayoutAlignCenter : WMLayoutAlignStart;
	*size = want;
	if (align == WMLayoutAlignCenter)
		*pos += (room - want) / 2;
	else if (align == WMLayoutAlignEnd)
		*pos += room - want;
}

void W_GridArrange(W_View *container, WMArray *children, const W_GridSpec *spec)
{
	Layout l;
	int i, b = spec->border, sp = spec->spacing;
	int innerW = (int)container->size.width - 2 * b, innerH = (int)container->size.height - 2 * b;
	unsigned char *rowExpand;

	begin(&l, children, spec);
	lay(&l.g, innerW, l.colSizes, l.rowSizes, l.colUsed, l.rowUsed);
	rowExpand = wmalloc((size_t)WMAX(1, l.g.rows));
	marks(&l.g, 1, l.rowUsed, rowExpand);
	share(l.rowSizes, l.g.rows, l.rowUsed, rowExpand, innerH, sp, spec->homogeneous);
	wfree(rowExpand);
	for (i = 0; i < l.g.count; i++) {
		Cell *c = &l.g.cells[i];
		W_View *v = c->view;
		int x, y, w, h, cw, ch;

		if (!c->shown || v->layout.spacer)
			continue;
		x = trackStart(l.colSizes, l.colUsed, c->col, b, sp);
		y = trackStart(l.rowSizes, l.rowUsed, c->row, b, sp);
		cw = spanned(l.colSizes, l.colUsed, c->col, c->cspan, sp);
		ch = spanned(l.rowSizes, l.rowUsed, c->row, c->rspan, sp);
		alignIn(v->layout.align[0], False, cw, needWidth(v), &x, &w);
		alignIn(v->layout.align[1], True, ch, needHeight(v, w), &y, &h);
		W_MoveView(v, x, y);
		W_ResizeView(v, (unsigned)WMAX(1, w), (unsigned)WMAX(1, h));
	}
	end(&l);
}
