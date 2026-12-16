/*
 * backup.c -- a backup of wmkeys sealed by a passphrase
 *
 * The file:
 *
 *   "WMKEYSBACKUP" and its version (1 byte)
 *   the salt (16 bytes), Argon2id's operations and memory (8 bytes each,
 *   little endian), the nonce (24 bytes)
 *   what it holds, sealed by XChaCha20-Poly1305 with all of the above as
 *   associated data: a property list (Version, Created, Items: the
 *   keyring's, Files: those of the person's keys)
 *
 * The key: Argon2id of the passphrase at libsodium's sensitive cost (1 GiB
 * of memory, a few seconds): a backup may be kept where others can copy
 * it, and each guess costs them as much. The cost is written in the
 * file: an older backup opens with its own.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "broker.h"

#include <sodium.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "WMKEYSBACKUP"
#define MAGIC_LEN 12
#define VERSION 1
#define SALT 16
#define NONCE crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
#define KEY crypto_aead_xchacha20poly1305_ietf_KEYBYTES
#define HEAD (MAGIC_LEN + 1 + SALT + 8 + 8 + NONCE)

static void putU64(unsigned char *p, unsigned long long v)
{
	int i;

	for (i = 0; i < 8; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static unsigned long long getU64(const unsigned char *p)
{
	unsigned long long v = 0;
	int i;

	for (i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

Bool backup_init(void)
{
	return sodium_init() >= 0;
}

WMData *backup_seal(const char *plain, size_t len, const char *passphrase, char **why)
{
	unsigned char head[HEAD], *key, *sealed;
	unsigned long long ops, sealedLen;
	size_t mem;
	WMData *out;

	confirm_backup_cost(&ops, &mem);
	memcpy(head, MAGIC, MAGIC_LEN);
	head[MAGIC_LEN] = VERSION;
	randombytes_buf(head + MAGIC_LEN + 1, SALT);
	putU64(head + MAGIC_LEN + 1 + SALT, ops);
	putU64(head + MAGIC_LEN + 1 + SALT + 8, (unsigned long long)mem);
	randombytes_buf(head + HEAD - NONCE, NONCE);
	if ((key = sodium_malloc(KEY)) == NULL ||
	    crypto_pwhash(key, KEY, passphrase, strlen(passphrase), head + MAGIC_LEN + 1, ops, mem,
			  crypto_pwhash_ALG_ARGON2ID13) != 0) {
		if (key)
			sodium_free(key);
		*why = wstrdup(_("Not enough memory for the backup's key"));
		return NULL;
	}
	sealed = wmalloc(len + crypto_aead_xchacha20poly1305_ietf_ABYTES);
	crypto_aead_xchacha20poly1305_ietf_encrypt(sealed, &sealedLen, (const unsigned char *)plain, len, head, HEAD, NULL,
						   head + HEAD - NONCE, key);
	sodium_free(key);
	out = WMCreateDataWithCapacity((unsigned)(HEAD + sealedLen));
	WMAppendDataBytes(out, head, HEAD);
	WMAppendDataBytes(out, sealed, (unsigned)sealedLen);
	wfree(sealed);
	return out;
}

Bool backup_is(const unsigned char *data, size_t len)
{
	return len > HEAD + crypto_aead_xchacha20poly1305_ietf_ABYTES && memcmp(data, MAGIC, MAGIC_LEN) == 0 &&
	       data[MAGIC_LEN] == VERSION;
}

char *backup_open(const unsigned char *data, size_t len, const char *passphrase, char **why)
{
	unsigned long long ops, mem, plainLen;
	unsigned char *key;
	char *plain, *out;

	if (!backup_is(data, len)) {
		*why = wstrdup(_("This is not a backup of wmkeys"));
		return NULL;
	}
	ops = getU64(data + MAGIC_LEN + 1 + SALT);
	mem = getU64(data + MAGIC_LEN + 1 + SALT + 8);
	/* a cost no backup of wmkeys has: refused, not tried */
	if (ops < crypto_pwhash_OPSLIMIT_MIN || ops > crypto_pwhash_OPSLIMIT_MAX || mem < crypto_pwhash_MEMLIMIT_MIN ||
	    mem > 4ULL * crypto_pwhash_MEMLIMIT_SENSITIVE || mem > SIZE_MAX) {
		*why = wstrdup(_("This backup asks for a cost wmkeys does not give"));
		return NULL;
	}
	if ((key = sodium_malloc(KEY)) == NULL ||
	    crypto_pwhash(key, KEY, passphrase, strlen(passphrase), data + MAGIC_LEN + 1, ops, (size_t)mem,
			  crypto_pwhash_ALG_ARGON2ID13) != 0) {
		if (key)
			sodium_free(key);
		*why = wstrdup(_("Not enough memory for the backup's key"));
		return NULL;
	}
	plain = sodium_malloc(len - HEAD + 1);
	if (plain == NULL ||
	    crypto_aead_xchacha20poly1305_ietf_decrypt((unsigned char *)plain, &plainLen, NULL, data + HEAD, len - HEAD,
						       data, HEAD, data + HEAD - NONCE, key) != 0) {
		sodium_free(key);
		if (plain)
			sodium_free(plain);
		*why = NULL;	/* not the passphrase (or changed): asked again */
		return NULL;
	}
	sodium_free(key);
	plain[plainLen] = 0;
	out = wstrdup(plain);
	sodium_free(plain);	/* wiped by it */
	return out;
}
