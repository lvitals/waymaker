/*
 * defaults.c -- the preferences of Waymaker: its Waymaker domain
 *
 * $XDG_CONFIG_HOME/waymaker/Waymaker (what Window Maker kept in
 * ~/GNUstep/Defaults/WindowMaker), a property list dictionary with the
 * same keys and values, so WPrefs (F9) edits it as it edits Window
 * Maker's. Changes are seen without a restart: the folder is watched
 * (inotify), and the file read again as soon as it is saved.
 *
 * Keys known so far (default in parentheses):
 *   NoWindowOverDock (YES: maximized and placed windows leave the dock's column free,
 *     and a strip along the side the Clip is fixed to where its icons make
 *     a line with it along that side (not when free, nor with Float on
 *     Top); Window Maker's
 *     default is NO), NoWindowOverIcons (NO: maximized windows cover the
 *     appicons), DontConfirmKill (NO),
 *   ArrangeDockIcons (YES: a dock put down where some of its icons would be off
 *     the screen turns them, mirrored or a quarter round, to show them all),
 *   WorkspaceNameDisplayPosition (center; none, top, bottom, topleft,
 *     topright, bottomleft, bottomright),
 *   RootMenuKey (F12), WindowListKey (F11), WindowMenuKey (Control+Escape),
 *   NextWorkspaceKey (Mod+Control+Right), PrevWorkspaceKey (Mod+Control+Left),
 *   Workspace1Key ... Workspace10Key (Mod+1 ... Mod+0),
 *   MoveToWorkspace1Key ... (Mod+Shift+1 ...), MoveToNextWorkspaceKey
 *   (Mod+Control+Shift+Right), MoveToPrevWorkspaceKey (Mod+Control+Shift+Left),
 *   WorkspaceMapKey (Mod+W), WindowListEntries (Name; Title, NameAndTitle),
 *   WindowListEntryLength (40),
 *   MiniaturizeKey (Mod+M), HideKey (Mod+H), MaximizeKey, ShadeKey,
 *   CloseWindowKey (Mod+Shift+Q), MoveResizeKey, SelectKey (Mod+Shift+S),
 *   KeyboardLayout, KeyboardVariant, KeyboardModel, KeyboardOptions
 *     (empty: XKB_DEFAULT_LAYOUT... or the system's; XKB names such as
 *     "us,br", "abnt2", "pc105", "grp:alt_shift_toggle"),
 *   KeyboardRepeatRate (25 a second), KeyboardRepeatDelay (600 ms),
 *   CustomShortcuts (empty: an array of { Name; Key; Action; Command; },
 *     Action SHEXEC when missing; src/rootmenu.c),
 *   FocusMode (manual; sloppy), RaiseDelay (0), IgnoreFocusClick (NO),
 *     AutoFocus (YES), CirculateRaise (NO),
 *   the rest of Window Maker's key shortcuts (RaiseKey ... PartialCaptureKey,
 *     FullScreenCaptureKey, PickWindowCaptureKey, ScreenshotPanelKey,
 *     ScreenRecordKey):
 *     listed with their defaults in src/keys.c,
 *   ScreenCaptureCommand, WindowCaptureCommand, PartialCaptureCommand,
 *     FullScreenCaptureCommand, PickWindowCaptureCommand,
 *     ScreenshotPanelCommand (wmshot --monitor, --active, --area, --screen,
 *     --window, --panel: what each capture key runs; empty or builtin: the
 *     compositor captures by itself; src/keys.c),
 *   ScreenshotProgram (wmshot.desktop: the desktop file ID of the program
 *     the capture keys left with their own commands start; src/keys.c),
 *   ScreenRecordCommand (wmshot --area --record: ScreenRecordKey runs it
 *     with the file of the recording last, then stops it; src/keys.c),
 *   WindowSnapping (YES: windows dragged to the edges and corners take
 *     halves, quarters, the whole screen; snap.c), WindowSnapGap (4: the
 *     pixels between tiled windows, 0 to 64), WindowArrangeGap (2: the
 *     pixels between arranged windows, 0 to 64; arrange.c), GroupSelectionColors
 *     (NO; YES: each group of selected windows arranged together outlined in a
 *     color of its own, the theme's selection color at another hue; frame.c),
 *     ArrangeAnimationTime (100: the milliseconds the windows of a group take
 *     to slide to their new places when turned, only their frames moved; 0
 *     or DisableAnimations: at once; view.c),
 *     WindowPlacement (cascade;
 *     center, random), ShadeSpeed (fast; ultrafast, medium, slow, ultraslow),
 *   ShadeStyle (Roll; Blind: view.c), TitleBarDoubleClick (Maximize; Shade,
 *     FullScreen, None; not set: DbClickFullScreen YES is FullScreen; input.c).
 *   PowerButtonAction (Interactive: a panel asks; System: logind's own,
 *     Suspend, Hibernate, PowerOff, Nothing; powerkey.c),
 *   AllowVolumeAbove100 (NO: the volume keys stop at 100%, YES: at 150%;
 *     mediakeys.c),
 *   ScreenBlankDelay (300 seconds; 0 never), IdleDimScreen (YES),
 *     AutoSuspendOnBattery (900 seconds; 0 never), AutoSuspendOnAC (0),
 *     PowerSaverOnLowBattery (YES): when nobody uses the computer (idle.c),
 *   ShakeCursor (NO), ShakeCursorSize (3.0), ShakeCursorStrokes (2.5),
 *     ShakeCursorSpeed (500 pixels a second), ShakeCursorAmplitude (30
 *     pixels): the pointer bigger while the mouse is shaken (shake.c),
 *   CursorTheme (empty: Waymaker's cursors, dark with ColorScheme dark,
 *     else the system's default),
 *     CursorSize (24): the images
 *     of the pointer, for the programs too (XCURSOR_THEME, XCURSOR_SIZE;
 *     input.c),
 *   DockMainIcon (empty: the Waymaker logo; an icon name or a file),
 *     DockMainAction (Command; Menu: the main menu beside it),
 *     DockMainCommand (WPrefs about): the Dock's main tile (dock.c).
 *
 * Keys are written as Window Maker writes them: modifiers and a key name
 * joined by '+' (Shift, Control, Mod1 or Alt, Mod4 or Super, and Mod for
 * ModifierKey, Alt when not set), or None.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>

#define WATCH_MS 1000	/* without inotify (no instance left): the files looked at so often */
#define CACHE_SLOTS 512	/* a power of two, twice the keys there are (about 260) */

static struct {
	struct wm_server *server;
	WMUserDefaults *db;
	int inotify;	/* the folder of the files watched; -1: polled instead */
	int folder;	/* its watch descriptor */
	char path[1024];
	long long mtime;	/* of the file when last applied (nanoseconds: two saves in a second both seen) */
	char globalPath[1024];	/* WMGLOBAL: every program's (the language, the system fonts, the colors) */
	long long globalMtime;
	struct wl_event_source *watch;
	WMPropList *fixed;	/* --greeter: values over the file's, whatever it says */
	unsigned stamp;	/* of the values: changes whenever they may have */
} defaults = { .inotify = -1, .folder = -1, .stamp = 1 };

/*
 * The values asked, by key (absent ones too). Every motion of the
 * pointer, every key pressed and every frame ask for a few dozen: found
 * here again, they cost a hash and one comparison, where the database
 * allocates its key and compares it with every key of the file. A value
 * of another stamp is looked up again; keys stay once seen.
 */
static struct cached {
	char *key;
	WMPropList *value;
	unsigned stamp;
	/* a key binding: its text taken apart once (again for another value, fallback or Mod) */
	struct {
		bool valid, ok;
		const char *fallback;
		uint32_t modifier;	/* what Mod was */
		uint32_t mods;
		xkb_keysym_t sym;
	} binding;
} cache[CACHE_SLOTS];

/* the values may have changed (the file read again, one set): the cache looks them up again */
static void values_changed(void)
{
	size_t i;

	if (++defaults.stamp != 0)
		return;
	for (i = 0; i < CACHE_SLOTS; i++)	/* wrapped around: no old stamp may match again */
		cache[i].stamp = 0;
	defaults.stamp = 1;
}

static long long mtime_of(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

static long long file_mtime(void)
{
	return mtime_of(defaults.path);
}

/*
 * Saved by WPrefs: read again and applied at once (the background, the
 * fonts, the mouse, the dock), what is read when used needs nothing more.
 */
static void check_files(void)
{
	long long m = file_mtime(), g = mtime_of(defaults.globalPath);

	/* WMGLOBAL too: another language or other system fonts (WMReloadWidgetPalette, from here) */
	if (m != defaults.mtime || g != defaults.globalMtime) {
		defaults.mtime = m;
		defaults.globalMtime = g;
		if (defaults.db)
			WMSynchronizeUserDefaults(defaults.db);
		values_changed();
		preferences_apply(defaults.server);
	}
}

static int poll_files(void *data)
{
	(void)data;
	check_files();
	wl_event_source_timer_update(defaults.watch, WATCH_MS);
	return 0;
}

/* the folder, made if missing (a first start): watched for the files saved in it */
static bool watch_folder(void)
{
	char dir[1024];
	char *p;

	snprintf(dir, sizeof(dir), "%.*s", (int)(strrchr(defaults.path, '/') - defaults.path), defaults.path);
	for (p = dir + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(dir, 0700);
			*p = '/';
		}
	if (mkdir(dir, 0700) != 0 && errno != EEXIST)
		return false;
	/* WPrefs and libwings save to another name and rename it over: IN_MOVED_TO */
	defaults.folder = inotify_add_watch(defaults.inotify, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	return defaults.folder >= 0;
}

/* something changed in the folder: if it is one of the two files, read again */
static int folder_changed(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const char *name = strrchr(defaults.path, '/') + 1, *global = strrchr(defaults.globalPath, '/') + 1;
	bool ours = false, gone = false;
	ssize_t n;

	(void)mask;
	(void)data;
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		char *at;

		for (at = buf; at < buf + n; at += sizeof(struct inotify_event) + ((struct inotify_event *)at)->len) {
			const struct inotify_event *e = (const struct inotify_event *)at;

			if (e->mask & IN_IGNORED)
				gone = true;	/* the folder itself removed */
			else if (e->len && (strcmp(e->name, name) == 0 || strcmp(e->name, global) == 0))
				ours = true;
		}
	}
	if (gone && !watch_folder())
		wlr_log(WLR_ERROR, "defaults: cannot watch the folder of %s", defaults.path);
	if (ours || gone)
		check_files();
	return 0;
}


void defaults_init(struct wm_server *server)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	defaults.server = server;
	if (xdg && *xdg)
		snprintf(defaults.path, sizeof(defaults.path), "%s/waymaker/Waymaker", xdg);
	else
		snprintf(defaults.path, sizeof(defaults.path), "%s/.config/waymaker/Waymaker", home ? home : ".");
	snprintf(defaults.globalPath, sizeof(defaults.globalPath), "%.*s/WMGLOBAL",
		 (int)(strrchr(defaults.path, '/') - defaults.path), defaults.path);
	defaults.globalMtime = mtime_of(defaults.globalPath);
	defaults.db = WMGetDefaultsFromPath(defaults.path);
	defaults.mtime = file_mtime();
	defaults.inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (defaults.inotify >= 0 && watch_folder()) {
		wl_event_loop_add_fd(wl_display_get_event_loop(server->display), defaults.inotify, WL_EVENT_READABLE,
				     folder_changed, NULL);
		return;
	}
	wlr_log(WLR_ERROR, "defaults: no inotify (%s): %s looked at every second", strerror(errno), defaults.path);
	if (defaults.inotify >= 0)
		close(defaults.inotify);
	defaults.inotify = -1;
	defaults.watch = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), poll_files, NULL);
	wl_event_source_timer_update(defaults.watch, WATCH_MS);
}

static WMPropList *lookup(const char *key)
{
	if (defaults.fixed) {
		WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(defaults.fixed, k);

		WMReleasePropList(k);
		if (v)
			return v;
	}
	return defaults.db ? WMGetUDObjectForKey(defaults.db, key) : NULL;
}

/* the key's entry, its value up to date; NULL when the cache is full (keys made up without end) */
static struct cached *entry(const char *key)
{
	uint32_t h = 2166136261u;	/* FNV-1a */
	const char *c;
	size_t i, n;

	for (c = key; *c; c++)
		h = (h ^ (unsigned char)*c) * 16777619u;
	for (n = 0, i = h & (CACHE_SLOTS - 1); n < CACHE_SLOTS; n++, i = (i + 1) & (CACHE_SLOTS - 1)) {
		struct cached *e = &cache[i];

		if (e->key == NULL) {
			e->key = strdup(key);
			if (e->key == NULL)
				return NULL;
		} else if (strcmp(e->key, key) != 0) {
			continue;
		}
		if (e->stamp != defaults.stamp) {
			e->value = lookup(key);
			e->stamp = defaults.stamp;
			e->binding.valid = false;
		}
		return e;
	}
	return NULL;
}

static WMPropList *get(const char *key)
{
	struct cached *e = entry(key);

	return e ? e->value : lookup(key);
}

/*
 * Waymaker under the login screen (--greeter): what a desktop has and a
 * login screen must not, off whatever the greeter user's preferences say.
 * No Dock, no Clip, no hot corners, no menus or actions on the workspace,
 * no gestures, no sounds, no animations, no notifications, no keyboard of
 * its own on the screen (the login screen has one), the power button to
 * the system unless the login manager hands what it does
 * (WAYMAKER_POWER_BUTTON: the PowerButtonAction of the one who logged in
 * last); the workspace black under the login screen (unless the login
 * manager hands the background it shows first: WAYMAKER_BACKGROUND).
 */
static const char greeter_defaults[] =
	"{"
	"WorkspaceCount = 1; DisableDock = YES; DisableClip = YES; HotCorners = NO; DisableWSMouseActions = YES;"
	"MouseWheelAction = None; MouseWheelTiltAction = None;"
	"TouchpadSwipe3Horizontal = None; TouchpadSwipe3Up = None; TouchpadSwipe3Down = None;"
	"TouchpadSwipe4Horizontal = None; TouchpadPinchIn = None; TouchpadPinchOut = None;"
	"DisableSound = YES; DisableAnimations = YES; WindowBirthZoom = NO;"
	"DisableNotifications = YES; DisableSystemNotifications = YES;"
	"VirtualKeyboard = Never; PowerButtonAction = System;"
	"WorkspaceNameDisplayPosition = none; SaveSessionOnExit = NO; RestoreLastWorkspace = NO;"
	"WindowPlacement = center; AutoFocus = YES; WindowSnapping = NO;"
	"WorkspaceBack = (solid, black);"
	"}";

void defaults_greeter(void)
{
	const char *displays = getenv("WAYMAKER_DISPLAYS");

	if (defaults.fixed == NULL)
		defaults.fixed = WMCreatePropListFromDescription(greeter_defaults);
	/*
	 * The background the login screen shows first (the last person's
	 * desktop, or the settings'): ours too, instead of black, so the
	 * monitors come on with it and the login screen's window appears over
	 * the very same picture
	 */
	{
		const char *back = getenv("WAYMAKER_BACKGROUND");
		WMPropList *texture = back && *back ? WMCreatePropListFromDescription(back) : NULL;

		if (defaults.fixed && texture) {
			WMPropList *k = WMCreatePLString("WorkspaceBack");

			WMPutInPLDictionary(defaults.fixed, k, texture);
			WMReleasePropList(k);
		}
		if (texture)
			WMReleasePropList(texture);
		unsetenv("WAYMAKER_BACKGROUND");
	}
	/* the power button as the last person's Waymaker has it (Interactive: the login screen asks) */
	{
		static const char *const actions[] = { "System", "Interactive", "Suspend", "Hibernate", "PowerOff", "Nothing" };
		const char *action = getenv("WAYMAKER_POWER_BUTTON");
		size_t i;

		for (i = 0; defaults.fixed && action && i < sizeof(actions) / sizeof(actions[0]); i++)
			if (strcasecmp(action, actions[i]) == 0) {
				WMPropList *k = WMCreatePLString("PowerButtonAction"), *v = WMCreatePLString(actions[i]);

				WMPutInPLDictionary(defaults.fixed, k, v);
				WMReleasePropList(k);
				WMReleasePropList(v);
			}
		unsetenv("WAYMAKER_POWER_BUTTON");
	}
	/* the monitors as the login manager hands them (the last person's), over the greeter user's */
	if (defaults.fixed && displays && *displays) {
		WMPropList *d = WMReadPropListFromFile(displays);

		if (d && WMIsPLDictionary(d)) {
			WMPropList *k = WMCreatePLString("Displays");

			WMPutInPLDictionary(defaults.fixed, k, d);
			WMReleasePropList(k);
		}
		if (d)
			WMReleasePropList(d);
	}
	values_changed();
}

WMPropList *defaults_get(const char *key)
{
	return get(key);
}

const char *defaults_string(const char *key, const char *fallback)
{
	WMPropList *v = get(key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : fallback;
}

bool defaults_bool(const char *key, bool fallback)
{
	const char *s = defaults_string(key, NULL);

	if (s == NULL)
		return fallback;
	return strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcasecmp(s, "TRUE") == 0 ||
		strcmp(s, "1") == 0;
}

/*
 * "Mod1+Control+x" into modifiers and a keysym; false for None or an
 * unknown name. "Mod" is the modifier of the session.
 */
bool defaults_parse_key(struct wm_server *server, const char *text, uint32_t *mods, xkb_keysym_t *sym)
{
	char buf[128], *part, *next;

	*mods = 0;
	*sym = XKB_KEY_NoSymbol;
	if (text == NULL || *text == 0 || strcasecmp(text, "None") == 0 || strlen(text) >= sizeof(buf))
		return false;
	strcpy(buf, text);
	for (part = buf; part; part = next) {
		next = strchr(part, '+');
		/* "Mod1++" would be the plus key: a '+' at the end is the key */
		if (next && next[1] == 0 && next == part) {
			next = NULL;
		} else if (next) {
			*next++ = 0;
		}
		if (next == NULL) {
			*sym = xkb_keysym_from_name(part, XKB_KEYSYM_NO_FLAGS);
			if (*sym == XKB_KEY_NoSymbol)
				*sym = xkb_keysym_from_name(part, XKB_KEYSYM_CASE_INSENSITIVE);
			return *sym != XKB_KEY_NoSymbol;
		}
		if (strcasecmp(part, "Shift") == 0)
			*mods |= WLR_MODIFIER_SHIFT;
		else if (strcasecmp(part, "Control") == 0 || strcasecmp(part, "Ctrl") == 0)
			*mods |= WLR_MODIFIER_CTRL;
		else if (strcasecmp(part, "Mod1") == 0 || strcasecmp(part, "Alt") == 0 || strcasecmp(part, "Meta") == 0)
			*mods |= WLR_MODIFIER_ALT;
		else if (strcasecmp(part, "Mod4") == 0 || strcasecmp(part, "Super") == 0)
			*mods |= WLR_MODIFIER_LOGO;
		else if (strcasecmp(part, "Mod2") == 0)
			*mods |= WLR_MODIFIER_MOD2;
		else if (strcasecmp(part, "Mod3") == 0)
			*mods |= WLR_MODIFIER_MOD3;
		else if (strcasecmp(part, "Mod5") == 0)
			*mods |= WLR_MODIFIER_MOD5;
		else if (strcasecmp(part, "Mod") == 0)
			*mods |= server->modifier;
		else
			return false;
	}
	return false;
}

/* a key pressed against a binding taken apart: the modifiers exactly (Caps and Num Lock aside) */
static bool key_matches(uint32_t want, xkb_keysym_t key, uint32_t mods, xkb_keysym_t sym)
{
	mods &= ~(WLR_MODIFIER_CAPS | WLR_MODIFIER_MOD2);
	want &= ~WLR_MODIFIER_MOD2;
	if (mods != want)
		return false;
	/* Shift+1 arrives as '!': the binding names the key, so compare keys without Shift's effect */
	return xkb_keysym_to_lower(sym) == xkb_keysym_to_lower(key);
}

bool defaults_key_matches(struct wm_server *server, const char *text, uint32_t mods, xkb_keysym_t sym)
{
	uint32_t want;
	xkb_keysym_t key;

	return defaults_parse_key(server, text, &want, &key) && key_matches(want, key, mods, sym);
}

/*
 * A binding by its key in the domain, its default when not set. Every
 * key pressed goes through all of them: each one's text is taken apart
 * once, kept with its value in the cache.
 */
bool defaults_binding(struct wm_server *server, const char *name, const char *fallback, uint32_t mods,
		      xkb_keysym_t sym)
{
	struct cached *e = entry(name);

	if (e == NULL)
		return defaults_key_matches(server, defaults_string(name, fallback), mods, sym);
	if (!e->binding.valid || e->binding.fallback != fallback || e->binding.modifier != server->modifier) {
		const char *text = e->value && WMIsPLString(e->value) ? WMGetFromPLString(e->value) : fallback;

		e->binding.ok = defaults_parse_key(server, text, &e->binding.mods, &e->binding.sym);
		e->binding.fallback = fallback;
		e->binding.modifier = server->modifier;
		e->binding.valid = true;
	}
	return e->binding.ok && key_matches(e->binding.mods, e->binding.sym, mods, sym);
}

/* a binding as menus show it: "Mod" becomes the key of Mod (Super, Alt or Control) */
void defaults_key_label(struct wm_server *server, const char *text, char *buf, size_t size)
{
	const char *mod = server->modifier == WLR_MODIFIER_ALT ? "Alt" :
		server->modifier == WLR_MODIFIER_CTRL ? "Control" : "Super";
	size_t k = 0;

	while (*text && k + 1 < size) {
		if (strncmp(text, "Mod", 3) == 0 && (text[3] == '+' || text[3] == 0)) {
			size_t n = strlen(mod);

			if (k + n >= size)
				break;
			memcpy(buf + k, mod, n);
			k += n;
			text += 3;
			continue;
		}
		buf[k++] = *text++;
	}
	buf[k] = 0;
}

int defaults_int(const char *key, int fallback)
{
	const char *s = defaults_string(key, NULL);

	return s && *s ? atoi(s) : fallback;
}

/* a choice made in a menu of ours (the dock's, the Clip's): saved, and applied as WPrefs' are */
void defaults_set(const char *key, const char *value)
{
	WMPropList *v;

	if (defaults.db == NULL)
		return;
	v = WMCreatePLString(value);
	defaults_set_plist(key, v);
	WMReleasePropList(v);
}

/* the same, a property list (ClipBehaviors: an array) */
void defaults_set_plist(const char *key, WMPropList *value)
{
	if (defaults.db == NULL || value == NULL)
		return;
	WMSynchronizeUserDefaults(defaults.db);	/* what WPrefs saved a moment ago stays */
	WMSetUDObjectForKey(defaults.db, value, key);
	WMSaveUserDefaults(defaults.db);
	defaults.mtime = file_mtime();
	values_changed();
	preferences_apply(defaults.server);
}

/* a value the compositor keeps up to date for WPrefs (WorkspaceCount): written, nothing applied */
void defaults_store(const char *key, const char *value)
{
	WMPropList *v;
	bool seen;

	if (defaults.db == NULL)
		return;
	seen = file_mtime() == defaults.mtime;	/* else another's change, which check_files() has still to apply */
	WMSynchronizeUserDefaults(defaults.db);
	v = WMCreatePLString(value);
	WMSetUDObjectForKey(defaults.db, v, key);
	WMReleasePropList(v);
	WMSaveUserDefaults(defaults.db);
	values_changed();	/* the old value released, and what another saved maybe read */
	if (seen)
		defaults.mtime = file_mtime();
}

/* waymaker --reload: the preferences read again and applied now */
void defaults_reload(void)
{
	if (defaults.db)
		WMSynchronizeUserDefaults(defaults.db);
	defaults.mtime = file_mtime();
	values_changed();
	preferences_apply(defaults.server);
}
