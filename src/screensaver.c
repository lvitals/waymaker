/*
 * screensaver.c -- the programs that ask the screen on through D-Bus
 *
 * Players and browsers that do not ask through Wayland (idle-inhibit)
 * ask through the session bus; Waymaker answers there, from its own loop:
 *
 *   org.freedesktop.ScreenSaver (/ScreenSaver, /org/freedesktop/ScreenSaver)
 *     Inhibit(application, reason) -> cookie, UnInhibit(cookie): the
 *     screen kept on (VLC, Firefox, Qt and KDE programs; the portal's
 *     Inhibit, portal/, for GTK programs and Flatpak);
 *     SimulateUserActivity, GetActive, GetSessionIdleTime;
 *   org.freedesktop.PowerManagement.Inhibit (/org/freedesktop/PowerManagement/Inhibit)
 *     Inhibit, UnInhibit, HasInhibit: only suspending held back (a
 *     download, a copy); the screen still dims and turns off.
 *
 * A program that leaves the bus (it ended, it crashed) lets go of what it
 * held: the bus says so (NameOwnerChanged). The countdowns are idle.c's.
 * Only on a seat of our own: inside another desktop, its own answers. A
 * name another program already owns (a power manager of the system) is
 * left to it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>

#define SCREENSAVER "org.freedesktop.ScreenSaver"
#define POWER_NAME "org.freedesktop.PowerManagement"
#define POWER_IFACE "org.freedesktop.PowerManagement.Inhibit"
#define POWER_PATH "/org/freedesktop/PowerManagement/Inhibit"
#define BUS_NAME "org.freedesktop.DBus"
#define MAX_HOLDS 256

struct hold {
	uint32_t cookie;
	char *owner;	/* the unique name of the program on the bus */
	char *app;	/* the name it gave */
	bool screen;	/* the screen on; else only no suspending */
};

static struct {
	WMDBus *bus;
	struct wl_event_source *source;
	bool screensaver, power;	/* the names owned */
	struct hold holds[MAX_HOLDS];
	int count;
	uint32_t lastCookie;
} ss;

/* --- the holds --------------------------------------------------------------------- */

static void drop(int i)
{
	idle_hold(ss.holds[i].screen, -1);
	wlr_log(WLR_INFO, "idle: %s lets go of %s", ss.holds[i].app,
		ss.holds[i].screen ? "the screen" : "the computer");
	free(ss.holds[i].owner);
	free(ss.holds[i].app);
	ss.holds[i] = ss.holds[--ss.count];
}

static void inhibit(WMDBusMessage *call, bool screen)
{
	WMPropList *args = WMDBusMessageArguments(call), *out, *v;
	const char *sender = WMDBusMessageSender(call), *app = "?", *why = "";
	char cookie[16];
	struct hold *h;

	if (args && WMGetPropListItemCount(args) >= 2 && WMIsPLString(WMGetFromPLArray(args, 0)) &&
	    WMIsPLString(WMGetFromPLArray(args, 1))) {
		app = WMGetFromPLString(WMGetFromPLArray(args, 0));
		why = WMGetFromPLString(WMGetFromPLArray(args, 1));
	}
	if (sender == NULL || ss.count == MAX_HOLDS) {
		WMDBusReplyError(ss.bus, call, "org.freedesktop.DBus.Error.LimitsExceeded", "too many");
		if (args)
			WMReleasePropList(args);
		return;
	}
	h = &ss.holds[ss.count++];
	if (++ss.lastCookie == 0)
		ss.lastCookie = 1;
	h->cookie = ss.lastCookie;
	h->owner = strdup(sender);
	h->app = strdup(app);
	h->screen = screen;
	idle_hold(screen, 1);
	wlr_log(WLR_INFO, "idle: %s keeps %s (%s)", app, screen ? "the screen on" : "the computer awake", why);
	snprintf(cookie, sizeof(cookie), "%u", (unsigned)h->cookie);
	v = WMCreatePLString(cookie);
	out = WMCreatePLArray(v, NULL);
	WMDBusReply(ss.bus, call, "u", out);
	WMReleasePropList(out);
	WMReleasePropList(v);
	if (args)
		WMReleasePropList(args);
}

/* only the program that asked lets go of its cookie */
static void uninhibit(WMDBusMessage *call, bool screen)
{
	WMPropList *args = WMDBusMessageArguments(call);
	const char *sender = WMDBusMessageSender(call);
	uint32_t cookie = 0;
	int i;

	if (args && WMGetPropListItemCount(args) >= 1 && WMIsPLString(WMGetFromPLArray(args, 0)))
		cookie = (uint32_t)strtoul(WMGetFromPLString(WMGetFromPLArray(args, 0)), NULL, 10);
	for (i = 0; sender && i < ss.count; i++)
		if (ss.holds[i].cookie == cookie && ss.holds[i].screen == screen &&
		    strcmp(ss.holds[i].owner, sender) == 0) {
			drop(i);
			break;
		}
	WMDBusReply(ss.bus, call, "", NULL);
	if (args)
		WMReleasePropList(args);
}

/* a program gone from the bus: what it held let go */
static void name_lost(WMDBusMessage *signal)
{
	WMPropList *args;
	const char *sender = WMDBusMessageSender(signal), *name, *now;
	int i;

	if (sender == NULL || strcmp(sender, BUS_NAME) != 0)
		return;	/* only the bus says it */
	args = WMDBusMessageArguments(signal);
	if (args && WMGetPropListItemCount(args) == 3 && WMIsPLString(WMGetFromPLArray(args, 0)) &&
	    WMIsPLString(WMGetFromPLArray(args, 2))) {
		name = WMGetFromPLString(WMGetFromPLArray(args, 0));
		now = WMGetFromPLString(WMGetFromPLArray(args, 2));
		if (*now == 0)
			for (i = ss.count - 1; i >= 0; i--)
				if (strcmp(ss.holds[i].owner, name) == 0)
					drop(i);
	}
	if (args)
		WMReleasePropList(args);
}

/* --- the calls ------------------------------------------------------------------------ */

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" SCREENSAVER "\">\n"
	"  <method name=\"Inhibit\"><arg type=\"s\" name=\"application_name\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"reason_for_inhibit\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"cookie\" direction=\"out\"/></method>\n"
	"  <method name=\"UnInhibit\"><arg type=\"u\" name=\"cookie\" direction=\"in\"/></method>\n"
	"  <method name=\"SimulateUserActivity\"/>\n"
	"  <method name=\"GetActive\"><arg type=\"b\" direction=\"out\"/></method>\n"
	"  <method name=\"GetSessionIdleTime\"><arg type=\"u\" direction=\"out\"/></method>\n"
	" </interface>\n"
	"</node>\n";

static const char powerIntrospection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" POWER_IFACE "\">\n"
	"  <method name=\"Inhibit\"><arg type=\"s\" name=\"application\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"reason\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"cookie\" direction=\"out\"/></method>\n"
	"  <method name=\"UnInhibit\"><arg type=\"u\" name=\"cookie\" direction=\"in\"/></method>\n"
	"  <method name=\"HasInhibit\"><arg type=\"b\" name=\"has_inhibit\" direction=\"out\"/></method>\n"
	" </interface>\n"
	"</node>\n";

static void reply_value(WMDBusMessage *call, const char *signature, const char *value)
{
	WMPropList *v = WMCreatePLString(value), *out = WMCreatePLArray(v, NULL);

	WMDBusReply(ss.bus, call, signature, out);
	WMReleasePropList(out);
	WMReleasePropList(v);
}

static bool is(const char *a, const char *b)
{
	return a && strcmp(a, b) == 0;
}

static void dispatch(WMDBusMessage *msg)
{
	const char *path = WMDBusMessagePath(msg), *iface = WMDBusMessageInterface(msg);
	const char *member = WMDBusMessageMember(msg);
	bool screenPath = is(path, "/ScreenSaver") || is(path, "/org/freedesktop/ScreenSaver");
	bool powerPath = is(path, POWER_PATH);
	bool screen = ss.screensaver && screenPath && (iface == NULL || is(iface, SCREENSAVER));
	bool power = ss.power && powerPath && (iface == NULL || is(iface, POWER_IFACE));
	char n[32];
	int i;

	if (WMDBusMessageIsSignal(msg)) {
		if (is(iface, BUS_NAME) && is(member, "NameOwnerChanged"))
			name_lost(msg);
		return;
	}
	if (!WMDBusMessageIsCall(msg) || member == NULL)
		return;	/* the replies to AddMatch */
	if ((screen || power) && strcmp(member, "Inhibit") == 0)
		inhibit(msg, screen);
	else if ((screen || power) && strcmp(member, "UnInhibit") == 0)
		uninhibit(msg, screen);
	else if (screen && strcmp(member, "SimulateUserActivity") == 0) {
		idle_activity();
		WMDBusReply(ss.bus, msg, "", NULL);
	} else if (screen && strcmp(member, "GetActive") == 0)
		reply_value(msg, "b", idle_screen_off() ? "YES" : "NO");
	else if (screen && strcmp(member, "GetSessionIdleTime") == 0) {
		snprintf(n, sizeof(n), "%ld", idle_seconds());
		reply_value(msg, "u", n);
	} else if (power && strcmp(member, "HasInhibit") == 0) {
		bool any = false;

		for (i = 0; i < ss.count; i++)
			any |= !ss.holds[i].screen;
		reply_value(msg, "b", any ? "YES" : "NO");
	} else if (is(iface, "org.freedesktop.DBus.Introspectable") && strcmp(member, "Introspect") == 0)
		reply_value(msg, "s", powerPath ? powerIntrospection : introspection);
	else if (is(iface, "org.freedesktop.DBus.Peer") && strcmp(member, "Ping") == 0)
		WMDBusReply(ss.bus, msg, "", NULL);
	else
		WMDBusReplyError(ss.bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
}

/* --- the connection ------------------------------------------------------------------- */

static void stop(void)
{
	while (ss.count > 0)
		drop(ss.count - 1);
	if (ss.source)
		wl_event_source_remove(ss.source);
	ss.source = NULL;
	WMDBusClose(ss.bus);
	ss.bus = NULL;
	ss.screensaver = ss.power = false;
}

/* one message each time the bus has some; the loop calls again while there are more */
static int readable(int fd, uint32_t mask, void *data)
{
	(void)fd;
	(void)data;
	if (ss.bus == NULL)
		return 0;
	do {
		WMDBusMessage *msg;

		if (!(mask & WL_EVENT_READABLE) && WMDBusQueued(ss.bus) == 0) {
			wlr_log(WLR_ERROR, "idle: the session bus is gone");
			stop();
			return 0;
		}
		msg = WMDBusRead(ss.bus);
		if (msg == NULL) {
			wlr_log(WLR_ERROR, "idle: the session bus is gone");
			stop();
			return 0;
		}
		dispatch(msg);
		WMDBusFreeMessage(msg);
		mask = 0;
	} while (WMDBusQueued(ss.bus) > 0);
	return 0;
}

void screensaver_init(struct wm_server *server)
{
	WMPropList *rule, *args;

	if (server->nested)
		return;
	ss.bus = WMDBusOpenSession();
	if (ss.bus == NULL) {
		wlr_log(WLR_INFO, "idle: no session bus, only Wayland's idle-inhibit keeps the screen on");
		return;
	}
	ss.screensaver = WMDBusRequestName(ss.bus, SCREENSAVER);
	ss.power = WMDBusRequestName(ss.bus, POWER_NAME);
	if (!ss.screensaver)
		wlr_log(WLR_INFO, "idle: %s belongs to another program", SCREENSAVER);
	if (!ss.screensaver && !ss.power) {
		stop();
		return;
	}
	/* the programs that leave the bus */
	rule = WMCreatePLString("type='signal',sender='" BUS_NAME "',interface='" BUS_NAME "',"
				"member='NameOwnerChanged'");
	args = WMCreatePLArray(rule, NULL);
	WMDBusCall(ss.bus, BUS_NAME, "/org/freedesktop/DBus", BUS_NAME, "AddMatch", "s", args);
	WMReleasePropList(args);
	WMReleasePropList(rule);
	ss.source = wl_event_loop_add_fd(wl_display_get_event_loop(server->display), WMDBusFD(ss.bus),
					 WL_EVENT_READABLE, readable, NULL);
	/* the calls that came before the names were ours */
	if (WMDBusQueued(ss.bus) > 0)
		readable(WMDBusFD(ss.bus), WL_EVENT_READABLE, NULL);
}

void screensaver_finish(void)
{
	if (ss.bus)
		stop();
}
