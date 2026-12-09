/*
 * graphics.c -- what the graphics context holds of its own (graphicsP.h):
 * paints and images
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "graphicsP.h"
#include "webbaseP.h"

#include <stdint.h>
#include <string.h>

W_DocPaint W_DocSolidPaint(double r, double g, double b)
{
	W_DocPaint paint;

	memset(&paint, 0, sizeof(paint));
	paint.kind = W_PaintSolid;
	paint.color = (W_Color){ (float)r, (float)g, (float)b, 1 };
	paint.paintToPage = W_IdentityMatrix;
	paint.alpha = 1;
	paint.blend = W_BlendNormal;
	return paint;
}

void W_InitGraphicsImage(W_GraphicsImage *image, const unsigned char *bytes, size_t size)
{
	memset(image, 0, sizeof(*image));
	image->bytes = bytes;
	image->size = size;
}

int W_SetImagePixels(W_GraphicsImage *image, int width, int height)
{
	W_ClearGraphicsImage(image);
	memset(image, 0, sizeof(*image));
	if (width <= 0 || height <= 0 || (size_t)width > SIZE_MAX / 4 / (size_t)height)
		return 0;
	image->rgba = SX_Alloc((size_t)width * (size_t)height * 4);
	image->width = width;
	image->height = height;
	return 1;
}

void W_ClearGraphicsImage(W_GraphicsImage *image)
{
	if (image->decoded && image->freeDecoded)
		image->freeDecoded(image->decoded);
	image->decoded = NULL;
	image->decoder = NULL;
	SX_Free(image->rgba);
	image->rgba = NULL;
}
