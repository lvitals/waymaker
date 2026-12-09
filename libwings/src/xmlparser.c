/*
 * xmlparser.c -- XML 1.0 and Namespaces in XML 1.0, read into the document tree
 *
 * Each entity (the document, the external subset, an external entity) is
 * decoded whole to UTF-8 first, its line ends normalized and every
 * character checked (2.2, 2.11), so the parser reads valid UTF-8 only.
 * Entities are a stack of inputs: a general entity referred to in content
 * is pushed and its text parsed as content, which must close there what
 * it opens (4.3.2); a parameter entity is pushed between declarations, or
 * inside one (in external entities only) as if a space stood around it
 * (4.4.8). Markup is read from the input on top only, so no token crosses
 * the end of an entity. Elements are a stack too: trees of any depth are
 * read without recursion.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xmlparserP.h"
#include "htmlP.h"

#include "webbaseP.h"

#include <stdlib.h>
#include <string.h>

#define BUFFER_FIRST_CAPACITY 64
#define STACK_FIRST_CAPACITY 16
#define MAX_CHARACTER 0x10FFFF
#define MAX_UTF8_LENGTH 4
#define DECIMAL_BASE 10
#define HEX_BASE 16
#define REPLACEMENT_CHARACTER 0xFFFD
/* the minor version read: past it, every later one is the same */
#define MAX_MINOR_VERSION 1000
/* entities inside entities, groups inside content models: deeper is refused, against hostile files */
#define MAX_NESTING 256
/* entities may give at most this many times the bytes of the document, and at least EXPANSION_FLOOR (the attack
 * of nested entities, the "billion laughs") */
#define EXPANSION_FACTOR 100
#define EXPANSION_FLOOR ((size_t)8 << 20)

/* the public identifiers of the HTML Standard (14.2) whose DTD is the HTML named character references */
static const char *const htmlEntityPublicIds[] = {
	"-//W3C//DTD XHTML 1.0 Transitional//EN",
	"-//W3C//DTD XHTML 1.1//EN",
	"-//W3C//DTD XHTML 1.0 Strict//EN",
	"-//W3C//DTD XHTML 1.0 Frameset//EN",
	"-//W3C//DTD XHTML Basic 1.0//EN",
	"-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN",
	"-//W3C//DTD XHTML 1.1 plus MathML 2.0 plus SVG 1.1//EN",
	"-//W3C//DTD MathML 2.0//EN",
	"-//WAPFORUM//DTD XHTML Mobile 1.0//EN",
};

/* the entities every document knows (4.6) */
static const struct {
	const char *name;
	char character;
} predefinedEntities[] = {
	{ "lt", '<' }, { "gt", '>' }, { "amp", '&' }, { "apos", '\'' }, { "quot", '"' },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* ------------------------------------------------------------------ */
/* Buffers and UTF-8                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	char *s;
	size_t n, capacity;
} Buffer;

static void reserve(Buffer *b, size_t more)
{
	if (b->n + more + 1 > b->capacity) {
		size_t c = b->capacity ? b->capacity : BUFFER_FIRST_CAPACITY;

		while (b->n + more + 1 > c)
			c *= 2;
		b->s = SX_Realloc(b->s, c);
		b->capacity = c;
	}
}

static void append(Buffer *b, const char *s, size_t n)
{
	reserve(b, n);
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}

static void appendByte(Buffer *b, char c)
{
	append(b, &c, 1);
}

static size_t encodeUTF8(unsigned c, char *d)
{
	if (c < 0x80) {
		d[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		d[0] = (char)(0xC0 | (c >> 6));
		d[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if (c < 0x10000) {
		d[0] = (char)(0xE0 | (c >> 12));
		d[1] = (char)(0x80 | ((c >> 6) & 0x3F));
		d[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	d[0] = (char)(0xF0 | (c >> 18));
	d[1] = (char)(0x80 | ((c >> 12) & 0x3F));
	d[2] = (char)(0x80 | ((c >> 6) & 0x3F));
	d[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

static void appendCharacter(Buffer *b, unsigned c)
{
	char d[MAX_UTF8_LENGTH];

	append(b, d, encodeUTF8(c, d));
}

static void clearBuffer(Buffer *b)
{
	b->n = 0;
	if (b->s)
		b->s[0] = 0;
}

/* the character at s (valid UTF-8, n > 0) and its length */
static unsigned decodeUTF8(const char *s, size_t n, size_t *length)
{
	const unsigned char *u = (const unsigned char *)s;

	if (u[0] < 0x80 || n < 2) {
		*length = 1;
		return u[0];
	}
	if (u[0] < 0xE0) {
		*length = 2;
		return ((unsigned)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
	}
	if (u[0] < 0xF0 || n < 4) {
		*length = 3;
		return ((unsigned)(u[0] & 0x0F) << 12) | ((unsigned)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
	}
	*length = 4;
	return ((unsigned)(u[0] & 0x07) << 18) | ((unsigned)(u[1] & 0x3F) << 12) | ((unsigned)(u[2] & 0x3F) << 6)
	       | (u[3] & 0x3F);
}

/* the length of the valid UTF-8 at the start of bytes (all of them when they are) */
static size_t validUTF8(const unsigned char *b, size_t n)
{
	size_t i = 0;

	while (i < n) {
		unsigned c = b[i], need, min, cp;

		if (c < 0x80) {
			i++;
			continue;
		}
		if (c >= 0xC2 && c < 0xE0) {
			need = 1;
			min = 0x80;
			cp = c & 0x1F;
		} else if (c >= 0xE0 && c < 0xF0) {
			need = 2;
			min = 0x800;
			cp = c & 0x0F;
		} else if (c >= 0xF0 && c < 0xF5) {
			need = 3;
			min = 0x10000;
			cp = c & 0x07;
		} else {
			return i;
		}
		if (i + need >= n + (need ? 0 : 1) && i + need > n - 1 + 1)
			return i;
		if (i + need >= n)
			return i;
		for (unsigned k = 1; k <= need; k++) {
			if ((b[i + k] & 0xC0) != 0x80)
				return i;
			cp = (cp << 6) | (b[i + k] & 0x3F);
		}
		if (cp < min || cp > MAX_CHARACTER || (cp >= 0xD800 && cp <= 0xDFFF))
			return i;
		i += need + 1;
	}
	return n;
}

/* ------------------------------------------------------------------ */
/* Characters and names (2.2, 2.3)                                    */
/* ------------------------------------------------------------------ */

static int isChar(unsigned c)
{
	return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD)
	       || (c >= 0x10000 && c <= MAX_CHARACTER);
}

static int isSpace(int c)
{
	return c == 0x20 || c == 0x9 || c == 0xA || c == 0xD;
}

static int isNameStart(unsigned c)
{
	return c == ':' || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0xD6)
	       || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D)
	       || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) || (c >= 0x2070 && c <= 0x218F)
	       || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF)
	       || (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}

static int isNameChar(unsigned c)
{
	return isNameStart(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7
	       || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}

/* the length of the Name (or with nmtoken, the Nmtoken) at s; 0: none */
static size_t nameLength(const char *s, size_t n, int nmtoken)
{
	size_t i = 0, l;

	while (i < n) {
		unsigned c = decodeUTF8(s + i, n - i, &l);

		if (!(i == 0 && !nmtoken ? isNameStart(c) : isNameChar(c)))
			break;
		i += l;
	}
	return i;
}

/* a Name is a QName (Namespaces, 4): no colon, or one with a name on each side */
static int isQName(const char *s, size_t n)
{
	const char *colon = memchr(s, ':', n);
	size_t l;

	if (colon == NULL)
		return 1;
	if (colon == s || colon == s + n - 1 || memchr(colon + 1, ':', (size_t)(s + n - colon - 1)))
		return 0;
	return isNameStart(decodeUTF8(colon + 1, (size_t)(s + n - colon - 1), &l));
}

static int sameName(const char *a, size_t n, const char *b)
{
	return strlen(b) == n && memcmp(a, b, n) == 0;
}

/* &#...; with s after "&#": the bytes up to and with the ';' (0: not one) and the character */
static size_t charReference(const char *s, size_t n, unsigned *c)
{
	size_t i = 0;
	unsigned base = DECIMAL_BASE, v = 0;
	int digits = 0;

	if (n && s[0] == 'x') {
		base = HEX_BASE;
		i++;
	}
	for (; i < n && s[i] != ';'; i++) {
		int d;

		if (s[i] >= '0' && s[i] <= '9')
			d = s[i] - '0';
		else if (base == HEX_BASE && s[i] >= 'a' && s[i] <= 'f')
			d = s[i] - 'a' + DECIMAL_BASE;
		else if (base == HEX_BASE && s[i] >= 'A' && s[i] <= 'F')
			d = s[i] - 'A' + DECIMAL_BASE;
		else
			return 0;
		v = v * base + (unsigned)d;
		if (v > MAX_CHARACTER)
			v = MAX_CHARACTER + 1;
		digits++;
	}
	if (i == n || digits == 0 || !isChar(v))
		return 0;
	*c = v;
	return i + 1;
}

/* ------------------------------------------------------------------ */
/* The parser's state                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;
	int parameter;
	int external;			/* declared with a system id */
	char *publicId, *systemId;	/* an external one's */
	char *base;			/* the URI of the entity it was declared in */
	char *notation;			/* an unparsed entity's */
	char *text;			/* the replacement text; an external entity's when read (whole: start skips its text
					 * declaration) */
	size_t length, start;
	char *uri;			/* an external entity read: where */
	int read;			/* an external entity: 1 read, -1 could not be */
	int outside;			/* declared in the external subset or in a parameter entity */
	int open;			/* being expanded (4.1, No Recursion) */
} Entity;

typedef struct Input {
	const char *text;
	size_t length, pos;
	Entity *entity;			/* NULL: the document */
	const char *uri;		/* an external text's: where errors are */
	int external;			/* a text of its own: the document, the external subset, an external entity */
	int inDeclaration;		/* a parameter entity referred to inside a declaration: its end is a space */
	int depth;			/* the elements open when it was pushed */
	struct Input *below;
} Input;

typedef enum {
	TypeCDATA, TypeID, TypeIDREF, TypeIDREFS, TypeENTITY, TypeENTITIES, TypeNMTOKEN, TypeNMTOKENS, TypeNOTATION,
	TypeEnumeration
} AttributeType;

static const char *const typeNames[] = {
	"CDATA", "ID", "IDREF", "IDREFS", "ENTITY", "ENTITIES", "NMTOKEN", "NMTOKENS", "NOTATION",
};

typedef struct {
	char *name;
	AttributeType type;
	char *value;			/* the default, normalized; NULL: #REQUIRED or #IMPLIED */
} AttributeDefinition;

typedef struct {
	char *element;
	AttributeDefinition *definitions;
	int count, capacity;
} AttributeList;

typedef struct {
	char *name, *value;
	int specified;
	const char *prefix, *local, *uri;	/* with namespaces: name split, uri NULL for none */
} TagAttribute;

typedef struct {
	W_DomNode *node, *container;	/* container: where its children go (a template's contents) */
	char *qname;
	int bindings;			/* the namespace bindings its start tag made */
} Frame;

typedef struct {
	char *prefix;			/* NULL: the default namespace */
	char *uri;			/* NULL: none */
} Binding;

typedef struct {
	const W_XMLParseOptions *options;
	const char *error;
	int line, column;
	char *errorURI;

	Input *input, *document;
	int inputDepth;
	W_DomNode *doc;
	int namespaces;

	Frame *frames;
	int depth, frameCapacity;
	Binding *bindings;
	int bindingCount, bindingCapacity;
	Buffer text;			/* character data not yet in the tree */

	TagAttribute *attributes;
	int attributeCount, attributeCapacity;

	/* the DTD */
	SX_StringTable *generalEntities, *parameterEntities, *attributeLists, *notations;
	Entity **entities;
	int entityCount, entityCapacity;
	AttributeList **lists;
	int listCount, listCapacity;
	char **notationNames;
	int notationCount, notationCapacity;
	Entity externalSubset;
	int hasExternalSubset, sawParameterReference, skipDeclarations, htmlEntities;
	unsigned version;		/* the document's: 1.version */
	W_XMLStandalone standalone;
	int skipped;
	size_t expanded, expansionLimit;
	const W_Encoding *encoding;
} Parser;

/* the first error kept, and where it is: in the external text under the input on top */
static int fail(Parser *p, const char *code)
{
	Input *in = p->input;

	if (p->error)
		return 0;
	p->error = code;
	while (in && !in->external)
		in = in->below;
	p->line = p->column = 1;
	if (in) {
		for (size_t i = 0; i < in->pos && i < in->length; i++) {
			if (in->text[i] == '\n') {
				p->line++;
				p->column = 1;
			} else if (((unsigned char)in->text[i] & 0xC0) != 0x80) {
				p->column++;
			}
		}
		if (in->uri && in != p->document)
			p->errorURI = SX_Strdup(in->uri);
	}
	return 0;
}

static int failAt(Parser *p, const char *code, int line, int column, const char *uri)
{
	if (p->error)
		return 0;
	p->error = code;
	p->line = line;
	p->column = column;
	p->errorURI = uri ? SX_Strdup(uri) : NULL;
	return 0;
}

static Input *pushInput(Parser *p, const char *text, size_t length, size_t start, Entity *entity, int external,
			const char *uri)
{
	Input *in = SX_Alloc(sizeof(Input));

	in->text = text;
	in->length = length;
	in->pos = start;
	in->entity = entity;
	in->external = external;
	in->uri = uri;
	in->depth = p->depth;
	in->below = p->input;
	p->input = in;
	p->inputDepth++;
	if (entity)
		entity->open = 1;
	return in;
}

static void popInput(Parser *p)
{
	Input *in = p->input;

	if (in->entity)
		in->entity->open = 0;
	p->input = in->below;
	p->inputDepth--;
	SX_Free(in);
}

/* reading the input on top */

static int atEnd(Parser *p)
{
	return p->input->pos >= p->input->length;
}

static int peek(Parser *p, size_t ahead)
{
	Input *in = p->input;

	return in->pos + ahead < in->length ? (unsigned char)in->text[in->pos + ahead] : -1;
}

static int lookingAt(Parser *p, const char *s)
{
	Input *in = p->input;
	size_t n = strlen(s);

	return in->length - in->pos >= n && memcmp(in->text + in->pos, s, n) == 0;
}

static const char *here(Parser *p)
{
	return p->input->text + p->input->pos;
}

static size_t left(Parser *p)
{
	return p->input->length - p->input->pos;
}

static void advance(Parser *p, size_t n)
{
	p->input->pos += n;
}

static int skipSpace(Parser *p)
{
	int n = 0;

	while (!atEnd(p) && isSpace(peek(p, 0))) {
		advance(p, 1);
		n++;
	}
	return n;
}

/* the Name at the input: *name points into it; 0 (no error yet) when there is none */
static int readName(Parser *p, const char **name, size_t *length)
{
	size_t n = nameLength(here(p), left(p), 0);

	if (n == 0)
		return 0;
	*name = here(p);
	*length = n;
	advance(p, n);
	return 1;
}

static int expect(Parser *p, char c, const char *code)
{
	if (peek(p, 0) != (unsigned char)c)
		return fail(p, code);
	advance(p, 1);
	return 1;
}

/* the text of an input under the top one is still its: an entity's text is the entity's (and outlives the input) */
static int documentLevel(Parser *p)
{
	return p->input == p->document;
}

/* the text read is in the external subset or an external parameter entity (where references to parameter
 * entities may stand inside declarations, 2.8) */
static int externalContext(Parser *p)
{
	for (Input *in = p->input; in; in = in->below) {
		if (in == p->document)
			return 0;
		if (in->entity && in->entity->external)
			return 1;
	}
	return 0;
}

/* an undeclared entity is an error (4.1, WFC: Entity Declared), not one left out */
static int mustBeDeclared(Parser *p)
{
	return p->standalone == W_XMLStandaloneYes || (!p->hasExternalSubset && !p->sawParameterReference);
}

static int countExpansion(Parser *p, size_t n)
{
	p->expanded += n;
	if (p->expanded > p->expansionLimit)
		return fail(p, "entity-expansion-limit");
	return 1;
}

/* ------------------------------------------------------------------ */
/* Decoding an entity (4.3.3, Appendix F)                             */
/* ------------------------------------------------------------------ */

/* the label of encoding="..." in the declaration at the start of s, ASCII (n bytes); *found 0: none */
static void declaredLabel(const char *s, size_t n, char *label, size_t size, int *found)
{
	const char *end, *e;
	size_t i;

	*found = 0;
	if (n < 6 || memcmp(s, "<?xml", 5) != 0 || !isSpace((unsigned char)s[5]))
		return;
	end = s + n;
	for (e = s + 5; e + 1 < end && !(e[0] == '?' && e[1] == '>'); e++)
		;
	for (const char *q = s + 5; q + 8 <= e; q++) {
		if (memcmp(q, "encoding", 8) != 0 || !isSpace((unsigned char)q[-1]))
			continue;
		q += 8;
		while (q < e && isSpace((unsigned char)*q))
			q++;
		if (q >= e || *q != '=')
			return;
		q++;
		while (q < e && isSpace((unsigned char)*q))
			q++;
		if (q >= e || (*q != '"' && *q != '\''))
			return;
		for (i = 1; q + i < e && q[i] != q[0] && i < size; i++)
			label[i - 1] = q[i];
		label[i - 1] = 0;
		*found = 1;
		return;
	}
}

static int isUTF16Label(const W_Encoding *e)
{
	return e && (e->kind == W_EncodingKindUTF16LE || e->kind == W_EncodingKindUTF16BE);
}

/* where the bytes end of a line count, for an error in them */
static void bytePosition(const unsigned char *b, size_t n, int *line, int *column)
{
	*line = *column = 1;
	for (size_t i = 0; i < n; i++) {
		if (b[i] == '\n') {
			(*line)++;
			*column = 1;
		} else if ((b[i] & 0xC0) != 0x80) {
			(*column)++;
		}
	}
}

#define LABEL_SIZE 64

/*
 * An entity's bytes as UTF-8 with its line ends normalized and every
 * character checked (a new string, *length bytes): NULL on an error,
 * failed.
 */
static char *decodeEntity(Parser *p, const unsigned char *b, size_t n, const char *transport, const char *uri,
			  size_t *length, const W_Encoding **used)
{
	const W_Encoding *encoding = NULL, *bom;
	size_t bomLength = 0, decodedLength, i, out;
	char label[LABEL_SIZE];
	int found = 0, line, column;
	char *decoded, *text;
	int utf16 = 0;

	if (n >= 4 && ((b[0] == 0 && b[1] == 0 && b[2] == 0xFE && b[3] == 0xFF)
		       || (b[0] == 0xFF && b[1] == 0xFE && b[2] == 0 && b[3] == 0)
		       || (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == '<')
		       || (b[0] == '<' && b[1] == 0 && b[2] == 0 && b[3] == 0)
		       || (b[0] == 0x4C && b[1] == 0x6F && b[2] == 0xA7 && b[3] == 0x94)))
		return failAt(p, "unsupported-encoding", 1, 1, uri), NULL;	/* UCS-4, EBCDIC */
	bom = W_EncodingFromBOM(b, n, &bomLength);
	if (bom) {
		encoding = bom;
		utf16 = isUTF16Label(bom);
	} else if (n >= 4 && b[0] == '<' && b[1] == 0 && b[2] == '?' && b[3] == 0) {
		encoding = W_EncodingForLabel("utf-16le", strlen("utf-16le"));
		utf16 = 1;
	} else if (n >= 4 && b[0] == 0 && b[1] == '<' && b[2] == 0 && b[3] == '?') {
		encoding = W_EncodingForLabel("utf-16be", strlen("utf-16be"));
		utf16 = 1;
	}
	if (utf16) {
		/* the declaration is in UTF-16 too: decoded first, then read */
		decoded = W_DecodeText(encoding, b + bomLength, n - bomLength, &decodedLength);
		if (decoded == NULL)
			return failAt(p, "unsupported-encoding", 1, 1, uri), NULL;
		declaredLabel(decoded, decodedLength, label, sizeof(label), &found);
		if (found) {
			const W_Encoding *d = W_EncodingForLabel(label, strlen(label));

			if (!isUTF16Label(d) && !transport) {
				SX_Free(decoded);
				return failAt(p, "encoding-mismatch", 1, 1, uri), NULL;
			}
		} else if (!bom && !transport) {
			SX_Free(decoded);
			return failAt(p, "encoding-mismatch", 1, 1, uri), NULL;
		}
		/* a lone surrogate, an odd byte: what the decoder replaced was not in the bytes */
		{
			size_t replaced = 0, given = 0;

			for (i = 0; i + 2 < decodedLength + 1 && i < decodedLength; i++)
				if (i + 2 < decodedLength && memcmp(decoded + i, "\xEF\xBF\xBD", 3) == 0)
					replaced++;
			for (i = bomLength; i + 1 < n; i += 2)
				if ((b[i] == 0xFD && b[i + 1] == 0xFF) || (b[i] == 0xFF && b[i + 1] == 0xFD))
					given++;
			if (replaced != given || (n - bomLength) % 2) {
				SX_Free(decoded);
				return failAt(p, "invalid-byte-sequence", 1, 1, uri), NULL;
			}
		}
	} else {
		declaredLabel((const char *)b + bomLength, n - bomLength, label, sizeof(label), &found);
		if (transport) {
			encoding = W_EncodingForLabel(transport, strlen(transport));
			if (encoding == NULL)
				return failAt(p, "unknown-encoding", 1, 1, uri), NULL;
		} else if (found) {
			const W_Encoding *d = W_EncodingForLabel(label, strlen(label));

			if (d == NULL)
				return failAt(p, "unknown-encoding", 1, 1, uri), NULL;
			if (bom && d->kind != W_EncodingKindUTF8)
				return failAt(p, "encoding-mismatch", 1, 1, uri), NULL;
			if (isUTF16Label(d))
				return failAt(p, "encoding-mismatch", 1, 1, uri), NULL;
			encoding = d;
		} else {
			encoding = W_EncodingUTF8();
		}
		if (!bom)
			bomLength = 0;
		if (encoding->kind == W_EncodingKindReplacement || !W_EncodingDecodes(encoding))
			return failAt(p, "unsupported-encoding", 1, 1, uri), NULL;
		if (encoding->kind == W_EncodingKindUTF8) {
			size_t valid = validUTF8(b + bomLength, n - bomLength);

			if (valid != n - bomLength) {
				bytePosition(b + bomLength, valid, &line, &column);
				return failAt(p, "invalid-byte-sequence", line, column, uri), NULL;
			}
			decoded = SX_Alloc(n - bomLength + 1);
			memcpy(decoded, b + bomLength, n - bomLength);
			decodedLength = n - bomLength;
		} else {
			decoded = W_DecodeText(encoding, b + bomLength, n - bomLength, &decodedLength);
			if (decoded == NULL)
				return failAt(p, "unsupported-encoding", 1, 1, uri), NULL;
			if (encoding->kind == W_EncodingKindSingleByte && strstr(decoded, "\xEF\xBF\xBD")) {
				SX_Free(decoded);
				return failAt(p, "invalid-byte-sequence", 1, 1, uri), NULL;
			}
		}
	}

	/* line ends (2.11) and characters (2.2) */
	text = SX_Alloc(decodedLength + 1);
	line = column = 1;
	for (i = out = 0; i < decodedLength;) {
		size_t l;
		unsigned c = decodeUTF8(decoded + i, decodedLength - i, &l);

		if (!isChar(c)) {
			SX_Free(decoded);
			SX_Free(text);
			return failAt(p, "invalid-character", line, column, uri), NULL;
		}
		if (c == '\r') {
			text[out++] = '\n';
			i += i + 1 < decodedLength && decoded[i + 1] == '\n' ? 2 : 1;
			line++;
			column = 1;
			continue;
		}
		memcpy(text + out, decoded + i, l);
		out += l;
		i += l;
		if (c == '\n') {
			line++;
			column = 1;
		} else {
			column++;
		}
	}
	text[out] = 0;
	SX_Free(decoded);
	*length = out;
	if (used)
		*used = encoding;
	return text;
}

/* ------------------------------------------------------------------ */
/* The XML and text declarations (2.8, 4.3.1)                         */
/* ------------------------------------------------------------------ */

static int isDeclarationStart(Parser *p)
{
	return lookingAt(p, "<?xml") && isSpace(peek(p, 5));
}

/* a pseudo-attribute: name = 'value'; *value points into the input */
static int pseudoAttribute(Parser *p, const char *name, const char **value, size_t *length)
{
	int quote;
	const char *end;

	if (!lookingAt(p, name))
		return 0;
	advance(p, strlen(name));
	skipSpace(p);
	if (!expect(p, '=', "invalid-xml-declaration"))
		return -1;
	skipSpace(p);
	quote = peek(p, 0);
	if (quote != '"' && quote != '\'')
		return fail(p, "invalid-xml-declaration"), -1;
	advance(p, 1);
	end = memchr(here(p), quote, left(p));
	if (end == NULL)
		return fail(p, "invalid-xml-declaration"), -1;
	*value = here(p);
	*length = (size_t)(end - here(p));
	advance(p, *length + 1);
	return 1;
}

/* <?xml ...?> at the input: the document's (text 0) or an external entity's text declaration */
static int declaration(Parser *p, int text)
{
	const char *v, *code = text ? "invalid-text-declaration" : "invalid-xml-declaration";
	size_t n;
	unsigned minor = 0;
	int r, space;

	advance(p, 5);
	space = skipSpace(p);
	r = pseudoAttribute(p, "version", &v, &n);
	if (r < 0)
		return 0;
	if (r == 0 && !text)
		return fail(p, code);
	if (r) {
		/* 1. and digits: 1.x is read as 1.0 (1.0 Fifth Edition, 2.8) */
		if (n < 3 || v[0] != '1' || v[1] != '.')
			return fail(p, code);
		for (size_t i = 2; i < n; i++)
			if (v[i] < '0' || v[i] > '9')
				return fail(p, code);
		for (size_t i = 2; i < n && minor < MAX_MINOR_VERSION; i++)
			minor = minor * DECIMAL_BASE + (unsigned)(v[i] - '0');
		/* an entity of a later version than the document's is not part of it (4.3.4) */
		if (!text)
			p->version = minor;
		else if (minor > p->version)
			return fail(p, "entity-version-mismatch");
		space = skipSpace(p);
	}
	r = space ? pseudoAttribute(p, "encoding", &v, &n) : 0;
	if (r < 0)
		return 0;
	if (r == 0 && text)
		return fail(p, code);
	if (r) {
		if (n == 0 || !((v[0] >= 'A' && v[0] <= 'Z') || (v[0] >= 'a' && v[0] <= 'z')))
			return fail(p, code);
		for (size_t i = 1; i < n; i++)
			if (!((v[i] >= 'A' && v[i] <= 'Z') || (v[i] >= 'a' && v[i] <= 'z') || (v[i] >= '0' && v[i] <= '9')
			      || v[i] == '.' || v[i] == '_' || v[i] == '-'))
				return fail(p, code);
		space = skipSpace(p);
	}
	if (!text) {
		r = space ? pseudoAttribute(p, "standalone", &v, &n) : 0;
		if (r < 0)
			return 0;
		if (r) {
			if (sameName(v, n, "yes"))
				p->standalone = W_XMLStandaloneYes;
			else if (sameName(v, n, "no"))
				p->standalone = W_XMLStandaloneNo;
			else
				return fail(p, code);
			skipSpace(p);
		}
	}
	if (!lookingAt(p, "?>"))
		return fail(p, code);
	advance(p, 2);
	return 1;
}

/* an external entity read and decoded: 1, 0 when it is not read, -1 on an error */
static int readExternal(Parser *p, Entity *e)
{
	unsigned char *bytes;
	size_t size = 0;
	char *uri = NULL;

	if (e->read)
		return e->read > 0 ? 1 : 0;
	e->read = -1;
	if (p->options->load == NULL)
		return 0;
	bytes = p->options->load(p->options->context, e->publicId, e->systemId, e->base, &size, &uri);
	if (bytes == NULL) {
		SX_Free(uri);
		return 0;
	}
	e->uri = uri ? uri : SX_Strdup(e->systemId);
	e->text = decodeEntity(p, bytes, size, NULL, e->uri, &e->length, NULL);
	SX_Free(bytes);
	if (e->text == NULL)
		return -1;
	pushInput(p, e->text, e->length, 0, NULL, 1, e->uri);
	if (isDeclarationStart(p) && !declaration(p, 1)) {
		popInput(p);
		return -1;
	}
	e->start = p->input->pos;
	popInput(p);
	e->read = 1;
	return 1;
}

/* ------------------------------------------------------------------ */
/* Entities                                                           */
/* ------------------------------------------------------------------ */

static char *copyOf(const char *s, size_t n)
{
	char *d = SX_Alloc(n + 1);

	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

static Entity *lookupEntity(Parser *p, const char *name, size_t n, int parameter)
{
	char key[BUFFER_FIRST_CAPACITY];
	char *k = n < sizeof(key) ? key : SX_Alloc(n + 1);
	Entity *e;

	memcpy(k, name, n);
	k[n] = 0;
	e = SX_StringTableGet(parameter ? p->parameterEntities : p->generalEntities, k);
	if (k != key)
		SX_Free(k);
	return e;
}

static int predefinedEntity(const char *name, size_t n)
{
	for (size_t i = 0; i < COUNT(predefinedEntities); i++)
		if (sameName(name, n, predefinedEntities[i].name))
			return predefinedEntities[i].character;
	return 0;
}

/* the HTML named character reference for an undeclared entity of an XHTML document: its characters (0: none) */
static int htmlEntity(Parser *p, const char *name, size_t n, unsigned *characters)
{
	char key[W_HTML_ENTITY_NAME_MAX + 1];
	int lo = 0, hi = W_HTMLEntityCount - 1;

	if (!p->htmlEntities || n + 1 >= sizeof(key))
		return 0;
	memcpy(key, name, n);
	key[n] = ';';
	key[n + 1] = 0;
	while (lo <= hi) {
		int mid = (lo + hi) / 2, c = strcmp(key, W_HTMLEntityNames + W_HTMLEntities[mid].name);

		if (c == 0) {
			characters[0] = W_HTMLEntities[mid].codePoints[0];
			characters[1] = W_HTMLEntities[mid].codePoints[1];
			return 1;
		}
		if (c < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return 0;
}

/* a parameter entity referred to that is not read: the declarations after it may be overridden by it (4.4.3) */
static void notRead(Parser *p)
{
	p->skipped++;
	if (p->standalone != W_XMLStandaloneYes)
		p->skipDeclarations = 1;
}

/* ------------------------------------------------------------------ */
/* Attribute values (3.3.3)                                           */
/* ------------------------------------------------------------------ */

/* the text of an attribute value (or an entity's in it) normalized into out */
static int normalizeValue(Parser *p, Buffer *out, const char *s, size_t n, int level, int declared)
{
	for (size_t i = 0; i < n;) {
		unsigned c = (unsigned char)s[i];

		if (c == '<')
			return fail(p, "less-than-in-attribute-value");
		if (isSpace((int)c)) {
			appendByte(out, ' ');
			i++;
			continue;
		}
		if (c != '&') {
			appendByte(out, s[i++]);
			continue;
		}
		if (i + 1 < n && s[i + 1] == '#') {
			size_t l = charReference(s + i + 2, n - i - 2, &c);

			if (l == 0)
				return fail(p, "invalid-character-reference");
			appendCharacter(out, c);
			i += l + 2;
		} else {
			size_t l = nameLength(s + i + 1, n - i - 1, 0);
			const char *name = s + i + 1;
			unsigned characters[2];
			Entity *e;
			int pre;

			if (l == 0 || i + 1 + l >= n || s[i + 1 + l] != ';')
				return fail(p, "invalid-reference");
			i += l + 2;
			pre = predefinedEntity(name, l);
			if (pre) {
				appendByte(out, (char)pre);
				continue;
			}
			e = lookupEntity(p, name, l, 0);
			if (e == NULL || (e->outside && p->standalone == W_XMLStandaloneYes && declared)) {
				if (declared && mustBeDeclared(p))
					return fail(p, "undeclared-entity");
				if (htmlEntity(p, name, l, characters)) {
					appendCharacter(out, characters[0]);
					if (characters[1])
						appendCharacter(out, characters[1]);
				} else {
					p->skipped++;
				}
				continue;
			}
			if (e->notation)
				return fail(p, "unparsed-entity-reference");
			if (e->external)
				return fail(p, "external-entity-in-attribute");
			if (e->open)
				return fail(p, "recursive-entity");
			if (level >= MAX_NESTING)
				return fail(p, "nesting-limit");
			if (!countExpansion(p, e->length))
				return 0;
			e->open = 1;
			if (!normalizeValue(p, out, e->text, e->length, level + 1, declared)) {
				e->open = 0;
				return 0;
			}
			e->open = 0;
		}
	}
	return 1;
}

/* a quoted attribute value at the input, normalized into out; declared: references must be declared where the
 * WFC Entity Declared applies */
static int attributeValue(Parser *p, Buffer *out, int declared)
{
	int quote = peek(p, 0);
	const char *end, *lt;

	if (quote != '"' && quote != '\'')
		return fail(p, "invalid-attribute");
	advance(p, 1);
	end = memchr(here(p), quote, left(p));
	if (end == NULL)
		return fail(p, "unexpected-end-of-file");
	lt = memchr(here(p), '<', (size_t)(end - here(p)));
	if (lt) {
		advance(p, (size_t)(lt - here(p)));
		return fail(p, "less-than-in-attribute-value");
	}
	clearBuffer(out);
	if (!normalizeValue(p, out, here(p), (size_t)(end - here(p)), 0, declared))
		return 0;
	advance(p, (size_t)(end - here(p)) + 1);
	return 1;
}

/* a tokenized type's value: spaces at the ends dropped, runs of them made one */
static void collapseSpaces(char *s)
{
	char *d = s;
	int space = 1;

	for (const char *q = s; *q; q++) {
		if (*q == ' ') {
			if (!space)
				*d++ = ' ';
			space = 1;
		} else {
			*d++ = *q;
			space = 0;
		}
	}
	if (d > s && d[-1] == ' ')
		d--;
	*d = 0;
}

/* ------------------------------------------------------------------ */
/* Comments and processing instructions (2.5, 2.6)                    */
/* ------------------------------------------------------------------ */

/* the node goes where character data and markup go now (NULL: nowhere, the DTD) */
static void flushText(Parser *p);

static W_DomNode *currentContainer(Parser *p)
{
	return p->depth ? p->frames[p->depth - 1].container : p->doc;
}

static int comment(Parser *p, int keep)
{
	const char *s, *dash;

	advance(p, 4);
	s = here(p);
	for (;;) {
		dash = memchr(here(p), '-', left(p));
		if (dash == NULL || dash + 1 >= p->input->text + p->input->length) {
			advance(p, left(p));
			return fail(p, "unexpected-end-of-file");
		}
		advance(p, (size_t)(dash - here(p)));
		if (peek(p, 1) == '-') {
			if (peek(p, 2) != '>')
				return fail(p, "double-hyphen-in-comment");
			break;
		}
		advance(p, 1);
	}
	if (keep) {
		flushText(p);
		W_DomAppend(currentContainer(p), W_NewDomComment(s, (size_t)(here(p) - s)));
	}
	advance(p, 3);
	return 1;
}

static int processingInstruction(Parser *p, int keep)
{
	const char *target, *data, *end;
	size_t n;

	advance(p, 2);
	if (!readName(p, &target, &n))
		return fail(p, "invalid-processing-instruction");
	if (n == 3 && (target[0] == 'x' || target[0] == 'X') && (target[1] == 'm' || target[1] == 'M')
	    && (target[2] == 'l' || target[2] == 'L'))
		return fail(p, "misplaced-xml-declaration");
	if (p->namespaces && memchr(target, ':', n))
		return fail(p, "colon-in-name");
	if (lookingAt(p, "?>")) {
		data = here(p);
	} else {
		if (!skipSpace(p))
			return fail(p, "invalid-processing-instruction");
		data = here(p);
	}
	for (end = data;; end++) {
		end = memchr(end, '?', (size_t)(p->input->text + p->input->length - end));
		if (end == NULL || end + 1 >= p->input->text + p->input->length) {
			advance(p, left(p));
			return fail(p, "unexpected-end-of-file");
		}
		if (end[1] == '>')
			break;
	}
	if (keep) {
		char *name = copyOf(target, n);

		flushText(p);
		W_DomAppend(currentContainer(p), W_NewDomProcessingInstruction(name, data, (size_t)(end - data)));
		SX_Free(name);
	} else if (p->options->processingInstruction) {
		char *name = copyOf(target, n), *value = copyOf(data, (size_t)(end - data));

		p->options->processingInstruction(p->options->context, name, value);
		SX_Free(name);
		SX_Free(value);
	}
	advance(p, (size_t)(end - here(p)) + 2);
	return 1;
}

/* ------------------------------------------------------------------ */
/* The DTD (2.8, 3.2, 3.3, 3.4, 4.2, 4.7)                            */
/* ------------------------------------------------------------------ */

/* %name; at the input: read and pushed (inDeclaration: as if spaces stood around it) or left out */
static int parameterReference(Parser *p, int inDeclaration)
{
	const char *name;
	size_t n;
	Entity *e;
	int r;

	advance(p, 1);
	if (!readName(p, &name, &n) || !expect(p, ';', "invalid-reference"))
		return fail(p, "invalid-reference");
	p->sawParameterReference = 1;
	e = lookupEntity(p, name, n, 1);
	if (e == NULL) {
		if (p->standalone == W_XMLStandaloneYes && documentLevel(p))
			return fail(p, "undeclared-entity");
		notRead(p);
		return 1;
	}
	if (e->open)
		return fail(p, "recursive-entity");
	if (p->inputDepth >= MAX_NESTING)
		return fail(p, "nesting-limit");
	if (e->external) {
		r = readExternal(p, e);
		if (r < 0)
			return 0;
		if (r == 0) {
			notRead(p);
			return 1;
		}
	}
	if (!countExpansion(p, e->length - e->start))
		return 0;
	pushInput(p, e->text, e->length, e->start, e, e->external, e->uri)->inDeclaration = inDeclaration;
	return 1;
}

/* the spaces between the tokens of a declaration, with references to parameter entities where they may stand:
 * their counted; -1 on an error */
static int dtdSpace(Parser *p)
{
	int n = 0;

	for (;;) {
		if (atEnd(p)) {
			if (!p->input->inDeclaration)
				return n;
			popInput(p);
			n++;
			continue;
		}
		if (isSpace(peek(p, 0))) {
			advance(p, 1);
			n++;
			continue;
		}
		if (peek(p, 0) == '%' && nameLength(here(p) + 1, left(p) - 1, 0)) {
			if (!externalContext(p))
				return fail(p, "parameter-reference-in-internal-subset"), -1;
			if (!parameterReference(p, 1))
				return -1;
			n++;
			continue;
		}
		return n;
	}
}

static int needSpace(Parser *p, const char *code)
{
	int n = dtdSpace(p);

	if (n < 0)
		return 0;
	if (n == 0)
		return fail(p, code);
	return 1;
}

static int dtdName(Parser *p, const char **name, size_t *n, int qname, const char *code)
{
	if (!readName(p, name, n))
		return fail(p, code);
	if (p->namespaces && (qname ? !isQName(*name, *n) : memchr(*name, ':', *n) != NULL))
		return fail(p, qname ? "invalid-qualified-name" : "colon-in-name");
	return 1;
}

static int systemLiteral(Parser *p, char **value, const char *code)
{
	int quote = peek(p, 0);
	const char *end;

	if (quote != '"' && quote != '\'')
		return fail(p, code);
	advance(p, 1);
	end = memchr(here(p), quote, left(p));
	if (end == NULL)
		return fail(p, code);
	*value = copyOf(here(p), (size_t)(end - here(p)));
	advance(p, (size_t)(end - here(p)) + 1);
	return 1;
}

static int isPubidChar(int c)
{
	return c == 0x20 || c == 0xD || c == 0xA || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
	       || (c >= '0' && c <= '9') || (c && strchr("-'()+,./:=?;!*#@$_%", c));
}

static int pubidLiteral(Parser *p, char **value, const char *code)
{
	int quote = peek(p, 0);
	const char *s;

	if (quote != '"' && quote != '\'')
		return fail(p, code);
	advance(p, 1);
	s = here(p);
	while (!atEnd(p) && peek(p, 0) != quote) {
		if (!isPubidChar(peek(p, 0)))
			return fail(p, "invalid-public-id");
		advance(p, 1);
	}
	if (atEnd(p))
		return fail(p, code);
	/* white space normalized (4.2.2) */
	*value = copyOf(s, (size_t)(here(p) - s));
	for (char *q = *value; *q; q++)
		if (isSpace((unsigned char)*q))
			*q = ' ';
	collapseSpaces(*value);
	advance(p, 1);
	return 1;
}

/* SYSTEM "..." or PUBLIC "..." "..." (publicOnly: the system literal may be missing, a notation's); inDtd: spaces
 * may be references to parameter entities */
static int externalId(Parser *p, char **publicId, char **systemId, int publicOnly, int inDtd, const char *code)
{
	const char *keyword;
	size_t n;
	int spaces;

	*publicId = *systemId = NULL;
	if (!readName(p, &keyword, &n))
		return fail(p, code);
	if (sameName(keyword, n, "SYSTEM")) {
		spaces = inDtd ? dtdSpace(p) : skipSpace(p);
		if (spaces <= 0)
			return spaces < 0 ? 0 : fail(p, code);
		return systemLiteral(p, systemId, code);
	}
	if (!sameName(keyword, n, "PUBLIC"))
		return fail(p, code);
	spaces = inDtd ? dtdSpace(p) : skipSpace(p);
	if (spaces <= 0)
		return spaces < 0 ? 0 : fail(p, code);
	if (!pubidLiteral(p, publicId, code))
		return 0;
	spaces = inDtd ? dtdSpace(p) : skipSpace(p);
	if (spaces < 0)
		return 0;
	if (peek(p, 0) != '"' && peek(p, 0) != '\'')
		return publicOnly ? 1 : fail(p, code);
	if (spaces == 0)
		return fail(p, code);
	return systemLiteral(p, systemId, code);
}

/* ( ... ) of a content model, with the '(' read: children (3.2.1) */
static int contentGroup(Parser *p, int level)
{
	int separator = 0;

	if (level >= MAX_NESTING)
		return fail(p, "nesting-limit");
	for (;;) {
		const char *name;
		size_t n;
		int c;

		if (dtdSpace(p) < 0)
			return 0;
		if (peek(p, 0) == '(') {
			advance(p, 1);
			if (!contentGroup(p, level + 1))
				return 0;
		} else if (!dtdName(p, &name, &n, 1, "invalid-content-model")) {
			return 0;
		}
		c = peek(p, 0);
		if (c == '?' || c == '*' || c == '+')
			advance(p, 1);
		if (dtdSpace(p) < 0)
			return 0;
		c = peek(p, 0);
		if (c == ')') {
			advance(p, 1);
			return 1;
		}
		if ((c != '|' && c != ',') || (separator && c != separator))
			return fail(p, "invalid-content-model");
		separator = c;
		advance(p, 1);
	}
}

static int elementDeclaration(Parser *p)
{
	const char *name;
	size_t n;
	int c;

	if (!needSpace(p, "invalid-element-declaration") || !dtdName(p, &name, &n, 1, "invalid-element-declaration")
	    || !needSpace(p, "invalid-element-declaration"))
		return 0;
	if (peek(p, 0) == '(') {
		advance(p, 1);
		if (dtdSpace(p) < 0)
			return 0;
		if (lookingAt(p, "#PCDATA")) {
			int names = 0;

			advance(p, strlen("#PCDATA"));
			for (;;) {
				if (dtdSpace(p) < 0)
					return 0;
				if (peek(p, 0) == ')') {
					advance(p, 1);
					if (peek(p, 0) == '*')
						advance(p, 1);
					else if (names)
						return fail(p, "invalid-content-model");
					break;
				}
				if (!expect(p, '|', "invalid-content-model") || dtdSpace(p) < 0
				    || !dtdName(p, &name, &n, 1, "invalid-content-model"))
					return 0;
				names++;
			}
		} else {
			if (!contentGroup(p, 0))
				return 0;
			c = peek(p, 0);
			if (c == '?' || c == '*' || c == '+')
				advance(p, 1);
		}
	} else {
		if (!readName(p, &name, &n) || !(sameName(name, n, "EMPTY") || sameName(name, n, "ANY")))
			return fail(p, "invalid-element-declaration");
	}
	if (dtdSpace(p) < 0)
		return 0;
	return expect(p, '>', "invalid-element-declaration");
}

static AttributeList *attributeList(Parser *p, const char *element, int create)
{
	AttributeList *list = SX_StringTableGet(p->attributeLists, element);

	if (list || !create)
		return list;
	list = SX_Alloc(sizeof(AttributeList));
	list->element = SX_Strdup(element);
	SX_StringTableSet(p->attributeLists, list->element, list);
	if (p->listCount == p->listCapacity) {
		p->listCapacity = p->listCapacity ? p->listCapacity * 2 : STACK_FIRST_CAPACITY;
		p->lists = SX_Realloc(p->lists, sizeof(AttributeList *) * (size_t)p->listCapacity);
	}
	p->lists[p->listCount++] = list;
	return list;
}

static int attributeListDeclaration(Parser *p)
{
	const char *name;
	size_t n;
	char *element;
	Buffer value = { 0 };
	int ok = 0;

	if (!needSpace(p, "invalid-attribute-list") || !dtdName(p, &name, &n, 1, "invalid-attribute-list"))
		return 0;
	element = copyOf(name, n);
	for (;;) {
		int spaces = dtdSpace(p), c;
		AttributeType type = TypeCDATA;
		int hasDefault = 0;
		char *attribute;

		if (spaces < 0)
			goto done;
		if (peek(p, 0) == '>') {
			advance(p, 1);
			ok = 1;
			goto done;
		}
		if (spaces == 0) {
			fail(p, "invalid-attribute-list");
			goto done;
		}
		if (!dtdName(p, &name, &n, 1, "invalid-attribute-list") || !needSpace(p, "invalid-attribute-list"))
			goto done;
		attribute = copyOf(name, n);
		if (peek(p, 0) == '(') {
			type = TypeEnumeration;
		} else {
			size_t t;

			if (!readName(p, &name, &n)) {
				SX_Free(attribute);
				fail(p, "invalid-attribute-list");
				goto done;
			}
			for (t = 0; t < COUNT(typeNames) && !sameName(name, n, typeNames[t]); t++)
				;
			if (t == COUNT(typeNames)) {
				SX_Free(attribute);
				fail(p, "invalid-attribute-list");
				goto done;
			}
			type = (AttributeType)t;
			if (type == TypeNOTATION && !needSpace(p, "invalid-attribute-list")) {
				SX_Free(attribute);
				goto done;
			}
		}
		if (type == TypeEnumeration || type == TypeNOTATION) {
			if (!expect(p, '(', "invalid-attribute-list")) {
				SX_Free(attribute);
				goto done;
			}
			for (;;) {
				size_t l;

				if (dtdSpace(p) < 0) {
					SX_Free(attribute);
					goto done;
				}
				l = nameLength(here(p), left(p), type == TypeEnumeration);
				if (l == 0) {
					SX_Free(attribute);
					fail(p, "invalid-attribute-list");
					goto done;
				}
				if (type == TypeNOTATION && p->namespaces && memchr(here(p), ':', l)) {
					SX_Free(attribute);
					fail(p, "colon-in-name");
					goto done;
				}
				advance(p, l);
				if (dtdSpace(p) < 0) {
					SX_Free(attribute);
					goto done;
				}
				c = peek(p, 0);
				advance(p, 1);
				if (c == ')')
					break;
				if (c != '|') {
					SX_Free(attribute);
					fail(p, "invalid-attribute-list");
					goto done;
				}
			}
		}
		if (!needSpace(p, "invalid-attribute-list")) {
			SX_Free(attribute);
			goto done;
		}
		if (peek(p, 0) == '#') {
			advance(p, 1);
			if (!readName(p, &name, &n)) {
				SX_Free(attribute);
				fail(p, "invalid-attribute-list");
				goto done;
			}
			if (sameName(name, n, "FIXED")) {
				if (!needSpace(p, "invalid-attribute-list")) {
					SX_Free(attribute);
					goto done;
				}
				hasDefault = 1;
			} else if (!sameName(name, n, "REQUIRED") && !sameName(name, n, "IMPLIED")) {
				SX_Free(attribute);
				fail(p, "invalid-attribute-list");
				goto done;
			}
		} else {
			hasDefault = 1;
		}
		if (hasDefault && !attributeValue(p, &value, documentLevel(p))) {
			SX_Free(attribute);
			goto done;
		}
		if (!p->skipDeclarations) {
			AttributeList *list = attributeList(p, element, 1);
			int i;

			for (i = 0; i < list->count && strcmp(list->definitions[i].name, attribute) != 0; i++)
				;
			if (i == list->count) {
				AttributeDefinition *d;

				if (list->count == list->capacity) {
					list->capacity = list->capacity ? list->capacity * 2 : STACK_FIRST_CAPACITY;
					list->definitions = SX_Realloc(list->definitions,
								     sizeof(AttributeDefinition) * (size_t)list->capacity);
				}
				d = &list->definitions[list->count++];
				d->name = attribute;
				d->type = type;
				d->value = hasDefault ? SX_Strdup(value.s ? value.s : "") : NULL;
				if (d->value && type != TypeCDATA)
					collapseSpaces(d->value);
				attribute = NULL;
			}
		}
		SX_Free(attribute);
	}
done:
	SX_Free(element);
	SX_Free(value.s);
	return ok;
}

/* the replacement text of an entity value (4.5): references to parameter entities included, characters
 * referred to put in, references to general entities kept as they are */
static int entityValueText(Parser *p, Buffer *out, const char *s, size_t n, int level)
{
	for (size_t i = 0; i < n;) {
		unsigned c;

		if (s[i] == '%') {
			size_t l = nameLength(s + i + 1, n - i - 1, 0);
			Entity *e;
			int r;

			if (l == 0 || i + 1 + l >= n || s[i + 1 + l] != ';')
				return fail(p, "invalid-reference");
			if (!externalContext(p))
				return fail(p, "parameter-reference-in-internal-subset");
			p->sawParameterReference = 1;
			e = lookupEntity(p, s + i + 1, l, 1);
			i += l + 2;
			if (e == NULL) {
				if (p->standalone == W_XMLStandaloneYes && documentLevel(p))
					return fail(p, "undeclared-entity");
				notRead(p);
				continue;
			}
			if (e->open)
				return fail(p, "recursive-entity");
			if (level >= MAX_NESTING)
				return fail(p, "nesting-limit");
			if (e->external) {
				r = readExternal(p, e);
				if (r < 0)
					return 0;
				if (r == 0) {
					notRead(p);
					continue;
				}
			}
			if (!countExpansion(p, e->length - e->start))
				return 0;
			e->open = 1;
			if (e->external) {
				r = entityValueText(p, out, e->text + e->start, e->length - e->start, level + 1);
				e->open = 0;
				if (!r)
					return 0;
			} else {
				append(out, e->text, e->length);
				e->open = 0;
			}
		} else if (s[i] == '&') {
			if (i + 1 < n && s[i + 1] == '#') {
				size_t l = charReference(s + i + 2, n - i - 2, &c);

				if (l == 0)
					return fail(p, "invalid-character-reference");
				appendCharacter(out, c);
				i += l + 2;
			} else {
				size_t l = nameLength(s + i + 1, n - i - 1, 0);

				if (l == 0 || i + 1 + l >= n || s[i + 1 + l] != ';')
					return fail(p, "invalid-reference");
				append(out, s + i, l + 2);
				i += l + 2;
			}
		} else {
			appendByte(out, s[i++]);
		}
	}
	return 1;
}

static int entityDeclaration(Parser *p)
{
	const char *name;
	size_t n;
	int parameter = 0, ok = 0, spaces;
	Entity *e = SX_Alloc(sizeof(Entity));
	Buffer value = { 0 };

	if (!needSpace(p, "invalid-entity-declaration"))
		goto done;
	if (peek(p, 0) == '%') {
		advance(p, 1);
		parameter = 1;
		if (!needSpace(p, "invalid-entity-declaration"))
			goto done;
	}
	if (!dtdName(p, &name, &n, 0, "invalid-entity-declaration"))
		goto done;
	e->name = copyOf(name, n);
	e->parameter = parameter;
	e->outside = !documentLevel(p);
	if (!needSpace(p, "invalid-entity-declaration"))
		goto done;
	if (peek(p, 0) == '"' || peek(p, 0) == '\'') {
		int quote = peek(p, 0);
		const char *end;

		advance(p, 1);
		end = memchr(here(p), quote, left(p));
		if (end == NULL) {
			fail(p, "unexpected-end-of-file");
			goto done;
		}
		if (!entityValueText(p, &value, here(p), (size_t)(end - here(p)), 0))
			goto done;
		advance(p, (size_t)(end - here(p)) + 1);
		e->text = value.s ? value.s : SX_Strdup("");
		e->length = value.n;
		value.s = NULL;
	} else {
		if (!externalId(p, &e->publicId, &e->systemId, 0, 1, "invalid-entity-declaration"))
			goto done;
		e->external = 1;
		for (Input *in = p->input; in; in = in->below) {
			if (in->external) {
				e->base = in->uri ? SX_Strdup(in->uri) : NULL;
				break;
			}
		}
		spaces = dtdSpace(p);
		if (spaces < 0)
			goto done;
		if (lookingAt(p, "NDATA")) {
			if (parameter || spaces == 0) {
				fail(p, "invalid-entity-declaration");
				goto done;
			}
			advance(p, strlen("NDATA"));
			if (!needSpace(p, "invalid-entity-declaration")
			    || !dtdName(p, &name, &n, 0, "invalid-entity-declaration"))
				goto done;
			e->notation = copyOf(name, n);
		}
	}
	if (dtdSpace(p) < 0 || !expect(p, '>', "invalid-entity-declaration"))
		goto done;
	ok = 1;
	if (!p->skipDeclarations && !lookupEntity(p, e->name, strlen(e->name), parameter)) {
		SX_StringTableSet(parameter ? p->parameterEntities : p->generalEntities, e->name, e);
		if (p->entityCount == p->entityCapacity) {
			p->entityCapacity = p->entityCapacity ? p->entityCapacity * 2 : STACK_FIRST_CAPACITY;
			p->entities = SX_Realloc(p->entities, sizeof(Entity *) * (size_t)p->entityCapacity);
		}
		p->entities[p->entityCount++] = e;
		e = NULL;
	}
done:
	if (e) {
		SX_Free(e->name);
		SX_Free(e->text);
		SX_Free(e->publicId);
		SX_Free(e->systemId);
		SX_Free(e->base);
		SX_Free(e->notation);
		SX_Free(e);
	}
	SX_Free(value.s);
	return ok;
}

static int notationDeclaration(Parser *p)
{
	const char *name;
	size_t n;
	char *publicId = NULL, *systemId = NULL, *notation;
	int ok = 0;

	if (!needSpace(p, "invalid-notation-declaration")
	    || !dtdName(p, &name, &n, 0, "invalid-notation-declaration"))
		return 0;
	notation = copyOf(name, n);
	if (!needSpace(p, "invalid-notation-declaration")
	    || !externalId(p, &publicId, &systemId, 1, 1, "invalid-notation-declaration") || dtdSpace(p) < 0
	    || !expect(p, '>', "invalid-notation-declaration"))
		goto done;
	ok = 1;
	if (!SX_StringTableGet(p->notations, notation)) {
		if (p->notationCount == p->notationCapacity) {
			p->notationCapacity = p->notationCapacity ? p->notationCapacity * 2 : STACK_FIRST_CAPACITY;
			p->notationNames = SX_Realloc(p->notationNames, sizeof(char *) * (size_t)p->notationCapacity);
		}
		p->notationNames[p->notationCount++] = notation;
		SX_StringTableSet(p->notations, notation, notation);
		if (p->options->notation)
			p->options->notation(p->options->context, notation, publicId, systemId);
		notation = NULL;
	}
done:
	SX_Free(notation);
	SX_Free(publicId);
	SX_Free(systemId);
	return ok;
}

/* an IGNORE section's contents, with the "<![" read: up to its "]]>" with those nested in it */
static int ignoredSection(Parser *p)
{
	int level = 1;

	while (!atEnd(p)) {
		if (lookingAt(p, "<![")) {
			advance(p, 3);
			level++;
		} else if (lookingAt(p, "]]>")) {
			advance(p, 3);
			if (--level == 0)
				return 1;
		} else {
			advance(p, 1);
		}
	}
	return fail(p, "unexpected-end-of-file");
}

static int conditionalSection(Parser *p, int *sections)
{
	const char *keyword;
	size_t n;

	if (!externalContext(p))
		return fail(p, "conditional-section-in-internal-subset");
	advance(p, 3);
	if (dtdSpace(p) < 0)
		return 0;
	if (!readName(p, &keyword, &n))
		return fail(p, "invalid-conditional-section");
	if (dtdSpace(p) < 0 || !expect(p, '[', "invalid-conditional-section"))
		return 0;
	if (sameName(keyword, n, "INCLUDE")) {
		if (*sections >= MAX_NESTING)
			return fail(p, "nesting-limit");
		(*sections)++;
		return 1;
	}
	if (sameName(keyword, n, "IGNORE"))
		return ignoredSection(p);
	return fail(p, "invalid-conditional-section");
}

/* the declarations of a subset: the internal one up to its ']', the external one (base) to its end */
static int declarations(Parser *p, Input *base, int internal)
{
	int sections = 0;

	for (;;) {
		skipSpace(p);
		if (atEnd(p)) {
			if (p->input == base) {
				if (internal)
					return fail(p, "unexpected-end-of-file");
				if (sections)
					return fail(p, "invalid-conditional-section");
				return 1;
			}
			popInput(p);
			continue;
		}
		if (internal && p->input == base && peek(p, 0) == ']')
			return 1;
		if (peek(p, 0) == '%') {
			if (!parameterReference(p, 0))
				return 0;
		} else if (sections && lookingAt(p, "]]>")) {
			advance(p, 3);
			sections--;
		} else if (lookingAt(p, "<?")) {
			if (!processingInstruction(p, 0))
				return 0;
		} else if (lookingAt(p, "<!--")) {
			if (!comment(p, 0))
				return 0;
		} else if (lookingAt(p, "<![")) {
			if (!conditionalSection(p, &sections))
				return 0;
		} else if (lookingAt(p, "<!")) {
			const char *keyword;
			size_t n;
			int ok;

			advance(p, 2);
			if (!readName(p, &keyword, &n))
				return fail(p, "invalid-declaration");
			if (sameName(keyword, n, "ELEMENT"))
				ok = elementDeclaration(p);
			else if (sameName(keyword, n, "ATTLIST"))
				ok = attributeListDeclaration(p);
			else if (sameName(keyword, n, "ENTITY"))
				ok = entityDeclaration(p);
			else if (sameName(keyword, n, "NOTATION"))
				ok = notationDeclaration(p);
			else
				return fail(p, "invalid-declaration");
			if (!ok)
				return 0;
		} else {
			return fail(p, "invalid-declaration");
		}
	}
}

static int doctype(Parser *p)
{
	const char *name;
	size_t n;
	char *qname, *publicId = NULL, *systemId = NULL;
	int spaces, ok = 0;

	advance(p, strlen("<!DOCTYPE"));
	if (!skipSpace(p) || !readName(p, &name, &n))
		return fail(p, "invalid-doctype");
	if (p->namespaces && !isQName(name, n))
		return fail(p, "invalid-qualified-name");
	qname = copyOf(name, n);
	spaces = skipSpace(p);
	if (spaces && (lookingAt(p, "SYSTEM") || lookingAt(p, "PUBLIC"))) {
		if (!externalId(p, &publicId, &systemId, 0, 0, "invalid-doctype"))
			goto done;
		skipSpace(p);
	}
	if (publicId)
		for (size_t i = 0; i < COUNT(htmlEntityPublicIds); i++)
			if (strcmp(publicId, htmlEntityPublicIds[i]) == 0)
				p->htmlEntities = 1;
	p->hasExternalSubset = systemId != NULL;
	if (peek(p, 0) == '[') {
		advance(p, 1);
		if (!declarations(p, p->document, 1))
			goto done;
		advance(p, 1);
		skipSpace(p);
	}
	if (!expect(p, '>', "invalid-doctype"))
		goto done;
	W_DomAppend(p->doc, W_NewDomDoctype(qname, publicId, systemId));

	/* the external subset, after the internal one (whose declarations come first) */
	if (systemId && !p->htmlEntities) {
		Entity *e = &p->externalSubset;
		int r;

		e->external = 1;
		e->publicId = publicId ? SX_Strdup(publicId) : NULL;
		e->systemId = SX_Strdup(systemId);
		e->base = p->options->uri ? SX_Strdup(p->options->uri) : NULL;
		r = readExternal(p, e);
		if (r < 0)
			goto done;
		if (r > 0) {
			Input *in = pushInput(p, e->text, e->length, e->start, e, 1, e->uri);

			if (!declarations(p, in, 0))
				goto done;
			popInput(p);
		}
	}
	ok = 1;
done:
	SX_Free(qname);
	SX_Free(publicId);
	SX_Free(systemId);
	return ok;
}

/* ------------------------------------------------------------------ */
/* Elements and content (3, 3.1, Namespaces)                          */
/* ------------------------------------------------------------------ */

static void flushText(Parser *p)
{
	W_DomNode *container, *last;

	if (p->text.n == 0 || p->depth == 0)
		return;
	container = currentContainer(p);
	last = container->last;
	if (last && last->type == W_DomText)
		W_DomAppendData(last, p->text.s, p->text.n);
	else
		W_DomAppend(container, W_NewDomText(p->text.s, p->text.n));
	clearBuffer(&p->text);
}

static const char *lookupNamespace(Parser *p, const char *prefix)
{
	for (int i = p->bindingCount - 1; i >= 0; i--) {
		if (prefix == NULL ? p->bindings[i].prefix == NULL
				   : p->bindings[i].prefix && strcmp(p->bindings[i].prefix, prefix) == 0)
			return p->bindings[i].uri;
	}
	if (prefix && strcmp(prefix, "xml") == 0)
		return W_DOM_XML_NAMESPACE;
	return NULL;
}

static int prefixBound(Parser *p, const char *prefix)
{
	if (strcmp(prefix, "xml") == 0)
		return 1;
	for (int i = p->bindingCount - 1; i >= 0; i--)
		if (p->bindings[i].prefix && strcmp(p->bindings[i].prefix, prefix) == 0)
			return 1;
	return 0;
}

static void bind(Parser *p, const char *prefix, const char *uri)
{
	if (p->bindingCount == p->bindingCapacity) {
		p->bindingCapacity = p->bindingCapacity ? p->bindingCapacity * 2 : STACK_FIRST_CAPACITY;
		p->bindings = SX_Realloc(p->bindings, sizeof(Binding) * (size_t)p->bindingCapacity);
	}
	p->bindings[p->bindingCount].prefix = prefix ? SX_Strdup(prefix) : NULL;
	p->bindings[p->bindingCount].uri = uri[0] ? SX_Strdup(uri) : NULL;
	p->bindingCount++;
}

static void addAttribute(Parser *p, char *name, char *value, int specified)
{
	if (p->attributeCount == p->attributeCapacity) {
		p->attributeCapacity = p->attributeCapacity ? p->attributeCapacity * 2 : STACK_FIRST_CAPACITY;
		p->attributes = SX_Realloc(p->attributes, sizeof(TagAttribute) * (size_t)p->attributeCapacity);
	}
	memset(&p->attributes[p->attributeCount], 0, sizeof(TagAttribute));
	p->attributes[p->attributeCount].name = name;
	p->attributes[p->attributeCount].value = value;
	p->attributes[p->attributeCount].specified = specified;
	p->attributeCount++;
}

static void clearAttributes(Parser *p)
{
	for (int i = 0; i < p->attributeCount; i++) {
		SX_Free(p->attributes[i].name);
		SX_Free(p->attributes[i].value);
	}
	p->attributeCount = 0;
}

static int compareNames(const void *a, const void *b)
{
	return strcmp((*(TagAttribute *const *)a)->name, (*(TagAttribute *const *)b)->name);
}

static int compareExpanded(const void *a, const void *b)
{
	const TagAttribute *x = *(TagAttribute *const *)a, *y = *(TagAttribute *const *)b;
	int c = strcmp(x->uri ? x->uri : "", y->uri ? y->uri : "");

	return c ? c : strcmp(x->local, y->local);
}

/* two attributes of the start tag the same: by their names, or with namespaces by their expanded names */
static int duplicates(Parser *p, int expanded)
{
	TagAttribute **sorted;
	int n = 0, found = 0;

	if (p->attributeCount < 2)
		return 0;
	sorted = SX_Alloc(sizeof(TagAttribute *) * (size_t)p->attributeCount);
	for (int i = 0; i < p->attributeCount; i++)
		if (!expanded || p->attributes[i].uri)
			sorted[n++] = &p->attributes[i];
	qsort(sorted, (size_t)n, sizeof(TagAttribute *), expanded ? compareExpanded : compareNames);
	for (int i = 1; i < n && !found; i++)
		found = (expanded ? compareExpanded : compareNames)(&sorted[i - 1], &sorted[i]) == 0;
	SX_Free(sorted);
	return found;
}

/* a name split at its colon: *local after it (in place: the colon made a NUL), the prefix the name itself */
static const char *splitName(char *name, const char **local)
{
	char *colon = strchr(name, ':');

	if (colon == NULL) {
		*local = name;
		return NULL;
	}
	*colon = 0;
	*local = colon + 1;
	return name;
}

/* the namespaces of the start tag bound and its names resolved; qname split as its attributes' names are */
static int resolveNamespaces(Parser *p, char *qname, const char **prefix, const char **local, const char **uri,
			     int *bindings)
{
	*bindings = 0;
	for (int i = 0; i < p->attributeCount; i++) {
		TagAttribute *a = &p->attributes[i];

		if (!isQName(a->name, strlen(a->name)))
			return fail(p, "invalid-qualified-name");
		a->prefix = splitName(a->name, &a->local);
		if (a->prefix == NULL && strcmp(a->local, "xmlns") == 0) {
			if (strcmp(a->value, W_DOM_XML_NAMESPACE) == 0 || strcmp(a->value, W_DOM_XMLNS_NAMESPACE) == 0)
				return fail(p, "reserved-namespace");
			bind(p, NULL, a->value);
			(*bindings)++;
			a->uri = W_DOM_XMLNS_NAMESPACE;
		} else if (a->prefix && strcmp(a->prefix, "xmlns") == 0) {
			int isXML = strcmp(a->local, "xml") == 0;

			if (strcmp(a->local, "xmlns") == 0)
				return fail(p, "reserved-prefix");
			if (isXML != (strcmp(a->value, W_DOM_XML_NAMESPACE) == 0)
			    || strcmp(a->value, W_DOM_XMLNS_NAMESPACE) == 0)
				return fail(p, "reserved-namespace");
			if (a->value[0] == 0)
				return fail(p, "empty-namespace-declaration");
			bind(p, a->local, a->value);
			(*bindings)++;
			a->uri = W_DOM_XMLNS_NAMESPACE;
		}
	}
	if (!isQName(qname, strlen(qname)))
		return fail(p, "invalid-qualified-name");
	*prefix = splitName(qname, local);
	if (*prefix && !prefixBound(p, *prefix))
		return fail(p, "unbound-prefix");
	*uri = lookupNamespace(p, *prefix);
	for (int i = 0; i < p->attributeCount; i++) {
		TagAttribute *a = &p->attributes[i];

		if (a->uri || a->prefix == NULL)
			continue;
		if (!prefixBound(p, a->prefix))
			return fail(p, "unbound-prefix");
		a->uri = lookupNamespace(p, a->prefix);
	}
	if (duplicates(p, 1))
		return fail(p, "duplicate-attribute");
	return 1;
}


static void unbind(Parser *p, int count)
{
	while (count-- > 0) {
		Binding *b = &p->bindings[--p->bindingCount];

		SX_Free(b->prefix);
		SX_Free(b->uri);
	}
}

static void pushFrame(Parser *p, W_DomNode *element, char *qname, int bindings)
{
	Frame *f;

	if (p->depth == p->frameCapacity) {
		p->frameCapacity = p->frameCapacity ? p->frameCapacity * 2 : STACK_FIRST_CAPACITY;
		p->frames = SX_Realloc(p->frames, sizeof(Frame) * (size_t)p->frameCapacity);
	}
	f = &p->frames[p->depth++];
	f->node = element;
	f->container = element->content ? element->content : element;
	f->qname = qname;
	f->bindings = bindings;
}

static void popFrame(Parser *p)
{
	Frame *f = &p->frames[--p->depth];

	unbind(p, f->bindings);
	SX_Free(f->qname);
}

/* the declared attributes of the element: tokenized types' values normalized, defaults added (3.3.2, 3.3.3) */
static void declaredAttributes(Parser *p, const char *qname)
{
	AttributeList *list = attributeList(p, qname, 0);
	int specified = p->attributeCount;

	if (list == NULL)
		return;
	for (int d = 0; d < list->count; d++) {
		AttributeDefinition *def = &list->definitions[d];
		int i;

		for (i = 0; i < specified && strcmp(p->attributes[i].name, def->name) != 0; i++)
			;
		if (i < specified) {
			if (def->type != TypeCDATA)
				collapseSpaces(p->attributes[i].value);
		} else if (def->value) {
			addAttribute(p, SX_Strdup(def->name), SX_Strdup(def->value), 0);
		}
	}
}

/* <name attributes> or <name attributes/> at the input: the element put in the tree, its frame pushed when it is
 * not empty */
static int startTag(Parser *p)
{
	const char *name, *prefix = NULL, *local, *uri = NULL;
	size_t n;
	char *qname, *split;
	Buffer value = { 0 };
	W_DomNode *element;
	int empty, bindings = 0;

	advance(p, 1);
	if (!readName(p, &name, &n))
		return fail(p, "invalid-start-tag");
	qname = copyOf(name, n);
	clearAttributes(p);
	for (;;) {
		int spaces = skipSpace(p);

		if (peek(p, 0) == '>' || lookingAt(p, "/>"))
			break;
		if (atEnd(p)) {
			fail(p, "unexpected-end-of-file");
			goto error;
		}
		if (!spaces || !readName(p, &name, &n)) {
			fail(p, "invalid-attribute");
			goto error;
		}
		split = copyOf(name, n);
		skipSpace(p);
		if (!expect(p, '=', "invalid-attribute")) {
			SX_Free(split);
			goto error;
		}
		skipSpace(p);
		if (!attributeValue(p, &value, 1)) {
			SX_Free(split);
			goto error;
		}
		addAttribute(p, split, SX_Strdup(value.s ? value.s : ""), 1);
	}
	empty = peek(p, 0) == '/';
	advance(p, empty ? 2 : 1);
	SX_Free(value.s);
	value.s = NULL;
	if (duplicates(p, 0)) {
		fail(p, "duplicate-attribute");
		goto error;
	}
	declaredAttributes(p, qname);

	if (p->namespaces) {
		split = SX_Strdup(qname);
		if (!resolveNamespaces(p, split, &prefix, &local, &uri, &bindings)) {
			unbind(p, bindings);
			SX_Free(split);
			goto error;
		}
		element = W_NewDomElementNS(local, uri);
		if (prefix)
			element->prefix = SX_Strdup(prefix);
		SX_Free(split);
		for (int i = 0; i < p->attributeCount; i++) {
			TagAttribute *a = &p->attributes[i];

			W_DomAddAttributeNS(element, a->local, a->value, a->uri);
			if (a->prefix)
				element->attributes[element->attributeCount - 1].prefix = SX_Strdup(a->prefix);
		}
	} else {
		element = W_NewDomElement(qname, W_DomNamespaceNone);
		for (int i = 0; i < p->attributeCount; i++)
			W_DomAddAttribute(element, p->attributes[i].name, p->attributes[i].value,
					  W_DomAttributeNoNamespace);
	}
	clearAttributes(p);
	flushText(p);
	W_DomAppend(currentContainer(p), element);
	if (empty) {
		unbind(p, bindings);
		SX_Free(qname);
	} else {
		pushFrame(p, element, qname, bindings);
	}
	return 1;

error:
	SX_Free(value.s);
	SX_Free(qname);
	return 0;
}

/* </name> at the input: the element open closed */
static int endTag(Parser *p)
{
	const char *name;
	size_t n;

	advance(p, 2);
	if (!readName(p, &name, &n))
		return fail(p, "invalid-end-tag");
	if (p->depth <= p->input->depth)
		return fail(p, "unbalanced-entity");
	if (!sameName(name, n, p->frames[p->depth - 1].qname))
		return fail(p, "mismatched-end-tag");
	skipSpace(p);
	if (!expect(p, '>', "invalid-end-tag"))
		return 0;
	flushText(p);
	popFrame(p);
	return 1;
}

/* <![CDATA[...]]> at the input: its text joins the text around it */
static int cdataSection(Parser *p)
{
	const char *s, *end;

	advance(p, strlen("<![CDATA["));
	s = here(p);
	for (end = s;; end++) {
		end = memchr(end, ']', (size_t)(p->input->text + p->input->length - end));
		if (end == NULL || (size_t)(p->input->text + p->input->length - end) < 3) {
			advance(p, left(p));
			return fail(p, "unexpected-end-of-file");
		}
		if (end[1] == ']' && end[2] == '>')
			break;
	}
	append(&p->text, s, (size_t)(end - s));
	advance(p, (size_t)(end - s) + 3);
	return 1;
}

/* &#...; or &name; in content: the character put in the text, or the entity pushed to be parsed as content */
static int reference(Parser *p)
{
	const char *name;
	size_t n;
	unsigned characters[2];
	Entity *e;
	int pre, r;

	if (peek(p, 1) == '#') {
		unsigned c;
		size_t l = charReference(here(p) + 2, left(p) - 2, &c);

		if (l == 0)
			return fail(p, "invalid-character-reference");
		appendCharacter(&p->text, c);
		advance(p, l + 2);
		return 1;
	}
	advance(p, 1);
	if (!readName(p, &name, &n) || peek(p, 0) != ';')
		return fail(p, "invalid-reference");
	advance(p, 1);
	pre = predefinedEntity(name, n);
	if (pre) {
		appendByte(&p->text, (char)pre);
		return 1;
	}
	e = lookupEntity(p, name, n, 0);
	if (e == NULL || (e->outside && p->standalone == W_XMLStandaloneYes)) {
		if (mustBeDeclared(p))
			return fail(p, "undeclared-entity");
		if (htmlEntity(p, name, n, characters)) {
			appendCharacter(&p->text, characters[0]);
			if (characters[1])
				appendCharacter(&p->text, characters[1]);
		} else {
			p->skipped++;
		}
		return 1;
	}
	if (e->notation)
		return fail(p, "unparsed-entity-reference");
	if (e->open)
		return fail(p, "recursive-entity");
	if (p->inputDepth >= MAX_NESTING)
		return fail(p, "nesting-limit");
	if (e->external) {
		r = readExternal(p, e);
		if (r < 0)
			return 0;
		if (r == 0) {
			p->skipped++;
			return 1;
		}
	}
	if (!countExpansion(p, e->length - e->start))
		return 0;
	pushInput(p, e->text, e->length, e->start, e, e->external, e->uri);
	return 1;
}

/* character data up to the next markup or reference: kept in an element, only spaces outside the root */
static int characterData(Parser *p)
{
	const char *s = here(p);
	size_t n = left(p), i;

	for (i = 0; i < n && s[i] != '<' && s[i] != '&'; i++) {
		if (s[i] == ']' && i + 2 < n && s[i + 1] == ']' && s[i + 2] == '>') {
			advance(p, i);
			return fail(p, "cdata-end-in-text");
		}
		if (p->depth == 0 && !isSpace((unsigned char)s[i])) {
			advance(p, i);
			return fail(p, "text-outside-root");
		}
	}
	if (p->depth)
		append(&p->text, s, i);
	advance(p, i);
	return 1;
}

/* the document (2.1): the XML declaration, the prolog, the root element and what follows it */
static int document(Parser *p)
{
	int sawDoctype = 0, sawRoot = 0;

	if (isDeclarationStart(p) && !declaration(p, 0))
		return 0;
	for (;;) {
		int ok;

		if (atEnd(p)) {
			if (p->input != p->document) {
				if (p->depth != p->input->depth)
					return fail(p, "unbalanced-entity");
				popInput(p);
				continue;
			}
			if (p->depth)
				return fail(p, "unexpected-end-of-file");
			if (!sawRoot)
				return fail(p, "missing-root");
			return 1;
		}
		if (peek(p, 0) == '&') {
			if (p->depth == 0)
				return fail(p, "text-outside-root");
			ok = reference(p);
		} else if (peek(p, 0) != '<') {
			ok = characterData(p);
		} else if (lookingAt(p, "</")) {
			if (p->depth == 0)
				return fail(p, "unexpected-end-tag");
			ok = endTag(p);
		} else if (lookingAt(p, "<!--")) {
			ok = comment(p, 1);
		} else if (lookingAt(p, "<?")) {
			ok = processingInstruction(p, 1);
		} else if (lookingAt(p, "<![CDATA[")) {
			if (p->depth == 0)
				return fail(p, "text-outside-root");
			ok = cdataSection(p);
		} else if (lookingAt(p, "<!DOCTYPE")) {
			if (sawDoctype || sawRoot)
				return fail(p, "misplaced-doctype");
			sawDoctype = 1;
			ok = doctype(p);
		} else {
			if (p->depth == 0 && sawRoot)
				return fail(p, "content-after-root");
			sawRoot = 1;
			ok = startTag(p);
		}
		if (!ok)
			return 0;
	}
}

/* ------------------------------------------------------------------ */
/* Parsing                                                            */
/* ------------------------------------------------------------------ */

static void freeEntity(Entity *e)
{
	SX_Free(e->name);
	SX_Free(e->publicId);
	SX_Free(e->systemId);
	SX_Free(e->base);
	SX_Free(e->notation);
	SX_Free(e->text);
	SX_Free(e->uri);
}

static void freeParser(Parser *p)
{
	while (p->input)
		popInput(p);
	while (p->depth)
		popFrame(p);
	SX_Free(p->frames);
	unbind(p, p->bindingCount);
	SX_Free(p->bindings);
	clearAttributes(p);
	SX_Free(p->attributes);
	SX_Free(p->text.s);
	for (int i = 0; i < p->entityCount; i++) {
		freeEntity(p->entities[i]);
		SX_Free(p->entities[i]);
	}
	SX_Free(p->entities);
	freeEntity(&p->externalSubset);
	for (int i = 0; i < p->listCount; i++) {
		AttributeList *list = p->lists[i];

		for (int d = 0; d < list->count; d++) {
			SX_Free(list->definitions[d].name);
			SX_Free(list->definitions[d].value);
		}
		SX_Free(list->definitions);
		SX_Free(list->element);
		SX_Free(list);
	}
	SX_Free(p->lists);
	for (int i = 0; i < p->notationCount; i++)
		SX_Free(p->notationNames[i]);
	SX_Free(p->notationNames);
	SX_FreeStringTable(p->generalEntities);
	SX_FreeStringTable(p->parameterEntities);
	SX_FreeStringTable(p->attributeLists);
	SX_FreeStringTable(p->notations);
}

W_DomNode *W_ParseXML(const unsigned char *bytes, size_t size, const W_XMLParseOptions *options,
		      W_XMLParseResult *result)
{
	static const W_XMLParseOptions none;
	Parser parser, *p = &parser;
	char *text;
	size_t length = 0;
	int ok = 0;

	memset(p, 0, sizeof(Parser));
	p->options = options ? options : &none;
	p->namespaces = !p->options->noNamespaces;
	p->standalone = W_XMLStandaloneNotSaid;
	p->generalEntities = SX_NewStringTable();
	p->parameterEntities = SX_NewStringTable();
	p->attributeLists = SX_NewStringTable();
	p->notations = SX_NewStringTable();
	p->expansionLimit = size > EXPANSION_FLOOR / EXPANSION_FACTOR ? size * EXPANSION_FACTOR : EXPANSION_FLOOR;
	if (p->expansionLimit / EXPANSION_FACTOR < size)
		p->expansionLimit = (size_t)-1;

	text = decodeEntity(p, bytes, size, p->options->transportLabel, NULL, &length, &p->encoding);
	if (text) {
		p->doc = W_NewDomDocument();
		p->doc->xml = 1;
		p->document = pushInput(p, text, length, 0, NULL, 1, p->options->uri);
		ok = document(p);
	}
	freeParser(p);
	SX_Free(text);
	if (!ok) {
		W_FreeDomNode(p->doc);
		p->doc = NULL;
	}
	if (result) {
		result->error = p->error;
		result->line = p->line;
		result->column = p->column;
		result->errorURI = p->errorURI;
		result->encoding = p->encoding;
		result->standalone = p->standalone;
		result->skippedEntities = p->skipped;
	} else {
		SX_Free(p->errorURI);
	}
	return p->doc;
}

void W_FreeXMLParseResult(W_XMLParseResult *result)
{
	if (result) {
		SX_Free(result->errorURI);
		result->errorURI = NULL;
	}
}
