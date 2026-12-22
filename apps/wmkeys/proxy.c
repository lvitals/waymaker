/*
 * proxy.c -- a secret used for a command without being given to it
 *
 * A command an agent runs (or the agent itself) is given an address of
 * this computer's loopback, not a key: http://127.0.0.1:PORT/CODE. Each
 * request it sends there is read here, the header that holds the
 * secret put in (one of the same name it sent is dropped), and sent on
 * over TLS to the one address the person allowed; the answer is given
 * back as it came. CODE is random (128 bits), so another program of
 * this computer does not find the way in; it ends, with the secret it
 * holds, when the connection of the command that asked for it closes
 * (when the command ends).
 *
 * HTTP/1.1 (RFC 9112), a request at a time on each connection: its
 * body as long as said (Content-Length; chunks are refused, 411), the
 * answer given whole (a stream arrives at once), the connection then
 * closed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#define __BSD_VISIBLE 1	/* SOCK_CLOEXEC, INADDR_LOOPBACK: the BSDs hide them from POSIX programs */
#include "broker.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CODE_LEN 32		/* the code's hex letters */
#define MAX_HEAD ((size_t)64 << 10)
#define MAX_REQUEST_BODY ((size_t)32 << 20)
#define WRITE_SECONDS 30	/* for the command to take the answer */

typedef struct {
	void *owner;
	char code[CODE_LEN + 1];
	char *to;	/* the address, with no / at its end */
	char *header;	/* "Name: value\r\n", the secret in it */
	size_t nameLen;	/* its name's */
} Proxy;

typedef struct {
	int fd;
	WMHandlerID input;
	char *in;
	size_t have, size;
	size_t headLen;	/* 0: the head is not whole yet */
	size_t bodyLen;
	Bool continued;	/* 100 Continue said */
} Client;

static WMArray *proxies;
static int listener = -1;
static unsigned short port;

static void freeProxy(Proxy *p)
{
	wipe_string(p->header);
	wfree(p->to);
	wipe(p->code, sizeof(p->code));
	wfree(p);
}

static void freeClient(Client *c)
{
	if (c->input)
		WMDeleteInputHandler(c->input);
	close(c->fd);
	if (c->in) {
		wipe(c->in, c->size);
		wfree(c->in);
	}
	wfree(c);
}

static void writeAll(int fd, const void *p, size_t n)
{
	const char *at = p;

	while (n > 0) {
		ssize_t w = write(fd, at, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return;
		at += w;
		n -= (size_t)w;
	}
}

/* an answer of the proxy's own, the connection closed */
static void answerPlain(Client *c, int status, const char *text)
{
	char *out = wstrprintf("HTTP/1.1 %d \r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %lu\r\n"
			       "Connection: close\r\n\r\n%s\n", status, (unsigned long)strlen(text) + 1, text);

	writeAll(c->fd, out, strlen(out));
	wfree(out);
	freeClient(c);
}

/* a header line's name is it (case ignored) */
static Bool named(const char *line, const char *name, size_t len)
{
	return strncasecmp(line, name, len) == 0 && line[len] == ':';
}

/* the headers of a hop, never sent on (RFC 9110, 7.6.1), and those said here */
static Bool hopHeader(const char *line)
{
	static const char *const hop[] = { "Host", "Connection", "Keep-Alive", "Proxy-Connection", "Proxy-Authorization",
					   "TE", "Trailer", "Transfer-Encoding", "Upgrade", "Content-Length", "Expect" };
	size_t i;

	for (i = 0; i < sizeof(hop) / sizeof(hop[0]); i++)
		if (named(line, hop[i], strlen(hop[i])))
			return True;
	return False;
}

static void proxied(int status, const char *head, const char *body, size_t len, const char *why, void *data)
{
	Client *c = data;
	WMData *out;
	const char *line, *end;
	char first[64];

	if (status == 0) {
		answerPlain(c, 502, why ? why : _("No answer"));
		return;
	}
	out = WMCreateDataWithCapacity((unsigned)(1024 + strlen(head)));
	snprintf(first, sizeof(first), "HTTP/1.1 %d \r\n", status);
	WMAppendDataBytes(out, first, (unsigned)strlen(first));
	for (line = head; *line; line = end + 1) {
		if ((end = strstr(line, "\r\n")) == NULL)
			break;
		if (end > line && !hopHeader(line))
			WMAppendDataBytes(out, line, (unsigned)(end + 2 - line));
		end++;
	}
	snprintf(first, sizeof(first), "Content-Length: %lu\r\nConnection: close\r\n\r\n", (unsigned long)len);
	WMAppendDataBytes(out, first, (unsigned)strlen(first));
	writeAll(c->fd, WMDataBytes(out), WMGetDataLength(out));
	writeAll(c->fd, body, len);
	wipe((void *)WMDataBytes(out), WMGetDataLength(out));
	WMReleaseData(out);
	freeClient(c);
}

/* the proxy the request's path begins with, compared in a time that does not tell where they differ */
static Proxy *proxyOf(const char *target, const char **rest)
{
	int i;

	if (target[0] != '/' || strlen(target) < CODE_LEN + 1)
		return NULL;
	for (i = 0; proxies && i < (int)WMGetArrayItemCount(proxies); i++) {
		Proxy *p = WMGetFromArray(proxies, i);

		if (same_bytes(target + 1, p->code, CODE_LEN) &&
		    (target[CODE_LEN + 1] == 0 || target[CODE_LEN + 1] == '/' || target[CODE_LEN + 1] == '?')) {
			*rest = target + 1 + CODE_LEN;
			return p;
		}
	}
	return NULL;
}

/* the head whole and the body read: sent on */
static void forward(Client *c)
{
	char *head = c->in, *lineEnd = strstr(head, "\r\n"), *method, *target, *version, *url;
	const char *rest, *line, *end;
	WMData *headers;
	Proxy *p;
	char zero = 0;

	*lineEnd = 0;
	method = head;
	target = strchr(method, ' ');
	version = target ? strchr(target + 1, ' ') : NULL;
	if (target == NULL || version == NULL || strncmp(version + 1, "HTTP/1.", 7) != 0) {
		answerPlain(c, 400, _("Not an HTTP request"));
		return;
	}
	*target++ = 0;
	*version = 0;
	if ((p = proxyOf(target, &rest)) == NULL) {
		answerPlain(c, 404, _("No such address"));
		return;
	}
	url = wstrprintf("%s%s%s", p->to, *rest == '/' ? "" : "/", rest);
	headers = WMCreateDataWithCapacity(1024);
	for (line = lineEnd + 2; line < c->in + c->headLen - 2; line = end + 2) {
		end = strstr(line, "\r\n");
		if (!hopHeader(line) && !named(line, p->header, p->nameLen))
			WMAppendDataBytes(headers, line, (unsigned)(end + 2 - line));
	}
	WMAppendDataBytes(headers, p->header, (unsigned)strlen(p->header));
	WMAppendDataBytes(headers, &zero, 1);
	WMDeleteInputHandler(c->input);
	c->input = NULL;
	https_send(url, method, WMDataBytes(headers), c->in + c->headLen, c->bodyLen, proxied, c);
	wipe((void *)WMDataBytes(headers), WMGetDataLength(headers));
	WMReleaseData(headers);
	wfree(url);
}

/* the head read: its body's length, or why there is none to read */
static Bool headRead(Client *c)
{
	const char *line, *end, *head = c->in;
	Bool expect = False;

	for (line = strstr(head, "\r\n") + 2; line < head + c->headLen - 2; line = end + 2) {
		end = strstr(line, "\r\n");
		if (named(line, "Content-Length", 14)) {
			char *after;
			unsigned long long n = strtoull(line + 15, &after, 10);

			if (n > MAX_REQUEST_BODY) {
				answerPlain(c, 413, _("The request is too long"));
				return False;
			}
			c->bodyLen = (size_t)n;
		} else if (named(line, "Transfer-Encoding", 17)) {
			answerPlain(c, 411, _("A request's length is needed (Content-Length)"));
			return False;
		} else if (named(line, "Expect", 6) && strstr(line, "100-continue") && strstr(line, "100-continue") < end) {
			expect = True;
		}
	}
	if (expect && !c->continued) {
		writeAll(c->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);
		c->continued = True;
	}
	return True;
}

static void clientReadable(int fd, int mask, void *data)
{
	Client *c = data;
	ssize_t n;

	(void)mask;
	if (c->have + 4096 + 1 > c->size) {
		size_t bigger = c->size * 2;
		char *grown;

		if (bigger > MAX_HEAD + MAX_REQUEST_BODY + 4096) {
			answerPlain(c, 413, _("The request is too long"));
			return;
		}
		grown = wmalloc(bigger);
		memcpy(grown, c->in, c->have);
		wipe(c->in, c->size);
		wfree(c->in);
		c->in = grown;
		c->size = bigger;
	}
	n = read(fd, c->in + c->have, c->size - c->have - 1);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {
		freeClient(c);
		return;
	}
	c->have += (size_t)n;
	c->in[c->have] = 0;
	if (c->headLen == 0) {
		char *end = strstr(c->in, "\r\n\r\n");

		if (end == NULL) {
			if (c->have > MAX_HEAD)
				answerPlain(c, 431, _("The request's head is too long"));
			return;
		}
		c->headLen = (size_t)(end + 4 - c->in);
		if (!headRead(c))
			return;
	}
	if (c->have - c->headLen >= c->bodyLen)
		forward(c);
}

static void accepted(int fd, int mask, void *data)
{
	int s = accept(fd, NULL, NULL);
	struct timeval tv = { WRITE_SECONDS, 0 };
	Client *c;

	(void)mask;
	(void)data;
	if (s < 0)
		return;
	fcntl(s, F_SETFD, FD_CLOEXEC);
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	c = wmalloc(sizeof(Client));
	c->fd = s;
	c->size = 16384;
	c->in = wmalloc(c->size);
	c->input = WMAddInputHandler(s, WIReadMask, clientReadable, c);
}

/* the loopback's port, open once */
static Bool listening(void)
{
	struct sockaddr_in at;
	socklen_t len = sizeof(at);

	if (listener >= 0)
		return True;
	memset(&at, 0, sizeof(at));
	at.sin_family = AF_INET;
	at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (listener < 0 || bind(listener, (struct sockaddr *)&at, sizeof(at)) != 0 || listen(listener, 16) != 0 ||
	    getsockname(listener, (struct sockaddr *)&at, &len) != 0) {
		if (listener >= 0)
			close(listener);
		listener = -1;
		return False;
	}
	port = ntohs(at.sin_port);
	WMAddInputHandler(listener, WIReadMask, accepted, NULL);
	return True;
}

char *proxy_open(void *owner, const char *to, const char *header, char **why)
{
	Proxy *p;
	unsigned char code[CODE_LEN / 2];
	const char *colon = strchr(header, ':');
	int i;

	*why = NULL;
	if (!listening()) {
		*why = wstrdup(_("No port of this computer's loopback could be opened"));
		return NULL;
	}
	if (proxies == NULL)
		proxies = WMCreateArray(4);
	p = wmalloc(sizeof(Proxy));
	p->owner = owner;
	random_bytes(code, sizeof(code));
	for (i = 0; i < (int)sizeof(code); i++)
		snprintf(p->code + 2 * i, 3, "%02x", code[i]);
	wipe(code, sizeof(code));
	p->to = wstrdup(to);
	while (*p->to && p->to[strlen(p->to) - 1] == '/')
		p->to[strlen(p->to) - 1] = 0;
	p->header = wstrprintf("%s\r\n", header);
	p->nameLen = (size_t)(colon - header);
	WMAddToArray(proxies, p);
	return wstrprintf("http://127.0.0.1:%u/%s", (unsigned)port, p->code);
}

void proxy_close_all(void *owner)
{
	int i;

	for (i = proxies ? (int)WMGetArrayItemCount(proxies) - 1 : -1; i >= 0; i--) {
		Proxy *p = WMGetFromArray(proxies, i);

		if (p->owner == owner) {
			WMDeleteFromArray(proxies, i);
			freeProxy(p);
		}
	}
}
