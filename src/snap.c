/*
 * snap.c -- windows dragged to the edges and the corners of the screen
 *
 * As GNOME and KDE: a window dragged by its title bar (or Mod+drag) until
 * the pointer touches
 *
 *   the left or the right edge      the left or the right half
 *   the top edge                    maximized
 *   near a corner (either edge)     the quarter of that corner
 *
 * shows where it would go, an outline growing from the window to that
 * place; let go there, it goes. Dragged away again it gets its size back
 * (view_drag_restore), as a maximized window does.
 *
 * Window Maker's linked workspaces (a window dragged against the left or
 * the right edge goes to the workspace beside) wait for the pointer to
 * rest at that edge EDGE_FLIP_DELAY ms, since the edge snaps first.
 *
 * WindowSnapping (YES) turns it on or off; DisableAnimations shows the
 * outline at once.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <string.h>
#include <time.h>

#include <WINGs/WEffects.h>

#define EDGE 2	/* pixels from the edge of the screen that count as touching it */
#define CORNER_MIN 48	/* the corners: an eighth of the output, at least this */
#define INSET 6	/* the outline inside its place, as GNOME's */
#define BORDER 2
#define ANIMATION_MS 180
#define FRAME_MS 10
#define EDGE_FLIP_DELAY 750
#define RESIST 60	/* pixels pushed past the edge between two outputs before the pointer goes over */
#define RESIST_BAND 24	/* that far from the edges, a push against one starts again */

static struct {
	struct wm_server *server;
	enum snap_zone zone;	/* where the window would go now */
	struct wlr_box area;	/* the usable box of the output of that zone */
	struct wlr_scene_tree *tree;	/* the outline, under the dragged window */
	struct wlr_scene_rect *fill, *edge[4];
	struct wlr_box from, to, now;	/* the outline's animation */
	float alpha_from, alpha;
	struct timespec started;
	struct wl_event_source *frame, *flip;
	int flip_direction;	/* -1, 1: the pointer rests at the left or the right edge */
} snap;

bool snap_enabled(void)
{
	return defaults_bool("WindowSnapping", true);
}

static double elapsed_ms(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - snap.started.tv_sec) * 1000.0 + (now.tv_nsec - snap.started.tv_nsec) / 1e6;
}

/* the zone under the pointer, and the area it divides */
static enum snap_zone zone_at(struct wm_server *server, struct wlr_box *area)
{
	double cx = server->cursor->x, cy = server->cursor->y;
	struct wlr_output *output = wlr_output_layout_output_at(server->output_layout, cx, cy);
	struct wlr_box out;
	int corner, edge;
	bool left, right, top, bottom, near_top, near_bottom, near_left, near_right;

	if (output == NULL)
		return SNAP_NONE;
	/* the edges of the output: also the one shared with the next output, where
	 * snap_resist() holds the pointer a while */
	wlr_output_layout_get_box(server->output_layout, output, &out);
	/* SnapEdgeDetect (2 pixels), SnapCornerDetect (0: an eighth of the output, at least CORNER_MIN) */
	edge = defaults_int("SnapEdgeDetect", EDGE);
	edge = edge < 1 ? 1 : edge > 64 ? 64 : edge;
	left = cx < out.x + edge;
	right = cx >= out.x + out.width - edge;
	top = cy < out.y + edge;
	bottom = cy >= out.y + out.height - edge;
	corner = defaults_int("SnapCornerDetect", 0);
	if (corner <= 0) {
		corner = (out.width < out.height ? out.width : out.height) / 8;
		corner = corner < CORNER_MIN ? CORNER_MIN : corner;
	}
	near_top = cy < out.y + corner;
	near_bottom = cy >= out.y + out.height - corner;
	near_left = cx < out.x + corner;
	near_right = cx >= out.x + out.width - corner;
	/* the Dock or the Clip against an edge: its icons are that edge, the pointer over one of
	 * them touches it (the window is not pushed under them to reach the screen's edge) */
	{
		int t = dock_tile_size_at(cx, cy);	/* 0: over none */

		left |= t && cx < out.x + t;
		right |= t && cx >= out.x + out.width - t;
		top |= t && cy < out.y + t;
		bottom |= t && cy >= out.y + out.height - t;
	}
	*area = out;
	dock_usable_area(server, area);
	if (((left || right) && near_top) || (top && (near_left || near_right)))
		return near_left || left ? SNAP_TOP_LEFT : SNAP_TOP_RIGHT;
	if (((left || right) && near_bottom) || (bottom && (near_left || near_right)))
		return near_left || left ? SNAP_BOTTOM_LEFT : SNAP_BOTTOM_RIGHT;
	if (left)
		return SNAP_LEFT;
	if (right)
		return SNAP_RIGHT;
	if (top)
		return SNAP_MAXIMIZE;
	return SNAP_NONE;
}

static void paint(void)
{
	/* Adwaita's accent, premultiplied */
	const float r = 0.21f, g = 0.52f, b = 0.89f;
	float fa = 0.22f * snap.alpha, ea = 0.75f * snap.alpha;
	const float fill[4] = { r * fa, g * fa, b * fa, fa }, edge[4] = { r * ea, g * ea, b * ea, ea };
	struct wlr_box n = snap.now;
	int i;

	if (n.width < 2 * BORDER + 1)
		n.width = 2 * BORDER + 1;
	if (n.height < 2 * BORDER + 1)
		n.height = 2 * BORDER + 1;
	wlr_scene_node_set_position(&snap.tree->node, n.x, n.y);
	wlr_scene_rect_set_color(snap.fill, fill);
	wlr_scene_node_set_position(&snap.fill->node, BORDER, BORDER);
	wlr_scene_rect_set_size(snap.fill, n.width - 2 * BORDER, n.height - 2 * BORDER);
	for (i = 0; i < 4; i++)
		wlr_scene_rect_set_color(snap.edge[i], edge);
	wlr_scene_rect_set_size(snap.edge[0], n.width, BORDER);
	wlr_scene_node_set_position(&snap.edge[0]->node, 0, 0);
	wlr_scene_rect_set_size(snap.edge[1], n.width, BORDER);
	wlr_scene_node_set_position(&snap.edge[1]->node, 0, n.height - BORDER);
	wlr_scene_rect_set_size(snap.edge[2], BORDER, n.height - 2 * BORDER);
	wlr_scene_node_set_position(&snap.edge[2]->node, 0, BORDER);
	wlr_scene_rect_set_size(snap.edge[3], BORDER, n.height - 2 * BORDER);
	wlr_scene_node_set_position(&snap.edge[3]->node, n.width - BORDER, BORDER);
}

static int lerp(int a, int b, double t)
{
	return a + (int)((b - a) * t);
}

/* a step of the outline toward its place, eased out */
static int animate(void *data)
{
	double t = elapsed_ms() / ANIMATION_MS, e;

	(void)data;
	if (snap.tree == NULL)
		return 0;
	if (t > 1)
		t = 1;
	e = WMEaseOut(t);
	snap.now.x = lerp(snap.from.x, snap.to.x, e);
	snap.now.y = lerp(snap.from.y, snap.to.y, e);
	snap.now.width = lerp(snap.from.width, snap.to.width, e);
	snap.now.height = lerp(snap.from.height, snap.to.height, e);
	snap.alpha = snap.alpha_from + (1 - snap.alpha_from) * (float)e;
	paint();
	if (t < 1)
		wl_event_source_timer_update(snap.frame, FRAME_MS);
	return 0;
}

static void hide(void)
{
	if (snap.tree) {
		wlr_scene_node_destroy(&snap.tree->node);
		snap.tree = NULL;
	}
	if (snap.frame)
		wl_event_source_timer_update(snap.frame, 0);
	snap.zone = SNAP_NONE;
}

static void stop_flip(void)
{
	if (snap.flip)
		wl_event_source_timer_update(snap.flip, 0);
	snap.flip_direction = 0;
}

/* the outline of a zone: from where it is (or from the window) to its place */
static void show(struct wm_server *server, struct wm_view *view, enum snap_zone zone)
{
	struct wlr_box target;
	int i;

	view_zone_box(zone, &snap.area, &target);
	target.x += INSET;
	target.y += INSET;
	target.width -= 2 * INSET;
	target.height -= 2 * INSET;
	if (snap.tree == NULL) {
		snap.tree = wlr_scene_tree_create(view->scene_tree->node.parent);
		if (snap.tree == NULL)
			return;
		snap.fill = wlr_scene_rect_create(snap.tree, 1, 1, (const float[4]){ 0, 0, 0, 0 });
		for (i = 0; i < 4; i++)
			snap.edge[i] = wlr_scene_rect_create(snap.tree, 1, 1, (const float[4]){ 0, 0, 0, 0 });
		snap.now = view_frame_box(view);
		snap.alpha = 0;
	}
	/* under the window being dragged, over the others */
	wlr_scene_node_place_below(&snap.tree->node, &view->scene_tree->node);
	snap.from = snap.now;
	snap.alpha_from = snap.alpha;
	snap.to = target;
	if (defaults_bool("DisableAnimations", false)) {
		snap.now = target;
		snap.alpha = 1;
		paint();
		return;
	}
	if (snap.frame == NULL)
		snap.frame = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), animate, NULL);
	clock_gettime(CLOCK_MONOTONIC, &snap.started);
	animate(NULL);
}

/* the pointer rested at the left or the right edge: the workspace beside (Window Maker's) */
static int flip(void *data)
{
	struct wm_server *server = data;

	/* no workspace beside: the outline stays as it is, and so does flip_direction,
	 * so the timer waits for the pointer to leave the edge before it runs again */
	if (server->grab_mode != CURSOR_MOVE || server->grabbed_view == NULL || !input_edge_flip(server))
		return 0;
	snap.flip_direction = 0;
	hide();
	snap_motion(server);
	return 0;
}

void snap_motion(struct wm_server *server)
{
	struct wm_view *view = server->grabbed_view;
	struct wlr_box area;
	enum snap_zone zone;
	int direction;

	if (view == NULL || view->selected || arrange_grabbing(view) || !snap_enabled() || view_fixed_size(view)) {
		snap_cancel();
		return;
	}
	snap.server = server;
	zone = zone_at(server, &area);
	/* the linked workspaces after a rest at the edge */
	direction = zone == SNAP_LEFT || zone == SNAP_TOP_LEFT || zone == SNAP_BOTTOM_LEFT ? -1 :
		zone == SNAP_RIGHT || zone == SNAP_TOP_RIGHT || zone == SNAP_BOTTOM_RIGHT ? 1 : 0;
	{
		struct wlr_box all;

		wlr_output_layout_get_box(server->output_layout, NULL, &all);
		if (server->cursor->x >= all.x + EDGE && server->cursor->x < all.x + all.width - EDGE)
			direction = 0;	/* a corner reached by the top or the bottom edge */
	}
	if (direction != snap.flip_direction) {
		stop_flip();
		if (direction != 0 && !view->omnipresent && !defaults_bool("DontLinkWorkspaces", false)) {
			if (snap.flip == NULL)
				snap.flip = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), flip,
								    server);
			snap.flip_direction = direction;
			wl_event_source_timer_update(snap.flip, EDGE_FLIP_DELAY);
		}
	}
	if (zone == snap.zone && (zone == SNAP_NONE || memcmp(&area, &snap.area, sizeof(area)) == 0))
		return;
	snap.area = area;
	if (zone == SNAP_NONE) {
		hide();
		return;
	}
	snap.zone = zone;
	show(server, view, zone);
}

/*
 * A window dragged against the edge between two outputs: the pointer stops
 * there, so the edge and its corners snap as the outer ones do, until it is
 * pushed RESIST pixels further and goes over to the next output (as Window
 * Maker's EdgeResistance holds a window at the edge of the screen).
 */
void snap_resist(struct wm_server *server, double *dx, double *dy)
{
	static double pushed;
	struct wlr_output_layout *layout = server->output_layout;
	double cx = server->cursor->x, cy = server->cursor->y, nx = cx + *dx, ny = cy + *dy;
	struct wlr_output *output;
	struct wlr_box out;
	double over = 0;

	if (server->grab_mode != CURSOR_MOVE || server->grabbed_view == NULL || server->grabbed_view->selected ||
	    arrange_grabbing(server->grabbed_view) ||
	    server->grab_restore || !snap_enabled() || view_fixed_size(server->grabbed_view)) {
		pushed = 0;
		return;
	}
	output = wlr_output_layout_output_at(layout, cx, cy);
	if (output == NULL)
		return;
	wlr_output_layout_get_box(layout, output, &out);
	if (wlr_output_layout_contains_point(layout, output, nx, ny) ||
	    wlr_output_layout_output_at(layout, nx, ny) == NULL) {
		/* inside, or toward the outer edge (the cursor stops there by itself) */
		if (nx >= out.x + RESIST_BAND && nx < out.x + out.width - RESIST_BAND &&
		    ny >= out.y + RESIST_BAND && ny < out.y + out.height - RESIST_BAND)
			pushed = 0;	/* away from the edges: the next push starts again */
		return;
	}
	/* over an edge shared with another output */
	if (nx >= out.x + out.width) {
		over += nx - (out.x + out.width - 1);
		*dx = out.x + out.width - 1 - cx;
	} else if (nx < out.x) {
		over += out.x - nx;
		*dx = out.x - cx;
	}
	if (ny >= out.y + out.height) {
		over += ny - (out.y + out.height - 1);
		*dy = out.y + out.height - 1 - cy;
	} else if (ny < out.y) {
		over += out.y - ny;
		*dy = out.y - cy;
	}
	pushed += over;
	if (pushed >= RESIST) {
		/* pushed through: it goes on (the motion as it came) */
		*dx = nx - cx;
		*dy = ny - cy;
		pushed = 0;
	}
}

/* the button let go: the window to the zone shown, if any */
bool snap_release(struct wm_server *server)
{
	struct wm_view *view = server->grabbed_view;
	enum snap_zone zone = snap.zone;
	struct wlr_box area = snap.area;

	snap_cancel();
	if (view == NULL || zone == SNAP_NONE)
		return false;
	/* SnapToTopMaximizesFullscreen (NO): the top edge makes it full screen */
	if (zone == SNAP_MAXIMIZE && defaults_bool("SnapToTopMaximizesFullscreen", false)) {
		if (!view->fullscreen)
			view_toggle_fullscreen(view);
		return true;
	}
	view_tile(view, zone, &area);
	return true;
}

void snap_cancel(void)
{
	hide();
	stop_flip();
}
