/*
 * test_cssproperties.c -- the grammars of CSS properties (cssgrammar.c)
 * against web-platform-tests, and the parts those leave out
 *
 * tests/data/wpt-css-parsing holds the files css/<spec>/parsing/
 * *-valid*.html and *-invalid*.html of web-platform-tests (3-Clause BSD
 * licence: tests/data/wpt-css-parsing/LICENSE.md). Their
 * test_valid_value(property, value) and test_invalid_value(property,
 * value) say whether a declaration is kept; the test reads them with
 * jsreader.h (cases built in loops are not read) and asks
 * W_CSSPropertyValueValidity. What CSSOM writes a value back as is not
 * looked at yet.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "jsreader.h"
#include "cssgrammarP.h"
#include "htmlP.h"

#include <stdlib.h>
#include <string.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TESTS_DIRECTORY "tests/data/wpt-css-parsing"
#ifndef SHOWN_FAILURES
#define SHOWN_FAILURES 40
#endif

typedef struct {
	int cases, passed, shown;
	int files;
	const char *file;
} Tally;

static char *readFile(const char *path, size_t *length)
{
	FILE *f = fopen(path, "rb");
	char *data;
	long size;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	data = malloc((size_t)size + 1);
	if (fread(data, 1, (size_t)size, f) != (size_t)size) {
		free(data);
		fclose(f);
		return NULL;
	}
	data[size] = 0;
	fclose(f);
	*length = (size_t)size;
	return data;
}

static W_CSSValueValidity validity(const char *property, const char *text)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSValueList values = { 0 };
	W_CSSValueValidity v;

	W_ParseCSSComponentValues(source, &values);
	v = W_CSSPropertyValueValidity(property, &values);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return v;
}

/* the declaration "property: text" is kept as valid should say */
static int kept(const char *property, const char *text, int valid)
{
	return (validity(property, text) != W_CSSValueInvalid) == valid;
}

/* test_valid_value and test_invalid_value (args NULL: only whether name is one of them) */
static int propertyCall(void *context, const char *name, const Value *args, int n)
{
	Tally *t = context;
	int valid = strcmp(name, "test_valid_value") == 0;

	if (!valid && strcmp(name, "test_invalid_value") != 0)
		return 0;
	if (args == NULL)
		return 1;
	if (n < 2 || args[0].type != ValueString || args[1].type != ValueString)
		return 1;
	t->cases++;
	if (kept(args[0].string, args[1].string, valid))
		t->passed++;
	else if (t->shown++ < SHOWN_FAILURES)
		printf("  %s: %s: \"%s\" should be %s\n", t->file, args[0].string, args[1].string,
		       valid ? "valid" : "invalid");
	return 1;
}

static void runFile(Tally *t, const char *path, const char *name)
{
	char *html, *script;
	size_t length;
	W_DomNode *document;
	Tokens tokens = { 0 };
	JsRunner run = { propertyCall, NULL, t, { { 0 }, { { 0 } }, 0 }, { { 0 } }, 0 };

	if ((html = readFile(path, &length)) == NULL)
		return;
	t->files++;
	t->file = name;
	document = W_ParseHTML(html, length, 1);
	script = scriptsOf(document);
	tokenize(script, strlen(script), &tokens);
	runCalls(&run, &tokens, 0, tokens.count - 1);
	freeRunner(&run);
	freeTokens(&tokens);
	free(script);
	free(html);
	W_FreeDomNode(document);
}

static void testWPT(void)
{
	DIR *top = opendir(TESTS_DIRECTORY);
	struct dirent *s;
	Tally t = { 0 };

	CHECK(top != NULL);
	if (top == NULL)
		return;
	while ((s = readdir(top)) != NULL) {
		char dirPath[1024];
		DIR *dir;
		struct dirent *e;

		if (s->d_name[0] == '.')
			continue;
		snprintf(dirPath, sizeof(dirPath), "%s/%s", TESTS_DIRECTORY, s->d_name);
		if ((dir = opendir(dirPath)) == NULL)
			continue;
		while ((e = readdir(dir)) != NULL) {
			char path[2048];

			if (strstr(e->d_name, ".html") == NULL)
				continue;
			snprintf(path, sizeof(path), "%s/%s", dirPath, e->d_name);
			runFile(&t, path, e->d_name);
		}
		closedir(dir);
	}
	closedir(top);
	printf("  WPT css/*/parsing: %d files, %d cases, %d right (%.1f%%)\n", t.files, t.cases, t.passed,
	       t.cases ? 100.0 * t.passed / t.cases : 0);
	CHECK(t.cases > 6000);
	CHECK(t.passed * 100 >= t.cases * 90);
}

static void testDeclarations(void)
{
	CHECK_INT(validity("width", "10px"), W_CSSValueValid);
	CHECK_INT(validity("WIDTH", "Auto"), W_CSSValueValid);
	CHECK_INT(validity("width", "inherit"), W_CSSValueWideKeyword);
	CHECK_INT(validity("width", "inherit 1px"), W_CSSValueInvalid);
	CHECK_INT(validity("width", "var(--a) 1px"), W_CSSValuePending);
	CHECK_INT(validity("width", "var(--a) )"), W_CSSValueInvalid);
	CHECK_INT(validity("--Name", "{ a } ;b"), W_CSSValueInvalid);
	CHECK_INT(validity("--Name", "{ a ; b } [ ]"), W_CSSValueCustom);
	CHECK_INT(validity("--Name", ""), W_CSSValueCustom);
	CHECK_INT(validity("no-such-property", "1px"), W_CSSValueInvalid);
	CHECK_INT(validity("width", ""), W_CSSValueInvalid);
	CHECK(W_CSSIsProperty("margin-left") && W_CSSIsProperty("--x") && !W_CSSIsProperty("margin-middle"));
}

static void testMath(void)
{
	CHECK(kept("width", "calc(10% + 2px)", 1));
	CHECK(kept("width", "calc(1px + 2)", 0));
	CHECK(kept("width", "calc(1px+2px)", 0));
	CHECK(kept("width", "calc(2px * 3)", 1));
	CHECK(kept("width", "calc(2px * 3px)", 0));
	CHECK(kept("width", "calc(2px * 3px / 1px)", 1));
	CHECK(kept("width", "min(1px, 2em, 3vw)", 1));
	CHECK(kept("width", "clamp(1px, 50%, 10em)", 1));
	CHECK(kept("width", "round(up, 11px, 2px)", 1));
	CHECK(kept("opacity", "calc(1 / 2)", 1));
	CHECK(kept("opacity", "calc(50%)", 1));
	CHECK(kept("opacity", "sin(30deg)", 1));
	CHECK(kept("rotate", "atan2(1px, 2px)", 1));
	CHECK(kept("rotate", "calc(1turn - 10deg)", 1));
	CHECK(kept("rotate", "calc(1turn - 10px)", 0));
	CHECK(kept("z-index", "calc(1 + 2)", 1));
	CHECK(kept("width", "calc((1px + 2px) * 2)", 1));
	CHECK(kept("width", "calc(pi * 1px)", 1));
}

static void testSyntax(void)
{
	static const struct {
		const char *syntax, *value;
		int matches;
	} cases[] = {
		{ "a b c", "a b c", 1 },
		{ "a b c", "a c", 0 },
		{ "a && b", "b a", 1 },
		{ "a && b", "a", 0 },
		{ "a || b || c", "c a", 1 },
		{ "a || b", "", 0 },
		{ "a | b", "b", 1 },
		{ "a{2,3}", "a a a", 1 },
		{ "a{2,3}", "a a a a", 0 },
		{ "a#", "a, a,a", 1 },
		{ "a#", "a, a,", 0 },
		{ "a#{2}", "a, a", 1 },
		{ "[a? b?]!", "", 0 },
		{ "[a? b?]!", "b", 1 },
		{ "a?, b", "b", 1 },
		{ "a?, b", ", b", 0 },
		{ "a, b?", "a", 1 },
		{ "a, b?", "a,", 0 },
		{ "<integer [0,10]>", "11", 0 },
		{ "<integer [0,10]>", "7", 1 },
		{ "<length [0,\xe2\x88\x9e]>", "-1px", 0 },
		{ "<angle [0deg,1turn]>", "2rad", 1 },
		{ "f( <number>#{2} )", "F(1, 2)", 1 },
		{ "'[' <custom-ident> ']'", "[a]", 1 },
		{ "<custom-ident>", "inherit", 0 },
		{ "<custom-ident>", "default", 0 },
		{ "<string>+", "'a' \"b\"", 1 },
		{ "<declaration-value>", "a ! b", 0 },
		{ "<any-value>", "a ! b", 1 },
		{ "[ a | b ]* c", "a b a c", 1 },
		{ "<'margin-left'>{1,4}", "1px auto 2%", 1 },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		W_CSSSource *source = W_NewCSSSource(cases[i].value, strlen(cases[i].value));
		W_CSSValueList values = { 0 };
		int r;

		W_ParseCSSComponentValues(source, &values);
		r = W_CSSValueMatchesSyntax(cases[i].syntax, &values);
		if (r != cases[i].matches)
			printf("  syntax \"%s\" on \"%s\": %d\n", cases[i].syntax, cases[i].value, r);
		CHECK_INT(r, cases[i].matches);
		W_FreeCSSValues(&values);
		W_FreeCSSSource(source);
	}
}

/* a value made to make backtracking explode is refused in reasonable time */
static void testLimits(void)
{
	char text[8192];
	size_t n = 0;
	clock_t start = clock();

	for (int i = 0; i < 1000; i++)
		n += (size_t)snprintf(text + n, sizeof(text) - n, "1px ");
	text[n] = 0;
	CHECK(kept("grid-template-columns", text, 1) || kept("grid-template-columns", text, 0));
	CHECK(kept("margin", text, 0));
	CHECK((double)(clock() - start) / CLOCKS_PER_SEC < 5);
	{
		char *deep = malloc(200001);
		W_CSSValueList none = { 0 };

		memset(deep, '[', 200000);
		deep[200000] = 0;
		CHECK(!W_CSSValueMatchesSyntax(deep, &none));
		/* values nested as deep as the parser keeps them, and a long list */
		deep[0] = 0;
		for (int i = 0; i < 300; i++)
			strcat(deep, "calc(");
		strcat(deep, "1px");
		for (int i = 0; i < 300; i++)
			strcat(deep, ")");
		CHECK(kept("width", deep, 1) || kept("width", deep, 0));
		deep[0] = 0;
		for (int i = 0; i < 2000; i++)
			strcat(deep, "1s, ");
		strcat(deep, "1s");
		CHECK(kept("transition-duration", deep, 1));
		free(deep);
	}
}

int main(void)
{
	RUN(testDeclarations);
	RUN(testMath);
	RUN(testSyntax);
	RUN(testLimits);
	RUN(testWPT);
	return testsDone();
}
