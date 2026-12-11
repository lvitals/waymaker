/*
 * sxlayout.c -- the layout of Sextant's API (SXLayout.h) on the boxes, pages and painting of the core
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXLayout.h>

#include "cssgrammarP.h"
#include "csslayoutP.h"

SXLayout *SXLayoutDocument(SXCascade *cascade, const SXNode *document, const SXLayoutOptions *options)
{
	return W_CSSLayoutDocument(cascade, document, options);
}

void SXFreeLayout(SXLayout *layout)
{
	W_FreeCSSLayout(layout);
}

void SXLayoutSize(const SXLayout *layout, double *width, double *height)
{
	W_CSSLayoutSize(layout, width, height);
}

void SXPaintLayout(const SXLayout *layout, SXDevice *device, SXMatrix cssToPage)
{
	W_CSSPaintLayout(layout, device, cssToPage);
}

int SXLayoutBorderBox(const SXLayout *layout, const SXNode *element, SXRect *box)
{
	return W_CSSLayoutBorderBox(layout, element, box);
}

int SXLayoutLineCount(const SXLayout *layout, const SXNode *element)
{
	return W_CSSLayoutLineCount(layout, element);
}

int SXLayoutLine(const SXLayout *layout, const SXNode *element, int line, SXRect *rect)
{
	return W_CSSLayoutLine(layout, element, line, rect);
}

char *SXLayoutLineText(const SXLayout *layout, const SXNode *element, int line)
{
	return W_CSSLayoutLineText(layout, element, line);
}

char *SXLayoutMarker(const SXLayout *layout, const SXNode *element, SXRect *box)
{
	return W_CSSLayoutMarker(layout, element, box);
}

int SXLayoutColor(const SXLayout *layout, const SXNode *element, const char *property, double rgba[4])
{
	const W_CSSStyle *style = W_CSSLayoutElementStyle(layout, element);
	int index = W_CSSPropertyIndex(property);

	/* a longhand: a shorthand has no one color */
	if (style == NULL || index < 0 || W_CSSIsShorthand(index))
		return 0;
	return W_CSSLayoutValueColor(layout, style, W_CSSStyleValue(style, index), rgba);
}

int SXPaginate(const SXLayout *layout, double height, SXPage **pages)
{
	return W_CSSPaginate(layout, height, pages);
}

void SXPaintPage(const SXLayout *layout, const SXPage *page, SXDevice *device, SXMatrix cssToPage)
{
	W_CSSPaintPage(layout, page, device, cssToPage);
}

void SXPageGeometry(SXCascade *cascade, const SXStyle *root, const char *name, unsigned pseudos,
		    double defaultWidth, double defaultHeight, SXPageBox *box)
{
	W_CSSPageGeometry(cascade, root, name, pseudos, defaultWidth, defaultHeight, box);
}

void SXPaintLayoutScrolled(const SXLayout *layout, SXDevice *device, SXMatrix cssToPage, double scrollX, double scrollY)
{
	W_CSSPaintLayoutScrolled(layout, device, cssToPage, scrollX, scrollY);
}
