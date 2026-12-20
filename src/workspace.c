/*
 * workspace.c -- workspaces (Window Maker's workspace.c)
 *
 * Each window belongs to a workspace (or to all: omnipresent); only the
 * windows of the current one show. Switching to a workspace that does not
 * exist yet makes it, as Window Maker's wWorkspaceChange(); its name shows
 * a moment in the middle of the screen (WorkspaceNameDisplayPosition).
 * The workspaces menu (WORKSPACE_MENU in the root menu): New, Destroy Last
 * (only when it has no windows), Tidy Up (below), then the workspaces, the
 * current one checked. The window menu's Move To lists them too. Their
 * names and the current one are kept in WMState (Workspaces = ({ Name = ...; }, ...);
 * Workspace = n), as Window Maker keeps them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_subcompositor.h>

#include <WINGs/WINGs.h>
#include <xkbcommon/xkbcommon.h>

#define DEFAULT_WORKSPACES 3
#define NAME_SHOW_MS 900
#define NAME_FADE_STEPS 6

static struct {
	struct wm_server *server;
	char *names[MAX_WORKSPACES];
	bool renamed[MAX_WORKSPACES];	/* named by the user: kept; the others follow the language */
	int count, current;
	WMMenu *menu;	/* WORKSPACE_MENU */
	WMMenu *moveTo;	/* the window menu's Move To */
	struct wm_view *moveTarget;
	struct wlr_scene_buffer *name;	/* the name shown on a change */
	struct wl_event_source *timer;
	int fade;
} ws;

static char *default_name(int i)
{
	char buf[32];

	snprintf(buf, sizeof(buf), _("Workspace %d"), i + 1);
	return strdup(buf);
}

extern const WMCatalog WaymakerCatalogs[];

/*
 * The name of workspace i as given by default in English or in a language
 * of the catalogs: written by a session in another language (or kept by an
 * older Waymaker), it is not one the user gave, and follows the language.
 */
static bool is_default_name(const char *name, int i)
{
	const WMCatalog *c;
	char buf[160];
	int j;

	snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
	if (strcmp(name, buf) == 0)
		return true;
	for (c = WaymakerCatalogs; c->language; c++)
		for (j = 0; j < c->count; j++)
			if (strcmp(c->strings[2 * j], "Workspace %d") == 0) {
				snprintf(buf, sizeof(buf), c->strings[2 * j + 1], i + 1);
				if (strcmp(name, buf) == 0)
					return true;
				break;
			}
	return false;
}

int workspace_count(void)
{
	return ws.count;
}

int workspace_current(void)
{
	return ws.current;
}

const char *workspace_name(int i)
{
	return i >= 0 && i < ws.count ? ws.names[i] : "";
}

/* shown now: mapped, not miniaturized, on this workspace or on all */
bool view_on_screen(struct wm_view *view)
{
	return view->mapped && !view->minimized && (view->omnipresent || view->workspace == ws.current);
}

void view_update_visibility(struct wm_view *view)
{
	wlr_scene_node_set_enabled(&view->scene_tree->node, !view->minimized && !view->revealing &&
				   (view->omnipresent || view->workspace == ws.current));
}

/* the first window shown, front to back, gets the focus; none: nobody has it */
void workspace_focus_top(struct wm_server *server)
{
	struct wm_view *v;

	wl_list_for_each(v, &server->views, link)
		if (view_on_screen(v)) {
			view_focus(v, view_surface(v));
			return;
		}
	wl_list_for_each(v, &server->views, link)
		if (v->focused) {
			v->focused = false;
			view_set_activated(v, false);
			frame_update(v);
		}
	wlr_seat_keyboard_notify_clear_focus(server->seat);
}

static void sync_count(void);
static int savedCount = -1, savedCurrent = -1;	/* as WMState has them */

/*
 * Something about the workspaces changed. How many there are and the
 * current one go to WMState at once when they differ from what it has:
 * WPrefs draws the workspaces from it (dynamic ones made or gone, another
 * one shown).
 */
static void changed(void)
{
	sync_count();
	if (ws.server && ws.count > 0 && (ws.count != savedCount || ws.current != savedCurrent))
		workspace_save(ws.server);
	clip_behavior_sync();	/* each workspace its own ClipBehaviors */
	clip_update();
	if (ws.server)
		dock_refresh(ws.server);	/* the Workspaces Dock shows this workspace's icons */
	if (ws.menu)
		workspace_menu_update();
	if (ws.moveTo && ws.moveTarget)
		workspace_move_menu(ws.moveTarget);
	winmenu_windows_changed(ws.server);
}

static bool make(int n)
{
	while (ws.count <= n) {
		if (ws.count >= MAX_WORKSPACES)
			return false;
		ws.names[ws.count] = default_name(ws.count);
		ws.renamed[ws.count] = false;
		ws.count++;
	}
	return true;
}

/*
 * Dynamic workspaces (DynamicWorkspaces, from the Clip's menu): going past
 * the last workspace makes a new one, and the workspaces at the end stay
 * only while something is on them (a window, an icon stuck to the Clip) or
 * they are the current one. Only the end goes: the workspaces before keep
 * their numbers and their windows.
 */
bool workspace_dynamic(void)
{
	return defaults_bool("DynamicWorkspaces", false);
}

/*
 * A fixed number of workspaces (FixedWorkspaces, YES by default; never with
 * dynamic ones): WorkspaceCount of them, 3 unless set. A key, the Clip, a
 * screen edge or Move To going past the last one makes none; only New and
 * Destroy Last (the workspaces menu, WPrefs) or WorkspaceCount change how
 * many there are. Neither fixed nor dynamic: going past the last one makes
 * workspaces, as Window Maker does, until they are tidied up.
 */
bool workspace_fixed(void)
{
	return !workspace_dynamic() && defaults_bool("FixedWorkspaces", true);
}

/* workspace n is there, or made now when the number is not fixed */
static bool reachable(int n)
{
	return n >= 0 && (n < ws.count || (!workspace_fixed() && make(n)));
}

static bool used(int n, struct wm_view *ignore)
{
	struct wm_view *v;

	wl_list_for_each(v, &ws.server->views, link)
		if (v != ignore && v->workspace == n && !v->omnipresent)
			return true;
	return dock_workspace_has_icons(n);
}

/* the empty workspaces after the current one, at the end: true when one went */
static bool prune(struct wm_view *ignore)
{
	bool gone = false;

	if (ws.server == NULL || !workspace_dynamic())
		return false;
	while (ws.count > 1 && ws.count - 1 > ws.current && !used(ws.count - 1, ignore)) {
		ws.count--;
		free(ws.names[ws.count]);
		ws.names[ws.count] = NULL;
		gone = true;
	}
	return gone;
}

/* --- the name on a change ---------------------------------------------------- */

static int name_step(void *data)
{
	(void)data;
	if (ws.name == NULL)
		return 0;
	if (ws.fade <= 0) {
		wlr_scene_node_destroy(&ws.name->node);
		ws.name = NULL;
		return 0;
	}
	wlr_scene_buffer_set_opacity(ws.name, (float)ws.fade / NAME_FADE_STEPS);
	ws.fade--;
	wl_event_source_timer_update(ws.timer, 40);
	return 0;
}

static void show_name(struct wm_server *server)
{
	const char *where = defaults_string("WorkspaceNameDisplayPosition", "center");
	struct wlr_buffer *buffer;
	struct wlr_box box;
	struct wlr_output *output;
	int w, h, x, y;

	if (ws.name) {
		wlr_scene_node_destroy(&ws.name->node);
		ws.name = NULL;
	}
	if (strcasecmp(where, "none") == 0)
		return;
	buffer = frame_text_buffer(ws.names[ws.current], "LargeDisplayFont", 28, &w, &h);
	if (buffer == NULL)
		return;
	output = wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
	wlr_output_layout_get_box(server->output_layout, output, &box);
	x = box.x + (box.width - w) / 2;
	y = box.y + (box.height - h) / 2;
	if (strncasecmp(where, "top", 3) == 0)
		y = box.y + 16;
	else if (strncasecmp(where, "bottom", 6) == 0)
		y = box.y + box.height - h - 16;
	if (strcasecmp(where, "topleft") == 0 || strcasecmp(where, "bottomleft") == 0)
		x = box.x + 16;
	else if (strcasecmp(where, "topright") == 0 || strcasecmp(where, "bottomright") == 0)
		x = box.x + box.width - w - 16;
	ws.name = wlr_scene_buffer_create(server->overlay, buffer);
	wlr_buffer_drop(buffer);
	wlr_scene_node_set_position(&ws.name->node, x, y);
	ws.fade = NAME_FADE_STEPS;
	if (ws.timer == NULL)
		ws.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), name_step, NULL);
	wl_event_source_timer_update(ws.timer, NAME_SHOW_MS);
}

/* --- changing ------------------------------------------------------------------ */

/* the workspace shown before the current one (Window Maker's LastWorkspaceKey) */
static int lastWorkspace;

int workspace_last(void)
{
	return lastWorkspace < workspace_count() ? lastWorkspace : 0;
}

void workspace_switch(struct wm_server *server, int n)
{
	struct wm_view *v;

	if (!reachable(n))
		return;
	if (n != ws.current)
		sound_play(n > ws.current ? "workspace-right" : "workspace-left");
	if (n != ws.current) {
		lastWorkspace = ws.current;
		ws.current = n;
		wl_list_for_each(v, &server->views, link)
			view_update_visibility(v);
		workspace_focus_top(server);
	}
	show_name(server);
	prune(NULL);	/* the empty one left behind, at the end */
	changed();
	/* each workspace keeps how its docks show: hidden under its maximized window, no slide */
	dock_workspace_shown();
	clip_workspace_shown();
}

void workspace_step(struct wm_server *server, int direction)
{
	int n = ws.current + direction;

	if (n < 0)
		n = ws.count - 1;	/* from the first back to the last */
	workspace_switch(server, n);
}

/*
 * A window being shown (view_mapped) opens on workspace n (made when there
 * is room for it), or on every one; false: it can not be, it opens on the
 * current one. Shown or hidden as that workspace is, view_mapped sees.
 */
bool workspace_open_on(struct wm_view *view, int n, bool omnipresent)
{
	if (!omnipresent && !reachable(n))
		return false;
	view->omnipresent = omnipresent;
	if (!omnipresent)
		view->workspace = n;
	changed();
	return true;
}

/* the window to another workspace; out of sight unless it is the current one */
void workspace_move_view(struct wm_view *view, int n)
{
	if (!reachable(n))
		return;
	view->workspace = n;
	view->omnipresent = false;
	view_rearrange(view);	/* maximized: the room the Workspaces Dock leaves there */
	view_update_visibility(view);
	if (view->focused && !view_on_screen(view))
		workspace_focus_top(view->server);
	prune(NULL);
	changed();
}

void workspace_set_omnipresent(struct wm_view *view, bool omnipresent)
{
	view->omnipresent = omnipresent;
	if (!omnipresent)
		view->workspace = ws.current;
	view_rearrange(view);
	view_update_visibility(view);
	changed();
}

/* New: one more, fixed or not (WorkspaceCount follows, sync_count) */
static void new_workspace(struct wm_server *server)
{
	if (ws.count < MAX_WORKSPACES) {
		make(ws.count);
		workspace_switch(server, ws.count - 1);
	}
}

/* the last one, when it has no windows (Window Maker refuses too) */
static bool destroy_last(struct wm_server *server)
{
	struct wm_view *v;
	int last = ws.count - 1;

	if (ws.count <= 1)
		return false;
	wl_list_for_each(v, &server->views, link)
		if (v->workspace == last && !v->omnipresent)
			return false;
	if (ws.current == last)
		workspace_switch(server, last - 1);
	free(ws.names[last]);
	ws.names[last] = NULL;
	ws.renamed[last] = false;
	ws.count--;
	changed();
	return true;
}

/* --- tidying up ---------------------------------------------------------------- */

/*
 * Tidy Up (the workspaces menu, WorkspaceTidyUpKey; also when the way of
 * making them changes: fixed or dynamic turned on). The workspaces they
 * keep stay where they are: WorkspaceCount of them when the number is fixed, else the first.
 * Each one after them with something on it (a window, an icon stuck to the
 * Workspaces Dock) goes, in their order, to the first empty one of those,
 * else right after them; the empty ones after them go. Nothing on a
 * workspace is lost: a fixed number too small for what is used stays
 * larger. Windows on the first and the seventh of ten, not fixed: on the
 * first and the second, the others gone.
 *
 * map[i]: where workspace i goes, -1 gone; the number of workspaces after.
 */
static int tidy_plan(int *map)
{
	int keep = workspace_fixed() ? defaults_int("WorkspaceCount", DEFAULT_WORKSPACES) : 1;
	bool taken[MAX_WORKSPACES] = { false };
	int next, i, k;

	keep = keep < 1 ? 1 : keep > MAX_WORKSPACES ? MAX_WORKSPACES : keep;
	next = keep;
	for (i = 0; i < ws.count; i++) {
		map[i] = i < keep ? i : -1;
		if (i < keep)
			taken[i] = used(i, NULL);
	}
	for (i = keep; i < ws.count; i++) {
		if (!used(i, NULL))
			continue;
		for (k = 0; k < keep && taken[k]; k++)
			;
		map[i] = k < keep ? k : next++;
		if (k < keep)
			taken[k] = true;
	}
	return next;
}

/* the plan changes something */
static bool tidy_needed(const int *map, int count)
{
	int i;

	if (count != ws.count)
		return true;
	for (i = 0; i < ws.count; i++)
		if (map[i] != i)
			return true;
	return false;
}

/*
 * The names go with the workspaces: one given by the user moves with its
 * windows, to an empty one not named by the user; the others are
 * "Workspace N" of their new place. The current one stays the one shown;
 * gone, the one now at its number, else the last.
 */
bool workspace_tidy_up(void)
{
	char *names[MAX_WORKSPACES] = { NULL };
	bool renamed[MAX_WORKSPACES] = { false };
	int map[MAX_WORKSPACES], count, i;
	struct wm_view *v;

	if (ws.server == NULL || ws.count < 1)
		return false;
	count = tidy_plan(map);
	if (!tidy_needed(map, count))
		return false;
	for (i = 0; i < ws.count; i++)
		if (map[i] == i) {
			names[i] = ws.names[i];
			renamed[i] = ws.renamed[i];
			ws.names[i] = NULL;
		}
	for (i = 0; i < ws.count; i++)
		if (map[i] >= 0 && map[i] != i && ws.renamed[i] && !renamed[map[i]]) {
			free(names[map[i]]);
			names[map[i]] = ws.names[i];
			renamed[map[i]] = true;
			ws.names[i] = NULL;
		}
	for (i = 0; i < ws.count; i++)
		free(ws.names[i]);
	for (i = 0; i < count; i++) {
		if (names[i] == NULL)
			names[i] = default_name(i);
		ws.names[i] = names[i];
		ws.renamed[i] = renamed[i];
	}
	for (; i < MAX_WORKSPACES; i++) {
		ws.names[i] = NULL;
		ws.renamed[i] = false;
	}
	wl_list_for_each(v, &ws.server->views, link) {
		int to = v->workspace >= 0 && v->workspace < ws.count && map[v->workspace] >= 0 ?
			map[v->workspace] : 0;	/* none: only an omnipresent one */

		if (to != v->workspace) {
			v->workspace = to;
			if (!v->omnipresent)
				view_rearrange(v);	/* maximized: the room the Workspaces Dock leaves there */
		}
	}
	dock_workspaces_moved(map, ws.count);
	lastWorkspace = lastWorkspace < ws.count && map[lastWorkspace] >= 0 ? map[lastWorkspace] : 0;
	if (map[ws.current] >= 0)
		ws.current = map[ws.current];
	else if (ws.current >= count)
		ws.current = count - 1;
	ws.count = count;
	wl_list_for_each(v, &ws.server->views, link)
		view_update_visibility(v);
	workspace_focus_top(ws.server);
	changed();
	workspace_save(ws.server);
	dock_workspace_shown();
	clip_workspace_shown();
	return true;
}

/* --- menus ------------------------------------------------------------------------ */

static void menu_new(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	new_workspace(ws.server);
}

static void menu_destroy_last(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	destroy_last(ws.server);
}

static void menu_tidy_up(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	workspace_tidy_up();
}

static void menu_rename(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	workspace_rename(ws.server, ws.current);
}

static void menu_map(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	workspace_map_open(ws.server);
}

static void menu_switch(WMWidget *self, void *data)
{
	(void)self;
	workspace_switch(ws.server, (int)(intptr_t)data);
}

static bool any_window_on(int n)
{
	struct wm_view *v;

	wl_list_for_each(v, &ws.server->views, link)
		if (v->mapped && v->workspace == n && !v->omnipresent)
			return true;
	return false;
}

/* another language: the names not given by the user, the menu's title and entries in it */
void workspace_language_changed(void)
{
	int i;

	for (i = 0; i < ws.count; i++)
		if (!ws.renamed[i]) {
			free(ws.names[i]);
			ws.names[i] = default_name(i);
		}
	if (ws.menu)
		WMSetMenuTitle(ws.menu, _("Workspaces"));
	changed();
}

void workspace_menu_update(void)
{
	WMMenuItem *item;
	int i;

	WMRemoveAllMenuItems(ws.menu);
	item = WMAddMenuItem(ws.menu, _("New"), menu_new, NULL);
	WMSetMenuItemEnabled(item, ws.count < MAX_WORKSPACES);
	WMSetMenuItemIconName(ws.menu, item, "list-add");
	item = WMAddMenuItem(ws.menu, _("Destroy Last"), menu_destroy_last, NULL);
	WMSetMenuItemEnabled(item, ws.count > 1 && !any_window_on(ws.count - 1));
	WMSetMenuItemIconName(ws.menu, item, "list-remove");
	item = WMAddMenuItem(ws.menu, _("Tidy Up"), menu_tidy_up, NULL);
	{
		int map[MAX_WORKSPACES];
		int count = tidy_plan(map);

		WMSetMenuItemEnabled(item, tidy_needed(map, count));
	}
	WMSetMenuItemIconName(ws.menu, item, "edit-clear");
	item = WMAddMenuItem(ws.menu, _("Rename..."), menu_rename, NULL);
	WMSetMenuItemIconName(ws.menu, item, "edit-rename");
	item = WMAddMenuItem(ws.menu, _("Map"), menu_map, NULL);
	WMSetMenuItemIconName(ws.menu, item, "view-grid");
	for (i = 0; i < ws.count; i++) {
		char key[32];
		const char *shortcut;

		item = WMAddMenuItem(ws.menu, ws.names[i], menu_switch, (void *)(intptr_t)i);
		WMSetMenuItemState(item, i == ws.current);
		/* the key of the workspace at the right, as Window Maker shows it */
		snprintf(key, sizeof(key), "Workspace%dKey", i + 1);
		if (i < 10) {
			char fallback[16];

			snprintf(fallback, sizeof(fallback), "Mod+%d", (i + 1) % 10);
			shortcut = defaults_string(key, fallback);
			if (strcasecmp(shortcut, "None") != 0) {
				char label[64];

				defaults_key_label(ws.server, shortcut, label, sizeof(label));
				WMSetMenuItemShortcut(item, label);
			}
		}
	}
	WMMenuChanged(ws.menu);
}

static void fill_menu(WMMenu *menu, void *data)
{
	(void)menu;
	(void)data;
	workspace_menu_update();
}

WMMenu *workspace_menu(void)
{
	if (ws.menu == NULL) {
		ws.menu = WMCreateMenu(frame_screen(), _("Workspaces"));
		WMSetMenuShowsIndicators(ws.menu, True);
		WMSetMenuFillAction(ws.menu, fill_menu, NULL);
		workspace_menu_update();
	}
	return ws.menu;
}

static bool alive(struct wm_view *view)
{
	struct wm_view *v;

	wl_list_for_each(v, &ws.server->views, link)
		if (v == view)
			return v->mapped;
	return false;
}

static void move_to(WMWidget *self, void *data)
{
	int n = (int)(intptr_t)data;
	struct wm_view *v = ws.moveTarget;

	(void)self;
	ws.moveTarget = NULL;
	if (!alive(v))
		return;
	if (v->selected) {
		/* the selected windows go together */
		struct wm_view *o, *tmp;

		wl_list_for_each_safe(o, tmp, &ws.server->views, link)
			if (o->selected && o->mapped)
				workspace_move_view(o, n);
	} else {
		workspace_move_view(v, n);
	}
}

/* Move To of the window menu: the workspaces, the window's own one checked */
WMMenu *workspace_move_menu(struct wm_view *view)
{
	WMMenuItem *item;
	int i;

	if (ws.moveTo == NULL) {
		ws.moveTo = WMCreateMenu(frame_screen(), NULL);
		WMSetMenuShowsIndicators(ws.moveTo, True);
	}
	ws.moveTarget = view;
	WMRemoveAllMenuItems(ws.moveTo);
	for (i = 0; i < ws.count; i++) {
		item = WMAddMenuItem(ws.moveTo, ws.names[i], move_to, (void *)(intptr_t)i);
		WMSetMenuItemState(item, !view->omnipresent && view->workspace == i);
	}
	if (ws.count < MAX_WORKSPACES && !workspace_fixed()) {
		char *name = default_name(ws.count);

		item = WMAddMenuItem(ws.moveTo, name, move_to, (void *)(intptr_t)ws.count);
		WMSetMenuItemIconName(ws.moveTo, item, "list-add");	/* a new one */
		free(name);
	}
	WMMenuChanged(ws.moveTo);
	return ws.moveTo;
}

void workspace_view_gone(struct wm_view *view)
{
	if (ws.moveTarget == view)
		ws.moveTarget = NULL;
	if (prune(view) || ws.menu)
		changed();
}

/* the empty ones at the end go now */
void workspace_prune(void)
{
	if (prune(NULL))
		changed();
}

/*
 * WorkspaceCount: how many workspaces there are when they are not dynamic,
 * set in WPrefs (Desktop, Behavior) and kept up to date here when they
 * change otherwise (the workspaces menu, a key to one not made yet), so
 * WPrefs shows how many there are. Fewer: the last ones go, their windows
 * to the last one left (nothing is lost); one with icons stuck to the
 * Workspaces Dock stays (their places on its grid are its own), the count
 * written back says so. Dynamic workspaces: the key is left as it is.
 */
static int countSeen = -1;	/* WorkspaceCount as read last: only a change of it is applied */

static void sync_count(void)
{
	char buf[16];

	if (ws.server == NULL || ws.count < 1 || workspace_dynamic() || defaults_int("WorkspaceCount", 0) == ws.count)
		return;
	snprintf(buf, sizeof(buf), "%d", ws.count);
	defaults_store("WorkspaceCount", buf);
	countSeen = ws.count;
}

static void set_count(int n)
{
	struct wm_view *v;
	int last;

	if (n > MAX_WORKSPACES)
		n = MAX_WORKSPACES;
	if (n > ws.count) {
		make(n - 1);
		changed();
		workspace_save(ws.server);
		return;
	}
	for (last = ws.count; last > n && !dock_workspace_has_icons(last - 1); last--)
		;
	if (last == ws.count) {
		sync_count();	/* none could go: WPrefs shows how many there are still */
		return;
	}
	wl_list_for_each(v, &ws.server->views, link)
		if (!v->omnipresent && v->workspace >= last) {
			v->workspace = last - 1;
			view_rearrange(v);
			view_update_visibility(v);
		}
	while (ws.count > last) {
		ws.count--;
		free(ws.names[ws.count]);
		ws.names[ws.count] = NULL;
		ws.renamed[ws.count] = false;
	}
	if (ws.current >= last)
		workspace_switch(ws.server, last - 1);	/* (the count already the new one) */
	changed();
	workspace_save(ws.server);
}

/*
 * The preferences read again: WorkspaceCount, and the way of making them
 * (DynamicWorkspaces, FixedWorkspaces) changed to fixed or dynamic: tidied
 * up at once (dynamic, the empty ones go; fixed, back to WorkspaceCount as
 * far as what is used lets them).
 */
static int waySeen = -1;	/* 0 neither, 1 fixed, 2 dynamic: as read last */

void workspace_apply_preferences(void)
{
	int want = defaults_int("WorkspaceCount", 0);
	int way = workspace_dynamic() ? 2 : workspace_fixed() ? 1 : 0;
	bool turned = waySeen >= 0 && way != waySeen && way != 0;

	if (ws.server == NULL || ws.count < 1)
		return;
	waySeen = way;
	if (workspace_dynamic()) {
		countSeen = want;
		if (!(turned && workspace_tidy_up()))
			workspace_prune();
		return;
	}
	if (turned) {
		countSeen = want;
		workspace_tidy_up();
		sync_count();
		return;
	}
	if (countSeen >= 0 && want > 0 && want != countSeen) {
		countSeen = want;
		set_count(want);
	} else {
		countSeen = want;
	}
	sync_count();
}

/* --- WMState ------------------------------------------------------------------------- */

static WMPropList *dict_get(WMPropList *d, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = d && WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v;
}

void workspace_init(struct wm_server *server)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *list, *cur;
	int i, saved = -1;
	bool stale = false;	/* a default name kept in WMState: written again without it */

	ws.server = server;
	free(path);
	list = dict_get(state, "Workspaces");
	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list) && ws.count < MAX_WORKSPACES; i++) {
		WMPropList *name = dict_get(WMGetFromPLArray(list, i), "Name");

		ws.names[ws.count] = default_name(ws.count);
		/* a Name is one the user gave (written before: also the default's, in any language, which is not one) */
		if (name && WMIsPLString(name) && is_default_name(WMGetFromPLString(name), ws.count)) {
			stale = true;
		} else if (name && WMIsPLString(name)) {
			free(ws.names[ws.count]);
			ws.names[ws.count] = strdup(WMGetFromPLString(name));
			ws.renamed[ws.count] = true;
		}
		ws.count++;
	}
	if (ws.count == 0) {
		/* the first time: as many as WorkspaceCount says; dynamic ones are made as needed */
		int n = workspace_dynamic() ? 1 : defaults_int("WorkspaceCount", DEFAULT_WORKSPACES);

		make(n < 1 ? 0 : n > MAX_WORKSPACES ? MAX_WORKSPACES - 1 : n - 1);
	}
	/*
	 * The session starts on the first workspace; with RestoreLastWorkspace
	 * on the one it was left on. Either way WMState is told at once, so
	 * WPrefs shows the one really current.
	 */
	cur = dict_get(state, "Workspace");
	if (cur && WMIsPLString(cur)) {
		ws.current = saved = atoi(WMGetFromPLString(cur));
		if (ws.current < 0 || ws.current >= ws.count)
			ws.current = 0;
	}
	if (!defaults_bool("RestoreLastWorkspace", false))
		ws.current = 0;
	if (state)
		WMReleasePropList(state);
	countSeen = ws.count;	/* WorkspaceCount set while not running: applied as a change */
	waySeen = workspace_dynamic() ? 2 : workspace_fixed() ? 1 : 0;
	if (ws.current != saved || stale)
		workspace_save(server);
}

void workspace_save(struct wm_server *server)
{
	char *path = state_path(), buf[16];
	WMPropList *state, *list = WMCreatePLArray(NULL), *k, *v;
	int i;

	(void)server;
	if (path == NULL)
		return;
	state = WMReadPropListFromFile(path);
	if (state == NULL || !WMIsPLDictionary(state)) {
		if (state)
			WMReleasePropList(state);
		state = WMCreatePLDictionary(NULL, NULL);
	}
	for (i = 0; i < ws.count; i++) {
		WMPropList *d = WMCreatePLDictionary(NULL, NULL);

		/* only a name given: the others are "Workspace N" in the language of the session */
		if (ws.renamed[i]) {
			k = WMCreatePLString("Name");
			v = WMCreatePLString(ws.names[i]);
			WMPutInPLDictionary(d, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
		}
		WMAddToPLArray(list, d);
		WMReleasePropList(d);
	}
	k = WMCreatePLString("Workspaces");
	WMPutInPLDictionary(state, k, list);
	WMReleasePropList(k);
	WMReleasePropList(list);
	savedCount = ws.count;
	savedCurrent = ws.current;
	snprintf(buf, sizeof(buf), "%d", ws.current);
	k = WMCreatePLString("Workspace");
	v = WMCreatePLString(buf);
	WMPutInPLDictionary(state, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	WMWritePropListToFile(state, path);
	WMReleasePropList(state);
	free(path);
}

/* --- renaming ------------------------------------------------------------------------ */

static void renamed(WMInputPanel *panel, const char *text, void *data)
{
	int n = (int)(intptr_t)data;

	(void)panel;
	if (text && *text && n >= 0 && n < ws.count) {
		free(ws.names[n]);
		ws.names[n] = strdup(text);
		ws.renamed[n] = true;
		changed();
		workspace_save(ws.server);
	}
}

/* a panel asks for the new name (Window Maker edits it in the menu or the Clip) */
void workspace_rename(struct wm_server *server, int n)
{
	char prompt[96];

	(void)server;
	if (n < 0 || n >= ws.count)
		return;
	snprintf(prompt, sizeof(prompt), _("The name of workspace %d:"), n + 1);
	WMShowInputPanel(frame_screen(), NULL, _("Rename Workspace"), prompt, ws.names[n], _("OK"), _("Cancel"), renamed,
			 (void *)(intptr_t)n);
	embed_run();
}

/* --- the workspace map (Window Maker's wsmap.c) ---------------------------------------- */

/*
 * It follows the session while it is open: the windows where they are
 * now, what they show (WorkspaceMapPreviews), drawn again as they change:
 * a window or one of its subsurfaces drawing something new (its commit),
 * a window shown or gone, a window dragged; what comes in at once drawn
 * once, when the event loop is idle. A window dragged by its
 * title bar to the corner that opens it (HotCornerActions) and let go over
 * a workspace goes to that workspace, back where it was before the drag;
 * the workspace under it is lit while it is carried. A window of the map
 * can be carried too, from one workspace to another or to another place
 * in its own: it goes where its miniature is let go. A click on it goes
 * to its workspace and gives it the focus.
 *
 * Every screen shows a map of its own, each cell a miniature of that
 * screen with the windows on it: a window can be taken from any of them,
 * and let go on another screen's map it goes to that screen.
 */
#define MAP_DRAG_DISTANCE 5	/* a press on a miniature: a drag past this, else a click */
#define MAP_PANELS 16

/* the map of one screen */
struct map_panel {
	struct wlr_box area;	/* the screen, in layout coordinates: what each cell shows */
	struct wlr_scene_buffer *node;
	int x, y, w, h, max;	/* the panel on the screen */
};

static struct {
	bool active;
	int selected;
	struct wm_server *server;
	struct map_panel panels[MAP_PANELS];
	int npanels;
	struct wl_event_source *idle;	/* drawn again once the events that came in are handled */
	struct wl_list watches;	/* struct map_watch: the surfaces of the windows, while it is open */
	int hover;	/* the workspace under what is carried, -1: none */
	int hoverPanel;	/* the map it is over */
	struct wm_view *carried;	/* a miniature pressed on, carried once dragged */
	bool dragging;
	double pressX, pressY;
	int offX, offY;	/* where the pointer took it, from its top left */
	int carriedW, carriedH;
	struct wlr_scene_buffer *ghost;	/* the miniature under the pointer */
} map = { .hover = -1, .hoverPanel = -1 };

/* a surface of a window (its own or a subsurface): what it draws changes the map */
struct map_watch {
	struct wl_list link;
	struct wlr_surface *surface;
	struct wl_listener commit;
	struct wl_listener new_subsurface;
	struct wl_listener destroy;
};

static void map_soon(void);

bool workspace_map_active(void)
{
	return map.active;
}

/* a window as the map draws it: its frame, relative to the screen of a panel */
static bool map_shows(struct wm_view *v)
{
	return v->mapped && !v->minimized;
}

static void map_rect(const struct map_panel *p, struct wm_view *v, struct wlr_box *r)
{
	int th = frame_title_height(v);

	r->x = v->scene_tree->node.x - p->area.x;
	r->y = v->scene_tree->node.y - p->area.y;
	r->width = view_geometry(v)->width;
	r->height = v->shaded ? th : view_geometry(v)->height + th;
}

/* a rectangle of the screen scaled into a cell (as frame_workspace_map_buffer draws it) */
static void map_scale(const struct map_panel *p, const struct wlr_box *cell, const struct wlr_box *r,
		      struct wlr_box *out)
{
	int ow = p->area.width > 0 ? p->area.width : 1, oh = p->area.height > 0 ? p->area.height : 1;

	out->x = cell->x + r->x * cell->width / ow;
	out->y = cell->y + r->y * cell->height / oh;
	out->width = r->width * cell->width / ow;
	out->height = r->height * cell->height / oh;
	if (out->width < 4)
		out->width = 4;
	if (out->height < 4)
		out->height = 4;
}

/* a panel per screen in the layout (those turned off left out); the ones of screens gone dropped */
static void map_panels(struct wm_server *server)
{
	struct wm_output *o;
	int n = 0;

	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_box b;

		if (n >= MAP_PANELS)
			break;
		wlr_output_layout_get_box(server->output_layout, o->wlr_output, &b);
		if (wlr_box_empty(&b))
			continue;
		map.panels[n].area = b;
		map.panels[n].max = b.width - 80;
		n++;
	}
	for (int i = n; i < map.npanels; i++) {
		if (map.panels[i].node) {
			wlr_scene_node_destroy(&map.panels[i].node->node);
			map.panels[i].node = NULL;
		}
	}
	map.npanels = n;
	if (map.hoverPanel >= n)
		map.hoverPanel = -1;
}

static void panel_paint(struct wm_server *server, int pi)
{
	struct map_panel *p = &map.panels[pi];
	struct wm_map_cell *cells = calloc((size_t)ws.count, sizeof(*cells));
	struct wlr_box screen = { 0, 0, p->area.width, p->area.height }, r, clip;
	struct wlr_buffer *buffer;
	struct wm_view *v;
	int i, w, h, lit;

	if (cells == NULL)
		return;
	for (i = 0; i < ws.count; i++) {
		cells[i].name = ws.names[i];
		cells[i].current = i == ws.current;
		cells[i].focused = -1;
	}
	/* back to front, so the front windows are drawn last; only those on this screen */
	wl_list_for_each_reverse(v, &server->views, link) {
		int th = frame_title_height(v);

		if (!map_shows(v) || (map.dragging && v == map.carried))
			continue;	/* the one carried: under the pointer */
		map_rect(p, v, &r);
		if (!wlr_box_intersection(&clip, &r, &screen))
			continue;
		for (i = 0; i < ws.count; i++) {
			struct wm_map_cell *c = &cells[i];

			if ((v->omnipresent || v->workspace == i) && c->nrects < MAP_RECTS) {
				c->rects[c->nrects] = r;
				if (defaults_bool("WorkspaceMapPreviews", true) && !v->shaded) {
					c->surfaces[c->nrects] = view_surface(v);
					c->sources[c->nrects] = *view_geometry(v);
					c->titles[c->nrects] = th;
				}
				if (v->focused)
					c->focused = c->nrects;
				c->nrects++;
			}
		}
	}
	lit = map.hover >= 0 && map.hoverPanel == pi ? map.hover : map.selected;
	buffer = frame_workspace_map_buffer(cells, ws.count, lit, &screen, 1, p->area.width, p->area.height, p->max,
					    &w, &h);
	free(cells);
	if (buffer == NULL)
		return;
	if (p->node == NULL)
		p->node = wlr_scene_buffer_create(server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(p->node, buffer);
	wlr_buffer_drop(buffer);
	if (p->node == NULL)
		return;
	p->w = w;
	p->h = h;
	p->x = p->area.x + (p->area.width - w) / 2;
	p->y = p->area.y + (p->area.height - h) / 2;
	wlr_scene_node_set_position(&p->node->node, p->x, p->y);
}

static void map_paint(struct wm_server *server)
{
	map_panels(server);
	for (int i = 0; i < map.npanels; i++)
		panel_paint(server, i);
	if (map.ghost)
		wlr_scene_node_raise_to_top(&map.ghost->node);
}

static void map_idle(void *data)
{
	(void)data;
	map.idle = NULL;
	if (map.active && map.server)
		map_paint(map.server);
}

/* something changed: drawn again once the events that came in with it are handled */
static void map_soon(void)
{
	if (!map.active || map.idle || map.server == NULL)
		return;
	map.idle = wl_event_loop_add_idle(wl_display_get_event_loop(map.server->display), map_idle, NULL);
}

static void watch_surface(struct wlr_surface *surface);

static void unwatch(struct map_watch *w)
{
	wl_list_remove(&w->link);
	wl_list_remove(&w->commit.link);
	wl_list_remove(&w->new_subsurface.link);
	wl_list_remove(&w->destroy.link);
	free(w);
}

static void watch_commit(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	map_soon();
}

static void watch_new_subsurface(struct wl_listener *listener, void *data)
{
	struct wlr_subsurface *sub = data;

	(void)listener;
	watch_surface(sub->surface);
	map_soon();
}

static void watch_destroy(struct wl_listener *listener, void *data)
{
	struct map_watch *w = wl_container_of(listener, w, destroy);

	(void)data;
	unwatch(w);
	map_soon();
}

/* a surface and its subsurfaces, each once */
static void watch_surface(struct wlr_surface *surface)
{
	struct wlr_subsurface *sub;
	struct map_watch *w;

	if (surface == NULL)
		return;
	wl_list_for_each(w, &map.watches, link)
		if (w->surface == surface)
			return;
	w = calloc(1, sizeof(*w));
	if (w == NULL)
		return;
	w->surface = surface;
	w->commit.notify = watch_commit;
	wl_signal_add(&surface->events.commit, &w->commit);
	w->new_subsurface.notify = watch_new_subsurface;
	wl_signal_add(&surface->events.new_subsurface, &w->new_subsurface);
	w->destroy.notify = watch_destroy;
	wl_signal_add(&surface->events.destroy, &w->destroy);
	wl_list_insert(&map.watches, &w->link);
	wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link)
		watch_surface(sub->surface);
	wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link)
		watch_surface(sub->surface);
}

static void unwatch_all(void)
{
	struct map_watch *w, *tmp;

	if (map.watches.next == NULL)
		return;
	wl_list_for_each_safe(w, tmp, &map.watches, link)
		unwatch(w);
}

/* a window shown while the map is open: what it draws followed too */
void workspace_map_view_shown(struct wm_view *view)
{
	if (!map.active)
		return;
	watch_surface(view_surface(view));
	map_soon();
}

static void ghost_drop(void)
{
	if (map.ghost) {
		wlr_scene_node_destroy(&map.ghost->node);
		map.ghost = NULL;
	}
}

static void map_close(void)
{
	map.active = false;
	map.hover = -1;
	map.hoverPanel = -1;
	map.carried = NULL;
	map.dragging = false;
	ghost_drop();
	unwatch_all();
	if (map.idle) {
		wl_event_source_remove(map.idle);
		map.idle = NULL;
	}
	for (int i = 0; i < map.npanels; i++) {
		if (map.panels[i].node) {
			wlr_scene_node_destroy(&map.panels[i].node->node);
			map.panels[i].node = NULL;
		}
	}
	map.npanels = 0;
}

/* the panel of the screen under the pointer, -1: none */
static int map_panel_under(struct wm_server *server)
{
	for (int i = 0; i < map.npanels; i++)
		if (wlr_box_contains_point(&map.panels[i].area, server->cursor->x, server->cursor->y))
			return i;
	return -1;
}

/* the cell under the pointer, -1: none; *panel: the map it is in */
static int map_cell_under(struct wm_server *server, int *panel)
{
	struct map_panel *p;
	int pi = map.active ? map_panel_under(server) : -1;

	*panel = pi;
	if (pi < 0)
		return -1;
	p = &map.panels[pi];
	if (p->node == NULL)
		return -1;
	return frame_workspace_map_cell_at(ws.count, p->area.width, p->area.height, p->max,
					   (int)server->cursor->x - p->x, (int)server->cursor->y - p->y);
}

/* the window whose miniature is under the pointer in a cell of a panel (the front one), NULL: none */
static struct wm_view *map_window_at(struct wm_server *server, int pi, int cell)
{
	struct map_panel *p = &map.panels[pi];
	struct wlr_box cb, r, m;
	struct wm_view *v;
	int px = (int)server->cursor->x - p->x, py = (int)server->cursor->y - p->y;

	frame_workspace_map_cell_box(ws.count, p->area.width, p->area.height, p->max, cell, &cb);
	if (!wlr_box_contains_point(&cb, px, py))
		return NULL;
	wl_list_for_each(v, &server->views, link) {
		if (!map_shows(v) || !(v->omnipresent || v->workspace == cell))
			continue;
		map_rect(p, v, &r);
		map_scale(p, &cb, &r, &m);
		if (wlr_box_contains_point(&m, px, py)) {
			map.offX = px - m.x;
			map.offY = py - m.y;
			map.carriedW = m.width;
			map.carriedH = m.height;
			return v;
		}
	}
	return NULL;
}

/* WorkspaceMapKey: every workspace at a glance; arrows or a click choose, Return goes, Escape stays */
void workspace_map_open(struct wm_server *server)
{
	if (map.active) {
		map_close();
		return;
	}
	map.server = server;
	map_panels(server);
	if (map.npanels == 0)
		return;
	map.selected = ws.current;
	map.hover = -1;
	map.hoverPanel = -1;
	map.active = true;
	wl_list_init(&map.watches);
	{
		struct wm_view *v;

		wl_list_for_each(v, &server->views, link)
			if (v->mapped)
				watch_surface(view_surface(v));
	}
	map_paint(server);
}

bool workspace_map_key(struct wm_server *server, xkb_keysym_t sym)
{
	int columns;

	if (!map.active)
		return false;
	{
		/* the columns of the map of the screen with the pointer */
		int pi = map_panel_under(server);
		struct map_panel *p = &map.panels[pi >= 0 ? pi : 0];
		struct wlr_box cb;

		frame_workspace_map_cell_box(ws.count, p->area.width, p->area.height, p->max, 0, &cb);
		columns = p->w > 0 ? (p->w - 14) / (cb.width + 14) : 1;
	}
	if (columns < 1)
		columns = 1;
	switch (sym) {
	case XKB_KEY_Escape:
		map_close();
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		map_close();
		workspace_switch(server, map.selected);
		return true;
	case XKB_KEY_Left:
		map.selected = (map.selected + ws.count - 1) % ws.count;
		break;
	case XKB_KEY_Right:
		map.selected = (map.selected + 1) % ws.count;
		break;
	case XKB_KEY_Up:
		if (map.selected - columns >= 0)
			map.selected -= columns;
		break;
	case XKB_KEY_Down:
		if (map.selected + columns < ws.count)
			map.selected += columns;
		break;
	case XKB_KEY_Home:
		map.selected = 0;
		break;
	case XKB_KEY_End:
		map.selected = ws.count - 1;
		break;
	default:
		if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9 && (int)(sym - XKB_KEY_1) < ws.count)
			map.selected = (int)(sym - XKB_KEY_1);
		break;
	}
	map_paint(server);
	return true;
}

/*
 * A press on a miniature takes it (carried once dragged, a click else);
 * on a workspace elsewhere goes there; out of the maps closes them. The
 * release ends what the press began: let go on another screen's map, the
 * window goes to that screen. True while the map is open.
 */
bool workspace_map_button(struct wm_server *server, bool pressed)
{
	int cell, pi;

	if (!map.active)
		return false;
	cell = map_cell_under(server, &pi);
	if (pressed) {
		struct wm_view *v = cell >= 0 ? map_window_at(server, pi, cell) : NULL;

		if (v) {
			map.carried = v;
			map.dragging = false;
			map.pressX = server->cursor->x;
			map.pressY = server->cursor->y;
			return true;
		}
		map_close();
		if (cell >= 0)
			workspace_switch(server, cell);
		return true;
	}
	if (map.carried == NULL)
		return true;
	if (!map.dragging) {
		/* a click on a window: its workspace, and the focus */
		struct wm_view *v = map.carried;

		map_close();
		if (cell >= 0)
			workspace_switch(server, cell);
		if (view_on_screen(v))
			view_focus(v, view_surface(v));
		return true;
	}
	if (cell >= 0) {
		struct wm_view *v = map.carried;
		struct map_panel *p = &map.panels[pi];
		struct wlr_box cb;
		int gx = (int)server->cursor->x - p->x - map.offX, gy = (int)server->cursor->y - p->y - map.offY;

		/* where its miniature was let go in that workspace, on that screen */
		frame_workspace_map_cell_box(ws.count, p->area.width, p->area.height, p->max, cell, &cb);
		wlr_scene_node_set_position(&v->scene_tree->node, p->area.x + (gx - cb.x) * p->area.width / cb.width,
					    p->area.y + (gy - cb.y) * p->area.height / cb.height);
		if (!v->omnipresent && v->workspace != cell)
			workspace_move_view(v, cell);
	}
	map.carried = NULL;
	map.dragging = false;
	map.hover = -1;
	map.hoverPanel = -1;
	ghost_drop();
	if (map.active)
		map_paint(server);
	return true;
}

/* the pointer moved with a miniature pressed on: carried under it, the workspace under it lit */
bool workspace_map_motion(struct wm_server *server)
{
	struct wm_view *v = map.carried;
	double dx, dy;

	if (!map.active || v == NULL)
		return false;
	dx = server->cursor->x - map.pressX;
	dy = server->cursor->y - map.pressY;
	if (!map.dragging && dx * dx + dy * dy < MAP_DRAG_DISTANCE * MAP_DRAG_DISTANCE)
		return true;
	if (!map.dragging || map.ghost == NULL) {
		struct wlr_buffer *buffer;
		struct wlr_box geo = *view_geometry(v);
		int th = frame_title_height(v), full = v->shaded ? th : geo.height + th;
		int tb = full > 0 ? th * map.carriedH / full : 0;

		map.dragging = true;
		buffer = frame_workspace_map_window_buffer(defaults_bool("WorkspaceMapPreviews", true) && !v->shaded ?
							   view_surface(v) : NULL, &geo, tb, v->focused,
							   map.carriedW, map.carriedH);
		if (buffer) {
			ghost_drop();
			map.ghost = wlr_scene_buffer_create(server->overlay, buffer);
			wlr_buffer_drop(buffer);
			if (map.ghost)
				wlr_scene_buffer_set_opacity(map.ghost, 0.9f);
		}
	}
	if (map.ghost)
		wlr_scene_node_set_position(&map.ghost->node, (int)server->cursor->x - map.offX,
					    (int)server->cursor->y - map.offY);
	map.hover = map_cell_under(server, &map.hoverPanel);
	map_soon();
	return true;
}

/* a window gone (closed, unmapped): not carried any more */
void workspace_map_view_gone(struct wm_view *view)
{
	map_soon();	/* no longer drawn */
	if (map.carried != view)
		return;
	map.carried = NULL;
	map.dragging = false;
	map.hover = -1;
	map.hoverPanel = -1;
	ghost_drop();
	map_soon();
}

/* a window dragged by its title bar while the map is open: shown where it is, the workspace under the pointer lit */
void workspace_map_window_moved(struct wm_server *server)
{
	if (!map.active)
		return;
	map.hover = map_cell_under(server, &map.hoverPanel);
	map_soon();
}

/*
 * That window let go: over a workspace, it goes there, back where it was
 * before the drag. True while the map is open (no snapping to the corner
 * the map was opened from).
 */
bool workspace_map_window_drop(struct wm_server *server)
{
	struct wm_view *v = server->grabbed_view;
	int cell, pi;

	if (!map.active)
		return false;
	cell = map_cell_under(server, &pi);
	map.hover = -1;
	map.hoverPanel = -1;
	if (v && cell >= 0) {
		wlr_scene_node_set_position(&v->scene_tree->node, (int)(server->grab_start_x - server->grab_x),
					    (int)(server->grab_start_y - server->grab_y));
		if (!v->omnipresent && v->workspace != cell)
			workspace_move_view(v, cell);
	}
	if (map.active)
		map_paint(server);
	return true;
}

/*
 * The next or the previous workspace as the Clip and the screen edges go
 * there: past the last one a new one when asked (Control on the Clip) or
 * AdvanceToNewWorkspace, none when their number is fixed; around with
 * CycleWorkspaces. The workspace
 * reached, -1 when there is none.
 */
int workspace_neighbour(int direction, bool make)
{
	int n = ws.current + direction;

	make = !workspace_fixed() && (make || defaults_bool("AdvanceToNewWorkspace", false) || workspace_dynamic());
	if (n >= ws.count)
		return make && n < MAX_WORKSPACES ? n : defaults_bool("CycleWorkspaces", false) ? 0 : -1;
	if (n < 0)
		return defaults_bool("CycleWorkspaces", false) ? ws.count - 1 : -1;
	return n;
}
