/*
 * xwayland.c -- X11 programs, through Xwayland
 *
 * wlroots runs Xwayland when the first X11 program connects (DISPLAY is
 * ours from the start) and its window manager, the xwm. Each X11 window is
 * a wm_view, as an xdg-shell one is: Window Maker's frame, the appicons,
 * maximize, miniaturize, fullscreen, the window menu and the switch panel
 * work the same for both.
 *
 *   managed windows        framed unless _MOTIF_WM_HINTS ask for none (a
 *                          program drawing its own title bar); placed as
 *                          WindowPlacement says, unless the program placed
 *                          them (USPosition, PPosition). The X window follows
 *                          its frame wherever it goes (xwayland_sync).
 *   override redirect      menus, tooltips, drag icons: where the program
 *                          puts them, over the windows, without a frame.
 *
 * What X11 programs ask the window manager for comes as requests:
 * _NET_WM_STATE (maximized, fullscreen), WM_CHANGE_STATE (iconify),
 * _NET_WM_MOVERESIZE (their own title bar dragged), _NET_ACTIVE_WINDOW;
 * what Waymaker did is written back in _NET_WM_STATE.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/log.h>
#include <wlr/xcursor.h>
#include <wlr/xwayland/xwayland.h>
#include <xcb/xcb.h>

/* a splash, a dock, a notification...: no window of an application to frame or give an icon */
static bool bare_type(struct wlr_xwayland_surface *xs)
{
	static const enum wlr_xwayland_net_wm_window_type bare[] = {
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DOCK,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_NOTIFICATION, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLTIP,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DND,
	};
	size_t i;

	for (i = 0; i < sizeof(bare) / sizeof(bare[0]); i++)
		if (wlr_xwayland_surface_has_window_type(xs, bare[i]))
			return true;
	return false;
}

/* a frame of ours, unless the program asked for none or is no window to frame */
static bool wants_frame(struct wlr_xwayland_surface *xs)
{
	return xs->decorations == WLR_XWAYLAND_SURFACE_DECORATIONS_ALL && !bare_type(xs);
}

/* a window of an application, its icon in the docks */
bool xwayland_app_window(struct wm_view *view)
{
	return !bare_type(view->xsurface);
}

/* a frame of ours: as the program asks, unless its attributes take it away */
bool xwayland_wants_frame(struct wm_view *view)
{
	return wants_frame(view->xsurface) && !attributes_bare(view);
}

/*
 * Where its frame goes for a window position the program asked for: by its
 * win_gravity (ICCCM 4.1.2.3), the frame's point of that gravity where the
 * window's own would have been, NorthWest when it gives none. The frame has
 * no side borders, so only the height moves it.
 */
static void frame_origin(struct wm_view *view, int x, int y, int *fx, int *fy)
{
	xcb_size_hints_t *hints = view->xsurface->size_hints;
	uint32_t gravity = XCB_GRAVITY_NORTH_WEST;
	int top = frame_title_height(view), bottom = frame_resize_height(view);

	if (hints && (hints->flags & XCB_ICCCM_SIZE_HINT_P_WIN_GRAVITY))
		gravity = hints->win_gravity;
	*fx = x;
	switch (gravity) {
	case XCB_GRAVITY_WEST:
	case XCB_GRAVITY_CENTER:
	case XCB_GRAVITY_EAST:
		*fy = y - (top + bottom) / 2;
		break;
	case XCB_GRAVITY_SOUTH_WEST:
	case XCB_GRAVITY_SOUTH:
	case XCB_GRAVITY_SOUTH_EAST:
		*fy = y - top - bottom;
		break;
	case XCB_GRAVITY_STATIC:
		*fy = y - top;	/* the window itself stays where it asked */
		break;
	default:
		*fy = y;	/* NorthWest, North, NorthEast */
		break;
	}
}

/* the X window where its frame puts it: under the title bar, at the size asked */
void xwayland_configure(struct wm_view *view)
{
	struct wlr_xwayland_surface *xs = view->xsurface;
	struct wlr_box b;

	if (xs == NULL || view->x.unmanaged)
		return;
	b.x = view->scene_tree->node.x;
	b.y = view->scene_tree->node.y + frame_title_height(view);
	b.width = view->x.want_width > 0 ? view->x.want_width : xs->width;
	b.height = view->x.want_height > 0 ? view->x.want_height : xs->height;
	if (b.width < 1)
		b.width = 1;
	if (b.height < 1)
		b.height = 1;
	if (wlr_box_equal(&b, &view->x.sent))
		return;
	view->x.sent = b;
	wlr_xwayland_surface_configure(xs, (int16_t)b.x, (int16_t)b.y, (uint16_t)b.width, (uint16_t)b.height);
}

/*
 * Frames are moved in many places (a drag, the keyboard, snapping, the
 * Dock making room): once a frame is drawn, its X window is told where it
 * went, so the program's menus open next to it and its clicks land right.
 */
void xwayland_sync(struct wm_server *server)
{
	struct wm_view *view;

	if (server->xwayland == NULL)
		return;
	wl_list_for_each(view, &server->views, link)
		if (view->xsurface && view->mapped)
			xwayland_configure(view);
}

void xwayland_activate(struct wm_view *view, bool activated)
{
	struct wlr_xwayland_surface *xs = view->xsurface;

	if (xs == NULL || xs->surface == NULL)
		return;
	if (activated && wlr_xwayland_surface_icccm_input_model(xs) == WLR_ICCCM_INPUT_MODEL_GLOBAL)
		wlr_xwayland_surface_offer_focus(xs);	/* WM_TAKE_FOCUS: it takes it when it wants */
	else
		wlr_xwayland_surface_activate(xs, activated);
	if (activated)
		wlr_xwayland_surface_restack(xs, NULL, XCB_STACK_MODE_ABOVE);
}

/* _NET_WM_STATE as Waymaker has the window */
void xwayland_set_state(struct wm_view *view)
{
	struct wlr_xwayland_surface *xs = view->xsurface;

	if (xs == NULL)
		return;
	wlr_xwayland_surface_set_maximized(xs, view->maximized, view->maximized);
	wlr_xwayland_surface_set_fullscreen(xs, view->fullscreen);
	wlr_xwayland_surface_set_minimized(xs, view->minimized);
}

/* --- override redirect windows ---------------------------------------------- */

static void unmanaged_map(struct wm_view *view)
{
	struct wlr_xwayland_surface *xs = view->xsurface;
	struct wm_server *server = view->server;

	view->x.unmanaged = true;
	view->x.tree = wlr_scene_tree_create(server->unmanaged);
	if (view->x.tree == NULL)
		return;
	view->x.surface_tree = wlr_scene_subsurface_tree_create(view->x.tree, xs->surface);
	wlr_scene_node_set_position(&view->x.tree->node, xs->x, xs->y);
	view->x.mapped_unmanaged = true;
	/* a launcher or a menu that types (rofi, dmenu): the keyboard to it */
	if (wlr_xwayland_surface_override_redirect_wants_focus(xs)) {
		struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);

		wlr_xwayland_surface_activate(xs, true);
		if (keyboard)
			wlr_seat_keyboard_notify_enter(server->seat, xs->surface, keyboard->keycodes,
						       keyboard->num_keycodes, &keyboard->modifiers);
	}
}

static void unmanaged_unmap(struct wm_view *view)
{
	struct wm_server *server = view->server;
	struct wm_view *v;

	view->x.mapped_unmanaged = false;
	if (view->x.tree) {
		wlr_scene_node_destroy(&view->x.tree->node);
		view->x.tree = NULL;
		view->x.surface_tree = NULL;
	}
	/* it had the keyboard: back to the focused window */
	if (server->seat->keyboard_state.focused_surface == view->xsurface->surface) {
		wl_list_for_each(v, &server->views, link)
			if (v->focused) {
				struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);

				if (keyboard && view_surface(v))
					wlr_seat_keyboard_notify_enter(server->seat, view_surface(v), keyboard->keycodes,
								       keyboard->num_keycodes, &keyboard->modifiers);
				return;
			}
		wlr_seat_keyboard_notify_clear_focus(server->seat);
	}
}

/* --- managed windows ---------------------------------------------------------- */

static void surface_map(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, map);
	struct wlr_xwayland_surface *xs = view->xsurface;
	xcb_size_hints_t *hints = xs->size_hints;

	(void)data;
	if (xs->override_redirect) {
		unmanaged_map(view);
		return;
	}
	view->x.unmanaged = false;
	view->x.surface_tree = wlr_scene_subsurface_tree_create(view->content, xs->surface);
	attributes_load(view);	/* WMWindowAttributes: by its WM_CLASS */
	view->ssd = xwayland_wants_frame(view);
	view->x.want_width = xs->width;
	view->x.want_height = xs->height;
	view->x.sent = (struct wlr_box){ 0 };
	/* placed by the program (or the user through it): there, its frame around it */
	view->x.keep_position = hints && (hints->flags & (XCB_ICCCM_SIZE_HINT_US_POSITION | XCB_ICCCM_SIZE_HINT_P_POSITION)) &&
		(xs->x != 0 || xs->y != 0);
	if (view->x.keep_position) {
		int fx, fy;

		frame_origin(view, xs->x, xs->y, &fx, &fy);
		wlr_scene_node_set_position(&view->scene_tree->node, fx, fy);
	}
	/* what it asked for before it was mapped (_NET_WM_STATE) */
	if (xs->fullscreen)
		view_set_fullscreen(view, true);
	else if (xs->maximized_horz || xs->maximized_vert)
		view_set_maximized(view, true);
	view_mapped(view);
	xwayland_set_state(view);
}

static void surface_unmap(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, unmap);

	(void)data;
	if (view->x.unmanaged) {
		unmanaged_unmap(view);
		return;
	}
	if (view->mapped)
		view_unmapped(view);
	if (view->x.surface_tree) {
		wlr_scene_node_destroy(&view->x.surface_tree->node);
		view->x.surface_tree = NULL;
	}
	/* mapped again later (a dialog shown twice): placed again, its state its own */
	view->maximized = view->fullscreen = view->minimized = view->shaded = false;
	view->tile = SNAP_NONE;
	view->x.keep_position = false;
	view_update_visibility(view);
}

static void surface_commit(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, commit);

	(void)data;
	/* a new size: the frame follows */
	if (view->mapped && !view->x.unmanaged)
		frame_update(view);
}

static void associate(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.associate);
	struct wlr_surface *surface = view->xsurface->surface;

	(void)data;
	view->map.notify = surface_map;
	wl_signal_add(&surface->events.map, &view->map);
	view->unmap.notify = surface_unmap;
	wl_signal_add(&surface->events.unmap, &view->unmap);
	view->commit.notify = surface_commit;
	wl_signal_add(&surface->events.commit, &view->commit);
}

static void dissociate(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.dissociate);

	(void)data;
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	wl_list_remove(&view->commit.link);
	wl_list_init(&view->map.link);
	wl_list_init(&view->unmap.link);
	wl_list_init(&view->commit.link);
}

/* the program moves or resizes its window itself */
static void request_configure(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.request_configure);
	struct wlr_xwayland_surface_configure_event *ev = data;
	struct wlr_xwayland_surface *xs = view->xsurface;

	if (xs->override_redirect || !view->mapped) {
		/* not ours yet (or never): as it asks */
		wlr_xwayland_surface_configure(xs, ev->x, ev->y, ev->width, ev->height);
		return;
	}
	if (!view->maximized && !view->fullscreen && view->tile == SNAP_NONE) {
		view->x.want_width = ev->width;
		view->x.want_height = ev->height;
		if (ev->mask & (XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y)) {
			int fx, fy;

			frame_origin(view, ev->x, ev->y, &fx, &fy);
			wlr_scene_node_set_position(&view->scene_tree->node, fx, fy);
		}
	}
	/* answered in any case: an X program waits for its ConfigureNotify */
	view->x.sent = (struct wlr_box){ 0 };
	xwayland_configure(view);
	frame_update(view);
}

static void request_move(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_move);

	(void)data;
	view_begin_client_grab(view, CURSOR_MOVE, 0);
}

static void request_resize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_resize);
	struct wlr_xwayland_resize_event *ev = data;

	view_begin_client_grab(view, CURSOR_RESIZE, ev->edges);
}

/* the maximize button of its own title bar (Steam, Chromium, Electron programs) */
static void request_maximize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_maximize);
	struct wlr_xwayland_surface *xs = view->xsurface;

	(void)data;
	/* not on the screen yet (its surface still to come): kept in _NET_WM_STATE
	 * for surface_map, not answered with our "not maximized" */
	if (!view->mapped)
		return;
	view_set_maximized(view, xs->maximized_horz || xs->maximized_vert);
	xwayland_set_state(view);	/* what it is, also when nothing changed */
}

/*
 * A program going fullscreen right after it mapped its window (Steam's Big
 * Picture) asks before its surface is there: the request stays in
 * _NET_WM_STATE and surface_map honours it.
 */
static void request_fullscreen(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_fullscreen);

	(void)data;
	if (!view->mapped)
		return;
	view_set_fullscreen(view, view->xsurface->fullscreen);
	xwayland_set_state(view);
}

/* its own minimize button, XIconifyWindow (WM_CHANGE_STATE) */
static void request_minimize(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, request_minimize);
	struct wlr_xwayland_minimize_event *ev = data;

	if (!view->mapped)
		return;
	if (ev->minimize && !view->minimized)
		view_minimize(view);
	else if (!ev->minimize && view->minimized)
		view_activate(view);
	xwayland_set_state(view);
}

/* _NET_ACTIVE_WINDOW: a program raising its window */
static void request_activate(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.request_activate);

	(void)data;
	if (view->mapped && !view->x.unmanaged)
		view_activate(view);
}

static void set_title(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, set_title);

	(void)data;
	if (view->mapped) {
		frame_update(view);
		winmenu_windows_changed(view->server);
	}
}

/* WM_CLASS: the application it is of (its appicon, its .desktop file) */
static void set_class(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.set_class);

	(void)data;
	if (view->mapped) {
		frame_update(view);
		dock_refresh(view->server);
		winmenu_windows_changed(view->server);
	}
}

/* _MOTIF_WM_HINTS changed: a frame, or none */
static void set_decorations(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.set_decorations);
	bool ssd = xwayland_wants_frame(view);

	(void)data;
	if (!view->mapped || view->x.unmanaged || ssd == view->ssd)
		return;
	view->ssd = ssd;
	frame_update(view);
	if (view->maximized)
		view_rearrange(view);	/* the title bar's height in or out */
	xwayland_configure(view);
}

/* an override redirect window moved by its program */
static void set_geometry(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, x.set_geometry);

	(void)data;
	if (view->x.unmanaged && view->x.tree)
		wlr_scene_node_set_position(&view->x.tree->node, view->xsurface->x, view->xsurface->y);
}

static void surface_destroy(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, destroy);

	(void)data;
	if (view->mapped)
		view_unmapped(view);	/* its surface went first */
	if (view->x.tree)
		wlr_scene_node_destroy(&view->x.tree->node);
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	wl_list_remove(&view->commit.link);
	wl_list_remove(&view->destroy.link);
	wl_list_remove(&view->x.associate.link);
	wl_list_remove(&view->x.dissociate.link);
	wl_list_remove(&view->x.request_configure.link);
	wl_list_remove(&view->request_move.link);
	wl_list_remove(&view->request_resize.link);
	wl_list_remove(&view->request_maximize.link);
	wl_list_remove(&view->request_fullscreen.link);
	wl_list_remove(&view->request_minimize.link);
	wl_list_remove(&view->x.request_activate.link);
	wl_list_remove(&view->set_title.link);
	wl_list_remove(&view->x.set_class.link);
	wl_list_remove(&view->x.set_decorations.link);
	wl_list_remove(&view->x.set_geometry.link);
	view->xsurface->data = NULL;
	view_destroyed(view);
}

static void new_surface(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, new_xwayland_surface);
	struct wlr_xwayland_surface *xs = data;
	struct wm_view *view = calloc(1, sizeof(*view));

	if (view == NULL)
		return;
	view->server = server;
	view->xsurface = xs;
	xs->data = view;
	view->workspace = workspace_current();
	view->scene_tree = wlr_scene_tree_create(server->windows);
	view->scene_tree->node.data = view;
	view->content = wlr_scene_tree_create(view->scene_tree);	/* its surfaces once mapped */
	wl_list_init(&view->link);
	wl_list_init(&view->map.link);
	wl_list_init(&view->unmap.link);
	wl_list_init(&view->commit.link);

#define LISTEN(signal, field, fn) \
	do { \
		view->field.notify = fn; \
		wl_signal_add(&xs->events.signal, &view->field); \
	} while (0)
	LISTEN(destroy, destroy, surface_destroy);
	LISTEN(associate, x.associate, associate);
	LISTEN(dissociate, x.dissociate, dissociate);
	LISTEN(request_configure, x.request_configure, request_configure);
	LISTEN(request_move, request_move, request_move);
	LISTEN(request_resize, request_resize, request_resize);
	LISTEN(request_maximize, request_maximize, request_maximize);
	LISTEN(request_fullscreen, request_fullscreen, request_fullscreen);
	LISTEN(request_minimize, request_minimize, request_minimize);
	LISTEN(request_activate, x.request_activate, request_activate);
	LISTEN(set_title, set_title, set_title);
	LISTEN(set_class, x.set_class, set_class);
	LISTEN(set_decorations, x.set_decorations, set_decorations);
	LISTEN(set_geometry, x.set_geometry, set_geometry);
#undef LISTEN
	/* already a surface: it came before we listened (a window made early) */
	if (xs->surface)
		associate(&view->x.associate, NULL);
}

/*
 * Xwayland takes the programs of the session's user alone, and one started as
 * root by an administrator (pkexec: GParted) is refused: it ends without a
 * word. Root, and nobody else, is let in: "SI:localuser:root", as xhost calls
 * it. Nothing is given away, root reads the user's memory as it is.
 */
static void allow_root(struct wlr_xwayland *xwayland)
{
	static const char root[] = "localuser\0root";
	xcb_connection_t *x = wlr_xwayland_get_xwm_connection(xwayland);

	if (x == NULL)
		return;
	xcb_change_hosts(x, XCB_HOST_MODE_INSERT, XCB_FAMILY_SERVER_INTERPRETED, sizeof(root) - 1,
			 (const uint8_t *)root);
	xcb_flush(x);
}

static bool xwayland_up;	/* ready: its pointer can be set */

/* the pointer X11 windows show where they set none: the default one of the theme now */
void xwayland_apply_cursor(struct wm_server *server)
{
	struct wlr_xcursor *cursor;

	if (!xwayland_up || server->xwayland == NULL)
		return;
	if (wlr_xcursor_manager_load(server->cursor_mgr, 1) &&
	    (cursor = wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "default", 1)) != NULL) {
		struct wlr_xcursor_image *image = cursor->images[0];

		wlr_xwayland_set_cursor(server->xwayland, wlr_xcursor_image_get_buffer(image), (int32_t)image->hotspot_x,
					(int32_t)image->hotspot_y);
	}
}

/* Xwayland is up: our seat and our pointer for its programs */
static void ready(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, xwayland_ready);

	(void)data;
	allow_root(server->xwayland);
	wlr_xwayland_set_seat(server->xwayland, server->seat);
	xwayland_up = true;
	xwayland_apply_cursor(server);
}

void xwayland_init(struct wm_server *server)
{
	/* lazy: Xwayland starts when the first X11 program connects */
	server->xwayland = wlr_xwayland_create(server->display, server->compositor, true);
	if (server->xwayland == NULL) {
		wlr_log(WLR_INFO, "no Xwayland: X11 programs will not run");
		unsetenv("DISPLAY");
		return;
	}
	server->xwayland_ready.notify = ready;
	wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
	server->new_xwayland_surface.notify = new_surface;
	wl_signal_add(&server->xwayland->events.new_surface, &server->new_xwayland_surface);
	setenv("DISPLAY", server->xwayland->display_name, 1);
	wlr_log(WLR_INFO, "Xwayland on DISPLAY=%s", server->xwayland->display_name);
}

void xwayland_finish(struct wm_server *server)
{
	if (server->xwayland == NULL)
		return;
	wl_list_remove(&server->xwayland_ready.link);
	wl_list_remove(&server->new_xwayland_surface.link);
	wlr_xwayland_destroy(server->xwayland);
	server->xwayland = NULL;
}
