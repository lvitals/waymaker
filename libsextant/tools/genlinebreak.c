/*
 * genlinebreak.c -- what the line breaking of Unicode (UAX #14) needs of
 * each code point, as a C table
 *
 *   tools/genlinebreak UCD > core/linebreakdata.c
 *
 * UCD the directory of the Unicode Character Database
 * (https://www.unicode.org/Public/<version>/ucd/), from which it reads
 * LineBreak.txt (the Line_Break class), EastAsianWidth.txt (F, W and H:
 * the $EastAsian of the rules), emoji/emoji-data.txt
 * (Extended_Pictographic) and extracted/DerivedGeneralCategory.txt (Pi
 * and Pf for the quotation marks, Mn and Mc for the classes SA resolves
 * to, Cn for unassigned pictographs). The @missing lines first, then the
 * data lines. Written as the ranges of code points whose class and flags
 * are not those of most letters (AL, none), sorted, for a binary search
 * (linebreak.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define PATH_MAX_BYTES 4096
#define VERSION_PREFIX "# LineBreak-"

/* the classes of Line_Break, in the order of the enum of linebreakP.h */
static const char *const classNames[] = {
	"AI", "AK", "AL", "AP", "AS", "B2", "BA", "BB", "BK", "CB", "CJ", "CL", "CM", "CP", "CR", "EB", "EM",
	"EX", "GL", "H2", "H3", "HL", "HY", "ID", "IN", "IS", "JL", "JT", "JV", "LF", "NL", "NS", "NU", "OP",
	"PO", "PR", "QU", "RI", "SA", "SG", "SP", "SY", "VF", "VI", "WJ", "XX", "ZW", "ZWJ"
};
#define CLASS_COUNT ((int)(sizeof(classNames) / sizeof(classNames[0])))
#define CLASS_AL 2
#define CLASS_XX 45

/* the flags, as linebreakP.h names them */
#define FLAG_EAST_ASIAN 1
#define FLAG_INITIAL 2
#define FLAG_FINAL 4
#define FLAG_UNASSIGNED_PICTOGRAPH 8
#define FLAG_MARK 16
static const char *const flagNames[] = {
	"W_LB_EAST_ASIAN", "W_LB_INITIAL", "W_LB_FINAL", "W_LB_UNASSIGNED_PICTOGRAPH", "W_LB_MARK"
};
#define FLAG_COUNT ((int)(sizeof(flagNames) / sizeof(flagNames[0])))

static unsigned char classes[CODE_POINTS], flags[CODE_POINTS];
/* what the other files say, before it becomes flags */
static unsigned char eastAsian[CODE_POINTS], pictographic[CODE_POINTS];
static char category[CODE_POINTS][2];

/* the value after the ";" of a data line, spaces around it skipped, into value (size bytes) */
static void fieldValue(const char *s, char *value, size_t size)
{
	size_t n;

	while (*s == ' ' || *s == '\t')
		s++;
	for (n = 0; s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '#' && s[n] != '\n' && n + 1 < size; n++)
		value[n] = s[n];
	value[n] = 0;
}

/* "0590..05FF; R" or "0041 ; L": its range and value; 0 when the line is not one */
static int parseRange(const char *s, unsigned long *first, unsigned long *last, char *value, size_t size)
{
	char *end;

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
	fieldValue(end + 1, value, size);
	return 1;
}

typedef void (*SetFunction)(unsigned long first, unsigned long last, const char *value);

static void setClass(unsigned long first, unsigned long last, const char *value)
{
	for (int i = 0; i < CLASS_COUNT; i++)
		if (strcmp(value, classNames[i]) == 0) {
			memset(classes + first, i, last - first + 1);
			return;
		}
	fprintf(stderr, "genlinebreak: unknown class %s\n", value);
	exit(1);
}

static void setEastAsian(unsigned long first, unsigned long last, const char *value)
{
	int wide = strcmp(value, "F") == 0 || strcmp(value, "W") == 0 || strcmp(value, "H") == 0;

	memset(eastAsian + first, wide, last - first + 1);
}

static void setPictographic(unsigned long first, unsigned long last, const char *value)
{
	if (strcmp(value, "Extended_Pictographic") == 0)
		memset(pictographic + first, 1, last - first + 1);
}

static void setCategory(unsigned long first, unsigned long last, const char *value)
{
	for (unsigned long cp = first; cp <= last; cp++)
		memcpy(category[cp], value, 2);
}

/* a file of the database read into set: @missing lines, then data lines; *version from its first line when asked */
static void readFile(const char *dir, const char *name, SetFunction set, char *version, size_t versionSize)
{
	char path[PATH_MAX_BYTES], line[LINE_MAX_BYTES], value[64];
	unsigned long first, last;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((f = fopen(path, "r")) == NULL) {
		fprintf(stderr, "genlinebreak: cannot read %s\n", path);
		exit(1);
	}
	for (int pass = 0; pass < 2; pass++) {
		rewind(f);
		while (fgets(line, sizeof(line), f)) {
			const char *missing = strstr(line, "@missing:");

			if (pass == 0 && version && strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0) {
				char format[32];

				snprintf(format, sizeof(format), "%%%zu[0-9.]", versionSize - 1);
				sscanf(line + strlen(VERSION_PREFIX), format, version);
			}
			if (pass == 0 && missing && parseRange(missing + strlen("@missing:"), &first, &last, value, sizeof(value)))
				set(first, last, value);
			else if (pass == 1 && line[0] != '#' && parseRange(line, &first, &last, value, sizeof(value)))
				set(first, last, value);
		}
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	char version[64] = "?";
	unsigned long start = 0;
	int ranges = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: %s UCD > core/linebreakdata.c\n", argv[0]);
		return 1;
	}
	memset(classes, CLASS_XX, sizeof(classes));
	for (unsigned long cp = 0; cp < CODE_POINTS; cp++)
		memcpy(category[cp], "Cn", 2);
	readFile(argv[1], "LineBreak.txt", setClass, version, sizeof(version));
	readFile(argv[1], "EastAsianWidth.txt", setEastAsian, NULL, 0);
	readFile(argv[1], "emoji/emoji-data.txt", setPictographic, NULL, 0);
	readFile(argv[1], "extracted/DerivedGeneralCategory.txt", setCategory, NULL, 0);
	if (version[0] && version[strlen(version) - 1] == '.')
		version[strlen(version) - 1] = 0;

	for (unsigned long cp = 0; cp < CODE_POINTS; cp++) {
		const char *gc = category[cp];

		flags[cp] = (eastAsian[cp] ? FLAG_EAST_ASIAN : 0)
		    | (memcmp(gc, "Pi", 2) == 0 ? FLAG_INITIAL : 0)
		    | (memcmp(gc, "Pf", 2) == 0 ? FLAG_FINAL : 0)
		    | (pictographic[cp] && memcmp(gc, "Cn", 2) == 0 ? FLAG_UNASSIGNED_PICTOGRAPH : 0)
		    | (memcmp(gc, "Mn", 2) == 0 || memcmp(gc, "Mc", 2) == 0 ? FLAG_MARK : 0);
	}

	printf("/* made by tools/genlinebreak from Unicode %s: do not edit */\n", version);
	printf("#include \"linebreakP.h\"\n\nconst W_LineBreakRange W_LineBreakRanges[] = {\n");
	for (unsigned long cp = 1; cp <= CODE_POINTS; cp++) {
		if (cp < CODE_POINTS && classes[cp] == classes[start] && flags[cp] == flags[start])
			continue;
		if (classes[start] != CLASS_AL || flags[start] != 0) {
			printf("\t{ 0x%04lX, 0x%04lX, W_LB_%s, ", start, cp - 1, classNames[classes[start]]);
			if (flags[start] == 0)
				printf("0");
			for (int f = 0, n = 0; f < FLAG_COUNT; f++)
				if (flags[start] & (1 << f))
					printf("%s%s", n++ ? " | " : "", flagNames[f]);
			printf(" },\n");
			ranges++;
		}
		start = cp;
	}
	printf("};\n\nconst int W_LineBreakRangeCount = %d;\n", ranges);
	return 0;
}
