/*
 * sysbus.c -- what the services of the system bus have to say, told by notify.c
 *
 * One connection to the system bus, its signals asked for (AddMatch) and
 * read in the compositor's loop as they come:
 *
 *   NetworkManager: an active connection's StateChanged. Activated: "Connected
 *     to Wi-Fi", "Wired network connected", "VPN connected"... with the
 *     connection's name; deactivated after it was activated: disconnected;
 *     deactivated before: could not connect, and why. The kinds the
 *     person connects to only (Wi-Fi, wired, VPN and WireGuard, Bluetooth,
 *     mobile broadband); those another program made (a container's
 *     bridge: NetworkManager's "external" flag) are not news. What a
 *     connection is (its Id, Type, Vpn) is asked once (Properties.GetAll)
 *     and kept, since it is gone by the time it is deactivated; those
 *     active at the start are asked first, and are not news.
 *   BlueZ: a device's Connected (PropertiesChanged of org.bluez.Device1),
 *     with its Alias and Icon.
 *   UPower: any of its PropertiesChanged: the batteries and the charger
 *     read again (sysevents.c).
 *
 * Without a system bus, or without one of the services, nothing of it.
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

#define BUS_NAME "org.freedesktop.DBus"
#define PROPS "org.freedesktop.DBus.Properties"
#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_ACTIVE NM ".Connection.Active"
#define BLUEZ "org.bluez"
#define BLUEZ_DEVICE BLUEZ ".Device1"
#define UPOWER "org.freedesktop.UPower"

/* NMActiveConnectionState */
enum { AC_UNKNOWN, AC_ACTIVATING, AC_ACTIVATED, AC_DEACTIVATING, AC_DEACTIVATED };
/* NMActivationStateFlags: made by another program, not by NetworkManager */
#define AC_FLAG_EXTERNAL 0x80
/* NMActiveConnectionStateReason: the person's own doing, or the connection deleted */
enum { AC_REASON_USER = 2, AC_REASON_REMOVED = 11 };

enum net_kind { NET_OTHER, NET_WIFI, NET_WIRED, NET_VPN, NET_BLUETOOTH, NET_MOBILE };

/* what NetworkManager's types are (its "type" of a connection) */
static const struct {
	const char *type;
	enum net_kind kind;
} netTypes[] = {
	{ "802-11-wireless", NET_WIFI }, { "802-3-ethernet", NET_WIRED }, { "pppoe", NET_WIRED },
	{ "vpn", NET_VPN }, { "wireguard", NET_VPN }, { "bluetooth", NET_BLUETOOTH },
	{ "gsm", NET_MOBILE }, { "cdma", NET_MOBILE },
};

/* why an activation failed (NMActiveConnectionStateReason), as said to the person */
static const struct {
	unsigned reason;
	const char *text;
} netReasons[] = {
	{ 3, N_("The device was disconnected.") },
	{ 4, N_("The VPN service stopped.") },
	{ 5, N_("No address could be obtained.") },
	{ 6, N_("The connection took too long.") },
	{ 7, N_("The VPN service took too long to start.") },
	{ 8, N_("The VPN service could not start.") },
	{ 9, N_("No password was given.") },
	{ 10, N_("The login was refused.") },
	{ 12, N_("A connection it depends on failed.") },
	{ 14, N_("The device was removed.") },
};

/* an active connection of NetworkManager */
struct conn {
	struct conn *next;
	char *path, *id;
	enum net_kind kind;
	bool known;	/* its properties read */
	bool external;
	bool activating, activated;
	unsigned serial;	/* its GetAll, its reply not read yet */
	unsigned state, reason;	/* the last said, while not known */
};

/* a Bluetooth device whose name is asked, its connection to be told */
struct device {
	struct device *next;
	unsigned serial;
	bool connected;
};

static struct {
	struct wm_server *server;
	WMDBus *bus;
	struct wl_event_source *source;
	struct conn *conns;
	struct device *devices;
	unsigned activeSerial;	/* the Get of the connections active at the start */
} sb;

static bool is(const char *a, const char *b)
{
	return a && b && strcmp(a, b) == 0;
}

static const char *pl_string(WMPropList *pl)
{
	return pl && WMIsPLString(pl) ? WMGetFromPLString(pl) : NULL;
}

static WMPropList *dict_get(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v;
}

/* a call of ours: its serial, 0 when not sent */
static unsigned call(const char *dest, const char *path, const char *iface, const char *member, const char *a,
		     const char *b)
{
	WMPropList *pa = a ? WMCreatePLString(a) : NULL, *pb = b ? WMCreatePLString(b) : NULL, *args;
	unsigned serial;

	args = pb ? WMCreatePLArray(pa, pb, NULL) : pa ? WMCreatePLArray(pa, NULL) : NULL;
	serial = WMDBusCall(sb.bus, dest, path, iface, member, pb ? "ss" : pa ? "s" : "", args);
	if (args)
		WMReleasePropList(args);
	if (pa)
		WMReleasePropList(pa);
	if (pb)
		WMReleasePropList(pb);
	return serial;
}

static void add_match(const char *rule)
{
	call(BUS_NAME, "/org/freedesktop/DBus", BUS_NAME, "AddMatch", rule, NULL);
}

/* --- NetworkManager ----------------------------------------------------------------- */

static struct conn *conn_find(const char *path)
{
	struct conn *c;

	for (c = sb.conns; c; c = c->next)
		if (is(c->path, path))
			return c;
	return NULL;
}

static struct conn *conn_add(const char *path)
{
	struct conn *c = calloc(1, sizeof(*c));

	if (c == NULL || (c->path = strdup(path)) == NULL) {
		free(c);
		return NULL;
	}
	c->next = sb.conns;
	sb.conns = c;
	c->serial = call(NM, path, PROPS, "GetAll", NM_ACTIVE, NULL);
	return c;
}

static void conn_remove(struct conn *gone)
{
	struct conn **p;

	for (p = &sb.conns; *p; p = &(*p)->next)
		if (*p == gone) {
			*p = gone->next;
			free(gone->path);
			free(gone->id);
			free(gone);
			return;
		}
}

static void conns_clear(void)
{
	while (sb.conns)
		conn_remove(sb.conns);
}

static enum net_kind net_kind(const char *type, bool vpn)
{
	size_t i;

	if (vpn)
		return NET_VPN;
	for (i = 0; type && i < sizeof(netTypes) / sizeof(netTypes[0]); i++)
		if (strcmp(netTypes[i].type, type) == 0)
			return netTypes[i].kind;
	return NET_OTHER;
}

static const char *reason_text(unsigned reason)
{
	size_t i;

	for (i = 0; i < sizeof(netReasons) / sizeof(netReasons[0]); i++)
		if (netReasons[i].reason == reason)
			return _(netReasons[i].text);
	return NULL;
}

enum { SAID_CONNECTED, SAID_DISCONNECTED, SAID_FAILED };

static void net_tell(const struct conn *c, int what, unsigned reason)
{
	/* the summaries of each kind: connected, disconnected, failed */
	static const char *const summaries[][3] = {
		[NET_WIFI] = { N_("Connected to Wi-Fi"), N_("Wi-Fi disconnected"), N_("Could not connect to Wi-Fi") },
		[NET_WIRED] = { N_("Wired network connected"), N_("Wired network disconnected"),
				N_("Could not connect to the wired network") },
		[NET_VPN] = { N_("VPN connected"), N_("VPN disconnected"), N_("VPN connection failed") },
		[NET_BLUETOOTH] = { N_("Connected to the network through Bluetooth"),
				    N_("Bluetooth network disconnected"),
				    N_("Could not connect to the network through Bluetooth") },
		[NET_MOBILE] = { N_("Mobile broadband connected"), N_("Mobile broadband disconnected"),
				 N_("Could not connect to mobile broadband") },
	};
	static const char *const icons[] = {
		[NET_WIFI] = "network-wireless", [NET_WIRED] = "network-wired", [NET_VPN] = "network-vpn",
		[NET_BLUETOOTH] = "network-wireless", [NET_MOBILE] = "network-cellular",
	};
	const char *why = what == SAID_FAILED ? reason_text(reason) : NULL;
	const char *icon = what == SAID_CONNECTED ? icons[c->kind] : what == SAID_FAILED ? "network-error" :
						 "network-offline";
	char body[384];

	if (why)
		snprintf(body, sizeof(body), "%s\n%s", c->id ? c->id : "", why);
	else
		snprintf(body, sizeof(body), "%s", c->id ? c->id : "");
	notify_system(c->kind == NET_VPN ? NOTE_VPN : NOTE_NETWORK, what == SAID_FAILED ? NOTE_NORMAL : NOTE_LOW,
		      icon, _(summaries[c->kind][what]), body,
		      what == SAID_CONNECTED ? "network-connectivity-established" : "network-connectivity-lost");
}

/* a state of a connection whose properties are known */
static void conn_state(struct conn *c, unsigned state, unsigned reason)
{
	bool news = c->kind != NET_OTHER && !c->external;

	if (state == AC_ACTIVATING) {
		c->activating = true;
	} else if (state == AC_ACTIVATED && !c->activated) {
		c->activated = true;
		if (news)
			net_tell(c, SAID_CONNECTED, reason);
	} else if (state == AC_DEACTIVATED) {
		if (news && c->activated)
			net_tell(c, SAID_DISCONNECTED, reason);
		else if (news && c->activating && reason != AC_REASON_USER && reason != AC_REASON_REMOVED)
			net_tell(c, SAID_FAILED, reason);
		conn_remove(c);
	}
}

/* StateChanged(u state, u reason) of an active connection */
static void nm_state_changed(WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg);
	const char *path = WMDBusMessagePath(msg), *s = args ? pl_string(WMGetFromPLArray(args, 0)) : NULL;
	const char *r = args ? pl_string(WMGetFromPLArray(args, 1)) : NULL;
	struct conn *c;

	if (s && path) {
		unsigned state = (unsigned)strtoul(s, NULL, 10), reason = r ? (unsigned)strtoul(r, NULL, 10) : 0;

		c = conn_find(path);
		if (c == NULL && state != AC_DEACTIVATED)
			c = conn_add(path);	/* told once its properties are read */
		if (c && c->known) {
			conn_state(c, state, reason);
		} else if (c) {
			if (state == AC_ACTIVATING)
				c->activating = true;
			c->state = state;
			c->reason = reason;
		}
	}
	if (args)
		WMReleasePropList(args);
}

/* the reply to a connection's GetAll: what it is, then the state said meanwhile */
static void conn_props(struct conn *c, WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg), *props = args ? WMGetFromPLArray(args, 0) : NULL;
	const char *id = pl_string(dict_get(props, "Id")), *type = pl_string(dict_get(props, "Type"));
	const char *vpn = pl_string(dict_get(props, "Vpn")), *flags = pl_string(dict_get(props, "StateFlags"));
	const char *state = pl_string(dict_get(props, "State"));

	c->serial = 0;
	if (WMDBusMessageIsError(msg) || props == NULL) {
		conn_remove(c);	/* gone before it was read */
	} else {
		c->known = true;
		c->id = id ? strdup(id) : NULL;
		c->kind = net_kind(type, is(vpn, "YES"));
		c->external = flags && (strtoul(flags, NULL, 10) & AC_FLAG_EXTERNAL);
		if (c->state == AC_UNKNOWN && state)	/* active at the start: as it is, no news */
			c->activated = strtoul(state, NULL, 10) == AC_ACTIVATED;
		else
			conn_state(c, c->state, c->reason);
	}
	if (args)
		WMReleasePropList(args);
}

/* the connections active at the start (Get of ActiveConnections: a variant of "ao") */
static void nm_active(WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg), *paths = args ? WMGetFromPLArray(args, 0) : NULL;
	int i;

	sb.activeSerial = 0;
	for (i = 0; paths && WMIsPLArray(paths) && i < WMGetPropListItemCount(paths); i++) {
		const char *path = pl_string(WMGetFromPLArray(paths, i));

		if (path && conn_find(path) == NULL)
			conn_add(path);	/* State read with it: not news */
	}
	if (args)
		WMReleasePropList(args);
}

static void nm_start(void)
{
	conns_clear();
	sb.activeSerial = call(NM, NM_PATH, PROPS, "Get", NM, "ActiveConnections");
}

/* NameOwnerChanged(name, old, new): NetworkManager started again, its connections new */
static void owner_changed(WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg);
	const char *name = args ? pl_string(WMGetFromPLArray(args, 0)) : NULL;
	const char *owner = args ? pl_string(WMGetFromPLArray(args, 2)) : NULL;

	if (is(name, NM)) {
		conns_clear();
		if (owner && *owner)
			nm_start();
	}
	if (args)
		WMReleasePropList(args);
}

/* --- BlueZ --------------------------------------------------------------------------- */

static void device_props(struct device *d, WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg), *props = args ? WMGetFromPLArray(args, 0) : NULL;
	const char *name = pl_string(dict_get(props, "Alias")), *icon = pl_string(dict_get(props, "Icon"));

	if (name == NULL)
		name = pl_string(dict_get(props, "Name"));
	if (props && !WMDBusMessageIsError(msg))
		notify_system(NOTE_BLUETOOTH, NOTE_LOW, icon && *icon ? icon : "bluetooth",
			      d->connected ? _("Bluetooth device connected") : _("Bluetooth device disconnected"),
			      name ? name : "", d->connected ? "device-added" : "device-removed");
	if (args)
		WMReleasePropList(args);
}

/* PropertiesChanged(interface, changed, invalidated) of a BlueZ device: its Connected */
static void bluez_changed(WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageArguments(msg);
	const char *iface = args ? pl_string(WMGetFromPLArray(args, 0)) : NULL;
	const char *connected = args ? pl_string(dict_get(WMGetFromPLArray(args, 1), "Connected")) : NULL;
	struct device *d;

	if (is(iface, BLUEZ_DEVICE) && connected && (d = calloc(1, sizeof(*d))) != NULL) {
		d->connected = is(connected, "YES");
		d->serial = call(BLUEZ, WMDBusMessagePath(msg), PROPS, "GetAll", BLUEZ_DEVICE, NULL);
		if (d->serial) {
			d->next = sb.devices;
			sb.devices = d;
		} else {
			free(d);
		}
	}
	if (args)
		WMReleasePropList(args);
}

/* --- the messages ---------------------------------------------------------------------- */

static void reply(WMDBusMessage *msg)
{
	unsigned serial = WMDBusMessageReplySerial(msg);
	struct device **p, *d;
	struct conn *c;

	if (serial == 0)
		return;
	if (serial == sb.activeSerial) {
		nm_active(msg);
		return;
	}
	for (c = sb.conns; c; c = c->next)
		if (c->serial == serial) {
			conn_props(c, msg);
			return;
		}
	for (p = &sb.devices; *p; p = &(*p)->next)
		if ((*p)->serial == serial) {
			d = *p;
			*p = d->next;
			device_props(d, msg);
			free(d);
			return;
		}
}

static void dispatch(WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);
	const char *path = WMDBusMessagePath(msg);

	if (!WMDBusMessageIsSignal(msg)) {
		if (!WMDBusMessageIsCall(msg))
			reply(msg);
		return;
	}
	if (is(iface, NM_ACTIVE) && is(member, "StateChanged"))
		nm_state_changed(msg);
	else if (is(iface, BUS_NAME) && is(member, "NameOwnerChanged"))
		owner_changed(msg);
	else if (is(iface, PROPS) && is(member, "PropertiesChanged") && path && strncmp(path, "/org/bluez/", 11) == 0)
		bluez_changed(msg);
	else if (is(iface, PROPS) && is(member, "PropertiesChanged") && path &&
		 strncmp(path, "/org/freedesktop/UPower", 23) == 0)
		sysevents_power_changed();
}

static void stop(void)
{
	struct device *d;

	if (sb.source)
		wl_event_source_remove(sb.source);
	sb.source = NULL;
	WMDBusClose(sb.bus);
	sb.bus = NULL;
	conns_clear();
	while ((d = sb.devices) != NULL) {
		sb.devices = d->next;
		free(d);
	}
}

static int readable(int fd, uint32_t mask, void *data)
{
	(void)fd;
	(void)data;
	if (sb.bus == NULL)
		return 0;
	do {
		WMDBusMessage *msg;

		if (!(mask & WL_EVENT_READABLE) && WMDBusQueued(sb.bus) == 0) {
			wlr_log(WLR_ERROR, "sysbus: the system bus is gone");
			stop();
			return 0;
		}
		msg = WMDBusRead(sb.bus);
		if (msg == NULL) {
			wlr_log(WLR_ERROR, "sysbus: the system bus is gone");
			stop();
			return 0;
		}
		dispatch(msg);
		WMDBusFreeMessage(msg);
		mask = 0;
	} while (sb.bus && WMDBusQueued(sb.bus) > 0);
	return 0;
}

void sysbus_init(struct wm_server *server)
{
	sb.server = server;
	if (server->nested)
		return;
	sb.bus = WMDBusOpenSystem();
	if (sb.bus == NULL) {
		wlr_log(WLR_INFO, "sysbus: no system bus, no news of the network or Bluetooth");
		return;
	}
	add_match("type='signal',sender='" NM "',interface='" NM_ACTIVE "',member='StateChanged'");
	add_match("type='signal',sender='" BUS_NAME "',interface='" BUS_NAME "',member='NameOwnerChanged',"
		  "arg0='" NM "'");
	add_match("type='signal',sender='" BLUEZ "',interface='" PROPS "',member='PropertiesChanged',"
		  "arg0='" BLUEZ_DEVICE "'");
	add_match("type='signal',sender='" UPOWER "',interface='" PROPS "',member='PropertiesChanged'");
	nm_start();
	sb.source = wl_event_loop_add_fd(wl_display_get_event_loop(server->display), WMDBusFD(sb.bus),
					 WL_EVENT_READABLE, readable, NULL);
	if (WMDBusQueued(sb.bus) > 0)
		readable(WMDBusFD(sb.bus), WL_EVENT_READABLE, NULL);
}

void sysbus_finish(void)
{
	if (sb.bus)
		stop();
	sb.server = NULL;
}
