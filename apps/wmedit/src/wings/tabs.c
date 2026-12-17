/*
 * tabs.c -- the open documents in tabs over the text (libwings' WMTabBar)
 *
 * The tabs keep an order of their own (the documents' list is the order
 * they were last used in): a document opened, a tab at the end; closed,
 * its tab taken out; a tab dragged stays where it was put.  Each: the
 * icon of its kind, its name, the end of the folder it is in when
 * another one open has that name (as much as tells them apart), a dot
 * while it has unsaved changes, its whole path in a balloon while the
 * pointer rests on it (the home as ~).  A click on one shows it; its close button (or the middle button) closes it, asked
 * first when it has changes.  The right button: its menu (close it, the
 * others, those at its right, the saved ones, all; its path copied; its
 * folder shown).  No document: no tabs.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include "../core/path.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICON 16

static WMTabBar *bar;
static WMBox *pane;	/* the column it is in, over the text */
static WMMenu *menu;	/* a tab's, the right button's */
static struct doc *menuDoc;	/* the tab it was opened on */
static WMArray *closing;	/* the documents still to close, one after another */
static struct doc *kept;	/* shown again once they are */

static Bool isOpen(const struct doc *d)
{
	int i;

	for (i = 0; i < ndocs; i++)
		if (doc_nth(i) == d)
			return True;
	return False;
}

/* what tells a document apart from the others open of its name: the last
 * parts of its folder, as few as tell it apart (the text layer's) */
static void folderOf(const struct doc *d, char *out, size_t max)
{
	doc_tell_apart(d, out, max);
}

/* a path as its tab's balloon says it: in the home, from ~ */
static const char *tipOf(const char *path, char *out, size_t max)
{
	const char *home = getenv("HOME");
	size_t n;

	if (path == NULL || home == NULL || home[0] == 0 || !fs_within(path, home))
		return path;
	n = strlen(home);
	while (n > 1 && issep(home[n - 1]))
		n--;
	if (n == 1 && issep(home[0]))	/* the home is the root: as it is */
		return path;
	snprintf(out, max, "~%s", path + n);
	return out;
}

static Bool nameShared(const struct doc *d)
{
	int i;

	for (i = 0; i < ndocs; i++)
		if (doc_nth(i) != d && strcmp(doc_nth(i)->name, d->name) == 0)
			return True;
	return False;
}

static void picked(WMTabBar *b, int index, void *data)
{
	struct doc *d = WMGetTabBarItemData(b, index);

	(void)data;
	if (d && isOpen(d) && d != D)
		doc_activate(d);
	WMSetFocusToView(EVView(editor));
	app_update_now();
}

static void closed(void)
{
	app_update();
}

/* the tab's document shown, then closed as File > Close does */
static void closeAsked(WMTabBar *b, int index, void *data)
{
	struct doc *d = WMGetTabBarItemData(b, index);

	(void)data;
	if (d == NULL || !isOpen(d))
		return;
	if (d != D) {
		doc_activate(d);
		app_update_now();
	}
	app_close(closed);
}

/* ------------------------------------------------------------------ */
/* The menu of a tab                                                  */
/* ------------------------------------------------------------------ */

enum {
	TM_CLOSE, TM_OTHERS, TM_RIGHT, TM_SAVED, TM_ALL,
	TM_COPYPATH, TM_COPYREL, TM_COPYNAME,
	TM_REVEAL, TM_FOLDER, TM_SEP = -1
};

static const struct {
	int action;
	const char *title, *keys, *icon;
} menuItems[] = {
	{ TM_CLOSE, N_("Close"), "Ctrl+W", "window-close" },
	{ TM_OTHERS, N_("Close Others"), NULL, NULL },
	{ TM_RIGHT, N_("Close to the Right"), NULL, NULL },
	{ TM_SAVED, N_("Close Saved"), NULL, NULL },
	{ TM_ALL, N_("Close All"), NULL, NULL },
	{ TM_SEP, NULL, NULL, NULL },
	{ TM_COPYPATH, N_("Copy Path"), NULL, "edit-copy" },
	{ TM_COPYREL, N_("Copy Relative Path"), NULL, NULL },
	{ TM_COPYNAME, N_("Copy File Name"), NULL, NULL },
	{ TM_SEP, NULL, NULL, NULL },
	{ TM_REVEAL, N_("Reveal in Explorer"), NULL, NULL },
	{ TM_FOLDER, N_("Open Containing Folder"), NULL, "folder-open" },
};

/* the next document of the list closed (asked when it has changes); after
 * the last the one kept shown again; a Cancel: nothing more */
static void closeNext(void)
{
	while (closing && WMGetArrayItemCount(closing) > 0) {
		struct doc *d = WMGetFromArray(closing, 0);

		WMDeleteFromArray(closing, 0);
		if (!isOpen(d))
			continue;
		if (d != D)
			doc_activate(d);
		app_update_now();
		app_close(closeNext);
		return;
	}
	if (kept && isOpen(kept) && kept != D)
		doc_activate(kept);
	kept = NULL;
	app_update();
}

/* the tabs from..to (in their order) closed, but keep; savedOnly: those
 * without changes */
static void closeTabs(int from, int to, struct doc *keep, Bool savedOnly)
{
	int i;

	if (closing == NULL)
		closing = WMCreateArray(8);
	WMEmptyArray(closing);
	for (i = from; i <= to && i < WMGetTabBarItemCount(bar); i++) {
		struct doc *d = WMGetTabBarItemData(bar, i);

		if (d && d != keep && isOpen(d) && !(savedOnly && buf_dirty(DBUF(d))))
			WMAddToArray(closing, d);
	}
	kept = keep ? keep : D;	/* what was shown stays, when it is not closed */
	closeNext();
}

/* a path, relative to the project's folder when it is in it */
static void copyText(const char *s)
{
	clip_set(s, (pos_t)strlen(s), 0);	/* the editor's and the desktop's */
}

static void copyRelative(const char *path)
{
	const char *root = sidebar_root(), *s = path;

	if (root[0] && fs_within(path, root)) {
		s = path + strlen(root);
		while (issep(*s))
			s++;
		if (*s == 0)
			s = ".";
	}
	copyText(s);
}

static void openFolder(const char *path)
{
	char dir[PATH_MAX_ + 2];
	WMArray *paths = WMCreateArray(1);

	fs_parent(path, dir);
	WMAddToArray(paths, dir);
	WMOpenFiles(scr, win, paths);	/* as the file manager opens a folder: its default program */
	WMFreeArray(paths);
}

static void menuChosen(WMWidget *w, void *data)
{
	struct doc *d = menuDoc;
	int a = (int)(intptr_t)data, i;

	(void)w;
	if (d == NULL || !isOpen(d))
		return;
	i = WMFindTabBarItemWithData(bar, d);
	switch (a) {
	case TM_CLOSE:
		closeTabs(i, i, NULL, False);
		break;
	case TM_OTHERS:
		closeTabs(0, WMGetTabBarItemCount(bar) - 1, d, False);
		break;
	case TM_RIGHT:
		closeTabs(i + 1, WMGetTabBarItemCount(bar) - 1, d, False);
		break;
	case TM_SAVED:
		closeTabs(0, WMGetTabBarItemCount(bar) - 1, NULL, True);
		break;
	case TM_ALL:
		closeTabs(0, WMGetTabBarItemCount(bar) - 1, NULL, False);
		break;
	case TM_COPYPATH:
		if (d->path)
			copyText(d->path);
		break;
	case TM_COPYREL:
		if (d->path)
			copyRelative(d->path);
		break;
	case TM_COPYNAME:
		copyText(d->path ? path_last(d->path) : d->name);
		break;
	case TM_REVEAL:
		if (d->path == NULL)
			break;
		if (d != D)
			doc_activate(d);
		if (!settings_explorer())
			app_set_explorer(1);
		sidebar_reveal();
		app_update();
		break;
	case TM_FOLDER:
		if (d->path)
			openFolder(d->path);
		break;
	}
}

/* as it opens: what needs a file, a tab at the right, a saved one */
static void menuFill(WMMenu *m, void *data)
{
	int i, n = WMGetMenuItemCount(m), tab = WMFindTabBarItemWithData(bar, menuDoc), saved = 0, k;
	struct doc *d = menuDoc;
	const char *root = sidebar_root();

	(void)data;
	for (k = 0; k < WMGetTabBarItemCount(bar); k++)
		saved += !buf_dirty(DBUF((struct doc *)WMGetTabBarItemData(bar, k)));
	for (i = 0; i < n; i++) {
		WMMenuItem *item = WMGetMenuItemAt(m, i);
		Bool on = True;

		if (WMMenuItemIsSeparator(item))
			continue;
		switch ((int)(intptr_t)WMGetMenuItemData(item)) {
		case TM_OTHERS:
			on = WMGetTabBarItemCount(bar) > 1;
			break;
		case TM_RIGHT:
			on = tab >= 0 && tab < WMGetTabBarItemCount(bar) - 1;
			break;
		case TM_SAVED:
			on = saved > 0;
			break;
		case TM_COPYPATH:
		case TM_FOLDER:
			on = d && d->path;
			break;
		case TM_COPYREL:
		case TM_REVEAL:
			on = d && d->path && root[0] && fs_within(d->path, root);
			break;
		}
		WMSetMenuItemEnabled(item, on);
	}
}

static WMMenu *makeMenu(void)
{
	WMMenu *m = WMCreateMenu(scr, NULL);
	size_t i;

	for (i = 0; i < sizeof menuItems / sizeof menuItems[0]; i++) {
		WMMenuItem *item;

		if (menuItems[i].action == TM_SEP) {
			WMAddMenuSeparator(m);
			continue;
		}
		item = WMAddMenuItem(m, _(menuItems[i].title), menuChosen, (void *)(intptr_t)menuItems[i].action);
		if (menuItems[i].keys)
			WMSetMenuItemShortcut(item, menuItems[i].keys);
		if (menuItems[i].icon)
			WMSetMenuItemIconName(m, item, menuItems[i].icon);
	}
	WMSetMenuFillAction(m, menuFill, NULL);
	return m;
}

static int tabAt(int x, int y)
{
	int i;

	for (i = 0; i < WMGetTabBarItemCount(bar); i++) {
		WMRect r = WMGetTabBarItemRect(bar, i);

		if (x >= r.pos.x && x < r.pos.x + (int)r.size.width && y >= r.pos.y && y < r.pos.y + (int)r.size.height)
			return i;
	}
	return -1;
}

static void barButton(WMEvent *e, void *data)
{
	int i;

	(void)data;
	if (e->type != ButtonPress || (i = tabAt(e->x, e->y)) < 0)
		return;
	if (e->button == Button1) {	/* the active one again: its file shown in the Explorer */
		if (WMGetTabBarItemData(bar, i) == D)
			sidebar_reveal();
		return;
	}
	if (e->button != Button3)
		return;
	menuDoc = WMGetTabBarItemData(bar, i);
	if (menu == NULL)
		menu = makeMenu();
	WMPopUpMenuFromView(menu, WMWidgetView(bar), e->x_root, e->y_root);
}

WMMenu *tabs_menu(void)
{
	return menu;
}

WMWidget *tabs_create(WMBox *parent)
{
	pane = parent;
	bar = WMCreateTabBar(parent);
	WMSetTabBarAction(bar, picked, NULL);
	WMSetTabBarCloseAction(bar, closeAsked, NULL);
	WMCreateEventHandler(WMWidgetView(bar), ButtonPressMask, barButton, NULL);
	return (WMWidget *)bar;
}

WMTabBar *tabs_bar(void)
{
	return bar;
}

void tabs_update(void)
{
	char folder[PATH_MAX_], tip[PATH_MAX_ + 2];
	struct doc *d;
	int i;

	if (bar == NULL)
		return;
	for (i = WMGetTabBarItemCount(bar) - 1; i >= 0; i--)	/* closed: out */
		if (!isOpen(WMGetTabBarItemData(bar, i)))
			WMRemoveTabBarItem(bar, i);
	for (i = ndocs - 1; i >= 0; i--) {	/* opened: at the end, the first opened first */
		d = doc_nth(i);
		if (WMFindTabBarItemWithData(bar, d) < 0)
			WMSetTabBarItemData(bar, WMAddTabBarItem(bar, d->name), d);
	}
	for (i = 0; i < WMGetTabBarItemCount(bar); i++) {
		d = WMGetTabBarItemData(bar, i);
		WMSetTabBarItemTitle(bar, i, d->name);
		WMSetTabBarItemImage(bar, i, icons_pixmap(d->name, 0, 0, ICON));
		folder[0] = 0;
		if (nameShared(d))
			folderOf(d, folder, sizeof folder);
		WMSetTabBarItemDetail(bar, i, folder);
		WMSetTabBarItemModified(bar, i, buf_dirty(DBUF(d)));
		/* its whole path, in a balloon (untitled: none) */
		WMSetTabBarItemToolTip(bar, i, tipOf(d->path, tip, sizeof tip));
	}
	WMSelectTabBarItem(bar, docs ? WMFindTabBarItemWithData(bar, D) : -1);
	if ((ndocs > 0) != (WMWidgetIsMapped(bar) != 0)) {
		if (ndocs > 0)
			WMMapWidget(bar);
		else
			WMUnmapWidget(bar);
		WMRelayoutBox(pane);
	}
}
