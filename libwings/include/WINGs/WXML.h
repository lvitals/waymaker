/*
 * WXML.h -- the small XML reader and writer of libwings (xml.c)
 *
 * Elements, attributes, character data, entities and CDATA; comments,
 * processing instructions and DOCTYPE are read past. Used by the SVG
 * renderer (svg.c), the Desktop Menu Specification (xdgmenu.c) and the
 * small files of known shape a document carries (a comic book's
 * ComicInfo.xml). Documents of the web (XHTML, an EPUB's package) go
 * through the conforming parser of the web engine instead. No WUtil
 * here: wraster uses it too.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WXML_H_
#define _WXML_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

typedef struct W_XMLNode {
	char *name;
	char **attrs;	/* name, value, name, value..., NULL */
	int nAttrs;
	struct W_XMLNode **kids;
	int nKids, capKids;
	char *text;	/* the character data inside it (all of it, between its children too) */
	struct W_XMLNode *parent;
} W_XMLNode;

/* the document: a node named "#document" holding the top elements; NULL never */
W_XMLNode *W_XMLParse(const char *s, size_t len);
/* a file read and parsed; NULL when it cannot be read */
W_XMLNode *W_XMLReadFile(const char *path);
/* the first top element of a document, NULL if none */
W_XMLNode *W_XMLRootElement(W_XMLNode *doc);
void W_XMLFree(W_XMLNode *n);

const char *W_XMLAttr(W_XMLNode *n, const char *name);
void W_XMLSetAttr(W_XMLNode *n, const char *name, const char *value);
/* the character data with the white space around it cut, "" for none (a new string) */
char *W_XMLText(W_XMLNode *n);
void W_XMLSetText(W_XMLNode *n, const char *text);

/* a new element, appended to parent (when not NULL) */
W_XMLNode *W_XMLNew(W_XMLNode *parent, const char *name);
/* a new element holding text: <name>text</name> */
W_XMLNode *W_XMLNewText(W_XMLNode *parent, const char *name, const char *text);
/* kid put into parent at index at (-1: at the end); it is taken out of its old parent first */
void W_XMLInsert(W_XMLNode *parent, W_XMLNode *kid, int at);
/* taken out of its parent, not freed */
void W_XMLDetach(W_XMLNode *n);
int W_XMLIndex(W_XMLNode *n);

/*
 * The document as text, indented by two spaces, after doctype (a line,
 * may be NULL): elements with children on lines of their own, those with
 * only text on one line. A malloc'ed string.
 */
char *W_XMLWrite(W_XMLNode *root, const char *doctype);
/* written to path through a temporary file and a rename; 0 on success */
int W_XMLWriteFile(W_XMLNode *root, const char *doctype, const char *path);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
