/*
 * wmpowerd -- the power profiles of the computer on the system bus
 *
 * power-profiles-daemon's interface, served the same: Waymaker's WPrefs and
 * idle screen, and any other program that speaks it, read and change the
 * profile through it, and none of them needs TLP or power-profiles-daemon.
 * Both names of the interface, each on its own object:
 *
 *   org.freedesktop.UPower.PowerProfiles   /org/freedesktop/UPower/PowerProfiles
 *   net.hadess.PowerProfiles               /net/hadess/PowerProfiles (before 0.20)
 *
 * Properties: ActiveProfile (read and written), Profiles, ActiveProfileHolds,
 * PerformanceDegraded, PerformanceInhibited, Actions, ActionsInfo, Version,
 * BatteryAware (read and written); methods HoldProfile, ReleaseProfile,
 * SetActionEnabled; signal ProfileReleased; PropertiesChanged as each
 * changes. Introspectable and Peer too.
 *
 * Who may change it: root and the operator group (as with shutdown(8) and
 * the ACPI device on the BSDs, where no session tracker tells polkit who
 * is at the seat), else whom polkit allows (the person of the active
 * session: org.waymaker.powerprofiles.switch-profile and hold-profile),
 * asked without waiting so the service keeps answering while polkit's
 * agent asks for a password. The person's profile and BatteryAware are kept in the
 * state directory and put back when the service starts. On battery
 * (UPower's OnBattery) the balanced profile saves more, unless
 * BatteryAware is off.
 *
 *   wmpowerd [--state-dir DIR] [--root DIR]   started by the bus or by the system's init
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmpowerd.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <syslog.h>
#include <unistd.h>

#ifndef WMPOWERD_VERSION
#define WMPOWERD_VERSION "0.1"
#endif
#ifndef WMPOWERD_STATE_DIR
#define WMPOWERD_STATE_DIR "/var/lib/wmpowerd"
#endif

#define PROGRAM "wmpowerd"
#define STATE_FILE "state"
#define STATE_DIR_MODE 0755
#define STATE_PROFILE "Profile"
#define STATE_BATTERY_AWARE "BatteryAware"

#define BUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define BUS_IFACE "org.freedesktop.DBus"
#define PROPERTIES_IFACE "org.freedesktop.DBus.Properties"
#define INTROSPECTABLE_IFACE "org.freedesktop.DBus.Introspectable"
#define PEER_IFACE "org.freedesktop.DBus.Peer"

#define POLKIT "org.freedesktop.PolicyKit1"
#define POLKIT_PATH "/org/freedesktop/PolicyKit1/Authority"
#define POLKIT_IFACE "org.freedesktop.PolicyKit1.Authority"
#define POLKIT_SUBJECT_KIND "system-bus-name"
#define POLKIT_ALLOW_USER_INTERACTION 1u
#define ACTION_SWITCH "org.waymaker.powerprofiles.switch-profile"
#define ACTION_HOLD "org.waymaker.powerprofiles.hold-profile"

#define UPOWER "org.freedesktop.UPower"
#define UPOWER_PATH "/org/freedesktop/UPower"
#define UPOWER_ON_BATTERY "OnBattery"

#define ERROR_ACCESS_DENIED "org.freedesktop.DBus.Error.AccessDenied"
#define ERROR_INVALID_ARGS "org.freedesktop.DBus.Error.InvalidArgs"
#define ERROR_UNKNOWN_METHOD "org.freedesktop.DBus.Error.UnknownMethod"
#define ERROR_UNKNOWN_OBJECT "org.freedesktop.DBus.Error.UnknownObject"
#define ERROR_UNKNOWN_INTERFACE "org.freedesktop.DBus.Error.UnknownInterface"
#define ERROR_UNKNOWN_PROPERTY "org.freedesktop.DBus.Error.UnknownProperty"
#define ERROR_READ_ONLY "org.freedesktop.DBus.Error.PropertyReadOnly"
#define ERROR_FAILED "org.freedesktop.DBus.Error.Failed"

#define ROOT_UID 0
#define OPERATOR_GROUP "operator"	/* its members may change the profile without polkit */
#define PL_YES "YES"
#define PL_NO "NO"
#define DRIVER_MULTIPLE "multiple"	/* the deprecated Driver of a profile both drivers give */

#define MACHINE_ID_SIZE 64	/* 32 hexadecimal digits, the line's end and room */
static const char *const machineIdFiles[] = { "/etc/machine-id", "/var/lib/dbus/machine-id",
					      "/var/db/dbus/machine-id" };

/* the two names of the interface, each on its own object */
static const struct {
	const char *name, *path;
} services[] = {
	{ "org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles" },
	{ "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles" },
};

#define SERVICE_COUNT ((int)(sizeof(services) / sizeof(services[0])))

/* the properties, in the order GetAll and the introspection give them */
enum {
	PROP_ACTIVE_PROFILE,
	PROP_PERFORMANCE_INHIBITED,
	PROP_PERFORMANCE_DEGRADED,
	PROP_PROFILES,
	PROP_ACTIONS,
	PROP_ACTIONS_INFO,
	PROP_ACTIVE_PROFILE_HOLDS,
	PROP_VERSION,
	PROP_BATTERY_AWARE,
	PROP_COUNT
};

#define PROP_BIT(p) (1u << (unsigned)(p))

static const struct {
	const char *name, *signature;
	Bool writable;
} properties[PROP_COUNT] = {
	[PROP_ACTIVE_PROFILE] = { "ActiveProfile", "s", True },
	[PROP_PERFORMANCE_INHIBITED] = { "PerformanceInhibited", "s", False },
	[PROP_PERFORMANCE_DEGRADED] = { "PerformanceDegraded", "s", False },
	[PROP_PROFILES] = { "Profiles", "aa{sv}", False },
	[PROP_ACTIONS] = { "Actions", "as", False },
	[PROP_ACTIONS_INFO] = { "ActionsInfo", "aa{sv}", False },
	[PROP_ACTIVE_PROFILE_HOLDS] = { "ActiveProfileHolds", "aa{sv}", False },
	[PROP_VERSION] = { "Version", "s", False },
	[PROP_BATTERY_AWARE] = { "BatteryAware", "b", True },
};

/* Profiles lists them as power-profiles-daemon does: from the lowest */
static const WMPowerProfile profileOrder[] = { WMPowerProfileSaver, WMPowerProfileBalanced, WMPowerProfilePerformance };

/* --- a change asked, waiting for its authorization ----------------------------------- */

typedef enum { ASK_SWITCH, ASK_BATTERY_AWARE, ASK_HOLD } Asked;

/* who asked, as the bus knows them (their user), then polkit's answer */
typedef enum { STAGE_USER, STAGE_POLKIT } Stage;

typedef struct Request {
	WMDBusMessage *call;	/* answered once authorized or refused */
	Asked asked;
	WMPowerProfile profile;	/* ASK_SWITCH, ASK_HOLD */
	Bool batteryAware;	/* ASK_BATTERY_AWARE */
	char *reason, *applicationId;	/* ASK_HOLD */
	Stage stage;
	unsigned serial;	/* the call whose reply moves it on */
	struct Request *next;
} Request;

static struct {
	WMDBus *bus;
	Hardware hw;
	Choice choice;
	Bool onBattery;	/* UPower says so */
	Bool applied;	/* the computer was put in a profile once */
	WMPowerProfile appliedProfile;
	Bool appliedOnBattery;
	char *upowerOwner;	/* UPower's connection: its signals alone are heard */
	unsigned upowerOwnerSerial, onBatterySerial;
	Request *requests;
	const char *stateDir;
	const char *operatorGroup;	/* who may without polkit, besides root */
	int signalPipe[2];
} d = { .signalPipe = { -1, -1 } };

/* --- property lists ------------------------------------------------------------------- */

static WMPropList *plBool(Bool value)
{
	return WMCreatePLString(value ? PL_YES : PL_NO);
}

/* at most 3 decimal digits a byte, and the end */
#define NUMBER_TEXT_SIZE (sizeof(unsigned) * 3 + 1)

static WMPropList *plNumber(unsigned value)
{
	char text[NUMBER_TEXT_SIZE];

	snprintf(text, sizeof(text), "%u", value);
	return WMCreatePLString(text);
}

/* a variant of that type holding value, which it takes */
static WMPropList *variantOf(const char *signature, WMPropList *value)
{
	WMPropList *v = WMDBusVariant(signature, value);

	WMReleasePropList(value);
	return v;
}

static void putTaken(WMPropList *dict, const char *key, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key);

	WMPutInPLDictionary(dict, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static void addTaken(WMPropList *array, WMPropList *item)
{
	WMAddToPLArray(array, item);
	WMReleasePropList(item);
}

/* the string at index of the arguments; NULL when it is not one */
static const char *argString(WMPropList *args, int index)
{
	WMPropList *v = args && index < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, index) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static Bool isYes(const char *text)
{
	return text && strcmp(text, PL_YES) == 0;
}

static Bool parseUnsigned(const char *text, unsigned *value)
{
	char *end;
	unsigned long v;

	if (text == NULL || *text == 0)
		return False;
	errno = 0;
	v = strtoul(text, &end, 10);
	if (errno != 0 || *end != 0 || v > (unsigned long)(unsigned)-1)
		return False;
	*value = (unsigned)v;
	return True;
}

/* --- the state kept between starts ------------------------------------------------------ */

static char *statePath(void)
{
	size_t size = strlen(d.stateDir) + 1 + strlen(STATE_FILE) + 1;
	char *path = wmalloc(size);

	snprintf(path, size, "%s/%s", d.stateDir, STATE_FILE);
	return path;
}

static void loadState(void)
{
	char *path = statePath();
	WMPropList *state = WMReadPropListFromFile(path), *v, *key;
	int profile;

	wfree(path);
	if (state == NULL)
		return;
	if (WMIsPLDictionary(state)) {
		key = WMCreatePLString(STATE_PROFILE);
		v = WMGetFromPLDictionary(state, key);
		WMReleasePropList(key);
		profile = v && WMIsPLString(v) ? profile_of_name(WMGetFromPLString(v)) : -1;
		if (profile >= 0 && (hardware_offered(&d.hw) & PROFILE_BIT(profile)))
			d.choice.chosen = (WMPowerProfile)profile;
		key = WMCreatePLString(STATE_BATTERY_AWARE);
		v = WMGetFromPLDictionary(state, key);
		WMReleasePropList(key);
		if (v && WMIsPLString(v))
			d.choice.batteryAware = isYes(WMGetFromPLString(v));
	}
	WMReleasePropList(state);
}

static void saveState(void)
{
	WMPropList *state = WMCreatePLDictionary(NULL, NULL);
	char *path;

	if (mkdir(d.stateDir, STATE_DIR_MODE) != 0 && errno != EEXIST)
		syslog(LOG_WARNING, "cannot make %s: %s", d.stateDir, strerror(errno));
	putTaken(state, STATE_PROFILE, WMCreatePLString(WMPowerProfileName(d.choice.chosen)));
	putTaken(state, STATE_BATTERY_AWARE, plBool(d.choice.batteryAware));
	path = statePath();
	if (!WMWritePropListToFile(state, path))
		syslog(LOG_WARNING, "cannot write %s", path);
	wfree(path);
	WMReleasePropList(state);
}

/* --- the properties ------------------------------------------------------------------- */

static int propertyOf(const char *name)
{
	int p;

	for (p = 0; name && p < PROP_COUNT; p++)
		if (strcmp(name, properties[p].name) == 0)
			return p;
	return -1;
}

static WMPropList *profilesValue(void)
{
	WMPropList *list = WMCreatePLArray(NULL);
	unsigned offered = hardware_offered(&d.hw);
	size_t i;

	for (i = 0; i < sizeof(profileOrder) / sizeof(profileOrder[0]); i++) {
		WMPowerProfile p = profileOrder[i];
		Bool cpu = (d.hw.cpu.profiles & PROFILE_BIT(p)) != 0;
		Bool platform = (d.hw.platform.profiles & PROFILE_BIT(p)) != 0;
		WMPropList *entry;

		if (!(offered & PROFILE_BIT(p)))
			continue;
		entry = WMCreatePLDictionary(NULL, NULL);
		putTaken(entry, "Profile", WMCreatePLString(WMPowerProfileName(p)));
		if (cpu)
			putTaken(entry, "CpuDriver", WMCreatePLString(d.hw.cpu.name));
		if (platform)
			putTaken(entry, "PlatformDriver", WMCreatePLString(d.hw.platform.name));
		putTaken(entry, "Driver",
			 WMCreatePLString(cpu && platform ? DRIVER_MULTIPLE : cpu ? d.hw.cpu.name : d.hw.platform.name));
		addTaken(list, entry);
	}
	return list;
}

static WMPropList *holdsValue(void)
{
	WMPropList *list = WMCreatePLArray(NULL);
	int i;

	for (i = 0; i < d.choice.count; i++) {
		const Hold *h = &d.choice.holds[i];
		WMPropList *entry = WMCreatePLDictionary(NULL, NULL);

		putTaken(entry, "ApplicationId", WMCreatePLString(h->applicationId));
		putTaken(entry, "Profile", WMCreatePLString(WMPowerProfileName(h->profile)));
		putTaken(entry, "Reason", WMCreatePLString(h->reason));
		addTaken(list, entry);
	}
	return list;
}

/* the value of a property, as a variant of its type: new */
static WMPropList *propertyValue(int p)
{
	WMPropList *value;

	switch (p) {
	case PROP_ACTIVE_PROFILE:
		value = WMCreatePLString(WMPowerProfileName(choice_active(&d.choice)));
		break;
	case PROP_PERFORMANCE_INHIBITED:	/* deprecated, always empty */
	case PROP_PERFORMANCE_DEGRADED:	/* no driver here tells why performance would be degraded */
		value = WMCreatePLString("");
		break;
	case PROP_PROFILES:
		value = profilesValue();
		break;
	case PROP_ACTIONS:	/* no actions (power-profiles-daemon's trickle charge and the like) */
	case PROP_ACTIONS_INFO:
		value = WMCreatePLArray(NULL);
		break;
	case PROP_ACTIVE_PROFILE_HOLDS:
		value = holdsValue();
		break;
	case PROP_VERSION:
		value = WMCreatePLString(PROGRAM " " WMPOWERD_VERSION);
		break;
	case PROP_BATTERY_AWARE:
		value = plBool(d.choice.batteryAware);
		break;
	default:
		return NULL;
	}
	return variantOf(properties[p].signature, value);
}

static void emitChanged(unsigned changed)
{
	int s, p;

	if (changed == 0)
		return;
	for (s = 0; s < SERVICE_COUNT; s++) {
		WMPropList *values = WMCreatePLDictionary(NULL, NULL), *args = WMCreatePLArray(NULL);

		for (p = 0; p < PROP_COUNT; p++)
			if (changed & PROP_BIT(p))
				putTaken(values, properties[p].name, propertyValue(p));
		addTaken(args, WMCreatePLString(services[s].name));
		addTaken(args, values);
		addTaken(args, WMCreatePLArray(NULL));	/* invalidated: none, the values are sent */
		WMDBusSignal(d.bus, services[s].path, PROPERTIES_IFACE, "PropertiesChanged", "sa{sv}as", args);
		WMReleasePropList(args);
	}
}

static void emitReleased(unsigned cookie)
{
	int s;

	for (s = 0; s < SERVICE_COUNT; s++) {
		WMPropList *args = WMCreatePLArray(NULL);

		addTaken(args, plNumber(cookie));
		WMDBusSignal(d.bus, services[s].path, services[s].name, "ProfileReleased", "u", args);
		WMReleasePropList(args);
	}
}

/* --- the profile in use --------------------------------------------------------------- */

static Bool savingOnBattery(void)
{
	return d.choice.batteryAware && d.onBattery;
}

/* the computer put in the profile in use when that or the battery changed; the changes said */
static void update(unsigned changed)
{
	WMPowerProfile active = choice_active(&d.choice);
	Bool battery = savingOnBattery();

	if (!d.applied || active != d.appliedProfile || battery != d.appliedOnBattery) {
		if (!hardware_apply(&d.hw, active, battery))
			syslog(LOG_WARNING, "the computer did not take all of the %s profile", WMPowerProfileName(active));
		if (d.applied && active != d.appliedProfile)
			changed |= PROP_BIT(PROP_ACTIVE_PROFILE);
		d.applied = True;
		d.appliedProfile = active;
		d.appliedOnBattery = battery;
	}
	emitChanged(changed);
}

static unsigned releaseAllHolds(void)
{
	unsigned changed = 0;

	while (d.choice.count > 0) {
		unsigned cookie = d.choice.holds[0].cookie;

		choice_release(&d.choice, cookie, NULL);
		emitReleased(cookie);
		changed = PROP_BIT(PROP_ACTIVE_PROFILE_HOLDS);
	}
	return changed;
}

/* the person's profile: the holds let go; False when the computer refused it */
static Bool choose(WMPowerProfile profile)
{
	Bool battery = savingOnBattery();
	unsigned changed = profile != choice_active(&d.choice) ? PROP_BIT(PROP_ACTIVE_PROFILE) : 0;

	if (!hardware_apply(&d.hw, profile, battery))
		return False;
	d.applied = True;
	d.appliedProfile = profile;
	d.appliedOnBattery = battery;
	d.choice.chosen = profile;
	saveState();
	update(changed | releaseAllHolds());
	return True;
}

static void setBatteryAware(Bool aware)
{
	if (aware == d.choice.batteryAware)
		return;
	d.choice.batteryAware = aware;
	saveState();
	update(PROP_BIT(PROP_BATTERY_AWARE));
}

static void setOnBattery(Bool onBattery)
{
	if (onBattery == d.onBattery)
		return;
	d.onBattery = onBattery;
	update(0);
}

static void releaseHoldsOf(const char *owner)
{
	unsigned cookie, changed = 0;

	while ((cookie = choice_hold_of(&d.choice, owner)) != 0) {
		choice_release(&d.choice, cookie, NULL);
		emitReleased(cookie);
		changed = PROP_BIT(PROP_ACTIVE_PROFILE_HOLDS);
	}
	update(changed);
}

/* --- authorization ---------------------------------------------------------------------- */

static void freeRequest(Request *r)
{
	WMDBusFreeMessage(r->call);
	wfree(r->reason);
	wfree(r->applicationId);
	wfree(r);
}

static void unlinkRequest(Request *r)
{
	Request **p;

	for (p = &d.requests; *p; p = &(*p)->next)
		if (*p == r) {
			*p = r->next;
			return;
		}
}

static Request *requestOfReply(unsigned serial)
{
	Request *r;

	for (r = d.requests; r; r = r->next)
		if (r->serial == serial)
			return r;
	return NULL;
}

/* what was asked, done and answered */
static void grant(Request *r)
{
	switch (r->asked) {
	case ASK_SWITCH:
		if (choose(r->profile))
			WMDBusReply(d.bus, r->call, "", NULL);
		else
			WMDBusReplyError(d.bus, r->call, ERROR_FAILED, "the computer did not take the profile");
		break;
	case ASK_BATTERY_AWARE:
		setBatteryAware(r->batteryAware);
		WMDBusReply(d.bus, r->call, "", NULL);
		break;
	case ASK_HOLD: {
		unsigned cookie = choice_hold(&d.choice, r->profile, r->reason, r->applicationId,
					      WMDBusMessageSender(r->call));
		WMPropList *args = WMCreatePLArray(NULL);

		addTaken(args, plNumber(cookie));
		WMDBusReply(d.bus, r->call, "u", args);
		WMReleasePropList(args);
		update(PROP_BIT(PROP_ACTIVE_PROFILE_HOLDS));
		break;
	}
	}
}

static void finish(Request *r, Bool allowed)
{
	unlinkRequest(r);
	if (allowed)
		grant(r);
	else
		WMDBusReplyError(d.bus, r->call, ERROR_ACCESS_DENIED, "not allowed to change the power profile");
	freeRequest(r);
}

/* the user is of the operator group, as their own group or as a member */
static Bool isOperator(unsigned uid)
{
	const struct passwd *pw = getpwuid((uid_t)uid);
	const struct group *gr = getgrnam(d.operatorGroup);
	char *const *member;

	if (pw == NULL || gr == NULL)
		return False;
	if (pw->pw_gid == gr->gr_gid)
		return True;
	for (member = gr->gr_mem; *member; member++)
		if (strcmp(*member, pw->pw_name) == 0)
			return True;
	return False;
}

/* polkit asked whether the caller may: ask the person through the agent when the caller lets us */
static Bool askPolkit(Request *r)
{
	const char *action = r->asked == ASK_HOLD ? ACTION_HOLD : ACTION_SWITCH;
	WMPropList *args = WMCreatePLArray(NULL), *subject = WMCreatePLArray(NULL);
	WMPropList *details = WMCreatePLDictionary(NULL, NULL);
	unsigned flags = WMDBusMessageAllowsInteraction(r->call) ? POLKIT_ALLOW_USER_INTERACTION : 0;

	addTaken(subject, WMCreatePLString(POLKIT_SUBJECT_KIND));
	putTaken(details, "name", WMCreatePLString(WMDBusMessageSender(r->call)));
	addTaken(subject, details);
	addTaken(args, subject);
	addTaken(args, WMCreatePLString(action));
	addTaken(args, WMCreatePLDictionary(NULL, NULL));
	addTaken(args, plNumber(flags));
	addTaken(args, WMCreatePLString(""));	/* no cancellation id */
	r->stage = STAGE_POLKIT;
	r->serial = WMDBusCall(d.bus, POLKIT, POLKIT_PATH, POLKIT_IFACE, "CheckAuthorization", "(sa{sv})sa{ss}us", args);
	WMReleasePropList(args);
	return r->serial != 0;
}

/* the reply that moves a request on: the caller's user, then polkit's answer */
static void requestReply(Request *r, WMDBusMessage *reply)
{
	WMPropList *args = WMDBusMessageIsError(reply) ? NULL : WMDBusMessageArguments(reply);
	unsigned uid;

	if (r->stage == STAGE_USER) {
		if (args && parseUnsigned(argString(args, 0), &uid) && (uid == ROOT_UID || isOperator(uid)))
			finish(r, True);
		else if (args == NULL || !askPolkit(r))
			finish(r, False);
	} else {
		/* (bba{ss}): authorized, challenged, details; an error: no polkit, refused */
		WMPropList *result = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;

		finish(r, result && WMIsPLArray(result) && isYes(argString(result, 0)));
	}
	if (args)
		WMReleasePropList(args);
}

/* the change waits for its authorization; the call is the request's from now on */
static void authorize(WMDBusMessage *call, Request *r)
{
	WMPropList *args = WMCreatePLArray(NULL);

	r->call = call;
	r->stage = STAGE_USER;
	addTaken(args, WMCreatePLString(WMDBusMessageSender(call) ? WMDBusMessageSender(call) : ""));
	r->serial = WMDBusCall(d.bus, BUS, BUS_PATH, BUS_IFACE, "GetConnectionUnixUser", "s", args);
	WMReleasePropList(args);
	r->next = d.requests;
	d.requests = r;
	if (r->serial == 0)
		finish(r, False);
}

static Request *newRequest(Asked asked)
{
	Request *r = wmalloc(sizeof(*r));

	r->asked = asked;
	return r;
}

/* --- the calls ------------------------------------------------------------------------- */

typedef struct {
	char *text;
	size_t len, cap;
} Text;

static void appendf(Text *t, const char *format, ...)
{
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(NULL, 0, format, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (t->len + (size_t)n + 1 > t->cap) {
		t->cap = (t->len + (size_t)n + 1) * 2;
		t->text = wrealloc(t->text, t->cap);
	}
	va_start(ap, format);
	vsnprintf(t->text + t->len, t->cap - t->len, format, ap);
	va_end(ap);
	t->len += (size_t)n;
}

static char *introspection(int service)
{
	Text t = { NULL, 0, 0 };
	int p;

	appendf(&t, "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
		    " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n<node>\n");
	appendf(&t, " <interface name=\"%s\">\n", services[service].name);
	appendf(&t, "  <method name=\"HoldProfile\">\n"
		    "   <arg name=\"profile\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"reason\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"application_id\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"cookie\" type=\"u\" direction=\"out\"/>\n"
		    "  </method>\n"
		    "  <method name=\"ReleaseProfile\">\n"
		    "   <arg name=\"cookie\" type=\"u\" direction=\"in\"/>\n"
		    "  </method>\n"
		    "  <method name=\"SetActionEnabled\">\n"
		    "   <arg name=\"action\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"enabled\" type=\"b\" direction=\"in\"/>\n"
		    "  </method>\n"
		    "  <signal name=\"ProfileReleased\">\n"
		    "   <arg name=\"cookie\" type=\"u\"/>\n"
		    "  </signal>\n");
	for (p = 0; p < PROP_COUNT; p++)
		appendf(&t, "  <property name=\"%s\" type=\"%s\" access=\"%s\"/>\n", properties[p].name,
			properties[p].signature, properties[p].writable ? "readwrite" : "read");
	appendf(&t, " </interface>\n"
		    " <interface name=\"" PROPERTIES_IFACE "\">\n"
		    "  <method name=\"Get\">\n"
		    "   <arg name=\"interface_name\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"property_name\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"value\" type=\"v\" direction=\"out\"/>\n"
		    "  </method>\n"
		    "  <method name=\"GetAll\">\n"
		    "   <arg name=\"interface_name\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"properties\" type=\"a{sv}\" direction=\"out\"/>\n"
		    "  </method>\n"
		    "  <method name=\"Set\">\n"
		    "   <arg name=\"interface_name\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"property_name\" type=\"s\" direction=\"in\"/>\n"
		    "   <arg name=\"value\" type=\"v\" direction=\"in\"/>\n"
		    "  </method>\n"
		    "  <signal name=\"PropertiesChanged\">\n"
		    "   <arg name=\"interface_name\" type=\"s\"/>\n"
		    "   <arg name=\"changed_properties\" type=\"a{sv}\"/>\n"
		    "   <arg name=\"invalidated_properties\" type=\"as\"/>\n"
		    "  </signal>\n"
		    " </interface>\n"
		    " <interface name=\"" INTROSPECTABLE_IFACE "\">\n"
		    "  <method name=\"Introspect\">\n"
		    "   <arg name=\"xml_data\" type=\"s\" direction=\"out\"/>\n"
		    "  </method>\n"
		    " </interface>\n"
		    " <interface name=\"" PEER_IFACE "\">\n"
		    "  <method name=\"Ping\"/>\n"
		    "  <method name=\"GetMachineId\">\n"
		    "   <arg name=\"machine_uuid\" type=\"s\" direction=\"out\"/>\n"
		    "  </method>\n"
		    " </interface>\n"
		    "</node>\n");
	return t.text;
}

static void replyString(WMDBusMessage *call, const char *text)
{
	WMPropList *args = WMCreatePLArray(NULL);

	addTaken(args, WMCreatePLString(text));
	WMDBusReply(d.bus, call, "s", args);
	WMReleasePropList(args);
}

static void introspect(WMDBusMessage *call, int service)
{
	char *xml = introspection(service);

	replyString(call, xml);
	wfree(xml);
}

static void machineId(WMDBusMessage *call)
{
	size_t i;

	for (i = 0; i < sizeof(machineIdFiles) / sizeof(machineIdFiles[0]); i++) {
		char id[MACHINE_ID_SIZE];
		FILE *f = fopen(machineIdFiles[i], "r");
		Bool ok;

		if (f == NULL)
			continue;
		ok = fgets(id, sizeof(id), f) != NULL;
		fclose(f);
		if (ok) {
			id[strcspn(id, "\n")] = 0;
			replyString(call, id);
			return;
		}
	}
	WMDBusReplyError(d.bus, call, ERROR_FAILED, "no machine id");
}

/* the interface named in Properties' calls: the object's own */
static Bool ownInterface(WMDBusMessage *call, int service, const char *name)
{
	if (name && strcmp(name, services[service].name) == 0)
		return True;
	WMDBusReplyError(d.bus, call, ERROR_UNKNOWN_INTERFACE, name ? name : "");
	return False;
}

static void getProperty(WMDBusMessage *call, int service, WMPropList *args)
{
	int p;
	WMPropList *reply;

	if (!ownInterface(call, service, argString(args, 0)))
		return;
	if ((p = propertyOf(argString(args, 1))) < 0) {
		WMDBusReplyError(d.bus, call, ERROR_UNKNOWN_PROPERTY, argString(args, 1) ? argString(args, 1) : "");
		return;
	}
	reply = WMCreatePLArray(NULL);
	addTaken(reply, propertyValue(p));
	WMDBusReply(d.bus, call, "v", reply);
	WMReleasePropList(reply);
}

static void getAllProperties(WMDBusMessage *call, int service, WMPropList *args)
{
	WMPropList *values, *reply;
	int p;

	if (!ownInterface(call, service, argString(args, 0)))
		return;
	values = WMCreatePLDictionary(NULL, NULL);
	for (p = 0; p < PROP_COUNT; p++)
		putTaken(values, properties[p].name, propertyValue(p));
	reply = WMCreatePLArray(NULL);
	addTaken(reply, values);
	WMDBusReply(d.bus, call, "a{sv}", reply);
	WMReleasePropList(reply);
}

/* Set: the call is kept while it waits for its authorization; True when it was */
static Bool setProperty(WMDBusMessage *call, int service, WMPropList *args)
{
	const char *name = argString(args, 1), *value = argString(args, 2);
	int p, profile;
	Request *r;

	if (!ownInterface(call, service, argString(args, 0)))
		return False;
	if ((p = propertyOf(name)) < 0) {
		WMDBusReplyError(d.bus, call, ERROR_UNKNOWN_PROPERTY, name ? name : "");
		return False;
	}
	if (!properties[p].writable) {
		WMDBusReplyError(d.bus, call, ERROR_READ_ONLY, name);
		return False;
	}
	if (p == PROP_BATTERY_AWARE) {
		r = newRequest(ASK_BATTERY_AWARE);
		r->batteryAware = isYes(value);
		authorize(call, r);
		return True;
	}
	profile = profile_of_name(value);
	if (profile < 0 || !(hardware_offered(&d.hw) & PROFILE_BIT(profile))) {
		WMDBusReplyError(d.bus, call, ERROR_INVALID_ARGS, "no such profile here");
		return False;
	}
	r = newRequest(ASK_SWITCH);
	r->profile = (WMPowerProfile)profile;
	authorize(call, r);
	return True;
}

/* HoldProfile: performance or power-saver, where offered; True when the call waits */
static Bool holdProfile(WMDBusMessage *call, WMPropList *args)
{
	int profile = profile_of_name(argString(args, 0));
	Request *r;

	if ((profile != WMPowerProfilePerformance && profile != WMPowerProfileSaver) ||
	    !(hardware_offered(&d.hw) & PROFILE_BIT(profile))) {
		WMDBusReplyError(d.bus, call, ERROR_INVALID_ARGS, "only performance or power-saver may be held here");
		return False;
	}
	r = newRequest(ASK_HOLD);
	r->profile = (WMPowerProfile)profile;
	r->reason = wstrdup(argString(args, 1) ? argString(args, 1) : "");
	r->applicationId = wstrdup(argString(args, 2) ? argString(args, 2) : "");
	authorize(call, r);
	return True;
}

/* ReleaseProfile: a hold of the caller's own */
static void releaseProfile(WMDBusMessage *call, WMPropList *args)
{
	unsigned cookie;

	if (!parseUnsigned(argString(args, 0), &cookie) ||
	    !choice_release(&d.choice, cookie, WMDBusMessageSender(call))) {
		WMDBusReplyError(d.bus, call, ERROR_INVALID_ARGS, "no such hold of this caller");
		return;
	}
	WMDBusReply(d.bus, call, "", NULL);
	emitReleased(cookie);
	update(PROP_BIT(PROP_ACTIVE_PROFILE_HOLDS));
}

static int serviceOfPath(const char *path)
{
	int s;

	for (s = 0; path && s < SERVICE_COUNT; s++)
		if (strcmp(path, services[s].path) == 0)
			return s;
	return -1;
}

/* a member of the interface named, or of any when the call names none */
static Bool is(const char *iface, const char *member, const char *wantedIface, const char *wantedMember)
{
	return (iface == NULL || strcmp(iface, wantedIface) == 0) && strcmp(member, wantedMember) == 0;
}

/* a call answered, or kept by a request waiting for its authorization: True when kept */
static Bool handleCall(WMDBusMessage *call)
{
	const char *iface = WMDBusMessageInterface(call), *member = WMDBusMessageMember(call);
	int service = serviceOfPath(WMDBusMessagePath(call));
	WMPropList *args;
	Bool kept = False;

	if (member == NULL)
		return False;
	if (service < 0) {
		WMDBusReplyError(d.bus, call, ERROR_UNKNOWN_OBJECT, WMDBusMessagePath(call));
		return False;
	}
	if ((args = WMDBusMessageArguments(call)) == NULL) {
		WMDBusReplyError(d.bus, call, ERROR_INVALID_ARGS, "malformed arguments");
		return False;
	}
	if (is(iface, member, PROPERTIES_IFACE, "Get"))
		getProperty(call, service, args);
	else if (is(iface, member, PROPERTIES_IFACE, "GetAll"))
		getAllProperties(call, service, args);
	else if (is(iface, member, PROPERTIES_IFACE, "Set"))
		kept = setProperty(call, service, args);
	else if (is(iface, member, services[service].name, "HoldProfile"))
		kept = holdProfile(call, args);
	else if (is(iface, member, services[service].name, "ReleaseProfile"))
		releaseProfile(call, args);
	else if (is(iface, member, services[service].name, "SetActionEnabled"))
		WMDBusReplyError(d.bus, call, ERROR_INVALID_ARGS, "no such action");
	else if (is(iface, member, INTROSPECTABLE_IFACE, "Introspect"))
		introspect(call, service);
	else if (is(iface, member, PEER_IFACE, "Ping"))
		WMDBusReply(d.bus, call, "", NULL);
	else if (is(iface, member, PEER_IFACE, "GetMachineId"))
		machineId(call);
	else
		WMDBusReplyError(d.bus, call, ERROR_UNKNOWN_METHOD, member);
	WMReleasePropList(args);
	return kept;
}

/* --- UPower and the bus' signals ------------------------------------------------------- */

static void addMatch(const char *rule)
{
	WMPropList *args = WMCreatePLArray(NULL);

	addTaken(args, WMCreatePLString(rule));
	WMDBusCall(d.bus, BUS, BUS_PATH, BUS_IFACE, "AddMatch", "s", args);
	WMReleasePropList(args);
}

static void askUPowerOwner(void)
{
	WMPropList *args = WMCreatePLArray(NULL);

	addTaken(args, WMCreatePLString(UPOWER));
	d.upowerOwnerSerial = WMDBusCall(d.bus, BUS, BUS_PATH, BUS_IFACE, "GetNameOwner", "s", args);
	WMReleasePropList(args);
}

static void askOnBattery(void)
{
	WMPropList *args = WMCreatePLArray(NULL);

	addTaken(args, WMCreatePLString(UPOWER));
	addTaken(args, WMCreatePLString(UPOWER_ON_BATTERY));
	d.onBatterySerial = WMDBusCall(d.bus, UPOWER, UPOWER_PATH, PROPERTIES_IFACE, "Get", "ss", args);
	WMReleasePropList(args);
}

static void setUPowerOwner(const char *owner)
{
	wfree(d.upowerOwner);
	d.upowerOwner = owner && *owner ? wstrdup(owner) : NULL;
	if (d.upowerOwner)
		askOnBattery();
	else
		setOnBattery(False);	/* nothing says otherwise */
}

static void upowerReply(WMDBusMessage *reply, Bool owner)
{
	WMPropList *args = WMDBusMessageIsError(reply) ? NULL : WMDBusMessageArguments(reply);

	if (owner) {
		d.upowerOwnerSerial = 0;
		setUPowerOwner(argString(args, 0));
	} else {
		d.onBatterySerial = 0;
		if (args)
			setOnBattery(isYes(argString(args, 0)));
	}
	if (args)
		WMReleasePropList(args);
}

/* NameOwnerChanged (name, old owner, new owner): a holder gone, UPower come or gone */
static void nameOwnerChanged(WMPropList *args)
{
	const char *name = argString(args, 0), *old = argString(args, 1), *now = argString(args, 2);

	if (name == NULL || now == NULL)
		return;
	if (strcmp(name, UPOWER) == 0)
		setUPowerOwner(now);
	if (*now == 0 && old && *old)
		releaseHoldsOf(old);
}

/* UPower's PropertiesChanged: OnBattery among them */
static void upowerChanged(WMPropList *args)
{
	WMPropList *values = args && WMGetPropListItemCount(args) > 1 ? WMGetFromPLArray(args, 1) : NULL;
	WMPropList *key, *value;

	if (!values || !WMIsPLDictionary(values) || argString(args, 0) == NULL || strcmp(argString(args, 0), UPOWER) != 0)
		return;
	key = WMCreatePLString(UPOWER_ON_BATTERY);
	value = WMGetFromPLDictionary(values, key);
	WMReleasePropList(key);
	if (value && WMIsPLString(value))
		setOnBattery(isYes(WMGetFromPLString(value)));
}

static void handleSignal(WMDBusMessage *msg)
{
	const char *sender = WMDBusMessageSender(msg), *member = WMDBusMessageMember(msg);
	const char *iface = WMDBusMessageInterface(msg);
	WMPropList *args;

	if (sender == NULL || member == NULL || iface == NULL || (args = WMDBusMessageArguments(msg)) == NULL)
		return;
	if (strcmp(sender, BUS) == 0 && strcmp(iface, BUS_IFACE) == 0 && strcmp(member, "NameOwnerChanged") == 0)
		nameOwnerChanged(args);
	else if (d.upowerOwner && strcmp(sender, d.upowerOwner) == 0 && strcmp(iface, PROPERTIES_IFACE) == 0 &&
		 strcmp(member, "PropertiesChanged") == 0)
		upowerChanged(args);
	WMReleasePropList(args);
}

static void handleMessage(WMDBusMessage *msg)
{
	unsigned serial = WMDBusMessageReplySerial(msg);
	Request *r;

	if (WMDBusMessageIsCall(msg)) {
		if (handleCall(msg))
			return;	/* the request's now */
	} else if (WMDBusMessageIsSignal(msg)) {
		handleSignal(msg);
	} else if (serial != 0 && serial == d.upowerOwnerSerial) {
		upowerReply(msg, True);
	} else if (serial != 0 && serial == d.onBatterySerial) {
		upowerReply(msg, False);
	} else if (serial != 0 && (r = requestOfReply(serial)) != NULL) {
		requestReply(r, msg);
	}
	WMDBusFreeMessage(msg);
}

/* --- the service ------------------------------------------------------------------------ */

/* the signal told to the loop through the pipe; full, one is already waiting there */
static void quitSignal(int sig)
{
	const unsigned char byte = (unsigned char)sig;
	int saved = errno;
	ssize_t written = write(d.signalPipe[1], &byte, sizeof(byte));

	(void)written;
	errno = saved;
}

static Bool watchSignals(void)
{
	struct sigaction sa;
	int i;

	if (pipe(d.signalPipe) != 0)
		return False;
	for (i = 0; i < 2; i++) {
		fcntl(d.signalPipe[i], F_SETFD, FD_CLOEXEC);
		fcntl(d.signalPipe[i], F_SETFL, fcntl(d.signalPipe[i], F_GETFL) | O_NONBLOCK);
	}
	memset(&sa, 0, sizeof(sa));
	sigemptyset(&sa.sa_mask);
	sa.sa_handler = quitSignal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sa.sa_handler = SIG_IGN;
	sigaction(SIGPIPE, &sa, NULL);
	return True;
}

static Bool ownNames(void)
{
	int s;

	for (s = 0; s < SERVICE_COUNT; s++)
		if (!WMDBusRequestName(d.bus, services[s].name)) {
			const char *error = WMDBusRequestNameError(d.bus);

			if (error)
				syslog(LOG_ERR, "the bus refused %s: %s", services[s].name, error);
			else
				syslog(LOG_ERR, "%s is owned by another connection", services[s].name);
			return False;
		}
	return True;
}

/* the messages as they come, until a signal ends it; False when the bus went away */
static Bool serve(void)
{
	int busFd = WMDBusFD(d.bus);

	for (;;) {
		WMDBusMessage *msg;

		if (WMDBusQueued(d.bus) == 0) {
			struct pollfd fds[2] = { { busFd, POLLIN, 0 }, { d.signalPipe[0], POLLIN, 0 } };

			if (poll(fds, 2, -1) < 0) {
				if (errno == EINTR)
					continue;
				syslog(LOG_ERR, "poll: %s", strerror(errno));
				return False;
			}
			if (fds[1].revents)
				return True;
			if (fds[0].revents == 0)
				continue;
		}
		if ((msg = WMDBusRead(d.bus)) == NULL) {
			syslog(LOG_ERR, "the system bus went away");
			return False;
		}
		handleMessage(msg);
	}
}

static void usage(FILE *out)
{
	fprintf(out, "Usage: %s [--state-dir DIR] [--group GROUP] [--root DIR]\n"
		     "The power profiles of the computer on the system bus (power-profiles-daemon's interface).\n\n"
		     "  --state-dir DIR   where the profile is kept between starts (%s)\n"
		     "  --group GROUP     whose members may change it without polkit (%s)\n"
		     "  --root DIR        a directory standing for / when /sys is read and written (tests)\n"
		     "  --help            this text\n"
		     "  --version         the version\n",
		PROGRAM, WMPOWERD_STATE_DIR, OPERATOR_GROUP);
}

int main(int argc, char **argv)
{
	int i;
	Bool ok;

	d.stateDir = WMPOWERD_STATE_DIR;
	d.operatorGroup = OPERATOR_GROUP;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0) {
			usage(stdout);
			return EXIT_SUCCESS;
		} else if (strcmp(argv[i], "--version") == 0) {
			printf("%s %s\n", PROGRAM, WMPOWERD_VERSION);
			return EXIT_SUCCESS;
		} else if (strcmp(argv[i], "--state-dir") == 0 && i + 1 < argc) {
			d.stateDir = argv[++i];
		} else if (strcmp(argv[i], "--group") == 0 && i + 1 < argc) {
			d.operatorGroup = argv[++i];
		} else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
			hardware_set_root(argv[++i]);
		} else {
			usage(stderr);
			return EXIT_FAILURE;
		}
	}

	openlog(PROGRAM, LOG_PID, LOG_DAEMON);
	if (!watchSignals()) {
		syslog(LOG_ERR, "pipe: %s", strerror(errno));
		return EXIT_FAILURE;
	}
	if ((d.bus = WMDBusOpenSystem()) == NULL) {
		syslog(LOG_ERR, "no system bus");
		return EXIT_FAILURE;
	}

	hardware_probe(&d.hw);
	syslog(LOG_INFO, "CPU driver: %s; platform driver: %s", *d.hw.cpu.name ? d.hw.cpu.name : "none",
	       d.hw.platform.name);
	choice_init(&d.choice, WMPowerProfileBalanced);
	loadState();
	update(0);

	ok = ownNames();
	if (ok) {
		addMatch("type='signal',sender='" BUS "',interface='" BUS_IFACE "',member='NameOwnerChanged'");
		addMatch("type='signal',sender='" UPOWER "',path='" UPOWER_PATH "',interface='" PROPERTIES_IFACE
			 "',member='PropertiesChanged'");
		askUPowerOwner();
		ok = serve();
	}

	while (d.requests) {
		Request *r = d.requests;

		d.requests = r->next;
		freeRequest(r);
	}
	choice_free(&d.choice);
	wfree(d.upowerOwner);
	WMDBusClose(d.bus);
	closelog();
	return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
