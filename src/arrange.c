/*
 * arrange.c -- the windows of a screen put in order together
 *
 * Four arrangements, from a key (ArrangeCascadeKey, ArrangeGridKey,
 * ArrangeSideBySideKey, ArrangeStackedKey), the window menu's Arrange
 * Windows or the root menu (ARRANGE_CASCADE, ARRANGE_GRID,
 * ARRANGE_SIDE_BY_SIDE, ARRANGE_STACKED):
 *
 *   cascade       one size for all, each a title bar lower and to the right
 *                 of the one before, the window on top last (in front),
 *                 the steps filling the room from corner to corner;
 *   grid          rows and columns as square as they go, the windows of
 *                 a row left incomplete sharing its whole width; that row
 *                 at the bottom (ArrangeGridSideKey passes it on);
 *   side by side  one column each, the screen's height;
 *   stacked       one row each, the screen's width.
 *
 * Miniaturized, fullscreen and dialog windows stay out of a new
 * arrangement. A window of a group gone fullscreen (a video in a browser)
 * stays of it, out of its place; out of fullscreen, back to it. A window of a group miniaturized stays of it: the others
 * close up, the arrangement made again for them (slid there); shown again,
 * it comes back to its place in the group's order and they make room for
 * it. A window of a group closed: the others close up too, a moment later
 * while its program goes on (a window it remakes, its own title bar turned
 * on or off, takes the same place, selected still). The room is the
 * monitor's less the docks and panels, the space between the windows
 * WindowArrangeGap (2 pixels; 0 to 64); a window that keeps one size
 * (view_fixed_size) is placed, not resized.
 *
 * Selected windows (Select, SelectKey, a rectangle on the workspace,
 * SelectAllKey) arranged make a group, which keeps its arrangement as long
 * as they stay selected; several groups live side by side, each with its
 * own arrangement. The keys and menus act on the group of the focused
 * window, else on the selected windows of no group (a new group), else on
 * the group of a selected window. A window no longer selected leaves its
 * group, a window put in another group leaves the one it was in. Only
 * selected windows are arranged: with nothing selected the keys and menus
 * do nothing, every window floating where it is.
 *
 * The same arrangement asked again with the windows still where it put
 * them: each back to its place and size, maximized or tiled as it was (a
 * group no longer one). Another arrangement over the first keeps that way
 * back. A group moved whole (its selected windows dragged together) stays
 * one.
 *
 * In a group, ArrangeNextKey (Mod+Shift+Right) passes each window on to
 * the place of the next: the cascade's window in front goes to the back,
 * the one behind it comes forward, focused; ArrangePrevKey (Mod+Shift+Left)
 * the other way, the window at the back comes to the front.
 *
 * In a grid (side by side, stacked) ArrangeMoveLeftKey, ArrangeMoveRightKey,
 * ArrangeMoveUpKey and ArrangeMoveDownKey (Mod+Shift and the arrows, before
 * the keys above) carry the focused window to the place beside it that
 * way, the window there coming to its own; ArrangeGrowKey (Mod+Shift+plus)
 * and ArrangeShrinkKey (Mod+Shift+minus) make it larger or smaller, the
 * lines it shares with its neighbours moved. In a cascade those two make
 * every window larger or smaller, each at its step.
 *
 * ArrangeGridSideKey: the incomplete row of a grid, its windows larger, to
 * the next side, the same windows in it: from the bottom to the left, the
 * top, the right, the bottom again.
 *
 * A window of a cascade group maximized maximizes the cascade: the window
 * in front fills the room, each one behind it reaches from its step to the
 * far corner, the first step the whole room too; maximized again, the
 * cascade as it was. ArrangeNextKey and ArrangePrevKey turn it filled
 * too, each window taking the size of its new step.
 *
 * A window of a grid group maximized (its title bar double-clicked, its
 * button, MaximizeKey) fills the room by itself, still of the group;
 * maximized no more, it goes back to its place in it, wherever the group
 * was carried meanwhile.
 *
 * A group held with MouseMod stays one: a cascade is dragged and resized
 * whole; a grid (side by side, stacked) keeps filling its room, the window
 * carried changing places with the one where it is let go, the lines
 * between windows moved by resizing one of them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <WINGs/WBackend.h>

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland/xwayland.h>

#define MAX_ARRANGED 64
#define GRID_MIN 64	/* the narrowest a place of the grid (a window of a cascade resized) gets */
#define COLOR_TRIES 4096	/* colors looked at for a hue no other group has (there are 300) */

/* where a grid puts its incomplete row (column): ArrangeGridSideKey passes it on in this order */
enum grid_side { SIDE_BOTTOM, SIDE_LEFT, SIDE_TOP, SIDE_RIGHT, SIDE_COUNT };

/* a window as it was before the first arrangement, and where the last one put it */
struct arranged {
	struct wm_view *view;
	struct wlr_box before;	/* frame position (scene node) and window size, as view->saved */
	bool maximized, shaded;
	enum snap_zone tile;
	int x, y;	/* the scene node's position the arrangement gave */
	struct wlr_box cell;	/* the frame box it was given: ArrangeNextKey and ArrangePrevKey pass it on */
};

/* windows arranged together: a group of selected ones */
struct group {
	enum arrange_mode mode;
	int count;	/* 0: a free slot */
	int color;	/* its selection color, the n-th from the theme's (WMDecoration.group) */
	struct wlr_box area;	/* the room they were arranged in */
	bool filled;	/* the cascade maximized: each window from its step to the far corner */
	enum grid_side side;	/* a grid: where its incomplete row is */
	struct wlr_box steps[MAX_ARRANGED];	/* its places before, the ones it goes back to */
	struct arranged list[MAX_ARRANGED];
};

/* as many groups as are made: each allocated once and kept (pointers to it stay good), its slot used again */
static struct group **groups;
static int ngroups;
static bool busy;	/* arranging: each window raised by itself (arrange_raise_group) */
static bool sliding;	/* turned: the windows slide to their new places (ArrangeAnimationTime) */
static struct wm_view *coming;	/* back from miniaturized: its place in the group not given yet */
static struct group *chosen;	/* the group windows are added to: the last made or picked (arrange_choose_group) */

static void turn(struct group *g, int steps);
static void reflow(struct group *g, struct wm_view *still);
static void move_line(struct wlr_box *cells, int n, bool vertical, int at, int to, int gap);

/* a group dragged or resized by one of its windows (arrange_grab_begin) */
static struct {
	struct group *g;
	struct wm_view *leader;	/* the window held; NULL: no group follows */
	struct wm_view *views[MAX_ARRANGED];
	int dx[MAX_ARRANGED], dy[MAX_ARRANGED];	/* each scene node from the leader's */
	int count;
	int width, height;	/* the window size asked last, 0: not resized */
	struct wm_view *settling;	/* let go after a resize: the others follow its last sizes drawn */
	struct wlr_box base[MAX_ARRANGED];	/* the grid: each place (g->list's order) when held */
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

/* the room of a monitor: less the docks and panels */
static bool room_of(struct wm_server *s, struct wm_view *v, struct wlr_box *area)
{
	struct wlr_output *output = output_of(s, v);

	if (output == NULL)
		return false;
	wlr_output_layout_get_box(s->output_layout, output, area);
	dock_usable_area(s, area);
	return true;
}

static struct arranged *recorded(struct group *g, struct wm_view *v)
{
	int i;

	for (i = 0; g && i < g->count; i++)
		if (g->list[i].view == v)
			return &g->list[i];
	return NULL;
}

/* the group a window is in, as recorded */
static struct group *holder(struct wm_view *v)
{
	int i;

	for (i = 0; v && i < ngroups; i++)
		if (groups[i]->count > 0 && recorded(groups[i], v))
			return groups[i];
	return NULL;
}

/* the window out of the group's list */
static void drop(struct group *g, int i)
{
	memmove(&g->list[i], &g->list[i + 1], sizeof(g->list[0]) * (size_t)(g->count - i - 1));
	memmove(&g->steps[i], &g->steps[i + 1], sizeof(g->steps[0]) * (size_t)(g->count - i - 1));
	g->count--;
}

static void drop_view(struct group *g, struct wm_view *v)
{
	int i;

	for (i = 0; g && i < g->count; i++)
		if (g->list[i].view == v) {
			drop(g, i);
			return;
		}
}

static void shift_box(struct wlr_box *b, int dx, int dy)
{
	b->x += dx;
	b->y += dy;
}

/*
 * A window of a grid maximized by itself, or one of any group gone
 * fullscreen: still of the group, out of its place until it is maximized
 * (fullscreen) no more, then back to it (arrange_toggle_maximized,
 * arrange_view_fullscreen).
 */
static bool aside(const struct group *g, const struct wm_view *v)
{
	return v->fullscreen || (v->maximized && g->mode != ARRANGE_CASCADE);
}

/*
 * The group still as it was arranged: the windows no longer selected out
 * of it, the others where it put them (all moved alike: the group carried
 * whole, its places with it). No longer: the slot freed.
 */
static bool group_valid(struct group *g)
{
	int i, sx = 0, sy = 0;
	bool first = true;

	if (g == NULL || g->count == 0)
		return false;
	for (i = 0; i < g->count; i++)
		if (!g->list[i].view->selected)
			drop(g, i--);
	for (i = 0; i < g->count; i++) {
		struct arranged *a = &g->list[i];
		struct wm_view *v = a->view;
		int px, py, dx, dy;

		/* miniaturized (or coming back from it): still of the group, its place given again
		 * when it is shown (arrange_view_minimized) */
		if (v->minimized || v == coming || aside(g, v))
			continue;
		view_placed(v, &px, &py);	/* a new size not drawn yet: where it goes */
		dx = px - a->x;
		dy = py - a->y;

		if (!arrangeable(v) || v->maximized || v->tile != SNAP_NONE || v->shaded ||
		    (!first && (dx != sx || dy != sy))) {
			int n = g->count, k;

			g->count = 0;
			for (k = 0; k < n; k++)
				frame_update(g->list[k].view);	/* no longer of its color */
			return false;
		}
		sx = dx;
		sy = dy;
		first = false;
	}
	if (g->count == 0)
		return false;
	if (sx || sy) {
		for (i = 0; i < g->count; i++) {
			g->list[i].x += sx;
			g->list[i].y += sy;
			shift_box(&g->list[i].cell, sx, sy);
			shift_box(&g->steps[i], sx, sy);
		}
		shift_box(&g->area, sx, sy);
	}
	return true;
}

/* the group of a selected window, still one; NULL: none */
static struct group *group_of(struct wm_view *v)
{
	struct group *g = holder(v);

	return v && v->selected && group_valid(g) && recorded(g, v) ? g : NULL;
}

/* the group the keys act on: the focused window's, else that of a selected window (the topmost) */
static struct group *target_group(struct wm_server *s, struct wm_view *focused)
{
	struct group *g = group_of(focused);
	struct wm_view *v;

	if (g)
		return g;
	wl_list_for_each(v, &s->views, link)
		if (v->selected && (g = group_of(v)))
			return g;
	return NULL;
}

/* a group no longer one, else a new one; NULL: no memory for it */
static struct group *free_slot(void)
{
	struct group **more, *g;
	int i;

	for (i = 0; i < ngroups; i++)
		if (groups[i]->count == 0)
			return groups[i];
	if ((g = calloc(1, sizeof(*g))) == NULL)
		return NULL;
	if ((more = realloc(groups, sizeof(*groups) * (size_t)(ngroups + 1))) == NULL) {
		free(g);
		return NULL;
	}
	groups = more;
	groups[ngroups++] = g;
	return g;
}

/* each window back to where it was; the group no longer one */
static void bring_back(struct group *g)
{
	int n = g->count, i;

	g->count = 0;	/* out of the way back: maximized again, each window as any other */
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[i];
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

/* the frame (title bar, sides and resize bar) to a box; one that keeps its size in the middle of it;
 * a new size: moved when its program has drawn it, place and size at once */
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
		view_place_sized(v, x + side, y, w > 1 ? w : 1, h > 1 ? h : 1, sliding);
		frame_update(v);
		return;
	}
	wlr_scene_node_set_position(&v->scene_tree->node, x + side, y);
	frame_update(v);
}

/* one size for all, a title bar apart, the steps reaching from the room's corner to the far one:
 * each window as large as its run of steps leaves it; none smaller than 3/5 of the width and 2/3
 * of the height, runs of them side by side at that size when the screen is short of room
 * (the places only: show_places puts the windows there) */
static void cascade(struct wm_view **views, int n, const struct wlr_box *area, struct wlr_box *cells)
{
	int step = frame_title_height(views[n - 1]), w = area->width * 3 / 5, h = area->height * 2 / 3;
	int per, roomx, i;

	if (step < 16)
		step = 24;
	per = (area->height - h) / step + 1;
	if ((area->width - w) / step + 1 < per)
		per = (area->width - w) / step + 1;
	if (per < 1)
		per = 1;
	if (per >= n) {	/* one run: it fills the room */
		per = n;
		w = area->width - (n - 1) * step;
		h = area->height - (n - 1) * step;
	}
	roomx = area->width - w - (per - 1) * step;
	for (i = 0; i < n; i++) {
		int run = i / per, j = i % per, shift = roomx > 0 ? (run * 2 * step) % (roomx + 1) : 0;
		struct wlr_box b = { area->x + j * step + shift, area->y + j * step, w, h };

		cells[i] = b;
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

/*
 * Rows of `cols` places; an incomplete one (its windows sharing the whole
 * width) at the side given: below the full rows, above them, or the rows
 * turned to columns, the incomplete one at the left or the right sharing
 * the whole height. Its windows are the last ones at every side, the same
 * windows larger when the side changes. A grid with no incomplete row
 * stays in rows.
 */
static void grid(int n, const struct wlr_box *area, int cols, int rows, int gap, enum grid_side side,
		 struct wlr_box *cells)
{
	int left = n - (rows - 1) * cols;	/* the places of the incomplete row */
	bool across = left < cols && (side == SIDE_LEFT || side == SIDE_RIGHT);
	bool first = left < cols && (side == SIDE_TOP || side == SIDE_LEFT);
	int i;

	for (i = 0; i < n; i++) {
		int k = first ? (i + left) % n : i, row, col, inrow;	/* first: the last ones before the rest */

		if (first) {
			row = k < left ? 0 : 1 + (k - left) / cols;
			col = k < left ? k : (k - left) % cols;
			inrow = row == 0 ? left : cols;
		} else {
			row = k / cols;
			col = k % cols;
			inrow = row == rows - 1 ? left : cols;
		}
		if (across) {
			span(area->y, area->height, inrow, col, gap, &cells[i].y, &cells[i].height);
			span(area->x, area->width, rows, row, gap, &cells[i].x, &cells[i].width);
		} else {
			span(area->x, area->width, inrow, col, gap, &cells[i].x, &cells[i].width);
			span(area->y, area->height, rows, row, gap, &cells[i].y, &cells[i].height);
		}
	}
}

/* WindowArrangeGap: the space between arranged windows, none at the edges of the room */
static int arrange_gap(void)
{
	int gap = defaults_int("WindowArrangeGap", 2);

	return gap < 0 ? 0 : gap > 64 ? 64 : gap;
}

/*
 * The places of the arrangement `mode` for the windows shown, in the order
 * given; a miniaturized one keeps the cell it has, out of the count. The
 * number of windows shown.
 */
static int lay_out(enum arrange_mode mode, enum grid_side side, struct wm_view **views, int n,
		   const struct wlr_box *area, struct wlr_box *cells)
{
	struct wm_view *shown[MAX_ARRANGED];
	struct wlr_box at[MAX_ARRANGED];
	int m = 0, k = 0, i, cols;

	for (i = 0; i < n; i++)
		if (!views[i]->minimized)
			shown[m++] = views[i];
	if (m == 0)
		return 0;
	switch (mode) {
	case ARRANGE_CASCADE:
		cascade(shown, m, area, at);
		break;
	case ARRANGE_GRID:
		cols = (int)ceil(sqrt((double)m));
		grid(m, area, cols, (m + cols - 1) / cols, arrange_gap(), side, at);
		break;
	case ARRANGE_SIDE_BY_SIDE:
		grid(m, area, m, 1, arrange_gap(), SIDE_BOTTOM, at);
		break;
	case ARRANGE_STACKED:
		grid(m, area, 1, m, arrange_gap(), SIDE_BOTTOM, at);
		break;
	}
	for (i = 0; i < n; i++)
		if (!views[i]->minimized)
			cells[i] = at[k++];
	return m;
}

/* each window shown to its cell, raised in the order given (a cascade's last one in front); `still`
 * put there at once, the others slid when sliding */
static void show_places(struct group *g, struct wm_view **views, const struct wlr_box *cells, int n,
			struct wm_view *still)
{
	bool slide = sliding;
	int i;

	for (i = 0; i < n; i++) {
		if (views[i]->minimized || aside(g, views[i]))
			continue;
		sliding = slide && views[i] != still;
		put(views[i], &cells[i], &g->area, g->mode != ARRANGE_CASCADE || g->filled);
		view_raise(views[i]);
	}
	sliding = slide;
}

/* the windows of the group shown */
static int shown_count(struct group *g)
{
	int n = 0, i;

	for (i = 0; i < g->count; i++)
		if (!g->list[i].view->minimized)
			n++;
	return n;
}

/*
 * A filled cascade from its steps: the window in front (the last step
 * shown) fills the room, each one behind it reaches from its step to the
 * far corner (the steps measured from the first shown)
 */
static void fill_cells(struct group *g, const struct wlr_box *steps, struct wlr_box *cells)
{
	int first = -1, last = -1, i;

	for (i = 0; i < g->count; i++)
		if (!g->list[i].view->minimized) {
			if (first < 0)
				first = i;
			last = i;
		}
	if (first < 0)
		first = last = 0;
	for (i = 0; i < g->count; i++) {
		int dx = steps[i].x - steps[first].x, dy = steps[i].y - steps[first].y;

		if (i == last)
			dx = dy = 0;
		cells[i] = (struct wlr_box){ g->area.x + dx, g->area.y + dy, g->area.width - dx, g->area.height - dy };
	}
}

/* the grid in the order the windows were opened, as the window list */
static int by_order(const void *a, const void *b)
{
	const struct wm_view *x = *(struct wm_view *const *)a, *y = *(struct wm_view *const *)b;

	return x->order < y->order ? -1 : x->order > y->order;
}

/* a color a group can take: not within 30 degrees of the selection color, its hue no other group's */
static bool color_free(int color, struct group *g)
{
	int hue = WMDecorationGroupHue(color), i;

	if (hue < 30 || hue > 330)
		return false;
	for (i = 0; i < ngroups; i++)
		if (groups[i] != g && groups[i]->count > 0 &&
		    WMDecorationGroupHue(groups[i]->color) == hue)
			return false;
	return true;
}

/*
 * The selection color of a group made: always the same sequence, the
 * first color of it free, each one the golden angle further round from
 * the one before (WMDecorationGroupHue); no hue twice, none within 30
 * degrees of the selection color itself, the one of the windows selected
 * of no group.
 */
/* the first color from `from` free and not of hue `not` (-1: any); more groups than hues: one taken already */
static int next_color(int from, struct group *g, int not)
{
	int color, hue;

	for (color = from; color < from + COLOR_TRIES; color++)
		if (color_free(color, g) && WMDecorationGroupHue(color) != not)
			return color;
	for (color = from;; color++)
		if ((hue = WMDecorationGroupHue(color)) >= 30 && hue <= 330 && hue != not)
			return color;
}

static int free_color(struct group *g)
{
	return next_color(1, g, -1);
}

/*
 * ShuffleGroupColorsKey: the group of the focused window the next color of
 * the sequence after its own that no other group has (those as they are).
 */
void arrange_shuffle_colors(struct wm_view *focused)
{
	struct group *g = group_of(focused);
	int i;

	if (g == NULL)
		return;
	g->color = next_color(g->color + 1, g, WMDecorationGroupHue(g->color));
	for (i = 0; i < g->count; i++)
		frame_update(g->list[i].view);
}

/* the selection color of a window's group (WMDecoration.group); 0: of none */
int arrange_group_color(struct wm_view *view)
{
	struct group *g = holder(view);

	return g ? g->color : 0;
}

/*
 * The windows (bottom first, as stacked) arranged as the group g: each
 * out of the group it was in, its way back kept from there.
 */
static void build(struct wm_server *s, struct group *g, struct wm_view **views, int n, struct wm_view *focused,
		  enum arrange_mode mode)
{
	struct arranged now[MAX_ARRANGED];
	struct wlr_box cells[MAX_ARRANGED];
	struct wlr_box area;
	struct wm_view *at = views[n - 1];
	int color = g->count > 0 ? g->color : 0;	/* arranged again: its color kept */
	int i;

	for (i = n - 1; i >= 0 && at->minimized; i--)
		at = views[i];	/* the room of a window shown */
	for (i = 0; i < n; i++)
		if (views[i] == focused)
			at = focused;
	if (!room_of(s, at, &area))
		return;
	for (i = 0; i < n; i++) {
		struct group *h = holder(views[i]);
		struct arranged kept, *k = NULL;

		if (h && (h == g || group_valid(h)) && recorded(h, views[i])) {
			kept = *recorded(h, views[i]);
			k = &kept;
		}
		if (h && h != g)
			drop_view(h, views[i]);	/* in this group now */
		loosen(views[i], &now[i], k);
	}
	if (mode != ARRANGE_CASCADE)	/* a grid in the order the windows were opened */
		qsort(views, (size_t)n, sizeof(views[0]), by_order);
	memset(cells, 0, sizeof(cells));	/* a miniaturized one: its place given when it is shown */
	if (mode != g->mode || g->count == 0)
		g->side = SIDE_BOTTOM;	/* a new grid: its incomplete row at the bottom */
	lay_out(mode, g->side, views, n, &area, cells);
	g->mode = mode;
	g->filled = false;
	g->area = area;
	busy = true;	/* the cascade raises its windows one by one, the last in front */
	show_places(g, views, cells, n, NULL);
	busy = false;
	g->color = color ? color : free_color(g);
	chosen = g;	/* the windows added next go to it */
	g->count = n;
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[i];
		int k;

		for (k = 0; k < n && now[k].view != views[i]; k++)
			;
		*a = now[k];
		view_placed(views[i], &a->x, &a->y);
		a->cell = cells[i];
		frame_update(views[i]);	/* its group's color */
	}
}

/* the windows of a group, bottom first, as they are stacked */
static int members(struct wm_server *s, struct group *g, struct wm_view **out)
{
	struct wm_view *v;
	int n = 0;

	wl_list_for_each_reverse(v, &s->views, link)
		if (recorded(g, v))
			out[n++] = v;
	return n;
}

void arrange_windows(struct wm_server *s, struct wm_view *focused, enum arrange_mode mode)
{
	struct wm_view *views[MAX_ARRANGED], *v;
	struct group *g;
	int n = 0;

	if (focused && !arrangeable(focused))
		focused = NULL;
	/* the selected windows of no group: a new one */
	wl_list_for_each_reverse(v, &s->views, link)
		if (n < MAX_ARRANGED && v->selected && arrangeable(v) && group_of(v) == NULL)
			views[n++] = v;
	g = group_of(focused);
	if (g == NULL && n > 0) {
		if ((g = free_slot()) != NULL)
			build(s, g, views, n, focused, mode);
		return;
	}
	if (g == NULL)
		g = target_group(s, focused);
	if (g) {
		if (g->mode == mode) {
			bring_back(g);
			return;
		}
		n = members(s, g, views);
		build(s, g, views, n, focused, mode);
		return;
	}
	/* nothing selected: no arrangement, the windows float where they are */
}

/* --- the groups from the menus (winmenu.c) ---------------------------------------- */

/* the group windows are added to: the one picked or made last, else the focused window's, else any */
static struct group *current(struct wm_server *s, struct wm_view *focused)
{
	struct group *g;

	if (chosen && chosen->count > 0 && group_valid(chosen))
		return chosen;
	chosen = NULL;
	if ((g = group_of(focused)) != NULL)
		return g;
	return target_group(s, NULL);
}

int arrange_groups(struct wm_server *s, struct wm_view *focused, struct arrange_group *out, int max)
{
	struct group *now = current(s, focused);
	int i, n = 0;

	for (i = 0; i < ngroups; i++) {
		struct group *g = groups[i];

		if (g->count == 0 || !group_valid(g))
			continue;
		if (out && n < max) {
			out[n].id = i;
			out[n].mode = g->mode;
			out[n].color = g->color;
			out[n].count = g->count;
			out[n].current = g == now;
		}
		n++;
	}
	return n;	/* all of them: more than max, the first max given */
}

/* the group picked in a menu: the windows added next go to it, its front window focused, the group with it */
void arrange_choose_group(struct wm_server *s, int id)
{
	struct wm_view *views[MAX_ARRANGED], *front = NULL;
	struct group *g;
	int n, i;

	if (id < 0 || id >= ngroups || (g = groups[id])->count == 0 || !group_valid(g))
		return;
	chosen = g;
	n = members(s, g, views);
	if (g->mode == ARRANGE_CASCADE) {
		/* the cascade's window in front: the last of its steps shown */
		for (i = g->count - 1; i >= 0 && front == NULL; i--)
			if (!g->list[i].view->minimized)
				front = g->list[i].view;
	}
	for (i = n - 1; i >= 0 && front == NULL; i--)	/* a grid: the window on top of the others */
		if (!views[i]->minimized)
			front = views[i];
	if (front == NULL && n > 0)
		front = views[n - 1];
	if (front)
		view_activate(front);	/* raised, its group in front with it (arrange_raise_group) */
}

int arrange_current_group(struct wm_server *s, struct wm_view *focused)
{
	struct group *g = current(s, focused);
	int i;

	for (i = 0; g && i < ngroups; i++)
		if (groups[i] == g)
			return i;
	return -1;
}

bool arrange_can_add(struct wm_server *s, struct wm_view *view)
{
	struct group *g;

	if (view == NULL || !arrangeable(view))
		return false;
	if ((g = current(s, view)) == NULL)
		return !view->selected;	/* no group yet: marked for the one the next arrangement makes */
	return !recorded(g, view) && g->count < MAX_ARRANGED;
}

bool arrange_can_remove(struct wm_view *view)
{
	return view && (group_of(view) != NULL || view->selected);
}

/*
 * The window into the current group (arrange_current_group), selected: the
 * group arranged again as it is (its arrangement, its color), the new
 * window in front of a cascade, in its order in a grid; out of the group
 * it was in.
 */
bool arrange_add(struct wm_server *s, struct wm_view *view)
{
	struct wm_view *views[MAX_ARRANGED], *at;
	struct group *g, *old;
	int n;

	if (!arrange_can_add(s, view))
		return false;
	if (current(s, view) == NULL) {
		view_toggle_selected(view);	/* selected: of the group the next arrangement makes */
		return true;
	}
	g = current(s, view);
	old = group_of(view);
	n = members(s, g, views);
	at = n > 0 ? views[n - 1] : view;	/* the group stays on its monitor */
	views[n++] = view;	/* on top: the front of a cascade */
	if (!view->selected)
		view_toggle_selected(view);
	build(s, g, views, n, at, g->mode);
	if (old && old != g && old->count > 0 && group_valid(old))
		reflow(old, NULL);	/* the group it left closes up */
	view_activate(view);
	return true;
}

/*
 * The window out of its group, no longer selected: back where it was before
 * it was arranged (maximized or tiled as it was), the others closing up.
 */
bool arrange_remove(struct wm_view *view)
{
	struct group *g = group_of(view);
	struct arranged a;

	if (g == NULL) {
		/* only marked (selected, of no group yet): no longer */
		if (view == NULL || !view->selected)
			return false;
		view_toggle_selected(view);
		return true;
	}
	a = *recorded(g, view);
	drop_view(g, view);	/* of no group now: what follows is the window's alone */
	if (view->selected)
		view_toggle_selected(view);
	view_set_arranged(view, false);
	if (!view->minimized && !view->fullscreen) {
		if (view->maximized)
			view_set_maximized(view, false);
		wlr_scene_node_set_position(&view->scene_tree->node, a.before.x, a.before.y);
		if (!view_fixed_size(view))
			view_set_size(view, a.before.width, a.before.height);
		if (a.maximized) {
			view_set_maximized(view, true);
			view->saved = a.before;
		} else if (a.tile != SNAP_NONE) {
			view_toggle_tile(view, a.tile);
			view->saved = a.before;
			view_rearrange(view);
		}
		if (a.shaded)
			view_set_shaded(view, true);
	}
	frame_update(view);
	if (g->count > 0 && group_valid(g))
		reflow(g, NULL);	/* the others take the places among themselves */
	return true;
}

/*
 * A window of a group raised (clicked, focused, its title bar, its
 * application's tile in the dock): the whole group in front of the other
 * windows. A cascade stays one: turned (as by ArrangeNextKey) until the
 * window is the one in front, the others behind it step by step; in a
 * grid the window on top of the others. False: not one of a group, raised
 * alone.
 */
bool arrange_raise_group(struct wm_view *view)
{
	struct wm_view *views[MAX_ARRANGED];
	struct group *g;
	int n, i;

	if (busy || view->minimized || (g = group_of(view)) == NULL || shown_count(g) < 2)
		return false;
	if (g->mode == ARRANGE_CASCADE) {
		int k = 0;

		/* straight to the front: each window to its new step at once, not step by step;
		 * the steps those of the windows shown */
		for (i = 0; i < g->count && g->list[i].view != view; i++)
			if (!g->list[i].view->minimized)
				k++;
		if (i < g->count)
			turn(g, shown_count(g) - 1 - k);
		busy = true;
		for (i = 0; i < g->count; i++)	/* back to front, in the order of the steps */
			if (!g->list[i].view->minimized)
				view_raise(g->list[i].view);
		busy = false;
		return true;
	}
	busy = true;
	n = members(view->server, g, views);
	for (i = 0; i < n; i++)
		if (views[i] != view && !views[i]->minimized)
			view_raise(views[i]);
	view_raise(view);
	busy = false;
	return true;
}

/* two windows the selection carries together: of the same group, or of none */
bool arrange_together(struct wm_view *a, struct wm_view *b)
{
	return holder(a) == holder(b);
}

/*
 * A window of the group miniaturized, back or closed: the windows shown
 * take the arrangement's places among themselves, in their order, slid
 * there (`still`, the one coming back out of sight, put at once); a filled
 * cascade fills the room again from its new steps.
 */
static void reflow(struct group *g, struct wm_view *still)
{
	struct wm_view *views[MAX_ARRANGED];
	struct wlr_box cells[MAX_ARRANGED];
	int n = g->count, i;

	for (i = 0; i < n; i++) {
		views[i] = g->list[i].view;
		cells[i] = g->list[i].cell;
	}
	if (lay_out(g->mode, g->side, views, n, &g->area, cells) == 0)
		return;
	if (g->mode == ARRANGE_CASCADE && g->filled) {
		for (i = 0; i < n; i++)
			if (!views[i]->minimized)
				g->steps[i] = cells[i];	/* the steps it goes back to */
		fill_cells(g, g->steps, cells);
	}
	busy = true;
	sliding = true;
	show_places(g, views, cells, n, still);
	sliding = false;
	busy = false;
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[i];

		a->cell = cells[i];
		if (!a->view->minimized)
			view_placed(a->view, &a->x, &a->y);
	}
}

/*
 * A window of a group miniaturized: the others close up, each to a place of
 * the arrangement made for them; shown again, it comes back to its place in
 * the group's order and they make room for it.
 */
void arrange_view_minimized(struct wm_view *view)
{
	struct group *g = holder(view);

	if (busy || g == NULL || !view->selected)
		return;
	coming = view->minimized ? NULL : view;	/* not where the group was carried meanwhile: not counted */
	if (group_valid(g) && recorded(g, view))
		reflow(g, coming);
	coming = NULL;
}

/*
 * A window of a group out of fullscreen: back to its
 * place in it, wherever the group was carried or turned meanwhile. False:
 * of no group still as it was arranged, its size before restored as any
 * other's.
 */
bool arrange_view_fullscreen(struct wm_view *view)
{
	struct group *g = holder(view);
	struct arranged *a;
	bool valid;

	if (busy || view->fullscreen || view->maximized || g == NULL)
		return false;
	coming = view;	/* not where the group put it: not counted */
	valid = group_valid(g);
	coming = NULL;
	if (!valid || (a = recorded(g, view)) == NULL)
		return false;
	busy = true;
	put(view, &a->cell, &g->area, g->mode != ARRANGE_CASCADE || g->filled);
	view_placed(view, &a->x, &a->y);
	busy = false;
	return true;
}

/*
 * A window of a group its program took away while it goes on running: its
 * place kept for a moment, the others where they are. A program that
 * remakes its window (a browser whose own title bar is turned on or off:
 * GTK hides the window, makes it anew and shows it) opens the new one at
 * once, and it takes the place, selected, of the group still: the window
 * its program restores with the same name of its session
 * (xdg-session-management, toplevelsession.c: view->session_key); one of a
 * program without a session, the toplevel of the same client with the
 * same app_id. None by then, or the program gone: the others close up
 * (reflow).
 */
#define VACANCY_MS 1000	/* from the window gone to the new one's first commit, and to its showing */
#define MAX_VACANT 8

struct vacancy {
	struct group *g;	/* NULL: a free slot */
	enum arrange_mode mode;	/* the group's when the window went */
	int index;	/* its place in g->list */
	struct arranged a;	/* a.view NULL */
	struct wlr_box step;
	uint64_t key;	/* the window's in its session; 0: of none, matched by client and app_id */
	struct wl_client *client;
	char *app_id;
	struct wm_view *view;	/* the new window that came for it, not shown yet */
	struct wl_event_source *timer;
	struct wl_listener client_gone;
};

static struct vacancy vacant[MAX_VACANT];

/* the place no longer kept; the others close up (none came for it: `filled` false) */
static void vacancy_close(struct vacancy *v, bool filled)
{
	struct group *g = v->g;

	if (g == NULL)
		return;
	v->g = NULL;
	v->view = NULL;
	wl_event_source_remove(v->timer);
	v->timer = NULL;
	wl_list_remove(&v->client_gone.link);
	free(v->app_id);
	v->app_id = NULL;
	if (!filled && !busy && g->count > 0 && (grab.leader == NULL || g != grab.g) && group_valid(g))
		reflow(g, NULL);
}

static int vacancy_expired(void *data)
{
	vacancy_close(data, false);
	return 0;
}

static void vacancy_client_gone(struct wl_listener *listener, void *data)
{
	struct vacancy *v = wl_container_of(listener, v, client_gone);

	(void)data;
	vacancy_close(v, false);
}

/* the place a window comes for: the one of its name in its session, else (of none) one its
 * program left with the same app_id */
static struct vacancy *vacancy_for(struct wm_view *view)
{
	const char *id;
	int i;

	if (view->toplevel == NULL || view->toplevel->parent)
		return NULL;
	for (i = 0; i < MAX_VACANT; i++) {
		struct vacancy *v = &vacant[i];

		if (v->g == NULL || v->view || v->client != view_client(view))
			continue;
		if (view->session_key || v->key) {
			if (view->session_key == v->key)
				return v;
			continue;
		}
		id = view->toplevel->app_id;
		if (v->app_id ? id && strcmp(id, v->app_id) == 0 : id == NULL)
			return v;
	}
	return NULL;
}

/* the window just gone from g (its place `index`, as recorded `a`, its step): its place kept;
 * false: it can not be (the others close up) */
static bool vacancy_open(struct group *g, struct wm_view *view, int index, const struct arranged *a,
			 const struct wlr_box *step)
{
	struct wl_client *client = view_client(view);
	struct vacancy *v = NULL;
	int i;

	if (view->toplevel == NULL || client == NULL || g->count < 1)
		return false;
	for (i = 0; i < MAX_VACANT && v == NULL; i++)
		if (vacant[i].g == NULL)
			v = &vacant[i];
	if (v == NULL) {	/* all kept: the first given up */
		v = &vacant[0];
		vacancy_close(v, false);
	}
	v->timer = wl_event_loop_add_timer(wl_display_get_event_loop(view->server->display), vacancy_expired, v);
	if (v->timer == NULL)
		return false;
	v->g = g;
	v->mode = g->mode;
	v->index = index;
	v->a = *a;
	v->a.view = NULL;
	v->step = *step;
	v->key = view->session_key;
	v->client = client;
	v->app_id = view->toplevel->app_id ? strdup(view->toplevel->app_id) : NULL;
	v->view = NULL;
	v->client_gone.notify = vacancy_client_gone;
	wl_client_add_destroy_listener(client, &v->client_gone);
	wl_event_source_timer_update(v->timer, VACANCY_MS);
	return true;
}

/* a new window's first commit: the one a place is kept for, waited for until it is shown */
void arrange_view_created(struct wm_view *view)
{
	struct vacancy *v = vacancy_for(view);

	if (v) {
		v->view = view;
		wl_event_source_timer_update(v->timer, VACANCY_MS);
	}
}

/* a window shown: the one a place was kept for (or the same, shown again) to it, still selected;
 * true: it is there */
bool arrange_view_mapped(struct wm_view *view)
{
	struct vacancy *v = NULL;
	struct arranged *a;
	struct group *g;
	int i;

	for (i = 0; i < MAX_VACANT && v == NULL; i++)
		if (vacant[i].g && vacant[i].view == view)
			v = &vacant[i];
	if (v == NULL && (v = vacancy_for(view)) == NULL)
		return false;
	if (view->minimized) {	/* restored miniaturized: not shown, no place of a group */
		vacancy_close(v, false);
		return false;
	}
	g = v->g;
	if (busy || g->count == 0 || g->mode != v->mode || !group_valid(g) || g->count >= MAX_ARRANGED) {
		vacancy_close(v, false);
		return false;
	}
	i = v->index < g->count ? v->index : g->count;
	memmove(&g->list[i + 1], &g->list[i], sizeof(g->list[0]) * (size_t)(g->count - i));
	memmove(&g->steps[i + 1], &g->steps[i], sizeof(g->steps[0]) * (size_t)(g->count - i));
	g->count++;
	a = &g->list[i];
	*a = v->a;
	a->view = view;
	g->steps[i] = v->step;
	view->selected = true;
	busy = true;
	put(view, &a->cell, &g->area, g->mode != ARRANGE_CASCADE || g->filled);
	busy = false;
	view_placed(view, &a->x, &a->y);
	vacancy_close(v, true);
	return true;
}

/* a window let go by its client before it was shown */
void arrange_view_destroyed(struct wm_view *view)
{
	int i;

	for (i = 0; i < MAX_VACANT; i++)
		if (vacant[i].g && vacant[i].view == view)
			vacancy_close(&vacant[i], false);
}

/* a window closed: out of every way back */
void arrange_view_gone(struct wm_view *view)
{
	struct group *g = holder(view);
	struct arranged gone;
	struct wlr_box step;
	bool kept = false;
	int index = -1, i;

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
	arrange_view_destroyed(view);	/* the one that came for a place gone too */
	if (g && recorded(g, view)) {
		index = (int)(recorded(g, view) - g->list);
		gone = *recorded(g, view);
		step = g->steps[index];
	}
	for (i = 0; i < ngroups; i++)
		drop_view(groups[i], view);
	/* its place kept for the window its program opens again (vacancy_open): no reflow yet */
	if (index >= 0 && !busy && view->selected && !view->minimized && !aside(g, view) &&
	    (grab.leader == NULL || g != grab.g) && g->count > 0 && group_valid(g))
		kept = vacancy_open(g, view, index, &gone, &step);
	if (!kept && !busy && g && (grab.leader == NULL || g != grab.g) && g->count > 0 && group_valid(g))
		reflow(g, NULL);	/* the others close up */
}

/*
 * SelectAllKey on a window of a group: that group undone, its windows still
 * selected in the selection color of the theme (where they are), the other
 * groups as they were; again, none of them selected (as below).
 * Elsewhere: every window an arrangement would take on the monitor of the
 * focused window (the pointer's when none) and of no group selected; all
 * of them selected already: none of them. The windows of the groups stay
 * as they are; the arrangement keys then take the ones selected.
 */
void arrange_select_all(struct wm_server *s, struct wm_view *focused)
{
	struct group *g = group_of(focused);
	int n, i;

	if (g) {
		n = g->count;
		g->count = 0;	/* no longer a group */
		for (i = 0; i < n; i++)
			frame_update(g->list[i].view);	/* the theme's selection color again */
		return;
	}
	arrange_select_screen(s, focused, !arrange_screen_selected(s, focused));
}

/* the windows of no group on the monitor of focused (else of the pointer): all of them selected? */
bool arrange_screen_selected(struct wm_server *s, struct wm_view *focused)
{
	struct wlr_output *output = output_of(s, focused && arrangeable(focused) ? focused : NULL);
	struct wm_view *v;
	bool any = false;

	wl_list_for_each(v, &s->views, link)
		if (output && arrangeable(v) && output_of(s, v) == output && group_of(v) == NULL) {
			if (!v->selected)
				return false;
			any = true;
		}
	return any;
}

/* those windows all selected (select) or none: the groups as they are */
void arrange_select_screen(struct wm_server *s, struct wm_view *focused, bool select)
{
	struct wlr_output *output = output_of(s, focused && arrangeable(focused) ? focused : NULL);
	struct wm_view *v;

	if (output == NULL)
		return;
	wl_list_for_each(v, &s->views, link)
		if (arrangeable(v) && output_of(s, v) == output && group_of(v) == NULL && v->selected != select)
			view_toggle_selected(v);
}

/*
 * ArrangeNextKey: the windows of the group, each to the place of the
 * next. In a cascade the window in front goes to the back, the others one
 * step forward, the new one in front focused, every window at the size it
 * has; in the grid, columns and rows, each window to the next cell.
 * ArrangePrevKey (steps -1): the other way, the window at the back to the
 * front, the others one step back; each window to the cell before. Steps
 * more than one at once: each window straight to its place, once.
 */
static void turn(struct group *g, int steps)
{
	struct wlr_box cells[MAX_ARRANGED];
	struct arranged was[MAX_ARRANGED];
	int at[MAX_ARRANGED], n = 0, i;

	/* the windows shown pass on their places; a miniaturized one keeps its own in the list */
	for (i = 0; i < g->count; i++)
		if (!g->list[i].view->minimized)
			at[n++] = i;
	if (n < 2)
		return;
	steps = ((steps % n) + n) % n;
	if (steps == 0)
		return;
	for (i = 0; i < n; i++) {
		cells[i] = g->list[at[i]].cell;
		was[i] = g->list[at[i]];
	}
	for (i = 0; i < n; i++)
		g->list[at[i]] = was[(i - steps + n) % n];
	busy = true;
	sliding = true;	/* each window slides to its new place */
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[at[i]];

		a->cell = cells[i];
		if (aside(g, a->view)) {
			;	/* its new place given when it is back in the group */
		} else if (g->mode == ARRANGE_CASCADE && !g->filled) {
			/* only the places change: every window keeps the size the cascade has now (or the one
			 * it is about to draw: turned again before it did) */
			struct wm_view *v = a->view;
			bool drawing = v->rz.following && v->rz.edges == 0;

			view_place_sized(v, a->cell.x + frame_side_width(v), a->cell.y,
					 drawing ? v->rz.want.width : view_geometry(v)->width,
					 drawing ? v->rz.want.height : view_geometry(v)->height, true);
			frame_update(v);
		} else {
			put(a->view, &a->cell, &g->area, true);	/* filled: each window the size of its step */
		}
		if (g->mode == ARRANGE_CASCADE)
			view_raise(a->view);	/* back to front, in the order of the steps */
		view_placed(a->view, &a->x, &a->y);
	}
	sliding = false;
	busy = false;
}

/* the group of the focused window; no window focused, that of a selected one. False: none (the
 * key shared with FocusNextKey, FocusPrevKey: the focus moves instead) */
bool arrange_rotate(struct wm_server *s, struct wm_view *focused, bool back)
{
	struct group *g = focused ? group_of(focused) : target_group(s, NULL);
	int i;

	if (g == NULL)
		return false;
	if (shown_count(g) < 2)
		return true;
	turn(g, back ? -1 : 1);
	if (g->mode != ARRANGE_CASCADE)
		return true;
	for (i = g->count - 1; i >= 0 && g->list[i].view->minimized; i--)
		;
	view_focus(g->list[i].view, view_surface(g->list[i].view));	/* the one in front now */
	return true;
}

/* the grid (side by side, stacked) the focused window is in, as it was arranged; NULL: none */
static struct group *grid_of(struct wm_view *focused)
{
	struct group *g = group_of(focused);

	return g && g->mode != ARRANGE_CASCADE ? g : NULL;
}

/* a window of the grid in its place: shown, not maximized by itself */
static bool in_place(struct group *g, int i)
{
	return !g->list[i].view->minimized && !aside(g, g->list[i].view);
}

/*
 * ArrangeMoveLeftKey, ArrangeMoveRightKey, ArrangeMoveUpKey,
 * ArrangeMoveDownKey: the focused window of a grid (side by side, stacked)
 * changes places with the one beside it that way (the nearest place whose
 * middle is that way, straight ahead first), both slid there, the places
 * staying where they are. False: the focused window of no grid.
 */
bool arrange_move(struct wm_server *s, struct wm_view *focused, enum arrange_direction dir)
{
	struct group *g = grid_of(focused);
	struct arranged *me, t;
	struct wlr_box cm, ct;
	double fx, fy, best = 0;
	int k, to = -1, i;

	(void)s;
	if (g == NULL)
		return false;
	me = recorded(g, focused);
	k = (int)(me - g->list);
	if (!in_place(g, k))
		return true;
	fx = me->cell.x + me->cell.width / 2.0;
	fy = me->cell.y + me->cell.height / 2.0;
	for (i = 0; i < g->count; i++) {
		struct wlr_box *c = &g->list[i].cell;
		double dx = c->x + c->width / 2.0 - fx, dy = c->y + c->height / 2.0 - fy, along, across, score;

		if (i == k || !in_place(g, i))
			continue;
		along = dir == ARRANGE_LEFT ? -dx : dir == ARRANGE_RIGHT ? dx : dir == ARRANGE_UP ? -dy : dy;
		across = dir == ARRANGE_LEFT || dir == ARRANGE_RIGHT ? dy : dx;
		if (along <= 0)
			continue;
		score = along + 2 * fabs(across);
		if (to < 0 || score < best) {
			to = i;
			best = score;
		}
	}
	if (to < 0)
		return true;
	cm = g->list[k].cell;
	ct = g->list[to].cell;
	t = g->list[k];
	g->list[k] = g->list[to];
	g->list[to] = t;
	g->list[k].cell = cm;
	g->list[to].cell = ct;
	busy = true;
	sliding = true;
	put(g->list[k].view, &cm, &g->area, true);
	put(g->list[to].view, &ct, &g->area, true);
	sliding = false;
	busy = false;
	view_placed(g->list[k].view, &g->list[k].x, &g->list[k].y);
	view_placed(g->list[to].view, &g->list[to].x, &g->list[to].y);
	return true;
}

/*
 * A cascade larger or smaller by dx, dy: every window the same size still,
 * each at its step; as large as the step furthest from the corner lets it
 * be in the room, none smaller than GRID_MIN. Filled, it stays as it is.
 */
static void resize_cascade(struct group *g, int dx, int dy)
{
	int right = g->area.x + g->area.width, bottom = g->area.y + g->area.height, w = 0, h = 0, i;

	if (g->filled)
		return;
	for (i = 0; i < g->count; i++) {
		struct wlr_box *c = &g->list[i].cell;

		if (g->list[i].view->minimized)
			continue;
		if (w == 0) {
			w = c->width + dx;
			h = c->height + dy;
		}
		if (w > right - c->x)
			w = right - c->x;
		if (h > bottom - c->y)
			h = bottom - c->y;
	}
	w = w < GRID_MIN ? GRID_MIN : w;
	h = h < GRID_MIN ? GRID_MIN : h;
	busy = true;
	sliding = true;
	for (i = 0; i < g->count; i++) {
		struct arranged *a = &g->list[i];

		a->cell.width = w;	/* a miniaturized one too: back at the cascade's size */
		a->cell.height = h;
		if (a->view->minimized || aside(g, a->view))
			continue;
		put(a->view, &a->cell, &g->area, false);
		view_placed(a->view, &a->x, &a->y);
	}
	sliding = false;
	busy = false;
}

/*
 * ArrangeGrowKey, ArrangeShrinkKey, a twentieth of the room each time. In
 * a cascade every window larger or smaller (resize_cascade). In a grid
 * (side by side, stacked) the focused window, at each of its sides that has
 * a neighbour, the lines it shares with them moved (the places on the
 * other side of each line smaller or larger, none narrower than GRID_MIN),
 * slid there. False: the focused window of no group.
 */
bool arrange_resize(struct wm_server *s, struct wm_view *focused, bool grow)
{
	struct group *g = group_of(focused);
	struct wlr_box cells[MAX_ARRANGED], b, *area;
	int at[MAX_ARRANGED], n = 0, gap = arrange_gap(), dx, dy, i;

	(void)s;
	if (g == NULL)
		return false;
	area = &g->area;
	dx = (area->width / 20 > 8 ? area->width / 20 : 8) * (grow ? 1 : -1);
	dy = (area->height / 20 > 8 ? area->height / 20 : 8) * (grow ? 1 : -1);
	if (g->mode == ARRANGE_CASCADE) {
		resize_cascade(g, dx, dy);
		return true;
	}
	if (!in_place(g, (int)(recorded(g, focused) - g->list)))
		return true;
	b = recorded(g, focused)->cell;
	for (i = 0; i < g->count; i++)	/* the places of the windows shown: the lines are theirs */
		if (!g->list[i].view->minimized) {
			at[n] = i;
			cells[n++] = g->list[i].cell;
		}
	if (b.x + b.width < area->x + area->width)
		move_line(cells, n, true, b.x + b.width, b.x + b.width + dx, gap);
	if (b.x > area->x)
		move_line(cells, n, true, b.x - gap, b.x - gap - dx, gap);
	if (b.y + b.height < area->y + area->height)
		move_line(cells, n, false, b.y + b.height, b.y + b.height + dy, gap);
	if (b.y > area->y)
		move_line(cells, n, false, b.y - gap, b.y - gap - dy, gap);
	busy = true;
	sliding = true;
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[at[i]];

		if (memcmp(&a->cell, &cells[i], sizeof(cells[i])) == 0)
			continue;
		a->cell = cells[i];
		if (!aside(g, a->view)) {
			put(a->view, &a->cell, area, true);
			view_placed(a->view, &a->x, &a->y);
		}
	}
	sliding = false;
	busy = false;
	return true;
}

/*
 * ArrangeGridSideKey: the grid of the focused window's group (else of a
 * selected window) its incomplete row at the
 * next side, the same windows in it, slid there.
 */
void arrange_grid_side(struct wm_server *s, struct wm_view *focused)
{
	struct group *g = target_group(s, focused);

	if (g == NULL || g->mode != ARRANGE_GRID || shown_count(g) < 3)
		return;
	g->side = (g->side + 1) % SIDE_COUNT;
	reflow(g, NULL);
}

/*
 * A window of a cascade group maximized (its button, MaximizeKey, the
 * window menu): the whole cascade fills the room of its monitor, the
 * window at the first step all of it, each one after it from its step to
 * the far corner, smaller and smaller, the title bars still a step apart.
 * Maximized again, every window back to its step and size. False: not one
 * of a cascade group, maximized as any other.
 */
bool arrange_toggle_maximized(struct wm_view *view)
{
	struct group *g = group_of(view);
	struct wlr_box area;
	int n, i, first;

	if (g && g->mode != ARRANGE_CASCADE) {	/* a grid: the window alone, back to its place after */
		struct arranged *a = recorded(g, view);

		view_set_maximized(view, !view->maximized);
		if (!view->maximized) {
			busy = true;
			put(view, &a->cell, &g->area, true);
			view_placed(view, &a->x, &a->y);
			busy = false;
		}
		return true;
	}
	if (g == NULL || g->mode != ARRANGE_CASCADE || shown_count(g) < 2)
		return false;
	n = g->count;
	for (first = 0; first < n && g->list[first].view->minimized; first++)
		;	/* the first step shown */
	if (!g->filled && !room_of(view->server, g->list[first].view, &area))
		return false;
	if (!g->filled)
		g->area = area;
	if (g->filled) {
		for (i = 0; i < n; i++)
			g->list[i].cell = g->steps[i];
	} else {
		struct wlr_box cells[MAX_ARRANGED];

		for (i = 0; i < n; i++)
			g->steps[i] = g->list[i].cell;
		fill_cells(g, g->steps, cells);	/* the one in front fills the room */
		for (i = 0; i < n; i++)
			g->list[i].cell = cells[i];
	}
	busy = true;
	for (i = 0; i < n; i++) {
		struct arranged *a = &g->list[i];

		if (a->view->minimized || aside(g, a->view))
			continue;	/* its place given when it is shown */
		put(a->view, &a->cell, &g->area, !g->filled);	/* filled: to the corner, not rounded to rows */
		view_raise(a->view);
		view_placed(a->view, &a->x, &a->y);
	}
	busy = false;
	g->filled = !g->filled;
	sound_play(g->filled ? "maximize" : "unmaximize");
	view_focus_in_place(view);	/* the steps keep their order: the larger ones behind */
	return true;
}

/*
 * A window of a cascade group dragged with MouseMod and the first button
 * or resized with MouseMod and the third: the whole cascade goes with it,
 * every window at the size of the one held, a step apart as before. Let
 * go, the cascade is where it was left: ArrangeNextKey, ArrangePrevKey and the way back
 * go on from there. Resized by its resize bar too; dragged by its title
 * bar (NULL here), the selection carries it (input.c).
 */
void arrange_grab_begin(struct wm_view *view)
{
	struct group *g = group_of(view);
	int i;

	grab.leader = NULL;
	grab.settling = NULL;
	grab.g = NULL;
	grab.count = 0;
	grab.width = grab.height = 0;
	if (g == NULL || g->filled)
		return;
	grab.g = g;
	grab.leader = view;
	for (i = 0; i < g->count; i++)
		grab.base[i] = g->list[i].cell;
	for (i = 0; i < g->count; i++) {
		struct wm_view *v = g->list[i].view;

		if (v == view || v->minimized || aside(g, v))
			continue;
		grab.views[grab.count] = v;
		grab.dx[grab.count] = v->scene_tree->node.x - view->scene_tree->node.x;
		grab.dy[grab.count] = v->scene_tree->node.y - view->scene_tree->node.y;
		grab.count++;
	}
}

/* the window held is the leader of a group following it */
bool arrange_grabbing(struct wm_view *view)
{
	return view && view == grab.leader && grab.g && grab.count > 0 && view->server->grabbed_view == view &&
	       view->server->grab_mode != CURSOR_PASSTHROUGH;
}

/* one of a group still as it was arranged: moved, the selection carries the group (input.c) */
bool arrange_grouped(struct wm_view *view)
{
	return group_of(view) != NULL;
}

/* the leader moved by dx, dy: the others too (but those the selection already took) */
void arrange_grab_moved(struct wm_view *view, int dx, int dy)
{
	int i;

	if (!arrange_grabbing(view) || grab.g->mode != ARRANGE_CASCADE)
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

bool arrange_grid_grab(struct wm_view *view)
{
	return arrange_grabbing(view) && grab.g->mode != ARRANGE_CASCADE;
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
	struct group *g = grab.g;
	struct wlr_box cells[MAX_ARRANGED], *b, *area = &g->area;
	uint32_t edges = view->server->resize_edges;
	int side = frame_side_width(view), gap = arrange_gap(), at[MAX_ARRANGED], n = 0, me = -1, i;

	for (i = 0; i < g->count; i++) {	/* the places of the windows shown */
		if (g->list[i].view->minimized)
			continue;
		if (g->list[i].view == view)
			me = n;
		at[n] = i;
		cells[n++] = grab.base[i];
	}
	if (me < 0)
		return;
	b = &grab.base[at[me]];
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
		struct arranged *a = &g->list[at[i]];

		if (memcmp(&a->cell, &cells[i], sizeof(cells[i])) == 0 && a->view != view)
			continue;
		a->cell = cells[i];
		put(a->view, &a->cell, area, true);
	}
}

/* let go of a window of the grid: resized, the places as they are; carried, to the place under the pointer */
static void grid_end(struct wm_view *view)
{
	struct group *g = grab.g;
	struct wm_server *s = view->server;
	int me = -1, to = -1, i;

	for (i = 0; i < g->count; i++) {
		struct wlr_box *c = &g->list[i].cell;

		if (g->list[i].view == view)
			me = i;
		if (g->list[i].view->minimized)
			continue;	/* no place of the grid now */
		if (s->cursor->x >= c->x && s->cursor->x < c->x + c->width && s->cursor->y >= c->y &&
		    s->cursor->y < c->y + c->height)
			to = i;
	}
	if (me < 0)
		return;
	if (s->grab_mode == CURSOR_MOVE) {
		if (to >= 0 && to != me) {	/* the two windows change places, the places stay in their order */
			struct arranged t = g->list[me];
			struct wlr_box cm = g->list[me].cell, ct = g->list[to].cell;

			g->list[me] = g->list[to];
			g->list[to] = t;
			g->list[me].cell = cm;
			g->list[to].cell = ct;
			put(g->list[me].view, &cm, &g->area, true);
		}
		put(view, &g->list[to >= 0 && to != me ? to : me].cell, &g->area, true);
	}
	for (i = 0; i < g->count; i++) {
		g->list[i].x = g->list[i].view->scene_tree->node.x;
		g->list[i].y = g->list[i].view->scene_tree->node.y;
	}
}

/* the leader to be at `geo` (its window, in the layout): the others at that size, the same step from it */
void arrange_grab_resized(struct wm_view *view, const struct wlr_box *geo)
{
	struct group *g = grab.g;
	int x = geo->x, y = geo->y - frame_title_height(view), i;
	bool sized = geo->width != grab.width || geo->height != grab.height;

	if (!arrange_grabbing(view))
		return;
	if (g->mode != ARRANGE_CASCADE) {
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

/* the places of the cascade now, the ones ArrangeNextKey and ArrangePrevKey pass on */
static void record_grab(void)
{
	struct group *g = grab.g;
	int i;

	for (i = 0; i < g->count; i++) {
		struct arranged *a = &g->list[i];
		struct wm_view *v = a->view;
		int side = frame_side_width(v);

		if (v->minimized || aside(g, v))
			continue;	/* its place given when it is shown */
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
	struct group *g = grab.g;
	struct wm_view *leader = grab.leader;

	grab.leader = NULL;
	if (leader == NULL || recorded(g, leader) == NULL)
		return;
	if (g->mode != ARRANGE_CASCADE) {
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
	struct group *g = grab.g;
	int i;

	if (view == NULL || g == NULL || (view != grab.leader && view != grab.settling) || grab.count == 0 ||
	    g->mode != ARRANGE_CASCADE)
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

/* a coordinate of the old room at the same proportion of the new one */
static int map_along(int v, int from, int fromlen, int to, int tolen)
{
	return fromlen > 0 ? to + (int)lround((double)(v - from) * tolen / fromlen) : to + (v - from);
}

/* a cascade's places in a new room: moved with its corner, smaller when they no longer fit */
static void refit_cascade(struct wlr_box *cells, int n, const struct wlr_box *from, const struct wlr_box *to)
{
	int i, right = 0, bottom = 0, over;

	for (i = 0; i < n; i++) {
		shift_box(&cells[i], to->x - from->x, to->y - from->y);
		if (cells[i].x + cells[i].width > right)
			right = cells[i].x + cells[i].width;
		if (cells[i].y + cells[i].height > bottom)
			bottom = cells[i].y + cells[i].height;
	}
	over = right - (to->x + to->width);
	for (i = 0; over > 0 && i < n; i++)
		cells[i].width = cells[i].width - over > GRID_MIN ? cells[i].width - over : GRID_MIN;
	over = bottom - (to->y + to->height);
	for (i = 0; over > 0 && i < n; i++)
		cells[i].height = cells[i].height - over > GRID_MIN ? cells[i].height - over : GRID_MIN;
}

bool arrange_group_area(struct wm_view *view, struct wlr_box *area)
{
	struct group *g = holder(view);

	if (g == NULL || g->count < 2 || !group_valid(g) || recorded(g, view) == NULL)
		return false;
	*area = g->area;
	return true;
}

/*
 * The room of the screen changed (the Dock moved to another side or edge, a
 * panel came or went, the gaps): each group still as it was arranged fills
 * the new one as it filled the old. A grid's places at the same proportions
 * (its lines where they were moved to); a cascade with the room's corner,
 * smaller if it no longer fits; filled, each window from its step to the
 * new far corner.
 */
void arrange_area_changed(struct wm_server *s)
{
	int k, i;

	if (busy)
		return;
	for (k = 0; k < ngroups; k++) {
		struct group *g = groups[k];
		struct wlr_box from, to;
		struct wlr_output *output;
		double nx, ny;

		if (g->count < 2 || !group_valid(g))
			continue;
		from = g->area;
		wlr_output_layout_closest_point(s->output_layout, NULL, from.x + from.width / 2.0,
						from.y + from.height / 2.0, &nx, &ny);
		output = wlr_output_layout_output_at(s->output_layout, nx, ny);
		if (output == NULL)
			continue;
		wlr_output_layout_get_box(s->output_layout, output, &to);
		dock_usable_area(s, &to);
		if (memcmp(&from, &to, sizeof(to)) == 0)
			continue;
		if (g->mode == ARRANGE_CASCADE) {
			struct wlr_box cells[MAX_ARRANGED];

			for (i = 0; i < g->count; i++)
				cells[i] = g->filled ? g->steps[i] : g->list[i].cell;
			refit_cascade(cells, g->count, &from, &to);
			if (g->filled) {
				for (i = 0; i < g->count; i++)
					g->steps[i] = cells[i];	/* the places it goes back to */
				g->area = to;
				fill_cells(g, g->steps, cells);
			}
			for (i = 0; i < g->count; i++)
				g->list[i].cell = cells[i];
		} else {
			for (i = 0; i < g->count; i++) {
				struct wlr_box *c = &g->list[i].cell;
				int x2 = map_along(c->x + c->width, from.x, from.width, to.x, to.width);
				int y2 = map_along(c->y + c->height, from.y, from.height, to.y, to.height);

				c->x = map_along(c->x, from.x, from.width, to.x, to.width);
				c->y = map_along(c->y, from.y, from.height, to.y, to.height);
				c->width = x2 - c->x;
				c->height = y2 - c->y;
			}
		}
		g->area = to;
		busy = true;
		for (i = 0; i < g->count; i++) {
			struct arranged *a = &g->list[i];

			if (a->view->minimized || aside(g, a->view))
				continue;	/* its place given when it is shown */
			put(a->view, &a->cell, &g->area, g->mode != ARRANGE_CASCADE || g->filled);
			view_placed(a->view, &a->x, &a->y);
		}
		busy = false;
	}
}
