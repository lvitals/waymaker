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
