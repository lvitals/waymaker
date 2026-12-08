/*
 * test_csscascade.c -- the cascade (csscascade.c), media queries and
 * @supports (cssmedia.c), shorthands set as longhands (cssgrammar.c) and
 * values written back (csssyntax.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "csscascadeP.h"
#include "htmlP.h"

#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* A document and the styles of its elements                          */
/* ------------------------------------------------------------------ */

typedef struct {
	W_DomNode *document;
	W_CSSCascade *cascade;
	const W_DomNode *elements[256];
	W_CSSStyle *styles[256];
	int count;
} Page;

static void styleTree(Page *page, const W_DomNode *node, const W_CSSStyle *parent)
{
	for (const W_DomNode *n = node->first; n; n = n->next) {
		W_CSSStyle *style;

		if (n->type != W_DomElement || page->count == 256)
			continue;
		style = W_CSSComputeStyle(page->cascade, n, parent, W_CSSNoPseudoElement);
		page->elements[page->count] = n;
		page->styles[page->count++] = style;
		styleTree(page, n, style);
	}
}

static const char *userAgentSheet;
static const char *userSheet;

/* @import's sheets: "a.css" and "b.css" */
static char *load(void *data, const char *url, const char *base)
{
	(void)data;
	(void)base;
	if (strcmp(url, "a.css") == 0)
		return wstrdup("@import 'b.css'; p { color: olive }");
	if (strcmp(url, "b.css") == 0)
		return wstrdup("p { background-color: navy }");
	if (strcmp(url, "loop.css") == 0)
		return wstrdup("@import 'loop.css'; p { color: teal }");
	return NULL;
}

static const char *environment(void *data, const char *name)
{
	(void)data;
	return strcmp(name, "safe-area-inset-top") == 0 ? "12px" : NULL;
}

static const char *feature(void *data, const char *name)
{
	(void)data;
	if (strcmp(name, "prefers-color-scheme") == 0)
		return "dark";
	if (strcmp(name, "hover") == 0)
		return "hover";
	return NULL;
}

static W_CSSMediaEnvironment screen(void)
{
	W_CSSMediaEnvironment e;

	memset(&e, 0, sizeof(e));
	e.type = "screen";
	e.width = 1024;
	e.height = 768;
	e.color = 8;
	e.feature = feature;
	return e;
}

static Page *open(const char *html)
{
	Page *page = wmalloc(sizeof(Page));
	W_CSSCascadeOptions options;

	memset(&options, 0, sizeof(options));
	options.media = screen();
	options.load = load;
	options.environment = environment;
	page->document = W_ParseHTML(html, strlen(html), 1);
	page->cascade = W_NewCSSCascade(&options);
	if (userAgentSheet)
		W_CSSCascadeAddText(page->cascade, W_CSSOriginUserAgent, userAgentSheet, NULL);
	if (userSheet)
		W_CSSCascadeAddText(page->cascade, W_CSSOriginUser, userSheet, NULL);
	W_CSSCascadeAddDocument(page->cascade, page->document, NULL);
	styleTree(page, page->document, NULL);
	return page;
}

static void closePage(Page *page)
{
	/* children before parents: a style refers to its parent's */
	for (int i = page->count - 1; i >= 0; i--)
		W_FreeCSSStyle(page->styles[i]);
	W_FreeCSSCascade(page->cascade);
	W_FreeDomNode(page->document);
	wfree(page);
}

static const W_DomNode *elementOf(Page *page, const char *id)
{
	for (int i = 0; i < page->count; i++) {
		const char *value = W_DomAttributeValue(page->elements[i], "id");

		if (value && strcmp(value, id) == 0)
			return page->elements[i];
	}
	return NULL;
}

static const W_CSSStyle *styleOf(Page *page, const char *id)
{
	for (int i = 0; i < page->count; i++) {
		const char *value = W_DomAttributeValue(page->elements[i], "id");

		if (value && strcmp(value, id) == 0)
			return page->styles[i];
	}
	return NULL;
}

/* the value of property at the element of id, written back */
static char *valueAt(Page *page, const char *id, const char *property)
{
	const W_CSSStyle *style = styleOf(page, id);
	char *text;

	if (style == NULL)
		return wstrdup("(no element)");
	text = W_CSSStyleValueText(style, property);
	return text ? text : wstrdup("(no value)");
}

#define CHECK_VALUE(page, id, property, expected) \
	do { \
		char *value_ = valueAt(page, id, property); \
		CHECK_STR(value_, expected); \
		wfree(value_); \
	} while (0)

/* one element styled by css: <p id=t class=a> in <div id=d> */
static Page *styled(const char *css)
{
	size_t n = strlen(css) + 256;
	char *html = wmalloc(n);
	Page *page;

	snprintf(html, n, "<!DOCTYPE html><style>%s</style><div id=d class=c><p id=t class=a>x</p></div>",
		 css);
	page = open(html);
	wfree(html);
	return page;
}

static void checkOne(const char *css, const char *property, const char *expected)
{
	Page *page = styled(css);
	char *value = valueAt(page, "t", property);

	if (strcmp(value, expected) != 0)
		printf("  \"%s\" -> %s: \"%s\", expected \"%s\"\n", css, property, value, expected);
	CHECK_STR(value, expected);
	wfree(value);
	closePage(page);
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void testValuesText(void)
{
	static const struct {
		const char *in, *out;
	} cases[] = {
		{ "1px  solid   red", "1px solid red" },
		{ "'a\"b'", "\"a\\\"b\"" },
		{ "url( a.png )", "url(\"a.png\")" },
		{ "calc(1px + 2%)", "calc(1px + 2%)" },
		{ "#fff", "#fff" },
		{ "\\31 0", "\\31 0" },
		{ "-\\-a", "--a" },
		{ "a/**/b", "a/**/b" },
		{ "1e3", "1e3" },
		{ "1\\65 3", "1\\65 3" },
		{ "u+26-2f", "u/**/+26/**/-2f" },
		{ "[a b]{c}", "[a b]{c}" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		W_CSSSource *source = W_NewCSSSource(cases[i].in, strlen(cases[i].in));
		W_CSSValueList values = { 0 }, again = { 0 };
		char *text, *twice;
		W_CSSSource *back;

		W_ParseCSSComponentValues(source, &values);
		text = W_CSSValuesText(&values);
		if (strcmp(text, cases[i].out) != 0)
			printf("  %s -> %s, expected %s\n", cases[i].in, text, cases[i].out);
		CHECK_STR(text, cases[i].out);
		/* what is written reads back as the same */
		back = W_NewCSSSource(text, strlen(text));
		W_ParseCSSComponentValues(back, &again);
		twice = W_CSSValuesText(&again);
		CHECK_STR(twice, text);
		wfree(twice);
		wfree(text);
		W_FreeCSSValues(&again);
		W_FreeCSSValues(&values);
		W_FreeCSSSource(back);
		W_FreeCSSSource(source);
	}
}

static void testShorthands(void)
{
	checkOne("p { margin: 1px 2px 3px }", "margin-left", "2px");
	checkOne("p { margin: 1px 2px 3px }", "margin", "margin-top: 1px; margin-right: 2px; margin-bottom: 3px; "
						    "margin-left: 2px");
	checkOne("p { margin: 1px; margin-top: 5px }", "margin-top", "5px");
	checkOne("p { margin-top: 5px; margin: 1px }", "margin-top", "1px");
	checkOne("p { border: 2px dashed green }", "border-left-style", "dashed");
	checkOne("p { border: 2px dashed }", "border-left-color", "currentcolor");
	checkOne("p { font: italic bold 12px/30px Georgia, serif }", "font-family", "Georgia, serif");
	checkOne("p { font: italic bold 12px/30px Georgia, serif }", "line-height", "30px");
	checkOne("p { background: url(a.png) no-repeat, red url(b.png) }", "background-repeat", "no-repeat, repeat");
	checkOne("p { background: url(a.png) no-repeat, red url(b.png) }", "background-color", "red");
	checkOne("p { transition: opacity 1s, color 2s ease-in 1s }", "transition-delay", "0s, 1s");
	checkOne("p { inset: 1px 2px }", "left", "2px");
	checkOne("p { margin: 1px 2px 3px 4px 5px }", "margin-left", "0");	/* invalid: dropped */
	checkOne("p { all: inherit }", "margin-left", "0");			/* the parent's */
	checkOne("div { color: red } p { color: blue; all: inherit }", "color", "red");
	checkOne("p { -webkit-transform: none; transform: scale(2) }", "transform", "scale(2)");
	checkOne("p { transform: scale(2); -webkit-transform: none }", "transform", "none");
}

static void testOrder(void)
{
	checkOne("p { color: red } .a { color: blue }", "color", "blue");
	checkOne(".a { color: blue } p { color: red }", "color", "blue");
	checkOne("#t { color: green } .a.a.a { color: blue }", "color", "green");
	checkOne("p { color: red } p { color: blue }", "color", "blue");
	checkOne("p { color: red !important } p { color: blue }", "color", "red");
	checkOne("p { color: red; color: blue }", "color", "blue");
	checkOne("p { color: red; color: bogus }", "color", "red");
	checkOne(":is(#t, p) { color: red } #t { color: blue }", "color", "blue");
	checkOne(":where(#t) { color: red } p { color: blue }", "color", "blue");
	checkOne("p, #t { color: red } .a.a { color: blue }", "color", "red");	/* the most specific that matches */
	checkOne("div p { color: red } div > p { color: blue }", "color", "blue");

	{
		Page *page = open("<style>#t { color: red !important } #t { width: 5px }</style>"
				  "<p id=t style='color: blue; width: 1px !important; height: 2px'>x</p>");

		CHECK_VALUE(page, "t", "color", "red");	/* !important over the style attribute */
		CHECK_VALUE(page, "t", "width", "1px");
		CHECK_VALUE(page, "t", "height", "2px");
		closePage(page);
	}
	{
		Page *page = open("<style>#t#t#t { color: red }</style><p id=t style='color: blue'>x</p>");

		CHECK_VALUE(page, "t", "color", "blue");	/* the style attribute over any selector */
		closePage(page);
	}
}

static void testOrigins(void)
{
	Page *page;

	userAgentSheet = "p { color: gray; display: block; width: 1px !important } p { margin-top: 1em }";
	userSheet = "p { color: purple; height: 3px !important } p { margin-top: 2em }";
	page = styled("p { color: black; width: 2px !important; height: 4px !important } p { margin-top: revert }");
	CHECK_VALUE(page, "t", "color", "black");
	CHECK_VALUE(page, "t", "display", "block");
	CHECK_VALUE(page, "t", "width", "1px");		/* the user agent's !important wins all */
	CHECK_VALUE(page, "t", "height", "3px");	/* then the user's */
	CHECK_VALUE(page, "t", "margin-top", "2em");	/* revert: back to the user's */
	closePage(page);
	page = styled("p { color: revert }");
	CHECK_VALUE(page, "t", "color", "purple");
	closePage(page);
	userSheet = NULL;
	page = styled("p { color: revert; margin-top: revert }");
	CHECK_VALUE(page, "t", "color", "gray");
	CHECK_VALUE(page, "t", "margin-top", "1em");
	closePage(page);
	userAgentSheet = NULL;
	page = styled("p { color: revert }");	/* nothing to revert to: unset, inherited */
	CHECK_VALUE(page, "t", "color", "CanvasText");
	closePage(page);
}

static void testDefaulting(void)
{
	checkOne("div { color: red }", "color", "red");			/* inherited */
	checkOne("div { margin-top: 3px }", "margin-top", "0");		/* not inherited: its initial value */
	checkOne("div { margin-top: 3px } p { margin-top: inherit }", "margin-top", "3px");
	checkOne("div { color: red } p { color: initial }", "color", "CanvasText");
	checkOne("div { color: red } p { color: blue; color: unset }", "color", "red");
	checkOne("div { margin-top: 3px } p { margin-top: unset }", "margin-top", "0");
	checkOne("p { color: inherit }", "color", "CanvasText");	/* the root's parent: initial */
}

static void testLayers(void)
{
	checkOne("@layer a, b; @layer b { p { color: blue } } @layer a { p { color: red } }", "color", "blue");
	checkOne("@layer b { p { color: blue } } @layer a { p { color: red } }", "color", "red");
	checkOne("p { color: green } @layer a { #t { color: red } }", "color", "green");	/* unlayered last */
	checkOne("p { color: green !important } @layer a { p { color: red !important } }", "color", "red");
	checkOne("@layer a, b; @layer a { p { color: red !important } } @layer b { p { color: blue !important } }",
		 "color", "red");
	checkOne("@layer a { @layer x { p { color: red } } p { color: blue } }", "color", "blue");
	checkOne("@layer a.x { p { color: red } } @layer a { p { color: blue } }", "color", "blue");
	checkOne("@layer { p { color: red } } @layer { p { color: blue } }", "color", "blue");
	checkOne("@layer a { p { color: red } } @layer b { p { color: blue } } @layer b { p { color: revert-layer } }",
		 "color", "red");
	checkOne("@layer a { p { color: red } } p { color: blue } p { color: revert-layer }", "color", "red");
	checkOne("@import 'a.css' layer(x); @layer y { p { color: red } }", "color", "red");
	checkOne("@layer x, y; @import 'a.css' layer(y); @layer x { p { color: red } }", "color", "olive");
}

static void testAtRules(void)
{
	checkOne("@import 'a.css'; p { background-color: red }", "background-color", "red");
	checkOne("@import 'a.css';", "background-color", "navy");
	checkOne("@import 'a.css';", "color", "olive");
	checkOne("p { color: red } @import 'a.css';", "color", "red");	/* @import after a rule: dropped */
	checkOne("@import 'loop.css';", "color", "teal");
	checkOne("@import 'a.css' print;", "color", "CanvasText");
	checkOne("@import 'a.css' supports(display: grid) screen;", "color", "olive");
	checkOne("@import 'a.css' supports(display: bogus);", "color", "CanvasText");
	checkOne("@media print { p { color: red } } @media screen and (min-width: 800px) { p { color: blue } }", "color",
		 "blue");
	checkOne("@media (max-width: 800px) { p { color: red } }", "color", "CanvasText");
	checkOne("@media (prefers-color-scheme: dark) { p { color: white } }", "color", "white");
	checkOne("@supports (display: grid) and (not (display: bogus)) { p { color: blue } }", "color", "blue");
	checkOne("@supports (display: bogus) or (color: nonsense) { p { color: blue } }", "color", "CanvasText");
	checkOne("@supports selector(p:has(a)) { p { color: blue } }", "color", "blue");
	checkOne("@supports selector(p:bogus) { p { color: blue } }", "color", "CanvasText");
	checkOne("@namespace svg url(http://www.w3.org/2000/svg); svg|p { color: red } |p { color: red } *|p { color: blue }",
		 "color", "blue");
	checkOne("@namespace url(http://www.w3.org/1999/xhtml); p { color: blue }", "color", "blue");
	checkOne("@namespace url(http://www.w3.org/2000/svg); p { color: blue }", "color", "CanvasText");
}

static void testNesting(void)
{
	checkOne("div { color: red; & p { color: blue } }", "color", "blue");
	checkOne("div { p { color: blue } }", "color", "blue");
	checkOne("div { > p { color: blue } }", "color", "blue");
	checkOne(".c { .a & { color: blue } }", "color", "CanvasText");
	checkOne("p { .c & { color: blue } }", "color", "blue");
	checkOne("p { @media screen { color: blue } }", "color", "blue");
	checkOne("p { color: red; @media print { color: blue } }", "color", "red");
	checkOne("p { & { color: red } color: blue }", "color", "blue");	/* after the nested rule: later */
	checkOne("#t { div & { color: blue } } p { color: red }", "color", "blue");
}

static void testCustomProperties(void)
{
	checkOne("div { --c: red } p { color: var(--c) }", "color", "red");
	checkOne("p { --c: red; color: var(--c) }", "color", "red");
	checkOne("p { color: var(--nope, green) }", "color", "green");
	checkOne("p { color: var(--nope) }", "color", "CanvasText");	/* invalid at computed-value time: unset */
	checkOne("div { color: red } p { --c: 1px; color: var(--c) }", "color", "red");
	checkOne("p { --a: var(--b); --b: var(--a); color: var(--a, green) }", "color", "green");
	checkOne("p { --a: var(--b, red); --b: var(--a, red); color: var(--b, green) }", "color", "green");
	checkOne("p { --a: 1px; --b: var(--a) var(--a); margin: var(--b) }", "margin-left", "1px");
	checkOne("p { --m: 1px 2px; margin: var(--m) }", "margin-left", "2px");
	checkOne("p { --m: 1px 2px; margin: var(--m); margin-left: 7px }", "margin-left", "7px");
	checkOne("p { --m: bogus; margin: var(--m) }", "margin-left", "0");
	checkOne("p { --x: {a:b}; --y: [ ] }", "--x", "{a:b}");
	checkOne("p { --x: 1px; --x: initial }", "--x", "(no value)");
	checkOne("p { padding-top: env(safe-area-inset-top, 1px) }", "padding-top", "12px");
	checkOne("p { padding-top: env(nope, 1px) }", "padding-top", "1px");
	checkOne("p { --e: env(safe-area-inset-top); margin-top: var(--e) }", "margin-top", "12px");
	checkOne("@property --n { syntax: '<length>'; inherits: false; initial-value: 4px } div { --n: 9px } "
		 "p { margin-top: var(--n) }", "margin-top", "4px");
	checkOne("@property --n { syntax: '<length>'; inherits: true; initial-value: 4px } div { --n: 9px } "
		 "p { margin-top: var(--n) }", "margin-top", "9px");
	checkOne("@property --n { syntax: '<length>'; inherits: false; initial-value: 4px } p { --n: red; "
		 "margin-top: var(--n) }", "margin-top", "4px");
	checkOne("@property --n { syntax: '<length>'; inherits: false } p { margin-top: var(--n, 2px) }",
		 "margin-top", "2px");	/* no initial-value: not registered */
	{
		Page *page = open("<style>p { content: attr(data-x); width: attr(data-w px, 3px); "
				  "height: attr(data-h type(<length>), 5px) }</style>"
				  "<p id=t data-x='he said \"hi\"' data-w=12 data-h=bogus>x</p>");

		CHECK_VALUE(page, "t", "content", "\"he said \\\"hi\\\"\"");
		CHECK_VALUE(page, "t", "width", "12px");
		CHECK_VALUE(page, "t", "height", "5px");
		closePage(page);
	}
	{
		/* exponential growth (a "billion laughs"): refused, quickly */
		char css[2048];
		size_t n = (size_t)snprintf(css, sizeof(css), "p { --v0: x;");

		for (int i = 1; i < 40; i++)
			n += (size_t)snprintf(css + n, sizeof(css) - n, " --v%d: var(--v%d) var(--v%d);", i, i - 1,
					      i - 1);
		snprintf(css + n, sizeof(css) - n, " content: var(--v39) }");
		checkOne(css, "content", "normal");
	}
}

static void testPseudoElements(void)
{
	Page *page = styled("p::before { content: 'a'; color: red } p { color: blue } p::after { content: 'b' }");
	const W_CSSStyle *p = styleOf(page, "t");
	W_CSSStyle *before = W_CSSComputeStyle(page->cascade, elementOf(page, "t"), p, W_CSSPseudoBefore);
	W_CSSStyle *after = W_CSSComputeStyle(page->cascade, elementOf(page, "t"), p, W_CSSPseudoAfter);
	char *value;

	value = W_CSSStyleValueText(before, "content");
	CHECK_STR(value, "\"a\"");
	wfree(value);
	value = W_CSSStyleValueText(before, "color");
	CHECK_STR(value, "red");
	wfree(value);
	value = W_CSSStyleValueText(after, "color");
	CHECK_STR(value, "blue");	/* inherited from its element */
	wfree(value);
	value = W_CSSStyleValueText(p, "content");
	CHECK_STR(value, "normal");
	wfree(value);
	W_FreeCSSStyle(before);
	W_FreeCSSStyle(after);
	closePage(page);
}

static void testMediaQueries(void)
{
	static const struct {
		const char *query;
		int matches;
	} cases[] = {
		{ "", 1 },
		{ "all", 1 },
		{ "screen", 1 },
		{ "print", 0 },
		{ "not print", 1 },
		{ "only screen", 1 },
		{ "tv", 0 },
		{ "print, screen", 1 },
		{ "screen and (min-width: 1024px)", 1 },
		{ "screen and (min-width: 1025px)", 0 },
		{ "(width: 1024px)", 1 },
		{ "(max-width: 64em)", 1 },
		{ "(max-width: 63em)", 0 },
		{ "(width >= 600px)", 1 },
		{ "(600px <= width <= 1100px)", 1 },
		{ "(1100px > width > 600px)", 1 },
		{ "(1100px > width < 600px)", 0 },
		{ "(orientation: landscape)", 1 },
		{ "(aspect-ratio: 4/3)", 1 },
		{ "(min-aspect-ratio: 16/9)", 0 },
		{ "(color)", 1 },
		{ "(monochrome)", 0 },
		{ "(color-index)", 0 },
		{ "(min-resolution: 1dppx)", 1 },
		{ "(resolution: 96dpi)", 1 },
		{ "(prefers-color-scheme: dark)", 1 },
		{ "(prefers-color-scheme: light)", 0 },
		{ "(hover)", 1 },
		{ "(not (hover))", 0 },
		{ "not (hover)", 0 },
		{ "(hover) and (color)", 1 },
		{ "(hover) or (bogus)", 1 },
		{ "(bogus)", 0 },
		{ "not (bogus)", 0 },
		{ "(min-width: 1px) and (max-width: 2px) or (color)", 0 },	/* and with or: not a query */
		{ "screen and (min-width: 1px), print", 1 },
		{ "screen and", 0 },
		{ "screen print", 0 },
		{ "(width: 1024)", 0 },
		{ "bogus(), screen", 1 },
		{ "(grid)", 0 },
		{ "(grid: 0)", 1 },
		{ "(width: calc(1px))", 0 },
		{ "layer", 0 },
	};
	W_CSSMediaEnvironment e = screen();

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		int r = W_CSSMediaTextMatches(cases[i].query, &e);

		if (r != cases[i].matches)
			printf("  @media %s: %d\n", cases[i].query, r);
		CHECK_INT(r, cases[i].matches);
	}
}

static void testHostile(void)
{
	/* deep nesting of rules, many layers, a long cascade */
	char *css = wmalloc(200000);
	size_t n = 0;
	Page *page;

	for (int i = 0; i < 300; i++)
		n += (size_t)snprintf(css + n, 200000 - n, "p { ");
	n += (size_t)snprintf(css + n, 200000 - n, "color: red; ");
	for (int i = 0; i < 300; i++)
		n += (size_t)snprintf(css + n, 200000 - n, "} ");
	for (int i = 0; i < 2000; i++)
		n += (size_t)snprintf(css + n, 200000 - n, "@layer l%d { #t { color: blue } } ", i);
	page = styled(css);
	CHECK_VALUE(page, "t", "color", "blue");
	closePage(page);
	wfree(css);
}

int main(void)
{
	RUN(testValuesText);
	RUN(testShorthands);
	RUN(testOrder);
	RUN(testOrigins);
	RUN(testDefaulting);
	RUN(testLayers);
	RUN(testAtRules);
	RUN(testNesting);
	RUN(testCustomProperties);
	RUN(testPseudoElements);
	RUN(testMediaQueries);
	RUN(testHostile);
	return testsDone();
}
