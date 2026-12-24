/*
 * rootmenu.c -- the root menu of Window Maker (rootmenu.c, menu.c)
 *
 * A click of the right button on the workspace background (or RootMenuKey,
 * F12) opens it under the pointer, with the pointer on its title. Its
 * entries are the user's, as in Window Maker: $XDG_CONFIG_HOME/waymaker/
 * WMRootMenu, the property list of ~/GNUstep/Defaults/WMRootMenu (or a
 * string, the path of a file with that list), read by libwings
 * (WMCreateMenuFromPropList, wmenufile.c): EXEC, SHEXEC, OPEN_MENU (files,
 * directories, the output of commands), OPEN_PLMENU, WORKSPACE_MENU,
 * WINDOWS_MENU, EXIT, SHUTDOWN, HIDE_OTHERS, SHOW_ALL, ARRANGE_CASCADE,
 * ARRANGE_GRID, ARRANGE_SIDE_BY_SIDE, ARRANGE_STACKED, ARRANGE_MENU (Windows: the
 * window list as a submenu, the arrangements, Select, Select All,
 * Add to Group, Remove from Group and the groups: arrange.c, winmenu.c), ... and SHORTCUT
 * keys, which work everywhere as in Window Maker. Without the file, a menu
 * of our own: the applications of the system by category with the icons
 * of the theme, a terminal, the workspaces, the windows, the session. The
 * file is read again when it changed, the next time the menu opens; the
 * torn off menus come back from the new one.
 *
 * Every behaviour of Window Maker's menus is libwings' (src/wmenu.c):
 * smart submenus, scrolling at the edges, tearing off by the title,
 * shading, lowering, the keyboard. The torn off menus are kept in WMState
 * ("Menus") and come back after a restart.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

#define MAX_SHORTCUTS 128

static struct {
	struct wm_server *server;
	WMMenu *menu;
	time_t mtime;	/* of WMRootMenu when read; 0: the default menu */
	char terminal[512];	/* session_terminal when read: another one chosen */
	unsigned long apps;	/* WMApplicationsMenuStamp when read: the applications menu changed */
	bool fromFile;
	struct {
		uint32_t mods;
		xkb_keysym_t sym;
		WMMenuItem *item;
	} shortcuts[MAX_SHORTCUTS];
	int nshortcuts;
} root;

static char *menu_path(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char *path = malloc(1024);

	if (path == NULL)
		return NULL;
	if (xdg && *xdg)
		snprintf(path, 1024, "%s/waymaker/WMRootMenu", xdg);
	else
		snprintf(path, 1024, "%s/.config/waymaker/WMRootMenu", home ? home : ".");
	return path;
}

/* --- the commands of the entries ------------------------------------------------ */

static void hide_others(void)
{
	struct wm_view *focused = NULL, *v, *tmp;

	wl_list_for_each(v, &root.server->views, link)
		if (v->focused)
			focused = v;
	wl_list_for_each_safe(v, tmp, &root.server->views, link)
		if (v != focused && v->mapped && !v->minimized && view_on_screen(v) &&
		    !(focused && view_app_id(focused) && view_app_id(v) &&
		      strcmp(view_app_id(focused), view_app_id(v)) == 0))
			view_minimize(v);
}

static void show_all(void)
{
	struct wm_view *v;

	wl_list_for_each(v, &root.server->views, link)
		if (v->mapped && v->minimized && (v->omnipresent || v->workspace == workspace_current()))
			view_restore(v);
	workspace_focus_top(root.server);
}

/*
 * A command line waiting for an answer (%a) or for the selection (%s): what
 * is expanded already, and the rest, expanded when the text comes (the text
 * itself is not read for macros).
 */
struct pending_line {
	char *done;
	char *rest;
};

static void expand(const char *done, const char *line);

static void resume(const char *text, void *data)
{
	struct pending_line *p = data;
	char *prefix = malloc(strlen(p->done) + strlen(text) + 1);

	if (prefix) {
		strcpy(prefix, p->done);
		strcat(prefix, text);
		expand(prefix, p->rest);
		free(prefix);
	}
	free(p->done);
	free(p->rest);
	free(p);
}

static void asked(WMInputPanel *panel, const char *text, void *data)
{
	struct pending_line *p = data;

	(void)panel;
	if (text) {
		resume(text, p);
	} else {
		/* cancelled: nothing runs */
		free(p->done);
		free(p->rest);
		free(p);
	}
}

static struct pending_line *pending(const char *done, const char *rest)
{
	struct pending_line *p = calloc(1, sizeof(*p));

	if (p) {
		p->done = strdup(done);
		p->rest = strdup(rest);
		if (p->done == NULL || p->rest == NULL) {
			free(p->done);
			free(p->rest);
			free(p);
			p = NULL;
		}
	}
	return p;
}

/* the selection as it comes: one line, as Window Maker takes it */
static void selection_text(const char *text, void *data)
{
	char *one = strdup(text), *nl;

	if (one == NULL) {
		resume("", data);
		return;
	}
	nl = strpbrk(one, "\r\n");
	if (nl)
		*nl = 0;
	resume(one, data);
	free(one);
}

/*
 * The macros of Window Maker's command lines (ExpandOptions in misc.c):
 * %a(Title,Prompt) asks for text (a panel; the command runs when it is
 * answered, nothing when cancelled), %s the primary selection (or the
 * clipboard), %w the focused window (its app_id: Wayland has no window
 * ids), %W the workspace (hex, from 1), %% a percent sign, \n \t \r.
 */
static void expand(const char *done, const char *line)
{
	char *out = malloc(strlen(done) + strlen(line) * 2 + 512), *o = out;
	const char *p;

	if (out == NULL)
		return;
	strcpy(out, done);
	o = out + strlen(out);
	for (p = line; *p; p++) {
		if (*p == '\\' && p[1]) {
			p++;
			*o++ = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : *p;
			continue;
		}
		if (*p != '%' || p[1] == 0) {
			*o++ = *p;
			continue;
		}
		p++;
		if (*p == '%') {
			*o++ = '%';
		} else if (*p == 'W') {
			o += sprintf(o, "0x%x", (unsigned)workspace_current() + 1);
		} else if (*p == 'w') {
			struct wm_view *v;

			wl_list_for_each(v, &root.server->views, link)
				if (v->focused && view_app_id(v)) {
					o += snprintf(o, 256, "%s", view_app_id(v));
					break;
				}
		} else if (*p == 's') {
			struct pending_line *wait;

			*o = 0;
			wait = pending(out, p + 1);
			free(out);
			if (wait)
				selection_read_text(root.server, selection_text, wait);
			return;
		} else if ((*p == 'a' || *p == 'A') && p[1] == '(') {
			/* %a(Title,Prompt): ask, then go on with the rest */
			const char *args = p + 2, *end = strchr(args, ')'), *comma;
			char title[128] = "", prompt[256] = "";
			struct pending_line *wait;

			if (end == NULL)
				break;
			comma = memchr(args, ',', (size_t)(end - args));
			snprintf(title, sizeof(title), "%.*s", (int)((comma ? comma : end) - args), args);
			if (title[0] == 0)
				snprintf(title, sizeof(title), "%s", _("Run"));
			if (comma)
				snprintf(prompt, sizeof(prompt), "%.*s", (int)(end - comma - 1), comma + 1);
			*o = 0;
			wait = pending(out, end + 1);
			free(out);
			if (wait) {
				WMShowInputPanel(frame_screen(), NULL, title, prompt, "", _("OK"), _("Cancel"), asked, wait);
				embed_run();
			}
			return;
		} else {
			*o++ = '%';
			*o++ = *p;
		}
	}
	*o = 0;
	spawn(out);
	free(out);
}

static void exec_expanded(const char *line)
{
	expand("", line);
}

static void info_closed(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)result;
	(void)data;
}

/* Window Maker's Legal panel; its Info panel is About in WPrefs (INFO_PANEL) */
static void legal_panel(void)
{
	const char *legal_text =
		_("Waymaker is free software: you can redistribute it and/or modify it\n"
		  "under the terms of the GNU General Public License, version 3 or later.\n"
		  "It comes WITHOUT ANY WARRANTY. Parts come from Window Maker (GPL 2 or later).");

	WMSetAlertPanelIconName(WMShowAlertPanel(frame_screen(), NULL, _("Legal"), legal_text, _("OK"), NULL, NULL,
						 info_closed, NULL), "document-license");
	embed_run();
}

/* --- the power of the computer (libwings finds how on this system) --------------------- */

static const struct {
	const char *command, *question, *button;
	WMPowerAction action;
} powers[] = {
	{ "POWEROFF", N_("Power off the computer?\nUnsaved work in open windows is lost."), N_("Power Off"), WMPowerOff },
	{ "REBOOT", N_("Reboot the computer?\nUnsaved work in open windows is lost."), N_("Reboot"), WMPowerReboot },
	{ "SUSPEND", NULL, NULL, WMPowerSuspend },
	{ "HIBERNATE", NULL, NULL, WMPowerHibernate },
};

static void power_confirmed(WMAlertPanel *panel, int result, void *data)
{
	const char *command = WMPowerActionCommand((WMPowerAction)(intptr_t)data);

	if (result == WAPRDefault && command) {
		session_leaving(root.server, panel);	/* before the system ends the programs */
		spawn(command);
	}
}

/* true when command is one of them; power off and reboot ask first */
static bool run_power(const char *command)
{
	size_t i;

	for (i = 0; i < sizeof(powers) / sizeof(powers[0]); i++) {
		if (strcmp(command, powers[i].command) != 0)
			continue;
		if (!WMPowerActionAvailable(powers[i].action)) {
			wlr_log(WLR_INFO, "WMRootMenu: %s: this system cannot", command);
		} else if (powers[i].question) {
			WMAlertPanel *panel = WMShowAlertPanel(frame_screen(), NULL, _(powers[i].button), _(powers[i].question),
							       _(powers[i].button), _("Cancel"), NULL, power_confirmed,
							       (void *)(intptr_t)powers[i].action);

			WMSetAlertPanelIconName(panel, powers[i].action == WMPowerReboot ? "system-reboot" : "system-shutdown");
			session_leave_switch(panel);
			embed_run();
		} else {
			spawn(WMPowerActionCommand(powers[i].action));
		}
		return true;
	}
	return false;
}

/* --- leaving: EXIT asks first, as Window Maker's (EXIT QUICK does not) ------------------ */

static void exit_confirmed(WMAlertPanel *panel, int result, void *data)
{
	(void)data;
	if (result == WAPRDefault) {
		session_leaving(root.server, panel);
		session_logout(root.server);
	}
}

static void exit_session(const char *parameter)
{
	if (parameter && strcasecmp(parameter, "QUICK") == 0) {
		session_logout(root.server);
		return;
	}
	WMAlertPanel *panel = WMShowAlertPanel(frame_screen(), NULL, _("Exit"),
					       _("Exit Waymaker?\nUnsaved work in open windows is lost."), _("Exit"),
					       _("Cancel"), NULL, exit_confirmed, NULL);

	WMSetAlertPanelIconName(panel, "system-log-out");
	session_leave_switch(panel);
	embed_run();
}

static void build(void);

/* ARRANGE_...: the arrangements of arrange.c, from the focused window */
static bool run_arrange(const char *command)
{
	static const struct {
		const char *command;
		enum arrange_mode mode;
	} modes[] = { { "ARRANGE_CASCADE", ARRANGE_CASCADE }, { "ARRANGE_GRID", ARRANGE_GRID },
		      { "ARRANGE_SIDE_BY_SIDE", ARRANGE_SIDE_BY_SIDE }, { "ARRANGE_STACKED", ARRANGE_STACKED } };
	struct wm_view *v, *focused = NULL;
	size_t i;

	for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
		if (strcmp(command, modes[i].command) != 0)
			continue;
		wl_list_for_each(v, &root.server->views, link)
			if (v->focused && v->mapped)
				focused = v;
		arrange_windows(root.server, focused, modes[i].mode);
		return true;
	}
	return false;
}

static void run(const char *command, const char *parameter, void *data)
{
	(void)data;
	if (strcmp(command, "EXEC") == 0 || strcmp(command, "SHEXEC") == 0) {
		if (parameter)
			exec_expanded(parameter);
	} else if (strcmp(command, "EXIT") == 0 || strcmp(command, "SHUTDOWN") == 0) {
		exit_session(parameter);	/* the session of the compositor ends, once confirmed */
	} else if (strcmp(command, "RESTART") == 0) {
		/* clients cannot outlive a Wayland compositor: Window Maker's restart
		 * becomes reading the menu again (the preferences are read as they change) */
		root.mtime = -1;	/* read again at the next opening (not inside one of its own entries) */
		root.fromFile = false;
	} else if (strcmp(command, "INFO_PANEL") == 0) {
		spawn("WPrefs about");	/* who made Waymaker, its version, the computer: as the Dock's main tile */
	} else if (strcmp(command, "LEGAL_PANEL") == 0) {
		legal_panel();
	} else if (run_power(command)) {
		/* done */
	} else if (run_arrange(command)) {
		/* done */
	} else if (strcmp(command, "HIDE_OTHERS") == 0) {
		hide_others();
	} else if (strcmp(command, "SHOW_ALL") == 0) {
		show_all();
	} else if (strcmp(command, "SAVE_SESSION") == 0) {
		session_save(root.server);
	} else if (strcmp(command, "CLEAR_SESSION") == 0) {
		session_clear();
	} else if (strcmp(command, "REFRESH") == 0 || strcmp(command, "ARRANGE_ICONS") == 0) {
		/* nothing to do here: the scene repaints itself, appicons are kept in order */
	} else {
		wlr_log(WLR_INFO, "WMRootMenu: %s is not supported yet", command);
	}
}

static WMMenu *submenu(const char *command, void *data)
{
	(void)data;
	if (strcmp(command, "WORKSPACE_MENU") == 0)
		return workspace_menu();
	if (strcmp(command, "WINDOWS_MENU") == 0)
		return winlist_menu();
	if (strcmp(command, "ARRANGE_MENU") == 0)
		return arrange_menu();	/* the arrangements, the focused window into a group or out, the groups */
	return NULL;
}

static const WMMenuCommands commands = { run, submenu, NULL };

/* --- building ---------------------------------------------------------------------- */

/* a text as a quoted string of a property list */
static void pl_quote(const char *text, char *out, size_t size)
{
	size_t k = 0;

	if (size < 3)
		return;
	out[k++] = '"';
	for (; *text && k + 3 < size; text++) {
		if (*text == '"' || *text == '\\')
			out[k++] = '\\';
		out[k++] = *text;
	}
	out[k++] = '"';
	out[k] = 0;
}

static WMMenu *default_menu(WMScreen *scr)
{
	char text[4096];
	WMPropList *def;
	WMMenu *menu;

	/*
	 * Exit: the session, and the computer as this system can (suspend and
	 * hibernate only where they work). HIDE_OTHERS and SHOW_ALL still work
	 * in a WMRootMenu of one's own; the window menu has Hide Others.
	 */
	{
		/* the titles in the language of the session, quoted for the property list */
		char t[10][192];
		const char *titles[10] = { "Waymaker", _("Applications"), _("Terminal"), _("Workspaces"), _("Windows"),
					   _("Exit"), _("Exit Waymaker"), _("Suspend"), _("Hibernate"), _("Reboot") };
		char power[192], quoted[512], *terminal = quoted + 1;	/* a command of any length that fits, quoted */
		int i;

		pl_quote(session_terminal(root.server), quoted, sizeof(quoted));
		quoted[strlen(quoted) - 1] = 0;

		for (i = 0; i < 10; i++)
			pl_quote(titles[i], t[i], sizeof(t[i]));
		pl_quote(_("Power Off"), power, sizeof(power));
		snprintf(text, sizeof(text),
			 "(%s,"
			 " (%s, APPLICATIONS_MENU),"
			 " (%s, ICON, \"utilities-terminal\", EXEC, \"%s\"),"
			 " (%s, WORKSPACE_MENU),"
			 " (%s, ICON, \"preferences-system-windows\", ARRANGE_MENU),"
			 " (%s, ICON, \"system-shutdown\","
			 "  (%s, EXIT)"
			 "%s%s%s%s%s%s%s%s%s%s%s%s))",
			 t[0], t[1], t[2], terminal, t[3], t[4], t[5], t[6],
			 WMPowerActionAvailable(WMPowerSuspend) ? ", (" : "", WMPowerActionAvailable(WMPowerSuspend) ? t[7] : "",
			 WMPowerActionAvailable(WMPowerSuspend) ? ", SUSPEND)" : "",
			 WMPowerActionAvailable(WMPowerHibernate) ? ", (" : "", WMPowerActionAvailable(WMPowerHibernate) ? t[8] : "",
			 WMPowerActionAvailable(WMPowerHibernate) ? ", HIBERNATE)" : "",
			 WMPowerActionAvailable(WMPowerReboot) ? ", (" : "", WMPowerActionAvailable(WMPowerReboot) ? t[9] : "",
			 WMPowerActionAvailable(WMPowerReboot) ? ", REBOOT)" : "",
			 WMPowerActionAvailable(WMPowerOff) ? ", (" : "", WMPowerActionAvailable(WMPowerOff) ? power : "",
			 WMPowerActionAvailable(WMPowerOff) ? ", POWEROFF)" : "");
	}
	def = WMCreatePropListFromDescription(text);
	menu = def ? WMCreateMenuFromPropList(scr, def, &commands) : NULL;
	if (def)
		WMReleasePropList(def);
	return menu ? menu : WMCreateMenu(scr, "Waymaker");
}

static void add_shortcut(WMMenuItem *item, const char *text, void *data)
{
	(void)data;
	if (root.nshortcuts < MAX_SHORTCUTS &&
	    defaults_parse_key(root.server, text, &root.shortcuts[root.nshortcuts].mods,
			       &root.shortcuts[root.nshortcuts].sym)) {
		char label[64];

		root.shortcuts[root.nshortcuts].item = item;
		root.nshortcuts++;
		/* shown with the modifier of the session */
		defaults_key_label(root.server, text, label, sizeof(label));
		WMSetMenuItemShortcut(item, label);
	}
}

static void build(void)
{
	WMScreen *scr = frame_screen();
	char *path = menu_path();
	struct stat st;
	WMPropList *state = NULL;

	if (root.menu) {
		/* the torn off menus of the old one come back from the new one */
		state = WMGetTornOffMenusState();
		WMDestroyMenu(root.menu);
		root.menu = NULL;
	}
	root.nshortcuts = 0;
	root.fromFile = false;
	root.apps = WMApplicationsMenuStamp();
	snprintf(root.terminal, sizeof(root.terminal), "%s", session_terminal(root.server));
	if (path && stat(path, &st) == 0) {
		root.mtime = st.st_mtime;
		/* a property list menu or an old text menu; or a string: the path of one */
		root.menu = WMCreateMenuFromFile(scr, path, &commands);
		if (root.menu == NULL) {
			WMPropList *def = WMReadPropListFromFile(path);

			if (def) {
				root.menu = WMCreateMenuFromPropList(scr, def, &commands);
				WMReleasePropList(def);
			}
		}
		if (root.menu == NULL)
			wlr_log(WLR_ERROR, "%s: not a menu (a property list as Window Maker's WMRootMenu)", path);
		root.fromFile = root.menu != NULL;
	} else {
		root.mtime = 0;
	}
	free(path);
	if (root.menu == NULL)
		root.menu = default_menu(scr);
	WMForEachMenuShortcut(root.menu, add_shortcut, NULL);
	menus_apply_fonts();	/* the fonts of the preferences */
	menus_apply_behaviour();
	if (state) {
		WMRestoreTornOffMenus(root.menu, state);
		WMReleasePropList(state);
	}
}

/* WMRootMenu changed since it was read (or appeared, or went away), or the applications menu */
static bool changed(void)
{
	char *path = menu_path();
	struct stat st;
	bool exists = path && stat(path, &st) == 0, result;

	result = exists ? (st.st_mtime != root.mtime || !root.fromFile) : root.mtime != 0;
	/* the applications menu: its .menu files, the applications or their directories */
	result = result || WMApplicationsMenuStamp() != root.apps ||
		 strncmp(root.terminal, session_terminal(root.server), sizeof(root.terminal) - 1) != 0;
	free(path);
	return result;
}

void rootmenu_init(struct wm_server *server)
{
	root.server = server;
}

static WMMenu *root_menu(void)
{
	if (root.menu == NULL || (!WMIsMenuVisible(root.menu) && changed()))
		build();
	return root.menu;
}

/*
 * Under the pointer, the pointer on the middle of its title (Window
 * Maker's OpenRootMenu); from the keyboard its first entry is selected. A
 * second time closes it.
 */
/*
 * Where a menu opened under the pointer goes: centered on it, its title under
 * it, and whole on the monitor of the pointer. Centered at the left edge of a
 * monitor it would start on the one beside it, and be kept there (a hot
 * corner at the bottom left of the right monitor opened the menu on the left).
 */
void menu_origin(struct wm_server *server, int px, int py, int w, int h, int *x, int *y)
{
	struct wlr_box b;

	*x = px - w / 2;
	*y = py - 8;
	if (server == NULL || monitor_at(server, px, py, &b) == NULL)
		return;
	if (*x + w > b.x + b.width)
		*x = b.x + b.width - w;
	if (*y + h > b.y + b.height)
		*y = b.y + b.height - h;
	if (*x < b.x)
		*x = b.x;
	if (*y < b.y)
		*y = b.y;
}

void rootmenu_open(struct wm_server *server, int x, int y, bool keyboard)
{
	WMMenu *menu = root_menu();
	WMSize size;

	if (WMIsMenuVisible(menu)) {
		WMCloseMenu(menu);
	} else {
		size = WMGetMenuSize(menu);
		menu_origin(server, x, y, (int)size.width, (int)size.height, &x, &y);
		if (keyboard)
			WMPopUpMenuForKeyboard(menu, NULL, x, y);
		else
			WMPopUpMenuFromView(menu, NULL, x, y);
	}
	embed_run();
}

/*
 * A menu beside a tile (of the Dock, the Workspaces Dock, the icon yard),
 * on the side named (EDGE_LEFT: left of it...), lined up with it;
 * EDGE_NONE: the side of the monitor with the most room. Whole on the
 * monitor of the tile. False when the tile is on no monitor.
 */
bool menu_popup_beside(struct wm_server *server, WMMenu *menu, const struct wlr_box *tile, int side)
{
	struct wlr_box b;
	WMSize size;
	int w, h, x, y;

	if (monitor_at(server, tile->x + tile->width / 2, tile->y + tile->height / 2, &b) == NULL)
		return false;
	size = WMGetMenuSize(menu);
	w = (int)size.width;
	h = (int)size.height;
	if (side == EDGE_NONE) {
		/* the roomiest of the four, sideways first when as roomy (a menu is taller than wide) */
		int room[4] = { tile->x - b.x - w, b.x + b.width - tile->x - tile->width - w,
				tile->y - b.y - h, b.y + b.height - tile->y - tile->height - h };
		int e;

		side = EDGE_RIGHT;
		for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++)
			if (room[e] > room[side] + (e >= EDGE_TOP ? 0 : -1))
				side = e;
	}
	switch (side) {
	case EDGE_LEFT:
		x = tile->x - w;
		y = tile->y;
		break;
	case EDGE_RIGHT:
		x = tile->x + tile->width;
		y = tile->y;
		break;
	case EDGE_TOP:
		x = tile->x;
		y = tile->y - h;
		break;
	default:
		x = tile->x;
		y = tile->y + tile->height;
		break;
	}
	/* lined up with the tile, toward the inside of the monitor when it does not fit */
	if (x + w > b.x + b.width)
		x = side == EDGE_TOP || side == EDGE_BOTTOM ? tile->x + tile->width - w : b.x + b.width - w;
	if (y + h > b.y + b.height)
		y = side == EDGE_LEFT || side == EDGE_RIGHT ? tile->y + tile->height - h : b.y + b.height - h;
	if (x + w > b.x + b.width)
		x = b.x + b.width - w;
	if (y + h > b.y + b.height)
		y = b.y + b.height - h;
	if (x < b.x)
		x = b.x;
	if (y < b.y)
		y = b.y;
	WMPopUpMenuFromView(menu, NULL, x, y);
	return true;
}

/* the root menu beside the Dock's main tile; a second time closes it */
void rootmenu_open_beside(struct wm_server *server, const struct wlr_box *tile, int side)
{
	WMMenu *menu = root_menu();

	if (WMIsMenuVisible(menu)) {
		WMCloseMenu(menu);
		embed_run();
		return;
	}
	if (!menu_popup_beside(server, menu, tile, side)) {
		rootmenu_open(server, tile->x + tile->width / 2, tile->y + tile->height / 2, false);
		return;
	}
	embed_run();
}

/* the SHORTCUT keys of the menu's entries, everywhere: true when one ran */
bool rootmenu_shortcut(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	int i;

	(void)server;
	root_menu();
	mods &= ~(WLR_MODIFIER_CAPS | WLR_MODIFIER_MOD2);
	for (i = 0; i < root.nshortcuts; i++)
		if (root.shortcuts[i].mods == mods &&
		    xkb_keysym_to_lower(root.shortcuts[i].sym) == xkb_keysym_to_lower(sym)) {
			WMPerformMenuItem(root.shortcuts[i].item);
			embed_run();
			return true;
		}
	return false;
}

static const char *dict_string(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(dict, k);

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/*
 * The custom shortcuts of WPrefs: CustomShortcuts = ({ Name = "Browser";
 * Key = "Mod+B"; Action = SHEXEC; Command = "firefox"; }, ...). Action is
 * one of the root menu's commands (SHEXEC when missing); WORKSPACE_MENU,
 * WINDOWS_MENU and ROOT_MENU open those menus under the pointer.
 */
bool rootmenu_custom_shortcut(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	WMPropList *list = defaults_get("CustomShortcuts");
	int i, n;

	if (list == NULL || !WMIsPLArray(list))
		return false;
	n = WMGetPropListItemCount(list);
	for (i = 0; i < n; i++) {
		WMPropList *d = WMGetFromPLArray(list, i);
		const char *key, *action, *command;

		if (!WMIsPLDictionary(d) || (key = dict_string(d, "Key")) == NULL ||
		    !defaults_key_matches(server, key, mods, sym))
			continue;
		action = dict_string(d, "Action");
		command = dict_string(d, "Command");
		if (action == NULL || *action == 0)
			action = "SHEXEC";
		if (strcmp(action, "ROOT_MENU") == 0) {
			rootmenu_open(server, (int)server->cursor->x, (int)server->cursor->y, true);
		} else if (strcmp(action, "WINDOWS_MENU") == 0) {
			winlist_open(server, (int)server->cursor->x, (int)server->cursor->y, true);
		} else if (strcmp(action, "WORKSPACE_MENU") == 0) {
			WMMenu *m = workspace_menu();

			if (m) {
				WMPopUpMenuForKeyboard(m, NULL, (int)server->cursor->x, (int)server->cursor->y);
				embed_run();
			}
		} else {
			run(action, command, NULL);
			embed_run();
		}
		return true;
	}
	return false;
}

static WMPropList *state_get(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = dict && WMIsPLDictionary(dict) ? WMGetFromPLDictionary(dict, k) : NULL;

	WMReleasePropList(k);
	return v;
}

/* the menus torn off in the last session, where they were */
void rootmenu_restore(struct wm_server *server)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL;

	(void)server;
	free(path);
	if (state) {
		WMRestoreTornOffMenus(root_menu(), state_get(state, "Menus"));
		WMReleasePropList(state);
		embed_run();
	}
}

/* at the end of the session: the torn off menus (of every menu: the window list too) into WMState */
void rootmenu_save(struct wm_server *server)
{
	char *path = state_path();
	WMPropList *state, *menus, *key;

	(void)server;
	if (path == NULL)
		return;
	state = WMReadPropListFromFile(path);
	if (state == NULL || !WMIsPLDictionary(state)) {
		if (state)
			WMReleasePropList(state);
		state = WMCreatePLDictionary(NULL, NULL);
	}
	menus = WMGetTornOffMenusState();
	key = WMCreatePLString("Menus");
	WMPutInPLDictionary(state, key, menus);
	WMReleasePropList(key);
	WMReleasePropList(menus);
	WMWritePropListToFile(state, path);
	WMReleasePropList(state);
	free(path);
}

/*
 * --- the fonts of the menus ----------------------------------------------------------------
 *
 * The root menu (with its submenus, the window list and the workspaces
 * menu, which are its submenus too) has fonts of its own, RootMenuTitleFont
 * and RootMenuTextFont, apart from those of the other menus (the Dock's, the
 * Workspaces Dock's, the window menus: MenuTitleFont, MenuTextFont); the
 * themes set the second ones, never the first.
 */

static void fonts_down(WMMenu *menu, WMFont *title, WMFont *text, int depth)
{
	int i;

	if (menu == NULL || depth > 12)
		return;
	WMSetMenuFonts(menu, title, text);
	for (i = 0; i < WMGetMenuItemCount(menu); i++)
		fonts_down(WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, i)), title, text, depth + 1);
}

/*
 * The fonts of the menus when the preferences name none: larger than the
 * toolkit's 12 pixels, which read too small on today's screens.
 */
#define MENU_TITLE_FONT "Sans:bold:pixelsize=15"
#define MENU_TEXT_FONT "Sans:pixelsize=15"

/* a font of the preferences, its default when the key is empty or names nothing there is */
static WMFont *menu_font(const char *key, const char *fallback)
{
	const char *name = defaults_string(key, NULL);
	WMFont *font = name && *name ? WMCreateFont(frame_screen(), name) : NULL;

	return font ? font : WMCreateFont(frame_screen(), fallback);
}

static void release_font(WMFont *font)
{
	if (font)
		WMReleaseFont(font);
}

/* the root menu's fonts on it and its submenus */
static void rootmenu_apply_fonts(void)
{
	WMFont *title = menu_font("RootMenuTitleFont", MENU_TITLE_FONT), *text = menu_font("RootMenuTextFont", MENU_TEXT_FONT);

	if (root.menu)
		fonts_down(root.menu, title, text, 0);
	fonts_down(winlist_menu(), title, text, 0);
	fonts_down(workspace_menu(), title, text, 0);
	release_font(title);
	release_font(text);
}

/* the fonts of the preferences on every menu of ours, and on those made later (the docks') */
void menus_apply_fonts(void)
{
	WMFont *title = menu_font("MenuTitleFont", MENU_TITLE_FONT), *text = menu_font("MenuTextFont", MENU_TEXT_FONT);

	WMSetMenuDefaultFonts(frame_screen(), title, text);
	winmenu_set_fonts(title, text);
	release_font(title);
	release_font(text);
	rootmenu_apply_fonts();
}

/* waymaker --reload: the menu read again at its next opening */
void rootmenu_reload(void)
{
	root.mtime = -1;
	root.fromFile = false;
}

/* one of the menu's commands, from elsewhere (the key shortcuts of keys.c) */
void rootmenu_run(const char *command, const char *parameter)
{
	run(command, parameter, NULL);
	embed_run();
}

/* CloseRootMenuByLeftOrRightMouseClick: true when the root menu was open and closed */
bool rootmenu_close_open(void)
{
	if (root.menu == NULL || !WMIsMenuVisible(root.menu))
		return false;
	WMCloseMenu(root.menu);
	embed_run();
	return true;
}
