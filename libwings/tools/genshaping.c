/*
 * genshaping.c -- what shaping text needs of each code point, as a C table
 *
 *   tools/genshaping DerivedJoiningType.txt Scripts.txt PropertyValueAliases.txt \
 *           DerivedCoreProperties.txt > src/shapingclass.c
 *
 * From the Unicode Character Database (https://www.unicode.org/Public/<version>/ucd/):
 * the Script of each code point (Scripts.txt, its ISO 15924 code from
 * PropertyValueAliases.txt), its Joining_Type (extracted/DerivedJoiningType.txt)
 * and whether it is a Default_Ignorable_Code_Point (DerivedCoreProperties.txt).
 * Written as the ranges of code points whose properties are not the defaults
 * (script Unknown, Non_Joining, not ignorable), sorted, for a binary search
 * (shape.c), and the scripts by their codes; a script with letters that join
 * (Dual_Joining, Right_Joining, Left_Joining) is marked as joining.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_POINTS 0x110000
#define LINE_MAX_BYTES 1024
#define MAX_SCRIPTS 256
#define VERSION_PREFIX "# Scripts-"

/* Joining_Type, as in shape.h (W_JT_...), U (Non_Joining) first */
static const char *const joiningNames[] = { "U", "C", "D", "R", "L", "T" };
#define JOINING_COUNT ((int)(sizeof(joiningNames) / sizeof(joiningNames[0])))

static struct {
	char code[5];	/* ISO 15924: "Arab" */
	char name[64];	/* the long name of Scripts.txt: "Arabic" */
	int joining;
} scripts[MAX_SCRIPTS];
static int scriptCount = 1;	/* 0: Unknown (Zzzz) */

static unsigned char scriptOf[CODE_POINTS];
static unsigned char joiningOf[CODE_POINTS];
static unsigned char ignorable[CODE_POINTS];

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

/* "0600..0604 ; Arabic": the range and the value; 0 when the line is not one */
static int parseLine(const char *s, unsigned long *first, unsigned long *last, char *value)
{
	char *end;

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
	field(end + 1, value, 64);
	return 1;
}

static FILE *openData(const char *path)
{
	FILE *f = fopen(path, "r");

	if (f == NULL)
		perror(path);
	return f;
}

/* "sc ; Arab ; Arabic": the scripts' codes and names */
static int readAliases(const char *path)
{
	char line[LINE_MAX_BYTES], code[64], name[64];
	FILE *f = openData(path);

	if (f == NULL)
		return 0;
	strcpy(scripts[0].code, "Zzzz");
	strcpy(scripts[0].name, "Unknown");
	while (fgets(line, sizeof(line), f)) {
		const char *s;

		if (strncmp(line, "sc", 2) != 0 || (line[2] != ' ' && line[2] != ';'))
			continue;
		s = strchr(line, ';');
		s = field(s + 1, code, sizeof(code));
		if (*s != ';')
			continue;
		field(s + 1, name, sizeof(name));
		if (strcmp(code, "Zzzz") == 0 || strlen(code) != 4 || scriptCount == MAX_SCRIPTS)
			continue;
		strcpy(scripts[scriptCount].code, code);
		strcpy(scripts[scriptCount].name, name);
		scriptCount++;
	}
	fclose(f);
	return 1;
}

static int scriptNamed(const char *name)
{
	for (int i = 0; i < scriptCount; i++)
		if (strcmp(scripts[i].name, name) == 0)
			return i;
	return -1;
}

int main(int argc, char **argv)
{
	char line[LINE_MAX_BYTES], version[64] = "?", value[64];
	unsigned long first, last, start = 0;
	int ranges = 0, v;
	FILE *f;

	if (argc != 5) {
		fprintf(stderr, "usage: %s DerivedJoiningType.txt Scripts.txt PropertyValueAliases.txt"
			" DerivedCoreProperties.txt > src/shapingclass.c\n", argv[0]);
		return 1;
	}
	if ((f = openData(argv[1])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f)) {
		if (!parseLine(line, &first, &last, value))
			continue;
		for (v = 0; v < JOINING_COUNT; v++)
			if (strcmp(value, joiningNames[v]) == 0)
				memset(joiningOf + first, v, last - first + 1);
	}
	fclose(f);
	if (!readAliases(argv[3]))
		return 1;
	if ((f = openData(argv[2])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, VERSION_PREFIX, strlen(VERSION_PREFIX)) == 0)
			sscanf(line + strlen(VERSION_PREFIX), "%63[0-9.]", version);
		if (!parseLine(line, &first, &last, value))
			continue;
		if ((v = scriptNamed(value)) < 0) {
			fprintf(stderr, "%s: script %s has no code in %s\n", argv[0], value, argv[3]);
			return 1;
		}
		memset(scriptOf + first, v, last - first + 1);
	}
	fclose(f);
	if ((f = openData(argv[4])) == NULL)
		return 1;
	while (fgets(line, sizeof(line), f))
		if (parseLine(line, &first, &last, value) && strcmp(value, "Default_Ignorable_Code_Point") == 0)
			memset(ignorable + first, 1, last - first + 1);
	fclose(f);
	if (version[strlen(version) - 1] == '.')
		version[strlen(version) - 1] = 0;
	/* D, R, L: joining letters */
	for (unsigned long cp = 0; cp < CODE_POINTS; cp++)
		if (joiningOf[cp] >= 2 && joiningOf[cp] <= 4)
			scripts[scriptOf[cp]].joining = 1;

	printf("/* made by tools/genshaping from Unicode %s: do not edit */\n", version);
	printf("#include \"shape.h\"\n\nconst W_Script W_Scripts[] = {\n");
	for (int i = 0; i < scriptCount; i++)
		printf("\t{ \"%s\", %d },\n", scripts[i].code, scripts[i].joining);
	printf("};\n\nconst int W_ScriptCount = %d;\n\nconst W_ShapingRange W_ShapingRanges[] = {\n", scriptCount);
	for (unsigned long cp = 1; cp <= CODE_POINTS; cp++) {
		if (cp < CODE_POINTS && scriptOf[cp] == scriptOf[start] && joiningOf[cp] == joiningOf[start] &&
		    ignorable[cp] == ignorable[start])
			continue;
		if (scriptOf[start] || joiningOf[start] || ignorable[start]) {
			printf("\t{ 0x%04lX, 0x%04lX, %d, W_JT_%s, %d },\n", start, cp - 1, scriptOf[start],
			       joiningNames[joiningOf[start]], ignorable[start]);
			ranges++;
		}
		start = cp;
	}
	printf("};\n\nconst int W_ShapingRangeCount = %d;\n", ranges);
	return 0;
}
