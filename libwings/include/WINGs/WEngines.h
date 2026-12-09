/*
 * WEngines.h -- libwings for the engines: what Sextant and Quill are given here
 *
 * Sextant (the web engine) and Quill (the documents) build on the C
 * library alone: what depends on where they run they ask of a platform
 * (Sextant/SXPlatform.h). This is libwings' own: the fonts of its font
 * database, local files, the colors of its palette, the sizes of the
 * pictures wraster decodes, the bidi classes of WBidi.h, its deflate and
 * CRC-32 (WCompress.h). A program of libwings hands it to the engines:
 *
 *   WMDocument *doc = WMOpenDocument("book.cbz", WMSextantPlatform(), &status);
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WENGINES_H_
#define _WENGINES_H_

#include <Sextant/SXPlatform.h>

/* the platform of libwings, one for the life of the program (never freed) */
const SXPlatform *WMSextantPlatform(void);

#endif
