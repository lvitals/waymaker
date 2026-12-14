/*
 * store.c -- the keyring file: the items sealed by a key from the password
 *
 * The file ($XDG_DATA_HOME/waymaker/keyring, 0600 in a folder 0700):
 *
 *   "WMSECRETS" and its version (1 byte)
 *   the salt (16 bytes), Argon2id's operations and memory (8 bytes each,
 *   little endian), the nonce (24 bytes)
 *   the index: how many items (4 bytes), then each item's id and its
 *   attributes as hashes (BLAKE2b of "name\0value" keyed by the salt): what
 *   is searched while the keyring is locked, without its names or values
 *   the items, sealed by XChaCha20-Poly1305 with all of the above as
 *   associated data: a property list (the label of the keyring, its
 *   dates, each item's label, attributes, secret, content type, dates)
 *
 * The key: Argon2id of the password (crypto_pwhash) at libsodium's moderate cost (a keyring
 * sealed at a lower one is sealed again at it when unlocked), 32 bytes in memory
 * locked and guarded (sodium_malloc), wiped when the keyring is locked
 * with the secrets. Written whole to a file beside it, then renamed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"

#include <sodium.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAGIC "WMSECRETS"
#define MAGIC_LEN 9
#define VERSION 1
#define SALT 16
#define NONCE crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
#define KEY crypto_aead_xchacha20poly1305_ietf_KEYBYTES
#define HEAD (MAGIC_LEN + 1 + SALT + 8 + 8 + NONCE)
#define MAX_FILE (64u << 20)

static unsigned long long limitOps;
static size_t limitMem;

int store_init(void)
{
	if (sodium_init() < 0)
		return 0;
	if (limitOps == 0) {
		/* a copy of the file is attacked offline: each guess costs 256 MiB and about a second */
		limitOps = crypto_pwhash_OPSLIMIT_MODERATE;
		limitMem = crypto_pwhash_MEMLIMIT_MODERATE;
	}
	return 1;
}

/* the cost of the key of the keyrings made from now on (the tests make it small) */
void store_set_limits(unsigned long long ops, size_t mem)
{
	limitOps = ops;
	limitMem = mem;
}

void store_wipe(void *p, size_t n)
{
	if (p)
		sodium_memzero(p, n);
}

char *store_default_path(void)
{
	return wxdguserdir(WXDGData, "waymaker/keyring");
}

static void putU32(unsigned char *p, uint32_t v)
{
	int i;

	for (i = 0; i < 4; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static void putU64(unsigned char *p, uint64_t v)
{
	int i;

	for (i = 0; i < 8; i++)
		p[i] = (unsigned char)(v >> (8 * i));
}

static uint32_t getU32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t getU64(const unsigned char *p)
{
	uint64_t v = 0;
	int i;

	for (i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static void freeItem(void *data)
{
	Item *it = data;

	if (it->secret) {
		store_wipe(it->secret, it->secretLen);
		wfree(it->secret);
	}
	wfree(it->label);
	wfree(it->contentType);
	wfree(it->hashes);
	if (it->attributes)
		WMReleasePropList(it->attributes);
	wfree(it);
}

/* the whole file: new bytes, NULL when it can not be read */
static unsigned char *readFile(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	unsigned char *data;
	size_t have = 0;

	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) != 0 || st.st_size <= 0 || (unsigned long long)st.st_size > MAX_FILE) {
		close(fd);
		return NULL;
	}
	data = wmalloc((size_t)st.st_size);
	while (have < (size_t)st.st_size) {
		ssize_t n = read(fd, data + have, (size_t)st.st_size - have);

		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		have += (size_t)n;
	}
	close(fd);
	if (have != (size_t)st.st_size) {
		wfree(data);
		return NULL;
	}
	*len = have;
	return data;
}

/* the header and the index read: where the sealed part begins (0: the file is not a keyring) */
static size_t readHead(Store *s, const unsigned char *data, size_t len, Bool items)
{
	size_t at = HEAD;
	uint32_t n, i;

	if (len < HEAD + 4 || memcmp(data, MAGIC, MAGIC_LEN) != 0 || data[MAGIC_LEN] != VERSION)
		return 0;
	memcpy(s->salt, data + MAGIC_LEN + 1, SALT);
	s->ops = getU64(data + MAGIC_LEN + 1 + SALT);
	s->mem = (size_t)getU64(data + MAGIC_LEN + 1 + SALT + 8);
	n = getU32(data + at);
	at += 4;
	for (i = 0; i < n; i++) {
		uint32_t id, h;
		Item *it;

		if (at + 8 > len)
			return 0;
		id = getU32(data + at);
		h = getU32(data + at + 4);
		at += 8;
		if (h > 1024 || at + (size_t)h * STORE_HASH > len)
			return 0;
		if (items) {
			it = wmalloc(sizeof(Item));
			it->id = (int)id;
			it->nhashes = h;
			it->hashes = h ? wmalloc((size_t)h * STORE_HASH) : NULL;
			if (h)
				memcpy(it->hashes, data + at, (size_t)h * STORE_HASH);
			WMAddToArray(s->items, it);
			if ((int)id >= s->nextId)
				s->nextId = (int)id + 1;
		}
		at += (size_t)h * STORE_HASH;
	}
	return at;
}

Store *store_open(const char *path)
{
	Store *s = wmalloc(sizeof(Store));
	unsigned char *data;
	size_t len = 0;

	s->path = wstrdup(path);
	s->items = WMCreateArrayWithDestructor(16, freeItem);
	s->nextId = 1;
	data = readFile(path, &len);
	s->exists = access(path, F_OK) == 0;
	if (data) {
		readHead(s, data, len, True);
		wfree(data);
	}
	return s;
}

void store_lock(Store *s)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(s->items); i++) {
		Item *it = WMGetFromArray(s->items, i);

		if (it->secret) {
			store_wipe(it->secret, it->secretLen);
			wfree(it->secret);
			it->secret = NULL;
			it->secretLen = 0;
		}
		if (it->attributes)
			WMReleasePropList(it->attributes);
		it->attributes = NULL;
		wfree(it->label);
		it->label = NULL;
		wfree(it->contentType);
		it->contentType = NULL;
	}
	if (s->key)
		sodium_free(s->key);
	s->key = NULL;
	s->unlocked = False;
}

void store_free(Store *s)
{
	store_lock(s);
	WMFreeArray(s->items);
	wfree(s->label);
	wfree(s->path);
	wfree(s);
}

/* the key from the password, with the salt and the limits of the store: True when made */
static Bool deriveKey(Store *s, const char *password, unsigned char *key)
{
	return crypto_pwhash(key, KEY, password, strlen(password), s->salt, s->ops, s->mem,
			     crypto_pwhash_ALG_ARGON2ID13) == 0;
}

/* an attribute as its hash: BLAKE2b of "name\0value", keyed by the salt */
static void hashAttribute(Store *s, const char *name, const char *value, unsigned char *out)
{
	crypto_generichash_state st;
	unsigned char zero = 0;

	crypto_generichash_init(&st, s->salt, SALT, STORE_HASH);
	crypto_generichash_update(&st, (const unsigned char *)name, strlen(name));
	crypto_generichash_update(&st, &zero, 1);
	crypto_generichash_update(&st, (const unsigned char *)value, strlen(value));
	crypto_generichash_final(&st, out, STORE_HASH);
}

static void rehash(Store *s, Item *it)
{
	WMPropList *keys = it->attributes ? WMGetPLDictionaryKeys(it->attributes) : NULL;
	unsigned i, n = keys ? (unsigned)WMGetPropListItemCount(keys) : 0;

	wfree(it->hashes);
	it->hashes = n ? wmalloc((size_t)n * STORE_HASH) : NULL;
	it->nhashes = n;
	for (i = 0; i < n; i++) {
		WMPropList *k = WMGetFromPLArray(keys, (int)i), *v = WMGetFromPLDictionary(it->attributes, k);

		hashAttribute(s, WMGetFromPLString(k), v && WMIsPLString(v) ? WMGetFromPLString(v) : "",
			      it->hashes + (size_t)i * STORE_HASH);
	}
	if (keys)
		WMReleasePropList(keys);
}

static const char *plGet(WMPropList *d, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = d && WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *plGetList(WMPropList *d, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = d && WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v;
}

static void plPut(WMPropList *d, const char *key, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key);

	WMPutInPLDictionary(d, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static WMPropList *plNumber(long n)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%ld", n);
	return WMCreatePLString(buf);
}

/* the items of the opened plain text taken in (their hashes kept from the index) */
static Bool readItems(Store *s, const char *text)
{
	WMPropList *all = WMCreatePropListFromDescription(text), *list;
	int i;

	if (all == NULL || !WMIsPLDictionary(all)) {
		if (all)
			WMReleasePropList(all);
		return False;
	}
	wfree(s->label);
	s->label = wstrdup(plGet(all, "Label") ? plGet(all, "Label") : "Login");
	s->created = plGet(all, "Created") ? atol(plGet(all, "Created")) : 0;
	s->modified = plGet(all, "Modified") ? atol(plGet(all, "Modified")) : 0;
	s->ownPassword = plGet(all, "OwnPassword") && strcmp(plGet(all, "OwnPassword"), "YES") == 0;
	WMEmptyArray(s->items);
	s->nextId = plGet(all, "NextId") ? atoi(plGet(all, "NextId")) : 1;
	list = plGetList(all, "Items");
	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list); i++) {
		WMPropList *d = WMGetFromPLArray(list, i), *attrs = plGetList(d, "Attributes"), *secret = plGetList(d, "Secret");
		Item *it = wmalloc(sizeof(Item));

		it->id = plGet(d, "Id") ? atoi(plGet(d, "Id")) : s->nextId;
		if (it->id >= s->nextId)
			s->nextId = it->id + 1;
		it->label = wstrdup(plGet(d, "Label") ? plGet(d, "Label") : "");
		it->contentType = wstrdup(plGet(d, "ContentType") ? plGet(d, "ContentType") : "text/plain");
		it->created = plGet(d, "Created") ? atol(plGet(d, "Created")) : 0;
		it->modified = plGet(d, "Modified") ? atol(plGet(d, "Modified")) : 0;
		it->attributes = attrs && WMIsPLDictionary(attrs) ? WMDeepCopyPropList(attrs) : WMCreatePLDictionary(NULL, NULL);
		if (secret && WMIsPLData(secret)) {
			it->secretLen = (size_t)WMGetPLDataLength(secret);
			it->secret = wmalloc(it->secretLen + 1);
			memcpy(it->secret, WMGetPLDataBytes(secret), it->secretLen);
			/* the parsed copy wiped before it is freed */
			store_wipe((void *)WMGetPLDataBytes(secret), it->secretLen);
		} else {
			it->secret = wmalloc(1);
		}
		rehash(s, it);
		WMAddToArray(s->items, it);
	}
	WMReleasePropList(all);
	return True;
}

int store_unlock(Store *s, const char *password)
{
	unsigned char *data, *plain, key[KEY];
	unsigned long long plainLen;
	size_t len = 0, at;

	if (s->unlocked)
		return STORE_OK;
	if (!s->exists) {
		/* the first time: made with this password */
		randombytes_buf(s->salt, SALT);
		s->ops = limitOps;
		s->mem = limitMem;
		if ((s->key = sodium_malloc(KEY)) == NULL || !deriveKey(s, password, s->key)) {
			store_lock(s);
			return STORE_ERROR;
		}
		s->unlocked = True;
		wfree(s->label);
		s->label = wstrdup("Login");
		s->created = s->modified = (long)time(NULL);
		WMEmptyArray(s->items);
		s->nextId = 1;
		if (store_save(s) != STORE_OK) {
			store_lock(s);
			return STORE_ERROR;
		}
		return STORE_OK;
	}
	if ((data = readFile(s->path, &len)) == NULL)
		return STORE_ERROR;
	if ((at = readHead(s, data, len, False)) == 0 || len - at < crypto_aead_xchacha20poly1305_ietf_ABYTES) {
		wfree(data);
		return STORE_BROKEN;
	}
	if (!deriveKey(s, password, key)) {
		wfree(data);
		return STORE_ERROR;
	}
	plain = sodium_malloc(len - at + 1);
	if (plain == NULL ||
	    crypto_aead_xchacha20poly1305_ietf_decrypt(plain, &plainLen, NULL, data + at, len - at, data, at,
						       data + HEAD - NONCE, key) != 0) {
		store_wipe(key, KEY);
		if (plain)
			sodium_free(plain);
		wfree(data);
		return STORE_WRONG;
	}
	wfree(data);
	plain[plainLen] = 0;
	if (!readItems(s, (const char *)plain)) {
		store_wipe(key, KEY);
		sodium_free(plain);
		return STORE_BROKEN;
	}
	sodium_free(plain);	/* wiped by it */
	s->key = sodium_malloc(KEY);
	if (s->key == NULL) {
		store_wipe(key, KEY);
		store_lock(s);
		return STORE_ERROR;
	}
	memcpy(s->key, key, KEY);
	store_wipe(key, KEY);
	s->unlocked = True;
	/* sealed at a cost lower than the one of now (an older keyring): sealed again at this one, the
	 * password at hand */
	if (!s->checking && (s->ops < limitOps || s->mem < limitMem))
		store_rekey(s, password);
	return STORE_OK;
}

static void keepBytes(void *bytes)
{
	(void)bytes;	/* the item's: freed with it */
}

/* the plain text of the items: new, wiped by the caller */
static char *plainText(Store *s)
{
	WMPropList *all = WMCreatePLDictionary(NULL, NULL), *list = WMCreatePLArray(NULL);
	char *text;
	int i;

	plPut(all, "Label", WMCreatePLString(s->label ? s->label : "Login"));
	plPut(all, "Created", plNumber(s->created));
	plPut(all, "Modified", plNumber(s->modified));
	plPut(all, "NextId", plNumber(s->nextId));
	if (s->ownPassword)
		plPut(all, "OwnPassword", WMCreatePLString("YES"));
	for (i = 0; i < (int)WMGetArrayItemCount(s->items); i++) {
		Item *it = WMGetFromArray(s->items, i);
		WMPropList *d = WMCreatePLDictionary(NULL, NULL);

		plPut(d, "Id", plNumber(it->id));
		plPut(d, "Label", WMCreatePLString(it->label ? it->label : ""));
		plPut(d, "Attributes", it->attributes ? WMRetainPropList(it->attributes) : WMCreatePLDictionary(NULL, NULL));
		/* the item's own bytes, not a copy: nothing more to wipe */
		plPut(d, "Secret", WMCreatePLDataWithBytesNoCopy(it->secret, (unsigned)it->secretLen, keepBytes));
		plPut(d, "ContentType", WMCreatePLString(it->contentType ? it->contentType : "text/plain"));
		plPut(d, "Created", plNumber(it->created));
		plPut(d, "Modified", plNumber(it->modified));
		WMAddToPLArray(list, d);
		WMReleasePropList(d);
	}
	plPut(all, "Items", list);
	text = WMGetPropListDescription(all, False);
	WMReleasePropList(all);
	return text;
}

static int writeAll(int fd, const unsigned char *p, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, n);

		if (w < 0) {
			if (errno == EINTR)
				continue;
			return 0;
		}
		p += w;
		n -= (size_t)w;
	}
	return 1;
}

int store_save(Store *s)
{
	unsigned char *head, *sealed;
	unsigned long long sealedLen;
	size_t headLen, at, i;
	char *text, *tmp, *slash;
	int fd, ok;

	if (!s->unlocked)
		return STORE_ERROR;
	headLen = HEAD + 4;
	for (i = 0; i < (size_t)WMGetArrayItemCount(s->items); i++) {
		Item *it = WMGetFromArray(s->items, (int)i);

		rehash(s, it);
		headLen += 8 + (size_t)it->nhashes * STORE_HASH;
	}
	head = wmalloc(headLen);
	memcpy(head, MAGIC, MAGIC_LEN);
	head[MAGIC_LEN] = VERSION;
	memcpy(head + MAGIC_LEN + 1, s->salt, SALT);
	putU64(head + MAGIC_LEN + 1 + SALT, s->ops);
	putU64(head + MAGIC_LEN + 1 + SALT + 8, s->mem);
	randombytes_buf(head + HEAD - NONCE, NONCE);	/* a new nonce each time */
	putU32(head + HEAD, (uint32_t)WMGetArrayItemCount(s->items));
	at = HEAD + 4;
	for (i = 0; i < (size_t)WMGetArrayItemCount(s->items); i++) {
		Item *it = WMGetFromArray(s->items, (int)i);

		putU32(head + at, (uint32_t)it->id);
		putU32(head + at + 4, it->nhashes);
		at += 8;
		if (it->nhashes)
			memcpy(head + at, it->hashes, (size_t)it->nhashes * STORE_HASH);
		at += (size_t)it->nhashes * STORE_HASH;
	}
	text = plainText(s);
	sealed = wmalloc(strlen(text) + crypto_aead_xchacha20poly1305_ietf_ABYTES);
	crypto_aead_xchacha20poly1305_ietf_encrypt(sealed, &sealedLen, (const unsigned char *)text, strlen(text), head,
						   headLen, NULL, head + HEAD - NONCE, s->key);
	store_wipe(text, strlen(text));
	wfree(text);

	/* its folder (0700), the file beside it, then over it */
	tmp = wstrprintf("%s.new", s->path);
	if ((slash = strrchr(tmp, '/')) != NULL) {
		*slash = 0;
		wmkdirhier(tmp);
		chmod(tmp, 0700);
		*slash = '/';
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	ok = fd >= 0 && writeAll(fd, head, headLen) && writeAll(fd, sealed, (size_t)sealedLen) && fsync(fd) == 0;
	if (fd >= 0 && close(fd) != 0)
		ok = 0;
	if (ok && rename(tmp, s->path) != 0)
		ok = 0;
	/* the folder too: the new name outlasts a crash */
	if (ok && (slash = strrchr(tmp, '/')) != NULL) {
		int dir;

		*slash = 0;
		if ((dir = open(tmp, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) >= 0) {
			fsync(dir);
			close(dir);
		}
		*slash = '/';
	}
	if (!ok)
		unlink(tmp);
	wfree(tmp);
	wfree(head);
	wfree(sealed);
	if (ok)
		s->exists = True;
	return ok ? STORE_OK : STORE_ERROR;
}

int store_rekey(Store *s, const char *password)
{
	unsigned char *key;

	if (!s->unlocked)
		return STORE_ERROR;
	if ((key = sodium_malloc(KEY)) == NULL)
		return STORE_ERROR;
	randombytes_buf(s->salt, SALT);
	s->ops = limitOps;
	s->mem = limitMem;
	if (!deriveKey(s, password, key)) {
		sodium_free(key);
		return STORE_ERROR;
	}
	sodium_free(s->key);
	s->key = key;
	return store_save(s);
}

/* whether the file is sealed with this password: opened apart, the keyring as it was */
int store_check(Store *s, const char *password)
{
	Store *other;
	int r;

	if (!s->exists)
		return STORE_ERROR;
	other = store_open(s->path);
	other->checking = True;
	r = other->exists ? store_unlock(other, password) : STORE_ERROR;
	store_free(other);
	return r;
}

Item *store_item(Store *s, int id)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(s->items); i++) {
		Item *it = WMGetFromArray(s->items, i);

		if (it->id == id)
			return it;
	}
	return NULL;
}

Item *store_add(Store *s, const char *label, WMPropList *attributes, const unsigned char *secret, size_t len,
		const char *contentType)
{
	Item *it = wmalloc(sizeof(Item));

	it->id = s->nextId++;
	it->label = wstrdup(label ? label : "");
	it->attributes = attributes ? WMDeepCopyPropList(attributes) : WMCreatePLDictionary(NULL, NULL);
	it->created = it->modified = (long)time(NULL);
	it->contentType = NULL;
	store_set_secret(s, it, secret, len, contentType);
	rehash(s, it);
	WMAddToArray(s->items, it);
	return it;
}

void store_remove(Store *s, Item *it)
{
	WMRemoveFromArray(s->items, it);
}

void store_set_attributes(Store *s, Item *it, WMPropList *attributes)
{
	if (it->attributes)
		WMReleasePropList(it->attributes);
	it->attributes = WMDeepCopyPropList(attributes);
	it->modified = (long)time(NULL);
	rehash(s, it);
}

void store_set_secret(Store *s, Item *it, const unsigned char *secret, size_t len, const char *contentType)
{
	(void)s;
	if (it->secret) {
		store_wipe(it->secret, it->secretLen);
		wfree(it->secret);
	}
	it->secret = wmalloc(len + 1);
	if (len)
		memcpy(it->secret, secret, len);
	it->secretLen = len;
	wfree(it->contentType);
	it->contentType = wstrdup(contentType && *contentType ? contentType : "text/plain");
	it->modified = (long)time(NULL);
}

Bool store_matches(Store *s, Item *it, WMPropList *attributes)
{
	WMPropList *keys = attributes && WMIsPLDictionary(attributes) ? WMGetPLDictionaryKeys(attributes) : NULL;
	int i, n = keys ? WMGetPropListItemCount(keys) : 0;
	Bool all = True;

	for (i = 0; i < n && all; i++) {
		WMPropList *k = WMGetFromPLArray(keys, i), *v = WMGetFromPLDictionary(attributes, k);
		unsigned char h[STORE_HASH];
		unsigned j;
		Bool found = False;

		hashAttribute(s, WMGetFromPLString(k), v && WMIsPLString(v) ? WMGetFromPLString(v) : "", h);
		for (j = 0; j < it->nhashes && !found; j++)
			found = sodium_memcmp(h, it->hashes + (size_t)j * STORE_HASH, STORE_HASH) == 0;
		all = found;
	}
	if (keys)
		WMReleasePropList(keys);
	return all;
}
