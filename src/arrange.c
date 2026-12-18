/*
 * arrange.c -- the windows of a screen put in order together
 *
 * Four arrangements, from a key (ArrangeCascadeKey, ArrangeGridKey,
 * ArrangeSideBySideKey, ArrangeStackedKey), the window menu's Arrange
 * Windows or the root menu (ARRANGE_CASCADE, ARRANGE_GRID,
 * ARRANGE_SIDE_BY_SIDE, ARRANGE_STACKED):
 *
 *   cascade       one size for all, each a title bar lower and to the right
 *                 of the one before, the window on top last (in front);
 *   grid          rows and columns as square as they go, the last row's
 *                 windows sharing its whole width;
 *   side by side  one column each, the screen's height;
 *   stacked       one row each, the screen's width.
 *
 * The windows are the selected ones (Select, SelectKey, a rectangle on the
 * workspace, SelectAllKey) when there are, else every window of the
 * workspace on the monitor of the focused window (the pointer's when
 * none). Miniaturized, fullscreen and dialog windows stay out. The room
 * is the monitor's less the docks and panels, the space between the
 * windows WindowArrangeGap (2 pixels; 0 to 64); a window that keeps one
 * size (view_fixed_size) is placed, not resized.
 *
 * The same arrangement asked again with the windows still where it put
 * them: each back to its place and size, maximized or tiled as it was.
 * Another arrangement over the first keeps that way back.
 *
 * ArrangeRotateKey passes each window on to the place of the next: the
 * cascade's window in front goes to the back, the one behind it comes
 * forward, focused.
 *
 * Held with MouseMod, an arrangement stays one: a cascade is dragged and
 * resized whole; a grid (side by side, stacked) keeps filling its room, the
 * window carried changing places with the one where it is let go, the
 * lines between windows moved by resizing one of them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland/xwayland.h>

#define MAX_ARRANGED 64

/* a window as it was before the first arrangement, and where the last one put it */
struct arranged {
	struct wm_view *view;
	struct wlr_box before;	/* frame position (scene node) and window size, as view->saved */
	bool maximized, shaded;
	enum snap_zone tile;
	int x, y;	/* the scene node's position the arrangement gave */
	struct wlr_box cell;	/* the frame box it was given: ArrangeRotateKey passes it on */
};

static struct {
	enum arrange_mode mode;
	int count;	/* 0: nothing to bring back */
	struct wlr_box area;	/* the room they were arranged in */
	struct arranged list[MAX_ARRANGED];
} last;

/* an arrangement dragged or resized by one of its windows (arrange_grab_begin) */
static struct {
	struct wm_view *leader;	/* the window held; NULL: no cascade follows */
	struct wm_view *views[MAX_ARRANGED];
	int dx[MAX_ARRANGED], dy[MAX_ARRANGED];	/* each scene node from the leader's */
	int count;
	int width, height;	/* the window size asked last, 0: not resized */
	struct wm_view *settling;	/* let go after a resize: the others follow its last sizes drawn */
	struct wlr_box base[MAX_ARRANGED];	/* the grid: each place (last.list's order) when held */
} grab;

/* a window an arrangement takes: shown here, a window of its own (not a dialog over another) */
static bool arrangeable(struct wm_view *v)
{
	if (!v->mapped || v->minimized || v->fullscreen || !view_on_screen(v))
		return false;
	if (v->toplevel && v->toplevel->parent)
		return false;
	if (v->xsurface && v->xsurface->parent)
		return false;
	return true;
}

static struct wlr_output *output_of(struct wm_server *s, struct wm_view *v)
{
	double x = s->cursor->x, y = s->cursor->y, nx, ny;

	if (v) {
		struct wlr_box f = view_frame_box(v);

		x = f.x + f.width / 2.0;
		y = f.y + f.height / 2.0;
	}
	wlr_output_layout_closest_point(s->output_layout, NULL, x, y, &nx, &ny);
	return wlr_output_layout_output_at(s->output_layout, nx, ny);
}

/* the windows, bottom first, as they are stacked; the number of them */
static int gather(struct wm_server *s, struct wlr_output *output, struct wm_view **out)
{
	struct wm_view *v;
	bool selection = false;
	int n = 0;

	wl_list_for_each(v, &s->views, link)
		if (v->selected && arrangeable(v))
			selection = true;
	/* views: the topmost first */
	wl_list_for_each_reverse(v, &s->views, link) {
		if (n >= MAX_ARRANGED || !arrangeable(v))
			continue;
		if (selection ? !v->selected : output_of(s, v) != output)
			continue;
		out[n++] = v;
	}
	return n;
}

static struct arranged *recorded(struct wm_view *v)
{
	int i;

	for (i = 0; i < last.count; i++)
		if (last.list[i].view == v)
			return &last.list[i];
	return NULL;
}

/* every window of the last arrangement still where it put it */
static bool still_arranged(void)
{
	int i;

	if (last.count == 0)
		return false;
	for (i = 0; i < last.count; i++) {
		struct wm_view *v = last.list[i].view;

		if (v == NULL || !arrangeable(v) || v->maximized || v->tile != SNAP_NONE || v->shaded ||
		    v->scene_tree->node.x != last.list[i].x || v->scene_tree->node.y != last.list[i].y)
			return false;
	}
	return true;
}

/* each window back to where it was */
static void bring_back(void)
{
	int i;

	for (i = 0; i < last.count; i++) {
		struct arranged *a = &last.list[i];
		struct wm_view *v = a->view;

		view_set_arranged(v, false);
		wlr_scene_node_set_position(&v->scene_tree->node, a->before.x, a->before.y);
		if (!view_fixed_size(v))
			view_set_size(v, a->before.width, a->before.height);
		if (a->maximized) {
			view_set_maximized(v, true);
			v->saved = a->before;	/* unmaximized: back here */
		} else if (a->tile != SNAP_NONE) {
			view_toggle_tile(v, a->tile);
			v->saved = a->before;	/* untiled: back here; HMax, VMax and Maximus keep a side of it */
			view_rearrange(v);
		}
		if (a->shaded)
			view_set_shaded(v, true);
		frame_update(v);
	}
	last.count = 0;
}

/* the window out of the states an arrangement undoes; what it was, for the way back */
static void loosen(struct wm_view *v, struct arranged *a, const struct arranged *kept)
{
	a->view = v;
	a->maximized = v->maximized;
	a->tile = v->tile;
	a->shaded = v->shaded;
	if (v->shaded)
		view_set_shaded(v, false);
	if (v->maximized)
		view_set_maximized(v, false);
	if (v->tile != SNAP_NONE)
		view_untile(v);
	/* the place and size it goes back to: the saved ones when it came out of a state */
	if (a->maximized || a->tile != SNAP_NONE) {
		a->before = v->saved;
	} else {
		a->before = *view_geometry(v);
		a->before.x = v->scene_tree->node.x;
		a->before.y = v->scene_tree->node.y;
	}
	if (kept) {	/* arranged before, by another arrangement: back to before that one */
		a->before = kept->before;
		a->maximized = kept->maximized;
		a->tile = kept->tile;
		a->shaded = kept->shaded;
	}
}

/* the frame (title bar, sides and resize bar) to a box; one that keeps its size in the middle of it */
static void put(struct wm_view *v, const struct wlr_box *b, const struct wlr_box *area, bool tiled)
{
	int side = frame_side_width(v), x = b->x, y = b->y;

	if (view_fixed_size(v)) {
		struct wlr_box f = view_frame_box(v);

		x = b->x + (b->width - f.width) / 2;
		y = b->y + (b->height - f.height) / 2;
		if (x + f.width > area->x + area->width)
			x = area->x + area->width - f.width;
		if (y + f.height > area->y + area->height)
			y = area->y + area->height - f.height;
		if (x < area->x)
			x = area->x;
		if (y < area->y)
			y = area->y;
	} else {
		int w = b->width - 2 * side, h = b->height - frame_title_height(v) - frame_resize_height(v);

		view_set_arranged(v, tiled);	/* the whole cell, not rounded down to rows and columns */
		view_set_size(v, w > 1 ? w : 1, h > 1 ? h : 1);
	}
	wlr_scene_node_set_position(&v->scene_tree->node, x + side, y);
	frame_update(v);
}

/* one size for all, a title bar apart; runs of them side by side when the screen is short of room */
static void cascade(struct wm_view **views, int n, const struct wlr_box *area, struct wlr_box *cells)
{
	int step = frame_title_height(views[n - 1]), w = area->width * 3 / 5, h = area->height * 2 / 3;
	int per, roomx, i;

	if (step < 16)
		step = 24;
	per = (area->height - h) / step + 1;
	if ((area->width - w) / step + 1 < per)
		per = (area->width - w) / step + 1;
	if (per > n)
		per = n;
	if (per < 1)
		per = 1;
	roomx = area->width - w - (per - 1) * step;
	for (i = 0; i < n; i++) {
		int run = i / per, j = i % per, shift = roomx > 0 ? (run * 2 * step) % (roomx + 1) : 0;
		struct wlr_box b = { area->x + j * step + shift, area->y + j * step, w, h };

		cells[i] = b;
		put(views[i], &b, area, false);
		view_raise(views[i]);	/* the last one on top */
	}
}

/* the edges of the cell of a column (row) out of count, the gap between them, none at the sides */
static void span(int from, int length, int count, int index, int gap, int *start, int *size)
{
	int a = from + (int)((long)index * (length + gap) / count);
	int b = index == count - 1 ? from + length : from + (int)((long)(index + 1) * (length + gap) / count) - gap;

	*start = a;
	*size = b - a;
}

static void grid(struct wm_view **views, int n, const struct wlr_box *area, int cols, int rows, int gap,
		 struct wlr_box *cells)
{
	int i;

	for (i = 0; i < n; i++) {
		int row = i / cols, col = i % cols, inrow = row == rows - 1 ? n - row * cols : cols;
		struct wlr_box b;

		span(area->x, area->width, inrow, col, gap, &b.x, &b.width);
		span(area->y, area->height, rows, row, gap, &b.y, &b.height);
		cells[i] = b;
		put(views[i], &b, area, true);
	}
}

/* WindowArrangeGap: the space between arranged windows, none at the edges of the room */
static int arrange_gap(void)
{
	int gap = defaults_int("WindowArrangeGap", 2);

	return gap < 0 ? 0 : gap > 64 ? 64 : gap;
}

/* the grid in the order the windows were opened, as the window list */
static int by_order(const void *a, const void *b)
{
	const struct wm_view *x = *(struct wm_view *const *)a, *y = *(struct wm_view *const *)b;

	return x->order < y->order ? -1 : x->order > y->order;
}

void arrange_windows(struct wm_server *s, struct wm_view *focused, enum arrange_mode mode)
{
	struct wm_view *views[MAX_ARRANGED];
	struct arranged now[MAX_ARRANGED];
	struct wlr_box cells[MAX_ARRANGED];
	struct wlr_output *output;
	struct wlr_box area;
	int n, i, cols;

	if (focused && !arrangeable(focused))
		focused = NULL;
	if (still_arranged()) {
		if (mode == last.mode) {
			bring_back();
			return;
		}
	} else {
		last.count = 0;
	}
	output = output_of(s, focused);
	if (output == NULL)
		return;
	n = gather(s, output, views);
	if (n == 0)
		return;
	/* another window among them: the way back starts from here */
	for (i = 0; i < n && last.count; i++)
		if (recorded(views[i]) == NULL)
			last.count = 0;
	wlr_output_layout_get_box(s->output_layout, output, &area);
	dock_usable_area(s, &area);
	for (i = 0; i < n; i++)
		loosen(views[i], &now[i], recorded(views[i]));
	switch (mode) {
	case ARRANGE_CASCADE:
		cascade(views, n, &area, cells);
		break;
	case ARRANGE_GRID:
		qsort(views, (size_t)n, sizeof(views[0]), by_order);
		cols = (int)ceil(sqrt((double)n));
		grid(views, n, &area, cols, (n + cols - 1) / cols, arrange_gap(), cells);
		break;
	case ARRANGE_SIDE_BY_SIDE:
		qsort(views, (size_t)n, sizeof(views[0]), by_order);
		grid(views, n, &area, n, 1, arrange_gap(), cells);
		break;
	case ARRANGE_STACKED:
		qsort(views, (size_t)n, sizeof(views[0]), by_order);
		grid(views, n, &area, 1, n, arrange_gap(), cells);
		break;
	}
	last.mode = mode;
	last.count = n;
	last.area = area;
	for (i = 0; i < n; i++) {
		struct arranged *a = &last.list[i];
		int k;

		for (k = 0; k < n && now[k].view != views[i]; k++)
			;
		*a = now[k];
		a->x = views[i]->scene_tree->node.x;
		a->y = views[i]->scene_tree->node.y;
		a->cell = cells[i];
	}
}

/* a window closed: out of the way back */
void arrange_view_gone(struct wm_view *view)
{
	int i;

	if (grab.leader == view)
		grab.leader = NULL;
	if (grab.settling == view)
		grab.settling = NULL;
	for (i = 0; i < grab.count; i++)
		if (grab.views[i] == view) {
			memmove(&grab.views[i], &grab.views[i + 1], sizeof(grab.views[0]) * (size_t)(grab.count - i - 1));
			memmove(&grab.dx[i], &grab.dx[i + 1], sizeof(grab.dx[0]) * (size_t)(grab.count - i - 1));
			memmove(&grab.dy[i], &grab.dy[i + 1], sizeof(grab.dy[0]) * (size_t)(grab.count - i - 1));
			grab.count--;
			i--;
		}
	for (i = 0; i < last.count; i++)
		if (last.list[i].view == view) {
			memmove(&last.list[i], &last.list[i + 1], sizeof(last.list[0]) * (size_t)(last.count - i - 1));
			last.count--;
			i--;
		}
}

/*
 * SelectAllKey: every window an arrangement would take on the monitor of
 * the focused window (the pointer's when none) selected; all of them
 * selected already: none. The arrangement keys then take them.
 */
void arrange_select_all(struct wm_server *s, struct wm_view *focused)
{
	struct wlr_output *output = output_of(s, focused && arrangeable(focused) ? focused : NULL);
	struct wm_view *v;
	bool all = true;

	if (output == NULL)
		return;
	wl_list_for_each(v, &s->views, link)
		if (arrangeable(v) && output_of(s, v) == output && !v->selected)
			all = false;
	wl_list_for_each(v, &s->views, link)
		if (arrangeable(v) && output_of(s, v) == output && v->selected == all)
			view_toggle_selected(v);
}

/*
 * ArrangeRotateKey: the windows of the last arrangement, still where it put
 * them, each to the place of the next. In a cascade the window in front
 * goes to the back, the others one step forward, the new one in front
 * focused, every window at the size it has; in the grid, columns and
 * rows, each window to the next cell.
 */
void arrange_rotate(struct wm_server *s)
{
	struct wlr_box cells[MAX_ARRANGED];
	struct arranged front;
	int n = last.count, i;

	(void)s;
	if (n < 2 || !still_arranged())
		return;
	for (i = 0; i < n; i++)
		cells[i] = last.list[i].cell;
	front = last.list[n - 1];
	memmove(&last.list[1], &last.list[0], sizeof(last.list[0]) * (size_t)(n - 1));
	last.list[0] = front;
	for (i = 0; i < n; i++) {
		struct arranged *a = &last.list[i];

		a->cell = cells[i];
		if (last.mode == ARRANGE_CASCADE) {
			/* only the places change: every window keeps the size the cascade has now */
			wlr_scene_node_set_position(&a->view->scene_tree->node, a->cell.x + frame_side_width(a->view),
						    a->cell.y);
			frame_update(a->view);
			view_raise(a->view);	/* back to front, in the order of the steps */
		} else {
			put(a->view, &a->cell, &last.area, true);
		}
		a->x = a->view->scene_tree->node.x;
		a->y = a->view->scene_tree->node.y;
	}
	if (last.mode == ARRANGE_CASCADE)
		view_focus(last.list[n - 1].view, view_surface(last.list[n - 1].view));
}

/*
 * A window of the cascade, still as it was arranged, dragged with MouseMod
 * and the first button or resized with MouseMod and the third: the whole
 * cascade goes with it, every window at the size of the one held, a step
 * apart as before. Let go, the cascade is where it was left:
 * ArrangeRotateKey and the way back go on from there. Resized by its
 * resize bar too; dragged by its title bar (NULL here), the window alone.
 */
void arrange_grab_begin(struct wm_view *view)
{
	int i;

	grab.leader = NULL;
	grab.settling = NULL;
	grab.count = 0;
	grab.width = grab.height = 0;
	if (recorded(view) == NULL || !still_arranged())
		return;
	grab.leader = view;
	for (i = 0; i < last.count; i++)
		grab.base[i] = last.list[i].cell;
	for (i = 0; i < last.count; i++) {
		struct wm_view *v = last.list[i].view;

		if (v == view)
			continue;
		grab.views[grab.count] = v;
		grab.dx[grab.count] = v->scene_tree->node.x - view->scene_tree->node.x;
		grab.dy[grab.count] = v->scene_tree->node.y - view->scene_tree->node.y;
		grab.count++;
	}
}

/* the window held is the leader of a cascade following it */
bool arrange_grabbing(struct wm_view *view)
{
	return view && view == grab.leader && grab.count > 0 && view->server->grabbed_view == view &&
	       view->server->grab_mode != CURSOR_PASSTHROUGH;
}

/* the leader moved by dx, dy: the others too (but those the selection already took) */
void arrange_grab_moved(struct wm_view *view, int dx, int dy)
{
	int i;

	if (!arrange_grabbing(view) || last.mode != ARRANGE_CASCADE)
		return;
	for (i = 0; i < grab.count; i++) {
		struct wm_view *v = grab.views[i];

		if (view->selected && v->selected)
			continue;
		wlr_scene_node_set_position(&v->scene_tree->node, v->scene_tree->node.x + dx, v->scene_tree->node.y + dy);
	}
}

/*
 * The grid held (grid, side by side, stacked): its windows keep filling the
 * room. MouseMod and the third button move the lines the window held has
 * with its neighbours, the column or row on each side of them growing or
 * shrinking with it; MouseMod and the first button carry the window to
 * another place, the window there coming to its own.
 */
#define GRID_MIN 64	/* the narrowest a place of the grid gets */

bool arrange_grid_grab(struct wm_view *view)
{
	return arrange_grabbing(view) && last.mode != ARRANGE_CASCADE;
}

/*
 * A line between places: `at` the right (bottom) edge of those before it,
 * those after it from at + gap; moved to `to`, as far as each keeps
 * GRID_MIN. Vertical lines (x) or horizontal (y).
 */
static void move_line(struct wlr_box *cells, int n, bool vertical, int at, int to, int gap)
{
	int i;

	for (i = 0; i < n; i++) {
		int start = vertical ? cells[i].x : cells[i].y, size = vertical ? cells[i].width : cells[i].height;

		if (start + size == at && to < start + GRID_MIN)
			to = start + GRID_MIN;
		if (start == at + gap && to + gap > start + size - GRID_MIN)
			to = start + size - GRID_MIN - gap;
	}
	for (i = 0; i < n; i++) {
		int *start = vertical ? &cells[i].x : &cells[i].y, *size = vertical ? &cells[i].width : &cells[i].height;

		if (*start + *size == at) {
			*size = to - *start;
		} else if (*start == at + gap) {
			*size += *start - (to + gap);
			*start = to + gap;
		}
	}
}

/* the window held to be at `geo`: its edges dragged move the lines they are on, inside the room */
static void grid_resized(struct wm_view *view, const struct wlr_box *geo)
{
	struct wlr_box cells[MAX_ARRANGED], *b, *area = &last.area;
	uint32_t edges = view->server->resize_edges;
	int side = frame_side_width(view), gap = arrange_gap(), n = last.count, me = -1, i;

	for (i = 0; i < n; i++) {
		cells[i] = grab.base[i];
		if (last.list[i].view == view)
			me = i;
	}
	if (me < 0)
		return;
	b = &grab.base[me];
	if ((edges & WLR_EDGE_RIGHT) && b->x + b->width < area->x + area->width)
		move_line(cells, n, true, b->x + b->width, geo->x + geo->width + side, gap);
	if ((edges & WLR_EDGE_LEFT) && b->x > area->x)
		move_line(cells, n, true, b->x - gap, geo->x - side - gap, gap);
	if ((edges & WLR_EDGE_BOTTOM) && b->y + b->height < area->y + area->height)
		move_line(cells, n, false, b->y + b->height,
			  geo->y + geo->height + frame_resize_height(view), gap);
	if ((edges & WLR_EDGE_TOP) && b->y > area->y)
		move_line(cells, n, false, b->y - gap, geo->y - frame_title_height(view) - gap, gap);
	for (i = 0; i < n; i++) {
		struct arranged *a = &last.list[i];

		if (memcmp(&a->cell, &cells[i], sizeof(cells[i])) == 0 && a->view != view)
			continue;
		a->cell = cells[i];
		put(a->view, &a->cell, area, true);
	}
}

/* let go of a window of the grid: resized, the places as they are; carried, to the place under the pointer */
static void grid_end(struct wm_view *view)
{
	struct wm_server *s = view->server;
	int me = -1, to = -1, i;

	for (i = 0; i < last.count; i++) {
		struct wlr_box *c = &last.list[i].cell;

		if (last.list[i].view == view)
			me = i;
		if (s->cursor->x >= c->x && s->cursor->x < c->x + c->width && s->cursor->y >= c->y &&
		    s->cursor->y < c->y + c->height)
			to = i;
	}
	if (me < 0)
		return;
	if (s->grab_mode == CURSOR_MOVE) {
		if (to >= 0 && to != me) {	/* the two windows change places, the places stay in their order */
			struct arranged t = last.list[me];
			struct wlr_box cm = last.list[me].cell, ct = last.list[to].cell;

			last.list[me] = last.list[to];
			last.list[to] = t;
			last.list[me].cell = cm;
			last.list[to].cell = ct;
			put(last.list[me].view, &cm, &last.area, true);
		}
		put(view, &last.list[to >= 0 && to != me ? to : me].cell, &last.area, true);
	}
	for (i = 0; i < last.count; i++) {
		last.list[i].x = last.list[i].view->scene_tree->node.x;
		last.list[i].y = last.list[i].view->scene_tree->node.y;
	}
}

/* the leader to be at `geo` (its window, in the layout): the others at that size, the same step from it */
void arrange_grab_resized(struct wm_view *view, const struct wlr_box *geo)
{
	int x = geo->x, y = geo->y - frame_title_height(view), i;
	bool sized = geo->width != grab.width || geo->height != grab.height;

	if (!arrange_grabbing(view))
		return;
	if (last.mode != ARRANGE_CASCADE) {
		grid_resized(view, geo);
		return;
	}
	grab.width = geo->width;
	grab.height = geo->height;
	for (i = 0; i < grab.count; i++) {
		struct wm_view *v = grab.views[i];

		wlr_scene_node_set_position(&v->scene_tree->node, x + grab.dx[i], y + grab.dy[i]);
		if (sized && !view_fixed_size(v))
			view_set_size(v, geo->width, geo->height);
		frame_update(v);
	}
}

/* the places of the cascade now, the ones ArrangeRotateKey passes on */
static void record_grab(void)
{
	int i;

	for (i = 0; i < last.count; i++) {
		struct arranged *a = &last.list[i];
		struct wm_view *v = a->view;
		int side = frame_side_width(v);

		a->x = v->scene_tree->node.x;
		a->y = v->scene_tree->node.y;
		a->cell.x = a->x - side;
		a->cell.y = a->y;
		if (grab.width > 0 && grab.height > 0 && !view_fixed_size(v)) {
			a->cell.width = grab.width + 2 * side;
			a->cell.height = grab.height + frame_title_height(v) + frame_resize_height(v);
		}
	}
}

/* let go: the cascade kept where it is now; resized, its window held still drawing its last sizes */
void arrange_grab_end(void)
{
	struct wm_view *leader = grab.leader;

	grab.leader = NULL;
	if (leader == NULL || recorded(leader) == NULL)
		return;
	if (last.mode != ARRANGE_CASCADE) {
		grid_end(leader);
		return;
	}
	if (grab.width > 0)
		grab.settling = leader;
	record_grab();
}

/*
 * The window held drew a size (its program may round it to its rows and
 * columns, its left or top edge where that puts it): the others the same
 * step from where it is.
 */
void arrange_leader_drawn(struct wm_view *view)
{
	int i;

	if (view == NULL || (view != grab.leader && view != grab.settling) || grab.count == 0 ||
	    last.mode != ARRANGE_CASCADE)
		return;
	for (i = 0; i < grab.count; i++) {
		struct wm_view *v = grab.views[i];

		wlr_scene_node_set_position(&v->scene_tree->node, view->scene_tree->node.x + grab.dx[i],
					    view->scene_tree->node.y + grab.dy[i]);
		frame_update(v);
	}
	if (view == grab.settling) {
		record_grab();
		if (!view->rz.following)
			grab.settling = NULL;	/* its last size drawn */
	}
}
