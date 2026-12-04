/*
 * filemanager.c -- org.freedesktop.FileManager1 in Waymaker's sessions
 *
 * The "show in folder" of the programs (a browser's downloads, an editor's
 * file) calls org.freedesktop.FileManager1 on the session bus, and a bus
 * that has no service for that name answers "unknown service": nothing
 * opens. wmfiles is started by the bus on its own name (org.waymaker.Files,
 * its D-Bus service file) and takes the freedesktop one only while it runs;
 * a service file of the freedesktop name would also start it in the
 * sessions of other desktops, in place of their own file manager.
 *
 * Nor does the service file of another file manager say which one the
 * user chose.
 *
 * So, in Waymaker's session, the compositor holds the freedesktop name and
 * hands each call (ShowFolders, ShowItems, ShowItemProperties, the caller's
 * startup id with it) to the user's program for folders (the default of
 * inode/directory, as WPrefs sets it, read at each call): on its bus name
 * when the bus can start it (X-Waymaker-FileManager in its .desktop file,
 * else its desktop file ID, as the Desktop Entry specification names the
 * programs started by the bus), which shows the items chosen. Any other,
 * or one that answers with an error, is started with the folder.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

#define NAME "org.freedesktop.FileManager1"
#define PATH "/org/freedesktop/FileManager1"
#define MAX_PENDING 16

static struct {
	struct wm_server *server;
	WMDBus *bus;
	struct wl_event_source *source;
	struct wl_event_source *retry;	/* the connection lost: made again at its time */
	int retry_ms;
	unsigned listing;	/* the serial of ListActivatableNames, its reply not read yet */
	bool owned;
	WMPropList *names;	/* the names the bus can start */
	struct {
		unsigned serial;	/* the call handed on, 0: free */
		WMPropList *args;
		bool folders;	/* ShowFolders */
	} pending[MAX_PENDING];
} fm;

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node><interface name='" NAME "'>"
	"<method name='ShowFolders'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"<method name='ShowItems'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"<method name='ShowItemProperties'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"</interface></node>";

static bool is(const char *a, const char *b)
{
	return a && strcmp(a, b) == 0;
}

/* whether the array of strings has that one */
static bool has_string(WMPropList *array, const char *s)
{
	int i, n = array && WMIsPLArray(array) ? WMGetPropListItemCount(array) : 0;

	for (i = 0; i < n; i++) {
		WMPropList *v = WMGetFromPLArray(array, i);

		if (WMIsPLString(v) && is(WMGetFromPLString(v), s))
			return true;
	}
	return false;
}

/* the names the bus can start, and the freedesktop one taken */
static void listed(WMDBusMessage *msg)
{
	WMPropList *args = WMDBusMessageIsError(msg) ? NULL : WMDBusMessageArguments(msg);
	WMPropList *names = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;

	fm.listing = 0;
	if (names == NULL)
		wlr_log(WLR_ERROR, "filemanager: the bus did not list the names it can start");
	if (fm.names)
		WMReleasePropList(fm.names);
	fm.names = names ? WMRetainPropList(names) : NULL;
	if (!(fm.owned = WMDBusRequestName(fm.bus, NAME)))
		wlr_log(WLR_INFO, "filemanager: %s belongs to another program", NAME);
	if (args)
		WMReleasePropList(args);
}

/* the bus name of a program, NULL: the bus cannot start it */
static const char *bus_name_of(WMDesktopEntry *entry, char *buf, size_t size)
{
	const char *id = WMDesktopEntryID(entry);
	const char *name = WMKeyFileString(WMDesktopEntryKeyFile(entry), "Desktop Entry", "X-Waymaker-FileManager");
	size_t n;

	if (name == NULL && id) {
		n = strlen(id);
		if (n > 8 && strcmp(id + n - 8, ".desktop") == 0)
			n -= 8;
		snprintf(buf, size, "%.*s", (int)n, id);
		name = buf;
	}
	return name && has_string(fm.names, name) ? name : NULL;
}

/* the program started with the folders of a call: themselves, or those the items are in */
static bool open_folders(WMDesktopEntry *entry, WMPropList *args, bool folders)
{
	WMPropList *uris = WMGetFromPLArray(args, 0);
	char *dirs[16];
	int i, j, n = 0;
	bool ok;

	for (i = 0; i < WMGetPropListItemCount(uris) && n < 16; i++) {
		char *path = wpathfromfileuri(WMGetFromPLString(WMGetFromPLArray(uris, i))), *slash;

		if (path == NULL)
			continue;
		if (!folders && (slash = strrchr(path, '/')) != NULL)
			slash[slash == path ? 1 : 0] = 0;
		for (j = 0; j < n && strcmp(dirs[j], path) != 0; j++)
			;
		if (j < n)
			wfree(path);	/* that folder already */
		else
			dirs[n++] = path;
	}
	ok = n > 0 && WMLaunchDesktopEntry(entry, dirs, n) > 0;
	while (n > 0)
		wfree(dirs[--n]);
	return ok;
}

/* the reply to a call handed on: refused, the folder opens all the same */
static void answered(WMDBusMessage *msg)
{
	int i;

	for (i = 0; i < MAX_PENDING; i++) {
		WMDesktopEntry *entry;

		if (fm.pending[i].serial == 0 || fm.pending[i].serial != WMDBusMessageReplySerial(msg))
			continue;
		if (WMDBusMessageIsError(msg) &&
		    (entry = WMDefaultApplicationForMimeType("inode/directory")) != NULL)
			open_folders(entry, fm.pending[i].args, fm.pending[i].folders);
		WMReleasePropList(fm.pending[i].args);
		fm.pending[i].serial = 0;
		return;
	}
}

/* the call sent on to the program on its bus name */
static bool forward(const char *name, const char *member, WMPropList *args)
{
	unsigned serial = WMDBusCall(fm.bus, name, PATH, NAME, member, "ass", args);
	int i;

	if (serial == 0)
		return false;
	for (i = 0; i < MAX_PENDING; i++)
		if (fm.pending[i].serial == 0) {
			fm.pending[i].serial = serial;
			fm.pending[i].args = WMRetainPropList(args);
			fm.pending[i].folders = is(member, "ShowFolders");
			break;
		}
	return true;
}

/* the call answered at once (its methods return nothing) and handed to the program for folders */
static void hand_on(WMDBusMessage *call, const char *member)
{
	WMPropList *args = WMDBusMessageArguments(call);
	WMDesktopEntry *entry;
	const char *name;
	char buf[256];

	if (args == NULL || !is(WMDBusMessageSignature(call), "ass")) {
		WMDBusReplyError(fm.bus, call, "org.freedesktop.DBus.Error.InvalidArgs", "as URIs, s StartupId");
		if (args)
			WMReleasePropList(args);
		return;
	}
	entry = WMDefaultApplicationForMimeType("inode/directory");
	name = entry ? bus_name_of(entry, buf, sizeof(buf)) : NULL;
	if (entry && ((name && forward(name, member, args)) || open_folders(entry, args, is(member, "ShowFolders"))))
		WMDBusReply(fm.bus, call, "", NULL);
	else
		WMDBusReplyError(fm.bus, call, "org.freedesktop.DBus.Error.Failed", "no program opens folders");
	WMReleasePropList(args);
}

static void dispatch(WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);

	if (WMDBusMessageIsSignal(msg))
		return;
	if (!WMDBusMessageIsCall(msg)) {
		if (fm.listing && WMDBusMessageReplySerial(msg) == fm.listing)
			listed(msg);
		else
			answered(msg);
		return;
	}
	if (member == NULL)
		return;
	if (fm.owned && is(WMDBusMessagePath(msg), PATH) && (iface == NULL || is(iface, NAME)) &&
	    (is(member, "ShowFolders") || is(member, "ShowItems") || is(member, "ShowItemProperties")))
		hand_on(msg, member);
	else if (is(iface, "org.freedesktop.DBus.Introspectable") && is(member, "Introspect")) {
		WMPropList *s = WMCreatePLString(introspection), *args = WMCreatePLArray(s, NULL);

		WMDBusReply(fm.bus, msg, "s", args);
		WMReleasePropList(args);
		WMReleasePropList(s);
	} else if (is(iface, "org.freedesktop.DBus.Peer") && is(member, "Ping"))
		WMDBusReply(fm.bus, msg, "", NULL);
	else
		WMDBusReplyError(fm.bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
}

static void stop(void)
{
	if (fm.source)
		wl_event_source_remove(fm.source);
	fm.source = NULL;
	WMDBusClose(fm.bus);
	fm.bus = NULL;
	fm.owned = false;
	if (fm.names)
		WMReleasePropList(fm.names);
	fm.names = NULL;
	for (int i = 0; i < MAX_PENDING; i++) {
		if (fm.pending[i].serial)
			WMReleasePropList(fm.pending[i].args);
		fm.pending[i].serial = 0;
	}
	fm.listing = 0;
}

#define RETRY_FIRST_MS 1000
#define RETRY_MOST_MS 30000

static bool connect_bus(void);

static int reconnect(void *data)
{
	(void)data;
	if (fm.bus == NULL && !connect_bus()) {
		fm.retry_ms = fm.retry_ms * 2 > RETRY_MOST_MS ? RETRY_MOST_MS : fm.retry_ms * 2;
		wl_event_source_timer_update(fm.retry, fm.retry_ms);
	}
	return 0;
}

/* the connection lost: made again, the name asked again (given up, "show in folder" would open nothing) */
static void lost(void)
{
	wlr_log(WLR_ERROR, "filemanager: the session bus is gone, connecting again");
	stop();
	if (fm.server == NULL)
		return;
	if (fm.retry == NULL)
		fm.retry = wl_event_loop_add_timer(wl_display_get_event_loop(fm.server->display), reconnect, NULL);
	fm.retry_ms = RETRY_FIRST_MS;
	if (fm.retry)
		wl_event_source_timer_update(fm.retry, fm.retry_ms);
}

static int readable(int fd, uint32_t mask, void *data)
{
	(void)fd;
	(void)data;
	if (fm.bus == NULL)
		return 0;
	do {
		WMDBusMessage *msg;

		if (!(mask & WL_EVENT_READABLE) && WMDBusQueued(fm.bus) == 0) {
			lost();
			return 0;
		}
		msg = WMDBusRead(fm.bus);
		if (msg == NULL) {
			lost();
			return 0;
		}
		dispatch(msg);
		WMDBusFreeMessage(msg);
		mask = 0;
	} while (fm.bus && WMDBusQueued(fm.bus) > 0);
	return 0;
}

static bool connect_bus(void)
{
	fm.bus = WMDBusOpenSession();
	if (fm.bus == NULL)
		return false;
	fm.listing = WMDBusCall(fm.bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
				"ListActivatableNames", "", NULL);
	if (fm.listing == 0) {
		stop();
		return false;
	}
	fm.source = wl_event_loop_add_fd(wl_display_get_event_loop(fm.server->display), WMDBusFD(fm.bus),
					 WL_EVENT_READABLE, readable, NULL);
	return true;
}

void filemanager_init(struct wm_server *server)
{
	fm.server = server;
	connect_bus();
}

void filemanager_finish(void)
{
	if (fm.bus)
		stop();
	if (fm.retry)
		wl_event_source_remove(fm.retry);
	fm.retry = NULL;
	fm.server = NULL;
}
