/*
 * docfont.h -- font files, as the fonts of Sextant's graphics context (docfont.c)
 *
 * A DocFont is a font file libwings reads (WINGs/WFontFile.h: TrueType,
 * OpenType, bare CFF, Type 1) that Sextant's graphics context can draw
 * with: its SXFont (Sextant/SXGraphics.h) answers from the file, and the
 * outlines of its glyphs are made the first time each is asked for. The
 * installed fonts this program's platform gives are these
 * (platform.c). The engines never see this header: only SXFont.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_DOCFONT_H
#define WMBROWSER_DOCFONT_H

#include <WINGs/WFontFile.h>

#include <Sextant/SXGraphics.h>

typedef struct DocFont DocFont;

/* a font from bytes a document embeds (W_OpenFontData); NULL when they are no font this reads */
DocFont *DocOpenFont(const unsigned char *data, size_t size, int faceIndex);
/* an installed font, standing in for one a document names without embedding */
DocFont *DocOpenFontFile(const char *path, int faceIndex);
/* a font file opened by someone else (an installed font the font database keeps): not closed with the font */
DocFont *DocUseFontFile(W_FontFile *file);
void DocCloseFont(DocFont *font);
/* what the graphics context draws with: valid while the font is open */
SXFont *DocFontHandle(DocFont *font);
/* the font a handle DocFontHandle gave is of; NULL when it is not one of these */
DocFont *DocFontOfHandle(SXFont *handle);
/* its file, for what maps a document's codes to glyphs (cmaps, names, CIDs) */
W_FontFile *DocFontFile(DocFont *font);
/* how far the font reaches above the baseline and below it (negative), in ems */
void DocFontMetrics(DocFont *font, double *ascent, double *descent);
/*
 * The outline of a glyph in ems (one unit an em, y up, the pen at the
 * origin on the baseline) and its advance in ems; NULL when the font has
 * no such glyph. Valid while the font is open.
 */
const SXPath *DocFontGlyph(DocFont *font, unsigned glyph, double *advance);

#endif
