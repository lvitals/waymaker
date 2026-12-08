/*
 * test_linebreak.c -- the line breaking of Unicode (linebreak.c) against
 * the LineBreakTest.txt of the Unicode Character Database, and the
 * tailorings of CSS Text 3
 *
 * tests/data/unicode/LineBreakTest.txt (Unicode License v3:
 * tests/data/unicode/LICENSE.md): each line a text as hexadecimal code
 * points, "×" where no break may come before one and "÷" where one may,
 * at the start and at the end too.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "linebreakP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FILE "tests/data/unicode/LineBreakTest.txt"
#define LINE_MAX_BYTES 65536
#define TEXT_MAX 256
#define SHOWN_FAILURES 10

#define NO_BREAK "\xc3\x97"		/* × */
#define BREAK "\xc3\xb7"		/* ÷ */

/* a line of the test: its code points and the breaks it expects (1 a break) */
static int parseLine(const char *line, unsigned *text, unsigned char *expected)
{
	const char *s = line;
	int count = 0;

	while (*s && *s != '#') {
		if (strncmp(s, NO_BREAK, strlen(NO_BREAK)) == 0 || strncmp(s, BREAK, strlen(BREAK)) == 0) {
			if (count > TEXT_MAX)
				return -1;
			expected[count] = strncmp(s, BREAK, strlen(BREAK)) == 0;
			s += strlen(BREAK);
		} else if ((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'F')) {
			char *end;

			if (count >= TEXT_MAX)
				return -1;
			text[count++] = (unsigned)strtoul(s, &end, 16);
			s = end;
		} else
			s++;
	}
	return count;
}

static void testUnicodeSuite(void)
{
	static char line[LINE_MAX_BYTES];
	unsigned text[TEXT_MAX];
	unsigned char expected[TEXT_MAX + 1], breaks[TEXT_MAX + 1];
	int cases = 0, failures = 0;
	FILE *f = fopen(TEST_FILE, "r");

	CHECK(f != NULL);
	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f)) {
		int count, wrong = 0;

		if (line[0] == '#' || line[0] == '\n')
			continue;
		count = parseLine(line, text, expected);
		CHECK(count > 0);
		if (count <= 0)
			continue;
		cases++;
		W_FindLineBreaks(text, count, W_LineBreakStrict, W_WordBreakNormal, breaks);
		/* the test does not tell a mandatory break from another */
		for (int i = 0; i <= count; i++)
			if ((breaks[i] != W_BreakProhibited) != expected[i])
				wrong = 1;
		if (wrong && failures++ < SHOWN_FAILURES)
			fprintf(stderr, "  linebreak: %s", line);
	}
	fclose(f);
	printf("  LineBreakTest: %d of %d\n", cases - failures, cases);
	CHECK_INT(failures, 0);
	CHECK(cases > 10000);
}

/* the opportunities of a UTF-32 text as a string: "|" allowed, "!" mandatory before each character */
static void breaksOf(const unsigned *text, int count, W_LineBreakStrictness strictness, W_WordBreak wordBreak,
		     char *out)
{
	unsigned char breaks[TEXT_MAX + 1];

	W_FindLineBreaks(text, count, strictness, wordBreak, breaks);
	for (int i = 0; i <= count; i++)
		out[i] = breaks[i] == W_BreakMandatory ? '!' : breaks[i] == W_BreakAllowed ? '|' : '.';
	out[count + 1] = 0;
}

static int ascii(const char *s, unsigned *text)
{
	int n = 0;

	while (s[n]) {
		text[n] = (unsigned char)s[n];
		n++;
	}
	return n;
}

static void testTailorings(void)
{
	unsigned text[TEXT_MAX];
	char out[TEXT_MAX + 2];
	/* ぁ (CJ) after あ (ID) */
	unsigned kana[] = { 0x3042, 0x3041, 0x3042 };
	/* 々 (an iteration mark, NS) */
	unsigned mark[] = { 0x5B57, 0x3005 };
	/* 한국 어 */
	unsigned hangul[] = { 0xD55C, 0xAD6D, 0x20, 0xC5B4 };
	/* e + combining acute */
	unsigned combining[] = { 'e', 0x301, 'x' };
	int n;

	breaksOf(kana, 3, W_LineBreakStrict, W_WordBreakNormal, out);
	CHECK_STR(out, "..|!");
	breaksOf(kana, 3, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, ".||!");
	breaksOf(mark, 2, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, "..!");
	breaksOf(mark, 2, W_LineBreakLoose, W_WordBreakNormal, out);
	CHECK_STR(out, ".|!");

	n = ascii("ab cd", text);
	breaksOf(text, n, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, "...|.!");
	breaksOf(text, n, W_LineBreakNormal, W_WordBreakAll, out);
	CHECK_STR(out, ".|.||!");
	breaksOf(text, n, W_LineBreakAnywhere, W_WordBreakNormal, out);
	CHECK_STR(out, ".||||!");

	breaksOf(hangul, 4, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, ".|.|!");
	breaksOf(hangul, 4, W_LineBreakNormal, W_WordBreakKeepAll, out);
	CHECK_STR(out, "...|!");

	/* the mark stays with its base, anywhere too */
	breaksOf(combining, 3, W_LineBreakAnywhere, W_WordBreakNormal, out);
	CHECK_STR(out, "..|!");

	/* hard breaks */
	n = ascii("a\r\nb\nc", text);
	breaksOf(text, n, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, "...!.!!");

	/* an object in the line: a break on either side */
	text[0] = 'a';
	text[1] = 0xFFFC;
	text[2] = 'b';
	breaksOf(text, 3, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, ".||!");

	/* nothing at all */
	breaksOf(text, 0, W_LineBreakNormal, W_WordBreakNormal, out);
	CHECK_STR(out, "!");
}

/* a long run of spaces, digits and separators, of flags: one pass, the same answer as a short one */
static void testLongRuns(void)
{
	enum { LONG = 200000 };
	unsigned *text = malloc(sizeof(unsigned) * LONG);
	unsigned char *breaks = malloc(LONG + 1);
	int allowed = 0;

	CHECK(text && breaks);
	if (!text || !breaks) {
		free(text);
		free(breaks);
		return;
	}
	text[0] = '(';
	for (int i = 1; i < LONG - 1; i++)
		text[i] = ' ';
	text[LONG - 1] = 'a';
	W_FindLineBreaks(text, LONG, W_LineBreakNormal, W_WordBreakNormal, breaks);
	/* OP SP* × */
	CHECK_INT(breaks[LONG - 1], W_BreakProhibited);

	text[0] = '1';
	for (int i = 1; i < LONG - 1; i++)
		text[i] = i % 2 ? ',' : '/';
	text[LONG - 1] = '%';
	W_FindLineBreaks(text, LONG, W_LineBreakNormal, W_WordBreakNormal, breaks);
	/* NU (SY | IS)* × PO */
	CHECK_INT(breaks[LONG - 1], W_BreakProhibited);

	for (int i = 0; i < LONG; i++)
		text[i] = 0x1F1E6;	/* REGIONAL INDICATOR SYMBOL LETTER A */
	W_FindLineBreaks(text, LONG, W_LineBreakNormal, W_WordBreakNormal, breaks);
	for (int i = 1; i < LONG; i++)
		allowed += breaks[i] == W_BreakAllowed;
	/* pairs */
	CHECK_INT(allowed, LONG / 2 - 1);
	free(text);
	free(breaks);
}

int main(void)
{
	RUN(testUnicodeSuite);
	RUN(testTailorings);
	RUN(testLongRuns);
	return testsDone();
}
