/*
 * keyringfile.c -- the items of a keyring file of another secrets daemon, read with its password
 *
 * The file of a keyring as the other freedesktop.org Secret Service daemons keep it
 * ($XDG_DATA_HOME/keyrings/NAME.keyring), version 0: a header in the clear (its name, its times, how its
 * key is made, the items' ids and their attributes hashed), then its items sealed (AES-128-CBC, no
 * padding) by a key and an iv made from its password and salt by SHA-256 done again and again; the sealed
 * part begins with the MD5 of what follows it, which says whether the password was its own. Each item:
 * its label, its secret, its times, its attributes (strings, or numbers written here as decimals), its
 * access lists (passed over). The numbers are big endian; a string is its length (32 bits; all ones: no
 * string), then its bytes.
 *
 * Read only: the file is never written. What it holds goes to the keyring as the Import of wmsecrets
 * has it (Label, Attributes, ContentType, Secret).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "broker.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "GnomeKeyring\n\r\0\n"	/* the format's own first bytes, as its files have them */
#define MAGIC_LEN 16
#define SALT_LEN 8
#define BLOCK 16
#define MAX_ITERATIONS 1000000	/* more than any file has: a header that says more is no keyring's */

typedef struct {
	const unsigned char *at, *end;
} Reader;

static Bool u32(Reader *r, uint32_t *v)
{
	if (r->end - r->at < 4)
		return False;
	*v = ((uint32_t)r->at[0] << 24) | ((uint32_t)r->at[1] << 16) | ((uint32_t)r->at[2] << 8) | r->at[3];
	r->at += 4;
	return True;
}

static Bool u64(Reader *r, uint64_t *v)
{
	uint32_t hi, lo;

	if (!u32(r, &hi) || !u32(r, &lo))
		return False;
	*v = ((uint64_t)hi << 32) | lo;
	return True;
}

/* a string (new; NULL: none, which is no error) */
static Bool string(Reader *r, char **s)
{
	uint32_t len;

	*s = NULL;
	if (!u32(r, &len))
		return False;
	if (len == 0xffffffffu)
		return True;
	if ((uint32_t)(r->end - r->at) < len)
		return False;
	*s = wmalloc(len + 1);
	memcpy(*s, r->at, len);
	(*s)[len] = 0;
	r->at += len;
	return True;
}

static Bool skip(Reader *r, size_t n)
{
	if ((size_t)(r->end - r->at) < n)
		return False;
	r->at += n;
	return True;
}

/* attributes: a string each, or a number written as a decimal; a dictionary (new) when values is set,
 * else passed over */
static Bool attributes(Reader *r, WMPropList **values)
{
	uint32_t n, i, type, number;

	if (!u32(r, &n) || n > 4096)
		return False;
	if (values)
		*values = WMCreatePLDictionary(NULL, NULL);
	for (i = 0; i < n; i++) {
		char *name, *value = NULL;

		if (!string(r, &name) || !u32(r, &type))
			goto bad;
		if (type == 0) {
			if (!string(r, &value)) {
				wfree(name);
				goto bad;
			}
		} else {
			if (!u32(r, &number)) {
				wfree(name);
				goto bad;
			}
			value = wstrprintf("%lu", (unsigned long)number);
		}
		if (values && name)
			pl_put_str(*values, name, value ? value : "");
		wfree(name);
		wfree(value);
	}
	return True;
bad:
	if (values) {
		WMReleasePropList(*values);
		*values = NULL;
	}
	return False;
}

Bool keyringfile_is(const unsigned char *data, size_t len)
{
	return len > MAGIC_LEN + 4 && memcmp(data, MAGIC, MAGIC_LEN) == 0 && data[MAGIC_LEN] == 0 && data[MAGIC_LEN + 1] == 0;
}

/* the key and the iv from the password: SHA-256 of the password and the salt, then of itself, iterations
 * times; the key the first 16 bytes, the iv the next ones */
static Bool makeKey(const char *password, const unsigned char salt[SALT_LEN], uint32_t iterations,
		    unsigned char key[BLOCK], unsigned char iv[BLOCK])
{
	unsigned char digest[32];
	unsigned int n = 0;
	EVP_MD_CTX *md = EVP_MD_CTX_new();
	uint32_t i;
	Bool ok = md != NULL;

	if (ok)
		ok = EVP_DigestInit_ex(md, EVP_sha256(), NULL) && EVP_DigestUpdate(md, password, strlen(password)) &&
		     EVP_DigestUpdate(md, salt, SALT_LEN) && EVP_DigestFinal_ex(md, digest, &n);
	for (i = 1; ok && i < iterations; i++)
		ok = EVP_DigestInit_ex(md, EVP_sha256(), NULL) && EVP_DigestUpdate(md, digest, n) &&
		     EVP_DigestFinal_ex(md, digest, &n);
	if (ok && n >= 2 * BLOCK) {
		memcpy(key, digest, BLOCK);
		memcpy(iv, digest + BLOCK, BLOCK);
	} else {
		ok = False;
	}
	OPENSSL_cleanse(digest, sizeof(digest));
	EVP_MD_CTX_free(md);
	return ok;
}

static Bool decrypt(const unsigned char *in, size_t len, const unsigned char key[BLOCK], const unsigned char iv[BLOCK],
		    unsigned char *out)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int n = 0, last = 0;
	Bool ok = c && EVP_DecryptInit_ex(c, EVP_aes_128_cbc(), NULL, key, iv) && EVP_CIPHER_CTX_set_padding(c, 0) &&
		  EVP_DecryptUpdate(c, out, &n, in, (int)len) && EVP_DecryptFinal_ex(c, out + n, &last);

	EVP_CIPHER_CTX_free(c);
	return ok && (size_t)(n + last) == len;
}

/* the schema of an item that says none, from its type: as the Secret Service's schemas name them */
static const char *schemaOf(uint32_t type)
{
	switch (type & 0xffff) {
	case 1:
		return "org.gnome.keyring.NetworkPassword";
	case 2:
		return "org.gnome.keyring.Note";
	case 3:
		return "org.gnome.keyring.ChainedKeyring";
	case 4:
		return "org.gnome.keyring.EncryptionKey";
	case 0x100:
		return "org.gnome.keyring.PkStorage";
	}
	return "org.freedesktop.Secret.Generic";
}

WMPropList *keyringfile_open(const unsigned char *data, size_t len, const char *password, char **name, char **why)
{
	Reader r = { data, data + len }, s;
	uint32_t flags, timeout, iterations, reserved, count, i, sealedLen;
	uint32_t *types = NULL;
	uint64_t ctime, mtime;
	unsigned char salt[SALT_LEN], key[BLOCK], iv[BLOCK], digest[EVP_MAX_MD_SIZE], *plain = NULL;
	unsigned int dlen = 0;
	WMPropList *items = NULL;

	*name = NULL;
	*why = NULL;
	if (!keyringfile_is(data, len) || data[MAGIC_LEN + 2] != 0 || data[MAGIC_LEN + 3] != 0) {
		*why = wstrdup(_("This is not a keyring file this broker reads (version 0, AES)"));
		return NULL;
	}
	r.at += MAGIC_LEN + 4;
	if (!string(&r, name) || !u64(&r, &ctime) || !u64(&r, &mtime) || !u32(&r, &flags) || !u32(&r, &timeout) ||
	    !u32(&r, &iterations) || (size_t)(r.end - r.at) < SALT_LEN)
		goto damaged;
	memcpy(salt, r.at, SALT_LEN);
	r.at += SALT_LEN;
	for (i = 0; i < 4; i++)
		if (!u32(&r, &reserved))
			goto damaged;
	if (!u32(&r, &count) || count > 100000 || iterations == 0 || iterations > MAX_ITERATIONS)
		goto damaged;
	/* the header's items: their types (the attributes here are hashed: those sealed are read) */
	types = wmalloc(sizeof(uint32_t) * (count + 1));
	for (i = 0; i < count; i++) {
		uint32_t id;

		if (!u32(&r, &id) || !u32(&r, &types[i]) || !attributes(&r, NULL))
			goto damaged;
	}
	if (!u32(&r, &sealedLen) || sealedLen % BLOCK != 0 || sealedLen < BLOCK || (uint32_t)(r.end - r.at) < sealedLen)
		goto damaged;
	plain = wmalloc(sealedLen);
	if (!makeKey(password, salt, iterations, key, iv) || !decrypt(r.at, sealedLen, key, iv, plain)) {
		*why = wstrdup(_("The keyring file could not be opened"));
		goto out;
	}
	/* its own password: the MD5 of what follows, first */
	if (!EVP_Digest(plain + BLOCK, sealedLen - BLOCK, digest, &dlen, EVP_md5(), NULL) || dlen != BLOCK ||
	    CRYPTO_memcmp(digest, plain, BLOCK) != 0)
		goto out;	/* why NULL: not its password */
	s.at = plain + BLOCK;
	s.end = plain + sealedLen;
	items = WMCreatePLArray(NULL);
	for (i = 0; i < count; i++) {
		char *label = NULL, *secret = NULL, *spare = NULL;
		uint64_t made, changed;
		uint32_t acls, j, k;
		WMPropList *attrs = NULL, *item;

		if (!string(&s, &label) || !string(&s, &secret) || !u64(&s, &made) || !u64(&s, &changed) ||
		    !string(&s, &spare) || !skip(&s, 16) || !attributes(&s, &attrs) || !u32(&s, &acls) || acls > 4096) {
			wfree(label);
			if (secret) {
				OPENSSL_cleanse(secret, strlen(secret));
				wfree(secret);
			}
			wfree(spare);
			if (attrs)
				WMReleasePropList(attrs);
			WMReleasePropList(items);
			items = NULL;
			goto damaged;
		}
		wfree(spare);
		/* its access lists: who may read it, as the other daemon has them; not kept here */
		for (j = 0; j < acls; j++) {
			uint32_t v;

			/* its flags, its program's name and path, a reserved string and number */
			if (!u32(&s, &v))
				break;
			for (k = 0; k < 3; k++) {
				char *t;

				if (!string(&s, &t))
					break;
				wfree(t);
			}
			if (k < 3 || !u32(&s, &v))
				break;
		}
		if (pl_get(attrs, "xdg:schema") == NULL)
			pl_put_str(attrs, "xdg:schema", schemaOf(types[i]));
		item = pl_dict("Label", label ? label : "", "ContentType", "text/plain", NULL);
		pl_put(item, "Attributes", attrs);
		pl_put(item, "Secret", WMCreatePLDataWithBytes((const unsigned char *)(secret ? secret : ""),
							(unsigned)(secret ? strlen(secret) : 0)));
		WMAddToPLArray(items, item);
		WMReleasePropList(item);
		wfree(label);
		if (secret) {
			OPENSSL_cleanse(secret, strlen(secret));
			wfree(secret);
		}
	}
	goto out;
damaged:
	*why = wstrdup(_("This keyring file is damaged"));
out:
	OPENSSL_cleanse(key, sizeof(key));
	OPENSSL_cleanse(iv, sizeof(iv));
	if (plain) {
		OPENSSL_cleanse(plain, sealedLen);
		wfree(plain);
	}
	wfree(types);
	if (items == NULL && *why == NULL)
		return NULL;	/* not its password */
	return items;
}
