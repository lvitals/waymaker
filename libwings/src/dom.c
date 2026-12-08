/*
 * dom.c -- the document tree of the HTML engine
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "domP.h"

#include <WINGs/WUtil.h>

#include <string.h>

#define TEXT_FIRST_CAPACITY 16
#define ATTRIBUTES_FIRST_CAPACITY 4

static W_DomNode *newNode(W_DomNodeType type)
{
	W_DomNode *n = wmalloc(sizeof(W_DomNode));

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

	n->name = wstrdup(name ? name : "");
	n->publicId = wstrdup(publicId ? publicId : "");
	n->systemId = wstrdup(systemId ? systemId : "");
	return n;
}

W_DomNode *W_NewDomElement(const char *name, W_DomNamespace ns)
{
	W_DomNode *n = newNode(W_DomElement);

	n->name = wstrdup(name);
	n->ns = ns;
	if (ns == W_DomNamespaceHTML && strcmp(name, "template") == 0)
		n->content = W_NewDomFragment();
	return n;
}

static void setData(W_DomNode *n, const char *data, size_t length)
{
	n->capacity = length + 1 > TEXT_FIRST_CAPACITY ? length + 1 : TEXT_FIRST_CAPACITY;
	n->data = wmalloc(n->capacity);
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

	n->name = wstrdup(target);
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
		text->data = wrealloc(text->data, text->capacity);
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
			wfree(n->attributes[i].name);
			wfree(n->attributes[i].value);
		}
		wfree(n->attributes);
		wfree(n->name);
		wfree(n->data);
		wfree(n->publicId);
		wfree(n->systemId);
		wfree(n);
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
		element->attributes = wrealloc(element->attributes,
					       sizeof(W_DomAttribute) * (size_t)element->attributeCapacity);
	}
	element->attributes[element->attributeCount].name = wstrdup(name);
	element->attributes[element->attributeCount].value = wstrdup(value ? value : "");
	element->attributes[element->attributeCount].ns = ns;
	element->attributeCount++;
}

int W_DomIsHTML(const W_DomNode *node, const char *name)
{
	return node && node->type == W_DomElement && node->ns == W_DomNamespaceHTML && strcmp(node->name, name) == 0;
}
