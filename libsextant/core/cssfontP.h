/*
 * cssfontP.h -- the fonts of styles, from the platform (private; cssfont.c)
 *
 * The installed fonts matched as CSS Fonts 4 matches them: font-family
 * (the generic families the platform's own), font-weight, font-style.
 * What is installed is the platform's (SXPlatform.h): the cascade asks
 * these for the metrics behind ex, cap, ch, ic and line-height: normal,
 * the layout for the font each character is set in.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef WINGS_CSSFONTP_H
#define WINGS_CSSFONTP_H

#include "csscascadeP.h"
#include <Sextant/SXGraphics.h>
#include <Sextant/SXPlatform.h>

typedef struct W_CSSFonts W_CSSFonts;

/* NULL platform: nothing installed; NULL cascade: no @font-face (the faces read when first asked for) */
W_CSSFonts *W_NewCSSFonts(const SXPlatform *platform, W_CSSCascade *cascade);
void W_FreeCSSFonts(W_CSSFonts *fonts);
/* the font that sets a character in a style, the glyph in *glyph; NULL when no font has it. The platform's */
SXFont *W_CSSFontFor(W_CSSFonts *fonts, const W_CSSStyle *style, unsigned cp, unsigned *glyph);
/* the first available font's ex, cap, ch, ic and normal line height, in em: 0 when there is none, a metric
 * the font does not give 0 */
int W_CSSFontMetrics(W_CSSFonts *fonts, const W_CSSStyle *style, double metrics[5]);

#endif
