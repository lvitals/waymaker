/*
 * domP.h -- the document tree of the HTML engine (private; dom.c)
 *
 * The nodes the HTML parser makes (htmlparser.c) and what the style and
 * layout will walk: a document, its doctype, elements in the HTML, SVG
 * or MathML namespace with their attributes (some of them in the XLink,
 * XML or XMLNS namespaces), text, comments and processing instructions,
 * and the document fragment that holds a template's contents. Children
 * are a list (first, last, previous, next); text nodes keep their length.
 * Memory is wmalloc's: running out of it ends the program, as everywhere
 * in the toolkit.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_DOMP_H
#define WINGS_DOMP_H

#include <stddef.h>

typedef enum {
	W_DomDocument,
	W_DomDocumentType,
	W_DomElement,
	W_DomText,
	W_DomComment,
	W_DomProcessingInstruction,
	W_DomDocumentFragment
} W_DomNodeType;

typedef enum {
	W_DomNamespaceHTML,
	W_DomNamespaceSVG,
	W_DomNamespaceMathML
} W_DomNamespace;

/* the namespace of an attribute: most have none */
typedef enum {
	W_DomAttributeNoNamespace,
	W_DomAttributeXLink,
	W_DomAttributeXML,
	W_DomAttributeXMLNS
} W_DomAttributeNamespace;

/* a document's mode, by its DOCTYPE (HTML Standard, 13.2.6.4.1) */
typedef enum {
	W_DomNoQuirks,
	W_DomQuirks,
	W_DomLimitedQuirks
} W_DomQuirksMode;

typedef struct {
	char *name;			/* the local name */
	char *value;
	W_DomAttributeNamespace ns;
} W_DomAttribute;

typedef struct W_DomNode {
	W_DomNodeType type;
	W_DomNamespace ns;		/* an element's */
	char *name;			/* an element's local name, a doctype's name, a processing instruction's target */
	char *data;			/* a text's, a comment's, a processing instruction's */
	size_t length, capacity;	/* of data */
	char *publicId, *systemId;	/* a doctype's */
	W_DomAttribute *attributes;	/* an element's, in the order given */
	int attributeCount, attributeCapacity;
	struct W_DomNode *parent, *first, *last, *previous, *next;
	struct W_DomNode *content;	/* a template element's contents: a document fragment */
	W_DomQuirksMode mode;		/* a document's */
} W_DomNode;

W_DomNode *W_NewDomDocument(void);
W_DomNode *W_NewDomFragment(void);
W_DomNode *W_NewDomDoctype(const char *name, const char *publicId, const char *systemId);
/* an element; an HTML template gets its contents fragment */
W_DomNode *W_NewDomElement(const char *name, W_DomNamespace ns);
/* text, comment: data of length bytes */
W_DomNode *W_NewDomText(const char *data, size_t length);
W_DomNode *W_NewDomComment(const char *data, size_t length);
W_DomNode *W_NewDomProcessingInstruction(const char *target, const char *data, size_t length);
/* a node and everything under it freed (taken out of its parent first) */
void W_FreeDomNode(W_DomNode *node);

/* child put into parent before reference (NULL: at the end), taken out of where it was first */
void W_DomInsertBefore(W_DomNode *parent, W_DomNode *child, W_DomNode *reference);
void W_DomAppend(W_DomNode *parent, W_DomNode *child);
/* taken out of its parent, not freed */
void W_DomRemove(W_DomNode *node);
/* the text node's data made longer */
void W_DomAppendData(W_DomNode *text, const char *data, size_t length);

/* an attribute's value (NULL: none), by its name and namespace */
const char *W_DomAttributeValue(const W_DomNode *element, const char *name);
/* an attribute added; a parser's, so in the order given and without replacing one of the same name */
void W_DomAddAttribute(W_DomNode *element, const char *name, const char *value, W_DomAttributeNamespace ns);

/* the element is an HTML one named so */
int W_DomIsHTML(const W_DomNode *node, const char *name);

#endif
