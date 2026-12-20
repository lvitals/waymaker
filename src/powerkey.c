/*
 * powerkey.c -- what the power button does (PowerButtonAction)
 *
 *   System (the system's own: logind's HandlePowerKey, nothing done here),
 *   Interactive (the default: a panel asks Power Off, Reboot or Cancel;
 *   under the login screen the key is the login screen's, which asks in a
 *   panel of its own), Suspend, Hibernate, PowerOff (at once), Nothing.
 *
 * The button is a key of a keyboard (XF86PowerOff). Where logind (systemd
 * or elogind) runs, it acts on it too unless a program of the session holds
 * the "handle-power-key" lock; where it does not (the BSDs: the kernel's
 * ACPI handles a button that is no key), the key is simply ours.
 * The lock is a descriptor logind hands over on the system bus (Inhibit,
 * libwings' own D-Bus): when the compositor ends, or the action goes back
 * to System, it is closed and logind has the button again. Nothing is
 * linked, nothing is run. Only on a seat of our own (not inside another
 * desktop, whose button is its own).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WCmdRun.h>

enum power_action { ACT_SYSTEM, ACT_INTERACTIVE, ACT_SUSPEND, ACT_HIBERNATE, ACT_POWEROFF, ACT_NOTHING };

static struct {
	struct wm_server *server;
	int lock;	/* logind's lock, -1: not held */
	bool asking;	/* the panel of Interactive is open */
	bool held;	/* the button's press taken here: its release too */
} pk = { .lock = -1 };

/* logind there (systemd's or elogind's): it would act on the button (and the lid) too */
bool logind_running(void)
{
	return access("/run/systemd/seats", F_OK) == 0 || access("/run/elogind", F_OK) == 0 ||
	       access("/run/systemd/system", F_OK) == 0;
}

static enum power_action action_now(void)
{
	const char *v = defaults_string("PowerButtonAction", "Interactive");

	if (strcasecmp(v, "System") == 0)
		return ACT_SYSTEM;
	if (strcasecmp(v, "Suspend") == 0)
		return ACT_SUSPEND;
	if (strcasecmp(v, "Hibernate") == 0)
		return ACT_HIBERNATE;
	if (strcasecmp(v, "PowerOff") == 0)
		return ACT_POWEROFF;
	if (strcasecmp(v, "Nothing") == 0)
		return ACT_NOTHING;
	return ACT_INTERACTIVE;
}

/* the lock let go: logind sees its descriptor closed */
static void release_lock(void)
{
	if (pk.lock < 0)
		return;
	close(pk.lock);
	pk.lock = -1;
	wlr_log(WLR_INFO, "power button: back to the system");
}

/*
 * A lock of logind taken (what: "handle-power-key", "handle-lid-switch"):
 * the descriptor to close to let it go, -1 when not taken.
 */
int logind_block(const char *what, const char *why)
{
	int fd;

	if (!logind_running())
		return -1;
	fd = WMInhibitLogind(what, "Waymaker", why, "block");
	if (fd < 0)
		wlr_log(WLR_ERROR, "%s: logind refused the lock, it keeps the button", what);
	else
		wlr_log(WLR_INFO, "%s: handled here", what);
	return fd;
}

static void take_lock(void)
{
	if (pk.lock < 0)
		pk.lock = logind_block("handle-power-key", "The power button does what Waymaker's preferences say");
}

void powerkey_apply(struct wm_server *server)
{
	pk.server = server;
	if (server->session == NULL || server->nested)
		return;
	if (action_now() == ACT_SYSTEM)
		release_lock();
	else
		take_lock();
}

void powerkey_finish(void)
{
	release_lock();
}

static void run_power(WMPowerAction a)
{
	const char *command = WMPowerActionCommand(a);

	if (command)
		spawn(command);
	else
		wlr_log(WLR_INFO, "power button: this system cannot do it");
}

/* the panel answered: Power Off, Reboot (the alternate button when it has one: data), or Cancel */
static void asked(WMAlertPanel *panel, int result, void *data)
{
	bool reboot = data != NULL && result == WAPRAlternate;

	pk.asking = false;
	if (result == WAPRDefault || reboot)
		session_leaving(pk.server, panel);	/* before the system ends the programs */
	if (result == WAPRDefault)
		run_power(WMPowerOff);
	else if (reboot)
		run_power(WMPowerReboot);
}

bool powerkey_press(struct wm_server *server, xkb_keysym_t sym)
{
	enum power_action a;

	if (sym != XKB_KEY_XF86PowerOff || server->nested)
		return false;
	a = action_now();
	/* logind acts on it: here only with its lock; without logind it is ours */
	if (a == ACT_SYSTEM || (logind_running() && pk.lock < 0))
		return false;
	/* under the login screen: the key goes to it, its own question (no windows, no unsaved work) */
	if (a == ACT_INTERACTIVE && server->greeter)
		return false;
	pk.held = true;
	switch (a) {
	case ACT_INTERACTIVE: {
		WMAlertPanel *panel;
		bool reboot;

		if (pk.asking)
			break;
		pk.asking = true;
		pk.server = server;
		/* Cancel where Escape is: the other button, Reboot the alternate (without Reboot, Cancel
		 * the alternate) */
		reboot = WMPowerActionAvailable(WMPowerReboot);
		panel = WMShowAlertPanel(frame_screen(), NULL, _("Power Off"),
					 _("Power off the computer?\nUnsaved work in open windows is lost."), _("Power Off"),
					 reboot ? _("Reboot") : _("Cancel"), reboot ? _("Cancel") : NULL, asked,
					 reboot ? &pk : NULL);
		WMSetAlertPanelIconName(panel, "system-shutdown");
		session_leave_switch(panel);
		embed_run();
		break;
	}
	case ACT_SUSPEND:
		run_power(WMPowerSuspend);
		break;
	case ACT_HIBERNATE:
		run_power(WMPowerHibernate);
		break;
	case ACT_POWEROFF:
		run_power(WMPowerOff);
		break;
	default:
		break;
	}
	return true;
}

bool powerkey_release(xkb_keysym_t sym)
{
	if (sym != XKB_KEY_XF86PowerOff || !pk.held)
		return false;
	pk.held = false;
	return true;
}
