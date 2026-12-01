/*
 * mkfonts.c -- makes the fonts of Waymaker from free fonts
 *
 * Maintainer tool, as genfont: its output is committed in data/fonts, so
 * nothing but make and a C99 compiler builds libwings. It copies a
 * TrueType or OpenType font (.ttf, .otf) under another family name:
 *
 *   mkfonts IN OUT FROM TO [FROM TO]...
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
 * Waymaker Sans is Noto Sans and Waymaker Mono is Adwaita Mono, both under
 * the SIL Open Font License 1.1, which reserves neither name and lets
 * renamed copies be redistributed with their license (data/fonts/OFL.txt).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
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
	int a;

	if (argc < 5 || (argc - 3) % 2 != 0 || (argc - 3) / 2 > MAX_PAIRS) {
		fprintf(stderr, "usage: mkfonts IN OUT FROM TO [FROM TO]...\n");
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
