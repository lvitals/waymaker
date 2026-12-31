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
 * Without UDisks2 (not installed) W_DevicesMissing says so, and the disks are
 * those udev knows (its files in /run/udev/data, which everyone reads): their
 * names are shown, what is mounted by other means is gone into, but nothing
 * is mounted here. They are named as UDisks2 names them, so that one chosen
 * is the same when it comes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* realpath */
#include "WINGsP.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>

#define UDISKS "org.freedesktop.UDisks2"
#define UDISKS_PATH "/org/freedesktop/UDisks2"
#define IFACE_FS UDISKS ".Filesystem"
#define IFACE_BLOCK UDISKS ".Block"
#define IFACE_DRIVE UDISKS ".Drive"
#define UDEV_SETTLE_MS 200
#define ERROR_FAILED UDISKS ".Error.Failed"
/* the bus's own, not UDisks2's: it is not there, or its package is gone and with it the policy to
 * talk to it (its daemon may still run) */
#define ERROR_UNKNOWN "org.freedesktop.DBus.Error.ServiceUnknown"
#define ERROR_DENIED "org.freedesktop.DBus.Error.AccessDenied"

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
	char *object;
	Bool mount, readOnly;
} Pending;

static WMArray *pending;	/* Pending* */

static unsigned listSerial;	/* the GetManagedObjects not answered yet; 0: none */
static char *missing;	/* why UDisks2 did not list the disks; NULL: it did, or has not answered yet */
static Bool unknown;	/* missing, and udev does not tell the disks either */
static const char *systemRoot = "";	/* before /run, /sys and /proc: the tests' */
static W_FolderWatch *udevWatch;	/* missing: the disks that come and go */
static WMHandlerID udevTimer;
static W_DeviceDone *listDone;	/* told the answer of W_DevicesAskAgain */
static void *listData;

static void freePending(void *data)
{
	Pending *p = data;

	wfree(p->object);
	wfree(p);
}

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

/* --- the disks without UDisks2 ------------------------------------------------------------ */

#define BLOCK_PATH UDISKS_PATH "/block_devices/"

void W_DevicesSystemRoot(const char *root)
{
	systemRoot = root;
}

/* \x20 (udev) and \040 (mountinfo) read, in place */
static void unescape(char *s)
{
	char *to = s;

	while (*s) {
		int base = s[0] == '\\' && s[1] == 'x' ? 16 : 8, skip = base == 16 ? 2 : 1, len = base == 16 ? 2 : 3;
		char digits[4] = "", *end;
		long c;

		if (*s == '\\') {
			snprintf(digits, sizeof(digits), "%.*s", len, s + skip);
			c = strtol(digits, &end, base);
			if (end == digits + len && c > 0 && c < 256) {
				*to++ = (char)c;
				s += skip + len;
				continue;
			}
		}
		*to++ = *s++;
	}
	*to = 0;
}

/* the first line of a file, new; NULL: none */
static char *firstLine(const char *dir, const char *name)
{
	char *path = wstrprintf("%s/%s", dir, name), line[256];
	FILE *f = fopen(path, "r");
	char *text = NULL;

	wfree(path);
	if (f == NULL)
		return NULL;
	if (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		text = wstrdup(line);
	}
	fclose(f);
	return text;
}

/* where a disk is mounted (by its number, or its name: btrfs has numbers of its own), new; system: it holds the system */
static char *mountOf(const char *number, const char *name, Bool *system)
{
	static const char *const ours[] = { "/", "/boot", "/boot/efi", "/efi", "/usr", "/var", "/home" };
	char *path = wstrprintf("%s/proc/self/mountinfo", systemRoot), *found = NULL, *node = wstrprintf("/dev/%s", name);
	char line[8192];
	FILE *f = fopen(path, "r");

	*system = False;
	wfree(path);
	while (f && fgets(line, sizeof(line), f)) {
		char num[32], where[4096], source[1024] = "", *rest = strstr(line, " - ");
		size_t i;

		if (sscanf(line, "%*s %*s %31s %*s %4095s", num, where) != 2)
			continue;
		if (rest)
			sscanf(rest, " - %*s %1023s", source);
		if (strcmp(num, number) != 0 && strcmp(source, node) != 0)
			continue;
		unescape(where);
		for (i = 0; i < sizeof(ours) / sizeof(ours[0]); i++)
			if (strcmp(where, ours[i]) == 0)
				*system = True;
		if (found == NULL)
			found = wstrdup(where);
	}
	if (f)
		fclose(f);
	wfree(node);
	return found;
}

/* a disk of udev's (its file b8:1); NULL: no file system, or one of the system */
static W_Device *systemDevice(const char *data, const char *number)
{
	char *path = wstrprintf("%s/b%s", data, number), *label = NULL, *link, *dir, *text;
	char line[1024];
	FILE *f = fopen(path, "r");
	Bool fs = False, hidden = False, removable, outside, system;
	W_Device *d = NULL;

	wfree(path);
	if (f == NULL)
		return NULL;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		if (strcmp(line, "E:ID_FS_USAGE=filesystem") == 0) {
			fs = True;
		} else if (strcmp(line, "E:UDISKS_IGNORE=1") == 0) {
			hidden = True;
		} else if (strncmp(line, "E:ID_FS_LABEL_ENC=", 18) == 0) {
			wfree(label);
			label = wstrdup(line + 18);
			unescape(label);
		}
	}
	fclose(f);
	link = wstrprintf("%s/sys/dev/block/%s", systemRoot, number);
	dir = fs && !hidden ? realpath(link, NULL) : NULL;
	wfree(link);
	if (dir) {
		const char *name = strrchr(dir, '/') + 1;
		char *disk = wstrdup(dir), *where;

		/* a partition: its disk's folder is the one above */
		if ((text = firstLine(dir, "partition")) != NULL)
			*strrchr(disk, '/') = 0;
		wfree(text);
		text = firstLine(disk, "removable");
		removable = text && strcmp(text, "1") == 0;
		wfree(text);
		/* as UDisks2 tells the disks of the system: neither removable nor plugged in from outside */
		outside = strstr(dir, "/usb") != NULL;
		where = mountOf(number, name, &system);
		if ((removable || outside) && !system) {
			d = wmalloc(sizeof(W_Device));
			d->object = wstrconcat(BLOCK_PATH, name);
			text = firstLine(dir, "size");	/* in sectors of 512 bytes, whatever the disk's */
			d->size = text ? strtoull(text, NULL, 10) * 512 : 0;
			wfree(text);
			d->label = label && *label ? wstrdup(label) : sizeLabel(d->size);
			d->removable = True;
			d->icon = wstrdup("drive-removable-media");
			d->mountPoint = where;
			where = NULL;
		}
		wfree(where);
		wfree(disk);
		free(dir);
	}
	wfree(label);
	return d;
}

static int byObject(const void *a, const void *b)
{
	return strcmp((*(W_Device *const *)a)->object, (*(W_Device *const *)b)->object);
}

/* the disks udev knows, a new array; NULL: no udev */
static WMArray *systemDevices(void)
{
	char *data = wstrprintf("%s/run/udev/data", systemRoot);
	DIR *dir = opendir(data);
	struct dirent *e;
	WMArray *list = NULL;

	if (dir) {
		list = WMCreateArrayWithDestructor(4, freeDevice);
		while ((e = readdir(dir)) != NULL) {
			W_Device *d = e->d_name[0] == 'b' ? systemDevice(data, e->d_name + 1) : NULL;

			if (d)
				WMAddToArray(list, d);
		}
		closedir(dir);
		WMSortArray(list, byObject);
	}
	wfree(data);
	return list;
}

static void rebuild(void);

static void udevSettled(void *data)
{
	(void)data;
	udevTimer = NULL;
	if (missing)
		rebuild();
}

/* udev wrote of a disk: read once it has written of all of them */
static void udevChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)what;
	(void)data;
	if (name && name[0] == 'b' && udevTimer == NULL)
		udevTimer = WMAddTimerHandler(UDEV_SETTLE_MS, udevSettled, NULL);
}

static void watchUdev(Bool watch)
{
	if (watch && udevWatch == NULL) {
		char *data = wstrprintf("%s/run/udev/data", systemRoot);

		udevWatch = W_WatchFolder(data, udevChanged, NULL);
		wfree(data);
	} else if (!watch && udevWatch) {
		W_UnwatchFolder(udevWatch);
		udevWatch = NULL;
	}
}

static void rebuild(void)
{
	if (devices)
		WMFreeArray(devices);
	devices = missing ? systemDevices() : W_DevicesFromObjects(objects);
	unknown = missing && devices == NULL;
	watchUdev(missing != NULL);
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

static void askList(void)
{
	listSerial = WMDBusCall(bus, UDISKS, UDISKS_PATH, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", "", NULL);
}

/* GetManagedObjects' answer: the disks, or why there are none (UDisks2 not installed) */
static void listed(WMDBusMessage *m)
{
	WMPropList *args = WMDBusMessageArguments(m);
	WMPropList *first = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;
	W_DeviceAnswer a = { UDISKS_PATH, NULL, NULL, False, False };
	W_DeviceDone *done = listDone;
	char *error = NULL;

	listSerial = 0;
	listDone = NULL;
	if (WMDBusMessageIsError(m)) {
		error = wstrdup(first && WMIsPLString(first) ? WMGetFromPLString(first) : _("It was refused"));
	} else if (first && WMIsPLDictionary(first)) {
		WMReleasePropList(objects);
		objects = WMRetainPropList(first);
	}
	if (args)
		WMReleasePropList(args);
	wfree(missing);
	missing = error ? wstrdup(error) : NULL;
	rebuild();
	a.error = error;
	if (done)
		done(&a, listData);
	wfree(error);
}

/* UDisks2 went since it listed the disks (removed): those udev knows, from now on */
static void wentMissing(const char *error)
{
	WMReleasePropList(objects);
	objects = WMCreatePLDictionary(NULL, NULL);
	wfree(missing);
	missing = wstrdup(error);
	rebuild();
}

static void answer(WMDBusMessage *m)
{
	unsigned serial = WMDBusMessageReplySerial(m);
	int i;

	for (i = 0; pending && i < (int)WMGetArrayItemCount(pending); i++) {
		Pending *p = WMGetFromArray(pending, i);

		if (p->serial == serial) {
			WMPropList *args = WMDBusMessageArguments(m);
			W_DeviceAnswer a = { NULL, NULL, NULL, False, False };
			W_DeviceDone *done = p->done;
			void *data = p->data;
			char *object = wstrdup(p->object);
			WMPropList *first = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;
			Bool went = False;

			a.object = object;
			a.readOnly = p->readOnly;
			if (WMDBusMessageIsError(m)) {
				const char *name = WMDBusMessageErrorName(m);

				a.error = first && WMIsPLString(first) ? WMGetFromPLString(first) : _("It was refused");
				a.mountFailed = p->mount && name && strcmp(name, ERROR_FAILED) == 0;
				went = name && (strcmp(name, ERROR_UNKNOWN) == 0 || strcmp(name, ERROR_DENIED) == 0);
			} else if (p->mount && first && WMIsPLString(first)) {
				a.mountPoint = WMGetFromPLString(first);	/* Mount: where */
			}
			/* off the list first: done may ask the person, and other answers come meanwhile */
			WMDeleteFromArray(pending, i);
			if (went) {
				wentMissing(a.error);
				a.error = _("UDisks2 is missing: install the udisks2 package to mount the disks");
			} else if (missing && !WMDBusMessageIsError(m) && listSerial == 0) {
				askList();	/* it is back */
			}
			if (done)
				done(&a, data);
			if (args)
				WMReleasePropList(args);
			wfree(object);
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
			} else if (args && strcmp(member, "NameOwnerChanged") == 0 && missing && listSerial == 0) {
				/* UDisks2 came (installed meanwhile), or went */
				WMPropList *owner = WMGetPropListItemCount(args) == 3 ? WMGetFromPLArray(args, 2) : NULL;

				if (owner && WMIsPLString(owner) && *WMGetFromPLString(owner))
					askList();
			}
			if (args)
				WMReleasePropList(args);
		} else if (WMDBusMessageReplySerial(m)) {
			/* GetManagedObjects' answer, or one of a mount, an unmount... */
			if (WMDBusMessageReplySerial(m) == listSerial)
				listed(m);
			else
				answer(m);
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
	match("type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" UDISKS "'");
	askList();
	input = WMAddInputHandler(WMDBusFD(bus), WIReadMask, readable, NULL);
}

/* the devices known now (W_Device*), NULL when none are */
WMArray *W_Devices(void)
{
	return devices && WMGetArrayItemCount(devices) > 0 ? devices : NULL;
}

/* why UDisks2 does not answer (not installed); NULL: it does, or has not yet */
const char *W_DevicesMissing(void)
{
	return missing;
}

/* UDisks2 is missing and no udev names the disks: there may be some all the same */
Bool W_DevicesUnknown(void)
{
	return unknown;
}

static void notAsked(const char *object, const char *error, W_DeviceDone *done, void *data)
{
	W_DeviceAnswer a = { object, NULL, error, False, False };

	if (done)
		done(&a, data);
}

/* a call of UDisks2 on the object, done told its answer; mountOptions: a Mount's options, NULL without */
static void ask(const char *object, const char *iface, const char *member, const char *mountOptions, W_DeviceDone *done,
		void *data)
{
	WMPropList *opts, *args;
	Pending *p;
	unsigned serial;

	if (bus == NULL) {
		notAsked(object, _("There is no system bus"), done, data);
		return;
	}
	opts = WMCreatePLDictionary(NULL, NULL);
	if (mountOptions) {
		WMPropList *k = WMCreatePLString("options"), *v = WMCreatePLString(mountOptions);

		WMPutInPLDictionary(opts, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
	}
	args = WMCreatePLArray(opts, NULL);
	serial = WMDBusCallInteractive(bus, UDISKS, object, iface, member, "a{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(opts);
	if (serial == 0) {
		notAsked(object, _("UDisks2 could not be asked"), done, data);
		return;
	}
	if (pending == NULL)
		pending = WMCreateArrayWithDestructor(4, freePending);
	p = wmalloc(sizeof(Pending));
	p->serial = serial;
	p->done = done;
	p->data = data;
	p->object = wstrdup(object);
	p->mount = strcmp(member, "Mount") == 0;
	p->readOnly = mountOptions != NULL;
	WMAddToArray(pending, p);
}

/* the disks asked for again after W_DevicesMissing: done told whether UDisks2 answers now */
void W_DevicesAskAgain(W_DeviceDone *done, void *data)
{
	if (bus == NULL) {
		notAsked(UDISKS_PATH, _("There is no system bus"), done, data);
		return;
	}
	listDone = done;
	listData = data;
	if (listSerial == 0)
		askList();
	if (listSerial == 0) {
		listDone = NULL;
		notAsked(UDISKS_PATH, _("UDisks2 could not be asked"), done, data);
	}
}

/* readOnly: nothing written to it, which a file system in a bad state may still allow */
void W_DeviceMount(W_Device *d, Bool readOnly, W_DeviceDone *done, void *data)
{
	ask(d->object, IFACE_FS, "Mount", readOnly ? "ro" : NULL, done, data);
}

void W_DeviceUnmount(W_Device *d, W_DeviceDone *done, void *data)
{
	ask(d->object, IFACE_FS, "Unmount", NULL, done, data);
}

void W_DeviceEject(W_Device *d, W_DeviceDone *done, void *data)
{
	if (d->drive)
		ask(d->drive, IFACE_DRIVE, "Eject", NULL, done, data);
}

void W_DevicePowerOff(W_Device *d, W_DeviceDone *done, void *data)
{
	if (d->drive)
		ask(d->drive, IFACE_DRIVE, "PowerOff", NULL, done, data);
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
	if (listData == data)
		listDone = NULL;
	if (changedData == data) {
		changedProc = NULL;
		changedData = NULL;
	}
}
