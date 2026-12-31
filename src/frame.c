/*
 * frame.c -- Window Maker frames around the windows
 *
 * The title bar and the resize bar are drawn by libwings (decoration.c,
 * the same drawing as the client side frames, from the same settings)
 * into CPU buffers that the scene graph shows: a wlr_buffer of our own,
 * ARGB8888 premultiplied as libwings paints. A frame exists when the
 * client accepts server side decorations (xdg-decoration): those that ask
 * for none (no preference) or for ours get one; those that ask to draw
 * their own (client_side: VS Code's title bar, Podman Desktop and other
 * frameless Electron windows, GTK 4 headerbars) or do not speak the
 * protocol get none, so nothing is drawn twice. GTK 3 and 4 speak KDE's
 * older org_kde_kwin_server_decoration instead, where the client picks:
 * ours by default, its own when it says so (Firefox with its tabs in the
 * title bar, GTK headerbars). ServerSideDecorations = YES
 * frames them all the same (their title bars then show inside ours).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <drm_fourcc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDock.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WEffects.h>

/* --- a buffer in memory ----------------------------------------------------- */

struct pixel_buffer {
	struct wlr_buffer base;
	uint32_t *data;
	size_t stride;
};

static void pixbuf_destroy(struct wlr_buffer *buffer)
{
	struct pixel_buffer *pb = wl_container_of(buffer, pb, base);

	wlr_buffer_finish(buffer);
	free(pb->data);
	free(pb);
}

static bool pixbuf_begin(struct wlr_buffer *buffer, uint32_t flags, void **data, uint32_t *format,
			 size_t *stride)
{
	struct pixel_buffer *pb = wl_container_of(buffer, pb, base);

	(void)flags;
	*data = pb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = pb->stride;
	return true;
}

static void pixbuf_end(struct wlr_buffer *buffer)
{
	(void)buffer;
}

static const struct wlr_buffer_impl pixbuf_impl = {
	.destroy = pixbuf_destroy,
	.begin_data_ptr_access = pixbuf_begin,
	.end_data_ptr_access = pixbuf_end,
};

static struct pixel_buffer *pixbuf_create(int width, int height)
{
	struct pixel_buffer *pb = calloc(1, sizeof(*pb));

	if (pb == NULL)
		return NULL;
	pb->stride = (size_t)width * 4;
	pb->data = calloc((size_t)width * (size_t)height, 4);
	if (pb->data == NULL) {
		free(pb);
		return NULL;
	}
	wlr_buffer_init(&pb->base, &pixbuf_impl, width, height);
	return pb;
}

/* --- frames ---------------------------------------------------------------- */

static WMScreen *paintScreen;	/* fonts, colors and settings of libwings */
static struct wm_server *frameServer;	/* its renderer draws the miniatures of the windows */

void frame_init(struct wm_server *server)
{
	/* libwings draws the frames and shows its menus and panels through the
	 * embedded backend: its surfaces are buffers of our scene */
	WMInitializeApplication("Waymaker", NULL, NULL);
	frameServer = server;
	paintScreen = embed_create_screen(server);
}

/* none while fullscreen: the window starts at the top of the monitor */
int frame_title_height(struct wm_view *view)
{
	return view->ssd && !view->fullscreen && !view->attr[ATTR_NO_TITLEBAR] ? WMDecorationTitleHeight(paintScreen) : 0;
}

int frame_resize_height(struct wm_view *view)
{
	return view->ssd && !view->maximized && !view->fullscreen && !view->shaded && !view->attr[ATTR_NO_RESIZEBAR] ?
		frame_bottom_height(view) : 0;
}

/*
 * What closes the frame under the window, shown or not (rolled up): the
 * resize bar; for a window of one size, nothing to resize, a border as
 * its sides are (of their color and width)
 */
int frame_bottom_height(struct wm_view *view)
{
	if (view_fixed_size(view))
		return view->ssd && !view->fullscreen && !view->maximized ? WMDecorationSideWidth(paintScreen) : 0;
	return WMDecorationResizeBarHeight(paintScreen);
}

/* the sides of the frame along the window: none without our frame, nor maximized (the screen's edge) */
int frame_side_width(struct wm_view *view)
{
	return view->ssd && !view->fullscreen && !view->maximized && !view->attr[ATTR_NO_BORDER] ? WMDecorationSideWidth(paintScreen) : 0;
}

/* the bars: as wide as the window and its sides */
static void decoration_of(struct wm_view *view, WMDecoration *d)
{
	memset(d, 0, sizeof(*d));
	d->title = view_title(view) ? view_title(view) : view_app_id(view);
	d->width = (unsigned)(view->frame_width + 2 * frame_side_width(view));
	d->sides = frame_side_width(view) > 0;
	d->focused = view->focused;
	d->maximized = view->maximized;
	d->hover = view->hover_buttons != 0;
	d->hoverButton = view->hover_buttons;
	d->pressed = view->pressed_button;
	d->selected = view->selected;
	if (view->selected && defaults_bool("GroupSelectionColors", false))
		d->group = arrange_group_color(view);	/* each group of arranged windows its own color */
	if (view_fixed_size(view) && !view->maximized)
		d->hidden |= 1u << WMDecoButtonMaximize;	/* one size: nothing to maximize */
	{
		/* the window of the focused dialog (PTitleBack) */
		struct wm_view *v;

		wl_list_for_each(v, &view->server->views, link)
			if (v->focused && view_parent(v) == view)
				d->ownerFocused = True;
	}
}

static void set_buffer(struct wlr_scene_buffer **node, struct wlr_scene_tree *parent, struct pixel_buffer *pb)
{
	if (*node == NULL)
		*node = wlr_scene_buffer_create(parent, &pb->base);
	else
		wlr_scene_buffer_set_buffer(*node, &pb->base);
	wlr_buffer_drop(&pb->base);	/* the scene holds it now */
}

static void to_rgba(RColor c, float rgba[4])
{
	rgba[0] = c.red / 255.0f;
	rgba[1] = c.green / 255.0f;
	rgba[2] = c.blue / 255.0f;
	rgba[3] = 1.0f;
}

static void place_rect(struct wm_view *view, int i, int x, int y, int w, int h, const float rgba[4])
{
	if (w <= 0 || h <= 0) {
		if (view->sides[i])
			wlr_scene_node_set_enabled(&view->sides[i]->node, false);
		return;
	}
	if (view->sides[i] == NULL)
		view->sides[i] = wlr_scene_rect_create(view->scene_tree, w, h, rgba);
	else {
		wlr_scene_rect_set_size(view->sides[i], w, h);
		wlr_scene_rect_set_color(view->sides[i], rgba);
	}
	wlr_scene_node_set_position(&view->sides[i]->node, x, y);
	wlr_scene_node_set_enabled(&view->sides[i]->node, true);
}

/* a selected window's sides, grown inward: over the window's surfaces (raised again whenever they are) */
static void frame_sides_over(struct wm_view *view)
{
	int i;

	for (i = 0; i < 4; i++)
		if (view->sides_over && view->sides[i])
			wlr_scene_node_raise_to_top(&view->sides[i]->node);
}

/*
 * The sides of the frame, `height` pixels from the top of the title bar, the
 * resize bar `rh` of them: one line of the outline's color on each side of
 * the window, between the bars, whose outer columns are of it too. None
 * without our frame, nor maximized (the window is the screen's edge). A
 * selected window's as thick as its bars' outline (WMDecorationSelectedWidth):
 * the line grows inward, over the window's edge, the frame keeping its size.
 * A selected maximized window's outline inside it, along its sides and its
 * bottom (it has no resize bar), under the outline of its title bar.
 */
void frame_sides(struct wm_view *view, int height, int rh)
{
	bool framed = view->ssd && !view->fullscreen && height > 0;
	bool show = framed && !view->maximized && frame_side_width(view) > 0;
	int s = frame_side_width(view), w = view->frame_width, th = frame_title_height(view), sel = WMDecorationSelectedWidth(paintScreen);
	int down = height - th - rh, i;
	int in = 0;
	WMDecoration d;
	float rgba[4];

	if (framed && view->maximized && view->selected && w > 4 * sel && down > 2 * sel) {
		decoration_of(view, &d);
		to_rgba(WMDecorationSideColor(paintScreen, &d), rgba);
		place_rect(view, 0, 0, th, sel, down, rgba);
		place_rect(view, 1, w - sel, th, sel, down, rgba);
		place_rect(view, 2, 0, height - sel, w, sel, rgba);
		view->sides_over = true;
		frame_sides_over(view);
		return;
	}
	for (i = 2; i < 4; i++)
		if (view->sides[i])
			wlr_scene_node_set_enabled(&view->sides[i]->node, false);
	if (!show) {
		view->sides_over = false;
		for (i = 0; i < 2; i++)
			if (view->sides[i])
				wlr_scene_node_set_enabled(&view->sides[i]->node, false);
		return;
	}
	decoration_of(view, &d);
	to_rgba(WMDecorationSideColor(paintScreen, &d), rgba);
	if (view->selected && sel > s && w > 4 * sel)
		in = sel - s;
	place_rect(view, 0, -s, th, s + in, down, rgba);
	place_rect(view, 1, w - in, th, s + in, down, rgba);
	view->sides_over = in > 0;
	frame_sides_over(view);
}

/*
 * A selected window that draws its own frame (or none): the outline of
 * the selection inside the window geometry, over its edges, as thick as
 * a framed window's (WMDecorationSelectedWidth). Not selected, fullscreen
 * or too small for it: none.
 */
static void frame_outline_inside(struct wm_view *view)
{
	const struct wlr_box *geo = view_geometry(view);
	int sel = WMDecorationSelectedWidth(paintScreen), w = geo->width, h = geo->height, i;
	WMDecoration d;
	float rgba[4];

	if (!view->selected || view->fullscreen || view->shaded || sel <= 0 || w <= 4 * sel || h <= 4 * sel) {
		view->sides_over = false;
		for (i = 0; i < 4; i++)
			if (view->sides[i])
				wlr_scene_node_set_enabled(&view->sides[i]->node, false);
		return;
	}
	decoration_of(view, &d);
	to_rgba(WMDecorationSideColor(paintScreen, &d), rgba);
	place_rect(view, 0, 0, 0, sel, h, rgba);
	place_rect(view, 1, w - sel, 0, sel, h, rgba);
	place_rect(view, 2, 0, h - sel, w, sel, rgba);
	place_rect(view, 3, 0, 0, w, sel, rgba);
	view->sides_over = true;
	frame_sides_over(view);
}

/*
 * The shadow of a window in the soft look (WindowShadow): eight pieces
 * around the frame, cut from one picture libwings draws once per depth
 * (WMPaintWindowShadow): four corners, four edges of one pixel the scene
 * stretches. Nothing is drawn per frame or per move: the pieces are placed
 * again when the frame changes, made again only when the look does (the
 * radius, a theme). The focused window's deeper. They take no clicks.
 */
/* WindowShadow: NO, Light (the default), Medium (YES too), Strong: how far and how dark, the
 * focused window's and the others' */
static const struct {
	const char *name;
	int extent[2];	/* unfocused, focused */
	double alpha[2];
} shadowLevels[] = {
	{ "Light", { 7, 12 }, { 0.14, 0.24 } },
	{ "Medium", { 10, 18 }, { 0.20, 0.34 } },
	{ "Strong", { 14, 26 }, { 0.28, 0.48 } },
};

/* the level chosen, -1: none */
static int shadow_level(void)
{
	const char *s = defaults_string("WindowShadow", "Light");
	size_t i;

	for (i = 0; i < sizeof(shadowLevels) / sizeof(shadowLevels[0]); i++)
		if (strcasecmp(s, shadowLevels[i].name) == 0)
			return (int)i;
	return defaults_bool("WindowShadow", true) ? 1 : -1;	/* YES (Medium), NO, as before the levels */
}

static struct {
	struct wlr_buffer *piece[8];	/* top left, top, top right, left, right, bottom left, bottom, bottom right */
	int extent, radius, corner;	/* corner: a corner piece's side (extent + radius) */
	bool made;
} shadowSets[2];
static unsigned shadowGen = 1;

/* the pieces made again from the look of now (a theme, a radius changed) */
void frame_shadow_reset(void)
{
	int s, i;

	for (s = 0; s < 2; s++) {
		for (i = 0; i < 8; i++)
			if (shadowSets[s].piece[i])
				wlr_buffer_drop(shadowSets[s].piece[i]);
		memset(&shadowSets[s], 0, sizeof(shadowSets[s]));
	}
	shadowGen++;
}

static bool shadow_takes_no_input(struct wlr_scene_buffer *buffer, double *sx, double *sy)
{
	(void)buffer;
	(void)sx;
	(void)sy;
	return false;
}

/* WindowShadow (Medium by default): in the soft look only, whatever draws the screen */
static bool shadow_wanted(void)
{
	return WMGetInterfaceStyle(paintScreen) == WISSoft && shadow_level() >= 0;
}

/* the pieces of set s (0 unfocused, 1 focused), made the first time */
static bool shadow_set(int s)
{
	int level = shadow_level(), extent, radius, c, t, i;
	uint32_t *pic;
	/* x, y, width, height of each piece in the picture, in corners (c) and middles (1) */
	int box[8][4];

	if (shadowSets[s].made)
		return shadowSets[s].piece[0] != NULL;
	shadowSets[s].made = true;
	if (level < 0)
		return false;
	extent = shadowLevels[level].extent[s];
	radius = WMInterfaceCornerRadius(paintScreen, WICWindow);
	c = extent + radius;
	t = 2 * c + 1;
	pic = calloc((size_t)t * (size_t)t, 4);
	if (pic == NULL)
		return false;
	WMPaintWindowShadow(pic, t, (size_t)t, extent, radius, shadowLevels[level].alpha[s]);
	{
		int b[8][4] = { { 0, 0, c, c }, { c, 0, 1, c }, { c + 1, 0, c, c }, { 0, c, c, 1 },
				{ c + 1, c, c, 1 }, { 0, c + 1, c, c }, { c, c + 1, 1, c }, { c + 1, c + 1, c, c } };

		memcpy(box, b, sizeof(box));
	}
	for (i = 0; i < 8; i++) {
		struct pixel_buffer *pb = pixbuf_create(box[i][2], box[i][3]);
		int y;

		if (pb == NULL)
			break;
		for (y = 0; y < box[i][3]; y++)
			memcpy(pb->data + (size_t)y * box[i][2], pic + (size_t)(box[i][1] + y) * t + box[i][0],
			       (size_t)box[i][2] * 4);
		shadowSets[s].piece[i] = &pb->base;	/* kept: every window shows it */
	}
	free(pic);
	if (i < 8) {
		while (i-- > 0) {
			wlr_buffer_drop(shadowSets[s].piece[i]);
			shadowSets[s].piece[i] = NULL;
		}
		return false;
	}
	shadowSets[s].extent = extent;
	shadowSets[s].radius = radius;
	shadowSets[s].corner = c;
	return true;
}

/* the shadow around the frame fx, fy, fw x fh (in the frame's tree), or none */
static void frame_shadow(struct wm_view *view, bool shown, int fx, int fy, int fw, int fh)
{
	int s = view->focused ? 1 : 0, i, e, r, c, dy;
	int at[8][4];

	if (!shown || !shadow_wanted() || !shadow_set(s)) {
		if (view->shadow)
			wlr_scene_node_set_enabled(&view->shadow->node, false);
		return;
	}
	if (view->shadow == NULL) {
		view->shadow = wlr_scene_tree_create(view->scene_tree);
		if (view->shadow == NULL)
			return;
	}
	wlr_scene_node_lower_to_bottom(&view->shadow->node);	/* under the bars and the window */
	if (view->shadow_set != s + 1 || view->shadow_gen != shadowGen) {
		for (i = 0; i < 8; i++) {
			if (view->shadow_piece[i] == NULL) {
				view->shadow_piece[i] = wlr_scene_buffer_create(view->shadow, shadowSets[s].piece[i]);
				if (view->shadow_piece[i])
					view->shadow_piece[i]->point_accepts_input = shadow_takes_no_input;
			} else {
				wlr_scene_buffer_set_buffer(view->shadow_piece[i], shadowSets[s].piece[i]);
			}
		}
		view->shadow_set = s + 1;
		view->shadow_gen = shadowGen;
	}
	e = shadowSets[s].extent;
	r = shadowSets[s].radius;
	c = shadowSets[s].corner;
	/* lit from above: a little more under it, the shape shortened from the top (under the frame,
	 * where nothing shows) rather than moved down, so no gap opens under the frame */
	dy = e / 6;
	fy += dy;
	fh -= dy;
	{
		int mw = fw - 2 * r, mh = fh - 2 * r;	/* the stretched middles */
		int a[8][4] = {
			{ fx - e, fy - e, c, c }, { fx + r, fy - e, mw, c }, { fx + fw - r, fy - e, c, c },
			{ fx - e, fy + r, c, mh }, { fx + fw - r, fy + r, c, mh },
			{ fx - e, fy + fh - r, c, c }, { fx + r, fy + fh - r, mw, c },
			{ fx + fw - r, fy + fh - r, c, c },
		};

		memcpy(at, a, sizeof(at));
	}
	for (i = 0; i < 8; i++) {
		struct wlr_scene_buffer *b = view->shadow_piece[i];

		if (b == NULL)
			continue;
		if (at[i][2] <= 0 || at[i][3] <= 0) {
			wlr_scene_node_set_enabled(&b->node, false);
			continue;
		}
		wlr_scene_node_set_enabled(&b->node, true);
		wlr_scene_node_set_position(&b->node, at[i][0], at[i][1]);
		wlr_scene_buffer_set_dest_size(b, at[i][2], at[i][3]);
	}
	wlr_scene_node_set_enabled(&view->shadow->node, true);
}

/* (re)draws the frame and places the parts around the window geometry */
static void frame_layout(struct wm_view *view)
{
	struct wlr_box *geo = view_geometry(view);
	int th = frame_title_height(view), rh = frame_resize_height(view);
	WMDecoration d;

	/* the client's window geometry just under the title bar (the scene tree of
	 * the xdg surface already puts its surface at minus the geometry offset:
	 * the shadows of client side decorations stay outside) */
	wlr_scene_node_set_position(&view->content->node, 0, th);
	/* the shadow first: placed again even when nothing is to be painted */
	frame_shadow(view, view->ssd && !view->fullscreen && !view->maximized && geo->width > 0,
		     -frame_side_width(view), 0, geo->width + 2 * frame_side_width(view),
		     th + (view->shaded ? 0 : geo->height) + rh);
	if (!view->ssd || view->fullscreen) {
		frame_outline_inside(view);
		if (view->title)
			wlr_scene_node_set_enabled(&view->title->node, false);
		if (view->resizebar)
			wlr_scene_node_set_enabled(&view->resizebar->node, false);
		return;
	}
	view->frame_width = geo->width > 0 ? geo->width : 1;
	frame_sides(view, th + (view->shaded ? 0 : geo->height) + rh, rh);
	decoration_of(view, &d);
	if (view->painted.valid && view->painted.width == view->frame_width && view->painted.focused == view->focused &&
	    view->painted.maximized == view->maximized && view->title &&
	    view->title->node.x == -frame_side_width(view) && view->painted.hover == view->hover_buttons &&
	    view->painted.pressed == view->pressed_button && view->painted.selected == view->selected &&
	    view->painted.group == d.group &&
	    view->painted.fixed == view_fixed_size(view) && view->title &&
	    strcmp(view->painted.title ? view->painted.title : "", d.title ? d.title : "") == 0) {
		/* nothing to repaint: only the resize bar follows the height */
		if (view->resizebar && rh > 0) {
			wlr_scene_node_set_position(&view->resizebar->node, -frame_side_width(view), th + geo->height);
			wlr_scene_node_set_enabled(&view->resizebar->node, true);
			return;
		}
		if (rh == 0) {
			if (view->resizebar)
				wlr_scene_node_set_enabled(&view->resizebar->node, false);
			return;
		}
	}
	view->painted.valid = true;
	view->painted.width = view->frame_width;
	view->painted.focused = view->focused;
	view->painted.maximized = view->maximized;
	view->painted.hover = view->hover_buttons;
	view->painted.pressed = view->pressed_button;
	view->painted.selected = view->selected;
	view->painted.group = d.group;
	view->painted.fixed = view_fixed_size(view);
	free(view->painted.title);
	view->painted.title = d.title ? strdup(d.title) : NULL;
	{
		struct pixel_buffer *pb = th > 0 ? pixbuf_create((int)d.width, th) : NULL;

		if (th == 0 && view->title)	/* NoTitlebar */
			wlr_scene_node_set_enabled(&view->title->node, false);

		if (pb) {
			WMPaintDecorationTitle(paintScreen, &d, pb->data, d.width, 1.0);
			set_buffer(&view->title, view->scene_tree, pb);
			wlr_scene_node_set_position(&view->title->node, -frame_side_width(view), 0);
			wlr_scene_node_set_enabled(&view->title->node, true);
		}
	}
	if (rh > 0) {
		struct pixel_buffer *pb = pixbuf_create((int)d.width, rh);

		if (pb && view_fixed_size(view)) {
			/* one size: a border under it, as its sides */
			RColor c = WMDecorationSideColor(paintScreen, &d);
			uint32_t px = 0xff000000u | (uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue;
			int i;

			for (i = 0; i < (int)d.width * rh; i++)
				pb->data[i] = px;
		} else if (pb) {
			WMPaintDecorationResizeBar(paintScreen, &d, pb->data, d.width, 1.0);
		}
		if (pb) {
			set_buffer(&view->resizebar, view->scene_tree, pb);
			wlr_scene_node_set_position(&view->resizebar->node, -frame_side_width(view), th + geo->height);
			wlr_scene_node_set_enabled(&view->resizebar->node, true);
		}
	} else if (view->resizebar) {
		wlr_scene_node_set_enabled(&view->resizebar->node, false);
	}
	/* the client's popups (menus, lists) open over the title and resize bars, not under them */
	wlr_scene_node_raise_to_top(&view->content->node);
	frame_sides_over(view);	/* the title changed (a spinner in it): the selected sides not hidden under the window */
}

/* (re)draws the frame; a window rolling up or down keeps its place of the animation */
void frame_update(struct wm_view *view)
{
	frame_layout(view);
	view_shade_frame(view);
}

/* the part of the frame under a point of the layout (WMDecoArea*) */
int frame_area_at(struct wm_view *view, double lx, double ly)
{
	double x = lx - view->scene_tree->node.x, y = ly - view->scene_tree->node.y;
	int th = frame_title_height(view), rh = frame_resize_height(view);
	int h = view_geometry(view)->height;
	WMDecoration d;

	decoration_of(view, &d);
	x += frame_side_width(view);	/* the bars stand out of the window by the sides */
	if (!view->ssd || view->fullscreen || x < 0 || x >= d.width)
		return WMDecoAreaContent;
	if (y >= 0 && y < th)
		return WMDecorationTitleArea(paintScreen, &d, x, y);
	if (rh > 0 && y >= th + h && y < th + h + rh)
		return view_fixed_size(view) ? WMDecoAreaContent : WMDecorationResizeBarArea(paintScreen, &d, x);	/* a border: nothing to grab */
	return WMDecoAreaContent;
}

bool frame_repaints_on_hover(void)
{
	return WMDecorationRepaintsOnHover(paintScreen);
}

/* --- xdg-decoration: ours unless the client draws its own ------------------------ */

static void kde_attach(struct wm_view *view, struct wlr_server_decoration *deco);

/* the mode the client gets: its own when it asks for it, else ours */
void frame_apply_decoration_mode(struct wm_view *view)
{
	bool own;

	if (view->toplevel == NULL || !view->toplevel->base->initialized)
		return;	/* an X11 window's frame is as its _MOTIF_WM_HINTS say (xwayland.c) */
	if (view->decoration == NULL && view->kde_decoration == NULL && view->server->kde_decorations) {
		/* KDE's decoration may have come before the toplevel role */
		struct wlr_server_decoration *deco;

		wl_list_for_each(deco, &view->server->kde_decorations->decorations, link) {
			if (deco->surface == view_surface(view)) {
				kde_attach(view, deco);
				break;
			}
		}
	}
	if (view->decoration) {
		own = view->decoration->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE &&
			!defaults_bool("ServerSideDecorations", false);
		wlr_xdg_toplevel_decoration_v1_set_mode(view->decoration, own ? WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE :
							 WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	} else if (view->kde_decoration) {
		/* the client picks the mode in this protocol: it can not be refused */
		own = view->kde_decoration->mode != WLR_SERVER_DECORATION_MANAGER_MODE_SERVER &&
			!defaults_bool("ServerSideDecorations", false);
	} else {
		return;
	}
	if (attributes_bare(view))	/* WMWindowAttributes: no frame (a program's splash) */
		own = true;
	if (view->ssd != !own) {
		view->ssd = !own;
		if (view->scene_tree)
			frame_update(view);
		if (view->maximized && view->mapped)
			view_arrange_maximized(view->server);	/* the title bar's height in or out */
	}
}

static void deco_request_mode(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, deco_request_mode);

	(void)data;
	frame_apply_decoration_mode(view);
}

static void deco_destroy(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, deco_destroy);

	(void)data;
	wl_list_remove(&view->deco_request_mode.link);
	wl_list_remove(&view->deco_destroy.link);
	view->decoration = NULL;
	if (view->kde_decoration) {
		frame_apply_decoration_mode(view);
		return;
	}
	view->ssd = false;
	if (view->scene_tree)
		frame_update(view);
}

static void new_toplevel_decoration(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	struct wm_view *view = view_from_toplevel(deco->toplevel);

	(void)listener;
	if (view == NULL)
		return;
	view->decoration = deco;
	view->ssd = true;
	view->deco_request_mode.notify = deco_request_mode;
	wl_signal_add(&deco->events.request_mode, &view->deco_request_mode);
	view->deco_destroy.notify = deco_destroy;
	wl_signal_add(&deco->events.destroy, &view->deco_destroy);
	frame_apply_decoration_mode(view);
}

/* its attributes changed (the window menu's Options): the frame as they and the program say */
void view_frame_changed(struct wm_view *view)
{
	if (view->xsurface) {
		if (view->x.unmanaged)
			return;
		view->ssd = xwayland_wants_frame(view);
	} else {
		frame_apply_decoration_mode(view);
	}
	view->painted.valid = false;
	if (view->scene_tree)
		frame_update(view);
	if (view->maximized && view->mapped)
		view_rearrange(view);	/* the bars' height in or out */
	if (view->xsurface && view->mapped)
		xwayland_configure(view);
}

/* --- org_kde_kwin_server_decoration: what GTK 3 and 4 speak ------------------- */

static void kde_deco_mode(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, kde_deco_mode);

	(void)data;
	frame_apply_decoration_mode(view);
}

static void kde_detach(struct wm_view *view)
{
	wl_list_remove(&view->kde_deco_mode.link);
	wl_list_remove(&view->kde_deco_destroy.link);
	view->kde_decoration = NULL;
}

static void kde_deco_destroy(struct wl_listener *listener, void *data)
{
	struct wm_view *view = wl_container_of(listener, view, kde_deco_destroy);

	(void)data;
	kde_detach(view);
	if (view->decoration == NULL && view->ssd) {
		view->ssd = false;
		if (view->scene_tree)
			frame_update(view);
	}
}

static void kde_attach(struct wm_view *view, struct wlr_server_decoration *deco)
{
	view->kde_decoration = deco;
	view->kde_deco_mode.notify = kde_deco_mode;
	wl_signal_add(&deco->events.mode, &view->kde_deco_mode);
	view->kde_deco_destroy.notify = kde_deco_destroy;
	wl_signal_add(&deco->events.destroy, &view->kde_deco_destroy);
}

void frame_forget_decorations(struct wm_view *view)
{
	if (view->decoration) {
		wl_list_remove(&view->deco_request_mode.link);
		wl_list_remove(&view->deco_destroy.link);
		view->decoration = NULL;
	}
	if (view->kde_decoration)
		kde_detach(view);
}

static void new_kde_decoration(struct wl_listener *listener, void *data)
{
	struct wlr_server_decoration *deco = data;
	struct wlr_xdg_toplevel *toplevel = wlr_xdg_toplevel_try_from_wlr_surface(deco->surface);
	struct wm_view *view = toplevel ? view_from_toplevel(toplevel) : NULL;

	(void)listener;
	/* no view yet: its initial commit finds the decoration */
	if (view == NULL || view->kde_decoration)
		return;
	kde_attach(view, deco);
	frame_apply_decoration_mode(view);
}

void frame_decoration_init(struct wm_server *server)
{
	struct wlr_xdg_decoration_manager_v1 *mgr = wlr_xdg_decoration_manager_v1_create(server->display);

	server->new_decoration.notify = new_toplevel_decoration;
	wl_signal_add(&mgr->events.new_toplevel_decoration, &server->new_decoration);

	server->kde_decorations = wlr_server_decoration_manager_create(server->display);
	wlr_server_decoration_manager_set_default_mode(server->kde_decorations, WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	server->new_kde_decoration.notify = new_kde_decoration;
	wl_signal_add(&server->kde_decorations->events.new_decoration, &server->new_kde_decoration);
}

/* --- screenshots (tests) ------------------------------------------------------ */

bool frame_save_png(const void *data, int width, int height, size_t stride, uint32_t format, const char *path)
{
	RImage *img = RCreateImage((unsigned)width, (unsigned)height, 0);
	bool swap = format == DRM_FORMAT_XBGR8888 || format == DRM_FORMAT_ABGR8888;
	int x, y;
	bool ok;

	if (img == NULL)
		return false;
	for (y = 0; y < height; y++) {
		const uint32_t *row = (const uint32_t *)(const void *)((const unsigned char *)data + (size_t)y * stride);

		for (x = 0; x < width; x++) {
			uint32_t p = row[x];
			unsigned char *o = img->data + 3 * ((size_t)y * (size_t)width + (size_t)x);

			o[0] = (unsigned char)(swap ? p : p >> 16);
			o[1] = (unsigned char)(p >> 8);
			o[2] = (unsigned char)(swap ? p >> 16 : p);
		}
	}
	ok = RSaveImage(img, path, "PNG") != 0;
	RReleaseImage(img);
	return ok;
}

/* --- the icons the programs give their windows (xdg-toplevel-icon-v1) -------- */

/*
 * By app_id: a name of the icon theme, or a picture (the largest the
 * program gave); used where the app_id has no .desktop file, whose icon
 * comes first
 */
#define CLIENT_ICONS 64
static struct {
	char *app_id, *name;
	RImage *image;
} clientIcons[CLIENT_ICONS];

/*
 * A picture of a buffer of 32 bits a pixel (ARGB or XRGB, premultiplied as
 * Wayland's are), as straight RGBA: new, NULL for another format
 */
RImage *frame_image_from_pixels(const void *data, int width, int height, size_t stride, uint32_t format)
{
	bool alpha = format == DRM_FORMAT_ARGB8888 || format == DRM_FORMAT_ABGR8888;
	bool swap = format == DRM_FORMAT_XBGR8888 || format == DRM_FORMAT_ABGR8888;
	RImage *img;
	int x, y;

	if (!alpha && format != DRM_FORMAT_XRGB8888 && format != DRM_FORMAT_XBGR8888)
		return NULL;
	if ((img = RCreateImage((unsigned)width, (unsigned)height, 1)) == NULL)
		return NULL;
	for (y = 0; y < height; y++) {
		const uint32_t *row = (const uint32_t *)(const void *)((const unsigned char *)data + (size_t)y * stride);

		for (x = 0; x < width; x++) {
			uint32_t p = row[x];
			unsigned a = alpha ? p >> 24 : 255, c[3], k;
			unsigned char *o = img->data + 4 * ((size_t)y * (size_t)width + (size_t)x);

			c[0] = (swap ? p : p >> 16) & 0xff;
			c[1] = (p >> 8) & 0xff;
			c[2] = (swap ? p >> 16 : p) & 0xff;
			for (k = 0; k < 3; k++)
				o[k] = (unsigned char)(a ? (c[k] * 255 + a / 2) / a > 255 ? 255 : (c[k] * 255 + a / 2) / a : 0);
			o[3] = (unsigned char)a;
		}
	}
	return img;
}

void frame_set_client_icon(const char *app_id, const char *name, RImage *image)
{
	int i, slot = -1;

	if (app_id == NULL || *app_id == 0) {
		if (image)
			RReleaseImage(image);
		return;
	}
	for (i = 0; i < CLIENT_ICONS; i++) {
		if (clientIcons[i].app_id && strcmp(clientIcons[i].app_id, app_id) == 0) {
			slot = i;
			break;
		}
		if (clientIcons[i].app_id == NULL && slot < 0)
			slot = i;
	}
	if (slot < 0) {
		if (image)
			RReleaseImage(image);
		return;
	}
	free(clientIcons[slot].app_id);
	free(clientIcons[slot].name);
	if (clientIcons[slot].image)
		RReleaseImage(clientIcons[slot].image);
	clientIcons[slot].app_id = NULL;
	clientIcons[slot].name = NULL;
	clientIcons[slot].image = NULL;
	if (name == NULL && image == NULL)
		return;	/* taken away */
	clientIcons[slot].app_id = strdup(app_id);
	clientIcons[slot].name = name ? strdup(name) : NULL;
	clientIcons[slot].image = image;
}

/* the icon a program gave the windows of app_id, at size: new, NULL when none */
WMPixmap *frame_client_icon(const char *app_id, int size)
{
	RImage *img, *scaled;
	WMPixmap *pix = NULL;
	int i, w, h;

	for (i = 0; app_id && i < CLIENT_ICONS; i++)
		if (clientIcons[i].app_id && strcmp(clientIcons[i].app_id, app_id) == 0)
			break;
	if (app_id == NULL || i == CLIENT_ICONS)
		return NULL;
	if (clientIcons[i].name)
		pix = WMCreatePixmapFromIconName(paintScreen, clientIcons[i].name, size);
	if (pix || (img = clientIcons[i].image) == NULL)
		return pix;
	/* fitted in size x size, its proportions kept */
	w = h = size;
	if (img->width > img->height)
		h = img->height * size / img->width;
	else
		w = img->width * size / img->height;
	scaled = RSmoothScaleImage(img, (unsigned)(w > 0 ? w : 1), (unsigned)(h > 0 ? h : 1));
	if (scaled) {
		pix = WMCreatePixmapFromRImage(paintScreen, scaled, 0);
		WMSetPixmapOutlined(pix, True);
		RReleaseImage(scaled);
	}
	return pix;
}

/* the icon of the windows of app_id: its .desktop file's, else the one the program gave, else the theme's */
static WMPixmap *window_icon(const char *app_id, int size)
{
	WMDesktopEntry *entry = app_id && *app_id ? WMFindApplication(app_id) : NULL;
	WMPixmap *pix = entry ? WMCreatePixmapForApplication(paintScreen, entry, size) : NULL;

	if (pix == NULL)
		pix = frame_client_icon(app_id, size);
	if (pix == NULL)
		pix = WMCreatePixmapForAppId(paintScreen, app_id, size);
	return pix;
}

/* --- the switch panel (Alt+Tab) ---------------------------------------------- */

#define SWITCH_ICON 64
#define SWITCH_CELL 92
#define SWITCH_PAD 18
#define SWITCH_TITLE 40
#define SWITCH_MAX_COLUMNS 10
#define ICON_CACHE 64

static struct {
	char *key;
	WMPixmap *pixmap;
} iconCache[ICON_CACHE];

/* the icon of an application: its .desktop file (by app_id), the theme by
 * the app_id itself, a generic application icon */
static WMPixmap *app_icon(const char *app_id)
{
	const char *key = app_id ? app_id : "";
	WMPixmap *pix = NULL;
	int i;

	for (i = 0; i < ICON_CACHE && iconCache[i].key; i++)
		if (strcmp(iconCache[i].key, key) == 0)
			return iconCache[i].pixmap;
	pix = window_icon(app_id, SWITCH_ICON);
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(paintScreen, "application-x-executable", SWITCH_ICON);
	if (i < ICON_CACHE) {
		iconCache[i].key = strdup(key);
		iconCache[i].pixmap = pix;
	}
	return pix;
}

static WMColor *rgba(int r, int g, int b, int a)
{
	return WMCreateRGBAColor(paintScreen, (unsigned short)(r * 257), (unsigned short)(g * 257),
				 (unsigned short)(b * 257), (unsigned short)(a * 257), True);
}

/*
 * A font of the preferences (WPrefs, Font Preferences): the value of key,
 * or the bold system font of size when it is unset, empty or unknown.
 */
static WMFont *frame_defaults_font(const char *key, int size)
{
	const char *name = defaults_string(key, NULL);
	WMFont *font = name && *name ? WMCreateFont(paintScreen, name) : NULL;

	return font ? font : WMBoldSystemFontOfSize(paintScreen, size);
}

/*
 * The panel of Alt+Tab: one cell per window with the icon of its
 * application (dimmed when miniaturized), the selected one highlighted,
 * and its title under the row.
 */
struct wlr_buffer *frame_switcher_buffer(struct wm_view **views, int count, int selected, int max_width,
					 int *width, int *height)
{
	int columns = count < SWITCH_MAX_COLUMNS ? count : SWITCH_MAX_COLUMNS, rows, w, h, i;
	int titleH;
	struct pixel_buffer *pb;
	WMPainter *p;
	WMColor *back, *border, *highlight, *white;
	WMFont *font;

	while (columns > 1 && columns * SWITCH_CELL + 2 * SWITCH_PAD > max_width)
		columns--;
	if (columns < 1)
		columns = 1;
	rows = (count + columns - 1) / columns;
	w = columns * SWITCH_CELL + 2 * SWITCH_PAD;
	if (w < 360)
		w = 360;
	/* the title row as tall as its font asks */
	font = frame_defaults_font("SwitchPanelFont", 15);
	titleH = WMAX(SWITCH_TITLE, (int)WMFontHeight(font) + 16);
	h = rows * SWITCH_CELL + 2 * SWITCH_PAD + titleH;
	pb = pixbuf_create(w, h);
	if (pb == NULL) {
		WMReleaseFont(font);
		return NULL;
	}
	p = WMCreateImagePainter(paintScreen, pb->data, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	back = rgba(34, 34, 40, 232);
	border = rgba(140, 140, 150, 255);
	highlight = rgba(255, 255, 255, 52);
	white = rgba(255, 255, 255, 255);

	WMPaintFillRect(p, back, 0, 0, (unsigned)w, (unsigned)h);
	WMPaintRect(p, border, 0, 0, (unsigned)w, (unsigned)h);
	{
		/* the cells centered in the panel */
		int x0 = (w - columns * SWITCH_CELL) / 2;

		for (i = 0; i < count; i++) {
			int cx = x0 + (i % columns) * SWITCH_CELL, cy = SWITCH_PAD + (i / columns) * SWITCH_CELL;
			WMPixmap *icon = app_icon(view_app_id(views[i]));

			if (i == selected) {
				/* its outline white; a window of a group of its group's color, as its frame */
				int group = views[i]->selected && defaults_bool("GroupSelectionColors", false) ?
					arrange_group_color(views[i]) : 0;
				WMColor *outline = group > 0 ? WMDecorationGroupColor(paintScreen, group) : white;

				WMPaintFillRect(p, highlight, cx + 2, cy + 2, SWITCH_CELL - 4, SWITCH_CELL - 4);
				WMPaintRect(p, outline, cx + 2, cy + 2, SWITCH_CELL - 4, SWITCH_CELL - 4);
			}
			if (icon) {
				WMSize s = WMGetPixmapSize(icon);

				WMPainterSetOpacity(p, views[i]->minimized ? 0.45f : 1.0f);
				WMPaintPixmap(p, icon, cx + (SWITCH_CELL - (int)s.width) / 2,
					      cy + (SWITCH_CELL - (int)s.height) / 2);
				WMPainterSetOpacity(p, 1.0f);
			}
		}
	}
	if (selected >= 0 && selected < count) {
		const char *title = view_title(views[selected]) ? view_title(views[selected]) :
			view_app_id(views[selected]) ? view_app_id(views[selected]) : "";
		int room = w - 2 * SWITCH_PAD, len = (int)strlen(title), tw, ty;
		char *shown = NULL;

		/* a title too long ends with an ellipsis */
		if (WMWidthOfString(font, title, len) > room) {
			int ew = WMWidthOfString(font, "\xe2\x80\xa6", 3);

			while (len > 0 && WMWidthOfString(font, title, len) + ew > room)
				len -= WMAX(1, wutf8_prev(title, (size_t)len));
			shown = wstrprintf("%.*s\xe2\x80\xa6", len, title);
			title = shown;
		}
		tw = WMWidthOfString(font, title, (int)strlen(title));

		ty = h - SWITCH_PAD / 2 - titleH + (titleH - (int)WMFontHeight(font)) / 2;
		WMPainterPushClip(p, SWITCH_PAD, ty, (unsigned)(w - 2 * SWITCH_PAD), (unsigned)titleH);
		WMPaintString(p, font, white, tw < w - 2 * SWITCH_PAD ? (w - tw) / 2 : SWITCH_PAD, ty, title, -1);
		WMPainterPopClip(p);
		wfree(shown);
	}
	WMReleaseFont(font);
	WMReleaseColor(back);
	WMReleaseColor(border);
	WMReleaseColor(highlight);
	WMReleaseColor(white);
	WMDestroyPainter(p);
	*width = w;
	*height = h;
	return &pb->base;
}

/*
 * The contents of a window as an image of w x h: its surface and its
 * subsurfaces (a program may draw what it shows in one of them), drawn by
 * the renderer at that size into a buffer of ours (its window geometry
 * only, over white where they are translucent) and read back. NULL when
 * it has nothing drawn yet or the renderer cannot read the buffer back.
 */
struct preview_draw {
	struct wlr_render_pass *pass;
	struct wlr_box src;	/* the window geometry, in the root surface's coordinates */
	double sx, sy;	/* its scale into the buffer */
};

static void preview_surface(struct wlr_surface *surface, int x, int y, void *data)
{
	struct preview_draw *d = data;
	struct wlr_texture *texture = wlr_surface_get_texture(surface);
	struct wlr_fbox source;
	struct wlr_box dst;

	if (texture == NULL || surface->current.width <= 0 || surface->current.height <= 0)
		return;
	wlr_surface_get_buffer_source_box(surface, &source);
	dst.x = (int)lround((x - d->src.x) * d->sx);
	dst.y = (int)lround((y - d->src.y) * d->sy);
	dst.width = (int)lround((x - d->src.x + surface->current.width) * d->sx) - dst.x;
	dst.height = (int)lround((y - d->src.y + surface->current.height) * d->sy) - dst.y;
	if (dst.width <= 0 || dst.height <= 0)
		return;
	wlr_render_pass_add_texture(d->pass, &(struct wlr_render_texture_options){
		.texture = texture,
		.src_box = source,
		.dst_box = dst,
		.transform = surface->current.transform,
		.filter_mode = WLR_SCALE_FILTER_BILINEAR,
	});
}

/* the pixels of a buffer the renderer drew, as an opaque image */
static RImage *buffer_image(struct wlr_renderer *renderer, struct wlr_buffer *buffer, int w, int h)
{
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, buffer);
	uint32_t format, *pixels;
	RImage *img = NULL;
	bool bgr;
	int x, y;

	if (texture == NULL)
		return NULL;
	/* the format the renderer reads fastest, if it is one of the 32-bit ones */
	format = wlr_texture_preferred_read_format(texture);
	if (format != DRM_FORMAT_ARGB8888 && format != DRM_FORMAT_XRGB8888 && format != DRM_FORMAT_ABGR8888 &&
	    format != DRM_FORMAT_XBGR8888)
		format = DRM_FORMAT_ARGB8888;
	pixels = malloc((size_t)w * (size_t)h * 4);
	if (pixels) {
		struct wlr_texture_read_pixels_options options = {
			.data = pixels, .format = format, .stride = (uint32_t)w * 4,
			.src_box = { 0, 0, w, h },
		};

		if (wlr_texture_read_pixels(texture, &options))
			img = RCreateImage((unsigned)w, (unsigned)h, 0);
	}
	bgr = format == DRM_FORMAT_ABGR8888 || format == DRM_FORMAT_XBGR8888;
	if (img) {
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++) {
				uint32_t p = pixels[(size_t)y * (size_t)w + (size_t)x];
				unsigned char *d = img->data + ((size_t)y * (size_t)w + (size_t)x) * 3;
				unsigned char r = (p >> 16) & 0xff, g = (p >> 8) & 0xff, b = p & 0xff;

				d[0] = bgr ? b : r;
				d[1] = g;
				d[2] = bgr ? r : b;
			}
	}
	free(pixels);
	wlr_texture_destroy(texture);
	return img;
}

/*
 * A format the renderer draws into: the one of a monitor's buffers (with
 * the modifiers chosen for it), else 32-bit pixels with the buffer's own
 * layout.
 */
static const struct wlr_drm_format *preview_format(void)
{
	static uint64_t implicit[] = { DRM_FORMAT_MOD_INVALID };
	static const struct wlr_drm_format fallback = {
		.format = DRM_FORMAT_ARGB8888, .len = 1, .capacity = 1, .modifiers = implicit,
	};
	struct wm_output *o;

	wl_list_for_each(o, &frameServer->outputs, link)
		if (o->wlr_output->enabled && o->wlr_output->swapchain && o->wlr_output->swapchain->allocator)
			return &o->wlr_output->swapchain->format;
	return &fallback;
}

static RImage *surface_preview(struct wlr_surface *surface, const struct wlr_box *src, int w, int h)
{
	struct wlr_renderer *renderer = frameServer ? frameServer->renderer : NULL;
	struct wlr_allocator *allocator = frameServer ? frameServer->allocator : NULL;
	const struct wlr_drm_format *format;
	struct preview_draw d;
	struct wlr_buffer *buffer;
	RImage *img, *scaled;
	int bw, bh;

	if (surface == NULL || renderer == NULL || allocator == NULL || w < 2 || h < 2 ||
	    wlr_surface_get_texture(surface) == NULL)
		return NULL;
	d.src = *src;
	if (d.src.width <= 0 || d.src.height <= 0)
		d.src = (struct wlr_box){ 0, 0, surface->current.width, surface->current.height };
	if (d.src.width <= 0 || d.src.height <= 0)
		return NULL;
	/* drawn at twice the size asked (not past the window's), then scaled down smoothly */
	bw = WMIN(2 * w, WMAX(w, d.src.width));
	bh = WMIN(2 * h, WMAX(h, d.src.height));
	format = preview_format();
	if (format == NULL || (buffer = wlr_allocator_create_buffer(allocator, bw, bh, format)) == NULL)
		return NULL;
	d.pass = wlr_renderer_begin_buffer_pass(renderer, buffer, NULL);
	if (d.pass == NULL) {
		wlr_buffer_drop(buffer);
		return NULL;
	}
	d.sx = (double)bw / d.src.width;
	d.sy = (double)bh / d.src.height;
	wlr_render_pass_add_rect(d.pass, &(struct wlr_render_rect_options){
		.box = { 0, 0, bw, bh },
		.color = { 1, 1, 1, 1 },
		.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
	});
	wlr_surface_for_each_surface(surface, preview_surface, &d);
	img = wlr_render_pass_submit(d.pass) ? buffer_image(renderer, buffer, bw, bh) : NULL;
	wlr_buffer_drop(buffer);
	if (img == NULL || (bw == w && bh == h))
		return img;
	scaled = RSmoothScaleImage(img, (unsigned)w, (unsigned)h);
	RReleaseImage(img);
	return scaled;
}

/*
 * Where the cells of the workspace map go: as many columns as max_width
 * holds, each a miniature of the output cw wide with the name under it.
 */
struct map_layout {
	int cw, ch, pad, name_h, columns, rows;
};

static void map_layout(int count, int out_w, int out_h, int max_width, WMFont *font, struct map_layout *l)
{
	/*
	 * About the area of a 180 x 112 cell whatever the shape of what it
	 * shows: one screen, or several side by side (or stacked).
	 */
	double aspect = out_w > 0 && out_h > 0 ? (double)out_w / out_h : 180.0 / 112.0;

	l->pad = 14;
	l->cw = (int)(sqrt(180.0 * 112.0 * aspect) + 0.5);
	if (l->cw > max_width - 2 * l->pad)
		l->cw = max_width - 2 * l->pad;
	if (l->cw < 60)
		l->cw = 60;
	l->ch = (int)(l->cw / aspect + 0.5);
	if (l->ch < 24)
		l->ch = 24;
	l->name_h = WMAX(22, (int)WMFontHeight(font) + 6);
	l->columns = count > 0 ? count : 1;
	while (l->columns > 1 && l->columns * (l->cw + l->pad) + l->pad > max_width)
		l->columns--;
	l->rows = (count + l->columns - 1) / l->columns;
}

/*
 * The workspace map (Window Maker's wsmap.c): a cell per workspace, a
 * miniature of every screen (screens: where each one is in the out_w x
 * out_h area they span, the gaps between them left dark) with its windows as framed rectangles (the
 * focused one dark, as its title bar), the name below; the current one
 * marked, the chosen one lit.
 */
struct wlr_buffer *frame_workspace_map_buffer(const struct wm_map_cell *cells, int count, int selected,
					      const struct wlr_box *screens, int nscreens,
					      int out_w, int out_h, int max_width, int *width, int *height)
{
	struct map_layout l;
	int cw, ch, columns, rows, w, h, i, j, pad, name_h;
	struct pixel_buffer *pb;
	WMPainter *p;
	WMColor *back, *desk, *gap, *border, *white, *win, *title, *focus, *lit;
	WMFont *font;

	/* the names as tall as their font asks */
	font = frame_defaults_font("WorkspaceMapFont", 13);
	map_layout(count, out_w, out_h, max_width, font, &l);
	cw = l.cw;
	ch = l.ch;
	pad = l.pad;
	name_h = l.name_h;
	columns = l.columns;
	rows = l.rows;
	w = columns * (cw + pad) + pad;
	h = rows * (ch + name_h + pad) + pad;
	pb = pixbuf_create(w, h);
	if (pb == NULL) {
		WMReleaseFont(font);
		return NULL;
	}
	p = WMCreateImagePainter(paintScreen, pb->data, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	back = rgba(34, 34, 40, 232);
	desk = rgba(0x50, 0x50, 0x75, 255);	/* WorkspaceBack */
	gap = rgba(20, 20, 26, 255);	/* no screen there */
	border = rgba(140, 140, 150, 255);
	white = rgba(255, 255, 255, 255);
	win = rgba(200, 200, 200, 255);
	title = rgba(170, 170, 170, 255);
	focus = rgba(0, 0, 0, 255);
	lit = rgba(255, 255, 255, 70);
	WMPaintFillRect(p, back, 0, 0, (unsigned)w, (unsigned)h);
	WMPaintRect(p, border, 0, 0, (unsigned)w, (unsigned)h);
	for (i = 0; i < count; i++) {
		int x = pad + (i % columns) * (cw + pad), y = pad + (i / columns) * (ch + name_h + pad);
		int tw = WMWidthOfString(font, cells[i].name, -1);

		if (i == selected)
			WMPaintFillRect(p, lit, x - 6, y - 6, (unsigned)(cw + 12), (unsigned)(ch + name_h + 10));
		WMPaintFillRect(p, gap, x, y, (unsigned)cw, (unsigned)ch);
		for (j = 0; j < nscreens; j++) {
			int sx = x + screens[j].x * cw / (out_w > 0 ? out_w : 1);
			int sy = y + screens[j].y * ch / (out_h > 0 ? out_h : 1);
			int sw = x + (screens[j].x + screens[j].width) * cw / (out_w > 0 ? out_w : 1) - sx;
			int sh = y + (screens[j].y + screens[j].height) * ch / (out_h > 0 ? out_h : 1) - sy;

			WMPaintFillRect(p, desk, sx, sy, (unsigned)sw, (unsigned)sh);
			if (nscreens > 1)
				WMPaintRect(p, gap, sx, sy, (unsigned)sw, (unsigned)sh);
		}
		WMPainterPushClip(p, x, y, (unsigned)cw, (unsigned)ch);
		for (j = 0; j < cells[i].nrects; j++) {
			const struct wlr_box *r = &cells[i].rects[j];
			int rx = x + r->x * cw / (out_w > 0 ? out_w : 1), ry = y + r->y * ch / (out_h > 0 ? out_h : 1);
			int rw = r->width * cw / (out_w > 0 ? out_w : 1), rh = r->height * ch / (out_h > 0 ? out_h : 1);

			if (rw < 4)
				rw = 4;
			if (rh < 4)
				rh = 4;
			WMPaintFillRect(p, win, rx, ry, (unsigned)rw, (unsigned)rh);
			{
				/* what the window shows, under its title bar (WorkspaceMapPreviews) */
				int tb = cells[i].titles[j] * ch / (out_h > 0 ? out_h : 1);
				RImage *preview = cells[i].surfaces[j] ?
					surface_preview(cells[i].surfaces[j], &cells[i].sources[j], rw, rh - tb) : NULL;

				if (preview) {
					WMPaintRImage(p, preview, rx, ry + tb);
					RReleaseImage(preview);
				}
			}
			WMPaintFillRect(p, cells[i].focused == j ? focus : title, rx, ry, (unsigned)rw, 3);
			WMPaintRect(p, focus, rx, ry, (unsigned)rw, (unsigned)rh);
		}
		WMPainterPopClip(p);
		WMPaintRect(p, cells[i].current ? white : border, x, y, (unsigned)cw, (unsigned)ch);
		if (cells[i].current)
			WMPaintRect(p, white, x - 1, y - 1, (unsigned)cw + 2, (unsigned)ch + 2);
		WMPainterPushClip(p, x, y + ch, (unsigned)cw, (unsigned)name_h);
		WMPaintString(p, font, white, tw < cw ? x + (cw - tw) / 2 : x, y + ch + (name_h - (int)WMFontHeight(font)) / 2,
			      cells[i].name, -1);
		WMPainterPopClip(p);
	}
	WMReleaseFont(font);
	WMReleaseColor(back);
	WMReleaseColor(desk);
	WMReleaseColor(gap);
	WMReleaseColor(border);
	WMReleaseColor(white);
	WMReleaseColor(win);
	WMReleaseColor(title);
	WMReleaseColor(focus);
	WMReleaseColor(lit);
	WMDestroyPainter(p);
	*width = w;
	*height = h;
	return &pb->base;
}

/* the cell of the map under a point of its buffer, -1 for none */
int frame_workspace_map_cell_at(int count, int out_w, int out_h, int max_width, int x, int y)
{
	WMFont *font = frame_defaults_font("WorkspaceMapFont", 13);
	struct map_layout l;
	int col, row, i;

	map_layout(count, out_w, out_h, max_width, font, &l);
	WMReleaseFont(font);
	if (x < l.pad / 2 || y < l.pad / 2)
		return -1;
	col = (x - l.pad / 2) / (l.cw + l.pad);
	row = (y - l.pad / 2) / (l.ch + l.name_h + l.pad);
	i = row * l.columns + col;
	return col >= 0 && col < l.columns && i >= 0 && i < count ? i : -1;
}

/* the miniature of the output of a cell (its name not counted), in the map's buffer */
void frame_workspace_map_cell_box(int count, int out_w, int out_h, int max_width, int cell, struct wlr_box *box)
{
	WMFont *font = frame_defaults_font("WorkspaceMapFont", 13);
	struct map_layout l;

	map_layout(count, out_w, out_h, max_width, font, &l);
	WMReleaseFont(font);
	box->x = l.pad + (cell % l.columns) * (l.cw + l.pad);
	box->y = l.pad + (cell / l.columns) * (l.ch + l.name_h + l.pad);
	box->width = l.cw;
	box->height = l.ch;
}

/*
 * One window of the map on its own, w x h, as its cell draws it: carried
 * by the pointer from one workspace to another. title: the height of its
 * title bar in the miniature.
 */
struct wlr_buffer *frame_workspace_map_window_buffer(struct wlr_surface *surface, const struct wlr_box *src, int title,
						     bool focused, int w, int h)
{
	struct pixel_buffer *pb;
	WMPainter *p;
	WMColor *win, *bar, *edge;
	RImage *preview;

	if (w < 4)
		w = 4;
	if (h < 4)
		h = 4;
	pb = pixbuf_create(w, h);
	if (pb == NULL)
		return NULL;
	p = WMCreateImagePainter(paintScreen, pb->data, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	win = rgba(200, 200, 200, 255);
	bar = focused ? rgba(0, 0, 0, 255) : rgba(170, 170, 170, 255);
	edge = rgba(0, 0, 0, 255);
	WMPaintFillRect(p, win, 0, 0, (unsigned)w, (unsigned)h);
	preview = surface ? surface_preview(surface, src, w, h - title) : NULL;
	if (preview) {
		WMPaintRImage(p, preview, 0, title);
		RReleaseImage(preview);
	}
	WMPaintFillRect(p, bar, 0, 0, (unsigned)w, 3);
	WMPaintRect(p, edge, 0, 0, (unsigned)w, (unsigned)h);
	WMReleaseColor(win);
	WMReleaseColor(bar);
	WMReleaseColor(edge);
	WMDestroyPainter(p);
	return &pb->base;
}

/*
 * The name of a workspace as Window Maker shows it when it changes: large
 * bold white letters with a dark outline, no background.
 */
#define TEXT_OUTLINE 1.6	/* how far the outline reaches past the letters */
#define TEXT_PAD 4	/* room around the letters for the outline */

struct wlr_buffer *frame_text_buffer(const char *text, const char *fontKey, int size, int *width, int *height)
{
	WMFont *font = frame_defaults_font(fontKey, size);
	int tw = WMWidthOfString(font, text, (int)strlen(text)), th = (int)WMFontHeight(font);
	int w = tw + 2 * TEXT_PAD, h = th + 2 * TEXT_PAD, reach = (int)ceil(TEXT_OUTLINE + 1), x, y, dx, dy;
	struct pixel_buffer *pb = pixbuf_create(w, h);
	unsigned char *letters;
	WMColor *white;
	WMPainter *p;

	if (pb == NULL) {
		WMReleaseFont(font);
		return NULL;
	}
	/* the letters alone, white */
	p = WMCreateImagePainter(paintScreen, pb->data, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	white = rgba(255, 255, 255, 255);
	WMPaintString(p, font, white, TEXT_PAD, TEXT_PAD, text, -1);
	WMReleaseColor(white);
	WMDestroyPainter(p);
	WMReleaseFont(font);
	/*
	 * the outline: around every point, the most covered of the letters near it, fading
	 * over the last pixel of its reach (a round pen, its edge smooth, nothing summed twice)
	 */
	letters = malloc((size_t)w * (size_t)h);
	if (letters) {
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++)
				letters[y * w + x] = (unsigned char)(pb->data[y * w + x] >> 24);
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++) {
				uint32_t px = pb->data[y * w + x], ta = px >> 24, ink = px & 0xff, a;
				double edge = 0;

				for (dy = -reach; dy <= reach && edge < 255; dy++)
					for (dx = -reach; dx <= reach; dx++) {
						int sx = x + dx, sy = y + dy;
						double weight = TEXT_OUTLINE + 1 - sqrt((double)(dx * dx + dy * dy)), e;

						if (weight <= 0 || sx < 0 || sy < 0 || sx >= w || sy >= h)
							continue;
						e = letters[sy * w + sx] * (weight > 1 ? 1 : weight);
						if (e > edge)
							edge = e;
					}
				/* the white letters over the dark outline (premultiplied) */
				edge *= 0.85;
				a = ta + (uint32_t)lround(edge * (255 - ta) / 255.0);
				pb->data[y * w + x] = (a << 24) | (ink << 16) | (ink << 8) | ink;
			}
		free(letters);
	}
	*width = w;
	*height = h;
	return &pb->base;
}

/* --- buffers of pixels, tiles of the dock ------------------------------------- */

WMScreen *frame_screen(void)
{
	return paintScreen;
}

/* a buffer for the scene to be filled with premultiplied ARGB32 pixels: they and their stride (bytes) */
struct wlr_buffer *frame_buffer_new(int width, int height, uint32_t **pixels, size_t *stride)
{
	struct pixel_buffer *pb = pixbuf_create(width > 0 ? width : 1, height > 0 ? height : 1);

	if (pb == NULL)
		return NULL;
	*pixels = pb->data;
	*stride = pb->stride;
	return &pb->base;
}

/* a copy of premultiplied ARGB32 pixels as a buffer for the scene */
struct wlr_buffer *frame_buffer_from_pixels(const uint32_t *pixels, int width, int height, size_t stride)
{
	struct pixel_buffer *pb = pixbuf_create(width > 0 ? width : 1, height > 0 ? height : 1);
	int y;

	if (pb == NULL)
		return NULL;
	for (y = 0; y < height; y++)
		memcpy((unsigned char *)pb->data + (size_t)y * pb->stride, (const unsigned char *)pixels + (size_t)y * stride,
		       (size_t)width * 4);
	return &pb->base;
}

/*
 * The tiles of the docks and the appicons: drawn by libwings (WDock.h),
 * the same look any program gets; here only what the preferences say and
 * the buffers they go in.
 */
static WMPixmap *logo;
static int logoSize;

/* the main tile: the "waymaker" icon, or the GNUstep logo of Window Maker */
static WMPixmap *main_logo(int size)
{
	if (logo && logoSize != size) {
		WMReleasePixmap(logo);	/* the Dock on a monitor with another size */
		logo = NULL;
	}
	if (logo == NULL)
		logo = WMCreateDockLogoPixmap(paintScreen, WMDockIconSize(size));
	logoSize = size;
	return logo;
}

/* the logo of the main tile as the icon of our panels (Kill's confirmation) */
void frame_set_app_icon(void)
{
	WMPixmap *pix = main_logo(dock_tile_size());

	if (pix)
		WMSetApplicationIconPixmap(paintScreen, pix);
}
#define TILE_CACHE 192	/* the docks may have two sizes, and others on other monitors */

static struct {
	char *name;
	int size;
	WMPixmap *pixmap;
} tileIcons[TILE_CACHE];
static int tileIconNext;	/* all taken: the one that goes next */

/* the colors of the palette changed (the ink of the icons): the icons are loaded again */
void frame_tiles_forget(void)
{
	int i;

	for (i = 0; i < TILE_CACHE && tileIcons[i].name; i++) {
		free(tileIcons[i].name);
		if (tileIcons[i].pixmap)
			WMReleasePixmap(tileIcons[i].pixmap);
		tileIcons[i].name = NULL;
		tileIcons[i].pixmap = NULL;
	}
	if (logo) {
		WMReleasePixmap(logo);
		logo = NULL;
	}
}

/*
 * Other colors of the palette (a light or a dark theme): the icons of the
 * tiles and of the switch panel were drawn with the ink of the old text,
 * as the icon themes made for KDE want (WMCreatePixmapFromIconName): made
 * again at their next painting.
 */
void frame_palette_changed(void)
{
	int i;

	frame_tiles_forget();
	for (i = 0; i < ICON_CACHE && iconCache[i].key; i++) {
		free(iconCache[i].key);
		if (iconCache[i].pixmap)
			WMReleasePixmap(iconCache[i].pixmap);
		iconCache[i].key = NULL;
		iconCache[i].pixmap = NULL;
	}
}

static WMPixmap *tile_icon(const char *name, int tile)
{
	int i, size = WMDockIconSize(tile);
	WMPixmap *pix;

	if (name == NULL || *name == 0)
		name = "application-x-executable";
	for (i = 0; i < TILE_CACHE && tileIcons[i].name; i++)
		if (tileIcons[i].size == size && strcmp(tileIcons[i].name, name) == 0)
			return tileIcons[i].pixmap;
	/* an app_id without a .desktop file: the icon its program gave, else the theme's of that name */
	pix = WMFindApplication(name) ? NULL : frame_client_icon(name, size);
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(paintScreen, name, size);
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(paintScreen, "application-x-executable", size);
	if (i == TILE_CACHE) {
		i = tileIconNext;
		tileIconNext = (tileIconNext + 1) % TILE_CACHE;
		free(tileIcons[i].name);
		if (tileIcons[i].pixmap)
			WMReleasePixmap(tileIcons[i].pixmap);
	}
	tileIcons[i].name = strdup(name);
	tileIcons[i].size = size;
	tileIcons[i].pixmap = pix;
	return pix;
}

/* the Clip (ClipIcon, ClipTitleColor, ClipTitleFont, ShowClipTitle) */
struct wlr_buffer *frame_clip_buffer(int current, int count, const char *name, int pushed, int flags, int size)
{
	struct pixel_buffer *pb = pixbuf_create(size, size);
	WMClipTile clip;

	if (pb == NULL)
		return NULL;
	memset(&clip, 0, sizeof(clip));
	clip.style = strcasecmp(defaults_string("ClipIcon", "Grid"), "Grid") == 0 ? WMClipGrid : WMClipClassic;
	clip.workspace = current;
	clip.count = count;
	clip.name = name;
	clip.showName = defaults_bool("ShowClipTitle", false);
	clip.pushed = pushed;
	clip.titleColor.alpha = 255;
	RParseColor(defaults_string("ClipTitleColor", "black"), &clip.titleColor);
	clip.font = frame_defaults_font("ClipTitleFont", 10);
	clip.flags = flags & (TILE_HOVER | TILE_PRESSED | TILE_ROUND_TOP_LEFT | TILE_ROUND_TOP_RIGHT | TILE_ROUND_BOTTOM_LEFT |
			      TILE_ROUND_BOTTOM_RIGHT);
	WMPaintClipTile(paintScreen, pb->data, size, pb->stride, &clip);
	if (clip.font)
		WMReleaseFont(clip.font);
	return &pb->base;
}

/* a tile of the dock or an appicon: its icon, or the main tile's logo (icon NULL) */
struct wlr_buffer *frame_tile_buffer(const char *icon, int flags, int size)
{
	struct pixel_buffer *pb = pixbuf_create(size, size);
	WMPixmap *pix = (flags & TILE_NO_ICON) ? NULL : icon ? tile_icon(icon, size) : main_logo(size);

	if (pb == NULL)
		return NULL;
	if (!defaults_bool("IconOutline", true))
		flags &= ~TILE_OUTLINE;
	WMPaintDockTile(paintScreen, pb->data, size, pb->stride, pix, flags & ~TILE_NO_ICON);
	return &pb->base;
}

/* a picture drawn by libwings (the virtual keyboard...): width x height, painted by paint */
struct wlr_buffer *frame_paint_buffer(int width, int height,
				      void (*paint)(WMScreen *scr, uint32_t *pixels, size_t stride, void *data), void *data)
{
	struct pixel_buffer *pb;

	if (width <= 0 || height <= 0 || paintScreen == NULL || (pb = pixbuf_create(width, height)) == NULL)
		return NULL;
	paint(paintScreen, pb->data, pb->stride, data);
	return &pb->base;
}

/* the title bar does not show the whole title (WindowTitleBalloons) */
bool frame_title_truncated(struct wm_view *view)
{
	WMDecoration d;

	if (!view->ssd || view->fullscreen)
		return false;
	decoration_of(view, &d);
	return WMDecorationTitleTruncated(frame_screen(), &d);
}

/* a WINGs balloon with a text pointing up, down, left or right (WMBalloonPoint), its point at tip */
struct wlr_buffer *frame_balloon_buffer(const char *text, int point, int tip, bool flip, int *width, int *height)
{
	WMSize s = WMBalloonSizeForText(paintScreen, text, point >= WMBalloonPointLeft);
	struct pixel_buffer *pb;
	WMPainter *p;

	if (s.width == 0 || (pb = pixbuf_create((int)s.width, (int)s.height)) == NULL)
		return NULL;
	p = WMCreateImagePainter(paintScreen, pb->data, s.width, s.height, s.width, 1.0);
	WMPaintBalloon(p, paintScreen, text, (int)s.width, (int)s.height, (WMBalloonPoint)point, tip, flip);
	WMDestroyPainter(p);
	*width = (int)s.width;
	*height = (int)s.height;
	return &pb->base;
}

/* --- the on-screen display of the media keys -------------------------------- */

/*
 * The display of a media key, painted by libwings in the style of the
 * theme (WMPaintOSD: MenuTitleBack, MenuTitleColor) with the font of the
 * menu titles.
 */
struct wlr_buffer *frame_osd_buffer(enum wm_osd_kind kind, int percent, bool muted, int *width, int *height)
{
	static const WMOSDKind kinds[] = {
		[OSD_VOLUME] = WMOSDVolume,
		[OSD_MICROPHONE] = WMOSDMicrophone,
		[OSD_BRIGHTNESS] = WMOSDBrightness,
		[OSD_KEYBOARD_LIGHT] = WMOSDKeyboardLight,
	};
	WMFont *font = frame_defaults_font("MenuTitleFont", 15);
	WMSize s = WMOSDSize(paintScreen, font);
	struct pixel_buffer *pb = pixbuf_create((int)s.width, (int)s.height);
	WMPainter *p;

	if (pb == NULL) {
		WMReleaseFont(font);
		return NULL;
	}
	p = WMCreateImagePainter(paintScreen, pb->data, s.width, s.height, s.width, 1.0);
	WMPaintOSD(p, paintScreen, font, kinds[kind], percent, muted, (int)s.width, (int)s.height);
	WMDestroyPainter(p);
	WMReleaseFont(font);
	*width = (int)s.width;
	*height = (int)s.height;
	return &pb->base;
}

/* the countdown before a screenshot (osd.c): the OSD's capsule, the seconds left in large digits */
struct wlr_buffer *frame_countdown_buffer(int seconds, int *width, int *height)
{
	WMFont *font = frame_defaults_font("MenuTitleFont", 15);
	WMFont *digits = WMCopyFontWithSize(paintScreen, font, WMFontPixelSize(font) * 2);
	const char *text = _("Screenshot in");
	WMSize s = WMOSDCountdownSize(paintScreen, font, digits ? digits : font, text);
	struct pixel_buffer *pb = pixbuf_create((int)s.width, (int)s.height);
	WMPainter *p;

	if (pb) {
		p = WMCreateImagePainter(paintScreen, pb->data, s.width, s.height, s.width, 1.0);
		WMPaintOSDCountdown(p, paintScreen, font, digits ? digits : font, text, seconds, (int)s.width, (int)s.height);
		WMDestroyPainter(p);
		*width = (int)s.width;
		*height = (int)s.height;
	}
	if (digits)
		WMReleaseFont(digits);
	WMReleaseFont(font);
	return pb ? &pb->base : NULL;
}

/* --- the notifications ------------------------------------------------------- */

#define NOTE_PAD 14
#define NOTE_ICON 48
#define NOTE_BODY_LINES 5

/* the length of the UTF-8 character that starts at s */
static int utf8_len(const char *s)
{
	unsigned char c = (unsigned char)*s;
	int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4, i;

	for (i = 1; i < n; i++)
		if ((s[i] & 0xc0) != 0x80)
			return i;
	return n;
}

/*
 * text broken into lines of at most width pixels, at the spaces (inside
 * a word too long for a line), at most max of them: their starts and
 * lengths in text. The last one cut short when more was left (*more).
 */
static int wrap_text(WMFont *font, const char *text, int width, int max, int *start, int *len, bool *more)
{
	int n = 0, pos = 0, total = (int)strlen(text);

	*more = false;
	while (pos < total && n < max) {
		int end = pos, lastSpace = -1, i = pos;

		while (i < total && text[i] != '\n') {
			int step = utf8_len(text + i);

			if (WMWidthOfString(font, text + pos, i + step - pos) > width)
				break;
			i += step;
			if (text[i - 1] == ' ' || text[i - 1] == '\t')
				lastSpace = i;
		}
		end = i;
		if (i < total && text[i] != '\n' && lastSpace > pos)
			end = lastSpace;	/* back to the last space: the word on the next line */
		if (end == pos)
			end = pos + utf8_len(text + pos);	/* not even one character fits */
		start[n] = pos;
		len[n] = end - pos;
		while (len[n] > 0 && (text[pos + len[n] - 1] == ' ' || text[pos + len[n] - 1] == '\t'))
			len[n]--;
		n++;
		pos = end;
		if (pos < total && text[pos] == '\n')
			pos++;
		else
			while (pos < total && (text[pos] == ' ' || text[pos] == '\t'))
				pos++;
	}
	*more = pos < total;
	return n;
}

/* one line written at most width wide, "…" at its end when it was cut (or more came after it) */
static void paint_line(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int width, const char *text,
		       int len, bool cut)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	char buf[1024];

	if (!cut && WMWidthOfString(font, text, len) <= width) {
		WMPaintString(p, font, color, x, y, text, len);
		return;
	}
	if (len > (int)sizeof(buf) - 4)
		len = (int)sizeof(buf) - 4;
	while (len > 0) {
		memcpy(buf, text, (size_t)len);
		memcpy(buf + len, ellipsis, sizeof(ellipsis));
		if (WMWidthOfString(font, buf, -1) <= width)
			break;
		/* one character less (its first byte, not a continuation one) */
		do
			len--;
		while (len > 0 && (text[len] & 0xc0) == 0x80);
	}
	if (len <= 0)
		snprintf(buf, sizeof(buf), "%s", ellipsis);
	WMPaintString(p, font, color, x, y, buf, -1);
}

/* the picture of a notification: its pixels, else a file (or a file: URI), else a name of the icon theme */
static WMPixmap *note_icon(const char *icon, RImage *image)
{
	WMPixmap *pix = NULL;

	if (image == NULL && (icon == NULL || *icon == 0))
		return NULL;
	if (image == NULL && strncmp(icon, "file://", 7) == 0)
		icon += 7;
	if (image || icon[0] == '/') {
		RImage *img = image ? image : RLoadImageAtSize(icon, NOTE_ICON, NOTE_ICON);

		if (image)
			image->refCount++;	/* released below as a loaded one is */

		if (img && ((int)img->width > NOTE_ICON || (int)img->height > NOTE_ICON)) {
			int w = NOTE_ICON, h = NOTE_ICON;
			RImage *scaled;

			if (img->width > img->height)
				h = (int)img->height * NOTE_ICON / (int)img->width;
			else
				w = (int)img->width * NOTE_ICON / (int)img->height;
			scaled = RSmoothScaleImage(img, (unsigned)(w > 0 ? w : 1), (unsigned)(h > 0 ? h : 1));
			RReleaseImage(img);
			img = scaled;
		}
		if (img) {
			pix = WMCreatePixmapFromRImage(paintScreen, img, 0);
			WMSetPixmapOutlined(pix, True);
			RReleaseImage(img);
		}
		return pix;
	}
	return WMCreatePixmapFromIconName(paintScreen, icon, NOTE_ICON);
}

/*
 * A notification, width wide: its picture on the left (image, else icon), the name of the
 * program that sent it small and dim, its summary in bold, its text below
 * (a few lines at most), its actions as buttons in a row under it
 * (where they are in the card: buttons); a critical one edged in red.
 * Its height in *height.
 */
struct wlr_buffer *frame_notification_buffer(const char *app, const char *summary, const char *body,
					     const char *icon, struct RImage *image, bool critical,
					     const char *const *labels, int nlabels, struct wlr_box *buttons, int width,
					     int *height)
{
	WMFont *small = WMSystemFontOfSize(paintScreen, 11);
	WMFont *bold = frame_defaults_font("NotificationTitleFont", 14);
	WMFont *font = WMSystemFontOfSize(paintScreen, 13);
	WMPixmap *pix = note_icon(icon, image);
	int bodyStart[NOTE_BODY_LINES], bodyLen[NOTE_BODY_LINES], sumStart[2], sumLen[2];
	int nbody = 0, nsum = 0, tx, tw, h, y, i, ih = 0, buttonH;
	bool bodyMore = false, sumMore = false, hasApp = app && *app;
	bool soft = WMGetInterfaceStyle(paintScreen) == WISSoft;
	double r = WMInterfaceCornerRadius(paintScreen, WICCard), br = WMInterfaceCornerRadius(paintScreen, WICControl);
	struct pixel_buffer *pb;
	WMPainter *p;
	WMColor *back, *edge, *white, *dim, *red, *button;

	tx = NOTE_PAD + (pix ? NOTE_ICON + 12 : 0);
	tw = width - tx - NOTE_PAD;
	if (summary && *summary)
		nsum = wrap_text(bold, summary, tw, 2, sumStart, sumLen, &sumMore);
	if (body && *body)
		nbody = wrap_text(font, body, tw, NOTE_BODY_LINES, bodyStart, bodyLen, &bodyMore);
	buttonH = (int)WMFontHeight(font) + 10;
	h = NOTE_PAD + (hasApp ? (int)WMFontHeight(small) + 4 : 0) + nsum * (int)WMFontHeight(bold) +
	    (nbody ? 4 + nbody * (int)WMFontHeight(font) : 0) + NOTE_PAD;
	if (pix)
		ih = (int)WMGetPixmapSize(pix).height;
	if (h < NOTE_ICON + 2 * NOTE_PAD && pix)
		h = NOTE_ICON + 2 * NOTE_PAD;
	if (nlabels > 0)
		h += buttonH + 4;
	pb = pixbuf_create(width, h);
	if (pb == NULL) {
		if (pix)
			WMReleasePixmap(pix);
		WMReleaseFont(small);
		WMReleaseFont(bold);
		WMReleaseFont(font);
		return NULL;
	}
	p = WMCreateImagePainter(paintScreen, pb->data, (unsigned)width, (unsigned)h, (unsigned)width, 1.0);
	red = rgba(210, 60, 60, 255);
	if (soft) {
		/* the soft look: a rounded card in the panels' colors (clear outside it), a critical one
		 * edged in red */
		back = WMBaseColor(paintScreen);
		edge = critical ? WMRetainColor(red) : WMSeparatorColor(paintScreen);
		white = WMTextColor(paintScreen);
		dim = WMSecondaryTextColor(paintScreen);
		button = WMGrayColor(paintScreen);
		WMPaintRoundRect(p, back, 0, 0, width, h, r);
		WMPaintRoundRectOutline(p, edge, 0, 0, width, h, r, critical ? 2 : 1);
	} else {
		back = rgba(34, 34, 40, 240);
		edge = critical ? rgba(210, 60, 60, 255) : rgba(90, 90, 100, 255);
		white = rgba(255, 255, 255, 255);
		dim = rgba(170, 170, 180, 255);
		button = rgba(60, 60, 70, 255);
		WMPaintFillRect(p, back, 0, 0, (unsigned)width, (unsigned)h);
		WMPaintRect(p, edge, 0, 0, (unsigned)width, (unsigned)h);
		if (critical)
			WMPaintFillRect(p, red, 0, 0, 4, (unsigned)h);
	}
	if (pix) {
		WMSize ps = WMGetPixmapSize(pix);

		WMPaintPixmap(p, pix, NOTE_PAD + (NOTE_ICON - (int)ps.width) / 2,
			      NOTE_PAD + (NOTE_ICON - ih) / 2);
	}
	y = NOTE_PAD;
	if (hasApp) {
		paint_line(p, small, dim, tx, y, tw, app, (int)strlen(app), false);
		y += (int)WMFontHeight(small) + 4;
	}
	for (i = 0; i < nsum; i++, y += (int)WMFontHeight(bold))
		paint_line(p, bold, white, tx, y, tw, summary + sumStart[i], sumLen[i], sumMore && i == nsum - 1);
	if (nbody)
		y += 4;
	for (i = 0; i < nbody; i++, y += (int)WMFontHeight(font))
		paint_line(p, font, dim, tx, y, tw, body + bodyStart[i], bodyLen[i], bodyMore && i == nbody - 1);
	/* the buttons, the width of the card shared among them */
	for (i = 0; i < nlabels; i++) {
		int bw = (width - 2 * NOTE_PAD - (nlabels - 1) * 6) / nlabels;
		int bx = NOTE_PAD + i * (bw + 6), by = h - NOTE_PAD - buttonH;
		int lw = WMWidthOfString(font, labels[i], -1);

		if (soft) {
			WMPaintRoundRect(p, button, bx, by, bw, buttonH, br);
			WMPaintRoundRectOutline(p, edge, bx, by, bw, buttonH, br, 1);
		} else {
			WMPaintFillRect(p, button, bx, by, (unsigned)bw, (unsigned)buttonH);
			WMPaintRect(p, edge, bx, by, (unsigned)bw, (unsigned)buttonH);
		}
		paint_line(p, font, white, lw < bw - 8 ? bx + (bw - lw) / 2 : bx + 4, by + 5, bw - 8, labels[i],
			   (int)strlen(labels[i]), false);
		buttons[i].x = bx;
		buttons[i].y = by;
		buttons[i].width = bw;
		buttons[i].height = buttonH;
	}
	WMReleaseColor(back);
	WMReleaseColor(edge);
	WMReleaseColor(white);
	WMReleaseColor(dim);
	WMReleaseColor(red);
	WMReleaseColor(button);
	WMDestroyPainter(p);
	if (pix)
		WMReleasePixmap(pix);
	WMReleaseFont(small);
	WMReleaseFont(bold);
	WMReleaseFont(font);
	*height = h;
	return &pb->base;
}

/* the hot corner ripple at time t (0 to 1), size x size, white as GNOME's */
struct wlr_buffer *frame_ripple_buffer(int corner, double t, int size)
{
	struct pixel_buffer *pb = pixbuf_create(size, size);

	if (pb == NULL)
		return NULL;
	WMDrawCornerRipple(pb->data, size, pb->stride, (WMCorner)corner, t, 0xffffff);
	return &pb->base;
}
