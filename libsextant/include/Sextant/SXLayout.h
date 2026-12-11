/*
 * SXLayout.h -- Sextant's layout: a styled document as boxes, painted or cut into pages
 *
 * The boxes of CSS Display 3 made from a document's elements and their
 * styles (SXStyle.h), laid out in a viewport by the visual formatting
 * model of CSS 2.1 with what later levels add (Box Sizing 3, Inline 3,
 * Text 3, Lists 3, tables, floats, positioning, replaced elements), and
 * painted through a device (SXGraphics.h) in the order of CSS 2.1,
 * appendix E. For print, the layout is cut into pages by Paged Media 3
 * and Fragmentation 3, each painted on its own.
 *
 * Lengths are CSS pixels, y down, from the top left of the initial
 * containing block (of the page area, for a page).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXLAYOUT_H
#define SEXTANT_SXLAYOUT_H

#include <Sextant/SXDOM.h>
#include <Sextant/SXGraphics.h>
#include <Sextant/SXPlatform.h>
#include <Sextant/SXStyle.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

typedef struct SXLayout SXLayout;

typedef struct {
	double viewportWidth, viewportHeight;	/* the initial containing block, in px */
	const char *base;		/* the document's URL: what its images' URLs resolve against; NULL none */
	/*
	 * Where the engine runs: the installed fonts, the bytes of images and
	 * their natural sizes, the system colors. NULL: no font (no character
	 * is drawn, none takes room), no image, no system color
	 */
	const SXPlatform *platform;
	/*
	 * A layout made before of the same cascade and document, NULL none:
	 * the new one takes over its computed styles instead of computing
	 * them again, and frees it (the call owns it). Give one only when
	 * nothing a style is computed from has changed since: the cascade
	 * (its sheets, its medium), the document, the fonts the platform
	 * has (a picture that came, a scroll, are not such a change)
	 */
	SXLayout *previous;
} SXLayoutOptions;

/*
 * The document laid out with the cascade's styles (add the document's
 * style sheets to it first; its medium what the viewport is). The
 * layout refers to the cascade and to the document: both outlive it, and
 * neither changes while it lives.
 */
SXLayout *SXLayoutDocument(SXCascade *cascade, const SXNode *document, const SXLayoutOptions *options);
void SXFreeLayout(SXLayout *layout);

/* how far the content reaches: the root's margin box, the viewport at least */
void SXLayoutSize(const SXLayout *layout, double *width, double *height);
/* the layout painted through device; cssToPage takes CSS px to the device's page. Its links (each a with an href,
 * its address resolved) are given to the device too (SXAddLink: a link device, SXText.h, keeps them) */
void SXPaintLayout(const SXLayout *layout, SXDevice *device, SXMatrix cssToPage);
/*
 * ... as the viewport shows it scrolled to scrollX, scrollY px of the
 * canvas: a fixed box (laid out in the viewport) moved with it, a sticky
 * one stuck to its edges where its insets say, inside its containing
 * block (Positioned Layout 3). SXPaintLayout paints it unscrolled.
 */
void SXPaintLayoutScrolled(const SXLayout *layout, SXDevice *device, SXMatrix cssToPage, double scrollX, double scrollY);

/* ---- What the boxes are ---- */

typedef struct {
	double x, y, width, height;
} SXRect;

/* the sides of a box, the indexes of its margins */
enum { SXTop, SXRight, SXBottom, SXLeft };

/* the border box of the first box an element makes; 0 when it makes none (display: none, not in the document) */
int SXLayoutBorderBox(const SXLayout *layout, const SXNode *element, SXRect *box);
/* the line boxes of the block container an element makes: how many (0 when it makes none), and the rect of one (0
 * when there is no such line) */
int SXLayoutLineCount(const SXLayout *layout, const SXNode *element);
int SXLayoutLine(const SXLayout *layout, const SXNode *element, int line, SXRect *rect);
/* the characters on one of them, white space processed (an inline-block as U+FFFC): a new string in UTF-8; NULL
 * when there is no such line */
char *SXLayoutLineText(const SXLayout *layout, const SXNode *element, int line);
/* the text of a list item's outside marker ("1.", "•"), its border box in *box: a new string; NULL when it has none */
char *SXLayoutMarker(const SXLayout *layout, const SXNode *element, SXRect *box);
/*
 * A color property of an element as it is drawn ("color",
 * "background-color", "border-top-color"...): in sRGB, each 0 to 1, its
 * system colors the platform's and light-dark() by the color scheme it
 * uses. 0 when the element makes no box or the color cannot be drawn.
 */
int SXLayoutColor(const SXLayout *layout, const SXNode *element, const char *property, double rgba[4]);

/* ---- Pages ---- */

/* a page's pseudo-classes (Paged Media 3, 4.2) */
enum {
	SXPageFirst = 1,
	SXPageLeft = 2,
	SXPageRight = 4,
	SXPageBlank = 8		/* a left or right break left it empty */
};

/* a page: the slice of the layout it shows */
typedef struct {
	double top, bottom;		/* from top (the top border edge of its first content) down to bottom */
	unsigned pseudos;		/* SXPageFirst... */
	const char *name;		/* its page type (the page property; the layout's string), NULL none */
} SXPage;

/*
 * The layout cut into pages of height px (the page area's): their count,
 * the pages in *pages (free()). For this, lay the document out with the
 * medium "print" and the page area as the viewport.
 */
int SXPaginate(const SXLayout *layout, double height, SXPage **pages);
/* one page painted: cssToPage takes CSS px of the page area (its top left 0, 0) to the device's page */
void SXPaintPage(const SXLayout *layout, const SXPage *page, SXDevice *device, SXMatrix cssToPage);

/* the page box (Paged Media 3, 7, 8), in px */
typedef struct {
	double width, height;		/* the page */
	double margin[4];		/* its margins (SXTop...): the page area inside them */
} SXPageBox;

/* the page box @page gives a page of a type (NULL: none) and pseudo-classes, a document whose root element has the
 * style root (NULL: no root style); the size the caller's when size is auto */
void SXPageGeometry(SXCascade *cascade, const SXStyle *root, const char *name, unsigned pseudos,
		    double defaultWidth, double defaultHeight, SXPageBox *box);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
