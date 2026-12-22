/*
 * userdefaults.c -- WMUserDefaults, the user defaults database
 *
 * The standard database searches, in order: the application domain
 * ($XDG_CONFIG_HOME/waymaker/<AppName>), the global domain
 * ($XDG_CONFIG_HOME/waymaker/WMGLOBAL) and the system wide copies of both
 * ($XDG_CONFIG_DIRS, default /etc/xdg/waymaker). The file format is the
 * property list text format of Window Maker. Writes always go to the
 * application domain.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

const char *WMUserDefaultsDidChangeNotification = "WMUserDefaultsDidChangeNotification";

#define SAVE_MS 1000	/* a slider dragged sets many values: saved together */

typedef struct W_UserDefaults {
	WMPropList *defaults;	/* domain name -> dictionary */
	WMPropList *appDomain;	/* the writable domain */
	WMPropList *searchList;	/* array of domain names */
	WMPropList *searchListArray;	/* resolved dictionaries, in order */
	WMPropList *overrides;	/* WMSetUDGlobalOverrides: over WMGLOBAL, under the application domain */
	char *path;	/* explicit file, or NULL for the standard database */
	long long timestamp;	/* of the application domain, in ns */
	long long stamps[4];	/* of the other domains of the search list (WMGLOBAL) */
	Bool dirty;
	Bool dontSync;
	W_FilesWatch *watch;	/* WMEnableUDPeriodicSynchronization: its files on disk */
	WMHandlerID saveTimer;	/* values set since, about to be saved */
	struct W_UserDefaults *next;
} UserDefaults;

static UserDefaults *sharedDefaultsList = NULL;
static char *applicationName = NULL;

void WMSetApplicationName(const char *name)
{
	wfree(applicationName);
	applicationName = name ? wstrdup(name) : NULL;
}

const char *WMApplicationName(void)
{
	return applicationName;
}

static char *applicationID;

void WMSetApplicationID(const char *id)
{
	wfree(applicationID);
	applicationID = id ? wstrdup(id) : NULL;
}

const char *WMApplicationID(void)
{
	return applicationID ? applicationID : applicationName;
}

/* the modification time in nanoseconds: two saves in the same second are two changes */
static long long fileTime(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return 0;
	return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

static char *domainPath(UserDefaults *db, const char *domain)
{
	if (db->path)
		return wstrdup(db->path);
	return wdefaultspathfordomain(domain);
}

static WMPropList *loadDomain(UserDefaults *db, const char *domain, Bool writable)
{
	char *path = domainPath(db, domain);
	WMPropList *user = WMReadPropListFromFile(path);
	WMPropList *global = NULL;

	if (user && !WMIsPLDictionary(user)) {
		wwarning("domain %s (%s) is not a dictionary, ignoring it", domain, path);
		WMReleasePropList(user);
		user = NULL;
	}
	if (db->path == NULL) {
		char *gpath = wglobaldefaultspathfordomain(domain);

		global = WMReadPropListFromFile(gpath);
		if (global && !WMIsPLDictionary(global)) {
			WMReleasePropList(global);
			global = NULL;
		}
		wfree(gpath);
	}
	wfree(path);

	if (user == NULL)
		user = WMCreatePLDictionary(NULL, NULL);
	if (global && !writable) {
		/* read-only domains merge user values over system ones */
		WMMergePLDictionaries(global, user, True);
		WMReleasePropList(user);
		return global;
	} else if (global) {
		/* keep system values only as fallback for missing keys */
		WMPropList *keys = WMGetPLDictionaryKeys(global);
		int i;

		for (i = 0; i < WMGetPropListItemCount(keys); i++) {
			WMPropList *k = WMGetFromPLArray(keys, i);

			if (WMGetFromPLDictionary(user, k) == NULL)
				WMPutInPLDictionary(user, k, WMGetFromPLDictionary(global, k));
		}
		WMReleasePropList(keys);
		WMReleasePropList(global);
	}
	return user;
}

static void resolveSearchList(UserDefaults *db)
{
	int i;

	if (db->searchListArray)
		WMReleasePropList(db->searchListArray);
	db->searchListArray = WMCreatePLArray(NULL);
	for (i = 0; i < WMGetPropListItemCount(db->searchList); i++) {
		WMPropList *name = WMGetFromPLArray(db->searchList, i);
		WMPropList *domain = WMGetFromPLDictionary(db->defaults, name);

		if (domain == NULL) {
			domain = loadDomain(db, WMGetFromPLString(name), i == 0);
			WMPutInPLDictionary(db->defaults, name, domain);
			WMReleasePropList(domain);
			if (i > 0 && i <= 4 && db->path == NULL) {
				char *path = domainPath(db, WMGetFromPLString(name));

				db->stamps[i - 1] = fileTime(path);
				wfree(path);
			}
		}
		WMAddToPLArray(db->searchListArray, domain);
		if (i == 0 && db->overrides)
			WMAddToPLArray(db->searchListArray, db->overrides);
	}
	db->appDomain = WMGetFromPLArray(db->searchListArray, 0);
}

static void synchronize(void *data)
{
	WMSynchronizeUserDefaults(data);
}

static void saveValues(void *data)
{
	UserDefaults *db = data;

	db->saveTimer = NULL;
	WMSynchronizeUserDefaults(db);
}

/* a value was set: saved by itself, with those set right after, when the database is kept synchronized */
static void valuesChanged(UserDefaults *db)
{
	db->dirty = True;
	if (db->watch && db->saveTimer == NULL)
		db->saveTimer = WMAddTimerHandler(SAVE_MS, saveValues, db);
}

WMUserDefaults *WMGetStandardUserDefaults(void)
{
	UserDefaults *db;
	const char *app = applicationName ? applicationName : "WINGsApplication";

	for (db = sharedDefaultsList; db; db = db->next)
		if (db->path == NULL)
			return db;

	db = wmalloc(sizeof(UserDefaults));
	db->defaults = WMCreatePLDictionary(NULL, NULL);
	db->searchList = WMCreatePLArray(NULL);
	{
		WMPropList *a = WMCreatePLString(app);
		WMPropList *g = WMCreatePLString("WMGLOBAL");

		WMAddToPLArray(db->searchList, a);
		WMAddToPLArray(db->searchList, g);
		WMReleasePropList(a);
		WMReleasePropList(g);
	}
	resolveSearchList(db);
	{
		char *path = wdefaultspathfordomain(app);

		db->timestamp = fileTime(path);
		wfree(path);
	}
	db->next = sharedDefaultsList;
	sharedDefaultsList = db;
	return db;
}

WMUserDefaults *WMGetDefaultsFromPath(const char *path)
{
	UserDefaults *db;
	WMPropList *name;

	for (db = sharedDefaultsList; db; db = db->next)
		if (db->path && strcmp(db->path, path) == 0)
			return db;

	db = wmalloc(sizeof(UserDefaults));
	db->path = wexpandpath(path);
	db->defaults = WMCreatePLDictionary(NULL, NULL);
	db->searchList = WMCreatePLArray(NULL);
	name = WMCreatePLString(db->path);
	WMAddToPLArray(db->searchList, name);
	WMReleasePropList(name);
	resolveSearchList(db);
	db->timestamp = fileTime(db->path);
	db->next = sharedDefaultsList;
	sharedDefaultsList = db;
	return db;
}

static char *appDomainPath(UserDefaults *db)
{
	WMPropList *name = WMGetFromPLArray(db->searchList, 0);

	return domainPath(db, WMGetFromPLString(name));
}

void WMSaveUserDefaults(WMUserDefaults *db)
{
	char *path;

	if (db->appDomain == NULL)
		return;
	path = appDomainPath(db);
	if (WMWritePropListToFile(db->appDomain, path)) {
		db->timestamp = fileTime(path);
		db->dirty = False;
	}
	wfree(path);
}

/* WMGLOBAL changed on disk (WPrefs chose another theme): read again; True when one did */
static Bool reloadOtherDomains(UserDefaults *db)
{
	Bool changed = False;
	int i;

	for (i = 1; db->path == NULL && i < WMGetPropListItemCount(db->searchList) && i <= 4; i++) {
		WMPropList *name = WMGetFromPLArray(db->searchList, i);
		char *path = domainPath(db, WMGetFromPLString(name));

		if (fileTime(path) != db->stamps[i - 1]) {
			WMRemoveFromPLDictionary(db->defaults, name);
			changed = True;
		}
		wfree(path);
	}
	if (changed)
		resolveSearchList(db);	/* reads them, and their stamps */
	return changed;
}

/* the global domains only: the application's unsaved values neither saved nor lost */
Bool W_ReloadGlobalDefaults(WMUserDefaults *db)
{
	return reloadOtherDomains(db);
}

void WMSynchronizeUserDefaults(WMUserDefaults *db)
{
	char *path = appDomainPath(db);
	long long t = fileTime(path);

	if (reloadOtherDomains(db) && !(t != 0 && t != db->timestamp))
		WMPostNotificationName(WMUserDefaultsDidChangeNotification, db, NULL);
	if (t != 0 && t != db->timestamp) {
		/* changed on disk: reload; local unsaved changes lose */
		WMPropList *fresh = WMReadPropListFromFile(path);

		if (fresh && WMIsPLDictionary(fresh)) {
			WMPropList *name = WMGetFromPLArray(db->searchList, 0);

			WMPutInPLDictionary(db->defaults, name, fresh);
			resolveSearchList(db);
			db->dirty = False;
			db->timestamp = t;
			WMPostNotificationName(WMUserDefaultsDidChangeNotification, db, NULL);
		}
		if (fresh)
			WMReleasePropList(fresh);
	} else if (db->dirty) {
		WMSaveUserDefaults(db);
	}
	wfree(path);
}

/* its files followed: read again when another program writes them, saved after a value is set */
void WMEnableUDPeriodicSynchronization(WMUserDefaults *db, Bool enable)
{
	if (enable && db->watch == NULL) {
		WMArray *paths = WMCreateArrayWithDestructor(2, wfree);
		int i;

		for (i = 0; i < (db->path ? 1 : WMGetPropListItemCount(db->searchList)); i++)
			WMAddToArray(paths, domainPath(db, WMGetFromPLString(WMGetFromPLArray(db->searchList, i))));
		db->watch = W_WatchFiles(paths, synchronize, db);
		WMFreeArray(paths);
		WMSynchronizeUserDefaults(db);	/* what changed before */
	} else if (!enable && db->watch) {
		W_UnwatchFiles(db->watch);
		db->watch = NULL;
		if (db->saveTimer)
			WMDeleteTimerHandler(db->saveTimer);
		db->saveTimer = NULL;
	}
}

WMPropList *WMGetUDKeys(WMUserDefaults *db)
{
	return WMGetPLDictionaryKeys(db->appDomain);
}

WMPropList *WMGetUDObjectForKey(WMUserDefaults *db, const char *defaultName)
{
	WMPropList *key = WMCreatePLString(defaultName), *obj = NULL;
	int i;

	for (i = 0; i < WMGetPropListItemCount(db->searchListArray) && obj == NULL; i++)
		obj = WMGetFromPLDictionary(WMGetFromPLArray(db->searchListArray, i), key);
	WMReleasePropList(key);
	return obj;
}

void WMSetUDObjectForKey(WMUserDefaults *db, WMPropList *object, const char *defaultName)
{
	WMPropList *key = WMCreatePLString(defaultName);

	valuesChanged(db);
	WMPutInPLDictionary(db->appDomain, key, object);
	WMReleasePropList(key);
}

void WMRemoveUDObjectForKey(WMUserDefaults *db, const char *defaultName)
{
	WMPropList *key = WMCreatePLString(defaultName);

	valuesChanged(db);
	WMRemoveFromPLDictionary(db->appDomain, key);
	WMReleasePropList(key);
}

char *WMGetUDStringForKey(WMUserDefaults *db, const char *defaultName)
{
	return WMGetFromPLString(WMGetUDObjectForKey(db, defaultName));
}

int WMGetUDIntegerForKey(WMUserDefaults *db, const char *defaultName)
{
	char *s = WMGetUDStringForKey(db, defaultName);

	return s ? (int)strtol(s, NULL, 0) : 0;
}

float WMGetUDFloatForKey(WMUserDefaults *db, const char *defaultName)
{
	char *s = WMGetUDStringForKey(db, defaultName);

	return s ? (float)strtod(s, NULL) : 0.0f;
}

Bool WMGetUDBoolForKey(WMUserDefaults *db, const char *defaultName)
{
	char *s = WMGetUDStringForKey(db, defaultName);

	if (s == NULL)
		return False;
	if (strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcasecmp(s, "TRUE") == 0 ||
	    strcasecmp(s, "T") == 0)
		return True;
	return strtol(s, NULL, 0) != 0;
}

void WMSetUDStringForKey(WMUserDefaults *db, const char *value, const char *defaultName)
{
	WMPropList *v = WMCreatePLString(value);

	WMSetUDObjectForKey(db, v, defaultName);
	WMReleasePropList(v);
}

void WMSetUDIntegerForKey(WMUserDefaults *db, int value, const char *defaultName)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%d", value);
	WMSetUDStringForKey(db, buf, defaultName);
}

void WMSetUDFloatForKey(WMUserDefaults *db, float value, const char *defaultName)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%f", (double)value);
	WMSetUDStringForKey(db, buf, defaultName);
}

void WMSetUDBoolForKey(WMUserDefaults *db, Bool value, const char *defaultName)
{
	WMSetUDStringForKey(db, value ? "YES" : "NO", defaultName);
}

WMPropList *WMGetUDSearchList(WMUserDefaults *db)
{
	return db->searchList;
}

void WMSetUDSearchList(WMUserDefaults *db, WMPropList *list)
{
	if (!WMIsPLArray(list) || WMGetPropListItemCount(list) == 0)
		return;
	WMRetainPropList(list);
	WMReleasePropList(db->searchList);
	db->searchList = list;
	resolveSearchList(db);
	if (db->watch) {	/* other files */
		WMEnableUDPeriodicSynchronization(db, False);
		WMEnableUDPeriodicSynchronization(db, True);
	}
}

/*
 * Values read over the global domains (WMGLOBAL), as if they were written
 * there, without touching any file: the theme of another person shown by
 * the login screen. The application's own domain still comes first. NULL:
 * none again. Kept until replaced; WMReloadWidgetTheme applies them.
 */
void WMSetUDGlobalOverrides(WMUserDefaults *db, WMPropList *dict)
{
	if (db == NULL || (dict && !WMIsPLDictionary(dict)))
		return;
	if (dict)
		WMRetainPropList(dict);
	if (db->overrides)
		WMReleasePropList(db->overrides);
	db->overrides = dict;
	resolveSearchList(db);
}

void WMReleaseUserDefaults(WMUserDefaults *db)
{
	UserDefaults **link = &sharedDefaultsList;

	while (*link && *link != db)
		link = &(*link)->next;
	if (*link)
		*link = db->next;
	WMEnableUDPeriodicSynchronization(db, False);
	WMReleasePropList(db->defaults);
	WMReleasePropList(db->searchList);
	WMReleasePropList(db->searchListArray);
	if (db->overrides)
		WMReleasePropList(db->overrides);
	wfree(db->path);
	wfree(db);
}
