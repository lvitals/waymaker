/*
 * fontraster.c -- rasterizes the built-in glyph outlines
 *
 * The outlines (src/fontdata.c, made by tools/genfont) are decoded,
 * scaled to the pixel size, their cubic curves flattened, and the result
 * filled with exact area coverage: each edge adds its signed area to an
 * accumulation buffer whose running sum is the coverage of each pixel
 * (8 bit antialiasing, nonzero winding for the simple, non overlapping
 * contours of FreeFont). No hinting, as with the bitmaps baked before.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	float x0, y0, x1, y1;
} Edge;

typedef struct {
	Edge *edges;
	int count, cap;
	double scale;	/* font units -> pixels */
	double cx, cy;	/* pen, pixels (y down) */
	double sx, sy;	/* contour start */
	Bool open;
	int *starts;	/* the first edge of each contour */
	int nstarts, startsCap;
} Path;

static void addEdge(Path *p, double x0, double y0, double x1, double y1)
{
	if (y0 == y1)
		return;	/* horizontal edges add no area */
	if (p->count == p->cap) {
		p->cap = p->cap ? p->cap * 2 : 128;
		p->edges = wrealloc(p->edges, sizeof(Edge) * (size_t)p->cap);
	}
	p->edges[p->count].x0 = (float)x0;
	p->edges[p->count].y0 = (float)y0;
	p->edges[p->count].x1 = (float)x1;
	p->edges[p->count].y1 = (float)y1;
	p->count++;
}

static void closeContour(Path *p)
{
	if (p->open && (p->cx != p->sx || p->cy != p->sy))
		addEdge(p, p->cx, p->cy, p->sx, p->sy);
	p->open = False;
}

static long readValue(const unsigned char **s)
{
	unsigned long z = 0;
	int shift = 0;

	for (;;) {
		unsigned b = *(*s)++;

		z |= (unsigned long)(b & 0x7f) << shift;
		if (!(b & 0x80))
			break;
		shift += 7;
	}
	return (z & 1) ? -(long)((z + 1) >> 1) : (long)(z >> 1);
}

static void flattenCurve(Path *p, double x1, double y1, double x2, double y2, double x3, double y3)
{
	double x0 = p->cx, y0 = p->cy;
	double len = fabs(x1 - x0) + fabs(y1 - y0) + fabs(x2 - x1) + fabs(y2 - y1) + fabs(x3 - x2) +
		fabs(y3 - y2);
	int n = (int)(len / 1.5) + 1, i;
	double px = x0, py = y0;

	if (n > 64)
		n = 64;
	for (i = 1; i <= n; i++) {
		double t = (double)i / n, u = 1 - t;
		double x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
		double y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;

		addEdge(p, px, py, x, y);
		px = x;
		py = y;
	}
	p->cx = x3;
	p->cy = y3;
}

/* decodes a glyph path into edges in pixel space */
static void decodePath(Path *p, const unsigned char *s)
{
	long fx = 0, fy = 0;	/* font units */
	double pts[6];

	for (;;) {
		int op = *s++, n, i;

		if (op == W_PATH_END)
			break;
		n = op == W_PATH_CURVE ? 3 : 1;
		for (i = 0; i < n; i++) {
			fx += readValue(&s);
			fy += readValue(&s);
			pts[2 * i] = (double)fx * p->scale;
			pts[2 * i + 1] = -(double)fy * p->scale;
		}
		switch (op) {
		case W_PATH_MOVE:
			closeContour(p);
			if (p->nstarts == p->startsCap) {
				p->startsCap = p->startsCap ? p->startsCap * 2 : 8;
				p->starts = wrealloc(p->starts, sizeof(int) * (size_t)p->startsCap);
			}
			p->starts[p->nstarts++] = p->count;
			p->cx = p->sx = pts[0];
			p->cy = p->sy = pts[1];
			p->open = True;
			break;
		case W_PATH_LINE:
			addEdge(p, p->cx, p->cy, pts[0], pts[1]);
			p->cx = pts[0];
			p->cy = pts[1];
			break;
		default:
			flattenCurve(p, pts[0], pts[1], pts[2], pts[3], pts[4], pts[5]);
			break;
		}
	}
	closeContour(p);
}

static void accumulateEdge(float *acc, int w, int h, double x0, double y0, double x1, double y1)
{
	double dir, dxdy, x;
	int y, yEnd;

	if (y0 == y1)
		return;
	if (y0 < y1) {
		dir = 1.0;
	} else {
		double tx = x0, ty = y0;

		dir = -1.0;
		x0 = x1;
		y0 = y1;
		x1 = tx;
		y1 = ty;
	}
	dxdy = (x1 - x0) / (y1 - y0);
	x = x0;
	if (y0 < 0) {
		x -= y0 * dxdy;
		y0 = 0;
	}
	if (x < 0)
		x = 0;
	if (y1 > h)
		y1 = h;
	yEnd = (int)ceil(y1);
	for (y = (int)floor(y0); y < yEnd; y++) {
		size_t row = (size_t)y * (size_t)w;
		double dy = WMIN((double)(y + 1), y1) - WMAX((double)y, y0);
		double xnext = x + dxdy * dy, d = dy * dir;
		double xa, xb, xaFloor, xbCeil;
		int xai, xbi;

		/* the box starts at the glyph's leftmost x: an edge along it may step a
		 * rounding error below 0, which would put its area in a pixel left of
		 * the box (the inside of a 9 filled at some sizes) */
		if (xnext < 0)
			xnext = 0;
		xa = x < xnext ? x : xnext;
		xb = x < xnext ? xnext : x;
		xaFloor = floor(xa);
		xbCeil = ceil(xb);
		xai = (int)xaFloor;
		xbi = (int)xbCeil;
		if (xbCeil <= xaFloor + 1.0) {
			double xmf = 0.5 * (x + xnext) - xaFloor;

			acc[row + (size_t)xai] += (float)(d - d * xmf);
			acc[row + (size_t)xai + 1] += (float)(d * xmf);
		} else {
			double s = 1.0 / (xb - xa), xaf = xa - xaFloor;
			double a0 = 0.5 * s * (1.0 - xaf) * (1.0 - xaf);
			double xbf = xb - xbCeil + 1.0, am = 0.5 * s * xbf * xbf;

			acc[row + (size_t)xai] += (float)(d * a0);
			if (xbi == xai + 2) {
				acc[row + (size_t)xai + 1] += (float)(d * (1.0 - a0 - am));
			} else {
				double a1 = s * (1.5 - xaf), a2;
				int xi;

				acc[row + (size_t)xai + 1] += (float)(d * (a1 - a0));
				for (xi = xai + 2; xi < xbi - 1; xi++)
					acc[row + (size_t)xi] += (float)(d * s);
				a2 = a1 + (xbi - xai - 3) * s;
				acc[row + (size_t)xbi - 1] += (float)(d * (1.0 - a2 - am));
			}
			acc[row + (size_t)xbi] += (float)(d * am);
		}
		x = xnext;
	}
}

W_Glyph *W_RasterizeGlyph(const W_FaceData *face, const W_OutlineGlyph *outline, int pixelSize, int flags)
{
	W_Glyph *g = W_RasterizePath(face->paths + outline->offset, face->unitsPerEm, outline->advance, pixelSize, flags);

	g->codepoint = outline->codepoint;
	return g;
}

/*
 * The double quote made readable at text sizes (W_RASTER_STRONG_MARK): in
 * most fonts its strokes are short and about a pixel wide, two grey smudges
 * at the top of a terminal cell. Each contour (a stroke) is made at least
 * pixelSize / 7.5 wide (2 pixels at 15), its edges on the pixel grid, never
 * touching its neighbour, and at least 0.3 of the pixel size long (5
 * pixels at 15, as GNOME's console), grown downwards from its top. Strokes already that large stay as they are: at
 * big sizes nothing changes.
 */
#define MARK_WIDTH 7.5	/* the pixel size over the smallest stroke width */
#define MARK_HEIGHT 0.30	/* the smallest stroke height, of the pixel size: 5 pixels at 15, as GNOME's console */

typedef struct {
	double x0, x1, y0, y1;
	int from, to;	/* its edges */
} Contour;

static void strengthenMarks(Path *p, int pixelSize)
{
	Contour c[8];
	int n = 0, i, k;
	double wantW = pixelSize / MARK_WIDTH, wantH = pixelSize * MARK_HEIGHT;

	if (p->nstarts == 0 || p->nstarts > 8)
		return;	/* not a quote mark */
	for (k = 0; k < p->nstarts; k++) {
		Contour *ct = &c[n];

		ct->from = p->starts[k];
		ct->to = k + 1 < p->nstarts ? p->starts[k + 1] : p->count;
		if (ct->to <= ct->from)
			continue;
		ct->x0 = ct->y0 = 1e9;
		ct->x1 = ct->y1 = -1e9;
		for (i = ct->from; i < ct->to; i++) {
			Edge *e = &p->edges[i];

			ct->x0 = WMIN(ct->x0, WMIN(e->x0, e->x1));
			ct->x1 = WMAX(ct->x1, WMAX(e->x0, e->x1));
			ct->y0 = WMIN(ct->y0, WMIN(e->y0, e->y1));
			ct->y1 = WMAX(ct->y1, WMAX(e->y0, e->y1));
		}
		n++;
	}
	for (k = 0; k < n; k++) {
		Contour *ct = &c[k];
		double w = ct->x1 - ct->x0, h = ct->y1 - ct->y0, cx = (ct->x0 + ct->x1) / 2, room = 1e9;
		double W = w, H = h, left, top, ncx, sx, sy;

		if (w <= 0 || h <= 0)
			continue;
		/* as wide as asked, whole pixels, a pixel of gap to the stroke beside it */
		if (w < wantW)
			W = WMAX(floor(wantW + 0.5), w);
		for (i = 0; i < n; i++)
			if (i != k)
				room = WMIN(room, fabs((c[i].x0 + c[i].x1) / 2 - cx) - 1.0);
		if (W > room)
			W = WMAX(room, w);
		if (h < wantH)
			H = wantH;
		if (W == w && H == h)
			continue;
		/* its left edge and its top on the pixel grid: sharp, not smeared over two pixels */
		left = cx - W / 2;
		ncx = W == floor(W) ? cx + (floor(left + 0.5) - left) : cx;
		top = floor(ct->y0 + 0.5);
		sx = W / w;
		sy = H / h;
		for (i = ct->from; i < ct->to; i++) {
			Edge *e = &p->edges[i];

			e->x0 = (float)(ncx + (e->x0 - cx) * sx);
			e->x1 = (float)(ncx + (e->x1 - cx) * sx);
			e->y0 = (float)(top + (e->y0 - ct->y0) * sy);
			e->y1 = (float)(top + (e->y1 - ct->y0) * sy);
		}
	}
}

/*
 * Stem darkening, as FreeType and the desktops do for small text: without
 * hinting a one pixel stem often lands across two pixels at half coverage
 * each, grey and thin. The partial coverage is raised (1 - (1 - c)^k); full
 * pixels and empty ones stay. Strongest at text sizes, none from 32 pixels.
 */
#define DARKEN_SMALL 1.6	/* k at 16 pixels and below */
#define DARKEN_UNTIL 32

static double darkening(int pixelSize)
{
	if (pixelSize <= 16)
		return DARKEN_SMALL;
	if (pixelSize >= DARKEN_UNTIL)
		return 1.0;
	return DARKEN_SMALL - (DARKEN_SMALL - 1.0) * (pixelSize - 16) / (double)(DARKEN_UNTIL - 16);
}

W_Glyph *W_RasterizePath(const unsigned char *pathData, int unitsPerEm, unsigned advance, int pixelSize, int flags)
{
	W_Glyph *g = wmalloc(sizeof(W_Glyph));
	Path path;
	double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
	int i, left, top, w, h, x, y, x0 = 0, y0 = 0, x1 = -1, y1 = -1;
	float *acc;
	unsigned char *bmp;
	double sum, darken;

	memset(&path, 0, sizeof(path));
	path.scale = (double)pixelSize / (unitsPerEm > 0 ? unitsPerEm : 1000);
	g->advance = (int)floor(advance * path.scale + 0.5);
	decodePath(&path, pathData);
	if (flags & W_RASTER_STRONG_MARK)
		strengthenMarks(&path, pixelSize);
	wfree(path.starts);
	if (path.count == 0) {
		wfree(path.edges);
		return g;	/* blank (space) */
	}
	for (i = 0; i < path.count; i++) {
		Edge *e = &path.edges[i];

		minx = WMIN(minx, WMIN(e->x0, e->x1));
		maxx = WMAX(maxx, WMAX(e->x0, e->x1));
		miny = WMIN(miny, WMIN(e->y0, e->y1));
		maxy = WMAX(maxy, WMAX(e->y0, e->y1));
	}
	left = (int)floor(minx);
	top = (int)floor(miny);
	w = (int)ceil(maxx) - left + 1;
	h = (int)ceil(maxy) - top + 1;

	acc = wmalloc(sizeof(float) * ((size_t)w * (size_t)h + 4));
	for (i = 0; i < path.count; i++) {
		Edge *e = &path.edges[i];

		accumulateEdge(acc, w, h, e->x0 - left, e->y0 - top, e->x1 - left, e->y1 - top);
	}
	wfree(path.edges);

	bmp = wmalloc((size_t)w * (size_t)h);
	sum = 0;
	darken = darkening(pixelSize);
	for (i = 0; i < w * h; i++) {
		double cov;

		sum += acc[i];
		cov = fabs(sum);
		if (cov > 1.0)
			cov = 1.0;
		/* thin stems that fall across two pixels stay readable (a quote, an l) */
		if (darken > 1.0 && cov > 0.0 && cov < 1.0)
			cov = 1.0 - pow(1.0 - cov, darken);
		bmp[i] = (unsigned char)(cov * 255.0 + 0.5);
	}
	wfree(acc);

	/* trim to the inked box */
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			if (bmp[y * w + x]) {
				if (x1 < 0) {
					x0 = x1 = x;
					y0 = y1 = y;
				}
				x0 = WMIN(x0, x);
				x1 = WMAX(x1, x);
				y0 = WMIN(y0, y);
				y1 = WMAX(y1, y);
			}
	if (x1 >= 0) {
		g->width = x1 - x0 + 1;
		g->height = y1 - y0 + 1;
		g->xOffset = left + x0;
		g->yOffset = top + y0;
		g->alpha = wmalloc((size_t)g->width * (size_t)g->height);
		for (y = 0; y < g->height; y++)
			memcpy(g->alpha + (size_t)y * (size_t)g->width, bmp + (size_t)(y + y0) * (size_t)w + x0,
			       (size_t)g->width);
	}
	wfree(bmp);
	return g;
}

void W_FreeGlyph(W_Glyph *glyph)
{
	if (glyph) {
		wfree(glyph->alpha);
		wfree(glyph->argb);
		wfree(glyph);
	}
}
