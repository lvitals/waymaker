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
 * first when it has changes.  No document: no tabs.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include "../core/path.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICON 16

static WMTabBar *bar;
static WMBox *pane;	/* the column it is in, over the text */

static Bool isOpen(const struct doc *d)
{
	int i;

	for (i = 0; i < ndocs; i++)
		if (doc_nth(i) == d)
			return True;
	return False;
}

/* the last n parts of a folder (fewer if it has fewer): where they start */
static const char *lastParts(const char *dir, int n, int *all)
{
	const char *s = dir + strlen(dir);

	while (s > dir && issep(s[-1]))
		s--;
	*all = 0;
	while (n-- > 0) {
		while (s > dir && !issep(s[-1]))
			s--;
		if (n > 0) {
			if (s == dir) {
				*all = 1;
				return s;
			}
			while (s > dir && issep(s[-1]))
				s--;
		}
	}
	*all = s == dir;
	return s;
}

static size_t partLen(const char *s)
{
	size_t n = strlen(s);

	while (n > 0 && issep(s[n - 1]))
		n--;
	return n;
}

/* what tells a document apart from the others open of its name: the last
 * parts of its folder, as few as tell it apart ("" none of that name) */
static void folderOf(const struct doc *d, char *out, size_t max)
{
	char dir[PATH_MAX_], other[PATH_MAX_];
	const char *mine, *theirs;
	int i, n, all, oall, same;

	out[0] = 0;
	if (d->path == NULL)
		return;
	fs_parent(d->path, dir);
	for (n = 1;; n++) {
		mine = lastParts(dir, n, &all);
		same = 0;
		for (i = 0; i < ndocs && !same; i++) {
			const struct doc *o = doc_nth(i);

			if (o == d || o->path == NULL || strcmp(o->name, d->name) != 0)
				continue;
			fs_parent(o->path, other);
			theirs = lastParts(other, n, &oall);
			same = partLen(mine) == partLen(theirs) && strncmp(mine, theirs, partLen(mine)) == 0;
		}
		if (!same || all)
			break;
	}
	snprintf(out, max, "%s%.*s", all ? "" : "\xe2\x80\xa6/", (int)partLen(mine), mine);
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

WMWidget *tabs_create(WMBox *parent)
{
	pane = parent;
	bar = WMCreateTabBar(parent);
	WMSetTabBarAction(bar, picked, NULL);
	WMSetTabBarCloseAction(bar, closeAsked, NULL);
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
