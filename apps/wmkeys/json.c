/*
 * json.c -- JSON (RFC 8259) read into property lists, and written
 *
 * What the OAuth providers answer and what their consoles give is read
 * into libwings' property lists: objects as dictionaries, arrays as
 * arrays, strings as strings (escapes decoded to UTF-8, surrogate pairs
 * joined), numbers as the text of the number, true and false as "true"
 * and "false", null as an empty string. Nesting is bounded; anything
 * malformed is NULL. Base64url (RFC 4648, 5) both ways, for PKCE, the
 * grants and the payload of an ID token.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "broker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

typedef struct {
	const char *p, *end;
	Bool bad;
} Input;

static void skipSpace(Input *in)
{
	while (in->p < in->end && (*in->p == ' ' || *in->p == '\t' || *in->p == '\n' || *in->p == '\r'))
		in->p++;
}

static WMPropList *value(Input *in, int depth);

static int hex(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static Bool hex4(Input *in, unsigned *out)
{
	int i;

	*out = 0;
	if (in->end - in->p < 4)
		return False;
	for (i = 0; i < 4; i++) {
		int h = hex(in->p[i]);

		if (h < 0)
			return False;
		*out = *out * 16 + (unsigned)h;
	}
	in->p += 4;
	return True;
}

static void putUtf8(WMData *out, unsigned c)
{
	unsigned char b[4];
	int n;

	if (c < 0x80) {
		b[0] = (unsigned char)c;
		n = 1;
	} else if (c < 0x800) {
		b[0] = (unsigned char)(0xc0 | (c >> 6));
		b[1] = (unsigned char)(0x80 | (c & 0x3f));
		n = 2;
	} else if (c < 0x10000) {
		b[0] = (unsigned char)(0xe0 | (c >> 12));
		b[1] = (unsigned char)(0x80 | ((c >> 6) & 0x3f));
		b[2] = (unsigned char)(0x80 | (c & 0x3f));
		n = 3;
	} else {
		b[0] = (unsigned char)(0xf0 | (c >> 18));
		b[1] = (unsigned char)(0x80 | ((c >> 12) & 0x3f));
		b[2] = (unsigned char)(0x80 | ((c >> 6) & 0x3f));
		b[3] = (unsigned char)(0x80 | (c & 0x3f));
		n = 4;
	}
	WMAppendDataBytes(out, b, (unsigned)n);
}

/* a string, after its opening quote: new */
static char *string(Input *in)
{
	WMData *out = WMCreateDataWithCapacity(32);
	char zero = 0, *s;

	while (in->p < in->end && *in->p != '"') {
		unsigned char c = (unsigned char)*in->p++;

		if (c < 0x20) {
			in->bad = True;
			break;
		}
		if (c != '\\') {
			WMAppendDataBytes(out, &c, 1);
			continue;
		}
		if (in->p >= in->end) {
			in->bad = True;
			break;
		}
		c = (unsigned char)*in->p++;
		switch (c) {
		case '"': case '\\': case '/':
			WMAppendDataBytes(out, &c, 1);
			break;
		case 'b': WMAppendDataBytes(out, "\b", 1); break;
		case 'f': WMAppendDataBytes(out, "\f", 1); break;
		case 'n': WMAppendDataBytes(out, "\n", 1); break;
		case 'r': WMAppendDataBytes(out, "\r", 1); break;
		case 't': WMAppendDataBytes(out, "\t", 1); break;
		case 'u': {
			unsigned u, low;

			if (!hex4(in, &u)) {
				in->bad = True;
				break;
			}
			if (u >= 0xd800 && u < 0xdc00 && in->end - in->p >= 6 && in->p[0] == '\\' && in->p[1] == 'u') {
				const char *back = in->p;

				in->p += 2;
				if (hex4(in, &low) && low >= 0xdc00 && low < 0xe000)
					u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
				else
					in->p = back;
			}
			if (u >= 0xd800 && u < 0xe000)
				u = 0xfffd;	/* a lone surrogate: the replacement character */
			putUtf8(out, u);
			break;
		}
		default:
			in->bad = True;
		}
		if (in->bad)
			break;
	}
	if (in->p >= in->end)
		in->bad = True;
	else
		in->p++;	/* the closing quote */
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	memset((void *)WMDataBytes(out), 0, WMGetDataLength(out));	/* it may be a secret */
	WMReleaseData(out);
	return s;
}

static WMPropList *object(Input *in, int depth)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);

	skipSpace(in);
	if (in->p < in->end && *in->p == '}') {
		in->p++;
		return d;
	}
	while (!in->bad) {
		char *key;
		WMPropList *v;

		skipSpace(in);
		if (in->p >= in->end || *in->p != '"') {
			in->bad = True;
			break;
		}
		in->p++;
		key = string(in);
		skipSpace(in);
		if (in->bad || in->p >= in->end || *in->p != ':') {
			wfree(key);
			in->bad = True;
			break;
		}
		in->p++;
		v = value(in, depth + 1);
		if (v == NULL) {
			wfree(key);
			in->bad = True;
			break;
		}
		pl_put(d, key, v);
		wfree(key);
		skipSpace(in);
		if (in->p < in->end && *in->p == ',') {
			in->p++;
			continue;
		}
		if (in->p < in->end && *in->p == '}') {
			in->p++;
			return d;
		}
		in->bad = True;
	}
	WMReleasePropList(d);
	return NULL;
}

static WMPropList *array(Input *in, int depth)
{
	WMPropList *a = WMCreatePLArray(NULL);

	skipSpace(in);
	if (in->p < in->end && *in->p == ']') {
		in->p++;
		return a;
	}
	while (!in->bad) {
		WMPropList *v = value(in, depth + 1);

		if (v == NULL) {
			in->bad = True;
			break;
		}
		WMAddToPLArray(a, v);
		WMReleasePropList(v);
		skipSpace(in);
		if (in->p < in->end && *in->p == ',') {
			in->p++;
			continue;
		}
		if (in->p < in->end && *in->p == ']') {
			in->p++;
			return a;
		}
		in->bad = True;
	}
	WMReleasePropList(a);
	return NULL;
}

static Bool word(Input *in, const char *w)
{
	size_t n = strlen(w);

	if ((size_t)(in->end - in->p) < n || strncmp(in->p, w, n) != 0)
		return False;
	in->p += n;
	return True;
}

static WMPropList *value(Input *in, int depth)
{
	if (depth > MAX_DEPTH) {
		in->bad = True;
		return NULL;
	}
	skipSpace(in);
	if (in->p >= in->end) {
		in->bad = True;
		return NULL;
	}
	switch (*in->p) {
	case '{':
		in->p++;
		return object(in, depth);
	case '[':
		in->p++;
		return array(in, depth);
	case '"': {
		char *s;
		WMPropList *v;

		in->p++;
		s = string(in);
		v = in->bad ? NULL : pl_str(s);
		memset(s, 0, strlen(s));
		wfree(s);
		return v;
	}
	case 't':
		return word(in, "true") ? pl_str("true") : (in->bad = True, NULL);
	case 'f':
		return word(in, "false") ? pl_str("false") : (in->bad = True, NULL);
	case 'n':
		return word(in, "null") ? pl_str("") : (in->bad = True, NULL);
	default: {
		const char *start = in->p;
		char *num;
		WMPropList *v;

		if (*in->p == '-')
			in->p++;
		while (in->p < in->end && strchr("0123456789.eE+-", *in->p))
			in->p++;
		if (in->p == start || (in->p == start + 1 && *start == '-')) {
			in->bad = True;
			return NULL;
		}
		num = wmalloc((size_t)(in->p - start) + 1);
		memcpy(num, start, (size_t)(in->p - start));
		num[in->p - start] = 0;
		v = pl_str(num);
		wfree(num);
		return v;
	}
	}
}

WMPropList *json_parse(const char *text, size_t len)
{
	Input in = { text, text + len, False };
	WMPropList *v = value(&in, 0);

	skipSpace(&in);
	if (v && (in.bad || in.p != in.end)) {
		WMReleasePropList(v);
		v = NULL;
	}
	return v;
}

void json_append_string(WMData *out, const char *s)
{
	WMAppendDataBytes(out, "\"", 1);
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		char esc[8];

		if (c == '"' || c == '\\') {
			esc[0] = '\\';
			esc[1] = (char)c;
			WMAppendDataBytes(out, esc, 2);
		} else if (c < 0x20) {
			snprintf(esc, sizeof(esc), "\\u%04x", c);
			WMAppendDataBytes(out, esc, 6);
		} else {
			WMAppendDataBytes(out, &c, 1);
		}
	}
	WMAppendDataBytes(out, "\"", 1);
}

static const char b64url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

char *base64url_encode(const unsigned char *data, size_t len)
{
	char *out = wmalloc(len * 4 / 3 + 4), *o = out;
	size_t i;

	for (i = 0; i + 2 < len; i += 3) {
		unsigned v = ((unsigned)data[i] << 16) | ((unsigned)data[i + 1] << 8) | data[i + 2];

		*o++ = b64url[v >> 18];
		*o++ = b64url[(v >> 12) & 63];
		*o++ = b64url[(v >> 6) & 63];
		*o++ = b64url[v & 63];
	}
	if (len - i == 1) {
		unsigned v = (unsigned)data[i] << 16;

		*o++ = b64url[v >> 18];
		*o++ = b64url[(v >> 12) & 63];
	} else if (len - i == 2) {
		unsigned v = ((unsigned)data[i] << 16) | ((unsigned)data[i + 1] << 8);

		*o++ = b64url[v >> 18];
		*o++ = b64url[(v >> 12) & 63];
		*o++ = b64url[(v >> 6) & 63];
	}
	*o = 0;
	return out;
}

unsigned char *base64url_decode(const char *s, size_t *len)
{
	size_t n = strlen(s), i;
	unsigned char *out = wmalloc(n * 3 / 4 + 3);
	unsigned acc = 0;
	int bits = 0;

	*len = 0;
	for (i = 0; i < n; i++) {
		const char *at;
		int v;

		if (s[i] == '=')
			break;
		/* the plain alphabet's two letters too */
		if (s[i] == '+')
			v = 62;
		else if (s[i] == '/')
			v = 63;
		else if ((at = strchr(b64url, s[i])) != NULL && s[i])
			v = (int)(at - b64url);
		else {
			wfree(out);
			return NULL;
		}
		acc = ((acc << 6) | (unsigned)v) & 0x3fff;	/* never more than 14 bits wanted */
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out[(*len)++] = (unsigned char)(acc >> bits);
		}
	}
	out[*len] = 0;
	return out;
}
