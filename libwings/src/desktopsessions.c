/*
 * desktopsessions.c -- the sessions one can log in to (WDesktop.h)
 *
 * The .desktop files of $XDG_DATA_DIRS/wayland-sessions (Waymaker and the
 * others installed) and $XDG_DATA_DIRS/xsessions, as every display manager
 * reads them: the first directory that has a name wins (shown or hidden),
 * Hidden=true removes it, TryExec must be found. An X session with the
 * name of a Wayland one is NAME-xorg. Relative
 * directories in XDG_DATA_DIRS are skipped (a login manager runs as root).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"
#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WCmdRun.h>

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define DESKTOP_SUFFIX ".desktop"
#define XORG_SUFFIX "-xorg"
#define GROUP "Desktop Entry"

static int byName(const void *a, const void *b)
{
	const WMDesktopSession *x = *(WMDesktopSession *const *)a, *y = *(WMDesktopSession *const *)b;

	return strcasecmp(x->name, y->name);
}

static WMDesktopSession *findId(WMArray *list, const char *id)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(list); i++) {
		WMDesktopSession *s = WMGetFromArray(list, i);

		if (strcmp(s->id, id) == 0)
			return s;
	}
	return NULL;
}

static Bool tryExecFound(const char *tryExec)
{
	if (tryExec == NULL || *tryExec == 0)
		return True;
	if (*tryExec == '/')
		return access(tryExec, X_OK) == 0;
	return cmd_have(tryExec) != 0;
}

char *WMDesktopExecWithoutFieldCodes(const char *exec)
{
	char *out = wmalloc(strlen(exec) + 1), *d = out;

	while (*exec) {
		if (*exec == '%' && exec[1]) {
			if (exec[1] == '%')
				*d++ = '%';
			exec += 2;
			continue;
		}
		*d++ = *exec++;
	}
	*d = 0;
	while (d > out && (d[-1] == ' ' || d[-1] == '\t'))
		*--d = 0;
	return out;
}

static char *desktopNames(WMKeyFile *kf)
{
	char **names = WMKeyFileList(kf, GROUP, "DesktopNames");
	char *out = NULL;
	int i;

	for (i = 0; names && names[i]; i++) {
		char *s = out ? wstrprintf("%s:%s", out, names[i]) : wstrdup(names[i]);

		wfree(out);
		out = s;
	}
	if (names)
		WMFreeStringList(names);
	return out ? out : wstrdup("");
}

static Bool seenBefore(WMArray *seen, const char *base)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(seen); i++)
		if (strcmp(WMGetFromArray(seen, i), base) == 0)
			return True;
	return False;
}

static void scanDir(WMArray *list, const char *dir, Bool x11, WMArray *seen)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	size_t sn = strlen(DESKTOP_SUFFIX);

	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		char *path, *base;
		WMKeyFile *kf;
		const char *name, *exec, *comment;
		WMDesktopSession *s;

		if (n <= sn || strcmp(e->d_name + n - sn, DESKTOP_SUFFIX) != 0 || e->d_name[0] == '.')
			continue;
		base = wstrndup(e->d_name, n - sn);
		if (seenBefore(seen, base)) {
			wfree(base);
			continue;
		}
		WMAddToArray(seen, wstrdup(base));
		path = wstrprintf("%s/%s", dir, e->d_name);
		kf = WMReadKeyFile(path);
		wfree(path);
		name = kf ? WMKeyFileLocaleString(kf, GROUP, "Name") : NULL;
		exec = kf ? WMKeyFileString(kf, GROUP, "Exec") : NULL;
		if (kf == NULL || name == NULL || exec == NULL || *exec == 0 || WMKeyFileBool(kf, GROUP, "Hidden", False) ||
		    !tryExecFound(WMKeyFileString(kf, GROUP, "TryExec"))) {
			if (kf)
				WMFreeKeyFile(kf);
			wfree(base);
			continue;
		}
		comment = WMKeyFileLocaleString(kf, GROUP, "Comment");
		s = wmalloc(sizeof(*s));
		s->id = x11 && findId(list, base) ? wstrprintf("%s%s", base, XORG_SUFFIX) : wstrdup(base);
		s->name = wstrdup(name);
		s->comment = wstrdup(comment ? comment : "");
		s->exec = WMDesktopExecWithoutFieldCodes(exec);
		s->desktopNames = desktopNames(kf);
		s->x11 = x11;
		WMAddToArray(list, s);
		WMFreeKeyFile(kf);
		wfree(base);
	}
	closedir(d);
}

static void freeString(void *s)
{
	wfree(s);
}

static void scanKind(WMArray *list, const char *sub, Bool x11)
{
	WMArray *dirs = wxdgsearchpath(WXDGData, sub);
	WMArray *seen = WMCreateArrayWithDestructor(8, freeString);
	int i;

	/* the system's folders only: the first is the user's (a login manager runs as root) */
	for (i = 1; i < (int)WMGetArrayItemCount(dirs); i++)
		scanDir(list, WMGetFromArray(dirs, i), x11, seen);
	WMFreeArray(dirs);
	WMFreeArray(seen);
}

WMArray *WMReadDesktopSessions(Bool wayland, Bool x11)
{
	WMArray *list = WMCreateArray(8);

	if (wayland)
		scanKind(list, "wayland-sessions", False);
	if (x11)
		scanKind(list, "xsessions", True);
	WMSortArray(list, byName);
	return list;
}

void WMFreeDesktopSessions(WMArray *sessions)
{
	int i;

	if (sessions == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(sessions); i++) {
		WMDesktopSession *s = WMGetFromArray(sessions, i);

		wfree(s->id);
		wfree(s->name);
		wfree(s->comment);
		wfree(s->exec);
		wfree(s->desktopNames);
		wfree(s);
	}
	WMFreeArray(sessions);
}

const WMDesktopSession *WMFindDesktopSession(WMArray *sessions, const char *id)
{
	return id && sessions ? findId(sessions, id) : NULL;
}
