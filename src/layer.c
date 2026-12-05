/*
 * layer.c -- wlr-layer-shell: panels, wallpapers, launchers, screenshot tools
 *
 * Programs outside Window Maker's world put surfaces on the four layers of
 * the protocol: background (swaybg), bottom, top (waybar), overlay (slurp,
 * fuzzel, notifications). Each layer is a tree of the scene:
 *
 *   background  over Waymaker's own WorkspaceBack
 *   bottom      under every window
 *   top         over the windows and the Dock, under fullscreen windows
 *   overlay     over everything
 *
 * Surfaces with an exclusive zone (a panel) take it from the usable area of
 * their output, as the Dock's column is taken (dock_usable_area): maximized
 * and placed windows leave them free. A surface asking for the keyboard
 * exclusively (slurp, a lock screen) has it while mapped; one asking on
 * demand gets it when clicked.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/log.h>

struct wm_layer {
	struct wl_list link;	/* layers */
	struct wlr_layer_surface_v1 *surface;
	struct wlr_scene_layer_surface_v1 *scene;
	struct wlr_scene_tree *popups;	/* over the layers, at the surface's position */
	enum zwlr_layer_shell_v1_layer layer;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_popup;
	struct wl_listener output_destroy;
};

struct wm_layer_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wm_layer *layer;
	struct wl_listener commit;
	struct wl_listener destroy;
};

static struct {
	struct wm_server *server;
	struct wlr_layer_shell_v1 *shell;
	struct wl_listener new_surface;
	struct wl_list layers;	/* wm_layer.link */
	struct wlr_scene_tree *popups;	/* the popups of every layer, over the overlay layer */
	struct wm_layer *focused;	/* has the keyboard (exclusive or clicked) */
} ls;

static struct wlr_scene_tree *layer_tree(enum zwlr_layer_shell_v1_layer layer)
{
	return ls.server->layers[layer <= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY ? layer : ZWLR_LAYER_SHELL_V1_LAYER_TOP];
}

static struct wm_output *find_output(struct wlr_output *wlr_output)
{
	struct wm_output *output;

	wl_list_for_each(output, &ls.server->outputs, link)
		if (output->wlr_output == wlr_output)
			return output;
	return NULL;
}

static void place_popups(struct wm_layer *layer)
{
	wlr_scene_node_set_position(&layer->popups->node, layer->scene->tree->node.x, layer->scene->tree->node.y);
}

/* the surfaces of one output where their anchors, margins and sizes put them,
 * the panels first: what they keep for themselves is not the others' */
static void arrange_output(struct wm_output *output)
{
	struct wlr_box full, usable;
	struct wm_layer *layer;
	int pass, l;

	wlr_output_layout_get_box(ls.server->output_layout, output->wlr_output, &full);
	usable = full;
	for (pass = 0; pass < 2; pass++)
		for (l = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; l >= ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND; l--)
			wl_list_for_each(layer, &ls.layers, link) {
				struct wlr_layer_surface_v1 *s = layer->surface;

				if (s->output != output->wlr_output || !s->initialized || (int)layer->layer != l ||
				    (pass == 0) != (s->current.exclusive_zone > 0))
					continue;
				wlr_scene_layer_surface_v1_configure(layer->scene, &full, &usable);
				place_popups(layer);
			}
	output->usable = usable;
}

static void arrange(void)
{
	struct wm_output *output;
	bool changed = false;

	wl_list_for_each(output, &ls.server->outputs, link) {
		struct wlr_box before = output->usable;

		arrange_output(output);
		changed = changed || memcmp(&before, &output->usable, sizeof(before)) != 0;
	}
	if (changed)
		view_arrange_maximized(ls.server);	/* maximized windows grow or shrink with the panels */
}

/* the keyboard back to the focused window (a layer surface let it go) */
static void refocus_window(struct wlr_surface *leaving)
{
	struct wlr_seat *seat = ls.server->seat;
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	struct wm_view *view;

	ls.focused = NULL;
	if (seat->keyboard_state.focused_surface != leaving)
		return;
	wl_list_for_each(view, &ls.server->views, link)
		if (view->focused && view_surface(view) && keyboard) {
			wlr_seat_keyboard_notify_enter(seat, view_surface(view), keyboard->keycodes,
						       keyboard->num_keycodes, &keyboard->modifiers);
			return;
		}
	wlr_seat_keyboard_clear_focus(seat);
}

static void focus(struct wm_layer *layer)
{
	struct wlr_seat *seat = ls.server->seat;
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);

	ls.focused = layer;
	if (keyboard)
		wlr_seat_keyboard_notify_enter(seat, layer->surface->surface, keyboard->keycodes,
					       keyboard->num_keycodes, &keyboard->modifiers);
	else
		wlr_seat_keyboard_notify_enter(seat, layer->surface->surface, NULL, 0, NULL);
}

bool layer_keyboard_exclusive(void)
{
	return ls.focused && ls.focused->surface->surface->mapped &&
		ls.focused->surface->current.keyboard_interactive ==
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		ls.focused->layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}

/* a layer surface (or one of its subsurfaces) under a point, the topmost thing there */
bool layer_surface_at(struct wm_server *server, double lx, double ly, struct wlr_surface **surface, double *sx,
		      double *sy)
{
	struct wlr_scene_node *node;
	struct wlr_scene_surface *scene_surface;
	struct wlr_scene_tree *tree;
	int i;

	/* no layer surface at the point (most of the pointer's moves): no look at the whole scene */
	for (i = 0; i < 4; i++)
		if (wlr_scene_node_at(&server->layers[i]->node, lx, ly, sx, sy))
			break;
	if (i == 4 && !(ls.popups && wlr_scene_node_at(&ls.popups->node, lx, ly, sx, sy)))
		return false;
	node = wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER)
		return false;
	scene_surface = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (scene_surface == NULL)
		return false;
	for (tree = node->parent; tree; tree = tree->node.parent) {
		for (i = 0; i < 4; i++)
			if (tree == server->layers[i])
				break;
		if (i < 4 || (ls.popups && tree == ls.popups))
			break;
	}
	if (tree == NULL)
		return false;
	*surface = scene_surface->surface;
	return true;
}

/* a button on a layer surface: the keyboard to it when it takes it on demand */
void layer_clicked(struct wlr_surface *surface)
{
	struct wlr_layer_surface_v1 *s = wlr_layer_surface_v1_try_from_wlr_surface(
		wlr_surface_get_root_surface(surface));
	struct wm_layer *layer = s ? s->data : NULL;

	if (layer == NULL || layer_keyboard_exclusive())
		return;
	if (s->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE)
		focus(layer);
}

/* --- popups (a panel's menus) ----------------------------------------------------- */

static void popup_commit(struct wl_listener *listener, void *data)
{
	struct wm_layer_popup *popup = wl_container_of(listener, popup, commit);
	struct wlr_layer_surface_v1 *s = popup->layer->surface;
	struct wlr_box box;

	(void)data;
	if (!popup->xdg_popup->base->initial_commit)
		return;
	/* the output's box, relative to the surface */
	if (s->output) {
		wlr_output_layout_get_box(ls.server->output_layout, s->output, &box);
		box.x -= popup->layer->scene->tree->node.x;
		box.y -= popup->layer->scene->tree->node.y;
		wlr_xdg_popup_unconstrain_from_box(popup->xdg_popup, &box);
	}
	wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
}

static void popup_destroy(struct wl_listener *listener, void *data)
{
	struct wm_layer_popup *popup = wl_container_of(listener, popup, destroy);

	(void)data;
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void layer_new_popup(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, new_popup);
	struct wlr_xdg_popup *xdg_popup = data;
	struct wm_layer_popup *popup = calloc(1, sizeof(*popup));

	if (popup == NULL)
		return;
	/* the popups of a popup follow in view.c, from this scene tree */
	xdg_popup->base->data = wlr_scene_xdg_surface_create(layer->popups, xdg_popup->base);
	popup->xdg_popup = xdg_popup;
	popup->layer = layer;
	popup->commit.notify = popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

/* --- the surfaces ----------------------------------------------------------------- */

static void layer_map(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, map);

	(void)data;
	arrange();
	if (layer->surface->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
	    layer->layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP)
		focus(layer);
}

static void layer_unmap(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, unmap);

	(void)data;
	if (ls.focused == layer)
		refocus_window(layer->surface->surface);
	arrange();
}

static void layer_commit(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, commit);
	struct wlr_layer_surface_v1 *s = layer->surface;

	(void)data;
	if (!s->initialized)
		return;
	if (s->current.layer != layer->layer) {
		layer->layer = s->current.layer;
		wlr_scene_node_reparent(&layer->scene->tree->node, layer_tree(layer->layer));
	}
	if (s->initial_commit || s->current.committed) {
		arrange();
		/* exclusive asked once mapped: the keyboard now */
		if (s->surface->mapped && ls.focused != layer &&
		    s->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		    layer->layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP)
			focus(layer);
		else if (ls.focused == layer &&
			 s->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE)
			refocus_window(s->surface);
	}
}

static void layer_destroy(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, destroy);

	(void)data;
	if (ls.focused == layer)
		refocus_window(layer->surface->surface);
	wl_list_remove(&layer->link);
	wl_list_remove(&layer->map.link);
	wl_list_remove(&layer->unmap.link);
	wl_list_remove(&layer->commit.link);
	wl_list_remove(&layer->destroy.link);
	wl_list_remove(&layer->new_popup.link);
	wl_list_remove(&layer->output_destroy.link);
	wlr_scene_node_destroy(&layer->popups->node);
	/* the scene tree goes with the surface (wlr_scene_layer_surface_v1) */
	free(layer);
	arrange();
}

/* its output went away: so does the surface (the client is told it closed) */
static void layer_output_destroy(struct wl_listener *listener, void *data)
{
	struct wm_layer *layer = wl_container_of(listener, layer, output_destroy);

	(void)data;
	wl_list_remove(&layer->output_destroy.link);
	wl_list_init(&layer->output_destroy.link);
	layer->surface->output = NULL;
	wlr_layer_surface_v1_destroy(layer->surface);
}

static void new_surface(struct wl_listener *listener, void *data)
{
	struct wlr_layer_surface_v1 *s = data;
	struct wm_layer *layer;

	(void)listener;
	/* no output asked: the one under the pointer */
	if (s->output == NULL) {
		struct wlr_output *o = wlr_output_layout_output_at(ls.server->output_layout, ls.server->cursor->x,
								   ls.server->cursor->y);

		if (o == NULL && output_primary(ls.server))
			o = output_primary(ls.server)->wlr_output;
		if (o == NULL) {
			wlr_layer_surface_v1_destroy(s);
			return;
		}
		s->output = o;
	}
	if (find_output(s->output) == NULL) {
		wlr_layer_surface_v1_destroy(s);
		return;
	}
	layer = calloc(1, sizeof(*layer));
	if (layer == NULL) {
		wlr_layer_surface_v1_destroy(s);
		return;
	}
	layer->surface = s;
	layer->layer = s->pending.layer;
	layer->scene = wlr_scene_layer_surface_v1_create(layer_tree(layer->layer), s);
	layer->popups = wlr_scene_tree_create(ls.popups);
	s->data = layer;
	layer->map.notify = layer_map;
	wl_signal_add(&s->surface->events.map, &layer->map);
	layer->unmap.notify = layer_unmap;
	wl_signal_add(&s->surface->events.unmap, &layer->unmap);
	layer->commit.notify = layer_commit;
	wl_signal_add(&s->surface->events.commit, &layer->commit);
	layer->destroy.notify = layer_destroy;
	wl_signal_add(&s->events.destroy, &layer->destroy);
	layer->new_popup.notify = layer_new_popup;
	wl_signal_add(&s->events.new_popup, &layer->new_popup);
	layer->output_destroy.notify = layer_output_destroy;
	wl_signal_add(&s->output->events.destroy, &layer->output_destroy);
	wl_list_insert(&ls.layers, &layer->link);
	wlr_log(WLR_DEBUG, "layer surface %s on %s, layer %d", s->namespace ? s->namespace : "",
		s->output->name, (int)layer->layer);
}

/* an output was added or changed: every surface where it now goes */
void layer_output_changed(struct wm_server *server)
{
	if (ls.server)
		arrange();
}

/* the usable part of an output's box, without the panels' exclusive zones */
void layer_usable_area(struct wm_server *server, struct wlr_box *box)
{
	struct wm_output *output;

	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_box full, cut;

		if (output->usable.width <= 0 || output->usable.height <= 0)
			continue;
		wlr_output_layout_get_box(server->output_layout, output->wlr_output, &full);
		if (!wlr_box_intersection(&cut, box, &full))
			continue;
		if (wlr_box_intersection(&cut, box, &output->usable))
			*box = cut;
		return;
	}
}

void layer_init(struct wm_server *server)
{
	ls.server = server;
	wl_list_init(&ls.layers);
	ls.popups = wlr_scene_tree_create(server->layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]->node.parent);
	ls.shell = wlr_layer_shell_v1_create(server->display, 4);
	ls.new_surface.notify = new_surface;
	wl_signal_add(&ls.shell->events.new_surface, &ls.new_surface);
}

void layer_finish(void)
{
	if (ls.shell)
		wl_list_remove(&ls.new_surface.link);
}
