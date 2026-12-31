/*
 * idle.c -- when nobody uses the computer: the screen dimmed, then off,
 * the computer suspended; a low battery saving power
 *
 *   ScreenBlankDelay (300 seconds; 0: never): the monitors turned off after
 *     that long without a key, the pointer, a touch; on again at the next;
 *   IdleDimScreen (YES): the backlight lowered a while before (four fifths
 *     of the delay), back as it was at the next touch;
 *   AutoSuspendOnBattery (900 seconds; 0: never), AutoSuspendOnAC (0): the
 *     computer suspended after that long, on battery or on mains power;
 *   PowerSaverOnLowBattery (YES): the power-saver profile of the power
 *     profiles service of the system bus (Waymaker's wmpowerd, or another
 *     of that interface; where the system has one)
 *     while the battery is low (20% or less) and not charging, the mode
 *     before back once it charges.
 *
 * A program playing a video asks the screen to stay on: nothing of this
 * happens meanwhile. It asks through Wayland (idle-inhibit: heard while
 * its window shows on a monitor, not minimized, on another workspace or
 * covered), or through D-Bus (org.freedesktop.ScreenSaver, the portal's
 * Inhibit: screensaver.c, apps/portal/), where a program asks instead that
 * the computer only not be suspended (org.freedesktop.PowerManagement):
 * the screen still dims and turns off then. Other programs (a screen
 * locker) are told when the session is idle (ext-idle-notify). Inside
 * another desktop its own does all this, and without a seat (headless) nobody. The batteries are /sys's on Linux, apm's on the
 * BSDs (WPowerSupply.h); suspending is the system's own command (WINGs'
 * WMPowerActionCommand: systemctl, loginctl, zzz, apm...).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDockApps.h>
#include <WINGs/WPowerSupply.h>

#define LOW_BATTERY 20	/* percent */
#define BATTERY_CHECK_MS 60000
#define INHIBITOR_CHECK_MS 10000	/* a window asking the screen on: shown yet? */

enum stage { ACTIVE, DIMMED, BLANKED };

static struct {
	struct wm_server *server;
	struct wlr_idle_inhibit_manager_v1 *inhibit;
	struct wlr_idle_notifier_v1 *notifier;
	struct wl_listener new_inhibitor;
	struct wl_event_source *timer, *batteryTimer;
	long last;	/* ms of the last activity */
	enum stage stage;
	bool suspended;	/* suspended since the last activity */
	bool dimmed;	/* the backlight lowered, what it was kept (mediakeys.c) */
	PowerSupply *power;
	bool saving;	/* power-saver put on by us */
	WMPowerProfile profileBefore;
	int screenHolds;	/* the screen kept on through D-Bus (screensaver.c) */
	int sleepHolds;	/* only suspending held back through D-Bus */
	bool notifiedInhibited;	/* what ext-idle-notify was last told */
	bool active;
} idle;

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* --- the monitors off and on -------------------------------------------------- */

static void blank(bool off)
{
	struct wm_output *o;

	wl_list_for_each(o, &idle.server->outputs, link) {
		struct wlr_output_state state;

		/* a laptop's panel turned off by its closed lid stays off (output.c) */
		if (off == o->blanked || (off && !o->wlr_output->enabled) || (!off && o->lid_off))
			continue;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, !off);
		if (wlr_output_commit_state(o->wlr_output, &state))
			o->blanked = off;
		wlr_output_state_finish(&state);
		if (!off)
			wlr_output_schedule_frame(o->wlr_output);
	}
}

/* back as it was; after the monitors are on: a panel off may not keep what it is asked */
static void undim(void)
{
	if (idle.dimmed)
		mediakeys_screen_restore();
	idle.dimmed = false;
}

/* --- the countdowns ------------------------------------------------------------ */

static bool on_battery(void)
{
	static bool looked;
	size_t i;

	/* looked for once: /sys on Linux, apm on the BSDs */
	if (idle.power == NULL && !looked)
		idle.power = power_supply_create(POWER_SUPPLY_DIR);
	looked = true;
	if (idle.power == NULL || idle.power->nbatteries == 0)
		return false;
	power_supply_read(idle.power);
	if (power_supply_status(idle.power) == ADAPTER_ONLINE)
		return false;
	for (i = 0; i < idle.power->nbatteries; i++)
		if (idle.power->batteries[i].status == BATTERY_DISCHARGING)
			return true;
	return power_supply_status(idle.power) == ADAPTER_OFFLINE;
}

static int seconds(const char *key, int fallback)
{
	int v = defaults_int(key, fallback);

	return v < 0 ? 0 : v;
}

/* --- the programs that keep the screen on ------------------------------------- */

/* a surface on a monitor: scene sends it to the outputs where some of it is seen */
static bool surface_shown(struct wlr_surface *surface)
{
	return surface && !wl_list_empty(&surface->current_outputs);
}

/* the screen kept on now: a window asking it that shows, or a program through D-Bus */
static bool screen_held(void)
{
	struct wlr_idle_inhibitor_v1 *in;

	if (idle.screenHolds > 0)
		return true;
	if (idle.inhibit)
		wl_list_for_each(in, &idle.inhibit->inhibitors, link)
			if (surface_shown(in->surface))
				return true;
	return false;
}

/* Wayland's asking windows, shown or not: looked at again while there is one */
static bool any_inhibitor(void)
{
	return idle.inhibit && !wl_list_empty(&idle.inhibit->inhibitors);
}

/* what should be now, and when to look again (ms; 0: not before something happens) */
static int check(void *data)
{
	long now = now_ms(), idleMs, next = 0;
	int blankS = seconds("ScreenBlankDelay", 300);
	int suspendS = on_battery() ? seconds("AutoSuspendOnBattery", 900) : seconds("AutoSuspendOnAC", 0);
	long dimAt = blankS > 0 && defaults_bool("IdleDimScreen", true) ? blankS * 800L : 0;
	bool held = screen_held();

	(void)data;
	if (held)
		idle.last = now;	/* a video playing: as if somebody were there */
	if (idle.notifier && held != idle.notifiedInhibited) {
		wlr_idle_notifier_v1_set_inhibited(idle.notifier, held);
		idle.notifiedInhibited = held;
	}
	/* a video started (the next one of a list) while the screen was dimmed: bright again */
	if (held && idle.stage == DIMMED) {
		undim();
		idle.stage = ACTIVE;
	}
	if (idle.sleepHolds > 0)
		suspendS = 0;	/* a program asked that the computer not be suspended */
	idleMs = now - idle.last;
	/* the deadlines passed: in order */
	if (dimAt > 0 && idleMs >= dimAt && idle.stage == ACTIVE) {
		int pct = mediakeys_screen_percent();

		if (pct > 0 && mediakeys_screen_keep()) {
			idle.dimmed = true;
			mediakeys_screen_set_percent(pct * 30 / 100 > 0 ? pct * 30 / 100 : 1);
		}
		idle.stage = DIMMED;
	}
	if (blankS > 0 && idleMs >= blankS * 1000L && idle.stage != BLANKED) {
		blank(true);
		idle.stage = BLANKED;
		wlr_log(WLR_INFO, "idle: the screen off after %d s", blankS);
	}
	if (suspendS > 0 && idleMs >= suspendS * 1000L && !idle.suspended) {
		const char *command = WMPowerActionCommand(WMPowerSuspend);

		idle.suspended = true;
		if (command) {
			wlr_log(WLR_INFO, "idle: suspended after %d s", suspendS);
			spawn(command);
		}
	}
	/* the next deadline still to come */
	if (dimAt > 0 && idle.stage == ACTIVE)
		next = dimAt;
	else if (blankS > 0 && idle.stage != BLANKED)
		next = blankS * 1000L;
	if (suspendS > 0 && !idle.suspended && (next == 0 || suspendS * 1000L < next))
		next = suspendS * 1000L;
	/* on battery the deadline may change (unplugged): a look every minute at least */
	if (idle.power && idle.power->nbatteries > 0 && (next == 0 || next - idleMs > BATTERY_CHECK_MS))
		next = idleMs + BATTERY_CHECK_MS;
	/* a window asking it, shown or hidden since: looked at again */
	if (held || (any_inhibitor() && (next == 0 || next - idleMs > INHIBITOR_CHECK_MS)))
		next = idleMs + (held ? BATTERY_CHECK_MS : INHIBITOR_CHECK_MS);
	wl_event_source_timer_update(idle.timer, next > idleMs ? (int)(next - idleMs) : (next ? 1 : 0));
	return 0;
}

void idle_activity(void)
{
	if (!idle.active)
		return;
	idle.last = now_ms();
	idle.suspended = false;
	if (idle.notifier)
		wlr_idle_notifier_v1_notify_activity(idle.notifier, idle.server->seat);
	if (idle.stage == ACTIVE)
		return;
	if (idle.stage == BLANKED)
		blank(false);
	undim();
	idle.stage = ACTIVE;
	check(NULL);
}

/* --- a low battery ------------------------------------------------------------- */

static int battery_check(void *data)
{
	(void)data;
	if (defaults_bool("PowerSaverOnLowBattery", true)) {
		bool low = false, discharging = on_battery();
		size_t i;

		for (i = 0; idle.power && i < idle.power->nbatteries; i++)
			if (idle.power->batteries[i].capacity <= LOW_BATTERY)
				low = true;
		/* the service asked only when there is something to do */
		if (low && discharging && !idle.saving) {
			if (WMReadPowerProfiles(NULL, &idle.profileBefore) && idle.profileBefore != WMPowerProfileSaver &&
			    WMSetPowerProfile(WMPowerProfileSaver)) {
				idle.saving = true;
				wlr_log(WLR_INFO, "idle: the battery is low, power-saver mode");
			}
		} else if (idle.saving && !discharging) {
			WMSetPowerProfile(idle.profileBefore);
			idle.saving = false;
		}
	}
	wl_event_source_timer_update(idle.batteryTimer, BATTERY_CHECK_MS);
	return 0;
}

/* --- Wayland's idle-inhibit, D-Bus' holds ---------------------------------------- */

struct inhibitor {
	struct wl_listener destroy;
};

static void inhibitor_destroyed(struct wl_listener *listener, void *data)
{
	struct inhibitor *in = wl_container_of(listener, in, destroy);

	(void)data;
	wl_list_remove(&in->destroy.link);
	free(in);
	/* the deadlines from now: it was gone only after this (the list still holds it) */
	idle.last = now_ms();
	if (idle.active)
		wl_event_source_timer_update(idle.timer, 1);
}

static void new_inhibitor(struct wl_listener *listener, void *data)
{
	struct wlr_idle_inhibitor_v1 *wlr = data;
	struct inhibitor *in = calloc(1, sizeof(*in));

	(void)listener;
	if (in == NULL)
		return;
	in->destroy.notify = inhibitor_destroyed;
	wl_signal_add(&wlr->events.destroy, &in->destroy);
	/* looked at once its window has shown on a monitor (the next frame) */
	if (idle.active)
		wl_event_source_timer_update(idle.timer, 1);
}

void idle_hold(bool screen, int delta)
{
	int *n = screen ? &idle.screenHolds : &idle.sleepHolds;

	*n += delta;
	if (*n < 0)
		*n = 0;
	if (screen && delta > 0)
		idle_activity();	/* the screen on again, the countdowns from now */
	else if (delta < 0)
		idle.last = now_ms();	/* the video over: the deadlines from now */
	if (idle.active && idle.timer)
		check(NULL);
}

bool idle_screen_off(void)
{
	return idle.stage == BLANKED;
}

long idle_seconds(void)
{
	return idle.active ? (now_ms() - idle.last) / 1000 : 0;
}

/* --- the start and the end ------------------------------------------------------ */

void idle_init(struct wm_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	idle.server = server;
	idle.notifier = wlr_idle_notifier_v1_create(server->display);
	idle.inhibit = wlr_idle_inhibit_v1_create(server->display);
	if (idle.inhibit) {
		idle.new_inhibitor.notify = new_inhibitor;
		wl_signal_add(&idle.inhibit->events.new_inhibitor, &idle.new_inhibitor);
	}
	/*
	 * Inside another desktop its own blanks and suspends. Without a seat
	 * (headless: the tests) neither: the computer is somebody else's, and
	 * its backlight, its power profile and suspending are the real ones.
	 */
	if (server->nested || server->session == NULL)
		return;
	idle.active = true;
	idle.last = now_ms();
	idle.timer = wl_event_loop_add_timer(loop, check, NULL);
	idle.batteryTimer = wl_event_loop_add_timer(loop, battery_check, NULL);
	check(NULL);
	if (WMHasBattery())
		wl_event_source_timer_update(idle.batteryTimer, 5000);
}

/* the preferences changed: the deadlines from now */
void idle_apply(void)
{
	if (idle.active && idle.timer)
		check(NULL);
}

void idle_finish(void)
{
	if (idle.inhibit)
		wl_list_remove(&idle.new_inhibitor.link);
	if (idle.saving)
		WMSetPowerProfile(idle.profileBefore);
	if (idle.timer)
		wl_event_source_remove(idle.timer);
	if (idle.batteryTimer)
		wl_event_source_remove(idle.batteryTimer);
	idle.timer = idle.batteryTimer = NULL;
	idle.active = false;
	if (idle.power)
		power_supply_destroy(idle.power);
	idle.power = NULL;
}
