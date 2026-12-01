/*
 * dh.c -- the encrypted session of the Secret Service
 *
 * "dh-ietf1024-sha256-aes128-cbc-pkcs7", as the Secret Service API has
 * it: the program and the service agree on a key by Diffie-Hellman over
 * the 1024-bit MODP group of RFC 2409 (the second Oakley group,
 * generator 2), each public key big endian; the shared secret (128
 * bytes, big endian) through HKDF-SHA256 with no salt and no info gives
 * 16 bytes, the key of AES-128 in CBC mode with PKCS #7 padding; each
 * secret has an IV of its own, sent as its parameters.
 *
 * libsodium has the HKDF, the random bytes and the wiping; it has neither
 * this group nor AES-CBC, so both are here, in constant time: the
 * exponentiation a Montgomery ladder over Montgomery multiplication,
 * always the same steps whatever the exponent's bits; AES without
 * tables (its S-box the inverse in GF(2^8) by exponentiation, then the
 * affine map), so no memory access depends on the key or the data.
 * Checked against FIPS-197, NIST SP 800-38A, RFC 5869 and a
 * Diffie-Hellman value computed elsewhere (tests/test_store.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"

#include <sodium.h>

#include <stdlib.h>
#include <string.h>

#define LIMBS (DH_BYTES / 4)

/* RFC 2409, 6.2: 2^1024 - 2^960 - 1 + 2^64 * { [2^894 pi] + 129093 } */
static const unsigned char primeBytes[DH_BYTES] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
	0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
	0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
	0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
	0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
	0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x37, 0xED, 0x6B, 0x0B, 0xFF, 0x5C, 0xB6, 0xF4, 0x06, 0xB7, 0xED,
	0xEE, 0x38, 0x6B, 0xFB, 0x5A, 0x89, 0x9F, 0xA5, 0xAE, 0x9F, 0x24, 0x11, 0x7C, 0x4B, 0x1F, 0xE6,
	0x49, 0x28, 0x66, 0x51, 0xEC, 0xE6, 0x53, 0x81, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

/* --- 1024-bit numbers: 32 limbs of 32 bits, the least significant first -------------- */

typedef uint32_t Num[LIMBS];

static Num prime, r2;	/* p, and R^2 mod p (R = 2^1024) */
static uint32_t n0;	/* -p^-1 mod 2^32 */
static int ready;

static void fromBytes(Num a, const unsigned char *b, size_t len)
{
	size_t i;

	memset(a, 0, sizeof(Num));
	for (i = 0; i < len && i < DH_BYTES; i++) {
		size_t at = len - 1 - i;	/* the i-th byte from the end */

		a[i / 4] |= (uint32_t)b[at] << (8 * (i % 4));
	}
}

static void toBytes(const Num a, unsigned char *b)
{
	int i;

	for (i = 0; i < DH_BYTES; i++)
		b[DH_BYTES - 1 - i] = (unsigned char)(a[i / 4] >> (8 * (i % 4)));
}

/* r = a - b, the borrow out (0 or 1) */
static uint32_t sub(Num r, const Num a, const Num b)
{
	uint64_t borrow = 0;
	int i;

	for (i = 0; i < LIMBS; i++) {
		uint64_t d = (uint64_t)a[i] - b[i] - borrow;

		r[i] = (uint32_t)d;
		borrow = (d >> 32) & 1;
	}
	return (uint32_t)borrow;
}

/* a = mask ? b : a, in constant time */
static void choose(Num a, const Num b, uint32_t mask)
{
	int i;

	for (i = 0; i < LIMBS; i++)
		a[i] = (a[i] & ~mask) | (b[i] & mask);
}

static void cswap(Num a, Num b, uint32_t mask)
{
	int i;

	for (i = 0; i < LIMBS; i++) {
		uint32_t t = (a[i] ^ b[i]) & mask;

		a[i] ^= t;
		b[i] ^= t;
	}
}

/* r = a * b / R mod p (Montgomery's, CIOS), r < p; r may be a or b */
static void montmul(Num r, const Num a, const Num b)
{
	uint32_t t[LIMBS + 2];
	Num reduced;
	int i, j;

	memset(t, 0, sizeof(t));
	for (i = 0; i < LIMBS; i++) {
		uint64_t c = 0;
		uint32_t m;

		for (j = 0; j < LIMBS; j++) {
			c += (uint64_t)t[j] + (uint64_t)a[j] * b[i];
			t[j] = (uint32_t)c;
			c >>= 32;
		}
		c += t[LIMBS];
		t[LIMBS] = (uint32_t)c;
		t[LIMBS + 1] = (uint32_t)(c >> 32);
		m = t[0] * n0;
		c = (uint64_t)t[0] + (uint64_t)m * prime[0];
		c >>= 32;
		for (j = 1; j < LIMBS; j++) {
			c += (uint64_t)t[j] + (uint64_t)m * prime[j];
			t[j - 1] = (uint32_t)c;
			c >>= 32;
		}
		c += t[LIMBS];
		t[LIMBS - 1] = (uint32_t)c;
		t[LIMBS] = t[LIMBS + 1] + (uint32_t)(c >> 32);
	}
	/* t < 2p: p taken away when it is not smaller */
	{
		uint32_t borrow = sub(reduced, t, prime);
		/* keep t when it was smaller than p (a borrow and no high limb) */
		uint32_t keepT = (uint32_t)0 - (borrow & (uint32_t)(t[LIMBS] == 0));

		memcpy(r, t, sizeof(Num));
		choose(r, reduced, ~keepT);
	}
	sodium_memzero(t, sizeof(t));
	sodium_memzero(reduced, sizeof(reduced));
}

static void setup(void)
{
	Num one;
	uint32_t inv = 1;
	int i;

	if (ready)
		return;
	fromBytes(prime, primeBytes, DH_BYTES);
	/* p^-1 mod 2^32 by Newton's iteration, then negated */
	for (i = 0; i < 5; i++)
		inv *= 2 - prime[0] * inv;
	n0 = (uint32_t)0 - inv;
	/* R^2 mod p: 1 doubled 2048 times, p taken away each time it is reached */
	memset(one, 0, sizeof(one));
	one[0] = 1;
	memcpy(r2, one, sizeof(Num));
	for (i = 0; i < 2 * DH_BYTES * 8; i++) {
		uint32_t carry = r2[LIMBS - 1] >> 31, borrow;
		Num t;
		int j;

		for (j = LIMBS - 1; j > 0; j--)
			r2[j] = r2[j] << 1 | r2[j - 1] >> 31;
		r2[0] <<= 1;
		borrow = sub(t, r2, prime);
		choose(r2, t, (uint32_t)0 - (carry | (borrow ^ 1)));
	}
	ready = 1;
}

/* out = base^exp mod p (exp: DH_BYTES bytes, big endian), the same steps for every exponent */
static void modexp(Num out, const Num base, const unsigned char *exp)
{
	Num r0, r1, one;
	int i;

	setup();
	memset(one, 0, sizeof(one));
	one[0] = 1;
	montmul(r0, one, r2);	/* 1 in Montgomery form */
	montmul(r1, base, r2);
	for (i = DH_BYTES * 8 - 1; i >= 0; i--) {
		uint32_t bit = (exp[DH_BYTES - 1 - i / 8] >> (i % 8)) & 1, mask = (uint32_t)0 - bit;

		cswap(r0, r1, mask);
		montmul(r1, r0, r1);
		montmul(r0, r0, r0);
		cswap(r0, r1, mask);
	}
	montmul(out, r0, one);
	sodium_memzero(r0, sizeof(r0));
	sodium_memzero(r1, sizeof(r1));
}

void dh_modexp_bytes(const unsigned char *base, size_t baseLen, const unsigned char *exp, unsigned char *out)
{
	Num b, r;

	fromBytes(b, base, baseLen);
	modexp(r, b, exp);
	toBytes(r, out);
}

void dh_keypair(unsigned char *priv, unsigned char *pub)
{
	unsigned char two = 2;

	randombytes_buf(priv, DH_BYTES);
	priv[0] &= 0x7f;	/* below p */
	priv[DH_BYTES - 1] |= 1;	/* never 0 */
	dh_modexp_bytes(&two, 1, priv, pub);
}

int dh_shared(const unsigned char *priv, const unsigned char *peer, size_t peerLen, unsigned char *shared)
{
	Num y, pm1, t;
	uint32_t small = 1, borrow;
	int i;

	if (peerLen == 0 || peerLen > DH_BYTES)
		return 0;
	setup();
	fromBytes(y, peer, peerLen);
	/* 1 < y < p - 1: no key of an order that gives the secret away */
	for (i = 1; i < LIMBS; i++)
		small &= (uint32_t)(y[i] == 0);
	if (small && y[0] <= 1)
		return 0;
	memcpy(pm1, prime, sizeof(Num));
	pm1[0] -= 1;
	borrow = sub(t, y, pm1);
	if (!borrow)
		return 0;	/* y >= p - 1 */
	modexp(t, y, priv);
	toBytes(t, shared);
	sodium_memzero(t, sizeof(t));
	return 1;
}

/* the AES key of the session: HKDF-SHA256 of the shared secret, no salt, no info */
void dh_session_key(const unsigned char *shared, unsigned char *key)
{
	unsigned char prk[crypto_kdf_hkdf_sha256_KEYBYTES];

	crypto_kdf_hkdf_sha256_extract(prk, NULL, 0, shared, DH_BYTES);
	crypto_kdf_hkdf_sha256_expand(key, AES_KEY, NULL, 0, prk);
	sodium_memzero(prk, sizeof(prk));
}

/* --- AES-128, without tables ------------------------------------------------------------ */

/* a * b in GF(2^8) (x^8 + x^4 + x^3 + x + 1), the same steps for every value */
static uint8_t gmul(uint8_t a, uint8_t b)
{
	uint8_t p = 0;
	int i;

	for (i = 0; i < 8; i++) {
		uint8_t hi = (uint8_t)(0 - (a >> 7));

		p ^= (uint8_t)(0 - (b & 1)) & a;
		a = (uint8_t)((a << 1) ^ (hi & 0x1b));
		b >>= 1;
	}
	return p;
}

/* x^254: the inverse of x (0 for 0) */
static uint8_t ginv(uint8_t x)
{
	uint8_t x2 = gmul(x, x), x3 = gmul(x2, x), x6 = gmul(x3, x3), x12 = gmul(x6, x6), x15 = gmul(x12, x3);
	uint8_t x30 = gmul(x15, x15), x60 = gmul(x30, x30), x120 = gmul(x60, x60), x126 = gmul(x120, x6);
	uint8_t x252 = gmul(x126, x126);

	return gmul(x252, x2);
}

static uint8_t rotl8(uint8_t x, int n)
{
	return (uint8_t)((x << n) | (x >> (8 - n)));
}

static uint8_t sbox(uint8_t x)
{
	uint8_t b = ginv(x);

	return (uint8_t)(b ^ rotl8(b, 1) ^ rotl8(b, 2) ^ rotl8(b, 3) ^ rotl8(b, 4) ^ 0x63);
}

static uint8_t invSbox(uint8_t x)
{
	return ginv((uint8_t)(rotl8(x, 1) ^ rotl8(x, 3) ^ rotl8(x, 6) ^ 0x05));
}

typedef struct {
	uint8_t rk[11][16];
} Aes;

static void aesKey(Aes *a, const unsigned char *key)
{
	uint8_t rcon = 1;
	int i, j;

	memcpy(a->rk[0], key, 16);
	for (i = 1; i <= 10; i++) {
		uint8_t t[4];

		t[0] = (uint8_t)(sbox(a->rk[i - 1][13]) ^ rcon);
		t[1] = sbox(a->rk[i - 1][14]);
		t[2] = sbox(a->rk[i - 1][15]);
		t[3] = sbox(a->rk[i - 1][12]);
		for (j = 0; j < 4; j++)
			a->rk[i][j] = a->rk[i - 1][j] ^ t[j];
		for (j = 4; j < 16; j++)
			a->rk[i][j] = a->rk[i - 1][j] ^ a->rk[i][j - 4];
		rcon = gmul(rcon, 2);
	}
}

static void addKey(uint8_t *s, const uint8_t *k)
{
	int i;

	for (i = 0; i < 16; i++)
		s[i] ^= k[i];
}

/* the state by columns: s[4c + r] */
static void shiftRows(uint8_t *s, int inverse)
{
	uint8_t t[16];
	int r, c;

	for (r = 0; r < 4; r++)
		for (c = 0; c < 4; c++)
			t[4 * c + r] = s[4 * ((c + (inverse ? 4 - r : r)) % 4) + r];
	memcpy(s, t, 16);
}

static void mixColumns(uint8_t *s, int inverse)
{
	int c;

	for (c = 0; c < 4; c++) {
		uint8_t *col = s + 4 * c, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];

		if (!inverse) {
			col[0] = (uint8_t)(gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3);
			col[1] = (uint8_t)(a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3);
			col[2] = (uint8_t)(a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3));
			col[3] = (uint8_t)(gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2));
		} else {
			col[0] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
			col[1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
			col[2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
			col[3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
		}
	}
}

static void encryptBlock(const Aes *a, uint8_t *s)
{
	int r, i;

	addKey(s, a->rk[0]);
	for (r = 1; r <= 10; r++) {
		for (i = 0; i < 16; i++)
			s[i] = sbox(s[i]);
		shiftRows(s, 0);
		if (r < 10)
			mixColumns(s, 0);
		addKey(s, a->rk[r]);
	}
}

static void decryptBlock(const Aes *a, uint8_t *s)
{
	int r, i;

	addKey(s, a->rk[10]);
	for (r = 9; r >= 0; r--) {
		shiftRows(s, 1);
		for (i = 0; i < 16; i++)
			s[i] = invSbox(s[i]);
		addKey(s, a->rk[r]);
		if (r > 0)
			mixColumns(s, 1);
	}
}

void aes128_encrypt_block(const unsigned char *key, unsigned char *block)
{
	Aes a;

	aesKey(&a, key);
	encryptBlock(&a, block);
	sodium_memzero(&a, sizeof(a));
}

/* plain padded (PKCS #7) and sealed in CBC: new bytes (*outLen), the IV made (AES_BLOCK bytes) */
unsigned char *aes128_cbc_encrypt(const unsigned char *key, const unsigned char *plain, size_t len,
				  unsigned char *iv, size_t *outLen)
{
	size_t pad = AES_BLOCK - len % AES_BLOCK, n = len + pad, i, j;
	unsigned char *out = wmalloc(n), prev[AES_BLOCK];
	Aes a;

	randombytes_buf(iv, AES_BLOCK);
	memcpy(prev, iv, AES_BLOCK);
	if (len)
		memcpy(out, plain, len);
	memset(out + len, (int)pad, pad);
	aesKey(&a, key);
	for (i = 0; i < n; i += AES_BLOCK) {
		for (j = 0; j < AES_BLOCK; j++)
			out[i + j] ^= prev[j];
		encryptBlock(&a, out + i);
		memcpy(prev, out + i, AES_BLOCK);
	}
	sodium_memzero(&a, sizeof(a));
	*outLen = n;
	return out;
}

/* the same opened: new bytes (*outLen), NULL when the length or the padding is wrong */
unsigned char *aes128_cbc_decrypt(const unsigned char *key, const unsigned char *iv, const unsigned char *sealed,
				  size_t len, size_t *outLen)
{
	unsigned char *out, prev[AES_BLOCK], cur[AES_BLOCK];
	size_t i, j, pad;
	unsigned bad = 0;
	Aes a;

	if (len == 0 || len % AES_BLOCK)
		return NULL;
	out = wmalloc(len);
	memcpy(prev, iv, AES_BLOCK);
	aesKey(&a, key);
	for (i = 0; i < len; i += AES_BLOCK) {
		memcpy(cur, sealed + i, AES_BLOCK);
		memcpy(out + i, cur, AES_BLOCK);
		decryptBlock(&a, out + i);
		for (j = 0; j < AES_BLOCK; j++)
			out[i + j] ^= prev[j];
		memcpy(prev, cur, AES_BLOCK);
	}
	sodium_memzero(&a, sizeof(a));
	pad = out[len - 1];
	bad |= (unsigned)(pad == 0) | (unsigned)(pad > AES_BLOCK);
	for (j = 0; j < AES_BLOCK; j++) {
		unsigned in = (unsigned)(j < pad);

		bad |= in & (unsigned)(out[len - 1 - j] != pad);
	}
	if (bad) {
		sodium_memzero(out, len);
		wfree(out);
		return NULL;
	}
	*outLen = len - pad;
	return out;
}
