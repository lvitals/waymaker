/*
 * effects.c -- Window Maker's iconification animations on the screen
 *
 * A window miniaturized goes to its icon (its application's tile in the
 * Dock, the Workspaces Dock or the icon yard) as an outline, and comes back
 * from it the same way; a new window may grow from its middle
 * (WindowBirthZoom). Everything but the scene is libwings' (WEffects.h):
 * the motion (Zoom, Twist, Flip, None or random, as IconificationStyle
 * says; DisableAnimations: none), and the pieces each frame is shown in.
 *
 * Window Maker draws the outlines with XOR on the root window; here they
 * are white lines over a dark shadow, over every window: a straight piece
 * is two rectangles of the scene, a slanted one a small buffer libwings
 * draws, so a frame never uploads a window sized image.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <WINGs/WEffects.h>

#define MAX_RUNNING 8
#define LINE 0xffffffffu	/* premultiplied ARGB */
#define SHADOW 0x80000000u

static const float line_color[4] = { 1, 1, 1, 1 };
static const float shadow_color[4] = { 0, 0, 0, 0.5f };

struct running {
	bool used;
	WMIconifyAnimation anim;
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;
	void (*done)(void *data);
	void *data;
};

static struct {
	struct wm_server *server;
	struct running running[MAX_RUNNING];
	unsigned seed;
	WMEffectPiece pieces[WMEFFECT_MAX_PIECES];
} fx;

static void rect(struct wlr_scene_tree *tree, int x, int y, int w, int h, const float color[4])
{
	struct wlr_scene_rect *r;

	if (w <= 0 || h <= 0)
		return;
	r = wlr_scene_rect_create(tree, w, h, color);
	if (r)
		wlr_scene_node_set_position(&r->node, x, y);
}

static void piece(struct wlr_scene_tree *tree, const WMEffectPiece *p)
{
	uint32_t pixels[(WMEFFECT_PIECE + 3) * (WMEFFECT_PIECE + 3)];
	struct wlr_buffer *buffer;
	struct wlr_scene_buffer *node;

	if (p->straight) {
		rect(tree, p->x + 1, p->y + 1, p->width, p->height, shadow_color);
		rect(tree, p->x, p->y, p->width, p->height, line_color);
		return;
	}
	if (p->width * p->height > (int)(sizeof(pixels) / 4))
		return;
	memset(pixels, 0, (size_t)p->width * (size_t)p->height * 4);
	WMEffectDrawPiece(p, pixels, (size_t)p->width * 4, LINE, SHADOW);
	buffer = frame_buffer_from_pixels(pixels, p->width, p->height, (size_t)p->width * 4);
	if (buffer == NULL)
		return;
	node = wlr_scene_buffer_create(tree, buffer);
	wlr_buffer_drop(buffer);
	if (node)
		wlr_scene_node_set_position(&node->node, p->x, p->y);
}

static void draw(struct running *r, const WMEffectShape *shape)
{
	int i, n;

	if (r->tree)
		wlr_scene_node_destroy(&r->tree->node);
	r->tree = wlr_scene_tree_create(fx.server->overlay);
	if (r->tree == NULL)
		return;
	n = WMEffectShapePieces(shape, fx.pieces, WMEFFECT_MAX_PIECES);
	for (i = 0; i < n; i++)
		piece(r->tree, &fx.pieces[i]);
}

static void finish(struct running *r)
{
	void (*done)(void *) = r->done;
	void *data = r->data;

	if (r->tree)
		wlr_scene_node_destroy(&r->tree->node);
	r->tree = NULL;
	if (r->timer)
		wl_event_source_remove(r->timer);
	r->timer = NULL;
	r->used = false;
	r->done = NULL;
	r->data = NULL;
	if (done)
		done(data);
}

static int step(void *data)
{
	struct running *r = data;
	WMEffectShape shape;

	if (!WMIconifyAnimationStep(&r->anim, &shape)) {
		finish(r);
		return 0;
	}
	draw(r, &shape);
	wl_event_source_timer_update(r->timer, r->anim.delay);
	return 0;
}

static WMRect to_rect(const struct wlr_box *b)
{
	WMRect r;

	r.pos.x = b->x;
	r.pos.y = b->y;
	r.size.width = b->width > 0 ? (unsigned)b->width : 1;
	r.size.height = b->height > 0 ? (unsigned)b->height : 1;
	return r;
}

bool effects_enabled(void)
{
	return !defaults_bool("DisableAnimations", false);
}

void effects_init(struct wm_server *server)
{
	fx.server = server;
	fx.seed = (unsigned)time(NULL);
}

bool effects_iconify(const struct wlr_box *from, const struct wlr_box *to, void (*done)(void *data), void *data)
{
	WMIconifyStyle style = WMIconifyStyleFromName(defaults_string("IconificationStyle", "Zoom"));
	struct running *r = NULL;
	int i;

	if (fx.server == NULL || !effects_enabled())
		return false;
	for (i = 0; i < MAX_RUNNING && r == NULL; i++)
		if (!fx.running[i].used)
			r = &fx.running[i];
	if (r == NULL || !WMIconifyAnimationStart(&r->anim, style, to_rect(from), to_rect(to), &fx.seed))
		return false;
	/* IconSlideSpeed: Window Maker's timing at fast, slower or quicker frames otherwise */
	r->anim.delay = (int)(r->anim.delay * WMAnimationSpeedScale(defaults_string("IconSlideSpeed", "fast")) + 0.5f);
	if (r->anim.delay < 1)
		r->anim.delay = 1;
	r->timer = wl_event_loop_add_timer(wl_display_get_event_loop(fx.server->display), step, r);
	if (r->timer == NULL)
		return false;
	r->used = true;
	r->done = done;
	r->data = data;
	step(r);
	return true;
}

/* the window behind data went away: its animation ends, without calling back */
void effects_forget(void *data)
{
	int i;

	for (i = 0; i < MAX_RUNNING; i++)
		if (fx.running[i].used && fx.running[i].data == data) {
			fx.running[i].done = NULL;
			finish(&fx.running[i]);
		}
}

void effects_birth(const struct wlr_box *frame)
{
	WMRect b = WMWindowBirthBox(to_rect(frame));
	struct wlr_box from = { b.pos.x, b.pos.y, (int)b.size.width, (int)b.size.height };

	if (defaults_bool("WindowBirthZoom", false))
		effects_iconify(&from, frame, NULL, NULL);
}
