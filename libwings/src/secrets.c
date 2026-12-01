/*
 * secrets.c -- passwords kept by the Secret Service of the session
 *
 * The freedesktop.org Secret Service (org.freedesktop.secrets on the
 * session bus), spoken with libwings' own D-Bus (dbus.c), nothing linked:
 * whichever program of the session serves it keeps the passwords:
 * Waymaker's wmsecrets, or another keyring of the standard. A password is an item
 * of the default collection with the attributes xdg:schema
 * (org.waymaker.Server) and uri (the server's address); found again by
 * them. What is locked is unlocked first, the service asking the person
 * (a prompt: its master password) when it must. A plain session: the
 * secret goes on the user's own bus as it is, as the service allows.
 *
 * The session is the service's: when it leaves the bus or another takes its
 * place (NameOwnerChanged), or it no longer knows it, the session is
 * forgotten and the requests under way begin again, once, with a new one;
 * one whose prompt was shown is told (the person would be asked again).
 *
 * Every request answers once, later (done: the secret, or why not);
 * without a bus or a service, at once with why. W_SecretsCancel forgets
 * the requests of one data (a window closed) before they answer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define SECRETS "org.freedesktop.secrets"
#define SECRETS_PATH "/org/freedesktop/secrets"
#define IFACE_SERVICE "org.freedesktop.Secret.Service"
#define IFACE_COLLECTION "org.freedesktop.Secret.Collection"
#define IFACE_ITEM "org.freedesktop.Secret.Item"
#define IFACE_PROMPT "org.freedesktop.Secret.Prompt"
#define DBUS "org.freedesktop.DBus"
#define SCHEMA "org.waymaker.Server"
#define CALL_TIMEOUT 120000	/* ms: the person may be typing a master password meanwhile */

enum { LOOKUP, STORE, FORGET };

/* the steps of a request, each the answer awaited */
enum {
	S_SESSION,	/* OpenSession */
	S_SEARCH,	/* SearchItems */
	S_UNLOCK,	/* Unlock (the items, or the collection) */
	S_PROMPT,	/* Prompt, then its Completed signal */
	S_SECRETS,	/* GetSecrets */
	S_ALIAS,	/* ReadAlias("default") */
	S_CREATE,	/* CreateItem */
	S_DELETE	/* Item.Delete */
};

typedef struct {
	int kind, step;
	unsigned serial;
	char *uri, *label, *secret;
	char *collection;	/* STORE: where */
	char *prompt;	/* the prompt whose Completed is awaited */
	int after;	/* the step once the prompt is done */
	Bool again;	/* begun again already: not a second time */
	WMPropList *items;	/* LOOKUP, FORGET: those found */
	W_SecretDone *done;
	void *data;
	WMHandlerID timer;
} Request;

static WMDBus *bus;
static WMHandlerID input;
static char *session;	/* the session opened, NULL: not yet */
static WMArray *requests;	/* Request* */

static void forgetSecret(char *s)
{
	if (s) {
		memset(s, 0, strlen(s));
		wfree(s);
	}
}

static void freeRequest(Request *r)
{
	if (r->timer)
		WMDeleteTimerHandler(r->timer);
	wfree(r->uri);
	wfree(r->label);
	forgetSecret(r->secret);
	wfree(r->collection);
	wfree(r->prompt);
	if (r->items)
		WMReleasePropList(r->items);
	wfree(r);
}

/* the request answered (secret: what was found; why: what went wrong), then forgotten */
static void finish(Request *r, const char *secret, const char *why)
{
	W_SecretDone *done = r->done;
	void *data = r->data;

	WMRemoveFromArray(requests, r);
	freeRequest(r);
	if (done)
		done(secret, why, data);
}

static void timedOut(void *data)
{
	Request *r = data;

	r->timer = NULL;
	finish(r, NULL, _("The keyring does not answer"));
}

static WMPropList *str(const char *s)
{
	return WMCreatePLString(s);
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

/* the attributes that name the password of a server */
static WMPropList *attributes(const char *uri)
{
	WMPropList *k1 = str("xdg:schema"), *v1 = str(SCHEMA), *k2 = str("uri"), *v2 = str(uri);
	WMPropList *d = WMCreatePLDictionary(k1, v1, k2, v2, NULL);

	WMReleasePropList(k1);
	WMReleasePropList(v1);
	WMReleasePropList(k2);
	WMReleasePropList(v2);
	return d;
}

/* a call of the request (its arguments taken), its answer awaited at the step */
static void ask(Request *r, int step, const char *path, const char *iface, const char *member, const char *sig,
		WMPropList *args)
{
	r->step = step;
	r->serial = WMDBusCall(bus, SECRETS, path, iface, member, sig, args);
	if (args)
		WMReleasePropList(args);
	if (r->serial == 0)
		finish(r, NULL, _("The keyring could not be asked"));
}

static void search(Request *r)
{
	ask(r, S_SEARCH, SECRETS_PATH, IFACE_SERVICE, "SearchItems", "a{ss}", list(attributes(r->uri), NULL));
}

/* the paths of an array (ao) as a new array of strings */
static WMPropList *paths(WMPropList *list)
{
	return list && WMIsPLArray(list) ? WMRetainPropList(list) : WMCreatePLArray(NULL);
}

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/* a prompt to be shown (a path other than "/"): shown, its Completed awaited, then the step after */
static Bool prompted(Request *r, const char *prompt, int after)
{
	if (prompt == NULL || strcmp(prompt, "/") == 0)
		return False;
	wfree(r->prompt);
	r->prompt = wstrdup(prompt);
	r->after = after;
	ask(r, S_PROMPT, prompt, IFACE_PROMPT, "Prompt", "s", list(str(""), NULL));
	return True;
}

/* what to do once the session is open */
static void begin(Request *r)
{
	if (r->kind == STORE)
		ask(r, S_ALIAS, SECRETS_PATH, IFACE_SERVICE, "ReadAlias", "s", list(str("default"), NULL));
	else
		search(r);
}

static void openSession(Request *r)
{
	ask(r, S_SESSION, SECRETS_PATH, IFACE_SERVICE, "OpenSession", "sv",
	    list(str("plain"), variant("s", str("")), NULL));
}

/* from the first step, with a new session: the one it had is gone. Once, and not when nobody waits for it */
static void beginAgain(Request *r)
{
	if (r->again || r->done == NULL) {
		finish(r, NULL, _("The keyring does not answer"));
		return;
	}
	r->again = True;
	if (r->items)
		WMReleasePropList(r->items);
	r->items = NULL;
	wfree(r->collection);
	wfree(r->prompt);
	r->collection = r->prompt = NULL;
	openSession(r);
}

static void forgetSession(void)
{
	wfree(session);
	session = NULL;
}

/* the items found, unlocked: their secret (LOOKUP), or deleted one at a time (FORGET) */
static void useItems(Request *r)
{
	int n = WMGetPropListItemCount(r->items);

	if (n == 0) {
		finish(r, NULL, NULL);	/* none kept */
		return;
	}
	if (r->kind == LOOKUP) {
		WMPropList *one;

		if (session == NULL) {	/* forgotten since, by another request */
			beginAgain(r);
			return;
		}
		one = list(WMRetainPropList(WMGetFromPLArray(r->items, 0)), NULL);

		ask(r, S_SECRETS, SECRETS_PATH, IFACE_SERVICE, "GetSecrets", "aoo", list(one, str(session), NULL));
	} else {
		WMPropList *last = WMGetFromPLArray(r->items, n - 1);
		char *path = wstrdup(WMIsPLString(last) ? WMGetFromPLString(last) : "/");

		WMDeleteFromPLArray(r->items, n - 1);
		ask(r, S_DELETE, path, IFACE_ITEM, "Delete", "", NULL);
		wfree(path);
	}
}

/* CreateItem in the collection: the label, the attributes, the secret, replacing the one before */
static void createItem(Request *r)
{
	WMPropList *kl = str("org.freedesktop.Secret.Item.Label"), *ka = str("org.freedesktop.Secret.Item.Attributes");
	WMPropList *props = WMCreatePLDictionary(NULL, NULL), *secret, *args;
	WMPropList *label = variant("s", str(r->label ? r->label : r->uri)), *attrs = variant("a{ss}", attributes(r->uri));
	WMPropList *params = WMCreatePLDataWithBytes((const unsigned char *)"", 0), *value = WMCreatePLDataWithBytes((const unsigned char *)r->secret, (unsigned)strlen(r->secret));

	WMPutInPLDictionary(props, kl, label);
	WMPutInPLDictionary(props, ka, attrs);
	secret = list(str(session), params, value, str("text/plain"), NULL);
	args = list(props, secret, str("YES"), NULL);
	WMReleasePropList(kl);
	WMReleasePropList(ka);
	WMReleasePropList(label);
	WMReleasePropList(attrs);
	ask(r, S_CREATE, r->collection, IFACE_COLLECTION, "CreateItem", "a{sv}(oayays)b", args);
}

static void create(Request *r)
{
	if (session == NULL) {	/* forgotten since, by another request */
		beginAgain(r);
		return;
	}
	createItem(r);
}

/* the answer to the request's last call */
static void answered(Request *r, WMDBusMessage *m)
{
	WMPropList *args = WMDBusMessageArguments(m);

	if (WMDBusMessageIsError(m)) {
		const char *why = argString(args, 0), *name = WMDBusMessageErrorName(m);

		if (name && strcmp(name, "org.freedesktop.Secret.Error.NoSession") == 0) {
			forgetSession();
			beginAgain(r);
		} else if (name && strcmp(name, DBUS ".Error.NoReply") == 0 && !r->again && r->done && r->step != S_PROMPT) {
			forgetSession();	/* it left the bus before it answered */
			beginAgain(r);
		} else if (r->step == S_SESSION || r->step == S_SEARCH)
			finish(r, NULL, _("No keyring serves the session (wmsecrets)"));
		else
			finish(r, NULL, why ? why : _("The keyring refused it"));
		if (args)
			WMReleasePropList(args);
		return;
	}
	switch (r->step) {
	case S_SESSION: {
		const char *path = argString(args, 1);

		if (path == NULL) {
			finish(r, NULL, _("The keyring could not be asked"));
			break;
		}
		wfree(session);
		session = wstrdup(path);
		begin(r);
		break;
	}
	case S_SEARCH: {
		WMPropList *unlocked = args ? WMGetFromPLArray(args, 0) : NULL, *locked = args ? WMGetFromPLArray(args, 1) : NULL;

		if (r->items)
			WMReleasePropList(r->items);
		r->items = paths(unlocked);
		if (WMGetPropListItemCount(r->items) == 0 && locked && WMIsPLArray(locked) && WMGetPropListItemCount(locked) > 0)
			ask(r, S_UNLOCK, SECRETS_PATH, IFACE_SERVICE, "Unlock", "ao", list(WMRetainPropList(locked), NULL));
		else
			useItems(r);
		break;
	}
	case S_UNLOCK: {
		WMPropList *unlocked = args ? WMGetFromPLArray(args, 0) : NULL;

		if (prompted(r, argString(args, 1), r->kind == STORE ? S_CREATE : S_SEARCH))
			break;
		if (r->kind == STORE) {
			create(r);
		} else {
			WMReleasePropList(r->items);
			r->items = paths(unlocked);
			useItems(r);
		}
		break;
	}
	case S_PROMPT:
		break;	/* shown: its Completed signal awaited */
	case S_SECRETS: {
		/* a{o(oayays)}: the secret of the one item asked */
		WMPropList *all = args ? WMGetFromPLArray(args, 0) : NULL, *keys, *s, *value;
		char *text = NULL;

		keys = all && WMIsPLDictionary(all) ? WMGetPLDictionaryKeys(all) : NULL;
		s = keys && WMGetPropListItemCount(keys) > 0 ? WMGetFromPLDictionary(all, WMGetFromPLArray(keys, 0)) : NULL;
		value = s && WMIsPLArray(s) && WMGetPropListItemCount(s) >= 3 ? WMGetFromPLArray(s, 2) : NULL;
		if (value && WMIsPLData(value)) {
			text = wmalloc((size_t)WMGetPLDataLength(value) + 1);
			memcpy(text, WMGetPLDataBytes(value), (size_t)WMGetPLDataLength(value));
			text[WMGetPLDataLength(value)] = 0;
		}
		if (keys)
			WMReleasePropList(keys);
		finish(r, text, text ? NULL : _("The keyring gave nothing"));
		forgetSecret(text);
		break;
	}
	case S_ALIAS: {
		const char *path = argString(args, 0);

		if (path == NULL || strcmp(path, "/") == 0) {
			finish(r, NULL, _("The keyring has no default collection to keep it in"));
			break;
		}
		r->collection = wstrdup(path);
		/* unlocked first (at once when it is): the person asked by the keyring when it must */
		ask(r, S_UNLOCK, SECRETS_PATH, IFACE_SERVICE, "Unlock", "ao", list(list(str(path), NULL), NULL));
		break;
	}
	case S_CREATE:
		if (!prompted(r, argString(args, 1), -1))
			finish(r, NULL, NULL);
		break;
	case S_DELETE:
		if (!prompted(r, argString(args, 0), S_DELETE))
			useItems(r);	/* the next one */
		break;
	default:
		break;
	}
	if (args)
		WMReleasePropList(args);
}

/* a prompt done: dismissed by the person, or the step after it */
static void promptCompleted(Request *r, WMPropList *args)
{
	WMPropList *dismissed = args ? WMGetFromPLArray(args, 0) : NULL;

	if (dismissed && WMIsPLString(dismissed) && strcasecmp(WMGetFromPLString(dismissed), "YES") == 0) {
		finish(r, NULL, _("Cancelled"));
		return;
	}
	switch (r->after) {
	case S_SEARCH:
		search(r);
		break;
	case S_CREATE:
		create(r);
		break;
	case S_DELETE:
		useItems(r);
		break;
	default:
		finish(r, NULL, NULL);
	}
}

/* the service left the bus, or another took its place: its session and its prompts went with it */
static void ownerChanged(WMPropList *args)
{
	const char *name = argString(args, 0), *old = argString(args, 1);
	int i, n, k;

	if (name == NULL || strcmp(name, SECRETS) != 0 || old == NULL || *old == 0)
		return;
	forgetSession();
	/* each once: those told are taken out, those begun again stay (what done() asks meanwhile comes after) */
	n = requests ? WMGetArrayItemCount(requests) : 0;
	for (i = k = 0; k < n && requests && i < WMGetArrayItemCount(requests); k++) {
		Request *r = WMGetFromArray(requests, i);

		if (r->step == S_PROMPT)
			finish(r, NULL, _("The keyring does not answer"));
		else if (r->step != S_SESSION)	/* one opening a session has nothing of the old one */
			beginAgain(r);
		if (requests && i < WMGetArrayItemCount(requests) && WMGetFromArray(requests, i) == r)
			i++;
	}
}

static void readable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(bus);
		int i;

		if (m == NULL) {
			/* the bus is gone: every request told */
			WMDeleteInputHandler(input);
			input = NULL;
			WMDBusClose(bus);
			bus = NULL;
			forgetSession();
			while (requests && WMGetArrayItemCount(requests) > 0)
				finish(WMGetFromArray(requests, 0), NULL, _("The session bus is gone"));
			return;
		}
		if (WMDBusMessageIsSignal(m) && WMDBusMessageMember(m) && WMDBusMessageSender(m) &&
		    strcmp(WMDBusMessageMember(m), "NameOwnerChanged") == 0 && strcmp(WMDBusMessageSender(m), DBUS) == 0) {
			WMPropList *args = WMDBusMessageArguments(m);

			ownerChanged(args);
			if (args)
				WMReleasePropList(args);
		} else if (WMDBusMessageIsSignal(m) && WMDBusMessageMember(m) && strcmp(WMDBusMessageMember(m), "Completed") == 0) {
			for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
				Request *r = WMGetFromArray(requests, i);

				if (r->step == S_PROMPT && r->prompt && WMDBusMessagePath(m) && strcmp(r->prompt, WMDBusMessagePath(m)) == 0) {
					WMPropList *args = WMDBusMessageArguments(m);

					promptCompleted(r, args);
					if (args)
						WMReleasePropList(args);
					break;
				}
			}
		} else if (WMDBusMessageReplySerial(m)) {
			for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
				Request *r = WMGetFromArray(requests, i);

				if (r->serial == WMDBusMessageReplySerial(m)) {
					answered(r, m);
					break;
				}
			}
		}
		WMDBusFreeMessage(m);
	} while (bus && WMDBusQueued(bus));
}

/* a request begun: the bus and the session opened first, when they are not */
static void start(int kind, const char *uri, const char *label, const char *secret, W_SecretDone *done, void *data)
{
	Request *r;

	if (bus == NULL) {
		WMPropList *rule, *args;

		if ((bus = WMDBusOpenSession()) == NULL) {
			if (done)
				done(NULL, _("There is no session bus"), data);
			return;
		}
		rule = str("type='signal',interface='" IFACE_PROMPT "',member='Completed'");
		args = list(rule, NULL);
		WMDBusCall(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", args);
		WMReleasePropList(args);
		rule = str("type='signal',sender='" DBUS "',interface='" DBUS "',member='NameOwnerChanged',arg0='" SECRETS "'");
		args = list(rule, NULL);
		WMDBusCall(bus, DBUS, "/org/freedesktop/DBus", DBUS, "AddMatch", "s", args);
		WMReleasePropList(args);
		input = WMAddInputHandler(WMDBusFD(bus), WIReadMask, readable, NULL);
	}
	if (requests == NULL)
		requests = WMCreateArray(4);
	r = wmalloc(sizeof(Request));
	r->kind = kind;
	r->uri = wstrdup(uri);
	r->label = label ? wstrdup(label) : NULL;
	r->secret = secret ? wstrdup(secret) : NULL;
	r->done = done;
	r->data = data;
	r->timer = WMAddTimerHandler(CALL_TIMEOUT, timedOut, r);
	WMAddToArray(requests, r);
	if (session == NULL)
		openSession(r);
	else
		begin(r);
}

/* the password kept for the server at uri: done(secret) when there is one, done(NULL, NULL) when none */
void W_SecretLookup(const char *uri, W_SecretDone *done, void *data)
{
	start(LOOKUP, uri, NULL, NULL, done, data);
}

/* the password of the server at uri kept (the one before replaced), named label in the keyring */
void W_SecretStore(const char *uri, const char *label, const char *secret, W_SecretDone *done, void *data)
{
	start(STORE, uri, label, secret, done, data);
}

/* the password of the server at uri no longer kept */
void W_SecretForget(const char *uri, W_SecretDone *done, void *data)
{
	start(FORGET, uri, NULL, NULL, done, data);
}

/* the requests of data never answered (what they were for is gone) */
void W_SecretsCancel(void *data)
{
	int i;

	for (i = 0; requests && i < (int)WMGetArrayItemCount(requests); i++) {
		Request *r = WMGetFromArray(requests, i);

		if (r->data == data)
			r->done = NULL;
	}
}
