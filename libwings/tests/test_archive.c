/*
 * test_archive.c -- deflate, zlib, ZIP and tar
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <Quill/QLArchive.h>
#include <WINGs/WCompress.h>
#include <WINGs/WEngines.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char directory[] = "/tmp/test_archive.XXXXXX";

/* a reproducible sequence (a linear congruential generator) for incompressible data */
static unsigned char *randomBytes(size_t size, uint32_t seed)
{
	unsigned char *p = malloc(size ? size : 1);
	size_t i;

	for (i = 0; i < size; i++) {
		seed = seed * 1664525u + 1013904223u;
		p[i] = (unsigned char)(seed >> 24);
	}
	return p;
}

/* text that repeats with changes, as documents do */
static unsigned char *textBytes(size_t size)
{
	static const char *const words[] = { "page ", "comic ", "document ", "the ", "of ", "libwings ", "\n" };
	unsigned char *p = malloc(size ? size : 1);
	size_t i = 0, w = 0;

	while (i < size) {
		const char *word = words[(w * 7 + w / 3) % (sizeof(words) / sizeof(words[0]))];

		while (*word && i < size)
			p[i++] = (unsigned char)*word++;
		w++;
	}
	return p;
}

static int roundTrip(const unsigned char *data, size_t size, WMCompressLevel level, size_t *packedSize)
{
	size_t outSize = 0, back = 0, used = 0;
	unsigned char *packed = WMDeflate(data, size, level, &outSize);
	unsigned char *unpacked = packed ? WMInflate(packed, outSize, size, &back, &used) : NULL;
	int ok = unpacked && back == size && used == outSize && memcmp(unpacked, data, size) == 0;

	if (packedSize)
		*packedSize = outSize;
	free(packed);
	free(unpacked);
	return ok;
}

static void testChecksums(void)
{
	/* the check values of the CRC-32 and Adler-32 catalogues: "123456789" */
	CHECK(WMCrc32(WMCrc32Initial, "123456789", 9) == 0xcbf43926u);
	CHECK(WMAdler32(WMAdler32Initial, "Wikipedia", 9) == 0x11e60398u);
	/* in pieces as at once */
	CHECK(WMCrc32(WMCrc32(WMCrc32Initial, "1234", 4), "56789", 5) == 0xcbf43926u);
	CHECK(WMAdler32(WMAdler32(WMAdler32Initial, "Wiki", 4), "pedia", 5) == 0x11e60398u);
}

static void testDeflateRoundTrip(void)
{
	static const size_t sizes[] = { 0, 1, 2, 3, 258, 4096, 70000, 300000 };
	size_t i;
	int level;

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned char *text = textBytes(sizes[i]), *noise = randomBytes(sizes[i], (uint32_t)i + 1);

		for (level = WMCompressFastest; level <= WMCompressSmallest; level++) {
			size_t packed;

			CHECK(roundTrip(text, sizes[i], (WMCompressLevel)level, &packed));
			if (sizes[i] >= 4096)
				CHECK(packed < sizes[i] / 4);	/* text that repeats shrinks a lot */
			CHECK(roundTrip(noise, sizes[i], (WMCompressLevel)level, &packed));
			/* noise is stored: five bytes a block of 64 KiB at most, and the final block */
			CHECK(packed <= sizes[i] + 5 * (sizes[i] / 65535 + 1));
		}
		free(text);
		free(noise);
	}
}

static void testInflateLimits(void)
{
	size_t size = 100000, packedSize, out = 0;
	unsigned char *data = textBytes(size), *packed = WMDeflate(data, size, WMCompressDefault, &packedSize);
	unsigned char *prefix;

	/* a bound below what it gives fails, as a compression bomb would */
	CHECK(WMInflate(packed, packedSize, size - 1, &out, NULL) == NULL);
	/* the first bytes alone */
	prefix = WMInflatePrefix(packed, packedSize, 16, &out);
	CHECK(prefix != NULL);
	CHECK_INT(out, 16);
	CHECK(prefix && memcmp(prefix, data, 16) == 0);
	free(prefix);
	/* damaged: cut short */
	CHECK(WMInflate(packed, packedSize / 2, 0, &out, NULL) == NULL);
	free(packed);
	free(data);
}

static void testZlib(void)
{
	/* "hello hello hello" by zlib.compress at level 6 */
	static const unsigned char fromZlib[] = { 0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8,
						  0x40, 0x90, 0x00, 0x3a, 0x2e, 0x06, 0x7d };
	unsigned char *out, *packed;
	size_t size, packedSize;

	out = WMZlibDecompress(fromZlib, sizeof(fromZlib), 0, &size);
	CHECK(out != NULL);
	CHECK_INT(size, 17);
	CHECK(out && memcmp(out, "hello hello hello", 17) == 0);
	free(out);

	packed = WMZlibCompress("hello hello hello", 17, WMCompressDefault, &packedSize);
	CHECK(packed != NULL);
	CHECK(packed && ((unsigned)packed[0] << 8 | packed[1]) % 31 == 0);
	out = packed ? WMZlibDecompress(packed, packedSize, 0, &size) : NULL;
	CHECK(out && size == 17 && memcmp(out, "hello hello hello", 17) == 0);
	free(out);
	/* a wrong checksum is refused */
	if (packed) {
		packed[packedSize - 1] ^= 1;
		CHECK(WMZlibDecompress(packed, packedSize, 0, &size) == NULL);
	}
	free(packed);
}

/* the same text as LZMA and as LZMA2, by Python's lzma module (liblzma) at preset 6 */
static const char lzmaText[] = "LZMA in libwings: hello hello hello hello!\n";
static const unsigned char fromLiblzmaProperties[QLLzmaPropertiesSize] = { 0x5d, 0x00, 0x00, 0x80, 0x00 };
static const unsigned char fromLiblzma[] = {
	0x00, 0x26, 0x16, 0x85, 0xbc, 0x45, 0xf0, 0xfa, 0x17, 0x35, 0xc3, 0x1b, 0x92, 0x8b, 0xc7, 0xb8, 0x68, 0xdc, 0x5b,
	0xd4, 0x6a, 0x9b, 0xdd, 0x49, 0xbf, 0x78, 0x9a, 0x03, 0x0f, 0x59, 0x17, 0xdc, 0x8b, 0xff, 0xff, 0x9f, 0x12, 0x80,
	0x00
};
static const unsigned char fromLiblzma2[] = {
	0xe0, 0x00, 0x2a, 0x00, 0x20, 0x5d, 0x00, 0x26, 0x16, 0x85, 0xbc, 0x45, 0xf0, 0xfa, 0x17, 0x35, 0xc3, 0x1b, 0x92,
	0x8b, 0xc7, 0xb8, 0x68, 0xdc, 0x5b, 0xd4, 0x6a, 0x9b, 0xdd, 0x49, 0xbf, 0x78, 0x9a, 0x03, 0x0f, 0x58, 0x49, 0x58,
	0x00, 0x00
};
#define LZMA2_DICTIONARY_8MIB 22	/* (2 | 22 & 1) << (22 / 2 + 11) */

static void testLzma(void)
{
	size_t textLength = sizeof(lzmaText) - 1;
	unsigned char *out = QLLzmaDecode(fromLiblzmaProperties, fromLiblzma, sizeof(fromLiblzma), textLength);
	unsigned char damaged[sizeof(fromLiblzma)];

	CHECK(out && memcmp(out, lzmaText, textLength) == 0);
	free(out);
	out = QLLzma2Decode(LZMA2_DICTIONARY_8MIB, fromLiblzma2, sizeof(fromLiblzma2), textLength);
	CHECK(out && memcmp(out, lzmaText, textLength) == 0);
	free(out);
	/* a size the stream does not hold, a damaged stream, bad properties: refused, never past the buffer */
	CHECK(QLLzma2Decode(LZMA2_DICTIONARY_8MIB, fromLiblzma2, sizeof(fromLiblzma2), textLength + 1) == NULL);
	memcpy(damaged, fromLiblzma, sizeof(damaged));
	damaged[0] = 1;
	CHECK(QLLzmaDecode(fromLiblzmaProperties, damaged, sizeof(damaged), textLength) == NULL);
	for (size_t i = 1; i < sizeof(damaged); i++) {
		memcpy(damaged, fromLiblzma, sizeof(damaged));
		damaged[i] ^= 0x55;
		free(QLLzmaDecode(fromLiblzmaProperties, damaged, sizeof(damaged), textLength));
	}
	CHECK(QLLzma2Decode(UINT8_MAX, fromLiblzma2, sizeof(fromLiblzma2), textLength) == NULL);

	static const size_t sizes[] = { 0, 1, 2, 300, 70000, 1000000 };
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		for (int kind = 0; kind < 2; kind++) {
			unsigned char *data = kind ? randomBytes(sizes[i], 3) : textBytes(sizes[i]);

			for (int level = SXCompressFastest; level <= SXCompressSmallest; level++) {
				unsigned char properties[QLLzmaPropertiesSize];
				size_t packedSize = 0;
				unsigned char *packed = QLLzmaEncode(data, sizes[i], level, properties, &packedSize);
				unsigned char *back = packed ? QLLzmaDecode(properties, packed, packedSize, sizes[i]) : NULL;

				CHECK(back && memcmp(back, data, sizes[i]) == 0);
				/* text shrinks well; noise grows by the coder's overhead only */
				if (kind == 0 && sizes[i] >= 70000)
					CHECK(packedSize < sizes[i] / 20);
				if (kind == 1)
					CHECK(packedSize <= sizes[i] + sizes[i] / 50 + 16);
				free(packed);
				free(back);
			}
			free(data);
		}
	}
}

static char *pathIn(const char *name)
{
	size_t n = strlen(directory) + strlen(name) + 2;
	char *path = malloc(n);

	snprintf(path, n, "%s/%s", directory, name);
	return path;
}

/* an archive of a text, a binary and a folder, written then read back */
static void checkArchive(QLArchiveFormat format, const char *fileName)
{
	char *path = pathIn(fileName);
	size_t textSize = 50000, size;
	unsigned char *text = textBytes(textSize), *noise = randomBytes(3000, 7), *bytes;
	const char *longName = "a/very/long/path/that/does/not/fit/in/one/hundred/bytes/of/the/name/field/"
			       "so/it/needs/the/prefix/or/pax/entrée.txt";
	QLArchiveStatus status;
	QLArchiveWriter *w = QLCreateArchiveWriter(path, format, WMSextantPlatform(), &status);
	QLArchive *a;
	const QLArchiveEntry *e;
	int i;

	CHECK(w != NULL);
	if (w == NULL)
		return;
	CHECK_INT(QLAddArchiveFile(w, "mimetype", "application/test", 16, QLArchiveStore, 1000000000), QLArchiveOK);
	CHECK_INT(QLAddArchiveDirectory(w, "pages", 1000000000), QLArchiveOK);
	CHECK_INT(QLAddArchiveFile(w, "pages/text.txt", text, textSize, QLArchiveCompress, 1000000000), QLArchiveOK);
	CHECK_INT(QLAddArchiveFile(w, "pages/noise.bin", noise, 3000, QLArchiveCompress, 1000000000), QLArchiveOK);
	CHECK_INT(QLAddArchiveFile(w, longName, "x", 1, QLArchiveCompress, 1000000000), QLArchiveOK);
	CHECK_INT(QLAddArchiveFile(w, "empty", "", 0, QLArchiveCompress, 1000000000), QLArchiveOK);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);

	a = QLOpenArchive(path, WMSextantPlatform(), &status);
	CHECK_INT(status, QLArchiveOK);
	CHECK(a != NULL);
	if (a == NULL)
		return;
	CHECK_INT(QLGetArchiveFormat(a), format);
	CHECK_INT(QLArchiveEntryCount(a), 6);
	e = QLGetArchiveEntry(a, 1);
	CHECK_STR(e->name, "pages/");
	CHECK_INT(e->kind, QLArchiveEntryDirectory);
	e = QLGetArchiveEntry(a, 2);
	CHECK_STR(e->name, "pages/text.txt");
	CHECK_INT(e->size, textSize);
	CHECK(e->modified == 1000000000);
	if (format == QLArchiveZip)
		CHECK(e->storedSize < textSize / 4);

	bytes = QLReadArchiveEntry(a, 2, &size, &status);
	CHECK(bytes && size == textSize && memcmp(bytes, text, textSize) == 0);
	free(bytes);
	bytes = QLReadArchiveEntryPrefix(a, 2, 10, &size, &status);
	CHECK(bytes && size == 10 && memcmp(bytes, text, 10) == 0);
	free(bytes);
	i = QLFindArchiveEntry(a, "pages/noise.bin");
	bytes = QLReadArchiveEntry(a, i, &size, &status);
	CHECK(bytes && size == 3000 && memcmp(bytes, noise, 3000) == 0);
	free(bytes);
	i = QLFindArchiveEntry(a, longName);
	CHECK(i >= 0);
	bytes = QLReadArchiveEntry(a, i, &size, &status);
	CHECK(bytes && size == 1 && bytes[0] == 'x');
	free(bytes);
	i = QLFindArchiveEntry(a, "empty");
	bytes = QLReadArchiveEntry(a, i, &size, &status);
	CHECK(bytes && size == 0);
	free(bytes);
	CHECK(QLFindArchiveEntry(a, "missing") < 0);
	CHECK(QLReadArchiveEntry(a, 99, &size, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorInvalid);
	QLCloseArchive(a);

	free(text);
	free(noise);
	unlink(path);
	free(path);
}

static void testZip(void)
{
	checkArchive(QLArchiveZip, "test.zip");
}

static void testTar(void)
{
	checkArchive(QLArchiveTar, "test.tar");
}

/*
 * Archives written by 7-Zip 26 (7z a): a solid folder of two files through
 * Delta:2 and LZMA2 with the header itself packed (-mhc=on), and x86 code
 * through BCJ and LZMA with a plain header.
 */
static const unsigned char sevenZipSolid[] = {
	0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0x00, 0x04, 0xaf, 0x5a, 0xa5, 0x7c, 0xb1, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0xee, 0x93, 0xa3,
	0xe0, 0x00, 0x95, 0x00, 0x3a, 0x5d, 0x00, 0x34, 0x19, 0x3c, 0x80, 0x4f, 0xe7, 0x63, 0x7b, 0x45,
	0x06, 0xa6, 0x19, 0x33, 0x69, 0x32, 0x18, 0x2a, 0x2a, 0x7b, 0x15, 0xff, 0xd7, 0x5f, 0x0e, 0x04,
	0xeb, 0x1b, 0xb8, 0x35, 0xed, 0x0d, 0xa3, 0x11, 0x11, 0xca, 0xdd, 0x44, 0x03, 0x35, 0x53, 0x41,
	0x12, 0x3c, 0x8e, 0xa4, 0xc1, 0xda, 0x54, 0xcc, 0x87, 0x7c, 0xe1, 0xa7, 0xd3, 0xa3, 0xe4, 0xda,
	0x00, 0x00, 0x00, 0x00, 0x81, 0x33, 0x07, 0xae, 0x0f, 0xd2, 0x0c, 0xca, 0x7d, 0x40, 0xbb, 0x94,
	0x64, 0x1c, 0xe2, 0x68, 0xec, 0x29, 0x94, 0x2c, 0xc5, 0x08, 0x20, 0x39, 0x49, 0x50, 0x95, 0x50,
	0x26, 0xcb, 0xcd, 0xea, 0x2c, 0xdb, 0x13, 0xc1, 0x0f, 0x1d, 0x1d, 0x17, 0x85, 0x01, 0x91, 0xfe,
	0xc1, 0x28, 0xf1, 0x6e, 0xbc, 0x3e, 0xbd, 0x4c, 0x8e, 0xe5, 0xe1, 0xb6, 0x16, 0x6f, 0xb8, 0x0b,
	0x54, 0xb5, 0xee, 0x75, 0x06, 0xc3, 0xd0, 0x4f, 0x6e, 0xf6, 0xb3, 0x10, 0xdb, 0xa4, 0x32, 0xcb,
	0xcf, 0x12, 0xfd, 0x33, 0xf3, 0xa3, 0xe0, 0xa2, 0xef, 0x83, 0xa2, 0x97, 0x33, 0x6e, 0xb8, 0x68,
	0x2b, 0x81, 0x8b, 0x41, 0x33, 0x6f, 0xe7, 0xc5, 0x5b, 0x9c, 0xd1, 0x6b, 0x8c, 0x05, 0x00, 0x00,
	0x00, 0x17, 0x06, 0x42, 0x01, 0x09, 0x6f, 0x00, 0x07, 0x0b, 0x01, 0x00, 0x01, 0x23, 0x03, 0x01,
	0x01, 0x05, 0x5d, 0x00, 0x10, 0x00, 0x00, 0x0c, 0x80, 0x92, 0x0a, 0x01, 0x1b, 0x85, 0xf9, 0xae,
	0x00, 0x00,
};
static const unsigned char sevenZipBcj[] = {
	0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0x00, 0x04, 0xa1, 0xcd, 0x3a, 0xf8, 0x37, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x6a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x87, 0x3c, 0xda,
	0x00, 0x48, 0x63, 0x9c, 0x0e, 0x00, 0xf8, 0x6b, 0x90, 0x36, 0x39, 0x5f, 0x7d, 0xf5, 0x5a, 0xe4,
	0x32, 0x6f, 0xf1, 0xcd, 0x99, 0x7c, 0xcb, 0xa0, 0x82, 0x2a, 0x6a, 0x09, 0x57, 0xdd, 0xe9, 0xe2,
	0x0e, 0xcb, 0x3b, 0x2b, 0x3a, 0x45, 0x3b, 0x7a, 0x61, 0x9b, 0x29, 0x36, 0xac, 0x6d, 0xd5, 0xc5,
	0x60, 0x74, 0x97, 0xb2, 0x85, 0x07, 0xcc, 0x01, 0x04, 0x06, 0x00, 0x01, 0x09, 0x37, 0x00, 0x07,
	0x0b, 0x01, 0x00, 0x02, 0x23, 0x03, 0x01, 0x01, 0x05, 0x5d, 0x00, 0x10, 0x00, 0x00, 0x04, 0x03,
	0x03, 0x01, 0x03, 0x01, 0x00, 0x0c, 0x80, 0xc0, 0x80, 0xc0, 0x00, 0x08, 0x0a, 0x01, 0xfa, 0xc7,
	0x91, 0x89, 0x00, 0x00, 0x05, 0x01, 0x19, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x11, 0x13, 0x00, 0x63, 0x00, 0x61, 0x00, 0x6c, 0x00, 0x6c, 0x00, 0x2e,
	0x00, 0x62, 0x00, 0x69, 0x00, 0x6e, 0x00, 0x00, 0x00, 0x19, 0x00, 0x14, 0x0a, 0x01, 0x00, 0x80,
	0x00, 0x40, 0x74, 0x94, 0x7b, 0xdc, 0x01, 0x15, 0x06, 0x01, 0x00, 0x20, 0x80, 0xa4, 0x81, 0x00,
	0x00,
};

static void checkEntry(QLArchive *a, const char *name, size_t size, uint32_t crc)
{
	int index = QLFindArchiveEntry(a, name);
	size_t got = 0;
	unsigned char *bytes = index >= 0 ? QLReadArchiveEntry(a, index, &got, NULL) : NULL;

	CHECK(bytes != NULL);
	CHECK_INT(got, size);
	CHECK(bytes && WMCrc32(WMCrc32Initial, bytes, got) == crc);
	free(bytes);
}

static void test7z(void)
{
	QLArchiveStatus status;
	QLArchive *a = QLOpenArchiveData(sevenZipSolid, sizeof(sevenZipSolid), WMSextantPlatform(), &status);
	const QLArchiveEntry *e;
	unsigned char *prefix;
	size_t size;

	checkArchive(QLArchive7z, "test.7z");

	CHECK_INT(status, QLArchiveOK);
	if (a == NULL)
		return;
	CHECK_INT(QLGetArchiveFormat(a), QLArchive7z);
	CHECK_INT(QLArchiveEntryCount(a), 3);
	e = QLGetArchiveEntry(a, QLFindArchiveEntry(a, "d/"));
	CHECK(e && e->kind == QLArchiveEntryDirectory);
	checkEntry(a, "a.txt", 120, 0x88b9ffe5u);
	checkEntry(a, "d/b.txt", 30, 0xc5a402cau);
	e = QLGetArchiveEntry(a, QLFindArchiveEntry(a, "a.txt"));
	CHECK(e && e->modified == 1767323045);	/* 2026-01-02 03:04:05 UTC */
	prefix = QLReadArchiveEntryPrefix(a, QLFindArchiveEntry(a, "a.txt"), 5, &size, NULL);
	CHECK(prefix && size == 5 && memcmp(prefix, "hello", 5) == 0);
	free(prefix);
	QLCloseArchive(a);

	a = QLOpenArchiveData(sevenZipBcj, sizeof(sevenZipBcj), WMSextantPlatform(), &status);
	CHECK_INT(status, QLArchiveOK);
	if (a) {
		checkEntry(a, "call.bin", 192, 0x8991c7fau);
		QLCloseArchive(a);
	}
}

static void testDamaged(void)
{
	char *path = pathIn("damaged.zip");
	unsigned char *text = textBytes(20000), *file;
	QLArchiveStatus status;
	QLArchiveWriter *w = QLCreateArchiveWriter(path, QLArchiveZip, WMSextantPlatform(), &status);
	QLArchive *a;
	FILE *f;
	long size;
	size_t got;

	QLAddArchiveFile(w, "t", text, 20000, QLArchiveCompress, 0);
	QLFinishArchiveWriter(w);
	f = fopen(path, "rb");
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	file = malloc((size_t)size);
	CHECK(fread(file, 1, (size_t)size, f) == (size_t)size);
	fclose(f);

	/* a changed byte inside the compressed data: the checksum (or the stream) tells */
	file[40] ^= 0x55;
	a = QLOpenArchiveData(file, (size_t)size, WMSextantPlatform(), &status);
	CHECK(a != NULL);
	if (a) {
		CHECK(QLReadArchiveEntry(a, 0, &got, &status) == NULL);
		CHECK_INT(status, QLArchiveErrorCorrupt);
		QLCloseArchive(a);
	}
	/* not an archive */
	CHECK(QLOpenArchiveData("hello", 5, WMSextantPlatform(), &status) == NULL);
	CHECK_INT(status, QLArchiveErrorFormat);
	/* a central directory cut off */
	CHECK(QLOpenArchiveData(file, (size_t)size - 30, WMSextantPlatform(), &status) == NULL);

	free(file);
	free(text);
	unlink(path);
	free(path);
}

static void testCancel(void)
{
	char *path = pathIn("cancelled.zip");
	QLArchiveStatus status;
	QLArchiveWriter *w = QLCreateArchiveWriter(path, QLArchiveZip, WMSextantPlatform(), &status);

	QLAddArchiveFile(w, "a", "a", 1, QLArchiveStore, 0);
	QLCancelArchiveWriter(w);
	CHECK(access(path, F_OK) != 0);
	CHECK(rmdir(directory) == 0);	/* nothing left beside it */
	CHECK(mkdir(directory, S_IRWXU) == 0);
	free(path);
}

/* what the archives do without a platform, or with one that lacks an operation */
static void testPlatform(void)
{
	const SXPlatform *wings = WMSextantPlatform();
	SXPlatform checksumsOnly = { .crc32 = wings->crc32, .data = wings->data };
	char *tar = pathIn("bare.tar"), *zip = pathIn("bare.zip");
	unsigned char *text = textBytes(5000), *bytes;
	QLArchiveStatus status;
	QLArchiveWriter *w;
	QLArchive *a;
	size_t size;

	/* tar needs nothing */
	w = QLCreateArchiveWriter(tar, QLArchiveTar, NULL, &status);
	CHECK(w != NULL);
	CHECK_INT(QLAddArchiveFile(w, "t", text, 5000, QLArchiveCompress, 0), QLArchiveOK);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);
	a = QLOpenArchive(tar, NULL, &status);
	CHECK_INT(status, QLArchiveOK);
	bytes = a ? QLReadArchiveEntry(a, 0, &size, &status) : NULL;
	CHECK(bytes && size == 5000 && memcmp(bytes, text, size) == 0);
	free(bytes);
	QLCloseArchive(a);

	/* ZIP and 7z keep CRC-32 checksums: not without the platform's */
	CHECK(QLCreateArchiveWriter(zip, QLArchiveZip, NULL, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorUnsupported);
	CHECK(QLCreateArchiveWriter(zip, QLArchive7z, NULL, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorUnsupported);

	/* without deflate a ZIP keeps its entries stored, and reads them back */
	w = QLCreateArchiveWriter(zip, QLArchiveZip, &checksumsOnly, &status);
	CHECK(w != NULL);
	CHECK_INT(QLAddArchiveFile(w, "t", text, 5000, QLArchiveCompress, 0), QLArchiveOK);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);
	a = QLOpenArchive(zip, &checksumsOnly, &status);
	CHECK(a && QLGetArchiveEntry(a, 0)->storedSize == 5000);
	bytes = a ? QLReadArchiveEntry(a, 0, &size, &status) : NULL;
	CHECK(bytes && size == 5000 && memcmp(bytes, text, size) == 0);
	free(bytes);
	QLCloseArchive(a);
	CHECK(QLOpenArchive(zip, NULL, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorUnsupported);

	/* a deflated entry needs the platform's inflate */
	w = QLCreateArchiveWriter(zip, QLArchiveZip, wings, &status);
	CHECK_INT(QLAddArchiveFile(w, "t", text, 5000, QLArchiveCompress, 0), QLArchiveOK);
	CHECK_INT(QLFinishArchiveWriter(w), QLArchiveOK);
	a = QLOpenArchive(zip, &checksumsOnly, &status);
	CHECK(a && QLReadArchiveEntry(a, 0, &size, &status) == NULL);
	CHECK_INT(status, QLArchiveErrorUnsupported);
	QLCloseArchive(a);

	unlink(tar);
	unlink(zip);
	free(tar);
	free(zip);
	free(text);
}

int main(void)
{
	if (mkdtemp(directory) == NULL)
		return 1;
	RUN(testChecksums);
	RUN(testDeflateRoundTrip);
	RUN(testInflateLimits);
	RUN(testZlib);
	RUN(testLzma);
	RUN(testZip);
	RUN(testTar);
	RUN(test7z);
	RUN(testDamaged);
	RUN(testCancel);
	RUN(testPlatform);
	rmdir(directory);
	return testsDone();
}
