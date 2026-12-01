/*
 * devices.c -- the drives and their file systems, from UDisks2 on the
 * system bus
 *
 * The file systems UDisks2 knows (org.freedesktop.UDisks2: its
 * ObjectManager's objects with a Filesystem), those it does not say are
 * of the system or to be ignored: their names, icons, where they are
 * mounted, their drives (removable, ejectable, can be powered off).
 * Followed as they come and go (InterfacesAdded, InterfacesRemoved,
 * PropertiesChanged), read between the events. Mount, unmount, eject and
 * power off asked of UDisks2, which may ask the person first (polkit).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdio.h>
#include <stdlib.h>

#define UDISKS "org.freedesktop.UDisks2"
#define UDISKS_PATH "/org/freedesktop/UDisks2"
#define IFACE_FS UDISKS ".Filesystem"
#define IFACE_BLOCK UDISKS ".Block"
#define IFACE_DRIVE UDISKS ".Drive"

static WMDBus *bus;
static WMHandlerID input;
static WMPropList *objects;	/* object path -> interface -> property -> value */
static WMArray *devices;	/* W_Device* */
static W_DevicesChanged *changedProc;
static void *changedData;

typedef struct {
	unsigned serial;
	W_DeviceDone *done;
	void *data;
	int what;	/* 0 mount, 1 the rest */
} Pending;

static WMArray *pending;	/* Pending* */

static void freeDevice(void *data)
{
	W_Device *d = data;

	wfree(d->object);
	wfree(d->drive);
	wfree(d->label);
	wfree(d->icon);
	wfree(d->mountPoint);
	wfree(d);
}

static WMPropList *dict(WMPropList *d, const char *key)
{
	WMPropList *k, *v;

	if (d == NULL || !WMIsPLDictionary(d))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(d, k);
	WMReleasePropList(k);
	return v;
}

static const char *string(WMPropList *props, const char *key)
{
	WMPropList *v = dict(props, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static Bool yes(WMPropList *props, const char *key)
{
	const char *s = string(props, key);

	return s && strcmp(s, "YES") == 0;
}

/* the first mount point (aay: bytes ending with a zero), new; NULL: not mounted */
static char *firstMountPoint(WMPropList *fs)
{
	WMPropList *points = dict(fs, "MountPoints");
	WMPropList *first;
	char *text;

	if (points == NULL || !WMIsPLArray(points) || WMGetPropListItemCount(points) == 0)
		return NULL;
	first = WMGetFromPLArray(points, 0);
	if (first == NULL || !WMIsPLData(first))
		return NULL;
	{
		const unsigned char *bytes = WMGetPLDataBytes(first);
		int len = WMGetPLDataLength(first);

		if (bytes == NULL || len <= 0)
			return NULL;
		text = wmalloc((size_t)len + 1);
		memcpy(text, bytes, (size_t)len);
		text[len] = 0;
	}
	return text;
}

/* a size for a volume without a name: "16 GB Volume": new */
static char *sizeLabel(unsigned long long size)
{
	static const char *const units[] = { "kB", "MB", "GB", "TB" };
	double v = (double)size;
	int u = -1;

	while (v >= 1000 && u < 3) {
		v /= 1000;
		u++;
	}
	return u < 0 ? wstrdup(_("Volume")) : wstrprintf(_("%.0f %s Volume"), v, units[u]);
}

/*
 * The devices of UDisks2's objects (GetManagedObjects' a{oa{sa{sv}}}): its
 * file systems that are not of the system nor to be ignored. A new array.
 */
WMArray *W_DevicesFromObjects(WMPropList *objs)
{
	WMArray *list = WMCreateArrayWithDestructor(8, freeDevice);
	WMPropList *keys;
	int i, n;

	if (objs == NULL || !WMIsPLDictionary(objs))
		return list;
	keys = WMGetPLDictionaryKeys(objs);
	n = WMGetPropListItemCount(keys);
	for (i = 0; i < n; i++) {
		WMPropList *key = WMGetFromPLArray(keys, i), *ifaces = WMGetFromPLDictionary(objs, key);
		WMPropList *fs = dict(ifaces, IFACE_FS), *block = dict(ifaces, IFACE_BLOCK), *drive = NULL;
		const char *label, *driveObj, *icon;
		W_Device *d;

		if (fs == NULL || block == NULL || yes(block, "HintIgnore") || yes(block, "HintSystem"))
			continue;
		d = wmalloc(sizeof(W_Device));
		d->object = wstrdup(WMGetFromPLString(key));
		driveObj = string(block, "Drive");
		if (driveObj && strcmp(driveObj, "/") != 0) {
			WMPropList *dk = WMCreatePLString(driveObj);

			drive = dict(WMGetFromPLDictionary(objs, dk), IFACE_DRIVE);
			WMReleasePropList(dk);
			d->drive = wstrdup(driveObj);
		}
		d->size = strtoull(string(block, "Size") ? string(block, "Size") : "0", NULL, 10);
		label = string(block, "HintName");
		if (label == NULL || *label == 0)
			label = string(block, "IdLabel");
		d->label = label && *label ? wstrdup(label) : sizeLabel(d->size);
		icon = string(block, "HintIconName");
		d->removable = drive && (yes(drive, "Removable") || yes(drive, "MediaRemovable"));
		d->ejectable = drive && yes(drive, "Ejectable");
		d->canPowerOff = drive && yes(drive, "CanPowerOff");
		d->icon = wstrdup(icon && *icon ? icon : d->removable ? "drive-removable-media" : "drive-harddisk");
		d->mountPoint = firstMountPoint(fs);
		WMAddToArray(list, d);
	}
	WMReleasePropList(keys);
	return list;
}

static void rebuild(void)
{
	if (devices)
		WMFreeArray(devices);
	devices = W_DevicesFromObjects(objects);
	if (changedProc)
		changedProc(changedData);
}

/* --- following UDisks2 ------------------------------------------------------------------ */

static void merge(WMPropList *objectPath, WMPropList *ifaces)
{
	WMPropList *have, *keys;
	int i, n;

	if (objectPath == NULL || !WMIsPLString(objectPath) || ifaces == NULL || !WMIsPLDictionary(ifaces))
		return;
	have = WMGetFromPLDictionary(objects, objectPath);
	if (have == NULL) {
		have = WMCreatePLDictionary(NULL, NULL);
		WMPutInPLDictionary(objects, objectPath, have);
		WMReleasePropList(have);
	}
	keys = WMGetPLDictionaryKeys(ifaces);
	n = WMGetPropListItemCount(keys);
	for (i = 0; i < n; i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);

		WMPutInPLDictionary(have, k, WMGetFromPLDictionary(ifaces, k));
	}
	WMReleasePropList(keys);
}

/* the properties changed of an interface of an object */
static void changed(const char *path, WMPropList *args)
{
	WMPropList *iface = WMGetFromPLArray(args, 0), *props = WMGetFromPLArray(args, 1);
	WMPropList *pk = WMCreatePLString(path), *obj = WMGetFromPLDictionary(objects, pk), *have, *keys;
	int i, n;

	WMReleasePropList(pk);
	if (obj == NULL || iface == NULL || !WMIsPLString(iface) || props == NULL || !WMIsPLDictionary(props))
		return;
	have = WMGetFromPLDictionary(obj, iface);
	if (have == NULL)
		return;
	keys = WMGetPLDictionaryKeys(props);
	n = WMGetPropListItemCount(keys);
	for (i = 0; i < n; i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);

		WMPutInPLDictionary(have, k, WMGetFromPLDictionary(props, k));
	}
	WMReleasePropList(keys);
}

static void answer(WMDBusMessage *m)
{
	unsigned serial = WMDBusMessageReplySerial(m);
	int i;

	for (i = 0; pending && i < (int)WMGetArrayItemCount(pending); i++) {
		Pending *p = WMGetFromArray(pending, i);

		if (p->serial == serial) {
			WMPropList *args = WMDBusMessageArguments(m);
			const char *error = NULL, *path = NULL;
			WMPropList *first = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;

			if (WMDBusMessageIsError(m))
				error = first && WMIsPLString(first) ? WMGetFromPLString(first) : _("It was refused");
			else if (p->what == 0 && first && WMIsPLString(first))
				path = WMGetFromPLString(first);	/* Mount: where */
			if (p->done)
				p->done(path, error, p->data);
			if (args)
				WMReleasePropList(args);
			WMDeleteFromArray(pending, i);
			return;
		}
	}
}

static void readable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *m = WMDBusRead(bus);
		const char *member;

		if (m == NULL) {
			/* the bus is gone */
			WMDeleteInputHandler(input);
			input = NULL;
			WMDBusClose(bus);
			bus = NULL;
			return;
		}
		member = WMDBusMessageMember(m);
		if (WMDBusMessageIsSignal(m) && member) {
			WMPropList *args = WMDBusMessageArguments(m);

			if (args && strcmp(member, "InterfacesAdded") == 0) {
				merge(WMGetFromPLArray(args, 0), WMGetFromPLArray(args, 1));
				rebuild();
			} else if (args && strcmp(member, "InterfacesRemoved") == 0) {
				WMPropList *path = WMGetFromPLArray(args, 0), *gone = WMGetFromPLArray(args, 1);
				WMPropList *have = path ? WMGetFromPLDictionary(objects, path) : NULL;
				int i;

				for (i = 0; have && gone && WMIsPLArray(gone) && i < WMGetPropListItemCount(gone); i++)
					WMRemoveFromPLDictionary(have, WMGetFromPLArray(gone, i));
				if (have && WMGetPropListItemCount(have) == 0)
					WMRemoveFromPLDictionary(objects, path);
				rebuild();
			} else if (args && strcmp(member, "PropertiesChanged") == 0 && WMDBusMessagePath(m)) {
				changed(WMDBusMessagePath(m), args);
				rebuild();
			}
			if (args)
				WMReleasePropList(args);
		} else if (WMDBusMessageReplySerial(m)) {
			/* GetManagedObjects' answer, or one of a mount, an unmount... */
			if (!WMDBusMessageIsError(m) && strcmp(WMDBusMessageSignature(m) ? WMDBusMessageSignature(m) : "", "a{oa{sa{sv}}}") == 0) {
				WMPropList *args = WMDBusMessageArguments(m);

				if (args && WMGetPropListItemCount(args) == 1) {
					WMReleasePropList(objects);
					objects = WMRetainPropList(WMGetFromPLArray(args, 0));
					rebuild();
				}
				if (args)
					WMReleasePropList(args);
			} else {
				answer(m);
			}
		}
		WMDBusFreeMessage(m);
	} while (bus && WMDBusQueued(bus));
}

static void match(const char *rule)
{
	WMPropList *r = WMCreatePLString(rule), *args = WMCreatePLArray(r, NULL);

	WMDBusCall(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", args);
	WMReleasePropList(args);
	WMReleasePropList(r);
}

/* the devices followed; changed told each time they change (the first time when they are known) */
void W_DevicesWatch(W_DevicesChanged *proc, void *data)
{
	changedProc = proc;
	changedData = data;
	if (bus)
		return;
	bus = WMDBusOpenSystem();
	if (bus == NULL)
		return;	/* no system bus: no devices */
	objects = WMCreatePLDictionary(NULL, NULL);
	match("type='signal',sender='" UDISKS "',interface='org.freedesktop.DBus.ObjectManager'");
	match("type='signal',sender='" UDISKS "',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'");
	WMDBusCall(bus, UDISKS, UDISKS_PATH, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", "", NULL);
	input = WMAddInputHandler(WMDBusFD(bus), WIReadMask, readable, NULL);
}

/* the devices known now (W_Device*), NULL when none are */
WMArray *W_Devices(void)
{
	return devices && WMGetArrayItemCount(devices) > 0 ? devices : NULL;
}

/* a call of UDisks2 on the object (an options argument a{sv}, empty), done told its answer */
static void ask(const char *object, const char *iface, const char *member, int what, W_DeviceDone *done, void *data)
{
	WMPropList *opts, *args;
	Pending *p;
	unsigned serial;

	if (bus == NULL) {
		if (done)
			done(NULL, _("There is no system bus"), data);
		return;
	}
	opts = WMCreatePLDictionary(NULL, NULL);
	args = WMCreatePLArray(opts, NULL);
	serial = WMDBusCallInteractive(bus, UDISKS, object, iface, member, "a{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(opts);
	if (serial == 0) {
		if (done)
			done(NULL, _("UDisks2 could not be asked"), data);
		return;
	}
	if (pending == NULL)
		pending = WMCreateArrayWithDestructor(4, wfree);
	p = wmalloc(sizeof(Pending));
	p->serial = serial;
	p->done = done;
	p->data = data;
	p->what = what;
	WMAddToArray(pending, p);
}

void W_DeviceMount(W_Device *d, W_DeviceDone *done, void *data)
{
	ask(d->object, IFACE_FS, "Mount", 0, done, data);
}

void W_DeviceUnmount(W_Device *d, W_DeviceDone *done, void *data)
{
	ask(d->object, IFACE_FS, "Unmount", 1, done, data);
}

void W_DeviceEject(W_Device *d, W_DeviceDone *done, void *data)
{
	if (d->drive)
		ask(d->drive, IFACE_DRIVE, "Eject", 1, done, data);
}

void W_DevicePowerOff(W_Device *d, W_DeviceDone *done, void *data)
{
	if (d->drive)
		ask(d->drive, IFACE_DRIVE, "PowerOff", 1, done, data);
}

/* the asks of data forgotten (its window closed) */
void W_DevicesForget(void *data)
{
	int i;

	for (i = 0; pending && i < (int)WMGetArrayItemCount(pending); i++) {
		Pending *p = WMGetFromArray(pending, i);

		if (p->data == data)
			p->done = NULL;
	}
	if (changedData == data) {
		changedProc = NULL;
		changedData = NULL;
	}
}
