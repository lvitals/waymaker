/*
 * webbase.c -- the web engine's own base (webbaseP.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "webbaseP.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void outOfMemory(size_t size)
{
	fprintf(stderr, "web engine: out of memory allocating %lu bytes\n", (unsigned long)size);
	abort();
}

void *SX_Alloc(size_t size)
{
	void *ptr = calloc(1, size ? size : 1);

	if (!ptr)
		outOfMemory(size);
	return ptr;
}

void *SX_Realloc(void *ptr, size_t size)
{
	void *grown;

	if (size == 0) {
		free(ptr);
		return NULL;
	}
	grown = realloc(ptr, size);
	if (!grown)
		outOfMemory(size);
	return grown;
}

void SX_Free(void *ptr)
{
	free(ptr);
}

char *SX_Strdup(const char *str)
{
	return str ? SX_Strndup(str, strlen(str)) : NULL;
}

char *SX_Strndup(const char *str, size_t len)
{
	size_t n = 0;
	char *copy;

	if (!str)
		return NULL;
	while (n < len && str[n])
		n++;
	copy = SX_Alloc(n + 1);
	memcpy(copy, str, n);
	return copy;
}

int SXUtf8Decode(const char *str, size_t len, unsigned *codepoint)
{
	const unsigned char *s = (const unsigned char *)str;
	unsigned cp;
	size_t n, i;

	if (len == 0) {
		*codepoint = 0;
		return 0;
	}
	if (s[0] < 0x80) {
		*codepoint = s[0];
		return 1;
	}
	if ((s[0] & 0xE0) == 0xC0)
		n = 2, cp = s[0] & 0x1F;
	else if ((s[0] & 0xF0) == 0xE0)
		n = 3, cp = s[0] & 0x0F;
	else if ((s[0] & 0xF8) == 0xF0)
		n = 4, cp = s[0] & 0x07;
	else
		n = 0, cp = 0;
	if (n == 0 || n > len) {
		*codepoint = 0xFFFD;
		return 1;
	}
	for (i = 1; i < n; i++) {
		if ((s[i] & 0xC0) != 0x80) {
			*codepoint = 0xFFFD;
			return (int)i;
		}
		cp = (cp << 6) | (s[i] & 0x3F);
	}
	if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10FFFF
	    || (cp >= 0xD800 && cp <= 0xDFFF))
		cp = 0xFFFD;
	*codepoint = cp;
	return (int)n;
}

int SXUtf8Encode(unsigned c, char *out)
{
	if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
		c = SX_REPLACEMENT_CHARACTER;
	if (c < 0x80) {
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		out[0] = (char)(0xC0 | c >> 6);
		out[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if (c < 0x10000) {
		out[0] = (char)(0xE0 | c >> 12);
		out[1] = (char)(0x80 | (c >> 6 & 0x3F));
		out[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | c >> 18);
	out[1] = (char)(0x80 | (c >> 12 & 0x3F));
	out[2] = (char)(0x80 | (c >> 6 & 0x3F));
	out[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

/* ------------------------------------------------------------------ */
/* string table: open addressing, linear probing, at most half full   */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *key;		/* NULL: free slot */
	void *value;
} Slot;

struct SX_StringTable {
	Slot *slots;
	size_t size;			/* a power of two */
	size_t count;
};

/* FNV-1a */
static size_t hashString(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static Slot *findSlot(Slot *slots, size_t size, const char *key)
{
	size_t i = hashString(key) & (size - 1);

	while (slots[i].key && strcmp(slots[i].key, key) != 0)
		i = (i + 1) & (size - 1);
	return &slots[i];
}

SX_StringTable *SX_NewStringTable(void)
{
	SX_StringTable *table = SX_Alloc(sizeof(*table));

	table->size = 16;
	table->slots = SX_Alloc(table->size * sizeof(Slot));
	return table;
}

void SX_FreeStringTable(SX_StringTable *table)
{
	if (!table)
		return;
	SX_Free(table->slots);
	SX_Free(table);
}

void *SX_StringTableGet(const SX_StringTable *table, const char *key)
{
	return findSlot(table->slots, table->size, key)->value;
}

void SX_StringTableSet(SX_StringTable *table, const char *key, void *value)
{
	Slot *slot;
	size_t i;

	if ((table->count + 1) * 2 > table->size) {
		size_t size = table->size * 2;
		Slot *slots = SX_Alloc(size * sizeof(Slot));

		for (i = 0; i < table->size; i++)
			if (table->slots[i].key)
				*findSlot(slots, size, table->slots[i].key) = table->slots[i];
		SX_Free(table->slots);
		table->slots = slots;
		table->size = size;
	}
	slot = findSlot(table->slots, table->size, key);
	if (!slot->key)
		table->count++;
	slot->key = key;
	slot->value = value;
}
