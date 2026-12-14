/*
 * wmsecrets.h -- the keyring of Waymaker's session: its parts
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMSECRETS_H
#define WMSECRETS_H

#include <WINGs/WINGs.h>

#include <stddef.h>
#include <stdint.h>

#define MAX_PASSWORD 4096	/* the most a password given on the input is read */

/* --- the keyring file (store.c) ------------------------------------------------- */

typedef struct {
	int id;	/* its object path: .../collection/login/<id> */
	char *label;
	WMPropList *attributes;	/* a dictionary of strings; NULL while locked */
	unsigned char *secret;	/* NULL while locked */
	size_t secretLen;
	char *contentType;
	long created, modified;
	unsigned nhashes;	/* its attributes as hashes, readable while locked (searched) */
	unsigned char *hashes;	/* nhashes * STORE_HASH bytes */
} Item;

#define STORE_HASH 32

typedef struct {
	char *path;
	Bool exists;	/* the file is there */
	Bool unlocked;
	unsigned char *key;	/* STORE_KEY bytes, locked in memory; NULL while locked */
	unsigned char salt[16];
	unsigned long long ops;
	size_t mem;
	char *label;
	long created, modified;
	Bool ownPassword;	/* a password chosen for it, not the login's: kept when the login's differs */
	Bool checking;	/* opened only to check a password: never written */
	int nextId;
	WMArray *items;	/* Item*: while locked, their ids and hashes only */
} Store;

enum { STORE_OK, STORE_WRONG, STORE_BROKEN, STORE_ERROR };

int store_init(void);	/* libsodium ready; 0 when it can not be */
void store_set_limits(unsigned long long ops, size_t mem);	/* the cost of the keys made from now on */
Store *store_open(const char *path);	/* the items known while locked (their hashes); never NULL */
void store_free(Store *s);
int store_unlock(Store *s, const char *password);	/* made with it when there is no file */
void store_lock(Store *s);
int store_save(Store *s);
int store_rekey(Store *s, const char *password);	/* sealed again with another password */
int store_check(Store *s, const char *password);	/* STORE_OK: the file is sealed with this password */
char *store_default_path(void);	/* new */
Item *store_item(Store *s, int id);
Item *store_add(Store *s, const char *label, WMPropList *attributes, const unsigned char *secret, size_t len,
		const char *contentType);
void store_remove(Store *s, Item *it);
void store_set_attributes(Store *s, Item *it, WMPropList *attributes);
void store_set_secret(Store *s, Item *it, const unsigned char *secret, size_t len, const char *contentType);
Bool store_matches(Store *s, Item *it, WMPropList *attributes);	/* the item has all of them (locked too) */
void store_wipe(void *p, size_t n);

/* --- the encrypted session (dh.c) ---------------------------------------------- */

#define DH_BYTES 128	/* the 1024-bit group of RFC 2409 */
#define AES_KEY 16
#define AES_BLOCK 16
#define DH_ALGORITHM "dh-ietf1024-sha256-aes128-cbc-pkcs7"

void dh_keypair(unsigned char *priv, unsigned char *pub);	/* DH_BYTES each, big endian */
/* the shared secret (DH_BYTES) of our private key and the peer's public one: 0 when that key is not acceptable */
int dh_shared(const unsigned char *priv, const unsigned char *peer, size_t peerLen, unsigned char *shared);
void dh_session_key(const unsigned char *shared, unsigned char *key);	/* AES_KEY bytes */
void dh_modexp_bytes(const unsigned char *base, size_t baseLen, const unsigned char *exp, unsigned char *out);
void aes128_encrypt_block(const unsigned char *key, unsigned char *block);
unsigned char *aes128_cbc_encrypt(const unsigned char *key, const unsigned char *plain, size_t len,
				  unsigned char *iv, size_t *outLen);
unsigned char *aes128_cbc_decrypt(const unsigned char *key, const unsigned char *iv, const unsigned char *sealed,
				  size_t len, size_t *outLen);

/* --- the prompt (prompt.c) ------------------------------------------------------- */

/* done: the password typed (NULL: dismissed), and for a change the new one; the window stays until prompt_close */
typedef void PromptDone(const char *password, const char *newPassword, void *data);

enum { PROMPT_UNLOCK, PROMPT_CREATE, PROMPT_OLD, PROMPT_CHANGE };
void prompt_show(int kind, PromptDone *done, void *data);
void prompt_wrong(void);	/* the password typed was wrong: said, asked again */
void prompt_close(void);
Bool prompt_available(void);	/* a display to show it on */

/* --- the service (service.c) ----------------------------------------------------- */

/* on the session bus, the keyring given: 1; 0 without a bus; -1 when the name is another program's */
int service_start(Store *store, const char *loginPassword);
void service_stop(void);
/* the keyring's own helper: an item made, changed or deleted by it (ItemCreated...) signalled */
void service_item_signal(const char *member, Item *it);
/* the keyring unlocked for the helper: done(True) once it is, done(False) when the person cancelled */
void service_unlock(void (*done)(Bool unlocked, void *data), void *data);
Bool service_sealed(Item *it);	/* kept from the programs of the session: given only to the helper */

/* --- the keyring's own helper (helper.c) ---------------------------------------- */

/* the helper's socket made, the helper started by its first connection (path NULL: the installed one; none: no helper) */
void helper_listen(Store *store, const char *path);
void helper_stop(void);

/* --- the login's daemon and the session (control.c) ------------------------------ */

char *control_path(void);	/* new */
int control_listen(void);	/* the socket, -1 when it can not be made */
/* the session's bus and display given to a daemon waiting (True: it serves) */
Bool control_handoff(void);
/* one connection of the session read: its variables set; the answer written later */
int control_accept(int listener);
void control_answer(int fd, Bool ok);

#endif
