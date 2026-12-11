/*
 * SXDOM.h -- Sextant's documents: HTML and XML read into a tree, the tree walked and built
 *
 * HTML is read as the HTML Standard says (13.2: encoding sniffing,
 * tokenization, tree construction, errors recovered as browsers do);
 * XML as XML 1.0 and Namespaces in XML say, its fatal errors reported.
 * Either gives a tree of nodes (DOM Standard, 4): a document, its
 * doctype, elements with their attributes, text, comments, processing
 * instructions, the fragment that holds a template's contents. The
 * style (SXStyle.h) and the layout (SXLayout.h) read the same tree.
 *
 * A node belongs to the tree it is in: freeing the document frees every
 * node under it. Strings the engine returns as new are the C library's
 * (free them with free()); the others belong to the node and live as
 * long as it does. Running out of memory aborts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXDOM_H
#define SEXTANT_SXDOM_H

#include <stddef.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

typedef struct SXNode SXNode;

typedef enum {
	SXNodeDocument,
	SXNodeDocumentType,
	SXNodeElement,
	SXNodeText,
	SXNodeComment,
	SXNodeProcessingInstruction,
	SXNodeDocumentFragment
} SXNodeType;

/* the namespaces of the Infra Standard */
#define SX_HTML_NAMESPACE "http://www.w3.org/1999/xhtml"
#define SX_SVG_NAMESPACE "http://www.w3.org/2000/svg"
#define SX_MATHML_NAMESPACE "http://www.w3.org/1998/Math/MathML"

/* ---- Reading ---- */

/*
 * An HTML document from text in UTF-8 (length bytes; it may hold U+0000).
 * scripting: parsed as when scripts run (<noscript> then holds raw
 * text, as the standard's scripting flag says). NULL only when the
 * tokenizer cannot go on, which well-formed or not no text makes it do.
 */
SXNode *SXParseHTML(const char *text, size_t length, int scripting);
/*
 * An HTML document from its bytes, decoded first by the encoding the
 * standard sniffs (13.2.3.2): a byte order mark, else transportLabel
 * (HTTP's charset, a container's; NULL: none), else a <meta> among the
 * first bytes, else windows-1252. SXDocumentEncoding tells which. NULL
 * when that encoding is one the engine does not decode yet.
 */
SXNode *SXParseHTMLBytes(const unsigned char *bytes, size_t size, const char *transportLabel, int scripting);

/* where an XML document is not well-formed (what SXParseXML reports) */
typedef struct {
	const char *code;	/* the fatal error's code ("undeclared-entity"...), a constant; NULL when none */
	int line, column;	/* where it was found: 1 based, columns in characters */
} SXXMLError;

/*
 * An XML document from its bytes: their encoding by the byte order mark,
 * transportLabel (NULL: none) or the declaration; url the document's
 * address (NULL: none), what its relative references resolve against.
 * Only the internal subset is read: no external entity is loaded. NULL
 * when the document is not well-formed (error may be NULL; else filled).
 */
SXNode *SXParseXML(const unsigned char *bytes, size_t size, const char *url, const char *transportLabel,
		   SXXMLError *error);

/* a node and every node under it freed; taken out of its parent first */
void SXFreeNode(SXNode *node);

/* ---- Walking ---- */

SXNodeType SXGetNodeType(const SXNode *node);
/* the relatives of a node; NULL when it has none there */
SXNode *SXNodeParent(const SXNode *node);
SXNode *SXNodeFirstChild(const SXNode *node);
SXNode *SXNodeLastChild(const SXNode *node);
SXNode *SXNodePreviousSibling(const SXNode *node);
SXNode *SXNodeNextSibling(const SXNode *node);
/* the next node in tree order under root (preorder, depth first); NULL after the last */
SXNode *SXNodeFollowing(const SXNode *node, const SXNode *root);
/* the document the node is in; NULL when it is in none (a node made and not put in one) */
SXNode *SXNodeOwnerDocument(const SXNode *node);

/* an element's local name ("div"), a doctype's name, a processing instruction's target; NULL for the others */
const char *SXNodeName(const SXNode *node);
/* an element's namespace (SX_HTML_NAMESPACE...); NULL when it is in none */
const char *SXNodeNamespace(const SXNode *node);
/* the data of a text, comment or processing instruction, its length in bytes in *length (may be NULL); NULL for the
 * others */
const char *SXNodeData(const SXNode *node, size_t *length);
/* the text under a node: its own data, or that of every text node under it in tree order; a new string */
char *SXNodeTextContent(const SXNode *node);
/* the fragment that holds an HTML template element's contents; NULL for any other node */
SXNode *SXTemplateContent(const SXNode *element);

/* the value of an element's attribute in no namespace; NULL when it has none of that name */
const char *SXElementAttribute(const SXNode *element, const char *name);
/* an element's attributes, in the order given: how many, then the index-th one's name, value and namespace (NULL:
 * none), each pointer may be NULL; 0 when there is no such attribute */
int SXElementAttributeCount(const SXNode *element);
int SXElementAttributeAt(const SXNode *element, int index, const char **name, const char **value,
			 const char **namespaceURI);
/* the element is an HTML one of that local name */
int SXElementIsHTML(const SXNode *element, const char *name);

/* the document's root element; NULL when it has none */
SXNode *SXDocumentElement(const SXNode *document);
/* the first element under root, in tree order, whose id is id; NULL when none is */
SXNode *SXGetElementById(const SXNode *root, const char *id);
/*
 * The first element under root (not root itself), in tree order, that a
 * CSS selector list matches (DOM's querySelector); NULL when none does
 * or the selectors do not parse. Only what the tree says is matched: no
 * element is hovered, focused or visited.
 */
SXNode *SXQuerySelector(const SXNode *root, const char *selectors);
/* ... all of them in tree order: their count, *elements a new array (free()) or NULL when none */
int SXQuerySelectorAll(const SXNode *root, const char *selectors, SXNode ***elements);

/* the document is XML (its names matched as written), not HTML */
int SXDocumentIsXML(const SXNode *document);
/* the document is in quirks mode by its doctype (HTML Standard, 13.2.6.4.1): limited quirks is not */
int SXDocumentIsQuirks(const SXNode *document);
/* the name of the character encoding it was read in, the Encoding Standard's ("windows-1252"); "UTF-8" when it was
 * text already */
const char *SXDocumentEncoding(const SXNode *document);
/*
 * text (UTF-8, length bytes) in the encoding a label names ("windows-1252",
 * "latin1"), as a form is submitted in it (the Encoding Standard's encode,
 * HTML 4.10.21.8): what that encoding cannot hold written as a character
 * reference ("&#1234;"); UTF-8 for UTF-16, for replacement and for those
 * the engine does not encode yet (the multi-byte CJK ones), and for a
 * label that names none. New bytes (free), *size of them and a NUL after;
 * NULL when memory runs out
 */
unsigned char *SXEncodeText(const char *label, const char *text, size_t length, size_t *size);
/* the document's base URL: its first <base href> resolved against url (NULL: none); a new string, NULL when there is
 * neither */
char *SXDocumentBaseURL(const SXNode *document, const char *url);
/*
 * reference resolved against base (RFC 3986, 5.2, with the clean-up of
 * the WHATWG URL Standard), as a link or a redirection is followed; base
 * NULL: the reference cleaned up only. A new string (free).
 */
char *SXResolveURL(const char *base, const char *reference);

/* ---- Building ---- */

/* an empty HTML document (xml 0) or XML one */
SXNode *SXNewDocument(int xml);
/* an element of a namespace (NULL: none); an HTML template gets its contents fragment */
SXNode *SXNewElement(const char *name, const char *namespaceURI);
/* a text node, a comment: length bytes of data */
SXNode *SXNewText(const char *data, size_t length);
SXNode *SXNewComment(const char *data, size_t length);
/* a copy of node that is in no tree; deep: with its descendants (and a template's contents) */
SXNode *SXCloneNode(const SXNode *node, int deep);

/* child put into parent before reference (NULL: last), taken out of where it was first */
void SXInsertBefore(SXNode *parent, SXNode *child, SXNode *reference);
void SXAppendChild(SXNode *parent, SXNode *child);
/* taken out of its parent, not freed */
void SXRemoveNode(SXNode *node);
/* the attribute in no namespace named so given value, added when the element has none (DOM's setAttribute) */
void SXSetAttribute(SXNode *element, const char *name, const char *value);
/* the attribute of a namespace (NULL: none) and qualified name ("xlink:href": its prefix kept) given value,
 * replacing one of that namespace and local name (DOM's setAttributeNS) */
void SXSetAttributeNS(SXNode *element, const char *namespaceURI, const char *qualifiedName, const char *value);
/* a text node's data made longer */
void SXAppendData(SXNode *text, const char *data, size_t length);

/* ---- Writing ---- */

/*
 * A node and what is under it written as XML (DOM Parsing and
 * Serialization, 3.2.1): the prefixes it was read with kept, namespace
 * declarations added where an element or attribute is in a namespace
 * none in scope gives. No XML declaration is written. A new string, its
 * bytes in *length (may be NULL).
 */
char *SXSerializeXML(const SXNode *node, size_t *length);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
