/*
 * otfont.c -- OpenType and TrueType font files
 *
 * Reads the outlines of installed fonts so libwings can use them like its
 * built-in faces: the sfnt table directory (also inside .ttc/.otc
 * collections), cmap formats 4 and 12, hmtx, TrueType glyf outlines with
 * composite glyphs, and CFF outlines (Type 2 charstrings, CID-keyed fonts
 * included, which most CJK fonts are). Hinting is ignored. Each glyph is
 * turned into the path commands of src/fontdata.h and rasterized by
 * src/fontraster.c. Every read is bounds checked: a broken file gives
 * empty glyphs, never a crash.
 *
 * Documents embed fonts: W_OpenFontData reads them from memory, bare
 * CFF fonts too, and Type 1 fonts through type1.c, and lets them lack the
 * tables text layout needs. For
 * the codes of a document there are lookups by any cmap subtable, by
 * glyph name (a CFF charset, a 'post' table), by a CFF font's own
 * encoding and by CID; the seac of old Type 1 accented characters is
 * drawn. The standard names they refer to by number are in fontnames.c.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WFontFile.h>
#include "type1.h"
#include "shape.h"

#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FDS 256

/* CFF (Adobe Technical Note 5176) */
#define CFF_UNITS_PER_EM 1000		/* the FontMatrix a font that gives none has: 0.001 */
#define CFF_MAJOR_VERSION 1
#define CFF_HEADER_MIN 4		/* major, minor, header size, offset size */
#define SEAC_ARGUMENTS 4		/* adx ady bchar achar */
#define CFF_CHARSET_ISO_ADOBE 0		/* the predefined charsets, by their offsets */
#define CFF_CHARSET_EXPERT_SUBSET 2
#define CFF_ISO_ADOBE_GLYPHS 229	/* string ids 0 to 228 */
#define CFF_ENCODING_STANDARD 0		/* the predefined encodings */
#define CFF_ENCODING_EXPERT 1
#define CFF_ENCODING_FORMAT 0x7f
#define CFF_ENCODING_SUPPLEMENTS 0x80

/* TrueType */
#define CMAP_FORMAT0_GLYPHS 6		/* where format 0 keeps its 256 glyph ids */
#define POST_FORMAT_1 0x00010000UL	/* the 258 Macintosh glyphs, in order */
#define POST_FORMAT_2 0x00020000UL	/* a name index a glyph */
#define POST_FORMAT2_GLYPH_COUNT 32
#define POST_FORMAT2_INDEXES 34
#define SFNT_MIN_SIZE 12		/* the table directory's header */

typedef struct {
	const unsigned char *data;
	size_t size;
} Bytes;

typedef struct {
	unsigned count;
	int offSize;
	size_t offsets, dataBase, end;
} Index;

/* how many characters a font keeps the glyphs of (W_FontFileGlyphIndex): the text of a page draws from few */
#define GLYPH_CACHE 256

struct W_FontFile {
	Bytes b;
	void *map;		/* an installed font: the file mapped */
	size_t mapSize;
	unsigned char *owned;	/* a font from memory: its copy */
	W_Type1Font *type1;	/* a Type 1 font: read by type1.c, the tables below unused */

	unsigned unitsPerEm, numGlyphs, numHMetrics;
	int ascender, descender, fixedPitch;
	size_t os2, os2Len;	/* 0: none */
	int lineGap;		/* hhea's */
	size_t hmtx, cmapSub;	/* chosen cmap subtable */
	int cmapFormat;
	/* the glyphs of the characters last asked for, by code point modulo its size: the code point plus one
	 * (0 empty), its glyph */
	struct {
		unsigned key, glyph;
	} glyphCache[GLYPH_CACHE];
	size_t cmap, post, postLen;	/* 0: none */
	/* TrueType */
	size_t loca, glyf, glyfLen;
	int longLoca;
	/* CFF */
	int hasCFF;
	size_t cff, charStrings, globalSubrs, strings;
	size_t localSubrs[MAX_FDS];	/* per font dict; 0: none */
	double defaultWidth[MAX_FDS], nominalWidth[MAX_FDS];	/* per font dict, for widths without hmtx */
	size_t fdSelect;
	int isCID, fdSelectFormat;
	unsigned long charset, encoding;	/* the Top DICT's: offsets, or the predefined ones' numbers */
	double width;		/* the advance the last charstring gave */
	/* color bitmaps */
	size_t cblc, cbdt, cblcLen, cbdtLen;
	/* text layout (GSUB, GDEF; 0: none) and what otlayout.c keeps of them */
	size_t gsub, gsubLen, gpos, gposLen, gdef, gdefLen;
	void *layoutCache;
	unsigned serial;	/* this font among all opened, never reused: what glyph caches know it by */
	/* variations (fvar, avar, gvar, HVAR; 0: none) and the instance's normalized coordinates (NULL: the default) */
	size_t fvar, avar, gvar, hvar;
	int axisCount;
	double *coords;
	double variedAdvance;	/* the glyph's advance its phantom points give */
	Bool haveVariedAdvance;

	/* the path being built */
	unsigned char *path;
	size_t pathLen, pathCap;
	long rx, ry;
	int depth;
	Bool bad;
};

static unsigned nextSerial(void)
{
	static unsigned serial;

	return ++serial;
}

/* --- bounds checked reading ------------------------------------------- */

static unsigned u8(const Bytes *b, size_t off)
{
	return off < b->size ? b->data[off] : 0;
}

static unsigned u16(const Bytes *b, size_t off)
{
	return off + 1 < b->size ? (unsigned)b->data[off] << 8 | b->data[off + 1] : 0;
}

static int s16(const Bytes *b, size_t off)
{
	unsigned v = u16(b, off);

	return v >= 0x8000 ? (int)v - 0x10000 : (int)v;
}

static unsigned long u32(const Bytes *b, size_t off)
{
	return off + 3 < b->size ? (unsigned long)b->data[off] << 24 | (unsigned long)b->data[off + 1] << 16 |
		(unsigned long)b->data[off + 2] << 8 | b->data[off + 3] : 0;
}

static unsigned long offN(const Bytes *b, size_t off, int n)
{
	unsigned long v = 0;
	int i;

	for (i = 0; i < n; i++)
		v = v << 8 | u8(b, off + (size_t)i);
	return v;
}

/* offset of the table directory of face `index`, 0 if none */
static size_t faceOffset(const Bytes *b, int index)
{
	if (b->size >= 12 && memcmp(b->data, "ttcf", 4) == 0) {
		unsigned long n = u32(b, 8);

		if (index < 0 || (unsigned long)index >= n)
			return 0;
		return (size_t)u32(b, 12 + 4 * (size_t)index);
	}
	return index == 0 ? 0 : (size_t)-1;
}

static size_t findTable(const Bytes *b, size_t dir, const char *tag, size_t *length)
{
	unsigned n = u16(b, dir + 4), i;

	for (i = 0; i < n; i++) {
		size_t rec = dir + 12 + 16 * (size_t)i;

		if (rec + 16 <= b->size && memcmp(b->data + rec, tag, 4) == 0) {
			size_t off = (size_t)u32(b, rec + 8), len = (size_t)u32(b, rec + 12);

			if (off >= b->size || len > b->size - off)
				return 0;
			if (length)
				*length = len;
			return off;
		}
	}
	return 0;
}

/* --- path output --------------------------------------------------------- */

static void putByte(W_FontFile *f, unsigned v)
{
	if (f->pathLen == f->pathCap) {
		f->pathCap = f->pathCap ? f->pathCap * 2 : 1024;
		f->path = wrealloc(f->path, f->pathCap);
	}
	f->path[f->pathLen++] = (unsigned char)v;
}

static void putValue(W_FontFile *f, long v)
{
	unsigned long z = v < 0 ? ((unsigned long)(-v) << 1) - 1 : (unsigned long)v << 1;

	while (z >= 0x80) {
		putByte(f, (unsigned)(z & 0x7f) | 0x80);
		z >>= 7;
	}
	putByte(f, (unsigned)z);
}

typedef struct {
	W_FontFile *f;
	double m[6];	/* x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5 */
	double cx, cy;	/* pen, glyph units */
	int commands;
} Pen;

static void putPoint(Pen *p, double x, double y)
{
	double tx = p->m[0] * x + p->m[2] * y + p->m[4], ty = p->m[1] * x + p->m[3] * y + p->m[5];
	long ix = lround(tx), iy = lround(ty);

	putValue(p->f, ix - p->f->rx);
	putValue(p->f, iy - p->f->ry);
	p->f->rx = ix;
	p->f->ry = iy;
}

static void moveTo(Pen *p, double x, double y)
{
	putByte(p->f, W_PATH_MOVE);
	putPoint(p, x, y);
	p->cx = x;
	p->cy = y;
	p->commands++;
}

static void lineTo(Pen *p, double x, double y)
{
	putByte(p->f, W_PATH_LINE);
	putPoint(p, x, y);
	p->cx = x;
	p->cy = y;
	p->commands++;
}

static void curveTo(Pen *p, double x1, double y1, double x2, double y2, double x3, double y3)
{
	putByte(p->f, W_PATH_CURVE);
	putPoint(p, x1, y1);
	putPoint(p, x2, y2);
	putPoint(p, x3, y3);
	p->cx = x3;
	p->cy = y3;
	p->commands++;
}

/* a quadratic Bézier is a cubic with the control points 2/3 of the way */
static void quadTo(Pen *p, double qx, double qy, double x, double y)
{
	curveTo(p, p->cx + 2.0 / 3.0 * (qx - p->cx), p->cy + 2.0 / 3.0 * (qy - p->cy),
		x + 2.0 / 3.0 * (qx - x), y + 2.0 / 3.0 * (qy - y), x, y);
}

/* --- font variations (OpenType: fvar, avar, gvar, HVAR) ---------------- */

/* the most axes a variable font is read with */
#define MAX_AXES 64
/* gvar's tuple index and count flags */
#define EMBEDDED_PEAK_TUPLE 0x8000
#define INTERMEDIATE_REGION 0x4000
#define PRIVATE_POINT_NUMBERS 0x2000
#define TUPLE_INDEX_MASK 0x0FFF
#define SHARED_POINT_NUMBERS 0x8000
#define TUPLE_COUNT_MASK 0x0FFF
/* the points a glyph has past its outline's: the left and right side bearings', the top and bottom ones' */
#define PHANTOM_POINTS 4

static double f2dot14(const Bytes *b, size_t off)
{
	return s16(b, off) / 16384.0;
}

static double fixed1616(const Bytes *b, size_t off)
{
	unsigned long v = u32(b, off);

	return ((v & 0x80000000UL) ? (double)v - 4294967296.0 : (double)v) / 65536.0;
}

/*
 * How much of a variation applies at the instance's coordinates
 * (OpenType, "Algorithm for interpolation of instance values"): its peak,
 * and the region's start and end around it (NULL: from zero to the peak)
 */
static double tupleScalar(const W_FontFile *f, const double *peak, const double *start, const double *end)
{
	double s = 1;

	for (int i = 0; i < f->axisCount && s != 0; i++) {
		double c = f->coords[i], p = peak[i];

		if (p == 0 || c == p)
			continue;
		if (start) {
			double a = start[i], e = end[i];

			if (a > p || p > e || (a < 0 && e > 0))
				continue;	/* a region that makes no sense: no part of it */
			if (c < a || c > e)
				return 0;
			s *= c < p ? (c - a) / (p - a) : (e - c) / (e - p);
		} else {
			if (c == 0 || c < fmin(0, p) || c > fmax(0, p))
				return 0;
			s *= c / p;
		}
	}
	return s;
}

/* packed point numbers (gvar): *points a new array of *count of them, or NULL with *count 0 when they are all the
 * glyph's points; the offset after them */
static size_t readPoints(const Bytes *b, size_t p, int **points, int *count)
{
	unsigned n = u8(b, p++);
	int last = 0, k = 0;

	if (n & 0x80)
		n = (n & 0x7F) << 8 | u8(b, p++);
	*points = NULL;
	*count = 0;
	if (n == 0)
		return p;
	*points = wmalloc(sizeof(int) * n);
	while (k < (int)n && p < b->size) {
		unsigned control = u8(b, p++), run = (control & 0x7F) + 1;

		for (unsigned r = 0; r < run && k < (int)n; r++) {
			if (control & 0x80) {
				last += (int)u16(b, p);
				p += 2;
			} else {
				last += (int)u8(b, p++);
			}
			(*points)[k++] = last;
		}
	}
	*count = k;
	return p;
}

/* count packed deltas (gvar) into out; the offset after them */
static size_t readDeltas(const Bytes *b, size_t p, int count, double *out)
{
	int n = 0;

	while (n < count && p < b->size) {
		unsigned control = u8(b, p++);
		int run = (int)(control & 0x3F) + 1;

		for (int r = 0; r < run && n < count; r++) {
			if (control & 0x80) {
				out[n++] = 0;
			} else if (control & 0x40) {
				out[n++] = s16(b, p);
				p += 2;
			} else {
				out[n++] = (signed char)u8(b, p++);
			}
		}
	}
	while (n < count)
		out[n++] = 0;
	return p;
}

/* the delta of a point no variation names, between the two that it does (c1 and c2 their positions, d1 and d2 their
 * deltas) along one axis: as theirs where it lies beyond them, in proportion between */
static double untouchedDelta(double c, double c1, double c2, double d1, double d2)
{
	if (c1 == c2)
		return d1 == d2 ? d1 : 0;
	if (c1 > c2) {
		double t = c1;

		c1 = c2, c2 = t;
		t = d1, d1 = d2, d2 = t;
	}
	if (c <= c1)
		return d1;
	if (c >= c2)
		return d2;
	return d1 + (c - c1) * (d2 - d1) / (c2 - c1);
}

/* the deltas of each contour's points a variation does not name, from the named ones before and after them (gvar,
 * "Inferred deltas for un-referenced point numbers") */
static void inferDeltas(const double *x, const double *y, double *dx, double *dy, const char *touched, const int *ends,
			int contours, int points)
{
	for (int c = 0, start = 0; c < contours; c++) {
		int end = ends[c], first = -1, p1;

		if (end < start || end >= points)
			break;
		for (int i = start; i <= end && first < 0; i++)
			if (touched[i])
				first = i;
		if (first >= 0) {
			p1 = first;
			do {
				int p2 = p1;

				do
					p2 = p2 == end ? start : p2 + 1;
				while (!touched[p2]);
				for (int i = p1 == end ? start : p1 + 1; i != p2; i = i == end ? start : i + 1) {
					dx[i] = untouchedDelta(x[i], x[p1], x[p2], dx[p1], dx[p2]);
					dy[i] = untouchedDelta(y[i], y[p1], y[p2], dy[p1], dy[p2]);
				}
				p1 = p2;
			} while (p1 != first);
		}
		start = end + 1;
	}
}

/*
 * A glyph's points moved to the instance (gvar): total of them, its
 * outline's then the phantom points; ends the last point of each of its
 * contours, the deltas of the points a variation leaves out inferred
 * from them (NULL: a composite's, whose points are its components)
 */
static void varyPoints(W_FontFile *f, unsigned gid, double *x, double *y, int total, const int *ends, int contours)
{
	const Bytes *b = &f->b;
	size_t g = f->gvar, start, end, data, header, serialized, sharedTuples;
	int count, sharedCount = 0, *shared = NULL, axes = f->axisCount;
	double *ox, *oy, *dx, *dy, *xd, *yd;
	char *touched;

	if (f->coords == NULL || g == 0 || gid >= u16(b, g + 12) || (int)u16(b, g + 4) != axes || total <= 0)
		return;
	if (u16(b, g + 14) & 1) {
		start = (size_t)u32(b, g + 20 + 4 * (size_t)gid);
		end = (size_t)u32(b, g + 24 + 4 * (size_t)gid);
	} else {
		start = 2 * (size_t)u16(b, g + 20 + 2 * (size_t)gid);
		end = 2 * (size_t)u16(b, g + 22 + 2 * (size_t)gid);
	}
	if (end <= start)
		return;
	data = g + (size_t)u32(b, g + 16) + start;
	sharedTuples = g + (size_t)u32(b, g + 8);
	count = (int)u16(b, data);
	serialized = data + u16(b, data + 2);
	header = data + 4;
	if (count & SHARED_POINT_NUMBERS)
		serialized = readPoints(b, serialized, &shared, &sharedCount);
	ox = wmalloc(sizeof(double) * (size_t)total * 6);
	oy = ox + total, dx = oy + total, dy = dx + total, xd = dy + total, yd = xd + total;
	touched = wmalloc((size_t)total);
	memcpy(ox, x, sizeof(double) * (size_t)total);
	memcpy(oy, y, sizeof(double) * (size_t)total);
	for (int t = 0; t < (count & TUPLE_COUNT_MASK) && header < b->size; t++) {
		unsigned size = u16(b, header), index = u16(b, header + 2);
		double peak[MAX_AXES], from[MAX_AXES], to[MAX_AXES], scalar;
		size_t p = serialized;
		int *points = shared, n = sharedCount, own = 0;

		header += 4;
		serialized += size;
		for (int a = 0; a < axes; a++)
			peak[a] = (index & EMBEDDED_PEAK_TUPLE) ? f2dot14(b, header + 2 * (size_t)a)
			    : f2dot14(b, sharedTuples + 2 * ((size_t)(index & TUPLE_INDEX_MASK) * (size_t)axes + (size_t)a));
		if (index & EMBEDDED_PEAK_TUPLE)
			header += 2 * (size_t)axes;
		if (index & INTERMEDIATE_REGION) {
			for (int a = 0; a < axes; a++) {
				from[a] = f2dot14(b, header + 2 * (size_t)a);
				to[a] = f2dot14(b, header + 2 * (size_t)(axes + a));
			}
			header += 4 * (size_t)axes;
		}
		scalar = tupleScalar(f, peak, (index & INTERMEDIATE_REGION) ? from : NULL, to);
		if (scalar == 0)
			continue;
		if (index & PRIVATE_POINT_NUMBERS) {
			p = readPoints(b, p, &points, &n);
			own = 1;
		}
		if (points == NULL) {
			/* all the points */
			p = readDeltas(b, p, total, xd);
			readDeltas(b, p, total, yd);
			for (int i = 0; i < total; i++) {
				x[i] += scalar * xd[i];
				y[i] += scalar * yd[i];
			}
		} else {
			double *pxd = wmalloc(sizeof(double) * (size_t)n * 2), *pyd = pxd + n;

			p = readDeltas(b, p, n, pxd);
			readDeltas(b, p, n, pyd);
			memset(dx, 0, sizeof(double) * (size_t)total);
			memset(dy, 0, sizeof(double) * (size_t)total);
			memset(touched, 0, (size_t)total);
			for (int k = 0; k < n; k++)
				if (points[k] >= 0 && points[k] < total) {
					dx[points[k]] += pxd[k];
					dy[points[k]] += pyd[k];
					touched[points[k]] = 1;
				}
			if (ends)
				inferDeltas(ox, oy, dx, dy, touched, ends, contours, total - PHANTOM_POINTS);
			for (int i = 0; i < total; i++) {
				x[i] += scalar * dx[i];
				y[i] += scalar * dy[i];
			}
			wfree(pxd);
		}
		if (own)
			wfree(points);
	}
	wfree(shared);
	wfree(ox);
	wfree(touched);
}

/* the advance and left side bearing hmtx gives a glyph */
static unsigned hmtxAdvance(const W_FontFile *f, unsigned gid)
{
	return f->hmtx ? u16(&f->b, f->hmtx + 4 * (size_t)(gid < f->numHMetrics ? gid : f->numHMetrics - 1)) : 0;
}

static int hmtxBearing(const W_FontFile *f, unsigned gid)
{
	if (!f->hmtx)
		return 0;
	if (gid < f->numHMetrics)
		return s16(&f->b, f->hmtx + 4 * (size_t)gid + 2);
	return s16(&f->b, f->hmtx + 4 * (size_t)f->numHMetrics + 2 * (size_t)(gid - f->numHMetrics));
}

/* the phantom points of a glyph whose box starts at xMin, the variations put to them; their advance kept for
 * W_FontFileGlyphPath (the glyph asked for, not a component) */
static void setPhantoms(W_FontFile *f, unsigned gid, int xMin, double *x, double *y, int at)
{
	x[at] = xMin - hmtxBearing(f, gid);
	x[at + 1] = x[at] + hmtxAdvance(f, gid);
	x[at + 2] = x[at + 3] = 0;
	y[at] = y[at + 1] = y[at + 2] = y[at + 3] = 0;
}

static void keepPhantomAdvance(W_FontFile *f, const double *x, int at)
{
	if (f->depth == 1) {
		f->variedAdvance = x[at + 1] - x[at];
		f->haveVariedAdvance = True;
	}
}

/* an item variation store's delta (OpenType common table formats): of item inner of its data outer */
static double itemDelta(const W_FontFile *f, size_t store, unsigned outer, unsigned inner)
{
	const Bytes *b = &f->b;
	size_t regions = store + (size_t)u32(b, store + 2), item, rows;
	unsigned words, regionCount, longWords;
	double sum = 0;

	if (outer >= u16(b, store + 6))
		return 0;
	item = store + (size_t)u32(b, store + 8 + 4 * (size_t)outer);
	if (inner >= u16(b, item))
		return 0;
	words = u16(b, item + 2);
	longWords = words & 0x8000;
	words &= 0x7FFF;
	regionCount = u16(b, item + 4);
	if (words > regionCount)
		return 0;
	rows = item + 6 + 2 * (size_t)regionCount;
	rows += (size_t)inner * (longWords ? 4 * words + 2 * (regionCount - words) : 2 * words + (regionCount - words));
	for (unsigned r = 0; r < regionCount; r++) {
		unsigned region = u16(b, item + 6 + 2 * (size_t)r);
		double delta, peak[MAX_AXES], from[MAX_AXES], to[MAX_AXES];
		size_t at;

		if (r < words) {
			delta = longWords ? fixed1616(b, rows) * 65536.0 : s16(b, rows);
			rows += longWords ? 4 : 2;
		} else {
			delta = longWords ? s16(b, rows) : (signed char)u8(b, rows);
			rows += longWords ? 2 : 1;
		}
		if (delta == 0 || region >= u16(b, regions + 2) || (int)u16(b, regions) != f->axisCount)
			continue;
		at = regions + 4 + (size_t)region * (size_t)f->axisCount * 6;
		for (int a = 0; a < f->axisCount; a++) {
			from[a] = f2dot14(b, at + 6 * (size_t)a);
			peak[a] = f2dot14(b, at + 6 * (size_t)a + 2);
			to[a] = f2dot14(b, at + 6 * (size_t)a + 4);
		}
		sum += delta * tupleScalar(f, peak, from, to);
	}
	return sum;
}

/* how much HVAR moves a glyph's advance at the instance */
static double hvarDelta(const W_FontFile *f, unsigned gid)
{
	const Bytes *b = &f->b;
	size_t h = f->hvar, map = (size_t)u32(b, h + 8);
	unsigned outer = 0, inner = gid;

	if (map) {
		unsigned format = u8(b, h + map), entry = u8(b, h + map + 1);
		unsigned long count = format == 0 ? u16(b, h + map + 2) : u32(b, h + map + 2);
		size_t entries = h + map + (format == 0 ? 4 : 6);
		int size = (int)((entry >> 4) & 3) + 1, innerBits = (int)(entry & 0xF) + 1;
		unsigned long v;

		if (count == 0)
			return 0;
		v = offN(b, entries + (size_t)size * (gid < count ? gid : count - 1), size);
		outer = (unsigned)(v >> innerBits);
		inner = (unsigned)(v & ((1UL << innerBits) - 1));
	}
	return itemDelta(f, h + (size_t)u32(b, h + 4), outer, inner);
}

int W_FontFileAxes(W_FontFile *f, W_FontAxis *axes, int max)
{
	const Bytes *b = &f->b;
	size_t first, size;

	if (f->fvar == 0)
		return 0;
	first = f->fvar + u16(b, f->fvar + 4);
	size = u16(b, f->fvar + 10);
	for (int i = 0; i < f->axisCount && i < max; i++) {
		size_t rec = first + size * (size_t)i;

		axes[i].tag = (unsigned)u32(b, rec);
		axes[i].min = fixed1616(b, rec + 4);
		axes[i].def = fixed1616(b, rec + 8);
		axes[i].max = fixed1616(b, rec + 12);
	}
	return f->axisCount;
}

/* a normalized coordinate through avar's map of axis (piecewise linear between its pairs) */
static double avarMap(const W_FontFile *f, int axis, double n)
{
	const Bytes *b = &f->b;
	size_t p = f->avar + 8;
	unsigned count;

	if (f->avar == 0 || axis >= (int)u16(b, f->avar + 6))
		return n;
	for (int i = 0; i < axis; i++)
		p += 2 + 4 * (size_t)u16(b, p);
	count = u16(b, p);
	for (unsigned k = 1; k < count; k++) {
		double from0 = f2dot14(b, p + 2 + 4 * (size_t)(k - 1)), to0 = f2dot14(b, p + 4 + 4 * (size_t)(k - 1));
		double from1 = f2dot14(b, p + 2 + 4 * (size_t)k), to1 = f2dot14(b, p + 4 + 4 * (size_t)k);

		if (n <= from1)
			return from1 == from0 ? to1 : to0 + (n - from0) * (to1 - to0) / (from1 - from0);
	}
	return n;
}

W_FontFile *W_FontFileInstance(W_FontFile *f, const W_FontAxisValue *values, int count)
{
	W_FontAxis axes[MAX_AXES];
	W_FontFile *v;
	int n;

	if (f->type1 || !f->glyf || f->axisCount <= 0 || f->axisCount > MAX_AXES || (!f->gvar && !f->hvar))
		return NULL;
	n = W_FontFileAxes(f, axes, MAX_AXES);
	v = wmalloc(sizeof(W_FontFile));
	*v = *f;
	/* the bytes the font's, the path being built and the coordinates its own */
	v->map = NULL;
	v->mapSize = 0;
	v->owned = NULL;
	v->path = NULL;
	v->pathLen = v->pathCap = 0;
	v->layoutCache = NULL;
	v->serial = nextSerial();
	v->coords = wmalloc(sizeof(double) * (size_t)n);
	for (int i = 0; i < n; i++) {
		double value = axes[i].def, c = 0;

		for (int k = 0; k < count; k++)
			if (values[k].tag == axes[i].tag)
				value = fmin(fmax(values[k].value, axes[i].min), axes[i].max);
		/* normalized: -1 at the least, 0 at the default, 1 at the greatest; then as avar maps it, in F2Dot14 */
		if (value < axes[i].def && axes[i].def > axes[i].min)
			c = (value - axes[i].def) / (axes[i].def - axes[i].min);
		else if (value > axes[i].def && axes[i].max > axes[i].def)
			c = (value - axes[i].def) / (axes[i].max - axes[i].def);
		v->coords[i] = round(avarMap(f, i, c) * 16384.0) / 16384.0;
	}
	return v;
}

/* --- TrueType outlines -------------------------------------------------- */

static Bool glyphRange(W_FontFile *f, unsigned gid, size_t *start, size_t *len)
{
	size_t a, e;

	if (gid >= f->numGlyphs)
		return False;
	if (f->longLoca) {
		a = (size_t)u32(&f->b, f->loca + 4 * (size_t)gid);
		e = (size_t)u32(&f->b, f->loca + 4 * (size_t)gid + 4);
	} else {
		a = (size_t)u16(&f->b, f->loca + 2 * (size_t)gid) * 2;
		e = (size_t)u16(&f->b, f->loca + 2 * (size_t)gid + 2) * 2;
	}
	if (e < a || e > f->glyfLen)
		return False;
	*start = f->glyf + a;
	*len = e - a;
	return True;
}

static void glyfOutline(W_FontFile *f, Pen *pen, unsigned gid);

static void simpleGlyph(W_FontFile *f, Pen *pen, unsigned gid, size_t g, int contours)
{
	const Bytes *b = &f->b;
	size_t endPts = g + 10, p;
	int nPoints, i, c, start;
	unsigned char *flags;
	double *xs, *ys;
	long v;

	if (contours == 0)
		return;
	nPoints = (int)u16(b, endPts + 2 * (size_t)(contours - 1)) + 1;
	if (nPoints <= 0 || nPoints > 65536)
		return;
	p = endPts + 2 * (size_t)contours;
	p += 2 + u16(b, p);	/* instructions */
	flags = wmalloc((size_t)nPoints);
	xs = wmalloc(sizeof(double) * (size_t)(nPoints + PHANTOM_POINTS));
	ys = wmalloc(sizeof(double) * (size_t)(nPoints + PHANTOM_POINTS));
	for (i = 0; i < nPoints && p < b->size;) {
		unsigned fl = u8(b, p++), repeat = 0;

		if (fl & 8)
			repeat = u8(b, p++);
		flags[i++] = (unsigned char)fl;
		while (repeat-- > 0 && i < nPoints)
			flags[i++] = (unsigned char)fl;
	}
	for (v = 0, i = 0; i < nPoints; i++) {
		if (flags[i] & 2) {
			long d = (long)u8(b, p++);

			v += (flags[i] & 16) ? d : -d;
		} else if (!(flags[i] & 16)) {
			v += s16(b, p);
			p += 2;
		}
		xs[i] = (double)v;
	}
	for (v = 0, i = 0; i < nPoints; i++) {
		if (flags[i] & 4) {
			long d = (long)u8(b, p++);

			v += (flags[i] & 32) ? d : -d;
		} else if (!(flags[i] & 32)) {
			v += s16(b, p);
			p += 2;
		}
		ys[i] = (double)v;
	}
	if (p > b->size) {
		f->bad = True;
		goto done;
	}
	if (f->coords) {
		int *ends = wmalloc(sizeof(int) * (size_t)contours);

		for (c = 0; c < contours; c++)
			ends[c] = (int)u16(b, endPts + 2 * (size_t)c);
		setPhantoms(f, gid, s16(b, g + 2), xs, ys, nPoints);
		varyPoints(f, gid, xs, ys, nPoints + PHANTOM_POINTS, ends, contours);
		keepPhantomAdvance(f, xs, nPoints);
		wfree(ends);
	}
	for (start = 0, c = 0; c < contours; c++) {
		int end = (int)u16(b, endPts + 2 * (size_t)c), n, k, first;
		double sx, sy;

		if (end < start || end >= nPoints)
			break;
		n = end - start + 1;
		/* start on an on curve point, or between two off curve points */
		first = -1;
		for (k = 0; k < n; k++)
			if (flags[start + k] & 1) {
				first = k;
				break;
			}
		if (first < 0) {
			sx = (xs[start] + xs[end]) / 2;
			sy = (ys[start] + ys[end]) / 2;
			first = 0;
			moveTo(pen, sx, sy);
			for (k = 0; k < n; k++) {
				int i0 = start + k, i1 = start + (k + 1) % n;

				quadTo(pen, xs[i0], ys[i0], (xs[i0] + xs[i1]) / 2, (ys[i0] + ys[i1]) / 2);
			}
		} else {
			int i0 = start + first;
			double qx = 0, qy = 0;
			Bool haveQ = False;

			moveTo(pen, xs[i0], ys[i0]);
			sx = xs[i0];
			sy = ys[i0];
			for (k = 1; k <= n; k++) {
				int i1 = start + (first + k) % n;
				double x = xs[i1], y = ys[i1];

				if (flags[i1] & 1) {
					if (haveQ)
						quadTo(pen, qx, qy, x, y);
					else if (k < n)
						lineTo(pen, x, y);
					haveQ = False;
				} else {
					if (haveQ)
						quadTo(pen, qx, qy, (qx + x) / 2, (qy + y) / 2);
					qx = x;
					qy = y;
					haveQ = True;
				}
			}
			if (haveQ)
				quadTo(pen, qx, qy, sx, sy);
		}
		start = end + 1;
	}
done:
	wfree(flags);
	wfree(xs);
	wfree(ys);
}

/* a component of a composite glyph: the glyph, where it goes and how it is transformed */
typedef struct {
	unsigned flags, glyph;
	double dx, dy, a, b, c, d;
} Component;

static void compositeGlyph(W_FontFile *f, Pen *pen, unsigned gid, size_t g)
{
	const Bytes *b = &f->b;
	size_t p = g + 10;
	unsigned flags;
	Component *parts = NULL;
	int count = 0, capacity = 0;

	do {
		Component k = { 0, 0, 0, 0, 1, 0, 0, 1 };

		flags = k.flags = u16(b, p);
		k.glyph = u16(b, p + 2);
		p += 4;
		if (flags & 1) {	/* ARG_1_AND_2_ARE_WORDS */
			k.dx = (flags & 2) ? s16(b, p) : (double)u16(b, p);
			k.dy = (flags & 2) ? s16(b, p + 2) : (double)u16(b, p + 2);
			p += 4;
		} else {
			k.dx = (flags & 2) ? (double)(signed char)u8(b, p) : (double)u8(b, p);
			k.dy = (flags & 2) ? (double)(signed char)u8(b, p + 1) : (double)u8(b, p + 1);
			p += 2;
		}
		if (!(flags & 2))
			k.dx = k.dy = 0;	/* point matching: not supported, placed at the origin */
		if (flags & 8) {	/* WE_HAVE_A_SCALE */
			k.a = k.d = s16(b, p) / 16384.0;
			p += 2;
		} else if (flags & 0x40) {	/* X_AND_Y_SCALE */
			k.a = s16(b, p) / 16384.0;
			k.d = s16(b, p + 2) / 16384.0;
			p += 4;
		} else if (flags & 0x80) {	/* TWO_BY_TWO */
			k.a = s16(b, p) / 16384.0;
			k.b = s16(b, p + 2) / 16384.0;
			k.c = s16(b, p + 4) / 16384.0;
			k.d = s16(b, p + 6) / 16384.0;
			p += 8;
		}
		if (count == capacity) {
			capacity = capacity ? capacity * 2 : 8;
			parts = wrealloc(parts, sizeof(Component) * (size_t)capacity);
		}
		parts[count++] = k;
	} while ((flags & 0x20) && p < b->size);
	if (f->coords) {
		/* the components' offsets are the points that vary, then the phantom ones */
		double *x = wmalloc(sizeof(double) * (size_t)(count + PHANTOM_POINTS) * 2), *y = x + count + PHANTOM_POINTS;

		for (int i = 0; i < count; i++) {
			x[i] = parts[i].dx;
			y[i] = parts[i].dy;
		}
		setPhantoms(f, gid, s16(b, g + 2), x, y, count);
		varyPoints(f, gid, x, y, count + PHANTOM_POINTS, NULL, 0);
		keepPhantomAdvance(f, x, count);
		for (int i = 0; i < count; i++)
			if (parts[i].flags & 2) {
				parts[i].dx = x[i];
				parts[i].dy = y[i];
			}
		wfree(x);
	}
	for (int i = 0; i < count && !f->bad; i++) {
		Pen sub = *pen;
		const Component *k = &parts[i];

		/* compose the component transform with the current one */
		sub.m[0] = pen->m[0] * k->a + pen->m[2] * k->b;
		sub.m[1] = pen->m[1] * k->a + pen->m[3] * k->b;
		sub.m[2] = pen->m[0] * k->c + pen->m[2] * k->d;
		sub.m[3] = pen->m[1] * k->c + pen->m[3] * k->d;
		sub.m[4] = pen->m[0] * k->dx + pen->m[2] * k->dy + pen->m[4];
		sub.m[5] = pen->m[1] * k->dx + pen->m[3] * k->dy + pen->m[5];
		glyfOutline(f, &sub, k->glyph);
		pen->commands += sub.commands;
	}
	wfree(parts);
}

static void glyfOutline(W_FontFile *f, Pen *pen, unsigned gid)
{
	size_t g, len;
	int contours;

	if (++f->depth > 8 || !glyphRange(f, gid, &g, &len)) {
		f->depth--;
		return;
	}
	contours = len >= 10 ? s16(&f->b, g) : 0;
	if (contours > 0) {
		simpleGlyph(f, pen, gid, g, contours);
	} else if (contours < 0) {
		compositeGlyph(f, pen, gid, g);
	} else if (f->coords) {
		/* no outline: its advance may still vary */
		double x[PHANTOM_POINTS], y[PHANTOM_POINTS];

		setPhantoms(f, gid, len >= 10 ? s16(&f->b, g + 2) : 0, x, y, 0);
		varyPoints(f, gid, x, y, PHANTOM_POINTS, NULL, 0);
		keepPhantomAdvance(f, x, 0);
	}
	f->depth--;
}

/* --- CFF ---------------------------------------------------------------- */

static Index readIndex(const Bytes *b, size_t at)
{
	Index ix;

	memset(&ix, 0, sizeof(ix));
	ix.count = u16(b, at);
	if (ix.count == 0) {
		ix.end = at + 2;
		return ix;
	}
	ix.offSize = (int)u8(b, at + 2);
	if (ix.offSize < 1 || ix.offSize > 4) {
		ix.count = 0;
		ix.end = b->size;
		return ix;
	}
	ix.offsets = at + 3;
	ix.dataBase = ix.offsets + (size_t)(ix.count + 1) * (size_t)ix.offSize - 1;
	ix.end = ix.dataBase + offN(b, ix.offsets + (size_t)ix.count * (size_t)ix.offSize, ix.offSize);
	return ix;
}

static Bool indexItem(const Bytes *b, const Index *ix, unsigned i, size_t *start, size_t *len)
{
	unsigned long a, e;

	if (i >= ix->count)
		return False;
	a = offN(b, ix->offsets + (size_t)i * (size_t)ix->offSize, ix->offSize);
	e = offN(b, ix->offsets + (size_t)(i + 1) * (size_t)ix->offSize, ix->offSize);
	if (e < a || ix->dataBase + e > b->size)
		return False;
	*start = ix->dataBase + a;
	*len = e - a;
	return True;
}

typedef struct {
	double charStrings, privateSize, privateOffset, subrs, fdArray, fdSelect, charset, encoding;
	double fontMatrix, bbox[4];	/* the matrix's first term: the size of a unit, in ems */
	double defaultWidth, nominalWidth;
	int isCID, hasBBox;
} Dict;

static double readReal(const Bytes *b, size_t *p, size_t end)
{
	char buf[64];
	int n = 0, done = 0;

	while (!done && *p < end) {
		unsigned byte = u8(b, (*p)++), k;

		for (k = 0; k < 2 && !done; k++) {
			unsigned nib = k == 0 ? byte >> 4 : byte & 15;

			if (n > 60)
				break;
			if (nib <= 9)
				buf[n++] = (char)('0' + nib);
			else if (nib == 0xa)
				buf[n++] = '.';
			else if (nib == 0xb)
				buf[n++] = 'E';
			else if (nib == 0xc) {
				buf[n++] = 'E';
				buf[n++] = '-';
			} else if (nib == 0xe)
				buf[n++] = '-';
			else if (nib == 0xf)
				done = 1;
		}
	}
	buf[n] = 0;
	return strtod(buf, NULL);
}

static void readDict(const Bytes *b, size_t start, size_t len, Dict *dv)
{
	double stack[48];
	int sp = 0;
	size_t p = start, end = start + len;

	if (end > b->size)
		end = b->size;
	while (p < end) {
		unsigned b0 = u8(b, p);

		if (b0 <= 21) {
			unsigned op = b0;

			p++;
			if (b0 == 12)
				op = 1200 + u8(b, p++);
			switch (op) {
			case 5:	/* FontBBox */
				if (sp >= 4) {
					memcpy(dv->bbox, stack + sp - 4, sizeof(dv->bbox));
					dv->hasBBox = 1;
				}
				break;
			case 15:
				if (sp >= 1)
					dv->charset = stack[sp - 1];
				break;
			case 16:
				if (sp >= 1)
					dv->encoding = stack[sp - 1];
				break;
			case 17:
				if (sp >= 1)
					dv->charStrings = stack[sp - 1];
				break;
			case 20:
				if (sp >= 1)
					dv->defaultWidth = stack[sp - 1];
				break;
			case 21:
				if (sp >= 1)
					dv->nominalWidth = stack[sp - 1];
				break;
			case 1207:	/* FontMatrix */
				if (sp >= 6)
					dv->fontMatrix = stack[sp - 6];
				break;
			case 18:
				if (sp >= 2) {
					dv->privateSize = stack[sp - 2];
					dv->privateOffset = stack[sp - 1];
				}
				break;
			case 19:
				if (sp >= 1)
					dv->subrs = stack[sp - 1];
				break;
			case 1230:	/* ROS */
				dv->isCID = 1;
				break;
			case 1236:
				if (sp >= 1)
					dv->fdArray = stack[sp - 1];
				break;
			case 1237:
				if (sp >= 1)
					dv->fdSelect = stack[sp - 1];
				break;
			default:
				break;
			}
			sp = 0;
		} else {
			double v;

			if (b0 == 28) {
				v = (double)s16(b, p + 1);
				p += 3;
			} else if (b0 == 29) {
				unsigned long u = u32(b, p + 1);

				v = u >= 0x80000000UL ? (double)u - 4294967296.0 : (double)u;
				p += 5;
			} else if (b0 == 30) {
				p++;
				v = readReal(b, &p, end);
			} else if (b0 >= 32 && b0 <= 246) {
				v = (double)b0 - 139;
				p++;
			} else if (b0 >= 247 && b0 <= 250) {
				v = (double)((int)(b0 - 247) * 256 + (int)u8(b, p + 1) + 108);
				p += 2;
			} else if (b0 >= 251 && b0 <= 254) {
				v = (double)(-(int)(b0 - 251) * 256 - (int)u8(b, p + 1) - 108);
				p += 2;
			} else {
				return;	/* reserved byte: give up on this DICT */
			}
			if (sp < 48)
				stack[sp++] = v;
		}
	}
}

/* what font dict fd keeps in its Private DICT: local subroutines (0 if none) and widths */
static void readPrivate(W_FontFile *f, size_t base, const Dict *dv, unsigned fd)
{
	const Bytes *b = &f->b;
	Dict pv;
	size_t priv;

	if (dv->privateSize <= 0 || dv->privateOffset <= 0)
		return;
	priv = base + (size_t)dv->privateOffset;
	memset(&pv, 0, sizeof(pv));
	readDict(b, priv, (size_t)dv->privateSize, &pv);
	f->localSubrs[fd] = pv.subrs > 0 ? priv + (size_t)pv.subrs : 0;
	f->defaultWidth[fd] = pv.defaultWidth;
	f->nominalWidth[fd] = pv.nominalWidth;
}

static Bool openCFF(W_FontFile *f, size_t cff)
{
	const Bytes *b = &f->b;
	Index nameIx, topIx, stringIx;
	size_t topStart, topLen;
	Dict dv;

	f->cff = cff;
	nameIx = readIndex(b, cff + u8(b, cff + 2));
	topIx = readIndex(b, nameIx.end);
	stringIx = readIndex(b, topIx.end);
	f->strings = topIx.end;
	f->globalSubrs = stringIx.end;
	memset(&dv, 0, sizeof(dv));
	if (!indexItem(b, &topIx, 0, &topStart, &topLen))
		return False;
	readDict(b, topStart, topLen, &dv);
	if (dv.charStrings <= 0)
		return False;
	f->charStrings = cff + (size_t)dv.charStrings;
	f->charset = (unsigned long)dv.charset;
	f->encoding = (unsigned long)dv.encoding;
	f->hasCFF = 1;
	if (!f->unitsPerEm)	/* a bare CFF font: its size from its matrix */
		f->unitsPerEm = dv.fontMatrix > 0 ? (unsigned)lround(1 / dv.fontMatrix) : CFF_UNITS_PER_EM;
	if (!f->numGlyphs)
		f->numGlyphs = readIndex(b, f->charStrings).count;
	if (dv.hasBBox && !f->ascender && !f->descender) {
		f->ascender = (int)lround(dv.bbox[3]);
		f->descender = (int)lround(dv.bbox[1]);
	}
	if (dv.isCID && dv.fdArray > 0 && dv.fdSelect > 0) {
		Index fds = readIndex(b, cff + (size_t)dv.fdArray);
		unsigned i;

		f->isCID = 1;
		f->fdSelect = cff + (size_t)dv.fdSelect;
		f->fdSelectFormat = (int)u8(b, f->fdSelect);
		for (i = 0; i < fds.count && i < MAX_FDS; i++) {
			size_t s, l;
			Dict fd;

			memset(&fd, 0, sizeof(fd));
			if (indexItem(b, &fds, i, &s, &l)) {
				readDict(b, s, l, &fd);
				readPrivate(f, cff, &fd, i);
			}
		}
	} else {
		readPrivate(f, cff, &dv, 0);
	}
	return True;
}

static unsigned fdOfGlyph(W_FontFile *f, unsigned gid)
{
	const Bytes *b = &f->b;

	if (!f->isCID)
		return 0;
	if (f->fdSelectFormat == 0)
		return u8(b, f->fdSelect + 1 + gid);
	if (f->fdSelectFormat == 3) {
		unsigned n = u16(b, f->fdSelect + 1), lo = 0, hi = n;

		/* ranges sorted by first glyph; binary search */
		while (lo < hi) {
			unsigned mid = (lo + hi) / 2;
			size_t r = f->fdSelect + 3 + 3 * (size_t)mid;
			unsigned first = u16(b, r), next = u16(b, r + 3);

			if (gid < first)
				hi = mid;
			else if (gid >= next)
				lo = mid + 1;
			else
				return u8(b, r + 2);
		}
	}
	return 0;
}

typedef struct {
	W_FontFile *f;
	Pen *pen;
	size_t localSubrs;
	double stack[48];
	int sp, nStems, haveWidth, depth, ended, open;
	int hasWidth;		/* the charstring began with a width */
	double width;		/* that width, from nominalWidthX */
} T2;

static int subrBias(unsigned count)
{
	return count < 1240 ? 107 : count < 33900 ? 1131 : 32768;
}

/* the width the charstring begins with, taken off the stack */
static void takeWidth(T2 *t)
{
	t->hasWidth = 1;
	t->width = t->stack[0];
	memmove(t->stack, t->stack + 1, sizeof(double) * (size_t)(t->sp - 1));
	t->sp--;
}

static void stems(T2 *t)
{
	if (!t->haveWidth && t->sp % 2 == 1)
		takeWidth(t);
	t->haveWidth = 1;
	t->nStems += t->sp / 2;
	t->sp = 0;
}

static void dropWidth(T2 *t, int expected)
{
	if (!t->haveWidth && t->sp > expected)
		takeWidth(t);
	t->haveWidth = 1;
}

static void accented(T2 *t, double adx, double ady, int base, int accent);

static void t2MoveTo(T2 *t, double x, double y)
{
	moveTo(t->pen, x, y);
	t->open = 1;
}

static void runCharString(T2 *t, size_t start, size_t len);

static void callSubr(T2 *t, size_t indexAt)
{
	const Bytes *b = &t->f->b;
	Index ix = readIndex(b, indexAt);
	size_t s, l;
	int i;

	if (t->sp < 1 || t->depth >= 10) {
		t->f->bad = True;
		return;
	}
	i = (int)t->stack[--t->sp] + subrBias(ix.count);
	if (i < 0 || !indexItem(b, &ix, (unsigned)i, &s, &l)) {
		t->f->bad = True;
		return;
	}
	t->depth++;
	runCharString(t, s, l);
	t->depth--;
}

static void runCharString(T2 *t, size_t start, size_t len)
{
	const Bytes *b = &t->f->b;
	Pen *o = t->pen;
	size_t p = start, end = start + len;
	double *s = t->stack;
	int i;

	while (p < end && !t->ended && !t->f->bad) {
		unsigned b0 = u8(b, p++);

		if (b0 >= 32 || b0 == 28) {
			double v;

			if (b0 == 28) {
				v = (double)s16(b, p);
				p += 2;
			} else if (b0 <= 246) {
				v = (double)b0 - 139;
			} else if (b0 <= 250) {
				v = (double)((int)(b0 - 247) * 256 + (int)u8(b, p++) + 108);
			} else if (b0 <= 254) {
				v = (double)(-(int)(b0 - 251) * 256 - (int)u8(b, p++) - 108);
			} else {
				unsigned long u = u32(b, p);

				p += 4;
				v = (u >= 0x80000000UL ? (double)u - 4294967296.0 : (double)u) / 65536.0;
			}
			if (t->sp >= 48) {
				t->f->bad = True;
				return;
			}
			s[t->sp++] = v;
			continue;
		}
		switch (b0) {
		case 1:
		case 3:
		case 18:
		case 23:	/* stems */
			stems(t);
			break;
		case 19:
		case 20:	/* hintmask, cntrmask */
			stems(t);
			p += (size_t)(t->nStems + 7) / 8;
			break;
		case 21:
			dropWidth(t, 2);
			t2MoveTo(t, o->cx + s[0], o->cy + s[1]);
			t->sp = 0;
			break;
		case 22:
			dropWidth(t, 1);
			t2MoveTo(t, o->cx + s[0], o->cy);
			t->sp = 0;
			break;
		case 4:
			dropWidth(t, 1);
			t2MoveTo(t, o->cx, o->cy + s[0]);
			t->sp = 0;
			break;
		case 5:
			for (i = 0; i + 1 < t->sp; i += 2)
				lineTo(o, o->cx + s[i], o->cy + s[i + 1]);
			t->sp = 0;
			break;
		case 6:
		case 7:
			for (i = 0; i < t->sp; i++) {
				if ((i % 2 == 0) == (b0 == 6))
					lineTo(o, o->cx + s[i], o->cy);
				else
					lineTo(o, o->cx, o->cy + s[i]);
			}
			t->sp = 0;
			break;
		case 8:
			for (i = 0; i + 5 < t->sp; i += 6) {
				double x1 = o->cx + s[i], y1 = o->cy + s[i + 1];
				double x2 = x1 + s[i + 2], y2 = y1 + s[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + s[i + 4], y2 + s[i + 5]);
			}
			t->sp = 0;
			break;
		case 24:
			for (i = 0; i + 5 < t->sp - 2; i += 6) {
				double x1 = o->cx + s[i], y1 = o->cy + s[i + 1];
				double x2 = x1 + s[i + 2], y2 = y1 + s[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + s[i + 4], y2 + s[i + 5]);
			}
			if (i + 1 < t->sp)
				lineTo(o, o->cx + s[i], o->cy + s[i + 1]);
			t->sp = 0;
			break;
		case 25:
			for (i = 0; i + 1 < t->sp - 6; i += 2)
				lineTo(o, o->cx + s[i], o->cy + s[i + 1]);
			if (i + 5 < t->sp) {
				double x1 = o->cx + s[i], y1 = o->cy + s[i + 1];
				double x2 = x1 + s[i + 2], y2 = y1 + s[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + s[i + 4], y2 + s[i + 5]);
			}
			t->sp = 0;
			break;
		case 26: {
			double dx1 = 0;

			i = 0;
			if (t->sp % 2 == 1)
				dx1 = s[i++];
			for (; i + 3 < t->sp; i += 4) {
				double x1 = o->cx + dx1, y1 = o->cy + s[i];
				double x2 = x1 + s[i + 1], y2 = y1 + s[i + 2];

				curveTo(o, x1, y1, x2, y2, x2, y2 + s[i + 3]);
				dx1 = 0;
			}
			t->sp = 0;
			break;
		}
		case 27: {
			double dy1 = 0;

			i = 0;
			if (t->sp % 2 == 1)
				dy1 = s[i++];
			for (; i + 3 < t->sp; i += 4) {
				double x1 = o->cx + s[i], y1 = o->cy + dy1;
				double x2 = x1 + s[i + 1], y2 = y1 + s[i + 2];

				curveTo(o, x1, y1, x2, y2, x2 + s[i + 3], y2);
				dy1 = 0;
			}
			t->sp = 0;
			break;
		}
		case 30:
		case 31: {
			int vertical = b0 == 30;

			for (i = 0; i + 3 < t->sp; i += 4) {
				int last = (t->sp - i == 5);
				double fl = last ? s[i + 4] : 0, x1, y1, x2, y2, x3, y3;

				if (vertical) {
					x1 = o->cx;
					y1 = o->cy + s[i];
					x2 = x1 + s[i + 1];
					y2 = y1 + s[i + 2];
					x3 = x2 + s[i + 3];
					y3 = y2 + fl;
				} else {
					x1 = o->cx + s[i];
					y1 = o->cy;
					x2 = x1 + s[i + 1];
					y2 = y1 + s[i + 2];
					x3 = x2 + fl;
					y3 = y2 + s[i + 3];
				}
				curveTo(o, x1, y1, x2, y2, x3, y3);
				vertical = !vertical;
				if (last)
					i++;
			}
			t->sp = 0;
			break;
		}
		case 10:
			if (t->localSubrs)
				callSubr(t, t->localSubrs);
			else
				t->f->bad = True;
			break;
		case 29:
			callSubr(t, t->f->globalSubrs);
			break;
		case 11:
			return;
		case 14:	/* endchar; with four arguments, the seac of Type 1: an accented character */
			if (!t->haveWidth && (t->sp == 1 || t->sp == SEAC_ARGUMENTS + 1))
				takeWidth(t);
			t->haveWidth = 1;
			if (t->sp == SEAC_ARGUMENTS)
				accented(t, s[0], s[1], (int)s[2], (int)s[3]);
			t->ended = 1;
			t->sp = 0;
			break;
		case 12: {
			unsigned op = u8(b, p++);
			double x0 = o->cx, y0 = o->cy;

			if (t->sp < 7) {
				t->sp = 0;
				break;
			}
			switch (op) {
			case 35:	/* flex */
				if (t->sp < 12)
					break;
				curveTo(o, x0 + s[0], y0 + s[1], x0 + s[0] + s[2], y0 + s[1] + s[3],
					x0 + s[0] + s[2] + s[4], y0 + s[1] + s[3] + s[5]);
				x0 = o->cx;
				y0 = o->cy;
				curveTo(o, x0 + s[6], y0 + s[7], x0 + s[6] + s[8], y0 + s[7] + s[9],
					x0 + s[6] + s[8] + s[10], y0 + s[7] + s[9] + s[11]);
				break;
			case 34: {	/* hflex */
				double y = y0;

				curveTo(o, x0 + s[0], y, x0 + s[0] + s[1], y + s[2], x0 + s[0] + s[1] + s[3], y + s[2]);
				x0 = o->cx;
				curveTo(o, x0 + s[4], o->cy, x0 + s[4] + s[5], y, x0 + s[4] + s[5] + s[6], y);
				break;
			}
			case 36: {	/* hflex1 */
				double x1 = x0 + s[0], y1 = y0 + s[1], x2 = x1 + s[2], y2 = y1 + s[3];
				double x3 = x2 + s[4], x4 = x3 + s[5], x5 = x4 + s[6], y5 = y2 + s[7];

				if (t->sp < 9)
					break;
				curveTo(o, x1, y1, x2, y2, x3, y2);
				curveTo(o, x4, y2, x5, y5, x5 + s[8], y0);
				break;
			}
			case 37: {	/* flex1 */
				double x1 = x0 + s[0], y1 = y0 + s[1], x2 = x1 + s[2], y2 = y1 + s[3];
				double x3 = x2 + s[4], y3 = y2 + s[5], x4 = x3 + s[6], y4 = y3 + s[7];
				double x5 = x4 + s[8], y5 = y4 + s[9], dx = x5 - x0, dy = y5 - y0;

				if (t->sp < 11)
					break;
				curveTo(o, x1, y1, x2, y2, x3, y3);
				if (fabs(dx) > fabs(dy))
					curveTo(o, x4, y4, x5, y5, x5 + s[10], y0);
				else
					curveTo(o, x4, y4, x5, y5, x0, y5 + s[10]);
				break;
			}
			default:
				break;	/* arithmetic operators: not used by fonts in practice */
			}
			t->sp = 0;
			break;
		}
		default:
			t->sp = 0;
			break;
		}
	}
}

static void cffOutline(W_FontFile *f, Pen *pen, unsigned gid)
{
	Index cs = readIndex(&f->b, f->charStrings);
	unsigned fd = fdOfGlyph(f, gid);
	size_t s, l;
	T2 t;

	if (fd >= MAX_FDS || !indexItem(&f->b, &cs, gid, &s, &l))
		return;
	memset(&t, 0, sizeof(t));
	t.f = f;
	t.pen = pen;
	t.localSubrs = f->localSubrs[fd];
	runCharString(&t, s, l);
	f->width = t.hasWidth ? f->nominalWidth[fd] + t.width : f->defaultWidth[fd];
}

static unsigned charsetGlyph(W_FontFile *f, unsigned sid);

/* the glyph a StandardEncoding code names, as seac gives its parts; 0: none */
static unsigned standardGlyph(W_FontFile *f, int code)
{
	if (code < 0 || code >= W_ENCODING_CODES || W_CFFStandardEncoding[code] == 0)
		return 0;
	return charsetGlyph(f, W_CFFStandardEncoding[code]);
}

/* the glyph drawn with the pen moved by (dx, dy) glyph units */
static void componentAt(W_FontFile *f, Pen *pen, unsigned gid, double dx, double dy)
{
	double e = pen->m[4], g = pen->m[5], width = f->width;

	pen->m[4] += pen->m[0] * dx + pen->m[2] * dy;
	pen->m[5] += pen->m[1] * dx + pen->m[3] * dy;
	pen->cx = pen->cy = 0;
	cffOutline(f, pen, gid);
	pen->m[4] = e;
	pen->m[5] = g;
	f->width = width;
}

/* seac: the base character, then the accent at (adx, ady), both by their StandardEncoding codes */
static void accented(T2 *t, double adx, double ady, int base, int accent)
{
	W_FontFile *f = t->f;
	unsigned baseGlyph = standardGlyph(f, base), accentGlyph = standardGlyph(f, accent);

	if (f->depth > 0 || baseGlyph == 0 || accentGlyph == 0)
		return;		/* a part that is itself accented, or a part the font lacks */
	f->depth++;
	componentAt(f, t->pen, baseGlyph, 0, 0);
	componentAt(f, t->pen, accentGlyph, adx, ady);
	f->depth--;
}

/* --- CFF charsets, names and encodings ---------------------------------- */

/* the string of a string id: a standard one, or the font's own; NULL if out of range */
static const char *cffString(W_FontFile *f, unsigned sid, size_t *length)
{
	Index ix;
	size_t start;

	if (sid < W_CFF_STANDARD_STRINGS) {
		*length = strlen(W_CFFStandardStrings[sid]);
		return W_CFFStandardStrings[sid];
	}
	ix = readIndex(&f->b, f->strings);
	if (!indexItem(&f->b, &ix, sid - W_CFF_STANDARD_STRINGS, &start, length))
		return NULL;
	return (const char *)f->b.data + start;
}

/* the string id of a name, standard or the font's own; 0 when the font has no such string */
static unsigned cffStringId(W_FontFile *f, const char *name)
{
	size_t length = strlen(name), start, len;
	Index ix;

	for (unsigned i = 1; i < W_CFF_STANDARD_STRINGS; i++)
		if (strcmp(W_CFFStandardStrings[i], name) == 0)
			return i;
	ix = readIndex(&f->b, f->strings);
	for (unsigned i = 0; i < ix.count; i++)
		if (indexItem(&f->b, &ix, i, &start, &len) && len == length && memcmp(f->b.data + start, name, len) == 0)
			return W_CFF_STANDARD_STRINGS + i;
	return 0;
}

/*
 * The glyph the charset gives sid (a string id, or a CID in a CID-keyed
 * font); 0 when none. Glyph 0 is .notdef and has no entry. The
 * predefined ISOAdobe charset gives glyph n string id n; the Expert ones
 * are not read (no embedded font uses them in practice).
 */
static unsigned charsetGlyph(W_FontFile *f, unsigned sid)
{
	const Bytes *b = &f->b;
	size_t p;
	unsigned format, gid = 1;

	if (sid == 0)
		return 0;
	if (f->charset == CFF_CHARSET_ISO_ADOBE)
		return sid < CFF_ISO_ADOBE_GLYPHS && sid < f->numGlyphs ? sid : 0;
	if (f->charset <= CFF_CHARSET_EXPERT_SUBSET)
		return 0;
	p = f->cff + f->charset;
	format = u8(b, p++);
	while (gid < f->numGlyphs && p < b->size) {
		if (format == 0) {
			if (u16(b, p) == sid)
				return gid;
			p += 2;
			gid++;
		} else if (format == 1 || format == 2) {
			unsigned first = u16(b, p), left = format == 1 ? u8(b, p + 2) : u16(b, p + 2);

			if (sid >= first && sid <= first + left)
				return gid + (sid - first) < f->numGlyphs ? gid + (sid - first) : 0;
			gid += left + 1;
			p += format == 1 ? 3 : 4;
		} else {
			return 0;
		}
	}
	return 0;
}

/* the string id (or CID) the charset gives a glyph; 0: none */
static unsigned charsetEntry(W_FontFile *f, unsigned gid)
{
	const Bytes *b = &f->b;
	size_t p;
	unsigned format, g = 1;

	if (gid == 0 || gid >= f->numGlyphs)
		return 0;
	if (f->charset == CFF_CHARSET_ISO_ADOBE)
		return gid < CFF_ISO_ADOBE_GLYPHS ? gid : 0;
	if (f->charset <= CFF_CHARSET_EXPERT_SUBSET)
		return 0;
	p = f->cff + f->charset;
	format = u8(b, p++);
	while (g < f->numGlyphs && p < b->size) {
		if (format == 0) {
			if (g == gid)
				return u16(b, p);
			p += 2;
			g++;
		} else if (format == 1 || format == 2) {
			unsigned first = u16(b, p), left = format == 1 ? u8(b, p + 2) : u16(b, p + 2);

			if (gid <= g + left)
				return first + (gid - g);
			g += left + 1;
			p += format == 1 ? 3 : 4;
		} else {
			return 0;
		}
	}
	return 0;
}

/* the glyphs of a CFF font's own encoding: code to glyph, 0 for none; 0 when it has none */
static int cffEncoding(W_FontFile *f, unsigned glyphs[W_ENCODING_CODES])
{
	const Bytes *b = &f->b;
	unsigned format, gid = 1;
	size_t p;

	memset(glyphs, 0, sizeof(unsigned) * W_ENCODING_CODES);
	if (f->isCID)
		return 0;
	if (f->encoding == CFF_ENCODING_STANDARD) {
		for (int code = 0; code < W_ENCODING_CODES; code++)
			glyphs[code] = standardGlyph(f, code);
		return 1;
	}
	if (f->encoding == CFF_ENCODING_EXPERT)
		return 0;
	p = f->cff + f->encoding;
	format = u8(b, p++);
	if ((format & CFF_ENCODING_FORMAT) == 0) {
		unsigned count = u8(b, p++);

		for (unsigned i = 0; i < count && gid < f->numGlyphs; i++, gid++)
			glyphs[u8(b, p++)] = gid;
	} else if ((format & CFF_ENCODING_FORMAT) == 1) {
		unsigned ranges = u8(b, p++);

		for (unsigned i = 0; i < ranges; i++, p += 2) {
			unsigned first = u8(b, p), left = u8(b, p + 1);

			for (unsigned code = first; code <= first + left && code < W_ENCODING_CODES && gid < f->numGlyphs;
			     code++, gid++)
				glyphs[code] = gid;
		}
	} else {
		return 0;
	}
	if (format & CFF_ENCODING_SUPPLEMENTS) {
		/* more codes for glyphs already encoded, by their string ids */
		unsigned count = u8(b, p++);

		for (unsigned i = 0; i < count; i++, p += 3)
			glyphs[u8(b, p)] = charsetGlyph(f, u16(b, p + 1));
	}
	return 1;
}

/* --- cmap --------------------------------------------------------------- */

static void chooseCmap(W_FontFile *f, size_t cmap)
{
	const Bytes *b = &f->b;
	unsigned n = u16(b, cmap + 2), i;
	size_t best4 = 0, best12 = 0;

	for (i = 0; i < n; i++) {
		size_t rec = cmap + 4 + 8 * (size_t)i;
		unsigned platform = u16(b, rec), encoding = u16(b, rec + 2);
		size_t sub = cmap + (size_t)u32(b, rec + 4);
		unsigned format = u16(b, sub);

		if (platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10))) {
			if (format == 12 && !best12)
				best12 = sub;
			else if (format == 4 && !best4)
				best4 = sub;
		}
	}
	f->cmapSub = best12 ? best12 : best4;
	f->cmapFormat = best12 ? 12 : best4 ? 4 : 0;
}

/* the glyph of a code in the cmap subtable at sub; 0: none */
static unsigned cmapLookup(W_FontFile *f, size_t sub, unsigned cp)
{
	const Bytes *b = &f->b;
	unsigned format = u16(b, sub);

	if (format == 0)
		return cp < W_ENCODING_CODES ? u8(b, sub + CMAP_FORMAT0_GLYPHS + cp) : 0;
	if (format == 6) {
		unsigned first = u16(b, sub + 6), count = u16(b, sub + 8);

		return cp >= first && cp - first < count ? u16(b, sub + 10 + 2 * (size_t)(cp - first)) : 0;
	}
	if (format == 12) {
		unsigned long lo = 0, hi = u32(b, sub + 12);

		while (lo < hi) {
			unsigned long mid = (lo + hi) / 2;
			size_t rec = sub + 16 + 12 * (size_t)mid;
			unsigned long start = u32(b, rec), end = u32(b, rec + 4);

			if (cp < start)
				hi = mid;
			else if (cp > end)
				lo = mid + 1;
			else {
				unsigned long g = u32(b, rec + 8) + (cp - start);

				return g < f->numGlyphs ? (unsigned)g : 0;
			}
		}
		return 0;
	}
	if (format == 4 && cp <= 0xFFFF) {
		unsigned segX2 = u16(b, sub + 6), lo = 0, hi = segX2 / 2;
		size_t ends = sub + 14, starts = ends + segX2 + 2, deltas = starts + segX2, ranges = deltas + segX2;

		while (lo < hi) {
			unsigned seg = (lo + hi) / 2, end = u16(b, ends + 2 * seg), start = u16(b, starts + 2 * seg);

			if (cp > end) {
				lo = seg + 1;
			} else if (cp < start) {
				hi = seg;
			} else {
				unsigned delta = u16(b, deltas + 2 * seg), range = u16(b, ranges + 2 * seg), g;

				if (range == 0)
					return (cp + delta) & 0xFFFF;
				g = u16(b, ranges + 2 * seg + range + 2 * (cp - start));
				return g ? (g + delta) & 0xFFFF : 0;
			}
		}
	}
	return 0;
}

unsigned W_FontFileGlyphIndex(W_FontFile *f, unsigned cp)
{
	unsigned slot = cp % GLYPH_CACHE, g;

	if (cp != UINT_MAX && f->glyphCache[slot].key == cp + 1)
		return f->glyphCache[slot].glyph;
	g = f->cmapFormat ? cmapLookup(f, f->cmapSub, cp) : 0;
	g = g < f->numGlyphs ? g : 0;
	if (cp != UINT_MAX) {
		f->glyphCache[slot].key = cp + 1;
		f->glyphCache[slot].glyph = g;
	}
	return g;
}

int W_FontFileCmapGlyph(W_FontFile *f, unsigned platform, unsigned encoding, unsigned code, unsigned *glyph)
{
	const Bytes *b = &f->b;
	unsigned n;

	*glyph = 0;
	if (!f->cmap)
		return 0;
	n = u16(b, f->cmap + 2);
	for (unsigned i = 0; i < n; i++) {
		size_t rec = f->cmap + 4 + 8 * (size_t)i;

		if (u16(b, rec) == platform && u16(b, rec + 2) == encoding) {
			unsigned g = cmapLookup(f, f->cmap + (size_t)u32(b, rec + 4), code);

			*glyph = g < f->numGlyphs ? g : 0;
			return 1;
		}
	}
	return 0;
}

/* --- color bitmaps (CBLC / CBDT) --------------------------------------------- */

static int s8(const Bytes *b, size_t off)
{
	unsigned v = u8(b, off);

	return v > 127 ? (int)v - 256 : (int)v;
}

/* the strike (bitmap size record) to use for gid: the smallest one at least
 * pixelSize, else the largest; 0 if no strike has the glyph */
static size_t chooseStrike(W_FontFile *f, unsigned gid, int pixelSize)
{
	const Bytes *b = &f->b;
	unsigned n = u32(b, f->cblc + 4), i;
	size_t best = 0;
	int bestPpem = 0;

	if (n > 64)
		n = 64;
	for (i = 0; i < n; i++) {
		size_t s = f->cblc + 8 + 48 * (size_t)i;
		int ppem = (int)u8(b, s + 45);

		if (gid < u16(b, s + 40) || gid > u16(b, s + 42) || ppem == 0)
			continue;
		if (best == 0 || (bestPpem < pixelSize ? ppem > bestPpem : (ppem >= pixelSize && ppem < bestPpem))) {
			best = s;
			bestPpem = ppem;
		}
	}
	return best;
}

const unsigned char *W_FontFileColorGlyph(W_FontFile *f, unsigned gid, int pixelSize, size_t *length,
					  W_ColorGlyphMetrics *m)
{
	const Bytes *b = &f->b;
	size_t strike, array, sub, metrics = 0, at, data, end;
	unsigned nSub, j, first = 0, last = 0, indexFormat = 0, imageFormat = 0, imageOffset = 0;
	unsigned long off0 = 0, off1 = 0;

	if (!f->cblc || (strike = chooseStrike(f, gid, pixelSize)) == 0)
		return NULL;
	array = f->cblc + u32(b, strike);
	nSub = u32(b, strike + 8);
	for (j = 0, sub = 0; j < nSub && j < 4096; j++) {
		size_t e = array + 8 * (size_t)j;

		first = u16(b, e);
		last = u16(b, e + 2);
		if (gid >= first && gid <= last) {
			sub = array + u32(b, e + 4);
			break;
		}
	}
	if (sub == 0)
		return NULL;
	indexFormat = u16(b, sub);
	imageFormat = u16(b, sub + 2);
	imageOffset = u32(b, sub + 4);
	at = sub + 8;
	switch (indexFormat) {
	case 1:	/* 32 bit offsets */
		off0 = u32(b, at + 4 * (size_t)(gid - first));
		off1 = u32(b, at + 4 * (size_t)(gid - first + 1));
		break;
	case 3:	/* 16 bit offsets */
		off0 = u16(b, at + 2 * (size_t)(gid - first));
		off1 = u16(b, at + 2 * (size_t)(gid - first + 1));
		break;
	case 2:	/* constant size, metrics here */
		off0 = (unsigned long)u32(b, at) * (gid - first);
		off1 = off0 + u32(b, at);
		metrics = at + 4;
		break;
	case 4: {	/* sparse glyph ids with offsets */
		unsigned n = u32(b, at), k;

		for (k = 0; k < n && k < 65536; k++)
			if (u16(b, at + 4 + 4 * (size_t)k) == gid) {
				off0 = u16(b, at + 4 + 4 * (size_t)k + 2);
				off1 = u16(b, at + 4 + 4 * (size_t)(k + 1) + 2);
				break;
			}
		break;
	}
	case 5: {	/* sparse glyph ids, constant size */
		unsigned size = u32(b, at), n = u32(b, at + 12), k;

		metrics = at + 4;
		for (k = 0; k < n && k < 65536; k++)
			if (u16(b, at + 16 + 2 * (size_t)k) == gid) {
				off0 = (unsigned long)size * k;
				off1 = off0 + size;
				break;
			}
		break;
	}
	default:
		return NULL;
	}
	if (off1 <= off0)
		return NULL;
	data = f->cbdt + imageOffset + off0;
	end = f->cbdt + imageOffset + off1;
	m->ppem = (int)u8(b, strike + 45);
	switch (imageFormat) {
	case 17:	/* small metrics, PNG */
		m->bearingX = s8(b, data + 2);
		m->bearingY = s8(b, data + 3);
		m->advance = (int)u8(b, data + 4);
		*length = u32(b, data + 5);
		data += 9;
		break;
	case 18:	/* big metrics, PNG */
		m->bearingX = s8(b, data + 2);
		m->bearingY = s8(b, data + 3);
		m->advance = (int)u8(b, data + 4);
		*length = u32(b, data + 8);
		data += 12;
		break;
	case 19:	/* metrics in CBLC, PNG */
		if (metrics == 0)
			return NULL;
		m->bearingX = s8(b, metrics + 2);
		m->bearingY = s8(b, metrics + 3);
		m->advance = (int)u8(b, metrics + 4);
		*length = u32(b, data);
		data += 4;
		break;
	default:
		return NULL;
	}
	if (*length == 0 || data + *length > end || data + *length > b->size ||
	    data + *length > f->cbdt + f->cbdtLen)
		return NULL;
	return b->data + data;
}

/* --- the font ----------------------------------------------------------- */

/*
 * The face's tables read. An installed font must have what text layout
 * needs (cmap, hhea, hmtx); an embedded one may lack them, as fonts
 * subset into documents often do.
 */
static Bool openSfnt(W_FontFile *f, int faceIndex, Bool embedded)
{
	size_t dir, head, hhea, maxp, glyfLen = 0, cffLen = 0;

	dir = faceOffset(&f->b, faceIndex);
	if (dir == (size_t)-1 || dir >= f->b.size)
		return False;
	head = findTable(&f->b, dir, "head", NULL);
	hhea = findTable(&f->b, dir, "hhea", NULL);
	maxp = findTable(&f->b, dir, "maxp", NULL);
	f->cmap = findTable(&f->b, dir, "cmap", NULL);
	f->hmtx = findTable(&f->b, dir, "hmtx", NULL);
	f->post = findTable(&f->b, dir, "post", &f->postLen);
	f->os2 = findTable(&f->b, dir, "OS/2", &f->os2Len);
	if (!head || !maxp || (!embedded && (!hhea || !f->cmap || !f->hmtx)))
		return False;
	f->unitsPerEm = u16(&f->b, head + 18);
	f->longLoca = s16(&f->b, head + 50) == 1;
	if (hhea) {
		f->ascender = s16(&f->b, hhea + 4);
		f->descender = s16(&f->b, hhea + 6);
		f->lineGap = s16(&f->b, hhea + 8);
		f->numHMetrics = u16(&f->b, hhea + 34);
	}
	if (f->numHMetrics == 0)
		f->hmtx = 0;
	f->numGlyphs = u16(&f->b, maxp + 4);
	f->fixedPitch = f->post ? u32(&f->b, f->post + 12) != 0 : 0;
	if (f->unitsPerEm < 16 || (!embedded && f->hmtx == 0))
		return False;
	if (f->cmap)
		chooseCmap(f, f->cmap);
	if (f->cmapFormat == 0 && !embedded)
		return False;
	f->glyf = findTable(&f->b, dir, "glyf", &glyfLen);
	f->loca = findTable(&f->b, dir, "loca", NULL);
	f->glyfLen = glyfLen;
	f->fvar = findTable(&f->b, dir, "fvar", NULL);
	f->avar = findTable(&f->b, dir, "avar", NULL);
	f->gvar = findTable(&f->b, dir, "gvar", NULL);
	f->hvar = findTable(&f->b, dir, "HVAR", NULL);
	f->axisCount = f->fvar && u16(&f->b, f->fvar + 10) >= 16 ? (int)u16(&f->b, f->fvar + 8) : 0;
	f->gsub = findTable(&f->b, dir, "GSUB", &f->gsubLen);
	f->gdef = findTable(&f->b, dir, "GDEF", &f->gdefLen);
	f->gpos = findTable(&f->b, dir, "GPOS", &f->gposLen);
	f->cblc = findTable(&f->b, dir, "CBLC", &f->cblcLen);
	f->cbdt = findTable(&f->b, dir, "CBDT", &f->cbdtLen);
	if (!(f->cblc && f->cbdt))
		f->cblc = f->cbdt = 0;
	if (!(f->glyf && f->loca)) {
		size_t cff = findTable(&f->b, dir, "CFF ", &cffLen);

		f->glyf = 0;
		if ((!cff || !openCFF(f, cff)) && !f->cblc)
			return False;	/* CFF2, or nothing to draw */
	}
	return True;
}

W_FontFile *W_OpenFontFile(const char *path, int faceIndex)
{
	W_FontFile *f;
	struct stat st;
	void *map;
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) != 0 || st.st_size < SFNT_MIN_SIZE) {
		close(fd);
		return NULL;
	}
	map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return NULL;
	f = wmalloc(sizeof(W_FontFile));
	f->serial = nextSerial();
	f->map = map;
	f->mapSize = (size_t)st.st_size;
	f->b.data = map;
	f->b.size = (size_t)st.st_size;
	if (!openSfnt(f, faceIndex, False)) {
		W_CloseFontFile(f);
		return NULL;
	}
	return f;
}

/* a Type 1 font: its numbers from type1.c */
static W_FontFile *openType1(const unsigned char *data, size_t size)
{
	W_Type1Font *type1 = W_OpenType1Font(data, size);
	W_FontFile *f;
	double bbox[4];

	if (type1 == NULL)
		return NULL;
	f = wmalloc(sizeof(W_FontFile));
	f->serial = nextSerial();
	f->type1 = type1;
	f->unitsPerEm = W_Type1UnitsPerEm(type1);
	f->numGlyphs = W_Type1GlyphCount(type1);
	W_Type1BoundingBox(type1, bbox);
	f->ascender = (int)lround(bbox[3]);
	f->descender = (int)lround(bbox[1]);
	return f;
}

/* a bare CFF font: its header, not an sfnt table directory */
static Bool isBareCFF(const Bytes *b)
{
	return b->size >= CFF_HEADER_MIN && u8(b, 0) == CFF_MAJOR_VERSION && u8(b, 2) >= CFF_HEADER_MIN;
}

W_FontFile *W_OpenFontData(const unsigned char *data, size_t size, int faceIndex)
{
	W_FontFile *f;
	Bool opened;

	if (data == NULL || size < CFF_HEADER_MIN)
		return NULL;
	if (W_IsType1Font(data, size))
		return faceIndex == 0 ? openType1(data, size) : NULL;
	f = wmalloc(sizeof(W_FontFile));
	f->serial = nextSerial();
	f->owned = wmalloc(size);
	memcpy(f->owned, data, size);
	f->b.data = f->owned;
	f->b.size = size;
	if (isBareCFF(&f->b))
		opened = faceIndex == 0 && openCFF(f, 0);
	else
		opened = size >= SFNT_MIN_SIZE && openSfnt(f, faceIndex, True);
	if (!opened) {
		W_CloseFontFile(f);
		return NULL;
	}
	return f;
}

void W_CloseFontFile(W_FontFile *f)
{
	if (f == NULL)
		return;
	if (f->map)
		munmap(f->map, f->mapSize);
	W_CloseType1Font(f->type1);
	W_FreeLayoutCache(f->layoutCache);
	wfree(f->owned);
	wfree(f->coords);
	wfree(f->path);
	wfree(f);
}

const unsigned char *W_FontFileTable(W_FontFile *f, const char *tag, size_t *length)
{
	size_t off = 0, len = 0;

	if (strcmp(tag, "GSUB") == 0) {
		off = f->gsub;
		len = f->gsubLen;
	} else if (strcmp(tag, "GPOS") == 0) {
		off = f->gpos;
		len = f->gposLen;
	} else if (strcmp(tag, "GDEF") == 0) {
		off = f->gdef;
		len = f->gdefLen;
	}
	*length = off ? len : 0;
	return off ? f->b.data + off : NULL;
}

void **W_FontFileLayoutCache(W_FontFile *f)
{
	return &f->layoutCache;
}

unsigned W_FontFileSerial(W_FontFile *f)
{
	return f->serial;
}

int W_FontFileUnitsPerEm(W_FontFile *f)
{
	return (int)f->unitsPerEm;
}

void W_FontFileMetrics(W_FontFile *f, int *ascender, int *descender)
{
	*ascender = f->ascender;
	*descender = f->descender;
}

int W_FontFileIsFixedPitch(W_FontFile *f)
{
	return f->fixedPitch;
}

unsigned W_FontFileGlyphCount(W_FontFile *f)
{
	return f->numGlyphs;
}

/* the glyph a 'post' table names so: format 1 (the Macintosh order) or 2; 0: none */
static unsigned postGlyph(W_FontFile *f, const char *name)
{
	const Bytes *b = &f->b;
	unsigned long format = u32(b, f->post);
	unsigned mac = W_MAC_GLYPH_NAMES, wanted, count;
	size_t length = strlen(name), p, end = f->post + f->postLen;

	for (unsigned i = 0; i < W_MAC_GLYPH_NAMES; i++)
		if (strcmp(W_MacGlyphNames[i], name) == 0)
			mac = i;
	if (format == POST_FORMAT_1)
		return mac < W_MAC_GLYPH_NAMES && mac < f->numGlyphs ? mac : 0;
	if (format != POST_FORMAT_2)
		return 0;
	count = u16(b, f->post + POST_FORMAT2_GLYPH_COUNT);
	wanted = mac;
	if (mac == W_MAC_GLYPH_NAMES) {
		/* the font's own names follow the indexes, as Pascal strings, numbered from 258 */
		unsigned k = 0;

		p = f->post + POST_FORMAT2_INDEXES + 2 * (size_t)count;
		for (;; k++) {
			size_t len;

			if (p >= end || p >= b->size)
				return 0;
			len = u8(b, p);
			if (len == length && p + 1 + len <= b->size && memcmp(b->data + p + 1, name, len) == 0)
				break;
			p += 1 + len;
		}
		wanted = W_MAC_GLYPH_NAMES + k;
	}
	for (unsigned g = 0; g < count && g < f->numGlyphs; g++)
		if (u16(b, f->post + POST_FORMAT2_INDEXES + 2 * (size_t)g) == wanted)
			return g;
	return 0;
}

unsigned W_FontFileGlyphByName(W_FontFile *f, const char *name)
{
	if (name == NULL || strcmp(name, ".notdef") == 0)
		return 0;
	if (f->type1)
		return W_Type1GlyphByName(f->type1, name);
	if (f->hasCFF && !f->isCID)
		return charsetGlyph(f, cffStringId(f, name));
	return f->post ? postGlyph(f, name) : 0;
}

int W_FontFileBuiltinEncoding(W_FontFile *f, unsigned glyphs[W_ENCODING_CODES])
{
	if (f->type1) {
		W_Type1Encoding(f->type1, glyphs);
		return 1;
	}
	if (!f->hasCFF) {
		memset(glyphs, 0, sizeof(unsigned) * W_ENCODING_CODES);
		return 0;
	}
	return cffEncoding(f, glyphs);
}

unsigned W_FontFileGlyphForCID(W_FontFile *f, unsigned cid)
{
	if (f->hasCFF && f->isCID)
		return charsetGlyph(f, cid);
	return cid < f->numGlyphs ? cid : 0;
}

int W_FontFileGlyphName(W_FontFile *f, unsigned gid, char *name, size_t size)
{
	const Bytes *b = &f->b;
	const char *s = NULL;
	size_t length = 0;

	if (size == 0)
		return 0;
	name[0] = 0;
	if (f->type1)
		return W_Type1GlyphName(f->type1, gid, name, size);
	if (f->hasCFF && !f->isCID) {
		unsigned sid = charsetEntry(f, gid);

		s = sid ? cffString(f, sid, &length) : NULL;
	} else if (f->post && u32(b, f->post) == POST_FORMAT_1 && gid < W_MAC_GLYPH_NAMES) {
		s = W_MacGlyphNames[gid];
		length = strlen(s);
	} else if (f->post && u32(b, f->post) == POST_FORMAT_2 && gid < u16(b, f->post + POST_FORMAT2_GLYPH_COUNT)) {
		unsigned index = u16(b, f->post + POST_FORMAT2_INDEXES + 2 * (size_t)gid);

		if (index < W_MAC_GLYPH_NAMES) {
			s = W_MacGlyphNames[index];
			length = strlen(s);
		} else {
			size_t p = f->post + POST_FORMAT2_INDEXES + 2 * (size_t)u16(b, f->post + POST_FORMAT2_GLYPH_COUNT);

			for (unsigned k = W_MAC_GLYPH_NAMES; k < index && p < b->size; k++)
				p += 1 + u8(b, p);
			if (p < b->size && p + 1 + u8(b, p) <= b->size && p + 1 + u8(b, p) <= f->post + f->postLen) {
				s = (const char *)b->data + p + 1;
				length = u8(b, p);
			}
		}
	}
	if (s == NULL || length >= size)
		return 0;
	memcpy(name, s, length);
	name[length] = 0;
	return 1;
}

/* a Type 1 outline into the pen */
static void sinkMoveTo(void *pen, double x, double y)
{
	moveTo(pen, x, y);
}

static void sinkLineTo(void *pen, double x, double y)
{
	lineTo(pen, x, y);
}

static void sinkCurveTo(void *pen, double x1, double y1, double x2, double y2, double x3, double y3)
{
	curveTo(pen, x1, y1, x2, y2, x3, y3);
}

const unsigned char *W_FontFileGlyphPath(W_FontFile *f, unsigned gid, unsigned *advance)
{
	Pen pen;

	*advance = hmtxAdvance(f, gid);
	f->haveVariedAdvance = False;
	f->pathLen = 0;
	f->rx = f->ry = 0;
	f->depth = 0;
	f->bad = False;
	if (!f->glyf && !f->hasCFF && !f->type1)
		return NULL;	/* color bitmaps only */
	memset(&pen, 0, sizeof(pen));
	pen.f = f;
	pen.m[0] = pen.m[3] = 1;
	if (f->type1) {
		W_OutlineSink sink = { &pen, sinkMoveTo, sinkLineTo, sinkCurveTo };
		double width;

		f->bad = !W_Type1Outline(f->type1, gid, &sink, &width);
		*advance = width > 0 ? (unsigned)lround(width) : 0;
	} else if (f->glyf) {
		glyfOutline(f, &pen, gid);
		if (f->coords && f->hvar) {
			double varied = hmtxAdvance(f, gid) + hvarDelta(f, gid);

			*advance = varied > 0 ? (unsigned)lround(varied) : 0;
		} else if (f->haveVariedAdvance) {
			*advance = f->variedAdvance > 0 ? (unsigned)lround(f->variedAdvance) : 0;
		}
	} else {
		cffOutline(f, &pen, gid);
		if (!f->hmtx)	/* a bare CFF font: the width its charstring gives */
			*advance = f->width > 0 ? (unsigned)lround(f->width) : 0;
	}
	putByte(f, W_PATH_END);
	if (f->bad) {
		f->pathLen = 0;
		putByte(f, W_PATH_END);	/* keep what makes sense: nothing */
	}
	return f->path;
}

/* --- reading the names without mapping the file ------------------------ */

static Bool readAt(FILE *fp, long off, unsigned char *buf, size_t len)
{
	return fseek(fp, off, SEEK_SET) == 0 && fread(buf, 1, len, fp) == len;
}

/* name record to UTF-8: UTF-16BE (platforms 0 and 3) or Mac Roman ASCII */
static void decodeName(const unsigned char *s, size_t len, Bool utf16, char *out, size_t outSize)
{
	size_t i, n = 0;

	for (i = 0; i < len && n + 5 < outSize;) {
		unsigned c;
		char buf[4];
		int k, m;

		if (utf16) {
			if (i + 1 >= len)
				break;
			c = (unsigned)s[i] << 8 | s[i + 1];
			i += 2;
			if (c >= 0xD800 && c < 0xDC00 && i + 1 < len) {
				unsigned lo = (unsigned)s[i] << 8 | s[i + 1];

				c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
				i += 2;
			}
		} else {
			c = s[i++];
			if (c >= 0x80)
				c = '?';
		}
		if (c < 0x20)
			continue;
		m = wutf8_encode(c, buf);
		for (k = 0; k < m; k++)
			out[n++] = buf[k];
	}
	out[n] = 0;
}

static void readName(const unsigned char *name, size_t len, unsigned id, char *out, size_t outSize)
{
	Bytes b;
	unsigned count, i, strings;
	int best = -1, bestScore = -1;

	b.data = name;
	b.size = len;
	count = u16(&b, 2);
	strings = u16(&b, 4);
	out[0] = 0;
	for (i = 0; i < count; i++) {
		size_t rec = 6 + 12 * (size_t)i;
		unsigned platform = u16(&b, rec), lang = u16(&b, rec + 4), nameID = u16(&b, rec + 6);
		int score;

		if (nameID != id)
			continue;
		score = platform == 3 ? (lang == 0x409 ? 3 : 2) : platform == 0 ? 2 : platform == 1 ? 1 : 0;
		if (score > bestScore) {
			bestScore = score;
			best = (int)i;
		}
	}
	if (best >= 0) {
		size_t rec = 6 + 12 * (size_t)best;
		unsigned platform = u16(&b, rec);
		size_t l = u16(&b, rec + 8), o = strings + u16(&b, rec + 10);

		if (o + l <= len)
			decodeName(name + o, l, platform != 1, out, outSize);
	}
}

static void *readTable(FILE *fp, const unsigned char *dir, unsigned numTables, const char *tag, size_t *len)
{
	unsigned i;

	for (i = 0; i < numTables; i++) {
		const unsigned char *r = dir + 16 * i;

		if (memcmp(r, tag, 4) == 0) {
			unsigned long off = (unsigned long)r[8] << 24 | (unsigned long)r[9] << 16 |
				(unsigned long)r[10] << 8 | r[11];
			unsigned long l = (unsigned long)r[12] << 24 | (unsigned long)r[13] << 16 |
				(unsigned long)r[14] << 8 | r[15];
			unsigned char *buf;

			if (l == 0 || l > (1UL << 20))	/* names and OS/2 are small */
				return NULL;
			buf = wmalloc(l);
			if (!readAt(fp, (long)off, buf, l)) {
				wfree(buf);
				return NULL;
			}
			*len = l;
			return buf;
		}
	}
	return NULL;
}

static Bool hasTable(const unsigned char *dir, unsigned numTables, const char *tag)
{
	unsigned i;

	for (i = 0; i < numTables; i++)
		if (memcmp(dir + 16 * i, tag, 4) == 0)
			return True;
	return False;
}

int W_ReadFontFileInfo(const char *path, W_FontFileInfo *info, int max)
{
	FILE *fp = fopen(path, "rb");
	unsigned char hdr[12];
	unsigned long faces = 1, offsets[64];
	int count = 0;
	unsigned long i;

	if (fp == NULL)
		return 0;
	if (!readAt(fp, 0, hdr, 12))
		goto done;
	offsets[0] = 0;
	if (memcmp(hdr, "ttcf", 4) == 0) {
		unsigned char buf[4 * 64];

		faces = (unsigned long)hdr[8] << 24 | (unsigned long)hdr[9] << 16 | (unsigned long)hdr[10] << 8 | hdr[11];
		if (faces > 64)
			faces = 64;
		if (!readAt(fp, 12, buf, 4 * faces))
			goto done;
		for (i = 0; i < faces; i++)
			offsets[i] = (unsigned long)buf[4 * i] << 24 | (unsigned long)buf[4 * i + 1] << 16 |
				(unsigned long)buf[4 * i + 2] << 8 | buf[4 * i + 3];
	}
	for (i = 0; i < faces && count < max; i++) {
		unsigned char sfnt[12], *dir, *name, *os2, *post, *head;
		size_t nameLen = 0, os2Len = 0, postLen = 0, headLen = 0;
		unsigned numTables;
		W_FontFileInfo *fi = &info[count];
		Bytes b;

		if (!readAt(fp, (long)offsets[i], sfnt, 12))
			break;
		numTables = (unsigned)sfnt[4] << 8 | sfnt[5];
		if (numTables == 0 || numTables > 200)
			continue;
		dir = wmalloc(16 * (size_t)numTables);
		if (!readAt(fp, (long)offsets[i] + 12, dir, 16 * (size_t)numTables) ||
		    !(hasTable(dir, numTables, "glyf") || hasTable(dir, numTables, "CFF ") ||
		      (hasTable(dir, numTables, "CBLC") && hasTable(dir, numTables, "CBDT"))) ||
		    !hasTable(dir, numTables, "cmap")) {
			wfree(dir);
			continue;	/* bitmap only or CFF2: no outlines we can draw */
		}
		name = readTable(fp, dir, numTables, "name", &nameLen);
		os2 = readTable(fp, dir, numTables, "OS/2", &os2Len);
		post = readTable(fp, dir, numTables, "post", &postLen);
		head = readTable(fp, dir, numTables, "head", &headLen);
		memset(fi, 0, sizeof(*fi));
		if (name) {
			readName(name, nameLen, 16, fi->family, sizeof(fi->family));
			if (!fi->family[0])
				readName(name, nameLen, 1, fi->family, sizeof(fi->family));
			readName(name, nameLen, 17, fi->style, sizeof(fi->style));
			if (!fi->style[0])
				readName(name, nameLen, 2, fi->style, sizeof(fi->style));
		}
		fi->weight = 400;
		if (os2 && os2Len >= 64) {
			b.data = os2;
			b.size = os2Len;
			fi->weight = (int)u16(&b, 4);
			fi->italic = (u16(&b, 62) & 1) != 0;
		} else if (head && headLen >= 46) {
			b.data = head;
			b.size = headLen;
			fi->weight = (u16(&b, 44) & 1) ? 700 : 400;
			fi->italic = (u16(&b, 44) & 2) != 0;
		}
		if (strstr(fi->style, "Italic") || strstr(fi->style, "Oblique"))
			fi->italic = 1;
		if (post && postLen >= 16) {
			b.data = post;
			b.size = postLen;
			fi->mono = u32(&b, 12) != 0;
		}
		wfree(name);
		wfree(os2);
		wfree(post);
		wfree(head);
		wfree(dir);
		if (fi->family[0])
			count++;
	}
done:
	fclose(fp);
	return count;
}

/* the offsets of the OS/2 table (OpenType 1.9) and of 'post' this reads, and the length of the versions that have them */
#define OS2_SUBSCRIPT_Y_OFFSET 16
#define OS2_SUPERSCRIPT_Y_OFFSET 24
#define OS2_STRIKEOUT_SIZE 26
#define OS2_STRIKEOUT_POSITION 28
#define OS2_X_HEIGHT 86
#define OS2_CAP_HEIGHT 88
#define OS2_VERSION_0_LENGTH 78
#define OS2_VERSION_2_LENGTH 96
#define OS2_X_HEIGHT_VERSION 2
#define POST_UNDERLINE_POSITION 8
#define POST_UNDERLINE_THICKNESS 10
#define POST_HEADER_LENGTH 32

void W_FontFileTypography(W_FontFile *f, W_FontTypography *t)
{
	const Bytes *b = &f->b;

	memset(t, 0, sizeof(*t));
	t->lineGap = f->lineGap;
	if (f->os2 && f->os2Len >= OS2_VERSION_0_LENGTH) {
		/* the subscript is lowered by its offset, a positive number */
		t->subscriptOffset = s16(b, f->os2 + OS2_SUBSCRIPT_Y_OFFSET);
		t->superscriptOffset = s16(b, f->os2 + OS2_SUPERSCRIPT_Y_OFFSET);
		t->strikeoutSize = s16(b, f->os2 + OS2_STRIKEOUT_SIZE);
		t->strikeoutPosition = s16(b, f->os2 + OS2_STRIKEOUT_POSITION);
		if (u16(b, f->os2) >= OS2_X_HEIGHT_VERSION && f->os2Len >= OS2_VERSION_2_LENGTH) {
			t->xHeight = s16(b, f->os2 + OS2_X_HEIGHT);
			t->capHeight = s16(b, f->os2 + OS2_CAP_HEIGHT);
		}
	}
	if (f->post && f->postLen >= POST_HEADER_LENGTH) {
		t->underlinePosition = s16(b, f->post + POST_UNDERLINE_POSITION);
		t->underlineThickness = s16(b, f->post + POST_UNDERLINE_THICKNESS);
	}
}
