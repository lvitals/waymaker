/*
 * test_crypto.c -- hashes and ciphers (WCrypto.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCrypto.h>

#include <stdio.h>
#include <string.h>

#include "test.h"

static void hex(const unsigned char *digest, size_t size, char *out)
{
	size_t i;

	for (i = 0; i < size; i++)
		sprintf(out + 2 * i, "%02x", digest[i]);
}

/* the test suite of RFC 1321, A.5 */
static void testMd5Suite(void)
{
	static const struct {
		const char *text, *digest;
	} suite[] = {
		{ "", "d41d8cd98f00b204e9800998ecf8427e" },
		{ "a", "0cc175b9c0f1b6a831c399e269772661" },
		{ "abc", "900150983cd24fb0d6963f7d28e17f72" },
		{ "message digest", "f96b697d7cb7938d525a2f31aaf161d0" },
		{ "abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b" },
		{ "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f" },
		{ "12345678901234567890123456789012345678901234567890123456789012345678901234567890",
		  "57edf4a22be3c955ac49da2e2107b67a" }
	};
	unsigned char digest[WMMd5Size];
	char text[2 * WMMd5Size + 1];
	size_t i;

	for (i = 0; i < sizeof(suite) / sizeof(suite[0]); i++) {
		WMMd5Digest(suite[i].text, strlen(suite[i].text), digest);
		hex(digest, sizeof(digest), text);
		CHECK_STR(text, suite[i].digest);
	}
}

/* a hash given in pieces of every size, across the block and padding boundaries, is the hash of the whole */
static void testMd5Pieces(void)
{
	unsigned char data[3 * WMMd5BlockSize + 7], whole[WMMd5Size], pieces[WMMd5Size];
	size_t size, piece;

	for (size = 0; size < sizeof(data); size++)
		data[size] = (unsigned char)(size * 31 + 7);
	for (size = 0; size <= sizeof(data); size++) {
		WMMd5Digest(data, size, whole);
		for (piece = 1; piece <= WMMd5BlockSize + 1; piece += 13) {
			WMMd5 md5;
			size_t at;

			WMMd5Init(&md5);
			for (at = 0; at < size; at += piece)
				WMMd5Update(&md5, data + at, size - at < piece ? size - at : piece);
			WMMd5Final(&md5, pieces);
			CHECK(memcmp(whole, pieces, WMMd5Size) == 0);
		}
	}
}

int main(void)
{
	RUN(testMd5Suite);
	RUN(testMd5Pieces);
	return testsDone();
}
