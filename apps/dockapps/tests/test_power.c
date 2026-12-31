/*
 * test_power.c -- batteries and adapters, from a power_supply directory
 * built in a temporary directory
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../batterytext.h"
#include <WINGs/WPowerSupply.h>
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[64];

static void put(const char *dev, const char *file, const char *value)
{
	char path[256];
	FILE *fp;

	snprintf(path, sizeof(path), "%s/%s", root, dev);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/%s/%s", root, dev, file);
	fp = fopen(path, "w");
	if (fp) {
		fprintf(fp, "%s\n", value);
		fclose(fp);
	}
}

static void drop(const char *dev, const char *file)
{
	char path[256];

	snprintf(path, sizeof(path), "%s/%s/%s", root, dev, file);
	unlink(path);
}

static void cleanup(void)
{
	static const char *const files[] = { "type", "capacity", "status", "charge_now",
		"charge_full", "current_now", "energy_now", "energy_full", "power_now", "online", "scope", "manufacturer", "model_name" };
	static const char *const devs[] = { "BAT0", "BAT1", "AC", "junk", "mouse" };
	char path[256];
	size_t d, f;

	for (d = 0; d < sizeof(devs) / sizeof(devs[0]); d++) {
		for (f = 0; f < sizeof(files) / sizeof(files[0]); f++)
			drop(devs[d], files[f]);
		snprintf(path, sizeof(path), "%s/%s", root, devs[d]);
		rmdir(path);
	}
	rmdir(root);
}

static void testStatusParse(void)
{
	CHECK_INT(battery_status_parse("Charging"), BATTERY_CHARGING);
	CHECK_INT(battery_status_parse("Discharging"), BATTERY_DISCHARGING);
	CHECK_INT(battery_status_parse("Not charging"), BATTERY_NOT_CHARGING);
	CHECK_INT(battery_status_parse("Full"), BATTERY_FULL);
	CHECK_INT(battery_status_parse("Weird"), BATTERY_UNKNOWN);
}

static void testMissingDir(void)
{
	CHECK(power_supply_create("/nonexistent/power_supply") == NULL);
}

static void testDischarging(void)
{
	PowerSupply *ps;
	BatteryText t;

	put("BAT1", "type", "Battery");
	put("BAT0", "type", "Battery");
	put("BAT0", "capacity", "87");
	put("BAT0", "status", "Discharging");
	/* charge based: 3000 mAh left at 2000 mA: 90 minutes */
	put("BAT0", "charge_now", "3000000");
	put("BAT0", "charge_full", "5000000");
	put("BAT0", "current_now", "2000000");
	put("AC", "type", "Mains");
	put("AC", "online", "0");
	put("junk", "uevent", "x");	/* no type: left out */

	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	CHECK_INT(ps->nbatteries, 2);
	CHECK_INT(ps->nadapters, 1);
	CHECK_STR(ps->batteries[0].name, "BAT0");
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].capacity, 87);
	CHECK_INT(ps->batteries[0].status, BATTERY_DISCHARGING);
	CHECK_INT(ps->batteries[0].remaining_min, 90);
	CHECK_INT(ps->batteries[1].capacity, UINT64_MAX);
	CHECK_INT(ps->batteries[1].remaining_min, -1);
	CHECK_INT(power_supply_status(ps), ADAPTER_OFFLINE);

	battery_text(ps, &t);
	CHECK_STR(t.line[0], " 87%");
	CHECK_STR(t.line[1], "DISC");
	CHECK_STR(t.line[2], " 1:30");
	CHECK_STR(t.line[3], "no pwr");
	power_supply_destroy(ps);
	drop("junk", "uevent");
}

/* a mouse's battery is not the computer's; the model tells the others apart */
static void testDeviceBattery(void)
{
	PowerSupply *ps;

	put("mouse", "type", "Battery");
	put("mouse", "scope", "Device");
	put("mouse", "capacity", "30");
	put("mouse", "status", "Discharging");
	put("BAT0", "manufacturer", "LGC");
	put("BAT0", "model_name", "L16M2PB1  ");
	put("BAT1", "model_name", "45N1");

	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	CHECK_INT(ps->nbatteries, 2);
	CHECK_STR(ps->batteries[0].name, "BAT0");
	CHECK_STR(ps->batteries[1].name, "BAT1");
	CHECK_STR(ps->batteries[0].model, "LGC L16M2PB1");
	CHECK_STR(ps->batteries[1].model, "45N1");
	power_supply_destroy(ps);
	drop("BAT1", "model_name");
	ps = power_supply_create(root);
	CHECK(ps != NULL && ps->batteries[1].model == NULL);
	power_supply_destroy(ps);
	drop("BAT0", "manufacturer");
	drop("BAT0", "model_name");
	drop("mouse", "type");
}

static void testCharging(void)
{
	PowerSupply *ps;
	BatteryText t;

	put("BAT0", "status", "Charging");
	/* energy based: 30 Wh to go at 20 W: 90 minutes */
	drop("BAT0", "charge_now");
	put("BAT0", "energy_now", "20000000");
	put("BAT0", "energy_full", "50000000");
	put("BAT0", "power_now", "20000000");
	put("AC", "online", "1");
	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].remaining_min, 90);
	battery_text(ps, &t);
	CHECK_STR(t.line[1], "CHRG");
	CHECK_STR(t.line[3], " AC ");
	power_supply_destroy(ps);
}

static void testDerivedStatus(void)
{
	PowerSupply *ps;
	BatteryText t;

	/* no adapter tells: a full battery means mains power */
	drop("AC", "online");
	put("BAT0", "status", "Full");
	put("BAT0", "capacity", "250");
	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	power_supply_read(ps);
	battery_text(ps, &t);
	CHECK_STR(t.line[0], "???%");
	CHECK_STR(t.line[1], "FULL");
	CHECK_STR(t.line[2], "");
	CHECK_STR(t.line[3], " AC ");
	power_supply_destroy(ps);
}

/* the IdeaPad: Full at 96% on mains, and a power_now of 555 W */
static void testFirmwareQuirks(void)
{
	PowerSupply *ps;
	BatteryText t;

	put("BAT0", "status", "Full");
	put("BAT0", "capacity", "96");
	put("BAT0", "energy_now", "30640000");
	put("BAT0", "energy_full", "31820000");
	put("BAT0", "power_now", "555397000");
	put("AC", "online", "1");
	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].status, BATTERY_CHARGING);
	CHECK_INT(ps->batteries[0].remaining_min, -1);	/* no time from 555 W */
	battery_text(ps, &t);
	CHECK_STR(t.line[1], "CHRG");
	CHECK_STR(t.line[3], " AC ");

	/* full only at 100% */
	put("BAT0", "capacity", "100");
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].status, BATTERY_FULL);

	/* unplugged at 96%, Full stays what the firmware says: not charging */
	put("BAT0", "capacity", "96");
	put("AC", "online", "0");
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].status, BATTERY_FULL);
	power_supply_destroy(ps);
}

/* the time left follows the average rate, not each reading */
static void testSmoothedRate(void)
{
	PowerSupply *ps;

	put("BAT0", "status", "Discharging");
	put("BAT0", "energy_now", "20000000");
	put("BAT0", "power_now", "10000000");	/* 20 Wh at 10 W: 120 minutes */
	put("AC", "online", "0");
	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].remaining_min, 120);
	/* a spike to 40 W for a second moves it a little, not to 30 minutes */
	put("BAT0", "power_now", "40000000");
	power_supply_read(ps);
	CHECK(ps->batteries[0].remaining_min > 100 && ps->batteries[0].remaining_min < 120);
	/* plugged in: the average starts again */
	put("BAT0", "status", "Charging");
	put("BAT0", "energy_full", "30000000");
	put("BAT0", "power_now", "20000000");	/* 10 Wh to go at 20 W: 30 minutes */
	put("AC", "online", "1");
	power_supply_read(ps);
	CHECK_INT(ps->batteries[0].remaining_min, 30);
	power_supply_destroy(ps);
}

/* unplugged at 98%: the battery says Charging a moment more, and its minute is the one until full */
static void testMinutesLeft(void)
{
	PowerSupply *ps;

	drop("BAT1", "type");	/* the second battery of the tests before: no battery without it */
	put("BAT0", "capacity", "98");
	put("BAT0", "status", "Charging");
	put("BAT0", "energy_now", "36700000");
	put("BAT0", "energy_full", "37470000");
	put("BAT0", "power_now", "30000000");
	put("AC", "online", "0");
	ps = power_supply_create(root);
	CHECK(ps != NULL);
	if (ps == NULL)
		return;
	power_supply_read(ps);
	CHECK_INT(ps->nbatteries, 1);
	CHECK_INT(ps->batteries[0].remaining_min, 1);
	CHECK_INT(power_supply_minutes_left(ps), -1);
	/* it discharges: the time until empty */
	put("BAT0", "status", "Discharging");
	put("BAT0", "power_now", "14680000");
	power_supply_read(ps);
	CHECK_INT(power_supply_minutes_left(ps), 150);
	power_supply_destroy(ps);
}

static void testNoBattery(void)
{
	PowerSupply ps;
	BatteryText t;

	memset(&ps, 0, sizeof(ps));
	battery_text(&ps, &t);
	CHECK_STR(t.line[0], "");
	CHECK_STR(t.line[3], "? pwr ?");
}

/* the BSDs: what apm(8) says (a fake apm in PATH), the same model as /sys's */
static void testApm(void)
{
	char bin[600], apm[700], path[1400];
	const char *old = getenv("PATH");
	char *saved = old ? strdup(old) : NULL;
	PowerSupply *ps;
	FILE *f;

	snprintf(bin, sizeof(bin), "%s/apmbin", root);
	mkdir(bin, 0700);
	snprintf(apm, sizeof(apm), "%s/apm", bin);
	f = fopen(apm, "w");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	/* -l 42%, -a off mains, -b 1 (low), -m 95 minutes */
	fputs("#!/bin/sh\ncase \"$1\" in -l) echo 42;; -a) echo 0;; -b) echo 1;; -m) echo 95;; esac\n", f);
	fclose(f);
	chmod(apm, 0755);
	snprintf(path, sizeof(path), "%s:/bin:/usr/bin", bin);
	setenv("PATH", path, 1);
	ps = power_supply_create_apm();
	CHECK(ps != NULL && ps->nbatteries == 1 && ps->nadapters == 1);
	if (ps) {
		power_supply_read(ps);
		CHECK(ps->batteries[0].capacity == 42);
		CHECK(ps->batteries[0].status == BATTERY_DISCHARGING);
		CHECK(ps->batteries[0].remaining_min == 95);
		CHECK(power_supply_status(ps) == ADAPTER_OFFLINE);
		power_supply_destroy(ps);
	}
	/* no battery: -b 4 */
	f = fopen(apm, "w");
	if (f) {
		fputs("#!/bin/sh\ncase \"$1\" in -l) echo 255;; -b) echo 4;; *) echo 1;; esac\n", f);
		fclose(f);
	}
	CHECK(power_supply_create_apm() == NULL);
	if (saved) {
		setenv("PATH", saved, 1);
		free(saved);
	}
	unlink(apm);
	rmdir(bin);
}

/* FreeBSD: ACPI through sysctl, when the computer has a battery (a desktop has none) */
static void testAcpi(void)
{
	PowerSupply *ps = power_supply_create_acpi();

#if !defined(__FreeBSD__) && !defined(__DragonFly__)
	CHECK(ps == NULL);
#endif
	if (ps == NULL)
		return;
	CHECK(ps->nbatteries == 1 && ps->nadapters == 1 && ps->batteries[0].path == NULL);
	power_supply_read(ps);
	CHECK(ps->batteries[0].capacity <= 100);
	CHECK(ps->batteries[0].status != BATTERY_DISCHARGING || power_supply_status(ps) != ADAPTER_ONLINE);
	power_supply_destroy(ps);
}

int main(void)
{
	snprintf(root, sizeof(root), "test_power.XXXXXX");
	if (mkdtemp(root) == NULL) {
		perror("mkdtemp");
		return 1;
	}
	RUN(testStatusParse);
	RUN(testMissingDir);
	RUN(testDischarging);
	RUN(testDeviceBattery);
	RUN(testCharging);
	RUN(testDerivedStatus);
	RUN(testFirmwareQuirks);
	RUN(testApm);
	RUN(testAcpi);
	RUN(testSmoothedRate);
	RUN(testMinutesLeft);
	RUN(testNoBattery);
	cleanup();
	return testsDone();
}
