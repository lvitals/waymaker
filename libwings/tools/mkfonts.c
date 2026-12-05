/*
 * mkfonts.c -- makes the fonts of Waymaker from free fonts
 *
 * Maintainer tool, as genfont: its output is committed in data/fonts, so
 * nothing but make and a C99 compiler builds libwings. It copies a
 * TrueType or OpenType font (.ttf, .otf) under another family name:
 *
 *   mkfonts [-icons] IN OUT FROM TO [FROM TO]...
 *
 * Every occurrence of FROM in the names that say the family (name table
 * IDs 1, 3, 4, 6, 16, 17, 18, 20, 21, 22, 25) becomes TO, in each encoding
 * the font has (UTF-16 for Unicode and Windows, single bytes for the Mac);
 * the copyright, the license and its URL stay as they are. The trademark
 * notice (ID 7) goes with the name it was about, and a digital signature
 * (DSIG) that the change makes wrong is left out. The table checksums and
 * the head checksum adjustment are computed again. The outlines are not
 * touched: libwings draws the quote marks readable itself (fontraster.c).
 *
 * With -icons (Waymaker Mono) the icons of Waymaker's terminal programs are
 * added to it, in the Supplementary Private Use Area-B (plane 16, which
 * other fonts leave empty: a terminal in another font takes them from
 * Waymaker Mono, not the icons another font has in the BMP's Private Use
 * Area): each two cells wide, its left half at an even code point and its
 * right half at the next (U+100000 and U+100001, ...), drawn here as strokes on a grid of 16 (as the symbolic icons of
 * Waymaker): a terminal in Waymaker Mono shows them sharp, on its grid,
 * with the text.  Nothing else of the font changes.
 *
 * Waymaker Sans is Noto Sans and Waymaker Mono is Adwaita Mono, both under
 * the SIL Open Font License 1.1, which reserves neither name and lets
 * renamed copies be redistributed with their license (data/fonts/OFL.txt).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TABLES 64
#define MAX_PAIRS 8

typedef struct {
	char tag[5];
	unsigned char *data;
	unsigned long length;
} Table;

static const char *from[MAX_PAIRS], *to[MAX_PAIRS];
static int npairs;

static unsigned long be32(const unsigned char *p)
{
	return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}

static unsigned be16(const unsigned char *p)
{
	return (unsigned)p[0] << 8 | p[1];
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static void die(const char *what, const char *file)
{
	fprintf(stderr, "mkfonts: %s: %s\n", file, what);
	exit(1);
}

static unsigned char *readFile(const char *path, unsigned long *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	long n = 0;

	if (f == NULL)
		die("cannot open", path);
	if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 12 || fseek(f, 0, SEEK_SET) != 0)
		die("cannot read", path);
	buf = malloc((size_t)n);
	if (buf == NULL || fread(buf, 1, (size_t)n, f) != (size_t)n)
		die("cannot read", path);
	fclose(f);
	*size = (unsigned long)n;
	return buf;
}

/* the sum of the big endian words of a table, padded with zeros */
static unsigned long checksum(const unsigned char *p, unsigned long length)
{
	unsigned long sum = 0, i;

	for (i = 0; i + 4 <= length; i += 4)
		sum = (sum + be32(p + i)) & 0xffffffffUL;
	if (i < length) {
		unsigned char last[4] = { 0, 0, 0, 0 };

		memcpy(last, p + i, length - i);
		sum = (sum + be32(last)) & 0xffffffffUL;
	}
	return sum;
}

/* --- the names ------------------------------------------------------------------- */

static int familyName(unsigned id)
{
	static const unsigned ids[] = { 1, 3, 4, 6, 16, 17, 18, 20, 21, 22, 25 };
	size_t i;

	for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
		if (ids[i] == id)
			return 1;
	return 0;
}

/* text as the record stores it: two bytes a character (UTF-16BE) or one */
static size_t encode(const char *ascii, int wide, unsigned char *out)
{
	size_t i, n = strlen(ascii);

	for (i = 0; i < n; i++) {
		if (wide) {
			out[2 * i] = 0;
			out[2 * i + 1] = (unsigned char)ascii[i];
		} else {
			out[i] = (unsigned char)ascii[i];
		}
	}
	return wide ? 2 * n : n;
}

/* every FROM in the string becomes TO; a new string in *out */
static size_t renameString(const unsigned char *s, size_t len, int wide, unsigned char **out)
{
	size_t cap = len * 4 + 64, n = 0, i = 0;
	unsigned char *o = malloc(cap), f[256], t[256];
	int k;

	if (o == NULL)
		die("out of memory", "name");
	while (i < len) {
		int matched = 0;

		for (k = 0; k < npairs && !matched; k++) {
			size_t fl = encode(from[k], wide, f), tl = encode(to[k], wide, t);

			if (i + fl <= len && memcmp(s + i, f, fl) == 0 && (!wide || i % 2 == 0)) {
				memcpy(o + n, t, tl);
				n += tl;
				i += fl;
				matched = 1;
			}
		}
		if (!matched)
			o[n++] = s[i++];
	}
	*out = o;
	return n;
}

/* the name table again: the family renamed, the trademark left out */
static void renameTable(Table *t)
{
	const unsigned char *d = t->data;
	unsigned format, count, storage, i, langs = 0, kept = 0;
	unsigned char *out, *strings;
	size_t cap, slen = 0, head;


	if (t->length < 6)
		die("broken name table", "name");
	format = be16(d);
	count = be16(d + 2);
	storage = be16(d + 4);
	if (6 + 12UL * count > t->length)
		die("broken name table", "name");
	if (format == 1)
		langs = be16(d + 6 + 12 * count);
	cap = t->length * 4 + 1024;
	strings = malloc(cap);
	out = malloc(cap + 6 + 12UL * count + 2 + 4UL * langs);
	if (strings == NULL || out == NULL)
		die("out of memory", "name");
	for (i = 0; i < count; i++) {
		const unsigned char *r = d + 6 + 12 * i;
		unsigned platform = be16(r), id = be16(r + 6), len = be16(r + 8), off = be16(r + 10);
		const unsigned char *s = d + storage + off;
		unsigned char *renamed = NULL;
		size_t n = len;
		int wide = platform != 1;	/* the Mac's records are single bytes */

		if (id == 7)
			continue;	/* the trademark of the name that is no more */
		if (storage + (unsigned long)off + len > t->length)
			die("broken name record", "name");
		if (familyName(id))
			n = renameString(s, len, wide, &renamed);
		memcpy(out + 6 + 12 * (size_t)kept, r, 8);
		put16(out + 6 + 12 * (size_t)kept + 8, (unsigned)n);
		put16(out + 6 + 12 * (size_t)kept + 10, (unsigned)slen);
		memcpy(strings + slen, renamed ? renamed : s, n);
		slen += n;
		free(renamed);
		kept++;
	}
	/* the language tags of format 1, their strings after the others */
	if (format == 1) {
		unsigned char *lt = out + 6 + 12 * (size_t)kept;

		put16(lt, langs);
		for (i = 0; i < langs; i++) {
			const unsigned char *r = d + 6 + 12 * count + 2 + 4 * i;
			unsigned len = be16(r), off = be16(r + 2);

			put16(lt + 2 + 4 * i, len);
			put16(lt + 4 + 4 * i, (unsigned)slen);
			memcpy(strings + slen, d + storage + off, len);
			slen += len;
		}
	}
	head = 6 + 12 * (size_t)kept + (format == 1 ? 2 + 4 * (size_t)langs : 0);
	put16(out, format);
	put16(out + 2, kept);
	put16(out + 4, (unsigned)head);
	memcpy(out + head, strings, slen);
	free(strings);
	t->data = out;
	t->length = head + slen;
}

/* --- the icons (-icons) ----------------------------------------------------------- */

/*
 * An icon: strokes from (u0, v0) to (u1, v1) on a grid of 16 (u to the
 * right, v down), 1.5 wide with square ends; arcs as many short ones.  It
 * is laid on two cells of Waymaker Mono (1200 units across, the height of
 * a line from its descent to its ascent), 16 grid units 1000 font units,
 * in the middle; then cut in two at the middle of the cells.
 */
#define ICON_FIRST	0x100000UL
#define ICON_PART	600	/* a cell */
#define ICON_UNIT	62.5	/* font units a grid unit */
#define ICON_HALF	0.75	/* half the width of a stroke, in grid units */
#define MAX_STROKES	64
#define MAX_POINTS	4096
#define MAX_CONTOURS	256

typedef struct {
	double u0, v0, u1, v1;
} Stroke;

typedef struct {
	const char *name;
	int n;
	Stroke s[MAX_STROKES];
} Icon;

static Icon icons[8];
static int nicons;

static void stroke(Icon *ic, double u0, double v0, double u1, double v1)
{
	if (ic->n < MAX_STROKES) {
		ic->s[ic->n].u0 = u0;
		ic->s[ic->n].v0 = v0;
		ic->s[ic->n].u1 = u1;
		ic->s[ic->n].v1 = v1;
		ic->n++;
	}
}

/* an arc round (cu, cv), radius r, from angle a0 to a1 (radians, v down) */
static void arc(Icon *ic, double cu, double cv, double r, double a0, double a1, int steps)
{
	int k;

	for (k = 0; k < steps; k++) {
		double a = a0 + (a1 - a0) * k / steps, b = a0 + (a1 - a0) * (k + 1) / steps;

		stroke(ic, cu + r * cos(a), cv + r * sin(a), cu + r * cos(b), cv + r * sin(b));
	}
}

/* the icons, as VS Code's Explorer has them: New File, New Folder,
 * Refresh, Collapse Folders (the order of their code points) */
static void makeIcons(void)
{
	Icon *ic;
	const double pi = 3.14159265358979323846;

	ic = &icons[nicons++];	/* a page, its corner folded, a plus */
	ic->name = "new-file";
	stroke(ic, 3, 1.5, 9, 1.5);
	stroke(ic, 9, 1.5, 12.5, 5);
	stroke(ic, 9, 1.5, 9, 5);
	stroke(ic, 9, 5, 12.5, 5);
	stroke(ic, 12.5, 5, 12.5, 8.25);
	stroke(ic, 3, 1.5, 3, 14.5);
	stroke(ic, 3, 14.5, 8.25, 14.5);
	stroke(ic, 9.5, 12.25, 15, 12.25);
	stroke(ic, 12.25, 9.5, 12.25, 15);

	ic = &icons[nicons++];	/* a folder, a plus */
	ic->name = "new-folder";
	stroke(ic, 1.5, 3, 6, 3);
	stroke(ic, 6, 3, 7.5, 4.75);
	stroke(ic, 7.5, 4.75, 14.5, 4.75);
	stroke(ic, 14.5, 4.75, 14.5, 8.25);
	stroke(ic, 1.5, 3, 1.5, 13.5);
	stroke(ic, 1.5, 13.5, 8.25, 13.5);
	stroke(ic, 9.5, 12.25, 15, 12.25);
	stroke(ic, 12.25, 9.5, 12.25, 15);

	ic = &icons[nicons++];	/* a circle open at its top right, an arrow at its top */
	ic->name = "refresh";
	arc(ic, 8, 8.5, 5.5, -pi / 5, 1.5 * pi, 28);
	stroke(ic, 9.25, 3, 6.25, 0.5);
	stroke(ic, 9.25, 3, 6.25, 5.5);

	ic = &icons[nicons++];	/* a square with a minus, another behind it */
	ic->name = "collapse-all";
	stroke(ic, 5.25, 5.25, 13.75, 5.25);
	stroke(ic, 13.75, 5.25, 13.75, 13.75);
	stroke(ic, 13.75, 13.75, 5.25, 13.75);
	stroke(ic, 5.25, 13.75, 5.25, 5.25);
	stroke(ic, 7.75, 9.5, 11.25, 9.5);
	stroke(ic, 2.25, 10.5, 2.25, 2.25);
	stroke(ic, 2.25, 2.25, 10.5, 2.25);
}

typedef struct {
	double x, y;
} Pt;

/* the part of polygon p (n points) with x on one side of cut (right: x
 * >= cut), in q: how many points (Sutherland-Hodgman; p convex) */
static int clipX(const Pt *p, int n, double cut, int right, Pt *q)
{
	int i, m = 0;

	for (i = 0; i < n; i++) {
		Pt a = p[i], b = p[(i + 1) % n];
		int ina = right ? a.x >= cut : a.x <= cut, inb = right ? b.x >= cut : b.x <= cut;

		if (ina)
			q[m++] = a;
		if (ina != inb) {
			Pt c;

			c.x = cut;
			c.y = a.y + (b.y - a.y) * (cut - a.x) / (b.x - a.x);
			q[m++] = c;
		}
	}
	return m;
}

/* a glyph of the half (0 left, 1 right) of icon ic: its glyf data in out,
 * its length; its bounds and its points and contours */
static size_t iconGlyph(const Icon *ic, int half, int ascent, int descent, unsigned char *out, int *xmin,
			int *npts, int *ncont)
{
	static int px[MAX_POINTS], py[MAX_POINTS], ends[MAX_CONTOURS];
	double top = (ascent + descent) / 2.0 + 8 * ICON_UNIT, left = ICON_PART - 8 * ICON_UNIT;
	int i, k, np = 0, nc = 0, x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
	size_t len = 0;

	for (i = 0; i < ic->n; i++) {
		const Stroke *s = &ic->s[i];
		double du = s->u1 - s->u0, dv = s->v1 - s->v0, l = sqrt(du * du + dv * dv), area = 0;
		Pt quad[4], part[8];
		int m;

		if (l <= 0)
			continue;
		du /= l;
		dv /= l;
		/* the rectangle round the stroke, its ends a half width further,
		   in font units (y up) */
		{
			double au = s->u0 - du * ICON_HALF, av = s->v0 - dv * ICON_HALF;
			double bu = s->u1 + du * ICON_HALF, bv = s->v1 + dv * ICON_HALF;
			double nu = -dv * ICON_HALF, nv = du * ICON_HALF;
			double cu[4], cv[4];

			cu[0] = au + nu, cv[0] = av + nv;
			cu[1] = bu + nu, cv[1] = bv + nv;
			cu[2] = bu - nu, cv[2] = bv - nv;
			cu[3] = au - nu, cv[3] = av - nv;
			for (k = 0; k < 4; k++) {
				quad[k].x = left + cu[k] * ICON_UNIT;
				quad[k].y = top - cv[k] * ICON_UNIT;
			}
		}
		m = clipX(quad, 4, ICON_PART, half, part);
		if (m < 3)
			continue;
		/* clockwise, as TrueType fills its outer contours */
		for (k = 0; k < m; k++)
			area += part[k].x * part[(k + 1) % m].y - part[(k + 1) % m].x * part[k].y;
		if (np + m > MAX_POINTS || nc >= MAX_CONTOURS)
			break;
		for (k = 0; k < m; k++) {
			Pt pt = part[area > 0 ? m - 1 - k : k];
			int x = (int)floor(pt.x - half * ICON_PART + 0.5), y = (int)floor(pt.y + 0.5);

			px[np] = x;
			py[np] = y;
			np++;
			x0 = x < x0 ? x : x0;
			y0 = y < y0 ? y : y0;
			x1 = x > x1 ? x : x1;
			y1 = y > y1 ? y : y1;
		}
		ends[nc++] = np - 1;
	}
	*npts = np;
	*ncont = nc;
	*xmin = nc ? x0 : 0;
	if (nc == 0)
		return 0;	/* an empty glyph */
	put16(out, (unsigned)nc);
	put16(out + 2, (unsigned)(x0 & 0xffff));
	put16(out + 4, (unsigned)(y0 & 0xffff));
	put16(out + 6, (unsigned)(x1 & 0xffff));
	put16(out + 8, (unsigned)(y1 & 0xffff));
	len = 10;
	for (k = 0; k < nc; k++, len += 2)
		put16(out + len, (unsigned)ends[k]);
	put16(out + len, 0);	/* no instructions */
	len += 2;
	for (k = 0; k < np; k++)
		out[len++] = 0x01;	/* on the curve, the coordinates in two bytes */
	for (k = 0; k < np; k++, len += 2)
		put16(out + len, (unsigned)((px[k] - (k ? px[k - 1] : 0)) & 0xffff));
	for (k = 0; k < np; k++, len += 2)
		put16(out + len, (unsigned)((py[k] - (k ? py[k - 1] : 0)) & 0xffff));
	while (len % 4)
		out[len++] = 0;
	return len;
}

static Table *findTable(Table *tables, unsigned n, const char *tag)
{
	unsigned k;

	for (k = 0; k < n; k++)
		if (strcmp(tables[k].tag, tag) == 0)
			return &tables[k];
	return NULL;
}

/* a mapping of the cmap: code point to glyph */
typedef struct {
	unsigned long cp;
	unsigned gid;
} Map;

static int byCode(const void *a, const void *b)
{
	unsigned long x = ((const Map *)a)->cp, y = ((const Map *)b)->cp;

	return x < y ? -1 : x > y;
}

/* the cmap again from maps (sorted): format 4 for the BMP, format 12 for
 * all of it, the variation sequences (format 14) as they were */
static void writeCmap(Table *t, Map *maps, size_t nmaps, const unsigned char *f14, unsigned long f14len)
{
	size_t i, j, nseg = 0, ngroups = 0, f4len, f12len, cap;
	unsigned char *out, *p;
	unsigned long base, f4off, f12off, f14off;
	unsigned seg2, range = 1, sel = 0;

	/* the runs: code points and glyphs going up together */
	for (i = 0; i < nmaps; i = j) {
		for (j = i + 1; j < nmaps && maps[j].cp == maps[j - 1].cp + 1 && maps[j].gid == maps[j - 1].gid + 1; j++)
			;
		ngroups++;
		if (maps[i].cp <= 0xFFFF)
			nseg++;	/* (a run crossing 0xFFFF: cut below) */
	}
	nseg++;	/* the last segment, 0xFFFF */
	f4len = 16 + 8 * nseg;
	f12len = 16 + 12 * ngroups;
	cap = 4 + 8 * 5 + f4len + f12len + f14len + 16;
	out = calloc(1, cap);
	if (out == NULL || f4len > 65535)
		die("cmap too large", "cmap");
	put16(out, 0);
	put16(out + 2, f14 ? 5 : 4);
	base = 4 + 8UL * (f14 ? 5 : 4);
	f4off = base;
	f12off = f4off + f4len;
	f14off = f12off + f12len;
	p = out + 4;
	put16(p, 0), put16(p + 2, 3), put32(p + 4, f4off), p += 8;
	put16(p, 0), put16(p + 2, 4), put32(p + 4, f12off), p += 8;
	if (f14)
		put16(p, 0), put16(p + 2, 5), put32(p + 4, f14off), p += 8;
	put16(p, 3), put16(p + 2, 1), put32(p + 4, f4off), p += 8;
	put16(p, 3), put16(p + 2, 10), put32(p + 4, f12off);
	/* format 4: a segment for each run of the BMP, its delta */
	p = out + f4off;
	while (range * 2 <= nseg)
		range *= 2, sel++;
	seg2 = (unsigned)nseg * 2;
	put16(p, 4);
	put16(p + 2, (unsigned)f4len);
	put16(p + 4, 0);
	put16(p + 6, seg2);
	put16(p + 8, range * 2);
	put16(p + 10, sel);
	put16(p + 12, seg2 - range * 2);
	{
		unsigned char *ends = p + 14, *starts = p + 16 + seg2, *deltas = starts + seg2, *offs = deltas + seg2;
		size_t s = 0;

		for (i = 0; i < nmaps && maps[i].cp <= 0xFFFF; i = j) {
			unsigned long last;

			for (j = i + 1; j < nmaps && maps[j].cp <= 0xFFFF && maps[j].cp == maps[j - 1].cp + 1 &&
			     maps[j].gid == maps[j - 1].gid + 1; j++)
				;
			last = maps[j - 1].cp;
			if (last == 0xFFFF && s == nseg - 1)
				break;
			put16(ends + 2 * s, (unsigned)last);
			put16(starts + 2 * s, (unsigned)maps[i].cp);
			put16(deltas + 2 * s, (unsigned)((maps[i].gid - maps[i].cp) & 0xffff));
			put16(offs + 2 * s, 0);
			s++;
		}
		for (; s < nseg; s++) {	/* to the end: 0xFFFF to glyph 0 */
			put16(ends + 2 * s, 0xFFFF);
			put16(starts + 2 * s, 0xFFFF);
			put16(deltas + 2 * s, 1);
			put16(offs + 2 * s, 0);
		}
		put16(p + 14 + seg2, 0);	/* reservedPad */
	}
	/* format 12: the runs */
	p = out + f12off;
	put16(p, 12);
	put16(p + 2, 0);
	put32(p + 4, f12len);
	put32(p + 8, 0);
	put32(p + 12, ngroups);
	{
		size_t g = 0;

		for (i = 0; i < nmaps; i = j) {
			for (j = i + 1; j < nmaps && maps[j].cp == maps[j - 1].cp + 1 && maps[j].gid == maps[j - 1].gid + 1; j++)
				;
			put32(p + 16 + 12 * g, maps[i].cp);
			put32(p + 20 + 12 * g, maps[j - 1].cp);
			put32(p + 24 + 12 * g, maps[i].gid);
			g++;
		}
	}
	if (f14)
		memcpy(out + f14off, f14, f14len);
	t->data = out;
	t->length = f14off + (f14 ? f14len : 0);
}

/* the icons added: their glyphs after the others, their code points */
static void addIcons(Table *tables, unsigned n, const char *file)
{
	Table *glyf = findTable(tables, n, "glyf"), *loca = findTable(tables, n, "loca");
	Table *maxp = findTable(tables, n, "maxp"), *hmtx = findTable(tables, n, "hmtx");
	Table *hhea = findTable(tables, n, "hhea"), *head = findTable(tables, n, "head");
	Table *cmap = findTable(tables, n, "cmap");
	unsigned numGlyphs, numH, i, k, ng, maxPts, maxCont;
	unsigned char *g, *l, *h, *m, glyph[65536];
	unsigned long glen, cap;
	int ascent, descent;
	const unsigned char *f12 = NULL, *f14 = NULL;
	unsigned long f14len = 0, ngroups;
	Map *maps;
	size_t nmaps = 0;

	if (!glyf || !loca || !maxp || !hmtx || !hhea || !head || !cmap)
		die("-icons: not a TrueType font with glyf outlines", file);
	if (be16(head->data + 50) != 1)
		die("-icons: short loca", file);
	numGlyphs = be16(maxp->data + 4);
	numH = be16(hhea->data + 34);
	ascent = (short)be16(hhea->data + 4);
	descent = (short)be16(hhea->data + 6);
	maxPts = be16(maxp->data + 6);
	maxCont = be16(maxp->data + 8);
	makeIcons();
	ng = (unsigned)nicons * 2;
	/* glyf, loca, hmtx: the halves after the glyphs there are */
	glen = be32(loca->data + 4UL * numGlyphs);
	cap = glen + ng * 8192UL;
	g = malloc(cap);
	l = malloc(4UL * (numGlyphs + ng + 1));
	h = malloc(hmtx->length + 2UL * ng);
	m = malloc(maxp->length);
	if (!g || !l || !h || !m)
		die("out of memory", file);
	memcpy(g, glyf->data, glen);
	memcpy(l, loca->data, 4UL * (numGlyphs + 1));
	memcpy(h, hmtx->data, hmtx->length);
	memcpy(m, maxp->data, maxp->length);
	for (i = 0; i < ng; i++) {
		int xmin, npts, ncont;
		size_t len = iconGlyph(&icons[i / 2], (int)(i % 2), ascent, descent, glyph, &xmin, &npts, &ncont);

		if (glen + len > cap)
			die("-icons: too large", file);
		memcpy(g + glen, glyph, len);
		glen += len;
		put32(l + 4UL * (numGlyphs + i + 1), glen);
		/* its left side bearing: the advance is the last one of the
		   metrics (a cell, in a monospaced font) */
		put16(h + hmtx->length + 2 * i, (unsigned)(xmin & 0xffff));
		if ((unsigned)npts > maxPts)
			maxPts = (unsigned)npts;
		if ((unsigned)ncont > maxCont)
			maxCont = (unsigned)ncont;
	}
	if (be16(hmtx->data + 4 * (numH - 1)) != ICON_PART)
		die("-icons: not a font of cells 600 wide", file);
	put16(m + 4, numGlyphs + ng);
	put16(m + 6, maxPts);
	put16(m + 8, maxCont);
	glyf->data = g, glyf->length = glen;
	loca->data = l, loca->length = 4UL * (numGlyphs + ng + 1);
	hmtx->data = h, hmtx->length = hmtx->length + 2UL * ng;
	maxp->data = m;
	/* cmap: what format 12 maps (all of it), the icons with it */
	for (k = 0; k < be16(cmap->data + 2); k++) {
		const unsigned char *r = cmap->data + 4 + 8 * k;
		const unsigned char *sub = cmap->data + be32(r + 4);

		if (be16(sub) == 12 && f12 == NULL)
			f12 = sub;
		else if (be16(sub) == 14 && f14 == NULL) {
			f14 = sub;
			f14len = be32(sub + 2);
		}
	}
	if (f12 == NULL)
		die("-icons: no cmap of format 12", file);
	ngroups = be32(f12 + 12);
	maps = NULL;
	{
		size_t total = ng;

		for (k = 0; k < ngroups; k++)
			total += be32(f12 + 16 + 12 * k + 4) - be32(f12 + 16 + 12 * k) + 1;
		maps = malloc(total * sizeof(Map));
		if (maps == NULL)
			die("out of memory", file);
		for (k = 0; k < ngroups; k++) {
			unsigned long c, a = be32(f12 + 16 + 12 * k), b = be32(f12 + 20 + 12 * k);
			unsigned gid = (unsigned)be32(f12 + 24 + 12 * k);

			for (c = a; c <= b; c++, gid++) {
				if (c >= ICON_FIRST && c < ICON_FIRST + ng)
					die("-icons: its code points are taken", file);
				maps[nmaps].cp = c;
				maps[nmaps++].gid = gid;
			}
		}
		for (i = 0; i < ng; i++) {
			maps[nmaps].cp = ICON_FIRST + i;
			maps[nmaps++].gid = numGlyphs + i;
		}
	}
	qsort(maps, nmaps, sizeof(Map), byCode);
	writeCmap(cmap, maps, nmaps, f14, f14len);
	free(maps);
}

/* --- the file -------------------------------------------------------------------- */

static int byTag(const void *a, const void *b)
{
	return memcmp(((const Table *)a)->tag, ((const Table *)b)->tag, 4);
}

int main(int argc, char **argv)
{
	unsigned long size, sfnt, total, offset, adjust;
	unsigned char *in, *out;
	Table tables[MAX_TABLES];
	unsigned numTables, n = 0, k, power = 1, log2n = 0;
	Table *head = NULL;
	FILE *f;
	int a, withIcons = 0;

	if (argc > 1 && strcmp(argv[1], "-icons") == 0) {
		withIcons = 1;
		argv++;
		argc--;
	}
	if (argc < 5 || (argc - 3) % 2 != 0 || (argc - 3) / 2 > MAX_PAIRS) {
		fprintf(stderr, "usage: mkfonts [-icons] IN OUT FROM TO [FROM TO]...\n");
		return 2;
	}
	for (a = 3; a + 1 < argc; a += 2) {
		from[npairs] = argv[a];
		to[npairs++] = argv[a + 1];
	}
	in = readFile(argv[1], &size);
	sfnt = be32(in);
	if (sfnt != 0x00010000UL && sfnt != 0x4f54544fUL)	/* TrueType, 'OTTO' */
		die("not a TrueType or OpenType font (a collection?)", argv[1]);
	numTables = be16(in + 4);
	if (numTables > MAX_TABLES || 12 + 16UL * numTables > size)
		die("broken table directory", argv[1]);
	for (k = 0; k < numTables; k++) {
		const unsigned char *r = in + 12 + 16 * k;
		Table *t = &tables[n];

		memcpy(t->tag, r, 4);
		t->tag[4] = 0;
		t->length = be32(r + 12);
		if (be32(r + 8) + t->length > size)
			die("table out of the file", argv[1]);
		t->data = in + be32(r + 8);
		if (strcmp(t->tag, "DSIG") == 0)
			continue;	/* signed the font before: wrong now */
		if (strcmp(t->tag, "name") == 0)
			renameTable(t);
		n++;
	}
	if (withIcons)
		addIcons(tables, n, argv[1]);
	qsort(tables, n, sizeof(Table), byTag);
	while (power * 2 <= n) {
		power *= 2;
		log2n++;
	}
	total = 12 + 16UL * n;
	for (k = 0; k < n; k++)
		total += (tables[k].length + 3) & ~3UL;
	out = calloc(1, total);
	if (out == NULL)
		die("out of memory", argv[2]);
	put32(out, sfnt);
	put16(out + 4, n);
	put16(out + 6, power * 16);
	put16(out + 8, log2n);
	put16(out + 10, n * 16 - power * 16);
	offset = 12 + 16UL * n;
	for (k = 0; k < n; k++) {
		Table *t = &tables[k];
		unsigned char *r = out + 12 + 16 * k;

		memcpy(out + offset, t->data, t->length);
		if (strcmp(t->tag, "head") == 0) {
			if (t->length < 12)
				die("broken head table", argv[1]);
			head = t;
			put32(out + offset + 8, 0);	/* checkSumAdjustment: computed below */
		}
		memcpy(r, t->tag, 4);
		put32(r + 4, checksum(out + offset, t->length));
		put32(r + 8, offset);
		put32(r + 12, t->length);
		t->data = out + offset;	/* where it is now */
		offset += (t->length + 3) & ~3UL;
	}
	if (head == NULL)
		die("no head table", argv[1]);
	adjust = (0xB1B0AFBAUL - checksum(out, total)) & 0xffffffffUL;
	put32(head->data + 8, adjust);
	f = fopen(argv[2], "wb");
	if (f == NULL || fwrite(out, 1, total, f) != total || fclose(f) != 0)
		die("cannot write", argv[2]);
	free(out);
	free(in);
	return 0;
}
