/*
 * genjsidentifiers.c -- what the lexical grammar of ECMAScript asks of
 * each code point, as a C table
 *
 *   tools/genjsidentifiers UCD > script/jsidentdata.c
 *
 * UCD the directory of the Unicode Character Database
 * (https://www.unicode.org/Public/<version>/ucd/), from which it reads
 * DerivedCoreProperties.txt (ID_Start and ID_Continue: ECMAScript's
 * UnicodeIDStart and UnicodeIDContinue, 12.7) and
 * extracted/DerivedGeneralCategory.txt (Zs: the USP of WhiteSpace,
 * 12.2). Written as the ranges of code points that have any of them,
 * sorted, for a binary search (jslexer.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define PATH_MAX_BYTES 4096
#define VERSION_PREFIX "# DerivedCoreProperties-"

/* the flags, as jsP.h names them */
#define FLAG_ID_START 1
#define FLAG_ID_CONTINUE 2
#define FLAG_SPACE 4
static const char *const flagNames[] = { "W_JS_ID_START", "W_JS_ID_CONTINUE", "W_JS_SPACE" };
#define FLAG_COUNT ((int)(sizeof(flagNames) / sizeof(flagNames[0])))

static unsigned char flags[CODE_POINTS];

/* "0041..005A    ; ID_Start" or "00AA ; Zs": its range and value; 0 when the line is not one */
static int parseRange(const char *s, unsigned long *first, unsigned long *last, char *value, size_t size)
{
	char *end;
	size_t n;

	*first = strtoul(s, &end, 16);
	*last = *first;
	if (end == s)
		return 0;
	if (end[0] == '.' && end[1] == '.')
		*last = strtoul(end + 2, &end, 16);
	while (*end == ' ' || *end == '\t')
		end++;
	if (*end != ';' || *last >= CODE_POINTS || *first > *last)
		return 0;
	end++;
	while (*end == ' ' || *end == '\t')
		end++;
	for (n = 0; end[n] && end[n] != ' ' && end[n] != '\t' && end[n] != '#' && end[n] != '\n' && end[n] != ';'
	     && n + 1 < size; n++)
		value[n] = end[n];
	value[n] = 0;
	return 1;
}

/* the data lines of a file of the database whose value is one of names, their flag set; *version from its first
 * line when asked */
static void readFile(const char *dir, const char *file, const char *const *names, const int *flagOf, int count,
		     char *version, size_t versionSize)
{
	char path[PATH_MAX_BYTES], line[LINE_MAX_BYTES], value[64];
	unsigned long first, last;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, file);
	if ((f = fopen(path, "r")) == NULL) {
		fprintf(stderr, "genjsidentifiers: cannot read %s\n", path);
		exit(1);
	}
	while (fgets(line, sizeof(line), f)) {
		if (version && strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0) {
			char format[32];

			snprintf(format, sizeof(format), "%%%zu[0-9.]", versionSize - 1);
			sscanf(line + strlen(VERSION_PREFIX), format, version);
		}
		if (line[0] == '#' || !parseRange(line, &first, &last, value, sizeof(value)))
			continue;
		for (int i = 0; i < count; i++)
			if (strcmp(value, names[i]) == 0)
				for (unsigned long cp = first; cp <= last; cp++)
					flags[cp] |= (unsigned char)flagOf[i];
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	static const char *const coreNames[] = { "ID_Start", "ID_Continue" };
	static const int coreFlags[] = { FLAG_ID_START, FLAG_ID_CONTINUE };
	static const char *const categoryNames[] = { "Zs" };
	static const int categoryFlags[] = { FLAG_SPACE };
	char version[64] = "?";
	unsigned long start = 0;
	int ranges = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: %s UCD > script/jsidentdata.c\n", argv[0]);
		return 1;
	}
	readFile(argv[1], "DerivedCoreProperties.txt", coreNames, coreFlags, 2, version, sizeof(version));
	readFile(argv[1], "extracted/DerivedGeneralCategory.txt", categoryNames, categoryFlags, 1, NULL, 0);
	if (version[0] && version[strlen(version) - 1] == '.')
		version[strlen(version) - 1] = 0;

	printf("/* made by tools/genjsidentifiers from Unicode %s: do not edit */\n", version);
	printf("#include \"jsP.h\"\n\nconst W_JSCharRange W_JSCharRanges[] = {\n");
	for (unsigned long cp = 1; cp <= CODE_POINTS; cp++) {
		if (cp < CODE_POINTS && flags[cp] == flags[start])
			continue;
		if (flags[start] != 0) {
			printf("\t{ 0x%04lX, 0x%04lX, ", start, cp - 1);
			for (int f = 0, n = 0; f < FLAG_COUNT; f++)
				if (flags[start] & (1 << f))
					printf("%s%s", n++ ? " | " : "", flagNames[f]);
			printf(" },\n");
			ranges++;
		}
		start = cp;
	}
	printf("};\n\nconst int W_JSCharRangeCount = %d;\n", ranges);
	return 0;
}
