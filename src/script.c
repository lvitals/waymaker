/*
 * script.c -- the compositor driven by a script (tests, bug reports)
 *
 *   waymaker --script FILE
 *
 * Off screen (the headless backend and the pixman renderer, as
 * --screenshot), with a keyboard and a pointer of its own whose events go
 * through the same paths as real devices: key bindings, the frames,
 * focus, grabs, the clients. One command per line, '#' starts a comment:
 *
 *   wait MS                 let time pass (clients draw, animations run)
 *   spawn COMMAND...        run a program inside (sh -c)
 *   waitwindow [MS]         until the window of the last program spawned is
 *                           shown and has come forward with its launch token
 *                           (xdg-activation), at most MS (5000) milliseconds
 *   move X Y                the pointer to layout coordinates
 *   rmove DX DY             the pointer moved by DX, DY, as a mouse does (in steps
 *                           of at most 20 pixels)
 *   press [left|right|middle]   release [...]   click [...]
 *   tap X Y                 a finger on a touchscreen at X, Y, and up
 *   touchdown ID X Y        finger ID down at X, Y (a touchscreen)
 *   touchmove ID X Y        finger ID moved to X, Y
 *   touchup ID              finger ID up
 *   wheel N                 N notches of the mouse wheel (positive down, negative up)
 *   swipe D                 two fingers on a touchpad, D pixels (positive down)
 *   keydown NAME            hold a key (xkb names: Alt_L, Tab, Return, a...)
 *   keyup NAME
 *   key COMBO               press and release, e.g. alt+Tab, ctrl+shift+q
 *   type TEXT               letters, digits and spaces, one key each
 *   replug                  the keyboard unplugged and plugged in again (as
 *                           coming back from another virtual terminal: the
 *                           seat without a keyboard for a moment)
 *   unplug NAME             the monitor of that connector (HEADLESS-1) unplugged
 *   plug [WxH]              another monitor plugged in (the next HEADLESS-N)
 *   screenshot FILE [N]     the first output (or the Nth) as PNG
 *   windows                 one line per window on stdout: stacking order,
 *                           title, app_id, frame position, size, state
 *   echo TEXT               a line on stdout
 *   quit
 *
 * The script ends Waymaker after its last line.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/util/log.h>

#define MAX_LINES 4096

static struct {
	struct wm_server *server;
	char **lines;
	int count, next;
	struct wl_event_source *timer;
	struct wlr_keyboard keyboard;
	struct wlr_pointer pointer;
	uint32_t time;
	int mapped_at_spawn;	/* the windows mapped when the last program was started */
	int pending_at_spawn;	/* the launch tokens not handed back then, its own not counted */
	int window_wait;	/* waitwindow: milliseconds left; 0: not waiting */
} script;

static const struct wlr_keyboard_impl keyboard_impl = { .name = "waymaker-script-keyboard" };
static const struct wlr_pointer_impl pointer_impl = { .name = "waymaker-script-pointer" };

static uint32_t now_ms(void)
{
	/* the script's own clock: distinct, increasing event times */
	return script.time += 10;
}

/* the keycode (evdev) that types a keysym at level 0 or 1 of the keymap */
static bool keycode_of(const char *name, uint32_t *keycode)
{
	struct xkb_keymap *keymap = script.keyboard.keymap;
	xkb_keysym_t want = xkb_keysym_from_name(name, XKB_KEYSYM_NO_FLAGS);
	xkb_keycode_t k;

	if (want == XKB_KEY_NoSymbol)
		want = xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE);
	if (want == XKB_KEY_NoSymbol || keymap == NULL)
		return false;
	for (k = xkb_keymap_min_keycode(keymap); k <= xkb_keymap_max_keycode(keymap); k++) {
		xkb_level_index_t level;

		for (level = 0; level < 2; level++) {
			const xkb_keysym_t *syms;
			int n = xkb_keymap_key_get_syms_by_level(keymap, k, 0, level, &syms), i;

			for (i = 0; i < n; i++)
				if (syms[i] == want) {
					*keycode = k - 8;
					return true;
				}
		}
	}
	return false;
}

static void send_key(const char *name, bool pressed)
{
	struct wlr_keyboard_key_event event = { 0 };
	uint32_t keycode;

	if (!keycode_of(name, &keycode)) {
		fprintf(stderr, "waymaker script: unknown key %s\n", name);
		return;
	}
	event.time_msec = now_ms();
	event.keycode = keycode;
	event.update_state = true;
	event.state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
	wlr_keyboard_notify_key(&script.keyboard, &event);
}

static const char *modifier_key(const char *word)
{
	static const struct {
		const char *word, *key;
	} mods[] = { { "alt", "Alt_L" }, { "ctrl", "Control_L" }, { "control", "Control_L" },
		     { "shift", "Shift_L" }, { "super", "Super_L" }, { "logo", "Super_L" } };
	size_t i;

	for (i = 0; i < sizeof(mods) / sizeof(mods[0]); i++)
		if (strcasecmp(word, mods[i].word) == 0)
			return mods[i].key;
	return NULL;
}

/* alt+Tab: the modifiers down, the key down and up, the modifiers up */
static void send_combo(char *combo)
{
	const char *held[8];
	int n = 0, i;
	char *part = strtok(combo, "+"), *last = NULL;

	while (part) {
		const char *mod = modifier_key(part);
		char *next = strtok(NULL, "+");

		if (mod && next && n < 8) {
			held[n++] = mod;
			send_key(mod, true);
		} else {
			last = part;
		}
		part = next;
	}
	if (last) {
		send_key(last, true);
		send_key(last, false);
	}
	for (i = n - 1; i >= 0; i--)
		send_key(held[i], false);
}

static uint32_t button_code(const char *name)
{
	if (name && strcmp(name, "right") == 0)
		return 0x111;	/* BTN_RIGHT */
	if (name && strcmp(name, "middle") == 0)
		return 0x112;	/* BTN_MIDDLE */
	return 0x110;	/* BTN_LEFT */
}

static void send_button(uint32_t button, bool pressed)
{
	struct wlr_pointer_button_event event = { 0 };

	event.pointer = &script.pointer;
	event.time_msec = now_ms();
	event.button = button;
	event.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
	wlr_pointer_notify_button(&script.pointer, &event);
	wl_signal_emit_mutable(&script.pointer.events.frame, &script.pointer);
}

static void send_move(double x, double y)
{
	struct wlr_pointer_motion_absolute_event event = { 0 };
	struct wlr_box box;

	wlr_output_layout_get_box(script.server->output_layout, NULL, &box);
	if (box.width <= 0 || box.height <= 0)
		return;
	event.pointer = &script.pointer;
	event.time_msec = now_ms();
	event.x = (x - box.x) / box.width;
	event.y = (y - box.y) / box.height;
	wl_signal_emit_mutable(&script.pointer.events.motion_absolute, &event);
	wl_signal_emit_mutable(&script.pointer.events.frame, &script.pointer);
}

/* relative motion, as a mouse sends it: in steps, so that the edges see each one */
static void send_relative(double dx, double dy)
{
	while (dx != 0 || dy != 0) {
		struct wlr_pointer_motion_event event = { 0 };
		double sx = dx > 20 ? 20 : dx < -20 ? -20 : dx, sy = dy > 20 ? 20 : dy < -20 ? -20 : dy;

		event.pointer = &script.pointer;
		event.time_msec = now_ms();
		event.delta_x = event.unaccel_dx = sx;
		event.delta_y = event.unaccel_dy = sy;
		wl_signal_emit_mutable(&script.pointer.events.motion, &event);
		wl_signal_emit_mutable(&script.pointer.events.frame, &script.pointer);
		dx -= sx;
		dy -= sy;
	}
}

/* the wheel (a notch each, 15 as libinput gives) or the fingers (in steps of 10) */
static void send_axis(double delta, bool fingers)
{
	double left = delta;

	while (left != 0) {
		struct wlr_pointer_axis_event event = { 0 };
		/* a wheel: a notch per event, or the parts of one (a high resolution wheel: "wheel 0.25") */
		double step = fingers ? (left > 10 ? 10 : left < -10 ? -10 : left) : (left > 1 ? 1 : left < -1 ? -1 : left);

		event.pointer = &script.pointer;
		event.time_msec = now_ms();
		event.source = fingers ? WL_POINTER_AXIS_SOURCE_FINGER : WL_POINTER_AXIS_SOURCE_WHEEL;
		event.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL;
		event.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
		event.delta = fingers ? step : 15 * step;
		event.delta_discrete = fingers ? 0 : (int32_t)(120 * step);
		wl_signal_emit_mutable(&script.pointer.events.axis, &event);
		wl_signal_emit_mutable(&script.pointer.events.frame, &script.pointer);
		left -= step;
	}
}

static void list_windows(void)
{
	struct wm_view *view;
	int i = 0;

	wl_list_for_each(view, &script.server->views, link) {
		struct wlr_box *geo = view_geometry(view), frame = view_frame_box(view);

		/* x, y, w, h: the window's contents; fx, fw, fh: its frame, the sides and bars included; color: its group's drawn */
		printf("window %d \"%s\" app_id=%s x=%d y=%d w=%d h=%d geo=%d,%d%s%s%s%s%s%s%s%s ws=%d fx=%d fw=%d fh=%d color=%d\n", i++,
		       view_title(view) ? view_title(view) : "",
		       view_app_id(view) ? view_app_id(view) : "", view->scene_tree->node.x,
		       view->scene_tree->node.y, geo->width, geo->height, geo->x, geo->y, view->focused ? " focused" : "",
		       view->maximized ? " maximized" : "", view->fullscreen ? " fullscreen" : "",
		       view->minimized ? " minimized" : "", view->shaded ? " shaded" : "",
		       view->level > 0 ? " ontop" : view->level < 0 ? " atbottom" : "", view->selected ? " selected" : "", view->ssd ? " ssd" : " csd", view->omnipresent ? -1 : view->workspace, frame.x, frame.width,
		       frame.height, view->painted.group);
	}
	printf("windows %d\n", i);
	fflush(stdout);
}

static int mapped_windows(void)
{
	struct wm_view *view;
	int n = 0;

	wl_list_for_each(view, &script.server->views, link)
		if (view->mapped)
			n++;
	return n;
}

/* plug: the size of the monitor to come */
struct plug {
	unsigned width, height;
};

static void plug_output(struct wlr_backend *backend, void *data)
{
	const struct plug *p = data;

	if (wlr_backend_is_headless(backend))
		wlr_headless_add_output(backend, p->width, p->height);
}

/* runs one line; returns the milliseconds to wait before the next */
static int run_line(char *line)
{
	char *cmd, *arg;

	while (isspace((unsigned char)*line))
		line++;
	if (*line == 0 || *line == '#')
		return 0;
	cmd = line;
	while (*line && !isspace((unsigned char)*line))
		line++;
	if (*line)
		*line++ = 0;
	while (isspace((unsigned char)*line))
		line++;
	arg = line;
	{
		/* no trailing blanks */
		size_t n = strlen(arg);

		while (n > 0 && isspace((unsigned char)arg[n - 1]))
			arg[--n] = 0;
	}

	if (strcmp(cmd, "wait") == 0)
		return atoi(arg);
	if (strcmp(cmd, "waitwindow") == 0) {
		script.window_wait = *arg ? atoi(arg) : 5000;
		if (script.window_wait <= 0)
			script.window_wait = 1;
		return 0;
	}
	if (strcmp(cmd, "spawn") == 0) {
		script.mapped_at_spawn = mapped_windows();
		script.pending_at_spawn = view_launches_pending();
		spawn(arg);
	} else if (strcmp(cmd, "move") == 0) {
		double x, y;

		if (sscanf(arg, "%lf %lf", &x, &y) == 2)
			send_move(x, y);
	} else if (strcmp(cmd, "rmove") == 0) {
		double x, y;

		if (sscanf(arg, "%lf %lf", &x, &y) == 2)
			send_relative(x, y);
	} else if (strcmp(cmd, "press") == 0) {
		send_button(button_code(arg), true);
	} else if (strcmp(cmd, "release") == 0) {
		send_button(button_code(arg), false);
	} else if (strcmp(cmd, "click") == 0) {
		send_button(button_code(arg), true);
		send_button(button_code(arg), false);
	} else if (strcmp(cmd, "tap") == 0) {
		double x = 0, y = 0;

		if (sscanf(arg, "%lf %lf", &x, &y) == 2) {
			touch_script(0, 0, x, y, now_ms());
			touch_script(0, 2, x, y, now_ms());
		}
	} else if (strcmp(cmd, "touchdown") == 0 || strcmp(cmd, "touchmove") == 0) {
		int id = 0;
		double x = 0, y = 0;

		if (sscanf(arg, "%d %lf %lf", &id, &x, &y) == 3)
			touch_script(id, strcmp(cmd, "touchdown") == 0 ? 0 : 1, x, y, now_ms());
	} else if (strcmp(cmd, "touchup") == 0) {
		touch_script(atoi(arg), 2, 0, 0, now_ms());
	} else if (strcmp(cmd, "wheel") == 0) {
		send_axis(atof(arg), false);
	} else if (strcmp(cmd, "swipe") == 0) {
		send_axis(atof(arg), true);
	} else if (strcmp(cmd, "keydown") == 0) {
		send_key(arg, true);
	} else if (strcmp(cmd, "keyup") == 0) {
		send_key(arg, false);
	} else if (strcmp(cmd, "key") == 0) {
		send_combo(arg);
	} else if (strcmp(cmd, "type") == 0) {
		for (; *arg; arg++) {
			char name[2] = { *arg, 0 };

			if (*arg == ' ') {
				send_key("space", true);
				send_key("space", false);
			} else if (isalnum((unsigned char)*arg)) {
				bool upper = isupper((unsigned char)*arg) != 0;

				if (upper)
					send_key("Shift_L", true);
				name[0] = (char)tolower((unsigned char)*arg);
				send_key(name, true);
				send_key(name, false);
				if (upper)
					send_key("Shift_L", false);
			}
		}
	} else if (strcmp(cmd, "screenshot") == 0) {
		/* "FILE N": the Nth output in the order they were added (1: the first) */
		char file[512];
		int n = 1;

		if (sscanf(arg, "%511s %d", file, &n) < 1)
			file[0] = 0;
		if (n <= 1) {
			if (!output_save_screenshot(script.server, file))
				fprintf(stderr, "waymaker script: no screenshot %s\n", file);
		} else {
			struct wm_output *o;
			struct wlr_box box;
			bool done = false;
			int k = 0;

			wl_list_for_each_reverse(o, &script.server->outputs, link)
				if (++k == n) {
					wlr_output_layout_get_box(script.server->output_layout, o->wlr_output, &box);
					done = output_capture(script.server, &box, file);
					break;
				}
			if (!done)
				fprintf(stderr, "waymaker script: no screenshot of output %d\n", n);
		}
	} else if (strcmp(cmd, "replug") == 0) {
		wlr_keyboard_finish(&script.keyboard);
		wlr_keyboard_init(&script.keyboard, &keyboard_impl, "waymaker-script-keyboard");
		input_add_device(script.server, &script.keyboard.base);
	} else if (strcmp(cmd, "unplug") == 0) {
		struct wm_output *o;

		wl_list_for_each(o, &script.server->outputs, link)
			if (strcmp(o->wlr_output->name, arg) == 0) {
				wlr_output_destroy(o->wlr_output);
				break;
			}
	} else if (strcmp(cmd, "plug") == 0) {
		unsigned w = 1024, h = 700;

		sscanf(arg, "%ux%u", &w, &h);
		if (wlr_backend_is_multi(script.server->backend))
			wlr_multi_for_each_backend(script.server->backend, plug_output, &(struct plug){ w, h });
		else
			plug_output(script.server->backend, &(struct plug){ w, h });
	} else if (strcmp(cmd, "windows") == 0) {
		list_windows();
	} else if (strcmp(cmd, "echo") == 0) {
		printf("%s\n", arg);
		fflush(stdout);
	} else if (strcmp(cmd, "quit") == 0) {
		wl_display_terminate(script.server->display);
	} else {
		fprintf(stderr, "waymaker script: unknown command %s\n", cmd);
	}
	return 0;
}

static int step(void *data)
{
	(void)data;
	while (script.next < script.count || script.window_wait > 0) {
		int wait;

		if (script.window_wait > 0) {
			/* waitwindow: looked at again every 10 ms, the script's clock going on */
			if (mapped_windows() > script.mapped_at_spawn &&
			    view_launches_pending() <= script.pending_at_spawn) {
				script.window_wait = 0;
			} else if ((script.window_wait -= 10) <= 0) {
				fprintf(stderr, "waymaker script: no new window\n");
				script.window_wait = 0;
			} else {
				script.time += 10;
				wl_event_source_timer_update(script.timer, 10);
				return 0;
			}
			continue;
		}
		wait = run_line(script.lines[script.next++]);

		if (wait > 0) {
			script.time += (uint32_t)wait;	/* the clock of the events too: no double click across a wait */
			wl_event_source_timer_update(script.timer, wait);
			return 0;
		}
	}
	wl_display_terminate(script.server->display);
	return 0;
}

bool script_load(struct wm_server *server, const char *path)
{
	FILE *fp = strcmp(path, "-") == 0 ? stdin : fopen(path, "r");
	char buf[1024];

	if (fp == NULL) {
		perror(path);
		return false;
	}
	script.server = server;
	script.lines = calloc(MAX_LINES, sizeof(char *));
	while (script.lines && script.count < MAX_LINES && fgets(buf, sizeof(buf), fp))
		script.lines[script.count++] = strdup(buf);
	if (fp != stdin)
		fclose(fp);
	return script.lines != NULL;
}

/* the devices, once the seat exists; the first line after the outputs are up */
void script_start(struct wm_server *server)
{
	if (script.lines == NULL)
		return;
	wlr_keyboard_init(&script.keyboard, &keyboard_impl, "waymaker-script-keyboard");
	input_add_device(server, &script.keyboard.base);
	wlr_pointer_init(&script.pointer, &pointer_impl, "waymaker-script-pointer");
	input_add_device(server, &script.pointer.base);
	script.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), step, NULL);
	wl_event_source_timer_update(script.timer, 100);
}

void script_finish(void)
{
	int i;

	if (script.lines == NULL)
		return;
	if (script.timer)
		wl_event_source_remove(script.timer);
	wlr_pointer_finish(&script.pointer);
	wlr_keyboard_finish(&script.keyboard);
	for (i = 0; i < script.count; i++)
		free(script.lines[i]);
	free(script.lines);
	script.lines = NULL;
}
