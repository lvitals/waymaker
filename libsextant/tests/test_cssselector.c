/*
 * test_cssselector.c -- selectors (cssselector.c) against web-platform-tests,
 * and the parts those leave out
 *
 * tests/data/wpt-selectors holds files of web-platform-tests (3-Clause
 * BSD licence: tests/data/wpt-selectors/LICENSE.md):
 *  - selectors.js and ParentNode-querySelector-All-content.html (.xht), from
 *    dom/nodes: the Selectors API suite. Its valid selectors are queried
 *    as ParentNode-querySelector-All.js queries them, in the document, an
 *    element of it, a detached copy and a fragment, with the elements
 *    its setupSpecialElements() adds; its invalid selectors must not
 *    parse. Its XHTML half, the same on ParentNode-querySelector-All-
 *    content.xht read by the XML parser (as an XML document: names and
 *    values as written, the copies and the fragment of it too).
 *  - the files of parsing, from css/selectors/parsing: selectors that must
 *    parse, and how CSSOM writes them back, or must not.
 * Both are JavaScript. The test reads them with a reader of the little
 * of it they use: literals (strings, numbers, arrays, objects), "+" and
 * "|" between them, calls of the suite's functions, the functions a file
 * declares and calls with literals (parse-anplusb.html), the variables
 * they set, and document.documentElement.matches().
 * parse-is-where.html builds its cases in a loop: its assert_valid() is
 * read as it writes them, once with :is and once with :where.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "jsreader.h"
#include "cssselectorP.h"
#include "htmlP.h"
#include "testplatform.h"
#include "xmlparserP.h"

#include <stdlib.h>
#include <string.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TESTS_DIRECTORY "tests/data/wpt-selectors"
#define SHOWN_FAILURES 10
#define EXAMPLE_NAMESPACE "http://www.example.org/ns"

/* ------------------------------------------------------------------ */
/* Files                                                              */
/* ------------------------------------------------------------------ */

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

/* a file of css/selectors/parsing being run */
typedef struct {
	struct Tally *tally;
	const char *name;
	W_DomNode *document;
} ParsingFile;

/* document.documentElement.matches() of the file's own document */
static int documentMatches(void *data, const char *selector)
{
	W_DomNode *document = ((ParsingFile *)data)->document;
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selector, NULL);
	W_CSSMatchContext context;
	W_DomNode *html = document ? document->first : NULL;
	int matches;

	while (html && html->type != W_DomElement)
		html = html->next;
	if (list == NULL || html == NULL) {
		W_FreeCSSSelectorList(list);
		return -1;
	}
	W_InitCSSMatchContext(&context, html);
	matches = W_CSSSelectorListMatches(list, html, &context);
	W_FreeCSSSelectorList(list);
	return matches;
}

/* ------------------------------------------------------------------ */
/* Tallies                                                            */
/* ------------------------------------------------------------------ */

typedef struct Tally {
	int cases, passed, shown;
} Tally;

static void count(Tally *t, int passed, const char *what, const char *selector, const char *detail)
{
	t->cases++;
	if (passed)
		t->passed++;
	else if (t->shown++ < SHOWN_FAILURES)
		printf("  %s: \"%s\": %s\n", what, selector, detail ? detail : "");
}

/* ------------------------------------------------------------------ */
/* css/selectors/parsing                                              */
/* ------------------------------------------------------------------ */

/* the selector parses (or not), and is written back as one of expected (a string, an array, or NULL: as given) */
static void checkSelector(Tally *tally, const char *file, const char *selector, int valid, const Value *expected)
{
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selector, NULL);
	char *text, detail[1024];
	int ok;

	if (!valid || list == NULL) {
		snprintf(detail, sizeof(detail), "%s", valid ? "should parse" : "should not parse");
		count(tally, (list == NULL) == !valid, file, selector, detail);
		W_FreeCSSSelectorList(list);
		return;
	}
	text = W_CSSSelectorListText(list);
	if (expected == NULL || expected->type == ValueNull)
		ok = strcmp(text, selector) == 0;
	else if (expected->type == ValueString)
		ok = strcmp(text, expected->string) == 0;
	else {
		ok = 0;
		for (int i = 0; i < expected->count; i++)
			if (expected->items[i].type == ValueString && strcmp(text, expected->items[i].string) == 0)
				ok = 1;
	}
	snprintf(detail, sizeof(detail), "written back as \"%s\"", text);
	count(tally, ok, file, selector, detail);
	free(text);
	W_FreeCSSSelectorList(list);
}

/* the suite's calls of css/selectors/parsing (args NULL: only whether name is one) */
static int selectorCall(void *context, const char *name, const Value *args, int n)
{
	static const char names[][32] = {
		"test_valid_selector", "test_valid_forgiving_selector", "test_invalid_selector", "assert_invalid_selector",
		"assert_selector_serializes_to", "assert_valid", "assert_true", "assert_false",
	};
	ParsingFile *file = context;
	Tally *tally = file->tally;
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]) && strcmp(names[i], name) != 0; i++)
		;
	if (i == sizeof(names) / sizeof(names[0]))
		return 0;
	if (args == NULL)
		return 1;
	if ((strcmp(name, "test_valid_selector") == 0 || strcmp(name, "test_valid_forgiving_selector") == 0) && n >= 1 &&
	    args[0].type == ValueString) {
		checkSelector(tally, file->name, args[0].string, 1, n >= 2 ? &args[1] : NULL);
	} else if ((strcmp(name, "test_invalid_selector") == 0 || strcmp(name, "assert_invalid_selector") == 0) &&
		   n >= 1 && args[0].type == ValueString) {
		checkSelector(tally, file->name, args[0].string, 0, NULL);
	} else if (strcmp(name, "assert_selector_serializes_to") == 0 && n >= 2 && args[0].type == ValueString) {
		checkSelector(tally, file->name, args[0].string, 1, &args[1]);
	} else if (strcmp(name, "assert_valid") == 0 && n >= 3 && args[1].type == ValueString) {
		/* parse-is-where.html: the pattern's "{}" as :is and as :where */
		static const char pseudos[][8] = { ":is", ":where" };

		for (int k = 0; k < 2; k++) {
			Value expected = { ValueString, NULL, 0, NULL, NULL, 0 };
			const char *pattern = args[1].string;
			char selector[1024], *mark;
			const char *expectedPattern = args[2].type == ValueString ? args[2].string : pattern;

			if ((mark = strstr(pattern, "{}")) == NULL)
				continue;
			snprintf(selector, sizeof(selector), "%.*s%s%s", (int)(mark - pattern), pattern, pseudos[k],
				 mark + 2);
			mark = strstr(expectedPattern, "{}");
			expected.string = malloc(strlen(expectedPattern) + 8);
			sprintf(expected.string, "%.*s%s%s", (int)(mark - expectedPattern), expectedPattern, pseudos[k],
				mark + 2);
			checkSelector(tally, file->name, selector, 1, &expected);
			free(expected.string);
		}
	} else if ((strcmp(name, "assert_true") == 0 || strcmp(name, "assert_false") == 0) && n >= 1 &&
		   args[0].type == ValueBool) {
		int want = strcmp(name, "assert_true") == 0;

		count(tally, (int)args[0].number == want, file->name, "document.documentElement.matches()",
		      want ? "should match" : "should not match");
	}
	return 1;
}

static void testParsing(void)
{
	DIR *dir = opendir(TESTS_DIRECTORY "/parsing");
	struct dirent *e;
	Tally tally = { 0 };
	int files = 0;

	CHECK(dir != NULL);
	if (dir == NULL)
		return;
	while ((e = readdir(dir)) != NULL) {
		char path[1024], *html, *script;
		size_t length;
		W_DomNode *document;
		Tokens tokens = { 0 };
		ParsingFile file = { &tally, e->d_name, NULL };
		JsRunner run = { selectorCall, documentMatches, &file, { { 0 }, { { 0 } }, 0 }, { { 0 } }, 0 };

		if (strstr(e->d_name, ".html") == NULL)
			continue;
		snprintf(path, sizeof(path), "%s/parsing/%s", TESTS_DIRECTORY, e->d_name);
		if ((html = readFile(path, &length)) == NULL)
			continue;
		files++;
		document = W_ParseHTML(html, length, 1);
		script = scriptsOf(document);
		tokenize(script, strlen(script), &tokens);
		file.document = document;
		runCalls(&run, &tokens, 0, tokens.count - 1);
		freeRunner(&run);
		freeTokens(&tokens);
		free(script);
		free(html);
		W_FreeDomNode(document);
	}
	closedir(dir);
	printf("  WPT css/selectors/parsing: %d files, %d cases, %d right\n", files, tally.cases, tally.passed);
	CHECK(tally.cases > 0);
	CHECK_INT(tally.passed, tally.cases);
}

/* ------------------------------------------------------------------ */
/* dom/nodes: the Selectors API suite                                 */
/* ------------------------------------------------------------------ */

static W_DomNode *nextNode(W_DomNode *n, W_DomNode *root)
{
	if (n->first)
		return n->first;
	while (n && n != root) {
		if (n->next)
			return n->next;
		n = n->parent;
	}
	return NULL;
}

static W_DomNode *elementByID(W_DomNode *root, const char *id)
{
	for (W_DomNode *n = root; n; n = nextNode(n, root)) {
		const char *value;

		if (n->type == W_DomElement && (value = W_DomAttributeValue(n, "id")) && strcmp(value, id) == 0)
			return n;
	}
	return NULL;
}

static W_DomNode *newDiv(const char *namespaceURI, const char *id)
{
	W_DomNode *div = namespaceURI == (const char *)-1 ? W_NewDomElement("div", W_DomNamespaceHTML)
							  : W_NewDomElementNS("div", namespaceURI);

	W_DomSetAttribute(div, "id", id);
	return div;
}

/* ParentNode-querySelector-All.js's setupSpecialElements() */
static void setupSpecialElements(W_DomNode *document, W_DomNode *parent)
{
	static const char groups[][16] = { "any-namespace", "no-namespace" };

	W_DomAppend(parent, W_NewDomElement("null", W_DomNamespaceHTML));
	W_DomAppend(parent, W_NewDomElement("undefined", W_DomNamespaceHTML));
	for (int g = 0; g < 2; g++) {
		W_DomNode *group = newDiv((const char *)-1, groups[g]);
		char id[64];

		snprintf(id, sizeof(id), "%s-div1", groups[g]);
		W_DomAppend(group, newDiv((const char *)-1, id));
		snprintf(id, sizeof(id), "%s-div2", groups[g]);
		W_DomAppend(group, newDiv(W_DOM_HTML_NAMESPACE, id));
		snprintf(id, sizeof(id), "%s-div3", groups[g]);
		W_DomAppend(group, newDiv("", id));
		snprintf(id, sizeof(id), "%s-div4", groups[g]);
		W_DomAppend(group, newDiv(EXAMPLE_NAMESPACE, id));
		W_DomAppend(parent, group);
	}
	W_DomAddAttributeNS(elementByID(document, "attr-presence-i1"), "title", "", EXAMPLE_NAMESPACE);
}

static int excluded(const Value *test, const char *context, const char *docType)
{
	const Value *exclude = objectField(test, "exclude");

	for (int i = 0; exclude && i < exclude->count; i++)
		if (exclude->items[i].type == ValueString &&
		    (strcmp(exclude->items[i].string, context) == 0 || strcmp(exclude->items[i].string, docType) == 0))
			return 1;
	return 0;
}

/* runValidSelectorTest() for one context; docType "html" or "xhtml" (the document the nodes are of) */
static void runValid(Tally *tally, const Value *tests, const char *docType, const char *contextName, W_DomNode *root,
		     W_DomNode *target)
{
	for (int t = 0; t < tests->count; t++) {
		const Value *test = &tests->items[t];
		const Value *selector = objectField(test, "selector"), *expect = objectField(test, "expect");
		const Value *type = objectField(test, "testType");
		W_CSSSelectorList *list;
		W_CSSMatchContext context;
		W_DomNode **found;
		int n, ok;
		char detail[256], what[64];

		if (!selector || !expect || !type || !((long)type->number & 1) || excluded(test, contextName, docType))
			continue;
		snprintf(what, sizeof(what), "querySelectorAll in %s (%s)", contextName, docType);
		list = W_ParseCSSSelectorText(selector->string, NULL);
		if (list == NULL) {
			count(tally, 0, what, selector->string, "should parse");
			continue;
		}
		W_InitCSSMatchContext(&context, root);
		context.html = strcmp(docType, "html") == 0;	/* a copy, a fragment: of the document still */
		context.scope = root->type == W_DomElement ? root : NULL;
		context.target = target;
		W_CSSQuerySelectorAll(root, list, &context, &found, &n);
		ok = n == expect->count;
		snprintf(detail, sizeof(detail), "%d found, %d expected", n, expect->count);
		for (int k = 0; ok && k < n; k++) {
			const char *id = W_DomAttributeValue(found[k], "id");

			if (id == NULL || strcmp(id, expect->items[k].string) != 0 ||
			    W_DomAttributeValue(found[k], "data-clone")) {
				snprintf(detail, sizeof(detail), "item %d is \"%s\", expected \"%s\"", k, id ? id : "",
					 expect->items[k].string);
				ok = 0;
			}
		}
		/* querySelector: the first of them */
		if (ok && W_CSSQuerySelector(root, list, &context) != (n ? found[0] : NULL)) {
			snprintf(detail, sizeof(detail), "querySelector is not the first of querySelectorAll");
			ok = 0;
		}
		count(tally, ok, what, selector->string, detail);
		free(found);
		W_FreeCSSSelectorList(list);
	}
}

/*
 * The suite's valid selectors in the four contexts of a document, as
 * init() of ParentNode-querySelector-All.html (docType "html") or of
 * ParentNode-querySelector-All-xht.xht ("xhtml") makes them
 */
static void runDocument(Tally *tally, const Value *valid, W_DomNode *document, const char *docType)
{
	W_DomNode *root = elementByID(document, "root"), *body = elementByID(document, "body");
	W_DomNode *target = elementByID(document, "target"), *detached, *fragment, *outOfScope;

	CHECK(root && body && target);
	if (!root || !body || !target)
		return;
	setupSpecialElements(document, root);
	outOfScope = W_CloneDomNode(root, 1);
	for (W_DomNode *n = outOfScope; n; n = nextNode(n, outOfScope))
		if (n->type == W_DomElement)
			W_DomSetAttribute(n, "data-clone", "");
	detached = W_CloneDomNode(root, 1);
	fragment = W_NewDomFragment();
	W_DomAppend(fragment, W_CloneDomNode(root, 1));
	/* verifyStaticList() adds a div to each */
	W_DomAppend(body, W_NewDomElement("div", W_DomNamespaceHTML));
	W_DomAppend(detached, W_NewDomElement("div", W_DomNamespaceHTML));
	W_DomAppend(fragment, W_NewDomElement("div", W_DomNamespaceHTML));
	W_DomAppend(root, W_NewDomElement("div", W_DomNamespaceHTML));

	runValid(tally, valid, docType, "document", document, target);
	runValid(tally, valid, docType, "detached", detached, target);
	runValid(tally, valid, docType, "fragment", fragment, target);
	W_DomAppend(body, outOfScope);
	runValid(tally, valid, docType, "element", root, target);
	W_FreeDomNode(detached);
	W_FreeDomNode(fragment);
}

static void testSelectorsAPI(void)
{
	size_t length, htmlLength;
	char *js = readFile(TESTS_DIRECTORY "/selectors.js", &length);
	char *html = readFile(TESTS_DIRECTORY "/ParentNode-querySelector-All-content.html", &htmlLength);
	size_t xhtLength = 0;
	char *xht = readFile(TESTS_DIRECTORY "/ParentNode-querySelector-All-content.xht", &xhtLength);
	W_XMLParseResult result = { 0 };
	Tokens tokens = { 0 };
	Scope scope = { { 0 }, { { 0 } }, 0 };
	Reader r;
	const Value *valid, *invalid;
	W_DomNode *document;
	Tally tally = { 0 }, xhtTally;

	CHECK(js != NULL && html != NULL);
	if (js == NULL || html == NULL)
		return;
	/* the file's variables */
	tokenize(js, length, &tokens);
	r = (Reader){ &tokens, 0, &scope, NULL, NULL };
	while (at(&r, 0)->type != TokenEnd) {
		if (isIdentToken(at(&r, 0), "var") && at(&r, 1)->type == TokenIdent && isPunct(at(&r, 2), '=')) {
			char *name = strdup(at(&r, 1)->text);
			Value v;

			r.i += 3;
			readValue(&r, &v);
			bind(&scope, name, &v);
			freeValue(&v);
			free(name);
			continue;
		}
		r.i++;
	}
	valid = lookup(&scope, "validSelectors");
	invalid = lookup(&scope, "invalidSelectors");
	CHECK(valid && valid->type == ValueArray && invalid && invalid->type == ValueArray);
	if (!valid || !invalid) {
		freeScope(&scope);
		freeTokens(&tokens);
		free(js);
		free(html);
		free(xht);
		return;
	}

	for (int i = 0; i < invalid->count; i++) {
		const Value *selector = objectField(&invalid->items[i], "selector");
		W_CSSSelectorList *list = W_ParseCSSSelectorText(selector->string, NULL);

		count(&tally, list == NULL, "invalid selector", selector->string, "should not parse");
		W_FreeCSSSelectorList(list);
	}
	document = W_ParseHTML(html, htmlLength, 1);
	runDocument(&tally, valid, document, "html");
	W_FreeDomNode(document);
	printf("  WPT Selectors API (HTML): %d cases, %d right\n", tally.cases, tally.passed);
	CHECK(tally.cases > 0);
	CHECK_INT(tally.passed, tally.cases);

	/* the XHTML half: the same selectors on the document the XML parser makes of the .xht */
	xhtTally = (Tally){ 0 };
	document = xht ? W_ParseXML((const unsigned char *)xht, xhtLength, NULL, &result) : NULL;
	CHECK(document != NULL);
	if (document) {
		runDocument(&xhtTally, valid, document, "xhtml");
		W_FreeDomNode(document);
	}
	W_FreeXMLParseResult(&result);
	printf("  WPT Selectors API (XHTML): %d cases, %d right\n", xhtTally.cases, xhtTally.passed);
	CHECK(xhtTally.cases > 0);
	CHECK_INT(xhtTally.passed, xhtTally.cases);

	freeScope(&scope);
	freeTokens(&tokens);
	free(js);
	free(html);
	free(xht);
}

/* ------------------------------------------------------------------ */
/* What the suites leave out                                          */
/* ------------------------------------------------------------------ */

/* the ids of what selector matches under the document, space-separated (a static buffer) */
static const char *query(W_DomNode *document, const char *selector, const W_CSSSelectorOptions *options,
			 W_CSSMatchContext *context)
{
	static char out[1024];
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selector, options);
	W_CSSMatchContext own;
	W_DomNode **found;
	int n;

	if (list == NULL)
		return "(invalid)";
	if (context == NULL) {
		W_InitCSSMatchContext(&own, document);
		context = &own;
	}
	W_CSSQuerySelectorAll(document, list, context, &found, &n);
	out[0] = 0;
	for (int i = 0; i < n; i++) {
		const char *id = W_DomAttributeValue(found[i], "id");

		if (i)
			strcat(out, " ");
		strncat(out, id ? id : "?", sizeof(out) - strlen(out) - 2);
	}
	free(found);
	W_FreeCSSSelectorList(list);
	return out;
}

/* a document in no-quirks mode */
static W_DomNode *parse(const char *html)
{
	char *text = malloc(strlen(html) + 32);
	W_DomNode *document;

	sprintf(text, "<!DOCTYPE html>%s", html);
	document = W_ParseHTML(text, strlen(text), 1);
	free(text);
	return document;
}

static unsigned specificityOf(const char *selector)
{
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selector, NULL);
	unsigned s = list ? list->selectors[0].specificity : (unsigned)-1;

	W_FreeCSSSelectorList(list);
	return s;
}

static void testSpecificity(void)
{
	CHECK_INT(specificityOf("*"), W_CSS_SPECIFICITY(0, 0, 0));
	CHECK_INT(specificityOf("li"), W_CSS_SPECIFICITY(0, 0, 1));
	CHECK_INT(specificityOf("ul ol+li"), W_CSS_SPECIFICITY(0, 0, 3));
	CHECK_INT(specificityOf("h1 + *[rel=up]"), W_CSS_SPECIFICITY(0, 1, 1));
	CHECK_INT(specificityOf("ul ol li.red"), W_CSS_SPECIFICITY(0, 1, 3));
	CHECK_INT(specificityOf("#x34y"), W_CSS_SPECIFICITY(1, 0, 0));
	CHECK_INT(specificityOf("#s12:not(FOO)"), W_CSS_SPECIFICITY(1, 0, 1));
	CHECK_INT(specificityOf(".foo :is(.bar, #baz)"), W_CSS_SPECIFICITY(1, 1, 0));
	CHECK_INT(specificityOf(":where(#a, .b) p"), W_CSS_SPECIFICITY(0, 0, 1));
	CHECK_INT(specificityOf(":has(> #a, .b)"), W_CSS_SPECIFICITY(1, 0, 0));
	CHECK_INT(specificityOf("li:nth-child(2n+1 of .a, #b)"), W_CSS_SPECIFICITY(1, 1, 1));
	CHECK_INT(specificityOf("p::first-line"), W_CSS_SPECIFICITY(0, 0, 2));
	CHECK_INT(specificityOf("a:hover::before"), W_CSS_SPECIFICITY(0, 1, 2));
	CHECK_INT(specificityOf(":is(.a, 123)"), W_CSS_SPECIFICITY(0, 1, 0));
}

static void testCombinatorsAndStructure(void)
{
	W_DomNode *d = parse("<div id=a><p id=b><span id=c></span></p><p id=d></p>text<p id=e class='x y'></p></div>"
			     "<ul id=l><li id=l1><li id=l2 class=x><li id=l3><li id=l4 class=x><li id=l5></ul>");

	CHECK_STR(query(d, "div > p", NULL, NULL), "b d e");
	CHECK_STR(query(d, "div span", NULL, NULL), "c");
	CHECK_STR(query(d, "#b + p", NULL, NULL), "d");
	CHECK_STR(query(d, "#b ~ p", NULL, NULL), "d e");
	CHECK_STR(query(d, "p:first-child, p:last-child", NULL, NULL), "b e");
	CHECK_STR(query(d, "p:empty", NULL, NULL), "d e");
	CHECK_STR(query(d, ".y.x", NULL, NULL), "e");
	CHECK_STR(query(d, "li:nth-child(odd)", NULL, NULL), "l1 l3 l5");
	CHECK_STR(query(d, "li:nth-child(2 of .x)", NULL, NULL), "l4");
	CHECK_STR(query(d, "li:nth-last-child(-n+2)", NULL, NULL), "l4 l5");
	CHECK_STR(query(d, ":is(div, ul) > :not(p, .x)", NULL, NULL), "l1 l3 l5");
	CHECK_STR(query(d, "div:has(> p span)", NULL, NULL), "a");
	CHECK_STR(query(d, "p:has(+ p)", NULL, NULL), "b d");
	CHECK_STR(query(d, "p:has(~ .x)", NULL, NULL), "b d");
	CHECK_STR(query(d, "body :has(span)", NULL, NULL), "a b");
	CHECK_STR(query(d, "html:root > body > ul", NULL, NULL), "l");
	/* the subject leftwards, giving up early: a deep chain of descendants does not cost a walk per ancestor */
	W_FreeDomNode(d);
}

static void testDeepTrees(void)
{
	/* 20 000 nested divs and a selector whose left end matches none of them: every div matches the compounds
	 * between, so trying each way of choosing them would never end; giving up early, it is one walk up */
	enum { DEPTH = 20000 };
	W_DomNode *document = W_NewDomDocument(), *parent = document, *leaf;
	W_CSSSelectorList *list = W_ParseCSSSelectorText("span div div div div div div div div div", NULL);
	W_CSSMatchContext context;
	char text[64 * 4 + 1];
	clock_t start;
	int matches = 0;

	for (int i = 0; i < DEPTH; i++) {
		W_DomNode *div = W_NewDomElement("div", W_DomNamespaceHTML);

		W_DomAppend(parent, div);
		parent = div;
	}
	leaf = parent;
	W_InitCSSMatchContext(&context, document);
	start = clock();
	matches = W_CSSSelectorListMatches(list, leaf, &context);
	CHECK_INT(matches, 0);
	CHECK((double)(clock() - start) / CLOCKS_PER_SEC < 1.0);
	W_FreeCSSSelectorList(list);
	/* more compounds than are kept without allocating */
	text[0] = 0;
	for (int i = 0; i < 64; i++)
		strcat(text, i ? " div" : "div");
	list = W_ParseCSSSelectorText(text, NULL);
	CHECK(list != NULL && W_CSSSelectorListMatches(list, leaf, &context));
	W_FreeCSSSelectorList(list);
	W_FreeDomNode(document);
	/* selectors nested as deep as the syntax lets them be: read and matched without running out of stack */
	{
		char *deep = malloc(300 * 5 + 2), *at = deep;

		for (int i = 0; i < 300; i++, at += 4)
			memcpy(at, ":is(", 4);
		*at++ = 'a';
		for (int i = 0; i < 300; i++)
			*at++ = ')';
		*at = 0;
		W_FreeCSSSelectorList(W_ParseCSSSelectorText(deep, NULL));
		free(deep);
	}
}

static void testAttributesAndCase(void)
{
	W_DomNode *d = parse("<div id=a type=TEXT data-x=Hello lang=en-US></div><svg><rect id=r viewBox='0 0 1 1'/></svg>"
			     "<p id=p CLASS=Foo></p>");
	W_DomNode *quirks = W_ParseHTML("<p id=Q class=Bar></p>", strlen("<p id=Q class=Bar></p>"), 1);

	CHECK_STR(query(d, "[type=text]", NULL, NULL), "a");		/* an HTML attribute matched case-insensitively */
	CHECK_STR(query(d, "[type=text s]", NULL, NULL), "");
	CHECK_STR(query(d, "[data-x=hello]", NULL, NULL), "");
	CHECK_STR(query(d, "[data-x=hello i]", NULL, NULL), "a");
	CHECK_STR(query(d, "[DATA-X]", NULL, NULL), "a");		/* names of HTML elements in lowercase */
	CHECK_STR(query(d, "[viewBox]", NULL, NULL), "r");
	CHECK_STR(query(d, "[viewbox]", NULL, NULL), "");		/* SVG keeps its case */
	CHECK_STR(query(d, "RECT", NULL, NULL), "");
	CHECK_STR(query(d, "rect, DIV", NULL, NULL), "a r");
	CHECK_STR(query(d, ".foo", NULL, NULL), "");
	CHECK_STR(query(d, "[lang|=en]", NULL, NULL), "a");
	CHECK_STR(query(quirks, ".bar#q", NULL, NULL), "Q");		/* quirks: classes and ids */
	W_FreeDomNode(d);
	W_FreeDomNode(quirks);
}

static void testNamespacesAndNesting(void)
{
	W_DomNode *d = parse("<div id=h><svg id=s><g id=g></g></svg></div>");
	W_CSSSelectorList *parent;
	W_CSSNamespacePrefix prefixes[] = { { "svg", W_DOM_SVG_NAMESPACE }, { "h", W_DOM_HTML_NAMESPACE } };
	W_CSSSelectorOptions o = { NULL, prefixes, 2, NULL, 0, 0 };
	W_CSSSelectorList *list;
	char *text;

	CHECK_STR(query(d, "svg|*", &o, NULL), "s g");
	CHECK_STR(query(d, "h|div svg|g", &o, NULL), "g");
	CHECK_STR(query(d, "math|*", &o, NULL), "(invalid)");
	o.defaultNamespace = W_DOM_SVG_NAMESPACE;
	CHECK_STR(query(d, "*", &o, NULL), "s g");
	CHECK_STR(query(d, "*|*", &o, NULL), "? ? ? h s g");	/* html, head, body: no ids */
	list = W_ParseCSSSelectorText("*|div > [svg|x]", &o);
	text = list ? W_CSSSelectorListText(list) : NULL;
	CHECK_STR(text, "*|div > [svg|x]");
	free(text);
	W_FreeCSSSelectorList(list);

	/* nesting: "&" is the parent rule's selectors; a selector without it is relative to them */
	parent = W_ParseCSSSelectorText("div", NULL);
	o = (W_CSSSelectorOptions){ NULL, NULL, 0, parent, 1, 0 };
	CHECK_STR(query(d, "> svg", &o, NULL), "s");
	CHECK_STR(query(d, "g", &o, NULL), "g");
	CHECK_STR(query(d, "svg &", &o, NULL), "");
	list = W_ParseCSSSelectorText("> svg, g, .a &", &o);
	text = list ? W_CSSSelectorListText(list) : NULL;
	CHECK_STR(text, "& > svg, & g, .a &");
	CHECK(list && list->selectors[1].specificity == W_CSS_SPECIFICITY(0, 0, 2));
	free(text);
	W_FreeCSSSelectorList(list);
	W_FreeCSSSelectorList(parent);
	W_FreeDomNode(d);
}

static void testLanguageAndDirection(void)
{
	W_CSSMatchContext context;
	W_DomNode *d = parse("<meta http-equiv=content-language content=' pt-BR'>"
			     "<p id=a></p><p id=b lang=de-Latn-DE></p><p id=c lang=de-DE-x-goethe></p>"
			     "<p id=d lang=zh-Hant-TW></p><svg><g id=e xml:lang=fr></g></svg>"
			     "<div dir=rtl><p id=f></p><p id=g dir=auto>abc</p></div>"
			     "<p id=h dir=auto>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d</p><bdi id=i>\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85</bdi>"
			     "<input id=j dir=auto value='\xd7\xa9'><input id=k type=tel>");

	CHECK_STR(query(d, "p:lang(pt)", NULL, NULL), "a f g h");	/* the document's language */
	CHECK_STR(query(d, ":lang(de-DE)", NULL, NULL), "b c");
	CHECK_STR(query(d, ":lang(\"*-DE\")", NULL, NULL), "b c");
	CHECK_STR(query(d, ":lang(zh-TW)", NULL, NULL), "d");
	CHECK_STR(query(d, ":lang(fr)", NULL, NULL), "e");
	/* the auto directionality by the platform's bidi classes */
	W_InitCSSMatchContext(&context, d);
	context.platform = &bidiPlatform;
	CHECK_STR(query(d, "[id]:dir(rtl)", NULL, &context), "f h i j");
	CHECK_STR(query(d, "p:dir(ltr)", NULL, &context), "a b c d g");
	CHECK_STR(query(d, "input:dir(ltr)", NULL, &context), "k");
	/* without a platform no character is strong: dir=auto is ltr, dir=rtl still inherited */
	CHECK_STR(query(d, "[id]:dir(rtl)", NULL, NULL), "f");
	CHECK_STR(query(d, "p:dir(ltr)", NULL, NULL), "a b c d g h");
	W_FreeDomNode(d);
}

static int pageState(void *data, const W_DomNode *element, W_CSSPseudoClass pseudo)
{
	const char *visited = data, *href = W_DomAttributeValue(element, "href");

	if (pseudo == W_CSSPseudoVisited)
		return href && strcmp(href, visited) == 0;
	if (pseudo == W_CSSPseudoInvalid)
		return W_DomAttributeValue(element, "required") != NULL;
	return -1;
}

static void testFormsAndState(void)
{
	W_DomNode *d = parse("<form id=f><fieldset id=fs disabled><legend><input id=a></legend><input id=b></fieldset>"
			     "<input id=c type=radio name=r><input id=d type=radio name=r>"
			     "<input id=e type=radio name=s checked><input id=g placeholder=x><input id=h readonly>"
			     "<textarea id=i required></textarea><button id=j>go</button><button id=k>again</button>"
			     "<select id=l><option id=m>1<option id=n disabled>2</select>"
			     "<select id=o><option id=p disabled>1<option id=q>2<option id=r2 selected>3</select>"
			     "<progress id=s></progress></form><div id=t contenteditable><span id=u></span></div>"
			     "<a id=v href=x>x</a><a id=w href=y>y</a><x-foo id=y></x-foo><details id=z open></details>"
			     "<h2 id=h2></h2>");
	W_CSSMatchContext context;

	CHECK_STR(query(d, "input:disabled", NULL, NULL), "b");
	CHECK_STR(query(d, "fieldset:enabled", NULL, NULL), "");
	CHECK_STR(query(d, ":indeterminate", NULL, NULL), "c d s");
	CHECK_STR(query(d, ":checked", NULL, NULL), "e m r2");
	CHECK_STR(query(d, ":default", NULL, NULL), "e j r2");
	CHECK_STR(query(d, ":placeholder-shown", NULL, NULL), "g");
	CHECK_STR(query(d, "input:read-write, textarea:read-write", NULL, NULL), "a g i");
	CHECK_STR(query(d, "#f :read-only:is(input)", NULL, NULL), "b c d e h");
	CHECK_STR(query(d, "div :read-write", NULL, NULL), "u");
	CHECK_STR(query(d, ":required", NULL, NULL), "i");
	CHECK_STR(query(d, ":defined:is(x-foo, details)", NULL, NULL), "z");
	CHECK_STR(query(d, ":open", NULL, NULL), "z");
	CHECK_STR(query(d, ":heading(2, 3), :heading(1)", NULL, NULL), "h2");
	CHECK_STR(query(d, ":link", NULL, NULL), "v w");

	/* what the page says: visited links, validity, hovering, focus */
	W_InitCSSMatchContext(&context, d);
	context.state = pageState;
	context.data = "y";
	context.hover = elementByID(d, "u");
	context.focus = elementByID(d, "a");
	context.focusVisible = 1;
	CHECK_STR(query(d, ":visited", NULL, &context), "w");
	CHECK_STR(query(d, ":link", NULL, &context), "v");
	CHECK_STR(query(d, ":invalid", NULL, &context), "i");
	CHECK_STR(query(d, "div:hover, span:hover", NULL, &context), "t u");
	CHECK_STR(query(d, ":focus, :focus-visible", NULL, &context), "a");
	CHECK_STR(query(d, "fieldset:focus-within", NULL, &context), "fs");
	W_FreeDomNode(d);
}

static void testPseudoElements(void)
{
	W_DomNode *d = parse("<p id=a></p>");
	W_CSSSelectorList *list = W_ParseCSSSelectorText("p::before, p:after, p::part(x), p", NULL);
	W_CSSMatchContext context;
	W_DomNode *p;

	CHECK(list != NULL);
	if (list == NULL) {
		W_FreeDomNode(d);
		return;
	}
	W_InitCSSMatchContext(&context, d);
	p = W_CSSQuerySelector(d, list, &context);
	CHECK_INT(W_CSSSelectorPseudoElement(&list->selectors[0]), W_CSSPseudoBefore);
	CHECK_INT(W_CSSSelectorPseudoElement(&list->selectors[1]), W_CSSPseudoAfter);
	CHECK_INT(W_CSSSelectorPseudoElement(&list->selectors[3]), W_CSSNoPseudoElement);
	CHECK(p != NULL);
	CHECK(W_CSSSelectorMatches(&list->selectors[0], p, &context));
	CHECK(!W_CSSSelectorMatches(&list->selectors[2], p, &context));	/* no shadow trees */
	W_FreeCSSSelectorList(list);
	W_FreeDomNode(d);
}

/* written back and read again, the same: also where the end of the input closed what a forgiven item opened */
static void testRoundTrip(void)
{
	static const char cases[][2][48] = {
		{ ":is(1 'a", ":is(1 'a')" },
		{ ":is(:foo(a", ":is(:foo(a))" },
		{ ":where(1 [x", ":where(1 [x])" },
		{ ":is(1 a\\", ":is(1 a\xef\xbf\xbd)" },
		{ "\\af ter", "\\\xc2\xafter" },
		{ "[a=b\\ c]", "[a=\"b c\"]" },
		{ ":lang(\"\")", ":lang(\"\")" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		W_CSSSelectorList *list = W_ParseCSSSelectorText(cases[i][0], NULL), *again;
		char *text = list ? W_CSSSelectorListText(list) : NULL, *text2;

		CHECK_STR(text, cases[i][1]);
		again = text ? W_ParseCSSSelectorText(text, NULL) : NULL;
		text2 = again ? W_CSSSelectorListText(again) : NULL;
		CHECK_STR(text2, cases[i][1]);
		free(text);
		free(text2);
		W_FreeCSSSelectorList(list);
		W_FreeCSSSelectorList(again);
	}
}

int main(void)
{
	RUN(testRoundTrip);
	RUN(testSelectorsAPI);
	RUN(testParsing);
	RUN(testSpecificity);
	RUN(testCombinatorsAndStructure);
	RUN(testAttributesAndCase);
	RUN(testNamespacesAndNesting);
	RUN(testLanguageAndDirection);
	RUN(testFormsAndState);
	RUN(testPseudoElements);
	RUN(testDeepTrees);
	return testsDone();
}
