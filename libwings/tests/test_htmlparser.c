/*
 * test_htmlparser.c -- the HTML tree construction (htmlparser.c) against the
 * tree construction tests of web-platform-tests
 *
 * tests/data/wpt-html-parsing holds the .dat files of WPT's
 * html/syntax/parsing/resources (3-Clause BSD licence:
 * tests/data/wpt-html-parsing/LICENSE.md), html5lib's format: the input
 * (#data), the context of a fragment (#document-fragment), the scripting
 * flag (#script-on, #script-off) and the tree expected (#document), one
 * node a line. The tree parsed is written the same way and compared; the
 * parse errors are not (their names there are html5lib's, not the
 * standard's).
 *
 * Two groups are counted apart, outside what the parser does: the
 * scripted_*.dat files, whose trees depend on scripts run while parsing
 * (no script engine yet), and the cases with <selectedcontent>, whose
 * contents are the select's selected option copied by the DOM's select
 * (forms, not tree construction).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "htmlP.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTS_DIRECTORY "tests/data/wpt-html-parsing"
#define SHOWN_FAILURES 10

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

static void line(Text *t, int indent)
{
	addString(t, "| ");
	for (int i = 0; i < indent; i++)
		add(t, " ", 1);
}

static const char *attributePrefix(W_DomAttributeNamespace ns)
{
	switch (ns) {
	case W_DomAttributeXLink:
		return "xlink ";
	case W_DomAttributeXML:
		return "xml ";
	case W_DomAttributeXMLNS:
		return "xmlns ";
	default:
		return "";
	}
}

typedef struct {
	char *name;
	const char *value;
} Shown;

static int compareShown(const void *a, const void *b)
{
	return strcmp(((const Shown *)a)->name, ((const Shown *)b)->name);
}

static void dump(Text *t, const W_DomNode *parent, int indent)
{
	for (const W_DomNode *n = parent->first; n; n = n->next) {
		line(t, indent);
		switch (n->type) {
		case W_DomDocumentType:
			addString(t, "<!DOCTYPE ");
			addString(t, n->name);
			if (*n->publicId || *n->systemId) {
				addString(t, " \"");
				addString(t, n->publicId);
				addString(t, "\" \"");
				addString(t, n->systemId);
				addString(t, "\"");
			}
			addString(t, ">\n");
			break;
		case W_DomText:
			addString(t, "\"");
			add(t, n->data, n->length);
			addString(t, "\"\n");
			break;
		case W_DomComment:
			addString(t, "<!-- ");
			add(t, n->data, n->length);
			addString(t, " -->\n");
			break;
		case W_DomProcessingInstruction:
			addString(t, "<?");
			addString(t, n->name);
			addString(t, " ");
			add(t, n->data, n->length);
			addString(t, "?>\n");
			break;
		case W_DomElement: {
			Shown *shown = malloc(sizeof(Shown) * (size_t)(n->attributeCount + 1));

			addString(t, "<");
			if (n->ns == W_DomNamespaceSVG)
				addString(t, "svg ");
			else if (n->ns == W_DomNamespaceMathML)
				addString(t, "math ");
			addString(t, n->name);
			addString(t, ">\n");
			for (int i = 0; i < n->attributeCount; i++) {
				const char *prefix = attributePrefix(n->attributes[i].ns);

				shown[i].name = malloc(strlen(prefix) + strlen(n->attributes[i].name) + 1);
				strcpy(shown[i].name, prefix);
				strcat(shown[i].name, n->attributes[i].name);
				shown[i].value = n->attributes[i].value;
			}
			qsort(shown, (size_t)n->attributeCount, sizeof(Shown), compareShown);
			for (int i = 0; i < n->attributeCount; i++) {
				line(t, indent + 2);
				addString(t, shown[i].name);
				addString(t, "=\"");
				addString(t, shown[i].value);
				addString(t, "\"\n");
				free(shown[i].name);
			}
			free(shown);
			if (n->content) {
				line(t, indent + 2);
				addString(t, "content\n");
				dump(t, n->content, indent + 4);
			}
			dump(t, n, indent + 2);
			break;
		}
		default:
			break;
		}
	}
}

/* ------------------------------------------------------------------ */
/* The .dat files                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
	Text data, document, context;
	int scripting;		/* -1: either */
} Case;

typedef struct {
	int cases, passed, shown, scripted, selectedcontent;
} Tally;

static void runCaseWith(Tally *tally, const char *file, Case *c, int scripting);

/* a case with its scripting flag, or both ways when it has none (the tree must be the same) */
static void runCase(Tally *tally, const char *file, Case *c)
{
	if (strncmp(file, "scripted_", strlen("scripted_")) == 0) {
		tally->scripted++;
		return;
	}
	if (c->data.s && strstr(c->data.s, "<selectedcontent>")) {
		tally->selectedcontent++;
		return;
	}
	if (c->scripting >= 0) {
		runCaseWith(tally, file, c, c->scripting);
	} else {
		runCaseWith(tally, file, c, 1);
		runCaseWith(tally, file, c, 0);
	}
}

static void runCaseWith(Tally *tally, const char *file, Case *c, int scripting)
{
	W_DomNode *tree;
	Text got = { 0 };
	const char *context = c->context.s, *space;


	if (c->context.n) {
		W_DomNamespace ns = W_DomNamespaceHTML;
		const char *name = context;

		if ((space = strchr(context, ' ')) != NULL) {
			ns = strncmp(context, "svg", 3) == 0 ? W_DomNamespaceSVG : W_DomNamespaceMathML;
			name = space + 1;
		}
		tree = W_ParseHTMLFragment(c->data.s ? c->data.s : "", c->data.n, name, ns, W_DomNoQuirks, scripting);
	} else {
		tree = W_ParseHTML(c->data.s ? c->data.s : "", c->data.n, scripting);
	}
	if (tree)
		dump(&got, tree, 0);
	tally->cases++;
	if (got.s && c->document.s && strcmp(got.s, c->document.s) == 0) {
		tally->passed++;
	} else if (tally->shown++ < SHOWN_FAILURES) {
		printf("  %s: %s%s\n    expected:\n%s    got:\n%s", file, c->data.s ? c->data.s : "",
		       c->context.n ? " (fragment)" : "", c->document.s ? c->document.s : "", got.s ? got.s : "");
	}
	free(got.s);
	W_FreeDomNode(tree);
}

static void resetCase(Case *c)
{
	c->data.n = c->document.n = c->context.n = 0;
	if (c->data.s)
		c->data.s[0] = 0;
	if (c->document.s)
		c->document.s[0] = 0;
	if (c->context.s)
		c->context.s[0] = 0;
	c->scripting = -1;
}

/* the text without its last line feed: the lines of a section end with one, the section's text does not */
static void dropLastLineFeed(Text *t)
{
	if (t->n && t->s[t->n - 1] == '\n')
		t->s[--t->n] = 0;
}

static void runFile(Tally *tally, const char *path, const char *file)
{
	FILE *f = fopen(path, "rb");
	char *lineText = NULL;
	size_t capacity = 0;
	ssize_t n;
	Case c = { { 0 }, { 0 }, { 0 }, -1 };
	enum { None, Data, Errors, Fragment, Document } section = None;
	int any = 0;

	if (f == NULL)
		return;
	while ((n = getline(&lineText, &capacity, f)) >= 0) {
		if (strcmp(lineText, "#data\n") == 0) {
			if (any) {
				dropLastLineFeed(&c.document);	/* the blank line between cases */
				runCase(tally, file, &c);
			}
			resetCase(&c);
			section = Data;
			any = 1;
			continue;
		}
		if (strcmp(lineText, "#description\n") == 0) {
			/* the description of the next case: the one before ends at the blank line above it */
			if (any) {
				dropLastLineFeed(&c.document);
				runCase(tally, file, &c);
			}
			resetCase(&c);
			any = 0;
			section = None;
			continue;
		}
		if (lineText[0] == '#' && section != Document && section != None) {
			if (section == Data)
				dropLastLineFeed(&c.data);
			if (strcmp(lineText, "#errors\n") == 0 || strcmp(lineText, "#new-errors\n") == 0)
				section = Errors;
			else if (strcmp(lineText, "#document-fragment\n") == 0)
				section = Fragment;
			else if (strcmp(lineText, "#script-off\n") == 0)
				c.scripting = 0;
			else if (strcmp(lineText, "#script-on\n") == 0)
				c.scripting = 1;
			else if (strcmp(lineText, "#document\n") == 0)
				section = Document;
			continue;
		}
		if (section == Data)
			add(&c.data, lineText, (size_t)n);
		else if (section == Fragment)
			add(&c.context, lineText, (size_t)n - (lineText[n - 1] == '\n'));
		else if (section == Document)
			add(&c.document, lineText, (size_t)n);
	}
	if (any) {
		/* the blank lines the file ends with */
		while (c.document.n >= 2 && c.document.s[c.document.n - 1] == '\n' && c.document.s[c.document.n - 2] == '\n')
			c.document.s[--c.document.n] = 0;
		runCase(tally, file, &c);
	}
	free(lineText);
	free(c.data.s);
	free(c.document.s);
	free(c.context.s);
	fclose(f);
}

static void testWPT(void)
{
	DIR *dir = opendir(TESTS_DIRECTORY);
	struct dirent *e;
	Tally tally = { 0 };

	CHECK(dir != NULL);
	if (dir == NULL)
		return;
	while ((e = readdir(dir)) != NULL) {
		char path[1024];
		size_t n = strlen(e->d_name);

		if (n < 4 || strcmp(e->d_name + n - 4, ".dat") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s", TESTS_DIRECTORY, e->d_name);
		runFile(&tally, path, e->d_name);
	}
	closedir(dir);
	printf("  WPT tree construction: %d cases, %d right; apart: %d need scripts, %d <selectedcontent>\n", tally.cases,
	       tally.passed, tally.scripted, tally.selectedcontent);
	CHECK(tally.cases > 0);
	CHECK_INT(tally.passed, tally.cases);
}

int main(void)
{
	RUN(testWPT);
	return testsDone();
}
