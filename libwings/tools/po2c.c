/*
 * po2c.c -- gettext .po files into a table of C for WMAddCatalogs()
 *
 *   po2c NAME OUT.c po/de.po po/pt_BR.po ...
 *   po2c -x OUT.pot file.c ...      the texts marked _("...") and N_("...")
 *
 * writes `const WMCatalog NAME[]`, one catalog a file (its language the
 * name of the file), its msgid, msgstr pairs sorted by msgid (strcmp, as
 * WMLocalizedString() searches them), the list ended by a NULL language.
 * Entries marked fuzzy, untranslated (msgstr ""), the header (msgid "")
 * and obsolete ones (#~) are left out; msgctxt and plurals are not used by
 * Waymaker and are refused. C99, no gettext tools: the build needs none.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char *id, *str;
} Pair;

typedef struct {
	char lang[64];
	Pair *pairs;
	int n, cap;
} Catalog;

static const char *file;
static int lineNo;

static void die(const char *what)
{
	fprintf(stderr, "po2c: %s:%d: %s\n", file, lineNo, what);
	exit(1);
}

static char *dupn(const char *s, size_t n)
{
	char *d = malloc(n + 1);

	if (d == NULL)
		die("out of memory");
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

/* the text of "..." at p appended to *buf, its escapes undone */
static void appendQuoted(const char *p, char **buf, size_t *len)
{
	char *out;
	size_t n = *len;

	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '"')
		die("a quoted string expected");
	p++;
	out = realloc(*buf, n + strlen(p) + 1);
	if (out == NULL)
		die("out of memory");
	while (*p && *p != '"') {
		char c = *p++;

		if (c == '\\') {
			c = *p++;
			switch (c) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			default: die("an unknown escape");
			}
		}
		out[n++] = c;
	}
	if (*p != '"')
		die("an unterminated string");
	out[n] = 0;
	*buf = out;
	*len = n;
}

static void add(Catalog *c, char *id, char *str)
{
	if (c->n == c->cap) {
		c->cap = c->cap ? c->cap * 2 : 256;
		c->pairs = realloc(c->pairs, sizeof(Pair) * (size_t)c->cap);
		if (c->pairs == NULL)
			die("out of memory");
	}
	c->pairs[c->n].id = id;
	c->pairs[c->n].str = str;
	c->n++;
}

static void readPo(Catalog *c, const char *path)
{
	FILE *f = fopen(path, "r");
	char line[8192];
	char *id = NULL, *str = NULL, **cur = NULL;
	size_t idLen = 0, strLen = 0, *curLen = NULL;
	int fuzzy = 0, nextFuzzy = 0;

	file = path;
	lineNo = 0;
	if (f == NULL)
		die("cannot be read");
	for (;;) {
		char *got = fgets(line, sizeof(line), f);
		size_t l;

		lineNo++;
		if (got) {
			l = strlen(line);
			while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
				line[--l] = 0;
		}
		/* an entry ends at a blank line, the next msgid, a comment or the end */
		if (got == NULL || line[0] == 0 || line[0] == '#' || strncmp(line, "msgid ", 6) == 0) {
			if (id && str) {
				if (!fuzzy && *id && *str)
					add(c, id, str);
				else {
					free(id);
					free(str);
				}
				id = str = NULL;
				cur = NULL;
				fuzzy = 0;
			}
		}
		if (got == NULL)
			break;
		if (line[0] == '#') {
			if (strncmp(line, "#,", 2) == 0 && strstr(line, "fuzzy"))
				nextFuzzy = 1;
			continue;
		}
		if (line[0] == 0)
			continue;
		if (strncmp(line, "msgctxt", 7) == 0 || strncmp(line, "msgid_plural", 12) == 0 ||
		    strncmp(line, "msgstr[", 7) == 0)
			die("msgctxt and plural forms are not supported");
		if (strncmp(line, "msgid ", 6) == 0) {
			free(id);
			id = NULL;
			idLen = 0;
			appendQuoted(line + 6, &id, &idLen);
			cur = &id;
			curLen = &idLen;
			fuzzy = nextFuzzy;
			nextFuzzy = 0;
		} else if (strncmp(line, "msgstr ", 7) == 0) {
			if (id == NULL)
				die("msgstr without msgid");
			free(str);
			str = NULL;
			strLen = 0;
			appendQuoted(line + 7, &str, &strLen);
			cur = &str;
			curLen = &strLen;
		} else if (line[0] == '"') {
			if (cur == NULL)
				die("a string outside an entry");
			appendQuoted(line, cur, curLen);
		} else {
			die("a line not understood");
		}
	}
	fclose(f);
}

static int byId(const void *a, const void *b)
{
	return strcmp(((const Pair *)a)->id, ((const Pair *)b)->id);
}

static void writeC(FILE *out, const char *s)
{
	fputc('"', out);
	for (; *s; s++) {
		unsigned char ch = (unsigned char)*s;

		if (ch == '"' || ch == '\\')
			fprintf(out, "\\%c", ch);
		else if (ch == '\n')
			fputs("\\n", out);
		else if (ch == '\t')
			fputs("\\t", out);
		else if (ch == '?' && s[1] == '?')
			fputs("?\"\"", out);	/* no trigraphs */
		else
			fputc(ch, out);
	}
	fputc('"', out);
}

/* --- -x: the marked texts of the sources, as a template ---------------------------- */

static int known(Catalog *c, const char *id)
{
	int i;

	for (i = 0; i < c->n; i++)
		if (strcmp(c->pairs[i].id, id) == 0)
			return 1;
	return 0;
}

/* a C string literal at *pp (adjacent ones joined): its text, NULL when none */
static char *literal(const char **pp)
{
	const char *p = *pp;
	char *buf = NULL;
	size_t n = 0;

	for (;;) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (*p != '"')
			break;
		p++;
		while (*p && *p != '"') {
			char c = *p++;

			if (c == '\\') {
				c = *p++;
				switch (c) {
				case 'n': c = '\n'; break;
				case 't': c = '\t'; break;
				case '"': c = '"'; break;
				case '\\': c = '\\'; break;
				case 'x': {	/* a byte: \xHH */
					unsigned v = 0;
					int k;

					for (k = 0; k < 2 && isxdigit((unsigned char)*p); k++, p++)
						v = v * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
					c = (char)v;
					break;
				}
				case 'u': {	/* a code point: \uXXXX, in UTF-8 */
					unsigned v = 0;
					int k;

					for (k = 0; k < 4 && isxdigit((unsigned char)*p); k++, p++)
						v = v * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
					buf = realloc(buf, n + 4);
					if (buf == NULL)
						die("out of memory");
					if (v >= 0x800) {
						buf[n++] = (char)(0xE0 | (v >> 12));
						buf[n++] = (char)(0x80 | ((v >> 6) & 0x3F));
					} else if (v >= 0x80) {
						buf[n++] = (char)(0xC0 | (v >> 6));
					} else {
						buf[n] = 0;
						c = (char)v;
						break;
					}
					c = (char)(0x80 | (v & 0x3F));
					break;
				}
				default: break;
				}
			}
			buf = realloc(buf, n + 2);
			if (buf == NULL)
				die("out of memory");
			buf[n++] = c;
			buf[n] = 0;
		}
		if (*p == '"')
			p++;
	}
	*pp = p;
	return buf;
}

static void extract(Catalog *c, const char *path)
{
	FILE *f = fopen(path, "r");
	char *src;
	long size;
	const char *p;

	file = path;
	if (f == NULL || fseek(f, 0, SEEK_END) != 0)
		die("cannot be read");
	size = ftell(f);
	if (size < 0 || fseek(f, 0, SEEK_SET) != 0)
		die("cannot be read");
	src = malloc((size_t)size + 1);
	if (src == NULL || fread(src, 1, (size_t)size, f) != (size_t)size)
		die("cannot be read");
	src[size] = 0;
	fclose(f);
	for (p = src; *p; p++) {
		const char *q;
		char *text;

		if (p[0] == '/' && p[1] == '*') {	/* comments say _() too */
			const char *end = strstr(p + 2, "*/");

			if (end == NULL)
				break;
			p = end + 1;
			continue;
		}
		if (*p == '"' || *p == '\'') {	/* not inside literals */
			char quote = *p;

			for (p++; *p && *p != quote; p++)
				if (*p == '\\' && p[1])
					p++;
			if (*p == 0)
				break;
			continue;
		}
		if (*p == '_' && p[1] == '(')
			q = p + 2;
		else if (*p == 'N' && p[1] == '_' && p[2] == '(')
			q = p + 3;
		else
			continue;
		if (p > src && (p[-1] == '_' || (p[-1] >= 'a' && p[-1] <= 'z') || (p[-1] >= 'A' && p[-1] <= 'Z') ||
				(p[-1] >= '0' && p[-1] <= '9')))
			continue;
		text = literal(&q);
		if (text && *text && !known(c, text))
			add(c, text, dupn("", 0));
		else
			free(text);
		p = q - 1;
	}
	free(src);
}

static int extractMain(int argc, char **argv)
{
	Catalog c;
	FILE *out;
	int i;

	memset(&c, 0, sizeof(c));
	for (i = 3; i < argc; i++)
		extract(&c, argv[i]);
	out = fopen(argv[2], "w");
	if (out == NULL) {
		fprintf(stderr, "po2c: %s cannot be written\n", argv[2]);
		return 1;
	}
	fputs("msgid \"\"\nmsgstr \"Content-Type: text/plain; charset=UTF-8\\n\"\n", out);
	for (i = 0; i < c.n; i++) {
		fputs("\nmsgid ", out);
		writeC(out, c.pairs[i].id);
		fputs("\nmsgstr \"\"\n", out);
	}
	fclose(out);
	return 0;
}

int main(int argc, char **argv)
{
	Catalog *cats;
	FILE *out;
	int i, k;

	if (argc >= 3 && strcmp(argv[1], "-x") == 0)
		return extractMain(argc, argv);
	if (argc < 3) {
		fprintf(stderr, "usage: po2c NAME OUT.c [LANG.po...] | po2c -x OUT.pot FILE.c...\n");
		return 2;
	}
	cats = calloc((size_t)argc, sizeof(Catalog));
	if (cats == NULL)
		return 1;
	for (i = 3; i < argc; i++) {
		const char *base = strrchr(argv[i], '/'), *dot;
		Catalog *c = &cats[i - 3];

		base = base ? base + 1 : argv[i];
		dot = strrchr(base, '.');
		snprintf(c->lang, sizeof(c->lang), "%.*s", (int)(dot ? (size_t)(dot - base) : strlen(base)), base);
		readPo(c, argv[i]);
		qsort(c->pairs, (size_t)c->n, sizeof(Pair), byId);
		for (k = 1; k < c->n; k++)
			if (strcmp(c->pairs[k - 1].id, c->pairs[k].id) == 0) {
				fprintf(stderr, "po2c: %s: \"%s\" twice\n", argv[i], c->pairs[k].id);
				return 1;
			}
	}
	out = fopen(argv[2], "w");
	if (out == NULL) {
		fprintf(stderr, "po2c: %s cannot be written\n", argv[2]);
		return 1;
	}
	fprintf(out, "/* made by po2c from the .po files: do not edit */\n#include <WINGs/WUtil.h>\n\n");
	for (i = 3; i < argc; i++) {
		Catalog *c = &cats[i - 3];

		fprintf(out, "static const char *const %s_%d[] = {\n", argv[1], i - 3);
		for (k = 0; k < c->n; k++) {
			fputc('\t', out);
			writeC(out, c->pairs[k].id);
			fputs(", ", out);
			writeC(out, c->pairs[k].str);
			fputs(",\n", out);
		}
		if (c->n == 0)
			fputs("\tNULL\n", out);
		fputs("};\n\n", out);
	}
	fprintf(out, "const WMCatalog %s[] = {\n", argv[1]);
	for (i = 3; i < argc; i++)
		fprintf(out, "\t{ \"%s\", %d, %s_%d },\n", cats[i - 3].lang, cats[i - 3].n, argv[1], i - 3);
	fputs("\t{ NULL, 0, NULL }\n};\n", out);
	fclose(out);
	return 0;
}
