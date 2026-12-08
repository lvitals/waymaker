/*
 * xmlparserP.h -- XML 1.0 and Namespaces in XML 1.0, read into the
 * document tree (private; xmlparser.c)
 *
 * A conforming non-validating processor of XML 1.0 (Fifth Edition) and
 * Namespaces in XML 1.0 (Third Edition): the bytes decoded by what they
 * say they are (Appendix F: a byte order mark, the XML declaration; the
 * labels of the Encoding Standard, as browsers read them), line ends
 * normalized, every character checked; the document type declaration,
 * its internal subset and, when the caller can read it, its external
 * subset and the external entities, with parameter entities, conditional
 * sections, the attribute defaults and types that normalize values, and
 * the general entities expanded where they are referred to; namespaces
 * bound and checked. The result is the tree of domP.h, its document
 * marked xml: XHTML, SVG, MathML, the OPF and NCX of EPUB, FB2...
 *
 * The first well-formedness error ends the parsing (XML 1.0, 1.2: "fatal
 * error"): no tree is given then, only the error, its code and where it
 * is. Documents with the public identifiers the HTML Standard names
 * (14.2, the XHTML and MathML DTDs) know the HTML named character
 * references without reading their DTD, as browsers do.
 *
 * Not here: validation (the content models are read for their syntax
 * only), XML 1.1 (read as 1.0, as 1.0 says a processor reads 1.x), CDATA
 * sections as nodes of their own (their text joins the text around them),
 * and entity references as nodes (expanded).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_XMLPARSERP_H
#define WINGS_XMLPARSERP_H

#include <stddef.h>

#include "domP.h"
#include "encodingP.h"

typedef struct {
	void *context;
	/*
	 * The bytes of an external entity or of the external subset (NULL:
	 * not read, as a processor may leave them): systemId as declared,
	 * base the URI of the entity it was declared in (the options' uri,
	 * or what an earlier load gave). *uri may be set to where it was
	 * read (wmalloc'ed), the base of the references inside it; else
	 * systemId is. The bytes are wmalloc'ed, the parser frees them.
	 * NULL: nothing external is read.
	 */
	unsigned char *(*load)(void *context, const char *publicId, const char *systemId, const char *base,
			       size_t *size, char **uri);
	/* each notation declared, once (may be NULL); the ids NULL when not given */
	void (*notation)(void *context, const char *name, const char *publicId, const char *systemId);
	/* each processing instruction of the DTD, which the tree does not keep (may be NULL) */
	void (*processingInstruction)(void *context, const char *target, const char *data);
	const char *uri;		/* the document's (may be NULL) */
	const char *transportLabel;	/* the charset the transport gives (HTTP, a container): above the declaration */
	int noNamespaces;		/* XML 1.0 only: names with colons kept whole, no namespace checked */
} W_XMLParseOptions;

typedef enum {
	W_XMLStandaloneNotSaid = -1,
	W_XMLStandaloneNo,
	W_XMLStandaloneYes
} W_XMLStandalone;

typedef struct {
	const char *error;		/* the code of the fatal error ("undeclared-entity"...); NULL: well-formed */
	int line, column;		/* where (1 based, columns in characters) */
	char *errorURI;			/* in which external entity (wmalloc'ed); NULL: the document */
	const W_Encoding *encoding;	/* the document's */
	W_XMLStandalone standalone;
	int skippedEntities;		/* references to entities not declared or not read, left out (not errors) */
} W_XMLParseResult;

/*
 * bytes parsed into a new document (an XML one: its xml set), or NULL
 * when they are not well-formed: result says why. options and result
 * may be NULL.
 */
W_DomNode *W_ParseXML(const unsigned char *bytes, size_t size, const W_XMLParseOptions *options,
		      W_XMLParseResult *result);
/* what result holds freed (the error's URI) */
void W_FreeXMLParseResult(W_XMLParseResult *result);

#endif
