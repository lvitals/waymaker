/*
 * domP.h -- the document tree of the HTML engine (private; dom.c)
 *
 * The nodes the HTML parser makes (htmlparser.c) and what the style and
 * layout will walk: a document, its doctype, elements in the HTML, SVG
 * or MathML namespace with their attributes (some of them in the XLink,
 * XML or XMLNS namespaces), text, comments and processing instructions,
 * and the document fragment that holds a template's contents. Children
 * are a list (first, last, previous, next); text nodes keep their length.
 * Memory is the engine's (webbaseP.h): the C library's, freed with free();
 * running out of it aborts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_DOMP_H
#define WINGS_DOMP_H

#include <stddef.h>

#include <Sextant/SXDOM.h>

typedef enum {
	W_DomDocument,
	W_DomDocumentType,
	W_DomElement,
	W_DomText,
	W_DomComment,
	W_DomProcessingInstruction,
	W_DomDocumentFragment
} W_DomNodeType;

/* the namespaces of the Infra Standard (and XLink, XML, XMLNS for attributes) */
#define W_DOM_HTML_NAMESPACE "http://www.w3.org/1999/xhtml"
#define W_DOM_SVG_NAMESPACE "http://www.w3.org/2000/svg"
#define W_DOM_MATHML_NAMESPACE "http://www.w3.org/1998/Math/MathML"
#define W_DOM_XLINK_NAMESPACE "http://www.w3.org/1999/xlink"
#define W_DOM_XML_NAMESPACE "http://www.w3.org/XML/1998/namespace"
#define W_DOM_XMLNS_NAMESPACE "http://www.w3.org/2000/xmlns/"

typedef enum {
	W_DomNamespaceHTML,
	W_DomNamespaceSVG,
	W_DomNamespaceMathML,
	W_DomNamespaceNone,	/* an element in no namespace (XML) */
	W_DomNamespaceOther	/* any other: the node's namespaceURI */
} W_DomNamespace;

/* the namespace of an attribute: most have none */
typedef enum {
	W_DomAttributeNoNamespace,
	W_DomAttributeXLink,
	W_DomAttributeXML,
	W_DomAttributeXMLNS,
	W_DomAttributeOther	/* any other: the attribute's namespaceURI */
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
	char *namespaceURI;		/* ns W_DomAttributeOther: its namespace */
	char *prefix;			/* as written in XML ("xlink" of xlink:href); NULL: none or not known */
} W_DomAttribute;

typedef struct SXNode {
	W_DomNodeType type;
	W_DomNamespace ns;		/* an element's */
	char *namespaceURI;		/* ns W_DomNamespaceOther: an element's namespace */
	char *prefix;			/* an element's, as written in XML; NULL: none or not known */
	char *name;			/* an element's local name, a doctype's name, a processing instruction's target */
	char *data;			/* a text's, a comment's, a processing instruction's */
	size_t length, capacity;	/* of data */
	char *publicId, *systemId;	/* a doctype's */
	W_DomAttribute *attributes;	/* an element's, in the order given */
	int attributeCount, attributeCapacity;
	struct SXNode *parent, *first, *last, *previous, *next;
	struct SXNode *content;	/* a template element's contents: a document fragment */
	W_DomQuirksMode mode;		/* a document's */
	const char *encoding;		/* a document's character encoding, by the Encoding Standard's name ("ISO-8859-8"), set by
					 * whoever decoded it; NULL: UTF-8. Not owned (a W_Encoding's name) */
	int xml;			/* a document's: an XML document, not an HTML one (what is matched case-insensitively in
					 * HTML is not in it) */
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

/* the value of an attribute in no namespace (NULL: none), by its name */
const char *W_DomAttributeValue(const W_DomNode *element, const char *name);
/* an attribute added; a parser's, so in the order given and without replacing one of the same name */
void W_DomAddAttribute(W_DomNode *element, const char *name, const char *value, W_DomAttributeNamespace ns);

/* the element is an HTML one named so */
int W_DomIsHTML(const W_DomNode *node, const char *name);

/* an element in the namespace of namespaceURI (NULL or "": none) */
W_DomNode *W_NewDomElementNS(const char *name, const char *namespaceURI);
/* an element's namespace, an attribute's: NULL for none */
const char *W_DomNamespaceURI(const W_DomNode *element);
const char *W_DomAttributeNamespaceURI(const W_DomAttribute *attribute);
/* an attribute added in the namespace of namespaceURI (NULL or "": none) */
void W_DomAddAttributeNS(W_DomNode *element, const char *name, const char *value, const char *namespaceURI);
/* the attribute in no namespace named so given value, added when the element has none (DOM's setAttribute) */
void W_DomSetAttribute(W_DomNode *element, const char *name, const char *value);
/* a copy of node, not in any tree; deep: with its descendants (and a template's contents) too */
W_DomNode *W_CloneDomNode(const W_DomNode *node, int deep);

/* the document base URL: its first <base href> resolved against documentURL (NULL: none); a new string (SX_Free), NULL
 * when there is neither */
char *W_DocumentBaseURL(const W_DomNode *document, const char *documentURL);

#endif
