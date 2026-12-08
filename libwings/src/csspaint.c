/*
 * csspaint.c -- a laid out document painted through a device
 *
 * In the order of CSS 2.1, appendix E, for boxes in normal flow: the
 * canvas's background (the root's, or the body's: Backgrounds 3,
 * 2.11.2), then each block's background and borders before what it
 * holds; in a line, the backgrounds and borders of its inline boxes,
 * then the text, its decorations (Text Decoration 3: the lines of every
 * decorating box around it), and the atomic inlines on it, each painted
 * as a block of its own. opacity paints a box as a group; visibility:
 * hidden paints nothing of the box, its children by their own.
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

/* the borders of a border box; drawn: which sides (an inline box cut across lines has no start or end side) */
static void paintBorders(Painter *p, const W_CSSStyle *style, double x0, double y0, double x1, double y1,
			 const double w[4], const int drawn[4])
{
	for (int side = 0; side < 4; side++) {
		const char *s = W_CSSLayoutIdent(style, borderStyles[side]);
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

static void paintBox(Painter *p, const W_CSSBox *box, double ox, double oy);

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

static void paintInline(Painter *p, const W_CSSBox *container, double ox, double oy)
{
	const W_CSSInline *in = container->inlines;
	int atomic = 0;

	for (int l = 0; l < in->lineCount; l++) {
		const W_CSSLine *line = &in->lines[l];

		for (int f = line->firstFragment; f < line->firstFragment + line->fragmentCount; f++) {
			const W_CSSInlineFragment *frag = &in->fragments[f];
			const W_CSSInlineBox *b = frag->box;
			double x0 = ox + frag->x0, x1 = ox + frag->x1;
			double y0 = oy + frag->top - b->padding[W_CSSTop] - b->border[W_CSSTop];
			double y1 = oy + frag->bottom + b->padding[W_CSSBottom] + b->border[W_CSSBottom];
			int drawn[4] = { 1, frag->last, 1, frag->first };
			double border[4], padding[4];

			if (b->node == NULL || !visible(b->style))
				continue;
			memcpy(border, b->border, sizeof(border));
			memcpy(padding, b->padding, sizeof(padding));
			if (!frag->first)
				border[W_CSSLeft] = padding[W_CSSLeft] = 0;
			if (!frag->last)
				border[W_CSSRight] = padding[W_CSSRight] = 0;
			paintBackground(p, b->style, x0, y0, x1, y1, border, padding);
			paintBorders(p, b->style, x0, y0, x1, y1, border, drawn);
		}
		for (int r = line->firstRun; r < line->firstRun + line->runCount; r++)
			paintRun(p, container, &in->runs[r], ox, oy);
	}
	for (int i = 0; i < in->length; i++)
		if (in->text[i] == OBJECT_REPLACEMENT && atomic < in->atomicCount)
			paintBox(p, in->atomics[atomic++], ox, oy);
}

/* a box whose parent's content box is at (ox, oy) */
static void paintBox(Painter *p, const W_CSSBox *box, double ox, double oy)
{
	double x0 = ox + box->x, y0 = oy + box->y;
	double x1 = x0 + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight]
	    + box->border[W_CSSRight];
	double y1 = y0 + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom]
	    + box->border[W_CSSBottom];
	double cx = x0 + box->border[W_CSSLeft] + box->padding[W_CSSLeft], cy = y0 + box->border[W_CSSTop]
	    + box->padding[W_CSSTop];
	double opacity = 1;
	const W_CSSValue *o = NULL;
	int group;

	/* opacity is a number (or a percentage, computed to one) */
	if (box->node) {
		const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_Opacity);

		for (int i = 0; i < v->count; i++)
			if (v->items[i].type == W_CSSNumber)
				o = &v->items[i];
		if (o)
			opacity = fmin(1, fmax(0, o->number));
	}
	if (opacity <= 0)
		return;
	group = opacity < 1;
	if (group)
		W_DocBeginGroup(p->device, opacity, W_BlendNormal);
	if (box->node && visible(box->style)) {
		static const int all[4] = { 1, 1, 1, 1 };

		if (box != p->l->canvas)
			paintBackground(p, box->style, x0, y0, x1, y1, box->border, box->padding);
		paintBorders(p, box->style, x0, y0, x1, y1, box->border, all);
	}
	if (box->inlines)
		paintInline(p, box, cx, cy);
	for (const W_CSSBox *child = box->first; child; child = child->next)
		paintBox(p, child, cx, cy);
	if (box->marker)
		paintBox(p, box->marker, cx, cy);
	if (group)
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
		paintBox(&p, l->root, 0, 0);
}
