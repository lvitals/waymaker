/*
 * genwebp.c -- the tables of WebP's decoders as C, from their specifications
 *
 *   tools/genwebp rfc6386.txt rfc9649.txt > src/webpdata.c
 *
 * RFC 6386 (VP8 Data Format and Decoding Guide, the lossy WebP) gives
 * its tables as C in its text: the probabilities of the key frame modes
 * (kf_ymode_prob, kf_uv_mode_prob, kf_bmode_prob), of the DCT tokens
 * (default_coeff_probs) and of their updates (coeff_update_probs), the
 * quantizer steps (dc_qlookup, ac_qlookup), the bands of the coefficients
 * (coeff_bands), their zig-zag order (zigzag) and the extra bits of the
 * large ones (Pcat1 to Pcat6). RFC 9649 (WebP Image Format) gives the
 * order of the code length codes of the lossless format
 * (kCodeLengthCodeOrder) and, as Figure 20, the distance map. Each table
 * is found by its name in the text, the page headers and footers and the
 * comments taken out, and checked for its size.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VALUES 2048
#define DISTANCE_CODES 120
#define FIGURE_END "Figure 20:"
#define DISTANCE_START "(0, 1),"

/* the text of a file, its page breaks (form feeds, the headers and footers of an RFC page) and comments out */
static char *readText(const char *path)
{
	FILE *f = fopen(path, "rb");
	char line[1024], *text;
	size_t size = 0, capacity = 1 << 20;
	int comment = 0;

	if (f == NULL) {
		perror(path);
		exit(1);
	}
	text = malloc(capacity);
	while (fgets(line, sizeof(line), f)) {
		size_t n;

		if (strchr(line, '\f') || strstr(line, "[Page ") || strncmp(line, "RFC ", 4) == 0)
			continue;
		/* C comments, across lines */
		for (char *s = line; *s;) {
			if (comment) {
				char *end = strstr(s, "*/");

				if (end == NULL) {
					*s = 0;
					break;
				}
				memmove(s, end + 2, strlen(end + 2) + 1);
				comment = 0;
			} else if (s[0] == '/' && s[1] == '*') {
				char *end = strstr(s + 2, "*/");

				if (end == NULL) {
					*s = 0;
					comment = 1;
					break;
				}
				memmove(s, end + 2, strlen(end + 2) + 1);
			} else if (s[0] == '/' && s[1] == '/') {
				*s = 0;
				break;
			} else {
				s++;
			}
		}
		n = strlen(line);
		if (size + n + 2 > capacity) {
			capacity *= 2;
			text = realloc(text, capacity);
		}
		memcpy(text + size, line, n);
		size += n;
	}
	text[size] = 0;
	fclose(f);
	return text;
}

static int isNameChar(int c)
{
	return isalnum(c) || c == '_';
}

/*
 * The integers of the array the text defines as name: the first place
 * where the name, as a whole word, is followed by an initializer ("=" and
 * "{" before any ";"), its values up to the "}" that closes it.
 */
static int extract(const char *text, const char *name, long *values, int max)
{
	size_t n = strlen(name);

	for (const char *s = strstr(text, name); s; s = strstr(s + 1, name)) {
		const char *p = s + n, *equals, *semicolon, *brace;
		int depth = 0, count = 0;

		if ((s > text && isNameChar((unsigned char)s[-1])) || isNameChar((unsigned char)*p))
			continue;
		equals = strchr(p, '=');
		semicolon = strchr(p, ';');
		if (equals == NULL || (semicolon && semicolon < equals))
			continue;
		brace = strchr(equals, '{');
		if (brace == NULL || (semicolon && semicolon < brace))
			continue;
		for (p = brace; *p; p++) {
			if (*p == '{') {
				depth++;
			} else if (*p == '}') {
				if (--depth == 0)
					return count;
			} else if (isdigit((unsigned char)*p) || (*p == '-' && isdigit((unsigned char)p[1]))) {
				char *end;

				if (count == max) {
					fprintf(stderr, "genwebp: %s has more than %d values\n", name, max);
					exit(1);
				}
				values[count++] = strtol(p, &end, 10);
				p = end - 1;
			} else if (isalpha((unsigned char)*p) || *p == '_') {
				/* a name inside: not a table of numbers */
				break;
			}
		}
	}
	fprintf(stderr, "genwebp: no table %s\n", name);
	exit(1);
}

static void writeTable(const char *type, const char *name, const long *values, int count)
{
	printf("const %s %s[%d] = {", type, name, count);
	for (int i = 0; i < count; i++)
		printf("%s%ld,", i % 16 ? " " : "\n\t", values[i]);
	printf("\n};\n\n");
}

/* a table of the text: written under the name, after its size is checked */
static void table(const char *text, const char *name, const char *as, const char *type, int expected)
{
	long values[MAX_VALUES];
	int count = extract(text, name, values, MAX_VALUES);

	if (count != expected) {
		fprintf(stderr, "genwebp: %s has %d values, not %d\n", name, count, expected);
		exit(1);
	}
	writeTable(type, as, values, count);
}

/* Figure 20 of RFC 9649: the (xi, yi) of each distance code, in order */
static void distanceMap(const char *text)
{
	const char *s = strstr(text, DISTANCE_START), *end = s ? strstr(s, FIGURE_END) : NULL;
	long values[DISTANCE_CODES * 2];
	int count = 0;

	if (s == NULL || end == NULL) {
		fprintf(stderr, "genwebp: no distance map\n");
		exit(1);
	}
	for (; s < end; s++) {
		if (isdigit((unsigned char)*s) || (*s == '-' && isdigit((unsigned char)s[1]))) {
			char *stop;

			if (count == DISTANCE_CODES * 2)
				break;
			values[count++] = strtol(s, &stop, 10);
			s = stop - 1;
		}
	}
	if (count != DISTANCE_CODES * 2) {
		fprintf(stderr, "genwebp: the distance map has %d values, not %d\n", count, DISTANCE_CODES * 2);
		exit(1);
	}
	writeTable("signed char", "W_VP8LDistanceMap", values, count);
}

int main(int argc, char **argv)
{
	char *vp8, *webp;

	if (argc != 3) {
		fprintf(stderr, "usage: %s rfc6386.txt rfc9649.txt > src/webpdata.c\n", argv[0]);
		return 1;
	}
	vp8 = readText(argv[1]);
	webp = readText(argv[2]);
	printf("/* made by tools/genwebp from RFC 6386 and RFC 9649: do not edit */\n");
	printf("#include \"webpP.h\"\n\n");
	table(vp8, "kf_ymode_prob", "W_VP8KeyYModeProbs", "unsigned char", 4);
	table(vp8, "kf_uv_mode_prob", "W_VP8KeyUVModeProbs", "unsigned char", 3);
	table(vp8, "kf_bmode_prob", "W_VP8KeyBModeProbs", "unsigned char", 10 * 10 * 9);
	table(vp8, "default_coeff_probs", "W_VP8DefaultCoeffProbs", "unsigned char", 4 * 8 * 3 * 11);
	table(vp8, "coeff_update_probs", "W_VP8CoeffUpdateProbs", "unsigned char", 4 * 8 * 3 * 11);
	table(vp8, "dc_qlookup", "W_VP8DCQuant", "short", 128);
	table(vp8, "ac_qlookup", "W_VP8ACQuant", "short", 128);
	table(vp8, "coeff_bands", "W_VP8CoeffBands", "unsigned char", 16);
	table(vp8, "zigzag", "W_VP8Zigzag", "unsigned char", 16);
	table(vp8, "Pcat1", "W_VP8Cat1", "unsigned char", 2);
	table(vp8, "Pcat2", "W_VP8Cat2", "unsigned char", 3);
	table(vp8, "Pcat3", "W_VP8Cat3", "unsigned char", 4);
	table(vp8, "Pcat4", "W_VP8Cat4", "unsigned char", 5);
	table(vp8, "Pcat5", "W_VP8Cat5", "unsigned char", 6);
	table(vp8, "Pcat6", "W_VP8Cat6", "unsigned char", 12);
	table(webp, "kCodeLengthCodeOrder", "W_VP8LCodeLengthOrder", "unsigned char", 19);
	distanceMap(webp);
	free(vp8);
	free(webp);
	return 0;
}
