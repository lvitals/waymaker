/*
 * batteryface.h -- the picture of waybattery, apart from the window so the
 * tests can draw it
 *
 * The same display as wayclock's: the seven segment VFD digits, lit or
 * dimmed, on dark panels with a sunken bezel.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_BATTERYFACE_H
#define WAYMAKER_APPS_BATTERYFACE_H

#include <WINGs/WCanvas.h>
#include <WINGs/WPowerSupply.h>

#define BATTERY_LOW_PERCENT 15	/* discharging at or below: the display turns amber */
#define BATTERY_COLOR_LOW 0xffffaa22u
#define BATTERY_COLOR_LOW_OFF 0xff2a1b08u

/*
 * Above, the battery with its charge and a bolt while on mains power, and
 * the charge in percent; below, the time left (H:MM), or what the battery
 * does when there is no time to tell (FULL, CHRG, AC...).
 */
void batteryface_draw(Canvas *cv, const PowerSupply *ps);
/* time_large: the time left in the large display (negative until empty), the charge above */
void batteryface_draw_mode(Canvas *cv, const PowerSupply *ps, int time_large);

#endif
