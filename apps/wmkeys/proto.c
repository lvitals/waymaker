/*
 * proto.c -- the broker's socket: one property list a line each way
 *
 * A message is a property list as libwings writes it on one line (its
 * line breaks escaped), then a line break. The window reads the answers
 * in its main loop (proto_read on the socket's input); the command line
 * waits for its one answer (proto_ask).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmkeys.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_LINE (64u << 20)	/* a message is at most this long (a backup carries files) */
#define ASK_TIMEOUT_MS (10 * 60 * 1000)	/* the person may be asked meanwhile (a grant, an authorization) */

static void wipe(void *p, size_t n)
{
	volatile unsigned char *b = p;

	while (b && n--)
		*b++ = 0;
}

char *keys_socket_path(void)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");

	return runtime && *runtime ? wstrprintf("%s/waymaker/keys", runtime) : NULL;
}

WMPropList *pl_str(const char *s)
{
	return WMCreatePLString(s ? s : "");
}

void pl_put(WMPropList *d, const char *key, WMPropList *value)
{
	WMPropList *k = pl_str(key);

	WMPutInPLDictionary(d, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

void pl_put_str(WMPropList *d, const char *key, const char *value)
{
	if (value)
		pl_put(d, key, pl_str(value));
}

WMPropList *pl_get(WMPropList *d, const char *key)
{
	WMPropList *k, *v;

	if (d == NULL || !WMIsPLDictionary(d))
		return NULL;
	k = pl_str(key);
	v = WMGetFromPLDictionary(d, k);
	WMReleasePropList(k);
	return v;
}

const char *pl_get_str(WMPropList *d, const char *key)
{
	WMPropList *v = pl_get(d, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

WMPropList *pl_dict(const char *key, const char *value, ...)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);
	va_list ap;

	va_start(ap, value);
	while (key) {
		pl_put_str(d, key, value);
		key = va_arg(ap, const char *);
		if (key)
			value = va_arg(ap, const char *);
	}
	va_end(ap);
	return d;
}

Bool proto_write(int fd, WMPropList *message)
{
	char *text = WMGetPropListDescription(message, False);
	size_t len = strlen(text), at = 0;
	Bool ok = True;

	text = wrealloc(text, len + 2);
	text[len++] = '\n';
	text[len] = 0;
	while (at < len) {
		ssize_t n = write(fd, text + at, len - at);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && errno == EAGAIN) {
			struct pollfd p = { fd, POLLOUT, 0 };

			poll(&p, 1, 1000);
			continue;
		}
		if (n <= 0) {
			ok = False;
			break;
		}
		at += (size_t)n;
	}
	wipe(text, len);
	wfree(text);
	return ok;
}

void proto_reader_init(LineReader *r, int fd)
{
	memset(r, 0, sizeof(*r));
	r->fd = fd;
	/* read as much as came, never waited on: a loop asks until nothing is left */
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

void proto_reader_free(LineReader *r)
{
	if (r->buf) {
		wipe(r->buf, r->size);
		wfree(r->buf);
	}
	r->buf = NULL;
	r->have = r->size = 0;
}

/* a whole line kept: taken out as a message (NULL when it is not a dictionary) */
static WMPropList *takeLine(LineReader *r, Bool *found)
{
	char *nl = r->buf ? memchr(r->buf, '\n', r->have) : NULL;
	WMPropList *m;
	size_t len;

	*found = nl != NULL;
	if (nl == NULL)
		return NULL;
	*nl = 0;
	len = (size_t)(nl - r->buf) + 1;
	m = WMCreatePropListFromDescription(r->buf);
	wipe(r->buf, len);
	memmove(r->buf, r->buf + len, r->have - len);
	r->have -= len;
	if (m && !WMIsPLDictionary(m)) {
		WMReleasePropList(m);
		m = NULL;
	}
	return m;
}

WMPropList *proto_read(LineReader *r, Bool *closed)
{
	Bool found;
	WMPropList *m;
	ssize_t n;

	*closed = False;
	m = takeLine(r, &found);
	if (found)
		return m;
	if (r->have + 4096 > r->size) {
		size_t size = r->size ? r->size * 2 : 8192;
		char *bigger;

		if (size > MAX_LINE) {
			*closed = True;
			return NULL;
		}
		bigger = wmalloc(size);
		if (r->buf) {
			memcpy(bigger, r->buf, r->have);
			wipe(r->buf, r->size);
			wfree(r->buf);
		}
		r->buf = bigger;
		r->size = size;
	}
	n = read(r->fd, r->buf + r->have, r->size - r->have - 1);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return NULL;
	if (n <= 0) {
		*closed = True;
		return NULL;
	}
	r->have += (size_t)n;
	m = takeLine(r, &found);
	return m;
}

/* a connection to the broker: -1 when there is none (no keyring serves the session with it) */
static int connectBroker(void)
{
	char *path = keys_socket_path();
	struct sockaddr_un addr;
	int fd;

	if (path == NULL || strlen(path) >= sizeof(addr.sun_path)) {
		wfree(path);
		return -1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path) + 1);
	wfree(path);
	if ((fd = socket(AF_UNIX, SOCK_STREAM, 0)) < 0)
		return -1;
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* --- why the keyring's helper is not there ---------------------------------------------------------- */

/* the program that serves the session's Secret Service, by its process (new; NULL: none): wmsecrets or another */
static char *keyringServer(void)
{
	WMDBus *bus = WMDBusOpenSession();
	WMPropList *args;
	unsigned serial;
	char *name = NULL;
	int i;

	if (bus == NULL)
		return NULL;
	args = WMCreatePLArray(WMCreatePLString("org.freedesktop.secrets"), NULL);
	serial = WMDBusCall(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
			    "GetConnectionUnixProcessID", "s", args);
	WMReleasePropList(args);
	/* the bus answers at once; what came before the answer (its greeting) passed over */
	for (i = 0; serial && i < 16; i++) {
		WMDBusMessage *m = WMDBusRead(bus);

		if (m == NULL)
			break;
		if (WMDBusMessageReplySerial(m) == serial) {
			WMPropList *a = WMDBusMessageArguments(m);
			const char *pid = !WMDBusMessageIsError(m) && a && WMGetPropListItemCount(a) > 0 &&
						  WMIsPLString(WMGetFromPLArray(a, 0)) ?
					  WMGetFromPLString(WMGetFromPLArray(a, 0)) : NULL;

			if (pid) {
				/* its program's file name, whole (its comm is cut at 15 letters) */
				char *path = wstrprintf("/proc/%s/exe", pid), exe[4096];
				ssize_t n = readlink(path, exe, sizeof(exe) - 1);

				if (n > 0) {
					char *slash;

					exe[n] = 0;
					slash = strrchr(exe, '/');
					name = wstrdup(slash ? slash + 1 : exe);
				}
				wfree(path);
			}
			if (a)
				WMReleasePropList(a);
			WMDBusFreeMessage(m);
			break;
		}
		WMDBusFreeMessage(m);
	}
	WMDBusClose(bus);
	return name;
}

/* what to tell the person when the helper does not answer: which keyring serves the session */
const char *helper_why(void)
{
	static char *why;
	char *server = keyringServer();

	wfree(why);
	if (server == NULL)
		why = wstrdup(_("No keyring serves the session: start wmsecrets. The accounts and the agents' access are "
				"kept sealed by it alone."));
	else if (strncmp(server, "wmsecrets", 9) != 0)
		why = wstrdup(_("Another keyring serves the session, not wmsecrets: the accounts and the agents' access "
				"are kept sealed by wmsecrets alone. Install wmsecrets and end the other keyring: the bus "
				"then starts wmsecrets when a program asks for a keyring. Move its passwords over first."));
	else
		why = wstrdup(_("wmsecrets serves the session, but its helper does not answer: is wmkeys installed "
				"(sudo make install, which puts wmkeys-broker where wmsecrets starts it)?"));
	wfree(server);
	return why;
}

/* as proto_ask, the connection kept open when held is given (closed by the caller): what the broker
 * gave for as long as it lasts */
WMPropList *proto_ask_held(WMPropList *request, char **why, int *held)
{
	int fd = connectBroker();
	LineReader r;
	WMPropList *answer = NULL;
	Bool closed = False;
	int waited = 0;

	*why = NULL;
	if (fd < 0) {
		*why = wstrdup(helper_why());
		return NULL;
	}
	if (!proto_write(fd, request)) {
		close(fd);
		*why = wstrdup(_("The keyring's helper could not be asked"));
		return NULL;
	}
	proto_reader_init(&r, fd);
	while (answer == NULL && !closed && waited < ASK_TIMEOUT_MS) {
		struct pollfd p = { fd, POLLIN, 0 };
		Bool found;

		answer = takeLine(&r, &found);
		if (found)
			break;
		if (poll(&p, 1, 1000) == 0) {
			waited += 1000;
			continue;
		}
		answer = proto_read(&r, &closed);
	}
	proto_reader_free(&r);
	if (held && answer && pl_get_str(answer, "Error") == NULL)
		*held = fd;
	else
		close(fd);
	if (answer == NULL) {
		*why = wstrdup(_("The keyring's helper did not answer"));
		return NULL;
	}
	if (pl_get_str(answer, "Error")) {
		*why = wstrdup(pl_get_str(answer, "Error"));
		WMReleasePropList(answer);
		return NULL;
	}
	return answer;
}

WMPropList *proto_ask(WMPropList *request, char **why)
{
	return proto_ask_held(request, why, NULL);
}
