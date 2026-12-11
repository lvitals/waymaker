/*
 * csslayoutP.h -- the boxes of a styled document, laid out and painted
 * (private; csslayout.c, cssinline.c, csspaint.c, cssfont.c)
 *
 * The box tree of CSS Display 3 built from the elements and their styles
 * (csscascade.c): block containers, the inline content of each, anonymous
 * block boxes around inline runs that sit among blocks, a block inside an
 * inline splitting it. Laid out at a given width by the visual formatting
 * model of CSS 2.1 (9, 10), with the sizing of CSS Box Sizing 3: block
 * widths and margins, heights from content, margins collapsing (8.3.1),
 * min and max sizes; inline formatting contexts (CSS Inline 3, Text 3):
 * white space processed, lines broken where UAX #14 lets them
 * (linebreak.c), inline boxes and atomic inlines (inline-block) on line
 * boxes, aligned vertically and by text-align. Painted through a
 * document device in the order of CSS 2.1, appendix E: backgrounds and
 * borders, then text and its decorations. Floats, positioning, lists'
 * markers and tables (csstable.c) too.
 *
 * Lengths are CSS pixels, y down, from the top left of the initial
 * containing block. Not here yet: replaced elements, the bidirectional
 * reordering of lines, OpenType shaping (each character is its glyph).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSLAYOUTP_H
#define WINGS_CSSLAYOUTP_H

#include "csscascadeP.h"
#include "csscolorP.h"
#include "cssfontP.h"
#include <Sextant/SXGraphics.h>
#include <Sextant/SXLayout.h>
#include <Sextant/SXPlatform.h>

typedef struct SXLayout W_CSSLayout;

/* the options of SXLayout.h */
typedef SXLayoutOptions W_CSSLayoutOptions;

/* the document's root element laid out with the cascade's styles; options as above */
W_CSSLayout *W_CSSLayoutDocument(W_CSSCascade *cascade, const W_DomNode *document, const W_CSSLayoutOptions *options);
void W_FreeCSSLayout(W_CSSLayout *layout);

/* how far the content reaches: the root's margin box, the viewport at least */
void W_CSSLayoutSize(const W_CSSLayout *layout, double *width, double *height);

/* the layout painted through device; cssToPage takes CSS pixels to the page */
void W_CSSPaintLayout(const W_CSSLayout *layout, SXDevice *device, SXMatrix cssToPage);
/* ... with the viewport scrolled to scrollX, scrollY px: the fixed and sticky boxes where that puts them */
void W_CSSPaintLayoutScrolled(const W_CSSLayout *layout, SXDevice *device, SXMatrix cssToPage, double scrollX,
			      double scrollY);

/* ---- Pages (csspage.c; Paged Media 3, Fragmentation 3) ---- */

/* a page: the slice of the layout it shows, laid out at the page area's width (SXLayout.h) */
typedef SXPage W_CSSPage;

/*
 * The layout cut into pages of height px (the page area's): their count,
 * the pages in *pages (SX_Free). Lay the document out for this with the
 * media type print and the page area as the viewport.
 */
int W_CSSPaginate(const W_CSSLayout *layout, double height, W_CSSPage **pages);
/* one page painted: cssToPage takes CSS px of the page area (its top left 0, 0) to the page */
void W_CSSPaintPage(const W_CSSLayout *layout, const W_CSSPage *page, SXDevice *device, SXMatrix cssToPage);

/* the page box of a page (Paged Media 3, 7, 8), in px (SXLayout.h) */
typedef SXPageBox W_CSSPageBox;

/* the page box  gives a page (its type and pseudo-classes) of a document whose root has the style root; the
 * default size the caller's (size: auto) */
void W_CSSPageGeometry(W_CSSCascade *cascade, const W_CSSStyle *root, const char *name, unsigned pseudos,
		       double defaultWidth, double defaultHeight, W_CSSPageBox *box);

typedef SXRect W_CSSRect;

/* the style of the first box an element generates (the layout's); NULL when it generates none */
const W_CSSStyle *W_CSSLayoutElementStyle(const W_CSSLayout *layout, const W_DomNode *element);
/* the border box of the first box an element generates; 0 when it generates none */
int W_CSSLayoutBorderBox(const W_CSSLayout *layout, const W_DomNode *element, W_CSSRect *box);
/* the line boxes of the block container an element generates: how many, and the rect of one */
int W_CSSLayoutLineCount(const W_CSSLayout *layout, const W_DomNode *element);
int W_CSSLayoutLine(const W_CSSLayout *layout, const W_DomNode *element, int line, W_CSSRect *rect);
/* ... the characters on one (UTF-8, white space processed, an atomic inline U+FFFC), a new string (SX_Free); NULL
 * when there is no such line */
char *W_CSSLayoutLineText(const W_CSSLayout *layout, const W_DomNode *element, int line);
/* the outside marker of a list item: its border box, and its text as a new string; NULL when it has none */
char *W_CSSLayoutMarker(const W_CSSLayout *layout, const W_DomNode *element, W_CSSRect *box);

/* ---- Inside: what the layout keeps, for painting (csslayout.c, cssinline.c, csspaint.c) ---- */

/* the sides, the indexes of margins, borders and paddings: those of SXLayout.h */
enum { W_CSSTop = SXTop, W_CSSRight = SXRight, W_CSSBottom = SXBottom, W_CSSLeft = SXLeft };

typedef struct W_CSSBox W_CSSBox;
typedef struct W_CSSImage W_CSSImage;
typedef struct W_CSSInline W_CSSInline;

/* an inline box (an element's, or the root inline box of a block container) */
typedef struct W_CSSInlineBox {
	const W_DomNode *node;
	const W_CSSStyle *style;
	struct W_CSSInlineBox *parent;
	double margin[4], border[4], padding[4];	/* only the left and right ones take room in a line */
	/* a block inside it cut it: the part before has no end edge, the part after no start edge */
	int noStart, noEnd;
	double rx, ry;			/* a relatively positioned one's offset (CSS 2.1, 9.4.3) */
} W_CSSInlineBox;

/* a run of glyphs of one font and one inline box on a line */
typedef struct {
	W_CSSInlineBox *box;
	SXFont *font;
	double x, baseline;		/* the pen at its start, in the container's content box */
	double fontSize;
	int start, count;		/* its characters in the container's text */
	double justify;			/* what text-align: justify adds after each of its word separators */
} W_CSSGlyphRun;

/* the part of an inline box on a line: what its background and borders cover */
typedef struct {
	W_CSSInlineBox *box;
	double x0, x1;			/* its border box, left and right */
	double top, bottom;		/* its content area */
	double baseline;
	int first, last;		/* its left edge is on this line, its right edge */
} W_CSSInlineFragment;

typedef struct {
	double top, height, baseline;	/* in the container's content box (its baseline from its top) */
	double left, width;		/* what it holds */
	int firstRun, runCount;		/* into W_CSSInline.runs */
	int firstFragment, fragmentCount;
} W_CSSLine;

/* what white space processing (Text 3, 4.1) made of a character */
#define W_CSS_CHAR_COLLAPSIBLE 1	/* a space that collapses: removed at the start and the end of a line */
#define W_CSS_CHAR_HANGS 2		/* a preserved space that wraps: hangs at the end of a line */
#define W_CSS_CHAR_TAB 4		/* a preserved tab: to the next tab stop */
#define W_CSS_CHAR_FORCED 8		/* a preserved segment break or <br>: the line ends after it, drawn as nothing */

struct W_CSSInline {
	unsigned *text;			/* the characters after white space processing */
	unsigned char *flags;		/* W_CSS_CHAR_* of each */
	unsigned *glyphs;
	SXFont **fonts;
	double *advances;		/* px, letter- and word-spacing in */
	W_CSSInlineBox **owner;		/* the innermost inline box of each character */
	int length;
	W_CSSInlineBox **boxes;		/* every inline box, the root first */
	int boxCount;
	W_CSSBox **atomics;		/* each U+FFFC of the text, in order: an inline-block */
	int atomicCount;
	W_CSSLine *lines;
	int lineCount;
	W_CSSGlyphRun *runs;
	int runCount, runCapacity;
	W_CSSInlineFragment *fragments;
	int fragmentCount, fragmentCapacity;
	/* where inline boxes open and close: at each position (length + 1), the boxes that open there, then close */
	struct W_CSSEdge *edges;
	int edgeCount, edgeCapacity;
	/* where an absolutely positioned box out of this flow would have been: before this character (its static
	 * position, CSS 2.1, 10.3.7) */
	int *anchorIndex;
	W_CSSBox **anchorBox;
	int anchorCount;
};

typedef struct W_CSSEdge {
	int position;			/* before this character */
	int open;			/* the box opens (its left edge), else closes */
	W_CSSInlineBox *box;
} W_CSSEdge;

struct W_CSSBox {
	const W_DomNode *node;		/* NULL: anonymous */
	const W_CSSStyle *style;	/* an anonymous box's: its parent's, read only for what is inherited */
	W_CSSBox *parent, *first, *last, *next;
	int atomic;			/* an inline-level block container (inline-block): sits on a line */
	int formattingRoot;		/* establishes a block formatting context */
	double x, y;			/* the border box, in the parent's content box (an atomic one: on its line) */
	double width, height;		/* the content box */
	double margin[4], border[4], padding[4];
	W_CSSInline *inlines;		/* the inline content of a block container whose children are inline; NULL none */
	W_CSSBox *marker;		/* a list item's marker outside it (Lists 3, 3.2): its box, in this one's content box */
	double baseline;		/* an atomic inline's, from its margin box top */
	/* positioning (CSS 2.1, 9.3, 9.6, 10.3.7, 10.6.4) */
	int position;			/* W_CSSPosition* */
	double rx, ry;			/* a relatively positioned box's offset from where the flow put it */
	double absX, absY;		/* the border box on the canvas, its offsets in */
	int zIndex, hasZIndex;		/* z-index: an integer, or auto */
	W_CSSBox **outOfFlow;		/* the absolutely positioned boxes among its block-level children, in tree order */
	int outOfFlowCount;
	/* an absolutely positioned box: its containing block (NULL: the viewport's), the block container it was in
	 * and the child before it there (its static position when it is not in a line), whether it was
	 * block-level, its static position on the canvas once known */
	W_CSSBox *containingBlock, *anchorContainer, *anchorPrevious;
	int blockLevel, staticKnown, staticRtl;
	double staticX, staticY;	/* its start edge (left, right when staticRtl) and top: on the canvas */
	int order;			/* when it was made: the boxes of elements in tree order */
	/* floats (CSS 2.1, 9.5) */
	int floating;			/* W_CSSFloat*: this box floats */
	W_CSSBox **floats;		/* the floats among its block-level children, in tree order (anchorPrevious: after which) */
	int floatCount;
	double bfcX, bfcY;		/* while laid out: its content box in its block formatting context's root's (the
					 * margins still pending above it out) */
	/* tables (CSS 2.1, 17) */
	int tablePart;			/* W_CSSTable*: what part of a table it is */
	struct W_CSSTable *table;	/* the wrapper's, the table box's, a cell's: the table */
	int tableIndex;			/* a row's index in its table's rows, a cell's in its cells */
	double shift;			/* a cell's content moved down by its vertical-align (17.5.4) */
	/* laid out at a height a flex or grid container gave it (a stretched item, a flexed main size): that height
	 * definite for its content (Flexbox 1, 9.8) */
	int sized;
	/* a replaced element (CSS 2.1, 10.3.2): the image it shows, its content box; NULL none */
	W_CSSImage *replaced;
	double density;			/* ... its image pixels a CSS px (a srcset candidate's, HTML 4.8.4.3); 0: 1 */
	/* a flex container (Flexbox 1): its in-flow children are flex items, laid out by cssflex.c */
	int flex;
	/* a grid container (Grid Layout 2): its in-flow children are grid items, laid out by cssgrid.c */
	int grid;
};

/* the parts of a table (CSS 2.1, 17.2; Display 3, 2.4) */
enum {
	W_CSSTableNone,
	W_CSSTableWrapper,		/* the table wrapper box: the table box and its captions (17.4) */
	W_CSSTableBox,
	W_CSSTableCaption,
	W_CSSTableRowGroup,
	W_CSSTableHeaderGroup,
	W_CSSTableFooterGroup,
	W_CSSTableRow,
	W_CSSTableCell,
	W_CSSTableColumnGroup,
	W_CSSTableColumn
};

/* a cell in the table's grid: its slots, what the table worked out of it */
typedef struct {
	W_CSSBox *box;
	int row, column, rowSpan, columnSpan;
	double border[4];		/* the collapsing border model: half of the widest border won on each side */
	double min, max;		/* its border box's widths: its content's minimum, and what it asks */
	int fixed;			/* its width is a length (max then at least it) */
	double percent;			/* its width is a percentage of the table's: that; 0 none */
	double height, baseline;	/* laid out: its border box's height, its baseline from its top */
	double content;			/* ... its content's height */
} W_CSSGridCell;

/* a run of a grid line where one border won (the collapsing border model, 17.6.2) */
typedef struct {
	int horizontal;			/* along a row line (between rows), else along a column line */
	int line, from, to;		/* the line, and the columns (rows) it runs along: from, up to to */
	double width;
	const W_CSSStyle *style;	/* the box whose border won, and its side */
	int side;
} W_CSSTableEdge;

typedef struct W_CSSTable {
	W_CSSBox *wrapper, *box;
	int collapse;			/* border-collapse: collapse */
	int fixedLayout;		/* table-layout: fixed, with a width */
	int rtl;			/* the columns from right to left */
	double spacing[2];		/* border-spacing: across, down; 0 when collapsing */
	W_CSSBox **rows;		/* every row, in the order they are laid out (the header group first, the footer last) */
	int rowCount;
	W_CSSGridCell *cells;		/* by row, then column */
	int cellCount;
	int columnCount;
	W_CSSBox *columnBoxes;		/* the column groups and columns, owned: an anonymous box holding them */
	W_CSSBox **columns, **columnGroups;	/* of each column: its column and column group, NULL none */
	double *columnMin, *columnMax, *columnPercent;	/* each column's widths (auto layout) */
	unsigned char *columnFixed;	/* ... a width of a length */
	double *columnX, *columnWidth;	/* laid out, in the table's content box (columnX the left edge) */
	double *rowY, *rowHeight;	/* ... in the table's content box */
	double *rowBaseline;		/* ... from each row's top */
	W_CSSTableEdge *edges;		/* the collapsed borders */
	int edgeCount;
	double *rowLineWidth;		/* the widest of them along each row line */
	double border[4];		/* the table box's borders when collapsing: half the outer ones (17.6.2) */
	int intrinsicKnown;
	double min, max;		/* the table box's border box widths: its minimum and the one it asks */
	double captionMin;		/* the widest of its captions' minimum widths */
	double edgesWidth;		/* the table box's left and right borders and paddings */
	double baseline;		/* its first row's, from the table box's content box top; -1 none */
} W_CSSTable;

enum { W_CSSFloatNone, W_CSSFloatLeft, W_CSSFloatRight };

/* the margin box of a float, in its block formatting context */
typedef struct {
	double left, top, right, bottom;
	int side;			/* W_CSSFloatLeft or W_CSSFloatRight */
	double reach;			/* the lowest bottom of this one and those before */
} W_CSSFloatArea;

/* the floats of a block formatting context, in the order they were placed: their tops never go up */
typedef struct {
	W_CSSFloatArea *areas;
	int count, capacity;
	double lowestTop;		/* no float goes above an earlier one (9.5.1, 5) */
} W_CSSFloatContext;

enum { W_CSSPositionStatic, W_CSSPositionRelative, W_CSSPositionAbsolute, W_CSSPositionFixed, W_CSSPositionSticky };

typedef struct W_CSSCounter W_CSSCounter;
typedef struct W_CSSGenerated W_CSSGenerated;
typedef struct W_CSSCounterName W_CSSCounterName;

struct SXLayout {
	W_CSSCascade *cascade;
	W_CSSLayoutOptions options;
	W_CSSFonts *fonts;		/* the platform's installed fonts, as styles ask for them */
	W_CSSBox *root;			/* the root element's box; NULL when display: none */
	W_CSSBox *canvas;		/* the box whose background paints the canvas (the root's or the body's), or NULL */
	W_CSSStyle **styles;		/* every style computed, freed with the layout (a style refers to its parent's) */
	W_CSSLayout *previous;		/* while laid out: the layout whose styles are taken over (options.previous) */
	int styleCount, styleCapacity;
	W_CSSInlineBox **inlineBoxes;	/* every inline box, freed with the layout */
	int inlineBoxCount, inlineBoxCapacity;
	int depth;			/* while the boxes are built: how deep the element is */
	W_CSSBox *containingBlock;	/* ... the box absolutely positioned ones take as theirs (NULL: the viewport) */
	W_CSSBox **positioned;		/* every absolutely positioned box, in tree order */
	int positionedCount, positionedCapacity;
	int boxCount;			/* boxes made so far */
	W_CSSFloatContext *floatContext;	/* while laid out: the block formatting context's floats */
	/* the styles of the elements and pseudo-elements that make boxes, their counters and generated texts
	 * (cssgenerated.c) */
	W_CSSGenerated *generated;
	int generatedCount, generatedCapacity;
	int *generatedSlots;
	size_t generatedSlotCount;
	W_CSSCounter *counters;		/* every counter made */
	int counterCount, counterCapacity;
	int *scope;			/* those in scope, the innermost of a name last (Lists 3, 4.4) */
	int scopeCount, scopeCapacity;
	W_CSSCounterName *counterNames;	/* ... the innermost of each name, by name */
	size_t counterNameSlots;
	int counterNameCount;
	unsigned long counterElement;	/* how many elements have applied their counters */
	/* the images used, each URL once (cssimage.c) */
	W_CSSImage **images;
	int imageCount, imageCapacity;
	W_CSSImage **imageSlots;	/* by URL: open addressing, a power of two */
	int imageSlotCount;
	char *base;			/* the document's base URL: options.base, its <base href> applied */
	const W_DomNode *replacedNode;	/* the element last asked what image it shows, and that image */
	W_CSSImage *replacedImage;
	double replacedDensity;		/* ... its density */
	double width, height;
};

/* ---- Images (cssimage.c) ---- */

/* the image a URL points to, loaded the first time it is asked for; NULL when there is none this layout draws */
W_CSSImage *W_CSSLayoutImage(W_CSSLayout *layout, const char *url);
/* the URL an img element shows (HTML, 4.8.4.3): a source of its picture, a candidate of its srcset (by sizes and
 * the resolution), or its src; a new string (SX_Free), NULL none. *density: its image pixels a CSS px */
char *W_CSSImageSource(const W_CSSLayout *layout, const W_DomNode *img, double *density);
/* an <svg> element of an HTML document (outermost) as an image, of its style (what it inherits); NULL when it is
 * not one */
W_CSSImage *W_CSSInlineSVG(W_CSSLayout *layout, const W_DomNode *svg, const W_CSSStyle *style);
/* its natural width, height (below 0: none) and ratio (width / height, 0: none) (Images 3, 5.1) */
void W_CSSImageNaturalSize(const W_CSSImage *image, double *width, double *height, double *ratio);
/* what the graphics context draws: its bytes, decoded by the device (the image's, freed with the layout) */
SXImage *W_CSSImageGraphic(W_CSSImage *image);
void W_CSSFreeImages(W_CSSLayout *layout);

/*
 * A gradient image (linear-gradient(), radial-gradient(), their repeating
 * forms) for a box of w by h px (cssgradient.c): 1 and the gradient, its
 * space to the box's in *toBox; 2 when it is one color, solid; 0 when it
 * is none drawn here
 */
int W_CSSGradient(const W_CSSLayout *layout, const W_CSSStyle *style, const W_CSSValue *image, double w, double h,
		  SXGradient *gradient, SXMatrix *toBox, double solid[4]);

/* whether a box is transformed: transform, translate, rotate or scale other than none (csstransform.c) */
int W_CSSTransformed(const W_CSSStyle *style);
/*
 * The matrix of a box's transform (CSS Transforms 1 and 2), its border box
 * at x, y of w by h px, the reference box: what maps its coordinates to its
 * parent's; 0 when it has none (or its list cannot be read: none)
 */
int W_CSSTransformMatrix(const W_CSSStyle *style, double x, double y, double w, double h, SXMatrix *m);

/* whether a box is filtered: filter other than none (cssfilter.c) */
int W_CSSFiltered(const W_CSSStyle *style);
/* the steps of its filter (Filter Effects 1), at most max: how many; 0 when it has none or one not drawn here */
int W_CSSFilterSteps(const W_CSSLayout *layout, const W_CSSStyle *style, SXFilter *steps, int max);

/* whether a box is clipped by clip-path: other than none (cssshape.c) */
int W_CSSClipped(const W_CSSStyle *style);
/* the path clip-path clips a box to (CSS Masking 1, 5), on the canvas, and its fill rule; 0 none drawn here */
int W_CSSClipPath(const W_CSSBox *box, SXPath *path, SXFillRule *rule);

/* the inline formatting context of a container: its lines laid out at its content width, the first at top (cssinline.c) */
void W_CSSLayoutInline(W_CSSLayout *layout, W_CSSBox *container, double top);
void W_CSSFreeInline(W_CSSInline *inlines);
/* ---- Counters and generated content (cssgenerated.c) ---- */

/* the style kept for an element or pseudo-element, NULL none; keeping one */
W_CSSStyle *W_CSSKeptStyle(const W_CSSLayout *layout, const W_DomNode *node, W_CSSPseudoElement pseudo);
void W_CSSKeepStyle(W_CSSLayout *layout, const W_DomNode *node, W_CSSPseudoElement pseudo, W_CSSStyle *style);
/* the style kept for an element or pseudo-element when it was computed against parent: taken out of the layout's
 * entries (the caller holds it), NULL when there is none */
W_CSSStyle *W_CSSTakeKeptStyle(W_CSSLayout *layout, const W_DomNode *node, W_CSSPseudoElement pseudo,
			       const W_CSSStyle *parent);
/* the styles still kept freed, the last kept first */
void W_CSSFreeKeptStyles(W_CSSLayout *layout);
/* an element's or pseudo-element's counter-reset, counter-increment and counter-set, depth how deep it is;
 * listItem: it is a list item, which increments list-item */
void W_CSSApplyCounters(W_CSSLayout *layout, const W_CSSStyle *style, int depth, int listItem);
/* the end of the children of an element depth deep: the counters they made leave the scope */
void W_CSSEndCounterScopes(W_CSSLayout *layout, int depth);
/* whether a content value makes content (not normal or none) */
int W_CSSHasContent(const W_CSSStyle *style);
/* the text of a pseudo-element's content, or of a list item's marker, recorded as it is now */
void W_CSSRecordContent(W_CSSLayout *layout, const W_DomNode *node, W_CSSPseudoElement pseudo, const W_CSSStyle *style,
			int depth);
void W_CSSRecordMarker(W_CSSLayout *layout, const W_DomNode *node, const W_CSSStyle *marker, int depth);
/* every counter's value known: the texts written */
void W_CSSResolveGenerated(W_CSSLayout *layout);
/* the text recorded for a pseudo-element of an element; NULL none */
const char *W_CSSGeneratedText(const W_CSSLayout *layout, const W_DomNode *node, W_CSSPseudoElement pseudo);
void W_CSSFreeGenerated(W_CSSLayout *layout);

/* an atomic inline laid out at the width it would take (csslayout.c), available the room it has */
void W_CSSLayoutAtomic(W_CSSLayout *layout, W_CSSBox *box, double available, double containingWidth);
/* the widths an atomic inline's content takes: unbreakable (min) and on one line (max) */
void W_CSSIntrinsicWidths(W_CSSLayout *layout, W_CSSBox *box, double *min, double *max);
/* ... its content's alone, a width of its own left out (the automatic minimum of a flex item) */
void W_CSSContentIntrinsicWidths(W_CSSLayout *layout, W_CSSBox *box, double *min, double *max);
void W_CSSInlineIntrinsicWidths(W_CSSLayout *layout, W_CSSBox *container, double *min, double *max);
/* where in a laid out inline formatting context the character at index is: x and the top of its line (blockLevel:
 * the bottom, where a block after the line would be), in the container's content box */
void W_CSSInlinePoint(const W_CSSInline *inlines, int index, int blockLevel, double *x, double *y);
/* the room the floats leave at y (for height, 0: at that line) between left and right in the block formatting
 * context: 1 when a float takes some of it */
int W_CSSFloatBand(const W_CSSLayout *layout, double y, double height, double left, double right, double *bandLeft,
		   double *bandRight);
/* the lowest bottom of the floats beside y, below it; -1 when none is */
double W_CSSFloatNextBottom(const W_CSSLayout *layout, double y);
/* a float laid out (shrink-to-fit in its containing block, cbWidth wide at originX) and placed no higher than y; its
 * x and y then in the content box at originX, originY. used: the width the line at y already has, the float there
 * only if it fits beside it (0 when it is not in a line, or at the line's start); 0 when it was not placed */
int W_CSSPlaceFloat(W_CSSLayout *layout, W_CSSBox *box, double originX, double originY, double cbWidth, double y,
		    double used);

/* the margins, borders and paddings of a box, percentages of containingWidth (csslayout.c) */
void W_CSSBoxEdges(W_CSSBox *box, double containingWidth);
/* a block formatting context's content laid out at its width: the height it takes */
double W_CSSLayoutContentHeight(W_CSSLayout *layout, W_CSSBox *box, double cbHeight);
/* the baseline of the first line box in a box, from its content box top; 0 when it has none */
int W_CSSFirstBaseline(const W_CSSBox *box, double *baseline);
/* the vertical-align of a table cell: 0 baseline, 1 top, 2 middle, 3 bottom */
int W_CSSCellAlignment(const W_CSSStyle *style);

/* ---- Tables (csstable.c) ---- */

/* the grid of a table box built (its rows, cells and columns in place): slots, columns, collapsed borders */
void W_CSSFormTable(W_CSSLayout *layout, W_CSSBox *tableBox, W_CSSBox *columns);
void W_CSSFreeTable(W_CSSTable *table);
/* the widths of the table box's border box: its minimum and the one it asks (captions in), from its content */
void W_CSSTableIntrinsicWidths(W_CSSLayout *layout, W_CSSTable *table, double *min, double *max);
/* the width of the table box's border box in a containing block cbWidth wide with available left for it */
double W_CSSTableWidth(W_CSSLayout *layout, W_CSSTable *table, double cbWidth, double available);
/* the table box laid out at a border box width: columns, cells, rows, its height */
void W_CSSLayoutTable(W_CSSLayout *layout, W_CSSBox *tableBox, double width, double cbHeight);

/* ---- Reading computed values (csslayout.c) ---- */

/* the properties the layout reads, by index */
typedef enum {
	W_CSSP_Display, W_CSSP_MarginTop, W_CSSP_MarginRight, W_CSSP_MarginBottom, W_CSSP_MarginLeft,
	W_CSSP_PaddingTop, W_CSSP_PaddingRight, W_CSSP_PaddingBottom, W_CSSP_PaddingLeft,
	W_CSSP_BorderTopWidth, W_CSSP_BorderRightWidth, W_CSSP_BorderBottomWidth, W_CSSP_BorderLeftWidth,
	W_CSSP_BorderTopStyle, W_CSSP_BorderRightStyle, W_CSSP_BorderBottomStyle, W_CSSP_BorderLeftStyle,
	W_CSSP_BorderTopColor, W_CSSP_BorderRightColor, W_CSSP_BorderBottomColor, W_CSSP_BorderLeftColor,
	W_CSSP_Width, W_CSSP_Height, W_CSSP_MinWidth, W_CSSP_MaxWidth, W_CSSP_MinHeight, W_CSSP_MaxHeight,
	W_CSSP_BoxSizing, W_CSSP_Color, W_CSSP_BackgroundColor, W_CSSP_BackgroundClip, W_CSSP_FontSize,
	W_CSSP_LineHeight, W_CSSP_AlignmentBaseline, W_CSSP_BaselineShift, W_CSSP_WhiteSpaceCollapse,
	W_CSSP_TextWrapMode, W_CSSP_TextAlignAll, W_CSSP_TextAlignLast, W_CSSP_TextIndent, W_CSSP_LetterSpacing,
	W_CSSP_WordSpacing, W_CSSP_TabSize, W_CSSP_TextTransform, W_CSSP_WordBreak, W_CSSP_LineBreak,
	W_CSSP_OverflowWrap, W_CSSP_Direction, W_CSSP_Visibility, W_CSSP_Opacity, W_CSSP_OverflowX,
	W_CSSP_OverflowY, W_CSSP_TextDecorationLine, W_CSSP_TextDecorationColor, W_CSSP_TextDecorationStyle,
	W_CSSP_TextDecorationThickness, W_CSSP_TextUnderlineOffset, W_CSSP_Content, W_CSSP_Float,
	W_CSSP_Position, W_CSSP_FontFamily, W_CSSP_FontWeight, W_CSSP_FontStyle, W_CSSP_CounterReset,
	W_CSSP_CounterIncrement, W_CSSP_CounterSet, W_CSSP_ListStyleType, W_CSSP_ListStylePosition,
	W_CSSP_Top, W_CSSP_Right, W_CSSP_Bottom, W_CSSP_Left, W_CSSP_ZIndex, W_CSSP_Clear,
	W_CSSP_BorderCollapse, W_CSSP_BorderSpacing, W_CSSP_TableLayout, W_CSSP_CaptionSide, W_CSSP_EmptyCells,
	W_CSSP_ObjectFit, W_CSSP_ObjectPosition, W_CSSP_AspectRatio, W_CSSP_BackgroundImage,
	W_CSSP_BackgroundPositionX, W_CSSP_BackgroundPositionY, W_CSSP_BackgroundSize, W_CSSP_BackgroundRepeat,
	W_CSSP_BackgroundOrigin, W_CSSP_BackgroundAttachment,
	W_CSSP_BreakBefore, W_CSSP_BreakAfter, W_CSSP_BreakInside, W_CSSP_Orphans, W_CSSP_Widows, W_CSSP_Page,
	W_CSSP_ColorScheme,
	W_CSSP_FlexDirection, W_CSSP_FlexWrap, W_CSSP_FlexGrow, W_CSSP_FlexShrink, W_CSSP_FlexBasis,
	W_CSSP_JustifyContent, W_CSSP_AlignItems, W_CSSP_AlignSelf, W_CSSP_AlignContent, W_CSSP_RowGap,
	W_CSSP_ColumnGap, W_CSSP_Order, W_CSSP_GridTemplateColumns, W_CSSP_GridTemplateRows, W_CSSP_GridTemplateAreas,
	W_CSSP_GridAutoColumns, W_CSSP_GridAutoRows, W_CSSP_GridAutoFlow, W_CSSP_GridRowStart, W_CSSP_GridRowEnd,
	W_CSSP_GridColumnStart, W_CSSP_GridColumnEnd, W_CSSP_JustifyItems, W_CSSP_JustifySelf,
	W_CSSP_Transform, W_CSSP_TransformOrigin, W_CSSP_Translate, W_CSSP_Rotate, W_CSSP_Scale,
	W_CSSP_OutlineStyle, W_CSSP_OutlineWidth, W_CSSP_OutlineColor, W_CSSP_OutlineOffset,
	W_CSSP_BorderTopLeftRadius, W_CSSP_BorderTopRightRadius, W_CSSP_BorderBottomRightRadius,
	W_CSSP_BorderBottomLeftRadius,
	W_CSSP_Filter, W_CSSP_ClipPath, W_CSSP_BoxShadowColor, W_CSSP_BoxShadowOffset, W_CSSP_BoxShadowBlur,
	W_CSSP_BoxShadowSpread, W_CSSP_BoxShadowPosition,
	W_CSSP_Count
} W_CSSLayoutProperty;

const W_CSSValueList *W_CSSLayoutValue(const W_CSSStyle *style, W_CSSLayoutProperty property);
/* the one ident a value is; NULL when it is not one */
const char *W_CSSLayoutIdent(const W_CSSStyle *style, W_CSSLayoutProperty property);
/* a <length-percentage> in px, percentages of basis; 0 and *isAuto when it is "auto" (or another keyword) */
double W_CSSLayoutLength(const W_CSSStyle *style, W_CSSLayoutProperty property, double basis, int *isAuto);
/* a value in px: a computed length, a percentage of basis, calc() of both; 0 when it is none of these */
int W_CSSLayoutValueInPx(const W_CSSValue *value, double basis, double *px);
/* the font size in px */
double W_CSSLayoutFontSize(const W_CSSStyle *style);
/* a color property in sRGB (rgba from 0 to 1); 0 when it cannot be drawn */
int W_CSSLayoutColor(const W_CSSLayout *layout, const W_CSSStyle *style, W_CSSLayoutProperty property,
		     double rgba[4]);
/* a color value of the style's (a gradient's stop) in sRGB; 0 when it cannot be drawn */
int W_CSSLayoutValueColor(const W_CSSLayout *layout, const W_CSSStyle *style, const W_CSSValueList *values,
			  double rgba[4]);

/* ---- Sizes, for the flex layout (csslayout.c) ---- */

/* a width or height property (or min-, max-) of a box as a content size, box-sizing taken out; *isAuto when it is auto
 * (or a keyword), *hasValue when it is a size (both may be NULL) */
double W_CSSBoxSize(const W_CSSBox *box, W_CSSLayoutProperty property, double basis, int horizontal, int *isAuto,
		    int *hasValue);
/* whether a size property is a percentage (or holds one): of a basis that is not known, it is auto */
int W_CSSSizeDependsOnBasis(const W_CSSBox *box, W_CSSLayoutProperty property);
/* a box laid out at a content width, and a content height (below 0: its own, from its content), its edges known; its
 * children's percentages of cbHeight (below 0: not known). The height its content takes */
double W_CSSLayoutSizedBox(W_CSSLayout *layout, W_CSSBox *box, double width, double height, double cbHeight);
/* the height a box's own height property gives its children as a basis for percentages; -1 when it is auto */
double W_CSSDefiniteHeight(const W_CSSBox *box, double cbHeight);

/* ---- Flex layout (cssflex.c; Flexbox 1) ---- */

/* a flex container's items laid out in its content box, its width known, its height ownHeight when that is not
 * below 0 (its height property's): the height its content takes */
double W_CSSLayoutFlex(W_CSSLayout *layout, W_CSSBox *box, double ownHeight);
/* the widths a flex container's content takes: its min-content and its max-content (no edges of its own) */
void W_CSSFlexIntrinsicWidths(W_CSSLayout *layout, W_CSSBox *box, double *min, double *max);

/* ---- Box alignment (cssalign.c; Box Alignment 3) ---- */

/* the alignments of justify-content, align-content, justify-items, align-items, justify-self, align-self */
typedef enum {
	W_CSSAlignStart,		/* flex-start, start, self-start, normal where it is not stretch, left, the fallbacks */
	W_CSSAlignEnd,
	W_CSSAlignCenter,
	W_CSSAlignSpaceBetween,
	W_CSSAlignSpaceAround,
	W_CSSAlignSpaceEvenly,
	W_CSSAlignStretch,
	W_CSSAlignBaseline
} W_CSSAlign;

/* an alignment value along an axis: start and end the writing mode's (the axis' ends swapped when axisReversed),
 * left and right physical (swapped when physicalReversed); normal stretch when normalStretch, else start */
W_CSSAlign W_CSSAlignmentOf(const W_CSSValueList *list, int axisReversed, int physicalReversed, int normalStretch);
/* the room an alignment of count things leaves before the first and between each two, of free (negative: the
 * fallbacks of 4.3) */
void W_CSSDistribute(W_CSSAlign align, double free, int count, double *before, double *between);

/* ---- Grid layout (cssgrid.c; Grid Layout 2) ---- */

/* a grid container's items placed and laid out in its content box, its width known, its height ownHeight when not
 * below 0: the height its content takes */
double W_CSSLayoutGrid(W_CSSLayout *layout, W_CSSBox *box, double ownHeight);
/* the widths a grid container's content takes: its min-content and its max-content (no edges of its own) */
void W_CSSGridIntrinsicWidths(W_CSSLayout *layout, W_CSSBox *box, double *min, double *max);

#endif
