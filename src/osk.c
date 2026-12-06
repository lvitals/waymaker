/*
 * osk.c -- the virtual keyboard (libwings' WVirtualKeyboard.h) on the screen
 *
 * When it comes (VirtualKeyboard): Touch (the default): when the screen was
 * touched last (not a key, not a mouse button) and a text field takes the
 * keys (text-input-v3: the program says so) or a terminal is tapped; Always:
 * the same, touched or not; Never.
 *
 * Where (VirtualKeyboardPosition): Bottom, Top, Center of the monitor, or
 * Smart (the default): under the text being typed when there is room, else
 * over it, so that it never covers it (the cursor of the field, as the
 * program tells it, or where the screen was tapped). The bar at its top
 * drags it elsewhere, until it goes away.
 *
 * How it comes and goes (VirtualKeyboardAnimation, libwings' WMReveal):
 * Auto (the default: from the bottom at the bottom, from the top at the
 * top, fading in the middle), SlideUp, SlideDown, Fade or None.
 *
 * Its keys (VirtualKeyboardLayout: Auto, as the first of KeyboardLayout;
 * us; br) are typed through a keyboard of its own whose keymap has every
 * symbol it types, whatever the layout of the real keyboard: a key event
 * to the focused program, as from a keyboard. A real key or a mouse button
 * gives the keys back to the real keyboard.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WEffects.h>
#include <WINGs/WVirtualKeyboard.h>

#define MAX_SYMS 256
#define CARET_MARGIN 24	/* between the text typed and the keyboard */
#define REPEAT_DELAY 450
#define REPEAT_RATE 60
#define HIDE_DELAY 200	/* a text field let go: another may take the keys at once */

struct osk_input {
	struct wlr_text_input_v3 *input;
	struct wl_listener enable, commit, disable, destroy;
	struct wl_list link;
};

static const struct wlr_keyboard_impl keyboard_impl = { .name = "waymaker-virtual-keyboard" };

static struct {
	struct wm_server *server;
	WMVirtualKeyboard *kb;
	char layout[8];
	/* the keyboard that types */
	struct wlr_keyboard keyboard;
	bool keyboardReady;
	unsigned syms[MAX_SYMS];
	int nsyms;
	xkb_mod_mask_t shiftMask, controlMask, altMask;
	/* on the screen */
	struct wlr_scene_buffer *node;
	struct wlr_box area;	/* the monitor */
	int x, y, w, h;
	bool shown;	/* coming in or there */
	bool moved;	/* dragged by its bar: Smart leaves it there */
	int edge;	/* where it came from: 1 bottom, -1 top, 0 middle */
	WMRevealStyle style;
	bool animating, coming;
	long animStart;
	struct wl_event_source *animTimer, *repeatTimer, *hideTimer;
	/* a finger (or the mouse, id -2) on it */
	int finger;
	bool dragging;
	int grabDx, grabDy;
	/* why it shows */
	bool touched;	/* the screen was touched last */
	struct osk_input *field;	/* the text field that has the keys */
	struct wm_view *terminal;	/* a terminal tapped */
	double tapX, tapY;
	/* text-input-v3 */
	struct wlr_text_input_manager_v3 *manager;
	struct wl_list inputs;
	struct wl_listener newInput, focusChange;
} osk = { .finger = -1 };

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static const char *mode(void)
{
	return defaults_string("VirtualKeyboard", "Touch");
}

static bool enabled_now(void)
{
	const char *m = mode();

	if (strcasecmp(m, "Never") == 0)
		return false;
	if (strcasecmp(m, "Always") == 0)
		return true;
	return osk.touched;
}

/* --- the keymap of its keyboard ------------------------------------------------------- */

/* the layout of its keys: VirtualKeyboardLayout, or the first of KeyboardLayout */
static void layout_name(char *out, size_t size)
{
	const char *want = defaults_string("VirtualKeyboardLayout", "Auto");

	if (strcasecmp(want, "Auto") == 0 || *want == 0)
		want = defaults_string("KeyboardLayout", "us");
	snprintf(out, size, "%s", strncasecmp(want, "br", 2) == 0 ? "br" : "us");
}

static void append(char **buf, size_t *len, size_t *cap, const char *text)
{
	size_t n = strlen(text);

	if (*len + n + 1 > *cap) {
		*cap = (*len + n + 1) * 2;
		*buf = realloc(*buf, *cap);
	}
	memcpy(*buf + *len, text, n + 1);
	*len += n;
}

/* every symbol its keys type, one keycode each, and Shift, Control and Alt */
static bool make_keymap(void)
{
	struct xkb_context *context;
	struct xkb_keymap *keymap;
	char *text = NULL, line[160], name[64];
	size_t len = 0, cap = 0;
	int i;

	osk.nsyms = WMVirtualKeyboardKeysyms(osk.kb, osk.syms, MAX_SYMS - 3);
	append(&text, &len, &cap, "xkb_keymap {\nxkb_keycodes \"osk\" {\nminimum = 8;\nmaximum = 255;\n");
	for (i = 0; i < osk.nsyms + 3; i++) {
		snprintf(line, sizeof(line), "<K%d> = %d;\n", i, i + 9);
		append(&text, &len, &cap, line);
	}
	append(&text, &len, &cap, "};\nxkb_types \"osk\" { include \"complete\" };\n"
	       "xkb_compat \"osk\" { include \"complete\" };\nxkb_symbols \"osk\" {\n");
	for (i = 0; i < osk.nsyms; i++) {
		if (xkb_keysym_get_name(osk.syms[i], name, sizeof(name)) <= 0)
			snprintf(name, sizeof(name), "0x%x", osk.syms[i]);
		snprintf(line, sizeof(line), "key <K%d> { [ %s ] };\n", i, name);
		append(&text, &len, &cap, line);
	}
	snprintf(line, sizeof(line), "key <K%d> { [ Shift_L ] };\nkey <K%d> { [ Control_L ] };\nkey <K%d> { [ Alt_L ] };\n",
		 osk.nsyms, osk.nsyms + 1, osk.nsyms + 2);
	append(&text, &len, &cap, line);
	snprintf(line, sizeof(line), "modifier_map Shift { <K%d> };\nmodifier_map Control { <K%d> };\n"
		 "modifier_map Mod1 { <K%d> };\n};\n};\n", osk.nsyms, osk.nsyms + 1, osk.nsyms + 2);
	append(&text, &len, &cap, line);

	context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	keymap = context ? xkb_keymap_new_from_string(context, text, XKB_KEYMAP_FORMAT_TEXT_V1,
							XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	free(text);
	if (keymap == NULL) {
		wlr_log(WLR_ERROR, "virtual keyboard: no keymap");
		if (context)
			xkb_context_unref(context);
		return false;
	}
	wlr_keyboard_set_keymap(&osk.keyboard, keymap);
	osk.shiftMask = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_SHIFT);
	osk.controlMask = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_CTRL);
	osk.altMask = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_ALT);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	return true;
}

/* the keys of the layout wanted (the preferences changed): made again */
static void check_layout(void)
{
	char want[8];

	layout_name(want, sizeof(want));
	if (osk.kb && strcmp(want, osk.layout) == 0)
		return;
	if (osk.kb)
		WMDestroyVirtualKeyboard(osk.kb);
	osk.kb = WMCreateVirtualKeyboard(want);
	snprintf(osk.layout, sizeof(osk.layout), "%s", want);
	osk.w = osk.h = 0;	/* its keys laid out again by place() */
	if (osk.kb && osk.keyboardReady)
		make_keymap();
}

/* --- typing ------------------------------------------------------------------------------ */

static int code_of(unsigned keysym)
{
	int i;

	for (i = 0; i < osk.nsyms; i++)
		if (osk.syms[i] == keysym)
			return i + 1;	/* evdev: the xkb keycode less 8 */
	return -1;
}

static void send_output(const WMVKOutput *out)
{
	struct wlr_seat *seat = osk.server->seat;
	xkb_mod_mask_t mask = 0;
	uint32_t time = (uint32_t)now_ms();
	int code = code_of(out->keysym);

	if (code < 0 || !osk.keyboardReady)
		return;
	mask |= out->mods & WMVKModShift ? osk.shiftMask : 0;
	mask |= out->mods & WMVKModControl ? osk.controlMask : 0;
	mask |= out->mods & WMVKModAlt ? osk.altMask : 0;
	wlr_seat_set_keyboard(seat, &osk.keyboard);
	wlr_keyboard_notify_modifiers(&osk.keyboard, mask, 0, 0, 0);
	wlr_seat_keyboard_notify_modifiers(seat, &osk.keyboard.modifiers);
	wlr_seat_keyboard_notify_key(seat, time, (uint32_t)code, WL_KEYBOARD_KEY_STATE_PRESSED);
	wlr_seat_keyboard_notify_key(seat, time, (uint32_t)code, WL_KEYBOARD_KEY_STATE_RELEASED);
	if (mask) {
		wlr_keyboard_notify_modifiers(&osk.keyboard, 0, 0, 0, 0);
		wlr_seat_keyboard_notify_modifiers(seat, &osk.keyboard.modifiers);
	}
}

/* --- on the screen -------------------------------------------------------------------- */

static void paint(struct W_Screen *scr, uint32_t *pixels, size_t stride, void *data)
{
	(void)data;
	WMPaintVirtualKeyboard(scr, osk.kb, pixels, stride);
}

static void redraw(void)
{
	struct wlr_buffer *buffer;

	if (osk.kb == NULL)
		return;
	buffer = frame_paint_buffer(osk.w, osk.h, paint, NULL);
	if (buffer == NULL)
		return;
	if (osk.node == NULL)
		osk.node = wlr_scene_buffer_create(osk.server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(osk.node, buffer);
	wlr_buffer_drop(buffer);
}

/* where it is drawn now: its place, and where the animation has it */
static void show_frame(void)
{
	float opacity = 1.0f;
	int dx = 0, dy = 0, distance;
	bool going;

	if (osk.node == NULL)
		return;
	distance = osk.style == WMRevealSlideUp ? osk.area.y + osk.area.height - osk.y :
		osk.y + osk.h - osk.area.y;
	going = osk.animating && WMRevealAt(osk.style, osk.coming, now_ms() - osk.animStart, distance, &opacity,
					    &dx, &dy);
	if (!going && osk.animating) {
		osk.animating = false;
		if (!osk.coming) {
			wlr_scene_node_set_enabled(&osk.node->node, false);
			return;
		}
	}
	wlr_scene_node_set_position(&osk.node->node, osk.x + dx, osk.y + dy);
	wlr_scene_buffer_set_opacity(osk.node, opacity);
	wlr_scene_node_raise_to_top(&osk.node->node);
	wlr_scene_node_set_enabled(&osk.node->node, true);
	if (osk.animating)
		wl_event_source_timer_update(osk.animTimer, WMREVEAL_FRAME_DELAY);
}

static int anim_step(void *data)
{
	(void)data;
	show_frame();
	return 0;
}

/* the cursor of the text field, on the screen; false when it gives none */
static bool caret_box(struct wlr_box *box)
{
	struct wlr_text_input_v3 *in = osk.field ? osk.field->input : NULL;
	struct wm_view *view;
	int cx, cy;

	if (in == NULL || in->focused_surface == NULL || in->current.cursor_rectangle.height <= 0)
		return false;
	wl_list_for_each(view, &osk.server->views, link) {
		if (view_surface(view) != wlr_surface_get_root_surface(in->focused_surface))
			continue;
		if (!wlr_scene_node_coords(&view->content->node, &cx, &cy))
			return false;
		box->x = cx - view_geometry(view)->x + in->current.cursor_rectangle.x;
		box->y = cy - view_geometry(view)->y + in->current.cursor_rectangle.y;
		box->width = in->current.cursor_rectangle.width > 0 ? in->current.cursor_rectangle.width : 1;
		box->height = in->current.cursor_rectangle.height;
		return true;
	}
	return false;
}

/*
 * Its place (VirtualKeyboardPosition) on the monitor of the text: at the
 * bottom, at the top, in the middle; Smart: under the text when there is
 * room for it under it, else over it, else at the bottom.
 */
static void place(void)
{
	const char *pos = defaults_string("VirtualKeyboardPosition", "Smart");
	struct wlr_box caret;
	bool hasCaret = caret_box(&caret);
	double px = hasCaret ? caret.x : osk.tapX, py = hasCaret ? caret.y : osk.tapY;
	int top, bottom, w, h;

	monitor_at(osk.server, px, py, &osk.area);
	if (osk.area.width <= 0)
		return;
	WMVirtualKeyboardPreferredSize(osk.area.width, osk.area.height, &w, &h);
	if (w != osk.w || h != osk.h) {
		osk.w = w;
		osk.h = h;
		WMVirtualKeyboardSetSize(osk.kb, w, h);
	}
	osk.x = osk.area.x + (osk.area.width - w) / 2;
	top = osk.area.y;
	bottom = osk.area.y + osk.area.height - h;
	if (strcasecmp(pos, "Top") == 0) {
		osk.y = top;
		osk.edge = -1;
	} else if (strcasecmp(pos, "Center") == 0) {
		osk.y = osk.area.y + (osk.area.height - h) / 2;
		osk.edge = 0;
	} else if (strcasecmp(pos, "Bottom") == 0) {
		osk.y = bottom;
		osk.edge = 1;
	} else {
		/* the text and a margin over the keyboard at the bottom; else the keyboard at the top over it */
		int textTop = hasCaret ? caret.y : (int)py - 16, textBottom = hasCaret ? caret.y + caret.height : (int)py + 16;

		if (textBottom + CARET_MARGIN <= bottom || textTop - CARET_MARGIN < top + h) {
			osk.y = bottom;
			osk.edge = 1;
		} else {
			osk.y = top;
			osk.edge = -1;
		}
		/* narrower than the monitor: under the text, sideways too */
		if (w < osk.area.width) {
			int x = (int)px - w / 2;

			x = x < osk.area.x ? osk.area.x : x + w > osk.area.x + osk.area.width ? osk.area.x + osk.area.width - w : x;
			osk.x = x;
		}
	}
}

/* how it comes and goes: VirtualKeyboardAnimation, Auto from where it is */
static WMRevealStyle style_now(void)
{
	const char *a = defaults_string("VirtualKeyboardAnimation", "Auto");

	if (defaults_bool("DisableAnimations", false))
		return WMRevealNone;
	if (strcasecmp(a, "Auto") == 0 || *a == 0)
		return osk.edge > 0 ? WMRevealSlideUp : osk.edge < 0 ? WMRevealSlideDown : WMRevealFade;
	return WMRevealStyleFromName(a);
}

static void show(void)
{
	if (osk.server == NULL)
		return;
	check_layout();
	if (osk.kb == NULL)
		return;
	wl_event_source_timer_update(osk.hideTimer, 0);
	if (osk.shown && !(osk.animating && !osk.coming))
		return;	/* there, or coming */
	if (!osk.shown || !osk.moved) {
		osk.moved = false;
		WMVirtualKeyboardReset(osk.kb);
		place();
	}
	redraw();
	osk.shown = true;
	osk.style = style_now();
	osk.coming = true;
	osk.animating = osk.style != WMRevealNone;
	osk.animStart = now_ms();
	show_frame();
}

static void hide(void)
{
	if (!osk.shown)
		return;
	osk.shown = false;
	osk.finger = -1;
	osk.dragging = false;
	osk.moved = false;
	osk.terminal = NULL;
	wl_event_source_timer_update(osk.repeatTimer, 0);
	osk.style = style_now();
	osk.coming = false;
	osk.animating = osk.style != WMRevealNone;
	osk.animStart = now_ms();
	if (!osk.animating) {
		if (osk.node)
			wlr_scene_node_set_enabled(&osk.node->node, false);
		return;
	}
	show_frame();
}

static int hide_later(void *data)
{
	(void)data;
	if (osk.field == NULL && osk.terminal == NULL)
		hide();
	return 0;
}

bool osk_shown(void)
{
	return osk.shown;
}

/* asked for (waymaker --keyboard): shown where the pointer is, until hidden or asked again */
void osk_toggle(void)
{
	if (osk.server == NULL)
		return;
	if (osk.shown) {
		hide();
		return;
	}
	osk.tapX = osk.server->cursor->x;
	osk.tapY = osk.server->cursor->y;
	show();
}

/* --- why it shows ----------------------------------------------------------------------- */

void osk_touched(void)
{
	osk.touched = true;
}

/* a real key, a mouse button: the keys are the real keyboard's again (VirtualKeyboard = Touch) */
void osk_physical_input(void)
{
	osk.touched = false;
}

static bool is_terminal(struct wm_view *view)
{
	const char *app = view ? view_app_id(view) : NULL;
	WMDesktopEntry *entry;
	char *const *cats;
	int i;

	if (app == NULL || *app == 0)
		return false;
	if (strstr(session_terminal(osk.server), app))
		return true;	/* the session's terminal (wterm) */
	entry = WMFindApplication(app);
	cats = entry ? WMDesktopEntryCategories(entry) : NULL;
	for (i = 0; cats && cats[i]; i++)
		if (strcasecmp(cats[i], "TerminalEmulator") == 0)
			return true;
	return false;
}

/* a window tapped: a terminal brings the keyboard, another takes it away unless a field has the keys */
void osk_tapped(struct wm_view *view)
{
	if (osk.server == NULL || !enabled_now())
		return;
	osk.tapX = osk.server->cursor->x;
	osk.tapY = osk.server->cursor->y;
	if (is_terminal(view)) {
		osk.terminal = view;
		show();
	} else if (osk.terminal && osk.field == NULL) {
		osk.terminal = NULL;
		wl_event_source_timer_update(osk.hideTimer, HIDE_DELAY);
	}
}

void osk_view_gone(struct wm_view *view)
{
	if (osk.terminal == view) {
		osk.terminal = NULL;
		if (osk.field == NULL)
			hide();
	}
}

/* --- text-input-v3: a text field takes the keys ------------------------------------------- */

static void field_enable(struct wl_listener *listener, void *data)
{
	struct osk_input *in = wl_container_of(listener, in, enable);

	(void)data;
	osk.field = in;
	imrelay_text_input_enable(in->input);
	if (osk.server->cursor) {
		osk.tapX = osk.server->cursor->x;
		osk.tapY = osk.server->cursor->y;
	}
	if (enabled_now())
		show();
}

static void field_commit(struct wl_listener *listener, void *data)
{
	struct osk_input *in = wl_container_of(listener, in, commit);
	struct wlr_box caret;

	(void)data;
	imrelay_text_input_commit(in->input);
	/* Smart, not dragged: the text moved under the keyboard, it goes to the other side */
	if (osk.field != in || !osk.shown || osk.moved || osk.animating || !caret_box(&caret) ||
	    strcasecmp(defaults_string("VirtualKeyboardPosition", "Smart"), "Smart") != 0)
		return;
	if (caret.y + caret.height + CARET_MARGIN > osk.y && caret.y - CARET_MARGIN < osk.y + osk.h) {
		place();
		show_frame();
	}
}

static void field_disable(struct wl_listener *listener, void *data)
{
	struct osk_input *in = wl_container_of(listener, in, disable);

	(void)data;
	imrelay_text_input_disable(in->input);
	if (osk.field != in)
		return;
	osk.field = NULL;
	if (osk.shown && osk.terminal == NULL)
		wl_event_source_timer_update(osk.hideTimer, HIDE_DELAY);
}

static void field_destroy(struct wl_listener *listener, void *data)
{
	struct osk_input *in = wl_container_of(listener, in, destroy);

	(void)data;
	imrelay_text_input_disable(in->input);
	if (osk.field == in) {
		osk.field = NULL;
		if (osk.shown && osk.terminal == NULL)
			wl_event_source_timer_update(osk.hideTimer, HIDE_DELAY);
	}
	wl_list_remove(&in->enable.link);
	wl_list_remove(&in->commit.link);
	wl_list_remove(&in->disable.link);
	wl_list_remove(&in->destroy.link);
	wl_list_remove(&in->link);
	free(in);
}

/* the text inputs of the client of a surface get it: enter; the others' leave */
static void focus_inputs(struct wlr_surface *surface)
{
	struct osk_input *in;

	wl_list_for_each(in, &osk.inputs, link) {
		struct wlr_text_input_v3 *t = in->input;

		if (t->focused_surface && t->focused_surface != surface)
			wlr_text_input_v3_send_leave(t);
		if (surface && t->focused_surface != surface &&
		    wl_resource_get_client(t->resource) == wl_resource_get_client(surface->resource))
			wlr_text_input_v3_send_enter(t, surface);
	}
}

static void new_input(struct wl_listener *listener, void *data)
{
	struct wlr_text_input_v3 *t = data;
	struct osk_input *in = calloc(1, sizeof(*in));
	struct wlr_surface *focused = osk.server->seat->keyboard_state.focused_surface;

	(void)listener;
	if (in == NULL)
		return;
	in->input = t;
	in->enable.notify = field_enable;
	wl_signal_add(&t->events.enable, &in->enable);
	in->commit.notify = field_commit;
	wl_signal_add(&t->events.commit, &in->commit);
	in->disable.notify = field_disable;
	wl_signal_add(&t->events.disable, &in->disable);
	in->destroy.notify = field_destroy;
	wl_signal_add(&t->events.destroy, &in->destroy);
	wl_list_insert(&osk.inputs, &in->link);
	if (focused && wl_resource_get_client(t->resource) == wl_resource_get_client(focused->resource))
		wlr_text_input_v3_send_enter(t, focused);
}

static void focus_change(struct wl_listener *listener, void *data)
{
	struct wlr_seat_keyboard_focus_change_event *event = data;

	(void)listener;
	imrelay_focus(event->new_surface);
	focus_inputs(event->new_surface);
}

/* --- fingers and the mouse on it ------------------------------------------------------------ */

static bool inside(double lx, double ly)
{
	return osk.shown && !(osk.animating && !osk.coming) && lx >= osk.x && ly >= osk.y && lx < osk.x + osk.w &&
		ly < osk.y + osk.h;
}

static int repeat_step(void *data)
{
	WMVKOutput out;

	(void)data;
	if (osk.finger == -1 || osk.dragging || !WMVirtualKeyboardRepeat(osk.kb, &out))
		return 0;
	send_output(&out);
	wl_event_source_timer_update(osk.repeatTimer, REPEAT_RATE);
	return 0;
}

static bool down_at(int id, double lx, double ly)
{
	int kx, ky, key;

	if (!inside(lx, ly) || osk.finger != -1)
		return inside(lx, ly);	/* a second finger on it: nothing, but it is ours */
	kx = (int)lx - osk.x;
	ky = (int)ly - osk.y;
	osk.finger = id;
	if (WMVirtualKeyboardInHandle(osk.kb, kx, ky)) {
		osk.dragging = true;
		osk.grabDx = kx;
		osk.grabDy = ky;
		return true;
	}
	key = WMVirtualKeyboardKeyAt(osk.kb, kx, ky);
	WMVirtualKeyboardPress(osk.kb, key);
	redraw();
	if (key >= 0 && WMVirtualKeyboardKeyRepeats(osk.kb, key))
		wl_event_source_timer_update(osk.repeatTimer, REPEAT_DELAY);
	return true;
}

static void motion_at(int id, double lx, double ly)
{
	if (osk.finger != id)
		return;
	if (osk.dragging) {
		/* dragged by its bar: anywhere on the monitor, never off it */
		int x = (int)lx - osk.grabDx, y = (int)ly - osk.grabDy;

		x = x < osk.area.x ? osk.area.x : x + osk.w > osk.area.x + osk.area.width ? osk.area.x + osk.area.width - osk.w : x;
		y = y < osk.area.y ? osk.area.y : y + osk.h > osk.area.y + osk.area.height ? osk.area.y + osk.area.height - osk.h : y;
		osk.x = x;
		osk.y = y;
		osk.moved = true;
		show_frame();
		return;
	}
	{
		/* the finger slid to another key: that one */
		int key = WMVirtualKeyboardKeyAt(osk.kb, (int)lx - osk.x, (int)ly - osk.y);

		WMVirtualKeyboardPress(osk.kb, key);
		wl_event_source_timer_update(osk.repeatTimer, key >= 0 && WMVirtualKeyboardKeyRepeats(osk.kb, key) ?
					     REPEAT_DELAY : 0);
		redraw();
	}
}

static void up_at(int id)
{
	WMVKOutput out;

	if (osk.finger != id)
		return;
	osk.finger = -1;
	wl_event_source_timer_update(osk.repeatTimer, 0);
	if (osk.dragging) {
		osk.dragging = false;
		return;
	}
	if (WMVirtualKeyboardRelease(osk.kb, &out)) {
		if (out.hide) {
			osk.field = NULL;	/* not again until a field takes the keys again */
			hide();
			return;
		}
		send_output(&out);
	}
	redraw();
}

bool osk_touch_down(int id, double lx, double ly, uint32_t time)
{
	(void)time;
	return down_at(id, lx, ly);
}

void osk_touch_motion(int id, double lx, double ly, uint32_t time)
{
	(void)time;
	motion_at(id, lx, ly);
}

void osk_touch_up(int id, uint32_t time)
{
	(void)time;
	up_at(id);
}

void osk_touch_cancel(int id)
{
	if (osk.finger != id)
		return;
	osk.finger = -1;
	osk.dragging = false;
	wl_event_source_timer_update(osk.repeatTimer, 0);
	WMVirtualKeyboardCancel(osk.kb);
	redraw();
}

/* the mouse on it: its left button as a finger */
bool osk_button(struct wm_server *server, uint32_t button, bool pressed)
{
	if (button != 0x110)
		return inside(server->cursor->x, server->cursor->y);
	if (pressed)
		return down_at(-2, server->cursor->x, server->cursor->y);
	if (osk.finger != -2)
		return false;
	up_at(-2);
	return true;
}

bool osk_pointer_motion(double lx, double ly)
{
	if (osk.finger != -2)
		return inside(lx, ly);
	motion_at(-2, lx, ly);
	return true;
}

/* --- setup ------------------------------------------------------------------------------- */

void osk_init(struct wm_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	osk.server = server;
	wl_list_init(&osk.inputs);
	osk.manager = wlr_text_input_manager_v3_create(server->display);
	osk.newInput.notify = new_input;
	wl_signal_add(&osk.manager->events.new_text_input, &osk.newInput);
	osk.focusChange.notify = focus_change;
	wl_signal_add(&server->seat->keyboard_state.events.focus_change, &osk.focusChange);
	osk.animTimer = wl_event_loop_add_timer(loop, anim_step, NULL);
	osk.repeatTimer = wl_event_loop_add_timer(loop, repeat_step, NULL);
	osk.hideTimer = wl_event_loop_add_timer(loop, hide_later, NULL);
	wlr_keyboard_init(&osk.keyboard, &keyboard_impl, "waymaker-virtual-keyboard");
	osk.keyboardReady = true;
	check_layout();
}

/* wlroots wants every listener gone before its objects */
void osk_finish(void)
{
	if (osk.server == NULL)
		return;
	wl_list_remove(&osk.newInput.link);
	wl_list_remove(&osk.focusChange.link);
	if (osk.keyboardReady)
		wlr_keyboard_finish(&osk.keyboard);
	osk.keyboardReady = false;
	osk.server = NULL;
}

/* the preferences changed: the layout of its keys */
void osk_apply(void)
{
	if (osk.server == NULL)
		return;
	check_layout();
	if (strcasecmp(mode(), "Never") == 0)
		hide();
	else if (osk.shown) {
		if (osk.w == 0)
			place();
		redraw();
		show_frame();
	}
}
