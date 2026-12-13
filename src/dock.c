/*
 * dock.c -- the Dock and the appicons of Window Maker (dock.c, appicon.c)
 *
 * A column of 64x64 tiles at the right edge of its monitor (DockMonitor, hider.c), above the
 * windows (maximized windows leave its column free): first the main tile of
 * Waymaker, then the applications kept in the dock. An application that is
 * not running shows Window Maker's three dots. A click on a tile brings the
 * application's windows forward (back from miniaturized, one after another
 * on more clicks), or starts it when none is open; the middle button starts
 * another instance; the right button has a menu (start, keep in or remove
 * from the dock, close its windows, and how the dock behaves). The main tile
 * opens About in WPrefs (who made Waymaker, its version, the computer), from
 * where every page of the preferences is one click away; its right button,
 * the dock's menu.
 *
 * DockBehavior: OnTop (over the windows, always shown), AutoRaiseLower (under
 * the windows, raised while the pointer is over it) or AutoHide (out of the
 * screen, sliding in when the pointer touches the edge of its column),
 * DodgeWindows (out while a window covers it) or FloatOnTop (over the
 * windows, always shown, its column not kept free: maximized windows go
 * under it). The Clip has the same, one for each workspace (ClipBehaviors: clip.c), with the same menu
 * entries, for the workspace shown.
 *
 * Running applications that are not in the dock get an appicon in the icon
 * yard, along the bottom of the output, with the same clicks.
 *
 * Applications are found through their .desktop files (app_id, desktop file
 * ID or StartupWMClass) for the icon and the command. The dock is kept in
 * $XDG_CONFIG_HOME/waymaker/WMState as Window Maker keeps it:
 *
 *   { Dock = { Applications = ( { Name = "org.gnome.Nautilus"; Command = "nautilus"; }, ... ); }; }
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WEffects.h>
#include <WINGs/WDockApps.h>

#define MAX_TILES 64

/* where the Dock is along its side */
enum { ALIGN_FREE, ALIGN_START, ALIGN_CENTER, ALIGN_END };
#define LAUNCH_MS 6000	/* a tile stays pressed this long while its application starts */

struct tile {
	char *name;	/* the desktop file ID without .desktop, or an app_id */
	char *command;	/* when there is no .desktop file */
	char *icon;	/* an icon name or file */
	bool docked, main;
	bool clipped;	/* stuck to the Workspaces Dock (the Clip) */
	int workspace;	/* the workspace whose Workspaces Dock holds it */
	int cx, cy;	/* its cell on the Workspaces Dock's grid (the Clip at 0,0) */
	bool placed;	/* has a cell (one saved before cells: given one) */
	bool running, hover, launching;
	struct timespec launched;
	int painted;	/* flags of the buffer shown; -1: none */
	struct wlr_scene_buffer *node;
	/* a dockapp (zwlmaker_icon_manager_v1, iconmgr.c): its surface on the tile */
	bool dockapp;
	bool autolaunch;	/* started with the session (Window Maker's AutoLaunch) */
	/* where its new windows open (Monitor of its entry): Pointer, Primary or a connector;
	 * "": as NewWindowMonitor of the preferences says */
	char monitor[128];
	struct icon *client;	/* the program's icon while it runs */
	struct wlr_scene_tree *content;	/* its surface, kept over the tile (follow) */
	bool bouncing;	/* its application started: it jumps off its edge (Window Maker's wAppBounce) */
	WMBounce bounce;
	int bounceDx, bounceDy;
};

static struct {
	struct wm_server *server;
	struct tile *tiles[MAX_TILES];	/* the main tile, the docked ones, then the icon yard */
	int count;
	struct tile *hover;
	struct wl_event_source *timer;	/* ends the launching look */
	WMMenu *menu;	/* of the last right click */
	struct tile *menu_tile;
	struct wlr_box area;	/* the output the dock is on */
	struct hider hider;	/* how it shows (DockBehavior) */
	struct hider runHider;	/* the icon yard's: it hides as the Dock does (DockBehavior) */
	int edge;	/* the side it is fixed to: EDGE_LEFT, EDGE_RIGHT (at first), EDGE_TOP, EDGE_BOTTOM */
	int along;	/* how far along that side the main tile is */
	int align;	/* ALIGN_START, ALIGN_CENTER, ALIGN_END of that side; ALIGN_FREE: at along (dragged) */
	bool joined;	/* the Workspaces Dock at its head: placed, hidden and shown together */
	bool allHidden;	/* joined, everything gone into the Workspaces Dock (its double click) */
	bool collapsed;	/* its icons hidden (a double click on the main tile) */
	bool taking, takeMoved;	/* the main tile pressed: maybe the dock moved */
	int takeEdge;	/* the side it was on when pressed: the windows make room once it is put down on another */
	struct touch_hold takeHold;	/* pressed with a finger: held before it moves */
	int takeX, takeY, takeDx, takeDy;
	long lastMainClick;	/* ms */
	struct wl_event_source *clickTimer;	/* the main tile's single click, unless a double one */
	struct tile *carried;	/* being dragged: the others make room for it */
	int roomSlot;	/* the place of the Dock opened for it, -1: none */
	int pushCell, pushDx, pushDy;	/* the Workspaces Dock's cell it goes to, which way the icons there go */
	struct wl_event_source *glideTimer;	/* the tiles gliding to the places made */
	char monitor[64];	/* the connector of the monitor it is on (DockMonitor) */
	bool fade, yardFade;	/* their side against another monitor: they fade in place, not slide out */
	struct wl_event_source *moveTimer;	/* DockMonitor = All: the pointer resting at its side elsewhere */
	char moveTo[64];
} dock;

/* --- applications ------------------------------------------------------------ */

static char *strip_desktop(const char *id)
{
	size_t n = strlen(id);
	char *s = strdup(id);

	if (s && n > 8 && strcmp(id + n - 8, ".desktop") == 0)
		s[n - 8] = 0;
	return s;
}

/* the name of the application a window belongs to: its desktop file ID when found */
static char *app_of_view(struct wm_view *view)
{
	struct wm_view *top = view;
	const char *app_id;
	WMDesktopEntry *entry;

	/* a dialog is its owner's application's, though another client shows it
	 * (the file chooser of the portal, over the browser that asked for it) */
	while (view_parent(top))
		top = view_parent(top);
	app_id = view_app_id(top);
	if (app_id == NULL || *app_id == 0)
		return NULL;
	/* a portal's dialog without its owner: not an application of its own */
	if (strncmp(app_id, "xdg-desktop-portal", 18) == 0)
		return NULL;
	entry = WMFindApplication(app_id);
	return entry ? strip_desktop(WMDesktopEntryID(entry)) : strdup(app_id);
}

static bool same_app(const char *a, const char *b)
{
	return a && b && strcasecmp(a, b) == 0;
}

static WMDesktopEntry *entry_of(struct tile *t)
{
	WMDesktopEntry *entry = WMFindApplication(t->name);

	if (entry == NULL) {
		char *id = malloc(strlen(t->name) + 9);

		if (id) {
			sprintf(id, "%s.desktop", t->name);
			entry = WMFindApplication(id);
			free(id);
		}
	}
	return entry;
}

/* DisableDock (NO): no applications dock; its applications stay kept for when it comes back */
static bool dock_disabled(void)
{
	return defaults_bool("DisableDock", false);
}

static struct tile *tile_new(const char *name, const char *command, bool docked)
{
	struct tile *t = calloc(1, sizeof(*t));
	WMDesktopEntry *entry;

	if (t == NULL)
		return NULL;
	t->name = strdup(name);
	t->command = command ? strdup(command) : NULL;
	t->docked = docked;
	t->painted = -1;
	entry = entry_of(t);
	t->icon = strdup(entry && WMDesktopEntryIcon(entry) ? WMDesktopEntryIcon(entry) : name);
	return t;
}

static void forget_drag(struct tile *t);
static int clip_cell_at(int tx, int ty);

static void tile_free(struct tile *t)
{
	forget_drag(t);
	reopen_forget_tile(t);
	if (t->client)
		iconmgr_forget_tile(t->client);
	if (t->node)
		wlr_scene_node_destroy(&t->node->node);
	if (dock.hover == t)
		dock.hover = NULL;
	balloon_hide(t);
	if (dock.menu_tile == t)
		dock.menu_tile = NULL;
	free(t->name);
	free(t->command);
	free(t->icon);
	free(t);
}

static void launch(struct tile *t)
{
	WMDesktopEntry *entry = entry_of(t);

	if (entry)
		WMLaunchDesktopEntry(entry, NULL, 0);
	else
		spawn(t->command ? t->command : t->name);
	t->launching = true;
	clock_gettime(CLOCK_MONOTONIC, &t->launched);
	wl_event_source_timer_update(dock.timer, LAUNCH_MS);
	dock_refresh(dock.server);
}

/* --- persistence ----------------------------------------------------------------- */

/*
 * A window is of a tile's application when its desktop file ID is the
 * tile's, when its app_id is the StartupWMClass of the tile's .desktop file,
 * or the program its command starts (wterm for "wterm -e top").
 */
static bool tile_matches(struct tile *t, struct wm_view *view, const char *app)
{
	struct wm_view *top = view;
	const char *app_id;
	WMDesktopEntry *entry;
	const char *cmd, *start, *end, *slash;

	/* the windows a running dockapp opens (waycalendar's month) are its own;
	 * those of a program it starts too, by their app_id (below) */
	if (t->dockapp && t->client && iconmgr_owns(t->client, view_surface(view)))
		return true;
	if (t->main || app == NULL)
		return false;
	while (view_parent(top))
		top = view_parent(top);	/* a dialog: its owner's, as app_of_view() goes */
	app_id = view_app_id(top);
	if (t->clipped && !t->dockapp && t->workspace != workspace_current())
		return false;	/* another workspace's */
	if (same_app(t->name, app))
		return true;
	if (app_id == NULL || *app_id == 0)
		return false;
	entry = entry_of(t);
	if (entry && same_app(WMDesktopEntryStartupWMClass(entry), app_id))
		return true;
	cmd = t->command ? t->command : entry ? WMDesktopEntryExec(entry) : NULL;
	if (cmd == NULL)
		return false;
	for (start = cmd; *start == ' '; start++)
		;
	for (end = start; *end && *end != ' '; end++)
		;
	for (slash = start; slash < end; slash++)
		if (*slash == '/')
			start = slash + 1;
	return (size_t)(end - start) == strlen(app_id) && strncasecmp(start, app_id, (size_t)(end - start)) == 0;
}

/* a value of a dictionary by a C string key */
static WMPropList *get(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v;
}

char *state_path(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char *path = malloc(1024);

	if (path == NULL)
		return NULL;
	if (xdg && *xdg)
		snprintf(path, 1024, "%s/waymaker/WMState", xdg);
	else
		snprintf(path, 1024, "%s/.config/waymaker/WMState", home ? home : ".");
	return path;
}

/* puts a value created for it (released here: the dictionary holds it) */
static void put(WMPropList *dict, const char *key, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key);

	WMPutInPLDictionary(dict, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static void save(void)
{
	char *path = state_path();
	WMPropList *state, *apps = WMCreatePLArray(NULL), *clipApps = WMCreatePLArray(NULL);
	int i;

	dock_menus_refresh();
	if (path == NULL)
		return;
	state = WMReadPropListFromFile(path);
	if (state == NULL || !WMIsPLDictionary(state)) {
		if (state)
			WMReleasePropList(state);
		state = WMCreatePLDictionary(NULL, NULL);
	}
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		WMPropList *app;
		char ws[16];

		if (!(t->docked || t->clipped) || t->main)
			continue;
		app = WMCreatePLDictionary(NULL, NULL);
		put(app, "Name", WMCreatePLString(t->name));
		if (t->command)
			put(app, "Command", WMCreatePLString(t->command));
		if (t->dockapp) {
			/* Window Maker keeps AutoLaunch per tile; a dockapp comes back with the session */
			put(app, "DockApp", WMCreatePLString("YES"));
			put(app, "AutoLaunch", WMCreatePLString(t->autolaunch ? "YES" : "NO"));
		}
		if (t->monitor[0])
			put(app, "Monitor", WMCreatePLString(t->monitor));
		if (t->clipped) {
			snprintf(ws, sizeof(ws), "%d", t->workspace);
			put(app, "Workspace", WMCreatePLString(ws));
			snprintf(ws, sizeof(ws), "%d,%d", t->cx, t->cy);
			put(app, "Position", WMCreatePLString(ws));
			WMAddToPLArray(clipApps, app);
		} else {
			WMAddToPLArray(apps, app);
		}
		WMReleasePropList(app);
	}
	{
		WMPropList *d = WMCreatePLDictionary(NULL, NULL), *c = get(state, "Clip");
		char pos[32];

		put(d, "Applications", apps);
		snprintf(pos, sizeof(pos), "%d", dock.along);
		put(d, "Along", WMCreatePLString(pos));
		put(d, "Edge", WMCreatePLString(edge_name(dock.edge)));
		put(d, "Align", WMCreatePLString(dock.align == ALIGN_START ? "Start" : dock.align == ALIGN_CENTER ? "Center" :
						   dock.align == ALIGN_END ? "End" : "Free"));
		put(d, "Collapsed", WMCreatePLString(dock.collapsed ? "YES" : "NO"));
		put(d, "JoinedToClip", WMCreatePLString(dock.joined ? "YES" : "NO"));
		put(d, "AllHidden", WMCreatePLString(dock.allHidden ? "YES" : "NO"));
		put(state, "Dock", d);
		/* the Workspaces Dock's applications, beside its place (clip.c) */
		if (c && WMIsPLDictionary(c))
			WMRetainPropList(c);
		else
			c = WMCreatePLDictionary(NULL, NULL);
		put(c, "Applications", clipApps);
		put(state, "Clip", c);
	}
	{
		/* the directory, the first time */
		char *slash = strrchr(path, '/');

		if (slash) {
			*slash = 0;
			mkdir(path, 0755);
			*slash = '/';
		}
	}
	if (!WMWritePropListToFile(state, path))
		wlr_log(WLR_ERROR, "dock: cannot write %s", path);
	WMReleasePropList(state);
	free(path);
}

static struct tile *add_docked(const char *name, const char *command)
{
	struct tile *t;

	if (dock.count >= MAX_TILES || name == NULL || *name == 0)
		return NULL;
	t = tile_new(name, command, true);
	if (t)
		dock.tiles[dock.count++] = t;
	return t;
}

static bool is_yes(WMPropList *v)
{
	return v && WMIsPLString(v) && (WMGetFromPLString(v)[0] == 'Y' || WMGetFromPLString(v)[0] == 'y');
}

/* the Monitor of a tile's entry: where its new windows open */
static void load_monitor(struct tile *t, WMPropList *v)
{
	snprintf(t->monitor, sizeof(t->monitor), "%s", v && WMIsPLString(v) ? WMGetFromPLString(v) : "");
}

/* the program the person opens a type with (its default, as file managers open files): by its desktop ID */
static void add_default_for(const char *mime_type)
{
	WMDesktopEntry *e = WMDefaultApplicationForMimeType(mime_type);
	const char *id = e ? WMDesktopEntryID(e) : NULL;
	char name[256];
	size_t n;

	if (id == NULL)
		return;
	n = strlen(id);
	if (n > 8 && strcmp(id + n - 8, ".desktop") == 0)
		n -= 8;
	snprintf(name, sizeof(name), "%.*s", (int)n, id);
	add_docked(name, NULL);
}

/* a program of Waymaker's: by its .desktop file when installed, else by its command */
static void add_own(const char *name)
{
	char id[256];

	snprintf(id, sizeof(id), "%s.desktop", name);
	add_docked(name, WMFindApplication(id) ? NULL : name);
}

static void load(void)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *d, *apps;
	int i;

	free(path);
	d = get(state, "Dock");
	{
		WMPropList *v = get(d, "Along");

		if (v && WMIsPLString(v))
			dock.along = atoi(WMGetFromPLString(v));
		if (v && WMIsPLString(v))
			dock.align = ALIGN_FREE;	/* dragged there before Align was kept */
		v = get(d, "Align");
		if (v && WMIsPLString(v)) {
			const char *s = WMGetFromPLString(v);

			dock.align = strcasecmp(s, "Start") == 0 ? ALIGN_START : strcasecmp(s, "Center") == 0 ? ALIGN_CENTER :
				strcasecmp(s, "End") == 0 ? ALIGN_END : ALIGN_FREE;
		}
		v = get(d, "Edge");
		dock.edge = edge_from_name(v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL, EDGE_RIGHT);
		if (dock.edge == EDGE_NONE)
			dock.edge = EDGE_RIGHT;
		v = get(d, "Collapsed");
		dock.collapsed = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
		v = get(d, "JoinedToClip");
		dock.joined = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
		v = get(d, "AllHidden");
		dock.allHidden = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
		/* the applications stuck to the Workspaces Dock */
		v = get(get(state, "Clip"), "Applications");
		for (i = 0; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++) {
			WMPropList *app = WMGetFromPLArray(v, i), *name = get(app, "Name"), *command = get(app, "Command");
			WMPropList *ws = get(app, "Workspace");
			struct tile *t;

			if (name == NULL || !WMIsPLString(name) || dock.count >= MAX_TILES)
				continue;
			t = tile_new(WMGetFromPLString(name), command && WMIsPLString(command) ?
				     WMGetFromPLString(command) : NULL, false);
			if (t == NULL)
				continue;
			t->clipped = true;
			t->workspace = ws && WMIsPLString(ws) ? atoi(WMGetFromPLString(ws)) : 0;
			t->dockapp = is_yes(get(app, "DockApp"));
			load_monitor(t, get(app, "Monitor"));
			t->autolaunch = is_yes(get(app, "AutoLaunch"));
			ws = get(app, "Position");
			t->placed = ws && WMIsPLString(ws) && sscanf(WMGetFromPLString(ws), "%d,%d", &t->cx, &t->cy) == 2;
			dock.tiles[dock.count++] = t;
		}
	}
	apps = get(d, "Applications");
	if (apps && WMIsPLArray(apps)) {
		for (i = 0; i < WMGetPropListItemCount(apps); i++) {
			WMPropList *app = WMGetFromPLArray(apps, i), *name, *command;

			if (!WMIsPLDictionary(app))
				continue;
			name = get(app, "Name");
			command = get(app, "Command");
			if (name && WMIsPLString(name)) {
				struct tile *t = add_docked(WMGetFromPLString(name), command && WMIsPLString(command) ?
							    WMGetFromPLString(command) : NULL);

				if (t) {
					t->dockapp = is_yes(get(app, "DockApp"));
					t->autolaunch = is_yes(get(app, "AutoLaunch"));
					load_monitor(t, get(app, "Monitor"));
				}
			}
		}
	} else {
		/* the first time: the preferences, the file manager, the text editor and the terminal
		 * (they come with Waymaker: docked even before they are installed), and the person's
		 * web browser */
		add_own("WPrefs");
		add_own("wmfiles");
		add_own("wmedit");
		add_own("wterm");
		add_default_for("x-scheme-handler/https");
	}
	if (state)
		WMReleasePropList(state);
}

/* --- the tiles on the screen ---------------------------------------------------- */

static int tileSize = 64;

int tile_size(void)
{
	return tileSize;
}

/* IconSize changed: every tile painted again at the new size, the places too */
void tile_size_update(void)
{
	int size = defaults_int("IconSize", 64), i;

	if (size < 24)
		size = 24;
	if (size > 256)
		size = 256;
	if (size == tileSize)
		return;
	tileSize = size;
	frame_tiles_resized();
	for (i = 0; i < dock.count; i++)
		dock.tiles[i]->painted = -1;
	clip_repaint();
	iconmgr_resize_all();
}

static struct tile *tile_of_view(struct wm_view *view);
static int tile_flags(struct tile *t)
{
	int flags = 0;

	if (t->hover)
		flags |= TILE_HOVER;
	if (t->launching)
		flags |= TILE_PRESSED;
	/*
	 * A docked application not running, as the marks of ActiveAppHighlight go:
	 * Window Maker's three dots (Dot), a long line under the icon (Line),
	 * nothing (Outline)
	 */
	if (!t->main && (t->docked || t->clipped) && !t->running) {
		const char *how = defaults_string("ActiveAppHighlight", "Dot");

		if (strcasecmp(how, "Dot") == 0)
			flags |= TILE_NOT_RUNNING;
		else if (strcasecmp(how, "Outline") != 0)
			flags |= TILE_NOT_RUNNING_LINE;
	}
	/*
	 * A running application's mark, the one ActiveAppHighlight names (Line: a
	 * line under the icon, Dot: a dot at its bottom left, Outline: a line
	 * around it): the docked ones' with DockRunningIndicator, the icon yard's
	 * always
	 */
	if (!t->main && ((t->docked || t->clipped) ? t->running && defaults_bool("DockRunningIndicator", true) : true)) {
		const char *how = defaults_string("ActiveAppHighlight", "Dot");

		flags |= strcasecmp(how, "Outline") == 0 ? TILE_RUNNING_OUTLINE :
			strcasecmp(how, "Dot") == 0 ? TILE_RUNNING_DOT : TILE_RUNNING_MARK;
	}
	/* the programs' icons, not the dockapps' nor the main tile: seen on light themes */
	if (!t->main && !t->dockapp)
		flags |= TILE_OUTLINE;
	/* the mark of the application with the focus in the theme's accent (always: Window Maker's HighlightActiveApp is not read) */
	if (!t->main && t->running) {
		struct wm_view *v;

		wl_list_for_each(v, &dock.server->views, link)
			if (v->focused && v->mapped && tile_of_view(v) == t) {
				flags |= TILE_ACTIVE;
				break;
			}
	}
	return flags;
}

static void paint(struct tile *t)
{
	int flags = tile_flags(t);
	struct wlr_buffer *buffer;

	/* a running dockapp draws its own picture on the bare tile */
	if (t->content)
		flags |= TILE_NO_ICON;
	if (t->node && t->painted == flags)
		return;
	buffer = frame_tile_buffer(t->main ? NULL : t->content ? "" : t->icon, flags);
	if (buffer == NULL)
		return;
	if (t->node == NULL) {
		t->node = wlr_scene_buffer_create(dock.server->dock, buffer);
		t->node->node.data = t;
	} else {
		wlr_scene_buffer_set_buffer(t->node, buffer);
	}
	wlr_buffer_drop(buffer);
	t->painted = flags;
}

/*
 * A dockapp's surface goes where its tile goes: same parent, just over it,
 * centered, shown when the tile is. Called after the tile's node moved.
 */
/* a dockapp's surfaces as faded as its tile */
static void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	(void)sx;
	(void)sy;
	wlr_scene_buffer_set_opacity(buffer, *(float *)data);
}

static void follow(struct tile *t)
{
	struct wlr_scene_node *n, *c;
	int off;

	if (t->content == NULL || t->node == NULL)
		return;
	n = &t->node->node;
	c = &t->content->node;
	off = (TILE_SIZE - iconmgr_content_size()) / 2;
	if (c->parent != n->parent)
		wlr_scene_node_reparent(c, n->parent);
	wlr_scene_node_place_above(c, n);
	wlr_scene_node_set_position(c, n->x + off, n->y + off);
	wlr_scene_node_set_enabled(c, n->enabled);
	wlr_scene_node_for_each_buffer(c, set_buffer_opacity, &t->node->opacity);
}

static void follow_all(void)
{
	int i;

	for (i = 0; i < dock.count; i++)
		follow(dock.tiles[i]);
}

static bool moving(struct tile *t);

static int docked_rows(void);
static bool in_yard(const struct tile *t);
static int run_count(void);
static int yard_edge(void);
static bool yard_over_windows(void);
static void yard_distance(void);

static bool vertical(void)
{
	return dock.edge == EDGE_LEFT || dock.edge == EDGE_RIGHT;
}

/* how far along its side the main tile is: at the start, centered, at the end, or where dragged */
static bool joined(void)
{
	return dock.joined && clip_enabled();
}

/*
 * More tiles than the side holds: they scroll, a tile at a time, under the
 * wheel or the touchpad (along the side: up and down at the left or the
 * right, sideways at the top or the bottom), and on their own while a tile
 * is carried toward the ones out of sight. The main tile never scrolls, nor
 * the Workspaces Dock joined to the Dock; the others go by between them. A
 * small mark at the edge of the last tile shown, toward the ones out of
 * sight, says there are more; the tiles keep their look. The icons of the
 * Workspaces Dock scroll the same way, each of its four arms on its own
 * (right, left, down, up of it: an icon is in the arm of the way it is
 * furthest from it), along the way of that arm.
 */
#define CLIP_TAIL 1000	/* dock_slot_pos: the place of the Workspaces Dock joined after the Dock's last tile */

static struct {
	int dock;	/* tiles of the Dock scrolled out at its start */
	int clip[4];	/* cells the icons of each arm of the Workspaces Dock are scrolled toward it */
	double sum;	/* the wheel's or the touchpad's motion not yet a tile */
	struct wl_event_source *timer;	/* scrolls on while a tile is carried at the end */
	int want, wantArm;	/* that way (-1, 1; 0 none): the Dock (wantArm -1) or an arm of the Workspaces Dock */
	struct wlr_scene_tree *marks[10];	/* the Dock's two, two for each arm of the Workspaces Dock */
	int markKey[10];	/* the way and the opacity each was drawn with */
	/* DockScrollMarks = Hover: the pointer over the Dock [0] or the Workspaces Dock [1], since when
	 * (ms: the marks come in, nudging toward the tiles out of sight) */
	bool over[2];
	long since[2];
	long left[2];	/* since when the pointer left it (0: over it): the marks go out */
	struct wl_event_source *animTimer;
} scroll;

static void update_marks(void);
static void carry_scroll(int x, int y);

/* the tiles that fit along the side */
static int side_cells(void)
{
	return (vertical() ? dock.area.height : dock.area.width) / TILE_SIZE;
}

/* the places shown after the main tile (the Workspaces Dock joined takes one) */
static int dock_capacity(void)
{
	int c = side_cells() - (joined() ? 1 : 0) - 1;

	return c < 0 ? 0 : c;
}

/* the tiles of the Dock after the main one, a tile carried in to it counted */
static int dock_rows_after_main(void)
{
	int n = docked_rows() - 1;

	if (dock.carried && !dock.carried->docked && !dock.carried->main && dock.roomSlot >= 1)
		n++;
	return n < 0 ? 0 : n;
}

/* how far the Dock scrolls: 0 when all fit */
static int dock_scroll_max(void)
{
	int m = dock_rows_after_main() - dock_capacity();

	return m > 0 ? m : 0;
}

static int dock_scrolled(void)
{
	int m = dock_scroll_max();

	if (scroll.dock > m)
		scroll.dock = m;
	if (scroll.dock < 0)
		scroll.dock = 0;
	return scroll.dock;
}

/* the tiles along the side, the main one counted: as many as fit when they scroll */
static int shown_rows(void)
{
	return dock_scroll_max() > 0 ? 1 + dock_capacity() : docked_rows();
}

/* the i-th tile of the Dock where it is shown (0: the main tile); false when scrolled out of sight */
static bool dock_slot_shown(int i, int *shown)
{
	int d = i;

	if (i >= 1 && i != CLIP_TAIL && dock_scroll_max() > 0)
		d = i - dock_scrolled();
	else if (i == CLIP_TAIL)
		d = shown_rows();
	if (shown)
		*shown = d;
	return i < 1 || i == CLIP_TAIL || dock_scroll_max() == 0 || (d >= 1 && d <= dock_capacity());
}

/* (joined, the Workspaces Dock comes first: the group is one tile longer, the Dock after it) */
/* where the group starts along the side, the Workspaces Dock's tile counted; and its room */
static int group_along(int *roomOut)
{
	int head = joined() ? TILE_SIZE : 0;
	int room = (vertical() ? dock.area.height : dock.area.width) - TILE_SIZE * shown_rows() - head, a;

	switch (dock.align) {
	case ALIGN_START:
		a = 0;
		break;
	case ALIGN_CENTER:
		a = room / 2;
		break;
	case ALIGN_END:
		a = room;
		break;
	default:
		a = dock.along - head > room ? room : dock.along - head;
		break;
	}
	if (roomOut)
		*roomOut = room;
	return a < 0 ? 0 : a;
}

/*
 * Joined at the far end of its side (aligned to the end, or dragged there):
 * the Workspaces Dock after the Dock's last tile, so it sits in that corner
 * (an L in the right or the bottom corners); at its head otherwise.
 */
static bool clip_at_tail(void)
{
	int room, a;

	if (!joined())
		return false;
	a = group_along(&room);
	return room > 0 && a >= room;
}

/* the slot of the Workspaces Dock joined to the Dock: before its first tile, or after its last */
static int clip_slot(void)
{
	return clip_at_tail() ? CLIP_TAIL : -1;
}

/* (joined, the Workspaces Dock at the head: the Dock one tile further) */
static int dock_along(void)
{
	return group_along(NULL) + (joined() && !clip_at_tail() ? TILE_SIZE : 0);
}

/* the place of the i-th tile of the dock (0: the main one); out: as far out as the hider has it */
static bool in_clip_now(struct tile *t);
static void dock_slot_pos(int i, bool out, int *x, int *y);

/*
 * Joined in a corner of the screen, the Workspaces Dock at the head of the
 * Dock and its icons along the other side of the corner (an L, the Dock
 * along the top and the dockapps down the left side): the side of the
 * corner the icons go along, the whole L hiding into the corner, along the
 * diagonal (one tile each way puts both arms out). EDGE_NONE otherwise.
 */
static int diag_edge(void)
{
	int hx, hy, i, other;

	if (!joined())
		return EDGE_NONE;
	dock_slot_pos(clip_slot(), false, &hx, &hy);	/* the Workspaces Dock, at the head or the tail */
	if (dock.edge == EDGE_TOP || dock.edge == EDGE_BOTTOM) {
		if (hx == dock.area.x)
			other = EDGE_LEFT;
		else if (hx + TILE_SIZE == dock.area.x + dock.area.width)
			other = EDGE_RIGHT;
		else
			return EDGE_NONE;
	} else {
		if (hy == dock.area.y)
			other = EDGE_TOP;
		else if (hy + TILE_SIZE == dock.area.y + dock.area.height)
			other = EDGE_BOTTOM;
		else
			return EDGE_NONE;
	}
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (!in_clip_now(t))
			continue;
		if ((dock.edge == EDGE_TOP && t->cy > 0) || (dock.edge == EDGE_BOTTOM && t->cy < 0) ||
		    (dock.edge == EDGE_LEFT && t->cx > 0) || (dock.edge == EDGE_RIGHT && t->cx < 0))
			return other;	/* an icon away from the Dock's side: the L */
	}
	return EDGE_NONE;
}

static void dock_slot_pos_(int i, bool out, int *x, int *y);

/* the place of the i-th tile of the dock (0: the main one); out: as far out as the hider has it,
 * along the diagonal too for an L in a corner */
static void dock_slot_pos(int i, bool out, int *x, int *y)
{
	int off = out && !dock.fade ? dock.hider.offset : 0;

	dock_slot_pos_(i, out, x, y);
	if (off && joined()) {
		switch (diag_edge()) {
		case EDGE_LEFT:
			*x -= off;
			break;
		case EDGE_RIGHT:
			*x += off;
			break;
		case EDGE_TOP:
			*y -= off;
			break;
		case EDGE_BOTTOM:
			*y += off;
			break;
		default:
			break;
		}
	}
}

static void dock_slot_pos_(int i, bool out, int *x, int *y)
{
	int off = out && !dock.fade ? dock.hider.offset : 0, d;
	int along, length = vertical() ? dock.area.height : dock.area.width;
	int cells = length / TILE_SIZE;

	dock_slot_shown(i, &d);	/* scrolled: the place it is shown at */
	along = dock_along() + TILE_SIZE * d;
	/* WrapAppiconsInDock (YES): past the end of the side, on again from its start (not when
	 * the tiles scroll: they never go past it) */
	if (cells > 0 && along + TILE_SIZE > length && dock_scroll_max() == 0 &&
	    defaults_bool("WrapAppiconsInDock", true))
		along = ((along / TILE_SIZE) % cells) * TILE_SIZE;
	switch (dock.edge) {
	case EDGE_LEFT:
		*x = dock.area.x - off;
		*y = dock.area.y + along;
		break;
	case EDGE_TOP:
		*x = dock.area.x + along;
		*y = dock.area.y - off;
		break;
	case EDGE_BOTTOM:
		*x = dock.area.x + along;
		*y = dock.area.y + dock.area.height - TILE_SIZE + off;
		break;
	default:
		*x = dock.area.x + dock.area.width - TILE_SIZE + off;
		*y = dock.area.y + along;
		break;
	}
}

/* stuck to the Workspaces Dock, shown on this workspace */
static bool in_clip_now(struct tile *t)
{
	return t->clipped && t->workspace == workspace_current();
}

#define CELL(cx, cy) (((cx) + 32) * 64 + ((cy) + 32))	/* a cell of the Workspaces Dock's grid as one number */
#define CELL_X(c) ((c) / 64 - 32)
#define CELL_Y(c) ((c) % 64 - 32)
#define MAX_CELL 31	/* the grid holds -32 to 31: icons out of sight along the line scroll in */

/* an icon in that cell of workspace n's Workspaces Dock */
static struct tile *clip_tile_at_cell_on(int n, int cx, int cy, struct tile *except)
{
	int i;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t != except && t->clipped && t->workspace == n && t->placed && t->cx == cx && t->cy == cy)
			return t;
	}
	return NULL;
}

static struct tile *clip_tile_at_cell(int cx, int cy, struct tile *except)
{
	return clip_tile_at_cell_on(workspace_current(), cx, cy, except);
}

/* beside the Workspaces Dock or beside an icon stuck to it, on any of the four sides */
static bool cell_attached(int cx, int cy, struct tile *except)
{
	static const int d[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	int k;

	for (k = 0; k < 4; k++) {
		int nx = cx + d[k][0], ny = cy + d[k][1];

		if ((nx == 0 && ny == 0) || clip_tile_at_cell(nx, ny, except))
			return true;
	}
	return false;
}

/* the cell is on the screen where the Workspaces Dock is shown */
static bool cell_on_screen(int cx, int cy)
{
	int hx, hy, x, y;
	struct wlr_box area;

	/* the monitor of the Workspaces Dock, which need not be the Dock's */
	clip_monitor_area(&area);
	clip_home(&hx, &hy);
	x = hx + TILE_SIZE * cx;
	y = hy + TILE_SIZE * cy;
	return x >= area.x && y >= area.y && x + TILE_SIZE <= area.x + area.width &&
		y + TILE_SIZE <= area.y + area.height;
}

/* --- the Workspaces Dock's icons scrolled along its line ----------------------------- */

static const int armDir[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };

/* the arm of the Workspaces Dock a cell is in (0 right, 1 left, 2 down, 3 up); -1 the Workspaces Dock itself */
static int arm_of(int cx, int cy)
{
	if (cx == 0 && cy == 0)
		return -1;
	if (abs(cx) >= abs(cy))
		return cx > 0 ? 0 : 1;
	return cy > 0 ? 2 : 3;
}

/* how far out along its arm a cell is */
static int arm_distance(int arm, int cx, int cy)
{
	return cx * armDir[arm][0] + cy * armDir[arm][1];
}

static void column_box(struct wlr_box *box);

/* the cells on the screen along an arm, from the Workspaces Dock, up to the Dock's tiles */
static int arm_room(int arm)
{
	struct wlr_box column, cell, out;
	int k, hx, hy;
	bool dockShown = dock.server && !dock_disabled() && !(joined() && dock.allHidden);

	if (dockShown)
		column_box(&column);
	clip_home(&hx, &hy);
	for (k = 1; k <= MAX_CELL; k++) {
		int cx = k * armDir[arm][0], cy = k * armDir[arm][1];

		if (!cell_on_screen(cx, cy))
			break;
		cell.x = hx + TILE_SIZE * cx;
		cell.y = hy + TILE_SIZE * cy;
		cell.width = cell.height = TILE_SIZE;
		if (dockShown && !joined() && wlr_box_intersection(&out, &cell, &column))
			break;	/* under the Dock */
	}
	return k - 1;
}

/* how far the icons of an arm reach, one more while a tile is carried (a place for it at the end) */
static int arm_reach(int arm)
{
	int i, reach = 0;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t == dock.carried || !in_clip_now(t) || !t->placed || arm_of(t->cx, t->cy) != arm)
			continue;
		if (arm_distance(arm, t->cx, t->cy) > reach)
			reach = arm_distance(arm, t->cx, t->cy);
	}
	return reach + (dock.carried && reach > 0 ? 1 : 0);
}

static int arm_scroll_max(int arm)
{
	int m = arm_reach(arm) - arm_room(arm);

	return m > 0 ? m : 0;
}

static int arm_scrolled(int arm)
{
	int m = arm_scroll_max(arm);

	if (scroll.clip[arm] > m)
		scroll.clip[arm] = m;
	if (scroll.clip[arm] < 0)
		scroll.clip[arm] = 0;
	return scroll.clip[arm];
}

/* the cell of the grid where it is shown (its arm scrolled); false when out of sight */
static bool clip_view(int cx, int cy, int *vx, int *vy)
{
	int arm = arm_of(cx, cy), s, d;

	*vx = cx;
	*vy = cy;
	if (arm < 0 || arm_scroll_max(arm) == 0)
		return true;
	s = arm_scrolled(arm);
	*vx = cx - s * armDir[arm][0];
	*vy = cy - s * armDir[arm][1];
	d = arm_distance(arm, *vx, *vy);
	return d >= 1 && d <= arm_room(arm) && cell_on_screen(*vx, *vy);
}

/* the cell of the grid shown at vx, vy */
static void clip_unview(int vx, int vy, int *cx, int *cy)
{
	int arm = arm_of(vx, vy), s = arm < 0 ? 0 : arm_scrolled(arm);

	*cx = arm < 0 ? vx : vx + s * armDir[arm][0];
	*cy = arm < 0 ? vy : vy + s * armDir[arm][1];
}

/* where the tile of a cell is drawn, its arm scrolled */
static void clip_cell_shown(int cx, int cy, int *x, int *y)
{
	int vx, vy;

	clip_view(cx, cy, &vx, &vy);
	clip_cell_pos(vx, vy, x, y);
}

/* a cell for an icon that has none: the next free one in its row or column, on the side
 * of the Workspaces Dock the screen goes on (out of sight when full: they scroll) */
static void give_cell(struct tile *t)
{
	int k, arm = clip_horizontal() ? 0 : 2, cx, cy;

	if (!cell_on_screen(armDir[arm][0], armDir[arm][1]))
		arm++;	/* against the far edge: the other way */
	for (k = 1; k <= MAX_CELL; k++) {
		cx = k * armDir[arm][0];
		cy = k * armDir[arm][1];
		if (!clip_tile_at_cell(cx, cy, t)) {
			t->cx = cx;
			t->cy = cy;
			break;
		}
	}
	t->placed = true;
}

static void column_box(struct wlr_box *box);

/* a tile at x, y would cover the Dock or the Workspaces Dock (itself or one of its icons) */
static bool yard_blocked(int x, int y)
{
	struct wlr_box tile = { x, y, TILE_SIZE, TILE_SIZE }, box, out;
	int i, hx, hy;

	column_box(&box);
	if (wlr_box_intersection(&out, &tile, &box))
		return true;
	if (!clip_enabled())
		return false;
	clip_home(&hx, &hy);
	if (abs(x - hx) < TILE_SIZE && abs(y - hy) < TILE_SIZE)
		return true;
	for (i = 0; i < dock.count && !clip_collapsed(); i++) {
		struct tile *t = dock.tiles[i];

		int vx, vy;

		if (in_clip_now(t) && t->placed && clip_view(t->cx, t->cy, &vx, &vy) &&
		    abs(x - (hx + TILE_SIZE * vx)) < TILE_SIZE && abs(y - (hy + TILE_SIZE * vy)) < TILE_SIZE)
			return true;
	}
	return false;
}

/*
 * The place of the n-th appicon of the icon yard: from the corner IconPosition
 * names (Window Maker's blh, brh, tlh, trh along the bottom or the top, blv,
 * brv, tlv, trv up or down a side; lc, rc, tc, bc centered on the middle of a
 * side), one after another along that line; when
 * a dock lies along that edge, along the other edge of the corner; never on a
 * dock's line nor on its places, on the next line in when the screen ends.
 */
/*
 * The cell at x, y is on the line a dock lies along: the row of the Dock fixed
 * to the top or the bottom, its column on a side; the same for the Workspaces
 * Dock fixed to a side, with its icons along it. The yard never shares it.
 */
static bool on_dock_line(int x, int y)
{
	struct wlr_box box;
	int hx, hy;

	column_box(&box);
	(void)hx;
	(void)hy;
	/* the Workspaces Dock's line is shared: only its cells are left out (yard_blocked) */
	return (dock.edge == EDGE_LEFT || dock.edge == EDGE_RIGHT) ? box.x == x : box.y == y;
}

/* how the yard lies: down a side or along the top or the bottom, from which corner, centred or not */
static void yard_orientation(bool *vertical, bool *atRight, bool *atTop, bool *center)
{
	const char *pos = defaults_string("IconPosition", "blh");

	*vertical = strlen(pos) >= 3 && pos[2] == 'v';
	*atRight = strlen(pos) >= 2 && pos[1] == 'r';
	*atTop = pos[0] == 't';
	*center = strlen(pos) >= 2 && pos[1] == 'c';
	if (*center) {
		/* the middle of a side: lc, rc down the left or the right side, tc, bc along the top
		 * or the bottom, the icons centered on it */
		*vertical = pos[0] == 'l' || pos[0] == 'r';
		*atRight = pos[0] == 'r';
		*atTop = pos[0] != 'b';
	} else {
		/* the edge of the corner it goes along taken by a dock: along the other edge of the corner */
		int cx = *atRight ? dock.area.x + dock.area.width - TILE_SIZE : dock.area.x;
		int cy = *atTop ? dock.area.y : dock.area.y + dock.area.height - TILE_SIZE;
		struct wlr_box box;

		column_box(&box);
		if (*vertical ? (dock.edge == EDGE_LEFT || dock.edge == EDGE_RIGHT) && box.x == cx :
		    (dock.edge == EDGE_TOP || dock.edge == EDGE_BOTTOM) && box.y == cy)
			*vertical = !*vertical;
	}
}

/* the side of the screen the yard lies along: where it hides */
static int yard_edge(void)
{
	bool vertical, atRight, atTop, center;

	yard_orientation(&vertical, &atRight, &atTop, &center);
	if (vertical)
		return atRight ? EDGE_RIGHT : EDGE_LEFT;
	return atTop ? EDGE_TOP : EDGE_BOTTOM;
}

static void yard_slot(int n, int *x, int *y)
{
	bool vertical, atRight, atTop, center;
	int perLine, lines, k, free = -1, start = 0, total = 0, i;

	yard_orientation(&vertical, &atRight, &atTop, &center);
	if (center)
		for (i = 0; i < dock.count; i++)
			if (!dock.tiles[i]->main && !dock.tiles[i]->docked && !dock.tiles[i]->clipped)
				total++;
	perLine = (vertical ? dock.area.height : dock.area.width) / TILE_SIZE;
	lines = (vertical ? dock.area.width : dock.area.height) / TILE_SIZE;

	if (perLine < 1)
		perLine = 1;
	if (center && total < perLine)
		start = (perLine - total) / 2;
	for (k = 0; k < perLine * (lines > 0 ? lines : 1); k++) {
		int along = (start + k) % perLine, line = (start + k) / perLine;
		int ax = vertical ? line : along, ay = vertical ? along : line;	/* cells from the corner */

		*x = atRight ? dock.area.x + dock.area.width - TILE_SIZE * (ax + 1) : dock.area.x + TILE_SIZE * ax;
		*y = atTop ? dock.area.y + TILE_SIZE * ay : dock.area.y + dock.area.height - TILE_SIZE * (ay + 1);
		if (on_dock_line(*x, *y))
			continue;	/* a dock lies along it */
		if (yard_blocked(*x, *y))
			continue;
		if (++free == n)
			return;
	}
	/* more icons than room: on the corner */
	*x = atRight ? dock.area.x + dock.area.width - TILE_SIZE : dock.area.x;
	*y = atTop ? dock.area.y : dock.area.y + dock.area.height - TILE_SIZE;
}

/*
 * The place of a tile: the Dock's down its side from where it was dragged
 * to, the Workspaces Dock's under it, the appicons of the icon yard where
 * IconPosition says (Window Maker's blh, brh, tlh, trh, and the vertical
 * blv, brv, tlv, trv) beside the Dock's column.
 */
/* pushed one cell out of the way of the tile carried to the Workspaces Dock */
static bool pushed(struct tile *t)
{
	int cx, cy, k;
	struct tile *o;

	if (dock.pushCell < 0 || (dock.pushDx == 0 && dock.pushDy == 0) || !in_clip_now(t))
		return false;
	cx = CELL_X(dock.pushCell);
	cy = CELL_Y(dock.pushCell);
	for (k = 0; k <= MAX_CELL * 2 && (o = clip_tile_at_cell(cx, cy, dock.carried)) != NULL; k++) {
		if (o == t)
			return true;
		cx += dock.pushDx;
		cy += dock.pushDy;
	}
	return false;
}

/* where a tile goes; false when it is scrolled out of sight */
static bool layout_place(struct tile *t, int *x, int *y)
{
	int i, docked = 0, yard = 0;

	for (i = 0; i < dock.count && dock.tiles[i] != t; i++)
		if (dock.tiles[i] == dock.carried && t != dock.carried)
			continue;	/* carried away: its place closes */
		else if (dock.tiles[i]->docked || dock.tiles[i]->main)
			docked++;
		else if (!dock.tiles[i]->clipped)
			yard++;
	if (t->docked || t->main) {
		/* after the place opened for the tile carried over the Dock: one further */
		if (dock.carried && t != dock.carried && dock.roomSlot >= 1 && docked >= dock.roomSlot)
			docked++;
		dock_slot_pos(docked, true, x, y);
		return t == dock.carried || dock_slot_shown(docked, NULL);
	} else if (t->clipped) {
		int cx = t->cx, cy = t->cy, vx, vy;
		bool inView;

		if (pushed(t)) {
			cx += dock.pushDx;
			cy += dock.pushDy;
		}
		inView = clip_view(cx, cy, &vx, &vy);
		clip_cell_pos(vx, vy, x, y);
		return t == dock.carried || inView;
	} else {
		/* the icon yard: where IconPosition says, out to its side as far as its hider has it */
		int off = dock.yardFade ? 0 : dock.runHider.offset;

		yard_slot(yard, x, y);
		switch (yard_edge()) {
		case EDGE_LEFT:
			*x -= off;
			break;
		case EDGE_RIGHT:
			*x += off;
			break;
		case EDGE_TOP:
			*y -= off;
			break;
		default:
			*y += off;
			break;
		}
	}
	return true;
}

/*
 * The line through the Workspaces Dock (its row and its column) without
 * holes: the icons on each side of it moved up against it, in their order,
 * when one leaves or goes elsewhere. Not while a tile is carried (the place
 * it would take opens). True when one moved.
 */
static bool compact_clip_line(void)
{
	static const int dirs[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	bool moved = false;
	int d, step;

	if (dock.carried || dock_dragging())
		return false;
	for (d = 0; d < 4; d++) {
		int want = 1;

		for (step = 1; step <= MAX_CELL; step++) {
			struct tile *t = clip_tile_at_cell(dirs[d][0] * step, dirs[d][1] * step, NULL);

			if (t == NULL)
				continue;
			if (step != want) {
				t->cx = dirs[d][0] * want;
				t->cy = dirs[d][1] * want;
				moved = true;
			}
			want++;
		}
	}
	return moved;
}

/* how much of a dock that fades in place shows (1: all, 0: gone) */
static float faded(const struct hider *h, bool fade)
{
	float o;

	if (!fade || h->distance <= 0)
		return 1.0f;
	o = 1.0f - (float)h->offset / (float)h->distance;
	return o < 0.0f ? 0.0f : o > 1.0f ? 1.0f : o;	/* wlroots asserts 0 to 1 */
}

static void check_reserved(void);

/*
 * A tile where it goes, as faded as its dock, on its level (its picture as
 * painted). True when it glides to a place made for the tile carried.
 */
static bool place_tile(struct tile *t, bool clipShown)
{
	bool glide = false;
	int x, y;
	bool shown = (t->main && !dock_disabled() && !(joined() && dock.allHidden)) ||
		(t->docked && !dock_disabled() && !dock.collapsed && !(joined() && dock.allHidden)) ||
		(in_clip_now(t) && clipShown) ||
		(!t->docked && !t->clipped);

	if (!layout_place(t, &x, &y))
		shown = false;	/* scrolled out of sight */
	if (t->node == NULL)
		return false;
	wlr_scene_node_set_enabled(&t->node->node, shown || moving(t));
	if (!shown || moving(t))
		return false;	/* hidden, carried by the pointer, or sliding: placed meanwhile */
	/* the docks' tiles on their level; appicons of the yard over the windows unless
	 * lowered (Auto Raise & Lower) */
	if (t->docked || t->main) {
		float o = faded(&dock.hider, dock.fade);

		wlr_scene_node_reparent(&t->node->node, hider_lowered(&dock.hider) ? dock.server->icons :
					dock.server->dock);
		wlr_scene_buffer_set_opacity(t->node, o);
		wlr_scene_node_set_enabled(&t->node->node, o > 0.0f);
	}
	else if (t->clipped) {
		wlr_scene_node_reparent(&t->node->node, clip_lowered() ? dock.server->icons : dock.server->dock);
		/* a free Workspaces Dock fades: its icons with it */
		wlr_scene_buffer_set_opacity(t->node, clip_opacity());
		wlr_scene_node_set_enabled(&t->node->node, clip_opacity() > 0.0f);
	}
	else {
		float o = faded(&dock.runHider, dock.yardFade);

		wlr_scene_node_reparent(&t->node->node, yard_over_windows() ?
					dock.server->dock : dock.server->icons);
		wlr_scene_buffer_set_opacity(t->node, o);
		wlr_scene_node_set_enabled(&t->node->node, o > 0.0f);
	}
	if (dock.carried && (t->docked || t->main || t->clipped) && !defaults_bool("DisableAnimations", false)) {
		/* while a tile is carried, the others glide to the places they make for it */
		int nx = t->node->node.x, ny = t->node->node.y, dx = x - nx, dy = y - ny;

		if (dx || dy) {
			nx += dx * 2 / 5 ? dx * 2 / 5 : dx;
			ny += dy * 2 / 5 ? dy * 2 / 5 : dy;
			glide = true;
		}
		wlr_scene_node_set_position(&t->node->node, nx, ny);
	} else {
		wlr_scene_node_set_position(&t->node->node, x + t->bounceDx, y + t->bounceDy);
	}
	return glide;
}

static void layout(void)
{
	int i;
	bool gliding = false;
	bool clipShown = clip_enabled() && !clip_collapsed();

	if (dock.server) {
		/* a side against another monitor: sliding out it would show there; it fades instead */
		int diag = diag_edge();

		dock.fade = edge_shared(dock.server, &dock.area, dock.edge) ||
			(diag != EDGE_NONE && edge_shared(dock.server, &dock.area, diag));
		dock.yardFade = edge_shared(dock.server, &dock.area, yard_edge());
	}

	yard_distance();	/* the icon yard hides as far as it is deep */
	if (joined()) {
		/* the Workspaces Dock at the head of the Dock, hidden as far out as the Dock */
		int hx, hy, ox, oy;

		dock_slot_pos(clip_slot(), false, &hx, &hy);
		dock_slot_pos(clip_slot(), true, &ox, &oy);
		clip_join(true, dock.edge, hx, hy, ox - hx, oy - hy, &dock.area, faded(&dock.hider, dock.fade));
	}

	{
		/* the cells the icons of this workspace take: the Workspaces Dock's place */
		int x0 = 0, y0 = 0, x1 = 0, y1 = 0;

		if (compact_clip_line())
			save();	/* their new cells kept */
		for (i = 0; i < dock.count; i++) {
			struct tile *t = dock.tiles[i];

			if (!in_clip_now(t))
				continue;
			int vx, vy;

			if (!t->placed)
				give_cell(t);
			if (!clip_view(t->cx, t->cy, &vx, &vy))
				continue;	/* scrolled out of sight */
			x0 = vx < x0 ? vx : x0;
			y0 = vy < y0 ? vy : y0;
			x1 = vx > x1 ? vx : x1;
			y1 = vy > y1 ? vy : y1;
		}
		clip_set_extent(x0, y0, x1, y1);
		if (joined()) {
			/*
			 * Joined, the Workspaces Dock hides with the Dock, as far: as far as
			 * its icons reach away from the side, or they would stay on the screen
			 * (a column of dockapps under it at the top)
			 */
			int depth = dock.edge == EDGE_TOP ? y1 : dock.edge == EDGE_BOTTOM ? -y0 :
				dock.edge == EDGE_LEFT ? x1 : -x0;
			int d = TILE_SIZE * (1 + (depth > 0 ? depth : 0));

			if (diag_edge() != EDGE_NONE)
				d = TILE_SIZE;	/* an L in a corner: along the diagonal, a tile puts both arms out */

			if (d != dock.hider.distance)
				hider_set_distance(&dock.hider, d);
		} else if (dock.hider.distance != TILE_SIZE) {
			hider_set_distance(&dock.hider, TILE_SIZE);
		}
	}
	for (i = 0; i < dock.count; i++) {
		/* carried, the tiles only move: their look (which application has the focus, looked
		 * up among the installed ones) is kept until it is put down */
		if (!(dock.taking && dock.takeMoved))
			paint(dock.tiles[i]);
		if (place_tile(dock.tiles[i], clipShown))
			gliding = true;
	}
	follow_all();
	update_marks();
	if (gliding && dock.glideTimer)
		wl_event_source_timer_update(dock.glideTimer, 16);
	check_reserved();	/* the Workspaces Dock's place grew or moved: the windows make room */
}

/*
 * A frame of a dock sliding in or out (the Dock, the icon yard, the
 * Workspaces Dock): its tiles only moved and faded, nothing painted or
 * measured again; at the end of the slide, layout.
 */
void dock_place_tiles(void)
{
	bool clipShown = clip_enabled() && !clip_collapsed();
	int i;

	if (dock.server == NULL)
		return;
	if (joined()) {
		int hx, hy, ox, oy;

		dock_slot_pos(clip_slot(), false, &hx, &hy);
		dock_slot_pos(clip_slot(), true, &ox, &oy);
		clip_join_move(ox - hx, oy - hy, faded(&dock.hider, dock.fade));
	}
	for (i = 0; i < dock.count; i++)
		place_tile(dock.tiles[i], clipShown);
	follow_all();
	update_marks();
}

static int glide(void *data)
{
	(void)data;
	layout();
	return 0;
}

/* the windows changed: what runs, the icon yard */
void dock_refresh(struct wm_server *server)
{
	struct wm_view *view;
	bool seen[MAX_TILES] = { false };
	int i;

	if (dock.server == NULL)
		return;
	wl_list_for_each(view, &server->views, link) {
		char *app = app_of_view(view);
		bool found = false;

		if (app == NULL)
			continue;
		for (i = 0; i < dock.count; i++)
			if (tile_matches(dock.tiles[i], view, app)) {
				seen[i] = found = true;
				break;
			}
		if (!found && dock.count < MAX_TILES) {
			/* a running application outside the dock: an appicon in the yard */
			struct tile *t = tile_new(app, NULL, false);

			if (t) {
				seen[dock.count] = true;
				dock.tiles[dock.count++] = t;
			}
		}
		free(app);
	}
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		t->running = t->dockapp ? t->client != NULL : seen[i];
		if (t->running)
			t->launching = false;	/* its window (or its icon) is there */
	}
	/* appicons of applications no longer running go away */
	for (i = 0; i < dock.count;) {
		struct tile *t = dock.tiles[i];

		if (!t->docked && !t->clipped && !t->main && !t->running) {
			tile_free(t);
			memmove(&dock.tiles[i], &dock.tiles[i + 1], (size_t)(dock.count - i - 1) * sizeof(dock.tiles[0]));
			dock.count--;
			continue;
		}
		i++;
	}
	layout();
	reopen_windows_changed();
}

static int launch_timeout(void *data)
{
	int i;

	(void)data;
	for (i = 0; i < dock.count; i++)
		dock.tiles[i]->launching = false;
	layout();
	return 0;
}

/* the monitor DockMonitor names, or the one it is on (All, Every), else the first one */
static const char *wanted_monitor(void)
{
	return monitor_all("DockMonitor") || dock_every() ? dock.monitor : defaults_string("DockMonitor", "");
}

/* onto a monitor (by its connector): the windows maximized there make room */
static void dock_go_to(const char *name)
{
	struct wlr_box box;

	if (dock.server == NULL || !monitor_box(dock.server, name, &box, dock.monitor, sizeof(dock.monitor)))
		return;
	if (memcmp(&box, &dock.area, sizeof(box)) == 0)
		return;
	dock.area = box;
	layout();
	view_arrange_maximized(dock.server);
}

/* dragged onto another monitor: DockMonitor names it (All: it just stays where it was put) */
static void remember_monitor(void)
{
	struct wlr_box box;
	char now[64];
	char id[256];

	if (monitor_all("DockMonitor") || dock_every())
		return;
	if (monitor_box(dock.server, defaults_string("DockMonitor", ""), &box, now, sizeof(now)) &&
	    strcmp(now, dock.monitor) == 0)
		return;
	monitor_identity(dock.server, dock.monitor, id, sizeof(id));
	defaults_set("DockMonitor", id);
}

/* the output the dock goes on (DockMonitor), for the layout and the usable area */
void dock_output_changed(struct wm_server *server)
{
	if (dock.server == NULL || wl_list_empty(&server->outputs))
		return;
	if (monitor_box(server, wanted_monitor(), &dock.area, dock.monitor, sizeof(dock.monitor)))
		layout();
}

/* DockMonitor = All: the pointer rested at the dock's side on another monitor: it goes there */
static int move_now(void *data)
{
	(void)data;
	if (dock.moveTo[0]) {
		dock_go_to(dock.moveTo);
		dock.moveTo[0] = 0;
		hider_show(&dock.hider);
	}
	return 0;
}

static void column_box(struct wlr_box *box);

static void follow_pointer(double lx, double ly)
{
	struct wlr_box o, col;
	const char *name;
	bool want = false;

	if (!monitor_all("DockMonitor"))
		return;
	name = monitor_at(dock.server, lx, ly, &o);
	if (name && strcmp(name, dock.monitor) != 0) {
		/* along the same stretch of that monitor's side as here */
		int from, to;

		column_box(&col);
		if (vertical()) {
			from = col.y - dock.area.y + o.y;
			to = from + col.height;
		} else {
			from = col.x - dock.area.x + o.x;
			to = from + col.width;
		}
		want = edge_touched(&o, dock.edge, lx, ly, from, to);
	}
	if (want && strcmp(dock.moveTo, name) != 0) {
		int rest = defaults_int("DockRevealDelay", 400);

		snprintf(dock.moveTo, sizeof(dock.moveTo), "%s", name);
		wl_event_source_timer_update(dock.moveTimer, rest > 0 ? rest : 1);
	} else if (!want && dock.moveTo[0]) {
		dock.moveTo[0] = 0;
		wl_event_source_timer_update(dock.moveTimer, 0);
	}
}

static void dock_area_cut(struct wlr_box *box, int workspace);

/* an output's area without the dock's column and the panels' exclusive zones
 * (maximized and placed windows) */
void dock_usable_area(struct wm_server *server, struct wlr_box *box)
{
	dock_usable_area_on(server, box, workspace_current());
}

void dock_usable_area_on(struct wm_server *server, struct wlr_box *box, int workspace)
{
	dock_area_cut(box, workspace);
	layer_usable_area(server, box);	/* layer.c */
	/* WorkspaceBorder (None; LeftRight, TopBottom, AllDirections), WorkspaceBorderSize (0): a strip
	 * kept free along those sides of the screen (Window Maker's updateUsableArea) */
	{
		const char *where = defaults_string("WorkspaceBorder", "None");
		int n = defaults_int("WorkspaceBorderSize", 0);
		bool lr = strcasecmp(where, "LeftRight") == 0 || strcasecmp(where, "AllDirections") == 0;
		bool tb = strcasecmp(where, "TopBottom") == 0 || strcasecmp(where, "AllDirections") == 0;

		if (n > 0 && n < 100) {
			if (lr && box->width > 4 * n) {
				box->x += n;
				box->width -= 2 * n;
			}
			if (tb && box->height > 4 * n) {
				box->y += n;
				box->height -= 2 * n;
			}
		}
	}
}

static bool same_box(const struct wlr_box *a, const struct wlr_box *b)
{
	return a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height;
}

/* DockMonitor = Every: box is a whole monitor, which shows the Dock or its copy */
static bool shows_dock_copy(const struct wlr_box *box)
{
	struct wm_output *o;

	if (!dock_every())
		return false;
	wl_list_for_each(o, &dock.server->outputs, link) {
		struct wlr_box b;

		if (!o->wlr_output->enabled)
			continue;
		wlr_output_layout_get_box(dock.server->output_layout, o->wlr_output, &b);
		if (same_box(box, &b))
			return true;
	}
	return false;
}

/*
 * How deep the Workspaces Dock of workspace n (its icons, its behavior)
 * keeps free from each side of its output (EDGE_LEFT..EDGE_BOTTOM), when
 * its place is kept free of windows (clip_keeps_place_on): a strip one tile
 * deep along each side it is against, both sides in a corner. Always on Top,
 * with or without icons stuck to it: the place to put them stays free. Auto
 * Raise & Lower, or joined at the head of the Dock, only where icons make a
 * line with it along that side (a row along the top, a column down the
 * left); those that go from it into the screen keep nothing free.
 */
static void clip_insets(int n, int ins[4])
{
	struct wlr_box a;
	int hx, hy, px, py, e;
	bool always;

	memset(ins, 0, 4 * sizeof(int));
	if (!clip_keeps_place_on(n))
		return;
	always = !joined() && clip_workspace_behavior(n) == DOCK_ON_TOP;
	if (clip_collapsed() && !always)
		return;
	if (joined() && !(dock.hider.behavior == DOCK_ON_TOP || dock.hider.behavior == DOCK_AUTO_RAISE))
		return;	/* joined: hidden with the Dock */
	clip_monitor_area(&a);
	clip_home(&hx, &hy);
	px = hx - a.x;
	py = hy - a.y;
	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		bool along = e == EDGE_TOP || e == EDGE_BOTTOM;	/* the line goes in x */
		bool at = e == EDGE_LEFT ? px <= 0 : e == EDGE_RIGHT ? px + TILE_SIZE >= a.width :
			e == EDGE_TOP ? py <= 0 : py + TILE_SIZE >= a.height;

		if (!at)
			continue;
		/* a neighbour on its line along that side: the line goes on from there */
		if (always || clip_tile_at_cell_on(n, along ? 1 : 0, along ? 0 : 1, NULL) ||
		    clip_tile_at_cell_on(n, along ? -1 : 0, along ? 0 : -1, NULL))
			ins[e] = TILE_SIZE;
	}
}

static int yard_depth(void);

static void dock_area_cut(struct wlr_box *box, int workspace)
{
	int ins[4] = { 0, 0, 0, 0 }, clip[4];
	struct wlr_box a;
	bool onDock;
	int e;

	if (dock.server == NULL)
		return;
	onDock = same_box(box, &dock.area);
	if (defaults_bool("NoWindowOverDock", true)) {
		/* NoWindowOverDock: the dock's column stays free (our default; Window Maker's is NO);
		 * a dock that hides leaves it to the windows */
		/* (DockMonitor = Every: on every monitor, the Dock or its copy) */
		if ((onDock || shows_dock_copy(box)) && !dock_disabled() &&
		    (dock.hider.behavior == DOCK_ON_TOP || dock.hider.behavior == DOCK_AUTO_RAISE))
			ins[dock.edge] = TILE_SIZE;
		/* the Workspaces Dock fixed to a side, with the icons stuck to it, too */
		clip_monitor_area(&a);
		if (same_box(box, &a)) {
			clip_insets(workspace, clip);
			for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++)
				if (clip[e] > ins[e])
					ins[e] = clip[e];
		}
	}
	/* the icon yard Always on Top (or NoWindowOverIcons): its lines along its side too */
	if (onDock) {
		int d = yard_depth();

		e = yard_edge();
		if (d > ins[e])
			ins[e] = d;
	}
	box->x += ins[EDGE_LEFT];
	box->y += ins[EDGE_TOP];
	box->width -= ins[EDGE_LEFT] + ins[EDGE_RIGHT];
	box->height -= ins[EDGE_TOP] + ins[EDGE_BOTTOM];
}

/*
 * The place the docks keep free changed: the maximized and tiled windows make
 * room. Each workspace's Workspaces Dock keeps its own (its icons, its
 * behavior), its windows fill what it leaves: showing another workspace
 * changes none of them, only the windows on every workspace follow the one
 * shown.
 */
static void check_reserved(void)
{
	static int last[MAX_WORKSPACES][4], lastCount = -1, lastCurrent[4] = { -1, -1, -1, -1 }, lastYard = -1;
	static struct wlr_box lastArea;
	int ins[MAX_WORKSPACES][4], current[4], yard, n = workspace_count(), i;
	struct wlr_box a;

	if (dock.server == NULL || (dock.taking && dock.takeMoved))
		return;	/* carried: each move would resize the maximized windows; done when put down */
	if (n > MAX_WORKSPACES)
		n = MAX_WORKSPACES;
	for (i = 0; i < n; i++)
		clip_insets(i, ins[i]);
	clip_insets(workspace_current(), current);
	clip_monitor_area(&a);
	yard = yard_depth() * 4 + yard_edge();
	if (n != lastCount || memcmp(ins, last, n * sizeof(ins[0])) != 0 || !same_box(&a, &lastArea) ||
	    yard != lastYard) {
		view_arrange_maximized(dock.server);
	} else if (memcmp(current, lastCurrent, sizeof(current)) != 0) {
		view_arrange_omnipresent(dock.server);
	}
	memcpy(last, ins, n * sizeof(ins[0]));
	memcpy(lastCurrent, current, sizeof(current));
	lastCount = n;
	lastArea = a;
	lastYard = yard;
}

/* --- how the docks show: on top, raised under the pointer, hidden, dodging windows, floating ------- */

static const struct choice {
	const char *key, *value, *title;
} choices[3][5] = {
	{ { "DockBehavior", "OnTop", N_("Always on Top") }, { "DockBehavior", "AutoRaiseLower", N_("Auto Raise & Lower") },
	  { "DockBehavior", "AutoHide", N_("Auto Hide") }, { "DockBehavior", "DodgeWindows", N_("Hide When Covered") },
	  { "DockBehavior", "FloatOnTop", N_("Float on Top") } },
	{ { "ClipBehavior", "OnTop", N_("Always on Top") }, { "ClipBehavior", "AutoRaiseLower", N_("Auto Raise & Lower") },
	  { "ClipBehavior", "AutoHide", N_("Auto Hide") }, { "ClipBehavior", "DodgeWindows", N_("Hide When Covered") },
	  { "ClipBehavior", "FloatOnTop", N_("Float on Top") } },
	/* the icon yard: Always on Top keeps the lines of its icons free of windows, Float on Top not */
	{ { "IconYardBehavior", "OnTop", N_("Always on Top") }, { "IconYardBehavior", "AutoRaiseLower", N_("Auto Raise & Lower") },
	  { "IconYardBehavior", "AutoHide", N_("Auto Hide") }, { "IconYardBehavior", "DodgeWindows", N_("Hide When Covered") },
	  { "IconYardBehavior", "FloatOnTop", N_("Float on Top") } },
};

static int behavior_now(int which)
{
	return which == 1 ? clip_workspace_behavior(workspace_current()) : dock_behavior(choices[which][0].key);
}

static void choose(WMWidget *self, void *data)
{
	const struct choice *c = data;

	(void)self;
	if (strcmp(c->key, "ClipBehavior") == 0)	/* the Workspaces Dock: this workspace's (ClipBehaviors) */
		clip_set_workspace_behavior(workspace_current(), dock_behavior_named(c->value, DOCK_ON_TOP));
	else
		defaults_set(c->key, c->value);
}

static void open_preferences(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	spawn("WPrefs --section Dock");
}

/* the entries of how a dock shows (the Dock's or the Workspaces Dock's), the current one
 * checked, and the preferences of the docks (one page for both) */
/* the ways a dock shows: 0 the Dock, 1 the Workspaces Dock, 2 the icon yard */
static void add_behavior(WMMenu *menu, int which)
{
	int i;

	WMSetMenuShowsIndicators(menu, True);
	for (i = 0; i < 5 && choices[which][i].title; i++) {
		dock_mark_item(WMAddMenuItem(menu, _(choices[which][i].title), choose, (void *)&choices[which][i]));
	}
}

void dock_add_behavior_items(struct W_Menu *menu, bool clip)
{
	add_behavior(menu, clip ? 1 : 0);
	WMAddMenuSeparator(menu);
	WMAddMenuItem(menu, _("Dock Preferences..."), open_preferences, NULL);
}

/*
 * The icon yard (the appicons of programs open outside the docks) is an area
 * of its own, where IconPosition says (Window Maker's bottom left at first):
 * it hides as the Dock does (DockBehavior), with a hider of its own, out to
 * the side it lies along and in when the pointer rests at the edge there.
 */
static bool in_yard(const struct tile *t)
{
	return !t->main && !t->docked && !t->clipped;
}

/* over the windows: Always on Top, Float on Top, hidden, or raised under the pointer */
static bool yard_over_windows(void)
{
	return dock.runHider.behavior != DOCK_AUTO_RAISE || !hider_lowered(&dock.runHider);
}

static int docked_rows(void)
{
	int i, n = 0;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i]->main || (dock.tiles[i]->docked && !dock.collapsed))
			n++;
	return n;
}

static int run_count(void)
{
	int i, n = 0;

	for (i = 0; i < dock.count; i++)
		if (in_yard(dock.tiles[i]) && dock.tiles[i] != dock.carried)
			n++;
	return n;
}

/* the icon yard where it is when shown: around its appicons */
static void run_box(struct wlr_box *box)
{
	int i, n = 0, x, y, x0 = 0, y0 = 0, x1 = 0, y1 = 0;

	for (i = 0; i < dock.count; i++) {
		if (!in_yard(dock.tiles[i]) || dock.tiles[i] == dock.carried)
			continue;
		yard_slot(n, &x, &y);
		if (n == 0 || x < x0)
			x0 = x;
		if (n == 0 || y < y0)
			y0 = y;
		if (n == 0 || x + TILE_SIZE > x1)
			x1 = x + TILE_SIZE;
		if (n == 0 || y + TILE_SIZE > y1)
			y1 = y + TILE_SIZE;
		n++;
	}
	box->x = x0;
	box->y = y0;
	box->width = x1 - x0;
	box->height = y1 - y0;
}

/*
 * How deep the icon yard keeps free from its side: the lines of its icons
 * when Always on Top (none while it has none), as the Dock keeps its column;
 * a line at least with NoWindowOverIcons (Window Maker's). Float on Top,
 * hidden or raised under the pointer, it keeps nothing.
 */
static int yard_depth(void)
{
	struct wlr_box box;
	int d = 0;

	if (dock.runHider.behavior == DOCK_ON_TOP && run_count() > 0) {
		run_box(&box);
		switch (yard_edge()) {
		case EDGE_LEFT:
			d = box.x + box.width - dock.area.x;
			break;
		case EDGE_RIGHT:
			d = dock.area.x + dock.area.width - box.x;
			break;
		case EDGE_TOP:
			d = box.y + box.height - dock.area.y;
			break;
		default:
			d = dock.area.y + dock.area.height - box.y;
			break;
		}
	}
	if (defaults_bool("NoWindowOverIcons", false) && d < TILE_SIZE)
		d = TILE_SIZE;
	return d < 0 ? 0 : d;
}

/* how far the yard goes to hide: its depth from its side (more lines, further) */
static void yard_distance(void)
{
	struct wlr_box box;
	int edge = yard_edge(), d;

	run_box(&box);
	switch (edge) {
	case EDGE_LEFT:
		d = box.x + box.width - dock.area.x;
		break;
	case EDGE_RIGHT:
		d = dock.area.x + dock.area.width - box.x;
		break;
	case EDGE_TOP:
		d = box.y + box.height - dock.area.y;
		break;
	default:
		d = dock.area.y + dock.area.height - box.y;
		break;
	}
	if (d < TILE_SIZE)
		d = TILE_SIZE;
	if (d != dock.runHider.distance)
		hider_set_distance(&dock.runHider, d);
}

static bool run_covered(void)
{
	struct wlr_box box;

	run_box(&box);
	return box.width > 0 && box.height > 0 && hider_window_over(dock.server, &box);
}

/* the column of the dock where it is when shown */
static void column_box(struct wlr_box *box)
{
	dock_slot_pos(0, false, &box->x, &box->y);
	box->width = vertical() ? TILE_SIZE : TILE_SIZE * shown_rows();
	box->height = vertical() ? TILE_SIZE * shown_rows() : TILE_SIZE;
}

static bool in_column(double lx, double ly)
{
	struct wlr_box box;

	column_box(&box);
	return lx >= box.x && lx < box.x + box.width && ly >= box.y && ly < box.y + box.height;
}

/* held: being moved, or one of its tiles dragged */
bool dock_held(void)
{
	return dock_dragging() || dock.taking;
}

/* its main tile pressed: carried by the pointer, maybe */
bool dock_carried(void)
{
	return dock.taking;
}

static bool dock_busy(void)
{
	return (dock.menu && WMIsMenuVisible(dock.menu)) || dock_held() || clip_held();
}

static bool dock_covered(void)
{
	struct wlr_box box;
	int i, hx, hy;

	column_box(&box);
	if (hider_window_over(dock.server, &box))
		return true;
	if (!joined())
		return false;
	/* joined: a window over the Workspaces Dock or its icons covers them all */
	clip_home(&hx, &hy);
	box.x = hx;
	box.y = hy;
	box.width = box.height = TILE_SIZE;
	if (hider_window_over(dock.server, &box))
		return true;
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (!in_clip_now(t))
			continue;
		box.x = hx + TILE_SIZE * t->cx;
		box.y = hy + TILE_SIZE * t->cy;
		if (hider_window_over(dock.server, &box))
			return true;
	}
	return false;
}

/* the pointer where the Dock waits hidden: at its side, along its stretch */
static bool at_edge(double lx, double ly)
{
	struct wlr_box box;
	bool atEdge;

	column_box(&box);
	atEdge = vertical() ? edge_touched(&dock.area, dock.edge, lx, ly, box.y, box.y + box.height) :
		edge_touched(&dock.area, dock.edge, lx, ly, box.x, box.x + box.width);
	{
		/* an L in a corner: the other side of the corner too, along the Workspaces Dock's icons */
		int diag = diag_edge();

		if (diag != EDGE_NONE && !atEdge) {
			int hx, hy, i, lo = 0, hi = 0;

			clip_home(&hx, &hy);
			for (i = 0; i < dock.count; i++) {
				struct tile *o = dock.tiles[i];
				int c;

				if (!in_clip_now(o))
					continue;
				c = diag == EDGE_LEFT || diag == EDGE_RIGHT ? o->cy : o->cx;
				lo = c < lo ? c : lo;
				hi = c > hi ? c : hi;
			}
			atEdge = diag == EDGE_LEFT || diag == EDGE_RIGHT ?
				edge_touched(&dock.area, diag, lx, ly, hy + TILE_SIZE * lo, hy + TILE_SIZE * (hi + 1)) :
				edge_touched(&dock.area, diag, lx, ly, hx + TILE_SIZE * lo, hx + TILE_SIZE * (hi + 1));
		}
	}
	return atEdge;
}

/* the same for the icon yard, at the side it lies along */
static bool at_yard_edge(double lx, double ly)
{
	struct wlr_box run;
	int edge = yard_edge();

	if (run_count() == 0)
		return false;
	run_box(&run);
	return edge == EDGE_LEFT || edge == EDGE_RIGHT ?
		edge_touched(&dock.area, edge, lx, ly, run.y, run.y + run.height) :
		edge_touched(&dock.area, edge, lx, ly, run.x, run.x + run.width);
}

struct hider *dock_waits_at(const char *monitor, double x, double y)
{
	if (dock.server == NULL || strcmp(monitor, dock.monitor) != 0)
		return NULL;
	if (!dock_disabled() && hider_waits(&dock.hider) && at_edge(x, y))
		return &dock.hider;
	if (hider_waits(&dock.runHider) && at_yard_edge(x, y))
		return &dock.runHider;
	return NULL;
}

static void behavior_motion(double lx, double ly, struct tile *t)
{
	bool atEdge = at_edge(lx, ly);

	follow_pointer(lx, ly);
	/* faded in place: back when the pointer rests over its place too */
	hider_motion(&dock.hider, atEdge, dock.fade && in_column(lx, ly), in_column(lx, ly), t && (t->docked || t->main),
		     dock.server->seat->pointer_state.button_count > 0);
	if (run_count() > 0) {
		/* the icon yard: at the edge of the side it lies along, over its own stretch */
		struct wlr_box run;

		run_box(&run);
		atEdge = at_yard_edge(lx, ly);
		hider_motion(&dock.runHider, atEdge, dock.yardFade && wlr_box_contains_point(&run, lx, ly), lx >= run.x && lx < run.x + run.width && ly >= run.y &&
			     ly < run.y + run.height, t && in_yard(t), dock.server->seat->pointer_state.button_count > 0);
	}
}

/* DockBehavior read again (the menu, WPrefs) */
void dock_apply_behavior(void)
{
	if (dock.server == NULL)
		return;
	dock_go_to(wanted_monitor());	/* DockMonitor changed (the menu, WPrefs) */
	if (hider_set_behavior(&dock.hider, dock_behavior("DockBehavior")))
		view_arrange_maximized(dock.server);	/* maximized windows: the column theirs, or not */
	if (hider_set_behavior(&dock.runHider, dock_behavior("IconYardBehavior")))	/* the icon yard: its own */
		layout();
}

void dock_workspace_shown(void)
{
	if (dock.server == NULL)
		return;
	hider_workspace_shown(&dock.hider);
	hider_workspace_shown(&dock.runHider);
}

/* fixed to a side from the menu, at its start, its center or its end */
static void dock_set_place(int edge, int align)
{
	if (edge < EDGE_LEFT || edge > EDGE_BOTTOM)
		return;
	dock.edge = edge;
	dock.align = align;
	save();
	layout();
	view_arrange_maximized(dock.server);
}

#define MENU_CLIP_EDGE 100	/* choose_edge: a side of the Workspaces Dock's */
#define MENU_PLACE 200	/* choose_edge, choose_yard: a place along the side it is on */
#define MENU_YARD_DEFAULT 300	/* choose_yard */

static void choose_edge(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data;

	(void)self;
	/* the menu may be torn off: the Dock's other half (side or place) is the one it has now */
	if (v >= MENU_PLACE)
		dock_set_place(dock.edge, ALIGN_START + v - MENU_PLACE);
	else if (v >= MENU_CLIP_EDGE)
		clip_set_edge(v - MENU_CLIP_EDGE);	/* the Workspaces Dock's */
	else
		dock_set_place(v, dock.align == ALIGN_FREE ? ALIGN_START : dock.align);
}

/*
 * The places along the sides, organized by side, each with its three places:
 * the Dock's (Position) and the icons of the open programs' (Open Programs).
 */
static const struct {
	int edge;
	const char *side, *places[3];	/* start, center, end */
	const char *yard[3];	/* IconPosition at those places */
} sides[4] = {
	{ EDGE_LEFT, N_("Left"), { N_("Top"), N_("Center"), N_("Bottom") }, { "tlv", "lc", "blv" } },
	{ EDGE_RIGHT, N_("Right"), { N_("Top"), N_("Center"), N_("Bottom") }, { "trv", "rc", "brv" } },
	{ EDGE_TOP, N_("Top"), { N_("Left"), N_("Center"), N_("Right") }, { "tlh", "tc", "trh" } },
	{ EDGE_BOTTOM, N_("Bottom"), { N_("Left"), N_("Center"), N_("Right") }, { "blh", "bc", "brh" } },
};

static void yard_place(int *side, int *place);

static void choose_yard(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data, side, place;

	(void)self;
	yard_place(&side, &place);
	if (v == MENU_YARD_DEFAULT) {
		side = 3;
		place = 0;
	} else if (v >= MENU_PLACE) {
		place = v - MENU_PLACE;
	} else {
		/* a side alone: its place nearest the bottom left corner, the default (bottom of a side,
		 * left of the top or the bottom) */
		side = v;
		place = sides[v].edge == EDGE_LEFT || sides[v].edge == EDGE_RIGHT ? 2 : 0;
	}
	defaults_set("IconPosition", sides[side].yard[place]);
	layout();
}

/* the side and the place of IconPosition in the table above (Bottom, Left by default) */
static void yard_place(int *side, int *place)
{
	const char *now = defaults_string("IconPosition", "blh");
	int s, p;

	*side = 3;
	*place = 0;
	for (s = 0; s < 4; s++)
		for (p = 0; p < 3; p++)
			if (strncmp(now, sides[s].yard[p], 2) == 0 &&
			    (sides[s].yard[p][1] == 'c' || now[2] == sides[s].yard[p][2])) {
				*side = s;
				*place = p;
			}
}

/*
 * Open Programs ▸ Left, Right, Top, Bottom (the side), then the three places
 * of that side: Top, Center, Bottom on a side, Left, Center, Right at the
 * top or the bottom. The current ones checked.
 */
static void add_yard_items(WMMenu *menu)
{
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), _("Open Programs"));
	int side, place, s, p;

	yard_place(&side, &place);
	WMSetMenuShowsIndicators(sub, True);
	dock_mark_item(WMAddMenuItem(sub, _("Default (Bottom Left)"), choose_yard, (void *)(intptr_t)MENU_YARD_DEFAULT));
	WMAddMenuSeparator(sub);
	for (s = 0; s < 4; s++)
		dock_mark_item(WMAddMenuItem(sub, _(sides[s].side), choose_yard, (void *)(intptr_t)s));
	WMAddMenuSeparator(sub);
	for (p = 0; p < 3; p++)
		dock_mark_item(WMAddMenuItem(sub, _(sides[side].places[p]), choose_yard, (void *)(intptr_t)(MENU_PLACE + p)));
	/* and how it shows, as the docks */
	WMAddMenuSeparator(sub);
	add_behavior(sub, 2);
	WMAddMenuSubmenu(menu, _("Open Programs"), sub);
}

/*
 * Monitor ▸ Primary Monitor, All Monitors (the dock follows the pointer),
 * Every Monitor (the Dock's: on each at once), then each monitor by its
 * connector: DockMonitor or ClipMonitor (hider.c). The names of the
 * monitors when the menu was made; a choice sets the key, which places the
 * dock again.
 */
#define MAX_MENU_MONITORS 16
#define MENU_EVERY 999
static char menuMonitors[2][MAX_MENU_MONITORS][128];	/* the Dock's menu, the Workspaces Dock's */

static void choose_monitor(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data, which = v % 1000;
	const char *key = v >= 1000 ? "ClipMonitor" : "DockMonitor";

	(void)self;
	if (which == 0)
		defaults_set(key, "");
	else if (which == 1)
		defaults_set(key, "All");
	else if (which == MENU_EVERY)
		defaults_set(key, "Every");
	else if (which - 2 < MAX_MENU_MONITORS)
		defaults_set(key, menuMonitors[v >= 1000][which - 2]);
}

/* a monitor's title in the menus: what its hardware tells (make, model), its connector */
static void monitor_title(struct wlr_output *w, char *title, size_t size)
{
	char id[256];

	output_id(w, id, sizeof(id));
	if (strcmp(id, w->name) == 0)
		snprintf(title, size, "%s", w->name);
	else
		snprintf(title, size, "%.100s (%.40s)", id, w->name);
}

static void add_monitor_items(WMMenu *menu, bool clip)
{
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), _("Monitor"));
	const char *key = clip ? "ClipMonitor" : "DockMonitor", *now = defaults_string(key, "");
	int base = clip ? 1000 : 0, k = 0;
	struct wm_output *o;
	WMMenuItem *item;

	WMSetMenuShowsIndicators(sub, True);
	item = WMAddMenuItem(sub, _("Primary Monitor"), choose_monitor, (void *)(intptr_t)base);
	WMSetMenuItemState(item, *now == 0);
	item = WMAddMenuItem(sub, _("All Monitors (follows the pointer)"), choose_monitor, (void *)(intptr_t)(base + 1));
	WMSetMenuItemState(item, strcasecmp(now, "All") == 0);
	if (!clip) {
		item = WMAddMenuItem(sub, _("Every Monitor (shown on each)"), choose_monitor,
				     (void *)(intptr_t)(base + MENU_EVERY));
		WMSetMenuItemState(item, strcasecmp(now, "Every") == 0);
	}
	WMAddMenuSeparator(sub);
	wl_list_for_each_reverse(o, &dock.server->outputs, link) {
		struct wlr_output *w = o->wlr_output;
		char title[160];

		if (!w->enabled || k >= MAX_MENU_MONITORS)
			continue;
		output_id(w, menuMonitors[clip][k], sizeof(menuMonitors[clip][k]));
		monitor_title(w, title, sizeof(title));
		item = WMAddMenuItem(sub, title, choose_monitor, (void *)(intptr_t)(base + 2 + k));
		WMSetMenuItemState(item, output_named(w, now));
		k++;
	}
	WMAddMenuSubmenu(menu, _("Monitor"), sub);
}

/*
 * New Windows On ▸ where new windows open: Where the Pointer Is, Primary
 * Monitor, then each monitor. On the Dock's menu it sets NewWindowMonitor
 * for all; on an application's tile its own Monitor, with As the
 * Preferences Say first (none of its own).
 */
#define MENU_APP_MONITOR 100
static char menuWindowMonitors[MAX_MENU_MONITORS][128];

static void choose_window_monitor(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data, which = v % MENU_APP_MONITOR;
	const char *value = which == 0 ? "" : which == 1 ? "Pointer" : which == 2 ? "Primary" :
		which - 3 < MAX_MENU_MONITORS ? menuWindowMonitors[which - 3] : "";

	(void)self;
	if (v < MENU_APP_MONITOR) {
		defaults_set("NewWindowMonitor", value);
		return;
	}
	if (dock.menu_tile == NULL)
		return;
	snprintf(dock.menu_tile->monitor, sizeof(dock.menu_tile->monitor), "%s", value);
	save();	/* (the menus' marks with it) */
}

static void add_window_monitor_items(WMMenu *menu, struct tile *t)
{
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), _("New Windows On"));
	const char *now = t ? t->monitor : defaults_string("NewWindowMonitor", "Pointer");
	int base = t ? MENU_APP_MONITOR : 0, k = 0;
	struct wm_output *o;
	WMMenuItem *item;

	WMSetMenuShowsIndicators(sub, True);
	if (t) {
		item = WMAddMenuItem(sub, _("As the Preferences Say"), choose_window_monitor, (void *)(intptr_t)base);
		WMSetMenuItemState(item, *now == 0);
	}
	item = WMAddMenuItem(sub, _("Where the Pointer Is"), choose_window_monitor, (void *)(intptr_t)(base + 1));
	WMSetMenuItemState(item, strcasecmp(now, "Pointer") == 0 || (!t && *now == 0));
	item = WMAddMenuItem(sub, _("Primary Monitor"), choose_window_monitor, (void *)(intptr_t)(base + 2));
	WMSetMenuItemState(item, strcasecmp(now, "Primary") == 0);
	WMAddMenuSeparator(sub);
	wl_list_for_each_reverse(o, &dock.server->outputs, link) {
		struct wlr_output *w = o->wlr_output;
		char title[160];

		if (!w->enabled || k >= MAX_MENU_MONITORS)
			continue;
		output_id(w, menuWindowMonitors[k], sizeof(menuWindowMonitors[k]));
		monitor_title(w, title, sizeof(title));
		item = WMAddMenuItem(sub, title, choose_window_monitor, (void *)(intptr_t)(base + 3 + k));
		WMSetMenuItemState(item, output_named(w, now));
		k++;
	}
	WMAddMenuSubmenu(menu, _("New Windows On"), sub);
}

/*
 * Position ▸ the Dock's: Left, Right, Top, Bottom (the side), then the three
 * places along it: Top, Center, Bottom on a side, Left, Center, Right at the
 * top or the bottom. The Workspaces Dock's: Left, Right, Top, Bottom, Free.
 * The current ones checked.
 */
void dock_add_position_items(struct W_Menu *menu, bool clip)
{
	static const char *const titles[] = { N_("Left"), N_("Right"), N_("Top"), N_("Bottom"), N_("Free") };
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), _("Position"));
	int i, p, s = 0;

	WMSetMenuShowsIndicators(sub, True);
	if (clip) {
		for (i = EDGE_LEFT; i <= EDGE_NONE; i++) {
			dock_mark_item(WMAddMenuItem(sub, _(titles[i]), choose_edge,
						     (void *)(intptr_t)(MENU_CLIP_EDGE + i)));
		}
	} else {
		for (i = 0; i < 4; i++) {
			dock_mark_item(WMAddMenuItem(sub, _(sides[i].side), choose_edge,
						     (void *)(intptr_t)sides[i].edge));
			if (dock.edge == sides[i].edge)
				s = i;
		}
		WMAddMenuSeparator(sub);
		for (p = 0; p < 3; p++) {
			dock_mark_item(WMAddMenuItem(sub, _(sides[s].places[p]), choose_edge,
						     (void *)(intptr_t)(MENU_PLACE + p)));
		}
	}
	WMAddMenuSeparator(sub);
	add_monitor_items(sub, clip);
	WMAddMenuSubmenu(menu, _("Position"), sub);
}

/*
 * The marks of the docks' menus. A menu torn off stays on the screen while
 * what it shows changes (from it, the preferences, the pointer, another
 * workspace): each entry is told by its action and its data.
 */
static void menu_collapse(WMWidget *self, void *data);
static void menu_join(WMWidget *self, void *data);

/* the title of one of the three places along a side, the one it is on now */
static bool mark_place(WMMenuItem *item, int side, int place)
{
	const char *title = _(sides[side].places[place]);

	if (strcmp(WMGetMenuItemTitle(item), title) == 0)
		return false;
	WMSetMenuItemTitle(item, title);
	return true;
}

/* a monitor's entry against the value of its key */
static int monitor_state(const char *now, const char *id)
{
	struct wm_output *o;

	wl_list_for_each(o, &dock.server->outputs, link) {
		char name[128];

		output_id(o->wlr_output, name, sizeof(name));
		if (strcmp(name, id) == 0)
			return output_named(o->wlr_output, now);
	}
	return 0;
}

bool dock_mark_item(WMMenuItem *item)
{
	WMAction *action = WMGetMenuItemAction(item);
	void *data = WMGetMenuItemData(item);
	int v = (int)(intptr_t)data, state, side, place;
	bool changed = false;

	if (action == choose) {
		const struct choice *c = data;
		int which = (int)((c - &choices[0][0]) / 5);

		state = behavior_now(which) == (int)(c - choices[which]);
	} else if (action == choose_edge) {
		if (v >= MENU_PLACE) {
			place = v - MENU_PLACE;
			for (side = 0; side < 3 && sides[side].edge != dock.edge; side++)
				;
			changed = mark_place(item, side, place);
			state = dock.align == ALIGN_START + place;
		} else if (v >= MENU_CLIP_EDGE) {
			state = clip_edge() == v - MENU_CLIP_EDGE;
		} else {
			state = dock.edge == v;
		}
	} else if (action == choose_yard) {
		yard_place(&side, &place);
		if (v == MENU_YARD_DEFAULT) {
			state = side == 3 && place == 0;
		} else if (v >= MENU_PLACE) {
			changed = mark_place(item, side, v - MENU_PLACE);
			state = place == v - MENU_PLACE;
		} else {
			state = side == v;
		}
	} else if (action == choose_monitor) {
		bool clip = v >= 1000;
		const char *now = defaults_string(clip ? "ClipMonitor" : "DockMonitor", "");

		v %= 1000;
		state = v == 0 ? *now == 0 : v == 1 ? strcasecmp(now, "All") == 0 :
			v == MENU_EVERY ? strcasecmp(now, "Every") == 0 :
			v - 2 < MAX_MENU_MONITORS ? monitor_state(now, menuMonitors[clip][v - 2]) : 0;
	} else if (action == choose_window_monitor) {
		bool app = v >= MENU_APP_MONITOR;
		const char *now;

		if (app && dock.menu_tile == NULL)
			return false;
		now = app ? dock.menu_tile->monitor : defaults_string("NewWindowMonitor", "Pointer");
		v %= MENU_APP_MONITOR;
		state = v == 0 ? *now == 0 : v == 1 ? strcasecmp(now, "Pointer") == 0 || (!app && *now == 0) :
			v == 2 ? strcasecmp(now, "Primary") == 0 :
			v - 3 < MAX_MENU_MONITORS ? monitor_state(now, menuWindowMonitors[v - 3]) : 0;
	} else if (action == menu_collapse || action == menu_join) {
		const char *title = action == menu_collapse ? (dock.collapsed ? _("Show Icons") : _("Hide Icons")) :
			dock.joined ? _("Separate the Workspaces Dock") : _("Join the Workspaces Dock");

		if (strcmp(WMGetMenuItemTitle(item), title) == 0)
			return false;
		WMSetMenuItemTitle(item, title);
		return true;
	} else {
		return false;
	}
	if (WMGetMenuItemState(item) == state)
		return changed;
	WMSetMenuItemState(item, state);
	return true;
}

/* a menu and its submenus: those with a mark that changed shown again, their torn off copies too */
void dock_mark_menu(WMMenu *menu, bool (*mark)(WMMenuItem *item))
{
	bool changed = false;
	int i;

	for (i = 0; i < WMGetMenuItemCount(menu); i++) {
		WMMenuItem *item = WMGetMenuItemAt(menu, i);

		if (WMGetMenuItemSubmenu(item))
			dock_mark_menu(WMGetMenuItemSubmenu(item), mark);
		else if (!WMMenuItemIsSeparator(item) && mark(item))
			changed = true;
	}
	if (changed)
		WMMenuChanged(menu);
}

void dock_menus_refresh(void)
{
	if (dock.server == NULL)
		return;
	if (dock.menu)
		dock_mark_menu(dock.menu, dock_mark_item);
	clip_menu_refresh();
}

/* the hider moved it */
static void hider_changed(void)
{
	layout();
}

/* the dock's icons hidden or shown again: a double click on its main tile (as the Clip's) */
static void toggle_collapsed(void)
{
	dock.collapsed = !dock.collapsed;
	save();
	layout();
}

/*
 * The single click on the main tile, once no second one came: About in the
 * preferences. WPrefs already open is brought forward, and the WPrefs started
 * here hands it the page and ends (WPrefs keeps one window).
 */
static int main_click(void *data)
{
	struct wm_view *v;

	(void)data;
	wl_list_for_each(v, &dock.server->views, link)
		if (v->mapped && view_app_id(v) && strcmp(view_app_id(v), "WPrefs") == 0) {
			view_activate(v);
			break;
		}
	spawn("WPrefs about");
	return 0;
}

static int carry_scroll_step(void *data);
static int marks_anim_step(void *data);

void dock_init(struct wm_server *server)
{
	struct tile *main = tile_new("waymaker", NULL, true);
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);

	dock.server = server;
	dock.edge = EDGE_RIGHT;
	dock.align = ALIGN_START;
	if (main) {
		main->main = true;
		dock.tiles[dock.count++] = main;
	}
	load();
	dock.timer = wl_event_loop_add_timer(loop, launch_timeout, NULL);
	dock.clickTimer = wl_event_loop_add_timer(loop, main_click, NULL);
	dock.glideTimer = wl_event_loop_add_timer(loop, glide, NULL);
	dock.moveTimer = wl_event_loop_add_timer(loop, move_now, NULL);
	scroll.timer = wl_event_loop_add_timer(loop, carry_scroll_step, NULL);
	scroll.animTimer = wl_event_loop_add_timer(loop, marks_anim_step, NULL);
	dock.roomSlot = dock.pushCell = -1;
	hider_init(&dock.hider, server, hider_changed, dock_place_tiles, dock_busy, dock_covered);
	hider_init(&dock.runHider, server, hider_changed, dock_place_tiles, dock_busy, run_covered);
	dock_output_changed(server);
	dock_apply_behavior();
}

/* --- input -------------------------------------------------------------------------- */

/* a tile (or its dockapp's surface) has something at the point, under a window or not */
static bool tile_under(struct tile *t, double lx, double ly)
{
	double sx, sy;

	return (t->node && wlr_scene_node_at(&t->node->node, lx, ly, &sx, &sy)) ||
	       (t->content && wlr_scene_node_at(&t->content->node, lx, ly, &sx, &sy));
}

static struct tile *tile_at(double lx, double ly)
{
	double sx, sy;
	struct wlr_scene_node *node;
	int i;

	/*
	 * The tiles alone first: the pointer away from all of them (most of its
	 * moves, up to a thousand a second) costs no look at the whole scene
	 */
	for (i = 0; i < dock.count; i++)
		if (tile_under(dock.tiles[i], lx, ly))
			break;
	if (i == dock.count)
		return NULL;
	/* the whole scene: a window over an appicon of the yard takes the pointer */
	node = wlr_scene_node_at(&dock.server->scene->tree.node, lx, ly, &sx, &sy);
	if (node == NULL)
		return NULL;
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		struct wlr_scene_node *n;

		if (t->node && &t->node->node == node)
			return t;
		/* over a dockapp's surface: its tile */
		for (n = node; t->content && n; n = n->parent ? &n->parent->node : NULL)
			if (n == &t->content->node)
				return t;
	}
	return NULL;
}

/* a tile of the Dock or of the Workspaces Dock shown under the pointer (not one hidden or under a window) */
bool dock_tile_at(double lx, double ly)
{
	return dock.server && tile_at(lx, ly) != NULL;
}

/* the pointer over the dock: the tile under it lights up; true when over a tile */
/* AppIconBalloons: the application's name over its icon; HelpBalloons: what the main tile does */
static void tile_balloon(struct tile *t)
{
	struct wlr_box box = { 0, 0, TILE_SIZE, TILE_SIZE };
	const char *text = NULL;

	if (t == NULL || t->node == NULL || !wlr_scene_node_coords(&t->node->node, &box.x, &box.y)) {
		balloon_hide(NULL);
		return;
	}
	if (t->main) {
		if (defaults_bool("HelpBalloons", false))
			text = _("Waymaker: a click opens the preferences, a double click hides the docked icons");
	} else if (defaults_bool("AppIconBalloons", false)) {
		WMDesktopEntry *entry = entry_of(t);

		text = entry ? WMDesktopEntryName(entry) : t->name;
	}
	if (text)
		balloon_show(dock.server, t, text, &box);
	else
		balloon_hide(NULL);
}

bool dock_motion(struct wm_server *server, double lx, double ly)
{
	struct tile *t;

	(void)server;
	if (dock.taking) {
		/* the main tile dragged: the dock along its side, to another side near it (Window
		 * Maker's handleDockMove, on the four sides) */
		int rows = shown_rows();

		if (!dock.takeMoved && (abs((int)lx - dock.takeX) > 4 || abs((int)ly - dock.takeY) > 4) &&
		    touch_hold_drag(&dock.takeHold, (int)lx - dock.takeX, (int)ly - dock.takeY))
			dock.takeMoved = true;
		if (dock.takeMoved) {
			/* to the side nearest to the pointer, along it where the pointer is */
			const char *name = monitor_at(dock.server, lx, ly, NULL);

			if (name && strcmp(name, dock.monitor) != 0)
				dock_go_to(name);	/* onto another monitor */
			int edge = edge_nearest(&dock.area, lx, ly), room;

			dock.edge = edge;	/* the windows make room when it is put down */
			dock.align = ALIGN_FREE;	/* where it is dropped */
			dock.along = vertical() ? (int)ly - dock.takeDy - dock.area.y : (int)lx - dock.takeDx - dock.area.x;
			room = (vertical() ? dock.area.height : dock.area.width) - TILE_SIZE * rows;
			if (dock.along > room)
				dock.along = room;
			if (dock.along < 0)
				dock.along = 0;
			layout();
		}
		return true;
	}
	/* not carrying it: the tile under the pointer (the whole scene looked at when over one) */
	t = dock.server ? tile_at(lx, ly) : NULL;
	behavior_motion(lx, ly, t);
	if (t != dock.hover) {
		if (dock.hover) {
			dock.hover->hover = false;
			paint(dock.hover);
		}
		dock.hover = t;
		if (t) {
			t->hover = true;
			paint(t);
		}
		tile_balloon(t);
	}
	return t != NULL;
}

/* the windows of a tile's application, front to back */
static int windows_of(struct tile *t, struct wm_view **out, int max)
{
	struct wm_view *view;
	int n = 0;

	wl_list_for_each(view, &dock.server->views, link) {
		char *app = app_of_view(view);

		if (app && tile_matches(t, view, app) && n < max)
			out[n++] = view;
		free(app);
	}
	return n;
}

/* a click: the windows forward, or the next of them, or the application started */
static void activate(struct tile *t)
{
	struct wm_view *views[32];
	int n = windows_of(t, views, 32), i;
	struct wm_view *front;

	if (t->dockapp) {
		/* a click on a running dockapp is its own; one not running starts */
		if (t->client == NULL && !t->launching)
			launch(t);
		return;
	}
	if (n == 0) {
		/* SingleClickLaunch (YES; Window Maker's NO): else a double click starts it */
		if (!defaults_bool("SingleClickLaunch", true)) {
			static struct tile *last;
			static long lastMs;
			struct timespec ts;
			long now;

			clock_gettime(CLOCK_MONOTONIC, &ts);
			now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
			if (last != t || now - lastMs > defaults_int("DoubleClickTime", 250)) {
				last = t;
				lastMs = now;
				return;
			}
			last = NULL;
		}
		if (!t->launching)
			launch(t);
		return;
	}
	front = wl_container_of(dock.server->views.next, front, link);
	if (views[0] == front && views[0]->focused && n > 1) {
		/* already in front: the next window of the application (the one at the back) */
		struct wm_view *last = views[n - 1];

		view_activate(last);
		return;
	}
	/* every window of the application forward, the last used one on top */
	for (i = n - 1; i >= 0; i--) {
		view_activate(views[i]);
	}
}

/*
 * DockWheelCyclesWindows (NO): the wheel over the tile of a running
 * application goes through its windows, wherever they are (another
 * workspace: shown there). The windows are taken in order at the first
 * notch, the last used first, and kept in that order while the wheel goes
 * on over the same tile (WHEEL_ROUND_MS since the last notch): each notch
 * the next one down, the previous one up, around, whatever the focus and
 * the stacking do meanwhile. Only the vertical wheel counts; a notch is a
 * whole one (120 of a high resolution wheel), the fingers on a touchpad
 * a notch every WHEEL_FINGER_STEP.
 */
#define WHEEL_ROUND_MS 1500
#define WHEEL_FINGER_STEP 50.0
#define WHEEL_FINGER_PAUSE_MS 200	/* after a window changed by the fingers: their glide ends first */

static struct {
	struct tile *tile;	/* the round's */
	struct wm_view *views[32];
	int n, at;	/* the window shown now, -1: none yet */
	long last;	/* the last notch, ms */
	long pause;	/* fingers: none taken before this */
	double sum;	/* toward the next notch */
	struct tile *sumTile;	/* the tile that sum is over: another one starts it again */
	long sumAt;	/* its last part: one left there long ago is not added to a new turn */
} wheel;

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static bool wheel_has(struct wm_view *v, struct wm_view **views, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (views[i] == v)
			return true;
	return false;
}

/* a notch: the next window of the round (way 1) or the previous one (-1) */
static void wheel_step(struct tile *t, int way)
{
	struct wm_view *now[32];
	int n = windows_of(t, now, 32), i, j;
	long ms = now_ms();

	if (n == 0)
		return;
	if (wheel.tile != t || ms - wheel.last > WHEEL_ROUND_MS) {
		/* a new round: the last used first; already in front and focused, the first notch goes on from it */
		memcpy(wheel.views, now, (size_t)n * sizeof(now[0]));
		wheel.n = n;
		wheel.tile = t;
		wheel.at = now[0]->focused && view_on_screen(now[0]) ? 0 : -1;
	} else {
		/* windows gone out of the round, new ones at its end */
		for (i = j = 0; i < wheel.n; i++) {
			if (wheel_has(wheel.views[i], now, n))
				wheel.views[j++] = wheel.views[i];
			else if (i <= wheel.at)
				wheel.at--;
		}
		wheel.n = j;
		for (i = 0; i < n && wheel.n < 32; i++)
			if (!wheel_has(now[i], wheel.views, wheel.n))
				wheel.views[wheel.n++] = now[i];
	}
	wheel.last = ms;
	if (wheel.n == 0)
		return;
	if (wheel.at < 0)
		wheel.at = 0;	/* the first notch: the last used one forward */
	else if (wheel.n > 1)
		wheel.at = ((wheel.at + way) % wheel.n + wheel.n) % wheel.n;
	view_activate(wheel.views[wheel.at]);
}

/* the wheel over a tile: taken when it is a running application's and DockWheelCyclesWindows is on */
static bool wheel_windows(struct tile *t, double delta, int discrete, bool continuous, bool vertical)
{
	struct wm_view *any[1];
	long ms;

	if (t == NULL || t->dockapp || t->main || !defaults_bool("DockWheelCyclesWindows", false) ||
	    windows_of(t, any, 1) == 0)
		return false;
	if (!vertical)
		return true;	/* sideways: nothing, and no scrolling of the tiles under it either */
	ms = now_ms();
	if (wheel.sumTile != t || ms - wheel.sumAt > WHEEL_ROUND_MS) {
		wheel.sumTile = t;
		wheel.sum = 0;
		wheel.pause = 0;
	}
	wheel.sumAt = ms;
	if (continuous) {
		if (ms < wheel.pause)
			return true;
		wheel.sum += delta;
		if (wheel.sum >= WHEEL_FINGER_STEP || wheel.sum <= -WHEEL_FINGER_STEP) {
			wheel_step(t, wheel.sum > 0 ? 1 : -1);
			wheel.sum = 0;
			wheel.pause = ms + WHEEL_FINGER_PAUSE_MS;
		}
		return true;
	}
	/* a wheel: whole notches (a high resolution one sends parts of them) */
	wheel.sum += discrete != 0 ? discrete : (delta > 0 ? 120 : -120);
	while (wheel.sum >= 120) {
		wheel_step(t, 1);
		wheel.sum -= 120;
	}
	while (wheel.sum <= -120) {
		wheel_step(t, -1);
		wheel.sum += 120;
	}
	return true;
}

static void menu_launch(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (dock.menu_tile)
		launch(dock.menu_tile);
}

static void menu_keep(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (dock.menu_tile && !dock.menu_tile->docked) {
		dock.menu_tile->docked = true;
		/* docked ones go before the icon yard */
		{
			int i, j = 0;
			struct tile *ordered[MAX_TILES];

			for (i = 0; i < dock.count; i++)
				if (dock.tiles[i]->docked || dock.tiles[i]->main)
					ordered[j++] = dock.tiles[i];
			for (i = 0; i < dock.count; i++)
				if (!(dock.tiles[i]->docked || dock.tiles[i]->main))
					ordered[j++] = dock.tiles[i];
			memcpy(dock.tiles, ordered, (size_t)dock.count * sizeof(ordered[0]));
		}
		dock.menu_tile->painted = -1;
		save();
		dock_refresh(dock.server);
	}
}

static void menu_remove(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (dock.menu_tile && (dock.menu_tile->docked || dock.menu_tile->clipped)) {
		dock.menu_tile->docked = false;
		dock.menu_tile->clipped = false;
		dock.menu_tile->painted = -1;
		save();
		dock_refresh(dock.server);	/* an appicon if it runs, else gone */
	}
}

static void menu_close(WMWidget *self, void *data)
{
	struct wm_view *views[32];
	int n, i;

	(void)self;
	(void)data;
	if (dock.menu_tile == NULL)
		return;
	if (dock.menu_tile->client) {
		iconmgr_close(dock.menu_tile->client);
		return;
	}
	n = windows_of(dock.menu_tile, views, 32);
	for (i = 0; i < n; i++)
		view_close(views[i]);
}

static void menu_join(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	dock_join(!dock.joined);
}

static void menu_collapse(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	toggle_collapsed();
}

/* a dockapp of ours whose look can be chosen: by its command, or by its app_id (its domain) */
static const WMDockAppInfo *look_of(struct tile *t)
{
	const WMDockAppInfo *info = WMDockAppFind(t->command ? t->command : t->name);
	int i;

	for (i = 0; info == NULL && t->name && i < WMDockAppCount(); i++)
		if (WMDockAppAt(i)->domain && strcasecmp(WMDockAppAt(i)->domain, t->name) == 0)
			info = WMDockAppAt(i);
	return info && info->domain && info->looks ? info : NULL;
}

/* its look in WPrefs: the colors, the digits, the face (WDockLook.h) */
static void menu_look(WMWidget *self, void *data)
{
	const WMDockAppInfo *info = dock.menu_tile ? look_of(dock.menu_tile) : NULL;
	char line[160];

	(void)self;
	(void)data;
	if (info == NULL)
		return;
	snprintf(line, sizeof(line), "WPrefs dockapps %s", info->program);
	spawn(line);
}

static void open_menu(struct tile *t, int x, int y)
{
	WMScreen *scr = frame_screen();
	WMDesktopEntry *entry = entry_of(t);
	const char *title = entry && WMDesktopEntryName(entry) ? WMDesktopEntryName(entry) : t->name;

	if (dock.menu && WMIsMenuVisible(dock.menu))
		WMCloseMenu(dock.menu);
	if (dock.menu)
		WMDestroyMenu(dock.menu);
	dock.menu = NULL;
	dock.menu_tile = t;
	if (t->main) {
		/* the dock itself: how it shows, its preferences */
		dock.menu = WMCreateMenu(scr, _("Dock"));
		WMAddMenuItem(dock.menu, dock.collapsed ? _("Show Icons") : _("Hide Icons"), menu_collapse, NULL);
		dock_add_position_items(dock.menu, false);
		add_yard_items(dock.menu);
		/* where new windows open (NewWindowMonitor) */
		add_window_monitor_items(dock.menu, NULL);
		if (clip_enabled())
			WMAddMenuItem(dock.menu, dock.joined ? _("Separate the Workspaces Dock") : _("Join the Workspaces Dock"),
				      menu_join, NULL);
		WMAddMenuSeparator(dock.menu);
		dock_add_behavior_items(dock.menu, false);
		WMPopUpMenuAtPoint(dock.menu, NULL, x, y);
		embed_run();
		return;
	}
	dock.menu = WMCreateMenu(scr, title);
	if (!(t->dockapp && t->running))
		WMAddMenuItem(dock.menu, t->running ? _("Launch another") : _("Launch"), menu_launch, NULL);
	if (t->docked || t->clipped)
		WMAddMenuItem(dock.menu, _("Remove from Dock"), menu_remove, NULL);
	else
		WMAddMenuItem(dock.menu, _("Keep in Dock"), menu_keep, NULL);
	/* where its windows open: its own choice, kept with its tile */
	if ((t->docked || t->clipped) && !t->dockapp)
		add_window_monitor_items(dock.menu, t);
	if (t->dockapp && look_of(t))
		WMAddMenuItem(dock.menu, _("Appearance..."), menu_look, NULL);
	if (t->running) {
		WMAddMenuSeparator(dock.menu);
		WMAddMenuItem(dock.menu, _("Close"), menu_close, NULL);
	}
	if (t->docked || t->clipped) {
		/* how its dock shows: the Dock's, or the Workspaces Dock's */
		const char *name = t->clipped ? _("Workspaces Dock") : _("Dock");
		WMMenu *sub = WMCreateMenu(scr, name);

		dock_add_position_items(sub, t->clipped);
		dock_add_behavior_items(sub, t->clipped);
		WMAddMenuSeparator(dock.menu);
		WMAddMenuSubmenu(dock.menu, name, sub);
	} else {
		/* an appicon of the icon yard: where the yard goes, how it shows */
		WMAddMenuSeparator(dock.menu);
		add_yard_items(dock.menu);
	}
	WMPopUpMenuAtPoint(dock.menu, NULL, x, y);
	embed_run();
}

/* --- dragging tiles: into the dock, out of it (Window Maker's appicon.c) ----------- */

#define DRAG_DISTANCE 4
#define ANIMATION_MS 16

static struct {
	struct tile *tile;	/* pressed on, maybe dragged */
	bool moved;
	int startX, startY, dx, dy;	/* where it was taken */
	struct touch_hold hold;	/* pressed with a finger: held before it moves */
	struct wlr_scene_buffer *ghost;	/* where it goes in the dock */
	int slot;	/* its index among the tiles, -1: not over the dock */
	int clipSlot;	/* its cell beside the Workspaces Dock (CELL), -1: not there */
} drag = { .slot = -1, .clipSlot = -1 };

/* the tiles sliding back to their place (IconSlideSpeed: how long it takes) */
static struct {
	struct tile *tile;
	int x0, y0;
	long start;	/* when it started (now_ms) */
} slides[MAX_TILES];
static int nslides;
static struct wl_event_source *slideTimer;

/* a tile blown up (Window Maker's DoKaboom, with Superfluous): libwings moves the pieces */
static WMKaboom blast;
static struct wlr_scene_buffer *pieces[WMKABOOM_MAX_PIECES];
static struct wl_event_source *kaboomTimer;
static unsigned fxSeed = 1;

/* the tiles bouncing (wAppBounce) */
static struct wl_event_source *bounceTimer;

static bool moving(struct tile *t);

static bool animations(void)
{
	return !defaults_bool("DisableAnimations", false);
}

static int slide_step(void *data)
{
	int i, live = 0, ms = WMIconSlideDuration(defaults_string("IconSlideSpeed", "fast"));
	long now = now_ms();

	(void)data;
	for (i = 0; i < nslides; i++) {
		struct tile *t = slides[i].tile;
		int px, py, at = (int)(now - slides[i].start);

		if (t == NULL || t->node == NULL)
			continue;
		if (at >= ms) {
			slides[i].tile = NULL;
			continue;
		}
		live++;
		layout_place(t, &px, &py);
		wlr_scene_node_set_position(&t->node->node, WMIconSlideAt(slides[i].x0, px, at, ms),
					    WMIconSlideAt(slides[i].y0, py, at, ms));
		follow(t);
	}
	if (live == 0) {
		nslides = 0;
		layout();
		return 0;
	}
	wl_event_source_timer_update(slideTimer, ANIMATION_MS);
	return 0;
}

/* the tile glides from (x, y) to its place */
static void slide_from(struct tile *t, int x, int y)
{
	if (!animations() || nslides >= MAX_TILES || t->node == NULL) {
		layout();
		return;
	}
	slides[nslides].tile = t;
	slides[nslides].x0 = x;
	slides[nslides].y0 = y;
	slides[nslides].start = now_ms();
	nslides++;
	if (slideTimer == NULL)
		slideTimer = wl_event_loop_add_timer(wl_display_get_event_loop(dock.server->display), slide_step, NULL);
	layout();
	wlr_scene_node_set_position(&t->node->node, x, y);
	follow(t);
	wl_event_source_timer_update(slideTimer, ANIMATION_MS);
}

/* a piece where libwings put it: its place, its size (Zoom), its opacity (Dissolve, Fade) */
static uint32_t *twistIcon;	/* Twist: the icon's pixels, drawn turned each frame */
static int twistSize;

/* the turned icon of this frame into the piece */
static void draw_twist(int i)
{
	const WMKaboomPiece *p = &blast.pieces[i];
	uint32_t *out = calloc((size_t)p->size * (size_t)p->size, sizeof(uint32_t));
	struct wlr_buffer *b;

	if (out == NULL || twistIcon == NULL) {
		free(out);
		return;
	}
	WMKaboomDrawTwist(p, twistIcon, twistSize, (size_t)twistSize * 4, out, (size_t)p->size * 4);
	b = frame_buffer_from_pixels(out, p->size, p->size, (size_t)p->size * 4);
	free(out);
	if (b == NULL)
		return;
	wlr_scene_buffer_set_buffer(pieces[i], b);
	wlr_buffer_drop(b);
}

static void show_piece(int i)
{
	const WMKaboomPiece *p = &blast.pieces[i];

	if (blast.style == WMKaboomTwist)
		draw_twist(i);
	wlr_scene_node_set_position(&pieces[i]->node, WMKaboomPieceX(p), p->y);
	wlr_scene_buffer_set_dest_size(pieces[i], p->size, p->size);
	wlr_scene_buffer_set_opacity(pieces[i], (float)p->alpha / 255.0f);
}

static int kaboom_step(void *data)
{
	WMRect area;
	int i, live;

	(void)data;
	area.pos.x = dock.area.x;
	area.pos.y = dock.area.y;
	area.size.width = (unsigned)dock.area.width;
	area.size.height = (unsigned)dock.area.height;
	live = WMKaboomStep(&blast, area);
	for (i = 0; i < blast.count; i++) {
		if (pieces[i] == NULL)
			continue;
		if (!blast.pieces[i].alive) {
			wlr_scene_node_destroy(&pieces[i]->node);
			pieces[i] = NULL;
			continue;
		}
		show_piece(i);
	}
	if (live > 0)
		wl_event_source_timer_update(kaboomTimer, WMKABOOM_DELAY);
	return 0;
}

/* the icon flies apart in pieces from (x, y), as Window Maker removes a docked icon (UndockAnimation: how) */
static void kaboom(struct tile *t, int x, int y)
{
	struct wlr_buffer *buffer = frame_tile_buffer(t->icon, tile_flags(t) & ~(TILE_HOVER | TILE_PRESSED));
	void *data;
	uint32_t format;
	size_t stride;
	int i;

	if (buffer == NULL)
		return;
	if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
		wlr_buffer_drop(buffer);
		return;
	}
	for (i = 0; i < blast.count; i++)
		if (pieces[i]) {
			wlr_scene_node_destroy(&pieces[i]->node);
			pieces[i] = NULL;
		}
	if (fxSeed == 1)
		fxSeed = (unsigned)time(NULL);
	WMKaboomStartStyle(&blast, x, y, TILE_SIZE, WMKaboomStyleFromName(defaults_string("UndockAnimation", "Explode")),
			   &fxSeed);
	if (blast.style == WMKaboomTwist) {
		/* the icon kept: each frame draws it turned (show_piece) */
		int row;

		free(twistIcon);
		twistSize = TILE_SIZE;
		twistIcon = buffer->width >= twistSize && buffer->height >= twistSize ?
				    malloc((size_t)twistSize * (size_t)twistSize * 4) : NULL;
		for (row = 0; twistIcon && row < twistSize; row++)
			memcpy(twistIcon + (size_t)row * (size_t)twistSize, (const unsigned char *)data + (size_t)row * stride,
			       (size_t)twistSize * 4);
		pieces[0] = twistIcon ? wlr_scene_buffer_create(dock.server->overlay, NULL) : NULL;
		if (pieces[0])
			show_piece(0);
		if (pieces[0] == NULL)
			blast.count = blast.live = 0;	/* nothing to turn: over */
	}
	for (i = 0; i < blast.count && blast.style != WMKaboomTwist; i++) {
		const WMKaboomPiece *p = &blast.pieces[i];
		struct wlr_buffer *piece;

		piece = frame_buffer_from_pixels((const uint32_t *)((const unsigned char *)data + (size_t)p->srcY * stride) +
						 p->srcX, p->srcSize, p->srcSize, stride);
		if (piece == NULL)
			continue;
		pieces[i] = wlr_scene_buffer_create(dock.server->overlay, piece);
		wlr_buffer_drop(piece);
		if (pieces[i])
			show_piece(i);
	}
	wlr_buffer_end_data_ptr_access(buffer);
	wlr_buffer_drop(buffer);
	if (kaboomTimer == NULL)
		kaboomTimer = wl_event_loop_add_timer(wl_display_get_event_loop(dock.server->display), kaboom_step, NULL);
	wl_event_source_timer_update(kaboomTimer, WMKABOOM_DELAY);
}

/* a step of every bouncing tile, off its place and back */
static int bounce_step(void *data)
{
	int i, live = 0;

	(void)data;
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		int x, y;

		if (!t->bouncing)
			continue;
		if (!WMBounceStep(&t->bounce, &t->bounceDx, &t->bounceDy) || t->node == NULL) {
			t->bouncing = false;
			t->bounceDx = t->bounceDy = 0;
		} else {
			live++;
		}
		if (t->node == NULL || moving(t))
			continue;
		layout_place(t, &x, &y);
		wlr_scene_node_set_position(&t->node->node, x + t->bounceDx, y + t->bounceDy);
		follow(t);
	}
	if (live > 0)
		wl_event_source_timer_update(bounceTimer, WMBOUNCE_DELAY);
	return 0;
}

static struct tile *tile_of_view(struct wm_view *view)
{
	char *app = app_of_view(view);
	struct tile *found = NULL;
	int i;

	for (i = 0; i < dock.count && found == NULL; i++)
		if (tile_matches(dock.tiles[i], view, app))
			found = dock.tiles[i];
	free(app);
	return found;
}

bool dock_icon_box(struct wm_view *view, struct wlr_box *box)
{
	struct tile *t;
	int x, y;

	if (dock.server == NULL || (t = tile_of_view(view)) == NULL || t->node == NULL || !t->node->node.enabled)
		return false;
	if (!wlr_scene_node_coords(&t->node->node, &x, &y))
		return false;	/* a parent hidden */
	box->x = x;
	box->y = y;
	box->width = box->height = TILE_SIZE;
	return true;
}

/* an icon jumps off its edge (Window Maker's wAppBounce) */
static void bounce_tile(struct tile *t)
{
	WMRect icon, screen;
	int x, y;

	if (t == NULL || t->main || t->dockapp || t->bouncing || t->node == NULL || !animations())
		return;
	/* RaiseAppIconsWhenBouncing (NO): a Dock under the windows comes over them meanwhile */
	if (t->docked && defaults_bool("RaiseAppIconsWhenBouncing", false) && hider_lowered(&dock.hider))
		hider_show(&dock.hider);
	layout_place(t, &x, &y);
	icon.pos.x = x;
	icon.pos.y = y;
	icon.size.width = icon.size.height = (unsigned)TILE_SIZE;
	screen.pos.x = dock.area.x;
	screen.pos.y = dock.area.y;
	screen.size.width = (unsigned)dock.area.width;
	screen.size.height = (unsigned)dock.area.height;
	WMBounceStart(&t->bounce, WMBounceDirectionFor(icon, screen, t->docked ? (vertical() ? 1 : 0) :
							t->clipped ? (clip_horizontal() ? 0 : 1) : -1));
	t->bouncing = true;
	if (bounceTimer == NULL)
		bounceTimer = wl_event_loop_add_timer(wl_display_get_event_loop(dock.server->display), bounce_step, NULL);
	wl_event_source_timer_update(bounceTimer, 1);
}

/* the first window of an application came: its icon bounces (DoNotMakeAppIconsBounce: not) */
void dock_app_started(struct wm_view *view)
{
	struct wm_view *other;
	struct tile *t;

	if (dock.server == NULL || defaults_bool("DoNotMakeAppIconsBounce", false))
		return;
	t = tile_of_view(view);
	if (t == NULL)
		return;
	wl_list_for_each(other, &dock.server->views, link)
		if (other != view && other->mapped && tile_of_view(other) == t)
			return;	/* it was running already */
	bounce_tile(t);
}

/* a window asks for attention (BounceAppIconsWhenUrgent, YES): its icon bounces; false when it does not */
bool dock_app_urgent(struct wm_view *view)
{
	if (dock.server == NULL || !defaults_bool("BounceAppIconsWhenUrgent", true))
		return false;
	bounce_tile(tile_of_view(view));
	return true;
}

static int docked_count(void)
{
	int i, n = 0;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i]->docked || dock.tiles[i]->main)
			n++;
	return n;
}

/* the slot of the dock under the pointer: an index among the tiles, -1 away from the dock */
static int slot_at(int x, int y)
{
	int n = docked_count(), slot, cx, cy, across, along, start;

	dock_slot_pos(0, false, &cx, &cy);
	across = vertical() ? x - cx : y - cy;	/* off the line of tiles */
	along = vertical() ? y : x;
	start = vertical() ? cy : cx;
	if (dock.collapsed || across < -TILE_SIZE / 2 || across >= TILE_SIZE + TILE_SIZE / 2 || along < start)
		return -1;
	slot = (along - start + TILE_SIZE / 2) / TILE_SIZE;
	if (slot < 1)
		slot = 1;	/* after the main tile */
	if (dock_scroll_max() > 0) {
		/* scrolled: the place shown there, never over the Workspaces Dock at the end */
		if (slot > dock_capacity())
			slot = dock_capacity();
		slot += dock_scrolled();
	}
	/* a docked tile moves among the others; a new one may also go at the end */
	if (slot > (drag.tile->docked ? n - 1 : n))
		slot = drag.tile->docked ? n - 1 : n;
	return slot;
}

/* the place it will take: the icon dimmed, as Window Maker's shadow (in the Dock or under the
 * Workspaces Dock) */
static void show_ghost(int slot, int cslot)
{
	struct wlr_buffer *buffer;
	int x, y;

	if (slot == drag.slot && cslot == drag.clipSlot)
		return;
	drag.slot = slot;
	drag.clipSlot = cslot;
	/* the others make room: in the Dock, or around the Workspaces Dock */
	dock.carried = slot >= 0 || cslot >= 0 || drag.moved ? drag.tile : NULL;
	dock.roomSlot = slot;
	dock.pushCell = cslot;
	if (cslot < 0)
		dock.pushDx = dock.pushDy = 0;
	layout();
	if (drag.ghost) {
		wlr_scene_node_destroy(&drag.ghost->node);
		drag.ghost = NULL;
	}
	if (slot < 0 && cslot < 0)
		return;
	buffer = frame_tile_buffer(drag.tile->icon, TILE_DIMMED | (drag.tile->dockapp || drag.tile->main ? 0 : TILE_OUTLINE));
	if (buffer == NULL)
		return;
	drag.ghost = wlr_scene_buffer_create(dock.server->dock, buffer);
	wlr_buffer_drop(buffer);
	if (slot >= 0) {
		dock_slot_pos(slot, false, &x, &y);
	} else {
		clip_cell_shown(CELL_X(cslot), CELL_Y(cslot), &x, &y);
	}
	wlr_scene_node_set_position(&drag.ghost->node, x, y);
}

static void forget_drag(struct tile *t)
{
	if (drag.tile == t)
		drag.tile = NULL;
	if (dock.carried == t)
		dock.carried = NULL;
}

/* carried by the pointer or sliding to its place */
static bool moving(struct tile *t)
{
	int i;

	if (drag.tile == t && drag.moved)
		return true;
	for (i = 0; i < nslides; i++)
		if (slides[i].tile == t)
			return true;
	return false;
}

bool dock_dragging(void)
{
	return drag.tile != NULL || dock.taking;
}

/*
 * The surface of a running dockapp under the pointer, for the client to
 * get the pointer there (dockapps have buttons, eyes follow it...).
 */
bool dock_content_at(double lx, double ly, struct wlr_surface **surface, double *sx, double *sy)
{
	struct wlr_scene_node *node;
	struct wlr_scene_buffer *buffer;
	struct wlr_scene_surface *ss;
	struct tile *t;

	if (dock.server == NULL || dock.taking || (drag.tile && drag.moved))
		return false;
	t = tile_at(lx, ly);
	if (t == NULL || t->content == NULL)
		return false;
	node = wlr_scene_node_at(&dock.server->scene->tree.node, lx, ly, sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER)
		return false;
	buffer = wlr_scene_buffer_from_node(node);
	ss = wlr_scene_surface_try_from_buffer(buffer);
	if (ss == NULL)
		return false;
	*surface = ss->surface;
	return true;
}

/* a press on a dockapp's tile became a drag: the client lets the pointer go */
bool dock_drag_carrying(void)
{
	return drag.tile != NULL && drag.moved;
}

void dock_drag_motion(struct wm_server *server)
{
	int x = (int)server->cursor->x, y = (int)server->cursor->y;

	if (dock.taking) {
		dock_motion(server, x, y);	/* the dock moved by its main tile */
		return;
	}
	if (drag.tile == NULL || drag.tile->node == NULL)
		return;
	if (!drag.moved) {
		if (abs(x - drag.startX) <= DRAG_DISTANCE && abs(y - drag.startY) <= DRAG_DISTANCE)
			return;
		if (!touch_hold_drag(&drag.hold, x - drag.startX, y - drag.startY))
			return;	/* a finger that slid before it held: it does not move */
		drag.moved = true;
		/* over everything while it is carried */
		wlr_scene_node_reparent(&drag.tile->node->node, server->overlay);
		dock.carried = drag.tile;	/* its place closes: the others glide together */
		layout();
	}
	wlr_scene_node_set_position(&drag.tile->node->node, x - drag.dx, y - drag.dy);
	follow(drag.tile);
	{
		int slot = slot_at(x, y), pdx = dock.pushDx, pdy = dock.pushDy;
		int cslot = slot < 0 ? clip_cell_at(x - drag.dx, y - drag.dy) : -1;

		if (slot >= 0)
			hider_show(&dock.hider);	/* carried over its place: a hidden dock comes */
		if (cslot == drag.clipSlot && (pdx != dock.pushDx || pdy != dock.pushDy))
			drag.clipSlot = -2;	/* the same cell, pushed another way: shown again */
		show_ghost(slot, cslot);
	}
	carry_scroll(x, y);	/* toward the tiles out of sight: they come */
}

/*
 * The cell of the Workspaces Dock's grid a carried tile (its top left at tx, ty)
 * would take: the nearest one, free, beside the Workspaces Dock or one of its
 * icons, on the screen; -1 when there is none.
 */
static int clip_cell_at(int tx, int ty)
{
	int ox, oy, cx, cy;
	struct tile *t = drag.tile;

	if (t == NULL || t->main || !clip_enabled() || clip_collapsed())
		return -1;
	clip_cell_pos(0, 0, &ox, &oy);
	cx = (int)floor((double)(tx - ox) / TILE_SIZE + 0.5);
	cy = (int)floor((double)(ty - oy) / TILE_SIZE + 0.5);
	if (cx == 0 && cy == 0)
		return -1;
	{
		/* past the last cell of an arm (the end of the screen, the Dock): that last cell, its
		 * arm scrolls on */
		int arm = arm_of(cx, cy);

		if (arm >= 0 && arm_distance(arm, cx, cy) > arm_room(arm) && arm_room(arm) > 0) {
			int back = arm_distance(arm, cx, cy) - arm_room(arm);

			cx -= back * armDir[arm][0];
			cy -= back * armDir[arm][1];
		}
	}
	if (!cell_on_screen(cx, cy))
		return -1;
	clip_unview(cx, cy, &cx, &cy);	/* the arm scrolled: the cell shown there */
	if (abs(cx) > MAX_CELL || abs(cy) > MAX_CELL || !cell_attached(cx, cy, t))
		return -1;
	dock.pushDx = dock.pushDy = 0;
	if (clip_tile_at_cell(cx, cy, t)) {
		/* taken: the icons from there on go one cell further out, away from the
		 * Workspaces Dock, if there is room for the last one */
		int dx = abs(cx) >= abs(cy) ? (cx > 0 ? 1 : -1) : 0, dy = dx ? 0 : (cy > 0 ? 1 : -1);
		int ex = cx, ey = cy, k;

		for (k = 0; k <= MAX_CELL * 2 && clip_tile_at_cell(ex, ey, t); k++) {
			ex += dx;
			ey += dy;
		}
		{
			/* the last one pushed out of sight along the line is fine: it scrolls */
			int vx, vy;
			int arm = arm_of(cx, cy);
			bool alongLine = arm >= 0 && armDir[arm][0] == dx && armDir[arm][1] == dy;

			if (clip_tile_at_cell(ex, ey, t) || abs(ex) > MAX_CELL || abs(ey) > MAX_CELL)
				return -1;
			clip_view(ex, ey, &vx, &vy);
			if (!alongLine && !cell_on_screen(vx, vy))
				return -1;
		}
		dock.pushDx = dx;
		dock.pushDy = dy;
	}
	return CELL(cx, cy);
}

/* the index in the tiles of the slot-th place of the Dock (the main tile is the 0th), t left
 * out: where t goes to take that place (the tiles of the Workspaces Dock and of the yard
 * are among them) */
static int docked_index(struct tile *t, int slot)
{
	int i, k = 0, last = 0;

	for (i = 0; i < dock.count; i++) {
		struct tile *u = dock.tiles[i];

		if (u == t || !(u->docked || u->main))
			continue;
		if (k++ == slot)
			return i;
		last = i + 1;
	}
	return last;
}

/* moves a tile to index `to` of the tiles */
static void move_tile(struct tile *t, int to)
{
	int from, i;

	for (from = 0; from < dock.count && dock.tiles[from] != t; from++)
		;
	if (from == dock.count)
		return;
	memmove(&dock.tiles[from], &dock.tiles[from + 1], (size_t)(dock.count - from - 1) * sizeof(dock.tiles[0]));
	if (to > from)
		to--;
	if (to > dock.count - 1)
		to = dock.count - 1;
	for (i = dock.count - 1; i > to; i--)
		dock.tiles[i] = dock.tiles[i - 1];
	dock.tiles[to] = t;
}

static void remove_tile(struct tile *t)
{
	int i;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i] == t) {
			memmove(&dock.tiles[i], &dock.tiles[i + 1], (size_t)(dock.count - i - 1) * sizeof(dock.tiles[0]));
			dock.count--;
			break;
		}
	for (i = 0; i < nslides; i++)
		if (slides[i].tile == t)
			slides[i].tile = NULL;
	tile_free(t);
}

/*
 * The button up: a click (no drag) acts on the tile; dropped on the dock it
 * is kept there, at the place shown; dropped away from the dock a docked
 * tile leaves it: an appicon again if its application runs, gone (blown up
 * with Superfluous) if not.
 */
void dock_drag_release(struct wm_server *server)
{
	struct tile *t = drag.tile;
	int x = (int)server->cursor->x - drag.dx, y = (int)server->cursor->y - drag.dy, slot = drag.slot;
	int cslot = drag.clipSlot;
	int pdx = dock.pushDx, pdy = dock.pushDy;

	dock.carried = NULL;	/* the others stop making room: the drop places all */
	scroll.want = 0;
	if (scroll.timer)
		wl_event_source_timer_update(scroll.timer, 0);
	dock.roomSlot = dock.pushCell = -1;
	dock.pushDx = dock.pushDy = 0;

	if (dock.taking) {
		dock.taking = false;
		if (dock.takeHold.cancelled)
			return;	/* a finger slid off it: neither moved nor clicked */
		if (dock.takeMoved) {
			/* carried, the windows did not follow it: they make room where it is put down */
			layout();
			if (dock.edge != dock.takeEdge)
				view_arrange_maximized(server);
			save();
			remember_monitor();
			dock_check_join();
		} else {
			struct timespec ts;
			long now;

			clock_gettime(CLOCK_MONOTONIC, &ts);
			now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
			if (now - dock.lastMainClick < defaults_int("DoubleClickTime", 250)) {
				wl_event_source_timer_update(dock.clickTimer, 0);
				toggle_collapsed();
				now = 0;
			} else {
				/* the preferences once it is sure no second click comes */
				wl_event_source_timer_update(dock.clickTimer, defaults_int("DoubleClickTime", 250));
			}
			dock.lastMainClick = now;
		}
		return;
	}

	drag.tile = NULL;
	show_ghost(-1, -1);
	if (t == NULL)
		return;
	if (!drag.moved) {
		if (!drag.hold.cancelled)
			activate(t);
		return;
	}
	if (cslot >= 0) {
		/* stuck to the Workspaces Dock of this workspace, in the cell shown */
		if (pdx || pdy) {
			/* the icons pushed out of the way stay where they went */
			struct tile *chain[2 * MAX_CELL + 1], *o;
			int n = 0, i, ex = CELL_X(cslot), ey = CELL_Y(cslot);

			while (n < 2 * MAX_CELL + 1 && (o = clip_tile_at_cell(ex, ey, t)) != NULL) {
				chain[n++] = o;
				ex += pdx;
				ey += pdy;
			}
			for (i = 0; i < n; i++) {
				chain[i]->cx += pdx;
				chain[i]->cy += pdy;
			}
		}

		if (entry_of(t) == NULL && t->command == NULL)
			t->command = strdup(t->name);
		t->docked = false;
		t->clipped = true;
		t->workspace = workspace_current();
		t->cx = CELL_X(cslot);
		t->cy = CELL_Y(cslot);
		t->placed = true;
		t->painted = -1;
		save();
		dock_refresh(server);
		slide_from(t, x, y);
		return;
	}
	if (slot >= 0) {
		/* into the dock (Window Maker's wDockAttachIcon), or to another place in it */
		t->clipped = false;
		if (!t->docked) {
			WMDesktopEntry *entry = entry_of(t);

			t->docked = true;
			if (entry == NULL && t->command == NULL)
				t->command = strdup(t->name);
		}
		t->painted = -1;
		move_tile(t, docked_index(t, slot));
		save();
		dock_refresh(server);
		slide_from(t, x, y);
		return;
	}
	if (t->docked || t->clipped) {
		t->docked = false;
		t->clipped = false;
		t->painted = -1;
		save();
		if (!t->running) {
			if (defaults_bool("Superfluous", true) && animations())
				kaboom(t, x, y);
			remove_tile(t);
			dock_refresh(server);
			return;
		}
		/* still running: an appicon in the yard, after the docked ones */
		move_tile(t, dock.count);
	}
	dock_refresh(server);
	slide_from(t, x, y);
}

/* a press on the dock or the icon yard: true when it was there */
bool dock_button(struct wm_server *server, uint32_t button)
{
	struct tile *t = dock.server ? tile_at(server->cursor->x, server->cursor->y) : NULL;
	int x = (int)server->cursor->x, y = (int)server->cursor->y;

	if (t == NULL)
		return false;
	if (t->main) {
		/* the icon of Waymaker: a click, its preferences (WPrefs, brought forward when
		 * open); a double click hides the dock's icons or shows them; dragged, the dock
		 * moves; the right button, the dock's menu (as on every tile) */
		if (button == 0x111) {
			open_menu(t, x, y);
		} else if (button == 0x110) {
			dock.taking = true;
			dock.takeMoved = false;
			dock.takeEdge = dock.edge;
			dock.takeX = x;
			dock.takeY = y;
			dock.takeDx = t->node ? x - t->node->node.x : TILE_SIZE / 2;
			dock.takeDy = t->node ? y - t->node->node.y : TILE_SIZE / 2;
			touch_hold_begin(&dock.takeHold);
		}
		return true;
	}
	switch (button) {
	case 0x110:	/* BTN_LEFT: a click acts on the release; dragged, the tile moves */
		drag.tile = t;
		drag.moved = false;
		drag.slot = -1;
		drag.startX = x;
		drag.startY = y;
		drag.dx = t->node ? x - t->node->node.x : TILE_SIZE / 2;
		drag.dy = t->node ? y - t->node->node.y : TILE_SIZE / 2;
		touch_hold_begin(&drag.hold);
		break;
	case 0x112:	/* BTN_MIDDLE: another instance */
		if (!t->dockapp)
			launch(t);	/* a dockapp has it (input.c) */
		break;
	case 0x111:	/* BTN_RIGHT */
		open_menu(t, x, y);
		break;
	default:
		break;
	}
	return true;
}

/* --- scrolling the docks: more tiles than the screen holds ---------------------------------- */

/* the Dock (arm -1) or a side of the Workspaces Dock one tile on (step 1: further from the
 * main tile, -1 back); true when it moved */
static bool scroll_by(int arm, int step)
{
	int before, after;

	if (arm < 0) {
		before = dock_scrolled();
		scroll.dock = before + step;
		after = dock_scrolled();
	} else {
		before = arm_scrolled(arm);
		scroll.clip[arm] = before + step;
		after = arm_scrolled(arm);
	}
	if (after == before)
		return false;
	layout();
	return true;
}

/* what the pointer is over scrolls: the Dock, or the side of the Workspaces Dock it is on; -2 nothing */
static int scroll_arm_at(double lx, double ly)
{
	struct tile *t = tile_at(lx, ly);
	int a;

	if (t == NULL)
		return -2;
	if (t->docked || t->main)
		return dock_scroll_max() > 0 || scroll.dock > 0 ? -1 : -2;
	if (!in_clip_now(t) || (a = arm_of(t->cx, t->cy)) < 0)
		return -2;
	return arm_scroll_max(a) > 0 || scroll.clip[a] > 0 ? a : -2;
}

/*
 * The wheel or the touchpad over the Dock or over the icons of the Workspaces
 * Dock, when they do not all fit: a tile at a time, either way of the wheel
 * (or of the fingers) for a side or for the top or the bottom. A notch of the
 * wheel is a tile; the fingers go a tile every so far. True when taken.
 */
bool dock_axis(struct wm_server *server, double delta, int discrete, bool continuous, bool vertical)
{
	int arm, way, n = 0;
	double tile = continuous ? 24.0 : 1.0;

	if (dock.server == NULL || dock_dragging() || delta == 0)
		return false;
	/* over a running application with DockWheelCyclesWindows: its windows, a notch each */
	if (wheel_windows(tile_at(server->cursor->x, server->cursor->y), delta, discrete, continuous, vertical))
		return true;
	arm = scroll_arm_at(server->cursor->x, server->cursor->y);
	if (arm == -2)
		return false;
	if (!continuous) {
		n = delta > 0 ? 1 : -1;
	} else {
		scroll.sum += delta;
		while (scroll.sum >= tile) {
			n++;
			scroll.sum -= tile;
		}
		while (scroll.sum <= -tile) {
			n--;
			scroll.sum += tile;
		}
	}
	/* down or right shows what is further down or right: on the left and up arms, back toward it */
	way = arm == 1 || arm == 3 ? -1 : 1;
	for (; n > 0; n--)
		scroll_by(arm, way);
	for (; n < 0; n++)
		scroll_by(arm, -way);
	dock_motion(server, server->cursor->x, server->cursor->y);	/* the tile under the pointer now */
	return true;
}

/*
 * A tile carried to the end of the tiles shown, more out of sight that way
 * (or to the first one, some scrolled out before it): they scroll on, a tile
 * every so often, as long as it stays there.
 */
#define CARRY_SCROLL_MS 300

static void carry_scroll(int x, int y)
{
	int want = 0, arm = -1, was = scroll.want, wasArm = scroll.wantArm;

	if (drag.tile && drag.moved && (dock_scroll_max() > 0 || scroll.dock > 0) && !dock.collapsed) {
		int cx, cy, across, along, d;

		dock_slot_pos(0, false, &cx, &cy);
		across = vertical() ? x - cx : y - cy;
		along = vertical() ? y - cy : x - cx;
		if (across >= -TILE_SIZE / 2 && across < TILE_SIZE + TILE_SIZE / 2 && along >= 0) {
			d = along / TILE_SIZE;	/* the place shown under the pointer */
			if (d >= dock_capacity() && dock_scrolled() < dock_scroll_max())
				want = 1;
			else if (d <= 1 && dock_scrolled() > 0)
				want = -1;
		}
	}
	if (want == 0 && drag.tile && drag.moved && !drag.tile->main && clip_enabled() && !clip_collapsed()) {
		int ox, oy, vx, vy, a, perp;

		clip_cell_pos(0, 0, &ox, &oy);
		vx = (int)floor((double)(x - ox) / TILE_SIZE);
		vy = (int)floor((double)(y - oy) / TILE_SIZE);
		arm = arm_of(vx, vy);
		if (arm >= 0) {
			a = arm_distance(arm, vx, vy);
			perp = armDir[arm][0] ? vy : vx;
			if (abs(perp) > 1)
				arm = -1;	/* away from the arm */
			else if (a >= arm_room(arm) && arm_scrolled(arm) < arm_scroll_max(arm))
				want = 1;
			else if (a <= 1 && arm_scrolled(arm) > 0)
				want = -1;
		}
	}
	scroll.want = want;
	scroll.wantArm = want ? arm : -1;
	if (scroll.timer == NULL)
		return;
	if (want == 0)
		wl_event_source_timer_update(scroll.timer, 0);
	else if (want != was || scroll.wantArm != wasArm)
		wl_event_source_timer_update(scroll.timer, CARRY_SCROLL_MS);
}

static int carry_scroll_step(void *data)
{
	(void)data;
	if (scroll.want == 0 || drag.tile == NULL || !drag.moved)
		return 0;
	if (scroll_by(scroll.wantArm, scroll.want)) {
		drag.slot = drag.clipSlot = -2;	/* the places under it changed: the ghost again */
		dock_drag_motion(dock.server);
	}
	if (scroll.want != 0)
		wl_event_source_timer_update(scroll.timer, CARRY_SCROLL_MS);
	return 0;
}

/*
 * The marks: a small triangle at the edge of the last tile shown, pointing to
 * the tiles out of sight, over the tile and apart from it (its look stays).
 * k: which mark; tx, ty: the tile; dx, dy: the way it points.
 */
#define MARK_BASE 15
#define MARK_HEIGHT 8

static void mark_rects(struct wlr_scene_tree *tree, int dx, int dy, int ox, int oy, const float color[4])
{
	int j;

	for (j = 0; j < MARK_HEIGHT; j++) {
		int len = MARK_BASE - 2 * j, pos = (dx > 0 || dy > 0) ? j : MARK_HEIGHT - 1 - j;
		struct wlr_scene_rect *r;

		if (dy != 0) {
			r = wlr_scene_rect_create(tree, len, 1, color);
			if (r)
				wlr_scene_node_set_position(&r->node, ox + j, oy + pos);
		} else {
			r = wlr_scene_rect_create(tree, 1, len, color);
			if (r)
				wlr_scene_node_set_position(&r->node, ox + pos, oy + j);
		}
	}
}

/*
 * k: which mark; tx, ty: its tile; dx, dy: the way it points. On the tile,
 * against its edge the mark points to, in the middle of that edge (inside
 * the 2 pixel relief); big enough to be seen, over the icon if need be:
 * a dark line around it keeps it apart from any colors.
 */
#define MARK_RELIEF 2

static void mark_set(int k, bool on, int tx, int ty, int dx, int dy, float opacity, int slide,
		     struct wlr_scene_tree *parent)
{
	struct wlr_scene_tree *m = scroll.marks[k];
	int key = (dx + 1) * 3 + (dy + 1) + 10 * (int)(opacity * 100.0f), x = tx, y = ty;

	if (!on || opacity <= 0.0f || parent == NULL) {
		if (m)
			wlr_scene_node_set_enabled(&m->node, false);
		return;
	}
	if (m && scroll.markKey[k] != key) {
		wlr_scene_node_destroy(&m->node);
		m = scroll.marks[k] = NULL;
	}
	if (m == NULL) {
		/* light with a dark line around it: seen over any icon, light or dark; premultiplied */
		float a = 0.9f * opacity, sa = 0.55f * opacity;
		const float light[4] = { a, a, a, a }, shadow[4] = { 0, 0, 0, sa };

		m = scroll.marks[k] = wlr_scene_tree_create(parent);
		if (m == NULL)
			return;
		mark_rects(m, dx, dy, 1, 0, shadow);
		mark_rects(m, dx, dy, -1, 0, shadow);
		mark_rects(m, dx, dy, 0, 1, shadow);
		mark_rects(m, dx, dy, 0, -1, shadow);
		mark_rects(m, dx, dy, 0, 0, light);
		scroll.markKey[k] = key;
	}
	if (m->node.parent != parent)
		wlr_scene_node_reparent(&m->node, parent);
	if (dy != 0) {
		x = tx + (TILE_SIZE - MARK_BASE) / 2;
		y = dy > 0 ? ty + TILE_SIZE - MARK_RELIEF - MARK_HEIGHT - 1 : ty + MARK_RELIEF + 1;
	} else {
		x = dx > 0 ? tx + TILE_SIZE - MARK_RELIEF - MARK_HEIGHT - 1 : tx + MARK_RELIEF + 1;
		y = ty + (TILE_SIZE - MARK_BASE) / 2;
	}
	wlr_scene_node_set_position(&m->node, x + slide * dx, y + slide * dy);
	wlr_scene_node_raise_to_top(&m->node);
	wlr_scene_node_set_enabled(&m->node, true);
}

/* DockScrollMarks: Hover (the default): only while the pointer is over that dock; or Always */
static bool marks_on_hover(void)
{
	return strcasecmp(defaults_string("DockScrollMarks", "Hover"), "Always") != 0;
}

static long scroll_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/*
 * The marks of a dock under the pointer (Hover) come in and go out as
 * DockScrollMarkEffect says (libwings' WMMarkEffect: Slide, the default,
 * Fade, Pulse, Nudge or None; None too without animations). slide: how far
 * from their place along the way they point (negative: inside their tile).
 * True while it goes on.
 */
static bool mark_anim(int group, float *opacity, int *slide)
{
	WMMarkEffect effect = animations() ? WMMarkEffectFromName(defaults_string("DockScrollMarkEffect", "Slide")) :
		WMMarkNone;
	long now = scroll_now_ms();
	bool going = scroll.left[group] != 0;

	*opacity = 1.0f;
	*slide = 0;
	if (!marks_on_hover() || (!going && scroll.since[group] == 0))
		return false;
	return WMMarkEffectAt(effect, !going, now - (going ? scroll.left[group] : scroll.since[group]), opacity,
			      slide);
}

static int marks_anim_step(void *data)
{
	float o;
	int n;

	(void)data;
	update_marks();
	if ((mark_anim(0, &o, &n) || mark_anim(1, &o, &n)) && scroll.animTimer)
		wl_event_source_timer_update(scroll.animTimer, WMMARK_FRAME_DELAY);
	return 0;
}

/* the pointer moved: over a dock or not, for DockScrollMarks = Hover */
void dock_marks_pointer(double lx, double ly)
{
	struct tile *t;
	bool over[2];
	int g;

	if (dock.server == NULL || !marks_on_hover())
		return;
	t = tile_at(lx, ly);
	over[0] = (t && (t->docked || t->main)) || (!dock_disabled() && !dock.collapsed && in_column(lx, ly));
	over[1] = clip_at(lx, ly) || (t && in_clip_now(t));
	if (over[0] == scroll.over[0] && over[1] == scroll.over[1])
		return;
	for (g = 0; g < 2; g++) {
		if (over[g] && !scroll.over[g]) {
			scroll.since[g] = scroll_now_ms();	/* coming in: they slide in */
			scroll.left[g] = 0;
		} else if (!over[g] && scroll.over[g]) {
			scroll.left[g] = scroll_now_ms();	/* going out: they slide out */
		}
		scroll.over[g] = over[g];
	}
	update_marks();
	if (scroll.animTimer)
		wl_event_source_timer_update(scroll.animTimer, WMMARK_FRAME_DELAY);
}

static void update_marks(void)
{
	bool hoverOnly = marks_on_hover();
	float dockAnim, clipAnim;
	int dockSlide, clipSlide;
	/* (going out, still there until they have faded) */
	bool dockGoing = mark_anim(0, &dockAnim, &dockSlide) && scroll.left[0];
	bool clipGoing = mark_anim(1, &clipAnim, &clipSlide) && scroll.left[1];
	bool dockShown = dock.server && !dock_disabled() && !dock.collapsed && !(joined() && dock.allHidden) &&
		dock_scroll_max() > 0 && (!hoverOnly || scroll.over[0] || dockGoing || dock_dragging());
	bool clipShown = dock.server && clip_enabled() && !clip_collapsed() && clip_opacity() > 0.0f &&
		(!hoverOnly || scroll.over[1] || clipGoing || dock_dragging());
	struct wlr_scene_tree *dockParent = dock.server ? (hider_lowered(&dock.hider) ? dock.server->icons :
							   dock.server->dock) : NULL;
	struct wlr_scene_tree *clipParent = dock.server ? (clip_lowered() ? dock.server->icons : dock.server->dock) : NULL;
	int dx = vertical() ? 0 : 1, dy = vertical() ? 1 : 0, x = 0, y = 0, arm;
	float o;

	o = faded(&dock.hider, dock.fade) * dockAnim;

	/* the Dock: more after the last tile shown, more before the first */
	if (dockShown)
		dock_slot_pos(dock_scrolled() + dock_capacity(), true, &x, &y);
	mark_set(0, dockShown && dock_scrolled() < dock_scroll_max(), x, y, dx, dy, o, dockSlide, dockParent);
	if (dockShown)
		dock_slot_pos(dock_scrolled() + 1, true, &x, &y);
	mark_set(1, dockShown && dock_scrolled() > 0, x, y, -dx, -dy, o, dockSlide, dockParent);

	/* each arm of the Workspaces Dock: at its far end, and next to it */
	for (arm = 0; arm < 4; arm++) {
		int ax = armDir[arm][0], ay = armDir[arm][1], room = arm_room(arm);
		bool scrolls = clipShown && arm_scroll_max(arm) > 0 && room > 0;

		if (scrolls)
			clip_cell_pos(room * ax, room * ay, &x, &y);
		mark_set(2 + arm * 2, scrolls && arm_scrolled(arm) < arm_scroll_max(arm), x, y, ax, ay,
			 clip_opacity() * clipAnim, clipSlide, clipParent);
		if (scrolls)
			clip_cell_pos(ax, ay, &x, &y);
		mark_set(3 + arm * 2, scrolls && arm_scrolled(arm) > 0, x, y, -ax, -ay, clip_opacity() * clipAnim,
			 clipSlide, clipParent);
	}
}

/* --- files dropped on a tile (Window Maker's %d) --------------------------------------- */

static int hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* file:///a%20b -> /a b; other URIs stay as they are */
static char *uri_to_path(const char *uri, size_t n)
{
	char *out = malloc(n + 1), *o = out;
	size_t i = 0;

	if (out == NULL)
		return NULL;
	if (n >= 7 && strncmp(uri, "file://", 7) == 0) {
		i = 7;
		while (i < n && uri[i] != '/')
			i++;	/* file://host/path: the host is ours */
		for (; i < n; i++) {
			if (uri[i] == '%' && i + 2 < n && hexval(uri[i + 1]) >= 0 && hexval(uri[i + 2]) >= 0) {
				*o++ = (char)(hexval(uri[i + 1]) * 16 + hexval(uri[i + 2]));
				i += 2;
			} else {
				*o++ = uri[i];
			}
		}
	} else {
		memcpy(o, uri, n);
		o += n;
	}
	*o = 0;
	return out;
}

/* s between single quotes for /bin/sh, its own quotes escaped; a new string (free) */
char *shell_quote(const char *s)
{
	size_t n = 3, i;
	char *q, *o;

	for (i = 0; s[i]; i++)
		n += s[i] == '\'' ? 4 : 1;
	q = o = malloc(n);
	if (q == NULL)
		return NULL;
	*o++ = '\'';
	for (i = 0; s[i]; i++) {
		if (s[i] == '\'') {
			memcpy(o, "'\\''", 4);
			o += 4;
		} else {
			*o++ = s[i];
		}
	}
	*o++ = '\'';
	*o = 0;
	return q;
}

/*
 * The application of the tile opens the files: through its .desktop file
 * (its %f, %F, %u, %U), or its command with %d replaced by them (appended
 * when the command has no %d), as Window Maker's DnD command of an icon.
 */
static void launch_with_files(struct tile *t, char **files, int n)
{
	WMDesktopEntry *entry = entry_of(t);
	const char *command = t->command ? t->command : t->name;
	size_t len = strlen(command) + 4;
	char *line, *d;
	int i;

	if (entry) {
		WMLaunchDesktopEntry(entry, files, n);
		return;
	}
	for (i = 0; i < n; i++)
		len += strlen(files[i]) * 4 + 4;
	line = malloc(len + 1);
	if (line == NULL)
		return;
	d = strstr(command, "%d");
	if (d)
		snprintf(line, len, "%.*s", (int)(d - command), command);
	else
		snprintf(line, len, "%s ", command);
	for (i = 0; i < n; i++) {
		char *q = shell_quote(files[i]);

		if (q) {
			strcat(line, q);
			if (i + 1 < n)
				strcat(line, " ");
			free(q);
		}
	}
	if (d)
		strcat(line, d + 2);
	spawn(line);
	free(line);
}

static struct {
	uint32_t time, button;
	bool pending;
} drop;

static void dropped(const char *text, void *data)
{
	char *name = data, *files[64];
	const char *p = text;
	int n = 0, i;

	/* the source was kept dragging until its files came: now the drag ends */
	if (drop.pending) {
		drop.pending = false;
		wlr_seat_pointer_notify_button(dock.server->seat, drop.time, drop.button, WL_POINTER_BUTTON_STATE_RELEASED);
	}
	while (*p && n < 64) {
		const char *end = strpbrk(p, "\r\n");
		size_t len = end ? (size_t)(end - p) : strlen(p);

		if (len > 0 && *p != '#')	/* text/uri-list: comments start with # */
			files[n] = uri_to_path(p, len), n += files[n] != NULL;
		p += len;
		while (*p == '\r' || *p == '\n')
			p++;
	}
	if (n > 0)
		for (i = 0; i < dock.count; i++)
			if (!dock.tiles[i]->main && strcmp(dock.tiles[i]->name, name) == 0) {
				launch_with_files(dock.tiles[i], files, n);
				break;
			}
	for (i = 0; i < n; i++)
		free(files[i]);
	free(name);
}

/* a drag of a client let go over a tile: true when it was on one (its files read, then opened) */
bool dock_drop(struct wm_server *server, struct wlr_data_source *source, uint32_t time, uint32_t button)
{
	struct tile *t = dock.server ? tile_at(server->cursor->x, server->cursor->y) : NULL;
	char *name;

	if (t == NULL || t->main || source == NULL)
		return false;
	name = strdup(t->name);
	if (name == NULL)
		return false;
	drop.time = time;
	drop.button = button;
	drop.pending = true;
	selection_read_uris(server, source, dropped, name);
	return true;
}

/* the style changed (IconBack): every tile painted again */
void dock_repaint_all(void)
{
	int i;

	for (i = 0; i < dock.count; i++)
		dock.tiles[i]->painted = -1;
}

/* --- the Workspaces Dock joined to the Dock ------------------------------------------ */

/* the Workspaces Dock on the Dock's line: over it, or touching one of its ends */
static bool clip_on_line(void)
{
	struct wlr_box line, c, out;
	int hx, hy;

	if (!clip_enabled())
		return false;
	column_box(&line);
	if (vertical()) {
		line.y -= TILE_SIZE;
		line.height += 2 * TILE_SIZE;
	} else {
		line.x -= TILE_SIZE;
		line.width += 2 * TILE_SIZE;
	}
	line.x += 1;	/* touching a side is not touching an end */
	line.y += 1;
	line.width -= 2;
	line.height -= 2;
	clip_home(&hx, &hy);
	c.x = hx;
	c.y = hy;
	c.width = c.height = TILE_SIZE;
	return wlr_box_intersection(&out, &line, &c);
}

static void set_joined(bool j)
{
	if (j == dock.joined)
		return;
	dock.joined = j;
	if (!j) {
		dock.allHidden = false;
		clip_join(false, EDGE_NONE, 0, 0, 0, 0, NULL, 1.0f);
	}
	save();
	layout();
	view_arrange_maximized(dock.server);
	dock_menus_refresh();
}

/* the Workspaces Dock or the Dock was put down: over the Dock's line, they are joined (never one
 * over the other) */
void dock_check_join(void)
{
	if (dock.server == NULL)
		return;
	if (!dock.joined && clip_on_line())
		set_joined(true);
	else
		layout();
}

/* the Workspaces Dock carried away: apart while it moves */
void dock_clip_unjoin(void)
{
	if (dock.joined) {
		dock.joined = false;
		dock.allHidden = false;
		clip_join(false, EDGE_NONE, 0, 0, 0, 0, NULL, 1.0f);
		layout();
	}
}

/* the Workspaces Dock put down: joined if on the Dock's line, apart elsewhere */
void dock_clip_dropped(void)
{
	bool j = clip_on_line();

	dock.joined = !j;	/* so set_joined saves and places either way */
	set_joined(j);
}

/* from the menus */
void dock_join(bool j)
{
	if (j) {
		set_joined(true);
	} else if (dock.joined) {
		set_joined(false);
		clip_step_inside(dock.edge);	/* off the Dock's line, so they do not overlap */
	}
}

/* the double click on the joined Workspaces Dock: the Dock and its icons go into it, and back */
void dock_toggle_all_hidden(void)
{
	dock.allHidden = !dock.allHidden;
	clip_set_collapsed(dock.allHidden);
	save();
	layout();
}

/* --- dockapps (iconmgr.c) ------------------------------------------------------------ */

/* after the docked tiles, before the icon yard */
static void put_with_docked(void)
{
	struct tile *ordered[MAX_TILES];
	int i, j = 0;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i]->docked || dock.tiles[i]->main)
			ordered[j++] = dock.tiles[i];
	for (i = 0; i < dock.count; i++)
		if (!(dock.tiles[i]->docked || dock.tiles[i]->main))
			ordered[j++] = dock.tiles[i];
	memcpy(dock.tiles, ordered, (size_t)dock.count * sizeof(ordered[0]));
}

/*
 * A dockapp started: the tile kept for its command (or its program) takes
 * it; a new one goes into the Dock after the others and is kept there at
 * once.
 */
struct tile *dock_dockapp_attach(const char *name, const char *command, struct icon *client)
{
	struct tile *t = NULL;
	int i;

	if (dock.server == NULL)
		return NULL;
	for (i = 0; i < dock.count && t == NULL; i++)
		if (dock.tiles[i]->dockapp && dock.tiles[i]->client == NULL && dock.tiles[i]->command &&
		    strcmp(dock.tiles[i]->command, command) == 0)
			t = dock.tiles[i];
	for (i = 0; i < dock.count && t == NULL; i++)
		if (dock.tiles[i]->dockapp && dock.tiles[i]->client == NULL && same_app(dock.tiles[i]->name, name))
			t = dock.tiles[i];
	if (t == NULL) {
		if (dock.count >= MAX_TILES)
			return NULL;
		t = tile_new(name, command, true);
		if (t == NULL)
			return NULL;
		t->dockapp = true;
		t->autolaunch = true;
		dock.tiles[dock.count++] = t;
		put_with_docked();
		save();
	}
	t->client = client;
	t->launching = false;
	t->painted = -1;
	dock_refresh(dock.server);
	return t;
}

/* its surface drew its first picture, or went (NULL) */
void dock_dockapp_content(struct tile *t, struct wlr_scene_tree *content)
{
	t->content = content;
	t->painted = -1;
	layout();
}

/* the program ended: the tile shows it is not running, or goes if it was not kept */
void dock_dockapp_detach(struct tile *t)
{
	t->client = NULL;
	t->content = NULL;
	t->painted = -1;
	dock_refresh(dock.server);
}

/* what starts the tile's program, NULL: not known */
const char *dock_tile_command(struct tile *t)
{
	WMDesktopEntry *entry = entry_of(t);	/* as launch() has it */

	return entry ? WMDesktopEntryExec(entry) : t->command ? t->command : t->name;
}

/* the dockapp of the tile has a window open (waycalendar's month, a panel where something is typed) */
bool dock_tile_busy(struct tile *t)
{
	struct wm_view *view;

	wl_list_for_each(view, &dock.server->views, link)
		if (iconmgr_owns(t->client, view_surface(view)))
			return true;
	return false;
}

/* the dockapp ended because its program was replaced: the one there now, unless it is back already */
void dock_tile_reopen(struct tile *t)
{
	if (t->dockapp && (t->docked || t->clipped) && t->client == NULL && !t->launching)
		launch(t);
}

/* the session started: the dockapps kept with AutoLaunch come back */
void dock_autolaunch(void)
{
	int i;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		const WMDockAppInfo *info;
		const char *why = NULL;

		if (!(t->dockapp && t->autolaunch && (t->docked || t->clipped) && t->client == NULL))
			continue;
		/* one of Waymaker's that cannot work on this computer (no Bluetooth adapter, no battery) */
		info = WMDockAppFind(t->command ? t->command : t->name);
		if (info && WMDockAppCheck(info, &why) != WMDockAppAvailable) {
			wlr_log(WLR_INFO, "dock: %s not started: %s", info->program, why ? why : "");
			continue;
		}
		launch(t);
	}
}

/* the tile is shown now (the Dock's not collapsed, the Workspaces Dock's on this workspace...) */
static bool tile_shown(struct tile *t)
{
	bool clipShown = clip_enabled() && !clip_collapsed();

	int x, y;

	if (!layout_place(t, &x, &y))
		return false;	/* scrolled out of sight */
	return (t->main && !(joined() && dock.allHidden)) ||
		(t->docked && !dock.collapsed && !(joined() && dock.allHidden)) ||
		(in_clip_now(t) && clipShown) ||
		(!t->docked && !t->clipped);
}

/* where a tile is when its dock is shown (a hidden dock comes back there) */
static void tile_home(struct tile *t, int *x, int *y)
{
	int i, docked = 0, yard = 0;

	for (i = 0; i < dock.count && dock.tiles[i] != t; i++)
		if (dock.tiles[i]->docked || dock.tiles[i]->main)
			docked++;
		else if (!dock.tiles[i]->clipped)
			yard++;
	if (t->docked || t->main) {
		dock_slot_pos(docked, false, x, y);
	} else if (t->clipped) {
		int vx, vy;

		clip_view(t->cx, t->cy, &vx, &vy);
		clip_home(x, y);
		*x += TILE_SIZE * vx;
		*y += TILE_SIZE * vy;
	} else {
		yard_slot(yard, x, y);
	}
}

/* the places of every tile shown, the Workspaces Dock's own too: what a window opened by a dockapp keeps clear of */
static int tile_boxes(struct wlr_box *boxes, int max)
{
	int i, n = 0;

	if (clip_enabled() && !(joined() && dock.allHidden) && n < max) {
		clip_home(&boxes[n].x, &boxes[n].y);
		boxes[n].width = boxes[n].height = TILE_SIZE;
		n++;
	}
	for (i = 0; i < dock.count && n < max; i++) {
		struct tile *t = dock.tiles[i];

		if (!tile_shown(t))
			continue;
		tile_home(t, &boxes[n].x, &boxes[n].y);
		boxes[n].width = boxes[n].height = TILE_SIZE;
		n++;
	}
	return n;
}

/* a window over the Workspaces Dock or one of its icons shown now: their tiles, not the box around them
 * (the empty inside of an L of dockapps in a corner is free for windows) */
bool dock_clip_covered(void)
{
	struct wlr_box box;
	int i;

	if (dock.server == NULL)
		return false;
	clip_home(&box.x, &box.y);
	box.width = box.height = TILE_SIZE;
	if (hider_window_over(dock.server, &box))
		return true;
	for (i = 0; i < dock.count && !clip_collapsed(); i++) {
		struct tile *t = dock.tiles[i];

		if (!in_clip_now(t) || !t->placed)
			continue;
		tile_home(t, &box.x, &box.y);
		if (hider_window_over(dock.server, &box))
			return true;
	}
	return false;
}

/*
 * The Workspaces Dock in a corner with its icons along both of its sides (an
 * L), hiding along the diagonal: how many cells deep into the corner its
 * icons go, the nearer of its two sides counted (an icon on an arm is 0).
 * sx, sy: +1 when the icons go right of it (down from it), -1 left (up).
 */
int dock_clip_corner_depth(int sx, int sy)
{
	int i, depth = 0;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		int a, b, m;

		if (!in_clip_now(t) || !t->placed)
			continue;
		a = t->cx * sx;
		b = t->cy * sy;
		m = a < b ? a : b;
		if (m > depth)
			depth = m;
	}
	return depth;
}

/* the window at x, y lies inside the area and over no tile */
static bool clear_at(const struct wlr_box *area, const struct wlr_box *boxes, int n, int x, int y, int fw, int fh)
{
	struct wlr_box win = { x, y, fw, fh }, out;
	int i;

	if (x < area->x || y < area->y || x + fw > area->x + area->width || y + fh > area->y + area->height)
		return false;
	for (i = 0; i < n; i++)
		if (wlr_box_intersection(&out, &win, &boxes[i]))
			return false;
	return true;
}

/*
 * A window a dockapp opens (waycalendar's month, waybluetooth's settings):
 * beside its tile, lined up with it, and over no other tile of the docks
 * (the Dock, the Workspaces Dock and its icons, the icon yard): a window
 * over them would hide the ones that dodge windows. First away from the
 * side of the screen the tile is nearest to (to the right of a tile on the
 * left side, under one at the top), slid along that side past the tiles
 * around it (inside the L of a corner); then the other sides, the roomier
 * first. False when no tile of ours owns it; with no clear place, the first
 * side as before (the caller keeps it inside the area).
 */
bool dock_place_near_owner(struct wm_view *view, const struct wlr_box *out, int fw, int fh, int *x, int *y)
{
	enum { RIGHT_OF, LEFT_OF, BELOW, ABOVE };
	const int gap = 8;
	struct wlr_surface *surface = view_surface(view);
	struct wlr_box boxes[MAX_TILES + 1];
	int i;

	for (i = 0; dock.server && i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		int tx, ty, room[4], order[4], s, k, n, best = -1, bx = 0, by = 0;
		long bestScore = 0;

		if (!t->dockapp || t->client == NULL || t->node == NULL || !iconmgr_owns(t->client, surface))
			continue;
		tile_home(t, &tx, &ty);
		n = tile_boxes(boxes, MAX_TILES + 1);
		room[RIGHT_OF] = out->x + out->width - (tx + TILE_SIZE);
		room[LEFT_OF] = tx - out->x;
		room[BELOW] = out->y + out->height - (ty + TILE_SIZE);
		room[ABOVE] = ty - out->y;
		/* the side away from the nearest edge first, then the roomier ones */
		for (s = 0; s < 4; s++)
			order[s] = s;
		for (s = 0; s < 4; s++)
			for (k = s + 1; k < 4; k++)
				if (room[order[k]] > room[order[s]]) {
					int o = order[s];

					order[s] = order[k];
					order[k] = o;
				}
		{
			/* the nearest edge: the side opposite it is the roomiest of its axis */
			int nearest = RIGHT_OF, near = room[LEFT_OF], first;

			if (room[RIGHT_OF] < near) {
				near = room[RIGHT_OF];
				nearest = LEFT_OF;
			}
			if (room[ABOVE] < near) {
				near = room[ABOVE];
				nearest = BELOW;
			}
			if (room[BELOW] < near)
				nearest = ABOVE;
			first = nearest;
			for (s = 0; s < 4 && order[s] != first; s++)
				;
			for (; s > 0; s--)
				order[s] = order[s - 1];
			order[0] = first;
		}
		for (s = 0; s < 4; s++) {
			int side = order[s], ix, iy, fixed[MAX_TILES + 2], slide[2 * MAX_TILES + 8], nf = 0, ns = 0, a, b;
			bool across = side == BELOW || side == ABOVE;	/* slid along x */

			ix = side == RIGHT_OF ? tx + TILE_SIZE + gap : side == LEFT_OF ? tx - fw - gap :
				tx + TILE_SIZE / 2 - fw / 2;
			iy = side == BELOW ? ty + TILE_SIZE + gap : side == ABOVE ? ty - fh - gap : ty;
			if (s == 0) {
				bx = ix;	/* nothing clear: the first side, as before */
				by = iy;
			}
			/* away from the tile: at the gap, or past a tile beyond it */
			fixed[nf++] = across ? iy : ix;
			for (k = 0; k < n; k++) {
				int v = side == RIGHT_OF ? boxes[k].x + boxes[k].width + gap :
					side == LEFT_OF ? boxes[k].x - fw - gap :
					side == BELOW ? boxes[k].y + boxes[k].height + gap : boxes[k].y - fh - gap;

				if ((side == RIGHT_OF || side == BELOW) ? v > fixed[0] : v < fixed[0])
					fixed[nf++] = v;
			}
			/* along it: lined up with the tile, centred, or just past a tile */
			slide[ns++] = across ? ix : iy;
			slide[ns++] = across ? tx : ty;
			slide[ns++] = across ? tx + TILE_SIZE - fw : ty + TILE_SIZE - fh;
			slide[ns++] = across ? out->x : out->y;
			slide[ns++] = across ? out->x + out->width - fw : out->y + out->height - fh;
			for (k = 0; k < n; k++) {
				slide[ns++] = across ? boxes[k].x + boxes[k].width + gap : boxes[k].y + boxes[k].height + gap;
				slide[ns++] = across ? boxes[k].x - fw - gap : boxes[k].y - fh - gap;
			}
			for (a = 0; a < nf; a++)
				for (b = 0; b < ns; b++) {
					int cx = across ? slide[b] : fixed[a], cy = across ? fixed[a] : slide[b];
					long score = (long)s * 1000000L + labs((long)cx - ix) + labs((long)cy - iy);

					if ((best < 0 || score < bestScore) && clear_at(out, boxes, n, cx, cy, fw, fh)) {
						best = side;
						bestScore = score;
						*x = cx;
						*y = cy;
					}
				}
			if (best >= 0)
				break;	/* a clear place on this side: the next ones are worse */
		}
		if (best < 0) {
			*x = bx;
			*y = by;
		}
		return true;
	}
	return false;
}

/* icons stuck to the Workspaces Dock on workspace n (dynamic workspaces keep it) */
bool dock_workspace_has_icons(int n)
{
	int i;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i]->clipped && dock.tiles[i]->workspace == n)
			return true;
	return false;
}

/* Window Maker's DockRaiseLowerKey */
void dock_raise_lower(void)
{
	if (dock.server)
		hider_raise_lower(&dock.hider);
}

/* --- the monitor of new windows ------------------------------------------------------- */

/*
 * Where a docked application's new windows open (its Monitor, set in its
 * tile's menu): Pointer, Primary or a connector; NULL when the tile has no
 * choice of its own (NewWindowMonitor of the preferences then).
 */
const char *dock_window_monitor(struct wm_view *view)
{
	struct tile *t = dock.server ? tile_of_view(view) : NULL;

	return t && t->monitor[0] ? t->monitor : NULL;
}

/* --- the Dock on every monitor (DockMonitor = Every) ----------------------------------- */

/*
 * The Dock itself is on the monitor under the pointer, where it is used:
 * it goes there as soon as the pointer does. The other monitors show a
 * copy of it: each buffer of the Dock (its tiles, the dockapps drawing on
 * them, the Workspaces Dock joined at its head) shown again by a node of
 * our own, as far from that monitor's edge as the Dock is from its own.
 * They follow at every frame what the Dock shows (hiding, fading,
 * bouncing...), changing only what changed, so an idle Dock costs no
 * redraw. The icon yard stays with the Dock.
 */
#define MIRROR_MONITORS 8
#define MIRROR_NODES 160

static struct mirror {
	char name[64];
	struct wlr_scene_tree *over[2];	/* a copy over the Dock's level, and over the icons' (lowered) */
	struct wlr_scene_buffer *nodes[MIRROR_NODES];
} mirrors[MIRROR_MONITORS];
static int nmirrors;
static bool mirrorRedraw;	/* a dockapp drew: its copies too */

static struct wlr_scene_buffer *sources[MIRROR_NODES];
static bool sourceContent[MIRROR_NODES];
static int nsources;

bool dock_every(void)
{
	return strcasecmp(defaults_string("DockMonitor", ""), "Every") == 0;
}

/* a dockapp committed a picture: shown again on the other monitors */
void dock_mirror_redraw(void)
{
	mirrorRedraw = true;
}

static void add_source(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	(void)sx;
	(void)sy;
	if (nsources < MIRROR_NODES) {
		sourceContent[nsources] = data != NULL;
		sources[nsources++] = buffer;
	}
}

static void collect_sources(void)
{
	struct wlr_scene_buffer *clipNode = clip_joined_node();
	int i;

	nsources = 0;
	if (clipNode)
		add_source(clipNode, 0, 0, NULL);
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (!(t->docked || t->main || (t->clipped && clipNode)))
			continue;
		if (t->node)
			add_source(t->node, 0, 0, NULL);
		if (t->content)
			wlr_scene_node_for_each_buffer(&t->content->node, add_source, t);
	}
}

/* the column of the Dock as it would be on a monitor of that area */
static void column_box_on(const struct wlr_box *area, struct wlr_box *box)
{
	struct wlr_box keep = dock.area;

	dock.area = *area;
	column_box(box);
	dock.area = keep;
}

static void mirror_drop(struct mirror *m)
{
	int i;

	for (i = 0; i < 2; i++)
		if (m->over[i])
			wlr_scene_node_destroy(&m->over[i]->node);	/* its nodes with it */
	memset(m, 0, sizeof(*m));
}

/* under server->icons (the Dock lowered under the windows), else over them */
static int level_of(struct wlr_scene_buffer *b)
{
	struct wlr_scene_tree *p;

	for (p = b->node.parent; p; p = p->node.parent)
		if (p == dock.server->icons)
			return 1;
	return 0;
}

/* a node of the copy shows source s moved by dx, dy; only what changed is set */
static void mirror_node(struct mirror *m, int i, struct wlr_scene_buffer *s, int dx, int dy)
{
	struct wlr_scene_tree *level = m->over[level_of(s)];
	struct wlr_scene_buffer *n = m->nodes[i];
	int x, y;
	bool on = wlr_scene_node_coords(&s->node, &x, &y) && s->buffer;

	if (n == NULL) {
		if (!on)
			return;
		n = m->nodes[i] = wlr_scene_buffer_create(level, NULL);
		if (n == NULL)
			return;
	}
	if (!on) {
		if (n->node.enabled) {
			wlr_scene_node_set_enabled(&n->node, false);
			wlr_scene_buffer_set_buffer(n, NULL);	/* the client's buffer let go */
		}
		return;
	}
	if (n->node.parent != level)
		wlr_scene_node_reparent(&n->node, level);
	/* in the order of the sources: a dockapp over its tile */
	if (i > 0 && m->nodes[i - 1] && m->nodes[i - 1]->node.parent == level &&
	    n->node.link.prev != &m->nodes[i - 1]->node.link)
		wlr_scene_node_place_above(&n->node, &m->nodes[i - 1]->node);
	if (n->buffer != s->buffer || (mirrorRedraw && sourceContent[i]))
		wlr_scene_buffer_set_buffer(n, s->buffer);
	if (n->dst_width != s->dst_width || n->dst_height != s->dst_height)
		wlr_scene_buffer_set_dest_size(n, s->dst_width, s->dst_height);
	if (memcmp(&n->src_box, &s->src_box, sizeof(s->src_box)) != 0)
		wlr_scene_buffer_set_source_box(n, &s->src_box);
	if (n->transform != s->transform)
		wlr_scene_buffer_set_transform(n, s->transform);
	if (n->opacity != s->opacity)
		wlr_scene_buffer_set_opacity(n, s->opacity);
	if (n->filter_mode != s->filter_mode)
		wlr_scene_buffer_set_filter_mode(n, s->filter_mode);
	if (n->node.x != x + dx || n->node.y != y + dy)
		wlr_scene_node_set_position(&n->node, x + dx, y + dy);
	if (!n->node.enabled)
		wlr_scene_node_set_enabled(&n->node, true);
}

/* the copies follow the Dock (at every frame of a monitor) */
void dock_mirror_sync(void)
{
	struct wm_output *o;
	struct wlr_box col;
	int k = 0, i, j;

	if (dock.server == NULL || (nmirrors == 0 && !dock_every()))
		return;
	if (dock_every() && !dock_disabled()) {
		collect_sources();
		column_box(&col);
		wl_list_for_each_reverse(o, &dock.server->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			struct wlr_box area, there;
			struct mirror *m;

			if (k >= MIRROR_MONITORS || !w->enabled || strcmp(w->name, dock.monitor) == 0)
				continue;
			wlr_output_layout_get_box(dock.server->output_layout, w, &area);
			if (wlr_box_empty(&area))
				continue;
			/* this monitor's copy, kept in its slot while the monitors stay */
			m = &mirrors[k];
			if (strcmp(m->name, w->name) != 0) {
				mirror_drop(m);
				snprintf(m->name, sizeof(m->name), "%s", w->name);
			}
			if (m->over[0] == NULL) {
				m->over[0] = wlr_scene_tree_create(dock.server->dock->node.parent);
				m->over[1] = wlr_scene_tree_create(dock.server->icons->node.parent);
				if (m->over[0] == NULL || m->over[1] == NULL) {
					mirror_drop(m);
					continue;
				}
				wlr_scene_node_place_above(&m->over[0]->node, &dock.server->dock->node);
				wlr_scene_node_place_above(&m->over[1]->node, &dock.server->icons->node);
			}
			column_box_on(&area, &there);
			for (i = 0; i < nsources; i++)
				mirror_node(m, i, sources[i], there.x - col.x, there.y - col.y);
			for (j = nsources; j < MIRROR_NODES; j++)
				if (m->nodes[j] && m->nodes[j]->node.enabled) {
					wlr_scene_node_set_enabled(&m->nodes[j]->node, false);
					wlr_scene_buffer_set_buffer(m->nodes[j], NULL);
				}
			k++;
		}
	}
	/* the monitors gone, or the Dock on one monitor again */
	for (i = k; i < nmirrors; i++)
		mirror_drop(&mirrors[i]);
	nmirrors = k;
	mirrorRedraw = false;
}

/* DockMonitor = Every: the Dock goes at once to the monitor the pointer is on (not while held) */
void dock_every_follow(double lx, double ly)
{
	const char *name;

	if (dock.server == NULL || !dock_every() || dock_held() || (dock.menu && WMIsMenuVisible(dock.menu)))
		return;
	name = monitor_at(dock.server, lx, ly, NULL);
	if (name && strcmp(name, dock.monitor) != 0)
		dock_go_to(name);
}
