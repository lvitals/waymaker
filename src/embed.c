/*
 * embed.c -- the embedded backend of libwings: its widgets inside the compositor
 *
 * The libwings screen of Waymaker (menus, panels, the frames' fonts and
 * colors) draws its top level views into WMSurfaces whose pixels this
 * backend shows as buffers of the scene graph, in the menus layer above
 * the windows and the dock. Input goes the other way: while a popup (a
 * menu) is open it has the pointer and the keyboard, as an xdg_popup grab
 * would give them, so a click outside reaches the menu and closes it, as
 * libwings expects; other surfaces (torn off menus) get the pointer when
 * it is over them. libwings' timers and idle handlers run from the event
 * loop of the compositor, when due: libwings wakes it when work comes (a
 * timer, a view to paint again), nothing runs in between.
 *
 * Windows (the panels that confirm Kill, Reboot, Power Off) get the
 * title bar of the frames above them: dragged, it moves them. They open
 * centred on the monitor of the pointer, where the menu that asked was.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_output_layout.h>

#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>


struct embed_surface {
	struct wl_list link;	/* embed.surfaces, most recently mapped first */
	WMSurface *surface;
	struct wlr_scene_buffer *node;
	struct wlr_scene_buffer *title;	/* a window's title bar, above the node; NULL: none */
	int title_h;	/* its height, 0 without one */
	int close_pressed;	/* its close button held down */
	bool placed;	/* centred on a monitor when first mapped */
};

static struct {
	struct wm_server *server;
	WMScreen *screen;
	struct wl_list surfaces;
	struct wl_event_source *tick;	/* libwings' next timer */
	struct wl_event_source *idle;	/* libwings woke us: a run as soon as the loop is idle */
	int running;	/* embed_run deep (it is called again from what libwings runs) */
	struct embed_surface *pointer_over;	/* for crossing events */
	bool uncovered;	/* that one went from under the pointer: what is there now is told (embed_run) */
	struct embed_surface *pressed;	/* implicit grab: a button went down on it */
	struct embed_surface *moving;	/* beginMove: follows the pointer until the release */
	bool moving_title;	/* by a title bar of ours: libwings never saw the press */
	struct embed_surface *closing;	/* its close button held down */
	int move_dx, move_dy;
	unsigned buttons;	/* Button1Mask... held */
} embed;

static void wake(void *data);

static struct embed_surface *ES(WMSurface *s)
{
	return s->backendData;
}

/* --- the title bars of our windows ----------------------------------------------- */

/* a window with a title bar: not a menu, a balloon or a popup; not fullscreen */
static bool has_title(const WMSurface *s)
{
	return s->titled && !s->fullscreen && (s->kind == WMSurfaceToplevel || s->kind == WMSurfacePanel);
}

/* as Window Maker draws a panel's: focused (it holds the keyboard), a close button only when it closes */
static void title_decoration(struct embed_surface *es, unsigned width, WMDecoration *d)
{
	memset(d, 0, sizeof(*d));
	d->title = es->surface->title;
	d->width = width ? width : 1;
	d->focused = True;
	d->pressed = es->close_pressed ? WMDecoButtonClose : WMDecoButtonNone;
	d->hidden = (1u << WMDecoButtonMiniaturize) | (1u << WMDecoButtonMaximize) |
		(es->surface->closable ? 0 : 1u << WMDecoButtonClose);
}

static void paint_title(struct embed_surface *es, unsigned width)
{
	WMDecoration d;
	struct wlr_buffer *buffer;
	uint32_t *pixels;
	int th;

	if (!has_title(es->surface)) {
		if (es->title)
			wlr_scene_node_set_enabled(&es->title->node, false);
		es->title_h = 0;
		return;
	}
	th = WMDecorationTitleHeight(embed.screen);
	title_decoration(es, width, &d);
	pixels = calloc((size_t)d.width * (size_t)th, sizeof(uint32_t));
	if (pixels == NULL)
		return;
	WMPaintDecorationTitle(embed.screen, &d, pixels, d.width, 1.0);
	buffer = frame_buffer_from_pixels(pixels, (int)d.width, th, (size_t)d.width * 4);
	free(pixels);
	if (buffer == NULL)
		return;
	if (es->title == NULL) {
		es->title = wlr_scene_buffer_create(es->node->node.parent, NULL);
		es->title->node.data = es;
	}
	wlr_scene_buffer_set_buffer(es->title, buffer);
	wlr_buffer_drop(buffer);
	es->title_h = th;
	wlr_scene_node_set_position(&es->title->node, es->node->node.x, es->node->node.y - th);
	wlr_scene_node_set_enabled(&es->title->node, es->node->node.enabled);
}

/* the part of its title bar under the pointer (WMDecoArea*); WMDecoAreaContent: not over it */
static int title_area(struct embed_surface *es)
{
	struct wlr_cursor *cursor = embed.server->cursor;
	WMDecoration d;
	double x, y;

	if (es == NULL || es->title_h == 0 || !es->node->node.enabled)
		return WMDecoAreaContent;
	x = cursor->x - es->node->node.x;
	y = cursor->y - (es->node->node.y - es->title_h);
	if (x < 0 || x >= es->surface->width || y < 0 || y >= es->title_h)
		return WMDecoAreaContent;
	title_decoration(es, es->surface->width, &d);
	return WMDecorationTitleArea(embed.screen, &d, x, y);
}

/*
 * A window when it first shows: centred on the monitor of the pointer, its
 * title bar in. libwings centres a panel on the whole screen, which with two
 * monitors is the edge between them.
 */
static void place(struct embed_surface *es)
{
	struct wlr_output_layout *layout = embed.server->output_layout;
	WMSurface *s = es->surface;
	struct wlr_output *output;
	struct wlr_box box;
	int h;

	es->placed = true;
	if (s->parent || s->fullscreen || (s->kind != WMSurfaceToplevel && s->kind != WMSurfacePanel))
		return;
	output = wlr_output_layout_output_at(layout, embed.server->cursor->x, embed.server->cursor->y);
	if (output == NULL)
		return;
	wlr_output_layout_get_box(layout, output, &box);
	h = (int)s->height + es->title_h;
	WMMoveView(s->view, box.x + (box.width - (int)s->width) / 2,
		   box.y + (box.height - h) / 2 + es->title_h);
}

static void eDestroy(WMBackend *b)
{
	free(b);
}

static void eScreenSize(WMBackend *b, unsigned *w, unsigned *h)
{
	struct wlr_box box;

	(void)b;
	wlr_output_layout_get_box(embed.server->output_layout, NULL, &box);
	*w = box.width > 0 ? (unsigned)(box.x + box.width) : 1280;
	*h = box.height > 0 ? (unsigned)(box.y + box.height) : 800;
}

/* the box of the output at the point, or of the nearest one */
static Bool eOutputArea(WMBackend *b, int x, int y, WMRect *area)
{
	struct wlr_output_layout *layout = embed.server->output_layout;
	struct wlr_output *output;
	struct wlr_box box;
	double cx, cy;

	(void)b;
	wlr_output_layout_closest_point(layout, NULL, x, y, &cx, &cy);
	output = wlr_output_layout_output_at(layout, cx, cy);
	if (output == NULL)
		return False;
	wlr_output_layout_get_box(layout, output, &box);
	if (wlr_box_empty(&box))
		return False;
	area->pos.x = box.x;
	area->pos.y = box.y;
	area->size.width = (unsigned)box.width;
	area->size.height = (unsigned)box.height;
	return True;
}

static bool alloc_pixels(WMSurface *s, unsigned w, unsigned h)
{
	uint32_t *pixels = calloc((size_t)(w ? w : 1) * (h ? h : 1), sizeof(uint32_t));

	if (pixels == NULL)
		return false;
	free(s->pixels);
	s->pixels = pixels;
	s->scale = 1.0;
	s->pixelWidth = w;
	s->pixelHeight = h;
	s->stride = w ? w : 1;
	return true;
}

static Bool eCreateSurface(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = calloc(1, sizeof(*es));

	(void)b;
	if (es == NULL || !alloc_pixels(s, s->width, s->height)) {
		free(es);
		return False;
	}
	es->surface = s;
	es->node = wlr_scene_buffer_create(embed.server->menus, NULL);
	es->node->node.data = es;
	wlr_scene_node_set_enabled(&es->node->node, false);
	wlr_scene_node_set_position(&es->node->node, s->x, s->y);
	wl_list_init(&es->link);
	s->backendData = es;
	return True;
}

static void eDestroySurface(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = ES(s);

	(void)b;
	if (es == NULL)
		return;
	if (embed.pointer_over == es) {
		embed.pointer_over = NULL;
		embed.uncovered = true;
	}
	if (embed.pressed == es)
		embed.pressed = NULL;
	if (embed.moving == es)
		embed.moving = NULL;
	if (embed.closing == es)
		embed.closing = NULL;
	wl_list_remove(&es->link);
	if (es->title)
		wlr_scene_node_destroy(&es->title->node);
	wlr_scene_node_destroy(&es->node->node);
	free(s->pixels);
	s->pixels = NULL;
	s->backendData = NULL;
	free(es);
}

static Bool eResizeSurface(WMBackend *b, WMSurface *s, unsigned w, unsigned h)
{
	(void)b;
	if (!alloc_pixels(s, w, h))
		return False;
	if (ES(s)->title_h && w != s->width)
		paint_title(ES(s), w);
	return True;
}

static void eMoveSurface(WMBackend *b, WMSurface *s, int x, int y)
{
	struct embed_surface *es = ES(s);

	(void)b;
	wlr_scene_node_set_position(&es->node->node, x, y);
	if (es->title)
		wlr_scene_node_set_position(&es->title->node, x, y - es->title_h);
}

/* libwings' next timer, or its idle work at once; nothing due: no timer */
static void tick_update(void)
{
	int ms = WMEventLoopDelay();

	wl_event_source_timer_update(embed.tick, ms < 0 ? 0 : ms > 0 ? ms : 1);
}

/*
 * TranslucentMenus (NO by default; Light, Medium, Strong): the compositor's
 * menus a little see-through, never so much that they read less well. The
 * whole surface at one opacity: the scene blends it only where something
 * changes, no copy, no blur.
 */
static const struct {
	const char *name;
	float opacity;
} menuLevels[] = { { "Light", 0.95f }, { "Medium", 0.90f }, { "Strong", 0.84f }, { "YES", 0.95f } };
static float menu_opacity(const struct embed_surface *es)
{
	WMSurfaceKind k = es->surface->kind;
	const char *s;
	size_t i;

	if (k != WMSurfacePopup && k != WMSurfaceMenu && k != WMSurfaceAttachedMenu)
		return 1;
	s = defaults_string("TranslucentMenus", "NO");
	for (i = 0; i < sizeof(menuLevels) / sizeof(menuLevels[0]); i++)
		if (strcasecmp(s, menuLevels[i].name) == 0)
			return menuLevels[i].opacity;
	return 1.0f;
}

/* TranslucentMenus changed: the menus shown take it */
void embed_apply_opacity(void)
{
	struct embed_surface *es;

	wl_list_for_each(es, &embed.surfaces, link) {
		wlr_scene_buffer_set_opacity(es->node, menu_opacity(es));
		if (es->title)
			wlr_scene_buffer_set_opacity(es->title, menu_opacity(es));
	}
}

static void eMapSurface(WMBackend *b, WMSurface *s, Bool mapped)
{
	struct embed_surface *es = ES(s);

	(void)b;
	wl_list_remove(&es->link);
	wl_list_init(&es->link);
	if (mapped) {
		if (!es->placed)
			place(es);
		wl_list_insert(&embed.surfaces, &es->link);
		wlr_scene_node_raise_to_top(&es->node->node);
		if (es->title)
			wlr_scene_node_raise_to_top(&es->title->node);
		wlr_scene_buffer_set_opacity(es->node, menu_opacity(es));
	} else if (embed.pointer_over == es) {
		embed.pointer_over = NULL;
		embed.uncovered = true;
	}
	wlr_scene_node_set_enabled(&es->node->node, mapped);
	if (es->title)
		wlr_scene_node_set_enabled(&es->title->node, mapped && es->title_h > 0);
	wake(NULL);	/* painted at once */
}

static void eRaiseSurface(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = ES(s);

	(void)b;
	wlr_scene_node_raise_to_top(&es->node->node);
	if (es->title)
		wlr_scene_node_raise_to_top(&es->title->node);
}

static void eLowerSurface(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = ES(s);

	(void)b;
	if (es->title)
		wlr_scene_node_lower_to_bottom(&es->title->node);
	wlr_scene_node_lower_to_bottom(&es->node->node);
}

/* the level: a torn off menu lowered (Mod+double click on its title) goes under the windows */
static void eUpdateInfo(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = ES(s);
	struct wlr_scene_tree *tree;

	(void)b;
	if (es == NULL)
		return;
	tree = s->kind == WMSurfaceMenu && s->level < WMSubmenuWindowLevel ? embed.server->menus_low :
		embed.server->menus;
	if (es->node->node.parent != tree) {
		wlr_scene_node_reparent(&es->node->node, tree);
		wlr_scene_node_raise_to_top(&es->node->node);
		if (es->title)
			wlr_scene_node_reparent(&es->title->node, tree);
	}
	/* the title and the style are known now */
	paint_title(es, s->width);
}

static void ePresent(WMBackend *b, WMSurface *s, WMRect damage)
{
	struct wlr_buffer *buffer;

	(void)b;
	(void)damage;
	buffer = frame_buffer_from_pixels(s->pixels, (int)s->pixelWidth, (int)s->pixelHeight, s->stride * 4);
	if (buffer == NULL)
		return;
	wlr_scene_buffer_set_buffer(ES(s)->node, buffer);
	wlr_buffer_drop(buffer);
}

static void eSetCursor(WMBackend *b, WMSurface *s, WMCursorShape cursor)
{
	(void)b;
	(void)s;
	(void)cursor;
}

static void eBell(WMBackend *b)
{
	(void)b;
}

static Bool eDispatch(WMBackend *b, int timeout)
{
	(void)b;
	(void)timeout;
	return False;	/* input comes from the compositor */
}

/* the surface follows the pointer until the button comes up (a torn off menu by its title) */
static void eBeginMove(WMBackend *b, WMSurface *s)
{
	struct embed_surface *es = ES(s);

	(void)b;
	if (es == NULL)
		return;
	embed.moving = es;
	embed.move_dx = (int)embed.server->cursor->x - es->node->node.x;
	embed.move_dy = (int)embed.server->cursor->y - es->node->node.y;
}

static const WMBackendOps embedOps = {
	"embedded",
	eDestroy,
	eScreenSize,
	eCreateSurface,
	eDestroySurface,
	eResizeSurface,
	eMoveSurface,
	eMapSurface,
	eRaiseSurface,
	eLowerSurface,
	eUpdateInfo,
	ePresent,
	eSetCursor,
	eBell,
	eDispatch,
	NULL,	/* pendingEvents: the compositor may always bring more */
	NULL, NULL, NULL,	/* selections: later, through the seat */
	NULL,	/* grabScreenColor */
	eBeginMove,	/* torn off menus dragged by their title */
	NULL,	/* inhibitShortcuts: the compositor is us */
	NULL,	/* startDrag */
	NULL,	/* outputCount: the compositor's own menus need none */
	eOutputArea,	/* menus stay on the monitor they open on */
	NULL,	/* textInput: the compositor's own menus have no text fields */
	NULL,	/* setActivationToken: they are the compositor's own */
	NULL	/* surfaceBusy: painted into the scene at once */
};

/* timers, idle handlers, pending repaints of libwings */
static void uncover(void);

void embed_run(void)
{
	if (embed.screen == NULL)
		return;
	embed.running++;
	WMProcessEvents(embed.screen, 0);
	if (embed.uncovered && embed.running == 1) {
		uncover();
		WMProcessEvents(embed.screen, 0);
	}
	if (--embed.running == 0)
		tick_update();
}

static int tick(void *data)
{
	(void)data;
	embed_run();
	return 0;
}

static void run_idle(void *data)
{
	(void)data;
	embed.idle = NULL;	/* an idle source runs once */
	embed_run();
}

/* libwings has work: a run once the events at hand are handled (what it did meanwhile in one go) */
static void wake(void *data)
{
	(void)data;
	if (embed.running || embed.idle || embed.server == NULL)
		return;
	embed.idle = wl_event_loop_add_idle(wl_display_get_event_loop(embed.server->display), run_idle, NULL);
}

WMScreen *embed_create_screen(struct wm_server *server)
{
	WMBackend *b = calloc(1, sizeof(WMBackend));

	embed.server = server;
	wl_list_init(&embed.surfaces);
	b->ops = &embedOps;
	embed.screen = WMCreateScreen(b);
	embed.tick = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), tick, NULL);
	WMSetEventLoopWakeup(wake, NULL);
	wake(NULL);	/* what creating the screen left to do */
	return embed.screen;
}

void embed_output_changed(void)
{
	if (embed.screen)
		WMScreenSizeChanged(embed.screen);
}

/* --- input ------------------------------------------------------------------ */

static struct embed_surface *grabbing(void)
{
	struct embed_surface *es;

	wl_list_for_each(es, &embed.surfaces, link)
		if (es->surface->kind == WMSurfacePopup)
			return es;
	/* a modal panel (the confirmation of Kill) has them too */
	wl_list_for_each(es, &embed.surfaces, link)
		if ((es->surface->kind == WMSurfaceToplevel || es->surface->kind == WMSurfacePanel) &&
		    es->surface->level >= WMModalPanelWindowLevel)
			return es;
	return NULL;
}

static struct embed_surface *surface_at(double lx, double ly)
{
	double sx, sy;
	struct wlr_scene_node *node;
	struct embed_surface *es;

	/* none of ours at the point (the pointer over the windows): no look at the whole scene */
	wl_list_for_each(es, &embed.surfaces, link)
		if (wlr_scene_node_at(&es->node->node, lx, ly, &sx, &sy) ||
		    (es->title && wlr_scene_node_at(&es->title->node, lx, ly, &sx, &sy)))
			break;
	if (&es->link == &embed.surfaces)
		return NULL;
	/* the whole scene: a lowered menu under a window is the window's there */
	node = wlr_scene_node_at(&embed.server->scene->tree.node, lx, ly, &sx, &sy);
	if (node == NULL)
		return NULL;
	wl_list_for_each(es, &embed.surfaces, link)
		if (&es->node->node == node || (es->title && &es->title->node == node))
			return es;
	return NULL;
}

/* a popup open: everything is ours until it closes */
bool embed_has_grab(void)
{
	return grabbing() != NULL;
}

static void send(struct embed_surface *es, int type, unsigned button, uint32_t time)
{
	struct wm_server *server = embed.server;
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = es->surface->view;
	ev.time = time;
	ev.x_root = (int)server->cursor->x;
	ev.y_root = (int)server->cursor->y;
	ev.x = ev.x_root - es->node->node.x;
	ev.y = ev.y_root - es->node->node.y;
	ev.button = button;
	ev.state = embed.buttons;
	{
		/* the modifiers held: Mod+double click lowers a torn off menu */
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
		uint32_t mods = kb ? wlr_keyboard_get_modifiers(kb) : 0;

		ev.state |= ((mods & WLR_MODIFIER_SHIFT) ? ShiftMask : 0) | ((mods & WLR_MODIFIER_CTRL) ? ControlMask : 0) |
			((mods & WLR_MODIFIER_ALT) ? Mod1Mask : 0) | ((mods & WLR_MODIFIER_LOGO) ? Mod4Mask : 0);
	}
	WMHandleEvent(&ev);
}

/* its close button clicked: as the close button of a frame (WMSetWindowCloseAction) */
static void send_close(struct embed_surface *es)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = ClientMessage;
	ev.window = es->surface->view;
	ev.detail = WMWindowCloseRequest;
	WMHandleEvent(&ev);
}

/*
 * The left button on the title bar of a window of ours: on its close button
 * it is held there until released, elsewhere the window follows the pointer.
 * libwings sees none of it. True when taken.
 */
static bool title_press(struct embed_surface *es)
{
	struct wlr_cursor *cursor = embed.server->cursor;
	int area = title_area(es);

	if (area == WMDecoAreaContent)
		return false;
	wlr_scene_node_raise_to_top(&es->node->node);
	wlr_scene_node_raise_to_top(&es->title->node);
	if (area == WMDecoAreaClose) {
		embed.closing = es;
		es->close_pressed = 1;
		paint_title(es, es->surface->width);
		return true;
	}
	embed.moving = es;
	embed.moving_title = true;
	embed.move_dx = (int)cursor->x - es->node->node.x;
	embed.move_dy = (int)cursor->y - es->node->node.y;
	return true;
}

static unsigned button_of(uint32_t code)
{
	switch (code) {
	case 0x110:	/* BTN_LEFT */
		return Button1;
	case 0x112:	/* BTN_MIDDLE */
		return Button2;
	case 0x111:	/* BTN_RIGHT */
		return Button3;
	default:
		return 0;
	}
}

/*
 * A surface closed with the pointer over it (a submenu, its menu under
 * it): the one there now has the pointer, and hears when it leaves.
 */
static void uncover(void)
{
	struct embed_surface *es;
	struct timespec now;

	embed.uncovered = false;
	if (embed.pointer_over || embed.moving || embed.pressed)
		return;
	es = grabbing();
	if (es == NULL)
		es = surface_at(embed.server->cursor->x, embed.server->cursor->y);
	if (es == NULL)
		return;
	clock_gettime(CLOCK_MONOTONIC, &now);
	embed.pointer_over = es;
	send(es, EnterNotify, 0, (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000));
}

/*
 * The pointer moved or a button changed: true when one of our surfaces
 * took it (the clients see nothing of it then).
 */
bool embed_pointer(int type, uint32_t code, uint32_t time)
{
	struct wm_server *server = embed.server;
	struct embed_surface *target = grabbing();
	unsigned button = code ? button_of(code) : 0;

	/* a torn off menu dragged by its title */
	if (embed.moving) {
		if (type == MotionNotify) {
			WMMoveView(embed.moving->surface->view, (int)server->cursor->x - embed.move_dx,
				   (int)server->cursor->y - embed.move_dy);
			embed_run();
			return true;
		}
		if (type == ButtonRelease) {
			struct embed_surface *es = embed.moving;
			bool by_title = embed.moving_title;

			embed.moving = NULL;
			embed.moving_title = false;
			embed.pressed = NULL;
			embed.buttons = 0;
			if (!by_title)
				send(es, ButtonRelease, button, time);
			embed_run();
			return true;
		}
	}
	/* a title bar's close button held: closes when let go over it */
	if (embed.closing) {
		if (type == ButtonRelease) {
			struct embed_surface *es = embed.closing;
			bool over = title_area(es) == WMDecoAreaClose;

			embed.closing = NULL;
			es->close_pressed = 0;
			paint_title(es, es->surface->width);
			if (over)
				send_close(es);
			embed_run();
		}
		return true;
	}
	if (target == NULL)
		target = embed.pressed;	/* the button still down since it went down on it */
	if (target == NULL)
		target = surface_at(server->cursor->x, server->cursor->y);
	if (target != embed.pointer_over) {
		if (embed.pointer_over)
			send(embed.pointer_over, LeaveNotify, 0, time);
		embed.pointer_over = target;
		if (target)
			send(target, EnterNotify, 0, time);
	}
	if (target == NULL) {
		if (type == ButtonRelease && button)
			embed.buttons &= ~(Button1Mask << (button - 1));
		return false;
	}
	if (type == ButtonPress && button == 0)
		return true;	/* buttons libwings does not know */
	if (type == ButtonPress && button == Button1 && title_press(target))
		return true;
	if (button) {
		if (type == ButtonPress) {
			embed.buttons |= Button1Mask << (button - 1);
			embed.pressed = target;
		}
	}
	send(target, type, button, time);
	if (button && type == ButtonRelease) {
		embed.buttons &= ~(Button1Mask << (button - 1));
		if (embed.buttons == 0)
			embed.pressed = NULL;
	}
	embed_run();
	return true;
}

/*
 * The wheel, or two fingers on the touchscreen (touch.c), over one of our
 * surfaces: what scrolls there (a menu past the screen: WMScrollViewAt)
 * moves by its pixels, positive what is further down or right coming.
 * While a popup is open the wheel is ours wherever it is. True when taken.
 */
bool embed_axis(bool vertical, double delta)
{
	struct wm_server *server = embed.server;
	struct embed_surface *es = surface_at(server->cursor->x, server->cursor->y);
	static double rest[2];
	int axis = vertical ? 1 : 0, d;

	if (es == NULL)
		return grabbing() != NULL;
	rest[axis] += delta;
	d = (int)rest[axis];
	rest[axis] -= d;
	if (d != 0) {
		int x = (int)server->cursor->x - es->node->node.x, y = (int)server->cursor->y - es->node->node.y;

		WMScrollViewAt(es->surface->view, x, y, vertical ? 0 : d, vertical ? d : 0);
		embed_run();
	}
	return true;
}

/* a key while a popup is open: true when taken */
bool embed_key(xkb_keysym_t sym, const char *text, bool pressed, uint32_t mods, uint32_t time)
{
	struct embed_surface *target = grabbing();
	WMEvent ev;

	if (target == NULL)
		return false;
	memset(&ev, 0, sizeof(ev));
	ev.type = pressed ? KeyPress : KeyRelease;
	ev.window = target->surface->view;
	ev.time = time;
	ev.keysym = sym;
	ev.state = embed.buttons | ((mods & WLR_MODIFIER_SHIFT) ? ShiftMask : 0) |
		((mods & WLR_MODIFIER_CTRL) ? ControlMask : 0) | ((mods & WLR_MODIFIER_ALT) ? Mod1Mask : 0) |
		((mods & WLR_MODIFIER_LOGO) ? Mod4Mask : 0);
	if (text)
		strncpy(ev.text, text, sizeof(ev.text) - 1);
	WMHandleEvent(&ev);
	embed_run();
	return true;
}
