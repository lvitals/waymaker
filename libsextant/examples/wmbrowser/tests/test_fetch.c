/*
 * test_fetch.c -- what wmbrowser reads (fetch.c): files, and HTTP from a server of the test's own
 *
 * Child processes listen on 127.0.0.1 (ports the system picks), one
 * plain, one with TLS, and answer each path with an answer written here
 * byte by byte: framed by Content-Length, by chunks or by the end of the
 * connection, gzipped, redirected, an error page. The TLS server's
 * certificate is made here for 127.0.0.1 and is the only one trusted
 * (SSL_CERT_FILE, OpenSSL's own way to name the certificates trusted).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "fetch.h"

#include <WINGs/WCompress.h>
#include <WINGs/WUtil.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t server, secureServer;
static int port, securePort;
static SSL *serving;		/* the TLS of the connection the child answers, NULL plain */
static int accepted;		/* the connections the child has taken (/count tells) */
static char certificate[] = "/tmp/test_fetch_certXXXXXX";
static EVP_PKEY *key;
static X509 *cert;

/* "hello, world" gzipped: a member with a file name, as gzip(1) writes them */
static unsigned char *gzipped(const char *text, size_t *size)
{
	size_t n = strlen(text), deflated;
	unsigned char *body = WMDeflate(text, n, WMCompressDefault, &deflated);
	unsigned char *out = malloc(10 + 4 + deflated + 8);
	uint32_t crc = WMCrc32(WMCrc32Initial, text, n);
	size_t at = 0;
	static const unsigned char head[10] = { 0x1f, 0x8b, 8, 8, 0, 0, 0, 0, 0, 3 };

	memcpy(out, head, 10);
	at = 10;
	memcpy(out + at, "a.t", 4);	/* FNAME, NUL ended */
	at += 4;
	memcpy(out + at, body, deflated);
	at += deflated;
	for (int i = 0; i < 4; i++)
		out[at++] = (unsigned char)(crc >> (8 * i));
	for (int i = 0; i < 4; i++)
		out[at++] = (unsigned char)(n >> (8 * i));
	free(body);
	*size = at;
	return out;
}

static void writeAll(int fd, const void *data, size_t n)
{
	const char *p = data;

	while (n > 0) {
		ssize_t w;

		if (serving) {
			size_t written;

			if (SSL_write_ex(serving, p, n, &written) != 1)
				return;
			w = (ssize_t)written;
		} else {
			w = write(fd, p, n);
		}

		if (w <= 0)
			return;
		p += w;
		n -= (size_t)w;
	}
}

static void say(int fd, const char *text)
{
	writeAll(fd, text, strlen(text));
}

/* the answer to the request of path */
static void answer(int fd, const char *path)
{
	if (strcmp(path, "/plain") == 0) {
		say(fd, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=ISO-8859-1\r\nContent-Length: 5\r\n\r\nhello"
			"and bytes after the body that are not the page");
	} else if (strcmp(path, "/chunked") == 0) {
		say(fd, "HTTP/1.1 100 Continue\r\n\r\n"
			"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
			"5;ext=1\r\nhello\r\n7\r\n, world\r\n0\r\nTrailer: x\r\n\r\n");
	} else if (strcmp(path, "/close") == 0) {
		say(fd, "HTTP/1.0 200 OK\nContent-Type: text/plain\n\nuntil the end");
	} else if (strcmp(path, "/gzip") == 0) {
		size_t size;
		unsigned char *body = gzipped("hello, world", &size);
		char head[128];

		snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\n\r\n",
			 size);
		say(fd, head);
		writeAll(fd, body, size);
		free(body);
	} else if (strcmp(path, "/deflate") == 0) {
		size_t size;
		unsigned char *body = WMZlibCompress("zlib body", 9, WMCompressDefault, &size);
		char head[128];

		snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Encoding: deflate\r\nContent-Length: %zu\r\n\r\n",
			 size);
		say(fd, head);
		writeAll(fd, body, size);
		free(body);
	} else if (strcmp(path, "/br") == 0) {
		/* RFC 7932, 11.1: the trivial compressor's stream of "brotli body" (r = 10): one stored meta-block */
		static const unsigned char body[] = { 12, 10 << 3, 0, 8, 'b', 'r', 'o', 't', 'l', 'i', ' ', 'b', 'o', 'd', 'y', 3 };
		char head[128];

		snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Encoding: br\r\nContent-Length: %zu\r\n\r\n",
			 sizeof(body));
		say(fd, head);
		writeAll(fd, body, sizeof(body));
	} else if (strcmp(path, "/moved") == 0) {
		say(fd, "HTTP/1.1 301 Moved\r\nLocation: dir/../plain\r\nContent-Length: 0\r\n\r\n");
	} else if (strcmp(path, "/loop") == 0) {
		say(fd, "HTTP/1.1 302 Found\r\nLocation: /loop\r\nContent-Length: 0\r\n\r\n");
	} else if (strcmp(path, "/secure") == 0) {
		char head[128];

		snprintf(head, sizeof(head), "HTTP/1.1 301 Moved\r\nLocation: https://127.0.0.1:%d/chunked\r\n\r\n", securePort);
		say(fd, head);
	} else if (strcmp(path, "/short") == 0) {
		say(fd, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nnot all of it");
	} else if (strcmp(path, "/count") == 0) {
		char body[32], text[128];

		/* the connection stays open: the next request may come on it */
		snprintf(body, sizeof(body), "%d", accepted);
		snprintf(text, sizeof(text), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n%s", strlen(body), body);
		say(fd, text);
	} else if (strcmp(path, "/bye") == 0) {
		say(fd, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 3\r\n\r\nbye");
	} else if (strcmp(path, "/garbage") == 0) {
		say(fd, "this is no HTTP\r\n\r\n");
	} else {
		say(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found");
	}
}

static ssize_t readSome(int fd, char *buf, size_t n)
{
	size_t got;

	if (serving == NULL)
		return read(fd, buf, n);
	return SSL_read_ex(serving, buf, n, &got) == 1 ? (ssize_t)got : -1;
}

/* answers each connection; context: TLS's, NULL plain */
static void serve(int listener, SSL_CTX *context)
{
	for (;;) {
		int fd = accept(listener, NULL, NULL);
		char request[4096], path[256], host[64];
		size_t n = 0;

		if (fd < 0)
			continue;
		if (context) {
			serving = SSL_new(context);
			SSL_set_fd(serving, fd);
			if (SSL_accept(serving) != 1) {
				SSL_free(serving);
				serving = NULL;
				close(fd);
				continue;
			}
		}
		accepted++;
		/* the requests of the connection: one, or more after /count (which keeps it open) */
		for (;;) {
			n = 0;
			path[0] = '\0';
			while (n < sizeof(request) - 1) {
				ssize_t r = readSome(fd, request + n, sizeof(request) - 1 - n);

				if (r <= 0)
					break;
				n += (size_t)r;
				request[n] = '\0';
				if (strstr(request, "\r\n\r\n"))
					break;
			}
			request[n] = '\0';
			snprintf(host, sizeof(host), "\r\nHost: 127.0.0.1:%d\r\n", context ? securePort : port);
			if (sscanf(request, "GET %255s HTTP/1.1", path) == 1 && strstr(request, host))
				answer(fd, path);
			if (n == 0 || strcmp(path, "/count") != 0)
				break;
		}
		if (serving) {
			SSL_shutdown(serving);
			SSL_free(serving);
			serving = NULL;
		}
		close(fd);
	}
}

/* a listening socket on 127.0.0.1, its port in *where */
static int listenOn(int *where)
{
	struct sockaddr_in address = { 0 };
	socklen_t length = sizeof(address);
	int listener = socket(AF_INET, SOCK_STREAM, 0);

	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0
	    || listen(listener, 8) != 0 || getsockname(listener, (struct sockaddr *)&address, &length) != 0) {
		perror("test_fetch: the server");
		exit(1);
	}
	*where = ntohs(address.sin_port);
	return listener;
}

/* a certificate of a day for the address 127.0.0.1 alone, signed by its own key, written where SSL_CERT_FILE says */
static void makeCertificate(void)
{
	X509_NAME *name;
	X509_EXTENSION *names;
	X509V3_CTX ctx;
	FILE *file;
	int fd = mkstemp(certificate);

	key = EVP_EC_gen("P-256");
	cert = X509_new();
	if (fd < 0 || key == NULL || cert == NULL) {
		fprintf(stderr, "test_fetch: no certificate\n");
		exit(1);
	}
	X509_set_version(cert, X509_VERSION_3);
	ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
	X509_gmtime_adj(X509_getm_notBefore(cert), -60);
	X509_gmtime_adj(X509_getm_notAfter(cert), 86400);
	X509_set_pubkey(cert, key);
	name = X509_NAME_new();
	X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)"wmbrowser test", -1, -1, 0);
	X509_set_subject_name(cert, name);
	X509_set_issuer_name(cert, name);
	X509_NAME_free(name);
	X509V3_set_ctx(&ctx, cert, cert, NULL, NULL, 0);
	names = X509V3_EXT_conf_nid(NULL, &ctx, NID_subject_alt_name, "IP:127.0.0.1");
	X509_add_ext(cert, names, -1);
	X509_EXTENSION_free(names);
	X509_sign(cert, key, EVP_sha256());
	file = fdopen(fd, "w");
	PEM_write_X509(file, cert);
	fclose(file);
	setenv("SSL_CERT_FILE", certificate, 1);
}

static void startServers(void)
{
	int plain = listenOn(&port), secure = listenOn(&securePort);
	SSL_CTX *context;

	makeCertificate();
	context = SSL_CTX_new(TLS_server_method());
	if (context == NULL || SSL_CTX_use_certificate(context, cert) != 1 || SSL_CTX_use_PrivateKey(context, key) != 1) {
		fprintf(stderr, "test_fetch: no TLS server\n");
		exit(1);
	}
	server = fork();
	if (server == 0) {
		close(secure);
		serve(plain, NULL);
		_exit(0);
	}
	secureServer = fork();
	if (secureServer == 0) {
		close(plain);
		serve(secure, context);
		_exit(0);
	}
	close(plain);
	close(secure);
	SSL_CTX_free(context);
}

static char *at(const char *path)
{
	return wstrprintf("http://127.0.0.1:%d%s", port, path);
}

/* the body of path as text, NULL when it cannot be read; info and error as FetchURL gives them */
static char *fetch(const char *path, FetchInfo *info, const char **error)
{
	char *url = at(path);
	size_t size = 0;
	unsigned char *bytes = FetchURL(url, &size, info, error);
	char *text = bytes ? wstrndup((const char *)bytes, size) : NULL;

	wfree(url);
	free(bytes);
	return text;
}

/* a connection kept open for the next request to its server: no new connection until the server closes it */
static void testKeptConnections(void)
{
	char *first = fetch("/count", NULL, NULL), *second = fetch("/count", NULL, NULL), *bye = fetch("/bye", NULL, NULL);
	char *after = fetch("/count", NULL, NULL);

	CHECK(first != NULL && second != NULL && after != NULL);
	if (first && second && after) {
		CHECK_STR(second, first);		/* asked on the same connection */
		CHECK_INT(atoi(after), atoi(first) + 1);	/* /bye closed it: a new one */
	}
	CHECK_STR(bye, "bye");
	wfree(fetch("/bye", NULL, NULL));	/* the connection left closed for the tests after */
	wfree(first);
	wfree(second);
	wfree(bye);
	wfree(after);
}

static void testFraming(void)
{
	FetchInfo info;
	char *text, *url;

	text = fetch("/plain", &info, NULL);
	CHECK_STR(text, "hello");
	CHECK_STR(info.charset, "ISO-8859-1");
	CHECK_INT(info.status, 200);
	url = at("/plain");
	CHECK_STR(info.url, url);
	wfree(url);
	wfree(text);
	FreeFetchInfo(&info);

	text = fetch("/chunked", &info, NULL);
	CHECK_STR(text, "hello, world");
	CHECK(info.charset == NULL);
	wfree(text);
	FreeFetchInfo(&info);

	text = fetch("/close", NULL, NULL);
	CHECK_STR(text, "until the end");
	wfree(text);
}

static void testCodings(void)
{
	char *text = fetch("/gzip", NULL, NULL);

	CHECK_STR(text, "hello, world");
	wfree(text);
	text = fetch("/deflate", NULL, NULL);
	CHECK_STR(text, "zlib body");
	wfree(text);
	text = fetch("/br", NULL, NULL);
	CHECK_STR(text, "brotli body");
	wfree(text);
}

static void testRedirections(void)
{
	FetchInfo info;
	const char *error = NULL;
	char *text, *url;

	text = fetch("/moved#part", &info, NULL);
	CHECK_STR(text, "hello");
	url = at("/plain#part");
	CHECK_STR(info.url, url);
	wfree(url);
	wfree(text);
	FreeFetchInfo(&info);

	CHECK(fetch("/loop", NULL, &error) == NULL);
	CHECK_STR(error, "too many redirections");
}

static void testTLS(void)
{
	FetchInfo info;
	const char *error = NULL;
	char *url, *text;
	unsigned char *bytes;
	size_t size;

	url = wstrprintf("https://127.0.0.1:%d/gzip", securePort);
	bytes = FetchURL(url, &size, &info, &error);
	CHECK(bytes != NULL && size == 12 && memcmp(bytes, "hello, world", 12) == 0);
	CHECK(error == NULL);
	CHECK_STR(info.url, url);
	free(bytes);
	FreeFetchInfo(&info);
	wfree(url);

	/* from http: to https: */
	text = fetch("/secure", &info, &error);
	CHECK_STR(text, "hello, world");
	url = wstrprintf("https://127.0.0.1:%d/chunked", securePort);
	CHECK_STR(info.url, url);
	wfree(url);
	wfree(text);
	FreeFetchInfo(&info);

	/* the certificate names 127.0.0.1, not localhost */
	url = wstrprintf("https://localhost:%d/plain", securePort);
	CHECK(FetchURL(url, &size, NULL, &error) == NULL);
	CHECK(error != NULL);
	wfree(url);

	/* TLS asked of a server that speaks none */
	url = wstrprintf("https://127.0.0.1:%d/plain", port);
	CHECK(FetchURL(url, &size, NULL, &error) == NULL);
	CHECK(error != NULL);
	wfree(url);
}

static void testFailures(void)
{
	FetchInfo info;
	const char *error = NULL;
	char *text = fetch("/nothing", &info, NULL);
	size_t size;

	/* an error page is a page */
	CHECK_STR(text, "not found");
	CHECK_INT(info.status, 404);
	wfree(text);
	FreeFetchInfo(&info);

	CHECK(fetch("/short", NULL, &error) == NULL);
	CHECK(error != NULL);
	error = NULL;
	CHECK(fetch("/garbage", NULL, &error) == NULL);
	CHECK(error != NULL);
	CHECK(FetchURL("http://[::1", &size, NULL, &error) == NULL);
	CHECK(FetchURL("gopher://example.org/", &size, NULL, &error) == NULL);
}

static void testFiles(void)
{
	char path[] = "/tmp/test_fetchXXXXXX";
	int fd = mkstemp(path);
	char *url;
	FetchInfo info;
	unsigned char *bytes;
	size_t size = 99;

	CHECK(fd >= 0);
	if (fd < 0)
		return;
	close(fd);
	url = wfileuri(path);
	/* an empty file is read: zero bytes */
	bytes = FetchURL(url, &size, &info, NULL);
	CHECK(bytes != NULL);
	CHECK_INT((int)size, 0);
	CHECK_STR(info.url, url);
	CHECK_INT(info.status, 0);
	free(bytes);
	FreeFetchInfo(&info);
	unlink(path);
	CHECK(FetchURL(url, &size, NULL, NULL) == NULL);
	wfree(url);
}

/* text guessed as https:text, with http:text to fall back to */
static void checkGuessed(const char *text)
{
	char *fallback = (char *)"unset", *url = GuessWebURL(text, &fallback);
	char *https = wstrconcat("https://", text), *http = wstrconcat("http://", text);

	CHECK_STR(url, https);
	CHECK_STR(fallback, http);
	wfree(url);
	wfree(fallback);
	wfree(https);
	wfree(http);
}

static void checkNotGuessed(const char *text)
{
	char *fallback = (char *)"unset", *url = GuessWebURL(text, &fallback);

	CHECK(url == NULL);
	CHECK(fallback == NULL);
	wfree(url);
}

static void testGuessWebURL(void)
{
	char *fallback;

	checkGuessed("www.example.org");
	checkGuessed("example.org");
	checkGuessed("example.org.");
	checkGuessed("example.org/a/b?c=d#e");
	checkGuessed("example.org:8080");
	checkGuessed("example.org:8080/a");
	checkGuessed("localhost");
	checkGuessed("localhost:8000/");
	checkGuessed("192.0.2.1");
	checkGuessed("[::1]");
	checkGuessed("[::1]:8080/a");
	checkGuessed("sub-domain.example.co.uk");
	/* a scheme of its own, a word, words, not a server */
	checkNotGuessed("http://example.org");
	checkNotGuessed("about:blank");
	checkNotGuessed("mailto:a@example.org");
	checkNotGuessed("a@example.org");
	checkNotGuessed("word");
	checkNotGuessed("two words.org");
	checkNotGuessed("example..org");
	checkNotGuessed(".example.org");
	checkNotGuessed("-a.example.org");
	checkNotGuessed("example.org:http");
	checkNotGuessed("example.org:99999");
	checkNotGuessed("[::g]");
	checkNotGuessed("");
	fallback = GuessWebURL("example.org", NULL);
	CHECK_STR(fallback, "https://example.org");
	wfree(fallback);
}

int main(void)
{
	int result;

	signal(SIGPIPE, SIG_IGN);
	startServers();
	RUN(testFraming);
	RUN(testKeptConnections);
	RUN(testCodings);
	RUN(testRedirections);
	RUN(testFailures);
	RUN(testTLS);
	RUN(testFiles);
	RUN(testGuessWebURL);
	kill(server, SIGTERM);
	kill(secureServer, SIGTERM);
	waitpid(server, NULL, 0);
	waitpid(secureServer, NULL, 0);
	unlink(certificate);
	X509_free(cert);
	EVP_PKEY_free(key);
	result = testsDone();
	return result;
}
