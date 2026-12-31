/*
 * hider.c -- how a dock shows: the Dock and the Workspaces Dock (the Clip)
 *
 * Window Maker's docks were kept on top or raised and lowered under the
 * pointer (AutoRaiseLower); Waymaker adds two more, as GNOME's and KDE's
 * docks do:
 *
 *   OnTop           over the windows, always shown
 *   AutoRaiseLower  under the windows, raised while the pointer is over it, or
 *                   while a fullscreen window left for another is behind them
 *   AutoHide        out of the screen, in when the pointer rests at the edge
 *   DodgeWindows    shown unless a window covers its place (a maximized or
 *                   full screen one, or any that goes over it); then out of
 *                   the screen as AutoHide
 *   FloatOnTop      over the windows, always shown, as OnTop, but its place
 *                   is not kept free: maximized windows go under it
 *
 * A hidden dock comes in when the pointer stays at the edge of its place for
 * DockRevealDelay milliseconds (400) without a button held: the pointer
 * passing by, on its way to a window's buttons in that corner, does not
 * bring it. Between two monitors the side of a hidden dock holds the pointer
 * pushed against it, as an outer side does (docks_resist). It goes back DockHideDelay (600) after the pointer left it.
 * The dock tells where it is (its rectangle shown), on which side it hides
 * and how far; the hider says how far out it is now.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_seat.h>

#include <WINGs/WEffects.h>

#define SLIDE_MS 16
#define COVER_MS 250	/* dodging: a change on the screen looked at so soon after (once for many) */
#define MAX_HIDERS 4

static struct hider *hiders[MAX_HIDERS];	/* every dock's, for hiders_scene_changed */
static int nhiders;

/* a behavior by its name (OnTop, AutoRaiseLower...); fallback for none or one unknown */
int dock_behavior_named(const char *s, int fallback)
{
	if (s == NULL)
		return fallback;
	if (strcasecmp(s, "OnTop") == 0)
		return DOCK_ON_TOP;
	if (strcasecmp(s, "AutoRaiseLower") == 0)
		return DOCK_AUTO_RAISE;
	if (strcasecmp(s, "AutoHide") == 0)
		return DOCK_AUTO_HIDE;
	if (strcasecmp(s, "DodgeWindows") == 0)
		return DOCK_DODGE;
	if (strcasecmp(s, "FloatOnTop") == 0)
		return DOCK_FLOAT;
	return fallback;
}

int dock_behavior(const char *key)
{
	return dock_behavior_named(defaults_string(key, NULL), DOCK_ON_TOP);
}

static const char *const behaviorNames[] = { "OnTop", "AutoRaiseLower", "AutoHide", "DodgeWindows", "FloatOnTop" };

const char *dock_behavior_name(int behavior)
{
	return behavior >= DOCK_ON_TOP && behavior <= DOCK_FLOAT ? behaviorNames[behavior] : "OnTop";
}

/* a window of the current workspace over the box (a full screen one in use over everything) */
bool hider_window_over(struct wm_server *server, const struct wlr_box *box)
{
	struct wm_view *v;

	wl_list_for_each(v, &server->views, link) {
		struct wlr_box *geo, frame, out;

		if (!v->mapped || v->minimized || !v->scene_tree->node.enabled)
			continue;
		geo = view_geometry(v);
		if (v->fullscreen && v->scene_tree->node.parent == server->fullscreen) {
			/* over all of its monitor, and nothing of the others */
			struct wlr_output *o = wlr_output_layout_output_at(server->output_layout,
				v->scene_tree->node.x + geo->width / 2.0, v->scene_tree->node.y + geo->height / 2.0);

			if (o == NULL)
				return true;
			wlr_output_layout_get_box(server->output_layout, o, &frame);
			if (wlr_box_intersection(&out, &frame, box))
				return true;
			continue;
		}
		frame.x = v->scene_tree->node.x;
		frame.y = v->scene_tree->node.y;
		frame.width = v->ssd ? v->frame_width : geo->width;
		frame.height = frame_title_height(v) + (v->shaded ? 0 : geo->height) + frame_resize_height(v);
		if (wlr_box_intersection(&out, &frame, box))
			return true;
	}
	return false;
}

static void update(struct hider *h);

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/*
 * A frame of the slide: where it is by the time gone (IconSlideSpeed is a
 * duration, however far it goes), quick first, slow at the end. Meanwhile
 * the dock is only moved; at the end, placed again whole.
 */
static int slide(void *data)
{
	struct hider *h = data;
	long t = now_ms() - h->start;
	int ms = WMIconSlideDuration(defaults_string("IconSlideSpeed", "fast"));

	if (t >= ms || h->offset == h->target) {
		h->offset = h->target;
		h->changed();
		return 0;
	}
	h->offset = WMIconSlideAt(h->from, h->target, (int)t, ms);
	if (h->offset > h->distance)
		h->offset = h->distance;	/* it got shorter meanwhile */
	if (h->moved)
		h->moved();
	else
		h->changed();
	wl_event_source_timer_update(h->slideTimer, SLIDE_MS);
	return 0;
}

static void slide_to(struct hider *h, int target)
{
	if (h->target == target)
		return;	/* there, or on its way: the slide goes on from where it is */
	h->target = target;
	if (defaults_bool("DisableAnimations", false)) {
		h->offset = target;
		h->changed();
	} else {
		h->from = h->offset;
		h->start = now_ms();
		wl_event_source_timer_update(h->slideTimer, 1);
	}
}

/*
 * Where it should be now. Held (being moved, its menu open, a tile dragged)
 * while shown, it stays: a dock carried over a window does not dodge it.
 * It counts as revealed then, so it goes once the pointer leaves it.
 */
static bool wants_hidden(struct hider *h)
{
	bool hidden = false;

	if (h->behavior == DOCK_AUTO_HIDE)
		hidden = !h->revealed;
	else if (h->behavior == DOCK_DODGE)
		hidden = !h->revealed && h->covered && h->covered();
	if (hidden && h->target == 0 && h->busy && h->busy()) {
		h->revealed = true;
		hidden = false;
	}
	return hidden;
}

static void update(struct hider *h)
{
	slide_to(h, wants_hidden(h) ? h->distance : 0);
}

/*
 * Another workspace shown: the dock is at once as that workspace has it
 * (hidden under its maximized window, shown where nothing covers it), with
 * no slide; it does not come in and go out again on the way.
 */
void hider_workspace_shown(struct hider *h)
{
	int target;

	if (h->behavior != DOCK_AUTO_HIDE && h->behavior != DOCK_DODGE)
		return;
	target = wants_hidden(h) ? h->distance : 0;
	if (h->offset == target && h->target == target)
		return;
	wl_event_source_timer_update(h->slideTimer, 0);
	h->offset = h->target = h->from = target;
	h->changed();
}

/* the pointer rested at the edge: in */
static int reveal(void *data)
{
	struct hider *h = data;

	h->waiting = false;
	h->revealed = true;
	update(h);
	return 0;
}

/* the pointer is at the edge no longer, or the dock is in: no reveal pending */
static void stop_waiting(struct hider *h)
{
	h->waiting = false;
	wl_event_source_timer_update(h->revealTimer, 0);
}

/* the pointer away for a while: out again (or lowered) */
static int leave(void *data)
{
	struct hider *h = data;

	if (h->busy && h->busy()) {
		wl_event_source_timer_update(h->hideTimer, 300);	/* its menu is open: later */
		return 0;
	}
	if (h->behavior == DOCK_AUTO_RAISE) {
		if (h->raised) {
			h->raised = false;
			h->changed();
		}
		return 0;
	}
	h->revealed = false;
	update(h);
	return 0;
}

/* the pointer rested over a tile the raise delay: over the windows */
static int raise_now(void *data)
{
	struct hider *h = data;

	h->raising = false;
	if (h->behavior == DOCK_AUTO_RAISE && !h->raised) {
		h->raised = true;
		h->changed();
	}
	return 0;
}

/* dodging: something changed on the screen a moment ago, a window over its place or not */
static int watch(void *data)
{
	struct hider *h = data;

	h->coverPending = false;
	if (h->behavior == DOCK_DODGE)
		update(h);
	return 0;
}

/*
 * A fullscreen window no longer in use (another one on its monitor has the
 * focus: view.c, give_focus) is back among the windows, still as large as
 * the monitor: it would cover a dock under them whole, for as long as it
 * stays there. The windows in use leave a dock its place; this one cannot.
 */
static bool fullscreen_left_on(struct wm_server *server, const char *monitor)
{
	struct wm_view *v;

	wl_list_for_each(v, &server->views, link) {
		struct wlr_scene_node *node = &v->scene_tree->node;
		struct wlr_box *geo;
		struct wlr_output *o;

		if (!v->fullscreen || !v->mapped || v->minimized || !node->enabled ||
		    node->parent == server->fullscreen || node->parent == server->windows_bottom)
			continue;
		geo = view_geometry(v);
		o = wlr_output_layout_output_at(server->output_layout, node->x + geo->width / 2.0,
						node->y + geo->height / 2.0);
		if (o && strcmp(o->name, monitor) == 0)
			return true;
	}
	return false;
}

/*
 * The scene drew something new (output.c, at a frame): a window may have
 * come over a dodging dock's place or left it. Nothing changes on the
 * screen, nothing to look at: no time spent while all is still. A dock
 * under the windows goes over a fullscreen one left in this same frame.
 */
void hiders_scene_changed(void)
{
	int i;

	for (i = 0; i < nhiders; i++) {
		struct hider *h = hiders[i];

		if (h->behavior == DOCK_AUTO_RAISE && h->monitor) {
			bool over = fullscreen_left_on(h->server, h->monitor);

			if (over != h->over) {
				h->over = over;
				h->changed();
			}
		}
		if (h->behavior == DOCK_DODGE && !h->coverPending) {
			h->coverPending = true;
			wl_event_source_timer_update(h->coverTimer, COVER_MS);
		}
	}
}

void hider_init(struct hider *h, struct wm_server *server, void (*changed)(void), void (*moved)(void),
		bool (*busy)(void), bool (*covered)(void))
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	memset(h, 0, sizeof(*h));
	h->server = server;
	h->changed = changed;
	h->moved = moved;
	h->busy = busy;
	h->covered = covered;
	h->distance = dock_tile_size();	/* until its dock says */
	h->behavior = -1;
	h->slideTimer = wl_event_loop_add_timer(loop, slide, h);
	h->revealTimer = wl_event_loop_add_timer(loop, reveal, h);
	h->hideTimer = wl_event_loop_add_timer(loop, leave, h);
	h->coverTimer = wl_event_loop_add_timer(loop, watch, h);
	h->raiseTimer = wl_event_loop_add_timer(loop, raise_now, h);
	if (nhiders < MAX_HIDERS)
		hiders[nhiders++] = h;
}

/* the behavior read again: true when it changed */
bool hider_set_behavior(struct hider *h, int behavior)
{
	if (behavior == h->behavior)
		return false;
	h->behavior = behavior;
	h->raised = h->revealed = false;
	stop_waiting(h);
	wl_event_source_timer_update(h->hideTimer, 0);
	h->target = h->offset = behavior == DOCK_AUTO_HIDE ? h->distance : 0;
	if (behavior == DOCK_DODGE) {
		h->offset = h->target = h->covered && h->covered() ? h->distance : 0;
	}
	h->changed();
	return true;
}

/* how far it goes to hide (the Workspaces Dock may be far from the edge) */
void hider_set_distance(struct hider *h, int distance)
{
	bool out = h->target != 0;

	h->distance = distance;
	/* sliding back while it got shorter: never further out than it now goes */
	if (h->offset > distance)
		h->offset = distance;
	if (h->from > distance)
		h->from = distance;
	if (h->target > distance)
		h->target = distance;
	if (out) {
		h->target = h->offset = distance;
		h->changed();
	}
}

/* shown at once (being moved, its icons dragged in): stays until the pointer leaves */
void hider_show(struct hider *h)
{
	h->revealed = true;
	h->raised = true;
	update(h);
}

/*
 * Kept in, right where it is, though its behavior just changed (the
 * workspace changed from the dock itself, its arrows or the wheel): it
 * takes its behavior once the pointer leaves it (hider_motion).
 */
void hider_hold_shown(struct hider *h)
{
	h->revealed = true;
	h->raised = true;
	h->raising = false;
	stop_waiting(h);
	wl_event_source_timer_update(h->hideTimer, 0);
	wl_event_source_timer_update(h->raiseTimer, 0);
	if (h->offset != 0 || h->target != 0) {
		h->offset = h->target = 0;
		wl_event_source_timer_update(h->slideTimer, 0);
	}
	h->changed();
}

/*
 * The pointer moved: at the edge where the hidden dock waits, resting over
 * its place (one that fades there), inside its place (shown), over one of
 * its tiles, a button held. At the edge the delay counts from when it came
 * there, however it moves along it; over its place, from its last move (a
 * window's buttons there stay usable).
 */
void hider_motion(struct hider *h, bool atEdge, bool overPlace, bool inside, bool overTile, bool buttonHeld)
{
	int rest = defaults_int("DockRevealDelay", 400), away = defaults_int("DockHideDelay", 600);

	if (h->behavior == DOCK_AUTO_RAISE) {
		int up = h->raiseKey ? defaults_int(h->raiseKey, 600) : 0;
		int down = h->lowerKey ? defaults_int(h->lowerKey, 1000) : 400;

		if (overTile && !h->raised && up <= 0) {
			h->raised = true;
			h->changed();
		} else if (overTile && !h->raised && !h->raising) {
			h->raising = true;
			wl_event_source_timer_update(h->raiseTimer, up);
		} else if (!inside && h->raising) {
			h->raising = false;
			wl_event_source_timer_update(h->raiseTimer, 0);
		}
		if (h->raised)
			wl_event_source_timer_update(h->hideTimer, inside ? 0 : (down > 0 ? down : 1));
		return;
	}
	if (h->behavior != DOCK_AUTO_HIDE && h->behavior != DOCK_DODGE)
		return;
	if (h->target != 0) {
		/* out: in only when the pointer stays at the edge, no button held */
		if (buttonHeld || (!atEdge && !overPlace)) {
			stop_waiting(h);
		} else if (!atEdge || !h->waiting) {
			h->waiting = atEdge;
			wl_event_source_timer_update(h->revealTimer, rest > 0 ? rest : 1);
		}
		return;
	}
	stop_waiting(h);
	if (h->revealed)
		wl_event_source_timer_update(h->hideTimer, inside || atEdge || overPlace ? 0 : (away > 0 ? away : 1));
}

bool hider_lowered(const struct hider *h)
{
	return (h->behavior == DOCK_AUTO_RAISE && !h->raised && !h->over) || (h->behavior != DOCK_AUTO_RAISE && h->lowered);
}

/* out of sight (or going), waiting for the pointer */
bool hider_waits(const struct hider *h)
{
	return (h->behavior == DOCK_AUTO_HIDE || h->behavior == DOCK_DODGE) && h->target != 0;
}

/*
 * Window Maker's DockRaiseLowerKey and ClipRaiseLowerKey: a dock over the
 * windows goes under them and back; one that hides comes in and goes again.
 */
void hider_raise_lower(struct hider *h)
{
	if (h->behavior == DOCK_AUTO_HIDE || h->behavior == DOCK_DODGE) {
		h->revealed = !h->revealed || h->target != 0;
		update(h);
		return;
	}
	if (h->behavior == DOCK_AUTO_RAISE)
		h->raised = !h->raised;
	else
		h->lowered = !h->lowered;
	h->changed();
}

/* --- the sides of the screen a dock is fixed to ------------------------------------ */

static const char *const edgeNames[] = { "Left", "Right", "Top", "Bottom", "None" };

const char *edge_name(int edge)
{
	return edge >= EDGE_LEFT && edge <= EDGE_NONE ? edgeNames[edge] : "None";
}

int edge_from_name(const char *name, int fallback)
{
	int i;

	for (i = EDGE_LEFT; name && i <= EDGE_NONE; i++)
		if (strcasecmp(name, edgeNames[i]) == 0)
			return i;
	return fallback;
}

/* the side of a tile a menu opens on: away from the side of the screen its dock is
 * fixed to (over it at the bottom...); free, EDGE_NONE: where there is most room */
int edge_away(int edge)
{
	static const int away[] = { EDGE_RIGHT, EDGE_LEFT, EDGE_BOTTOM, EDGE_TOP, EDGE_NONE };

	return edge >= EDGE_LEFT && edge <= EDGE_NONE ? away[edge] : EDGE_NONE;
}

/* the side of the area nearest to a point */
int edge_nearest(const struct wlr_box *area, double x, double y)
{
	double d[4] = { x - area->x, area->x + area->width - x, y - area->y, area->y + area->height - y };
	int i, best = EDGE_LEFT;

	for (i = 1; i < 4; i++)
		if (d[i] < d[best])
			best = i;
	return best;
}

/* how far a point is from a side */
int edge_distance(const struct wlr_box *area, int edge, double x, double y)
{
	switch (edge) {
	case EDGE_LEFT:
		return (int)(x - area->x);
	case EDGE_RIGHT:
		return (int)(area->x + area->width - x);
	case EDGE_TOP:
		return (int)(y - area->y);
	default:
		return (int)(area->y + area->height - y);
	}
}

/*
 * The side a dock carried is fixed to: within snap of its tile (at px, py of
 * the area), the nearest one its icons are already along (axis 1: a column,
 * -1: a row, 0: neither), else the nearest of the others; EDGE_NONE: free.
 */
int edge_carried(const struct wlr_box *area, int px, int py, int size, int axis, int snap)
{
	int e, best = EDGE_NONE, near = 0;
	bool bestAlong = false;

	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		bool side = e == EDGE_LEFT || e == EDGE_RIGHT, along = axis != 0 && side == (axis > 0);
		int d = edge_distance(area, e, area->x + px + (e == EDGE_RIGHT ? size : 0),
				      area->y + py + (e == EDGE_BOTTOM ? size : 0));

		if (d >= snap || (bestAlong && !along))
			continue;
		if (best == EDGE_NONE || (along && !bestAlong) || d < near) {
			best = e;
			near = d;
			bestAlong = along;
		}
	}
	return best;
}

/*
 * A dock carried, its tile kept at x, y of its monitor but held by the pointer
 * at rawX, rawY: how far from its place it is drawn. Against a side with
 * another monitor beyond it, it goes over under the pointer, half on each;
 * against an outer side it stays at it.
 */
void carry_offset(struct wm_server *server, const struct wlr_box *area, int size, int x, int y, int rawX, int rawY,
		  double lx, double ly, int *offX, int *offY)
{
	*offX = *offY = 0;
	if ((x == 0 && monitor_at(server, area->x - 1, ly, NULL)) ||
	    (x == area->width - size && monitor_at(server, area->x + area->width + 1, ly, NULL)))
		*offX = rawX - x;
	if ((y == 0 && monitor_at(server, lx, area->y - 1, NULL)) ||
	    (y == area->height - size && monitor_at(server, lx, area->y + area->height + 1, NULL)))
		*offY = rawY - y;
}

/* the pointer at that side, within [from, to) along it */
bool edge_touched(const struct wlr_box *area, int edge, double x, double y, int from, int to)
{
	switch (edge) {
	case EDGE_LEFT:
		return x <= area->x && x > area->x - 2 && y >= from && y < to;
	case EDGE_RIGHT:
		return x >= area->x + area->width - 1 && x < area->x + area->width + 1 && y >= from && y < to;
	case EDGE_TOP:
		return y <= area->y && y > area->y - 2 && x >= from && x < to;
	case EDGE_BOTTOM:
		return y >= area->y + area->height - 1 && y < area->y + area->height + 1 && x >= from && x < to;
	default:
		return false;
	}
}

/* --- the monitor a dock is on -------------------------------------------------------- */

/*
 * DockMonitor and ClipMonitor say where the Dock (with the icon yard) and
 * the Workspaces Dock go: a monitor by the identity its hardware tells
 * (make, model, serial: output_named; or the connector, "HDMI-A-1", of
 * older preferences),
 * nothing for the first one, or All: on whichever monitor the pointer rests
 * at the dock's side for DockRevealDelay (the dock goes there). Dragged onto
 * another monitor, a dock stays there (its key names that monitor).
 */

static bool output_box(struct wm_server *server, struct wm_output *o, struct wlr_box *box)
{
	if (output_coming(o, box))
		return !wlr_box_empty(box);	/* about to come on: where it will be */
	if (!o->wlr_output->enabled)
		return false;
	wlr_output_layout_get_box(server->output_layout, o->wlr_output, box);
	return !wlr_box_empty(box);
}

/* the box of the monitor named (else of the primary one); its name copied to found */
bool monitor_box(struct wm_server *server, const char *name, struct wlr_box *box, char *found, size_t size)
{
	struct wm_output *o, *first = output_primary(server);
	struct wlr_box b;

	if (first && !output_box(server, first, &b))
		first = NULL;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (!output_box(server, o, &b))
			continue;
		if (first == NULL)
			first = o;
		if (output_named(o->wlr_output, name)) {
			first = o;
			break;
		}
	}
	if (first == NULL)
		return false;
	output_box(server, first, box);
	if (found)
		snprintf(found, size, "%s", first->wlr_output->name);
	return true;
}

/* what a key names a monitor by: the identity of the one with that connector (else the connector) */
void monitor_identity(struct wm_server *server, const char *connector, char *buf, size_t size)
{
	struct wm_output *o;

	snprintf(buf, size, "%s", connector);
	wl_list_for_each(o, &server->outputs, link)
		if (strcmp(o->wlr_output->name, connector) == 0) {
			output_id(o->wlr_output, buf, size);
			return;
		}
}

/* the monitor under a point: its name and box, NULL when none */
const char *monitor_at(struct wm_server *server, double lx, double ly, struct wlr_box *box)
{
	struct wlr_output *w = wlr_output_layout_output_at(server->output_layout, lx, ly);

	if (w == NULL)
		return NULL;
	if (box)
		wlr_output_layout_get_box(server->output_layout, w, box);
	return w->name;
}

/* the dock follows the pointer from monitor to monitor (DockMonitor = All) */
bool monitor_all(const char *key)
{
	return strcasecmp(defaults_string(key, ""), "All") == 0;
}

/*
 * Another monitor just beyond that side of the area, along it: a dock
 * sliding out that way would show on it, so it fades in place instead.
 */
bool edge_shared(struct wm_server *server, const struct wlr_box *area, int edge)
{
	struct wm_output *o;

	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_box b;
		bool acrossX, acrossY;

		if (!output_box(server, o, &b) || (b.x == area->x && b.y == area->y && b.width == area->width &&
						    b.height == area->height))
			continue;
		acrossY = b.y < area->y + area->height && b.y + b.height > area->y;
		acrossX = b.x < area->x + area->width && b.x + b.width > area->x;
		if ((edge == EDGE_LEFT && acrossY && b.x + b.width == area->x) ||
		    (edge == EDGE_RIGHT && acrossY && b.x == area->x + area->width) ||
		    (edge == EDGE_TOP && acrossX && b.y + b.height == area->y) ||
		    (edge == EDGE_BOTTOM && acrossX && b.y == area->y + area->height))
			return true;
	}
	return false;
}

/*
 * A hidden dock on a side between two monitors: the pointer would go over
 * to the next monitor and never stay at that side. Pushed against it there,
 * it stops as against an outer side; pushed RESIST pixels, the dock comes
 * at once (and the next push goes over: a dock shown holds nothing).
 */
#define RESIST 80

void docks_resist(struct wm_server *server, double *dx, double *dy)
{
	static double pushed;
	struct wlr_output_layout *layout = server->output_layout;
	double cx = server->cursor->x, cy = server->cursor->y, nx = cx + *dx, ny = cy + *dy, px, py;
	struct wlr_output *output = wlr_output_layout_output_at(layout, cx, cy);
	struct wlr_box out;
	struct hider *h;

	if (*dx == 0 && *dy == 0)
		return;
	if (output == NULL || server->grab_mode != CURSOR_PASSTHROUGH || server->seat->pointer_state.button_count > 0 ||
	    wlr_output_layout_contains_point(layout, output, nx, ny) ||
	    wlr_output_layout_output_at(layout, nx, ny) == NULL) {
		pushed = 0;	/* inside, or against an outer edge (the cursor stops there by itself) */
		return;
	}
	wlr_output_layout_get_box(layout, output, &out);
	px = nx < out.x ? out.x : nx > out.x + out.width - 1 ? out.x + out.width - 1 : nx;
	py = ny < out.y ? out.y : ny > out.y + out.height - 1 ? out.y + out.height - 1 : ny;
	h = view_fullscreen_at(server, px, py) ? NULL : clip_waits_at(output->name, px, py);
	if (h == NULL && !view_fullscreen_at(server, px, py))
		h = dock_waits_at(output->name, px, py);
	if (h == NULL) {
		pushed = 0;
		return;
	}
	pushed += (nx > px ? nx - px : px - nx) + (ny > py ? ny - py : py - ny);
	if (pushed >= RESIST) {
		pushed = 0;
		stop_waiting(h);
		hider_show(h);
	}
	*dx = px - cx;
	*dy = py - cy;
}
