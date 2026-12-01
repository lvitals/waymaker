/*
 * config.c -- the settings of the login manager and what it remembers
 *
 * The settings are a property list, the domain WDM of Waymaker's system
 * configuration ($XDG_CONFIG_DIRS/waymaker/WDM, /etc/xdg/waymaker/WDM),
 * written by the administrator (the person's automatic login: WPrefs ›
 * System › Users, through pkexec wdm-config). Its keys, in Window Maker's
 * manner of naming:
 *
 *   AutomaticLoginEnable, AutomaticLogin      a person signed in at boot
 *   TimedLoginEnable, TimedLogin, TimedLoginDelay
 *                                             signed in after the login
 *                                             screen waited so many seconds
 *   WaylandEnable, XorgEnable                 the kinds of sessions offered
 *   DefaultSession                            for someone who never chose one
 *   GreeterUser, GreeterCompositor            who runs the login screen and
 *                                             the compositor it runs under
 *   FirstVT                                   the virtual terminal of the first screen
 *   EnableUserSwitching                       wdm --switch opens another screen
 *   DisableUserList, IncludeUsers, ExcludeUsers
 *   BannerMessageEnable, BannerMessageText, BannerMessagePath
 *   Logo, Background                          (Background empty: the desktop's)
 *   DisableRestartButtons, AllowedFailures
 *   UnlockKeyring                             the login's password opens the
 *                                             keyring of the session (wmsecrets)
 *   EnablePasswordAuthentication, EnableFingerprintAuthentication,
 *   EnableSmartcardAuthentication
 *   ClockShowDate, ClockShowSeconds, Clock24Hour
 *   Language, KeyboardLayouts                 (empty: the system's)
 *   LoginMonitor (Primary, Pointer)          the bar and the login on the
 *                                             primary monitor, or on the
 *                                             monitor the pointer goes to
 *   ScreenKeyboard (Never, Touch, Always), HighContrast, LargeText,
 *   ScreenReader, VisualAlerts, StickyKeys, SlowKeys, BounceKeys
 *                                             the accessibility at first
 *   DefaultPath, Debug
 *
 * What it remembers is in its state directory (/var/lib/wdm): for each
 * person users/NAME/State (the session, language and layout chosen last)
 * and users/NAME/Background (the desktop's background, for the screen);
 * LastUser.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "wdm.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define LIST_SEPARATORS ", "
#define STATE_DIR_MODE 0755	/* the greeter reads it */
#define MAX_VT 63
#define MAX_DELAY 600	/* seconds */
#define MAX_FAILURES 100

const WDMKey wdm_keys[] = {
	{ "AutomaticLoginEnable", WDM_BOOL, "NO", 0, 0 },
	{ "AutomaticLogin", WDM_STRING, "", 0, 0 },
	{ "TimedLoginEnable", WDM_BOOL, "NO", 0, 0 },
	{ "TimedLogin", WDM_STRING, "", 0, 0 },
	{ "TimedLoginDelay", WDM_INT, "30", 1, MAX_DELAY },
	{ "WaylandEnable", WDM_BOOL, "YES", 0, 0 },
	{ "XorgEnable", WDM_BOOL, "YES", 0, 0 },
	{ "DefaultSession", WDM_STRING, "waymaker", 0, 0 },
	{ "GreeterUser", WDM_STRING, "wdm", 0, 0 },
	{ "GreeterCompositor", WDM_STRING, "waymaker", 0, 0 },
	{ "FirstVT", WDM_INT, "1", 1, MAX_VT },
	{ "EnableUserSwitching", WDM_BOOL, "YES", 0, 0 },
	{ "DisableUserList", WDM_BOOL, "NO", 0, 0 },
	{ "IncludeUsers", WDM_STRING, "", 0, 0 },
	{ "ExcludeUsers", WDM_STRING, "", 0, 0 },
	{ "BannerMessageEnable", WDM_BOOL, "NO", 0, 0 },
	{ "BannerMessageText", WDM_STRING, "", 0, 0 },
	{ "BannerMessagePath", WDM_STRING, "", 0, 0 },
	{ "Logo", WDM_STRING, "", 0, 0 },
	{ "Background", WDM_STRING, "", 0, 0 },
	{ "DisableRestartButtons", WDM_BOOL, "NO", 0, 0 },
	{ "AllowedFailures", WDM_INT, "3", 1, MAX_FAILURES },
	{ "UnlockKeyring", WDM_BOOL, "YES", 0, 0 },
	{ "EnablePasswordAuthentication", WDM_BOOL, "YES", 0, 0 },
	{ "EnableFingerprintAuthentication", WDM_BOOL, "NO", 0, 0 },
	{ "EnableSmartcardAuthentication", WDM_BOOL, "NO", 0, 0 },
	{ "ClockShowDate", WDM_BOOL, "YES", 0, 0 },
	{ "ClockShowSeconds", WDM_BOOL, "NO", 0, 0 },
	{ "Clock24Hour", WDM_BOOL, "YES", 0, 0 },
	{ "Language", WDM_STRING, "", 0, 0 },
	{ "KeyboardLayouts", WDM_STRING, "", 0, 0 },
	{ "LoginMonitor", WDM_STRING, "Primary", 0, 0 },
	{ "ScreenKeyboard", WDM_STRING, "Touch", 0, 0 },
	{ "HighContrast", WDM_BOOL, "NO", 0, 0 },
	{ "LargeText", WDM_BOOL, "NO", 0, 0 },
	{ "ScreenReader", WDM_BOOL, "NO", 0, 0 },
	{ "VisualAlerts", WDM_BOOL, "NO", 0, 0 },
	{ "StickyKeys", WDM_BOOL, "NO", 0, 0 },
	{ "SlowKeys", WDM_BOOL, "NO", 0, 0 },
	{ "BounceKeys", WDM_BOOL, "NO", 0, 0 },
	{ "DefaultPath", WDM_STRING, "/usr/local/sbin:/usr/local/bin:/usr/bin:/bin", 0, 0 },
	{ "Debug", WDM_BOOL, "NO", 0, 0 },
};
const int wdm_nkeys = (int)(sizeof(wdm_keys) / sizeof(wdm_keys[0]));

static WMPropList *settings;
static char *configPath, *stateDir;

const char *wdm_config_path(void)
{
	if (configPath == NULL) {
		const char *env = getenv(WDM_CONFIG_ENV);

		configPath = env && *env ? wstrdup(env) : wglobaldefaultspathfordomain(WDM_DOMAIN);
	}
	return configPath;
}

void wdm_config_load(void)
{
	if (settings)
		WMReleasePropList(settings);
	settings = WMReadPropListFromFile(wdm_config_path());
	if (settings && !WMIsPLDictionary(settings)) {
		WMReleasePropList(settings);
		settings = NULL;
	}
}

const WDMKey *wdm_key(const char *key)
{
	int i;

	for (i = 0; i < wdm_nkeys; i++)
		if (strcmp(wdm_keys[i].key, key) == 0)
			return &wdm_keys[i];
	return NULL;
}

static int isYes(const char *s)
{
	return strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcasecmp(s, "TRUE") == 0 || strcmp(s, "1") == 0;
}

static int isNo(const char *s)
{
	return strcasecmp(s, "NO") == 0 || strcasecmp(s, "N") == 0 || strcasecmp(s, "FALSE") == 0 || strcmp(s, "0") == 0;
}

int wdm_valid(const char *key, const char *value)
{
	const WDMKey *k = wdm_key(key);
	char *end;
	long v;

	if (k == NULL || value == NULL)
		return 0;
	switch (k->type) {
	case WDM_BOOL:
		return isYes(value) || isNo(value);
	case WDM_INT:
		v = strtol(value, &end, 10);
		return *value && *end == 0 && v >= k->min && v <= k->max;
	case WDM_STRING:
		return strchr(value, '\n') == NULL;
	}
	return 0;
}

const char *wdm_string(const char *key)
{
	const WDMKey *k = wdm_key(key);
	WMPropList *v = NULL;

	if (settings) {
		WMPropList *name = WMCreatePLString(key);

		v = WMGetFromPLDictionary(settings, name);
		WMReleasePropList(name);
	}
	if (v && WMIsPLString(v) && wdm_valid(key, WMGetFromPLString(v)))
		return WMGetFromPLString(v);
	return k ? k->fallback : "";
}

int wdm_int(const char *key)
{
	return atoi(wdm_string(key));
}

int wdm_bool(const char *key)
{
	return isYes(wdm_string(key));
}

int wdm_list_has(const char *key, const char *name)
{
	char *copy = wstrdup(wdm_string(key)), *item, *save = NULL;
	int found = 0;

	for (item = strtok_r(copy, LIST_SEPARATORS, &save); item && !found; item = strtok_r(NULL, LIST_SEPARATORS, &save))
		found = strcmp(item, name) == 0;
	wfree(copy);
	return found;
}

/* --- the state --------------------------------------------------------------- */

const char *wdm_state_dir(void)
{
	if (stateDir == NULL) {
		const char *env = getenv(WDM_STATE_ENV);

		stateDir = wstrdup(env && *env ? env : WDM_STATE_DIR);
	}
	return stateDir;
}

int wdm_safe_name(const char *name)
{
	const char *s;

	if (name == NULL || *name == 0 || *name == '.' || *name == '-')
		return 0;
	for (s = name; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-')
			return 0;
	return 1;
}

const char *wdm_power_button_action(const char *value)
{
	static const char *const actions[] = { "System", "Interactive", "Suspend", "Hibernate", "PowerOff", "Nothing" };
	size_t i;

	for (i = 0; value && i < sizeof(actions) / sizeof(actions[0]); i++)
		if (strcasecmp(value, actions[i]) == 0)
			return actions[i];
	return NULL;
}

/*
 * What the power button does under the login screen: as in the Waymaker
 * of the one who logged in last (users/NAME/Power, copied at each login);
 * nobody yet: the system's (logind). DisableRestartButtons: the system's.
 */
char *wdm_last_power_button_action(void)
{
	char *last = wdm_last_user(), *dir = last ? wdm_user_dir(last, 0) : NULL, *path, *action = NULL;
	WMPropList *power, *k, *v;

	wfree(last);
	if (dir == NULL || wdm_bool("DisableRestartButtons")) {
		wfree(dir);
		return NULL;
	}
	path = wstrprintf("%s/%s", dir, WDM_USER_POWER);
	wfree(dir);
	power = WMReadPropListFromFile(path);
	wfree(path);
	if (power && WMIsPLDictionary(power)) {
		k = WMCreatePLString("PowerButtonAction");
		v = WMGetFromPLDictionary(power, k);
		WMReleasePropList(k);
		if (v && WMIsPLString(v) && wdm_power_button_action(WMGetFromPLString(v)))
			action = wstrdup(wdm_power_button_action(WMGetFromPLString(v)));
	}
	if (power)
		WMReleasePropList(power);
	return action;
}

char *wdm_user_dir(const char *user, int create)
{
	char *dir;

	if (!wdm_safe_name(user))
		return NULL;
	dir = wstrprintf("%s/users/%s", wdm_state_dir(), user);
	if (create)
		wmkdirhier(dir);
	return dir;
}

static WMPropList *readState(const char *user)
{
	char *dir = wdm_user_dir(user, 0), *path;
	WMPropList *pl;

	if (dir == NULL)
		return NULL;
	path = wstrprintf("%s/%s", dir, WDM_USER_STATE);
	pl = WMReadPropListFromFile(path);
	wfree(path);
	wfree(dir);
	if (pl && !WMIsPLDictionary(pl)) {
		WMReleasePropList(pl);
		pl = NULL;
	}
	return pl;
}

char *wdm_user_state(const char *user, const char *key)
{
	WMPropList *pl = readState(user), *name, *v;
	char *value = NULL;

	if (pl == NULL)
		return NULL;
	name = WMCreatePLString(key);
	v = WMGetFromPLDictionary(pl, name);
	if (v && WMIsPLString(v) && *WMGetFromPLString(v))
		value = wstrdup(WMGetFromPLString(v));
	WMReleasePropList(name);
	WMReleasePropList(pl);
	return value;
}

static void put(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k, *v;

	if (value == NULL)
		return;
	k = WMCreatePLString(key);
	v = WMCreatePLString(value);
	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

void wdm_set_user_state(const char *user, const char *session, const char *language, const char *layout)
{
	char *dir = wdm_user_dir(user, 1), *path;
	WMPropList *pl;

	if (dir == NULL)
		return;
	chmod(dir, STATE_DIR_MODE);
	pl = readState(user);
	if (pl == NULL)
		pl = WMCreatePLDictionary(NULL, NULL);
	put(pl, "Session", session);
	put(pl, "Language", language);
	put(pl, "Layout", layout);
	path = wstrprintf("%s/%s", dir, WDM_USER_STATE);
	WMWritePropListToFile(pl, path);
	chmod(path, STATE_DIR_MODE & ~(S_IXUSR | S_IXGRP | S_IXOTH));
	wfree(path);
	wfree(dir);
	WMReleasePropList(pl);
}

char *wdm_last_user(void)
{
	char *path = wstrprintf("%s/%s", wdm_state_dir(), WDM_LAST_USER);
	WMPropList *pl = WMReadPropListFromFile(path);
	char *user = NULL;

	wfree(path);
	if (pl && WMIsPLString(pl) && wdm_safe_name(WMGetFromPLString(pl)))
		user = wstrdup(WMGetFromPLString(pl));
	if (pl)
		WMReleasePropList(pl);
	return user;
}

void wdm_set_last_user(const char *user)
{
	char *path;
	WMPropList *pl;

	if (!wdm_safe_name(user))
		return;
	path = wstrprintf("%s/%s", wdm_state_dir(), WDM_LAST_USER);
	pl = WMCreatePLString(user);
	WMWritePropListToFile(pl, path);
	chmod(path, STATE_DIR_MODE & ~(S_IXUSR | S_IXGRP | S_IXOTH));
	WMReleasePropList(pl);
	wfree(path);
}
