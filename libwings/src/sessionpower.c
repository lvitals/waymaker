/*
 * sessionpower.c -- power off, reboot, suspend and hibernate, on any Unix
 *
 * The command for each is found once, from what the system has: systemd's
 * systemctl (when systemd runs), elogind's loginctl, else the system's own
 * (shutdown -p on the BSDs, zzz and ZZZ on OpenBSD, NetBSD, FreeBSD and Void
 * Linux, poweroff and reboot elsewhere). Hibernation is offered only where
 * it can work: Linux with "disk" in /sys/power/state and a swap, OpenBSD
 * with ZZZ. Nothing is linked: the commands run through /bin/sh by the
 * caller, so a policy of the system (polkit, the operator group, doas)
 * decides who may.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

static const char *sysroot = "";	/* tests: a directory standing for / */
static const char *searchPath;	/* tests: PATH; NULL: the environment's */
static const char *sysname;	/* tests: uname's; NULL: the system's */
static Bool found;
static char commands[4][96];

void W_SetSessionPowerRoot(const char *root, const char *path, const char *name)
{
	sysroot = root ? root : "";
	searchPath = path;
	sysname = name;
	found = False;
}

/* a program in PATH (and the usual places of system programs, often left out of a user's PATH) */
static Bool hasProgram(const char *name)
{
	const char *path = searchPath ? searchPath : getenv("PATH"), *p;
	static const char *const extra[] = { "/sbin", "/usr/sbin", "/usr/local/sbin", "/bin", "/usr/bin", NULL };
	char file[512];
	int i;

	for (p = path; p && *p;) {
		const char *end = strchr(p, ':');
		size_t n = end ? (size_t)(end - p) : strlen(p);

		if (n > 0 && n < 400) {
			snprintf(file, sizeof(file), "%s%.*s/%s", sysroot, (int)n, p, name);
			if (access(file, X_OK) == 0)
				return True;
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
	if (searchPath)
		return False;
	for (i = 0; extra[i]; i++) {
		snprintf(file, sizeof(file), "%s%s/%s", sysroot, extra[i], name);
		if (access(file, X_OK) == 0)
			return True;
	}
	return False;
}

static Bool isDirectory(const char *path)
{
	char file[512];
	struct stat st;

	snprintf(file, sizeof(file), "%s%s", sysroot, path);
	return stat(file, &st) == 0 && S_ISDIR(st.st_mode);
}

/* a word among the words of a small file (/sys/power/state: "freeze mem disk") */
static Bool fileHasWord(const char *path, const char *word)
{
	char file[512], buf[512], *tok, *save = NULL;
	FILE *f;
	size_t n;

	snprintf(file, sizeof(file), "%s%s", sysroot, path);
	if ((f = fopen(file, "r")) == NULL)
		return False;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	for (tok = strtok_r(buf, " \t\n[]", &save); tok; tok = strtok_r(NULL, " \t\n[]", &save))
		if (strcmp(tok, word) == 0)
			return True;
	return False;
}

/* a swap in /proc/swaps: a line after the heading */
static Bool hasSwap(void)
{
	char file[512], line[256];
	FILE *f;
	int lines = 0;

	snprintf(file, sizeof(file), "%s/proc/swaps", sysroot);
	if ((f = fopen(file, "r")) == NULL)
		return False;
	while (fgets(line, sizeof(line), f))
		if (line[0] != '\n')
			lines++;
	fclose(f);
	return lines > 1;
}

static void set(WMPowerAction a, const char *command)
{
	snprintf(commands[a], sizeof(commands[a]), "%s", command ? command : "");
}

static void findCommands(void)
{
	struct utsname u;
	const char *name = sysname;
	Bool isLinux, isBsd;

	if (found)
		return;
	found = True;
	memset(commands, 0, sizeof(commands));
	if (name == NULL)
		name = uname(&u) == 0 ? u.sysname : "";
	isLinux = strcmp(name, "Linux") == 0;
	isBsd = strstr(name, "BSD") != NULL || strcmp(name, "DragonFly") == 0;

	if (isLinux && isDirectory("/run/systemd/system") && hasProgram("systemctl")) {
		/* systemd: logind asks polkit, a user at the seat may */
		set(WMPowerOff, "systemctl poweroff");
		set(WMPowerReboot, "systemctl reboot");
		set(WMPowerSuspend, "systemctl suspend");
		set(WMPowerHibernate, "systemctl hibernate");
	} else if (hasProgram("loginctl") && (isLinux || isDirectory("/run/elogind"))) {
		/* elogind (OpenRC, runit, s6 without systemd) */
		set(WMPowerOff, "loginctl poweroff");
		set(WMPowerReboot, "loginctl reboot");
		set(WMPowerSuspend, "loginctl suspend");
		set(WMPowerHibernate, "loginctl hibernate");
	} else if (isBsd) {
		/* the operator group may shut down; zzz suspends (apm or acpiconf behind it) */
		set(WMPowerOff, "shutdown -p now");
		set(WMPowerReboot, "shutdown -r now");
		if (hasProgram("zzz"))
			set(WMPowerSuspend, "zzz");
		if (hasProgram("ZZZ"))	/* OpenBSD: to disk */
			set(WMPowerHibernate, "ZZZ");
	} else {
		/* another Unix, or Linux with neither: its own programs (Void's zzz) */
		set(WMPowerOff, hasProgram("poweroff") ? "poweroff" : "shutdown -h now");
		set(WMPowerReboot, hasProgram("reboot") ? "reboot" : "shutdown -r now");
		if (hasProgram("zzz")) {
			set(WMPowerSuspend, "zzz");
			set(WMPowerHibernate, "zzz -Z");
		}
	}

	if (isLinux) {
		/* what the kernel can: suspend to RAM (or idle), to disk with a swap to write to */
		if (!fileHasWord("/sys/power/state", "mem") && !fileHasWord("/sys/power/state", "freeze"))
			set(WMPowerSuspend, NULL);
		if (!fileHasWord("/sys/power/state", "disk") || !hasSwap())
			set(WMPowerHibernate, NULL);
	}
}

Bool WMPowerActionAvailable(WMPowerAction action)
{
	if ((unsigned)action > WMPowerHibernate)
		return False;
	findCommands();
	return commands[action][0] != 0;
}

const char *WMPowerActionCommand(WMPowerAction action)
{
	return WMPowerActionAvailable(action) ? commands[action] : NULL;
}
