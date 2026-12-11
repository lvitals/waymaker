/*
 * test_jsparser.c -- the syntactic grammar of ECMAScript (script/jsparser.c)
 * and its syntax tree (script/jsast.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "jsP.h"

#include <stdlib.h>
#include <string.h>

static char result[4096];

/* the statements of a source as the tree's text, one after another; ERROR and the message when it is not valid */
static const char *parse(const char *source, int module)
{
	W_JSArena arena;
	W_JSSyntaxError error;
	W_JSNode *program;

	W_JSInitArena(&arena);
	program = W_JSParse(&arena, source, strlen(source), module, &error);
	result[0] = 0;
	if (program == NULL) {
		snprintf(result, sizeof(result), "ERROR %s", error.message);
	} else {
		for (W_JSNode *s = program->a; s; s = s->next) {
			char *text = W_JSNodeText(s);

			if (result[0])
				strncat(result, " ", sizeof(result) - strlen(result) - 1);
			strncat(result, text, sizeof(result) - strlen(result) - 1);
			free(text);
		}
	}
	W_JSFreeArena(&arena);
	return result;
}

static int valid(const char *source, int module)
{
	const char *r = parse(source, module);

	if (strncmp(r, "ERROR", 5) == 0) {
		fprintf(stderr, "    not parsed: %s (%s)\n", source, r);
		return 0;
	}
	return 1;
}

static int invalid(const char *source, int module)
{
	if (strncmp(parse(source, module), "ERROR", 5) != 0) {
		fprintf(stderr, "    parsed: %s\n", source);
		return 0;
	}
	return 1;
}

/* 13.4 to 13.16: precedence, associativity, the operators that may not mix */
static void testExpressions(void)
{
	CHECK_STR(parse("a = b + c * d", 0),
		  "(ExpressionStatement (AssignmentExpression = a (BinaryExpression + b (BinaryExpression * c d))))");
	CHECK_STR(parse("a ** b ** c", 0),
		  "(ExpressionStatement (BinaryExpression ** a (BinaryExpression ** b c)))");
	CHECK_STR(parse("a ? b : c ? d : e", 0),
		  "(ExpressionStatement (ConditionalExpression a b (ConditionalExpression c d e)))");
	CHECK_STR(parse("a || b && c", 0),
		  "(ExpressionStatement (LogicalExpression || a (LogicalExpression && b c)))");
	CHECK_STR(parse("typeof a in b", 0),
		  "(ExpressionStatement (BinaryExpression in (UnaryExpression typeof a) b))");
	CHECK_STR(parse("a, b", 0), "(ExpressionStatement (SequenceExpression [a b]))");
	CHECK_STR(parse("(-a) ** b", 0),
		  "(ExpressionStatement (BinaryExpression ** (UnaryExpression - a) b))");
	CHECK(invalid("-a ** b", 0));
	CHECK(invalid("a ?? b || c", 0));
	CHECK(invalid("a && b ?? c", 0));
	CHECK(valid("(a ?? b) || c", 0));
	CHECK(invalid("a + = b", 0));
	CHECK(invalid("1 = a", 0));
	CHECK(invalid("a + b = c", 0));
	CHECK(invalid("a++ = b", 0));
	CHECK(invalid("++a++", 0));
	CHECK(invalid("(a, b) = c", 0));
}

/* 13.3: calls, members, new, optional chains, templates */
static void testLeftHandSide(void)
{
	CHECK_STR(parse("a?.b.c(d)?.[e]", 0),
		  "(ExpressionStatement (ChainExpression (MemberExpression computed optional (CallExpression "
		  "(MemberExpression (MemberExpression optional a b) c) [d]) e)))");
	CHECK_STR(parse("new a.b(c)", 0), "(ExpressionStatement (NewExpression (MemberExpression a b) [c]))");
	CHECK_STR(parse("new new a()()", 0), "(ExpressionStatement (NewExpression (NewExpression a []) []))");
	CHECK_STR(parse("new a", 0), "(ExpressionStatement (NewExpression a []))");
	CHECK_STR(parse("`a${b}c`", 0),
		  "(ExpressionStatement (TemplateLiteral [(TemplateElement \"a\" \"a\") (TemplateElement \"c\" \"c\")] [b]))");
	CHECK_STR(parse("tag`\\unicode`", 0),
		  "(ExpressionStatement (TaggedTemplate tag (TemplateLiteral [(TemplateElement invalid \"\" \"\\u005Cunicode\")] [])))");
	CHECK(invalid("`\\unicode`", 0));
	CHECK(invalid("a?.b = c", 0));
	CHECK(invalid("a?.b`t`", 0));
	CHECK(invalid("new a?.b()", 0));
	CHECK(valid("a.if.class.new", 0));
	CHECK(valid("import('x').then(f)", 0));
	CHECK(valid("import('x', { with: { type: 'json' } })", 0));
	CHECK(invalid("import.meta", 0));
	CHECK(valid("import.meta.url", 1));
	CHECK(invalid("new.target", 0));
	CHECK(valid("function f() { new.target }", 0));
	CHECK(invalid("super.x", 0));
	CHECK(invalid("function f() { super.x }", 0));
	CHECK(valid("({ m() { super.x } })", 0));
}

/* 12.8.5, 13.2.7: "/" as division or as a regular expression by where it is */
static void testRegExpGoal(void)
{
	CHECK_STR(parse("/re/g.test(s)", 0),
		  "(ExpressionStatement (CallExpression (MemberExpression (RegExpLiteral g \"re\") test) [s]))");
	CHECK_STR(parse("a / b / c", 0),
		  "(ExpressionStatement (BinaryExpression / (BinaryExpression / a b) c))");
	CHECK_STR(parse("a = /=/", 0), "(ExpressionStatement (AssignmentExpression = a (RegExpLiteral \"=\")))");
	CHECK_STR(parse("x\n/re/g", 0),
		  "(ExpressionStatement (BinaryExpression / (BinaryExpression / x re) g))");
	CHECK_STR(parse("if (a) /b/.c", 0),
		  "(IfStatement a (ExpressionStatement (MemberExpression (RegExpLiteral \"b\") c)))");
	CHECK(valid("`${a}/b/${c}`", 0));
	CHECK(valid("({}) / 1", 0));
}

/* 13.2.5, 13.15.5, 14.3.3: object and array literals, and the patterns they cover */
static void testPatterns(void)
{
	CHECK_STR(parse("let [x, {y = 1, ...z}] = o, w;", 0),
		  "(VariableDeclaration let [(VariableDeclarator (ArrayPattern [x (ObjectPattern [(Property shorthand y "
		  "(AssignmentPattern y 1)) (RestElement z)])]) o) (VariableDeclarator w)])");
	CHECK_STR(parse("({a = 1} = o)", 0),
		  "(ExpressionStatement (AssignmentExpression = (ObjectPattern [(Property shorthand a (AssignmentPattern a 1))]) o))");
	CHECK_STR(parse("[a.b, ...c[0]] = d", 0),
		  "(ExpressionStatement (AssignmentExpression = (ArrayPattern [(MemberExpression a b) (RestElement "
		  "(MemberExpression computed c 0))]) d))");
	CHECK_STR(parse("[, a, , ] = b", 0),
		  "(ExpressionStatement (AssignmentExpression = (ArrayPattern [_ a _]) b))");
	CHECK(invalid("({a = 1})", 0));
	CHECK(invalid("[{a = 1}]", 0));
	CHECK(valid("[{a = 1}] = b", 0));
	CHECK(valid("({ b: {a = 1} } = c)", 0));
	CHECK(invalid("f({a = 1})", 0));
	CHECK(invalid("({a = 1}).b = c", 0));
	CHECK(invalid("[...a, b] = c", 0));
	CHECK(invalid("[...a,] = c", 0));
	CHECK(invalid("({...a,} = c)", 0));
	CHECK(invalid("({...{a}} = c)", 0));
	CHECK(invalid("([a]) = b", 0));
	CHECK(valid("[(a)] = b", 0));
	CHECK(valid("[(a.b)] = c", 0));
	CHECK(invalid("let [(a)] = b", 0));
	CHECK(invalid("({ m() {} } = a)", 0));
	CHECK(invalid("({ __proto__: a, __proto__: b })", 0));
	CHECK(valid("({ __proto__: a, __proto__: b } = c)", 0));
	CHECK(valid("({ __proto__: a, ['__proto__']: b, __proto__ })", 0));
	CHECK(invalid("let {a}", 0));
	CHECK(invalid("const a", 0));
	CHECK(invalid("let let = 1", 0));
}

/* 15.1 to 15.9: functions, arrows, generators, async */
static void testFunctions(void)
{
	CHECK_STR(parse("(a, b) => a + b", 0),
		  "(ExpressionStatement (ArrowFunction [a b] (BinaryExpression + a b)))");
	CHECK_STR(parse("async (x) => await x", 0), "(ExpressionStatement (ArrowFunction async [x] (AwaitExpression x)))");
	CHECK_STR(parse("x => y => z", 0), "(ExpressionStatement (ArrowFunction [x] (ArrowFunction [y] z)))");
	CHECK_STR(parse("({a}, [b] = c, ...d) => {}", 0),
		  "(ExpressionStatement (ArrowFunction [(ObjectPattern [(Property shorthand a a)]) (AssignmentPattern "
		  "(ArrayPattern [b]) c) (RestElement d)] []))");
	CHECK_STR(parse("function* g() { yield* h(); yield }", 0),
		  "(FunctionDeclaration generator g [] [(ExpressionStatement (YieldExpression delegate (CallExpression h []))) "
		  "(ExpressionStatement (YieldExpression))])");
	CHECK_STR(parse("async(a, b)", 0), "(ExpressionStatement (CallExpression async [a b]))");
	CHECK_STR(parse("async\nfunction f() {}", 0), "(ExpressionStatement async) (FunctionDeclaration f [] [])");
	CHECK(valid("async function f() { for await (x of y); }", 0));
	CHECK(valid("var yield, await, async; async = 1", 0));
	CHECK(invalid("function* g() { function yield() {} }", 0));
	CHECK(invalid("function* g() { var yield; }", 0));
	CHECK(invalid("async function f() { var await; }", 0));
	CHECK(invalid("function* g(a = yield) {}", 0));
	CHECK(invalid("async function f(a = await 1) {}", 0));
	CHECK(invalid("function* g() { (a = yield) => 1 }", 0));
	CHECK(invalid("async function f() { (a = await 1) => 1 }", 0));
	CHECK(invalid("async (await) => 1", 0));
	CHECK(invalid("async (...a = 1) => 1", 0));
	CHECK(invalid("(...a = 1) => 1", 0));
	CHECK(invalid("(a, b)\n=> 1", 0));
	CHECK(invalid("()", 0));
	CHECK(invalid("(a,)", 0));
	CHECK(valid("(a,) => 1", 0));
	CHECK(invalid("(...a) + 1", 0));
	CHECK(invalid("(a, a) => 1", 0));
	CHECK(valid("function f(a, a) {}", 0));
	CHECK(invalid("function f(a, a) { 'use strict' }", 0));
	CHECK(invalid("function f(a = 1) { 'use strict' }", 0));
	CHECK(invalid("function eval() { 'use strict' }", 0));
	CHECK(invalid("({ get a(b) {} })", 0));
	CHECK(invalid("({ set a() {} })", 0));
	CHECK(invalid("({ set a(...b) {} })", 0));
	CHECK(valid("({ async *a() { yield await b }, get: 1, set() {}, async: 2 })", 0));
	CHECK(invalid("return", 0));
	CHECK(valid("function f() { return\n1 }", 0));
}

/* 15.7: classes, their elements and private names */
static void testClasses(void)
{
	CHECK_STR(parse("class A extends B { #x = 1; static #y() {} constructor() { super(); this.#x } "
			"get z() { return 1 } static { this } }", 0),
		  "(ClassDeclaration A B [(PropertyDefinition #x 1) (MethodDefinition static #y (FunctionExpression strict method - [] [])) "
		  "(MethodDefinition constructor constructor (FunctionExpression strict method - [] [(ExpressionStatement "
		  "(CallExpression super [])) (ExpressionStatement (MemberExpression this #x))])) (MethodDefinition get z "
		  "(FunctionExpression strict method - [] [(ReturnStatement 1)])) (StaticBlock [(ExpressionStatement this)])])");
	CHECK(valid("class A { static; get; set; async; static static() {} 'constructor'() {} }", 0));
	CHECK(valid("class A { #a; m() { return #a in this } }", 0));
	CHECK(valid("class A { get #a() {} set #a(v) {} }", 0));
	CHECK(invalid("class A { #a; #a }", 0));
	CHECK(invalid("class A { get #a() {} static set #a(v) {} }", 0));
	CHECK(invalid("class A { m() { this.#b } }", 0));
	CHECK(valid("class A { #b; m() { class B { n(o) { o.#b } } } }", 0));
	CHECK(invalid("this.#a", 0));
	CHECK(invalid("class A { constructor() {} constructor() {} }", 0));
	CHECK(invalid("class A { get constructor() {} }", 0));
	CHECK(invalid("class A { constructor = 1 }", 0));
	CHECK(invalid("class A { static prototype() {} }", 0));
	CHECK(invalid("class A { #constructor }", 0));
	CHECK(invalid("class A { constructor() { super() } }", 0));
	CHECK(invalid("class A extends B { m() { super() } }", 0));
	CHECK(invalid("class A { x = arguments }", 0));
	CHECK(invalid("class A { static { await } }", 0));
	CHECK(valid("class A { static { async () => await a; () => { var await } } }", 0));
	CHECK(invalid("class A { m() { with (a) {} } }", 0));
	CHECK(invalid("class A { #a; m() { delete this.#a } }", 0));
	CHECK(invalid("class let {}", 0));
	CHECK(valid("(class {})", 0));
}

/* 14: statements, labels, the jumps */
static void testStatements(void)
{
	CHECK_STR(parse("if (a) b; else c", 0), "(IfStatement a (ExpressionStatement b) (ExpressionStatement c))");
	CHECK_STR(parse("for (const [k, v] of m) {}", 0),
		  "(ForOfStatement (VariableDeclaration const [(VariableDeclarator (ArrayPattern [k v]))]) m (BlockStatement []))");
	CHECK_STR(parse("for (x in o);", 0), "(ForInStatement x o (EmptyStatement))");
	CHECK_STR(parse("label: for (;;) continue label", 0),
		  "(LabeledStatement label (ForStatement - - - (ContinueStatement label)))");
	CHECK_STR(parse("try {} catch {} finally {}", 0),
		  "(TryStatement (BlockStatement []) (CatchClause - (BlockStatement [])) (BlockStatement []))");
	CHECK_STR(parse("switch (a) { case 1: b; default: }", 0),
		  "(SwitchStatement a [(SwitchCase 1 [(ExpressionStatement b)]) (SwitchCase - [])])");
	CHECK(valid("for (let in o);", 0));
	CHECK(valid("for (var a = 1 in o);", 0));
	CHECK(invalid("'use strict'; for (var a = 1 in o);", 0));
	CHECK(invalid("for (let a = 1 of o);", 0));
	CHECK(invalid("for (let of o);", 0));
	CHECK(invalid("for (async of o);", 0));
	CHECK(valid("for (async of => 1;;) break", 0));
	CHECK(invalid("for (a, b of c);", 0));
	CHECK(invalid("for (let a, b of c);", 0));
	CHECK(valid("for ([a, b] of c);", 0));
	CHECK(invalid("for (const a;;);", 0));
	CHECK(invalid("continue", 0));
	CHECK(invalid("break", 0));
	CHECK(valid("a: { break a }", 0));
	CHECK(invalid("a: { continue a }", 0));
	CHECK(invalid("a: a: ;", 0));
	CHECK(valid("a: b: while (1) continue a", 0));
	CHECK(invalid("a: while (1) { function f() { break a } }", 0));
	CHECK(invalid("switch (a) { default: default: }", 0));
	CHECK(invalid("try {}", 0));
	CHECK(invalid("try {} catch ([a, a]) {}", 0));
	CHECK(invalid("if (a) let [b] = c", 0));
	CHECK(invalid("if (a) const b = 1", 0));
	CHECK(invalid("while (a) function f() {}", 0));
	CHECK(valid("if (a) function f() {}", 0));
	CHECK(invalid("'use strict'; if (a) function f() {}", 0));
	CHECK(valid("a: function f() {}", 0));
	CHECK(invalid("let [a] = b; let\n[c] = d; class", 0));
	CHECK(invalid("throw\na", 0));
	CHECK(valid("do ; while (a) b", 0));
}

/* 12.10: semicolons inserted, and the restricted productions */
static void testSemicolons(void)
{
	CHECK_STR(parse("x\n++y", 0), "(ExpressionStatement x) (ExpressionStatement (UpdateExpression ++ prefix y))");
	CHECK_STR(parse("a\n(b)", 0), "(ExpressionStatement (CallExpression a [b]))");
	CHECK_STR(parse("let\nx = 1", 0), "(VariableDeclaration let [(VariableDeclarator x 1)])");
	CHECK_STR(parse("{ 1 2 } 3", 0) + 0, "ERROR unexpected token");
	CHECK(valid("{ 1\n2 } 3", 0));
	CHECK(invalid("for (a\nb;;);", 0));
	CHECK(valid("function f() { return\n}", 0));
	CHECK(valid("var a = b\n`t`", 0));
}

/* 11.2.2, B.1: strict mode, its words and literals */
static void testStrict(void)
{
	CHECK(invalid("'use strict'; with (a) b", 0));
	CHECK(valid("'use\\x20strict'; with (a) b", 0));
	CHECK(valid("('use strict'); with (a) b", 0));
	CHECK(invalid("'use strict'; 017", 0));
	CHECK(invalid("'use strict'; '\\07'", 0));
	CHECK(invalid("'\\07'; 'use strict'", 0));
	CHECK(invalid("function f() { '\\8'; 'use strict' }", 0));
	CHECK(valid("017; '\\07'; '\\8'", 0));
	CHECK(invalid("'use strict'; var let", 0));
	CHECK(invalid("'use strict'; eval = 1", 0));
	CHECK(invalid("'use strict'; arguments++", 0));
	CHECK(invalid("'use strict'; delete a", 0));
	CHECK(valid("delete a", 0));
	CHECK(invalid("'use strict'; var yield", 0));
	CHECK(invalid("'use strict'; function f(public) {}", 0));
	CHECK(invalid("function f(public) { 'use strict' }", 0));
	CHECK(valid("var public, interface, package", 0));
	CHECK(invalid("var \\u{63}lass", 0));
	CHECK(invalid("\\u0069f (a) b", 0));
	CHECK(invalid("var a = \\u0074his", 0));
	CHECK(valid("var \\u{61}sync = 1, l\\u0065t = 2", 0));
	CHECK(invalid("({ \\u0061sync m() {} })", 0));
}

/* 16.2: modules, import and export */
static void testModules(void)
{
	CHECK_STR(parse("import a, { b as c, 'd' as e } from 'm' with { type: 'json' }", 1),
		  "(ImportDeclaration [(ImportDefaultSpecifier - a) (ImportSpecifier b c) (ImportSpecifier \"d\" e)] \"m\" "
		  "[(ImportAttribute type \"json\")])");
	CHECK_STR(parse("export * as ns from 'm'", 1), "(ExportAllDeclaration ns \"m\" [])");
	CHECK(valid("import * as ns from 'm'; import 'n'; export { a as default, b }; var a, b", 1));
	CHECK(valid("export default function () {} export const x = 1", 1));
	CHECK(valid("export default class {}", 1));
	CHECK(valid("export default async function () {}", 1));
	CHECK(valid("export default (1, 2)", 1));
	CHECK(valid("export { a as 'b c' } from 'm'", 1));
	CHECK(invalid("export var a; export { b as a }; var b", 1));
	CHECK(invalid("export default 1; export { a as default }; var a", 1));
	CHECK(invalid("export { a as \"\\u0062\" }; export function b() {} var a", 1));
	CHECK(invalid("export * as a from \"m\"; export let [{ a }] = c", 1));
	CHECK(valid("export * from \"m\"; export * from \"n\"; export { a as b, a as c }; var a", 1));
	CHECK(invalid("export { 'a' }", 1));
	CHECK(invalid("export { if }", 1));
	CHECK(invalid("import { if } from 'm'", 1));
	CHECK(invalid("import { 'a' } from 'm'", 1));
	CHECK(invalid("export { '\\uD800' as a } from 'm'", 1));
	CHECK(invalid("import a from 'm'", 0));
	CHECK(invalid("export var a", 0));
	CHECK(invalid("{ import a from 'm' }", 1));
	CHECK(invalid("function f() { export var a }", 1));
	CHECK(valid("await a; for await (x of y);", 1));
	CHECK(invalid("function f() { await a }", 1));
	CHECK(invalid("var await", 1));
	CHECK(valid("var await", 0));
	CHECK(invalid("with (a) b", 1));
	CHECK(invalid("<!-- comment", 1));
	CHECK(valid("<!-- comment\n-->also", 0));
}

/* a source nested past what the parser goes into stops with an error, not the stack */
static void testDepth(void)
{
	static char deep[20001];

	memset(deep, '(', 10000);
	memset(deep + 10000, ')', 10000);
	CHECK(invalid(deep, 0));
	memset(deep, '[', 20000);
	CHECK(invalid(deep, 0));
}

int main(void)
{
	RUN(testExpressions);
	RUN(testLeftHandSide);
	RUN(testRegExpGoal);
	RUN(testPatterns);
	RUN(testFunctions);
	RUN(testClasses);
	RUN(testStatements);
	RUN(testSemicolons);
	RUN(testStrict);
	RUN(testModules);
	RUN(testDepth);
	return testsDone();
}
