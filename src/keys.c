/*
 * keys.c -- the rest of Window Maker's key shortcuts (event.c, WKBD_*)
 *
 * Each one is a key of the Waymaker domain with Window Maker's name, None
 * unless Window Maker binds it, a row in WPrefs' Keyboard Shortcuts:
 *
 *   RaiseKey, LowerKey, RaiseLowerKey, KeepOnTopKey, KeepAtBottomKey,
 *   OmnipresentKey; FocusNextKey (Mod+Shift+Right), FocusPrevKey
 *   (Mod+Shift+Left): with SelectKey (Mod+Shift+S), Mod and Shift held,
 *   the windows gone through and picked one by one (the focused window of
 *   no group: those keys move or turn a group, below); FocusWindowLeftKey
 *   (Mod+Left), FocusWindowRightKey (Mod+Right), FocusWindowUpKey (Mod+Up),
 *   FocusWindowDownKey (Mod+Down): the nearest window that way;
 *   HMaximizeKey, VMaximizeKey, LHMaximizeKey, RHMaximizeKey,
 *   THMaximizeKey, BHMaximizeKey, TLCMaximizeKey, TRCMaximizeKey,
 *   BLCMaximizeKey, BRCMaximizeKey, MaximusKey, CenterKey (a second press
 *   brings the window back); ArrangeCascadeKey (Mod+Shift+C),
 *   ArrangeGridKey (Mod+Shift+G), ArrangeSideBySideKey (Mod+Shift+V),
 *   ArrangeStackedKey (Mod+Shift+H): the selected windows, else those of
 *   the screen; SelectAllKey (Mod+Shift+A): on a window of a group, that
 *   group undone; else those of the screen of no group selected,
 *   or none when all were; ArrangeNextKey (Mod+Shift+Right): each arranged
 *   window to the place of the next, the cascade's front one to the back;
 *   ArrangePrevKey (Mod+Shift+Left): the other way, the back one to the front;
 *   ArrangeMoveLeftKey (Mod+Shift+Left), ArrangeMoveRightKey
 *   (Mod+Shift+Right), ArrangeMoveUpKey (Mod+Shift+Up), ArrangeMoveDownKey
 *   (Mod+Shift+Down): the focused window of a grid (side by side, stacked)
 *   changes places with its neighbour that way, before the keys above;
 *   ArrangeGrowKey (Mod+Shift+plus), ArrangeShrinkKey (Mod+Shift+minus):
 *   the focused window of a grid larger or smaller, its neighbours making
 *   room or taking it; in a cascade every window larger or smaller;
 *   ArrangeGridSideKey (Mod+Shift+R): the larger windows of a grid, its
 *   incomplete row, to the next side: bottom, left, top, right;
 *   ShuffleGroupColorsKey (Mod+Shift+K): the selection color of the
 *   focused window's group the next of the sequence no other group has
 *   (arrange.c); HideOthersKey, MinimizeAllKey,
 *   WindowRelaunchKey; LastWorkspaceKey, MoveToLastWorkspaceKey;
 *   WorkspaceTidyUpKey (the workspaces menu's Tidy Up, workspace.c);
 *   MoveTo12to6HeadKey, MoveTo6to12HeadKey, ScreenSwitchKey;
 *   DockRaiseLowerKey, ClipRaiseLowerKey; WindowShortcut1Key ...
 *   WindowShortcut10Key; MarkSetKey, MarkUnsetKey, MarkJumpKey,
 *   MarkBringKey, MarkSwapKey; RunKey, ExitKey, ToggleKbdModeKey;
 *   ScreenCaptureKey (Mod4+Print), WindowCaptureKey (Mod1+Print),
 *   PartialCaptureKey (Shift+Print), and Waymaker's FullScreenCaptureKey
 *   (Control+Print), PickWindowCaptureKey (Control+Mod1+Print),
 *   ScreenshotPanelKey (Print: wmshot's panel, what to capture chosen
 *   there), ScreenRecordKey (none by default).
 *
 * Window shortcuts: pressed with the focus on a window and nothing kept
 * under that number, the window (or the selected ones) is kept there;
 * pressed again, they come forward, several in turn. Marks are the same
 * with any key as the name: MarkSetKey, then the key.
 *
 * A capture key runs the command of its ...Command key (ScreenCaptureCommand
 * for ScreenCaptureKey...): wmshot by default, which captures and opens its
 * editor; another screenshot program if the user sets one. An empty
 * command, "builtin", or a program not found in PATH: the compositor
 * captures by itself, to $XDG_PICTURES_DIR/Screenshots as PNG.
 *
 * ScreenRecordKey starts a recording, ScreenRecordCommand (wmshot --area
 * --record) given the file, $XDG_VIDEOS_DIR/Screencasts/Screencast from
 * <date>.mp4; pressed again while it runs, SIGINT to its session: wmshot
 * ends the file and quits.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <wlr/interfaces/wlr_keyboard.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

#define SLOTS 10
#define MAX_KEPT 16
#define MAX_MARKS 64

enum { MARK_IDLE, MARK_SET, MARK_JUMP, MARK_BRING, MARK_SWAP };

static struct {
	struct wm_view *slots[SLOTS][MAX_KEPT];	/* WindowShortcutNKey */
	int kept[SLOTS];
	struct {
		struct wm_view *view;
		char label[64];
	} marks[MAX_MARKS];
	int capturing;	/* MARK_*: the next key names a mark */
	struct wm_view *marker;	/* the window MarkSet or MarkSwap was pressed on */
} keys;

/* --- stacking and focus ---------------------------------------------------------------- */

static void raise_view(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	view_raise(v);
}

static void lower_view(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	view_lower(v);
}

static void raise_lower(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	view_raise_lower(v);
}

/* arg: 1 kept on top, -1 kept at bottom; pressed again, back among the others */
static void keep_level(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	view_set_level(v, v->level == arg ? 0 : arg);
}

static void omnipresent(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	workspace_set_omnipresent(v, !v->omnipresent);
}

static bool focusable(struct wm_view *v)
{
	return v->mapped && !v->minimized && view_on_screen(v);
}

/* the keyboard's focus moved: raised too with CirculateRaise (Window Maker: NO) */
static void focus_to(struct wm_view *v)
{
	if (defaults_bool("CirculateRaise", false))
		view_focus(v, view_surface(v));
	else
		view_focus_in_place(v);
}

/* arg 1: the next window in the order they were opened, -1: the one before (around at the ends) */
static void focus_step(struct wm_server *s, struct wm_view *focused, int arg)
{
	struct wm_view *v, *chosen = NULL, *end = NULL;
	unsigned at = focused ? focused->order : 0;

	wl_list_for_each(v, &s->views, link) {
		if (v == focused || !focusable(v))
			continue;
		/* the nearest after (before) the focused one; else the first (last) of all */
		if (focused && (arg > 0 ? v->order > at : v->order < at) &&
		    (chosen == NULL || (arg > 0 ? v->order < chosen->order : v->order > chosen->order)))
			chosen = v;
		if (end == NULL || (arg > 0 ? v->order < end->order : v->order > end->order))
			end = v;
	}
	if (chosen == NULL)
		chosen = end;
	if (chosen)
		focus_to(chosen);
}

/* arg: 0 left, 1 right, 2 up, 3 down: the nearest window whose middle is that way */
static void focus_direction(struct wm_server *s, struct wm_view *focused, int arg)
{
	struct wlr_box f = view_frame_box(focused);
	double fx = f.x + f.width / 2.0, fy = f.y + f.height / 2.0, best = 0;
	struct wm_view *v, *chosen = NULL;

	wl_list_for_each(v, &s->views, link) {
		struct wlr_box b;
		double dx, dy, along, across, score;

		if (v == focused || !focusable(v))
			continue;
		b = view_frame_box(v);
		dx = b.x + b.width / 2.0 - fx;
		dy = b.y + b.height / 2.0 - fy;
		along = arg == 0 ? -dx : arg == 1 ? dx : arg == 2 ? -dy : dy;
		across = arg < 2 ? dy : dx;
		if (along <= 0)
			continue;
		score = along + 2 * (across < 0 ? -across : across);	/* straight ahead first */
		if (chosen == NULL || score < best) {
			chosen = v;
			best = score;
		}
	}
	if (chosen)
		focus_to(chosen);
}

/* --- size and place ------------------------------------------------------------------- */

static struct wm_output *output_at(struct wm_server *s, double x, double y);
static struct wm_output *next_output(struct wm_server *s, struct wm_output *from, int direction);

static enum snap_zone opposite(enum snap_zone z)
{
	return z == SNAP_LEFT ? SNAP_RIGHT : z == SNAP_RIGHT ? SNAP_LEFT : z == SNAP_TOP ? SNAP_BOTTOM :
		z == SNAP_BOTTOM ? SNAP_TOP : SNAP_NONE;
}

/*
 * The maximize keys. The halves as Window Maker's expert options:
 * MoveHalfMaximizedWindowsBetweenScreens (NO) sends a window already on
 * that half to the other half of the next monitor that way;
 * AlternativeHalfMaximized (NO) brings back a window on the opposite half
 * instead of moving it there; PointerWithHalfMaxWindows (NO) takes the
 * pointer to it.
 */
static void tile(struct wm_server *s, struct wm_view *v, int arg)
{
	enum snap_zone z = (enum snap_zone)arg;
	bool half = opposite(z) != SNAP_NONE;

	if (half && v->tile == z && defaults_bool("MoveHalfMaximizedWindowsBetweenScreens", false)) {
		struct wlr_box f = view_frame_box(v), area;
		struct wm_output *to = next_output(s, output_at(s, f.x + f.width / 2.0, f.y + f.height / 2.0),
						   z == SNAP_LEFT || z == SNAP_TOP ? -1 : 1);

		if (to) {
			wlr_output_layout_get_box(s->output_layout, to->wlr_output, &area);
			dock_usable_area(s, &area);
			view_tile(v, opposite(z), &area);
		}
	} else if (half && v->tile == opposite(z) && defaults_bool("AlternativeHalfMaximized", false)) {
		view_untile(v);
	} else {
		view_toggle_tile(v, z);
	}
	if (half && defaults_bool("PointerWithHalfMaxWindows", false)) {
		struct wlr_box f = view_frame_box(v);

		wlr_cursor_warp(s->cursor, NULL, f.x + f.width / 2.0, f.y + f.height / 2.0);
	}
}

static void center(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	view_center(v);
}

static void arrange(struct wm_server *s, struct wm_view *v, int arg)
{
	arrange_windows(s, v, (enum arrange_mode)arg);
}

static void select_all(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)arg;
	arrange_select_all(s, v);
}

/* the keys below act on a group only: none, the next action of the same key runs (keys_shortcut) */
static bool rotate(struct wm_server *s, struct wm_view *v, int arg)
{
	return arrange_rotate(s, v, arg != 0);
}

static bool move_in_grid(struct wm_server *s, struct wm_view *v, int arg)
{
	return arrange_move(s, v, (enum arrange_direction)arg);
}

static bool resize_in_group(struct wm_server *s, struct wm_view *v, int arg)
{
	return arrange_resize(s, v, arg > 0);
}

static void grid_side(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)arg;
	arrange_grid_side(s, v);
}

static void shuffle_colors(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)arg;
	arrange_shuffle_colors(v);
}

/* the outputs in the order they came; the one at a point */
static struct wm_output *output_at(struct wm_server *s, double x, double y)
{
	struct wlr_output *o = wlr_output_layout_output_at(s->output_layout, x, y);
	struct wm_output *out;

	wl_list_for_each(out, &s->outputs, link)
		if (out->wlr_output == o)
			return out;
	return NULL;
}

static struct wm_output *next_output(struct wm_server *s, struct wm_output *from, int direction)
{
	struct wl_list *l;

	if (from == NULL || wl_list_length(&s->outputs) < 2)
		return NULL;
	l = direction > 0 ? from->link.next : from->link.prev;
	if (l == &s->outputs)
		l = direction > 0 ? l->next : l->prev;
	return wl_container_of(l, from, link);
}

/* MoveTo12to6HeadKey (1), MoveTo6to12HeadKey (-1): to the next monitor, at the same place of it */
static void move_head(struct wm_server *s, struct wm_view *v, int arg)
{
	struct wlr_box f = view_frame_box(v), a, b;
	struct wm_output *from = output_at(s, f.x + f.width / 2.0, f.y + f.height / 2.0), *to;
	enum snap_zone zone = v->tile;
	bool maximized = v->maximized;

	to = next_output(s, from, arg);
	if (to == NULL || v->fullscreen)
		return;
	wlr_output_layout_get_box(s->output_layout, from->wlr_output, &a);
	wlr_output_layout_get_box(s->output_layout, to->wlr_output, &b);
	if (zone != SNAP_NONE)
		view_untile(v);
	if (maximized)
		view_toggle_maximized(v);
	f = view_frame_box(v);
	wlr_scene_node_set_position(&v->scene_tree->node,
				   b.x + (int)((double)(f.x - a.x) * b.width / a.width) + frame_side_width(v),
				   b.y + (int)((double)(f.y - a.y) * b.height / a.height));
	if (maximized)
		view_toggle_maximized(v);
	else if (zone != SNAP_NONE)
		view_toggle_tile(v, zone);
	frame_update(v);
}

/* ScreenSwitchKey: the pointer to the middle of the next monitor */
static void switch_screen(struct wm_server *s, struct wm_view *v, int arg)
{
	struct wm_output *to = next_output(s, output_at(s, s->cursor->x, s->cursor->y), 1);
	struct wlr_box b;

	(void)v;
	(void)arg;
	if (to == NULL)
		return;
	wlr_output_layout_get_box(s->output_layout, to->wlr_output, &b);
	wlr_cursor_warp(s->cursor, NULL, b.x + b.width / 2.0, b.y + b.height / 2.0);
}

/* --- applications and workspaces --------------------------------------------------------- */

static void menu_command(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)v;
	rootmenu_run(arg == 0 ? "HIDE_OTHERS" : "EXIT", NULL);
}

static void tidy_workspaces(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)v;
	(void)arg;
	workspace_tidy_up();
}

static void minimize_all(struct wm_server *s, struct wm_view *focused, int arg)
{
	struct wm_view *v, *tmp;

	(void)focused;
	(void)arg;
	wl_list_for_each_safe(v, tmp, &s->views, link)
		if (focusable(v))
			view_minimize(v);
}

static void relaunch(struct wm_server *s, struct wm_view *v, int arg)
{
	WMDesktopEntry *entry = view_app_id(v) ? WMFindApplication(view_app_id(v)) : NULL;

	(void)s;
	(void)arg;
	if (entry)
		WMLaunchDesktopEntry(entry, NULL, 0);
}

static void last_workspace(struct wm_server *s, struct wm_view *v, int arg)
{
	int n = workspace_last();

	if (arg && v)
		workspace_move_view(v, n);
	else
		workspace_switch(s, n);
}

static void dock_raise(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)v;
	if (arg)
		clip_raise_lower();
	else
		dock_raise_lower();
}

static void ran(WMInputPanel *panel, const char *text, void *data)
{
	(void)panel;
	(void)data;
	if (text && *text)
		rootmenu_run("SHEXEC", text);
}

/* RunKey: a panel asks for a command (Window Maker's "Run" panel) */
static void run_panel(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	(void)v;
	(void)arg;
	WMShowInputPanel(frame_screen(), NULL, _("Run"), _("Type the command to run:"), "", _("OK"), _("Cancel"), ran, NULL);
	embed_run();
}

/* ToggleKbdModeKey: the next keyboard layout (KeyboardLayout "us,br") */
static void next_layout(struct wm_server *s, struct wm_view *v, int arg)
{
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	xkb_layout_index_t n, now;

	(void)v;
	(void)arg;
	if (kb == NULL || kb->keymap == NULL || (n = xkb_keymap_num_layouts(kb->keymap)) < 2)
		return;
	now = xkb_state_serialize_layout(kb->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
	wlr_keyboard_notify_modifiers(kb, kb->modifiers.depressed, kb->modifiers.latched, kb->modifiers.locked,
				      (now + 1) % n);
}

/* --- window shortcuts and marks --------------------------------------------------------- */

static void bring(struct wm_server *s, struct wm_view *v)
{
	if (!v->omnipresent && v->workspace != workspace_current())
		workspace_move_view(v, workspace_current());
	(void)s;
	view_activate(v);
}

static void window_shortcut(struct wm_server *s, struct wm_view *focused, int arg)
{
	int n = keys.kept[arg], i;

	if (n > 0) {
		struct wm_view *first = keys.slots[arg][0];

		/* several: all to this workspace, the first one forward, then the next in turn */
		for (i = n - 1; i >= 0; i--)
			if (n > 1)
				bring(s, keys.slots[arg][i]);
			else
				view_activate(keys.slots[arg][i]);
		memmove(&keys.slots[arg][0], &keys.slots[arg][1], sizeof(keys.slots[0][0]) * (size_t)(n - 1));
		keys.slots[arg][n - 1] = first;
		return;
	}
	if (focused == NULL)
		return;
	if (focused->selected) {
		struct wm_view *v;

		wl_list_for_each(v, &s->views, link)
			if (v->selected && keys.kept[arg] < MAX_KEPT)
				keys.slots[arg][keys.kept[arg]++] = v;
	} else {
		keys.slots[arg][keys.kept[arg]++] = focused;
	}
	sound_play("dialog-information");
}

static int mark_of(const char *label)
{
	int i;

	for (i = 0; i < MAX_MARKS; i++)
		if (keys.marks[i].view && strcmp(keys.marks[i].label, label) == 0)
			return i;
	return -1;
}

static int mark_of_view(struct wm_view *v)
{
	int i;

	for (i = 0; i < MAX_MARKS; i++)
		if (keys.marks[i].view == v)
			return i;
	return -1;
}

/* MarkSet, MarkJump, MarkBring, MarkSwap: the next key names the mark */
static void mark_start(struct wm_server *s, struct wm_view *v, int arg)
{
	(void)s;
	keys.capturing = arg;
	keys.marker = v;
}

static void mark_unset(struct wm_server *s, struct wm_view *v, int arg)
{
	int i = mark_of_view(v);

	(void)s;
	(void)arg;
	if (i >= 0)
		keys.marks[i].view = NULL;
}

bool keys_capturing(void)
{
	return keys.capturing != MARK_IDLE;
}

/* the key after MarkSetKey...: Escape gives up */
bool keys_capture(struct wm_server *s, uint32_t mods, xkb_keysym_t sym)
{
	char name[32], label[64];
	int mode = keys.capturing, i;
	struct wm_view *marker = keys.marker;

	if (sym == XKB_KEY_NoSymbol || (sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R) ||
	    sym == XKB_KEY_ISO_Level3_Shift)
		return true;	/* a modifier alone: the key comes after */
	keys.capturing = MARK_IDLE;
	keys.marker = NULL;
	if (sym == XKB_KEY_Escape)
		return true;
	xkb_keysym_get_name(xkb_keysym_to_lower(sym), name, sizeof(name));
	snprintf(label, sizeof(label), "%s%s%s%s%s", mods & WLR_MODIFIER_LOGO ? "Mod4+" : "",
		 mods & WLR_MODIFIER_ALT ? "Mod1+" : "", mods & WLR_MODIFIER_CTRL ? "Control+" : "",
		 mods & WLR_MODIFIER_SHIFT ? "Shift+" : "", name);
	i = mark_of(label);
	switch (mode) {
	case MARK_SET:
		if (marker == NULL || (i >= 0 && keys.marks[i].view != marker)) {
			wlr_log(WLR_INFO, "window mark: %s is another window's", label);
			return true;
		}
		if (i < 0 && (i = mark_of_view(marker)) < 0)
			for (i = 0; i < MAX_MARKS && keys.marks[i].view; i++)
				;
		if (i >= MAX_MARKS)
			return true;
		keys.marks[i].view = marker;
		snprintf(keys.marks[i].label, sizeof(keys.marks[i].label), "%s", label);
		break;
	case MARK_JUMP:
		if (i >= 0)
			view_activate(keys.marks[i].view);
		break;
	case MARK_BRING:
		if (i >= 0)
			bring(s, keys.marks[i].view);
		break;
	case MARK_SWAP:
		if (i >= 0 && marker && keys.marks[i].view != marker) {
			struct wm_view *o = keys.marks[i].view;
			struct wlr_box a = view_frame_box(marker), b = view_frame_box(o);
			int wa = marker->workspace, wb = o->workspace;

			wlr_scene_node_set_position(&marker->scene_tree->node, b.x + frame_side_width(marker), b.y);
			wlr_scene_node_set_position(&o->scene_tree->node, a.x + frame_side_width(o), a.y);
			if (wa != wb) {
				workspace_move_view(marker, wb);
				workspace_move_view(o, wa);
			}
			frame_update(marker);
			frame_update(o);
		}
		break;
	default:
		break;
	}
	return true;
}

/* a window closed: out of the shortcuts and the marks */
void keys_view_gone(struct wm_view *view)
{
	int i, j;

	for (i = 0; i < SLOTS; i++)
		for (j = 0; j < keys.kept[i]; j++)
			if (keys.slots[i][j] == view) {
				memmove(&keys.slots[i][j], &keys.slots[i][j + 1],
					sizeof(keys.slots[0][0]) * (size_t)(keys.kept[i] - j - 1));
				keys.kept[i]--;
				j--;
			}
	for (i = 0; i < MAX_MARKS; i++)
		if (keys.marks[i].view == view)
			keys.marks[i].view = NULL;
	if (keys.marker == view)
		keys.marker = NULL;
}

/* --- captures ------------------------------------------------------------------------------ */

static void mkdirs(char *path)
{
	char *p;

	for (p = path + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(path, 0755);
			*p = '/';
		}
	mkdir(path, 0755);
}

/* $XDG_PICTURES_DIR/Screenshots/Screenshot from 2026-11-20 14-03-07.png; a new string */
static char *capture_path(void)
{
	char *pictures = WMUserDirectory("PICTURES", "Pictures"), *dir, *path, stamp[64];
	time_t now = time(NULL);
	struct tm tm;

	dir = wstrprintf("%s/Screenshots", pictures);
	wfree(pictures);
	mkdirs(dir);
	localtime_r(&now, &tm);
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &tm);
	path = wstrprintf("%s/Screenshot from %s.png", dir, stamp);
	wfree(dir);
	return path;
}

void keys_capture_box(struct wm_server *s, const struct wlr_box *box)
{
	char *path = capture_path();

	if (box->width > 0 && box->height > 0 && output_capture(s, box, path)) {
		wlr_log(WLR_INFO, "capture: %s", path);
		sound_play("screen-capture");
	} else {
		wlr_log(WLR_ERROR, "capture: %s not written", path);
	}
	wfree(path);
}

enum { CAPTURE_OUTPUT, CAPTURE_ACTIVE, CAPTURE_AREA, CAPTURE_SCREEN, CAPTURE_PICK, CAPTURE_PANEL };

/* the command of each capture key, and what it runs when the user sets none */
static const struct {
	const char *key, *fallback;
} capture_commands[] = {
	[CAPTURE_OUTPUT] = { "ScreenCaptureCommand", "wmshot --monitor" },
	[CAPTURE_ACTIVE] = { "WindowCaptureCommand", "wmshot --active" },
	[CAPTURE_AREA] = { "PartialCaptureCommand", "wmshot --area" },
	[CAPTURE_SCREEN] = { "FullScreenCaptureCommand", "wmshot --screen" },
	[CAPTURE_PICK] = { "PickWindowCaptureCommand", "wmshot --window" },
	[CAPTURE_PANEL] = { "ScreenshotPanelCommand", "wmshot --panel" },
};

/* the program of a command (its first word) can be run */
static bool runnable(const char *command)
{
	char word[256], *path;
	size_t n = strcspn(command, " \t");

	if (n == 0 || n >= sizeof(word))
		return false;
	memcpy(word, command, n);
	word[n] = 0;
	if (strchr(word, '/'))
		return access(word, X_OK) == 0;
	path = wfindfile(getenv("PATH"), word);
	if (path == NULL)
		return false;
	wfree(path);
	return true;
}

/*
 * The screenshot program chosen (ScreenshotProgram, a desktop file ID; WPrefs,
 * Default Applications) in place of wmshot, started for any key whose
 * command the user did not make their own: it asks itself what to capture.
 */
static bool capture_program(int arg)
{
	const char *cmd = defaults_string(capture_commands[arg].key, NULL);
	const char *id = defaults_string("ScreenshotProgram", NULL);
	WMDesktopEntry *e = id && *id ? WMFindApplication(id) : NULL;

	if (e == NULL || strcmp(id, "wmshot.desktop") == 0 || (cmd && strcmp(cmd, capture_commands[arg].fallback) != 0))
		return false;
	return WMLaunchDesktopEntry(e, NULL, 0) > 0;
}

/* the user's screenshot program for this key; false: the compositor captures */
static bool capture_command(int arg)
{
	const char *cmd = defaults_string(capture_commands[arg].key, capture_commands[arg].fallback);

	while (cmd && (*cmd == ' ' || *cmd == '\t'))
		cmd++;
	if (cmd == NULL || *cmd == 0 || strcasecmp(cmd, "builtin") == 0 || strcasecmp(cmd, "None") == 0)
		return false;
	if (!runnable(cmd)) {
		wlr_log(WLR_INFO, "capture: %s not found, captured by the compositor", cmd);
		return false;
	}
	spawn(cmd);
	return true;
}

/* CAPTURE_*: the monitor under the pointer, the focused window, a rectangle dragged next... */
static void capture(struct wm_server *s, struct wm_view *v, int arg)
{
	struct wlr_box b;

	if (capture_program(arg) || capture_command(arg))
		return;
	/* by the compositor: the whole screen and the panel as the monitor, a window clicked as a drag */
	if (arg == CAPTURE_PICK)
		arg = CAPTURE_AREA;
	if (arg == CAPTURE_SCREEN || arg == CAPTURE_PANEL)
		arg = CAPTURE_OUTPUT;
	if (arg == CAPTURE_AREA) {
		s->capture_pending = true;	/* input.c: the next drag on the screen */
		return;
	}
	if (arg == CAPTURE_ACTIVE) {
		if (v == NULL)
			return;
		b = view_frame_box(v);
	} else {
		struct wlr_output *o = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);

		if (o == NULL)
			return;
		wlr_output_layout_get_box(s->output_layout, o, &b);
	}
	keys_capture_box(s, &b);
}

/* --- the recording ------------------------------------------------------------------------- */

/* the session of the recording ScreenRecordKey started; 0: none */
static pid_t recording;

/* $XDG_VIDEOS_DIR/Screencasts/Screencast from 2026-11-25 00-10-07.mp4; a new string */
static char *record_path(void)
{
	char *videos = WMUserDirectory("VIDEOS", "Videos"), *dir, *path, stamp[64];
	time_t now = time(NULL);
	struct tm tm;

	dir = wstrprintf("%s/Screencasts", videos);
	wfree(videos);
	mkdirs(dir);
	localtime_r(&now, &tm);
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &tm);
	path = wstrprintf("%s/Screencast from %s.mp4", dir, stamp);
	wfree(dir);
	return path;
}

/* ScreenRecordKey: a recording starts, or the one running ends */
static void record_toggle(struct wm_server *s, struct wm_view *v, int arg)
{
	const char *cmd;
	char *path, *quoted, *line;

	if (recording > 0 && kill(-recording, 0) == 0) {
		kill(-recording, SIGINT);	/* wmshot writes the end of the file, then quits */
		wlr_log(WLR_INFO, "record: stopped");
		recording = 0;
		return;
	}
	recording = 0;	/* none, or it ended by itself (the area given up, --duration) */
	cmd = defaults_string("ScreenRecordCommand", "wmshot --area --record");
	while (cmd && (*cmd == ' ' || *cmd == '\t'))
		cmd++;
	if (cmd == NULL || *cmd == 0 || strcasecmp(cmd, "None") == 0)
		return;
	if (!runnable(cmd)) {
		wlr_log(WLR_ERROR, "record: %s not found", cmd);
		return;
	}
	path = record_path();
	quoted = shell_quote(path);
	if (quoted) {
		line = wstrprintf("%s %s", cmd, quoted);
		recording = spawn(line);
		if (recording < 0)
			recording = 0;
		wlr_log(WLR_INFO, "record: %s", line);
		wfree(line);
		free(quoted);
	}
	wfree(path);
}

/* --- the table ------------------------------------------------------------------------------- */

/*
 * The keys of a group, before the others: each acts only where it applies
 * (false: the next action of the same key runs). Mod+Shift and an arrow: in
 * a grid the window moves, in a cascade it turns, else the focus moves
 * (FocusNextKey, FocusPrevKey).
 */
static const struct {
	const char *key, *fallback;
	bool window;	/* needs the focused window */
	bool (*act)(struct wm_server *, struct wm_view *, int);
	int arg;
} group_actions[] = {
	{ "ArrangeMoveLeftKey", "Mod+Shift+Left", true, move_in_grid, ARRANGE_LEFT },
	{ "ArrangeMoveRightKey", "Mod+Shift+Right", true, move_in_grid, ARRANGE_RIGHT },
	{ "ArrangeMoveUpKey", "Mod+Shift+Up", true, move_in_grid, ARRANGE_UP },
	{ "ArrangeMoveDownKey", "Mod+Shift+Down", true, move_in_grid, ARRANGE_DOWN },
	{ "ArrangeNextKey", "Mod+Shift+Right", false, rotate, 0 },
	{ "ArrangePrevKey", "Mod+Shift+Left", false, rotate, 1 },
	{ "ArrangeGrowKey", "Mod+Shift+plus", true, resize_in_group, 1 },
	{ "ArrangeShrinkKey", "Mod+Shift+minus", true, resize_in_group, -1 },
};

static const struct {
	const char *key, *fallback;
	bool window;	/* needs the focused window */
	void (*run)(struct wm_server *, struct wm_view *, int);
	int arg;
} actions[] = {
	{ "RaiseKey", "None", true, raise_view, 0 },
	{ "LowerKey", "None", true, lower_view, 0 },
	{ "RaiseLowerKey", "None", true, raise_lower, 0 },
	{ "KeepOnTopKey", "None", true, keep_level, 1 },
	{ "KeepAtBottomKey", "None", true, keep_level, -1 },
	{ "OmnipresentKey", "None", true, omnipresent, 0 },
	{ "FocusNextKey", "Mod+Shift+Right", false, focus_step, 1 },
	{ "FocusPrevKey", "Mod+Shift+Left", false, focus_step, -1 },
	{ "FocusWindowLeftKey", "Mod+Left", true, focus_direction, 0 },
	{ "FocusWindowRightKey", "Mod+Right", true, focus_direction, 1 },
	{ "FocusWindowUpKey", "Mod+Up", true, focus_direction, 2 },
	{ "FocusWindowDownKey", "Mod+Down", true, focus_direction, 3 },
	{ "HMaximizeKey", "None", true, tile, SNAP_HMAX },
	{ "VMaximizeKey", "None", true, tile, SNAP_VMAX },
	{ "LHMaximizeKey", "None", true, tile, SNAP_LEFT },
	{ "RHMaximizeKey", "None", true, tile, SNAP_RIGHT },
	{ "THMaximizeKey", "None", true, tile, SNAP_TOP },
	{ "BHMaximizeKey", "None", true, tile, SNAP_BOTTOM },
	{ "TLCMaximizeKey", "None", true, tile, SNAP_TOP_LEFT },
	{ "TRCMaximizeKey", "None", true, tile, SNAP_TOP_RIGHT },
	{ "BLCMaximizeKey", "None", true, tile, SNAP_BOTTOM_LEFT },
	{ "BRCMaximizeKey", "None", true, tile, SNAP_BOTTOM_RIGHT },
	{ "MaximusKey", "None", true, tile, SNAP_MAXIMUS },
	{ "CenterKey", "None", true, center, 0 },
	{ "ArrangeCascadeKey", "Mod+Shift+C", false, arrange, ARRANGE_CASCADE },
	{ "ArrangeGridKey", "Mod+Shift+G", false, arrange, ARRANGE_GRID },
	{ "ArrangeSideBySideKey", "Mod+Shift+V", false, arrange, ARRANGE_SIDE_BY_SIDE },
	{ "ArrangeStackedKey", "Mod+Shift+H", false, arrange, ARRANGE_STACKED },
	{ "SelectAllKey", "Mod+Shift+A", false, select_all, 0 },
	{ "ArrangeGridSideKey", "Mod+Shift+R", false, grid_side, 0 },
	{ "ShuffleGroupColorsKey", "Mod+Shift+K", false, shuffle_colors, 0 },
	{ "HideOthersKey", "None", false, menu_command, 0 },
	{ "MinimizeAllKey", "None", false, minimize_all, 0 },
	{ "WindowRelaunchKey", "None", true, relaunch, 0 },
	{ "LastWorkspaceKey", "None", false, last_workspace, 0 },
	{ "WorkspaceTidyUpKey", "None", false, tidy_workspaces, 0 },
	{ "MoveToLastWorkspaceKey", "None", true, last_workspace, 1 },
	{ "MoveTo12to6HeadKey", "None", true, move_head, 1 },
	{ "MoveTo6to12HeadKey", "None", true, move_head, -1 },
	{ "ScreenSwitchKey", "None", false, switch_screen, 0 },
	{ "DockRaiseLowerKey", "None", false, dock_raise, 0 },
	{ "ClipRaiseLowerKey", "None", false, dock_raise, 1 },
	{ "WindowShortcut1Key", "None", false, window_shortcut, 0 },
	{ "WindowShortcut2Key", "None", false, window_shortcut, 1 },
	{ "WindowShortcut3Key", "None", false, window_shortcut, 2 },
	{ "WindowShortcut4Key", "None", false, window_shortcut, 3 },
	{ "WindowShortcut5Key", "None", false, window_shortcut, 4 },
	{ "WindowShortcut6Key", "None", false, window_shortcut, 5 },
	{ "WindowShortcut7Key", "None", false, window_shortcut, 6 },
	{ "WindowShortcut8Key", "None", false, window_shortcut, 7 },
	{ "WindowShortcut9Key", "None", false, window_shortcut, 8 },
	{ "WindowShortcut10Key", "None", false, window_shortcut, 9 },
	{ "MarkSetKey", "None", true, mark_start, MARK_SET },
	{ "MarkUnsetKey", "None", true, mark_unset, 0 },
	{ "MarkJumpKey", "None", false, mark_start, MARK_JUMP },
	{ "MarkBringKey", "None", false, mark_start, MARK_BRING },
	{ "MarkSwapKey", "None", true, mark_start, MARK_SWAP },
	{ "RunKey", "None", false, run_panel, 0 },
	{ "ExitKey", "None", false, menu_command, 1 },
	{ "ToggleKbdModeKey", "None", false, next_layout, 0 },
	{ "ScreenCaptureKey", "Mod4+Print", false, capture, CAPTURE_OUTPUT },
	{ "WindowCaptureKey", "Mod1+Print", false, capture, CAPTURE_ACTIVE },
	{ "PartialCaptureKey", "Shift+Print", false, capture, CAPTURE_AREA },
	{ "FullScreenCaptureKey", "Control+Print", false, capture, CAPTURE_SCREEN },
	{ "PickWindowCaptureKey", "Control+Mod1+Print", false, capture, CAPTURE_PICK },
	{ "ScreenshotPanelKey", "Print", false, capture, CAPTURE_PANEL },
	{ "ScreenRecordKey", "None", false, record_toggle, 0 },
};

/* true when the key is one of them (and it acted, or had no window to act on); a key several
 * actions share runs the first that applies */
bool keys_shortcut(struct wm_server *s, struct wm_view *focused, uint32_t mods, xkb_keysym_t sym)
{
	size_t i;

	for (i = 0; i < sizeof(group_actions) / sizeof(group_actions[0]); i++)
		if ((focused || !group_actions[i].window) &&
		    defaults_binding(s, group_actions[i].key, group_actions[i].fallback, mods, sym) &&
		    group_actions[i].act(s, focused, group_actions[i].arg))
			return true;
	for (i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (!defaults_binding(s, actions[i].key, actions[i].fallback, mods, sym))
			continue;
		if (actions[i].window && focused == NULL)
			return true;
		actions[i].run(s, focused, actions[i].arg);
		return true;
	}
	return false;
}

/* the next (1) or previous (-1) window gets the focus (MoveToNextWindow of the mouse, the wheel) */
void keys_focus_step(struct wm_server *s, int direction)
{
	struct wm_view *v, *focused = NULL;

	wl_list_for_each(v, &s->views, link)
		if (v->focused && v->mapped)
			focused = v;
	focus_step(s, focused, direction);
}
