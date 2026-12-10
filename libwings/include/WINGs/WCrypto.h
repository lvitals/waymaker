/*
 * WCrypto.h -- hashes and ciphers, in one place (crypto.c)
 *
 * What libwings and the engines built on it need, written once: the names
 * of thumbnails (MD5), and later the encryption of PDF and 7z, the
 * signatures of PDF and the TLS of the web engine (SHA-1, SHA-2, RC4,
 * AES). Plain C over bytes, no state but the caller's.
 *
 * Each hash is used the same way: Init, Update as many times as there are
 * pieces, Final; or the one call that hashes a buffer whole.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCRYPTO_H_
#define _WCRYPTO_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* MD5 (RFC 1321)                                                     */
/* ------------------------------------------------------------------ */

#define WMMd5Size 16		/* bytes of a digest */
#define WMMd5BlockSize 64	/* bytes the hash takes at a time */

/* a hash being computed: its fields are crypto.c's */
typedef struct {
	uint32_t state[4];
	uint64_t length;			/* bytes given so far */
	unsigned char block[WMMd5BlockSize];	/* the bytes of a block not yet full */
	size_t used;
} WMMd5;

void WMMd5Init(WMMd5 *md5);
/* size bytes of data added (data may be NULL when size is 0) */
void WMMd5Update(WMMd5 *md5, const void *data, size_t size);
/* the digest of everything added; md5 must be initialized again to be used again */
void WMMd5Final(WMMd5 *md5, unsigned char digest[WMMd5Size]);
/* the digest of size bytes of data */
void WMMd5Digest(const void *data, size_t size, unsigned char digest[WMMd5Size]);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
