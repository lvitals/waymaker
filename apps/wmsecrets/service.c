/*
 * service.c -- the Secret Service on the session bus
 *
 * org.freedesktop.secrets, as the freedesktop.org Secret Service API has
 * it, over libwings' own D-Bus:
 *
 *   /org/freedesktop/secrets                 the service (OpenSession,
 *       SearchItems, Unlock, Lock, GetSecrets, ReadAlias, SetAlias,
 *       CreateCollection: the one there is)
 *   .../collection/login, .../aliases/default   the keyring (SearchItems,
 *       CreateItem; Delete refused: it is the person's only one)
 *   .../collection/login/N                   an item (GetSecret,
 *       SetSecret, Delete)
 *   .../session/N                            a session (Close): plain,
 *       or encrypted (dh-ietf1024-sha256-aes128-cbc-pkcs7: the secrets
 *       sealed on the bus by a key agreed with the program, dh.c)
 *   .../prompt/N                             a prompt (Prompt, Dismiss;
 *       Completed signalled): the keyring's password asked (prompt.c)
 *
 * Properties through org.freedesktop.DBus.Properties; ItemCreated,
 * ItemDeleted, ItemChanged signalled by the collection. What is locked
 * answers IsLocked; the sessions and prompts of a program are forgotten
 * when it leaves the bus (NameOwnerChanged).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"
#include <WINGs/WSecrets.h>

#include <sodium.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define NAME "org.freedesktop.secrets"
#define BASE "/org/freedesktop/secrets"
#define COLLECTION BASE "/collection/login"
#define ALIAS BASE "/aliases/default"
#define SESSIONS BASE "/session/"
#define PROMPTS BASE "/prompt/"
#define IF_SERVICE "org.freedesktop.Secret.Service"
#define IF_COLLECTION "org.freedesktop.Secret.Collection"
#define IF_ITEM "org.freedesktop.Secret.Item"
#define IF_SESSION "org.freedesktop.Secret.Session"
#define IF_PROMPT "org.freedesktop.Secret.Prompt"
#define IF_PROPS "org.freedesktop.DBus.Properties"
#define IF_WAYMAKER "org.waymaker.Secrets"	/* what the standard lacks: the password changed */
#define ERR_SEALED "org.waymaker.Secrets.Error.Sealed"
#define ERR_LOCKED "org.freedesktop.Secret.Error.IsLocked"
#define ERR_NO_OBJECT "org.freedesktop.Secret.Error.NoSuchObject"
#define ERR_NO_SESSION "org.freedesktop.Secret.Error.NoSession"
#define ERR_NOT_SUPPORTED "org.freedesktop.DBus.Error.NotSupported"
#define ERR_UNKNOWN "org.freedesktop.DBus.Error.UnknownMethod"
#define ERR_ARGS "org.freedesktop.DBus.Error.InvalidArgs"
#define ERR_FAILED "org.freedesktop.DBus.Error.Failed"
#define LABEL_KEY "org.freedesktop.Secret.Item.Label"
#define ATTRIBUTES_KEY "org.freedesktop.Secret.Item.Attributes"

typedef struct {
	int id;
	char *owner;	/* the bus name of the program that opened it */
	Bool encrypted;	/* the secrets sealed by key (AES-128-CBC), each with an IV of its own */
	unsigned char key[AES_KEY];
} Session;

typedef struct {
	int id;
	int kind;	/* PROMPT_UNLOCK: the keyring unlocked; PROMPT_CHANGE: its password changed */
	char *owner;
	WMPropList *objects;	/* what Unlock was asked for: told back when unlocked */
	Bool shown;
	void (*finished)(Bool unlocked, void *data);	/* the helper's: told instead of a signal on the bus */
	void *finishedData;
} Prompt;

static struct {
	WMDBus *bus;
	WMHandlerID input;
	Store *store;
	char *login;	/* the login's password, the keyring sealed with another: kept to seal it with this one */
	WMArray *sessions, *prompts;
	int nextSession, nextPrompt;
	Prompt *showing;
} sv;

static void freeSession(void *data)
{
	Session *s = data;

	sodium_memzero(s->key, sizeof(s->key));
	wfree(s->owner);
	wfree(s);
}

static void freePrompt(void *data)
{
	Prompt *p = data;

	wfree(p->owner);
	if (p->objects)
		WMReleasePropList(p->objects);
	wfree(p);
}

/* --- values -------------------------------------------------------------------------- */

static WMPropList *str(const char *s)
{
	return WMCreatePLString(s ? s : "");
}

/* an array of the values given, NULL ended, each taken */
static WMPropList *list(WMPropList *first, ...)
{
	WMPropList *a = WMCreatePLArray(NULL), *v;
	va_list ap;

	va_start(ap, first);
	for (v = first; v; v = va_arg(ap, WMPropList *)) {
		WMAddToPLArray(a, v);
		WMReleasePropList(v);
	}
	va_end(ap);
	return a;
}

static WMPropList *variant(const char *sig, WMPropList *value)
{
	WMPropList *v = WMDBusVariant(sig, value);

	WMReleasePropList(value);
	return v;
}

static WMPropList *number(long n)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%ld", n);
	return str(buf);
}

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *arg(WMPropList *args, int i)
{
	return args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;
}

static char *itemPath(Item *it)
{
	return wstrprintf(COLLECTION "/%d", it->id);
}

/* the item of a path (.../collection/login/N or .../aliases/default/N), NULL when none */
static Item *itemOf(const char *path)
{
	const char *rest = NULL;
	char *end;
	long id;

	if (strncmp(path, COLLECTION "/", sizeof(COLLECTION)) == 0)
		rest = path + sizeof(COLLECTION);
	else if (strncmp(path, ALIAS "/", sizeof(ALIAS)) == 0)
		rest = path + sizeof(ALIAS);
	if (rest == NULL || *rest == 0)
		return NULL;
	id = strtol(rest, &end, 10);
	return *end == 0 ? store_item(sv.store, (int)id) : NULL;
}

static Bool isCollection(const char *path)
{
	return strcmp(path, COLLECTION) == 0 || strcmp(path, ALIAS) == 0;
}

static Session *sessionOf(const char *path)
{
	int i;

	for (i = 0; path && i < (int)WMGetArrayItemCount(sv.sessions); i++) {
		Session *s = WMGetFromArray(sv.sessions, i);
		char buf[64];

		snprintf(buf, sizeof(buf), SESSIONS "%d", s->id);
		if (strcmp(buf, path) == 0)
			return s;
	}
	return NULL;
}

static Prompt *promptOf(const char *path)
{
	int i;

	for (i = 0; path && i < (int)WMGetArrayItemCount(sv.prompts); i++) {
		Prompt *p = WMGetFromArray(sv.prompts, i);
		char buf[64];

		snprintf(buf, sizeof(buf), PROMPTS "%d", p->id);
		if (strcmp(buf, path) == 0)
			return p;
	}
	return NULL;
}

/* the paths of the items, as ao */
static WMPropList *itemPaths(Bool (*want)(Item *, void *), void *data)
{
	WMPropList *a = WMCreatePLArray(NULL);
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(sv.store->items); i++) {
		Item *it = WMGetFromArray(sv.store->items, i);

		if (want == NULL || want(it, data)) {
			char *p = itemPath(it);
			WMPropList *v = str(p);

			WMAddToPLArray(a, v);
			WMReleasePropList(v);
			wfree(p);
		}
	}
	return a;
}

static Bool matches(Item *it, void *attrs)
{
	return store_matches(sv.store, it, attrs);
}

static Session *sessionOf(const char *path);

/*
 * The secret of an item as (oayays) for the session: plain, no
 * parameters and the value; encrypted, the IV and the value sealed
 */
static WMPropList *secretOf(Item *it, const char *session)
{
	Session *s = sessionOf(session);
	const unsigned char *bytes = it->secret ? it->secret : (const unsigned char *)"";
	WMPropList *params, *value;

	if (s && s->encrypted) {
		unsigned char iv[AES_BLOCK], *sealed;
		size_t n;

		sealed = aes128_cbc_encrypt(s->key, bytes, it->secretLen, iv, &n);
		params = WMCreatePLDataWithBytes(iv, AES_BLOCK);
		value = WMCreatePLDataWithBytes(sealed, (unsigned)n);
		wfree(sealed);
	} else {
		params = WMCreatePLDataWithBytes((const unsigned char *)"", 0);
		value = WMCreatePLDataWithBytes(bytes, (unsigned)it->secretLen);
	}
	return list(str(session), params, value, str(it->contentType ? it->contentType : "text/plain"), NULL);
}

/*
 * A secret given, (oayays), opened by its session: new bytes (*len),
 * wiped by the caller; NULL with *error the name of what is wrong. The
 * message's copy wiped.
 */
static unsigned char *openSecret(WMPropList *secret, size_t *len, const char **error)
{
	WMPropList *params, *value;
	Session *s;
	unsigned char *out;

	if (secret == NULL || !WMIsPLArray(secret) || WMGetPropListItemCount(secret) < 4 ||
	    !WMIsPLData(params = WMGetFromPLArray(secret, 1)) || !WMIsPLData(value = WMGetFromPLArray(secret, 2))) {
		*error = ERR_ARGS;
		return NULL;
	}
	if ((s = sessionOf(argString(secret, 0))) == NULL) {
		*error = ERR_NO_SESSION;
		return NULL;
	}
	if (s->encrypted) {
		out = WMGetPLDataLength(params) == AES_BLOCK ?
			aes128_cbc_decrypt(s->key, WMGetPLDataBytes(params), WMGetPLDataBytes(value),
					   (size_t)WMGetPLDataLength(value), len) : NULL;
		if (out == NULL)
			*error = ERR_ARGS;	/* not sealed by this session's key */
	} else {
		*len = (size_t)WMGetPLDataLength(value);
		out = wmalloc(*len + 1);
		memcpy(out, WMGetPLDataBytes(value), *len);
		store_wipe((void *)WMGetPLDataBytes(value), *len);
	}
	return out;
}

static void reply(WMDBusMessage *m, const char *sig, WMPropList *args)
{
	WMDBusReply(sv.bus, m, sig, args);
	if (args)
		WMReleasePropList(args);
}

static void fail(WMDBusMessage *m, const char *name, const char *text)
{
	WMDBusReplyError(sv.bus, m, name, text);
}

static void signalItem(const char *member, Item *it)
{
	char *p = itemPath(it);
	WMPropList *args = list(str(p), NULL);

	WMDBusSignal(sv.bus, COLLECTION, IF_COLLECTION, member, "o", args);
	WMReleasePropList(args);
	wfree(p);
}

static Bool saved(WMDBusMessage *m)
{
	if (store_save(sv.store) == STORE_OK)
		return True;
	fail(m, ERR_FAILED, "the keyring could not be written");
	return False;
}

/* --- the collection's changes ------------------------------------------------------------ */

static WMPropList *boolean(Bool b);

/* the collection locked, unlocked, renamed or sealed with another password: said on the bus */
static void collectionChanged(void)
{
	WMPropList *changed = WMCreatePLDictionary(NULL, NULL), *k = str("Locked"), *v = variant("b", boolean(!sv.store->unlocked));
	WMPropList *args;

	WMPutInPLDictionary(changed, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	args = list(str(IF_COLLECTION), changed, WMCreatePLArray(NULL), NULL);
	WMDBusSignal(sv.bus, COLLECTION, IF_PROPS, "PropertiesChanged", "sa{sv}as", args);
	WMReleasePropList(args);
	args = list(str(COLLECTION), NULL);
	WMDBusSignal(sv.bus, BASE, IF_SERVICE, "CollectionChanged", "o", args);
	WMReleasePropList(args);
}

/* --- sealed items ------------------------------------------------------------------------ */

/* an item kept from the programs of the session: its secret given only to the keyring's helper (helper.c) */
Bool service_sealed(Item *it)
{
	static WMPropList *sealed;

	if (sealed == NULL) {
		WMPropList *k = str(WMSecretSealedAttribute), *v = str("yes");

		sealed = WMCreatePLDictionary(k, v, NULL);
		WMReleasePropList(k);
		WMReleasePropList(v);
	}
	return store_matches(sv.store, it, sealed);
}

/* attributes that would seal an item: only the helper makes those */
static Bool sealing(WMPropList *attrs)
{
	WMPropList *k;
	Bool has;

	if (attrs == NULL || !WMIsPLDictionary(attrs))
		return False;
	k = str(WMSecretSealedAttribute);
	has = WMGetFromPLDictionary(attrs, k) != NULL;
	WMReleasePropList(k);
	return has;
}

void service_item_signal(const char *member, Item *it)
{
	signalItem(member, it);
}

/* --- prompts ------------------------------------------------------------------------- */

static void showNext(void);

/* the prompt over: Completed (dismissed, or what is unlocked now), forgotten, the next one shown */
static void complete(Prompt *p, Bool dismissed)
{
	char path[64];
	WMPropList *args;

	if (p->finished) {
		p->finished(!dismissed, p->finishedData);
	} else {
		snprintf(path, sizeof(path), PROMPTS "%d", p->id);
		args = list(str(dismissed ? "YES" : "NO"),
			    variant("ao", dismissed || p->objects == NULL ? WMCreatePLArray(NULL) : WMRetainPropList(p->objects)), NULL);
		WMDBusSignal(sv.bus, path, IF_PROMPT, "Completed", "bv", args);
		WMReleasePropList(args);
	}
	if (sv.showing == p) {
		sv.showing = NULL;
		prompt_close();
	}
	WMRemoveFromArray(sv.prompts, p);
	showNext();
}

static void forgetLogin(void)
{
	if (sv.login) {
		sodium_free(sv.login);
		sv.login = NULL;
	}
}

/* the passwords typed for a change: the one it has checked (or unlocking it), then sealed with the new one */
static void changeAnswered(Prompt *p, const char *password, const char *newPassword)
{
	int r = sv.store->unlocked ? store_check(sv.store, password) : store_unlock(sv.store, password);

	if (r == STORE_WRONG) {
		prompt_wrong();
		return;
	}
	if (r != STORE_OK || newPassword == NULL) {
		complete(p, True);
		return;
	}
	/* chosen by the person: a login with another password no longer seals it with that one */
	sv.store->ownPassword = True;
	if (store_rekey(sv.store, newPassword) != STORE_OK) {
		complete(p, True);
		return;
	}
	forgetLogin();
	collectionChanged();
	complete(p, False);
}

/* the password typed in the prompt shown */
static void answered(const char *password, const char *newPassword, void *data)
{
	Prompt *p = data;
	Bool wasLocked = !sv.store->unlocked;
	int r;

	if (sv.showing != p)
		return;
	if (password == NULL) {
		complete(p, True);
		return;
	}
	if (p->kind == PROMPT_CHANGE && sv.store->exists) {
		changeAnswered(p, password, newPassword);
		return;
	}
	r = store_unlock(sv.store, password);
	if (r == STORE_WRONG) {
		prompt_wrong();
		return;
	}
	if (r != STORE_OK) {
		complete(p, True);
		return;
	}
	if (sv.login) {
		/* the account's password changed: the keyring sealed with the login's from now on, unless the person
		 * chose one of its own */
		if (!sv.store->ownPassword)
			store_rekey(sv.store, sv.login);
		forgetLogin();
	}
	if (wasLocked)
		collectionChanged();
	complete(p, False);
}

/* the first prompt asked to be shown, when none is: on the screen, or over at once when it can not be */
static void showNext(void)
{
	int i, kind;

	if (sv.showing)
		return;
	for (i = 0; i < (int)WMGetArrayItemCount(sv.prompts); i++) {
		Prompt *p = WMGetFromArray(sv.prompts, i);

		if (!p->shown)
			continue;
		if (p->kind == PROMPT_UNLOCK && sv.store->unlocked) {	/* another prompt unlocked it meanwhile */
			complete(p, False);
			return;
		}
		if (!prompt_available()) {
			complete(p, True);
			return;
		}
		sv.showing = p;
		if (!sv.store->exists)
			kind = PROMPT_CREATE;
		else if (p->kind == PROMPT_CHANGE)
			kind = PROMPT_CHANGE;
		else
			kind = sv.login ? PROMPT_OLD : PROMPT_UNLOCK;
		prompt_show(kind, answered, p);
		return;
	}
}

static void promptCall(WMDBusMessage *m, const char *member, const char *path)
{
	Prompt *p = promptOf(path);

	if (p == NULL || p->finished) {
		fail(m, ERR_NO_OBJECT, "no such prompt");
		return;
	}
	if (strcmp(member, "Prompt") == 0) {
		reply(m, "", NULL);
		p->shown = True;
		showNext();
	} else if (strcmp(member, "Dismiss") == 0) {
		reply(m, "", NULL);
		complete(p, True);
	} else {
		fail(m, ERR_UNKNOWN, member);
	}
}

static Prompt *addPrompt(int kind, const char *owner, WMPropList *objects)
{
	Prompt *p = wmalloc(sizeof(Prompt));

	p->id = ++sv.nextPrompt;
	p->kind = kind;
	p->owner = wstrdup(owner ? owner : "");
	p->objects = objects ? WMRetainPropList(objects) : WMCreatePLArray(NULL);
	WMAddToArray(sv.prompts, p);
	return p;
}

/* a prompt made for Unlock or ChangePassword: its path (new) */
static char *newPrompt(int kind, const char *owner, WMPropList *objects)
{
	Prompt *p = addPrompt(kind, owner, objects);

	return wstrprintf(PROMPTS "%d", p->id);
}

/* the keyring unlocked for the helper: the person asked at once when it is locked */
void service_unlock(void (*done)(Bool unlocked, void *data), void *data)
{
	Prompt *p;

	if (sv.store->unlocked) {
		done(True, data);
		return;
	}
	p = addPrompt(PROMPT_UNLOCK, "", NULL);
	p->finished = done;
	p->finishedData = data;
	p->shown = True;
	showNext();
}

/* --- the service ------------------------------------------------------------------- */

static void serviceCall(WMDBusMessage *m, const char *member, WMPropList *args)
{
	const char *sender = WMDBusMessageSender(m);

	if (strcmp(member, "OpenSession") == 0) {
		const char *algorithm = argString(args, 0);
		WMPropList *input = arg(args, 1), *output;
		Session *s;
		char path[64];

		if (algorithm && strcmp(algorithm, DH_ALGORITHM) == 0) {
			/* the program's public key in, ours out: the key of the session agreed */
			unsigned char priv[DH_BYTES], pub[DH_BYTES], shared[DH_BYTES];
			Bool ok = False;

			if (input && WMIsPLData(input)) {
				dh_keypair(priv, pub);
				ok = dh_shared(priv, WMGetPLDataBytes(input), (size_t)WMGetPLDataLength(input), shared);
			}
			if (!ok) {
				sodium_memzero(priv, sizeof(priv));
				fail(m, ERR_ARGS, "the public key of the program is not acceptable");
				return;
			}
			s = wmalloc(sizeof(Session));
			s->encrypted = True;
			dh_session_key(shared, s->key);
			sodium_memzero(priv, sizeof(priv));
			sodium_memzero(shared, sizeof(shared));
			output = variant("ay", WMCreatePLDataWithBytes(pub, DH_BYTES));
		} else if (algorithm && strcmp(algorithm, "plain") == 0) {
			s = wmalloc(sizeof(Session));
			output = variant("s", str(""));
		} else {
			fail(m, ERR_NOT_SUPPORTED, "the sessions offered: plain, " DH_ALGORITHM);
			return;
		}
		s->id = ++sv.nextSession;
		s->owner = wstrdup(sender ? sender : "");
		WMAddToArray(sv.sessions, s);
		snprintf(path, sizeof(path), SESSIONS "%d", s->id);
		if (getenv("WMSECRETS_DEBUG"))
			fprintf(stderr, "wmsecrets: %s session %s for %s\n", s->encrypted ? "encrypted" : "plain", path, s->owner);
		reply(m, "vo", list(output, str(path), NULL));
	} else if (strcmp(member, "CreateCollection") == 0) {
		reply(m, "oo", list(str(COLLECTION), str("/"), NULL));
	} else if (strcmp(member, "SearchItems") == 0) {
		WMPropList *found = itemPaths(matches, arg(args, 0));

		if (sv.store->unlocked)
			reply(m, "aoao", list(found, WMCreatePLArray(NULL), NULL));
		else
			reply(m, "aoao", list(WMCreatePLArray(NULL), found, NULL));
	} else if (strcmp(member, "Unlock") == 0) {
		WMPropList *objects = arg(args, 0);

		if (sv.store->unlocked) {
			reply(m, "aoo", list(objects ? WMRetainPropList(objects) : WMCreatePLArray(NULL), str("/"), NULL));
		} else {
			char *path = newPrompt(PROMPT_UNLOCK, sender, objects);

			reply(m, "aoo", list(WMCreatePLArray(NULL), str(path), NULL));
			wfree(path);
		}
	} else if (strcmp(member, "Lock") == 0) {
		WMPropList *objects = arg(args, 0);

		Bool was = sv.store->unlocked;

		store_lock(sv.store);
		if (was)
			collectionChanged();
		reply(m, "aoo", list(objects ? WMRetainPropList(objects) : WMCreatePLArray(NULL), str("/"), NULL));
	} else if (strcmp(member, "GetSecrets") == 0) {
		WMPropList *items = arg(args, 0), *all;
		const char *session = argString(args, 1);
		int i;

		if (sessionOf(session) == NULL) {
			fail(m, ERR_NO_SESSION, "no such session");
			return;
		}
		if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
			return;
		}
		all = WMCreatePLDictionary(NULL, NULL);
		for (i = 0; items && WMIsPLArray(items) && i < WMGetPropListItemCount(items); i++) {
			WMPropList *p = WMGetFromPLArray(items, i), *s;
			Item *it = WMIsPLString(p) ? itemOf(WMGetFromPLString(p)) : NULL;

			if (it == NULL || service_sealed(it))
				continue;	/* a sealed one is the helper's alone */
			s = secretOf(it, session);
			WMPutInPLDictionary(all, p, s);
			WMReleasePropList(s);
		}
		reply(m, "a{o(oayays)}", list(all, NULL));
	} else if (strcmp(member, "ReadAlias") == 0) {
		const char *name = argString(args, 0);

		reply(m, "o", list(str(name && (strcmp(name, "default") == 0 || strcmp(name, "login") == 0) ? COLLECTION : "/"), NULL));
	} else if (strcmp(member, "SetAlias") == 0) {
		reply(m, "", NULL);
	} else if (strcmp(member, "ChangePassword") == 0) {
		const char *path = argString(args, 0);
		char *prompt;

		if (path == NULL || !isCollection(path)) {
			fail(m, ERR_NO_OBJECT, "no such collection");
			return;
		}
		prompt = newPrompt(PROMPT_CHANGE, sender, NULL);
		reply(m, "o", list(str(prompt), NULL));
		wfree(prompt);
	} else {
		fail(m, ERR_UNKNOWN, member);
	}
}

/* --- the collection ------------------------------------------------------------------ */

/* the item whose attributes are exactly these, NULL when none */
static Item *sameAttributes(WMPropList *attrs)
{
	int i, n = attrs && WMIsPLDictionary(attrs) ? WMGetPropListItemCount(attrs) : 0;

	for (i = 0; i < (int)WMGetArrayItemCount(sv.store->items); i++) {
		Item *it = WMGetFromArray(sv.store->items, i);

		if ((int)it->nhashes == n && store_matches(sv.store, it, attrs))
			return it;
	}
	return NULL;
}

static WMPropList *dictGet(WMPropList *d, const char *key)
{
	WMPropList *k = str(key), *v = d && WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v;
}

static void collectionCall(WMDBusMessage *m, const char *member, WMPropList *args)
{
	if (strcmp(member, "SearchItems") == 0) {
		reply(m, "ao", list(itemPaths(matches, arg(args, 0)), NULL));
	} else if (strcmp(member, "CreateItem") == 0) {
		WMPropList *props = arg(args, 0), *secret = arg(args, 1), *label = dictGet(props, LABEL_KEY);
		WMPropList *attrs = dictGet(props, ATTRIBUTES_KEY);
		const char *replace = argString(args, 2), *error = NULL;
		unsigned char *value;
		size_t len = 0;
		Item *it = NULL;
		char *path;
		Bool made = False;

		if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
			return;
		}
		if ((value = openSecret(secret, &len, &error)) == NULL) {
			fail(m, error, "the secret can not be read");
			return;
		}
		if (attrs && !WMIsPLDictionary(attrs))
			attrs = NULL;
		if (sealing(attrs)) {
			store_wipe(value, len);
			wfree(value);
			fail(m, ERR_SEALED, "sealed items are made by the keyring's helper only");
			return;
		}
		if (replace && strcasecmp(replace, "YES") == 0 && attrs)
			it = sameAttributes(attrs);
		if (it == NULL) {
			it = store_add(sv.store, label && WMIsPLString(label) ? WMGetFromPLString(label) : "", attrs, value, len,
				       argString(secret, 3));
			made = True;
		} else {
			store_set_secret(sv.store, it, value, len, argString(secret, 3));
			if (label && WMIsPLString(label)) {
				wfree(it->label);
				it->label = wstrdup(WMGetFromPLString(label));
			}
		}
		store_wipe(value, len);
		wfree(value);
		if (!saved(m))
			return;
		path = itemPath(it);
		reply(m, "oo", list(str(path), str("/"), NULL));
		wfree(path);
		signalItem(made ? "ItemCreated" : "ItemChanged", it);
	} else if (strcmp(member, "Delete") == 0) {
		fail(m, ERR_NOT_SUPPORTED, "the login keyring is not deleted");
	} else {
		fail(m, ERR_UNKNOWN, member);
	}
}

/* --- an item ------------------------------------------------------------------------- */

static void itemCall(WMDBusMessage *m, const char *member, WMPropList *args, Item *it)
{
	if (service_sealed(it) && (strcmp(member, "GetSecret") == 0 || strcmp(member, "SetSecret") == 0)) {
		fail(m, ERR_SEALED, "the secret of a sealed item is the keyring's helper's alone");
		return;
	}
	if (strcmp(member, "GetSecret") == 0) {
		const char *session = argString(args, 0);

		if (sessionOf(session) == NULL) {
			fail(m, ERR_NO_SESSION, "no such session");
		} else if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
		} else {
			reply(m, "(oayays)", list(secretOf(it, session), NULL));
		}
	} else if (strcmp(member, "SetSecret") == 0) {
		WMPropList *secret = arg(args, 0);
		const char *error = NULL;
		unsigned char *value;
		size_t len = 0;

		if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
			return;
		}
		if ((value = openSecret(secret, &len, &error)) == NULL) {
			fail(m, error, "the secret can not be read");
			return;
		}
		store_set_secret(sv.store, it, value, len, argString(secret, 3));
		store_wipe(value, len);
		wfree(value);
		if (saved(m)) {
			reply(m, "", NULL);
			signalItem("ItemChanged", it);
		}
	} else if (strcmp(member, "Delete") == 0) {
		if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
			return;
		}
		signalItem("ItemDeleted", it);
		store_remove(sv.store, it);
		if (saved(m))
			reply(m, "o", list(str("/"), NULL));
	} else {
		fail(m, ERR_UNKNOWN, member);
	}
}

/* --- properties ---------------------------------------------------------------------- */

static WMPropList *boolean(Bool b)
{
	return str(b ? "YES" : "NO");
}

/* the properties of an object as a{sv} (new), NULL when it has none of that interface */
static WMPropList *propertiesOf(const char *path, const char *iface)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);
	Item *it;

#define PUT(name, sig, value) do { WMPropList *k_ = str(name), *v_ = variant(sig, value); \
	WMPutInPLDictionary(d, k_, v_); WMReleasePropList(k_); WMReleasePropList(v_); } while (0)
	if (strcmp(path, BASE) == 0 && (iface == NULL || strcmp(iface, IF_SERVICE) == 0)) {
		PUT("Collections", "ao", list(str(COLLECTION), NULL));
	} else if (isCollection(path) && (iface == NULL || strcmp(iface, IF_COLLECTION) == 0)) {
		PUT("Items", "ao", itemPaths(NULL, NULL));
		PUT("Label", "s", str(sv.store->label ? sv.store->label : "Login"));
		PUT("Locked", "b", boolean(!sv.store->unlocked));
		PUT("Created", "t", number(sv.store->created));
		PUT("Modified", "t", number(sv.store->modified));
	} else if ((it = itemOf(path)) != NULL && (iface == NULL || strcmp(iface, IF_ITEM) == 0)) {
		PUT("Locked", "b", boolean(!sv.store->unlocked));
		PUT("Attributes", "a{ss}", it->attributes ? WMRetainPropList(it->attributes) : WMCreatePLDictionary(NULL, NULL));
		PUT("Label", "s", str(it->label ? it->label : ""));
		PUT("Created", "t", number(it->created));
		PUT("Modified", "t", number(it->modified));
	} else {
		WMReleasePropList(d);
		return NULL;
	}
#undef PUT
	return d;
}

static void propertiesCall(WMDBusMessage *m, const char *member, WMPropList *args, const char *path)
{
	const char *iface = argString(args, 0), *name = argString(args, 1);
	WMPropList *all = propertiesOf(path, iface && *iface ? iface : NULL);

	if (all == NULL) {
		fail(m, ERR_NO_OBJECT, "no such object");
		return;
	}
	if (strcmp(member, "GetAll") == 0) {
		reply(m, "a{sv}", list(all, NULL));
		return;
	}
	if (strcmp(member, "Get") == 0) {
		WMPropList *k = str(name), *v = WMGetFromPLDictionary(all, k);

		WMReleasePropList(k);
		if (v == NULL)
			fail(m, ERR_ARGS, "no such property");
		else
			reply(m, "v", list(WMRetainPropList(v), NULL));
		WMReleasePropList(all);
		return;
	}
	WMReleasePropList(all);
	if (strcmp(member, "Set") == 0) {
		WMPropList *value = arg(args, 2);
		Item *it = itemOf(path);

		if (!sv.store->unlocked) {
			fail(m, ERR_LOCKED, "the keyring is locked");
		} else if (it && (service_sealed(it) || sealing(value))) {
			fail(m, ERR_SEALED, "a sealed item is changed by the keyring's helper only");
		} else if (it && name && strcmp(name, "Label") == 0 && value && WMIsPLString(value)) {
			wfree(it->label);
			it->label = wstrdup(WMGetFromPLString(value));
			if (saved(m)) {
				reply(m, "", NULL);
				signalItem("ItemChanged", it);
			}
		} else if (it && name && strcmp(name, "Attributes") == 0 && value && WMIsPLDictionary(value)) {
			store_set_attributes(sv.store, it, value);
			if (saved(m)) {
				reply(m, "", NULL);
				signalItem("ItemChanged", it);
			}
		} else if (isCollection(path) && name && strcmp(name, "Label") == 0 && value && WMIsPLString(value)) {
			wfree(sv.store->label);
			sv.store->label = wstrdup(WMGetFromPLString(value));
			if (saved(m))
				reply(m, "", NULL);
		} else {
			fail(m, ERR_ARGS, "the property can not be set");
		}
		return;
	}
	fail(m, ERR_UNKNOWN, member);
}

/* --- the bus ------------------------------------------------------------------------- */

static void dispatch(WMDBusMessage *m)
{
	const char *member = WMDBusMessageMember(m), *path = WMDBusMessagePath(m), *iface = WMDBusMessageInterface(m);
	WMPropList *args;
	Item *it;

	if (member == NULL || path == NULL) {
		fail(m, ERR_UNKNOWN, "?");
		return;
	}
	args = WMDBusMessageArguments(m);
	if (iface && strcmp(iface, IF_PROPS) == 0)
		propertiesCall(m, member, args, path);
	else if (strcmp(path, BASE) == 0)
		serviceCall(m, member, args);
	else if (isCollection(path))
		collectionCall(m, member, args);
	else if ((it = itemOf(path)) != NULL)
		itemCall(m, member, args, it);
	else if (strncmp(path, SESSIONS, sizeof(SESSIONS) - 1) == 0 && sessionOf(path) && strcmp(member, "Close") == 0) {
		WMRemoveFromArray(sv.sessions, sessionOf(path));
		reply(m, "", NULL);
	} else if (strncmp(path, PROMPTS, sizeof(PROMPTS) - 1) == 0)
		promptCall(m, member, path);
	else
		fail(m, ERR_NO_OBJECT, "no such object");
	if (args)
		WMReleasePropList(args);
}

/* a program left the bus: its sessions and prompts forgotten */
static void gone(const char *name)
{
	int i;

	for (i = (int)WMGetArrayItemCount(sv.sessions) - 1; i >= 0; i--)
		if (strcmp(((Session *)WMGetFromArray(sv.sessions, i))->owner, name) == 0)
			WMDeleteFromArray(sv.sessions, i);
	for (i = (int)WMGetArrayItemCount(sv.prompts) - 1; i >= 0; i--) {
		Prompt *p = WMGetFromArray(sv.prompts, i);

		if (strcmp(p->owner, name) == 0) {
			if (sv.showing == p) {
				sv.showing = NULL;
				prompt_close();
			}
			WMDeleteFromArray(sv.prompts, i);
		}
	}
	showNext();
}

static void readable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(sv.bus);

		if (m == NULL) {
			/* the session is over */
			fprintf(stderr, "wmsecrets: the session bus is gone\n");
			service_stop();
			exit(0);
		}
		if (WMDBusMessageIsCall(m)) {
			dispatch(m);
		} else if (WMDBusMessageIsSignal(m) && WMDBusMessageMember(m) &&
			   strcmp(WMDBusMessageMember(m), "NameOwnerChanged") == 0) {
			WMPropList *args = WMDBusMessageArguments(m);
			const char *name = argString(args, 0), *now = argString(args, 2);

			if (name && now && *now == 0)
				gone(name);
			if (args)
				WMReleasePropList(args);
		}
		WMDBusFreeMessage(m);
	} while (sv.bus && WMDBusQueued(sv.bus));
}

int service_start(Store *store, const char *loginPassword)
{
	WMPropList *args;

	sv.bus = WMDBusOpenSession();
	if (sv.bus == NULL) {
		fprintf(stderr, "wmsecrets: no session bus\n");
		return 0;
	}
	if (!WMDBusRequestName(sv.bus, NAME)) {
		fprintf(stderr, "wmsecrets: another keyring serves this session (" NAME " is taken); leaving it alone\n");
		WMDBusClose(sv.bus);
		sv.bus = NULL;
		return -1;
	}
	sv.store = store;
	sv.sessions = WMCreateArrayWithDestructor(8, freeSession);
	sv.prompts = WMCreateArrayWithDestructor(4, freePrompt);
	if (loginPassword && *loginPassword && (sv.login = sodium_malloc(strlen(loginPassword) + 1)) != NULL)
		memcpy(sv.login, loginPassword, strlen(loginPassword) + 1);
	args = list(str("type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged'"), NULL);
	WMDBusCall(sv.bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", args);
	WMReleasePropList(args);
	sv.input = WMAddInputHandler(WMDBusFD(sv.bus), WIReadMask, readable, NULL);
	return 1;
}

void service_stop(void)
{
	helper_stop();
	if (sv.input)
		WMDeleteInputHandler(sv.input);
	sv.input = NULL;
	if (sv.bus)
		WMDBusClose(sv.bus);
	sv.bus = NULL;
	forgetLogin();
	if (sv.store)
		store_lock(sv.store);
}
