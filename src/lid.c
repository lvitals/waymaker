/*
 * lid.c -- what closing a laptop's lid does (LidCloseAction)
 *
 * The lid is a switch of libinput. Closed, its panel turns off whatever
 * the action (output.c): with another monitor on, the windows go there as
 * when a monitor is unplugged; opened, the panel comes back and the
 * screens wake as at a key. Then:
 *
 *   System (the default): the system's own, logind's HandleLidSwitch
 *     (suspending, as it comes; nothing with another monitor on,
 *     HandleLidSwitchDocked);
 *   Suspend: the computer suspended, unless another monitor is on;
 *   ScreenOff: only the panel off, never suspended.
 *
 * For Suspend and ScreenOff logind is kept from acting on the lid as well:
 * Waymaker holds its "handle-lid-switch" lock as it holds the power
 * button's (powerkey.c). Where logind does not run (the BSDs: the
 * kernel's ACPI), the lid is simply ours. Only on a seat of our own.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/types/wlr_switch.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>

#define MAX_SWITCHES 4

enum lid_action { LID_SYSTEM, LID_SUSPEND, LID_SCREEN_OFF };

struct lid_switch {
	struct wlr_switch *sw;
	struct wl_listener toggle, destroy;
};

static struct {
	struct wm_server *server;
	struct lid_switch *switches[MAX_SWITCHES];
	int lock;	/* logind's lock, -1: not held */
} lid = { .lock = -1 };

static enum lid_action action_now(void)
{
	const char *v = defaults_string("LidCloseAction", "System");

	if (strcasecmp(v, "Suspend") == 0)
		return LID_SUSPEND;
	if (strcasecmp(v, "ScreenOff") == 0)
		return LID_SCREEN_OFF;
	return LID_SYSTEM;
}

/* a monitor other than the laptop's own, on */
static bool other_monitor_on(struct wm_server *server)
{
	struct wm_output *o;

	wl_list_for_each(o, &server->outputs, link)
		if (!output_is_panel(o->wlr_output) && o->wlr_output->enabled)
			return true;
	return false;
}

static void closed(struct wm_server *server)
{
	const char *command;

	output_lid(server, true);
	if (action_now() != LID_SUSPEND || other_monitor_on(server))
		return;
	/* logind acting on it (its lock not ours): it suspends itself */
	if (logind_running() && lid.lock < 0)
		return;
	command = WMPowerActionCommand(WMPowerSuspend);
	if (command) {
		wlr_log(WLR_INFO, "lid closed: suspending");
		spawn(command);
	} else {
		wlr_log(WLR_INFO, "lid closed: this system cannot suspend");
	}
}

static void toggled(struct wl_listener *listener, void *data)
{
	const struct wlr_switch_toggle_event *event = data;

	(void)listener;
	if (event->switch_type != WLR_SWITCH_TYPE_LID || lid.server == NULL || lid.server->nested)
		return;
	if (event->switch_state == WLR_SWITCH_STATE_ON) {
		closed(lid.server);
	} else {
		output_lid(lid.server, false);
		idle_activity();	/* the screens on again, as at a key */
	}
}

static void switch_gone(struct wl_listener *listener, void *data)
{
	struct lid_switch *s = wl_container_of(listener, s, destroy);
	int i;

	(void)data;
	wl_list_remove(&s->toggle.link);
	wl_list_remove(&s->destroy.link);
	for (i = 0; i < MAX_SWITCHES; i++)
		if (lid.switches[i] == s)
			lid.switches[i] = NULL;
	free(s);
}

void lid_add_switch(struct wm_server *server, struct wlr_input_device *device)
{
	struct lid_switch *s;
	int i;

	lid.server = server;
	for (i = 0; i < MAX_SWITCHES && lid.switches[i]; i++)
		;
	if (i == MAX_SWITCHES || (s = calloc(1, sizeof(*s))) == NULL)
		return;
	s->sw = wlr_switch_from_input_device(device);
	s->toggle.notify = toggled;
	wl_signal_add(&s->sw->events.toggle, &s->toggle);
	s->destroy.notify = switch_gone;
	wl_signal_add(&device->events.destroy, &s->destroy);
	lid.switches[i] = s;
}

/* the preferences: logind's lock held unless the action is the system's */
void lid_apply(struct wm_server *server)
{
	lid.server = server;
	if (server->session == NULL || server->nested)
		return;
	if (action_now() == LID_SYSTEM) {
		if (lid.lock >= 0) {
			close(lid.lock);
			lid.lock = -1;
			wlr_log(WLR_INFO, "lid: back to the system");
		}
	} else if (lid.lock < 0) {
		lid.lock = logind_block("handle-lid-switch", "Closing the lid does what Waymaker's preferences say");
	}
}

void lid_finish(void)
{
	int i;

	for (i = 0; i < MAX_SWITCHES; i++)
		if (lid.switches[i])
			switch_gone(&lid.switches[i]->destroy, NULL);
	if (lid.lock >= 0)
		close(lid.lock);
	lid.lock = -1;
}
