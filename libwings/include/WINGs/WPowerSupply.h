/*
 * WPowerSupply.h -- batteries and power adapters, as Linux shows them in
 * /sys/class/power_supply, else as ACPI's sysctl (FreeBSD) or apm(8) tells them (the BSDs)
 *
 * The directory is a parameter so the tests can build one of their own.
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
#ifndef _WPOWERSUPPLY_H_
#define _WPOWERSUPPLY_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stdint.h>
#include <stddef.h>

#define POWER_SUPPLY_DIR "/sys/class/power_supply"

typedef enum {
	BATTERY_UNKNOWN = 0,
	BATTERY_CHARGING,
	BATTERY_DISCHARGING,
	BATTERY_NOT_CHARGING,
	BATTERY_FULL
} BatteryStatus;

/* ordered: the aggregate status of several adapters is the largest */
typedef enum {
	ADAPTER_UNKNOWN = 0,
	ADAPTER_OFFLINE,
	ADAPTER_ONLINE
} AdapterStatus;

typedef struct {
	char *name;
	char *path;
	char *model;	/* "manufacturer model_name"; NULL: unknown */
	uint64_t capacity;	/* percent; UINT64_MAX: unknown */
	BatteryStatus status;
	int remaining_min;	/* until full or empty; -1: unknown */
	/* the rate (µW or µA) averaged over the last readings, so the time left
	 * does not jump with the load; 0: none yet */
	double rate_avg;
	BatteryStatus rate_status;	/* what the average was taken for */
	uint64_t now, full, rate;	/* the last reading; rate 0: none or not believable */
} Battery;

typedef struct {
	char *name;
	char *path;
	AdapterStatus status;
} PowerAdapter;

typedef struct {
	Battery *batteries;
	size_t nbatteries;
	PowerAdapter *adapters;
	size_t nadapters;
} PowerSupply;

/* the batteries and adapters in dir (POWER_SUPPLY_DIR); NULL if unreadable. Where the system has no
 * POWER_SUPPLY_DIR (the BSDs), what ACPI or apm(8) tells: power_supply_create_acpi, _apm */
PowerSupply *power_supply_create(const char *dir);
/* the battery and the mains power as apm -l -a -b -m tell them, NULL: no apm or no battery */
PowerSupply *power_supply_create_apm(void);
/* the same as ACPI tells it through sysctl (FreeBSD, DragonFly: hw.acpi.battery), NULL: none or not there */
PowerSupply *power_supply_create_acpi(void);
void power_supply_destroy(PowerSupply *ps);
/* reads their state again */
void power_supply_read(PowerSupply *ps);
AdapterStatus power_supply_status(const PowerSupply *ps);
/* minutes until the computer's only battery is empty; -1: unknown, several, or not discharging
 * (just unplugged it may say Charging a while: its time is still the one until full) */
int power_supply_minutes_left(const PowerSupply *ps);

BatteryStatus battery_status_parse(const char *s);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
