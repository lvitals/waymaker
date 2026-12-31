/*
 * sysevents.c -- what the system has to say: the notifications of its events
 *
 * Told by notify.c (nothing linked):
 *
 *   the battery: low (BatteryLowLevel, 10 %) then critical
 *     (BatteryCriticalLevel, 5 %) while it runs on it, the critical one
 *     staying until the charger is plugged in; charged (full) while
 *     plugged in. The batteries of the computer only, not those of the
 *     mouse or the headphones.
 *   the mains power: the charger plugged in or out (with the charge, and
 *     the time left on the battery when it is known: a few seconds after,
 *     once the battery says what is drawn from it).
 *
 *   Both read again when they change: the kernel says so (its uevents of
 *     the power_supply class, on Linux), and so does UPower on the system
 *     bus where it runs (sysbus.c).
 *   the disks: the system's and the home folder's (those written to:
 *     not a read-only or a pseudo file system), little room left
 *     (under DiskLowPercent, 5 %, or under 1 GiB free), said once until
 *     there is room again; read every 10 min.
 *   the monitors: one connected or disconnected (output.c).
 *
 * Which of them show: notify.c (DisableSystemNotifications, NotifyPower,
 * NotifyDisks, NotifyMonitors, DoNotDisturb).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/socket.h>
#include <linux/netlink.h>
#endif
#include <wlr/types/wlr_output.h>

#include <WINGs/WINGs.h>
#include <WINGs/WPowerSupply.h>
#include <WINGs/WDockApps.h>

/* unplugged: the time left looked for from TIME_LEFT_MS, when the charger's rate is gone, each
 * TIME_LEFT_AGAIN_MS; some batteries say 0 W for 5 to 10 seconds. Given up after TIME_LEFT_TRIES */
#define TIME_LEFT_MS 3000
#define TIME_LEFT_AGAIN_MS 1000
#define TIME_LEFT_TRIES 13
#define DISK_POLL_MS (10 * 60 * 1000)
#define DISK_FIRST_MS 60000	/* the first look, once the session has settled */
#define QUIET_SECONDS 5	/* the monitors found at the start are not news */
#define GIB (1024.0 * 1024.0 * 1024.0)

enum { LEVEL_OK, LEVEL_LOW, LEVEL_CRITICAL };

static struct {
	struct wm_server *server;
	PowerSupply *ps;
	struct wl_event_source *ueventSource, *diskTimer, *timeLeft;
	int timeLeftTries;
	int uevent;	/* the kernel's uevents, -1: none */
	bool read;	/* the battery read once: what changes after that is news */
	bool onBattery, charged;
	int level;	/* LEVEL_* said while on the battery */
	struct {
		dev_t dev;
		bool low;	/* said */
	} disks[2];
} se;

/* --- the battery and the mains power ----------------------------------------------------- */

/* the charge of every battery together (percent, -1 unknown), and the time left of the only one */
static int battery_percent(int *minutes)
{
	uint64_t now = 0, full = 0, sum = 0;
	size_t i, known = 0;

	*minutes = power_supply_minutes_left(se.ps);
	for (i = 0; i < se.ps->nbatteries; i++) {
		const Battery *b = &se.ps->batteries[i];

		if (b->full > 0 && b->now <= b->full * 2) {
			now += b->now;
			full += b->full;
		}
		if (b->capacity != UINT64_MAX) {
			sum += b->capacity;
			known++;
		}
	}
	if (full > 0 && known == se.ps->nbatteries)
		return (int)(now * 100 / full > 100 ? 100 : now * 100 / full);
	return known ? (int)(sum / known) : -1;
}

/* on the battery: the adapter says so, else what the batteries do */
static bool on_battery(void)
{
	AdapterStatus a = power_supply_status(se.ps);
	size_t i;

	if (a != ADAPTER_UNKNOWN)
		return a == ADAPTER_OFFLINE;
	for (i = 0; i < se.ps->nbatteries; i++)
		if (se.ps->batteries[i].status == BATTERY_DISCHARGING)
			return true;
	return false;
}

static bool all_full(int percent)
{
	size_t i;

	for (i = 0; i < se.ps->nbatteries; i++)
		if (se.ps->batteries[i].status != BATTERY_FULL)
			return percent >= 100;
	return se.ps->nbatteries > 0;
}

/* "45 %, about 1 h 20 min left" */
static void charge_text(char *buf, size_t size, int percent, int minutes, bool left)
{
	if (percent < 0)
		snprintf(buf, size, "%s", "");
	else if (left && minutes > 0 && minutes >= 60)
		snprintf(buf, size, _("%d %%, about %d h %02d min left"), percent, minutes / 60, minutes % 60);
	else if (left && minutes > 0)
		snprintf(buf, size, _("%d %%, about %d min left"), percent, minutes);
	else
		snprintf(buf, size, _("%d %%"), percent);
}

static const char *battery_icon(int percent, bool charging)
{
	if (charging)
		return percent >= 90 ? "battery-full-charging" : "battery-good-charging";
	if (percent <= 10)
		return "battery-caution";
	return percent <= 30 ? "battery-low" : "battery-good";
}

/* unplugged a moment ago: the time left, once it is known, added to the card still showing */
static int time_left(void *data)
{
	int minutes, percent;
	char text[160];

	(void)data;
	if (se.ps == NULL || !se.onBattery || !notify_shown(NOTE_POWER))
		return 0;
	se.ps->batteries[0].rate_avg = 0;	/* not what was read as the charger went */
	power_supply_read(se.ps);
	percent = battery_percent(&minutes);
	if (!on_battery() || percent < 0)
		return 0;
	if (minutes <= 0) {
		if (++se.timeLeftTries < TIME_LEFT_TRIES)
			wl_event_source_timer_update(se.timeLeft, TIME_LEFT_AGAIN_MS);
		return 0;
	}
	charge_text(text, sizeof(text), percent, minutes, true);
	notify_system(NOTE_POWER, NOTE_LOW, battery_icon(percent, false), _("Running on battery"), text, "");
	return 0;
}

static void battery_check(void)
{
	int minutes, percent, low = defaults_int("BatteryLowLevel", 10);
	int critical = defaults_int("BatteryCriticalLevel", 5), level;
	bool battery, full;
	char text[160];

	power_supply_read(se.ps);
	percent = battery_percent(&minutes);
	battery = on_battery();
	full = !battery && all_full(percent);
	if (critical > low)
		critical = low;
	level = !battery || percent < 0 ? LEVEL_OK : percent <= critical ? LEVEL_CRITICAL :
						     percent <= low ? LEVEL_LOW : LEVEL_OK;
	/* the charger plugged in or out */
	if (se.read && battery != se.onBattery) {
		/* the time left not yet: the rate is still the charger's (time_left) */
		charge_text(text, sizeof(text), percent, minutes, false);
		if (se.timeLeft)
			wl_event_source_timer_update(se.timeLeft, battery ? TIME_LEFT_MS : 0);
		se.timeLeftTries = 0;
		if (battery) {
			notify_system(NOTE_POWER, NOTE_LOW, battery_icon(percent, false), _("Running on battery"), text,
				      "power-unplug");
			/* up until the time left comes (of the only battery: of several it never does) */
			if (se.timeLeft && se.ps->nbatteries == 1)
				notify_keep(NOTE_POWER, TIME_LEFT_MS + TIME_LEFT_TRIES * TIME_LEFT_AGAIN_MS);
		} else {
			notify_withdraw(NOTE_BATTERY);
			notify_system(NOTE_POWER, NOTE_LOW, battery_icon(percent, true), _("Charger connected"),
				      text, "power-plug");
		}
	}
	/* low, then critical: each said once while on the battery */
	if (level > se.level) {
		charge_text(text, sizeof(text), percent, minutes, true);
		if (level == LEVEL_CRITICAL) {
			char body[256];

			snprintf(body, sizeof(body), _("%s. Connect the charger now or save your work."), text);
			notify_system(NOTE_BATTERY, NOTE_CRITICAL, "battery-empty", _("Battery critically low"), body,
				      NULL);
		} else {
			char body[256];

			snprintf(body, sizeof(body), _("%s. Connect the charger."), text);
			notify_system(NOTE_BATTERY, NOTE_NORMAL, "battery-caution", _("Battery low"), body,
				      "battery-low");
		}
	}
	if (level == LEVEL_OK && se.level != LEVEL_OK)
		notify_withdraw(NOTE_BATTERY);
	/* charged, while plugged in (not said at the start) */
	if (se.read && full && !se.charged)
		notify_system(NOTE_BATTERY, NOTE_LOW, "battery-full-charged", _("Battery charged"),
			      _("You can unplug the charger."), "battery-full");
	se.read = true;
	se.onBattery = battery;
	se.level = level;
	se.charged = full;
}

/* the batteries or the charger changed (UPower said so, or the kernel): read again */
void sysevents_power_changed(void)
{
	if (se.ps)
		battery_check();
}

#ifdef __linux__
/* a uevent of the kernel: "change@/devices/...\0ACTION=change\0SUBSYSTEM=power_supply\0..." */
static int uevent_readable(int fd, uint32_t mask, void *data)
{
	char buf[8192];
	ssize_t n;
	bool power = false;

	(void)data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		wl_event_source_remove(se.ueventSource);
		se.ueventSource = NULL;
		close(se.uevent);
		se.uevent = -1;
		return 0;
	}
	while ((n = recv(fd, buf, sizeof(buf) - 1, MSG_DONTWAIT)) > 0) {
		ssize_t i = 0;

		buf[n] = 0;
		while (i < n) {
			if (strcmp(buf + i, "SUBSYSTEM=power_supply") == 0)
				power = true;
			i += (ssize_t)strlen(buf + i) + 1;
		}
	}
	if (power)
		sysevents_power_changed();
	return 0;
}

/* the kernel's uevents (as its own, not udev's: nothing between) */
static void uevent_open(struct wl_event_loop *loop)
{
	struct sockaddr_nl addr = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);

	if (fd < 0)
		return;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return;
	}
	se.uevent = fd;
	se.ueventSource = wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, uevent_readable, NULL);
	if (se.ueventSource == NULL) {
		close(fd);
		se.uevent = -1;
	}
}
#else
static void uevent_open(struct wl_event_loop *loop)
{
	(void)loop;	/* no uevents: UPower's signals alone (sysbus.c) */
}
#endif

/* --- the disks ------------------------------------------------------------------------- */

static void disk_check(int i, const char *path, const char *where)
{
	struct statvfs fs;
	struct stat st;
	double total, avail;
	int percent = defaults_int("DiskLowPercent", 5);
	bool low;
	char body[256];

	if (!WMIsWritableDisk(path) || stat(path, &st) != 0 || statvfs(path, &fs) != 0)
		return;
	if (i > 0 && st.st_dev == se.disks[0].dev)
		return;	/* the home folder on the system's disk: told once */
	se.disks[i].dev = st.st_dev;
	total = (double)fs.f_blocks * (double)fs.f_frsize;
	avail = (double)fs.f_bavail * (double)fs.f_frsize;
	/* a few percent of a large disk is still a lot: the percentage counts under 20 GiB free */
	low = avail < 1.0 * GIB || (avail * 100.0 < total * percent && avail < 20.0 * GIB);
	if (low && !se.disks[i].low) {
		if (avail >= GIB)
			snprintf(body, sizeof(body), _("Only %.1f GB free on %s."), avail / GIB, where);
		else
			snprintf(body, sizeof(body), _("Only %.0f MB free on %s."), avail / (1024.0 * 1024.0), where);
		notify_system(NOTE_DISK, NOTE_NORMAL, "drive-harddisk", _("Low disk space"), body, NULL);
	}
	/* room again (a margin, so it does not come and go): said again the next time */
	if (!low && avail > 1.5 * GIB && avail * 100.0 >= total * percent * 1.2)
		se.disks[i].low = false;
	else if (low)
		se.disks[i].low = true;
}

static int disk_tick(void *data)
{
	(void)data;
	disk_check(0, "/", _("the system disk"));
	disk_check(1, getenv("HOME"), _("your home folder"));
	if (!se.disks[0].low && !se.disks[1].low)
		notify_withdraw(NOTE_DISK);
	wl_event_source_timer_update(se.diskTimer, DISK_POLL_MS);
	return 0;
}

/* --- the monitors ------------------------------------------------------------------------ */

static bool monitors_news(void)
{
	struct timespec now;

	if (se.server == NULL || se.server->nested)
		return false;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec - se.server->started.tv_sec >= QUIET_SECONDS;
}

static void monitor_name(struct wlr_output *o, char *buf, size_t size)
{
	if (o->make || o->model)
		snprintf(buf, size, "%s%s%s (%s)", o->make ? o->make : "", o->make && o->model ? " " : "",
			 o->model ? o->model : "", o->name);
	else
		snprintf(buf, size, "%s", o->name);
}

void notify_output_added(struct wlr_output *output)
{
	char name[256];

	notify_outputs_changed();
	if (!monitors_news())
		return;
	monitor_name(output, name, sizeof(name));
	notify_system(NOTE_DISPLAY, NOTE_LOW, "video-display", _("Monitor connected"), name,
		      "device-added");
}

void notify_output_removed(struct wlr_output *output)
{
	char name[256];

	notify_outputs_changed();
	if (!monitors_news())
		return;
	monitor_name(output, name, sizeof(name));
	notify_system(NOTE_DISPLAY, NOTE_LOW, "video-display", _("Monitor disconnected"), name,
		      "device-removed");
}

/* --- the start and the end ------------------------------------------------------------------ */

void sysevents_init(struct wm_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	se.server = server;
	se.uevent = -1;
	if (!server->nested) {
		se.ps = power_supply_create(POWER_SUPPLY_DIR);
		if (se.ps == NULL)
			se.ps = power_supply_create_apm();
		if (se.ps && se.ps->nbatteries == 0) {
			power_supply_destroy(se.ps);
			se.ps = NULL;	/* a desktop computer: no battery to watch */
		}
		if (se.ps) {
			uevent_open(loop);
			se.timeLeft = wl_event_loop_add_timer(loop, time_left, NULL);
			battery_check();	/* low already at the start: said now */
		}
	}
	if (WMHasWritableDisk())	/* a read-only system, a live one: no disk of its own to fill */
		se.diskTimer = wl_event_loop_add_timer(loop, disk_tick, NULL);
	if (se.diskTimer)
		wl_event_source_timer_update(se.diskTimer, DISK_FIRST_MS);
}

void sysevents_finish(void)
{
	if (se.ueventSource)
		wl_event_source_remove(se.ueventSource);
	if (se.uevent >= 0)
		close(se.uevent);
	se.ueventSource = NULL;
	se.uevent = -1;
	if (se.diskTimer)
		wl_event_source_remove(se.diskTimer);
	se.diskTimer = NULL;
	if (se.timeLeft)
		wl_event_source_remove(se.timeLeft);
	se.timeLeft = NULL;
	if (se.ps)
		power_supply_destroy(se.ps);
	se.ps = NULL;
	se.server = NULL;
}
