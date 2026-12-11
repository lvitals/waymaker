/*
 * url.c -- URL references resolved, data: URLs read
 *
 * Resolution (RFC 3986, 5.2): the reference and the base split into
 * scheme, authority, path, query and fragment (3, the regular expression
 * of appendix B); the target's parts taken from the reference or the base
 * by 5.2.2, paths merged (5.2.3) and their dot segments removed (5.2.4),
 * then put together again (5.3). Before that, the clean-up the WHATWG URL
 * Standard does on what a document writes: the C0 controls and spaces
 * around trimmed, tabs and line breaks dropped, and in the special
 * schemes (http, https, ws, wss, ftp, file) a backslash taken as a slash.
 *
 * data: URLs (Fetch Standard, the data: URL processor): the media type
 * before the first comma, the body after it percent-decoded, then
 * decoded as forgiving base64 when the media type ends in ";base64".
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "urlP.h"

#include "webbaseP.h"
#include <string.h>
#include <strings.h>

typedef struct {
	const char *scheme, *authority, *path, *query, *fragment;
	size_t schemeLength, authorityLength, pathLength, queryLength, fragmentLength;
	int hasScheme, hasAuthority, hasQuery, hasFragment;
} Parts;

/* a growing string */
typedef struct {
	char *text;
	size_t length, capacity;
} Buffer;

static void append(Buffer *b, const char *s, size_t n)
{
	if (b->length + n + 1 > b->capacity) {
		while (b->length + n + 1 > b->capacity)
			b->capacity = b->capacity ? b->capacity * 2 : 64;
		b->text = SX_Realloc(b->text, b->capacity);
	}
	memcpy(b->text + b->length, s, n);
	b->length += n;
	b->text[b->length] = 0;
}

static int isAlpha(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* the length of a scheme the text starts with, its colon not counted; 0 none (3.1) */
static size_t schemeLength(const char *s)
{
	size_t n = 0;

	if (!isAlpha((unsigned char)s[0]))
		return 0;
	while (isAlpha((unsigned char)s[n]) || (s[n] >= '0' && s[n] <= '9') || s[n] == '+' || s[n] == '-' || s[n] == '.')
		n++;
	return s[n] == ':' ? n : 0;
}

int W_URLIsAbsolute(const char *reference)
{
	while (*reference && (unsigned char)*reference <= ' ')
		reference++;
	return schemeLength(reference) > 0;
}

static int special(const char *scheme, size_t n)
{
	static const char *const names[] = { "http", "https", "ws", "wss", "ftp", "file" };

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		size_t k = 0;

		while (k < n && names[i][k] && lower((unsigned char)scheme[k]) == names[i][k])
			k++;
		if (k == n && names[i][k] == 0)
			return 1;
	}
	return 0;
}

/*
 * What a document writes, cleaned up as the URL Standard's parser does
 * (4.4: leading and trailing C0 controls and spaces, every tab and line
 * break; a backslash a slash where the scheme, its own or the base's,
 * is special): a new string
 */
static char *cleanUp(const char *s, int baseSpecial)
{
	size_t n = strlen(s), scheme;
	char *out, *o;
	int slashes;

	while (n && (unsigned char)*s <= ' ')
		s++, n--;
	while (n && (unsigned char)s[n - 1] <= ' ')
		n--;
	out = o = SX_Alloc(n + 1);
	for (size_t i = 0; i < n; i++)
		if (s[i] != '\t' && s[i] != '\n' && s[i] != '\r')
			*o++ = s[i];
	*o = 0;
	scheme = schemeLength(out);
	slashes = scheme ? special(out, scheme) : baseSpecial;
	if (slashes)
		for (o = out; *o && *o != '?' && *o != '#'; o++)
			if (*o == '\\')
				*o = '/';
	return out;
}

/* the parts of a URL reference (appendix B) */
static void split(const char *s, Parts *p)
{
	size_t n;

	memset(p, 0, sizeof(*p));
	if ((n = schemeLength(s)) > 0) {
		p->hasScheme = 1;
		p->scheme = s;
		p->schemeLength = n;
		s += n + 1;
	}
	if (s[0] == '/' && s[1] == '/') {
		p->hasAuthority = 1;
		p->authority = s += 2;
		n = strcspn(s, "/?#");
		p->authorityLength = n;
		s += n;
	}
	p->path = s;
	p->pathLength = strcspn(s, "?#");
	s += p->pathLength;
	if (*s == '?') {
		p->hasQuery = 1;
		p->query = ++s;
		p->queryLength = strcspn(s, "#");
		s += p->queryLength;
	}
	if (*s == '#') {
		p->hasFragment = 1;
		p->fragment = s + 1;
		p->fragmentLength = strlen(s + 1);
	}
}

/* 5.2.4: the dot segments of a path removed, the result appended to out */
static void removeDotSegments(const char *path, size_t n, Buffer *out)
{
	Buffer b = { 0 };
	size_t i = 0;

	append(&b, "", 0);
	while (i < n) {
		const char *in = path + i;
		size_t left = n - i;

		if (left >= 3 && strncmp(in, "../", 3) == 0) {
			i += 3;
		} else if (left >= 2 && strncmp(in, "./", 2) == 0) {
			i += 2;
		} else if (left >= 3 && strncmp(in, "/./", 3) == 0) {
			i += 2;
		} else if (left == 2 && strncmp(in, "/.", 2) == 0) {
			i += 1;
			/* "/." at the end: "/" */
			append(&b, "/", 1);
			i += 1;
		} else if ((left >= 4 && strncmp(in, "/../", 4) == 0) || (left == 3 && strncmp(in, "/..", 3) == 0)) {
			/* the last segment of the output removed */
			while (b.length && b.text[b.length - 1] != '/')
				b.length--;
			if (b.length)
				b.length--;
			b.text[b.length] = 0;
			if (left == 3) {
				append(&b, "/", 1);
				i += 3;
			} else {
				i += 3;
			}
		} else if ((left == 1 && in[0] == '.') || (left == 2 && strncmp(in, "..", 2) == 0)) {
			i = n;
		} else {
			/* the first segment, its "/" if any, to the output */
			size_t k = in[0] == '/' ? 1 : 0;

			while (k < left && in[k] != '/')
				k++;
			append(&b, in, k);
			i += k;
		}
	}
	append(out, b.text, b.length);
	SX_Free(b.text);
}

char *W_ResolveURL(const char *base, const char *reference)
{
	char *cleanBase = base ? cleanUp(base, 0) : NULL;
	char *ref;
	Parts r, b;
	Buffer out = { 0 };

	if (cleanBase) {
		split(cleanBase, &b);
		ref = cleanUp(reference, b.hasScheme && special(b.scheme, b.schemeLength));
	} else {
		ref = cleanUp(reference, 0);
	}
	split(ref, &r);
	if (cleanBase == NULL || r.hasScheme || !b.hasScheme) {
		/* nothing to resolve against (a base without a scheme is not one) */
		SX_Free(cleanBase);
		if (r.hasScheme) {
			/* its own dot segments removed all the same (5.2.2) */
			append(&out, r.scheme, r.schemeLength + 1);
			if (r.hasAuthority) {
				append(&out, "//", 2);
				append(&out, r.authority, r.authorityLength);
			}
			removeDotSegments(r.path, r.pathLength, &out);
			if (r.hasQuery) {
				append(&out, "?", 1);
				append(&out, r.query, r.queryLength);
			}
			if (r.hasFragment) {
				append(&out, "#", 1);
				append(&out, r.fragment, r.fragmentLength);
			}
			SX_Free(ref);
			return out.text;
		}
		return ref;
	}
	/* 5.2.2, the target put together as 5.3 does */
	append(&out, b.scheme, b.schemeLength + 1);
	if (r.hasAuthority) {
		append(&out, "//", 2);
		append(&out, r.authority, r.authorityLength);
		removeDotSegments(r.path, r.pathLength, &out);
		if (r.hasQuery) {
			append(&out, "?", 1);
			append(&out, r.query, r.queryLength);
		}
	} else {
		if (b.hasAuthority) {
			append(&out, "//", 2);
			append(&out, b.authority, b.authorityLength);
		}
		if (r.pathLength == 0) {
			append(&out, b.path, b.pathLength);
			if (r.hasQuery) {
				append(&out, "?", 1);
				append(&out, r.query, r.queryLength);
			} else if (b.hasQuery) {
				append(&out, "?", 1);
				append(&out, b.query, b.queryLength);
			}
		} else {
			if (r.path[0] == '/') {
				removeDotSegments(r.path, r.pathLength, &out);
			} else {
				/* 5.2.3: merged with the base's path up to its last "/" */
				Buffer merged = { 0 };
				size_t keep = b.pathLength;

				if (b.hasAuthority && b.pathLength == 0) {
					append(&merged, "/", 1);
				} else {
					while (keep && b.path[keep - 1] != '/')
						keep--;
					append(&merged, b.path, keep);
				}
				append(&merged, r.path, r.pathLength);
				removeDotSegments(merged.text, merged.length, &out);
				SX_Free(merged.text);
			}
			if (r.hasQuery) {
				append(&out, "?", 1);
				append(&out, r.query, r.queryLength);
			}
		}
	}
	if (r.hasFragment) {
		append(&out, "#", 1);
		append(&out, r.fragment, r.fragmentLength);
	}
	SX_Free(ref);
	SX_Free(cleanBase);
	return out.text;
}

static int hexValue(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = lower(c);
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int base64Value(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	return c == '+' ? 62 : c == '/' ? 63 : -1;
}

static int asciiSpace(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

/* forgiving-base64 decode (Infra Standard, 4.6), in place: the count of bytes, -1 failure */
static long forgivingBase64(unsigned char *s, size_t n)
{
	size_t k = 0, out = 0;
	unsigned bits = 0;
	int have = 0;

	for (size_t i = 0; i < n; i++)
		if (!asciiSpace(s[i]))
			s[k++] = s[i];
	if (k % 4 == 0 && k && s[k - 1] == '=') {
		k--;
		if (k && s[k - 1] == '=')
			k--;
	}
	if (k % 4 == 1)
		return -1;
	for (size_t i = 0; i < k; i++) {
		int v = base64Value(s[i]);

		if (v < 0)
			return -1;
		bits = bits << 6 | (unsigned)v;
		have += 6;
		if (have >= 8) {
			have -= 8;
			s[out++] = (unsigned char)(bits >> have);
		}
	}
	return (long)out;
}

unsigned char *W_ReadDataURL(const char *url, size_t *size, char **type)
{
	const char *comma, *end;
	size_t typeStart, typeEnd;
	unsigned char *body;
	size_t n = 0;
	int base64 = 0;

	while (*url && (unsigned char)*url <= ' ')
		url++;
	if (strncasecmp(url, "data:", 5) != 0)
		return NULL;
	url += 5;
	end = url + strlen(url);
	while (end > url && (unsigned char)end[-1] <= ' ')
		end--;
	/* the fragment is not part of the data */
	{
		const char *hash = memchr(url, '#', (size_t)(end - url));

		if (hash)
			end = hash;
	}
	comma = memchr(url, ',', (size_t)(end - url));
	if (comma == NULL)
		return NULL;
	typeStart = 0;
	typeEnd = (size_t)(comma - url);
	while (typeStart < typeEnd && asciiSpace((unsigned char)url[typeStart]))
		typeStart++;
	while (typeEnd > typeStart && asciiSpace((unsigned char)url[typeEnd - 1]))
		typeEnd--;
	/* ";base64" at its end, spaces before the "base64" allowed */
	{
		size_t e = typeEnd;

		if (e - typeStart >= 6 && strncasecmp(url + e - 6, "base64", 6) == 0) {
			size_t s = e - 6;

			while (s > typeStart && asciiSpace((unsigned char)url[s - 1]))
				s--;
			if (s > typeStart && url[s - 1] == ';') {
				base64 = 1;
				typeEnd = s - 1;
				while (typeEnd > typeStart && asciiSpace((unsigned char)url[typeEnd - 1]))
					typeEnd--;
			}
		}
	}
	/* the body percent-decoded */
	body = SX_Alloc((size_t)(end - comma));
	for (const char *s = comma + 1; s < end; s++) {
		int h, l;

		if (*s == '%' && s + 2 < end && (h = hexValue((unsigned char)s[1])) >= 0
		    && (l = hexValue((unsigned char)s[2])) >= 0) {
			body[n++] = (unsigned char)(h << 4 | l);
			s += 2;
		} else {
			body[n++] = (unsigned char)*s;
		}
	}
	if (base64) {
		long decoded = forgivingBase64(body, n);

		if (decoded < 0) {
			SX_Free(body);
			return NULL;
		}
		n = (size_t)decoded;
	}
	body[n] = 0;
	*size = n;
	if (type) {
		if (typeEnd > typeStart && url[typeStart] != ';')
			*type = SX_Strndup(url + typeStart, typeEnd - typeStart);
		else if (typeEnd > typeStart) {
			/* only parameters: the default type with them */
			*type = SX_Alloc(10 + typeEnd - typeStart + 1);
			memcpy(*type, "text/plain", 10);
			memcpy(*type + 10, url + typeStart, typeEnd - typeStart);
		} else
			*type = SX_Strdup("text/plain;charset=US-ASCII");
	}
	return body;
}

void W_ReleaseLoaded(const SXPlatform *platform, unsigned char *bytes, int loaded)
{
	if (bytes && loaded && platform && platform->releaseLoaded)
		platform->releaseLoaded(platform->data, bytes);
	else
		SX_Free(bytes);
}
