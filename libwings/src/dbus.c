/*
 * dbus.c -- D-Bus, the session bus and the system bus, nothing linked
 *
 * Enough of the D-Bus wire protocol for what libwings asks of the
 * services of the computer and of the session: a signal to the programs
 * of the session (KDE's KGlobalSettings.notifyChange: read the colors
 * again), and the power profiles of the system (power-profiles-daemon's
 * interface, on the system bus). No libdbus, no dbus-send: without a bus,
 * or without the service, nothing happens and False comes back.
 *
 * The bus: $DBUS_SESSION_BUS_ADDRESS else the user's bus of systemd
 * ($XDG_RUNTIME_DIR/bus, where there is one), $DBUS_SYSTEM_BUS_ADDRESS else the
 * system bus' standard socket, /var/run/dbus/system_bus_socket (the
 * Linux distributions link /var/run to /run; the BSDs' dbus package keeps
 * it there). Its unix: addresses (path= or abstract=, the latter Linux's
 * only), the EXTERNAL authentication: the bus knows the user from the
 * socket (SO_PEERCRED on Linux, getpeereid or LOCAL_CREDS on OpenBSD and
 * NetBSD); FreeBSD and DragonFly want the credentials sent with the first
 * byte (SCM_CREDS), as libdbus does there. Then Hello, then the message;
 * the replies are read until the one to it, each call within a second.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#if defined(__FreeBSD__) || defined(__DragonFly__)
/* struct cmsgcred and SCM_CREDS are BSD's: hidden from strict POSIX programs */
#undef _POSIX_C_SOURCE
#endif

#include "WINGsP.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#define CALL_TIMEOUT_MS 1000
/*
 * As large as the bus lets a message be (the specification's 128 MiB). One
 * read larger than ours would be cut from the stream half read, and the
 * connection lost with it: a notification with its picture in it
 * (image-data) is megabytes.
 */
#define MAX_MESSAGE (1u << 27)

enum { METHOD_CALL = 1, METHOD_RETURN = 2, ERROR = 3, SIGNAL = 4 };
enum { F_PATH = 1, F_INTERFACE = 2, F_MEMBER = 3, F_ERROR_NAME = 4, F_REPLY_SERIAL = 5, F_DESTINATION = 6,
       F_SENDER = 7, F_SIGNATURE = 8, F_UNIX_FDS = 9 };
#define FLAG_NO_REPLY_EXPECTED 0x1
#define FLAG_ALLOW_INTERACTIVE_AUTHORIZATION 0x4

/* --- writing ------------------------------------------------------------------- */

typedef struct {
	unsigned char *data;
	size_t len, cap;
	Bool bad;
} Out;

static void put(Out *o, const void *p, size_t n)
{
	if (o->bad)
		return;
	if (o->len + n > o->cap) {
		size_t cap = o->cap ? o->cap : 256;

		while (cap < o->len + n)
			cap *= 2;
		if (cap > MAX_MESSAGE) {
			o->bad = True;
			return;
		}
		o->data = wrealloc(o->data, cap);
		o->cap = cap;
	}
	memcpy(o->data + o->len, p, n);
	o->len += n;
}

/* the body starts on 8 bytes from the message's start: one alignment for both */
static void pad(Out *o, size_t a)
{
	static const unsigned char zero[8];

	if (o->len % a)
		put(o, zero, a - o->len % a);
}

static void putU32(Out *o, uint32_t v)
{
	pad(o, 4);
	put(o, &v, 4);	/* the message says 'l': this machine's order is little endian (busOpen) */
}

static void putString(Out *o, const char *s)
{
	putU32(o, (uint32_t)strlen(s));
	put(o, s, strlen(s) + 1);
}

static void putSignature(Out *o, const char *s)
{
	unsigned char n = (unsigned char)strlen(s);

	put(o, &n, 1);
	put(o, s, strlen(s) + 1);
}

/* a header field: (code, variant of type t) */
static void field(Out *o, unsigned char code, char type, const char *value)
{
	char sig[2] = { type, 0 };

	pad(o, 8);
	put(o, &code, 1);
	putSignature(o, sig);
	if (type == 'g')
		putSignature(o, value);
	else
		putString(o, value);
}

/* the start of a message, its fields; the body follows (finish) */
static void begin(Out *o, unsigned char type, unsigned char flags, uint32_t serial, const char *dest,
		  const char *path, const char *iface, const char *member, const char *signature)
{
	unsigned char head[4] = { 'l', type, flags, 1 };
	uint32_t fieldsLen;

	memset(o, 0, sizeof(*o));
	put(o, head, 4);
	putU32(o, 0);	/* the body's length (finish) */
	putU32(o, serial);
	putU32(o, 0);	/* the fields' length, below */
	field(o, F_PATH, 'o', path);
	if (iface)
		field(o, F_INTERFACE, 's', iface);
	field(o, F_MEMBER, 's', member);
	if (dest)
		field(o, F_DESTINATION, 's', dest);
	if (signature && *signature)
		field(o, F_SIGNATURE, 'g', signature);
	fieldsLen = (uint32_t)(o->len - 16);
	if (!o->bad)
		memcpy(o->data + 12, &fieldsLen, 4);
	pad(o, 8);
}

static size_t bodyStart(const Out *o)
{
	uint32_t fieldsLen;

	memcpy(&fieldsLen, o->data + 12, 4);
	return 16 + ((fieldsLen + 7u) & ~7u);
}

static Bool finish(Out *o)
{
	uint32_t bodyLen;

	if (o->bad)
		return False;
	bodyLen = (uint32_t)(o->len - bodyStart(o));
	memcpy(o->data + 4, &bodyLen, 4);
	return True;
}

/* --- reading ------------------------------------------------------------------- */

typedef struct {
	const unsigned char *data;
	size_t len, pos;
	Bool big, bad;
} In;

static Bool need(In *in, size_t n)
{
	if (in->bad || in->pos + n > in->len) {
		in->bad = True;
		return False;
	}
	return True;
}

static void align(In *in, size_t a)
{
	size_t p = (in->pos + a - 1) / a * a;

	if (p > in->len)
		in->bad = True;
	else
		in->pos = p;
}

static uint32_t getU32(In *in)
{
	const unsigned char *b;

	align(in, 4);
	if (!need(in, 4))
		return 0;
	b = in->data + in->pos;
	in->pos += 4;
	return in->big ? (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3] :
			 (uint32_t)b[3] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0];
}

/* a string or object path: in place, NUL ended by the protocol */
static const char *getString(In *in)
{
	uint32_t n = getU32(in);
	const char *s;

	if (!need(in, (size_t)n + 1) || in->data[in->pos + n] != 0) {
		in->bad = True;
		return NULL;
	}
	s = (const char *)in->data + in->pos;
	in->pos += (size_t)n + 1;
	return s;
}

static const char *getSignature(In *in)
{
	size_t n;
	const char *s;

	if (!need(in, 1))
		return NULL;
	n = in->data[in->pos++];
	if (!need(in, n + 1) || in->data[in->pos + n] != 0) {
		in->bad = True;
		return NULL;
	}
	s = (const char *)in->data + in->pos;
	in->pos += n + 1;
	return s;
}

/* the end of the single complete type at sig */
static const char *typeEnd(const char *sig)
{
	int depth = 0;

	for (;;) {
		switch (*sig) {
		case 0:
			return sig;
		case 'a':	/* the type of its elements follows */
			sig++;
			continue;
		case '(':
		case '{':
			depth++;
			break;
		case ')':
		case '}':
			depth--;
			break;
		default:
			break;
		}
		sig++;
		if (depth <= 0)
			return sig;
	}
}

static size_t alignmentOf(char t)
{
	switch (t) {
	case 'y':
	case 'g':
	case 'v':
		return 1;
	case 'n':
	case 'q':
		return 2;
	case 'x':
	case 't':
	case 'd':
	case '(':
	case '{':
		return 8;
	default:
		return 4;
	}
}

/* past one value of the type at sig (a complete type), whatever it holds */
static void skipValue(In *in, const char *sig, int depth)
{
	if (in->bad || depth > 32) {
		in->bad = True;
		return;
	}
	switch (*sig) {
	case 'y':
		if (need(in, 1))
			in->pos++;
		break;
	case 'n':
	case 'q':
		align(in, 2);
		if (need(in, 2))
			in->pos += 2;
		break;
	case 'b':
	case 'i':
	case 'u':
	case 'h':
		(void)getU32(in);
		break;
	case 'x':
	case 't':
	case 'd':
		align(in, 8);
		if (need(in, 8))
			in->pos += 8;
		break;
	case 's':
	case 'o':
		(void)getString(in);
		break;
	case 'g':
		(void)getSignature(in);
		break;
	case 'v': {
		const char *inner = getSignature(in);

		if (inner && *inner && *typeEnd(inner) == 0)
			skipValue(in, inner, depth + 1);
		else
			in->bad = True;
		break;
	}
	case 'a': {
		uint32_t n = getU32(in);
		size_t end;

		align(in, alignmentOf(sig[1]));
		if (!need(in, n))
			break;
		end = in->pos + n;
		while (!in->bad && in->pos < end)
			skipValue(in, sig + 1, depth + 1);
		if (in->pos != end)
			in->bad = True;
		break;
	}
	case '(':
	case '{': {
		const char *t = sig + 1, *stop = typeEnd(sig) - 1;

		align(in, 8);
		while (!in->bad && t < stop) {
			skipValue(in, t, depth + 1);
			t = typeEnd(t);
		}
		break;
	}
	default:
		in->bad = True;
	}
}

/* --- the connection ------------------------------------------------------------ */

typedef struct {
	unsigned char *data;	/* the whole message */
	size_t len;
	unsigned char type, flags;
	Bool big;
	uint32_t serial, replySerial;
	const char *signature;	/* of the body, "" without one */
	size_t body;	/* where the body starts */
	const char *errorName;
	const char *path, *interface, *member, *sender;	/* NULL when not said */
	uint32_t unixFds;	/* the descriptors the message says it carries */
} Message;

/*
 * The descriptors that came with a message (SCM_RIGHTS), on a connection
 * that asked for them (NEGOTIATE_UNIX_FD): its 'h' values are their
 * indices. Those past MAX_FDS, or on a reading that wants none, closed.
 */
#define MAX_FDS 4

typedef struct {
	int fd[MAX_FDS];
	int count;
} Fds;

static void closeFds(Fds *fds)
{
	int i;

	for (i = 0; i < fds->count; i++)
		close(fds->fd[i]);
	fds->count = 0;
}

static void keepFds(struct msghdr *msg, Fds *got)
{
	struct cmsghdr *c;

	for (c = CMSG_FIRSTHDR(msg); c; c = CMSG_NXTHDR(msg, c)) {
		const unsigned char *p = CMSG_DATA(c);
		size_t n, i;

		if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
			continue;
		n = (c->cmsg_len - (size_t)(p - (const unsigned char *)c)) / sizeof(int);
		for (i = 0; i < n; i++) {
			int fd;

			memcpy(&fd, p + i * sizeof(int), sizeof(int));
			if (got && got->count < MAX_FDS) {
				/* not handed down to the programs started after */
				fcntl(fd, F_SETFD, FD_CLOEXEC);
				got->fd[got->count++] = fd;
			} else
				close(fd);
		}
	}
}

static Bool sendAll(int fd, const void *p, size_t n)
{
	const char *c = p;

	while (n > 0) {
		ssize_t w = send(fd, c, n, MSG_NOSIGNAL);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return False;
		c += w;
		n -= (size_t)w;
	}
	return True;
}

/* n bytes; the descriptors that come with them into got (NULL: closed) */
static Bool recvAll(int fd, void *p, size_t n, Fds *got)
{
	char *c = p;
	struct pollfd pfd = { fd, POLLIN, 0 };

	while (n > 0) {
		union {
			struct cmsghdr hdr;
			char buf[CMSG_SPACE(MAX_FDS * sizeof(int))];
		} cmsg;
		struct iovec iov;
		struct msghdr msg;
		ssize_t r;

		if (poll(&pfd, 1, CALL_TIMEOUT_MS) <= 0)
			return False;
		memset(&msg, 0, sizeof(msg));
		iov.iov_base = c;
		iov.iov_len = n;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cmsg.buf;
		msg.msg_controllen = sizeof(cmsg.buf);
		r = recvmsg(fd, &msg, 0);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return False;
		keepFds(&msg, got);
		c += r;
		n -= (size_t)r;
	}
	return True;
}

/* a line of the authentication */
static Bool readLine(int fd, char *buf, size_t size)
{
	size_t n = 0;

	while (n + 1 < size) {
		if (!recvAll(fd, buf + n, 1, NULL))
			return False;
		if (buf[n++] == '\n')
			break;
	}
	buf[n] = 0;
	return True;
}

/* the first byte, NUL; with the user's credentials where the system wants them sent */
static Bool sendCredentialsByte(int fd)
{
#if defined(SCM_CREDS) && (defined(__FreeBSD__) || defined(__DragonFly__))
	union {
		struct cmsghdr hdr;
		char buf[CMSG_SPACE(sizeof(struct cmsgcred))];
	} cmsg;
	struct iovec iov;
	struct msghdr msg;
	char nul = 0;

	memset(&cmsg, 0, sizeof(cmsg));
	memset(&msg, 0, sizeof(msg));
	iov.iov_base = &nul;
	iov.iov_len = 1;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = cmsg.buf;
	msg.msg_controllen = sizeof(cmsg.buf);
	cmsg.hdr.cmsg_len = CMSG_LEN(sizeof(struct cmsgcred));
	cmsg.hdr.cmsg_level = SOL_SOCKET;
	cmsg.hdr.cmsg_type = SCM_CREDS;	/* the kernel fills them in */
	while (sendmsg(fd, &msg, MSG_NOSIGNAL) < 0)
		if (errno != EINTR)
			return False;
	return True;
#else
	return sendAll(fd, "", 1);
#endif
}

/* the socket of the first unix: address of the list that connects */
static int connectAddress(const char *address)
{
	const char *p = address;

	while (p && *p) {
		const char *end = strchr(p, ';');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		char entry[512];

		if (len < sizeof(entry) && strncmp(p, "unix:", 5) == 0) {
			struct sockaddr_un addr;
			socklen_t alen;
			char *kv, *next, *path = NULL;
			Bool abstract = False;
			int fd;

			memcpy(entry, p + 5, len - 5);
			entry[len - 5] = 0;
			for (kv = entry; kv && *kv; kv = next) {
				next = strchr(kv, ',');
				if (next)
					*next++ = 0;
				if (strncmp(kv, "path=", 5) == 0)
					path = kv + 5;
				else if (strncmp(kv, "abstract=", 9) == 0) {
					path = kv + 9;
					abstract = True;
				}
			}
			if (path && strlen(path) + 2 <= sizeof(addr.sun_path)) {
				memset(&addr, 0, sizeof(addr));
				addr.sun_family = AF_UNIX;
				if (abstract) {
					memcpy(addr.sun_path + 1, path, strlen(path));
					alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(path));
				} else {
					memcpy(addr.sun_path, path, strlen(path));
					alen = (socklen_t)sizeof(addr);
				}
				/* not handed down to the programs started after: one of them would keep
				 * the connection, and the names it owns, after we closed it */
				fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
				if (fd >= 0 && connect(fd, (struct sockaddr *)&addr, alen) == 0)
					return fd;
				if (fd >= 0)
					close(fd);
			}
		}
		p = end ? end + 1 : NULL;
	}
	return -1;
}

static void freeMessage(Message *m)
{
	wfree(m->data);
	memset(m, 0, sizeof(*m));
}

/* the next message of the bus, its header read; its descriptors into got (NULL: closed) */
static Bool readMessageFds(int fd, Message *m, Fds *got)
{
	unsigned char fixed[16];
	uint32_t bodyLen, fieldsLen;
	size_t total;
	In in;

	memset(m, 0, sizeof(*m));
	if (!recvAll(fd, fixed, sizeof(fixed), got) || (fixed[0] != 'l' && fixed[0] != 'B'))
		return False;
	in.data = fixed;
	in.len = sizeof(fixed);
	in.pos = 4;
	in.big = fixed[0] == 'B';
	in.bad = False;
	bodyLen = getU32(&in);
	m->serial = getU32(&in);
	fieldsLen = getU32(&in);
	if (fieldsLen > MAX_MESSAGE || bodyLen > MAX_MESSAGE)
		return False;
	total = 16 + (((size_t)fieldsLen + 7u) & ~(size_t)7u) + bodyLen;
	m->data = wmalloc(total);
	memcpy(m->data, fixed, sizeof(fixed));
	if (!recvAll(fd, m->data + 16, total - 16, got)) {
		freeMessage(m);
		return False;
	}
	m->len = total;
	m->type = fixed[1];
	m->flags = fixed[2];
	m->big = in.big;
	m->signature = "";
	m->body = total - bodyLen;
	in.data = m->data;
	in.len = 16 + fieldsLen;
	in.pos = 16;
	while (!in.bad && in.pos < in.len) {
		unsigned char code;
		const char *sig;

		align(&in, 8);
		if (!need(&in, 1))
			break;
		code = in.data[in.pos++];
		sig = getSignature(&in);
		if (sig == NULL || *sig == 0 || *typeEnd(sig) != 0)
			break;
		if (code == F_REPLY_SERIAL && strcmp(sig, "u") == 0)
			m->replySerial = getU32(&in);
		else if (code == F_SIGNATURE && strcmp(sig, "g") == 0)
			m->signature = getSignature(&in);
		else if (code == F_ERROR_NAME && strcmp(sig, "s") == 0)
			m->errorName = getString(&in);
		else if (code == F_PATH && strcmp(sig, "o") == 0)
			m->path = getString(&in);
		else if (code == F_INTERFACE && strcmp(sig, "s") == 0)
			m->interface = getString(&in);
		else if (code == F_MEMBER && strcmp(sig, "s") == 0)
			m->member = getString(&in);
		else if (code == F_SENDER && strcmp(sig, "s") == 0)
			m->sender = getString(&in);
		else if (code == F_UNIX_FDS && strcmp(sig, "u") == 0)
			m->unixFds = getU32(&in);
		else
			skipValue(&in, sig, 0);
	}
	if (in.bad || m->signature == NULL) {
		freeMessage(m);
		return False;
	}
	return True;
}

static Bool readMessage(int fd, Message *m)
{
	return readMessageFds(fd, m, NULL);
}

/*
 * sent, then the reply to it (a return or an error): the signals in between
 * left; the reply's descriptors into got (NULL: closed), the others' closed
 */
static Bool exchangeFds(int fd, Out *o, uint32_t serial, Message *reply, Fds *got)
{
	if (!finish(o) || !sendAll(fd, o->data, o->len))
		return False;
	for (;;) {
		if (got)
			closeFds(got);
		if (!readMessageFds(fd, reply, got))
			return False;
		if ((reply->type == METHOD_RETURN || reply->type == ERROR) && reply->replySerial == serial)
			return True;
		freeMessage(reply);
	}
}

static Bool exchange(int fd, Out *o, uint32_t serial, Message *reply)
{
	return exchangeFds(fd, o, serial, reply, NULL);
}

/*
 * a connection to the bus, authenticated, said Hello to; -1 without one.
 * unixFds: descriptors passed in its messages too, -1 where the bus will not.
 */
static int busOpenWith(const char *address, Bool unixFds)
{
	const uint16_t probe = 1;
	char uid[32], auth[96], line[256];
	Out hello;
	Message reply;
	int fd, i, n;
	Bool ok;

	/* the messages are written in this machine's order and say little endian */
	if (*(const unsigned char *)&probe != 1 || address == NULL || *address == 0)
		return -1;
	fd = connectAddress(address);
	if (fd < 0)
		return -1;
	snprintf(uid, sizeof(uid), "%u", (unsigned)getuid());
	n = snprintf(auth, sizeof(auth), "AUTH EXTERNAL ");
	for (i = 0; uid[i] && n + 3 < (int)sizeof(auth); i++)
		n += snprintf(auth + n, sizeof(auth) - (size_t)n, "%02x", (unsigned char)uid[i]);
	snprintf(auth + n, sizeof(auth) - (size_t)n, "\r\n");
	ok = sendCredentialsByte(fd) && sendAll(fd, auth, strlen(auth)) && readLine(fd, line, sizeof(line)) &&
	     strncmp(line, "OK ", 3) == 0;
	if (ok && unixFds)
		ok = sendAll(fd, "NEGOTIATE_UNIX_FD\r\n", 19) && readLine(fd, line, sizeof(line)) &&
		     strncmp(line, "AGREE_UNIX_FD", 13) == 0;
	ok = ok && sendAll(fd, "BEGIN\r\n", 7);
	if (ok) {
		begin(&hello, METHOD_CALL, 0, 1, "org.freedesktop.DBus", "/org/freedesktop/DBus",
		      "org.freedesktop.DBus", "Hello", NULL);
		ok = exchange(fd, &hello, 1, &reply) && reply.type == METHOD_RETURN;
		wfree(hello.data);
		if (ok)
			freeMessage(&reply);
	}
	if (!ok) {
		close(fd);
		return -1;
	}
	return fd;
}

static int busOpen(const char *address)
{
	return busOpenWith(address, False);
}

/* the session bus: the environment's, else the user's bus of systemd (a login without it said) */
static const char *sessionBusAddress(void)
{
	static char address[1100];
	const char *env = getenv("DBUS_SESSION_BUS_ADDRESS"), *run = getenv("XDG_RUNTIME_DIR");
	char path[1024];

	if (env && *env)
		return env;
	if (run == NULL || *run == 0 || snprintf(path, sizeof(path), "%s/bus", run) >= (int)sizeof(path) ||
	    access(path, F_OK) != 0)
		return NULL;
	snprintf(address, sizeof(address), "unix:path=%s", path);
	return address;
}

static const char *systemBusAddress(void)
{
	const char *env = getenv("DBUS_SYSTEM_BUS_ADDRESS");

	return env && *env ? env : "unix:path=/var/run/dbus/system_bus_socket";
}

/* --- the session bus: a signal ------------------------------------------------- */

Bool WMEmitSessionSignal(const char *path, const char *interface, const char *member, const int *args, int nargs)
{
	char sig[16];
	Out o;
	int fd, i;
	Bool ok;

	if (nargs < 0 || nargs >= (int)sizeof(sig))
		return False;
	for (i = 0; i < nargs; i++)
		sig[i] = 'i';
	sig[nargs] = 0;
	fd = busOpen(sessionBusAddress());
	if (fd < 0)
		return False;
	begin(&o, SIGNAL, 0, 2, NULL, path, interface, member, sig);
	for (i = 0; i < nargs; i++) {
		int32_t v = args[i];

		putU32(&o, (uint32_t)v);
	}
	ok = finish(&o) && sendAll(fd, o.data, o.len);
	wfree(o.data);
	if (ok) {
		/* a call to the bus after it: its reply says the bus has taken the signal before we go */
		Message reply;

		begin(&o, METHOD_CALL, 0, 3, "org.freedesktop.DBus", "/org/freedesktop/DBus",
		      "org.freedesktop.DBus", "GetId", NULL);
		if (exchange(fd, &o, 3, &reply))
			freeMessage(&reply);
		wfree(o.data);
	}
	close(fd);
	return ok;
}

/* --- the system bus: the power profiles ---------------------------------------- */

/*
 * power-profiles-daemon's interface: org.freedesktop.UPower.PowerProfiles
 * (since 0.20), net.hadess.PowerProfiles before, the same properties under
 * both. Waymaker's wmpowerd, or another service of that interface;
 * started by the bus when asked, where it may be. Changing the profile is
 * the service's to allow (polkit): the user of the active session may.
 */
static const struct {
	const char *name, *path;
} profileServices[] = {
	{ "org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles" },
	{ "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles" },
};

static const char *const profileNames[WMPowerProfileCount] = { "performance", "balanced", "power-saver" };

const char *WMPowerProfileName(WMPowerProfile profile)
{
	return (int)profile >= 0 && profile < WMPowerProfileCount ? profileNames[profile] : NULL;
}

static int profileOf(const char *name)
{
	int k;

	for (k = 0; name && k < WMPowerProfileCount; k++)
		if (strcmp(name, profileNames[k]) == 0)
			return k;
	return -1;
}

/* Properties.Get of the service's property: the reply's variant, its type and where its value is */
static Bool getProperty(int fd, int service, uint32_t serial, const char *property, Message *reply, In *in,
			const char **type)
{
	Out o;
	Bool ok;

	begin(&o, METHOD_CALL, 0, serial, profileServices[service].name, profileServices[service].path,
	      "org.freedesktop.DBus.Properties", "Get", "ss");
	putString(&o, profileServices[service].name);
	putString(&o, property);
	ok = exchange(fd, &o, serial, reply);
	wfree(o.data);
	if (!ok)
		return False;
	if (reply->type != METHOD_RETURN || strcmp(reply->signature, "v") != 0) {
		freeMessage(reply);
		return False;
	}
	in->data = reply->data;
	in->len = reply->len;
	in->pos = reply->body;
	in->big = reply->big;
	in->bad = False;
	*type = getSignature(in);
	if (*type == NULL) {
		freeMessage(reply);
		return False;
	}
	return True;
}

/* ActiveProfile: a string */
static int readActive(int fd, int service, uint32_t serial)
{
	Message reply;
	In in;
	const char *type, *name;
	int k = -1;

	if (!getProperty(fd, service, serial, "ActiveProfile", &reply, &in, &type))
		return -1;
	if (strcmp(type, "s") == 0 && (name = getString(&in)) != NULL)
		k = profileOf(name);
	freeMessage(&reply);
	return k;
}

/* Profiles: aa{sv}, a dictionary for each, its "Profile" the name */
static unsigned readOffered(int fd, int service, uint32_t serial)
{
	Message reply;
	In in;
	const char *type;
	unsigned offered = 0;

	if (!getProperty(fd, service, serial, "Profiles", &reply, &in, &type))
		return 0;
	if (strcmp(type, "aa{sv}") == 0) {
		uint32_t n = getU32(&in);
		size_t end;

		align(&in, 4);	/* the inner arrays' */
		end = in.pos + n;
		while (!in.bad && in.pos < end) {
			uint32_t m = getU32(&in);
			size_t dictEnd;

			align(&in, 8);
			dictEnd = in.pos + m;
			while (!in.bad && in.pos < dictEnd) {
				const char *key, *vtype;

				align(&in, 8);
				key = getString(&in);
				vtype = getSignature(&in);
				if (key && vtype && strcmp(key, "Profile") == 0 && strcmp(vtype, "s") == 0) {
					int k = profileOf(getString(&in));

					if (k >= 0)
						offered |= 1u << k;
				} else if (vtype && *vtype && *typeEnd(vtype) == 0) {
					skipValue(&in, vtype, 0);
				} else {
					in.bad = True;
				}
			}
		}
	}
	freeMessage(&reply);
	return offered;
}

/* the service that answers on the system bus, its index; -1 none */
static int openProfiles(int *fd)
{
	size_t s;

	*fd = busOpen(systemBusAddress());
	if (*fd < 0)
		return -1;
	for (s = 0; s < sizeof(profileServices) / sizeof(profileServices[0]); s++)
		if (readActive(*fd, (int)s, 2 + (uint32_t)s) >= 0)
			return (int)s;
	close(*fd);
	*fd = -1;
	return -1;
}

Bool WMReadPowerProfiles(unsigned *offered, WMPowerProfile *active)
{
	int fd, service = openProfiles(&fd), k;

	if (service < 0)
		return False;
	k = readActive(fd, service, 10);
	if (offered)
		*offered = readOffered(fd, service, 11);
	close(fd);
	if (k < 0)
		return False;
	if (active)
		*active = (WMPowerProfile)k;
	if (offered)
		*offered |= 1u << k;	/* the one in use is offered, whatever the list says */
	return True;
}

Bool WMSetPowerProfile(WMPowerProfile profile)
{
	int fd, service;
	Out o;
	Message reply;
	Bool ok;

	if (WMPowerProfileName(profile) == NULL || (service = openProfiles(&fd)) < 0)
		return False;
	begin(&o, METHOD_CALL, FLAG_ALLOW_INTERACTIVE_AUTHORIZATION, 10, profileServices[service].name,
	      profileServices[service].path, "org.freedesktop.DBus.Properties", "Set", "ssv");
	putString(&o, profileServices[service].name);
	putString(&o, "ActiveProfile");
	putSignature(&o, "s");
	putString(&o, profileNames[profile]);
	ok = exchange(fd, &o, 10, &reply);
	wfree(o.data);
	if (ok) {
		ok = reply.type == METHOD_RETURN;
		freeMessage(&reply);
	}
	close(fd);
	return ok;
}

/* --- the system bus: a lock of logind ------------------------------------------- */

/*
 * logind's Inhibit (systemd's or elogind's, both org.freedesktop.login1):
 * the lock is a descriptor handed over with the reply, held while it is
 * open in any process; closing it lets the lock go. The connection is not
 * needed after.
 */
int WMInhibitLogind(const char *what, const char *who, const char *why, const char *mode)
{
	Fds got = { { 0 }, 0 };
	Message reply;
	Out o;
	In in;
	uint32_t index;
	int fd, lock = -1;
	Bool ok;

	if (what == NULL || who == NULL || why == NULL || mode == NULL)
		return -1;
	fd = busOpenWith(systemBusAddress(), True);
	if (fd < 0)
		return -1;
	begin(&o, METHOD_CALL, 0, 2, "org.freedesktop.login1", "/org/freedesktop/login1",
	      "org.freedesktop.login1.Manager", "Inhibit", "ssss");
	putString(&o, what);
	putString(&o, who);
	putString(&o, why);
	putString(&o, mode);
	ok = exchangeFds(fd, &o, 2, &reply, &got);
	wfree(o.data);
	close(fd);
	if (!ok) {
		closeFds(&got);
		return -1;
	}
	if (reply.type == METHOD_RETURN && strcmp(reply.signature, "h") == 0) {
		in.data = reply.data;
		in.len = reply.len;
		in.pos = reply.body;
		in.big = reply.big;
		in.bad = False;
		index = getU32(&in);
		if (!in.bad && index < reply.unixFds && index < (uint32_t)got.count) {
			lock = got.fd[index];
			got.fd[index] = got.fd[--got.count];
		}
	}
	freeMessage(&reply);
	closeFds(&got);
	return lock;
}

/* --- a service on the session bus ------------------------------------------------ */

/*
 * A program that serves calls (Waymaker's portal: the file chooser of the
 * browsers): a connection of its own, a name owned on it, the calls read
 * as they come (the connection's descriptor in the program's poll), each
 * answered. The arguments are read into property lists, the replies
 * written from them by a signature:
 *
 *   strings, object paths, signatures   string
 *   numbers                             string of the number ("42", "-1", "0.5")
 *   booleans                            "YES" or "NO"
 *   bytes (ay)                          data
 *   arrays, structures                  array
 *   dictionaries (a{..})                dictionary, its keys strings
 *   variants                            what they hold; written back: a string
 *                                       's', data 'ay', an array of strings 'as',
 *                                       a dictionary 'a{sv}'
 */

struct W_DBus {
	int fd;
	uint32_t serial;
	/*
	 * the calls that came while a reply of the bus was awaited, for
	 * WMDBusRead: the bus that started the service may hand it the call
	 * that started it before the reply to RequestName (dbus-broker does)
	 */
	Message *kept;
	int keptCount, keptCap;
	char *requestError;	/* why the last RequestName was turned down by the bus; NULL: none */
};

struct W_DBusMessage {
	Message m;
};

WMDBus *WMDBusOpenSession(void)
{
	WMDBus *bus;
	int fd = busOpen(sessionBusAddress());

	if (fd < 0)
		return NULL;
	bus = wmalloc(sizeof(*bus));
	bus->fd = fd;
	bus->serial = 1;	/* Hello was 1 */
	return bus;
}

/* the same on the system bus: a client of a system service that calls back (BlueZ's agents) */
WMDBus *WMDBusOpenSystem(void)
{
	WMDBus *bus;
	int fd = busOpen(systemBusAddress());

	if (fd < 0)
		return NULL;
	bus = wmalloc(sizeof(*bus));
	bus->fd = fd;
	bus->serial = 1;	/* Hello was 1 */
	return bus;
}

void WMDBusClose(WMDBus *bus)
{
	if (bus == NULL)
		return;
	close(bus->fd);
	for (int i = 0; i < bus->keptCount; i++)
		freeMessage(&bus->kept[i]);
	wfree(bus->kept);
	wfree(bus->requestError);
	wfree(bus);
}

int WMDBusFD(WMDBus *bus)
{
	return bus ? bus->fd : -1;
}

int WMDBusQueued(WMDBus *bus)
{
	return bus ? bus->keptCount : 0;
}

/* the name owned, not queued behind another owner: True when it is ours */
Bool WMDBusRequestName(WMDBus *bus, const char *name)
{
	Out o;
	Message reply;
	uint32_t serial, result = 0;
	Bool ok;

	if (bus == NULL || name == NULL)
		return False;
	wfree(bus->requestError);
	bus->requestError = NULL;
	serial = ++bus->serial;
	begin(&o, METHOD_CALL, 0, serial, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	      "RequestName", "su");
	putString(&o, name);
	putU32(&o, 4);	/* DBUS_NAME_FLAG_DO_NOT_QUEUE */
	ok = finish(&o) && sendAll(bus->fd, o.data, o.len);
	wfree(o.data);
	while (ok) {
		if (!readMessage(bus->fd, &reply))
			return False;
		if ((reply.type == METHOD_RETURN || reply.type == ERROR) && reply.replySerial == serial)
			break;
		if (reply.type != METHOD_CALL) {
			freeMessage(&reply);
			continue;
		}
		if (bus->keptCount == bus->keptCap) {
			bus->keptCap = bus->keptCap ? bus->keptCap * 2 : 4;
			bus->kept = wrealloc(bus->kept, sizeof(Message) * (size_t)bus->keptCap);
		}
		bus->kept[bus->keptCount++] = reply;
	}
	if (!ok)
		return False;
	if (reply.type == METHOD_RETURN && strcmp(reply.signature, "u") == 0) {
		In in = { reply.data, reply.len, reply.body, reply.big, False };

		result = getU32(&in);
	} else if (reply.type == ERROR) {
		bus->requestError = wstrdup(reply.errorName ? reply.errorName : "org.freedesktop.DBus.Error.Failed");
	}
	freeMessage(&reply);
	return result == 1 || result == 4;	/* the primary owner, or already it */
}

const char *WMDBusRequestNameError(WMDBus *bus)
{
	return bus ? bus->requestError : NULL;
}

WMDBusMessage *WMDBusRead(WMDBus *bus)
{
	WMDBusMessage *msg;

	if (bus == NULL)
		return NULL;
	msg = wmalloc(sizeof(*msg));
	if (bus->keptCount > 0) {
		msg->m = bus->kept[0];
		memmove(bus->kept, bus->kept + 1, sizeof(Message) * (size_t)--bus->keptCount);
		return msg;
	}
	/* the next message may be long in coming (an answer that waits for the user: an area
	 * dragged, a window clicked); once it starts, the rest of it within CALL_TIMEOUT_MS */
	for (;;) {
		struct pollfd pfd = { bus->fd, POLLIN, 0 };
		int n = poll(&pfd, 1, -1);

		if (n > 0)
			break;
		if (n < 0 && errno == EINTR)
			continue;
		wfree(msg);
		return NULL;
	}
	if (!readMessage(bus->fd, &msg->m)) {
		wfree(msg);
		return NULL;
	}
	return msg;
}

void WMDBusFreeMessage(WMDBusMessage *msg)
{
	if (msg == NULL)
		return;
	freeMessage(&msg->m);
	wfree(msg);
}

Bool WMDBusMessageIsCall(WMDBusMessage *msg)
{
	return msg && msg->m.type == METHOD_CALL;
}

const char *WMDBusMessagePath(WMDBusMessage *msg)
{
	return msg ? msg->m.path : NULL;
}

const char *WMDBusMessageInterface(WMDBusMessage *msg)
{
	return msg ? msg->m.interface : NULL;
}

const char *WMDBusMessageMember(WMDBusMessage *msg)
{
	return msg ? msg->m.member : NULL;
}

const char *WMDBusMessageSender(WMDBusMessage *msg)
{
	return msg ? msg->m.sender : NULL;
}

const char *WMDBusMessageSignature(WMDBusMessage *msg)
{
	return msg ? msg->m.signature : "";
}

Bool WMDBusMessageIsSignal(WMDBusMessage *msg)
{
	return msg && msg->m.type == SIGNAL;
}

/* a return or an error: the serial of the call it answers; 0 for the others */
unsigned WMDBusMessageReplySerial(WMDBusMessage *msg)
{
	return msg && (msg->m.type == METHOD_RETURN || msg->m.type == ERROR) ? msg->m.replySerial : 0;
}

Bool WMDBusMessageIsError(WMDBusMessage *msg)
{
	return msg && msg->m.type == ERROR;
}

const char *WMDBusMessageErrorName(WMDBusMessage *msg)
{
	return msg && msg->m.type == ERROR ? msg->m.errorName : NULL;
}

/* the caller lets the service ask the person before it answers (polkit's agent) */
Bool WMDBusMessageAllowsInteraction(WMDBusMessage *msg)
{
	return msg && (msg->m.flags & FLAG_ALLOW_INTERACTIVE_AUTHORIZATION) != 0;
}

static uint16_t getU16(In *in)
{
	const unsigned char *b;

	align(in, 2);
	if (!need(in, 2))
		return 0;
	b = in->data + in->pos;
	in->pos += 2;
	return in->big ? (uint16_t)(b[0] << 8 | b[1]) : (uint16_t)(b[1] << 8 | b[0]);
}

static uint64_t getU64(In *in)
{
	uint64_t v = 0;
	int i;

	align(in, 8);
	if (!need(in, 8))
		return 0;
	for (i = 0; i < 8; i++)
		v |= (uint64_t)in->data[in->pos + (in->big ? 7 - i : i)] << (8 * i);
	in->pos += 8;
	return v;
}

static WMPropList *numberString(const char *format, ...)
{
	char buf[64];
	va_list ap;

	va_start(ap, format);
	vsnprintf(buf, sizeof(buf), format, ap);
	va_end(ap);
	return WMCreatePLString(buf);
}

/* one value of the complete type at sig, as a property list; NULL when the message is bad */
static WMPropList *readValue(In *in, const char *sig, int depth)
{
	if (in->bad || depth > 32) {
		in->bad = True;
		return NULL;
	}
	switch (*sig) {
	case 'y':
		if (!need(in, 1))
			return NULL;
		return numberString("%u", in->data[in->pos++]);
	case 'b': {
		uint32_t v = getU32(in);

		return in->bad ? NULL : WMCreatePLString(v ? "YES" : "NO");
	}
	case 'n': {
		uint16_t v = getU16(in);

		return in->bad ? NULL : numberString("%d", (int)(int16_t)v);
	}
	case 'q': {
		uint16_t v = getU16(in);

		return in->bad ? NULL : numberString("%u", (unsigned)v);
	}
	case 'i':
	case 'h': {
		uint32_t v = getU32(in);

		return in->bad ? NULL : numberString("%ld", (long)(int32_t)v);
	}
	case 'u': {
		uint32_t v = getU32(in);

		return in->bad ? NULL : numberString("%lu", (unsigned long)v);
	}
	case 'x': {
		uint64_t v = getU64(in);

		return in->bad ? NULL : numberString("%lld", (long long)(int64_t)v);
	}
	case 't': {
		uint64_t v = getU64(in);

		return in->bad ? NULL : numberString("%llu", (unsigned long long)v);
	}
	case 'd': {
		uint64_t v = getU64(in);
		double d;

		memcpy(&d, &v, sizeof(d));
		return in->bad ? NULL : numberString("%g", d);
	}
	case 's':
	case 'o': {
		const char *s = getString(in);

		return s ? WMCreatePLString(s) : NULL;
	}
	case 'g': {
		const char *s = getSignature(in);

		return s ? WMCreatePLString(s) : NULL;
	}
	case 'v': {
		const char *inner = getSignature(in);

		if (inner == NULL || *inner == 0 || *typeEnd(inner) != 0) {
			in->bad = True;
			return NULL;
		}
		return readValue(in, inner, depth + 1);
	}
	case 'a': {
		uint32_t n = getU32(in);
		size_t end;
		WMPropList *list;

		align(in, alignmentOf(sig[1]));
		if (!need(in, n))
			return NULL;
		end = in->pos + n;
		if (sig[1] == 'y') {
			list = WMCreatePLDataWithBytes(in->data + in->pos, n);
			in->pos = end;
			return list;
		}
		list = sig[1] == '{' ? WMCreatePLDictionary(NULL, NULL) : WMCreatePLArray(NULL);
		while (!in->bad && in->pos < end) {
			if (sig[1] == '{') {
				WMPropList *key, *value = NULL;

				align(in, 8);
				key = readValue(in, sig + 2, depth + 1);
				if (key)
					value = readValue(in, typeEnd(sig + 2), depth + 1);
				if (key && value && WMIsPLString(key))
					WMPutInPLDictionary(list, key, value);
				if (key)
					WMReleasePropList(key);
				if (value)
					WMReleasePropList(value);
			} else {
				WMPropList *item = readValue(in, sig + 1, depth + 1);

				if (item) {
					WMAddToPLArray(list, item);
					WMReleasePropList(item);
				}
			}
		}
		if (in->bad || in->pos != end) {
			in->bad = True;
			WMReleasePropList(list);
			return NULL;
		}
		return list;
	}
	case '(': {
		const char *t = sig + 1, *stop = typeEnd(sig) - 1;
		WMPropList *list = WMCreatePLArray(NULL);

		align(in, 8);
		while (!in->bad && t < stop) {
			WMPropList *item = readValue(in, t, depth + 1);

			if (item) {
				WMAddToPLArray(list, item);
				WMReleasePropList(item);
			}
			t = typeEnd(t);
		}
		if (in->bad) {
			WMReleasePropList(list);
			return NULL;
		}
		return list;
	}
	default:
		in->bad = True;
		return NULL;
	}
}

WMPropList *WMDBusMessageArguments(WMDBusMessage *msg)
{
	WMPropList *args;
	const char *t;
	In in;

	if (msg == NULL)
		return NULL;
	in.data = msg->m.data;
	in.len = msg->m.len;
	in.pos = msg->m.body;
	in.big = msg->m.big;
	in.bad = False;
	args = WMCreatePLArray(NULL);
	for (t = msg->m.signature; *t && !in.bad; t = typeEnd(t)) {
		WMPropList *v = readValue(&in, t, 0);

		if (v == NULL)
			break;
		WMAddToPLArray(args, v);
		WMReleasePropList(v);
	}
	if (in.bad) {
		WMReleasePropList(args);
		return NULL;
	}
	return args;
}

/* a variant of a type said (WMDBusVariant): a dictionary of these two keys alone */
#define VARIANT_TYPE "WMDBusVariant.signature"
#define VARIANT_VALUE "WMDBusVariant.value"

WMPropList *WMDBusVariant(const char *signature, WMPropList *value)
{
	WMPropList *d, *k1 = WMCreatePLString(VARIANT_TYPE), *v1 = WMCreatePLString(signature);
	WMPropList *k2 = WMCreatePLString(VARIANT_VALUE);

	d = WMCreatePLDictionary(k1, v1, k2, value, NULL);
	WMReleasePropList(k1);
	WMReleasePropList(v1);
	WMReleasePropList(k2);
	return d;
}

static WMPropList *variantPart(WMPropList *v, const char *key)
{
	WMPropList *k, *r;

	if (v == NULL || !WMIsPLDictionary(v) || WMGetPropListItemCount(v) != 2)
		return NULL;
	k = WMCreatePLString(key);
	r = WMGetFromPLDictionary(v, k);
	WMReleasePropList(k);
	return r;
}

/* the signature of what a variant holds, from the property list */
static const char *variantSignature(WMPropList *v)
{
	WMPropList *typed = variantPart(v, VARIANT_TYPE);

	if (typed && WMIsPLString(typed) && *typeEnd(WMGetFromPLString(typed)) == 0 && *WMGetFromPLString(typed))
		return WMGetFromPLString(typed);
	if (v == NULL)
		return "s";
	if (WMIsPLData(v))
		return "ay";
	if (WMIsPLDictionary(v))
		return "a{sv}";
	if (WMIsPLArray(v))
		return "as";
	return "s";
}

static void putByte(Out *o, unsigned char b)
{
	put(o, &b, 1);
}

static void putU64(Out *o, uint64_t v)
{
	pad(o, 8);
	put(o, &v, 8);
}

static const char *plString(WMPropList *v)
{
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

/* one value of the complete type at sig, from a property list (see above) */
static void writeValue(Out *o, const char *sig, WMPropList *v, int depth)
{
	if (depth > 32) {
		o->bad = True;
		return;
	}
	switch (*sig) {
	case 'y':
		putByte(o, (unsigned char)strtoul(plString(v), NULL, 0));
		break;
	case 'b':
		putU32(o, strcasecmp(plString(v), "YES") == 0 || strcasecmp(plString(v), "true") == 0 ||
			  strcmp(plString(v), "1") == 0);
		break;
	case 'n':
	case 'q': {
		uint16_t n = (uint16_t)strtol(plString(v), NULL, 0);

		pad(o, 2);
		put(o, &n, 2);
		break;
	}
	case 'i':
	case 'h':
		putU32(o, (uint32_t)(int32_t)strtol(plString(v), NULL, 0));
		break;
	case 'u':
		putU32(o, (uint32_t)strtoul(plString(v), NULL, 0));
		break;
	case 'x':
		putU64(o, (uint64_t)strtoll(plString(v), NULL, 0));
		break;
	case 't':
		putU64(o, (uint64_t)strtoull(plString(v), NULL, 0));
		break;
	case 'd': {
		double d = strtod(plString(v), NULL);
		uint64_t bits;

		memcpy(&bits, &d, sizeof(bits));
		putU64(o, bits);
		break;
	}
	case 's':
	case 'o':
		putString(o, plString(v));
		break;
	case 'g':
		putSignature(o, plString(v));
		break;
	case 'v': {
		const char *inner = variantSignature(v);

		putSignature(o, inner);
		writeValue(o, inner, variantPart(v, VARIANT_TYPE) ? variantPart(v, VARIANT_VALUE) : v, depth + 1);
		break;
	}
	case 'a': {
		size_t lenAt, start;
		uint32_t n;

		putU32(o, 0);	/* the length, below */
		lenAt = o->len - 4;
		pad(o, alignmentOf(sig[1]));
		start = o->len;
		if (sig[1] == 'y') {
			if (v && WMIsPLData(v))
				put(o, WMGetPLDataBytes(v), (size_t)WMGetPLDataLength(v));
		} else if (sig[1] == '{') {
			WMPropList *keys = v && WMIsPLDictionary(v) ? WMGetPLDictionaryKeys(v) : NULL;
			int i, count = keys ? WMGetPropListItemCount(keys) : 0;

			for (i = 0; i < count; i++) {
				WMPropList *key = WMGetFromPLArray(keys, i);

				pad(o, 8);
				writeValue(o, sig + 2, key, depth + 1);
				writeValue(o, typeEnd(sig + 2), WMGetFromPLDictionary(v, key), depth + 1);
			}
			if (keys)
				WMReleasePropList(keys);
		} else if (v && WMIsPLArray(v)) {
			int i, count = WMGetPropListItemCount(v);

			for (i = 0; i < count; i++)
				writeValue(o, sig + 1, WMGetFromPLArray(v, i), depth + 1);
		}
		if (o->bad)
			break;
		n = (uint32_t)(o->len - start);
		memcpy(o->data + lenAt, &n, 4);
		break;
	}
	case '(': {
		const char *t = sig + 1, *stop = typeEnd(sig) - 1;
		int i = 0, count = v && WMIsPLArray(v) ? WMGetPropListItemCount(v) : 0;

		pad(o, 8);
		for (; t < stop; t = typeEnd(t), i++)
			writeValue(o, t, i < count ? WMGetFromPLArray(v, i) : NULL, depth + 1);
		break;
	}
	default:
		o->bad = True;
	}
}

/* the header of a reply (a return or an error) to a call */
static void beginReply(Out *o, WMDBus *bus, WMDBusMessage *call, unsigned char type, const char *error,
		       const char *signature)
{
	unsigned char head[4] = { 'l', type, 0, 1 };
	uint32_t fieldsLen;
	unsigned char code = F_REPLY_SERIAL;

	memset(o, 0, sizeof(*o));
	put(o, head, 4);
	putU32(o, 0);
	putU32(o, ++bus->serial);
	putU32(o, 0);
	pad(o, 8);
	put(o, &code, 1);
	putSignature(o, "u");
	putU32(o, call->m.serial);
	if (call->m.sender)
		field(o, F_DESTINATION, 's', call->m.sender);
	if (error)
		field(o, F_ERROR_NAME, 's', error);
	if (signature && *signature)
		field(o, F_SIGNATURE, 'g', signature);
	fieldsLen = (uint32_t)(o->len - 16);
	if (!o->bad)
		memcpy(o->data + 12, &fieldsLen, 4);
	pad(o, 8);
}

Bool WMDBusReply(WMDBus *bus, WMDBusMessage *call, const char *signature, WMPropList *args)
{
	const char *t;
	Out o;
	int i = 0, count = args && WMIsPLArray(args) ? WMGetPropListItemCount(args) : 0;
	Bool ok;

	if (bus == NULL || call == NULL || call->m.type != METHOD_CALL)
		return False;
	if (call->m.flags & FLAG_NO_REPLY_EXPECTED)
		return True;
	beginReply(&o, bus, call, METHOD_RETURN, NULL, signature);
	for (t = signature ? signature : ""; *t; t = typeEnd(t), i++)
		writeValue(&o, t, i < count ? WMGetFromPLArray(args, i) : NULL, 0);
	ok = finish(&o) && sendAll(bus->fd, o.data, o.len);
	wfree(o.data);
	return ok;
}

Bool WMDBusReplyError(WMDBus *bus, WMDBusMessage *call, const char *name, const char *text)
{
	Out o;
	Bool ok;

	if (bus == NULL || call == NULL || call->m.type != METHOD_CALL)
		return False;
	if (call->m.flags & FLAG_NO_REPLY_EXPECTED)
		return True;
	beginReply(&o, bus, call, ERROR, name, "s");
	putString(&o, text ? text : "");
	ok = finish(&o) && sendAll(bus->fd, o.data, o.len);
	wfree(o.data);
	return ok;
}

/*
 * A call of the service to another one (or to the bus: AddMatch), sent
 * without waiting: its reply comes later through WMDBusRead, its
 * WMDBusMessageReplySerial the serial returned here (0: not sent).
 */
static unsigned call(WMDBus *bus, unsigned char flags, const char *destination, const char *path,
		     const char *interface, const char *member, const char *signature, WMPropList *args)
{
	const char *t;
	Out o;
	uint32_t serial;
	int i = 0, count = args && WMIsPLArray(args) ? WMGetPropListItemCount(args) : 0;
	Bool ok;

	if (bus == NULL || path == NULL || member == NULL)
		return 0;
	serial = ++bus->serial;
	begin(&o, METHOD_CALL, flags, serial, destination, path, interface, member, signature);
	for (t = signature ? signature : ""; *t; t = typeEnd(t), i++)
		writeValue(&o, t, i < count ? WMGetFromPLArray(args, i) : NULL, 0);
	ok = finish(&o) && sendAll(bus->fd, o.data, o.len);
	wfree(o.data);
	return ok ? serial : 0;
}

unsigned WMDBusCall(WMDBus *bus, const char *destination, const char *path, const char *interface,
		    const char *member, const char *signature, WMPropList *args)
{
	return call(bus, 0, destination, path, interface, member, signature, args);
}

/* the service may ask the person (polkit: an administrator's password) before it answers */
unsigned WMDBusCallInteractive(WMDBus *bus, const char *destination, const char *path, const char *interface,
			       const char *member, const char *signature, WMPropList *args)
{
	return call(bus, FLAG_ALLOW_INTERACTIVE_AUTHORIZATION, destination, path, interface, member, signature, args);
}

/*
 * A signal of the service, from its own connection: the programs that
 * listen to the name it owns hear it as coming from that name.
 */
Bool WMDBusSignal(WMDBus *bus, const char *path, const char *interface, const char *member,
		  const char *signature, WMPropList *args)
{
	const char *t;
	Out o;
	int i = 0, count = args && WMIsPLArray(args) ? WMGetPropListItemCount(args) : 0;
	Bool ok;

	if (bus == NULL || path == NULL || interface == NULL || member == NULL)
		return False;
	begin(&o, SIGNAL, 0, ++bus->serial, NULL, path, interface, member, signature);
	for (t = signature ? signature : ""; *t; t = typeEnd(t), i++)
		writeValue(&o, t, i < count ? WMGetFromPLArray(args, i) : NULL, 0);
	ok = finish(&o) && sendAll(bus->fd, o.data, o.len);
	wfree(o.data);
	return ok;
}
