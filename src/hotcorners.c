/*
 * hotcorners.c -- Window Maker's hot corners (event.c, get_corner)
 *
 *   HotCorners (YES), HotCornerDelay (100 ms: well before a hidden dock comes, DockRevealDelay), HotCornerEdge (2 pixels),
 *   HotCornerMonitors (Every; Primary, Desktop): whose corners are hot,
 *   HotCornerActions (WORKSPACE_MAP, None, ROOT_MENU, None): top left,
 *   top right, bottom left, bottom right of each monitor; not set, the
 *   workspace map at the top left and the applications menu at the
 *   bottom left.
 *
 * The pointer resting HotCornerDelay in the HotCornerEdge pixels of a
 * corner runs its action: a shell command, as Window Maker, or one of
 * Waymaker's: WORKSPACE_MAP, WORKSPACE_MENU, ROOT_MENU, WINDOWS_MENU,
 * NEXT_WORKSPACE, PREV_WORKSPACE, SHOW_ALL, HIDE_OTHERS, MINIATURIZE_ALL.
 * It runs again only after the pointer left the corner. While a window is
 * dragged the corners are where it snaps (snap.c): none is hot, and one
 * the window was let go in is hot again only once the pointer left it.
 * Without WindowSnapping, only the workspace map opens, to take the
 * window to another workspace (workspace.c); resizing, none.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#include <WINGs/WINGs.h>

enum { CORNER_NONE, CORNER_TOPLEFT, CORNER_TOPRIGHT, CORNER_BOTTOMLEFT, CORNER_BOTTOMRIGHT };

static struct {
	int corner;	/* the one the pointer is in, CORNER_NONE */
	struct wlr_box box;	/* whose corner it is: another monitor's same corner is another one */
	bool waiting;	/* the timer runs: its action is still to come */
	bool ran;	/* its action ran: not again until the pointer leaves */
	struct wl_event_source *timer;
	/* the ripple shown in a corner with an action (GNOME's feedback) */
	struct wlr_scene_buffer *ripple;
	struct wl_event_source *rippleTimer;
	int rippleStep, rippleCorner;
	struct wlr_box rippleOut;
	struct wm_server *server;
} hc;

#define RIPPLE_SIZE 80
#define RIPPLE_STEPS 36	/* frames of 16 ms: a little over half a second */

static void ripple_hide(void)
{
	if (hc.ripple) {
		wlr_scene_node_destroy(&hc.ripple->node);
		hc.ripple = NULL;
	}
}

/* the next frame of the ripple, against its corner */
static int ripple_step(void *data)
{
	struct wm_server *server = data;
	struct wlr_buffer *buffer;
	struct wlr_box o = hc.rippleOut;
	int c = hc.rippleCorner, x, y;

	if (++hc.rippleStep > RIPPLE_STEPS) {
		ripple_hide();
		return 0;
	}
	buffer = frame_ripple_buffer(c - 1, (double)hc.rippleStep / RIPPLE_STEPS, RIPPLE_SIZE);
	if (buffer == NULL)
		return 0;
	if (hc.ripple == NULL)
		hc.ripple = wlr_scene_buffer_create(server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(hc.ripple, buffer);
	wlr_buffer_drop(buffer);
	x = c == CORNER_TOPRIGHT || c == CORNER_BOTTOMRIGHT ? o.x + o.width - RIPPLE_SIZE : o.x;
	y = c == CORNER_BOTTOMLEFT || c == CORNER_BOTTOMRIGHT ? o.y + o.height - RIPPLE_SIZE : o.y;
	if (hc.ripple)
		wlr_scene_node_set_position(&hc.ripple->node, x, y);
	wl_event_source_timer_update(hc.rippleTimer, 16);
	return 0;
}

/*
 * The box whose corners are hot at a point (HotCornerMonitors): Every (each
 * monitor's own four, the default), Primary (the primary monitor's only),
 * Desktop (the four outer corners of all the monitors together, as Window
 * Maker's whole screen). False when that point has none.
 */
static bool corner_box(struct wm_server *server, double x, double y, struct wlr_box *b)
{
	struct wlr_output *o = wlr_output_layout_output_at(server->output_layout, x, y);
	const char *which = defaults_string("HotCornerMonitors", "Every");

	if (o == NULL)
		return false;
	if (strcasecmp(which, "Desktop") == 0) {
		wlr_output_layout_get_box(server->output_layout, NULL, b);
		return true;
	}
	if (strcasecmp(which, "Primary") == 0) {
		struct wm_output *p = output_primary(server);

		if (p && p->wlr_output != o)
			return false;
	}
	wlr_output_layout_get_box(server->output_layout, o, b);
	return true;
}

/* the pointer came to a corner that does something: rings grow from it (DisableAnimations: none) */
static void ripple_start(struct wm_server *server, int corner)
{
	if (defaults_bool("DisableAnimations", false) ||
	    !corner_box(server, server->cursor->x, server->cursor->y, &hc.rippleOut))
		return;
	hc.rippleCorner = corner;
	hc.rippleStep = 0;
	if (hc.rippleTimer == NULL)
		hc.rippleTimer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), ripple_step, server);
	ripple_step(server);
}

static int corner_at(struct wm_server *server, double x, double y)
{
	int edge = defaults_int("HotCornerEdge", 2);
	struct wlr_box b;
	bool left, right, top, bottom;

	if (!corner_box(server, x, y, &b))
		return CORNER_NONE;
	if (edge < 1)
		edge = 1;
	left = x <= b.x + edge;
	right = x >= b.x + b.width - 1 - edge;
	top = y <= b.y + edge;
	bottom = y >= b.y + b.height - 1 - edge;
	if (top)
		return left ? CORNER_TOPLEFT : right ? CORNER_TOPRIGHT : CORNER_NONE;
	if (bottom)
		return left ? CORNER_BOTTOMLEFT : right ? CORNER_BOTTOMRIGHT : CORNER_NONE;
	return CORNER_NONE;
}

/* the action of a corner, NULL for none; HotCornerActions not set: the map and the applications menu on the left */
static const char *action_of(int corner)
{
	static const char *const fallback[] = { "WORKSPACE_MAP", NULL, "ROOT_MENU", NULL };
	WMPropList *list = defaults_get("HotCornerActions"), *v;
	const char *s;

	if (list == NULL && corner >= 1 && corner <= 4)
		return fallback[corner - 1];
	if (list == NULL || !WMIsPLArray(list) || corner < 1 || corner > WMGetPropListItemCount(list))
		return NULL;
	v = WMGetFromPLArray(list, corner - 1);
	s = v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
	return s && *s && strcasecmp(s, "None") != 0 ? s : NULL;
}

static void run_action(struct wm_server *server, const char *a)
{
	int x = (int)server->cursor->x, y = (int)server->cursor->y;

	if (strcmp(a, "WORKSPACE_MAP") == 0) {
		workspace_map_open(server);
	} else if (strcmp(a, "WORKSPACE_MENU") == 0) {
		WMMenu *m = workspace_menu();

		if (m) {
			WMPopUpMenuFromView(m, NULL, x, y);
			embed_run();
		}
	} else if (strcmp(a, "NEXT_WORKSPACE") == 0 || strcmp(a, "PREV_WORKSPACE") == 0) {
		workspace_step(server, a[0] == 'N' ? 1 : -1);
	} else if (strcmp(a, "MINIATURIZE_ALL") == 0) {
		struct wm_view *v, *tmp;

		wl_list_for_each_safe(v, tmp, &server->views, link)
			if (v->mapped && !v->minimized && view_on_screen(v))
				view_minimize(v);
	} else if (strcmp(a, "ROOT_MENU") == 0) {
		rootmenu_open(server, x, y, false);
	} else if (strcmp(a, "WINDOWS_MENU") == 0) {
		winlist_open(server, x, y, false);
	} else if (strcmp(a, "SHOW_ALL") == 0 || strcmp(a, "HIDE_OTHERS") == 0) {
		rootmenu_run(a, NULL);
	} else {
		rootmenu_run("SHEXEC", a);
	}
}

static int rested(void *data)
{
	struct wm_server *server = data;
	const char *a;

	hc.waiting = false;
	if (hc.corner == CORNER_NONE || hc.ran)
		return 0;
	/* still there? */
	if (corner_at(server, server->cursor->x, server->cursor->y) != hc.corner)
		return 0;
	hc.ran = true;
	a = action_of(hc.corner);
	if (a && server->grab_mode != CURSOR_PASSTHROUGH) {
		/* a window being dragged: only the workspace map opens, to take it to another workspace */
		if (server->grab_mode == CURSOR_MOVE && strcmp(a, "WORKSPACE_MAP") == 0 && !workspace_map_active())
			workspace_map_open(server);
		return 0;
	}
	if (a)
		run_action(server, a);
	return 0;
}

/* every motion of the pointer */
void hotcorners_motion(struct wm_server *server)
{
	struct wlr_box b = { 0 };
	int c;

	if (!defaults_bool("HotCorners", true)) {
		hc.corner = CORNER_NONE;
		hc.waiting = false;
		return;
	}
	c = corner_at(server, server->cursor->x, server->cursor->y);
	corner_box(server, server->cursor->x, server->cursor->y, &b);
	if (server->grab_mode == CURSOR_RESIZE || (server->grab_mode == CURSOR_MOVE && snap_enabled())) {
		/* a window being snapped or resized: the corner taken as already run */
		hc.corner = c;
		hc.box = b;
		hc.ran = true;
		hc.waiting = false;
		if (hc.rippleTimer)
			wl_event_source_timer_update(hc.rippleTimer, 0);
		ripple_hide();
		return;
	}
	if (c == hc.corner && (c == CORNER_NONE || wlr_box_equal(&b, &hc.box)))
		return;
	hc.corner = c;
	hc.box = b;
	hc.ran = false;
	hc.waiting = false;
	if (c == CORNER_NONE || action_of(c) == NULL)
		return;
	ripple_start(server, c);
	if (hc.timer == NULL)
		hc.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), rested, server);
	hc.waiting = true;
	wl_event_source_timer_update(hc.timer, defaults_int("HotCornerDelay", 100) > 0 ?
				     defaults_int("HotCornerDelay", 100) : 1);
}

/*
 * A corner on the edge between two monitors (the primary one's, beside
 * another): the pointer would go over to the next monitor and never rest
 * there. Pushed against that edge in the corner it stops in it, as against
 * an outer edge, until its action ran, however hard it is pushed; then
 * RESIST pixels more take it over (what is left of the same push does not
 * leave what just opened). Corners without an action let it go by, and so
 * does any while a button is held.
 */
#define RESIST 80

void hotcorners_resist(struct wm_server *server, double *dx, double *dy)
{
	static double pushed;
	struct wlr_output_layout *layout = server->output_layout;
	double cx = server->cursor->x, cy = server->cursor->y, nx = cx + *dx, ny = cy + *dy, px, py, tx, ty;
	struct wlr_output *output;
	struct wlr_box out, b;
	int c;

	if (!defaults_bool("HotCorners", true) || server->grab_mode != CURSOR_PASSTHROUGH ||
	    server->seat->pointer_state.button_count > 0 ||
	    strcasecmp(defaults_string("HotCornerMonitors", "Every"), "Desktop") == 0 ||
	    (output = wlr_output_layout_output_at(layout, cx, cy)) == NULL) {
		pushed = 0;
		return;
	}
	/* where the cursor would go: pushed aslant out of every monitor, it can be another one too */
	wlr_output_layout_closest_point(layout, NULL, nx, ny, &tx, &ty);
	if (wlr_output_layout_contains_point(layout, output, (int)tx, (int)ty)) {
		pushed = 0;	/* it stays on this one */
		return;
	}
	/* over an edge shared with another monitor: where it would stop on this one */
	wlr_output_layout_get_box(layout, output, &out);
	px = nx < out.x ? out.x : nx > out.x + out.width - 1 ? out.x + out.width - 1 : nx;
	py = ny < out.y ? out.y : ny > out.y + out.height - 1 ? out.y + out.height - 1 : ny;
	c = corner_at(server, px, py);
	if (c == CORNER_NONE || action_of(c) == NULL || !corner_box(server, px, py, &b)) {
		pushed = 0;	/* no corner there: it goes over */
		return;
	}
	if (hc.corner == c && wlr_box_equal(&b, &hc.box) && !hc.waiting) {
		pushed += (nx > px ? nx - px : px - nx) + (ny > py ? ny - py : py - ny);
		if (pushed >= RESIST) {
			pushed = 0;	/* its action ran, pushed through: it goes on */
			return;
		}
	} else {
		pushed = 0;	/* until its action ran */
	}
	*dx = px - cx;
	*dy = py - cy;
}
