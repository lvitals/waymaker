/*
 * docfontP.h -- fonts read from font files, as the graphics context's fonts
 *
 * A W_DocFont is a font file of libwings (WFontFile.h: TrueType,
 * OpenType, bare CFF, Type 1) that the graphics context can draw with:
 * its SXFont (SXGraphics.h) answers from the file, and the outlines of
 * its glyphs are made the first time each is asked for. The installed
 * fonts the web engine's platform gives are these (webportwings.c), and
 * so are the fonts a document embeds. The web engine's core never
 * includes this header: it only sees SXFont.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_DOCFONTP_H
#define WINGS_DOCFONTP_H

#include <WINGs/WFontFile.h>

#include <Sextant/SXGraphics.h>

typedef struct W_DocFont W_DocFont;

/* a font from bytes a document embeds (W_OpenFontData); NULL when they are no font this reads */
W_DocFont *W_DocOpenFont(const unsigned char *data, size_t size, int faceIndex);
/* an installed font, standing in for one a document names without embedding */
W_DocFont *W_DocOpenFontFile(const char *path, int faceIndex);
/* a font file opened by someone else (an installed font the font database keeps): not closed with the font */
W_DocFont *W_DocUseFontFile(W_FontFile *file);
void W_DocCloseFont(W_DocFont *font);
/* what the graphics context draws with: valid while the font is open */
SXFont *W_DocFontHandle(W_DocFont *font);
/* its file, for what maps a document's codes to glyphs (cmaps, names, CIDs) */
W_FontFile *W_DocFontFile(W_DocFont *font);
/* how far the font reaches above the baseline and below it (negative), in ems */
void W_DocFontMetrics(W_DocFont *font, double *ascent, double *descent);
/*
 * The outline of a glyph in ems (one unit an em, y up, the pen at the
 * origin on the baseline) and its advance in ems; NULL when the font has
 * no such glyph. Valid while the font is open.
 */
const SXPath *W_DocFontGlyph(W_DocFont *font, unsigned glyph, double *advance);

#endif
