/*
 * SXText.h -- what a page says and where it leads: the text and link devices
 *
 * Two devices of the graphics context (SXGraphics.h) that draw nothing:
 * the text device keeps the glyphs drawn through it and makes of them
 * the text of the page, in reading order, with the box of each
 * character (search, selection, copy); the link device keeps the links.
 * Whatever draws through a device gives them: a page of the web engine
 * (SXPaintLayout, SXPaintPage), a page of the document engine.
 *
 * Geometry: page points from the top left corner, y down, as the
 * graphics context's.
 *
 * Reading order is built from the glyphs in the order the page draws
 * them, which is the order of the text in nearly every document:
 * characters on one baseline make a line, a space put where a gap
 * between them is as wide as one; lines close together make a block.
 * Each line ends with "\n", each block but the last with one more.
 * Characters are counted from 0 in code points, not bytes; the ones the
 * page does not draw (the spaces and line ends put in) have a box of no
 * width where they stand.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXTEXT_H
#define SEXTANT_SXTEXT_H

#include <stddef.h>

#include <Sextant/SXGraphics.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* a box of a page: its corners, page points, y down */
typedef struct {
	double x0, y0, x1, y1;
} SXBox;

/* ------------------------------------------------------------------ */
/* Text                                                               */
/* ------------------------------------------------------------------ */

typedef struct SXText SXText;

/* a device that keeps the text of the glyphs drawn through it; NULL out of memory */
SXDevice *SXNewTextDevice(void);
/* the text it kept, the device freed; NULL when memory ran out */
SXText *SXFinishTextDevice(SXDevice *device);
void SXFreeText(SXText *text);

/* the text, UTF-8, valid until the text is freed */
const char *SXTextString(const SXText *text);
int SXTextLength(const SXText *text);	/* characters */
/* the box of character index; all 0 out of range */
SXBox SXTextCharBox(const SXText *text, int index);
/* where character index begins in the string, in bytes; the string's length for index == length */
size_t SXTextCharOffset(const SXText *text, int index);
/* characters first to first + count - 1 as a new string (malloc'ed); NULL when out of range or out of memory */
char *SXCopyText(const SXText *text, int first, int count);

enum {
	SXFindIgnoreCase = 1 << 0,
	SXFindBackwards = 1 << 1,	/* the last match that begins before from */
	SXFindWholeWords = 1 << 2	/* a match neither begins nor ends inside a word */
};

/*
 * The first character of the next match of needle (UTF-8) at or after
 * character from, or of the last one before it with SXFindBackwards;
 * *length its characters. -1 when there is none. The line ends of the
 * text match any white space of the needle, so a phrase broken across
 * lines is found.
 */
int SXFindText(const SXText *text, const char *needle, int from, unsigned options, int *length);

/* the character at the point, or the nearest on its line, or the nearest of all; -1 for no text */
int SXTextCharAt(const SXText *text, double x, double y);
/* the selection a drag from (x0, y0) to (x1, y1) makes, in reading order: *first and *count characters (0 when
 * there is no text) */
void SXTextSelect(const SXText *text, double x0, double y0, double x1, double y1, int *first, int *count);
/*
 * The boxes that cover characters first to first + count - 1, one for
 * the part on each line, into boxes (at most max); how many there are in
 * all. To highlight a match or a selection.
 */
int SXTextRangeBoxes(const SXText *text, int first, int count, SXBox *boxes, int max);

/* ------------------------------------------------------------------ */
/* Links                                                              */
/* ------------------------------------------------------------------ */

typedef struct SXLinks SXLinks;

/* a device that keeps the links given to it (SXAddLink), their strings copied; NULL out of memory */
SXDevice *SXNewLinkDevice(void);
/* the links it kept, in the order given, the device freed; NULL when memory ran out */
SXLinks *SXFinishLinkDevice(SXDevice *device);
void SXFreeLinks(SXLinks *links);

int SXLinkCount(const SXLinks *links);
/* link index, valid until the links are freed; NULL out of range */
const SXLink *SXLinkAt(const SXLinks *links, int index);
/* the link under the point, the last given when they overlap; NULL for none */
const SXLink *SXLinkAtPoint(const SXLinks *links, double x, double y);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
