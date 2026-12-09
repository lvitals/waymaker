/*
 * cssselector.c -- selectors: read, matched, written back
 *
 * Selectors Level 4 (the editor's draft): the grammar of 3 and 16 read
 * from the component values of csssyntax.c, specificity (17), and
 * matching against the tree of dom.c. The pseudo-classes of the HTML
 * Standard are matched as its section 4.16.3 says; case-sensitivity is
 * the HTML Standard's too (4.16.2). Writing back is CSSOM's (6.7.2).
 *
 * A complex selector is matched from its subject leftwards. A compound
 * that fails tells the combinators on its right how far to give up: past
 * a child combinator no other ancestor can do, past a sibling combinator
 * no earlier sibling can, so that "a b c d" against a deep tree costs
 * one walk up instead of one per way the ancestors could be chosen.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "cssselectorP.h"
#include <WINGs/WBidi.h>

#include "webbaseP.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIST_FIRST_CAPACITY 4
#define LOCAL_CANDIDATES 32		/* compounds matched without allocating: more than any real selector has */
#define REPLACEMENT_CHARACTER 0xFFFD
/* An+B held to this before it is matched: an element's index is an int, so nothing farther changes what
 * matches, and index - B cannot overflow */
#define NTH_BOUND (1L << 40)

/* ------------------------------------------------------------------ */
/* Text                                                               */
/* ------------------------------------------------------------------ */

static int isASCIIUpper(int c)
{
	return c >= 'A' && c <= 'Z';
}

static int lowerASCII(int c)
{
	return isASCIIUpper(c) ? c - 'A' + 'a' : c;
}

static int isASCIIWhitespace(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

static char *lowercaseCopy(const char *s)
{
	char *l = SX_Strdup(s);

	for (char *p = l; *p; p++)
		*p = (char)lowerASCII((unsigned char)*p);
	return l;
}

static int equalCase(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (lowerASCII((unsigned char)*a) != lowerASCII((unsigned char)*b))
			return 0;
	return *a == *b;
}

static int equalN(const char *a, const char *b, size_t n, int insensitive)
{
	for (size_t i = 0; i < n; i++) {
		int x = (unsigned char)a[i], y = (unsigned char)b[i];

		if (insensitive) {
			x = lowerASCII(x);
			y = lowerASCII(y);
		}
		if (x != y)
			return 0;
	}
	return 1;
}

static int equalBy(const char *a, const char *b, int insensitive)
{
	return insensitive ? equalCase(a, b) : strcmp(a, b) == 0;
}

/* the next code point of UTF-8 text (U+FFFD for a byte that does not start one), *i moved past it */
static unsigned nextCodePoint(const char *text, size_t length, size_t *i)
{
	const unsigned char *s = (const unsigned char *)text;
	unsigned c = s[*i];
	int extra;

	if (c < 0x80) {
		(*i)++;
		return c;
	}
	extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
	if (extra < 0 || *i + (size_t)extra >= length + (extra ? 0 : 1)) {
		(*i)++;
		return REPLACEMENT_CHARACTER;
	}
	c &= 0x3Fu >> extra;
	for (int k = 1; k <= extra; k++) {
		if ((s[*i + (size_t)k] & 0xC0) != 0x80) {
			(*i)++;
			return REPLACEMENT_CHARACTER;
		}
		c = c << 6 | (s[*i + (size_t)k] & 0x3F);
	}
	*i += (size_t)extra + 1;
	return c;
}

typedef struct {
	char *s;
	size_t length, capacity;
} Text;

static void textAddN(Text *t, const char *s, size_t n)
{
	if (t->length + n + 1 > t->capacity) {
		t->capacity = t->capacity ? t->capacity : 64;
		while (t->length + n + 1 > t->capacity)
			t->capacity *= 2;
		t->s = SX_Realloc(t->s, t->capacity);
	}
	memcpy(t->s + t->length, s, n);
	t->length += n;
	t->s[t->length] = 0;
}

static void textAdd(Text *t, const char *s)
{
	textAddN(t, s, strlen(s));
}

static void textAddCodePoint(Text *t, unsigned c)
{
	char out[4];
	size_t n;

	if (c < 0x80) {
		out[0] = (char)c;
		n = 1;
	} else if (c < 0x800) {
		out[0] = (char)(0xC0 | c >> 6);
		out[1] = (char)(0x80 | (c & 0x3F));
		n = 2;
	} else if (c < 0x10000) {
		out[0] = (char)(0xE0 | c >> 12);
		out[1] = (char)(0x80 | (c >> 6 & 0x3F));
		out[2] = (char)(0x80 | (c & 0x3F));
		n = 3;
	} else {
		out[0] = (char)(0xF0 | c >> 18);
		out[1] = (char)(0x80 | (c >> 12 & 0x3F));
		out[2] = (char)(0x80 | (c >> 6 & 0x3F));
		out[3] = (char)(0x80 | (c & 0x3F));
		n = 4;
	}
	textAddN(t, out, n);
}

static void textAddEscape(Text *t, unsigned c)
{
	char hex[16];

	snprintf(hex, sizeof(hex), "\\%x ", c);
	textAdd(t, hex);
}

static void textAddLong(Text *t, long n)
{
	char number[24];

	snprintf(number, sizeof(number), "%ld", n);
	textAdd(t, number);
}

/* CSSOM 2.1: serialize an identifier; a non-ASCII code point the tokenizer does not take into an ident (CSS
 * Syntax 4.2, newer than CSSOM) escaped too, so that what is written reads back the same */
static void textAddIdent(Text *t, const char *ident)
{
	size_t length = strlen(ident), i = 0;
	int index = 0;
	unsigned first = 0;

	while (i < length) {
		unsigned c = nextCodePoint(ident, length, &i);

		if (index == 0)
			first = c;
		if (c == 0)
			textAddCodePoint(t, REPLACEMENT_CHARACTER);
		else if ((c >= 0x1 && c <= 0x1F) || c == 0x7F)
			textAddEscape(t, c);
		else if ((index == 0 && c >= '0' && c <= '9') ||
			 (index == 1 && c >= '0' && c <= '9' && first == '-'))
			textAddEscape(t, c);
		else if (index == 0 && c == '-' && i == length)
			textAdd(t, "\\-");
		else if ((c >= 0x80 && W_IsCSSNonASCIIIdent(c)) || c == '-' || c == '_' || (c >= '0' && c <= '9') ||
			 (c >= 'A' && c <= 'Z') ||
			 (c >= 'a' && c <= 'z'))
			textAddCodePoint(t, c);
		else {
			textAdd(t, "\\");
			textAddCodePoint(t, c);
		}
		index++;
	}
}

/* CSSOM 2.1: serialize a string */
static void textAddString(Text *t, const char *string)
{
	size_t length = strlen(string), i = 0;

	textAdd(t, "\"");
	while (i < length) {
		unsigned c = nextCodePoint(string, length, &i);

		if (c == 0)
			textAddCodePoint(t, REPLACEMENT_CHARACTER);
		else if ((c >= 0x1 && c <= 0x1F) || c == 0x7F)
			textAddEscape(t, c);
		else if (c == '"' || c == '\\') {
			textAdd(t, "\\");
			textAddCodePoint(t, c);
		} else
			textAddCodePoint(t, c);
	}
	textAdd(t, "\"");
}

/* ------------------------------------------------------------------ */
/* The names                                                          */
/* ------------------------------------------------------------------ */

/* what follows a pseudo-class's or a pseudo-element's name in parentheses */
typedef enum {
	ArgNone,		/* not a function */
	ArgForgiving,		/* <forgiving-selector-list>: :is(), :where() */
	ArgList,		/* <complex-real-selector-list>: :not() */
	ArgRelative,		/* <relative-selector-list>: :has() */
	ArgNth,			/* <an+b> */
	ArgNthOf,		/* <an+b> [of <complex-real-selector-list>]? */
	ArgLanguages,		/* <language-range>#: idents or strings */
	ArgIdent,		/* one ident */
	ArgLevels,		/* <integer>#: :heading() */
	ArgCompound,		/* <compound-selector>: :host(), ::slotted() */
	ArgIdents		/* <ident>+: ::part() */
} ArgumentKind;

enum {
	PlainToo = 1,		/* also without parentheses (":host", ":host(.a)") */
	Structural = 2,		/* depends on the tree: never after ::part() */
	UserAction = 4,		/* may follow any pseudo-element */
	Legacy = 8,		/* a pseudo-element also written with one colon */
	TreeAbiding = 16	/* a pseudo-element that may follow ::slotted() */
};

/* names in arrays, not pointers: the table is read-only and shared as it is (no relocations) */
typedef struct {
	char name[24];
	unsigned char argument;		/* ArgumentKind */
	unsigned char flags;
} PseudoName;

/* by W_CSSPseudoClass */
static const PseudoName pseudoClasses[W_CSSPseudoClassCount] = {
	{ "is", ArgForgiving, 0 },
	{ "where", ArgForgiving, 0 },
	{ "not", ArgList, 0 },
	{ "has", ArgRelative, Structural },
	{ "root", ArgNone, Structural },
	{ "empty", ArgNone, Structural },
	{ "scope", ArgNone, Structural },
	{ "first-child", ArgNone, Structural },
	{ "last-child", ArgNone, Structural },
	{ "only-child", ArgNone, Structural },
	{ "first-of-type", ArgNone, Structural },
	{ "last-of-type", ArgNone, Structural },
	{ "only-of-type", ArgNone, Structural },
	{ "nth-child", ArgNthOf, Structural },
	{ "nth-last-child", ArgNthOf, Structural },
	{ "nth-of-type", ArgNth, Structural },
	{ "nth-last-of-type", ArgNth, Structural },
	{ "lang", ArgLanguages, 0 },
	{ "dir", ArgIdent, 0 },
	{ "any-link", ArgNone, 0 },
	{ "link", ArgNone, 0 },
	{ "visited", ArgNone, 0 },
	{ "target", ArgNone, 0 },
	{ "hover", ArgNone, UserAction },
	{ "active", ArgNone, UserAction },
	{ "focus", ArgNone, UserAction },
	{ "focus-visible", ArgNone, UserAction },
	{ "focus-within", ArgNone, UserAction },
	{ "enabled", ArgNone, 0 },
	{ "disabled", ArgNone, 0 },
	{ "read-only", ArgNone, 0 },
	{ "read-write", ArgNone, 0 },
	{ "placeholder-shown", ArgNone, 0 },
	{ "default", ArgNone, 0 },
	{ "checked", ArgNone, 0 },
	{ "indeterminate", ArgNone, 0 },
	{ "valid", ArgNone, 0 },
	{ "invalid", ArgNone, 0 },
	{ "in-range", ArgNone, 0 },
	{ "out-of-range", ArgNone, 0 },
	{ "required", ArgNone, 0 },
	{ "optional", ArgNone, 0 },
	{ "user-valid", ArgNone, 0 },
	{ "user-invalid", ArgNone, 0 },
	{ "autofill", ArgNone, 0 },
	{ "defined", ArgNone, 0 },
	{ "heading", ArgLevels, PlainToo },
	{ "open", ArgNone, 0 },
	{ "modal", ArgNone, 0 },
	{ "popover-open", ArgNone, 0 },
	{ "fullscreen", ArgNone, 0 },
	{ "picture-in-picture", ArgNone, 0 },
	{ "playing", ArgNone, 0 },
	{ "paused", ArgNone, 0 },
	{ "seeking", ArgNone, 0 },
	{ "buffering", ArgNone, 0 },
	{ "stalled", ArgNone, 0 },
	{ "muted", ArgNone, 0 },
	{ "volume-locked", ArgNone, 0 },
	{ "state", ArgIdent, 0 },
	{ "host", ArgCompound, PlainToo | Structural },
	{ "host-context", ArgCompound, Structural },
};

/* by W_CSSPseudoElement */
static const PseudoName pseudoElements[W_CSSPseudoElementCount] = {
	{ "", ArgNone, 0 },
	{ "before", ArgNone, Legacy | TreeAbiding },
	{ "after", ArgNone, Legacy | TreeAbiding },
	{ "first-line", ArgNone, Legacy },
	{ "first-letter", ArgNone, Legacy },
	{ "marker", ArgNone, TreeAbiding },
	{ "placeholder", ArgNone, TreeAbiding },
	{ "selection", ArgNone, 0 },
	{ "target-text", ArgNone, 0 },
	{ "spelling-error", ArgNone, 0 },
	{ "grammar-error", ArgNone, 0 },
	{ "file-selector-button", ArgNone, TreeAbiding },
	{ "backdrop", ArgNone, 0 },
	{ "details-content", ArgNone, TreeAbiding },
	{ "highlight", ArgIdent, 0 },
	{ "part", ArgIdents, 0 },
	{ "slotted", ArgCompound, 0 },
};

/* a name looked up ASCII case-insensitively; function: written with parentheses. -1: none */
static int findPseudo(const PseudoName *table, int count, const char *name, int function)
{
	for (int i = 0; i < count; i++) {
		if (table[i].name[0] == 0 || !equalCase(table[i].name, name))
			continue;
		if (function ? table[i].argument != ArgNone : (table[i].argument == ArgNone ||
								(table[i].flags & PlainToo)))
			return i;
		return -1;
	}
	return -1;
}

/*
 * The HTML Standard, 4.16.2: in an HTML document, the values of these
 * attributes of HTML elements are matched ASCII case-insensitively by
 * attribute selectors without a case flag. Sorted, for bsearch.
 */
static const char caseInsensitiveAttributes[][16] = {
	"accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked", "clear",
	"codetype", "color", "compact", "declare", "defer", "dir", "direction", "disabled", "enctype", "face",
	"frame", "hreflang", "http-equiv", "lang", "language", "link", "media", "method", "multiple", "nohref",
	"noresize", "noshade", "nowrap", "readonly", "rel", "rev", "rules", "scope", "scrolling", "selected",
	"shape", "target", "text", "type", "valign", "valuetype", "vlink",
};

static int compareName(const void *key, const void *entry)
{
	return strcmp(key, entry);
}

static int caseInsensitiveAttribute(const char *name)
{
	return bsearch(name, caseInsensitiveAttributes, sizeof(caseInsensitiveAttributes) /
		       sizeof(caseInsensitiveAttributes[0]), sizeof(caseInsensitiveAttributes[0]), compareName) != NULL;
}

/* ------------------------------------------------------------------ */
/* Freeing                                                            */
/* ------------------------------------------------------------------ */

static void freeCompound(W_CSSCompound *c);

static void freeSimple(W_CSSSimpleSelector *s)
{
	SX_Free(s->name);
	SX_Free(s->lowerName);
	SX_Free(s->namespaceURI);
	SX_Free(s->prefix);
	SX_Free(s->value);
	W_FreeCSSSelectorList(s->argument);
	for (int i = 0; i < s->stringCount; i++)
		SX_Free(s->strings[i]);
	SX_Free(s->strings);
	SX_Free(s->quoted);
	SX_Free(s->levels);
}

static void freeCompound(W_CSSCompound *c)
{
	for (int i = 0; i < c->count; i++)
		freeSimple(&c->simple[i]);
	SX_Free(c->simple);
	memset(c, 0, sizeof(*c));
}

static void freeSelector(W_CSSSelector *s)
{
	for (int i = 0; i < s->count; i++)
		freeCompound(&s->compounds[i]);
	SX_Free(s->compounds);
	for (int i = 0; i < s->pseudoElementCount; i++) {
		W_CSSPseudoElementSelector *p = &s->pseudoElements[i];

		for (int k = 0; k < p->nameCount; k++)
			SX_Free(p->names[k]);
		SX_Free(p->names);
		W_FreeCSSSelectorList(p->argument);
		freeCompound(&p->after);
	}
	SX_Free(s->pseudoElements);
	memset(s, 0, sizeof(*s));
}

void W_FreeCSSSelectorList(W_CSSSelectorList *list)
{
	if (list == NULL)
		return;
	for (int i = 0; i < list->count; i++)
		freeSelector(&list->selectors[i]);
	SX_Free(list->selectors);
	for (int i = 0; i < list->forgivenCount; i++)
		SX_Free(list->forgiven[i].text);
	SX_Free(list->forgiven);
	SX_Free(list);
}

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

/* what a selector being read may hold where it is */
enum {
	AllowPseudoElements = 1,	/* the top of a selector list */
	CompoundOnly = 2,		/* no combinators: :host(), ::slotted(), and what they hold */
	InHas = 4,			/* inside :has(), which cannot hold another */
	AfterPart = 8,			/* the arguments of pseudo-classes after ::part(): pseudo-classes only, none of
					 * them structural */
	Relative = 16,			/* a relative selector: it may start with a combinator */
	Nested = 32			/* a nested rule's: "&" added where it is not written */
};

/* what an argument list inherits */
#define INHERITED (CompoundOnly | InHas | AfterPart)

typedef struct {
	const W_CSSSource *source;
	const W_CSSSelectorOptions *options;
	int nestingSeen;		/* "&" read so far, in arguments too */
} Parser;

typedef struct {
	const W_CSSValue *items;
	int count;
	int i;
} Cursor;

static const W_CSSValue *peek(const Cursor *c)
{
	return c->i < c->count ? &c->items[c->i] : NULL;
}

static const W_CSSValue *peekAt(const Cursor *c, int ahead)
{
	return c->i + ahead < c->count ? &c->items[c->i + ahead] : NULL;
}

static int isDelim(const W_CSSValue *v, unsigned delim)
{
	return v && v->type == W_CSSDelim && v->delim == delim;
}

static int isType(const W_CSSValue *v, W_CSSValueType type)
{
	return v && v->type == type;
}

/* whitespace skipped: 1 when there was some */
static int skipWhitespace(Cursor *c)
{
	int skipped = 0;

	while (c->i < c->count && c->items[c->i].type == W_CSSWhitespace) {
		c->i++;
		skipped = 1;
	}
	return skipped;
}

/* a value list holds a token no selector may: bad strings and urls, closing brackets that close nothing
 * (<any-value> excludes them: the forgiving lists of :is() and :where() cannot forgive them) */
static int holdsBadTokens(const W_CSSValueList *values)
{
	for (int i = 0; i < values->count; i++) {
		const W_CSSValue *v = &values->items[i];

		switch (v->type) {
		case W_CSSBadString:
		case W_CSSBadURL:
		case W_CSSCloseParen:
		case W_CSSCloseSquare:
		case W_CSSCloseCurly:
			return 1;
		case W_CSSFunction:
		case W_CSSBlock:
			if (holdsBadTokens(&v->values))
				return 1;
			break;
		default:
			break;
		}
	}
	return 0;
}

static W_CSSSimpleSelector *addSimple(W_CSSCompound *c, W_CSSSimpleSelectorType type)
{
	W_CSSSimpleSelector *s;

	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : LIST_FIRST_CAPACITY;
		c->simple = SX_Realloc(c->simple, sizeof(W_CSSSimpleSelector) * (size_t)c->capacity);
	}
	s = &c->simple[c->count++];
	memset(s, 0, sizeof(*s));
	s->type = type;
	return s;
}

static W_CSSSelector *addSelector(W_CSSSelectorList *l)
{
	W_CSSSelector *s;

	if (l->count == l->capacity) {
		l->capacity = l->capacity ? l->capacity * 2 : LIST_FIRST_CAPACITY;
		l->selectors = SX_Realloc(l->selectors, sizeof(W_CSSSelector) * (size_t)l->capacity);
	}
	s = &l->selectors[l->count++];
	memset(s, 0, sizeof(*s));
	return s;
}

static W_CSSCompound *addCompound(W_CSSSelector *s)
{
	W_CSSCompound *c;

	if (s->count == s->capacity) {
		s->capacity = s->capacity ? s->capacity * 2 : LIST_FIRST_CAPACITY;
		s->compounds = SX_Realloc(s->compounds, sizeof(W_CSSCompound) * (size_t)s->capacity);
	}
	c = &s->compounds[s->count++];
	memset(c, 0, sizeof(*c));
	return c;
}

static void addForgiven(W_CSSSelectorList *l, char *text)
{
	l->forgiven = SX_Realloc(l->forgiven, sizeof(W_CSSForgivenSelector) * (size_t)(l->forgivenCount + 1));
	l->forgiven[l->forgivenCount].text = text;
	l->forgiven[l->forgivenCount].index = l->count;
	l->forgivenCount++;
}

/* the namespace of a prefix (NULL: none written) for a type or universal selector, or for an attribute */
static int resolveNamespace(const Parser *p, const char *prefix, int attribute, W_CSSSimpleSelector *s)
{
	const W_CSSSelectorOptions *o = p->options;
	const char *defaultNamespace = o ? o->defaultNamespace : NULL;

	if (prefix == NULL) {
		/* without a prefix: an attribute is in no namespace; an element in the default one, if any */
		if (attribute || defaultNamespace == NULL) {
			s->namespaceMatch = attribute ? W_CSSNoNamespace : W_CSSAnyNamespace;
		} else {
			s->namespaceMatch = W_CSSInNamespace;
			s->namespaceURI = SX_Strdup(defaultNamespace);
		}
		return 1;
	}
	if (strcmp(prefix, "*") == 0) {
		s->namespaceMatch = W_CSSAnyNamespace;
		/* "*|E" is "E" where no default namespace applies: written so */
		s->prefix = attribute || defaultNamespace ? SX_Strdup(prefix) : NULL;
		return 1;
	}
	s->prefix = SX_Strdup(prefix);
	if (prefix[0] == 0) {
		s->namespaceMatch = W_CSSNoNamespace;
		return 1;
	}
	for (int i = 0; o && i < o->prefixCount; i++) {
		if (strcmp(o->prefixes[i].prefix, prefix) == 0) {
			s->namespaceMatch = W_CSSInNamespace;
			s->namespaceURI = SX_Strdup(o->prefixes[i].uri);
			return 1;
		}
	}
	return 0;	/* a prefix not declared */
}

/*
 * A namespace prefix and "|" at the cursor: "ns|", "*|", "|". *prefix
 * gets it ("*", "" or the ident), the cursor moves past the bar. 0 (the
 * cursor where it was) when there is none; name: what must follow the
 * bar, an ident (or "*" when star).
 */
static int readPrefix(Cursor *c, const char **prefix, int star)
{
	const W_CSSValue *v = peek(c), *after;
	int skip;

	if (isDelim(v, '|')) {
		skip = 1;
	} else if (isType(v, W_CSSIdent) || isDelim(v, '*')) {
		if (!isDelim(peekAt(c, 1), '|'))
			return 0;
		skip = 2;
	} else {
		return 0;
	}
	after = peekAt(c, skip);
	if (!(isType(after, W_CSSIdent) || (star && isDelim(after, '*'))))
		return 0;
	*prefix = skip == 1 ? "" : v->type == W_CSSIdent ? v->text : "*";
	c->i += skip;
	return 1;
}

static int parseList(Parser *p, const W_CSSValue *items, int count, int flags, int forgiving,
		     W_CSSSelectorList **out);
static int parseCompound(Parser *p, Cursor *c, int flags, W_CSSCompound *compound, W_CSSSelector *selector);

/* the type or universal selector at the start of a compound, if there is one: 0 when it is not valid */
static int parseTypeSelector(Parser *p, Cursor *c, W_CSSCompound *compound, int *read)
{
	const char *prefix = NULL;
	const W_CSSValue *v;
	W_CSSSimpleSelector *s;

	*read = 0;
	if (!readPrefix(c, &prefix, 1)) {
		v = peek(c);
		if (!(isType(v, W_CSSIdent) || isDelim(v, '*')))
			return 1;
		/* an ident or "*" followed by a bar that is not a prefix ("a|", "a|="): not a selector */
		if (isDelim(peekAt(c, 1), '|'))
			return 0;
	}
	v = peek(c);
	s = addSimple(compound, v->type == W_CSSIdent ? W_CSSTypeSelector : W_CSSUniversalSelector);
	if (v->type == W_CSSIdent) {
		s->name = SX_Strdup(v->text);
		s->lowerName = lowercaseCopy(v->text);
	}
	c->i++;
	*read = 1;
	return resolveNamespace(p, prefix, 0, s);
}

/* [ ... ]: the block's values */
static int parseAttribute(Parser *p, const W_CSSValueList *block, W_CSSCompound *compound)
{
	Cursor c = { block->items, block->count, 0 };
	const char *prefix = NULL;
	const W_CSSValue *v;
	W_CSSSimpleSelector *s;
	static const struct {
		unsigned delim;
		W_CSSAttributeOperator op;
	} operators[] = {
		{ '~', W_CSSAttributeIncludes }, { '|', W_CSSAttributeDashMatch }, { '^', W_CSSAttributePrefix },
		{ '$', W_CSSAttributeSuffix }, { '*', W_CSSAttributeSubstring },
	};

	skipWhitespace(&c);
	if (!readPrefix(&c, &prefix, 0) && !isType(peek(&c), W_CSSIdent))
		return 0;
	v = peek(&c);
	if (!isType(v, W_CSSIdent))
		return 0;
	s = addSimple(compound, W_CSSAttributeSelector);
	s->name = SX_Strdup(v->text);
	s->lowerName = lowercaseCopy(v->text);
	c.i++;
	if (!resolveNamespace(p, prefix, 1, s))
		return 0;
	skipWhitespace(&c);
	v = peek(&c);
	if (v == NULL) {
		s->op = W_CSSAttributeExists;
		return 1;
	}
	if (isDelim(v, '=')) {
		s->op = W_CSSAttributeEquals;
		c.i++;
	} else {
		size_t k;

		for (k = 0; k < sizeof(operators) / sizeof(operators[0]); k++)
			if (isDelim(v, operators[k].delim))
				break;
		if (k == sizeof(operators) / sizeof(operators[0]) || !isDelim(peekAt(&c, 1), '='))
			return 0;
		s->op = operators[k].op;
		c.i += 2;
	}
	skipWhitespace(&c);
	v = peek(&c);
	if (!(isType(v, W_CSSIdent) || isType(v, W_CSSString)))
		return 0;
	s->value = SX_Strdup(v->text);
	c.i++;
	skipWhitespace(&c);
	v = peek(&c);
	if (isType(v, W_CSSIdent) && (equalCase(v->text, "i") || equalCase(v->text, "s"))) {
		s->attributeCase = equalCase(v->text, "i") ? W_CSSCaseInsensitive : W_CSSCaseSensitive;
		c.i++;
		skipWhitespace(&c);
	}
	return peek(&c) == NULL;
}

/* idents or strings separated by commas (:lang()); idents only (:dir(), :state()) as one */
static int parseStrings(const W_CSSValueList *args, int languages, W_CSSSimpleSelector *s)
{
	Cursor c = { args->items, args->count, 0 };

	for (;;) {
		const W_CSSValue *v;

		skipWhitespace(&c);
		v = peek(&c);
		if (!(isType(v, W_CSSIdent) || (languages && isType(v, W_CSSString))))
			return 0;
		s->strings = SX_Realloc(s->strings, sizeof(char *) * (size_t)(s->stringCount + 1));
		s->quoted = SX_Realloc(s->quoted, (size_t)(s->stringCount + 1));
		s->strings[s->stringCount] = SX_Strdup(v->text);
		s->quoted[s->stringCount] = (char)(v->type == W_CSSString);
		s->stringCount++;
		c.i++;
		skipWhitespace(&c);
		v = peek(&c);
		if (v == NULL)
			return 1;
		if (!languages || !isType(v, W_CSSComma))
			return 0;
		c.i++;
	}
}

/* integers separated by commas: :heading() */
static int parseLevels(const W_CSSValueList *args, W_CSSSimpleSelector *s)
{
	Cursor c = { args->items, args->count, 0 };

	for (;;) {
		const W_CSSValue *v;

		skipWhitespace(&c);
		v = peek(&c);
		if (!isType(v, W_CSSNumber) || !v->integer)
			return 0;
		s->levels = SX_Realloc(s->levels, sizeof(long) * (size_t)(s->levelCount + 1));
		s->levels[s->levelCount++] = v->number >= (double)LONG_MAX ? LONG_MAX
					     : v->number <= (double)LONG_MIN ? LONG_MIN : (long)v->number;
		c.i++;
		skipWhitespace(&c);
		v = peek(&c);
		if (v == NULL)
			return 1;
		if (!isType(v, W_CSSComma))
			return 0;
		c.i++;
	}
}

/* An+B, then "of S" where allowed */
static int parseNth(Parser *p, const W_CSSValueList *args, int of, int flags, W_CSSSimpleSelector *s)
{
	int split = args->count;
	W_CSSValueList anb;

	if (of) {
		for (int i = 0; i < args->count; i++) {
			if (isType(&args->items[i], W_CSSIdent) && equalCase(args->items[i].text, "of")) {
				split = i;
				break;
			}
		}
	}
	anb.items = args->items;
	anb.count = split;
	anb.capacity = split;
	if (!W_ParseCSSAnPlusB(&anb, &s->a, &s->b))
		return 0;
	if (split == args->count)
		return 1;
	return parseList(p, args->items + split + 1, args->count - split - 1, flags & InHas, 0, &s->argument);
}

/* a compound alone, as :host() and ::slotted() take it */
static int parseCompoundArgument(Parser *p, const W_CSSValueList *args, int flags, W_CSSSelectorList **out)
{
	if (!parseList(p, args->items, args->count, (flags & InHas) | CompoundOnly, 0, out))
		return 0;
	return (*out)->count == 1;
}

/* ":" and the pseudo-class at the cursor (on its name) */
static int parsePseudoClass(Parser *p, Cursor *c, int flags, W_CSSCompound *compound)
{
	const W_CSSValue *v = peek(c);
	int function = v->type == W_CSSFunction;
	int index = findPseudo(pseudoClasses, W_CSSPseudoClassCount, v->text, function);
	W_CSSSimpleSelector *s;
	const PseudoName *name;
	int inherited = flags & INHERITED;

	if (index < 0)
		return 0;
	name = &pseudoClasses[index];
	if ((flags & AfterPart) && (name->flags & Structural))
		return 0;
	if (index == W_CSSPseudoHas && (flags & InHas))
		return 0;
	c->i++;
	s = addSimple(compound, W_CSSPseudoClassSelector);
	s->pseudo = (W_CSSPseudoClass)index;
	if (index == W_CSSPseudoScope && p->options && p->options->scoped)
		p->nestingSeen++;
	if (!function)
		return 1;
	switch ((ArgumentKind)name->argument) {
	case ArgForgiving:
		return parseList(p, v->values.items, v->values.count, inherited, 1, &s->argument);
	case ArgList:
		return parseList(p, v->values.items, v->values.count, inherited, 0, &s->argument);
	case ArgRelative:
		return parseList(p, v->values.items, v->values.count, InHas | Relative, 0, &s->argument);
	case ArgNth:
		return parseNth(p, &v->values, 0, flags, s);
	case ArgNthOf:
		return parseNth(p, &v->values, 1, flags, s);
	case ArgLanguages:
		return parseStrings(&v->values, 1, s);
	case ArgIdent:
		return parseStrings(&v->values, 0, s);
	case ArgLevels:
		return parseLevels(&v->values, s);
	case ArgCompound:
		return parseCompoundArgument(p, &v->values, flags, &s->argument);
	default:
		return 0;
	}
}

/* ::part()'s names: idents separated by whitespace */
static int parsePartNames(const W_CSSValueList *args, W_CSSPseudoElementSelector *e)
{
	Cursor c = { args->items, args->count, 0 };

	skipWhitespace(&c);
	while (peek(&c)) {
		const W_CSSValue *v = peek(&c);

		if (!isType(v, W_CSSIdent))
			return 0;
		e->names = SX_Realloc(e->names, sizeof(char *) * (size_t)(e->nameCount + 1));
		e->names[e->nameCount++] = SX_Strdup(v->text);
		c.i++;
		skipWhitespace(&c);
	}
	return e->nameCount > 0;
}

/* the pseudo-element at the cursor (on its name, after its colons); previous: the one it follows, if any */
static int parsePseudoElement(Parser *p, Cursor *c, int legacy, W_CSSSelector *selector)
{
	const W_CSSValue *v = peek(c);
	int function = v->type == W_CSSFunction;
	int index = findPseudo(pseudoElements, W_CSSPseudoElementCount, v->text, function);
	const W_CSSPseudoElementSelector *previous;
	W_CSSPseudoElementSelector *e;

	if (index <= 0 || (legacy && !(pseudoElements[index].flags & Legacy)))
		return 0;
	previous = selector->pseudoElementCount ? &selector->pseudoElements[selector->pseudoElementCount - 1] : NULL;
	if (previous) {
		/* what may follow what (CSS Pseudo-Elements 4, CSS Scoping) */
		switch (previous->kind) {
		case W_CSSPseudoPart:
			if (index == W_CSSPseudoPart || index == W_CSSPseudoSlotted)
				return 0;
			break;
		case W_CSSPseudoSlotted:
			if (!(pseudoElements[index].flags & TreeAbiding))
				return 0;
			break;
		case W_CSSPseudoBefore:
		case W_CSSPseudoAfter:
			if (index != W_CSSPseudoMarker || previous->after.count)
				return 0;
			break;
		default:
			return 0;
		}
	}
	c->i++;
	selector->pseudoElements = SX_Realloc(selector->pseudoElements, sizeof(W_CSSPseudoElementSelector) *
					    (size_t)(selector->pseudoElementCount + 1));
	e = &selector->pseudoElements[selector->pseudoElementCount++];
	memset(e, 0, sizeof(*e));
	e->kind = (W_CSSPseudoElement)index;
	e->legacy = legacy;
	if (!function)
		return 1;
	switch ((ArgumentKind)pseudoElements[index].argument) {
	case ArgIdent:
		if (!parsePartNames(&v->values, e))
			return 0;
		return e->nameCount == 1;
	case ArgIdents:
		return parsePartNames(&v->values, e);
	case ArgCompound:
		return parseCompoundArgument(p, &v->values, 0, &e->argument);
	default:
		return 0;
	}
}

/* at a ":": a pseudo-element ("::x", or a legacy ":before") or not */
static int atPseudoElement(const Cursor *c)
{
	const W_CSSValue *next = peekAt(c, 1);

	if (isType(next, W_CSSColon))
		return 1;
	if (isType(next, W_CSSIdent)) {
		int index = findPseudo(pseudoElements, W_CSSPseudoElementCount, next->text, 0);

		return index > 0 && (pseudoElements[index].flags & Legacy);
	}
	return 0;
}

/* the pseudo-elements at the end of a selector, each with the pseudo-classes that may follow it */
static int parsePseudoElements(Parser *p, Cursor *c, W_CSSSelector *selector)
{
	while (isType(peek(c), W_CSSColon)) {
		W_CSSPseudoElementSelector *last;
		int legacy;

		if (atPseudoElement(c)) {
			legacy = !isType(peekAt(c, 1), W_CSSColon);
			c->i += legacy ? 1 : 2;
			if (!(isType(peek(c), W_CSSIdent) || isType(peek(c), W_CSSFunction)))
				return 0;
			if (!parsePseudoElement(p, c, legacy, selector))
				return 0;
			continue;
		}
		last = &selector->pseudoElements[selector->pseudoElementCount - 1];
		c->i++;
		if (!(isType(peek(c), W_CSSIdent) || isType(peek(c), W_CSSFunction)))
			return 0;
		if (last->kind == W_CSSPseudoPart && selector->pseudoElementCount == 1) {
			/* after ::part(): pseudo-classes that do not depend on the tree */
			if (!parsePseudoClass(p, c, AfterPart, &last->after))
				return 0;
		} else if (last->kind == W_CSSPseudoSlotted) {
			return 0;
		} else {
			/* after another: the user action pseudo-classes */
			int index = findPseudo(pseudoClasses, W_CSSPseudoClassCount, peek(c)->text,
					       peek(c)->type == W_CSSFunction);

			if (index < 0 || !(pseudoClasses[index].flags & UserAction))
				return 0;
			if (!parsePseudoClass(p, c, 0, &last->after))
				return 0;
		}
	}
	return 1;
}

/* a compound selector: 0 when there is none at the cursor, or it is not valid */
static int parseCompound(Parser *p, Cursor *c, int flags, W_CSSCompound *compound, W_CSSSelector *selector)
{
	int read = 0, typeRead;

	if (!parseTypeSelector(p, c, compound, &typeRead))
		return 0;
	if (typeRead && (flags & AfterPart))
		return 0;
	read = typeRead;
	for (;;) {
		const W_CSSValue *v = peek(c);
		W_CSSSimpleSelector *s;

		if (v == NULL)
			break;
		if (v->type == W_CSSColon) {
			if (atPseudoElement(c)) {
				if (!(flags & AllowPseudoElements))
					return 0;
				return parsePseudoElements(p, c, selector);
			}
			c->i++;
			if (!(isType(peek(c), W_CSSIdent) || isType(peek(c), W_CSSFunction)))
				return 0;
			if (!parsePseudoClass(p, c, flags, compound))
				return 0;
			read = 1;
			continue;
		}
		if (flags & AfterPart)
			return 0;
		if (v->type == W_CSSHash) {
			if (!v->hashID)
				return 0;
			s = addSimple(compound, W_CSSIDSelector);
			s->name = SX_Strdup(v->text);
			c->i++;
		} else if (isDelim(v, '.')) {
			const W_CSSValue *name = peekAt(c, 1);

			if (!isType(name, W_CSSIdent))
				return 0;
			s = addSimple(compound, W_CSSClassSelector);
			s->name = SX_Strdup(name->text);
			c->i += 2;
		} else if (v->type == W_CSSBlock && v->bracket == W_CSSOpenSquare) {
			if (!parseAttribute(p, &v->values, compound))
				return 0;
			c->i++;
		} else if (isDelim(v, '&')) {
			s = addSimple(compound, W_CSSNestingSelector);
			s->nestingParent = p->options ? p->options->parent : NULL;
			p->nestingSeen++;
			c->i++;
		} else {
			break;
		}
		read = 1;
	}
	return read;
}

static W_CSSCombinator combinatorOf(const W_CSSValue *v, int *found)
{
	*found = 1;
	if (isDelim(v, '>'))
		return W_CSSChild;
	if (isDelim(v, '+'))
		return W_CSSNextSibling;
	if (isDelim(v, '~'))
		return W_CSSSubsequentSibling;
	*found = 0;
	return W_CSSDescendant;
}

/* compound added at the left end, holding one selector of type */
static void addLeftEnd(W_CSSSelector *s, W_CSSSimpleSelectorType type, W_CSSCombinator combinator,
		       const W_CSSSelectorList *parent)
{
	W_CSSCompound *c = addCompound(s);
	W_CSSSimpleSelector *simple = addSimple(c, type);

	simple->nestingParent = parent;
	s->compounds[s->count - 2].combinator = combinator;
}

/* a complex selector (or a relative one) from the whole of the cursor */
static int parseComplex(Parser *p, Cursor *c, int flags, W_CSSSelector *s)
{
	W_CSSCombinator leading = W_CSSDescendant, pending = W_CSSDescendant;
	int hasLeading = 0, seen = p->nestingSeen;

	skipWhitespace(c);
	if (flags & (Relative | Nested)) {
		leading = combinatorOf(peek(c), &hasLeading);
		if (hasLeading) {
			c->i++;
			skipWhitespace(c);
		}
	}
	for (;;) {
		W_CSSCompound *compound = addCompound(s);
		int found, whitespace;

		compound->combinator = pending;
		if (!parseCompound(p, c, flags, compound, s))
			return 0;
		whitespace = skipWhitespace(c);
		if (peek(c) == NULL)
			break;
		if (s->pseudoElementCount)
			return 0;	/* nothing after a pseudo-element: no combinator, no compound */
		pending = combinatorOf(peek(c), &found);
		if (found) {
			c->i++;
			skipWhitespace(c);
			if (peek(c) == NULL)
				return 0;
		} else if (!whitespace) {
			return 0;
		}
		if (flags & CompoundOnly)
			return 0;
	}
	/* compounds[0] the subject: the ones read left to right reversed, each keeping the combinator on its left */
	for (int i = 0, k = s->count - 1; i < k; i++, k--) {
		W_CSSCompound t = s->compounds[i];

		s->compounds[i] = s->compounds[k];
		s->compounds[k] = t;
	}
	s->compounds[s->count - 1].combinator = W_CSSDescendant;
	if (flags & Relative) {
		addLeftEnd(s, W_CSSAnchorSelector, leading, NULL);
		s->relative = 1;
	} else if ((flags & Nested) && (hasLeading || p->nestingSeen == seen)) {
		/* CSS Nesting 3.1: a selector starting with a combinator, or without "&", is relative to "&" */
		addLeftEnd(s, W_CSSNestingSelector, leading, p->options ? p->options->parent : NULL);
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Specificity (17)                                                   */
/* ------------------------------------------------------------------ */

static unsigned addSpecificity(unsigned x, unsigned y)
{
	unsigned a = W_CSS_SPECIFICITY_A(x) + W_CSS_SPECIFICITY_A(y);
	unsigned b = W_CSS_SPECIFICITY_B(x) + W_CSS_SPECIFICITY_B(y);
	unsigned c = W_CSS_SPECIFICITY_C(x) + W_CSS_SPECIFICITY_C(y);

	return W_CSS_SPECIFICITY(a > W_CSS_SPECIFICITY_MAX ? W_CSS_SPECIFICITY_MAX : a,
				 b > W_CSS_SPECIFICITY_MAX ? W_CSS_SPECIFICITY_MAX : b,
				 c > W_CSS_SPECIFICITY_MAX ? W_CSS_SPECIFICITY_MAX : c);
}

/* the most specific of a list's selectors */
static unsigned listSpecificity(const W_CSSSelectorList *l)
{
	unsigned most = 0;

	for (int i = 0; l && i < l->count; i++)
		if (l->selectors[i].specificity > most)
			most = l->selectors[i].specificity;
	return most;
}

static unsigned compoundSpecificity(const W_CSSCompound *c)
{
	unsigned total = 0;

	for (int i = 0; i < c->count; i++) {
		const W_CSSSimpleSelector *s = &c->simple[i];
		unsigned one = 0;

		switch (s->type) {
		case W_CSSIDSelector: one = W_CSS_SPECIFICITY(1, 0, 0); break;
		case W_CSSClassSelector:
		case W_CSSAttributeSelector: one = W_CSS_SPECIFICITY(0, 1, 0); break;
		case W_CSSTypeSelector: one = W_CSS_SPECIFICITY(0, 0, 1); break;
		case W_CSSNestingSelector:
			/* CSS Nesting 4: as :is() of the parent rule's selectors; :scope's at the top */
			one = s->nestingParent ? listSpecificity(s->nestingParent) : W_CSS_SPECIFICITY(0, 1, 0);
			break;
		case W_CSSPseudoClassSelector:
			switch (s->pseudo) {
			case W_CSSPseudoIs:
			case W_CSSPseudoNot:
			case W_CSSPseudoHas: one = listSpecificity(s->argument); break;
			case W_CSSPseudoWhere: one = 0; break;
			default:
				/* :nth-child(of S), :host(): the pseudo-class and its argument */
				one = addSpecificity(W_CSS_SPECIFICITY(0, 1, 0), listSpecificity(s->argument));
				break;
			}
			break;
		default: break;
		}
		total = addSpecificity(total, one);
	}
	return total;
}

static unsigned selectorSpecificity(const W_CSSSelector *s)
{
	unsigned total = 0;

	for (int i = 0; i < s->count; i++)
		total = addSpecificity(total, compoundSpecificity(&s->compounds[i]));
	for (int i = 0; i < s->pseudoElementCount; i++) {
		const W_CSSPseudoElementSelector *e = &s->pseudoElements[i];

		total = addSpecificity(total, W_CSS_SPECIFICITY(0, 0, 1));
		total = addSpecificity(total, listSpecificity(e->argument));
		total = addSpecificity(total, compoundSpecificity(&e->after));
	}
	return total;
}

/* ------------------------------------------------------------------ */
/* Lists                                                              */
/* ------------------------------------------------------------------ */

/* items[0..count) without the whitespace at either end */
static void trim(const W_CSSValue **items, int *count)
{
	while (*count && (*items)[0].type == W_CSSWhitespace) {
		(*items)++;
		(*count)--;
	}
	while (*count && (*items)[*count - 1].type == W_CSSWhitespace)
		(*count)--;
}

/* a function's or block's closing bracket was written (the end of the input did not close it) */
static int isClosed(const W_CSSSource *source, const W_CSSValue *v)
{
	unsigned closer = v->type == W_CSSFunction || v->bracket == W_CSSOpenParen ? ')'
			  : v->bracket == W_CSSOpenSquare ? ']' : '}';

	return v->end > v->start && v->end <= source->length && source->codePoints[v->end - 1] == closer &&
	       (v->values.count == 0 || v->values.items[v->values.count - 1].end < v->end);
}

/*
 * The text of a forgiven item, items[0..n), to be written back inside
 * its pseudo-class's parentheses. Where the end of the input closed what
 * the item opened (a string, a url, functions, blocks: CSS Syntax 4.3),
 * the closing is written, or the parenthesis after it would be read into
 * it; a "\" just before the end stands for U+FFFD there, and is written
 * so.
 */
static char *forgivenText(const W_CSSSource *source, const W_CSSValue *items, int n)
{
	const W_CSSValue *open[W_CSS_MAX_NESTING + 2];
	int depth = 0, backslashes = 0, inString;
	size_t start = items[0].start, end = items[n - 1].end;
	Text t = { 0 };
	char *raw;

	for (const W_CSSValue *v = &items[n - 1]; v && depth < W_CSS_MAX_NESTING + 2;) {
		open[depth++] = v;
		if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && !isClosed(source, v) && v->values.count)
			v = &v->values.items[v->values.count - 1];
		else
			v = NULL;
	}
	inString = open[depth - 1]->type == W_CSSString && open[depth - 1]->unclosed;
	if (end == source->length)
		while ((size_t)backslashes < end - start && source->codePoints[end - 1 - (size_t)backslashes] == '\\')
			backslashes++;
	raw = W_CSSSourceText(source, start, end - (size_t)(backslashes % 2));
	textAdd(&t, raw);
	SX_Free(raw);
	if (backslashes % 2 && !inString)
		textAddCodePoint(&t, REPLACEMENT_CHARACTER);
	for (int i = depth - 1; i >= 0; i--) {
		const W_CSSValue *v = open[i];

		if (v->type == W_CSSString && v->unclosed)
			textAddCodePoint(&t, source->codePoints[v->start]);
		else if (v->type == W_CSSURL && v->unclosed)
			textAdd(&t, ")");
		else if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && !isClosed(source, v))
			textAdd(&t, v->type == W_CSSFunction || v->bracket == W_CSSOpenParen ? ")"
				    : v->bracket == W_CSSOpenSquare ? "]" : "}");
	}
	return t.s;
}

static int parseList(Parser *p, const W_CSSValue *items, int count, int flags, int forgiving,
		     W_CSSSelectorList **out)
{
	W_CSSSelectorList *l = SX_Alloc(sizeof(W_CSSSelectorList));
	int start = 0;

	*out = l;
	for (int i = 0; i <= count; i++) {
		const W_CSSValue *item;
		int n, ok;
		W_CSSSelector *s;
		Cursor c;

		if (i < count && items[i].type != W_CSSComma)
			continue;
		item = items + start;
		n = i - start;
		start = i + 1;
		trim(&item, &n);
		s = addSelector(l);
		c = (Cursor){ item, n, 0 };
		ok = n > 0 && parseComplex(p, &c, flags, s);
		if (ok) {
			s->specificity = selectorSpecificity(s);
			continue;
		}
		freeSelector(s);
		l->count--;
		if (!forgiving)
			return 0;
		addForgiven(l, n ? forgivenText(p->source, item, n) : SX_Strdup(""));
	}
	return 1;
}

W_CSSSelectorList *W_ParseCSSSelectorList(const W_CSSSource *source, const W_CSSValueList *values,
					  const W_CSSSelectorOptions *options)
{
	Parser p = { source, options, 0 };
	W_CSSSelectorList *list;
	int flags = AllowPseudoElements;

	if (holdsBadTokens(values))
		return NULL;
	if (options && options->nested)
		flags |= Nested;
	if (!parseList(&p, values->items, values->count, flags, 0, &list)) {
		W_FreeCSSSelectorList(list);
		return NULL;
	}
	return list;
}

W_CSSSelectorList *W_ParseCSSSelectorText(const char *text, const W_CSSSelectorOptions *options)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSValueList values = { 0 };
	W_CSSSelectorList *list;

	W_ParseCSSComponentValues(source, &values);
	list = W_ParseCSSSelectorList(source, &values, options);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return list;
}

W_CSSPseudoElement W_CSSSelectorPseudoElement(const W_CSSSelector *selector)
{
	return selector->pseudoElementCount ? selector->pseudoElements[0].kind : W_CSSNoPseudoElement;
}

/* ------------------------------------------------------------------ */
/* Writing back (CSSOM 6.7.2)                                         */
/* ------------------------------------------------------------------ */

static void writeList(Text *t, const W_CSSSelectorList *l);

static void writeAnPlusB(Text *t, long a, long b)
{
	if (a == 0) {
		textAddLong(t, b);
		return;
	}
	if (a == 1)
		textAdd(t, "n");
	else if (a == -1)
		textAdd(t, "-n");
	else {
		textAddLong(t, a);
		textAdd(t, "n");
	}
	if (b > 0) {
		textAdd(t, "+");
		textAddLong(t, b);
	} else if (b < 0) {
		textAddLong(t, b);
	}
}

static void writePrefix(Text *t, const char *prefix)
{
	if (prefix == NULL)
		return;
	if (strcmp(prefix, "*") == 0)
		textAdd(t, "*");
	else
		textAddIdent(t, prefix);
	textAdd(t, "|");
}

static void writePseudoClass(Text *t, const W_CSSSimpleSelector *s)
{
	textAdd(t, ":");
	textAdd(t, pseudoClasses[s->pseudo].name);
	switch ((ArgumentKind)pseudoClasses[s->pseudo].argument) {
	case ArgForgiving:
	case ArgList:
	case ArgRelative:
	case ArgCompound:
		if (s->argument == NULL)
			return;
		textAdd(t, "(");
		writeList(t, s->argument);
		break;
	case ArgNth:
	case ArgNthOf:
		textAdd(t, "(");
		writeAnPlusB(t, s->a, s->b);
		if (s->argument) {
			textAdd(t, " of ");
			writeList(t, s->argument);
		}
		break;
	case ArgLanguages:
	case ArgIdent:
		textAdd(t, "(");
		for (int i = 0; i < s->stringCount; i++) {
			if (i)
				textAdd(t, ", ");
			if (s->quoted[i])
				textAddString(t, s->strings[i]);
			else
				textAddIdent(t, s->strings[i]);
		}
		break;
	case ArgLevels:
		if (s->levelCount == 0)
			return;
		textAdd(t, "(");
		for (int i = 0; i < s->levelCount; i++) {
			if (i)
				textAdd(t, ", ");
			textAddLong(t, s->levels[i]);
		}
		break;
	default:
		return;
	}
	textAdd(t, ")");
}

static void writeCompound(Text *t, const W_CSSCompound *c)
{
	static const char operators[][3] = { "", "=", "~=", "|=", "^=", "$=", "*=" };

	for (int i = 0; i < c->count; i++) {
		const W_CSSSimpleSelector *s = &c->simple[i];

		switch (s->type) {
		case W_CSSTypeSelector:
			writePrefix(t, s->prefix);
			textAddIdent(t, s->name);
			break;
		case W_CSSUniversalSelector:
			/* "*" left out before other selectors, when no prefix needs it */
			writePrefix(t, s->prefix);
			if (s->prefix || c->count == 1)
				textAdd(t, "*");
			break;
		case W_CSSIDSelector:
			textAdd(t, "#");
			textAddIdent(t, s->name);
			break;
		case W_CSSClassSelector:
			textAdd(t, ".");
			textAddIdent(t, s->name);
			break;
		case W_CSSAttributeSelector:
			textAdd(t, "[");
			if (s->prefix && s->prefix[0])
				writePrefix(t, s->prefix);
			textAddIdent(t, s->name);
			if (s->op != W_CSSAttributeExists) {
				textAdd(t, operators[s->op]);
				textAddString(t, s->value);
				if (s->attributeCase == W_CSSCaseInsensitive)
					textAdd(t, " i");
				else if (s->attributeCase == W_CSSCaseSensitive)
					textAdd(t, " s");
			}
			textAdd(t, "]");
			break;
		case W_CSSPseudoClassSelector:
			writePseudoClass(t, s);
			break;
		case W_CSSNestingSelector:
			textAdd(t, "&");
			break;
		case W_CSSAnchorSelector:
			break;
		}
	}
}

static void writeCombinator(Text *t, W_CSSCombinator combinator, int leading)
{
	static const char combinators[][4] = { " ", " > ", " + ", " ~ " };

	if (leading)
		textAdd(t, combinator == W_CSSDescendant ? "" : combinators[combinator] + 1);
	else
		textAdd(t, combinators[combinator]);
}

static void writeSelector(Text *t, const W_CSSSelector *s)
{
	int k = s->count - 1;

	if (s->relative) {
		k--;
		writeCombinator(t, s->compounds[k].combinator, 1);
	}
	for (; k >= 0; k--) {
		writeCompound(t, &s->compounds[k]);
		if (k > 0)
			writeCombinator(t, s->compounds[k - 1].combinator, 0);
	}
	for (int i = 0; i < s->pseudoElementCount; i++) {
		const W_CSSPseudoElementSelector *e = &s->pseudoElements[i];

		textAdd(t, "::");
		textAdd(t, pseudoElements[e->kind].name);
		if (e->nameCount || e->argument) {
			textAdd(t, "(");
			for (int n = 0; n < e->nameCount; n++) {
				if (n)
					textAdd(t, " ");
				textAddIdent(t, e->names[n]);
			}
			if (e->argument)
				writeList(t, e->argument);
			textAdd(t, ")");
		}
		writeCompound(t, &e->after);
	}
}

static void writeList(Text *t, const W_CSSSelectorList *l)
{
	int forgiven = 0, first = 1;

	for (int i = 0; i <= l->count; i++) {
		for (; forgiven < l->forgivenCount && l->forgiven[forgiven].index == i; forgiven++) {
			if (!first)
				textAdd(t, ", ");
			textAdd(t, l->forgiven[forgiven].text);
			first = 0;
		}
		if (i == l->count)
			break;
		if (!first)
			textAdd(t, ", ");
		writeSelector(t, &l->selectors[i]);
		first = 0;
	}
}

char *W_CSSSelectorListText(const W_CSSSelectorList *list)
{
	Text t = { 0 };

	textAdd(&t, "");
	writeList(&t, list);
	return t.s;
}

/* ------------------------------------------------------------------ */
/* The tree                                                           */
/* ------------------------------------------------------------------ */

static const W_DomNode *parentElement(const W_DomNode *e)
{
	return e->parent && e->parent->type == W_DomElement ? e->parent : NULL;
}

static const W_DomNode *previousElement(const W_DomNode *e)
{
	for (e = e->previous; e; e = e->previous)
		if (e->type == W_DomElement)
			return e;
	return NULL;
}

static const W_DomNode *nextElement(const W_DomNode *e)
{
	for (e = e->next; e; e = e->next)
		if (e->type == W_DomElement)
			return e;
	return NULL;
}

/* the node after n in tree order, under root; NULL past the last */
static const W_DomNode *following(const W_DomNode *n, const W_DomNode *root)
{
	if (n->first)
		return n->first;
	while (n && n != root) {
		if (n->next)
			return n->next;
		n = n->parent;
	}
	return NULL;
}

/* the node after n's subtree in tree order, under root */
static const W_DomNode *followingSkipping(const W_DomNode *n, const W_DomNode *root)
{
	while (n && n != root) {
		if (n->next)
			return n->next;
		n = n->parent;
	}
	return NULL;
}

static const W_DomNode *rootOf(const W_DomNode *n)
{
	while (n->parent)
		n = n->parent;
	return n;
}

static int isAncestorOrSelf(const W_DomNode *ancestor, const W_DomNode *n)
{
	for (; n; n = n->parent)
		if (n == ancestor)
			return 1;
	return 0;
}

static int isHTMLElement(const W_DomNode *e, const char *name)
{
	return W_DomIsHTML(e, name);
}

static int hasAttribute(const W_DomNode *e, const char *name)
{
	return W_DomAttributeValue(e, name) != NULL;
}

static int sameNamespace(const W_DomNode *a, const W_DomNode *b)
{
	if (a->ns != b->ns)
		return 0;
	return a->ns != W_DomNamespaceOther || strcmp(a->namespaceURI, b->namespaceURI) == 0;
}

static const W_DomNode *elementWithID(const W_DomNode *root, const char *id)
{
	for (const W_DomNode *n = root; n; n = following(n, root)) {
		const char *value;

		if (n->type == W_DomElement && (value = W_DomAttributeValue(n, "id")) && strcmp(value, id) == 0)
			return n;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Form controls (HTML Standard, 4.10)                                */
/* ------------------------------------------------------------------ */

enum {
	ReadonlyApplies = 1,
	RequiredApplies = 2,
	PlaceholderApplies = 4,
	AutoDirectionality = 8	/* an auto-directionality form-associated element (the value gives dir=auto) */
};

typedef enum {
	InputHidden, InputText, InputSearch, InputTel, InputURL, InputEmail, InputPassword, InputDate, InputMonth,
	InputWeek, InputTime, InputDateTimeLocal, InputNumber, InputRange, InputColor, InputCheckbox, InputRadio,
	InputFile, InputSubmit, InputImage, InputReset, InputButton
} InputType;

/* the states of input's type attribute and the attributes that apply to each (4.10.5's summary table) */
static const struct {
	char name[16];
	unsigned char flags;
} inputTypes[] = {
	{ "hidden", AutoDirectionality },
	{ "text", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "search", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "tel", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "url", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "email", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "password", ReadonlyApplies | RequiredApplies | PlaceholderApplies | AutoDirectionality },
	{ "date", ReadonlyApplies | RequiredApplies },
	{ "month", ReadonlyApplies | RequiredApplies },
	{ "week", ReadonlyApplies | RequiredApplies },
	{ "time", ReadonlyApplies | RequiredApplies },
	{ "datetime-local", ReadonlyApplies | RequiredApplies },
	{ "number", ReadonlyApplies | RequiredApplies | PlaceholderApplies },
	{ "range", 0 },
	{ "color", 0 },
	{ "checkbox", RequiredApplies },
	{ "radio", RequiredApplies },
	{ "file", RequiredApplies },
	{ "submit", AutoDirectionality },
	{ "image", 0 },
	{ "reset", AutoDirectionality },
	{ "button", AutoDirectionality },
};

/* an input's type: its attribute's state; missing or not one, the Text state */
static InputType inputType(const W_DomNode *input)
{
	const char *type = W_DomAttributeValue(input, "type");

	for (size_t i = 0; type && i < sizeof(inputTypes) / sizeof(inputTypes[0]); i++)
		if (equalCase(type, inputTypes[i].name))
			return (InputType)i;
	return InputText;
}

static int isInput(const W_DomNode *e, InputType type)
{
	return isHTMLElement(e, "input") && inputType(e) == type;
}

static int askState(const W_CSSMatchContext *ctx, const W_DomNode *e, W_CSSPseudoClass pseudo)
{
	return ctx->state ? ctx->state(ctx->data, e, pseudo) : -1;
}

/* in a fieldset that is disabled, and not in its first legend */
static int inDisabledFieldset(const W_DomNode *e)
{
	const W_DomNode *child = e;

	for (const W_DomNode *p = parentElement(e); p; child = p, p = parentElement(p)) {
		const W_DomNode *legend = NULL;

		if (!isHTMLElement(p, "fieldset") || !hasAttribute(p, "disabled"))
			continue;
		for (const W_DomNode *k = p->first; k && !legend; k = k->next)
			if (isHTMLElement(k, "legend"))
				legend = k;
		if (child != legend)
			return 1;
	}
	return 0;
}

static int isFormControl(const W_DomNode *e)
{
	return isHTMLElement(e, "button") || isHTMLElement(e, "input") || isHTMLElement(e, "select") ||
	       isHTMLElement(e, "textarea");
}

/* :enabled and :disabled apply to it */
static int canBeDisabled(const W_DomNode *e)
{
	return isFormControl(e) || isHTMLElement(e, "fieldset") || isHTMLElement(e, "optgroup") ||
	       isHTMLElement(e, "option");
}

/* actually disabled (4.16.3, :disabled) */
static int isDisabled(const W_DomNode *e)
{
	const W_DomNode *p;

	if (isFormControl(e) || isHTMLElement(e, "fieldset"))
		return hasAttribute(e, "disabled") || inDisabledFieldset(e);
	if (isHTMLElement(e, "optgroup"))
		return hasAttribute(e, "disabled");
	if (isHTMLElement(e, "option"))
		return hasAttribute(e, "disabled") ||
		       ((p = parentElement(e)) && isHTMLElement(p, "optgroup") && hasAttribute(p, "disabled"));
	return 0;
}

/* a non-negative integer by the HTML Standard's rules (2.3.4.2) */
static int parseNonNegative(const char *s, long *value)
{
	while (isASCIIWhitespace((unsigned char)*s))
		s++;
	if (*s == '+')
		s++;
	if (*s < '0' || *s > '9')
		return 0;
	*value = 0;
	for (; *s >= '0' && *s <= '9'; s++)
		*value = *value > (LONG_MAX - 9) / 10 ? LONG_MAX : *value * 10 + (*s - '0');
	return 1;
}

static const W_DomNode *selectOf(const W_DomNode *option)
{
	const W_DomNode *p = parentElement(option);

	if (p && isHTMLElement(p, "optgroup"))
		p = parentElement(p);
	return p && isHTMLElement(p, "select") ? p : NULL;
}

/* an option's selectedness as the document leaves it: the selected attribute, and the selectedness setting
 * algorithm of a select that shows one option (4.10.7) */
static int optionSelected(const W_DomNode *option)
{
	const W_DomNode *select = selectOf(option), *last = NULL, *firstEnabled = NULL;
	const char *sizeText;
	long size = 1;

	if (select == NULL || hasAttribute(select, "multiple"))
		return hasAttribute(option, "selected");
	if ((sizeText = W_DomAttributeValue(select, "size")) && parseNonNegative(sizeText, &size) && size == 0)
		size = 1;
	for (const W_DomNode *k = select->first; k; k = k->next) {
		const W_DomNode *o = k, *group = NULL;

		if (isHTMLElement(k, "optgroup")) {
			group = k;
			o = k->first;
		}
		for (; o; o = group ? o->next : NULL) {
			if (!isHTMLElement(o, "option"))
				continue;
			if (hasAttribute(o, "selected"))
				last = o;
			if (!firstEnabled && !isDisabled(o))
				firstEnabled = o;
		}
	}
	if (last)
		return option == last;
	return size == 1 && option == firstEnabled;
}

static int checkedness(const W_CSSMatchContext *ctx, const W_DomNode *e)
{
	int state = askState(ctx, e, W_CSSPseudoChecked);

	if (state >= 0)
		return state;
	if (isInput(e, InputCheckbox) || isInput(e, InputRadio))
		return hasAttribute(e, "checked");
	if (isHTMLElement(e, "option"))
		return optionSelected(e);
	return 0;
}

/* a form-associated element's form owner (4.10.17.3) */
static const W_DomNode *formOwner(const W_DomNode *e)
{
	const char *form = W_DomAttributeValue(e, "form");

	if (form) {
		const W_DomNode *f = elementWithID(rootOf(e), form);

		return f && isHTMLElement(f, "form") ? f : NULL;
	}
	for (const W_DomNode *p = parentElement(e); p; p = parentElement(p))
		if (isHTMLElement(p, "form"))
			return p;
	return NULL;
}

static int isSubmitButton(const W_DomNode *e)
{
	const char *type;

	if (isHTMLElement(e, "button"))
		return !(type = W_DomAttributeValue(e, "type")) || !(equalCase(type, "reset") || equalCase(type, "button"));
	return isInput(e, InputSubmit) || isInput(e, InputImage);
}

/* the first submit button in tree order whose form owner is e's */
static int isDefaultButton(const W_DomNode *e)
{
	const W_DomNode *form = formOwner(e), *root;

	if (form == NULL)
		return 0;
	root = rootOf(e);
	for (const W_DomNode *n = root; n; n = following(n, root))
		if (n->type == W_DomElement && isSubmitButton(n) && formOwner(n) == form)
			return n == e;
	return 0;
}

/* a radio button with none checked in its group */
static int radioIndeterminate(const W_CSSMatchContext *ctx, const W_DomNode *e)
{
	const char *name = W_DomAttributeValue(e, "name");
	const W_DomNode *form, *root;

	if (checkedness(ctx, e))
		return 0;
	if (name == NULL || name[0] == 0)
		return 1;
	form = formOwner(e);
	root = rootOf(e);
	for (const W_DomNode *n = root; n; n = following(n, root)) {
		const char *other;

		if (n != e && n->type == W_DomElement && isInput(n, InputRadio) &&
		    (other = W_DomAttributeValue(n, "name")) && strcmp(other, name) == 0 && formOwner(n) == form &&
		    checkedness(ctx, n))
			return 0;
	}
	return 1;
}

static int isRequired(const W_DomNode *e)
{
	if (isHTMLElement(e, "input"))
		return (inputTypes[inputType(e)].flags & RequiredApplies) && hasAttribute(e, "required");
	return (isHTMLElement(e, "select") || isHTMLElement(e, "textarea")) && hasAttribute(e, "required");
}

/* editable by contenteditable, its own or inherited */
static int isEditable(const W_DomNode *e)
{
	for (; e; e = parentElement(e)) {
		const char *value;

		if (e->ns != W_DomNamespaceHTML || !(value = W_DomAttributeValue(e, "contenteditable")))
			continue;
		if (value[0] == 0 || equalCase(value, "true") || equalCase(value, "plaintext-only"))
			return 1;
		if (equalCase(value, "false"))
			return 0;
	}
	return 0;
}

static int isReadWrite(const W_DomNode *e)
{
	if (isHTMLElement(e, "input"))
		return (inputTypes[inputType(e)].flags & ReadonlyApplies) && !hasAttribute(e, "readonly") &&
		       !isDisabled(e);
	if (isHTMLElement(e, "textarea"))
		return !hasAttribute(e, "readonly") && !isDisabled(e);
	return isEditable(e);
}

static int hasText(const W_DomNode *e)
{
	for (const W_DomNode *k = e->first; k; k = k->next)
		if (k->type == W_DomText && k->length)
			return 1;
	return 0;
}

static int placeholderShown(const W_DomNode *e)
{
	const char *value;

	if (!hasAttribute(e, "placeholder"))
		return 0;
	if (isHTMLElement(e, "input"))
		return (inputTypes[inputType(e)].flags & PlaceholderApplies) &&
		       (!(value = W_DomAttributeValue(e, "value")) || value[0] == 0);
	return isHTMLElement(e, "textarea") && !hasText(e);
}

/* ------------------------------------------------------------------ */
/* Language and direction                                             */
/* ------------------------------------------------------------------ */

/* a language tag: the text and its length */
typedef struct {
	const char *text;
	size_t length;
} Language;

/* the element's language (HTML Standard 3.2.6.2): 0 when it is unknown */
static int languageOf(const W_DomNode *e, const W_CSSMatchContext *ctx, Language *language)
{
	for (; e; e = parentElement(e)) {
		const char *lang = NULL;

		for (int i = 0; i < e->attributeCount && !lang; i++)
			if (e->attributes[i].ns == W_DomAttributeXML && strcmp(e->attributes[i].name, "lang") == 0)
				lang = e->attributes[i].value;
		if (!lang && (e->ns == W_DomNamespaceHTML || e->ns == W_DomNamespaceSVG))
			lang = W_DomAttributeValue(e, "lang");
		if (lang) {
			language->text = lang;
			language->length = strlen(lang);
			return 1;
		}
	}
	if (ctx->language == NULL)
		return 0;
	/* the document's: up to the first whitespace, as the pragma's content is read */
	language->text = ctx->language;
	for (language->length = 0; ctx->language[language->length] &&
	     !isASCIIWhitespace((unsigned char)ctx->language[language->length]); language->length++)
		;
	return 1;
}

/* the subtags of a language tag or range, split at "-": a new array (SX_Free) of *count */
static Language *subtags(const char *text, size_t length, int *count)
{
	Language *list = SX_Alloc(sizeof(Language) * (length + 1));
	size_t start = 0;

	*count = 0;
	for (size_t i = 0; i <= length; i++) {
		if (i < length && text[i] != '-')
			continue;
		list[*count].text = text + start;
		list[*count].length = i - start;
		(*count)++;
		start = i + 1;
	}
	return list;
}

static int sameSubtag(const Language *a, const Language *b)
{
	return a->length == b->length && equalN(a->text, b->text, a->length, 1);
}

static int isWildcard(const Language *subtag)
{
	return subtag->length == 1 && subtag->text[0] == '*';
}

/* extended filtering (RFC 4647, 3.3.2), as Selectors 4's :lang() matches a range */
static int languageMatches(const Language *tag, const char *rangeText)
{
	Language *range, *tags;
	int rangeCount, tagCount, r = 1, t = 1, matches;

	if (rangeText[0] == 0 || tag->length == 0)
		return rangeText[0] == 0 && tag->length == 0;
	range = subtags(rangeText, strlen(rangeText), &rangeCount);
	tags = subtags(tag->text, tag->length, &tagCount);
	matches = isWildcard(&range[0]) || sameSubtag(&range[0], &tags[0]);
	while (matches && r < rangeCount) {
		if (isWildcard(&range[r])) {
			r++;
		} else if (t >= tagCount) {
			matches = 0;
		} else if (sameSubtag(&range[r], &tags[t])) {
			r++;
			t++;
		} else if (tags[t].length == 1) {
			matches = 0;	/* a singleton ends what may be skipped */
		} else {
			t++;
		}
	}
	SX_Free(range);
	SX_Free(tags);
	return matches;
}

typedef enum {
	NoDirection,
	LeftToRight,
	RightToLeft
} Direction;

/* the first strong character of UTF-8 text */
static Direction strongDirection(const char *text, size_t length)
{
	size_t i = 0;

	while (i < length) {
		W_BidiClass cls = W_BidiClassOf(nextCodePoint(text, length, &i));

		if (cls == W_BIDI_L)
			return LeftToRight;
		if (cls == W_BIDI_R || cls == W_BIDI_AL)
			return RightToLeft;
	}
	return NoDirection;
}

static Direction dirAttribute(const W_DomNode *e, int *automatic)
{
	const char *dir = e->ns == W_DomNamespaceHTML ? W_DomAttributeValue(e, "dir") : NULL;

	*automatic = 0;
	if (dir == NULL)
		return NoDirection;
	if (equalCase(dir, "ltr"))
		return LeftToRight;
	if (equalCase(dir, "rtl"))
		return RightToLeft;
	*automatic = equalCase(dir, "auto");
	return NoDirection;
}

/* the auto directionality (3.2.6.4): the first strong character of the value or the text, skipping what has a
 * direction of its own */
static Direction autoDirection(const W_DomNode *e)
{
	const char *value;

	if (isHTMLElement(e, "input") && (inputTypes[inputType(e)].flags & AutoDirectionality)) {
		value = W_DomAttributeValue(e, "value");
		return value ? strongDirection(value, strlen(value)) : NoDirection;
	}
	for (const W_DomNode *n = e->first; n;) {
		int automatic;

		if (n->type == W_DomText) {
			Direction d = strongDirection(n->data, n->length);

			if (d != NoDirection)
				return d;
		} else if (n->type == W_DomElement &&
			   (isHTMLElement(n, "bdi") || isHTMLElement(n, "script") || isHTMLElement(n, "style") ||
			    isHTMLElement(n, "textarea") || dirAttribute(n, &automatic) != NoDirection || automatic)) {
			n = followingSkipping(n, e);
			continue;
		}
		n = following(n, e);
	}
	return NoDirection;
}

/* the directionality of an element (3.2.6.4) */
static Direction directionOf(const W_DomNode *e)
{
	for (; e; e = parentElement(e)) {
		int automatic;
		Direction d = dirAttribute(e, &automatic);

		if (d != NoDirection)
			return d;
		if (!automatic && isInput(e, InputTel))
			return LeftToRight;
		if (automatic || isHTMLElement(e, "bdi")) {
			d = autoDirection(e);
			return d == NoDirection ? LeftToRight : d;
		}
	}
	return LeftToRight;
}

/* ------------------------------------------------------------------ */
/* Matching                                                           */
/* ------------------------------------------------------------------ */

static int matchComplex(const W_CSSSelector *s, const W_DomNode *e, const W_CSSMatchContext *ctx);

static int listMatches(const W_CSSSelectorList *l, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	for (int i = 0; l && i < l->count; i++)
		if (l->selectors[i].pseudoElementCount == 0 && matchComplex(&l->selectors[i], e, ctx))
			return 1;
	return 0;
}

/* in a class attribute's (or another's) whitespace-separated list */
static int inList(const char *list, const char *word, int insensitive)
{
	size_t n = strlen(word);

	if (n == 0)
		return 0;
	while (*list) {
		size_t k = 0;

		while (isASCIIWhitespace((unsigned char)*list))
			list++;
		while (list[k] && !isASCIIWhitespace((unsigned char)list[k]))
			k++;
		if (k == n && equalN(list, word, n, insensitive))
			return 1;
		list += k;
	}
	return 0;
}

static int attributeValueMatches(const W_CSSSimpleSelector *s, const char *value, int insensitive)
{
	size_t n, length = strlen(value);

	if (s->op == W_CSSAttributeExists)
		return 1;
	n = strlen(s->value);
	switch (s->op) {
	case W_CSSAttributeExists:
		return 1;
	case W_CSSAttributeEquals:
		return equalBy(value, s->value, insensitive);
	case W_CSSAttributeIncludes:
		for (const char *c = s->value; *c; c++)
			if (isASCIIWhitespace((unsigned char)*c))
				return 0;
		return inList(value, s->value, insensitive);
	case W_CSSAttributeDashMatch:
		return equalBy(value, s->value, insensitive) ||
		       (length > n && value[n] == '-' && equalN(value, s->value, n, insensitive));
	case W_CSSAttributePrefix:
		return n && length >= n && equalN(value, s->value, n, insensitive);
	case W_CSSAttributeSuffix:
		return n && length >= n && equalN(value + length - n, s->value, n, insensitive);
	case W_CSSAttributeSubstring:
		for (size_t i = 0; n && i + n <= length; i++)
			if (equalN(value + i, s->value, n, insensitive))
				return 1;
		return 0;
	}
	return 0;
}

static int matchAttribute(const W_CSSSimpleSelector *s, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	int html = ctx->html && e->ns == W_DomNamespaceHTML;
	const char *name = html ? s->lowerName : s->name;

	for (int i = 0; i < e->attributeCount; i++) {
		const W_DomAttribute *a = &e->attributes[i];
		int insensitive;

		if (strcmp(a->name, name) != 0)
			continue;
		if (s->namespaceMatch == W_CSSNoNamespace && a->ns != W_DomAttributeNoNamespace)
			continue;
		if (s->namespaceMatch == W_CSSInNamespace) {
			const char *uri = W_DomAttributeNamespaceURI(a);

			if (uri == NULL || strcmp(uri, s->namespaceURI) != 0)
				continue;
		}
		if (s->attributeCase == W_CSSCaseByDocument)
			insensitive = html && a->ns == W_DomAttributeNoNamespace && caseInsensitiveAttribute(name);
		else
			insensitive = s->attributeCase == W_CSSCaseInsensitive;
		if (attributeValueMatches(s, a->value, insensitive))
			return 1;
	}
	return 0;
}

static int matchNamespace(const W_CSSSimpleSelector *s, const W_DomNode *e)
{
	const char *uri;

	switch (s->namespaceMatch) {
	case W_CSSAnyNamespace:
		return 1;
	case W_CSSNoNamespace:
		return e->ns == W_DomNamespaceNone;
	case W_CSSInNamespace:
		uri = W_DomNamespaceURI(e);
		return uri && strcmp(uri, s->namespaceURI) == 0;
	}
	return 0;
}

/* An+B matches the 1-based index: index = An + B for some n >= 0 */
static int nthMatches(long a, long b, long index)
{
	long diff;

	a = a > NTH_BOUND ? NTH_BOUND : a < -NTH_BOUND ? -NTH_BOUND : a;
	b = b > NTH_BOUND ? NTH_BOUND : b < -NTH_BOUND ? -NTH_BOUND : b;
	diff = index - b;
	if (a == 0)
		return diff == 0;
	return diff % a == 0 && diff / a >= 0;
}

/* an element's index among its siblings, from the start or the end, of its type or matching of */
static long nthIndex(const W_DomNode *e, int fromEnd, int ofType, const W_CSSSelectorList *of,
		     const W_CSSMatchContext *ctx)
{
	long index = 1;

	for (const W_DomNode *s = fromEnd ? nextElement(e) : previousElement(e); s;
	     s = fromEnd ? nextElement(s) : previousElement(s)) {
		if (ofType && !(strcmp(s->name, e->name) == 0 && sameNamespace(s, e)))
			continue;
		if (of && !listMatches(of, s, ctx))
			continue;
		index++;
	}
	return index;
}

/* a valid custom element name (HTML Standard 4.13.2), which no element of this tree is defined for */
static int isCustomElementName(const char *name)
{
	static const char reserved[][20] = {
		"annotation-xml", "color-profile", "font-face", "font-face-src", "font-face-uri", "font-face-format",
		"font-face-name", "missing-glyph",
	};

	if (!(name[0] >= 'a' && name[0] <= 'z') || strchr(name, '-') == NULL)
		return 0;
	for (const char *c = name; *c; c++)
		if (isASCIIUpper((unsigned char)*c))
			return 0;
	for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
		if (strcmp(name, reserved[i]) == 0)
			return 0;
	return 1;
}

/* h1 to h6: the number; 0 for others */
static int headingLevel(const W_DomNode *e)
{
	if (e->ns == W_DomNamespaceHTML && (e->name[0] == 'h') && e->name[1] >= '1' && e->name[1] <= '6' &&
	    e->name[2] == 0)
		return e->name[1] - '0';
	return 0;
}

/* :has(): one of the relative selectors matches an element after the anchor (under it, or after it among its
 * siblings and under those) */
static int hasMatches(const W_CSSSelectorList *l, const W_DomNode *anchor, const W_CSSMatchContext *ctx)
{
	W_CSSMatchContext inner = *ctx;

	inner.anchor = anchor;
	for (int i = 0; i < l->count; i++) {
		const W_CSSSelector *s = &l->selectors[i];
		W_CSSCombinator leading = s->compounds[s->count - 2].combinator;
		int deep = 0;

		for (int k = 0; k < s->count - 2; k++)
			if (s->compounds[k].combinator == W_CSSDescendant || s->compounds[k].combinator == W_CSSChild)
				deep = 1;
		if (leading == W_CSSDescendant || leading == W_CSSChild) {
			for (const W_DomNode *n = anchor->first; n; n = following(n, anchor))
				if (n->type == W_DomElement && matchComplex(s, n, &inner))
					return 1;
			continue;
		}
		for (const W_DomNode *sibling = nextElement(anchor); sibling; sibling = nextElement(sibling)) {
			if (matchComplex(s, sibling, &inner))
				return 1;
			for (const W_DomNode *n = deep ? sibling->first : NULL; n; n = following(n, sibling))
				if (n->type == W_DomElement && matchComplex(s, n, &inner))
					return 1;
			if (leading == W_CSSNextSibling && !deep)
				break;
		}
	}
	return 0;
}

static int matchPseudoClass(const W_CSSSimpleSelector *s, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	Language language;
	int state;

	switch (s->pseudo) {
	case W_CSSPseudoIs:
	case W_CSSPseudoWhere:
		return listMatches(s->argument, e, ctx);
	case W_CSSPseudoNot:
		return !listMatches(s->argument, e, ctx);
	case W_CSSPseudoHas:
		return hasMatches(s->argument, e, ctx);
	case W_CSSPseudoRoot:
		return e->parent && e->parent->type == W_DomDocument;
	case W_CSSPseudoScope:
		return ctx->scope ? e == ctx->scope : e->parent && e->parent->type == W_DomDocument;
	case W_CSSPseudoEmpty:
		for (const W_DomNode *k = e->first; k; k = k->next)
			if (k->type == W_DomElement || (k->type == W_DomText && k->length))
				return 0;
		return 1;
	case W_CSSPseudoFirstChild:
		return previousElement(e) == NULL;
	case W_CSSPseudoLastChild:
		return nextElement(e) == NULL;
	case W_CSSPseudoOnlyChild:
		return previousElement(e) == NULL && nextElement(e) == NULL;
	case W_CSSPseudoFirstOfType:
		return nthIndex(e, 0, 1, NULL, ctx) == 1;
	case W_CSSPseudoLastOfType:
		return nthIndex(e, 1, 1, NULL, ctx) == 1;
	case W_CSSPseudoOnlyOfType:
		return nthIndex(e, 0, 1, NULL, ctx) == 1 && nthIndex(e, 1, 1, NULL, ctx) == 1;
	case W_CSSPseudoNthChild:
	case W_CSSPseudoNthLastChild:
		if (s->argument && !listMatches(s->argument, e, ctx))
			return 0;
		return nthMatches(s->a, s->b, nthIndex(e, s->pseudo == W_CSSPseudoNthLastChild, 0, s->argument, ctx));
	case W_CSSPseudoNthOfType:
	case W_CSSPseudoNthLastOfType:
		return nthMatches(s->a, s->b, nthIndex(e, s->pseudo == W_CSSPseudoNthLastOfType, 1, NULL, ctx));
	case W_CSSPseudoLang:
		if (!languageOf(e, ctx, &language))
			return 0;
		for (int i = 0; i < s->stringCount; i++)
			if (languageMatches(&language, s->strings[i]))
				return 1;
		return 0;
	case W_CSSPseudoDir:
		if (equalCase(s->strings[0], "ltr"))
			return directionOf(e) == LeftToRight;
		if (equalCase(s->strings[0], "rtl"))
			return directionOf(e) == RightToLeft;
		return 0;
	case W_CSSPseudoAnyLink:
	case W_CSSPseudoLink:
	case W_CSSPseudoVisited:
		if (!((isHTMLElement(e, "a") || isHTMLElement(e, "area")) && hasAttribute(e, "href")))
			return 0;
		if (s->pseudo == W_CSSPseudoAnyLink)
			return 1;
		return (askState(ctx, e, W_CSSPseudoVisited) == 1) == (s->pseudo == W_CSSPseudoVisited);
	case W_CSSPseudoTarget:
		return e == ctx->target;
	case W_CSSPseudoHover:
		return ctx->hover && isAncestorOrSelf(e, ctx->hover);
	case W_CSSPseudoActive:
		return ctx->active && isAncestorOrSelf(e, ctx->active);
	case W_CSSPseudoFocus:
		return e == ctx->focus;
	case W_CSSPseudoFocusVisible:
		return e == ctx->focus && ctx->focusVisible;
	case W_CSSPseudoFocusWithin:
		return ctx->focus && isAncestorOrSelf(e, ctx->focus);
	default:
		break;
	}
	/* the rest: what the page says, else what the document does */
	if ((state = askState(ctx, e, s->pseudo)) >= 0 && s->pseudo != W_CSSPseudoChecked)
		return state;
	switch (s->pseudo) {
	case W_CSSPseudoEnabled:
		return canBeDisabled(e) && !isDisabled(e);
	case W_CSSPseudoDisabled:
		return canBeDisabled(e) && isDisabled(e);
	case W_CSSPseudoReadWrite:
		return isReadWrite(e);
	case W_CSSPseudoReadOnly:
		return !isReadWrite(e);
	case W_CSSPseudoPlaceholderShown:
		return placeholderShown(e);
	case W_CSSPseudoDefault:
		if (isInput(e, InputCheckbox) || isInput(e, InputRadio))
			return hasAttribute(e, "checked");
		if (isHTMLElement(e, "option"))
			return hasAttribute(e, "selected");
		return isDefaultButton(e);
	case W_CSSPseudoChecked:
		return (isInput(e, InputCheckbox) || isInput(e, InputRadio) || isHTMLElement(e, "option")) &&
		       checkedness(ctx, e);
	case W_CSSPseudoIndeterminate:
		if (isInput(e, InputRadio))
			return radioIndeterminate(ctx, e);
		return isHTMLElement(e, "progress") && !hasAttribute(e, "value");
	case W_CSSPseudoRequired:
		return isRequired(e);
	case W_CSSPseudoOptional:
		return (isHTMLElement(e, "input") || isHTMLElement(e, "select") || isHTMLElement(e, "textarea")) &&
		       !isRequired(e);
	case W_CSSPseudoDefined:
		if (e->ns != W_DomNamespaceHTML)
			return 1;
		return !isCustomElementName(e->name) && !hasAttribute(e, "is");
	case W_CSSPseudoHeading:
		if (headingLevel(e) == 0)
			return 0;
		for (int i = 0; i < s->levelCount; i++)
			if (s->levels[i] == headingLevel(e))
				return 1;
		return s->levelCount == 0;
	case W_CSSPseudoOpen:
		return (isHTMLElement(e, "details") || isHTMLElement(e, "dialog")) && hasAttribute(e, "open");
	default:
		/* validity, autofill, popovers, fullscreen, media, custom states, shadow hosts: only the page knows */
		return 0;
	}
}

static int matchSimple(const W_CSSSimpleSelector *s, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	const char *value;
	int quirks = ctx->mode == W_DomQuirks;

	switch (s->type) {
	case W_CSSTypeSelector:
		if (strcmp(e->name, ctx->html && e->ns == W_DomNamespaceHTML ? s->lowerName : s->name) != 0)
			return 0;
		return matchNamespace(s, e);
	case W_CSSUniversalSelector:
		return matchNamespace(s, e);
	case W_CSSIDSelector:
		return (value = W_DomAttributeValue(e, "id")) && equalBy(value, s->name, quirks);
	case W_CSSClassSelector:
		return (value = W_DomAttributeValue(e, "class")) && inList(value, s->name, quirks);
	case W_CSSAttributeSelector:
		return matchAttribute(s, e, ctx);
	case W_CSSPseudoClassSelector:
		return matchPseudoClass(s, e, ctx);
	case W_CSSNestingSelector:
		if (s->nestingParent)
			return listMatches(s->nestingParent, e, ctx);
		return ctx->scope ? e == ctx->scope : e->parent && e->parent->type == W_DomDocument;
	case W_CSSAnchorSelector:
		return e == ctx->anchor;
	}
	return 0;
}

static int matchCompound(const W_CSSCompound *c, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	for (int i = 0; i < c->count; i++)
		if (!matchSimple(&c->simple[i], e, ctx))
			return 0;
	return 1;
}

/* how a compound failed, for the combinators on its right */
typedef enum {
	Matched,
	RestartFromLaterSibling,	/* another earlier sibling may do, another ancestor too */
	RestartFromDescendant,		/* no earlier sibling will: try another ancestor */
	NotMatchedAnywhere		/* no other element will */
} MatchResult;

static const W_DomNode *nextCandidate(const W_DomNode *e, W_CSSCombinator combinator)
{
	return combinator == W_CSSDescendant || combinator == W_CSSChild ? parentElement(e) : previousElement(e);
}

static int isSiblingCombinator(W_CSSCombinator combinator)
{
	return combinator == W_CSSNextSibling || combinator == W_CSSSubsequentSibling;
}

static int matchComplex(const W_CSSSelector *s, const W_DomNode *e, const W_CSSMatchContext *ctx)
{
	const W_DomNode *local[LOCAL_CANDIDATES], **at = local;
	MatchResult result;
	int i = 0;

	if (s->count > LOCAL_CANDIDATES)
		at = SX_Alloc(sizeof(W_DomNode *) * (size_t)s->count);
	at[0] = e;
	for (;;) {
		/* compound i on its candidate */
		if (matchCompound(&s->compounds[i], at[i], ctx)) {
			const W_DomNode *next;

			if (i == s->count - 1) {
				result = Matched;
				break;
			}
			next = nextCandidate(at[i], s->compounds[i].combinator);
			if (next) {
				at[++i] = next;
				continue;
			}
			result = isSiblingCombinator(s->compounds[i].combinator) ? RestartFromDescendant
										   : NotMatchedAnywhere;
			i++;
		} else {
			result = RestartFromLaterSibling;
		}
		/* compound i failed: the combinator on its right says whether another candidate for it may do */
		for (;;) {
			W_CSSCombinator combinator;
			const W_DomNode *next;

			if (i == 0)
				goto done;
			combinator = s->compounds[i - 1].combinator;
			if (result == NotMatchedAnywhere || combinator == W_CSSNextSibling) {
				i--;
				continue;
			}
			if (combinator == W_CSSChild) {
				result = RestartFromDescendant;
				i--;
				continue;
			}
			if (result == RestartFromDescendant && combinator == W_CSSSubsequentSibling) {
				i--;
				continue;
			}
			next = nextCandidate(at[i], combinator);
			if (next) {
				at[i] = next;
				break;
			}
			result = combinator == W_CSSSubsequentSibling ? RestartFromDescendant : NotMatchedAnywhere;
			i--;
		}
	}
done:
	if (at != local)
		SX_Free(at);
	return result == Matched;
}

int W_CSSSelectorMatches(const W_CSSSelector *selector, const W_DomNode *element, const W_CSSMatchContext *context)
{
	for (int i = 0; i < selector->pseudoElementCount; i++) {
		const W_CSSPseudoElementSelector *e = &selector->pseudoElements[i];

		/* no shadow trees: no part and no slot to match */
		if (e->kind == W_CSSPseudoPart || e->kind == W_CSSPseudoSlotted)
			return 0;
	}
	if (!matchComplex(selector, element, context))
		return 0;
	/* the pseudo-classes after a pseudo-element: asked of its originating element */
	for (int i = 0; i < selector->pseudoElementCount; i++)
		if (!matchCompound(&selector->pseudoElements[i].after, element, context))
			return 0;
	return 1;
}

int W_CSSSelectorListMatches(const W_CSSSelectorList *list, const W_DomNode *element,
			     const W_CSSMatchContext *context)
{
	return element->type == W_DomElement && listMatches(list, element, context);
}

/* the pragma-set default language (HTML Standard 4.2.5.3): the last <meta http-equiv="content-language"> with
 * one language */
static const char *pragmaLanguage(const W_DomNode *document)
{
	const char *language = NULL;

	for (const W_DomNode *n = document; n; n = following(n, document)) {
		const char *equiv, *content;

		if (!isHTMLElement(n, "meta") || !(equiv = W_DomAttributeValue(n, "http-equiv")) ||
		    !equalCase(equiv, "content-language") || !(content = W_DomAttributeValue(n, "content")) ||
		    strchr(content, ','))
			continue;
		while (isASCIIWhitespace((unsigned char)*content))
			content++;
		if (*content)
			language = content;
	}
	return language;
}

void W_InitCSSMatchContext(W_CSSMatchContext *context, const W_DomNode *node)
{
	const W_DomNode *root = node ? rootOf(node) : NULL;

	memset(context, 0, sizeof(*context));
	context->html = 1;
	context->mode = W_DomNoQuirks;
	if (root && root->type == W_DomDocument) {
		context->html = !root->xml;
		context->mode = root->mode;
		context->language = pragmaLanguage(root);
	}
}

W_DomNode *W_CSSQuerySelector(const W_DomNode *root, const W_CSSSelectorList *list,
			      const W_CSSMatchContext *context)
{
	for (const W_DomNode *n = root->first; n; n = following(n, root))
		if (n->type == W_DomElement && listMatches(list, n, context))
			return (W_DomNode *)n;
	return NULL;
}

void W_CSSQuerySelectorAll(const W_DomNode *root, const W_CSSSelectorList *list, const W_CSSMatchContext *context,
			   W_DomNode ***elements, int *count)
{
	int capacity = 0;

	*elements = NULL;
	*count = 0;
	for (const W_DomNode *n = root->first; n; n = following(n, root)) {
		if (n->type != W_DomElement || !listMatches(list, n, context))
			continue;
		if (*count == capacity) {
			capacity = capacity ? capacity * 2 : LIST_FIRST_CAPACITY;
			*elements = SX_Realloc(*elements, sizeof(W_DomNode *) * (size_t)capacity);
		}
		(*elements)[(*count)++] = (W_DomNode *)n;
	}
}
