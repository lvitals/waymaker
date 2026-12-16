/*
 * sound.c -- the sounds of the desktop (Window Maker's WMSound events)
 *
 * Window Maker played its events through a sound server; here they are
 * the names of the Sound Theme Specification (window-new, window-close,
 * window-minimized, desktop-switch-left, service-login...), each with
 * a few alternatives, looked up in $XDG_DATA_DIRS/sounds/<SoundTheme>/stereo
 * then in the freedesktop theme, and played by the first player found
 * (pw-play, paplay, canberra-gtk-play), which runs on its own. An event not
 * named here is a name of the specification itself (power-plug,
 * network-connectivity-lost...). Off unless DisableSound = NO.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const struct {
	const char *event;
	const char *names[4];	/* the first one found plays */
} events[] = {
	{ "startup", { "desktop-login", "service-login", NULL } },
	{ "exit", { "desktop-logout", "service-logout", NULL } },
	{ "new", { "window-new", NULL } },
	{ "close", { "window-close", NULL } },
	{ "minimize", { "window-minimized", NULL } },
	{ "restore", { "window-unminimized", NULL } },
	{ "maximize", { "window-maximized", NULL } },
	{ "unmaximize", { "window-unmaximized", NULL } },
	{ "shade", { "window-shade", NULL } },
	{ "workspace-left", { "desktop-switch-left", "desktop-switch", NULL } },
	{ "workspace-right", { "desktop-switch-right", "desktop-switch", NULL } },
	{ "warning", { "dialog-warning", NULL } },
	{ "message", { "message-new-instant", "message", "dialog-information", NULL } },
};

static bool find_sound(const char *theme, const char *name, char *out, size_t size)
{
	static const char *const exts[] = { "oga", "ogg", "wav" };
	const char *dirs = getenv("XDG_DATA_DIRS");
	char list[2048];
	char *dir, *save = NULL;
	size_t e;

	snprintf(list, sizeof(list), "%s/.local/share:%s", getenv("HOME") ? getenv("HOME") : "",
		 dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save))
		for (e = 0; e < sizeof(exts) / sizeof(exts[0]); e++) {
			snprintf(out, size, "%s/sounds/%s/stereo/%s.%s", dir, theme, name, exts[e]);
			if (access(out, R_OK) == 0)
				return true;
		}
	return false;
}

static const char *player(void)
{
	static const char *const players[] = { "pw-play", "paplay", "canberra-gtk-play" };
	static const char *found;
	static bool searched;
	size_t i;

	if (searched)
		return found;
	searched = true;
	for (i = 0; i < sizeof(players) / sizeof(players[0]) && !found; i++) {
		const char *path = getenv("PATH");
		char buf[1024];

		while (path && *path && !found) {
			size_t n = strcspn(path, ":");

			snprintf(buf, sizeof(buf), "%.*s/%s", (int)n, path, players[i]);
			if (n > 0 && access(buf, X_OK) == 0)
				found = players[i];
			path += n + (path[n] == ':');
		}
	}
	return found;
}

void sound_play(const char *event)
{
	const char *theme = defaults_string("SoundTheme", "freedesktop"), *play;
	const char *own[2] = { event, NULL };
	const char *const *names = own;
	char file[1200], line[1400];
	size_t i;
	int k;

	if (event == NULL || *event == 0 || strchr(event, '/') || strchr(event, '\'') ||
	    defaults_bool("DisableSound", true) || (play = player()) == NULL)
		return;
	for (i = 0; i < sizeof(events) / sizeof(events[0]); i++)
		if (strcmp(events[i].event, event) == 0)
			names = events[i].names;
	for (k = 0; k < 4 && names[k]; k++)
		if (find_sound(theme, names[k], file, sizeof(file)) ||
		    find_sound("freedesktop", names[k], file, sizeof(file))) {
			if (strcmp(play, "canberra-gtk-play") == 0)
				snprintf(line, sizeof(line), "%s -f '%s'", play, file);
			else
				snprintf(line, sizeof(line), "%s '%s'", play, file);
			spawn(line);
			return;
		}
}
