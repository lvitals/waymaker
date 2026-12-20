/*
 * gengrapheme.c -- what the grapheme cluster boundaries of Unicode (UAX #29)
 * need of each code point, as a C table
 *
 *   tools/gengrapheme GraphemeBreakProperty.txt emoji-data.txt \
 *           DerivedCoreProperties.txt > src/graphemeclass.c
 *
 * From the Unicode Character Database (https://www.unicode.org/Public/<version>/ucd/):
 * Grapheme_Cluster_Break (auxiliary/GraphemeBreakProperty.txt),
 * Extended_Pictographic (emoji/emoji-data.txt) and Indic_Conjunct_Break
 * (the InCB lines of DerivedCoreProperties.txt). Written as the ranges of
 * code points that have any of them (Other, not pictographic, no InCB
 * elsewhere), sorted, for a binary search (grapheme.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define VERSION_PREFIX "# GraphemeBreakProperty-"

/* the Grapheme_Cluster_Break values, as in grapheme.h (W_GCB_...) */
static const char *const breakNames[] = {
	"Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend",
	"SpacingMark", "L", "V", "T", "LV", "LVT"
};
#define BREAK_COUNT ((int)(sizeof(breakNames) / sizeof(breakNames[0])))
static const char *const breakConstants[] = {
	"OTHER", "CR", "LF", "CONTROL", "EXTEND", "ZWJ", "RI", "PREPEND",
	"SPACING_MARK", "L", "V", "T", "LV", "LVT"
};

/* the Indic_Conjunct_Break values, None first */
static const char *const conjunctNames[] = { "None", "Linker", "Consonant", "Extend" };
#define CONJUNCT_COUNT ((int)(sizeof(conjunctNames) / sizeof(conjunctNames[0])))

static unsigned char breaks[CODE_POINTS];
static unsigned char pictographic[CODE_POINTS];
static unsigned char conjuncts[CODE_POINTS];

/* a field of a data line: its text, spaces around it dropped, into out */
static const char *field(const char *s, char *out, size_t size)
{
	size_t n = 0;

	while (*s == ' ' || *s == '\t')
		s++;
	while (*s && *s != ';' && *s != '#' && *s != '\n' && n + 1 < size)
		out[n++] = *s++;
	while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t'))
		n--;
	out[n] = 0;
	return s;
}

/* "1F1E6..1F1FF ; Regional_Indicator": the range and the fields after it; 0 when the line is not one */
static int parseLine(const char *s, unsigned long *first, unsigned long *last, char *value, char *extra)
{
	char *end;

	*value = *extra = 0;
	if (*s == '#')
		return 0;
	*first = *last = strtoul(s, &end, 16);
	if (end == s)
		return 0;
	if (end[0] == '.' && end[1] == '.')
		*last = strtoul(end + 2, &end, 16);
	while (*end == ' ' || *end == '\t')
		end++;
	if (*end != ';' || *last >= CODE_POINTS || *first > *last)
		return 0;
	s = field(end + 1, value, 64);
	if (*s == ';')
		field(s + 1, extra, 64);
	return 1;
}

static int named(const char *const *names, int count, const char *s)
{
	for (int i = 0; i < count; i++)
		if (strcmp(s, names[i]) == 0)
			return i;
	return -1;
}

static FILE *openData(const char *path)
{
	FILE *f = fopen(path, "r");

	if (f == NULL)
		perror(path);
	return f;
}

int main(int argc, char **argv)
{
	char line[LINE_MAX_BYTES], version[64] = "?", value[64], extra[64];
	unsigned long first, last, start = 0;
	int ranges = 0, v;
	FILE *f;

	if (argc != 4) {
		fprintf(stderr, "usage: %s GraphemeBreakProperty.txt emoji-data.txt DerivedCoreProperties.txt"
			" > src/graphemeclass.c\n", argv[0]);
		return 1;
	}
	if ((f = openData(argv[1])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0)
			sscanf(line + strlen(VERSION_PREFIX), "%63[0-9.]", version);
		if (parseLine(line, &first, &last, value, extra) && (v = named(breakNames, BREAK_COUNT, value)) >= 0)
			memset(breaks + first, v, last - first + 1);
	}
	fclose(f);
	if ((f = openData(argv[2])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f))
		if (parseLine(line, &first, &last, value, extra) && strcmp(value, "Extended_Pictographic") == 0)
			memset(pictographic + first, 1, last - first + 1);
	fclose(f);
	if ((f = openData(argv[3])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f))
		if (parseLine(line, &first, &last, value, extra) && strcmp(value, "InCB") == 0 &&
		    (v = named(conjunctNames, CONJUNCT_COUNT, extra)) > 0)
			memset(conjuncts + first, v, last - first + 1);
	fclose(f);
	if (version[strlen(version) - 1] == '.')
		version[strlen(version) - 1] = 0;

	printf("/* made by tools/gengrapheme from Unicode %s: do not edit */\n", version);
	printf("#include \"grapheme.h\"\n\nconst W_GraphemeRange W_GraphemeRanges[] = {\n");
	for (unsigned long cp = 1; cp <= CODE_POINTS; cp++) {
		if (cp < CODE_POINTS && breaks[cp] == breaks[start] && pictographic[cp] == pictographic[start] &&
		    conjuncts[cp] == conjuncts[start])
			continue;
		if (breaks[start] || pictographic[start] || conjuncts[start]) {
			printf("\t{ 0x%04lX, 0x%04lX, W_GCB_%s, %s, W_INCB_%s },\n", start, cp - 1,
			       breakConstants[breaks[start]], pictographic[start] ? "1" : "0",
			       conjuncts[start] == 0 ? "NONE" : conjuncts[start] == 1 ? "LINKER" :
			       conjuncts[start] == 2 ? "CONSONANT" : "EXTEND");
			ranges++;
		}
		start = cp;
	}
	printf("};\n\nconst int W_GraphemeRangeCount = %d;\n", ranges);
	return 0;
}
