/*
 * webbaseP.h -- the web engine's own base: memory and a string table
 *
 * Sextant, the web engine, is built on the C library alone, as WebKit's
 * WebCore is built on its own WTF. This is the little it keeps for
 * itself: allocation that never hands back NULL, string copies, and a
 * table keyed by strings. Everything else it needs from where it runs
 * comes through its platform (webplatformP.h).
 *
 * Memory is the C library's: what the engine allocates is freed with
 * free() and what it frees came from malloc(), calloc() or realloc(),
 * so blocks cross the engine's boundary in both directions.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WEBBASEP_H
#define WINGS_WEBBASEP_H

#include <stddef.h>

/* size bytes set to zero (one when size is 0); never NULL: running out of memory aborts */
void *SX_Alloc(size_t size);

/* ptr (NULL: none) grown or shrunk to size bytes, the new part not set; size 0 frees ptr and gives NULL; running
 * out of memory aborts */
void *SX_Realloc(void *ptr, size_t size);

/* frees ptr; NULL does nothing */
void SX_Free(void *ptr);

/* a copy of str, NULL for NULL */
char *SX_Strdup(const char *str);

/* a copy of at most len bytes of str, ended there or at its end; NULL for NULL */
char *SX_Strndup(const char *str, size_t len);

/*
 * The code point of the UTF-8 sequence at s (len bytes there), in
 * *codepoint; the bytes it takes. An invalid sequence (a stray or
 * missing continuation byte, an overlong form, a surrogate, past
 * U+10FFFF) gives U+FFFD and the bytes up to where it went wrong, at
 * least one; len 0 gives 0.
 */
int SX_Utf8Decode(const char *s, size_t len, unsigned *codepoint);

/*
 * A table from strings to pointers. The keys are compared byte for byte
 * and are not copied: each must outlive its entry. Neither keys nor
 * values are freed by the table.
 */
typedef struct SX_StringTable SX_StringTable;

SX_StringTable *SX_NewStringTable(void);
void SX_FreeStringTable(SX_StringTable *table);

/* the value of key, NULL when key is not in the table */
void *SX_StringTableGet(const SX_StringTable *table, const char *key);

/* key mapped to value; an entry for an equal key is replaced, its key too */
void SX_StringTableSet(SX_StringTable *table, const char *key, void *value);

#endif
