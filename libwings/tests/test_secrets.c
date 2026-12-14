/*
 * test_secrets.c -- passwords kept by a Secret Service (secrets.c)
 *
 * A dbus-daemon of its own (skipped where the system has none) and, on
 * it, a Secret Service of the test: one collection, locked at first (its
 * Unlock a prompt, completed when shown), items kept in memory. The
 * password of a server stored, found again, replaced, forgotten.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"
#include "WINGsP.h"
#include <WINGs/WSecrets.h>

#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define COLLECTION "/org/freedesktop/secrets/collection/test"
#define PROMPT "/org/freedesktop/secrets/prompt/1"
#define MAX_ITEMS 8

static char work[256], address[512];
static pid_t busPid = -1;
static WMDBus *service;
static WMHandlerID serviceInput;

static struct {
	char uri[256], label[256], secret[256], path[64];
	Bool used;
} items[MAX_ITEMS];
static Bool locked = True;
static int prompts, items_made;
static int sessions;	/* opened by the service of now: the last one's number, part of its path */
static int run;	/* how many times the service was started: the sessions of one are not the next's */
static const char *held;	/* the call the service never answers (it goes away meanwhile) */
static int heldCalls;
static Bool promptHeld;	/* the prompt shown, never completed */

/* the session is one this service opened */
static Bool knownSession(const char *path)
{
	int r, n;

	return path && sscanf(path, "/org/freedesktop/secrets/session/%d_%d", &r, &n) == 2 && r == run && n >= 1 &&
	       n <= sessions;
}

static Bool refuseSession(WMDBusMessage *call, const char *path)
{
	if (knownSession(path))
		return False;
	WMDBusReplyError(service, call, "org.freedesktop.Secret.Error.NoSession", "no such session");
	return True;
}

static Bool haveDbusDaemon(void)
{
	return system("command -v dbus-daemon >/dev/null 2>&1") == 0;
}

static Bool startBus(void)
{
	char socket[300], config[300], arg[sizeof(config) + 16];
	FILE *f;
	struct stat st;
	int i;

	snprintf(work, sizeof(work), "/tmp/wings-secrets-%ld", (long)getpid());
	mkdir(work, 0700);
	snprintf(socket, sizeof(socket), "%s/bus", work);
	snprintf(address, sizeof(address), "unix:path=%s", socket);
	/* a configuration of its own, without service folders: the keyring installed on the computer is never
	 * started by the bus, nor asked */
	snprintf(config, sizeof(config), "%s/bus.conf", work);
	if ((f = fopen(config, "w")) == NULL)
		return False;
	fprintf(f, "<busconfig><type>session</type><listen>%s</listen><policy context=\"default\">"
		   "<allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/>"
		   "</policy></busconfig>\n", address);
	fclose(f);
	snprintf(arg, sizeof(arg), "--config-file=%s", config);
	busPid = fork();
	if (busPid == 0) {
		execlp("dbus-daemon", "dbus-daemon", "--nofork", arg, (char *)NULL);
		_exit(127);
	}
	for (i = 0; i < 400 && stat(socket, &st) != 0; i++) {
		struct timespec step = { 0, 5000000 };

		nanosleep(&step, NULL);
	}
	return stat(socket, &st) == 0;
}

static WMPropList *str(const char *s)
{
	return WMCreatePLString(s);
}

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/* the uri attribute of a{ss} */
static const char *uriOf(WMPropList *attrs)
{
	WMPropList *k = str("uri"), *v = attrs && WMIsPLDictionary(attrs) ? WMGetFromPLDictionary(attrs, k) : NULL;

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void reply(WMDBusMessage *call, const char *sig, WMPropList *args)
{
	WMDBusReply(service, call, sig, args);
	if (args)
		WMReleasePropList(args);
}

/* an array of the values given, NULL ended, each taken (released once in it) */
static WMPropList *own(WMPropList *first, ...)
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

/* a variant of the type said, the value taken */
static WMPropList *variant(const char *sig, WMPropList *value)
{
	WMPropList *v = WMDBusVariant(sig, value);

	WMReleasePropList(value);
	return v;
}

/* the items whose uri is the one asked: those unlocked, those locked */
static void search(WMDBusMessage *call, WMPropList *args)
{
	const char *uri = uriOf(args ? WMGetFromPLArray(args, 0) : NULL);
	WMPropList *found = WMCreatePLArray(NULL), *none = WMCreatePLArray(NULL);
	int i;

	for (i = 0; i < MAX_ITEMS; i++)
		if (items[i].used && (uri == NULL || strcmp(items[i].uri, uri) == 0)) {
			WMPropList *p = str(items[i].path);

			WMAddToPLArray(found, p);
			WMReleasePropList(p);
		}
	if (locked)
		reply(call, "aoao", own(none, found, NULL));
	else
		reply(call, "aoao", own(found, none, NULL));
}

static void serviceCall(WMDBusMessage *call)
{
	const char *member = WMDBusMessageMember(call), *path = WMDBusMessagePath(call);
	WMPropList *args = WMDBusMessageArguments(call);
	int i;

	if (held && strcmp(member, held) == 0) {
		heldCalls++;
	} else if (strcmp(member, "OpenSession") == 0) {
		WMPropList *v = variant("s", str(""));
		char name[80];

		snprintf(name, sizeof(name), "/org/freedesktop/secrets/session/%d_%d", run, ++sessions);
		reply(call, "vo", own(v, str(name), NULL));
	} else if (strcmp(member, "ReadAlias") == 0) {
		reply(call, "o", own(str(COLLECTION), NULL));
	} else if (strcmp(member, "Unlock") == 0) {
		WMPropList *asked = args ? WMGetFromPLArray(args, 0) : NULL;

		if (locked)	/* the person asked first */
			reply(call, "aoo", own(WMCreatePLArray(NULL), str(PROMPT), NULL));
		else
			reply(call, "aoo", own(WMRetainPropList(asked), str("/"), NULL));
	} else if (strcmp(member, "Prompt") == 0 && strcmp(path, PROMPT) == 0) {
		WMPropList *v = variant("ao", own(str(COLLECTION), NULL)), *sig;

		prompts++;
		reply(call, "", NULL);
		if (promptHeld) {
			WMReleasePropList(v);
			WMReleasePropList(args);
			return;
		}
		locked = False;	/* the person typed the master password */
		sig = own(str("NO"), v, NULL);
		WMDBusSignal(service, PROMPT, "org.freedesktop.Secret.Prompt", "Completed", "bv", sig);
		WMReleasePropList(sig);
	} else if (strcmp(member, "SearchItems") == 0) {
		search(call, args);
	} else if (strcmp(member, "CreateItem") == 0 && strcmp(path, COLLECTION) == 0) {
		WMPropList *props = args ? WMGetFromPLArray(args, 0) : NULL, *secret = args ? WMGetFromPLArray(args, 1) : NULL;
		WMPropList *kl = str("org.freedesktop.Secret.Item.Label"), *ka = str("org.freedesktop.Secret.Item.Attributes");
		WMPropList *label = props ? WMGetFromPLDictionary(props, kl) : NULL, *attrs = props ? WMGetFromPLDictionary(props, ka) : NULL;
		WMPropList *value = secret && WMGetPropListItemCount(secret) >= 3 ? WMGetFromPLArray(secret, 2) : NULL;
		const char *uri = uriOf(attrs);
		int at = -1;

		if (refuseSession(call, argString(secret, 0))) {
			WMReleasePropList(kl);
			WMReleasePropList(ka);
			WMReleasePropList(args);
			return;
		}
		for (i = 0; uri && i < MAX_ITEMS; i++)	/* replace: the same attributes */
			if (items[i].used && strcmp(items[i].uri, uri) == 0)
				at = i;
		for (i = 0; at < 0 && i < MAX_ITEMS; i++)
			if (!items[i].used)
				at = i;
		if (at >= 0 && uri && value && WMIsPLData(value)) {
			items[at].used = True;
			snprintf(items[at].uri, sizeof(items[at].uri), "%s", uri);
			snprintf(items[at].label, sizeof(items[at].label), "%s", label && WMIsPLString(label) ? WMGetFromPLString(label) : "");
			snprintf(items[at].secret, sizeof(items[at].secret), "%.*s", (int)WMGetPLDataLength(value),
				 (const char *)WMGetPLDataBytes(value));
			snprintf(items[at].path, sizeof(items[at].path), COLLECTION "/%d", at);
			items_made++;
			{
				WMPropList *sig = own(str(items[at].path), NULL);

				WMDBusSignal(service, COLLECTION, "org.freedesktop.Secret.Collection", "ItemCreated", "o", sig);
				WMReleasePropList(sig);
			}
		}
		reply(call, "oo", own(str(at >= 0 ? items[at].path : "/"), str("/"), NULL));
		WMReleasePropList(kl);
		WMReleasePropList(ka);
	} else if (strcmp(member, "GetSecrets") == 0) {
		WMPropList *asked = args ? WMGetFromPLArray(args, 0) : NULL, *all = WMCreatePLDictionary(NULL, NULL);

		if (refuseSession(call, argString(args, 1))) {
			WMReleasePropList(all);
			WMReleasePropList(args);
			return;
		}
		for (i = 0; i < MAX_ITEMS; i++) {
			int j;

			for (j = 0; asked && items[i].used && j < WMGetPropListItemCount(asked); j++)
				if (strcmp(WMGetFromPLString(WMGetFromPLArray(asked, j)), items[i].path) == 0) {
					WMPropList *k = str(items[i].path), *params = WMCreatePLDataWithBytes((const unsigned char *)"", 0);
					WMPropList *v = WMCreatePLDataWithBytes((const unsigned char *)items[i].secret,
										(unsigned)strlen(items[i].secret));
					WMPropList *s = own(str(argString(args, 1)), params, v, str("text/plain"), NULL);

					WMPutInPLDictionary(all, k, s);
					WMReleasePropList(k);
					WMReleasePropList(s);
				}
		}
		reply(call, "a{o(oayays)}", own(all, NULL));
	} else if (strcmp(member, "Delete") == 0) {
		for (i = 0; i < MAX_ITEMS; i++)
			if (items[i].used && strcmp(items[i].path, path) == 0)
				items[i].used = False;
		reply(call, "o", own(str("/"), NULL));
	} else if (strcmp(member, "Get") == 0 && strcmp(path, "/org/freedesktop/secrets") == 0) {
		reply(call, "v", own(variant("ao", own(str(COLLECTION), NULL)), NULL));
	} else if (strcmp(member, "GetAll") == 0 && strcmp(path, COLLECTION) == 0) {
		WMPropList *d = WMCreatePLDictionary(NULL, NULL), *k, *v;

		k = str("Label");
		v = variant("s", str("Test"));
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		k = str("Locked");
		v = WMDBusVariant("b", WMCreatePLString(locked ? "YES" : "NO"));
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		reply(call, "a{sv}", own(d, NULL));
	} else if (strcmp(member, "GetAll") == 0) {
		int at = -1;

		for (i = 0; i < MAX_ITEMS; i++)
			if (items[i].used && strcmp(items[i].path, path) == 0)
				at = i;
		if (at < 0) {
			WMDBusReplyError(service, call, "org.freedesktop.Secret.Error.NoSuchObject", "none");
		} else {
			WMPropList *d = WMCreatePLDictionary(NULL, NULL), *attrs, *k, *v;

			k = str("Label");
			v = variant("s", str(items[at].label));
			WMPutInPLDictionary(d, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
			attrs = WMCreatePLDictionary(NULL, NULL);
			k = str("uri");
			v = str(items[at].uri);
			WMPutInPLDictionary(attrs, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
			k = str("Attributes");
			v = variant("a{ss}", attrs);
			WMPutInPLDictionary(d, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
			reply(call, "a{sv}", own(d, NULL));
		}
	} else if (strcmp(member, "Set") == 0) {
		WMPropList *value = args ? WMGetFromPLArray(args, 2) : NULL;

		for (i = 0; i < MAX_ITEMS; i++)
			if (items[i].used && strcmp(items[i].path, path) == 0 && value && WMIsPLString(value) &&
			    strcmp(argString(args, 1), "Label") == 0)
				snprintf(items[i].label, sizeof(items[i].label), "%s", WMGetFromPLString(value));
		reply(call, "", NULL);
	} else if (strcmp(member, "Lock") == 0) {
		locked = True;
		reply(call, "aoo", own(WMRetainPropList(WMGetFromPLArray(args, 0)), str("/"), NULL));
	} else if (strcmp(member, "ChangePassword") == 0) {
		reply(call, "o", own(str(PROMPT), NULL));
	} else {
		WMDBusReplyError(service, call, "org.freedesktop.DBus.Error.UnknownMethod", "unknown");
	}
	if (args)
		WMReleasePropList(args);
}

static void serviceReadable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(service);

		if (m == NULL)
			return;
		if (WMDBusMessageIsCall(m))
			serviceCall(m);
		WMDBusFreeMessage(m);
	} while (WMDBusQueued(service));
}

/* --- the requests ---------------------------------------------------------------------- */

static int answers;
static char got[256], why[256];

static void done(const char *secret, const char *error, void *data)
{
	(void)data;
	answers++;
	snprintf(got, sizeof(got), "%s", secret ? secret : "");
	snprintf(why, sizeof(why), "%s", error ? error : "");
}

static void waitAnswer(void)
{
	int i;

	for (i = 0; i < 400 && answers == 0; i++)
		WMProcessEvents(tScreen, 5);
}

static void testSecrets(void)
{
	const char *uri = "sftp://me@host.example/srv";

	CHECK(startBus());
	setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
	service = WMDBusOpenSession();
	CHECK(service != NULL);
	if (service == NULL)
		return;
	CHECK(WMDBusRequestName(service, "org.freedesktop.secrets"));
	serviceInput = WMAddInputHandler(WMDBusFD(service), WIReadMask, serviceReadable, NULL);

	/* none kept yet: none, no error (the collection unlocked by its prompt on the way, or not needed) */
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "");
	CHECK_STR(why, "");

	/* kept: the collection locked, unlocked by the prompt (the person's master password) */
	answers = 0;
	W_SecretStore(uri, "Home server", "s3cret", done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(why, "");
	CHECK_INT(prompts, 1);
	CHECK_INT(items_made, 1);
	CHECK_STR(items[0].uri, uri);
	CHECK_STR(items[0].label, "Home server");
	CHECK_STR(items[0].secret, "s3cret");

	/* found again */
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "s3cret");

	/* replaced, not added */
	answers = 0;
	W_SecretStore(uri, "Home server", "other", done, NULL);
	waitAnswer();
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_STR(got, "other");
	CHECK(!items[1].used);

	/* another server's: not this one */
	answers = 0;
	W_SecretLookup("smb://nas/share", done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "");

	/* forgotten */
	answers = 0;
	W_SecretForget(uri, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK(!items[0].used);
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_STR(got, "");

	/* cancelled: never told */
	answers = 0;
	W_SecretLookup(uri, done, &answers);
	W_SecretsCancel(&answers);
	{
		int i;

		for (i = 0; i < 40; i++)
			WMProcessEvents(tScreen, 5);
	}
	CHECK_INT(answers, 0);

	WMDeleteInputHandler(serviceInput);
	WMDBusClose(service);
}

/* the service on the bus */
static void startService(void)
{
	run++;
	sessions = 0;
	service = WMDBusOpenSession();
	CHECK(service != NULL);
	CHECK(WMDBusRequestName(service, "org.freedesktop.secrets"));
	serviceInput = WMAddInputHandler(WMDBusFD(service), WIReadMask, serviceReadable, NULL);
}

static void stopService(void)
{
	WMDeleteInputHandler(serviceInput);
	WMDBusClose(service);
	service = NULL;
}

static void waitFor(const int *n)
{
	int i;

	for (i = 0; i < 400 && *n == 0; i++)
		WMProcessEvents(tScreen, 5);
}

/* the keyring started again: its sessions went with it, the requests go on with a new one */
static void testRestart(void)
{
	const char *uri = "sftp://again@host/";

	startService();
	locked = False;
	answers = 0;
	W_SecretStore(uri, "Again", "one", done, NULL);
	waitAnswer();
	CHECK_STR(why, "");

	/* between two requests, the second asked before the program heard of it */
	stopService();
	startService();
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "one");
	CHECK_STR(why, "");

	/* the same when keeping one */
	stopService();
	startService();
	answers = 0;
	W_SecretStore(uri, "Again", "two", done, NULL);
	waitAnswer();
	CHECK_STR(why, "");

	/* while it answers: asked again to the new one, answered once */
	held = "GetSecrets";
	heldCalls = answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitFor(&heldCalls);
	CHECK_INT(heldCalls, 1);
	stopService();
	held = NULL;
	startService();
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "two");

	/* one cancelled is not asked again */
	held = "GetSecrets";
	heldCalls = answers = 0;
	W_SecretLookup(uri, done, &answers);
	waitFor(&heldCalls);
	W_SecretsCancel(&answers);
	stopService();
	startService();
	{
		int i;

		for (i = 0; i < 40; i++)
			WMProcessEvents(tScreen, 5);
	}
	CHECK_INT(answers, 0);
	CHECK_INT(heldCalls, 1);
	held = NULL;

	/* while the person is asked: the prompt is gone with it, told at once */
	locked = promptHeld = True;
	prompts = answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitFor(&prompts);
	CHECK_INT(prompts, 1);
	stopService();
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK(why[0] != 0);
	locked = promptHeld = False;

	/* gone while it answers, none instead: told, not asked for ever */
	startService();
	held = "GetSecrets";
	heldCalls = answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitFor(&heldCalls);
	stopService();
	held = NULL;
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK(why[0] != 0);
	CHECK_STR(got, "");

	/* and back: found again */
	startService();
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_STR(got, "two");

	/* one that forgets the sessions while it runs: a new one opened */
	run++;
	answers = 0;
	W_SecretLookup(uri, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "two");
	stopService();
}

/* --- the whole of the keyrings (WSecrets.h) --------------------------------------------- */

static int told, changes;
static char gotPath[256], changedPath[256];
static WMArray *gotList;

static void toldDone(const char *error, void *data)
{
	(void)data;
	told++;
	snprintf(why, sizeof(why), "%s", error ? error : "");
}

static void toldPath(const char *path, const char *error, void *data)
{
	(void)data;
	told++;
	snprintf(gotPath, sizeof(gotPath), "%s", path ? path : "");
	snprintf(why, sizeof(why), "%s", error ? error : "");
}

static void toldList(WMArray *list, const char *error, void *data)
{
	(void)data;
	told++;
	if (gotList)
		WMFreeArray(gotList);
	gotList = list;
	snprintf(why, sizeof(why), "%s", error ? error : "");
}

static void toldValue(const unsigned char *secret, size_t len, const char *type, const char *error, void *data)
{
	(void)data;
	told++;
	snprintf(got, sizeof(got), "%.*s", secret ? (int)len : 0, secret ? (const char *)secret : "");
	snprintf(why, sizeof(why), "%s|%s", error ? error : "", type ? type : "");
}

static void changed(const char *path, void *data)
{
	(void)data;
	changes++;
	snprintf(changedPath, sizeof(changedPath), "%s", path ? path : "");
}

static void testWhole(void)
{
	WMPropList *attrs, *k, *v;
	WMSecretItem *it;
	WMSecretCollection *c;

	CHECK(WMSecretsIsItem(COLLECTION "/3"));
	CHECK(!WMSecretsIsItem(COLLECTION));
	{
		char *of = WMSecretsCollectionOf(COLLECTION "/3");

		CHECK_STR(of, COLLECTION);
		wfree(of);
	}
	CHECK(WMSecretsCollectionOf("/org/other") == NULL);

	startService();
	memset(items, 0, sizeof(items));
	locked = False;
	changes = 0;
	WMSecretsWatch(changed, &changes);

	/* made in the default collection: told where, the watchers told of it */
	k = str("uri");
	v = str("whole://one");
	attrs = WMCreatePLDictionary(k, v, NULL);
	WMReleasePropList(k);
	WMReleasePropList(v);
	told = 0;
	WMSecretsCreateItem(NULL, "One", attrs, (const unsigned char *)"pw1", 3, NULL, False, toldPath, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK_STR(gotPath, items[0].path);
	waitFor(&changes);
	CHECK(changes >= 1);
	CHECK_STR(changedPath, items[0].path);

	/* every item, with its label and attributes */
	told = 0;
	WMSecretsSearch(NULL, toldList, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK(gotList && WMGetArrayItemCount(gotList) == 1);
	if (gotList && WMGetArrayItemCount(gotList) == 1) {
		it = WMGetFromArray(gotList, 0);
		CHECK_STR(it->label, "One");
		CHECK_STR(it->collection, COLLECTION);
		k = str("uri");
		v = WMGetFromPLDictionary(it->attributes, k);
		WMReleasePropList(k);
		CHECK(v && strcmp(WMGetFromPLString(v), "whole://one") == 0);
	}

	/* by its attributes */
	told = 0;
	WMSecretsSearch(attrs, toldList, NULL);
	waitFor(&told);
	CHECK(gotList && WMGetArrayItemCount(gotList) == 1);
	WMReleasePropList(attrs);

	/* its secret */
	told = 0;
	WMSecretsGetSecret(items[0].path, toldValue, NULL);
	waitFor(&told);
	CHECK_STR(got, "pw1");
	CHECK_STR(why, "|text/plain");

	/* the collections, the default one marked */
	told = 0;
	WMSecretsGetCollections(toldList, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK(gotList && WMGetArrayItemCount(gotList) == 1);
	if (gotList && WMGetArrayItemCount(gotList) == 1) {
		c = WMGetFromArray(gotList, 0);
		CHECK_STR(c->label, "Test");
		CHECK(c->isDefault);
		CHECK(!c->locked);
	}

	/* renamed */
	told = 0;
	WMSecretsSetLabel(items[0].path, "Renamed", toldDone, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK_STR(items[0].label, "Renamed");

	/* locked, then the password changed: the service's prompt shown, done once it completes */
	told = 0;
	WMSecretsLock(COLLECTION, toldDone, NULL);
	waitFor(&told);
	CHECK(locked);
	told = prompts = 0;
	WMSecretsChangePassword(NULL, toldDone, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK_INT(prompts, 1);

	/* deleted */
	told = 0;
	WMSecretsDelete(items[0].path, toldDone, NULL);
	waitFor(&told);
	CHECK_STR(why, "");
	CHECK(!items[0].used);

	WMSecretsUnwatch(&changes);
	if (gotList)
		WMFreeArray(gotList);
	gotList = NULL;
	stopService();
}

/* no service on the bus: told why, at once or soon */
static void testNoService(void)
{
	answers = 0;
	W_SecretLookup("sftp://h/", done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK(why[0] != 0);
}

int main(void)
{
	if (!haveDbusDaemon()) {
		printf("%-30s skipped: no dbus-daemon\n", __FILE__);
		return 0;
	}
	tOpenScreen();
	RUN(testSecrets);
	RUN(testRestart);
	RUN(testWhole);
	RUN(testNoService);
	tCloseScreen();
	if (busPid > 0) {
		kill(busPid, SIGTERM);
		waitpid(busPid, NULL, 0);
	}
	{
		char cmd[PATH_MAX + 16];

		snprintf(cmd, sizeof(cmd), "rm -rf %s", work);
		if (system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", work);
	}
	return testsDone();
}
