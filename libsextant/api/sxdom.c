/*
 * sxdom.c -- the documents of Sextant's API (SXDOM.h) on the parsers and the tree of the core
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXDOM.h>

#include "cssselectorP.h"
#include "domP.h"
#include "encodingP.h"
#include "htmlP.h"
#include "urlP.h"
#include "webbaseP.h"
#include "xmlparserP.h"
#include "xmlserializerP.h"

#include <string.h>

/* ---- Reading ---- */

SXNode *SXParseHTML(const char *text, size_t length, int scripting)
{
	return W_ParseHTML(text, length, scripting);
}

SXNode *SXParseHTMLBytes(const unsigned char *bytes, size_t size, const char *transportLabel, int scripting)
{
	const W_Encoding *encoding = W_SniffHTMLEncoding(bytes, size, transportLabel, NULL);
	size_t bom = 0, length;
	const W_Encoding *marked = W_EncodingFromBOM(bytes, size, &bom);
	char *text;
	W_DomNode *document;

	/* the byte order mark is not text */
	if (marked != encoding)
		bom = 0;
	text = W_DecodeText(encoding, bytes + bom, size - bom, &length);
	if (text == NULL)
		return NULL;
	document = W_ParseHTML(text, length, scripting);
	SX_Free(text);
	if (document)
		document->encoding = encoding->name;
	return document;
}

SXNode *SXParseXML(const unsigned char *bytes, size_t size, const char *url, const char *transportLabel,
		   SXXMLError *error)
{
	W_XMLParseOptions options;
	W_XMLParseResult result;
	W_DomNode *document;

	memset(&options, 0, sizeof(options));
	options.uri = url;
	options.transportLabel = transportLabel;
	document = W_ParseXML(bytes, size, &options, &result);
	if (error) {
		error->code = result.error;
		error->line = result.error ? result.line : 0;
		error->column = result.error ? result.column : 0;
	}
	W_FreeXMLParseResult(&result);
	if (document && result.encoding)
		document->encoding = result.encoding->name;
	return document;
}

void SXFreeNode(SXNode *node)
{
	W_FreeDomNode(node);
}

/* ---- Walking ---- */

SXNodeType SXGetNodeType(const SXNode *node)
{
	switch (node->type) {
	case W_DomDocument:
		return SXNodeDocument;
	case W_DomDocumentType:
		return SXNodeDocumentType;
	case W_DomElement:
		return SXNodeElement;
	case W_DomText:
		return SXNodeText;
	case W_DomComment:
		return SXNodeComment;
	case W_DomProcessingInstruction:
		return SXNodeProcessingInstruction;
	case W_DomDocumentFragment:
		break;
	}
	return SXNodeDocumentFragment;
}

SXNode *SXNodeParent(const SXNode *node)
{
	return node->parent;
}

SXNode *SXNodeFirstChild(const SXNode *node)
{
	return node->first;
}

SXNode *SXNodeLastChild(const SXNode *node)
{
	return node->last;
}

SXNode *SXNodePreviousSibling(const SXNode *node)
{
	return node->previous;
}

SXNode *SXNodeNextSibling(const SXNode *node)
{
	return node->next;
}

SXNode *SXNodeFollowing(const SXNode *node, const SXNode *root)
{
	if (node->first)
		return node->first;
	for (; node && node != root; node = node->parent)
		if (node->next)
			return node->next;
	return NULL;
}

SXNode *SXNodeOwnerDocument(const SXNode *node)
{
	while (node->parent)
		node = node->parent;
	return node->type == W_DomDocument ? (SXNode *)node : NULL;
}

const char *SXNodeName(const SXNode *node)
{
	switch (node->type) {
	case W_DomElement:
	case W_DomDocumentType:
	case W_DomProcessingInstruction:
		return node->name;
	default:
		return NULL;
	}
}

const char *SXNodeNamespace(const SXNode *node)
{
	return node->type == W_DomElement ? W_DomNamespaceURI(node) : NULL;
}

const char *SXNodeData(const SXNode *node, size_t *length)
{
	switch (node->type) {
	case W_DomText:
	case W_DomComment:
	case W_DomProcessingInstruction:
		if (length)
			*length = node->length;
		return node->data ? node->data : "";
	default:
		if (length)
			*length = 0;
		return NULL;
	}
}

char *SXNodeTextContent(const SXNode *node)
{
	size_t length = 0, at = 0;
	char *text;

	if (node->type != W_DomElement && node->type != W_DomDocument && node->type != W_DomDocumentFragment)
		return SX_Strndup(node->data ? node->data : "", node->length);
	for (const W_DomNode *n = node->first; n; n = SXNodeFollowing(n, node))
		if (n->type == W_DomText)
			length += n->length;
	text = SX_Alloc(length + 1);
	for (const W_DomNode *n = node->first; n; n = SXNodeFollowing(n, node))
		if (n->type == W_DomText && n->length > 0) {
			memcpy(text + at, n->data, n->length);
			at += n->length;
		}
	text[at] = 0;
	return text;
}

SXNode *SXTemplateContent(const SXNode *element)
{
	return element->type == W_DomElement ? element->content : NULL;
}

const char *SXElementAttribute(const SXNode *element, const char *name)
{
	return element->type == W_DomElement ? W_DomAttributeValue(element, name) : NULL;
}

int SXElementAttributeCount(const SXNode *element)
{
	return element->type == W_DomElement ? element->attributeCount : 0;
}

int SXElementAttributeAt(const SXNode *element, int index, const char **name, const char **value,
			 const char **namespaceURI)
{
	const W_DomAttribute *a;

	if (element->type != W_DomElement || index < 0 || index >= element->attributeCount)
		return 0;
	a = &element->attributes[index];
	if (name)
		*name = a->name;
	if (value)
		*value = a->value;
	if (namespaceURI)
		*namespaceURI = W_DomAttributeNamespaceURI(a);
	return 1;
}

int SXElementIsHTML(const SXNode *element, const char *name)
{
	return W_DomIsHTML(element, name);
}

SXNode *SXDocumentElement(const SXNode *document)
{
	for (W_DomNode *n = document->first; n; n = n->next)
		if (n->type == W_DomElement)
			return n;
	return NULL;
}

SXNode *SXGetElementById(const SXNode *root, const char *id)
{
	for (const W_DomNode *n = root->first; n; n = SXNodeFollowing(n, root)) {
		const char *value = n->type == W_DomElement ? W_DomAttributeValue(n, "id") : NULL;

		if (value && strcmp(value, id) == 0)
			return (SXNode *)n;
	}
	return NULL;
}

SXNode *SXQuerySelector(const SXNode *root, const char *selectors)
{
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selectors, NULL);
	W_CSSMatchContext context;
	W_DomNode *found;

	if (list == NULL)
		return NULL;
	W_InitCSSMatchContext(&context, root);
	found = W_CSSQuerySelector(root, list, &context);
	W_FreeCSSSelectorList(list);
	return found;
}

int SXQuerySelectorAll(const SXNode *root, const char *selectors, SXNode ***elements)
{
	W_CSSSelectorList *list = W_ParseCSSSelectorText(selectors, NULL);
	W_CSSMatchContext context;
	int count = 0;

	*elements = NULL;
	if (list == NULL)
		return 0;
	W_InitCSSMatchContext(&context, root);
	W_CSSQuerySelectorAll(root, list, &context, elements, &count);
	W_FreeCSSSelectorList(list);
	return count;
}

int SXDocumentIsXML(const SXNode *document)
{
	return document->xml;
}

int SXDocumentIsQuirks(const SXNode *document)
{
	return document->mode == W_DomQuirks;
}

const char *SXDocumentEncoding(const SXNode *document)
{
	return document->encoding ? document->encoding : W_EncodingUTF8()->name;
}

unsigned char *SXEncodeText(const char *label, const char *text, size_t length, size_t *size)
{
	const W_Encoding *encoding = label ? W_EncodingForLabel(label, strlen(label)) : NULL;

	return W_EncodeText(encoding ? encoding : W_EncodingUTF8(), text, length, size);
}

char *SXDocumentBaseURL(const SXNode *document, const char *url)
{
	return W_DocumentBaseURL(document, url);
}

char *SXResolveURL(const char *base, const char *reference)
{
	return reference ? W_ResolveURL(base, reference) : NULL;
}

/* ---- Building ---- */

SXNode *SXNewDocument(int xml)
{
	W_DomNode *document = W_NewDomDocument();

	document->xml = xml != 0;
	return document;
}

SXNode *SXNewElement(const char *name, const char *namespaceURI)
{
	return W_NewDomElementNS(name, namespaceURI);
}

SXNode *SXNewText(const char *data, size_t length)
{
	return W_NewDomText(data, length);
}

SXNode *SXNewComment(const char *data, size_t length)
{
	return W_NewDomComment(data, length);
}

SXNode *SXCloneNode(const SXNode *node, int deep)
{
	return W_CloneDomNode(node, deep);
}

void SXInsertBefore(SXNode *parent, SXNode *child, SXNode *reference)
{
	W_DomInsertBefore(parent, child, reference);
}

void SXAppendChild(SXNode *parent, SXNode *child)
{
	W_DomAppend(parent, child);
}

void SXRemoveNode(SXNode *node)
{
	W_DomRemove(node);
}

void SXSetAttribute(SXNode *element, const char *name, const char *value)
{
	W_DomSetAttribute(element, name, value);
}

void SXAppendData(SXNode *text, const char *data, size_t length)
{
	W_DomAppendData(text, data, length);
}

void SXSetAttributeNS(SXNode *element, const char *namespaceURI, const char *qualifiedName, const char *value)
{
	const char *colon = strchr(qualifiedName, ':');
	const char *local = colon ? colon + 1 : qualifiedName;
	char *prefix = colon ? SX_Strndup(qualifiedName, (size_t)(colon - qualifiedName)) : NULL;
	const char *ns = namespaceURI && namespaceURI[0] ? namespaceURI : NULL;
	W_DomAttribute *a = NULL;

	for (int i = 0; i < element->attributeCount && a == NULL; i++) {
		W_DomAttribute *at = &element->attributes[i];
		const char *atNs = W_DomAttributeNamespaceURI(at);

		if (strcmp(at->name, local) == 0 && (atNs == NULL ? ns == NULL : ns && strcmp(atNs, ns) == 0))
			a = at;
	}
	if (a) {
		SX_Free(a->value);
		a->value = SX_Strdup(value ? value : "");
	} else {
		W_DomAddAttributeNS(element, local, value ? value : "", ns);
		a = &element->attributes[element->attributeCount - 1];
	}
	SX_Free(a->prefix);
	a->prefix = prefix;
}

char *SXSerializeXML(const SXNode *node, size_t *length)
{
	return W_SerializeXML(node, length);
}
