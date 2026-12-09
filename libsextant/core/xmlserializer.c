/*
 * xmlserializer.c -- a tree written back as XML (xmlserializerP.h)
 *
 * The XML serialization of DOM Parsing and Serialization (3.2.1), the
 * "require well-formed" flag off: elements with the prefixes they were
 * read with, namespace declarations kept where the tree has them, left
 * out where they say again what is already in scope, and added where an
 * element or attribute is in a namespace no declaration in scope gives
 * (a default one for an element without a prefix, a prefix "ns1", "ns2"...
 * made for an attribute). Attribute values escape tab, line feed and
 * carriage return as character references, which a reader would
 * otherwise turn into spaces, besides the characters the standard
 * escapes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xmlserializerP.h"

#include "webbaseP.h"

#include <stdio.h>
#include <string.h>

/* the void elements of HTML (HTML Standard, 13.1.2): written as <br /> when empty */
static const char *const voidElements[] = {
	"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img", "input", "keygen",
	"link", "meta", "param", "source", "track", "wbr"
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* the prefix made for an attribute's namespace no declaration gives: "ns" and a number */
#define GENERATED_PREFIX "ns"

typedef struct {
	char *s;
	size_t n, capacity;
} Out;

static void put(Out *o, const char *s, size_t n)
{
	if (o->n + n + 1 > o->capacity) {
		while (o->n + n + 1 > o->capacity)
			o->capacity = o->capacity ? o->capacity * 2 : 256;
		o->s = SX_Realloc(o->s, o->capacity);
	}
	memcpy(o->s + o->n, s, n);
	o->n += n;
	o->s[o->n] = 0;
}

static void puts_(Out *o, const char *s)
{
	put(o, s, strlen(s));
}

/* text: & < > escaped; in an attribute value " and the white space a reader would normalize too */
static void escaped(Out *o, const char *s, size_t n, int attribute)
{
	size_t start = 0;

	for (size_t i = 0; i < n; i++) {
		const char *with = NULL;

		switch (s[i]) {
		case '&':
			with = "&amp;";
			break;
		case '<':
			with = "&lt;";
			break;
		case '>':
			with = "&gt;";
			break;
		case '"':
			with = attribute ? "&quot;" : NULL;
			break;
		case '\t':
			with = attribute ? "&#9;" : NULL;
			break;
		case '\n':
			with = attribute ? "&#10;" : NULL;
			break;
		case '\r':
			with = attribute ? "&#13;" : NULL;
			break;
		default:
			break;
		}
		if (with) {
			put(o, s + start, i - start);
			puts_(o, with);
			start = i + 1;
		}
	}
	put(o, s + start, n - start);
}

/* ---- the namespace prefix map (3.2.1.1): namespaces and the prefixes that stand for them ---- */

typedef struct {
	const char *ns;			/* NULL: no namespace */
	const char *prefix;
} Binding;

typedef struct {
	Binding *bindings;
	int count;
} PrefixMap;

static int sameNamespace(const char *a, const char *b)
{
	if (a == NULL || b == NULL)
		return a == b;
	return strcmp(a, b) == 0;
}

static PrefixMap copyMap(const PrefixMap *map)
{
	PrefixMap copy;

	copy.count = map->count;
	copy.bindings = SX_Alloc(sizeof(Binding) * (size_t)(map->count + 1));
	memcpy(copy.bindings, map->bindings, sizeof(Binding) * (size_t)map->count);
	return copy;
}

static void bind(PrefixMap *map, const char *ns, const char *prefix)
{
	map->bindings = SX_Realloc(map->bindings, sizeof(Binding) * (size_t)(map->count + 1));
	map->bindings[map->count].ns = ns;
	map->bindings[map->count].prefix = prefix;
	map->count++;
}

static int hasBinding(const PrefixMap *map, const char *ns, const char *prefix)
{
	for (int i = 0; i < map->count; i++)
		if (sameNamespace(map->bindings[i].ns, ns) && strcmp(map->bindings[i].prefix, prefix) == 0)
			return 1;
	return 0;
}

/* a prefix bound to ns: preferred when it is one, else the last bound; NULL when none is (3.2.1.1.2) */
static const char *preferredPrefix(const PrefixMap *map, const char *ns, const char *preferred)
{
	const char *candidate = NULL;

	for (int i = 0; i < map->count; i++) {
		if (!sameNamespace(map->bindings[i].ns, ns))
			continue;
		if (preferred && strcmp(map->bindings[i].prefix, preferred) == 0)
			return preferred;
		candidate = map->bindings[i].prefix;
	}
	return candidate;
}

/* a, b and c (NULL: none) joined in a new string */
static char *joined(const char *a, const char *b, const char *c)
{
	size_t la = strlen(a), lb = b ? strlen(b) : 0, lc = c ? strlen(c) : 0;
	char *s = SX_Alloc(la + lb + lc + 1);

	memcpy(s, a, la);
	if (b)
		memcpy(s + la, b, lb);
	if (c)
		memcpy(s + la + lb, c, lc);
	return s;
}

/* the prefixes made while writing: owned here, freed at the end */
typedef struct {
	int index;			/* the number of the next one */
	char **made;
	int count;
} Generated;

static const char *generatePrefix(PrefixMap *map, const char *ns, Generated *g)
{
	char number[sizeof(int) * 3 + 1];
	char *prefix;

	snprintf(number, sizeof(number), "%d", ++g->index);
	prefix = joined(GENERATED_PREFIX, number, NULL);

	g->made = SX_Realloc(g->made, sizeof(char *) * (size_t)(g->count + 1));
	g->made[g->count++] = prefix;
	bind(map, ns, prefix);
	return prefix;
}

/* ---- serializing ---- */

static void serialize(Out *o, const W_DomNode *node, const char *contextNs, const PrefixMap *map, Generated *g);

static void children(Out *o, const W_DomNode *parent, const char *contextNs, const PrefixMap *map, Generated *g)
{
	for (const W_DomNode *c = parent->first; c; c = c->next)
		serialize(o, c, contextNs, map, g);
}

/*
 * The namespace declarations among an element's attributes recorded
 * (3.2.1.2): the prefixes it declares into map and local (those not
 * already in scope); its default namespace declaration's value returned
 * ("" for xmlns=""), NULL when it has none.
 */
static const char *recordNamespaces(const W_DomNode *e, PrefixMap *map, PrefixMap *local)
{
	const char *defaultNs = NULL;

	for (int i = 0; i < e->attributeCount; i++) {
		const W_DomAttribute *a = &e->attributes[i];

		if (a->ns != W_DomAttributeXMLNS)
			continue;
		if (a->prefix == NULL) {
			defaultNs = a->value;
			continue;
		}
		if (strcmp(a->value, W_DOM_XML_NAMESPACE) == 0)
			continue;
		if (hasBinding(map, a->value[0] ? a->value : NULL, a->name))
			continue;
		bind(map, a->value[0] ? a->value : NULL, a->name);
		bind(local, a->value[0] ? a->value : NULL, a->name);
	}
	return defaultNs;
}

/* the namespace a prefix was declared for on this element; NULL (with *found 0) when it declares none so */
static const char *localNamespace(const PrefixMap *local, const char *prefix, int *found)
{
	for (int i = 0; i < local->count; i++)
		if (strcmp(local->bindings[i].prefix, prefix) == 0) {
			*found = 1;
			return local->bindings[i].ns;
		}
	*found = 0;
	return NULL;
}

static void attributes(Out *o, const W_DomNode *e, PrefixMap *map, const PrefixMap *local, Generated *g,
		       int ignoreDefaultDeclaration)
{
	for (int i = 0; i < e->attributeCount; i++) {
		const W_DomAttribute *a = &e->attributes[i];
		const char *ns = W_DomAttributeNamespaceURI(a), *prefix = NULL;

		if (a->ns == W_DomAttributeXMLNS) {
			int declared;
			const char *was;

			if (strcmp(a->value, W_DOM_XML_NAMESPACE) == 0)
				continue;
			if (a->prefix == NULL && ignoreDefaultDeclaration)
				continue;
			if (a->prefix) {
				was = localNamespace(local, a->name, &declared);
				/* said again what is in scope: not written */
				if (!declared || !sameNamespace(was, a->value[0] ? a->value : NULL))
					continue;
				prefix = "xmlns";
			}
		} else if (ns) {
			prefix = preferredPrefix(map, ns, a->prefix);
			if (prefix == NULL) {
				prefix = generatePrefix(map, ns, g);
				puts_(o, " xmlns:");
				puts_(o, prefix);
				puts_(o, "=\"");
				escaped(o, ns, strlen(ns), 1);
				puts_(o, "\"");
			}
		}
		puts_(o, " ");
		if (prefix) {
			puts_(o, prefix);
			puts_(o, ":");
		}
		puts_(o, a->name);
		puts_(o, "=\"");
		escaped(o, a->value, strlen(a->value), 1);
		puts_(o, "\"");
	}
}

static int isVoid(const char *name)
{
	for (size_t i = 0; i < COUNT(voidElements); i++)
		if (strcmp(voidElements[i], name) == 0)
			return 1;
	return 0;
}

static void element(Out *o, const W_DomNode *e, const char *contextNs, const PrefixMap *inherited, Generated *g)
{
	PrefixMap map = copyMap(inherited), local = { NULL, 0 };
	const char *defaultNs = recordNamespaces(e, &map, &local);
	const char *inheritedNs = contextNs, *ns = W_DomNamespaceURI(e);
	char *qualified = NULL;
	int ignoreDefaultDeclaration = 0;
	const char *declare = NULL;	/* a default namespace declaration written here */

	if (sameNamespace(inheritedNs, ns)) {
		if (defaultNs)
			ignoreDefaultDeclaration = 1;
		qualified = ns && strcmp(ns, W_DOM_XML_NAMESPACE) == 0 ? joined("xml:", e->name, NULL)
									  : SX_Strdup(e->name);
	} else {
		const char *candidate = preferredPrefix(&map, ns, e->prefix);
		int declared;

		if (candidate) {
			qualified = joined(candidate, ":", e->name);
			if (defaultNs && strcmp(defaultNs, W_DOM_XML_NAMESPACE) != 0)
				inheritedNs = defaultNs[0] ? defaultNs : NULL;
		} else if (e->prefix) {
			const char *prefix = e->prefix;

			localNamespace(&local, prefix, &declared);
			if (declared)
				prefix = generatePrefix(&map, ns, g);
			else
				bind(&map, ns, prefix);
			qualified = joined(prefix, ":", e->name);
			puts_(o, "<");
			puts_(o, qualified);
			puts_(o, " xmlns:");
			puts_(o, prefix);
			puts_(o, "=\"");
			escaped(o, ns ? ns : "", ns ? strlen(ns) : 0, 1);
			puts_(o, "\"");
			if (defaultNs)
				inheritedNs = defaultNs[0] ? defaultNs : NULL;
			goto written;
		} else if (defaultNs == NULL || !sameNamespace(defaultNs[0] ? defaultNs : NULL, ns)) {
			ignoreDefaultDeclaration = 1;
			qualified = SX_Strdup(e->name);
			inheritedNs = ns;
			declare = ns ? ns : "";
		} else {
			qualified = SX_Strdup(e->name);
			inheritedNs = ns;
		}
	}
	puts_(o, "<");
	puts_(o, qualified);
	if (declare) {
		puts_(o, " xmlns=\"");
		escaped(o, declare, strlen(declare), 1);
		puts_(o, "\"");
	}
written:
	attributes(o, e, &map, &local, g, ignoreDefaultDeclaration);
	if (e->first == NULL && (e->type != W_DomElement || e->content == NULL || e->content->first == NULL)) {
		if (e->ns == W_DomNamespaceHTML && isVoid(e->name)) {
			puts_(o, " />");
			goto done;
		}
		if (e->ns != W_DomNamespaceHTML) {
			puts_(o, "/>");
			goto done;
		}
	}
	puts_(o, ">");
	if (e->ns == W_DomNamespaceHTML && strcmp(e->name, "template") == 0 && e->content)
		children(o, e->content, inheritedNs, &map, g);
	else
		children(o, e, inheritedNs, &map, g);
	puts_(o, "</");
	puts_(o, qualified);
	puts_(o, ">");
done:
	SX_Free(qualified);
	SX_Free(map.bindings);
	SX_Free(local.bindings);
}

static void serialize(Out *o, const W_DomNode *node, const char *contextNs, const PrefixMap *map, Generated *g)
{
	switch (node->type) {
	case W_DomElement:
		element(o, node, contextNs, map, g);
		break;
	case W_DomDocument:
	case W_DomDocumentFragment:
		children(o, node, contextNs, map, g);
		break;
	case W_DomText:
		escaped(o, node->data ? node->data : "", node->length, 0);
		break;
	case W_DomComment:
		puts_(o, "<!--");
		put(o, node->data ? node->data : "", node->length);
		puts_(o, "-->");
		break;
	case W_DomProcessingInstruction:
		puts_(o, "<?");
		puts_(o, node->name);
		if (node->length > 0) {
			puts_(o, " ");
			put(o, node->data, node->length);
		}
		puts_(o, "?>");
		break;
	case W_DomDocumentType:
		puts_(o, "<!DOCTYPE ");
		puts_(o, node->name ? node->name : "");
		if (node->publicId) {
			puts_(o, " PUBLIC \"");
			puts_(o, node->publicId);
			puts_(o, "\"");
		} else if (node->systemId) {
			puts_(o, " SYSTEM");
		}
		if (node->systemId) {
			puts_(o, " \"");
			puts_(o, node->systemId);
			puts_(o, "\"");
		}
		puts_(o, ">");
		break;
	}
}

char *W_SerializeXML(const W_DomNode *node, size_t *length)
{
	Out o = { NULL, 0, 0 };
	Binding xml = { W_DOM_XML_NAMESPACE, "xml" };
	PrefixMap map = { &xml, 1 };
	Generated g = { 0, NULL, 0 };

	put(&o, "", 0);
	serialize(&o, node, NULL, &map, &g);
	for (int i = 0; i < g.count; i++)
		SX_Free(g.made[i]);
	SX_Free(g.made);
	if (length)
		*length = o.n;
	return o.s;
}
