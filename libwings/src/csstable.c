/*
 * csstable.c -- the layout of tables
 *
 * The grid of a table box (CSS 2.1, 17.2, 17.5; the slots of the HTML
 * Standard's table model, 4.9.12): its rows in order, each cell in the
 * first free slot of its row, taking as many columns and rows as its
 * colspan and rowspan say (rowspan not past its row group); as many
 * columns as the cells and the column groups and columns take.
 *
 * Column widths by the fixed table layout (17.5.2.1: the columns' and
 * the first row's widths, the rest shared equally) or the automatic one
 * (17.5.2.2, made precise by CSS Tables 3: each column's minimum and the
 * width it asks from its cells, spanning cells spread over theirs, the
 * widths given as percentages of the table's; the table's width shared
 * among the columns by the guesses of Tables 3, 3.9.4). The table's
 * width from them, its own and its containing block's (17.5.2).
 *
 * Each cell laid out at the width of its columns; row heights from their
 * cells (17.5.3), a spanning cell's spread over its rows, the table's
 * height over all of them; cells aligned on their row's baseline, at its
 * top, middle or bottom (17.5.4). Rows and columns of visibility:
 * collapse take no room (17.5.5).
 *
 * Borders separated by border-spacing (17.6.1), or collapsing (17.6.2):
 * along each grid line the runs where one border wins by the rules of
 * 17.6.2.1 (hidden over all, then the widest, then by style, then cell,
 * row, row group, column, column group, table, then the one further to
 * the start and the top), each cell taking half of the widest border on
 * each side, the table half of its outer ones.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "htmlstyleP.h"

#include "webbaseP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the spans the HTML Standard allows: colspan up to 1000, rowspan up to 65534 (4.9.11), span up to 1000 (4.9.3) */
#define MAX_COLSPAN 1000
#define MAX_ROWSPAN 65534
#define MAX_SPAN 1000
/* the columns a table may have: no document has as many, and each takes memory; a hostile table's cells past them
 * take no slot */
#define MAX_COLUMNS 100000
/* a percentage as a share */
#define PERCENT 100.0

/* ------------------------------------------------------------------ */
/* Computed values                                                    */
/* ------------------------------------------------------------------ */

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

/* the one value of a property, white space left out; NULL when it holds none or more */
static const W_CSSValue *valueOf(const W_CSSStyle *style, W_CSSLayoutProperty property)
{
	const W_CSSValueList *list = W_CSSLayoutValue(style, property);
	const W_CSSValue *one = NULL;

	for (int i = 0; i < list->count; i++) {
		if (list->items[i].type == W_CSSWhitespace)
			continue;
		if (one)
			return NULL;
		one = &list->items[i];
	}
	return one;
}

enum { SizeAuto, SizeLength, SizePercentage };

/* a width or height property: a length in px, a percentage, or auto (and anything a table cannot resolve) */
static int sizeOf(const W_CSSBox *box, W_CSSLayoutProperty property, double *value)
{
	const W_CSSValue *v;

	*value = 0;
	if (box == NULL || box->node == NULL || (v = valueOf(box->style, property)) == NULL)
		return SizeAuto;
	if (v->type == W_CSSPercentage) {
		*value = v->number;
		return v->number > 0 ? SizePercentage : SizeAuto;
	}
	if (v->type == W_CSSDimension || v->type == W_CSSNumber) {
		int isAuto;

		*value = W_CSSLayoutLength(box->style, property, 0, &isAuto);
		return isAuto ? SizeAuto : SizeLength;
	}
	return SizeAuto;
}

static int borderBoxSizing(const W_CSSBox *box)
{
	return box->node && identIs(box->style, W_CSSP_BoxSizing, "border-box");
}

static double horizontalEdges(const W_CSSBox *box)
{
	return box->border[W_CSSLeft] + box->border[W_CSSRight] + box->padding[W_CSSLeft] + box->padding[W_CSSRight];
}

static double verticalEdges(const W_CSSBox *box)
{
	return box->border[W_CSSTop] + box->border[W_CSSBottom] + box->padding[W_CSSTop] + box->padding[W_CSSBottom];
}

/* a row or column of visibility: collapse (17.5.5) */
static int collapsed(const W_CSSBox *box)
{
	return box && box->node && identIs(box->style, W_CSSP_Visibility, "collapse");
}

static int columnCollapsed(const W_CSSTable *t, int c)
{
	return collapsed(t->columns[c]) || (t->columns[c] == NULL && collapsed(t->columnGroups[c]));
}

/* ------------------------------------------------------------------ */
/* The grid                                                           */
/* ------------------------------------------------------------------ */

/* an HTML span attribute: 1 when absent or not a number; 0 only when zeroKept (rowspan: to the group's end) */
static long spanOf(const W_DomNode *node, const char *name, long max, int zeroKept)
{
	const char *text = node ? W_DomAttributeValue(node, name) : NULL;
	long n;

	if (text == NULL || !W_HTMLParseNonNegativeInteger(text, &n))
		return 1;
	if (n == 0)
		return zeroKept ? 0 : 1;
	return n > max ? max : n;
}

static long columnSpanOf(const W_CSSBox *box)
{
	return W_DomIsHTML(box->node, "col") || W_DomIsHTML(box->node, "colgroup") ? spanOf(box->node, "span", MAX_SPAN, 0)
	    : 1;
}

static int isCellElement(const W_DomNode *node)
{
	return W_DomIsHTML(node, "td") || W_DomIsHTML(node, "th");
}

/* the columns of the column groups and columns: each its column and group; how many, up to MAX_COLUMNS */
static int placeColumns(W_CSSTable *t, int assign)
{
	int c = 0;

	for (W_CSSBox *b = t->columnBoxes->first; b && c < MAX_COLUMNS; b = b->next) {
		W_CSSBox *group = b->tablePart == W_CSSTableColumnGroup ? b : NULL;

		if (group && group->first) {
			for (W_CSSBox *col = group->first; col && c < MAX_COLUMNS; col = col->next)
				for (long k = columnSpanOf(col); k > 0 && c < MAX_COLUMNS; k--, c++)
					if (assign)
						t->columns[c] = col, t->columnGroups[c] = group;
		} else
			for (long k = columnSpanOf(b); k > 0 && c < MAX_COLUMNS; k--, c++)
				if (assign) {
					t->columns[c] = group ? NULL : b;
					t->columnGroups[c] = group;
				}
	}
	return c;
}

static void *grow(void *items, int count, size_t size)
{
	if (count == 0 || (count & (count - 1)) == 0)
		items = SX_Realloc(items, size * (count ? count * 2 : 4));
	return items;
}

/*
 * The slots (HTML Standard, 4.9.12.1): the rows of each group in order,
 * each cell in its row's first slot no cell above takes; a column taken
 * from above is skipped by the span of the cell that takes it
 */
static void placeCells(W_CSSTable *t)
{
	int *busyUntil = NULL, *busyNext = NULL, slots = 0, gridColumns = 0;

	for (W_CSSBox *group = t->box->first; group; group = group->next) {
		int groupStart = t->rowCount, groupEnd = groupStart;

		for (W_CSSBox *row = group->first; row; row = row->next)
			groupEnd++;
		for (W_CSSBox *row = group->first; row; row = row->next) {
			int r = t->rowCount, column = 0;

			t->rows = grow(t->rows, t->rowCount, sizeof(W_CSSBox *));
			t->rows[t->rowCount++] = row;
			row->table = t;
			row->tableIndex = r;
			for (W_CSSBox *cell = row->first; cell; cell = cell->next) {
				long columnSpan = 1, rowSpan = 1;
				W_CSSGridCell *g;

				while (column < slots && busyUntil[column] > r)
					column = busyNext[column];
				if (column >= MAX_COLUMNS)
					continue;
				if (isCellElement(cell->node)) {
					columnSpan = spanOf(cell->node, "colspan", MAX_COLSPAN, 0);
					rowSpan = spanOf(cell->node, "rowspan", MAX_ROWSPAN, 1);
				}
				if (rowSpan == 0 || rowSpan > groupEnd - r)
					rowSpan = groupEnd - r;
				if (columnSpan > MAX_COLUMNS - column)
					columnSpan = MAX_COLUMNS - column;
				if (column + columnSpan > slots) {
					int more = (int)(column + columnSpan);

					busyUntil = SX_Realloc(busyUntil, sizeof(int) * more);
					busyNext = SX_Realloc(busyNext, sizeof(int) * more);
					for (int k = slots; k < more; k++)
						busyUntil[k] = 0, busyNext[k] = k + 1;
					slots = more;
				}
				for (int k = column; k < column + columnSpan; k++) {
					busyUntil[k] = r + (int)rowSpan;
					busyNext[k] = column + (int)columnSpan;
				}
				t->cells = grow(t->cells, t->cellCount, sizeof(W_CSSGridCell));
				g = &t->cells[t->cellCount];
				memset(g, 0, sizeof(*g));
				g->box = cell;
				g->row = r;
				g->column = column;
				g->rowSpan = (int)rowSpan;
				g->columnSpan = (int)columnSpan;
				cell->table = t;
				cell->tableIndex = t->cellCount++;
				column += (int)columnSpan;
				if (column > gridColumns)
					gridColumns = column;
			}
		}
	}
	SX_Free(busyUntil);
	SX_Free(busyNext);
	t->columnCount = gridColumns;
}

/* ------------------------------------------------------------------ */
/* Collapsing borders (17.6.2)                                        */
/* ------------------------------------------------------------------ */

static const W_CSSLayoutProperty borderStyles[4] = { W_CSSP_BorderTopStyle, W_CSSP_BorderRightStyle,
	W_CSSP_BorderBottomStyle, W_CSSP_BorderLeftStyle };
static const W_CSSLayoutProperty borderWidths[4] = { W_CSSP_BorderTopWidth, W_CSSP_BorderRightWidth,
	W_CSSP_BorderBottomWidth, W_CSSP_BorderLeftWidth };

/* the boxes a border may come from, the later winning a tie (17.6.2.1, 4) */
enum { FromTable, FromColumnGroup, FromColumn, FromRowGroup, FromRow, FromCell };

typedef struct {
	double width;
	int rank;			/* its style's place in the order of 17.6.2.1, 3 */
	int from;
	int hidden;			/* some border here is hidden: none is drawn */
	const W_CSSStyle *style;
	int side;
} Border;

static int styleRank(const char *style)
{
	/* the weakest first */
	static const char *const ranks[] = { "inset", "groove", "outset", "ridge", "dotted", "dashed", "solid", "double" };

	for (int i = 0; i < (int)(sizeof(ranks) / sizeof(ranks[0])); i++)
		if (strcasecmp(style, ranks[i]) == 0)
			return i + 1;
	return 0;
}

/* a box's border on a side against the one winning so far: kept when it is better, the first one a tie */
static void consider(Border *best, const W_CSSBox *box, int side, int from)
{
	const char *style;
	double width;
	int rank;

	if (box == NULL || box->node == NULL || (style = W_CSSLayoutIdent(box->style, borderStyles[side])) == NULL)
		return;
	if (strcasecmp(style, "hidden") == 0) {
		best->hidden = 1;
		return;
	}
	if ((rank = styleRank(style)) == 0)
		return;
	width = W_CSSLayoutLength(box->style, borderWidths[side], 0, NULL);
	if (width <= 0)
		return;
	if (best->style == NULL || width > best->width
	    || (width == best->width && (rank > best->rank || (rank == best->rank && from > best->from)))) {
		best->width = width;
		best->rank = rank;
		best->from = from;
		best->style = box->style;
		best->side = side;
	}
}

static int firstOfGroup(const W_CSSTable *t, int r)
{
	return r == 0 || t->rows[r]->parent != t->rows[r - 1]->parent;
}

static int columnStarts(W_CSSBox *const *boxes, int c)
{
	return boxes[c] && (c == 0 || boxes[c - 1] != boxes[c]);
}

static int columnEnds(W_CSSBox *const *boxes, int c, int count)
{
	return boxes[c] && (c == count - 1 || boxes[c + 1] != boxes[c]);
}

/* the border on row line r over column c: the cell above and below (NULL none) and what else meets there */
static Border rowLineBorder(const W_CSSTable *t, int r, int c, const W_CSSBox *above, const W_CSSBox *below)
{
	Border b;
	int rows = t->rowCount;

	memset(&b, 0, sizeof(b));
	consider(&b, above, W_CSSBottom, FromCell);
	consider(&b, below, W_CSSTop, FromCell);
	if (r > 0)
		consider(&b, t->rows[r - 1], W_CSSBottom, FromRow);
	if (r < rows)
		consider(&b, t->rows[r], W_CSSTop, FromRow);
	if (r > 0 && (r == rows || firstOfGroup(t, r)))
		consider(&b, t->rows[r - 1]->parent, W_CSSBottom, FromRowGroup);
	if (r < rows && firstOfGroup(t, r))
		consider(&b, t->rows[r]->parent, W_CSSTop, FromRowGroup);
	if (r == 0 || r == rows) {
		int side = r == 0 ? W_CSSTop : W_CSSBottom;

		consider(&b, t->columns[c], side, FromColumn);
		consider(&b, t->columnGroups[c], side, FromColumnGroup);
		consider(&b, t->box, side, FromTable);
	}
	return b;
}

/* the border on column line c along row r: the cell before and after it (the start one first) and what else */
static Border columnLineBorder(const W_CSSTable *t, int c, int r, const W_CSSBox *before, const W_CSSBox *after)
{
	Border b;
	int columns = t->columnCount, start = t->rtl ? W_CSSRight : W_CSSLeft, end = t->rtl ? W_CSSLeft : W_CSSRight;

	memset(&b, 0, sizeof(b));
	consider(&b, before, end, FromCell);
	consider(&b, after, start, FromCell);
	if (c == 0 || c == columns) {
		int side = c == 0 ? start : end;

		consider(&b, t->rows[r], side, FromRow);
		consider(&b, t->rows[r]->parent, side, FromRowGroup);
	}
	if (c > 0 && columnEnds(t->columns, c - 1, columns))
		consider(&b, t->columns[c - 1], end, FromColumn);
	if (c < columns && columnStarts(t->columns, c))
		consider(&b, t->columns[c], start, FromColumn);
	if (c > 0 && columnEnds(t->columnGroups, c - 1, columns))
		consider(&b, t->columnGroups[c - 1], end, FromColumnGroup);
	if (c < columns && columnStarts(t->columnGroups, c))
		consider(&b, t->columnGroups[c], start, FromColumnGroup);
	if (c == 0 || c == columns)
		consider(&b, t->box, c == 0 ? start : end, FromTable);
	return b;
}

/* the cells by a key and then a position, for the sweeps along the lines */
typedef struct {
	int key, position, cell;
} CellOrder;

static int compareOrder(const void *a, const void *b)
{
	const CellOrder *x = a, *y = b;

	if (x->key != y->key)
		return x->key < y->key ? -1 : 1;
	if (x->position != y->position)
		return x->position < y->position ? -1 : 1;
	return x->cell < y->cell ? -1 : x->cell > y->cell;
}

/* the cells ordered: by where they start (ends: where they end) across the lines, then along them */
static CellOrder *orderCells(const W_CSSTable *t, int horizontal, int ends)
{
	CellOrder *order = SX_Alloc(sizeof(CellOrder) * (t->cellCount + 1));

	for (int i = 0; i < t->cellCount; i++) {
		const W_CSSGridCell *g = &t->cells[i];

		order[i].key = horizontal ? g->row + (ends ? g->rowSpan : 0) : g->column + (ends ? g->columnSpan : 0);
		order[i].position = horizontal ? g->column : g->row;
		order[i].cell = i;
	}
	qsort(order, t->cellCount, sizeof(CellOrder), compareOrder);
	return order;
}

static void addEdge(W_CSSTable *t, int horizontal, int line, int from, int to, const Border *b)
{
	W_CSSTableEdge *e;

	t->edges = grow(t->edges, t->edgeCount, sizeof(W_CSSTableEdge));
	e = &t->edges[t->edgeCount++];
	e->horizontal = horizontal;
	e->line = line;
	e->from = from;
	e->to = to;
	e->width = b->width;
	e->style = b->style;
	e->side = b->side;
}

/*
 * One grid line: the runs along it where the cells on either side stay
 * the same, each with the border that wins there. Where no cell meets
 * the line nothing is drawn, but along the table's outer edges, split
 * where the columns (rows) there change.
 */
static void sweepLine(W_CSSTable *t, int horizontal, int line, const CellOrder *before, int beforeCount,
		      const CellOrder *after, int afterCount, const int *runEnd)
{
	int length = horizontal ? t->columnCount : t->rowCount;
	int outer = line == 0 || line == (horizontal ? t->rowCount : t->columnCount);
	int i = 0, j = 0, x = 0;

	while (x < length) {
		W_CSSGridCell *a = NULL, *b = NULL;
		int next = length;
		Border border;

		while (i < beforeCount) {
			const W_CSSGridCell *g = &t->cells[before[i].cell];

			if ((horizontal ? g->column + g->columnSpan : g->row + g->rowSpan) > x)
				break;
			i++;
		}
		while (j < afterCount) {
			const W_CSSGridCell *g = &t->cells[after[j].cell];

			if ((horizontal ? g->column + g->columnSpan : g->row + g->rowSpan) > x)
				break;
			j++;
		}
		for (int k = 0; k < 2; k++) {
			const CellOrder *o = k == 0 ? (i < beforeCount ? &before[i] : NULL) : (j < afterCount ? &after[j] : NULL);
			W_CSSGridCell *g;
			int start, end;

			if (o == NULL)
				continue;
			g = &t->cells[o->cell];
			start = horizontal ? g->column : g->row;
			end = start + (horizontal ? g->columnSpan : g->rowSpan);
			if (start <= x) {
				if (k == 0)
					a = g;
				else
					b = g;
				if (end < next)
					next = end;
			} else if (start < next)
				next = start;
		}
		if (a == NULL && b == NULL && !outer) {
			x = next;
			continue;
		}
		if (outer && runEnd[x] < next)
			next = runEnd[x];
		border = horizontal ? rowLineBorder(t, line, x, a ? a->box : NULL, b ? b->box : NULL)
		    : columnLineBorder(t, line, x, a ? a->box : NULL, b ? b->box : NULL);
		if (border.hidden || border.style == NULL)
			border.width = 0;
		else
			addEdge(t, horizontal, line, x, next, &border);
		if (horizontal) {
			if (a)
				a->border[W_CSSBottom] = fmax(a->border[W_CSSBottom], border.width / 2);
			if (b)
				b->border[W_CSSTop] = fmax(b->border[W_CSSTop], border.width / 2);
			t->rowLineWidth[line] = fmax(t->rowLineWidth[line], border.width);
		} else {
			int start = t->rtl ? W_CSSRight : W_CSSLeft, end = t->rtl ? W_CSSLeft : W_CSSRight;

			if (a)
				a->border[end] = fmax(a->border[end], border.width / 2);
			if (b)
				b->border[start] = fmax(b->border[start], border.width / 2);
			/* the table's start and end borders: half of its first row's (17.6.2) */
			if (outer && x == 0)
				t->border[line == 0 ? start : end] = border.width / 2;
		}
		x = next;
	}
}

static void collapseBorders(W_CSSTable *t)
{
	int rows = t->rowCount, columns = t->columnCount;
	CellOrder *orders[4];
	int *runs[2];
	int position[4] = { 0, 0, 0, 0 };

	t->rowLineWidth = SX_Alloc(sizeof(double) * (rows + 1));
	memset(t->rowLineWidth, 0, sizeof(double) * (rows + 1));
	if (rows == 0 || columns == 0) {
		/* no grid: the table's own borders */
		for (int side = 0; side < 4; side++)
			t->border[side] = t->box->node ? W_CSSLayoutLength(t->box->style, borderWidths[side], 0, NULL) : 0;
		return;
	}
	/* along the outer lines: where the columns (column groups) change, each row */
	runs[0] = SX_Alloc(sizeof(int) * columns);
	for (int c = columns - 1; c >= 0; c--)
		runs[0][c] = c + 1 < columns && t->columns[c + 1] == t->columns[c]
		    && t->columnGroups[c + 1] == t->columnGroups[c] ? runs[0][c + 1] : c + 1;
	runs[1] = SX_Alloc(sizeof(int) * rows);
	for (int r = 0; r < rows; r++)
		runs[1][r] = r + 1;
	orders[0] = orderCells(t, 1, 1);
	orders[1] = orderCells(t, 1, 0);
	orders[2] = orderCells(t, 0, 1);
	orders[3] = orderCells(t, 0, 0);
	for (int horizontal = 1; horizontal >= 0; horizontal--) {
		int lines = horizontal ? rows : columns;
		CellOrder *ends = orders[horizontal ? 0 : 2], *starts = orders[horizontal ? 1 : 3];
		int *e = &position[horizontal ? 0 : 2], *s = &position[horizontal ? 1 : 3];

		for (int line = 0; line <= lines; line++) {
			int e0, s0;

			while (*e < t->cellCount && ends[*e].key < line)
				(*e)++;
			e0 = *e;
			while (*e < t->cellCount && ends[*e].key == line)
				(*e)++;
			while (*s < t->cellCount && starts[*s].key < line)
				(*s)++;
			s0 = *s;
			while (*s < t->cellCount && starts[*s].key == line)
				(*s)++;
			sweepLine(t, horizontal, line, ends + e0, *e - e0, starts + s0, *s - s0, runs[horizontal ? 0 : 1]);
		}
	}
	t->border[W_CSSTop] = t->rowLineWidth[0] / 2;
	t->border[W_CSSBottom] = t->rowLineWidth[rows] / 2;
	for (int i = 0; i < 4; i++)
		SX_Free(orders[i]);
	SX_Free(runs[0]);
	SX_Free(runs[1]);
}

/* ------------------------------------------------------------------ */
/* Forming the table                                                  */
/* ------------------------------------------------------------------ */

void W_CSSFormTable(W_CSSLayout *l, W_CSSBox *box, W_CSSBox *columns)
{
	W_CSSTable *t = SX_Alloc(sizeof(W_CSSTable));
	int columnTotal;

	(void)l;
	memset(t, 0, sizeof(*t));
	t->box = box;
	t->wrapper = box->parent;
	t->columnBoxes = columns;
	t->baseline = -1;
	box->table = t;
	t->wrapper->table = t;
	/* border-collapse, border-spacing and direction are inherited: an anonymous table has its parent's */
	t->collapse = identIs(box->style, W_CSSP_BorderCollapse, "collapse");
	t->rtl = identIs(box->style, W_CSSP_Direction, "rtl");
	if (!t->collapse) {
		const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_BorderSpacing);
		int n = 0;

		for (int i = 0; i < v->count && n < 2; i++)
			if (v->items[i].type == W_CSSDimension || v->items[i].type == W_CSSNumber)
				t->spacing[n++] = v->items[i].number;
		if (n == 1)
			t->spacing[1] = t->spacing[0];
	}
	if (box->node && identIs(box->style, W_CSSP_TableLayout, "fixed")) {
		double width;

		/* fixed only with a width (17.5.2) */
		t->fixedLayout = sizeOf(box, W_CSSP_Width, &width) != SizeAuto;
	}
	placeCells(t);
	columnTotal = placeColumns(t, 0);
	if (columnTotal > t->columnCount)
		t->columnCount = columnTotal;
	t->columns = SX_Alloc(sizeof(W_CSSBox *) * (t->columnCount + 1));
	t->columnGroups = SX_Alloc(sizeof(W_CSSBox *) * (t->columnCount + 1));
	memset(t->columns, 0, sizeof(W_CSSBox *) * (t->columnCount + 1));
	memset(t->columnGroups, 0, sizeof(W_CSSBox *) * (t->columnCount + 1));
	placeColumns(t, 1);
	if (t->collapse)
		collapseBorders(t);
	W_CSSBoxEdges(box, 0);
	t->edgesWidth = horizontalEdges(box);
}

void W_CSSFreeTable(W_CSSTable *t)
{
	if (t == NULL)
		return;
	SX_Free(t->rows);
	SX_Free(t->cells);
	SX_Free(t->columns);
	SX_Free(t->columnGroups);
	SX_Free(t->columnMin);
	SX_Free(t->columnMax);
	SX_Free(t->columnPercent);
	SX_Free(t->columnFixed);
	SX_Free(t->columnX);
	SX_Free(t->columnWidth);
	SX_Free(t->rowY);
	SX_Free(t->rowHeight);
	SX_Free(t->rowBaseline);
	SX_Free(t->edges);
	SX_Free(t->rowLineWidth);
	SX_Free(t);
}

/* ------------------------------------------------------------------ */
/* Widths                                                             */
/* ------------------------------------------------------------------ */

/* more width over n values from first: in proportion to weights, equally when they are all 0 */
static void spread(double *values, const double *weights, const unsigned char *skip, int first, int n, double extra)
{
	double total = 0;
	int count = 0;

	for (int i = first; i < first + n; i++)
		if (!(skip && skip[i])) {
			total += weights ? weights[i] : 0;
			count++;
		}
	if (count == 0 || extra <= 0)
		return;
	for (int i = first; i < first + n; i++)
		if (!(skip && skip[i]))
			values[i] += total > 0 ? extra * weights[i] / total : extra / count;
}

/* the columns shown (not of visibility: collapse) among n from first */
static int shownColumns(const W_CSSTable *t, int first, int n)
{
	int shown = 0;

	for (int c = first; c < first + n; c++)
		if (!columnCollapsed(t, c))
			shown++;
	return shown;
}

/* the spacing across a table: before, between and after the columns shown */
static double spacingAcross(const W_CSSTable *t)
{
	int shown = shownColumns(t, 0, t->columnCount);

	return shown > 0 ? t->spacing[0] * (shown + 1) : 0;
}

/* the widths a cell's border box takes: its content's minimum, the one it asks (a length its width says) */
static void cellWidths(W_CSSLayout *l, W_CSSGridCell *g)
{
	double width, minWidth;
	W_CSSBox *box = g->box;

	W_CSSIntrinsicWidths(l, box, &g->min, &g->max);
	switch (sizeOf(box, W_CSSP_Width, &width)) {
	case SizeLength:
		g->fixed = 1;
		g->max = fmax(g->max, width + (borderBoxSizing(box) ? 0 : horizontalEdges(box)));
		break;
	case SizePercentage:
		g->percent = width;
		break;
	default:
		break;
	}
	if (sizeOf(box, W_CSSP_MinWidth, &minWidth) == SizeLength)
		g->min = fmax(g->min, minWidth + (borderBoxSizing(box) ? 0 : horizontalEdges(box)));
	g->max = fmax(g->max, g->min);
}

static int compareSpans(const void *a, const void *b)
{
	const W_CSSGridCell *x = *(const W_CSSGridCell *const *)a, *y = *(const W_CSSGridCell *const *)b;

	if (x->columnSpan != y->columnSpan)
		return x->columnSpan < y->columnSpan ? -1 : 1;
	return x->box->tableIndex < y->box->tableIndex ? -1 : x->box->tableIndex > y->box->tableIndex;
}

/*
 * Each column's minimum and the width it asks (17.5.2.2; Tables 3,
 * 3.9.3): of its column element and its cells; a cell that spans columns
 * spreads what they lack over them (the narrower spans first), in
 * proportion to what they ask; the percentages kept to a total of 100%.
 */
static void columnWidths(W_CSSLayout *l, W_CSSTable *t)
{
	int columns = t->columnCount;
	W_CSSGridCell **spanning = NULL;
	int spanningCount = 0;
	double total = 0;
	unsigned char *skip;

	t->columnMin = SX_Alloc(sizeof(double) * (columns + 1));
	t->columnMax = SX_Alloc(sizeof(double) * (columns + 1));
	t->columnPercent = SX_Alloc(sizeof(double) * (columns + 1));
	t->columnFixed = SX_Alloc(columns + 1);
	memset(t->columnMin, 0, sizeof(double) * (columns + 1));
	memset(t->columnMax, 0, sizeof(double) * (columns + 1));
	memset(t->columnPercent, 0, sizeof(double) * (columns + 1));
	memset(t->columnFixed, 0, columns + 1);
	for (int c = 0; c < columns; c++) {
		const W_CSSBox *b = t->columns[c] ? t->columns[c] : t->columnGroups[c];
		double width;

		switch (sizeOf(b, W_CSSP_Width, &width)) {
		case SizeLength:
			t->columnMax[c] = width;
			t->columnFixed[c] = 1;
			break;
		case SizePercentage:
			t->columnPercent[c] = width;
			break;
		default:
			break;
		}
	}
	for (int i = 0; i < t->cellCount; i++) {
		W_CSSGridCell *g = &t->cells[i];
		int c = g->column;

		cellWidths(l, g);
		if (g->columnSpan > 1) {
			spanning = grow(spanning, spanningCount, sizeof(W_CSSGridCell *));
			spanning[spanningCount++] = g;
			continue;
		}
		t->columnMin[c] = fmax(t->columnMin[c], g->min);
		t->columnMax[c] = fmax(t->columnMax[c], g->max);
		t->columnFixed[c] |= g->fixed;
		t->columnPercent[c] = fmax(t->columnPercent[c], g->percent);
	}
	if (spanningCount > 1)
		qsort(spanning, spanningCount, sizeof(W_CSSGridCell *), compareSpans);
	skip = SX_Alloc(columns + 1);
	for (int i = 0; i < spanningCount; i++) {
		const W_CSSGridCell *g = spanning[i];
		int c = g->column, n = g->columnSpan, shown = shownColumns(t, c, n);
		double between = shown > 1 ? t->spacing[0] * (shown - 1) : 0, min = between, max = between, percent = 0;

		for (int k = c; k < c + n; k++) {
			min += t->columnMin[k];
			max += t->columnMax[k];
			percent += t->columnPercent[k];
		}
		for (int k = c; k < c + n; k++)
			skip[k] = columnCollapsed(t, k);
		spread(t->columnMin, t->columnMax, skip, c, n, g->min - min);
		spread(t->columnMax, t->columnMax, skip, c, n, g->max - max);
		if (g->percent > percent) {
			/* the percentage it lacks to the columns that have none */
			for (int k = c; k < c + n; k++)
				skip[k] = skip[k] || t->columnPercent[k] > 0;
			spread(t->columnPercent, t->columnMax, skip, c, n, g->percent - percent);
		}
		for (int k = c; k < c + n; k++) {
			t->columnFixed[k] |= g->fixed;
			t->columnMax[k] = fmax(t->columnMax[k], t->columnMin[k]);
		}
	}
	SX_Free(skip);
	SX_Free(spanning);
	for (int c = 0; c < columns; c++) {
		if (t->columnPercent[c] > PERCENT - total)
			t->columnPercent[c] = PERCENT - total;
		total += t->columnPercent[c];
		t->columnMax[c] = fmax(t->columnMax[c], t->columnMin[c]);
	}
}

/* the fixed table layout (17.5.2.1): the columns' widths and the first row's cells', the rest shared equally */
static void fixedWidths(W_CSSTable *t, double available, double *widths)
{
	int columns = t->columnCount, unset = 0;
	unsigned char *set = SX_Alloc(columns + 1);
	double used = 0;

	memset(set, 0, columns + 1);
	for (int c = 0; c < columns; c++) {
		const W_CSSBox *b = t->columns[c] ? t->columns[c] : t->columnGroups[c];
		double width;
		int kind = sizeOf(b, W_CSSP_Width, &width);

		widths[c] = 0;
		if (columnCollapsed(t, c))
			set[c] = 1;
		else if (kind == SizeLength)
			widths[c] = width, set[c] = 1;
		else if (kind == SizePercentage)
			widths[c] = width / PERCENT * available, set[c] = 1;
	}
	for (int i = 0; i < t->cellCount && t->cells[i].row == 0; i++) {
		const W_CSSGridCell *g = &t->cells[i];
		W_CSSBox *box = g->box;
		double width, taken = 0;
		int kind = sizeOf(box, W_CSSP_Width, &width), open = 0, shown = shownColumns(t, g->column, g->columnSpan);

		if (kind == SizeAuto)
			continue;
		W_CSSBoxEdges(box, available);
		if (kind == SizePercentage)
			width = width / PERCENT * available;
		else if (!borderBoxSizing(box))
			width += horizontalEdges(box);
		width -= shown > 1 ? t->spacing[0] * (shown - 1) : 0;
		for (int c = g->column; c < g->column + g->columnSpan; c++)
			if (set[c])
				taken += widths[c];
			else
				open++;
		for (int c = g->column; c < g->column + g->columnSpan; c++)
			if (!set[c])
				widths[c] = fmax(0, width - taken) / open, set[c] = 1;
	}
	for (int c = 0; c < columns; c++) {
		used += widths[c];
		if (!set[c])
			unset++;
	}
	for (int c = 0; c < columns; c++)
		if (!set[c])
			widths[c] = fmax(0, available - used) / unset;
	if (unset == 0 && used < available) {
		/* wider than its columns: the rest over them (17.5.2.1) */
		for (int c = 0; c < columns; c++)
			set[c] = columnCollapsed(t, c);
		spread(widths, widths, set, 0, columns, available - used);
	}
	SX_Free(set);
}

/*
 * The automatic table layout's widths (Tables 3, 3.9.4): four guesses,
 * every column at its minimum; the percentages too; the lengths too; and
 * every column at the width it asks; the table's width between two of
 * them taking the columns between them in proportion; past the last,
 * the rest to the columns of no width given, else those of a length,
 * else those of a percentage, else all of them.
 */
static void autoWidths(W_CSSTable *t, double available, double *widths)
{
	enum { GUESSES = 4 };
	int columns = t->columnCount, k;
	double sums[GUESSES] = { 0, 0, 0, 0 };
	unsigned char *skip;

	for (int c = 0; c < columns; c++) {
		double min = t->columnMin[c], max = t->columnMax[c];
		double percent = t->columnPercent[c] > 0 ? fmax(min, t->columnPercent[c] / PERCENT * available) : -1;

		if (columnCollapsed(t, c))
			continue;
		sums[0] += min;
		sums[1] += percent >= 0 ? percent : min;
		sums[2] += percent >= 0 ? percent : t->columnFixed[c] ? max : min;
		sums[3] += percent >= 0 ? percent : max;
	}
	for (k = 0; k + 1 < GUESSES && available > sums[k + 1]; k++)
		;
	for (int c = 0; c < columns; c++) {
		double min = t->columnMin[c], max = t->columnMax[c];
		double percent = t->columnPercent[c] > 0 ? fmax(min, t->columnPercent[c] / PERCENT * available) : -1;
		double guess[GUESSES];

		widths[c] = 0;
		if (columnCollapsed(t, c))
			continue;
		guess[0] = min;
		guess[1] = percent >= 0 ? percent : min;
		guess[2] = percent >= 0 ? percent : t->columnFixed[c] ? max : min;
		guess[3] = percent >= 0 ? percent : max;
		if (k + 1 >= GUESSES || available <= sums[0])
			widths[c] = guess[k];
		else {
			double share = sums[k + 1] > sums[k] ? (available - sums[k]) / (sums[k + 1] - sums[k]) : 1;

			widths[c] = guess[k] + (guess[k + 1] - guess[k]) * share;
		}
	}
	if (available <= sums[GUESSES - 1])
		return;
	skip = SX_Alloc(columns + 1);
	for (int pass = 0; pass < 4; pass++) {
		int any = 0;

		for (int c = 0; c < columns; c++) {
			int open = !t->columnFixed[c] && t->columnPercent[c] <= 0;

			skip[c] = columnCollapsed(t, c)
			    || (pass == 0 && !(open && t->columnMax[c] > 0)) || (pass == 1 && !open)
			    || (pass == 2 && !t->columnFixed[c]);
			any |= !skip[c];
		}
		if (any || pass == 3) {
			spread(widths, pass == 1 ? NULL : t->columnMax, skip, 0, columns, available - sums[GUESSES - 1]);
			break;
		}
	}
	SX_Free(skip);
}

/* the table box's minimum and the width it asks, its captions' minimum: worked out once */
static void tableWidths(W_CSSLayout *l, W_CSSTable *t)
{
	double edges, spacing, min = 0, max = 0;

	if (t->intrinsicKnown)
		return;
	t->intrinsicKnown = 1;
	W_CSSBoxEdges(t->box, 0);
	edges = horizontalEdges(t->box);
	spacing = spacingAcross(t);
	columnWidths(l, t);
	if (t->fixedLayout) {
		double *widths = SX_Alloc(sizeof(double) * (t->columnCount + 1));

		/* the fixed layout asks only what its columns and first row say (Tables 3, 3.9.3) */
		fixedWidths(t, 0, widths);
		for (int c = 0; c < t->columnCount; c++)
			min += widths[c];
		max = min;
		SX_Free(widths);
	} else {
		double percents = 0, others = 0;

		for (int c = 0; c < t->columnCount; c++) {
			if (columnCollapsed(t, c))
				continue;
			min += t->columnMin[c];
			max += t->columnMax[c];
			if (t->columnPercent[c] > 0) {
				percents += t->columnPercent[c];
				/* as wide as this column's share makes it at the width it asks */
				max = fmax(max, t->columnMax[c] * PERCENT / t->columnPercent[c]);
			} else
				others += t->columnMax[c];
		}
		if (percents > 0 && percents < PERCENT)
			max = fmax(max, others * PERCENT / (PERCENT - percents));
	}
	t->min = min + spacing + edges;
	t->max = fmax(max + spacing + edges, t->min);
	t->captionMin = 0;
	for (W_CSSBox *c = t->wrapper->first; c; c = c->next)
		if (c->tablePart == W_CSSTableCaption) {
			double cmin, cmax;

			W_CSSIntrinsicWidths(l, c, &cmin, &cmax);
			t->captionMin = fmax(t->captionMin, cmin);
		}
}

void W_CSSTableIntrinsicWidths(W_CSSLayout *l, W_CSSTable *t, double *min, double *max)
{
	double width;

	tableWidths(l, t);
	*min = fmax(t->min, t->captionMin);
	*max = fmax(t->max, *min);
	/* a width of a length: that, at least its minimum */
	if (sizeOf(t->box, W_CSSP_Width, &width) == SizeLength) {
		if (!borderBoxSizing(t->box))
			width += horizontalEdges(t->box);
		*min = *max = fmax(width, *min);
	}
}

double W_CSSTableWidth(W_CSSLayout *l, W_CSSTable *t, double cbWidth, double available)
{
	W_CSSBox *box = t->box;
	double width = 0, edges, limit;
	int isAuto = 1;

	tableWidths(l, t);
	W_CSSBoxEdges(box, cbWidth);
	edges = borderBoxSizing(box) ? 0 : horizontalEdges(box);
	if (box->node)
		width = W_CSSLayoutLength(box->style, W_CSSP_Width, cbWidth, &isAuto) + edges;
	/* auto: as wide as it asks, as the room there is, as its minimum (17.5.2.2) */
	if (isAuto)
		width = fmax(t->min, fmin(t->max, available));
	if (box->node) {
		int none;

		limit = W_CSSLayoutLength(box->style, W_CSSP_MaxWidth, cbWidth, &none);
		if (!none)
			width = fmin(width, limit + edges);
		limit = W_CSSLayoutLength(box->style, W_CSSP_MinWidth, cbWidth, &none);
		if (!none)
			width = fmax(width, limit + edges);
	}
	return fmax(fmax(width, t->min), t->captionMin);
}

/* ------------------------------------------------------------------ */
/* The layout                                                         */
/* ------------------------------------------------------------------ */

/* a cell laid out at the width of its columns: its content's height, its own, its baseline */
static void layoutCell(W_CSSLayout *l, W_CSSGridCell *g, double width, double containingWidth)
{
	W_CSSBox *box = g->box;
	double height, baseline;

	W_CSSBoxEdges(box, containingWidth);
	box->width = fmax(0, width - horizontalEdges(box));
	box->height = 0;
	box->shift = 0;
	g->content = W_CSSLayoutContentHeight(l, box, -1);
	g->height = g->content + verticalEdges(box);
	/* a height is the least the cell takes (17.5.3) */
	if (sizeOf(box, W_CSSP_Height, &height) == SizeLength)
		g->height = fmax(g->height, height + (borderBoxSizing(box) ? 0 : verticalEdges(box)));
	/* its first line's baseline; with none, the bottom of its content (17.5.4) */
	if (W_CSSFirstBaseline(box, &baseline))
		g->baseline = box->border[W_CSSTop] + box->padding[W_CSSTop] + baseline;
	else
		g->baseline = box->border[W_CSSTop] + box->padding[W_CSSTop] + g->content;
}

/* a cell's vertical-align; an anonymous one's is the initial baseline */
static int alignmentOf(const W_CSSGridCell *g)
{
	return g->box->node ? W_CSSCellAlignment(g->box->style) : 0;
}

static int compareRowSpans(const void *a, const void *b)
{
	const W_CSSGridCell *x = *(const W_CSSGridCell *const *)a, *y = *(const W_CSSGridCell *const *)b;

	if (x->rowSpan != y->rowSpan)
		return x->rowSpan < y->rowSpan ? -1 : 1;
	return x->box->tableIndex < y->box->tableIndex ? -1 : x->box->tableIndex > y->box->tableIndex;
}

/*
 * The rows' heights (17.5.3): each its own height at least and its
 * cells' (those on its baseline from the baseline down too); a cell that
 * spans rows spreads what they lack over them, the narrower spans first;
 * then the table's height over all of them.
 */
static void rowHeights(W_CSSTable *t, double tableHeight)
{
	int rows = t->rowCount;
	double *h = t->rowHeight, total = 0;
	W_CSSGridCell **spanning = NULL;
	int spanningCount = 0, shown = 0;
	unsigned char *skip = SX_Alloc(rows + 1);

	for (int r = 0; r < rows; r++) {
		double height;
		int kind = sizeOf(t->rows[r], W_CSSP_Height, &height);

		h[r] = 0;
		t->rowBaseline[r] = -1;
		if (kind == SizeLength)
			h[r] = height;
		else if (kind == SizePercentage && tableHeight >= 0)
			h[r] = height / PERCENT * tableHeight;
		skip[r] = collapsed(t->rows[r]);
	}
	for (int i = 0; i < t->cellCount; i++) {
		const W_CSSGridCell *g = &t->cells[i];

		if (alignmentOf(g) == 0)
			t->rowBaseline[g->row] = fmax(t->rowBaseline[g->row], g->baseline);
	}
	for (int i = 0; i < t->cellCount; i++) {
		W_CSSGridCell *g = &t->cells[i];
		double need = g->height + (alignmentOf(g) == 0 ? t->rowBaseline[g->row] - g->baseline : 0);

		if (g->rowSpan > 1) {
			spanning = grow(spanning, spanningCount, sizeof(W_CSSGridCell *));
			spanning[spanningCount++] = g;
		} else
			h[g->row] = fmax(h[g->row], need);
	}
	if (spanningCount > 1)
		qsort(spanning, spanningCount, sizeof(W_CSSGridCell *), compareRowSpans);
	for (int i = 0; i < spanningCount; i++) {
		const W_CSSGridCell *g = spanning[i];
		double need = g->height + (alignmentOf(g) == 0 ? t->rowBaseline[g->row] - g->baseline : 0), have = 0;
		int n = 0;

		for (int r = g->row; r < g->row + g->rowSpan; r++)
			if (!skip[r])
				have += h[r], n++;
		have += n > 1 ? t->spacing[1] * (n - 1) : 0;
		spread(h, h, skip, g->row, g->rowSpan, need - have);
	}
	SX_Free(spanning);
	for (int r = 0; r < rows; r++) {
		if (skip[r])
			h[r] = 0;
		else
			total += h[r], shown++;
	}
	total += shown > 0 ? t->spacing[1] * (shown + 1) : 0;
	if (tableHeight > total)
		spread(h, h, skip, 0, rows, tableHeight - total);
	SX_Free(skip);
}

/* the table box's height as its own property gives it: its content box's, -1 when auto */
static double tableHeightOf(const W_CSSBox *box, double cbHeight)
{
	double height;
	int kind = sizeOf(box, W_CSSP_Height, &height);

	if (kind == SizePercentage && cbHeight >= 0)
		height = height / PERCENT * cbHeight;
	else if (kind != SizeLength)
		return -1;
	return fmax(0, height - (borderBoxSizing(box) ? verticalEdges(box) : 0));
}

void W_CSSLayoutTable(W_CSSLayout *l, W_CSSBox *box, double width, double cbHeight)
{
	W_CSSTable *t = box->table;
	int columns = t->columnCount, rows = t->rowCount;
	double sx = t->spacing[0], sy = t->spacing[1], x = 0, y = 0, tableHeight, rowLeft = 0, rowRight = 0;

	tableWidths(l, t);
	width = fmax(width, t->min);
	box->width = fmax(0, width - horizontalEdges(box));
	SX_Free(t->columnX);
	SX_Free(t->columnWidth);
	SX_Free(t->rowY);
	SX_Free(t->rowHeight);
	SX_Free(t->rowBaseline);
	t->columnX = SX_Alloc(sizeof(double) * (columns + 1));
	t->columnWidth = SX_Alloc(sizeof(double) * (columns + 1));
	t->rowY = SX_Alloc(sizeof(double) * (rows + 1));
	t->rowHeight = SX_Alloc(sizeof(double) * (rows + 1));
	t->rowBaseline = SX_Alloc(sizeof(double) * (rows + 1));
	{
		double available = fmax(0, box->width - spacingAcross(t));

		if (t->fixedLayout)
			fixedWidths(t, available, t->columnWidth);
		else
			autoWidths(t, available, t->columnWidth);
	}
	/* the columns from the start side, spacing before, between and after those shown */
	for (int c = 0; c < columns; c++) {
		if (!columnCollapsed(t, c))
			x += sx;
		t->columnX[c] = x;
		x += t->columnWidth[c];
	}
	if (shownColumns(t, 0, columns) > 0)
		x += sx;
	/* columns wider than the table (its minimum overflowing) widen it */
	box->width = fmax(box->width, x);
	if (t->wrapper->width < box->width + horizontalEdges(box))
		t->wrapper->width = box->width + horizontalEdges(box);
	if (t->rtl)
		for (int c = 0; c < columns; c++)
			t->columnX[c] = box->width - t->columnX[c] - t->columnWidth[c];
	for (int c = 0, any = 0; c < columns; c++)
		if (!columnCollapsed(t, c)) {
			rowLeft = any ? fmin(rowLeft, t->columnX[c]) : t->columnX[c];
			rowRight = any ? fmax(rowRight, t->columnX[c] + t->columnWidth[c]) : t->columnX[c] + t->columnWidth[c];
			any = 1;
		}
	/* each cell at the width of its columns */
	for (int i = 0; i < t->cellCount; i++) {
		W_CSSGridCell *g = &t->cells[i];
		int shown = shownColumns(t, g->column, g->columnSpan);
		double cellWidth = shown > 1 ? sx * (shown - 1) : 0;

		for (int c = g->column; c < g->column + g->columnSpan; c++)
			cellWidth += t->columnWidth[c];
		layoutCell(l, g, cellWidth, box->width);
	}
	/* a cell past the columns a table may have: laid out, at no width, nowhere */
	for (int r = 0; r < rows; r++)
		for (W_CSSBox *cell = t->rows[r]->first; cell; cell = cell->next)
			if (cell->table == NULL) {
				W_CSSBoxEdges(cell, box->width);
				cell->width = 0;
				cell->height = W_CSSLayoutContentHeight(l, cell, -1);
				cell->x = cell->y = 0;
			}
	tableHeight = tableHeightOf(box, cbHeight);
	rowHeights(t, tableHeight);
	for (int r = 0; r < rows; r++) {
		if (!collapsed(t->rows[r]))
			y += sy;
		t->rowY[r] = y;
		y += t->rowHeight[r];
	}
	for (int r = 0; r < rows; r++)
		if (!collapsed(t->rows[r])) {
			y += sy;
			break;
		}
	box->height = fmax(y, tableHeight);
	/* a row with no cell on its baseline: the bottom of its lowest cell's content (17.5.4) */
	{
		double *lowest = SX_Alloc(sizeof(double) * (rows + 1));

		for (int r = 0; r < rows; r++)
			lowest[r] = -1;
		for (int i = 0; i < t->cellCount; i++) {
			const W_CSSGridCell *g = &t->cells[i];

			lowest[g->row] = fmax(lowest[g->row], g->box->border[W_CSSTop] + g->box->padding[W_CSSTop] + g->content);
		}
		for (int r = 0; r < rows; r++)
			if (t->rowBaseline[r] < 0)
				t->rowBaseline[r] = lowest[r];
		SX_Free(lowest);
	}
	t->baseline = rows > 0 && t->rowBaseline[0] >= 0 ? t->rowY[0] + t->rowBaseline[0] : -1;
	/* the row groups and rows: across the columns, as tall as their rows */
	y = 0;
	for (W_CSSBox *group = box->first; group; group = group->next) {
		int first = -1, last = -1;

		for (W_CSSBox *row = group->first; row; row = row->next) {
			if (first < 0)
				first = row->tableIndex;
			last = row->tableIndex;
		}
		group->x = rowLeft;
		group->width = rowRight - rowLeft;
		group->y = first >= 0 ? t->rowY[first] : y;
		group->height = first >= 0 ? t->rowY[last] + t->rowHeight[last] - t->rowY[first] : 0;
		y = group->y + group->height;
		for (W_CSSBox *row = group->first; row; row = row->next) {
			row->x = 0;
			row->y = t->rowY[row->tableIndex] - group->y;
			row->width = group->width;
			row->height = t->rowHeight[row->tableIndex];
		}
	}
	/* the cells: as tall as their rows, their content where vertical-align puts it */
	for (int i = 0; i < t->cellCount; i++) {
		W_CSSGridCell *g = &t->cells[i];
		W_CSSBox *cell = g->box;
		int last = g->row + g->rowSpan - 1, end = g->column + g->columnSpan - 1;
		double top = t->rowY[g->row], bottom = t->rowY[last] + t->rowHeight[last], room, shift = 0;

		cell->height = fmax(0, bottom - top - verticalEdges(cell));
		room = cell->height - g->content;
		switch (alignmentOf(g)) {
		case 0:
			shift = t->rowBaseline[g->row] - g->baseline;
			break;
		case 2:
			shift = room / 2;
			break;
		case 3:
			shift = room;
			break;
		default:
			break;
		}
		cell->shift = fmax(0, fmin(shift, room));
		cell->x = (t->rtl ? t->columnX[end] : t->columnX[g->column]) - rowLeft;
		cell->y = 0;
	}
}
