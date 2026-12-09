/*
 * graphics.c -- what the graphics context holds of its own (SXGraphics.h):
 * paints, images, matrices and recorded paths
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXGraphics.h>
#include "webbaseP.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

SXPaint SXSolidPaint(double r, double g, double b)
{
	SXPaint paint;

	memset(&paint, 0, sizeof(paint));
	paint.kind = SXPaintSolid;
	paint.color = (SXColor){ (float)r, (float)g, (float)b, 1 };
	paint.paintToPage = SXIdentityMatrix;
	paint.alpha = 1;
	paint.blend = SXBlendNormal;
	return paint;
}

void SXInitImage(SXImage *image, const unsigned char *bytes, size_t size)
{
	memset(image, 0, sizeof(*image));
	image->bytes = bytes;
	image->size = size;
}

int SXSetImagePixels(SXImage *image, int width, int height)
{
	SXClearImage(image);
	memset(image, 0, sizeof(*image));
	if (width <= 0 || height <= 0 || (size_t)width > SIZE_MAX / 4 / (size_t)height)
		return 0;
	image->rgba = SX_Alloc((size_t)width * (size_t)height * 4);
	image->width = width;
	image->height = height;
	return 1;
}

void SXClearImage(SXImage *image)
{
	if (image->decoded && image->freeDecoded)
		image->freeDecoded(image->decoded);
	image->decoded = NULL;
	image->decoder = NULL;
	SX_Free(image->rgba);
	image->rgba = NULL;
}

/* ------------------------------------------------------------------ */
/* Matrices                                                           */
/* ------------------------------------------------------------------ */

/* a determinant this close to 0 flattens the plane: no inverse */
#define SINGULAR_DETERMINANT 1e-12

const SXMatrix SXIdentityMatrix = { 1, 0, 0, 1, 0, 0 };

SXMatrix SXMatrixMultiply(SXMatrix m, SXMatrix n)
{
	SXMatrix r;

	r.a = m.a * n.a + m.c * n.b;
	r.b = m.b * n.a + m.d * n.b;
	r.c = m.a * n.c + m.c * n.d;
	r.d = m.b * n.c + m.d * n.d;
	r.e = m.a * n.e + m.c * n.f + m.e;
	r.f = m.b * n.e + m.d * n.f + m.f;
	return r;
}

int SXMatrixInverse(SXMatrix m, SXMatrix *inverse)
{
	double det = m.a * m.d - m.b * m.c;

	if (fabs(det) < SINGULAR_DETERMINANT)
		return 0;
	inverse->a = m.d / det;
	inverse->b = -m.b / det;
	inverse->c = -m.c / det;
	inverse->d = m.a / det;
	inverse->e = (m.c * m.f - m.d * m.e) / det;
	inverse->f = (m.b * m.e - m.a * m.f) / det;
	return 1;
}

void SXMatrixApply(SXMatrix m, double x, double y, double *outX, double *outY)
{
	*outX = m.a * x + m.c * y + m.e;
	*outY = m.b * x + m.d * y + m.f;
}

/* ------------------------------------------------------------------ */
/* Paths: recorded as said                                            */
/* ------------------------------------------------------------------ */

#define PATH_FIRST_CAPACITY 16

/* the coordinates each verb takes */
static const int verbCoordinates[] = { [SXVerbMove] = 2, [SXVerbLine] = 2, [SXVerbCubic] = 6, [SXVerbClose] = 0 };

static void record(SXPath *path, SXPathVerb verb, const double *p)
{
	int n = verbCoordinates[verb];

	if (path->verbCount == path->verbCapacity) {
		path->verbCapacity = path->verbCapacity ? path->verbCapacity * 2 : PATH_FIRST_CAPACITY;
		path->verbs = SX_Realloc(path->verbs, (size_t)path->verbCapacity);
	}
	if (path->coordinateCount + n > path->coordinateCapacity) {
		while (path->coordinateCount + n > path->coordinateCapacity)
			path->coordinateCapacity = path->coordinateCapacity ? path->coordinateCapacity * 2
									    : PATH_FIRST_CAPACITY;
		path->coordinates = SX_Realloc(path->coordinates, sizeof(double) * (size_t)path->coordinateCapacity);
	}
	path->verbs[path->verbCount++] = (unsigned char)verb;
	memcpy(path->coordinates + path->coordinateCount, p, sizeof(double) * (size_t)n);
	path->coordinateCount += n;
}

void SXInitPath(SXPath *path)
{
	memset(path, 0, sizeof(*path));
}

void SXFreePath(SXPath *path)
{
	SX_Free(path->verbs);
	SX_Free(path->coordinates);
	SXInitPath(path);
}

void SXPathMoveTo(SXPath *path, double x, double y)
{
	const double p[] = { x, y };

	record(path, SXVerbMove, p);
	path->x = path->startX = x;
	path->y = path->startY = y;
}

static void beginIfEmpty(SXPath *path)
{
	if (path->verbCount == 0)
		SXPathMoveTo(path, path->x, path->y);
}

void SXPathLineTo(SXPath *path, double x, double y)
{
	const double p[] = { x, y };

	beginIfEmpty(path);
	record(path, SXVerbLine, p);
	path->x = x;
	path->y = y;
}

void SXPathCubicTo(SXPath *path, double x1, double y1, double x2, double y2, double x3, double y3)
{
	const double p[] = { x1, y1, x2, y2, x3, y3 };

	beginIfEmpty(path);
	record(path, SXVerbCubic, p);
	path->x = x3;
	path->y = y3;
}

void SXPathClose(SXPath *path)
{
	if (path->verbCount == 0)
		return;
	record(path, SXVerbClose, NULL);
	path->x = path->startX;
	path->y = path->startY;
}

void SXPathRectangle(SXPath *path, double x, double y, double width, double height)
{
	SXPathMoveTo(path, x, y);
	SXPathLineTo(path, x + width, y);
	SXPathLineTo(path, x + width, y + height);
	SXPathLineTo(path, x, y + height);
	SXPathClose(path);
}
