/*
 * test_store.c -- the keyring file: made, sealed, opened, searched locked, sealed again
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "../wmsecrets.h"
#include "test.h"

#include <sodium.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char dir[256], path[300];

static WMPropList *attrs(const char *k1, const char *v1, const char *k2, const char *v2)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL), *k, *v;

	k = WMCreatePLString(k1);
	v = WMCreatePLString(v1);
	WMPutInPLDictionary(d, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	if (k2) {
		k = WMCreatePLString(k2);
		v = WMCreatePLString(v2);
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
	}
	return d;
}

/* the whole file contains these bytes */
static Bool fileHas(const char *what)
{
	FILE *f = fopen(path, "rb");
	char buf[65536];
	size_t n, w = strlen(what), i;
	Bool found = False;

	if (f == NULL)
		return False;
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	for (i = 0; i + w <= n && !found; i++)
		found = memcmp(buf + i, what, w) == 0;
	return found;
}

static void testMadeAndOpened(void)
{
	Store *s = store_open(path);
	WMPropList *a = attrs("xdg:schema", "org.waymaker.Server", "uri", "sftp://me@host/srv"), *b;
	struct stat st;
	Item *it;

	CHECK(!s->exists && !s->unlocked);
	/* made with the password the first time */
	CHECK_INT(store_unlock(s, "hunter2"), STORE_OK);
	CHECK(s->exists && s->unlocked);
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	it = store_add(s, "Home server", a, (const unsigned char *)"s3cret-value", 12, "text/plain");
	CHECK_INT(it->id, 1);
	CHECK_INT(store_save(s), STORE_OK);
	/* nothing of it readable in the file */
	CHECK(fileHas("WMSECRETS"));
	CHECK(!fileHas("s3cret-value") && !fileHas("Home server") && !fileHas("sftp://me@host/srv") && !fileHas("uri"));
	store_free(s);

	/* opened again, locked: its item searched by its attributes, nothing else known */
	s = store_open(path);
	CHECK(s->exists && !s->unlocked);
	CHECK_INT(WMGetArrayItemCount(s->items), 1);
	it = store_item(s, 1);
	CHECK(it && it->secret == NULL && it->label == NULL);
	b = attrs("uri", "sftp://me@host/srv", NULL, NULL);
	CHECK(it && store_matches(s, it, b));
	WMReleasePropList(b);
	b = attrs("uri", "smb://other", NULL, NULL);
	CHECK(it && !store_matches(s, it, b));
	WMReleasePropList(b);
	/* a wrong password opens nothing */
	CHECK_INT(store_unlock(s, "wrong"), STORE_WRONG);
	CHECK(!s->unlocked);
	/* the right one: all of it */
	CHECK_INT(store_unlock(s, "hunter2"), STORE_OK);
	it = store_item(s, 1);
	CHECK(it && it->secretLen == 12 && memcmp(it->secret, "s3cret-value", 12) == 0);
	CHECK(it && strcmp(it->label, "Home server") == 0 && strcmp(it->contentType, "text/plain") == 0);
	CHECK(it && store_matches(s, it, a));
	/* locked: the secrets gone from memory */
	store_lock(s);
	CHECK(it && it->secret == NULL && s->key == NULL);
	store_free(s);
	WMReleasePropList(a);
}

static void testRekeyed(void)
{
	Store *s = store_open(path);
	Item *it;

	CHECK_INT(store_unlock(s, "hunter2"), STORE_OK);
	/* the account's password changed: sealed again with the new one */
	CHECK_INT(store_rekey(s, "correct horse"), STORE_OK);
	store_free(s);
	s = store_open(path);
	CHECK_INT(store_unlock(s, "hunter2"), STORE_WRONG);
	CHECK_INT(store_unlock(s, "correct horse"), STORE_OK);
	it = store_item(s, 1);
	CHECK(it && it->secretLen == 12 && memcmp(it->secret, "s3cret-value", 12) == 0);
	/* another item; one removed: the ids kept */
	store_add(s, "Mail", NULL, (const unsigned char *)"m", 1, NULL);
	store_remove(s, it);
	CHECK_INT(store_save(s), STORE_OK);
	store_free(s);
	s = store_open(path);
	CHECK_INT(store_unlock(s, "correct horse"), STORE_OK);
	CHECK_INT(WMGetArrayItemCount(s->items), 1);
	CHECK(store_item(s, 2) != NULL && store_item(s, 1) == NULL);
	store_free(s);
}

/* the cost of the keys raised: the keyring sealed at the lower one is sealed again at it, when
 * unlocked; a password only checked leaves the file as it was */
static void testCostRaised(void)
{
	Store *s = store_open(path);
	unsigned long long ops;

	ops = s->ops;
	store_set_limits(ops + 1, crypto_pwhash_MEMLIMIT_MIN);
	CHECK_INT(store_check(s, "correct horse"), STORE_OK);
	store_free(s);
	s = store_open(path);
	CHECK(s->ops == ops);
	CHECK_INT(store_unlock(s, "correct horse"), STORE_OK);
	CHECK(s->ops == ops + 1);
	store_free(s);
	s = store_open(path);
	CHECK(s->ops == ops + 1);
	CHECK_INT(store_unlock(s, "correct horse"), STORE_OK);
	CHECK(store_item(s, 2) != NULL);
	store_free(s);
	store_set_limits(crypto_pwhash_OPSLIMIT_MIN, crypto_pwhash_MEMLIMIT_MIN);
}

/* a byte of the file changed: it does not open (the header is sealed with the items) */
static void testTampered(void)
{
	Store *s;
	int fd = open(path, O_RDWR);
	unsigned char c;

	CHECK(fd >= 0);
	if (fd < 0)
		return;
	/* the index: the item's id */
	CHECK(pread(fd, &c, 1, 9 + 1 + 16 + 8 + 8 + 24 + 4) == 1);
	c ^= 1;
	CHECK(pwrite(fd, &c, 1, 9 + 1 + 16 + 8 + 8 + 24 + 4) == 1);
	close(fd);
	s = store_open(path);
	CHECK(store_unlock(s, "correct horse") != STORE_OK);
	CHECK(!s->unlocked);
	store_free(s);
}

static void fromHex(const char *hex, unsigned char *out, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		unsigned v;

		sscanf(hex + 2 * i, "%2x", &v);
		out[i] = (unsigned char)v;
	}
}

static Bool sameHex(const unsigned char *b, size_t n, const char *hex)
{
	unsigned char want[256];

	fromHex(hex, want, n);
	return memcmp(b, want, n) == 0;
}

/* AES-128 as FIPS-197 C.1 and NIST SP 800-38A F.2.1 (CBC) have it; PKCS #7 on both ways */
static void testAes(void)
{
	unsigned char key[16], block[16], iv[16], *sealed, *opened;
	const char *msg = "a password of 21 b!!";
	size_t n, m;
	int i;

	fromHex("000102030405060708090a0b0c0d0e0f", key, 16);
	fromHex("00112233445566778899aabbccddeeff", block, 16);
	aes128_encrypt_block(key, block);
	CHECK(sameHex(block, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"));
	/* SP 800-38A: the first block of CBC, its IV given (our encrypt makes its own: the block by hand) */
	fromHex("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
	fromHex("6bc1bee22e409f96e93d7e117393172a", block, 16);
	fromHex("000102030405060708090a0b0c0d0e0f", iv, 16);
	for (i = 0; i < 16; i++)
		block[i] ^= iv[i];
	aes128_encrypt_block(key, block);
	CHECK(sameHex(block, 16, "7649abac8119b246cee98e9b12e9197d"));
	/* sealed and opened: padded to whole blocks, the padding taken away */
	sealed = aes128_cbc_encrypt(key, (const unsigned char *)msg, strlen(msg), iv, &n);
	CHECK_INT((int)n, 32);
	opened = aes128_cbc_decrypt(key, iv, sealed, n, &m);
	CHECK(opened && m == strlen(msg) && memcmp(opened, msg, m) == 0);
	wfree(opened);
	/* a whole block of padding when the length is a multiple of 16 */
	wfree(sealed);
	sealed = aes128_cbc_encrypt(key, (const unsigned char *)"0123456789abcdef", 16, iv, &n);
	CHECK_INT((int)n, 32);
	/* its decryption the known one (SP 800-38A's IV and key, the first block) */
	opened = aes128_cbc_decrypt(key, iv, sealed, n, &m);
	CHECK(opened && m == 16 && memcmp(opened, "0123456789abcdef", 16) == 0);
	wfree(opened);
	/* a byte changed in the last block: the padding is wrong, nothing given */
	sealed[n - 1] ^= 0x55;
	CHECK(aes128_cbc_decrypt(key, iv, sealed, n, &m) == NULL);
	CHECK(aes128_cbc_decrypt(key, iv, sealed, n - 1, &m) == NULL);
	wfree(sealed);
	/* the decryption of SP 800-38A's ciphertext block: its plaintext */
	{
		unsigned char ct[32], *p;

		fromHex("7649abac8119b246cee98e9b12e9197d", ct, 16);
		/* followed by a block of padding, sealed by hand: 16 x 0x10 xor the first ciphertext, encrypted */
		memcpy(block, ct, 16);
		for (i = 0; i < 16; i++)
			block[i] ^= 0x10;
		aes128_encrypt_block(key, block);
		memcpy(ct + 16, block, 16);
		fromHex("000102030405060708090a0b0c0d0e0f", iv, 16);	/* SP 800-38A's (the ones above made their own) */
		p = aes128_cbc_decrypt(key, iv, ct, 32, &m);
		CHECK(p && m == 16 && sameHex(p, 16, "6bc1bee22e409f96e93d7e117393172a"));
		wfree(p);
	}
}

/* HKDF-SHA256 as the session uses it (no salt, no info): RFC 5869, test case 3 */
static void testHkdf(void)
{
	unsigned char ikm[22], prk[crypto_kdf_hkdf_sha256_KEYBYTES], okm[42];

	memset(ikm, 0x0b, sizeof(ikm));
	crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, ikm, sizeof(ikm));
	crypto_kdf_hkdf_sha256_expand(okm, sizeof(okm), NULL, 0, prk);
	CHECK(sameHex(okm, 42, "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"));
}

/* the group of RFC 2409: 2^x mod p as computed elsewhere; two sides agree on the secret */
static void testDh(void)
{
	unsigned char x[DH_BYTES], out[DH_BYTES], two = 2;
	unsigned char aPriv[DH_BYTES], aPub[DH_BYTES], bPriv[DH_BYTES], bPub[DH_BYTES], s1[DH_BYTES], s2[DH_BYTES];
	unsigned char k1[AES_KEY], k2[AES_KEY], one = 1;
	int i;

	/* x: 0x0123456789abcdef eight times, its 64 bytes at the end */
	memset(x, 0, sizeof(x));
	for (i = DH_BYTES - 64; i < DH_BYTES; i += 8)
		fromHex("0123456789abcdef", x + i, 8);
	dh_modexp_bytes(&two, 1, x, out);
	CHECK(sameHex(out, DH_BYTES, "b0ffe37fcd2f26a1ee6f97f07c1806e9af8fe0034ea41920a627fc2beca6564d15f3ac5d1e1e9f37d2330e"
			  "5310b58b3730a48b97ac86975faad413ac360367d0a908eb1e1e15b8c1b39c58cf5921fac88039b8527ed9814ccd32"
			  "ce84a5bf1ab7b6918f1099e256fac9be71066c0a04f58b35971c1ad9fd8577d9b52066538824"));
	dh_keypair(aPriv, aPub);
	dh_keypair(bPriv, bPub);
	CHECK(dh_shared(aPriv, bPub, DH_BYTES, s1));
	CHECK(dh_shared(bPriv, aPub, DH_BYTES, s2));
	CHECK(memcmp(s1, s2, DH_BYTES) == 0);
	dh_session_key(s1, k1);
	dh_session_key(s2, k2);
	CHECK(memcmp(k1, k2, AES_KEY) == 0);
	/* a public key with its leading zero bytes left out reads the same */
	{
		int lead = 0;

		while (lead < DH_BYTES - 1 && bPub[lead] == 0)
			lead++;
		CHECK(dh_shared(aPriv, bPub + lead, DH_BYTES - (size_t)lead, s2) && memcmp(s1, s2, DH_BYTES) == 0);
	}
	/* keys that give the secret away refused: 0, 1, p - 1, p, too long */
	CHECK(!dh_shared(aPriv, &one, 1, s2));
	two = 0;
	CHECK(!dh_shared(aPriv, &two, 1, s2));
	{
		unsigned char p[DH_BYTES + 1];

		fromHex("FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DD"
			"EF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
			"EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE65381FFFFFFFFFFFFFFFF", p, DH_BYTES);
		CHECK(!dh_shared(aPriv, p, DH_BYTES, s2));
		p[DH_BYTES - 1] -= 1;
		CHECK(!dh_shared(aPriv, p, DH_BYTES, s2));
		p[DH_BYTES - 1] -= 1;
		CHECK(dh_shared(aPriv, p, DH_BYTES, s2));	/* p - 2: allowed */
		CHECK(!dh_shared(aPriv, p, DH_BYTES + 1, s2));
	}
}

int main(void)
{
	WMInitializeApplication("test_store", NULL, NULL);
	if (!store_init()) {
		fprintf(stderr, "no libsodium\n");
		return 1;
	}
	store_set_limits(crypto_pwhash_OPSLIMIT_MIN, crypto_pwhash_MEMLIMIT_MIN);
	snprintf(dir, sizeof(dir), "/tmp/wmsecrets-store-%ld", (long)getpid());
	snprintf(path, sizeof(path), "%s/sub/keyring", dir);
	RUN(testMadeAndOpened);
	RUN(testRekeyed);
	RUN(testCostRaised);
	RUN(testTampered);
	RUN(testAes);
	RUN(testHkdf);
	RUN(testDh);
	{
		char cmd[400];

		snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
		if (system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", dir);
	}
	return testsDone();
}
