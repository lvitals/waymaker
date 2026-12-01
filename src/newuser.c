/*
 * newuser.c -- the first login of a person in Waymaker
 *
 * Nothing of Waymaker in the person's folder of settings yet: the session
 * starts in Waymaker's own theme (waymaker/Themes of the data folders), as
 * WPrefs writes it when it is loaded, the icons with it. The background is
 * left without a picture: the color WorkspaceBack has when it is not set.
 * The rest (the Dock, the workspaces) begins by the defaults of its keys.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <string.h>
#include <unistd.h>

#include <WINGs/WINGs.h>

#define THEME "Waymaker"

/* what a theme says of itself, and the background: not settings of the theme's (WPrefs, applyStyle) */
static bool is_setting(const char *key)
{
	static const char *const others[] = { "ThemePair", "ThemeDark", "Group", "Requires", "Covers", "WorkspaceBack" };
	size_t i;

	for (i = 0; i < sizeof(others) / sizeof(others[0]); i++)
		if (strcmp(key, others[i]) == 0)
			return false;
	return true;
}

static void put_string(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

/* before anything reads a preference */
void newuser_init(void)
{
	char *path = wdefaultspathfordomain("Waymaker"), *state = wdefaultspathfordomain("WMState");
	char *global_path = wdefaultspathfordomain("WMGLOBAL"), *file = NULL, *slash;
	WMPropList *style = NULL, *own, *global, *keys;
	int i;

	if (access(path, F_OK) != 0 && access(state, F_OK) != 0)
		file = wxdgfindfile(WXDGData, "waymaker/Themes/" THEME ".style");
	if (file)
		style = WMReadPropListFromFile(file);
	if (style && WMIsPLDictionary(style)) {
		slash = strrchr(path, '/');
		*slash = 0;
		wmkdirhier(path);
		*slash = '/';
		own = WMCreatePLDictionary(NULL, NULL);
		global = access(global_path, F_OK) == 0 ? WMReadPropListFromFile(global_path) : NULL;
		if (global && !WMIsPLDictionary(global)) {
			WMReleasePropList(global);
			global = NULL;
		}
		if (global == NULL)
			global = WMCreatePLDictionary(NULL, NULL);
		keys = WMGetPLDictionaryKeys(style);
		for (i = 0; i < WMGetPropListItemCount(keys); i++) {
			WMPropList *k = WMGetFromPLArray(keys, i);
			const char *key = WMGetFromPLString(k);

			/* the widgets' colors and the icons are every program's */
			if (is_setting(key))
				WMPutInPLDictionary(strncmp(key, "Widget", 6) == 0 || strcmp(key, "IconTheme") == 0 ?
						    global : own, k, WMGetFromPLDictionary(style, k));
		}
		WMReleasePropList(keys);
		put_string(own, "ThemeName", THEME);
		put_string(own, "ThemeGroup", "waymaker");
		put_string(own, "ColorScheme", "light");
		WMWritePropListToFile(global, global_path);
		WMWritePropListToFile(own, path);
		WMReleasePropList(global);
		WMReleasePropList(own);
	}
	if (style)
		WMReleasePropList(style);
	wfree(file);
	wfree(global_path);
	wfree(state);
	wfree(path);
}
