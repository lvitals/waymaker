/*
 * test_webbase.c -- the web engine's own base (webbase.c): memory,
 * string copies, UTF-8 and the string table
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "webbaseP.h"

#include <stdio.h>
#include <string.h>

static void testMemory(void)
{
	unsigned char *p = SX_Alloc(64);
	size_t i, zero = 1;
	char *s;

	for (i = 0; i < 64; i++)
		zero = zero && p[i] == 0;
	CHECK(zero);
	p[63] = 7;
	p = SX_Realloc(p, 4096);
	CHECK(p[63] == 7);
	CHECK(SX_Realloc(p, 0) == NULL);
	p = SX_Alloc(0);
	CHECK(p != NULL);
	SX_Free(p);
	SX_Free(NULL);

	s = SX_Strdup("sextant");
	CHECK_STR(s, "sextant");
	SX_Free(s);
	CHECK(SX_Strdup(NULL) == NULL);
	s = SX_Strndup("sextant", 3);
	CHECK_STR(s, "sex");
	SX_Free(s);
	s = SX_Strndup("ab", 10);
	CHECK_STR(s, "ab");
	SX_Free(s);
	CHECK(SX_Strndup(NULL, 3) == NULL);
}

static void checkDecoded(const char *bytes, size_t len, unsigned expected, int taken)
{
	unsigned cp = 1;

	CHECK(SX_Utf8Decode(bytes, len, &cp) == taken);
	CHECK(cp == expected);
}

static void testUtf8(void)
{
	checkDecoded("", 0, 0, 0);
	checkDecoded("A", 1, 'A', 1);
	checkDecoded("\xC3\xA9", 2, 0xE9, 2);
	checkDecoded("\xE2\x82\xAC", 3, 0x20AC, 3);
	checkDecoded("\xF0\x9F\x98\x80", 4, 0x1F600, 4);
	/* a stray continuation byte, a cut sequence, a bad continuation */
	checkDecoded("\x80", 1, 0xFFFD, 1);
	checkDecoded("\xE2\x82", 2, 0xFFFD, 1);
	checkDecoded("\xE2\x41\x41", 3, 0xFFFD, 1);
	checkDecoded("\xE2\x82\x41", 3, 0xFFFD, 2);
	/* overlong forms, a surrogate, past U+10FFFF */
	checkDecoded("\xC0\xAF", 2, 0xFFFD, 2);
	checkDecoded("\xE0\x80\xAF", 3, 0xFFFD, 3);
	checkDecoded("\xED\xA0\x80", 3, 0xFFFD, 3);
	checkDecoded("\xF4\x90\x80\x80", 4, 0xFFFD, 4);
	checkDecoded("\xF8\x88\x80\x80\x80", 5, 0xFFFD, 1);
}

static void testStringTable(void)
{
	SX_StringTable *table = SX_NewStringTable();
	static char keys[1000][8];
	char probe[8], other[] = "k5";
	int i, found = 1;

	CHECK(SX_StringTableGet(table, "none") == NULL);
	/* grows past its first size, every key still found */
	for (i = 0; i < 1000; i++) {
		snprintf(keys[i], sizeof(keys[i]), "k%d", i);
		SX_StringTableSet(table, keys[i], &keys[i]);
	}
	for (i = 0; i < 1000; i++) {
		snprintf(probe, sizeof(probe), "k%d", i);
		found = found && SX_StringTableGet(table, probe) == &keys[i];
	}
	CHECK(found);
	CHECK(SX_StringTableGet(table, "k1000") == NULL);
	CHECK(SX_StringTableGet(table, "") == NULL);
	/* an equal key replaces the entry */
	SX_StringTableSet(table, other, other);
	CHECK(SX_StringTableGet(table, "k5") == other);
	CHECK(SX_StringTableGet(table, "k6") == &keys[6]);
	SX_StringTableSet(table, "", keys);
	CHECK(SX_StringTableGet(table, "") == keys);
	SX_FreeStringTable(table);
	SX_FreeStringTable(NULL);
}

int main(void)
{
	RUN(testMemory);
	RUN(testUtf8);
	RUN(testStringTable);
	return testsDone();
}
