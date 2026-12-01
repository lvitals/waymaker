/*
 * constraint.c -- the pointer held by a client: pointer-constraints and
 * relative-pointer (games, Blender, remote desktops, virtual machines)
 *
 * A client may ask that the pointer stay locked where it is, or confined
 * to a region of its surface, while its surface has the pointer; it is
 * activated when the pointer enters that surface (or when it asks, the
 * pointer already there) and deactivated when the pointer leaves (a grab,
 * a menu, Alt+Tab take it away). Locked, the cursor does not move; at the
 * end it goes where the client said it shows (its cursor hint). Confined,
 * it stops at the edges of the region.
 *
 * Every motion is also sent as it came from the device, accelerated and
 * not (relative-pointer), to the client that has the pointer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/util/region.h>

static struct {
	struct wm_server *server;
	struct wlr_pointer_constraints_v1 *constraints;
	struct wlr_relative_pointer_manager_v1 *relative;
	struct wlr_pointer_constraint_v1 *active;
	struct wl_listener new_constraint, focus_change, active_destroy;
} cs;

/* the cursor where the client draws it at the end of a lock (its hint), if it gave one */
static void warp_to_hint(struct wlr_pointer_constraint_v1 *c)
{
	struct wlr_seat *seat = cs.server->seat;

	if (c->type != WLR_POINTER_CONSTRAINT_V1_LOCKED || !c->current.cursor_hint.enabled ||
	    seat->pointer_state.focused_surface != c->surface)
		return;
	/* the surface's origin in the layout: the cursor less where it is in the surface */
	wlr_cursor_warp(cs.server->cursor, NULL,
			cs.server->cursor->x - seat->pointer_state.sx + c->current.cursor_hint.x,
			cs.server->cursor->y - seat->pointer_state.sy + c->current.cursor_hint.y);
	wlr_seat_pointer_warp(seat, c->current.cursor_hint.x, c->current.cursor_hint.y);
}

static void deactivate(void)
{
	if (cs.active == NULL)
		return;
	wl_list_remove(&cs.active_destroy.link);
	wlr_pointer_constraint_v1_send_deactivated(cs.active);
	cs.active = NULL;
}

static void active_destroyed(struct wl_listener *listener, void *data)
{
	(void)listener;
	warp_to_hint(data);
	wl_list_remove(&cs.active_destroy.link);
	cs.active = NULL;
}

static void activate(struct wlr_pointer_constraint_v1 *c)
{
	if (c == cs.active)
		return;
	deactivate();
	if (c == NULL)
		return;
	cs.active = c;
	cs.active_destroy.notify = active_destroyed;
	wl_signal_add(&c->events.destroy, &cs.active_destroy);
	wlr_pointer_constraint_v1_send_activated(c);
}

/* the constraint of the surface that has the pointer, if it asked for one */
static void check(struct wlr_surface *surface)
{
	activate(surface ? wlr_pointer_constraints_v1_constraint_for_surface(cs.constraints, surface,
									     cs.server->seat) :
			   NULL);
}

static void focus_changed(struct wl_listener *listener, void *data)
{
	struct wlr_seat_pointer_focus_change_event *event = data;

	(void)listener;
	check(event->new_surface);
}

static void new_constraint(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_constraint_v1 *c = data;

	(void)listener;
	if (cs.server->seat->pointer_state.focused_surface == c->surface)
		activate(c);
}

void constraint_init(struct wm_server *server)
{
	cs.server = server;
	cs.relative = wlr_relative_pointer_manager_v1_create(server->display);
	cs.constraints = wlr_pointer_constraints_v1_create(server->display);
	cs.new_constraint.notify = new_constraint;
	wl_signal_add(&cs.constraints->events.new_constraint, &cs.new_constraint);
	cs.focus_change.notify = focus_changed;
	wl_signal_add(&server->seat->pointer_state.events.focus_change, &cs.focus_change);
}

void constraint_finish(void)
{
	deactivate();
	wl_list_remove(&cs.new_constraint.link);
	wl_list_remove(&cs.focus_change.link);
}

/*
 * A motion from a device: sent as it is to the client (relative-pointer),
 * then made what the constraint lets the cursor do (dx, dy changed).
 */
void constraint_motion(uint32_t time_msec, double *dx, double *dy, double dx_unaccel, double dy_unaccel)
{
	struct wlr_seat *seat = cs.server->seat;
	double sx, sy, nx, ny;

	wlr_relative_pointer_manager_v1_send_relative_motion(cs.relative, seat, (uint64_t)time_msec * 1000, *dx, *dy,
							     dx_unaccel, dy_unaccel);
	/* only while the client has the pointer: no grab, no menu over it */
	if (cs.active == NULL || cs.server->grab_mode != CURSOR_PASSTHROUGH ||
	    seat->pointer_state.focused_surface != cs.active->surface)
		return;
	if (cs.active->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
		*dx = *dy = 0;
		return;
	}
	sx = seat->pointer_state.sx;
	sy = seat->pointer_state.sy;
	if (wlr_region_confine(&cs.active->region, sx, sy, sx + *dx, sy + *dy, &nx, &ny)) {
		*dx = nx - sx;
		*dy = ny - sy;
	}
}
