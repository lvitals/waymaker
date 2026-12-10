/*
 * woff.c -- WOFF 1.0 unpacked to the sfnt it wraps (woffP.h)
 *
 * WOFF File Format 1.0 (W3C Recommendation, 2012): a 44 byte header, a
 * directory of 20 bytes a table (its tag, where it is, its length packed
 * and unpacked, its checksum), the tables each zlib compressed (RFC 1950)
 * when that made it shorter. The sfnt made of it: the offset table of
 * OpenType (5.1), a record of 16 bytes a table in the directory's order
 * (which WOFF keeps sorted by tag), then the tables, each on a four byte
 * boundary. The metadata and private blocks are not part of the font.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "woffP.h"

#include "webbaseP.h"

#include <stdint.h>
#include <string.h>

#define WOFF_HEADER 44
#define WOFF_ENTRY 20
#define SFNT_HEADER 12
#define SFNT_RECORD 16
#define ZLIB_HEADER 2		/* CMF and FLG before the deflate stream (RFC 1950, 2.2) */
#define ZLIB_DEFLATE 8		/* the compression method of CMF's low four bits */
#define ALIGNMENT 4

static uint32_t get32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static unsigned get16(const unsigned char *p)
{
	return (unsigned)p[0] << 8 | p[1];
}

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static size_t padded(size_t n)
{
	return (n + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

W_FontKind W_FontKindOf(const unsigned char *bytes, size_t size)
{
	uint32_t tag;

	if (size < 4)
		return W_FontUnknown;
	if (memcmp(bytes, "wOFF", 4) == 0)
		return W_FontWOFF;
	if (memcmp(bytes, "wOF2", 4) == 0)
		return W_FontWOFF2;
	/* TrueType outlines (1.0, "true"), CFF ("OTTO"), a collection ("ttcf") */
	tag = get32(bytes);
	if (tag == 0x00010000u || memcmp(bytes, "true", 4) == 0 || memcmp(bytes, "OTTO", 4) == 0
	    || memcmp(bytes, "ttcf", 4) == 0)
		return W_FontSFNT;
	return W_FontUnknown;
}

unsigned char *W_UnpackWOFF(const SXPlatform *platform, const unsigned char *bytes, size_t size, size_t *outSize)
{
	unsigned tables, entrySelector = 0, searchRange = 1;
	size_t total, at;
	unsigned char *out;

	if (W_FontKindOf(bytes, size) != W_FontWOFF || size < WOFF_HEADER)
		return NULL;
	tables = get16(bytes + 12);
	if (tables == 0 || WOFF_HEADER + (size_t)tables * WOFF_ENTRY > size)
		return NULL;
	/* the sfnt's size, each table's unpacked length bounded so that the sum cannot run over */
	total = SFNT_HEADER + (size_t)tables * SFNT_RECORD;
	for (unsigned i = 0; i < tables; i++) {
		const unsigned char *e = bytes + WOFF_HEADER + (size_t)i * WOFF_ENTRY;
		uint32_t offset = get32(e + 4), packed = get32(e + 8), length = get32(e + 12);

		if (offset > size || packed > size - offset || packed > length || length > W_FONT_MAX_BYTES)
			return NULL;
		total += padded(length);
		if (total > W_FONT_MAX_BYTES)
			return NULL;
	}
	out = SX_Alloc(total);
	memset(out, 0, total);
	/* the offset table: the largest power of two not above the count, and what OpenType derives from it */
	while (searchRange * 2 <= tables) {
		searchRange *= 2;
		entrySelector++;
	}
	put32(out, get32(bytes + 4));	/* the flavor: the sfnt version */
	put16(out + 4, tables);
	put16(out + 6, searchRange * SFNT_RECORD);
	put16(out + 8, entrySelector);
	put16(out + 10, tables * SFNT_RECORD - searchRange * SFNT_RECORD);
	at = SFNT_HEADER + (size_t)tables * SFNT_RECORD;
	for (unsigned i = 0; i < tables; i++) {
		const unsigned char *e = bytes + WOFF_HEADER + (size_t)i * WOFF_ENTRY;
		uint32_t offset = get32(e + 4), packed = get32(e + 8), length = get32(e + 12);
		unsigned char *record = out + SFNT_HEADER + (size_t)i * SFNT_RECORD;

		if (packed == length) {
			memcpy(out + at, bytes + offset, length);
		} else {
			/* zlib: its two byte header, then a raw deflate stream (its Adler-32 after it is not read) */
			const unsigned char *z = bytes + offset;
			unsigned char *table;
			size_t got = 0;

			if (platform == NULL || platform->inflate == NULL || packed < ZLIB_HEADER
			    || (z[0] & 0x0F) != ZLIB_DEFLATE || (z[0] << 8 | z[1]) % 31 != 0 || (z[1] & 0x20)) {
				SX_Free(out);
				return NULL;
			}
			table = platform->inflate(platform->data, z + ZLIB_HEADER, packed - ZLIB_HEADER, length, &got,
						  NULL);
			if (table == NULL || got != length) {
				SX_Free(table);
				SX_Free(out);
				return NULL;
			}
			memcpy(out + at, table, length);
			SX_Free(table);
		}
		memcpy(record, e, 4);			/* tag */
		put32(record + 4, get32(e + 16));	/* checksum */
		put32(record + 8, (uint32_t)at);
		put32(record + 12, length);
		at += padded(length);
	}
	*outSize = total;
	return out;
}
