/*
 * proto.c -- the lines the daemon, the greeter and the workers exchange
 *
 * A message is a line of fields separated by tabs; a tab, a newline or a
 * backslash inside a field is written \t, \n, \\. Lines are short (a
 * prompt, a password, a session's name): longer ones are refused.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "wdm.h"

#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

#define READ_CHUNK 1024

int wdm_escape(const char *in, char *out, size_t size)
{
	size_t n = 0;

	for (; *in; in++) {
		const char *esc = *in == '\t' ? "\\t" : *in == '\n' ? "\\n" : *in == '\\' ? "\\\\" : NULL;
		size_t len = esc ? 2 : 1;

		if (n + len >= size)
			return -1;
		if (esc)
			memcpy(out + n, esc, len);
		else
			out[n] = *in;
		n += len;
	}
	out[n] = 0;
	return (int)n;
}

void wdm_unescape(char *s)
{
	char *d = s;

	for (; *s; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			*d++ = *s == 't' ? '\t' : *s == 'n' ? '\n' : *s;
		} else {
			*d++ = *s;
		}
	}
	*d = 0;
}

static int writeAll(int fd, const char *buf, size_t len)
{
	while (len > 0) {
		ssize_t n = write(fd, buf, len);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		buf += n;
		len -= (size_t)n;
	}
	return 0;
}

int wdm_sendv(int fd, const char *const *fields, int n)
{
	char line[WDM_MAX_LINE];
	size_t len = 0;
	int i, r;

	for (i = 0; i < n; i++) {
		if (i > 0) {
			if (len + 1 >= sizeof(line))
				return -1;
			line[len++] = '\t';
		}
		r = wdm_escape(fields[i] ? fields[i] : "", line + len, sizeof(line) - len - 1);
		if (r < 0)
			return -1;
		len += (size_t)r;
	}
	line[len++] = '\n';
	r = writeAll(fd, line, len);
	wdm_wipe_mem(line, sizeof(line));	/* an answer may be a password */
	return r;
}

int wdm_send(int fd, const char *first, ...)
{
	const char *fields[WDM_MAX_FIELDS];
	int n = 0;
	va_list ap;

	va_start(ap, first);
	for (fields[n] = first; fields[n] && n + 1 < WDM_MAX_FIELDS;)
		fields[++n] = va_arg(ap, const char *);
	va_end(ap);
	return wdm_sendv(fd, fields, n);
}

int wdm_read(int fd, WDMReader *r)
{
	char chunk[READ_CHUNK];
	ssize_t n = read(fd, chunk, sizeof(chunk));

	if (n < 0)
		return errno == EINTR || errno == EAGAIN ? 0 : -1;
	if (n == 0)
		return -1;
	if (r->len + (size_t)n > sizeof(r->buf)) {
		r->len = 0;	/* a line too long: dropped */
		wdm_wipe_mem(chunk, sizeof(chunk));
		return 0;
	}
	memcpy(r->buf + r->len, chunk, (size_t)n);
	r->len += (size_t)n;
	wdm_wipe_mem(chunk, sizeof(chunk));
	return 0;
}

int wdm_next(WDMReader *r, char **fields, int max)
{
	char *nl = memchr(r->buf, '\n', r->len), *s;
	size_t len;
	int n = 0;

	if (nl == NULL)
		return 0;
	len = (size_t)(nl - r->buf);
	if (len >= sizeof(r->line))
		len = sizeof(r->line) - 1;
	wdm_wipe_mem(r->line, sizeof(r->line));
	memcpy(r->line, r->buf, len);
	r->line[len] = 0;
	r->len -= (size_t)(nl - r->buf) + 1;
	memmove(r->buf, nl + 1, r->len);
	memset(r->buf + r->len, 0, sizeof(r->buf) - r->len);
	for (s = r->line; n < max;) {
		char *tab = strchr(s, '\t');

		fields[n++] = s;
		if (tab == NULL)
			break;
		*tab = 0;
		s = tab + 1;
	}
	for (len = 0; len < (size_t)n; len++)
		wdm_unescape(fields[len]);
	return n;
}

void wdm_wipe_mem(void *mem, size_t size)
{
	volatile unsigned char *p = mem;

	while (size-- > 0)
		*p++ = 0;
}

void wdm_wipe(char *s)
{
	volatile char *p = s;

	if (s == NULL)
		return;
	while (*p)
		*p++ = 0;
}
