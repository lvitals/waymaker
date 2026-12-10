/*
 * genwoff2.c -- the tables of WOFF 2.0 as C, from its specification
 *
 *   tools/genwoff2 WOFF2.html > core/woff2data.c
 *
 * From the HTML of the W3C Recommendation (www.w3.org/TR/WOFF2/): the
 * Known Table Tags (4.1), 63 tags by the low six bits of a table's flags,
 * and the Triplet Encoding (5.2), the 128 ways a glyph point's
 * coordinates are written. In the triplet table an empty cell is the
 * value of the cell above (the specification draws it as one cell over
 * several rows); "N/A" is a coordinate that is not written, taken as 0.
 * Both are checked: every flag 0 to 62 given one tag of four characters,
 * every index 0 to 127 a row, each row's bits filling its bytes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KNOWN_TAGS 63		/* flags 0 to 62; 63: the tag follows (4.1) */
#define TAG_LENGTH 4
#define TRIPLETS 128		/* the low seven bits of a point's flag (5.2) */
#define TRIPLET_COLUMNS 8	/* index, byte count, X bits, Y bits, delta X, delta Y, X sign, Y sign */
#define CELL_MAX 64

static char *html;

static char *readAll(const char *path)
{
	FILE *f = fopen(path, "rb");
	char *text;
	long n;

	if (f == NULL) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	rewind(f);
	text = malloc((size_t)n + 1);
	if (text == NULL || fread(text, 1, (size_t)n, f) != (size_t)n) {
		fprintf(stderr, "genwoff2: cannot read %s\n", path);
		exit(1);
	}
	text[n] = 0;
	fclose(f);
	return text;
}

/* the table whose header cell holds the title: from its start to its end */
static char *table(const char *title, char **end)
{
	char *at = strstr(html, title);

	if (at == NULL) {
		fprintf(stderr, "genwoff2: no table \"%s\"\n", title);
		exit(1);
	}
	*end = strstr(at, "</table>");
	if (*end == NULL) {
		fprintf(stderr, "genwoff2: the table \"%s\" does not end\n", title);
		exit(1);
	}
	return at;
}

/* the text of the <td> cells of the row at *at (up to max), the row passed; -1 when there is no more row */
static int row(char **at, const char *end, char cells[][CELL_MAX], int max)
{
	char *r = strstr(*at, "<tr"), *rowEnd;
	int n = 0;

	if (r == NULL || r >= end)
		return -1;
	rowEnd = strstr(r, "</tr>");
	if (rowEnd == NULL || rowEnd > end)
		return -1;
	for (char *td = strstr(r, "<td"); td && td < rowEnd && n < max; td = strstr(td + 1, "<td")) {
		char *from = strchr(td, '>') + 1, *to = strstr(from, "</td>");
		size_t length = (size_t)(to - from);

		if (length >= CELL_MAX)
			length = CELL_MAX - 1;
		memcpy(cells[n], from, length);
		cells[n][length] = 0;
		n++;
	}
	*at = rowEnd + 5;
	return n;
}

static const char *trimmed(char *s)
{
	char *e = s + strlen(s);

	while (*s == ' ')
		s++;
	while (e > s && e[-1] == ' ')
		*--e = 0;
	return s;
}

int main(int argc, char **argv)
{
	char tags[KNOWN_TAGS][TAG_LENGTH + 1] = { { 0 } };
	int triplet[TRIPLETS][TRIPLET_COLUMNS], rows = 0;
	char cells[TRIPLET_COLUMNS][CELL_MAX], *at, *end;
	int n;

	if (argc != 2) {
		fprintf(stderr, "usage: %s WOFF2.html > core/woff2data.c\n", argv[0]);
		return 1;
	}
	html = readAll(argv[1]);

	/* Known Table Tags: rows of (flag, tag) pairs; the tag kept as written, "cvt " with its space */
	at = table(">Known Table Tags<", &end);
	while ((n = row(&at, end, cells, TRIPLET_COLUMNS)) >= 0)
		for (int k = 0; k + 1 < n; k += 2) {
			const char *flagText = trimmed(cells[k]);
			int flag = atoi(flagText);

			if (!isdigit((unsigned char)*flagText) || flag >= KNOWN_TAGS)
				continue;	/* 63: "arbitrary tag follows" */
			if (strlen(cells[k + 1]) != TAG_LENGTH || tags[flag][0]) {
				fprintf(stderr, "genwoff2: the tag of flag %d: \"%s\"\n", flag, cells[k + 1]);
				return 1;
			}
			memcpy(tags[flag], cells[k + 1], TAG_LENGTH);
		}
	for (int f = 0; f < KNOWN_TAGS; f++)
		if (tags[f][0] == 0) {
			fprintf(stderr, "genwoff2: no tag for flag %d\n", f);
			return 1;
		}

	/* Triplet Encoding: an empty cell repeats the one above */
	at = table(">Triplet Encoding<", &end);
	while ((n = row(&at, end, cells, TRIPLET_COLUMNS)) >= 0) {
		if (n == 0)
			continue;	/* the header row: <th> cells */
		if (n != TRIPLET_COLUMNS || atoi(cells[0]) != rows || rows >= TRIPLETS) {
			fprintf(stderr, "genwoff2: the triplet row %d\n", rows);
			return 1;
		}
		for (int c = 0; c < TRIPLET_COLUMNS; c++) {
			const char *v = trimmed(cells[c]);

			if (*v == 0) {
				if (rows == 0) {
					fprintf(stderr, "genwoff2: the first triplet row has an empty cell\n");
					return 1;
				}
				triplet[rows][c] = triplet[rows - 1][c];
			} else if (strcmp(v, "N/A") == 0) {
				triplet[rows][c] = 0;
			} else if (strcmp(v, "+") == 0 || strcmp(v, "-") == 0) {
				triplet[rows][c] = *v == '+' ? 1 : -1;
			} else {
				triplet[rows][c] = atoi(v);
			}
		}
		/* the coordinates fill the bytes after the flag (the byte count counts the flag) */
		if ((triplet[rows][2] + triplet[rows][3]) != (triplet[rows][1] - 1) * 8) {
			fprintf(stderr, "genwoff2: triplet %d: %d + %d bits in %d bytes\n", rows, triplet[rows][2],
				triplet[rows][3], triplet[rows][1] - 1);
			return 1;
		}
		rows++;
	}
	if (rows != TRIPLETS) {
		fprintf(stderr, "genwoff2: %d triplet rows, not %d\n", rows, TRIPLETS);
		return 1;
	}

	printf("/* made by tools/genwoff2 from the WOFF 2.0 Recommendation: do not edit */\n");
	printf("#include \"woffP.h\"\n\n");
	printf("const char W_WOFF2KnownTags[%d][5] = {", KNOWN_TAGS);
	for (int f = 0; f < KNOWN_TAGS; f++)
		printf("%s\"%s\",", f % 8 ? " " : "\n\t", tags[f]);
	printf("\n};\n\n");
	printf("const W_WOFF2Triplet W_WOFF2Triplets[%d] = {\n", TRIPLETS);
	for (int r = 0; r < TRIPLETS; r++)
		printf("\t{ %d, %d, %d, %d, %d, %d, %d },\n", triplet[r][1], triplet[r][2], triplet[r][3], triplet[r][4],
		       triplet[r][5], triplet[r][6], triplet[r][7]);
	printf("};\n");
	free(html);
	return 0;
}
