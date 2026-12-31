/*
 * view.c -- application windows
 *
 * xdg-shell toplevels and popups in the scene graph (X11 windows come from
 * xwayland.c and share the rest). Each window is a
 * tree: its Window Maker frame (frame.c) with the client's surfaces under
 * the title bar. Focus by click (Window Maker's FocusMode = click),
 * raising, interactive move and resize asked by the client, by the frame
 * or with Mod+drag, maximize, fullscreen, miniaturize, and new windows
 * cascaded as Window Maker places them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_xdg_toplevel_tag_v1.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/xwayland/xwayland.h>

#include <WINGs/WEffects.h>

#define PLACE_POINTER_Y 8	/* a window placed under the pointer: the pointer this far into its top */

/*
 * The window geometry as the frame uses it: what the client declares, but
 * when it declares no margin (no shadows: 0,0) and less than its surface,
 * the surface. Chromium and Electron programs keep their old geometry when
 * they maximize themselves (their own maximize button) while drawing the
 * whole new size; the frame would be too small and the content past it.
 */
struct wlr_box *view_geometry(struct wm_view *view)
{
	struct wlr_box *geo;
	struct wlr_surface *s;

	if (view->xsurface) {
		/* an X11 window: its surface is all of it */
		s = view->xsurface->surface;
		view->geometry = (struct wlr_box){ 0, 0, s ? s->current.width : view->xsurface->width,
			s ? s->current.height : view->xsurface->height };
		if (view->geometry.width == 0 && view->geometry.height == 0)
			view->geometry = (struct wlr_box){ 0, 0, view->xsurface->width, view->xsurface->height };
		return &view->geometry;
	}
	geo = &view->toplevel->base->geometry;
	s = view->toplevel->base->surface;

	view->geometry = *geo;
	if (s && geo->x == 0 && geo->y == 0) {
		if (s->current.width > geo->width)
			view->geometry.width = s->current.width;
		if (s->current.height > geo->height)
			view->geometry.height = s->current.height;
	}
	return &view->geometry;
}

struct wm_view *view_from_toplevel(struct wlr_xdg_toplevel *toplevel)
{
	struct wlr_scene_tree *content = toplevel->base->data;

	/* the content tree hangs from the frame tree, whose data is the view */
	return content && content->node.parent ? content->node.parent->node.data : NULL;
}

/* --- what xdg-shell and X11 windows both have ------------------------------ */

struct wlr_surface *view_surface(struct wm_view *view)
{
	if (view->xsurface)
		return view->xsurface->surface;
	return view->toplevel->base->surface;
}

const char *view_app_id(struct wm_view *view)
{
	if (view->xsurface)
		return view->xsurface->class && *view->xsurface->class ? view->xsurface->class : view->xsurface->instance;
	return view->toplevel->app_id;
}

const char *view_title(struct wm_view *view)
{
	return view->xsurface ? view->xsurface->title : view->toplevel->title;
}

struct wm_view *view_parent(struct wm_view *view)
{
	struct wm_view *owner;

	if (view->xsurface) {
		owner = view->xsurface->parent ? view->xsurface->parent->data : NULL;
		return owner && !owner->x.unmanaged ? owner : NULL;
	}
	return view->toplevel->parent ? view_from_toplevel(view->toplevel->parent) : NULL;
}

/*
 * The program gave its window one size: the same smallest and largest
 * (xdg_toplevel set_min_size and set_max_size, or the size hints the
 * window gives). A dialog sized to what it shows: no maximize button,
 * no resize bar, not resized, maximized nor tiled.
 */
bool view_fixed_size(struct wm_view *view)
{
	if (view->toplevel) {
		const struct wlr_xdg_toplevel_state *s = &view->toplevel->current;

		return s->min_width > 0 && s->min_height > 0 && s->min_width == s->max_width && s->min_height == s->max_height;
	}
	if (view->xsurface && view->xsurface->size_hints) {
		const xcb_size_hints_t *h = view->xsurface->size_hints;

		return (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) && (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) &&
		       h->min_width > 0 && h->min_height > 0 && h->min_width == h->max_width && h->min_height == h->max_height;
	}
	return false;
}

struct wl_client *view_client(struct wm_view *view)
{
	struct wlr_surface *s = view_surface(view);

	return s ? wl_resource_get_client(s->resource) : NULL;
}

/* the window's size, under the title bar; 0, 0: the size the client picks */
void view_set_size(struct wm_view *view, int width, int height)
{
	if (view->xsurface) {
		view->x.want_width = width > 0 ? width : view->xsurface->width;
		view->x.want_height = height > 0 ? height : view->xsurface->height;
		xwayland_configure(view);
		return;
	}
	view->rz.following = false;
	view->rz.queued = false;
	wlr_xdg_toplevel_set_size(view->toplevel, width, height);
}

/* the client drew (committed) the last size sent */
static bool resize_caught_up(struct wm_view *view)
{
	return (int32_t)(view->toplevel->base->current.configure_serial - view->rz.serial) >= 0;
}

static void resize_send(struct wm_view *view)
{
	view->rz.queued = false;
	view->rz.serial = wlr_xdg_toplevel_set_size(view->toplevel, view->rz.want.width, view->rz.want.height);
}

/*
 * A resize with the pointer. Every motion of a fast mouse would be a
 * configure, the client drawing each of them in turn, long after the
 * pointer stopped: one size at a time instead, the next one (the last
 * wanted) sent once the client drew the one before. The frame is placed
 * at each commit from the size drawn, the edges not dragged where they
 * were.
 */
void view_resize_to(struct wm_view *view, const struct wlr_box *want)
{
	struct wm_server *server = view->server;

	if (view->toplevel == NULL) {
		wlr_scene_node_set_position(&view->scene_tree->node, want->x, want->y - frame_title_height(view));
		view_set_size(view, want->width, want->height);
		return;
	}
	if (!view->rz.following) {
		view->rz.following = true;
		view->rz.edges = server->resize_edges;
		view->rz.anchor = server->grab_geobox;
		view->rz.serial = view->toplevel->base->current.configure_serial;
	}
	view->rz.want = *want;
	if (resize_caught_up(view))
		resize_send(view);
	else
		view->rz.queued = true;
}

/*
 * Sliding to a new place (ArrangeAnimationTime, 100 ms; 0 or
 * DisableAnimations: at once): only the scene node moves, eased out, a
 * frame every SLIDE_FRAME_MS, the client drawing nothing for it. A new size
 * comes when the client draws it, wherever the frame is on its way.
 */
#define SLIDE_FRAME_MS 10

static struct wl_event_source *slide_timer;

static int slide_ms(void)
{
	return defaults_bool("DisableAnimations", false) ? 0 : defaults_int("ArrangeAnimationTime", 100);
}

static int slide_step(void *data)
{
	struct wm_server *server = data;
	struct wm_view *v;
	struct timespec now;
	int ms = slide_ms();
	bool more = false;

	clock_gettime(CLOCK_MONOTONIC, &now);
	wl_list_for_each(v, &server->views, link) {
		double t, e;

		if (!v->slide.active)
			continue;
		t = ms > 0 ? ((now.tv_sec - v->slide.started.tv_sec) * 1000.0 +
			      (now.tv_nsec - v->slide.started.tv_nsec) / 1e6) / ms : 1;
		if (t >= 1) {
			v->slide.active = false;
			wlr_scene_node_set_position(&v->scene_tree->node, v->slide.tx, v->slide.ty);
			continue;
		}
		e = WMEaseOut(t);
		wlr_scene_node_set_position(&v->scene_tree->node, v->slide.fx + (int)((v->slide.tx - v->slide.fx) * e),
					    v->slide.fy + (int)((v->slide.ty - v->slide.fy) * e));
		more = true;
	}
	if (more)
		wl_event_source_timer_update(slide_timer, SLIDE_FRAME_MS);
	return 0;
}

/* the frame to x, y: slid there (from where it is now, on its way or not), else at once */
static void place_at(struct wm_view *view, int x, int y, bool slide)
{
	struct wlr_scene_node *node = &view->scene_tree->node;
	int ms = slide ? slide_ms() : 0;

	if (ms <= 0 || !view->mapped || (node->x == x && node->y == y)) {
		view->slide.active = false;
		wlr_scene_node_set_position(node, x, y);
		return;
	}
	if (slide_timer == NULL)
		slide_timer = wl_event_loop_add_timer(wl_display_get_event_loop(view->server->display), slide_step,
						      view->server);
	if (slide_timer == NULL) {
		wlr_scene_node_set_position(node, x, y);
		return;
	}
	view->slide.active = true;
	view->slide.fx = node->x;
	view->slide.fy = node->y;
	view->slide.tx = x;
	view->slide.ty = y;
	clock_gettime(CLOCK_MONOTONIC, &view->slide.started);
	wl_event_source_timer_update(slide_timer, SLIDE_FRAME_MS);
}

/*
 * The frame to x, y (its top left, the title bar's) with the window at a
 * new size: the size when the client has drawn it, the place with it (a
 * cascade turned or filled: no window at its new place with its old size
 * for a frame), or slid there meanwhile (slide). X11 windows and a size it
 * has already: the place at once, or slid. A window covered by others
 * there at once too: on no output, it gets no frame callback, and its
 * program waits for one before it draws the new size.
 */
static void any_buffer_shown(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	(void)sx;
	(void)sy;
	if (buffer->primary_output)
		*(bool *)data = true;
}

static bool view_shown(struct wm_view *view)
{
	bool shown = false;

	wlr_scene_node_for_each_buffer(&view->content->node, any_buffer_shown, &shown);
	return shown;
}

void view_place_sized(struct wm_view *view, int x, int y, int width, int height, bool slide)
{
	const struct wlr_box *g = view_geometry(view);

	if (view->toplevel == NULL) {
		place_at(view, x, y, slide);
		view_set_size(view, width, height);
		return;
	}
	if (g->width == width && g->height == height && !view->rz.following) {
		place_at(view, x, y, slide);	/* its size already: only the place */
		return;
	}
	view->rz.following = true;
	view->rz.queued = false;
	view->rz.edges = 0;	/* its top left where asked, whatever size it draws */
	view->rz.anchor = (struct wlr_box){ x, y + frame_title_height(view), width, height };
	view->rz.want = view->rz.anchor;
	view->rz.serial = wlr_xdg_toplevel_set_size(view->toplevel, width, height);
	if (slide && slide_ms() > 0 && view->mapped)
		place_at(view, x, y, true);	/* on its way while the client draws */
	else if (!view_shown(view))
		place_at(view, x, y, false);	/* covered: shown there, it gets the frame it waits for */
	else
		view->slide.active = false;	/* there with its size drawn (resize_commit) */
}

/* a place asked (view_place_sized): there now, held by the pointer, its size drawn or not */
void view_settle_place(struct wm_view *view)
{
	if (view->slide.active) {
		view->slide.active = false;
		wlr_scene_node_set_position(&view->scene_tree->node, view->slide.tx, view->slide.ty);
	}
	if (!view->rz.following || view->rz.edges != 0)
		return;
	wlr_scene_node_set_position(&view->scene_tree->node, view->rz.anchor.x,
				    view->rz.anchor.y - frame_title_height(view));
	view->rz.following = false;
	view->rz.queued = false;
}

/* the frame's place: where it is, or where it goes (its new size not drawn yet, or sliding) */
void view_shift(struct wm_view *view, int dx, int dy)
{
	struct wlr_scene_node *node = &view->scene_tree->node;

	wlr_scene_node_set_position(node, node->x + dx, node->y + dy);
	view->slide.fx += dx;
	view->slide.fy += dy;
	view->slide.tx += dx;
	view->slide.ty += dy;
	view->rz.anchor.x += dx;
	view->rz.anchor.y += dy;
}

void view_placed(struct wm_view *view, int *x, int *y)
{
	/* a resize by the pointer drags an edge: edges 0, a place asked */
	if (view->rz.following && view->rz.edges == 0) {
		*x = view->rz.anchor.x;
		*y = view->rz.anchor.y - frame_title_height(view);
		return;
	}
	if (view->slide.active) {
		*x = view->slide.tx;
		*y = view->slide.ty;
		return;
	}
	*x = view->scene_tree->node.x;
	*y = view->scene_tree->node.y;
}

void view_resize_done(struct wm_view *view)
{
	if (view->toplevel == NULL || !view->rz.following)
		return;
	if (view->rz.queued)
		resize_send(view);
	else if (resize_caught_up(view))
		view->rz.following = false;
}

/* a commit while following a resize: the frame where the size drawn puts it; the next size sent */
static void resize_commit(struct wm_view *view)
{
	struct wm_server *server = view->server;
	const struct wlr_box *g = view_geometry(view), *a = &view->rz.anchor;
	bool grabbed = server->grab_mode == CURSOR_RESIZE && server->grabbed_view == view;
	int x = (view->rz.edges & WLR_EDGE_LEFT) ? a->x + a->width - g->width : a->x;
	int y = (view->rz.edges & WLR_EDGE_TOP) ? a->y + a->height - g->height : a->y;

	/* a place asked and still sliding there: the slide brings the frame to it */
	if (!(view->rz.edges == 0 && view->slide.active))
		wlr_scene_node_set_position(&view->scene_tree->node, x, y - frame_title_height(view));
	if (!resize_caught_up(view))
		return;
	if (view->rz.queued)
		resize_send(view);
	else if (!grabbed)
		view->rz.following = false;	/* the last size drawn: done */
}

void view_set_activated(struct wm_view *view, bool activated)
{
	if (view->xsurface)
		xwayland_activate(view, activated);
	else
		wlr_xdg_toplevel_set_activated(view->toplevel, activated);
}

void view_set_resizing(struct wm_view *view, bool resizing)
{
	if (view->toplevel)
		wlr_xdg_toplevel_set_resizing(view->toplevel, resizing);
}

void view_close(struct wm_view *view)
{
	if (view->xsurface)
		wlr_xwayland_surface_close(view->xsurface);
	else
		wlr_xdg_toplevel_send_close(view->toplevel);
}

static void set_focused(struct wm_view *view, bool focused)
{
	struct wm_view *owner;

	if (view->focused == focused)
		return;
	view->focused = focused;
	view_set_activated(view, focused);
	frame_update(view);	/* the title bar turns black or gray */
	winmenu_windows_changed(view->server);
	dock_refresh(view->server);	/* HighlightActiveApp: the icons of the applications */
	if ((owner = view_parent(view)) != NULL) {
		/* its window shows it owns the focused dialog (PTitleBack) */
		if (owner->mapped) {
			owner->painted.valid = false;
			frame_update(owner);
		}
	}
}

/*
 * A menu of another program open (an xdg_popup grab, a right click in wterm):
 * it closes when the focus goes to another program, as a click outside it
 * does. Ending the seat's grabs makes wlroots send popup_done; while the
 * grab lasts it keeps the keyboard on the menu's program. A drag and drop
 * is left alone.
 */
void view_end_popup_grab(struct wlr_seat *seat, struct wlr_surface *next)
{
	struct wlr_surface *cur = seat->keyboard_state.focused_surface;

	if (seat->drag)
		return;
	if (cur && next && wl_resource_get_client(cur->resource) == wl_resource_get_client(next->resource))
		return;	/* the same program: its menus are its own business */
	if (seat->pointer_state.grab != seat->pointer_state.default_grab)
		wlr_seat_pointer_end_grab(seat);
	if (seat->keyboard_state.grab != seat->keyboard_state.default_grab)
		wlr_seat_keyboard_end_grab(seat);
}

static void give_focus(struct wm_view *view, bool raise);

/* the tree of its Window Maker level: Sunken, normal or Floating */
static struct wlr_scene_tree *level_tree(struct wm_view *view)
{
	struct wm_server *server = view->server;

	return view->level > 0 ? server->windows_top : view->level < 0 ? server->windows_bottom : server->windows;
}

void view_focus(struct wm_view *view, struct wlr_surface *surface)
{
	(void)surface;
	give_focus(view, true);
}

/* the keyboard to it, where it is in the stack (FocusMode sloppy, CirculateRaise off) */
void view_focus_in_place(struct wm_view *view)
{
	give_focus(view, false);
}

/* the monitor a window is on: under its top left corner, else the pointer's */
static struct wlr_output *view_head(struct wm_view *view)
{
	struct wlr_output *head = wlr_output_layout_output_at(view->server->output_layout,
							     view->scene_tree->node.x + 1,
							     view->scene_tree->node.y + 1);

	if (head == NULL)
		head = wlr_output_layout_output_at(view->server->output_layout, view->server->cursor->x,
						   view->server->cursor->y);
	return head;
}

static void give_focus(struct wm_view *view, bool raise)
{
	struct wm_server *server;
	struct wlr_seat *seat;
	struct wlr_keyboard *keyboard;
	struct wm_view *other;

	if (view == NULL)
		return;
	server = view->server;
	seat = server->seat;
	/*
	 * Under the login screen the keyboard is its window's: the background
	 * it shows on each other monitor (a fullscreen window mapped after it,
	 * or clicked) never takes it, else nothing could be typed
	 */
	if (server->greeter && view->fullscreen && server->greeter_view && view != server->greeter_view &&
	    server->greeter_view->mapped)
		view = server->greeter_view;
	wl_list_for_each(other, &server->views, link)
		if (other != view)
			set_focused(other, false);
	/* raise: to the top of the scene and the front of the list */
	if (raise) {
		/*
		 * Only the window in use fills the screen over the Dock and the
		 * other windows: a fullscreen one left for another on its monitor
		 * (Alt+Tab, the Dock, a click) goes back to its level, still
		 * fullscreen, and comes over everything again when it gets the
		 * focus back. One left for a window on another monitor (a
		 * slideshow while its presenter console is used) stays over the
		 * Dock and the Clip, Always on Top or not.
		 */
		wl_list_for_each(other, &server->views, link)
			if (other != view && other->scene_tree->node.parent == server->fullscreen &&
			    view_head(other) == view_head(view))
				wlr_scene_node_reparent(&other->scene_tree->node, level_tree(other));
		if (view->fullscreen)
			wlr_scene_node_reparent(&view->scene_tree->node, server->fullscreen);
		view_raise(view);	/* one of a group: all of it in front */
	}
	set_focused(view, true);
	keyboard = wlr_seat_get_keyboard(seat);
	/* a layer surface holding the keyboard exclusively (slurp, a lock screen) keeps it */
	if (layer_keyboard_exclusive())
		return;
	if (view_surface(view) == NULL)
		return;
	view_end_popup_grab(seat, view_surface(view));
	if (keyboard && seat->keyboard_state.focused_surface != view_surface(view))
		wlr_seat_keyboard_notify_enter(seat, view_surface(view), keyboard->keycodes,
					       keyboard->num_keycodes, &keyboard->modifiers);
}

/* the window whose surfaces are under a point; NULL over frames and the background */
/*
 * What is under a point, in one look at the scene: the window whose
 * surface it is (its surface and the point on it), or else, in framed, the
 * window whose title bar or resize bar it is
 */
struct wm_view *view_hit(struct wm_server *server, double lx, double ly, struct wlr_surface **surface,
			 double *sx, double *sy, struct wm_view **framed)
{
	struct wlr_scene_node *node = wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
	struct wlr_scene_surface *scene_surface;
	struct wlr_scene_tree *tree;
	struct wm_view *view;

	if (framed)
		*framed = NULL;
	if (node && node->type == WLR_SCENE_NODE_RECT) {
		/* a selected window's outline over its edges (in its frame's tree, the only trees with
		 * data): the click is the window's under it */
		tree = node->parent;
		view = tree ? tree->node.data : NULL;
		if (view && view->sides_over && view->content)
			node = wlr_scene_node_at(&view->content->node, lx, ly, sx, sy);
	}
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER)
		return NULL;
	tree = node->parent;
	while (tree != NULL && tree->node.data == NULL)
		tree = tree->node.parent;
	view = tree ? tree->node.data : NULL;
	scene_surface = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (scene_surface) {
		*surface = scene_surface->surface;
		return view;
	}
	if (framed && view && ((view->title && node == &view->title->node) ||
			       (view->resizebar && node == &view->resizebar->node)))
		*framed = view;
	return NULL;
}

struct wm_view *view_at(struct wm_server *server, double lx, double ly, struct wlr_surface **surface,
			double *sx, double *sy)
{
	return view_hit(server, lx, ly, surface, sx, sy, NULL);
}

/* the window whose frame (title bar or resize bar) is under a point */
struct wm_view *view_frame_at(struct wm_server *server, double lx, double ly)
{
	struct wlr_surface *surface = NULL;
	struct wm_view *framed;
	double sx, sy;

	view_hit(server, lx, ly, &surface, &sx, &sy, &framed);
	return framed;
}

static void set_tile_state(struct wm_view *view, enum snap_zone zone);
static void set_maximized_state(struct wm_view *view);
static void fill_zone(struct wm_view *view, const struct wlr_box *area);

void view_begin_interactive(struct wm_view *view, enum cursor_mode mode, uint32_t edges)
{
	struct wm_server *server = view->server;
	struct wlr_box *geo = view_geometry(view);
	int th = frame_title_height(view);

	/* maximized and fullscreen windows move: restored once dragged far enough (view_drag_restore) */
	if (mode == CURSOR_RESIZE && (view->maximized || view->fullscreen || view->shaded || view_fixed_size(view)))
		return;
	if (mode == CURSOR_RESIZE && view->tile != SNAP_NONE)
		set_tile_state(view, SNAP_NONE);	/* resized by hand: no longer tiled */
	/* arranged: by hand from now on; moved, once it really goes (a click on the title only raises it) */
	if (mode == CURSOR_RESIZE)
		view_set_arranged(view, false);
	server->grab_loosen = mode == CURSOR_MOVE;
	/* resized, by any edge: its arrangement with it; moved, only MouseMod's drag takes it along (input.c) */
	arrange_grab_begin(mode == CURSOR_RESIZE ? view : NULL);
	/*
	 * DragMaximizedWindow: RestoreGeometry (ours, as GNOME: back to its size
	 * once dragged), Move (moved, still maximized), Unmaximize (moved at its
	 * size, no longer maximized), NoMove (it stays)
	 */
	if (mode == CURSOR_MOVE && view->maximized && !view->fullscreen) {
		const char *drag = defaults_string("DragMaximizedWindow", "RestoreGeometry");

		if (strcasecmp(drag, "NoMove") == 0)
			return;
		if (strcasecmp(drag, "Unmaximize") == 0) {
			view->maximized = false;
			set_maximized_state(view);
			frame_update(view);
		}
		if (strcasecmp(drag, "Move") == 0 || strcasecmp(drag, "Unmaximize") == 0) {
			server->grabbed_view = view;
			server->grab_mode = mode;
			server->grab_restore = false;
			server->grab_start_x = server->cursor->x;
			server->grab_start_y = server->cursor->y;
			wlr_seat_pointer_notify_clear_focus(server->seat);
			server->grab_x = server->cursor->x - view->scene_tree->node.x;
			server->grab_y = server->cursor->y - view->scene_tree->node.y;
			return;
		}
	}
	/* a resize the client had not drawn yet: this grab places the frame now; a place asked with
	 * it (a cascade turned by this click) kept for a move until the pointer really moves */
	if (mode == CURSOR_RESIZE)
		view_settle_place(view);
	if (mode == CURSOR_RESIZE || view->rz.edges != 0) {
		view->rz.following = false;
		view->rz.queued = false;
	}
	server->grabbed_view = view;
	server->grab_mode = mode;
	server->grab_restore = mode == CURSOR_MOVE && (view->maximized || view->fullscreen || view->tile != SNAP_NONE);
	server->grab_start_x = server->cursor->x;
	server->grab_start_y = server->cursor->y;
	/*
	 * The client loses the pointer for the whole grab: it never sees the
	 * release of the button that started it, and without a leave GTK would
	 * keep that button pressed and ignore the next clicks. The pointer
	 * enters again when the grab ends.
	 */
	wlr_seat_pointer_notify_clear_focus(server->seat);
	if (mode == CURSOR_MOVE) {
		int px, py;

		view_placed(view, &px, &py);	/* from where it goes: its new size drawn or not */
		server->grab_x = server->cursor->x - px;
		server->grab_y = server->cursor->y - py;
	} else {
		/* the window geometry in the layout: under the title bar */
		struct wlr_box box = { view->scene_tree->node.x, view->scene_tree->node.y + th, geo->width,
			geo->height };
		double bx = box.x + ((edges & WLR_EDGE_RIGHT) ? box.width : 0);
		double by = box.y + ((edges & WLR_EDGE_BOTTOM) ? box.height : 0);

		server->grab_x = server->cursor->x - bx;
		server->grab_y = server->cursor->y - by;
		server->grab_geobox = box;
		server->resize_edges = edges;
		view_set_resizing(view, true);
	}
}

/* Mod+Tab: the window behind (a miniaturized one comes back) */
void view_cycle(struct wm_server *server)
{
	struct wm_view *last = NULL, *v;

	/* the last one of this workspace */
	wl_list_for_each_reverse(v, &server->views, link)
		if (v->mapped && (v->omnipresent || v->workspace == workspace_current())) {
			last = v;
			break;
		}
	if (last == NULL)
		return;
	if (last->minimized)
		view_restore(last);
	view_focus(last, view_surface(last));
}

void view_close_focused(struct wm_server *server)
{
	struct wm_view *view;

	if (wl_list_empty(&server->views))
		return;
	view = wl_container_of(server->views.next, view, link);
	view_close(view);
}

/* the box of the output the frame is on */
static void output_box(struct wm_view *view, struct wlr_box *box, bool usable)
{
	struct wlr_output *output = view_head(view);

	wlr_output_layout_get_box(view->server->output_layout, output, box);
	/* maximized windows leave the dock free: the Workspaces Dock as their own workspace has it */
	if (usable)
		dock_usable_area_on(view->server, box, view->omnipresent ? workspace_current() : view->workspace);
}

static void save_geometry(struct wm_view *view)
{
	if (view->tile != SNAP_NONE)
		return;	/* the size before tiling stays the one to come back to */
	view->saved = *view_geometry(view);
	view->saved.x = view->scene_tree->node.x;
	view->saved.y = view->scene_tree->node.y;
}

static void place(struct wm_view *view);

/* back to the place and size before maximizing or going fullscreen; a
 * window that started maximized has none: cascaded, at the size it picks */
static void restore_geometry(struct wm_view *view)
{
	if (view->saved.width <= 0 || view->saved.height <= 0) {
		place(view);
		view_set_size(view, 0, 0);
		return;
	}
	wlr_scene_node_set_position(&view->scene_tree->node, view->saved.x, view->saved.y);
	view_set_size(view, view->saved.width, view->saved.height);
}

/* the whole output, under the title bar of server side frames */
static void fill_output(struct wm_view *view, bool with_title)
{
	struct wlr_box box;
	int th = with_title ? frame_title_height(view) : 0;

	output_box(view, &box, with_title);
	wlr_scene_node_set_position(&view->scene_tree->node, box.x, box.y);
	view_set_size(view, box.width, box.height - th);
}

/* what the client is told: maximized, fullscreen (xdg states, _NET_WM_STATE) */
static void set_maximized_state(struct wm_view *view)
{
	if (view->xsurface)
		xwayland_set_state(view);
	else
		wlr_xdg_toplevel_set_maximized(view->toplevel, view->maximized);
}

static void set_maximized(struct wm_view *view, bool want)
{
	if (want == view->maximized || (want && view_fixed_size(view)))
		return;
	sound_play(want ? "maximize" : "unmaximize");
	if (view->shaded)
		view_set_shaded(view, false);
	if (want) {
		if (!view->fullscreen)
			save_geometry(view);
		if (view->tile != SNAP_NONE)
			set_tile_state(view, SNAP_NONE);
		view->maximized = true;	/* no resize bar from now on */
		if (!view->fullscreen)
			fill_output(view, true);
	} else {
		view->maximized = false;
		if (!view->fullscreen)
			restore_geometry(view);
	}
	set_maximized_state(view);
	frame_update(view);
}

void view_set_maximized(struct wm_view *view, bool maximized)
{
	set_maximized(view, maximized);
}

/*
 * The monitor a window fills going fullscreen. One on the screen: the
 * monitor with its middle, as in Window Maker, whatever output the client
 * names (GLFW and SDL name their primary monitor: a game in a window on the
 * second monitor stays there). One not mapped yet: the output it asked for
 * (xdg_toplevel.set_fullscreen), else the one under the pointer.
 */
static struct wlr_output *fullscreen_head(struct wm_view *view)
{
	struct wlr_output_layout *layout = view->server->output_layout;
	struct wlr_output *head = NULL;

	if (view->mapped) {
		const struct wlr_box *g = view_geometry(view);
		double cx = view->scene_tree->node.x + g->width / 2.0;
		double cy = view->scene_tree->node.y + frame_title_height(view) + g->height / 2.0, nx, ny;

		wlr_output_layout_closest_point(layout, NULL, cx, cy, &nx, &ny);
		head = wlr_output_layout_output_at(layout, nx, ny);
	}
	if (head == NULL && view->toplevel && view->toplevel->requested.fullscreen_output &&
	    wlr_output_layout_get(layout, view->toplevel->requested.fullscreen_output))
		head = view->toplevel->requested.fullscreen_output;
	if (head == NULL)
		head = wlr_output_layout_output_at(layout, view->server->cursor->x, view->server->cursor->y);
	return head;
}

static void set_fullscreen(struct wm_view *view, bool want)
{
	if (want == view->fullscreen)
		return;
	if (view->shaded)
		view_set_shaded(view, false);
	if (want) {
		if (!view->maximized)
			save_geometry(view);
		if (view->tile != SNAP_NONE)
			set_tile_state(view, SNAP_NONE);
		struct wlr_output *head = fullscreen_head(view);

		view->fullscreen = true;	/* no frame */
		if (head) {
			struct wlr_box b;

			wlr_output_layout_get_box(view->server->output_layout, head, &b);
			if (!wlr_box_empty(&b))
				wlr_scene_node_set_position(&view->scene_tree->node, b.x, b.y);
		}
		fill_output(view, false);
		if (!view->mapped && view->toplevel) {
			/* the monitors not on yet: as large as its own will be, from its first picture */
			struct wlr_box b;

			if (output_planned_box(view->server, view->toplevel->requested.fullscreen_output, &b)) {
				wlr_scene_node_set_position(&view->scene_tree->node, b.x, b.y);
				view_set_size(view, b.width, b.height);
			}
		}
	} else {
		view->fullscreen = false;
		if (view->maximized)
			fill_output(view, true);	/* back to maximized */
		else if (!arrange_view_fullscreen(view))	/* one of a group: back to its place in it */
			restore_geometry(view);
	}
	if (view->xsurface)
		xwayland_set_state(view);
	else
		wlr_xdg_toplevel_set_fullscreen(view->toplevel, want);
	/* over the Dock and the Clip while it fills the screen, as in Window Maker */
	if (want) {
		wlr_scene_node_reparent(&view->scene_tree->node, view->server->fullscreen);
		wlr_scene_node_raise_to_top(&view->scene_tree->node);
	} else {
		view_set_level(view, view->level);
	}
	frame_update(view);
}

void view_set_fullscreen(struct wm_view *view, bool fullscreen)
{
	set_fullscreen(view, fullscreen);
}

/* a maximized window fills its room again, a tiled one its part of it */
void view_rearrange(struct wm_view *view)
{
	if (!view->mapped || view->fullscreen)
		return;
	if (view->maximized) {
		fill_output(view, true);
	} else if (view->tile != SNAP_NONE) {
		struct wlr_box box;

		output_box(view, &box, true);
		fill_zone(view, &box);
	}
}

/*
 * A fullscreen window fills its monitor: under the login screen the one its
 * window asked for, elsewhere the one it is on; none on yet: as it will be
 * (output_planned_box). False: no monitor placed.
 */
static bool fullscreen_box(struct wm_view *view, struct wlr_box *b)
{
	struct wm_server *server = view->server;
	struct wlr_output *head = NULL;

	if (output_planned_box(server, view->toplevel ? view->toplevel->requested.fullscreen_output : NULL, b))
		return true;
	if (server->greeter && view->toplevel && view->toplevel->requested.fullscreen_output &&
	    wlr_output_layout_get(server->output_layout, view->toplevel->requested.fullscreen_output))
		head = view->toplevel->requested.fullscreen_output;
	if (head == NULL)
		head = fullscreen_head(view);
	if (head == NULL)
		return false;
	wlr_output_layout_get_box(server->output_layout, head, b);
	return !wlr_box_empty(b);
}

/*
 * The monitors changed (one came, went, another mode): a fullscreen window
 * fills its monitor again. One made before any monitor was placed (the
 * login screen, started while the monitors wait for their background) was
 * told no size at all: it gets the monitor's now, or as it is shown
 * (fullscreen_mapped) when it has not drawn yet.
 */
void view_arrange_fullscreen(struct wm_server *server)
{
	struct wm_view *view;

	wl_list_for_each(view, &server->views, link) {
		struct wlr_box b;

		if (!view->mapped || !view->fullscreen || !fullscreen_box(view, &b))
			continue;
		wlr_scene_node_set_position(&view->scene_tree->node, b.x, b.y);
		view_set_size(view, b.width, b.height);
		frame_update(view);
	}
}

/*
 * A fullscreen window just shown: the monitors may have changed between the
 * size it was told and its first picture (the login screen drawing a new
 * background while the monitor comes on), out of view_arrange_fullscreen's
 * sight: drawn at another size than its monitor's, it is told that one.
 */
static void fullscreen_mapped(struct wm_view *view)
{
	const struct wlr_box *g = view_geometry(view);
	struct wlr_box b;

	if (view->toplevel == NULL || !fullscreen_box(view, &b) || (g->width == b.width && g->height == b.height))
		return;
	wlr_scene_node_set_position(&view->scene_tree->node, b.x, b.y);
	view_set_size(view, b.width, b.height);
}

/* the room for maximized windows changed (the dock hides, or not): they fill it again, tiled ones their part,
 * the arranged groups theirs (arrange.c) */
void view_arrange_maximized(struct wm_server *server)
{
	struct wm_view *view;

	wl_list_for_each(view, &server->views, link)
		view_rearrange(view);
	arrange_area_changed(server);	/* the arranged groups too, each in the new room */
}

/* another workspace shown, its Workspaces Dock another place: the windows on every workspace follow */
void view_arrange_omnipresent(struct wm_server *server)
{
	struct wm_view *view;

	wl_list_for_each(view, &server->views, link)
		if (view->omnipresent)
			view_rearrange(view);
}

void view_toggle_maximized(struct wm_view *view)
{
	if (arrange_toggle_maximized(view))
		return;	/* one of a cascade: the whole cascade fills the room */
	set_maximized(view, !view->maximized);
}

void view_toggle_fullscreen(struct wm_view *view)
{
	set_fullscreen(view, !view->fullscreen);
}

/* --- tiling: halves and quarters of the screen (snap.c drags windows there) -- */

/*
 * The space between tiled windows (WindowSnapGap, 4 pixels): the workspace
 * shows in it, so two terminals side by side do not run into each other.
 * Half of it on each side of the line between two zones; none at the
 * edges of the screen.
 */
static int tile_gap(void)
{
	int gap = defaults_int("WindowSnapGap", 4);

	return gap < 0 ? 0 : gap > 64 ? 64 : gap;
}

/* the frame box of a zone of an area (the usable box of an output) */
void view_zone_box(enum snap_zone zone, const struct wlr_box *area, struct wlr_box *out)
{
	int gap = tile_gap(), hw = area->width / 2, hh = area->height / 2;
	int before = gap / 2, after = gap - gap / 2;	/* of the middle line */

	*out = *area;
	if (zone == SNAP_RIGHT || zone == SNAP_TOP_RIGHT || zone == SNAP_BOTTOM_RIGHT) {
		out->x += hw + after;
		out->width -= hw + after;
	} else if (zone == SNAP_LEFT || zone == SNAP_TOP_LEFT || zone == SNAP_BOTTOM_LEFT) {
		out->width = hw - before;
	}
	if (zone == SNAP_BOTTOM_LEFT || zone == SNAP_BOTTOM_RIGHT || zone == SNAP_BOTTOM) {
		out->y += hh + after;
		out->height -= hh + after;
	} else if (zone == SNAP_TOP_LEFT || zone == SNAP_TOP_RIGHT || zone == SNAP_TOP) {
		out->height = hh - before;
	}
}

/* tiled on every edge, as GNOME tells its clients (they drop shadows and round corners) */
static uint32_t zone_edges(enum snap_zone zone)
{
	return zone == SNAP_NONE ? WLR_EDGE_NONE : WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
}

static void set_tile_state(struct wm_view *view, enum snap_zone zone)
{
	view->tile = zone;
	/* the tiled states came with version 2 of xdg_wm_base */
	if (view->toplevel && wl_resource_get_version(view->toplevel->resource) >= 2)
		wlr_xdg_toplevel_set_tiled(view->toplevel, zone_edges(zone));
}

/*
 * Arranged among others (arrange.c): told it is tiled, as a window in a zone
 * is, so it takes the whole of its part (a terminal does not round it down to
 * its rows and columns); no zone of its own. Moved or resized by hand: not any
 * more.
 */
void view_set_arranged(struct wm_view *view, bool arranged)
{
	if (view->tile == SNAP_NONE && view->toplevel && wl_resource_get_version(view->toplevel->resource) >= 2)
		wlr_xdg_toplevel_set_tiled(view->toplevel, arranged ? zone_edges(SNAP_LEFT) : WLR_EDGE_NONE);
}

/*
 * Window Maker's Maximus: the frame grows on each side up to the nearest
 * window of the workspace in its way, or the edge of the area.
 */
static void maximus_box(struct wm_view *view, const struct wlr_box *area, const struct wlr_box *from,
			struct wlr_box *out)
{
	int left = area->x, top = area->y, right = area->x + area->width, bottom = area->y + area->height;
	int fx2 = from->x + from->width, fy2 = from->y + from->height;
	struct wm_view *o;

	wl_list_for_each(o, &view->server->views, link) {
		struct wlr_box b;
		int bx2, by2;

		if (o == view || !o->mapped || o->minimized || !view_on_screen(o))
			continue;
		b = view_frame_box(o);
		bx2 = b.x + b.width;
		by2 = b.y + b.height;
		if (b.y < fy2 && by2 > from->y) {	/* beside it */
			if (bx2 <= from->x && bx2 > left)
				left = bx2;
			if (b.x >= fx2 && b.x < right)
				right = b.x;
		}
		if (b.x < fx2 && bx2 > from->x) {	/* above or under it */
			if (by2 <= from->y && by2 > top)
				top = by2;
			if (b.y >= fy2 && b.y < bottom)
				bottom = b.y;
		}
	}
	out->x = left;
	out->y = top;
	out->width = right - left;
	out->height = bottom - top;
}

/* the frame box of the window's zone: the keyboard's zones keep a side of the size before */
static void view_zone_frame(struct wm_view *view, const struct wlr_box *area, struct wlr_box *b)
{
	int side = frame_side_width(view);
	struct wlr_box s = { view->saved.x - side, view->saved.y, view->saved.width + 2 * side,
		view->saved.height + frame_title_height(view) + frame_resize_height(view) };

	switch (view->tile) {
	case SNAP_HMAX:
		*b = s;
		b->x = area->x;
		b->width = area->width;
		break;
	case SNAP_VMAX:
		*b = s;
		b->y = area->y;
		b->height = area->height;
		break;
	case SNAP_MAXIMUS:
		maximus_box(view, area, &s, b);
		break;
	default:
		view_zone_box(view->tile, area, b);
		break;
	}
}

/* the window in its zone of an area: the frame fills it, title, resize bar and sides included */
static void fill_zone(struct wm_view *view, const struct wlr_box *area)
{
	struct wlr_box b;
	int h, side = frame_side_width(view), w;

	view_zone_frame(view, area, &b);
	h = b.height - frame_title_height(view) - frame_resize_height(view);
	w = b.width - 2 * side;
	wlr_scene_node_set_position(&view->scene_tree->node, b.x + side, b.y);
	view_set_size(view, w > 1 ? w : 1, h > 1 ? h : 1);
}

/* the frame in the layout: title bar, window, resize bar, and the sides along it */
struct wlr_box view_frame_box(struct wm_view *view)
{
	struct wlr_box *geo = view_geometry(view);
	int side = frame_side_width(view);
	struct wlr_box b = { view->scene_tree->node.x - side, view->scene_tree->node.y, geo->width + 2 * side,
		frame_title_height(view) + (view->shaded ? 0 : geo->height + frame_resize_height(view)) };

	return b;
}

/* a half or a quarter of an area, or the whole of it maximized */
void view_tile(struct wm_view *view, enum snap_zone zone, const struct wlr_box *area)
{
	if (zone == SNAP_NONE || view->fullscreen || view_fixed_size(view))
		return;
	if (zone == SNAP_MAXIMIZE) {
		/* on the output the pointer chose, not the one under the frame's corner */
		set_maximized(view, true);
		wlr_scene_node_set_position(&view->scene_tree->node, area->x, area->y);
		view_set_size(view, area->width, area->height - frame_title_height(view));
		return;
	}
	if (view->maximized)
		set_maximized(view, false);
	if (view->shaded)
		view_set_shaded(view, false);
	if (view->tile == SNAP_NONE) {
		save_geometry(view);
		sound_play("maximize");
	}
	set_tile_state(view, zone);
	fill_zone(view, area);
	frame_update(view);
}

/* back to the size and place before it was tiled */
void view_untile(struct wm_view *view)
{
	if (view->tile == SNAP_NONE)
		return;
	set_tile_state(view, SNAP_NONE);
	restore_geometry(view);
	sound_play("unmaximize");
	frame_update(view);
}

/* Window Maker's maximize keys: a second press brings the window back */
void view_toggle_tile(struct wm_view *view, enum snap_zone zone)
{
	struct wlr_box area;

	if (view == NULL || view->fullscreen || view_fixed_size(view))
		return;
	if (zone == SNAP_MAXIMIZE) {
		view_toggle_maximized(view);
		return;
	}
	if (view->tile == zone) {
		view_untile(view);
		return;
	}
	output_box(view, &area, true);
	view_tile(view, zone, &area);
}

/* in the middle of its monitor (Window Maker's CenterKey) */
void view_center(struct wm_view *view)
{
	struct wlr_box area, f;

	if (view == NULL || view->fullscreen || view->maximized)
		return;
	view_untile(view);
	output_box(view, &area, true);
	f = view_frame_box(view);
	wlr_scene_node_set_position(&view->scene_tree->node, area.x + (area.width - f.width) / 2 + frame_side_width(view),
				   area.y + (area.height - f.height) / 2);
	frame_update(view);
}

/* over or under the other windows of its level, the focus kept where it is */
void view_raise(struct wm_view *view)
{
	if (view == NULL)
		return;
	if (arrange_raise_group(view))
		return;	/* one of a group: all of it in front */
	wlr_scene_node_raise_to_top(&view->scene_tree->node);
	wl_list_remove(&view->link);
	wl_list_insert(&view->server->views, &view->link);
}

void view_lower(struct wm_view *view)
{
	if (view == NULL)
		return;
	wlr_scene_node_lower_to_bottom(&view->scene_tree->node);
	wl_list_remove(&view->link);
	wl_list_insert(view->server->views.prev, &view->link);
}

/* the topmost of its level: down under the others; else up over them */
void view_raise_lower(struct wm_view *view)
{
	struct wlr_scene_node *n;

	if (view == NULL)
		return;
	n = &view->scene_tree->node;
	if (n->link.next == &n->parent->children)	/* the last child is drawn on top */
		view_lower(view);
	else
		view_raise(view);
}

/*
 * A maximized, fullscreen or tiled window dragged away: back to its size
 * before, under the pointer at the same place of its title bar, as GNOME.
 */
void view_drag_restore(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_box *geo = view_geometry(view);
	double frac = geo->width > 0 ? (server->grab_start_x - view->scene_tree->node.x) / geo->width : 0.5;
	int width = view->saved.width > 0 ? view->saved.width : geo->width / 2;
	int th, offset = (int)server->grab_y;
	bool was_fullscreen = view->fullscreen;

	frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
	if (view->fullscreen)
		set_fullscreen(view, false);
	if (view->maximized)
		set_maximized(view, false);
	if (view->tile != SNAP_NONE) {
		set_tile_state(view, SNAP_NONE);
		restore_geometry(view);
		frame_update(view);
	}
	th = frame_title_height(view);
	/* where it was held in the title bar; from a fullscreen window: the middle of it */
	if (was_fullscreen || offset < 0 || (th > 0 && offset >= th))
		offset = th / 2;
	server->grab_x = frac * width;
	server->grab_y = offset;
	wlr_scene_node_set_position(&view->scene_tree->node, (int)(server->cursor->x - server->grab_x),
				    (int)(server->cursor->y - server->grab_y));
}

/*
 * Shaded: only the title bar (Window Maker's Shade), for the frames that
 * are ours. The window rolls up under its title bar and down again, as
 * Window Maker's shade animation: ShadeSpeed (ultrafast, fast, medium,
 * slow, ultraslow; fast as Window Maker), none with DisableAnimations.
 * ShadeStyle: Roll (the window slides up under its title bar, its bottom
 * part last) or Blind (the window stays, its bottom edge rises to the
 * title bar as a blind pulled up, its top part last).
 */
#define SHADE_FRAME_MS 10

static int shade_duration(void)
{
	if (defaults_bool("DisableAnimations", false))
		return 0;
	return WMShadeDuration(defaults_string("ShadeSpeed", "fast"));
}

static bool shade_blind(void)
{
	return strcasecmp(defaults_string("ShadeStyle", "Roll"), "Blind") == 0;
}

/*
 * The window with only part of it showing just under the title bar, the
 * resize bar under it: its bottom part (Roll) or its top part (Blind).
 */
static void shade_layout(struct wm_view *view, int shown)
{
	struct wlr_box *geo = view_geometry(view);
	int th = frame_title_height(view), hidden = geo->height - shown;
	bool blind = shade_blind();
	struct wlr_box clip = { geo->x, geo->y + (blind ? 0 : hidden), geo->width, shown };

	wlr_scene_node_set_enabled(&view->content->node, shown > 0);
	wlr_scene_node_set_position(&view->content->node, 0, blind ? th : th - hidden);
	if (shown > 0)
		wlr_scene_subsurface_tree_set_clip(&view->content->node, &clip);
	if (view->resizebar && !view->maximized && frame_bottom_height(view) > 0) {
		wlr_scene_node_set_position(&view->resizebar->node, -frame_side_width(view), th + shown);
		wlr_scene_node_set_enabled(&view->resizebar->node, true);
	}
	{
		int rh = view->resizebar && !view->maximized ? frame_bottom_height(view) : 0;

		frame_sides(view, th + shown + rh, rh);
	}
}

/* frame_update laid the frame out for the end state: the animation keeps its own */
void view_shade_frame(struct wm_view *view)
{
	if (view->shading.running)
		shade_layout(view, view->shading.shown);
}

static void shade_finish(struct wm_view *view)
{
	view->shading.running = false;
	if (view->shading.timer)
		wl_event_source_timer_update(view->shading.timer, 0);
	wlr_scene_subsurface_tree_set_clip(&view->content->node, NULL);
	wlr_scene_node_set_enabled(&view->content->node, !view->shaded);
	frame_update(view);
}

static int shade_step(void *data)
{
	struct wm_view *view = data;
	struct timespec now;
	double t, e;
	int full = view_geometry(view)->height;

	clock_gettime(CLOCK_MONOTONIC, &now);
	t = ((now.tv_sec - view->shading.started.tv_sec) * 1000.0 +
	     (now.tv_nsec - view->shading.started.tv_nsec) / 1e6) / shade_duration();
	if (t >= 1 || full <= 0) {
		shade_finish(view);
		return 0;
	}
	e = WMEaseInOut(t);	/* smooth at both ends */
	view->shading.shown = (int)(full * (view->shaded ? 1 - e : e));
	shade_layout(view, view->shading.shown);
	wl_event_source_timer_update(view->shading.timer, SHADE_FRAME_MS);
	return 0;
}

void view_set_shaded(struct wm_view *view, bool shaded)
{
	if (shaded == view->shaded || (shaded && (!view->ssd || view->fullscreen)))
		return;
	view->shaded = shaded;
	if (shaded)
		sound_play("shade");
	if (shade_duration() > 0 && view->mapped && view_geometry(view)->height > 0) {
		/* from where a running animation is, or from the whole window (none of it) */
		if (!view->shading.running)
			view->shading.shown = shaded ? view_geometry(view)->height : 0;
		view->shading.running = true;
		clock_gettime(CLOCK_MONOTONIC, &view->shading.started);
		if (view->shading.timer == NULL)
			view->shading.timer = wl_event_loop_add_timer(wl_display_get_event_loop(view->server->display),
								      shade_step, view);
		/* a reversed animation starts where the other one was */
		if (view->shading.timer) {
			double done = (double)view->shading.shown / view_geometry(view)->height;
			long back = (long)(shade_duration() * (shaded ? 1 - done : done) * 1e6);

			view->shading.started.tv_sec -= back / 1000000000L;
			view->shading.started.tv_nsec -= back % 1000000000L;
			if (view->shading.started.tv_nsec < 0) {
				view->shading.started.tv_nsec += 1000000000L;
				view->shading.started.tv_sec--;
			}
			frame_update(view);
			shade_step(view);
		} else {
			shade_finish(view);
		}
	} else {
		view->shading.running = false;
		wlr_scene_node_set_enabled(&view->content->node, !shaded);
		frame_update(view);
	}
	winmenu_windows_changed(view->server);
}

/*
 * Window Maker's levels: kept on top of the normal windows (Floating) or
 * under them (Sunken); raising stays inside the level.
 */
void view_set_level(struct wm_view *view, int level)
{
	view->level = level > 0 ? 1 : level < 0 ? -1 : 0;
	/* a fullscreen window in use stays over everything; its level counts once it is left */
	if (view->fullscreen && view->scene_tree->node.parent == view->server->fullscreen)
		return;
	wlr_scene_node_reparent(&view->scene_tree->node, level_tree(view));
	wlr_scene_node_raise_to_top(&view->scene_tree->node);
}

/* brought back from miniaturized or shaded, raised and focused (the window list, the dock) */
void view_activate(struct wm_view *view)
{
	if (!view->omnipresent && view->workspace != workspace_current())
		workspace_switch(view->server, view->workspace);
	if (view->minimized)
		view_restore(view);
	view_focus(view, view_surface(view));
}

/*
 * Window Maker's iconification (IconificationStyle, effects.c): the window
 * goes to its application's icon in the Dock, the Workspaces Dock or the
 * icon yard as an outline, and comes back from it the same way, shown when
 * the outline gets there.
 */
static void revealed(void *data)
{
	struct wm_view *view = data;

	view->revealing = false;
	view_update_visibility(view);
}

/* miniaturize: out of sight, to its icon */
void view_minimize(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_box from = view_frame_box(view), icon;

	if (view->revealing) {
		effects_forget(view);
		view->revealing = false;
	} else if (view->mapped && !view->minimized && view_on_screen(view) && dock_icon_box(view, &icon)) {
		effects_iconify(&from, &icon, NULL, NULL);
	}
	view->minimized = true;
	if (view->xsurface)
		xwayland_set_state(view);
	sound_play("minimize");
	set_focused(view, false);
	winmenu_windows_changed(server);
	view_update_visibility(view);
	/* to the back of the list; the next window gets the focus */
	wl_list_remove(&view->link);
	wl_list_insert(server->views.prev, &view->link);
	arrange_view_minimized(view);	/* its group: the others close up */
	workspace_focus_top(server);
}

void view_restore(struct wm_view *view)
{
	struct wlr_box icon, to;

	if (view->minimized) {
		int px, py;

		sound_play("restore");
		view->minimized = false;
		if (view->xsurface)
			xwayland_set_state(view);
		arrange_view_minimized(view);	/* its group: back to its place, the others make room */
		/* where it goes: its new place and size, drawn or not */
		to = view_frame_box(view);
		view_placed(view, &px, &py);
		to.x += px - view->scene_tree->node.x;
		to.y += py - view->scene_tree->node.y;
		if (view->rz.following && view->rz.edges == 0) {
			to.width = view->rz.want.width + 2 * frame_side_width(view);
			to.height = view->rz.want.height + frame_title_height(view) + frame_resize_height(view);
		}
		if (view->mapped && view_on_screen(view) && dock_icon_box(view, &icon) &&
		    effects_iconify(&icon, &to, revealed, view))
			view->revealing = true;
	}
	view_update_visibility(view);
	winmenu_windows_changed(view->server);
}

/* --- toplevels ----------------------------------------------------------- */

/*
 * Where a new window goes (Window Maker's WindowPlacement), inside the
 * usable part of the output under the pointer:
 *   cascade   each one a step down and right of the one before (the default)
 *   center    the middle of the output
 *   random    anywhere it fits whole
 * Window Maker's auto, smart and manual are cascade for now.
 * A dialog goes over the middle of its window; a modal one without a
 * window (xdg-dialog) over the middle of the output.
 */
/* how much of a box the other windows on the screen cover */
static long overlap(struct wm_view *view, int x, int y, int w, int h)
{
	struct wm_view *o;
	long sum = 0;

	wl_list_for_each(o, &view->server->views, link) {
		struct wlr_box b, a = { x, y, w, h }, i;

		if (o == view || !o->mapped || o->minimized || !view_on_screen(o))
			continue;
		b = view_frame_box(o);
		if (wlr_box_intersection(&i, &a, &b))
			sum += (long)i.width * i.height;
	}
	return sum;
}

/*
 * Window Maker's smart placement: the first place, from the top left,
 * where it covers no other window; else where it covers the least.
 * False when it would cover some (auto then cascades).
 */
static bool place_smart(struct wm_view *view, const struct wlr_box *box, int fw, int fh, int *px, int *py)
{
	long best = -1;
	int x, y;

	for (y = box->y; y + fh <= box->y + box->height || y == box->y; y += 16)
		for (x = box->x; x + fw <= box->x + box->width || x == box->x; x += 16) {
			long o = overlap(view, x, y, fw, fh);

			if (best < 0 || o < best) {
				best = o;
				*px = x;
				*py = y;
				if (o == 0)
					return true;
			}
		}
	return best == 0;
}

/*
 * The monitor a new window opens on: a dialog on its window's; else the
 * Monitor of its docked application (the tile's menu), else
 * NewWindowMonitor: Pointer (the one under the pointer, the default),
 * Primary, or a monitor by its connector (the pointer's when it is not
 * connected).
 */
static struct wlr_output *placement_output(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_output *under = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
							       server->cursor->y);
	const char *want;
	struct wm_output *o;

	if (view_parent(view)) {
		struct wm_view *owner = view_parent(view);

		if (owner->mapped) {
			struct wlr_box b = view_frame_box(owner);
			struct wlr_output *w = wlr_output_layout_output_at(server->output_layout, b.x + b.width / 2.0,
									   b.y + b.height / 2.0);

			if (w)
				return w;
		}
	}
	want = dock_window_monitor(view);
	if (want == NULL)
		want = defaults_string("NewWindowMonitor", "Pointer");
	if (*want == 0 || strcasecmp(want, "Pointer") == 0)
		return under;
	if (strcasecmp(want, "Primary") == 0) {
		o = output_primary(server);
		return o && o->wlr_output->enabled ? o->wlr_output : under;
	}
	wl_list_for_each(o, &server->outputs, link)
		if (o->wlr_output->enabled && output_named(o->wlr_output, want))
			return o->wlr_output;
	return under;
}

/* a frame of fw x fh moved back inside box: the top left kept in when it is bigger */
static void move_inside(const struct wlr_box *box, int fw, int fh, int *x, int *y)
{
	if (*x + fw > box->x + box->width)
		*x = box->x + box->width - fw;
	if (*y + fh > box->y + box->height)
		*y = box->y + box->height - fh;
	if (*x < box->x)
		*x = box->x;
	if (*y < box->y)
		*y = box->y;
}

static void place(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_output *output = placement_output(view);
	const char *mode = defaults_string("WindowPlacement", "cascade");
	struct wlr_box box;
	struct wlr_box *geo = view_geometry(view);
	int step = 24, x, y, fw, fh, extra = frame_title_height(view) + frame_resize_height(view);
	int side = frame_side_width(view);

	wlr_output_layout_get_box(server->output_layout, output, &box);
	dock_usable_area(server, &box);
	/* WindowPlaceOrigin: where placing starts, "(x, y)" from the top left of the free space */
	{
		int ox = 0, oy = 0;

		if (sscanf(defaults_string("WindowPlaceOrigin", "(0, 0)"), " (%d , %d )", &ox, &oy) == 2 && ox >= 0 &&
		    oy >= 0 && ox < box.width / 2 && oy < box.height / 2) {
			box.x += ox;
			box.y += oy;
			box.width -= ox;
			box.height -= oy;
		}
	}
	/* the whole frame on the output: made smaller when the client asked
	 * for more than the output has */
	fw = geo->width + 2 * side;
	fh = geo->height + extra;
	if (fw > box.width || fh > box.height) {
		fw = fw > box.width ? box.width : fw;
		fh = fh > box.height ? box.height : fh;
		if (fw - 2 * side > 0 && fh - extra > 0)
			view_set_size(view, fw - 2 * side, fh - extra);
	}
	{
		/* a dockapp's own window (waycalendar's month): beside its tile, clear of the docks */
		if (dock_place_near_owner(view, &box, fw, fh, &x, &y))
			goto inside;
	}
	if (view_parent(view) && strcasecmp(mode, "manual") != 0) {
		/* a dialog over the middle of its window, as wmaker places transients */
		struct wm_view *owner = view_parent(view);

		if (owner && owner->mapped) {
			struct wlr_box ob = view_frame_box(owner);

			x = ob.x + (ob.width - fw) / 2;
			y = ob.y + (ob.height - fh) / 2;
			goto inside;
		}
	}
	if (view->toplevel && strcasecmp(mode, "manual") != 0) {
		/* a modal dialog without its window (xdg-dialog; an authentication
		 * asked by another program): over the middle of the output, whatever
		 * the placement of windows */
		struct wlr_xdg_dialog_v1 *dialog = wlr_xdg_dialog_v1_try_from_wlr_xdg_toplevel(view->toplevel);

		if (dialog && dialog->modal) {
			x = box.x + (box.width - fw) / 2;
			y = box.y + (box.height - fh) / 2;
			goto inside;
		}
	}
	if (strcasecmp(mode, "smart") == 0) {
		place_smart(view, &box, fw, fh, &x, &y);
	} else if (strcasecmp(mode, "auto") == 0 && place_smart(view, &box, fw, fh, &x, &y)) {
		/* auto: smart where it covers nothing, else cascaded */
	} else if (strcasecmp(mode, "manual") == 0) {
		/* under the pointer; it follows the pointer until a click (toplevel_map) */
		x = (int)server->cursor->x - fw / 2;
		y = (int)server->cursor->y - PLACE_POINTER_Y;
		server->placing = view;
	} else if (strcasecmp(mode, "center") == 0) {
		x = box.x + (box.width - fw) / 2;
		y = box.y + (box.height - fh) / 2;
	} else if (strcasecmp(mode, "random") == 0) {
		static bool seeded;

		if (!seeded) {
			srand((unsigned)time(NULL));
			seeded = true;
		}
		x = box.x + (box.width > fw ? rand() % (box.width - fw + 1) : 0);
		y = box.y + (box.height > fh ? rand() % (box.height - fh + 1) : 0);
	} else {
		x = box.x + 32 + (server->cascade % 10) * step;
		/* beside the Clip at the top left corner, not under it */
		if (clip_at(box.x + 1, box.y + 1))
			x += clip_tile_size();
		y = box.y + 32 + (server->cascade % 10) * step;
		server->cascade++;
	}
inside:
	move_inside(&box, fw, fh, &x, &y);
	wlr_scene_node_set_position(&view->scene_tree->node, x + side, y);
}

/*
 * A window that asked to be moved before it was shown (a menu of a program
 * torn off by its title): under the pointer, its title there, inside the
 * output the pointer is on; it then follows the pointer (view_mapped).
 */
static void place_under_pointer(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_output *output = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
								 server->cursor->y);
	struct wlr_box box, *geo = view_geometry(view);
	int side = frame_side_width(view);
	int fw = geo->width + 2 * side, fh = geo->height + frame_title_height(view) + frame_resize_height(view);
	int x = (int)server->cursor->x - fw / 2, y = (int)server->cursor->y - PLACE_POINTER_Y;

	if (output == NULL)
		output = placement_output(view);
	if (output) {
		wlr_output_layout_get_box(server->output_layout, output, &box);
		move_inside(&box, fw, fh, &x, &y);
	}
	wlr_scene_node_set_position(&view->scene_tree->node, x + side, y);
}

/*
 * A window back inside the usable part of its output, clear of the Dock,
 * the Clip and the icon yard: one the program placed itself (where it asked),
 * one its program grew, a new one once its application's icon is in the
 * yard (placed before the icon came, it may cover the line the yard now
 * keeps free). Made smaller when it is wider or taller than that part.
 */
static void send_bounds(struct wm_view *view);

static void keep_inside(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_box frame = view_frame_box(view), box;
	struct wlr_output *output = wlr_output_layout_output_at(server->output_layout, frame.x + frame.width / 2.0,
								 frame.y + frame.height / 2.0);
	int side = frame_side_width(view), extra = frame_title_height(view) + frame_resize_height(view);

	if (output == NULL)
		output = placement_output(view);
	if (output == NULL)
		return;
	wlr_output_layout_get_box(server->output_layout, output, &box);
	dock_usable_area_on(server, &box, view->omnipresent ? workspace_current() : view->workspace);
	if (box.width <= 0 || box.height <= 0)
		return;
	if (frame.width > box.width || frame.height > box.height) {
		frame.width = frame.width > box.width ? box.width : frame.width;
		frame.height = frame.height > box.height ? box.height : frame.height;
		if (frame.width - 2 * side > 0 && frame.height - extra > 0)
			view_set_size(view, frame.width - 2 * side, frame.height - extra);
	}
	move_inside(&box, frame.width, frame.height, &frame.x, &frame.y);
	wlr_scene_node_set_position(&view->scene_tree->node, frame.x + side, frame.y);
}

void view_mapped(struct wm_view *view)
{
	view->mapped = true;
	sound_play("new");
	if (view->order == 0) {
		static unsigned mapped;

		view->order = ++mapped;
		view->workspace = workspace_current();
		/* OpenTransientOnOwnerWorkspace (NO): a dialog where its window is */
		if (view_parent(view) && defaults_bool("OpenTransientOnOwnerWorkspace", false)) {
			struct wm_view *owner = view_parent(view);

			if (owner && owner->workspace != view->workspace) {
				view->workspace = owner->workspace;
				view_rearrange(view);	/* opened maximized: the room of that one */
			}
		}
	}
	wl_list_insert(&view->server->views, &view->link);
	/* restored by its session: on the workspace it was on */
	if (view->restored_workspace) {
		view->restored_workspace = false;
		if (workspace_open_on(view, view->restored_state.workspace, view->restored_state.omnipresent) &&
		    view->maximized)
			view_rearrange(view);	/* the room the Workspaces Dock leaves there */
		/* miniaturized: its icon at once, out of sight, at the back of the list (view_minimize
		 * without the way to its icon: never shown) */
		if (view->restored_state.minimized) {
			view->minimized = true;
			wl_list_remove(&view->link);
			wl_list_insert(view->server->views.prev, &view->link);
		}
	}
	/* a window that opened maximized or fullscreen is in place already, one
	 * the program placed itself where it asked (inside the usable area) */
	if (!view->maximized && !view->fullscreen) {
		if (view->move_on_map)
			place_under_pointer(view);
		else if (view->restored_place)	/* where its session had it (kept inside below) */
			wlr_scene_node_set_position(&view->scene_tree->node, view->restored_state.box.x,
						    view->restored_state.box.y);
		else if (view->x.keep_position)
			keep_inside(view);
		else
			place(view);
	}
	view->restored_place = false;
	/* its application's icon comes now: the icon yard's line, if it makes one, kept free */
	dock_refresh(view->server);
	/* one that opened maximized fills its room again: sized before it was shown, its title
	 * bar may have come since, the docks' room changed (neither reached it unmapped) */
	if (view->maximized)
		view_rearrange(view);
	else if (!view->fullscreen && !view->move_on_map && view->server->placing != view)
		keep_inside(view);
	if (view->fullscreen)
		fullscreen_mapped(view);
	arrange_view_mapped(view);	/* its program's window remade: back to the place it left in a group */
	if (view->xsurface)
		xwayland_configure(view);
	else
		send_bounds(view);	/* now on its output */
	frame_update(view);
	dock_app_started(view);
	if (!view_on_screen(view)) {
		/*
		 * On another workspace (restored there by its session, a dialog of
		 * a window there) or miniaturized (restored so): out of sight until
		 * it is shown, the keyboard and the top of the stack left to the
		 * windows shown here
		 */
		view_update_visibility(view);
		view->move_on_map = false;
		if (view->server->placing == view)
			view->server->placing = NULL;
	} else {
		{
			/* WindowBirthZoom: it grows from its middle */
			struct wlr_box box = view_frame_box(view);

			effects_birth(&box);
		}
		if (view->server->greeter && view->server->greeter_view == NULL)
			view->server->greeter_view = view;	/* the login screen's own window comes first */
		/* AutoFocus (YES): a new window gets the keyboard; else it only comes on top */
		if (defaults_bool("AutoFocus", true))
			view_focus(view, view_surface(view));
		else
			view_raise(view);
		/*
		 * Moved before it was shown: it follows the pointer, until the button
		 * comes up when it is still held (dragged off), else until a click
		 */
		if (view->move_on_map) {
			view->move_on_map = false;
			if (view->server->grab_mode == CURSOR_PASSTHROUGH && view->server->placing == NULL) {
				if (view->server->seat->pointer_state.button_count == 0)
					view->server->placing = view;
				view_begin_interactive(view, CURSOR_MOVE, 0);
			}
		}
		/* WindowPlacement manual: the window follows the pointer until a click */
		else if (view->server->placing == view)
			view_begin_interactive(view, CURSOR_MOVE, 0);
	}
	winmenu_windows_changed(view->server);
	shot_view_mapped(view);
	workspace_map_view_shown(view);
}

static void toplevel_map(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, map);

	(void)data;
	view_mapped(view);
}

void view_unmapped(struct wm_view *view)
{
	struct wm_server *server = view->server;

	toplevelsession_view_unmapped(view);	/* its state kept by its session, as it is still shown */
	sound_play("close");
	view->mapped = false;
	workspace_map_view_gone(view);	/* carried in the workspace map */
	if (view->revealing) {
		effects_forget(view);
		view->revealing = false;
	}
	view->focused = false;
	view->rz.following = false;
	view->rz.queued = false;
	if (view == server->grabbed_view) {
		snap_cancel();
		server->grab_mode = CURSOR_PASSTHROUGH;
		server->grabbed_view = NULL;
	}
	if (server->button_view == view)
		server->button_view = NULL;
	if (server->title_click_view == view)
		server->title_click_view = NULL;
	switcher_view_gone(server, view);
	winmenu_view_gone(server, view);
	workspace_view_gone(view);
	keys_view_gone(view);
	arrange_view_gone(view);
	osk_view_gone(view);
	moveresize_view_gone(view);
	balloon_hide(view);
	if (view->server->placing == view)
		view->server->placing = NULL;
	if (server->greeter_view == view)
		server->greeter_view = NULL;
	kbdmove_view_gone(view);
	shot_view_unmapped(view);
	wl_list_remove(&view->link);
	wl_list_init(&view->link);
	dock_refresh(server);
	workspace_focus_top(server);
}

static void toplevel_unmap(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, unmap);

	(void)data;
	view_unmapped(view);
}

/*
 * The largest content that fits in the usable part of the output the
 * window is on, clear of the Dock and the panels, its frame around it
 * (xdg_toplevel.configure_bounds): a program asking for room (a file
 * manager split in two panes) grows no larger than the screen.
 */
static void send_bounds(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wlr_output *output = view->mapped ? view_head(view) : placement_output(view);
	struct wlr_box box;
	int w, h;

	if (view->xsurface || view->toplevel == NULL || output == NULL)
		return;
	wlr_output_layout_get_box(server->output_layout, output, &box);
	dock_usable_area_on(server, &box, view->omnipresent ? workspace_current() : view->workspace);
	w = box.width - 2 * frame_side_width(view);
	h = box.height - frame_title_height(view) - frame_resize_height(view);
	if (w > 0 && h > 0)
		wlr_xdg_toplevel_set_bounds(view->toplevel, w, h);
}

static void toplevel_commit(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, commit);

	(void)data;
	if (view->toplevel->base->initial_commit) {
		/* the first commit gets a configure: the client picks its size */
		struct toplevel_state state = { 0 };
		struct wlr_box box;
		bool maximized, restored;

		frame_apply_decoration_mode(view);
		/* opened again under a name its session knows (xdg-session-management): as it was */
		restored = toplevelsession_restore(view, &state);
		box = state.box;
		maximized = restored && state.maximized;
		arrange_view_created(view);	/* its program's window remade: the place it left in a group */
		/* what the client asked before this commit: GNOME applications that
		 * were maximized when closed open maximized again */
		if (view->toplevel->requested.fullscreen) {
			set_fullscreen(view, true);
		} else if (view->toplevel->requested.maximized || maximized) {
			set_maximized(view, true);
			if (restored)
				view->saved = box;	/* unmaximized: back where it was */
		} else if (restored) {
			wlr_xdg_toplevel_set_size(view->toplevel, box.width, box.height);
		} else {
			wlr_xdg_toplevel_set_size(view->toplevel, 0, 0);
		}
		view->restored_place = restored && !view->maximized && !view->fullscreen;
		view->restored_workspace = restored;
		view->restored_state = state;
		send_bounds(view);
		return;
	}
	/* a new size or geometry: the frame follows (repainted only when it changed) */
	if (view->mapped) {
		const struct wlr_box *g = view_geometry(view);
		struct wm_server *server = view->server;
		bool resizing = (server->grab_mode == CURSOR_RESIZE && server->grabbed_view == view) ||
				view->rz.following;

		if (view->rz.following) {
			resize_commit(view);
			arrange_leader_drawn(view);	/* the cascade it leads, the same step from it */
		}
		frame_update(view);
		/* grown by its program (not by the person's resize), past the output: back inside */
		if (view->last_width > 0 && (g->width > view->last_width || g->height > view->last_height) &&
		    !view->maximized && !view->fullscreen && view->tile == SNAP_NONE && !resizing)
			keep_inside(view);
		view->last_width = g->width;
		view->last_height = g->height;
	}
}

static void toplevel_set_title(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, set_title);

	(void)data;
	if (view->mapped)
		frame_update(view);
	if (view->mapped)
		winmenu_windows_changed(view->server);
}

/* what is left of a window once its client let it go */
void view_destroyed(struct wm_view *view)
{
	arrange_view_destroyed(view);
	toplevelsession_view_destroyed(view);
	effects_forget(view);
	if (view->shading.timer)
		wl_event_source_remove(view->shading.timer);
	winmenu_view_gone(view->server, view);
	free(view->painted.title);
	free(view->tag);
	wlr_scene_node_destroy(&view->scene_tree->node);
	free(view);
}

static void toplevel_destroy(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, destroy);

	(void)data;
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	wl_list_remove(&view->commit.link);
	wl_list_remove(&view->destroy.link);
	wl_list_remove(&view->set_title.link);
	wl_list_remove(&view->request_move.link);
	wl_list_remove(&view->request_resize.link);
	wl_list_remove(&view->request_maximize.link);
	frame_forget_decorations(view);
	wl_list_remove(&view->request_fullscreen.link);
	wl_list_remove(&view->request_minimize.link);
	view_destroyed(view);
}

/*
 * A move or resize asked by the client (its own title bar or borders) is
 * honoured only while the button that started it is still down: GTK asks
 * once the pointer has moved, and a quick click may already be released;
 * starting then would leave the window stuck to the pointer.
 */
static bool grab_is_valid(struct wm_view *view, uint32_t serial)
{
	struct wlr_seat *seat = view->server->seat;

	return view->server->grab_mode == CURSOR_PASSTHROUGH && seat->pointer_state.button_count > 0 &&
		wlr_seat_validate_pointer_grab_serial(seat, view->toplevel->base->surface, serial);
}

/*
 * The same for an X11 program (_NET_WM_MOVERESIZE): it has no serial, only
 * a button held down on one of its windows.
 */
void view_begin_client_grab(struct wm_view *view, enum cursor_mode mode, uint32_t edges)
{
	struct wlr_seat *seat = view->server->seat;

	if (view->mapped && view->server->grab_mode == CURSOR_PASSTHROUGH && seat->pointer_state.button_count > 0)
		view_begin_interactive(view, mode, edges);
}

static void toplevel_request_move(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_move);
	struct wlr_xdg_toplevel_move_event *event = data;
	struct wlr_seat_client *pointer = view->server->seat->pointer_state.focused_client;

	/*
	 * Not shown yet (a menu torn off by its title): it comes up under the
	 * pointer and follows it, when the program asking has the pointer
	 */
	if (!view->mapped) {
		if (pointer && pointer->client == wl_resource_get_client(view->toplevel->resource))
			view->move_on_map = true;
		return;
	}
	if (grab_is_valid(view, event->serial))
		view_begin_interactive(view, CURSOR_MOVE, 0);
}

static void toplevel_request_resize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_resize);
	struct wlr_xdg_toplevel_resize_event *event = data;

	if (grab_is_valid(view, event->serial))
		view_begin_interactive(view, CURSOR_RESIZE, event->edges);
}

static void toplevel_request_maximize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_maximize);

	(void)data;
	if (!view->toplevel->base->initialized)
		return;	/* the initial commit looks at it */
	set_maximized(view, view->toplevel->requested.maximized);
	wlr_xdg_surface_schedule_configure(view->toplevel->base);
}

static void toplevel_request_fullscreen(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_fullscreen);

	(void)data;
	if (!view->toplevel->base->initialized)
		return;	/* the initial commit looks at it */
	/*
	 * Under the login screen, a fullscreen window asked onto another
	 * monitor goes there (the login following the pointer); elsewhere a
	 * fullscreen window stays where it is (a game names its primary monitor)
	 */
	if (view->server->greeter && view->fullscreen && view->toplevel->requested.fullscreen &&
	    view->toplevel->requested.fullscreen_output) {
		struct wlr_box b;

		wlr_output_layout_get_box(view->server->output_layout, view->toplevel->requested.fullscreen_output, &b);
		if (!wlr_box_empty(&b)) {
			wlr_scene_node_set_position(&view->scene_tree->node, b.x, b.y);
			view_set_size(view, b.width, b.height);	/* that monitor's, whatever its size on the one before */
			frame_update(view);
			input_pointer_refresh(view->server);	/* the login came under it: it gets it, not the background gone */
		}
		wlr_xdg_surface_schedule_configure(view->toplevel->base);
		return;
	}
	set_fullscreen(view, view->toplevel->requested.fullscreen);
	wlr_xdg_surface_schedule_configure(view->toplevel->base);
}

/* the minimize button of client side title bars (GTK, libadwaita, Qt) */
static void toplevel_request_minimize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_minimize);

	(void)data;
	if (view->mapped && view->toplevel->requested.minimized && !view->minimized)
		view_minimize(view);
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *toplevel = data;
	struct wm_view *view = calloc(1, sizeof(*view));

	if (view == NULL)
		return;
	view->server = server;
	view->toplevel = toplevel;
	view->workspace = workspace_current();	/* opening maximized: the room of this one */
	view->scene_tree = wlr_scene_tree_create(server->windows);
	view->scene_tree->node.data = view;
	view->content = wlr_scene_xdg_surface_create(view->scene_tree, toplevel->base);
	toplevel->base->data = view->content;	/* popups hang from it */
	wl_list_init(&view->link);

	view->map.notify = toplevel_map;
	wl_signal_add(&toplevel->base->surface->events.map, &view->map);
	view->unmap.notify = toplevel_unmap;
	wl_signal_add(&toplevel->base->surface->events.unmap, &view->unmap);
	view->commit.notify = toplevel_commit;
	wl_signal_add(&toplevel->base->surface->events.commit, &view->commit);
	view->destroy.notify = toplevel_destroy;
	wl_signal_add(&toplevel->events.destroy, &view->destroy);
	view->set_title.notify = toplevel_set_title;
	wl_signal_add(&toplevel->events.set_title, &view->set_title);
	view->request_move.notify = toplevel_request_move;
	wl_signal_add(&toplevel->events.request_move, &view->request_move);
	view->request_resize.notify = toplevel_request_resize;
	wl_signal_add(&toplevel->events.request_resize, &view->request_resize);
	view->request_maximize.notify = toplevel_request_maximize;
	wl_signal_add(&toplevel->events.request_maximize, &view->request_maximize);
	view->request_fullscreen.notify = toplevel_request_fullscreen;
	wl_signal_add(&toplevel->events.request_fullscreen, &view->request_fullscreen);
	view->request_minimize.notify = toplevel_request_minimize;
	wl_signal_add(&toplevel->events.request_minimize, &view->request_minimize);
}

/* --- popups -------------------------------------------------------------- */

struct wm_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

/*
 * Menus near an edge of the output: flipped or slid back inside, as their
 * positioner allows. The box is the output's usable area in the coordinates of the
 * toplevel the popup belongs to (its window geometry under the title bar).
 */
static void unconstrain(struct wlr_xdg_popup *popup)
{
	struct wlr_xdg_surface *root = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	struct wm_view *view;
	struct wlr_output *output;
	struct wlr_box box;
	int ox, oy;

	while (root && root->role == WLR_XDG_SURFACE_ROLE_POPUP && root->popup)
		root = wlr_xdg_surface_try_from_wlr_surface(root->popup->parent);
	if (root == NULL || root->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL || root->toplevel == NULL)
		return;
	view = view_from_toplevel(root->toplevel);
	if (view == NULL)
		return;
	ox = view->scene_tree->node.x;
	oy = view->scene_tree->node.y + frame_title_height(view);
	{
		/*
		 * The output where the popup opens (the middle of its anchor, the
		 * button it comes from), not the one of the window's corner: a
		 * window across two monitors would have its menu slid to the other one
		 */
		const struct wlr_box *a = &popup->scheduled.rules.anchor_rect;
		int ax, ay;
		double cx, cy;

		wlr_xdg_popup_get_toplevel_coords(popup, a->x + a->width / 2, a->y + a->height / 2, &ax, &ay);
		wlr_output_layout_closest_point(view->server->output_layout, NULL, ox + ax, oy + ay, &cx, &cy);
		output = wlr_output_layout_output_at(view->server->output_layout, cx, cy);
	}
	if (output == NULL)
		output = wlr_output_layout_output_at(view->server->output_layout, ox + 1, oy + 1);
	if (output == NULL)
		return;
	wlr_output_layout_get_box(view->server->output_layout, output, &box);
	/* the room of maximized windows: a menu over the Dock, the Clip or their
	 * icons would be under them, its entries out of the pointer's reach */
	dock_usable_area_on(view->server, &box, view->omnipresent ? workspace_current() : view->workspace);
	box.x -= ox;
	box.y -= oy;
	wlr_xdg_popup_unconstrain_from_box(popup, &box);
}

static void popup_commit(struct wl_listener *listener, void *data)
{
	struct wm_popup *popup = wl_container_of(listener, popup, commit);

	(void)data;
	if (popup->xdg_popup->base->initial_commit) {
		unconstrain(popup->xdg_popup);
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void popup_destroy(struct wl_listener *listener, void *data)
{
	struct wm_popup *popup = wl_container_of(listener, popup, destroy);

	(void)data;
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_popup *xdg_popup = data;
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	struct wm_popup *popup;

	(void)listener;
	if (parent == NULL || parent->data == NULL)
		return;
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent->data, xdg_popup->base);
	popup = calloc(1, sizeof(*popup));
	if (popup == NULL)
		return;
	popup->xdg_popup = xdg_popup;
	popup->commit.notify = popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

void view_init(struct wm_server *server)
{
	wl_list_init(&server->views);
	server->xdg_shell = wlr_xdg_shell_create(server->display, 6);
	server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);
	server->new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);
}

/* xdg-activation: what made a token of ours (token->data) a launch from here */
static struct wlr_xdg_activation_v1 *activation;
static int launched_here;
static int launches_pending;	/* tokens of launches from here not handed back yet (nor expired) */

/* a token of a launch from here gone: handed back by the program's window, or expired */
static void launch_token_destroy(struct wl_listener *listener, void *data)
{
	(void)data;
	wl_list_remove(&listener->link);
	free(listener);
	launches_pending--;
}

/* the programs started from here whose window has not come forward with its token yet */
int view_launches_pending(void)
{
	return launches_pending;
}

/*
 * A token for a program started from here (the Dock, the menus, the keys):
 * its first window comes forward with it as if the person had clicked it
 */
char *view_launch_token(void)
{
	struct wlr_xdg_activation_token_v1 *token;
	const char *name;

	if (activation == NULL || (token = wlr_xdg_activation_token_v1_create(activation)) == NULL)
		return NULL;
	token->data = &launched_here;
	{
		struct wl_listener *gone = calloc(1, sizeof(*gone));

		if (gone) {
			gone->notify = launch_token_destroy;
			wl_signal_add(&token->events.destroy, gone);
			launches_pending++;
		}
	}
	name = wlr_xdg_activation_token_v1_get_name(token);
	return name ? strdup(name) : NULL;
}

/* xdg-activation: a window asks for the focus (launched with a token, or a
 * notification clicked) */
static void request_activate(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct wlr_xdg_toplevel *toplevel = wlr_xdg_toplevel_try_from_wlr_surface(event->surface);
	struct wm_view *view = toplevel ? view_from_toplevel(toplevel) : NULL;

	(void)listener;
	if (view == NULL || !view->mapped)
		return;
	/*
	 * A request without the seat's input behind it (another program asking for this
	 * window): Window Maker's urgency, its icon bounces (BounceAppIconsWhenUrgent);
	 * the focus stays where it is
	 */
	if (!view->focused && event->token->seat == NULL && event->token->data != &launched_here &&
	    dock_app_urgent(view))
		return;
	if (view->minimized)
		view_restore(view);
	view_focus(view, view_surface(view));
}

/*
 * xdg-toplevel-icon: the icon a program gives its windows, kept by their
 * app_id (frame_set_client_icon) and shown where their app_id has no
 * .desktop file; the icons painted again
 */
static void set_toplevel_icon(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel_icon_manager_v1_set_icon_event *event = data;
	struct wm_view *view = view_from_toplevel(event->toplevel);
	const char *app_id = view ? view_app_id(view) : NULL;
	struct wlr_xdg_toplevel_icon_v1_buffer *b, *best = NULL;
	struct RImage *image = NULL;

	(void)listener;
	if (app_id == NULL || *app_id == 0)
		return;
	if (event->icon) {
		/* the largest picture: scaled down where it is shown */
		wl_list_for_each(b, &event->icon->buffers, link)
			if (best == NULL || b->buffer->width > best->buffer->width)
				best = b;
		if (best) {
			void *pixels;
			uint32_t format;
			size_t stride;

			if (wlr_buffer_begin_data_ptr_access(best->buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &pixels,
							     &format, &stride)) {
				image = frame_image_from_pixels(pixels, best->buffer->width, best->buffer->height,
								stride, format);
				wlr_buffer_end_data_ptr_access(best->buffer);
			}
		}
	}
	frame_set_client_icon(app_id, event->icon ? event->icon->name : NULL, image);
	frame_palette_changed();	/* the tiles, the switch panel */
	winmenu_palette_changed();	/* the window list */
	dock_repaint_all();
	clip_repaint();
}

/*
 * xdg-toplevel-tag: the program names what a window is to it ("main window",
 * "settings", "splash"), untranslated and steady across its runs: the
 * instance of the window's key in WMWindowAttributes, in place of its title
 * (attributes.c). Set after the window took its attributes (the tag comes
 * with the first commit, the decoration may be asked before), they are
 * taken again: frame, docks.
 */
static void set_toplevel_tag(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel_tag_manager_v1_set_tag_event *event = data;
	struct wm_view *view = view_from_toplevel(event->toplevel);
	char *tag;

	(void)listener;
	if (view == NULL || (view->tag && event->tag && strcmp(view->tag, event->tag) == 0))
		return;
	tag = event->tag && *event->tag ? strdup(event->tag) : NULL;
	free(view->tag);
	view->tag = tag;
	if (!view->attr_loaded)
		return;
	attributes_load(view);
	view_frame_changed(view);
	if (view->mapped)
		dock_refresh(view->server);
}

void view_activation_init(struct wm_server *server)
{
	struct wlr_xdg_toplevel_icon_manager_v1 *icons = wlr_xdg_toplevel_icon_manager_v1_create(server->display, 1);
	struct wlr_xdg_toplevel_tag_manager_v1 *tags = wlr_xdg_toplevel_tag_manager_v1_create(server->display, 1);

	activation = wlr_xdg_activation_v1_create(server->display);
	server->request_activate.notify = request_activate;
	wl_signal_add(&activation->events.request_activate, &server->request_activate);
	if (icons) {
		server->set_toplevel_icon.notify = set_toplevel_icon;
		wl_signal_add(&icons->events.set_icon, &server->set_toplevel_icon);
	} else
		wl_list_init(&server->set_toplevel_icon.link);	/* removed at the end all the same */
	if (tags) {
		server->set_toplevel_tag.notify = set_toplevel_tag;
		wl_signal_add(&tags->events.set_tag, &server->set_toplevel_tag);
	} else
		wl_list_init(&server->set_toplevel_tag.link);
}

/* a fullscreen window is over lx, ly: the Dock and the Clip under it get no pointer */
bool view_fullscreen_at(struct wm_server *server, double lx, double ly)
{
	double sx, sy;

	return wlr_scene_node_at(&server->fullscreen->node, lx, ly, &sx, &sy) != NULL;
}
