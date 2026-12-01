/*
 * error.c -- diagnostic messages
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wmessage_hook *messageHook = NULL;

wmessage_hook *wsetmessagehook(wmessage_hook *hook)
{
	wmessage_hook *old = messageHook;

	messageHook = hook;
	return old;
}

void W_VMessage(int level, const char *prefix, const char *fmt, va_list ap)
{
	char buf[1024];
	const char *app = WMApplicationName();
	int n = 0;

	if (prefix)
		n = snprintf(buf, sizeof(buf), "%s(%s): ", app ? app : "wings", prefix);
	else
		n = snprintf(buf, sizeof(buf), "%s: ", app ? app : "wings");
	if (n < 0)
		n = 0;
	if ((size_t)n < sizeof(buf))
		vsnprintf(buf + n, sizeof(buf) - (size_t)n, fmt, ap);

	if (messageHook)
		messageHook(level, buf);
	else
		fprintf(stderr, "%s\n", buf);
}

void wmessage(const char *msg, ...)
{
	va_list ap;

	va_start(ap, msg);
	W_VMessage(WMESSAGE_INFO, NULL, msg, ap);
	va_end(ap);
}

void wwarning(const char *msg, ...)
{
	va_list ap;

	va_start(ap, msg);
	W_VMessage(WMESSAGE_WARNING, "warning", msg, ap);
	va_end(ap);
}

void werror(const char *msg, ...)
{
	va_list ap;

	va_start(ap, msg);
	W_VMessage(WMESSAGE_ERROR, "error", msg, ap);
	va_end(ap);
}

void wfatal(const char *msg, ...)
{
	va_list ap;

	va_start(ap, msg);
	W_VMessage(WMESSAGE_FATAL, "fatal error", msg, ap);
	va_end(ap);
	abort();
}

void wsyserrorwithcode(int error, const char *msg, ...)
{
	char buf[768];
	va_list ap;

	va_start(ap, msg);
	vsnprintf(buf, sizeof(buf), msg, ap);
	va_end(ap);
	werror("%s: %s", buf, strerror(error));
}

void wsyserror(const char *msg, ...)
{
	char buf[768];
	int error = errno;
	va_list ap;

	va_start(ap, msg);
	vsnprintf(buf, sizeof(buf), msg, ap);
	va_end(ap);
	werror("%s: %s", buf, strerror(error));
}
