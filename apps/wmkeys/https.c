/*
 * https.c -- the requests to the OAuth providers: HTTP/1.1 over TLS
 *
 * Each request is a thread of its own, so that the broker goes on
 * answering meanwhile: the host's addresses tried in turn
 * (getaddrinfo), TLS 1.2 at least (OpenSSL), the server's certificate
 * checked against those the system trusts and against the host's name,
 * the request written (Connection: close), the answer read until the
 * server closes or its body is whole (Content-Length, or chunks: RFC
 * 9112, 7.1). Each step waits at most a while; a body is at most
 * MAX_BODY. The answer is handed to the main loop through a pipe (its
 * input handler), where done is called; what came is wiped after.
 *
 * Only https: addresses are asked, but for http: to this computer's
 * loopback (127.0.0.1, ::1), as RFC 8252 has it for the redirections of
 * native programs (and the tests).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "broker.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <openssl/opensslv.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define CONNECT_MS 15000	/* for an address to answer */
#define READ_MS 30000		/* between two pieces of the answer */
#define MAX_BODY ((size_t)8 << 20)
#define USER_AGENT "wmkeys"

typedef struct {
	/* asked (the main loop's copies) */
	char *host, *port, *path, *request;
	size_t requestLen;
	Bool tls;
	HttpsDone *done;
	HttpsRawDone *rawDone;	/* https_send: the answer's header lines given too */
	void *data;
	/* answered (the thread's) */
	int status;
	char *head;	/* its header lines (https_send), after the status line */
	char *body;
	size_t len;
	const char *why;
} Job;

static SSL_CTX *ctx;
static int wake[2] = { -1, -1 };	/* the thread writes the job done, the main loop reads it */

void wipe(void *p, size_t n)
{
	if (p && n)
		OPENSSL_cleanse(p, n);
}

void wipe_string(char *s)
{
	if (s) {
		wipe(s, strlen(s));
		wfree(s);
	}
}

void random_bytes(unsigned char *out, size_t len)
{
	if (RAND_bytes(out, (int)len) != 1) {
		/* nothing to make secrets with: better to stop than to make weak ones */
		fprintf(stderr, "wmkeys-broker: no random bytes\n");
		abort();
	}
}

void sha256(const void *data, size_t len, unsigned char out[32])
{
	unsigned int n = 32;

	EVP_Digest(data, len, out, &n, EVP_sha256(), NULL);
}

Bool same_bytes(const void *a, const void *b, size_t len)
{
	return CRYPTO_memcmp(a, b, len) == 0;
}

char *url_encode(const char *s)
{
	static const char hexd[] = "0123456789ABCDEF";
	char *out = wmalloc(strlen(s) * 3 + 1), *o = out;

	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
		    c == '_' || c == '~') {
			*o++ = (char)c;
		} else {
			*o++ = '%';
			*o++ = hexd[c >> 4];
			*o++ = hexd[c & 15];
		}
	}
	*o = 0;
	return out;
}

/* --- the thread ------------------------------------------------------------------------ */

static int waitFor(int fd, short events, int ms)
{
	struct pollfd p = { fd, events, 0 };
	int r;

	while ((r = poll(&p, 1, ms)) < 0 && errno == EINTR)
		;
	return r;
}

static int connectTo(const char *host, const char *port)
{
	struct addrinfo hints, *all, *a;
	int fd = -1;

	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port, &hints, &all) != 0)
		return -1;
	for (a = all; a; a = a->ai_next) {
		int flags, err = 0;
		socklen_t errLen = sizeof(err);

		fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
		if (fd < 0)
			continue;
		flags = fcntl(fd, F_GETFL);
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		if (connect(fd, a->ai_addr, a->ai_addrlen) == 0 ||
		    (errno == EINPROGRESS && waitFor(fd, POLLOUT, CONNECT_MS) > 0 &&
		     getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &errLen) == 0 && err == 0)) {
			fcntl(fd, F_SETFL, flags);
			break;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(all);
	return fd;
}

typedef struct {
	int fd;
	SSL *ssl;
} Conn;

static Bool connWrite(Conn *c, const char *p, size_t n)
{
	while (n > 0) {
		long w;

		if (c->ssl) {
			int r = SSL_write(c->ssl, p, (int)n);

			w = r > 0 ? r : -1;
		} else {
			w = write(c->fd, p, n);
		}
		if (w <= 0)
			return False;
		p += w;
		n -= (size_t)w;
	}
	return True;
}

/* some bytes, 0 at the end, -1 on an error or a server that says nothing for too long */
static long connRead(Conn *c, char *p, size_t n)
{
	if (c->ssl && SSL_pending(c->ssl) > 0)
		return SSL_read(c->ssl, p, (int)n);
	if (waitFor(c->fd, POLLIN, READ_MS) <= 0)
		return -1;
	if (c->ssl) {
		int r = SSL_read(c->ssl, p, (int)n);

		if (r > 0)
			return r;
		return SSL_get_error(c->ssl, r) == SSL_ERROR_ZERO_RETURN ? 0 : -1;
	}
	return read(c->fd, p, n);
}

/* the body of chunks (RFC 9112, 7.1) put together in place: its length, (size_t)-1 when malformed */
static size_t unchunk(char *b, size_t len)
{
	size_t in = 0, out = 0;

	for (;;) {
		char *end;
		unsigned long size;

		if (in >= len)
			return (size_t)-1;
		size = strtoul(b + in, &end, 16);
		if (end == b + in)
			return (size_t)-1;
		while ((size_t)(end - b) < len && *end != '\n')
			end++;
		in = (size_t)(end - b) + 1;
		if (size == 0)
			return out;
		if (in + size > len)
			return (size_t)-1;
		memmove(b + out, b + in, size);
		out += size;
		in += size;
		if (in < len && b[in] == '\r')
			in++;
		if (in < len && b[in] == '\n')
			in++;
	}
}

static void run(Job *j)
{
	Conn c = { -1, NULL };
	char *all = NULL, *head;
	size_t have = 0, size = 0, headLen;
	Bool chunked = False;
	long contentLength = -1;

	if ((c.fd = connectTo(j->host, j->port)) < 0) {
		j->why = N_("The server could not be reached");
		return;
	}
	if (j->tls) {
		c.ssl = SSL_new(ctx);
		SSL_set_fd(c.ssl, c.fd);
		SSL_set_tlsext_host_name(c.ssl, j->host);
		/* the certificate checked against the name asked for (OpenSSL 4 names it so) */
#if OPENSSL_VERSION_MAJOR >= 4
		SSL_set1_dnsname(c.ssl, j->host);
#else
		SSL_set1_host(c.ssl, j->host);
#endif
		if (SSL_connect(c.ssl) != 1 || SSL_get_verify_result(c.ssl) != X509_V_OK) {
			j->why = N_("The server's certificate could not be trusted");
			goto out;
		}
	}
	if (!connWrite(&c, j->request, j->requestLen)) {
		j->why = N_("The request could not be sent");
		goto out;
	}
	for (;;) {
		long n;

		if (have + 4096 > size) {
			size_t bigger = size ? size * 2 : 16384;
			char *grown;

			if (bigger > MAX_BODY) {
				j->why = N_("The answer is too long");
				goto out;
			}
			grown = malloc(bigger);
			if (grown == NULL) {
				j->why = N_("Out of memory");
				goto out;
			}
			if (all) {
				memcpy(grown, all, have);
				wipe(all, size);
				free(all);
			}
			all = grown;
			size = bigger;
		}
		n = connRead(&c, all + have, size - have - 1);
		if (n < 0) {
			j->why = N_("The server stopped answering");
			goto out;
		}
		if (n == 0)
			break;
		have += (size_t)n;
		all[have] = 0;
		/* a body as long as said: whole, whether the server closes or not */
		if ((head = strstr(all, "\r\n\r\n")) != NULL && contentLength < 0 && !chunked) {
			const char *h = all;

			while ((h = strchr(h, '\n')) != NULL && h < head) {
				h++;
				if (strncasecmp(h, "Content-Length:", 15) == 0)
					contentLength = strtol(h + 15, NULL, 10);
				else if (strncasecmp(h, "Transfer-Encoding:", 18) == 0 && strstr(h, "chunked") &&
					 strstr(h, "chunked") < strchr(h, '\n'))
					chunked = True;
			}
		}
		if (head && contentLength >= 0 && have - (size_t)(head + 4 - all) >= (size_t)contentLength)
			break;
	}
	if (all == NULL || (head = strstr(all, "\r\n\r\n")) == NULL || strncmp(all, "HTTP/", 5) != 0) {
		j->why = N_("The server's answer is not HTTP");
		goto out;
	}
	j->status = atoi(strchr(all, ' ') ? strchr(all, ' ') + 1 : "0");
	headLen = (size_t)(head + 4 - all);
	if (j->rawDone) {
		const char *lines = strstr(all, "\r\n");

		j->head = lines && lines < head ? strndup(lines + 2, (size_t)(head + 2 - (lines + 2))) : strdup("");
	}
	j->len = have - headLen;
	if (contentLength >= 0 && (size_t)contentLength < j->len)
		j->len = (size_t)contentLength;
	j->body = malloc(j->len + 1);
	if (j->body == NULL) {
		j->status = 0;
		j->why = N_("Out of memory");
		goto out;
	}
	memcpy(j->body, all + headLen, j->len);
	j->body[j->len] = 0;
	if (chunked && (j->len = unchunk(j->body, j->len)) == (size_t)-1) {
		j->status = 0;
		j->len = 0;
		j->why = N_("The server's answer is malformed");
	} else {
		j->body[j->len] = 0;
	}
out:
	if (all) {
		wipe(all, size);
		free(all);
	}
	if (c.ssl) {
		SSL_shutdown(c.ssl);
		SSL_free(c.ssl);
	}
	if (c.fd >= 0)
		close(c.fd);
}

static void *thread(void *data)
{
	Job *j = data;

	run(j);
	while (write(wake[1], &j, sizeof(j)) < 0 && errno == EINTR)
		;
	return NULL;
}

/* --- the main loop ----------------------------------------------------------------------- */

static void freeJob(Job *j)
{
	wfree(j->host);
	wfree(j->port);
	wfree(j->path);
	if (j->request) {
		wipe(j->request, j->requestLen);
		wfree(j->request);
	}
	if (j->body) {
		wipe(j->body, j->len);
		free(j->body);
	}
	free(j->head);
	wfree(j);
}

static void jobDone(int fd, int mask, void *data)
{
	Job *j;

	(void)mask;
	(void)data;
	if (read(fd, &j, sizeof(j)) != (ssize_t)sizeof(j))
		return;
	if (j->rawDone)
		j->rawDone(j->status, j->head ? j->head : "", j->body ? j->body : "", j->len,
			   j->status ? NULL : _(j->why ? j->why : N_("No answer")), j->data);
	else
		j->done(j->status, j->body ? j->body : "", j->len, j->status ? NULL : _(j->why ? j->why : N_("No answer")),
			j->data);
	freeJob(j);
}

Bool https_init(void)
{
	if (ctx)
		return True;
	if (pipe(wake) < 0)
		return False;
	fcntl(wake[0], F_SETFD, FD_CLOEXEC);
	fcntl(wake[1], F_SETFD, FD_CLOEXEC);
	ctx = SSL_CTX_new(TLS_client_method());
	if (ctx == NULL)
		return False;
	SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
	SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
	SSL_CTX_set_default_verify_paths(ctx);
	WMAddInputHandler(wake[0], WIReadMask, jobDone, NULL);
	return True;
}

/* an address cut into its parts: False when it is not one to ask */
static Bool parseURL(Job *j, const char *url)
{
	const char *rest, *slash, *colon;
	char *hostPort;

	if (strncmp(url, "https://", 8) == 0) {
		j->tls = True;
		rest = url + 8;
	} else if (strncmp(url, "http://", 7) == 0) {
		rest = url + 7;
	} else {
		return False;
	}
	slash = strchr(rest, '/');
	hostPort = slash ? wstrndup(rest, (size_t)(slash - rest)) : wstrdup(rest);
	j->path = wstrdup(slash ? slash : "/");
	if (hostPort[0] == '[') {
		char *close = strchr(hostPort, ']');

		if (close == NULL) {
			wfree(hostPort);
			return False;
		}
		*close = 0;
		j->host = wstrdup(hostPort + 1);
		j->port = wstrdup(close[1] == ':' ? close + 2 : (j->tls ? "443" : "80"));
	} else if ((colon = strrchr(hostPort, ':')) != NULL) {
		j->host = wstrndup(hostPort, (size_t)(colon - hostPort));
		j->port = wstrdup(colon + 1);
	} else {
		j->host = wstrdup(hostPort);
		j->port = wstrdup(j->tls ? "443" : "80");
	}
	wfree(hostPort);
	/* in the clear only to this computer */
	if (!j->tls && strcmp(j->host, "127.0.0.1") != 0 && strcmp(j->host, "::1") != 0)
		return False;
	return *j->host != 0;
}

void https_request(const char *url, const char *form, const char *bearer, HttpsDone *done, void *data)
{
	Job *j = wmalloc(sizeof(Job));
	pthread_t t;
	pthread_attr_t attr;
	WMData *req;
	char line[512], zero = 0;

	j->done = done;
	j->data = data;
	if (!https_init() || !parseURL(j, url)) {
		done(0, "", 0, _("Not an address that is asked (https: only)"), data);
		freeJob(j);
		return;
	}
	req = WMCreateDataWithCapacity(1024);
	snprintf(line, sizeof(line), "%s ", form ? "POST" : "GET");
	WMAppendDataBytes(req, line, (unsigned)strlen(line));
	WMAppendDataBytes(req, j->path, (unsigned)strlen(j->path));
	snprintf(line, sizeof(line), " HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: application/json\r\n"
		 "Connection: close\r\n", j->host);
	WMAppendDataBytes(req, line, (unsigned)strlen(line));
	if (bearer) {
		WMAppendDataBytes(req, "Authorization: Bearer ", 22);
		WMAppendDataBytes(req, bearer, (unsigned)strlen(bearer));
		WMAppendDataBytes(req, "\r\n", 2);
	}
	if (form) {
		snprintf(line, sizeof(line), "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %lu\r\n\r\n",
			 (unsigned long)strlen(form));
		WMAppendDataBytes(req, line, (unsigned)strlen(line));
		WMAppendDataBytes(req, form, (unsigned)strlen(form));
	} else {
		WMAppendDataBytes(req, "\r\n", 2);
	}
	j->requestLen = WMGetDataLength(req);
	j->request = wmalloc(j->requestLen + 1);
	memcpy(j->request, WMDataBytes(req), j->requestLen);
	WMAppendDataBytes(req, &zero, 1);
	wipe((void *)WMDataBytes(req), WMGetDataLength(req));
	WMReleaseData(req);
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &attr, thread, j) != 0) {
		pthread_attr_destroy(&attr);
		done(0, "", 0, _("Out of memory"), data);
		freeJob(j);
		return;
	}
	pthread_attr_destroy(&attr);
}

void https_send(const char *url, const char *method, const char *headers, const char *body, size_t bodyLen,
		HttpsRawDone *done, void *data)
{
	Job *j = wmalloc(sizeof(Job));
	pthread_t t;
	pthread_attr_t attr;
	WMData *req;
	char line[512], zero = 0;

	j->rawDone = done;
	j->data = data;
	if (!https_init() || !parseURL(j, url)) {
		done(0, "", "", 0, _("Not an address that is asked (https: only)"), data);
		freeJob(j);
		return;
	}
	req = WMCreateDataWithCapacity((unsigned)(1024 + bodyLen));
	WMAppendDataBytes(req, method, (unsigned)strlen(method));
	WMAppendDataBytes(req, " ", 1);
	WMAppendDataBytes(req, j->path, (unsigned)strlen(j->path));
	snprintf(line, sizeof(line), " HTTP/1.1\r\nHost: %s\r\n", j->host);
	WMAppendDataBytes(req, line, (unsigned)strlen(line));
	if (headers)
		WMAppendDataBytes(req, headers, (unsigned)strlen(headers));
	snprintf(line, sizeof(line), "Content-Length: %lu\r\nConnection: close\r\n\r\n", (unsigned long)bodyLen);
	WMAppendDataBytes(req, line, (unsigned)strlen(line));
	if (bodyLen)
		WMAppendDataBytes(req, body, (unsigned)bodyLen);
	j->requestLen = WMGetDataLength(req);
	j->request = wmalloc(j->requestLen + 1);
	memcpy(j->request, WMDataBytes(req), j->requestLen);
	WMAppendDataBytes(req, &zero, 1);
	wipe((void *)WMDataBytes(req), WMGetDataLength(req));
	WMReleaseData(req);
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &attr, thread, j) != 0) {
		pthread_attr_destroy(&attr);
		done(0, "", "", 0, _("Out of memory"), data);
		freeJob(j);
		return;
	}
	pthread_attr_destroy(&attr);
}
