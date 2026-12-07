/*
 * json.h -- JSON read into a tree, for the tests that take their cases from
 * JSON files (the html5lib tests)
 *
 * Strings are kept as UTF-8 with their length; a lone surrogate escape
 * (\uD800 alone) cannot be UTF-8 and marks the string (loneSurrogate).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef TESTS_JSON_H
#define TESTS_JSON_H

#include <stdlib.h>
#include <string.h>

typedef enum { JSON_NULL, JSON_FALSE, JSON_TRUE, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

typedef struct Json {
	JsonType type;
	double number;
	char *string;		/* JSON_STRING: UTF-8; also the key of an object's member */
	size_t length;
	int loneSurrogate;
	char *key;		/* a member of an object: its name */
	struct Json **items;	/* an array's items, an object's members */
	int count;
} Json;

typedef struct {
	const char *s;
	int failed;
} JsonReader;

static inline void jsonSkip(JsonReader *r)
{
	while (*r->s == ' ' || *r->s == '\t' || *r->s == '\n' || *r->s == '\r')
		r->s++;
}

static inline size_t jsonPutUTF8(char *out, unsigned c)
{
	if (c < 0x80) {
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		out[0] = (char)(0xC0 | c >> 6);
		out[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if (c < 0x10000) {
		out[0] = (char)(0xE0 | c >> 12);
		out[1] = (char)(0x80 | (c >> 6 & 0x3F));
		out[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | c >> 18);
	out[1] = (char)(0x80 | (c >> 12 & 0x3F));
	out[2] = (char)(0x80 | (c >> 6 & 0x3F));
	out[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

static inline unsigned jsonHex4(const char *s, int *ok)
{
	unsigned v = 0;

	for (int i = 0; i < 4; i++) {
		char c = s[i];

		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (unsigned)(c - 'A' + 10);
		else
			*ok = 0;
	}
	return v;
}

/*
 * \uXXXX escapes in s (n bytes) decoded into out (as long at least); its length. A string of the html5lib tests
 * marked doubleEscaped holds them once more after the JSON is read. A lone surrogate sets *lone.
 */
static inline size_t jsonUnescapeU(const char *s, size_t n, char *out, int *lone)
{
	size_t o = 0;

	for (size_t i = 0; i < n;) {
		int ok = 1;

		if (s[i] == '\\' && i + 6 <= n && s[i + 1] == 'u') {
			unsigned c = jsonHex4(s + i + 2, &ok);

			if (ok) {
				i += 6;
				if (c >= 0xD800 && c <= 0xDBFF && i + 6 <= n && s[i] == '\\' && s[i + 1] == 'u') {
					unsigned d = jsonHex4(s + i + 2, &ok);

					if (ok && d >= 0xDC00 && d <= 0xDFFF) {
						c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
						i += 6;
					}
				}
				if (c >= 0xD800 && c <= 0xDFFF)
					*lone = 1;
				o += jsonPutUTF8(out + o, c);
				continue;
			}
		}
		out[o++] = s[i++];
	}
	return o;
}

static inline Json *jsonValue(JsonReader *r);

static inline Json *jsonNew(JsonType type)
{
	Json *j = calloc(1, sizeof(Json));

	j->type = type;
	return j;
}

static inline void jsonAdd(Json *j, Json *item)
{
	j->items = realloc(j->items, sizeof(Json *) * (size_t)(j->count + 1));
	j->items[j->count++] = item;
}

static inline char *jsonString(JsonReader *r, size_t *length, int *lone)
{
	const char *start = ++r->s;
	char *out;
	size_t o = 0;

	while (*r->s && *r->s != '"')
		r->s += *r->s == '\\' && r->s[1] ? 2 : 1;
	out = malloc((size_t)(r->s - start) * 2 + 1);
	for (const char *p = start; p < r->s;) {
		if (*p != '\\') {
			out[o++] = *p++;
			continue;
		}
		p++;
		switch (*p) {
		case 'n': out[o++] = '\n'; p++; break;
		case 't': out[o++] = '\t'; p++; break;
		case 'r': out[o++] = '\r'; p++; break;
		case 'b': out[o++] = '\b'; p++; break;
		case 'f': out[o++] = '\f'; p++; break;
		case 'u': {
			/* this escape, and the next one too when the two are a surrogate pair */
			size_t used = 6;
			int ok = 1;
			unsigned c = jsonHex4(p + 1, &ok);

			if (ok && c >= 0xD800 && c <= 0xDBFF && p + 11 <= r->s && p[5] == '\\' && p[6] == 'u')
				used = 12;
			o += jsonUnescapeU(p - 1, used, out + o, lone);
			p += used - 1;
			break;
		}
		default: out[o++] = *p++; break;
		}
	}
	out[o] = 0;
	if (*r->s == '"')
		r->s++;
	else
		r->failed = 1;
	*length = o;
	return out;
}

static inline Json *jsonValue(JsonReader *r)
{
	Json *j;

	jsonSkip(r);
	if (*r->s == '{' || *r->s == '[') {
		int object = *r->s == '{';
		char close = object ? '}' : ']';

		j = jsonNew(object ? JSON_OBJECT : JSON_ARRAY);
		r->s++;
		jsonSkip(r);
		while (*r->s && *r->s != close && !r->failed) {
			char *key = NULL;
			Json *item;

			if (object) {
				size_t n;
				int lone = 0;

				jsonSkip(r);
				key = jsonString(r, &n, &lone);
				jsonSkip(r);
				if (*r->s == ':')
					r->s++;
			}
			item = jsonValue(r);
			item->key = key;
			jsonAdd(j, item);
			jsonSkip(r);
			if (*r->s == ',')
				r->s++;
			jsonSkip(r);
		}
		if (*r->s == close)
			r->s++;
		else
			r->failed = 1;
		return j;
	}
	if (*r->s == '"') {
		j = jsonNew(JSON_STRING);
		j->string = jsonString(r, &j->length, &j->loneSurrogate);
		return j;
	}
	if (strncmp(r->s, "true", 4) == 0) {
		r->s += 4;
		return jsonNew(JSON_TRUE);
	}
	if (strncmp(r->s, "false", 5) == 0) {
		r->s += 5;
		return jsonNew(JSON_FALSE);
	}
	if (strncmp(r->s, "null", 4) == 0) {
		r->s += 4;
		return jsonNew(JSON_NULL);
	}
	j = jsonNew(JSON_NUMBER);
	{
		char *end;

		j->number = strtod(r->s, &end);
		if (end == r->s)
			r->failed = 1;
		r->s = end;
	}
	return j;
}

static inline Json *jsonParse(const char *text)
{
	JsonReader r = { text, 0 };
	Json *j = jsonValue(&r);

	if (r.failed)
		j->type = JSON_NULL;
	return j;
}

static inline void jsonFree(Json *j)
{
	if (j == NULL)
		return;
	for (int i = 0; i < j->count; i++)
		jsonFree(j->items[i]);
	free(j->items);
	free(j->string);
	free(j->key);
	free(j);
}

/* an object's member by its name; NULL when it has none */
static inline Json *jsonGet(const Json *j, const char *key)
{
	for (int i = 0; j && j->type == JSON_OBJECT && i < j->count; i++)
		if (strcmp(j->items[i]->key, key) == 0)
			return j->items[i];
	return NULL;
}

#endif
