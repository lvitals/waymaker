/*
 * shake.c -- the pointer found by shaking the mouse
 *
 *   ShakeCursor (NO), ShakeCursorSize (3.0: the most the pointer grows,
 *   1.5 to 6 times its size), ShakeCursorStrokes (2.5: how many times it
 *   goes one way and back within half a second, 2.5 to 8; a circle is
 *   2.2), ShakeCursorSpeed (500 pixels a second at least),
 *   ShakeCursorAmplitude (30 pixels at least across).
 *
 * The positions of the last half second are kept. A shake is a path that
 * is long for the room it takes: its length is ShakeCursorStrokes times
 * the diagonal of the box around it or more (a line, even a curved one, is
 * about one, a circle a little over two), it turns back at least twice,
 * it is fast and wide enough. While it lasts the pointer grows with every
 * stroke, up to ShakeCursorSize; half a second after it stops, it goes back
 * to its size. Both are animated at the refresh of the monitor it is on
 * (DisableAnimations: at once).
 *
 * The bigger pointer is the image of the same name from the cursor theme
 * loaded at the largest size it can take (once, when it is first shaken),
 * shown at a scale: the images are never drawn again here. An image of the
 * client's own (wl_pointer.set_cursor) cannot be enlarged: the default one
 * takes its place while it is bigger. A hidden pointer (a game) is not
 * shown, nor is one dragging (a button held).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/xcursor.h>

#include <WINGs/WINGs.h>

#define WINDOW_MS 500	/* the positions looked at */
#define SAMPLE_MS 8	/* closer motions (a fast mouse): the last one replaces the one before */
#define SAMPLES 64	/* more than WINDOW_MS / SAMPLE_MS */
#define SETTLE_MS 500	/* no shake so long: back to its size */
#define GROW_MS 120
#define SHRINK_MS 300
#define GAIN 0.5	/* what one stroke more adds to the size */
#define TURN 2.0	/* pixels the pointer must go the other way for a turn to count */

struct sample {
	double x, y;
	uint32_t t;
};

static struct {
	struct wm_server *server;
	bool enabled;
	double most, strokes, speed, amplitude;	/* the preferences */
	struct sample s[SAMPLES];
	int first, count;
	double size, target;	/* the scale now, and where it goes */
	double from;	/* the scale where the animation started */
	long long start;	/* when, in ms */
	int duration;
	struct wl_event_source *frame, *settle;
	struct wlr_xcursor_theme *theme;	/* the big images */
	int themeSize;
} sh = { .size = 1.0, .target = 1.0 };

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double number(const char *key, double fallback, double min, double max)
{
	const char *s = defaults_string(key, NULL);
	double v = s && *s ? atof(s) : fallback;

	return v < min ? min : v > max ? max : v;
}

/* the largest scale of the monitors: the big images as sharp there as the others */
static double largest_scale(void)
{
	struct wm_output *o;
	double scale = 1.0;

	wl_list_for_each(o, &sh.server->outputs, link)
		if (o->wlr_output->scale > scale)
			scale = o->wlr_output->scale;
	return scale;
}

static void drop_theme(void)
{
	if (sh.theme)
		wlr_xcursor_theme_destroy(sh.theme);
	sh.theme = NULL;
	sh.themeSize = 0;
}

/* the theme at the size the largest pointer has on the sharpest monitor */
static bool load_theme(void)
{
	struct wlr_xcursor_manager *mgr = sh.server->cursor_mgr;
	int size = (int)ceil(mgr->size * sh.most * largest_scale());

	if (sh.theme && sh.themeSize == size)
		return true;
	drop_theme();
	sh.theme = wlr_xcursor_theme_load(mgr->name, size);
	sh.themeSize = sh.theme ? size : 0;
	return sh.theme != NULL;
}

static struct wlr_xcursor *find(struct wlr_xcursor_theme *theme, const char *name)
{
	struct wlr_xcursor *c = theme ? wlr_xcursor_theme_get_cursor(theme, name ? name : "default") : NULL;

	return c ? c : theme ? wlr_xcursor_theme_get_cursor(theme, "default") : NULL;
}

bool shake_magnified(void)
{
	return sh.size > 1.001;
}

/*
 * The pointer at its scale now, the image `name` (NULL: the client's own,
 * its own picture made larger: the same pointer, not another); false when
 * it is at its size, nothing done.
 */
bool shake_show(struct wm_server *server, const char *name)
{
	struct wlr_xcursor_manager *mgr = server->cursor_mgr;
	struct wlr_xcursor *big, *usual;
	struct wlr_xcursor_image *img, *ref;
	struct wlr_surface *own;
	int32_t hx = 0, hy = 0;
	float scale;

	if (name == NULL && input_cursor_hidden())
		return false;
	if (name == NULL && shake_magnified() && (own = input_client_cursor(&hx, &hy)) != NULL && own->buffer) {
		/* its buffer drawn sh.size times as large, its hot spot with it */
		int32_t bufferScale = own->current.scale > 0 ? own->current.scale : 1;

		wlr_cursor_set_buffer(server->cursor, &own->buffer->base, (int32_t)lround(hx * sh.size),
				      (int32_t)lround(hy * sh.size), (float)(bufferScale / sh.size));
		return true;
	}
	if (!shake_magnified() || !load_theme() || !wlr_xcursor_manager_load(mgr, 1))
		return false;
	big = find(sh.theme, name);
	usual = wlr_xcursor_manager_get_xcursor(mgr, big ? big->name : "default", 1);
	if (big == NULL || usual == NULL)
		return false;
	img = big->images[0];
	ref = usual->images[0];
	/* as many of its pixels in a pixel of the layout as make it `size` times the usual one */
	scale = (float)((double)img->width / ((double)ref->width * sh.size));
	wlr_cursor_set_buffer(server->cursor, wlr_xcursor_image_get_buffer(img), (int32_t)lround(img->hotspot_x / scale),
			      (int32_t)lround(img->hotspot_y / scale), scale);
	return true;
}

static void forget_path(void)
{
	sh.first = sh.count = 0;
}

/* the delay between two frames on the monitor the pointer is on */
static int frame_delay(void)
{
	struct wlr_output *out = wlr_output_layout_output_at(sh.server->output_layout, sh.server->cursor->x,
							     sh.server->cursor->y);

	return out && out->refresh > 0 ? (int)WMAX(1, 1000000 / out->refresh) : 16;
}

static void show_size(double size)
{
	bool was = shake_magnified();

	sh.size = size;
	if (shake_magnified())
		shake_show(sh.server, input_cursor_name());
	else if (was)
		input_restore_cursor(sh.server);
}

static int step(void *data)
{
	double p, e;

	(void)data;
	p = sh.duration > 0 ? (double)(now_ms() - sh.start) / sh.duration : 1.0;
	if (p >= 1.0) {
		show_size(sh.target);
		return 0;
	}
	e = 1.0 - pow(1.0 - p, 3);	/* fast, then slower: ease out */
	show_size(sh.from + (sh.target - sh.from) * e);
	wl_event_source_timer_update(sh.frame, frame_delay());
	return 0;
}

/* toward `target`, from the size it has now */
static void animate(double target, int duration)
{
	sh.target = target;
	if (fabs(target - sh.size) < 0.001) {
		wl_event_source_timer_update(sh.frame, 0);
		return;
	}
	if (!effects_enabled()) {
		wl_event_source_timer_update(sh.frame, 0);
		show_size(target);
		return;
	}
	sh.from = sh.size;
	sh.start = now_ms();
	sh.duration = duration;
	step(NULL);
}

static int settled(void *data)
{
	(void)data;
	forget_path();
	animate(1.0, SHRINK_MS);
	return 0;
}

/* along one axis: a turn is TURN pixels at least the other way since the last one */
static void turn(double d, double *run, double *dir, int *turns)
{
	if (d == 0)
		return;
	*run = (d > 0) == (*run > 0) ? *run + d : d;
	if (fabs(*run) >= TURN && (*dir == 0 || (*run > 0) != (*dir > 0))) {
		*turns += *dir != 0;
		*dir = *run;
	}
}

/* the path of the last WINDOW_MS a shake: how much it is one (its length in diagonals), else 0 */
static double shaken(double *across)
{
	double len = 0, minX, maxX, minY, maxY, diag, dirX = 0, dirY = 0, runX = 0, runY = 0;
	int i, turnsX = 0, turnsY = 0;
	const struct sample *a = &sh.s[sh.first], *b;
	uint32_t span;

	if (sh.count < 4)
		return 0;
	minX = maxX = a->x;
	minY = maxY = a->y;
	for (i = 1; i < sh.count; i++) {
		double dx, dy;

		b = &sh.s[(sh.first + i) % SAMPLES];
		dx = b->x - a->x;
		dy = b->y - a->y;
		len += sqrt(dx * dx + dy * dy);
		minX = fmin(minX, b->x);
		maxX = fmax(maxX, b->x);
		minY = fmin(minY, b->y);
		maxY = fmax(maxY, b->y);
		turn(dx, &runX, &dirX, &turnsX);
		turn(dy, &runY, &dirY, &turnsY);
		a = b;
	}
	span = sh.s[(sh.first + sh.count - 1) % SAMPLES].t - sh.s[sh.first].t;
	diag = sqrt((maxX - minX) * (maxX - minX) + (maxY - minY) * (maxY - minY));
	*across = diag;
	if (span == 0 || diag < sh.amplitude || len * 1000.0 / span < sh.speed || WMAX(turnsX, turnsY) < 2)
		return 0;
	return len / diag >= sh.strokes ? len / diag : 0;
}

void shake_motion(struct wm_server *server, uint32_t time)
{
	struct sample *last;
	double x = server->cursor->x, y = server->cursor->y, ratio, across, stroke, target;
	const struct sample *prev;

	if (!sh.enabled)
		return;
	/* dragging, or the pointer hidden by its client: not a shake */
	if (server->seat->pointer_state.button_count > 0 || input_cursor_hidden()) {
		forget_path();
		return;
	}
	last = sh.count ? &sh.s[(sh.first + sh.count - 1) % SAMPLES] : NULL;
	if (last && (time < last->t || time - last->t > WINDOW_MS)) {
		forget_path();	/* a pause, or another clock */
		last = NULL;
	}
	if (last && time - last->t < SAMPLE_MS && sh.count > 1) {
		last->x = x;
		last->y = y;
		last->t = time;
	} else {
		if (sh.count == SAMPLES) {
			sh.first = (sh.first + 1) % SAMPLES;
			sh.count--;
		}
		last = &sh.s[(sh.first + sh.count++) % SAMPLES];
		*last = (struct sample){ x, y, time };
	}
	while (sh.count > 1 && time - sh.s[sh.first].t > WINDOW_MS) {
		sh.first = (sh.first + 1) % SAMPLES;
		sh.count--;
	}
	ratio = shaken(&across);
	if (ratio <= 0)
		return;
	/* the size grows with every stroke more: this motion's part of the diagonal; the first time
	 * a little bigger at once */
	prev = &sh.s[(sh.first + sh.count - 2) % SAMPLES];
	stroke = hypot(x - prev->x, y - prev->y) / across;
	target = WMAX(sh.target, 1.0 + GAIN * (ratio - sh.strokes + 1.0)) + GAIN * stroke;
	target = WMIN(target, sh.most);
	if (target > sh.target + 0.001)
		animate(target, GROW_MS);
	wl_event_source_timer_update(sh.settle, SETTLE_MS);
}

/* another theme or size of the pointer: the big images loaded again from it, the pointer enlarged shown with them */
void shake_theme_changed(struct wm_server *server)
{
	drop_theme();
	if (shake_magnified())
		shake_show(server, input_cursor_name());
}

void shake_apply(struct wm_server *server)
{
	double most = number("ShakeCursorSize", 3.0, 1.5, 6.0);

	sh.server = server;
	sh.enabled = defaults_bool("ShakeCursor", false);
	sh.strokes = number("ShakeCursorStrokes", 2.5, 2.5, 8.0);
	sh.speed = number("ShakeCursorSpeed", 500.0, 0.0, 100000.0);
	sh.amplitude = number("ShakeCursorAmplitude", 30.0, 1.0, 10000.0);
	if (most != sh.most || !sh.enabled)
		drop_theme();	/* loaded again at its new size when it is next shaken */
	sh.most = most;
	forget_path();
	if (!sh.enabled || sh.target > sh.most) {
		if (sh.settle)
			wl_event_source_timer_update(sh.settle, 0);
		if (sh.frame) {
			wl_event_source_timer_update(sh.frame, 0);
			sh.target = WMIN(sh.target, sh.enabled ? sh.most : 1.0);
			show_size(sh.target);
		}
	}
}

void shake_init(struct wm_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	sh.server = server;
	sh.frame = wl_event_loop_add_timer(loop, step, NULL);
	sh.settle = wl_event_loop_add_timer(loop, settled, NULL);
	shake_apply(server);
}

void shake_finish(void)
{
	if (sh.frame)
		wl_event_source_remove(sh.frame);
	if (sh.settle)
		wl_event_source_remove(sh.settle);
	sh.frame = sh.settle = NULL;
	drop_theme();
}
