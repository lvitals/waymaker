/*
 * wlwire.c -- the Wayland wire protocol, client side
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wlwire.h"
#include "wutilP.h"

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

/*
 * CMSG_SPACE and CMSG_LEN are POSIX.1-2024; older systems hide them from
 * strict POSIX programs (the BSDs without __BSD_VISIBLE). The fallbacks use
 * the cmsg alignment every Unix uses: that of long.
 */
#define W_CMSG_ALIGN(n) (((n) + sizeof(long) - 1) & ~(sizeof(long) - 1))
#ifndef CMSG_SPACE
#define CMSG_SPACE(n) (W_CMSG_ALIGN(sizeof(struct cmsghdr)) + W_CMSG_ALIGN(n))
#endif
#ifndef CMSG_LEN
#define CMSG_LEN(n) (W_CMSG_ALIGN(sizeof(struct cmsghdr)) + (n))
#endif

#define BUF_SIZE 65536
#define MAX_FDS 28	/* per sendmsg, as libwayland */
#define FD_QUEUE 64
#define SERVER_ID_START 0xff000000u	/* ids of objects created by the compositor */

typedef struct {
	WLEventHandler *handler;
	void *data;
	unsigned char used;
} WLObject;

struct WLConnection {
	int fd;
	int error;
	char errorMessage[256];

	unsigned char out[BUF_SIZE];
	size_t outLen;
	int outFds[FD_QUEUE];
	int nOutFds;

	unsigned char in[BUF_SIZE];
	size_t inLen;
	int inFds[FD_QUEUE];
	int nInFds;

	WLObject *objects;	/* index = id */
	uint32_t nObjects;
	WLObject *serverObjects;	/* index = id - SERVER_ID_START */
	uint32_t nServerObjects;
	uint32_t *freeIds;
	int nFree, capFree;
	uint32_t syncDone;
};

static void setError(WLConnection *c, const char *msg)
{
	if (!c->error) {
		c->error = 1;
		wstrlcpy(c->errorMessage, msg, sizeof(c->errorMessage));
	}
}

int wl_conn_error(WLConnection *c)
{
	return c->error;
}

const char *wl_conn_error_message(WLConnection *c)
{
	return c->errorMessage;
}

int wl_conn_fd(WLConnection *c)
{
	return c->fd;
}

/* --- objects ---------------------------------------------------------- */

static void displayHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args);

/* the slot of an id, growing the right table */
static WLObject *slot(WLConnection *c, uint32_t id, int grow)
{
	WLObject **table = &c->objects;
	uint32_t *count = &c->nObjects, index = id;

	if (id >= SERVER_ID_START) {
		table = &c->serverObjects;
		count = &c->nServerObjects;
		index = id - SERVER_ID_START;
	}
	if (index >= *count) {
		uint32_t n = *count ? *count : 64;

		if (!grow)
			return NULL;
		while (n <= index)
			n *= 2;
		*table = wrealloc(*table, sizeof(WLObject) * n);
		memset(*table + *count, 0, sizeof(WLObject) * (n - *count));
		*count = n;
	}
	return *table + index;
}

uint32_t wl_conn_new_id(WLConnection *c, WLEventHandler *handler, void *data)
{
	uint32_t id;

	if (c->nFree > 0) {
		id = c->freeIds[--c->nFree];
	} else {
		/* client ids start at 2: 1 is wl_display */
		for (id = 2; id < c->nObjects && c->objects[id].used; id++)
			;
		if (id >= SERVER_ID_START) {
			setError(c, "out of object ids");
			return 0;
		}
	}
	{
		WLObject *o = slot(c, id, 1);

		o->handler = handler;
		o->data = data;
		o->used = 1;
	}
	return id;
}

void wl_conn_set_handler(WLConnection *c, uint32_t id, WLEventHandler *handler, void *data)
{
	WLObject *o = slot(c, id, 1);

	o->handler = handler;
	o->data = data;
	o->used = 1;
}

/* the id stays reserved until the server confirms with wl_display.delete_id */
void wl_conn_forget(WLConnection *c, uint32_t id)
{
	WLObject *o = slot(c, id, 0);

	if (o) {
		o->handler = NULL;
		o->data = NULL;
		/* server ids are never announced by delete_id */
		if (id >= SERVER_ID_START)
			o->used = 0;
	}
}

static void releaseId(WLConnection *c, uint32_t id)
{
	if (id < 2 || id >= c->nObjects || !c->objects[id].used)
		return;
	c->objects[id].used = 0;
	c->objects[id].handler = NULL;
	if (c->nFree == c->capFree) {
		c->capFree = c->capFree ? c->capFree * 2 : 32;
		c->freeIds = wrealloc(c->freeIds, sizeof(uint32_t) * (size_t)c->capFree);
	}
	c->freeIds[c->nFree++] = id;
}

/* --- connection -------------------------------------------------------- */

WLConnection *wl_conn_open(const char *name)
{
	struct sockaddr_un addr;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	WLConnection *c;
	int fd;

	if (name == NULL)
		name = getenv("WAYLAND_DISPLAY");
	if (name == NULL)
		name = "wayland-0";
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (name[0] == '/') {
		if (strlen(name) >= sizeof(addr.sun_path))
			return NULL;
		strcpy(addr.sun_path, name);
	} else {
		if (runtime == NULL || strlen(runtime) + strlen(name) + 2 > sizeof(addr.sun_path))
			return NULL;
		wstrlcpy(addr.sun_path, runtime, sizeof(addr.sun_path));
		wstrlcat(addr.sun_path, "/", sizeof(addr.sun_path));
		wstrlcat(addr.sun_path, name, sizeof(addr.sun_path));
	}
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return NULL;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return NULL;
	}
	c = wmalloc(sizeof(WLConnection));
	c->fd = fd;
	wl_conn_set_handler(c, 1, displayHandler, c);
	return c;
}

void wl_conn_close(WLConnection *c)
{
	int i;

	if (c == NULL)
		return;
	for (i = 0; i < c->nOutFds; i++)
		close(c->outFds[i]);
	for (i = 0; i < c->nInFds; i++)
		close(c->inFds[i]);
	close(c->fd);
	wfree(c->objects);
	wfree(c->serverObjects);
	wfree(c->freeIds);
	wfree(c);
}

/* --- sending ----------------------------------------------------------- */

int wl_conn_flush(WLConnection *c)
{
	size_t sent = 0;

	while (sent < c->outLen || c->nOutFds > 0) {
		struct msghdr msg;
		struct iovec iov;
		union {
			char buf[CMSG_SPACE(sizeof(int) * MAX_FDS)];
			struct cmsghdr align;
		} cbuf;
		int nfds = c->nOutFds > MAX_FDS ? MAX_FDS : c->nOutFds, i;
		ssize_t n;

		memset(&msg, 0, sizeof(msg));
		iov.iov_base = c->out + sent;
		iov.iov_len = c->outLen - sent;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		if (nfds > 0) {
			struct cmsghdr *cmsg;

			msg.msg_control = cbuf.buf;
			msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfds);
			cmsg = CMSG_FIRSTHDR(&msg);
			cmsg->cmsg_level = SOL_SOCKET;
			cmsg->cmsg_type = SCM_RIGHTS;
			cmsg->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfds);
			memcpy(CMSG_DATA(cmsg), c->outFds, sizeof(int) * (size_t)nfds);
		}
		do {
			n = sendmsg(c->fd, &msg, 0);
		} while (n < 0 && errno == EINTR);
		if (n < 0) {
			if (errno == EAGAIN) {
				struct pollfd pfd;

				pfd.fd = c->fd;
				pfd.events = POLLOUT;
				poll(&pfd, 1, -1);
				continue;
			}
			setError(c, strerror(errno));
			return -1;
		}
		for (i = 0; i < nfds; i++)
			close(c->outFds[i]);
		memmove(c->outFds, c->outFds + nfds, sizeof(int) * (size_t)(c->nOutFds - nfds));
		c->nOutFds -= nfds;
		sent += (size_t)n;
	}
	c->outLen = 0;
	return 0;
}

static void put32(WLConnection *c, uint32_t v)
{
	memcpy(c->out + c->outLen, &v, 4);
	c->outLen += 4;
}

void wl_conn_send(WLConnection *c, uint32_t id, unsigned opcode, const char *fmt, ...)
{
	va_list ap;
	size_t start, size = 8;
	const char *f;

	if (c->error)
		return;
	/* first pass: size */
	va_start(ap, fmt);
	for (f = fmt; *f; f++) {
		switch (*f) {
		case 's': {
			const char *s = va_arg(ap, const char *);

			size += 4 + (s ? (strlen(s) + 1 + 3) / 4 * 4 : 0);
			break;
		}
		case 'a': {
			(void)va_arg(ap, const void *);
			size += 4 + (va_arg(ap, size_t) + 3) / 4 * 4;
			break;
		}
		case 'h':
			(void)va_arg(ap, int);
			break;
		default:
			(void)va_arg(ap, uint32_t);
			size += 4;
			break;
		}
	}
	va_end(ap);

	if (size > BUF_SIZE / 2) {
		setError(c, "request too large");
		return;
	}
	if (c->outLen + size > BUF_SIZE || c->nOutFds >= FD_QUEUE - 4)
		wl_conn_flush(c);

	start = c->outLen;
	put32(c, id);
	put32(c, (uint32_t)(size << 16) | (opcode & 0xffff));
	va_start(ap, fmt);
	for (f = fmt; *f; f++) {
		switch (*f) {
		case 's': {
			const char *s = va_arg(ap, const char *);

			if (s == NULL) {
				put32(c, 0);
			} else {
				size_t len = strlen(s) + 1;

				put32(c, (uint32_t)len);
				memcpy(c->out + c->outLen, s, len);
				memset(c->out + c->outLen + len, 0, (len + 3) / 4 * 4 - len);
				c->outLen += (len + 3) / 4 * 4;
			}
			break;
		}
		case 'a': {
			const void *data = va_arg(ap, const void *);
			size_t len = va_arg(ap, size_t);

			put32(c, (uint32_t)len);
			if (len)
				memcpy(c->out + c->outLen, data, len);
			memset(c->out + c->outLen + len, 0, (len + 3) / 4 * 4 - len);
			c->outLen += (len + 3) / 4 * 4;
			break;
		}
		case 'h': {
			int fd = va_arg(ap, int);

			/* the fd is sent with this message; a dup keeps ours */
			c->outFds[c->nOutFds++] = dup(fd);
			break;
		}
		default:
			put32(c, va_arg(ap, uint32_t));
			break;
		}
	}
	va_end(ap);
	(void)start;
}

/* --- receiving --------------------------------------------------------- */

uint32_t wl_arg_uint(WLArgs *a)
{
	if (a->p >= a->end) {
		a->error = 1;
		return 0;
	}
	return *a->p++;
}

int32_t wl_arg_int(WLArgs *a)
{
	return (int32_t)wl_arg_uint(a);
}

double wl_arg_fixed(WLArgs *a)
{
	return (double)wl_arg_int(a) / 256.0;
}

const char *wl_arg_string(WLArgs *a)
{
	uint32_t len = wl_arg_uint(a);
	const char *s;

	if (len == 0)
		return NULL;
	if ((size_t)(a->end - a->p) * 4 < len) {
		a->error = 1;
		return NULL;
	}
	s = (const char *)a->p;
	a->p += (len + 3) / 4;
	return s;
}

const void *wl_arg_array(WLArgs *a, size_t *size)
{
	uint32_t len = wl_arg_uint(a);
	const void *data = a->p;

	if ((size_t)(a->end - a->p) * 4 < len) {
		a->error = 1;
		*size = 0;
		return NULL;
	}
	a->p += (len + 3) / 4;
	*size = len;
	return data;
}

int wl_arg_fd(WLArgs *a)
{
	WLConnection *c = a->conn;
	int fd;

	if (c->nInFds == 0) {
		a->error = 1;
		return -1;
	}
	fd = c->inFds[0];
	memmove(c->inFds, c->inFds + 1, sizeof(int) * (size_t)(c->nInFds - 1));
	c->nInFds--;
	return fd;
}

static void displayHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WLConnection *c = data;

	(void)id;
	if (opcode == 0) {	/* error(object, code, message) */
		uint32_t object = wl_arg_uint(args), code = wl_arg_uint(args);
		const char *msg = wl_arg_string(args);
		char buf[256];

		snprintf(buf, sizeof(buf), "protocol error on object %u, code %u: %s", object, code,
			 msg ? msg : "");
		setError(c, buf);
		werror("wayland: %s", buf);
	} else if (opcode == 1) {	/* delete_id */
		releaseId(c, wl_arg_uint(args));
	}
}

static int readSocket(WLConnection *c)
{
	struct msghdr msg;
	struct iovec iov;
	union {
		char buf[CMSG_SPACE(sizeof(int) * MAX_FDS)];
		struct cmsghdr align;
	} cbuf;
	struct cmsghdr *cmsg;
	ssize_t n;

	if (c->inLen >= BUF_SIZE) {
		setError(c, "input buffer full");
		return -1;
	}
	memset(&msg, 0, sizeof(msg));
	iov.iov_base = c->in + c->inLen;
	iov.iov_len = BUF_SIZE - c->inLen;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = cbuf.buf;
	msg.msg_controllen = sizeof(cbuf.buf);
	do {
		n = recvmsg(c->fd, &msg, 0);
	} while (n < 0 && errno == EINTR);
	if (n == 0) {
		setError(c, "the compositor closed the connection");
		return -1;
	}
	if (n < 0) {
		if (errno == EAGAIN)
			return 0;
		setError(c, strerror(errno));
		return -1;
	}
	for (cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
		if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
			size_t count = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int), i;
			int *fds = (int *)(void *)CMSG_DATA(cmsg);

			for (i = 0; i < count; i++) {
				fcntl(fds[i], F_SETFD, FD_CLOEXEC);
				if (c->nInFds < FD_QUEUE)
					c->inFds[c->nInFds++] = fds[i];
				else
					close(fds[i]);
			}
		}
	}
	c->inLen += (size_t)n;
	return (int)n;
}

/*
 * Each message leaves the buffer before its handler runs: a handler may run
 * a nested event loop (a modal panel opened by a click) that reads and
 * dispatches from the same buffer, so no position into it survives a call.
 */
static int dispatchBuffered(WLConnection *c)
{
	int count = 0;

	while (c->inLen >= 8) {
		uint32_t header[2], size;
		uint32_t words[BUF_SIZE / 4];
		WLArgs args;

		memcpy(header, c->in, 8);
		size = header[1] >> 16;
		if (size < 8 || size % 4) {
			setError(c, "malformed message");
			return -1;
		}
		if (c->inLen < size)
			break;
		memcpy(words, c->in + 8, size - 8);
		memmove(c->in, c->in + size, c->inLen - size);
		c->inLen -= size;
		args.p = words;
		args.end = words + (size - 8) / 4;
		args.conn = c;
		args.error = 0;
		{
			WLObject *o = slot(c, header[0], 0);

			if (o && o->handler)
				o->handler(o->data, header[0], header[1] & 0xffff, &args);
		}
		count++;
		if (c->error)
			break;
	}
	return count;
}

int wl_conn_dispatch(WLConnection *c, int block)
{
	int n;

	if (c->error)
		return -1;
	wl_conn_flush(c);
	if (!block) {
		struct pollfd pfd;

		pfd.fd = c->fd;
		pfd.events = POLLIN;
		pfd.revents = 0;
		if (poll(&pfd, 1, 0) <= 0)
			return dispatchBuffered(c);
	}
	if (readSocket(c) < 0)
		return -1;
	n = dispatchBuffered(c);
	return c->error ? -1 : n;
}

int wl_conn_event_waiting(WLConnection *c, uint32_t id, unsigned opcode)
{
	struct pollfd pfd;
	size_t at = 0;

	if (c->error)
		return 0;
	pfd.fd = c->fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	if (c->inLen < BUF_SIZE && poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN))
		readSocket(c);
	while (at + 8 <= c->inLen) {
		uint32_t header[2], size;

		memcpy(header, c->in + at, 8);
		size = header[1] >> 16;
		if (size < 8 || size % 4 || at + size > c->inLen)
			break;
		if (header[0] == id && (header[1] & 0xffff) == opcode)
			return 1;
		at += size;
	}
	return 0;
}

static void syncHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WLConnection *c = data;

	(void)opcode;
	(void)args;
	c->syncDone = id;
}

int wl_conn_roundtrip(WLConnection *c)
{
	uint32_t cb = wl_conn_new_id(c, syncHandler, c);

	c->syncDone = 0;
	wl_conn_send(c, 1, 0, "n", cb);	/* wl_display.sync */
	while (c->syncDone != cb) {
		if (wl_conn_dispatch(c, 1) < 0)
			return -1;
	}
	return 0;
}
