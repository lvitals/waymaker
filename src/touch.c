/*
 * touch.c -- touchscreens and the gestures of touchpads
 *
 * A finger on a touchscreen:
 *   - on the virtual keyboard: its keys (osk.c);
 *   - on a program that takes touches (GTK, Qt, Firefox...): the touch is
 *     its own (wl_touch), the window focused on the first finger;
 *   - anywhere else (the Dock, the Clip, the frames, the menus, the
 *     desktop, a program without touch): the first finger is the pointer,
 *     its press and release the left button, through a pointer of our own
 *     ("waymaker-touch-pointer"), so that every place answers it as it
 *     answers a mouse. The press waits until the finger moves, stays
 *     PRESS_WAIT ms or goes up (a tap): a second finger before it makes
 *     the two scroll instead, as two fingers on a touchpad (the axis of
 *     that pointer, source finger), the way TouchscreenNaturalScrolling
 *     says (WMGLOBAL, YES: the content follows the fingers).
 * A tap on a program (one finger, still, short: not two fingers scrolling)
 * tells the virtual keyboard on its release (a terminal shows it).
 *
 * A touchpad's swipes with three or four fingers and its pinches do what
 * the preferences say (TouchpadSwipe3Horizontal...: SwitchWorkspaces,
 * SwitchWindows, WorkspaceMap, ApplicationsMenu, WindowList, None); with
 * None the program under the pointer gets them (pointer-gestures).
 * A swipe of two fingers is a scroll a Synaptics touchpad on PS/2 miscounted
 * (input_swipe2_scroll): it scrolls.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/interfaces/wlr_touch.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_touch.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>

#define MAX_POINTS 10
#define SWIPE_STEP 120	/* a swipe's travel that is one workspace, one window */
#define SWIPE2_START 2.0	/* how far a miscounted swipe goes before it scrolls, up and down or sideways */
#define SWIPE2_OTHER 5.0	/* what it goes at once the other way to scroll that way too (libinput's) */
#define TAP_SLOP 10.0	/* layout pixels a finger moves and is no longer a tap */
#define TAP_TIME 500	/* ms a finger stays down and is no longer a tap (a long press) */
#define PRESS_WAIT 150	/* ms the first finger waits for a second before it presses */

static const struct wlr_pointer_impl touch_pointer_impl = { .name = "waymaker-touch-pointer" };

static struct {
	struct wm_server *server;
	struct wlr_pointer pointer;	/* the first finger off the programs that take touches */
	bool ready;
	uint32_t time;
	int emulating;	/* the touch id that is the pointer, -1 none */
	struct {
		int id;	/* -1: free */
		bool keyboard;	/* on the virtual keyboard */
		struct wlr_surface *surface;	/* a program's: wl_touch */
		double ox, oy;	/* where its surface is in the layout */
		double lx, ly;	/* where it is, layout */
	} points[MAX_POINTS];
	/* the first finger as the pointer, its press not sent yet (a second finger may come) */
	struct {
		bool pending;
		double x, y;	/* where the finger went down, layout */
		struct wl_event_source *timer;
	} press;
	/* two fingers scrolling off the programs that take touches */
	struct {
		bool active;
		bool spent;	/* the finger left of the two: it does nothing more until it is up */
		bool natural;
		int ids[2];
		double mx, my;	/* the middle of the two, last time */
	} scroll;
	/* a tap on a window, told to the virtual keyboard on the release: one finger, still, short
	 * (two fingers scroll, one that drags selects: neither brings the keyboard) */
	struct {
		bool possible;
		double x, y;	/* where the finger went down, layout */
		uint32_t time;
	} tap;
	struct wl_listener down, up, motion, cancel, frame;
	struct wl_listener swipeBegin, swipeUpdate, swipeEnd, pinchBegin, pinchUpdate, pinchEnd, holdBegin, holdEnd;
	struct wlr_pointer_gestures_v1 *gestures;
	/* a swipe or a pinch of ours: how far it went, what it did */
	int fingers;
	bool ours, done;
	double dx, dy, scale;
	/* a swipe of two fingers that is a scroll miscounted (dx, dy: until it starts) */
	struct {
		double factor;	/* 0: none */
		bool natural;
		bool vertical, horizontal;	/* the ways it scrolls */
	} swipe2;
} touch = { .emulating = -1 };

bool touch_is_pointer(struct wlr_pointer *pointer)
{
	return touch.ready && pointer == &touch.pointer;
}

/* --- the first finger as the pointer ------------------------------------------- */

static void pointer_to(double lx, double ly, uint32_t time)
{
	struct wlr_pointer_motion_absolute_event event = { 0 };
	struct wlr_box box;

	wlr_output_layout_get_box(touch.server->output_layout, NULL, &box);
	if (box.width <= 0 || box.height <= 0)
		return;
	event.pointer = &touch.pointer;
	event.time_msec = time;
	event.x = (lx - box.x) / box.width;
	event.y = (ly - box.y) / box.height;
	wl_signal_emit_mutable(&touch.pointer.events.motion_absolute, &event);
	wl_signal_emit_mutable(&touch.pointer.events.frame, &touch.pointer);
}

static void pointer_button(bool pressed, uint32_t time)
{
	struct wlr_pointer_button_event event = { 0 };

	event.pointer = &touch.pointer;
	event.time_msec = time;
	event.button = 0x110;	/* BTN_LEFT */
	event.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
	wlr_pointer_notify_button(&touch.pointer, &event);
	wl_signal_emit_mutable(&touch.pointer.events.frame, &touch.pointer);
}

/* the press the first finger waited with */
static void press_now(uint32_t time)
{
	if (!touch.press.pending)
		return;
	touch.press.pending = false;
	wl_event_source_timer_update(touch.press.timer, 0);
	pointer_button(true, time);
}

static int press_waited(void *data)
{
	(void)data;
	press_now(touch.time);
	return 0;
}

/* --- two fingers scrolling ------------------------------------------------------------ */

static void axis_of(struct wlr_pointer *pointer, bool natural, enum wl_pointer_axis orientation, double delta,
		    uint32_t time)
{
	struct wlr_pointer_axis_event event = { 0 };

	event.pointer = pointer;
	event.time_msec = time;
	event.source = WL_POINTER_AXIS_SOURCE_FINGER;
	event.orientation = orientation;
	event.relative_direction = natural ? WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED :
		WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
	event.delta = delta;
	wl_signal_emit_mutable(&pointer->events.axis, &event);
}

static void axis(enum wl_pointer_axis orientation, double delta, uint32_t time)
{
	axis_of(&touch.pointer, touch.scroll.natural, orientation, delta, time);
}

static int point_of(int id);

static void scroll_middle(double *x, double *y)
{
	int a = point_of(touch.scroll.ids[0]), b = point_of(touch.scroll.ids[1]);

	*x = a >= 0 && b >= 0 ? (touch.points[a].lx + touch.points[b].lx) / 2 : touch.scroll.mx;
	*y = a >= 0 && b >= 0 ? (touch.points[a].ly + touch.points[b].ly) / 2 : touch.scroll.my;
}

static void scroll_start(int second)
{
	touch.press.pending = false;
	wl_event_source_timer_update(touch.press.timer, 0);
	touch.scroll.active = true;
	touch.scroll.natural = WMTouchscreenNaturalScrolling();
	touch.scroll.ids[0] = touch.emulating;
	touch.scroll.ids[1] = touch.points[second].id;
	scroll_middle(&touch.scroll.mx, &touch.scroll.my);
}

/* the middle of the two moved: the content follows it (natural), or goes the other way */
static void scroll_moved(uint32_t time)
{
	double x, y, dx, dy, s = touch.scroll.natural ? -1.0 : 1.0;

	scroll_middle(&x, &y);
	dx = x - touch.scroll.mx;
	dy = y - touch.scroll.my;
	touch.scroll.mx = x;
	touch.scroll.my = y;
	if (dy != 0)
		axis(WL_POINTER_AXIS_VERTICAL_SCROLL, s * dy, time);
	if (dx != 0)
		axis(WL_POINTER_AXIS_HORIZONTAL_SCROLL, s * dx, time);
	if (dx != 0 || dy != 0)
		wl_signal_emit_mutable(&touch.pointer.events.frame, &touch.pointer);
}

/* one of the two up: the scrolling stops (a kinetic scroll may follow, the program's) */
static void scroll_end(uint32_t time)
{
	if (!touch.scroll.active)
		return;
	touch.scroll.active = false;
	axis(WL_POINTER_AXIS_VERTICAL_SCROLL, 0, time);
	axis(WL_POINTER_AXIS_HORIZONTAL_SCROLL, 0, time);
	wl_signal_emit_mutable(&touch.pointer.events.frame, &touch.pointer);
}

static bool in_scroll(int id)
{
	return touch.scroll.active && (touch.scroll.ids[0] == id || touch.scroll.ids[1] == id);
}

/* --- fingers ----------------------------------------------------------------------- */

static int point_of(int id)
{
	int i;

	for (i = 0; i < MAX_POINTS; i++)
		if (touch.points[i].id == id)
			return i;
	return -1;
}

static int free_point(void)
{
	return point_of(-1);
}

/* the program under a finger, if it takes touches: its surface and where it is */
static struct wlr_surface *touch_surface_at(double lx, double ly, double *ox, double *oy, struct wm_view **viewOut)
{
	struct wlr_surface *surface = NULL;
	double sx, sy;
	struct wm_view *view = NULL;

	*viewOut = NULL;
	if (layer_surface_at(touch.server, lx, ly, &surface, &sx, &sy)) {
		/* a panel of a layer (a bar): its own */
	} else {
		view = view_at(touch.server, lx, ly, &surface, &sx, &sy);
		*viewOut = view;
	}
	if (surface == NULL || !wlr_surface_accepts_touch(surface, touch.server->seat))
		return NULL;
	*ox = lx - sx;
	*oy = ly - sy;
	return surface;
}

/* the fingers down off the virtual keyboard */
static int window_fingers(void)
{
	int i, n = 0;

	for (i = 0; i < MAX_POINTS; i++)
		if (touch.points[i].id >= 0 && !touch.points[i].keyboard)
			n++;
	return n;
}

/* the last finger of a tap up: the window under it is tapped */
static void tap_end(uint32_t time)
{
	struct wm_view *view;
	double sx, sy;

	if (!touch.tap.possible)
		return;
	touch.tap.possible = false;
	if (time - touch.tap.time > TAP_TIME)
		return;
	view = view_at(touch.server, touch.tap.x, touch.tap.y, &(struct wlr_surface *){ NULL }, &sx, &sy);
	if (view)
		osk_tapped(view);
}

/* where a touch event is in the layout */
static void layout_coords(struct wlr_touch *dev, double x, double y, double *lx, double *ly)
{
	wlr_cursor_absolute_to_layout_coords(touch.server->cursor, &dev->base, x, y, lx, ly);
}

static void touch_down(struct wl_listener *listener, void *data)
{
	struct wlr_touch_down_event *event = data;
	struct wm_view *view = NULL;
	double lx, ly, ox = 0, oy = 0;
	int i = free_point();
	idle_activity();

	(void)listener;
	layout_coords(event->touch, event->x, event->y, &lx, &ly);
	touch.time = event->time_msec;
	osk_touched();	/* the screen is touched: the virtual keyboard may come */
	if (i < 0)
		return;
	if (osk_touch_down(event->touch_id, lx, ly, event->time_msec)) {
		touch.points[i].id = event->touch_id;
		touch.points[i].surface = NULL;
		touch.points[i].keyboard = true;
		return;
	}
	/* the first finger may be a tap; a second one makes it a gesture */
	touch.tap.possible = window_fingers() == 0;
	touch.tap.x = lx;
	touch.tap.y = ly;
	touch.tap.time = event->time_msec;
	touch.points[i].id = event->touch_id;
	touch.points[i].surface = NULL;
	touch.points[i].keyboard = false;
	touch.points[i].lx = lx;
	touch.points[i].ly = ly;
	touch.points[i].surface = touch_surface_at(lx, ly, &ox, &oy, &view);
	if (touch.points[i].surface) {
		touch.points[i].ox = ox;
		touch.points[i].oy = oy;
		if (view && !view->focused)
			view_focus(view, touch.points[i].surface);
		wlr_seat_touch_notify_down(touch.server->seat, touch.points[i].surface, event->time_msec,
					   event->touch_id, lx - ox, ly - oy);
		return;
	}
	if (touch.emulating >= 0) {
		/* a second finger before the first pressed: the two scroll */
		if (touch.press.pending && !touch.scroll.active && !touch.scroll.spent)
			scroll_start(i);
		return;
	}
	/* the first finger is the pointer: the left button pressed where it is, once it is not two */
	touch.emulating = event->touch_id;
	touch.scroll.spent = false;
	pointer_to(lx, ly, event->time_msec);
	touch.press.pending = true;
	touch.press.x = lx;
	touch.press.y = ly;
	wl_event_source_timer_update(touch.press.timer, PRESS_WAIT);
}

static void touch_up(struct wl_listener *listener, void *data)
{
	struct wlr_touch_up_event *event = data;
	int i = point_of(event->touch_id);

	(void)listener;
	touch.time = event->time_msec;
	if (i < 0)
		return;
	if (touch.points[i].keyboard)
		osk_touch_up(event->touch_id, event->time_msec);
	else if (touch.points[i].surface)
		wlr_seat_touch_notify_up(touch.server->seat, event->time_msec, event->touch_id);
	else if (in_scroll(event->touch_id)) {
		scroll_end(event->time_msec);
		touch.scroll.spent = true;	/* the other one waits to go up */
		if (touch.emulating == event->touch_id)
			touch.emulating = -1;
	} else if (touch.emulating == event->touch_id) {
		if (touch.press.pending)
			press_now(event->time_msec);	/* a tap: pressed and let go */
		if (!touch.scroll.spent)
			pointer_button(false, event->time_msec);
		touch.emulating = -1;
		touch.scroll.spent = false;
	}
	touch.points[i].id = -1;
	if (touch.emulating < 0 && window_fingers() == 0)
		touch.scroll.spent = false;
	if (!touch.points[i].keyboard && window_fingers() == 0)
		tap_end(event->time_msec);
}

static void touch_motion(struct wl_listener *listener, void *data)
{
	struct wlr_touch_motion_event *event = data;
	int i = point_of(event->touch_id);
	double lx, ly;
	idle_activity();

	(void)listener;
	if (i < 0)
		return;
	layout_coords(event->touch, event->x, event->y, &lx, &ly);
	touch.time = event->time_msec;
	touch.points[i].lx = lx;
	touch.points[i].ly = ly;
	if (!touch.points[i].keyboard && hypot(lx - touch.tap.x, ly - touch.tap.y) > TAP_SLOP)
		touch.tap.possible = false;	/* a drag */
	if (touch.points[i].keyboard)
		osk_touch_motion(event->touch_id, lx, ly, event->time_msec);
	else if (touch.points[i].surface)
		wlr_seat_touch_notify_motion(touch.server->seat, event->time_msec, event->touch_id,
					     lx - touch.points[i].ox, ly - touch.points[i].oy);
	else if (in_scroll(event->touch_id))
		scroll_moved(event->time_msec);
	else if (touch.emulating == event->touch_id && !touch.scroll.spent) {
		if (touch.press.pending) {
			if (hypot(lx - touch.press.x, ly - touch.press.y) <= TAP_SLOP)
				return;	/* still where it went down */
			press_now(event->time_msec);	/* a drag: pressed where it went down */
		}
		pointer_to(lx, ly, event->time_msec);
	}
}

static void touch_cancel(struct wl_listener *listener, void *data)
{
	struct wlr_touch_cancel_event *event = data;
	int i = point_of(event->touch_id);

	(void)listener;
	if (i < 0)
		return;
	if (!touch.points[i].keyboard)
		touch.tap.possible = false;
	if (touch.points[i].keyboard)
		osk_touch_cancel(event->touch_id);
	else if (touch.points[i].surface) {
		struct wlr_seat_client *client = wlr_seat_client_for_wl_client(touch.server->seat,
			wl_resource_get_client(touch.points[i].surface->resource));

		if (client)
			wlr_seat_touch_notify_cancel(touch.server->seat, client);
	} else if (in_scroll(event->touch_id)) {
		scroll_end(event->time_msec);
		touch.scroll.spent = true;
		if (touch.emulating == event->touch_id)
			touch.emulating = -1;
	} else if (touch.emulating == event->touch_id) {
		if (touch.press.pending) {
			touch.press.pending = false;	/* nothing was pressed */
			wl_event_source_timer_update(touch.press.timer, 0);
		} else if (!touch.scroll.spent) {
			pointer_button(false, event->time_msec);
		}
		touch.emulating = -1;
		touch.scroll.spent = false;
	}
	touch.points[i].id = -1;
}

static void touch_frame(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	wlr_seat_touch_notify_frame(touch.server->seat);
}

/* --- the gestures of a touchpad -------------------------------------------------------- */

/* the action the preferences give a gesture: None, SwitchWorkspaces, SwitchWindows, WorkspaceMap... */
static const char *gesture_action(const char *key, const char *fallback)
{
	return defaults_string(key, fallback);
}

static bool is_none(const char *action)
{
	return action == NULL || *action == 0 || strcasecmp(action, "None") == 0;
}

/* one step of an action: workspaces and windows step that way, the others open once */
static void run_action(const char *action, int direction)
{
	struct wm_server *s = touch.server;
	int x = (int)s->cursor->x, y = (int)s->cursor->y;

	if (strcasecmp(action, "SwitchWorkspaces") == 0)
		workspace_step(s, direction);
	else if (strcasecmp(action, "SwitchWindows") == 0)
		keys_focus_step(s, direction);
	else if (strcasecmp(action, "WorkspaceMap") == 0) {
		if (!workspace_map_active())
			workspace_map_open(s);
	} else if (strcasecmp(action, "ApplicationsMenu") == 0)
		rootmenu_open(s, x, y, false);
	else if (strcasecmp(action, "WindowList") == 0)
		winlist_open(s, x, y, false);
}

/* the actions of the swipes with this many fingers: are any ours? */
static bool swipe_is_ours(int fingers)
{
	if (fingers == 3)
		return !is_none(gesture_action("TouchpadSwipe3Horizontal", "SwitchWorkspaces")) ||
			!is_none(gesture_action("TouchpadSwipe3Up", "WorkspaceMap")) ||
			!is_none(gesture_action("TouchpadSwipe3Down", "None"));
	if (fingers == 4)
		return !is_none(gesture_action("TouchpadSwipe4Horizontal", "SwitchWindows"));
	return false;
}

static void swipe2_update(struct wlr_pointer_swipe_update_event *event)
{
	double s = touch.swipe2.natural ? -1.0 : 1.0;
	double dx = event->dx * touch.swipe2.factor, dy = event->dy * touch.swipe2.factor;

	if (!touch.swipe2.vertical && !touch.swipe2.horizontal) {
		dx = touch.dx += dx;
		dy = touch.dy += dy;
		if (hypot(dx, dy) < SWIPE2_START)
			return;
		touch.swipe2.vertical = fabs(dy) >= fabs(dx);
		touch.swipe2.horizontal = !touch.swipe2.vertical;
	} else if (fabs(dx) >= SWIPE2_OTHER && fabs(dx) > fabs(dy)) {
		touch.swipe2.horizontal = true;
	} else if (fabs(dy) >= SWIPE2_OTHER && fabs(dy) > fabs(dx)) {
		touch.swipe2.vertical = true;
	}
	if (touch.swipe2.vertical && dy != 0)
		axis_of(event->pointer, touch.swipe2.natural, WL_POINTER_AXIS_VERTICAL_SCROLL, s * dy, event->time_msec);
	if (touch.swipe2.horizontal && dx != 0)
		axis_of(event->pointer, touch.swipe2.natural, WL_POINTER_AXIS_HORIZONTAL_SCROLL, s * dx, event->time_msec);
	wl_signal_emit_mutable(&event->pointer->events.frame, event->pointer);
}

/* the fingers up: the scrolling stops, the ways it went */
static void swipe2_end(struct wlr_pointer_swipe_end_event *event)
{
	if (touch.swipe2.vertical)
		axis_of(event->pointer, touch.swipe2.natural, WL_POINTER_AXIS_VERTICAL_SCROLL, 0, event->time_msec);
	if (touch.swipe2.horizontal)
		axis_of(event->pointer, touch.swipe2.natural, WL_POINTER_AXIS_HORIZONTAL_SCROLL, 0, event->time_msec);
	if (touch.swipe2.vertical || touch.swipe2.horizontal)
		wl_signal_emit_mutable(&event->pointer->events.frame, event->pointer);
	touch.swipe2.factor = 0;
}

static void swipe_begin(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_swipe_begin_event *event = data;
	idle_activity();

	(void)listener;
	touch.fingers = (int)event->fingers;
	touch.dx = touch.dy = 0;
	touch.done = false;
	touch.ours = false;
	touch.swipe2.vertical = touch.swipe2.horizontal = false;
	touch.swipe2.factor = touch.fingers == 2 ? input_swipe2_scroll(event->pointer, &touch.swipe2.natural) : 0;
	if (touch.swipe2.factor > 0)
		return;
	touch.ours = swipe_is_ours(touch.fingers);
	if (!touch.ours)
		wlr_pointer_gestures_v1_send_swipe_begin(touch.gestures, touch.server->seat, event->time_msec,
							 event->fingers);
}

static void swipe_update(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_swipe_update_event *event = data;

	(void)listener;
	if (touch.swipe2.factor > 0) {
		swipe2_update(event);
		return;
	}
	if (!touch.ours) {
		wlr_pointer_gestures_v1_send_swipe_update(touch.gestures, touch.server->seat, event->time_msec,
							  event->dx, event->dy);
		return;
	}
	touch.dx += event->dx;
	touch.dy += event->dy;
	/* sideways: a workspace or a window each SWIPE_STEP, as long as the fingers go */
	if (fabs(touch.dx) >= SWIPE_STEP && fabs(touch.dx) > fabs(touch.dy)) {
		const char *action = touch.fingers == 3 ? gesture_action("TouchpadSwipe3Horizontal", "SwitchWorkspaces") :
			gesture_action("TouchpadSwipe4Horizontal", "SwitchWindows");
		/* natural: the fingers to the left bring what is at the right */
		int direction = touch.dx < 0 ? 1 : -1;

		if (!is_none(action)) {
			bool steps = strcasecmp(action, "SwitchWorkspaces") == 0 || strcasecmp(action, "SwitchWindows") == 0;

			if (steps || !touch.done)
				run_action(action, direction);
			touch.done = true;
		}
		touch.dx = 0;
		touch.dy = 0;
	}
}

static void swipe_end(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_swipe_end_event *event = data;

	(void)listener;
	if (touch.swipe2.factor > 0) {
		swipe2_end(event);
		return;
	}
	if (!touch.ours) {
		wlr_pointer_gestures_v1_send_swipe_end(touch.gestures, touch.server->seat, event->time_msec,
						       event->cancelled);
		return;
	}
	/* up or down, once at the end */
	if (!event->cancelled && !touch.done && touch.fingers == 3 && fabs(touch.dy) >= SWIPE_STEP / 2.0 &&
	    fabs(touch.dy) > fabs(touch.dx)) {
		const char *action = touch.dy < 0 ? gesture_action("TouchpadSwipe3Up", "WorkspaceMap") :
			gesture_action("TouchpadSwipe3Down", "None");

		if (!is_none(action))
			run_action(action, touch.dy < 0 ? 1 : -1);
	}
	touch.ours = false;
}

static void pinch_begin(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_begin_event *event = data;
	idle_activity();

	(void)listener;
	touch.scale = 1.0;
	touch.done = false;
	touch.ours = !is_none(gesture_action("TouchpadPinchIn", "None")) ||
		!is_none(gesture_action("TouchpadPinchOut", "None"));
	if (!touch.ours)
		wlr_pointer_gestures_v1_send_pinch_begin(touch.gestures, touch.server->seat, event->time_msec,
							 event->fingers);
}

static void pinch_update(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_update_event *event = data;

	(void)listener;
	if (!touch.ours) {
		wlr_pointer_gestures_v1_send_pinch_update(touch.gestures, touch.server->seat, event->time_msec,
							  event->dx, event->dy, event->scale, event->rotation);
		return;
	}
	touch.scale = event->scale;
}

static void pinch_end(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_end_event *event = data;

	(void)listener;
	if (!touch.ours) {
		wlr_pointer_gestures_v1_send_pinch_end(touch.gestures, touch.server->seat, event->time_msec,
						       event->cancelled);
		return;
	}
	if (!event->cancelled && (touch.scale < 0.75 || touch.scale > 1.33)) {
		const char *action = touch.scale < 1.0 ? gesture_action("TouchpadPinchIn", "None") :
			gesture_action("TouchpadPinchOut", "None");

		if (!is_none(action))
			run_action(action, touch.scale < 1.0 ? -1 : 1);
	}
	touch.ours = false;
}

static void hold_begin(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_hold_begin_event *event = data;
	idle_activity();

	(void)listener;
	wlr_pointer_gestures_v1_send_hold_begin(touch.gestures, touch.server->seat, event->time_msec, event->fingers);
}

static void hold_end(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_hold_end_event *event = data;

	(void)listener;
	wlr_pointer_gestures_v1_send_hold_end(touch.gestures, touch.server->seat, event->time_msec, event->cancelled);
}

/* --- what moves when dragged: held first when pressed with a finger ------------------------- */

static long monotonic_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* the left button down now is a finger's (pressed, not two fingers scrolling) */
static bool finger_pressing(void)
{
	return touch.ready && touch.emulating >= 0 && !touch.press.pending && !touch.scroll.spent;
}

void touch_hold_begin(struct touch_hold *hold)
{
	hold->touch = finger_pressing();
	hold->cancelled = false;
	hold->since = monotonic_ms();
}

bool touch_hold_drag(struct touch_hold *hold, int dx, int dy)
{
	int delay = defaults_int("DockTouchHoldDelay", 250);

	if (hold->cancelled)
		return false;
	if (!hold->touch || delay <= 0 || monotonic_ms() - hold->since >= delay)
		return true;
	/* a finger pressed still trembles a little: that is still holding, not sliding */
	if (abs(dx) <= TAP_SLOP && abs(dy) <= TAP_SLOP)
		return false;
	hold->cancelled = true;	/* the finger slid before it held: neither a drag nor a tap */
	return false;
}

/* --- setup ------------------------------------------------------------------------------ */

void touch_init(struct wm_server *server)
{
	struct wlr_cursor *c = server->cursor;
	int i;

	touch.server = server;
	for (i = 0; i < MAX_POINTS; i++)
		touch.points[i].id = -1;
	touch.down.notify = touch_down;
	wl_signal_add(&c->events.touch_down, &touch.down);
	touch.up.notify = touch_up;
	wl_signal_add(&c->events.touch_up, &touch.up);
	touch.motion.notify = touch_motion;
	wl_signal_add(&c->events.touch_motion, &touch.motion);
	touch.cancel.notify = touch_cancel;
	wl_signal_add(&c->events.touch_cancel, &touch.cancel);
	touch.frame.notify = touch_frame;
	wl_signal_add(&c->events.touch_frame, &touch.frame);

	touch.gestures = wlr_pointer_gestures_v1_create(server->display);
	touch.swipeBegin.notify = swipe_begin;
	wl_signal_add(&c->events.swipe_begin, &touch.swipeBegin);
	touch.swipeUpdate.notify = swipe_update;
	wl_signal_add(&c->events.swipe_update, &touch.swipeUpdate);
	touch.swipeEnd.notify = swipe_end;
	wl_signal_add(&c->events.swipe_end, &touch.swipeEnd);
	touch.pinchBegin.notify = pinch_begin;
	wl_signal_add(&c->events.pinch_begin, &touch.pinchBegin);
	touch.pinchUpdate.notify = pinch_update;
	wl_signal_add(&c->events.pinch_update, &touch.pinchUpdate);
	touch.pinchEnd.notify = pinch_end;
	wl_signal_add(&c->events.pinch_end, &touch.pinchEnd);
	touch.holdBegin.notify = hold_begin;
	wl_signal_add(&c->events.hold_begin, &touch.holdBegin);
	touch.holdEnd.notify = hold_end;
	wl_signal_add(&c->events.hold_end, &touch.holdEnd);

	touch.press.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), press_waited, NULL);

	/* the pointer the first finger moves where programs take no touches */
	wlr_pointer_init(&touch.pointer, &touch_pointer_impl, "waymaker-touch-pointer");
	wlr_cursor_attach_input_device(c, &touch.pointer.base);
	touch.ready = true;
}

/* wlroots wants every listener gone before the cursor */
void touch_finish(void)
{
	if (!touch.ready)
		return;
	wl_list_remove(&touch.down.link);
	wl_list_remove(&touch.up.link);
	wl_list_remove(&touch.motion.link);
	wl_list_remove(&touch.cancel.link);
	wl_list_remove(&touch.frame.link);
	wl_list_remove(&touch.swipeBegin.link);
	wl_list_remove(&touch.swipeUpdate.link);
	wl_list_remove(&touch.swipeEnd.link);
	wl_list_remove(&touch.pinchBegin.link);
	wl_list_remove(&touch.pinchUpdate.link);
	wl_list_remove(&touch.pinchEnd.link);
	wl_list_remove(&touch.holdBegin.link);
	wl_list_remove(&touch.holdEnd.link);
	if (touch.press.timer)
		wl_event_source_remove(touch.press.timer);
	touch.press.timer = NULL;
	wlr_cursor_detach_input_device(touch.server->cursor, &touch.pointer.base);
	wlr_pointer_finish(&touch.pointer);
	touch.ready = false;
}

/* a touchscreen of the script (tests): a finger at x, y going down, moving, going up */
void touch_script(int id, int what, double lx, double ly, uint32_t time)
{
	static struct wlr_touch dev;
	static bool made;
	static const struct wlr_touch_impl impl = { .name = "waymaker-script-touch" };
	struct wlr_box box;
	double x, y;

	if (!made) {
		wlr_touch_init(&dev, &impl, "waymaker-script-touch");
		input_add_device(touch.server, &dev.base);
		made = true;
	}
	wlr_output_layout_get_box(touch.server->output_layout, NULL, &box);
	if (box.width <= 0 || box.height <= 0)
		return;
	x = (lx - box.x) / box.width;
	y = (ly - box.y) / box.height;
	if (what == 0) {
		struct wlr_touch_down_event e = { .touch = &dev, .time_msec = time, .touch_id = id, .x = x, .y = y };

		wl_signal_emit_mutable(&dev.events.down, &e);
	} else if (what == 1) {
		struct wlr_touch_motion_event e = { .touch = &dev, .time_msec = time, .touch_id = id, .x = x, .y = y };

		wl_signal_emit_mutable(&dev.events.motion, &e);
	} else {
		struct wlr_touch_up_event e = { .touch = &dev, .time_msec = time, .touch_id = id };

		wl_signal_emit_mutable(&dev.events.up, &e);
	}
	wl_signal_emit_mutable(&dev.events.frame, NULL);
}
