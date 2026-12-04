/* The languages: which one a file is in, and the classes of the bytes of a
 * line of it (syntax highlighting).  Language 0 is plain text. */
#ifndef LANG_H
#define LANG_H

/* the classes of the bytes of a line */
enum { HL_TEXT, HL_KEYWORD, HL_TYPE, HL_STRING, HL_COMMENT, HL_NUMBER, HL_PREPROC,
	HL_DELETED, HL_COUNT };

/* syntax.c: the classes of the n bytes of a line at p (cls: n of them, or
 * 0), from the state at its start (0 at the start of the text); the state
 * at its end */
int syn_line(int lang, const char *p, int n, int state, unsigned char *cls);
int syn_has(int lang);	/* a language with highlighting */

/* lang.c: the language of a file, from its name, then a shebang or its
 * first lines.  No language server. */
int lang_detect(const char *path);
/* by the name alone (Makefile, x.c): no file read, 0 if it does not say */
int lang_by_name(const char *path);
int lang_find(const char *name);	/* by its name ("c"): 0 if none */
const char *lang_name(int id);	/* its title: "C++" */
const char *lang_id(int id);	/* its name: "cpp" (an icon's) */

#endif
