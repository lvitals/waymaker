/*
 * proplist.c -- property lists in the GNUstep/OpenStep text format
 *
 *   string      foo   or   "quoted \"string\"\n"
 *   data        <0fbd 7778>
 *   array       (item, item, ...)
 *   dictionary  {key = value; key = value;}
 *
 * Dictionary keys compare case-insensitively, as in Window Maker.
 * Dictionaries keep insertion order, so files are written back in the
 * order they were read.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum {
	WPLString = 0x57504c01,
	WPLData = 0x57504c02,
	WPLArray = 0x57504c03,
	WPLDictionary = 0x57504c04
} WPLType;

typedef struct {
	WMPropList **keys;
	WMPropList **values;
	int count;
	int capacity;
	int *slots;	/* the positions (+ 1, 0 empty) by the hash of their keys; NULL while small */
	int nslots;	/* a power of two, over twice count */
} PLDict;

/* up to so many keys a dictionary is searched in order, with no index to keep */
#define DICT_INDEXED 8

struct W_PropList {
	WPLType type;
	int retainCount;
	union {
		char *string;
		WMData *data;
		WMArray *array;
		PLDict dict;
	} d;
};

/* ------------------------------------------------------------------ */

static WMPropList *newPL(WPLType type)
{
	WMPropList *plist = wmalloc(sizeof(WMPropList));

	plist->type = type;
	plist->retainCount = 1;
	return plist;
}

WMPropList *WMCreatePLString(const char *str)
{
	WMPropList *plist;

	if (str == NULL)
		return NULL;
	plist = newPL(WPLString);
	plist->d.string = wstrdup(str);
	return plist;
}

WMPropList *WMCreatePLData(WMData *data)
{
	WMPropList *plist;

	if (data == NULL)
		return NULL;
	plist = newPL(WPLData);
	plist->d.data = WMRetainData(data);
	return plist;
}

WMPropList *WMCreatePLDataWithBytes(const unsigned char *bytes, unsigned length)
{
	WMPropList *plist;

	if (bytes == NULL)
		return NULL;
	plist = newPL(WPLData);
	plist->d.data = WMCreateDataWithBytes(bytes, length);
	return plist;
}

WMPropList *WMCreatePLDataWithBytesNoCopy(unsigned char *bytes, unsigned length,
					   WMFreeDataProc *destructor)
{
	WMPropList *plist = WMCreatePLDataWithBytes(bytes, length);

	if (destructor)
		destructor(bytes);
	return plist;
}

WMPropList *WMCreatePLArray(WMPropList *elem, ...)
{
	WMPropList *plist = newPL(WPLArray);
	va_list ap;

	plist->d.array = WMCreateArray(4);
	if (elem == NULL)
		return plist;
	WMAddToArray(plist->d.array, WMRetainPropList(elem));
	va_start(ap, elem);
	for (;;) {
		WMPropList *next = va_arg(ap, WMPropList *);

		if (next == NULL)
			break;
		WMAddToArray(plist->d.array, WMRetainPropList(next));
	}
	va_end(ap);
	return plist;
}

static int dictFind(PLDict *dict, WMPropList *key);
static void dictPut(PLDict *dict, WMPropList *key, WMPropList *value);

WMPropList *WMCreatePLDictionary(WMPropList *key, WMPropList *value, ...)
{
	WMPropList *plist = newPL(WPLDictionary);
	va_list ap;

	if (key == NULL || value == NULL)
		return plist;
	dictPut(&plist->d.dict, key, value);
	va_start(ap, value);
	for (;;) {
		WMPropList *k = va_arg(ap, WMPropList *), *v;

		if (k == NULL)
			break;
		v = va_arg(ap, WMPropList *);
		if (v == NULL)
			break;
		dictPut(&plist->d.dict, k, v);
	}
	va_end(ap);
	return plist;
}

WMPropList *WMRetainPropList(WMPropList *plist)
{
	if (plist)
		plist->retainCount++;
	return plist;
}

void WMReleasePropList(WMPropList *plist)
{
	int i;

	if (plist == NULL || --plist->retainCount > 0)
		return;

	switch (plist->type) {
	case WPLString:
		wfree(plist->d.string);
		break;
	case WPLData:
		WMReleaseData(plist->d.data);
		break;
	case WPLArray:
		for (i = 0; i < WMGetArrayItemCount(plist->d.array); i++)
			WMReleasePropList(WMGetFromArray(plist->d.array, i));
		WMFreeArray(plist->d.array);
		break;
	case WPLDictionary:
		for (i = 0; i < plist->d.dict.count; i++) {
			WMReleasePropList(plist->d.dict.keys[i]);
			WMReleasePropList(plist->d.dict.values[i]);
		}
		wfree(plist->d.dict.keys);
		wfree(plist->d.dict.values);
		wfree(plist->d.dict.slots);
		break;
	}
	plist->type = 0;
	wfree(plist);
}

/* --- dictionary storage --------------------------------------------- */

/*
 * Keys compare as strcasecmp does: the hash folds the ASCII letters and
 * leaves out the other bytes, so keys equal in any locale hash the same.
 */
static unsigned keyHash(WMPropList *key)
{
	const unsigned char *c;
	unsigned h = 2166136261u;	/* FNV-1a */

	if (key->type != WPLString)
		return 0;
	for (c = (const unsigned char *)key->d.string; *c; c++)
		if (*c < 128)
			h = (h ^ (unsigned)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c)) * 16777619u;
	return h;
}

static void slotPut(PLDict *dict, int i)
{
	unsigned m = (unsigned)dict->nslots - 1, s = keyHash(dict->keys[i]) & m;

	while (dict->slots[s])
		s = (s + 1) & m;
	dict->slots[s] = i + 1;
}

/* the index made again for the keys there are now (none for a small dictionary) */
static void dictReindex(PLDict *dict)
{
	int i, n = 16;

	if (dict->count <= DICT_INDEXED) {
		wfree(dict->slots);
		dict->slots = NULL;
		dict->nslots = 0;
		return;
	}
	while (n <= dict->count * 2)
		n *= 2;
	if (n != dict->nslots) {
		wfree(dict->slots);
		dict->slots = wmalloc(sizeof(int) * (size_t)n);
		dict->nslots = n;
	} else {
		memset(dict->slots, 0, sizeof(int) * (size_t)n);
	}
	for (i = 0; i < dict->count; i++)
		slotPut(dict, i);
}

static int dictFind(PLDict *dict, WMPropList *key)
{
	int i;

	if (dict->slots) {
		unsigned m = (unsigned)dict->nslots - 1, s = keyHash(key) & m;

		for (; dict->slots[s]; s = (s + 1) & m)
			if (WMIsPropListEqualTo(dict->keys[dict->slots[s] - 1], key))
				return dict->slots[s] - 1;
		return -1;
	}
	for (i = 0; i < dict->count; i++)
		if (WMIsPropListEqualTo(dict->keys[i], key))
			return i;
	return -1;
}

static void dictPut(PLDict *dict, WMPropList *key, WMPropList *value)
{
	int i = dictFind(dict, key);

	WMRetainPropList(value);
	if (i >= 0) {
		WMReleasePropList(dict->values[i]);
		dict->values[i] = value;
		return;
	}
	if (dict->count == dict->capacity) {
		dict->capacity = dict->capacity ? dict->capacity * 2 : 8;
		dict->keys = wrealloc(dict->keys, sizeof(WMPropList *) * (size_t)dict->capacity);
		dict->values = wrealloc(dict->values, sizeof(WMPropList *) * (size_t)dict->capacity);
	}
	dict->keys[dict->count] = WMRetainPropList(key);
	dict->values[dict->count] = value;
	dict->count++;
	if (dict->slots && dict->count * 2 < dict->nslots)
		slotPut(dict, dict->count - 1);
	else if (dict->count > DICT_INDEXED)
		dictReindex(dict);
}

static void dictRemoveAt(PLDict *dict, int i)
{
	WMReleasePropList(dict->keys[i]);
	WMReleasePropList(dict->values[i]);
	memmove(dict->keys + i, dict->keys + i + 1, sizeof(WMPropList *) * (size_t)(dict->count - i - 1));
	memmove(dict->values + i, dict->values + i + 1,
		sizeof(WMPropList *) * (size_t)(dict->count - i - 1));
	dict->count--;
	if (dict->slots)
		dictReindex(dict);	/* the positions after it moved */
}

static void dictClear(PLDict *dict)
{
	int i;

	for (i = 0; i < dict->count; i++) {
		WMReleasePropList(dict->keys[i]);
		WMReleasePropList(dict->values[i]);
	}
	dict->count = 0;
	dictReindex(dict);
}

/* --- mutation --------------------------------------------------------- */

void WMInsertInPLArray(WMPropList *plist, int index, WMPropList *item)
{
	if (plist == NULL || plist->type != WPLArray || item == NULL)
		return;
	WMInsertInArray(plist->d.array, index, WMRetainPropList(item));
}

void WMAddToPLArray(WMPropList *plist, WMPropList *item)
{
	if (plist == NULL || plist->type != WPLArray || item == NULL)
		return;
	WMAddToArray(plist->d.array, WMRetainPropList(item));
}

void WMDeleteFromPLArray(WMPropList *plist, int index)
{
	WMPropList *item;

	if (plist == NULL || plist->type != WPLArray)
		return;
	item = WMGetFromArray(plist->d.array, index);
	if (item) {
		WMDeleteFromArray(plist->d.array, index);
		WMReleasePropList(item);
	}
}

void WMRemoveFromPLArray(WMPropList *plist, WMPropList *item)
{
	int i;

	if (plist == NULL || plist->type != WPLArray)
		return;
	for (i = 0; i < WMGetArrayItemCount(plist->d.array); i++) {
		if (WMIsPropListEqualTo(item, WMGetFromArray(plist->d.array, i))) {
			WMDeleteFromPLArray(plist, i);
			return;
		}
	}
}

void WMPutInPLDictionary(WMPropList *plist, WMPropList *key, WMPropList *value)
{
	if (plist == NULL || plist->type != WPLDictionary || key == NULL || value == NULL)
		return;
	dictPut(&plist->d.dict, key, value);
}

void WMRemoveFromPLDictionary(WMPropList *plist, WMPropList *key)
{
	int i;

	if (plist == NULL || plist->type != WPLDictionary || key == NULL)
		return;
	i = dictFind(&plist->d.dict, key);
	if (i >= 0)
		dictRemoveAt(&plist->d.dict, i);
}

WMPropList *WMMergePLDictionaries(WMPropList *dest, WMPropList *source, Bool recursive)
{
	int i;

	if (dest == NULL || source == NULL || dest->type != WPLDictionary ||
	    source->type != WPLDictionary || dest == source)
		return dest;

	for (i = 0; i < source->d.dict.count; i++) {
		WMPropList *key = source->d.dict.keys[i];
		WMPropList *value = source->d.dict.values[i];
		WMPropList *dvalue = WMGetFromPLDictionary(dest, key);

		if (recursive && dvalue && WMIsPLDictionary(dvalue) && WMIsPLDictionary(value)) {
			WMMergePLDictionaries(dvalue, value, True);
		} else {
			WMPropList *copy = WMDeepCopyPropList(value);

			WMPutInPLDictionary(dest, key, copy);
			WMReleasePropList(copy);
		}
	}
	return dest;
}

WMPropList *WMSubtractPLDictionaries(WMPropList *dest, WMPropList *source, Bool recursive)
{
	int i;

	if (dest == NULL || source == NULL || dest->type != WPLDictionary ||
	    source->type != WPLDictionary)
		return dest;
	if (dest == source) {
		dictClear(&dest->d.dict);
		return dest;
	}
	for (i = 0; i < source->d.dict.count; i++) {
		WMPropList *key = source->d.dict.keys[i];
		WMPropList *value = source->d.dict.values[i];
		WMPropList *dvalue = WMGetFromPLDictionary(dest, key);

		if (dvalue == NULL)
			continue;
		if (WMIsPropListEqualTo(value, dvalue)) {
			WMRemoveFromPLDictionary(dest, key);
		} else if (recursive && WMIsPLDictionary(value) && WMIsPLDictionary(dvalue)) {
			WMSubtractPLDictionaries(dvalue, value, True);
		}
	}
	return dest;
}

/* --- queries ----------------------------------------------------------- */

int WMGetPropListItemCount(WMPropList *plist)
{
	if (plist == NULL)
		return 0;
	switch (plist->type) {
	case WPLArray:
		return WMGetArrayItemCount(plist->d.array);
	case WPLDictionary:
		return plist->d.dict.count;
	default:
		return 0;
	}
}

Bool WMIsPLString(WMPropList *plist)
{
	return plist && plist->type == WPLString;
}

Bool WMIsPLData(WMPropList *plist)
{
	return plist && plist->type == WPLData;
}

Bool WMIsPLArray(WMPropList *plist)
{
	return plist && plist->type == WPLArray;
}

Bool WMIsPLDictionary(WMPropList *plist)
{
	return plist && plist->type == WPLDictionary;
}

Bool WMIsPropListEqualTo(WMPropList *plist, WMPropList *other)
{
	int i;

	if (plist == other)
		return True;
	if (plist == NULL || other == NULL || plist->type != other->type)
		return False;

	switch (plist->type) {
	case WPLString:
		return strcasecmp(plist->d.string, other->d.string) == 0;
	case WPLData:
		return WMIsDataEqualToData(plist->d.data, other->d.data);
	case WPLArray:
		if (WMGetArrayItemCount(plist->d.array) != WMGetArrayItemCount(other->d.array))
			return False;
		for (i = 0; i < WMGetArrayItemCount(plist->d.array); i++)
			if (!WMIsPropListEqualTo(WMGetFromArray(plist->d.array, i),
						 WMGetFromArray(other->d.array, i)))
				return False;
		return True;
	case WPLDictionary:
		if (plist->d.dict.count != other->d.dict.count)
			return False;
		for (i = 0; i < plist->d.dict.count; i++) {
			WMPropList *v = WMGetFromPLDictionary(other, plist->d.dict.keys[i]);

			if (!WMIsPropListEqualTo(plist->d.dict.values[i], v))
				return False;
		}
		return True;
	}
	return False;
}

char *WMGetFromPLString(WMPropList *plist)
{
	return WMIsPLString(plist) ? plist->d.string : NULL;
}

WMData *WMGetFromPLData(WMPropList *plist)
{
	return WMIsPLData(plist) ? plist->d.data : NULL;
}

const unsigned char *WMGetPLDataBytes(WMPropList *plist)
{
	return WMIsPLData(plist) ? WMDataBytes(plist->d.data) : NULL;
}

int WMGetPLDataLength(WMPropList *plist)
{
	return WMIsPLData(plist) ? (int)WMGetDataLength(plist->d.data) : 0;
}

WMPropList *WMGetFromPLArray(WMPropList *plist, int index)
{
	return WMIsPLArray(plist) ? WMGetFromArray(plist->d.array, index) : NULL;
}

WMPropList *WMGetFromPLDictionary(WMPropList *plist, WMPropList *key)
{
	int i;

	if (!WMIsPLDictionary(plist) || key == NULL)
		return NULL;
	i = dictFind(&plist->d.dict, key);
	return i >= 0 ? plist->d.dict.values[i] : NULL;
}

WMPropList *WMGetPLDictionaryKeys(WMPropList *plist)
{
	WMPropList *keys;
	int i;

	if (!WMIsPLDictionary(plist))
		return NULL;
	keys = WMCreatePLArray(NULL);
	for (i = 0; i < plist->d.dict.count; i++)
		WMAddToPLArray(keys, plist->d.dict.keys[i]);
	return keys;
}

WMPropList *WMShallowCopyPropList(WMPropList *plist)
{
	WMPropList *copy;
	int i;

	if (plist == NULL)
		return NULL;
	switch (plist->type) {
	case WPLString:
		return WMCreatePLString(plist->d.string);
	case WPLData:
		copy = newPL(WPLData);
		copy->d.data = WMCreateDataWithData(plist->d.data);
		return copy;
	case WPLArray:
		copy = WMCreatePLArray(NULL);
		for (i = 0; i < WMGetArrayItemCount(plist->d.array); i++)
			WMAddToPLArray(copy, WMGetFromArray(plist->d.array, i));
		return copy;
	case WPLDictionary:
		copy = WMCreatePLDictionary(NULL, NULL);
		for (i = 0; i < plist->d.dict.count; i++)
			dictPut(&copy->d.dict, plist->d.dict.keys[i], plist->d.dict.values[i]);
		return copy;
	}
	return NULL;
}

WMPropList *WMDeepCopyPropList(WMPropList *plist)
{
	WMPropList *copy;
	int i;

	if (plist == NULL)
		return NULL;
	switch (plist->type) {
	case WPLString:
	case WPLData:
		return WMShallowCopyPropList(plist);
	case WPLArray:
		copy = WMCreatePLArray(NULL);
		for (i = 0; i < WMGetArrayItemCount(plist->d.array); i++) {
			WMPropList *item = WMDeepCopyPropList(WMGetFromArray(plist->d.array, i));

			WMAddToPLArray(copy, item);
			WMReleasePropList(item);
		}
		return copy;
	case WPLDictionary:
		copy = WMCreatePLDictionary(NULL, NULL);
		for (i = 0; i < plist->d.dict.count; i++) {
			WMPropList *k = WMDeepCopyPropList(plist->d.dict.keys[i]);
			WMPropList *v = WMDeepCopyPropList(plist->d.dict.values[i]);

			dictPut(&copy->d.dict, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
		}
		return copy;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Parser                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *src;
	size_t pos;
	int line;
	const char *filename;
	Bool failed;
} PLParser;

static void parseError(PLParser *p, const char *msg)
{
	if (p->failed)
		return;
	p->failed = True;
	if (p->filename)
		wwarning("syntax error in %s, line %i: %s", p->filename, p->line, msg);
	else
		wwarning("syntax error in property list, line %i: %s", p->line, msg);
}

static int peekc(PLParser *p)
{
	return (unsigned char)p->src[p->pos];
}

static int getc_(PLParser *p)
{
	int c = (unsigned char)p->src[p->pos];

	if (c == 0)
		return 0;
	p->pos++;
	if (c == '\n')
		p->line++;
	return c;
}

static Bool isUnquotedChar(int c)
{
	return isalnum(c) || c == '.' || c == '_' || c == '/' || c == '+' || c == '-' ||
		c == '$' || c == ':' || c >= 0x80;
}

static void skipSpaceAndComments(PLParser *p)
{
	for (;;) {
		int c = peekc(p);

		if (c == 0)
			return;
		if (isspace(c)) {
			getc_(p);
			continue;
		}
		if (c == '/' && p->src[p->pos + 1] == '/') {
			while (peekc(p) && peekc(p) != '\n')
				getc_(p);
			continue;
		}
		if (c == '/' && p->src[p->pos + 1] == '*') {
			getc_(p);
			getc_(p);
			while (peekc(p) && !(peekc(p) == '*' && p->src[p->pos + 1] == '/'))
				getc_(p);
			if (peekc(p) == 0) {
				parseError(p, "unterminated comment");
				return;
			}
			getc_(p);
			getc_(p);
			continue;
		}
		return;
	}
}

static WMPropList *parseValue(PLParser *p);

static WMPropList *parseQuoted(PLParser *p)
{
	WMData *buf = WMCreateDataWithCapacity(32);
	WMPropList *plist;
	char zero = 0;

	getc_(p);	/* opening quote */
	for (;;) {
		int c = getc_(p);
		char ch;

		if (c == 0) {
			parseError(p, "unterminated string");
			WMReleaseData(buf);
			return NULL;
		}
		if (c == '"')
			break;
		if (c == '\\') {
			c = getc_(p);
			switch (c) {
			case 'a': c = '\a'; break;
			case 'b': c = '\b'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'n': c = '\n'; break;
			case 'v': c = '\v'; break;
			case 'f': c = '\f'; break;
			case 'e': c = 27; break;
			case 'U': {
				unsigned cp = 0;
				int k;
				char enc[4];
				int n;

				for (k = 0; k < 4 && isxdigit(peekc(p)); k++) {
					int d = getc_(p);

					cp = cp * 16 + (unsigned)(isdigit(d) ? d - '0' : tolower(d) - 'a' + 10);
				}
				n = wutf8_encode(cp, enc);
				WMAppendDataBytes(buf, enc, (unsigned)n);
				continue;
			}
			case 0:
				parseError(p, "unterminated string");
				WMReleaseData(buf);
				return NULL;
			default:
				if (c >= '0' && c <= '7') {
					int k, v = c - '0';

					for (k = 0; k < 2 && peekc(p) >= '0' && peekc(p) <= '7'; k++)
						v = v * 8 + (getc_(p) - '0');
					c = v & 0xFF;
				}
				break;
			}
		}
		ch = (char)c;
		WMAppendDataBytes(buf, &ch, 1);
	}
	WMAppendDataBytes(buf, &zero, 1);
	plist = WMCreatePLString(WMDataBytes(buf));
	WMReleaseData(buf);
	return plist;
}

static WMPropList *parseUnquoted(PLParser *p)
{
	size_t start = p->pos;
	char *s;
	WMPropList *plist;

	while (isUnquotedChar(peekc(p)))
		getc_(p);
	s = wstrndup(p->src + start, p->pos - start);
	plist = WMCreatePLString(s);
	wfree(s);
	return plist;
}

static int hexValue(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = tolower(c);
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

static WMPropList *parseData(PLParser *p)
{
	WMData *data = WMCreateDataWithCapacity(16);
	WMPropList *plist;

	getc_(p);	/* < */
	for (;;) {
		int hi, lo;
		unsigned char byte;

		skipSpaceAndComments(p);
		if (peekc(p) == '>') {
			getc_(p);
			break;
		}
		hi = hexValue(getc_(p));
		skipSpaceAndComments(p);
		lo = hexValue(getc_(p));
		if (hi < 0 || lo < 0) {
			parseError(p, "invalid data, expected hexadecimal digits");
			WMReleaseData(data);
			return NULL;
		}
		byte = (unsigned char)(hi * 16 + lo);
		WMAppendDataBytes(data, &byte, 1);
	}
	plist = WMCreatePLData(data);
	WMReleaseData(data);
	return plist;
}

static WMPropList *parseArray(PLParser *p)
{
	WMPropList *array = WMCreatePLArray(NULL);

	getc_(p);	/* ( */
	skipSpaceAndComments(p);
	if (peekc(p) == ')') {
		getc_(p);
		return array;
	}
	for (;;) {
		WMPropList *item;

		skipSpaceAndComments(p);
		if (peekc(p) == ')') {	/* trailing comma */
			getc_(p);
			break;
		}
		item = parseValue(p);
		if (item == NULL) {
			WMReleasePropList(array);
			return NULL;
		}
		WMAddToPLArray(array, item);
		WMReleasePropList(item);
		skipSpaceAndComments(p);
		if (peekc(p) == ',') {
			getc_(p);
			continue;
		}
		if (peekc(p) == ')') {
			getc_(p);
			break;
		}
		parseError(p, "expected ',' or ')' in array");
		WMReleasePropList(array);
		return NULL;
	}
	return array;
}

static WMPropList *parseDictionary(PLParser *p)
{
	WMPropList *dict = WMCreatePLDictionary(NULL, NULL);

	getc_(p);	/* { */
	for (;;) {
		WMPropList *key, *value;

		skipSpaceAndComments(p);
		if (peekc(p) == '}') {
			getc_(p);
			break;
		}
		key = parseValue(p);
		if (key == NULL) {
			WMReleasePropList(dict);
			return NULL;
		}
		if (!WMIsPLString(key) && !WMIsPLData(key)) {
			parseError(p, "dictionary keys must be strings or data");
			WMReleasePropList(key);
			WMReleasePropList(dict);
			return NULL;
		}
		skipSpaceAndComments(p);
		if (getc_(p) != '=') {
			parseError(p, "expected '=' in dictionary");
			WMReleasePropList(key);
			WMReleasePropList(dict);
			return NULL;
		}
		value = parseValue(p);
		if (value == NULL) {
			WMReleasePropList(key);
			WMReleasePropList(dict);
			return NULL;
		}
		WMPutInPLDictionary(dict, key, value);
		WMReleasePropList(key);
		WMReleasePropList(value);
		skipSpaceAndComments(p);
		if (peekc(p) == ';') {
			getc_(p);
		} else if (peekc(p) != '}') {
			parseError(p, "expected ';' or '}' in dictionary");
			WMReleasePropList(dict);
			return NULL;
		}
	}
	return dict;
}

static WMPropList *parseValue(PLParser *p)
{
	int c;

	skipSpaceAndComments(p);
	if (p->failed)
		return NULL;
	c = peekc(p);
	switch (c) {
	case 0:
		parseError(p, "unexpected end of input");
		return NULL;
	case '"':
		return parseQuoted(p);
	case '<':
		return parseData(p);
	case '(':
		return parseArray(p);
	case '{':
		return parseDictionary(p);
	default:
		if (isUnquotedChar(c))
			return parseUnquoted(p);
		parseError(p, "unexpected character");
		return NULL;
	}
}

static WMPropList *parseText(const char *text, const char *filename)
{
	PLParser p;
	WMPropList *plist;

	p.src = text;
	p.pos = 0;
	p.line = 1;
	p.filename = filename;
	p.failed = False;
	plist = parseValue(&p);
	if (plist) {
		skipSpaceAndComments(&p);
		if (peekc(&p) != 0) {
			parseError(&p, "extra data after end of property list");
			WMReleasePropList(plist);
			return NULL;
		}
	}
	return plist;
}

WMPropList *WMCreatePropListFromDescription(const char *desc)
{
	if (desc == NULL)
		return NULL;
	return parseText(desc, NULL);
}

static char *readStream(FILE *f)
{
	WMData *data = WMCreateDataWithCapacity(4096);
	char buf[4096];
	size_t n;
	char *text;

	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		WMAppendDataBytes(data, buf, (unsigned)n);
	text = wmalloc(WMGetDataLength(data) + 1);
	WMGetDataBytes(data, text);
	text[WMGetDataLength(data)] = 0;
	WMReleaseData(data);
	return text;
}

WMPropList *WMReadPropListFromFile(const char *file)
{
	FILE *f = fopen(file, "rb");
	char *text;
	WMPropList *plist;

	if (f == NULL)
		return NULL;
	text = readStream(f);
	fclose(f);
	plist = parseText(text, file);
	wfree(text);
	return plist;
}

WMPropList *WMReadPropListFromPipe(const char *command)
{
	FILE *f = popen(command, "r");
	char *text;
	WMPropList *plist;

	if (f == NULL) {
		wsyserror("could not run %s", command);
		return NULL;
	}
	text = readStream(f);
	pclose(f);
	plist = parseText(text, command);
	wfree(text);
	return plist;
}

/* ------------------------------------------------------------------ */
/* Writer                                                             */
/* ------------------------------------------------------------------ */

static Bool needsQuotes(const char *s)
{
	if (*s == 0)
		return True;
	/* the same conservative set the original writer leaves unquoted */
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (!(c < 0x80 && (isalnum(c) || c == '.' || c == '_' || c == '/' || c == '+')))
			return True;
	}
	return False;
}

static char *stringDescription(const char *s)
{
	WMData *buf;
	char *out;
	char zero = 0;

	if (!needsQuotes(s))
		return wstrdup(s);

	buf = WMCreateDataWithCapacity((unsigned)strlen(s) + 8);
	WMAppendDataBytes(buf, "\"", 1);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		char esc[8];
		const char *e = NULL;

		switch (c) {
		case '"': e = "\\\""; break;
		case '\\': e = "\\\\"; break;
		case '\n': e = "\\n"; break;
		case '\t': e = "\\t"; break;
		case '\r': e = "\\r"; break;
		case '\a': e = "\\a"; break;
		case '\b': e = "\\b"; break;
		case '\f': e = "\\f"; break;
		case '\v': e = "\\v"; break;
		default:
			if (c < 0x20 || c == 0x7F) {
				snprintf(esc, sizeof(esc), "\\%03o", c);
				e = esc;
			}
			break;
		}
		if (e)
			WMAppendDataBytes(buf, e, (unsigned)strlen(e));
		else
			WMAppendDataBytes(buf, s, 1);
	}
	WMAppendDataBytes(buf, "\"", 1);
	WMAppendDataBytes(buf, &zero, 1);
	out = wstrdup(WMDataBytes(buf));
	WMReleaseData(buf);
	return out;
}

static void appendStr(WMData *out, const char *s)
{
	WMAppendDataBytes(out, s, (unsigned)strlen(s));
}

static void appendIndent(WMData *out, int level)
{
	int i;

	for (i = 0; i < level; i++)
		appendStr(out, "  ");
}

static void describe(WMData *out, WMPropList *plist, Bool indented, int level)
{
	int i, count;
	char *s;

	switch (plist->type) {
	case WPLString:
		s = stringDescription(plist->d.string);
		appendStr(out, s);
		wfree(s);
		break;
	case WPLData: {
		const unsigned char *bytes = WMDataBytes(plist->d.data);
		unsigned n = WMGetDataLength(plist->d.data), k;
		char hex[3];

		appendStr(out, "<");
		for (k = 0; k < n; k++) {
			if (k > 0 && k % 4 == 0)
				appendStr(out, " ");
			snprintf(hex, sizeof(hex), "%02x", bytes[k]);
			appendStr(out, hex);
		}
		appendStr(out, ">");
		break;
	}
	case WPLArray:
		count = WMGetArrayItemCount(plist->d.array);
		if (count == 0) {
			appendStr(out, "()");
			break;
		}
		appendStr(out, "(");
		for (i = 0; i < count; i++) {
			if (indented) {
				appendStr(out, "\n");
				appendIndent(out, level + 1);
			} else if (i > 0) {
				appendStr(out, " ");
			}
			describe(out, WMGetFromArray(plist->d.array, i), indented, level + 1);
			if (i < count - 1)
				appendStr(out, ",");
		}
		if (indented) {
			appendStr(out, "\n");
			appendIndent(out, level);
		}
		appendStr(out, ")");
		break;
	case WPLDictionary:
		count = plist->d.dict.count;
		if (count == 0) {
			appendStr(out, "{}");
			break;
		}
		appendStr(out, "{");
		for (i = 0; i < count; i++) {
			if (indented) {
				appendStr(out, "\n");
				appendIndent(out, level + 1);
			} else if (i > 0) {
				appendStr(out, " ");
			}
			describe(out, plist->d.dict.keys[i], indented, level + 1);
			appendStr(out, " = ");
			describe(out, plist->d.dict.values[i], indented, level + 1);
			appendStr(out, ";");
		}
		if (indented) {
			appendStr(out, "\n");
			appendIndent(out, level);
		}
		appendStr(out, "}");
		break;
	}
}

char *WMGetPropListDescription(WMPropList *plist, Bool indented)
{
	WMData *out;
	char *s, zero = 0;

	if (plist == NULL)
		return NULL;
	out = WMCreateDataWithCapacity(256);
	describe(out, plist, indented, 0);
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

Bool WMWritePropListToFile(WMPropList *plist, const char *path)
{
	char *desc, *tmp, *dir, *slash;
	FILE *f;
	Bool ok = True;

	if (plist == NULL || path == NULL)
		return False;

	dir = wstrdup(path);
	slash = strrchr(dir, '/');
	if (slash && slash != dir) {
		*slash = 0;
		wmkdirhier(dir);
	}
	wfree(dir);

	desc = WMGetPropListDescription(plist, True);
	tmp = wstrprintf("%s.%ld.tmp", path, (long)getpid());
	f = fopen(tmp, "wb");
	if (f == NULL) {
		wsyserror("could not open %s for writing", tmp);
		wfree(desc);
		wfree(tmp);
		return False;
	}
	if (fputs(desc, f) == EOF || fputc('\n', f) == EOF)
		ok = False;
	if (fflush(f) != 0 || fsync(fileno(f)) != 0)
		ok = False;
	if (fclose(f) != 0)
		ok = False;
	if (ok && rename(tmp, path) != 0) {
		wsyserror("could not rename %s to %s", tmp, path);
		ok = False;
	}
	if (!ok) {
		unlink(tmp);
		werror("could not write property list to %s", path);
	}
	wfree(desc);
	wfree(tmp);
	return ok;
}
