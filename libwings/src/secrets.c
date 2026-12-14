/*
 * secrets.c -- the keyrings of the session (WSecrets.h)
 *
 * The freedesktop.org Secret Service (org.freedesktop.secrets on the
 * session bus), spoken with libwings' own D-Bus (dbus.c), nothing linked:
 * whichever program of the session serves it keeps the secrets:
 * Waymaker's wmsecrets, or another keyring of the standard.
 *
 * A request is a chain of calls, each step the one that reads the
 * answer to the call before: the session opened first when a secret
 * goes either way (a plain session: the secret goes on the user's own
 * bus as it is, as the service allows), what is locked unlocked first
 * (Unlock, its prompt shown and its Completed awaited: the person typing
 * the keyring's password, however long it takes), then what was asked.
 * Every request answers once (finish), whatever happens on the way.
 *
 * The session is the service's: when it leaves the bus or another takes
 * its place (NameOwnerChanged), or it no longer knows it, the session is
 * forgotten and the requests under way begin again, once, from their
 * first step; one whose prompt was shown is told (the person would be
 * asked again).
 *
 * The passwords of the servers of the file panel (W_SecretLookup, Store,
 * Forget) are items of the default collection with the attributes
 * xdg:schema (org.waymaker.Server) and uri (the server's address).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WSecrets.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define SECRETS "org.freedesktop.secrets"
#define BASE "/org/freedesktop/secrets"
#define COLLECTIONS BASE "/collection/"
#define ALIASES BASE "/aliases/"
#define IFACE_SERVICE "org.freedesktop.Secret.Service"
#define IFACE_COLLECTION "org.freedesktop.Secret.Collection"
#define IFACE_ITEM "org.freedesktop.Secret.Item"
#define IFACE_PROMPT "org.freedesktop.Secret.Prompt"
#define IFACE_WAYMAKER "org.waymaker.Secrets"
#define IFACE_PROPS "org.freedesktop.DBus.Properties"
#define DBUS "org.freedesktop.DBus"
#define SCHEMA "org.waymaker.Server"
#define CALL_TIMEOUT 120000	/* ms an answer is awaited (not while the person is asked) */

/* what a request answers with */
enum { R_DONE, R_COLLECTIONS, R_ITEMS, R_VALUE, R_PATH, R_PATHS };

typedef struct Request Request;
typedef void Step(Request *r, WMPropList *args);
typedef void PathsDone(WMPropList *paths, const char *why, void *data);

struct Request {
	int type;
	union {
		WMSecretsDone *done;
		WMSecretsCollectionsDone *collections;
		WMSecretsItemsDone *items;
		WMSecretsValueDone *value;
		WMSecretsPathDone *path;
		PathsDone *paths;
	} cb;
	void *data;
	Bool live;	/* not cancelled: told when it ends */
	Step *start;	/* its first step: begun again from it */
	Step *next;	/* the step that reads the answer awaited */
	Step *afterSession, *afterUnlock, *afterPrompt;
	unsigned serial;
	Bool tolerant;	/* an error answered goes to next (errorName set), not to the person */
	const char *errorName;
	char *prompt;	/* the prompt whose Completed is awaited */
	Bool again;	/* begun again already: not a second time */
	WMHandlerID timer;
	const char *noService;	/* what to say when nobody serves the session */
	/* what it is about */
	char *path, *label, *alias, *contentType;
	WMPropList *attributes;
	unsigned char *secret;
	size_t len;
	Bool replace, wantProperties;
	/* what it gathers */
	WMPropList *todo;	/* paths still to ask about */
	WMArray *found;
	WMPropList *paths;
	char *made, *defaultPath;
	unsigned char *value;
	size_t valueLen;
	char *valueType;
};

typedef struct {
	WMSecretsChanged *changed;
	void *data;
} Watcher;

static WMDBus *bus;
static WMHandlerID input;
static char *session;	/* the session opened, NULL: not yet */
static WMArray *requests;	/* Request* */
static WMArray *watchers;	/* Watcher* */

/* --- values ---------------------------------------------------------------------------- */

static void wipe(void *p, size_t n)
{
	volatile unsigned char *b = p;

	while (b && n--)
		*b++ = 0;
}

static void forgetBytes(unsigned char *s, size_t n)
{
	if (s) {
		wipe(s, n);
		wfree(s);
	}
}

static WMPropList *str(const char *s)
{
	return WMCreatePLString(s ? s : "");
}

/* a variant of the type said, the value taken */
static WMPropList *variant(const char *sig, WMPropList *value)
{
	WMPropList *v = WMDBusVariant(sig, value);

	WMReleasePropList(value);
	return v;
}

/* an array of the values given, NULL ended, each taken (released once in it) */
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

static WMPropList *arg(WMPropList *args, int i)
{
	return args && WMIsPLArray(args) && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;
}

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = arg(args, i);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *dictGet(WMPropList *d, const char *key)
{
	WMPropList *k, *v;

	if (d == NULL || !WMIsPLDictionary(d))
		return NULL;
	k = str(key);
	v = WMGetFromPLDictionary(d, k);
	WMReleasePropList(k);
	return v;
}

static const char *dictString(WMPropList *d, const char *key)
{
	WMPropList *v = dictGet(d, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static Bool dictBool(WMPropList *d, const char *key)
{
	const char *s = dictString(d, key);

	return s && strcasecmp(s, "YES") == 0;
}

static long dictNumber(WMPropList *d, const char *key)
{
	const char *s = dictString(d, key);

	return s ? strtol(s, NULL, 10) : 0;
}

/* the attributes as a dictionary of strings (new), whatever came */
static WMPropList *stringsOf(WMPropList *d)
{
	WMPropList *out = WMCreatePLDictionary(NULL, NULL), *keys;
	int i;

	if (d == NULL || !WMIsPLDictionary(d))
		return out;
	keys = WMGetPLDictionaryKeys(d);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i), *v = WMGetFromPLDictionary(d, k);

		if (WMIsPLString(k) && v && WMIsPLString(v))
			WMPutInPLDictionary(out, k, v);
	}
	WMReleasePropList(keys);
	return out;
}

/* --- paths ----------------------------------------------------------------------------- */

/* where the name of the collection ends in a path, NULL when it names none */
static const char *collectionEnd(const char *path)
{
	const char *name;

	if (path == NULL)
		return NULL;
	if (strncmp(path, COLLECTIONS, sizeof(COLLECTIONS) - 1) == 0)
		name = path + sizeof(COLLECTIONS) - 1;
	else if (strncmp(path, ALIASES, sizeof(ALIASES) - 1) == 0)
		name = path + sizeof(ALIASES) - 1;
	else
		return NULL;
	if (*name == 0 || *name == '/')
		return NULL;
	while (*name && *name != '/')
		name++;
	return name;
}

char *WMSecretsCollectionOf(const char *path)
{
	const char *end = collectionEnd(path);
	char *c;

	if (end == NULL)
		return NULL;
	c = wmalloc((size_t)(end - path) + 1);
	memcpy(c, path, (size_t)(end - path));
	c[end - path] = 0;
	return c;
}

Bool WMSecretsIsItem(const char *path)
{
	const char *end = collectionEnd(path);

	return end && end[0] == '/' && end[1] != 0;
}

void WMFreeSecretCollection(WMSecretCollection *c)
{
	if (c == NULL)
		return;
	wfree(c->path);
	wfree(c->label);
	wfree(c);
}

void WMFreeSecretItem(WMSecretItem *it)
{
	if (it == NULL)
		return;
	wfree(it->path);
	wfree(it->collection);
	wfree(it->label);
	if (it->attributes)
		WMReleasePropList(it->attributes);
	wfree(it);
}

static void freeCollection(void *c)
{
	WMFreeSecretCollection(c);
}

static void freeItem(void *it)
{
	WMFreeSecretItem(it);
}

/* --- the requests ---------------------------------------------------------------------- */

static void freeRequest(Request *r)
{
	if (r->timer)
		WMDeleteTimerHandler(r->timer);
	wfree(r->prompt);
	wfree(r->path);
	wfree(r->label);
	wfree(r->alias);
	wfree(r->contentType);
	if (r->attributes)
		WMReleasePropList(r->attributes);
	forgetBytes(r->secret, r->len);
	if (r->todo)
		WMReleasePropList(r->todo);
	if (r->found)
		WMFreeArray(r->found);
	if (r->paths)
		WMReleasePropList(r->paths);
	wfree(r->made);
	wfree(r->defaultPath);
	forgetBytes(r->value, r->valueLen);
	wfree(r->valueType);
	wfree(r);
}

/* the request answered (why: what went wrong, NULL: done, with what it gathered), then forgotten */
static void finish(Request *r, const char *why)
{
	WMArray *found = NULL;
	WMPropList *paths = NULL;

	WMRemoveFromArray(requests, r);
	if (r->live) {
		switch (r->type) {
		case R_DONE:
			r->cb.done(why, r->data);
			break;
		case R_COLLECTIONS:
		case R_ITEMS:
			found = why ? NULL : r->found;
			if (found)
				r->found = NULL;	/* the program's now */
			if (r->type == R_COLLECTIONS)
				r->cb.collections(found, why, r->data);
			else
				r->cb.items(found, why, r->data);
			break;
		case R_VALUE:
			if (why || r->value == NULL)
				r->cb.value(NULL, 0, NULL, why ? why : _("The keyring gave nothing"), r->data);
			else
				r->cb.value(r->value, r->valueLen, r->valueType ? r->valueType : "text/plain", NULL, r->data);
			break;
		case R_PATH:
			r->cb.path(why ? NULL : (r->made ? r->made : "/"), why, r->data);
			break;
		case R_PATHS:
			paths = why ? NULL : (r->paths ? r->paths : WMCreatePLArray(NULL));
			if (paths == r->paths)
				r->paths = NULL;
			r->cb.paths(paths, why, r->data);
			if (paths)
				WMReleasePropList(paths);
			break;
		}
	}
	freeRequest(r);
}

static void finishOk(Request *r, WMPropList *args)
{
	(void)args;
	finish(r, NULL);
}

static void timedOut(void *data)
{
	Request *r = data;

	r->timer = NULL;
	finish(r, _("The keyring does not answer"));
}

static void awaitAnswer(Request *r)
{
	if (r->timer == NULL)
		r->timer = WMAddTimerHandler(CALL_TIMEOUT, timedOut, r);
}

/* a call of the request (its arguments taken), its answer read by next */
static void call(Request *r, const char *path, const char *iface, const char *member, const char *sig,
		 WMPropList *args, Step *next)
{
	r->next = next;
	r->tolerant = False;
	r->errorName = NULL;
	r->serial = WMDBusCall(bus, SECRETS, path, iface, member, sig, args);
	if (args)
		WMReleasePropList(args);
	if (r->serial == 0)
		finish(r, _("The keyring could not be asked"));
}

/* the same, an error answered given to next too */
static void callTolerant(Request *r, const char *path, const char *iface, const char *member, const char *sig,
			 WMPropList *args, Step *next)
{
	call(r, path, iface, member, sig, args, next);
	r->tolerant = True;
}

static void forgetSession(void)
{
	wfree(session);
	session = NULL;
}

/* from the first step, with a new session: the one it had is gone. Once, and not when nobody waits for it */
static void beginAgain(Request *r)
{
	if (r->again || !r->live) {
		finish(r, _("The keyring does not answer"));
		return;
	}
	r->again = True;
	wfree(r->prompt);
	r->prompt = NULL;
	awaitAnswer(r);
	r->start(r, NULL);
}

/* --- the session, unlocking, prompts --------------------------------------------------- */

static void sessionOpened(Request *r, WMPropList *args)
{
	const char *path = argString(args, 1);

	if (path == NULL) {
		finish(r, _("The keyring could not be asked"));
		return;
	}
	wfree(session);
	session = wstrdup(path);
	r->afterSession(r, NULL);
}

/* then, the session open */
static void withSession(Request *r, Step *then)
{
	if (session) {
		then(r, NULL);
		return;
	}
	r->afterSession = then;
	call(r, BASE, IFACE_SERVICE, "OpenSession", "sv", list(str("plain"), variant("s", str("")), NULL), sessionOpened);
}

static void promptShown(Request *r, WMPropList *args)
{
	(void)args;
	/* the person is asked: however long it takes, the Completed signal awaited */
	if (r->timer)
		WMDeleteTimerHandler(r->timer);
	r->timer = NULL;
}

/* a prompt to be shown (a path other than "/"): shown, its Completed awaited, then after */
static Bool prompted(Request *r, const char *prompt, Step *after)
{
	if (prompt == NULL || *prompt == 0 || strcmp(prompt, "/") == 0)
		return False;
	wfree(r->prompt);
	r->prompt = wstrdup(prompt);
	r->afterPrompt = after;
	call(r, prompt, IFACE_PROMPT, "Prompt", "s", list(str(""), NULL), promptShown);
	return True;
}

/* a prompt done: dismissed by the person, or the step after it (given the Completed's arguments) */
static void promptCompleted(Request *r, WMPropList *args)
{
	const char *dismissed = argString(args, 0);

	wfree(r->prompt);
	r->prompt = NULL;
	if (dismissed && strcasecmp(dismissed, "YES") == 0) {
		finish(r, _("Cancelled"));
		return;
	}
	awaitAnswer(r);
	r->afterPrompt(r, args);
}

static void unlocked(Request *r, WMPropList *args)
{
	if (!prompted(r, argString(args, 1), r->afterUnlock))
		r->afterUnlock(r, NULL);
}

/* then, the object at path unlocked */
static void unlockThen(Request *r, const char *path, Step *then)
{
	r->afterUnlock = then;
	call(r, BASE, IFACE_SERVICE, "Unlock", "ao", list(list(str(path), NULL), NULL), unlocked);
}

/* the default collection's path read into r->path (made "/" when there is none), then */
static void aliasRead(Request *r, WMPropList *args)
{
	const char *path = argString(args, 0);

	if (path == NULL || strcmp(path, "/") == 0) {
		finish(r, _("The keyring has no default collection"));
		return;
	}
	wfree(r->path);
	r->path = wstrdup(path);
	r->afterSession(r, NULL);
}

/* then, r->path the collection asked, or the default one when none was */
static void withCollection(Request *r, Step *then)
{
	if (r->path) {
		then(r, NULL);
		return;
	}
	r->afterSession = then;
	call(r, BASE, IFACE_SERVICE, "ReadAlias", "s", list(str("default"), NULL), aliasRead);
}

/* --- collections ----------------------------------------------------------------------- */

static void nextCollection(Request *r);

static void collectionGot(Request *r, WMPropList *args)
{
	WMPropList *props = arg(args, 0);

	if (r->errorName == NULL && props && WMIsPLDictionary(props)) {
		WMSecretCollection *c = wmalloc(sizeof(WMSecretCollection));
		const char *label = dictString(props, "Label");

		c->path = wstrdup(r->path);
		c->label = wstrdup(label ? label : "");
		c->locked = dictBool(props, "Locked");
		c->created = dictNumber(props, "Created");
		c->modified = dictNumber(props, "Modified");
		c->isDefault = r->defaultPath && strcmp(r->defaultPath, r->path) == 0;
		WMAddToArray(r->found, c);
	}
	nextCollection(r);
}

/* the next collection's properties asked (one gone meanwhile: left out) */
static void nextCollection(Request *r)
{
	WMPropList *p;

	if (r->todo == NULL || WMGetPropListItemCount(r->todo) == 0) {
		finish(r, NULL);
		return;
	}
	p = WMGetFromPLArray(r->todo, 0);
	wfree(r->path);
	r->path = wstrdup(WMIsPLString(p) ? WMGetFromPLString(p) : "/");
	WMDeleteFromPLArray(r->todo, 0);
	callTolerant(r, r->path, IFACE_PROPS, "GetAll", "s", list(str(IFACE_COLLECTION), NULL), collectionGot);
}

static void defaultRead(Request *r, WMPropList *args)
{
	const char *path = r->errorName ? NULL : argString(args, 0);

	wfree(r->defaultPath);
	r->defaultPath = path ? wstrdup(path) : NULL;
	nextCollection(r);
}

static void collectionsListed(Request *r, WMPropList *args)
{
	WMPropList *paths = arg(args, 0);

	if (r->todo)
		WMReleasePropList(r->todo);
	r->todo = paths && WMIsPLArray(paths) ? WMDeepCopyPropList(paths) : WMCreatePLArray(NULL);
	callTolerant(r, BASE, IFACE_SERVICE, "ReadAlias", "s", list(str("default"), NULL), defaultRead);
}

static void collectionsStart(Request *r, WMPropList *args)
{
	(void)args;
	if (r->found)
		WMFreeArray(r->found);
	r->found = WMCreateArrayWithDestructor(4, freeCollection);
	call(r, BASE, IFACE_PROPS, "Get", "ss", list(str(IFACE_SERVICE), str("Collections"), NULL), collectionsListed);
}

/* --- items ----------------------------------------------------------------------------- */

static void nextItem(Request *r);

static void itemGot(Request *r, WMPropList *args)
{
	WMPropList *props = arg(args, 0);

	if (r->errorName == NULL && props && WMIsPLDictionary(props)) {
		WMSecretItem *it = wmalloc(sizeof(WMSecretItem));
		const char *label = dictString(props, "Label");

		it->path = wstrdup(r->path);
		it->collection = WMSecretsCollectionOf(r->path);
		if (it->collection == NULL)
			it->collection = wstrdup("/");
		it->label = wstrdup(label ? label : "");
		it->attributes = stringsOf(dictGet(props, "Attributes"));
		it->locked = dictBool(props, "Locked");
		it->created = dictNumber(props, "Created");
		it->modified = dictNumber(props, "Modified");
		WMAddToArray(r->found, it);
	}
	nextItem(r);
}

static void nextItem(Request *r)
{
	WMPropList *p;

	if (r->todo == NULL || WMGetPropListItemCount(r->todo) == 0) {
		finish(r, NULL);
		return;
	}
	p = WMGetFromPLArray(r->todo, 0);
	wfree(r->path);
	r->path = wstrdup(WMIsPLString(p) ? WMGetFromPLString(p) : "/");
	WMDeleteFromPLArray(r->todo, 0);
	callTolerant(r, r->path, IFACE_PROPS, "GetAll", "s", list(str(IFACE_ITEM), NULL), itemGot);
}

/* the paths found, those unlocked then those locked */
static void searched(Request *r, WMPropList *args)
{
	WMPropList *all = WMCreatePLArray(NULL);
	int i, k;

	for (k = 0; k < 2; k++) {
		WMPropList *some = arg(args, k);

		for (i = 0; some && WMIsPLArray(some) && i < WMGetPropListItemCount(some); i++)
			WMAddToPLArray(all, WMGetFromPLArray(some, i));
	}
	if (!r->wantProperties) {
		if (r->paths)
			WMReleasePropList(r->paths);
		r->paths = all;
		finish(r, NULL);
		return;
	}
	if (r->todo)
		WMReleasePropList(r->todo);
	r->todo = all;
	nextItem(r);
}

static void searchStart(Request *r, WMPropList *args)
{
	(void)args;
	if (r->found)
		WMFreeArray(r->found);
	r->found = WMCreateArrayWithDestructor(8, freeItem);
	call(r, BASE, IFACE_SERVICE, "SearchItems", "a{ss}",
	     list(r->attributes ? WMRetainPropList(r->attributes) : WMCreatePLDictionary(NULL, NULL), NULL), searched);
}

/* --- secrets --------------------------------------------------------------------------- */

/* the secret given as (oayays) for the session: plain, no parameters */
static WMPropList *secretStruct(Request *r)
{
	return list(str(session), WMCreatePLDataWithBytes((const unsigned char *)"", 0),
		    WMCreatePLDataWithBytes(r->secret ? r->secret : (const unsigned char *)"", (unsigned)r->len),
		    str(r->contentType ? r->contentType : "text/plain"), NULL);
}

static void secretGot(Request *r, WMPropList *args)
{
	/* a{o(oayays)}: the secret of the one item asked */
	WMPropList *all = arg(args, 0), *keys, *s, *value;

	keys = all && WMIsPLDictionary(all) ? WMGetPLDictionaryKeys(all) : NULL;
	s = keys && WMGetPropListItemCount(keys) > 0 ? WMGetFromPLDictionary(all, WMGetFromPLArray(keys, 0)) : NULL;
	value = s && WMIsPLArray(s) && WMGetPropListItemCount(s) >= 3 ? WMGetFromPLArray(s, 2) : NULL;
	if (value && WMIsPLData(value)) {
		const char *type = argString(s, 3);

		r->valueLen = (size_t)WMGetPLDataLength(value);
		r->value = wmalloc(r->valueLen + 1);
		memcpy(r->value, WMGetPLDataBytes(value), r->valueLen);
		r->value[r->valueLen] = 0;
		wipe((void *)WMGetPLDataBytes(value), r->valueLen);
		r->valueType = type && *type ? wstrdup(type) : NULL;
	}
	if (keys)
		WMReleasePropList(keys);
	finish(r, NULL);
}

static void secretAsk(Request *r, WMPropList *args)
{
	(void)args;
	if (session == NULL) {	/* forgotten since, by another request */
		beginAgain(r);
		return;
	}
	call(r, BASE, IFACE_SERVICE, "GetSecrets", "aoo", list(list(str(r->path), NULL), str(session), NULL), secretGot);
}

static void secretUnlock(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, secretAsk);
}

static void secretStart(Request *r, WMPropList *args)
{
	(void)args;
	forgetBytes(r->value, r->valueLen);
	r->value = NULL;
	r->valueLen = 0;
	withSession(r, secretUnlock);
}

/* the path of what a prompt made: its Completed's result (an object, or a list of them) */
static void madeByPrompt(Request *r, WMPropList *args)
{
	WMPropList *v = arg(args, 1);
	const char *path = NULL;

	if (v && WMIsPLString(v))
		path = WMGetFromPLString(v);
	else if (v && WMIsPLArray(v) && WMGetPropListItemCount(v) > 0 && WMIsPLString(WMGetFromPLArray(v, 0)))
		path = WMGetFromPLString(WMGetFromPLArray(v, 0));
	wfree(r->made);
	r->made = path ? wstrdup(path) : NULL;
	finish(r, NULL);
}

static void itemCreated(Request *r, WMPropList *args)
{
	const char *path = argString(args, 0);

	if (prompted(r, argString(args, 1), madeByPrompt))
		return;
	wfree(r->made);
	r->made = path ? wstrdup(path) : NULL;
	finish(r, NULL);
}

static void createAsk(Request *r, WMPropList *args)
{
	WMPropList *props, *k, *v;

	(void)args;
	if (session == NULL) {
		beginAgain(r);
		return;
	}
	props = WMCreatePLDictionary(NULL, NULL);
	k = str("org.freedesktop.Secret.Item.Label");
	v = variant("s", str(r->label));
	WMPutInPLDictionary(props, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	k = str("org.freedesktop.Secret.Item.Attributes");
	v = variant("a{ss}", r->attributes ? WMRetainPropList(r->attributes) : WMCreatePLDictionary(NULL, NULL));
	WMPutInPLDictionary(props, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	call(r, r->path, IFACE_COLLECTION, "CreateItem", "a{sv}(oayays)b",
	     list(props, secretStruct(r), str(r->replace ? "YES" : "NO"), NULL), itemCreated);
}

static void createUnlock(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, createAsk);
}

static void createSession(Request *r, WMPropList *args)
{
	(void)args;
	withSession(r, createUnlock);
}

static void createStart(Request *r, WMPropList *args)
{
	(void)args;
	withCollection(r, createSession);
}

static void setSecretAsk(Request *r, WMPropList *args)
{
	(void)args;
	if (session == NULL) {
		beginAgain(r);
		return;
	}
	call(r, r->path, IFACE_ITEM, "SetSecret", "(oayays)", list(secretStruct(r), NULL), finishOk);
}

static void setSecretUnlock(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, setSecretAsk);
}

static void setSecretStart(Request *r, WMPropList *args)
{
	(void)args;
	withSession(r, setSecretUnlock);
}

/* --- properties, deleting, locking ----------------------------------------------------- */

static void setPropertyAsk(Request *r, WMPropList *args)
{
	const char *iface = WMSecretsIsItem(r->path) ? IFACE_ITEM : IFACE_COLLECTION;

	(void)args;
	if (r->label)
		call(r, r->path, IFACE_PROPS, "Set", "ssv", list(str(iface), str("Label"), variant("s", str(r->label)), NULL),
		     finishOk);
	else
		call(r, r->path, IFACE_PROPS, "Set", "ssv",
		     list(str(iface), str("Attributes"), variant("a{ss}", WMRetainPropList(r->attributes)), NULL), finishOk);
}

static void setPropertyStart(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, setPropertyAsk);
}

static void deleted(Request *r, WMPropList *args)
{
	if (!prompted(r, argString(args, 0), finishOk))
		finish(r, NULL);
}

static void deleteAsk(Request *r, WMPropList *args)
{
	(void)args;
	call(r, r->path, WMSecretsIsItem(r->path) ? IFACE_ITEM : IFACE_COLLECTION, "Delete", "", NULL, deleted);
}

static void deleteStart(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, deleteAsk);
}

static void unlockStart(Request *r, WMPropList *args)
{
	(void)args;
	unlockThen(r, r->path, finishOk);
}

static void lockedNow(Request *r, WMPropList *args)
{
	if (!prompted(r, argString(args, 1), finishOk))
		finish(r, NULL);
}

static void lockStart(Request *r, WMPropList *args)
{
	(void)args;
	call(r, BASE, IFACE_SERVICE, "Lock", "ao", list(list(str(r->path), NULL), NULL), lockedNow);
}

static void collectionCreated(Request *r, WMPropList *args)
{
	const char *path = argString(args, 0);

	if (prompted(r, argString(args, 1), madeByPrompt))
		return;
	wfree(r->made);
	r->made = path && strcmp(path, "/") != 0 ? wstrdup(path) : NULL;
	finish(r, NULL);
}

static void createCollectionStart(Request *r, WMPropList *args)
{
	WMPropList *props = WMCreatePLDictionary(NULL, NULL), *k = str("org.freedesktop.Secret.Collection.Label");
	WMPropList *v = variant("s", str(r->label));

	(void)args;
	WMPutInPLDictionary(props, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	call(r, BASE, IFACE_SERVICE, "CreateCollection", "a{sv}s", list(props, str(r->alias), NULL), collectionCreated);
}

static void passwordChanged(Request *r, WMPropList *args)
{
	if (r->errorName) {
		finish(r, strstr(r->errorName, "UnknownMethod") || strstr(r->errorName, "UnknownInterface") ||
			  strstr(r->errorName, "NotSupported") ?
			  _("This keyring does not change its password from here") : _("The keyring refused it"));
		return;
	}
	if (!prompted(r, argString(args, 0), finishOk))
		finish(r, NULL);
}

static void defaultSet(Request *r, WMPropList *args)
{
	(void)args;
	finish(r, NULL);
}

static void setDefaultStart(Request *r, WMPropList *args)
{
	(void)args;
	call(r, BASE, IFACE_SERVICE, "SetAlias", "so", list(str("default"), str(r->path), NULL), defaultSet);
}

static void changePasswordAsk(Request *r, WMPropList *args)
{
	(void)args;
	callTolerant(r, BASE, IFACE_WAYMAKER, "ChangePassword", "o", list(str(r->path), NULL), passwordChanged);
}

static void changePasswordStart(Request *r, WMPropList *args)
{
	(void)args;
	withCollection(r, changePasswordAsk);
}

/* --- the bus --------------------------------------------------------------------------- */

static void tellWatchers(const char *path)
{
	int i;

	for (i = 0; watchers && i < (int)WMGetArrayItemCount(watchers); i++) {
		Watcher *w = WMGetFromArray(watchers, i);

		w->changed(path, w->data);
	}
}

/* the answer to a request's last call */
static void answered(Request *r, WMDBusMessage *m)
{
	WMPropList *args = WMDBusMessageArguments(m);

	if (WMDBusMessageIsError(m)) {
		const char *why = argString(args, 0), *name = WMDBusMessageErrorName(m);

		if (name && strcmp(name, "org.freedesktop.Secret.Error.NoSession") == 0) {
			forgetSession();
			beginAgain(r);
		} else if (name && strcmp(name, DBUS ".Error.NoReply") == 0 && !r->again && r->live && r->prompt == NULL) {
			forgetSession();	/* it left the bus before it answered */
			beginAgain(r);
		} else if (r->tolerant) {
			r->errorName = name ? name : "?";
			r->next(r, args);
		} else if (name && (strcmp(name, DBUS ".Error.ServiceUnknown") == 0 ||
				    strcmp(name, DBUS ".Error.NameHasNoOwner") == 0)) {
			finish(r, r->noService);
		} else if (r->next == sessionOpened || r->start == searchStart) {
			finish(r, r->noService);
		} else {
			finish(r, why ? why : _("The keyring refused it"));
		}
	} else {
		r->next(r, args);
	}
	if (args)
		WMReleasePropList(args);
}

/* the service left the bus, or another took its place: its session and its prompts went with it */
static void ownerChanged(WMPropList *args)
{
	const char *name = argString(args, 0), *old = argString(args, 1);
	int i, n, k;

	if (name == NULL || strcmp(name, SECRETS) != 0)
		return;
	tellWatchers(NULL);
	if (old == NULL || *old == 0)
		return;
	forgetSession();
	/* each once: those told are taken out, those begun again stay (what done() asks meanwhile comes after) */
	n = requests ? WMGetArrayItemCount(requests) : 0;
	for (i = k = 0; k < n && requests && i < (int)WMGetArrayItemCount(requests); k++) {
		Request *r = WMGetFromArray(requests, i);

		if (r->prompt)
			finish(r, _("The keyring does not answer"));
		else if (r->next != sessionOpened)	/* one opening a session has nothing of the old one */
			beginAgain(r);
		if (requests && i < (int)WMGetArrayItemCount(requests) && WMGetFromArray(requests, i) == r)
			i++;
	}
}

/* a change the service signalled: the watchers told what it is about */
static void changeSignalled(WMDBusMessage *m)
{
	const char *iface = WMDBusMessageInterface(m), *member = WMDBusMessageMember(m);
	WMPropList *args;

	if (iface == NULL || member == NULL || watchers == NULL)
		return;
	if (strcmp(iface, IFACE_PROPS) == 0 && strcmp(member, "PropertiesChanged") == 0) {
		tellWatchers(WMDBusMessagePath(m));
		return;
	}
	if (strcmp(iface, IFACE_COLLECTION) != 0 && strcmp(iface, IFACE_SERVICE) != 0)
		return;
	args = WMDBusMessageArguments(m);
	tellWatchers(argString(args, 0) ? argString(args, 0) : WMDBusMessagePath(m));
	if (args)
		WMReleasePropList(args);
}

static void readable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(bus);
		const char *member;
		int i;

		if (m == NULL) {
			/* the bus is gone: every request told */
			WMDeleteInputHandler(input);
			input = NULL;
			WMDBusClose(bus);
			bus = NULL;
			forgetSession();
			while (requests && WMGetArrayItemCount(requests) > 0)
				finish(WMGetFromArray(requests, 0), _("The session bus is gone"));
			tellWatchers(NULL);
			return;
		}
		member = WMDBusMessageMember(m);
		if (WMDBusMessageIsSignal(m) && member && WMDBusMessageSender(m) &&
		    strcmp(member, "NameOwnerChanged") == 0 && strcmp(WMDBusMessageSender(m), DBUS) == 0) {
			WMPropList *args = WMDBusMessageArguments(m);

			ownerChanged(args);
			if (args)
				WMReleasePropList(args);
		} else if (WMDBusMessageIsSignal(m) && member && strcmp(member, "Completed") == 0 &&
			   WMDBusMessageInterface(m) && strcmp(WMDBusMessageInterface(m), IFACE_PROMPT) == 0) {
			for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
				Request *r = WMGetFromArray(requests, i);

				if (r->prompt && WMDBusMessagePath(m) && strcmp(r->prompt, WMDBusMessagePath(m)) == 0) {
					WMPropList *args = WMDBusMessageArguments(m);

					promptCompleted(r, args);
					if (args)
						WMReleasePropList(args);
					break;
				}
			}
		} else if (WMDBusMessageIsSignal(m)) {
			changeSignalled(m);
		} else if (WMDBusMessageReplySerial(m)) {
			for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
				Request *r = WMGetFromArray(requests, i);

				if (r->serial && r->serial == WMDBusMessageReplySerial(m)) {
					r->serial = 0;
					answered(r, m);
					break;
				}
			}
		}
		WMDBusFreeMessage(m);
	} while (bus && WMDBusQueued(bus));
}

static void addMatch(const char *rule)
{
	WMPropList *args = list(str(rule), NULL);

	WMDBusCall(bus, DBUS, "/org/freedesktop/DBus", DBUS, "AddMatch", "s", args);
	WMReleasePropList(args);
}

/* the session bus, its signals asked for: False without one */
static Bool openBus(void)
{
	if (bus)
		return True;
	if ((bus = WMDBusOpenSession()) == NULL)
		return False;
	addMatch("type='signal',interface='" IFACE_PROMPT "',member='Completed'");
	addMatch("type='signal',sender='" DBUS "',interface='" DBUS "',member='NameOwnerChanged',arg0='" SECRETS "'");
	if (watchers && WMGetArrayItemCount(watchers) > 0)
		addMatch("type='signal',sender='" SECRETS "'");
	input = WMAddInputHandler(WMDBusFD(bus), WIReadMask, readable, NULL);
	return True;
}

/* a request made, not yet begun: NULL (done told at once) without a bus */
static Request *newRequest(int type, void (*cb)(void), void *data, Step *start)
{
	Request *r;

	if (!openBus()) {
		switch (type) {
		case R_DONE:
			((WMSecretsDone *)cb)(_("There is no session bus"), data);
			break;
		case R_COLLECTIONS:
			((WMSecretsCollectionsDone *)cb)(NULL, _("There is no session bus"), data);
			break;
		case R_ITEMS:
			((WMSecretsItemsDone *)cb)(NULL, _("There is no session bus"), data);
			break;
		case R_VALUE:
			((WMSecretsValueDone *)cb)(NULL, 0, NULL, _("There is no session bus"), data);
			break;
		case R_PATH:
			((WMSecretsPathDone *)cb)(NULL, _("There is no session bus"), data);
			break;
		case R_PATHS:
			((PathsDone *)cb)(NULL, _("There is no session bus"), data);
			break;
		}
		return NULL;
	}
	if (requests == NULL)
		requests = WMCreateArray(4);
	r = wmalloc(sizeof(Request));
	r->type = type;
	switch (type) {
	case R_DONE:
		r->cb.done = (WMSecretsDone *)cb;
		break;
	case R_COLLECTIONS:
		r->cb.collections = (WMSecretsCollectionsDone *)cb;
		break;
	case R_ITEMS:
		r->cb.items = (WMSecretsItemsDone *)cb;
		break;
	case R_VALUE:
		r->cb.value = (WMSecretsValueDone *)cb;
		break;
	case R_PATH:
		r->cb.path = (WMSecretsPathDone *)cb;
		break;
	case R_PATHS:
		r->cb.paths = (PathsDone *)cb;
		break;
	}
	r->data = data;
	r->live = True;
	r->start = start;
	r->noService = _("No keyring serves the session (wmsecrets)");
	return r;
}

static void begin(Request *r)
{
	if (r == NULL)
		return;
	WMAddToArray(requests, r);
	awaitAnswer(r);
	r->start(r, NULL);
}

static unsigned char *copyBytes(const unsigned char *b, size_t len)
{
	unsigned char *c = wmalloc(len + 1);

	if (len)
		memcpy(c, b, len);
	c[len] = 0;
	return c;
}

/* --- what the programs ask ------------------------------------------------------------- */

void WMSecretsGetCollections(WMSecretsCollectionsDone *done, void *data)
{
	begin(newRequest(R_COLLECTIONS, (void (*)(void))done, data, collectionsStart));
}

void WMSecretsSearch(WMPropList *attributes, WMSecretsItemsDone *done, void *data)
{
	Request *r = newRequest(R_ITEMS, (void (*)(void))done, data, searchStart);

	if (r) {
		r->attributes = attributes ? stringsOf(attributes) : NULL;
		r->wantProperties = True;
	}
	begin(r);
}

/* the paths of the items of these attributes, unlocked or not */
static void searchPaths(WMPropList *attributes, PathsDone *done, void *data)
{
	Request *r = newRequest(R_PATHS, (void (*)(void))done, data, searchStart);

	if (r)
		r->attributes = stringsOf(attributes);
	begin(r);
}

void WMSecretsGetSecret(const char *item, WMSecretsValueDone *done, void *data)
{
	Request *r = newRequest(R_VALUE, (void (*)(void))done, data, secretStart);

	if (r)
		r->path = wstrdup(item);
	begin(r);
}

void WMSecretsCreateItem(const char *collection, const char *label, WMPropList *attributes,
			 const unsigned char *secret, size_t len, const char *contentType, Bool replace,
			 WMSecretsPathDone *done, void *data)
{
	Request *r = newRequest(R_PATH, (void (*)(void))done, data, createStart);

	if (r) {
		r->path = collection ? wstrdup(collection) : NULL;
		r->label = wstrdup(label ? label : "");
		r->attributes = stringsOf(attributes);
		r->secret = copyBytes(secret, len);
		r->len = len;
		r->contentType = contentType ? wstrdup(contentType) : NULL;
		r->replace = replace;
	}
	begin(r);
}

void WMSecretsSetSecret(const char *item, const unsigned char *secret, size_t len, const char *contentType,
			WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, setSecretStart);

	if (r) {
		r->path = wstrdup(item);
		r->secret = copyBytes(secret, len);
		r->len = len;
		r->contentType = contentType ? wstrdup(contentType) : NULL;
	}
	begin(r);
}

void WMSecretsSetLabel(const char *path, const char *label, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, setPropertyStart);

	if (r) {
		r->path = wstrdup(path);
		r->label = wstrdup(label ? label : "");
	}
	begin(r);
}

void WMSecretsSetAttributes(const char *item, WMPropList *attributes, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, setPropertyStart);

	if (r) {
		r->path = wstrdup(item);
		r->attributes = stringsOf(attributes);
	}
	begin(r);
}

void WMSecretsDelete(const char *path, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, deleteStart);

	if (r)
		r->path = wstrdup(path);
	begin(r);
}

void WMSecretsUnlock(const char *path, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, unlockStart);

	if (r)
		r->path = wstrdup(path);
	begin(r);
}

void WMSecretsLock(const char *path, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, lockStart);

	if (r)
		r->path = wstrdup(path);
	begin(r);
}

void WMSecretsCreateCollection(const char *label, const char *alias, WMSecretsPathDone *done, void *data)
{
	Request *r = newRequest(R_PATH, (void (*)(void))done, data, createCollectionStart);

	if (r) {
		r->label = wstrdup(label ? label : "");
		r->alias = wstrdup(alias ? alias : "");
	}
	begin(r);
}

void WMSecretsSetDefault(const char *collection, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, setDefaultStart);

	if (r)
		r->path = wstrdup(collection);
	begin(r);
}

void WMSecretsChangePassword(const char *collection, WMSecretsDone *done, void *data)
{
	Request *r = newRequest(R_DONE, (void (*)(void))done, data, changePasswordStart);

	if (r)
		r->path = collection ? wstrdup(collection) : NULL;
	begin(r);
}

void WMSecretsCancel(void *data)
{
	int i;

	for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
		Request *r = WMGetFromArray(requests, i);

		if (r->data == data)
			r->live = False;
	}
}

void WMSecretsWatch(WMSecretsChanged *changed, void *data)
{
	Watcher *w;
	Bool first = watchers == NULL || WMGetArrayItemCount(watchers) == 0;

	if (watchers == NULL)
		watchers = WMCreateArrayWithDestructor(2, wfree);
	w = wmalloc(sizeof(Watcher));
	w->changed = changed;
	w->data = data;
	WMAddToArray(watchers, w);
	if (bus && first)
		addMatch("type='signal',sender='" SECRETS "'");
	else
		openBus();
}

void WMSecretsUnwatch(void *data)
{
	int i;

	for (i = watchers ? (int)WMGetArrayItemCount(watchers) - 1 : -1; i >= 0; i--)
		if (((Watcher *)WMGetFromArray(watchers, i))->data == data)
			WMDeleteFromArray(watchers, i);
}

/* --- the passwords of the servers (the file panel) ------------------------------------- */

enum { LOOKUP, STORE, FORGET };

typedef struct {
	int kind;
	char *uri;
	W_SecretDone *done;
	void *data;
	WMPropList *paths;	/* FORGET: those still to delete */
} Server;

static WMArray *servers;	/* Server* under way */

static void freeServer(Server *s)
{
	WMRemoveFromArray(servers, s);
	wfree(s->uri);
	if (s->paths)
		WMReleasePropList(s->paths);
	wfree(s);
}

static void serverDone(Server *s, const char *secret, const char *why)
{
	W_SecretDone *done = s->done;
	void *data = s->data;

	freeServer(s);
	if (done)
		done(secret, why, data);
}

/* the attributes that name the password of a server (new) */
static WMPropList *serverAttributes(const char *uri)
{
	WMPropList *k1 = str("xdg:schema"), *v1 = str(SCHEMA), *k2 = str("uri"), *v2 = str(uri);
	WMPropList *d = WMCreatePLDictionary(k1, v1, k2, v2, NULL);

	WMReleasePropList(k1);
	WMReleasePropList(v1);
	WMReleasePropList(k2);
	WMReleasePropList(v2);
	return d;
}

static void serverValue(const unsigned char *secret, size_t len, const char *contentType, const char *why, void *data)
{
	(void)len;
	(void)contentType;
	serverDone(data, (const char *)secret, why);
}

static void serverStored(const char *path, const char *why, void *data)
{
	(void)path;
	serverDone(data, NULL, why);
}

static void forgetNext(Server *s);

static void serverDeleted(const char *why, void *data)
{
	if (why)
		serverDone(data, NULL, why);
	else
		forgetNext(data);
}

static void forgetNext(Server *s)
{
	WMPropList *p;
	char *path;

	if (s->paths == NULL || WMGetPropListItemCount(s->paths) == 0) {
		serverDone(s, NULL, NULL);
		return;
	}
	p = WMGetFromPLArray(s->paths, WMGetPropListItemCount(s->paths) - 1);
	path = wstrdup(WMIsPLString(p) ? WMGetFromPLString(p) : "/");
	WMDeleteFromPLArray(s->paths, WMGetPropListItemCount(s->paths) - 1);
	WMSecretsDelete(path, serverDeleted, s);
	wfree(path);
}

static void serverFound(WMPropList *paths, const char *why, void *data)
{
	Server *s = data;

	if (why) {
		serverDone(s, NULL, why);
		return;
	}
	if (WMGetPropListItemCount(paths) == 0) {
		serverDone(s, NULL, NULL);	/* none kept */
		return;
	}
	if (s->kind == LOOKUP) {
		WMPropList *first = WMGetFromPLArray(paths, 0);

		WMSecretsGetSecret(WMIsPLString(first) ? WMGetFromPLString(first) : "/", serverValue, s);
	} else {
		s->paths = WMRetainPropList(paths);
		forgetNext(s);
	}
}

static Server *newServer(int kind, const char *uri, W_SecretDone *done, void *data)
{
	Server *s = wmalloc(sizeof(Server));

	s->kind = kind;
	s->uri = wstrdup(uri);
	s->done = done;
	s->data = data;
	if (servers == NULL)
		servers = WMCreateArray(4);
	WMAddToArray(servers, s);
	return s;
}

/* the password kept for the server at uri: done(secret) when there is one, done(NULL, NULL) when none */
void W_SecretLookup(const char *uri, W_SecretDone *done, void *data)
{
	Server *s = newServer(LOOKUP, uri, done, data);
	WMPropList *attrs = serverAttributes(uri);

	searchPaths(attrs, serverFound, s);
	WMReleasePropList(attrs);
}

/* the password of the server at uri kept (the one before replaced), named label in the keyring */
void W_SecretStore(const char *uri, const char *label, const char *secret, W_SecretDone *done, void *data)
{
	Server *s = newServer(STORE, uri, done, data);
	WMPropList *attrs = serverAttributes(uri);

	WMSecretsCreateItem(NULL, label ? label : uri, attrs, (const unsigned char *)secret, strlen(secret), "text/plain",
			    True, serverStored, s);
	WMReleasePropList(attrs);
}

/* the password of the server at uri no longer kept */
void W_SecretForget(const char *uri, W_SecretDone *done, void *data)
{
	Server *s = newServer(FORGET, uri, done, data);
	WMPropList *attrs = serverAttributes(uri);

	searchPaths(attrs, serverFound, s);
	WMReleasePropList(attrs);
}

/* the requests of data never answered (what they were for is gone) */
void W_SecretsCancel(void *data)
{
	int i;

	for (i = servers ? (int)WMGetArrayItemCount(servers) - 1 : -1; i >= 0; i--) {
		Server *s = WMGetFromArray(servers, i);

		if (s->data == data) {
			WMSecretsCancel(s);
			freeServer(s);
		}
	}
}
