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
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "otfont.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FDS 256

typedef struct {
	const unsigned char *data;
	size_t size;
} Bytes;

typedef struct {
	unsigned count;
	int offSize;
	size_t offsets, dataBase, end;
} Index;

struct W_FontFile {
	Bytes b;
	void *map;
	size_t mapSize;

	unsigned unitsPerEm, numGlyphs, numHMetrics;
	int ascender, descender, fixedPitch;
	size_t hmtx, cmapSub;	/* chosen cmap subtable */
	int cmapFormat;
	/* TrueType */
	size_t loca, glyf, glyfLen;
	int longLoca;
	/* CFF */
	size_t cff, charStrings, globalSubrs;
	size_t localSubrs[MAX_FDS];	/* per font dict; 0: none */
	size_t fdSelect;
	int isCID, fdSelectFormat;
	/* color bitmaps */
	size_t cblc, cbdt, cblcLen, cbdtLen;

	/* the path being built */
	unsigned char *path;
	size_t pathLen, pathCap;
	long rx, ry;
	int depth;
	Bool bad;
};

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

static void simpleGlyph(W_FontFile *f, Pen *pen, size_t g, int contours)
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
	xs = wmalloc(sizeof(double) * (size_t)nPoints);
	ys = wmalloc(sizeof(double) * (size_t)nPoints);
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

static void compositeGlyph(W_FontFile *f, Pen *pen, size_t p)
{
	const Bytes *b = &f->b;
	unsigned flags;

	do {
		Pen sub = *pen;
		unsigned comp;
		double dx, dy, a = 1, bb = 0, c = 0, d = 1;

		flags = u16(b, p);
		comp = u16(b, p + 2);
		p += 4;
		if (flags & 1) {	/* ARG_1_AND_2_ARE_WORDS */
			dx = (flags & 2) ? s16(b, p) : (double)u16(b, p);
			dy = (flags & 2) ? s16(b, p + 2) : (double)u16(b, p + 2);
			p += 4;
		} else {
			dx = (flags & 2) ? (double)(signed char)u8(b, p) : (double)u8(b, p);
			dy = (flags & 2) ? (double)(signed char)u8(b, p + 1) : (double)u8(b, p + 1);
			p += 2;
		}
		if (!(flags & 2))
			dx = dy = 0;	/* point matching: not supported, placed at the origin */
		if (flags & 8) {	/* WE_HAVE_A_SCALE */
			a = d = s16(b, p) / 16384.0;
			p += 2;
		} else if (flags & 0x40) {	/* X_AND_Y_SCALE */
			a = s16(b, p) / 16384.0;
			d = s16(b, p + 2) / 16384.0;
			p += 4;
		} else if (flags & 0x80) {	/* TWO_BY_TWO */
			a = s16(b, p) / 16384.0;
			bb = s16(b, p + 2) / 16384.0;
			c = s16(b, p + 4) / 16384.0;
			d = s16(b, p + 6) / 16384.0;
			p += 8;
		}
		/* compose the component transform with the current one */
		sub.m[0] = pen->m[0] * a + pen->m[2] * bb;
		sub.m[1] = pen->m[1] * a + pen->m[3] * bb;
		sub.m[2] = pen->m[0] * c + pen->m[2] * d;
		sub.m[3] = pen->m[1] * c + pen->m[3] * d;
		sub.m[4] = pen->m[0] * dx + pen->m[2] * dy + pen->m[4];
		sub.m[5] = pen->m[1] * dx + pen->m[3] * dy + pen->m[5];
		glyfOutline(f, &sub, comp);
		pen->commands += sub.commands;
	} while ((flags & 0x20) && p < b->size && !f->bad);
}

static void glyfOutline(W_FontFile *f, Pen *pen, unsigned gid)
{
	size_t g, len;
	int contours;

	if (++f->depth > 8 || !glyphRange(f, gid, &g, &len)) {
		f->depth--;
		return;
	}
	if (len >= 10) {
		contours = s16(&f->b, g);
		if (contours >= 0)
			simpleGlyph(f, pen, g, contours);
		else
			compositeGlyph(f, pen, g + 10);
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
	double charStrings, privateSize, privateOffset, subrs, fdArray, fdSelect;
	int isCID;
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
			case 17:
				if (sp >= 1)
					dv->charStrings = stack[sp - 1];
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

/* local subroutines of a Private DICT, 0 if none */
static size_t privateSubrs(const Bytes *b, size_t base, const Dict *dv)
{
	Dict pv;
	size_t priv;

	if (dv->privateSize <= 0 || dv->privateOffset <= 0)
		return 0;
	priv = base + (size_t)dv->privateOffset;
	memset(&pv, 0, sizeof(pv));
	readDict(b, priv, (size_t)dv->privateSize, &pv);
	return pv.subrs > 0 ? priv + (size_t)pv.subrs : 0;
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
	f->globalSubrs = stringIx.end;
	memset(&dv, 0, sizeof(dv));
	if (!indexItem(b, &topIx, 0, &topStart, &topLen))
		return False;
	readDict(b, topStart, topLen, &dv);
	if (dv.charStrings <= 0)
		return False;
	f->charStrings = cff + (size_t)dv.charStrings;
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
				f->localSubrs[i] = privateSubrs(b, cff, &fd);
			}
		}
	} else {
		f->localSubrs[0] = privateSubrs(b, cff, &dv);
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
} T2;

static int subrBias(unsigned count)
{
	return count < 1240 ? 107 : count < 33900 ? 1131 : 32768;
}

static void stems(T2 *t)
{
	if (!t->haveWidth && t->sp % 2 == 1) {
		memmove(t->stack, t->stack + 1, sizeof(double) * (size_t)(t->sp - 1));
		t->sp--;
	}
	t->haveWidth = 1;
	t->nStems += t->sp / 2;
	t->sp = 0;
}

static void dropWidth(T2 *t, int expected)
{
	if (!t->haveWidth && t->sp > expected) {
		memmove(t->stack, t->stack + 1, sizeof(double) * (size_t)(t->sp - 1));
		t->sp--;
	}
	t->haveWidth = 1;
}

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
		case 14:	/* endchar (the seac form of old fonts is not drawn) */
			dropWidth(t, 0);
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

	if (!indexItem(&f->b, &cs, gid, &s, &l))
		return;
	memset(&t, 0, sizeof(t));
	t.f = f;
	t.pen = pen;
	t.localSubrs = fd < MAX_FDS ? f->localSubrs[fd] : 0;
	runCharString(&t, s, l);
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

unsigned W_FontFileGlyphIndex(W_FontFile *f, unsigned cp)
{
	const Bytes *b = &f->b;
	size_t sub = f->cmapSub;

	if (f->cmapFormat == 12) {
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
	if (f->cmapFormat == 4 && cp <= 0xFFFF) {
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

W_FontFile *W_OpenFontFile(const char *path, int faceIndex)
{
	W_FontFile *f;
	struct stat st;
	size_t dir, head, hhea, maxp, post, cmap, glyfLen = 0, cffLen = 0;
	void *map;
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) != 0 || st.st_size < 12) {
		close(fd);
		return NULL;
	}
	map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return NULL;
	f = wmalloc(sizeof(W_FontFile));
	f->map = map;
	f->mapSize = (size_t)st.st_size;
	f->b.data = map;
	f->b.size = (size_t)st.st_size;

	dir = faceOffset(&f->b, faceIndex);
	if (dir == (size_t)-1 || dir >= f->b.size)
		goto fail;
	head = findTable(&f->b, dir, "head", NULL);
	hhea = findTable(&f->b, dir, "hhea", NULL);
	maxp = findTable(&f->b, dir, "maxp", NULL);
	cmap = findTable(&f->b, dir, "cmap", NULL);
	f->hmtx = findTable(&f->b, dir, "hmtx", NULL);
	post = findTable(&f->b, dir, "post", NULL);
	if (!head || !hhea || !maxp || !cmap || !f->hmtx)
		goto fail;
	f->unitsPerEm = u16(&f->b, head + 18);
	f->longLoca = s16(&f->b, head + 50) == 1;
	f->ascender = s16(&f->b, hhea + 4);
	f->descender = s16(&f->b, hhea + 6);
	f->numHMetrics = u16(&f->b, hhea + 34);
	f->numGlyphs = u16(&f->b, maxp + 4);
	f->fixedPitch = post ? u32(&f->b, post + 12) != 0 : 0;
	if (f->unitsPerEm < 16 || f->numHMetrics == 0)
		goto fail;
	chooseCmap(f, cmap);
	if (f->cmapFormat == 0)
		goto fail;
	f->glyf = findTable(&f->b, dir, "glyf", &glyfLen);
	f->loca = findTable(&f->b, dir, "loca", NULL);
	f->glyfLen = glyfLen;
	f->cblc = findTable(&f->b, dir, "CBLC", &f->cblcLen);
	f->cbdt = findTable(&f->b, dir, "CBDT", &f->cbdtLen);
	if (!(f->cblc && f->cbdt))
		f->cblc = f->cbdt = 0;
	if (!(f->glyf && f->loca)) {
		size_t cff = findTable(&f->b, dir, "CFF ", &cffLen);

		f->glyf = 0;
		if ((!cff || !openCFF(f, cff)) && !f->cblc)
			goto fail;	/* CFF2, or nothing to draw */
	}
	return f;
fail:
	W_CloseFontFile(f);
	return NULL;
}

void W_CloseFontFile(W_FontFile *f)
{
	if (f == NULL)
		return;
	munmap(f->map, f->mapSize);
	wfree(f->path);
	wfree(f);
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

const unsigned char *W_FontFileGlyphPath(W_FontFile *f, unsigned gid, unsigned *advance)
{
	Pen pen;

	*advance = u16(&f->b, f->hmtx + 4 * (size_t)(gid < f->numHMetrics ? gid : f->numHMetrics - 1));
	f->pathLen = 0;
	f->rx = f->ry = 0;
	f->depth = 0;
	f->bad = False;
	if (!f->glyf && !f->cff)
		return NULL;	/* color bitmaps only */
	memset(&pen, 0, sizeof(pen));
	pen.f = f;
	pen.m[0] = pen.m[3] = 1;
	if (f->glyf)
		glyfOutline(f, &pen, gid);
	else
		cffOutline(f, &pen, gid);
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
