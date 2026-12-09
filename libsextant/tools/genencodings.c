/*
 * genencodings.c -- the encodings of the WHATWG Encoding Standard as C tables
 *
 *   tools/genencodings DIR > core/encodingdata.c
 *
 * DIR holds the standard's encodings.json and the index-<name>.txt of its
 * single-byte encodings (https://encoding.spec.whatwg.org/). Written: the
 * encodings in the standard's order, their labels sorted for a binary
 * search, and the 128 code points of each single-byte index (U+FFFD
 * where it has none).
 *
 * encodings.json is read by its strings alone: "encodings" begins a group,
 * whose "heading" (after its encodings in the standard's file, or before
 * them) names it; "labels" lists an encoding's labels and "name" ends it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "encodingP.h"	/* the sizes of the arrays the names and labels go in */

#define MAX_ENCODINGS 64
#define MAX_LABELS 512
#define MAX_STRING 128
#define HIGH_BYTES 128
#define REPLACEMENT_CHARACTER 0xFFFD
#define SINGLE_BYTE_HEADING "Legacy single-byte encodings"

typedef struct {
	char name[MAX_STRING];
	int singleByte;
} Encoding;

typedef struct {
	char label[MAX_STRING];
	int encoding;
} Label;

static Encoding encodings[MAX_ENCODINGS];
static Label labels[MAX_LABELS];
static int encodingCount, labelCount;

/* the next JSON string of the text from *p, into s; 0 at the end. ']' before it sets *closed. */
static int nextString(const char **p, char *s, int *closed)
{
	const char *q = *p;
	size_t n = 0;

	*closed = 0;
	while (*q && *q != '"') {
		if (*q == ']')
			*closed = 1;
		q++;
	}
	if (*q == 0)
		return 0;
	for (q++; *q && *q != '"'; q++)
		if (n + 1 < MAX_STRING)
			s[n++] = *q;
	s[n] = 0;
	*p = *q ? q + 1 : q;
	return 1;
}

static void readEncodings(const char *json)
{
	const char *p = json;
	char s[MAX_STRING], heading[MAX_STRING] = "";
	int closed, firstLabel = labelCount, groupStart = 0;

	while (nextString(&p, s, &closed)) {
		if (strcmp(s, "encodings") == 0) {
			groupStart = encodingCount;
			heading[0] = 0;
		} else if (strcmp(s, "heading") == 0) {
			nextString(&p, heading, &closed);
			/* the group's encodings read before it */
			for (int i = groupStart; i < encodingCount; i++)
				encodings[i].singleByte = strcmp(heading, SINGLE_BYTE_HEADING) == 0;
		} else if (strcmp(s, "labels") == 0) {
			firstLabel = labelCount;
			/* the labels, up to the ']' of their list */
			for (;;) {
				const char *before = p;

				if (!nextString(&p, s, &closed) || closed) {
					p = before;
					break;
				}
				if (labelCount < MAX_LABELS)
					strcpy(labels[labelCount++].label, s);
			}
		} else if (strcmp(s, "name") == 0 && nextString(&p, s, &closed) && encodingCount < MAX_ENCODINGS) {
			strcpy(encodings[encodingCount].name, s);
			encodings[encodingCount].singleByte = strcmp(heading, SINGLE_BYTE_HEADING) == 0;
			for (int i = firstLabel; i < labelCount; i++)
				labels[i].encoding = encodingCount;
			encodingCount++;
			firstLabel = labelCount;
		}
	}
}

static char *readFile(const char *path)
{
	FILE *f = fopen(path, "rb");
	long size;
	char *text;

	if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
		fprintf(stderr, "genencodings: cannot read %s\n", path);
		exit(1);
	}
	text = malloc((size_t)size + 1);
	if (text == NULL || fread(text, 1, (size_t)size, f) != (size_t)size) {
		fprintf(stderr, "genencodings: cannot read %s\n", path);
		exit(1);
	}
	text[size] = 0;
	fclose(f);
	return text;
}

/* the file of an encoding's index: its name in lowercase; ISO-8859-8-I shares ISO-8859-8's */
static void indexFile(const char *name, char *file, size_t size)
{
	size_t n = 0;

	for (; name[n] && n + 1 < size; n++)
		file[n] = (char)tolower((unsigned char)name[n]);
	file[n] = 0;
	if (strcmp(file, "iso-8859-8-i") == 0)
		file[strlen("iso-8859-8")] = 0;
}

/* a name or label fits the array encodingP.h keeps it in, its NUL too */
static int fits(const char *s, size_t size)
{
	if (strlen(s) < size)
		return 1;
	fprintf(stderr, "genencodings: \"%s\" is longer than its array in core/encodingP.h\n", s);
	return 0;
}

static void writeIndex(const char *dir, const char *file, int row)
{
	char path[1024], *text, *line;
	unsigned table[HIGH_BYTES];

	for (int i = 0; i < HIGH_BYTES; i++)
		table[i] = REPLACEMENT_CHARACTER;
	snprintf(path, sizeof(path), "%s/index-%s.txt", dir, file);
	text = readFile(path);
	for (line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
		unsigned pointer, codePoint;

		if (sscanf(line, " %u 0x%x", &pointer, &codePoint) == 2 && pointer < HIGH_BYTES)
			table[pointer] = codePoint;
	}
	free(text);
	printf("\t{\t/* %d: %s */\n", row, file);
	for (int i = 0; i < HIGH_BYTES; i += 8) {
		printf("\t\t");
		for (int k = 0; k < 8; k++)
			printf("0x%04X%s", table[i + k], k < 7 ? ", " : ",\n");
	}
	printf("\t},\n");
}

static const char *kindOf(const char *name)
{
	static const struct {
		const char *name, *kind;
	} kinds[] = {
		{ "UTF-8", "W_EncodingKindUTF8" },
		{ "UTF-16BE", "W_EncodingKindUTF16BE" },
		{ "UTF-16LE", "W_EncodingKindUTF16LE" },
		{ "replacement", "W_EncodingKindReplacement" },
		{ "x-user-defined", "W_EncodingKindUserDefined" },
	};

	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (strcmp(name, kinds[i].name) == 0)
			return kinds[i].kind;
	return NULL;
}

static int compareLabels(const void *a, const void *b)
{
	return strcmp(((const Label *)a)->label, ((const Label *)b)->label);
}

int main(int argc, char **argv)
{
	char path[1024], *json;
	char written[MAX_ENCODINGS][MAX_STRING];
	int writtenCount = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: %s DIR > core/encodingdata.c\n", argv[0]);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/encodings.json", argv[1]);
	json = readFile(path);
	readEncodings(json);
	free(json);
	qsort(labels, (size_t)labelCount, sizeof(Label), compareLabels);

	printf("/*\n"
	       " * encodingdata.c -- the encodings of the Encoding Standard: their names,\n"
	       " * labels and single-byte indexes\n"
	       " *\n"
	       " * Generated by tools/genencodings from https://encoding.spec.whatwg.org/encodings.json\n"
	       " * and the index-*.txt files of the WHATWG Encoding Standard (CC BY 4.0, (c)\n"
	       " * WHATWG: Apple, Google, Mozilla, Microsoft). An index maps byte 0x80 +\n"
	       " * pointer to a code point; U+FFFD where the index has none (an error).\n"
	       " *\n"
	       " * SPDX-License-Identifier: GPL-3.0-or-later\n"
	       " */\n"
	       "#include \"encodingP.h\"\n\n");
	printf("/* the indexes of the single-byte encodings, a row each */\n"
	       "const unsigned short W_EncodingIndexes[][W_ENCODING_HIGH_BYTES] = {\n");
	for (int i = 0; i < encodingCount; i++) {
		char file[MAX_STRING];
		int seen = 0;

		if (!encodings[i].singleByte)
			continue;
		indexFile(encodings[i].name, file, sizeof(file));
		for (int k = 0; k < writtenCount; k++)
			seen |= strcmp(written[k], file) == 0;
		if (!seen) {
			writeIndex(argv[1], file, writtenCount);
			strcpy(written[writtenCount++], file);
		}
	}
	printf("};\n\n");
	printf("const W_Encoding W_Encodings[] = {\n");
	for (int i = 0; i < encodingCount; i++) {
		if (!fits(encodings[i].name, W_ENCODING_NAME_SIZE))
			return 1;
		if (encodings[i].singleByte) {
			char file[MAX_STRING];
			int row = 0;

			indexFile(encodings[i].name, file, sizeof(file));
			while (strcmp(written[row], file) != 0)
				row++;
			printf("\t{ \"%s\", W_EncodingKindSingleByte, %d },\n", encodings[i].name, row);
		} else if (kindOf(encodings[i].name)) {
			printf("\t{ \"%s\", %s, -1 },\n", encodings[i].name, kindOf(encodings[i].name));
		} else {
			printf("\t{ \"%s\", W_EncodingKindUnsupported, -1 },\t/* multi-byte: named, not decoded yet */\n",
			       encodings[i].name);
		}
	}
	printf("};\n\nconst int W_EncodingCount = (int)(sizeof(W_Encodings) / sizeof(W_Encodings[0]));\n\n");
	printf("/* every label, lowercase, sorted (strcmp), with its encoding's place in W_Encodings */\n");
	printf("const W_EncodingLabel W_EncodingLabels[] = {\n");
	for (int i = 0; i < labelCount; i++) {
		if (!fits(labels[i].label, W_ENCODING_LABEL_SIZE))
			return 1;
		printf("\t{ \"%s\", %d },\n", labels[i].label, labels[i].encoding);
	}
	printf("};\n\nconst int W_EncodingLabelCount = (int)(sizeof(W_EncodingLabels) / sizeof(W_EncodingLabels[0]));\n");
	return 0;
}
