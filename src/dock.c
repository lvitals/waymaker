/*
 * dock.c -- the Dock and the appicons of Window Maker (dock.c, appicon.c)
 *
 * The main tile of Waymaker and the applications kept in the dock, 64x64
 * tiles on Window Maker's grid, at first a column down the right edge of its
 * monitor (DockMonitor, hider.c), above the windows (maximized windows leave
 * its column free). As the Workspaces Dock (the Clip), an icon sticks beside
 * the main tile or beside another icon, on any of its four sides; dragged by
 * its main tile, the dock goes near a side of the screen and is fixed to it,
 * or anywhere and is free (Position: Left, Right, Top, Bottom, Free). The
 * Workspaces Dock put beside it joins it, in that cell, as one of its icons:
 * it goes and hides with the Dock; carried away it is on its own again.
 * An application that is not running shows Window Maker's three dots. A click on a tile brings the
 * application's windows forward (back from miniaturized, one after another
 * on more clicks), or starts it when none is open; the middle button starts
 * another instance; the right button has a menu (start, keep in or remove
 * from the dock, close its windows, and how the dock behaves). The main tile
 * runs its command (DockMainCommand: WPrefs about), or opens the main menu
 * (the root menu) beside it, toward the inside of the screen (DockMainAction
 * Menu); its icon is DockMainIcon's when given; its right button, the dock's
 * menu.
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
 *   { Dock = { Position = "960,0"; Edge = Right; Applications = ( { Name = "wmfiles"; Position = "0,1"; }, ... ); }; }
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
#define SNAP 24	/* this near a side, the Dock dragged: fixed to it */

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
	bool sunk;	/* pressed: drawn sunk in (the main tile, until its click is done) */
	struct timespec launched;
	int painted;	/* flags of the buffer shown; -1: none */
	int paintedSize;	/* and its size */
	unsigned paints;	/* how many times painted (its copies on the other monitors follow) */
	struct wlr_scene_buffer *node;
	/* a dockapp (zwlmaker_icon_manager_v1, iconmgr.c): its surface on the tile */
	bool dockapp;
	bool autolaunch;	/* started with the session (Window Maker's AutoLaunch) */
	/* where its new windows open (Monitor of its entry): Pointer, Primary or a connector;
	 * "": as NewWindowMonitor of the preferences says */
	char monitor[128];
	struct icon *client;	/* the program's icon while it runs */
	struct wlr_scene_tree *content;	/* its surface, kept over the tile (follow) */
	int contentWidth, contentTile;	/* its width as it last drew itself, and the size of the tile it did for */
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
	int edge;	/* the side it is fixed to: EDGE_LEFT, EDGE_RIGHT (at first), EDGE_TOP, EDGE_BOTTOM; EDGE_NONE: free */
	int px, py;	/* where its main tile was put on its monitor (free, or dragged along its side) */
	int align;	/* ALIGN_START, ALIGN_CENTER, ALIGN_END of that side; ALIGN_FREE: at px, py (dragged) */
	int x0, y0, x1, y1;	/* the cells it takes shown, its main tile at 0,0 (joined, the Workspaces Dock's too) */
	bool joined;	/* the Workspaces Dock joined to it: placed, hidden and shown together */
	int joinCx, joinCy;	/* joined, the cell of its grid the Workspaces Dock is in (as one of its icons) */
	bool allHidden;	/* joined, everything gone into the Workspaces Dock (its double click) */
	bool collapsed;	/* its icons hidden (a double click on the main tile) */
	bool taking, takeMoved;	/* the main tile pressed: maybe the dock moved */
	int takeEdge;	/* the side it was on when pressed: the windows make room once it is put down on another */
	char takeMonitor[64];	/* and the monitor */
	struct touch_hold takeHold;	/* pressed with a finger: held before it moves */
	int takeX, takeY, takeDx, takeDy;
	int carryOffX, carryOffY;	/* carried: over the side to the next monitor (carry_offset) */
	long lastMainClick;	/* ms */
	struct wl_event_source *clickTimer;	/* the main tile's single click, unless a double one */
	struct tile *carried;	/* being dragged: the others make room for it */
	int pushGrid, pushCell, pushDx, pushDy;	/* the cell of a dock it goes to (G_DOCK, G_CLIP), which way the icons there go */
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

	/* a splash (its type, NoAppIcon): no icon of its own, nor its application's running */
	if (attributes_no_appicon(view) || (view->xsurface && !xwayland_app_window(view)))
		return NULL;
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
static void put_with_docked(void);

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

/* the icon a tile shows; the main tile's: DockMainIcon (an icon name or a file), NULL: its logo */
static const char *tile_icon_of(struct tile *t)
{
	const char *chosen;

	if (!t->main)
		return t->icon;
	chosen = defaults_string("DockMainIcon", "");
	return *chosen ? chosen : NULL;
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

static void dock_place(int *px, int *py);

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
		if (t->placed) {
			/* its cell beside its dock */
			snprintf(ws, sizeof(ws), "%d,%d", t->cx, t->cy);
			put(app, "Position", WMCreatePLString(ws));
		}
		if (t->clipped) {
			snprintf(ws, sizeof(ws), "%d", t->workspace);
			put(app, "Workspace", WMCreatePLString(ws));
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
		{
			int px, py;

			px = dock.px;
			py = dock.py;
			if (dock.area.width > 0)
				dock_place(&px, &py);	/* where it is, as kept inside its monitor */
			snprintf(pos, sizeof(pos), "%d,%d", px, py);
		}
		put(d, "Position", WMCreatePLString(pos));
		put(d, "Edge", WMCreatePLString(edge_name(dock.edge)));
		put(d, "Align", WMCreatePLString(dock.align == ALIGN_START ? "Start" : dock.align == ALIGN_CENTER ? "Center" :
						   dock.align == ALIGN_END ? "End" : "Free"));
		put(d, "Collapsed", WMCreatePLString(dock.collapsed ? "YES" : "NO"));
		put(d, "JoinedToClip", WMCreatePLString(dock.joined ? "YES" : "NO"));
		snprintf(pos, sizeof(pos), "%d,%d", dock.joinCx, dock.joinCy);
		put(d, "ClipCell", WMCreatePLString(pos));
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

/*
 * The docked tiles kept without a cell (before the Dock had a grid, and the
 * first ones): one after another along its side, after its main tile, in
 * their order, as they were.
 */
static void line_up_docked(void)
{
	bool across = dock.edge == EDGE_TOP || dock.edge == EDGE_BOTTOM;
	int i, j, k = 1;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];
		bool taken = true;

		if (!t->docked || t->main || t->placed)
			continue;
		for (; taken && k <= 31; k++) {
			taken = false;
			for (j = 0; j < dock.count; j++)
				if (dock.tiles[j]->docked && dock.tiles[j]->placed &&
				    dock.tiles[j]->cx == (across ? k : 0) && dock.tiles[j]->cy == (across ? 0 : k))
					taken = true;
			if (!taken) {
				t->cx = across ? k : 0;
				t->cy = across ? 0 : k;
				t->placed = true;
			}
		}
	}
}

static void load(void)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *d, *apps;
	int i;

	free(path);
	d = get(state, "Dock");
	{
		WMPropList *v = get(d, "Along"), *pos = get(d, "Position");
		bool hasAlong = v && WMIsPLString(v);
		int along = hasAlong ? atoi(WMGetFromPLString(v)) : 0;

		if (hasAlong)
			dock.align = ALIGN_FREE;	/* dragged there before Align was kept */
		v = get(d, "Align");
		if (v && WMIsPLString(v)) {
			const char *s = WMGetFromPLString(v);

			dock.align = strcasecmp(s, "Start") == 0 ? ALIGN_START : strcasecmp(s, "Center") == 0 ? ALIGN_CENTER :
				strcasecmp(s, "End") == 0 ? ALIGN_END : ALIGN_FREE;
		}
		v = get(d, "Edge");
		dock.edge = edge_from_name(v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL, EDGE_RIGHT);
		/* its main tile on its monitor; kept before as how far along its side (Along) */
		if (pos && WMIsPLString(pos))
			sscanf(WMGetFromPLString(pos), "%d,%d", &dock.px, &dock.py);
		else if (dock.edge == EDGE_TOP || dock.edge == EDGE_BOTTOM)
			dock.px = along;
		else
			dock.py = along;
		v = get(d, "Collapsed");
		dock.collapsed = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
		v = get(d, "JoinedToClip");
		dock.joined = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
		/* the cell of the Dock the Workspaces Dock is joined in; before, always at its head */
		dock.joinCx = dock.edge == EDGE_TOP || dock.edge == EDGE_BOTTOM ? -1 : 0;
		dock.joinCy = dock.joinCx ? 0 : -1;
		v = get(d, "ClipCell");
		if (v && WMIsPLString(v) && sscanf(WMGetFromPLString(v), "%d,%d", &dock.joinCx, &dock.joinCy) == 2 &&
		    dock.joinCx == 0 && dock.joinCy == 0)
			dock.joinCy = -1;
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
					command = get(app, "Position");
					t->placed = command && WMIsPLString(command) &&
						sscanf(WMGetFromPLString(command), "%d,%d", &t->cx, &t->cy) == 2 &&
						(t->cx || t->cy);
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
	line_up_docked();
	if (state)
		WMReleasePropList(state);
}

/* --- the tiles on the screen ---------------------------------------------------- */

/*
 * The size of the tiles: each monitor may have its own, for every dock on it
 * (MonitorIconSizes, by the monitor's identity as Displays names it):
 *
 *   MonitorIconSizes = { "Dell U2720Q 123" = 96; };
 *
 * A dock that comes to a monitor (dragged, the one it was on unplugged)
 * takes the size of that monitor; none said for it: IconSize. The icon yard
 * is as the Dock, on its monitor.
 */
static int dockSize = 64;
#define TILE_SIZE dockSize	/* in this file: the Dock's and the yard's; grid_size() for either dock */

static bool joined(void);
static void layout(void);
static bool animations(void);
static void paint(struct tile *t);
static struct size_glide glideSize;	/* the Dock carried onto a monitor with another size */
static struct wl_event_source *glideSizeTimer;
static double carryX, carryY;	/* where the pointer has it */

static long glide_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

void size_glide_begin(struct size_glide *g, int from, int to, int holdX, int holdY)
{
	g->on = true;
	g->from = from;
	g->to = to;
	g->holdX = holdX;
	g->holdY = holdY;
	g->start = glide_ms();
}

int size_glide_step(struct size_glide *g, int *holdX, int *holdY)
{
	double left = 1.0 - (double)(glide_ms() - g->start) / SIZE_GLIDE_MS;
	int size = g->to;

	if (g->on && left > 0.0)
		size = g->to - (int)lround((g->to - g->from) * left * left * left);	/* slower as it arrives */
	else
		g->on = false;
	*holdX = g->holdX * size / g->from;
	*holdY = g->holdY * size / g->from;
	return size;
}

bool dock_resizing(void)
{
	return glideSize.on;
}

/* its size is on its way to another one: its picture is scaled meanwhile */
static bool tile_resizing(const struct tile *t)
{
	return t->clipped && !joined() ? clip_resizing() : glideSize.on;
}

bool dock_paint_stale(void)
{
	int i;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t->node && t->node->node.enabled && !tile_resizing(t) && t->paintedSize != dock_size_of_tile(t)) {
			paint(t);
			return true;
		}
	}
	return false;
}

/* a frame of it; then the tiles painted at the new size, one each time: the pointer never waits for them all */
static int glide_size_step(void *data)
{
	(void)data;
	if (dock.server == NULL || !dock.taking || !dock.takeMoved) {
		glideSize.on = false;	/* put down: laid out and painted there */
		return 0;
	}
	if (glideSize.on) {
		dockSize = size_glide_step(&glideSize, &dock.takeDx, &dock.takeDy);
		dock_motion(dock.server, carryX, carryY);
	} else if (!dock_paint_stale()) {
		return 0;
	}
	wl_event_source_timer_update(glideSizeTimer, 16);
	return 0;
}

static int clamp_size(int size)
{
	return size < 24 ? 24 : size > 256 ? 256 : size;
}

/* what MonitorIconSizes says for a monitor, 0: nothing */
static int size_said(const char *connector)
{
	WMPropList *all = defaults_get("MonitorIconSizes"), *v;
	char id[256];
	int size;

	if (dock.server == NULL || *connector == 0)
		return 0;
	monitor_identity(dock.server, connector, id, sizeof(id));
	v = get(all, id);
	if (v == NULL)
		v = get(all, connector);
	if (v && WMIsPLDictionary(v))	/* as it was once, a size for each dock: { Dock = 96; Clip = 64; } */
		v = get(v, "Dock") ? get(v, "Dock") : get(v, "Clip");
	size = v && WMIsPLString(v) ? atoi(WMGetFromPLString(v)) : 0;
	return size > 0 ? clamp_size(size) : 0;
}

int tile_size_on(const char *connector)
{
	int size = size_said(connector);

	return size > 0 ? size : clamp_size(defaults_int("IconSize", 64));
}

int dock_tile_size(void)
{
	return dockSize;
}

int dock_size_of_tile(const struct tile *t)
{
	return t && t->clipped ? clip_tile_size() : dockSize;
}

/* the docks as large as the monitors they are on have them */
static void measure(void)
{
	int size = dockSize;

	if (dock.server == NULL || dock.monitor[0] == 0)
		return;
	if (!clip_carried())	/* (the Dock does not change while the Workspaces Dock goes by) */
		size = tile_size_on(dock.monitor);
	if (dock.taking && dock.takeMoved && animations()) {
		if (size != (glideSize.on ? glideSize.to : dockSize)) {
			if (glideSizeTimer == NULL)
				glideSizeTimer = wl_event_loop_add_timer(wl_display_get_event_loop(dock.server->display),
									 glide_size_step, NULL);
			if (glideSizeTimer) {
				size_glide_begin(&glideSize, dockSize, size, dock.takeDx, dock.takeDy);
				wl_event_source_timer_update(glideSizeTimer, 16);
			}
		}
		if (glideSize.on)
			size = dockSize;	/* glide_size_step takes it there */
	} else {
		glideSize.on = false;
	}
	if (size != dockSize) {
		if (dock.taking) {
			/* carried: taken at the same point of its main tile */
			dock.takeDx = dock.takeDx * size / dockSize;
			dock.takeDy = dock.takeDy * size / dockSize;
		}
		dockSize = size;
	}
	clip_measure();
}

/* IconSize or MonitorIconSizes read again: the docks placed again at their sizes */
void tile_size_update(void)
{
	if (dock.server == NULL)
		return;
	layout();
	if (dock_every())
		view_arrange_maximized(dock.server);	/* the copies' sizes on the other monitors */
}

static struct tile *tile_of_view(struct wm_view *view);
static int tile_corners(const struct tile *t);

static int tile_flags(struct tile *t)
{
	int flags = 0;

	if (t->hover)
		flags |= TILE_HOVER;
	if (t->launching || t->sunk)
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
	flags |= tile_corners(t);	/* the dock's ends, rounded in the soft look */
	return flags;
}

/* its picture as large as its tile is now, whatever size it was painted at */
static void scale_tile(struct tile *t)
{
	int size = dock_size_of_tile(t);

	if (size == t->paintedSize)
		size = 0;	/* the picture's own */
	wlr_scene_buffer_set_dest_size(t->node, size, size);
}

static void paint(struct tile *t)
{
	int flags = tile_flags(t), size = dock_size_of_tile(t);
	struct wlr_buffer *buffer;

	/* a running dockapp draws its own picture on the bare tile */
	if (t->content)
		flags |= TILE_NO_ICON;
	if (t->node && t->paintedSize > 0 && tile_resizing(t))
		size = t->paintedSize;	/* scaled until it has its new size (scale_tile) */
	if (t->node && t->painted == flags && t->paintedSize == size)
		return;
	buffer = frame_tile_buffer(t->content ? "" : tile_icon_of(t), flags, size);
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
	t->paintedSize = size;
	t->paints++;
	scale_tile(t);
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

/* the first of a dockapp's surfaces: its own */
static void content_width(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(buffer);
	int *w = data;

	(void)sx;
	(void)sy;
	if (s && *w == 0)
		*w = s->surface->current.width;
}

/* a dockapp's surface as large as its tile while that grows or shrinks, and until the dockapp,
 * told its new size at the end, has drawn itself at it */
static void scale_content(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(buffer);
	const struct tile *t = data;
	int w, h;

	(void)sx;
	(void)sy;
	if (s == NULL || t->paintedSize <= 0)
		return;
	w = s->surface->current.width;
	h = s->surface->current.height;
	if (t->contentTile > 0 && t->contentTile != dock_size_of_tile(t)) {
		w = w * dock_size_of_tile(t) / t->contentTile;
		h = h * dock_size_of_tile(t) / t->contentTile;
	}
	if (w > 0 && h > 0)
		wlr_scene_buffer_set_dest_size(buffer, w, h);
}

static void follow(struct tile *t)
{
	struct wlr_scene_node *n, *c;
	int off, width = 0;

	if (t->content == NULL || t->node == NULL)
		return;
	n = &t->node->node;
	c = &t->content->node;
	off = (dock_size_of_tile(t) - iconmgr_content_size(dock_size_of_tile(t))) / 2;
	if (c->parent != n->parent)
		wlr_scene_node_reparent(c, n->parent);
	wlr_scene_node_place_above(c, n);
	wlr_scene_node_set_position(c, n->x + off, n->y + off);
	wlr_scene_node_set_enabled(c, n->enabled);
	wlr_scene_node_for_each_buffer(c, set_buffer_opacity, &t->node->opacity);
	wlr_scene_node_for_each_buffer(c, content_width, &width);
	if (width != t->contentWidth || t->contentTile == 0) {
		/* it drew itself at another size: the one its tile has (growing or shrinking: had) */
		t->contentWidth = width;
		t->contentTile = tile_resizing(t) && t->paintedSize > 0 ? t->paintedSize : dock_size_of_tile(t);
	}
	wlr_scene_node_for_each_buffer(c, scale_content, t);
}

static void follow_all(void)
{
	int i;

	for (i = 0; i < dock.count; i++)
		follow(dock.tiles[i]);
}

static bool moving(struct tile *t);

static bool in_yard(const struct tile *t);
static int run_count(void);
static int yard_edge(void);
static bool yard_over_windows(void);
static void yard_distance(void);

static bool carrying(int g);

/* its icons in a column down a side (or free), else in a row along the top or the bottom */
static bool vertical(void)
{
	return dock.edge != EDGE_TOP && dock.edge != EDGE_BOTTOM;
}

static bool joined(void)
{
	return dock.joined && clip_enabled();
}

/* the size of the tiles of that dock's grid */
static int grid_size(int g)
{
	return g == 0 || joined() ? dockSize : clip_tile_size();	/* 0: G_DOCK */
}

/* the Dock on the screen: not disabled, not gone into the Workspaces Dock joined to it */
static bool dock_on(void)
{
	return dock.server && !dock_disabled() && !(joined() && dock.allHidden);
}

/*
 * The two docks' grids (Window Maker's grid of tiles): the Dock's icons in
 * cells around its main tile, the Workspaces Dock's around it (each
 * workspace its own), the dock's own tile at 0,0. An icon sticks beside the
 * dock's tile or beside another icon of it, on any of the four sides. The
 * cells of one dock are never over the other's.
 *
 * More icons than the screen holds along a way: they scroll, a tile at a
 * time, under the wheel or the touchpad, and on their own while a tile is
 * carried toward the ones out of sight. Each of the four arms of a dock
 * (right, left, down, up of it: an icon is in the arm of the way it is
 * furthest from it) scrolls on its own, along the way of that arm. A small
 * mark at the edge of the last tile shown, toward the ones out of sight, says
 * there are more; the tiles keep their look.
 */
enum { G_DOCK, G_CLIP };

#define CELL(cx, cy) (((cx) + 32) * 64 + ((cy) + 32))	/* a cell of a dock's grid as one number */
#define CELL_X(c) ((c) / 64 - 32)
#define CELL_Y(c) ((c) % 64 - 32)
#define MAX_CELL 31	/* the grid holds -32 to 31: icons out of sight along the line scroll in */

static const int armDir[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };

static struct {
	int arm[2][4];	/* cells the icons of each arm of each dock are scrolled toward it */
	double sum;	/* the wheel's or the touchpad's motion not yet a tile */
	struct wl_event_source *timer;	/* scrolls on while a tile is carried at the end */
	int want, wantGrid, wantArm;	/* that way (-1, 1; 0 none), that arm of that dock */
	struct wlr_scene_tree *marks[16];	/* two for each arm of each dock */
	int markKey[16];	/* the way and the opacity each was drawn with */
	/* DockScrollMarks = Hover: the pointer over the Dock [0] or the Workspaces Dock [1], since when
	 * (ms: the marks come in, nudging toward the tiles out of sight) */
	bool over[2];
	long since[2];
	long left[2];	/* since when the pointer left it (0: over it): the marks go out */
	struct wl_event_source *animTimer;
} scroll;

static void update_marks(void);
static void carry_scroll(int x, int y);

/* stuck to the Workspaces Dock, shown on this workspace */
static bool in_clip_now(const struct tile *t)
{
	return t->clipped && t->workspace == workspace_current();
}

/* an icon of that dock's grid: the Dock's, or the Workspaces Dock's on this workspace */
static bool in_grid(int g, const struct tile *t)
{
	return g == G_DOCK ? t->docked && !t->main : in_clip_now(t);
}

/* the icons of that dock are shown (not hidden by a double click, the dock there) */
static bool grid_shown(int g)
{
	return g == G_DOCK ? dock_on() && !dock.collapsed : clip_enabled() && !clip_collapsed();
}

/* the cell of the Dock's grid the Workspaces Dock takes when joined from the menu, or put over
 * the main tile: before the main tile along its side */
static void head_cell(int *cx, int *cy)
{
	*cx = vertical() ? 0 : -1;
	*cy = vertical() ? -1 : 0;
}

/*
 * Joined, the Workspaces Dock is one of the Dock's cells, any of them, as an
 * icon of it (the Dock the first, it the second): it goes with the Dock,
 * hides with it; carried away it is on its own again, with its own icons.
 */
static void join_cell(int *cx, int *cy)
{
	*cx = dock.joinCx;
	*cy = dock.joinCy;
}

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

/* an icon in that cell of a dock's grid */
static struct tile *grid_tile_at(int g, int cx, int cy, struct tile *except)
{
	int i;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t != except && t->placed && in_grid(g, t) && t->cx == cx && t->cy == cy)
			return t;
	}
	return NULL;
}

/* the Workspaces Dock joined is in that cell of the Dock's grid */
static bool join_at(int g, int cx, int cy)
{
	return g == G_DOCK && joined() && cx == dock.joinCx && cy == dock.joinCy;
}

/* an icon in that cell, or the Workspaces Dock joined there: either goes out of the way of one carried */
static bool grid_taken(int g, int cx, int cy, struct tile *except)
{
	return grid_tile_at(g, cx, cy, except) != NULL || join_at(g, cx, cy);
}

/* the Workspaces Dock joined is in the line pushed out of the way of the tile carried */
static bool join_pushed(void)
{
	int cx, cy, k;

	if (dock.pushGrid != G_DOCK || dock.pushCell < 0 || (dock.pushDx == 0 && dock.pushDy == 0) || !joined())
		return false;
	cx = CELL_X(dock.pushCell);
	cy = CELL_Y(dock.pushCell);
	for (k = 0; k <= MAX_CELL * 2 && grid_taken(G_DOCK, cx, cy, dock.carried); k++) {
		if (join_at(G_DOCK, cx, cy))
			return true;
		cx += dock.pushDx;
		cy += dock.pushDy;
	}
	return false;
}

/* the cells the Dock's icons are kept in (not scrolled), and the Workspaces Dock's joined to it */
static void dock_cells(int *x0, int *y0, int *x1, int *y1)
{
	int i, hx, hy;

	*x0 = *y0 = *x1 = *y1 = 0;
	if (joined()) {
		join_cell(&hx, &hy);
		*x0 = hx < *x0 ? hx : *x0;
		*y0 = hy < *y0 ? hy : *y0;
		*x1 = hx > *x1 ? hx : *x1;
		*y1 = hy > *y1 ? hy : *y1;
	}
	if (dock.collapsed)
		return;
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (!t->docked || t->main || !t->placed || t == dock.carried)
			continue;
		*x0 = t->cx < *x0 ? t->cx : *x0;
		*y0 = t->cy < *y0 ? t->cy : *y0;
		*x1 = t->cx > *x1 ? t->cx : *x1;
		*y1 = t->cy > *y1 ? t->cy : *y1;
	}
}

static int clamp_int(int v, int lo, int hi)
{
	return v > hi ? hi : v < lo ? lo : v;
}

/*
 * Where the main tile of the Dock is when shown, on a monitor of that area, its tiles of that size:
 * free, where it was put (dock.px, dock.py); fixed to a side, against it, at
 * the start, the center or the end of that side (its icons along the side
 * counted) or where it was dragged along it. Always on the screen.
 */
static void dock_home_on(const struct wlr_box *a, int size, int *x, int *y)
{
	int x0, y0, x1, y1, px = dock.px, py = dock.py, lo, hi, along, length, cells;
	bool v = vertical();

	dock_cells(&x0, &y0, &x1, &y1);
	length = v ? a->height : a->width;
	cells = length / size > 1 ? length / size : 1;
	lo = clamp_int(v ? y0 : x0, -(cells - 1), 0);
	hi = clamp_int(v ? y1 : x1, 0, cells - 1);
	if (dock.edge != EDGE_NONE) {
		switch (dock.align) {
		case ALIGN_START:
			along = -lo * size;
			break;
		case ALIGN_CENTER:
			along = (length - size * (hi - lo + 1)) / 2 - lo * size;
			break;
		case ALIGN_END:
			along = length - size * (hi + 1);
			break;
		default:
			/* where it was put: its main tile there, its icons turned to show (ArrangeDockIcons) */
			along = v ? py : px;
			break;
		}
		if (v) {
			py = along;
			px = dock.edge == EDGE_LEFT ? 0 : a->width - size;
		} else {
			px = along;
			py = dock.edge == EDGE_TOP ? 0 : a->height - size;
		}
	}
	*x = a->x + clamp_int(px, 0, a->width - size);
	*y = a->y + clamp_int(py, 0, a->height - size);
}

static void dock_home(int *x, int *y)
{
	dock_home_on(&dock.area, TILE_SIZE, x, y);
}

/* where the dock's own tile is when shown */
static void grid_home(int g, int *x, int *y)
{
	if (g == G_DOCK)
		dock_home(x, y);
	else
		clip_home(x, y);
}

/* the monitor the dock is on */
static void grid_area(int g, struct wlr_box *box)
{
	if (g == G_DOCK)
		*box = dock.area;
	else
		clip_monitor_area(box);
}

/* a tile of size a at x, y and one of size b at ox, oy cover each other */
static bool tiles_meet(int x, int y, int a, int ox, int oy, int b)
{
	return x < ox + b && ox < x + a && y < oy + b && oy < y + a;
}

/*
 * A tile at x, y would be over the other dock (than g): its own tile or one
 * of the cells its icons are kept in (not scrolled: what a dock's room is
 * measured with, never from where the other's icons are shown).
 */
static bool other_dock_at(int g, int x, int y)
{
	int o = g == G_DOCK ? G_CLIP : G_DOCK, hx, hy, i, size = grid_size(g), other = grid_size(o);

	if (o == G_DOCK ? !dock_on() : !clip_enabled())
		return false;
	/* the Workspaces Dock carried takes no cell: it goes over the Dock, joined if put down there */
	if (o == G_CLIP && clip_carried())
		return false;
	if (carrying(g) || carrying(G_DOCK))
		return false;	/* the Dock carried, as well */
	grid_home(o, &hx, &hy);
	if (tiles_meet(x, y, size, hx, hy, other))
		return true;
	if (!grid_shown(o))
		return false;
	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t == dock.carried || !t->placed || !in_grid(o, t))
			continue;
		if (tiles_meet(x, y, size, hx + other * t->cx, hy + other * t->cy, other))
			return true;
	}
	return false;
}

/* the cell is on the screen where the dock is shown */
static bool cell_on_screen(int g, int cx, int cy)
{
	int hx, hy, x, y, size = grid_size(g);
	struct wlr_box area;

	grid_area(g, &area);
	grid_home(g, &hx, &hy);
	x = hx + size * cx;
	y = hy + size * cy;
	return x >= area.x && y >= area.y && x + size <= area.x + area.width &&
		y + size <= area.y + area.height;
}

static int arm_of(int cx, int cy);
static int arm_distance(int arm, int cx, int cy);

/*
 * Joined, the Workspaces Dock's icons on the Dock's line, right after it, in
 * the way of its arm (out from the main tile): how many there are now (none
 * when its icons are hidden), and that way (-1: on the main tile, none).
 */
static int join_line_length(void)
{
	int i, n = 0;

	if (!joined() || !grid_shown(G_CLIP))
		return 0;
	for (i = 0; i < dock.count; i++)
		if (in_clip_now(dock.tiles[i]) && dock.tiles[i]->placed && dock.tiles[i] != dock.carried)
			n++;
	return n;
}

/* the Workspaces Dock joined or one of its icons on the Dock's line takes that cell of the Dock's grid */
static bool join_line_at(int cx, int cy)
{
	int arm = arm_of(dock.joinCx, dock.joinCy), d;

	if (!joined())
		return false;
	if (cx == dock.joinCx && cy == dock.joinCy)
		return true;
	if (arm < 0)
		return false;
	d = arm_distance(arm, cx - dock.joinCx, cy - dock.joinCy);
	return d >= 1 && d <= join_line_length() && cx == dock.joinCx + d * armDir[arm][0] &&
	       cy == dock.joinCy + d * armDir[arm][1];
}

/* the cell is over the other dock */
static bool cell_of_other(int g, int cx, int cy)
{
	int hx, hy;

	/* joined, the Workspaces Dock and its icons are on the Dock's line (never over the Dock's icons) */
	if (g == G_DOCK && joined())
		return join_line_at(cx, cy);
	grid_home(g, &hx, &hy);
	return other_dock_at(g, hx + grid_size(g) * cx, hy + grid_size(g) * cy);
}

/*
 * That dock carried by the pointer: it goes as one piece, its icons as they
 * are around its tile (over the other dock, from one monitor to the next, out
 * of the screen), and settles where it is put down (smart_arrange).
 */
static bool carrying(int g)
{
	return g == G_DOCK ? dock.taking && dock.takeMoved : clip_moving();
}

/* beside the dock's tile or beside an icon stuck to it, on any of the four sides */
static bool cell_attached(int g, int cx, int cy, struct tile *except)
{
	int k;

	for (k = 0; k < 4; k++) {
		int nx = cx + armDir[k][0], ny = cy + armDir[k][1];

		if ((nx == 0 && ny == 0) || grid_taken(g, nx, ny, except))
			return true;
	}
	return false;
}

/* --- the icons scrolled along the arms of the docks ------------------------------------ */

/* the arm of a dock a cell is in (0 right, 1 left, 2 down, 3 up); -1 the dock's tile itself */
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

/* the cells on the screen along an arm, from the dock's tile, up to the other dock */
static int arm_room(int g, int arm)
{
	int k;

	for (k = 1; k <= MAX_CELL; k++) {
		int cx = k * armDir[arm][0], cy = k * armDir[arm][1];

		/* (the Workspaces Dock joined and its icons are on the Dock's line: the arm goes on past them) */
		if (!cell_on_screen(g, cx, cy) || (cell_of_other(g, cx, cy) && !(g == G_DOCK && join_line_at(cx, cy))))
			break;
	}
	return k - 1;
}

/* how far the icons of an arm reach, one more while a tile is carried (a place for it at the end) */
static int arm_reach(int g, int arm)
{
	int i, reach = 0;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t == dock.carried || !in_grid(g, t) || !t->placed || arm_of(t->cx, t->cy) != arm)
			continue;
		if (arm_distance(arm, t->cx, t->cy) > reach)
			reach = arm_distance(arm, t->cx, t->cy);
	}
	/* joined, the Workspaces Dock and its icons on the Dock's line: that arm reaches past them too */
	if (g == G_DOCK && joined() && arm_of(dock.joinCx, dock.joinCy) == arm &&
	    arm_distance(arm, dock.joinCx, dock.joinCy) + join_line_length() > reach)
		reach = arm_distance(arm, dock.joinCx, dock.joinCy) + join_line_length();
	return reach + (dock.carried && reach > 0 ? 1 : 0);
}

static int arm_scroll_max(int g, int arm)
{
	int m;

	if (g == G_CLIP && joined())
		return 0;	/* joined, its icons scroll with the Dock's line */
	m = arm_reach(g, arm) - arm_room(g, arm);
	return m > 0 ? m : 0;
}

static int arm_scrolled(int g, int arm)
{
	int m;

	if (carrying(g))
		return scroll.arm[g][arm];	/* as it was taken */
	m = arm_scroll_max(g, arm);
	if (scroll.arm[g][arm] > m)
		scroll.arm[g][arm] = m;
	if (scroll.arm[g][arm] < 0)
		scroll.arm[g][arm] = 0;
	return scroll.arm[g][arm];
}

/* the cell of the grid where it is shown (its arm scrolled); false when out of sight */
static bool grid_view(int g, int cx, int cy, int *vx, int *vy)
{
	int arm = arm_of(cx, cy), s, d;

	*vx = cx;
	*vy = cy;
	if (g == G_CLIP && joined()) {
		/* on the Dock's line: drawn from the Workspaces Dock where it is shown, seen as that cell
		 * of the Dock's is */
		int dvx, dvy;

		return grid_view(G_DOCK, dock.joinCx + cx, dock.joinCy + cy, &dvx, &dvy);
	}
	if (arm < 0 || (!carrying(g) && arm_scroll_max(g, arm) == 0))
		return true;
	s = arm_scrolled(g, arm);
	*vx = cx - s * armDir[arm][0];
	*vy = cy - s * armDir[arm][1];
	d = arm_distance(arm, *vx, *vy);
	if (carrying(g))
		return d >= 1;	/* one piece: what is out of the screen is cut there */
	return d >= 1 && d <= arm_room(g, arm) && cell_on_screen(g, *vx, *vy);
}

/* the cell of the grid shown at vx, vy */
static void grid_unview(int g, int vx, int vy, int *cx, int *cy)
{
	int arm = arm_of(vx, vy), s = arm < 0 ? 0 : arm_scrolled(g, arm);

	*cx = arm < 0 ? vx : vx + s * armDir[arm][0];
	*cy = arm < 0 ? vy : vy + s * armDir[arm][1];
}

static void dock_origin(int *x, int *y);

/* where the tile of a cell is drawn now (the dock as far out as its hider has it) */
static void grid_cell_pos(int g, int cx, int cy, int *x, int *y)
{
	if (g == G_CLIP) {
		clip_cell_pos(cx, cy, x, y);
		return;
	}
	dock_origin(x, y);
	*x += TILE_SIZE * cx;
	*y += TILE_SIZE * cy;
}

/* where the tile of a cell is drawn, its arm scrolled */
static void grid_cell_shown(int g, int cx, int cy, int *x, int *y)
{
	int vx, vy;

	grid_view(g, cx, cy, &vx, &vy);
	grid_cell_pos(g, vx, vy, x, y);
}

/* a cell for an icon that has none: the next free one in its row or column, on the side
 * of the dock the screen goes on (out of sight when full: they scroll) */
static void give_cell(int g, struct tile *t)
{
	int k, arm = (g == G_DOCK ? !vertical() : clip_horizontal()) ? 0 : 2, cx, cy;

	if (!cell_on_screen(g, armDir[arm][0], armDir[arm][1]) || cell_of_other(g, armDir[arm][0], armDir[arm][1]))
		arm++;	/* against the far edge: the other way */
	for (k = 1; k <= MAX_CELL; k++) {
		cx = k * armDir[arm][0];
		cy = k * armDir[arm][1];
		if (!grid_tile_at(g, cx, cy, t) && !cell_of_other(g, cx, cy)) {
			t->cx = cx;
			t->cy = cy;
			break;
		}
	}
	t->placed = true;
}

/* --- how the Dock hides: as the Workspaces Dock does (clip.c) ------------------------------ */

/* the Dock's place on its monitor (its main tile's, from the monitor's corner) */
static void dock_place(int *px, int *py)
{
	dock_home(px, py);
	*px -= dock.area.x;
	*py -= dock.area.y;
}

/* how deep its place with its icons goes in from that side of the screen */
static int depth_from(int edge)
{
	int px, py;

	dock_place(&px, &py);
	switch (edge) {
	case EDGE_LEFT:
		return px + TILE_SIZE * (dock.x1 + 1);
	case EDGE_RIGHT:
		return dock.area.width - px - TILE_SIZE * dock.x0;
	case EDGE_TOP:
		return py + TILE_SIZE * (dock.y1 + 1);
	default:
		return dock.area.height - py - TILE_SIZE * dock.y0;
	}
}

/* its place with its icons against that side of the screen */
static bool against(int edge)
{
	int px, py;

	dock_place(&px, &py);
	switch (edge) {
	case EDGE_LEFT:
		return px + TILE_SIZE * dock.x0 <= 0;
	case EDGE_RIGHT:
		return px + TILE_SIZE * (dock.x1 + 1) >= dock.area.width;
	case EDGE_TOP:
		return py + TILE_SIZE * dock.y0 <= 0;
	default:
		return py + TILE_SIZE * (dock.y1 + 1) >= dock.area.height;
	}
}

/*
 * The side it hides through: free, the nearer of left and right (it fades
 * anyway). Fixed, the side of the screen its place with its icons is
 * against that it leaves soonest: a row of icons along the top, the Dock in
 * the top right corner, goes up, not right along the row; a column down the
 * right side goes right.
 */
static int hide_edge(void)
{
	int e, best, depth, px, py;

	if (dock.edge == EDGE_NONE) {
		dock_place(&px, &py);
		return px + TILE_SIZE / 2 < dock.area.width / 2 ? EDGE_LEFT : EDGE_RIGHT;
	}
	best = dock.edge;
	depth = depth_from(best);
	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		int d;

		if (e == dock.edge || !against(e) || (dock.server && edge_shared(dock.server, &dock.area, e)))
			continue;
		d = depth_from(e);
		if (d < depth) {
			best = e;
			depth = d;
		}
	}
	return best;
}

/* its icons go away from that side of the screen (the Dock is at it) */
static bool reaches_away(int edge)
{
	switch (edge) {
	case EDGE_LEFT:
		return dock.x1 > 0;
	case EDGE_RIGHT:
		return dock.x0 < 0;
	case EDGE_TOP:
		return dock.y1 > 0;
	case EDGE_BOTTOM:
		return dock.y0 < 0;
	default:
		return false;
	}
}

/*
 * Fixed to a side in a corner of the screen, its icons along both sides of
 * the corner (an L): the other side of the corner, the whole L hiding into
 * the corner along the diagonal (one tile each way puts both arms out).
 * EDGE_NONE otherwise.
 */
static int corner_edge(void)
{
	int other = EDGE_NONE;

	if (dock.edge == EDGE_NONE)
		return EDGE_NONE;
	if (dock.edge == EDGE_LEFT || dock.edge == EDGE_RIGHT) {
		if (against(EDGE_TOP))
			other = EDGE_TOP;
		else if (against(EDGE_BOTTOM))
			other = EDGE_BOTTOM;
	} else {
		if (against(EDGE_LEFT))
			other = EDGE_LEFT;
		else if (against(EDGE_RIGHT))
			other = EDGE_RIGHT;
	}
	if (other == EDGE_NONE || !reaches_away(dock.edge) || !reaches_away(other))
		return EDGE_NONE;
	/* that side against another monitor: it would show there */
	if (dock.server && edge_shared(dock.server, &dock.area, other))
		return EDGE_NONE;
	return other;
}

/* x, y moved off toward that side */
static void shift(int edge, int off, int *x, int *y)
{
	switch (edge) {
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

/* where the main tile is drawn: its place, minus what is out of the screen */
static void dock_origin(int *x, int *y)
{
	int off = dock.fade ? 0 : dock.hider.offset, other;

	dock_home(x, y);
	if (carrying(G_DOCK)) {
		*x += dock.carryOffX;
		*y += dock.carryOffY;
		return;
	}
	if (off == 0)
		return;
	other = corner_edge();
	if (other != EDGE_NONE) {
		/* an L in a corner: along the diagonal, out through both sides of the corner */
		shift(dock.edge, off, x, y);
		shift(other, off, x, y);
		return;
	}
	shift(hide_edge(), off, x, y);
}

/*
 * The cells of the Dock shown now, from its main tile: the tile itself, its
 * icons (scrolled), and joined the Workspaces Dock and its icons. Returns
 * how many; cells[i][0], cells[i][1].
 */
#define MAX_DOCK_CELLS (2 * MAX_TILES + 2)

static int dock_cell_list(int cells[][2])
{
	int n = 0, i, vx, vy, hx, hy;

	cells[n][0] = cells[n][1] = 0;
	n++;
	for (i = 0; i < dock.count && grid_shown(G_DOCK); i++) {
		struct tile *t = dock.tiles[i];

		if (!in_grid(G_DOCK, t) || !t->placed || t == dock.carried || !grid_view(G_DOCK, t->cx, t->cy, &vx, &vy))
			continue;
		cells[n][0] = vx;
		cells[n][1] = vy;
		n++;
	}
	if (!joined())
		return n;
	join_cell(&hx, &hy);
	cells[n][0] = hx;
	cells[n][1] = hy;
	n++;
	for (i = 0; i < dock.count && grid_shown(G_CLIP); i++) {
		struct tile *t = dock.tiles[i];

		if (!in_grid(G_CLIP, t) || !t->placed || t == dock.carried || !grid_view(G_CLIP, t->cx, t->cy, &vx, &vy))
			continue;
		cells[n][0] = hx + vx;
		cells[n][1] = hy + vy;
		n++;
	}
	return n;
}

/* the cells of the Workspaces Dock on its own: itself at 0,0 and its icons (scrolled) */
static int clip_cell_list(int cells[][2])
{
	int n = 0, i, vx, vy;

	cells[n][0] = cells[n][1] = 0;
	n++;
	for (i = 0; i < dock.count && grid_shown(G_CLIP); i++) {
		struct tile *t = dock.tiles[i];

		if (!in_grid(G_CLIP, t) || !t->placed || t == dock.carried || !grid_view(G_CLIP, t->cx, t->cy, &vx, &vy))
			continue;
		cells[n][0] = vx;
		cells[n][1] = vy;
		n++;
	}
	return n;
}

static bool cell_taken(int cells[][2], int n, int cx, int cy)
{
	int i;

	for (i = 0; i < n; i++)
		if (cells[i][0] == cx && cells[i][1] == cy)
			return true;
	return false;
}

/*
 * The outer corners of a tile in its dock's shape (TILE_ROUND_*): where no
 * tile is beside it on either side of the corner, nor the screen's edge.
 * The tiles in the middle have none; the ends of the dock have two. g is the
 * grid the tile is in, cx, cy its cell as shown (the dock's head at 0,0).
 */
static int outer_corners(int g, int cx, int cy)
{
	int cells[MAX_DOCK_CELLS][2], n, x, y, corners = 0, size = grid_size(g);
	bool l, r, t, b;
	struct wlr_box a;

	if (g == G_DOCK || joined()) {
		n = dock_cell_list(cells);
		if (g == G_CLIP) {
			int hx, hy;

			join_cell(&hx, &hy);
			cx += hx;
			cy += hy;
		}
		dock_home(&x, &y);	/* where it is shown, not hidden */
		a = dock.area;
	} else {
		n = clip_cell_list(cells);
		clip_home(&x, &y);
		clip_monitor_area(&a);
	}
	x += size * cx;
	y += size * cy;
	/* a side is closed by a tile beside it or by the screen's edge */
	l = cell_taken(cells, n, cx - 1, cy) || x <= a.x;
	r = cell_taken(cells, n, cx + 1, cy) || x + size >= a.x + a.width;
	t = cell_taken(cells, n, cx, cy - 1) || y <= a.y;
	b = cell_taken(cells, n, cx, cy + 1) || y + size >= a.y + a.height;
	if (!l && !t)
		corners |= TILE_ROUND_TOP_LEFT;
	if (!r && !t)
		corners |= TILE_ROUND_TOP_RIGHT;
	if (!l && !b)
		corners |= TILE_ROUND_BOTTOM_LEFT;
	if (!r && !b)
		corners |= TILE_ROUND_BOTTOM_RIGHT;
	return corners;
}

/* a tile's outer corners: the main tile's, a docked or clipped one's (a dockapp too); none in the icon yard */
static int tile_corners(const struct tile *t)
{
	int g = t->docked ? G_DOCK : G_CLIP, vx, vy;

	if (t->main)
		return outer_corners(G_DOCK, 0, 0);
	if (!(t->docked || in_clip_now(t)) || !t->placed || !grid_view(g, t->cx, t->cy, &vx, &vy))
		return 0;
	return outer_corners(g, vx, vy);
}

int dock_clip_corners(void)
{
	return dock.server ? outer_corners(G_CLIP, 0, 0) : 0;
}

/* how far the Dock goes to hide, its icons with it */
static void dock_set_distance(void)
{
	int d, other = corner_edge();

	if (dock.fade) {
		d = TILE_SIZE;	/* the steps of the fade */
	} else if (other != EDGE_NONE) {
		/* an L in a corner: along the diagonal, as deep as its icons go into the corner (from
		 * the cell in the corner) */
		int cells[MAX_DOCK_CELLS][2], n = dock_cell_list(cells), i, depth = 0;
		int sx = dock.edge == EDGE_LEFT || other == EDGE_LEFT ? 1 : -1;
		int sy = dock.edge == EDGE_TOP || other == EDGE_TOP ? 1 : -1;
		int ccx = sx > 0 ? dock.x0 : dock.x1, ccy = sy > 0 ? dock.y0 : dock.y1;

		for (i = 0; i < n; i++) {
			int a = (cells[i][0] - ccx) * sx, b = (cells[i][1] - ccy) * sy, m = a < b ? a : b;

			if (m > depth)
				depth = m;
		}
		d = TILE_SIZE * (1 + depth);
	} else {
		d = depth_from(hide_edge());
	}
	if (d < TILE_SIZE)
		d = TILE_SIZE;	/* (its monitor not known yet) */
	if (d != dock.hider.distance)
		hider_set_distance(&dock.hider, d);
}

/* the Dock's place with its icons when shown (for the pointer at its side, over it) */
static void place_box(struct wlr_box *box)
{
	int x, y;

	dock_home(&x, &y);
	box->x = x + TILE_SIZE * dock.x0;
	box->y = y + TILE_SIZE * dock.y0;
	box->width = TILE_SIZE * (dock.x1 - dock.x0 + 1);
	box->height = TILE_SIZE * (dock.y1 - dock.y0 + 1);
}

/* the pointer over the Dock's place */
static bool in_place(double lx, double ly)
{
	struct wlr_box box;

	place_box(&box);
	return lx >= box.x && lx < box.x + box.width && ly >= box.y && ly < box.y + box.height;
}

/* an appicon at x, y would cover that dock: its own tile or one of its icons shown */
static bool grid_covers(int g, int x, int y)
{
	int i, hx, hy, vx, vy, size = grid_size(g);

	if (g == G_DOCK ? dock.server == NULL || dock_disabled() : !clip_enabled())
		return false;
	grid_home(g, &hx, &hy);
	if (tiles_meet(x, y, TILE_SIZE, hx, hy, size))
		return true;
	for (i = 0; i < dock.count && grid_shown(g); i++) {
		struct tile *t = dock.tiles[i];

		if (in_grid(g, t) && t->placed && grid_view(g, t->cx, t->cy, &vx, &vy) &&
		    tiles_meet(x, y, TILE_SIZE, hx + size * vx, hy + size * vy, size))
			return true;
	}
	return false;
}

/* a tile at x, y would cover the Dock or the Workspaces Dock (itself or one of its icons) */
static bool yard_blocked(int x, int y)
{
	return grid_covers(G_DOCK, x, y) || grid_covers(G_CLIP, x, y);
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
 * The cell at x, y is on the line the Dock fixed to a side lies along: its
 * row at the top or the bottom, its column on a side (free, none). The yard
 * never shares it.
 */
static bool on_dock_line(int x, int y)
{
	struct wlr_box box;

	if (dock.edge == EDGE_NONE)
		return false;
	dock_home(&box.x, &box.y);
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

		dock_home(&box.x, &box.y);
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
 * The place of a tile: the Dock's and the Workspaces Dock's in the cells of
 * their grids, the appicons of the icon yard where IconPosition says (Window
 * Maker's blh, brh, tlh, trh, and the vertical blv, brv, tlv, trv) beside the
 * docks.
 */
/* pushed one cell out of the way of the tile carried to a dock */
static bool pushed(struct tile *t)
{
	int cx, cy, k, g = dock.pushGrid;
	struct tile *o;

	if (dock.pushCell < 0 || (dock.pushDx == 0 && dock.pushDy == 0) || !in_grid(g, t))
		return false;
	cx = CELL_X(dock.pushCell);
	cy = CELL_Y(dock.pushCell);
	for (k = 0; k <= MAX_CELL * 2 && grid_taken(g, cx, cy, dock.carried); k++) {
		o = grid_tile_at(g, cx, cy, dock.carried);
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
	int i, yard = 0;

	for (i = 0; i < dock.count && dock.tiles[i] != t; i++)
		if (in_yard(dock.tiles[i]))
			yard++;
	if (t->main) {
		dock_origin(x, y);
	} else if (t->docked || t->clipped) {
		int g = t->docked ? G_DOCK : G_CLIP, cx = t->cx, cy = t->cy, vx, vy;
		bool inView;

		if (pushed(t)) {
			cx += dock.pushDx;
			cy += dock.pushDy;
		}
		inView = grid_view(g, cx, cy, &vx, &vy);
		grid_cell_pos(g, vx, vy, x, y);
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
 * The lines through a dock's tile (its row and its column) without holes:
 * the icons on each side of it moved up against it, in their order, when
 * one leaves or goes elsewhere (over the other dock's cells). A tile carried
 * has left its place: the others close it at once, and open the one it
 * would take (pushed). True when one moved.
 */
static void place_joined(bool moveOnly);

static bool compact_lines(int g)
{
	bool moved = false;
	int d, step;

	if (dock.taking || (dock_dragging() && !dock.carried) ||
	    (dock.joined && !joined() && !defaults_bool("DisableClip", false)))
		return false;	/* (the Workspaces Dock joined, not started yet: its cell kept) */
	for (d = 0; d < 4; d++) {
		int want = 1;

		for (step = 1; step <= MAX_CELL; step++) {
			int cx = armDir[d][0] * step, cy = armDir[d][1] * step;
			struct tile *t = grid_tile_at(g, cx, cy, dock.carried);
			/* the Workspaces Dock joined: on the Dock's line as one of its icons */
			bool joinedHere = g == G_DOCK && joined() && dock.joinCx == cx && dock.joinCy == cy;

			if (t == NULL && !joinedHere)
				continue;
			while (want < step && cell_of_other(g, armDir[d][0] * want, armDir[d][1] * want))
				want++;
			if (step != want) {
				if (joinedHere) {
					dock.joinCx = armDir[d][0] * want;
					dock.joinCy = armDir[d][1] * want;
					place_joined(false);	/* where it is now: the cells after it measured from there */
				} else {
					t->cx = armDir[d][0] * want;
					t->cy = armDir[d][1] * want;
				}
				moved = true;
			}
			want++;
		}
	}
	return moved;
}

/*
 * ArrangeDockIcons (YES): a dock put down where some of its icons would be off
 * the screen or under the other dock (its icons into the edge it was put
 * against, a column down from the bottom), its icons turn to where they all
 * show (not while it is carried: carrying): mirrored or turned a quarter (the
 * eight ways of the grid around the dock's tile), the way that shows the most
 * of them. Free, a column stays a column and a row a row, too long for the
 * monitor it scrolls: a quarter only when some could not be reached. Fixed to a
 * side, along it whatever the size of the icons (a line longer than the side
 * scrolls), after the main tile (a column down a side, a row rightward along
 * the top or the bottom). As
 * they are when all show and it is not being moved: an icon put anywhere
 * beside it stays there.
 * Joined, the Workspaces Dock is one of the Dock's cells, and turns with
 * them; its own icons then turn around it, never over the Dock's.
 */
static bool settling[2];	/* that dock (G_DOCK, G_CLIP) put down just now on the monitor it was
			 * taken from: along the side it is fixed to (onto another one, a column or a row as it was) */
static bool forceArrange;	/* joined just now: arranged, whatever ArrangeDockIcons says */

/* the items of a dock's grid that turn: its icons, and the Workspaces Dock joined to the Dock */
static int arrange_cells(int g, int *cells[][2], int max)
{
	int i, n = 0;

	for (i = 0; i < dock.count && n < max; i++) {
		struct tile *t = dock.tiles[i];

		if (!in_grid(g, t) || !t->placed)
			continue;
		cells[n][0] = &t->cx;
		cells[n][1] = &t->cy;
		n++;
	}
	if (g == G_DOCK && joined() && n < max) {
		cells[n][0] = &dock.joinCx;
		cells[n][1] = &dock.joinCy;
		n++;
	}
	return n;
}

/* how the icons of a dock show turned one way: reach, how many are on the screen or scroll
 * in along their arm (an arm with room on the screen); shown, how many are on the screen
 * now; line, how many are on the line of the side the dock is fixed to; order, how many
 * are after the main tile in reading order (down a side, rightward along the top or bottom) */
struct arrange_score {
	int reach, shown, line, order;
};

static void arrange_score(int g, int *cells[][2], int n, struct arrange_score *s)
{
	int i, edge = g == G_DOCK ? dock.edge : clip_edge();
	bool v = edge == EDGE_LEFT || edge == EDGE_RIGHT;

	memset(s, 0, sizeof(*s));
	for (i = 0; i < n; i++) {
		int cx = *cells[i][0], cy = *cells[i][1], arm = arm_of(cx, cy), room = arm < 0 ? 0 : arm_room(g, arm);
		bool joinedCell = cells[i][0] == &dock.joinCx;
		bool free = joinedCell || !cell_of_other(g, cx, cy);
		bool shown = cell_on_screen(g, cx, cy) && free && (arm < 0 || arm_distance(arm, cx, cy) <= room);

		if (shown)
			s->shown++;
		/* (the Workspaces Dock joined never scrolls: on the screen or not) */
		if (shown || (free && !joinedCell && arm >= 0 && room > 0))
			s->reach++;
		if (edge != EDGE_NONE && (v ? cx == 0 : cy == 0))
			s->line++;
		if (edge != EDGE_NONE && (v ? cy > 0 : cx > 0))
			s->order++;
	}
}

/*
 * a is better than b: fixed to a side, all of them at hand first (scrolling
 * in along their arm), then along the side, then the most on the screen,
 * then in reading order; whatever the size of the icons, a line too long for
 * the side stays along it and scrolls. Free, the most on the screen.
 */
static bool arrange_better(int edge, const struct arrange_score *a, const struct arrange_score *b)
{
	int ka[4] = { a->reach, a->line, a->shown, a->order }, kb[4] = { b->reach, b->line, b->shown, b->order }, i;

	if (edge == EDGE_NONE) {
		ka[0] = a->shown;
		kb[0] = b->shown;
		ka[1] = a->reach;
		kb[1] = b->reach;
	}
	for (i = 0; i < 4; i++)
		if (ka[i] != kb[i])
			return ka[i] > kb[i];
	return false;
}

/* the cells from where they were (x0, y0) turned the way w: 4 swaps x and y, 1 mirrors x, 2 mirrors y */
static void arrange_apply(int *cells[][2], const int (*from)[2], int n, int w)
{
	int i;

	for (i = 0; i < n; i++) {
		int x = from[i][0], y = from[i][1], t;

		if (w & 4) {
			t = x;
			x = y;
			y = t;
		}
		*cells[i][0] = w & 1 ? -x : x;
		*cells[i][1] = w & 2 ? -y : y;
	}
}

/* true when they turned */
static bool smart_arrange(int g)
{
	int *cells[MAX_TILES + 1][2], from[MAX_TILES + 1][2], n, i, w, best = 0, edge = g == G_DOCK ? dock.edge : clip_edge();
	struct arrange_score bestScore, score;
	struct wlr_box area;

	if (!grid_shown(g) || carrying(g) || (g == G_CLIP && !clip_enabled()))
		return false;
	grid_area(g, &area);
	if (wlr_box_empty(&area))
		return false;	/* its monitor not known yet: where they are cannot be told */
	n = arrange_cells(g, cells, MAX_TILES + 1);
	if (n == 0)
		return false;
	arrange_score(g, cells, n, &bestScore);
	/* all at hand (free: all on the screen): as they are, but for the dock put down (fixed to a
	 * side, in reading order along it) */
	if (edge == EDGE_NONE ? bestScore.shown == n :
	    bestScore.reach == n && !settling[g])
		return false;
	for (i = 0; i < n; i++) {
		from[i][0] = *cells[i][0];
		from[i][1] = *cells[i][1];
	}
	for (w = 1; w < 8; w++) {
		if (w == 4 && edge == EDGE_NONE && bestScore.reach == n)
			break;	/* free: its icons stay in a column, or in a row */
		arrange_apply(cells, (const int (*)[2])from, n, w);
		arrange_score(g, cells, n, &score);
		if (arrange_better(edge, &score, &bestScore)) {
			best = w;
			bestScore = score;
		}
	}
	arrange_apply(cells, (const int (*)[2])from, n, best);
	return best != 0;
}

/* most of a dock's icons on its tile's column (1) or row (-1), 0: as many on each, or none */
int dock_line_axis(bool clip)
{
	int *cells[MAX_TILES + 1][2], n = arrange_cells(clip ? G_CLIP : G_DOCK, cells, MAX_TILES + 1), i, d = 0;

	for (i = 0; i < n; i++)
		d += (*cells[i][0] == 0) - (*cells[i][1] == 0);
	return d > 0 ? 1 : d < 0 ? -1 : 0;
}

/* the docks' icons arranged now (ArrangeDockIcons, or joined just now) */
static bool arranging(void)
{
	return (forceArrange || defaults_bool("ArrangeDockIcons", true)) && !dock.carried && !dock_drag_carrying();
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
	scale_tile(t);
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

/* joined: the Workspaces Dock at the head of the Dock, as far out and as faded as the Dock */
static bool join_cell_fits(void);
static void push_from(int cx, int cy);
static bool join_line(void);

static void place_joined(bool moveOnly)
{
	int hx, hy, ox, oy, cx, cy, vx, vy;
	bool shown;

	if (!joined())
		return;
	dock_home(&hx, &hy);
	dock_origin(&ox, &oy);
	if (moveOnly) {
		clip_join_move(ox - hx, oy - hy, faded(&dock.hider, dock.fade));
		return;
	}
	join_cell(&cx, &cy);
	if (join_pushed()) {
		cx += dock.pushDx;	/* out of the way of the tile carried, as the icons beside it */
		cy += dock.pushDy;
	}
	/* where its cell is shown, the Dock's line scrolled; out of sight with it */
	shown = grid_view(G_DOCK, cx, cy, &vx, &vy);
	clip_join(true, dock.edge, hx + TILE_SIZE * vx, hy + TILE_SIZE * vy, ox - hx, oy - hy, &dock.area,
		  faded(&dock.hider, dock.fade));
	clip_join_scrolled(!shown);
}

static void layout(void)
{
	int i;
	bool gliding = false;
	bool clipShown = clip_enabled() && !clip_collapsed();

	if (dock.server) {
		/* free, or a side against another monitor (sliding out it would show there): it fades */
		dock.fade = dock.edge == EDGE_NONE || edge_shared(dock.server, &dock.area, dock.edge);
		dock.yardFade = edge_shared(dock.server, &dock.area, yard_edge());
	}

	measure();	/* first: every place is counted in tiles */
	yard_distance();	/* the icon yard hides as far as it is deep */
	place_joined(false);	/* where the Workspaces Dock is joined: its icons' cells are measured from there */

	{
		/* the cells the icons of each dock take: its place */
		int x0 = 0, y0 = 0, x1 = 0, y1 = 0, cells[MAX_DOCK_CELLS][2], n, g;
		bool moved = false;

		/* turned to show them all where the docks are now (ArrangeDockIcons): the Dock first,
		 * the Workspaces Dock joined with it, then the Workspaces Dock's own icons */
		if (!wlr_box_empty(&dock.area) && arranging()) {
			if (smart_arrange(G_DOCK)) {
				place_joined(false);
				moved = true;
			}
			/* (joined, its icons go on the Dock's line: join_line) */
			if (!joined() && smart_arrange(G_CLIP))
				moved = true;
		}
		/* joined, the Workspaces Dock in a cell of the Dock on the screen (it moved to another side) */
		if (joined() && !wlr_box_empty(&dock.area) && !dock.carried && !dock_dragging() && !join_cell_fits()) {
			head_cell(&dock.joinCx, &dock.joinCy);
			push_from(dock.joinCx, dock.joinCy);
			place_joined(false);
			moved = true;
		}
		for (g = G_DOCK; g <= G_CLIP; g++)
			if (compact_lines(g))
				moved = true;
		if (moved && !(dock.taking && dock.takeMoved) && !dock.carried)
			save();	/* their new cells kept (carried: when put down) */
		for (i = 0; i < dock.count; i++) {
			struct tile *t = dock.tiles[i];

			if ((t->docked && !t->main) || in_clip_now(t))
				if (!t->placed)
					give_cell(t->docked ? G_DOCK : G_CLIP, t);
		}
		/* joined: the Workspaces Dock's icons on the Dock's line after it, the Dock's further out */
		if (join_line() && !dock.carried)
			save();
		for (i = 0; i < dock.count; i++) {
			struct tile *t = dock.tiles[i];
			int vx, vy;

			if (!in_clip_now(t))
				continue;
			if (!grid_view(G_CLIP, t->cx, t->cy, &vx, &vy))
				continue;	/* scrolled out of sight */
			x0 = vx < x0 ? vx : x0;
			y0 = vy < y0 ? vy : y0;
			x1 = vx > x1 ? vx : x1;
			y1 = vy > y1 ? vy : y1;
		}
		clip_set_extent(x0, y0, x1, y1);

		/* the Dock's, its main tile at 0,0 (joined, the Workspaces Dock's with it) */
		n = dock_cell_list(cells);
		dock.x0 = dock.y0 = dock.x1 = dock.y1 = 0;
		for (i = 0; i < n; i++) {
			dock.x0 = cells[i][0] < dock.x0 ? cells[i][0] : dock.x0;
			dock.y0 = cells[i][1] < dock.y0 ? cells[i][1] : dock.y0;
			dock.x1 = cells[i][0] > dock.x1 ? cells[i][0] : dock.x1;
			dock.y1 = cells[i][1] > dock.y1 ? cells[i][1] : dock.y1;
		}
		dock_set_distance();
	}
	place_joined(true);	/* hidden as far as the Dock is now */
	for (i = 0; i < dock.count; i++) {
		/* carried, the tiles only move: their look (which application has the focus, looked
		 * up among the installed ones) is kept until it is put down */
		if (!(dock.taking && dock.takeMoved))
			paint(dock.tiles[i]);
		if (place_tile(dock.tiles[i], clipShown))
			gliding = true;
	}
	if (!(dock.taking && dock.takeMoved))
		clip_update();	/* the Workspaces Dock's corners follow the tiles beside it */
	follow_all();
	if (!glideSize.on && !clip_resizing())
		iconmgr_resize_all();	/* the dockapps whose tiles are larger or smaller now */
	update_marks();
	if (gliding && dock.glideTimer)
		wl_event_source_timer_update(dock.glideTimer, 16);
	check_reserved();	/* the docks' places grew or moved: the windows make room */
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
	place_joined(true);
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

static void follow_pointer(double lx, double ly)
{
	struct wlr_box o, col;
	const char *name;
	bool want = false;

	if (!monitor_all("DockMonitor"))
		return;
	name = monitor_at(dock.server, lx, ly, &o);
	if (name && strcmp(name, dock.monitor) != 0) {
		/* along the same stretch of that monitor's side as here; free, over its place there */
		int from = 0, to = 0;

		place_box(&col);
		if (dock.edge == EDGE_NONE) {
			col.x += o.x - dock.area.x;
			col.y += o.y - dock.area.y;
			want = wlr_box_contains_point(&col, lx, ly);
		} else if (vertical()) {
			from = col.y - dock.area.y + o.y;
			to = from + col.height;
		} else {
			from = col.x - dock.area.x + o.x;
			to = from + col.width;
		}
		if (dock.edge != EDGE_NONE)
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

/* DockMonitor = Every: box is a whole monitor, which shows the Dock or its copy: its connector (else NULL) */
static const char *shows_dock_copy(const struct wlr_box *box)
{
	struct wm_output *o;

	if (!dock_every())
		return NULL;
	wl_list_for_each(o, &dock.server->outputs, link) {
		struct wlr_box b;

		if (!o->wlr_output->enabled)
			continue;
		wlr_output_layout_get_box(dock.server->output_layout, o->wlr_output, &b);
		if (same_box(box, &b))
			return o->wlr_output->name;
	}
	return NULL;
}

/*
 * How deep the Workspaces Dock of workspace n (its icons, its behavior)
 * keeps free from each side of its output (EDGE_LEFT..EDGE_BOTTOM), when
 * its place is kept free of windows (clip_keeps_place_on): a strip one tile
 * deep along each side it is against, both sides in a corner. Always on Top,
 * with or without icons stuck to it: the place to put them stays free. Auto
 * Raise & Lower, or joined to the Dock, only where icons make a line with it
 * along that side (a row along the top, a column down the left); those that
 * go from it into the screen keep nothing free (a row along the top from the
 * top right corner: the right side is the windows'). Auto Raise & Lower with
 * no line: the side it is fixed to, so that lowered it is not lost under the
 * windows.
 */
static void clip_insets(int n, int ins[4])
{
	struct wlr_box a;
	int hx, hy, px, py, e, size = grid_size(G_CLIP);
	bool always;

	memset(ins, 0, 4 * sizeof(int));
	if (!clip_keeps_place_on(n))
		return;
	always = !joined() && clip_workspace_behavior(n) == DOCK_ON_TOP;
	if (joined() && !(dock.hider.behavior == DOCK_ON_TOP || dock.hider.behavior == DOCK_AUTO_RAISE))
		return;	/* joined: hidden with the Dock */
	clip_monitor_area(&a);
	clip_home(&hx, &hy);
	px = hx - a.x;
	py = hy - a.y;
	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		bool along = e == EDGE_TOP || e == EDGE_BOTTOM;	/* the line goes in x */
		bool at = e == EDGE_LEFT ? px <= 0 : e == EDGE_RIGHT ? px + size >= a.width :
			e == EDGE_TOP ? py <= 0 : py + size >= a.height;

		if (!at)
			continue;
		/* a neighbour on its line along that side: the line goes on from there */
		if (always || (!clip_collapsed() && clip_tile_at_cell_on(n, along ? 1 : 0, along ? 0 : 1, NULL)) ||
		    (!clip_collapsed() && clip_tile_at_cell_on(n, along ? -1 : 0, along ? 0 : -1, NULL)))
			ins[e] = size;
	}
	if (!joined() && !ins[EDGE_LEFT] && !ins[EDGE_RIGHT] && !ins[EDGE_TOP] && !ins[EDGE_BOTTOM]) {
		int e0 = clip_edge();	/* no line: the side it is fixed to */

		if (e0 >= EDGE_LEFT && e0 <= EDGE_BOTTOM)
			ins[e0] = size;
	}
}

static int yard_depth(void);

/*
 * How deep the Dock keeps free from each side of its monitor, fixed to a
 * side and shown (Always on Top, Auto Raise & Lower): a strip one tile deep
 * along that side, and along the other side of a corner where its icons make
 * a line with it there (a row along the top from the top right corner); the
 * icons that go from it into the screen keep nothing free. Free, or hidden,
 * it keeps nothing.
 */
static void dock_insets(int ins[4])
{
	int px, py, e;

	memset(ins, 0, 4 * sizeof(int));
	if (dock.server == NULL || dock_disabled() || dock.edge == EDGE_NONE || (dock.taking && dock.takeMoved) ||
	    !(dock.hider.behavior == DOCK_ON_TOP || dock.hider.behavior == DOCK_AUTO_RAISE))
		return;
	ins[dock.edge] = TILE_SIZE;
	if (dock.collapsed)
		return;
	dock_place(&px, &py);
	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		bool along = e == EDGE_TOP || e == EDGE_BOTTOM;	/* the line goes in x */
		bool at = e == EDGE_LEFT ? px <= 0 : e == EDGE_RIGHT ? px + TILE_SIZE >= dock.area.width :
			e == EDGE_TOP ? py <= 0 : py + TILE_SIZE >= dock.area.height;

		if (e == dock.edge || !at)
			continue;
		if (grid_tile_at(G_DOCK, along ? 1 : 0, along ? 0 : 1, NULL) ||
		    grid_tile_at(G_DOCK, along ? -1 : 0, along ? 0 : -1, NULL))
			ins[e] = TILE_SIZE;
	}
}

static void dock_area_cut(struct wlr_box *box, int workspace)
{
	int ins[4] = { 0, 0, 0, 0 }, clip[4], own[4];
	struct wlr_box a;
	const char *copy;
	bool onDock;
	int e;

	if (dock.server == NULL)
		return;
	onDock = same_box(box, &dock.area);
	if (defaults_bool("NoWindowOverDock", true)) {
		/* NoWindowOverDock: the dock's line stays free (our default; Window Maker's is NO);
		 * a dock that hides leaves it to the windows */
		/* (DockMonitor = Every: on every monitor, the Dock or its copy) */
		if (onDock || (copy = shows_dock_copy(box)) != NULL) {
			dock_insets(own);
			for (e = EDGE_LEFT; !onDock && e <= EDGE_BOTTOM; e++)
				if (own[e])
					own[e] = tile_size_on(copy);	/* as large as it is there */
			memcpy(ins, own, sizeof(ins));
		}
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
	static int lastDock[4] = { -1, -1, -1, -1 };
	static struct wlr_box lastArea;
	int ins[MAX_WORKSPACES][4], current[4], yard, n = workspace_count(), i;
	int own[4];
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
	dock_insets(own);
	if (n != lastCount || memcmp(ins, last, n * sizeof(ins[0])) != 0 || !same_box(&a, &lastArea) ||
	    yard != lastYard || memcmp(own, lastDock, sizeof(own)) != 0) {
		view_arrange_maximized(dock.server);
	} else if (memcmp(current, lastCurrent, sizeof(current)) != 0) {
		view_arrange_omnipresent(dock.server);
	}
	memcpy(last, ins, n * sizeof(ins[0]));
	memcpy(lastCurrent, current, sizeof(current));
	lastCount = n;
	lastArea = a;
	lastYard = yard;
	memcpy(lastDock, own, sizeof(own));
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
	int cells[MAX_DOCK_CELLS][2], n = dock_cell_list(cells), i, hx, hy;
	struct wlr_box box = { 0, 0, TILE_SIZE, TILE_SIZE };

	/* its tiles, not the box around them (the empty inside of an L is free for windows);
	 * joined, a window over the Workspaces Dock or its icons covers them all */
	dock_home(&hx, &hy);
	for (i = 0; i < n; i++) {
		box.x = hx + TILE_SIZE * cells[i][0];
		box.y = hy + TILE_SIZE * cells[i][1];
		if (hider_window_over(dock.server, &box))
			return true;
	}
	return false;
}

/* the pointer at a side its place is along, over that stretch */
static bool touches(int e, double lx, double ly)
{
	bool across = e == EDGE_TOP || e == EDGE_BOTTOM;
	struct wlr_box box;

	place_box(&box);
	return edge_touched(&dock.area, e, lx, ly, across ? box.x : box.y,
			    across ? box.x + box.width : box.y + box.height);
}

/* the pointer where the Dock waits hidden: the side it went out through, or is fixed to when it fades */
static bool at_edge(double lx, double ly)
{
	int other;

	if (dock.fade)
		return dock.edge != EDGE_NONE && touches(dock.edge, lx, ly);
	other = corner_edge();
	/* an L in a corner: both sides of the corner bring it */
	if (other != EDGE_NONE && touches(other, lx, ly))
		return true;
	return touches(other != EDGE_NONE ? dock.edge : hide_edge(), lx, ly);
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

/* under the windows now (Auto Raise & Lower, or lowered by its key) */
bool dock_lowered(void)
{
	return hider_lowered(&dock.hider);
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
	hider_motion(&dock.hider, atEdge, dock.fade && in_place(lx, ly), in_place(lx, ly), t && (t->docked || t->main),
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
	static bool arranged = true;
	bool arrange = defaults_bool("ArrangeDockIcons", true);

	if (dock.server == NULL)
		return;
	dock_go_to(wanted_monitor());	/* DockMonitor changed (the menu, WPrefs) */
	if (hider_set_behavior(&dock.hider, dock_behavior("DockBehavior")))
		view_arrange_maximized(dock.server);	/* maximized windows: the column theirs, or not */
	if (hider_set_behavior(&dock.runHider, dock_behavior("IconYardBehavior")))	/* the icon yard: its own */
		layout();
	if (arrange != arranged) {	/* ArrangeDockIcons turned on: arranged where they are now */
		arranged = arrange;
		layout();
	}
}

void dock_workspace_shown(void)
{
	if (dock.server == NULL)
		return;
	hider_workspace_shown(&dock.hider);
	hider_workspace_shown(&dock.runHider);
}

/* fixed to a side from the menu, at its start, its center or its end; or free (EDGE_NONE), where it is */
static void dock_set_place(int edge, int align)
{
	if (edge < EDGE_LEFT || edge > EDGE_NONE || (edge == EDGE_NONE && dock.edge == EDGE_NONE))
		return;
	dock_place(&dock.px, &dock.py);
	dock.edge = edge;
	dock.align = edge == EDGE_NONE ? ALIGN_FREE : align;
	save();
	layout();
	view_arrange_maximized(dock.server);
}

#define MENU_CLIP_EDGE 100	/* choose_edge: a side of the Workspaces Dock's */
#define MENU_PLACE 200	/* choose_edge, choose_yard: a place along the side it is on */
#define MENU_YARD_DEFAULT 300	/* choose_yard */
#define MENU_CLIP_PLACE 400	/* choose_edge: a place along the side the Workspaces Dock is on */

static void choose_edge(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data;

	(void)self;
	/* the menu may be torn off: the Dock's other half (side or place) is the one it has now */
	if (v >= MENU_CLIP_PLACE) {
		clip_set_place(v - MENU_CLIP_PLACE);	/* the Workspaces Dock's */
	} else if (v >= MENU_PLACE) {
		if (dock.edge != EDGE_NONE)
			dock_set_place(dock.edge, ALIGN_START + v - MENU_PLACE);
	} else if (v >= MENU_CLIP_EDGE)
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
 * Size on This Monitor ▸ Default (IconSize), then the sizes: of every dock on
 * the monitor this one is on (MonitorIconSizes), as WPrefs' page of the icons.
 */
#define MENU_CLIP_SIZE 1000

static void choose_size(WMWidget *self, void *data)
{
	int v = (int)(intptr_t)data, size = v % MENU_CLIP_SIZE;
	const char *connector = v >= MENU_CLIP_SIZE ? clip_monitor() : dock.monitor;
	WMPropList *all = defaults_get("MonitorIconSizes"), *k, *n;
	char id[256], text[16];

	(void)self;
	if (*connector == 0)
		return;
	all = all && WMIsPLDictionary(all) ? WMDeepCopyPropList(all) : WMCreatePLDictionary(NULL, NULL);
	monitor_identity(dock.server, connector, id, sizeof(id));
	k = WMCreatePLString(connector);	/* said by its connector: by its identity from now on */
	WMRemoveFromPLDictionary(all, k);
	WMReleasePropList(k);
	k = WMCreatePLString(id);
	if (size > 0) {
		snprintf(text, sizeof(text), "%d", size);
		n = WMCreatePLString(text);
		WMPutInPLDictionary(all, k, n);
		WMReleasePropList(n);
	} else {
		WMRemoveFromPLDictionary(all, k);
	}
	WMReleasePropList(k);
	defaults_set_plist("MonitorIconSizes", all);
	WMReleasePropList(all);
}

static void add_size_items(WMMenu *menu, bool clip)
{
	static const int sizes[] = { 24, 32, 40, 48, 56, 64, 72, 80, 96, 112, 128, 160, 192, 256 };
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), _("Size on This Monitor"));
	int i, base = clip ? MENU_CLIP_SIZE : 0, now = size_said(clip ? clip_monitor() : dock.monitor), last = 0;
	char title[80];

	WMSetMenuShowsIndicators(sub, True);
	snprintf(title, sizeof(title), _("Default (%d)"), clamp_size(defaults_int("IconSize", 64)));
	dock_mark_item(WMAddMenuItem(sub, title, choose_size, (void *)(intptr_t)base));
	WMAddMenuSeparator(sub);
	for (i = 0; i < (int)(sizeof(sizes) / sizeof(sizes[0])); i++) {
		if (now > last && now < sizes[i]) {	/* one of the preferences, between these */
			snprintf(title, sizeof(title), "%d", now);
			dock_mark_item(WMAddMenuItem(sub, title, choose_size, (void *)(intptr_t)(base + now)));
		}
		snprintf(title, sizeof(title), "%d", sizes[i]);
		dock_mark_item(WMAddMenuItem(sub, title, choose_size, (void *)(intptr_t)(base + sizes[i])));
		last = sizes[i];
	}
	WMAddMenuSubmenu(menu, _("Size on This Monitor"), sub);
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
			if (i < EDGE_NONE && clip_edge() == sides[i].edge)
				s = i;
		}
		/* the places along its side, as the Dock's: none when free */
		if (clip_edge() != EDGE_NONE) {
			WMAddMenuSeparator(sub);
			for (p = 0; p < 3; p++)
				dock_mark_item(WMAddMenuItem(sub, _(sides[s].places[p]), choose_edge,
							     (void *)(intptr_t)(MENU_CLIP_PLACE + p)));
		}
	} else {
		for (i = 0; i < 4; i++) {
			dock_mark_item(WMAddMenuItem(sub, _(sides[i].side), choose_edge,
						     (void *)(intptr_t)sides[i].edge));
			if (dock.edge == sides[i].edge)
				s = i;
		}
		dock_mark_item(WMAddMenuItem(sub, _(titles[EDGE_NONE]), choose_edge, (void *)(intptr_t)EDGE_NONE));
		/* the places along its side: none when free */
		if (dock.edge != EDGE_NONE) {
			WMAddMenuSeparator(sub);
			for (p = 0; p < 3; p++)
				dock_mark_item(WMAddMenuItem(sub, _(sides[s].places[p]), choose_edge,
							     (void *)(intptr_t)(MENU_PLACE + p)));
		}
	}
	WMAddMenuSeparator(sub);
	add_monitor_items(sub, clip);
	WMAddMenuSubmenu(menu, _("Position"), sub);
	add_size_items(menu, clip);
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
		if (v >= MENU_CLIP_PLACE) {
			place = v - MENU_CLIP_PLACE;
			for (side = 0; side < 3 && sides[side].edge != clip_edge(); side++)
				;
			changed = mark_place(item, side, place);
			state = clip_place() == place;
		} else if (v >= MENU_PLACE) {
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
	} else if (action == choose_size) {
		state = size_said(v >= MENU_CLIP_SIZE ? clip_monitor() : dock.monitor) == v % MENU_CLIP_SIZE;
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

/* the main tile pressed (drawn sunk in) or up again */
static void main_sunk(bool sunk)
{
	int i;

	for (i = 0; i < dock.count; i++)
		if (dock.tiles[i]->main && dock.tiles[i]->sunk != sunk) {
			dock.tiles[i]->sunk = sunk;
			paint(dock.tiles[i]);
		}
}

/* DockMainAction: Command (DockMainCommand, at first WPrefs about) or Menu */
static bool main_opens_menu(void)
{
	return strcasecmp(defaults_string("DockMainAction", "Command"), "Menu") == 0;
}

/*
 * The single click on the main tile, once no second one came: its command
 * (DockMainCommand: About of WPrefs, who made Waymaker, unless another is
 * given), or the main menu of Waymaker (the root menu), beside the tile,
 * toward the inside of the screen: left of it on the right side, under it
 * at the top, over it at the bottom, right of it on the left side; free,
 * where there is most room. A second click closes it.
 */
static void main_menu_beside(void)
{
	struct wlr_box tile = { 0, 0, TILE_SIZE, TILE_SIZE };

	dock_origin(&tile.x, &tile.y);
	rootmenu_open_beside(dock.server, &tile, edge_away(dock.edge));
}

static int main_click(void *data)
{
	const char *command;

	(void)data;
	main_sunk(false);	/* the click done: up again as the menu opens */
	if (main_opens_menu()) {
		main_menu_beside();	/* what waymaker --root-menu does there */
		return 0;
	}
	command = defaults_string("DockMainCommand", "WPrefs about");
	spawn(*command ? command : "WPrefs about");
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
	dock.joinCy = -1;
	dock.pushCell = -1;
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
	hider_init(&dock.hider, server, hider_changed, dock_place_tiles, dock_busy, dock_covered);
	hider_init(&dock.runHider, server, hider_changed, dock_place_tiles, dock_busy, run_covered);
	dock.hider.monitor = dock.runHider.monitor = dock.monitor;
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

int dock_tile_size_at(double lx, double ly)
{
	struct tile *t = dock.server ? tile_at(lx, ly) : NULL;

	return t ? dock_size_of_tile(t) : clip_at(lx, ly) ? clip_tile_size() : 0;
}

/*
 * waymaker --root-menu (the command of the main tile can be it): the main
 * menu beside the main tile when the pointer is on it, as the tile's click
 * opens it; else at the pointer. Open: it closes.
 */
void dock_root_menu(struct wm_server *server)
{
	struct tile *t = dock.server ? tile_at(server->cursor->x, server->cursor->y) : NULL;

	if (t && t->main)
		main_menu_beside();
	else
		rootmenu_open(server, (int)server->cursor->x, (int)server->cursor->y, false);
}

/* the pointer over the dock: the tile under it lights up; true when over a tile */
/* AppIconBalloons: the application's name over its icon; HelpBalloons: what the main tile does */
static void tile_balloon(struct tile *t)
{
	struct wlr_box box = { 0, 0, 0, 0 };
	const char *text = NULL;

	box.width = box.height = dock_size_of_tile(t);
	if (t == NULL || t->node == NULL || !wlr_scene_node_coords(&t->node->node, &box.x, &box.y)) {
		balloon_hide(NULL);
		return;
	}
	if (t->main) {
		if (defaults_bool("HelpBalloons", false))
			text = main_opens_menu() ? _("Waymaker: a click opens the main menu, a double click hides the docked icons") :
				_("Waymaker: a click runs its command, a double click hides the docked icons");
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
		/* the main tile dragged: the dock goes with the pointer (Window Maker's handleDockMove),
		 * as the Workspaces Dock does: near a side of the screen it is fixed to it, away from
		 * all of them it is free */
		if (!dock.takeMoved && (abs((int)lx - dock.takeX) > 4 || abs((int)ly - dock.takeY) > 4) &&
		    touch_hold_drag(&dock.takeHold, (int)lx - dock.takeX, (int)ly - dock.takeY)) {
			dock.takeMoved = true;
			main_sunk(false);	/* carried, not clicked */
		}
		if (dock.takeMoved) {
			const char *name = monitor_at(dock.server, lx, ly, NULL);
			int e, rawX, rawY, hx, hy;

			struct wlr_box box;

			/* onto another monitor: only its place there and its size; the windows make room when it is put down */
			if (name && strcmp(name, dock.monitor) != 0 &&
			    monitor_box(dock.server, name, &box, dock.monitor, sizeof(dock.monitor)))
				dock.area = box;
			carryX = lx;
			carryY = ly;
			measure();
			dock.px = (int)lx - dock.takeDx - dock.area.x;
			dock.py = (int)ly - dock.takeDy - dock.area.y;
			dock.align = ALIGN_FREE;	/* where it is dropped */
			rawX = dock.px;
			rawY = dock.py;
			/* the windows make room when it is put down */
			dock.edge = edge_carried(&dock.area, dock.px, dock.py, TILE_SIZE, dock_line_axis(false), SNAP);
			/* its main tile under the pointer all along, its icons as they are around
			 * it; fixed to a side and near a corner of it, right in that corner */
			for (e = EDGE_LEFT; dock.edge != EDGE_NONE && e <= EDGE_BOTTOM; e++) {
				if ((e == EDGE_LEFT || e == EDGE_RIGHT) == (dock.edge == EDGE_LEFT || dock.edge == EDGE_RIGHT))
					continue;
				if (edge_distance(&dock.area, e, dock.area.x + dock.px + (e == EDGE_RIGHT ? TILE_SIZE : 0),
						  dock.area.y + dock.py + (e == EDGE_BOTTOM ? TILE_SIZE : 0)) < SNAP)
					*(e == EDGE_LEFT || e == EDGE_RIGHT ? &dock.px : &dock.py) =
						e == EDGE_LEFT || e == EDGE_TOP ? 0 :
						e == EDGE_RIGHT ? dock.area.width - TILE_SIZE : dock.area.height - TILE_SIZE;
			}
			dock_place(&hx, &hy);
			carry_offset(dock.server, &dock.area, TILE_SIZE, hx, hy, rawX, rawY, lx, ly,
				     &dock.carryOffX, &dock.carryOffY);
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
		bool later = false;
		int j;

		/* one of a group: the group comes forward with the last of them activated, once (a
		 * cascade turned once, not for each of its windows) */
		if (arrange_grouped(views[i]))
			for (j = 0; j < i; j++)
				if (arrange_grouped(views[j]) && arrange_together(views[i], views[j]))
					later = true;
		if (!later)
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
		dock.menu_tile->clipped = false;
		dock.menu_tile->placed = false;	/* the next cell along the Dock */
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

/* the main tile's icon and what its click does: in WPrefs (Dock) */
static void menu_settings(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	spawn("WPrefs dock");
}

/* a tile's menu beside it, toward the inside of the screen, as the root menu of the main
 * tile; at the pointer when the tile is not on the screen */
static void popup_beside(struct tile *t, int x, int y)
{
	struct wlr_box box = { 0, 0, dock_size_of_tile(t), dock_size_of_tile(t) };
	int edge = t->main || t->docked ? dock.edge : t->clipped ? clip_edge() : yard_edge();

	if (t->node) {
		box.x = t->node->node.x - t->bounceDx;
		box.y = t->node->node.y - t->bounceDy;
		if (menu_popup_beside(dock.server, dock.menu, &box, edge_away(edge)))
			return;
	}
	WMPopUpMenuAtPoint(dock.menu, NULL, x, y);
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
		WMAddMenuSeparator(dock.menu);
		WMAddMenuItem(dock.menu, _("Icon and Click..."), menu_settings, NULL);
		popup_beside(t, x, y);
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
	popup_beside(t, x, y);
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
	int grid, cell;	/* the dock (G_DOCK, G_CLIP) and its cell (CELL) it goes to; -1: none */
	int pdx, pdy;	/* which way the icons there go to make room */
} drag = { .grid = -1, .cell = -1 };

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
	int size = t->paintedSize > 0 ? t->paintedSize : dock_size_of_tile(t);	/* as it was in the dock it left */
	struct wlr_buffer *buffer = frame_tile_buffer(tile_icon_of(t), tile_flags(t) & ~(TILE_HOVER | TILE_PRESSED), size);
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
	WMKaboomStartStyle(&blast, x, y, size, WMKaboomStyleFromName(defaults_string("UndockAnimation", "Explode")),
			   &fxSeed);
	if (blast.style == WMKaboomTwist) {
		/* the icon kept: each frame draws it turned (show_piece) */
		int row;

		free(twistIcon);
		twistSize = size;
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
	box->width = box->height = dock_size_of_tile(t);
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
	icon.size.width = icon.size.height = (unsigned)dock_size_of_tile(t);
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

/*
 * The cell of a dock's grid a carried tile (its top left at tx, ty) would
 * take: the nearest one, free, beside the dock's tile or one of its icons, on
 * the screen, not over the other dock; -1 when there is none. Taken by an
 * icon: the icons from there on go one cell further out, away from the dock
 * (*pdx, *pdy), if there is room for the last one.
 */
static int grid_cell_at(int g, int tx, int ty, int *pdx, int *pdy)
{
	int ox, oy, cx, cy, size = grid_size(g);
	struct tile *t = drag.tile;
	double half = dock_size_of_tile(t) / 2.0;	/* its middle: the tile may be larger or smaller than the cells */

	*pdx = *pdy = 0;
	if (t == NULL || t->main || !grid_shown(g))
		return -1;
	grid_cell_pos(g, 0, 0, &ox, &oy);
	cx = (int)floor((tx + half - ox) / size);
	cy = (int)floor((ty + half - oy) / size);
	if (cx == 0 && cy == 0)
		return -1;
	{
		/* past the last cell of an arm (the end of the screen, the other dock): that last
		 * cell, its arm scrolls on */
		int arm = arm_of(cx, cy);

		if (arm >= 0 && arm_distance(arm, cx, cy) > arm_room(g, arm) && arm_room(g, arm) > 0) {
			int back = arm_distance(arm, cx, cy) - arm_room(g, arm);

			cx -= back * armDir[arm][0];
			cy -= back * armDir[arm][1];
		}
	}
	/* the Workspaces Dock joined is one of the Dock's icons: put over it, it goes out of the way */
	if (!cell_on_screen(g, cx, cy) || (cell_of_other(g, cx, cy) && !join_at(g, cx, cy)))
		return -1;
	grid_unview(g, cx, cy, &cx, &cy);	/* the arm scrolled: the cell shown there */
	if (abs(cx) > MAX_CELL || abs(cy) > MAX_CELL || !cell_attached(g, cx, cy, t))
		return -1;
	if (arm_of(cx, cy) >= 0 && arm_room(g, arm_of(cx, cy)) == 0)	/* an arm with no room (past the other dock) */
		return -1;
	if (grid_taken(g, cx, cy, t)) {
		int dx = abs(cx) >= abs(cy) ? (cx > 0 ? 1 : -1) : 0, dy = dx ? 0 : (cy > 0 ? 1 : -1);
		int ex = cx, ey = cy, k, vx, vy, arm = arm_of(cx, cy);
		bool alongLine;

		for (k = 0; k <= MAX_CELL * 2 && grid_taken(g, ex, ey, t); k++) {
			/* the Workspaces Dock never scrolls: pushed, it stays on the screen */
			if (join_at(g, ex, ey) && !cell_on_screen(g, ex + dx, ey + dy))
				return -1;
			ex += dx;
			ey += dy;
		}
		/* the last one pushed out of sight along the line is fine: it scrolls */
		alongLine = arm >= 0 && armDir[arm][0] == dx && armDir[arm][1] == dy;
		if (grid_taken(g, ex, ey, t) || abs(ex) > MAX_CELL || abs(ey) > MAX_CELL)
			return -1;
		grid_view(g, ex, ey, &vx, &vy);
		if (!alongLine && (!cell_on_screen(g, vx, vy) || cell_of_other(g, vx, vy)))
			return -1;
		*pdx = dx;
		*pdy = dy;
	}
	return CELL(cx, cy);
}

/* the place it will take: the icon dimmed, as Window Maker's shadow (beside the Dock or the
 * Workspaces Dock); g -1: none */
static void show_ghost(int g, int cell, int pdx, int pdy)
{
	struct wlr_buffer *buffer;
	int x, y;

	if (g == drag.grid && cell == drag.cell && pdx == drag.pdx && pdy == drag.pdy)
		return;
	drag.grid = g;
	drag.cell = cell;
	drag.pdx = pdx;
	drag.pdy = pdy;
	/* the others make room around the dock it goes to */
	dock.carried = cell >= 0 || drag.moved ? drag.tile : NULL;
	dock.pushGrid = g < 0 ? G_DOCK : g;
	dock.pushCell = cell;
	dock.pushDx = pdx;
	dock.pushDy = pdy;
	layout();
	if (drag.ghost) {
		wlr_scene_node_destroy(&drag.ghost->node);
		drag.ghost = NULL;
	}
	if (cell < 0)
		return;
	buffer = frame_tile_buffer(drag.tile->icon, TILE_DIMMED | (drag.tile->dockapp || drag.tile->main ? 0 : TILE_OUTLINE),
				   grid_size(g));
	if (buffer == NULL)
		return;
	drag.ghost = wlr_scene_buffer_create(dock.server->dock, buffer);
	wlr_buffer_drop(buffer);
	grid_cell_shown(g, CELL_X(cell), CELL_Y(cell), &x, &y);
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
		/* the cell of the Dock or of the Workspaces Dock it would take: the nearer one */
		int tx = x - drag.dx, ty = y - drag.dy, pdx, pdy, qdx, qdy, ax, ay, bx, by;
		int dcell = grid_cell_at(G_DOCK, tx, ty, &pdx, &pdy), ccell = grid_cell_at(G_CLIP, tx, ty, &qdx, &qdy);

		if (dcell >= 0 && ccell >= 0) {
			grid_cell_shown(G_DOCK, CELL_X(dcell), CELL_Y(dcell), &ax, &ay);
			grid_cell_shown(G_CLIP, CELL_X(ccell), CELL_Y(ccell), &bx, &by);
			if (abs(bx - tx) + abs(by - ty) < abs(ax - tx) + abs(ay - ty))
				dcell = -1;
			else
				ccell = -1;
		}
		if (dcell >= 0) {
			hider_show(&dock.hider);	/* carried over its place: a hidden dock comes */
			show_ghost(G_DOCK, dcell, pdx, pdy);
		} else if (ccell >= 0) {
			show_ghost(G_CLIP, ccell, qdx, qdy);
		} else {
			show_ghost(-1, -1, 0, 0);
		}
	}
	carry_scroll(x, y);	/* toward the tiles out of sight: they come */
}

/* moves a tile after all the others (an appicon of the yard, after the ones there) */
static void move_to_end(struct tile *t)
{
	int i;

	for (i = 0; i < dock.count && dock.tiles[i] != t; i++)
		;
	for (; i + 1 < dock.count; i++)
		dock.tiles[i] = dock.tiles[i + 1];
	if (i < dock.count)
		dock.tiles[i] = t;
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
	int x = (int)server->cursor->x - drag.dx, y = (int)server->cursor->y - drag.dy, g = drag.grid;
	int cell = drag.cell, pdx = drag.pdx, pdy = drag.pdy;

	dock.carried = NULL;	/* the others stop making room: the drop places all */
	scroll.want = 0;
	if (scroll.timer)
		wl_event_source_timer_update(scroll.timer, 0);
	dock.pushCell = -1;
	dock.pushDx = dock.pushDy = 0;

	if (dock.taking) {
		if (dock.takeMoved && glideSize.on) {
			/* put down before it had its new size: it has it now, still under the pointer */
			glideSize.start -= SIZE_GLIDE_MS;
			dockSize = size_glide_step(&glideSize, &dock.takeDx, &dock.takeDy);
			dock_motion(server, carryX, carryY);
		}
		dock.taking = false;
		if (dock.takeHold.cancelled) {
			main_sunk(false);
			return;
		}	/* a finger slid off it: neither moved nor clicked */
		if (dock.takeMoved) {
			/* carried, the windows did not follow it: they make room where it is put down */
			main_sunk(false);
			settling[G_DOCK] = strcmp(dock.monitor, dock.takeMonitor) == 0;
			layout();
			settling[G_DOCK] = false;
			if (dock.edge != dock.takeEdge || strcmp(dock.monitor, dock.takeMonitor) != 0)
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
				main_sunk(false);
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
	show_ghost(-1, -1, 0, 0);
	if (t == NULL)
		return;
	if (!drag.moved) {
		if (!drag.hold.cancelled)
			activate(t);
		return;
	}
	if (cell >= 0) {
		/* stuck to the Dock (Window Maker's wDockAttachIcon) or to the Workspaces Dock of this
		 * workspace, in the cell shown */
		if (pdx || pdy) {
			/* the icons pushed out of the way stay where they went */
			struct tile *chain[2 * MAX_CELL + 1], *o;
			int n = 0, k, i, ex = CELL_X(cell), ey = CELL_Y(cell);
			bool joinMoves = false;

			for (k = 0; k <= 2 * MAX_CELL && n < 2 * MAX_CELL + 1 && grid_taken(g, ex, ey, t); k++) {
				if ((o = grid_tile_at(g, ex, ey, t)) != NULL)
					chain[n++] = o;
				else
					joinMoves = true;	/* the Workspaces Dock joined, in the line */
				ex += pdx;
				ey += pdy;
			}
			for (i = 0; i < n; i++) {
				chain[i]->cx += pdx;
				chain[i]->cy += pdy;
			}
			if (joinMoves) {
				dock.joinCx += pdx;
				dock.joinCy += pdy;
			}
		}
		if (entry_of(t) == NULL && t->command == NULL)
			t->command = strdup(t->name);
		t->docked = g == G_DOCK;
		t->clipped = g == G_CLIP;
		if (t->clipped)
			t->workspace = workspace_current();
		t->cx = CELL_X(cell);
		t->cy = CELL_Y(cell);
		t->placed = true;
		t->painted = -1;
		if (t->docked)
			put_with_docked();	/* the docked ones before the icon yard */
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
		move_to_end(t);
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
			snprintf(dock.takeMonitor, sizeof(dock.takeMonitor), "%s", dock.monitor);
			dock.takeX = x;
			dock.takeY = y;
			dock.takeDx = t->node ? x - t->node->node.x : TILE_SIZE / 2;
			dock.takeDy = t->node ? y - t->node->node.y : TILE_SIZE / 2;
			touch_hold_begin(&dock.takeHold);
			main_sunk(true);	/* pressed: it sinks in, as Window Maker's buttons */
		}
		return true;
	}
	switch (button) {
	case 0x110:	/* BTN_LEFT: a click acts on the release; dragged, the tile moves */
		drag.tile = t;
		drag.moved = false;
		drag.grid = drag.cell = -1;
		drag.startX = x;
		drag.startY = y;
		drag.dx = t->node ? x - t->node->node.x : dock_size_of_tile(t) / 2;
		drag.dy = t->node ? y - t->node->node.y : dock_size_of_tile(t) / 2;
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

/* an arm of a dock one tile on (step 1: further from the dock's tile, -1 back); true when it moved */
static bool scroll_by(int g, int arm, int step)
{
	int before = arm_scrolled(g, arm), after;

	scroll.arm[g][arm] = before + step;
	after = arm_scrolled(g, arm);
	if (after == before)
		return false;
	layout();
	return true;
}

/* an arm of a dock that scrolls, or has scrolled */
static bool arm_scrolls(int g, int arm)
{
	return arm_scroll_max(g, arm) > 0 || scroll.arm[g][arm] > 0;
}

/* what the pointer is over scrolls: the arm of the dock it is on (over a dock's own tile, the
 * first of its arms that scrolls); g * 4 + arm, -2 nothing */
static int scroll_arm_at(double lx, double ly)
{
	struct tile *t = tile_at(lx, ly);
	int g, a;

	if (t == NULL)
		return -2;
	g = t->docked || t->main ? G_DOCK : in_clip_now(t) ? G_CLIP : -1;
	if (g < 0)
		return -2;
	if (g == G_CLIP && joined()) {
		/* joined, its icons are on the Dock's line: that line scrolls */
		a = arm_of(dock.joinCx, dock.joinCy);
		return a >= 0 && arm_scrolls(G_DOCK, a) ? G_DOCK * 4 + a : -2;
	}
	if (t->main) {
		for (a = 0; a < 4; a++)
			if (arm_scrolls(g, a))
				return g * 4 + a;
		return -2;
	}
	if ((a = arm_of(t->cx, t->cy)) < 0)
		return -2;
	return arm_scrolls(g, a) ? g * 4 + a : -2;
}

/*
 * The wheel or the touchpad over the icons of a dock, when they do not all
 * fit: a tile at a time, either way of the wheel (or of the fingers). A notch
 * of the wheel is a tile; the fingers go a tile every so far. True when taken.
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
	way = arm % 4 == 1 || arm % 4 == 3 ? -1 : 1;
	for (; n > 0; n--)
		scroll_by(arm / 4, arm % 4, way);
	for (; n < 0; n++)
		scroll_by(arm / 4, arm % 4, -way);
	dock_motion(server, server->cursor->x, server->cursor->y);	/* the tile under the pointer now */
	return true;
}

/*
 * A tile carried to the end of the tiles shown along an arm of a dock, more
 * out of sight that way (or to the first one, some scrolled out before it):
 * they scroll on, a tile every so often, as long as it stays there.
 */
#define CARRY_SCROLL_MS 300

static void carry_scroll(int x, int y)
{
	int want = 0, g, arm = -1, grid = -1, was = scroll.want, wasArm = scroll.wantArm, wasGrid = scroll.wantGrid;

	for (g = G_DOCK; g <= G_CLIP && want == 0; g++) {
		int ox, oy, vx, vy, a, d, perp;

		if (drag.tile == NULL || !drag.moved || drag.tile->main || !grid_shown(g))
			continue;
		grid_cell_pos(g, 0, 0, &ox, &oy);
		vx = (int)floor((double)(x - ox) / grid_size(g));
		vy = (int)floor((double)(y - oy) / grid_size(g));
		a = arm_of(vx, vy);
		if (a < 0)
			continue;
		d = arm_distance(a, vx, vy);
		perp = armDir[a][0] ? vy : vx;
		if (abs(perp) > 1)
			continue;	/* away from the arm */
		if (d >= arm_room(g, a) && arm_scrolled(g, a) < arm_scroll_max(g, a))
			want = 1;
		else if (d <= 1 && arm_scrolled(g, a) > 0)
			want = -1;
		if (want) {
			grid = g;
			arm = a;
		}
	}
	scroll.want = want;
	scroll.wantGrid = grid;
	scroll.wantArm = arm;
	if (scroll.timer == NULL)
		return;
	if (want == 0)
		wl_event_source_timer_update(scroll.timer, 0);
	else if (want != was || scroll.wantArm != wasArm || scroll.wantGrid != wasGrid)
		wl_event_source_timer_update(scroll.timer, CARRY_SCROLL_MS);
}

static int carry_scroll_step(void *data)
{
	(void)data;
	if (scroll.want == 0 || drag.tile == NULL || !drag.moved)
		return 0;
	if (scroll_by(scroll.wantGrid, scroll.wantArm, scroll.want)) {
		drag.cell = -2;	/* the places under it changed: the ghost again */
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
	int size = grid_size(k / 8);	/* eight marks for each dock */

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
		x = tx + (size - MARK_BASE) / 2;
		y = dy > 0 ? ty + size - MARK_RELIEF - MARK_HEIGHT - 1 : ty + MARK_RELIEF + 1;
	} else {
		x = dx > 0 ? tx + size - MARK_RELIEF - MARK_HEIGHT - 1 : tx + MARK_RELIEF + 1;
		y = ty + (size - MARK_BASE) / 2;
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
	over[0] = (t && (t->docked || t->main)) || (grid_shown(G_DOCK) && in_place(lx, ly));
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
	float anim[2];
	int slide[2], g, arm, x = 0, y = 0;
	/* (going out, still there until they have faded) */
	bool going[2];

	going[0] = mark_anim(0, &anim[0], &slide[0]) && scroll.left[0];
	going[1] = mark_anim(1, &anim[1], &slide[1]) && scroll.left[1];
	for (g = G_DOCK; g <= G_CLIP; g++) {
		bool shown = dock.server && grid_shown(g) && !carrying(g) &&
			(g == G_DOCK ? faded(&dock.hider, dock.fade) : clip_opacity()) > 0.0f &&
			(!hoverOnly || scroll.over[g] || going[g] || dock_dragging());
		float o = (g == G_DOCK ? faded(&dock.hider, dock.fade) : clip_opacity()) * anim[g];
		struct wlr_scene_tree *parent = dock.server == NULL ? NULL :
			(g == G_DOCK ? hider_lowered(&dock.hider) : clip_lowered()) ? dock.server->icons : dock.server->dock;

		/* each arm of the dock: at its far end, and next to it */
		for (arm = 0; arm < 4; arm++) {
			int ax = armDir[arm][0], ay = armDir[arm][1], room = shown ? arm_room(g, arm) : 0;
			bool scrolls = shown && arm_scroll_max(g, arm) > 0 && room > 0;

			if (scrolls)
				grid_cell_pos(g, room * ax, room * ay, &x, &y);
			mark_set(8 * g + 2 * arm, scrolls && arm_scrolled(g, arm) < arm_scroll_max(g, arm), x, y, ax, ay, o,
				 slide[g], parent);
			if (scrolls)
				grid_cell_pos(g, ax, ay, &x, &y);
			mark_set(8 * g + 2 * arm + 1, scrolls && arm_scrolled(g, arm) > 0, x, y, -ax, -ay, o, slide[g],
				 parent);
		}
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

/*
 * The cell of the Dock's grid the Workspaces Dock was put in: beside the main
 * tile or one of the Dock's icons, on any side, or over one of its icons
 * (they go one cell further out); over the main tile, at its head. False when
 * it is apart from the Dock (they join only so; never one over the other).
 */
static bool clip_join_cell(int *cx, int *cy)
{
	int hx, hy, mx, my;
	double half = grid_size(G_CLIP) / 2.0;	/* its middle: it may be larger or smaller than the Dock's cells */

	if (!clip_enabled() || dock.server == NULL || dock_disabled() || wlr_box_empty(&dock.area))
		return false;	/* (its monitor not known yet) */
	clip_home(&hx, &hy);
	dock_home(&mx, &my);
	*cx = (int)floor((hx + half - mx) / TILE_SIZE);
	*cy = (int)floor((hy + half - my) / TILE_SIZE);
	if (abs(*cx) > MAX_CELL || abs(*cy) > MAX_CELL)
		return false;
	if (*cx == 0 && *cy == 0) {
		/* one over the other: beside the main tile, at the head if there is room on the
		 * screen, else on the first side that has (a free cell before one with an icon) */
		static const int side[4][2] = { { 0, -1 }, { -1, 0 }, { 1, 0 }, { 0, 1 } };
		int k, pass, hcx, hcy;

		head_cell(&hcx, &hcy);
		for (pass = 0; pass < 2; pass++) {
			if (cell_on_screen(G_DOCK, hcx, hcy) && (pass || !grid_tile_at(G_DOCK, hcx, hcy, NULL))) {
				*cx = hcx;
				*cy = hcy;
				return true;
			}
			for (k = 0; k < 4; k++)
				if (cell_on_screen(G_DOCK, side[k][0], side[k][1]) &&
				    (pass || !grid_tile_at(G_DOCK, side[k][0], side[k][1], NULL))) {
					*cx = side[k][0];
					*cy = side[k][1];
					return true;
				}
		}
		return false;
	}
	return cell_on_screen(G_DOCK, *cx, *cy) && (grid_tile_at(G_DOCK, *cx, *cy, NULL) ||
						     cell_attached(G_DOCK, *cx, *cy, NULL));
}

/* the Dock's icons from that cell on, one cell further out along its arm: room there */
static void push_from(int cx, int cy)
{
	struct tile *chain[2 * MAX_CELL + 1], *o;
	int n = 0, i, arm = arm_of(cx, cy);

	if (arm < 0)
		return;
	while (n < 2 * MAX_CELL + 1 && (o = grid_tile_at(G_DOCK, cx, cy, NULL)) != NULL) {
		chain[n++] = o;
		cx += armDir[arm][0];
		cy += armDir[arm][1];
	}
	for (i = 0; i < n; i++) {
		chain[i]->cx += armDir[arm][0];
		chain[i]->cy += armDir[arm][1];
	}
}

/*
 * Joined: the Workspaces Dock's icons of this workspace on the Dock's line,
 * right after it, in their order along it; the Dock's icons there go further
 * out (and come back when there are fewer: compact_lines). True when one moved.
 */
static bool join_line(void)
{
	struct tile *line[MAX_TILES];
	int arm = arm_of(dock.joinCx, dock.joinCy), n = 0, i, j, side;
	bool moved = false;

	if (!joined() || arm < 0 || dock.carried || dock_drag_carrying() || clip_carried())
		return false;
	side = arm < 2 ? 1 : 0;	/* across the line: y along a row, x down a column */
	for (i = 0; i < dock.count; i++)
		if (in_clip_now(dock.tiles[i]) && dock.tiles[i]->placed)
			line[n++] = dock.tiles[i];
	/* in the order they are along that way, then across it */
	for (i = 1; i < n; i++)
		for (j = i; j > 0; j--) {
			struct tile *a = line[j - 1], *b = line[j];
			int da = arm_distance(arm, a->cx, a->cy), db = arm_distance(arm, b->cx, b->cy);
			int sa = side ? a->cy : a->cx, sb = side ? b->cy : b->cx;

			if (da < db || (da == db && sa <= sb))
				break;
			line[j - 1] = b;
			line[j] = a;
		}
	for (i = 0; i < n; i++) {
		int cx = (i + 1) * armDir[arm][0], cy = (i + 1) * armDir[arm][1];

		if (line[i]->cx != cx || line[i]->cy != cy) {
			line[i]->cx = cx;
			line[i]->cy = cy;
			moved = true;
		}
	}
	if (!grid_shown(G_CLIP))
		return moved;	/* hidden: they take no room on the Dock's line */
	for (i = 1; i <= n; i++) {
		int cx = dock.joinCx + i * armDir[arm][0], cy = dock.joinCy + i * armDir[arm][1];

		if (grid_tile_at(G_DOCK, cx, cy, NULL)) {
			push_from(cx, cy);
			moved = true;
		}
	}
	return moved;
}

/* joined, its cell is one of the Dock's on the screen, not its main tile's */
static bool join_cell_fits(void)
{
	return !(dock.joinCx == 0 && dock.joinCy == 0) && cell_on_screen(G_DOCK, dock.joinCx, dock.joinCy) &&
		!grid_tile_at(G_DOCK, dock.joinCx, dock.joinCy, NULL);
}

static void set_joined(bool j)
{
	if (j == dock.joined)
		return;
	if (j)
		push_from(dock.joinCx, dock.joinCy);	/* an icon there: room for it */
	dock.joined = j;
	if (!j) {
		dock.allHidden = false;
		clip_join(false, EDGE_NONE, 0, 0, 0, 0, NULL, 1.0f);
	}
	forceArrange = j;	/* joined: its icons turn around it, away from the Dock's */
	layout();
	forceArrange = false;
	save();
	view_arrange_maximized(dock.server);
	dock_menus_refresh();
}

/* the Workspaces Dock or the Dock was put down: the Workspaces Dock beside the Dock, they are
 * joined, in the cell it was put in */
void dock_check_join(void)
{
	int cx, cy;

	if (dock.server == NULL)
		return;
	if (!dock.joined && clip_join_cell(&cx, &cy)) {
		dock.joinCx = cx;
		dock.joinCy = cy;
		set_joined(true);
	} else {
		layout();
	}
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

static void clip_room_closed(void);

/* the Workspaces Dock put down: joined in that cell if beside the Dock, apart elsewhere */
void dock_clip_dropped(bool sameMonitor)
{
	int cx, cy;
	bool j = clip_join_cell(&cx, &cy);

	clip_room_closed();	/* the room opened while carried: taken by push_from */
	if (j) {
		dock.joinCx = cx;
		dock.joinCy = cy;
	}
	dock.joined = !j;	/* so set_joined saves and places either way */
	settling[G_CLIP] = sameMonitor;
	set_joined(j);
	settling[G_CLIP] = false;
}

/* from the menus: joined at the head of the Dock; apart, a step away from it, its own again */
void dock_join(bool j)
{
	int k, cx, cy;

	if (j) {
		if (dock.joined)
			return;
		head_cell(&dock.joinCx, &dock.joinCy);
		set_joined(true);
	} else if (dock.joined) {
		int mx, my, edge;

		set_joined(false);
		/* off the Dock, so they do not join again: in from its side; free, aside */
		dock_place(&mx, &my);
		edge = dock.edge != EDGE_NONE ? dock.edge : mx > dock.area.width / 2 ? EDGE_RIGHT : EDGE_LEFT;
		for (k = 0; k < 4 && clip_join_cell(&cx, &cy); k++)
			clip_step_inside(edge);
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
	t->contentWidth = t->contentTile = 0;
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
	int i, yard = 0;

	for (i = 0; i < dock.count && dock.tiles[i] != t; i++)
		if (in_yard(dock.tiles[i]))
			yard++;
	if (t->main) {
		dock_home(x, y);
	} else if (t->docked || t->clipped) {
		int g = t->docked ? G_DOCK : G_CLIP, vx, vy;

		grid_view(g, t->cx, t->cy, &vx, &vy);
		grid_home(g, x, y);
		*x += grid_size(g) * vx;
		*y += grid_size(g) * vy;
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
		boxes[n].width = boxes[n].height = grid_size(G_CLIP);
		n++;
	}
	for (i = 0; i < dock.count && n < max; i++) {
		struct tile *t = dock.tiles[i];

		if (!tile_shown(t))
			continue;
		tile_home(t, &boxes[n].x, &boxes[n].y);
		boxes[n].width = boxes[n].height = dock_size_of_tile(t);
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
	box.width = box.height = grid_size(G_CLIP);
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
		int size = dock_size_of_tile(t), tx, ty, room[4], order[4], s, k, n, best = -1, bx = 0, by = 0;
		long bestScore = 0;

		if (!t->dockapp || t->client == NULL || t->node == NULL || !iconmgr_owns(t->client, surface))
			continue;
		tile_home(t, &tx, &ty);
		n = tile_boxes(boxes, MAX_TILES + 1);
		room[RIGHT_OF] = out->x + out->width - (tx + size);
		room[LEFT_OF] = tx - out->x;
		room[BELOW] = out->y + out->height - (ty + size);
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

			ix = side == RIGHT_OF ? tx + size + gap : side == LEFT_OF ? tx - fw - gap :
				tx + size / 2 - fw / 2;
			iy = side == BELOW ? ty + size + gap : side == ABOVE ? ty - fh - gap : ty;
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
			slide[ns++] = across ? tx + size - fw : ty + size - fh;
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

/* the workspaces tidied up (workspace.c): each icon stuck to the Workspaces Dock goes with its workspace */
void dock_workspaces_moved(const int *map, int count)
{
	bool moved = false;
	int i;

	for (i = 0; i < dock.count; i++) {
		struct tile *t = dock.tiles[i];

		if (t->clipped && t->workspace >= 0 && t->workspace < count && map[t->workspace] >= 0 &&
		    map[t->workspace] != t->workspace) {
			t->workspace = map[t->workspace];
			moved = true;
		}
	}
	if (moved)
		save();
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
	/* the monitor's tiles of another size: each drawn for it (not stretched), for that painting of its tile */
	struct { const void *of; unsigned paints; int size; } own[MIRROR_NODES];
} mirrors[MIRROR_MONITORS];
static int nmirrors;
static bool mirrorRedraw;	/* a dockapp drew: its copies too */

static struct wlr_scene_buffer *sources[MIRROR_NODES];
static bool sourceContent[MIRROR_NODES];
static struct tile *sourceTile[MIRROR_NODES];	/* the picture of a tile; NULL: a dockapp's, the Workspaces Dock's */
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
		sourceTile[nsources] = NULL;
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
		if (t->node) {
			add_source(t->node, 0, 0, NULL);
			if (nsources > 0 && sources[nsources - 1] == t->node)
				sourceTile[nsources - 1] = t;
		}
		if (t->content)
			wlr_scene_node_for_each_buffer(&t->content->node, add_source, t);
	}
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

/*
 * Where a copy goes: the Dock's main tile at fromX, fromY is at toX, toY on
 * that monitor, its tiles (dockSize) as large as that monitor has them
 */
struct mirror_place {
	int fromX, fromY, toX, toY, size;
};

/* a length of the Dock as the copy has it */
static int mirrored(const struct mirror_place *p, int n)
{
	return p->size == dockSize ? n : (int)floor((double)n * p->size / dockSize + 0.5);
}

/*
 * On a monitor with another size, a tile (or the Workspaces Dock joined)
 * drawn at that size, once for each painting of it; false: a dockapp's
 * picture, or not to be drawn: the Dock's own, stretched.
 */
static bool mirror_own(struct mirror *m, int i, struct wlr_scene_buffer *n, int size)
{
	struct tile *t = sourceTile[i];
	const void *of = t ? (const void *)t : (const void *)sources[i];
	unsigned paints = t ? t->paints : clip_paints();
	struct wlr_buffer *b;

	if (size == dockSize || sourceContent[i] || (t && t->painted < 0)) {
		m->own[i].of = NULL;
		return false;
	}
	if (n->buffer && m->own[i].of == of && m->own[i].paints == paints && m->own[i].size == size)
		return true;
	b = t ? frame_tile_buffer(t->content ? "" : tile_icon_of(t), t->painted, size) : clip_copy_buffer(size);
	if (b == NULL)
		return false;
	wlr_scene_buffer_set_buffer(n, b);
	wlr_buffer_drop(b);
	m->own[i].of = of;
	m->own[i].paints = paints;
	m->own[i].size = size;
	return true;
}

/* a node of the copy shows source s where p says; only what changed is set */
static void mirror_node(struct mirror *m, int i, struct wlr_scene_buffer *s, const struct mirror_place *p)
{
	struct wlr_scene_tree *level = m->over[level_of(s)];
	struct wlr_scene_buffer *n = m->nodes[i];
	int x, y, w = s->dst_width, h = s->dst_height;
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
	if (!mirror_own(m, i, n, p->size) && (n->buffer != s->buffer || (mirrorRedraw && sourceContent[i])))
		wlr_scene_buffer_set_buffer(n, s->buffer);
	if (p->size != dockSize) {
		if (w == 0 || h == 0) {	/* as large as its picture */
			w = s->transform & WL_OUTPUT_TRANSFORM_90 ? s->buffer->height : s->buffer->width;
			h = s->transform & WL_OUTPUT_TRANSFORM_90 ? s->buffer->width : s->buffer->height;
		}
		w = mirrored(p, w);
		h = mirrored(p, h);
	}
	if (n->dst_width != w || n->dst_height != h)
		wlr_scene_buffer_set_dest_size(n, w, h);
	x = p->toX + mirrored(p, x - p->fromX);
	y = p->toY + mirrored(p, y - p->fromY);
	if (memcmp(&n->src_box, &s->src_box, sizeof(s->src_box)) != 0)
		wlr_scene_buffer_set_source_box(n, &s->src_box);
	if (n->transform != s->transform)
		wlr_scene_buffer_set_transform(n, s->transform);
	if (n->opacity != s->opacity)
		wlr_scene_buffer_set_opacity(n, s->opacity);
	if (n->filter_mode != s->filter_mode)
		wlr_scene_buffer_set_filter_mode(n, s->filter_mode);
	if (n->node.x != x || n->node.y != y)
		wlr_scene_node_set_position(&n->node, x, y);
	if (!n->node.enabled)
		wlr_scene_node_set_enabled(&n->node, true);
}

/* the copies follow the Dock (at every frame of a monitor) */
void dock_mirror_sync(void)
{
	struct wm_output *o;
	struct mirror_place p;
	int k = 0, i, j;

	if (dock.server == NULL || (nmirrors == 0 && !dock_every()))
		return;
	if (dock_every() && !dock_disabled()) {
		collect_sources();
		dock_home(&p.fromX, &p.fromY);
		wl_list_for_each_reverse(o, &dock.server->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			struct wlr_box area;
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
			p.size = tile_size_on(w->name);
			dock_home_on(&area, p.size, &p.toX, &p.toY);	/* where the Dock would be on that monitor */
			for (i = 0; i < nsources; i++)
				mirror_node(m, i, sources[i], &p);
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

/*
 * The Workspaces Dock carried (clip.c): its icons go with it as they are
 * around it; laid out when it is put down.
 */
void dock_clip_moving(void)
{
	int cx, cy, cell = -1, dx = 0, dy = 0, arm;
	bool near = false;

	if (dock.server == NULL)
		return;
	/* beside the Dock: its icons in the cell it would join in make room, as for an icon */
	/* (and the place it will take there shown, dimmed) */
	if (!drag.tile && (near = clip_join_cell(&cx, &cy))) {
		arm = arm_of(cx, cy);
		if (arm >= 0 && grid_tile_at(G_DOCK, cx, cy, NULL)) {
			cell = CELL(cx, cy);
			dx = armDir[arm][0];
			dy = armDir[arm][1];
		}
	}
	if (!drag.tile && (cell != dock.pushCell || dx != dock.pushDx || dy != dock.pushDy)) {
		dock.pushGrid = G_DOCK;
		dock.pushCell = cell;
		dock.pushDx = dx;
		dock.pushDy = dy;
		layout();
	} else {
		dock_place_tiles();
	}
	if (!drag.tile) {
		int x = 0, y = 0;

		if (near)
			grid_cell_shown(G_DOCK, cx, cy, &x, &y);
		clip_show_ghost(near, x, y);
	}
}

/* the room made for the Workspaces Dock carried closed again: it is put down */
static void clip_room_closed(void)
{
	if (drag.tile)
		return;
	clip_show_ghost(false, 0, 0);
	dock.pushCell = -1;
	dock.pushDx = dock.pushDy = 0;
}
