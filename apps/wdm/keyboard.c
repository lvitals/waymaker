/*
 * keyboard.c -- the keyboard of the system, as localectl set it
 *
 * The layout, model, variant and options of /etc/vconsole.conf (XKBLAYOUT=...,
 * written by systemd-localed), else of the X configuration
 * (/etc/X11/xorg.conf.d/00-keyboard.conf, Option "XkbLayout"). The daemon
 * gives them to the compositor of the login screen as XKB_DEFAULT_*, which
 * xkbcommon reads; the login screen offers the layouts to log in with.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "wdm.h"

#include <stdio.h>
#include <string.h>

#define VCONSOLE "/etc/vconsole.conf"
#define XORG_KEYBOARD "/etc/X11/xorg.conf.d/00-keyboard.conf"
#define XKB_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-,:()+"
#define MAX_LINE 256

/* KEY=value of a file of shell assignments (vconsole.conf), new string */
static char *assignment(const char *path, const char *key)
{
	FILE *f = fopen(path, "r");
	char line[MAX_LINE], *value = NULL;
	size_t n = strlen(key);

	while (f && value == NULL && fgets(line, sizeof(line), f)) {
		char *v;

		line[strcspn(line, "\r\n")] = 0;
		if (strncmp(line, key, n) != 0 || line[n] != '=')
			continue;
		v = line + n + 1;
		if (*v == '"' || *v == '\'') {
			char q = *v++;
			char *end = strchr(v, q);

			if (end)
				*end = 0;
		}
		/* a layout list ("us,br") or options ("ctrl:nocaps,compose:ralt") */
		if (*v && strspn(v, XKB_CHARS) == strlen(v))
			value = wstrdup(v);
	}
	if (f)
		fclose(f);
	return value;
}

/* Option "XkbLayout" "br" of the X configuration, new string */
static char *xorgOption(const char *option)
{
	FILE *f = fopen(XORG_KEYBOARD, "r");
	char line[MAX_LINE], *value = NULL, *s, *q;

	while (f && value == NULL && fgets(line, sizeof(line), f)) {
		if ((s = strstr(line, option)) == NULL)
			continue;
		s += strlen(option);
		if ((s = strchr(s + 1, '"')) == NULL || (q = strchr(s + 1, '"')) == NULL)
			continue;
		value = wstrndup(s + 1, (size_t)(q - s - 1));
	}
	if (f)
		fclose(f);
	return value;
}

static const char *const xkbKeys[][3] = {
	{ "XKBLAYOUT", "\"XkbLayout\"", "XKB_DEFAULT_LAYOUT" },
	{ "XKBMODEL", "\"XkbModel\"", "XKB_DEFAULT_MODEL" },
	{ "XKBVARIANT", "\"XkbVariant\"", "XKB_DEFAULT_VARIANT" },
	{ "XKBOPTIONS", "\"XkbOptions\"", "XKB_DEFAULT_OPTIONS" },
};

char *wdm_system_keyboard(WDMXkb which)
{
	char *v;

	if ((int)which < 0 || (size_t)which >= sizeof(xkbKeys) / sizeof(xkbKeys[0]))
		return NULL;
	v = assignment(VCONSOLE, xkbKeys[which][0]);
	return v ? v : xorgOption(xkbKeys[which][1]);
}

void wdm_keyboard_env(char **env, int max, int *n)
{
	size_t i;

	for (i = 0; i < sizeof(xkbKeys) / sizeof(xkbKeys[0]) && *n + 1 < max; i++) {
		char *v = wdm_system_keyboard((WDMXkb)i);

		if (v) {
			env[(*n)++] = wstrprintf("%s=%s", xkbKeys[i][2], v);
			wfree(v);
		}
	}
	env[*n] = NULL;
}
