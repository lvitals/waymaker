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
#include "htmlstyleP.h"
#include "testplatform.h"

#include <stdlib.h>
#include <string.h>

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
static const char *documentURL;	/* the URL the document is at: NULL none */
static int htmlStyle;		/* the rendering of HTML too */
#define SHEETS "http://t/"		/* where the sheets @import reads are: the document's URL of those tests */

static const SXPlatform *platform;	/* what matching asks of the system: NULL, the sheets only */

/* the bytes of a style sheet, as the platform hands them over (malloc) */
static unsigned char *sheet(const char *text, size_t *size)
{
	*size = strlen(text);
	return (unsigned char *)strdup(text);
}

/* @import's sheets at http://t/: "a.css" and "b.css"; the platform is given absolute URLs only */
static unsigned char *load(void *data, const char *url, size_t *size)
{
	(void)data;
	if (strcmp(url, SHEETS "a.css") == 0)
		return sheet("@import 'b.css'; p { color: olive }", size);
	if (strcmp(url, SHEETS "b.css") == 0)
		return sheet("p { background-color: navy }", size);
	if (strcmp(url, SHEETS "loop.css") == 0)
		return sheet("@import 'loop.css'; p { color: teal }", size);
	/* the URLs of these resolve against their own: http://h/doc/css/u.css, then http://h/doc/css/deep/v.css */
	if (strcmp(url, "http://h/doc/css/u.css") == 0)
		return sheet("@import 'deep/v.css'; p { background-image: url(img/a.png) }", size);
	if (strcmp(url, "http://h/doc/css/deep/v.css") == 0)
		return sheet("div { background-image: url('../x.png'), image-set('y.png' 1x) }", size);
	return NULL;
}

/* the platform of the tests: the sheets above, nothing else */
static const SXPlatform sheets = { .load = load };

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

/* every container: 500px by 300px */
static void containerSize(void *data, const W_DomNode *element, double *width, double *height)
{
	(void)data;
	(void)element;
	*width = 500;
	*height = 300;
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
	Page *page = calloc(1, sizeof(Page));
	W_CSSCascadeOptions options;

	memset(&options, 0, sizeof(options));
	options.media = screen();
	options.environment = environment;
	options.containerSize = containerSize;
	options.platform = platform ? platform : &sheets;
	page->document = W_ParseHTML(html, strlen(html), 1);
	page->cascade = W_NewCSSCascade(&options);
	if (userAgentSheet)
		W_CSSCascadeAddText(page->cascade, W_CSSOriginUserAgent, userAgentSheet, NULL);
	if (userSheet)
		W_CSSCascadeAddText(page->cascade, W_CSSOriginUser, userSheet, NULL);
	if (htmlStyle)
		W_CSSCascadeAddHTMLStyle(page->cascade, page->document);
	W_CSSCascadeAddDocument(page->cascade, page->document, documentURL);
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
	free(page);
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
		return strdup("(no element)");
	text = W_CSSStyleValueText(style, property);
	return text ? text : strdup("(no value)");
}

#define CHECK_VALUE(page, id, property, expected) \
	do { \
		char *value_ = valueAt(page, id, property); \
		CHECK_STR(value_, expected); \
		free(value_); \
	} while (0)

/* one element styled by css: <p id=t class=a> in <div id=d> */
static Page *styled(const char *css)
{
	size_t n = strlen(css) + 256;
	char *html = calloc(1, n);
	Page *page;

	snprintf(html, n, "<!DOCTYPE html><style>%s</style><div id=d class=c><p id=t class=a>x</p></div>",
		 css);
	page = open(html);
	free(html);
	return page;
}

static void checkOne(const char *css, const char *property, const char *expected)
{
	Page *page = styled(css);
	char *value = valueAt(page, "t", property);

	if (strcmp(value, expected) != 0)
		printf("  \"%s\" -> %s: \"%s\", expected \"%s\"\n", css, property, value, expected);
	CHECK_STR(value, expected);
	free(value);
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
		free(twice);
		free(text);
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
	checkOne("p { background: url(a.png) no-repeat, red url(b.png) }", "background-color", "rgb(255, 0, 0)");
	checkOne("p { transition: opacity 1s, color 2s ease-in 1s }", "transition-delay", "0s, 1s");
	checkOne("p { inset: 1px 2px }", "left", "2px");
	checkOne("p { margin: 1px 2px 3px 4px 5px }", "margin-left", "0");	/* invalid: dropped */
	checkOne("p { all: inherit }", "margin-left", "0");			/* the parent's */
	checkOne("div { color: red } p { color: blue; all: inherit }", "color", "rgb(255, 0, 0)");
	checkOne("p { -webkit-transform: none; transform: scale(2) }", "transform", "scale(2)");
	checkOne("p { transform: scale(2); -webkit-transform: none }", "transform", "none");
}

static void testOrder(void)
{
	checkOne("p { color: red } .a { color: blue }", "color", "rgb(0, 0, 255)");
	checkOne(".a { color: blue } p { color: red }", "color", "rgb(0, 0, 255)");
	checkOne("#t { color: green } .a.a.a { color: blue }", "color", "rgb(0, 128, 0)");
	checkOne("p { color: red } p { color: blue }", "color", "rgb(0, 0, 255)");
	checkOne("p { color: red !important } p { color: blue }", "color", "rgb(255, 0, 0)");
	checkOne("p { color: red; color: blue }", "color", "rgb(0, 0, 255)");
	checkOne("p { color: red; color: bogus }", "color", "rgb(255, 0, 0)");
	checkOne(":is(#t, p) { color: red } #t { color: blue }", "color", "rgb(0, 0, 255)");
	checkOne(":where(#t) { color: red } p { color: blue }", "color", "rgb(0, 0, 255)");
	checkOne("p, #t { color: red } .a.a { color: blue }", "color", "rgb(255, 0, 0)");	/* the most specific that matches */
	checkOne("div p { color: red } div > p { color: blue }", "color", "rgb(0, 0, 255)");

	{
		Page *page = open("<style>#t { color: red !important } #t { width: 5px }</style>"
				  "<p id=t style='color: blue; width: 1px !important; height: 2px'>x</p>");

		CHECK_VALUE(page, "t", "color", "rgb(255, 0, 0)");	/* !important over the style attribute */
		CHECK_VALUE(page, "t", "width", "1px");
		CHECK_VALUE(page, "t", "height", "2px");
		closePage(page);
	}
	{
		Page *page = open("<style>#t#t#t { color: red }</style><p id=t style='color: blue'>x</p>");

		CHECK_VALUE(page, "t", "color", "rgb(0, 0, 255)");	/* the style attribute over any selector */
		closePage(page);
	}
}

static void testOrigins(void)
{
	Page *page;

	userAgentSheet = "p { color: gray; display: block; width: 1px !important } p { margin-top: 1em }";
	userSheet = "p { color: purple; height: 3px !important } p { margin-top: 2em }";
	page = styled("p { color: black; width: 2px !important; height: 4px !important } p { margin-top: revert }");
	CHECK_VALUE(page, "t", "color", "rgb(0, 0, 0)");
	CHECK_VALUE(page, "t", "display", "block");
	CHECK_VALUE(page, "t", "width", "1px");		/* the user agent's !important wins all */
	CHECK_VALUE(page, "t", "height", "3px");	/* then the user's */
	CHECK_VALUE(page, "t", "margin-top", "32px");	/* revert: back to the user's (2em) */
	closePage(page);
	page = styled("p { color: revert }");
	CHECK_VALUE(page, "t", "color", "rgb(128, 0, 128)");
	closePage(page);
	userSheet = NULL;
	page = styled("p { color: revert; margin-top: revert }");
	CHECK_VALUE(page, "t", "color", "rgb(128, 128, 128)");
	CHECK_VALUE(page, "t", "margin-top", "16px");
	closePage(page);
	userAgentSheet = NULL;
	page = styled("p { color: revert }");	/* nothing to revert to: unset, inherited */
	CHECK_VALUE(page, "t", "color", "CanvasText");
	closePage(page);
}

static void testDefaulting(void)
{
	checkOne("div { color: red }", "color", "rgb(255, 0, 0)");			/* inherited */
	checkOne("div { margin-top: 3px }", "margin-top", "0");		/* not inherited: its initial value */
	checkOne("div { margin-top: 3px } p { margin-top: inherit }", "margin-top", "3px");
	checkOne("div { color: red } p { color: initial }", "color", "CanvasText");
	checkOne("div { color: red } p { color: blue; color: unset }", "color", "rgb(255, 0, 0)");
	checkOne("div { margin-top: 3px } p { margin-top: unset }", "margin-top", "0");
	checkOne("p { color: inherit }", "color", "CanvasText");	/* the root's parent: initial */
}

static void testLayers(void)
{
	checkOne("@layer a, b; @layer b { p { color: blue } } @layer a { p { color: red } }", "color", "rgb(0, 0, 255)");
	checkOne("@layer b { p { color: blue } } @layer a { p { color: red } }", "color", "rgb(255, 0, 0)");
	checkOne("p { color: green } @layer a { #t { color: red } }", "color", "rgb(0, 128, 0)");	/* unlayered last */
	checkOne("p { color: green !important } @layer a { p { color: red !important } }", "color", "rgb(255, 0, 0)");
	checkOne("@layer a, b; @layer a { p { color: red !important } } @layer b { p { color: blue !important } }",
		 "color", "rgb(255, 0, 0)");
	checkOne("@layer a { @layer x { p { color: red } } p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@layer a.x { p { color: red } } @layer a { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@layer { p { color: red } } @layer { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@layer a { p { color: red } } @layer b { p { color: blue } } @layer b { p { color: revert-layer } }",
		 "color", "rgb(255, 0, 0)");
	checkOne("@layer a { p { color: red } } p { color: blue } p { color: revert-layer }", "color", "rgb(255, 0, 0)");
	documentURL = SHEETS;
	checkOne("@import 'a.css' layer(x); @layer y { p { color: red } }", "color", "rgb(255, 0, 0)");
	checkOne("@layer x, y; @import 'a.css' layer(y); @layer x { p { color: red } }", "color", "rgb(128, 128, 0)");
	documentURL = NULL;
}

static void testAtRules(void)
{
	documentURL = SHEETS;
	checkOne("@import 'a.css'; p { background-color: red }", "background-color", "rgb(255, 0, 0)");
	checkOne("@import 'a.css';", "background-color", "rgb(0, 0, 128)");
	checkOne("@import 'a.css';", "color", "rgb(128, 128, 0)");
	checkOne("p { color: red } @import 'a.css';", "color", "rgb(255, 0, 0)");	/* @import after a rule: dropped */
	checkOne("@import 'loop.css';", "color", "rgb(0, 128, 128)");
	checkOne("@import 'a.css' print;", "color", "CanvasText");
	checkOne("@import 'a.css' supports(display: grid) screen;", "color", "rgb(128, 128, 0)");
	checkOne("@import 'a.css' supports(display: bogus);", "color", "CanvasText");
	documentURL = NULL;
	checkOne("@media print { p { color: red } } @media screen and (min-width: 800px) { p { color: blue } }", "color",
		 "rgb(0, 0, 255)");
	checkOne("@media (max-width: 800px) { p { color: red } }", "color", "CanvasText");
	checkOne("@media (prefers-color-scheme: dark) { p { color: white } }", "color", "rgb(255, 255, 255)");
	checkOne("@supports (display: grid) and (not (display: bogus)) { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@supports (display: bogus) or (color: nonsense) { p { color: blue } }", "color", "CanvasText");
	checkOne("@supports selector(p:has(a)) { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@supports selector(p:bogus) { p { color: blue } }", "color", "CanvasText");
	checkOne("@namespace svg url(http://www.w3.org/2000/svg); svg|p { color: red } |p { color: red } *|p { color: blue }",
		 "color", "rgb(0, 0, 255)");
	checkOne("@namespace url(http://www.w3.org/1999/xhtml); p { color: blue }", "color", "rgb(0, 0, 255)");
	checkOne("@namespace url(http://www.w3.org/2000/svg); p { color: blue }", "color", "CanvasText");
}

static void testNesting(void)
{
	checkOne("div { color: red; & p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("div { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("div { > p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne(".c { .a & { color: blue } }", "color", "CanvasText");
	checkOne("p { .c & { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("p { @media screen { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("p { color: red; @media print { color: blue } }", "color", "rgb(255, 0, 0)");
	checkOne("p { & { color: red } color: blue }", "color", "rgb(0, 0, 255)");	/* after the nested rule: later */
	checkOne("#t { div & { color: blue } } p { color: red }", "color", "rgb(0, 0, 255)");
}

static void testCustomProperties(void)
{
	checkOne("div { --c: red } p { color: var(--c) }", "color", "rgb(255, 0, 0)");
	checkOne("p { --c: red; color: var(--c) }", "color", "rgb(255, 0, 0)");
	checkOne("p { color: var(--nope, green) }", "color", "rgb(0, 128, 0)");
	checkOne("p { color: var(--nope) }", "color", "CanvasText");	/* invalid at computed-value time: unset */
	checkOne("div { color: red } p { --c: 1px; color: var(--c) }", "color", "rgb(255, 0, 0)");
	checkOne("p { --a: var(--b); --b: var(--a); color: var(--a, green) }", "color", "rgb(0, 128, 0)");
	checkOne("p { --a: var(--b, red); --b: var(--a, red); color: var(--b, green) }", "color", "rgb(0, 128, 0)");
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
	free(value);
	value = W_CSSStyleValueText(before, "color");
	CHECK_STR(value, "rgb(255, 0, 0)");
	free(value);
	value = W_CSSStyleValueText(after, "color");
	CHECK_STR(value, "rgb(0, 0, 255)");	/* inherited from its element */
	free(value);
	value = W_CSSStyleValueText(p, "content");
	CHECK_STR(value, "normal");
	free(value);
	/* ::before::marker styles the marker of ::before, not ::before (the sheet of Lists 3 has one) */
	value = W_CSSStyleValueText(before, "unicode-bidi");
	CHECK_STR(value, "normal");
	free(value);
	/* whether a rule may give a pseudo-element a value */
	CHECK(W_CSSCascadeMayMatchPseudo(page->cascade, elementOf(page, "t"), W_CSSPseudoBefore));
	CHECK(W_CSSCascadeMayMatchPseudo(page->cascade, elementOf(page, "t"), W_CSSPseudoMarker));
	CHECK(!W_CSSCascadeMayMatchPseudo(page->cascade, elementOf(page, "t"), W_CSSPseudoFirstLetter));
	CHECK(!W_CSSCascadeMayMatchPseudo(page->cascade, elementOf(page, "d"), W_CSSPseudoAfter));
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

/* the rules of shorthands their specification gives in prose */
static void testProse(void)
{
	checkOne("p { flex: none }", "flex-grow", "0");
	checkOne("p { flex: none }", "flex-basis", "auto");
	checkOne("p { flex: 2 }", "flex-basis", "0");
	checkOne("p { flex: 10px }", "flex-grow", "1");
	checkOne("p { flex-shrink: 5; flex: 0 2 3 }", "flex-shrink", "5");	/* a unitless 0 not last: invalid */
	checkOne("p { flex: 1 0 0 }", "flex-basis", "0");
	checkOne("p { background-position: top }", "background-position-x", "center");
	checkOne("p { background-position: 10px 30%, right 5px bottom }", "background-position-x", "10px, right 5px");
	checkOne("p { background-position: 10px 30%, right 5px bottom }", "background-position-y", "30%, bottom");
	checkOne("p { background: url(a.png), url(b.png) left 10px top }", "background-position-x", "0%, left 10px");
	/* the legacy shorthands of Fragmentation 3 (3.4) */
	checkOne("p { page-break-before: always }", "break-before", "page");
	checkOne("p { page-break-after: left }", "break-after", "left");
	checkOne("p { page-break-inside: avoid }", "break-inside", "avoid");
	checkOne("p { break-before: left; page-break-before: page }", "break-before", "left");
	checkOne("p { grid-area: a }", "grid-column-end", "a");
	checkOne("p { grid-area: a / 2 }", "grid-row-end", "a");
	checkOne("p { grid-area: a / 2 }", "grid-column-end", "auto");
	/* the corners (Backgrounds 3, 5.1): the values across, then those down after the slash, by the rule of the sides */
	checkOne("p { border-radius: 8px }", "border-bottom-left-radius", "8px 8px");
	checkOne("p { border-radius: 1px 2px }", "border-top-right-radius", "2px 2px");
	checkOne("p { border-radius: 1px 2px 3px / 4px 5px }", "border-bottom-right-radius", "3px 4px");
	checkOne("p { border-radius: 1px 2px 3px / 4px 5px }", "border-bottom-left-radius", "2px 5px");
	checkOne("p { place-items: center }", "justify-items", "center");
	checkOne("p { list-style: none }", "list-style-type", "none");
	checkOne("p { list-style: none square }", "list-style-image", "none");
	checkOne("p { font-kerning: none; font: 12px serif }", "font-kerning", "auto");
	checkOne("p { background: url(a) padding-box }", "background-clip", "padding-box");
}

static void testScope(void)
{
	checkOne("@scope (.c) { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.c) to (p) { p { color: blue } }", "color", "CanvasText");
	checkOne("@scope (.c) to (.x) { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.a) { :scope { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.a) { p { color: blue } }", "color", "CanvasText");	/* under the root, not it */
	checkOne("@scope (.a) { & { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.c) { :scope > p { color: blue } }", "color", "rgb(0, 0, 255)");
	/* proximity before order of appearance, after specificity */
	checkOne("@scope (#d) { .a { color: blue } } @scope (body) { .a { color: red } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (#d) { .a { color: blue } } @scope (body) { p.a { color: red } }", "color", "rgb(255, 0, 0)");
	checkOne("div { @scope (.a) { :scope { color: blue } } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.c) { @scope (.a) { :scope { color: blue } } }", "color", "rgb(0, 0, 255)");
	checkOne("@scope (.x) { @scope (.a) { :scope { color: blue } } }", "color", "CanvasText");
	{
		/* no start: the parent of the <style> */
		Page *page = open("<!DOCTYPE html><div id=d><style>@scope { p { color: blue } }</style><p id=t>x</p></div>"
				  "<p id=u>y</p>");

		CHECK_VALUE(page, "t", "color", "rgb(0, 0, 255)");
		CHECK_VALUE(page, "u", "color", "CanvasText");
		closePage(page);
	}
}

static void testContainer(void)
{
	checkOne("div { container-type: inline-size } @container (min-width: 400px) { p { color: blue } }", "color",
		 "rgb(0, 0, 255)");
	checkOne("div { container-type: inline-size } @container (min-width: 600px) { p { color: blue } }", "color",
		 "CanvasText");
	checkOne("@container (min-width: 400px) { p { color: blue } }", "color", "CanvasText");
	checkOne("div { container-type: inline-size } @container (min-height: 1px) { p { color: blue } }", "color",
		 "CanvasText");
	checkOne("div { container-type: size } @container (height = 300px) and (orientation: landscape) "
		 "{ p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("div { container: card / inline-size } @container card (width > 100px) { p { color: blue } }",
		 "color", "rgb(0, 0, 255)");
	checkOne("div { container: card / inline-size } @container other (width > 100px) { p { color: blue } }",
		 "color", "CanvasText");
	checkOne("div { --theme: dark } @container style(--theme: dark) { p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("div { --theme: dark } @container style(--theme: light) { p { color: blue } }", "color",
		 "CanvasText");
	checkOne("div { container-type: inline-size; --t: 1 } @container (width > 1px) and style(--t: 1) "
		 "{ p { color: blue } }", "color", "rgb(0, 0, 255)");
	checkOne("div { container-type: inline-size } @container (width > 1px) { @container (width > 1000px) "
		 "{ p { color: blue } } }", "color", "CanvasText");
}

static void testStartingStyle(void)
{
	Page *page = styled("p { color: red; width: 1px } @starting-style { p { color: blue } }");
	W_CSSStyle *start = W_CSSComputeStartingStyle(page->cascade, elementOf(page, "t"), styleOf(page, "d"),
						      W_CSSNoPseudoElement);
	char *value = W_CSSStyleValueText(start, "color");

	CHECK_VALUE(page, "t", "color", "rgb(255, 0, 0)");
	CHECK_STR(value, "rgb(0, 0, 255)");
	free(value);
	value = W_CSSStyleValueText(start, "width");
	CHECK_STR(value, "1px");
	free(value);
	W_FreeCSSStyle(start);
	closePage(page);
}

static char *pageValue(Page *page, const char *name, unsigned pseudos, const char *margin, const char *property)
{
	W_CSSStyle *style = W_CSSComputePageStyle(page->cascade, name, pseudos, margin, NULL);
	char *value = W_CSSStyleValueText(style, property);

	W_FreeCSSStyle(style);
	return value;
}

#define CHECK_PAGE(page, name, pseudos, margin, property, expected) \
	do { \
		char *value_ = pageValue(page, name, pseudos, margin, property); \
		CHECK_STR(value_, expected); \
		free(value_); \
	} while (0)

static char *pageDescriptor(Page *page, const char *name, unsigned pseudos, const char *descriptor)
{
	W_CSSStyle *style = W_CSSComputePageStyle(page->cascade, name, pseudos, NULL, NULL);
	const W_CSSValueList *v = W_CSSStyleCustomProperty(style, descriptor);
	char *value = v ? W_CSSValuesText(v) : strdup("(none)");

	W_FreeCSSStyle(style);
	return value;
}

#define CHECK_PAGE_DESCRIPTOR(page, name, pseudos, descriptor, expected) \
	do { \
		char *value_ = pageDescriptor(page, name, pseudos, descriptor); \
		CHECK_STR(value_, expected); \
		free(value_); \
	} while (0)

static void testPage(void)
{
	Page *page = styled("@page { margin: 1in } @page :first { margin-top: 2in } @page wide:left { size: landscape }"
			    " @page { @top-center { content: 'T' } } @page :bogus { margin: 9in }"
			    " @page :right { margin-left: 3cm } @page :left { margin-left: 4cm }");

	CHECK_PAGE(page, NULL, W_CSSPageFirst, NULL, "margin-top", "192px");
	CHECK_PAGE(page, NULL, W_CSSPageFirst | W_CSSPageRight, NULL, "margin-left", "113.386px");
	CHECK_PAGE(page, NULL, 0, NULL, "margin-top", "96px");
	CHECK_PAGE_DESCRIPTOR(page, "wide", W_CSSPageLeft, "size", "landscape");
	CHECK_PAGE_DESCRIPTOR(page, "wide", W_CSSPageRight, "size", "(none)");
	CHECK_PAGE(page, NULL, 0, "top-center", "content", "\"T\"");
	CHECK_PAGE(page, NULL, 0, "top-center", "margin-top", "0");
	closePage(page);
}

static void testDescriptors(void)
{
	Page *page = styled("@font-face { font-family: X; src: url(x.woff); bogus: 1; font-weight: 100 200 }"
			    " @keyframes k { from { color: red; animation-name: a } 50%, to { color: blue !important;"
			    " margin: 1px } 120% { color: green } }"
			    " @counter-style c { system: cyclic; symbols: a b; width: 1px }"
			    " @layer b, a; @layer a { @keyframes l { from { color: red } } }"
			    " @layer b { @keyframes l { from { color: blue } } } @keyframes none { }");
	const W_CSSAtRuleBlock **blocks;
	const W_CSSAtRuleBlock *b;
	int n = W_CSSCascadeAtRules(page->cascade, "font-face", &blocks);

	CHECK_INT(n, 1);
	if (n == 1) {
		CHECK_INT(blocks[0]->count, 3);
		CHECK_STR(blocks[0]->descriptors[0].name, "font-family");
	}
	free(blocks);
	b = W_CSSCascadeNamedAtRule(page->cascade, "keyframes", "k");
	CHECK(b != NULL);
	if (b) {
		CHECK_INT(b->keyframeCount, 2);
		CHECK_INT(b->keyframes[0].count, 1);
		CHECK_INT(b->keyframes[1].offsetCount, 2);
		CHECK(b->keyframes[1].offsets[0] == 0.5 && b->keyframes[1].offsets[1] == 1);
		CHECK_INT(b->keyframes[1].count, 4);
		CHECK_STR(b->keyframes[1].values[0].name, "margin-top");
	}
	b = W_CSSCascadeNamedAtRule(page->cascade, "counter-style", "c");
	CHECK(b != NULL && b->count == 2);
	b = W_CSSCascadeNamedAtRule(page->cascade, "keyframes", "l");
	CHECK(b != NULL && b->keyframeCount == 1);
	if (b && b->keyframeCount == 1) {
		char *text = W_CSSValuesText(&b->keyframes[0].values[0].value);

		CHECK_STR(text, "red");		/* layer a is the later */
		free(text);
	}
	CHECK(W_CSSCascadeNamedAtRule(page->cascade, "keyframes", "none") == NULL);
	closePage(page);
}

/* values computed: units, relative lengths, math functions, colors, what some properties say */
static void testComputed(void)
{
	/* lengths in px: absolute, font-relative (em of the element, of the parent in font-size), viewport */
	checkOne("p { margin-top: 1in }", "margin-top", "96px");
	checkOne("p { margin-top: 12pt }", "margin-top", "16px");
	checkOne("p { font-size: 20px; margin-top: 2em }", "margin-top", "40px");
	checkOne("div { font-size: 10px } p { font-size: 2em }", "font-size", "20px");
	checkOne("div { font-size: 10px } p { font-size: 150% }", "font-size", "15px");
	checkOne("p { font-size: 2rem }", "font-size", "32px");
	checkOne("html { font-size: 10px } p { margin-top: 3rem }", "margin-top", "30px");
	checkOne("p { width: 10vw }", "width", "102.4px");
	checkOne("p { height: 10vmin }", "height", "76.8px");
	checkOne("p { margin-top: 2ex; font-size: 10px }", "margin-top", "10px");
	checkOne("p { width: 50% }", "width", "50%");
	/* font-size keywords, larger and smaller */
	checkOne("p { font-size: x-large }", "font-size", "24px");
	checkOne("p { font-size: xx-small }", "font-size", "9.6px");
	checkOne("div { font-size: 10px } p { font-size: larger }", "font-size", "12px");
	checkOne("div { font-size: 12px } p { font-size: smaller }", "font-size", "10px");
	checkOne("p { font-size: medium }", "font-size", "16px");
	checkOne("div { font-size: 30px }", "font-size", "30px");	/* inherited */
	/* line-height: numbers kept, lengths and percentages in px */
	checkOne("p { line-height: 1.5 }", "line-height", "1.5");
	checkOne("p { font-size: 10px; line-height: 150% }", "line-height", "15px");
	checkOne("p { line-height: normal }", "line-height", "normal");
	checkOne("p { font-size: 10px; line-height: 2; margin-top: 1lh }", "margin-top", "20px");
	/* font-weight */
	checkOne("p { font-weight: bold }", "font-weight", "700");
	checkOne("div { font-weight: 300 } p { font-weight: bolder }", "font-weight", "400");
	checkOne("div { font-weight: 600 } p { font-weight: lighter }", "font-weight", "400");
	checkOne("div { font-weight: bold } p { font-weight: bolder }", "font-weight", "900");
	/* border widths: keywords, snapped, zero without a style */
	checkOne("p { border-top: medium solid }", "border-top-width", "3px");
	checkOne("p { border-top: thick solid }", "border-top-width", "5px");
	checkOne("p { border-top: 2.7px solid }", "border-top-width", "2px");
	checkOne("p { border-top: 0.3px solid }", "border-top-width", "1px");
	checkOne("p { border-top-width: 10px }", "border-top-width", "0px");
	checkOne("p { border-top: 10px hidden }", "border-top-width", "0px");
	checkOne("p { outline: 4px solid }", "outline-width", "4px");
	checkOne("p { outline-width: 4px }", "outline-width", "0px");
	/* math functions */
	checkOne("p { width: calc(10px + 2em) }", "width", "42px");
	checkOne("p { width: calc(50% + 1in) }", "width", "calc(50% + 96px)");
	checkOne("p { width: calc(50% - 1in) }", "width", "calc(50% - 96px)");
	checkOne("p { width: calc(100% / 4) }", "width", "25%");
	checkOne("p { width: min(10px, 5px + 1px) }", "width", "6px");
	checkOne("p { width: max(10%, 5px) }", "width", "max(10%, 5px)");
	checkOne("p { width: clamp(10px, 50px, 20px) }", "width", "20px");
	checkOne("p { width: clamp(none, 50px, 20px) }", "width", "20px");
	checkOne("p { width: round(17px, 5px) }", "width", "15px");
	checkOne("p { width: round(up, 17px, 5px) }", "width", "20px");
	checkOne("p { width: mod(-7px, 5px) }", "width", "3px");
	checkOne("p { width: rem(-7px, 5px) }", "width", "-2px");
	checkOne("p { opacity: calc(1 / 2) }", "opacity", "0.5");
	checkOne("p { opacity: sin(90deg) }", "opacity", "1");
	checkOne("p { rotate: atan2(1, 1) }", "rotate", "45deg");
	checkOne("p { rotate: 0.5turn }", "rotate", "180deg");
	checkOne("p { opacity: pow(2, 3) }", "opacity", "8");
	checkOne("p { width: hypot(3px, 4px) }", "width", "5px");
	checkOne("p { width: calc(infinity * 1px) }", "width", "calc(infinity * 1px)");
	checkOne("p { order: sibling-index() }", "order", "1");
	checkOne("p { transition-duration: 500ms }", "transition-duration", "0.5s");
	checkOne("p { transform: translate(1em, 10%) }", "transform", "translate(16px, 10%)");
	/* colors */
	checkOne("p { color: #ff000080 }", "color", "rgba(255, 0, 0, 0.501961)");
	checkOne("p { color: hsl(120 100% 50%) }", "color", "rgb(0, 255, 0)");
	checkOne("p { color: transparent }", "color", "rgba(0, 0, 0, 0)");
	checkOne("p { color: lab(50 10 10) }", "color", "lab(50 10 10)");
	checkOne("p { background-color: currentcolor }", "background-color", "currentcolor");
	checkOne("div { color: red } p { color: currentcolor }", "color", "rgb(255, 0, 0)");
	checkOne("p { border-top-color: Canvas }", "border-top-color", "Canvas");
	checkOne("p { animation-name: red }", "animation-name", "red");	/* no color there */
	checkOne("p { text-shadow: 1em 2px red }", "text-shadow", "16px 2px rgb(255, 0, 0)");
	/* registered custom properties by their syntax */
	checkOne("@property --l { syntax: '<length>'; inherits: false; initial-value: 0px }"
		 " p { --l: 2em; width: var(--l) }", "width", "32px");
	{
		Page *page = styled("@property --l { syntax: '<length>'; inherits: true; initial-value: 0px }"
				    " div { --l: 1in } p { --m: 1in }");
		const W_CSSValueList *l = W_CSSStyleCustomProperty(styleOf(page, "t"), "--l");
		const W_CSSValueList *m = W_CSSStyleCustomProperty(styleOf(page, "t"), "--m");
		char *text = l ? W_CSSValuesText(l) : strdup("(none)");

		CHECK_STR(text, "96px");
		free(text);
		text = m ? W_CSSValuesText(m) : strdup("(none)");
		CHECK_STR(text, "1in");	/* not registered: as written */
		free(text);
		closePage(page);
	}
}

static void testHostile(void)
{
	/* deep nesting of rules, many layers, a long cascade */
	char *css = calloc(1, 200000);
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
	CHECK_VALUE(page, "t", "color", "rgb(0, 0, 255)");
	closePage(page);
	free(css);
}

/* ------------------------------------------------------------------ */
/* The rendering of HTML (HTML Standard, 15)                          */
/* ------------------------------------------------------------------ */

static void checkLegacyColor(const char *text, const char *expected)
{
	unsigned char rgb[3];
	char got[16] = "failure";

	if (W_HTMLParseLegacyColor(text, rgb))
		snprintf(got, sizeof(got), "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
	if (strcmp(got, expected) != 0)
		printf("  legacy color \"%s\": %s, expected %s\n", text, got, expected);
	CHECK_STR(got, expected);
}

static void testHTMLMicrosyntaxes(void)
{
	long n;
	double d;
	int percentage;

	CHECK(W_HTMLParseInteger("  -12xyz", &n) && n == -12);
	CHECK(W_HTMLParseInteger("+7", &n) && n == 7);
	CHECK(!W_HTMLParseInteger("- 1", &n));
	CHECK(!W_HTMLParseInteger("", &n));
	CHECK(!W_HTMLParseInteger("99999999999", &n));
	CHECK(W_HTMLParseNonNegativeInteger("-0", &n) && n == 0);
	CHECK(!W_HTMLParseNonNegativeInteger("-3", &n));
	CHECK(W_HTMLParseDimension(" 50%", &d, &percentage) && d == 50 && percentage);
	CHECK(W_HTMLParseDimension("12.5px", &d, &percentage) && d == 12.5 && !percentage);
	CHECK(W_HTMLParseDimension("5.%", &d, &percentage) && d == 5 && percentage);
	CHECK(!W_HTMLParseDimension(".5", &d, &percentage));
	CHECK(W_HTMLParseDimension("0", &d, &percentage) && d == 0);
	CHECK(!W_HTMLParseNonzeroDimension("0.0%", &d, &percentage));
	checkLegacyColor("red", "#ff0000");
	checkLegacyColor(" RED ", "#ff0000");
	checkLegacyColor("#0f0", "#00ff00");
	checkLegacyColor("fff", "#0f0f0f");
	checkLegacyColor("chucknorris", "#c00000");
	checkLegacyColor("#1234567890ab", "#125690");
	checkLegacyColor("#000000000000000000000011", "#000011");	/* the zeros they all start with dropped */
	checkLegacyColor("123456789123456789123456789", "#232323");	/* components cut to their last 8 */
	checkLegacyColor("transparent", "failure");
	checkLegacyColor("", "failure");
	checkLegacyColor("canvas", "#ca00a0");			/* system colors are not names here */
	checkLegacyColor("\xF0\x9F\x98\x80" "1", "#000001");		/* past U+FFFF: "00" */
}

static void testHTMLStyle(void)
{
	Page *page;

	htmlStyle = 1;
	page = open("<!DOCTYPE html><body id=body><p id=p>x</p><b id=b>y</b><span id=s hidden>z</span>"
		    "<h1 id=h>t</h1><ul><li id=li><ul id=inner></ul></li></ul><form id=f></form>"
		    "<table id=table><tr><th id=th>a</th></tr></table><a id=a href=x>l</a></body>");
	CHECK_VALUE(page, "p", "display", "block");
	CHECK_VALUE(page, "p", "margin-block-start", "16px");
	CHECK_VALUE(page, "b", "font-weight", "700");
	CHECK_VALUE(page, "s", "display", "none");
	CHECK_VALUE(page, "h", "font-size", "32px");
	CHECK_VALUE(page, "h", "font-weight", "700");
	CHECK_VALUE(page, "li", "display", "list-item");
	CHECK_VALUE(page, "inner", "list-style-type", "circle");
	CHECK_VALUE(page, "inner", "margin-block-start", "0");
	CHECK_VALUE(page, "f", "margin-block-end", "0");	/* 1em only in quirks mode */
	CHECK_VALUE(page, "table", "display", "table");
	CHECK_VALUE(page, "th", "text-align-all", "center");	/* its parent's text-align is the initial one */
	CHECK_VALUE(page, "a", "color", "LinkText");
	CHECK_VALUE(page, "body", "margin-top", "8px");		/* the body's hint when it has no attributes */
	closePage(page);

	/* an author rule wins over the user agent's; a parent's text-align keeps th from centering */
	page = open("<!DOCTYPE html><style>p { display: inline }</style><p id=p>x</p>"
		    "<table><tr style='text-align: right'><th id=th>a</th></tr></table>");
	CHECK_VALUE(page, "p", "display", "inline");
	CHECK_VALUE(page, "th", "text-align-all", "right");
	closePage(page);

	/* quirks mode: its sheets, the margin collapsing quirks */
	page = open("<body><p id=p>x</p><p id=q>y</p><form id=f></form><table><tr><td><p id=last>z</p></td></tr>"
		    "</table></body>");
	CHECK_VALUE(page, "f", "margin-block-end", "16px");
	CHECK_VALUE(page, "p", "margin-block-start", "0");	/* first under body */
	CHECK_VALUE(page, "q", "margin-block-start", "16px");
	CHECK_VALUE(page, "last", "margin-block-end", "0");	/* last in a cell */
	CHECK_VALUE(page, "last", "margin-block-start", "0");
	closePage(page);
	/* an author rule still wins over the quirks */
	page = open("<style>p { margin-top: 5px; margin-block-start: 5px }</style><p id=p>x</p>");
	CHECK_VALUE(page, "p", "margin-block-start", "5px");
	closePage(page);

	/* the sheet of HTML documents (a form right in a table section is hidden) */
	page = open("<!DOCTYPE html><table><tbody><form id=f></form></tbody></table>");
	CHECK_VALUE(page, "f", "display", "none");
	closePage(page);
	htmlStyle = 0;
}

/* relative URLs made absolute by the sheet they are in, the document's by its <base href> (Values 4, 4.5.1) */
/* the platform reaches matching: :dir() by the bidi classes it gives */
static void testPlatform(void)
{
	static const char *html = "<style>p:dir(rtl) { width: 1px }</style>"
				  "<p id=r dir=auto>\xd7\xa9\xd7\x9c</p><p id=l dir=auto>abc</p>";
	Page *page;

	platform = &bidiPlatform;
	page = open(html);
	platform = NULL;
	CHECK_VALUE(page, "r", "width", "1px");
	CHECK_VALUE(page, "l", "width", "auto");
	closePage(page);
	page = open(html);
	CHECK_VALUE(page, "r", "width", "auto");
	closePage(page);
}

static void testURLs(void)
{
	Page *page;

	documentURL = "http://h/site/index.html";
	htmlStyle = 1;
	page = open("<!DOCTYPE html><base href='/doc/'><link rel=stylesheet href='css/u.css'>"
		    "<style>span { background-image: url(s.png), url(#frag), url(data:image/png;base64,AA==) }</style>"
		    "<div id=d><p id=t>x</p><span id=s>y</span><b id=b style='background-image: url(\"../b.png\")'>z</b>"
		    "<table id=h background='t.png'><tr><td>c</td></tr></table></div>");
	documentURL = NULL;
	htmlStyle = 0;
	CHECK_VALUE(page, "t", "background-image", "url(\"http://h/doc/css/img/a.png\")");
	CHECK_VALUE(page, "d", "background-image",
		    "url(\"http://h/doc/css/x.png\"), image-set(\"http://h/doc/css/deep/y.png\" 1dppx)");
	CHECK_VALUE(page, "s", "background-image",
		    "url(\"http://h/doc/s.png\"), url(\"#frag\"), url(\"data:image/png;base64,AA==\")");
	CHECK_VALUE(page, "b", "background-image", "url(\"http://h/b.png\")");
	CHECK_VALUE(page, "h", "background-image", "url(\"http://h/doc/t.png\")");
	closePage(page);
	/* no URL: kept as written */
	checkOne("p { background-image: url(a/b.png) }", "background-image", "url(\"a/b.png\")");
}

static void testHTMLHints(void)
{
	Page *page;

	htmlStyle = 1;
	page = open("<!DOCTYPE html><body id=body bgcolor=chucknorris text=blue marginwidth=3 topmargin=x>"
		    "<font id=f1 size=+2 color=red face=Serif>a</font><font id=f2 size=-9>b</font>"
		    "<font id=f3 face='x; color: red'>c</font><font id=f4 face='x !important'>d</font>"
		    "<div id=d align=CENTER>e</div><center id=c>f</center>"
		    "<ol id=ol start=5></ol><ol id=rev reversed start=3></ol><ol id=rev2 reversed></ol>"
		    "<ul><li id=li value=-2>g</li></ul><hr id=hr size=6 noshade width=50%><hr id=hr1 size=1>"
		    "<img id=img width=100 height=50.5 hspace=4 border=2 align=left>"
		    "<canvas id=cv width=300 height=150></canvas><iframe id=if frameborder=0></iframe>"
		    "<textarea id=ta wrap=OFF></textarea><pre id=pre wrap>h</pre>"
		    "<p id=para align=right>i</p><br id=br clear=all></body>");
	CHECK_VALUE(page, "body", "background-color", "rgb(192, 0, 0)");
	CHECK_VALUE(page, "body", "color", "rgb(0, 0, 255)");
	CHECK_VALUE(page, "body", "margin-left", "3px");
	CHECK_VALUE(page, "body", "margin-top", "8px");		/* topmargin not read: the default */
	CHECK_VALUE(page, "f1", "font-size", "24px");		/* +2: 5, x-large */
	CHECK_VALUE(page, "f1", "color", "rgb(255, 0, 0)");
	CHECK_VALUE(page, "f1", "font-family", "Serif");
	CHECK_VALUE(page, "f2", "font-size", "12px");		/* below 1: x-small */
	CHECK_VALUE(page, "f3", "color", "rgb(0, 0, 255)");	/* no declaration smuggled in */
	CHECK_VALUE(page, "f4", "font-family", "depends on user agent");	/* not taken: no !important in a hint */
	CHECK_VALUE(page, "d", "text-align-all", "center");
	CHECK_VALUE(page, "c", "text-align-all", "center");
	CHECK_VALUE(page, "ol", "counter-reset", "list-item 4");
	CHECK_VALUE(page, "rev", "counter-reset", "reversed(list-item) 4");
	CHECK_VALUE(page, "rev2", "counter-reset", "reversed(list-item)");
	CHECK_VALUE(page, "li", "counter-set", "list-item -2");
	CHECK_VALUE(page, "hr", "border-top-width", "3px");
	CHECK_VALUE(page, "hr", "border-top-style", "solid");
	CHECK_VALUE(page, "hr", "width", "50%");
	CHECK_VALUE(page, "hr1", "border-bottom-width", "0");
	CHECK_VALUE(page, "img", "width", "100px");
	CHECK_VALUE(page, "img", "height", "50.5px");
	CHECK_VALUE(page, "img", "aspect-ratio", "auto 100 / 50.5");
	CHECK_VALUE(page, "img", "margin-left", "4px");
	CHECK_VALUE(page, "img", "border-left-width", "2px");
	CHECK_VALUE(page, "img", "border-left-style", "solid");
	CHECK_VALUE(page, "img", "float", "left");
	CHECK_VALUE(page, "cv", "aspect-ratio", "auto 300 / 150");
	CHECK_VALUE(page, "if", "border-top-width", "0");
	CHECK_VALUE(page, "ta", "white-space-collapse", "preserve");
	CHECK_VALUE(page, "pre", "text-wrap-mode", "wrap");
	CHECK_VALUE(page, "para", "text-align-all", "right");
	CHECK_VALUE(page, "br", "clear", "both");
	closePage(page);

	/* tables: cellpadding on the cells, border and its rules only when not zero */
	page = open("<!DOCTYPE html><table id=t border=2 cellspacing=4 cellpadding=3 width=0 height=10% bgcolor=#ff0"
		    " bordercolor=green align=right><tr id=tr valign=top align=middle><td id=td width=30 nowrap>a</td>"
		    "</tr></table><table id=z border=0><tr><td id=zd>b</td></tr></table>"
		    "<table id=e border=x><tr><td id=ed>c</td></tr></table>");
	CHECK_VALUE(page, "t", "border-spacing", "4px");
	CHECK_VALUE(page, "t", "border-left-width", "2px");
	CHECK_VALUE(page, "t", "border-left-style", "outset");
	CHECK_VALUE(page, "t", "border-left-color", "rgb(0, 128, 0)");
	CHECK_VALUE(page, "t", "width", "auto");		/* ignoring zero */
	CHECK_VALUE(page, "t", "height", "10%");
	CHECK_VALUE(page, "t", "background-color", "rgb(255, 255, 0)");
	CHECK_VALUE(page, "t", "float", "right");
	CHECK_VALUE(page, "tr", "baseline-shift", "top");
	CHECK_VALUE(page, "tr", "text-align-all", "center");
	CHECK_VALUE(page, "td", "padding-left", "3px");
	CHECK_VALUE(page, "td", "border-left-style", "inset");
	CHECK_VALUE(page, "td", "border-left-width", "1px");
	CHECK_VALUE(page, "td", "width", "30px");
	CHECK_VALUE(page, "td", "text-wrap-mode", "nowrap");	/* in quirks mode with a width, normal */
	CHECK_VALUE(page, "z", "border-left-style", "none");	/* border=0: not the rules marked so */
	CHECK_VALUE(page, "zd", "border-left-style", "none");
	CHECK_VALUE(page, "e", "border-left-width", "1px");	/* not a number: 1px, and the rules apply */
	CHECK_VALUE(page, "ed", "border-left-style", "inset");
	closePage(page);
	page = open("<table><tr><td id=td width=30 nowrap>a</td><td id=pc width=30% nowrap>b</td></tr></table>");
	CHECK_VALUE(page, "td", "text-wrap-mode", "wrap");
	CHECK_VALUE(page, "pc", "text-wrap-mode", "nowrap");
	closePage(page);

	/* every author rule is over the hints, a layered one too, whatever its specificity */
	page = open("<!DOCTYPE html><style>@layer x { * { background-color: blue } } td { color: green }</style>"
		    "<table><tr><td id=td bgcolor=red><font id=f color=red>x</font></td></tr></table>"
		    "<div id=d align=left style='text-align: right'>y</div>");
	CHECK_VALUE(page, "td", "background-color", "rgb(0, 0, 255)");
	CHECK_VALUE(page, "f", "color", "rgb(255, 0, 0)");	/* the hint is on the font; td's color is inherited */
	CHECK_VALUE(page, "d", "text-align-all", "right");
	closePage(page);

	/* without W_CSSCascadeAddHTMLStyle, no hints */
	htmlStyle = 0;
	page = open("<!DOCTYPE html><div id=d align=center>x</div>");
	CHECK_VALUE(page, "d", "text-align-all", "start");
	closePage(page);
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
	RUN(testProse);
	RUN(testScope);
	RUN(testContainer);
	RUN(testStartingStyle);
	RUN(testPage);
	RUN(testDescriptors);
	RUN(testComputed);
	RUN(testHTMLMicrosyntaxes);
	RUN(testHTMLStyle);
	RUN(testHTMLHints);
	RUN(testURLs);
	RUN(testPlatform);
	RUN(testHostile);
	return testsDone();
}
