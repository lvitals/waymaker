/*
 * xpm2svg -- traces the tones of a small icon into smooth SVG paths
 *
 *   xpm2svg icon.xpm > icon.svg
 *
 * Each tone (every opaque pixel, then dark, light and white ones, drawn in
 * that order) becomes a path: marching squares over the pixel centres,
 * then Chaikin's corner cutting, so the shapes keep the drawing of the
 * original and lose the steps of its pixels. Bright green pixels (guides
 * left in some of Window Maker's icons) are treated as transparent.
 *
 * Built by hand, it is not part of the programs:
 *   cc -std=c99 -Ilibwings/include -o xpm2svg util/xpm2svg.c libwings/libwings.a -lm
 * apps/WPrefs/data/icons/hicolor/scalable/apps/WPrefs-classic.svg comes from apps/WPrefs/xpm/WPrefs.xpm.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double x, y; } P;
typedef struct { P a, b; int used; } Seg;

static int W, H;
static unsigned char *in;	/* membership, (W+2)*(H+2) with a border */

static int at(int x, int y)
{
	if (x < 0 || y < 0 || x >= W + 2 || y >= H + 2)
		return 0;
	return in[y * (W + 2) + x];
}

static Seg *segs;
static int nsegs, capsegs;

static void seg(double ax, double ay, double bx, double by)
{
	if (nsegs == capsegs) {
		capsegs = capsegs ? capsegs * 2 : 1024;
		segs = realloc(segs, sizeof(Seg) * (size_t)capsegs);
	}
	segs[nsegs].a.x = ax;
	segs[nsegs].a.y = ay;
	segs[nsegs].b.x = bx;
	segs[nsegs].b.y = by;
	segs[nsegs].used = 0;
	nsegs++;
}

/* the cell between the centres (x,y) (x+1,y) (x+1,y+1) (x,y+1), in padded coordinates */
static void cell(int x, int y)
{
	int tl = at(x, y), tr = at(x + 1, y), br = at(x + 1, y + 1), bl = at(x, y + 1);
	int c = tl << 3 | tr << 2 | br << 1 | bl;
	/* centres in image coordinates: padded index - 1 + 0.5 */
	double cx = x - 0.5, cy = y - 0.5;
	double T[2] = { cx + 0.5, cy }, R[2] = { cx + 1, cy + 0.5 }, B[2] = { cx + 0.5, cy + 1 }, L[2] = { cx, cy + 0.5 };

	switch (c) {
	case 1: case 14: seg(L[0], L[1], B[0], B[1]); break;
	case 2: case 13: seg(B[0], B[1], R[0], R[1]); break;
	case 3: case 12: seg(L[0], L[1], R[0], R[1]); break;
	case 4: case 11: seg(T[0], T[1], R[0], R[1]); break;
	case 6: case 9: seg(T[0], T[1], B[0], B[1]); break;
	case 7: case 8: seg(L[0], L[1], T[0], T[1]); break;
	case 5: seg(L[0], L[1], T[0], T[1]); seg(B[0], B[1], R[0], R[1]); break;
	case 10: seg(T[0], T[1], R[0], R[1]); seg(L[0], L[1], B[0], B[1]); break;
	default: break;
	}
}

static int same(P a, P b)
{
	return fabs(a.x - b.x) < 1e-6 && fabs(a.y - b.y) < 1e-6;
}

static void emitLoop(P *pts, int n)
{
	int it, i;

	/* Chaikin, twice: the corners cut into curves */
	for (it = 0; it < 2; it++) {
		P *q = malloc(sizeof(P) * (size_t)n * 2);

		for (i = 0; i < n; i++) {
			P a = pts[i], b = pts[(i + 1) % n];

			q[2 * i].x = 0.75 * a.x + 0.25 * b.x;
			q[2 * i].y = 0.75 * a.y + 0.25 * b.y;
			q[2 * i + 1].x = 0.25 * a.x + 0.75 * b.x;
			q[2 * i + 1].y = 0.25 * a.y + 0.75 * b.y;
		}
		memcpy(pts, q, sizeof(P) * (size_t)n * 2);
		free(q);
		n *= 2;
	}
	printf("M%.2f %.2f", pts[0].x, pts[0].y);
	for (i = 1; i < n; i++)
		printf("L%.2f %.2f", pts[i].x, pts[i].y);
	printf("Z");
}

static void trace(const char *color)
{
	int x, y, i;

	nsegs = 0;
	for (y = 0; y < H + 1; y++)
		for (x = 0; x < W + 1; x++)
			cell(x, y);
	printf("  <path fill=\"%s\" fill-rule=\"evenodd\" d=\"", color);
	for (i = 0; i < nsegs; i++) {
		P *pts;
		int n = 0, cap = 64, found;

		if (segs[i].used)
			continue;
		pts = malloc(sizeof(P) * (size_t)cap * 4);
		segs[i].used = 1;
		pts[n++] = segs[i].a;
		pts[n++] = segs[i].b;
		do {
			int j;

			found = 0;
			for (j = 0; j < nsegs; j++) {
				if (segs[j].used)
					continue;
				if (same(segs[j].a, pts[n - 1]) || same(segs[j].b, pts[n - 1])) {
					P next = same(segs[j].a, pts[n - 1]) ? segs[j].b : segs[j].a;

					segs[j].used = 1;
					if (same(next, pts[0])) {
						found = 0;
						break;
					}
					if (n + 1 >= cap) {
						cap *= 2;
						pts = realloc(pts, sizeof(P) * (size_t)cap * 4);
					}
					pts[n++] = next;
					found = 1;
					break;
				}
			}
		} while (found);
		pts = realloc(pts, sizeof(P) * (size_t)n * 4);
		emitLoop(pts, n);
		free(pts);
	}
	printf("\"/>\n");
}

int main(int argc, char **argv)
{
	RImage *img;
	int x, y, bpp, layer;
	static const struct { int min, max; const char *color; } layers[] = {
		{ 0, 255, "#4a4a4a" },	/* every opaque pixel: the outlines between the tones */
		{ 0, 70, "#000000" },
		{ 165, 255, "#c6c6c6" },
		{ 232, 255, "#ffffff" },
	};

	if (argc < 2 || (img = RLoadImage(argv[1], 0)) == NULL)
		return 1;
	W = (int)img->width;
	H = (int)img->height;
	bpp = img->format == RRGBAFormat ? 4 : 3;
	in = calloc((size_t)(W + 2) * (H + 2), 1);
	printf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	       "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\">\n",
	       W, H, W, H);
	for (layer = 0; layer < 4; layer++) {
		for (y = 0; y < H; y++)
			for (x = 0; x < W; x++) {
				unsigned char *p = img->data + ((size_t)y * W + x) * bpp;
				int a = bpp == 4 ? p[3] : 255, l = (p[0] + p[1] + p[2]) / 3;
				int green = p[1] > 150 && p[0] < 60 && p[2] < 60;

				in[(y + 1) * (W + 2) + x + 1] = a >= 128 && !green && l >= layers[layer].min &&
					l <= layers[layer].max;
			}
		trace(layers[layer].color);
	}
	printf("</svg>\n");
	return 0;
}
