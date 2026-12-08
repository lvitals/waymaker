/*
 * htmlP.h -- the HTML engine (private): its tokenizer for now
 *
 * The tokenizer is the HTML Living Standard's (13.2.5): a state machine
 * over the code points of the input, the input stream preprocessed first
 * (CR LF and CR as LF), giving DOCTYPE, start tag, end tag, comment,
 * processing instruction, character and end-of-file tokens to a sink,
 * and parse errors by the codes the standard gives them. The tree construction (13.2.6), its one
 * user, switches its state after some start tags (<title>: RCDATA,
 * <script>: script data...) and tells it when CDATA sections are allowed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_HTMLP_H
#define WINGS_HTMLP_H

#include <stddef.h>

#include "domP.h"

/* ------------------------------------------------------------------ */
/* Named character references (htmlentities.c, by tools/genentities)  */
/* ------------------------------------------------------------------ */

#define W_HTML_ENTITY_NAME_MAX 32	/* the longest name, its ';' included */

/* the names are one array of characters, each ended by a NUL, and the table keeps where each starts: offsets, not
 * pointers, so that a shared library loads the table as it is, without relocating it in every program */
typedef struct {
	unsigned short name;		/* where the name is in W_HTMLEntityNames: without the '&', with the ';' when it is one */
	unsigned codePoints[2];		/* the second 0 when there is one */
} W_HTMLEntity;

extern const char W_HTMLEntityNames[];
extern const W_HTMLEntity W_HTMLEntities[];
extern const int W_HTMLEntityCount;

/* ------------------------------------------------------------------ */
/* Tokens                                                             */
/* ------------------------------------------------------------------ */

typedef enum {
	W_HTMLTokenDoctype,
	W_HTMLTokenStartTag,
	W_HTMLTokenEndTag,
	W_HTMLTokenComment,
	W_HTMLTokenProcessingInstruction,	/* <?target data?>: name the target, data the rest */
	W_HTMLTokenCharacters,	/* a run of characters (the standard's character tokens, together) */
	W_HTMLTokenEndOfFile
} W_HTMLTokenType;

typedef struct {
	const char *name, *value;	/* UTF-8, the name in lowercase */
} W_HTMLAttribute;

/* a token, valid while the sink has it; strings UTF-8 */
typedef struct {
	W_HTMLTokenType type;
	const char *name;		/* a tag's (lowercase), a DOCTYPE's (NULL: missing), a processing instruction's target */
	const char *publicId, *systemId;	/* a DOCTYPE's; NULL: missing */
	int forceQuirks;		/* a DOCTYPE's */
	int selfClosing;		/* a tag's */
	const W_HTMLAttribute *attributes;	/* a start tag's, without the duplicates */
	int attributeCount;
	const char *data;		/* a comment's, a processing instruction's, the characters; may hold U+0000 */
	size_t length;			/* of data, in bytes */
} W_HTMLToken;

typedef struct {
	void *context;
	void (*token)(void *context, const W_HTMLToken *token);
	/* a parse error: its code ("eof-in-tag"...), where (1 based, columns in code points); may be NULL */
	void (*error)(void *context, const char *code, int line, int column);
} W_HTMLTokenSink;

/* ------------------------------------------------------------------ */
/* The tokenizer                                                      */
/* ------------------------------------------------------------------ */

/* the states the tree construction sets */
typedef enum {
	W_HTMLStateData,
	W_HTMLStateRCDATA,
	W_HTMLStateRAWTEXT,
	W_HTMLStateScriptData,
	W_HTMLStatePLAINTEXT,
	W_HTMLStateCDATASection
} W_HTMLTokenizerState;

typedef struct W_HTMLTokenizer W_HTMLTokenizer;

/* a tokenizer of text (UTF-8, decoded already: encoding.c), giving its tokens to sink; NULL out of memory */
W_HTMLTokenizer *W_NewHTMLTokenizer(const char *text, size_t length, const W_HTMLTokenSink *sink);
void W_FreeHTMLTokenizer(W_HTMLTokenizer *tokenizer);
void W_SetHTMLTokenizerState(W_HTMLTokenizer *tokenizer, W_HTMLTokenizerState state);
/* the name of the last start tag, which an end tag in RCDATA, RAWTEXT and script data must match */
void W_SetHTMLTokenizerLastStartTag(W_HTMLTokenizer *tokenizer, const char *name);
/* <![CDATA[ opens a CDATA section (in SVG and MathML), not a bogus comment */
void W_SetHTMLTokenizerForeignContent(W_HTMLTokenizer *tokenizer, int foreign);
/* the tokens up to the end of file given to the sink; 0 when memory ran out */
int W_RunHTMLTokenizer(W_HTMLTokenizer *tokenizer);

/* ------------------------------------------------------------------ */
/* The parser (htmlparser.c)                                          */
/* ------------------------------------------------------------------ */

/* text (UTF-8, decoded already) parsed into a new document; scripting: as a browser that runs scripts parses
 * <noscript>. NULL out of memory. */
W_DomNode *W_ParseHTML(const char *text, size_t length, int scripting);
/* text parsed for a context element (13.4, the HTML fragment parsing algorithm): a new document fragment */
W_DomNode *W_ParseHTMLFragment(const char *text, size_t length, const char *contextName, W_DomNamespace contextNs,
			       W_DomQuirksMode mode, int scripting);

#endif
