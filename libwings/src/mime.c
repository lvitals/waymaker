/*
 * mime.c -- the type of a file and the program that opens it (WDesktop.h)
 *
 * The types by name from the globs of shared-mime-info (mime/globs2: a
 * weight, a type, a pattern, ":cs" when its case counts), the kinds of a
 * type from mime/subclasses; the programs from the mimeapps.list files of
 * the MIME Applications Associations specification, mimeinfo.cache and
 * the MimeType key of the .desktop files; the icon of a type from
 * mime/icons, its name, mime/generic-icons and its media, as the
 * specification says; its comment, in the session's language, from the
 * mime/<media>/<subtype>.xml update-mime-database writes; the other
 * names of a type from mime/aliases; when the name says nothing, the
 * first bytes by the rules of mime/magic (the highest priority that
 * matches), else text or binary by what they hold. Read once, as
 * plain text files: no library of a desktop. The globs are indexed (a
 * whole name, a "*.ext", the others) so that typing a name tries a few.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SNIFF_BYTES 1024	/* the first bytes looked at when the name says nothing */
#define MAX_ANCESTORS 32	/* the kinds of a kind of... followed this far */
#define MAX_MAGIC_BYTES (256 * 1024)	/* the most of a file the magic rules are given */

typedef struct {
	int weight;
	Bool caseSensitive;
	char *type, *pattern;
} Glob;

typedef struct {
	char *child, *parent;
} Subclass;

static WMArray *globs;	/* Glob* */
static WMArray *subclasses;	/* Subclass* */
static WMHashTable *literalGlobs;	/* a whole name, in lower case -> WMArray of Glob* */
static WMHashTable *suffixGlobs;	/* the ext of "*.ext", in lower case -> WMArray of Glob* */
static WMArray *otherGlobs;	/* Glob*: the patterns with wildcards elsewhere */
static WMHashTable *typeIcons;	/* type -> icon name (mime/icons) */
static WMHashTable *genericIcons;	/* type -> icon name (mime/generic-icons) */
static WMHashTable *comments;	/* "language type" -> its comment in that language, "" none */
static WMHashTable *aliases;	/* another name of a type -> the type (mime/aliases) */

/*
 * A rule of mime/magic: value (masked) found at an offset from start to
 * start + range - 1; its sub-rules (indent + 1, after it) must have one
 * that matches too, when it has any.
 */
typedef struct {
	int indent;
	unsigned start, range, wordSize, length;
	unsigned char *value, *mask;	/* mask NULL: all of value */
} MagicRule;

typedef struct {
	int priority;
	char *type;
	MagicRule *rules;
	int ruleCount;
} MagicSection;

static WMArray *magic;	/* MagicSection*, the highest priority first */
static unsigned magicExtent;	/* the bytes of a file the rules look at */

/* --- the globs and the subclasses ----------------------------------------------- */

static void freeGlob(void *data)
{
	Glob *g = data;

	wfree(g->type);
	wfree(g->pattern);
	wfree(g);
}

static void freeSubclass(void *data)
{
	Subclass *s = data;

	wfree(s->child);
	wfree(s->parent);
	wfree(s);
}

static void lowerCase(char *s)
{
	for (; *s; s++)
		*s = (char)tolower((unsigned char)*s);
}

/* weight:type:pattern[:flags] */
static void readGlobs(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[1024];

	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *weight, *type, *pattern, *flags, *save = NULL;
		Glob *g;

		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || line[0] == 0)
			continue;
		weight = strtok_r(line, ":", &save);
		type = strtok_r(NULL, ":", &save);
		pattern = strtok_r(NULL, ":", &save);
		flags = strtok_r(NULL, ":", &save);
		if (weight == NULL || type == NULL || pattern == NULL || strcmp(pattern, "__NOGLOBS__") == 0)
			continue;
		g = wmalloc(sizeof(Glob));
		g->weight = atoi(weight);
		g->caseSensitive = flags && strstr(flags, "cs") != NULL;
		g->type = wstrdup(type);
		g->pattern = wstrdup(pattern);
		if (!g->caseSensitive)
			lowerCase(g->pattern);
		WMAddToArray(globs, g);
	}
	fclose(f);
}

/* child parent */
static void readSubclasses(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];

	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f)) {
		char child[256], parent[256];
		Subclass *s;

		if (line[0] == '#' || sscanf(line, "%255s %255s", child, parent) != 2)
			continue;
		s = wmalloc(sizeof(Subclass));
		s->child = wstrdup(child);
		s->parent = wstrdup(parent);
		WMAddToArray(subclasses, s);
	}
	fclose(f);
}

/* type:icon lines, the first of a type kept (the home's are read first) */
static void readIcons(const char *path, WMHashTable *table)
{
	FILE *f = fopen(path, "r");
	char line[512];

	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *colon;

		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || (colon = strchr(line, ':')) == NULL || colon[1] == 0)
			continue;
		*colon = 0;
		if (WMHashGet(table, line) == NULL)
			WMHashInsert(table, line, wstrdup(colon + 1));
	}
	fclose(f);
}

static Bool isLiteral(const char *pattern);

/* g in the index: by the whole name, by the ext of "*.ext", else with the others */
static void indexGlob(Glob *g)
{
	const char *p = g->pattern;
	WMHashTable *table = NULL;
	char *key;
	WMArray *bucket;

	if (isLiteral(p))
		table = literalGlobs;
	else if (p[0] == '*' && p[1] == '.' && p[2] && strpbrk(p + 2, "*?[") == NULL) {
		table = suffixGlobs;
		p += 2;
	}
	if (table == NULL) {
		WMAddToArray(otherGlobs, g);
		return;
	}
	key = wstrdup(p);
	lowerCase(key);
	if ((bucket = WMHashGet(table, key)) == NULL) {
		bucket = WMCreateArray(2);
		WMHashInsert(table, key, bucket);
	}
	WMAddToArray(bucket, g);
	wfree(key);
}

static void freeBuckets(WMHashTable *table)
{
	WMHashEnumerator e;
	void *bucket;

	if (table == NULL)
		return;
	e = WMEnumerateHashTable(table);
	while ((bucket = WMNextHashEnumeratorItem(&e)) != NULL)
		WMFreeArray(bucket);
	WMFreeHashTable(table);
}

static void freeStrings(WMHashTable *table)
{
	WMHashEnumerator e;
	void *s;

	if (table == NULL)
		return;
	e = WMEnumerateHashTable(table);
	while ((s = WMNextHashEnumeratorItem(&e)) != NULL)
		wfree(s);
	WMFreeHashTable(table);
}

static void readAliases(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];

	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *alias = line, *type;

		line[strcspn(line, "\r\n")] = 0;
		if (*alias == '#' || (type = strchr(alias, ' ')) == NULL)
			continue;
		*type++ = 0;
		/* the home's first: an alias read already stays */
		if (*alias && *type && WMHashGet(aliases, alias) == NULL)
			WMHashInsert(aliases, wstrdup(alias), wstrdup(type));
	}
	fclose(f);
}

static void freeMagicSection(void *data)
{
	MagicSection *m = data;
	int i;

	for (i = 0; i < m->ruleCount; i++) {
		wfree(m->rules[i].value);
		wfree(m->rules[i].mask);
	}
	wfree(m->rules);
	wfree(m->type);
	wfree(m);
}

/* a decimal number at *p, *p past it; def when there is none */
static unsigned magicNumber(const unsigned char **p, const unsigned char *end, unsigned def)
{
	unsigned n = 0;
	Bool any = False;

	while (*p < end && **p >= '0' && **p <= '9') {
		n = n * 10 + (unsigned)(**p - '0');
		(*p)++;
		any = True;
	}
	return any ? n : def;
}

/* p past the end of its line */
static const unsigned char *magicLineEnd(const unsigned char *p, const unsigned char *end)
{
	while (p < end && *p != '\n')
		p++;
	return p < end ? p + 1 : end;
}

/*
 * One rule at p ("[indent]>start=LLvalue[&mask][~size][+range]\n", LL the
 * length in two bytes, big endian), added to m; p past it. A line that is
 * not one is passed over, as the specification asks.
 */
static const unsigned char *readMagicRule(MagicSection *m, const unsigned char *p, const unsigned char *end)
{
	MagicRule r;
	const unsigned char *line = p;

	memset(&r, 0, sizeof(r));
	r.indent = (int)magicNumber(&p, end, 0);
	if (p >= end || *p != '>')
		return magicLineEnd(line, end);
	p++;
	r.start = magicNumber(&p, end, 0);
	if (p + 3 > end || *p != '=')
		return magicLineEnd(line, end);
	p++;
	r.length = (unsigned)p[0] << 8 | p[1];
	p += 2;
	if (r.length == 0 || p + r.length > end)
		return magicLineEnd(line, end);
	r.value = wmalloc(r.length);
	memcpy(r.value, p, r.length);
	p += r.length;
	if (p < end && *p == '&' && p + 1 + r.length <= end) {
		r.mask = wmalloc(r.length);
		memcpy(r.mask, p + 1, r.length);
		p += 1 + r.length;
	}
	r.wordSize = 1;
	if (p < end && *p == '~') {
		p++;
		r.wordSize = magicNumber(&p, end, 1);
	}
	r.range = 1;
	if (p < end && *p == '+') {
		p++;
		r.range = magicNumber(&p, end, 1);
	}
	if (p >= end || *p != '\n') {
		wfree(r.value);
		wfree(r.mask);
		return magicLineEnd(p, end);
	}
	{
		/* a word of several bytes is in the order of the host: big endian in the file */
		unsigned i, w = r.wordSize;
		const uint16_t probe = 1;

		if (w > 1 && *(const unsigned char *)&probe == 1 && r.length % w == 0)
			for (i = 0; i < r.length; i += w) {
				unsigned a, b;

				for (a = i, b = i + w - 1; a < b; a++, b--) {
					unsigned char t = r.value[a];

					r.value[a] = r.value[b];
					r.value[b] = t;
					if (r.mask) {
						t = r.mask[a];
						r.mask[a] = r.mask[b];
						r.mask[b] = t;
					}
				}
			}
	}
	if (r.start + r.range + r.length > magicExtent)
		magicExtent = r.start + r.range + r.length;
	m->rules = wrealloc(m->rules, sizeof(MagicRule) * (size_t)(m->ruleCount + 1));
	m->rules[m->ruleCount++] = r;
	return p + 1;
}

static void readMagic(const char *path)
{
	static const char header[] = "MIME-Magic\0\n";
	unsigned char *data;
	const unsigned char *p, *end;
	MagicSection *m = NULL;
	FILE *f = fopen(path, "rb");
	long size;

	if (f == NULL)
		return;
	if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < (long)sizeof(header) - 1 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return;
	}
	data = wmalloc((size_t)size);
	if (fread(data, 1, (size_t)size, f) != (size_t)size || memcmp(data, header, sizeof(header) - 1) != 0) {
		wfree(data);
		fclose(f);
		return;
	}
	fclose(f);
	p = data + sizeof(header) - 1;
	end = data + size;
	while (p < end) {
		if (*p == '[') {
			/* [priority:type] */
			const unsigned char *close = memchr(p, ']', (size_t)(end - p)), *colon;

			if (close == NULL)
				break;
			colon = memchr(p, ':', (size_t)(close - p));
			m = NULL;
			if (colon) {
				m = wmalloc(sizeof(MagicSection));
				m->priority = atoi((const char *)p + 1);
				m->type = wstrndup((const char *)colon + 1, (size_t)(close - colon - 1));
				WMAddToArray(magic, m);
			}
			p = magicLineEnd(close, end);
		} else if (m) {
			p = readMagicRule(m, p, end);
		} else {
			p = magicLineEnd(p, end);
		}
	}
	wfree(data);
}

/* the highest priority first; of equal ones, the first read (the home's) */
static int compareMagic(const void *a, const void *b)
{
	const MagicSection *x = *(const MagicSection *const *)a, *y = *(const MagicSection *const *)b;

	return y->priority - x->priority;
}

static void load(void)
{
	WMArrayIterator giter;
	Glob *g;
	WMArray *dirs;
	WMArrayIterator iter;
	char *dir;

	if (globs)
		return;
	globs = WMCreateArrayWithDestructor(1024, freeGlob);
	subclasses = WMCreateArrayWithDestructor(256, freeSubclass);
	literalGlobs = WMCreateHashTable(WMStringHashCallbacks);
	suffixGlobs = WMCreateHashTable(WMStringHashCallbacks);
	otherGlobs = WMCreateArray(64);
	typeIcons = WMCreateHashTable(WMStringHashCallbacks);
	genericIcons = WMCreateHashTable(WMStringHashCallbacks);
	comments = WMCreateHashTable(WMStringHashCallbacks);
	aliases = WMCreateHashTable(WMStringHashCallbacks);
	magic = WMCreateArrayWithDestructor(512, freeMagicSection);
	magicExtent = 0;
	dirs = wxdgsearchpath(WXDGData, "mime");
	/* the home's first: of two patterns alike, the first read wins */
	WM_ITERATE_ARRAY(dirs, dir, iter) {
		char *path = wstrconcat(dir, "/globs2");

		readGlobs(path);
		wfree(path);
		path = wstrconcat(dir, "/subclasses");
		readSubclasses(path);
		wfree(path);
		path = wstrconcat(dir, "/icons");
		readIcons(path, typeIcons);
		wfree(path);
		path = wstrconcat(dir, "/generic-icons");
		readIcons(path, genericIcons);
		wfree(path);
		path = wstrconcat(dir, "/aliases");
		readAliases(path);
		wfree(path);
		path = wstrconcat(dir, "/magic");
		readMagic(path);
		wfree(path);
	}
	WMFreeArray(dirs);
	WMSortArray(magic, compareMagic);
	WM_ITERATE_ARRAY(globs, g, giter)
		indexGlob(g);
}

void WMForgetMimeData(void)
{
	if (globs)
		WMFreeArray(globs);
	if (subclasses)
		WMFreeArray(subclasses);
	freeBuckets(literalGlobs);
	freeBuckets(suffixGlobs);
	if (otherGlobs)
		WMFreeArray(otherGlobs);
	freeStrings(typeIcons);
	freeStrings(genericIcons);
	freeStrings(comments);
	if (aliases) {
		/* its keys are its own too */
		WMHashEnumerator e = WMEnumerateHashTable(aliases);
		void *k, *v;

		while (WMNextHashEnumeratorItemAndKey(&e, &v, &k)) {
			wfree(k);
			wfree(v);
		}
		WMFreeHashTable(aliases);
		aliases = NULL;
	}
	if (magic)
		WMFreeArray(magic);
	magic = NULL;
	globs = subclasses = otherGlobs = NULL;
	literalGlobs = suffixGlobs = typeIcons = genericIcons = comments = NULL;
}

/* the type itself for one of its other names (mime/aliases), else type */
static const char *canonical(const char *type)
{
	const char *t = type ? WMHashGet(aliases, type) : NULL;

	return t ? t : type;
}

char *WMMimeCanonicalType(const char *type)
{
	if (type == NULL)
		return NULL;
	load();
	return wstrdup(canonical(type));
}

/* a pattern without * ? [: the whole name, before any pattern with them */
static Bool isLiteral(const char *pattern)
{
	return strpbrk(pattern, "*?[") == NULL;
}

/* g before best: a literal name, then a pattern whose case counts, then the weight, then the length */
static Bool better(const Glob *g, const Glob *best)
{
	Bool gl = isLiteral(g->pattern), bl = isLiteral(best->pattern);

	if (gl != bl)
		return gl;
	if (g->caseSensitive != best->caseSensitive)
		return g->caseSensitive;
	if (g->weight != best->weight)
		return g->weight > best->weight;
	return strlen(g->pattern) > strlen(best->pattern);
}

/* the globs of a bucket (or of the others) that match: the best of them and best */
static const Glob *bestIn(WMArray *bucket, const char *name, const char *lower, const Glob *best)
{
	WMArrayIterator iter;
	Glob *g;

	if (bucket == NULL)
		return best;
	WM_ITERATE_ARRAY(bucket, g, iter) {
		if (fnmatch(g->pattern, g->caseSensitive ? name : lower, 0) != 0)
			continue;
		if (best == NULL || better(g, best))
			best = g;
	}
	return best;
}

/* the whole name, then every ext it ends with ("a.tar.gz": tar.gz and gz), then the others */
static const char *typeByName(const char *name)
{
	char *lower = wstrdup(name), *dot;
	const Glob *best;

	lowerCase(lower);
	best = bestIn(WMHashGet(literalGlobs, lower), name, lower, NULL);
	for (dot = strchr(lower, '.'); dot; dot = strchr(dot + 1, '.'))
		if (dot[1])
			best = bestIn(WMHashGet(suffixGlobs, dot + 1), name, lower, best);
	best = bestIn(otherGlobs, name, lower, best);
	wfree(lower);
	return best ? best->type : NULL;
}

char *WMMimeTypeOfName(const char *name)
{
	const char *base, *type;

	if (name == NULL)
		return NULL;
	base = strrchr(name, '/');
	load();
	type = typeByName(base ? base + 1 : name);
	return type ? wstrdup(type) : NULL;
}

/* the rule after rule i and all the rules under it */
static int magicSubtreeEnd(const MagicSection *m, int i)
{
	int j = i + 1;

	while (j < m->ruleCount && m->rules[j].indent > m->rules[i].indent)
		j++;
	return j;
}

/* the value of a rule at one of its offsets in buf (n bytes) */
static Bool magicValueFound(const MagicRule *r, const unsigned char *buf, size_t n)
{
	unsigned at, k, end = r->start + r->range;

	if ((size_t)r->start + r->length > n)
		return False;
	for (at = r->start; at < end && (size_t)at + r->length <= n; at++) {
		if (r->mask == NULL || r->mask[0] == 0xff) {
			/* to where its first byte is (a range of thousands of offsets, mostly) */
			size_t last = WMIN((size_t)end, n - r->length + 1);
			const unsigned char *hit = memchr(buf + at, r->value[0], last - at);

			if (hit == NULL)
				return False;
			at = (unsigned)(hit - buf);
		}
		for (k = 0; k < r->length; k++) {
			unsigned char mask = r->mask ? r->mask[k] : 0xff;

			if ((buf[at + k] & mask) != (r->value[k] & mask))
				break;
		}
		if (k == r->length)
			return True;
	}
	return False;
}

/* rule i of m found in buf, and one of the rules under it when it has some; *next: the rule after them */
static Bool magicRuleMatches(const MagicSection *m, int i, const unsigned char *buf, size_t n, int *next)
{
	Bool found = magicValueFound(&m->rules[i], buf, n), hasSub = False, sub = False;
	int j = i + 1;

	while (j < m->ruleCount && m->rules[j].indent > m->rules[i].indent) {
		int after;

		hasSub = True;
		if (found && !sub && magicRuleMatches(m, j, buf, n, &after))
			sub = True;
		else if (!found || sub)
			after = magicSubtreeEnd(m, j);
		j = after;
	}
	*next = j;
	return found && (!hasSub || sub);
}

/* the type of the first bytes by mime/magic: its section of the highest priority that matches; NULL none */
static const char *typeByMagic(const unsigned char *buf, size_t n)
{
	WMArrayIterator iter;
	MagicSection *m;

	WM_ITERATE_ARRAY(magic, m, iter) {
		int i = 0, next;

		while (i < m->ruleCount) {
			if (magicRuleMatches(m, i, buf, n, &next))
				return m->type;
			i = next;
		}
	}
	return NULL;
}

/*
 * By the first bytes: mime/magic's rules, else text when they have no
 * zero and few controls; none is text too
 */
static const char *typeOfBytes(const unsigned char *buf, size_t n)
{
	const char *type = n > 0 ? typeByMagic(buf, n) : NULL;
	size_t i, controls = 0;

	if (type)
		return type;
	if (n > SNIFF_BYTES)
		n = SNIFF_BYTES;
	for (i = 0; i < n; i++) {
		if (buf[i] == 0)
			return "application/octet-stream";
		if (buf[i] < 32 && buf[i] != '\n' && buf[i] != '\r' && buf[i] != '\t' && buf[i] != '\f' && buf[i] != 27)
			controls++;
	}
	return controls * 10 > n ? "application/octet-stream" : "text/plain";
}

/* by what a file holds */
static const char *typeByContent(const char *path)
{
	unsigned char small[SNIFF_BYTES], *buf = small;
	size_t want = magicExtent > SNIFF_BYTES ? magicExtent : SNIFF_BYTES;
	int fd = open(path, O_RDONLY);
	ssize_t n, got;
	const char *type;

	if (fd < 0)
		return "application/octet-stream";
	if (want > MAX_MAGIC_BYTES)
		want = MAX_MAGIC_BYTES;
	if (want > sizeof(small))
		buf = wmalloc(want);
	for (n = 0; (size_t)n < want && (got = read(fd, buf + n, want - (size_t)n)) > 0;)
		n += got;
	close(fd);
	type = typeOfBytes(buf, n > 0 ? (size_t)n : 0);
	if (buf != small)
		wfree(buf);
	return type;
}

char *WMMimeTypeOfBytes(const void *data, size_t size)
{
	load();
	if (size > MAX_MAGIC_BYTES)
		size = MAX_MAGIC_BYTES;
	return wstrdup(typeOfBytes(data, size));
}

char *WMMimeTypeOfFile(const char *path)
{
	struct stat st;
	const char *base = strrchr(path, '/'), *type;

	if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
		return wstrdup("inode/directory");
	load();
	type = typeByName(base ? base + 1 : path);
	if (type)
		return wstrdup(type);
	if (stat(path, &st) == 0 && !S_ISREG(st.st_mode))
		return wstrdup("application/octet-stream");
	return wstrdup(typeByContent(path));
}

/* for WMFindInArray: an array of strings has this one */
static int sameString(const void *item, const void *cdata)
{
	return strcmp(item, cdata) == 0;
}

WMArray *WMMimeParentTypes(const char *type)
{
	WMArray *parents = WMCreateArrayWithDestructor(2, wfree);
	WMArrayIterator iter;
	Subclass *s;

	load();
	type = canonical(type);
	WM_ITERATE_ARRAY(subclasses, s, iter)
		if (strcmp(s->child, type) == 0 && WMFindInArray(parents, sameString, s->parent) == WM_NOTFOUND)
			WMAddToArray(parents, wstrdup(s->parent));
	/* every text is a kind of plain text */
	if (strncmp(type, "text/", 5) == 0 && strcmp(type, "text/plain") != 0 &&
	    WMFindInArray(parents, sameString, "text/plain") == WM_NOTFOUND)
		WMAddToArray(parents, wstrdup("text/plain"));
	return parents;
}

/* type and every type it is a kind of, the nearest first (each once): a new array of new strings */
static WMArray *ancestors(const char *type)
{
	WMArray *all = WMCreateArrayWithDestructor(8, wfree);
	int i;

	/* the name given, then the type it is another name of (the files may say either) */
	load();
	WMAddToArray(all, wstrdup(type));
	if (strcmp(canonical(type), type) != 0)
		WMAddToArray(all, wstrdup(canonical(type)));
	for (i = 0; i < (int)WMGetArrayItemCount(all) && i < MAX_ANCESTORS; i++) {
		WMArray *parents = WMMimeParentTypes(WMGetFromArray(all, i));
		WMArrayIterator iter;
		char *p;

		WM_ITERATE_ARRAY(parents, p, iter)
			if (WMFindInArray(all, sameString, p) == WM_NOTFOUND)
				WMAddToArray(all, wstrdup(p));
		WMFreeArray(parents);
	}
	return all;
}

Bool WMMimeTypeIsA(const char *type, const char *ancestor)
{
	WMArray *all;
	Bool is;

	if (type == NULL || ancestor == NULL)
		return False;
	all = ancestors(type);
	is = WMFindInArray(all, sameString, (void *)ancestor) != WM_NOTFOUND;
	WMFreeArray(all);
	return is;
}

/* --- the icon and the comment of a type ------------------------------------------ */

static void addName(WMArray *names, char *name)
{
	if (name && *name && WMFindInArray(names, sameString, name) == WM_NOTFOUND)
		WMAddToArray(names, name);
	else
		wfree(name);
}

/* image/png as image-png */
static char *dashed(const char *type)
{
	char *s = wstrdup(type), *slash = strchr(s, '/');

	if (slash)
		*slash = '-';
	return s;
}

WMArray *WMMimeTypeIconNames(const char *type)
{
	WMArray *names = WMCreateArrayWithDestructor(8, wfree), *all;
	const char *v, *slash;
	int i;

	if (type == NULL || *type == 0)
		return names;
	load();
	all = ancestors(type);
	/*
	 * The specification's: the icon the type names, its own name, its
	 * generic icon, then its media's; the same for the kinds it is a kind
	 * of, the nearest first, before the media (a C source the theme has
	 * no icon for is the text it is a kind of)
	 */
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		const char *t = WMGetFromArray(all, i);

		if ((v = WMHashGet(typeIcons, t)) != NULL)
			addName(names, wstrdup(v));
		addName(names, dashed(t));
		if ((v = WMHashGet(genericIcons, t)) != NULL)
			addName(names, wstrdup(v));
	}
	type = canonical(type);
	if ((slash = strchr(type, '/')) != NULL)
		addName(names, wstrprintf("%.*s-x-generic", (int)(slash - type), type));
	WMFreeArray(all);
	return names;
}

/* the text of the element at s (after its '>') up to "</comment>", the entities resolved: new */
static char *elementText(const char *s)
{
	const char *end = strstr(s, "</comment>");
	char *out, *o;

	if (end == NULL)
		return NULL;
	out = o = wmalloc((size_t)(end - s) + 1);
	while (s < end) {
		static const struct {
			const char *entity;
			char c;
		} entities[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
		size_t k;

		if (*s == '&') {
			for (k = 0; k < sizeof(entities) / sizeof(entities[0]); k++)
				if (strncmp(s, entities[k].entity, strlen(entities[k].entity)) == 0)
					break;
			if (k < sizeof(entities) / sizeof(entities[0])) {
				*o++ = entities[k].c;
				s += strlen(entities[k].entity);
				continue;
			}
		}
		*o++ = *s++;
	}
	*o = 0;
	return out;
}

/*
 * The comment of the file update-mime-database writes for the type: the
 * one of the session's language (pt_BR: xml:lang "pt-BR", else "pt"),
 * else the one without xml:lang. New, NULL: none.
 */
static char *readComment(const char *path)
{
	FILE *f = fopen(path, "r");
	char *text = NULL, *exact = NULL, *language = NULL, *plain = NULL, *p;
	char lang[64], base[64];
	size_t len = 0, cap = 0, n;
	const char *chosen = WMGetLanguage();

	if (f == NULL)
		return NULL;
	for (;;) {
		if (cap - len < 4096) {
			cap = cap ? cap * 2 : 8192;
			text = wrealloc(text, cap + 1);
		}
		n = fread(text + len, 1, cap - len, f);
		if (n == 0)
			break;
		len += n;
	}
	fclose(f);
	if (text == NULL)
		return NULL;
	text[len] = 0;
	lang[0] = base[0] = 0;
	if (chosen && *chosen) {
		wstrlcpy(lang, chosen, sizeof(lang));
		lang[strcspn(lang, ".@")] = 0;
		for (p = lang; *p; p++)
			if (*p == '_')
				*p = '-';
		wstrlcpy(base, lang, sizeof(base));
		base[strcspn(base, "-")] = 0;
	}
	for (p = strstr(text, "<comment"); p; p = strstr(p + 1, "<comment")) {
		char *close = strchr(p, '>'), *attr, **slot;
		char value[64];

		if (close == NULL)
			break;
		if (p[8] != '>' && p[8] != ' ' && p[8] != '\t')
			continue;	/* <comments...>: another element */
		value[0] = 0;
		attr = strstr(p, "xml:lang=\"");
		if (attr && attr < close) {
			attr += 10;
			n = strcspn(attr, "\"");
			if (n >= sizeof(value))
				continue;
			memcpy(value, attr, n);
			value[n] = 0;
		}
		slot = value[0] == 0 ? &plain : (lang[0] && strcmp(value, lang) == 0) ? &exact :
		       (base[0] && strcmp(value, base) == 0) ? &language : NULL;
		if (slot && *slot == NULL)
			*slot = elementText(close + 1);
	}
	wfree(text);
	p = exact ? exact : language ? language : plain;
	if (p != exact)
		wfree(exact);
	if (p != language)
		wfree(language);
	if (p != plain)
		wfree(plain);
	return p;
}

const char *WMMimeTypeComment(const char *type)
{
	char *comment = NULL, *dir, key[256];
	WMArray *dirs;
	WMArrayIterator iter;

	if (type == NULL || *type == 0 || strchr(type, '/') == NULL || strstr(type, ".."))
		return NULL;
	load();
	type = canonical(type);
	/* by the language too: it may change while the program runs */
	snprintf(key, sizeof(key), "%s %s", WMGetLanguage(), type);
	if ((comment = WMHashGet(comments, key)) != NULL)
		return *comment ? comment : NULL;
	dirs = wxdgsearchpath(WXDGData, "mime");
	WM_ITERATE_ARRAY(dirs, dir, iter) {
		char *path = wstrprintf("%s/%s.xml", dir, type);

		comment = readComment(path);
		wfree(path);
		if (comment)
			break;
	}
	WMFreeArray(dirs);
	WMHashInsert(comments, key, comment ? comment : wstrdup(""));
	return comment;
}

/* --- the program of a type ---------------------------------------------------- */

/* the mimeapps.list files, the most important first */
static WMArray *mimeappsFiles(void)
{
	WMArray *files = WMCreateArrayWithDestructor(16, wfree);
	WMArray *config = wxdgsearchpath(WXDGConfig, NULL);
	WMArray *data = wxdgsearchpath(WXDGData, "applications");
	const char *desktops = getenv("XDG_CURRENT_DESKTOP");
	WMArray *both[2] = { config, data };
	int k;

	for (k = 0; k < 2; k++) {
		WMArrayIterator iter;
		char *dir;

		WM_ITERATE_ARRAY(both[k], dir, iter) {
			if (desktops && *desktops) {
				char *copy = wstrdup(desktops), *d, *save = NULL;

				for (d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
					char *name = wstrdup(d);

					lowerCase(name);
					WMAddToArray(files, wstrprintf("%s/%s-mimeapps.list", dir, name));
					wfree(name);
				}
				wfree(copy);
			}
			WMAddToArray(files, wstrconcat(dir, "/mimeapps.list"));
		}
	}
	WMFreeArray(config);
	WMFreeArray(data);
	return files;
}

static Bool listed(WMArray *ids, const char *id)
{
	WMArrayIterator iter;
	char *one;

	WM_ITERATE_ARRAY(ids, one, iter)
		if (strcmp(one, id) == 0)
			return True;
	return False;
}

/*
 * The installed ones of ids, not removed nor in list already, added to list
 * in their order. Installed: its .desktop file there and usable (its TryExec
 * found, not Hidden, for this desktop), so a default whose program was
 * removed gives way to the next one (NoDisplay is no matter: the handlers
 * of a type are often hidden from the menus)
 */
static void addInstalled(WMArray *list, char **ids, WMArray *removed)
{
	int i;

	for (i = 0; ids && ids[i]; i++) {
		WMDesktopEntry *e;

		if (ids[i][0] == 0 || listed(removed, ids[i]))
			continue;
		e = WMFindApplication(ids[i]);
		if (e && W_DesktopEntryUsable(e) && WMFindInArray(list, NULL, e) == WM_NOTFOUND)
			WMAddToArray(list, e);
	}
}

static void addRemoved(WMKeyFile *kf, const char *type, WMArray *removed)
{
	char **ids = WMKeyFileList(kf, "Removed Associations", type);
	int i;

	for (i = 0; ids && ids[i]; i++)
		if (!listed(removed, ids[i]))
			WMAddToArray(removed, wstrdup(ids[i]));
	WMFreeStringList(ids);
}

/* the .desktop files whose MimeType has type, in the order of the application list */
static void addByMimeTypeKey(WMArray *list, const char *type, WMArray *removed)
{
	WMArrayIterator iter;
	WMDesktopEntry *e;

	WM_ITERATE_ARRAY(WMGetApplications(), e, iter) {
		char **types;
		int i;
		Bool found = False;

		if (!WMDesktopEntryShouldShow(e) || listed(removed, WMDesktopEntryID(e)) ||
		    WMFindInArray(list, NULL, e) != WM_NOTFOUND)
			continue;
		types = WMKeyFileList(WMDesktopEntryKeyFile(e), "Desktop Entry", "MimeType");
		/* a type or another name of it */
		for (i = 0; types && types[i] && !found; i++)
			found = strcmp(types[i], type) == 0 || strcmp(canonical(types[i]), canonical(type)) == 0;
		WMFreeStringList(types);
		if (found)
			WMAddToArray(list, e);
	}
}

/*
 * The programs of type itself added to list, the default first: the
 * defaults (the most important file first), the associations added (what
 * a file takes away stays away in the files after it), the caches, the
 * .desktop files themselves
 */
static void applicationsFor(const char *type, WMArray *list)
{
	WMArray *files = mimeappsFiles(), *removed = WMCreateArrayWithDestructor(4, wfree), *dirs;
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(files, path, iter) {
		WMKeyFile *kf = WMReadKeyFile(path);
		char **ids;

		if (kf == NULL)
			continue;
		ids = WMKeyFileList(kf, "Default Applications", type);
		addInstalled(list, ids, removed);
		WMFreeStringList(ids);
		WMFreeKeyFile(kf);
	}
	WM_ITERATE_ARRAY(files, path, iter) {
		WMKeyFile *kf = WMReadKeyFile(path);
		char **ids;

		if (kf == NULL)
			continue;
		ids = WMKeyFileList(kf, "Added Associations", type);
		addInstalled(list, ids, removed);
		WMFreeStringList(ids);
		addRemoved(kf, type, removed);
		WMFreeKeyFile(kf);
	}
	WMFreeArray(files);
	dirs = wxdgsearchpath(WXDGData, "applications/mimeinfo.cache");
	WM_ITERATE_ARRAY(dirs, path, iter) {
		WMKeyFile *kf = WMReadKeyFile(path);
		char **ids;

		if (kf == NULL)
			continue;
		ids = WMKeyFileList(kf, "MIME Cache", type);
		addInstalled(list, ids, removed);
		WMFreeStringList(ids);
		WMFreeKeyFile(kf);
	}
	WMFreeArray(dirs);
	addByMimeTypeKey(list, type, removed);
	WMFreeArray(removed);
}

/* the programs of type and of the types it is a kind of, the nearest first; stop: at the first type that has one */
static WMArray *applications(const char *type, Bool stop)
{
	WMArray *list = WMCreateArray(8), *kinds;
	WMArrayIterator iter;
	char *kind;

	if (type == NULL)
		return list;
	kinds = ancestors(type);
	WM_ITERATE_ARRAY(kinds, kind, iter) {
		applicationsFor(kind, list);
		if (stop && WMGetArrayItemCount(list) > 0)
			break;
	}
	WMFreeArray(kinds);
	return list;
}

WMDesktopEntry *WMDefaultApplicationForMimeType(const char *type)
{
	WMArray *list = applications(type, True);
	WMDesktopEntry *e = WMGetArrayItemCount(list) > 0 ? WMGetFromArray(list, 0) : NULL;

	WMFreeArray(list);
	return e;
}

WMArray *WMApplicationsForMimeType(const char *type)
{
	return applications(type, False);
}

/* --- the default chosen ------------------------------------------------------------ */

/* "[group]" of a line (its group's name, new string), else NULL */
static char *groupOfLine(const char *line)
{
	const char *end;

	if (line[0] != '[' || (end = strchr(line, ']')) == NULL)
		return NULL;
	return wstrndup(line + 1, (size_t)(end - line - 1));
}

/* key=... of a line in group, its key the same */
static Bool lineHasKey(const char *line, const char *key)
{
	size_t n = strlen(key);

	while (*line == ' ' || *line == '\t')
		line++;
	if (strncmp(line, key, n) != 0)
		return False;
	line += n;
	while (*line == ' ' || *line == '\t')
		line++;
	return *line == '=';
}

/* the lines of the file at path (none when it is not there): a new array of new strings */
static WMArray *readLines(const char *path)
{
	WMArray *lines = WMCreateArrayWithDestructor(32, wfree);
	FILE *f = fopen(path, "r");
	char buf[4096];

	if (f == NULL)
		return lines;
	while (fgets(buf, sizeof(buf), f)) {
		buf[strcspn(buf, "\r\n")] = 0;
		WMAddToArray(lines, wstrdup(buf));
	}
	fclose(f);
	return lines;
}

/* does the file at path give type a default? */
static Bool hasDefault(const char *path, const char *type)
{
	WMKeyFile *kf = WMReadKeyFile(path);
	const char *v = kf ? WMKeyFileString(kf, "Default Applications", type) : NULL;
	Bool has = v != NULL;

	if (kf)
		WMFreeKeyFile(kf);
	return has;
}

Bool WMSetDefaultApplicationForMimeType(const char *type, const char *id)
{
	WMArray *config = wxdgsearchpath(WXDGConfig, NULL), *lines;
	const char *desktops = getenv("XDG_CURRENT_DESKTOP");
	char *path = NULL, *tmp, *group = NULL;
	int i, n, insertAt = -1;
	Bool done = False, ok;
	FILE *f;

	if (type == NULL || id == NULL || WMGetArrayItemCount(config) == 0) {
		WMFreeArray(config);
		return False;
	}
	/* the user's own file; the desktop's own when it already gives this type a default (it comes first) */
	if (desktops && *desktops) {
		char *copy = wstrdup(desktops), *d, *save = NULL;

		for (d = strtok_r(copy, ":", &save); d && path == NULL; d = strtok_r(NULL, ":", &save)) {
			char *name = wstrdup(d), *candidate;

			lowerCase(name);
			candidate = wstrprintf("%s/%s-mimeapps.list", (char *)WMGetFromArray(config, 0), name);
			wfree(name);
			if (hasDefault(candidate, type))
				path = candidate;
			else
				wfree(candidate);
		}
		wfree(copy);
	}
	if (path == NULL)
		path = wstrconcat(WMGetFromArray(config, 0), "/mimeapps.list");
	wmkdirhier(WMGetFromArray(config, 0));
	WMFreeArray(config);

	/* the file as it is, the line of the type in Default Applications replaced or added */
	lines = readLines(path);
	n = (int)WMGetArrayItemCount(lines);
	for (i = 0; i < n && !done; i++) {
		const char *line = WMGetFromArray(lines, i);
		char *g = groupOfLine(line);

		if (g) {
			wfree(group);
			group = g;
			if (strcmp(group, "Default Applications") == 0)
				insertAt = i + 1;
			continue;
		}
		if (group && strcmp(group, "Default Applications") == 0 && lineHasKey(line, type)) {
			wfree(WMReplaceInArray(lines, i, wstrprintf("%s=%s;", type, id)));
			done = True;
		}
	}
	wfree(group);
	if (!done && insertAt >= 0) {
		WMInsertInArray(lines, insertAt, wstrprintf("%s=%s;", type, id));
	} else if (!done) {
		if (n > 0 && *(char *)WMGetFromArray(lines, n - 1) != 0)
			WMAddToArray(lines, wstrdup(""));
		WMAddToArray(lines, wstrdup("[Default Applications]"));
		WMAddToArray(lines, wstrprintf("%s=%s;", type, id));
	}

	/* written whole beside it, then put in its place */
	tmp = wstrconcat(path, ".new");
	f = fopen(tmp, "w");
	ok = f != NULL;
	for (i = 0; ok && i < (int)WMGetArrayItemCount(lines); i++)
		ok = fprintf(f, "%s\n", (char *)WMGetFromArray(lines, i)) >= 0;
	if (f && fclose(f) != 0)
		ok = False;
	if (ok)
		ok = rename(tmp, path) == 0;
	else
		unlink(tmp);
	wfree(tmp);
	wfree(path);
	WMFreeArray(lines);
	return ok;
}
