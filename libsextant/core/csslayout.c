/*
 * csslayout.c -- the box tree of a styled document and its block layout
 *
 * The boxes (CSS Display 3, 2; CSS 2.1, 9.2): each element its style, by
 * the cascade, and by its display the box it generates: none, a block
 * container (block, flow-root, list-item), a flex or grid container (its
 * children blockified into items, laid out by cssflex.c and cssgrid.c), a
 * table (its wrapper, the table box and
 * the boxes inside, the missing ones made anonymous: 17.2.1), an inline
 * box, an atomic inline (inline-block, inline-table and the other
 * inline-level block containers), or none but its children's (contents).
 * A block container's children are all block-level or all inline-level:
 * inline content among blocks goes into anonymous block boxes, and a
 * block inside an inline box cuts it in two (9.2.1.1), the parts taking
 * the inline boxes open around it. Content that is only collapsible white
 * space makes no anonymous box. The ::before and ::after of an element
 * with a string content are inline boxes (or blocks, by their display)
 * of that text.
 *
 * The block layout (CSS 2.1, 10.3.3, 10.4, 10.6.3, 10.7; Box Sizing 3):
 * widths and margins of blocks in normal flow, min and max widths,
 * box-sizing; heights from content, explicit, min and max; margins
 * collapsing (8.3.1) between siblings, a parent and its first and last
 * children, through empty boxes, never through a box that establishes a
 * block formatting context or has a border or padding there. The
 * margins not resolved yet are carried as a strut (their largest
 * positive one and their most negative one), with whether they belong to
 * a box above the current one; the first content resolves them.
 *
 * Positioning (CSS 2.1, 9.3, 9.4.3, 9.6, 10.1, 10.3.7, 10.6.4): a
 * relatively positioned box is moved from where the flow put it, the
 * flow untouched; an absolutely positioned one is out of the flow, a
 * block container of its own laid out once the flow is, in its
 * containing block (the padding box of its nearest positioned ancestor
 * box, or the viewport's; always the viewport's for fixed, the canvas
 * not scrolling), from its static position where its offsets are auto.
 * sticky is positioned without an offset: with nothing scrolled it
 * stays where it is. Every box then gets its place on the canvas.
 *
 * Floats (9.5, 9.5.1, 9.5.2, 10.3.5, 10.6.7): out of the flow, each a
 * block formatting context of its own as wide as its content asks
 * (shrink-to-fit), placed by the rules of 9.5.1 among the floats of its
 * block formatting context when the layout reaches where it was; a box
 * that clears floats goes below them; one that establishes a block
 * formatting context goes beside them, narrower, or lower until it
 * fits; a block formatting context is as tall as its floats.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "csscomputeP.h"
#include "csscounterP.h"
#include "htmlstyleP.h"
#include "casemapP.h"
#include "linebreakP.h"

#include "webbaseP.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* U+FFFC OBJECT REPLACEMENT CHARACTER: an atomic inline in the text of its line */
#define OBJECT_REPLACEMENT 0xFFFC
#define LINE_FEED 0x0A
#define RIGHT_SINGLE_QUOTATION_MARK 0x2019
/* the ASCII graphic characters and their fullwidth forms (U+FF01 to U+FF5E) */
#define FIRST_FULLWIDTH_ASCII 0x21
#define LAST_FULLWIDTH_ASCII 0x7E
#define FULLWIDTH_OFFSET 0xFEE0
/* how deep elements make boxes of their own: deeper, their text goes into the box around */
#define MAX_BOX_DEPTH W_CSS_MAX_NESTING
/* the default object size (Images 3, 5.1; CSS 2.1, 10.3.2 and 10.6.2): a replaced element's with no natural size */
#define DEFAULT_OBJECT_WIDTH 300
#define DEFAULT_OBJECT_HEIGHT 150

/* ------------------------------------------------------------------ */
/* Computed values                                                    */
/* ------------------------------------------------------------------ */

static const char propertyNames[W_CSSP_Count][32] = {
	"display", "margin-top", "margin-right", "margin-bottom", "margin-left",
	"padding-top", "padding-right", "padding-bottom", "padding-left",
	"border-top-width", "border-right-width", "border-bottom-width", "border-left-width",
	"border-top-style", "border-right-style", "border-bottom-style", "border-left-style",
	"border-top-color", "border-right-color", "border-bottom-color", "border-left-color",
	"width", "height", "min-width", "max-width", "min-height", "max-height",
	"box-sizing", "color", "background-color", "background-clip", "font-size",
	"line-height", "alignment-baseline", "baseline-shift", "white-space-collapse",
	"text-wrap-mode", "text-align-all", "text-align-last", "text-indent", "letter-spacing",
	"word-spacing", "tab-size", "text-transform", "word-break", "line-break",
	"overflow-wrap", "direction", "visibility", "opacity", "overflow-x",
	"overflow-y", "text-decoration-line", "text-decoration-color", "text-decoration-style",
	"text-decoration-thickness", "text-underline-offset", "content", "float",
	"position", "font-family", "font-weight", "font-style", "counter-reset", "counter-increment", "counter-set",
	"list-style-type", "list-style-position", "top", "right", "bottom", "left", "z-index", "clear",
	"border-collapse", "border-spacing", "table-layout", "caption-side", "empty-cells",
	"object-fit", "object-position", "aspect-ratio", "background-image",
	"background-position-x", "background-position-y", "background-size", "background-repeat",
	"background-origin", "background-attachment",
	"break-before", "break-after", "break-inside", "orphans", "widows", "page",
	"color-scheme",
	"flex-direction", "flex-wrap", "flex-grow", "flex-shrink", "flex-basis",
	"justify-content", "align-items", "align-self", "align-content", "row-gap",
	"column-gap", "order", "grid-template-columns", "grid-template-rows", "grid-template-areas",
	"grid-auto-columns", "grid-auto-rows", "grid-auto-flow", "grid-row-start", "grid-row-end",
	"grid-column-start", "grid-column-end", "justify-items", "justify-self",
	"transform", "transform-origin", "translate", "rotate", "scale",
	"outline-style", "outline-width", "outline-color", "outline-offset",
	"border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius",
	"border-bottom-left-radius",
	"filter", "clip-path", "box-shadow-color", "box-shadow-offset", "box-shadow-blur",
	"box-shadow-spread", "box-shadow-position",
};

static int propertyIndex[W_CSSP_Count];
static int indexed;

static int indexOf(W_CSSLayoutProperty property)
{
	if (!indexed) {
		for (int i = 0; i < W_CSSP_Count; i++)
			propertyIndex[i] = W_CSSPropertyIndex(propertyNames[i]);
		indexed = 1;
	}
	return propertyIndex[property];
}

const W_CSSValueList *W_CSSLayoutValue(const W_CSSStyle *style, W_CSSLayoutProperty property)
{
	static const W_CSSValueList empty;
	int index = indexOf(property);

	return index >= 0 ? W_CSSStyleValue(style, index) : &empty;
}

/* the one value of a list, whitespace around it left out; NULL when it holds none or more */
static const W_CSSValue *onlyValue(const W_CSSValueList *list)
{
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

const char *W_CSSLayoutIdent(const W_CSSStyle *style, W_CSSLayoutProperty property)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(style, property));

	return v && v->type == W_CSSIdent ? v->text : NULL;
}

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

/* a value in px: a computed length, a percentage of basis, calc() of both */
int W_CSSLayoutValueInPx(const W_CSSValue *v, double basis, double *px)
{
	W_CSSComputeContext x;

	if (v->type == W_CSSDimension && v->text && strcasecmp(v->text, "px") == 0) {
		*px = v->number;
		return 1;
	}
	if (v->type == W_CSSNumber && v->number == 0) {
		*px = 0;
		return 1;
	}
	if (v->type == W_CSSPercentage) {
		*px = v->number / 100 * basis;
		return 1;
	}
	memset(&x, 0, sizeof(x));
	/* a calc() of a length and a percentage is linear in its basis: with none, the smallest one leaves the length */
	x.percentBasis = basis > 0 ? basis : DBL_MIN;
	return W_CSSValueInPx(&x, v, px);
}

double W_CSSLayoutLength(const W_CSSStyle *style, W_CSSLayoutProperty property, double basis, int *isAuto)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(style, property));
	double px;

	if (isAuto)
		*isAuto = 0;
	if (v && v->type != W_CSSIdent && W_CSSLayoutValueInPx(v, basis, &px))
		return px;
	if (isAuto)
		*isAuto = 1;
	return 0;
}

double W_CSSLayoutFontSize(const W_CSSStyle *style)
{
	return W_CSSLayoutLength(style, W_CSSP_FontSize, 0, NULL);
}

/* the value names currentcolor somewhere (in light-dark(), color-mix()...) */
static int usesCurrentColor(const W_CSSValueList *list)
{
	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *v = &list->items[i];

		if (v->type == W_CSSIdent && strcasecmp(v->text, "currentcolor") == 0)
			return 1;
		if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && usesCurrentColor(&v->values))
			return 1;
	}
	return 0;
}

/*
 * The element's used color scheme is dark (CSS Color Adjust 1, 2.2):
 * the user's preferred one (prefers-color-scheme) when color-scheme
 * lists it, else the first of light and dark it lists. "normal", or no
 * scheme known, is light: the page did not say it can be shown dark.
 */
static int usedSchemeIsDark(const W_CSSLayout *layout, const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_ColorScheme);
	const W_CSSMediaEnvironment *media = W_CSSCascadeMedia(layout->cascade);
	const char *preferred = media->feature ? media->feature(media->data, "prefers-color-scheme") : NULL;
	int light = 0, dark = 0, first = 0;

	for (int i = 0; v && i < v->count; i++) {
		const W_CSSValue *one = &v->items[i];

		if (one->type != W_CSSIdent)
			continue;
		if (strcasecmp(one->text, "light") == 0) {
			light = 1;
			first = first ? first : 'l';
		} else if (strcasecmp(one->text, "dark") == 0) {
			dark = 1;
			first = first ? first : 'd';
		}
	}
	if (preferred && strcasecmp(preferred, "dark") == 0 && dark)
		return 1;
	if (preferred && strcasecmp(preferred, "light") == 0 && light)
		return 0;
	return first == 'd';
}

int W_CSSLayoutValueColor(const W_CSSLayout *layout, const W_CSSStyle *style, const W_CSSValueList *values,
			  double rgba[4])
{
	W_CSSColor color;
	W_CSSColorContext context;
	int ok;

	memset(&context, 0, sizeof(context));
	if (layout->options.platform) {
		context.systemColor = layout->options.platform->systemColor;
		context.data = layout->options.platform->data;
	}
	context.dark = usedSchemeIsDark(layout, style);
	/* currentcolor: the color property's, which itself has no currentcolor once computed */
	if (values != W_CSSLayoutValue(style, W_CSSP_Color) && usesCurrentColor(values)
	    && !W_CSSLayoutColor(layout, style, W_CSSP_Color, context.currentColor))
		return 0;
	if (!W_ParseCSSColor(values, &color))
		return 0;
	ok = W_CSSColorToSRGB(&color, &context, rgba);
	W_FreeCSSColor(&color);
	return ok;
}

int W_CSSLayoutColor(const W_CSSLayout *layout, const W_CSSStyle *style, W_CSSLayoutProperty property, double rgba[4])
{
	return W_CSSLayoutValueColor(layout, style, W_CSSLayoutValue(style, property), rgba);
}

/* ------------------------------------------------------------------ */
/* The box tree                                                       */
/* ------------------------------------------------------------------ */

/* what a display value makes (Display 3, 2) */
typedef enum {
	DisplayNone,
	DisplayContents,
	DisplayBlock,			/* a block-level block container */
	DisplayInline,			/* an inline box */
	DisplayAtomic			/* an inline-level block container */
} DisplayKind;

typedef struct {
	DisplayKind kind;
	int formattingRoot;		/* its inner display makes a new block formatting context */
	int table;			/* W_CSSTable*: a table (W_CSSTableBox), or an internal table part */
	int flex;			/* a flex container (flex, inline-flex) */
	int grid;			/* a grid container (grid, inline-grid) */
} Display;

static int hasIdent(const W_CSSValueList *list, const char *ident)
{
	for (int i = 0; i < list->count; i++)
		if (list->items[i].type == W_CSSIdent && strcasecmp(list->items[i].text, ident) == 0)
			return 1;
	return 0;
}

static Display displayOf(const W_CSSStyle *style)
{
	/* the inner displays that make a box establish a new formatting context (Display 3, 2.2) */
	static const char *const roots[] = { "flow-root", "table", "flex", "grid", "ruby" };
	/* the legacy single keywords of the inline-level ones (2.6) */
	static const char *const inlineLevel[] = { "inline-block", "inline-table", "inline-flex", "inline-grid" };
	/* the internal table displays (2.4), each a single keyword */
	static const struct {
		const char *name;
		int part;
	} parts[] = {
		{ "table-row-group", W_CSSTableRowGroup }, { "table-header-group", W_CSSTableHeaderGroup },
		{ "table-footer-group", W_CSSTableFooterGroup }, { "table-row", W_CSSTableRow },
		{ "table-cell", W_CSSTableCell }, { "table-column-group", W_CSSTableColumnGroup },
		{ "table-column", W_CSSTableColumn }, { "table-caption", W_CSSTableCaption },
	};
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_Display);
	Display d = { DisplayBlock, 0, W_CSSTableNone, 0, 0 };

	if (hasIdent(v, "none"))
		d.kind = DisplayNone;
	else if (hasIdent(v, "contents"))
		d.kind = DisplayContents;
	else {
		for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++)
			if (hasIdent(v, roots[i]))
				d.formattingRoot = 1;
		for (size_t i = 0; i < sizeof(inlineLevel) / sizeof(inlineLevel[0]); i++)
			if (hasIdent(v, inlineLevel[i]))
				d.kind = DisplayAtomic, d.formattingRoot = 1;
		if (d.kind != DisplayAtomic && hasIdent(v, "inline"))
			d.kind = d.formattingRoot ? DisplayAtomic : DisplayInline;
		if (d.kind == DisplayInline && hasIdent(v, "ruby"))
			d.kind = DisplayInline, d.formattingRoot = 0;
		if (hasIdent(v, "table") || hasIdent(v, "inline-table"))
			d.table = W_CSSTableBox;
		d.flex = hasIdent(v, "flex") || hasIdent(v, "inline-flex");
		d.grid = hasIdent(v, "grid") || hasIdent(v, "inline-grid");
		for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
			if (hasIdent(v, parts[i].name)) {
				d.table = parts[i].part;
				/* cells and captions are block containers of their own (17.4, 17.5) */
				d.formattingRoot = parts[i].part == W_CSSTableCell || parts[i].part == W_CSSTableCaption;
			}
	}
	return d;
}

/* the display of an element's own box: an inline widget an inline-block one (HTML, 15.5.12, 15.5.13, 15.5.16:
 * meter, progress, select and textarea "are expected to render as an inline-block box") */
static Display elementDisplay(const W_DomNode *e, const W_CSSStyle *style)
{
	static const char *const widgets[] = { "meter", "progress", "select", "textarea" };
	Display d = displayOf(style);

	if (d.kind != DisplayInline || d.formattingRoot || e == NULL)
		return d;
	for (size_t i = 0; i < sizeof(widgets) / sizeof(widgets[0]); i++)
		if (W_DomIsHTML(e, widgets[i])) {
			d.kind = DisplayAtomic;
			d.formattingRoot = 1;
		}
	return d;
}

/* a box that establishes a new block formatting context (CSS 2.1, 9.4.1; Display 3, 3.1) */
static int establishesContext(const W_CSSStyle *style, Display d)
{
	const char *x = W_CSSLayoutIdent(style, W_CSSP_OverflowX), *y = W_CSSLayoutIdent(style, W_CSSP_OverflowY);
	int clips = (x && strcasecmp(x, "visible") != 0 && strcasecmp(x, "clip") != 0)
	    || (y && strcasecmp(y, "visible") != 0 && strcasecmp(y, "clip") != 0);

	return d.formattingRoot || d.kind == DisplayAtomic || clips;
}

static W_CSSStyle *keepStyle(W_CSSLayout *l, W_CSSStyle *style)
{
	if (l->styleCount == l->styleCapacity) {
		l->styleCapacity = l->styleCapacity ? l->styleCapacity * 2 : 64;
		l->styles = SX_Realloc(l->styles, sizeof(W_CSSStyle *) * l->styleCapacity);
	}
	l->styles[l->styleCount++] = style;
	return style;
}

/* an element's or pseudo-element's style: the one computed before the boxes, or computed now */
static W_CSSStyle *styleFor(W_CSSLayout *l, const W_DomNode *element, const W_CSSStyle *parent,
			    W_CSSPseudoElement pseudo)
{
	W_CSSStyle *style = W_CSSKeptStyle(l, element, pseudo);

	if (style == NULL) {
		/* the previous layout's, when made against the same parent: then the same style */
		style = l->previous ? W_CSSTakeKeptStyle(l->previous, element, pseudo, parent) : NULL;
		if (style == NULL)
			style = W_CSSComputeStyle(l->cascade, element, parent, pseudo);
		keepStyle(l, style);
		W_CSSKeepStyle(l, element, pseudo, style);
	}
	return style;
}

static int positionOf(const W_CSSStyle *style);

static W_CSSBox *newBox(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style)
{
	W_CSSBox *box = SX_Alloc(sizeof(W_CSSBox));

	memset(box, 0, sizeof(*box));
	box->order = l->boxCount++;
	box->node = node;
	box->style = style;
	if (node) {
		const W_CSSValue *z = onlyValue(W_CSSLayoutValue(style, W_CSSP_ZIndex));

		box->position = positionOf(style);
		if (z && z->type == W_CSSNumber && z->integer) {
			box->hasZIndex = 1;
			box->zIndex = z->number > INT_MAX ? INT_MAX : z->number < INT_MIN ? INT_MIN : (int)z->number;
		}
	}
	return box;
}

static void appendBox(W_CSSBox *parent, W_CSSBox *child)
{
	child->parent = parent;
	if (parent->last)
		parent->last->next = child;
	else
		parent->first = child;
	parent->last = child;
}

static void freeBox(W_CSSBox *box)
{
	while (box) {
		W_CSSBox *next = box->next;

		freeBox(box->first);
		if (box->inlines) {
			/* the atomic inlines on its lines are its own too */
			for (int i = 0; i < box->inlines->atomicCount; i++)
				freeBox(box->inlines->atomics[i]);
			/* and the floats from them (the absolutely positioned ones are the layout's) */
			for (int i = 0; i < box->inlines->anchorCount; i++)
				if (box->inlines->anchorBox[i]->floating)
					freeBox(box->inlines->anchorBox[i]);
			W_CSSFreeInline(box->inlines);
		}
		freeBox(box->marker);
		SX_Free(box->outOfFlow);
		for (int i = 0; i < box->floatCount; i++)
			freeBox(box->floats[i]);
		SX_Free(box->floats);
		if (box->tablePart == W_CSSTableBox) {
			freeBox(box->table->columnBoxes);
			W_CSSFreeTable(box->table);
		}
		SX_Free(box);
		box = next;
	}
}

static W_CSSInlineBox *newInlineBox(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style,
				    W_CSSInlineBox *parent)
{
	W_CSSInlineBox *box = SX_Alloc(sizeof(W_CSSInlineBox));

	memset(box, 0, sizeof(*box));
	box->node = node;
	box->style = style;
	box->parent = parent;
	if (l->inlineBoxCount == l->inlineBoxCapacity) {
		l->inlineBoxCapacity = l->inlineBoxCapacity ? l->inlineBoxCapacity * 2 : 64;
		l->inlineBoxes = SX_Realloc(l->inlineBoxes, sizeof(W_CSSInlineBox *) * l->inlineBoxCapacity);
	}
	l->inlineBoxes[l->inlineBoxCount++] = box;
	return box;
}

/* how white space is handled (Text 4, 4.1: white-space-collapse) */
typedef enum {
	CollapseSpaces,			/* collapse */
	PreserveBreaks,			/* preserve-breaks: spaces collapse, segment breaks stay */
	PreserveAll			/* preserve, break-spaces, preserve-spaces */
} SpaceMode;

static SpaceMode spaceModeOf(const W_CSSStyle *style)
{
	const char *v = W_CSSLayoutIdent(style, W_CSSP_WhiteSpaceCollapse);

	if (v == NULL || strcasecmp(v, "collapse") == 0)
		return CollapseSpaces;
	if (strcasecmp(v, "preserve-breaks") == 0)
		return PreserveBreaks;
	return PreserveAll;
}

static int wraps(const W_CSSStyle *style)
{
	return !identIs(style, W_CSSP_TextWrapMode, "nowrap");
}

/* the inline content of a container being built */
typedef struct {
	W_CSSInline *in;
	int capacity, boxCapacity, atomicCapacity;
	int spaceBefore;		/* the last character is a collapsible space (or nothing yet: the line start) */
	int segmentBreak;		/* ... that came from a segment break, at index breakAt */
	int breakAt;
	int content;			/* something other than collapsible spaces is in it */
	int inWord;			/* the last character is of a word (capitalize: text-transform) */
	W_CSSInlineBox *root;
} InlineBuilder;

static void startInline(W_CSSLayout *l, InlineBuilder *b, const W_CSSStyle *containerStyle)
{
	memset(b, 0, sizeof(*b));
	b->in = SX_Alloc(sizeof(W_CSSInline));
	memset(b->in, 0, sizeof(W_CSSInline));
	b->root = newInlineBox(l, NULL, containerStyle, NULL);
	b->spaceBefore = 1;
	b->boxCapacity = 8;
	b->in->boxes = SX_Alloc(sizeof(W_CSSInlineBox *) * b->boxCapacity);
	b->in->boxes[b->in->boxCount++] = b->root;
}

static void addChar(InlineBuilder *b, unsigned cp, unsigned char flags, W_CSSInlineBox *owner)
{
	W_CSSInline *in = b->in;

	if (in->length == b->capacity) {
		b->capacity = b->capacity ? b->capacity * 2 : 64;
		in->text = SX_Realloc(in->text, sizeof(unsigned) * b->capacity);
		in->flags = SX_Realloc(in->flags, b->capacity);
		in->owner = SX_Realloc(in->owner, sizeof(W_CSSInlineBox *) * b->capacity);
	}
	in->text[in->length] = cp;
	in->flags[in->length] = flags;
	in->owner[in->length] = owner;
	in->length++;
	if (!(flags & W_CSS_CHAR_COLLAPSIBLE))
		b->content = 1;
}

static void addEdge(InlineBuilder *b, W_CSSInlineBox *box, int open)
{
	W_CSSInline *in = b->in;

	if (in->edgeCount == in->edgeCapacity) {
		in->edgeCapacity = in->edgeCapacity ? in->edgeCapacity * 2 : 16;
		in->edges = SX_Realloc(in->edges, sizeof(W_CSSEdge) * in->edgeCapacity);
	}
	in->edges[in->edgeCount].position = in->length;
	in->edges[in->edgeCount].open = open;
	in->edges[in->edgeCount].box = box;
	in->edgeCount++;
	if (open) {
		if (in->boxCount == b->boxCapacity) {
			b->boxCapacity *= 2;
			in->boxes = SX_Realloc(in->boxes, sizeof(W_CSSInlineBox *) * b->boxCapacity);
		}
		in->boxes[in->boxCount++] = box;
	}
}

static int isEastAsianWide(unsigned cp)
{
	unsigned flags;
	W_LineBreakClass c = W_LineBreakClassOf(cp, &flags);

	/* Hangul keeps its spaces (Text 3, 4.1.3) */
	return (flags & W_LB_EAST_ASIAN) && c != W_LB_H2 && c != W_LB_H3 && c != W_LB_JL && c != W_LB_JV
	    && c != W_LB_JT;
}

/* a character of text, white space processed (Text 3, 4.1.1) */
static void addTextChar(InlineBuilder *b, unsigned cp, SpaceMode mode, int wrap, W_CSSInlineBox *owner)
{
	int space = cp == ' ' || cp == '\t';

	if (cp == '\r' || cp == '\f')
		cp = LINE_FEED, space = 0;
	if (mode == PreserveAll) {
		if (cp == LINE_FEED)
			addChar(b, cp, W_CSS_CHAR_FORCED, owner);
		else
			addChar(b, cp, cp == '\t' ? W_CSS_CHAR_TAB | (wrap ? W_CSS_CHAR_HANGS : 0)
				: cp == ' ' && wrap ? W_CSS_CHAR_HANGS : 0, owner);
		b->spaceBefore = 0;
		return;
	}
	if (cp == LINE_FEED) {
		/* the spaces before a segment break go */
		while (b->in->length > 0 && (b->in->flags[b->in->length - 1] & W_CSS_CHAR_COLLAPSIBLE)
		       && !b->segmentBreak)
			b->in->length--;
		if (mode == PreserveBreaks) {
			addChar(b, cp, W_CSS_CHAR_FORCED, owner);
			b->spaceBefore = 1;
			b->segmentBreak = 0;
			return;
		}
		if (b->in->length > 0 && b->in->flags[b->in->length - 1] & W_CSS_CHAR_COLLAPSIBLE)
			return;
		/* a segment break is a space, unless both its neighbours are East Asian wide (4.1.3) */
		b->segmentBreak = 1;
		b->breakAt = b->in->length;
		if (!b->spaceBefore)
			addChar(b, ' ', W_CSS_CHAR_COLLAPSIBLE, owner);
		b->spaceBefore = 1;
		return;
	}
	if (space) {
		if (b->spaceBefore)
			return;
		addChar(b, ' ', W_CSS_CHAR_COLLAPSIBLE, owner);
		b->spaceBefore = 1;
		return;
	}
	if (b->segmentBreak && b->breakAt > 0 && b->breakAt < b->in->length && isEastAsianWide(cp)
	    && isEastAsianWide(b->in->text[b->breakAt - 1])) {
		memmove(b->in->text + b->breakAt, b->in->text + b->breakAt + 1,
			sizeof(unsigned) * (b->in->length - b->breakAt - 1));
		memmove(b->in->flags + b->breakAt, b->in->flags + b->breakAt + 1, b->in->length - b->breakAt - 1);
		memmove(b->in->owner + b->breakAt, b->in->owner + b->breakAt + 1,
			sizeof(W_CSSInlineBox *) * (b->in->length - b->breakAt - 1));
		b->in->length--;
		for (int i = 0; i < b->in->edgeCount; i++)
			if (b->in->edges[i].position > b->breakAt)
				b->in->edges[i].position--;
	}
	b->segmentBreak = 0;
	addChar(b, cp, 0, owner);
	b->spaceBefore = 0;
}

/* text-transform (Text 3, 2.1): the case a style puts its text in, whether it makes it full width */
typedef enum { TransformNone, TransformUpper, TransformLower, TransformCapitalize } CaseTransform;

static CaseTransform caseTransformOf(const W_CSSStyle *style, int *fullWidth)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_TextTransform);

	*fullWidth = hasIdent(v, "full-width");
	return hasIdent(v, "uppercase") ? TransformUpper : hasIdent(v, "lowercase") ? TransformLower
	    : hasIdent(v, "capitalize") ? TransformCapitalize : TransformNone;
}

/*
 * A character of a word, for capitalize: a letter, a digit or a mark by
 * its line breaking class (UAX #14: the alphabetic, numeric, ideographic,
 * syllabic and combining ones); an apostrophe inside a word (don't) too.
 */
static int wordCharacter(unsigned cp, int inWord)
{
	unsigned flags;

	if (cp < 0x80 && ((cp | 0x20) - 'a' < 26 || cp - '0' < 10))
		return 1;
	if (cp == '\'' || cp == RIGHT_SINGLE_QUOTATION_MARK)
		return inWord;
	switch (W_LineBreakClassOf(cp, &flags)) {
	case W_LB_AL: case W_LB_HL: case W_LB_NU: case W_LB_CM: case W_LB_ZWJ: case W_LB_SA: case W_LB_ID:
	case W_LB_AI: case W_LB_CJ: case W_LB_JL: case W_LB_JV: case W_LB_JT: case W_LB_H2: case W_LB_H3:
	case W_LB_AK: case W_LB_AP: case W_LB_AS: case W_LB_VF: case W_LB_VI:
		return 1;
	default:
		return 0;
	}
}

static void addText(InlineBuilder *b, const char *text, size_t length, const W_CSSStyle *style, W_CSSInlineBox *owner)
{
	SpaceMode mode = spaceModeOf(style);
	int wrap = wraps(style);
	size_t i = 0;
	int fullWidth;
	CaseTransform transform = caseTransformOf(style, &fullWidth);

	while (i < length) {
		unsigned char c = (unsigned char)text[i];
		unsigned cp;
		int extra;

		if (c < 0x80)
			cp = c, extra = 0;
		else if ((c & 0xE0) == 0xC0)
			cp = c & 0x1F, extra = 1;
		else if ((c & 0xF0) == 0xE0)
			cp = c & 0x0F, extra = 2;
		else
			cp = c & 0x07, extra = 3;
		i++;
		while (extra-- > 0 && i < length)
			cp = cp << 6 | ((unsigned char)text[i++] & 0x3F);
		/* full-width: the ASCII graphic characters as their fullwidth forms (U+FF01 to U+FF5E) */
		if (fullWidth && cp >= FIRST_FULLWIDTH_ASCII && cp <= LAST_FULLWIDTH_ASCII)
			cp += FULLWIDTH_OFFSET;
		{
			unsigned mapped[W_CASE_MAX];
			int word = wordCharacter(cp, b->inWord), n = 1;

			mapped[0] = cp;
			if (transform == TransformUpper)
				n = W_CaseMap(cp, W_CaseUpper, mapped);
			else if (transform == TransformLower)
				n = W_CaseMap(cp, W_CaseLower, mapped);
			else if (transform == TransformCapitalize && word && !b->inWord)
				/* the first letter of a word in title case */
				n = W_CaseMap(cp, W_CaseTitle, mapped);
			b->inWord = word;
			for (int k = 0; k < n; k++)
				addTextChar(b, mapped[k], mode, wrap, owner);
		}
	}
}

static void addAtomic(InlineBuilder *b, W_CSSBox *box, W_CSSInlineBox *owner)
{
	W_CSSInline *in = b->in;

	if (in->atomicCount == b->atomicCapacity) {
		b->atomicCapacity = b->atomicCapacity ? b->atomicCapacity * 2 : 4;
		in->atomics = SX_Realloc(in->atomics, sizeof(W_CSSBox *) * b->atomicCapacity);
	}
	in->atomics[in->atomicCount++] = box;
	addChar(b, OBJECT_REPLACEMENT, 0, owner);
	b->inWord = 0;
	b->spaceBefore = 0;
	b->segmentBreak = 0;
}

/* the inline content built so far: kept (the container's), or dropped when it is only collapsible spaces */
static W_CSSInline *finishInline(InlineBuilder *b, int keepEmpty)
{
	W_CSSInline *in = b->in;

	b->in = NULL;
	if (!b->content && !keepEmpty && in->anchorCount == 0) {
		W_CSSFreeInline(in);
		return NULL;
	}
	return in;
}

/* the generation of a block container's children */
typedef struct {
	W_CSSLayout *l;
	W_CSSBox *container;
	InlineBuilder inl;
	int haveInline;
	W_CSSInlineBox *open[W_CSS_MAX_NESTING];	/* the inline boxes open, outermost first */
	int depth;
	struct TableBuilder *table;	/* an anonymous table open around internal table boxes among the children */
} Builder;

static void buildChildren(Builder *g, const W_DomNode *element, const W_CSSStyle *style, W_CSSInlineBox *owner);
static W_CSSBox *buildBlock(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, Display d);
static W_CSSBox *buildTable(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText);
static int rightToLeft(const W_CSSStyle *style);
static int floatOf(const W_CSSStyle *style, const W_CSSStyle *container);
static void closeTable(Builder *g);

static W_CSSInlineBox *currentOwner(Builder *g)
{
	if (g->table)
		closeTable(g);
	if (!g->haveInline) {
		startInline(g->l, &g->inl, g->container->style);
		g->haveInline = 1;
	}
	return g->depth > 0 ? g->open[g->depth - 1] : g->inl.root;
}

/* a block-level child: the inline content before it into an anonymous block, the inline boxes open cut around it */
static void addBlockChild(Builder *g, W_CSSBox *child)
{
	W_CSSInlineBox *again[W_CSS_MAX_NESTING];
	int depth;

	if (g->table)
		closeTable(g);
	depth = g->depth;
	if (g->haveInline) {
		W_CSSInline *in;

		for (int i = depth - 1; i >= 0; i--) {
			g->open[i]->noEnd = 1;
			addEdge(&g->inl, g->open[i], 0);
		}
		in = finishInline(&g->inl, 0);
		g->haveInline = 0;
		if (in) {
			W_CSSBox *anonymous = newBox(g->l, NULL, g->container->style);

			anonymous->inlines = in;
			appendBox(g->container, anonymous);
		}
	}
	appendBox(g->container, child);
	if (depth > 0) {
		W_CSSInlineBox *parent = NULL;

		currentOwner(g);
		for (int i = 0; i < depth; i++) {
			again[i] = newInlineBox(g->l, g->open[i]->node, g->open[i]->style, parent ? parent : g->inl.root);
			again[i]->noStart = 1;
			addEdge(&g->inl, again[i], 1);
			parent = again[i];
		}
		memcpy(g->open, again, sizeof(W_CSSInlineBox *) * depth);
	}
}

/* ------------------------------------------------------------------ */
/* Styles, counters and generated content, before the boxes           */
/* ------------------------------------------------------------------ */

static int rendersChildren(const W_DomNode *element);

static int isListItem(const W_CSSStyle *style)
{
	return hasIdent(W_CSSLayoutValue(style, W_CSSP_Display), "list-item");
}

static void generateChildren(W_CSSLayout *l, const W_DomNode *element, const W_CSSStyle *style, int depth);

/* ::before or ::after: a pseudo-element that makes no box changes no counter (Lists 3, 4.5) */
static void generatePseudo(W_CSSLayout *l, const W_DomNode *element, const W_CSSStyle *style, W_CSSPseudoElement which,
			   int depth)
{
	W_CSSStyle *pseudo;

	if (!W_CSSCascadeMayMatchPseudo(l->cascade, element, which))
		return;
	pseudo = styleFor(l, element, style, which);
	if (!W_CSSHasContent(pseudo) || displayOf(pseudo).kind == DisplayNone)
		return;
	W_CSSApplyCounters(l, pseudo, depth + 1, 0);
	W_CSSRecordContent(l, element, which, pseudo, depth + 1);
}

/*
 * An element that makes a box, depth deep, and what is in it, walked as
 * the boxes will be built (buildElement): its counters, then its
 * marker's, ::before's, its children's and ::after's, in tree order
 */
static void generate(W_CSSLayout *l, const W_DomNode *element, const W_CSSStyle *style, int depth)
{
	Display d = elementDisplay(element, style);

	W_CSSApplyCounters(l, style, depth, isListItem(style));
	if (d.kind == DisplayContents) {
		generateChildren(l, element, style, depth);
		return;
	}
	/* an image (its text alternative) and a line break hold nothing more */
	if (W_DomIsHTML(element, "img") || (d.kind == DisplayInline && W_DomIsHTML(element, "br")))
		return;
	if (d.kind != DisplayInline && isListItem(style)) {
		W_CSSStyle *marker = styleFor(l, element, style, W_CSSPseudoMarker);
		const W_CSSValue *content = onlyValue(W_CSSLayoutValue(marker, W_CSSP_Content));

		if (!(content && content->type == W_CSSIdent && strcasecmp(content->text, "none") == 0)) {
			W_CSSApplyCounters(l, marker, depth + 1, 0);
			W_CSSRecordMarker(l, element, marker, depth + 1);
		}
	}
	generateChildren(l, element, style, depth);
}

static void generateChildren(W_CSSLayout *l, const W_DomNode *element, const W_CSSStyle *style, int depth)
{
	if (!rendersChildren(element))
		return;
	generatePseudo(l, element, style, W_CSSPseudoBefore, depth);
	/* deeper, elements make no boxes: their text goes into the box around (flattenText) */
	if (depth < MAX_BOX_DEPTH)
		for (const W_DomNode *n = element->first; n; n = n->next) {
			W_CSSStyle *child;

			if (n->type != W_DomElement)
				continue;
			child = styleFor(l, n, style, W_CSSNoPseudoElement);
			if (displayOf(child).kind == DisplayNone)
				continue;
			generate(l, n, child, depth + 1);
			W_CSSEndCounterScopes(l, depth + 1);
		}
	generatePseudo(l, element, style, W_CSSPseudoAfter, depth);
}


/* an inline box of an element (or of a pseudo-element, its text given) into the container being built */
static void buildInline(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText,
			W_CSSInlineBox *owner)
{
	W_CSSInlineBox *box;

	currentOwner(g);
	box = newInlineBox(g->l, node, style, g->depth > 0 ? g->open[g->depth - 1] : g->inl.root);
	if (g->depth == W_CSS_MAX_NESTING) {
		/* deeper than any document: the content goes into the box around */
		if (pseudoText)
			addText(&g->inl, pseudoText, strlen(pseudoText), style, owner);
		else
			buildChildren(g, node, style, owner);
		return;
	}
	addEdge(&g->inl, box, 1);
	g->open[g->depth++] = box;
	if (pseudoText)
		addText(&g->inl, pseudoText, strlen(pseudoText), style, box);
	else if (W_DomIsHTML(node, "br"))
		/* a line break: a preserved segment break (HTML Standard, 15.3.1) */
		addChar(&g->inl, LINE_FEED, W_CSS_CHAR_FORCED, box), g->inl.spaceBefore = 1;
	else if (W_DomIsHTML(node, "img")) {
		/* an image not drawn yet: its text alternative */
		const char *alt = W_DomAttributeValue(node, "alt");

		if (alt)
			addText(&g->inl, alt, strlen(alt), style, box);
	} else
		buildChildren(g, node, style, box);
	/* the box may have been cut by a block since: close the part open now */
	addEdge(&g->inl, g->open[g->depth - 1], 0);
	g->depth--;
}

/* an element's box (or a pseudo-element's, its text given) into the container being built */
static int positionOf(const W_CSSStyle *style)
{
	static const char *const names[] = { "static", "relative", "absolute", "fixed", "sticky" };
	const char *v = W_CSSLayoutIdent(style, W_CSSP_Position);

	for (int i = 0; v && i < (int)(sizeof(names) / sizeof(names[0])); i++)
		if (strcasecmp(v, names[i]) == 0)
			return i;
	return W_CSSPositionStatic;
}

static void *grow(void *items, int count, size_t size)
{
	/* the capacity is the next power of two: grown when the count reaches one */
	if (count == 0 || (count & (count - 1)) == 0)
		items = SX_Realloc(items, size * (count ? count * 2 : 4));
	return items;
}

/*
 * Where a box out of the flow was: a place in the inline content being
 * built, or after the block-level child it follows (into list)
 */
static void anchorOutOfFlow(Builder *g, W_CSSBox *box, W_CSSBox ***list, int *count)
{
	if (!g->container->flex && !g->container->grid && (g->haveInline || g->depth > 0)) {
		W_CSSInline *in;

		currentOwner(g);
		in = g->inl.in;
		in->anchorIndex = grow(in->anchorIndex, in->anchorCount, sizeof(int));
		in->anchorBox = grow(in->anchorBox, in->anchorCount, sizeof(W_CSSBox *));
		in->anchorIndex[in->anchorCount] = in->length;
		in->anchorBox[in->anchorCount++] = box;
	} else {
		/* in a flex or grid container: where its content box starts, as if it were the only item (Flexbox 1,
		 * 4.1; Grid 2, 9.1) */
		box->anchorPrevious = g->container->flex || g->container->grid ? NULL : g->container->last;
		*list = grow(*list, *count, sizeof(W_CSSBox *));
		(*list)[(*count)++] = box;
	}
}

/*
 * An absolutely positioned element (CSS 2.1, 9.6, 10.3.7, 10.6.4): out of
 * the flow, a block container of its own (Display 3, 2.7), laid out once
 * the flow is (layoutPositioned). Where it would have been in the flow,
 * its static position, is kept: a place in the inline content being
 * built, or the block-level child before it.
 */
static void buildPositioned(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText,
			    Display d)
{
	W_CSSLayout *l = g->l;
	W_CSSBox *containing = l->containingBlock, *box;
	int index, blockLevel = d.kind != DisplayInline && d.kind != DisplayAtomic;

	/* its place in the list before what it holds: the containing ones come first */
	l->positioned = grow(l->positioned, l->positionedCount, sizeof(W_CSSBox *));
	index = l->positionedCount++;
	l->positioned[index] = NULL;
	d.kind = DisplayBlock;
	/* blockified (CSS 2.1, 9.7): an internal table box becomes a block, a table stays one */
	if (d.table != W_CSSTableBox)
		d.table = W_CSSTableNone;
	d.formattingRoot = 1;
	if (d.table == W_CSSTableBox)
		box = buildTable(l, node, style, pseudoText);
	else if (pseudoText) {
		InlineBuilder b;

		box = newBox(l, node, style);
		startInline(l, &b, style);
		addText(&b, pseudoText, strlen(pseudoText), style, b.root);
		box->inlines = finishInline(&b, 0);
	} else
		box = buildBlock(l, node, style, d);
	box->formattingRoot = 1;
	box->containingBlock = box->position == W_CSSPositionFixed ? NULL : containing;
	box->blockLevel = blockLevel;
	box->staticRtl = rightToLeft(g->container->style);
	l->positioned[index] = box;
	anchorOutOfFlow(g, box, &g->container->outOfFlow, &g->container->outOfFlowCount);
}

/*
 * A float (CSS 2.1, 9.5): out of the flow, a block container of its own
 * that establishes a block formatting context, placed when the layout
 * comes to where it was (W_CSSPlaceFloat).
 */
static void buildFloat(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText, Display d,
		       int side)
{
	W_CSSLayout *l = g->l;
	W_CSSBox *box;

	d.kind = DisplayBlock;
	if (d.table != W_CSSTableBox)
		d.table = W_CSSTableNone;
	d.formattingRoot = 1;
	if (d.table == W_CSSTableBox)
		box = buildTable(l, node, style, pseudoText);
	else if (pseudoText) {
		InlineBuilder b;

		box = newBox(l, node, style);
		startInline(l, &b, style);
		addText(&b, pseudoText, strlen(pseudoText), style, b.root);
		box->inlines = finishInline(&b, 0);
	} else
		box = buildBlock(l, node, style, d);
	box->formattingRoot = 1;
	box->floating = side;
	anchorOutOfFlow(g, box, &g->container->floats, &g->container->floatCount);
}

/* an internal table box in the flow (not floated nor positioned: those are blocks) */
static int internalTablePart(const W_CSSStyle *style, Display d, const W_CSSStyle *container)
{
	int position = positionOf(style);

	return d.table != W_CSSTableNone && d.table != W_CSSTableBox && position != W_CSSPositionAbsolute
	    && position != W_CSSPositionFixed && floatOf(style, container) == W_CSSFloatNone;
}

static void tableInFlow(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText);

/*
 * The image a replaced element shows: an img's (HTML Standard, 4.8.3,
 * src), an outermost svg element (SVG 2, 5.1.2) as an image of its own.
 * NULL when it shows none: an img whose image cannot be had is its text
 * alternative instead (15.4.2).
 */
static W_CSSImage *replacedImage(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style)
{
	if (node == NULL || node->type != W_DomElement)
		return NULL;
	if (node == l->replacedNode)
		return l->replacedImage;
	l->replacedNode = node;
	l->replacedImage = NULL;
	l->replacedDensity = 1;
	if (W_DomIsHTML(node, "img")) {
		char *source = W_CSSImageSource(l, node, &l->replacedDensity);

		l->replacedImage = W_CSSLayoutImage(l, source);
		SX_Free(source);
	} else if (node->ns == W_DomNamespaceSVG && strcmp(node->name, "svg") == 0
		 && !(node->parent && node->parent->type == W_DomElement && node->parent->ns == W_DomNamespaceSVG))
		l->replacedImage = W_CSSInlineSVG(l, node, style);
	return l->replacedImage;
}

static void buildElement(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText,
			 W_CSSInlineBox *owner)
{
	Display d = elementDisplay(pseudoText ? NULL : node, style);

	if (d.kind == DisplayNone)
		return;
	if (!pseudoText && replacedImage(g->l, node, style)) {
		/* a replaced element: no children, no contents of its own (Display 3, 2.5), inline ones atomic */
		if (d.kind == DisplayContents)
			return;
		if (d.kind == DisplayInline)
			d.kind = DisplayAtomic;
	}
	if (d.kind == DisplayContents) {
		if (pseudoText)
			addText(&g->inl, pseudoText, strlen(pseudoText), style, currentOwner(g));
		else
			buildChildren(g, node, style, owner);
		return;
	}
	/* internal table boxes among other boxes: an anonymous table around them (CSS 2.1, 17.2.1, 3) */
	if (internalTablePart(style, d, g->container->style)) {
		tableInFlow(g, node, style, pseudoText);
		return;
	}
	if (g->table)
		closeTable(g);
	if (positionOf(style) == W_CSSPositionAbsolute || positionOf(style) == W_CSSPositionFixed) {
		buildPositioned(g, node, style, pseudoText, d);
		return;
	}
	if (g->container->flex || g->container->grid) {
		/* a flex or grid item: blockified (Display 3, 2.7), not floated, a formatting context of its own (Flexbox 1,
		 * 4; Grid 2, 6) */
		if (d.kind == DisplayInline || d.kind == DisplayAtomic)
			d.kind = DisplayBlock;
		d.formattingRoot = 1;
	} else if (floatOf(style, g->container->style) != W_CSSFloatNone) {
		buildFloat(g, node, style, pseudoText, d, floatOf(style, g->container->style));
		return;
	}
	if (d.kind == DisplayInline) {
		buildInline(g, node, style, pseudoText, owner);
		return;
	}
	{
		W_CSSBox *child;

		if (d.table == W_CSSTableBox)
			child = buildTable(g->l, node, style, pseudoText);
		else if (pseudoText) {
			child = newBox(g->l, node, style);
			child->formattingRoot = establishesContext(style, d);
			{
				InlineBuilder b;

				startInline(g->l, &b, style);
				addText(&b, pseudoText, strlen(pseudoText), style, b.root);
				child->inlines = finishInline(&b, 0);
			}
		} else
			child = buildBlock(g->l, node, style, d);
		if (d.kind == DisplayAtomic) {
			child->atomic = 1;
			addAtomic(&g->inl, child, currentOwner(g));
		} else
			addBlockChild(g, child);
	}
}

static int rendersChildren(const W_DomNode *element)
{
	/* SVG is not drawn here yet: its text is no text of the page */
	return element->ns != W_DomNamespaceSVG;
}

/* ::before or ::after of an element: a box of the text its content made, if any */
static void buildPseudo(Builder *g, const W_DomNode *element, const W_CSSStyle *style, W_CSSPseudoElement which,
			W_CSSInlineBox *owner)
{
	const char *text = W_CSSGeneratedText(g->l, element, which);

	if (text)
		buildElement(g, element, styleFor(g->l, element, style, which), text, owner);
}

/*
 * A list item's ::marker (Lists 3, 3), of the text it made. Inside, an
 * inline box before the item's other content; outside, a box of its own
 * beside the item, placed once the item is laid out (placeMarker).
 */
static void buildMarker(Builder *g, const W_DomNode *element, const W_CSSStyle *style)
{
	W_CSSLayout *l = g->l;
	const char *text = W_CSSGeneratedText(l, element, W_CSSPseudoMarker);
	W_CSSStyle *marker;
	const char *position;

	if (text == NULL)
		return;
	marker = styleFor(l, element, style, W_CSSPseudoMarker);
	position = W_CSSLayoutIdent(marker, W_CSSP_ListStylePosition);
	if (position && strcasecmp(position, "inside") == 0)
		/* display does not apply to a marker: it is inline */
		buildInline(g, element, marker, text, NULL);
	else {
		W_CSSBox *box = newBox(l, element, marker);
		InlineBuilder b;

		/* position does not apply to a marker */
		box->position = W_CSSPositionStatic;
		box->hasZIndex = 0;
		box->formattingRoot = 1;
		startInline(l, &b, marker);
		addText(&b, text, strlen(text), marker, b.root);
		box->inlines = finishInline(&b, 0);
		g->container->marker = box;
	}
}

/*
 * The text under an element nested deeper than any document is: into the
 * box around it, in tree order, without recursing (a hostile file may
 * nest hundreds of thousands of elements; the HTML parser keeps them all)
 */
static void flattenText(Builder *g, const W_DomNode *element, const W_CSSStyle *style)
{
	const W_DomNode *n = element;

	for (;;) {
		if (n->type == W_DomText) {
			currentOwner(g);
			addText(&g->inl, n->data, n->length, style, g->depth > 0 ? g->open[g->depth - 1] : g->inl.root);
		}
		if (n->first && (n->type == W_DomElement && rendersChildren(n)))
			n = n->first;
		else {
			while (n != element && n->next == NULL)
				n = n->parent;
			if (n == element)
				return;
			n = n->next;
		}
	}
}

/* a text of document white space only (Infra: space, tab, line feed, form feed, carriage return) */
static int isWhiteSpaceText(const W_DomNode *n)
{
	for (size_t i = 0; i < n->length; i++)
		if (n->data[i] != ' ' && n->data[i] != '\t' && n->data[i] != '\n' && n->data[i] != '\f' && n->data[i] != '\r')
			return 0;
	return 1;
}

static void addTextNode(Builder *g, const W_DomNode *n, const W_CSSStyle *style)
{
	currentOwner(g);
	addText(&g->inl, n->data, n->length, style, g->depth > 0 ? g->open[g->depth - 1] : g->inl.root);
}

/*
 * What an input element's widget shows as its content (HTML, 15.5.15
 * and 15.5.12-14): a text field its value, or its placeholder when it
 * has none, a password's characters as bullets; a button its value.
 * The rest (check boxes, ranges, colors) show no text.
 */
/* the option a drop-down select shows: the last one selected, else the first (HTML, 4.10.7, its selectedness
 * setting algorithm), through its option groups */
static const W_DomNode *shownOption(const W_DomNode *select)
{
	const W_DomNode *first = NULL, *selected = NULL;

	for (const W_DomNode *n = select->first; n; n = n->next) {
		const W_DomNode *in = W_DomIsHTML(n, "optgroup") ? n->first : n;

		for (; in; in = W_DomIsHTML(n, "optgroup") ? in->next : NULL) {
			if (!W_DomIsHTML(in, "option"))
				continue;
			if (first == NULL)
				first = in;
			if (W_DomAttributeValue(in, "selected"))
				selected = in;
		}
	}
	return selected ? selected : first;
}

/* a select shown as a drop-down box: neither multiple nor of a size above one (HTML, 15.5.13) */
static int dropDown(const W_DomNode *e)
{
	const char *size = W_DomAttributeValue(e, "size");

	return W_DomIsHTML(e, "select") && W_DomAttributeValue(e, "multiple") == NULL && (size == NULL || atoi(size) <= 1);
}

/* whether a textarea holds no text: its placeholder shows (HTML, 4.10.11) */
static int emptyTextarea(const W_DomNode *e)
{
	for (const W_DomNode *n = e->first; n; n = n->next)
		if (n->type == W_DomText && n->length > 0)
			return 0;
	return 1;
}

/* a field's placeholder, in an inline box of its ::placeholder style (Pseudo-Elements 4, 4.2) */
static void buildPlaceholder(Builder *g, const W_DomNode *element, const W_CSSStyle *style, const char *text)
{
	buildInline(g, element, styleFor(g->l, element, style, W_CSSPseudoPlaceholder), text, NULL);
}

static void addWidgetText(Builder *g, const W_DomNode *element, const W_CSSStyle *style)
{
	const char *type, *value;
	W_CSSInlineBox *owner;

	if (dropDown(element)) {
		/* the shown option's label, or its text */
		const W_DomNode *option = shownOption(element);

		if (option == NULL)
			return;
		currentOwner(g);
		owner = g->depth > 0 ? g->open[g->depth - 1] : g->inl.root;
		if ((value = W_DomAttributeValue(option, "label")) != NULL && value[0]) {
			addText(&g->inl, value, strlen(value), style, owner);
			return;
		}
		for (const W_DomNode *n = option->first; n; n = n->next)
			if (n->type == W_DomText)
				addText(&g->inl, n->data, n->length, style, owner);
		return;
	}
	if (W_DomIsHTML(element, "textarea") && emptyTextarea(element)
	    && (value = W_DomAttributeValue(element, "placeholder")) != NULL && value[0]) {
		buildPlaceholder(g, element, style, value);
		return;
	}
	if (!W_DomIsHTML(element, "input"))
		return;
	type = W_DomAttributeValue(element, "type");
	value = W_DomAttributeValue(element, "value");
	if (!W_HTMLTextEntry(type) && !W_HTMLButton(element))
		return;
	if (W_HTMLTextEntry(type) && (value == NULL || value[0] == 0)
	    && (value = W_DomAttributeValue(element, "placeholder")) != NULL && value[0]) {
		buildPlaceholder(g, element, style, value);
		return;
	}
	if ((value == NULL || value[0] == 0) && !W_HTMLTextEntry(type))
		return;
	currentOwner(g);
	owner = g->depth > 0 ? g->open[g->depth - 1] : g->inl.root;
	if (value == NULL || value[0] == 0) {
		/* a field with no text is still a line high, as a line a forced break ends (CSS 2.1, 9.4.2) */
		addChar(&g->inl, LINE_FEED, W_CSS_CHAR_FORCED, owner);
		return;
	}
	if (type && strcasecmp(type, "password") == 0 && value == W_DomAttributeValue(element, "value")) {
		/* a bullet (U+2022) for each character */
		for (const char *c = value; *c; c++)
			if (((unsigned char)*c & 0xC0) != 0x80)
				addText(&g->inl, "\xE2\x80\xA2", 3, style, owner);
		return;
	}
	addText(&g->inl, value, strlen(value), style, owner);
}

static void buildChildren(Builder *g, const W_DomNode *element, const W_CSSStyle *style, W_CSSInlineBox *owner)
{
	const W_DomNode *n, *pending = NULL;

	if (!rendersChildren(element))
		return;
	buildPseudo(g, element, style, W_CSSPseudoBefore, owner);
	addWidgetText(g, element, style);
	if (dropDown(element)) {
		/* its options are in the box that drops down, not on the page */
		buildPseudo(g, element, style, W_CSSPseudoAfter, owner);
		return;
	}
	for (n = element->first; n; n = n->next) {
		if (n->type == W_DomText) {
			/* white space after an internal table box: gone if another follows (17.2.1, 1), else kept */
			if (g->table && isWhiteSpaceText(n)) {
				if (pending == NULL)
					pending = n;
				continue;
			}
			if (pending)
				addTextNode(g, pending, style), pending = NULL;
			addTextNode(g, n, style);
		} else if (n->type == W_DomElement && g->l->depth >= MAX_BOX_DEPTH) {
			if (pending)
				addTextNode(g, pending, style), pending = NULL;
			flattenText(g, n, style);
		} else if (n->type == W_DomElement) {
			W_CSSStyle *childStyle;
			Display d;

			g->l->depth++;
			childStyle = styleFor(g->l, n, style, W_CSSNoPseudoElement);
			d = elementDisplay(n, childStyle);
			if (pending && d.kind != DisplayNone) {
				if (!internalTablePart(childStyle, d, g->container->style))
					addTextNode(g, pending, style);
				pending = NULL;
			}
			buildElement(g, n, childStyle, NULL, owner);
			g->l->depth--;
		}
	}
	buildPseudo(g, element, style, W_CSSPseudoAfter, owner);
	if (g->table)
		closeTable(g);
}

/* the inline content of a block container being built: its own, or an anonymous block's after its blocks */
static void finishContent(Builder *g)
{
	if (g->table)
		closeTable(g);
	if (g->haveInline) {
		W_CSSInline *in = finishInline(&g->inl, 0);

		g->haveInline = 0;
		/* after blocks, or in a flex or grid container (whose text alone is an anonymous item: Flexbox 1, 4;
		 * Grid 2, 6.1): an anonymous block's */
		if (in && (g->container->first || g->container->flex || g->container->grid)) {
			W_CSSBox *anonymous = newBox(g->l, NULL, g->container->style);

			anonymous->inlines = in;
			appendBox(g->container, anonymous);
		} else
			g->container->inlines = in;
	}
}

/* a block container and everything in it */
static W_CSSBox *buildBlock(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, Display d)
{
	Builder g;

	if (d.table == W_CSSTableBox)
		return buildTable(l, node, style, NULL);
	memset(&g, 0, sizeof(g));
	g.l = l;
	g.container = newBox(l, node, style);
	g.container->formattingRoot = establishesContext(style, d);
	if ((g.container->replaced = replacedImage(l, node, style)) != NULL) {
		g.container->density = l->replacedDensity;
		return g.container;
	}
	g.container->flex = d.flex;
	g.container->grid = d.grid;
	if (W_DomIsHTML(node, "img")) {
		const char *alt = W_DomAttributeValue(node, "alt");

		if (alt) {
			startInline(l, &g.inl, style);
			addText(&g.inl, alt, strlen(alt), style, g.inl.root);
			g.container->inlines = finishInline(&g.inl, 0);
		}
		return g.container;
	}
	{
		W_CSSBox *containing = l->containingBlock;

		/* a positioned box is the containing block of the absolutely positioned ones in it (10.1) */
		if (g.container->position != W_CSSPositionStatic)
			l->containingBlock = g.container;
		if (isListItem(style))
			buildMarker(&g, node, style);
		buildChildren(&g, node, style, NULL);
		l->containingBlock = containing;
	}
	finishContent(&g);
	return g.container;
}

/* ------------------------------------------------------------------ */
/* Tables: the box tree                                               */
/* ------------------------------------------------------------------ */

/*
 * A table (CSS 2.1, 17.2.1, 17.4; Tables 3, 3.9): a wrapper box holding
 * the table box and its captions; in the table box its row groups, rows
 * and cells; its columns and column groups aside, in a box of their own.
 * What is missing is made anonymous: a row group around rows directly in
 * the table, a row around cells outside one, a cell around any other
 * content in a row (or in a row group or table, a row around it too),
 * and a table around internal table boxes among other boxes. White space
 * between table boxes makes no cell.
 */

/* where the children of a table being built go */
enum { InTable, InRowGroup, InRow };

typedef struct TableBuilder {
	W_CSSLayout *l;
	W_CSSBox *wrapper, *table, *columns;
	W_CSSBox *group;		/* the anonymous row group open, NULL none */
	W_CSSBox *row;			/* the anonymous row open, NULL none */
	Builder cell;			/* the anonymous cell open, when cell.container */
	int inlineLevel;		/* an anonymous table in an inline box: an inline-table */
} TableBuilder;

static W_CSSBox *newTablePart(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, int part,
			      W_CSSBox *parent)
{
	W_CSSBox *box = newBox(l, node, style);

	box->tablePart = part;
	appendBox(parent, box);
	return box;
}

static void closeCell(TableBuilder *t)
{
	if (t->cell.container) {
		finishContent(&t->cell);
		t->cell.container = NULL;
	}
}

static void closeRow(TableBuilder *t)
{
	closeCell(t);
	t->row = NULL;
}

static void closeGroup(TableBuilder *t)
{
	closeRow(t);
	t->group = NULL;
}

static W_CSSBox *anonymousGroup(TableBuilder *t)
{
	if (t->group == NULL)
		t->group = newTablePart(t->l, NULL, t->table->style, W_CSSTableRowGroup, t->table);
	return t->group;
}

static W_CSSBox *anonymousRow(TableBuilder *t, W_CSSBox *group)
{
	if (t->row == NULL)
		t->row = newTablePart(t->l, NULL, group->style, W_CSSTableRow, group);
	return t->row;
}

/* the anonymous cell content of a container at a level goes into, with the row and row group it needs */
static Builder *contentCell(TableBuilder *t, int level, W_CSSBox *container)
{
	W_CSSBox *row = container;

	if (level == InTable)
		row = anonymousRow(t, anonymousGroup(t));
	else if (level == InRowGroup)
		row = anonymousRow(t, container);
	if (t->cell.container == NULL) {
		memset(&t->cell, 0, sizeof(t->cell));
		t->cell.l = t->l;
		t->cell.container = newTablePart(t->l, NULL, row->style, W_CSSTableCell, row);
		t->cell.container->formattingRoot = 1;
	}
	return &t->cell;
}

/* a cell or a caption: a block container of its own (of the text of a pseudo-element, when given) */
static W_CSSBox *tableBlock(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, const char *text, int part,
			    W_CSSBox *parent)
{
	W_CSSBox *box;

	if (text) {
		InlineBuilder b;

		box = newBox(l, node, style);
		startInline(l, &b, style);
		addText(&b, text, strlen(text), style, b.root);
		box->inlines = finishInline(&b, 0);
	} else
		box = buildBlock(l, node, style, (Display) { DisplayBlock, 1, W_CSSTableNone, 0, 0 });
	box->tablePart = part;
	box->formattingRoot = 1;
	appendBox(parent, box);
	return box;
}

/* a column group and the columns in it, or a column: aside, they hold no content */
static void buildColumns(TableBuilder *t, const W_DomNode *node, const W_CSSStyle *style, int part)
{
	W_CSSBox *box = newTablePart(t->l, node, style, part, t->columns);

	if (part != W_CSSTableColumnGroup || node == NULL)
		return;
	for (const W_DomNode *n = node->first; n; n = n->next) {
		W_CSSStyle *child;

		if (n->type != W_DomElement)
			continue;
		child = styleFor(t->l, n, style, W_CSSNoPseudoElement);
		if (displayOf(child).table == W_CSSTableColumn)
			newTablePart(t->l, n, child, W_CSSTableColumn, box);
	}
}

static void tableChildren(TableBuilder *t, int level, W_CSSBox *container, const W_DomNode *element,
			  const W_CSSStyle *style);

/* a child of a table, row group or row (container, at level): an element, or a pseudo-element of its text */
static void tableChild(TableBuilder *t, int level, W_CSSBox *container, const W_DomNode *node, const W_CSSStyle *style,
		       const char *text)
{
	W_CSSLayout *l = t->l;
	Display d = elementDisplay(text ? NULL : node, style);
	int part = internalTablePart(style, d, container->style) ? d.table : W_CSSTableNone;

	if (d.kind == DisplayNone)
		return;
	if (d.kind == DisplayContents && text == NULL) {
		tableChildren(t, level, container, node, style);
		return;
	}
	switch (part) {
	case W_CSSTableCaption:
		if (level != InTable)
			break;
		closeGroup(t);
		tableBlock(l, node, style, text, W_CSSTableCaption, t->wrapper);
		return;
	case W_CSSTableColumnGroup:
	case W_CSSTableColumn:
		if (level != InTable)
			break;
		closeGroup(t);
		buildColumns(t, node, style, part);
		return;
	case W_CSSTableRowGroup:
	case W_CSSTableHeaderGroup:
	case W_CSSTableFooterGroup:
		if (level != InTable)
			break;
		closeGroup(t);
		{
			W_CSSBox *group = newTablePart(l, node, style, part, t->table);

			if (text) {
				Builder *g = contentCell(t, InRowGroup, group);

				currentOwner(g);
				addText(&g->inl, text, strlen(text), style, g->inl.root);
			} else
				tableChildren(t, InRowGroup, group, node, style);
		}
		closeRow(t);
		return;
	case W_CSSTableRow:
		if (level == InRow)
			break;
		{
			W_CSSBox *group = level == InTable ? anonymousGroup(t) : container, *row;

			closeRow(t);
			row = newTablePart(l, node, style, W_CSSTableRow, group);
			if (text) {
				Builder *g = contentCell(t, InRow, row);

				currentOwner(g);
				addText(&g->inl, text, strlen(text), style, g->inl.root);
			} else
				tableChildren(t, InRow, row, node, style);
			closeCell(t);
		}
		return;
	case W_CSSTableCell:
		{
			W_CSSBox *row = container;

			if (level == InTable)
				row = anonymousRow(t, anonymousGroup(t));
			else if (level == InRowGroup)
				row = anonymousRow(t, container);
			closeCell(t);
			tableBlock(l, node, style, text, W_CSSTableCell, row);
		}
		return;
	default:
		break;
	}
	/* anything else: content of an anonymous cell (17.2.1, 2) */
	buildElement(contentCell(t, level, container), node, style, text, NULL);
}

static void tablePseudo(TableBuilder *t, int level, W_CSSBox *container, const W_DomNode *element,
			const W_CSSStyle *style, W_CSSPseudoElement which)
{
	const char *text = W_CSSGeneratedText(t->l, element, which);

	if (text)
		tableChild(t, level, container, element, styleFor(t->l, element, style, which), text);
}

static void tableChildren(TableBuilder *t, int level, W_CSSBox *container, const W_DomNode *element,
			  const W_CSSStyle *style)
{
	W_CSSLayout *l = t->l;

	if (!rendersChildren(element))
		return;
	tablePseudo(t, level, container, element, style, W_CSSPseudoBefore);
	for (const W_DomNode *n = element->first; n; n = n->next) {
		if (n->type == W_DomText) {
			/* white space among table boxes makes no cell (17.2.1, 1); in a cell's content it is text */
			if (isWhiteSpaceText(n) && t->cell.container == NULL)
				continue;
			addTextNode(contentCell(t, level, container), n, style);
		} else if (n->type == W_DomElement && l->depth >= MAX_BOX_DEPTH)
			flattenText(contentCell(t, level, container), n, style);
		else if (n->type == W_DomElement) {
			l->depth++;
			tableChild(t, level, container, n, styleFor(l, n, style, W_CSSNoPseudoElement), NULL);
			l->depth--;
		}
	}
	tablePseudo(t, level, container, element, style, W_CSSPseudoAfter);
}

static void startTable(TableBuilder *t, W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style)
{
	memset(t, 0, sizeof(*t));
	t->l = l;
	t->wrapper = newBox(l, node, style);
	t->wrapper->tablePart = W_CSSTableWrapper;
	t->wrapper->formattingRoot = 1;
	t->table = newTablePart(l, node, style, W_CSSTableBox, t->wrapper);
	t->table->formattingRoot = 1;
	/* the wrapper is what is positioned and stacks (17.4) */
	t->table->position = W_CSSPositionStatic;
	t->table->hasZIndex = 0;
	t->columns = newBox(l, NULL, style);
}

/* the children of a box, in order, into items (count of them) */
static W_CSSBox **childrenOf(const W_CSSBox *box, int *count)
{
	W_CSSBox **items = NULL;

	*count = 0;
	for (W_CSSBox *c = box->first; c; c = c->next) {
		items = grow(items, *count, sizeof(W_CSSBox *));
		items[(*count)++] = c;
	}
	return items;
}

static void relink(W_CSSBox *box, W_CSSBox **items, int count)
{
	box->first = box->last = NULL;
	for (int i = 0; i < count; i++) {
		items[i]->next = NULL;
		appendBox(box, items[i]);
	}
}

static int captionBelow(const W_CSSBox *caption)
{
	const char *side = W_CSSLayoutIdent(caption->style, W_CSSP_CaptionSide);

	return side && (strcasecmp(side, "bottom") == 0 || strcasecmp(side, "block-end") == 0);
}

/*
 * The table built: the captions above the table box and below it by
 * caption-side (17.4), the first header group first and the first footer
 * group last (17.2), the grid formed (csstable.c)
 */
static W_CSSBox *finishTable(TableBuilder *t)
{
	W_CSSBox **items, **ordered;
	int count, n = 0, header = -1, footer = -1;

	closeGroup(t);
	items = childrenOf(t->wrapper, &count);
	ordered = SX_Alloc(sizeof(W_CSSBox *) * (count + 1));
	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < count; i++) {
			int caption = items[i]->tablePart == W_CSSTableCaption;

			if ((pass == 0 && caption && !captionBelow(items[i])) || (pass == 1 && !caption)
			    || (pass == 2 && caption && captionBelow(items[i])))
				ordered[n++] = items[i];
		}
	relink(t->wrapper, ordered, n);
	SX_Free(items);
	SX_Free(ordered);
	items = childrenOf(t->table, &count);
	ordered = SX_Alloc(sizeof(W_CSSBox *) * (count + 1));
	for (int i = 0; i < count; i++) {
		if (header < 0 && items[i]->tablePart == W_CSSTableHeaderGroup)
			header = i;
		if (footer < 0 && items[i]->tablePart == W_CSSTableFooterGroup)
			footer = i;
	}
	n = 0;
	if (header >= 0)
		ordered[n++] = items[header];
	for (int i = 0; i < count; i++)
		if (i != header && i != footer)
			ordered[n++] = items[i];
	if (footer >= 0)
		ordered[n++] = items[footer];
	relink(t->table, ordered, n);
	SX_Free(items);
	SX_Free(ordered);
	W_CSSFormTable(t->l, t->table, t->columns);
	return t->wrapper;
}

static W_CSSBox *buildTable(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText)
{
	TableBuilder t;
	W_CSSBox *containing = l->containingBlock;

	startTable(&t, l, node, style);
	/* a positioned table is the containing block of the absolutely positioned ones in it (10.1) */
	if (t.wrapper->position != W_CSSPositionStatic)
		l->containingBlock = t.wrapper;
	if (pseudoText) {
		if (*pseudoText) {
			Builder *g = contentCell(&t, InTable, t.table);

			currentOwner(g);
			addText(&g->inl, pseudoText, strlen(pseudoText), style, g->inl.root);
		}
	} else if (node)
		tableChildren(&t, InTable, t.table, node, style);
	l->containingBlock = containing;
	return finishTable(&t);
}

/* internal table boxes among other boxes: into the anonymous table open around them, opened if none is */
static void tableInFlow(Builder *g, const W_DomNode *node, const W_CSSStyle *style, const char *pseudoText)
{
	if (g->table == NULL) {
		/* its style inherits from what it is in: the inline box open, or the block container */
		const W_CSSStyle *parent = g->depth > 0 ? g->open[g->depth - 1]->style : g->container->style;

		g->table = SX_Alloc(sizeof(TableBuilder));
		startTable(g->table, g->l, NULL, parent);
		/* in an inline box, an inline-table (17.2.1, 3) */
		g->table->inlineLevel = g->depth > 0;
	}
	tableChild(g->table, InTable, g->table->table, node, style, pseudoText);
}

static void closeTable(Builder *g)
{
	TableBuilder *t = g->table;
	int inlineLevel = t->inlineLevel;
	W_CSSBox *wrapper;

	g->table = NULL;
	wrapper = finishTable(t);
	SX_Free(t);
	if (inlineLevel) {
		wrapper->atomic = 1;
		addAtomic(&g->inl, wrapper, currentOwner(g));
	} else
		addBlockChild(g, wrapper);
}

/* ------------------------------------------------------------------ */
/* Block layout                                                       */
/* ------------------------------------------------------------------ */

/* margins not resolved yet (8.3.1): the largest positive, the most negative */
typedef struct {
	double positive, negative;
	int inherited;			/* they belong above the container being laid out: its top is not placed yet */
} Strut;

static void strutAdd(Strut *s, double margin)
{
	if (margin > s->positive)
		s->positive = margin;
	if (margin < s->negative)
		s->negative = margin;
}

static double strutValue(const Strut *s)
{
	return s->positive + s->negative;
}

static double clampSize(double size, double min, double max, int hasMax)
{
	if (hasMax && size > max)
		size = max;
	if (size < min)
		size = min;
	return size;
}

/* the box's margins, borders and paddings; percentages of the containing block's width (8.3, 8.4) */
void W_CSSBoxEdges(W_CSSBox *box, double containingWidth)
{
	static const W_CSSLayoutProperty margins[4] = { W_CSSP_MarginTop, W_CSSP_MarginRight, W_CSSP_MarginBottom,
		W_CSSP_MarginLeft };
	static const W_CSSLayoutProperty paddings[4] = { W_CSSP_PaddingTop, W_CSSP_PaddingRight, W_CSSP_PaddingBottom,
		W_CSSP_PaddingLeft };
	static const W_CSSLayoutProperty widths[4] = { W_CSSP_BorderTopWidth, W_CSSP_BorderRightWidth,
		W_CSSP_BorderBottomWidth, W_CSSP_BorderLeftWidth };

	for (int i = 0; i < 4; i++) {
		if (box->node == NULL) {
			/* an anonymous box: none of its own */
			box->margin[i] = box->border[i] = box->padding[i] = 0;
			continue;
		}
		box->margin[i] = W_CSSLayoutLength(box->style, margins[i], containingWidth, NULL);
		box->padding[i] = W_CSSLayoutLength(box->style, paddings[i], containingWidth, NULL);
		/* the computed width is already 0 where the style is none or hidden */
		box->border[i] = W_CSSLayoutLength(box->style, widths[i], 0, NULL);
		if (box->padding[i] < 0)
			box->padding[i] = 0;
	}
	/* in a table (CSS 2.1, 17.4, 17.5, 17.6) */
	switch (box->tablePart) {
	case W_CSSTableWrapper:
		/* the margins are the wrapper's, the rest the table box's */
		memset(box->border, 0, sizeof(box->border));
		memset(box->padding, 0, sizeof(box->padding));
		break;
	case W_CSSTableBox:
		memset(box->margin, 0, sizeof(box->margin));
		if (box->table->collapse) {
			memcpy(box->border, box->table->border, sizeof(box->border));
			memset(box->padding, 0, sizeof(box->padding));
		}
		break;
	case W_CSSTableCell:
		memset(box->margin, 0, sizeof(box->margin));
		if (box->table && box->table->collapse)
			memcpy(box->border, box->table->cells[box->tableIndex].border, sizeof(box->border));
		break;
	case W_CSSTableRowGroup:
	case W_CSSTableHeaderGroup:
	case W_CSSTableFooterGroup:
	case W_CSSTableRow:
	case W_CSSTableColumnGroup:
	case W_CSSTableColumn:
		/* none applies; their borders, collapsing, are the cells' */
		memset(box->margin, 0, sizeof(box->margin));
		memset(box->border, 0, sizeof(box->border));
		memset(box->padding, 0, sizeof(box->padding));
		break;
	default:
		break;
	}
}

static int isAuto(const W_CSSBox *box, W_CSSLayoutProperty property)
{
	int a;

	if (box->node == NULL)
		return 1;
	W_CSSLayoutLength(box->style, property, 0, &a);
	return a;
}

static int borderBoxSizing(const W_CSSBox *box)
{
	return box->node && identIs(box->style, W_CSSP_BoxSizing, "border-box");
}

/* a width or height property as a content size (box-sizing taken out); *isAutoOut when it is auto */
static double contentSize(const W_CSSBox *box, W_CSSLayoutProperty property, double basis, int horizontal,
			  int *isAutoOut, int *hasValue)
{
	int a;
	double v;

	/* the wrapper of a table: its height is the table box's */
	if (box->node == NULL || (box->tablePart == W_CSSTableWrapper && !horizontal)) {
		if (isAutoOut)
			*isAutoOut = 1;
		if (hasValue)
			*hasValue = 0;
		return 0;
	}
	v = W_CSSLayoutLength(box->style, property, basis, &a);
	/* ... its width the table box's border box */
	if (box->tablePart == W_CSSTableWrapper && !a && !borderBoxSizing(box))
		v += box->table->edgesWidth;
	if (isAutoOut)
		*isAutoOut = a;
	if (hasValue)
		*hasValue = !a;
	if (!a && borderBoxSizing(box)) {
		if (horizontal)
			v -= box->border[W_CSSLeft] + box->border[W_CSSRight] + box->padding[W_CSSLeft]
			    + box->padding[W_CSSRight];
		else
			v -= box->border[W_CSSTop] + box->border[W_CSSBottom] + box->padding[W_CSSTop]
			    + box->padding[W_CSSBottom];
		if (v < 0)
			v = 0;
	}
	return v;
}

static int rightToLeft(const W_CSSStyle *style)
{
	return identIs(style, W_CSSP_Direction, "rtl");
}

/* whether a size property is a percentage (or holds one): of a basis that is not known, it is auto */
static int dependsOnBasis(const W_CSSBox *box, W_CSSLayoutProperty property)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(box->style, property));

	return v && v->type != W_CSSDimension && v->type != W_CSSIdent && v->type != W_CSSNumber;
}

/* the ratio aspect-ratio prefers (Sizing 4, 5.1): auto the natural one, "auto && <ratio>" that one when there is none */
static double preferredRatio(const W_CSSBox *box, double natural)
{
	const W_CSSValueList *v = W_CSSLayoutValue(box->style, W_CSSP_AspectRatio);
	double numbers[2] = { 0, 1 };
	int count = 0, hasAuto = 0;

	for (int i = 0; i < v->count; i++) {
		if (v->items[i].type == W_CSSIdent && strcasecmp(v->items[i].text, "auto") == 0)
			hasAuto = 1;
		else if (v->items[i].type == W_CSSNumber && count < 2)
			numbers[count++] = v->items[i].number;
	}
	if (count == 0 || (hasAuto && natural > 0))
		return natural;
	/* a degenerate ratio (a zero in it) is as if none were given */
	return numbers[0] > 0 && numbers[1] > 0 ? numbers[0] / numbers[1] : hasAuto ? natural : 0;
}

/* a replaced box's natural size and ratio (Images 3, 5.1), its density taken out (HTML, 4.8.4.3) */
static void naturalSize(const W_CSSBox *box, double *width, double *height, double *ratio)
{
	W_CSSImageNaturalSize(box->replaced, width, height, ratio);
	if (box->density > 0 && *width >= 0)
		*width /= box->density;
	if (box->density > 0 && *height >= 0)
		*height /= box->density;
}

/*
 * A replaced box's content size (CSS 2.1, 10.3.2, 10.6.2; Images 3, 5.2):
 * what width and height say; for what they leave auto its natural size,
 * the other one through its ratio, the containing block's width when it
 * has only a ratio, else the default object size. Then min and max,
 * both together by the table of 10.4 when both were auto and it has a
 * ratio. cbWidth and cbHeight below 0: not known (percentages then auto).
 */
static void replacedSize(W_CSSBox *box, double cbWidth, double cbHeight)
{
	double nw, nh, natural, ratio, w, h, minW, maxW, minH, maxH;
	int autoW, autoH, hasMaxW, hasMaxH;

	naturalSize(box, &nw, &nh, &natural);
	ratio = preferredRatio(box, natural);
	w = contentSize(box, W_CSSP_Width, cbWidth > 0 ? cbWidth : 0, 1, &autoW, NULL);
	h = contentSize(box, W_CSSP_Height, cbHeight > 0 ? cbHeight : 0, 0, &autoH, NULL);
	if (cbWidth < 0 && dependsOnBasis(box, W_CSSP_Width))
		autoW = 1;
	if (cbHeight < 0 && dependsOnBasis(box, W_CSSP_Height))
		autoH = 1;
	minW = contentSize(box, W_CSSP_MinWidth, cbWidth > 0 ? cbWidth : 0, 1, NULL, NULL);
	maxW = contentSize(box, W_CSSP_MaxWidth, cbWidth > 0 ? cbWidth : 0, 1, NULL, &hasMaxW);
	minH = contentSize(box, W_CSSP_MinHeight, cbHeight > 0 ? cbHeight : 0, 0, NULL, NULL);
	maxH = contentSize(box, W_CSSP_MaxHeight, cbHeight > 0 ? cbHeight : 0, 0, NULL, &hasMaxH);
	if (cbWidth < 0 && dependsOnBasis(box, W_CSSP_MinWidth))
		minW = 0;
	if (cbWidth < 0 && dependsOnBasis(box, W_CSSP_MaxWidth))
		hasMaxW = 0;
	if (cbHeight < 0 && dependsOnBasis(box, W_CSSP_MinHeight))
		minH = 0;
	if (cbHeight < 0 && dependsOnBasis(box, W_CSSP_MaxHeight))
		hasMaxH = 0;
	if (!hasMaxW || maxW < minW)
		maxW = hasMaxW ? minW : HUGE_VAL;
	if (!hasMaxH || maxH < minH)
		maxH = hasMaxH ? minH : HUGE_VAL;

	if (!autoW) {
		/* given */
	} else if (autoH && nw >= 0) {
		w = nw;
	} else if (autoH && nh >= 0 && ratio > 0) {
		w = nh * ratio;
	} else if (!autoH && ratio > 0) {
		w = h * ratio;
	} else if (!autoH && nw >= 0) {
		w = nw;
	} else if (ratio > 0 && cbWidth >= 0) {
		/* only a ratio: as wide as the containing block lets a block be (10.3.2, as it suggests) */
		w = cbWidth - (isAuto(box, W_CSSP_MarginLeft) ? 0 : box->margin[W_CSSLeft])
		    - (isAuto(box, W_CSSP_MarginRight) ? 0 : box->margin[W_CSSRight]) - box->border[W_CSSLeft]
		    - box->border[W_CSSRight] - box->padding[W_CSSLeft] - box->padding[W_CSSRight];
		if (w < 0)
			w = 0;
	} else if (ratio > 0) {
		/* ... not known: the default object size, the ratio kept inside it */
		w = ratio >= (double)DEFAULT_OBJECT_WIDTH / DEFAULT_OBJECT_HEIGHT ? DEFAULT_OBJECT_WIDTH
		    : DEFAULT_OBJECT_HEIGHT * ratio;
	} else {
		w = DEFAULT_OBJECT_WIDTH;
	}
	if (!autoH)
		;
	else if (ratio > 0)
		h = w / ratio;
	else if (nh >= 0)
		h = nh;
	else
		h = DEFAULT_OBJECT_HEIGHT;

	if (autoW && autoH && ratio > 0 && w > 0 && h > 0) {
		/* the constraints of 10.4, the ratio kept where it can be */
		if (w > maxW && h > maxH) {
			if (maxW / w <= maxH / h)
				h = fmax(minH, maxW * h / w), w = maxW;
			else
				w = fmax(minW, maxH * w / h), h = maxH;
		} else if (w < minW && h < minH) {
			if (minW / w <= minH / h)
				w = fmin(maxW, minH * w / h), h = minH;
			else
				h = fmin(maxH, minW * h / w), w = minW;
		} else if (w < minW && h > maxH) {
			w = minW, h = maxH;
		} else if (w > maxW && h < minH) {
			w = maxW, h = minH;
		} else if (w > maxW) {
			h = fmax(maxW * h / w, minH), w = maxW;
		} else if (w < minW) {
			h = fmin(minW * h / w, maxH), w = minW;
		} else if (h > maxH) {
			w = fmax(maxH * w / h, minW), h = maxH;
		} else if (h < minH) {
			w = fmin(minH * w / h, maxW), h = minH;
		}
	} else {
		w = clampSize(w, minW, maxW, 1);
		if (autoH && ratio > 0)
			h = w / ratio;
		h = clampSize(h, minH, maxH, 1);
	}
	box->width = w;
	box->height = h;
}

/* the used width and horizontal margins of a block in normal flow (10.3.3), with min and max (10.4) */
static void blockWidth(W_CSSLayout *l, W_CSSBox *box, double cbWidth)
{
	double minWidth, maxWidth, width;
	int autoWidth, hasMax;

	W_CSSBoxEdges(box, cbWidth);
	if (box->tablePart == W_CSSTableWrapper) {
		/* as wide as its table box (17.4), whose width min and max already bound */
		double left = isAuto(box, W_CSSP_MarginLeft) ? 0 : box->margin[W_CSSLeft];
		double right = isAuto(box, W_CSSP_MarginRight) ? 0 : box->margin[W_CSSRight];

		width = W_CSSTableWidth(l, box->table, cbWidth, cbWidth - left - right);
		autoWidth = hasMax = 0;
		maxWidth = minWidth = 0;
	} else if (box->replaced) {
		/* worked out by replacedSize, min and max in */
		width = box->width;
		autoWidth = hasMax = 0;
		maxWidth = minWidth = 0;
	} else {
		width = contentSize(box, W_CSSP_Width, cbWidth, 1, &autoWidth, NULL);
		maxWidth = contentSize(box, W_CSSP_MaxWidth, cbWidth, 1, NULL, &hasMax);
		minWidth = contentSize(box, W_CSSP_MinWidth, cbWidth, 1, NULL, NULL);
	}
	for (int pass = 0; pass < 3; pass++) {
		int autoLeft = isAuto(box, W_CSSP_MarginLeft) && box->node, autoRight = isAuto(box, W_CSSP_MarginRight)
		    && box->node;
		double edges = box->border[W_CSSLeft] + box->border[W_CSSRight] + box->padding[W_CSSLeft]
		    + box->padding[W_CSSRight];
		double left = autoLeft ? 0 : box->margin[W_CSSLeft], right = autoRight ? 0 : box->margin[W_CSSRight];
		int side;

		if (pass == 1) {
			if (!(hasMax && box->width > maxWidth))
				continue;
			width = maxWidth, autoWidth = 0;
		} else if (pass == 2) {
			if (!(box->width < minWidth))
				continue;
			width = minWidth, autoWidth = 0;
		}
		if (autoWidth) {
			width = cbWidth - left - right - edges;
			if (width < 0)
				width = 0;
		} else {
			double rest = cbWidth - width - edges;

			if (autoLeft && autoRight && rest - left - right >= 0)
				left = right = (rest) / 2;
			else if (autoLeft)
				left = rest - right;
			else if (autoRight)
				right = rest - left;
			/* over-constrained, with room to spare: where HTML aligns it (15.2), its margins grown to get there */
			else if (rest - left - right > 0 && box->node
				 && (side = W_HTMLDescendantAlignment(box->node)) != 0) {
				double extra = rest - left - right;

				if (side == 'c')
					left += extra / 2, right += extra / 2;
				else if (side == 'r')
					left += extra;
				else
					right += extra;
			}
			/* over-constrained: the end margin gives way */
			else if (rightToLeft(box->parent ? box->parent->style : box->style))
				left = rest - right;
			else
				right = rest - left;
			if (autoLeft && autoRight && rest < 0) {
				if (rightToLeft(box->parent ? box->parent->style : box->style))
					left = rest, right = 0;
				else
					left = 0, right = rest;
			}
		}
		box->width = width;
		box->margin[W_CSSLeft] = left;
		box->margin[W_CSSRight] = right;
	}
}

/*
 * A button's content, and a text field's line, in the middle of its
 * height when the height is more than they take (HTML, Rendering:
 * "button layout", the anonymous button content box centered; a text
 * field's line the same, as browsers draw it). A flex or grid button lays
 * its content out itself.
 */
static void centerWidgetContent(W_CSSBox *box, double content)
{
	box->shift = 0;
	if (box->node == NULL || box->flex || box->grid || box->height <= content)
		return;
	if (W_HTMLButton(box->node)
	    || (W_DomIsHTML(box->node, "input") && W_HTMLTextEntry(W_DomAttributeValue(box->node, "type"))))
		box->shift = (box->height - content) / 2;
}

/* the used height of a box once its content's height is known (10.6.3, 10.7); contentHeight auto's */
static void blockHeight(W_CSSBox *box, double contentHeight, double cbHeight)
{
	int autoHeight, hasMax;
	double basis = cbHeight >= 0 ? cbHeight : 0;
	double height = contentSize(box, W_CSSP_Height, basis, 0, &autoHeight, NULL);
	double maxHeight = contentSize(box, W_CSSP_MaxHeight, basis, 0, NULL, &hasMax);
	double minHeight = contentSize(box, W_CSSP_MinHeight, basis, 0, NULL, NULL);
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(box->style, W_CSSP_Height));

	if (box->replaced)
		return;	/* its height is replacedSize's */

	/* a percentage of a containing block whose height depends on its content is auto */
	if (cbHeight < 0 && v && v->type != W_CSSDimension && v->type != W_CSSIdent && box->node)
		autoHeight = 1;
	if (cbHeight < 0) {
		v = onlyValue(W_CSSLayoutValue(box->style, W_CSSP_MaxHeight));
		if (v && v->type != W_CSSDimension)
			hasMax = 0;
		v = onlyValue(W_CSSLayoutValue(box->style, W_CSSP_MinHeight));
		if (v && v->type != W_CSSDimension)
			minHeight = 0;
	}
	box->height = clampSize(autoHeight ? contentHeight : height, minHeight, maxHeight, hasMax);
}

/* the height a box's own height property gives its children as a basis for percentages; -1 when it is auto */
static double definiteHeight(const W_CSSBox *box, double cbHeight)
{
	int autoHeight;
	const W_CSSValue *v;

	/* a table wrapper: the table box resolves its percentages against what the wrapper is in */
	if (box->tablePart == W_CSSTableWrapper)
		return cbHeight;
	if (box->node == NULL)
		return -1;
	v = onlyValue(W_CSSLayoutValue(box->style, W_CSSP_Height));
	contentSize(box, W_CSSP_Height, cbHeight >= 0 ? cbHeight : 0, 0, &autoHeight, NULL);
	if (autoHeight || (cbHeight < 0 && v && v->type != W_CSSDimension))
		return -1;
	return box->height;
}

static int isRoot(const W_CSSBox *box, const W_CSSLayout *l)
{
	return box == l->root;
}

/* the baseline of the first line box in a box (its own, or its first child's that has one), from the top of the
 * content box offset is; 0 when it has none */
static int firstBaseline(const W_CSSBox *box, double offset, double *baseline)
{
	/* a table box: its first row's (17.5.4); a cell's content moved by its vertical-align */
	if (box->tablePart == W_CSSTableBox) {
		if (box->table->baseline < 0)
			return 0;
		*baseline = offset + box->table->baseline;
		return 1;
	}
	offset += box->shift;
	if (box->inlines && box->inlines->lineCount > 0) {
		*baseline = offset + box->inlines->lines[0].top + box->inlines->lines[0].baseline;
		return 1;
	}
	for (const W_CSSBox *child = box->first; child; child = child->next)
		if (firstBaseline(child, offset + child->y + child->border[W_CSSTop] + child->padding[W_CSSTop], baseline))
			return 1;
	return 0;
}

int W_CSSFirstBaseline(const W_CSSBox *box, double *baseline)
{
	return firstBaseline(box, 0, baseline);
}

int W_CSSCellAlignment(const W_CSSStyle *style)
{
	/* vertical-align (Inline 3, 4.2): top and bottom are baseline-shift's, middle alignment-baseline's; any other
	 * aligns a cell on its row's baseline (CSS 2.1, 17.5.4) */
	const char *shift = W_CSSLayoutIdent(style, W_CSSP_BaselineShift);

	if (shift && strcasecmp(shift, "top") == 0)
		return 1;
	if (identIs(style, W_CSSP_AlignmentBaseline, "middle"))
		return 2;
	if (shift && strcasecmp(shift, "bottom") == 0)
		return 3;
	return 0;
}

/*
 * An outside marker (Lists 3, 3.2) at the width its text takes, its
 * baseline on the item's first line (at the item's top when it has
 * none), its end against the item's border box on the side lines start.
 */
static void placeMarker(W_CSSLayout *l, W_CSSBox *box)
{
	W_CSSBox *m = box->marker;
	const char *direction = W_CSSLayoutIdent(box->style, W_CSSP_Direction);
	double baseline, marginWidth;

	if (m == NULL)
		return;
	W_CSSLayoutAtomic(l, m, DBL_MAX, box->width);
	marginWidth = m->margin[W_CSSLeft] + m->border[W_CSSLeft] + m->padding[W_CSSLeft] + m->width
	    + m->padding[W_CSSRight] + m->border[W_CSSRight] + m->margin[W_CSSRight];
	if (firstBaseline(box, 0, &baseline))
		m->y = baseline - m->baseline + m->margin[W_CSSTop];
	else
		m->y = m->margin[W_CSSTop];
	if (direction && strcasecmp(direction, "rtl") == 0)
		m->x = box->width + box->padding[W_CSSRight] + box->border[W_CSSRight] + m->margin[W_CSSLeft];
	else
		m->x = -(box->padding[W_CSSLeft] + box->border[W_CSSLeft]) - marginWidth + m->margin[W_CSSLeft];
}

static int layoutBlock(W_CSSLayout *l, W_CSSBox *box, double cbWidth, double cbHeight, double cursor, Strut *strut,
			double *resolvedAbove);

/* the box placed below the margins of strut, which are then resolved: above the parent when they are inherited */
static void placeBox(W_CSSBox *box, double cursor, Strut *strut, double *resolvedAbove)
{
	double v = strutValue(strut);

	if (strut->inherited) {
		*resolvedAbove = v;
		box->y = cursor;
	} else
		box->y = cursor + v;
	memset(strut, 0, sizeof(*strut));
}

/* ------------------------------------------------------------------ */
/* Floats                                                             */
/* ------------------------------------------------------------------ */

static double marginBoxWidth(const W_CSSBox *box)
{
	return box->margin[W_CSSLeft] + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width
	    + box->padding[W_CSSRight] + box->border[W_CSSRight] + box->margin[W_CSSRight];
}

static double marginBoxHeight(const W_CSSBox *box)
{
	return box->margin[W_CSSTop] + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height
	    + box->padding[W_CSSBottom] + box->border[W_CSSBottom] + box->margin[W_CSSBottom];
}

/* the sides clear names (W_CSSFloatLeft, W_CSSFloatRight as bits); the logical ones by the containing block's
 * direction (Logical 1, 2.1) */
static unsigned clearOf(const W_CSSBox *box)
{
	const char *v = box->node ? W_CSSLayoutIdent(box->style, W_CSSP_Clear) : NULL;
	int rtl = rightToLeft(box->parent ? box->parent->style : box->style);

	if (v == NULL)
		return 0;
	if (strcasecmp(v, "left") == 0)
		return 1 << W_CSSFloatLeft;
	if (strcasecmp(v, "right") == 0)
		return 1 << W_CSSFloatRight;
	if (strcasecmp(v, "both") == 0)
		return 1 << W_CSSFloatLeft | 1 << W_CSSFloatRight;
	if (strcasecmp(v, "inline-start") == 0)
		return 1 << (rtl ? W_CSSFloatRight : W_CSSFloatLeft);
	if (strcasecmp(v, "inline-end") == 0)
		return 1 << (rtl ? W_CSSFloatLeft : W_CSSFloatRight);
	return 0;
}

/* the lowest bottom of the floats of the sides in mask; -inf when there is none */
static double clearBottom(const W_CSSFloatContext *c, unsigned sides)
{
	double bottom = -DBL_MAX;

	for (int i = 0; c && sides && i < c->count; i++)
		if ((sides & 1u << c->areas[i].side) && c->areas[i].bottom > bottom)
			bottom = c->areas[i].bottom;
	return bottom;
}

/* a float beside the band from y, height high (0: the line at y) */
static int beside(const W_CSSFloatArea *a, double y, double height)
{
	if (a->bottom <= y)
		return 0;
	return height > 0 ? a->top < y + height : a->top <= y;
}

/*
 * The floats that may be beside the band from y: back from the last
 * whose top is not below it, while some float that far back reaches
 * below y (the tops are in order, the reaches grow): a band meets only
 * the floats around it, not every float of the context.
 */
static int lastBeside(const W_CSSFloatContext *c, double y, double height)
{
	int low = 0, high = c ? c->count : 0;

	/* the first whose top is past the band */
	while (low < high) {
		int mid = low + (high - low) / 2;
		const W_CSSFloatArea *a = &c->areas[mid];

		if (height > 0 ? a->top < y + height : a->top <= y)
			low = mid + 1;
		else
			high = mid;
	}
	return low - 1;
}

int W_CSSFloatBand(const W_CSSLayout *l, double y, double height, double left, double right, double *bandLeft,
		   double *bandRight)
{
	const W_CSSFloatContext *c = l->floatContext;
	int narrowed = 0;

	*bandLeft = left;
	*bandRight = right;
	for (int i = lastBeside(c, y, height); i >= 0 && c->areas[i].reach > y; i--) {
		const W_CSSFloatArea *a = &c->areas[i];

		if (!beside(a, y, height))
			continue;
		if (a->side == W_CSSFloatLeft && a->right > *bandLeft)
			*bandLeft = a->right, narrowed = 1;
		else if (a->side == W_CSSFloatRight && a->left < *bandRight)
			*bandRight = a->left, narrowed = 1;
	}
	return narrowed;
}

static double nextBottom(const W_CSSFloatContext *c, double y, double height)
{
	double bottom = -1;

	for (int i = lastBeside(c, y, height); i >= 0 && c->areas[i].reach > y; i--)
		if (beside(&c->areas[i], y, height) && (bottom < 0 || c->areas[i].bottom < bottom))
			bottom = c->areas[i].bottom;
	return bottom;
}

double W_CSSFloatNextBottom(const W_CSSLayout *l, double y)
{
	return nextBottom(l->floatContext, y, 0);
}

/* width fits in the room between left and right: within the rounding the sums that gave them may carry, a float
 * shrunk to fit floats beside it taking them all in */
static int roomFor(double left, double right, double width)
{
	return right - left + (fabs(left) + fabs(right) + fabs(width)) * 4 * DBL_EPSILON >= width;
}

/*
 * The rules of 9.5.1: a left float as high as it can go (never above an
 * earlier float, nor above the line or the block it follows), then as
 * far left as it can, beside the left floats there and left of the right
 * ones; a right float the same on the right; lower, past the bottom of
 * a float in the way, when it does not fit.
 */
int W_CSSPlaceFloat(W_CSSLayout *l, W_CSSBox *box, double originX, double originY, double cbWidth, double y,
		    double used)
{
	W_CSSFloatContext *c = l->floatContext;
	double width, height, left, right, x;

	W_CSSLayoutAtomic(l, box, cbWidth, cbWidth);
	width = marginBoxWidth(box);
	height = marginBoxHeight(box);
	if (c == NULL) {
		box->x = box->margin[W_CSSLeft];
		box->y = y - originY + box->margin[W_CSSTop];
		return 1;
	}
	y = fmax(fmax(y, c->lowestTop), clearBottom(c, clearOf(box)));
	if (used > 0) {
		/* in a line: there only beside what the line has already */
		W_CSSFloatBand(l, y, height, originX, originX + cbWidth, &left, &right);
		if (!roomFor(left + used, right, width))
			return 0;
	}
	for (;;) {
		double below;

		if (!W_CSSFloatBand(l, y, height, originX, originX + cbWidth, &left, &right) || roomFor(left, right, width)
		    || (below = nextBottom(c, y, height)) < 0)
			break;
		y = below;
	}
	x = box->floating == W_CSSFloatRight ? right - width : left;
	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : 8;
		c->areas = SX_Realloc(c->areas, sizeof(W_CSSFloatArea) * c->capacity);
	}
	c->areas[c->count] = (W_CSSFloatArea) { x, y, x + width, y + height, box->floating, y + height };
	if (c->count > 0 && c->areas[c->count - 1].reach > y + height)
		c->areas[c->count].reach = c->areas[c->count - 1].reach;
	c->count++;
	c->lowestTop = y;
	box->x = x - originX + box->margin[W_CSSLeft];
	box->y = y - originY + box->margin[W_CSSTop];
	return 1;
}

/*
 * Where a block in the flow goes among the floats: natural, its border
 * box's top with no float around; lower when it clears floats (9.5.2),
 * or when it establishes a block formatting context, which never
 * overlaps a float's margin box (9.5): it then narrows to the room
 * beside them, or goes down until it fits.
 */
static double floatClearance(W_CSSLayout *l, W_CSSBox *box, double natural, double parentX, double cbWidth)
{
	const W_CSSFloatContext *c = l->floatContext;
	double top = natural, left, right, below;

	if (c == NULL || c->count == 0 || box->node == NULL)
		return top;
	top = fmax(top, clearBottom(c, clearOf(box)));
	if (!box->formattingRoot)
		return top;
	for (;;) {
		if (!W_CSSFloatBand(l, top, 0, parentX, parentX + cbWidth, &left, &right)) {
			blockWidth(l, box, cbWidth);
			box->x = box->margin[W_CSSLeft];
			break;
		}
		blockWidth(l, box, fmax(0, right - left));
		box->x = left - parentX + box->margin[W_CSSLeft];
		if (marginBoxWidth(box) <= right - left + cbWidth * DBL_EPSILON || (below = W_CSSFloatNextBottom(l, top)) < 0)
			break;
		top = below;
	}
	return top;
}

static int floatOf(const W_CSSStyle *style, const W_CSSStyle *container)
{
	const char *v = W_CSSLayoutIdent(style, W_CSSP_Float);
	int rtl = rightToLeft(container);

	if (v == NULL)
		return W_CSSFloatNone;
	if (strcasecmp(v, "left") == 0)
		return W_CSSFloatLeft;
	if (strcasecmp(v, "right") == 0)
		return W_CSSFloatRight;
	/* the logical ones by the containing block's direction (Logical 1, 2.1) */
	if (strcasecmp(v, "inline-start") == 0)
		return rtl ? W_CSSFloatRight : W_CSSFloatLeft;
	if (strcasecmp(v, "inline-end") == 0)
		return rtl ? W_CSSFloatLeft : W_CSSFloatRight;
	return W_CSSFloatNone;
}

/* the floats among a box's block-level children after previous (NULL: before the first), at cursor with the margins
 * of strut pending */
static void placeBlockFloats(W_CSSLayout *l, W_CSSBox *box, int *next, const W_CSSBox *previous, double cursor,
			     const Strut *strut)
{
	double v = strutValue(strut);

	while (*next < box->floatCount && box->floats[*next]->anchorPrevious == previous)
		W_CSSPlaceFloat(l, box->floats[(*next)++], box->bfcX, box->bfcY + (strut->inherited ? v : 0), box->width,
				box->bfcY + cursor + v, 0);
}

/* the children of a block container: lines or blocks; *strut the margins pending at its content top, returned with
 * those pending at its content's end; *resolved the value of an inherited strut when content resolved it, NAN
 * otherwise; the bottom of the content placed. A box that establishes a block formatting context holds its floats:
 * its content's bottom then theirs too, when lower (10.6.7). */
static double layoutContent(W_CSSLayout *l, W_CSSBox *box, double cbHeight, Strut *strut, double *resolved)
{
	double cursor = 0;
	double ownHeight = box->sized ? box->height : definiteHeight(box, cbHeight);
	W_CSSFloatContext *outer = l->floatContext, *own = NULL;
	int root = box->formattingRoot || box == l->root, next = 0;

	*resolved = NAN;
	if (box->flex)
		return W_CSSLayoutFlex(l, box, ownHeight);
	if (box->grid)
		return W_CSSLayoutGrid(l, box, ownHeight);
	if (root) {
		own = SX_Alloc(sizeof(W_CSSFloatContext));
		memset(own, 0, sizeof(*own));
		l->floatContext = own;
		box->bfcX = box->bfcY = 0;
	}
	if (box->inlines) {
		double v = strutValue(strut), base = box->bfcY;

		/* the lines' origin: where the box will be once the margins pending above it are */
		if (strut->inherited)
			box->bfcY += v;
		placeBlockFloats(l, box, &next, NULL, strut->inherited ? 0 : v, &(Strut) { 0, 0, 0 });
		W_CSSLayoutInline(l, box, strut->inherited ? 0 : v);
		box->bfcY = base;
		if (box->inlines->lineCount > 0) {
			const W_CSSLine *last = &box->inlines->lines[box->inlines->lineCount - 1];

			if (strut->inherited)
				*resolved = v;
			memset(strut, 0, sizeof(*strut));
			cursor = last->top + last->height;
		}
	} else {
		const W_CSSBox *previous = NULL;

		for (W_CSSBox *child = box->first; child; child = child->next) {
			double childResolved = NAN;
			int wasInherited = strut->inherited;

			placeBlockFloats(l, box, &next, previous, cursor, strut);
			int through = layoutBlock(l, child, box->width, ownHeight, cursor, strut, &childResolved);

			if (!isnan(childResolved) && wasInherited && isnan(*resolved))
				*resolved = childResolved;
			/* margins collapsed through it: the cursor where it was, the margins still pending */
			if (!through)
				cursor = child->y + child->border[W_CSSTop] + child->padding[W_CSSTop] + child->height
				    + child->padding[W_CSSBottom] + child->border[W_CSSBottom];
			previous = child;
		}
	}
	/* those after the last child, or of a box whose children are all inline */
	while (next < box->floatCount) {
		const W_CSSBox *previous = box->floats[next]->anchorPrevious;

		placeBlockFloats(l, box, &next, previous, cursor, strut);
	}
	if (root) {
		for (int i = 0; i < own->count; i++)
			if (own->areas[i].bottom > cursor)
				cursor = own->areas[i].bottom;
		SX_Free(own->areas);
		SX_Free(own);
		l->floatContext = outer;
	}
	return cursor;
}

double W_CSSLayoutContentHeight(W_CSSLayout *l, W_CSSBox *box, double cbHeight)
{
	Strut inner;
	double resolved, content;

	memset(&inner, 0, sizeof(inner));
	content = layoutContent(l, box, cbHeight, &inner, &resolved);
	return content + strutValue(&inner);
}

double W_CSSBoxSize(const W_CSSBox *box, W_CSSLayoutProperty property, double basis, int horizontal, int *isAutoOut,
		    int *hasValue)
{
	return contentSize(box, property, basis, horizontal, isAutoOut, hasValue);
}

int W_CSSSizeDependsOnBasis(const W_CSSBox *box, W_CSSLayoutProperty property)
{
	return box->node && dependsOnBasis(box, property);
}

double W_CSSDefiniteHeight(const W_CSSBox *box, double cbHeight)
{
	return definiteHeight(box, cbHeight);
}

double W_CSSLayoutSizedBox(W_CSSLayout *l, W_CSSBox *box, double width, double height, double cbHeight)
{
	Strut inner;
	double content, resolved;

	if (box->replaced) {
		/* its height by its ratio when it is not given */
		double nw, nh, natural, ratio;

		naturalSize(box, &nw, &nh, &natural);
		ratio = preferredRatio(box, natural);
		replacedSize(box, -1, cbHeight);
		box->width = width;
		if (height >= 0)
			box->height = height;
		else if (ratio > 0)
			box->height = width / ratio;
		return box->height;
	}
	if (box->tablePart == W_CSSTableWrapper) {
		/* a table: laid out as a block that wide, its own rules taking its width */
		Strut strut;
		double x = box->x, y = box->y, edges = box->margin[W_CSSLeft] + box->margin[W_CSSRight]
		    + box->border[W_CSSLeft] + box->border[W_CSSRight] + box->padding[W_CSSLeft] + box->padding[W_CSSRight];

		memset(&strut, 0, sizeof(strut));
		layoutBlock(l, box, width + edges, cbHeight, 0, &strut, &resolved);
		box->x = x, box->y = y;
		return box->height;
	}
	box->width = width;
	box->bfcX = box->bfcY = 0;
	if (height >= 0)
		box->height = height;
	else
		blockHeight(box, 0, cbHeight);
	memset(&inner, 0, sizeof(inner));
	box->sized = height >= 0;
	content = layoutContent(l, box, cbHeight, &inner, &resolved) + strutValue(&inner);
	box->sized = 0;
	if (height >= 0)
		box->height = height;
	else
		blockHeight(box, content, cbHeight);
	placeMarker(l, box);
	centerWidgetContent(box, content);
	return content;
}

/* the table box in its wrapper, after the captions above it: no margins, laid out by csstable.c */
static void layoutTableBox(W_CSSLayout *l, W_CSSBox *box, double cbWidth, double cbHeight, double cursor,
			   Strut *strut, double *resolvedAbove)
{
	W_CSSBoxEdges(box, cbWidth);
	placeBox(box, cursor, strut, resolvedAbove);
	box->x = 0;
	box->bfcX = (box->parent ? box->parent->bfcX : 0) + box->border[W_CSSLeft] + box->padding[W_CSSLeft];
	box->bfcY = (box->parent ? box->parent->bfcY : 0) + box->y + box->border[W_CSSTop] + box->padding[W_CSSTop];
	W_CSSLayoutTable(l, box, cbWidth, cbHeight);
	memset(strut, 0, sizeof(*strut));
}

/*
 * A block-level box in normal flow: its width, its children, its height.
 * cursor is where in the parent's content box the margins in *strut
 * (which take the box's own top margin here) begin; *strut is returned
 * with the margins pending after the box. When the strut is inherited
 * (it belongs to boxes above the parent, whose top is not placed yet)
 * and the box resolves it, *resolvedAbove gets its value and the box
 * sits at cursor: the margins went above the parent.
 */
static int layoutBlock(W_CSSLayout *l, W_CSSBox *box, double cbWidth, double cbHeight, double cursor, Strut *strut,
			double *resolvedAbove)
{
	int topSeparated, bottomSeparated, autoHeight;
	double content, contentResolved;
	Strut inner;

	if (box->tablePart == W_CSSTableBox) {
		layoutTableBox(l, box, cbWidth, cbHeight, cursor, strut, resolvedAbove);
		return 0;
	}
	if (box->replaced) {
		W_CSSBoxEdges(box, cbWidth);
		replacedSize(box, cbWidth, cbHeight);
	}
	blockWidth(l, box, cbWidth);
	box->x = box->margin[W_CSSLeft];
	strutAdd(strut, box->margin[W_CSSTop]);
	/* where its border box would go: the floats may push it lower */
	double parentX = box->parent ? box->parent->bfcX : 0, parentY = box->parent ? box->parent->bfcY : 0;
	double natural = parentY + cursor + strutValue(strut), top = floatClearance(l, box, natural, parentX, cbWidth);
	W_CSSLayoutLength(box->style, W_CSSP_Height, 0, &autoHeight);
	if (box->node == NULL || box->tablePart == W_CSSTableWrapper)
		autoHeight = 1;
	if (box->replaced)
		autoHeight = 0;
	topSeparated = box->border[W_CSSTop] > 0 || box->padding[W_CSSTop] > 0 || box->formattingRoot || isRoot(box, l)
	    || top > natural;
	bottomSeparated = box->border[W_CSSBottom] > 0 || box->padding[W_CSSBottom] > 0 || box->formattingRoot
	    || isRoot(box, l) || !autoHeight;
	if (topSeparated) {
		placeBox(box, cursor, strut, resolvedAbove);
		/* clearance: below the floats it may not be beside (9.5.2) */
		box->y += top - natural;
		box->bfcY = top + box->border[W_CSSTop] + box->padding[W_CSSTop];
		memset(&inner, 0, sizeof(inner));
	} else {
		inner = *strut;
		inner.inherited = 1;
	}
	if (!topSeparated)
		box->bfcY = parentY + cursor;
	box->bfcX = parentX + box->x + box->border[W_CSSLeft] + box->padding[W_CSSLeft];
	/* the height first as its own property gives it: a basis for the children's percentages */
	blockHeight(box, 0, cbHeight);
	content = layoutContent(l, box, cbHeight, &inner, &contentResolved);
	if (!topSeparated) {
		if (!isnan(contentResolved)) {
			/* the first content resolved the margins above it: they are above this box too */
			Strut resolved = *strut;

			resolved.positive = contentResolved, resolved.negative = 0;
			placeBox(box, cursor, &resolved, resolvedAbove);
			if (strut->inherited)
				*resolvedAbove = contentResolved;
			memset(strut, 0, sizeof(*strut));
		} else {
			blockHeight(box, 0, cbHeight);
			if (!bottomSeparated && box->height == 0) {
				/* empty: every margin collapses through it (8.3.1), and goes on; its top border edge where a
				 * bottom border would put it, after the margins above (an inherited strut's go above the
				 * parent): where its floats were placed */
				int inherited = strut->inherited;
				double above = inherited ? 0 : strutValue(strut);

				*strut = inner;
				strut->inherited = inherited;
				strutAdd(strut, box->margin[W_CSSBottom]);
				box->y = cursor + above;
				placeMarker(l, box);
				return 1;
			}
			/* nothing inside, but a height or a bottom edge: the margins go above the box */
			{
				Strut above = inner;

				above.inherited = strut->inherited;
				placeBox(box, cursor, &above, resolvedAbove);
			}
			memset(strut, 0, sizeof(*strut));
			memset(&inner, 0, sizeof(inner));
		}
	}
	if (bottomSeparated) {
		/* the last child's margin stays inside */
		content += strutValue(&inner);
		memset(&inner, 0, sizeof(inner));
	}
	blockHeight(box, content, cbHeight);
	if (box->height > content)
		/* a min-height made room: the margins below no longer meet the children's */
		memset(&inner, 0, sizeof(inner));
	centerWidgetContent(box, content);
	*strut = inner;
	strut->inherited = 0;
	strutAdd(strut, box->margin[W_CSSBottom]);
	placeMarker(l, box);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Atomic inlines and intrinsic widths                                */
/* ------------------------------------------------------------------ */

static void edgesWidth(W_CSSBox *box, double *edges)
{
	*edges = box->border[W_CSSLeft] + box->border[W_CSSRight] + box->padding[W_CSSLeft] + box->padding[W_CSSRight];
}

/* the widths a box takes; ownWidth: a width of a length is them, else its content's are */
static void intrinsicWidths(W_CSSLayout *l, W_CSSBox *box, double *min, double *max, int ownWidth)
{
	double edges, width;
	int autoWidth;

	W_CSSBoxEdges(box, 0);
	edgesWidth(box, &edges);
	edges += (isAuto(box, W_CSSP_MarginLeft) ? 0 : box->margin[W_CSSLeft])
	    + (isAuto(box, W_CSSP_MarginRight) ? 0 : box->margin[W_CSSRight]);
	/* a table: its table box's (and its captions') */
	if (box->tablePart == W_CSSTableWrapper) {
		W_CSSTableIntrinsicWidths(l, box->table, min, max);
		*min += edges;
		*max += edges;
		return;
	}
	/* a replaced box: its size; none at least when a percentage may shrink it (Sizing 3, 5.2.2) */
	if (box->replaced) {
		replacedSize(box, -1, -1);
		*max = box->width + edges;
		*min = dependsOnBasis(box, W_CSSP_Width) || dependsOnBasis(box, W_CSSP_MaxWidth) ? edges : *max;
		return;
	}
	width = contentSize(box, W_CSSP_Width, 0, 1, &autoWidth, NULL);
	/* a cell's width is what it asks, its content still its minimum (csstable.c) */
	if (ownWidth && !autoWidth && box->tablePart != W_CSSTableCell
	    && onlyValue(W_CSSLayoutValue(box->style, W_CSSP_Width))->type == W_CSSDimension) {
		*min = *max = width + edges;
		return;
	}
	*min = *max = 0;
	if (box->flex) {
		W_CSSFlexIntrinsicWidths(l, box, min, max);
		*min += edges;
		*max += edges;
		return;
	}
	if (box->grid) {
		W_CSSGridIntrinsicWidths(l, box, min, max);
		*min += edges;
		*max += edges;
		return;
	}
	if (box->inlines)
		W_CSSInlineIntrinsicWidths(l, box, min, max);
	for (W_CSSBox *child = box->first; child; child = child->next) {
		double cmin, cmax;

		W_CSSIntrinsicWidths(l, child, &cmin, &cmax);
		if (cmin > *min)
			*min = cmin;
		if (cmax > *max)
			*max = cmax;
	}
	/* floats: each as wide as its own at least, all of them beside the rest at most */
	{
		double floats = 0;

		for (int i = 0; i < box->floatCount + (box->inlines ? box->inlines->anchorCount : 0); i++) {
			W_CSSBox *f = i < box->floatCount ? box->floats[i] : box->inlines->anchorBox[i - box->floatCount];
			double cmin, cmax;

			if (!f->floating)
				continue;
			W_CSSIntrinsicWidths(l, f, &cmin, &cmax);
			if (cmin > *min)
				*min = cmin;
			floats += cmax;
		}
		*max += floats;
	}
	*min += edges;
	*max += edges;
}

void W_CSSIntrinsicWidths(W_CSSLayout *l, W_CSSBox *box, double *min, double *max)
{
	intrinsicWidths(l, box, min, max, 1);
}

void W_CSSContentIntrinsicWidths(W_CSSLayout *l, W_CSSBox *box, double *min, double *max)
{
	intrinsicWidths(l, box, min, max, 0);
}

/* an atomic inline's width by shrink-to-fit (10.3.9), then its content and height (10.6.6) */
void W_CSSLayoutAtomic(W_CSSLayout *l, W_CSSBox *box, double available, double containingWidth)
{
	double edges, width, minWidth, maxWidth, content, resolved;
	int autoWidth, hasMax;
	Strut inner;

	W_CSSBoxEdges(box, containingWidth);
	for (int i = W_CSSRight; i <= W_CSSLeft; i += 2)
		if (isAuto(box, i == W_CSSRight ? W_CSSP_MarginRight : W_CSSP_MarginLeft))
			box->margin[i] = 0;
	for (int i = W_CSSTop; i <= W_CSSBottom; i += 2)
		if (isAuto(box, i == W_CSSTop ? W_CSSP_MarginTop : W_CSSP_MarginBottom))
			box->margin[i] = 0;
	if (box->replaced) {
		/* its size its own (10.3.2, 10.6.2); its baseline its bottom margin edge (10.8.1) */
		replacedSize(box, containingWidth, -1);
		box->baseline = box->margin[W_CSSTop] + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height
		    + box->padding[W_CSSBottom] + box->border[W_CSSBottom] + box->margin[W_CSSBottom];
		return;
	}
	edgesWidth(box, &edges);
	width = contentSize(box, W_CSSP_Width, containingWidth, 1, &autoWidth, NULL);
	if (autoWidth) {
		double preferredMin, preferred;

		W_CSSIntrinsicWidths(l, box, &preferredMin, &preferred);
		available -= box->margin[W_CSSLeft] + box->margin[W_CSSRight];
		width = fmin(fmax(preferredMin, available), preferred) - edges - box->margin[W_CSSLeft]
		    - box->margin[W_CSSRight];
		if (width < 0)
			width = 0;
	}
	maxWidth = contentSize(box, W_CSSP_MaxWidth, containingWidth, 1, NULL, &hasMax);
	minWidth = contentSize(box, W_CSSP_MinWidth, containingWidth, 1, NULL, NULL);
	box->width = clampSize(width, minWidth, maxWidth, hasMax);
	memset(&inner, 0, sizeof(inner));
	box->height = 0;
	blockHeight(box, 0, -1);
	content = layoutContent(l, box, -1, &inner, &resolved);
	content += strutValue(&inner);
	blockHeight(box, content, -1);
	centerWidgetContent(box, content);
	/*
	 * its baseline: its last line box's, the bottom margin edge when it has
	 * none or is a scroll container (10.8.1; overflow: clip, of Overflow 3,
	 * clips without scrolling: the lines keep their baseline)
	 */
	{
		const char *x = W_CSSLayoutIdent(box->style, W_CSSP_OverflowX);
		int scrolls = x && strcasecmp(x, "visible") != 0 && strcasecmp(x, "clip") != 0;
		const W_CSSBox *b = box;
		double offset = box->margin[W_CSSTop] + box->border[W_CSSTop] + box->padding[W_CSSTop];
		int found = 0;

		/* an inline-table: its first row's (17.5.4, 10.8.1) */
		if (box->tablePart == W_CSSTableWrapper) {
			const W_CSSBox *t = box->table->box;

			if (box->table->baseline >= 0) {
				box->baseline = offset + t->y + t->border[W_CSSTop] + t->padding[W_CSSTop] + box->table->baseline;
				found = 1;
			}
			b = NULL;
		}
		while (b && !scrolls) {
			if (b->inlines && b->inlines->lineCount > 0) {
				const W_CSSLine *last = &b->inlines->lines[b->inlines->lineCount - 1];

				box->baseline = offset + last->top + last->baseline;
				found = 1;
				break;
			}
			if (!b->last)
				break;
			/* down into the last child that has lines */
			{
				const W_CSSBox *c = b->last;

				offset += c->y + c->border[W_CSSTop] + c->padding[W_CSSTop];
				b = c;
			}
		}
		if (!found)
			box->baseline = box->margin[W_CSSTop] + box->border[W_CSSTop] + box->padding[W_CSSTop]
			    + box->height + box->padding[W_CSSBottom] + box->border[W_CSSBottom] + box->margin[W_CSSBottom];
	}
	placeMarker(l, box);
}

/* ------------------------------------------------------------------ */
/* Positioning                                                        */
/* ------------------------------------------------------------------ */

/* top, right, bottom or left: px, *isAutoOut when auto (a percentage of a basis that is not definite is auto) */
static double offsetValue(const W_CSSStyle *style, W_CSSLayoutProperty property, double basis, int definite,
			  int *isAutoOut)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(style, property));
	double px;

	*isAutoOut = 1;
	if (v == NULL || v->type == W_CSSIdent || (!definite && v->type != W_CSSDimension) || !W_CSSLayoutValueInPx(v, basis, &px))
		return 0;
	*isAutoOut = 0;
	return px;
}

/*
 * A relatively positioned box's offset (9.4.3): left against right, the
 * start one winning in the containing block's direction; top against
 * bottom, top winning.
 */
static void relativeOffset(const W_CSSStyle *style, const W_CSSStyle *containing, double cbWidth, double cbHeight,
			   double *rx, double *ry)
{
	int autoLeft, autoRight, autoTop, autoBottom;
	double left = offsetValue(style, W_CSSP_Left, cbWidth, 1, &autoLeft);
	double right = offsetValue(style, W_CSSP_Right, cbWidth, 1, &autoRight);
	double top = offsetValue(style, W_CSSP_Top, cbHeight, cbHeight >= 0, &autoTop);
	double bottom = offsetValue(style, W_CSSP_Bottom, cbHeight, cbHeight >= 0, &autoBottom);

	if (autoLeft && autoRight)
		*rx = 0;
	else if (autoLeft)
		*rx = -right;
	else if (autoRight || !rightToLeft(containing))
		*rx = left;
	else
		*rx = -right;
	*ry = autoTop ? (autoBottom ? 0 : -bottom) : top;
}

/* a box's height as a basis for its children's percentages: -1 when its height property depends on its content */
static double heightBasis(const W_CSSBox *box)
{
	int autoHeight;
	const W_CSSValue *v;

	if (box->node == NULL)
		return -1;
	if (box->position == W_CSSPositionAbsolute || box->position == W_CSSPositionFixed)
		return box->height;
	v = onlyValue(W_CSSLayoutValue(box->style, W_CSSP_Height));
	W_CSSLayoutLength(box->style, W_CSSP_Height, 0, &autoHeight);
	return autoHeight || (v && v->type != W_CSSDimension) ? -1 : box->height;
}

static void placeInside(W_CSSLayout *l, W_CSSBox *box);

/* a box on the canvas: its border box (its relative offset in), then what it holds; ox, oy its parent's content box */
static void placeOnCanvas(W_CSSLayout *l, W_CSSBox *box, double ox, double oy, const W_CSSStyle *containing,
			  double cbWidth, double cbHeight)
{
	box->rx = box->ry = 0;
	if (box->position == W_CSSPositionRelative)
		relativeOffset(box->style, containing, cbWidth, cbHeight, &box->rx, &box->ry);
	box->absX = ox + box->x + box->rx;
	box->absY = oy + box->y + box->ry;
	placeInside(l, box);
}

/* the static position of an absolutely positioned box that was among block-level children, after previous */
static void blockStatic(W_CSSBox *container, W_CSSBox *box, double cx, double cy)
{
	box->staticX = box->staticRtl ? cx + container->width : cx;
	box->staticY = cy;
	if (box->anchorPrevious) {
		const W_CSSBox *p = box->anchorPrevious;

		box->staticY = p->absY - p->ry + p->border[W_CSSTop] + p->padding[W_CSSTop] + p->height
		    + p->padding[W_CSSBottom] + p->border[W_CSSBottom] + p->margin[W_CSSBottom];
	}
	box->staticKnown = 1;
}

static void placeInside(W_CSSLayout *l, W_CSSBox *box)
{
	double cx = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft];
	double cy = box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->shift;
	double basis = heightBasis(box);

	for (W_CSSBox *child = box->first; child; child = child->next)
		placeOnCanvas(l, child, cx, cy, box->style, box->width, basis);
	for (int i = 0; i < box->outOfFlowCount; i++)
		blockStatic(box, box->outOfFlow[i], cx, cy);
	for (int i = 0; i < box->floatCount; i++)
		placeOnCanvas(l, box->floats[i], cx, cy, box->style, box->width, basis);
	if (box->inlines) {
		W_CSSInline *in = box->inlines;

		/* inline boxes: their offsets, painted in their lines */
		for (int i = 0; i < in->boxCount; i++) {
			W_CSSInlineBox *b = in->boxes[i];

			b->rx = b->ry = 0;
			if (b->node && positionOf(b->style) == W_CSSPositionRelative)
				relativeOffset(b->style, box->style, box->width, basis, &b->rx, &b->ry);
		}
		/* atomic inlines: moved with the relatively positioned inline boxes around them */
		for (int i = 0, k = 0; i < in->length && k < in->atomicCount; i++)
			if (in->text[i] == OBJECT_REPLACEMENT) {
				double dx = 0, dy = 0;

				for (const W_CSSInlineBox *b = in->owner[i]; b; b = b->parent)
					dx += b->rx, dy += b->ry;
				placeOnCanvas(l, in->atomics[k++], cx + dx, cy + dy, box->style, box->width, basis);
			}
		for (int i = 0; i < in->anchorCount; i++) {
			W_CSSBox *a = in->anchorBox[i];
			double x, y;

			if (a->floating) {
				placeOnCanvas(l, a, cx, cy, box->style, box->width, basis);
				continue;
			}
			W_CSSInlinePoint(in, in->anchorIndex[i], a->blockLevel, &x, &y);
			if (a->blockLevel && a->staticRtl)
				x = box->width;
			a->staticX = cx + x;
			a->staticY = cy + y;
			a->staticKnown = 1;
		}
	}
	if (box->marker)
		placeOnCanvas(l, box->marker, cx, cy, box->style, box->width, basis);
}

/* the horizontal dimensions of an absolutely positioned box (10.3.7) at a given width (autoWidth: shrink-to-fit) */
static void absoluteWidth(W_CSSBox *box, double cbWidth, double width, int autoWidth, double staticLeft,
			  double staticRight, double preferredMin, double preferred, double *leftOut)
{
	int autoLeft, autoRight;
	int autoMarginLeft = isAuto(box, W_CSSP_MarginLeft), autoMarginRight = isAuto(box, W_CSSP_MarginRight);
	double left = offsetValue(box->style, W_CSSP_Left, cbWidth, 1, &autoLeft);
	double right = offsetValue(box->style, W_CSSP_Right, cbWidth, 1, &autoRight);
	double edges, ml, mr;

	edgesWidth(box, &edges);
	ml = autoMarginLeft ? 0 : box->margin[W_CSSLeft];
	mr = autoMarginRight ? 0 : box->margin[W_CSSRight];
	if (autoLeft && autoRight && autoWidth) {
		/* where the flow would have put it, from the side its lines start */
		if (box->staticRtl)
			right = staticRight, autoRight = 0;
		else
			left = staticLeft, autoLeft = 0;
	}
	if (!autoLeft && !autoRight && !autoWidth) {
		double rest = cbWidth - left - right - width - edges;

		if (autoMarginLeft && autoMarginRight) {
			if (rest >= 0)
				ml = mr = rest / 2;
			else if (box->staticRtl)
				mr = 0, ml = rest;
			else
				ml = 0, mr = rest;
		} else if (autoMarginLeft)
			ml = rest - mr;
		else if (autoMarginRight)
			mr = rest - ml;
		/* over-constrained: the end side gives way */
		else if (box->staticRtl)
			left = rest + left - ml - mr;
	} else {
		/* shrink-to-fit: the room left with the other side at 0 */
		double room = cbWidth - (autoLeft ? 0 : left) - (autoRight ? 0 : right);

		if (autoWidth && (autoLeft || autoRight)) {
			width = fmin(fmax(preferredMin, room), preferred) - edges - ml - mr;
			if (width < 0)
				width = 0;
		} else if (autoWidth) {
			width = cbWidth - left - right - edges - ml - mr;
			if (width < 0)
				width = 0;
		}
		if (autoLeft)
			left = cbWidth - right - ml - mr - edges - width;
	}
	box->width = width;
	box->margin[W_CSSLeft] = ml;
	box->margin[W_CSSRight] = mr;
	*leftOut = left;
}

/* the vertical dimensions of an absolutely positioned box (10.6.4) at a given height (autoHeight: its content's) */
static void absoluteHeight(W_CSSBox *box, double cbHeight, double height, int autoHeight, double content,
			   double staticTop, double *topOut)
{
	int autoTop, autoBottom;
	int autoMarginTop = isAuto(box, W_CSSP_MarginTop), autoMarginBottom = isAuto(box, W_CSSP_MarginBottom);
	double top = offsetValue(box->style, W_CSSP_Top, cbHeight, 1, &autoTop);
	double bottom = offsetValue(box->style, W_CSSP_Bottom, cbHeight, 1, &autoBottom);
	double edges = box->border[W_CSSTop] + box->border[W_CSSBottom] + box->padding[W_CSSTop]
	    + box->padding[W_CSSBottom];
	double mt = autoMarginTop ? 0 : box->margin[W_CSSTop], mb = autoMarginBottom ? 0 : box->margin[W_CSSBottom];

	if (autoTop && autoBottom) {
		top = staticTop, autoTop = 0;
		if (autoHeight)
			height = content;
	} else if (!autoTop && !autoBottom && !autoHeight) {
		double rest = cbHeight - top - bottom - height - edges;

		if (autoMarginTop && autoMarginBottom)
			mt = mb = rest / 2;
		else if (autoMarginTop)
			mt = rest - mb;
		else if (autoMarginBottom)
			mb = rest - mt;
	} else {
		if (autoHeight && (autoTop || autoBottom))
			height = content;
		else if (autoHeight) {
			height = cbHeight - top - bottom - edges - mt - mb;
			if (height < 0)
				height = 0;
		}
		if (autoTop)
			top = cbHeight - bottom - mt - mb - edges - height;
	}
	box->height = height;
	box->margin[W_CSSTop] = mt;
	box->margin[W_CSSBottom] = mb;
	*topOut = top;
}

/*
 * An absolutely positioned box laid out in its containing block: the
 * padding box of its positioned ancestor, or the viewport's (the initial
 * containing block; fixed ones always, the canvas not scrolling). Its
 * width by 10.3.7 then 10.4 (the rules again at max-width, at
 * min-width), its content, its height by 10.6.4 then 10.7.
 */
static void layoutPositioned(W_CSSLayout *l, W_CSSBox *box)
{
	const W_CSSBox *cb = box->containingBlock;
	double cbX = 0, cbY = 0, cbWidth = l->options.viewportWidth, cbHeight = l->options.viewportHeight;
	double preferredMin, preferred, width, minWidth, maxWidth, left, top, content, resolved;
	double height, minHeight, maxHeight, staticLeft, staticRight, staticTop;
	int autoWidth, autoHeight, hasMax;
	Strut inner;

	if (cb) {
		cbX = cb->absX + cb->border[W_CSSLeft];
		cbY = cb->absY + cb->border[W_CSSTop];
		cbWidth = cb->padding[W_CSSLeft] + cb->width + cb->padding[W_CSSRight];
		cbHeight = cb->padding[W_CSSTop] + cb->height + cb->padding[W_CSSBottom];
	}
	if (!box->staticKnown) {
		box->staticX = box->staticRtl ? cbX + cbWidth : cbX;
		box->staticY = cbY;
	}
	staticLeft = box->staticX - cbX;
	staticRight = cbX + cbWidth - box->staticX;
	staticTop = box->staticY - cbY;
	/* the preferred widths first: they take the margins of a basis of 0 */
	W_CSSIntrinsicWidths(l, box, &preferredMin, &preferred);
	W_CSSBoxEdges(box, cbWidth);
	width = contentSize(box, W_CSSP_Width, cbWidth, 1, &autoWidth, NULL);
	maxWidth = contentSize(box, W_CSSP_MaxWidth, cbWidth, 1, NULL, &hasMax);
	minWidth = contentSize(box, W_CSSP_MinWidth, cbWidth, 1, NULL, NULL);
	if (box->replaced) {
		/* its size its own (10.3.8, 10.6.5), min and max in: the offsets and margins take the rest */
		replacedSize(box, cbWidth, cbHeight);
		width = box->width;
		autoWidth = hasMax = 0;
		minWidth = 0;
	}
	absoluteWidth(box, cbWidth, width, autoWidth, staticLeft, staticRight, preferredMin, preferred, &left);
	if (hasMax && box->width > maxWidth)
		absoluteWidth(box, cbWidth, maxWidth, 0, staticLeft, staticRight, preferredMin, preferred, &left);
	if (box->width < minWidth)
		absoluteWidth(box, cbWidth, minWidth, 0, staticLeft, staticRight, preferredMin, preferred, &left);
	/* the content, at its height as its own property gives it */
	memset(&inner, 0, sizeof(inner));
	height = contentSize(box, W_CSSP_Height, cbHeight, 0, &autoHeight, NULL);
	if (box->replaced) {
		/* replacedSize's, from its width above */
		height = box->height;
		autoHeight = 0;
	}
	box->height = autoHeight ? 0 : height;
	content = layoutContent(l, box, cbHeight, &inner, &resolved);
	content += strutValue(&inner);
	maxHeight = contentSize(box, W_CSSP_MaxHeight, cbHeight, 0, NULL, &hasMax);
	minHeight = contentSize(box, W_CSSP_MinHeight, cbHeight, 0, NULL, NULL);
	if (box->replaced)
		hasMax = 0, minHeight = 0;
	absoluteHeight(box, cbHeight, height, autoHeight, content, staticTop, &top);
	if (hasMax && box->height > maxHeight)
		absoluteHeight(box, cbHeight, maxHeight, 0, content, staticTop, &top);
	if (box->height < minHeight)
		absoluteHeight(box, cbHeight, minHeight, 0, content, staticTop, &top);
	box->x = box->y = 0;
	box->absX = cbX + left + box->margin[W_CSSLeft];
	box->absY = cbY + top + box->margin[W_CSSTop];
	placeMarker(l, box);
}

/* every box on the canvas: the flow, then each absolutely positioned box (in tree order: its containing block and
 * its static position are placed by then); the canvas grows to hold them */
static void position(W_CSSLayout *l)
{
	placeOnCanvas(l, l->root, 0, 0, l->root->style, l->options.viewportWidth, l->options.viewportHeight);
	for (int i = 0; i < l->positionedCount; i++) {
		W_CSSBox *box = l->positioned[i];
		double right, bottom;

		layoutPositioned(l, box);
		placeInside(l, box);
		right = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width
		    + box->padding[W_CSSRight] + box->border[W_CSSRight] + box->margin[W_CSSRight];
		bottom = box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height
		    + box->padding[W_CSSBottom] + box->border[W_CSSBottom] + box->margin[W_CSSBottom];
		if (right > l->width)
			l->width = right;
		if (bottom > l->height)
			l->height = bottom;
	}
}

/* ------------------------------------------------------------------ */
/* The layout                                                         */
/* ------------------------------------------------------------------ */

static const W_DomNode *rootElement(const W_DomNode *document)
{
	for (const W_DomNode *n = document->first; n; n = n->next)
		if (n->type == W_DomElement)
			return n;
	return NULL;
}

static int hasBackground(const W_CSSLayout *l, const W_CSSBox *box)
{
	double rgba[4];
	const W_CSSValueList *images;

	if (box == NULL || box->node == NULL)
		return 0;
	if (W_CSSLayoutColor(l, box->style, W_CSSP_BackgroundColor, rgba) && rgba[3] > 0)
		return 1;
	/* background-image other than none (Backgrounds 3, 2.11.2: "transparent and none") */
	images = W_CSSLayoutValue(box->style, W_CSSP_BackgroundImage);
	for (int i = 0; i < images->count; i++)
		if (images->items[i].type != W_CSSComma && images->items[i].type != W_CSSWhitespace
		    && !(images->items[i].type == W_CSSIdent && strcasecmp(images->items[i].text, "none") == 0))
			return 1;
	return 0;
}

/*
 * The previous layout (options.previous) let go of all but its styles,
 * before the new one is made: its boxes are not kept alongside the new
 * ones. Its styles stay in its entries, where styleFor takes them.
 */
static void takeOver(W_CSSLayout *l, W_CSSLayout *previous)
{
	freeBox(previous->root);
	for (int i = 0; i < previous->positionedCount; i++)
		freeBox(previous->positioned[i]);
	for (int i = 0; i < previous->inlineBoxCount; i++)
		SX_Free(previous->inlineBoxes[i]);
	previous->root = previous->canvas = NULL;
	previous->positionedCount = previous->inlineBoxCount = 0;
	/* every style of it is in its entries: freed from there, those not taken */
	previous->styleCount = 0;
	l->previous = previous;
	l->options.previous = NULL;
}

/* the previous layout's styles that were not taken, and the rest of it, freed */
static void dropPrevious(W_CSSLayout *l)
{
	if (l->previous == NULL)
		return;
	W_CSSFreeKeptStyles(l->previous);
	W_FreeCSSLayout(l->previous);
	l->previous = NULL;
}

W_CSSLayout *W_CSSLayoutDocument(W_CSSCascade *cascade, const W_DomNode *document, const W_CSSLayoutOptions *options)
{
	W_CSSLayout *l = SX_Alloc(sizeof(W_CSSLayout));
	const W_DomNode *rootNode = rootElement(document);

	memset(l, 0, sizeof(*l));
	l->cascade = cascade;
	l->options = *options;
	l->fonts = W_NewCSSFonts(options->platform, cascade);
	l->base = W_DocumentBaseURL(document, options->base);
	l->width = options->viewportWidth;
	l->height = options->viewportHeight;
	if (options->previous)
		takeOver(l, options->previous);
	if (rootNode) {
		W_CSSStyle *style = styleFor(l, rootNode, NULL, W_CSSNoPseudoElement);
		Display d = displayOf(style);

		if (d.kind != DisplayNone) {
			Strut strut;
			double resolved = NAN;

			/* the root is always a block container (Display 3, 2.7) */
			d.kind = DisplayBlock;
			/* the styles, counters and generated texts first: a counter's start may depend on what follows */
			generate(l, rootNode, style, 0);
			W_CSSResolveGenerated(l);
			l->root = buildBlock(l, rootNode, style, d);
			memset(&strut, 0, sizeof(strut));
			layoutBlock(l, l->root, options->viewportWidth, options->viewportHeight, 0, &strut, &resolved);
			{
				const W_CSSBox *r = l->root;
				double bottom = r->y + r->border[W_CSSTop] + r->padding[W_CSSTop] + r->height
				    + r->padding[W_CSSBottom] + r->border[W_CSSBottom] + strutValue(&strut);
				double right = r->x + r->border[W_CSSLeft] + r->padding[W_CSSLeft] + r->width
				    + r->padding[W_CSSRight] + r->border[W_CSSRight] + r->margin[W_CSSRight];

				if (bottom > l->height)
					l->height = bottom;
				if (right > l->width)
					l->width = right;
			}
			position(l);
			/* the canvas takes the root's background, or the body's when the root has none (Backgrounds 3, 2.11.2) */
			l->canvas = l->root;
			if (!hasBackground(l, l->root) && W_DomIsHTML(rootNode, "html"))
				for (W_CSSBox *c = l->root->first; c; c = c->next)
					if (c->node && W_DomIsHTML(c->node, "body")) {
						l->canvas = c;
						break;
					}
		}
	}
	dropPrevious(l);
	return l;
}

void W_FreeCSSLayout(W_CSSLayout *l)
{
	if (l == NULL)
		return;
	freeBox(l->root);
	/* the absolutely positioned boxes are in no box's children */
	for (int i = 0; i < l->positionedCount; i++)
		freeBox(l->positioned[i]);
	SX_Free(l->positioned);
	W_CSSFreeGenerated(l);
	W_CSSFreeImages(l);
	for (int i = 0; i < l->inlineBoxCount; i++)
		SX_Free(l->inlineBoxes[i]);
	SX_Free(l->inlineBoxes);
	for (int i = l->styleCount - 1; i >= 0; i--)
		W_FreeCSSStyle(l->styles[i]);
	W_FreeCSSFonts(l->fonts);
	SX_Free(l->styles);
	SX_Free(l);
}

void W_CSSLayoutSize(const W_CSSLayout *l, double *width, double *height)
{
	*width = l->width;
	*height = l->height;
}

/* the box of an element, and the offset of its parent's content box from the canvas */
static const W_CSSBox *findIn(const W_CSSBox *box, const W_DomNode *element)
{
	for (; box; box = box->next) {
		const W_CSSBox *found;

		if (box->node == element)
			return box;
		if ((found = findIn(box->first, element)) != NULL)
			return found;
		/* the atomic inlines on its lines */
		for (int i = 0; box->inlines && i < box->inlines->atomicCount; i++)
			if ((found = findIn(box->inlines->atomics[i], element)) != NULL)
				return found;
		/* its floats */
		for (int i = 0; i < box->floatCount; i++)
			if ((found = findIn(box->floats[i], element)) != NULL)
				return found;
		for (int i = 0; box->inlines && i < box->inlines->anchorCount; i++)
			if (box->inlines->anchorBox[i]->floating && (found = findIn(box->inlines->anchorBox[i], element)) != NULL)
				return found;
	}
	return NULL;
}

/* the box of an element: in the flow, or in an absolutely positioned box */
static const W_CSSBox *findBox(const W_CSSLayout *l, const W_DomNode *element)
{
	const W_CSSBox *found = findIn(l->root, element);

	for (int i = 0; found == NULL && i < l->positionedCount; i++)
		found = findIn(l->positioned[i], element);
	return found;
}

const W_CSSStyle *W_CSSLayoutElementStyle(const W_CSSLayout *l, const W_DomNode *element)
{
	const W_CSSBox *box = findBox(l, element);

	return box ? box->style : NULL;
}

int W_CSSLayoutBorderBox(const W_CSSLayout *l, const W_DomNode *element, W_CSSRect *rect)
{
	const W_CSSBox *box = findBox(l, element);

	if (box == NULL)
		return 0;
	rect->x = box->absX;
	rect->y = box->absY;
	rect->width = box->border[W_CSSLeft] + box->padding[W_CSSLeft] + box->width + box->padding[W_CSSRight]
	    + box->border[W_CSSRight];
	rect->height = box->border[W_CSSTop] + box->padding[W_CSSTop] + box->height + box->padding[W_CSSBottom]
	    + box->border[W_CSSBottom];
	return 1;
}

int W_CSSLayoutLineCount(const W_CSSLayout *l, const W_DomNode *element)
{
	const W_CSSBox *box = findBox(l, element);

	return box && box->inlines ? box->inlines->lineCount : 0;
}

int W_CSSLayoutLine(const W_CSSLayout *l, const W_DomNode *element, int line, W_CSSRect *rect)
{
	const W_CSSBox *box = findBox(l, element);
	const W_CSSLine *ln;

	if (box == NULL || box->inlines == NULL || line < 0 || line >= box->inlines->lineCount)
		return 0;
	ln = &box->inlines->lines[line];
	rect->x = box->absX + box->border[W_CSSLeft] + box->padding[W_CSSLeft] + ln->left;
	rect->y = box->absY + box->border[W_CSSTop] + box->padding[W_CSSTop] + box->shift + ln->top;
	rect->width = ln->width;
	rect->height = ln->height;
	return 1;
}

/* the characters from start to end of an inline formatting context in UTF-8: a new string */
static char *inlineText(const W_CSSInline *in, int start, int end)
{
	char *text = SX_Alloc((size_t)(end > start ? end - start : 0) * SX_UTF8_MAX + 1);
	size_t n = 0;

	for (int i = start; i < end; i++)
		n += (size_t)SXUtf8Encode(in->text[i], text + n);
	text[n] = 0;
	return text;
}

char *W_CSSLayoutLineText(const W_CSSLayout *l, const W_DomNode *element, int line)
{
	const W_CSSBox *box = findBox(l, element);
	const W_CSSLine *ln;
	int start, end;

	if (box == NULL || box->inlines == NULL || line < 0 || line >= box->inlines->lineCount)
		return NULL;
	ln = &box->inlines->lines[line];
	/* from its first run to the start of the next line's */
	start = ln->runCount > 0 ? box->inlines->runs[ln->firstRun].start : 0;
	end = line + 1 < box->inlines->lineCount && box->inlines->lines[line + 1].runCount > 0
	    ? box->inlines->runs[box->inlines->lines[line + 1].firstRun].start : box->inlines->length;
	if (ln->runCount == 0)
		start = end;
	return inlineText(box->inlines, start, end);
}

char *W_CSSLayoutMarker(const W_CSSLayout *l, const W_DomNode *element, W_CSSRect *rect)
{
	const W_CSSBox *box = findBox(l, element);
	const W_CSSBox *m;

	if (box == NULL || (m = box->marker) == NULL)
		return NULL;
	rect->x = m->absX;
	rect->y = m->absY;
	rect->width = m->border[W_CSSLeft] + m->padding[W_CSSLeft] + m->width + m->padding[W_CSSRight]
	    + m->border[W_CSSRight];
	rect->height = m->border[W_CSSTop] + m->padding[W_CSSTop] + m->height + m->padding[W_CSSBottom]
	    + m->border[W_CSSBottom];
	return inlineText(m->inlines, 0, m->inlines ? m->inlines->length : 0);
}
