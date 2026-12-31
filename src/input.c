/*
 * input.c -- keyboards, pointers and the cursor
 *
 * Key bindings use Mod: ModifierKey, else the modifier of the session
 * (Alt; --mod):
 *
 *   Mod+Return        a terminal (wterm)
 *   Alt+Tab, Mod+Tab  the switch panel: Tab / Shift+Tab / arrows choose,
 *                     letting Alt go activates, Escape cancels (switcher.c)
 *   Mod+Shift+Q       close the focused window
 *   Mod+Shift+E       quit Waymaker
 *   MouseMod+drag     move (button 1) or resize (button 3) a window
 *                     (MouseModifierKey, Mod when not set)
 *   title bar drag    to an edge: a half, a corner: a quarter, the top:
 *                     maximized; a maximized one dragged comes back (snap.c)
 *   F12               the root menu (also the right button on the workspace)
 *   Ctrl+Escape       the window menu of the focused window (also the right
 *                     button on a title bar)
 *   middle button     on the workspace: the window list (winmenu.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

/* --- keyboard ------------------------------------------------------------ */

/* the keys of the switch panel while it shows (every other key is ours too) */
static bool switcher_key(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	switch (sym) {
	case XKB_KEY_Tab:
	case XKB_KEY_ISO_Left_Tab:
		switcher_step(server, (mods & WLR_MODIFIER_SHIFT) || sym == XKB_KEY_ISO_Left_Tab ? -1 : 1, 0);
		break;
	case XKB_KEY_Right:
	case XKB_KEY_Down:
		switcher_step(server, 1, 0);
		break;
	case XKB_KEY_Left:
	case XKB_KEY_Up:
		switcher_step(server, -1, 0);
		break;
	case XKB_KEY_Escape:
		switcher_finish(server, false);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		switcher_finish(server, true);
		break;
	default:
		break;
	}
	return true;
}

static struct wm_view *focused_view(struct wm_server *server)
{
	struct wm_view *v;

	wl_list_for_each(v, &server->views, link)
		if (v->focused && v->mapped)
			return v;
	return NULL;
}

/*
 * The keys of the Waymaker domain (defaults.c), with Window Maker's
 * names and our defaults; WPrefs changes them.
 */
static bool bound_key(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	struct wm_view *focused = focused_view(server);
	char name[40], fallback[40];
	int i;

	if (defaults_binding(server, "RootMenuKey", "F12", mods, sym)) {
		rootmenu_open(server, (int)server->cursor->x, (int)server->cursor->y, true);
		return true;
	}
	if (defaults_binding(server, "WindowListKey", "F11", mods, sym)) {
		winlist_open(server, (int)server->cursor->x, (int)server->cursor->y, true);
		return true;
	}
	if (defaults_binding(server, "WorkspaceMapKey", "Mod+W", mods, sym)) {
		workspace_map_open(server);
		return true;
	}
	if (defaults_binding(server, "NextWorkspaceKey", "Mod+Control+Right", mods, sym)) {
		workspace_step(server, 1);
		return true;
	}
	if (defaults_binding(server, "PrevWorkspaceKey", "Mod+Control+Left", mods, sym)) {
		workspace_step(server, -1);
		return true;
	}
	for (i = 0; i < 10; i++) {
		snprintf(name, sizeof(name), "Workspace%dKey", i + 1);
		snprintf(fallback, sizeof(fallback), "Mod+%d", (i + 1) % 10);
		if (defaults_binding(server, name, fallback, mods, sym)) {
			workspace_switch(server, i);
			return true;
		}
		snprintf(name, sizeof(name), "MoveToWorkspace%dKey", i + 1);
		snprintf(fallback, sizeof(fallback), "Mod+Shift+%d", (i + 1) % 10);
		if (focused && defaults_binding(server, name, fallback, mods, sym)) {
			workspace_move_view(focused, i);
			return true;
		}
	}
	if (focused == NULL)
		return false;
	if (defaults_binding(server, "MoveToNextWorkspaceKey", "Mod+Control+Shift+Right", mods, sym)) {
		workspace_move_view(focused, workspace_current() + 1);
		workspace_switch(server, workspace_current() + 1);
		return true;
	}
	if (defaults_binding(server, "MoveToPrevWorkspaceKey", "Mod+Control+Shift+Left", mods, sym)) {
		if (workspace_current() > 0) {
			workspace_move_view(focused, workspace_current() - 1);
			workspace_switch(server, workspace_current() - 1);
		}
		return true;
	}
	if (defaults_binding(server, "WindowMenuKey", "Control+Escape", mods, sym)) {
		winmenu_open(server, focused, 0, true);
		return true;
	}
	if (defaults_binding(server, "MiniaturizeKey", "Mod+M", mods, sym)) {
		view_minimize(focused);
		return true;
	}
	if (defaults_binding(server, "HideKey", "Mod+H", mods, sym)) {
		struct wm_view *v, *tmp;
		const char *app = view_app_id(focused);

		wl_list_for_each_safe(v, tmp, &server->views, link)
			if (v->mapped && !v->minimized && (v == focused || (app && view_app_id(v) &&
									    strcmp(app, view_app_id(v)) == 0)))
				view_minimize(v);
		return true;
	}
	if (defaults_binding(server, "MaximizeKey", "None", mods, sym)) {
		view_toggle_maximized(focused);
		return true;
	}
	if (defaults_binding(server, "ShadeKey", "None", mods, sym)) {
		view_set_shaded(focused, !focused->shaded);
		return true;
	}
	if (defaults_binding(server, "CloseWindowKey", "Mod+Shift+Q", mods, sym)) {
		view_close(focused);
		return true;
	}
	if (defaults_binding(server, "MoveResizeKey", "None", mods, sym)) {
		kbdmove_start(focused);
		return true;
	}
	if (defaults_binding(server, "SelectKey", "Mod+Shift+S", mods, sym)) {
		view_toggle_selected(focused);
		return true;
	}
	return false;
}

static bool handle_keybinding(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

	/* under the login screen every key is the login screen's */
	if (server->greeter)
		return false;
	if (server->switcher.active)
		return switcher_key(server, mods, sym);
	/* wmshot is choosing an area or a window: Escape gives up */
	if (shot_key(sym))
		return true;
	/* PartialCaptureKey pressed and no drag yet: Escape gives up */
	if (sym == XKB_KEY_Escape && server->capture_pending && !server->selecting) {
		server->capture_pending = false;
		return true;
	}
	/* MarkSetKey...: the next key is the mark's name */
	if (keys_capturing())
		return keys_capture(server, mods, sym);
	/* Alt+Tab, as every desktop, and Mod+Tab: the switch panel */
	if ((sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) &&
	    (mods & (server->modifier | WLR_MODIFIER_ALT))) {
		switcher_step(server, shift || sym == XKB_KEY_ISO_Left_Tab ? -1 : 1,
			      mods & (server->modifier | WLR_MODIFIER_ALT));
		return true;
	}
	/* the workspace map has the keys while it shows */
	if (workspace_map_active())
		return workspace_map_key(server, sym);
	/* Resize/Move from the keyboard has every key while it lasts */
	if (kbdmove_active())
		return kbdmove_key(server, mods, sym);
	if (bound_key(server, mods, sym))
		return true;
	/* the rest of Window Maker's (keys.c) */
	if (keys_shortcut(server, focused_view(server), mods, sym))
		return true;
	/* the SHORTCUT keys of the root menu's entries */
	if (rootmenu_shortcut(server, mods, sym))
		return true;
	/* the user's own (CustomShortcuts, WPrefs) */
	if (rootmenu_custom_shortcut(server, mods, sym))
		return true;
	if ((mods & server->modifier) == 0)
		return false;
	switch (sym) {
	case XKB_KEY_Return:
		spawn(session_terminal(server));
		return true;
	case XKB_KEY_e:
	case XKB_KEY_E:
		if (!shift)
			return false;
		session_logout(server);
		return true;
	default:
		return false;
	}
}

/* the modifiers to the client; while Super makes F keys of the digits, without Super */
static void send_modifiers(struct wm_keyboard *keyboard)
{
	struct wlr_keyboard *kb = keyboard->wlr_keyboard;
	struct wlr_keyboard_modifiers m = kb->modifiers;

	if (keyboard->fkeys_held > 0 && kb->keymap) {
		xkb_mod_index_t logo = xkb_keymap_mod_get_index(kb->keymap, XKB_MOD_NAME_LOGO);

		if (logo != XKB_MOD_INVALID) {
			m.depressed &= ~(1u << logo);
			m.latched &= ~(1u << logo);
		}
	}
	if (imrelay_modifiers(kb, &m))
		return;
	wlr_seat_set_keyboard(keyboard->server->seat, kb);
	wlr_seat_keyboard_notify_modifiers(keyboard->server->seat, &m);
}

static void keyboard_modifiers(struct wl_listener *listener, void *data)
{
	struct wm_keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);

	(void)data;
	send_modifiers(keyboard);
	/* the modifier of Alt+Tab let go: the window chosen */
	if (keyboard->server->switcher.active &&
	    (wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) & keyboard->server->switcher.modifier) == 0)
		switcher_finish(keyboard->server, true);
}

/*
 * keyboard-shortcuts-inhibit: a client asks for every key while it has the
 * keyboard (WPrefs capturing a binding); honoured at once, only for the
 * focused surface.
 */
static void new_inhibitor(struct wl_listener *listener, void *data)
{
	(void)listener;
	wlr_keyboard_shortcuts_inhibitor_v1_activate(data);
}

static bool shortcuts_inhibited(struct wm_server *server)
{
	struct wlr_surface *focused = server->seat->keyboard_state.focused_surface;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *in;

	if (server->inhibit == NULL || focused == NULL)
		return false;
	wl_list_for_each(in, &server->inhibit->inhibitors, link)
		if (in->active && in->surface == focused)
			return true;
	return false;
}

/* Super with the key itself (1 ... =, without what Shift makes of it) is a binding: done */
static bool bound_with_super(struct wm_keyboard *keyboard, struct wlr_keyboard_key_event *event, uint32_t mods)
{
	struct wlr_keyboard *kb = keyboard->wlr_keyboard;
	uint32_t keycode = event->keycode + 8;	/* libinput -> xkb */
	xkb_layout_index_t layout = xkb_state_key_get_layout(kb->xkb_state, keycode);
	const xkb_keysym_t *base;
	int nbase = layout == XKB_LAYOUT_INVALID ? 0 :
		xkb_keymap_key_get_syms_by_level(kb->keymap, keycode, layout, 0, &base);

	return nbase > 0 && handle_keybinding(keyboard->server, mods, base[0]);
}

/*
 * A keyboard whose top row is no F keys (function_row): Super with
 * 1 ... 9, 0, -, = is F1 ... F12, without Super. A binding of Super with
 * the key itself comes first (Mod+1 when Mod is Super); then the
 * compositor's bindings of the F key (F11, F12 of Window Maker), else the
 * client; the release goes where the press went.
 */
static bool super_function_key(struct wm_keyboard *keyboard, struct wlr_keyboard_key_event *event, uint32_t mods)
{
	/* evdev: KEY_F1 ... KEY_F10 are 59 ... 68, KEY_F11 87, KEY_F12 88 */
	static const int fkey[12] = { 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88 };
	struct wm_server *server = keyboard->server;
	int i = (int)event->keycode - 2;	/* KEY_1 is 2, ... KEY_0 11, KEY_MINUS 12, KEY_EQUAL 13 */
	xkb_keysym_t sym = XKB_KEY_F1 + (xkb_keysym_t)i;
	uint32_t held = mods;	/* with Super */

	if (!keyboard->function_row || i < 0 || i >= 12)
		return false;
	mods &= ~(uint32_t)WLR_MODIFIER_LOGO;
	if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
		int f = keyboard->fkeys[i];

		if (f == 0)
			return false;
		keyboard->fkeys[i] = 0;
		keyboard->fkeys_held--;
		if (f > 0) {
			wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
			wlr_seat_keyboard_notify_key(server->seat, event->time_msec, (uint32_t)f, event->state);
		} else if (embed_has_grab()) {
			embed_key(sym, "", false, mods, event->time_msec);
		}
		send_modifiers(keyboard);
		return true;
	}
	if ((wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) & WLR_MODIFIER_LOGO) == 0)
		return false;
	if (keyboard->fkeys[i] != 0)
		return true;
	keyboard->fkeys_held++;
	if (!embed_has_grab() && !shortcuts_inhibited(server) && bound_with_super(keyboard, event, held)) {
		keyboard->fkeys[i] = -fkey[i];
		return true;
	}
	if (embed_has_grab()) {
		/* an open menu has the keyboard */
		embed_key(sym, "", true, mods, event->time_msec);
		keyboard->fkeys[i] = -fkey[i];
		return true;
	}
	if (!shortcuts_inhibited(server) && handle_keybinding(server, mods, sym)) {
		keyboard->fkeys[i] = -fkey[i];
		return true;
	}
	keyboard->fkeys[i] = fkey[i];
	send_modifiers(keyboard);
	wlr_seat_keyboard_notify_key(server->seat, event->time_msec, (uint32_t)fkey[i], event->state);
	return true;
}

/*
 * Control+Alt+F1 ... F12 (XF86Switch_VT_1 ... 12 in the keymap): another
 * virtual terminal, before anything else sees the key: a menu, a client
 * holding the keys, the login screen. The seat (logind or seatd) does it:
 * the terminal shown is the kernel's again (the console has its keyboard
 * back), and coming back here gives ours back. Not nested, nor off screen:
 * only with a session of our own. The release goes nowhere.
 */
static bool switch_vt(struct wm_keyboard *keyboard, const xkb_keysym_t *syms, int nsyms, uint32_t keycode, bool pressed)
{
	struct wm_server *server = keyboard->server;
	int i;

	if (server->session == NULL || server->nested)
		return false;
	for (i = 0; i < nsyms; i++)
		if (syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) {
			unsigned vt = (unsigned)(syms[i] - XKB_KEY_XF86Switch_VT_1 + 1);

			if (pressed) {
				keyboard->vt_key = keycode;
				if (!wlr_session_change_vt(server->session, vt))
					wlr_log(WLR_ERROR, "no virtual terminal %u", vt);
			}
			return true;
		}
	/* the F key let go after Control or Alt was: it was ours too */
	if (!pressed && keyboard->vt_key == keycode) {
		keyboard->vt_key = 0;
		return true;
	}
	return false;
}

static void keyboard_key(struct wl_listener *listener, void *data)
{
	struct wm_keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct wm_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	uint32_t keycode = event->keycode + 8;	/* libinput -> xkb */
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms), i;
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
	bool handled = false;

	idle_activity();	/* the screen comes back, the countdowns start again */
	if (switch_vt(keyboard, syms, nsyms, keycode, event->state == WL_KEYBOARD_KEY_STATE_PRESSED))
		return;
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED)
		osk_physical_input();	/* a real key: VirtualKeyboard = Touch waits for the screen again */
	else
		mediakeys_release(keycode);	/* a volume or brightness key held stops repeating */
	if (super_function_key(keyboard, event, mods))
		return;
	/* the power button: PowerButtonAction, even over a menu or a client holding the keys */
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (i = 0; i < nsyms; i++)
			if (powerkey_press(server, syms[i]))
				return;
	} else {
		for (i = 0; i < nsyms; i++)
			if (powerkey_release(syms[i]))
				return;
	}
	/* an open menu has the keyboard */
	if (embed_has_grab()) {
		char text[8] = "";

		xkb_state_key_get_utf8(keyboard->wlr_keyboard->xkb_state, keycode, text, sizeof(text));
		for (i = 0; i < nsyms; i++)
			embed_key(syms[i], text, event->state == WL_KEYBOARD_KEY_STATE_PRESSED, mods,
				  event->time_msec);
		return;
	}
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED && !shortcuts_inhibited(server)) {
		/* the key itself, without what Shift makes of it: Mod+Shift+1 is 1, not ! */
		struct xkb_keymap *keymap = keyboard->wlr_keyboard->keymap;
		xkb_layout_index_t layout = xkb_state_key_get_layout(keyboard->wlr_keyboard->xkb_state, keycode);
		const xkb_keysym_t *base;
		int nbase = layout == XKB_LAYOUT_INVALID ? 0 :
			xkb_keymap_key_get_syms_by_level(keymap, keycode, layout, 0, &base);

		if (nbase > 0 && !kbdmove_active() && !server->switcher.active && (mods & WLR_MODIFIER_SHIFT)) {
			for (i = 0; i < nbase; i++)
				handled = handle_keybinding(server, mods, base[i]) || handled;
			/* none: what Shift makes of it (Mod+Shift+less, typed by Shift and the comma key on
			 * some keyboards, a key of its own on others) */
			for (i = 0; !handled && i < nsyms; i++)
				if (syms[i] != base[0])
					handled = handle_keybinding(server, mods, syms[i]);
		} else {
			/* the media keys when nothing bound them: volume, brightness (mediakeys.c) */
			for (i = 0; i < nsyms; i++)
				handled = handle_keybinding(server, mods, syms[i]) ||
					  mediakeys_press(server, keyboard->wlr_keyboard, keycode, syms[i]) || handled;
		}
	}
	if (!handled && imrelay_key(keyboard->wlr_keyboard, event))
		handled = true;	/* an input method grabs the keyboard: it gives back what it does not take */
	if (!handled) {
		wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(server->seat, event->time_msec, event->keycode, event->state);
	}
}

static void update_capabilities(struct wm_server *server);

static void keyboard_destroy(struct wl_listener *listener, void *data)
{
	struct wm_keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
	struct wm_server *server = keyboard->server;

	(void)data;
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
	update_capabilities(server);	/* the last one gone: the programs are told, and again when one comes */
}

/*
 * --- the keyboard of the preferences -----------------------------------------
 *
 * KeyboardLayout ("us", "br", "us,br"...), KeyboardVariant ("abnt2",
 * "intl"...), KeyboardModel ("pc105"...) and KeyboardOptions
 * ("grp:alt_shift_toggle,caps:escape"...) are the XKB names of the keymap
 * every keyboard gets; empty, those of XKB_DEFAULT_LAYOUT... (the system's
 * otherwise). KeyboardRepeatRate (keys a second) and KeyboardRepeatDelay
 * (ms) the repeat. Saved by WPrefs, they apply at once: the keymap is
 * compiled again only when a name changed, and one that does not compile
 * leaves the one in use.
 */

static struct {
	struct xkb_keymap *keymap;	/* what the keyboards have */
	char *names[4];	/* layout, variant, model, options it was compiled from */
} kbd;

static const char *const kbdKeys[4] = { "KeyboardLayout", "KeyboardVariant", "KeyboardModel", "KeyboardOptions" };

static const char *nonempty(const char *s)
{
	return s && *s ? s : NULL;
}

static bool same_text(const char *a, const char *b)
{
	return strcmp(a ? a : "", b ? b : "") == 0;
}

/* the keymap of the preferences, made again only when they changed; true when it is new */
static bool configured_keymap(void)
{
	const char *now[4];
	struct xkb_rule_names names = { 0 };
	struct xkb_context *context;
	struct xkb_keymap *keymap;
	int i;
	bool changed = kbd.keymap == NULL;

	for (i = 0; i < 4; i++) {
		now[i] = defaults_string(kbdKeys[i], "");
		if (!same_text(now[i], kbd.names[i]))
			changed = true;
	}
	if (!changed)
		return false;
	names.layout = nonempty(now[0]);
	names.variant = nonempty(now[1]);
	names.model = nonempty(now[2]);
	names.options = nonempty(now[3]);
	context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (context == NULL)
		return false;
	keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (keymap == NULL)
		wlr_log(WLR_ERROR, "keyboard: no keymap for layout \"%s\" variant \"%s\" model \"%s\" options \"%s\"",
			now[0], now[1], now[2], now[3]);
	if (keymap == NULL && kbd.keymap == NULL)	/* at the start: the system's */
		keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	xkb_context_unref(context);
	/* remembered even when it failed: not compiled again each second */
	for (i = 0; i < 4; i++) {
		free(kbd.names[i]);
		kbd.names[i] = strdup(now[i]);
	}
	if (keymap == NULL)
		return false;
	if (kbd.keymap)
		xkb_keymap_unref(kbd.keymap);
	kbd.keymap = keymap;
	wlr_log(WLR_INFO, "keyboard: layout \"%s\" variant \"%s\" model \"%s\" options \"%s\"", now[0], now[1],
		now[2], now[3]);
	return true;
}

static void apply_repeat(struct wlr_keyboard *wlr_keyboard)
{
	int rate = defaults_int("KeyboardRepeatRate", 25), delay = defaults_int("KeyboardRepeatDelay", 600);

	rate = rate < 0 ? 0 : rate > 200 ? 200 : rate;
	delay = delay < 100 ? 100 : delay > 5000 ? 5000 : delay;
	if (wlr_keyboard->repeat_info.rate != rate || wlr_keyboard->repeat_info.delay != delay)
		wlr_keyboard_set_repeat_info(wlr_keyboard, rate, delay);
}

void input_apply_keyboard(struct wm_server *server)
{
	struct wm_keyboard *keyboard;
	bool fresh = configured_keymap();

	wl_list_for_each(keyboard, &server->keyboards, link) {
		if (fresh && kbd.keymap)
			wlr_keyboard_set_keymap(keyboard->wlr_keyboard, kbd.keymap);
		apply_repeat(keyboard->wlr_keyboard);
	}
}

/*
 * The keyboard's top row is no F keys: the kernel gives the order of its
 * keys in function_row_physmap, on the device the input belongs to
 * (atkbd's serio, cros_ec_keyb, the HID of a USB one).
 */
static bool has_function_row(struct wlr_input_device *device)
{
	struct libinput_device *li;
	char path[PATH_MAX];

	if (!wlr_input_device_is_libinput(device) || (li = wlr_libinput_get_device_handle(device)) == NULL)
		return false;
	snprintf(path, sizeof(path), "/sys/class/input/%s/device/device/function_row_physmap",
		 libinput_device_get_sysname(li));
	return access(path, R_OK) == 0;
}

static void new_keyboard(struct wm_server *server, struct wlr_input_device *device)
{
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct wm_keyboard *keyboard = calloc(1, sizeof(*keyboard));

	if (keyboard == NULL)
		return;
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->function_row = has_function_row(device);
	if (keyboard->function_row)
		wlr_log(WLR_INFO, "%s: top row without F keys, Super + 1 ... = are F1 ... F12", device->name);
	/* the layout of the preferences (the others get it too if it just changed) */
	input_apply_keyboard(server);
	if (kbd.keymap)
		wlr_keyboard_set_keymap(wlr_keyboard, kbd.keymap);
	apply_repeat(wlr_keyboard);

	keyboard->modifiers.notify = keyboard_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);
	wlr_seat_set_keyboard(server->seat, wlr_keyboard);
	wl_list_insert(&server->keyboards, &keyboard->link);
}

/* --- the mouse of the preferences ------------------------------------------- */

#define MAX_POINTERS 16
static struct wlr_input_device *pointers[MAX_POINTERS];
static struct wl_listener pointerGone[MAX_POINTERS];

static void pointer_destroy(struct wl_listener *listener, void *data)
{
	int i;

	(void)data;
	for (i = 0; i < MAX_POINTERS; i++)
		if (&pointerGone[i] == listener) {
			wl_list_remove(&listener->link);
			pointers[i] = NULL;
		}
}

/*
 * The settings of libinput for a mouse or a touchpad (a device that can tap
 * is a touchpad); devices of a nested session have none.
 *
 *   both:      MouseSpeed / TouchpadSpeed (Window Maker's 0 to 4, 2 the usual
 *              one, as libinput's -1 to 1), MouseLeftHanded / TouchpadLeftHanded,
 *              MouseNaturalScrolling (NO) / TouchpadNaturalScrolling (YES),
 *              MouseAccelProfile (Adaptive, Flat), MouseMiddleEmulation (NO)
 *   touchpads: TouchpadTapToClick (YES), TouchpadTapAndDrag (YES),
 *              TouchpadDragLock (NO), TouchpadDisableWhileTyping (YES),
 *              TouchpadScrollMethod (TwoFingers, Edge, None),
 *              TouchpadClickMethod (Areas: the bottom of the pad is the
 *              right button; Fingers: two fingers right, three middle),
 *              TouchpadMiddleEmulation (NO)
 */
static double speed_of(const char *key)
{
	double speed = (atof(defaults_string(key, "2.0")) - 2.0) / 2.0;

	return speed < -1.0 ? -1.0 : speed > 1.0 ? 1.0 : speed;
}

static bool is_touchpad(struct libinput_device *li)
{
	return libinput_device_config_tap_get_finger_count(li) > 0;
}

/*
 * A Synaptics touchpad on PS/2 may count three fingers for a moment when two
 * go down: libinput takes them for a swipe and stays with it, now of two
 * fingers (it starts none with two on purpose), and nothing scrolls. What a
 * swipe of two of this pointer is multiplied by to be the scrolling it was
 * meant to be; 0: it is not one of these, or two fingers do not scroll.
 * TouchpadSpeed changes the swipes and not the scrolling: taken out, with the
 * factors of libinput (filter-touchpad.c, filter-touchpad-flat.c).
 */
double input_swipe2_scroll(struct wlr_pointer *pointer, bool *natural)
{
	struct libinput_device *li;
	double speed, factor;

	if (!wlr_input_device_is_libinput(&pointer->base) ||
	    (li = wlr_libinput_get_device_handle(&pointer->base)) == NULL)
		return 0;
	/* PS/2's vendor 2, psmouse's PSMOUSE_SYNAPTICS */
	if (libinput_device_get_id_vendor(li) != 0x0002 || libinput_device_get_id_product(li) != 0x0007 ||
	    !is_touchpad(li) || libinput_device_config_scroll_get_method(li) != LIBINPUT_CONFIG_SCROLL_2FG)
		return 0;
	*natural = libinput_device_config_scroll_get_natural_scroll_enabled(li);
	speed = libinput_device_config_accel_get_speed(li);
	if (libinput_device_config_accel_get_profile(li) == LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT)
		factor = fmax(0.005, 1.0 + speed);
	else
		factor = pow(speed + 1.0, 2.38) * 0.95 + 0.05;
	return 1.0 / factor;
}

static void apply_pointer(struct wlr_input_device *device)
{
	struct libinput_device *li;
	bool pad;
	const char *v;

	if (!wlr_input_device_is_libinput(device))
		return;
	li = wlr_libinput_get_device_handle(device);
	if (li == NULL)
		return;
	pad = is_touchpad(li);
	if (libinput_device_config_accel_is_available(li)) {
		libinput_device_config_accel_set_speed(li, speed_of(pad ? "TouchpadSpeed" : "MouseSpeed"));
		if (!pad) {
			v = defaults_string("MouseAccelProfile", "Adaptive");
			libinput_device_config_accel_set_profile(li, strcasecmp(v, "Flat") == 0 ?
								LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT :
								LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE);
		}
	}
	if (libinput_device_config_left_handed_is_available(li))
		libinput_device_config_left_handed_set(li, defaults_bool(pad ? "TouchpadLeftHanded" : "MouseLeftHanded",
									 false));
	if (libinput_device_config_scroll_has_natural_scroll(li))
		libinput_device_config_scroll_set_natural_scroll_enabled(li,
			defaults_bool(pad ? "TouchpadNaturalScrolling" : "MouseNaturalScrolling", pad));
	if (libinput_device_config_middle_emulation_is_available(li))
		libinput_device_config_middle_emulation_set_enabled(li,
			defaults_bool(pad ? "TouchpadMiddleEmulation" : "MouseMiddleEmulation", false) ?
			LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED : LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED);
	if (!pad)
		return;
	libinput_device_config_tap_set_enabled(li, defaults_bool("TouchpadTapToClick", true) ?
					       LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
	libinput_device_config_tap_set_drag_enabled(li, defaults_bool("TouchpadTapAndDrag", true) ?
						    LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
	libinput_device_config_tap_set_drag_lock_enabled(li, defaults_bool("TouchpadDragLock", false) ?
							 LIBINPUT_CONFIG_DRAG_LOCK_ENABLED :
							 LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
	if (libinput_device_config_dwt_is_available(li))
		libinput_device_config_dwt_set_enabled(li, defaults_bool("TouchpadDisableWhileTyping", true) ?
						       LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
	v = defaults_string("TouchpadScrollMethod", "TwoFingers");
	{
		uint32_t methods = libinput_device_config_scroll_get_methods(li);
		enum libinput_config_scroll_method m = strcasecmp(v, "Edge") == 0 ? LIBINPUT_CONFIG_SCROLL_EDGE :
			strcasecmp(v, "None") == 0 ? LIBINPUT_CONFIG_SCROLL_NO_SCROLL : LIBINPUT_CONFIG_SCROLL_2FG;

		if (m == LIBINPUT_CONFIG_SCROLL_NO_SCROLL || (methods & m))
			libinput_device_config_scroll_set_method(li, m);
	}
	v = defaults_string("TouchpadClickMethod", "Areas");
	{
		uint32_t methods = libinput_device_config_click_get_methods(li);
		enum libinput_config_click_method m = strcasecmp(v, "Fingers") == 0 ?
			LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER : LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS;

		if (methods & m)
			libinput_device_config_click_set_method(li, m);
	}
}

/* a modifier as the preferences write it (Mod1, Mod4, Control); 0 for empty or unknown */
static uint32_t modifier_named(const char *name)
{
	if (strcasecmp(name, "Mod1") == 0 || strcasecmp(name, "Alt") == 0)
		return WLR_MODIFIER_ALT;
	if (strcasecmp(name, "Mod4") == 0 || strcasecmp(name, "Super") == 0)
		return WLR_MODIFIER_LOGO;
	if (strcasecmp(name, "Control") == 0)
		return WLR_MODIFIER_CTRL;
	return 0;
}

void input_apply_mouse(struct wm_server *server)
{
	int i;

	input_apply_cursor_theme(server);
	/* ModifierKey (empty: the session's): Mod in the key bindings */
	server->modifier = modifier_named(defaults_string("ModifierKey", ""));
	if (server->modifier == 0)
		server->modifier = server->session_modifier;
	/* MouseModifierKey (empty: Mod): held, the buttons move and resize windows, the wheel resizes */
	server->mouse_modifier = modifier_named(defaults_string("MouseModifierKey", ""));
	if (server->mouse_modifier == 0)
		server->mouse_modifier = server->modifier;
	for (i = 0; i < MAX_POINTERS; i++)
		if (pointers[i])
			apply_pointer(pointers[i]);
}

static int touchscreens;

/* what the seat offers: always a pointer; a keyboard while there is one (or a touchscreen, for the virtual keyboard) */
static void update_capabilities(struct wm_server *server)
{
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;

	if (touchscreens > 0)
		caps |= WL_SEAT_CAPABILITY_TOUCH | WL_SEAT_CAPABILITY_KEYBOARD;
	if (!wl_list_empty(&server->keyboards))
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	wlr_seat_set_capabilities(server->seat, caps);
}

void input_add_device(struct wm_server *server, struct wlr_input_device *device)
{
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		new_keyboard(server, device);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		wlr_cursor_attach_input_device(server->cursor, device);
		{
			int i;

			for (i = 0; i < MAX_POINTERS && pointers[i]; i++)
				;
			if (i < MAX_POINTERS) {
				pointers[i] = device;
				pointerGone[i].notify = pointer_destroy;
				wl_signal_add(&device->events.destroy, &pointerGone[i]);
			}
			apply_pointer(device);
		}
		break;
	case WLR_INPUT_DEVICE_TOUCH:
		/* a touchscreen: its touches through the cursor (touch.c), on the monitor it is mapped to */
		wlr_cursor_attach_input_device(server->cursor, device);
		touchscreens++;
		break;
	case WLR_INPUT_DEVICE_SWITCH:
		lid_add_switch(server, device);	/* the laptop's lid (lid.c) */
		break;
	default:
		break;
	}
	update_capabilities(server);
}

static void server_new_input(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, new_input);

	input_add_device(server, data);
}

/* --- frames ---------------------------------------------------------------- */

/* the area constants of libwings (WMDecoArea*), without its headers here */
enum { AREA_CONTENT, AREA_TITLE, AREA_MINI, AREA_CLOSE, AREA_MAX, AREA_RESIZE_LEFT, AREA_RESIZE, AREA_RESIZE_RIGHT };
enum { BUTTON_MINI = 1, BUTTON_CLOSE = 2, BUTTON_MAX = 3 };

static int area_button(int area)
{
	return area == AREA_MINI ? BUTTON_MINI : area == AREA_CLOSE ? BUTTON_CLOSE : area == AREA_MAX ? BUTTON_MAX : 0;
}

/*
 * A double click on the title bar: TitleBarDoubleClick (Maximize; Shade:
 * only the title bar left, again: the whole window; FullScreen; None).
 * Not set: Window Maker's DbClickFullScreen (YES: full screen) or Maximize.
 */
static void title_double_click(struct wm_view *view)
{
	const char *action = defaults_string("TitleBarDoubleClick", NULL);

	if (action == NULL)
		action = defaults_bool("DbClickFullScreen", false) ? "FullScreen" : "Maximize";
	if (strcasecmp(action, "Shade") == 0)
		view_set_shaded(view, !view->shaded);
	else if (strcasecmp(action, "FullScreen") == 0)
		view_toggle_fullscreen(view);
	else if (strcasecmp(action, "None") != 0)
		view_toggle_maximized(view);
}

/* how far the pointer goes, the button held on a title bar, before the window moves: less is a click */
#define MOVE_DISTANCE 4

/*
 * The second press of a double click on a title bar: the window of the
 * first, wherever it is now (the first turned its cascade: slid to the
 * front, another one under the pointer), the pointer still where it was
 */
static bool title_second_click(struct wm_server *server, uint32_t button, uint32_t time)
{
	struct wm_view *view = server->title_click_view;
	double dx = server->cursor->x - server->title_click_x, dy = server->cursor->y - server->title_click_y;

	if (view == NULL || button != 0x110)
		return false;
	server->title_click_view = NULL;
	if (time - server->title_click_time >= (uint32_t)defaults_int("DoubleClickTime", 250) ||
	    dx * dx + dy * dy >= MOVE_DISTANCE * MOVE_DISTANCE || !view->mapped || view->minimized)
		return false;
	view_settle_place(view);	/* a place asked by the first click: there now */
	view_focus(view, view_surface(view));
	title_double_click(view);
	return true;
}

/* a press on a frame: buttons, moving by the title, resizing by the resize bar */
static void frame_press(struct wm_server *server, struct wm_view *view, uint32_t button, uint32_t time)
{
	int area = frame_area_at(view, server->cursor->x, server->cursor->y);

	view_focus(view, view_surface(view));
	/* the right button on the title bar: the window menu (Window Maker's) */
	if (button == 0x111 && area != AREA_RESIZE_LEFT && area != AREA_RESIZE && area != AREA_RESIZE_RIGHT) {
		winmenu_open(server, view, (int)server->cursor->x, false);
		return;
	}
	if (button != 0x110)	/* BTN_LEFT */
		return;
	switch (area) {
	case AREA_TITLE:
		server->title_click_view = view;
		server->title_click_time = time;
		server->title_click_x = server->cursor->x;
		server->title_click_y = server->cursor->y;
		view_begin_interactive(view, CURSOR_MOVE, 0);
		break;
	case AREA_MINI:
	case AREA_CLOSE:
	case AREA_MAX:
		view->pressed_button = area_button(area);
		server->button_view = view;
		frame_update(view);
		break;
	case AREA_RESIZE_LEFT:
		view_begin_interactive(view, CURSOR_RESIZE, WLR_EDGE_LEFT | WLR_EDGE_BOTTOM);
		break;
	case AREA_RESIZE:
		view_begin_interactive(view, CURSOR_RESIZE, WLR_EDGE_BOTTOM);
		break;
	case AREA_RESIZE_RIGHT:
		view_begin_interactive(view, CURSOR_RESIZE, WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM);
		break;
	default:
		break;
	}
}

/* the release of a frame button: it acts if the pointer is still on it */
static void frame_release(struct wm_server *server)
{
	struct wm_view *view = server->button_view;
	int pressed = view->pressed_button;
	bool on = area_button(frame_area_at(view, server->cursor->x, server->cursor->y)) == pressed;

	server->button_view = NULL;
	view->pressed_button = 0;
	frame_update(view);
	if (!on)
		return;
	switch (pressed) {
	case BUTTON_CLOSE:
		view_close(view);
		break;
	case BUTTON_MINI:
		view_minimize(view);
		break;
	case BUTTON_MAX:
		view_toggle_maximized(view);
		break;
	default:
		break;
	}
}

/*
 * The cursor's image by its name, set only when it is another: each set
 * is a new picture of the cursor on every monitor, a frame drawn again,
 * and the pointer over a frame or the background asks for its image at
 * every motion. A client's own image (wl_pointer.set_cursor) forgets it,
 * and is kept to be set again after the pointer was enlarged (shake.c),
 * which shows the named images at its scale.
 */
static char cursorName[64];
static struct {
	struct wlr_surface *surface;	/* the client's image; NULL with no name: hidden */
	int32_t x, y;
	struct wl_listener destroy;
} clientCursor;

void input_set_cursor(struct wm_server *server, const char *name)
{
	if (strcmp(cursorName, name) == 0)
		return;
	snprintf(cursorName, sizeof(cursorName), "%s", name);
	if (!shake_show(server, name))
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, name);
}

/* the image of the pointer by its name; NULL: the client's own */
const char *input_cursor_name(void)
{
	return cursorName[0] ? cursorName : NULL;
}

/* the client's own image and its hot spot; NULL: a named image, or hidden */
struct wlr_surface *input_client_cursor(int32_t *x, int32_t *y)
{
	if (cursorName[0] || clientCursor.surface == NULL)
		return NULL;
	*x = clientCursor.x;
	*y = clientCursor.y;
	return clientCursor.surface;
}

/* its client hid it */
bool input_cursor_hidden(void)
{
	return cursorName[0] == '\0' && clientCursor.surface == NULL;
}

/* the pointer at its size again: its image as it was asked */
void input_restore_cursor(struct wm_server *server)
{
	if (cursorName[0])
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, cursorName);
	else if (clientCursor.surface)
		wlr_cursor_set_surface(server->cursor, clientCursor.surface, clientCursor.x, clientCursor.y);
	else
		wlr_cursor_unset_image(server->cursor);
}

/*
 * Where the cursor themes are looked for (XCURSOR_PATH, as libXcursor,
 * libwayland-cursor and wlroots read it), when the session gives none:
 * the icons of the XDG data directories, as the icon themes (make run's
 * share/ first, the Waymaker cursors there), then libXcursor's own places.
 */
static void cursor_path(void)
{
	static const char *const usual[] = { "~/.icons", "/usr/share/icons", "/usr/share/pixmaps", "/usr/local/share/icons" };
	const char *home = getenv("HOME"), *dataHome = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
	char path[4096] = "", list[2048], *dir, *save = NULL;
	size_t i, len;

	if (getenv("XCURSOR_PATH"))
		return;
	if (dataHome && *dataHome)
		snprintf(path, sizeof(path), "%s/icons", dataHome);
	else if (home)
		snprintf(path, sizeof(path), "%s/.local/share/icons", home);
	snprintf(list, sizeof(list), "%s", dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
		len = strlen(path);
		snprintf(path + len, sizeof(path) - len, "%s%s/icons", len ? ":" : "", dir);
	}
	for (i = 0; i < sizeof(usual) / sizeof(usual[0]); i++)
		if (strstr(path, usual[i]) == NULL) {
			len = strlen(path);
			snprintf(path + len, sizeof(path) - len, ":%s", usual[i]);
		}
	setenv("XCURSOR_PATH", path, 1);
}

/* the Waymaker cursors installed (libwings' drawings, themes/Makefile), light or dark: the default theme then */
static bool waymaker_cursors(const char *theme)
{
	char list[4096], *dir, *save = NULL, file[4200];

	snprintf(list, sizeof(list), "%s", getenv("XCURSOR_PATH") ? getenv("XCURSOR_PATH") : "");
	for (dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
		snprintf(file, sizeof(file), "%s/%s/cursors/default", dir, theme);
		if (access(file, R_OK) == 0)
			return true;
	}
	return false;
}

/*
 * CursorTheme (empty: Waymaker's own cursors, the dark ones with a dark
 * look (ColorScheme), else the system's default
 * theme) and CursorSize (24): the images of the pointer. Another one
 * loaded at once: the pointer shown with it before the old one goes (the
 * cursor keeps the manager it was set from), the shaken pointer and the
 * X11 programs' with it too. The programs started from now on are told in
 * XCURSOR_THEME and XCURSOR_SIZE, as libXcursor and libwayland-cursor read
 * them.
 */
void input_apply_cursor_theme(struct wm_server *server)
{
	const char *theme = defaults_string("CursorTheme", "");
	int size = defaults_int("CursorSize", 24);

	cursor_path();
	/* the default follows the light or dark look (ColorScheme): the dark themes' cursors are dark */
	if (*theme == 0 && strcmp(defaults_string("ColorScheme", "light"), "dark") == 0 &&
	    waymaker_cursors("Waymaker-Dark"))
		theme = "Waymaker-Dark";
	else if (*theme == 0 && waymaker_cursors("Waymaker"))
		theme = "Waymaker";
	struct wlr_xcursor_manager *old = server->cursor_mgr, *mgr;
	char text[16];

	if (size < 8 || size > 256)
		size = 24;
	if (old && old->size == (uint32_t)size &&
	    ((old->name == NULL && *theme == 0) || (old->name && strcmp(old->name, theme) == 0)))
		return;
	mgr = wlr_xcursor_manager_create(*theme ? theme : NULL, (uint32_t)size);
	if (mgr == NULL)
		return;
	server->cursor_mgr = mgr;
	if (*theme)
		setenv("XCURSOR_THEME", theme, 1);
	else
		unsetenv("XCURSOR_THEME");
	snprintf(text, sizeof(text), "%d", size);
	setenv("XCURSOR_SIZE", text, 1);
	if (old == NULL)
		return;
	shake_theme_changed(server);
	if (!shake_magnified())
		input_restore_cursor(server);
	xwayland_apply_cursor(server);
	wlr_xcursor_manager_destroy(old);
}

static void client_cursor_gone(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	wl_list_remove(&clientCursor.destroy.link);
	clientCursor.surface = NULL;
}

/* the window whose whole title shows in a balloon (WindowTitleBalloons) */
static struct wm_view *titled;

/*
 * The pointer over a frame or the background (own: the cursor is ours),
 * or over a client (not own: the cursor is the client's, which it sets as
 * the pointer comes in and moves over its parts, its resize borders, the
 * borders of a list's titles; set to ours here at each motion, it was
 * lost); and the hover of the round buttons
 */
static void frame_motion(struct wm_server *server, struct wm_view *view, bool own)
{
	int area = view ? frame_area_at(view, server->cursor->x, server->cursor->y) : AREA_CONTENT;
	const char *cursor = area == AREA_RESIZE ? "s-resize" : area == AREA_RESIZE_LEFT ? "sw-resize" :
		area == AREA_RESIZE_RIGHT ? "se-resize" : "default";
	struct wm_view *v;

	if (own)
		input_set_cursor(server, cursor);
	/* WindowTitleBalloons: the whole title over a title bar too narrow for it */
	{
		if (view && area == AREA_TITLE && defaults_bool("WindowTitleBalloons", false) && view_title(view) &&
		    frame_title_truncated(view)) {
			struct wlr_box t = { view->scene_tree->node.x, view->scene_tree->node.y, view->frame_width,
				frame_title_height(view) };

			balloon_show(server, view, view_title(view), &t);
			titled = view;
		} else if (titled) {
			balloon_hide(titled);
			titled = NULL;
		}
	}
	if (!frame_repaints_on_hover())
		return;
	wl_list_for_each(v, &server->views, link) {
		int hover = v == view ? area_button(area) : 0;

		if (v->hover_buttons != hover) {
			v->hover_buttons = hover;
			frame_update(v);
		}
	}
}

/* --- pointer ------------------------------------------------------------- */

/*
 * A window dragged against the left or the right edge of the screen goes
 * to the previous or the next workspace with the pointer, which comes back
 * from the other edge (Window Maker's linked workspaces; DontLinkWorkspaces
 * stops it).
 */
bool input_edge_flip(struct wm_server *server)
{
	struct wm_view *view = server->grabbed_view;
	struct wlr_box box;
	int direction = 0, n;

	if (view == NULL || view->omnipresent || defaults_bool("DontLinkWorkspaces", false))
		return false;
	wlr_output_layout_get_box(server->output_layout, NULL, &box);
	if (server->cursor->x <= box.x + 1)
		direction = -1;
	else if (server->cursor->x >= box.x + box.width - 2)
		direction = 1;
	if (direction == 0 || (n = workspace_neighbour(direction, false)) < 0)
		return false;
	workspace_move_view(view, n);
	workspace_switch(server, n);
	view_focus(view, view_surface(view));
	wlr_cursor_warp(server->cursor, NULL, direction > 0 ? box.x + 3 : box.x + box.width - 4, server->cursor->y);
	/* the window with the pointer (when the flip came from a rest at the edge, snap.c) */
	wlr_scene_node_set_position(&view->scene_tree->node, (int)(server->cursor->x - server->grab_x),
				    (int)(server->cursor->y - server->grab_y));
	return true;
}

/* how far a maximized, fullscreen or tiled window is dragged before it comes back to its size */
#define RESTORE_DISTANCE 16

/* a window moved: the snapping zones, or the workspace map following it while open */
static void move_snap(struct wm_server *server)
{
	if (workspace_map_active()) {
		snap_cancel();
		workspace_map_window_moved(server);
		return;
	}
	snap_motion(server);
}

static void process_cursor_move(struct wm_server *server)
{
	struct wm_view *moved = server->grabbed_view, *v;
	int x, y, dx, dy;

	if (server->grab_restore) {
		double ddx = server->cursor->x - server->grab_start_x, ddy = server->cursor->y - server->grab_start_y;

		if (ddx * ddx + ddy * ddy < RESTORE_DISTANCE * RESTORE_DISTANCE)
			return;
		server->grab_restore = false;
		view_drag_restore(moved);
	}
	/* really moved: told it is arranged no more, unless its group goes with it (input.c, arrange.c) */
	if (server->grab_loosen) {
		double ddx = server->cursor->x - server->grab_start_x, ddy = server->cursor->y - server->grab_start_y;

		/* a click, the hand not quite still: nothing moves, the windows a click turned (a
		 * cascade) still sliding to their places */
		if (ddx * ddx + ddy * ddy < MOVE_DISTANCE * MOVE_DISTANCE)
			return;
		server->grab_loosen = false;
		view_settle_place(moved);	/* a place asked by the click (a cascade turned): there now */
		wl_list_for_each(v, &server->views, link)
			if (v != moved && v->selected)
				view_settle_place(v);	/* the selection carried with it */
		if (!arrange_grouped(moved))
			view_set_arranged(moved, false);
	}
	/* the edges snap (the workspace beside after a rest there), or flip at once without snapping;
	 * the workspace map open: neither, the window goes to the workspace it is let go over */
	if ((!snap_enabled() || moved->selected || arrange_grabbing(moved)) && !arrange_grid_grab(moved) &&
	    !workspace_map_active())
		input_edge_flip(server);
	x = (int)(server->cursor->x - server->grab_x);
	y = (int)(server->cursor->y - server->grab_y);
	/* EdgeResistance, Attraction; OpaqueMove off: an outline goes there (moveresize.c) */
	moveresize_resist(server, moved, &x, &y);
	if (moveresize_move(server, moved, x, y)) {
		move_snap(server);
		return;
	}
	dx = x - moved->scene_tree->node.x;
	dy = y - moved->scene_tree->node.y;
	wlr_scene_node_set_position(&moved->scene_tree->node, x, y);
	/* the selected windows go with it (Window Maker's Select), those of its group (or of none) only;
	 * a window of a grid alone, to another place */
	if (moved->selected && !arrange_grid_grab(moved))
		wl_list_for_each(v, &server->views, link)
			if (v != moved && v->selected && view_on_screen(v) && !v->maximized && !v->fullscreen &&
			    arrange_together(moved, v))
				wlr_scene_node_set_position(&v->scene_tree->node, v->scene_tree->node.x + dx,
							    v->scene_tree->node.y + dy);
	arrange_grab_moved(moved, dx, dy);	/* a cascade: all of it */
	move_snap(server);
}

static void process_cursor_resize(struct wm_server *server)
{
	struct wm_view *view = server->grabbed_view;
	double bx = server->cursor->x - server->grab_x, by = server->cursor->y - server->grab_y;
	int left = server->grab_geobox.x, right = server->grab_geobox.x + server->grab_geobox.width;
	int top = server->grab_geobox.y, bottom = server->grab_geobox.y + server->grab_geobox.height;

	if (server->resize_edges & WLR_EDGE_TOP) {
		top = (int)by;
		if (top >= bottom)
			top = bottom - 1;
	} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
		bottom = (int)by;
		if (bottom <= top)
			bottom = top + 1;
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		left = (int)bx;
		if (left >= right)
			left = right - 1;
	} else if (server->resize_edges & WLR_EDGE_RIGHT) {
		right = (int)bx;
		if (right <= left)
			right = left + 1;
	}
	{
		struct wlr_box want = { left, top, right - left, bottom - top };

		/* OpaqueResize off: an outline (moveresize.c) */
		if (!moveresize_resize(server, view, &want)) {
			if (!arrange_grid_grab(view))	/* a grid: its lines move, arrange.c sizes its windows */
				view_resize_to(view, &want);
			arrange_grab_resized(view, &want);	/* a cascade: every window at that size */
		}
	}
}

static void place_drag_icon(struct wm_server *server);
static void selection_paint(struct wm_server *server);

/* a button went to a dockapp of the Dock (its release goes there too) */
static bool dockappPressed;
/*
 * The left button pressed on a dockapp: held back until it is let go. A
 * click (not moved) then goes to the dockapp, press and release together;
 * moved, the tile is dragged and the dockapp never hears of it (a drag
 * does not open its calendar, its settings...).
 */
static bool dockappPending;
/* a button went to a layer surface */
static bool layerPressed;

/* --- FocusMode sloppy: the window under the pointer gets the keyboard ------------------ */

static struct wl_event_source *raiseTimer;
static struct wm_view *raiseView;

/* RaiseDelay passed: the window still focused comes on top (if it is still there) */
static int raise_later(void *data)
{
	struct wm_server *server = data;
	struct wm_view *v;

	wl_list_for_each(v, &server->views, link)
		if (v == raiseView && v->focused)
			view_raise(v);
	raiseView = NULL;
	return 0;
}

static bool sloppy(void)
{
	const char *mode = defaults_string("FocusMode", "manual");

	return strcasecmp(mode, "sloppy") == 0 || strcasecmp(mode, "auto") == 0 || strcasecmp(mode, "semiauto") == 0;
}

/*
 * Window Maker's sloppy focus: the window the pointer enters gets the
 * keyboard, where it is in the stack; over the workspace the focus stays.
 * RaiseDelay (0: never) raises it after so many milliseconds.
 */
static void sloppy_focus(struct wm_server *server, struct wm_view *view)
{
	int delay;

	if (view == NULL || view->focused || !view->mapped || view->minimized || !sloppy())
		return;
	view_focus_in_place(view);
	delay = defaults_int("RaiseDelay", 0);
	if (delay <= 0)
		return;
	if (raiseTimer == NULL)
		raiseTimer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), raise_later, server);
	raiseView = view;
	wl_event_source_timer_update(raiseTimer, delay);
}

/* both docks told where the pointer is, also while it is over the other one: true when it is one's */
static bool docks_motion(struct wm_server *server)
{
	bool clip = clip_motion(server->cursor->x, server->cursor->y);
	bool dock = dock_motion(server, server->cursor->x, server->cursor->y);

	return clip || dock;
}

static void process_cursor_motion(struct wm_server *server, uint32_t time)
{
	struct wlr_surface *surface = NULL;
	double sx, sy;
	struct wm_view *view;

	iconmgr_pointer(server->cursor->x, server->cursor->y);	/* wayeyes looks where it goes */
	hotcorners_motion(server);	/* HotCorners */
	dock_marks_pointer(server->cursor->x, server->cursor->y);	/* DockScrollMarks = Hover */
	if (server->grab_mode == CURSOR_MOVE) {
		process_cursor_move(server);
		return;
	}
	if (server->grab_mode == CURSOR_RESIZE) {
		process_cursor_resize(server);
		return;
	}
	/* a window of the workspace map carried */
	if (workspace_map_motion(server))
		return;
	if (server->selecting) {
		selection_paint(server);
		if (server->selecting_capture)
			input_set_cursor(server, "crosshair");
		return;
	}
	/* wmshot choosing (or PartialCaptureKey pressed): a crosshair over everything, the handles
	 * of the rectangle let go */
	if (shot_pointer())
		return;
	/* over the virtual keyboard (or dragging it by its bar): not the windows under it */
	if (osk_pointer_motion(server->cursor->x, server->cursor->y)) {
		wlr_seat_pointer_clear_focus(server->seat);
		input_set_cursor(server, "default");
		return;
	}
	/* DockMonitor = Every: the Dock to the monitor the pointer is on */
	dock_every_follow(server->cursor->x, server->cursor->y);
	place_drag_icon(server);
	/*
	 * A button held down on a client: its surface keeps getting the pointer,
	 * also outside it (scroll bars, selections, a drag taken out of the window)
	 */
	if (server->seat->pointer_state.button_count > 0 && server->seat->pointer_state.focused_surface &&
	    server->seat->drag == NULL && !dock_dragging() && !embed_has_grab()) {
		wlr_seat_pointer_notify_motion(server->seat, time, server->cursor->x - server->implicit_x,
					       server->cursor->y - server->implicit_y);
		return;
	}
	/* a tile of the dock carried by the pointer */
	if (dock_dragging()) {
		dock_drag_motion(server);
		/* pressed on a dockapp, not dragged yet: the dockapp follows the pointer */
		if ((dockappPressed || dockappPending) && !dock_drag_carrying() && server->seat->pointer_state.focused_surface) {
			wlr_seat_pointer_notify_motion(server->seat, time, server->cursor->x - server->implicit_x,
						       server->cursor->y - server->implicit_y);
			return;
		}
		wlr_seat_pointer_clear_focus(server->seat);
		return;
	}
	/* the Dock or the Workspaces Dock carried: only it follows the pointer, nothing under it looked for */
	if (dock_carried() || clip_carried()) {
		docks_motion(server);
		wlr_seat_pointer_clear_focus(server->seat);
		return;
	}
	/* an open menu, the dock: not the clients' (but a dockapp's surface is) */
	{
		bool ours = embed_pointer(MOTION_EVENT, 0, time);

		/* a layer surface on top of the rest (slurp, a panel over the dock) */
		if (!ours && !embed_has_grab() &&
		    layer_surface_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy)) {
			wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
			wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
			return;
		}

		if (!ours && !view_fullscreen_at(server, server->cursor->x, server->cursor->y) &&
		    docks_motion(server)) {
			if (!embed_has_grab() &&
			    dock_content_at(server->cursor->x, server->cursor->y, &surface, &sx, &sy)) {
				wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
				wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
				input_set_cursor(server, "default");
				return;
			}
			ours = true;
		}
		if (ours) {
			wlr_seat_pointer_clear_focus(server->seat);
			input_set_cursor(server, "default");
			return;
		}
	}
	{
		struct wm_view *framed;

		view = view_hit(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &framed);
		if (view == NULL) {
			frame_motion(server, framed, true);
			sloppy_focus(server, framed);
		}
	}
	if (view) {
		if (frame_repaints_on_hover())
			frame_motion(server, NULL, false);
		sloppy_focus(server, view);
		if (titled) {
			balloon_hide(titled);
			titled = NULL;
		}
	}
	if (surface) {
		wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
	} else {
		wlr_seat_pointer_clear_focus(server->seat);
	}
}

/* what is under the pointer is another surface though it did not move: that one gets it now */
void input_pointer_refresh(struct wm_server *server)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	process_cursor_motion(server, (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000));
}

static void cursor_motion(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	double dx = event->delta_x, dy = event->delta_y;
	idle_activity();	/* the screen comes back, the countdowns start again */

	/* to the client as it came (relative-pointer), then as its constraint lets the cursor go */
	constraint_motion(event->time_msec, &dx, &dy, event->unaccel_dx, event->unaccel_dy);
	snap_resist(server, &dx, &dy);	/* a dragged window stops at the edge between two monitors */
	docks_resist(server, &dx, &dy);	/* so does the side of a hidden dock there */
	hotcorners_resist(server, &dx, &dy);	/* a hot corner on the edge between two monitors holds it */
	wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
	process_cursor_motion(server, event->time_msec);
	shake_motion(server, event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	idle_activity();	/* the screen comes back, the countdowns start again */

	wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x, event->y);
	process_cursor_motion(server, event->time_msec);
	shake_motion(server, event->time_msec);
}

/* --- the workspace: its buttons, the wheel, selecting windows ------------------- */

/* the line: dark, white, dark, each a pixel, so that it shows on any picture (a white page too) */
static struct wlr_scene_rect *selRect[3][4];

/* a rectangle of one pixel lines at (x, y), its outer size w x h; less than a pixel: none */
static void selection_frame(struct wlr_scene_rect **r, int x, int y, int w, int h)
{
	int i;

	for (i = 0; i < 4; i++)
		wlr_scene_node_set_enabled(&r[i]->node, w > 0 && h > 0);
	if (w <= 0 || h <= 0)
		return;
	/* the corners once: translucent, they would be darker */
	wlr_scene_rect_set_size(r[0], w, 1);
	wlr_scene_node_set_position(&r[0]->node, x, y);
	wlr_scene_node_set_enabled(&r[1]->node, h > 1);
	wlr_scene_rect_set_size(r[1], w, 1);
	wlr_scene_node_set_position(&r[1]->node, x, y + h - 1);
	wlr_scene_node_set_enabled(&r[2]->node, h > 2);
	wlr_scene_rect_set_size(r[2], 1, h > 2 ? h - 2 : 1);
	wlr_scene_node_set_position(&r[2]->node, x, y + 1);
	wlr_scene_node_set_enabled(&r[3]->node, h > 2 && w > 1);
	wlr_scene_rect_set_size(r[3], 1, h > 2 ? h - 2 : 1);
	wlr_scene_node_set_position(&r[3]->node, x + w - 1, y + 1);
}

static void selection_paint(struct wm_server *server)
{
	int x0 = (int)server->select_x, y0 = (int)server->select_y;
	int x1 = (int)server->cursor->x, y1 = (int)server->cursor->y, t;
	static const float white[4] = { 1, 1, 1, 1 }, dark[4] = { 0, 0, 0, 0.6f };
	int i, k;

	if (x1 < x0) {
		t = x0;
		x0 = x1;
		x1 = t;
	}
	if (y1 < y0) {
		t = y0;
		y0 = y1;
		y1 = t;
	}
	for (k = 0; k < 3; k++) {
		for (i = 0; i < 4; i++)
			if (selRect[k][i] == NULL)
				selRect[k][i] = wlr_scene_rect_create(server->overlay, 1, 1, k == 1 ? white : dark);
		/* the outline Window Maker draws while selecting (k 1), a dark line outside it and one inside */
		selection_frame(selRect[k], x0 + k - 1, y0 + k - 1, x1 - x0 + 1 - 2 * (k - 1), y1 - y0 + 1 - 2 * (k - 1));
	}
	if (server->selecting_capture)
		shot_area_drawn(x0, y0, x1, y1);	/* its size beside it */
}

/* the windows wholly inside the rectangle are selected (Shift: added to the selection) */
static void selection_end(struct wm_server *server, bool add)
{
	double x0 = server->select_x, y0 = server->select_y, x1 = server->cursor->x, y1 = server->cursor->y, t;
	struct wm_view *v;
	int i;

	server->selecting = false;
	for (i = 0; i < 12; i++)
		if (selRect[i / 4][i % 4]) {
			wlr_scene_node_destroy(&selRect[i / 4][i % 4]->node);
			selRect[i / 4][i % 4] = NULL;
		}
	if (x1 < x0) {
		t = x0;
		x0 = x1;
		x1 = t;
	}
	if (y1 < y0) {
		t = y0;
		y0 = y1;
		y1 = t;
	}
	if (server->selecting_capture)
		shot_area_drawn(0, 0, -1, -1);
	if (server->selecting_capture) {
		/* PartialCaptureKey: the rectangle is captured, nothing selected */
		struct wlr_box box = { (int)x0, (int)y0, (int)(x1 - x0) + 1, (int)(y1 - y0) + 1 };

		server->selecting_capture = false;
		if (!shot_area(&box))	/* wmshot asked for it, else the built-in capture */
			keys_capture_box(server, &box);
		return;
	}
	wl_list_for_each(v, &server->views, link) {
		struct wlr_box *geo = view_geometry(v);
		double vx = v->scene_tree->node.x, vy = v->scene_tree->node.y;
		double vh = (v->shaded ? 0 : geo->height) + frame_title_height(v) + frame_resize_height(v);
		bool inside = view_on_screen(v) && vx >= x0 && vy >= y0 && vx + geo->width <= x1 && vy + vh <= y1;

		if (inside && !v->selected)
			view_toggle_selected(v);
		else if (!inside && v->selected && !add)
			view_toggle_selected(v);
	}
}

/*
 * The buttons on the workspace, as Window Maker's MouseLeftButtonAction,
 * MouseMiddleButtonAction and MouseRightButtonAction: OpenApplicationsMenu,
 * OpenWindowListMenu, SelectWindows or None. True when one acted.
 */
static bool root_button(struct wm_server *server, uint32_t button, uint32_t mods)
{
	const char *key = button == 0x110 ? "MouseLeftButtonAction" : button == 0x112 ? "MouseMiddleButtonAction" :
		button == 0x111 ? "MouseRightButtonAction" : button == 0x113 ? "MouseBackwardButtonAction" :
		button == 0x114 ? "MouseForwardButtonAction" : NULL;
	const char *fallback = button == 0x110 ? "SelectWindows" : button == 0x112 ? "OpenWindowListMenu" :
		button == 0x111 ? "OpenApplicationsMenu" : "None";
	const char *action = key ? defaults_string(key, fallback) : NULL;
	int x = (int)server->cursor->x, y = (int)server->cursor->y;

	(void)mods;
	/* CloseRootMenuByLeftOrRightMouseClick (NO): the left or right button on the workspace closes the open root menu */
	if ((button == 0x110 || button == 0x111) && defaults_bool("CloseRootMenuByLeftOrRightMouseClick", false) &&
	    rootmenu_close_open())
		return true;
	/* DisableWSMouseActions (NO): the buttons on the workspace do nothing */
	if (defaults_bool("DisableWSMouseActions", false))
		return false;
	if (action == NULL)
		return false;
	if (strcasecmp(action, "OpenApplicationsMenu") == 0) {
		rootmenu_open(server, x, y, false);
		return true;
	}
	if (strcasecmp(action, "OpenWindowListMenu") == 0) {
		winlist_open(server, x, y, false);
		return true;
	}
	if (strcasecmp(action, "SelectWindows") == 0) {
		server->selecting = true;
		server->select_x = server->cursor->x;
		server->select_y = server->cursor->y;
		selection_paint(server);
		return true;
	}
	if (strcasecmp(action, "MoveToPrevWorkspace") == 0 || strcasecmp(action, "MoveToNextWorkspace") == 0) {
		workspace_step(server, strcasecmp(action, "MoveToNextWorkspace") == 0 ? 1 : -1);
		return true;
	}
	if (strcasecmp(action, "MoveToPrevWindow") == 0 || strcasecmp(action, "MoveToNextWindow") == 0) {
		keys_focus_step(server, strcasecmp(action, "MoveToNextWindow") == 0 ? 1 : -1);
		return true;
	}
	return false;
}

/* the seat counts the button held down: a client has its press */
static bool seat_holds_button(struct wlr_seat *seat, uint32_t button)
{
	size_t i;

	for (i = 0; i < seat->pointer_state.button_count; i++)
		if (seat->pointer_state.buttons[i].button == button)
			return true;
	return false;
}

static void cursor_button(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;
	struct wlr_surface *surface = NULL;
	double sx, sy;
	struct wm_view *view = view_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
	uint32_t mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;
	bool pressed = event->state == WL_POINTER_BUTTON_STATE_PRESSED;
	idle_activity();	/* the screen comes back, the countdowns start again */

	if (pressed && !touch_is_pointer(event->pointer))
		osk_physical_input();	/* a real mouse button */
	/*
	 * A button whose press a client took: its release is the client's,
	 * wherever the pointer is let go (over the dock, the Clip, a
	 * notification, an open menu). Taken by any of them, the seat would
	 * hold the button down for good: the client keeps the pointer (a
	 * selection dragged on by every motion), and the seat neither sends
	 * the next presses of that button nor their releases.
	 */
	if (!pressed && !dock_dragging() && seat_holds_button(server->seat, event->button)) {
		wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		dockappPressed = dockappPressed && server->seat->pointer_state.button_count > 0;
		layerPressed = layerPressed && server->seat->pointer_state.button_count > 0;
		if (server->seat->pointer_state.button_count == 0)
			process_cursor_motion(server, event->time_msec);	/* the pointer enters what is under it */
		return;
	}
	/* the virtual keyboard under the pointer: its keys */
	if (osk_button(server, event->button, pressed))
		return;
	/* a notification under the pointer: its action, then it closes */
	if (notify_button(server, event->button, pressed))
		return;
	/* a click outside the program whose menu is open (the desktop, the dock, a frame,
	 * another window): the menu closes */
	if (pressed && !server->seat->drag)
		view_end_popup_grab(server->seat, surface);
	/* WindowPlacement manual: the click puts the window that followed the pointer down */
	if (pressed && server->placing) {
		moveresize_end(server);
		if (server->placing == server->grabbed_view) {
			server->grab_mode = CURSOR_PASSTHROUGH;
			server->grabbed_view = NULL;
		}
		server->placing = NULL;
		server->swallowed_button = event->button;
		process_cursor_motion(server, event->time_msec);
		return;
	}
	/* the rectangle wmshot asked for, let go: its handles */
	if (shot_area_button(pressed, event->time_msec)) {
		if (pressed)
			server->swallowed_button = event->button;
		return;
	}
	/* wmshot asked for a window: this click chooses it */
	if (shot_button(pressed)) {
		if (pressed)
			server->swallowed_button = event->button;	/* its release goes nowhere either */
		return;
	}
	/* PartialCaptureKey was pressed: this drag draws the rectangle to capture, wherever it starts */
	if (pressed && server->capture_pending && !server->selecting) {
		server->capture_pending = false;
		server->selecting_capture = true;
		server->selecting = true;
		server->select_x = server->cursor->x;
		server->select_y = server->cursor->y;
		selection_paint(server);
		return;
	}
	/* the end of a selection by a rectangle */
	if (server->selecting) {
		if (!pressed)
			selection_end(server, (mods & WLR_MODIFIER_SHIFT) != 0);
		return;
	}
	/* the workspace map: a click chooses */
	if (server->grab_mode == CURSOR_PASSTHROUGH && workspace_map_button(server, pressed))
		return;
	/* a drag of a client let go over a tile of the dock: its files to that application */
	if (!pressed && server->seat->drag && dock_drop(server, server->seat->drag->source, event->time_msec, event->button))
		return;	/* the drag ends once its files are read */
	/* the end of a click or a drag on a tile of the dock, wherever the pointer is */
	if (dock_dragging() && event->button == 0x110 && !pressed) {
		if (dockappPending) {
			struct wlr_surface *app;
			double ax, ay;

			dockappPending = false;
			/* not dragged, let go over the dockapp: its click, press and release */
			if (!dock_drag_carrying() &&
			    dock_content_at(server->cursor->x, server->cursor->y, &app, &ax, &ay)) {
				wlr_seat_pointer_notify_enter(server->seat, app, ax, ay);
				server->implicit_x = server->cursor->x - ax;
				server->implicit_y = server->cursor->y - ay;
				wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button,
							       WL_POINTER_BUTTON_STATE_PRESSED);
				wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button,
							       event->state);
			}
		}
		if (dockappPressed) {
			/* the dockapp gets its release (the seat counts it up in any case) */
			dockappPressed = false;
			wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		}
		dock_drag_release(server);
		return;
	}
	/* the other buttons let go after a press on a dockapp */
	if (dockappPressed && !pressed) {
		dockappPressed = server->seat->pointer_state.button_count > 1;
		wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		return;
	}
	/* an open menu has the pointer (a click outside closes it) */
	if (server->grab_mode == CURSOR_PASSTHROUGH && server->button_view == NULL &&
	    embed_pointer(pressed ? PRESS_EVENT : RELEASE_EVENT, event->button, event->time_msec))
		return;
	/* a layer surface (slurp, a panel): the buttons are its own, released wherever */
	if (layerPressed && !pressed) {
		wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		layerPressed = server->seat->pointer_state.button_count > 0;
		return;
	}
	if (pressed && server->grab_mode == CURSOR_PASSTHROUGH && server->button_view == NULL &&
	    !embed_has_grab() && layer_surface_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy)) {
		layer_clicked(surface);
		wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
		server->implicit_x = server->cursor->x - sx;
		server->implicit_y = server->cursor->y - sy;
		wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		layerPressed = true;
		return;
	}
	/* the Clip: its corners change workspace, its menu */
	if (server->grab_mode == CURSOR_PASSTHROUGH && server->button_view == NULL && !embed_has_grab() &&
	    !view_fullscreen_at(server, server->cursor->x, server->cursor->y) &&
	    clip_button(server, event->button, pressed))
		return;
	/* the dock and the icon yard */
	if (server->grab_mode == CURSOR_PASSTHROUGH && server->button_view == NULL &&
	    !view_fullscreen_at(server, server->cursor->x, server->cursor->y) &&
	    dock_motion(server, server->cursor->x, server->cursor->y)) {
		struct wlr_surface *app;
		double ax, ay;

		/*
		 * A dockapp has its buttons, as in Window Maker, but the right one
		 * (the tile's menu); the left one is held back until it is let go:
		 * moved before that, it drags the tile and the dockapp gets nothing
		 */
		if (pressed && event->button != 0x111 &&
		    dock_content_at(server->cursor->x, server->cursor->y, &app, &ax, &ay)) {
			wlr_seat_pointer_notify_enter(server->seat, app, ax, ay);
			server->implicit_x = server->cursor->x - ax;
			server->implicit_y = server->cursor->y - ay;
			if (event->button == 0x110) {
				dockappPending = true;
				dock_button(server, event->button);
				return;
			}
			wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
			dockappPressed = true;
			return;
		}
		if (pressed)
			dock_button(server, event->button);
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (server->swallowed_button == event->button) {
			server->swallowed_button = 0;
			return;
		}
		if (server->button_view) {
			frame_release(server);
			return;
		}
		if (server->grab_mode != CURSOR_PASSTHROUGH) {
			moveresize_end(server);	/* an outline: the window goes there */
			/* let go at an edge or a corner: a half, a quarter, maximized */
			/* the workspace map open: the window to the workspace it is over, no snapping */
			if (server->grab_mode == CURSOR_MOVE && !workspace_map_window_drop(server))
				snap_release(server);
			if (server->grab_mode == CURSOR_RESIZE && server->grabbed_view) {
				view_resize_done(server->grabbed_view);
				view_set_resizing(server->grabbed_view, false);
			}
			arrange_grab_end();
			server->grab_mode = CURSOR_PASSTHROUGH;
			server->grabbed_view = NULL;
			/* the seat counts the button up (no client has the pointer now),
			 * then the pointer enters whatever is under it */
			wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
			process_cursor_motion(server, event->time_msec);
			return;
		}
		wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
		return;
	}
	/* a double click on a title bar: the window of the first click, though another is here now */
	if (!(mods & server->mouse_modifier) && !server->greeter &&
	    title_second_click(server, event->button, event->time_msec))
		return;
	if (view == NULL && surface == NULL) {
		struct wm_view *framed = view_frame_at(server, server->cursor->x, server->cursor->y);

		if (framed) {
			frame_press(server, framed, event->button, event->time_msec);
			return;
		}
	}
	/* a button on the workspace: what the preferences say (Window Maker's Mouse*ButtonAction);
	 * a program's surface that is no window of ours (an override redirect menu) has its own */
	if (view == NULL && surface == NULL && root_button(server, event->button, mods))
		return;
	/* Window Maker: a click focuses and raises the window */
	{
		bool was_focused = view == NULL || view->focused;

		view_focus(view, surface);
		/* IgnoreFocusClick: the click that focused it is not the program's (nor its release) */
		if (!was_focused && !(mods & server->mouse_modifier) && defaults_bool("IgnoreFocusClick", false)) {
			server->swallowed_button = event->button;
			return;
		}
	}
	if (view && (mods & server->mouse_modifier) && !server->greeter) {
		/* Mod+button 1 moves, Mod+button 3 resizes from the nearest corner */
		if (event->button == 0x110) {	/* BTN_LEFT */
			view_begin_interactive(view, CURSOR_MOVE, 0);
			arrange_grab_begin(view);	/* one of a cascade: all of it */
			return;
		}
		if (event->button == 0x111) {	/* BTN_RIGHT */
			struct wlr_box *geo = view_geometry(view);
			double cx = view->scene_tree->node.x + geo->x + geo->width / 2.0;
			double cy = view->scene_tree->node.y + geo->y + geo->height / 2.0;
			uint32_t edges = (server->cursor->x < cx ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT) |
				(server->cursor->y < cy ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM);

			view_begin_interactive(view, CURSOR_RESIZE, edges);
			arrange_grab_begin(view);	/* one of a cascade: every window at its size */
			return;
		}
	}
	if (surface && server->seat->pointer_state.focused_surface == surface) {
		/* the implicit grab: this surface keeps the pointer until the buttons are up */
		server->implicit_x = server->cursor->x - sx;
		server->implicit_y = server->cursor->y - sy;
	}
	wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button, event->state);
}

/* nothing of a window under the pointer: neither a surface nor a frame */
static bool over_workspace(struct wm_server *server)
{
	struct wlr_surface *surface = NULL;
	struct wm_view *framed;
	double sx, sy;

	return view_hit(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &framed) == NULL &&
	       framed == NULL;
}

static void cursor_axis(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	struct wlr_surface *surface = NULL;
	double sx, sy;
	idle_activity();	/* the screen comes back, the countdowns start again */

	/* over a menu of ours (one past the screen scrolls), or while one is open */
	if (event->delta != 0 && embed_axis(event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL, event->delta))
		return;
	/* over the Dock or the icons of the Workspaces Dock that do not all fit: they scroll */
	if (event->delta != 0 && !embed_has_grab() &&
	    dock_axis(server, event->delta, event->delta_discrete,
		      event->source == WL_POINTER_AXIS_SOURCE_FINGER || event->source == WL_POINTER_AXIS_SOURCE_CONTINUOUS,
		      event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL))
		return;
	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL && event->delta != 0 && !embed_has_grab() &&
	    clip_axis(server, event->delta))
		return;
	/* MouseWheelFocus (NO): the wheel over a window gives it the focus first */
	if (event->delta != 0 && !embed_has_grab() && defaults_bool("MouseWheelFocus", false)) {
		struct wm_view *wheeled = view_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);

		if (wheeled && !wheeled->focused)
			view_focus(wheeled, surface);
	}
	/* Mod+wheel over a window: ResizeIncrement (moveresize.c) */
	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL && event->delta != 0 && !embed_has_grab()) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
		struct wm_view *framed, *over = view_hit(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy,
							 &framed);

		if (over == NULL)
			over = framed;
		if (kb && (wlr_keyboard_get_modifiers(kb) & server->mouse_modifier) && moveresize_wheel(over, event->delta))
			return;
	}
	/*
	 * The wheel on the workspace: MouseWheelAction (None; SwitchWorkspaces, SwitchWindows), its
	 * tilt MouseWheelTiltAction (None; the same); DisableWSMouseActions: nothing
	 */
	if (event->delta != 0 && !embed_has_grab() && over_workspace(server) &&
	    !defaults_bool("DisableWSMouseActions", false)) {
		bool vertical = event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL;
		const char *action = defaults_string(vertical ? "MouseWheelAction" : "MouseWheelTiltAction", "None");
		bool workspaces = strcasecmp(action, "SwitchWorkspaces") == 0, windows = strcasecmp(action, "SwitchWindows") == 0;
		static double sum[2];

		if (workspaces || windows) {
			sum[vertical] += event->delta;
			if (sum[vertical] >= 10 || sum[vertical] <= -10) {
				if (workspaces)
					workspace_step(server, sum[vertical] > 0 ? 1 : -1);
				else
					keys_focus_step(server, sum[vertical] > 0 ? 1 : -1);
				sum[vertical] = 0;
			}
			return;
		}
	}

	wlr_seat_pointer_notify_axis(server->seat, event->time_msec, event->orientation, event->delta,
				     event->delta_discrete, event->source, event->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, cursor_frame);

	(void)data;
	wlr_seat_pointer_notify_frame(server->seat);
}

/* --- seat requests -------------------------------------------------------- */

static void request_set_cursor(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, request_set_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;

	if (server->seat->pointer_state.focused_client != event->seat_client)
		return;
	if (clientCursor.surface)
		wl_list_remove(&clientCursor.destroy.link);
	clientCursor.surface = event->surface;
	clientCursor.x = event->hotspot_x;
	clientCursor.y = event->hotspot_y;
	if (event->surface) {
		clientCursor.destroy.notify = client_cursor_gone;
		wl_signal_add(&event->surface->events.destroy, &clientCursor.destroy);
	}
	cursorName[0] = '\0';	/* the client's image: ours to be set again */
	if (event->surface == NULL || !shake_show(server, NULL))
		wlr_cursor_set_surface(server->cursor, event->surface, event->hotspot_x, event->hotspot_y);
}

/* wp_cursor_shape_v1: libwings and GTK name their cursors this way */
static void request_set_shape(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, request_set_shape);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;

	if (server->seat->pointer_state.focused_client == event->seat_client)
		input_set_cursor(server, wlr_cursor_shape_v1_name(event->shape));
}

/*
 * Drag and drop (wl_data_device.start_drag): honoured while the button that
 * started it is down; its icon follows the pointer in the overlay. Dropped on
 * a tile of the dock, the files go to its application (dock_drop).
 */
static void request_start_drag(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, request_start_drag);
	struct wlr_seat_request_start_drag_event *event = data;

	if (wlr_seat_validate_pointer_grab_serial(server->seat, event->origin, event->serial))
		wlr_seat_start_pointer_drag(server->seat, event->drag, event->serial);
	else
		wlr_data_source_destroy(event->drag->source);
}

static void drag_icon_destroy(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, drag_icon_destroy);

	(void)data;
	wl_list_remove(&server->drag_icon_destroy.link);
	wl_list_remove(&server->drag_icon_commit.link);
	server->drag_icon = NULL;	/* the scene node goes with the icon */
}

static void place_drag_icon(struct wm_server *server)
{
	if (server->drag_icon)
		wlr_scene_node_set_position(&server->drag_icon->node, (int)server->cursor->x + server->drag_dx,
					    (int)server->cursor->y + server->drag_dy);
}

/* the client moves its icon's hotspot with the surface offset (wl_surface.offset, attach dx dy) */
static void drag_icon_commit(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, drag_icon_commit);
	struct wlr_surface *surface = data;

	server->drag_dx += surface->current.dx;
	server->drag_dy += surface->current.dy;
	place_drag_icon(server);
}

static void start_drag(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, start_drag);
	struct wlr_drag *drag = data;

	if (drag->icon == NULL)
		return;
	server->drag_icon = wlr_scene_drag_icon_create(server->overlay, drag->icon);
	/* the hotspot may have come with the commit before the drag began (GTK) */
	server->drag_dx = drag->icon->surface->current.dx;
	server->drag_dy = drag->icon->surface->current.dy;
	place_drag_icon(server);
	server->drag_icon_commit.notify = drag_icon_commit;
	wl_signal_add(&drag->icon->surface->events.commit, &server->drag_icon_commit);
	server->drag_icon_destroy.notify = drag_icon_destroy;
	wl_signal_add(&drag->icon->events.destroy, &server->drag_icon_destroy);
}

static void request_set_selection(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;

	selection_set(server, event->source, event->serial);	/* kept when its program quits */
}

static void request_set_primary_selection(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;

	wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

void input_init(struct wm_server *server)
{
	struct wlr_cursor_shape_manager_v1 *shapes;

	server->inhibit = wlr_keyboard_shortcuts_inhibit_v1_create(server->display);
	server->new_inhibitor.notify = new_inhibitor;
	wl_signal_add(&server->inhibit->events.new_inhibitor, &server->new_inhibitor);
	server->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
	server->cursor_mgr = NULL;	/* the preferences' theme: input_apply_cursor_theme, once they are read */
	server->cursor_motion.notify = cursor_motion;
	wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
	server->cursor_motion_absolute.notify = cursor_motion_absolute;
	wl_signal_add(&server->cursor->events.motion_absolute, &server->cursor_motion_absolute);
	server->cursor_button.notify = cursor_button;
	wl_signal_add(&server->cursor->events.button, &server->cursor_button);
	server->cursor_axis.notify = cursor_axis;
	wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
	server->cursor_frame.notify = cursor_frame;
	wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

	wl_list_init(&server->keyboards);
	server->new_input.notify = server_new_input;
	wl_signal_add(&server->backend->events.new_input, &server->new_input);
	server->seat = wlr_seat_create(server->display, "seat0");
	server->request_set_cursor.notify = request_set_cursor;
	wl_signal_add(&server->seat->events.request_set_cursor, &server->request_set_cursor);
	server->request_set_selection.notify = request_set_selection;
	wl_signal_add(&server->seat->events.request_set_selection, &server->request_set_selection);
	server->request_set_primary_selection.notify = request_set_primary_selection;
	wl_signal_add(&server->seat->events.request_set_primary_selection,
		      &server->request_set_primary_selection);
	server->request_start_drag.notify = request_start_drag;
	wl_signal_add(&server->seat->events.request_start_drag, &server->request_start_drag);
	server->start_drag.notify = start_drag;
	wl_signal_add(&server->seat->events.start_drag, &server->start_drag);

	shapes = wlr_cursor_shape_manager_v1_create(server->display, 1);
	server->request_set_shape.notify = request_set_shape;
	wl_signal_add(&shapes->events.request_set_shape, &server->request_set_shape);
}
