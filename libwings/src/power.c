/*
 * power.c -- batteries and power adapters in /sys/class/power_supply (Linux),
 * else as ACPI tells them through sysctl (FreeBSD, DragonFly), else as apm(8)
 * tells them (OpenBSD, NetBSD)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#if defined(__FreeBSD__) || defined(__DragonFly__)
#undef _XOPEN_SOURCE	/* sysctl's types are BSD's, hidden under POSIX alone */
#define HAVE_ACPI_SYSCTL 1
#endif
#include "WINGs/WPowerSupply.h"
#include "WINGs/WCmdRun.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef HAVE_ACPI_SYSCTL
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

#define PATH_LEN 512
#define VALUE_LEN 64

static char *str_dup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = malloc(n);

	if (d)
		memcpy(d, s, n);
	return d;
}

static char *path_join(const char *dir, const char *name)
{
	size_t n = strlen(dir) + strlen(name) + 2;
	char *p = malloc(n);

	if (p)
		snprintf(p, n, "%s/%s", dir, name);
	return p;
}

/* the first line of dir/file, without its newline */
static int read_value(const char *dir, const char *file, char *buf, size_t size)
{
	char path[PATH_LEN];
	FILE *fp;
	size_t len;

	if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, file) >= sizeof(path))
		return 0;
	fp = fopen(path, "r");
	if (fp == NULL)
		return 0;
	if (fgets(buf, (int)size, fp) == NULL) {
		fclose(fp);
		return 0;
	}
	fclose(fp);
	len = strlen(buf);
	if (len > 0 && buf[len - 1] == '\n')
		buf[--len] = '\0';
	return 1;
}

static int read_u64(const char *dir, const char *file, uint64_t *out)
{
	char buf[VALUE_LEN], *end;
	unsigned long long v;

	if (!read_value(dir, file, buf, sizeof(buf)) || buf[0] < '0' || buf[0] > '9')
		return 0;
	errno = 0;
	v = strtoull(buf, &end, 10);
	if (errno != 0 || (*end != '\0' && *end != ' '))
		return 0;
	*out = (uint64_t)v;
	return 1;
}

BatteryStatus battery_status_parse(const char *s)
{
	if (strcmp(s, "Charging") == 0)
		return BATTERY_CHARGING;
	if (strcmp(s, "Discharging") == 0)
		return BATTERY_DISCHARGING;
	if (strcmp(s, "Not charging") == 0)
		return BATTERY_NOT_CHARGING;
	if (strcmp(s, "Full") == 0)
		return BATTERY_FULL;
	return BATTERY_UNKNOWN;
}

/* "manufacturer model_name" as the battery tells them, NULL: neither */
static char *battery_model(const char *path)
{
	char maker[VALUE_LEN] = "", model[VALUE_LEN] = "", out[2 * VALUE_LEN + 2];
	char *p;

	read_value(path, "manufacturer", maker, sizeof(maker));
	read_value(path, "model_name", model, sizeof(model));
	for (p = maker + strlen(maker); p > maker && p[-1] == ' '; )
		*--p = '\0';
	for (p = model + strlen(model); p > model && p[-1] == ' '; )
		*--p = '\0';
	if (*maker == '\0' && *model == '\0')
		return NULL;
	snprintf(out, sizeof(out), "%s%s%s", maker, *maker && *model ? " " : "", model);
	return str_dup(out);
}

static int cmp_battery(const void *a, const void *b)
{
	return strcmp(((const Battery *)a)->name, ((const Battery *)b)->name);
}

/* --- the BSDs: apm(8) ----------------------------------------------------- */

/* apm with one option: its number (-l 87, -a 1, -b 3, -m 65), -1 when it does not answer */
static int apm_number(const char *option)
{
	const char *args[] = { option, NULL };
	int status = 1, v = -1;
	char *out = cmd_run("apm", args, 0, &status);

	if (out && status == 0 && sscanf(out, "%d", &v) != 1)
		v = -1;
	free(out);
	return status == 0 ? v : -1;
}

PowerSupply *power_supply_create_apm(void)
{
	PowerSupply *ps;
	int life = apm_number("-l"), state = apm_number("-b");

	/* no apm, or no battery (-b 4: absent; 255, -1: unknown) */
	if (life < 0 || life > 100 || state == 4)
		return NULL;
	ps = calloc(1, sizeof(*ps));
	if (ps == NULL)
		return NULL;
	ps->batteries = calloc(1, sizeof(*ps->batteries));
	ps->adapters = calloc(1, sizeof(*ps->adapters));
	if (ps->batteries == NULL || ps->adapters == NULL) {
		power_supply_destroy(ps);
		return NULL;
	}
	ps->batteries[0].name = str_dup("apm");	/* path NULL: read through apm */
	ps->batteries[0].capacity = UINT64_MAX;
	ps->batteries[0].remaining_min = -1;
	ps->nbatteries = 1;
	ps->adapters[0].name = str_dup("apm");
	ps->nadapters = 1;
	return ps;
}

static void apm_read(PowerSupply *ps)
{
	int life = apm_number("-l"), ac = apm_number("-a"), state = apm_number("-b"), minutes = apm_number("-m");
	Battery *bat = &ps->batteries[0];

	ps->adapters[0].status = ac == 1 ? ADAPTER_ONLINE : ac == 0 ? ADAPTER_OFFLINE : ADAPTER_UNKNOWN;
	bat->capacity = life >= 0 && life <= 100 ? (uint64_t)life : UINT64_MAX;
	if (state == 3)
		bat->status = BATTERY_CHARGING;
	else if (ac == 1)
		bat->status = life >= 100 ? BATTERY_FULL : BATTERY_NOT_CHARGING;
	else if (ac == 0)
		bat->status = BATTERY_DISCHARGING;
	else
		bat->status = BATTERY_UNKNOWN;
	bat->remaining_min = minutes > 0 && bat->status == BATTERY_DISCHARGING ? minutes : -1;
}

/* --- FreeBSD, DragonFly: ACPI through sysctl (acpi_battery(4)) --------------- */

#ifdef HAVE_ACPI_SYSCTL
#define ACPI_STATE_DISCHARGING 0x1	/* hw.acpi.battery.state, as acpiio.h has them */
#define ACPI_STATE_CHARGING 0x2
#define ACPI_STATE_ABSENT 0x7

static int acpi_number(const char *name, int fallback)
{
	int v;
	size_t len = sizeof(v);

	return sysctlbyname(name, &v, &len, NULL, 0) == 0 && len == sizeof(v) ? v : fallback;
}

/* all the batteries as one (the kernel adds them up), and the mains power; NULL: no battery */
PowerSupply *power_supply_create_acpi(void)
{
	PowerSupply *ps;

	if (acpi_number("hw.acpi.battery.units", 0) <= 0 ||
	    acpi_number("hw.acpi.battery.state", ACPI_STATE_ABSENT) == ACPI_STATE_ABSENT)
		return NULL;
	ps = calloc(1, sizeof(*ps));
	if (ps == NULL)
		return NULL;
	ps->batteries = calloc(1, sizeof(*ps->batteries));
	ps->adapters = calloc(1, sizeof(*ps->adapters));
	if (ps->batteries == NULL || ps->adapters == NULL) {
		power_supply_destroy(ps);
		return NULL;
	}
	ps->batteries[0].name = str_dup("acpi");	/* path NULL: read through sysctl */
	ps->batteries[0].capacity = UINT64_MAX;
	ps->batteries[0].remaining_min = -1;
	ps->nbatteries = 1;
	ps->adapters[0].name = str_dup("acpi");
	ps->nadapters = 1;
	return ps;
}

static void acpi_read(PowerSupply *ps)
{
	int life = acpi_number("hw.acpi.battery.life", -1), state = acpi_number("hw.acpi.battery.state", -1);
	int ac = acpi_number("hw.acpi.acline", -1), minutes = acpi_number("hw.acpi.battery.time", -1);
	Battery *bat = &ps->batteries[0];

	ps->adapters[0].status = ac == 1 ? ADAPTER_ONLINE : ac == 0 ? ADAPTER_OFFLINE : ADAPTER_UNKNOWN;
	bat->capacity = life >= 0 && life <= 100 ? (uint64_t)life : UINT64_MAX;
	if (state < 0 || state == ACPI_STATE_ABSENT)
		bat->status = BATTERY_UNKNOWN;
	else if (state & ACPI_STATE_CHARGING)
		bat->status = BATTERY_CHARGING;
	else if (state & ACPI_STATE_DISCHARGING)
		bat->status = BATTERY_DISCHARGING;
	else if (ac == 1)
		/* on mains power and neither: full, or held short of it (a charge threshold) */
		bat->status = life >= 100 ? BATTERY_FULL : BATTERY_NOT_CHARGING;
	else
		bat->status = BATTERY_UNKNOWN;
	/* the kernel's estimate (the minutes left while it discharges) */
	bat->remaining_min = minutes > 0 && bat->status == BATTERY_DISCHARGING ? minutes : -1;
}
#else
PowerSupply *power_supply_create_acpi(void)
{
	return NULL;
}
#endif

PowerSupply *power_supply_create(const char *dir)
{
	PowerSupply *ps;
	DIR *d;
	struct dirent *ent;

	d = opendir(dir);
	if (d == NULL) {
		/* no /sys (the BSDs), for the system's own directory: what ACPI tells (FreeBSD), else apm */
		if (strcmp(dir, POWER_SUPPLY_DIR) != 0)
			return NULL;
		ps = power_supply_create_acpi();
		return ps ? ps : power_supply_create_apm();
	}
	ps = calloc(1, sizeof(*ps));
	if (ps == NULL) {
		closedir(d);
		return NULL;
	}
	while ((ent = readdir(d)) != NULL) {
		char type[VALUE_LEN], *path;

		if (ent->d_name[0] == '.')
			continue;
		path = path_join(dir, ent->d_name);
		if (path == NULL)
			continue;
		if (!read_value(path, "type", type, sizeof(type))) {
			free(path);
			continue;
		}
		if (strcmp(type, "Battery") == 0) {
			char scope[VALUE_LEN];
			Battery *n;

			/* a mouse's or a headset's battery is the device's, not the computer's */
			if (read_value(path, "scope", scope, sizeof(scope)) && strcmp(scope, "Device") == 0) {
				free(path);
				continue;
			}
			n = realloc(ps->batteries, (ps->nbatteries + 1) * sizeof(*n));

			if (n == NULL) {
				free(path);
				continue;
			}
			ps->batteries = n;
			memset(&n[ps->nbatteries], 0, sizeof(*n));
			n[ps->nbatteries].name = str_dup(ent->d_name);
			n[ps->nbatteries].path = path;
			n[ps->nbatteries].model = battery_model(path);
			n[ps->nbatteries].capacity = UINT64_MAX;
			n[ps->nbatteries].remaining_min = -1;
			ps->nbatteries++;
		} else {
			/* anything else may tell whether it is online */
			PowerAdapter *n = realloc(ps->adapters, (ps->nadapters + 1) * sizeof(*n));

			if (n == NULL) {
				free(path);
				continue;
			}
			ps->adapters = n;
			n[ps->nadapters].name = str_dup(ent->d_name);
			n[ps->nadapters].path = path;
			n[ps->nadapters].status = ADAPTER_UNKNOWN;
			ps->nadapters++;
		}
	}
	closedir(d);
	/* readdir() has no order: BAT0 before BAT1 */
	if (ps->nbatteries > 1)
		qsort(ps->batteries, ps->nbatteries, sizeof(*ps->batteries), cmp_battery);
	return ps;
}

void power_supply_destroy(PowerSupply *ps)
{
	size_t i;

	if (ps == NULL)
		return;
	for (i = 0; i < ps->nbatteries; i++) {
		free(ps->batteries[i].name);
		free(ps->batteries[i].path);
		free(ps->batteries[i].model);
	}
	for (i = 0; i < ps->nadapters; i++) {
		free(ps->adapters[i].name);
		free(ps->adapters[i].path);
	}
	free(ps->batteries);
	free(ps->adapters);
	free(ps);
}

/* above this the controller is wrong (one reports 555 W): no rate */
#define MAX_POWER_UW 200000000ull	/* 200 W */
#define MAX_CURRENT_UA 20000000ull	/* 20 A */
/* the weight of a new reading: about the last 30 (seconds, read every second) */
#define RATE_WEIGHT (1.0 / 30.0)

static void battery_read(Battery *bat)
{
	char buf[VALUE_LEN];
	uint64_t now = 0, full = 0, rate = 0, max = MAX_CURRENT_UA;

	if (!read_u64(bat->path, "capacity", &bat->capacity))
		bat->capacity = UINT64_MAX;
	bat->status = read_value(bat->path, "status", buf, sizeof(buf)) ?
		battery_status_parse(buf) : BATTERY_UNKNOWN;

	/* charge in µAh and current in µA, or energy in µWh and power in µW,
	 * depending on the controller */
	if (!read_u64(bat->path, "charge_now", &now) || !read_u64(bat->path, "charge_full", &full) ||
	    !read_u64(bat->path, "current_now", &rate)) {
		max = MAX_POWER_UW;
		if (!read_u64(bat->path, "energy_now", &now) ||
		    !read_u64(bat->path, "energy_full", &full) ||
		    !read_u64(bat->path, "power_now", &rate))
			rate = 0;
	}
	bat->now = now;
	bat->full = full;
	bat->rate = rate <= max ? rate : 0;
}

/* the time left from the average rate, once the status is settled */
static void battery_remaining(Battery *bat)
{
	if (bat->status != BATTERY_DISCHARGING && bat->status != BATTERY_CHARGING) {
		bat->rate_avg = 0;
		bat->remaining_min = -1;
		return;
	}
	if (bat->rate_status != bat->status)
		bat->rate_avg = 0;	/* plugged or unplugged: start again */
	bat->rate_status = bat->status;
	if (bat->rate > 0)
		bat->rate_avg = bat->rate_avg > 0 ?
			bat->rate_avg + RATE_WEIGHT * ((double)bat->rate - bat->rate_avg) : (double)bat->rate;
	if (bat->rate_avg <= 0)
		bat->remaining_min = -1;
	else if (bat->status == BATTERY_DISCHARGING)
		bat->remaining_min = (int)((double)bat->now / bat->rate_avg * 60.0);
	else
		bat->remaining_min = (int)((double)(bat->full > bat->now ? bat->full - bat->now : 0) /
					   bat->rate_avg * 60.0);
}

void power_supply_read(PowerSupply *ps)
{
	size_t i;

	if (ps->nbatteries == 1 && ps->batteries[0].path == NULL) {
#ifdef HAVE_ACPI_SYSCTL
		if (strcmp(ps->batteries[0].name, "acpi") == 0) {
			acpi_read(ps);
			return;
		}
#endif
		apm_read(ps);
		return;
	}
	for (i = 0; i < ps->nbatteries; i++)
		battery_read(&ps->batteries[i]);
	for (i = 0; i < ps->nadapters; i++) {
		uint64_t v;

		if (read_u64(ps->adapters[i].path, "online", &v))
			ps->adapters[i].status = v ? ADAPTER_ONLINE : ADAPTER_OFFLINE;
		else
			ps->adapters[i].status = ADAPTER_UNKNOWN;
	}
	for (i = 0; i < ps->nbatteries; i++) {
		Battery *bat = &ps->batteries[i];

		/* some firmwares (IdeaPad) say Full short of 100%: on mains power it
		 * is charging still, full only when it is */
		if (bat->status == BATTERY_FULL && bat->capacity < 100 &&
		    power_supply_status(ps) == ADAPTER_ONLINE)
			bat->status = BATTERY_CHARGING;
		battery_remaining(bat);
	}
}

AdapterStatus power_supply_status(const PowerSupply *ps)
{
	AdapterStatus status = ADAPTER_UNKNOWN;
	size_t i;

	for (i = 0; i < ps->nadapters; i++)
		if (ps->adapters[i].status > status)
			status = ps->adapters[i].status;
	return status;
}

int power_supply_minutes_left(const PowerSupply *ps)
{
	if (ps->nbatteries != 1 || ps->batteries[0].status != BATTERY_DISCHARGING)
		return -1;
	return ps->batteries[0].remaining_min;
}
