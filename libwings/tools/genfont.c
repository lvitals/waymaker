/*
 * genfont.c -- bakes the built-in fonts of libwings into src/fontdata.c
 *
 * Maintainer tool: its output is committed, so building libwings needs
 * nothing but make and a C99 compiler. It reads OpenType fonts with CFF
 * outlines (GNU FreeFont: FreeSans.otf, FreeMono.otf...), interprets the
 * Type 2 charstrings and writes each glyph as a compact outline: move,
 * line and cubic curve commands in font units, as zigzag varint deltas.
 * libwings rasterizes them at run time at any size (src/fontraster.c).
 *
 *   usage: genfont FONTDIR > src/fontdata.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* ------------------------------------------------------------------ */
/* What to bake                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *family;
	int style;	/* 1 bold, 2 italic */
	const char *file;
	int full;	/* every range below, not only the UI ones */
	int unitsPerEm, ascender, descender;	/* read from the font */
} FaceSpec;

static FaceSpec faces[] = {
	{ "sans", 0, "FreeSans.otf", 0, 0, 0, 0 },
	{ "sans", 1, "FreeSansBold.otf", 0, 0, 0, 0 },
	{ "sans", 2, "FreeSansOblique.otf", 0, 0, 0, 0 },
	{ "sans", 3, "FreeSansBoldOblique.otf", 0, 0, 0, 0 },
	{ "mono", 0, "FreeMono.otf", 1, 0, 0, 0 },
	{ "mono", 1, "FreeMonoBold.otf", 1, 0, 0, 0 },
	{ "mono", 2, "FreeMonoOblique.otf", 1, 0, 0, 0 },
	{ "mono", 3, "FreeMonoBoldOblique.otf", 1, 0, 0, 0 },
};

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "genfont: ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static void *xmalloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (p == NULL)
		die("out of memory");
	return p;
}

/*
 * Unicode blocks to bake; a code point is kept only when the font has a
 * glyph for it. The UI faces get the alphabetic scripts and the common
 * symbols; the monospace faces, used by terminals, get every block.
 * Scripts that need shaping (Arabic, Indic) are left out.
 */
typedef struct {
	unsigned first, last;
	int uiFaces;	/* also baked into the proportional faces */
} CodeRange;

static const CodeRange ranges[] = {
	{ 0x0020, 0x007E, 1 },	/* Basic Latin */
	{ 0x00A0, 0x024F, 1 },	/* Latin-1, Latin Extended-A and B */
	{ 0x0250, 0x02FF, 1 },	/* IPA, spacing modifier letters */
	{ 0x0300, 0x036F, 1 },	/* combining diacritical marks */
	{ 0x0370, 0x03FF, 1 },	/* Greek */
	{ 0x0400, 0x052F, 1 },	/* Cyrillic and its supplement */
	{ 0x0530, 0x058F, 0 },	/* Armenian */
	{ 0x0590, 0x05FF, 0 },	/* Hebrew */
	{ 0x10A0, 0x10FF, 0 },	/* Georgian */
	{ 0x1E00, 0x1EFF, 1 },	/* Latin Extended Additional (Vietnamese) */
	{ 0x1F00, 0x1FFF, 0 },	/* Greek Extended */
	{ 0x2000, 0x206F, 1 },	/* General Punctuation */
	{ 0x2070, 0x209F, 1 },	/* superscripts and subscripts */
	{ 0x20A0, 0x20CF, 1 },	/* currency */
	{ 0x2100, 0x218F, 1 },	/* letterlike symbols, number forms */
	{ 0x2190, 0x21FF, 1 },	/* arrows */
	{ 0x2200, 0x22FF, 0 },	/* mathematical operators */
	{ 0x2300, 0x23FF, 0 },	/* miscellaneous technical */
	{ 0x2400, 0x24FF, 0 },	/* control pictures, enclosed alphanumerics */
	{ 0x2500, 0x25FF, 0 },	/* box drawing, block elements, geometric shapes */
	{ 0x2600, 0x27BF, 0 },	/* miscellaneous symbols, dingbats */
	{ 0x27C0, 0x27FF, 0 },	/* math symbols A, supplemental arrows */
	{ 0x2800, 0x28FF, 0 },	/* braille */
	{ 0x2C60, 0x2C7F, 0 },	/* Latin Extended-C */
	{ 0x2E00, 0x2E7F, 0 },	/* supplemental punctuation */
	{ 0xA720, 0xA7FF, 0 },	/* Latin Extended-D */
	{ 0xFB00, 0xFB4F, 0 },	/* alphabetic presentation forms (ligatures) */
	{ 0xFFFD, 0xFFFD, 1 },	/* replacement character */
};

/* the code points worth trying for a face; returns their number */
static int faceCodepoints(int full, unsigned **out)
{
	size_t r;
	int n = 0;
	unsigned c, *cps;

	for (r = 0; r < sizeof(ranges) / sizeof(ranges[0]); r++)
		if (full || ranges[r].uiFaces)
			n += (int)(ranges[r].last - ranges[r].first + 1);
	cps = xmalloc(sizeof(unsigned) * (size_t)n);
	n = 0;
	for (r = 0; r < sizeof(ranges) / sizeof(ranges[0]); r++)
		if (full || ranges[r].uiFaces)
			for (c = ranges[r].first; c <= ranges[r].last; c++)
				cps[n++] = c;
	*out = cps;
	return n;
}

typedef struct {
	unsigned char *data;
	size_t size;
} Blob;

static Blob readFile(const char *path)
{
	Blob b = { NULL, 0 };
	FILE *f = fopen(path, "rb");
	long len = 0;

	if (f == NULL)
		die("cannot open %s", path);
	if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0)
		die("cannot read %s", path);
	b.size = (size_t)len;
	b.data = xmalloc(b.size);
	if (fread(b.data, 1, b.size, f) != b.size)
		die("short read on %s", path);
	fclose(f);
	return b;
}

static unsigned u8(const Blob *b, size_t off)
{
	if (off >= b->size)
		die("read past the end of the font");
	return b->data[off];
}

static unsigned u16(const Blob *b, size_t off)
{
	return (u8(b, off) << 8) | u8(b, off + 1);
}

static int s16(const Blob *b, size_t off)
{
	unsigned v = u16(b, off);

	return v >= 0x8000 ? (int)v - 0x10000 : (int)v;
}

static unsigned long u32(const Blob *b, size_t off)
{
	return ((unsigned long)u16(b, off) << 16) | u16(b, off + 2);
}

static unsigned long offN(const Blob *b, size_t off, int n)
{
	unsigned long v = 0;
	int i;

	for (i = 0; i < n; i++)
		v = (v << 8) | u8(b, off + (size_t)i);
	return v;
}

/* ------------------------------------------------------------------ */
/* sfnt tables                                                        */
/* ------------------------------------------------------------------ */

static size_t findTable(const Blob *b, const char *tag, size_t *length)
{
	unsigned n = u16(b, 4), i;

	for (i = 0; i < n; i++) {
		size_t rec = 12 + 16 * (size_t)i;

		if (memcmp(b->data + rec, tag, 4) == 0) {
			if (length)
				*length = u32(b, rec + 12);
			return u32(b, rec + 8);
		}
	}
	return 0;
}

typedef struct {
	Blob blob;
	unsigned unitsPerEm;
	int ascender, descender;
	unsigned numHMetrics;
	size_t hmtx, cmap;
	/* CFF */
	size_t cff;
	size_t charStrings;	/* INDEX */
	size_t globalSubrs;	/* INDEX */
	size_t localSubrs;	/* INDEX, 0 if none */
} Font;

typedef struct {
	unsigned count;
	int offSize;
	size_t offsets;	/* start of the offset array */
	size_t dataBase;	/* data start - 1 */
	size_t end;	/* first byte after the INDEX */
} Index;

static Index readIndex(const Blob *b, size_t at)
{
	Index ix;

	ix.count = u16(b, at);
	if (ix.count == 0) {
		ix.offSize = 0;
		ix.offsets = ix.dataBase = 0;
		ix.end = at + 2;
		return ix;
	}
	ix.offSize = (int)u8(b, at + 2);
	ix.offsets = at + 3;
	ix.dataBase = ix.offsets + (size_t)(ix.count + 1) * (size_t)ix.offSize - 1;
	ix.end = ix.dataBase + offN(b, ix.offsets + (size_t)ix.count * (size_t)ix.offSize, ix.offSize);
	return ix;
}

static void indexItem(const Blob *b, const Index *ix, unsigned i, size_t *start, size_t *len)
{
	unsigned long a, e;

	if (i >= ix->count)
		die("INDEX item %u out of range", i);
	a = offN(b, ix->offsets + (size_t)i * (size_t)ix->offSize, ix->offSize);
	e = offN(b, ix->offsets + (size_t)(i + 1) * (size_t)ix->offSize, ix->offSize);
	*start = ix->dataBase + a;
	*len = e - a;
}

/* DICT: collects the operands of the operators we need */
typedef struct {
	double charStrings;
	double privateSize, privateOffset;
	double subrs;
	int isCID;
} DictValues;

static double readReal(const Blob *b, size_t *p)
{
	char buf[64];
	int n = 0, done = 0;

	while (!done) {
		unsigned byte = u8(b, (*p)++), k;

		for (k = 0; k < 2 && !done; k++) {
			unsigned nib = k == 0 ? byte >> 4 : byte & 15;

			if (n > 60)
				die("real number too long");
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

static void readDict(const Blob *b, size_t start, size_t len, DictValues *dv)
{
	double stack[48];
	int sp = 0;
	size_t p = start, end = start + len;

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
				v = readReal(b, &p);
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
				die("bad DICT byte %u", b0);
				v = 0;
			}
			if (sp < 48)
				stack[sp++] = v;
		}
	}
}

static void openFont(Font *f, const char *path)
{
	size_t head, hhea, cffLen;
	Index nameIx, topIx, stringIx, gsubrIx;
	size_t topStart, topLen;
	DictValues dv;

	memset(f, 0, sizeof(*f));
	f->blob = readFile(path);
	if (memcmp(f->blob.data, "OTTO", 4) != 0)
		die("%s: not an OpenType font with CFF outlines", path);
	head = findTable(&f->blob, "head", NULL);
	hhea = findTable(&f->blob, "hhea", NULL);
	f->hmtx = findTable(&f->blob, "hmtx", NULL);
	f->cmap = findTable(&f->blob, "cmap", NULL);
	f->cff = findTable(&f->blob, "CFF ", &cffLen);
	if (!head || !hhea || !f->hmtx || !f->cmap || !f->cff)
		die("%s: missing a required table", path);
	f->unitsPerEm = u16(&f->blob, head + 18);
	f->ascender = s16(&f->blob, hhea + 4);
	f->descender = s16(&f->blob, hhea + 6);
	f->numHMetrics = u16(&f->blob, hhea + 34);

	nameIx = readIndex(&f->blob, f->cff + u8(&f->blob, f->cff + 2));
	topIx = readIndex(&f->blob, nameIx.end);
	stringIx = readIndex(&f->blob, topIx.end);
	gsubrIx = readIndex(&f->blob, stringIx.end);
	f->globalSubrs = stringIx.end;
	(void)gsubrIx;

	memset(&dv, 0, sizeof(dv));
	indexItem(&f->blob, &topIx, 0, &topStart, &topLen);
	readDict(&f->blob, topStart, topLen, &dv);
	if (dv.isCID)
		die("%s: CID-keyed CFF fonts are not supported", path);
	if (dv.charStrings <= 0)
		die("%s: no CharStrings", path);
	f->charStrings = f->cff + (size_t)dv.charStrings;
	if (dv.privateSize > 0) {
		size_t priv = f->cff + (size_t)dv.privateOffset;
		DictValues pv;

		memset(&pv, 0, sizeof(pv));
		readDict(&f->blob, priv, (size_t)dv.privateSize, &pv);
		if (pv.subrs > 0)
			f->localSubrs = priv + (size_t)pv.subrs;
	}
}

static unsigned glyphIndex(const Font *f, unsigned cp)
{
	const Blob *b = &f->blob;
	unsigned n = u16(b, f->cmap + 2), i;
	size_t best4 = 0, best12 = 0;

	for (i = 0; i < n; i++) {
		size_t rec = f->cmap + 4 + 8 * (size_t)i;
		unsigned platform = u16(b, rec), encoding = u16(b, rec + 2);
		size_t sub = f->cmap + u32(b, rec + 4);
		unsigned format = u16(b, sub);

		if (platform == 3 && encoding == 10 && format == 12)
			best12 = sub;
		else if ((platform == 3 && encoding == 1) || platform == 0) {
			if (format == 4 && !best4)
				best4 = sub;
			if (format == 12 && !best12)
				best12 = sub;
		}
	}
	if (best12) {
		unsigned long groups = u32(b, best12 + 12), g;

		for (g = 0; g < groups; g++) {
			size_t rec = best12 + 16 + 12 * g;
			unsigned long start = u32(b, rec), end = u32(b, rec + 4);

			if (cp >= start && cp <= end)
				return (unsigned)(u32(b, rec + 8) + (cp - start));
		}
		return 0;
	}
	if (best4 && cp <= 0xFFFF) {
		unsigned segX2 = u16(b, best4 + 6), seg;
		size_t ends = best4 + 14, starts = ends + segX2 + 2;
		size_t deltas = starts + segX2, ranges = deltas + segX2;

		for (seg = 0; seg < segX2 / 2; seg++) {
			unsigned end = u16(b, ends + 2 * seg), start = u16(b, starts + 2 * seg);

			if (cp > end)
				continue;
			if (cp < start)
				return 0;
			{
				unsigned delta = u16(b, deltas + 2 * seg);
				unsigned range = u16(b, ranges + 2 * seg);

				if (range == 0)
					return (cp + delta) & 0xFFFF;
				{
					size_t at = ranges + 2 * seg + range + 2 * (cp - start);
					unsigned gid = u16(b, at);

					return gid ? (gid + delta) & 0xFFFF : 0;
				}
			}
		}
	}
	return 0;
}

static unsigned advanceOf(const Font *f, unsigned gid)
{
	if (gid >= f->numHMetrics)
		gid = f->numHMetrics - 1;
	return u16(&f->blob, f->hmtx + 4 * (size_t)gid);
}

/* ------------------------------------------------------------------ */
/* Outlines, recorded as path commands                                */
/* ------------------------------------------------------------------ */

/* the commands of src/fontdata.h */
enum { OP_END = 0, OP_MOVE = 1, OP_LINE = 2, OP_CURVE = 3 };

static unsigned char *pathData;
static size_t pathLen, pathCap;

static void putByte(unsigned v)
{
	if (pathLen == pathCap) {
		pathCap = pathCap ? pathCap * 2 : 65536;
		pathData = realloc(pathData, pathCap);
		if (pathData == NULL)
			die("out of memory");
	}
	pathData[pathLen++] = (unsigned char)v;
}

/* signed value: zigzag, then 7 bits per byte, low bits first */
static void putValue(long v)
{
	unsigned long z = v < 0 ? ((unsigned long)(-v) << 1) - 1 : (unsigned long)v << 1;

	while (z >= 0x80) {
		putByte((unsigned)(z & 0x7f) | 0x80);
		z >>= 7;
	}
	putByte((unsigned)z);
}

typedef struct {
	double cx, cy;	/* pen, font units, exact */
	long rx, ry;	/* last recorded point, rounded */
	int commands;
} Outline;

static void putPoint(Outline *o, double x, double y)
{
	long ix = lround(x), iy = lround(y);

	putValue(ix - o->rx);
	putValue(iy - o->ry);
	o->rx = ix;
	o->ry = iy;
}

static void closeContour(Outline *o)
{
	(void)o;	/* contours close implicitly */
}

static void moveTo(Outline *o, double x, double y)
{
	putByte(OP_MOVE);
	putPoint(o, x, y);
	o->cx = x;
	o->cy = y;
	o->commands++;
}

static void lineTo(Outline *o, double x, double y)
{
	putByte(OP_LINE);
	putPoint(o, x, y);
	o->cx = x;
	o->cy = y;
	o->commands++;
}

static void curveTo(Outline *o, double x1, double y1, double x2, double y2, double x3, double y3)
{
	putByte(OP_CURVE);
	putPoint(o, x1, y1);
	putPoint(o, x2, y2);
	putPoint(o, x3, y3);
	o->cx = x3;
	o->cy = y3;
	o->commands++;
}

/* --- Type 2 charstrings -------------------------------------------- */

typedef struct {
	const Font *font;
	Outline *out;
	double stack[48];
	int sp;
	int nStems;
	int haveWidth;
	int depth;
	int ended;
} T2;

static int subrBias(unsigned count)
{
	if (count < 1240)
		return 107;
	if (count < 33900)
		return 1131;
	return 32768;
}

static void stems(T2 *t)
{
	if (!t->haveWidth && t->sp % 2 == 1) {
		/* first operand is the width */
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

static void runCharString(T2 *t, size_t start, size_t len);

static void callSubr(T2 *t, size_t indexAt)
{
	const Blob *b = &t->font->blob;
	Index ix = readIndex(b, indexAt);
	int i;
	size_t s, l;

	if (t->sp < 1)
		die("callsubr with an empty stack");
	i = (int)t->stack[--t->sp] + subrBias(ix.count);
	if (i < 0 || (unsigned)i >= ix.count)
		die("subroutine %d out of range", i);
	if (++t->depth > 10)
		die("subroutines nested too deep");
	indexItem(b, &ix, (unsigned)i, &s, &l);
	runCharString(t, s, l);
	t->depth--;
}

static void runCharString(T2 *t, size_t start, size_t len)
{
	const Blob *b = &t->font->blob;
	Outline *o = t->out;
	size_t p = start, end = start + len;
	int i;

	while (p < end && !t->ended) {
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
			if (t->sp >= 48)
				die("charstring stack overflow");
			t->stack[t->sp++] = v;
			continue;
		}

		switch (b0) {
		case 1:	/* hstem */
		case 3:	/* vstem */
		case 18:	/* hstemhm */
		case 23:	/* vstemhm */
			stems(t);
			break;
		case 19:	/* hintmask */
		case 20:	/* cntrmask */
			stems(t);
			p += (size_t)(t->nStems + 7) / 8;
			break;
		case 21:	/* rmoveto */
			dropWidth(t, 2);
			moveTo(o, o->cx + t->stack[0], o->cy + t->stack[1]);
			t->sp = 0;
			break;
		case 22:	/* hmoveto */
			dropWidth(t, 1);
			moveTo(o, o->cx + t->stack[0], o->cy);
			t->sp = 0;
			break;
		case 4:	/* vmoveto */
			dropWidth(t, 1);
			moveTo(o, o->cx, o->cy + t->stack[0]);
			t->sp = 0;
			break;
		case 5:	/* rlineto */
			for (i = 0; i + 1 < t->sp; i += 2)
				lineTo(o, o->cx + t->stack[i], o->cy + t->stack[i + 1]);
			t->sp = 0;
			break;
		case 6:	/* hlineto */
		case 7:	/* vlineto */
			for (i = 0; i < t->sp; i++) {
				int horizontal = (i % 2 == 0) == (b0 == 6);

				if (horizontal)
					lineTo(o, o->cx + t->stack[i], o->cy);
				else
					lineTo(o, o->cx, o->cy + t->stack[i]);
			}
			t->sp = 0;
			break;
		case 8:	/* rrcurveto */
			for (i = 0; i + 5 < t->sp; i += 6) {
				double x1 = o->cx + t->stack[i], y1 = o->cy + t->stack[i + 1];
				double x2 = x1 + t->stack[i + 2], y2 = y1 + t->stack[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + t->stack[i + 4], y2 + t->stack[i + 5]);
			}
			t->sp = 0;
			break;
		case 24:	/* rcurveline */
			for (i = 0; i + 5 < t->sp - 2; i += 6) {
				double x1 = o->cx + t->stack[i], y1 = o->cy + t->stack[i + 1];
				double x2 = x1 + t->stack[i + 2], y2 = y1 + t->stack[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + t->stack[i + 4], y2 + t->stack[i + 5]);
			}
			if (i + 1 < t->sp)
				lineTo(o, o->cx + t->stack[i], o->cy + t->stack[i + 1]);
			t->sp = 0;
			break;
		case 25:	/* rlinecurve */
			for (i = 0; i + 1 < t->sp - 6; i += 2)
				lineTo(o, o->cx + t->stack[i], o->cy + t->stack[i + 1]);
			if (i + 5 < t->sp) {
				double x1 = o->cx + t->stack[i], y1 = o->cy + t->stack[i + 1];
				double x2 = x1 + t->stack[i + 2], y2 = y1 + t->stack[i + 3];

				curveTo(o, x1, y1, x2, y2, x2 + t->stack[i + 4], y2 + t->stack[i + 5]);
			}
			t->sp = 0;
			break;
		case 26:	/* vvcurveto */
		{
			double dx1 = 0;

			i = 0;
			if (t->sp % 2 == 1)
				dx1 = t->stack[i++];
			for (; i + 3 < t->sp; i += 4) {
				double x1 = o->cx + dx1, y1 = o->cy + t->stack[i];
				double x2 = x1 + t->stack[i + 1], y2 = y1 + t->stack[i + 2];

				curveTo(o, x1, y1, x2, y2, x2, y2 + t->stack[i + 3]);
				dx1 = 0;
			}
			t->sp = 0;
			break;
		}
		case 27:	/* hhcurveto */
		{
			double dy1 = 0;

			i = 0;
			if (t->sp % 2 == 1)
				dy1 = t->stack[i++];
			for (; i + 3 < t->sp; i += 4) {
				double x1 = o->cx + t->stack[i], y1 = o->cy + dy1;
				double x2 = x1 + t->stack[i + 1], y2 = y1 + t->stack[i + 2];

				curveTo(o, x1, y1, x2, y2, x2 + t->stack[i + 3], y2);
				dy1 = 0;
			}
			t->sp = 0;
			break;
		}
		case 30:	/* vhcurveto */
		case 31:	/* hvcurveto */
		{
			int vertical = b0 == 30;

			for (i = 0; i + 3 < t->sp; i += 4) {
				int last = (t->sp - i == 5);
				double f = last ? t->stack[i + 4] : 0;
				double x1, y1, x2, y2, x3, y3;

				if (vertical) {
					x1 = o->cx;
					y1 = o->cy + t->stack[i];
					x2 = x1 + t->stack[i + 1];
					y2 = y1 + t->stack[i + 2];
					x3 = x2 + t->stack[i + 3];
					y3 = y2 + f;
				} else {
					x1 = o->cx + t->stack[i];
					y1 = o->cy;
					x2 = x1 + t->stack[i + 1];
					y2 = y1 + t->stack[i + 2];
					x3 = x2 + f;
					y3 = y2 + t->stack[i + 3];
				}
				curveTo(o, x1, y1, x2, y2, x3, y3);
				vertical = !vertical;
				if (last)
					i++;
			}
			t->sp = 0;
			break;
		}
		case 10:	/* callsubr */
			if (!t->font->localSubrs)
				die("callsubr without local subroutines");
			callSubr(t, t->font->localSubrs);
			break;
		case 29:	/* callgsubr */
			callSubr(t, t->font->globalSubrs);
			break;
		case 11:	/* return */
			return;
		case 14:	/* endchar */
			if (t->sp == 4 || t->sp == 5)
				die("seac accented characters are not supported");
			dropWidth(t, 0);
			closeContour(o);
			t->ended = 1;
			t->sp = 0;
			break;
		case 12:
		{
			unsigned op = u8(b, p++);
			double *s = t->stack, x0 = o->cx, y0 = o->cy;

			switch (op) {
			case 35:	/* flex */
				if (t->sp < 13)
					die("flex needs 13 operands");
				curveTo(o, x0 + s[0], y0 + s[1], x0 + s[0] + s[2], y0 + s[1] + s[3],
					x0 + s[0] + s[2] + s[4], y0 + s[1] + s[3] + s[5]);
				x0 = o->cx;
				y0 = o->cy;
				curveTo(o, x0 + s[6], y0 + s[7], x0 + s[6] + s[8], y0 + s[7] + s[9],
					x0 + s[6] + s[8] + s[10], y0 + s[7] + s[9] + s[11]);
				break;
			case 34:	/* hflex */
			{
				double y = y0;

				curveTo(o, x0 + s[0], y, x0 + s[0] + s[1], y + s[2], x0 + s[0] + s[1] + s[3],
					y + s[2]);
				x0 = o->cx;
				curveTo(o, x0 + s[4], o->cy, x0 + s[4] + s[5], y, x0 + s[4] + s[5] + s[6], y);
				break;
			}
			case 36:	/* hflex1 */
			{
				double y = y0;
				double x1 = x0 + s[0], y1 = y0 + s[1];
				double x2 = x1 + s[2], y2 = y1 + s[3];
				double x3 = x2 + s[4], y3 = y2;
				double x4 = x3 + s[5], y4 = y3;
				double x5 = x4 + s[6], y5 = y2 + s[7];
				double x6 = x5 + s[8];

				curveTo(o, x1, y1, x2, y2, x3, y3);
				curveTo(o, x4, y4, x5, y5, x6, y);
				break;
			}
			case 37:	/* flex1 */
			{
				double x1 = x0 + s[0], y1 = y0 + s[1];
				double x2 = x1 + s[2], y2 = y1 + s[3];
				double x3 = x2 + s[4], y3 = y2 + s[5];
				double x4 = x3 + s[6], y4 = y3 + s[7];
				double x5 = x4 + s[8], y5 = y4 + s[9];
				double dx = x5 - x0, dy = y5 - y0, x6, y6;

				if (fabs(dx) > fabs(dy)) {
					x6 = x5 + s[10];
					y6 = y0;
				} else {
					x6 = x0;
					y6 = y5 + s[10];
				}
				curveTo(o, x1, y1, x2, y2, x3, y3);
				curveTo(o, x4, y4, x5, y5, x6, y6);
				break;
			}
			default:
				die("unsupported charstring operator 12 %u", op);
			}
			t->sp = 0;
			break;
		}
		default:
			die("unsupported charstring operator %u", b0);
		}
	}
}

static void glyphOutline(const Font *f, unsigned gid, Outline *o)
{
	Index cs = readIndex(&f->blob, f->charStrings);
	T2 t;
	size_t s, l;

	memset(&t, 0, sizeof(t));
	t.font = f;
	t.out = o;
	indexItem(&f->blob, &cs, gid, &s, &l);
	runCharString(&t, s, l);
	closeContour(o);
}

/* ------------------------------------------------------------------ */
/* Output                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned cp, advance;
	unsigned long offset;
} Glyph;

static void printBytes(const unsigned char *p, size_t n)
{
	size_t i;

	if (n == 0)
		printf("0");
	for (i = 0; i < n; i++)
		printf("%u,%s", p[i], (i % 24 == 23) ? "\n" : "");
}

int main(int argc, char **argv)
{
	size_t fi;
	char path[4096];
	unsigned *codepoints;
	int ncodepoints;

	if (argc != 2) {
		fprintf(stderr, "usage: genfont FONTDIR > src/fontdata.c\n");
		return 2;
	}

	printf("/* Generated by tools/genfont -- do not edit.\n"
	       " *\n"
	       " * Glyph outlines from GNU FreeFont (FreeSans, FreeMono).\n"
	       " * GNU FreeFont is free software: GPL-3.0-or-later, with the\n"
	       " * font exception: embedding the font in a document does not by\n"
	       " * itself make that document covered by the GPL.\n"
	       " */\n\n#include \"fontdata.h\"\n\n");

	for (fi = 0; fi < sizeof(faces) / sizeof(faces[0]); fi++) {
		Font font;
		Glyph *glyphs;
		int i, n = 0;

		snprintf(path, sizeof(path), "%s/%s", argv[1], faces[fi].file);
		openFont(&font, path);
		ncodepoints = faceCodepoints(faces[fi].full, &codepoints);
		glyphs = xmalloc(sizeof(Glyph) * (size_t)ncodepoints);
		pathLen = 0;
		for (i = 0; i < ncodepoints; i++) {
			unsigned cp = codepoints[i], gid = glyphIndex(&font, cp);
			Outline o;
			size_t start = pathLen;

			if (gid == 0)
				continue;
			memset(&o, 0, sizeof(o));
			glyphOutline(&font, gid, &o);
			if (o.commands == 0 && cp != 0x20 && cp != 0xA0 && !(cp >= 0x2000 && cp <= 0x200A)) {
				pathLen = start;	/* an empty glyph for a printing character */
				continue;
			}
			putByte(OP_END);
			glyphs[n].cp = cp;
			glyphs[n].advance = advanceOf(&font, gid);
			glyphs[n].offset = (unsigned long)start;
			n++;
		}
		printf("static const unsigned char paths_%s_%d[%lu] = {\n", faces[fi].family, faces[fi].style,
		       (unsigned long)(pathLen ? pathLen : 1));
		printBytes(pathData, pathLen);
		printf("\n};\n\n");
		printf("static const W_OutlineGlyph glyphs_%s_%d[%d] = {\n", faces[fi].family,
		       faces[fi].style, n);
		for (i = 0; i < n; i++)
			printf("{0x%04X,%u,%lu},%s", glyphs[i].cp, glyphs[i].advance, glyphs[i].offset,
			       (i % 4 == 3) ? "\n" : "");
		printf("\n};\n\n");
		fprintf(stderr, "genfont: %s: %d glyphs, %lu bytes of outlines\n", faces[fi].file, n,
			(unsigned long)pathLen);
		faces[fi].unitsPerEm = (int)font.unitsPerEm;
		faces[fi].ascender = font.ascender;
		faces[fi].descender = font.descender;
		free(glyphs);
		free(codepoints);
		free(font.blob.data);
	}

	printf("const W_FaceData W_BuiltinFaces[] = {\n");
	for (fi = 0; fi < sizeof(faces) / sizeof(faces[0]); fi++)
		printf("{\"%s\",%d,%d,%d,%d,sizeof(glyphs_%s_%d)/sizeof(W_OutlineGlyph),glyphs_%s_%d,paths_%s_%d},\n",
		       faces[fi].family, faces[fi].style, faces[fi].unitsPerEm, faces[fi].ascender,
		       faces[fi].descender, faces[fi].family, faces[fi].style, faces[fi].family,
		       faces[fi].style, faces[fi].family, faces[fi].style);
	printf("};\n\nconst int W_BuiltinFaceCount = %d;\n", (int)(sizeof(faces) / sizeof(faces[0])));
	free(pathData);
	return 0;
}
