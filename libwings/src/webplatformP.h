/*
 * webplatformP.h -- what the web engine asks of the system it runs on
 *
 * The core of the web engine (Sextant: encodings, URLs, HTML, XML, the
 * DOM, CSS, layout, painting) keeps its own base (webbaseP.h) and never
 * builds on what depends on where it runs: the fonts installed, the
 * files and the network, the colors of the desktop's theme. (Font
 * files, paths, pictures and the bidirectional algorithm still come from
 * the public headers of libwings, until they too go through here.) It
 * asks those of a platform, a table of operations a port fills in, as
 * WebKit's ports fill in its platform layer:
 *
 *   W_WingsWebPlatform()   the port on libwings (webportwings.c): the font
 *                          database, local files, the desktop's colors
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

typedef struct {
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
	void *data;
} W_WebPlatform;

/* the port on libwings: installed fonts (fontdb.c), file: URLs, the colors of the desktop's theme */
const W_WebPlatform *W_WingsWebPlatform(void);

#endif
