/*
 * moveresize.c -- Window Maker's ways of moving and resizing windows
 * (moveres.c): what WPrefs' Window Handling section sets.
 *
 *   OpaqueMove (YES), OpaqueResize (YES; Window Maker's default is NO,
 *     Wayland clients redraw as they are resized): NO moves or resizes an
 *     outline, the window goes there when the button is let go.
 *   MoveDisplay (floating), ResizeDisplay (center): where the position or
 *     the size shows while it changes: None, Center (of the monitor),
 *     Corner (its top left), Floating (the middle of the window), Line
 *     (as Floating).
 *   EdgeResistance (30 pixels; 0 off) and Attraction (NO): a moved window
 *     resists going past the edges of the monitor and of the other
 *     windows, or with Attraction is pulled to them when that near.
 *   GroupAttraction (16 pixels; 0 off): the selected windows dragged
 *     together are pulled, as a whole, to the edges of the monitor and of
 *     the other windows when that near, for them to be joined exactly.
 *   ResizeIncrement (0: off): Mod+wheel over a window makes it that many
 *     pixels larger or smaller.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_shell.h>

static struct {
	struct wlr_scene_rect *outline[12];	/* four dark outside, four white, four dark inside */
	struct wlr_scene_buffer *info;
	char infoText[64];	/* what it shows: painted again only when that changes */
	int infoWidth, infoHeight;
	bool pending;	/* an outline moved or resized: applied at the release */
	struct wlr_box box;	/* the frame box of the outline */
	struct wm_view *view;
} mr;

/* --- the outline ------------------------------------------------------------------------ */

static void outline(struct wm_server *server, const struct wlr_box *b)
{
	static const float white[4] = { 1, 1, 1, 1 }, dark[4] = { 0, 0, 0, 0.6f };
	int k;

	/* white, two pixels, between two dark lines: it shows on any picture (a white page too) */
	for (k = 0; k < 3; k++) {
		struct wlr_scene_rect **r = &mr.outline[4 * k];
		int in = k == 0 ? -1 : k == 1 ? 0 : 2, t = k == 1 ? 2 : 1, i;
		int x = b->x + in, y = b->y + in, w = b->width - 2 * in, h = b->height - 2 * in;

		for (i = 0; i < 4; i++) {
			if (r[i] == NULL)
				r[i] = wlr_scene_rect_create(server->overlay, 1, 1, k == 1 ? white : dark);
			wlr_scene_node_set_enabled(&r[i]->node, w > 2 * t && h > 2 * t);
		}
		if (w <= 2 * t || h <= 2 * t)
			continue;
		/* the corners once: translucent, they would be darker */
		wlr_scene_rect_set_size(r[0], w, t);
		wlr_scene_node_set_position(&r[0]->node, x, y);
		wlr_scene_rect_set_size(r[1], w, t);
		wlr_scene_node_set_position(&r[1]->node, x, y + h - t);
		wlr_scene_rect_set_size(r[2], t, h - 2 * t);
		wlr_scene_node_set_position(&r[2]->node, x, y + t);
		wlr_scene_rect_set_size(r[3], t, h - 2 * t);
		wlr_scene_node_set_position(&r[3]->node, x + w - t, y + t);
	}
}

static void outline_hide(void)
{
	int i;

	for (i = 0; i < 12; i++)
		if (mr.outline[i]) {
			wlr_scene_node_destroy(&mr.outline[i]->node);
			mr.outline[i] = NULL;
		}
}

/* --- the position or the size while they change --------------------------------------- */

static void info_hide(void)
{
	if (mr.info) {
		wlr_scene_node_destroy(&mr.info->node);
		mr.info = NULL;
	}
}

static void show_info(struct wm_server *server, const struct wlr_box *frame, bool resizing, int w, int h)
{
	const char *where = defaults_string(resizing ? "ResizeDisplay" : "MoveDisplay", resizing ? "center" : "floating");
	struct wlr_buffer *buffer;
	struct wlr_output *o;
	struct wlr_box out;
	char text[64];
	int tw, th, x, y;

	if (strcasecmp(where, "none") == 0) {
		info_hide();
		return;
	}
	if (resizing)
		snprintf(text, sizeof(text), "%d x %d", w, h);
	else
		snprintf(text, sizeof(text), "%+d %+d", frame->x, frame->y);
	/* every motion of the pointer comes here: the text painted only when it changed */
	if (mr.info == NULL || strcmp(text, mr.infoText) != 0) {
		buffer = frame_text_buffer(text, "GeometryDisplayFont", 14, &tw, &th);
		if (buffer == NULL) {
			info_hide();
			return;
		}
		if (mr.info)
			wlr_scene_buffer_set_buffer(mr.info, buffer);
		else
			mr.info = wlr_scene_buffer_create(server->overlay, buffer);
		wlr_buffer_drop(buffer);
		if (mr.info == NULL)
			return;
		snprintf(mr.infoText, sizeof(mr.infoText), "%s", text);
		mr.infoWidth = tw;
		mr.infoHeight = th;
	}
	tw = mr.infoWidth;
	th = mr.infoHeight;
	o = wlr_output_layout_output_at(server->output_layout, frame->x + frame->width / 2.0,
					frame->y + frame->height / 2.0);
	if (o == NULL)
		o = wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
	if (o)
		wlr_output_layout_get_box(server->output_layout, o, &out);
	else
		out = *frame;
	if (strcasecmp(where, "center") == 0) {
		x = out.x + (out.width - tw) / 2;
		y = out.y + (out.height - th) / 2;
	} else if (strcasecmp(where, "corner") == 0) {
		x = out.x + 8;
		y = out.y + 8;
	} else {	/* floating, line: the middle of the window */
		x = frame->x + (frame->width - tw) / 2;
		y = frame->y + (frame->height - th) / 2;
	}
	wlr_scene_node_set_position(&mr.info->node, x, y);
}

/* --- resistance and attraction ------------------------------------------------------------ */

/*
 * A side of the frame going from prev to v near an edge e: held at the edge
 * while it is pushed less than n pixels past it, or with Attraction pulled
 * to it when nearer than n.
 */
static int at_edge(int prev, int v, int e, int n, bool attract)
{
	if (attract)
		return abs(v - e) < n ? e : v;
	if ((prev >= e && v < e && v > e - n) || (prev <= e && v > e && v < e + n))
		return e;
	return v;
}

/* the frame from f to x, y: its sides against the edges of a box (the monitor) or of a window */
static void against(const struct wlr_box *b, bool window, int n, bool attract, const struct wlr_box *f, int *x, int *y)
{
	int nx = *x, ny = *y;

	/* a window counts beside the frame only (its sides), the monitor everywhere */
	if (!window || (*y < b->y + b->height && *y + f->height > b->y)) {
		nx = at_edge(f->x, *x, window ? b->x + b->width : b->x, n, attract);
		if (nx == *x)
			nx = at_edge(f->x + f->width, *x + f->width, window ? b->x : b->x + b->width, n, attract) - f->width;
	}
	if (!window || (*x < b->x + b->width && *x + f->width > b->x)) {
		ny = at_edge(f->y, *y, window ? b->y + b->height : b->y, n, attract);
		if (ny == *y)
			ny = at_edge(f->y + f->height, *y + f->height, window ? b->y : b->y + b->height, n, attract) -
				f->height;
	}
	*x = nx;
	*y = ny;
}
/* a window the selection carries along with the one dragged (input.c moves those) */
static bool carried(struct wm_view *view, struct wm_view *v)
{
	return v != view && v->selected && v->mapped && !v->minimized && view_on_screen(v) && !v->maximized &&
	       !v->fullscreen && arrange_together(view, v);
}

/*
 * The selected windows dragged together (a group, or a selection of none):
 * the box around them all pulled to the edges of the monitor and of the
 * windows left where they are when nearer than GroupAttraction pixels.
 * False: the window goes alone.
 */
static bool group_attract(struct wm_server *server, struct wm_view *view, int *x, int *y)
{
	struct wlr_box f = view_frame_box(view), all = f, out;
	struct wlr_output *o;
	struct wm_view *v;
	int n = defaults_int("GroupAttraction", 16), ax, ay;
	bool others = false;

	if (!view->selected || arrange_grid_grab(view))
		return false;
	wl_list_for_each(v, &server->views, link) {
		struct wlr_box b;
		int x2, y2;

		if (!carried(view, v))
			continue;
		b = view_frame_box(v);
		x2 = all.x + all.width > b.x + b.width ? all.x + all.width : b.x + b.width;
		y2 = all.y + all.height > b.y + b.height ? all.y + all.height : b.y + b.height;
		all.x = all.x < b.x ? all.x : b.x;
		all.y = all.y < b.y ? all.y : b.y;
		all.width = x2 - all.x;
		all.height = y2 - all.y;
		others = true;
	}
	if (!others)
		return false;
	if (n <= 0)
		return true;	/* nothing pulls them, nor holds them */
	ax = all.x + (*x - f.x);	/* where the box goes */
	ay = all.y + (*y - f.y);
	*x -= ax;
	*y -= ay;
	o = wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
	if (o) {
		wlr_output_layout_get_box(server->output_layout, o, &out);
		dock_usable_area(server, &out);
		against(&out, false, n, true, &all, &ax, &ay);
	}
	wl_list_for_each(v, &server->views, link) {
		struct wlr_box b;

		if (v == view || carried(view, v) || !v->mapped || v->minimized || !view_on_screen(v))
			continue;
		b = view_frame_box(v);
		against(&b, true, n, true, &all, &ax, &ay);
	}
	*x += ax;
	*y += ay;
	return true;
}

void moveresize_resist(struct wm_server *server, struct wm_view *view, int *wx, int *y)
{
	int n = defaults_int("EdgeResistance", 30);
	bool attract = defaults_bool("Attraction", false);
	struct wlr_box f = view_frame_box(view), out;
	struct wlr_output *o;
	struct wm_view *v;
	int side = frame_side_width(view), fx = *wx - side, *x = &fx;	/* the frame's left, its side included */

	if (group_attract(server, view, x, y)) {
		*wx = fx + side;
		return;
	}
	if (n <= 0)
		return;
	o = wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
	if (o) {
		wlr_output_layout_get_box(server->output_layout, o, &out);
		dock_usable_area(server, &out);
		against(&out, false, n, attract, &f, x, y);
	}
	wl_list_for_each(v, &server->views, link) {
		struct wlr_box b;

		if (v == view || !v->mapped || v->minimized || !view_on_screen(v))
			continue;
		b = view_frame_box(v);
		against(&b, true, n, attract, &f, x, y);
	}
	*wx = fx + side;
}

/* --- moving and resizing --------------------------------------------------------------------- */

/* the frame at x, y: the window there now (OpaqueMove), or its outline */
bool moveresize_move(struct wm_server *server, struct wm_view *view, int x, int y)
{
	struct wlr_box f = view_frame_box(view);

	f.x = x - frame_side_width(view);
	f.y = y;
	show_info(server, &f, false, 0, 0);
	if (defaults_bool("OpaqueMove", true) || view->selected || arrange_grabbing(view))
		return false;	/* a group moves as it goes */
	mr.pending = true;
	mr.view = view;
	mr.box = f;
	outline(server, &f);
	return true;
}

/* the window geometry box to be: now (OpaqueResize), or its outline */
bool moveresize_resize(struct wm_server *server, struct wm_view *view, const struct wlr_box *geo)
{
	int th = frame_title_height(view), rh = frame_resize_height(view), side = frame_side_width(view);
	struct wlr_box f = { geo->x - side, geo->y - th, geo->width + 2 * side, geo->height + th + rh };

	show_info(server, &f, true, geo->width, geo->height);
	if (defaults_bool("OpaqueResize", true))
		return false;
	mr.pending = true;
	mr.view = view;
	mr.box = *geo;
	outline(server, &f);
	return true;
}

/* the button let go: the window where its outline was */
void moveresize_end(struct wm_server *server)
{
	struct wm_view *view = mr.view;

	info_hide();
	outline_hide();
	if (mr.pending && view && view == server->grabbed_view) {
		if (server->grab_mode == CURSOR_MOVE) {
			wlr_scene_node_set_position(&view->scene_tree->node, mr.box.x + frame_side_width(view), mr.box.y);
		} else if (server->grab_mode == CURSOR_RESIZE) {
			wlr_scene_node_set_position(&view->scene_tree->node, mr.box.x, mr.box.y - frame_title_height(view));
			view_set_size(view, mr.box.width, mr.box.height);
			arrange_grab_resized(view, &mr.box);	/* the cascade with it */
		}
	}
	mr.pending = false;
	mr.view = NULL;
}

void moveresize_view_gone(struct wm_view *view)
{
	if (mr.view == view) {
		mr.view = NULL;
		mr.pending = false;
		outline_hide();
		info_hide();
	}
}

/* ResizeIncrement: Mod+wheel up larger, down smaller, the top left corner kept */
bool moveresize_wheel(struct wm_view *view, double delta)
{
	int inc = defaults_int("ResizeIncrement", 0), w, h;
	struct wlr_box *geo;

	if (inc <= 0 || view == NULL || view->maximized || view->fullscreen || view->shaded || view_fixed_size(view))
		return false;
	geo = view_geometry(view);
	w = geo->width + (delta < 0 ? inc : -inc);
	h = geo->height + (delta < 0 ? inc : -inc);
	if (w < 32 || h < 16)
		return true;
	view_untile(view);
	view_set_size(view, w, h);
	return true;
}

/* the outline from elsewhere (kbdmove.c: OpaqueMoveResizeKeyboard off); NULL hides it */
void moveresize_outline(struct wm_server *server, const struct wlr_box *frame)
{
	if (frame)
		outline(server, frame);
	else
		outline_hide();
}
