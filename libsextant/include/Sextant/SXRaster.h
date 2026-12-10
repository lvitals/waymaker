/*
 * SXRaster.h -- the raster device: a page of the graphics context drawn into pixels
 *
 * A device of the graphics context (SXGraphics.h) that draws what it is
 * told into a buffer of pixels the caller gives: paths filled and
 * stroked, glyphs, images, clips and transparency groups, by the
 * transparency model of PDF (ISO 32000-2, 11.3), which CSS Compositing
 * and Blending Level 1 shares. Whatever draws through a device draws
 * through this one: a page of the web engine (SXPaintLayout,
 * SXPaintPage), a page of the document engine.
 *
 * Pixels: RGBA, 8 bits a channel, alpha not premultiplied, rows top
 * down, width * 4 bytes a row (as SXImage's).
 *
 * Images are decoded by the platform (SXPlatform.decodeImage); without
 * one they are not drawn.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXRASTER_H
#define SEXTANT_SXRASTER_H

#include <Sextant/SXGraphics.h>
#include <Sextant/SXPlatform.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/*
 * A device that draws into the width x height pixels of rgba (the
 * caller's, which must outlive the device), a page scaled by
 * pixelsPerPoint, its top left at the first pixel; the pixels are made
 * white paper first. platform (may be NULL) decodes the images. NULL
 * when the size is not one it draws into or memory runs out.
 */
SXDevice *SXNewRasterDevice(unsigned char *rgba, int width, int height, double pixelsPerPoint,
			    const SXPlatform *platform);
/*
 * The device closed (the groups a page left open go onto it as they
 * would have) and freed; 0 when something could not be drawn for want of
 * memory.
 */
int SXFinishRasterDevice(SXDevice *device);

/*
 * What a page of width x height points comes to at pixelsPerPoint: its
 * pixels, each side at least one (a side a hair over a whole number
 * through rounding is that number). 0 when the size is not one a raster
 * device draws into.
 */
int SXRasterSize(double width, double height, double pixelsPerPoint, int *pixelWidth, int *pixelHeight);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
