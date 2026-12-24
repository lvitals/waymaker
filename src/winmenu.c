/*
 * winmenu.c -- the window menu and the window list (Window Maker's
 * winmenu.c and the WindowList of rootmenu.c)
 *
 * The window menu opens with the right button on a title bar, under the
 * title, centred on the pointer and kept over the frame, or with
 * Ctrl+Escape for the focused window (Window Maker's WindowMenuKey):
 * Maximize, Miniaturize, Shade, Fullscreen, Hide, Hide Others, Options
 * (Keep on Top, Keep at Bottom), Launch (a new instance through its
 * .desktop file), Close, and Kill (the client is disconnected, as
 * XKillClient does).
 *
 * The window list opens with the middle button on the workspace: every
 * window with its icon, the focused one checked, the miniaturized ones with
 * a small square; picking one brings it forward. It can be torn off, and
 * the torn copy follows the windows (WMMenuChanged), kept in WMState as the
 * root menu's torn menus are.
 *
 * Both are WMMenus of libwings: the behaviour (submenus, keyboard, tearing
 * off) is the menus'; here are only the entries.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <wlr/xwayland/xwayland.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WBackend.h>	/* WMDecorationGroupColor: a group's color */

#define LIST_TITLE _("Window List")
#define ICON_CACHE 64

enum { W_MAXIMIZE, W_MINIATURIZE, W_SHADE, W_FULLSCREEN, W_HIDE, W_HIDE_OTHERS, W_MOVE_RESIZE, W_SELECT,
       W_ARRANGE, W_MOVE_TO, W_OPTIONS, W_LAUNCH, W_CLOSE, W_KILL, W_COUNT };
enum { O_TOP, O_BOTTOM, O_OMNIPRESENT, O_NO_TITLEBAR, O_NO_RESIZEBAR, O_NO_BORDER, O_COUNT };
/* Arrange Windows: the arrangements (in the order of enum arrange_mode), then the group's entries */
enum { A_CASCADE, A_GRID, A_SIDE_BY_SIDE, A_STACKED, A_COUNT, A_SELECT = A_COUNT, A_SELECT_ALL, A_ADD, A_REMOVE };

static struct {
	struct wm_server *server;
	WMMenu *menu, *options;	/* the window menu */
	WMMenuItem *items[W_COUNT], *optionItems[O_COUNT];
	/* Arrange Windows: the window menu's ([0], for its window) and the root menu's ([1], the focused one) */
	struct {
		WMMenu *menu, *groups;
	} arrange[2];
	struct wm_view *target;	/* the window the menu was opened for */
	WMMenu *list;	/* the window list */
	struct wl_event_source *idle;	/* the list rebuilt once the windows settled */
	bool target_shaded;
	WMAlertPanel *killPanel;
	struct wm_view *killView;
	struct {
		char *key;
		WMPixmap *pixmap;
	} icons[ICON_CACHE];
} wm;

void winmenu_init(struct wm_server *server)
{
	wm.server = server;
}

/* --- the window menu ------------------------------------------------------- */

static bool alive(struct wm_view *view)
{
	struct wm_view *v;

	if (view == NULL)
		return false;
	wl_list_for_each(v, &wm.server->views, link)
		if (v == view)
			return v->mapped;
	return false;
}

/* the windows of the same application (by app_id) */
static bool same_app(struct wm_view *a, struct wm_view *b)
{
	const char *x = view_app_id(a), *y = view_app_id(b);

	return x && y && strcmp(x, y) == 0;
}

static void do_maximize(struct wm_view *v)
{
	view_toggle_maximized(v);
}

/* the selected windows together, when the menu is of one of them */
static void each_selected(struct wm_view *v, void (*action)(struct wm_view *))
{
	struct wm_view *o, *tmp;

	if (!v->selected) {
		action(v);
		return;
	}
	wl_list_for_each_safe(o, tmp, &wm.server->views, link)
		if (o->selected && o->mapped)
			action(o);
}

static void miniaturize_one(struct wm_view *v)
{
	if (!v->minimized)
		view_minimize(v);
}

static void do_miniaturize(struct wm_view *v)
{
	each_selected(v, miniaturize_one);
}

static void shade_one(struct wm_view *v)
{
	view_set_shaded(v, !wm.target_shaded);
}

static void do_shade(struct wm_view *v)
{
	wm.target_shaded = v->shaded;	/* the others follow the window of the menu */
	each_selected(v, shade_one);
}

static void do_fullscreen(struct wm_view *v)
{
	view_toggle_fullscreen(v);
}

/* Hide: the application's windows out of sight (miniaturized here) */
static void do_hide(struct wm_view *v)
{
	struct wm_view *o, *tmp;

	wl_list_for_each_safe(o, tmp, &wm.server->views, link)
		if (o != v && same_app(o, v) && !o->minimized)
			view_minimize(o);
	view_minimize(v);
}

static void do_hide_others(struct wm_view *v)
{
	struct wm_view *o, *tmp;

	wl_list_for_each_safe(o, tmp, &wm.server->views, link)
		if (o != v && !same_app(o, v) && !o->minimized)
			view_minimize(o);
	view_activate(v);
}

static void do_launch(struct wm_view *v)
{
	WMDesktopEntry *entry = view_app_id(v) ? WMFindApplication(view_app_id(v)) : NULL;

	if (entry)
		WMLaunchDesktopEntry(entry, NULL, 0);
}

static void close_one(struct wm_view *v)
{
	view_close(v);
}

static void do_close(struct wm_view *v)
{
	each_selected(v, close_one);
}

static void do_move_resize(struct wm_view *v)
{
	kbdmove_start(v);
}

static void do_select(struct wm_view *v)
{
	view_toggle_selected(v);
}

static void do_omnipresent(struct wm_view *v)
{
	workspace_set_omnipresent(v, !v->omnipresent);
}

/* Kill: the client cut off, its windows go with it */
static void kill_now(struct wm_view *v)
{
	struct wl_client *client = view_client(v);

	if (v->xsurface && v->xsurface->pid > 0)
		kill(v->xsurface->pid, SIGKILL);	/* Xwayland is the client of all of them: the program itself */
	else if (client)
		wl_client_destroy(client);
}

static void kill_answer(WMAlertPanel *panel, int result, void *data)
{
	struct wm_view *v = data;

	(void)panel;
	wm.killPanel = NULL;
	if (result == WAPRDefault && alive(v))
		kill_now(v);
}

/*
 * As Window Maker asks before it (DontConfirmKill = NO): a panel, Return
 * kills, Escape keeps it.
 */
void winmenu_kill(struct wm_view *v)
{
	if (defaults_bool("DontConfirmKill", false)) {
		kill_now(v);
		return;
	}
	if (wm.killPanel)
		return;
	wm.killView = v;
	sound_play("warning");
	wm.killPanel = WMShowAlertPanel(frame_screen(), NULL, _("Kill Application"),
					_("This will kill the application.\nAny unsaved changes will be lost.\nPlease confirm."),
					_("Yes"), _("No"), NULL, kill_answer, v);
	WMSetAlertPanelIconName(wm.killPanel, "application-kill");	/* its window and a stop sign */
	embed_run();
}

static void do_kill(struct wm_view *v)
{
	winmenu_kill(v);
}

static void do_on_top(struct wm_view *v)
{
	view_set_level(v, v->level > 0 ? 0 : 1);
}

static void do_at_bottom(struct wm_view *v)
{
	view_set_level(v, v->level < 0 ? 0 : -1);
}

/* WMWindowAttributes for the window's class, kept (attributes.c) */
static void do_no_titlebar(struct wm_view *v)
{
	attributes_set(v, ATTR_NO_TITLEBAR, !v->attr[ATTR_NO_TITLEBAR]);
}

static void do_no_resizebar(struct wm_view *v)
{
	attributes_set(v, ATTR_NO_RESIZEBAR, !v->attr[ATTR_NO_RESIZEBAR]);
}

static void do_no_border(struct wm_view *v)
{
	attributes_set(v, ATTR_NO_BORDER, !v->attr[ATTR_NO_BORDER]);
}

static void window_action(WMWidget *self, void *data)
{
	void (*action)(struct wm_view *) = (void (*)(struct wm_view *))data;
	struct wm_view *v = wm.target;

	(void)self;
	wm.target = NULL;
	if (alive(v))
		action(v);
}

/* the actions as data of the entries: function pointers in a table */
static void (*const actions[])(struct wm_view *) = {
	[W_MAXIMIZE] = do_maximize, [W_MINIATURIZE] = do_miniaturize, [W_SHADE] = do_shade,
	[W_FULLSCREEN] = do_fullscreen, [W_HIDE] = do_hide, [W_HIDE_OTHERS] = do_hide_others,
	[W_LAUNCH] = do_launch, [W_CLOSE] = do_close, [W_KILL] = do_kill, [W_MOVE_RESIZE] = do_move_resize,
	[W_SELECT] = do_select,
};
static void (*const optionActions[])(struct wm_view *) = {
	[O_TOP] = do_on_top, [O_BOTTOM] = do_at_bottom, [O_OMNIPRESENT] = do_omnipresent,
	[O_NO_TITLEBAR] = do_no_titlebar, [O_NO_RESIZEBAR] = do_no_resizebar, [O_NO_BORDER] = do_no_border,
};

static void run_entry(WMWidget *self, void *data)
{
	int i = (int)(intptr_t)data;

	if (i >= 0 && i < W_COUNT && actions[i])
		window_action(self, (void *)actions[i]);
}

static void run_option(WMWidget *self, void *data)
{
	int i = (int)(intptr_t)data;

	if (i >= 0 && i < O_COUNT)
		window_action(self, (void *)optionActions[i]);
}

static WMMenuItem *add(WMMenu *menu, const char *title, const char *icon, WMAction *action, int index)
{
	WMMenuItem *item = WMAddMenuItem(menu, title, action, (void *)(intptr_t)index);

	if (icon)
		WMSetMenuItemIconName(menu, item, icon);
	return item;
}

/* the entries of the window menu and of its Options, in English (the language of the session where shown) */
static const char *const titles[W_COUNT] = {
	N_("Maximize"), N_("Miniaturize"), N_("Shade"), N_("Fullscreen"), N_("Hide"), N_("Hide Others"),
	N_("Resize/Move"), N_("Select"), N_("Arrange Windows"), N_("Move To"), N_("Options"), N_("Launch"), N_("Close"), N_("Kill")
};
static const char *const icons[W_COUNT] = {
	"window-maximize", "window-minimize", "go-up", "view-fullscreen", "view-conceal", NULL, "transform-move",
	"edit-select-all", "view-grid", "go-next", "preferences-system-windows", "list-add", "window-close", "process-stop"
};
static const char *const optionTitles[O_COUNT] = { N_("Keep on Top"), N_("Keep at Bottom"), N_("Omnipresent"),
	N_("No Title Bar"), N_("No Resize Bar"), N_("No Border") };
static const char *const arrangeTitles[A_COUNT] = { N_("Cascade"), N_("Grid"), N_("Side by Side"), N_("Stacked") };
static const char *const arrangeIcons[A_COUNT] = { "window-arrange-cascade", "window-arrange-grid",
						   "window-arrange-side-by-side", "window-arrange-stacked" };

/* --- Arrange Windows: the window menu's and the root menu's (arrange.c) ------------------- */

#define ARRANGE_TITLE _("Windows")	/* the root menu's: the window list and the arrangements together */
#define SWATCH 16	/* a group's color in its entry: a square this large, as the menus' icons */

/* the data of an entry: what it does (or the group it picks) and the menu it is in, [1] the root menu's */
#define ENTRY(what, root) ((void *)(intptr_t)((what) * 2 + (root)))

static struct wm_view *focused_view(void)
{
	struct wm_view *v;

	wl_list_for_each(v, &wm.server->views, link)
		if (v->focused && v->mapped)
			return v;
	return NULL;
}

/* the window an entry acts on: the root menu's the focused one, the window menu's its own */
static struct wm_view *arrange_target(bool root)
{
	struct wm_view *v = wm.target;

	if (root)
		return focused_view();
	wm.target = NULL;
	return alive(v) ? v : NULL;
}

/* what was done shows in the root menu's torn off, once the menu that ran it is done (refill) */
static void arrange_changed(void)
{
	winmenu_windows_changed(wm.server);
	embed_run();
}

static void run_arrange(WMWidget *self, void *data)
{
	static const enum arrange_mode modes[A_COUNT] = { ARRANGE_CASCADE, ARRANGE_GRID, ARRANGE_SIDE_BY_SIDE,
							  ARRANGE_STACKED };
	int d = (int)(intptr_t)data, what = d / 2;
	bool root = d % 2;
	struct wm_view *v = arrange_target(root);

	(void)self;
	if (what < A_COUNT && (root || v))	/* the selected windows (the focused window's group) */
		arrange_windows(wm.server, v, modes[what]);
	else if (what == A_ADD && v)
		arrange_add(wm.server, v);
	else if (what == A_REMOVE && v)
		arrange_remove(v);
	else if (what == A_SELECT && v && v->selected)
		arrange_remove(v);	/* out of its group too, back where it was */
	else if (what == A_SELECT && v)
		view_toggle_selected(v);	/* marked: of the group the next arrangement makes */
	else if (what == A_SELECT_ALL)
		arrange_select_screen(wm.server, v, !arrange_screen_selected(wm.server, v));
	arrange_changed();
}

static void pick_group(WMWidget *self, void *data)
{
	int d = (int)(intptr_t)data;

	(void)self;
	if (d % 2 == 0)
		wm.target = NULL;
	arrange_choose_group(wm.server, d / 2);
	arrange_changed();
}

/* a group's color as its entry's icon: a square, its edge darker, as the windows' outline shows it */
static WMPixmap *group_swatch(int color)
{
	WMScreen *scr = frame_screen();
	RColor c = WMGetRColorFromColor(WMDecorationGroupColor(scr, color));
	RImage *img = RCreateImage(SWATCH, SWATCH, True);
	WMPixmap *pix;
	int x, y;

	if (img == NULL)
		return NULL;
	for (y = 0; y < SWATCH; y++)
		for (x = 0; x < SWATCH; x++) {
			unsigned char *p = img->data + (y * SWATCH + x) * 4;
			bool in = x >= 2 && x < SWATCH - 2 && y >= 2 && y < SWATCH - 2;
			bool edge = in && (x == 2 || y == 2 || x == SWATCH - 3 || y == SWATCH - 3);

			p[0] = edge ? c.red * 3 / 5 : c.red;
			p[1] = edge ? c.green * 3 / 5 : c.green;
			p[2] = edge ? c.blue * 3 / 5 : c.blue;
			p[3] = in ? 255 : 0;
		}
	pix = WMCreatePixmapFromRImage(scr, img, 0);
	RReleaseImage(img);
	return pix;
}

/* each group: its color, its number and arrangement, its windows at the right; the current one checked */
static void fill_groups(int root, const struct arrange_group *list, int n)
{
	WMMenu *groups = wm.arrange[root].groups;
	int i;

	WMRemoveAllMenuItems(groups);
	for (i = 0; i < n; i++) {
		char title[192], count[16];
		WMMenuItem *item;
		WMPixmap *pix;

		snprintf(title, sizeof(title), _("Group %d: %s"), list[i].id + 1, _(arrangeTitles[list[i].mode]));
		item = WMAddMenuItem(groups, title, pick_group, ENTRY(list[i].id, root));
		if ((pix = group_swatch(list[i].color)) != NULL) {
			WMSetMenuItemPixmap(item, pix);
			WMReleasePixmap(pix);
		}
		WMSetMenuItemState(item, list[i].current);
		snprintf(count, sizeof(count), "%d", list[i].count);
		WMSetMenuItemShortcut(item, count);
	}
	WMMenuChanged(groups);
}

/*
 * The arrangements, each with its icon; Select (the window marked for a
 * group, or no longer) and Select All (the monitor's windows of no group);
 * Add to Group (the window into the current one, or marked for the next
 * when there is none yet), Remove from Group (out of its own, deselected);
 * Groups, only while there are groups: picking one makes it the current one.
 */
static WMMenu *window_list(void);

static void fill_arrange(int root, struct wm_view *v)
{
	WMMenu *menu = wm.arrange[root].menu;
	struct arrange_group *list = NULL;
	WMMenuItem *item;
	int i, n;

	WMRemoveAllMenuItems(menu);
	if (root) {
		/* the root menu's Windows: the window list first, a menu of its own (only the list) */
		item = WMAddMenuItem(menu, LIST_TITLE, NULL, NULL);
		WMSetMenuItemSubmenu(item, window_list());	/* shared: not destroyed with the entry */
		WMSetMenuItemIconName(menu, item, "view-list-symbolic");
		WMAddMenuSeparator(menu);
	}
	for (i = 0; i < A_COUNT; i++)
		add(menu, _(arrangeTitles[i]), arrangeIcons[i], run_arrange, i * 2 + root);
	WMAddMenuSeparator(menu);
	item = add(menu, v && v->selected ? _("Deselect") : _("Select"), "edit-select-all", run_arrange,
		   A_SELECT * 2 + root);
	WMSetMenuItemEnabled(item, v != NULL);
	item = add(menu, arrange_screen_selected(wm.server, v) ? _("Deselect All") : _("Select All"),
		   "edit-select-all", run_arrange, A_SELECT_ALL * 2 + root);
	WMSetMenuItemEnabled(item, root || v != NULL);
	WMAddMenuSeparator(menu);
	item = add(menu, _("Add to Group"), "window-group-add", run_arrange, A_ADD * 2 + root);
	WMSetMenuItemEnabled(item, arrange_can_add(wm.server, v));
	item = add(menu, _("Remove from Group"), "window-group-remove", run_arrange, A_REMOVE * 2 + root);
	WMSetMenuItemEnabled(item, arrange_can_remove(v));
	n = arrange_groups(wm.server, v, NULL, 0);
	if (n > 0 && (list = calloc((size_t)n, sizeof(*list))) != NULL) {
		n = arrange_groups(wm.server, v, list, n);
		fill_groups(root, list, n);
		/* shared, not the entry's: removed with it, not destroyed */
		item = WMAddMenuItem(menu, _("Groups"), NULL, NULL);
		WMSetMenuItemSubmenu(item, wm.arrange[root].groups);
		WMSetMenuItemIconName(menu, item, "window-groups");
	}
	free(list);
	WMMenuChanged(menu);
}

static void create_arrange(int root)
{
	WMScreen *scr = frame_screen();

	/* the window menu's has no title, as the menu it is in; the root menu's is torn off by its */
	wm.arrange[root].menu = WMCreateMenu(scr, root ? ARRANGE_TITLE : NULL);
	wm.arrange[root].groups = WMCreateMenu(scr, root ? _("Groups") : NULL);
	WMSetMenuShowsIndicators(wm.arrange[root].groups, True);
}

static void fill_root_arrange(WMMenu *menu, void *data)
{
	(void)menu;
	(void)data;
	fill_arrange(1, focused_view());
}

/* ARRANGE_MENU of the root menu: the same entries, for the focused window */
WMMenu *arrange_menu(void)
{
	if (wm.arrange[1].menu == NULL) {
		create_arrange(1);
		WMSetMenuFillAction(wm.arrange[1].menu, fill_root_arrange, NULL);
		fill_arrange(1, focused_view());
	}
	return wm.arrange[1].menu;
}

static void build_window_menu(WMScreen *scr)
{
	int i;

	/* no title, as Window Maker's: it is not torn off */
	wm.menu = WMCreateMenu(scr, NULL);
	wm.options = WMCreateMenu(scr, NULL);
	WMSetMenuShowsIndicators(wm.options, True);
	for (i = 0; i < O_COUNT; i++) {
		if (i == O_NO_TITLEBAR)	/* the frame's, for the window's class */
			WMAddMenuSeparator(wm.options);
		wm.optionItems[i] = add(wm.options, _(optionTitles[i]), NULL, run_option, i);
	}
	create_arrange(0);	/* its entries made for the window, when the menu opens (update_window_menu) */
	for (i = 0; i < W_COUNT; i++) {
		if (i == W_MOVE_TO) {
			wm.items[i] = WMAddMenuItem(wm.menu, _(titles[i]), NULL, NULL);
			WMSetMenuItemIconName(wm.menu, wm.items[i], icons[i]);
		} else if (i == W_OPTIONS || i == W_ARRANGE) {
			wm.items[i] = WMAddMenuSubmenu(wm.menu, _(titles[i]), i == W_OPTIONS ? wm.options : wm.arrange[0].menu);
			WMSetMenuItemIconName(wm.menu, wm.items[i], icons[i]);
		} else {
			wm.items[i] = add(wm.menu, _(titles[i]), icons[i], run_entry, i);
		}
	}
}

static void update_window_menu(struct wm_view *v);
static void fill_list(void);

/* another language: the entries in it, where they are (the root menu may hold the window list) */
void winmenu_language_changed(void)
{
	int i;

	if (wm.menu) {
		for (i = 0; i < W_COUNT; i++)
			WMSetMenuItemTitle(wm.items[i], _(titles[i]));
		for (i = 0; i < O_COUNT; i++)
			WMSetMenuItemTitle(wm.optionItems[i], _(optionTitles[i]));
		if (alive(wm.target))
			update_window_menu(wm.target);
		WMMenuChanged(wm.menu);
		WMMenuChanged(wm.options);
	}
	if (wm.arrange[1].menu) {
		WMSetMenuTitle(wm.arrange[1].menu, ARRANGE_TITLE);
		WMSetMenuTitle(wm.arrange[1].groups, _("Groups"));
		fill_arrange(1, focused_view());
	}
	if (wm.list) {
		WMSetMenuTitle(wm.list, LIST_TITLE);
		fill_list();
	}
}

/* other colors of the palette: the applications' icons of the window list drawn again in them */
void winmenu_palette_changed(void)
{
	int i;

	for (i = 0; i < ICON_CACHE && wm.icons[i].key; i++) {
		free(wm.icons[i].key);
		if (wm.icons[i].pixmap)
			WMReleasePixmap(wm.icons[i].pixmap);
		wm.icons[i].key = NULL;
		wm.icons[i].pixmap = NULL;
	}
	if (wm.list)
		fill_list();
}

/* the entries as the window is now: Unmaximize when maximized, and so on */
static void update_window_menu(struct wm_view *v)
{
	const char *app = view_app_id(v);

	WMSetMenuItemTitle(wm.items[W_MAXIMIZE], v->maximized ? _("Unmaximize") : _("Maximize"));
	WMSetMenuItemEnabled(wm.items[W_MAXIMIZE], v->maximized || !view_fixed_size(v));
	WMSetMenuItemTitle(wm.items[W_SHADE], v->shaded ? _("Unshade") : _("Shade"));
	WMSetMenuItemEnabled(wm.items[W_SHADE], v->ssd && !v->fullscreen);
	WMSetMenuItemTitle(wm.items[W_FULLSCREEN], v->fullscreen ? _("Leave Fullscreen") : _("Fullscreen"));
	WMSetMenuItemEnabled(wm.items[W_LAUNCH], app && WMFindApplication(app) != NULL);
	WMSetMenuItemState(wm.optionItems[O_TOP], v->level > 0);
	WMSetMenuItemState(wm.optionItems[O_BOTTOM], v->level < 0);
	WMSetMenuItemState(wm.optionItems[O_OMNIPRESENT], v->omnipresent);
	if (!v->attr_loaded)
		attributes_load(v);
	WMSetMenuItemState(wm.optionItems[O_NO_TITLEBAR], v->attr[ATTR_NO_TITLEBAR]);
	WMSetMenuItemState(wm.optionItems[O_NO_RESIZEBAR], v->attr[ATTR_NO_RESIZEBAR]);
	WMSetMenuItemState(wm.optionItems[O_NO_BORDER], v->attr[ATTR_NO_BORDER]);
	WMSetMenuItemTitle(wm.items[W_SELECT], v->selected ? _("Deselect") : _("Select"));
	WMSetMenuItemEnabled(wm.items[W_MOVE_RESIZE], !v->maximized && !v->fullscreen);
	/* the workspaces, shared with workspace.c, made for this window */
	WMSetMenuItemSubmenu(wm.items[W_MOVE_TO], workspace_move_menu(v));
	WMSetMenuItemEnabled(wm.items[W_MOVE_TO], !v->omnipresent);
	fill_arrange(0, v);	/* the arrangements, and its group's entries for it */
	WMMenuChanged(wm.menu);
	WMMenuChanged(wm.options);
}

/*
 * As Window Maker's OpenWindowMenu: under the title bar, centred on the
 * pointer, inside the frame; from the keyboard at the frame's left with
 * the first entry selected. A second time closes it.
 */
void winmenu_open(struct wm_server *server, struct wm_view *view, int x, bool keyboard)
{
	int fx, fy, fw, mw;
	WMSize size;

	if (view == NULL || !view->mapped)
		return;
	if (wm.menu == NULL)
		build_window_menu(frame_screen());
	if (WMIsMenuVisible(wm.menu)) {
		WMCloseMenu(wm.menu);
		bool same = wm.target == view;

		wm.target = NULL;
		if (same) {
			embed_run();
			return;
		}
	}
	(void)server;
	wm.target = view;
	update_window_menu(view);
	size = WMGetMenuSize(wm.menu);
	mw = (int)size.width;
	fx = view->scene_tree->node.x;
	fy = view->scene_tree->node.y + frame_title_height(view);
	fw = view->frame_width > 0 ? view->frame_width : view_geometry(view)->width;
	if (keyboard) {
		x = fx;
	} else {
		x -= mw / 2;
		if (x + mw > fx + fw)
			x = fx + fw - mw;
		if (x < fx)
			x = fx;
	}
	if (keyboard)
		WMPopUpMenuForKeyboard(wm.menu, NULL, x, fy);
	else
		WMPopUpMenuFromView(wm.menu, NULL, x, fy);
	embed_run();
}

/* --- the window list ------------------------------------------------------- */

/* the application's icon at the menu's size: its .desktop file, the theme by app_id */
static WMPixmap *app_icon(const char *app_id)
{
	const char *key = app_id ? app_id : "";
	WMScreen *scr = frame_screen();
	WMDesktopEntry *entry;
	WMPixmap *pix = NULL;
	int i;

	for (i = 0; i < ICON_CACHE && wm.icons[i].key; i++)
		if (strcmp(wm.icons[i].key, key) == 0)
			return wm.icons[i].pixmap;
	/* its .desktop file's, else the one its program gave, else the theme's */
	entry = app_id && *app_id ? WMFindApplication(app_id) : NULL;
	pix = entry ? WMCreatePixmapForApplication(scr, entry, 16) : NULL;
	if (pix == NULL)
		pix = frame_client_icon(app_id, 16);
	if (pix == NULL)
		pix = WMCreatePixmapForAppId(scr, app_id, 16);
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(scr, "application-x-executable", 16);
	if (i < ICON_CACHE) {
		wm.icons[i].key = strdup(key);
		wm.icons[i].pixmap = pix;
	}
	return pix;
}

static void pick_window(WMWidget *self, void *data)
{
	struct wm_view *v = data;

	(void)self;
	if (alive(v)) {
		if (v->shaded)
			view_set_shaded(v, false);
		view_activate(v);
	}
}

/* the first max characters (UTF-8), an ellipsis when there were more */
static void shorten(char *s, int max)
{
	int chars = 0;
	char *p;

	for (p = s; *p; p++)
		if ((*p & 0xC0) != 0x80 && chars++ == max) {
			strcpy(p, "\xe2\x80\xa6");
			return;
		}
}

/*
 * What an entry of the window list says (WindowListEntries): Name, the
 * application's name from its .desktop file (the default); Title, the
 * window's title, as Window Maker; NameAndTitle, both. At most
 * WindowListEntryLength characters (40).
 */
static const char *entry_label(struct wm_view *v, char *buf, size_t size)
{
	const char *mode = defaults_string("WindowListEntries", "Name");
	const char *app = view_app_id(v), *title = view_title(v);
	WMDesktopEntry *entry = app && *app ? WMFindApplication(app) : NULL;
	const char *name = entry && WMDesktopEntryName(entry) ? WMDesktopEntryName(entry) : app && *app ? app : NULL;
	const char *length = defaults_string("WindowListEntryLength", "40");
	int max = atoi(length) > 4 ? atoi(length) : 40;

	if (title && !*title)
		title = NULL;
	if (strcasecmp(mode, "Title") == 0)
		snprintf(buf, size, "%s", title ? title : name ? name : "(untitled)");
	else if (strcasecmp(mode, "NameAndTitle") == 0 && name && title)
		snprintf(buf, size, "%s \xe2\x80\x94 %s", name, title);
	else
		snprintf(buf, size, "%s", name ? name : title ? title : "(untitled)");
	shorten(buf, max);
	return buf;
}

static int by_order(const void *a, const void *b)
{
	const struct wm_view *x = *(struct wm_view *const *)a, *y = *(struct wm_view *const *)b;

	return x->order < y->order ? -1 : x->order > y->order;
}

static void fill_list(void)
{
	struct wm_view *v, **views;
	int count = 0, n = 0, i;

	WMRemoveAllMenuItems(wm.list);
	wl_list_for_each(v, &wm.server->views, link)
		n++;
	views = calloc((size_t)(n > 0 ? n : 1), sizeof(*views));
	if (views == NULL)
		return;
	n = 0;
	wl_list_for_each(v, &wm.server->views, link)
		if (v->mapped)
			views[n++] = v;
	/* in the order they were opened, as Window Maker's: focusing one does not move the entries */
	qsort(views, (size_t)n, sizeof(*views), by_order);
	for (i = 0; i < n; i++) {
		const char *title;
		char label[512];
		WMMenuItem *item;
		WMPixmap *icon;

		v = views[i];
		title = entry_label(v, label, sizeof(label));
		item = WMAddMenuItem(wm.list, title, pick_window, v);
		/* WindowListAppIcons (YES; Window Maker's NO): the application's icon before it */
		icon = defaults_bool("WindowListAppIcons", true) ? app_icon(view_app_id(v)) : NULL;
		if (icon)
			WMSetMenuItemPixmap(item, icon);
		WMSetMenuItemState(item, v->focused ? 1 : v->minimized ? 2 : 0);
		/* its workspace at the right, as Window Maker's window list shows it */
		if (workspace_count() > 1)
			WMSetMenuItemShortcut(item, v->omnipresent ? "*" : workspace_name(v->workspace));
		count++;
	}
	free(views);
	if (count == 0) {
		WMMenuItem *item = WMAddMenuItem(wm.list, _("No windows"), NULL, NULL);

		WMSetMenuItemEnabled(item, False);
	}
	WMMenuChanged(wm.list);
}

static WMMenu *window_list(void)
{
	if (wm.list == NULL) {
		wm.list = WMCreateMenu(frame_screen(), LIST_TITLE);
		WMSetMenuShowsIndicators(wm.list, True);
		fill_list();
	}
	return wm.list;
}

/* WINDOWS_MENU of the root menu: the same list */
WMMenu *winlist_menu(void)
{
	return window_list();
}

/* under the pointer, the pointer on its title, as the root menu */
void winlist_open(struct wm_server *server, int x, int y, bool keyboard)
{
	WMMenu *list = window_list();
	WMSize size;

	if (WMIsMenuVisible(list)) {
		WMCloseMenu(list);
	} else {
		fill_list();
		size = WMGetMenuSize(list);
		menu_origin(server, x, y, (int)size.width, (int)size.height, &x, &y);
		if (keyboard)
			WMPopUpMenuForKeyboard(list, NULL, x, y);
		else
			WMPopUpMenuFromView(list, NULL, x, y);
	}
	embed_run();
}

static void refill(void *data)
{
	(void)data;
	wm.idle = NULL;
	if (wm.list)
		fill_list();
	/* the root menu's Arrange Windows, torn off: its entries for the window focused now (not while it is in use) */
	if (wm.arrange[1].menu && !WMIsMenuVisible(wm.arrange[1].menu))
		fill_arrange(1, focused_view());
	if (wm.list || wm.arrange[1].menu)
		embed_run();
}

/* a window came, went, was retitled, focused or miniaturized: the list (and Arrange Windows) follows, once */
void winmenu_windows_changed(struct wm_server *server)
{
	wm.server = server;
	if ((wm.list || wm.arrange[1].menu) && wm.idle == NULL)
		wm.idle = wl_event_loop_add_idle(wl_display_get_event_loop(server->display), refill, NULL);
}

void winmenu_view_gone(struct wm_server *server, struct wm_view *view)
{
	if (wm.target == view) {
		wm.target = NULL;
		if (wm.menu && WMIsMenuVisible(wm.menu)) {
			WMCloseMenu(wm.menu);
			embed_run();
		}
	}
	winmenu_windows_changed(server);
}

static WMPropList *state_get(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = dict && WMIsPLDictionary(dict) ? WMGetFromPLDictionary(dict, k) : NULL;

	WMReleasePropList(k);
	return v;
}

/* a window list torn off in the last session comes back (WMState, "Menus") */
void winlist_restore(struct wm_server *server)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL;

	wm.server = server;
	free(path);
	if (state) {
		WMPropList *menus = state_get(state, "Menus"), *mine = WMCreatePLArray(NULL);
		int i;

		/* only those saved with the list's title: the older ones, without
		 * it, are the root menu's */
		for (i = 0; menus && WMIsPLArray(menus) && i < WMGetPropListItemCount(menus); i++) {
			WMPropList *m = WMGetFromPLArray(menus, i), *title = state_get(m, "Menu");

			if (title && WMIsPLString(title) && strcmp(WMGetFromPLString(title), LIST_TITLE) == 0)
				WMAddToPLArray(mine, m);
		}
		WMRestoreTornOffMenus(window_list(), mine);
		WMReleasePropList(mine);
		WMReleasePropList(state);
		embed_run();
	}
}

void winmenu_set_fonts(WMFont *title, WMFont *text)
{
	if (wm.menu)
		WMSetMenuFonts(wm.menu, title, text);
	if (wm.options)
		WMSetMenuFonts(wm.options, title, text);
}
