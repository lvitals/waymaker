/*
 * batterytext.c -- the four lines waybattery shows
 *
 * The text of waybattery's picture.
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
#include "batterytext.h"

#include <stdio.h>
#include <string.h>

void battery_text(const PowerSupply *ps, BatteryText *out)
{
	AdapterStatus derived = ADAPTER_UNKNOWN, status;
	char *l3 = out->line[3];

	memset(out, 0, sizeof(*out));
	if (ps->nbatteries > 0) {
		const Battery *bat = &ps->batteries[0];
		const char *s;

		if (bat->capacity <= 100)
			snprintf(out->line[0], sizeof(out->line[0]), "%3u%%", (unsigned)bat->capacity);
		else
			snprintf(out->line[0], sizeof(out->line[0]), "???%%");
		switch (bat->status) {
		case BATTERY_CHARGING:
			s = "CHRG";
			derived = ADAPTER_ONLINE;
			break;
		case BATTERY_DISCHARGING:
			s = "DISC";
			derived = ADAPTER_OFFLINE;
			break;
		case BATTERY_NOT_CHARGING:
			s = "----";
			break;
		case BATTERY_FULL:
			s = "FULL";
			derived = ADAPTER_ONLINE;
			break;
		default:
			s = "UNKN";
			break;
		}
		snprintf(out->line[1], sizeof(out->line[1]), "%s", s);
		if (bat->remaining_min >= 0)
			snprintf(out->line[2], sizeof(out->line[2]), "%2d:%02d", bat->remaining_min / 60,
				 bat->remaining_min % 60);
	}
	/* no adapter says: what the battery does tells */
	status = power_supply_status(ps);
	if (status == ADAPTER_UNKNOWN)
		status = derived;
	switch (status) {
	case ADAPTER_OFFLINE:
		snprintf(l3, sizeof(out->line[3]), "no pwr");
		break;
	case ADAPTER_ONLINE:
		snprintf(l3, sizeof(out->line[3]), " AC ");
		break;
	default:
		snprintf(l3, sizeof(out->line[3]), "? pwr ?");
		break;
	}
}
