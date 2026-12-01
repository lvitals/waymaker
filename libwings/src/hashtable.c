/*
 * hashtable.c -- WMHashTable, chained hash table with pluggable callbacks
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <stdint.h>
#include <string.h>

typedef struct HashItem {
	const void *key;
	const void *data;
	struct HashItem *next;
} HashItem;

struct W_HashTable {
	WMHashTableCallbacks callbacks;
	unsigned itemCount;
	unsigned size;	/* power of two */
	HashItem **table;
};

#define INITIAL_CAPACITY 23

static unsigned hashKey(WMHashTable *table, const void *key)
{
	if (table->callbacks.hash)
		return table->callbacks.hash(key);
	/* pointer identity */
	return (unsigned)((uintptr_t)key >> 3) * 2654435761u;
}

static Bool keysEqual(WMHashTable *table, const void *a, const void *b)
{
	if (table->callbacks.keyIsEqual)
		return table->callbacks.keyIsEqual(a, b);
	return a == b;
}

static void rehash(WMHashTable *table, unsigned newSize)
{
	HashItem **newTable = wmalloc(sizeof(HashItem *) * newSize);
	unsigned i;

	for (i = 0; i < table->size; i++) {
		HashItem *item = table->table[i];

		while (item) {
			HashItem *next = item->next;
			unsigned h = hashKey(table, item->key) % newSize;

			item->next = newTable[h];
			newTable[h] = item;
			item = next;
		}
	}
	wfree(table->table);
	table->table = newTable;
	table->size = newSize;
}

WMHashTable *WMCreateHashTable(const WMHashTableCallbacks callbacks)
{
	WMHashTable *table = wmalloc(sizeof(WMHashTable));

	table->callbacks = callbacks;
	table->size = INITIAL_CAPACITY;
	table->table = wmalloc(sizeof(HashItem *) * table->size);
	return table;
}

void WMResetHashTable(WMHashTable *table)
{
	unsigned i;

	for (i = 0; i < table->size; i++) {
		HashItem *item = table->table[i];

		while (item) {
			HashItem *next = item->next;

			if (table->callbacks.releaseKey)
				table->callbacks.releaseKey(item->key);
			wfree(item);
			item = next;
		}
		table->table[i] = NULL;
	}
	table->itemCount = 0;
}

void WMFreeHashTable(WMHashTable *table)
{
	if (table == NULL)
		return;
	WMResetHashTable(table);
	wfree(table->table);
	wfree(table);
}

unsigned WMCountHashTable(WMHashTable *table)
{
	return table->itemCount;
}

static HashItem *findItem(WMHashTable *table, const void *key)
{
	HashItem *item = table->table[hashKey(table, key) % table->size];

	while (item) {
		if (keysEqual(table, key, item->key))
			return item;
		item = item->next;
	}
	return NULL;
}

void *WMHashGet(WMHashTable *table, const void *key)
{
	HashItem *item = findItem(table, key);

	return item ? (void *)item->data : NULL;
}

Bool WMHashGetItemAndKey(WMHashTable *table, const void *key, void **retItem, void **retKey)
{
	HashItem *item = findItem(table, key);

	if (item == NULL)
		return False;
	if (retKey)
		*retKey = (void *)item->key;
	if (retItem)
		*retItem = (void *)item->data;
	return True;
}

void *WMHashInsert(WMHashTable *table, const void *key, const void *data)
{
	HashItem *item = findItem(table, key);
	unsigned h;

	if (item) {
		const void *old = item->data;

		item->data = data;
		if (table->callbacks.releaseKey)
			table->callbacks.releaseKey(item->key);
		item->key = table->callbacks.retainKey ? table->callbacks.retainKey(key) : key;
		return (void *)old;
	}

	if (table->itemCount + 1 > table->size * 2)
		rehash(table, table->size * 2 + 1);

	item = wmalloc(sizeof(HashItem));
	item->key = table->callbacks.retainKey ? table->callbacks.retainKey(key) : key;
	item->data = data;
	h = hashKey(table, key) % table->size;
	item->next = table->table[h];
	table->table[h] = item;
	table->itemCount++;
	return NULL;
}

void WMHashRemove(WMHashTable *table, const void *key)
{
	unsigned h = hashKey(table, key) % table->size;
	HashItem **link = &table->table[h];

	while (*link) {
		HashItem *item = *link;

		if (keysEqual(table, key, item->key)) {
			*link = item->next;
			if (table->callbacks.releaseKey)
				table->callbacks.releaseKey(item->key);
			wfree(item);
			table->itemCount--;
			return;
		}
		link = &item->next;
	}
}

WMHashEnumerator WMEnumerateHashTable(WMHashTable *table)
{
	WMHashEnumerator e;
	int i;

	e.table = table;
	e.nextItem = NULL;
	e.index = 0;
	for (i = 0; i < (int)table->size; i++) {
		if (table->table[i]) {
			e.nextItem = table->table[i];
			e.index = i;
			break;
		}
	}
	return e;
}

static HashItem *advance(WMHashEnumerator *e)
{
	const WMHashTable *table = e->table;
	HashItem *item = (HashItem *)e->nextItem;

	if (item == NULL)
		return NULL;
	if (item->next) {
		e->nextItem = item->next;
	} else {
		unsigned i;

		e->nextItem = NULL;
		for (i = (unsigned)e->index + 1; i < table->size; i++) {
			if (table->table[i]) {
				e->nextItem = table->table[i];
				e->index = (int)i;
				break;
			}
		}
	}
	return item;
}

void *WMNextHashEnumeratorItem(WMHashEnumerator *e)
{
	HashItem *item = advance(e);

	return item ? (void *)item->data : NULL;
}

void *WMNextHashEnumeratorKey(WMHashEnumerator *e)
{
	HashItem *item = advance(e);

	return item ? (void *)item->key : NULL;
}

Bool WMNextHashEnumeratorItemAndKey(WMHashEnumerator *e, void **itemp, void **keyp)
{
	HashItem *item = advance(e);

	if (item == NULL)
		return False;
	if (itemp)
		*itemp = (void *)item->data;
	if (keyp)
		*keyp = (void *)item->key;
	return True;
}

/* --- standard callbacks -------------------------------------------- */

static unsigned hashInt(const void *key)
{
	return (unsigned)(uintptr_t)key * 2654435761u;
}

static unsigned hashString(const void *key)
{
	const unsigned char *s = key;
	unsigned h = 2166136261u;	/* FNV-1a */

	while (*s) {
		h ^= *s++;
		h *= 16777619u;
	}
	return h;
}

static Bool stringsEqual(const void *a, const void *b)
{
	return strcmp(a, b) == 0;
}

static void *retainString(const void *key)
{
	return wstrdup(key);
}

static void releaseString(const void *key)
{
	wfree((void *)key);
}

const WMHashTableCallbacks WMIntHashCallbacks = {
	hashInt, NULL, NULL, NULL
};

const WMHashTableCallbacks WMStringHashCallbacks = {
	hashString, stringsEqual, retainString, releaseString
};

const WMHashTableCallbacks WMStringPointerHashCallbacks = {
	hashString, stringsEqual, NULL, NULL
};
