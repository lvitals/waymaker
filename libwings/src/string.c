/*
 * string.c -- string and UTF-8 helpers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

WMRange wmkrange(int start, int count)
{
	WMRange range;

	range.position = start;
	range.count = count;
	return range;
}

char *wstrdup(const char *str)
{
	if (str == NULL)
		return NULL;
	return wstrndup(str, strlen(str));
}

char *wstrndup(const char *str, size_t len)
{
	char *copy;
	size_t n = 0;

	if (str == NULL)
		return NULL;
	while (n < len && str[n])
		n++;
	copy = wmalloc(n + 1);
	memcpy(copy, str, n);
	copy[n] = 0;
	return copy;
}

char *wstrconcat(const char *str1, const char *str2)
{
	size_t l1, l2;
	char *str;

	if (!str1 && !str2)
		return NULL;
	if (!str1)
		return wstrdup(str2);
	if (!str2)
		return wstrdup(str1);
	l1 = strlen(str1);
	l2 = strlen(str2);
	str = wmalloc(l1 + l2 + 1);
	memcpy(str, str1, l1);
	memcpy(str + l1, str2, l2 + 1);
	return str;
}

char *wstrappend(char *dst, const char *src)
{
	size_t l1, l2;

	if (src == NULL || *src == 0)
		return dst;
	if (dst == NULL)
		return wstrdup(src);
	l1 = strlen(dst);
	l2 = strlen(src);
	dst = wrealloc(dst, l1 + l2 + 1);
	memcpy(dst + l1, src, l2 + 1);
	return dst;
}

size_t wstrlcpy(char *dst, const char *src, size_t siz)
{
	size_t len = strlen(src);

	if (siz > 0) {
		size_t n = len >= siz ? siz - 1 : len;
		memcpy(dst, src, n);
		dst[n] = 0;
	}
	return len;
}

size_t wstrlcat(char *dst, const char *src, size_t siz)
{
	size_t dlen = 0;

	while (dlen < siz && dst[dlen])
		dlen++;
	if (dlen == siz)
		return siz + strlen(src);
	return dlen + wstrlcpy(dst + dlen, src, siz - dlen);
}

char *wtrimspace(const char *s)
{
	const char *t;

	if (s == NULL)
		return NULL;
	while (isspace((unsigned char)*s))
		s++;
	t = s + strlen(s);
	while (t > s && isspace((unsigned char)t[-1]))
		t--;
	return wstrndup(s, (size_t)(t - s));
}

char *wshellquote(const char *s)
{
	size_t len = 2, i;
	const char *p;
	char *q, *out;

	for (p = s; *p; p++)
		len += (*p == '\'') ? 4 : 1;
	out = q = wmalloc(len + 1);
	*q++ = '\'';
	for (i = 0; s[i]; i++) {
		if (s[i] == '\'') {
			memcpy(q, "'\\''", 4);
			q += 4;
		} else {
			*q++ = s[i];
		}
	}
	*q++ = '\'';
	*q = 0;
	return out;
}

char *wstrprintf(const char *fmt, ...)
{
	va_list ap;
	int n;
	char *buf, small[256];

	va_start(ap, fmt);
	n = vsnprintf(small, sizeof(small), fmt, ap);
	va_end(ap);
	if (n < 0)
		return NULL;
	if ((size_t)n < sizeof(small))
		return wstrndup(small, (size_t)n);
	buf = wmalloc((size_t)n + 1);
	va_start(ap, fmt);
	vsnprintf(buf, (size_t)n + 1, fmt, ap);
	va_end(ap);
	return buf;
}

/* --- command line tokens ------------------------------------------- */

static char *nextToken(const char **src)
{
	const char *p = *src;
	char *tok;
	size_t len = 0, cap = 16;
	int quote = 0;

	while (*p && isspace((unsigned char)*p))
		p++;
	if (*p == 0) {
		*src = p;
		return NULL;
	}
	tok = wmalloc(cap);
	while (*p) {
		char c = *p;

		if (quote) {
			if (c == quote) {
				quote = 0;
				p++;
				continue;
			}
			if (c == '\\' && quote == '"' && p[1]) {
				p++;
				c = *p;
			}
		} else {
			if (isspace((unsigned char)c))
				break;
			if (c == '"' || c == '\'') {
				quote = c;
				p++;
				continue;
			}
			if (c == '\\' && p[1]) {
				p++;
				c = *p;
			}
		}
		if (len + 2 > cap) {
			cap *= 2;
			tok = wrealloc(tok, cap);
		}
		tok[len++] = c;
		p++;
	}
	tok[len] = 0;
	*src = p;
	return tok;
}

void wtokensplit(char *command, char ***argv, int *argc)
{
	const char *p = command;
	char *tok;
	int n = 0, cap = 4;
	char **list = wmalloc(sizeof(char *) * (size_t)cap);

	while ((tok = nextToken(&p)) != NULL) {
		if (n + 1 >= cap) {
			cap *= 2;
			list = wrealloc(list, sizeof(char *) * (size_t)cap);
		}
		list[n++] = tok;
	}
	list[n] = NULL;
	*argv = list;
	*argc = n;
}

char *wtokenjoin(char **list, int count)
{
	char *out = NULL;
	int i;

	for (i = 0; i < count; i++) {
		char *q;

		if (strpbrk(list[i], " \t\n'\"\\") != NULL)
			q = wshellquote(list[i]);
		else
			q = wstrdup(list[i]);
		if (out)
			out = wstrappend(out, " ");
		out = wstrappend(out, q);
		wfree(q);
	}
	return out ? out : wstrdup("");
}

void wtokenfree(char **tokens, int count)
{
	int i;

	if (tokens == NULL)
		return;
	for (i = 0; i < count; i++)
		wfree(tokens[i]);
	wfree(tokens);
}

/* --- UTF-8 ---------------------------------------------------------- */

int wutf8_decode(const char *str, size_t len, unsigned int *codepoint)
{
	const unsigned char *s = (const unsigned char *)str;
	unsigned int cp;
	int n, i;

	if (len == 0) {
		*codepoint = 0;
		return 0;
	}
	if (s[0] < 0x80) {
		*codepoint = s[0];
		return 1;
	} else if ((s[0] & 0xE0) == 0xC0) {
		n = 2;
		cp = s[0] & 0x1F;
	} else if ((s[0] & 0xF0) == 0xE0) {
		n = 3;
		cp = s[0] & 0x0F;
	} else if ((s[0] & 0xF8) == 0xF0) {
		n = 4;
		cp = s[0] & 0x07;
	} else {
		*codepoint = 0xFFFD;
		return 1;
	}
	if ((size_t)n > len) {
		*codepoint = 0xFFFD;
		return 1;
	}
	for (i = 1; i < n; i++) {
		if ((s[i] & 0xC0) != 0x80) {
			*codepoint = 0xFFFD;
			return i;
		}
		cp = (cp << 6) | (s[i] & 0x3F);
	}
	/* reject overlong forms and surrogates */
	if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) ||
	    cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		cp = 0xFFFD;
	*codepoint = cp;
	return n;
}

int wutf8_encode(unsigned int cp, char out[4])
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	} else if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	} else if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	} else if (cp <= 0x10FFFF) {
		out[0] = (char)(0xF0 | (cp >> 18));
		out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[3] = (char)(0x80 | (cp & 0x3F));
		return 4;
	}
	return wutf8_encode(0xFFFD, out);
}

int wutf8_next(const char *s, size_t len)
{
	unsigned int cp;

	return wutf8_decode(s, len, &cp);
}

int wutf8_prev(const char *s, size_t pos)
{
	size_t i = pos;

	if (pos == 0)
		return 0;
	i--;
	while (i > 0 && (((unsigned char)s[i]) & 0xC0) == 0x80 && pos - i < 4)
		i--;
	return (int)(pos - i);
}

char *wutf8_valid(const char *s)
{
	size_t len = strlen(s), i = 0, n = 0;
	char *out = wmalloc(len * 3 + 1);	/* a bad byte (1) becomes U+FFFD (3) */

	while (i < len) {
		unsigned int cp;
		int k = wutf8_decode(s + i, len - i, &cp);

		if (k <= 0)
			break;
		if (cp == 0xFFFD && !((unsigned char)s[i] == 0xEF && k == 3)) {
			n += (size_t)wutf8_encode(0xFFFD, out + n);	/* not the character itself: a bad sequence */
		} else {
			memcpy(out + n, s + i, (size_t)k);
			n += (size_t)k;
		}
		i += (size_t)k;
	}
	out[n] = 0;
	return out;
}

size_t wutf8_length(const char *s)
{
	size_t n = 0, len = strlen(s), i = 0;

	while (i < len) {
		i += (size_t)wutf8_next(s + i, len - i);
		n++;
	}
	return n;
}
