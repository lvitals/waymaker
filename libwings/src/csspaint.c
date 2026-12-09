/*
 * csspaint.c -- a laid out document painted through a device
 *
 * In the order of CSS 2.1, appendix E, for boxes in normal flow: the
 * canvas's background (the root's, or the body's: Backgrounds 3,
 * 2.11.2), then each block's background and borders before what it
 * holds; in a line, the backgrounds and borders of its inline boxes,
 * then the text, its decorations (Text Decoration 3: the lines of every
 * decorating box around it), and the atomic inlines on it, each painted
 * as a block of its own; in the flow, the backgrounds of the blocks,
 * then the floats, then the lines (appendix E, 4 to 7). A table (17.5.1)
 * paints its background, then its column groups', columns', row groups'
 * and rows' each behind the cells they hold, then the cells (none for an
 * empty one when empty-cells hides it), then its collapsed borders
 * (17.6.2). The stacking contexts (the root, a positioned box of an
 * integer z-index, a box less than opaque) each paint their negative
 * z-index layers after their background, then the flow, then their
 * positioned boxes and their layers of z-index 0 and above, by z-index
 * then in tree order; opacity paints a stacking context as a group.
 * visibility: hidden paints nothing of the box, its children by their
 * own.
 *
 * Borders (Backgrounds 3, 4): each side a trapezoid whose corners meet
 * the next sides' on the diagonal; double as two bands of a third each;
 * dotted and dashed stroked along the side; groove, ridge, inset and
 * outset in a darker and a lighter shade of their color.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"

#include <WINGs/WUtil.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define OBJECT_REPLACEMENT 0xFFFC

/* the user agent's choices where Backgrounds 3 (4.3) leaves them to it */
#define DOUBLE_BANDS 3			/* double: a band, a gap and a band, each a third of the width */
#define DASH_WIDTHS 3			/* dashed: dashes and gaps three widths long */
#define SHADE_DARKER (1.0 / 3)		/* groove, ridge, inset, outset: the dark shade a third darker */

/* the word separators justification stretches (as cssinline.c) */
#define SPACE 0x20
#define NO_BREAK_SPACE 0xA0

typedef struct {
	const W_CSSLayout *l;
	W_DocDevice *device;
	W_Matrix toPage;
} Painter;

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

static void fillPolygon(Painter *p, const double *points, int count, const double rgba[4])
{
	W_Path path;
	W_DocPaint paint = W_DocSolidPaint(rgba[0], rgba[1], rgba[2]);

	if (rgba[3] <= 0)
		return;
	paint.alpha = rgba[3];
	W_InitPath(&path);
	W_PathMoveTo(&path, points[0], points[1]);
	for (int i = 1; i < count; i++)
		W_PathLineTo(&path, points[2 * i], points[2 * i + 1]);
	W_PathClose(&path);
	W_DocFillPath(p->device, &path, p->toPage, W_FillNonZero, &paint);
	W_FreePath(&path);
}

static void fillRect(Painter *p, double x, double y, double width, double height, const double rgba[4])
{
	double points[8] = { x, y, x + width, y, x + width, y + height, x, y + height };

	if (width > 0 && height > 0)
		fillPolygon(p, points, 4, rgba);
}

/* ------------------------------------------------------------------ */
/* Borders                                                            */
/* ------------------------------------------------------------------ */

static const W_CSSLayoutProperty borderStyles[4] = { W_CSSP_BorderTopStyle, W_CSSP_BorderRightStyle,
	W_CSSP_BorderBottomStyle, W_CSSP_BorderLeftStyle };
static const W_CSSLayoutProperty borderColors[4] = { W_CSSP_BorderTopColor, W_CSSP_BorderRightColor,
	W_CSSP_BorderBottomColor, W_CSSP_BorderLeftColor };

static void shade(const double in[4], double share, double out[4])
{
	for (int i = 0; i < 3; i++)
		out[i] = in[i] * (1 - share);
	out[3] = in[3];
}

/*
 * The band of a side between the fractions a and b of its width (0 the
 * outer edge, 1 the inner), its ends on the corners' diagonals: x0, y0,
 * x1, y1 the border box, w the four widths.
 */
static void sideBand(Painter *p, int side, double x0, double y0, double x1, double y1, const double w[4], double a,
		     double b, const double rgba[4])
{
	double pt[8];
	double ta = w[W_CSSTop] * a, tb = w[W_CSSTop] * b, ra = w[W_CSSRight] * a, rb = w[W_CSSRight] * b;
	double ba = w[W_CSSBottom] * a, bb = w[W_CSSBottom] * b, la = w[W_CSSLeft] * a, lb = w[W_CSSLeft] * b;

	switch (side) {
	case W_CSSTop:
		pt[0] = x0 + la, pt[1] = y0 + ta, pt[2] = x1 - ra, pt[3] = y0 + ta;
		pt[4] = x1 - rb, pt[5] = y0 + tb, pt[6] = x0 + lb, pt[7] = y0 + tb;
		break;
	case W_CSSRight:
		pt[0] = x1 - ra, pt[1] = y0 + ta, pt[2] = x1 - ra, pt[3] = y1 - ba;
		pt[4] = x1 - rb, pt[5] = y1 - bb, pt[6] = x1 - rb, pt[7] = y0 + tb;
		break;
	case W_CSSBottom:
		pt[0] = x1 - ra, pt[1] = y1 - ba, pt[2] = x0 + la, pt[3] = y1 - ba;
		pt[4] = x0 + lb, pt[5] = y1 - bb, pt[6] = x1 - rb, pt[7] = y1 - bb;
		break;
	default:
		pt[0] = x0 + la, pt[1] = y1 - ba, pt[2] = x0 + la, pt[3] = y0 + ta;
		pt[4] = x0 + lb, pt[5] = y0 + tb, pt[6] = x0 + lb, pt[7] = y1 - bb;
		break;
	}
	fillPolygon(p, pt, 4, rgba);
}

/* a dotted or dashed side: its center line stroked */
static void strokeSide(Painter *p, int side, double x0, double y0, double x1, double y1, const double w[4], int dotted,
		       const double rgba[4])
{
	double width = w[side], dash[2];
	W_Path path;
	W_StrokeStyle stroke;
	W_DocPaint paint = W_DocSolidPaint(rgba[0], rgba[1], rgba[2]);

	paint.alpha = rgba[3];
	memset(&stroke, 0, sizeof(stroke));
	stroke.width = width;
	stroke.join = W_JoinMiter;
	stroke.miterLimit = 1;
	if (dotted) {
		/* round dots a width apart */
		dash[0] = 0;
		dash[1] = 2 * width;
		stroke.cap = W_CapRound;
	} else {
		dash[0] = dash[1] = DASH_WIDTHS * width;
		stroke.cap = W_CapButt;
	}
	stroke.dash = dash;
	stroke.dashCount = 2;
	W_InitPath(&path);
	switch (side) {
	case W_CSSTop:
		W_PathMoveTo(&path, x0, y0 + width / 2);
		W_PathLineTo(&path, x1, y0 + width / 2);
		break;
	case W_CSSRight:
		W_PathMoveTo(&path, x1 - width / 2, y0);
		W_PathLineTo(&path, x1 - width / 2, y1);
		break;
	case W_CSSBottom:
		W_PathMoveTo(&path, x1, y1 - width / 2);
		W_PathLineTo(&path, x0, y1 - width / 2);
		break;
	default:
		W_PathMoveTo(&path, x0 + width / 2, y1);
		W_PathLineTo(&path, x0 + width / 2, y0);
		break;
	}
	if (dotted) {
		/* the dots inside the side: its ends half a width in */
		stroke.dashOffset = -width / 2;
	}
	W_DocStrokePath(p->device, &path, p->toPage, &stroke, &paint);
	W_FreePath(&path);
}

/* the borders of a border box; drawn: which sides (an inline box cut across lines has no start or end side);
 * collapsing: a table's collapsed border, where inset is ridge and outset groove (CSS 2.1, 17.6.2.1) */
static void paintBorders(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1,
			 const double w[4], const int drawn[4], int collapsing)
{
	for (int side = 0; side < 4; side++) {
		const char *s = W_CSSLayoutIdent(style, borderStyles[side]);

		if (collapsing && s && strcasecmp(s, "inset") == 0)
			s = "ridge";
		else if (collapsing && s && strcasecmp(s, "outset") == 0)
			s = "groove";
		double rgba[4], dark[4];
		int topLeft = side == W_CSSTop || side == W_CSSLeft;

		if (!drawn[side] || w[side] <= 0 || s == NULL || strcasecmp(s, "none") == 0 || strcasecmp(s, "hidden") == 0)
			continue;
		if (!W_CSSLayoutColor(p->l, style, borderColors[side], rgba) || rgba[3] <= 0)
			continue;
		shade(rgba, SHADE_DARKER, dark);
		if (strcasecmp(s, "double") == 0 && w[side] >= DOUBLE_BANDS) {
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1.0 / DOUBLE_BANDS, rgba);
			sideBand(p, side, x0, y0, x1, y1, w, 1 - 1.0 / DOUBLE_BANDS, 1, rgba);
		} else if (strcasecmp(s, "dotted") == 0 || strcasecmp(s, "dashed") == 0)
			strokeSide(p, side, x0, y0, x1, y1, w, strcasecmp(s, "dotted") == 0, rgba);
		else if (strcasecmp(s, "inset") == 0)
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, topLeft ? dark : rgba);
		else if (strcasecmp(s, "outset") == 0)
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, topLeft ? rgba : dark);
		else if (strcasecmp(s, "groove") == 0 || strcasecmp(s, "ridge") == 0) {
			int groove = strcasecmp(s, "groove") == 0;

			sideBand(p, side, x0, y0, x1, y1, w, 0, 0.5, topLeft == groove ? dark : rgba);
			sideBand(p, side, x0, y0, x1, y1, w, 0.5, 1, topLeft == groove ? rgba : dark);
		} else
			sideBand(p, side, x0, y0, x1, y1, w, 0, 1, rgba);
	}
}

/* ------------------------------------------------------------------ */
/* Text                                                               */
/* ------------------------------------------------------------------ */

static int utf8(unsigned cp, char *out)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		out[1] = 0;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | cp >> 6);
		out[1] = (char)(0x80 | (cp & 0x3F));
		out[2] = 0;
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | cp >> 12);
		out[1] = (char)(0x80 | (cp >> 6 & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		out[3] = 0;
		return 3;
	}
	out[0] = (char)(0xF0 | cp >> 18);
	out[1] = (char)(0x80 | (cp >> 12 & 0x3F));
	out[2] = (char)(0x80 | (cp >> 6 & 0x3F));
	out[3] = (char)(0x80 | (cp & 0x3F));
	out[4] = 0;
	return 4;
}

static int visible(const W_CSSStyle *style)
{
	return !identIs(style, W_CSSP_Visibility, "hidden") && !identIs(style, W_CSSP_Visibility, "collapse");
}

/* the decorations a box draws over the text inside it (Text Decoration 3, 2) */
enum { UNDERLINE = 1, OVERLINE = 2, LINE_THROUGH = 4 };

static unsigned decorationLines(const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_TextDecorationLine);
	unsigned lines = 0;

	for (int i = 0; i < v->count; i++) {
		if (v->items[i].type != W_CSSIdent)
			continue;
		if (strcasecmp(v->items[i].text, "underline") == 0)
			lines |= UNDERLINE;
		else if (strcasecmp(v->items[i].text, "overline") == 0)
			lines |= OVERLINE;
		else if (strcasecmp(v->items[i].text, "line-through") == 0)
			lines |= LINE_THROUGH;
	}
	return lines;
}

/* the decorations of one decorating box drawn over a run from x0 to x1 */
static void decorate(Painter *p, const W_CSSStyle *style, const W_CSSGlyphRun *run, double ox, double oy, double x0,
		     double x1)
{
	unsigned lines = decorationLines(style);
	W_FontFile *file = W_DocFontFile(run->font);
	W_FontTypography t;
	double em = W_FontFileUnitsPerEm(file), thickness, ascent, descent, rgba[4], offset;
	int autoThickness;

	if (lines == 0 || em <= 0 || !W_CSSLayoutColor(p->l, style, W_CSSP_TextDecorationColor, rgba))
		return;
	W_FontFileTypography(file, &t);
	W_DocFontMetrics(run->font, &ascent, &descent);
	thickness = W_CSSLayoutLength(style, W_CSSP_TextDecorationThickness, run->fontSize, &autoThickness);
	if (autoThickness)
		thickness = t.underlineThickness / em * run->fontSize;
	/* a font that gives no underline thickness: its strikeout's */
	if (thickness <= 0)
		thickness = (t.strikeoutSize > 0 ? t.strikeoutSize : t.underlineThickness) / em * run->fontSize;
	if (thickness <= 0)
		return;
	offset = W_CSSLayoutLength(style, W_CSSP_TextUnderlineOffset, run->fontSize, NULL);
	if (lines & UNDERLINE)
		fillRect(p, ox + x0, oy + run->baseline - t.underlinePosition / em * run->fontSize - thickness / 2 + offset,
			 x1 - x0, thickness, rgba);
	if (lines & OVERLINE)
		fillRect(p, ox + x0, oy + run->baseline - ascent * run->fontSize, x1 - x0, thickness, rgba);
	if ((lines & LINE_THROUGH) && t.strikeoutPosition)
		fillRect(p, ox + x0, oy + run->baseline - t.strikeoutPosition / em * run->fontSize - thickness / 2,
			 x1 - x0, thickness, rgba);
}

static void paintRun(Painter *p, const W_CSSBox *container, const W_CSSGlyphRun *run, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	const W_CSSStyle *style = run->box->style;
	double rgba[4], x = run->x;
	W_DocPaint paint;

	if (visible(style) && W_CSSLayoutColor(p->l, style, W_CSSP_Color, rgba) && rgba[3] > 0) {
		paint = W_DocSolidPaint(rgba[0], rgba[1], rgba[2]);
		paint.alpha = rgba[3];
		for (int i = run->start; i < run->start + run->count; i++) {
			char text[5];
			/* glyph space: ems, y up, onto CSS px, y down */
			W_Matrix glyph = { run->fontSize, 0, 0, -run->fontSize, ox + x, oy + run->baseline };

			utf8(in->text[i], text);
			W_DocFillGlyph(p->device, run->font, in->glyphs[i], W_MatrixMultiply(p->toPage, glyph), &paint, text);
			x += in->advances[i] + ((in->text[i] == SPACE || in->text[i] == NO_BREAK_SPACE) ? run->justify : 0);
		}
	} else
		for (int i = run->start; i < run->start + run->count; i++)
			x += in->advances[i] + ((in->text[i] == SPACE || in->text[i] == NO_BREAK_SPACE) ? run->justify : 0);
	/* the decorations of each decorating box around: its inline boxes, then its blocks up to an atomic one */
	for (const W_CSSInlineBox *b = run->box; b; b = b->parent)
		if (b->node)
			decorate(p, b->style, run, ox, oy, run->x, x);
	for (const W_CSSBox *b = container; b; b = b->parent) {
		if (b->node)
			decorate(p, b->style, run, ox, oy, run->x, x);
		if (b->atomic)
			break;
	}
}

/* ------------------------------------------------------------------ */
/* Boxes                                                              */
/* ------------------------------------------------------------------ */

static void paintBackground(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1,
			    const double border[4], const double padding[4])
{
	double rgba[4];
	const char *clip = W_CSSLayoutIdent(style, W_CSSP_BackgroundClip);

	if (!W_CSSLayoutColor(p->l, style, W_CSSP_BackgroundColor, rgba) || rgba[3] <= 0)
		return;
	if (clip && (strcasecmp(clip, "padding-box") == 0 || strcasecmp(clip, "content-box") == 0)) {
		x0 += border[W_CSSLeft], y0 += border[W_CSSTop], x1 -= border[W_CSSRight], y1 -= border[W_CSSBottom];
		if (strcasecmp(clip, "content-box") == 0)
			x0 += padding[W_CSSLeft], y0 += padding[W_CSSTop], x1 -= padding[W_CSSRight],
			    y1 -= padding[W_CSSBottom];
	}
	fillRect(p, x0, y0, x1 - x0, y1 - y0, rgba);
}

/* ------------------------------------------------------------------ */
/* Tables                                                             */
/* ------------------------------------------------------------------ */

/* a cell with no content (CSS 2.1, 17.6.1.1): white space only makes none */
static int emptyCell(const W_CSSBox *box)
{
	return box->first == NULL && box->inlines == NULL && box->floatCount == 0 && box->outOfFlowCount == 0;
}

/* a box that paints its own background and borders where it is: not a table's wrapper, nor a row, row group or
 * column (painted in their cells), nor a cell empty-cells hides; collapsing, borders are the table's */
static void ownBorders(const Painter *p, const W_CSSBox *box, int *background, int *borders)
{
	const W_CSSTable *t = box->table;

	*borders = box->node != NULL && visible(box->style);
	/* the canvas paints the background of the box it takes it from */
	*background = *borders && box != p->l->canvas;
	switch (box->tablePart) {
	case W_CSSTableWrapper:
	case W_CSSTableRowGroup:
	case W_CSSTableHeaderGroup:
	case W_CSSTableFooterGroup:
	case W_CSSTableRow:
		*background = *borders = 0;
		break;
	case W_CSSTableBox:
		if (t->collapse && t->edgeCount > 0)
			*borders = 0;
		break;
	case W_CSSTableCell:
		if (t && t->collapse)
			*borders = 0;
		else if (identIs(box->style, W_CSSP_EmptyCells, "hide") && emptyCell(box))
			*background = *borders = 0;
		break;
	default:
		break;
	}
}

static void paintOwn(Painter *p, const W_CSSBox *box)
{
	static const int all[4] = { 1, 1, 1, 1 };
	double x0 = box->absX, y0 = box->absY;
	double x1 = x0 + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight]
	    + box->border[W_CSSRight];
	double y1 = y0 + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom]
	    + box->border[W_CSSBottom];
	int background, borders;

	ownBorders(p, box, &background, &borders);
	if (background)
		paintBackground(p, box->style, x0, y0, x1, y1, box->border, box->padding);
	if (borders)
		paintBorders(p, box->style, x0, y0, x1, y1, box->border, all, 0);
}

/*
 * The backgrounds of a table's column groups, columns, row groups and
 * rows (17.5.1, layers 2 to 5), each in the cells it holds: under the
 * cells' own, the spacing between them showing the table's
 */
static void paintTableLayers(Painter *p, const W_CSSBox *box)
{
	static const double none[4] = { 0, 0, 0, 0 };
	const W_CSSTable *t = box->table;
	double cx = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft];

	for (int layer = 0; layer < 4; layer++)
		for (int i = 0; i < t->cellCount; i++) {
			const W_CSSGridCell *g = &t->cells[i];
			const W_CSSBox *cell = g->box;
			double x0 = cell->absX, y0 = cell->absY;
			double x1 = x0 + cell->border[W_CSSLeft] + cell->padding[W_CSSLeft] + cell->width
			    + cell->padding[W_CSSRight] + cell->border[W_CSSRight];
			double y1 = y0 + cell->border[W_CSSTop] + cell->padding[W_CSSTop] + cell->height
			    + cell->padding[W_CSSBottom] + cell->border[W_CSSBottom];

			if (layer >= 2) {
				/* the row (group) the cell starts in */
				const W_CSSBox *b = layer == 3 ? cell->parent : cell->parent->parent;

				if (b->node && visible(b->style))
					paintBackground(p, b->style, x0, y0, x1, y1, none, none);
				continue;
			}
			/* each column the cell spans, over its part of the cell (the spacing between two with the start one) */
			for (int c = g->column; c < g->column + g->columnSpan; c++) {
				const W_CSSBox *b = layer == 0 ? t->columnGroups[c] : t->columns[c];
				int inside = c + 1 < g->column + g->columnSpan;
				double left = cx + t->columnX[c], right = left + t->columnWidth[c];

				if (b == NULL || b->node == NULL || !visible(b->style))
					continue;
				if (inside && t->rtl)
					left = cx + t->columnX[c + 1] + t->columnWidth[c + 1];
				else if (inside)
					right = cx + t->columnX[c + 1];
				paintBackground(p, b->style, fmax(x0, left), y0, fmin(x1, right), y1, none, none);
			}
		}
}

/* where a grid line of a table is, in its content box */
static double rowLine(const W_CSSTable *t, int r)
{
	return r < t->rowCount ? t->rowY[r] : t->rowY[r - 1] + t->rowHeight[r - 1];
}

static double columnLine(const W_CSSTable *t, int c)
{
	int last = t->columnCount - 1;

	if (t->rtl)
		return c < t->columnCount ? t->columnX[c] + t->columnWidth[c] : t->columnX[last];
	return c < t->columnCount ? t->columnX[c] : t->columnX[last] + t->columnWidth[last];
}

/*
 * The collapsed borders of a table (17.6.2): each run of a grid line in
 * the border that won there, centered on the line; those along the
 * columns reach over the corners by half the widest border across them
 */
static void paintCollapsed(Painter *p, const W_CSSBox *box)
{
	const W_CSSTable *t = box->table;
	double cx = box->absX + box->border[W_CSSLeft], cy = box->absY + box->border[W_CSSTop];

	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < t->edgeCount; i++) {
			const W_CSSTableEdge *e = &t->edges[i];
			double w[4] = { 0, 0, 0, 0 }, x0, y0, x1, y1;
			int drawn[4] = { 0, 0, 0, 0 };

			if (e->horizontal != pass)
				continue;
			w[e->side] = e->width;
			drawn[e->side] = 1;
			if (e->horizontal) {
				double a = columnLine(t, e->from), b = columnLine(t, e->to);

				x0 = cx + fmin(a, b), x1 = cx + fmax(a, b);
				y0 = cy + rowLine(t, e->line) - e->width / 2, y1 = y0 + e->width;
			} else {
				x0 = cx + columnLine(t, e->line) - e->width / 2, x1 = x0 + e->width;
				y0 = cy + rowLine(t, e->from) - t->rowLineWidth[e->from] / 2;
				y1 = cy + rowLine(t, e->to) + t->rowLineWidth[e->to] / 2;
			}
			paintBorders(p, e->style, x0, y0, x1, y1, w, drawn, 1);
		}
}

static void paintFlow(Painter *p, const W_CSSBox *box, int background);
static int layered(const Painter *p, const W_CSSBox *box);

/* how far the relatively positioned inline boxes around (and including) b move it */
static void inlineShift(const W_CSSInlineBox *b, double *dx, double *dy)
{
	*dx = *dy = 0;
	for (; b; b = b->parent)
		*dx += b->rx, *dy += b->ry;
}

static void paintInline(Painter *p, const W_CSSBox *container, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	int atomic = 0;

	for (int l = 0; l < in->lineCount; l++) {
		const W_CSSLine *line = &in->lines[l];

		for (int f = line->firstFragment; f < line->firstFragment + line->fragmentCount; f++) {
			const W_CSSInlineFragment *frag = &in->fragments[f];
			const W_CSSInlineBox *b = frag->box;
			double dx, dy, x0, x1, y0, y1;
			int drawn[4] = { 1, frag->last, 1, frag->first };
			double border[4], padding[4];

			if (b->node == NULL || !visible(b->style))
				continue;
			inlineShift(b, &dx, &dy);
			x0 = ox + dx + frag->x0, x1 = ox + dx + frag->x1;
			y0 = oy + dy + frag->top - b->padding[W_CSSTop] - b->border[W_CSSTop];
			y1 = oy + dy + frag->bottom + b->padding[W_CSSBottom] + b->border[W_CSSBottom];
			memcpy(border, b->border, sizeof(border));
			memcpy(padding, b->padding, sizeof(padding));
			if (!frag->first)
				border[W_CSSLeft] = padding[W_CSSLeft] = 0;
			if (!frag->last)
				border[W_CSSRight] = padding[W_CSSRight] = 0;
			paintBackground(p, b->style, x0, y0, x1, y1, border, padding);
			paintBorders(p, b->style, x0, y0, x1, y1, border, drawn, 0);
		}
		for (int r = line->firstRun; r < line->firstRun + line->runCount; r++) {
			double dx, dy;

			inlineShift(in->runs[r].box, &dx, &dy);
			paintRun(p, container, &in->runs[r], ox + dx, oy + dy);
		}
	}
	for (int i = 0; i < in->length; i++)
		if (in->text[i] == OBJECT_REPLACEMENT && atomic < in->atomicCount) {
			const W_CSSBox *box = in->atomics[atomic++];

			if (!layered(p, box))
				paintFlow(p, box, 1);
		}
}

/* opacity is a number (or a percentage, computed to one) */
static double opacityOf(const W_CSSBox *box)
{
	const W_CSSValue *o = NULL;

	if (box->node == NULL || box->tablePart == W_CSSTableBox)
		return 1;
	{
		const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_Opacity);

		for (int i = 0; i < v->count; i++)
			if (v->items[i].type == W_CSSNumber)
				o = &v->items[i];
	}
	return o ? fmin(1, fmax(0, o->number)) : 1;
}

static int positioned(const W_CSSBox *box)
{
	return box->position != W_CSSPositionStatic;
}

/* a stacking context (CSS 2.1, 9.9.1; Color 4, 3.2 for opacity): the root, a positioned box of an integer
 * z-index, a box less than opaque */
static int stackingContext(const Painter *p, const W_CSSBox *box)
{
	return box == p->l->root || (positioned(box) && box->hasZIndex) || opacityOf(box) < 1;
}

/* painted in a layer of its stacking context rather than with the flow: positioned, or a stacking context */
static int layered(const Painter *p, const W_CSSBox *box)
{
	return box != p->l->root && (positioned(box) || stackingContext(p, box));
}

/* the floats a box holds: among its blocks, or met in its lines */
static const W_CSSBox *floatAt(const W_CSSBox *box, int i)
{
	if (i < box->floatCount)
		return box->floats[i];
	i -= box->floatCount;
	return box->inlines && i < box->inlines->anchorCount && box->inlines->anchorBox[i]->floating
	    ? box->inlines->anchorBox[i] : NULL;
}

static int floatSlots(const W_CSSBox *box)
{
	return box->floatCount + (box->inlines ? box->inlines->anchorCount : 0);
}

/* the backgrounds and borders of a box (when background) and of the blocks in its flow */
static void paintBlocks(Painter *p, const W_CSSBox *box, int background)
{
	if (background)
		paintOwn(p, box);
	if (box->tablePart == W_CSSTableBox && visible(box->style))
		paintTableLayers(p, box);
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintBlocks(p, child, 1);
	if (box->tablePart == W_CSSTableBox && box->table->collapse && visible(box->style))
		paintCollapsed(p, box);
}

/* the floats in a box's flow, each painted whole */
static void paintFloats(Painter *p, const W_CSSBox *box)
{
	for (int i = 0; i < floatSlots(box); i++) {
		const W_CSSBox *f = floatAt(box, i);

		if (f && !layered(p, f))
			paintFlow(p, f, 1);
	}
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintFloats(p, child);
}

/* the lines in a box's flow: their inline boxes, text and atomic inlines; the markers */
static void paintLines(Painter *p, const W_CSSBox *box)
{
	if (box->inlines)
		paintInline(p, box, box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft],
			    box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->shift);
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (!layered(p, child))
			paintLines(p, child);
	if (box->marker)
		paintFlow(p, box->marker, 1);
}

/* a box and what it holds in the flow, the layered boxes in it left to their layers: the blocks' backgrounds, then
 * the floats, then the lines (CSS 2.1, appendix E, 4 to 7) */
static void paintFlow(Painter *p, const W_CSSBox *box, int background)
{
	paintBlocks(p, box, background);
	paintFloats(p, box);
	paintLines(p, box);
}

/* the layers of a stacking context: the layered boxes in it, not those inside the stacking contexts among them */
typedef struct {
	const W_CSSBox **boxes;
	int count, capacity;
} Layers;

static void addLayer(Layers *s, const W_CSSBox *box)
{
	if (s->count == s->capacity) {
		s->capacity = s->capacity ? s->capacity * 2 : 8;
		s->boxes = wrealloc(s->boxes, sizeof(*s->boxes) * s->capacity);
	}
	s->boxes[s->count++] = box;
}

static void collectLayers(const Painter *p, const W_CSSBox *box, Layers *s);

static void collectLayer(const Painter *p, const W_CSSBox *box, Layers *s)
{
	if (layered(p, box))
		addLayer(s, box);
	if (!stackingContext(p, box))
		collectLayers(p, box, s);
}

/* what a box holds: its children, the atomic inlines on its lines, the absolutely positioned boxes from it */
static void collectLayers(const Painter *p, const W_CSSBox *box, Layers *s)
{
	for (const W_CSSBox *child = box->first; child; child = child->next)
		collectLayer(p, child, s);
	for (int i = 0; i < box->outOfFlowCount; i++)
		collectLayer(p, box->outOfFlow[i], s);
	for (int i = 0; i < box->floatCount; i++)
		collectLayer(p, box->floats[i], s);
	if (box->inlines) {
		for (int i = 0; i < box->inlines->atomicCount; i++)
			collectLayer(p, box->inlines->atomics[i], s);
		for (int i = 0; i < box->inlines->anchorCount; i++)
			collectLayer(p, box->inlines->anchorBox[i], s);
	}
}

static int zOf(const W_CSSBox *box)
{
	return positioned(box) && box->hasZIndex ? box->zIndex : 0;
}

/* by z-index, then in tree order */
static int compareLayers(const void *a, const void *b)
{
	const W_CSSBox *x = *(const W_CSSBox *const *)a, *y = *(const W_CSSBox *const *)b;
	int zx = zOf(x), zy = zOf(y);

	if (zx != zy)
		return zx < zy ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order;
}

static void paintLayer(Painter *p, const W_CSSBox *box);

static void paintLayers(Painter *p, const Layers *s, int from, int to)
{
	for (int i = from; i < to; i++) {
		if (stackingContext(p, s->boxes[i]))
			paintLayer(p, s->boxes[i]);
		else
			/* positioned, z-index auto: painted as a stacking context would be, its layered boxes in ours */
			paintFlow(p, s->boxes[i], 1);
	}
}

/*
 * A stacking context in the order of CSS 2.1, appendix E: its background
 * and borders, its layers of negative z-index, the flow, then its
 * positioned boxes of z-index auto or 0 and its layers of positive
 * z-index, each in tree order. opacity paints it as a group.
 */
static void paintLayer(Painter *p, const W_CSSBox *box)
{
	double opacity = opacityOf(box);
	Layers s;
	int zero, positive;

	if (opacity <= 0)
		return;
	if (opacity < 1)
		W_DocBeginGroup(p->device, opacity, W_BlendNormal);
	memset(&s, 0, sizeof(s));
	collectLayers(p, box, &s);
	if (s.count > 1)
		qsort(s.boxes, s.count, sizeof(*s.boxes), compareLayers);
	for (zero = 0; zero < s.count && zOf(s.boxes[zero]) < 0; zero++)
		;
	for (positive = zero; positive < s.count && zOf(s.boxes[positive]) == 0; positive++)
		;
	paintOwn(p, box);
	paintLayers(p, &s, 0, zero);
	paintFlow(p, box, 0);
	paintLayers(p, &s, zero, s.count);
	wfree(s.boxes);
	if (opacity < 1)
		W_DocEndGroup(p->device);
}

void W_CSSPaintLayout(const W_CSSLayout *l, W_DocDevice *device, W_Matrix cssToPage)
{
	Painter p;

	p.l = l;
	p.device = device;
	p.toPage = cssToPage;
	if (l->canvas) {
		double rgba[4];

		if (W_CSSLayoutColor(l, l->canvas->style, W_CSSP_BackgroundColor, rgba))
			fillRect(&p, 0, 0, l->width, l->height, rgba);
	}
	if (l->root)
		paintLayer(&p, l->root);
}
