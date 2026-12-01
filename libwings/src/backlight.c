/*
 * backlight.c -- the light of the screen and of the keyboard (WBacklight.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "WINGs/WBacklight.h"
#include "WINGs/WCmdRun.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *sysroot = "";

void W_SetBacklightRoot(const char *root)
{
	sysroot = root ? root : "";
}

static int readInt(const char *subsystem, const char *device, const char *file)
{
	char path[PATH_MAX], buf[32] = "";
	FILE *f;

	snprintf(path, sizeof(path), "%s/sys/class/%s/%s/%s", sysroot, subsystem, device, file);
	if ((f = fopen(path, "r")) == NULL)
		return -1;
	if (fgets(buf, sizeof(buf), f) == NULL)
		buf[0] = 0;
	fclose(f);
	return *buf ? atoi(buf) : -1;
}

/* the backlight to use, as the kernel documents it: firmware, else platform, else raw */
static Bool findScreen(char *device, size_t size)
{
	static const char *const order[] = { "firmware", "platform", "raw" };
	char dir[PATH_MAX];
	int best = 3, i;
	DIR *d;
	struct dirent *e;

	snprintf(dir, sizeof(dir), "%s/sys/class/backlight", sysroot);
	if ((d = opendir(dir)) == NULL)
		return False;
	while ((e = readdir(d)) != NULL) {
		char path[PATH_MAX + 300], type[32] = "";
		FILE *f;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s/type", dir, e->d_name);
		if ((f = fopen(path, "r")) == NULL)
			continue;
		if (fgets(type, sizeof(type), f) == NULL)
			type[0] = 0;
		fclose(f);
		type[strcspn(type, "\n")] = 0;
		for (i = 0; i < best; i++)
			if (strcmp(type, order[i]) == 0)
				break;
		if (i < best && strlen(e->d_name) < size) {
			best = i;
			snprintf(device, size, "%s", e->d_name);
		}
	}
	closedir(d);
	return best < 3;
}

static Bool findKeyboard(char *device, size_t size)
{
	char dir[PATH_MAX];
	DIR *d;
	struct dirent *e;
	Bool found = False;

	snprintf(dir, sizeof(dir), "%s/sys/class/leds", sysroot);
	if ((d = opendir(dir)) == NULL)
		return False;
	while (!found && (e = readdir(d)) != NULL) {
		const char *fn = strrchr(e->d_name, ':');

		if (fn && strcmp(fn + 1, "kbd_backlight") == 0 && strlen(e->d_name) < size) {
			snprintf(device, size, "%s", e->d_name);
			found = True;
		}
	}
	closedir(d);
	return found;
}

static const char *subsystemOf(WMLightKind kind)
{
	return kind == WMLightScreen ? "backlight" : "leds";
}

Bool WMLightFind(WMLightKind kind, char *device, size_t size, int *max)
{
	int m;

	if (!(kind == WMLightScreen ? findScreen(device, size) : findKeyboard(device, size)))
		return False;
	m = readInt(subsystemOf(kind), device, "max_brightness");
	if (max)
		*max = m;
	return m > 0;
}

/* --- without /sys: the system's own programs ---------------------------------------- */

/*
 * FreeBSD's backlight(8) ("brightness: 50"; backlight 75) for the screen;
 * wsconsctl(8) of OpenBSD and NetBSD (display.brightness=50.00%,
 * keyboard.backlight=40.00%). Whichever is there, by what answers.
 */
static const char *wsconsName(WMLightKind kind)
{
	return kind == WMLightScreen ? "display.brightness" : "keyboard.backlight";
}

static int programGet(WMLightKind kind)
{
	char *out = NULL, *p;
	int status = 1, v = -1;

	if (*sysroot)
		return -1;	/* tests: /sys alone */
	if (kind == WMLightScreen && cmd_have("backlight")) {
		const char *args[] = { NULL };

		out = cmd_run("backlight", args, 0, &status);
	}
	if ((out == NULL || status != 0) && cmd_have("wsconsctl")) {
		const char *args[] = { wsconsName(kind), NULL };

		free(out);
		out = cmd_run("wsconsctl", args, 0, &status);
	}
	if (out && status == 0 && (p = strpbrk(out, ":=")) != NULL)
		v = (int)(atof(p + 1) + 0.5);
	free(out);
	return v >= 0 && v <= 100 ? v : -1;
}

static Bool programSet(WMLightKind kind, int percent)
{
	char value[48];
	int status = 1;

	if (*sysroot)
		return False;
	if (kind == WMLightScreen && cmd_have("backlight")) {
		const char *args[] = { value, NULL };

		snprintf(value, sizeof(value), "%d", percent);
		free(cmd_run("backlight", args, 1, &status));
		if (status == 0)
			return True;
	}
	if (cmd_have("wsconsctl")) {
		const char *args[] = { value, NULL };

		snprintf(value, sizeof(value), "%s=%d", wsconsName(kind), percent);
		free(cmd_run("wsconsctl", args, 1, &status));
	}
	return status == 0;
}

int WMLightGet(WMLightKind kind)
{
	char device[128];
	int max, v;

	if (!WMLightFind(kind, device, sizeof(device), &max))
		return programGet(kind);
	v = readInt(subsystemOf(kind), device, "brightness");
	return v < 0 ? -1 : (int)(((long)v * 100 + max / 2) / max);
}

int WMLightSteps(WMLightKind kind)
{
	char device[128];
	int max;

	if (WMLightFind(kind, device, sizeof(device), &max))
		return max;
	return programGet(kind) >= 0 ? 100 : 0;	/* the programs take percents */
}

Bool WMLightSet(WMLightKind kind, int percent)
{
	char device[128], path[PATH_MAX], text[16];
	int max, value, fd, n;

	percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
	if (kind == WMLightScreen && percent < 1)
		percent = 1;	/* never black */
	if (!WMLightFind(kind, device, sizeof(device), &max))
		return programSet(kind, percent);
	value = (int)(((long)percent * max + 50) / 100);
	if (kind == WMLightScreen && value < 1)
		value = 1;	/* never black */
	n = snprintf(text, sizeof(text), "%d", value);
	snprintf(path, sizeof(path), "%s/sys/class/%s/%s/brightness", sysroot, subsystemOf(kind), device);
	if ((fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC)) >= 0) {
		Bool ok = write(fd, text, (size_t)n) == n;

		close(fd);
		if (ok)
			return True;
	}
	if (*sysroot)
		return False;	/* tests: no logind */
	{
		/* not the user's to write: logind, for the user of the session */
		const char *args[] = { "call", "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
				       "org.freedesktop.login1.Session", "SetBrightness", "ssu", subsystemOf(kind), device,
				       text, NULL };
		int status = 1;

		free(cmd_run("busctl", args, 1, &status));
		return status == 0;
	}
}
