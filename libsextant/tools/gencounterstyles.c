/*
 * gencounterstyles.c -- the predefined counter styles as C tables
 *
 *   tools/gencounterstyles css-counter-styles-3.html css-lists-3.html > core/csscounterdata.c
 *
 * css-counter-styles-3.html is CSS Counter Styles Level 3
 * (https://www.w3.org/TR/css-counter-styles-3/). Its sections 6 and 7
 * define the predefined counter styles: most as @counter-style rules (the
 * <pre class="stylesheet"> blocks), which become a user agent style
 * sheet; the symbols of disclosure-open and disclosure-closed are those
 * the prose of 6.3 suggests. The Chinese longhand styles (7.1.3) and
 * ethiopic-numeric (7.2) are algorithms: their characters come from the
 * tables of those sections, their descriptors (suffix, range, fallback)
 * from the sentences after them, an alias ("identical to") from its
 * definition. Text the generator does not find stops it: the
 * specification changed and this file has to learn it.
 *
 * css-lists-3.html is CSS Lists and Counters Level 3
 * (https://www.w3.org/TR/css-lists-3/): the rule for ::marker it says
 * user agents add to their style sheet (3.1) is written as a sheet too.
 *
 * Written as arrays of characters and numbers: no pointers, nothing to
 * relocate.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *source;

static void fail(const char *what)
{
	fprintf(stderr, "gencounterstyles: %s\n", what);
	exit(1);
}

static const char *find(const char *from, const char *text, const char *what)
{
	const char *p = strstr(from, text);

	if (p == NULL)
		fail(what);
	return p;
}

static void putUTF8(char **o, unsigned c)
{
	unsigned char *u = (unsigned char *)*o;

	if (c < 0x80)
		*u++ = (unsigned char)c;
	else if (c < 0x800) {
		*u++ = (unsigned char)(0xC0 | c >> 6);
		*u++ = (unsigned char)(0x80 | (c & 0x3F));
	} else if (c < 0x10000) {
		*u++ = (unsigned char)(0xE0 | c >> 12);
		*u++ = (unsigned char)(0x80 | (c >> 6 & 0x3F));
		*u++ = (unsigned char)(0x80 | (c & 0x3F));
	} else {
		*u++ = (unsigned char)(0xF0 | c >> 18);
		*u++ = (unsigned char)(0x80 | (c >> 12 & 0x3F));
		*u++ = (unsigned char)(0x80 | (c >> 6 & 0x3F));
		*u++ = (unsigned char)(0x80 | (c & 0x3F));
	}
	*o = (char *)u;
}

/* text between start and end without its tags, its character references decoded; collapse: its white space one
 * space */
static char *plainText(const char *start, const char *end, int collapse)
{
	char *out = malloc((size_t)(end - start) * 4 + 1), *o = out;
	static const struct {
		const char *name;
		unsigned c;
	} entities[] = {
		{ "lt", '<' }, { "gt", '>' }, { "amp", '&' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 },
	};

	for (const char *p = start; p < end;) {
		if (*p == '<') {
			/* a tag, a ">" in its quoted attribute values part of it */
			char quote = 0;

			for (; p < end && (quote || *p != '>'); p++)
				if (quote && *p == quote)
					quote = 0;
				else if (!quote && (*p == '"' || *p == '\''))
					quote = *p;
			p++;
		} else if (*p == '&') {
			const char *semi = memchr(p, ';', (size_t)(end - p));
			unsigned c = 0;

			if (semi && p[1] == '#')
				c = (unsigned)strtoul(p + 2 + (p[2] == 'x'), NULL, p[2] == 'x' ? 16 : 10);
			else if (semi)
				for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++)
					if ((size_t)(semi - p - 1) == strlen(entities[i].name)
					    && strncmp(p + 1, entities[i].name, strlen(entities[i].name)) == 0)
						c = entities[i].c;
			if (c == 0)
				fail("an unknown character reference");
			putUTF8(&o, c);
			p = semi + 1;
		} else if (collapse && isspace((unsigned char)*p)) {
			if (o > out && o[-1] != ' ')
				*o++ = ' ';
			p++;
		} else
			*o++ = *p++;
	}
	*o = 0;
	return out;
}

/* the section that starts with the heading of id, to the next heading of the ids given */
static char *section(const char *id, const char *nextId, int collapse)
{
	char a[128], b[128];
	const char *start, *end;

	snprintf(a, sizeof(a), "id=\"%s\"", id);
	snprintf(b, sizeof(b), "id=\"%s\"", nextId);
	start = find(source, a, id);
	end = find(start, b, nextId);
	return plainText(start, end, collapse);
}

/* the first "U+XXXX" from p on: its code point; *after past it */
static unsigned codePoint(const char *p, const char **after, const char *what)
{
	char *end;
	unsigned long c;

	p = find(p, "U+", what);
	c = strtoul(p + 2, &end, 16);
	if (end == p + 2)
		fail(what);
	if (after)
		*after = end;
	return (unsigned)c;
}

/* ---- output ---- */

static void putChars(const char *name, const char *text, size_t length)
{
	printf("const char %s[] = {", name);
	for (size_t i = 0; i < length; i++) {
		if (i % 16 == 0)
			printf("\n\t");
		if (text[i] == '\'' || text[i] == '\\')
			printf("'\\%c', ", text[i]);
		else if (text[i] == '\n')
			printf("'\\n', ");
		else if ((unsigned char)text[i] >= 0x80 || text[i] == 0)
			printf("%d, ", (signed char)text[i]);
		else
			printf("'%c', ", text[i]);
	}
	printf("0\n};\n\n");
}

/* the strings of the complex styles, one after another, each ended by a NUL */
static char strings[4096];
static size_t stringsLength;

static unsigned addString(const char *s)
{
	size_t n = strlen(s) + 1;
	unsigned at;

	for (size_t i = 0; i + n <= stringsLength; i += strlen(strings + i) + 1)
		if (strcmp(strings + i, s) == 0)
			return (unsigned)i;
	if (stringsLength + n > sizeof(strings))
		fail("too many strings");
	at = (unsigned)stringsLength;
	memcpy(strings + stringsLength, s, n);
	stringsLength += n;
	return at;
}

static unsigned addCodePoints(const unsigned *c, int n)
{
	char text[64], *o = text;

	for (int i = 0; i < n; i++)
		putUTF8(&o, c[i]);
	*o = 0;
	return addString(text);
}

/* ---- the @counter-style rules ---- */

/* the rule's comment that leaves its symbols to the prose, given symbols */
static char *withSymbols(char *sheet, const char *style, unsigned symbol)
{
	static const char comment[] = "/* for symbols, see normative text below */";
	char rule[64], replacement[64];
	const char *at, *c;
	char *out;
	size_t before;

	snprintf(rule, sizeof(rule), "@counter-style %s {", style);
	at = find(sheet, rule, style);
	c = find(at, comment, "the symbols of a disclosure style");
	if (strchr(at + 1, '}') < c)
		fail("the symbols of a disclosure style");
	snprintf(replacement, sizeof(replacement), "symbols: \"\\%X\";", symbol);
	out = malloc(strlen(sheet) + strlen(replacement) + 1);
	before = (size_t)(c - sheet);
	memcpy(out, sheet, before);
	strcpy(out + before, replacement);
	strcat(out, c + strlen(comment));
	free(sheet);
	return out;
}

static char *counterStyleRules(void)
{
	const char *start = find(source, "id=\"predefined-counters\"", "section 6");
	const char *end = find(start, "id=\"additional-predefined\"", "section 8");
	char *sheet = calloc(1, 1), *symbolic;
	unsigned closed, open;

	for (const char *p = strstr(start, "<pre class=\"stylesheet\">"); p && p < end;
	     p = strstr(p + 1, "<pre class=\"stylesheet\">")) {
		const char *body = p + strlen("<pre class=\"stylesheet\">"), *close = find(body, "</pre>", "a </pre>");
		char *text = plainText(body, close, 0);

		sheet = realloc(sheet, strlen(sheet) + strlen(text) + 2);
		strcat(sheet, text);
		strcat(sheet, "\n");
		free(text);
	}
	/* 6.3: "the disclosure-closed style might use the characters U+25B8 ..." */
	symbolic = section("simple-symbolic", "simple-fixed", 1);
	closed = codePoint(find(symbolic, "the disclosure-closed style might use", "disclosure-closed"), NULL,
			   "disclosure-closed");
	open = codePoint(find(symbolic, "the disclosure-open style might use", "disclosure-open"), NULL,
			 "disclosure-open");
	free(symbolic);
	sheet = withSymbols(sheet, "disclosure-closed", closed);
	sheet = withSymbols(sheet, "disclosure-open", open);
	return sheet;
}

/* ---- the complex styles ---- */

typedef struct {
	unsigned name, suffix, negative, fallback, alias;
	long rangeLow, rangeHigh;
	int infiniteLow, infiniteHigh;
	int algorithm;			/* 0 Chinese longhand, 1 ethiopic-numeric */
	unsigned digits[10], tens[10], markers[3];
	int informal;
} Complex;

static Complex complexes[16];
static int complexCount;

/* "the range is -9999 9999": the two after it */
static void readRange(const char *text, Complex *c)
{
	const char *p = find(text, "the range is ", "a range") + strlen("the range is ");
	char low[32], high[32];

	if (sscanf(p, "%31s %31[^ ,.]", low, high) != 2)
		fail("a range");
	c->infiniteLow = strcmp(low, "infinite") == 0;
	c->infiniteHigh = strcmp(high, "infinite") == 0;
	c->rangeLow = c->infiniteLow ? 0 : strtol(low, NULL, 10);
	c->rangeHigh = c->infiniteHigh ? 0 : strtol(high, NULL, 10);
}

/* the word after text ("the fallback is "), its ending punctuation left */
static unsigned readWord(const char *from, const char *text)
{
	const char *p = find(from, text, text) + strlen(text);
	char word[64];
	size_t n = 0;

	while (p[n] && (isalnum((unsigned char)p[n]) || p[n] == '-') && n < sizeof(word) - 1)
		n++;
	if (n == 0)
		fail(text);
	memcpy(word, p, n);
	word[n] = 0;
	return addString(word);
}

static void chineseStyles(void)
{
	static const char *const rows[] = {
		"Digit 0", "Digit 1", "Digit 2", "Digit 3", "Digit 4", "Digit 5", "Digit 6", "Digit 7", "Digit 8",
		"Digit 9", "Tens Digit Marker", "Hundreds Digit Marker", "Thousands Digit Marker", "Negative Sign"
	};
	char *text = section("limited-chinese", "ethiopic-numeric-counter-style", 1);
	const char *table = find(text, "Values Codepoints ", "the table of the Chinese styles");
	const char *names = table + strlen("Values Codepoints "), *firstRow = find(names, " Digit 0 ", "Digit 0");
	const char *sentence = find(text, "For all of these counter styles", "the Chinese styles' descriptors");
	unsigned suffix = codePoint(find(sentence, "the suffix is", "a suffix"), NULL, "a suffix");
	int first = complexCount;

	/* the styles, the table's columns */
	for (const char *p = names; p < firstRow;) {
		const char *space = strchr(p, ' ');
		char name[64];
		Complex *c;

		if ((size_t)(space - p) >= sizeof(name) || complexCount == (int)(sizeof(complexes) / sizeof(complexes[0])))
			fail("the Chinese styles");
		memcpy(name, p, (size_t)(space - p));
		name[space - p] = 0;
		c = &complexes[complexCount++];
		memset(c, 0, sizeof(*c));
		c->name = addString(name);
		c->informal = strstr(name, "informal") != NULL;
		c->suffix = addCodePoints(&suffix, 1);
		c->fallback = readWord(sentence, "the fallback is ");
		readRange(sentence, c);
		p = space + 1;
	}
	if (complexCount == first)
		fail("the Chinese styles");
	for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
		char label[64];
		const char *p;

		snprintf(label, sizeof(label), " %s ", rows[r]);
		p = find(firstRow, label, rows[r]) + strlen(label);
		for (int i = first; i < complexCount; i++) {
			unsigned cp = codePoint(p, &p, rows[r]);

			if (r < 10)
				complexes[i].digits[r] = cp;
			else if (r < 13)
				complexes[i].markers[r - 10] = cp;
			else
				complexes[i].negative = addCodePoints(&cp, 1);
		}
	}
	/* "cjk-ideographic This counter style is identical to trad-chinese-informal." */
	for (const char *p = strstr(text, " This counter style is identical to "); p;
	     p = strstr(p + 1, " This counter style is identical to ")) {
		const char *word = p;
		char name[64];
		Complex *c;
		unsigned of = readWord(p, "is identical to ");

		while (word > text && word[-1] != ' ')
			word--;
		if ((size_t)(p - word) >= sizeof(name) || complexCount == (int)(sizeof(complexes) / sizeof(complexes[0])))
			fail("an alias");
		memcpy(name, word, (size_t)(p - word));
		name[p - word] = 0;
		c = &complexes[complexCount++];
		memset(c, 0, sizeof(*c));
		c->name = addString(name);
		c->alias = of + 1;
	}
	free(text);
}

static void ethiopicStyle(void)
{
	char *text = section("ethiopic-numeric-counter-style", "additional-predefined", 1);
	const char *p = find(text, "Values Codepoints Values Codepoints ", "the ethiopic table");
	const char *sentence = find(text, "For this system, the name is \"", "the ethiopic descriptors");
	const char *suffix;
	Complex *c = &complexes[complexCount++];
	unsigned suffixCodes[8];
	int suffixCount = 0;
	char name[64];

	memset(c, 0, sizeof(*c));
	if (sscanf(sentence + strlen("For this system, the name is \""), "%63[^\"]", name) != 1)
		fail("the ethiopic style's name");
	c->name = addString(name);
	c->algorithm = 1;
	/* pairs of a value and its character's code point: "10 ፲ U+1372 1 ፩ U+1369 ..." */
	p += strlen("Values Codepoints Values Codepoints ");
	for (int found = 0; found < 18; found++) {
		char *end;
		long value = strtol(p, &end, 10);
		unsigned cp;

		if (end == p || value < 1 || value > 90 || (value > 9 && value % 10 != 0))
			fail("the ethiopic table");
		cp = codePoint(end, &p, "the ethiopic table");
		if (value > 9)
			c->tens[value / 10] = cp;
		else
			c->digits[value] = cp;
		while (*p == ' ')
			p++;
	}
	for (int i = 1; i < 10; i++)
		if (c->digits[i] == 0 || c->tens[i] == 0)
			fail("the ethiopic table");
	/* "For each group with an odd index ..., append ፻ U+137B"; "... with an even index ..., append ፼ U+137C" */
	c->markers[0] = codePoint(find(text, "For each group with an odd index", "the odd groups"), NULL, "the odd groups");
	c->markers[1] = codePoint(find(text, "For each group with an even index", "the even groups"), NULL,
				  "the even groups");
	readRange(sentence, c);
	/* "the suffix is "/ " (U+002F SOLIDUS followed by a U+0020 SPACE)" */
	suffix = find(find(sentence, "the suffix is", "the ethiopic suffix"), "(", "the ethiopic suffix");
	for (const char *q = suffix, *close = find(suffix, ")", "the ethiopic suffix"); (q = strstr(q, "U+")) && q < close;) {
		if (suffixCount == 8)
			fail("the ethiopic suffix");
		suffixCodes[suffixCount++] = codePoint(q, &q, "the ethiopic suffix");
	}
	if (suffixCount == 0)
		fail("the ethiopic suffix");
	c->suffix = addCodePoints(suffixCodes, suffixCount);
	free(text);
}

static char *readFile(const char *path)
{
	FILE *f;
	long size;
	char *text;

	if ((f = fopen(path, "rb")) == NULL) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	if (fread(text, 1, (size_t)size, f) != (size_t)size)
		fail("cannot read a file");
	text[size] = 0;
	fclose(f);
	return text;
}

/* Lists 3: "UAs must add the following rule to their default style sheet:", the <pre> after it */
static char *listsRule(const char *path)
{
	char *lists = readFile(path), *rule;
	const char *p = find(lists, "UAs must add the following rule to their default style sheet:", "the ::marker rule");
	const char *start = find(p, "<pre", "the ::marker rule"), *end;

	start = find(start, ">", "the ::marker rule") + 1;
	end = find(start, "</pre>", "the ::marker rule");
	rule = plainText(start, end, 0);
	if (strstr(rule, "::marker") == NULL)
		fail("the ::marker rule");
	free(lists);
	return rule;
}

int main(int argc, char **argv)
{
	char *text, *sheet, *marker;

	if (argc != 3) {
		fprintf(stderr, "usage: %s css-counter-styles-3.html css-lists-3.html\n", argv[0]);
		return 2;
	}
	text = readFile(argv[1]);
	source = text;
	marker = listsRule(argv[2]);
	/* offset 0: none */
	addString("");

	sheet = counterStyleRules();
	chineseStyles();
	ethiopicStyle();

	printf("/*\n"
	       " * csscounterdata.c -- the predefined counter styles\n"
	       " *\n"
	       " * Generated by tools/gencounterstyles from CSS Counter Styles Level 3,\n"
	       " * sections 6 and 7 (https://www.w3.org/TR/css-counter-styles-3/), and\n"
	       " * CSS Lists and Counters Level 3, 3.1 (https://www.w3.org/TR/css-lists-3/),\n"
	       " * W3C Software and Document License.\n"
	       " *\n"
	       " * SPDX-License-Identifier: GPL-3.0-or-later\n"
	       " */\n"
	       "#include \"csscounterP.h\"\n\n");
	printf("/* the @counter-style rules of the predefined styles, a user agent sheet */\n");
	putChars("W_CSSCounterStyleSheet", sheet, strlen(sheet));
	printf("/* the rule Lists 3 has user agents add (3.1) */\n");
	putChars("W_CSSListsStyleSheet", marker, strlen(marker));
	free(marker);
	printf("/* the strings of the styles below, each ended by a NUL */\n");
	putChars("W_CSSCounterStrings", strings, stringsLength);
	printf("/* the styles the rules cannot write: their algorithm in csscounter.c, their characters here */\n");
	printf("const W_CSSComplexCounterStyle W_CSSComplexCounterStyles[] = {\n");
	for (int i = 0; i < complexCount; i++) {
		const Complex *c = &complexes[i];

		printf("\t{ %u, %u, %u, %u, %u, %ldL, %ldL, %d, %d, %d, %d,\n\t  {", c->name, c->alias, c->suffix,
		       c->negative, c->fallback, c->rangeLow, c->rangeHigh, c->infiniteLow, c->infiniteHigh,
		       c->algorithm, c->informal);
		for (int k = 0; k < 10; k++)
			printf(" 0x%X,", c->digits[k]);
		printf(" },\n\t  {");
		for (int k = 0; k < 10; k++)
			printf(" 0x%X,", c->tens[k]);
		printf(" },\n\t  { 0x%X, 0x%X, 0x%X } },\n", c->markers[0], c->markers[1], c->markers[2]);
	}
	printf("};\n\nconst int W_CSSComplexCounterStyleCount = %d;\n", complexCount);
	free(sheet);
	free(text);
	return 0;
}
