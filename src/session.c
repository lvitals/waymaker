/*
 * session.c -- Window Maker's saved session, for Wayland
 *
 * Window Maker kept the running clients in WMState and started them
 * again. On Wayland the compositor cannot ask a program for its state, so
 * the session is the applications that run: their desktop file IDs (or
 * app_ids) in $XDG_CONFIG_HOME/waymaker/session, a property list array,
 * each started again once Waymaker is up (the windows' places are the
 * programs' own).
 *
 *   SaveSessionOnExit (NO): saved when Waymaker quits.
 *   The root menu's SAVE_SESSION saves it now, CLEAR_SESSION forgets it.
 *   The panels that ask before leaving (Exit, Power Off, Reboot, from the
 *   root menu or the power button) have a "Save the session" switch, as
 *   SaveSessionOnExit is: confirmed, the session is saved then, before any
 *   program is closed (a computer powering off ends them as Waymaker
 *   quits), and the choice is kept in SaveSessionOnExit. Unchecked where
 *   it was on, the session saved on leaving before is forgotten: nothing
 *   opens again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <unistd.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

static char *session_path(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");

	return xdg && *xdg ? wstrprintf("%s/waymaker/session", xdg) :
		wstrprintf("%s/.config/waymaker/session", home ? home : ".");
}

/* the applications of the open windows, each once, in the order they were opened */
void session_save(struct wm_server *server)
{
	WMPropList *list = WMCreatePLArray(NULL);
	struct wm_view *v;
	char *path = session_path();
	unsigned last = 0;
	int n;

	/* by order of mapping: the list is front to back, so the earliest first by a few passes */
	for (n = 0; n < 512; n++) {
		struct wm_view *next = NULL;

		wl_list_for_each(v, &server->views, link)
			if (v->mapped && v->order > last && (next == NULL || v->order < next->order))
				next = v;
		if (next == NULL)
			break;
		last = next->order;
		if (view_app_id(next) && *view_app_id(next)) {
			WMDesktopEntry *e = WMFindApplication(view_app_id(next));
			const char *id = e ? WMDesktopEntryID(e) : view_app_id(next);
			WMPropList *s = WMCreatePLString(id);
			int i, have = 0;

			for (i = 0; i < WMGetPropListItemCount(list); i++)
				if (WMIsPropListEqualTo(WMGetFromPLArray(list, i), s))
					have = 1;
			if (!have)
				WMAddToPLArray(list, s);
			WMReleasePropList(s);
		}
	}
	if (!WMWritePropListToFile(list, path))
		wlr_log(WLR_ERROR, "session: %s not written", path);
	WMReleasePropList(list);
	wfree(path);
}

static bool decided;	/* leaving asked in a panel: the session saved (or not) there */

/* the switch of a panel that asks before leaving, as SaveSessionOnExit is */
void session_leave_switch(WMAlertPanel *panel)
{
	WMAddAlertPanelSwitch(panel, _("Save the session"), defaults_bool("SaveSessionOnExit", false));
}

/* that panel confirmed: the session saved now, or not, as its switch says; the choice kept */
void session_leaving(struct wm_server *server, WMAlertPanel *panel)
{
	bool was = defaults_bool("SaveSessionOnExit", false);
	bool save = panel && panel->swBtn ? WMGetButtonSelected(panel->swBtn) == 1 : was;

	decided = true;
	if (save)
		session_save(server);
	else if (was)
		session_clear();	/* the one saved on leaving before: not opened again */
	if (save != was)
		defaults_set("SaveSessionOnExit", save ? "YES" : "NO");
}

/* Waymaker quits: SaveSessionOnExit, unless a panel decided it already (the programs going by now) */
void session_save_on_exit(struct wm_server *server)
{
	if (!decided && defaults_bool("SaveSessionOnExit", false))
		session_save(server);
}

void session_clear(void)
{
	char *path = session_path();

	unlink(path);
	wfree(path);
}

/* the applications of the saved session started again (Waymaker is up) */
void session_restore(void)
{
	char *path = session_path();
	WMPropList *list = access(path, R_OK) == 0 ? WMReadPropListFromFile(path) : NULL;
	int i;

	wfree(path);
	if (list == NULL || !WMIsPLArray(list)) {
		if (list)
			WMReleasePropList(list);
		return;
	}
	for (i = 0; i < WMGetPropListItemCount(list); i++) {
		WMPropList *s = WMGetFromPLArray(list, i);
		WMDesktopEntry *e = WMIsPLString(s) ? WMFindApplication(WMGetFromPLString(s)) : NULL;

		if (e)
			WMLaunchDesktopEntry(e, NULL, 0);	/* one without a desktop file is not guessed at */
	}
	WMReleasePropList(list);
}
