/*
 * batterytext.h -- the four lines waybattery shows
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
#ifndef WAYMAKER_APPS_BATTERYTEXT_H
#define WAYMAKER_APPS_BATTERYTEXT_H

#include <WINGs/WPowerSupply.h>

#define BATTERY_TEXT_LINES 4

typedef struct {
	/* " 87%", "CHRG", " 1:05", " AC "; empty when there is nothing to say */
	char line[BATTERY_TEXT_LINES][16];
} BatteryText;

/* from the state last read; the first battery stands for all */
void battery_text(const PowerSupply *ps, BatteryText *out);

#endif
