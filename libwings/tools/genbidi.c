/*
 * genbidi.c -- the bidirectional classes of Unicode (UAX #9) as a C table
 *
 *   tools/genbidi DerivedBidiClass.txt > src/bidiclass.c
 *
 * From DerivedBidiClass.txt of the Unicode Character Database
 * (https://www.unicode.org/Public/<version>/ucd/extracted/): first its
 * @missing lines, the defaults of the code points not listed (the right
 * to left blocks, the noncharacters), then its data lines. Written as
 * the ranges of code points whose class is not L (the class of
 * everything not listed), sorted, for a binary search (bidi.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define VERSION_PREFIX "# DerivedBidiClass-"

/* the classes: the short names (data lines, the names of bidi.h) and the long ones (@missing lines) */
static const char *const shortNames[] = {
	"L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON",
	"LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"
};
static const char *const longNames[] = {
	"Left_To_Right", "Right_To_Left", "Arabic_Letter", "European_Number", "European_Separator",
	"European_Terminator", "Arabic_Number", "Common_Separator", "Nonspacing_Mark", "Boundary_Neutral",
	"Paragraph_Separator", "Segment_Separator", "White_Space", "Other_Neutral", "Left_To_Right_Embedding",
	"Left_To_Right_Override", "Right_To_Left_Embedding", "Right_To_Left_Override", "Pop_Directional_Format",
	"Left_To_Right_Isolate", "Right_To_Left_Isolate", "First_Strong_Isolate", "Pop_Directional_Isolate"
};
#define CLASS_COUNT ((int)(sizeof(shortNames) / sizeof(shortNames[0])))
#define CLASS_L 0

static unsigned char classes[CODE_POINTS];

/* the class named so (short or long, spaces around it ignored); -1 when none is */
static int classNamed(const char *s)
{
	char name[64];
	size_t n;

	while (*s == ' ' || *s == '\t')
		s++;
	for (n = 0; s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '#' && s[n] != '\n' && n + 1 < sizeof(name); n++)
		name[n] = s[n];
	name[n] = 0;
	for (int i = 0; i < CLASS_COUNT; i++)
		if (strcmp(name, shortNames[i]) == 0 || strcmp(name, longNames[i]) == 0)
			return i;
	return -1;
}

/* "0590..05FF; R" or "0041 ; L": the range set to its class; 0 when the line is not one */
static int setRange(const char *s)
{
	char *end;
	unsigned long first = strtoul(s, &end, 16), last = first;
	int cls;

	if (end == s)
		return 0;
	if (end[0] == '.' && end[1] == '.')
		last = strtoul(end + 2, &end, 16);
	while (*end == ' ' || *end == '\t')
		end++;
	if (*end != ';' || last >= CODE_POINTS || first > last || (cls = classNamed(end + 1)) < 0)
		return 0;
	memset(classes + first, cls, last - first + 1);
	return 1;
}

int main(int argc, char **argv)
{
	char line[LINE_MAX_BYTES], version[64] = "?";
	unsigned long start = 0;
	int ranges = 0;
	FILE *f;

	if (argc != 2 || (f = fopen(argv[1], "r")) == NULL) {
		fprintf(stderr, "usage: %s DerivedBidiClass.txt > src/bidiclass.c\n", argv[0]);
		return 1;
	}
	/* the defaults first, in the order the file gives them (later ones narrower), then the classes listed */
	for (int pass = 0; pass < 2; pass++) {
		rewind(f);
		while (fgets(line, sizeof(line), f)) {
			const char *missing = strstr(line, "@missing:");

			if (pass == 0 && strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0)
				sscanf(line + strlen(VERSION_PREFIX), "%63[0-9.]", version);
			if (pass == 0 && missing)
				setRange(missing + strlen("@missing:"));
			else if (pass == 1 && line[0] != '#')
				setRange(line);
		}
	}
	fclose(f);
	if (version[strlen(version) - 1] == '.')
		version[strlen(version) - 1] = 0;

	printf("/* made by tools/genbidi from Unicode %s: do not edit */\n", version);
	printf("#include \"bidi.h\"\n\nconst W_BidiRange W_BidiRanges[] = {\n");
	for (unsigned long cp = 1; cp <= CODE_POINTS; cp++) {
		if (cp < CODE_POINTS && classes[cp] == classes[start])
			continue;
		if (classes[start] != CLASS_L) {
			printf("\t{ 0x%04lX, 0x%04lX, W_BIDI_%s },\n", start, cp - 1, shortNames[classes[start]]);
			ranges++;
		}
		start = cp;
	}
	printf("};\n\nconst int W_BidiRangeCount = %d;\n", ranges);
	return 0;
}
