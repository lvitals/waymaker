/*
 * platform.h -- what wmbrowser gives the web engine: Sextant's platform on libwings (platform.c)
 *
 * Sextant builds on the C library alone: what depends on where it runs
 * it asks of a platform (Sextant/SXPlatform.h), and what it draws it
 * describes to a graphics context whose raster device makes pixels
 * (Sextant/SXRaster.h). libwings does not know it. This program gives
 * it a platform made of libwings' public API: the installed fonts of its
 * font database (WINGs/WSystemFonts.h, WINGs/WFontFile.h), file:, http: and https: URLs (fetch.h),
 * the colors of the screen's palette, the pictures wraster reads, the
 * bidi classes of WINGs/WBidi.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_PLATFORM_H
#define WMBROWSER_PLATFORM_H

#include <Sextant/SXPlatform.h>
#include <WINGs/WINGs.h>

/*
 * The platform, one for the life of the program (never freed). scr
 * gives the system colors, read from its palette as it is when asked;
 * the first call that gives one keeps it (NULL: none yet, the engine's
 * own colors). Its operations use no data (data is NULL): a copy of
 * the table may put a load of its own with data of its own, as the web
 * view does (webview.c).
 */
const SXPlatform *WingsPlatform(WMScreen *scr);

/*
 * The RGBA pixels of a picture of pixels (PNG, JPEG...), as the
 * platform's decodeImage gives them, at most maxPixels; NULL for one it
 * cannot decode and for a scalable one (SVG: drawn at the size it is
 * shown at). It may be called from any thread: wraster's readers keep no
 * state.
 */
unsigned char *DecodePicture(const unsigned char *bytes, size_t size, double maxPixels, int *width, int *height);

#endif
