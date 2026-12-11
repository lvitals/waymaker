/*
 * test_jslexer.c -- the lexical grammar of ECMAScript (script/jslexer.c)
 * and the values of its numeric literals (script/jsnumber.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "jsP.h"

#include <math.h>
#include <string.h>

static W_JSLexer lexer;

static const W_JSToken *start(const char *source, int module)
{
	W_JSFreeLexer(&lexer);
	W_JSInitLexer(&lexer, source, strlen(source), module);
	return W_JSNextToken(&lexer, W_JSGoalRegExp);
}

static const W_JSToken *next(void)
{
	return W_JSNextToken(&lexer, W_JSGoalDiv);
}

/* the tokens of a source as text: identifiers by name, punctuators as written, numbers by value, the rest by
 * kind, separated by spaces; ERROR at an error */
static const char *tokens(const char *source, int module)
{
	static char out[1024];
	const W_JSToken *t = start(source, module);

	out[0] = 0;
	for (; t->type != W_JSTokenEnd; t = next()) {
		char item[128];

		switch (t->type) {
		case W_JSTokenIdentifier: snprintf(item, sizeof(item), "%s", t->name); break;
		case W_JSTokenPrivateName: snprintf(item, sizeof(item), "#%s", t->name); break;
		case W_JSTokenPunctuator: snprintf(item, sizeof(item), "%s", W_JSPunctuatorText(t->punctuator)); break;
		case W_JSTokenNumber: snprintf(item, sizeof(item), "%.17g", t->number); break;
		case W_JSTokenBigInt: snprintf(item, sizeof(item), "%sn", t->digits); break;
		case W_JSTokenString: snprintf(item, sizeof(item), "STR"); break;
		case W_JSTokenTemplate: snprintf(item, sizeof(item), "TPL"); break;
		case W_JSTokenRegExp: snprintf(item, sizeof(item), "RE"); break;
		default: snprintf(item, sizeof(item), "ERROR"); break;
		}
		if (out[0])
			strcat(out, " ");
		strcat(out, item);
		if (t->type == W_JSTokenError)
			break;
	}
	return out;
}

/* a token's UTF-16 value equals the ASCII text */
static int unitsAre(const W_JSUnits *u, const char *ascii)
{
	size_t n = strlen(ascii);

	if (u->length != n)
		return 0;
	for (size_t i = 0; i < n; i++)
		if (u->units[i] != (unsigned char)ascii[i])
			return 0;
	return 1;
}

/* 12.8: the longest punctuator; ?. not before a digit */
static void testPunctuators(void)
{
	CHECK_STR(tokens("a >>>= b >>> c >> d > e", 0), "a >>>= b >>> c >> d > e");
	CHECK_STR(tokens("a ?\?= b ?? c ?.d ?.5 : 1", 0), "a ?\?= b ?? c ?. d ? 0.5 : 1");
	CHECK_STR(tokens("x **= y ** z => ... &&= ||= !== ===", 0), "x **= y ** z => ... &&= ||= !== ===");
	CHECK_STR(tokens("{}()[];,<=>=", 0), "{ } ( ) [ ] ; , <= >=");
	CHECK_STR(tokens("a@", 0), "a ERROR");
}

/* 12.7: Unicode identifiers, escapes, private names */
static void testIdentifiers(void)
{
	const W_JSToken *t;

	CHECK_STR(tokens("ação $_x \xE5\xA4\x89\xE6\x95\xB0 a\xE2\x80\x8D""b", 0), "ação $_x 変数 a\xE2\x80\x8D""b");
	t = start("\\u0061b\\u{63}", 0);
	CHECK_INT(t->type, W_JSTokenIdentifier);
	CHECK_STR(t->name, "abc");
	CHECK(t->flags & W_JS_ESCAPED);
	CHECK_STR(tokens("\\u0030a", 0), "ERROR");	/* a digit cannot begin one */
	CHECK_STR(tokens("a\\u0030", 0), "a0");
	CHECK_STR(tokens("\\x61", 0), "ERROR");
	CHECK_STR(tokens("#priv in o", 0), "#priv in o");
	CHECK_STR(tokens("# x", 0), "ERROR");
}

/* 12.9.3: the forms, the separators, the values rounded to the nearest double */
static void testNumbers(void)
{
	const W_JSToken *t;

	CHECK_STR(tokens("0 1.5 .5 5. 1e3 1E-2 1_000_000 0x1F 0XfF 0b101 0o17", 0),
		  "0 1.5 0.5 5 1000 0.01 1000000 31 255 5 15");
	t = start("017", 0);
	CHECK(t->number == 15 && (t->flags & W_JS_LEGACY_OCTAL));
	t = start("08.5", 0);
	CHECK(t->number == 8.5 && (t->flags & W_JS_LEGACY_OCTAL));
	CHECK_STR(tokens("019 07.5", 0), "19 7 0.5");
	CHECK_STR(tokens("1n 0n 0x1Fn 1_0n", 0), "1n 0n 1Fn 10n");
	t = start("0x1Fn", 0);
	CHECK_INT(t->radix, 16);
	CHECK_STR(tokens("1.5n", 0), "ERROR");
	CHECK_STR(tokens("08n", 0), "ERROR");
	CHECK_STR(tokens("1e3n", 0), "ERROR");
	/* separators between digits only */
	CHECK_STR(tokens("1__0", 0), "ERROR");
	CHECK_STR(tokens("1_", 0), "ERROR");
	CHECK_STR(tokens("0_1", 0), "ERROR");
	CHECK_STR(tokens("1._5", 0), "ERROR");
	CHECK_STR(tokens("1_.5", 0), "ERROR");
	CHECK_STR(tokens("1e_1", 0), "ERROR");
	CHECK_STR(tokens("0x_1", 0), "ERROR");
	CHECK_STR(tokens("07_1", 0), "ERROR");
	/* no identifier or digit right after */
	CHECK_STR(tokens("3in x", 0), "ERROR");
	CHECK_STR(tokens("0b12", 0), "ERROR");
	CHECK_STR(tokens("1e", 0), "ERROR");
	CHECK_STR(tokens("0x", 0), "ERROR");
	/* RoundMVResult: the nearest double, ties to even */
	CHECK(start("0.1", 0)->number == 0.1);
	CHECK(start("9007199254740993", 0)->number == 9007199254740992.0);
	CHECK(start("9007199254740995", 0)->number == 9007199254740996.0);
	CHECK(start("0x20000000000001", 0)->number == 9007199254740992.0);
	CHECK(start("0x20000000000003", 0)->number == 9007199254740996.0);
	CHECK(start("0x20000000000001_0", 0)->number == 144115188075855872.0);
	CHECK(start("0x200000000000011", 0)->number == 144115188075855904.0);	/* past the half: up */
	CHECK(isinf(start("1e400", 0)->number));
	CHECK(start("5e-324", 0)->number == 4.9406564584124654e-324);
	CHECK(start("2.4703282292062328e-324", 0)->number == 4.9406564584124654e-324);
	CHECK(start("2.4703282292062327e-324", 0)->number == 0);
	CHECK(start("1.7976931348623157e308", 0)->number == 1.7976931348623157e308);
	CHECK(start("123456789012345678901234567890", 0)->number == 1.2345678901234568e29);
	CHECK(W_JSDecimalToDouble("00012.50e1", 10) == 125);
}

/* 12.9.4: escapes, legacy ones flagged, line continuations; no LF or CR, LS and PS kept */
static void testStrings(void)
{
	const W_JSToken *t;

	t = start("'a\\tb\\x41\\u0042\\u{43}\\'\\\"\\\\'", 0);
	CHECK_INT(t->type, W_JSTokenString);
	CHECK(unitsAre(&t->text, "a\tbABC'\"\\"));
	t = start("\"\\u{1F600}\\uD800\"", 0);
	CHECK_INT(t->text.length, 3);
	CHECK(t->text.units[0] == 0xD83D && t->text.units[1] == 0xDE00 && t->text.units[2] == 0xD800);
	t = start("'\\101\\0\\08\\477'", 0);
	CHECK(t->flags & W_JS_LEGACY_OCTAL);
	CHECK_INT(t->text.length, 6);
	CHECK(t->text.units[0] == 'A' && t->text.units[1] == 0 && t->text.units[2] == 0 && t->text.units[3] == '8');
	CHECK(t->text.units[4] == 047 && t->text.units[5] == '7');
	t = start("'\\8'", 0);
	CHECK(t->flags & W_JS_NON_OCTAL_ESCAPE);
	CHECK(!(start("'\\0'", 0)->flags & W_JS_LEGACY_OCTAL));
	t = start("'a\\\r\nb\\\nc'", 0);
	CHECK(unitsAre(&t->text, "abc"));
	t = start("'a\xE2\x80\xA8""b'", 0);
	CHECK(t->type == W_JSTokenString && t->text.length == 3 && t->text.units[1] == 0x2028);
	CHECK(!(start("'plain'", 0)->flags & W_JS_ESCAPED));
	CHECK_STR(tokens("'a\nb'", 0), "ERROR");
	CHECK_STR(tokens("'abc", 0), "ERROR");
	CHECK_STR(tokens("'\\x4'", 0), "ERROR");
	CHECK_STR(tokens("'\\u{110000}'", 0), "ERROR");
}

/* 12.9.6: head, middle and tail as the parser asks; cooked and raw values, CR LF as LF; escapes with no value */
static void testTemplates(void)
{
	const W_JSToken *t;

	t = start("`a${x}b${y}c`", 0);
	CHECK(t->type == W_JSTokenTemplate && t->part == W_JSTemplateHead && unitsAre(&t->text, "a"));
	t = next();
	CHECK_STR(t->name, "x");
	t = W_JSNextToken(&lexer, W_JSGoalTemplateTail);
	CHECK(t->type == W_JSTokenTemplate && t->part == W_JSTemplateMiddle && unitsAre(&t->text, "b"));
	CHECK_STR(next()->name, "y");
	t = W_JSNextToken(&lexer, W_JSGoalTemplateTail);
	CHECK(t->type == W_JSTokenTemplate && t->part == W_JSTemplateTail && unitsAre(&t->text, "c"));
	CHECK_INT(next()->type, W_JSTokenEnd);

	t = start("`x\r\ny\\n\\\r\nz`", 0);
	CHECK(t->part == W_JSTemplateWhole);
	CHECK(unitsAre(&t->text, "x\ny\nz"));
	CHECK(unitsAre(&t->raw, "x\ny\\n\\\nz"));
	t = start("`\\unicode and \\u{` `", 0);
	CHECK(t->type == W_JSTokenTemplate && (t->flags & W_JS_COOKED_INVALID));
	CHECK(unitsAre(&t->raw, "\\unicode and \\u{"));
	CHECK(start("`\\01`", 0)->flags & W_JS_COOKED_INVALID);
	CHECK(!(start("`\\0`", 0)->flags & W_JS_COOKED_INVALID));
	t = start("`\\x${1}`", 0);
	CHECK(t->part == W_JSTemplateHead && (t->flags & W_JS_COOKED_INVALID));
	CHECK_STR(tokens("`abc", 0), "ERROR");
}

/* 12.9.5: on the goal of a regular expression; its body with / in a class; the flags */
static void testRegExps(void)
{
	const W_JSToken *t = start("/a[/]\\/b/gi.x", 0);

	CHECK_INT(t->type, W_JSTokenRegExp);
	CHECK(unitsAre(&t->pattern, "a[/]\\/b"));
	CHECK_STR(t->regexpFlags, "gi");
	CHECK_INT(next()->punctuator, W_JSPunctDot);
	CHECK_STR(tokens("a / b /= c", 0), "a / b /= c");
	CHECK_STR(tokens("/a/gg", 0), "ERROR");
	CHECK_STR(tokens("/a/uv", 0), "ERROR");
	CHECK_STR(tokens("/a/x", 0), "ERROR");
	CHECK_STR(tokens("/a\n/", 0), "ERROR");
	CHECK_STR(tokens("/a/\\u0067", 0), "ERROR");
	/* the parser reads a token again on the other goal */
	t = start("x", 0);
	t = next();
	CHECK_INT(t->type, W_JSTokenEnd);
	start("/=/g", 0);
	W_JSRewind(&lexer, &lexer.token);
	t = W_JSNextToken(&lexer, W_JSGoalDiv);
	CHECK_INT(t->punctuator, W_JSPunctSlashAssign);
	W_JSRewind(&lexer, t);
	t = W_JSNextToken(&lexer, W_JSGoalRegExp);
	CHECK(t->type == W_JSTokenRegExp && unitsAre(&t->pattern, "="));
}

/* 12.2 to 12.5, B.1.1: space, line terminators for ASI, comments, hashbang, comments of HTML in scripts only */
static void testTrivia(void)
{
	const W_JSToken *t;

	CHECK_STR(tokens("a\xC2\xA0\xE3\x80\x80\xEF\xBB\xBF\tb", 0), "a b");
	t = start("a\nb", 0);
	CHECK(!t->newlineBefore && next()->newlineBefore);
	start("a /*\n*/ b", 0);
	CHECK(next()->newlineBefore);
	start("a /* */ b // c", 0);
	t = next();
	CHECK(!t->newlineBefore && next()->type == W_JSTokenEnd);
	start("a\xE2\x80\xA9""b", 0);
	CHECK(next()->newlineBefore);
	CHECK_STR(tokens("#!/usr/bin/env x\na", 0), "a");
	CHECK_STR(tokens(" #!x", 0), "ERROR");
	CHECK_STR(tokens("/* open", 0), "ERROR");
	CHECK_STR(tokens("a <!-- b\nc", 0), "a c");
	CHECK_STR(tokens("a <!-- b", 1), "a < ! -- b");
	CHECK_STR(tokens("a\n--> b\nc", 0), "a c");
	CHECK_STR(tokens("a /*\n*/ --> b\nc", 0), "a c");
	CHECK_STR(tokens("x-->y", 0), "x -- > y");
	CHECK_STR(tokens("a\n--> b", 1), "a -- > b");
	/* where each begins: lines, and columns in code points */
	start("ação\r\n  bé\n\tc", 0);
	t = next();
	CHECK(t->line == 2 && t->column == 3);
	t = next();
	CHECK(t->line == 3 && t->column == 2);
}

int main(void)
{
	RUN(testPunctuators);
	RUN(testIdentifiers);
	RUN(testNumbers);
	RUN(testStrings);
	RUN(testTemplates);
	RUN(testRegExps);
	RUN(testTrivia);
	W_JSFreeLexer(&lexer);
	return testsDone();
}
