/*
 * webplatformP.h -- what the web engine asks of the system it runs on
 *
 * The core of the web engine (Sextant: encodings, URLs, HTML, XML, the
 * DOM, CSS, layout, painting) keeps its own base (webbaseP.h) and never
 * builds on what depends on where it runs: the fonts installed, the
 * files and the network, the colors of the desktop's theme, the Unicode
 * data it does not carry (bidi classes). (Font files, paths and pictures
 * still come from the public headers of libwings, until they too go
 * through here.) It asks those of a platform, a table of operations a
 * port fills in, as WebKit's ports fill in its platform layer:
 *
 *   W_WingsWebPlatform()   the port on libwings (webportwings.c): the font
 *                          database, local files, the desktop's colors,
 *                          the bidi classes of WBidi.h
 *   a test's own table     fonts and files of its own, nothing of the
 *                          machine the tests run on
 *
 * Every operation may be NULL: the engine then goes without (no installed
 * font, no resource but data: URLs, no system color).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WEBPLATFORMP_H
#define WINGS_WEBPLATFORMP_H

#include <stddef.h>

#include <WINGs/WFontFile.h>

#include "csscolorP.h"

/*
 * The Bidi_Class of a character (UAX #9, Table 4), as the platform knows
 * it from the Unicode Character Database
 */
typedef enum {
	W_WebBidiL, W_WebBidiR, W_WebBidiAL,				/* strong */
	W_WebBidiEN, W_WebBidiES, W_WebBidiET, W_WebBidiAN, W_WebBidiCS, W_WebBidiNSM, W_WebBidiBN,	/* weak */
	W_WebBidiB, W_WebBidiS, W_WebBidiWS, W_WebBidiON,		/* neutral */
	W_WebBidiLRE, W_WebBidiLRO, W_WebBidiRLE, W_WebBidiRLO, W_WebBidiPDF,	/* explicit */
	W_WebBidiLRI, W_WebBidiRLI, W_WebBidiFSI, W_WebBidiPDI
} W_WebBidiClass;

typedef struct W_WebPlatform {
	/*
	 * The installed face of family (any case) nearest to style (the
	 * W_FONT_* flags of WFontFile.h), NULL when the family is not
	 * installed; *mono whether it is fixed pitch. The face is the
	 * platform's: it outlives every layout and is never closed by the
	 * engine.
	 */
	W_FontFile *(*findFont)(void *data, const char *family, int style, int *mono);
	/* an installed face with a glyph for codepoint (a fixed pitch one first when mono), the glyph in *glyph; NULL
	 * when none has it. The platform's, as findFont's */
	W_FontFile *(*fallbackFont)(void *data, unsigned codepoint, int mono, unsigned *glyph);
	/* the installed family the generic families stand for: the monospace one (mono) or the interface one; NULL
	 * when none is installed */
	const char *(*genericFamily)(void *data, int mono);
	/*
	 * The bytes an absolute URL points to, malloc'ed (the engine frees them), their count in
	 * *size; NULL when they cannot be had (a scheme the platform does
	 * not read, a file that is not there). data: URLs never come here:
	 * the engine reads them itself.
	 */
	unsigned char *(*load)(void *data, const char *url, size_t *size);
	/* a system color (CSS Color 4, 6.2) in sRGB, 0 to 1: 0 when the platform has none for it */
	int (*systemColor)(void *data, W_CSSSystemColor which, double rgba[4]);
	/*
	 * What the bytes of an image are: its natural width and height in CSS
	 * px and their ratio (CSS Images 3, 5.1: a dimension it has none of
	 * below 0, no ratio 0), read from its header without decoding it. 0
	 * when they are no picture the platform's drawing device decodes:
	 * the engine then shows no image.
	 */
	int (*imageSize)(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
			 double *ratio);
	/* the Bidi_Class of a code point (the auto directionality of :dir(), later the bidi algorithm); NULL: every
	 * character is taken as ON, none strong */
	W_WebBidiClass (*bidiClass)(void *data, unsigned codepoint);
	void *data;
} W_WebPlatform;

/* the port on libwings: installed fonts (fontdb.c), file: URLs, the colors of the desktop's theme */
const W_WebPlatform *W_WingsWebPlatform(void);

#endif
