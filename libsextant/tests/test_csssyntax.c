/*
 * test_csssyntax.c -- the syntax of CSS (csssyntax.c) against
 * css-parsing-tests, and the parts those leave out
 *
 * tests/data/css-parsing-tests holds the files of css-parsing-tests
 * (Simon Sapin; CC0: tests/data/css-parsing-tests/LICENSE) for the entry
 * points of CSS Syntax Level 3 the module still has. Each file is a JSON
 * array of inputs, each followed by what parsing it gives, written as the
 * suite's README describes. What the parser gives is written the same
 * way and compared.
 *
 * The suite is older than the module's current draft in three places,
 * which the cases are read through:
 *  - "U+..." is a unicode-range token only in the value of a
 *    unicode-range descriptor (5.5.11): the cases of
 *    component_value_list.json that expect unicode-range tokens are read
 *    that way;
 *  - the match tokens of the first drafts ("~=", "|=", "^=", "$=", "*=",
 *    "||") are two delims each now;
 *  - a list of declarations (5.4.5) reads at-rules and drops them: the
 *    at-rules declaration_list.json expects are taken out of what it
 *    expects.
 * one_declaration.json (whitespace around a value kept, the text read to
 * its end) and rule_list.json ("parse a list of rules", gone from the
 * module) test what the module no longer says; parsing one declaration
 * is tested by cases of its own here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "json.h"
#include "cssP.h"

#include <stdlib.h>
#include <string.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTS_DIRECTORY "tests/data/css-parsing-tests"
#define SHOWN_FAILURES 10

/* ------------------------------------------------------------------ */
/* What the parser gives, as the suite writes it                      */
/* ------------------------------------------------------------------ */

static Json *string(const char *s)
{
	Json *j = jsonNew(JSON_STRING);

	j->length = strlen(s);
	j->string = malloc(j->length + 1);
	memcpy(j->string, s, j->length + 1);
	return j;
}

static Json *number(double n)
{
	Json *j = jsonNew(JSON_NUMBER);

	j->number = n;
	return j;
}

static Json *array(const char *first)
{
	Json *j = jsonNew(JSON_ARRAY);

	if (first)
		jsonAdd(j, string(first));
	return j;
}

static Json *codePoint(unsigned c)
{
	char out[5];

	out[jsonPutUTF8(out, c)] = 0;
	return string(out);
}

static void addValues(Json *to, const W_CSSValueList *values);

static Json *numeric(const char *kind, const W_CSSValue *v)
{
	Json *j = array(kind);

	jsonAdd(j, string(v->representation));
	jsonAdd(j, number(v->number));
	jsonAdd(j, string(v->integer ? "integer" : "number"));
	if (v->type == W_CSSDimension)
		jsonAdd(j, string(v->text));
	return j;
}

static Json *pair(const char *a, const char *b)
{
	Json *j = array(a);

	jsonAdd(j, string(b));
	return j;
}

static Json *valueJson(const W_CSSValue *v)
{
	Json *j;

	switch (v->type) {
	case W_CSSIdent: return pair("ident", v->text);
	case W_CSSAtKeyword: return pair("at-keyword", v->text);
	case W_CSSHash:
		j = pair("hash", v->text);
		jsonAdd(j, string(v->hashID ? "id" : "unrestricted"));
		return j;
	case W_CSSString: return pair("string", v->text);
	case W_CSSBadString: return pair("error", "bad-string");
	case W_CSSURL: return pair("url", v->text);
	case W_CSSBadURL: return pair("error", "bad-url");
	case W_CSSDelim: return codePoint(v->delim);
	case W_CSSNumber: return numeric("number", v);
	case W_CSSPercentage: return numeric("percentage", v);
	case W_CSSDimension: return numeric("dimension", v);
	case W_CSSUnicodeRange:
		j = array("unicode-range");
		jsonAdd(j, number(v->rangeStart));
		jsonAdd(j, number(v->rangeEnd));
		return j;
	case W_CSSWhitespace: return string(" ");
	case W_CSSCDO: return string("<!--");
	case W_CSSCDC: return string("-->");
	case W_CSSColon: return string(":");
	case W_CSSSemicolon: return string(";");
	case W_CSSComma: return string(",");
	case W_CSSCloseSquare: return pair("error", "]");
	case W_CSSCloseParen: return pair("error", ")");
	case W_CSSCloseCurly: return pair("error", "}");
	case W_CSSFunction:
		j = pair("function", v->text);
		addValues(j, &v->values);
		return j;
	case W_CSSBlock:
		j = array(v->bracket == W_CSSOpenCurly ? "{}" : v->bracket == W_CSSOpenSquare ? "[]" : "()");
		addValues(j, &v->values);
		return j;
	default:
		return pair("unexpected", "token");
	}
}

static void addValues(Json *to, const W_CSSValueList *values)
{
	for (int i = 0; i < values->count; i++) {
		const W_CSSValue *v = &values->items[i];

		jsonAdd(to, valueJson(v));
		/* the suite writes the parse error of a string or url the end of the text ends after it */
		if (v->unclosed)
			jsonAdd(to, pair("error", v->type == W_CSSURL ? "eof-in-url" : "eof-in-string"));
	}
}

static Json *valuesJson(const W_CSSValueList *values)
{
	Json *j = array(NULL);

	addValues(j, values);
	return j;
}

static Json *declarationJson(const W_CSSDeclaration *d)
{
	Json *j = pair("declaration", d->name);

	jsonAdd(j, valuesJson(&d->value));
	jsonAdd(j, jsonNew(d->important ? JSON_TRUE : JSON_FALSE));
	return j;
}

static Json *ruleJson(const W_CSSRule *r)
{
	Json *j;

	if (r->type == W_CSSAtRule) {
		j = pair("at-rule", r->name);
		jsonAdd(j, valuesJson(&r->prelude));
		jsonAdd(j, r->hasBlock ? valuesJson(&r->block) : jsonNew(JSON_NULL));
		return j;
	}
	j = array("qualified rule");
	jsonAdd(j, valuesJson(&r->prelude));
	jsonAdd(j, valuesJson(&r->block));
	return j;
}

static Json *itemsJson(const W_CSSItemList *items)
{
	Json *j = array(NULL);

	for (int i = 0; i < items->count; i++) {
		const W_CSSItem *item = &items->items[i];

		if (item->type == W_CSSItemRule)
			jsonAdd(j, ruleJson(&item->rule));
		else if (item->type == W_CSSItemDeclaration)
			jsonAdd(j, declarationJson(&item->declaration));
		else
			jsonAdd(j, pair("error", "invalid"));
	}
	return j;
}

static Json *errorJson(W_CSSParseResult result)
{
	return pair("error", result == W_CSSEmpty ? "empty" : result == W_CSSExtraInput ? "extra-input" : "invalid");
}

/* ------------------------------------------------------------------ */
/* Comparing                                                          */
/* ------------------------------------------------------------------ */

static int same(const Json *a, const Json *b)
{
	if (a->type != b->type)
		return 0;
	switch (a->type) {
	case JSON_STRING:
		return a->length == b->length && memcmp(a->string, b->string, a->length) == 0;
	case JSON_NUMBER:
		return a->number == b->number;
	case JSON_ARRAY:
		if (a->count != b->count)
			return 0;
		for (int i = 0; i < a->count; i++)
			if (!same(a->items[i], b->items[i]))
				return 0;
		return 1;
	default:
		return 1;
	}
}

static void writeJson(FILE *f, const Json *j)
{
	switch (j->type) {
	case JSON_NULL: fputs("null", f); break;
	case JSON_TRUE: fputs("true", f); break;
	case JSON_FALSE: fputs("false", f); break;
	case JSON_NUMBER: fprintf(f, "%.17g", j->number); break;
	case JSON_STRING: fprintf(f, "\"%.*s\"", (int)j->length, j->string); break;
	default:
		fputc('[', f);
		for (int i = 0; i < j->count; i++) {
			if (i)
				fputs(", ", f);
			writeJson(f, j->items[i]);
		}
		fputc(']', f);
		break;
	}
}

static int contains(const Json *j, const char *s)
{
	if (j->type == JSON_STRING)
		return strcmp(j->string, s) == 0;
	for (int i = 0; j->type == JSON_ARRAY && i < j->count; i++)
		if (contains(j->items[i], s))
			return 1;
	return 0;
}

static int isHead(const Json *j, const char *head)
{
	return j->type == JSON_ARRAY && j->count && j->items[0]->type == JSON_STRING && strcmp(j->items[0]->string, head) == 0;
}

/* the match tokens of a list of component values (and of its blocks and functions) as the two delims they are now */
static void splitMatchTokens(Json *list, int first)
{
	static const char *const matches[] = { "~=", "|=", "^=", "$=", "*=", "||" };

	for (int i = first; i < list->count; i++) {
		Json *v = list->items[i];

		if (v->type == JSON_ARRAY) {
			if (isHead(v, "function"))
				splitMatchTokens(v, 2);
			else if (isHead(v, "{}") || isHead(v, "[]") || isHead(v, "()"))
				splitMatchTokens(v, 1);
			continue;
		}
		for (size_t m = 0; v->type == JSON_STRING && m < sizeof(matches) / sizeof(matches[0]); m++) {
			if (strcmp(v->string, matches[m]) != 0)
				continue;
			v->string[1] = 0;
			v->length = 1;
			jsonAdd(list, NULL);
			memmove(&list->items[i + 2], &list->items[i + 1], sizeof(Json *) * (size_t)(list->count - i - 2));
			list->items[i + 1] = string(matches[m] + 1);
			i++;
			break;
		}
	}
}

/* ------------------------------------------------------------------ */
/* The files                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	int cases, passed, failed, apart;
} Tally;

typedef Json *(*Parse)(const Json *input, Json *expected);

static void tallyCase(Tally *t, const char *file, const Json *input, Json *got, const Json *expected)
{
	if (got == NULL) {
		t->apart++;
		return;
	}
	t->cases++;
	if (same(got, expected)) {
		t->passed++;
	} else if (t->failed++ < SHOWN_FAILURES) {
		fprintf(stderr, "  %s: ", file);
		writeJson(stderr, input);
		fputs("\n    got      ", stderr);
		writeJson(stderr, got);
		fputs("\n    expected ", stderr);
		writeJson(stderr, expected);
		fputc('\n', stderr);
	}
	jsonFree(got);
}

static void runFile(Tally *t, const char *file, Parse parse)
{
	char path[1024];
	FILE *f;
	long size;
	char *text;
	Json *root;

	snprintf(path, sizeof(path), "%s/%s", TESTS_DIRECTORY, file);
	f = fopen(path, "rb");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	text[fread(text, 1, (size_t)size, f)] = 0;
	fclose(f);
	root = jsonParse(text);
	CHECK(root->type == JSON_ARRAY && root->count % 2 == 0);
	for (int i = 0; i + 1 < root->count; i += 2)
		tallyCase(t, file, root->items[i], parse(root->items[i], root->items[i + 1]), root->items[i + 1]);
	jsonFree(root);
	free(text);
}

static W_CSSSource *sourceOf(const Json *input)
{
	return W_NewCSSSource(input->string, input->length);
}

/* a non-ASCII ident code point (4.2): the code points of HTML's valid custom element names */
static int isNonASCIIIdent(unsigned c)
{
	static const unsigned ranges[][2] = {
		{ 0xB7, 0xB7 }, { 0xC0, 0xD6 }, { 0xD8, 0xF6 }, { 0xF8, 0x37D }, { 0x37F, 0x1FFF }, { 0x200C, 0x200D },
		{ 0x203F, 0x2040 }, { 0x2070, 0x218F }, { 0x2C00, 0x2FEF }, { 0x3001, 0xD7FF }, { 0xF900, 0xFDCF },
		{ 0xFDF0, 0xFFFD }, { 0x10000, 0x10FFFF },
	};

	for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
		if (c >= ranges[i][0] && c <= ranges[i][1])
			return 1;
	return 0;
}

/* an ident the suite expects holds a code point past ASCII that the draft no longer takes in one (its first
 * drafts took them all) */
static int hasOlderIdent(const Json *j)
{
	if (j->type != JSON_ARRAY)
		return 0;
	if (isHead(j, "ident") && j->count == 2 && j->items[1]->type == JSON_STRING) {
		const unsigned char *s = (const unsigned char *)j->items[1]->string;

		for (size_t i = 0; i < j->items[1]->length;) {
			unsigned c = s[i], more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;

			c &= more ? 0x3Fu >> more : 0x7Fu;
			for (unsigned k = 1; k <= more; k++)
				c = c << 6 | (s[i + k] & 0x3Fu);
			i += more + 1;
			if (c >= 0x80 && !isNonASCIIIdent(c))
				return 1;
		}
	}
	for (int i = 0; i < j->count; i++)
		if (hasOlderIdent(j->items[i]))
			return 1;
	return 0;
}

static Json *parseComponentValueList(const Json *input, Json *expected)
{
	W_CSSSource *source;
	W_CSSValueList values = { 0 };
	Json *got;

	if (hasOlderIdent(expected))
		return NULL;
	source = sourceOf(input);
	splitMatchTokens(expected, 0);
	if (contains(expected, "unicode-range"))
		W_ParseCSSUnicodeRangeValue(source, 0, source->length, &values);
	else
		W_ParseCSSComponentValues(source, &values);
	got = valuesJson(&values);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return got;
}

static Json *parseOneComponentValue(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSValue value;
	W_CSSParseResult result = W_ParseCSSComponentValue(source, &value);
	Json *got = result == W_CSSParsed ? valueJson(&value) : errorJson(result);

	(void)expected;
	W_FreeCSSValue(&value);
	W_FreeCSSSource(source);
	return got;
}

static Json *parseDeclarationList(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSItemList items = { 0 };
	Json *got;

	for (int i = 0; i < expected->count; i++) {
		if (isHead(expected->items[i], "at-rule")) {
			jsonFree(expected->items[i]);
			memmove(&expected->items[i], &expected->items[i + 1], sizeof(Json *) * (size_t)(expected->count - i - 1));
			expected->count--;
			i--;
		}
	}
	W_ParseCSSDeclarationList(source, &items);
	got = itemsJson(&items);
	W_FreeCSSItems(&items);
	W_FreeCSSSource(source);
	return got;
}

static Json *parseBlockContents(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSValueList block = { 0 };
	W_CSSItemList items = { 0 };
	Json *got;

	(void)expected;
	W_ParseCSSComponentValues(source, &block);
	W_ParseCSSBlockContents(source, &block, &items);
	got = itemsJson(&items);
	W_FreeCSSItems(&items);
	W_FreeCSSValues(&block);
	W_FreeCSSSource(source);
	return got;
}

static Json *parseOneRule(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSRule rule;
	W_CSSParseResult result = W_ParseCSSRule(source, &rule);
	Json *got = result == W_CSSParsed ? ruleJson(&rule) : errorJson(result);

	(void)expected;
	W_FreeCSSRule(&rule);
	W_FreeCSSSource(source);
	return got;
}

static Json *parseStylesheet(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSItemList rules = { 0 };
	Json *got;

	(void)expected;
	W_ParseCSSStylesheet(source, &rules);
	got = itemsJson(&rules);
	W_FreeCSSItems(&rules);
	W_FreeCSSSource(source);
	return got;
}

static const char *labelOf(const Json *input, const char *key)
{
	const Json *j = jsonGet(input, key);

	return j && j->type == JSON_STRING ? j->string : NULL;
}

/* the bytes a string of the suite stands for: U+0000 to U+00FF, one byte each */
static unsigned char *bytesOf(const Json *j, size_t *size)
{
	unsigned char *bytes = malloc(j->length + 1);
	const unsigned char *s = (const unsigned char *)j->string;
	size_t n = 0;

	for (size_t i = 0; i < j->length; n++) {
		if (s[i] < 0x80) {
			bytes[n] = s[i++];
		} else {
			bytes[n] = (unsigned char)((s[i] & 0x1F) << 6 | (s[i + 1] & 0x3F));
			i += 2;
		}
	}
	*size = n;
	return bytes;
}

static Json *parseStylesheetBytes(const Json *input, Json *expected)
{
	size_t size, length;
	unsigned char *bytes = bytesOf(jsonGet(input, "css_bytes"), &size);
	const W_Encoding *encoding = NULL;
	char *text = W_DecodeCSSStylesheet(bytes, size, labelOf(input, "protocol_encoding"),
					   labelOf(input, "environment_encoding"), &encoding, &length);
	W_CSSSource *source = W_NewCSSSource(text ? text : "", text ? length : 0);
	W_CSSItemList rules = { 0 };
	Json *got = array(NULL), *name;

	(void)expected;
	W_ParseCSSStylesheet(source, &rules);
	jsonAdd(got, itemsJson(&rules));
	name = string(encoding ? encoding->name : "");
	for (size_t i = 0; i < name->length; i++)
		if (name->string[i] >= 'A' && name->string[i] <= 'Z')
			name->string[i] = (char)(name->string[i] - 'A' + 'a');
	jsonAdd(got, name);
	W_FreeCSSItems(&rules);
	W_FreeCSSSource(source);
	free(text);
	free(bytes);
	return got;
}

static Json *parseAnPlusB(const Json *input, Json *expected)
{
	W_CSSSource *source = sourceOf(input);
	W_CSSValueList values = { 0 };
	long a, b;
	Json *got;

	(void)expected;
	W_ParseCSSComponentValues(source, &values);
	if (W_ParseCSSAnPlusB(&values, &a, &b)) {
		got = array(NULL);
		jsonAdd(got, number((double)a));
		jsonAdd(got, number((double)b));
	} else {
		got = jsonNew(JSON_NULL);
	}
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return got;
}

static void testSuite(void)
{
	static const struct {
		const char *file;
		Parse parse;
	} files[] = {
		{ "component_value_list.json", parseComponentValueList },
		{ "one_component_value.json", parseOneComponentValue },
		{ "declaration_list.json", parseDeclarationList },
		{ "blocks_contents.json", parseBlockContents },
		{ "one_rule.json", parseOneRule },
		{ "stylesheet.json", parseStylesheet },
		{ "stylesheet_bytes.json", parseStylesheetBytes },
		{ "An+B.json", parseAnPlusB },
	};
	Tally t = { 0 };

	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		runFile(&t, files[i].file, files[i].parse);
	printf("  css-parsing-tests: %d cases, %d right; apart: %d with ident code points the draft took out\n", t.cases,
	       t.passed, t.apart);
	CHECK(t.cases > 0);
	CHECK_INT(t.passed, t.cases);
}

/* ------------------------------------------------------------------ */
/* What the suite leaves out                                          */
/* ------------------------------------------------------------------ */

static W_CSSParseResult declarationOf(const char *text, W_CSSDeclaration *d)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSParseResult result = W_ParseCSSDeclaration(source, d);

	W_FreeCSSSource(source);
	return result;
}

/* parse a declaration (5.4.7): the whitespace around the value dropped, the value ending at a ";" */
static void testDeclaration(void)
{
	W_CSSDeclaration d;

	CHECK_INT(declarationOf("", &d), W_CSSEmpty);
	CHECK_INT(declarationOf("  /**/\n", &d), W_CSSEmpty);
	CHECK_INT(declarationOf("foo", &d), W_CSSInvalid);
	CHECK_INT(declarationOf("#foo:", &d), W_CSSInvalid);
	CHECK_INT(declarationOf("foo:;", &d), W_CSSExtraInput);

	CHECK_INT(declarationOf(" foo /**/ : ", &d), W_CSSParsed);
	CHECK_STR(d.name, "foo");
	CHECK_INT(d.value.count, 0);
	W_FreeCSSDeclaration(&d);

	CHECK_INT(declarationOf("foo: 9000  ! /**/\t IMPORTant /**/\f", &d), W_CSSParsed);
	CHECK_INT(d.important, 1);
	CHECK_INT(d.value.count, 1);
	CHECK(d.value.count == 1 && d.value.items[0].type == W_CSSNumber && d.value.items[0].number == 9000);
	W_FreeCSSDeclaration(&d);

	CHECK_INT(declarationOf("foo: 9000 !important!", &d), W_CSSParsed);
	CHECK_INT(d.important, 0);
	CHECK_INT(d.value.count, 5);
	W_FreeCSSDeclaration(&d);

	/* a {}-block is a whole value or none of it */
	CHECK_INT(declarationOf("foo: {a}", &d), W_CSSParsed);
	W_FreeCSSDeclaration(&d);
	CHECK_INT(declarationOf("foo: {a} b", &d), W_CSSInvalid);

	/* a custom property keeps its text, and may have a block with more */
	CHECK_INT(declarationOf("--x:  {a:b} c /* d */ !important", &d), W_CSSParsed);
	CHECK_STR(d.originalText, "{a:b} c");
	CHECK_INT(d.important, 1);
	W_FreeCSSDeclaration(&d);
}

/* "U+..." is one token in the value of a unicode-range descriptor, and only there (5.5.11) */
static void testUnicodeRange(void)
{
	W_CSSDeclaration d;
	W_CSSSource *source;
	W_CSSValueList values = { 0 };

	CHECK_INT(declarationOf("unicode-range: U+0-7F, u+4??, U+1F600", &d), W_CSSParsed);
	CHECK_INT(d.value.count, 7);
	if (d.value.count == 7) {
		CHECK_INT(d.value.items[0].type, W_CSSUnicodeRange);
		CHECK_INT(d.value.items[0].rangeStart, 0);
		CHECK_INT(d.value.items[0].rangeEnd, 0x7F);
		CHECK_INT(d.value.items[3].rangeStart, 0x400);
		CHECK_INT(d.value.items[3].rangeEnd, 0x4FF);
		CHECK_INT(d.value.items[6].rangeStart, 0x1F600);
		CHECK_INT(d.value.items[6].rangeEnd, 0x1F600);
	}
	W_FreeCSSDeclaration(&d);

	source = W_NewCSSSource("u+1", 3);
	W_ParseCSSComponentValues(source, &values);
	CHECK_INT(values.count, 2);
	CHECK(values.count && values.items[0].type == W_CSSIdent);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
}

/* nested rules and declarations of a style rule's block (5.5.5), and the places every item keeps */
static void testBlockContents(void)
{
	static const char text[] = "a { color: red; &:hover { color: blue } width: 1px; foo; }";
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSItemList rules = { 0 }, items = { 0 };
	char *s;

	W_ParseCSSStylesheet(source, &rules);
	CHECK_INT(rules.count, 1);
	if (rules.count != 1) {
		W_FreeCSSSource(source);
		return;
	}
	CHECK_INT(rules.items[0].start, 0);
	CHECK_INT(rules.items[0].end, strlen(text));
	W_ParseCSSBlockContents(source, &rules.items[0].rule.block, &items);
	CHECK_INT(items.count, 4);
	if (items.count == 4) {
		CHECK_INT(items.items[0].type, W_CSSItemDeclaration);
		CHECK_STR(items.items[0].declaration.name, "color");
		CHECK_INT(items.items[1].type, W_CSSItemRule);
		CHECK_INT(items.items[1].rule.type, W_CSSQualifiedRule);
		s = W_CSSSourceText(source, items.items[1].start, items.items[1].end);
		CHECK_STR(s, "&:hover { color: blue }");
		free(s);
		CHECK_INT(items.items[2].type, W_CSSItemDeclaration);
		CHECK_INT(items.items[3].type, W_CSSItemInvalid);
		s = W_CSSSourceText(source, items.items[3].start, items.items[3].end);
		CHECK_STR(s, "foo");
		free(s);
	}
	W_FreeCSSItems(&items);
	W_FreeCSSItems(&rules);
	W_FreeCSSSource(source);
}

/* a rule whose prelude begins as a custom property is dropped (5.5.3), its block too */
static void testCustomPropertyRule(void)
{
	static const char text[] = "--foo:hover { color: blue } p {}";
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSItemList rules = { 0 };

	W_ParseCSSStylesheet(source, &rules);
	CHECK_INT(rules.count, 2);
	if (rules.count == 2) {
		CHECK_INT(rules.items[0].type, W_CSSItemInvalid);
		CHECK_INT(rules.items[1].type, W_CSSItemRule);
	}
	W_FreeCSSItems(&rules);
	W_FreeCSSSource(source);
}

/* numbers read whatever the locale's decimal point, exact where a double can be */
static void testNumbers(void)
{
	static const struct {
		const char *text;
		double value;
		int integer;
	} cases[] = {
		{ "0.1", 0.1, 0 }, { "-.5e1", -5, 0 }, { "+12", 12, 1 }, { "1e-3", 0.001, 0 },
		{ "123456789012345678901234567890", 1.2345678901234568e29, 1 }, { "3.14159", 3.14159, 0 },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		W_CSSSource *source = W_NewCSSSource(cases[i].text, strlen(cases[i].text));
		W_CSSValue v;

		CHECK_INT(W_ParseCSSComponentValue(source, &v), W_CSSParsed);
		CHECK(v.type == W_CSSNumber && v.number == cases[i].value);
		CHECK_INT(v.integer, cases[i].integer);
		CHECK_STR(v.representation, cases[i].text);
		W_FreeCSSValue(&v);
		W_FreeCSSSource(source);
	}
}

/* blocks nested past W_CSS_MAX_NESTING: read without recursing deeper, the outermost block still one value */
static void testDeepNesting(void)
{
	enum { DEPTH = 1000000 };
	char *text = malloc(DEPTH + 1);
	W_CSSSource *source;
	W_CSSValueList values = { 0 };
	const W_CSSValue *v;
	int depth = 0;

	memset(text, '(', DEPTH);
	text[DEPTH] = 0;
	source = W_NewCSSSource(text, DEPTH);
	W_ParseCSSComponentValues(source, &values);
	CHECK_INT(values.count, 1);
	for (v = values.count ? &values.items[0] : NULL; v && v->type == W_CSSBlock; depth++)
		v = v->values.count ? &v->values.items[0] : NULL;
	CHECK_INT(depth, W_CSS_MAX_NESTING);
	CHECK(v != NULL && v->type == W_CSSOpenParen);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	free(text);
}

int main(void)
{
	RUN(testSuite);
	RUN(testDeclaration);
	RUN(testUnicodeRange);
	RUN(testBlockContents);
	RUN(testCustomPropertyRule);
	RUN(testNumbers);
	RUN(testDeepNesting);
	return testsDone();
}
