/*
 * xmlP.h -- the small XML reader and writer of libwings (xml.c)
 *
 * Elements, attributes, character data, entities and CDATA; comments,
 * processing instructions and DOCTYPE are read past. Used by the SVG
 * renderer (svg.c) and the Desktop Menu Specification (xdgmenu.c). No
 * WUtil here: wraster uses it too.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_XMLP_H
#define WINGS_XMLP_H

#include <stddef.h>

typedef struct XNode {
	char *name;
	char **attrs;	/* name, value, name, value..., NULL */
	int nAttrs;
	struct XNode **kids;
	int nKids, capKids;
	char *text;	/* the character data inside it (all of it, between its children too) */
	struct XNode *parent;
} XNode;

/* the document: a node named "#document" holding the top elements; NULL never */
XNode *W_XMLParse(const char *s, size_t len);
/* a file read and parsed; NULL when it cannot be read */
XNode *W_XMLReadFile(const char *path);
/* the first top element of a document, NULL if none */
XNode *W_XMLRootElement(XNode *doc);
void W_XMLFree(XNode *n);

const char *W_XMLAttr(XNode *n, const char *name);
void W_XMLSetAttr(XNode *n, const char *name, const char *value);
/* the character data with the white space around it cut, "" for none (a new string) */
char *W_XMLText(XNode *n);
void W_XMLSetText(XNode *n, const char *text);

/* a new element, appended to parent (when not NULL) */
XNode *W_XMLNew(XNode *parent, const char *name);
/* a new element holding text: <name>text</name> */
XNode *W_XMLNewText(XNode *parent, const char *name, const char *text);
/* kid put into parent at index at (-1: at the end); it is taken out of its old parent first */
void W_XMLInsert(XNode *parent, XNode *kid, int at);
/* taken out of its parent, not freed */
void W_XMLDetach(XNode *n);
int W_XMLIndex(XNode *n);

/*
 * The document as text, indented by two spaces, after doctype (a line,
 * may be NULL): elements with children on lines of their own, those with
 * only text on one line. A malloc'ed string.
 */
char *W_XMLWrite(XNode *root, const char *doctype);
/* written to path through a temporary file and a rename; 0 on success */
int W_XMLWriteFile(XNode *root, const char *doctype, const char *path);

#endif
