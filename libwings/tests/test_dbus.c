/*
 * test_dbus.c -- the connection to the session bus (dbus.c)
 *
 * A dbus-daemon of its own (skipped where the system has none). A call of
 * megabytes, as a notification with its picture in it (image-data), is
 * read whole, and the connection goes on: one that could not be read lost
 * the connection, and the service on it (the notifications of a session,
 * all of them, until it ended). The connection is not handed down to the
 * programs started after: one of them would hold its names after we let
 * them go, and nobody would answer there.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <WINGs/WINGs.h>

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAME "org.wings.Test"
#define BIG (3u << 20)

static char work[256], address[512];
static pid_t busPid = -1;

static Bool startBus(void)
{
	char socket[300], config[300], arg[sizeof(config) + 16];
	FILE *f;
	struct stat st;
	int i;

	snprintf(work, sizeof(work), "/tmp/wings-dbus-%ld", (long)getpid());
	mkdir(work, 0700);
	snprintf(socket, sizeof(socket), "%s/bus", work);
	snprintf(address, sizeof(address), "unix:path=%s", socket);
	snprintf(config, sizeof(config), "%s/bus.conf", work);
	if ((f = fopen(config, "w")) == NULL)
		return False;
	fprintf(f, "<busconfig><type>session</type><listen>%s</listen><policy context=\"default\">"
		   "<allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/>"
		   "</policy></busconfig>\n", address);
	fclose(f);
	snprintf(arg, sizeof(arg), "--config-file=%s", config);
	busPid = fork();
	if (busPid == 0) {
		execlp("dbus-daemon", "dbus-daemon", "--nofork", arg, (char *)NULL);
		_exit(127);
	}
	for (i = 0; i < 400 && stat(socket, &st) != 0; i++) {
		struct timespec step = { 0, 5000000 };

		nanosleep(&step, NULL);
	}
	setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
	return stat(socket, &st) == 0;
}

/* the next call that comes to bus, within 5 s; NULL: none */
static WMDBusMessage *nextCall(WMDBus *bus)
{
	time_t end = time(NULL) + 5;

	while (time(NULL) < end) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		WMDBusMessage *m;

		if (WMDBusQueued(bus) == 0 && poll(&pfd, 1, 500) <= 0)
			continue;
		if ((m = WMDBusRead(bus)) == NULL)
			return NULL;
		if (WMDBusMessageIsCall(m))
			return m;
		WMDBusFreeMessage(m);
	}
	return NULL;
}

/* a call of text to the test's service, sent from client */
static unsigned call(WMDBus *client, const char *member, const char *text)
{
	WMPropList *s = WMCreatePLString(text), *args = WMCreatePLArray(s, NULL);
	unsigned serial = WMDBusCall(client, NAME, "/org/wings/Test", NAME, member, "s", args);

	WMReleasePropList(args);
	WMReleasePropList(s);
	return serial;
}

static void testBigMessage(void)
{
	WMDBus *service = WMDBusOpenSession(), *client = WMDBusOpenSession();
	WMDBusMessage *m;
	WMPropList *args;
	char *big;

	CHECK(service != NULL && client != NULL);
	if (service == NULL || client == NULL)
		return;
	CHECK(WMDBusRequestName(service, NAME));
	big = wmalloc(BIG + 1);
	memset(big, 'x', BIG);
	big[BIG] = 0;
	CHECK(call(client, "Big", big) != 0);
	m = nextCall(service);
	CHECK(m != NULL);
	if (m) {
		CHECK(strcmp(WMDBusMessageMember(m), "Big") == 0);
		args = WMDBusMessageArguments(m);
		CHECK(args && WMGetPropListItemCount(args) == 1 &&
		      strlen(WMGetFromPLString(WMGetFromPLArray(args, 0))) == BIG);
		if (args)
			WMReleasePropList(args);
		WMDBusFreeMessage(m);
	}
	/* and the connection goes on */
	CHECK(call(client, "Small", "after") != 0);
	m = nextCall(service);
	CHECK(m != NULL && strcmp(WMDBusMessageMember(m), "Small") == 0);
	if (m)
		WMDBusFreeMessage(m);
	wfree(big);
	WMDBusClose(client);
	WMDBusClose(service);
}

static void testNotInherited(void)
{
	WMDBus *bus = WMDBusOpenSession();
	int flags;

	CHECK(bus != NULL);
	if (bus == NULL)
		return;
	flags = fcntl(WMDBusFD(bus), F_GETFD);
	CHECK(flags >= 0 && (flags & FD_CLOEXEC));
	WMDBusClose(bus);
}

int main(void)
{
	if (system("command -v dbus-daemon >/dev/null 2>&1") != 0) {
		printf("%-30s skipped: no dbus-daemon\n", __FILE__);
		return 0;
	}
	if (!startBus()) {
		printf("%-30s skipped: dbus-daemon did not start\n", __FILE__);
		return 0;
	}
	RUN(testBigMessage);
	RUN(testNotInherited);
	if (busPid > 0) {
		kill(busPid, SIGTERM);
		waitpid(busPid, NULL, 0);
	}
	{
		char cmd[PATH_MAX + 16];

		snprintf(cmd, sizeof(cmd), "rm -rf %s", work);
		if (system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", work);
	}
	return testsDone();
}
