/*
 * quillbase.c -- the document engine's memory and strings, on the C library (quillbaseP.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "quillbaseP.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void outOfMemory(size_t size)
{
	fprintf(stderr, "quill: out of memory allocating %lu bytes\n", (unsigned long)size);
	abort();
}

void *QL_Alloc(size_t size)
{
	void *ptr = calloc(1, size ? size : 1);

	if (ptr == NULL)
		outOfMemory(size);
	return ptr;
}

void *QL_Realloc(void *ptr, size_t size)
{
	void *grown;

	if (size == 0) {
		free(ptr);
		return NULL;
	}
	grown = realloc(ptr, size);
	if (grown == NULL)
		outOfMemory(size);
	return grown;
}

void QL_Free(void *ptr)
{
	free(ptr);
}

char *QL_Strndup(const char *str, size_t len)
{
	size_t n = 0;
	char *copy;

	if (str == NULL)
		return NULL;
	while (n < len && str[n])
		n++;
	copy = QL_Alloc(n + 1);
	memcpy(copy, str, n);
	return copy;
}

char *QL_Strdup(const char *str)
{
	return str ? QL_Strndup(str, strlen(str)) : NULL;
}

char *QL_Strdupf(const char *format, ...)
{
	va_list ap;
	int n;
	char *text;

	va_start(ap, format);
	n = vsnprintf(NULL, 0, format, ap);
	va_end(ap);
	if (n < 0)
		return NULL;
	text = QL_Alloc((size_t)n + 1);
	va_start(ap, format);
	vsnprintf(text, (size_t)n + 1, format, ap);
	va_end(ap);
	return text;
}

char *QL_Strconcat(const char *a, const char *b)
{
	size_t la, lb;
	char *joined;

	if (a == NULL || b == NULL)
		return QL_Strdup(a ? a : b);
	la = strlen(a);
	lb = strlen(b);
	joined = QL_Alloc(la + lb + 1);
	memcpy(joined, a, la);
	memcpy(joined + la, b, lb + 1);
	return joined;
}
