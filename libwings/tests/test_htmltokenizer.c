/*
 * test_htmltokenizer.c -- the HTML tokenizer (htmltokenizer.c) against the
 * tokenizer tests of html5lib-tests
 *
 * tests/data/html5lib/tokenizer holds them as html5lib-tests has them
 * (MIT licence: tests/data/html5lib/LICENSE). Each case gives an input,
 * the states to start in, the tokens expected (characters together) and
 * the parse errors by their codes. Both are compared: the tokens, and the
 * codes of the errors in their order. Cases whose input holds a lone
 * surrogate, which UTF-8 cannot carry, are left out, and so are the
 * xmlViolation cases, for a mode of XML parsers only.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "json.h"
#include "htmlP.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTS_DIRECTORY "tests/data/html5lib/tokenizer"
#define SHOWN_FAILURES 12	/* the failed cases described */

/* a token as the tests write them, made from ours */
typedef struct {
	Json *tokens;		/* an array, its items as the tests write them */
	Json *errors;		/* the codes */
} Run;

static Json *string(const char *s, size_t n)
{
	Json *j = jsonNew(JSON_STRING);

	j->string = malloc(n + 1);
	memcpy(j->string, s, n);
	j->string[n] = 0;
	j->length = n;
	return j;
}

static Json *stringOrNull(const char *s)
{
	return s ? string(s, strlen(s)) : jsonNew(JSON_NULL);
}

static void collect(void *context, const W_HTMLToken *token)
{
	Run *run = context;
	Json *t = jsonNew(JSON_ARRAY), *last = run->tokens->count ? run->tokens->items[run->tokens->count - 1] : NULL;

	switch (token->type) {
	case W_HTMLTokenCharacters:
		/* the tests join characters that follow each other */
		if (last && strcmp(last->items[0]->string, "Character") == 0) {
			Json *s = last->items[1];

			s->string = realloc(s->string, s->length + token->length + 1);
			memcpy(s->string + s->length, token->data, token->length);
			s->length += token->length;
			s->string[s->length] = 0;
			jsonFree(t);
			return;
		}
		jsonAdd(t, string("Character", 9));
		jsonAdd(t, string(token->data, token->length));
		break;
	case W_HTMLTokenStartTag: {
		Json *attributes = jsonNew(JSON_OBJECT);

		jsonAdd(t, string("StartTag", 8));
		jsonAdd(t, stringOrNull(token->name));
		for (int i = 0; i < token->attributeCount; i++) {
			Json *v = stringOrNull(token->attributes[i].value);

			v->key = strdup(token->attributes[i].name);
			jsonAdd(attributes, v);
		}
		jsonAdd(t, attributes);
		if (token->selfClosing)
			jsonAdd(t, jsonNew(JSON_TRUE));
		break;
	}
	case W_HTMLTokenEndTag:
		jsonAdd(t, string("EndTag", 6));
		jsonAdd(t, stringOrNull(token->name));
		break;
	case W_HTMLTokenComment:
		jsonAdd(t, string("Comment", 7));
		jsonAdd(t, string(token->data, token->length));
		break;
	case W_HTMLTokenProcessingInstruction:
		jsonAdd(t, string("ProcessingInstruction", 21));
		jsonAdd(t, stringOrNull(token->name));
		jsonAdd(t, string(token->data, token->length));
		break;
	case W_HTMLTokenDoctype:
		jsonAdd(t, string("DOCTYPE", 7));
		jsonAdd(t, stringOrNull(token->name));
		jsonAdd(t, stringOrNull(token->publicId));
		jsonAdd(t, stringOrNull(token->systemId));
		jsonAdd(t, jsonNew(token->forceQuirks ? JSON_FALSE : JSON_TRUE));
		break;
	case W_HTMLTokenEndOfFile:
		jsonFree(t);
		return;
	}
	jsonAdd(run->tokens, t);
}

static void collectError(void *context, const char *code, int line, int column)
{
	Run *run = context;

	(void)line;
	(void)column;
	jsonAdd(run->errors, string(code, strlen(code)));
}

static int same(const Json *a, const Json *b);

/* objects: the same members whatever their order (attributes) */
static int sameMembers(const Json *a, const Json *b)
{
	if (a->count != b->count)
		return 0;
	for (int i = 0; i < a->count; i++) {
		const Json *other = jsonGet(b, a->items[i]->key);

		if (other == NULL || !same(a->items[i], other))
			return 0;
	}
	return 1;
}

static int same(const Json *a, const Json *b)
{
	if (a->type != b->type)
		return 0;
	switch (a->type) {
	case JSON_STRING:
		return a->length == b->length && memcmp(a->string, b->string, a->length) == 0;
	case JSON_NUMBER:
		return a->number == b->number;
	case JSON_OBJECT:
		return sameMembers(a, b);
	case JSON_ARRAY:
		if (a->count != b->count)
			return 0;
		for (int i = 0; i < a->count; i++)
			if (!same(a->items[i], b->items[i]))
				return 0;
		return 1;
	default:
		return 1;
	}
}

/* the strings of a doubleEscaped case unescaped once more (\uXXXX); a lone surrogate marks them */
static void unescapeAgain(Json *j, int *lone)
{
	if (j->type == JSON_STRING) {
		char *out = malloc(j->length * 2 + 1);

		j->length = jsonUnescapeU(j->string, j->length, out, lone);
		out[j->length] = 0;
		free(j->string);
		j->string = out;
	}
	for (int i = 0; i < j->count; i++)
		unescapeAgain(j->items[i], lone);
}

static W_HTMLTokenizerState stateNamed(const char *name)
{
	static const struct {
		const char *name;
		W_HTMLTokenizerState state;
	} states[] = {
		{ "Data state", W_HTMLStateData },
		{ "RCDATA state", W_HTMLStateRCDATA },
		{ "RAWTEXT state", W_HTMLStateRAWTEXT },
		{ "Script data state", W_HTMLStateScriptData },
		{ "PLAINTEXT state", W_HTMLStatePLAINTEXT },
		{ "CDATA section state", W_HTMLStateCDATASection },
	};

	for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++)
		if (strcmp(states[i].name, name) == 0)
			return states[i].state;
	return W_HTMLStateData;
}

typedef struct {
	int cases, tokensPassed, errorsPassed, skipped, shown;
} Tally;

static void describe(Tally *tally, const char *file, const Json *c, const char *what)
{
	const Json *description = jsonGet(c, "description");

	if (tally->shown++ < SHOWN_FAILURES)
		printf("  %s: \"%s\": the %s differ\n", file, description ? description->string : "?", what);
}

/* one case, in one of its initial states */
static void runCase(Tally *tally, const char *file, const Json *c, const Json *input, const char *state)
{
	Json *expected = jsonGet(c, "output"), *errors = jsonGet(c, "errors"), *last = jsonGet(c, "lastStartTag");
	Run run = { jsonNew(JSON_ARRAY), jsonNew(JSON_ARRAY) };
	W_HTMLTokenSink sink = { &run, collect, collectError };
	W_HTMLTokenizer *t = W_NewHTMLTokenizer(input->string, input->length, &sink);
	int codesMatch;

	W_SetHTMLTokenizerState(t, stateNamed(state));
	if (last)
		W_SetHTMLTokenizerLastStartTag(t, last->string);
	W_RunHTMLTokenizer(t);
	W_FreeHTMLTokenizer(t);
	tally->cases++;
	if (expected && same(run.tokens, expected))
		tally->tokensPassed++;
	else
		describe(tally, file, c, "tokens");
	/* the codes of the errors, in order (where they are is not compared) */
	codesMatch = errors ? errors->count == run.errors->count : run.errors->count == 0;
	for (int i = 0; codesMatch && errors && i < errors->count; i++) {
		const Json *code = jsonGet(errors->items[i], "code");

		codesMatch = code && same(code, run.errors->items[i]);
	}
	if (codesMatch)
		tally->errorsPassed++;
	else
		describe(tally, file, c, "errors");
	jsonFree(run.tokens);
	jsonFree(run.errors);
}

static void runFile(Tally *tally, const char *path, const char *file)
{
	FILE *f = fopen(path, "rb");
	long size;
	char *text;
	Json *root, *cases;

	if (f == NULL)
		return;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	if (fread(text, 1, (size_t)size, f) != (size_t)size)
		size = 0;
	text[size] = 0;
	fclose(f);
	root = jsonParse(text);
	free(text);
	cases = jsonGet(root, "tests");
	for (int i = 0; cases && i < cases->count; i++) {
		Json *c = cases->items[i], *input = jsonGet(c, "input"), *states = jsonGet(c, "initialStates");
		Json *flag = jsonGet(c, "doubleEscaped");
		int lone = input ? input->loneSurrogate : 1;

		if (flag && flag->type == JSON_TRUE) {
			/* every string of the case once more, the input's lone surrogates what leaves it out */
			int ignored = 0;

			lone = 0;
			for (int k = 0; k < c->count; k++)
				unescapeAgain(c->items[k], c->items[k] == input ? &lone : &ignored);
		}
		if (lone) {
			tally->skipped++;
			continue;
		}
		if (states == NULL) {
			runCase(tally, file, c, input, "Data state");
		} else {
			for (int s = 0; s < states->count; s++)
				runCase(tally, file, c, input, states->items[s]->string);
		}
	}
	jsonFree(root);
}

static void testHTML5Lib(void)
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

		if (n < 5 || strcmp(e->d_name + n - 5, ".test") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s", TESTS_DIRECTORY, e->d_name);
		runFile(&tally, path, e->d_name);
	}
	closedir(dir);
	printf("  html5lib tokenizer: %d cases, tokens %d right, errors %d right, %d left out (lone surrogates)\n",
	       tally.cases, tally.tokensPassed, tally.errorsPassed, tally.skipped);
	CHECK(tally.cases > 0);
	CHECK_INT(tally.tokensPassed, tally.cases);
	CHECK_INT(tally.errorsPassed, tally.cases);
}

/* what the tree construction will lean on: states set from outside, and the run of characters */
static void testStates(void)
{
	static const char input[] = "a</title>b<b>";
	Run run = { jsonNew(JSON_ARRAY), jsonNew(JSON_ARRAY) };
	W_HTMLTokenSink sink = { &run, collect, collectError };
	W_HTMLTokenizer *t = W_NewHTMLTokenizer(input, sizeof(input) - 1, &sink);

	W_SetHTMLTokenizerState(t, W_HTMLStateRCDATA);
	W_SetHTMLTokenizerLastStartTag(t, "title");
	CHECK(W_RunHTMLTokenizer(t));
	CHECK_INT(run.tokens->count, 4);	/* "a", </title>, "b", <b> */
	if (run.tokens->count == 4) {
		CHECK_STR(run.tokens->items[1]->items[0]->string, "EndTag");
		CHECK_STR(run.tokens->items[3]->items[1]->string, "b");
	}
	W_FreeHTMLTokenizer(t);
	jsonFree(run.tokens);
	jsonFree(run.errors);
}

int main(void)
{
	RUN(testStates);
	RUN(testHTML5Lib);
	return testsDone();
}
