/*
 * rasterdeviceP.h -- the raster device: the graphics context drawn into pixels
 *
 * The one device that makes pixels (docraster.c): a page drawn into an
 * RImage by the rasterizer of libwings (WPath.h: flattening, strokes,
 * coverage, clip masks, gradients). It takes the context's own
 * vocabulary (SXGraphics.h) and turns it into libwings' as it draws; the
 * web engine's core never includes this header.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_RASTERDEVICEP_H
#define WINGS_RASTERDEVICEP_H

#include <wraster.h>
#include <WINGs/WPath.h>

#include <Sextant/SXGraphics.h>

/* ------------------------------------------------------------------ */
/* The raster device                                                  */
/* ------------------------------------------------------------------ */

/* an open transparency group: the layer it is drawn into, then what puts it onto the one below */
typedef struct {
	RImage *layer;		/* RGBA, the target's size, transparent at first */
	int x0, y0, x1, y1;	/* the pixels drawn into it */
	double alpha;
	SXBlendMode blend;
} W_RasterGroup;

/* pixels: the page drawn into an RImage (its fields are docraster.c's) */
typedef struct {
	SXDevice device;
	RImage *target;
	W_ClipMask page;	/* the clip of the whole target */
	W_ClipMask *clips;	/* each one inside the one before it */
	int clipCount, clipCapacity;
	W_RasterGroup *groups;
	int groupCount, groupCapacity;
	/* clips and groups that could not be kept for want of memory: nothing is drawn until they close */
	int lostClips, lostGroups;
	int failed;		/* memory ran out: something was not drawn */
} W_RasterDevice;

/* a raster device drawing into target, a page scaled by pixelsPerPoint, its top left at (0, 0); paper white */
void W_InitRasterDevice(W_RasterDevice *raster, RImage *target, double pixelsPerPoint);
/* the open groups and clips closed and freed; 0 when something could not be drawn for want of memory */
int W_FinishRasterDevice(W_RasterDevice *raster);

/* the platform's drawPicture (SXPlatform.h): drawn by the raster device, encoded as a PNG (docpictures.c) */
unsigned char *W_DrawPicturePNG(void *data, double width, double height, double pixelsPerPoint,
				int (*draw)(void *context, SXDevice *device), void *context, size_t *outSize);

#endif
