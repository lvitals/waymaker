/*
 * test_xmlparser.c -- the XML parser (xmlparser.c) against the W3C XML
 * Conformance Test Suite
 *
 * tests/data/xmlconf holds the parts of the suite (xmlts20130923) under
 * the W3C Software License (tests/data/xmlconf/LICENSE.md: Sun, OASIS/NIST,
 * IBM, Edinburgh; not James Clark's xmltest, whose terms do not let a part
 * of it be given). Its catalog, xmlconf.xml, is read by the parser
 * itself, external entities and all (none may be left out); each test
 * of XML 1.0 Fifth Edition and Namespaces 1.0 is then parsed, its
 * external entities read from the files beside it:
 *
 *   not-wf    must be refused
 *   valid     must be read (the parser does not validate, so the
 *   invalid   invalid ones too)
 *   error     either (a processor may report the error or not)
 *
 * Where a test gives the output expected, the tree is written in James
 * Clark's canonical form (the second one, with the notations, when the
 * document declares some) and compared. Tests of XML 1.1, of Namespaces
 * 1.1 and of the editions before the fifth (whose names were narrower)
 * are left out.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "xmlparserP.h"

#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTS_DIRECTORY "tests/data/xmlconf"
#define SHOWN_FAILURES 20
#define MAX_NOTATIONS 64

typedef struct {
	char *s;
	size_t n, capacity;
} Text;

static void add(Text *t, const char *s, size_t n)
{
	if (t->n + n + 1 > t->capacity) {
		t->capacity = t->capacity ? t->capacity * 2 : 256;
		while (t->n + n + 1 > t->capacity)
			t->capacity *= 2;
		t->s = realloc(t->s, t->capacity);
	}
	memcpy(t->s + t->n, s, n);
	t->n += n;
	t->s[t->n] = 0;
}

static void addString(Text *t, const char *s)
{
	add(t, s, strlen(s));
}

static unsigned char *readFile(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *b;
	long n;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = wmalloc((size_t)n + 1);
	if (fread(b, 1, (size_t)n, f) != (size_t)n) {
		wfree(b);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*size = (size_t)n;
	return b;
}

/* reference resolved against base (paths only: the suite's references are relative) */
static char *resolve(const char *base, const char *reference)
{
	const char *slash;
	char *s;

	if (reference[0] == '/' || base == NULL || (slash = strrchr(base, '/')) == NULL)
		return wstrdup(reference);
	s = wmalloc((size_t)(slash - base) + strlen(reference) + 2);
	memcpy(s, base, (size_t)(slash - base) + 1);
	strcpy(s + (slash - base) + 1, reference);
	return s;
}

static unsigned char *load(void *context, const char *publicId, const char *systemId, const char *base,
			   size_t *size, char **uri)
{
	char *path = resolve(base, systemId);
	unsigned char *b;

	(void)context;
	(void)publicId;
	b = readFile(path, size);
	if (b == NULL) {
		wfree(path);
		return NULL;
	}
	*uri = path;
	return b;
}

/* ------------------------------------------------------------------ */
/* Canonical XML (James Clark's)                                      */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name, *publicId, *systemId;
} Notation;

typedef struct {
	Notation notations[MAX_NOTATIONS];
	int count;
	Text instructions;	/* the DTD's processing instructions, written */
} Notations;

static void notation(void *context, const char *name, const char *publicId, const char *systemId)
{
	Notations *n = context;

	if (n->count == MAX_NOTATIONS)
		return;
	n->notations[n->count].name = wstrdup(name);
	n->notations[n->count].publicId = publicId ? wstrdup(publicId) : NULL;
	n->notations[n->count].systemId = systemId ? wstrdup(systemId) : NULL;
	n->count++;
}

static void dtdInstruction(void *context, const char *target, const char *data)
{
	Notations *n = context;

	addString(&n->instructions, "<?");
	addString(&n->instructions, target);
	addString(&n->instructions, " ");
	addString(&n->instructions, data);
	addString(&n->instructions, "?>");
}

static int compareNotations(const void *a, const void *b)
{
	return strcmp(((const Notation *)a)->name, ((const Notation *)b)->name);
}

static void escaped(Text *t, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		switch (s[i]) {
		case '&': addString(t, "&amp;"); break;
		case '<': addString(t, "&lt;"); break;
		case '>': addString(t, "&gt;"); break;
		case '"': addString(t, "&quot;"); break;
		case '\t': addString(t, "&#9;"); break;
		case '\n': addString(t, "&#10;"); break;
		case '\r': addString(t, "&#13;"); break;
		default: add(t, s + i, 1);
		}
	}
}

static void qualifiedName(Text *t, const char *prefix, const char *name)
{
	if (prefix) {
		addString(t, prefix);
		addString(t, ":");
	}
	addString(t, name);
}

static char *attributeName(const W_DomAttribute *a)
{
	Text t = { 0 };

	qualifiedName(&t, a->prefix, a->name);
	return t.s;
}

static int compareStrings(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* the second canonical form: the notations declared, in a DOCTYPE where the document's stands */
static void canonicalNotations(Text *t, const char *root, Notations *notations)
{
	qsort(notations->notations, (size_t)notations->count, sizeof(Notation), compareNotations);
	addString(t, "<!DOCTYPE ");
	addString(t, root);
	addString(t, " [\n");
	for (int i = 0; i < notations->count; i++) {
		Notation *n = &notations->notations[i];

		addString(t, "<!NOTATION ");
		addString(t, n->name);
		if (n->publicId) {
			addString(t, " PUBLIC '");
			addString(t, n->publicId);
			addString(t, "'");
			if (n->systemId) {
				addString(t, " '");
				addString(t, n->systemId);
				addString(t, "'");
			}
		} else {
			addString(t, " SYSTEM '");
			addString(t, n->systemId);
			addString(t, "'");
		}
		addString(t, ">\n");
	}
	addString(t, "]>\n");
}

static void canonical(Text *t, const W_DomNode *node, Notations *notations)
{
	for (const W_DomNode *n = node->first; n; n = n->next) {
		switch (n->type) {
		case W_DomElement: {
			char **names = malloc(sizeof(char *) * (size_t)(n->attributeCount + 1));
			const W_DomNode *children = n->content ? n->content : n;

			addString(t, "<");
			qualifiedName(t, n->prefix, n->name);
			for (int i = 0; i < n->attributeCount; i++)
				names[i] = attributeName(&n->attributes[i]);
			qsort(names, (size_t)n->attributeCount, sizeof(char *), compareStrings);
			for (int i = 0; i < n->attributeCount; i++) {
				for (int k = 0; k < n->attributeCount; k++) {
					char *name = attributeName(&n->attributes[k]);

					if (strcmp(name, names[i]) == 0) {
						addString(t, " ");
						addString(t, name);
						addString(t, "=\"");
						escaped(t, n->attributes[k].value, strlen(n->attributes[k].value));
						addString(t, "\"");
						wfree(name);
						break;
					}
					wfree(name);
				}
				wfree(names[i]);
			}
			free(names);
			addString(t, ">");
			canonical(t, children, NULL);
			addString(t, "</");
			qualifiedName(t, n->prefix, n->name);
			addString(t, ">");
			break;
		}
		case W_DomText:
			escaped(t, n->data, n->length);
			break;
		case W_DomProcessingInstruction:
			addString(t, "<?");
			addString(t, n->name);
			addString(t, " ");
			add(t, n->data, n->length);
			addString(t, "?>");
			break;
		case W_DomDocumentType:
			if (notations && notations->instructions.s)
				addString(t, notations->instructions.s);
			if (notations && notations->count)
				canonicalNotations(t, n->name, notations);
			break;
		default:
			break;
		}
	}
}


static void freeNotations(Notations *n)
{
	for (int i = 0; i < n->count; i++) {
		wfree(n->notations[i].name);
		wfree(n->notations[i].publicId);
		wfree(n->notations[i].systemId);
	}
	free(n->instructions.s);
	n->count = 0;
}

/* ------------------------------------------------------------------ */
/* The suite                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	int run, passed, outputs, outputsPassed, skipped, shown;
} Counts;

static const char *attribute(const W_DomNode *e, const char *name)
{
	return W_DomAttributeValue(e, name);
}

static const char *xmlBase(const W_DomNode *e)
{
	for (int i = 0; i < e->attributeCount; i++)
		if (e->attributes[i].ns == W_DomAttributeXML && strcmp(e->attributes[i].name, "base") == 0)
			return e->attributes[i].value;
	return NULL;
}

static int applies(const W_DomNode *test)
{
	const char *version = attribute(test, "VERSION"), *recommendation = attribute(test, "RECOMMENDATION");
	const char *edition = attribute(test, "EDITION");

	if (version && strcmp(version, "1.0") != 0)
		return 0;
	if (recommendation && (strcmp(recommendation, "XML1.1") == 0 || strcmp(recommendation, "NS1.1") == 0))
		return 0;
	if (edition && strchr(edition, '5') == NULL)
		return 0;
	return 1;
}

static void runTest(const W_DomNode *test, const char *base, Counts *c)
{
	const char *type = attribute(test, "TYPE"), *id = attribute(test, "ID"), *namespace = attribute(test, "NAMESPACE");
	const char *output = attribute(test, "OUTPUT");
	char *path = resolve(base, attribute(test, "URI"));
	Notations notations = { .count = 0 };
	W_XMLParseOptions options = { .context = &notations, .load = load, .notation = notation,
				      .processingInstruction = dtdInstruction, .uri = path };
	W_XMLParseResult result;
	W_DomNode *doc;
	unsigned char *bytes;
	size_t size;
	int ok;

	if (!applies(test) || strcmp(type, "error") == 0) {
		c->skipped++;
		wfree(path);
		return;
	}
	options.noNamespaces = namespace && strcmp(namespace, "no") == 0;
	bytes = readFile(path, &size);
	if (bytes == NULL) {
		fprintf(stderr, "  %s: cannot read %s\n", id, path);
		c->run++;
		wfree(path);
		return;
	}
	doc = W_ParseXML(bytes, size, &options, &result);
	c->run++;
	ok = strcmp(type, "not-wf") == 0 ? doc == NULL : doc != NULL;
	if (ok)
		c->passed++;
	else if (c->shown++ < SHOWN_FAILURES)
		fprintf(stderr, "  %s (%s): %s %s:%d:%d\n", id, type, result.error ? result.error : "read",
			result.errorURI ? result.errorURI : path, result.line, result.column);
	if (doc && output) {
		char *expectedPath = resolve(base, output);
		unsigned char *expected = readFile(expectedPath, &size);
		char *got;
		Text t = { 0 };

		addString(&t, "");
		canonical(&t, doc, &notations);
		got = t.s;

		c->outputs++;
		if (expected && strlen(got) == size && memcmp(got, expected, size) == 0)
			c->outputsPassed++;
		else if (c->shown++ < SHOWN_FAILURES)
			fprintf(stderr, "  %s: output\n    got:      %s\n    expected: %.*s\n", id, got,
				expected ? (int)size : 0, expected ? (const char *)expected : "");
		free(got);
		wfree(expected);
		wfree(expectedPath);
	}
	freeNotations(&notations);
	W_FreeDomNode(doc);
	W_FreeXMLParseResult(&result);
	wfree(bytes);
	wfree(path);
}

/* the tests under node, with base the URI their references are relative to */
static void runTests(const W_DomNode *node, const char *base, Counts *c)
{
	for (const W_DomNode *n = node->first; n; n = n->next) {
		if (n->type != W_DomElement)
			continue;
		if (strcmp(n->name, "TEST") == 0) {
			runTest(n, base, c);
		} else {
			const char *b = xmlBase(n);
			char *inner = b ? resolve(base, b) : wstrdup(base);

			if (b && inner[strlen(inner) - 1] == '/') {
				/* a directory: references go under it */
				char *withName = wmalloc(strlen(inner) + 2);

				sprintf(withName, "%sx", inner);
				wfree(inner);
				inner = withName;
			}
			runTests(n, inner, c);
			wfree(inner);
		}
	}
}

static W_DomNode *parse(const char *text, W_XMLParseResult *result)
{
	return W_ParseXML((const unsigned char *)text, strlen(text), NULL, result);
}

static const W_DomNode *rootOf(const W_DomNode *doc)
{
	for (const W_DomNode *n = doc->first; n; n = n->next)
		if (n->type == W_DomElement)
			return n;
	return NULL;
}

/* XHTML: its elements in the HTML namespace, other vocabularies in theirs, prefixes kept; the HTML entities known by
 * the public identifier, without the DTD; a template's children in its contents */
static void testXHTML(void)
{
	W_XMLParseResult r;
	W_DomNode *doc = parse("<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" "
			       "\"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n"
			       "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:xl=\"http://www.w3.org/1999/xlink\">"
			       "<body>a&nbsp;b&eacute;<svg xmlns=\"http://www.w3.org/2000/svg\"><a xl:href=\"#x\"/></svg>"
			       "<template><p>t</p></template></body></html>", &r);
	const W_DomNode *html, *body, *svg, *template;

	CHECK(doc != NULL);
	if (doc == NULL) {
		W_FreeXMLParseResult(&r);
		return;
	}
	CHECK(doc->xml);
	CHECK_INT(r.skippedEntities, 0);
	html = rootOf(doc);
	CHECK(html && html->ns == W_DomNamespaceHTML && strcmp(html->name, "html") == 0);
	body = html ? html->first : NULL;
	CHECK(body && body->first && body->first->type == W_DomText);
	if (body && body->first)
		CHECK_STR(body->first->data, "a\xc2\xa0" "b\xc3\xa9");
	svg = body && body->first ? body->first->next : NULL;
	CHECK(svg && svg->ns == W_DomNamespaceSVG && svg->prefix == NULL);
	if (svg && svg->first) {
		const W_DomAttribute *a = &svg->first->attributes[0];

		CHECK(svg->first->ns == W_DomNamespaceSVG);
		CHECK(a->ns == W_DomAttributeXLink && strcmp(a->name, "href") == 0 && a->prefix && strcmp(a->prefix, "xl") == 0);
	}
	template = svg ? svg->next : NULL;
	CHECK(template && template->content && template->first == NULL && template->content->first != NULL);
	W_FreeDomNode(doc);
	W_FreeXMLParseResult(&r);
}

/* the first error ends the parsing: no tree, the code and where it is */
static void testErrors(void)
{
	W_XMLParseResult r;

	CHECK(parse("<a>\n  <b></c>\n</a>", &r) == NULL);
	CHECK_STR(r.error, "mismatched-end-tag");
	CHECK_INT(r.line, 2);
	W_FreeXMLParseResult(&r);
	CHECK(parse("<a x='1' x='2'/>", &r) == NULL);
	CHECK_STR(r.error, "duplicate-attribute");
	W_FreeXMLParseResult(&r);
	CHECK(parse("<a:b/>", &r) == NULL);
	CHECK_STR(r.error, "unbound-prefix");
	W_FreeXMLParseResult(&r);
	CHECK(parse("<a/><b/>", &r) == NULL);
	CHECK_STR(r.error, "content-after-root");
	W_FreeXMLParseResult(&r);
}

/* hostile files: entities that grow without end are refused; a tree of any depth is read without recursion */
static void testLimits(void)
{
	W_XMLParseResult r;
	char *text;
	size_t n = 0;
	int depth = 200000;
	W_DomNode *doc;

	CHECK(parse("<!DOCTYPE a [<!ENTITY a \"aaaaaaaaaa\"><!ENTITY b \"&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;\">"
		    "<!ENTITY c \"&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;\"><!ENTITY d \"&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;\">"
		    "<!ENTITY e \"&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;\"><!ENTITY f \"&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;\">"
		    "<!ENTITY g \"&f;&f;&f;&f;&f;&f;&f;&f;&f;&f;\"><!ENTITY h \"&g;&g;&g;&g;&g;&g;&g;&g;&g;&g;\">]>"
		    "<a>&h;</a>", &r) == NULL);
	CHECK_STR(r.error, "entity-expansion-limit");
	W_FreeXMLParseResult(&r);
	CHECK(parse("<!DOCTYPE a [<!ENTITY a \"&b;\"><!ENTITY b \"&a;\">]><a>&a;</a>", &r) == NULL);
	CHECK_STR(r.error, "recursive-entity");
	W_FreeXMLParseResult(&r);

	text = malloc((size_t)depth * 7 + 1);
	for (int i = 0; i < depth; i++)
		n += (size_t)sprintf(text + n, "<a>");
	for (int i = 0; i < depth; i++)
		n += (size_t)sprintf(text + n, "</a>");
	doc = parse(text, &r);
	CHECK(doc != NULL);
	W_FreeDomNode(doc);
	W_FreeXMLParseResult(&r);
	free(text);
}

static void testConformance(void)
{
	const char *catalog = TESTS_DIRECTORY "/xmlconf.xml";
	W_XMLParseOptions options = { .load = load, .uri = catalog };
	W_XMLParseResult result;
	unsigned char *bytes;
	size_t size;
	W_DomNode *doc;
	Counts c = { 0 };

	bytes = readFile(catalog, &size);
	CHECK(bytes != NULL);
	if (bytes == NULL)
		return;
	doc = W_ParseXML(bytes, size, &options, &result);
	if (doc == NULL)
		fprintf(stderr, "  catalog: %s %s:%d:%d\n", result.error, result.errorURI ? result.errorURI : catalog,
			result.line, result.column);
	CHECK(doc != NULL);
	CHECK_INT(result.skippedEntities, 0);	/* every part of the catalog read */
	if (doc) {
		runTests(doc, catalog, &c);
		printf("  xmlconf: %d/%d documents, %d/%d outputs, %d left out\n", c.passed, c.run, c.outputsPassed,
		       c.outputs, c.skipped);
		CHECK(c.run > 0);
		CHECK_INT(c.passed, c.run);
		CHECK_INT(c.outputsPassed, c.outputs);
	}
	W_FreeDomNode(doc);
	W_FreeXMLParseResult(&result);
	wfree(bytes);
}

int main(void)
{
	RUN(testXHTML);
	RUN(testErrors);
	RUN(testLimits);
	RUN(testConformance);
	return testsDone();
}
