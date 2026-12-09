/*
 * test_csscounter.c -- counter styles (csscounter.c, csscounterdata.c)
 *
 * The predefined styles against the values CSS Counter Styles 3 gives
 * for them (its tables of 6 and 7), @counter-style rules of every
 * system and descriptor, symbols(), and the styles that cannot write a
 * value: fallbacks, loops, values too long to write.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "csscounterP.h"
#include "htmlP.h"

#include <stdlib.h>
#include <string.h>

#include <limits.h>
#include <stdio.h>
#include <string.h>

static W_CSSCascade *cascade;

static void useSheet(const char *sheet)
{
	W_FreeCSSCascade(cascade);
	cascade = W_NewCSSCascade(NULL);
	if (sheet)
		W_CSSCascadeAddText(cascade, W_CSSOriginAuthor, sheet, NULL);
}

/* a value in the style of that name (marker: with its prefix and suffix) checked */
static int checkName(const char *style, long value, int marker, const char *expected)
{
	W_CSSValue v;
	char *text;
	int same;

	memset(&v, 0, sizeof(v));
	v.type = W_CSSIdent;
	v.text = (char *)style;
	text = W_CSSCounterRepresentation(cascade, &v, value, marker);
	same = text && strcmp(text, expected) == 0;
	if (!same)
		fprintf(stderr, "  %s %ld: \"%s\", not \"%s\"\n", style, value, text ? text : "(null)", expected);
	free(text);
	return same;
}

#define STYLE(name, value, expected) CHECK(checkName(name, value, 0, expected))
#define MARKER(name, value, expected) CHECK(checkName(name, value, 1, expected))

static void testPredefined(void)
{
	useSheet(NULL);
	STYLE("decimal", 0, "0");
	STYLE("decimal", -5, "-5");
	STYLE("decimal", LONG_MIN, "-9223372036854775808");
	MARKER("decimal", 3, "3. ");
	STYLE("decimal-leading-zero", 5, "05");
	STYLE("decimal-leading-zero", -5, "-5");
	STYLE("lower-roman", 1, "i");
	STYLE("lower-roman", 4, "iv");
	STYLE("lower-roman", 1999, "mcmxcix");
	STYLE("upper-roman", 3999, "MMMCMXCIX");
	/* past its range (1 to 3999): decimal */
	STYLE("upper-roman", 4000, "4000");
	STYLE("lower-roman", 0, "0");
	STYLE("upper-alpha", 1, "A");
	STYLE("upper-alpha", 26, "Z");
	STYLE("upper-alpha", 27, "AA");
	STYLE("lower-alpha", 703, "aaa");
	STYLE("upper-alpha", 0, "0");
	STYLE("upper-alpha", -1, "-1");
	STYLE("lower-greek", 3, "\xCE\xB3");
	STYLE("hebrew", 15, "\xD7\x98\xD7\x95");
	STYLE("armenian", 1, "\xD4\xB1");
	STYLE("georgian", 10, "\xE1\x83\x98");
	STYLE("arabic-indic", 42, "\xD9\xA4\xD9\xA2");
	STYLE("cjk-decimal", 2024, "\xE4\xBA\x8C\xE3\x80\x87\xE4\xBA\x8C\xE5\x9B\x9B");
	MARKER("disc", 1, "\xE2\x80\xA2 ");
	MARKER("circle", 7, "\xE2\x97\xA6 ");
	MARKER("square", 2, "\xE2\x96\xAA ");
	MARKER("disclosure-closed", 1, "\xE2\x96\xB8 ");
	MARKER("disclosure-open", 1, "\xE2\x96\xBE ");
	/* fixed: 子 to 亥, then decimal */
	STYLE("cjk-earthly-branch", 1, "\xE5\xAD\x90");
	STYLE("cjk-earthly-branch", 13, "13");
	/* the names this specification defines, in any case */
	STYLE("LOWER-Roman", 2, "ii");
	MARKER("no-such-style", 4, "4. ");
}

/* the table of 7.1 */
static void testLonghandEastAsian(void)
{
	useSheet(NULL);
	STYLE("japanese-informal", 0, "\xE3\x80\x87");
	STYLE("japanese-informal", 11, "\xE5\x8D\x81\xE4\xB8\x80");
	STYLE("japanese-informal", 6001, "\xE5\x85\xAD\xE5\x8D\x83\xE4\xB8\x80");
	STYLE("japanese-formal", 10, "\xE5\xA3\xB1\xE6\x8B\xBE");
	STYLE("korean-hangul-formal", 11, "\xEC\x9D\xBC\xEC\x8B\xAD\xEC\x9D\xBC");
	/* the Chinese algorithm */
	STYLE("simp-chinese-informal", 0, "\xE9\x9B\xB6");
	STYLE("simp-chinese-informal", 10, "\xE5\x8D\x81");
	STYLE("simp-chinese-informal", 11, "\xE5\x8D\x81\xE4\xB8\x80");
	STYLE("simp-chinese-informal", 99, "\xE4\xB9\x9D\xE5\x8D\x81\xE4\xB9\x9D");
	STYLE("simp-chinese-informal", 100, "\xE4\xB8\x80\xE7\x99\xBE");
	STYLE("simp-chinese-informal", 101, "\xE4\xB8\x80\xE7\x99\xBE\xE9\x9B\xB6\xE4\xB8\x80");
	STYLE("simp-chinese-informal", 110, "\xE4\xB8\x80\xE7\x99\xBE\xE4\xB8\x80\xE5\x8D\x81");
	STYLE("simp-chinese-informal", 6001, "\xE5\x85\xAD\xE5\x8D\x83\xE9\x9B\xB6\xE4\xB8\x80");
	STYLE("simp-chinese-formal", 10, "\xE5\xA3\xB9\xE6\x8B\xBE");
	STYLE("trad-chinese-formal", 6001, "\xE9\x99\xB8\xE4\xBB\x9F\xE9\x9B\xB6\xE5\xA3\xB9");
	STYLE("cjk-ideographic", 99, "\xE4\xB9\x9D\xE5\x8D\x81\xE4\xB9\x9D");
	STYLE("simp-chinese-informal", -3, "\xE8\xB4\x9F\xE4\xB8\x89");
	MARKER("trad-chinese-informal", 2, "\xE4\xBA\x8C\xE3\x80\x81");
	/* past 9999: cjk-decimal */
	STYLE("simp-chinese-informal", 10000, "\xE4\xB8\x80\xE3\x80\x87\xE3\x80\x87\xE3\x80\x87\xE3\x80\x87");
	/* 7.2 and its examples */
	STYLE("ethiopic-numeric", 1, "\xE1\x8D\xA9");
	STYLE("ethiopic-numeric", 100, "\xE1\x8D\xBB");
	STYLE("ethiopic-numeric", 78010092,
	      "\xE1\x8D\xB8\xE1\x8D\xB0\xE1\x8D\xBB\xE1\x8D\xA9\xE1\x8D\xBC\xE1\x8D\xBA\xE1\x8D\xAA");
	STYLE("ethiopic-numeric", 780100000092L,
	      "\xE1\x8D\xB8\xE1\x8D\xB0\xE1\x8D\xBB\xE1\x8D\xA9\xE1\x8D\xBC\xE1\x8D\xBC\xE1\x8D\xBA\xE1\x8D\xAA");
	MARKER("ethiopic-numeric", 2, "\xE1\x8D\xAA/ ");
	STYLE("ethiopic-numeric", 0, "0");
}

static void testRules(void)
{
	useSheet("@counter-style paren { system: extends decimal; suffix: \") \"; prefix: \"(\" }\n"
		 "@counter-style loop-a { system: extends loop-b; suffix: \"a\" }\n"
		 "@counter-style loop-b { system: extends loop-a }\n"
		 "@counter-style ab { system: fixed; symbols: a b; fallback: upper-roman }\n"
		 "@counter-style fb-1 { system: fixed; symbols: x; fallback: fb-2 }\n"
		 "@counter-style fb-2 { system: fixed; symbols: y; fallback: fb-1 }\n"
		 "@counter-style binary { system: numeric; symbols: \"0\" \"1\"; pad: 4 \"0\" }\n"
		 "@counter-style accounting { system: extends decimal; negative: \"(\" \")\" }\n"
		 "@counter-style ranged { system: extends decimal; range: 1 3, 7 infinite; fallback: upper-alpha }\n"
		 "@counter-style dice { system: additive; additive-symbols: 6 \"\\2685\", 5 \"\\2684\", 1 \"\\2680\", 0 \"_\" }\n"
		 "@counter-style stars { system: symbolic; symbols: \"*\" \"+\" }\n"
		 "@counter-style cycle { system: cyclic; symbols: a b c }\n"
		 "@counter-style fixed5 { system: fixed 5; symbols: e f }\n"
		 "@counter-style fixed-negative { system: fixed -3; symbols: a b }\n"
		 "@counter-style broken { system: alphabetic; symbols: x }\n"
		 "@counter-style broken-extends { system: extends decimal; symbols: x }\n"
		 "@counter-style huge-pad { system: extends decimal; pad: 1000000000 \"0\" }\n"
		 "@counter-style Paren { system: cyclic; symbols: P }\n");
	MARKER("paren", 3, "(3) ");
	STYLE("loop-a", 5, "5");
	MARKER("loop-a", 5, "5a");
	STYLE("ab", 2, "b");
	STYLE("ab", 3, "III");
	STYLE("fb-1", 5, "5");
	STYLE("binary", 3, "0011");
	STYLE("binary", -3, "-011");
	STYLE("accounting", -7, "(7)");
	STYLE("ranged", 2, "2");
	STYLE("ranged", 5, "E");
	STYLE("ranged", 9, "9");
	STYLE("dice", 12, "\xE2\x9A\x85\xE2\x9A\x85");
	STYLE("dice", 8, "\xE2\x9A\x85\xE2\x9A\x80\xE2\x9A\x80");
	STYLE("dice", 0, "_");
	STYLE("stars", 3, "**");
	STYLE("stars", 4, "++");
	/* more symbols than a representation may have: its fallback */
	STYLE("stars", 1000000, "1000000");
	STYLE("cycle", 4, "a");
	STYLE("cycle", 0, "c");
	STYLE("cycle", -1, "b");
	STYLE("fixed5", 6, "f");
	STYLE("fixed5", 4, "4");
	STYLE("fixed-negative", -2, "b");
	/* a value whose distance from the first one does not fit a long */
	STYLE("fixed-negative", LONG_MAX, "9223372036854775807");
	/* invalid rules: no style, decimal */
	STYLE("broken", 2, "2");
	STYLE("broken-extends", 2, "2");
	/* a padding longer than a representation may be */
	{
		W_CSSValue v;
		char *text;

		memset(&v, 0, sizeof(v));
		v.type = W_CSSIdent;
		v.text = "huge-pad";
		text = W_CSSCounterRepresentation(cascade, &v, 7, 0);
		CHECK(text && strlen(text) <= 1000 && text[strlen(text) - 1] == '7');
		free(text);
	}
	/* a name of an author's style is case-sensitive */
	STYLE("Paren", 2, "P");
}

/* symbols() as list-style-type gives it */
static void testSymbols(void)
{
	static const struct {
		const char *style;
		long value;
		const char *expected;
	} cases[] = {
		{ "symbols(cyclic \"*\" \"+\")", 3, "* " },
		{ "symbols(\"a\" \"b\")", 3, "aa " },
		{ "symbols(numeric \"0\" \"1\")", 5, "101 " },
		{ "symbols(alphabetic \"x\" \"y\")", 3, "xx " },
		{ "symbols(fixed \"one\")", 2, "2 " },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char html[256];
		W_DomNode *d;
		W_CSSStyle *root, *style;
		const W_DomNode *p;
		const W_CSSValueList *v;
		char *text = NULL;

		snprintf(html, sizeof(html), "<p style='list-style-type: %s'>x", cases[i].style);
		d = W_ParseHTML(html, strlen(html), 1);
		useSheet(NULL);
		for (p = d; p && !W_DomIsHTML(p, "p"); p = p->first ? p->first : p->next)
			;
		CHECK(p != NULL);
		if (p == NULL) {
			W_FreeDomNode(d);
			continue;
		}
		root = W_CSSComputeStyle(cascade, p, NULL, W_CSSNoPseudoElement);
		style = root;
		v = W_CSSStyleValue(style, W_CSSPropertyIndex("list-style-type"));
		for (int k = 0; v && k < v->count; k++)
			if (v->items[k].type == W_CSSFunction) {
				text = W_CSSCounterRepresentation(cascade, &v->items[k], cases[i].value, 1);
				break;
			}
		if (text == NULL || strcmp(text, cases[i].expected) != 0)
			fprintf(stderr, "  %s %ld: \"%s\", not \"%s\"\n", cases[i].style, cases[i].value,
				text ? text : "(null)", cases[i].expected);
		CHECK(text && strcmp(text, cases[i].expected) == 0);
		free(text);
		W_FreeCSSStyle(root);
		W_FreeDomNode(d);
	}
}

int main(void)
{
	RUN(testPredefined);
	RUN(testLonghandEastAsian);
	RUN(testRules);
	RUN(testSymbols);
	W_FreeCSSCascade(cascade);
	return testsDone();
}
