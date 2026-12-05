/*
 * wmenuitem.c -- WMMenuItem
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

typedef struct W_MenuItem {
	char *title;
	WMPixmap *image;
	char *shortcutKey;
	unsigned shortcutModifierMask;
	int mnemonic;	/* the byte of title of its letter, -1: none */
	WMAction *action;
	void *data;
	struct W_Menu *submenu;
	void *object;
	WMPixmap *onStateImage;
	WMPixmap *offStateImage;
	WMPixmap *mixedStateImage;
	char *iconName;	/* the theme icon the image was made from (WMSetMenuItemIconName) */
	WMScreen *iconScreen;	/* the image still to make from it, at iconSize (NULL: made, or none) */
	int iconSize;
	WMPixmap *inks[W_MENU_ICON_INKS];	/* that icon drawn for a state of the entry, in its colors */
	uint32_t inkKeys[W_MENU_ICON_INKS][2];	/* the text and background pixels of each */
	struct {
		unsigned int enabled:1;
		unsigned int waitingSelector:1;
		unsigned int separator:1;
		int state;
	} flags;
} MenuItem;

WMMenuItem *WMCreateMenuItem(void)
{
	MenuItem *item = wmalloc(sizeof(MenuItem));

	item->flags.enabled = 1;
	item->mnemonic = -1;
	return item;
}

WMMenuItem *WMCreateMenuItemSeparator(void)
{
	MenuItem *item = WMCreateMenuItem();

	item->flags.separator = 1;
	item->flags.enabled = 0;
	return item;
}

void WMDestroyMenuItem(WMMenuItem *item)
{
	if (item == NULL)
		return;
	wfree(item->title);
	wfree(item->shortcutKey);
	WMReleasePixmap(item->image);
	WMReleasePixmap(item->onStateImage);
	WMReleasePixmap(item->offStateImage);
	WMReleasePixmap(item->mixedStateImage);
	W_SetMenuItemIconName(item, NULL);
	wfree(item);
}

Bool WMMenuItemIsSeparator(WMMenuItem *item)
{
	return item->flags.separator;
}

Bool WMGetMenuItemEnabled(WMMenuItem *item)
{
	return item->flags.enabled;
}

void WMSetMenuItemEnabled(WMMenuItem *item, Bool flag)
{
	item->flags.enabled = flag ? 1 : 0;
}

void WMSetMenuItemMnemonic(WMMenuItem *item, int index)
{
	item->mnemonic = index;
}

int WMGetMenuItemMnemonic(WMMenuItem *item)
{
	int n = item->title ? (int)strlen(item->title) : 0;

	return item->mnemonic >= 0 && item->mnemonic < n ? item->mnemonic : -1;
}

char *WMGetMenuItemShortcut(WMMenuItem *item)
{
	return item->shortcutKey;
}

unsigned WMGetMenuItemShortcutModifierMask(WMMenuItem *item)
{
	return item->shortcutModifierMask;
}

void WMSetMenuItemShortcut(WMMenuItem *item, const char *shortcut)
{
	wfree(item->shortcutKey);
	item->shortcutKey = shortcut ? wstrdup(shortcut) : NULL;
}

void WMSetMenuItemShortcutModifierMask(WMMenuItem *item, unsigned mask)
{
	item->shortcutModifierMask = mask;
}

void *WMGetMenuItemRepresentedObject(WMMenuItem *item)
{
	return item->object;
}

void WMSetMenuItemRepresentedObject(WMMenuItem *item, void *object)
{
	item->object = object;
}

void WMSetMenuItemAction(WMMenuItem *item, WMAction *action, void *data)
{
	item->action = action;
	item->data = data;
}

WMAction *WMGetMenuItemAction(WMMenuItem *item)
{
	return item->action;
}

void *WMGetMenuItemData(WMMenuItem *item)
{
	return item->data;
}

void WMSetMenuItemTitle(WMMenuItem *item, const char *title)
{
	wfree(item->title);
	item->title = title ? wstrdup(title) : NULL;
}

char *WMGetMenuItemTitle(WMMenuItem *item)
{
	return item->title;
}

void WMSetMenuItemState(WMMenuItem *item, int state)
{
	item->flags.state = state;
}

int WMGetMenuItemState(WMMenuItem *item)
{
	return item->flags.state;
}

static void setPixmap(WMPixmap **slot, WMPixmap *pixmap)
{
	WMRetainPixmap(pixmap);
	WMReleasePixmap(*slot);
	*slot = pixmap;
}

void WMSetMenuItemPixmap(WMMenuItem *item, WMPixmap *pixmap)
{
	setPixmap(&item->image, pixmap);
	W_SetMenuItemIconName(item, NULL);	/* a picture of its own, not a theme icon */
}

/* the theme icon of the entry: its name, and the copies drawn for its states forgotten */
void W_SetMenuItemIconName(WMMenuItem *item, const char *name)
{
	int i;

	if (name != item->iconName) {
		char *copy = name ? wstrdup(name) : NULL;

		wfree(item->iconName);
		item->iconName = copy;
	}
	if (name == NULL)
		item->iconScreen = NULL;
	for (i = 0; i < W_MENU_ICON_INKS; i++) {
		if (item->inks[i])
			WMReleasePixmap(item->inks[i]);
		item->inks[i] = NULL;
	}
}

const char *W_GetMenuItemIconName(WMMenuItem *item)
{
	return item->iconName;
}

/* the theme icon drawn for a state, when made with the same text and background pixels */
WMPixmap *W_GetMenuItemInkedIcon(WMMenuItem *item, int state, uint32_t text, uint32_t back)
{
	if (item->inks[state] && item->inkKeys[state][0] == text && item->inkKeys[state][1] == back)
		return item->inks[state];
	return NULL;
}

void W_SetMenuItemInkedIcon(WMMenuItem *item, int state, uint32_t text, uint32_t back, WMPixmap *pix)
{
	if (item->inks[state])
		WMReleasePixmap(item->inks[state]);
	item->inks[state] = pix ? WMRetainPixmap(pix) : NULL;
	item->inkKeys[state][0] = text;
	item->inkKeys[state][1] = back;
}

WMPixmap *WMGetMenuItemPixmap(WMMenuItem *item)
{
	if (item->iconScreen) {
		WMScreen *scr = item->iconScreen;

		item->iconScreen = NULL;	/* once, whether it can be drawn or not */
		item->image = W_CreateMenuIconPixmap(scr, item->iconName, item->iconSize);
	}
	return item->image;
}

/*
 * A theme icon known to be there: its picture made at the first time it
 * is needed. The entries of a menu of all the applications are made at
 * the start, and most never shown.
 */
void W_SetMenuItemLazyIcon(WMMenuItem *item, WMScreen *scr, const char *name, int size)
{
	setPixmap(&item->image, NULL);
	W_SetMenuItemIconName(item, name);
	item->iconScreen = name ? scr : NULL;
	item->iconSize = size;
}

void W_CopyMenuItemIcon(WMMenuItem *to, WMMenuItem *from)
{
	setPixmap(&to->image, from->image);
	W_SetMenuItemIconName(to, from->iconName);
	to->iconScreen = from->iconScreen;
	to->iconSize = from->iconSize;
}

Bool W_MenuItemHasIcon(WMMenuItem *item)
{
	return item->image != NULL || item->iconScreen != NULL;
}

void WMSetMenuItemOnStatePixmap(WMMenuItem *item, WMPixmap *pixmap)
{
	setPixmap(&item->onStateImage, pixmap);
}

WMPixmap *WMGetMenuItemOnStatePixmap(WMMenuItem *item)
{
	return item->onStateImage;
}

void WMSetMenuItemOffStatePixmap(WMMenuItem *item, WMPixmap *pixmap)
{
	setPixmap(&item->offStateImage, pixmap);
}

WMPixmap *WMGetMenuItemOffStatePixmap(WMMenuItem *item)
{
	return item->offStateImage;
}

void WMSetMenuItemMixedStatePixmap(WMMenuItem *item, WMPixmap *pixmap)
{
	setPixmap(&item->mixedStateImage, pixmap);
}

WMPixmap *WMGetMenuItemMixedStatePixmap(WMMenuItem *item)
{
	return item->mixedStateImage;
}

WMMenu *WMGetMenuItemSubmenu(WMMenuItem *item)
{
	return item->submenu;
}

Bool WMGetMenuItemHasSubmenu(WMMenuItem *item)
{
	return item->submenu != NULL;
}

void WMSetMenuItemSubmenu(WMMenuItem *item, WMMenu *submenu)
{
	item->submenu = submenu;
}
