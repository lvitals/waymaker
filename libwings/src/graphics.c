/*
 * graphics.c -- what the graphics context holds of its own (graphicsP.h):
 * paints, images, matrices and recorded paths
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "graphicsP.h"
#include "webbaseP.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

W_DocPaint W_DocSolidPaint(double r, double g, double b)
{
	W_DocPaint paint;

	memset(&paint, 0, sizeof(paint));
	paint.kind = W_PaintSolid;
	paint.color = (SX_Color){ (float)r, (float)g, (float)b, 1 };
	paint.paintToPage = SX_IdentityMatrix;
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

/* ------------------------------------------------------------------ */
/* Matrices                                                           */
/* ------------------------------------------------------------------ */

/* a determinant this close to 0 flattens the plane: no inverse */
#define SINGULAR_DETERMINANT 1e-12

const SX_Matrix SX_IdentityMatrix = { 1, 0, 0, 1, 0, 0 };

SX_Matrix SX_MatrixMultiply(SX_Matrix m, SX_Matrix n)
{
	SX_Matrix r;

	r.a = m.a * n.a + m.c * n.b;
	r.b = m.b * n.a + m.d * n.b;
	r.c = m.a * n.c + m.c * n.d;
	r.d = m.b * n.c + m.d * n.d;
	r.e = m.a * n.e + m.c * n.f + m.e;
	r.f = m.b * n.e + m.d * n.f + m.f;
	return r;
}

int SX_MatrixInverse(SX_Matrix m, SX_Matrix *inverse)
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

void SX_MatrixApply(SX_Matrix m, double x, double y, double *outX, double *outY)
{
	*outX = m.a * x + m.c * y + m.e;
	*outY = m.b * x + m.d * y + m.f;
}

/* ------------------------------------------------------------------ */
/* Paths: recorded as said                                            */
/* ------------------------------------------------------------------ */

#define PATH_FIRST_CAPACITY 16

/* the coordinates each verb takes */
static const int verbCoordinates[] = { [SX_VerbMove] = 2, [SX_VerbLine] = 2, [SX_VerbCubic] = 6, [SX_VerbClose] = 0 };

static void record(SX_Path *path, SX_PathVerb verb, const double *p)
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

void SX_InitPath(SX_Path *path)
{
	memset(path, 0, sizeof(*path));
}

void SX_FreePath(SX_Path *path)
{
	SX_Free(path->verbs);
	SX_Free(path->coordinates);
	SX_InitPath(path);
}

void SX_PathMoveTo(SX_Path *path, double x, double y)
{
	const double p[] = { x, y };

	record(path, SX_VerbMove, p);
	path->x = path->startX = x;
	path->y = path->startY = y;
}

static void beginIfEmpty(SX_Path *path)
{
	if (path->verbCount == 0)
		SX_PathMoveTo(path, path->x, path->y);
}

void SX_PathLineTo(SX_Path *path, double x, double y)
{
	const double p[] = { x, y };

	beginIfEmpty(path);
	record(path, SX_VerbLine, p);
	path->x = x;
	path->y = y;
}

void SX_PathCubicTo(SX_Path *path, double x1, double y1, double x2, double y2, double x3, double y3)
{
	const double p[] = { x1, y1, x2, y2, x3, y3 };

	beginIfEmpty(path);
	record(path, SX_VerbCubic, p);
	path->x = x3;
	path->y = y3;
}

void SX_PathClose(SX_Path *path)
{
	if (path->verbCount == 0)
		return;
	record(path, SX_VerbClose, NULL);
	path->x = path->startX;
	path->y = path->startY;
}

void SX_PathRectangle(SX_Path *path, double x, double y, double width, double height)
{
	SX_PathMoveTo(path, x, y);
	SX_PathLineTo(path, x + width, y);
	SX_PathLineTo(path, x + width, y + height);
	SX_PathLineTo(path, x, y + height);
	SX_PathClose(path);
}
