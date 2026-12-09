/*
 * xml.c -- a small non validating XML reader and writer
 *
 * Enough for SVG icons and the .menu files of the Desktop Menu
 * Specification: elements, attributes quoted or not, the five named
 * entities and numeric ones (UTF-8), CDATA; comments, processing
 * instructions and the DOCTYPE (with its internal subset) are skipped.
 * The writer escapes &, <, > and quotes, and indents.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WXML.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void *xalloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (p == NULL)
		abort();
	return p;
}

static char *xstrndup(const char *s, size_t n)
{
	char *d = xalloc(n + 1);

	memcpy(d, s, n);
	return d;
}

void W_XMLFree(W_XMLNode *n)
{
	int i;

	if (n == NULL)
		return;
	for (i = 0; i < n->nKids; i++)
		W_XMLFree(n->kids[i]);
	for (i = 0; i < 2 * n->nAttrs; i++)
		free(n->attrs[i]);
	free(n->attrs);
	free(n->kids);
	free(n->name);
	free(n->text);
	free(n);
}

/* a code point as UTF-8 */
static char *putUTF8(char *d, unsigned long c)
{
	if (c < 0x80) {
		*d++ = (char)c;
	} else if (c < 0x800) {
		*d++ = (char)(0xc0 | (c >> 6));
		*d++ = (char)(0x80 | (c & 0x3f));
	} else if (c < 0x10000) {
		*d++ = (char)(0xe0 | (c >> 12));
		*d++ = (char)(0x80 | ((c >> 6) & 0x3f));
		*d++ = (char)(0x80 | (c & 0x3f));
	} else if (c < 0x110000) {
		*d++ = (char)(0xf0 | (c >> 18));
		*d++ = (char)(0x80 | ((c >> 12) & 0x3f));
		*d++ = (char)(0x80 | ((c >> 6) & 0x3f));
		*d++ = (char)(0x80 | (c & 0x3f));
	} else {
		*d++ = ' ';
	}
	return d;
}

/* resolves &amp; &lt; &gt; &quot; &apos; &#N; &#xN; */
static char *decodeEntities(const char *s, size_t n)
{
	/* &#xN; is never shorter than its UTF-8 (4 bytes at most for 6+ characters) */
	char *out = xalloc(n + 1), *d = out;
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] != '&') {
			*d++ = s[i];
			continue;
		}
		if (n - i >= 5 && strncmp(s + i, "&amp;", 5) == 0) {
			*d++ = '&';
			i += 4;
		} else if (n - i >= 4 && strncmp(s + i, "&lt;", 4) == 0) {
			*d++ = '<';
			i += 3;
		} else if (n - i >= 4 && strncmp(s + i, "&gt;", 4) == 0) {
			*d++ = '>';
			i += 3;
		} else if (n - i >= 6 && strncmp(s + i, "&quot;", 6) == 0) {
			*d++ = '"';
			i += 5;
		} else if (n - i >= 6 && strncmp(s + i, "&apos;", 6) == 0) {
			*d++ = '\'';
			i += 5;
		} else if (i + 2 < n && s[i + 1] == '#') {
			const char *semi = memchr(s + i, ';', n - i);
			unsigned long c = s[i + 2] == 'x' ? strtoul(s + i + 3, NULL, 16) : strtoul(s + i + 2, NULL, 10);

			if (semi == NULL || (size_t)(semi - (s + i)) < 4) {
				*d++ = '&';
				continue;
			}
			d = c > 0 ? putUTF8(d, c) : d;
			i = (size_t)(semi - s);
		} else {
			*d++ = '&';
		}
	}
	*d = 0;
	return out;
}

void W_XMLInsert(W_XMLNode *p, W_XMLNode *k, int at)
{
	int i;

	W_XMLDetach(k);
	if (p->nKids == p->capKids) {
		p->capKids = p->capKids ? p->capKids * 2 : 4;
		p->kids = realloc(p->kids, sizeof(W_XMLNode *) * (size_t)p->capKids);
		if (p->kids == NULL)
			abort();
	}
	if (at < 0 || at > p->nKids)
		at = p->nKids;
	for (i = p->nKids; i > at; i--)
		p->kids[i] = p->kids[i - 1];
	p->kids[at] = k;
	p->nKids++;
	k->parent = p;
}

int W_XMLIndex(W_XMLNode *n)
{
	int i;

	if (n->parent)
		for (i = 0; i < n->parent->nKids; i++)
			if (n->parent->kids[i] == n)
				return i;
	return -1;
}

void W_XMLDetach(W_XMLNode *n)
{
	int i = W_XMLIndex(n);

	if (i < 0)
		return;
	memmove(&n->parent->kids[i], &n->parent->kids[i + 1], sizeof(W_XMLNode *) * (size_t)(n->parent->nKids - i - 1));
	n->parent->nKids--;
	n->parent = NULL;
}

static void appendText(W_XMLNode *n, const char *s, size_t len)
{
	size_t old = n->text ? strlen(n->text) : 0;

	n->text = realloc(n->text, old + len + 1);
	if (n->text == NULL)
		abort();
	memcpy(n->text + old, s, len);
	n->text[old + len] = 0;
}

W_XMLNode *W_XMLParse(const char *s, size_t len)
{
	W_XMLNode *doc = xalloc(sizeof(W_XMLNode)), *cur = doc;
	size_t i = 0;

	doc->name = xstrndup("#document", 9);
	while (i < len) {
		if (s[i] != '<') {
			size_t j = i;

			while (j < len && s[j] != '<')
				j++;
			if (cur != doc) {
				char *t = decodeEntities(s + i, j - i);

				appendText(cur, t, strlen(t));
				free(t);
			}
			i = j;
			continue;
		}
		if (len - i >= 4 && strncmp(s + i, "<!--", 4) == 0) {
			const char *e = NULL;
			size_t k;

			for (k = i + 4; k + 3 <= len; k++)
				if (strncmp(s + k, "-->", 3) == 0) {
					e = s + k;
					break;
				}
			i = e ? (size_t)(e - s) + 3 : len;
		} else if (len - i >= 9 && strncmp(s + i, "<![CDATA[", 9) == 0) {
			size_t k, end = len;

			for (k = i + 9; k + 3 <= len; k++)
				if (strncmp(s + k, "]]>", 3) == 0) {
					end = k;
					break;
				}
			if (cur != doc)
				appendText(cur, s + i + 9, end - i - 9);
			i = end < len ? end + 3 : len;
		} else if (i + 1 < len && (s[i + 1] == '?' || s[i + 1] == '!')) {
			/* declarations; a DOCTYPE may hold [ ... ] */
			int depth = 0;

			for (i++; i < len; i++) {
				if (s[i] == '[')
					depth++;
				else if (s[i] == ']')
					depth--;
				else if (s[i] == '>' && depth <= 0)
					break;
			}
			i++;
		} else if (i + 1 < len && s[i + 1] == '/') {
			while (i < len && s[i] != '>')
				i++;
			i++;
			if (cur->parent)
				cur = cur->parent;
		} else {
			W_XMLNode *n = xalloc(sizeof(W_XMLNode));
			size_t j = i + 1;
			int cap = 0;
			int selfClose = 0;

			while (j < len && !isspace((unsigned char)s[j]) && s[j] != '>' && s[j] != '/')
				j++;
			n->name = xstrndup(s + i + 1, j - i - 1);
			for (;;) {
				size_t k;
				char q;

				while (j < len && isspace((unsigned char)s[j]))
					j++;
				if (j >= len)
					break;
				if (s[j] == '/') {
					selfClose = 1;
					j++;
					continue;
				}
				if (s[j] == '>') {
					j++;
					break;
				}
				k = j;
				while (j < len && s[j] != '=' && !isspace((unsigned char)s[j]) && s[j] != '>' && s[j] != '/')
					j++;
				if (j == k) {
					j++;	/* a stray character */
					continue;
				}
				if (n->nAttrs + 1 >= cap) {
					cap = cap ? cap * 2 : 8;
					n->attrs = realloc(n->attrs, sizeof(char *) * (size_t)(2 * cap + 1));
					if (n->attrs == NULL)
						abort();
				}
				n->attrs[2 * n->nAttrs] = xstrndup(s + k, j - k);
				while (j < len && isspace((unsigned char)s[j]))
					j++;
				if (j < len && s[j] == '=') {
					j++;
					while (j < len && isspace((unsigned char)s[j]))
						j++;
					q = j < len ? s[j] : 0;
					if (q == '"' || q == '\'') {
						size_t v = ++j;

						while (j < len && s[j] != q)
							j++;
						n->attrs[2 * n->nAttrs + 1] = decodeEntities(s + v, j - v);
						j++;
					} else {
						size_t v = j;

						while (j < len && !isspace((unsigned char)s[j]) && s[j] != '>')
							j++;
						n->attrs[2 * n->nAttrs + 1] = decodeEntities(s + v, j - v);
					}
				} else {
					n->attrs[2 * n->nAttrs + 1] = xstrndup("", 0);
				}
				n->nAttrs++;
			}
			if (n->attrs)
				n->attrs[2 * n->nAttrs] = NULL;
			W_XMLInsert(cur, n, -1);
			if (!selfClose)
				cur = n;
			i = j;
		}
	}
	return doc;
}

W_XMLNode *W_XMLReadFile(const char *path)
{
	FILE *f = fopen(path, "rb");
	char *data = NULL;
	size_t len = 0, cap = 0, got;
	W_XMLNode *doc;

	if (f == NULL)
		return NULL;
	do {
		if (len + 4096 > cap) {
			cap = cap ? cap * 2 : 8192;
			data = realloc(data, cap);
			if (data == NULL)
				abort();
		}
		got = fread(data + len, 1, cap - len, f);
		len += got;
	} while (got > 0 && len < (64u << 20));
	fclose(f);
	doc = W_XMLParse(data ? data : "", len);
	free(data);
	return doc;
}

W_XMLNode *W_XMLRootElement(W_XMLNode *doc)
{
	return doc && doc->nKids > 0 ? doc->kids[0] : NULL;
}

const char *W_XMLAttr(W_XMLNode *n, const char *name)
{
	int i;

	for (i = 0; i < n->nAttrs; i++)
		if (strcmp(n->attrs[2 * i], name) == 0)
			return n->attrs[2 * i + 1];
	return NULL;
}

void W_XMLSetAttr(W_XMLNode *n, const char *name, const char *value)
{
	int i;

	for (i = 0; i < n->nAttrs; i++)
		if (strcmp(n->attrs[2 * i], name) == 0) {
			free(n->attrs[2 * i + 1]);
			n->attrs[2 * i + 1] = xstrndup(value, strlen(value));
			return;
		}
	n->attrs = realloc(n->attrs, sizeof(char *) * (size_t)(2 * (n->nAttrs + 1) + 1));
	if (n->attrs == NULL)
		abort();
	n->attrs[2 * n->nAttrs] = xstrndup(name, strlen(name));
	n->attrs[2 * n->nAttrs + 1] = xstrndup(value, strlen(value));
	n->nAttrs++;
	n->attrs[2 * n->nAttrs] = NULL;
}

char *W_XMLText(W_XMLNode *n)
{
	const char *s = n && n->text ? n->text : "", *e;

	while (*s && isspace((unsigned char)*s))
		s++;
	e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		e--;
	return xstrndup(s, (size_t)(e - s));
}

void W_XMLSetText(W_XMLNode *n, const char *text)
{
	free(n->text);
	n->text = text ? xstrndup(text, strlen(text)) : NULL;
}

W_XMLNode *W_XMLNew(W_XMLNode *parent, const char *name)
{
	W_XMLNode *n = xalloc(sizeof(W_XMLNode));

	n->name = xstrndup(name, strlen(name));
	if (parent)
		W_XMLInsert(parent, n, -1);
	return n;
}

W_XMLNode *W_XMLNewText(W_XMLNode *parent, const char *name, const char *text)
{
	W_XMLNode *n = W_XMLNew(parent, name);

	W_XMLSetText(n, text);
	return n;
}

/* --- writing ------------------------------------------------------------ */

typedef struct {
	char *s;
	size_t len, cap;
} Buf;

static void put(Buf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		while (b->len + n + 1 > b->cap)
			b->cap = b->cap ? b->cap * 2 : 1024;
		b->s = realloc(b->s, b->cap);
		if (b->s == NULL)
			abort();
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

static void puts_(Buf *b, const char *s)
{
	put(b, s, strlen(s));
}

static void escaped(Buf *b, const char *s, int quotes)
{
	for (; *s; s++) {
		switch (*s) {
		case '&':
			puts_(b, "&amp;");
			break;
		case '<':
			puts_(b, "&lt;");
			break;
		case '>':
			puts_(b, "&gt;");
			break;
		case '"':
			puts_(b, quotes ? "&quot;" : "\"");
			break;
		default:
			put(b, s, 1);
		}
	}
}

static void writeNode(Buf *b, W_XMLNode *n, int depth)
{
	int i;
	char *text;

	for (i = 0; i < depth; i++)
		puts_(b, "  ");
	puts_(b, "<");
	puts_(b, n->name);
	for (i = 0; i < n->nAttrs; i++) {
		puts_(b, " ");
		puts_(b, n->attrs[2 * i]);
		puts_(b, "=\"");
		escaped(b, n->attrs[2 * i + 1], 1);
		puts_(b, "\"");
	}
	if (n->nKids > 0) {
		puts_(b, ">\n");
		for (i = 0; i < n->nKids; i++)
			writeNode(b, n->kids[i], depth + 1);
		for (i = 0; i < depth; i++)
			puts_(b, "  ");
		puts_(b, "</");
		puts_(b, n->name);
		puts_(b, ">\n");
		return;
	}
	text = W_XMLText(n);
	if (*text == 0) {
		puts_(b, "/>\n");
	} else {
		puts_(b, ">");
		escaped(b, text, 0);
		puts_(b, "</");
		puts_(b, n->name);
		puts_(b, ">\n");
	}
	free(text);
}

char *W_XMLWrite(W_XMLNode *root, const char *doctype)
{
	Buf b = { NULL, 0, 0 };

	if (doctype) {
		puts_(&b, doctype);
		puts_(&b, "\n");
	}
	if (root)
		writeNode(&b, root, 0);
	if (b.s == NULL)
		put(&b, "", 0);
	return b.s;
}

int W_XMLWriteFile(W_XMLNode *root, const char *doctype, const char *path)
{
	char *text = W_XMLWrite(root, doctype), *tmp = xalloc(strlen(path) + 8);
	FILE *f;
	int ok;

	sprintf(tmp, "%s.XXXXXX", path);
	{
		int fd = mkstemp(tmp);

		f = fd >= 0 ? fdopen(fd, "w") : NULL;
		if (f == NULL && fd >= 0)
			close(fd);
	}
	if (f == NULL) {
		free(text);
		free(tmp);
		return -1;
	}
	ok = fputs(text, f) >= 0;
	ok = fclose(f) == 0 && ok;
	if (ok)
		ok = rename(tmp, path) == 0;
	if (!ok)
		unlink(tmp);
	free(text);
	free(tmp);
	return ok ? 0 : -1;
}
