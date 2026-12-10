/*
 * Sextant.h -- Sextant, the web engine of Waymaker: everything it offers
 *
 * HTML and XML read into a tree (SXDOM.h), styled by CSS (SXStyle.h),
 * laid out, cut into pages and painted (SXLayout.h) through a graphics
 * context (SXGraphics.h), drawn into pixels by the raster device
 * (SXRaster.h), its text and links kept by the devices of SXText.h, on
 * what the embedder's platform gives (SXPlatform.h). The engine needs only the C library: whoever embeds
 * it gives fonts, files, pictures and colors through the platform, and
 * draws what the devices are told.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SEXTANT_H
#define SEXTANT_SEXTANT_H

#include <Sextant/SXDOM.h>
#include <Sextant/SXGraphics.h>
#include <Sextant/SXLayout.h>
#include <Sextant/SXPlatform.h>
#include <Sextant/SXRaster.h>
#include <Sextant/SXStyle.h>
#include <Sextant/SXText.h>
#include <Sextant/SXUnicode.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* the version of the headers a program was built with */
#define SX_VERSION_MAJOR 0
#define SX_VERSION_MINOR 1

/* the version of the library a program runs with: major * 1000 + minor */
int SXVersion(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
