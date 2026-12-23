/*
 * control.c -- the login's daemon and the session meeting
 *
 * wdm runs "wmsecrets --login" before the session exists (no session bus,
 * no display yet): it opens the keyring with the login's password and
 * listens on $XDG_RUNTIME_DIR/wmsecrets/control (the folder 0700, the
 * socket 0600). The session's wmsecrets (autostart, or the systemd user
 * unit) connects there and writes its variables, "NAME=value" lines
 * ended by an empty one (the session bus, the display, the language);
 * the daemon checks the peer is the same person (SO_PEERCRED,
 * getpeereid), takes them, joins the bus and answers "OK" (or "NO": the
 * session's wmsecrets is then the daemon itself).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#if defined(__linux__)
#define _GNU_SOURCE	/* struct ucred, SO_PEERCRED */
#else
#define _XOPEN_SOURCE 700
#define __BSD_VISIBLE 1	/* SOCK_CLOEXEC, getpeereid: the BSDs hide them from POSIX programs */
#endif
#include "wmsecrets.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define IO_TIMEOUT_MS 5000
#define ANSWER_TIMEOUT_MS 60000	/* the login's daemon may still be making the key (Argon2id) */
#define MAX_TALK 8192

/* the variables of the session given to the daemon: nothing else is taken */
static const char *const passed[] = {
	"DBUS_SESSION_BUS_ADDRESS", "WAYLAND_DISPLAY", "LANG", "LC_ALL", "LC_MESSAGES", "XDG_CURRENT_DESKTOP",
	"XDG_SESSION_TYPE", NULL
};

char *control_path(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR");

	return run && *run == '/' ? wstrprintf("%s/wmsecrets/control", run) : NULL;
}

/* the folder of the socket: ours, 0700 (made so when it is not there) */
static Bool safeFolder(const char *path)
{
	char *dir = wstrdup(path), *slash = strrchr(dir, '/');
	struct stat st;
	Bool ok;

	if (slash)
		*slash = 0;
	mkdir(dir, 0700);
	ok = lstat(dir, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0;
	wfree(dir);
	return ok;
}

static Bool fillAddress(struct sockaddr_un *a, const char *path)
{
	memset(a, 0, sizeof(*a));
	a->sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(a->sun_path))
		return False;
	strcpy(a->sun_path, path);
	return True;
}

int control_listen(void)
{
	char *path = control_path();
	struct sockaddr_un a;
	int fd;

	if (path == NULL || !safeFolder(path) || !fillAddress(&a, path)) {
		wfree(path);
		return -1;
	}
	unlink(path);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || chmod(path, 0600) != 0 || listen(fd, 4) != 0) {
		if (fd >= 0)
			close(fd);
		wfree(path);
		return -1;
	}
	wfree(path);
	return fd;
}

static Bool waitFor(int fd, short what, int ms)
{
	struct pollfd pf = { fd, what, 0 };

	return poll(&pf, 1, ms) > 0;
}

static Bool writeAll(int fd, const char *s, size_t n)
{
	while (n > 0) {
		ssize_t w;

		if (!waitFor(fd, POLLOUT, IO_TIMEOUT_MS))
			return False;
		w = write(fd, s, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return False;
		}
		s += w;
		n -= (size_t)w;
	}
	return True;
}

/* what the other side wrote, up to an empty line (or its end), each part waited for ms at most: new, NULL on a timeout */
static char *readTalk(int fd, int ms)
{
	char *buf = wmalloc(MAX_TALK + 1);
	size_t have = 0;

	while (have < MAX_TALK) {
		ssize_t n;

		if (!waitFor(fd, POLLIN, ms))
			break;
		n = read(fd, buf + have, MAX_TALK - have);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		have += (size_t)n;
		buf[have] = 0;
		if (strstr(buf, "\n\n") || (have == 3 && buf[2] == '\n'))
			return buf;
	}
	buf[have] = 0;
	if (have > 0)
		return buf;
	wfree(buf);
	return NULL;
}

/* the peer of a connection is this person */
static Bool samePerson(int fd)
{
#if defined(SO_PEERCRED) && defined(__linux__)
	struct ucred cred;
	socklen_t len = sizeof(cred);

	return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && cred.uid == getuid();
#else
	uid_t uid;
	gid_t gid;

	return getpeereid(fd, &uid, &gid) == 0 && uid == getuid();
#endif
}

Bool control_handoff(void)
{
	char *path = control_path(), *answer, *talk = wstrdup(""), *more;
	struct sockaddr_un a;
	int fd, i;
	Bool ok;

	if (path == NULL || !fillAddress(&a, path)) {
		wfree(path);
		wfree(talk);
		return False;
	}
	wfree(path);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || !samePerson(fd)) {
		if (fd >= 0)
			close(fd);
		wfree(talk);
		return False;	/* no daemon of the login waits */
	}
	for (i = 0; passed[i]; i++) {
		const char *v = getenv(passed[i]);

		if (v && *v && !strchr(v, '\n')) {
			more = wstrprintf("%s%s=%s\n", talk, passed[i], v);
			wfree(talk);
			talk = more;
		}
	}
	more = wstrprintf("%s\n", talk);
	wfree(talk);
	ok = writeAll(fd, more, strlen(more));
	wfree(more);
	answer = ok ? readTalk(fd, ANSWER_TIMEOUT_MS) : NULL;
	close(fd);
	ok = answer && strncmp(answer, "OK", 2) == 0;
	wfree(answer);
	return ok;
}

int control_accept(int listener)
{
	int fd = accept(listener, NULL, NULL);
	char *talk, *line, *save = NULL;

	if (fd < 0)
		return -1;
	if (!samePerson(fd) || (talk = readTalk(fd, IO_TIMEOUT_MS)) == NULL) {
		close(fd);
		return -1;
	}
	for (line = strtok_r(talk, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *eq = strchr(line, '=');
		int i;

		if (eq == NULL)
			continue;
		*eq = 0;
		for (i = 0; passed[i]; i++)
			if (strcmp(line, passed[i]) == 0)
				setenv(line, eq + 1, 1);
	}
	wfree(talk);
	return fd;
}

void control_answer(int fd, Bool ok)
{
	if (fd < 0)
		return;
	writeAll(fd, ok ? "OK\n" : "NO\n", 3);
	close(fd);
}
