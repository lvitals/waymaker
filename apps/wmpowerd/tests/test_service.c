/*
 * test_service.c -- wmpowerd on a bus of the test's own, as the programs see it
 *
 * A dbus-daemon of its own (skipped where the system has none), wmpowerd
 * on it over a /sys of the test's (--root), and the test as both the
 * programs that ask and polkit that answers: refused, then allowed; the
 * profile changed in /sys and kept in the state; holds taken, let go by
 * their owner, by the person choosing a profile and by their program
 * leaving the bus; PropertiesChanged and ProfileReleased heard; the
 * profile put back when the service starts again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WCmdRun.h>
#include "test.h"

#include <errno.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WORK "tests/service.tmp"
#define DIR_MODE 0700
#define VALUE_SIZE 256

#define TIMEOUT_MS 5000	/* the longest any answer may take */
#define WAIT_STEP_MS 20	/* between two looks at what is being waited for */
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000L

#define NAME "org.freedesktop.UPower.PowerProfiles"
#define OBJECT "/org/freedesktop/UPower/PowerProfiles"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define BUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define POLKIT "org.freedesktop.PolicyKit1"
#define POLKIT_ALLOW_USER_INTERACTION "1"
#define ACCESS_DENIED "org.freedesktop.DBus.Error.AccessDenied"

#define GOVERNOR "/sys/devices/system/cpu/cpufreq/policy0/scaling_governor"
#define PLATFORM "/sys/firmware/acpi/platform_profile"

static char work[PATH_MAX], address[PATH_MAX + 16];
static pid_t busPid = -1, servicePid = -1;

/* what the test, as polkit and as a listener, saw */
static struct {
	Bool allow;	/* polkit's answer */
	int asked;	/* CheckAuthorization calls */
	char action[VALUE_SIZE], flags[VALUE_SIZE];
	char active[VALUE_SIZE];	/* ActiveProfile of the last PropertiesChanged that had it */
	int holdsChanged;	/* PropertiesChanged with ActiveProfileHolds */
	int released;	/* ProfileReleased */
} seen;

/* --- files and time ----------------------------------------------------------------------- */

/* first and second joined; False when they would not fit */
static Bool joined(char *out, size_t size, const char *first, const char *second)
{
	int n = snprintf(out, size, "%s%s", first, second);

	return n >= 0 && (size_t)n < size;
}

/* a path under the test's directory */
static Bool inWork(char *out, size_t size, const char *rest)
{
	return joined(out, size, work, rest);
}

static void makeDirs(const char *path)
{
	char partial[PATH_MAX];
	size_t i;

	for (i = 1; path[i]; i++)
		if (path[i] == '/') {
			memcpy(partial, path, i);
			partial[i] = 0;
			mkdir(partial, DIR_MODE);
		}
	mkdir(path, DIR_MODE);
}

static void put(const char *relative, const char *value)
{
	char path[PATH_MAX], dir[PATH_MAX], *slash;
	FILE *f;

	if (!inWork(dir, sizeof(dir), "/root") || !joined(path, sizeof(path), dir, relative))
		return;
	snprintf(dir, sizeof(dir), "%s", path);
	if ((slash = strrchr(dir, '/')) != NULL) {
		*slash = 0;
		makeDirs(dir);
	}
	if ((f = fopen(path, "w")) != NULL) {
		fprintf(f, "%s\n", value);
		fclose(f);
	}
}

static const char *readFile(const char *path)
{
	static char value[VALUE_SIZE];
	FILE *f = fopen(path, "r");

	value[0] = 0;
	if (f) {
		if (fgets(value, sizeof(value), f) == NULL)
			value[0] = 0;
		fclose(f);
	}
	value[strcspn(value, "\n")] = 0;
	return value;
}

static const char *sysValue(const char *relative)
{
	char path[PATH_MAX], root[PATH_MAX];

	if (!inWork(root, sizeof(root), "/root") || !joined(path, sizeof(path), root, relative))
		return "";
	return readFile(path);
}

/* the state file holds the profile's name */
static Bool stateHas(const char *profile)
{
	char path[PATH_MAX];
	WMPropList *state, *key, *value;
	Bool has;

	if (!inWork(path, sizeof(path), "/state/state") || (state = WMReadPropListFromFile(path)) == NULL)
		return False;
	key = WMCreatePLString("Profile");
	value = WMGetFromPLDictionary(state, key);
	has = value && WMIsPLString(value) && strcmp(WMGetFromPLString(value), profile) == 0;
	WMReleasePropList(key);
	WMReleasePropList(state);
	return has;
}

static long nowMs(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long)t.tv_sec * MS_PER_SECOND + t.tv_nsec / NS_PER_MS;
}

static void waitStep(void)
{
	struct timespec t = { 0, WAIT_STEP_MS * NS_PER_MS };

	nanosleep(&t, NULL);
}

static void removeTree(const char *path)
{
	char command[PATH_MAX + 16];

	snprintf(command, sizeof(command), "rm -rf %s", path);
	if (system(command) != 0)
		fprintf(stderr, "could not remove %s\n", path);
}

/* --- the processes ------------------------------------------------------------------------ */

static pid_t spawn(char *const argv[])
{
	pid_t pid = fork();

	if (pid == 0) {
		setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);
		execvp(argv[0], argv);
		_exit(127);
	}
	return pid;
}

static void stop(pid_t *pid, int *status)
{
	int st = 0;

	if (*pid <= 0)
		return;
	kill(*pid, SIGTERM);
	waitpid(*pid, &st, 0);
	if (status)
		*status = st;
	*pid = -1;
}

static Bool startBus(void)
{
	char socket[PATH_MAX], config[sizeof(address) + sizeof("--address=")];
	char *argv[] = { "dbus-daemon", "--session", "--nofork", NULL, NULL };
	struct stat st;
	long deadline = nowMs() + TIMEOUT_MS;

	int n;

	if (!inWork(socket, sizeof(socket), "/bus"))
		return False;
	snprintf(address, sizeof(address), "unix:path=%s", socket);
	n = snprintf(config, sizeof(config), "--address=%s", address);
	if (n < 0 || (size_t)n >= sizeof(config))
		return False;
	argv[3] = config;
	busPid = spawn(argv);
	while (stat(socket, &st) != 0 && nowMs() < deadline)
		waitStep();
	return stat(socket, &st) == 0;
}

/* a group of no one: polkit asked, whatever groups the one running the tests is in */
#define NOBODY_GROUP "wmpowerd-test-none"

/* group: whose members may without polkit */
static void startService(const char *group)
{
	char root[PATH_MAX], state[PATH_MAX];
	char *argv[] = { "./wmpowerd", "--root", root, "--state-dir", state, "--group", (char *)group, NULL };

	if (inWork(root, sizeof(root), "/root") && inWork(state, sizeof(state), "/state"))
		servicePid = spawn(argv);
}

/* the group of the one running the tests: they are of it as the operator group's members are */
static const char *ownGroup(void)
{
	const struct group *gr = getgrgid(getgid());

	return gr ? gr->gr_name : NOBODY_GROUP;
}

/* --- the bus, as the programs and as polkit ------------------------------------------------- */

static const char *argString(WMPropList *args, int index)
{
	WMPropList *v = args && index < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, index) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *strings(const char *first, ...);

static void answerPolkit(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call), *result, *details, *reply;

	seen.asked++;
	snprintf(seen.action, sizeof(seen.action), "%s", argString(args, 1) ? argString(args, 1) : "");
	snprintf(seen.flags, sizeof(seen.flags), "%s", argString(args, 3) ? argString(args, 3) : "");
	if (args)
		WMReleasePropList(args);
	/* (bba{ss}): authorized, challenged, no details */
	result = strings(seen.allow ? "YES" : "NO", "NO", NULL);
	details = WMCreatePLDictionary(NULL, NULL);
	WMAddToPLArray(result, details);
	WMReleasePropList(details);
	reply = WMCreatePLArray(result, NULL);
	WMDBusReply(bus, call, "(bba{ss})", reply);
	WMReleasePropList(reply);
	WMReleasePropList(result);
}

static void heard(WMDBusMessage *signal)
{
	const char *member = WMDBusMessageMember(signal);
	WMPropList *args = WMDBusMessageArguments(signal), *values, *key, *value;

	const char *iface = WMDBusMessageInterface(signal);

	/* each object says it: the first name's alone counted */
	if (member && iface && strcmp(member, "ProfileReleased") == 0 && strcmp(iface, NAME) == 0) {
		seen.released++;
	} else if (member && strcmp(member, "PropertiesChanged") == 0 && args && argString(args, 0) &&
		   strcmp(argString(args, 0), NAME) == 0 && (values = WMGetFromPLArray(args, 1)) != NULL) {
		key = WMCreatePLString("ActiveProfile");
		value = WMGetFromPLDictionary(values, key);
		if (value && WMIsPLString(value))
			snprintf(seen.active, sizeof(seen.active), "%s", WMGetFromPLString(value));
		WMReleasePropList(key);
		key = WMCreatePLString("ActiveProfileHolds");
		if (WMGetFromPLDictionary(values, key))
			seen.holdsChanged++;
		WMReleasePropList(key);
	}
	if (args)
		WMReleasePropList(args);
}

/*
 * The messages read until the reply to serial (0: none, for the time
 * given): polkit's questions answered, the signals noted. The reply, NULL
 * when it did not come.
 */
static WMDBusMessage *await(WMDBus *bus, unsigned serial, long ms)
{
	long deadline = nowMs() + ms;

	for (;;) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		long left = deadline - nowMs();
		WMDBusMessage *msg;

		if (WMDBusQueued(bus) == 0 && (left <= 0 || poll(&pfd, 1, (int)left) <= 0))
			return NULL;
		if ((msg = WMDBusRead(bus)) == NULL)
			return NULL;
		if (WMDBusMessageIsCall(msg) && WMDBusMessageMember(msg) &&
		    strcmp(WMDBusMessageMember(msg), "CheckAuthorization") == 0)
			answerPolkit(bus, msg);
		else if (WMDBusMessageIsSignal(msg))
			heard(msg);
		else if (serial != 0 && WMDBusMessageReplySerial(msg) == serial)
			return msg;
		WMDBusFreeMessage(msg);
	}
}

/* the signals that came meanwhile */
static void settle(WMDBus *bus)
{
	await(bus, 0, WAIT_STEP_MS * 5);
}

static WMPropList *strings(const char *first, ...)
{
	WMPropList *args = WMCreatePLArray(NULL);
	va_list ap;
	const char *s;

	va_start(ap, first);
	for (s = first; s; s = va_arg(ap, const char *)) {
		WMPropList *v = WMCreatePLString(s);

		WMAddToPLArray(args, v);
		WMReleasePropList(v);
	}
	va_end(ap);
	return args;
}

/* a call and its reply; *error the error's name, "" when it went well */
static WMPropList *ask(WMDBus *bus, const char *iface, const char *member, const char *signature, WMPropList *args,
		       char *error, size_t size)
{
	unsigned serial = WMDBusCallInteractive(bus, NAME, OBJECT, iface, member, signature, args);
	WMDBusMessage *reply = serial ? await(bus, serial, TIMEOUT_MS) : NULL;
	WMPropList *out = NULL;

	if (args)
		WMReleasePropList(args);
	snprintf(error, size, "%s", reply == NULL ? "no reply" : "");
	if (reply && WMDBusMessageIsError(reply)) {
		WMPropList *text = WMDBusMessageArguments(reply);

		/* the error's name is not given by libwings: its text says enough for the checks */
		snprintf(error, size, "%s", argString(text, 0) ? argString(text, 0) : "error");
		if (text)
			WMReleasePropList(text);
	} else if (reply) {
		out = WMDBusMessageArguments(reply);
	}
	WMDBusFreeMessage(reply);
	return out;
}

static const char *activeProfile(WMDBus *bus)
{
	static char value[VALUE_SIZE];
	char error[VALUE_SIZE];
	WMPropList *out = ask(bus, PROPERTIES, "Get", "ss", strings(NAME, "ActiveProfile", NULL), error, sizeof(error));

	snprintf(value, sizeof(value), "%s", argString(out, 0) ? argString(out, 0) : error);
	if (out)
		WMReleasePropList(out);
	return value;
}

/* Set ActiveProfile; "" when done, else the error's text */
static const char *setProfile(WMDBus *bus, const char *profile)
{
	static char error[VALUE_SIZE];
	WMPropList *args = strings(NAME, "ActiveProfile", NULL);
	WMPropList *name = WMCreatePLString(profile), *value = WMDBusVariant("s", name), *out;

	WMAddToPLArray(args, value);
	WMReleasePropList(value);
	WMReleasePropList(name);
	out = ask(bus, PROPERTIES, "Set", "ssv", args, error, sizeof(error));
	if (out)
		WMReleasePropList(out);
	return error;
}

static unsigned holdProfile(WMDBus *bus, const char *profile)
{
	char error[VALUE_SIZE];
	WMPropList *out = ask(bus, NAME, "HoldProfile", "sss", strings(profile, "a test", "org.waymaker.Test", NULL),
			      error, sizeof(error));
	unsigned cookie = argString(out, 0) ? (unsigned)strtoul(argString(out, 0), NULL, 10) : 0;

	if (out)
		WMReleasePropList(out);
	return cookie;
}

static Bool releaseProfile(WMDBus *bus, unsigned cookie)
{
	char error[VALUE_SIZE], text[VALUE_SIZE];
	WMPropList *out;

	snprintf(text, sizeof(text), "%u", cookie);
	out = ask(bus, NAME, "ReleaseProfile", "u", strings(text, NULL), error, sizeof(error));
	if (out)
		WMReleasePropList(out);
	return *error == 0;
}

/* a call to the bus itself with one string, not waited for: its serial */
static unsigned callBus(WMDBus *bus, const char *member, const char *arg)
{
	WMPropList *args = strings(arg, NULL);
	unsigned serial = WMDBusCall(bus, BUS, BUS_PATH, BUS, member, "s", args);

	WMReleasePropList(args);
	return serial;
}

/* the service answers on the bus */
static Bool serviceUp(WMDBus *bus)
{
	long deadline = nowMs() + TIMEOUT_MS;

	while (nowMs() < deadline) {
		unsigned serial = callBus(bus, "NameHasOwner", NAME);
		WMDBusMessage *reply = serial ? await(bus, serial, TIMEOUT_MS) : NULL;
		WMPropList *out = reply ? WMDBusMessageArguments(reply) : NULL;
		Bool up = argString(out, 0) && strcmp(argString(out, 0), "YES") == 0;

		if (out)
			WMReleasePropList(out);
		WMDBusFreeMessage(reply);
		if (up)
			return True;
		waitStep();
	}
	return False;
}

static void listen(WMDBus *bus)
{
	callBus(bus, "AddMatch", "type='signal',interface='" PROPERTIES "',member='PropertiesChanged'");
	callBus(bus, "AddMatch", "type='signal',member='ProfileReleased'");
	settle(bus);
}

/* --- the test --------------------------------------------------------------------------------- */

static void makeComputer(void)
{
	put(GOVERNOR, "performance");
	put("/sys/devices/system/cpu/cpufreq/policy0/scaling_available_governors",
	    "conservative ondemand powersave performance schedutil");
	put(PLATFORM, "performance");
	put("/sys/firmware/acpi/platform_profile_choices", "low-power balanced performance");
}

static void testService(void)
{
	WMDBus *bus, *other;
	unsigned cookie;
	int status = -1, asked;

	CHECK(startBus());
	setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
	bus = WMDBusOpenSession();
	CHECK(bus != NULL);
	if (bus == NULL)
		return;
	CHECK(WMDBusRequestName(bus, POLKIT));
	listen(bus);

	/* started: the person's profile, balanced the first time, put on the computer */
	startService(NOBODY_GROUP);
	CHECK(serviceUp(bus));
	CHECK_STR(activeProfile(bus), "balanced");
	CHECK_STR(sysValue(GOVERNOR), "schedutil");
	CHECK_STR(sysValue(PLATFORM), "balanced");

	/* polkit refuses: nothing changes; it was asked for the switch, the person may be asked */
	seen.allow = False;
	CHECK(*setProfile(bus, "power-saver") != 0);
	CHECK_INT(seen.asked, 1);
	CHECK_STR(seen.action, "org.waymaker.powerprofiles.switch-profile");
	CHECK_STR(seen.flags, POLKIT_ALLOW_USER_INTERACTION);
	CHECK_STR(activeProfile(bus), "balanced");

	/* allowed: the computer, the state and the programs follow */
	seen.allow = True;
	CHECK_STR(setProfile(bus, "power-saver"), "");
	CHECK_STR(sysValue(GOVERNOR), "conservative");
	CHECK_STR(sysValue(PLATFORM), "low-power");
	CHECK(stateHas("power-saver"));
	settle(bus);
	CHECK_STR(seen.active, "power-saver");
	CHECK(*setProfile(bus, "turbo") != 0);

	/* a hold of performance over the person's power saver, let go by its owner */
	cookie = holdProfile(bus, "performance");
	CHECK(cookie != 0);
	CHECK_STR(seen.action, "org.waymaker.powerprofiles.hold-profile");
	CHECK_STR(activeProfile(bus), "performance");
	CHECK_STR(sysValue(GOVERNOR), "performance");
	CHECK(releaseProfile(bus, cookie));
	CHECK(!releaseProfile(bus, cookie));
	settle(bus);
	CHECK_INT(seen.released, 1);
	CHECK_STR(activeProfile(bus), "power-saver");
	CHECK_STR(sysValue(GOVERNOR), "conservative");
	CHECK_INT(holdProfile(bus, "balanced") != 0, 0);	/* balanced is not held */

	/* the person choosing lets the holds go */
	CHECK(holdProfile(bus, "performance") != 0);
	CHECK_STR(setProfile(bus, "balanced"), "");
	settle(bus);
	CHECK_INT(seen.released, 2);
	CHECK_STR(activeProfile(bus), "balanced");
	CHECK(seen.holdsChanged >= 3);

	/* a program leaving the bus lets its holds go */
	other = WMDBusOpenSession();
	CHECK(other != NULL);
	if (other) {
		Bool held;

		/* its own polkit questions go to the test's connection: answered while it waits */
		WMPropList *args = strings("power-saver", "leaving", "org.waymaker.Other", NULL);
		unsigned serial = WMDBusCall(other, NAME, OBJECT, NAME, "HoldProfile", "sss", args);
		WMDBusMessage *reply = NULL;
		long deadline = nowMs() + TIMEOUT_MS;

		while (reply == NULL && nowMs() < deadline) {
			struct pollfd pfd = { WMDBusFD(other), POLLIN, 0 };

			await(bus, 0, WAIT_STEP_MS);
			if (poll(&pfd, 1, 0) > 0) {
				reply = WMDBusRead(other);
				if (reply && WMDBusMessageReplySerial(reply) != serial) {
					WMDBusFreeMessage(reply);
					reply = NULL;
				}
			}
		}
		WMReleasePropList(args);
		held = reply != NULL && !WMDBusMessageIsError(reply);
		CHECK(held);
		WMDBusFreeMessage(reply);
		CHECK_STR(activeProfile(bus), "power-saver");
		WMDBusClose(other);
		settle(bus);
		CHECK_INT(seen.released, 3);
		CHECK_STR(activeProfile(bus), "balanced");
	}

	/* ended by its init, started again: the person's profile put back */
	CHECK_STR(setProfile(bus, "performance"), "");
	stop(&servicePid, &status);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	put(GOVERNOR, "powersave");
	startService(ownGroup());
	CHECK(serviceUp(bus));
	CHECK_STR(activeProfile(bus), "performance");
	CHECK_STR(sysValue(GOVERNOR), "performance");

	/* a member of the operator group: allowed, polkit not asked even where it would refuse */
	seen.allow = False;
	asked = seen.asked;
	CHECK_STR(setProfile(bus, "power-saver"), "");
	CHECK_INT(seen.asked, asked);
	CHECK_STR(sysValue(GOVERNOR), "conservative");

	WMDBusClose(bus);
}

int main(void)
{
	if (!cmd_have("dbus-daemon")) {
		printf("%-30s skipped: no dbus-daemon\n", __FILE__);
		return 0;
	}
	if (getcwd(work, sizeof(work)) == NULL)
		return 1;
	strncat(work, "/" WORK, sizeof(work) - strlen(work) - 1);
	removeTree(work);
	makeDirs(work);
	makeComputer();
	RUN(testService);
	stop(&servicePid, NULL);
	stop(&busPid, NULL);
	removeTree(work);
	return testsDone();
}
