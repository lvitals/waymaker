/*
 * genbrotli.c -- the tables of Brotli's decoder as C, from RFC 7932
 *
 *   tools/genbrotli rfc7932.txt > src/brotlidata.c
 *
 * From the text of the specification: the lookup tables of the context
 * modes (7.1: Lut0, Lut1, Lut2), the static dictionary (Appendix A: its
 * bytes in hexadecimal, and NDBITS) and the 121 word transforms
 * (Appendix B: prefix, elementary transform, suffix, the strings in C
 * notation), the tables of the insert, copy and block count codes (5, 6),
 * the cells of the insert-and-copy codes (5), the distance codes of the
 * last distances and their first values (4), and the code of the code
 * lengths and their order (3.5). The tables with a stated CRC-32 (the
 * lookups, the dictionary, the transforms) are checked against it and
 * their length (Appendix C); the others, against themselves (codes that
 * follow each other, a canonical code): a page header left in, a digit
 * misread, cannot go by. The transforms' strings are written
 * into one array, each transform their offsets in it: no table holds a
 * pointer (nothing to relocate).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L	/* strdup */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_BYTES 1024
#define LUT_SIZE 256
#define NDBITS_COUNT 25
#define TRANSFORMS 121
#define STRINGS_MAX 4096
#define CRC_POLY 0xedb88320u
/* the sizes of the other tables, as the text gives them (checked against what it lists) */
#define W_INSERT_CODES 24	/* insert length codes (5) */
#define W_COPY_CODES 24		/* copy length codes (5) */
#define W_BLOCK_CODES 26	/* block count codes (6) */
#define W_CELLS 11		/* cells of 64 insert-and-copy length codes: 704 / 64 (5) */
#define W_SHORT_CODES 16	/* distance codes of the last distances (4) */
#define W_RING 4		/* the last distances kept (4) */
#define W_CODE_LENGTHS 18	/* the code length alphabet (3.5) */
#define W_CODE_LENGTH_SYMBOLS 6	/* the lengths of its code: 0 to 5 (3.5) */

static char **lines;
static int lineCount;

/* the lines of the text, the page breaks (form feeds, headers and footers) left out */
static void readLines(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[LINE_MAX_BYTES];

	if (f == NULL) {
		perror(path);
		exit(1);
	}
	while (fgets(line, sizeof(line), f)) {
		if (strchr(line, '\f') || strstr(line, "[Page ") || strncmp(line, "RFC 7932", 8) == 0)
			continue;
		line[strcspn(line, "\r\n")] = 0;
		lines = realloc(lines, sizeof(char *) * (size_t)(lineCount + 1));
		lines[lineCount++] = strdup(line);
	}
	fclose(f);
}

static uint32_t crc32(const unsigned char *v, size_t n)
{
	uint32_t crc = 0xffffffffu;

	for (size_t i = 0; i < n; i++) {
		uint32_t c = (crc ^ v[i]) & 0xff;

		for (int k = 0; k < 8; k++)
			c = c & 1 ? CRC_POLY ^ (c >> 1) : c >> 1;
		crc = c ^ (crc >> 8);
	}
	return crc ^ 0xffffffffu;
}

static int findLine(const char *text, int from)
{
	for (int i = from; i < lineCount; i++)
		if (strstr(lines[i], text))
			return i;
	fprintf(stderr, "genbrotli: \"%s\" not found\n", text);
	exit(1);
}

/* the CRC-32 the text gives for a table: on the line naming it (in the table of lengths, or the sentence) */
static uint32_t statedCRC(const char *name)
{
	for (int i = 0; i < lineCount; i++) {
		const char *s = lines[i];

		while (*s == ' ')
			s++;
		if (strncmp(s, name, strlen(name)) == 0 && s[strlen(name)] == ' ' && strstr(s, "0x"))
			return (uint32_t)strtoul(strstr(s, "0x"), NULL, 16);
	}
	fprintf(stderr, "genbrotli: no CRC-32 for %s\n", name);
	exit(1);
}

static void check(const char *name, const unsigned char *bytes, size_t n, size_t length, uint32_t crc)
{
	if (n != length || crc32(bytes, n) != crc) {
		fprintf(stderr, "genbrotli: %s: %zu bytes, CRC-32 0x%08x; the specification says %zu, 0x%08x\n", name, n,
			crc32(bytes, n), length, crc);
		exit(1);
	}
}

/* the numbers after "name :=" up to count of them */
static void numbersAfter(const char *name, unsigned char *out, int count)
{
	int n = 0;

	for (int i = findLine(name, 0); i < lineCount && n < count; i++) {
		const char *s = strstr(lines[i], ":=") ? strstr(lines[i], ":=") + 2 : lines[i];

		while (*s && n < count) {
			char *end;
			long v;

			if (!isdigit((unsigned char)*s)) {
				s++;
				continue;
			}
			v = strtol(s, &end, 10);
			out[n++] = (unsigned char)v;
			s = end;
		}
	}
	if (n != count) {
		fprintf(stderr, "genbrotli: %s: %d numbers, not %d\n", name, n, count);
		exit(1);
	}
}

static void writeBytes(const char *type, const char *name, const unsigned char *v, size_t n)
{
	printf("const %s %s[%zu] = {", type, name, n);
	for (size_t i = 0; i < n; i++)
		printf("%s%u,", i % 16 ? " " : "\n\t", v[i]);
	printf("\n};\n\n");
}

/* Appendix A: the dictionary's hexadecimal lines, between its heading and NDBITS */
static unsigned char *dictionary(size_t *size)
{
	int from = findLine("Appendix A.  Static Dictionary Data", 0);
	int to = findLine("NDBITS :=", from);
	size_t capacity = 1 << 17, n = 0;
	unsigned char *bytes = malloc(capacity);

	for (int i = from; i < to; i++) {
		const char *s = lines[i];
		size_t length;

		while (*s == ' ')
			s++;
		length = strlen(s);
		/* a line of the data: hexadecimal digits only, in pairs */
		if (length == 0 || length % 2 || strspn(s, "0123456789abcdef") != length)
			continue;
		for (size_t k = 0; k < length; k += 2) {
			char pair[3] = { s[k], s[k + 1], 0 };

			if (n == capacity)
				bytes = realloc(bytes, capacity *= 2);
			bytes[n++] = (unsigned char)strtoul(pair, NULL, 16);
		}
	}
	*size = n;
	return bytes;
}

/* a C string literal at s (escapes \", \\, \n, \t, \xHH): its bytes into out; past it */
static const char *cString(const char *s, unsigned char *out, int *n)
{
	*n = 0;
	while (*s && *s != '"')
		s++;
	if (*s++ != '"') {
		fprintf(stderr, "genbrotli: a string expected\n");
		exit(1);
	}
	while (*s && *s != '"') {
		int c = (unsigned char)*s++;

		if (c == '\\') {
			c = (unsigned char)*s++;
			if (c == 'x') {
				/* two hexadecimal digits */
				char hex[3] = { s[0], s[0] ? s[1] : 0, 0 };

				c = (int)strtoul(hex, NULL, 16);
				s += 2;
			} else {
				c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
			}
		}
		out[(*n)++] = (unsigned char)c;
	}
	return *s ? s + 1 : s;
}

/* the elementary transforms, numbered as Appendix B numbers them for the check */
static int elementary(const char *name)
{
	if (strncmp(name, "Identity", 8) == 0)
		return 0;
	if (strncmp(name, "FermentFirst", 12) == 0)
		return 1;
	if (strncmp(name, "FermentAll", 10) == 0)
		return 2;
	if (strncmp(name, "OmitFirst", 9) == 0)
		return 2 + atoi(name + 9);
	if (strncmp(name, "OmitLast", 8) == 0)
		return 11 + atoi(name + 8);
	fprintf(stderr, "genbrotli: an unknown transform %s\n", name);
	exit(1);
}

/* a table of length codes (5, 6): rows of "code bits lengths" groups, the lengths "a", "a,b" or "a..b"; checked to
 * follow each other with no gap */
static void lengthTable(const char *heading, unsigned base[], unsigned char extra[], int count)
{
	int at = findLine("Code Bits Lengths", findLine(heading, 0)) + 2, n = 0;

	for (int i = at; i < lineCount && lines[i][strspn(lines[i], " ")]; i++) {
		char copy[LINE_MAX_BYTES], *token[64];
		int tokens = 0;

		strcpy(copy, lines[i]);
		for (char *t = strtok(copy, " "); t && tokens < 64; t = strtok(NULL, " "))
			token[tokens++] = t;
		for (int k = 0; k + 2 < tokens; k += 3) {
			int code = atoi(token[k]);

			if (code < 0 || code >= count) {
				fprintf(stderr, "genbrotli: %s: code %d\n", heading, code);
				exit(1);
			}
			extra[code] = (unsigned char)atoi(token[k + 1]);
			base[code] = (unsigned)strtoul(token[k + 2], NULL, 10);
			n++;
		}
	}
	if (n != count) {
		fprintf(stderr, "genbrotli: %s: %d codes, not %d\n", heading, n, count);
		exit(1);
	}
	for (int c = 0; c + 1 < count; c++)
		if (base[c + 1] != base[c] + (1u << extra[c])) {
			fprintf(stderr, "genbrotli: %s: code %d does not follow %d\n", heading, c + 1, c);
			exit(1);
		}
}

/* the cells of the insert-and-copy length codes (5): for each 64 codes, the first insert and copy length codes */
static void cells(unsigned char insert[], unsigned char copy[], int count)
{
	int at = findLine("Copy length code", findLine("To convert an insert-and-copy length code", 0));
	int end = findLine("First, look up the cell", at), columns = 0, n = 0;
	int firstCopy[8];

	for (const char *s = lines[at + 1]; (s = strstr(s, "..")) != NULL; s += 2) {
		const char *d = s;

		while (d > lines[at + 1] && isdigit((unsigned char)d[-1]))
			d--;
		firstCopy[columns++] = atoi(d);
	}
	for (int i = at + 2; i < end; i++) {
		const char *s = lines[i] + strspn(lines[i], " ");
		int first, column = 0;

		if (!isdigit((unsigned char)*s) || !strchr(s, '|'))
			continue;
		first = atoi(s);
		for (s = strchr(s, '|') + 1; *s; column++) {
			const char *bar = strchr(s, '|');
			int from, to;

			if (bar == NULL)
				break;
			if (sscanf(s, " %d..%d", &from, &to) == 2) {
				if (from % 64 || to != from + 63 || from / 64 >= count || column >= columns) {
					fprintf(stderr, "genbrotli: a cell %d..%d\n", from, to);
					exit(1);
				}
				insert[from / 64] = (unsigned char)first;
				copy[from / 64] = (unsigned char)firstCopy[column];
				n++;
			}
			s = bar + 1;
		}
	}
	if (n != count) {
		fprintf(stderr, "genbrotli: %d cells, not %d\n", n, count);
		exit(1);
	}
}

/* the 16 distance codes of the last distances (4): how far back in the ring, and what is added */
static void shortCodes(unsigned char back[], signed char delta[], int count)
{
	static const char *const which[] = { "last", "second-to-last", "third-to-last", "fourth-to-last" };
	int at = findLine("0: last distance", 0);

	for (int c = 0; c < count; c++) {
		const char *s = lines[at + c] + strspn(lines[at + c], " ");
		char name[32], sign = 0;
		int k = 0, found = -1;

		if (atoi(s) != c || sscanf(strchr(s, ':') + 1, " %31s distance %c %d", name, &sign, &k) < 1) {
			fprintf(stderr, "genbrotli: the distance code %d\n", c);
			exit(1);
		}
		for (int w = 0; w < 4; w++)
			if (strcmp(name, which[w]) == 0)
				found = w;
		if (found < 0 || (sign && sign != '+' && sign != '-')) {
			fprintf(stderr, "genbrotli: the distance code %d\n", c);
			exit(1);
		}
		back[c] = (unsigned char)found;
		delta[c] = (signed char)(sign == '-' ? -k : sign == '+' ? k : 0);
	}
}

/* the numbers of a sentence starting on the line with "line", from after the text "after" up to the first "stop" character */
static int sentenceNumbers(const char *line, const char *after, char stop, int out[], int max)
{
	int at = findLine(line, 0), n = 0;
	char text[LINE_MAX_BYTES * 2];

	snprintf(text, sizeof(text), "%s %s", lines[at], lines[at + 1]);
	for (const char *s = strstr(text, after) + strlen(after); *s && *s != stop; s++)
		if (isdigit((unsigned char)*s)) {
			char *end;

			if (n == max)
				return -1;
			out[n++] = (int)strtol(s, &end, 10);
			s = end - 1;
		}
	return n;
}

/* the code of the code lengths (3.5): its symbols' codes, read right to left; their lengths, checked to be the
 * canonical code of those lengths */
static void codeLengthCode(unsigned char lengths[], int count)
{
	int at = findLine("Symbol   Code", findLine("compressed with the following variable-length code", 0)) + 2;
	unsigned codes[16];
	int next[8] = { 0 }, perLength[8] = { 0 };

	for (int s = 0; s < count; s++) {
		char bits[16];
		int symbol;

		if (sscanf(lines[at + s], " %d %15s", &symbol, bits) != 2 || symbol != s || strlen(bits) > 5) {
			fprintf(stderr, "genbrotli: the code length code's symbol %d\n", s);
			exit(1);
		}
		lengths[s] = (unsigned char)strlen(bits);
		codes[s] = 0;
		for (int b = (int)strlen(bits) - 1; b >= 0; b--)
			codes[s] = codes[s] << 1 | (unsigned)(bits[b] - '0');
		perLength[lengths[s]]++;
	}
	for (int l = 1, code = 0; l < 8; l++) {
		code = (code + perLength[l - 1] * (l > 1)) << 1;
		next[l] = code;
	}
	for (int s = 0; s < count; s++)
		if (codes[s] != (unsigned)next[lengths[s]]++) {
			fprintf(stderr, "genbrotli: the code length code is not canonical at %d\n", s);
			exit(1);
		}
}

static void writeUnsigned(const char *name, const unsigned *v, int n)
{
	printf("const unsigned %s[%d] = {", name, n);
	for (int i = 0; i < n; i++)
		printf("%s%u,", i % 8 ? " " : "\n\t", v[i]);
	printf("\n};\n\n");
}

int main(int argc, char **argv)
{
	unsigned insertBase[W_INSERT_CODES], copyBase[W_COPY_CODES], blockBase[W_BLOCK_CODES];
	unsigned char insertExtra[W_INSERT_CODES], copyExtra[W_COPY_CODES], blockExtra[W_BLOCK_CODES];
	unsigned char cellInsert[W_CELLS], cellCopy[W_CELLS], shortBack[W_SHORT_CODES], order[W_CODE_LENGTHS];
	unsigned char codeLengths[W_CODE_LENGTH_SYMBOLS], firstDistances[W_RING];
	signed char shortDelta[W_SHORT_CODES];
	int numbers[W_CODE_LENGTHS + 1];
	unsigned char lut[3][LUT_SIZE], ndbits[NDBITS_COUNT], strings[STRINGS_MAX], serial[STRINGS_MAX];
	int prefix[TRANSFORMS], type[TRANSFORMS], suffix[TRANSFORMS], stringsSize = 0, serialSize = 0, count = 0;
	size_t dictSize;
	unsigned char *dict;
	const char *names[3] = { "Lut0 :=", "Lut1 :=", "Lut2 :=" };

	if (argc != 2) {
		fprintf(stderr, "usage: %s rfc7932.txt > src/brotlidata.c\n", argv[0]);
		return 1;
	}
	readLines(argv[1]);
	for (int t = 0; t < 3; t++) {
		char name[8];

		numbersAfter(names[t], lut[t], LUT_SIZE);
		snprintf(name, sizeof(name), "Lut%d", t);
		check(name, lut[t], LUT_SIZE, LUT_SIZE, statedCRC(name));
	}
	numbersAfter("NDBITS :=", ndbits, NDBITS_COUNT);
	dict = dictionary(&dictSize);
	{
		/* the length and CRC-32 the text states: "the length is 122,784 bytes and the CRC-32 ... is 0x5136cb04" */
		int at = findLine("The hexadecimal form of the DICT array", 0);
		char text[LINE_MAX_BYTES * 4] = "";
		size_t length = 0;

		for (int i = at; i < at + 4; i++) {
			strcat(text, lines[i]);
			strcat(text, " ");
		}
		for (const char *s = strstr(text, "length is ") + 10; *s && *s != ' '; s++)
			if (isdigit((unsigned char)*s))
				length = length * 10 + (size_t)(*s - '0');
		check("the dictionary", dict, dictSize, length, (uint32_t)strtoul(strstr(text, "0x"), NULL, 16));
	}
	/* Appendix B: "ID  "prefix"  Transform  "suffix"" rows */
	for (int i = findLine("ID       Prefix     Transform", 0) + 2; i < lineCount && count < TRANSFORMS; i++) {
		const char *s = lines[i];
		unsigned char p[64], q[64];
		int np, nq, id;
		char word[32];

		while (*s == ' ')
			s++;
		if (!isdigit((unsigned char)*s))
			continue;
		id = atoi(s);
		if (id != count) {
			fprintf(stderr, "genbrotli: transform %d where %d was expected\n", id, count);
			return 1;
		}
		s = cString(s, p, &np);
		while (*s == ' ')
			s++;
		if (sscanf(s, "%31s", word) != 1)
			return 1;
		s += strlen(word);
		cString(s, q, &nq);
		type[count] = elementary(word);
		prefix[count] = stringsSize;
		memcpy(strings + stringsSize, p, (size_t)np);
		stringsSize += np;
		strings[stringsSize++] = 0;
		suffix[count] = stringsSize;
		memcpy(strings + stringsSize, q, (size_t)nq);
		stringsSize += nq;
		strings[stringsSize++] = 0;
		/* the check of Appendix B: prefix, 0, the transform's byte, suffix, 0 */
		memcpy(serial + serialSize, p, (size_t)np);
		serialSize += np;
		serial[serialSize++] = 0;
		serial[serialSize++] = (unsigned char)type[count];
		memcpy(serial + serialSize, q, (size_t)nq);
		serialSize += nq;
		serial[serialSize++] = 0;
		count++;
	}
	if (count != TRANSFORMS) {
		fprintf(stderr, "genbrotli: %d transforms, not %d\n", count, TRANSFORMS);
		return 1;
	}
	{
		/* "The length of that sequence is 648 bytes, and the CRC-32 is 0x3d965f81." */
		int at = findLine("The length of that sequence is", 0);
		char text[LINE_MAX_BYTES * 2];

		snprintf(text, sizeof(text), "%s %s", lines[at], lines[at + 1]);
		check("the transforms", serial, (size_t)serialSize, (size_t)atoi(strstr(text, "sequence is ") + 12),
		      (uint32_t)strtoul(strstr(text, "0x"), NULL, 16));
	}

	lengthTable("The symbols of the insert length code alphabet", insertBase, insertExtra, W_INSERT_CODES);
	lengthTable("The symbols of the copy length code alphabet", copyBase, copyExtra, W_COPY_CODES);
	lengthTable("The symbols of the block count code alphabet", blockBase, blockExtra, W_BLOCK_CODES);
	cells(cellInsert, cellCopy, W_CELLS);
	shortCodes(shortBack, shortDelta, W_SHORT_CODES);
	codeLengthCode(codeLengths, W_CODE_LENGTH_SYMBOLS);
	/* "in the order: 1, 2, 3, 4, 0, 5, 17, ..." (3.5) */
	if (sentenceNumbers("in the order:", "in the order:", '.', numbers, W_CODE_LENGTHS + 1) != W_CODE_LENGTHS) {
		fprintf(stderr, "genbrotli: the order of the code length code lengths\n");
		return 1;
	}
	for (int i = 0; i < W_CODE_LENGTHS; i++)
		order[i] = (unsigned char)numbers[i];
	/* "initialized by the values 16, 15, 11, and 4 (i.e., the fourth-to-last is ..." (4) */
	if (sentenceNumbers("last distances is initialized by the", "values", '(', numbers, W_RING + 1) != W_RING) {
		fprintf(stderr, "genbrotli: the first distances\n");
		return 1;
	}
	for (int i = 0; i < W_RING; i++)
		firstDistances[i] = (unsigned char)numbers[i];

	printf("/* made by tools/genbrotli from RFC 7932: do not edit */\n");
	printf("#include \"brotliP.h\"\n\n");
	writeBytes("unsigned char", "W_BrotliLut0", lut[0], LUT_SIZE);
	writeBytes("unsigned char", "W_BrotliLut1", lut[1], LUT_SIZE);
	writeBytes("unsigned char", "W_BrotliLut2", lut[2], LUT_SIZE);
	writeBytes("unsigned char", "W_BrotliNDBits", ndbits, NDBITS_COUNT);
	writeBytes("unsigned char", "W_BrotliDictionary", dict, dictSize);
	writeBytes("char", "W_BrotliTransformStrings", strings, (size_t)stringsSize);
	printf("const W_BrotliTransform W_BrotliTransforms[%d] = {\n", TRANSFORMS);
	for (int t = 0; t < TRANSFORMS; t++)
		printf("\t{ %d, %d, %d },\n", prefix[t], type[t], suffix[t]);
	printf("};\n\n");
	writeUnsigned("W_BrotliInsertBase", insertBase, W_INSERT_CODES);
	writeBytes("unsigned char", "W_BrotliInsertExtra", insertExtra, W_INSERT_CODES);
	writeUnsigned("W_BrotliCopyBase", copyBase, W_COPY_CODES);
	writeBytes("unsigned char", "W_BrotliCopyExtra", copyExtra, W_COPY_CODES);
	writeUnsigned("W_BrotliBlockBase", blockBase, W_BLOCK_CODES);
	writeBytes("unsigned char", "W_BrotliBlockExtra", blockExtra, W_BLOCK_CODES);
	writeBytes("unsigned char", "W_BrotliCellInsert", cellInsert, W_CELLS);
	writeBytes("unsigned char", "W_BrotliCellCopy", cellCopy, W_CELLS);
	writeBytes("unsigned char", "W_BrotliShortBack", shortBack, W_SHORT_CODES);
	printf("const signed char W_BrotliShortDelta[%d] = {\n\t", W_SHORT_CODES);
	for (int i = 0; i < W_SHORT_CODES; i++)
		printf("%d,%s", shortDelta[i], i + 1 < W_SHORT_CODES ? " " : "\n};\n\n");
	writeBytes("unsigned char", "W_BrotliFirstDistances", firstDistances, W_RING);
	writeBytes("unsigned char", "W_BrotliCodeLengthOrder", order, W_CODE_LENGTHS);
	writeBytes("unsigned char", "W_BrotliCodeLengthLengths", codeLengths, W_CODE_LENGTH_SYMBOLS);
	free(dict);
	return 0;
}
