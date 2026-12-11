/*
 * fetch.h -- what wmbrowser reads: the bytes a URL points to (fetch.c)
 *
 * file: URLs are read from this computer, http: and https: URLs from
 * the network (HTTP/1.1, RFC 9112, over TLS for https:; redirections
 * followed, gzip and deflate bodies decoded). The page and what it
 * points to (style sheets, pictures) come through here: the page through
 * the web view, the rest through the platform the web engine is given
 * (platform.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_FETCH_H
#define WMBROWSER_FETCH_H

#include <stddef.h>

typedef struct {
	char *url;		/* where the bytes came from, after the redirections */
	char *charset;		/* the charset HTTP named (Content-Type), NULL none */
	int status;		/* the HTTP status (200...); 0 for a file */
} FetchInfo;

/*
 * The bytes url points to, malloc'ed (free), *size of them; NULL when
 * they cannot be read (error, may be NULL, then says why, a static
 * string). info (may be NULL) is filled for a result; FreeFetchInfo lets
 * it go. A page an HTTP server answers with an error status (404...) is
 * still a result: what the server shows.
 */
unsigned char *FetchURL(const char *url, size_t *size, FetchInfo *info, const char **error);
void FreeFetchInfo(FetchInfo *info);

/*
 * The URL of what was typed in an address field when it names a server
 * without saying how to reach it ("example.org", "example.org:8080/a",
 * "localhost", "192.0.2.1", "[::1]/"): a new string (wfree), its https:
 * URL, and in *fallback (may be NULL) its http: URL, for when the https:
 * one cannot be read. NULL, and *fallback NULL, when the text has a
 * scheme of its own or does not look like a server's name (spaces, one
 * word): it is then not a network address.
 */
char *GuessWebURL(const char *text, char **fallback);

#endif
