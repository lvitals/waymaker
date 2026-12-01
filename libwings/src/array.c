/*
 * array.c -- WMArray, a growable array of pointers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <string.h>

#define INITIAL_SIZE 8

struct W_Array {
	void **items;
	int itemCount;
	int allocSize;
	WMFreeDataProc *destructor;
};

WMArray *WMCreateArray(int initialSize)
{
	return WMCreateArrayWithDestructor(initialSize, NULL);
}

WMArray *WMCreateArrayWithDestructor(int initialSize, WMFreeDataProc *destructor)
{
	WMArray *array = wmalloc(sizeof(WMArray));

	if (initialSize <= 0)
		initialSize = INITIAL_SIZE;
	array->items = wmalloc(sizeof(void *) * (size_t)initialSize);
	array->allocSize = initialSize;
	array->destructor = destructor;
	return array;
}

WMArray *WMCreateArrayWithArray(WMArray *other)
{
	WMArray *array = WMCreateArrayWithDestructor(other->allocSize, other->destructor);

	memcpy(array->items, other->items, sizeof(void *) * (size_t)other->itemCount);
	array->itemCount = other->itemCount;
	return array;
}

void WMEmptyArray(WMArray *array)
{
	if (array->destructor) {
		while (array->itemCount > 0) {
			array->itemCount--;
			array->destructor(array->items[array->itemCount]);
		}
	}
	array->itemCount = 0;
}

void WMFreeArray(WMArray *array)
{
	if (array == NULL)
		return;
	WMEmptyArray(array);
	wfree(array->items);
	wfree(array);
}

int WMGetArrayItemCount(WMArray *array)
{
	return array ? array->itemCount : 0;
}

static void ensureRoom(WMArray *array, int extra)
{
	if (array->itemCount + extra > array->allocSize) {
		while (array->itemCount + extra > array->allocSize)
			array->allocSize *= 2;
		array->items = wrealloc(array->items, sizeof(void *) * (size_t)array->allocSize);
	}
}

void WMAppendArray(WMArray *array, WMArray *other)
{
	if (other == NULL || other->itemCount == 0)
		return;
	ensureRoom(array, other->itemCount);
	memcpy(array->items + array->itemCount, other->items,
	       sizeof(void *) * (size_t)other->itemCount);
	array->itemCount += other->itemCount;
}

void WMAddToArray(WMArray *array, void *item)
{
	ensureRoom(array, 1);
	array->items[array->itemCount++] = item;
}

void WMInsertInArray(WMArray *array, int index, void *item)
{
	if (index < 0)
		index = 0;
	if (index >= array->itemCount) {
		WMAddToArray(array, item);
		return;
	}
	ensureRoom(array, 1);
	memmove(array->items + index + 1, array->items + index,
		sizeof(void *) * (size_t)(array->itemCount - index));
	array->items[index] = item;
	array->itemCount++;
}

void *WMReplaceInArray(WMArray *array, int index, void *item)
{
	void *old;

	if (index < 0 || index > array->itemCount)
		return NULL;
	if (index == array->itemCount) {
		WMAddToArray(array, item);
		return NULL;
	}
	old = array->items[index];
	array->items[index] = item;
	return old;
}

int WMDeleteFromArray(WMArray *array, int index)
{
	void *item;

	if (index < 0 || index >= array->itemCount)
		return 0;
	item = array->items[index];
	memmove(array->items + index, array->items + index + 1,
		sizeof(void *) * (size_t)(array->itemCount - index - 1));
	array->itemCount--;
	if (array->destructor)
		array->destructor(item);
	return 1;
}

int WMRemoveFromArrayMatching(WMArray *array, WMMatchDataProc *match, void *cdata)
{
	int i = 0, removed = 0;

	while (i < array->itemCount) {
		Bool hit = match ? match(array->items[i], cdata) : (array->items[i] == cdata);

		if (hit) {
			WMDeleteFromArray(array, i);
			removed++;
		} else {
			i++;
		}
	}
	return removed;
}

void *WMGetFromArray(WMArray *array, int index)
{
	if (array == NULL || index < 0 || index >= array->itemCount)
		return NULL;
	return array->items[index];
}

void *WMPopFromArray(WMArray *array)
{
	if (array->itemCount == 0)
		return NULL;
	return array->items[--array->itemCount];
}

int WMFindInArray(WMArray *array, WMMatchDataProc *match, void *cdata)
{
	int i;

	if (array == NULL)
		return WM_NOTFOUND;
	for (i = 0; i < array->itemCount; i++) {
		if (match ? match(array->items[i], cdata) : array->items[i] == cdata)
			return i;
	}
	return WM_NOTFOUND;
}

int WMCountInArray(WMArray *array, void *item)
{
	int i, count = 0;

	for (i = 0; i < array->itemCount; i++)
		if (array->items[i] == item)
			count++;
	return count;
}

/*
 * Merge sort: stable, unlike qsort(). The comparer receives pointers to
 * the array slots, as with the original WINGs (qsort convention).
 */
static void mergeSort(void **items, void **tmp, int n, WMCompareDataProc *cmp)
{
	int mid, i, j, k;

	if (n < 2)
		return;
	mid = n / 2;
	mergeSort(items, tmp, mid, cmp);
	mergeSort(items + mid, tmp, n - mid, cmp);
	i = 0;
	j = mid;
	k = 0;
	while (i < mid && j < n) {
		if (cmp(&items[j], &items[i]) < 0)
			tmp[k++] = items[j++];
		else
			tmp[k++] = items[i++];
	}
	while (i < mid)
		tmp[k++] = items[i++];
	while (j < n)
		tmp[k++] = items[j++];
	memcpy(items, tmp, sizeof(void *) * (size_t)n);
}

void WMSortArray(WMArray *array, WMCompareDataProc *comparer)
{
	void **tmp;

	if (array->itemCount < 2)
		return;
	tmp = wmalloc(sizeof(void *) * (size_t)array->itemCount);
	mergeSort(array->items, tmp, array->itemCount, comparer);
	wfree(tmp);
}

void WMMapArray(WMArray *array, void (*function)(void *, void *), void *data)
{
	int i;

	for (i = 0; i < array->itemCount; i++)
		function(array->items[i], data);
}

WMArray *WMGetSubarrayWithRange(WMArray *array, WMRange range)
{
	WMArray *sub;

	if (range.position < 0)
		range.position = 0;
	if (range.position >= array->itemCount || range.count <= 0)
		return WMCreateArray(0);
	if (range.position + range.count > array->itemCount)
		range.count = array->itemCount - range.position;
	sub = WMCreateArray(range.count);
	memcpy(sub->items, array->items + range.position, sizeof(void *) * (size_t)range.count);
	sub->itemCount = range.count;
	return sub;
}

void *WMArrayFirst(WMArray *array, WMArrayIterator *iter)
{
	if (array == NULL || array->itemCount == 0) {
		*iter = WM_NOTFOUND;
		return NULL;
	}
	*iter = 0;
	return array->items[0];
}

void *WMArrayLast(WMArray *array, WMArrayIterator *iter)
{
	if (array == NULL || array->itemCount == 0) {
		*iter = WM_NOTFOUND;
		return NULL;
	}
	*iter = array->itemCount - 1;
	return array->items[*iter];
}

void *WMArrayNext(WMArray *array, WMArrayIterator *iter)
{
	if (*iter >= 0 && *iter < array->itemCount - 1)
		return array->items[++(*iter)];
	*iter = WM_NOTFOUND;
	return NULL;
}

void *WMArrayPrevious(WMArray *array, WMArrayIterator *iter)
{
	if (*iter > 0 && *iter < array->itemCount)
		return array->items[--(*iter)];
	*iter = WM_NOTFOUND;
	return NULL;
}
