/*
 * genuastyle.c -- the user agent style sheet of HTML as a C table
 *
 *   tools/genuastyle rendering.html > core/htmlstyle.c
 *
 * rendering.html is the HTML Standard's rendering section, 15
 * (https://html.spec.whatwg.org/multipage/rendering.html). Its CSS blocks
 * (<pre><code class='css'>) are the user agent style sheet; the paragraph
 * right before a block says when it applies: always (a heading or "the
 * following CSS rules are expected to apply" before it), as presentational
 * hints, in quirks mode, in HTML documents, when the document's encoding is
 * ISO-8859-8, or only to a widget's own rendering (a select's, the default
 * summary of details). A paragraph that says something else stops the
 * generator: the standard changed and this file has to learn it.
 *
 * The rules a block marks "only if border is not equivalent to zero" (a
 * comment in the rule, or right after it on its line) are written as a
 * sheet of their own with that condition, after the block's @namespace.
 *
 * Written as one array of characters, each sheet ended by a NUL, and a
 * table of offsets into it: no pointers, nothing to relocate.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SHEETS 256
#define BORDER_MARK "only if border is not equivalent to zero"

typedef enum {
	Always,
	Hint,
	Quirks,
	HTMLDocument,
	EncodingISO88598,
	Widget
} Condition;

static const char *conditionNames[] = {
	"W_HTMLStyleAlways", "W_HTMLStyleHint", "W_HTMLStyleQuirks", "W_HTMLStyleHTMLDocument",
	"W_HTMLStyleISO88598", "W_HTMLStyleWidget"
};

typedef struct {
	char *text;
	Condition condition;
	int borderNonZero;
	int line;		/* of the block in rendering.html */
} Sheet;

static Sheet sheets[MAX_SHEETS];
static int sheetCount;

/* text between start and end without its tags, its character references decoded, its whitespace collapsed */
static char *plainText(const char *start, const char *end, int collapse)
{
	char *out = malloc((size_t)(end - start) + 1), *o = out;
	static const struct {
		const char *name;
		char c;
	} references[] = { { "&quot;", '"' }, { "&apos;", '\'' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' } };

	if (out == NULL)
		exit(1);
	for (const char *p = start; p < end;) {
		if (*p == '<') {
			while (p < end && *p != '>')
				p++;
			p++;
			continue;
		}
		if (*p == '&') {
			size_t i;

			for (i = 0; i < sizeof(references) / sizeof(references[0]); i++) {
				size_t n = strlen(references[i].name);

				if ((size_t)(end - p) >= n && strncmp(p, references[i].name, n) == 0) {
					*o++ = references[i].c;
					p += n;
					break;
				}
			}
			if (i < sizeof(references) / sizeof(references[0]))
				continue;
			if (p[1] == '#') {
				fprintf(stderr, "genuastyle: a numeric character reference in a CSS block\n");
				exit(1);
			}
		}
		if (collapse && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) {
			if (o > out && o[-1] != ' ')
				*o++ = ' ';
			p++;
			continue;
		}
		*o++ = *p++;
	}
	*o = 0;
	return out;
}

/* the last occurrence of needle in [start, end) */
static const char *lastOf(const char *start, const char *end, const char *needle)
{
	const char *found = NULL;
	size_t n = strlen(needle);

	for (const char *p = start; p + n <= end; p++)
		if (strncmp(p, needle, n) == 0)
			found = p;
	return found;
}

static int lineOf(const char *text, const char *p)
{
	int line = 1;

	for (; text < p; text++)
		line += *text == '\n';
	return line;
}

/* what the paragraph before a block says of it */
static Condition classify(const char *text, const char *from, const char *block)
{
	const char *heading = NULL, *paragraph = lastOf(from, block, "<p");
	char *said;
	Condition c;

	for (int level = 2; level <= 6; level++) {
		char tag[4] = { '<', 'h', (char)('0' + level), 0 };
		const char *h = lastOf(from, block, tag);

		if (h && (heading == NULL || h > heading))
			heading = h;
	}
	if (paragraph == NULL || (heading && heading > paragraph))
		return Always;
	said = plainText(paragraph, block, 1);
	/* a paragraph that leads into a block ends in ":"; any other (a note, the prose of a section) does not */
	{
		size_t n = strlen(said);

		while (n > 0 && said[n - 1] == ' ')
			n--;
		if (n == 0 || said[n - 1] != ':') {
			free(said);
			return Always;
		}
	}
	if (strstr(said, "presentational hint"))
		c = Hint;
	else if (strstr(said, "quirks mode"))
		c = Quirks;
	else if (strstr(said, "ISO-8859-8"))
		c = EncodingISO88598;
	else if (strstr(said, "In HTML documents"))
		c = HTMLDocument;
	else if (strstr(said, "select elements when") || strstr(said, "default summary"))
		c = Widget;
	else if (strstr(said, "The following CSS rules are expected to apply:"))
		c = Always;
	else {
		fprintf(stderr, "genuastyle: line %d: what is this block for? \"%s\"\n", lineOf(text, block), said);
		exit(1);
	}
	free(said);
	return c;
}

static void addSheet(const char *text, size_t n, Condition condition, int borderNonZero, int line)
{
	Sheet *s;

	if (sheetCount == MAX_SHEETS) {
		fprintf(stderr, "genuastyle: more than %d sheets\n", MAX_SHEETS);
		exit(1);
	}
	s = &sheets[sheetCount++];
	s->text = malloc(n + 1);
	if (s->text == NULL)
		exit(1);
	memcpy(s->text, text, n);
	s->text[n] = 0;
	s->condition = condition;
	s->borderNonZero = borderNonZero;
	s->line = line;
}

/*
 * A block's top-level statements: an at-rule ending in ";", or a rule
 * and its {} block. A comment at the top level on the line a statement
 * ends belongs to it. The @namespace statements at the start go before
 * every sheet the block is split into.
 */
typedef struct {
	size_t start, end;
	int marked;
} Statement;

static void splitBlock(const char *css, Condition condition, int line)
{
	Statement statements[513] = { { 0, 0, 0 } };
	int count = 0, depth = 0;
	size_t n = strlen(css), start = 0, header = 0;
	int anyMarked = 0;

	for (size_t i = 0; i < n; i++) {
		if (css[i] == '/' && css[i + 1] == '*') {
			const char *close = strstr(css + i + 2, "*/");
			size_t end = close ? (size_t)(close - css) + 2 : n;
			int marked = strstr(css + i, BORDER_MARK) && (size_t)(strstr(css + i, BORDER_MARK) - css) < end;

			if (marked) {
				if (depth > 0 || count == 0) {
					/* inside the statement being read: it is marked once it ends */
					statements[count].marked = 1;
				} else {
					int sameLine = 1;

					for (size_t k = statements[count - 1].end; k < i; k++)
						if (css[k] == '\n')
							sameLine = 0;
					if (sameLine)
						statements[count - 1].marked = 1;
					else
						statements[count].marked = 1;
				}
				anyMarked = 1;
			}
			i = end - 1;
			continue;
		}
		if (css[i] == '"' || css[i] == '\'') {
			char quote = css[i];

			for (i++; i < n && css[i] != quote; i++)
				if (css[i] == '\\')
					i++;
			continue;
		}
		if (count == 512) {
			fprintf(stderr, "genuastyle: line %d: too many statements\n", line);
			exit(1);
		}
		if (css[i] == '{')
			depth++;
		else if (css[i] == '}' && --depth == 0) {
			statements[count].start = start;
			statements[count].end = i + 1;
			count++;
			statements[count].marked = 0;
			start = i + 1;
		} else if (css[i] == ';' && depth == 0) {
			statements[count].start = start;
			statements[count].end = i + 1;
			count++;
			statements[count].marked = 0;
			start = i + 1;
		}
	}
	if (!anyMarked) {
		addSheet(css, n, condition, 0, line);
		return;
	}
	/* the @namespace statements at the start */
	{
		int k = 0;

		while (k < count) {
			const char *s = css + statements[k].start;

			while (*s == ' ' || *s == '\n' || *s == '\t')
				s++;
			if (strncmp(s, "@namespace", 10) != 0)
				break;
			header = statements[k].end;
			k++;
		}
		while (k < count) {
			int marked = statements[k].marked, first = k;
			size_t size;
			char *text;

			while (k < count && statements[k].marked == marked)
				k++;
			size = header + (statements[k - 1].end - statements[first].start);
			text = malloc(size + 1);
			if (text == NULL)
				exit(1);
			memcpy(text, css, header);
			memcpy(text + header, css + statements[first].start, statements[k - 1].end - statements[first].start);
			addSheet(text, size, condition, marked, line);
			free(text);
		}
	}
}

int main(int argc, char **argv)
{
	FILE *f;
	long size;
	char *text;
	const char *p, *from;
	size_t offset = 0;

	if (argc != 2 || (f = fopen(argv[1], "rb")) == NULL) {
		fprintf(stderr, "usage: %s rendering.html > core/htmlstyle.c\n", argv[0]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	if (text == NULL || fread(text, 1, (size_t)size, f) != (size_t)size)
		return 1;
	text[size] = 0;
	fclose(f);

	from = text;
	for (p = text; (p = strstr(p, "<pre><code class=")) != NULL;) {
		const char *kind = p + strlen("<pre><code class=");
		const char *body = strchr(kind, '>'), *end;
		Condition condition;
		char *css;

		if (body == NULL || (end = strstr(body, "</code></pre>")) == NULL)
			return 1;
		if (strncmp(kind, "'css'", 5) != 0 && strncmp(kind, "\"css\"", 5) != 0 && strncmp(kind, "css>", 4) != 0) {
			p = end;
			continue;
		}
		condition = classify(text, from, p);
		css = plainText(body + 1, end, 0);
		splitBlock(css, condition, lineOf(text, p));
		free(css);
		from = end;
		p = end;
	}
	if (sheetCount == 0) {
		fprintf(stderr, "genuastyle: no CSS blocks in %s\n", argv[1]);
		return 1;
	}

	printf("/*\n"
	       " * htmlstyle.c -- the user agent style sheet of HTML\n"
	       " *\n"
	       " * Generated by tools/genuastyle from the CSS blocks of\n"
	       " * https://html.spec.whatwg.org/multipage/rendering.html (the HTML\n"
	       " * Standard, CC BY 4.0, (c) WHATWG: Apple, Google, Mozilla, Microsoft),\n"
	       " * in their order, each with the condition the standard gives it.\n"
	       " *\n"
	       " * SPDX-License-Identifier: GPL-3.0-or-later\n"
	       " */\n"
	       "#include \"htmlstyleP.h\"\n\n"
	       "/* the sheets, each ended by a NUL (characters one by one: no string literal is that long in C99) */\n"
	       "const char W_HTMLStyleText[] = {");
	for (int i = 0; i < sheetCount; i++) {
		int column = 0;

		printf("\n\t/* line %d */", sheets[i].line);
		for (const char *c = sheets[i].text;; c++) {
			if (column == 0)
				printf("\n\t");
			if (*c == 0)
				printf("0,");
			else if (*c == '\'' || *c == '\\')
				printf("'\\%c', ", *c);
			else if (*c == '\n')
				printf("'\\n', ");
			else if (*c == '\t')
				printf("'\\t', ");
			else
				printf("'%c', ", *c);
			if (*c == 0)
				break;
			column = (column + 1) % 16;
		}
	}
	printf("\n};\n\nconst W_HTMLStyleSheet W_HTMLStyleSheets[] = {\n");
	for (int i = 0; i < sheetCount; i++) {
		printf("\t{ %zu, %s, %s },\n", offset, conditionNames[sheets[i].condition],
		       sheets[i].borderNonZero ? "W_HTMLStyleBorderNonZero" : "0");
		offset += strlen(sheets[i].text) + 1;
	}
	printf("};\n\nconst int W_HTMLStyleSheetCount = %d;\n", sheetCount);
	return 0;
}
