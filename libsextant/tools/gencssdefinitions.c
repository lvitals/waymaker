/*
 * gencssdefinitions.c -- the definitions of the CSS specifications as C tables
 *
 *   tools/gencssdefinitions css.json > core/cssdefinitions.c
 *
 * css.json is the one of the @webref/css package (https://github.com/w3c/webref,
 * MIT licence, (c) World Wide Web Consortium): the properties, types,
 * functions and at-rules the CSS specifications define, as they
 * consolidate them. Written as the tables of cssdefinitionsP.h: every
 * string once in one array of characters, the tables sorted by name. A
 * name defined again for one context only ("type() for @function") is
 * left out when it is defined without one too.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../tests/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 4096
#define POOL_FIRST_CAPACITY 65536
#define LINE_BYTES 16

typedef struct {
	const char *atRule;	/* descriptors */
	const char *name;
	const char *syntax, *initial, *aliasOf;
	char *longhands;
	int inherited, scoped;
	unsigned offsets[6];
} Entry;

static Entry properties[MAX_ENTRIES], types[MAX_ENTRIES], functions[MAX_ENTRIES], descriptors[MAX_ENTRIES];
static int propertyCount, typeCount, functionCount, descriptorCount;

static char *pool;
static size_t poolLength, poolCapacity;

/* where s is in the pool, put there the first time */
static unsigned intern(const char *s)
{
	size_t n;

	if (s == NULL || s[0] == 0)
		return 0;
	n = strlen(s);
	for (size_t i = 1; i + n < poolLength; i++)
		if (pool[i - 1] == 0 && memcmp(pool + i, s, n + 1) == 0)
			return (unsigned)i;
	if (poolLength + n + 1 > poolCapacity) {
		while (poolLength + n + 1 > poolCapacity)
			poolCapacity *= 2;
		pool = realloc(pool, poolCapacity);
	}
	memcpy(pool + poolLength, s, n + 1);
	poolLength += n + 1;
	return (unsigned)(poolLength - n - 1);
}

static const char *stringOf(const Json *j, const char *key)
{
	const Json *v = jsonGet(j, key);

	return v && v->type == JSON_STRING ? v->string : NULL;
}

/* a function's or a type's name without its "()" or its "<>" */
static char *bareName(const char *name)
{
	size_t n = strlen(name);
	char *s;

	if (n >= 2 && name[0] == '<' && name[n - 1] == '>') {
		name++;
		n -= 2;
	}
	if (n >= 2 && name[n - 2] == '(' && name[n - 1] == ')')
		n -= 2;
	s = malloc(n + 1);
	memcpy(s, name, n);
	s[n] = 0;
	return s;
}

/* names compared ASCII case-insensitively, as CSS matches them (translateX()) */
static int compareNames(const char *a, const char *b)
{
	for (;; a++, b++) {
		int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;

		if (x != y || x == 0)
			return x - y;
	}
}

static int compareEntries(const void *a, const void *b)
{
	const Entry *x = a, *y = b;
	int c = strcmp(x->atRule ? x->atRule : "", y->atRule ? y->atRule : "");

	if (c == 0)
		c = compareNames(x->name, y->name);
	/* the one without a context first */
	return c ? c : x->scoped - y->scoped;
}

/* sorted, and of the same name (in the same at-rule) only the first kept */
static int sortUnique(Entry *e, int n)
{
	int out = 0;

	qsort(e, (size_t)n, sizeof(Entry), compareEntries);
	for (int i = 0; i < n; i++) {
		if (out > 0 && compareNames(e[out - 1].name, e[i].name) == 0
		    && strcmp(e[out - 1].atRule ? e[out - 1].atRule : "", e[i].atRule ? e[i].atRule : "") == 0)
			continue;
		e[out++] = e[i];
	}
	return out;
}

static Entry *add(Entry *table, int *count)
{
	if (*count == MAX_ENTRIES) {
		fprintf(stderr, "gencssdefinitions: more than %d entries\n", MAX_ENTRIES);
		exit(1);
	}
	memset(&table[*count], 0, sizeof(Entry));
	return &table[(*count)++];
}

static void readNamed(const Json *list, Entry *table, int *count)
{
	for (int i = 0; list && i < list->count; i++) {
		const Json *item = list->items[i];
		Entry *e = add(table, count);

		e->name = bareName(stringOf(item, "name"));
		e->syntax = stringOf(item, "syntax");
		e->scoped = jsonGet(item, "for") != NULL;
	}
}

static void writeStrings(void)
{
	printf("/* every string, each ended by a NUL (characters one by one: no string literal is that long in C99) */\n");
	printf("const char W_CSSDefinitionStrings[] = {\n");
	for (size_t i = 0; i < poolLength; i += LINE_BYTES) {
		printf("\t");
		for (size_t k = i; k < poolLength && k < i + LINE_BYTES; k++) {
			unsigned char c = (unsigned char)pool[k];

			if (c == 0)
				printf("0,");
			else if (c == '\'' || c == '\\')
				printf("'\\%c',", c);
			else if (c >= 0x20 && c < 0x7F)
				printf("'%c',", c);
			else
				printf("(char)0x%02X,", c);
			printf(k + 1 < poolLength && k + 1 < i + LINE_BYTES ? " " : "");
		}
		printf("\n");
	}
	printf("};\n\n");
}

int main(int argc, char **argv)
{
	FILE *f;
	long size;
	char *text;
	Json *root;
	const Json *list;

	if (argc != 2 || (f = fopen(argv[1], "rb")) == NULL) {
		fprintf(stderr, "usage: gencssdefinitions css.json > cssdefinitions.c\n");
		return 1;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	if (fread(text, 1, (size_t)size, f) != (size_t)size) {
		fprintf(stderr, "gencssdefinitions: can not read %s\n", argv[1]);
		return 1;
	}
	text[size] = 0;
	fclose(f);
	root = jsonParse(text);
	if (root == NULL || root->type != JSON_OBJECT) {
		fprintf(stderr, "gencssdefinitions: %s is not the JSON expected\n", argv[1]);
		return 1;
	}

	list = jsonGet(root, "properties");
	for (int i = 0; list && i < list->count; i++) {
		const Json *p = list->items[i], *longhands = jsonGet(p, "longhands");
		const char *inherited = stringOf(p, "inherited");
		Entry *e = add(properties, &propertyCount);

		e->name = stringOf(p, "name");
		e->syntax = stringOf(p, "syntax");
		e->initial = stringOf(p, "initial");
		e->aliasOf = stringOf(p, "legacyAliasOf");
		e->inherited = inherited && strcmp(inherited, "yes") == 0;
		if (longhands && longhands->type == JSON_ARRAY && longhands->count > 0) {
			size_t n = 0;

			for (int k = 0; k < longhands->count; k++)
				n += strlen(longhands->items[k]->string) + 1;
			e->longhands = malloc(n);
			e->longhands[0] = 0;
			for (int k = 0; k < longhands->count; k++) {
				if (k)
					strcat(e->longhands, " ");
				strcat(e->longhands, longhands->items[k]->string);
			}
		}
	}
	readNamed(jsonGet(root, "types"), types, &typeCount);
	readNamed(jsonGet(root, "functions"), functions, &functionCount);
	list = jsonGet(root, "atrules");
	for (int i = 0; list && i < list->count; i++) {
		const Json *a = list->items[i], *ds = jsonGet(a, "descriptors");
		const char *atRule = stringOf(a, "name");

		for (int k = 0; ds && k < ds->count; k++) {
			Entry *e = add(descriptors, &descriptorCount);

			e->atRule = atRule[0] == '@' ? atRule + 1 : atRule;
			e->name = stringOf(ds->items[k], "name");
			e->syntax = stringOf(ds->items[k], "syntax");
			e->initial = stringOf(ds->items[k], "initial");
		}
	}
	propertyCount = sortUnique(properties, propertyCount);
	typeCount = sortUnique(types, typeCount);
	functionCount = sortUnique(functions, functionCount);
	descriptorCount = sortUnique(descriptors, descriptorCount);

	poolCapacity = POOL_FIRST_CAPACITY;
	pool = malloc(poolCapacity);
	pool[0] = 0;
	poolLength = 1;
	for (int i = 0; i < propertyCount; i++) {
		Entry *e = &properties[i];

		e->offsets[0] = intern(e->name);
		e->offsets[1] = intern(e->syntax);
		e->offsets[2] = intern(e->initial);
		e->offsets[3] = intern(e->longhands);
		e->offsets[4] = intern(e->aliasOf);
	}
	for (int i = 0; i < typeCount; i++) {
		types[i].offsets[0] = intern(types[i].name);
		types[i].offsets[1] = intern(types[i].syntax);
	}
	for (int i = 0; i < functionCount; i++) {
		functions[i].offsets[0] = intern(functions[i].name);
		functions[i].offsets[1] = intern(functions[i].syntax);
	}
	for (int i = 0; i < descriptorCount; i++) {
		Entry *e = &descriptors[i];

		e->offsets[0] = intern(e->atRule);
		e->offsets[1] = intern(e->name);
		e->offsets[2] = intern(e->syntax);
		e->offsets[3] = intern(e->initial);
	}

	printf("/*\n * cssdefinitions.c -- what the CSS specifications define\n *\n");
	printf(" * Generated by tools/gencssdefinitions from the css.json of the @webref/css\n");
	printf(" * package (https://github.com/w3c/webref), which consolidates the\n");
	printf(" * definitions of the CSS specifications. %d properties, %d types,\n", propertyCount, typeCount);
	printf(" * %d functions, %d descriptors.\n *\n", functionCount, descriptorCount);
	printf(" * The code is GPL-3.0-or-later; the definitions are webref's, under its\n");
	printf(" * licence:\n *\n");
	printf(" * MIT License\n *\n * Copyright (c) 2020 World Wide Web Consortium\n *\n");
	printf(" * Permission is hereby granted, free of charge, to any person obtaining a copy\n");
	printf(" * of this software and associated documentation files (the \"Software\"), to deal\n");
	printf(" * in the Software without restriction, including without limitation the rights\n");
	printf(" * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n");
	printf(" * copies of the Software, and to permit persons to whom the Software is\n");
	printf(" * furnished to do so, subject to the following conditions:\n *\n");
	printf(" * The above copyright notice and this permission notice shall be included in all\n");
	printf(" * copies or substantial portions of the Software.\n *\n");
	printf(" * THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n");
	printf(" * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n");
	printf(" * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n");
	printf(" * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n");
	printf(" * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n");
	printf(" * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n");
	printf(" * SOFTWARE.\n");
	printf(" *\n * SPDX-License-Identifier: GPL-3.0-or-later AND MIT\n */\n#include \"cssdefinitionsP.h\"\n\n");
	writeStrings();
	printf("const W_CSSPropertyDefinition W_CSSProperties[] = {\n");
	for (int i = 0; i < propertyCount; i++) {
		Entry *e = &properties[i];

		printf("\t{ %u, %u, %u, %u, %u, %d },\t/* %s */\n", e->offsets[0], e->offsets[1], e->offsets[2], e->offsets[3],
		       e->offsets[4], e->inherited, e->name);
	}
	printf("};\n\nconst int W_CSSPropertyCount = %d;\n\n", propertyCount);
	printf("const W_CSSTypeDefinition W_CSSTypes[] = {\n");
	for (int i = 0; i < typeCount; i++)
		printf("\t{ %u, %u },\t/* <%s> */\n", types[i].offsets[0], types[i].offsets[1], types[i].name);
	printf("};\n\nconst int W_CSSTypeCount = %d;\n\n", typeCount);
	printf("const W_CSSTypeDefinition W_CSSFunctions[] = {\n");
	for (int i = 0; i < functionCount; i++)
		printf("\t{ %u, %u },\t/* %s() */\n", functions[i].offsets[0], functions[i].offsets[1], functions[i].name);
	printf("};\n\nconst int W_CSSFunctionCount = %d;\n\n", functionCount);
	printf("const W_CSSDescriptorDefinition W_CSSDescriptors[] = {\n");
	for (int i = 0; i < descriptorCount; i++) {
		Entry *e = &descriptors[i];

		printf("\t{ %u, %u, %u, %u },\t/* @%s %s */\n", e->offsets[0], e->offsets[1], e->offsets[2], e->offsets[3],
		       e->atRule, e->name);
	}
	printf("};\n\nconst int W_CSSDescriptorCount = %d;\n", descriptorCount);
	jsonFree(root);
	free(text);
	return 0;
}
