/*
 * wdm-config -- a person's automatic login, turned on or off by them
 *
 *   pkexec wdm-config --autologin on | off
 *
 * WPrefs › System › Users runs it through pkexec: polkit asks an
 * administrator's password (org.waymaker.wdm.autologin). The person is the
 * one who ran pkexec (PKEXEC_UID), never a name given on the command line:
 * "on" makes them the one signed in when the computer starts, "off" turns
 * it off only when they are that one. The other settings of the system's
 * file are kept as they are; it is written whole and at once, readable by
 * all (the login screen reads it).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wdm.h"

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONFIG_MODE 0644

int wdm_debugging;

void wdm_log(const char *fmt, ...)
{
	(void)fmt;
}

void wdm_debug(const char *fmt, ...)
{
	(void)fmt;
}

static void put(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

int main(int argc, char **argv)
{
	const char *uidText = getenv("PKEXEC_UID");
	struct passwd *pw;
	WMPropList *settings;
	char *dir, *slash, *end;
	long uid;
	int on;

	if (argc != 3 || strcmp(argv[1], "--autologin") != 0 || (strcmp(argv[2], "on") != 0 && strcmp(argv[2], "off") != 0)) {
		fprintf(stderr, "usage: pkexec wdm-config --autologin on|off\n");
		return 2;
	}
	on = strcmp(argv[2], "on") == 0;
	if (geteuid() != 0) {
		fprintf(stderr, "wdm-config: only root changes the login screen's settings\n");
		return 1;
	}
	/* the caller of pkexec, and nothing else of its environment */
	unsetenv(WDM_CONFIG_ENV);
	unsetenv("XDG_CONFIG_DIRS");
	uid = uidText ? strtol(uidText, &end, 10) : -1;
	if (uidText == NULL || *end != 0 || uid < 0 || (pw = getpwuid((uid_t)uid)) == NULL || !wdm_safe_name(pw->pw_name)) {
		fprintf(stderr, "wdm-config: run it through pkexec\n");
		return 1;
	}
	settings = WMReadPropListFromFile(wdm_config_path());
	if (settings && !WMIsPLDictionary(settings)) {
		fprintf(stderr, "wdm-config: %s is not a dictionary of settings; left as it is\n", wdm_config_path());
		return 1;
	}
	if (settings == NULL)
		settings = WMCreatePLDictionary(NULL, NULL);
	wdm_config_load();
	if (on) {
		put(settings, "AutomaticLoginEnable", "YES");
		put(settings, "AutomaticLogin", pw->pw_name);
	} else if (strcmp(wdm_string("AutomaticLogin"), pw->pw_name) == 0) {
		put(settings, "AutomaticLoginEnable", "NO");
	} else {
		return 0;	/* someone else's: not theirs to turn off */
	}
	dir = wstrdup(wdm_config_path());
	slash = strrchr(dir, '/');
	if (slash) {
		*slash = 0;
		wmkdirhier(dir);
	}
	wfree(dir);
	umask(022);
	if (!WMWritePropListToFile(settings, wdm_config_path())) {
		fprintf(stderr, "wdm-config: %s could not be written\n", wdm_config_path());
		return 1;
	}
	chmod(wdm_config_path(), CONFIG_MODE);
	WMReleasePropList(settings);
	return 0;
}
