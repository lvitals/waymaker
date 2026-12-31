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
#include "WINGsP.h"
#include "test.h"

#include <WINGs/WINGs.h>
#include "servicewatch.h"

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

static void countOne(void *data)
{
	(*(int *)data)++;
}

/* events handled for ms */
static void handleFor(int ms)
{
	long end = wgetmilliseconds() + ms;

	while (wgetmilliseconds() < end)
		WHandleEvents(20);
}

/* a service followed: it starts, it signals (many at once: told once), it is left in peace after, it leaves */
static void testServiceFollowed(void)
{
	WMDBus *service, *stranger = WMDBusOpenSession();
	W_ServiceWatch *w;
	int told = 0, i;

	setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);
	w = W_WatchService(NAME, 600, countOne, &told);
	CHECK(w != NULL && stranger != NULL);
	if (w == NULL || stranger == NULL)
		return;
	handleFor(300);
	CHECK_INT(told, 0);	/* nothing of the service yet */
	service = WMDBusOpenSession();
	CHECK(WMDBusRequestName(service, NAME));
	handleFor(400);
	CHECK_INT(told, 1);
	for (i = 0; i < 100; i++)
		WMDBusSignal(service, "/org/wings/Test", NAME, "Changed", "", NULL);
	handleFor(250);
	CHECK_INT(told, 1);	/* too soon after the last */
	handleFor(500);
	CHECK_INT(told, 2);
	handleFor(700);
	CHECK_INT(told, 2);	/* and quiet when nothing changes */
	WMDBusSignal(stranger, "/org/wings/Test", NAME, "Changed", "", NULL);
	handleFor(300);
	CHECK_INT(told, 2);	/* of another program */
	WMDBusClose(service);
	handleFor(400);
	CHECK_INT(told, 3);
	W_UnwatchService(w);
	WMDBusClose(stranger);
}

static void devicesTold(const W_DeviceAnswer *answer, void *data)
{
	*(int *)data = answer->error ? 1 : 2;
}

/*
 * UDisks2's package removed while its daemon runs: the bus refuses the mount
 * (its policy is gone), and the disks it listed are known no more
 */
static void testDisksRemoved(WMDBus *service)
{
	static const char disk[] = "{\"/disk\" = {\"org.freedesktop.UDisks2.Block\" = {IdLabel = USB;};"
				   "\"org.freedesktop.UDisks2.Filesystem\" = {IdLabel = USB;};};}";
	WMPropList *objects = WMCreatePropListFromDescription(disk), *args = WMCreatePLArray(objects, NULL);
	WMDBusMessage *call;
	int answered = 0;

	W_DevicesAskAgain(devicesTold, &answered);
	call = nextCall(service);
	CHECK(call != NULL);
	if (call) {
		WMDBusReply(service, call, "a{oa{sa{sv}}}", args);
		WMDBusFreeMessage(call);
	}
	WMReleasePropList(args);
	WMReleasePropList(objects);
	handleFor(300);
	CHECK_INT(answered, 2);
	CHECK(W_Devices() != NULL);
	if (W_Devices() == NULL)
		return;
	answered = 0;
	W_DeviceMount(WMGetFromArray(W_Devices(), 0), False, devicesTold, &answered);
	call = nextCall(service);
	CHECK(call != NULL);
	if (call) {
		WMDBusReplyError(service, call, "org.freedesktop.DBus.Error.AccessDenied", "Sender is not authorized to send message");
		WMDBusFreeMessage(call);
	}
	handleFor(300);
	CHECK_INT(answered, 1);
	CHECK(W_DevicesMissing() != NULL && W_Devices() == NULL);
}

static void writeFile(const char *root, const char *name, const char *text)
{
	char *path = wstrprintf("%s/%s", root, name), *slash = strrchr(path, '/');
	FILE *f;

	*slash = 0;
	wmkdirhier(path);
	*slash = '/';
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	wfree(path);
}

/* a disk as the kernel and udev tell it: where in /sys, its number, udev's lines */
static void writeDisk(const char *root, const char *sys, const char *number, const char *udev)
{
	char *name = wstrprintf("%s/partition", sys), *link = wstrprintf("%s/sys/dev/block/%s", root, number);
	char *target = wstrprintf("%s/%s", root, sys), *dir = wstrprintf("%s/sys/dev/block", root);

	writeFile(root, name, "1\n");
	wfree(name);
	name = wstrprintf("%s/size", sys);
	writeFile(root, name, "31250000\n");
	wfree(name);
	wmkdirhier(dir);
	CHECK(symlink(target, link) == 0);
	name = wstrprintf("run/udev/data/b%s", number);
	writeFile(root, name, udev);
	wfree(name);
	wfree(link);
	wfree(target);
	wfree(dir);
}

/* without UDisks2 the disks are udev's: named, where they are mounted, those of the system left out */
static void testDisksOfUdev(void)
{
	static const char fs[] = "E:ID_FS_USAGE=filesystem\n";
	static char root[PATH_MAX];
	WMArray *list;
	W_Device *d;

	snprintf(root, sizeof(root), "%s/system", work);
	writeDisk(root, "sys/devices/pci/usb5/block/sda/sda1", "8:1", "E:ID_FS_LABEL_ENC=My\\x20Disk\nE:ID_FS_USAGE=filesystem\n");
	writeDisk(root, "sys/devices/pci/usb5/block/sda/sda2", "8:2", fs);
	writeDisk(root, "sys/devices/pci/usb5/block/sda/sda3", "8:3", "E:ID_FS_USAGE=other\n");
	writeDisk(root, "sys/devices/pci/nvme/block/nvme0n1/nvme0n1p2", "259:2", fs);	/* inside the computer */
	writeDisk(root, "sys/devices/pci/usb6/block/sdb/sdb1", "8:17", fs);	/* the system started from it */
	writeFile(root, "proc/self/mountinfo",
		  "60 1 0:33 / / rw shared:1 - btrfs /dev/sdb1 rw\n61 60 8:2 / /mnt/a\\040b rw shared:2 - ext4 /dev/sda2 rw\n");
	W_DevicesSystemRoot(root);
	W_DevicesAskAgain(NULL, NULL);
	handleFor(300);
	CHECK(W_DevicesMissing() != NULL && !W_DevicesUnknown());
	list = W_Devices();
	CHECK_INT(list ? (int)WMGetArrayItemCount(list) : 0, 2);
	if (list && WMGetArrayItemCount(list) == 2) {
		d = WMGetFromArray(list, 0);
		CHECK_STR(d->label, "My Disk");
		CHECK_STR(d->object, "/org/freedesktop/UDisks2/block_devices/sda1");
		CHECK(d->mountPoint == NULL);
		d = WMGetFromArray(list, 1);
		CHECK(strstr(d->label, "16 GB") != NULL);	/* no name: its size, in the language of the tests */
		CHECK(d->mountPoint && strcmp(d->mountPoint, "/mnt/a b") == 0);
	}
#ifdef W_HAVE_INOTIFY
	{
		/* one unplugged: seen */
		char *gone = wstrprintf("%s/run/udev/data/b8:1", root);

		CHECK(unlink(gone) == 0);
		wfree(gone);
		handleFor(600);
		list = W_Devices();
		CHECK_INT(list ? (int)WMGetArrayItemCount(list) : 0, 1);
	}
#endif
	W_DevicesSystemRoot("/nonexistent");
}

/* no UDisks2 on the bus: said missing, asked again when told to; it comes: its disks are asked for */
static void testDisksMissing(void)
{
	WMDBus *service;
	WMDBusMessage *call;
	WMPropList *none, *args;
	int told = 0, answered = 0;

	setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);
	W_DevicesSystemRoot("/nonexistent");	/* no udev */
	W_DevicesWatch(countOne, &told);
	CHECK(W_DevicesMissing() == NULL);	/* not answered yet */
	handleFor(300);
	CHECK(W_DevicesMissing() != NULL && W_Devices() == NULL);
	CHECK_INT(told, 1);
	W_DevicesAskAgain(devicesTold, &answered);
	handleFor(300);
	CHECK_INT(answered, 1);
	CHECK(W_DevicesMissing() != NULL && W_DevicesUnknown());
	testDisksOfUdev();
	service = WMDBusOpenSession();
	CHECK(service && WMDBusRequestName(service, "org.freedesktop.UDisks2"));
	if (service == NULL)
		return;
	handleFor(300);
	call = nextCall(service);
	CHECK(call != NULL);
	if (call) {
		none = WMCreatePLDictionary(NULL, NULL);
		args = WMCreatePLArray(none, NULL);
		WMDBusReply(service, call, "a{oa{sa{sv}}}", args);
		WMReleasePropList(args);
		WMReleasePropList(none);
		WMDBusFreeMessage(call);
	}
	handleFor(300);
	CHECK(W_DevicesMissing() == NULL && W_Devices() == NULL);	/* there, with no disk */
	testDisksRemoved(service);
	W_DevicesForget(&told);
	WMDBusClose(service);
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
	RUN(testServiceFollowed);
	RUN(testDisksMissing);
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
