/*
 * gencasemap.c -- the case mappings of Unicode (3.13) as C tables
 *
 *   tools/gencasemap UCD > core/casemapdata.c
 *
 * UCD the directory of the Unicode Character Database
 * (https://www.unicode.org/Public/<version>/ucd/), from which it reads
 * UnicodeData.txt (the simple uppercase, lowercase and titlecase
 * mappings, fields 12 to 14) and SpecialCasing.txt (the full mappings
 * of one code point to several, those without conditions: ß to SS, the
 * ligatures, the Greek with ypogegrammeni...). Written as two tables
 * sorted by code point for a binary search (casemap.c): the code points
 * that have a simple mapping, and those that have a full one; a mapping
 * to the code point itself written as 0.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define PATH_MAX_BYTES 4096
#define FULL_MAX 3		/* the most code points a full mapping gives (W_CASE_MAX of casemapP.h) */
#define FIELDS 15		/* of a line of UnicodeData.txt */
#define VERSION_PREFIX "# SpecialCasing-"

typedef struct {
	unsigned upper, lower, title;
} Simple;

typedef struct {
	unsigned cp;
	unsigned map[3][FULL_MAX];	/* upper, lower, title */
	int count[3];
} Full;

static Simple *simple;
static Full *full;
static int fullCount;
static char version[64] = "?";

static FILE *openIn(const char *dir, const char *name)
{
	char path[PATH_MAX_BYTES];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "r");
	if (f == NULL) {
		perror(path);
		exit(1);
	}
	return f;
}

/* a field of hex code points separated by spaces: how many, into out */
static int codePoints(const char *field, unsigned *out, int max)
{
	int n = 0;
	char *end;

	while (*field) {
		unsigned long v = strtoul(field, &end, 16);

		if (end == field)
			break;
		if (n == max || v >= CODE_POINTS) {
			fprintf(stderr, "gencasemap: a mapping of more than %d code points, or out of range: %s\n", max,
				field);
			exit(1);
		}
		out[n++] = (unsigned)v;
		field = end;
		while (*field == ' ')
			field++;
	}
	return n;
}

static void readUnicodeData(const char *dir)
{
	FILE *f = openIn(dir, "UnicodeData.txt");
	char line[LINE_MAX_BYTES];

	while (fgets(line, sizeof(line), f)) {
		char *fields[FIELDS], *s = line;
		unsigned cp, v;
		int n = 0;

		while (n < FIELDS) {
			fields[n++] = s;
			s = strchr(s, ';');
			if (s == NULL)
				break;
			*s++ = 0;
		}
		if (n < FIELDS)
			continue;
		fields[FIELDS - 1][strcspn(fields[FIELDS - 1], "\r\n")] = 0;
		cp = (unsigned)strtoul(fields[0], NULL, 16);
		if (cp >= CODE_POINTS)
			continue;
		if (codePoints(fields[12], &v, 1) == 1)
			simple[cp].upper = v;
		if (codePoints(fields[13], &v, 1) == 1)
			simple[cp].lower = v;
		if (codePoints(fields[14], &v, 1) == 1)
			simple[cp].title = v;
	}
	fclose(f);
}

/* the unconditional lines of SpecialCasing.txt: code; lower; title; upper; (# comment) */
static void readSpecialCasing(const char *dir)
{
	FILE *f = openIn(dir, "SpecialCasing.txt");
	char line[LINE_MAX_BYTES];

	while (fgets(line, sizeof(line), f)) {
		char *fields[5], *s = line, *hash;
		int n = 0;
		Full *e;

		/* "# SpecialCasing-16.0.0.txt": the version between the prefix and ".txt" */
		if (strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0 && strstr(line, ".txt")) {
			const char *start = line + strlen(VERSION_PREFIX);

			snprintf(version, sizeof(version), "%.*s", (int)(strstr(line, ".txt") - start), start);
		}
		hash = strchr(line, '#');
		if (hash)
			*hash = 0;
		while (n < 5 && s) {
			fields[n++] = s;
			s = strchr(s, ';');
			if (s)
				*s++ = 0;
		}
		if (n < 4)
			continue;
		/* a fifth field, not blank: a condition (Final_Sigma, a language): left to the caller */
		if (n == 5 && strspn(fields[4], " \t\r\n") != strlen(fields[4]))
			continue;
		full = realloc(full, sizeof(Full) * (size_t)(fullCount + 1));
		e = &full[fullCount++];
		memset(e, 0, sizeof(*e));
		e->cp = (unsigned)strtoul(fields[0], NULL, 16);
		while (*fields[1] == ' ')
			fields[1]++;
		while (*fields[2] == ' ')
			fields[2]++;
		while (*fields[3] == ' ')
			fields[3]++;
		e->count[1] = codePoints(fields[1], e->map[1], FULL_MAX);
		e->count[2] = codePoints(fields[2], e->map[2], FULL_MAX);
		e->count[0] = codePoints(fields[3], e->map[0], FULL_MAX);
	}
	fclose(f);
}

static int byCodePoint(const void *a, const void *b)
{
	unsigned x = ((const Full *)a)->cp, y = ((const Full *)b)->cp;

	return x < y ? -1 : x > y;
}

/* a full mapping: its code points, those after the count 0 */
static void writeFull(const unsigned *map, int count)
{
	printf("{ ");
	for (int i = 0; i < FULL_MAX; i++)
		printf("0x%04X%s", i < count ? map[i] : 0, i + 1 < FULL_MAX ? ", " : "");
	printf(" }");
}

int main(int argc, char **argv)
{
	int count = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: %s UCD-directory > core/casemapdata.c\n", argv[0]);
		return 1;
	}
	simple = calloc(CODE_POINTS, sizeof(Simple));
	if (simple == NULL)
		return 1;
	readUnicodeData(argv[1]);
	readSpecialCasing(argv[1]);
	qsort(full, (size_t)fullCount, sizeof(Full), byCodePoint);

	printf("/* made by tools/gencasemap from Unicode %s: do not edit */\n", version);
	printf("#include \"casemapP.h\"\n\n");
	printf("const W_SimpleCase W_SimpleCases[] = {\n");
	for (unsigned cp = 0; cp < CODE_POINTS; cp++) {
		const Simple *s = &simple[cp];

		if (s->upper == 0 && s->lower == 0 && s->title == 0)
			continue;
		printf("\t{ 0x%04X, 0x%04X, 0x%04X, 0x%04X },\n", cp, s->upper, s->lower, s->title);
		count++;
	}
	printf("};\nconst int W_SimpleCaseCount = %d;\n\n", count);
	printf("const W_FullCase W_FullCases[] = {\n");
	for (int i = 0; i < fullCount; i++) {
		printf("\t{ 0x%04X, { ", full[i].cp);
		for (int k = 0; k < 3; k++) {
			writeFull(full[i].map[k], full[i].count[k]);
			printf("%s", k < 2 ? ", " : "");
		}
		printf(" } },\n");
	}
	printf("};\nconst int W_FullCaseCount = %d;\n", fullCount);
	return 0;
}
