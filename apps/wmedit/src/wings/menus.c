/*
 * menus.c -- the menu bar of wmedit (File, Edit, View) and the context
 * menu of the text: WMMenuBar and WMMenus made of the text layer's
 * commands (commands.c), each entry with its letter and its shortcut, the
 * options checked, what needs a document turned off without one
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static WMMenuBar *bar;
static WMMenu *menu[MENU_COUNT];

/* the window's own items, past the text layer's commands (A_*): its
 * zoom, which the console has not (their keys are libwings' window's) */
enum { W_ZOOMIN = 256, W_ZOOMOUT, W_ZOOMRESET };

static const struct {
	int action;
	const char *title;
	char accel;
	unsigned long key;	/* with Ctrl */
} zoomItems[] = {
	{ W_ZOOMIN, N_("Zoom In"), 'I', '=' },
	{ W_ZOOMOUT, N_("Zoom Out"), 'O', '-' },
	{ W_ZOOMRESET, N_("Actual Size"), 'Z', '0' },
};
#define NZOOM	(int)(sizeof(zoomItems) / sizeof(zoomItems[0]))

/* the icon of the theme an item shows at its left: the main ones, to be
 * found at a glance (the options have their check mark); another name
 * when a theme has not the first */
static const struct {
	int action;
	const char *icon, *other;
} icons[] = {
	{ A_NEW, "document-new", NULL },
	{ A_OPEN, "document-open", NULL },
	{ A_OPENFOLDER, "folder-open", NULL },
	{ A_SAVE, "document-save", NULL },
	{ A_SAVEAS, "document-save-as", NULL },
	{ A_CLOSE, "window-close", NULL },
	{ A_PREFS, "preferences-system", NULL },
	{ A_EXIT, "application-exit", "system-log-out" },
	{ A_UNDO, "edit-undo", NULL },
	{ A_REDO, "edit-redo", NULL },
	{ A_CUT, "edit-cut", NULL },
	{ A_COPY, "edit-copy", NULL },
	{ A_PASTE, "edit-paste", NULL },
	{ A_SELALL, "edit-select-all", NULL },
	{ A_FIND, "edit-find", NULL },
	{ A_REPLACE, "edit-find-replace", NULL },
	{ A_FINDTEXT, "system-search", NULL },
	{ A_GOTO, "go-jump", NULL },
	{ A_BACK, "go-previous", NULL },
	{ A_FORWARD, "go-next", NULL },
	{ W_ZOOMIN, "zoom-in", NULL },
	{ W_ZOOMOUT, "zoom-out", NULL },
	{ W_ZOOMRESET, "zoom-original", NULL },
};
#define NICONS	(int)(sizeof(icons) / sizeof(icons[0]))

static void setIcon(WMMenu *wm, WMMenuItem *item, int a)
{
	int i;

	for (i = 0; i < NICONS; i++)
		if (icons[i].action == a) {
			if (!WMSetMenuItemIconName(wm, item, icons[i].icon) && icons[i].other)
				WMSetMenuItemIconName(wm, item, icons[i].other);
			return;
		}
}

static void chosen(void *self, void *data)
{
	int a = (int)(intptr_t)data;

	(void)self;
	switch (a) {
	case W_ZOOMIN:
		app_zoom(1);
		break;
	case W_ZOOMOUT:
		app_zoom(-1);
		break;
	case W_ZOOMRESET:
		app_zoom(0);
		break;
	default:
		app_action(a);
	}
}

/* the letter as it is written (a capital) first, then either case */
int menus_letter(const char *title, char accel)
{
	const char *p;

	if (accel == 0)
		return -1;
	if ((p = strchr(title, accel)) != NULL)
		return (int)(p - title);
	for (p = title; *p; p++)
		if (toupper((unsigned char)*p) == toupper((unsigned char)accel))
			return (int)(p - title);
	return -1;
}

/* an action that needs a document (as the text layer's items say) */
static Bool needsDoc(int a)
{
	const struct menu_item *it;
	int m;

	for (m = 0; m < MENU_COUNT; m++)
		for (it = menus[m]; it->text; it++)
			if (!menu_item_is_line(it) && it->action == a)
				return it->doc != 0;
	return False;
}

/* as it shows: on with a document (or what needs none), the options
 * checked as they are; each item knows its action (its data) */
static void refresh(WMMenu *m, void *data)
{
	int i, n = WMGetMenuItemCount(m);

	(void)data;
	for (i = 0; i < n; i++) {
		WMMenuItem *item = WMGetMenuItemAt(m, i);
		int a;

		if (WMMenuItemIsSeparator(item))
			continue;
		a = (int)(intptr_t)WMGetMenuItemData(item);
		if (a >= W_ZOOMIN)
			continue;	/* always on */
		WMSetMenuItemEnabled(item, !needsDoc(a) || docs != 0);
		WMSetMenuItemState(item, a == A_EXPLORER ? settings_explorer() : command_checked(a));
	}
}

static WMMenuItem *addItem(WMMenu *wm, const char *text, char accel, int action, int mods,
			   unsigned long key)
{
	/* the Explorer: a side bar shown or not (checked), not a window that opens */
	const char *title = action == A_EXPLORER ? _("Explorer") : _(text);
	WMMenuItem *item = WMAddMenuItem(wm, title, chosen, (void *)(intptr_t)action);
	char keys[24];

	WMSetMenuItemMnemonic(item, menus_letter(title, accel));
	if (key_text(mods, key, keys))
		WMSetMenuItemShortcut(item, keys);
	setIcon(wm, item, action);
	return item;
}

/* The commands that are not reached for so often: in submenus, so that
 * the menus of the bar fit on a screen and the main ones stand out. The
 * console lists them all; the window groups them. */
static const struct {
	int menu;
	const char *title;
	char accel;
	unsigned char actions[6];	/* ended by A_NONE */
} groups[] = {
	{ MENU_EDIT, N_("Selection"), 'S', { A_EXPAND, A_SHRINK, A_MCNEXT, A_MCUP, A_MCDOWN, A_NONE } },
	{ MENU_EDIT, N_("Delete"), 'D', { A_DELHEAD, A_DELTAIL, A_NONE } },
	{ MENU_EDIT, N_("Mark"), 'M', { A_MARK, A_JUMPMARK, A_NONE } },
	{ MENU_EDIT, N_("Indentation"), 'I', { A_AUTOINDENT, A_BSINDENT, A_NONE } },
	{ MENU_VIEW, N_("Show"), 'H', { A_SHOWTABS, A_GUIDES, A_SHOWEOL, A_SHOWEOF, A_NONE } },
	{ MENU_VIEW, N_("Highlight"), 'L', { A_SYNTAX, A_CURLINE, A_MATCHBR, A_NONE } },
	{ MENU_VIEW, N_("Theme"), 'T', { A_THEMESYS, A_THEMELIGHT, A_THEMEDARK, A_NONE } },
};
#define NGROUPS	(int)(sizeof(groups) / sizeof(groups[0]))

/* the group of an item of menu m: -1, none (in the menu itself) */
static int groupOf(int m, int a)
{
	int g, i;

	for (g = 0; g < NGROUPS; g++)
		for (i = 0; groups[g].menu == m && groups[g].actions[i] != A_NONE; i++)
			if (groups[g].actions[i] == a)
				return g;
	return -1;
}

static Bool isOption(int a)
{
	return command_option(a) >= 0 || (a >= A_THEMESYS && a <= A_THEMEDARK);
}

static WMMenu *newMenu(void)
{
	WMMenu *wm = WMCreateMenu(scr, NULL);

	WMSetMenuFillAction(wm, refresh, NULL);
	return wm;
}

/* a line before what comes next in wm: not first, not twice */
static void addLine(WMMenu *wm)
{
	int n = WMGetMenuItemCount(wm);

	if (n > 0 && !WMMenuItemIsSeparator(WMGetMenuItemAt(wm, n - 1)))
		WMAddMenuSeparator(wm);
}

/* the size of the text, a group of the View menu (before the themes) */
static void addZoom(WMMenu *wm)
{
	int i;

	addLine(wm);
	for (i = 0; i < NZOOM; i++)
		addItem(wm, zoomItems[i].title, zoomItems[i].accel, zoomItems[i].action, KM_CTRL,
			zoomItems[i].key);
}

/* the items of menus[m] in order, those of a group in its submenu (made
 * where its first item was); the lines of the table kept, inside a
 * submenu too */
static WMMenu *makeMenu(int m)
{
	const struct menu_item *it;
	WMMenu *wm = newMenu(), *sub[NGROUPS] = { NULL }, *last = NULL;
	Bool line = False, checks = False, subChecks[NGROUPS] = { False };
	int g;

	for (it = menus[m]; it->text; it++) {
		WMMenu *to;

		if (menu_item_is_line(it)) {
			line = True;
			continue;
		}
		if (m == MENU_VIEW && it->action == A_THEMESYS) {
			addZoom(wm);
			line = True;
			last = wm;
		}
		g = groupOf(m, it->action);
		if (g >= 0 && sub[g] == NULL) {	/* its entry, here */
			if (line)
				addLine(wm);
			line = False;
			sub[g] = newMenu();
			WMSetMenuItemMnemonic(WMAddMenuSubmenu(wm, _(groups[g].title), sub[g]),
					      menus_letter(_(groups[g].title), groups[g].accel));
		}
		to = g >= 0 ? sub[g] : wm;
		if (line)
			addLine(to == last ? to : wm);
		line = False;
		addItem(to, it->text, it->accel, it->action, it->mods, it->key);
		if (isOption(it->action)) {
			if (g >= 0)
				subChecks[g] = True;
			else
				checks = True;
		}
		last = to;
	}
	for (g = 0; g < NGROUPS; g++)
		if (sub[g])
			WMSetMenuShowsIndicators(sub[g], subChecks[g]);
	WMSetMenuShowsIndicators(wm, checks);
	return wm;
}

WMMenuBar *menus_create(WMWidget *parent)
{
	char title[64];
	int m, at;

	bar = WMCreateMenuBar(parent);
	for (m = 0; m < MENU_COUNT; m++)
		menu[m] = makeMenu(m);
	for (m = 0; m < MENU_BAR; m++) {
		const char *t = _(menu_titles[m]);

		/* "&File": its letter marked for the bar */
		at = menus_letter(t, menu_accels[m]);
		if (at < 0)
			at = 0;
		snprintf(title, sizeof(title), "%.*s&%s", at, t, t + at);
		WMAddMenuBarMenu(bar, title, menu[m]);
	}
	return bar;
}

WMMenuBar *menus_bar(void)
{
	return bar;
}

void menus_update(void)
{
	int m;

	for (m = 0; m < MENU_BAR; m++)
		WMSetMenuBarMenuEnabled(bar, m, !menu_docs[m] || docs != 0);
}

Bool menus_key(WMEvent *event)
{
	unsigned long key = EVKey(event->keysym);
	int a;

	menus_update();
	if (WMMenuBarHandleKey(bar, event))
		return True;
	if (key == 0)
		return False;
	a = command_of_key(EVKeyMods(event->state), key);
	if (a == A_NONE || command_in_text(a))
		return False;	/* the text's: the text area has it, when focused */
	app_action(a);
	return True;
}

void menus_context(int x, int y)
{
	WMPopUpMenuFromView(menu[MENU_CONTEXT], EVView(editor), x, y);
}
