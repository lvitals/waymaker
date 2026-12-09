/*
 * jsreader.h -- a reader of the little JavaScript the web-platform-tests
 * files use to list their cases
 *
 * Literals (strings, numbers, arrays, objects, true, false, null), "+"
 * and "|" between them, the variables a file sets, calls of the suite's
 * functions (given by the test: JsRunner.call), the functions a file
 * declares and calls with literals, and document.documentElement.matches()
 * (JsRunner.matches). Loops and the rest are not read: what is in them is
 * not run.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef TESTS_JSREADER_H
#define TESTS_JSREADER_H

#include "json.h"
#include "domP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* A reader of JavaScript literals                                    */
/* ------------------------------------------------------------------ */

typedef enum {
	TokenEnd,
	TokenIdent,
	TokenString,
	TokenTemplate,	/* a template literal with ${...}: not read */
	TokenNumber,
	TokenPunct
} TokenType;

typedef struct {
	TokenType type;
	char *text;		/* an ident's name, a string's value (UTF-8) */
	double number;
	char punct;
} Token;

typedef struct {
	Token *items;
	int count, capacity;
} Tokens;

static void addToken(Tokens *t, Token token)
{
	if (t->count == t->capacity) {
		t->capacity = t->capacity ? t->capacity * 2 : 256;
		t->items = realloc(t->items, sizeof(Token) * (size_t)t->capacity);
	}
	t->items[t->count++] = token;
}

static void freeTokens(Tokens *t)
{
	for (int i = 0; i < t->count; i++)
		free(t->items[i].text);
	free(t->items);
	memset(t, 0, sizeof(*t));
}

static int isIdentStart(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int isIdentChar(int c)
{
	return isIdentStart(c) || (c >= '0' && c <= '9');
}

static int hexValue(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* n hex digits at s, or -1 */
static long hexDigits(const char *s, int n)
{
	long value = 0;

	for (int i = 0; i < n; i++) {
		int h = hexValue((unsigned char)s[i]);

		if (h < 0)
			return -1;
		value = value * 16 + h;
	}
	return value;
}

/* a string literal at s[*i] (its quote), escapes resolved, *i past its end */
static char *readString(const char *s, size_t n, size_t *i)
{
	char quote = s[(*i)++];
	char *out = malloc(n * 4 + 1);
	size_t k = 0;

	while (*i < n && s[*i] != quote) {
		unsigned c = (unsigned char)s[(*i)++];
		long h;

		if (c != '\\') {
			out[k++] = (char)c;
			continue;
		}
		c = (unsigned char)s[(*i)++];
		switch (c) {
		case 'n': out[k++] = '\n'; break;
		case 'r': out[k++] = '\r'; break;
		case 't': out[k++] = '\t'; break;
		case 'f': out[k++] = '\f'; break;
		case 'v': out[k++] = '\v'; break;
		case 'b': out[k++] = '\b'; break;
		case '0': out[k++] = 0; break;
		case '\n': break;	/* a line continued */
		case 'x':
			h = hexDigits(s + *i, 2);
			*i += 2;
			k += jsonPutUTF8(out + k, (unsigned)h);
			break;
		case 'u':
			if (s[*i] == '{') {
				size_t end = *i + 1;

				while (end < n && s[end] != '}')
					end++;
				h = hexDigits(s + *i + 1, (int)(end - *i - 1));
				*i = end + 1;
			} else {
				h = hexDigits(s + *i, 4);
				*i += 4;
				/* a surrogate pair written as two escapes */
				if (h >= 0xD800 && h <= 0xDBFF && s[*i] == '\\' && s[*i + 1] == 'u') {
					long low = hexDigits(s + *i + 2, 4);

					if (low >= 0xDC00 && low <= 0xDFFF) {
						h = 0x10000 + ((h - 0xD800) << 10) + (low - 0xDC00);
						*i += 6;
					}
				}
			}
			k += jsonPutUTF8(out + k, (unsigned)h);
			break;
		default:
			out[k++] = (char)c;	/* "\_", "\\", "\"": the character itself */
			break;
		}
	}
	(*i)++;
	out[k] = 0;
	return out;
}

static void tokenize(const char *s, size_t n, Tokens *out)
{
	size_t i = 0;

	while (i < n) {
		unsigned c = (unsigned char)s[i];
		Token t = { 0 };

		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			i++;
		} else if (c == '/' && i + 1 < n && s[i + 1] == '/') {
			while (i < n && s[i] != '\n')
				i++;
		} else if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			const char *end = strstr(s + i + 2, "*/");

			i = end ? (size_t)(end - s) + 2 : n;
		} else if (c == '"' || c == '\'' || c == '`') {
			t.type = TokenString;
			t.text = readString(s, n, &i);
			if (c == '`' && strstr(t.text, "${"))
				t.type = TokenTemplate;
			addToken(out, t);
		} else if (c >= '0' && c <= '9') {
			char *end;

			t.type = TokenNumber;
			t.number = (c == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) ? (double)strtol(s + i, &end, 16)
										 : strtod(s + i, &end);
			i = (size_t)(end - s);
			addToken(out, t);
		} else if (isIdentStart((int)c)) {
			size_t start = i;

			while (i < n && isIdentChar((unsigned char)s[i]))
				i++;
			t.type = TokenIdent;
			t.text = strndup(s + start, i - start);
			addToken(out, t);
		} else {
			t.type = TokenPunct;
			t.punct = (char)c;
			addToken(out, t);
			i++;
		}
	}
	addToken(out, (Token){ TokenEnd, NULL, 0, 0 });
}

typedef enum {
	ValueOther,		/* what the reader does not read */
	ValueString,
	ValueNumber,
	ValueBool,
	ValueNull,
	ValueArray,
	ValueObject
} ValueType;

typedef struct Value {
	ValueType type;
	char *string;
	double number;
	struct Value *items;	/* an array's, an object's values */
	char **keys;		/* an object's */
	int count;
} Value;

static void freeValue(Value *v)
{
	free(v->string);
	for (int i = 0; i < v->count; i++) {
		freeValue(&v->items[i]);
		if (v->keys)
			free(v->keys[i]);
	}
	free(v->items);
	free(v->keys);
	memset(v, 0, sizeof(*v));
}

static void copyValue(Value *to, const Value *from)
{
	*to = *from;
	to->string = from->string ? strdup(from->string) : NULL;
	to->items = from->count ? malloc(sizeof(Value) * (size_t)from->count) : NULL;
	to->keys = from->keys ? malloc(sizeof(char *) * (size_t)from->count) : NULL;
	for (int i = 0; i < from->count; i++) {
		copyValue(&to->items[i], &from->items[i]);
		if (from->keys)
			to->keys[i] = strdup(from->keys[i]);
	}
}

/* names bound to values: a file's variables, a called function's parameters */
typedef struct {
	char *names[64];
	Value values[64];
	int count;
} Scope;

static void bind(Scope *s, const char *name, const Value *v)
{
	if (s->count == 64)
		return;
	s->names[s->count] = strdup(name);
	copyValue(&s->values[s->count], v);
	s->count++;
}

static void freeScope(Scope *s)
{
	for (int i = 0; i < s->count; i++) {
		free(s->names[i]);
		freeValue(&s->values[i]);
	}
	s->count = 0;
}

static const Value *lookup(const Scope *s, const char *name)
{
	for (int i = s->count - 1; i >= 0; i--)
		if (strcmp(s->names[i], name) == 0)
			return &s->values[i];
	return NULL;
}

typedef struct {
	const Tokens *tokens;
	int i;
	const Scope *scope;
	int (*matches)(void *context, const char *selector);	/* document.documentElement.matches(): -1 unknown */
	void *context;
} Reader;

static const Token *at(const Reader *r, int ahead)
{
	int k = r->i + ahead;

	return k < r->tokens->count ? &r->tokens->items[k] : &r->tokens->items[r->tokens->count - 1];
}

static int isPunct(const Token *t, char c)
{
	return t->type == TokenPunct && t->punct == c;
}

static int isIdentToken(const Token *t, const char *name)
{
	return t->type == TokenIdent && strcmp(t->text, name) == 0;
}


static void readValue(Reader *r, Value *v);

/* one literal, a bound name, or document.documentElement.matches(...) */
static void readTerm(Reader *r, Value *v)
{
	const Token *t = at(r, 0);
	const Value *bound;

	memset(v, 0, sizeof(*v));
	if (t->type == TokenString) {
		v->type = ValueString;
		v->string = strdup(t->text);
		r->i++;
	} else if (t->type == TokenNumber) {
		v->type = ValueNumber;
		v->number = t->number;
		r->i++;
	} else if (isPunct(t, '-') && at(r, 1)->type == TokenNumber) {
		v->type = ValueNumber;
		v->number = -at(r, 1)->number;
		r->i += 2;
	} else if (isPunct(t, '[') || isPunct(t, '{')) {
		int object = isPunct(t, '{');

		v->type = object ? ValueObject : ValueArray;
		r->i++;
		while (!isPunct(at(r, 0), object ? '}' : ']') && at(r, 0)->type != TokenEnd) {
			v->items = realloc(v->items, sizeof(Value) * (size_t)(v->count + 1));
			if (object) {
				v->keys = realloc(v->keys, sizeof(char *) * (size_t)(v->count + 1));
				v->keys[v->count] = strdup(at(r, 0)->text ? at(r, 0)->text : "");
				r->i += 2;	/* the key and its colon */
			}
			readValue(r, &v->items[v->count++]);
			if (isPunct(at(r, 0), ','))
				r->i++;
		}
		r->i++;
	} else if (isIdentToken(t, "true") || isIdentToken(t, "false")) {
		v->type = ValueBool;
		v->number = isIdentToken(t, "true");
		r->i++;
	} else if (isIdentToken(t, "null")) {
		v->type = ValueNull;
		r->i++;
	} else if (isIdentToken(t, "document") && isPunct(at(r, 1), '.') && isIdentToken(at(r, 2), "documentElement") &&
		   isPunct(at(r, 3), '.') && isIdentToken(at(r, 4), "matches") && isPunct(at(r, 5), '(')) {
		Value selector;
		int matches;

		r->i += 6;
		readValue(r, &selector);
		r->i++;
		matches = selector.type == ValueString && r->matches ? r->matches(r->context, selector.string) : -1;
		freeValue(&selector);
		v->type = matches < 0 ? ValueOther : ValueBool;
		v->number = matches;
	} else if (t->type == TokenIdent && (bound = lookup(r->scope, t->text)) != NULL) {
		copyValue(v, bound);
		r->i++;
	} else {
		v->type = ValueOther;
		r->i++;
	}
}

/* terms joined by "+" (strings) or "|" (numbers) */
static void readValue(Reader *r, Value *v)
{
	readTerm(r, v);
	for (;;) {
		Value next;
		char op;

		if (isPunct(at(r, 0), '+'))
			op = '+';
		else if (isPunct(at(r, 0), '|'))
			op = '|';
		else
			return;
		r->i++;
		readTerm(r, &next);
		if (op == '+' && v->type == ValueString && next.type == ValueString) {
			char *joined = malloc(strlen(v->string) + strlen(next.string) + 1);

			strcpy(joined, v->string);
			strcat(joined, next.string);
			free(v->string);
			v->string = joined;
		} else if (op == '|' && v->type == ValueNumber && next.type == ValueNumber) {
			v->number = (double)((long)v->number | (long)next.number);
		} else {
			freeValue(v);
			v->type = ValueOther;
		}
		freeValue(&next);
	}
}

/* the arguments of a call, the reader on its "(": *count values in a new array */
static Value *readArguments(Reader *r, int *count)
{
	Value *args = NULL;
	int depth = 0;

	*count = 0;
	r->i++;
	while (!isPunct(at(r, 0), ')') && at(r, 0)->type != TokenEnd) {
		args = realloc(args, sizeof(Value) * (size_t)(*count + 1));
		readValue(r, &args[(*count)++]);
		if (args[*count - 1].type == ValueOther) {
			/* something not read (an arrow function...): its tokens skipped to the closing parenthesis */
			while (at(r, 0)->type != TokenEnd && !(depth == 0 && (isPunct(at(r, 0), ')')))) {
				if (isPunct(at(r, 0), '(') || isPunct(at(r, 0), '{') || isPunct(at(r, 0), '['))
					depth++;
				else if (isPunct(at(r, 0), ')') || isPunct(at(r, 0), '}') || isPunct(at(r, 0), ']'))
					depth--;
				r->i++;
			}
			break;
		}
		if (isPunct(at(r, 0), ','))
			r->i++;
		else
			break;
	}
	if (isPunct(at(r, 0), ')'))
		r->i++;
	return args;
}

static inline const Value *objectField(const Value *object, const char *key)
{
	for (int i = 0; object->type == ValueObject && i < object->count; i++)
		if (strcmp(object->keys[i], key) == 0)
			return &object->items[i];
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Running the calls                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;
	char *parameter;
	int bodyStart, bodyEnd;	/* its tokens, inside the braces */
} Function;

typedef struct {
	/* a call of the suite's: 1 when it is one (the arguments read), 0 when it is not (name alone) */
	int (*call)(void *context, const char *name, const Value *args, int count);
	int (*matches)(void *context, const char *selector);
	void *context;
	Scope scope;
	Function functions[32];
	int functionCount;
} JsRunner;

static void runCalls(JsRunner *run, const Tokens *tokens, int start, int end);

/* the end of a block, the reader on its "{": the index of its "}" */
static int blockEnd(const Tokens *tokens, int i)
{
	int depth = 0;

	for (; i < tokens->count; i++) {
		if (isPunct(&tokens->items[i], '{'))
			depth++;
		else if (isPunct(&tokens->items[i], '}') && --depth == 0)
			return i;
	}
	return tokens->count - 1;
}

static int isSuiteCall(JsRunner *run, const char *name)
{
	return run->call(run->context, name, NULL, -1);
}

/* a call of the suite's, or of one of the file's functions, at the reader */
static void runCall(JsRunner *run, Reader *r)
{
	const char *name = at(r, 0)->text;
	Value *args;
	int n;

	r->i++;
	args = readArguments(r, &n);
	static int depth;	/* a file's function calling itself: run a few levels deep */

	if (!run->call(run->context, name, args, n)) {
		for (int f = 0; f < run->functionCount; f++) {
			Function *fn = &run->functions[f];

			if (strcmp(fn->name, name) != 0 || n < 1 || depth >= 8)
				continue;
			bind(&run->scope, fn->parameter, &args[0]);
			depth++;
			runCalls(run, r->tokens, fn->bodyStart, fn->bodyEnd);
			depth--;
			freeValue(&run->scope.values[run->scope.count - 1]);
			free(run->scope.names[--run->scope.count]);
		}
	}
	for (int k = 0; k < n; k++)
		freeValue(&args[k]);
	free(args);
}

static void runCalls(JsRunner *run, const Tokens *tokens, int start, int end)
{
	Reader r = { tokens, start, &run->scope, run->matches, run->context };

	while (r.i < end) {
		const Token *t = at(&r, 0);

		if (isIdentToken(t, "function") && at(&r, 1)->type == TokenIdent && isPunct(at(&r, 2), '(')) {
			/* a declaration: kept (with its first parameter) to be run when called, its body skipped */
			Function fn = { strdup(at(&r, 1)->text), NULL, 0, 0 };

			r.i += 3;
			if (at(&r, 0)->type == TokenIdent)
				fn.parameter = strdup(at(&r, 0)->text);
			while (!isPunct(at(&r, 0), '{') && at(&r, 0)->type != TokenEnd)
				r.i++;
			fn.bodyStart = r.i + 1;
			fn.bodyEnd = blockEnd(tokens, r.i);
			r.i = fn.bodyEnd + 1;
			if (fn.parameter && run->functionCount < 32 && !isSuiteCall(run, fn.name)) {
				run->functions[run->functionCount++] = fn;
			} else {
				free(fn.name);
				free(fn.parameter);
			}
			continue;
		}
		if (t->type == TokenIdent && isPunct(at(&r, 1), '(') && !(r.i > 0 && isPunct(at(&r, -1), '.'))) {
			int known = isSuiteCall(run, t->text);

			for (int f = 0; f < run->functionCount && !known; f++)
				known = strcmp(run->functions[f].name, t->text) == 0;
			if (known) {
				runCall(run, &r);
				continue;
			}
		}
		r.i++;
	}
}

static void freeRunner(JsRunner *run)
{
	for (int f = 0; f < run->functionCount; f++) {
		free(run->functions[f].name);
		free(run->functions[f].parameter);
	}
	run->functionCount = 0;
	freeScope(&run->scope);
}

/* the text of a document's scripts without src */
static char *scriptsOf(W_DomNode *document)
{
	size_t length = 0;
	char *text = calloc(1, 1);

	for (W_DomNode *n = document; n;) {
		if (W_DomIsHTML(n, "script") && W_DomAttributeValue(n, "src") == NULL) {
			for (W_DomNode *k = n->first; k; k = k->next) {
				if (k->type != W_DomText)
					continue;
				text = realloc(text, length + k->length + 2);
				memcpy(text + length, k->data, k->length);
				length += k->length;
				text[length++] = '\n';
				text[length] = 0;
			}
		}
		if (n->first) {
			n = n->first;
			continue;
		}
		while (n && !n->next)
			n = n->parent;
		if (n)
			n = n->next;
	}
	return text;
}

#endif
