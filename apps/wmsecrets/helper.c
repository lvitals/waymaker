/*
 * helper.c -- the keyring's own helper: the only one given sealed items
 *
 * Some secrets are not for the programs of the session: the refresh
 * tokens of the accounts wmkeys authorizes, and what lets an agent ask
 * for a short-lived access token. Those are sealed items (the attribute
 * waymaker:sealed): on the bus their label and attributes are shown, but
 * their secret is never given, nor changed, nor are new ones made
 * (service.c). Only the keyring's helper, wmkeys-broker, reads and
 * writes them, and never on the bus (where any program of the person
 * may listen): on a socket pair of its own.
 *
 * The helper is started by wmsecrets, so that it is the one installed
 * and the one that has the other end: the socket the programs reach it
 * on ($XDG_RUNTIME_DIR/waymaker/keys, its folder 0700) is made and
 * listened to here; the first connection starts the helper (the
 * installed one, or the one --helper names), given that socket as its
 * descriptor 3 and its end of the pair as descriptor 4, without the
 * loader's variables (LD_*). When it ends (its end of the pair closed),
 * the socket is listened to again: the next connection starts it anew.
 *
 * On the pair, each message is its length (4 bytes, big endian) then a
 * property list (WMGetPropListDescription). A request: Id, Op and what it
 * needs; the answer: the same Id, and Error when it failed:
 *
 *   Unlock                          the keyring unlocked (the person asked)
 *   Search  Attributes              the sealed items that have them: Items
 *                                   (Label, Attributes, Created, Modified)
 *   Get     Attributes              the same, each with its Secret
 *   Put     Attributes Label Secret the sealed item of exactly these
 *                                   attributes given them, or made
 *   Delete  Attributes              the sealed items that have them deleted
 *   Export                          every item, sealed or not, with its
 *                                   secret: a backup (Items)
 *   Import  Items                   a backup's items: each replaces the one of
 *                                   exactly its attributes, or is made
 *
 * The sealed attribute is added to the Attributes of Search, Get, Put and
 * Delete: those reach no other item. Export and Import reach them all:
 * the helper asks the person on its own screen first, and seals a backup
 * by a passphrase typed there. Anything but Unlock fails with Error Locked
 * while the keyring is locked.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"
#include <WINGs/WSecrets.h>

#include <sodium.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_MESSAGE (4u << 20)	/* a message read is at most this long */
#define SOCKET_FOLDER "waymaker"
#define SOCKET_NAME "keys"
#define FIRST_FREE_FD 5	/* what the helper is given ends at 4 */
#ifndef WMSECRETS_HELPER
#define WMSECRETS_HELPER "/usr/local/libexec/wmkeys-broker"	/* the Makefile says where it is installed */
#endif

extern char **environ;

static struct {
	Store *store;
	char *program;	/* the helper */
	char *socketPath;
	int listener;
	WMHandlerID listenInput;
	pid_t pid;
	int channel;	/* our end of the pair, -1 while no helper runs */
	WMHandlerID channelInput;
	unsigned char *in;	/* what was read of the next message */
	size_t have, want;
} h = { .listener = -1, .channel = -1 };

/* --- messages ------------------------------------------------------------------------- */

static WMPropList *str(const char *s)
{
	return WMCreatePLString(s ? s : "");
}

static void put(WMPropList *d, const char *key, WMPropList *value)
{
	WMPropList *k = str(key);

	WMPutInPLDictionary(d, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static WMPropList *get(WMPropList *d, const char *key)
{
	WMPropList *k = str(key), *v = d && WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v;
}

static const char *getString(WMPropList *d, const char *key)
{
	WMPropList *v = get(d, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *number(long n)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%ld", n);
	return str(buf);
}

/* the message written whole on the pair (its text wiped: it may hold secrets) */
static void sendMessage(WMPropList *message)
{
	char *text = WMGetPropListDescription(message, False);
	size_t len = strlen(text), at = 0;
	unsigned char head[4];

	head[0] = (unsigned char)(len >> 24);
	head[1] = (unsigned char)(len >> 16);
	head[2] = (unsigned char)(len >> 8);
	head[3] = (unsigned char)len;
	if (write(h.channel, head, 4) == 4) {
		while (at < len) {
			ssize_t n = write(h.channel, text + at, len - at);

			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				break;
			at += (size_t)n;
		}
	}
	store_wipe(text, len);
	wfree(text);
}

static WMPropList *answerTo(WMPropList *request)
{
	WMPropList *a = WMCreatePLDictionary(NULL, NULL);

	put(a, "Id", str(getString(request, "Id")));
	return a;
}

static void sendError(WMPropList *request, const char *error)
{
	WMPropList *a = answerTo(request);

	put(a, "Error", str(error));
	sendMessage(a);
	WMReleasePropList(a);
}

/* the attributes asked, the sealed one added (new) */
static WMPropList *sealedAttributes(WMPropList *request)
{
	WMPropList *asked = get(request, "Attributes"), *out = WMCreatePLDictionary(NULL, NULL), *keys;
	int i;

	if (asked && WMIsPLDictionary(asked)) {
		keys = WMGetPLDictionaryKeys(asked);
		for (i = 0; i < WMGetPropListItemCount(keys); i++) {
			WMPropList *k = WMGetFromPLArray(keys, i), *v = WMGetFromPLDictionary(asked, k);

			if (WMIsPLString(k) && v && WMIsPLString(v))
				WMPutInPLDictionary(out, k, v);
		}
		WMReleasePropList(keys);
	}
	put(out, WMSecretSealedAttribute, str("yes"));
	return out;
}

/* --- what the helper asks -------------------------------------------------------------- */

static void unlocked(Bool ok, void *data)
{
	WMPropList *request = data;

	if (h.channel >= 0) {
		if (ok) {
			WMPropList *a = answerTo(request);

			sendMessage(a);
			WMReleasePropList(a);
		} else {
			sendError(request, "Cancelled");
		}
	}
	WMReleasePropList(request);
}

static void list(WMPropList *request, Bool secrets)
{
	WMPropList *attrs = sealedAttributes(request), *items = WMCreatePLArray(NULL), *a;
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(h.store->items); i++) {
		Item *it = WMGetFromArray(h.store->items, i);
		WMPropList *d;

		if (!store_matches(h.store, it, attrs))
			continue;
		d = WMCreatePLDictionary(NULL, NULL);
		put(d, "Label", str(it->label));
		put(d, "Attributes", it->attributes ? WMRetainPropList(it->attributes) : WMCreatePLDictionary(NULL, NULL));
		put(d, "Created", number(it->created));
		put(d, "Modified", number(it->modified));
		if (secrets)
			put(d, "Secret", WMCreatePLDataWithBytes(it->secret ? it->secret : (const unsigned char *)"",
							      (unsigned)it->secretLen));
		WMAddToPLArray(items, d);
		WMReleasePropList(d);
	}
	a = answerTo(request);
	put(a, "Items", items);
	sendMessage(a);
	if (secrets) {
		/* the copies of the secrets wiped before they are freed */
		for (i = 0; i < WMGetPropListItemCount(items); i++) {
			WMPropList *s = get(WMGetFromPLArray(items, i), "Secret");

			if (s && WMIsPLData(s))
				store_wipe((void *)WMGetPLDataBytes(s), (size_t)WMGetPLDataLength(s));
		}
	}
	WMReleasePropList(a);
	WMReleasePropList(attrs);
}

/* the sealed item of exactly these attributes, NULL when none */
static Item *exactly(WMPropList *attrs)
{
	int i, n = WMGetPropListItemCount(attrs);

	for (i = 0; i < (int)WMGetArrayItemCount(h.store->items); i++) {
		Item *it = WMGetFromArray(h.store->items, i);

		if ((int)it->nhashes == n && store_matches(h.store, it, attrs))
			return it;
	}
	return NULL;
}

static void putItem(WMPropList *request)
{
	WMPropList *attrs = sealedAttributes(request), *secret = get(request, "Secret"), *a;
	const char *label = getString(request, "Label");
	Item *it;
	Bool made = False;

	if (secret == NULL || !WMIsPLData(secret)) {
		WMReleasePropList(attrs);
		sendError(request, "No secret");
		return;
	}
	if ((it = exactly(attrs)) == NULL) {
		it = store_add(h.store, label ? label : "", attrs, WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret),
			       "application/json");
		made = True;
	} else {
		store_set_secret(h.store, it, WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret), "application/json");
		if (label) {
			wfree(it->label);
			it->label = wstrdup(label);
		}
	}
	store_wipe((void *)WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret));
	WMReleasePropList(attrs);
	if (store_save(h.store) != STORE_OK) {
		sendError(request, "The keyring could not be written");
		return;
	}
	service_item_signal(made ? "ItemCreated" : "ItemChanged", it);
	a = answerTo(request);
	sendMessage(a);
	WMReleasePropList(a);
}

static void deleteItems(WMPropList *request)
{
	WMPropList *attrs = sealedAttributes(request), *a;
	int i, gone = 0;

	for (i = (int)WMGetArrayItemCount(h.store->items) - 1; i >= 0; i--) {
		Item *it = WMGetFromArray(h.store->items, i);

		if (store_matches(h.store, it, attrs)) {
			service_item_signal("ItemDeleted", it);
			store_remove(h.store, it);
			gone++;
		}
	}
	WMReleasePropList(attrs);
	if (gone && store_save(h.store) != STORE_OK) {
		sendError(request, "The keyring could not be written");
		return;
	}
	a = answerTo(request);
	put(a, "Deleted", number(gone));
	sendMessage(a);
	WMReleasePropList(a);
}

/* every item, sealed or not, with its secret: what a backup holds (the helper asks the person
 * first, on its own screen) */
static void exportItems(WMPropList *request)
{
	WMPropList *items = WMCreatePLArray(NULL), *a;
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(h.store->items); i++) {
		Item *it = WMGetFromArray(h.store->items, i);
		WMPropList *d = WMCreatePLDictionary(NULL, NULL);

		put(d, "Label", str(it->label));
		put(d, "Attributes", it->attributes ? WMRetainPropList(it->attributes) : WMCreatePLDictionary(NULL, NULL));
		put(d, "ContentType", str(it->contentType ? it->contentType : "text/plain"));
		put(d, "Created", number(it->created));
		put(d, "Modified", number(it->modified));
		put(d, "Secret", WMCreatePLDataWithBytes(it->secret ? it->secret : (const unsigned char *)"",
						      (unsigned)it->secretLen));
		WMAddToPLArray(items, d);
		WMReleasePropList(d);
	}
	a = answerTo(request);
	put(a, "Items", items);
	sendMessage(a);
	for (i = 0; i < WMGetPropListItemCount(items); i++) {
		WMPropList *s = get(WMGetFromPLArray(items, i), "Secret");

		store_wipe((void *)WMGetPLDataBytes(s), (size_t)WMGetPLDataLength(s));
	}
	WMReleasePropList(a);
}

/* the item of exactly these attributes, sealed or not; NULL when none */
static Item *exactlyAny(WMPropList *attrs)
{
	int i, n = WMGetPropListItemCount(attrs);

	for (i = 0; i < (int)WMGetArrayItemCount(h.store->items); i++) {
		Item *it = WMGetFromArray(h.store->items, i);

		if ((int)it->nhashes == n && store_matches(h.store, it, attrs))
			return it;
	}
	return NULL;
}

/* items of a backup: each replaces the one of exactly its attributes, or is made */
static void importItems(WMPropList *request)
{
	WMPropList *items = get(request, "Items"), *a;
	int i, made = 0, replaced = 0;

	if (items == NULL || !WMIsPLArray(items)) {
		sendError(request, "No items");
		return;
	}
	for (i = 0; i < WMGetPropListItemCount(items); i++) {
		WMPropList *d = WMGetFromPLArray(items, i), *attrs = get(d, "Attributes"), *secret = get(d, "Secret");
		const char *label = getString(d, "Label"), *type = getString(d, "ContentType");
		Item *it;

		if (attrs == NULL || !WMIsPLDictionary(attrs) || secret == NULL || !WMIsPLData(secret))
			continue;
		if ((it = exactlyAny(attrs)) != NULL) {
			store_set_secret(h.store, it, WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret), type);
			if (label) {
				wfree(it->label);
				it->label = wstrdup(label);
			}
			service_item_signal("ItemChanged", it);
			replaced++;
		} else {
			it = store_add(h.store, label ? label : "", attrs, WMGetPLDataBytes(secret),
				       (size_t)WMGetPLDataLength(secret), type);
			service_item_signal("ItemCreated", it);
			made++;
		}
		store_wipe((void *)WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret));
	}
	if ((made || replaced) && store_save(h.store) != STORE_OK) {
		sendError(request, "The keyring could not be written");
		return;
	}
	a = answerTo(request);
	put(a, "Made", number(made));
	put(a, "Replaced", number(replaced));
	sendMessage(a);
	WMReleasePropList(a);
}

static void handle(WMPropList *request)
{
	const char *op = getString(request, "Op");

	if (op == NULL) {
		sendError(request, "No operation");
	} else if (strcmp(op, "Unlock") == 0) {
		service_unlock(unlocked, WMRetainPropList(request));
	} else if (!h.store->unlocked) {
		sendError(request, "Locked");
	} else if (strcmp(op, "Search") == 0) {
		list(request, False);
	} else if (strcmp(op, "Get") == 0) {
		list(request, True);
	} else if (strcmp(op, "Put") == 0) {
		putItem(request);
	} else if (strcmp(op, "Delete") == 0) {
		deleteItems(request);
	} else if (strcmp(op, "Export") == 0) {
		exportItems(request);
	} else if (strcmp(op, "Import") == 0) {
		importItems(request);
	} else {
		sendError(request, "Unknown operation");
	}
}

/* --- the helper's life ----------------------------------------------------------------- */

static void listenAgain(void);

/* the helper ended: its end closed, it is waited for, the socket listened to again */
static void helperGone(void)
{
	if (h.channelInput)
		WMDeleteInputHandler(h.channelInput);
	h.channelInput = NULL;
	if (h.channel >= 0)
		close(h.channel);
	h.channel = -1;
	if (h.in) {
		store_wipe(h.in, h.have);
		wfree(h.in);
	}
	h.in = NULL;
	h.have = h.want = 0;
	if (h.pid > 0) {
		while (waitpid(h.pid, NULL, 0) < 0 && errno == EINTR)
			;
	}
	h.pid = 0;
	listenAgain();
}

static void channelReadable(int fd, int mask, void *data)
{
	unsigned char buf[4096];
	ssize_t n;
	size_t at = 0;

	(void)mask;
	(void)data;
	n = read(fd, buf, sizeof(buf));
	if (n < 0 && errno == EINTR)
		return;
	if (n <= 0) {
		helperGone();
		return;
	}
	while (at < (size_t)n) {
		if (h.want == 0) {
			/* the length first: four bytes, kept until they are all read */
			if (h.in == NULL)
				h.in = wmalloc(4);
			h.in[h.have++] = buf[at++];
			if (h.have == 4) {
				size_t len = ((size_t)h.in[0] << 24) | ((size_t)h.in[1] << 16) | ((size_t)h.in[2] << 8) | h.in[3];

				wfree(h.in);
				h.in = NULL;
				h.have = 0;
				if (len == 0 || len > MAX_MESSAGE) {
					/* not the helper's way of speaking: ended */
					kill(h.pid, SIGTERM);
					helperGone();
					return;
				}
				h.want = len;
				h.in = wmalloc(len + 1);
			}
		} else {
			size_t take = (size_t)n - at < h.want - h.have ? (size_t)n - at : h.want - h.have;

			memcpy(h.in + h.have, buf + at, take);
			h.have += take;
			at += take;
			if (h.have == h.want) {
				WMPropList *request;

				h.in[h.want] = 0;
				request = WMCreatePropListFromDescription((char *)h.in);
				store_wipe(h.in, h.want);
				wfree(h.in);
				h.in = NULL;
				h.have = h.want = 0;
				if (request && WMIsPLDictionary(request))
					handle(request);
				if (request)
					WMReleasePropList(request);
				if (h.channel < 0)
					break;
			}
		}
	}
	sodium_memzero(buf, sizeof(buf));
}

/* the helper started: the socket and our pair given to it */
static void start(int fd, int mask, void *data)
{
	int pair[2], i;
	pid_t pid;

	(void)fd;
	(void)mask;
	(void)data;
	if (h.pid > 0 || socketpair(AF_UNIX, SOCK_STREAM, 0, pair) < 0)
		return;
	pid = fork();
	if (pid < 0) {
		close(pair[0]);
		close(pair[1]);
		return;
	}
	if (pid == 0) {
		char *argv[2];

		/* above both first: either may be 3 or 4 already */
		int listener = fcntl(h.listener, F_DUPFD, FIRST_FREE_FD), end = fcntl(pair[1], F_DUPFD, FIRST_FREE_FD);

		if (listener < 0 || end < 0 || dup2(listener, 3) < 0 || dup2(end, 4) < 0)
			_exit(127);
		for (i = FIRST_FREE_FD; i < 1024; i++)
			close(i);
		/* nothing loaded into it but what it links */
		for (i = 0; environ && environ[i];) {
			if (strncmp(environ[i], "LD_", 3) == 0) {
				char name[256];
				const char *eq = strchr(environ[i], '=');
				size_t len = eq ? (size_t)(eq - environ[i]) : strlen(environ[i]);

				if (len >= sizeof(name))
					len = sizeof(name) - 1;
				memcpy(name, environ[i], len);
				name[len] = 0;
				unsetenv(name);
			} else {
				i++;
			}
		}
		setenv("WMKEYS_FROM_KEYRING", "1", 1);
		argv[0] = h.program;
		argv[1] = NULL;
		execv(h.program, argv);
		_exit(127);
	}
	close(pair[1]);
	h.pid = pid;
	h.channel = pair[0];
	fcntl(h.channel, F_SETFD, FD_CLOEXEC);
	/* the helper accepts on the socket from now on */
	WMDeleteInputHandler(h.listenInput);
	h.listenInput = NULL;
	h.channelInput = WMAddInputHandler(h.channel, WIReadMask, channelReadable, NULL);
}

static void listenAgain(void)
{
	if (h.listener >= 0 && h.listenInput == NULL)
		h.listenInput = WMAddInputHandler(h.listener, WIReadMask, start, NULL);
}

/* the folder of the socket, the person's alone: its path (new), NULL when there is none */
static char *socketPath(void)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char *dir;
	struct stat st;

	if (runtime == NULL || *runtime == 0)
		return NULL;
	dir = wstrprintf("%s/" SOCKET_FOLDER, runtime);
	if (mkdir(dir, 0700) < 0 && errno != EEXIST) {
		wfree(dir);
		return NULL;
	}
	if (lstat(dir, &st) < 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) {
		wfree(dir);
		return NULL;
	}
	chmod(dir, 0700);
	{
		char *path = wstrprintf("%s/" SOCKET_NAME, dir);

		wfree(dir);
		return path;
	}
}

void helper_listen(Store *store, const char *path)
{
	struct sockaddr_un addr;
	const char *program = path ? path : WMSECRETS_HELPER;

	if (h.listener >= 0 || access(program, X_OK) != 0)
		return;	/* none installed: no sealed items are given to anyone */
	h.store = store;
	h.program = wstrdup(program);
	if ((h.socketPath = socketPath()) == NULL || strlen(h.socketPath) >= sizeof(addr.sun_path))
		return;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strcpy(addr.sun_path, h.socketPath);
	unlink(h.socketPath);
	if ((h.listener = socket(AF_UNIX, SOCK_STREAM, 0)) < 0)
		return;
	if (bind(h.listener, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(h.listener, 16) < 0) {
		close(h.listener);
		h.listener = -1;
		return;
	}
	chmod(h.socketPath, 0600);
	fcntl(h.listener, F_SETFD, FD_CLOEXEC);
	listenAgain();
}

void helper_stop(void)
{
	if (h.pid > 0)
		kill(h.pid, SIGTERM);
	if (h.channel >= 0)
		helperGone();
	if (h.listenInput)
		WMDeleteInputHandler(h.listenInput);
	h.listenInput = NULL;
	if (h.listener >= 0) {
		close(h.listener);
		unlink(h.socketPath);
	}
	h.listener = -1;
}
