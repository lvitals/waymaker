/*
 * view.c -- the window of wmkeys: the sidebar of places, their items, the panels
 *
 * At the left, under the + button (what can be made or imported) and the
 * menu of the program, the places grouped by section: the keyrings
 * (a padlock at those locked; their own menu on a right click: unlock,
 * lock, make the default, change the password, delete), the accounts
 * and the agents, the OpenPGP and SSH keys, the certificates. At the
 * right, the name of the place, the filter of its items when it has one,
 * the field that finds an item, and its items: a row each, drawn here
 * from what its page says of it (Row). An item opened shows its panel:
 * a window of its own, its icon and name at the top, what it is, what
 * can be done with it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define SIDEBAR_LETTERS 24
#define CONTENT_LETTERS 64
#define SIDE_ROW 34
#define ITEM_ROW 58
#define ITEM_ICON 32
#define SIDE_ICON 16
#define BADGE 14
#define ROWS_SHOWN 9
#define EMPTY_ICON 64	/* over the words of an empty place */
#define LABEL_LETTERS 14
#define LABEL_MAX_LETTERS 26	/* a longer name of a field wraps */
#define CARD_RADIUS 8	/* the corners of a card */
#define CARD_PADDING 12	/* between its edge and its fields */
#define CARD_SPACING 10	/* between its rows */
#define VALUE_LETTERS 44
#define MORE_WIDTH 36	/* the button of options at the right of each row */

static struct {
	WMBox *box;
	WMList *sidebar, *items;
	WMLabel *title;
	WMLabel *appName;
	WMTextField *search;
	WMBox *searchRow, *right;	/* the search: shown when asked for (its button, Ctrl+F, typing) */
	Bool searching;
	WMButton *add, *more, *find, *placeMore;
	WMMenu *addMenu, *moreMenu, *placeMenu, *itemMenu;
	int menuItem;	/* the item its menu is of */
	int moreX;	/* where the rows' options begin, in the list */
	WMArray *places;	/* Place*, in their sections' order */
	Place *current, *menuPlace;
	int *shown;	/* the item of each row of the list (the search keeps some) */
	int nshown;
	WMBox *empty;	/* said instead of the list when nothing is in it: its icon over its words */
	WMLabel *emptyIcon, *emptyText;
	WMBox *emptyAddRow;	/* under the words of an empty place that takes new items: the + menu */
	WMButton *emptyAdd;
	Bool emptyShown;
	WMFont *bold, *small, *heading;
} v;

static const char *sectionName(int section)
{
	switch (section) {
	case SECTION_PASSWORDS:
		return _("Passwords");
	case SECTION_ACCOUNTS:
		return _("Accounts and Agents");
	case SECTION_PROJECTS:
		return _("Projects");
	case SECTION_KEYS:
		return _("Keys");
	}
	return _("Certificates");
}

/* --- icons ------------------------------------------------------------------------------------- */

typedef struct {
	char *name;
	int size;
	WMPixmap *pix;
} Icon;

static WMArray *icons;

static WMPixmap *icon(const char *name, int size)
{
	Icon *ic;
	int i;

	if (name == NULL)
		return NULL;
	if (icons == NULL)
		icons = WMCreateArray(16);
	for (i = 0; i < (int)WMGetArrayItemCount(icons); i++) {
		ic = WMGetFromArray(icons, i);
		if (ic->size == size && strcmp(ic->name, name) == 0)
			return ic->pix;
	}
	ic = wmalloc(sizeof(Icon));
	ic->name = wstrdup(name);
	ic->size = size;
	ic->pix = WMCreatePixmapFromIconName(app.scr, name, size);
	WMAddToArray(icons, ic);
	return ic->pix;
}

/* the text cut with an ellipsis to fit width (new) */
static char *fitted(WMFont *font, const char *text, int width)
{
	size_t n = strlen(text);
	char *s;

	if (width <= 0)
		return wstrdup("");
	if (WMWidthOfString(font, text, (int)n) <= width)
		return wstrdup(text);
	s = wmalloc(n + 4);
	while (n > 0) {
		n--;
		while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80)
			n--;	/* not inside a letter of UTF-8 */
		memcpy(s, text, n);
		memcpy(s + n, "\xe2\x80\xa6", 4);
		if (WMWidthOfString(font, s, (int)strlen(s)) <= width)
			return s;
	}
	strcpy(s, "\xe2\x80\xa6");
	return s;
}

/* --- the sidebar ------------------------------------------------------------------------------- */

static void drawPlace(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	WMListItem *item = WMGetListItem(list, index);
	Place *pl = item ? item->clientData : NULL;
	int x = r->pos.x, y = r->pos.y, w = (int)r->size.width, h = (int)r->size.height;
	WMFont *font = WMDefaultSystemFont(app.scr);
	WMColor *ink;
	WMPixmap *pix;
	char *name;

	(void)text;
	if (pl == NULL) {
		/* a section's name, over its places */
		WMColor *dim = WMSecondaryTextColor(app.scr);

		WMPaintString(p, v.heading, dim, x + 12, y + h - (int)WMFontHeight(v.heading) - 4, item->text, -1);
		WMReleaseColor(dim);
		WMReleaseFont(font);
		return;
	}
	ink = WMListItemTextColor(app.scr, state & WLDSSelected);
	if ((pix = icon(pl->icon, SIDE_ICON)) != NULL)
		WMPaintPixmap(p, pix, x + 14, y + (h - SIDE_ICON) / 2);
	if (pl->locked && (pix = icon("changes-prevent-symbolic", SIDE_ICON)) != NULL)
		WMPaintPixmap(p, pix, x + w - SIDE_ICON - 10, y + (h - SIDE_ICON) / 2);
	name = fitted(font, pl->name, w - 44 - (pl->locked ? SIDE_ICON + 14 : 8));
	WMPaintString(p, font, ink, x + 40, y + (h - (int)WMFontHeight(font)) / 2, name, -1);
	wfree(name);
	WMReleaseColor(ink);
	WMReleaseFont(font);
}

static void fillSidebar(void)
{
	int s, i, at = -1;

	WMClearList(v.sidebar);
	for (s = 0; s < SECTION_COUNT; s++) {
		Bool any = False;

		for (i = 0; i < (int)WMGetArrayItemCount(v.places); i++) {
			Place *p = WMGetFromArray(v.places, i);
			WMListItem *item;

			if (p->section != s)
				continue;
			if (!any) {
				item = WMAddListItem(v.sidebar, sectionName(s));
				item->disabled = 1;
				any = True;
			}
			item = WMAddListItem(v.sidebar, p->name);
			item->clientData = p;
			if (p == v.current)
				at = WMGetListNumberOfRows(v.sidebar) - 1;
		}
	}
	if (at >= 0)
		WMSelectListItem(v.sidebar, at);
}

static void showItems(void);

static void placeChosen(WMWidget *w, void *data)
{
	WMListItem *item = WMGetListSelectedItem(v.sidebar);

	(void)w;
	(void)data;
	if (item && item->clientData && item->clientData != v.current) {
		v.current = item->clientData;
		WMSetTextFieldText(v.search, "");
		showItems();
	}
}

static void filterChosen(WMWidget *w, void *data)
{
	(void)w;
	if (v.menuPlace) {
		v.menuPlace->filter = (int)(intptr_t)data;
		if (v.menuPlace == v.current)
			showItems();
	}
}

static void propertiesChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (v.menuPlace && v.menuPlace->properties)
		v.menuPlace->properties(v.menuPlace);
}

/* the button of an empty place: a new item of its kind, as its entry of the + menu makes it */
static void emptyAddClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (v.current && v.current->make)
		v.current->make();
}

/* the place's own menu: what it does, its filters, its properties */
static WMMenu *placeMenu(Place *pl)
{
	int i;

	v.menuPlace = pl;
	if (v.placeMenu == NULL)
		v.placeMenu = WMCreateMenu(app.scr, NULL);
	WMRemoveAllMenuItems(v.placeMenu);
	if (pl->menu)
		pl->menu(pl, v.placeMenu);
	if (pl->filters) {
		if (WMGetMenuItemCount(v.placeMenu) > 0)
			WMAddMenuSeparator(v.placeMenu);
		WMSetMenuItemEnabled(WMAddMenuItem(v.placeMenu, _("Filter items:"), NULL, NULL), False);
		for (i = 0; pl->filters[i]; i++) {
			WMMenuItem *item = WMAddMenuItem(v.placeMenu, _(pl->filters[i]), filterChosen, (void *)(intptr_t)i);

			WMSetMenuItemState(item, i == pl->filter);
		}
	}
	if (pl->properties) {
		if (WMGetMenuItemCount(v.placeMenu) > 0)
			WMAddMenuSeparator(v.placeMenu);
		WMAddMenuItem(v.placeMenu, _("Properties"), propertiesChosen, NULL);
	}
	WMMenuChanged(v.placeMenu);
	return WMGetMenuItemCount(v.placeMenu) > 0 ? v.placeMenu : NULL;
}

/* the place's own menu, at the pointer */
static void sidebarClicked(WMEvent *ev, void *data)
{
	int row;
	WMListItem *item;
	WMMenu *menu;

	(void)data;
	if (ev->type != ButtonPress || ev->button != 3)
		return;
	row = WMGetListRowAtY(v.sidebar, ev->y);
	item = row >= 0 ? WMGetListItem(v.sidebar, row) : NULL;
	if (item == NULL || item->clientData == NULL)
		return;
	WMSelectListItem(v.sidebar, row);
	placeChosen(NULL, NULL);
	if ((menu = placeMenu(item->clientData)) != NULL)
		WMPopUpMenuFromView(menu, WMWidgetView(v.sidebar), ev->x_root, ev->y_root);
}

/* --- the items ---------------------------------------------------------------------------------- */

/* a row painted as Seahorse's: its icon, its title over its subtitle, its kind at the right, then its
 * options (a menu button) when more; where those begin given back */
static int paintRow(WMPainter *p, WMRect *r, Row *row, int state, int iconSize, Bool more)
{
	int x = r->pos.x, y = r->pos.y, w = (int)r->size.width, h = (int)r->size.height, right, dw = 0;
	int text = x + 16 + (iconSize ? iconSize + 16 : 0);
	WMFont *font = WMDefaultSystemFont(app.scr);
	WMColor *ink, *dim;
	WMPixmap *pix;
	char *s;

	ink = WMListItemTextColor(app.scr, state & WLDSSelected);
	dim = (state & WLDSSelected) ? WMListItemTextColor(app.scr, WLDSSelected) : WMSecondaryTextColor(app.scr);
	if (iconSize && (pix = icon(row->icon, iconSize)) != NULL)
		WMPaintPixmap(p, pix, x + 16, y + (h - iconSize) / 2);
	if (iconSize && row->sealed && (pix = icon("changes-prevent-symbolic", BADGE)) != NULL)
		WMPaintPixmap(p, pix, x + 16 + iconSize - BADGE + 4, y + (h + iconSize) / 2 - BADGE + 2);
	right = x + w - 12;
	if (more) {
		right = x + w - MORE_WIDTH;
		if ((pix = icon("view-more-symbolic", SIDE_ICON)) != NULL)
			WMPaintPixmap(p, pix, right + (MORE_WIDTH - SIDE_ICON) / 2, y + (h - SIDE_ICON) / 2);
		else
			WMPaintString(p, font, dim, right + (MORE_WIDTH - WMWidthOfString(font, "\xe2\x8b\xae", -1)) / 2,
				      y + (h - (int)WMFontHeight(font)) / 2, "\xe2\x8b\xae", -1);
		right -= 4;
	}
	if (row->description && *row->description) {
		s = fitted(v.small, row->description, w / 3);
		dw = WMWidthOfString(v.small, s, -1);
		WMPaintString(p, v.small, dim, right - dw,
			      y + (row->subtitle && *row->subtitle ? h / 2 - (int)WMFontHeight(font) + 3 :
				   (h - (int)WMFontHeight(v.small)) / 2), s, -1);
		wfree(s);
		dw += 16;
	}
	if (row->subtitle && *row->subtitle) {
		s = fitted(font, row->title ? row->title : "", right - dw - text);
		WMPaintString(p, font, ink, text, y + h / 2 - (int)WMFontHeight(font) + 1, s, -1);
		wfree(s);
		s = fitted(v.small, row->subtitle, right - text);
		WMPaintString(p, v.small, dim, text, y + h / 2 + 3, s, -1);
		wfree(s);
	} else {
		s = fitted(font, row->title ? row->title : "", right - dw - text);
		WMPaintString(p, font, ink, text, y + (h - (int)WMFontHeight(font)) / 2, s, -1);
		wfree(s);
	}
	WMReleaseColor(ink);
	WMReleaseColor(dim);
	WMReleaseFont(font);
	return more ? x + w - MORE_WIDTH : 0;
}

static void drawItem(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	Place *pl = v.current;
	Row row;

	(void)list;
	if (pl == NULL || index >= v.nshown) {
		/* nothing in the place (or found): said in the middle */
		WMFont *font = WMDefaultSystemFont(app.scr);
		WMColor *dim = WMSecondaryTextColor(app.scr);

		if (text)
			WMPaintString(p, font, dim, r->pos.x + ((int)r->size.width - WMWidthOfString(font, text, -1)) / 2,
				      r->pos.y + ((int)r->size.height - (int)WMFontHeight(font)) / 2, text, -1);
		WMReleaseColor(dim);
		WMReleaseFont(font);
		return;
	}
	memset(&row, 0, sizeof(row));
	pl->row(pl, v.shown[index], &row);
	v.moreX = paintRow(p, r, &row, state, ITEM_ICON, True);
}

static Bool matches(const char *text, const char *wanted)
{
	size_t n = strlen(wanted);

	for (; text && *text; text++)
		if (strncasecmp(text, wanted, n) == 0)
			return True;
	return False;
}

/* nothing to list: the words wrapped in the middle of the space, the place's icon over them, the button
 * of the + menu under them when new items can be added there; NULL: the list */
static void showEmpty(const char *text, const char *iconName, Bool addable)
{
	Bool shown = text != NULL;

	if (addable)
		WMMapWidget(v.emptyAddRow);
	else
		WMUnmapWidget(v.emptyAddRow);
	WMSetBoxSubviewSize(v.empty, WMWidgetView(v.emptyAddRow), False, addable ? WMBoxNaturalSize : 0);

	if (text) {
		WMPixmap *pix = iconName ? WMCreatePixmapFromIconName(app.scr, iconName, EMPTY_ICON) : NULL;

		WMSetLabelImage(v.emptyIcon, pix);
		if (pix)
			WMReleasePixmap(pix);
		WMSetLabelText(v.emptyText, text);
		/* its lines for the width it has: measured again */
		WMSetBoxSubviewSize(v.empty, WMWidgetView(v.emptyText), False, WMBoxNaturalSize);
	}
	v.emptyShown = shown;
	if (shown) {
		WMUnmapWidget(v.items);
		WMMapWidget(v.empty);
	} else {
		WMUnmapWidget(v.empty);
		WMMapWidget(v.items);
	}
	WMSetBoxSubviewSize(v.right, WMWidgetView(v.items), !shown, shown ? 0 : WMBoxNaturalSize);
	WMSetBoxSubviewSize(v.right, WMWidgetView(v.empty), shown, shown ? WMBoxNaturalSize : 0);
}

static void showItems(void)
{
	Place *pl = v.current;
	char *wanted = WMGetTextFieldText(v.search);
	int i, n = pl ? pl->count(pl) : 0;

	WMClearList(v.items);
	wfree(v.shown);
	v.shown = wmalloc(sizeof(int) * (size_t)(n + 1));
	v.nshown = 0;
	for (i = 0; i < n; i++) {
		Row row;

		memset(&row, 0, sizeof(row));
		pl->row(pl, i, &row);
		if (*wanted && !matches(row.title, wanted) && !matches(row.subtitle, wanted) && !matches(row.description, wanted))
			continue;
		v.shown[v.nshown++] = i;
		WMAddListItem(v.items, row.title ? row.title : "");
	}
	showEmpty(v.nshown == 0 ? *wanted ? _("Nothing found") : pl && pl->empty ? pl->empty :
				  _("This collection seems to be empty") : NULL, *wanted ? "system-search-symbolic" : pl ? pl->icon : NULL,
		  !*wanted && pl && pl->make && !pl->locked);
	WMSetLabelText(v.title, pl ? pl->name : "");
	if (v.placeMore)
		WMSetButtonEnabled(v.placeMore, pl && (pl->menu || pl->filters || pl->properties));
	wfree(wanted);
}

static void itemOpened(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(v.items);

	(void)w;
	(void)data;
	if (v.current && v.current->open && row >= 0 && row < v.nshown)
		v.current->open(v.current, v.shown[row]);
}

enum { ITEM_COPY, ITEM_EXPORT, ITEM_DELETE, ITEM_PROPERTIES, ITEM_REMOTE };

static void itemChosen(WMWidget *w, void *data)
{
	Place *pl = v.current;
	int i;

	(void)w;
	if (pl == NULL || v.menuItem < 0 || v.menuItem >= v.nshown)
		return;
	i = v.shown[v.menuItem];
	switch ((int)(intptr_t)data) {
	case ITEM_COPY:
		pl->copy_secret(pl, i);
		break;
	case ITEM_EXPORT:
		pl->export_item(pl, i);
		break;
	case ITEM_DELETE:
		pl->delete_item(pl, i);
		break;
	case ITEM_PROPERTIES:
		if (pl->open)
			pl->open(pl, i);
		break;
	case ITEM_REMOTE:
		pl->remote_setup(pl, i);
		break;
	}
}

/* the item's menu at the pointer, as Seahorse's: what its kind can do, then its properties */
static void itemMenuAt(int row, int x_root, int y_root)
{
	Place *pl = v.current;

	if (pl == NULL || row < 0 || row >= v.nshown)
		return;
	WMSelectListItem(v.items, row);
	v.menuItem = row;
	if (v.itemMenu == NULL)
		v.itemMenu = WMCreateMenu(app.scr, NULL);
	WMRemoveAllMenuItems(v.itemMenu);
	if (pl->copy_secret)
		WMAddMenuItem(v.itemMenu, _("Copy secret"), itemChosen, (void *)(intptr_t)ITEM_COPY);
	if (pl->export_item)
		WMAddMenuItem(v.itemMenu, _("Export\xe2\x80\xa6"), itemChosen, (void *)(intptr_t)ITEM_EXPORT);
	if (pl->delete_item)
		WMAddMenuItem(v.itemMenu, _("Delete"), itemChosen, (void *)(intptr_t)ITEM_DELETE);
	if (WMGetMenuItemCount(v.itemMenu) > 0)
		WMAddMenuSeparator(v.itemMenu);
	WMAddMenuItem(v.itemMenu, _("Properties"), itemChosen, (void *)(intptr_t)ITEM_PROPERTIES);
	if (pl->remote_setup)
		WMAddMenuItem(v.itemMenu, _("Configure Key for Secure Shell\xe2\x80\xa6"), itemChosen, (void *)(intptr_t)ITEM_REMOTE);
	WMMenuChanged(v.itemMenu);
	WMPopUpMenuFromView(v.itemMenu, WMWidgetView(v.items), x_root, y_root);
}

/* a right click on a row, or a click on its options at the right: its menu */
static void itemsClicked(WMEvent *ev, void *data)
{
	int row;

	(void)data;
	if (ev->type != ButtonPress || (ev->button != 1 && ev->button != 3))
		return;
	row = WMGetListRowAtY(v.items, ev->y);
	if (row < 0 || row >= v.nshown)
		return;
	if (ev->button == 3 || (v.moreX > 0 && ev->x >= v.moreX))
		itemMenuAt(row, ev->x_root, ev->y_root);
}

static void searchChanged(struct WMTextFieldDelegate *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	showItems();
}

static WMTextFieldDelegate searchDelegate = { NULL, NULL, searchChanged, NULL, NULL, NULL };

/* --- the places ------------------------------------------------------------------------------- */

void view_add_place(Place *p)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(v.places); i++)
		if (((Place *)WMGetFromArray(v.places, i))->section > p->section)
			break;
	WMInsertInArray(v.places, i, p);
	if (v.current == NULL)
		v.current = p;
	if (v.sidebar) {
		fillSidebar();
		if (v.current == p)
			showItems();
	}
}

void view_remove_place(Place *p)
{
	WMRemoveFromArray(v.places, p);
	if (v.current == p) {
		v.current = WMGetArrayItemCount(v.places) ? WMGetFromArray(v.places, 0) : NULL;
		if (v.sidebar)
			showItems();
	}
	if (v.sidebar)
		fillSidebar();
}

void view_changed(Place *p)
{
	if (v.sidebar == NULL)
		return;
	if (p == v.current) {
		int row = WMGetListSelectedItemRow(v.items), position = WMGetListPosition(v.items);

		showItems();
		WMSetListPosition(v.items, position);
		if (row >= 0 && row < v.nshown)
			WMSelectListItem(v.items, row);
	}
	WMRedisplayWidget(v.sidebar);
}

void view_select(Place *p)
{
	v.current = p;
	if (v.sidebar) {
		fillSidebar();
		showItems();
	}
}

Place *view_current(void)
{
	return v.current;
}

/* --- the menus ---------------------------------------------------------------------------------- */

static void popUnder(WMMenu *menu, WMButton *button)
{
	WMPoint at = WMGetViewScreenPosition(WMWidgetView(button));
	int below = (int)(WMWidgetHeight(button) * WMGetWindowZoom(app.win) + 0.5);

	WMPopUpMenu(menu, button, at.x, at.y + below);
}

void view_import(const char *path)
{
	char *text = gui_read_file(path, 1u << 20);
	if (text == NULL) {
		gui_error(_("Import"), _("The file can not be read"));
	} else if (strstr(text, "OPENSSH PRIVATE KEY") || strstr(text, "BEGIN RSA PRIVATE KEY") ||
		   strstr(text, "BEGIN EC PRIVATE KEY") || strstr(text, "BEGIN DSA PRIVATE KEY")) {
		ssh_import(path);
	} else if (strstr(text, "BEGIN PGP") || strstr(path, ".gpg") || strstr(path, ".asc") || strstr(path, ".pgp")) {
		pgp_import(path);
	} else if (text[0] == '{' || strstr(path, ".json")) {
		account_import(path);
	} else {
		/* PEM, DER, PKCS#12: gpgsm knows them */
		certificate_import(path);
	}
	if (text) {
		memset(text, 0, strlen(text));
		wfree(text);
	}
}

static void importFile(WMWidget *w, void *data)
{
	char *path = gui_open_file(_("Import from File"), NULL);

	(void)w;
	(void)data;
	if (path) {
		view_import(path);
		wfree(path);
	}
}

enum { MAKE_SSH, MAKE_PGP, MAKE_KEYRING, MAKE_PASSWORD, MAKE_PRIVATE, MAKE_PROVIDER, MAKE_ACCOUNT, MAKE_GRANT, MAKE_PROJECT, MAKE_KEYRING_FILE };

static void makeChosen(WMWidget *w, void *data)
{
	(void)w;
	switch ((int)(intptr_t)data) {
	case MAKE_SSH:
		ssh_new();
		break;
	case MAKE_PGP:
		pgp_new();
		break;
	case MAKE_KEYRING:
		keyring_new();
		break;
	case MAKE_PASSWORD:
		password_new();
		break;
	case MAKE_PRIVATE:
		certificate_request();
		break;
	case MAKE_PROVIDER:
		provider_new();
		break;
	case MAKE_ACCOUNT:
		account_import(NULL);
		break;
	case MAKE_GRANT:
		grant_new();
		break;
	case MAKE_PROJECT:
		project_import();
		break;
	case MAKE_KEYRING_FILE:
		gui_import_keyring();
		break;
	}
}

static void addClicked(WMWidget *w, void *data)
{
	static const struct {
		const char *title, *icon;
		int what;
	} entries[] = {
		{ N_("Secure Shell Key \xe2\x80\x94 to reach other computers"), "network-server", MAKE_SSH },
		{ N_("OpenPGP Key \xe2\x80\x94 to encrypt mail and files"), "security-high", MAKE_PGP },
		{ N_("Password Keyring \xe2\x80\x94 for the passwords of programs and networks"), "folder", MAKE_KEYRING },
		{ N_("Password \xe2\x80\x94 a password or a secret kept safe"), "dialog-password", MAKE_PASSWORD },
		{ N_("Private Key \xe2\x80\x94 to request a certificate"), "application-certificate", MAKE_PRIVATE },
		{ N_("OAuth Provider \xe2\x80\x94 any service that signs in with OAuth 2.0"), "network-workgroup", MAKE_PROVIDER },
		{ N_("OAuth Account \xe2\x80\x94 mail and other services, without its password"), "avatar-default", MAKE_ACCOUNT },
		{ N_("Agent Access \xe2\x80\x94 short-lived tokens for a program"), "system-users", MAKE_GRANT },
		{ N_("Project Variables \xe2\x80\x94 a project's .env, kept in the keyring"), "folder", MAKE_PROJECT },
		{ N_("Another Program's Keyring \xe2\x80\x94 its passwords brought here (login.keyring)"), "document-open", MAKE_KEYRING_FILE },
	};
	int i;

	(void)w;
	(void)data;
	if (v.addMenu == NULL) {
		v.addMenu = WMCreateMenu(app.scr, NULL);
		WMSetMenuIconSize(v.addMenu, 24);
		for (i = 0; i < (int)(sizeof(entries) / sizeof(entries[0])); i++) {
			WMMenuItem *item = WMAddMenuItem(v.addMenu, _(entries[i].title), makeChosen, (void *)(intptr_t)entries[i].what);

			WMSetMenuItemIconName(v.addMenu, item, entries[i].icon);
		}
		WMAddMenuSeparator(v.addMenu);
		WMSetMenuItemIconName(v.addMenu, WMAddMenuItem(v.addMenu, _("Import from File\xe2\x80\xa6"), importFile, NULL),
				      "document-open");
	}
	popUnder(v.addMenu, v.add);
}

enum { MORE_FIND, MORE_SYNC, MORE_PREFERENCES, MORE_SHORTCUTS, MORE_ABOUT };

static void shortcuts_show(void);

static void moreChosen(WMWidget *w, void *data)
{
	(void)w;
	switch ((int)(intptr_t)data) {
	case MORE_FIND:
		keyservers_find();
		break;
	case MORE_SYNC:
		keyservers_sync();
		break;
	case MORE_PREFERENCES:
		preferences_show();
		break;
	case MORE_SHORTCUTS:
		shortcuts_show();
		break;
	case MORE_ABOUT:
		WMShowAlertPanel(app.scr, app.win, _("Passwords and Keys"),
				 _("wmkeys: the keyrings of the session, OpenPGP and SSH keys, certificates, and accounts an agent may "
				   "use without ever holding their keys."), _("Close"), NULL, NULL, NULL, NULL);
		break;
	}
}

/* what was copied (a key, a certificate), imported */
static void pasted(WMView *view, WMSelectionType selection, const char *mimeType, WMData *data, void *cdata)
{
	char *text;

	(void)view;
	(void)selection;
	(void)mimeType;
	(void)cdata;
	if (data == NULL || WMGetDataLength(data) == 0) {
		gui_error(_("Import"), _("Nothing was copied."));
		return;
	}
	text = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	if (strstr(text, "BEGIN PGP"))
		pgp_import_text(text);
	else if (strstr(text, "BEGIN CERTIFICATE") || strstr(text, "BEGIN PKCS7"))
		certificate_import_text(text);
	else
		gui_error(_("Import"), _("What was copied is not a key wmkeys imports (an OpenPGP key, a certificate)."));
	memset(text, 0, strlen(text));
	wfree(text);
}

static void pasteChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (!WMRequestSelection(WMWidgetView(app.win), WMSelectionClipboard, "text/plain;charset=utf-8", pasted, NULL))
		gui_error(_("Import"), _("Nothing was copied."));
}

static void backupChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	gui_backup();
}

static void restoreChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	gui_restore();
}

static void moreClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (v.moreMenu == NULL) {
		WMMenuItem *item;

		v.moreMenu = WMCreateMenu(app.scr, NULL);
		WMAddMenuItem(v.moreMenu, _("Find Remote Keys\xe2\x80\xa6"), moreChosen, (void *)(intptr_t)MORE_FIND);
		WMAddMenuItem(v.moreMenu, _("Sync and Publish Keys\xe2\x80\xa6"), moreChosen, (void *)(intptr_t)MORE_SYNC);
		WMAddMenuSeparator(v.moreMenu);
		item = WMAddMenuItem(v.moreMenu, _("Import from File\xe2\x80\xa6"), importFile, NULL);
		WMSetMenuItemShortcut(item, "Ctrl+I");
		item = WMAddMenuItem(v.moreMenu, _("Paste"), pasteChosen, NULL);
		WMSetMenuItemShortcut(item, "Ctrl+V");
		WMAddMenuSeparator(v.moreMenu);
		WMAddMenuItem(v.moreMenu, _("Back Up Passwords and Keys\xe2\x80\xa6"), backupChosen, NULL);
		WMAddMenuItem(v.moreMenu, _("Restore from a Backup\xe2\x80\xa6"), restoreChosen, NULL);
		WMAddMenuSeparator(v.moreMenu);
		WMAddMenuItem(v.moreMenu, _("Preferences"), moreChosen, (void *)(intptr_t)MORE_PREFERENCES);
		item = WMAddMenuItem(v.moreMenu, _("Keyboard Shortcuts"), moreChosen, (void *)(intptr_t)MORE_SHORTCUTS);
		WMSetMenuItemShortcut(item, "Ctrl+?");
		WMAddMenuItem(v.moreMenu, _("About Passwords and Keys"), moreChosen, (void *)(intptr_t)MORE_ABOUT);
	}
	popUnder(v.moreMenu, v.more);
}

/* the search shown (its field focused) or hidden (what it found forgotten) */
static void showSearch(Bool flag)
{
	v.searching = flag;
	if (flag) {
		WMMapWidget(v.searchRow);
		WMSetFocusToWidget(v.search);
	} else {
		WMUnmapWidget(v.searchRow);
		if (WMGetTextFieldText(v.search)[0]) {
			WMSetTextFieldText(v.search, "");
			showItems();
		}
	}
	WMSetBoxSubviewSize(v.right, WMWidgetView(v.searchRow), False, WMBoxNaturalSize);
}

static void findClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showSearch(!v.searching);
}

static void placeMoreClicked(WMWidget *w, void *data)
{
	WMMenu *menu;

	(void)w;
	(void)data;
	if (v.current && (menu = placeMenu(v.current)) != NULL)
		popUnder(menu, v.placeMore);
}

static void pasteChosen(WMWidget *w, void *data);

/* the place above or below the one shown, in the sidebar (its sections' names passed over) */
static void stepPlace(int by)
{
	int n = WMGetListNumberOfRows(v.sidebar), at = WMGetListSelectedItemRow(v.sidebar), i;

	for (i = at + by; i >= 0 && i < n; i += by) {
		WMListItem *item = WMGetListItem(v.sidebar, i);

		if (item && item->clientData) {
			WMSelectListItem(v.sidebar, i);
			placeChosen(NULL, NULL);
			return;
		}
	}
}

/* the window's keys (the shortcuts' window lists them): Ctrl+F the search, Ctrl+N the + menu, Ctrl+I
 * import, Ctrl+V paste, Ctrl+Q quit, Ctrl+? or Ctrl+F1 the shortcuts, F10 the menu, Alt+Up and
 * Alt+Down the places, Escape the search closed; a letter typed in the list searches */
static void windowKey(WMEvent *ev, void *data)
{
	unsigned key = ev->baseKeysym ? ev->baseKeysym : ev->keysym;

	(void)data;
	if (ev->type != KeyPress)
		return;
	if (ev->state & ControlMask) {
		switch (key) {
		case 'f':
			showSearch(!v.searching);
			break;
		case 'n':
			addClicked(NULL, NULL);
			break;
		case 'i':
			importFile(NULL, NULL);
			break;
		case 'v':
			pasteChosen(NULL, NULL);
			break;
		case 'q':
			exit(0);
		case WK_F1:
			shortcuts_show();
			break;
		}
		if (ev->keysym == '?')
			shortcuts_show();
		return;
	}
	if (ev->state & Mod1Mask) {
		if (key == WK_Up || key == WK_Down)
			stepPlace(key == WK_Up ? -1 : 1);
		return;
	}
	if (key == WK_F10)
		moreClicked(NULL, NULL);
	else if (key == WK_Escape && v.searching)
		showSearch(False);
}

static void listKey(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type != KeyPress || (ev->state & (ControlMask | Mod1Mask)))
		return;
	if (ev->keysym == WK_Return) {
		itemOpened(NULL, NULL);
	} else if ((unsigned char)ev->text[0] > ' ' && ev->text[0] != 0x7f && !v.searching) {
		showSearch(True);
		WMSetTextFieldText(v.search, ev->text);
		WMSetTextFieldCursorPosition(v.search, (unsigned)strlen(ev->text));
		showItems();
	}
}

/* --- the window ------------------------------------------------------------------------------- */

static WMButton *iconButton(WMWidget *parent, const char *name, const char *fallback, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);
	WMPixmap *pix = icon(name, SIDE_ICON);

	if (pix) {
		WMSetButtonImage(b, pix);
		WMSetButtonImagePosition(b, WIPImageOnly);
	} else {
		WMSetButtonText(b, fallback);
	}
	WMSetButtonAction(b, action, NULL);
	return b;
}

static void closed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

void view_open(void)
{
	WMBox *main, *left, *right, *row;
	WMFrame *line;
	WMColor *side, *sep;
	WMFont *font = WMDefaultSystemFont(app.scr);

	if (v.places == NULL)
		v.places = WMCreateArray(8);
	v.bold = WMBoldSystemFontOfSize(app.scr, 15);
	v.small = WMSystemFontOfSize(app.scr, 11);
	v.heading = WMBoldSystemFontOfSize(app.scr, 12);
	app.win = WMCreateWindow(app.scr, "wmkeys");
	WMSetWindowTitle(app.win, _("Passwords and Keys"));
	WMSetWindowCloseAction(app.win, closed, NULL);
	v.box = WMCreateWindowBox(app.win);
	WMSetBoxBorderWidth(v.box, 0);
	main = WMCreateRowBox(v.box);
	WMSetBoxSpacing(main, 0);
	WMAddBoxWidget(v.box, main, True, True);

	/* the sidebar: + and the menu over the places */
	left = WMCreateColumnBox(main);
	WMSetBoxBorderWidth(left, WMSmallSpacing);
	WMSetBoxSpacing(left, WMSmallSpacing);
	row = WMCreateRowBox(left);
	WMSetBoxSpacing(row, WMSmallSpacing);
	v.add = iconButton((WMWidget *)row, "list-add-symbolic", "+", addClicked);
	WMAddBoxWidget(row, v.add, False, False);
	{
		WMLabel *name = WMCreateLabel(row);

		WMSetLabelText(name, _("Passwords and Keys"));
		WMSetLabelFont(name, v.heading);
		WMSetLabelTextAlignment(name, WACenter);
		WMAddBoxWidget(row, name, True, True);
		v.appName = name;
	}
	v.more = iconButton((WMWidget *)row, "open-menu-symbolic", "\xe2\x98\xb0", moreClicked);
	WMAddBoxWidget(row, v.more, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(left, row, False, True);
	v.sidebar = WMCreateList(left);
	WMSetListFlat(v.sidebar, True);
	WMSetListUserDrawProc(v.sidebar, drawPlace);
	WMSetListUserDrawItemHeight(v.sidebar, SIDE_ROW);
	WMSetListAction(v.sidebar, placeChosen, NULL);
	WMCreateEventHandler(WMWidgetView(v.sidebar), ButtonPressMask, sidebarClicked, NULL);
	WMSetWidgetPreferredSize(v.sidebar, (unsigned)WMLettersWidth(font, SIDEBAR_LETTERS), (unsigned)(SIDE_ROW * ROWS_SHOWN));
	WMAddBoxWidget(left, v.sidebar, True, True);
	WMMapSubwidgets(left);
	WMAddBoxWidget(main, left, False, True);
	side = WMSidebarColor(app.scr);
	WMSetWidgetBackgroundColor(left, side);
	WMSetWidgetBackgroundColor(v.sidebar, side);
	WMSetWidgetBackgroundColor(row, side);
	WMSetWidgetBackgroundColor(v.appName, side);
	WMReleaseColor(side);

	line = WMCreateFrame(main);
	WMSetFrameRelief(line, WRFlat);
	sep = WMSeparatorColor(app.scr);
	WMSetWidgetBackgroundColor(line, sep);
	WMReleaseColor(sep);
	WMSetWidgetPreferredSize(line, 1, 1);
	WMAddBoxWidget(main, line, False, True);

	/* the items: the place's name, the search and the place's menu; the search under them, when asked
	 * for; its rows */
	right = WMCreateColumnBox(main);
	WMSetBoxBorderWidth(right, WMDefaultMargin);
	v.right = right;
	row = WMCreateRowBox(right);
	WMAddBoxSpace(row, 2 * SIDE_ICON + 2 * WMSmallSpacing + 16, False);
	v.title = WMCreateLabel(row);
	WMSetLabelFont(v.title, v.bold);
	WMSetLabelTextAlignment(v.title, WACenter);
	WMAddBoxWidget(row, v.title, True, True);
	v.find = iconButton((WMWidget *)row, "system-search-symbolic", "\xf0\x9f\x94\x8d", findClicked);
	WMAddBoxWidget(row, v.find, False, False);
	v.placeMore = iconButton((WMWidget *)row, "view-more-symbolic", "\xe2\x8b\xae", placeMoreClicked);
	WMAddBoxWidget(row, v.placeMore, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(right, row, False, True);
	v.searchRow = WMCreateRowBox(right);
	v.search = WMCreateTextField(v.searchRow);
	WMSetTextFieldPlaceholder(v.search, _("Search for a key or password"));
	WMSetTextFieldDelegate(v.search, &searchDelegate);
	WMAddBoxWidget(v.searchRow, v.search, True, True);
	WMMapSubwidgets(v.searchRow);
	WMAddBoxWidget(right, v.searchRow, False, True);
	v.items = WMCreateList(right);
	WMSetListUserDrawProc(v.items, drawItem);
	WMSetListUserDrawItemHeight(v.items, ITEM_ROW);
	WMSetListDoubleAction(v.items, itemOpened, NULL);
	WMCreateEventHandler(WMWidgetView(v.items), ButtonPressMask, itemsClicked, NULL);
	WMCreateEventHandler(WMWidgetView(v.items), KeyPressMask, listKey, NULL);
	WMSetWidgetPreferredSize(v.items, (unsigned)WMLettersWidth(font, CONTENT_LETTERS), (unsigned)(ITEM_ROW * ROWS_SHOWN));
	WMAddBoxWidget(right, v.items, True, True);
	/* the list said empty: in the middle, its words wrapped to the space */
	v.empty = WMCreateColumnBox(right);
	/* the list's size: the window keeps its own when the list gives its place to it */
	WMSetWidgetPreferredSize(v.empty, (unsigned)WMLettersWidth(font, CONTENT_LETTERS), (unsigned)(ITEM_ROW * ROWS_SHOWN));
	WMSetBoxSpacing(v.empty, WMDefaultSpacing);
	WMSetBoxBorderWidth(v.empty, WMDefaultMargin);
	WMAddBoxSpace(v.empty, 0, True);
	v.emptyIcon = WMCreateLabel(v.empty);
	WMSetLabelImagePosition(v.emptyIcon, WIPImageOnly);
	WMSetWidgetPreferredSize(v.emptyIcon, EMPTY_ICON, EMPTY_ICON);
	WMAddBoxWidget(v.empty, v.emptyIcon, False, True);
	v.emptyText = WMCreateLabel(v.empty);
	WMSetLabelWraps(v.emptyText, True);
	WMSetLabelTextAlignment(v.emptyText, WACenter);
	{
		WMColor *dim = WMSecondaryTextColor(app.scr);

		WMSetLabelTextColor(v.emptyText, dim);
		WMReleaseColor(dim);
	}
	WMSetWidgetPreferredSize(v.emptyText, (unsigned)WMLettersWidth(font, VALUE_LETTERS), 0);
	WMAddBoxWidget(v.empty, v.emptyText, False, True);
	v.emptyAddRow = WMCreateRowBox(v.empty);
	WMAddBoxSpace(v.emptyAddRow, 0, True);
	v.emptyAdd = WMCreateButton(v.emptyAddRow, WBTMomentaryPush);
	WMSetButtonText(v.emptyAdd, _("Add New Items"));
	WMSetButtonImageDefault(v.emptyAdd);
	WMSetButtonAction(v.emptyAdd, emptyAddClicked, NULL);
	WMAddBoxWidget(v.emptyAddRow, v.emptyAdd, False, False);
	WMAddBoxSpace(v.emptyAddRow, 0, True);
	WMMapSubwidgets(v.emptyAddRow);
	WMAddBoxWidget(v.empty, v.emptyAddRow, False, True);
	WMAddBoxSpace(v.empty, 0, True);
	WMMapSubwidgets(v.empty);
	WMAddBoxWidget(right, v.empty, False, True);
	WMMapSubwidgets(right);
	WMAddBoxWidget(main, right, True, True);
	WMMapSubwidgets(main);

	fillSidebar();
	showItems();
	WMSetWindowLayout(app.win, v.box);
	WMRealizeWidget(app.win);
	WMMapSubwidgets(v.box);
	WMMapWidget(v.box);
	showSearch(False);
	WMCreateEventHandler(WMWidgetView(app.win), KeyPressMask, windowKey, NULL);
	WMMapWidget(app.win);
	WMReleaseFont(font);
}

/* --- panels ------------------------------------------------------------------------------------ */

struct Panel {
	WMWindow *win;
	WMBox *box;	/* where what is added goes: the window's, or the tab begun last */
	WMBox *top;	/* the window's */
	WMTabView *tabs;	/* its pages, once panel_tab began one */
	WMBox *card;	/* the card the fields go on now, NULL: none open */
	WMArray *cards;	/* WMBox*: mapped with the panel */
	WMArray *labels;	/* WMLabel*: the names of its fields, as wide as the longest of their page */
	WMArray *indents;	/* WMLabel*, empty: what lines a row up with the values (checks...) */
	WMBox *header;
	WMLabel *icon, *heading, *subheading;
	WMButton *actions;	/* its menu button: what can be done, as Seahorse's panels */
	WMMenu *menu;
	WMArray *rows;	/* RowList*: freed with it */
	WMArray *branches;	/* PanelBranch*: freed with it */
	void (*closed)(void *data);
	void *data;
	Bool closing;
};

/* a check and the checks under it, shown or not (panel_branch) */
struct PanelBranch {
	Panel *p;
	WMBox *card, *children;
	WMButton *arrow;
	Bool open;
};

static void branchFit(PanelBranch *b);

static void panelClosed(WMWidget *w, void *data)
{
	(void)w;
	panel_close(data);
}

Panel *panel_new(const char *title, const char *iconName, const char *heading, const char *subheading)
{
	Panel *p = wmalloc(sizeof(Panel));
	WMBox *row, *text;
	WMLabel *l;
	WMPixmap *pix;
	WMColor *dim;

	p->win = WMCreateWindowWithStyle(app.scr, "wmkeys-panel", WMTitledWindowMask | WMClosableWindowMask |
					 WMResizableWindowMask);
	WMSetWindowTitle(p->win, title);
	WMSetWindowCloseAction(p->win, panelClosed, p);
	p->box = WMCreateWindowBox(p->win);
	p->top = p->box;
	p->labels = WMCreateArray(8);
	p->cards = WMCreateArray(4);
	p->indents = WMCreateArray(2);
	row = WMCreateRowBox(p->box);
	l = WMCreateLabel(row);
	WMSetLabelImagePosition(l, WIPImageOnly);
	WMSetWidgetPreferredSize(l, 48, 48);
	p->icon = l;
	/* the theme without that icon: the program's own */
	if ((pix = WMCreatePixmapFromIconName(app.scr, iconName, 48)) != NULL ||
	    (pix = WMCreatePixmapFromIconName(app.scr, "wmkeys", 48)) != NULL) {
		WMSetLabelImage(l, pix);
		WMReleasePixmap(pix);
	}
	WMAddBoxWidget(row, l, False, False);
	text = WMCreateColumnBox(row);
	WMSetBoxSpacing(text, WMTightSpacing);
	l = WMCreateLabel(text);
	WMSetLabelFont(l, v.bold ? v.bold : WMBoldSystemFontOfSize(app.scr, 15));
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, heading);
	p->heading = l;
	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), VALUE_LETTERS), 0);
	WMAddBoxWidget(text, l, False, True);
	if (subheading && *subheading) {
		l = WMCreateLabel(text);
		WMSetLabelWraps(l, True);
		dim = WMSecondaryTextColor(app.scr);
		WMSetLabelTextColor(l, dim);
		WMReleaseColor(dim);
		WMSetLabelText(l, subheading);
		p->subheading = l;
		WMAddBoxWidget(text, l, False, True);
	}
	WMMapSubwidgets(text);
	WMAddBoxWidget(row, text, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(p->box, row, False, True);
	p->header = row;
	return p;
}

/* --- cards: the fields of a panel grouped on a lighter, rounded ground, as Seahorse's ------------ */

/* a rectangle with round corners, filled */
static void roundRect(WMPainter *pt, WMColor *color, double x, double y, double w, double h, double r)
{
	WMPaintFillRect(pt, color, (int)(x + r), (int)y, (unsigned)(w - 2 * r), (unsigned)h);
	WMPaintFillRect(pt, color, (int)x, (int)(y + r), (unsigned)w, (unsigned)(h - 2 * r));
	WMPaintCapsule(pt, color, x + r, y + r, x + r, y + r, r);
	WMPaintCapsule(pt, color, x + w - r, y + r, x + w - r, y + r, r);
	WMPaintCapsule(pt, color, x + r, y + h - r, x + r, y + h - r, r);
	WMPaintCapsule(pt, color, x + w - r, y + h - r, x + w - r, y + h - r, r);
}

static void cardPaint(WMView *view, WMPainter *pt, void *data)
{
	WMSize s = WMGetViewSize(view);
	WMColor *edge = WMSeparatorColor(app.scr), *ground = WMBaseColor(app.scr);

	(void)data;
	roundRect(pt, edge, 0, 0, s.width, s.height, CARD_RADIUS);
	roundRect(pt, ground, 1, 1, s.width - 2.0, s.height - 2.0, CARD_RADIUS - 1);
	WMReleaseColor(edge);
	WMReleaseColor(ground);
}

/* a widget on a card: the card's ground shows through it */
void panel_plain(WMWidget *w)
{
	WMSetViewTransparent(WMWidgetView(w), True);
}

/* the card the next fields go on: begun when there is none open (a section, a tab, a list closes it) */
static WMBox *cardOf(Panel *p)
{
	if (p->card == NULL) {
		p->card = WMCreateColumnBox(p->box);
		WMSetBoxBorderWidth(p->card, CARD_PADDING);
		WMSetBoxSpacing(p->card, CARD_SPACING);
		WMSetViewTransparent(WMWidgetView(p->card), True);
		WMSetViewPaintProc(WMWidgetView(p->card), cardPaint, NULL);
		WMAddBoxWidget(p->box, p->card, False, True);
		WMAddToArray(p->cards, p->card);
	}
	return p->card;
}

/* a row on the open card, else in the page itself (the buttons under a panel) */
static WMBox *rowIn(Panel *p)
{
	WMBox *in = p->card ? p->card : p->box;
	WMBox *row = WMCreateRowBox(in);

	if (p->card)
		panel_plain(row);
	WMAddBoxWidget(in, row, False, True);
	return row;
}

void panel_section(Panel *p, const char *title)
{
	WMLabel *l;

	p->card = NULL;
	l = WMCreateLabel(p->box);

	WMSetLabelFont(l, v.heading ? v.heading : WMBoldSystemFontOfSize(app.scr, 12));
	WMSetLabelText(l, title);
	WMAddBoxSpace(p->box, WMSmallSpacing, False);
	WMAddBoxWidget(p->box, l, False, True);
}

static WMBox *labelled(Panel *p, const char *label)
{
	WMBox *card = cardOf(p), *row = WMCreateRowBox(card);
	WMLabel *l = WMCreateLabel(row);

	/* its name at the left of the card, its value at the right */
	panel_plain(row);
	panel_plain(l);
	WMSetLabelText(l, label);
	WMSetLabelTextAlignment(l, WALeft);
	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_LETTERS), 0);
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(card, row, False, True);
	WMSetLabelWraps(l, True);
	WMAddToArray(p->labels, l);
	return row;
}

WMLabel *panel_field(Panel *p, const char *label, const char *value)
{
	WMBox *row = labelled(p, label);
	WMLabel *l = WMCreateLabel(row);

	panel_plain(l);
	WMSetLabelTextAlignment(l, WARight);
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, value && *value ? value : "-");
	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), VALUE_LETTERS), 0);
	WMAddBoxWidget(row, l, True, True);
	WMMapSubwidgets(row);
	return l;
}

/* a field's value changed once shown: its row measured again (a value that wraps) */
void panel_field_set(Panel *p, WMLabel *field, const char *value)
{
	WMView *row = WMGetViewParent(WMWidgetView(field));

	WMView *card = WMGetViewParent(row);

	WMSetLabelText(field, value && *value ? value : "-");
	WMSetBoxSubviewSize((WMBox *)WMWidgetOfView(card), row, False, WMBoxNaturalSize);
	/* its card on the page too, and the window grown when it needs more (a value read once shown) */
	if (WMGetFirstInArray(p->cards, WMWidgetOfView(card)) != WM_NOTFOUND)
		WMSetBoxSubviewSize((WMBox *)WMWidgetOfView(WMGetViewParent(card)), card, False, WMBoxNaturalSize);
	if (p->tabs)
		WMSetBoxSubviewSize(p->top, WMWidgetView(p->tabs), True, WMBoxNaturalSize);
}

WMTextField *panel_entry(Panel *p, const char *label, const char *value, Bool secure)
{
	WMBox *row = labelled(p, label);
	/* the field in a box of its own: buttons put beside it (panel_joined) touch it */
	WMBox *join = WMCreateRowBox(row);
	WMTextField *t = WMCreateTextField(join);

	WMSetBoxSpacing(join, 0);
	panel_plain(join);
	WMSetTextFieldSecure(t, secure);
	WMSetTextFieldText(t, value ? value : "");
	/* its beginning shown, not its end */
	WMSetTextFieldCursorPosition(t, 0);
	WMSetWidgetPreferredSize(t, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), VALUE_LETTERS), 0);
	WMAddBoxWidget(join, t, True, True);
	WMMapSubwidgets(join);
	WMAddBoxWidget(row, join, True, True);
	WMMapSubwidgets(row);
	return t;
}

/* the box of a field: what is added to it sits against the field (its own buttons) */
WMBox *panel_joined(WMTextField *t)
{
	return (WMBox *)WMWidgetOfView(WMGetViewParent(WMWidgetView(t)));
}

WMBox *panel_box(Panel *p)
{
	p->card = NULL;
	return p->box;
}

WMBox *panel_row(Panel *p)
{
	return rowIn(p);
}

WMButton *panel_button(WMBox *row, const char *text, WMAction *action, void *data)
{
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);

	WMSetButtonText(b, text);
	WMSetButtonAction(b, action, data);
	WMAddBoxWidget(row, b, False, False);
	return b;
}


/* a page of its own from here on, its name in the row of tabs (as Seahorse's long panels: a
 * window that fits the screen, each part one click away) */
void panel_tab(Panel *p, const char *title)
{
	WMBox *page;

	if (p->tabs == NULL) {
		p->tabs = WMCreateTabView(p->top);
		WMSetTabViewType(p->tabs, WTTopTabsUnderline);
		WMSetTabViewSeparators(p->tabs, True);
		WMAddBoxWidget(p->top, p->tabs, True, True);
	}
	p->card = NULL;
	page = WMCreateColumnBox(p->tabs);
	WMSetBoxBorderWidth(page, WMDefaultSpacing);
	WMSetBoxSpacing(page, WMDefaultSpacing);
	WMAddTabViewItemWithView(p->tabs, WMWidgetView(page), WMGetTabViewItemCount(p->tabs), title);
	p->box = page;
}

/* what follows under the pages, in the window itself */
void panel_tabs_end(Panel *p)
{
	p->card = NULL;
	p->box = p->top;
}
void panel_on_close(Panel *p, void (*closedProc)(void *data), void *data)
{
	p->closed = closedProc;
	p->data = data;
}

/* the box a widget's row is in: the page of a field */
static WMView *pageOf(WMWidget *w)
{
	return WMGetViewParent(WMGetViewParent(WMWidgetView(w)));
}

static WMBox *rowOf(WMWidget *w)
{
	return (WMBox *)WMWidgetOfView(WMGetViewParent(WMWidgetView(w)));
}

/* the names of a card as wide as its longest (natural: each measured, its margins too), nothing cut */
static int pageLabelsWidth(Panel *p, const int *natural, WMView *page)
{
	int i, width = 0;

	for (i = 0; i < (int)WMGetArrayItemCount(p->labels); i++)
		if (pageOf(WMGetFromArray(p->labels, i)) == page)
			width = WMAX(width, natural[i]);
	return width;
}

/* a row begun under the values of the page's fields (a check, its buttons): lined up when shown */
void panel_indent(Panel *p, WMBox *row)
{
	WMLabel *l = WMCreateLabel(row);

	/* only room: the ground under it shows, the card's or the page's */
	panel_plain(l);
	WMAddBoxWidget(row, l, False, False);
	WMAddToArray(p->indents, l);
}

static void alignLabels(Panel *p)
{
	int i, n = (int)WMGetArrayItemCount(p->labels), *natural = wmalloc(sizeof(int) * (size_t)(n + 1));
	int most = WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_MAX_LETTERS);

	/* first each as it would be by itself (up to LABEL_MAX_LETTERS: a longer one wraps) */
	for (i = 0; i < n; i++) {
		WMLabel *l = WMGetFromArray(p->labels, i);

		WMSetWidgetPreferredSize(l, 0, 0);
		natural[i] = WMIN(most, (int)WMGetWidgetPreferredSize(l).width);
	}
	for (i = 0; i < (int)WMGetArrayItemCount(p->labels); i++) {
		WMLabel *l = WMGetFromArray(p->labels, i);
		int width = pageLabelsWidth(p, natural, pageOf(l));

		WMSetWidgetPreferredSize(l, (unsigned)width, 0);
		WMSetBoxSubviewSize(rowOf(l), WMWidgetView(l), False, WMBoxNaturalSize);
	}
	for (i = 0; i < (int)WMGetArrayItemCount(p->indents); i++) {
		WMLabel *l = WMGetFromArray(p->indents, i);
		int width = pageLabelsWidth(p, natural, pageOf(l));

		if (width > 0) {
			WMSetWidgetPreferredSize(l, (unsigned)width, 1);
			WMSetBoxSubviewSize(rowOf(l), WMWidgetView(l), False, width);
		} else {
			/* a page without names: the row begins at its edge, as the others */
			WMRemoveBoxSubview(rowOf(l), WMWidgetView(l));
			WMDestroyWidget(l);
		}
	}
	WMEmptyArray(p->indents);
	wfree(natural);
}

void panel_show(Panel *p)
{
	int i;

	alignLabels(p);
	for (i = 0; i < (int)WMGetArrayItemCount(p->cards); i++)
		WMMapSubwidgets(WMGetFromArray(p->cards, i));
	for (i = 0; p->tabs && i < WMGetTabViewItemCount(p->tabs); i++)
		WMMapSubwidgets(WMWidgetOfView(WMGetTabViewItemView(WMGetTabViewItemAtIndex(p->tabs, i))));
	if (p->tabs)
		WMSelectFirstTabViewItem(p->tabs);
	/* the branches as they were made: open or closed */
	for (i = 0; p->branches && i < (int)WMGetArrayItemCount(p->branches); i++) {
		PanelBranch *b = WMGetFromArray(p->branches, i);

		WMMapSubwidgets(b->children);
		branchFit(b);
	}
	WMSetWindowLayout(p->win, p->top);
	WMRealizeWidget(p->win);
	WMMapSubwidgets(p->top);
	WMMapWidget(p->top);
	WMMapWidget(p->win);
}

static void freeRows(Panel *p);

void panel_close(Panel *p)
{
	if (p->closing)
		return;
	p->closing = True;
	if (p->closed)
		p->closed(p->data);
	freeRows(p);
	WMFreeArray(p->labels);
	if (p->branches)
		WMFreeArray(p->branches);
	WMFreeArray(p->indents);
	WMFreeArray(p->cards);
	if (p->menu)
		WMDestroyMenu(p->menu);
	WMUnmapWidget(p->win);
	WMDestroyWidget(p->win);
	wfree(p);
}

static void panelActions(WMWidget *w, void *data)
{
	Panel *p = data;

	(void)w;
	popUnder(p->menu, p->actions);
}

WMMenuItem *panel_action(Panel *p, const char *title, WMAction *action, void *data)
{
	if (p->menu == NULL) {
		p->menu = WMCreateMenu(app.scr, NULL);
		p->actions = WMCreateButton(p->header, WBTMomentaryPush);
		if (icon("view-more-symbolic", SIDE_ICON)) {
			WMSetButtonImage(p->actions, icon("view-more-symbolic", SIDE_ICON));
			WMSetButtonImagePosition(p->actions, WIPImageOnly);
		} else {
			WMSetButtonText(p->actions, "\xe2\x8b\xae");
		}
		WMSetButtonAction(p->actions, panelActions, p);
		WMAddBoxWidget(p->header, p->actions, False, False);
		WMMapWidget(p->actions);
	}
	if (title == NULL) {
		WMAddMenuSeparator(p->menu);
		return NULL;
	}
	return WMAddMenuItem(p->menu, title, action, data);
}

static WMButton *toggleRow(Panel *p, WMButtonType type, const char *label, Bool on, WMAction *action, void *data)
{
	WMBox *card = cardOf(p), *row = WMCreateRowBox(card);
	WMButton *b;

	panel_plain(row);
	panel_indent(p, row);
	b = WMCreateButton(row, type);
	panel_plain(b);
	WMSetButtonText(b, label);
	WMSetButtonSelected(b, on);
	WMSetButtonAction(b, action, data);
	WMAddBoxWidget(row, b, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(card, row, False, True);
	return b;
}

WMButton *panel_check(Panel *p, const char *label, Bool on, WMAction *action, void *data)
{
	return toggleRow(p, WBTSwitch, label, on, action, data);
}

/* a setting that takes effect as it is clicked */
WMButton *panel_switch(Panel *p, const char *label, Bool on, WMAction *action, void *data)
{
	return toggleRow(p, WBTSlideSwitch, label, on, action, data);
}

/* --- a branch: a check with an arrow, the checks under it shown or hidden by the arrow ------------- */

#define BRANCH_ARROW 22	/* the arrow's room, and how far the checks under it are in */

static void branchArrow(PanelBranch *b)
{
	WMPixmap *pix = WMCreatePixmapFromIconName(app.scr, b->open ? "pan-down-symbolic" : "pan-end-symbolic", 16);

	if (pix) {
		WMSetButtonImage(b->arrow, pix);
		WMSetButtonImagePosition(b->arrow, WIPImageOnly);
		WMReleasePixmap(pix);
	} else {
		WMSetButtonText(b->arrow, b->open ? "\xe2\x96\xbe" : "\xe2\x96\xb8");
	}
	WMSetBalloonTextForView(b->open ? _("Hide what is under it") : _("Show what is under it"), WMWidgetView(b->arrow));
}

/* the checks under it as the arrow says: shown or not, the window fitted to them */
static void branchFit(PanelBranch *b)
{
	if (b->open)
		WMMapWidget(b->children);
	else
		WMUnmapWidget(b->children);
	WMSetBoxSubviewSize(b->card, WMWidgetView(b->children), False, b->open ? WMBoxNaturalSize : 0);
}

static void branchToggled(WMWidget *w, void *data)
{
	PanelBranch *b = data;

	(void)w;
	b->open = !b->open;
	branchArrow(b);
	branchFit(b);
	WMSetWindowLayout(b->p->win, b->p->top);
}

WMButton *panel_branch(Panel *p, const char *label, Bool on, Bool open, WMAction *action, void *data, PanelBranch **branch)
{
	PanelBranch *b = wmalloc(sizeof(PanelBranch));
	WMBox *card = cardOf(p), *row = WMCreateRowBox(card);
	WMButton *check;

	b->p = p;
	b->card = card;
	b->open = open;
	panel_plain(row);
	panel_indent(p, row);
	b->arrow = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonBordered(b->arrow, False);
	panel_plain(b->arrow);
	WMSetWidgetPreferredSize(b->arrow, BRANCH_ARROW, 0);
	WMSetButtonAction(b->arrow, branchToggled, b);
	branchArrow(b);
	WMAddBoxWidget(row, b->arrow, False, False);
	check = WMCreateButton(row, WBTSwitch);
	panel_plain(check);
	WMSetButtonText(check, label);
	WMSetButtonSelected(check, on);
	WMSetButtonAction(check, action, data);
	WMAddBoxWidget(row, check, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(card, row, False, True);
	b->children = WMCreateColumnBox(card);
	panel_plain(b->children);
	WMSetBoxSpacing(b->children, CARD_SPACING);
	WMAddBoxWidget(card, b->children, False, True);
	if (p->branches == NULL)
		p->branches = WMCreateArrayWithDestructor(2, wfree);
	WMAddToArray(p->branches, b);
	*branch = b;
	return check;
}

WMButton *panel_check_beside(Panel *p, const char *label, Bool on, WMAction *action, void *data)
{
	WMBox *card = cardOf(p), *row = WMCreateRowBox(card);
	WMLabel *room = WMCreateLabel(row);
	WMButton *b;

	panel_plain(row);
	panel_indent(p, row);
	/* where a branch has its arrow */
	panel_plain(room);
	WMSetWidgetPreferredSize(room, BRANCH_ARROW, 1);
	WMAddBoxWidget(row, room, False, False);
	b = WMCreateButton(row, WBTSwitch);
	panel_plain(b);
	WMSetButtonText(b, label);
	WMSetButtonSelected(b, on);
	WMSetButtonAction(b, action, data);
	WMAddBoxWidget(row, b, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(card, row, False, True);
	return b;
}

WMButton *panel_leaf(PanelBranch *b, const char *label, const char *detail, Bool on, WMAction *action, void *data)
{
	WMBox *row = WMCreateRowBox(b->children);
	WMLabel *in = WMCreateLabel(row), *more;
	WMButton *check;

	panel_plain(row);
	/* in from the branch's check: past its arrow */
	panel_plain(in);
	WMSetWidgetPreferredSize(in, BRANCH_ARROW * 2, 1);
	WMAddBoxWidget(row, in, False, False);
	check = WMCreateButton(row, WBTSwitch);
	panel_plain(check);
	WMSetButtonText(check, label);
	WMSetButtonSelected(check, on);
	WMSetButtonAction(check, action, data);
	WMAddBoxWidget(row, check, False, False);
	if (detail && *detail) {
		WMColor *dim = WMSecondaryTextColor(app.scr);

		more = WMCreateLabel(row);
		panel_plain(more);
		WMSetLabelText(more, detail);
		WMSetLabelTextColor(more, dim);
		if (v.small)
			WMSetLabelFont(more, v.small);
		WMReleaseColor(dim);
		WMAddBoxWidget(row, more, True, True);
	}
	WMMapSubwidgets(row);
	WMAddBoxWidget(b->children, row, False, True);
	return check;
}

WMPopUpButton *panel_choice(Panel *p, const char *label, const char *const *items, int selected, WMAction *action,
			    void *data)
{
	WMBox *row = labelled(p, label);
	WMPopUpButton *b = WMCreatePopUpButton(row);
	int i;

	for (i = 0; items[i]; i++)
		WMAddPopUpButtonItem(b, items[i]);
	if (selected >= 0 && selected < i)
		WMSetPopUpButtonSelectedItem(b, selected);
	WMSetPopUpButtonAction(b, action, data);
	/* at the right, as the values of the card */
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(row, b, False, False);
	WMMapSubwidgets(row);
	return b;
}

WMList *panel_list(Panel *p, int rows)
{
	p->card = NULL;
	WMList *l = WMCreateList(p->box);

	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_LETTERS + VALUE_LETTERS),
				 (unsigned)(WMGetListItemHeight(l) * rows + 4));
	WMAddBoxWidget(p->box, l, True, True);
	return l;
}

void panel_text(Panel *p, const char *text, int rows)
{
	p->card = NULL;
	WMLabel *l = WMCreateLabel(p->box);

	WMSetLabelWraps(l, True);
	WMSetLabelSelectable(l, True);
	WMSetLabelFont(l, WMSystemFontOfSize(app.scr, 11));
	WMSetLabelText(l, text);
	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_LETTERS + VALUE_LETTERS),
				 (unsigned)(WMFontHeight(WMDefaultSystemFont(app.scr)) * rows));
	WMAddBoxWidget(p->box, l, False, True);
}

WMLabel *panel_note(Panel *p, const char *text)
{
	WMLabel *l = panel_warning(p, text);
	WMColor *gray = WMCreateRGBColor(app.scr, 0x5e << 8, 0x5c << 8, 0x64 << 8, True);

	WMSetLabelTextColor(l, gray);
	WMReleaseColor(gray);
	return l;
}

WMLabel *panel_warning(Panel *p, const char *text)
{
	p->card = NULL;
	WMLabel *l = WMCreateLabel(p->box);
	WMColor *red = WMCreateRGBColor(app.scr, 0xc0 << 8, 0x1c << 8, 0x28 << 8, True);

	WMSetLabelWraps(l, True);
	WMSetLabelTextColor(l, red);
	WMReleaseColor(red);
	WMSetLabelText(l, text);
	WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_LETTERS + VALUE_LETTERS), 0);
	WMAddBoxWidget(p->box, l, False, True);
	return l;
}

WMWindow *panel_window(Panel *p)
{
	return p->win;
}

/* --- rows of a panel: as the window's, each with its own menu ------------------------------------- */

struct RowList {
	WMList *list;
	int count, iconSize, moreX;
	RowProc *row;
	RowMenuProc *menu;
	void *data;
	WMMenu *popup;
	const char *empty;
};

static WMArray *rowLists;	/* RowList*: their lists, to find one from its list */

static RowList *rowListOf(WMList *list)
{
	int i;

	for (i = 0; rowLists && i < (int)WMGetArrayItemCount(rowLists); i++)
		if (((RowList *)WMGetFromArray(rowLists, i))->list == list)
			return WMGetFromArray(rowLists, i);
	return NULL;
}

static void drawListRow(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	RowList *rl = rowListOf(list);
	Row row;

	if (rl == NULL)
		return;
	if (index >= rl->count) {
		WMColor *dim = WMSecondaryTextColor(app.scr);

		WMPaintString(p, v.small, dim, r->pos.x + 16, r->pos.y + ((int)r->size.height - (int)WMFontHeight(v.small)) / 2,
			      text ? text : "", -1);
		WMReleaseColor(dim);
		return;
	}
	memset(&row, 0, sizeof(row));
	rl->row(rl->data, index, &row);
	rl->moreX = paintRow(p, r, &row, state, rl->iconSize, rl->menu != NULL);
}

static void rowListClicked(WMEvent *ev, void *data)
{
	RowList *rl = data;
	int row;

	if (ev->type != ButtonPress || (ev->button != 1 && ev->button != 3) || rl->menu == NULL)
		return;
	row = WMGetListRowAtY(rl->list, ev->y);
	if (row < 0 || row >= rl->count || (ev->button == 1 && (rl->moreX <= 0 || ev->x < rl->moreX)))
		return;
	WMSelectListItem(rl->list, row);
	if (rl->popup == NULL)
		rl->popup = WMCreateMenu(app.scr, NULL);
	WMRemoveAllMenuItems(rl->popup);
	rl->menu(rl->data, row, rl->popup);
	if (WMGetMenuItemCount(rl->popup) == 0)
		return;
	WMMenuChanged(rl->popup);
	WMPopUpMenuFromView(rl->popup, WMWidgetView(rl->list), ev->x_root, ev->y_root);
}

RowList *panel_rows(Panel *p, int rows, int iconSize, RowProc *row, RowMenuProc *menu, void *data, const char *empty)
{
	RowList *rl = wmalloc(sizeof(RowList));
	int height = iconSize > 16 ? ITEM_ROW : 44;

	rl->iconSize = iconSize;
	rl->row = row;
	rl->menu = menu;
	rl->data = data;
	rl->empty = empty;
	p->card = NULL;
	rl->list = WMCreateList(p->box);
	WMSetListUserDrawProc(rl->list, drawListRow);
	WMSetListUserDrawItemHeight(rl->list, (unsigned)height);
	WMSetWidgetPreferredSize(rl->list, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), LABEL_LETTERS + VALUE_LETTERS),
				 (unsigned)(height * rows + 4));
	WMCreateEventHandler(WMWidgetView(rl->list), ButtonPressMask, rowListClicked, rl);
	WMAddBoxWidget(p->box, rl->list, True, True);
	if (rowLists == NULL)
		rowLists = WMCreateArray(4);
	WMAddToArray(rowLists, rl);
	if (p->rows == NULL)
		p->rows = WMCreateArray(2);
	WMAddToArray(p->rows, rl);
	return rl;
}

void rows_reload(RowList *rl, int count)
{
	int i;

	rl->count = count;
	WMClearList(rl->list);
	for (i = 0; i < count; i++)
		WMAddListItem(rl->list, "");
	if (count == 0 && rl->empty)
		WMAddListItem(rl->list, rl->empty)->disabled = 1;
}

WMList *rows_list(RowList *rl)
{
	return rl->list;
}

int rows_selected(RowList *rl)
{
	int i = WMGetListSelectedItemRow(rl->list);

	return i >= 0 && i < rl->count ? i : -1;
}

static void freeRows(Panel *p)
{
	int i;

	for (i = 0; p->rows && i < (int)WMGetArrayItemCount(p->rows); i++) {
		RowList *rl = WMGetFromArray(p->rows, i);

		WMRemoveFromArray(rowLists, rl);
		if (rl->popup)
			WMDestroyMenu(rl->popup);
		wfree(rl);
	}
	if (p->rows)
		WMFreeArray(p->rows);
	p->rows = NULL;
}

/* its icon replaced by a picture of the item (a photo ID), scaled to it */
void panel_picture(Panel *p, const char *path)
{
	RImage *image = RLoadImage(path, 0), *scaled = NULL;
	WMPixmap *pix = NULL;

	if (image) {
		/* its proportions kept, at most 96 high */
		unsigned w = image->width, h = image->height;

		if (h > 96) {
			w = w * 96 / h;
			h = 96;
		}
		scaled = RScaleImage(image, w ? w : 1, h);
		if (scaled)
			pix = WMCreatePixmapFromRImage(app.scr, scaled, 0);
		if (scaled)
			RReleaseImage(scaled);
		RReleaseImage(image);
	}
	if (pix) {
		WMSize size = WMGetPixmapSize(pix);


		WMSetWidgetPreferredSize(p->icon, (unsigned)size.width, (unsigned)size.height);
		WMSetLabelImage(p->icon, pix);
		WMReleasePixmap(pix);
	}
}

void panel_heading(Panel *p, const char *heading, const char *subheading)
{
	if (heading)
		WMSetLabelText(p->heading, heading);
	if (subheading && p->subheading)
		WMSetLabelText(p->subheading, subheading);
}

/* --- the shortcuts: the window's keys, each drawn as the keys to press, grouped as they are used ---- */

#define KEY_PAD 12	/* between a key's sides and its name */
#define KEY_VPAD 7	/* above and under its name */
#define KEY_RADIUS 5
#define KEY_GAP 8	/* around the + between keys, the / between two ways */

typedef struct {
	const char *keys;	/* "Ctrl+N"; two ways to press it: "Ctrl+?|Ctrl+F1" */
	const char *what;
} Shortcut;

static const Shortcut generalKeys[] = {
	{ "F10", N_("Opens the menu") },
	{ "Ctrl+N", N_("Makes a new key or item") },
	{ "Ctrl+I", N_("Imports an item from a file") },
	{ "Ctrl+V", N_("Imports what was copied") },
	{ "Ctrl+F", N_("Searches") },
	{ "Ctrl+?|Ctrl+F1", N_("Lists the shortcuts") },
	{ "Ctrl+Q", N_("Quits") },
	{ NULL, NULL },
};

static const Shortcut moveKeys[] = {
	{ "Alt+\xe2\x86\x91", N_("Selects the place above") },
	{ "Alt+\xe2\x86\x93", N_("Selects the place below") },
	{ "Enter", N_("Shows the item's properties") },
	{ "Esc", N_("Closes the search") },
	{ NULL, NULL },
};

static WMWindow *shortcutsWin;

static int keyHeight(WMFont *font)
{
	return (int)WMFontHeight(font) + 2 * KEY_VPAD;
}

static int keyWidth(WMFont *font, const char *name, int len)
{
	int w = WMWidthOfString(font, name, len) + 2 * KEY_PAD;

	return w < keyHeight(font) ? keyHeight(font) : w;
}

/* the keys of a shortcut drawn from x, or only measured (p NULL): its width */
static int paintKeys(WMPainter *p, WMFont *font, const char *keys, int x, int y)
{
	int x0 = x, h = keyHeight(font), sep = WMWidthOfString(font, "+", 1);
	WMColor *edge = NULL, *ground = NULL, *ink = NULL, *dim = NULL;
	const char *s = keys;

	if (p) {
		edge = WMSeparatorColor(app.scr);
		ground = WMBaseColor(app.scr);
		ink = WMTextColor(app.scr);
		dim = WMSecondaryTextColor(app.scr);
	}
	while (*s) {
		int len = (int)strcspn(s, "+|"), w;

		/* "+" alone is the key itself, not what joins two */
		if (len == 0 && *s == '+')
			len = 1;
		w = keyWidth(font, s, len);
		if (p) {
			/* its lower edge a little deeper: a key that stands up */
			roundRect(p, edge, x, y, w, h, KEY_RADIUS);
			roundRect(p, ground, x + 1, y + 1, w - 2.0, h - 3.0, KEY_RADIUS - 1);
			WMPaintString(p, font, ink, x + (w - WMWidthOfString(font, s, len)) / 2,
				      y + (h - 2 - (int)WMFontHeight(font)) / 2, s, len);
		}
		x += w;
		s += len;
		if (*s == '+' || *s == '|') {
			const char *mark = *s == '+' ? "+" : "/";

			if (p)
				WMPaintString(p, font, dim, x + KEY_GAP, y + (h - (int)WMFontHeight(font)) / 2, mark, 1);
			x += 2 * KEY_GAP + (*s == '+' ? sep : WMWidthOfString(font, "/", 1));
			s++;
		}
	}
	if (p) {
		WMReleaseColor(edge);
		WMReleaseColor(ground);
		WMReleaseColor(ink);
		WMReleaseColor(dim);
	}
	return x - x0;
}

static void keysPaint(WMView *view, WMPainter *p, void *data)
{
	WMFont *font = WMDefaultSystemFont(app.scr);
	WMSize s = WMGetViewSize(view);

	paintKeys(p, font, data, 0, ((int)s.height - keyHeight(font)) / 2);
	WMReleaseFont(font);
}

/* a group: its name over its shortcuts, their keys in a column as wide as the widest */
static void shortcutGroup(WMBox *in, const char *title, const Shortcut *list)
{
	WMBox *col = WMCreateColumnBox(in);
	WMFont *font = WMDefaultSystemFont(app.scr);
	WMLabel *l;
	int i, wide = 0;

	WMSetBoxSpacing(col, WMDefaultSpacing);
	l = WMCreateLabel(col);
	WMSetLabelFont(l, v.heading);
	WMSetLabelText(l, title);
	WMAddBoxWidget(col, l, False, True);
	WMAddBoxSpace(col, WMSmallSpacing, False);
	for (i = 0; list[i].keys; i++) {
		int w = paintKeys(NULL, font, list[i].keys, 0, 0);

		if (w > wide)
			wide = w;
	}
	for (i = 0; list[i].keys; i++) {
		WMBox *row = WMCreateRowBox(col);
		WMWidget *keys = WMCreateDrawingArea((WMWidget *)row);

		WMSetBoxSpacing(row, WMLargeSpacing + WMDefaultSpacing);
		WMSetWidgetPreferredSize(keys, (unsigned)wide, (unsigned)keyHeight(font));
		WMSetViewPaintProc(WMWidgetView(keys), keysPaint, (void *)list[i].keys);
		WMAddBoxWidget(row, keys, False, True);
		l = WMCreateLabel(row);
		WMSetLabelText(l, _(list[i].what));
		WMAddBoxWidget(row, l, True, True);
		WMMapSubwidgets(row);
		WMAddBoxWidget(col, row, False, True);
	}
	WMAddBoxSpace(col, 0, True);
	WMMapSubwidgets(col);
	WMAddBoxWidget(in, col, True, True);
	WMReleaseFont(font);
}

static void shortcutsClosed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	WMUnmapWidget(shortcutsWin);
}

static void shortcutsKey(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type == KeyPress && ev->keysym == WK_Escape)
		WMCloseWindow(shortcutsWin);
}

static void shortcuts_show(void)
{
	WMBox *box, *row;

	if (shortcutsWin == NULL) {
		shortcutsWin = WMCreateWindowWithStyle(app.scr, "wmkeys-shortcuts", WMTitledWindowMask | WMClosableWindowMask);
		WMSetWindowTitle(shortcutsWin, _("Shortcuts"));
		WMSetWindowCloseAction(shortcutsWin, shortcutsClosed, NULL);
		box = WMCreateWindowBox(shortcutsWin);
		WMSetBoxBorderWidth(box, WMDefaultMargin + WMDefaultSpacing);
		row = WMCreateRowBox(box);
		WMSetBoxSpacing(row, 3 * WMLargeSpacing);
		shortcutGroup(row, _("Overview"), generalKeys);
		shortcutGroup(row, _("Navigation"), moveKeys);
		WMMapSubwidgets(row);
		WMAddBoxWidget(box, row, True, True);
		WMSetWindowLayout(shortcutsWin, box);
		WMRealizeWidget(shortcutsWin);
		WMMapSubwidgets(box);
		WMMapWidget(box);
		WMCreateEventHandler(WMWidgetView(shortcutsWin), KeyPressMask, shortcutsKey, NULL);
	}
	WMMapWidget(shortcutsWin);
	WMRaiseWidget(shortcutsWin);
}
