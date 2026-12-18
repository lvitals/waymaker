/*
 * switcher.c -- Alt+Tab: the switch panel of Window Maker (switchpanel.c)
 *
 * Holding Alt (or the modifier of the session), Tab goes to the next window
 * in the order they were last used, Shift+Tab (or the arrows) back; letting
 * Alt go activates the window chosen, Escape leaves everything as it was.
 * While it runs:
 *
 *   - a panel in the middle of the output shows the icon of each window's
 *     application (miniaturized windows dimmed) and the title of the one
 *     chosen, its icon outlined in white (a window of a group of selected
 *     windows: in the group's color, as its frame; arrange.c);
 *   - the chosen window comes forward over the others, which darken
 *     behind it (a miniaturized one shows up for as long as it is chosen);
 *   - the panel and the darkening fade in.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <wlr/types/wlr_output_layout.h>

#define FADE_STEPS 8	/* frames of the fade in */
#define FADE_MS 16
#define DIM_ALPHA 0.45f	/* how dark the windows behind get */

static void set_fade(struct wm_server *server, float t)
{
	struct wm_switcher *sw = &server->switcher;
	const float dim[4] = { 0, 0, 0, DIM_ALPHA * t };

	if (sw->dim)
		wlr_scene_rect_set_color(sw->dim, dim);
	if (sw->panel)
		wlr_scene_buffer_set_opacity(sw->panel, t);
}

static int fade_step(void *data)
{
	struct wm_server *server = data;
	struct wm_switcher *sw = &server->switcher;

	sw->step++;
	set_fade(server, (float)sw->step / FADE_STEPS);
	if (sw->step < FADE_STEPS)
		wl_event_source_timer_update(sw->timer, FADE_MS);
	return 0;
}

/* the stacking order of the views list (front to back), miniaturized ones hidden */
static void restack(struct wm_server *server)
{
	struct wm_view *view;

	wl_list_for_each_reverse(view, &server->views, link) {
		wlr_scene_node_raise_to_top(&view->scene_tree->node);
		view_update_visibility(view);
	}
}

static void paint_panel(struct wm_server *server)
{
	struct wm_switcher *sw = &server->switcher;
	struct wlr_output *output = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
								server->cursor->y);
	struct wlr_box box;
	struct wlr_buffer *buffer;
	int w, h;

	/* SwitchPanelImages (YES): the panel of the windows; else they only come forward in turn */
	if (!defaults_bool("SwitchPanelImages", true))
		return;
	wlr_output_layout_get_box(server->output_layout, output, &box);
	buffer = frame_switcher_buffer(sw->views, sw->count, sw->selected, box.width - 40, &w, &h);
	if (buffer == NULL)
		return;
	if (sw->panel == NULL) {
		sw->panel = wlr_scene_buffer_create(server->overlay, buffer);
		wlr_scene_buffer_set_opacity(sw->panel, (float)sw->step / FADE_STEPS);
	} else {
		wlr_scene_buffer_set_buffer(sw->panel, buffer);
	}
	wlr_buffer_drop(buffer);
	wlr_scene_node_set_position(&sw->panel->node, box.x + (box.width - w) / 2, box.y + (box.height - h) / 2);
}

/*
 * The chosen window back to its level. Unless it moved by itself meanwhile
 * (went fullscreen or left it, changed level): it is in its place already.
 */
static void drop_lifted(struct wm_server *server)
{
	struct wm_switcher *sw = &server->switcher;

	if (sw->lifted && sw->lifted->scene_tree->node.parent == server->overlay)
		wlr_scene_node_reparent(&sw->lifted->scene_tree->node, sw->lifted_from);
	sw->lifted = NULL;
	sw->lifted_from = NULL;
}

/*
 * The chosen window over the others, the darkening right under it. The
 * windows live in different trees (Sunken, normal, Floating, fullscreen),
 * so the chosen one goes up to the overlay with the darkening, under the
 * panel: in front even of a fullscreen window.
 */
static void show_selection(struct wm_server *server)
{
	struct wm_switcher *sw = &server->switcher;
	struct wm_view *chosen = sw->views[sw->selected];

	drop_lifted(server);
	restack(server);
	sw->lifted = chosen;
	sw->lifted_from = chosen->scene_tree->node.parent;
	wlr_scene_node_reparent(&chosen->scene_tree->node, server->overlay);
	wlr_scene_node_set_enabled(&chosen->scene_tree->node, true);
	wlr_scene_node_raise_to_top(&chosen->scene_tree->node);
	wlr_scene_node_place_below(&sw->dim->node, &chosen->scene_tree->node);
	paint_panel(server);
	if (sw->panel)
		wlr_scene_node_raise_to_top(&sw->panel->node);
}

void switcher_step(struct wm_server *server, int direction, uint32_t modifier)
{
	struct wm_switcher *sw = &server->switcher;

	if (!sw->active) {
		struct wm_view *view;
		struct wlr_box all;
		const float clear[4] = { 0, 0, 0, 0 };
		int n = 0;

		wl_list_for_each(view, &server->views, link)
			n++;
		if (n == 0)
			return;
		sw->views = calloc((size_t)n, sizeof(*sw->views));
		if (sw->views == NULL)
			return;
		/*
		 * The windows of this workspace, as Window Maker's switch panel; of every
		 * workspace (CycleAllWorkspaces), without the miniaturized ones
		 * (CycleIgnoreMinimized), only those of the monitor under the pointer
		 * (CycleActiveHeadOnly)
		 */
		{
			bool all = defaults_bool("CycleAllWorkspaces", false);
			bool skipMini = defaults_bool("CycleIgnoreMinimized", false);
			bool head = defaults_bool("CycleActiveHeadOnly", false);
			struct wlr_output *here = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
									      server->cursor->y);

			wl_list_for_each(view, &server->views, link) {
				struct wlr_box f = view_frame_box(view);

				if (!view->mapped || (!all && !view->omnipresent && view->workspace != workspace_current()))
					continue;
				if (skipMini && view->minimized)
					continue;
				if (head && here && wlr_output_layout_output_at(server->output_layout, f.x + f.width / 2.0,
										 f.y + f.height / 2.0) != here)
					continue;
				sw->views[sw->count++] = view;
			}
		}
		if (sw->count == 0) {
			free(sw->views);
			sw->views = NULL;
			return;
		}
		sw->active = true;
		sw->modifier = modifier;
		sw->step = 0;
		/* from the window in use: the one used before it, or the last */
		sw->selected = sw->count > 1 ? (direction > 0 ? 1 : sw->count - 1) : 0;
		wlr_output_layout_get_box(server->output_layout, NULL, &all);
		sw->dim = wlr_scene_rect_create(server->overlay, all.width, all.height, clear);
		wlr_scene_node_set_position(&sw->dim->node, all.x, all.y);
		sw->timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), fade_step, server);
		wl_event_source_timer_update(sw->timer, FADE_MS);
	} else {
		sw->selected = (sw->selected + direction + sw->count) % sw->count;
	}
	show_selection(server);
}

/* commit: the chosen window gets the focus (back from miniaturized); or
 * cancel: everything as before */
void switcher_finish(struct wm_server *server, bool commit)
{
	struct wm_switcher *sw = &server->switcher;
	struct wm_view *chosen;

	if (!sw->active)
		return;
	chosen = sw->views[sw->selected];
	drop_lifted(server);
	if (sw->timer)
		wl_event_source_remove(sw->timer);
	if (sw->panel)
		wlr_scene_node_destroy(&sw->panel->node);
	if (sw->dim)
		wlr_scene_node_destroy(&sw->dim->node);
	free(sw->views);
	sw->views = NULL;
	sw->count = 0;
	sw->timer = NULL;
	sw->panel = NULL;
	sw->dim = NULL;
	sw->active = false;
	restack(server);
	if (commit && !chosen->omnipresent && chosen->workspace != workspace_current())
		workspace_switch(server, chosen->workspace);	/* CycleAllWorkspaces: to its workspace */
	if (commit) {
		if (chosen->minimized)
			view_restore(chosen);
		view_focus(chosen, view_surface(chosen));
	}
}

/* a window going away while the panel shows it: start again without it */
void switcher_view_gone(struct wm_server *server, struct wm_view *view)
{
	struct wm_switcher *sw = &server->switcher;
	int i;

	if (!sw->active)
		return;
	for (i = 0; i < sw->count; i++)
		if (sw->views[i] == view)
			break;
	if (i == sw->count)
		return;
	if (sw->count == 1) {
		switcher_finish(server, false);
		return;
	}
	for (; i + 1 < sw->count; i++)
		sw->views[i] = sw->views[i + 1];
	sw->count--;
	if (sw->selected >= sw->count)
		sw->selected = sw->count - 1;
	/* the view is still in the scene: show the others */
	wl_list_remove(&view->link);
	wl_list_init(&view->link);
	show_selection(server);
}
