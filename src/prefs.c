/*
 * prefs.c -- the preferences that change what is already on the screen
 *
 * When the Waymaker domain changes (WPrefs saved it; defaults.c watches
 * the file), what was built from it is built again: the background, the
 * fonts of the title bars and the menus, the speed of the mouse, the
 * layout and repeat of the keyboards, the places of the appicons. What
 * is read each time it is used (keys, options of the menus) needs
 * nothing here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <strings.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WBackend.h>

/* WindowTitleFont: the title bars repainted with it, the windows under taller or lower ones */
void frame_apply_fonts(struct wm_server *server)
{
	const char *name = defaults_string("WindowTitleFont", NULL);
	struct wm_view *v;

	/* the style first (a theme may have come), then its font; the widgets' colors (WMGLOBAL) */
	WMReloadDecorationStyle(frame_screen());
	WMReloadWidgetPalette(frame_screen());
	if (name)
		WMSetDecorationFont(frame_screen(), name);
	frame_shadow_reset();	/* the radius, the look: the shadows made again */
	wl_list_for_each(v, &server->views, link) {
		v->painted.valid = false;
		if (v->mapped)
			frame_update(v);
	}
}

/*
 * Window Maker's Menu Preferences on every menu (libwings): WrapMenus (YES:
 * submenus inside the screen; Window Maker's NO), ScrollableMenus (YES),
 * MenuScrollSpeed (fast), AlignSubmenus (NO), ViKeyMenus (NO).
 */
void menus_apply_behaviour(void)
{
	static const char *const speeds[] = { "ultraslow", "slow", "medium", "fast", "ultrafast" };
	const char *s = defaults_string("MenuScrollSpeed", "fast");
	int i, speed = 3;

	for (i = 0; i < 5; i++)
		if (strcasecmp(s, speeds[i]) == 0)
			speed = i;
	WMSetMenuBehaviour(defaults_bool("WrapMenus", true), defaults_bool("ScrollableMenus", true), speed,
			   defaults_bool("AlignSubmenus", false), defaults_bool("ViKeyMenus", false));
}

/*
 * Another language saved in WPrefs (Language in WMGLOBAL; libwings read it again in
 * WMReloadWidgetPalette): what was made in the old one made again in it. The dock's
 * and the Clip's menus are made at each opening, the dialogs when they show.
 */
static void language_changed(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	workspace_language_changed();	/* the names not given, the Workspaces menu */
	winmenu_language_changed();	/* the window menu, the window list */
	user_folders_check();
	rootmenu_reload();	/* the default menu, the applications' names: at the next opening */
}

/*
 * Other colors of the widgets (a light or a dark theme chosen in WPrefs): the
 * icons whose ink is that of the text (the icon themes made for KDE) drawn
 * again in them. The menus do it by themselves when they paint.
 */
static void palette_changed(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	frame_palette_changed();	/* the tiles, the switch panel */
	winmenu_palette_changed();	/* the window list */
	dock_repaint_all();
	clip_repaint();
}

/* --- icons installed, replaced or removed: the Dock, the menus and the panels drawn again -------- */

static struct wl_event_source *icons_timer;

static int icons_settled(void *data)
{
	WMReloadIcons(frame_screen());	/* palette_changed */
	dock_refresh(data);
	rootmenu_reload();
	WMWatchIconFolders();	/* the folders made meanwhile */
	return 0;
}

static int icons_changed(int fd, uint32_t mask, void *data)
{
	if (WMReadIconChanges())
		wl_event_source_timer_update(icons_timer, WM_ICONS_SETTLE_MS);
	return 0;
}

static void icons_watch(struct wm_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);
	int fd = WMWatchIconFolders();	/* each time: another theme may have been chosen */

	if (icons_timer || fd < 0)
		return;
	icons_timer = wl_event_loop_add_timer(loop, icons_settled, server);
	wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, icons_changed, server);
}

/* at the start: what is told when it changes, before any preference does */
void preferences_init(struct wm_server *server)
{
	WMAddNotificationObserver(language_changed, server, WMLanguageDidChangeNotification, NULL);
	WMAddNotificationObserver(palette_changed, server, WMPaletteDidChangeNotification, NULL);
	icons_watch(server);
}

void preferences_apply(struct wm_server *server)
{
	icons_watch(server);
	displays_apply(server);	/* first: the rest follows the monitors */
	background_apply(server);
	frame_apply_fonts(server);
	embed_apply_opacity();
	menus_apply_fonts();
	menus_apply_behaviour();
	input_apply_mouse(server);
	input_apply_keyboard(server);
	osk_apply();	/* the virtual keyboard's layout, VirtualKeyboard = Never */
	view_arrange_maximized(server);	/* WindowSnapGap: the tiled windows to their new parts */
	tile_size_update();
	dock_apply_behavior();
	clip_apply_behavior();
	workspace_apply_preferences();	/* DynamicWorkspaces: the empty ones go at once; WorkspaceCount */
	dock_repaint_all();
	clip_repaint();
	dock_refresh(server);
	dock_menus_refresh();	/* what is checked in the docks' menus kept on the screen */
	powerkey_apply(server);	/* PowerButtonAction: the power button ours or the system's */
	lid_apply(server);	/* LidCloseAction: the lid ours or the system's */
	idle_apply();	/* ScreenBlankDelay, AutoSuspendOn...: from now */
	shake_apply(server);	/* ShakeCursor */
}
