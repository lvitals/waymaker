/*
 * quillbaseP.h -- the document engine's own base (private; quillbase.c)
 *
 * Quill, the document engine, builds on the C library and on Sextant's
 * public API alone (UTF-8: Sextant/SXUnicode.h), never on WUtil: this is
 * its memory and its strings. Memory is the C library's: what these give
 * is freed with free() (or QL_Free), and running out of it aborts, as
 * the engine always did.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_QUILLBASEP_H
#define WINGS_QUILLBASEP_H

#include <stddef.h>

/* size bytes set to zero (one when size is 0); never NULL: running out of memory aborts */
void *QL_Alloc(size_t size);
/* ptr (NULL: none) grown or shrunk to size bytes, the new part not set; size 0 frees ptr and gives NULL; running out
 * of memory aborts */
void *QL_Realloc(void *ptr, size_t size);
/* frees ptr; NULL does nothing */
void QL_Free(void *ptr);
/* a copy of str, NULL for NULL */
char *QL_Strdup(const char *str);
/* a copy of at most len bytes of str, ended there or at its end; NULL for NULL */
char *QL_Strndup(const char *str, size_t len);
/* a new string printed as printf prints; NULL when the format cannot be printed */
char *QL_Strdupf(const char *format, ...)
#if defined(__GNUC__)
	__attribute__((format(printf, 1, 2)))
#endif
	;
/* a new string of a followed by b; either may be NULL (taken as none), both NULL gives NULL */
char *QL_Strconcat(const char *a, const char *b);

/*
 * A text for people, marked for the translation catalog but not
 * translated: the engine speaks English, and a program shows its texts in
 * its user's language (libwings: its catalog holds them, _()).
 */
#ifndef N_
#define N_(text) (text)
#endif

#endif
