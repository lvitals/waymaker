/*
 * fetch.c -- the bytes a URL points to: files, and HTTP/1.1 (fetch.h)
 *
 * A request is one connection (Connection: close): the address of the
 * host (getaddrinfo) tried in turn, the request written, the answer read
 * until the server closes or its body is whole. Each step waits at most
 * a while (CONNECT_SECONDS, READ_SECONDS); a body is at most MAX_BODY
 * bytes. The body comes framed by Content-Length, by chunks or by the
 * end of the connection (RFC 9112, 6.3), and coded by Content-Encoding:
 * gzip (RFC 1952), deflate (RFC 1950; raw deflate too, as some servers
 * send it) or br (RFC 7932), decoded with libwings' inflate and Brotli
 * decoder (WINGs/WCompress.h).
 * Redirections (301, 302, 303, 307, 308) are followed, at most
 * MAX_REDIRECTS, their Location resolved by Sextant (SXResolveURL).
 *
 * What is read and written goes through a connection (Connection): a
 * socket, and for https: TLS over it (OpenSSL: TLS 1.2 at least, the
 * server's certificate checked against the certificates the system
 * trusts, as OpenSSL was built to find them, and against the host
 * name or address asked for). FetchURL may be called from any thread:
 * its state is its own but for the TLS context, made once.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "fetch.h"

#include <Sextant/SXDOM.h>
#include <WINGs/WCompress.h>
#include <WINGs/WUtil.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CONNECT_SECONDS 15	/* for an address to answer */
#define READ_SECONDS 30		/* between two pieces of the answer */
#define MAX_HEAD 65536		/* the status line and the header fields */
#define MAX_BODY ((size_t)64 << 20)
#define MAX_REDIRECTS 20	/* as the Fetch Standard (4.4) allows */
#define USER_AGENT "wmbrowser"
/* the connections kept open for the next request to their server (RFC 9112, 9.3), of all servers at most */
#define IDLE_MAX 32
#define IDLE_SECONDS 10		/* kept no longer: servers close theirs after a few seconds */

/* ------------------------------------------------------------------ */
/* Bytes that grow                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned char *bytes;
	size_t size, capacity;
} Buffer;

static int grow(Buffer *b, size_t more)
{
	if (b->size + more <= b->capacity)
		return 1;
	if (more > MAX_BODY + MAX_HEAD || b->size > MAX_BODY + MAX_HEAD - more)
		return 0;
	size_t capacity = b->capacity ? b->capacity : 16384;
	while (capacity < b->size + more)
		capacity *= 2;
	unsigned char *bytes = realloc(b->bytes, capacity + 1);	/* one more: a NUL after the text */
	if (bytes == NULL)
		return 0;
	b->bytes = bytes;
	b->capacity = capacity;
	return 1;
}

static int append(Buffer *b, const void *data, size_t n)
{
	if (!grow(b, n))
		return 0;
	memcpy(b->bytes + b->size, data, n);
	b->size += n;
	return 1;
}

/* ------------------------------------------------------------------ */
/* Files                                                              */
/* ------------------------------------------------------------------ */

static unsigned char *readFile(const char *url, size_t *size, const char **error)
{
	char *path = wpathfromfileuri(url);
	Buffer b = { 0 };
	unsigned char chunk[65536];
	FILE *file;
	size_t n;

	if (path == NULL) {
		*error = "not a file: URL of this computer";
		return NULL;
	}
	file = fopen(path, "rb");
	wfree(path);
	if (file == NULL) {
		*error = strerror(errno);
		return NULL;
	}
	while ((n = fread(chunk, 1, sizeof(chunk), file)) > 0)
		if (!append(&b, chunk, n)) {
			fclose(file);
			free(b.bytes);
			*error = "the file is too large";
			return NULL;
		}
	if (ferror(file) || !grow(&b, 1)) {	/* an empty file is no failure: a buffer all the same */
		fclose(file);
		free(b.bytes);
		*error = "the file cannot be read";
		return NULL;
	}
	fclose(file);
	*size = b.size;
	return b.bytes;
}

/* ------------------------------------------------------------------ */
/* Connections                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	int fd;
	SSL *ssl;		/* NULL: plain HTTP */
} Connection;

/* waits for fd to be ready for events, at most seconds: 1 ready, 0 not in time, -1 an error */
static int await(int fd, short events, int seconds)
{
	struct pollfd p = { fd, events, 0 };
	int r;

	do
		r = poll(&p, 1, seconds * 1000);
	while (r < 0 && errno == EINTR);
	return r < 0 ? -1 : r;
}

/* a socket connected to host:port, tried address by address; -1 when none answers */
static int connectTo(const char *host, const char *port, const char **error)
{
	struct addrinfo hints = { 0 }, *list, *a;
	int fd = -1, r;

	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	r = getaddrinfo(host, port, &hints, &list);
	if (r != 0) {
		*error = gai_strerror(r);
		return -1;
	}
	*error = "the server does not answer";
	for (a = list; a; a = a->ai_next) {
		int failure = 0;
		socklen_t length = sizeof(failure);

		fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
		if (fd < 0)
			continue;
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
		if (connect(fd, a->ai_addr, a->ai_addrlen) == 0
		    || (errno == EINPROGRESS && await(fd, POLLOUT, CONNECT_SECONDS) > 0
			&& getsockopt(fd, SOL_SOCKET, SO_ERROR, &failure, &length) == 0 && failure == 0))
			break;
		if (failure)
			*error = strerror(failure);
		close(fd);
		fd = -1;
	}
	freeaddrinfo(list);
	return fd;
}

/* the one context of every TLS connection: what is trusted, what is offered; made once, by the first thread */
static SSL_CTX *context;
static pthread_once_t contextOnce = PTHREAD_ONCE_INIT;

static void makeContext(void)
{
	static const unsigned char alpn[] = "\x08http/1.1";

	context = SSL_CTX_new(TLS_client_method());
	if (context == NULL)
		return;
	SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION);
	SSL_CTX_set_verify(context, SSL_VERIFY_PEER, NULL);
	/* the system's certificates, where OpenSSL was built to find them (SSL_CERT_FILE, SSL_CERT_DIR over it) */
	if (SSL_CTX_set_default_verify_paths(context) != 1 || SSL_CTX_set_alpn_protos(context, alpn, sizeof(alpn) - 1) != 0) {
		SSL_CTX_free(context);
		context = NULL;
		return;
	}
	/*
	 * A server that closes without TLS's close_notify is no error: the end
	 * of a body framed by its length or by chunks is checked by HTTP.
	 */
	SSL_CTX_set_options(context, SSL_OP_IGNORE_UNEXPECTED_EOF);
}

static SSL_CTX *tlsContext(void)
{
	pthread_once(&contextOnce, makeContext);
	return context;
}

/* waits for what an OpenSSL call that could not go on wants: 1 ready, 0 not in time or another error */
static int awaitTLS(Connection *c, int result)
{
	switch (SSL_get_error(c->ssl, result)) {
	case SSL_ERROR_WANT_READ:
		return await(c->fd, POLLIN, READ_SECONDS) > 0;
	case SSL_ERROR_WANT_WRITE:
		return await(c->fd, POLLOUT, READ_SECONDS) > 0;
	default:
		return 0;
	}
}

/* the name the server's certificate must hold: OpenSSL 4 names the call SSL_set1_dnsname, and before it
 * SSL_set1_host (1.1.0 to 3.x) is the one there is */
static int setHostName(SSL *ssl, const char *host)
{
#if defined(OPENSSL_VERSION_MAJOR) && OPENSSL_VERSION_MAJOR >= 4
	return SSL_set1_dnsname(ssl, host);
#else
	return SSL_set1_host(ssl, host);
#endif
}

/* TLS begun on c's socket, the server's certificate checked for host; 0 when it cannot be */
static int startTLS(Connection *c, const char *host, const char **error)
{
	SSL_CTX *context = tlsContext();
	unsigned char address[16];
	int literal = inet_pton(AF_INET, host, address) == 1 || inet_pton(AF_INET6, host, address) == 1;
	int r;

	*error = "TLS cannot be started";
	if (context == NULL || (c->ssl = SSL_new(context)) == NULL || SSL_set_fd(c->ssl, c->fd) != 1)
		return 0;
	if (literal) {
		/* an address: in the certificate's IP addresses, and no server name (RFC 6066, 3) */
		if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(c->ssl), host) != 1)
			return 0;
	} else if (SSL_set_tlsext_host_name(c->ssl, host) != 1 || setHostName(c->ssl, host) != 1) {
		return 0;
	}
	while ((r = SSL_connect(c->ssl)) != 1)
		if (!awaitTLS(c, r)) {
			long verified = SSL_get_verify_result(c->ssl);

			*error = verified != X509_V_OK ? X509_verify_cert_error_string(verified)
						       : "the secure connection cannot be made";
			ERR_clear_error();
			return 0;
		}
	return 1;
}

static void closeConnection(Connection *c)
{
	if (c->ssl) {
		SSL_free(c->ssl);
		c->ssl = NULL;
		ERR_clear_error();
	}
	close(c->fd);
}

/*
 * The idle connections: each one's server ("https://host:port"), kept
 * from when its last answer ended. Any thread takes and gives them back,
 * under idleLock. One that is readable while idle was closed by its
 * server (or sent what was not asked): it is let go, not used.
 */
typedef struct {
	char *server;
	Connection c;
	time_t since;
} Idle;

static Idle idle[IDLE_MAX];
static int idleCount;
static pthread_mutex_t idleLock = PTHREAD_MUTEX_INITIALIZER;

static void dropIdle(int i)
{
	closeConnection(&idle[i].c);
	wfree(idle[i].server);
	idle[i] = idle[--idleCount];
}

/* an idle connection to the server, 1 when one is there (in *c); the old and the closed ones let go */
static int takeIdle(const char *server, Connection *c)
{
	time_t now = time(NULL);
	int found = 0;

	pthread_mutex_lock(&idleLock);
	for (int i = 0; i < idleCount;) {
		if (now - idle[i].since > IDLE_SECONDS || await(idle[i].c.fd, POLLIN, 0) != 0) {
			dropIdle(i);
		} else if (!found && strcmp(idle[i].server, server) == 0) {
			*c = idle[i].c;
			wfree(idle[i].server);
			idle[i] = idle[--idleCount];
			found = 1;
		} else {
			i++;
		}
	}
	pthread_mutex_unlock(&idleLock);
	return found;
}

/* a connection whose answer ended kept for the server's next request; the oldest let go when they are many */
static void keepIdle(const char *server, const Connection *c)
{
	pthread_mutex_lock(&idleLock);
	if (idleCount == IDLE_MAX) {
		int oldest = 0;

		for (int i = 1; i < idleCount; i++)
			if (idle[i].since < idle[oldest].since)
				oldest = i;
		dropIdle(oldest);
	}
	idle[idleCount].server = wstrdup(server);
	idle[idleCount].c = *c;
	idle[idleCount].since = time(NULL);
	idleCount++;
	pthread_mutex_unlock(&idleLock);
}

static int connWrite(Connection *c, const char *data, size_t n)
{
	if (c->ssl) {
		while (n > 0) {
			size_t written;
			int r = SSL_write_ex(c->ssl, data, n, &written);

			if (r == 1) {
				data += written;
				n -= written;
			} else if (!awaitTLS(c, r)) {
				return 0;
			}
		}
		return 1;
	}
	while (n > 0) {
		ssize_t w = send(c->fd, data, n, MSG_NOSIGNAL);

		if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			if (await(c->fd, POLLOUT, READ_SECONDS) <= 0)
				return 0;
			continue;
		}
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return 0;
		data += w;
		n -= (size_t)w;
	}
	return 1;
}

/* bytes read into buf: their count, 0 at the end, -1 an error or nothing in time */
static ssize_t connRead(Connection *c, void *buf, size_t n)
{
	if (c->ssl) {
		for (;;) {
			size_t got;
			int r = SSL_read_ex(c->ssl, buf, n, &got);

			if (r == 1)
				return (ssize_t)got;
			if (SSL_get_error(c->ssl, r) == SSL_ERROR_ZERO_RETURN)
				return 0;
			/* the end without close_notify (SSL_OP_IGNORE_UNEXPECTED_EOF) comes as the end too */
			if (SSL_get_error(c->ssl, r) == SSL_ERROR_SSL || !awaitTLS(c, r))
				return -1;
		}
	}
	for (;;) {
		ssize_t r = recv(c->fd, buf, n, 0);

		if (r >= 0)
			return r;
		if (errno == EINTR)
			continue;
		if ((errno != EAGAIN && errno != EWOULDBLOCK) || await(c->fd, POLLIN, READ_SECONDS) <= 0)
			return -1;
	}
}

/* ------------------------------------------------------------------ */
/* URLs                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
	char *host;		/* without the brackets of an IPv6 address */
	char *port;
	char *authority;	/* the Host field: host[:port] as written, without user info */
	char *target;		/* the path and query, "/" at least; no fragment */
	int secure;		/* https: */
} Address;

static void freeAddress(Address *a)
{
	wfree(a->host);
	wfree(a->port);
	wfree(a->authority);
	wfree(a->target);
}

/* an http: or https: URL taken apart (RFC 9110, 4.2.1, 4.2.2); 0 when it is not one */
static int parseHTTP(const char *url, Address *a)
{
	const char *s, *end, *at, *host, *hostEnd, *port = NULL;
	size_t targetLength;

	memset(a, 0, sizeof(*a));
	if (strncasecmp(url, "http://", 7) == 0) {
		s = url + 7;
	} else if (strncasecmp(url, "https://", 8) == 0) {
		s = url + 8;
		a->secure = 1;
	} else {
		return 0;
	}
	end = s + strcspn(s, "/?#");
	for (at = end; at > s && at[-1] != '@'; at--)
		;
	host = at > s ? at : s;
	if (*host == '[') {
		hostEnd = memchr(host, ']', (size_t)(end - host));
		if (hostEnd == NULL)
			return 0;
		if (hostEnd + 1 < end && hostEnd[1] == ':')
			port = hostEnd + 2;
		a->host = wstrndup(host + 1, (size_t)(hostEnd - host - 1));
	} else {
		hostEnd = memchr(host, ':', (size_t)(end - host));
		if (hostEnd)
			port = hostEnd + 1;
		else
			hostEnd = end;
		a->host = wstrndup(host, (size_t)(hostEnd - host));
	}
	a->port = port && port < end ? wstrndup(port, (size_t)(end - port)) : wstrdup(a->secure ? "443" : "80");
	a->authority = wstrndup(host, (size_t)(end - host));
	targetLength = strcspn(end, "#");
	a->target = targetLength && *end != '?' ? wstrndup(end, targetLength) : wstrprintf("/%.*s", (int)targetLength, end);
	if (*a->host == '\0' || *a->port == '\0' || strspn(a->port, "0123456789") != strlen(a->port)) {
		freeAddress(a);
		return 0;
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* Answers                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	int status;
	char *location;
	char *charset;
	char *encoding;		/* Content-Encoding, lower case */
	int chunked;
	long long length;	/* Content-Length, -1 none */
	int persistent;		/* the connection stays open after it (RFC 9112, 9.3: HTTP/1.1 without close) */
} Head;

static void freeHead(Head *h)
{
	wfree(h->location);
	wfree(h->charset);
	wfree(h->encoding);
}

/* a field's value, the white space around it dropped (a new string) */
static char *fieldValue(const char *s, const char *end)
{
	while (s < end && (*s == ' ' || *s == '\t'))
		s++;
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
		end--;
	return wstrndup(s, (size_t)(end - s));
}

/* the charset parameter of a Content-Type (RFC 9110, 8.3), NULL none */
static char *charsetOf(const char *type)
{
	const char *p = type;

	while ((p = strchr(p, ';')) != NULL) {
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		if (strncasecmp(p, "charset=", 8) == 0) {
			const char *v = p + 8;
			size_t n;

			if (*v == '"')
				v++;
			n = strcspn(v, "\"; \t");
			return n ? wstrndup(v, n) : NULL;
		}
	}
	return NULL;
}

/* the status line and the fields (text: NUL ended, CRLF or LF lines); 0 when it is not an answer */
static int parseHead(char *text, Head *h)
{
	char *line = text, *next;

	memset(h, 0, sizeof(*h));
	h->length = -1;
	if (strncmp(line, "HTTP/1.", 7) != 0 || !isdigit((unsigned char)line[7]) || line[8] != ' ')
		return 0;
	h->status = atoi(line + 9);
	h->persistent = line[7] != '0';	/* HTTP/1.0 closes unless it says otherwise: taken as closing */
	if (h->status < 100 || h->status > 999)
		return 0;
	for (line = strchr(line, '\n'); line && *++line; line = next) {
		char *colon, *end;

		next = strchr(line, '\n');
		end = next ? next : line + strlen(line);
		colon = memchr(line, ':', (size_t)(end - line));
		if (colon == NULL)
			continue;
		*colon = '\0';
		if (strcasecmp(line, "Location") == 0 && h->location == NULL) {
			h->location = fieldValue(colon + 1, end);
		} else if (strcasecmp(line, "Content-Type") == 0) {
			char *type = fieldValue(colon + 1, end);

			wfree(h->charset);
			h->charset = charsetOf(type);
			wfree(type);
		} else if (strcasecmp(line, "Content-Encoding") == 0) {
			wfree(h->encoding);
			h->encoding = fieldValue(colon + 1, end);
			for (char *c = h->encoding; *c; c++)
				*c = (char)tolower((unsigned char)*c);
		} else if (strcasecmp(line, "Transfer-Encoding") == 0) {
			char *coding = fieldValue(colon + 1, end);
			size_t n = strlen(coding);

			/* chunked is the last coding when it is there (RFC 9112, 6.1) */
			h->chunked = n >= 7 && strcasecmp(coding + n - 7, "chunked") == 0;
			wfree(coding);
		} else if (strcasecmp(line, "Connection") == 0) {
			char *value = fieldValue(colon + 1, end), *rest;

			/* a list of options: close among them ends the connection after this answer (on any thread) */
			for (char *option = strtok_r(value, ", \t", &rest); option; option = strtok_r(NULL, ", \t", &rest))
				if (strcasecmp(option, "close") == 0)
					h->persistent = 0;
			wfree(value);
		} else if (strcasecmp(line, "Content-Length") == 0) {
			char *value = fieldValue(colon + 1, end), *stop;
			long long length = strtoll(value, &stop, 10);

			if (*value && *stop == '\0' && length >= 0)
				h->length = length;
			wfree(value);
		}
		if (next == NULL)
			break;
	}
	return 1;
}

/* the end of the head in b: the index after its empty line, 0 not yet there */
static size_t headEnd(const Buffer *b)
{
	for (size_t i = 0; i + 1 < b->size; i++) {
		if (b->bytes[i] == '\n' && b->bytes[i + 1] == '\n')
			return i + 2;
		if (i + 3 < b->size && memcmp(b->bytes + i, "\r\n\r\n", 4) == 0)
			return i + 4;
	}
	return 0;
}

/* a chunked body decoded (RFC 9112, 7.1): 1 whole, 0 not yet, -1 broken */
static int unchunk(const unsigned char *data, size_t size, Buffer *out)
{
	size_t at = 0;

	out->size = 0;
	for (;;) {
		const unsigned char *eol = memchr(data + at, '\n', size - at);
		unsigned long long n = 0;
		size_t digits = 0;

		if (eol == NULL)
			return 0;
		while (isxdigit(data[at + digits]) && digits < 16) {
			int c = data[at + digits];

			n = n * 16 + (unsigned)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
			digits++;
		}
		if (digits == 0)
			return -1;
		at = (size_t)(eol - data) + 1;
		if (n == 0) {
			/* the trailer fields, then an empty line */
			for (;;) {
				eol = memchr(data + at, '\n', size - at);
				if (eol == NULL)
					return 0;
				if ((size_t)(eol - data) == at || ((size_t)(eol - data) == at + 1 && data[at] == '\r'))
					return 1;
				at = (size_t)(eol - data) + 1;
			}
		}
		if (n > MAX_BODY)
			return -1;
		if (size - at < n + 1)
			return 0;
		if (!append(out, data + at, (size_t)n))
			return -1;
		at += (size_t)n;
		if (data[at] == '\r')
			at++;
		if (at >= size)
			return 0;
		if (data[at] != '\n')
			return -1;
		at++;
	}
}

/* a gzip member (RFC 1952) decoded, its CRC-32 and size checked; NULL when it is not one */
static unsigned char *gunzip(const unsigned char *data, size_t size, size_t *outSize)
{
	size_t at = 10, consumed;
	unsigned char *out;
	unsigned flags;

	if (size < 18 || data[0] != 0x1f || data[1] != 0x8b || data[2] != 8)
		return NULL;
	flags = data[3];
	if (flags & 4) {	/* FEXTRA */
		if (size - at < 2)
			return NULL;
		at += 2 + (size_t)(data[at] | data[at + 1] << 8);
	}
	for (unsigned bit = 8; bit <= 16; bit *= 2)	/* FNAME, FCOMMENT */
		if (flags & bit) {
			const unsigned char *nul = at < size ? memchr(data + at, 0, size - at) : NULL;

			if (nul == NULL)
				return NULL;
			at = (size_t)(nul - data) + 1;
		}
	if (flags & 2)		/* FHCRC */
		at += 2;
	if (at >= size)
		return NULL;
	out = WMInflate(data + at, size - at, MAX_BODY, outSize, &consumed);
	if (out && size - at - consumed >= 8) {
		const unsigned char *t = data + at + consumed;
		uint32_t crc = (uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24;
		uint32_t length = (uint32_t)t[4] | (uint32_t)t[5] << 8 | (uint32_t)t[6] << 16 | (uint32_t)t[7] << 24;

		if (crc != WMCrc32(WMCrc32Initial, out, *outSize) || length != (uint32_t)*outSize) {
			free(out);
			return NULL;
		}
	}
	return out;
}

/* the body as its Content-Encoding coded it, decoded: a new buffer, NULL a coding not known or broken */
static unsigned char *decode(const char *encoding, const unsigned char *data, size_t size, size_t *outSize)
{
	unsigned char *out;

	if (encoding == NULL || *encoding == '\0' || strcmp(encoding, "identity") == 0) {
		out = malloc(size + 1);
		if (out) {
			memcpy(out, data, size);
			*outSize = size;
		}
		return out;
	}
	if (strcmp(encoding, "gzip") == 0 || strcmp(encoding, "x-gzip") == 0)
		return gunzip(data, size, outSize);
	if (strcmp(encoding, "deflate") == 0) {
		out = WMZlibDecompress(data, size, MAX_BODY, outSize);
		return out ? out : WMInflate(data, size, MAX_BODY, outSize, NULL);
	}
	if (strcmp(encoding, "br") == 0)
		return WMBrotliDecode(data, size, MAX_BODY, outSize);
	return NULL;
}

/* ------------------------------------------------------------------ */
/* A request                                                          */
/* ------------------------------------------------------------------ */

/* one GET of url: the answer's head and its body (decoded); NULL when there is no answer */
/* a connection to the address's server: an idle one when there is (*reused), else a new one; 0 when none */
static int openConnection(const Address *a, const char *server, Connection *c, int *reused, const char **error)
{
	*reused = takeIdle(server, c);
	if (*reused)
		return 1;
	c->ssl = NULL;
	c->fd = connectTo(a->host, a->port, error);
	if (c->fd < 0)
		return 0;
	if (a->secure && !startTLS(c, a->host, error)) {
		closeConnection(c);
		return 0;
	}
	return 1;
}

/*
 * One request and its answer, on a connection kept open for the next
 * when the answer says where it ends and the server keeps it (RFC 9112,
 * 9.3). A kept connection the server closed meanwhile gives nothing: the
 * request is made again, once, on a new one (9.3.1, retrying requests).
 */
static unsigned char *get(const char *url, Head *head, size_t *size, const char **error)
{
	Address a;
	Connection c;
	Buffer in = { 0 }, chunks = { 0 };
	unsigned char piece[65536];
	unsigned char *body = NULL;
	size_t start = 0;
	char *request, *server;
	int ok = 0, whole = 0, reused = 0;

	memset(head, 0, sizeof(*head));
	if (!parseHTTP(url, &a)) {
		*error = "the address is not one of HTTP or HTTPS";
		return NULL;
	}
	server = wstrprintf("%s://%s:%s", a.secure ? "https" : "http", a.host, a.port);
	request = wstrprintf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\n"
			     "Accept: text/html,application/xhtml+xml,*/*\r\nAccept-Encoding: gzip, deflate, br\r\n\r\n",
			     a.target, a.authority);
	for (int attempt = 0;; attempt++) {
		if (!openConnection(&a, server, &c, &reused, error))
			break;
		ok = connWrite(&c, request, strlen(request));
		*error = "the server's answer cannot be read";
		while (ok) {
			ssize_t n = connRead(&c, piece, sizeof(piece));

			if (n < 0) {
				ok = 0;
				break;
			}
			if (n > 0 && !append(&in, piece, (size_t)n)) {
				*error = "the page is too large";
				ok = 0;
				break;
			}
			while (start == 0) {
				size_t end = headEnd(&in);
				char *text;

				if (end == 0) {
					if (in.size > MAX_HEAD)
						ok = 0;
					break;
				}
				text = wstrndup((const char *)in.bytes, end);
				freeHead(head);
				if (!parseHead(text, head)) {
					wfree(text);
					ok = 0;
					break;
				}
				wfree(text);
				if (head->status >= 200) {
					start = end;
				} else {	/* an interim answer (100 Continue...): the real one follows */
					memmove(in.bytes, in.bytes + end, in.size - end);
					in.size -= end;
				}
			}
			if (!ok)
				break;
			if (start) {
				size_t have = in.size - start;

				if (head->status == 204 || head->status == 304) {
					whole = 1;
				} else if (head->chunked) {
					int r = unchunk(in.bytes + start, have, &chunks);

					if (r < 0) {
						ok = 0;
						break;
					}
					whole = r;
				} else if (head->length >= 0) {
					if ((unsigned long long)head->length > MAX_BODY) {
						*error = "the page is too large";
						ok = 0;
						break;
					}
					whole = have >= (size_t)head->length;
					if (whole)
						in.size = start + (size_t)head->length;
				}
			}
			if (whole || n == 0)
				break;
		}
		/* a kept connection that gave nothing: closed by its server while idle; once more on a new one */
		if (reused && attempt == 0 && in.size == 0 && !whole) {
			closeConnection(&c);
			ok = 0;
			continue;
		}
		/* kept when its answer ended where it said and the server keeps it open */
		if (ok && whole && head->persistent)
			keepIdle(server, &c);
		else
			closeConnection(&c);
		break;
	}
	wfree(request);
	wfree(server);
	freeAddress(&a);
	if (ok && start && (whole || (!head->chunked && head->length < 0))) {
		const unsigned char *data = head->chunked ? chunks.bytes : in.bytes + start;
		size_t length = head->chunked ? chunks.size : in.size - start;

		body = decode(head->encoding, data ? data : (const unsigned char *)"", length, size);
		if (body == NULL)
			*error = "the page's coding is not one wmbrowser decodes";
	} else if (ok && start) {
		*error = "the connection ended before the page";
	}
	if (body == NULL)
		freeHead(head);
	else
		*error = NULL;
	free(in.bytes);
	free(chunks.bytes);
	return body;
}

static unsigned char *fetchHTTP(const char *url, size_t *size, FetchInfo *info, const char **error)
{
	char *at = wstrdup(url);

	for (int redirects = 0;; redirects++) {
		Head head;
		unsigned char *body = get(at, &head, size, error);
		int redirect = head.status == 301 || head.status == 302 || head.status == 303 || head.status == 307
			       || head.status == 308;

		if (body == NULL) {
			wfree(at);
			return NULL;
		}
		if (redirect && head.location) {
			char *next = SXResolveURL(at, head.location);

			free(body);
			freeHead(&head);
			wfree(at);
			if (next == NULL || redirects == MAX_REDIRECTS) {
				*error = next ? "too many redirections" : "a redirection to nowhere";
				free(next);
				return NULL;
			}
			/* the fragment of the address asked for goes on when the new one has none (RFC 9110, 10.2.2) */
			if (strchr(next, '#') == NULL && strchr(url, '#'))
				at = wstrconcat(next, strchr(url, '#'));
			else
				at = wstrdup(next);
			free(next);
			if (strncasecmp(at, "http:", 5) != 0 && strncasecmp(at, "https:", 6) != 0) {
				*error = "a redirection to an address not of HTTP";
				wfree(at);
				return NULL;
			}
			continue;
		}
		if (info) {
			info->url = at;
			info->charset = head.charset;
			info->status = head.status;
			head.charset = NULL;
		} else {
			wfree(at);
		}
		freeHead(&head);
		return body;
	}
}

unsigned char *FetchURL(const char *url, size_t *size, FetchInfo *info, const char **error)
{
	const char *ignored;
	unsigned char *bytes;

	if (error == NULL)
		error = &ignored;
	*error = NULL;
	if (info)
		memset(info, 0, sizeof(*info));
	if (url == NULL) {
		*error = "no address";
		return NULL;
	}
	if (strncasecmp(url, "http:", 5) == 0 || strncasecmp(url, "https:", 6) == 0)
		return fetchHTTP(url, size, info, error);
	if (strncasecmp(url, "file:", 5) != 0) {
		*error = "an address wmbrowser does not read";
		return NULL;
	}
	bytes = readFile(url, size, error);
	if (bytes && info)
		info->url = wstrdup(url);
	return bytes;
}

void FreeFetchInfo(FetchInfo *info)
{
	if (info == NULL)
		return;
	wfree(info->url);
	wfree(info->charset);
	memset(info, 0, sizeof(*info));
}

/* ------------------------------------------------------------------ */
/* What was typed                                                     */
/* ------------------------------------------------------------------ */

/* whether [s, end) is a port: digits only, at most 65535 */
static int isPort(const char *s, const char *end)
{
	long n = 0;

	if (s == end)
		return 0;
	for (; s < end; s++) {
		if (!isdigit((unsigned char)*s))
			return 0;
		n = n * 10 + (*s - '0');
		if (n > 65535)
			return 0;
	}
	return 1;
}

/*
 * Whether [s, end) names a server: a bracketed IPv6 address, or labels
 * of letters, digits and hyphens (and the bytes of names in other
 * scripts) between dots, none empty but a last one after a final dot,
 * none starting or ending with a hyphen; more than one label, or the
 * name RFC 6761 keeps for this computer (one word alone is a word, not
 * a server).
 */
static int isHost(const char *s, const char *end)
{
	const char *label = s;
	int labels = 0;

	if (s < end && *s == '[') {
		char address[INET6_ADDRSTRLEN];
		unsigned char bytes[16];
		size_t n = (size_t)(end - s) - 2;

		if (end[-1] != ']' || n == 0 || n >= sizeof(address))
			return 0;
		memcpy(address, s + 1, n);
		address[n] = '\0';
		return inet_pton(AF_INET6, address, bytes) == 1;
	}
	if ((size_t)(end - s) == 9 && strncasecmp(s, "localhost", 9) == 0)
		return 1;
	for (; s <= end; s++) {
		if (s == end || *s == '.') {
			size_t n = (size_t)(s - label);

			if (n == 0)
				return s == end && labels > 0;	/* "example.org." */
			if (n > 63 || *label == '-' || s[-1] == '-')
				return 0;
			labels++;
			label = s + 1;
		} else if (!isalnum((unsigned char)*s) && *s != '-' && !((unsigned char)*s & 0x80)) {
			return 0;
		}
	}
	return labels > 1;
}

char *GuessWebURL(const char *text, char **fallback)
{
	const char *host = text, *end, *colon, *s;

	if (fallback)
		*fallback = NULL;
	for (s = text; *s; s++)
		if (isspace((unsigned char)*s) || iscntrl((unsigned char)*s))
			return NULL;
	end = host + strcspn(host, "/?#");
	/* user:password@ is not something to type: a scheme of its own ("mailto:a@b") */
	if (memchr(host, '@', (size_t)(end - host)))
		return NULL;
	/* the port: after the last colon, but not inside an IPv6 address's brackets */
	colon = end;
	for (s = end; s > host; s--)
		if (s[-1] == ':' || s[-1] == ']') {
			if (s[-1] == ':')
				colon = s - 1;
			break;
		}
	if (colon < end && !isPort(colon + 1, end))
		return NULL;	/* "about:blank", "mailto:x": a scheme */
	if (!isHost(host, colon))
		return NULL;
	if (fallback)
		*fallback = wstrconcat("http://", text);
	return wstrconcat("https://", text);
}
