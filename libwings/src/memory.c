/*
 * memory.c -- allocation helpers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

void *wmalloc(size_t size)
{
	void *ptr;

	if (size == 0)
		size = 1;
	ptr = calloc(1, size);
	if (ptr == NULL)
		wfatal("out of memory allocating %lu bytes", (unsigned long)size);
	return ptr;
}

void *wrealloc(void *ptr, size_t newsize)
{
	void *nptr;

	if (newsize == 0) {
		free(ptr);
		return NULL;
	}
	nptr = realloc(ptr, newsize);
	if (nptr == NULL)
		wfatal("out of memory reallocating %lu bytes", (unsigned long)newsize);
	return nptr;
}

void wfree(void *ptr)
{
	free(ptr);
}

/*
 * Reference counted blocks keep their counter in a header placed before
 * the pointer handed out. The header is sized to keep max_align_t-like
 * alignment for any payload.
 */
typedef union {
	struct {
		unsigned magic;
		int count;
	} h;
	long double align_ld;
	void *align_ptr;
	long long align_ll;
} RefHeader;

#define REF_MAGIC 0x52656643u	/* "RefC" */

void *wretain(void *ptr)
{
	RefHeader *hdr;

	if (ptr == NULL)
		return NULL;
	hdr = (RefHeader *)ptr - 1;
	if (hdr->h.magic != REF_MAGIC) {
		werror("wretain: pointer %p was not allocated by wretain", ptr);
		return ptr;
	}
	hdr->h.count++;
	return ptr;
}

void wrelease(void *ptr)
{
	RefHeader *hdr;

	if (ptr == NULL)
		return;
	hdr = (RefHeader *)ptr - 1;
	if (hdr->h.magic != REF_MAGIC) {
		werror("wrelease: pointer %p was not allocated by wretain", ptr);
		return;
	}
	if (--hdr->h.count <= 0) {
		hdr->h.magic = 0;
		free(hdr);
	}
}

/* Allocates a reference counted block with count 1. */
void *W_RetainedAlloc(size_t size)
{
	RefHeader *hdr = wmalloc(sizeof(RefHeader) + size);

	hdr->h.magic = REF_MAGIC;
	hdr->h.count = 1;
	return hdr + 1;
}
