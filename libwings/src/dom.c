/*
 * dom.c -- the document tree of the HTML engine
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "domP.h"
#include "urlP.h"

#include "webbaseP.h"

#include <string.h>

#define TEXT_FIRST_CAPACITY 16
#define ATTRIBUTES_FIRST_CAPACITY 4

static W_DomNode *newNode(W_DomNodeType type)
{
	W_DomNode *n = SX_Alloc(sizeof(W_DomNode));

	n->type = type;
	return n;
}

W_DomNode *W_NewDomDocument(void)
{
	return newNode(W_DomDocument);
}

W_DomNode *W_NewDomFragment(void)
{
	return newNode(W_DomDocumentFragment);
}

W_DomNode *W_NewDomDoctype(const char *name, const char *publicId, const char *systemId)
{
	W_DomNode *n = newNode(W_DomDocumentType);

	n->name = SX_Strdup(name ? name : "");
	n->publicId = SX_Strdup(publicId ? publicId : "");
	n->systemId = SX_Strdup(systemId ? systemId : "");
	return n;
}

W_DomNode *W_NewDomElement(const char *name, W_DomNamespace ns)
{
	W_DomNode *n = newNode(W_DomElement);

	n->name = SX_Strdup(name);
	n->ns = ns;
	if (ns == W_DomNamespaceHTML && strcmp(name, "template") == 0)
		n->content = W_NewDomFragment();
	return n;
}

static void setData(W_DomNode *n, const char *data, size_t length)
{
	n->capacity = length + 1 > TEXT_FIRST_CAPACITY ? length + 1 : TEXT_FIRST_CAPACITY;
	n->data = SX_Alloc(n->capacity);
	memcpy(n->data, data, length);
	n->data[length] = 0;
	n->length = length;
}

W_DomNode *W_NewDomText(const char *data, size_t length)
{
	W_DomNode *n = newNode(W_DomText);

	setData(n, data, length);
	return n;
}

W_DomNode *W_NewDomComment(const char *data, size_t length)
{
	W_DomNode *n = newNode(W_DomComment);

	setData(n, data, length);
	return n;
}

W_DomNode *W_NewDomProcessingInstruction(const char *target, const char *data, size_t length)
{
	W_DomNode *n = newNode(W_DomProcessingInstruction);

	n->name = SX_Strdup(target);
	setData(n, data, length);
	return n;
}

void W_DomRemove(W_DomNode *node)
{
	W_DomNode *p = node->parent;

	if (p == NULL)
		return;
	if (node->previous)
		node->previous->next = node->next;
	else
		p->first = node->next;
	if (node->next)
		node->next->previous = node->previous;
	else
		p->last = node->previous;
	node->parent = node->previous = node->next = NULL;
}

void W_DomInsertBefore(W_DomNode *parent, W_DomNode *child, W_DomNode *reference)
{
	if (reference && reference->parent != parent)
		reference = NULL;
	W_DomRemove(child);
	child->parent = parent;
	child->next = reference;
	child->previous = reference ? reference->previous : parent->last;
	if (child->previous)
		child->previous->next = child;
	else
		parent->first = child;
	if (reference)
		reference->previous = child;
	else
		parent->last = child;
}

void W_DomAppend(W_DomNode *parent, W_DomNode *child)
{
	W_DomInsertBefore(parent, child, NULL);
}

void W_DomAppendData(W_DomNode *text, const char *data, size_t length)
{
	if (text->length + length + 1 > text->capacity) {
		while (text->length + length + 1 > text->capacity)
			text->capacity *= 2;
		text->data = SX_Realloc(text->data, text->capacity);
	}
	memcpy(text->data + text->length, data, length);
	text->length += length;
	text->data[text->length] = 0;
}

void W_FreeDomNode(W_DomNode *node)
{
	W_DomNode *work;

	if (node == NULL)
		return;
	W_DomRemove(node);
	/* without recursion, for trees of any depth: each node's children (and a template's contents) put at the
	 * front of the list still to free, through their next links */
	work = node;
	while (work) {
		W_DomNode *n = work;

		work = n->next;
		if (n->last) {
			n->last->next = work;
			work = n->first;
		}
		if (n->content) {
			n->content->next = work;
			work = n->content;
		}
		for (int i = 0; i < n->attributeCount; i++) {
			SX_Free(n->attributes[i].name);
			SX_Free(n->attributes[i].value);
			SX_Free(n->attributes[i].namespaceURI);
			SX_Free(n->attributes[i].prefix);
		}
		SX_Free(n->attributes);
		SX_Free(n->name);
		SX_Free(n->data);
		SX_Free(n->namespaceURI);
		SX_Free(n->prefix);
		SX_Free(n->publicId);
		SX_Free(n->systemId);
		SX_Free(n);
	}
}

const char *W_DomAttributeValue(const W_DomNode *element, const char *name)
{
	for (int i = 0; i < element->attributeCount; i++)
		if (element->attributes[i].ns == W_DomAttributeNoNamespace && strcmp(element->attributes[i].name, name) == 0)
			return element->attributes[i].value;
	return NULL;
}

void W_DomAddAttribute(W_DomNode *element, const char *name, const char *value, W_DomAttributeNamespace ns)
{
	if (element->attributeCount == element->attributeCapacity) {
		element->attributeCapacity = element->attributeCapacity ? element->attributeCapacity * 2
									 : ATTRIBUTES_FIRST_CAPACITY;
		element->attributes = SX_Realloc(element->attributes,
					       sizeof(W_DomAttribute) * (size_t)element->attributeCapacity);
	}
	element->attributes[element->attributeCount].name = SX_Strdup(name);
	element->attributes[element->attributeCount].value = SX_Strdup(value ? value : "");
	element->attributes[element->attributeCount].ns = ns;
	element->attributes[element->attributeCount].namespaceURI = NULL;
	element->attributes[element->attributeCount].prefix = NULL;
	element->attributeCount++;
}

int W_DomIsHTML(const W_DomNode *node, const char *name)
{
	return node && node->type == W_DomElement && node->ns == W_DomNamespaceHTML && strcmp(node->name, name) == 0;
}

/* the namespaces an element can be in, but the ones without a value of their own */
static const struct {
	const char *uri;
	W_DomNamespace ns;
} elementNamespaces[] = {
	{ W_DOM_HTML_NAMESPACE, W_DomNamespaceHTML },
	{ W_DOM_SVG_NAMESPACE, W_DomNamespaceSVG },
	{ W_DOM_MATHML_NAMESPACE, W_DomNamespaceMathML },
};

static const struct {
	const char *uri;
	W_DomAttributeNamespace ns;
} attributeNamespaces[] = {
	{ W_DOM_XLINK_NAMESPACE, W_DomAttributeXLink },
	{ W_DOM_XML_NAMESPACE, W_DomAttributeXML },
	{ W_DOM_XMLNS_NAMESPACE, W_DomAttributeXMLNS },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

W_DomNode *W_NewDomElementNS(const char *name, const char *namespaceURI)
{
	W_DomNode *n;

	if (namespaceURI == NULL || namespaceURI[0] == 0)
		return W_NewDomElement(name, W_DomNamespaceNone);
	for (size_t i = 0; i < COUNT(elementNamespaces); i++)
		if (strcmp(namespaceURI, elementNamespaces[i].uri) == 0)
			return W_NewDomElement(name, elementNamespaces[i].ns);
	n = W_NewDomElement(name, W_DomNamespaceOther);
	n->namespaceURI = SX_Strdup(namespaceURI);
	return n;
}

const char *W_DomNamespaceURI(const W_DomNode *element)
{
	if (element->ns == W_DomNamespaceOther)
		return element->namespaceURI;
	for (size_t i = 0; i < COUNT(elementNamespaces); i++)
		if (element->ns == elementNamespaces[i].ns)
			return elementNamespaces[i].uri;
	return NULL;
}

const char *W_DomAttributeNamespaceURI(const W_DomAttribute *attribute)
{
	if (attribute->ns == W_DomAttributeOther)
		return attribute->namespaceURI;
	for (size_t i = 0; i < COUNT(attributeNamespaces); i++)
		if (attribute->ns == attributeNamespaces[i].ns)
			return attributeNamespaces[i].uri;
	return NULL;
}

void W_DomAddAttributeNS(W_DomNode *element, const char *name, const char *value, const char *namespaceURI)
{
	if (namespaceURI == NULL || namespaceURI[0] == 0) {
		W_DomAddAttribute(element, name, value, W_DomAttributeNoNamespace);
		return;
	}
	for (size_t i = 0; i < COUNT(attributeNamespaces); i++) {
		if (strcmp(namespaceURI, attributeNamespaces[i].uri) == 0) {
			W_DomAddAttribute(element, name, value, attributeNamespaces[i].ns);
			return;
		}
	}
	W_DomAddAttribute(element, name, value, W_DomAttributeOther);
	element->attributes[element->attributeCount - 1].namespaceURI = SX_Strdup(namespaceURI);
}

void W_DomSetAttribute(W_DomNode *element, const char *name, const char *value)
{
	for (int i = 0; i < element->attributeCount; i++) {
		W_DomAttribute *a = &element->attributes[i];

		if (a->ns == W_DomAttributeNoNamespace && strcmp(a->name, name) == 0) {
			SX_Free(a->value);
			a->value = SX_Strdup(value ? value : "");
			return;
		}
	}
	W_DomAddAttribute(element, name, value, W_DomAttributeNoNamespace);
}

/* node alone: its name, data, attributes, namespace; no children, no parent */
static W_DomNode *cloneOne(const W_DomNode *node)
{
	W_DomNode *n = newNode(node->type);

	n->ns = node->ns;
	n->namespaceURI = node->namespaceURI ? SX_Strdup(node->namespaceURI) : NULL;
	n->prefix = node->prefix ? SX_Strdup(node->prefix) : NULL;
	n->name = node->name ? SX_Strdup(node->name) : NULL;
	if (node->data)
		setData(n, node->data, node->length);
	n->publicId = node->publicId ? SX_Strdup(node->publicId) : NULL;
	n->systemId = node->systemId ? SX_Strdup(node->systemId) : NULL;
	n->mode = node->mode;
	n->xml = node->xml;
	n->encoding = node->encoding;
	for (int i = 0; i < node->attributeCount; i++) {
		const W_DomAttribute *a = &node->attributes[i];

		W_DomAddAttribute(n, a->name, a->value, a->ns);
		if (a->namespaceURI)
			n->attributes[i].namespaceURI = SX_Strdup(a->namespaceURI);
		if (a->prefix)
			n->attributes[i].prefix = SX_Strdup(a->prefix);
	}
	return n;
}

/* the nodes a deep copy has still to make, and where their copies go */
typedef struct {
	const W_DomNode *from;
	W_DomNode *to;			/* the copy of from's parent, or of the template whose contents from is */
	int contents;			/* from is a template's contents */
} PendingCopy;

typedef struct {
	PendingCopy *items;
	int count, capacity;
} CopyStack;

static void pushCopy(CopyStack *s, const W_DomNode *from, W_DomNode *to, int contents)
{
	if (s->count == s->capacity) {
		s->capacity = s->capacity ? s->capacity * 2 : ATTRIBUTES_FIRST_CAPACITY;
		s->items = SX_Realloc(s->items, sizeof(PendingCopy) * (size_t)s->capacity);
	}
	s->items[s->count++] = (PendingCopy){ from, to, contents };
}

/* from's contents and children to copy into to; the children pushed last first, so the first is copied first */
static void pushChildren(CopyStack *s, const W_DomNode *from, W_DomNode *to)
{
	if (from->content)
		pushCopy(s, from->content, to, 1);
	for (const W_DomNode *c = from->last; c; c = c->previous)
		pushCopy(s, c, to, 0);
}

W_DomNode *W_CloneDomNode(const W_DomNode *node, int deep)
{
	W_DomNode *root = cloneOne(node);
	CopyStack stack = { 0 };

	if (W_DomIsHTML(root, "template"))
		root->content = W_NewDomFragment();
	if (!deep)
		return root;
	/* without recursion, for trees of any depth */
	pushChildren(&stack, node, root);
	while (stack.count) {
		PendingCopy p = stack.items[--stack.count];
		W_DomNode *copy = cloneOne(p.from);

		if (W_DomIsHTML(copy, "template"))
			copy->content = W_NewDomFragment();
		if (p.contents) {
			W_FreeDomNode(p.to->content);
			p.to->content = copy;
		} else {
			W_DomAppend(p.to, copy);
		}
		pushChildren(&stack, p.from, copy);
	}
	SX_Free(stack.items);
	return root;
}

/*
 * The document base URL (HTML Standard, 2.4.1): the first base element
 * with an href, in tree order, that href resolved against the document's
 * own URL; the document's URL when it has none. A new string (SX_Free),
 * NULL when there is neither.
 */
char *W_DocumentBaseURL(const W_DomNode *document, const char *documentURL)
{
	for (const W_DomNode *n = document; n;) {
		if (n->type == W_DomElement && W_DomIsHTML(n, "base") && W_DomAttributeValue(n, "href"))
			return W_ResolveURL(documentURL, W_DomAttributeValue(n, "href"));
		if (n->first) {
			n = n->first;
			continue;
		}
		while (n && n != document && !n->next)
			n = n->parent;
		if (n == NULL || n == document)
			break;
		n = n->next;
	}
	return documentURL ? SX_Strdup(documentURL) : NULL;
}
