/*
 * shot.c -- what a screenshot program asks the compositor (wmshot)
 *
 * Wayland gives a client the pixels of a monitor (wlr-screencopy,
 * ext-image-copy-capture) but not where the windows are, nor a way to
 * draw a rectangle over every monitor. Waymaker answers that on the
 * session bus, from its own loop:
 *
 *   org.waymaker.Screenshot.<WAYLAND_DISPLAY> (/org/waymaker/Screenshot,
 *   interface org.waymaker.Screenshot); a box is x, y, width, height in
 *   the coordinates of the layout:
 *     SelectArea() -> (iiii)        the rectangle dragged next (the same
 *                                   one PartialCaptureKey draws, its size
 *                                   shown beside it); a click without a
 *                                   drag gives the window under it. Once
 *                                   let go, its handles move and resize it
 *                                   until Return, Space or a double click
 *                                   inside takes it (AdjustCaptureArea =
 *                                   NO: taken when let go)
 *     SelectWindow() -> (iiiis)     the window clicked next, raised: its
 *                                   frame and its title
 *     ActiveWindow() -> (iiiis)     the focused window
 *     Windows() -> a(uiiiisssiiiii) every window, the one in front first: id,
 *                                   frame, title, app_id, its identifier in
 *                                   ext-foreign-toplevel-list, its content,
 *                                   shown now (1: on this workspace, not
 *                                   miniaturized)
 *     ShowWindow(u) -> (iiiis)      that one brought forward (its
 *                                   workspace, restored, raised)
 *     PointerOutput() -> s          the monitor under the pointer
 *     Countdown(u)                  the seconds before a capture, counted
 *                                   down in the OSD (gone at 0, no fade)
 *     BeginCapture()                the notification cards and the OSD
 *                                   out of the picture while it is copied
 *     EndCapture(b)                 the cards back; true: taken, the
 *                                   capture sound plays
 *     KeepOnTop(s)                  the windows of that app_id kept over the
 *                                   others, those mapped later too (wmshot
 *                                   --pin: a picture to look at while working)
 *     KeepClipboard(s, s)           the file's bytes (path, then its type)
 *                                   on the clipboard, kept by Waymaker
 *                                   after the program quits (the file is
 *                                   read at once: it may be removed)
 *   The windows' answers end with the box of their content, without the
 *   frame (iiii): wmshot --no-frame; and with the identifier of the window
 *   in ext-foreign-toplevel-list (s), so it is captured alone, covered or
 *   on another workspace: its frame and its surfaces put in a scene of
 *   their own, drawn by ext-image-copy-capture
 *   (ext-foreign-toplevel-image-capture-source).
 *
 * The pointer is a crosshair the whole time a choice is made, over the
 * windows too: they do not see it meanwhile.
 *
 * One choice at a time; Escape while choosing answers
 * org.waymaker.Screenshot.Error.Cancelled, and so does the caller
 * leaving the bus. A capture begun and never ended (the program died)
 * shows the cards again after CAPTURE_MS, or when the caller leaves.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>

#define NAME_PREFIX "org.waymaker.Screenshot"
#define PATH "/org/waymaker/Screenshot"
#define IFACE "org.waymaker.Screenshot"
#define CANCELLED IFACE ".Error.Cancelled"
#define BUS_NAME "org.freedesktop.DBus"
#define CAPTURE_MS 5000	/* a capture begun and never ended: the cards back after this */
#define CLIP_MAX (64 << 20)	/* the largest file kept on the clipboard */
#define HANDLE 7	/* the side of a handle of the rectangle */
#define DOUBLE_CLICK_MS 400

/* what a press on the adjusted rectangle holds: a side, a corner, all of it, or a new one */
enum { GRAB_NONE, GRAB_MOVE, GRAB_N, GRAB_S, GRAB_E, GRAB_W, GRAB_NE, GRAB_NW, GRAB_SE, GRAB_SW, GRAB_NEW };

enum { CHOOSE_NONE, CHOOSE_AREA, CHOOSE_WINDOW };

static struct {
	struct wm_server *server;
	WMDBus *bus;
	struct wl_event_source *source;
	char name[128];
	int choosing;	/* CHOOSE_*: the call below waits for the user */
	WMDBusMessage *waiting;
	char *waiter;	/* its sender */
	char *capturer;	/* the program between BeginCapture and EndCapture */
	/* the rectangle of SelectArea, let go and adjusted by its handles */
	struct {
		bool on;
		struct wlr_box box;
		int grab;	/* GRAB_*: what the button pressed holds */
		double fromX, fromY;	/* where the pointer pressed */
		struct wlr_box fromBox;
		uint32_t lastPress;
		struct wlr_scene_rect *edges[8];	/* the outline: four white, four dark beside them */
		struct wlr_scene_rect *handles[8][2];	/* a white square in a dark one */
	} adjust;
	struct wlr_scene_buffer *label;	/* the size of the rectangle */
	struct wl_event_source *captureTimer;
	struct wlr_ext_foreign_toplevel_list_v1 *toplevels;
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *toplevelSources;
	struct wl_listener newSource;
	struct wl_list alones;	/* struct alone: the windows being captured alone */
	const struct wlr_ext_image_capture_source_v1_interface *sceneImpl;	/* what draws them */
	char *onTop[8];	/* the app_ids kept on top (KeepOnTop) */
} shot;

/* org.waymaker.Screenshot.wayland_1: the bus names allow letters, digits, '_' and '-' */
static void make_name(void)
{
	const char *display = getenv("WAYLAND_DISPLAY");
	size_t n;
	char *p;

	snprintf(shot.name, sizeof(shot.name), "%s.%s", NAME_PREFIX, display && *display ? display : "wayland-0");
	n = strlen(NAME_PREFIX) + 1;
	for (p = shot.name + n; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
		      *p == '-'))
			*p = '_';
	if (shot.name[n] >= '0' && shot.name[n] <= '9')
		shot.name[n] = '_';	/* an element may not start with a digit */
}

/* --- the replies ------------------------------------------------------------------- */

static void add_int(WMPropList *array, int v)
{
	char n[16];
	WMPropList *s;

	snprintf(n, sizeof(n), "%d", v);
	s = WMCreatePLString(n);
	WMAddToPLArray(array, s);
	WMReleasePropList(s);
}

static void add_string(WMPropList *array, const char *text)
{
	WMPropList *s = WMCreatePLString(text ? text : "");

	WMAddToPLArray(array, s);
	WMReleasePropList(s);
}

static WMPropList *box_args(const struct wlr_box *b)
{
	WMPropList *out = WMCreatePLArray(NULL);

	add_int(out, b->x);
	add_int(out, b->y);
	add_int(out, b->width);
	add_int(out, b->height);
	return out;
}

static void reply_box(WMDBusMessage *call, const struct wlr_box *b)
{
	WMPropList *out = box_args(b);

	WMDBusReply(shot.bus, call, "iiii", out);
	WMReleasePropList(out);
}

/* the window without its frame: its title bar above, its resize bar under */
static struct wlr_box content_box(struct wm_view *v)
{
	struct wlr_box *geo = view_geometry(v);
	struct wlr_box b = { v->scene_tree->node.x, v->scene_tree->node.y + frame_title_height(v), geo->width,
			     v->shaded ? 0 : geo->height };

	return b;
}

static const char *view_identifier(struct wm_view *v)
{
	return v->ext_handle && v->ext_handle->identifier ? v->ext_handle->identifier : "";
}

static void reply_window(WMDBusMessage *call, struct wm_view *v)
{
	struct wlr_box b = view_frame_box(v), c = content_box(v);
	WMPropList *out = box_args(&b);

	add_string(out, view_title(v));
	add_int(out, c.x);
	add_int(out, c.y);
	add_int(out, c.width);
	add_int(out, c.height);
	add_string(out, view_identifier(v));
	WMDBusReply(shot.bus, call, "iiiisiiiis", out);
	WMReleasePropList(out);
}

/* --- the windows captured alone -------------------------------------------------------- */

static void toplevel_state(struct wm_view *v, struct wlr_ext_foreign_toplevel_handle_v1_state *st)
{
	st->title = view_title(v) ? view_title(v) : "";
	st->app_id = view_app_id(v) ? view_app_id(v) : "";
}

static bool kept_on_top(struct wm_view *view)
{
	const char *app = view_app_id(view);
	int i;

	for (i = 0; app && i < 8; i++)
		if (shot.onTop[i] && strcmp(shot.onTop[i], app) == 0)
			return true;
	return false;
}

static void keep_on_top(WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call);
	const char *app = args && WMGetPropListItemCount(args) > 0 && WMIsPLString(WMGetFromPLArray(args, 0)) ?
				  WMGetFromPLString(WMGetFromPLArray(args, 0)) : NULL;
	struct wm_view *v;
	int i, free_slot = -1;

	if (app && *app) {
		for (i = 0; i < 8; i++) {
			if (shot.onTop[i] && strcmp(shot.onTop[i], app) == 0)
				break;
			if (shot.onTop[i] == NULL && free_slot < 0)
				free_slot = i;
		}
		if (i == 8) {
			if (free_slot < 0) {
				free(shot.onTop[7]);	/* the oldest forgotten */
				free_slot = 7;
			}
			shot.onTop[free_slot] = strdup(app);
		}
		wl_list_for_each(v, &shot.server->views, link)
			if (v->mapped && kept_on_top(v) && v->level <= 0)
				view_set_level(v, 1);
	}
	if (args)
		WMReleasePropList(args);
	WMDBusReply(shot.bus, call, "", NULL);
}

void shot_view_mapped(struct wm_view *view)
{
	struct wlr_ext_foreign_toplevel_handle_v1_state st;

	if (kept_on_top(view))
		view_set_level(view, 1);

	if (shot.toplevels == NULL || view->ext_handle)
		return;
	toplevel_state(view, &st);
	view->ext_handle = wlr_ext_foreign_toplevel_handle_v1_create(shot.toplevels, &st);
	if (view->ext_handle)
		view->ext_handle->data = view;
}

static void alones_forget(struct wm_view *view);

void shot_view_unmapped(struct wm_view *view)
{
	if (view->ext_handle)
		wlr_ext_foreign_toplevel_handle_v1_destroy(view->ext_handle);
	view->ext_handle = NULL;
	alones_forget(view);
}

/*
 * The window alone, in a scene of its own: its title bar, its surfaces, the
 * sides of its frame and its resize bar, nothing over it, nothing around it, drawn even when the
 * window is covered or on another workspace. The scene lasts as long as
 * the source the program captures from.
 */
struct alone {
	struct wlr_scene *scene;
	struct wlr_scene_tree *surfaces;	/* NULL once the window's surface is gone */
	struct wm_view *view;	/* NULL once the window is unmapped */
	struct wlr_box geo;	/* the window's geometry, from its surface: where the surfaces are cut */
	struct wlr_ext_image_capture_source_v1 *source;
	struct wl_list link;	/* shot.alones */
	struct wl_listener destroy;
	struct wl_listener surfacesDestroy;
	struct wl_listener frame;	/* before the source draws */
};

/*
 * The image is as large as the nodes of the scene reach, the hidden ones counted
 * too: a surface with nothing to show (unmapped, without a buffer, a program's spare
 * one placed far outside its window) or a part drawn outside the window's geometry
 * (shadows, a surface off to the side) would leave an empty band around the window.
 * The surfaces are cut to the geometry; what is left of a surface goes where the cut
 * puts it, a surface with nothing left waits at the corner of the geometry, out of
 * the way. (px, py): the parent of the node, from the window's surface.
 */
static void tidy_node(struct wlr_scene_node *node, int px, int py, bool hidden, const struct wlr_box *geo)
{
	if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;

		hidden = hidden || !node->enabled;
		wl_list_for_each(child, &tree->children, link)
			tidy_node(child, px + node->x, py + node->y, hidden, geo);
	} else if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(node);
		struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
		struct wlr_box box, left;

		if (s == NULL)
			return;
		box = (struct wlr_box){ px, py, s->surface->current.width, s->surface->current.height };
		if (!hidden && node->enabled && b->buffer != NULL && wlr_box_intersection(&left, &box, geo))
			wlr_scene_node_set_position(node, left.x - px, left.y - py);
		else
			wlr_scene_node_set_position(node, geo->x - px, geo->y - py);
	}
}

static void alone_tidy(struct alone *a)
{
	if (a->surfaces == NULL)
		return;
	if (a->view) {
		const struct wlr_box *geo = view_geometry(a->view);
		int gx = a->view->toplevel ? a->view->toplevel->base->geometry.x : 0;
		int gy = a->view->toplevel ? a->view->toplevel->base->geometry.y : 0;

		/* the geometry may have moved inside the surface since: kept under the title bar */
		wlr_scene_node_set_position(&a->surfaces->node, a->view->content->node.x - gx,
					    a->view->content->node.y - gy);
		if (!wlr_box_empty(geo)) {
			a->geo = *geo;
			wlr_scene_subsurface_tree_set_clip(&a->surfaces->node, &a->geo);
		}
	}
	if (!wlr_box_empty(&a->geo))
		tidy_node(&a->surfaces->node, -a->surfaces->node.x, -a->surfaces->node.y, false, &a->geo);
}

/* the window is gone: its surfaces stay cut as they were last */
static void alones_forget(struct wm_view *view)
{
	struct alone *a;

	wl_list_for_each(a, &shot.alones, link)
		if (a->view == view)
			a->view = NULL;
}

static void alone_surfaces_destroy(struct wl_listener *listener, void *data)
{
	struct alone *a = wl_container_of(listener, a, surfacesDestroy);

	(void)data;
	wl_list_remove(&a->surfacesDestroy.link);
	wl_list_init(&a->surfacesDestroy.link);
	a->surfaces = NULL;
}

static void alone_frame(struct wl_listener *listener, void *data)
{
	struct alone *a = wl_container_of(listener, a, frame);

	(void)data;
	alone_tidy(a);
}

/* the first frame is drawn when the capture starts, without a frame event */
static void alone_start(struct wlr_ext_image_capture_source_v1 *source, bool with_cursors)
{
	struct alone *a;

	wl_list_for_each(a, &shot.alones, link)
		if (a->source == source)
			alone_tidy(a);
	shot.sceneImpl->start(source, with_cursors);
}

static void alone_destroy(struct wl_listener *listener, void *data)
{
	struct alone *a = wl_container_of(listener, a, destroy);

	(void)data;
	wl_list_remove(&a->destroy.link);
	wl_list_remove(&a->frame.link);
	wl_list_remove(&a->surfacesDestroy.link);
	wl_list_remove(&a->link);
	wlr_scene_node_destroy(&a->scene->tree.node);
	free(a);
}

/* the source drawn from the scene, tidied before each frame */
static void alone_watch(struct alone *a)
{
	static struct wlr_ext_image_capture_source_v1_interface impl;
	struct wlr_scene_output *out;

	if (shot.sceneImpl == NULL) {
		shot.sceneImpl = a->source->impl;
		impl = *shot.sceneImpl;
		impl.start = alone_start;
	}
	a->source->impl = &impl;
	wl_list_insert(&shot.alones, &a->link);
	wl_list_init(&a->frame.link);
	a->frame.notify = alone_frame;
	if (!wl_list_empty(&a->scene->outputs)) {
		out = wl_container_of(a->scene->outputs.next, out, link);
		/* first in line: before the source draws */
		wl_list_insert(&out->output->events.frame.listener_list, &a->frame.link);
	}
	a->destroy.notify = alone_destroy;
	wl_signal_add(&a->source->events.destroy, &a->destroy);
	a->surfacesDestroy.notify = alone_surfaces_destroy;
	wl_signal_add(&a->surfaces->node.events.destroy, &a->surfacesDestroy);
	alone_tidy(a);
}

static void copy_buffer_node(struct wlr_scene_tree *root, struct wlr_scene_buffer *from)
{
	struct wlr_scene_buffer *b;

	if (from == NULL || from->buffer == NULL || !from->node.enabled)
		return;
	b = wlr_scene_buffer_create(root, from->buffer);
	if (b == NULL)
		return;
	wlr_scene_buffer_set_dest_size(b, from->dst_width, from->dst_height);
	wlr_scene_node_set_position(&b->node, from->node.x, from->node.y);
}

static void copy_rect_node(struct wlr_scene_tree *root, struct wlr_scene_rect *from)
{
	struct wlr_scene_rect *r;

	if (from == NULL || !from->node.enabled)
		return;
	r = wlr_scene_rect_create(root, from->width, from->height, from->color);
	if (r)
		wlr_scene_node_set_position(&r->node, from->node.x, from->node.y);
}

/* a program asks for the pixels of a window */
static void new_toplevel_source(struct wl_listener *listener, void *data)
{
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *req = data;
	struct wm_view *v = req->toplevel_handle ? req->toplevel_handle->data : NULL;
	struct wlr_ext_image_capture_source_v1 *source;
	struct wlr_surface *surface;
	struct wlr_scene_tree *root, *surfaces;
	struct alone *a;
	int gx = 0, gy = 0;

	(void)listener;
	if (v == NULL || !v->mapped || (surface = view_surface(v)) == NULL)
		return;
	a = calloc(1, sizeof(*a));
	if (a == NULL || (a->scene = wlr_scene_create()) == NULL) {
		free(a);
		return;
	}
	root = wlr_scene_tree_create(&a->scene->tree);
	copy_buffer_node(root, v->title);
	surfaces = root ? wlr_scene_subsurface_tree_create(root, surface) : NULL;
	if (v->toplevel) {
		/* the window's geometry starts inside its surface (its shadows): as xdg-shell's scene places it */
		gx = v->toplevel->base->geometry.x;
		gy = v->toplevel->base->geometry.y;
	}
	if (surfaces)
		wlr_scene_node_set_position(&surfaces->node, v->content->node.x - gx, v->content->node.y - gy);
	if (root) {
		copy_rect_node(root, v->sides[0]);
		copy_rect_node(root, v->sides[1]);
		copy_rect_node(root, v->sides[2]);
		copy_rect_node(root, v->sides[3]);
	}
	if (!v->shaded)
		copy_buffer_node(root, v->resizebar);
	source = root && surfaces ? wlr_ext_image_capture_source_v1_create_with_scene_node(
					    &root->node, wl_display_get_event_loop(shot.server->display),
					    shot.server->allocator, shot.server->renderer) :
				    NULL;
	if (source == NULL) {
		wlr_scene_node_destroy(&a->scene->tree.node);
		free(a);
		return;
	}
	a->surfaces = surfaces;
	a->view = v;
	a->source = source;
	alone_watch(a);
	wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(req, source);
}

static void toplevels_init(struct wm_server *server)
{
	shot.toplevels = wlr_ext_foreign_toplevel_list_v1_create(server->display, 1);
	wl_list_init(&shot.alones);
	shot.toplevelSources = wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(server->display, 1);
	if (shot.toplevelSources) {
		shot.newSource.notify = new_toplevel_source;
		wl_signal_add(&shot.toplevelSources->events.new_request, &shot.newSource);
	}
}

static void adjust_end(void);
static void label_show(const struct wlr_box *box);

static void end_choice(void)
{
	adjust_end();
	label_show(NULL);
	if (shot.choosing == CHOOSE_AREA)
		shot.server->capture_pending = false;
	shot.choosing = CHOOSE_NONE;
	if (shot.waiting)
		WMDBusFreeMessage(shot.waiting);
	shot.waiting = NULL;
	free(shot.waiter);
	shot.waiter = NULL;
}

static void cancel(void)
{
	if (shot.waiting)
		WMDBusReplyError(shot.bus, shot.waiting, CANCELLED, "cancelled");
	end_choice();
}

/* --- what the input sees (input.c) ----------------------------------------------- */

bool shot_choosing(void)
{
	return shot.choosing != CHOOSE_NONE;
}

/* Escape while choosing: nothing is captured */
bool shot_key(xkb_keysym_t sym)
{
	if (shot.adjust.on && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space)) {
		struct wlr_box box = shot.adjust.box;

		reply_box(shot.waiting, &box);
		end_choice();
		return true;
	}
	if (shot.choosing == CHOOSE_NONE || sym != XKB_KEY_Escape)
		return false;
	if (shot.server->selecting && shot.server->selecting_capture)
		return false;	/* input.c ends the drag first, then shot_area answers */
	cancel();
	return true;
}

static struct wm_view *window_at(double x, double y)
{
	struct wlr_surface *surface = NULL;
	double sx, sy;

	return view_at(shot.server, x, y, &surface, &sx, &sy);
}

/* SelectWindow: the click picks the window under it, and is not seen by anyone */
bool shot_button(bool pressed)
{
	struct wm_view *v;

	if (shot.choosing != CHOOSE_WINDOW)
		return false;
	if (!pressed)
		return true;
	v = window_at(shot.server->cursor->x, shot.server->cursor->y);
	if (v == NULL)
		return true;	/* the desktop: choose again */
	view_raise(v);
	reply_window(shot.waiting, v);
	end_choice();
	return true;
}

/* --- the rectangle: its size, its handles ---------------------------------------------- */

/* the size of the rectangle beside it, under its bottom right corner (above when it would leave
 * the layout); NULL: gone */
static void label_show(const struct wlr_box *box)
{
	struct wlr_buffer *buffer;
	struct wlr_box all;
	char text[64];
	int w, h, x, y;

	if (box == NULL || box->width <= 0 || box->height <= 0) {
		if (shot.label)
			wlr_scene_node_destroy(&shot.label->node);
		shot.label = NULL;
		return;
	}
	snprintf(text, sizeof(text), "%d \xc3\x97 %d", box->width, box->height);
	buffer = frame_text_buffer(text, "MenuTextFont", 13, &w, &h);
	if (buffer == NULL)
		return;
	if (shot.label == NULL)
		shot.label = wlr_scene_buffer_create(shot.server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(shot.label, buffer);
	wlr_buffer_drop(buffer);
	if (shot.label == NULL)
		return;
	wlr_output_layout_get_box(shot.server->output_layout, NULL, &all);
	x = box->x + box->width - w;
	y = box->y + box->height + 4;
	if (y + h > all.y + all.height)
		y = box->y - h - 4;	/* the bottom of the screen: above it */
	if (y < all.y)
		y = box->y + 4;	/* the whole height: inside it */
	if (x < all.x)
		x = all.x;
	wlr_scene_node_set_position(&shot.label->node, x, y);
	wlr_scene_node_raise_to_top(&shot.label->node);
}

/* the rectangle as PartialCaptureKey draws it, its size shown (input.c, while dragging) */
void shot_area_drawn(int x0, int y0, int x1, int y1)
{
	struct wlr_box b = { x0, y0, x1 - x0 + 1, y1 - y0 + 1 };

	label_show(x1 >= x0 && y1 >= y0 ? &b : NULL);
}

static void adjust_paint(void)
{
	static const float white[4] = { 1, 1, 1, 1 }, dark[4] = { 0, 0, 0, 0.6f };
	struct wlr_box b = shot.adjust.box;
	int i, x0 = b.x, y0 = b.y, x1 = b.x + b.width - 1, y1 = b.y + b.height - 1;
	int mx = b.x + b.width / 2, my = b.y + b.height / 2;
	int hx[8] = { x0, mx, x1, x1, x1, mx, x0, x0 }, hy[8] = { y0, y0, y0, my, y1, y1, y1, my };

	for (i = 0; i < 8; i++) {
		if (shot.adjust.edges[i] == NULL)
			shot.adjust.edges[i] = wlr_scene_rect_create(shot.server->overlay, 1, 1, i < 4 ? white : dark);
		if (shot.adjust.handles[i][0] == NULL) {
			shot.adjust.handles[i][0] = wlr_scene_rect_create(shot.server->overlay, HANDLE + 2, HANDLE + 2, dark);
			shot.adjust.handles[i][1] = wlr_scene_rect_create(shot.server->overlay, HANDLE, HANDLE, white);
		}
	}
	/* white on the edge, dark just outside: seen on any picture */
	wlr_scene_rect_set_size(shot.adjust.edges[0], b.width, 1);
	wlr_scene_node_set_position(&shot.adjust.edges[0]->node, x0, y0);
	wlr_scene_rect_set_size(shot.adjust.edges[1], b.width, 1);
	wlr_scene_node_set_position(&shot.adjust.edges[1]->node, x0, y1);
	wlr_scene_rect_set_size(shot.adjust.edges[2], 1, b.height);
	wlr_scene_node_set_position(&shot.adjust.edges[2]->node, x0, y0);
	wlr_scene_rect_set_size(shot.adjust.edges[3], 1, b.height);
	wlr_scene_node_set_position(&shot.adjust.edges[3]->node, x1, y0);
	wlr_scene_rect_set_size(shot.adjust.edges[4], b.width + 2, 1);
	wlr_scene_node_set_position(&shot.adjust.edges[4]->node, x0 - 1, y0 - 1);
	wlr_scene_rect_set_size(shot.adjust.edges[5], b.width + 2, 1);
	wlr_scene_node_set_position(&shot.adjust.edges[5]->node, x0 - 1, y1 + 1);
	wlr_scene_rect_set_size(shot.adjust.edges[6], 1, b.height + 2);
	wlr_scene_node_set_position(&shot.adjust.edges[6]->node, x0 - 1, y0 - 1);
	wlr_scene_rect_set_size(shot.adjust.edges[7], 1, b.height + 2);
	wlr_scene_node_set_position(&shot.adjust.edges[7]->node, x1 + 1, y0 - 1);
	for (i = 0; i < 8; i++) {
		wlr_scene_node_set_position(&shot.adjust.handles[i][0]->node, hx[i] - HANDLE / 2 - 1, hy[i] - HANDLE / 2 - 1);
		wlr_scene_node_set_position(&shot.adjust.handles[i][1]->node, hx[i] - HANDLE / 2, hy[i] - HANDLE / 2);
		wlr_scene_node_raise_to_top(&shot.adjust.handles[i][0]->node);
		wlr_scene_node_raise_to_top(&shot.adjust.handles[i][1]->node);
	}
	label_show(&b);
}

static void adjust_end(void)
{
	int i;

	for (i = 0; i < 8; i++) {
		if (shot.adjust.edges[i])
			wlr_scene_node_destroy(&shot.adjust.edges[i]->node);
		if (shot.adjust.handles[i][0])
			wlr_scene_node_destroy(&shot.adjust.handles[i][0]->node);
		if (shot.adjust.handles[i][1])
			wlr_scene_node_destroy(&shot.adjust.handles[i][1]->node);
		shot.adjust.edges[i] = NULL;
		shot.adjust.handles[i][0] = shot.adjust.handles[i][1] = NULL;
	}
	shot.adjust.on = false;
	shot.adjust.grab = GRAB_NONE;
}

/* what the pointer at (x, y) would take: a handle, the inside, or a new rectangle */
static int grab_at(double x, double y)
{
	struct wlr_box b = shot.adjust.box;
	double x1 = b.x + b.width - 1, y1 = b.y + b.height - 1, slack = HANDLE;
	bool w = fabs(x - b.x) <= slack, e = fabs(x - x1) <= slack, n = fabs(y - b.y) <= slack, s = fabs(y - y1) <= slack;
	bool inX = x >= b.x - slack && x <= x1 + slack, inY = y >= b.y - slack && y <= y1 + slack;

	if (n && w)
		return GRAB_NW;
	if (n && e)
		return GRAB_NE;
	if (s && w)
		return GRAB_SW;
	if (s && e)
		return GRAB_SE;
	if (n && inX)
		return GRAB_N;
	if (s && inX)
		return GRAB_S;
	if (w && inY)
		return GRAB_W;
	if (e && inY)
		return GRAB_E;
	if (x >= b.x && x <= x1 && y >= b.y && y <= y1)
		return GRAB_MOVE;
	return GRAB_NEW;
}

static const char *grab_cursor(int grab)
{
	static const char *const names[] = { [GRAB_NONE] = "crosshair", [GRAB_MOVE] = "move",
					     [GRAB_N] = "n-resize",	 [GRAB_S] = "s-resize",
					     [GRAB_E] = "e-resize",	 [GRAB_W] = "w-resize",
					     [GRAB_NE] = "ne-resize",	 [GRAB_NW] = "nw-resize",
					     [GRAB_SE] = "se-resize",	 [GRAB_SW] = "sw-resize",
					     [GRAB_NEW] = "crosshair" };

	return names[grab];
}

/* the pointer moved: the rectangle follows what it holds; false when no rectangle is adjusted */
bool shot_area_motion(void)
{
	double x = shot.server->cursor->x, y = shot.server->cursor->y, dx, dy;
	struct wlr_box b, f = shot.adjust.fromBox;
	int x0 = f.x, y0 = f.y, x1 = f.x + f.width - 1, y1 = f.y + f.height - 1, g = shot.adjust.grab, t;

	if (!shot.adjust.on)
		return false;
	if (g == GRAB_NONE) {
		input_set_cursor(shot.server, grab_cursor(grab_at(x, y)));
		return true;
	}
	dx = x - shot.adjust.fromX;
	dy = y - shot.adjust.fromY;
	if (g == GRAB_MOVE) {
		struct wlr_box all;

		wlr_output_layout_get_box(shot.server->output_layout, NULL, &all);
		b = f;
		b.x = (int)(f.x + dx);
		b.y = (int)(f.y + dy);
		/* kept on the screens */
		if (b.x < all.x)
			b.x = all.x;
		if (b.y < all.y)
			b.y = all.y;
		if (b.x + b.width > all.x + all.width)
			b.x = all.x + all.width - b.width;
		if (b.y + b.height > all.y + all.height)
			b.y = all.y + all.height - b.height;
	} else {
		if (g == GRAB_NEW) {
			x0 = (int)shot.adjust.fromX;
			y0 = (int)shot.adjust.fromY;
			x1 = (int)x;
			y1 = (int)y;
		}
		if (g == GRAB_W || g == GRAB_NW || g == GRAB_SW)
			x0 = (int)(f.x + dx);
		if (g == GRAB_E || g == GRAB_NE || g == GRAB_SE)
			x1 = (int)(f.x + f.width - 1 + dx);
		if (g == GRAB_N || g == GRAB_NW || g == GRAB_NE)
			y0 = (int)(f.y + dy);
		if (g == GRAB_S || g == GRAB_SW || g == GRAB_SE)
			y1 = (int)(f.y + f.height - 1 + dy);
		if (x1 < x0) {
			t = x0;
			x0 = x1;
			x1 = t;
		}
		if (y1 < y0) {
			t = y0;
			y0 = y1;
			y1 = t;
		}
		b.x = x0;
		b.y = y0;
		b.width = x1 - x0 + 1;
		b.height = y1 - y0 + 1;
	}
	shot.adjust.box = b;
	adjust_paint();
	return true;
}

/* a button on the adjusted rectangle: holds a handle, the inside or starts another; a double
 * click inside takes it. False when no rectangle is adjusted */
bool shot_area_button(bool pressed, uint32_t time)
{
	double x = shot.server->cursor->x, y = shot.server->cursor->y;

	if (!shot.adjust.on)
		return false;
	if (!pressed) {
		shot.adjust.grab = GRAB_NONE;
		if (shot.adjust.box.width < 4 && shot.adjust.box.height < 4)
			shot.adjust.box = shot.adjust.fromBox;	/* a new one not dragged: the old one back */
		adjust_paint();
		return true;
	}
	shot.adjust.grab = grab_at(x, y);
	if (shot.adjust.grab == GRAB_MOVE && time - shot.adjust.lastPress < DOUBLE_CLICK_MS) {
		struct wlr_box box = shot.adjust.box;

		reply_box(shot.waiting, &box);
		end_choice();
		return true;
	}
	shot.adjust.lastPress = time;
	shot.adjust.fromX = x;
	shot.adjust.fromY = y;
	shot.adjust.fromBox = shot.adjust.box;
	return true;
}

/* the pointer over the windows while a choice is made: a crosshair, and they do not see it */
bool shot_pointer(void)
{
	if (shot.choosing == CHOOSE_NONE && !shot.server->capture_pending)
		return false;
	if (shot.adjust.on)
		return shot_area_motion();
	wlr_seat_pointer_clear_focus(shot.server->seat);
	input_set_cursor(shot.server, "crosshair");
	return true;
}

/* the rectangle of PartialCaptureKey ended: true when SelectArea asked for it */
bool shot_area(const struct wlr_box *box)
{
	struct wm_view *v;

	if (shot.choosing != CHOOSE_AREA)
		return false;
	if (box->width < 4 && box->height < 4) {
		/* a click: the window under it, else nothing */
		v = window_at(box->x, box->y);
		if (v == NULL) {
			cancel();
			return true;
		}
		struct wlr_box frame = view_frame_box(v);

		view_raise(v);
		reply_box(shot.waiting, &frame);
	} else if (defaults_bool("AdjustCaptureArea", true)) {
		/* let go: its handles move and resize it until it is taken */
		shot.adjust.on = true;
		shot.adjust.box = *box;
		shot.adjust.grab = GRAB_NONE;
		shot.adjust.lastPress = 0;
		adjust_paint();
		return true;
	} else {
		reply_box(shot.waiting, box);
	}
	end_choice();
	return true;
}

/* --- a capture being copied ----------------------------------------------------------- */

static void capture_end(bool taken)
{
	notify_hide(false);
	free(shot.capturer);
	shot.capturer = NULL;
	if (shot.captureTimer)
		wl_event_source_timer_update(shot.captureTimer, 0);
	if (taken)
		sound_play("screen-capture");
}

static int capture_expired(void *data)
{
	(void)data;
	capture_end(false);
	return 0;
}

static void capture_begin(WMDBusMessage *call)
{
	const char *sender = WMDBusMessageSender(call);

	osd_hide();
	notify_hide(true);
	free(shot.capturer);
	shot.capturer = sender ? strdup(sender) : NULL;
	if (shot.captureTimer == NULL)
		shot.captureTimer = wl_event_loop_add_timer(wl_display_get_event_loop(shot.server->display),
							    capture_expired, NULL);
	if (shot.captureTimer)
		wl_event_source_timer_update(shot.captureTimer, CAPTURE_MS);
}

static bool bool_arg(WMDBusMessage *call, int i)
{
	WMPropList *args = WMDBusMessageArguments(call);
	bool v = false;

	if (args && WMGetPropListItemCount(args) > i && WMIsPLString(WMGetFromPLArray(args, i))) {
		const char *t = WMGetFromPLString(WMGetFromPLArray(args, i));

		v = strcmp(t, "1") == 0 || strcmp(t, "true") == 0 || strcmp(t, "YES") == 0;
	}
	if (args)
		WMReleasePropList(args);
	return v;
}

/* --- the clipboard kept by Waymaker ------------------------------------------------------- */

static bool read_file(const char *path, unsigned char **data, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf = NULL;
	size_t n = 0, cap = 0;

	if (f == NULL)
		return false;
	for (;;) {
		size_t got;

		if (n == cap) {
			unsigned char *bigger;

			cap = cap ? cap * 2 : 1 << 16;
			if (cap > CLIP_MAX || (bigger = realloc(buf, cap)) == NULL) {
				free(buf);
				fclose(f);
				return false;
			}
			buf = bigger;
		}
		got = fread(buf + n, 1, cap - n, f);
		n += got;
		if (got == 0)
			break;
	}
	fclose(f);
	if (n == 0) {
		free(buf);
		return false;
	}
	*data = buf;
	*size = n;
	return true;
}

static void keep_clipboard(WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call);
	const char *path = NULL, *mime = NULL;
	unsigned char *data = NULL;
	size_t size = 0;

	if (args && WMGetPropListItemCount(args) >= 2 && WMIsPLString(WMGetFromPLArray(args, 0)) &&
	    WMIsPLString(WMGetFromPLArray(args, 1))) {
		path = WMGetFromPLString(WMGetFromPLArray(args, 0));
		mime = WMGetFromPLString(WMGetFromPLArray(args, 1));
	}
	if (path == NULL || mime == NULL || *mime == 0 || !read_file(path, &data, &size) ||
	    !selection_keep(shot.server, mime, data, size)) {	/* the data is selection_keep's */
		WMDBusReplyError(shot.bus, call, IFACE ".Error.NoFile", "the file cannot be read");
		if (args)
			WMReleasePropList(args);
		return;
	}
	wlr_log(WLR_INFO, "screenshot: %zu bytes of %s kept on the clipboard", size, mime);
	WMDBusReply(shot.bus, call, "", NULL);
	WMReleasePropList(args);
}

/* --- the calls ------------------------------------------------------------------------ */

#define CONTENT_ARGS                                                                                     \
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/>" \
	"<arg type=\"i\" direction=\"out\"/><arg type=\"s\" direction=\"out\"/>"

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" IFACE "\">\n"
	"  <method name=\"SelectArea\"><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/>"
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/></method>\n"
	"  <method name=\"SelectWindow\"><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/>"
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"s\" direction=\"out\"/>"
	CONTENT_ARGS "</method>\n"
	"  <method name=\"ActiveWindow\"><arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/>"
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"s\" direction=\"out\"/>"
	CONTENT_ARGS "</method>\n"
	"  <method name=\"Windows\"><arg type=\"a(uiiiisssiiiii)\" direction=\"out\"/></method>\n"
	"  <method name=\"ShowWindow\"><arg type=\"u\" name=\"id\" direction=\"in\"/>"
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/>"
	"<arg type=\"i\" direction=\"out\"/><arg type=\"i\" direction=\"out\"/><arg type=\"s\" direction=\"out\"/>"
	CONTENT_ARGS "</method>\n"
	"  <method name=\"PointerOutput\"><arg type=\"s\" direction=\"out\"/></method>\n"
	"  <method name=\"Countdown\"><arg type=\"u\" name=\"seconds\" direction=\"in\"/></method>\n"
	"  <method name=\"BeginCapture\"/>\n"
	"  <method name=\"EndCapture\"><arg type=\"b\" name=\"taken\" direction=\"in\"/></method>\n"
	"  <method name=\"KeepOnTop\"><arg type=\"s\" name=\"app_id\" direction=\"in\"/></method>\n"
	"  <method name=\"KeepClipboard\"><arg type=\"s\" name=\"path\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"type\" direction=\"in\"/></method>\n"
	" </interface>\n"
	"</node>\n";

static bool is(const char *a, const char *b)
{
	return a && strcmp(a, b) == 0;
}

static struct wm_view *focused_view(void)
{
	struct wm_view *v;

	wl_list_for_each(v, &shot.server->views, link)
		if (v->mapped && v->focused)
			return v;
	return NULL;
}

static void list_windows(WMDBusMessage *call)
{
	WMPropList *all = WMCreatePLArray(NULL), *row, *out;
	struct wm_view *v;

	wl_list_for_each(v, &shot.server->views, link) {
		struct wlr_box b;

		if (!v->mapped)
			continue;
		b = view_frame_box(v);
		row = WMCreatePLArray(NULL);
		add_int(row, (int)v->order);
		add_int(row, b.x);
		add_int(row, b.y);
		add_int(row, b.width);
		add_int(row, b.height);
		add_string(row, view_title(v));
		add_string(row, view_app_id(v));
		add_string(row, view_identifier(v));
		{
			struct wlr_box c = content_box(v);

			add_int(row, c.x);
			add_int(row, c.y);
			add_int(row, c.width);
			add_int(row, c.height);
		}
		add_int(row, view_on_screen(v) ? 1 : 0);	/* shown now: on this workspace, not miniaturized */
		if (v->ext_handle) {
			struct wlr_ext_foreign_toplevel_handle_v1_state st;

			toplevel_state(v, &st);	/* its title as it is now */
			wlr_ext_foreign_toplevel_handle_v1_update_state(v->ext_handle, &st);
		}
		WMAddToPLArray(all, row);
		WMReleasePropList(row);
	}
	out = WMCreatePLArray(all, NULL);
	WMDBusReply(shot.bus, call, "a(uiiiisssiiiii)", out);
	WMReleasePropList(out);
	WMReleasePropList(all);
}

static void show_window(WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call);
	unsigned long id = 0;
	struct wm_view *v, *found = NULL;

	if (args && WMGetPropListItemCount(args) >= 1 && WMIsPLString(WMGetFromPLArray(args, 0)))
		id = strtoul(WMGetFromPLString(WMGetFromPLArray(args, 0)), NULL, 10);
	if (args)
		WMReleasePropList(args);
	wl_list_for_each(v, &shot.server->views, link)
		if (v->mapped && v->order == id)
			found = v;
	if (found == NULL) {
		WMDBusReplyError(shot.bus, call, IFACE ".Error.NoWindow", "no such window");
		return;
	}
	view_activate(found);
	view_raise(found);
	reply_window(call, found);
}

static void pointer_output(WMDBusMessage *call)
{
	struct wlr_output *o = wlr_output_layout_output_at(shot.server->output_layout, shot.server->cursor->x,
							    shot.server->cursor->y);
	WMPropList *v = WMCreatePLString(o ? o->name : ""), *out = WMCreatePLArray(v, NULL);

	WMDBusReply(shot.bus, call, "s", out);
	WMReleasePropList(out);
	WMReleasePropList(v);
}

/* a choice made by the user: the call waits; true when the message is kept */
static bool start_choice(WMDBusMessage *call, int what)
{
	const char *sender = WMDBusMessageSender(call);

	if (shot.choosing != CHOOSE_NONE || shot.server->selecting || shot.server->capture_pending) {
		WMDBusReplyError(shot.bus, call, IFACE ".Error.Busy", "already choosing");
		return false;
	}
	shot.choosing = what;
	shot.waiting = call;
	shot.waiter = sender ? strdup(sender) : NULL;
	if (what == CHOOSE_AREA)
		shot.server->capture_pending = true;	/* input.c: the next drag on the screen */
	input_set_cursor(shot.server, "crosshair");
	return true;
}

/* a program gone from the bus: its choice ends */
static void name_lost(WMDBusMessage *signal)
{
	WMPropList *args;

	if (!is(WMDBusMessageSender(signal), BUS_NAME) || (shot.waiter == NULL && shot.capturer == NULL))
		return;
	args = WMDBusMessageArguments(signal);
	if (args && WMGetPropListItemCount(args) == 3 && WMIsPLString(WMGetFromPLArray(args, 0)) &&
	    WMIsPLString(WMGetFromPLArray(args, 2)) && *WMGetFromPLString(WMGetFromPLArray(args, 2)) == 0) {
		const char *gone = WMGetFromPLString(WMGetFromPLArray(args, 0));

		if (shot.waiter && strcmp(gone, shot.waiter) == 0)
			end_choice();
		if (shot.capturer && strcmp(gone, shot.capturer) == 0)
			capture_end(false);
	}
	if (args)
		WMReleasePropList(args);
}

/* true when the message was kept (a choice waiting) */
static bool dispatch(WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);
	bool ours = is(WMDBusMessagePath(msg), PATH) && (iface == NULL || is(iface, IFACE));
	struct wm_view *v;

	if (WMDBusMessageIsSignal(msg)) {
		if (is(iface, BUS_NAME) && is(member, "NameOwnerChanged"))
			name_lost(msg);
		return false;
	}
	if (!WMDBusMessageIsCall(msg) || member == NULL)
		return false;
	if (ours && strcmp(member, "SelectArea") == 0)
		return start_choice(msg, CHOOSE_AREA);
	if (ours && strcmp(member, "SelectWindow") == 0)
		return start_choice(msg, CHOOSE_WINDOW);
	if (ours && strcmp(member, "ActiveWindow") == 0) {
		if ((v = focused_view()) != NULL)
			reply_window(msg, v);
		else
			WMDBusReplyError(shot.bus, msg, IFACE ".Error.NoWindow", "no window has the focus");
	} else if (ours && strcmp(member, "Windows") == 0) {
		list_windows(msg);
	} else if (ours && strcmp(member, "ShowWindow") == 0) {
		show_window(msg);
	} else if (ours && strcmp(member, "PointerOutput") == 0) {
		pointer_output(msg);
	} else if (ours && strcmp(member, "Countdown") == 0) {
		WMPropList *args = WMDBusMessageArguments(msg);
		int n = args && WMGetPropListItemCount(args) > 0 && WMIsPLString(WMGetFromPLArray(args, 0)) ?
				atoi(WMGetFromPLString(WMGetFromPLArray(args, 0))) : 0;

		if (args)
			WMReleasePropList(args);
		osd_countdown(shot.server, n > 99 ? 99 : n);
		WMDBusReply(shot.bus, msg, "", NULL);
	} else if (ours && strcmp(member, "BeginCapture") == 0) {
		capture_begin(msg);
		WMDBusReply(shot.bus, msg, "", NULL);
	} else if (ours && strcmp(member, "EndCapture") == 0) {
		capture_end(bool_arg(msg, 0));
		WMDBusReply(shot.bus, msg, "", NULL);
	} else if (ours && strcmp(member, "KeepOnTop") == 0) {
		keep_on_top(msg);
	} else if (ours && strcmp(member, "KeepClipboard") == 0) {
		keep_clipboard(msg);
	} else if (is(iface, "org.freedesktop.DBus.Introspectable") && strcmp(member, "Introspect") == 0) {
		WMPropList *s = WMCreatePLString(introspection), *out = WMCreatePLArray(s, NULL);

		WMDBusReply(shot.bus, msg, "s", out);
		WMReleasePropList(out);
		WMReleasePropList(s);
	} else if (is(iface, "org.freedesktop.DBus.Peer") && strcmp(member, "Ping") == 0) {
		WMDBusReply(shot.bus, msg, "", NULL);
	} else {
		WMDBusReplyError(shot.bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
	}
	return false;
}

/* --- the connection ------------------------------------------------------------------- */

static void stop(void)
{
	end_choice();
	if (shot.capturer)
		capture_end(false);
	if (shot.captureTimer)
		wl_event_source_remove(shot.captureTimer);
	shot.captureTimer = NULL;
	if (shot.source)
		wl_event_source_remove(shot.source);
	shot.source = NULL;
	WMDBusClose(shot.bus);
	shot.bus = NULL;
}

static int readable(int fd, uint32_t mask, void *data)
{
	(void)fd;
	(void)data;
	if (shot.bus == NULL)
		return 0;
	do {
		WMDBusMessage *msg;

		if (!(mask & WL_EVENT_READABLE) && WMDBusQueued(shot.bus) == 0) {
			wlr_log(WLR_ERROR, "screenshot: the session bus is gone");
			stop();
			return 0;
		}
		msg = WMDBusRead(shot.bus);
		if (msg == NULL) {
			wlr_log(WLR_ERROR, "screenshot: the session bus is gone");
			stop();
			return 0;
		}
		if (!dispatch(msg))
			WMDBusFreeMessage(msg);
		mask = 0;
	} while (shot.bus && WMDBusQueued(shot.bus) > 0);
	return 0;
}

void shot_init(struct wm_server *server)
{
	shot.server = server;
	toplevels_init(server);
}

void shot_bus_init(void)
{
	struct wm_server *server = shot.server;
	WMPropList *rule, *args;

	shot.bus = WMDBusOpenSession();
	if (shot.bus == NULL) {
		wlr_log(WLR_INFO, "screenshot: no session bus, wmshot captures only whole monitors");
		return;
	}
	make_name();
	if (!WMDBusRequestName(shot.bus, shot.name)) {
		wlr_log(WLR_INFO, "screenshot: %s belongs to another program", shot.name);
		stop();
		return;
	}
	rule = WMCreatePLString("type='signal',sender='" BUS_NAME "',interface='" BUS_NAME "',"
				"member='NameOwnerChanged'");
	args = WMCreatePLArray(rule, NULL);
	WMDBusCall(shot.bus, BUS_NAME, "/org/freedesktop/DBus", BUS_NAME, "AddMatch", "s", args);
	WMReleasePropList(args);
	WMReleasePropList(rule);
	shot.source = wl_event_loop_add_fd(wl_display_get_event_loop(server->display), WMDBusFD(shot.bus),
					   WL_EVENT_READABLE, readable, NULL);
	if (WMDBusQueued(shot.bus) > 0)
		readable(WMDBusFD(shot.bus), WL_EVENT_READABLE, NULL);
	wlr_log(WLR_INFO, "screenshot: %s on the session bus", shot.name);
}

void shot_finish(void)
{
	if (shot.toplevelSources)
		wl_list_remove(&shot.newSource.link);
	shot.toplevelSources = NULL;
	if (shot.bus)
		stop();
}
