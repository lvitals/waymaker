/*
 * findfile.c -- path expansion, file search and directory helpers
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

const char *wgethomedir(void)
{
	static char *home = NULL;
	const char *env;
	struct passwd *user;

	if (home)
		return home;
	env = getenv("HOME");
	if (env && *env) {
		home = wstrdup(env);
		return home;
	}
	user = getpwuid(getuid());
	if (user && user->pw_dir)
		home = wstrdup(user->pw_dir);
	else
		home = wstrdup("/");
	return home;
}

static char *userHome(const char *name)
{
	struct passwd *pw = getpwnam(name);

	if (pw == NULL || pw->pw_dir == NULL)
		return NULL;
	return wstrdup(pw->pw_dir);
}

char *wexpandpath(const char *path)
{
	char *out = NULL;
	const char *p = path;

	if (path == NULL)
		return NULL;

	if (*p == '~') {
		const char *end = p + 1;

		while (*end && *end != '/')
			end++;
		if (end == p + 1) {
			out = wstrdup(wgethomedir());
		} else {
			char *name = wstrndup(p + 1, (size_t)(end - p - 1));

			out = userHome(name);
			if (out == NULL) {
				wfree(name);
				return wstrdup(path);
			}
			wfree(name);
		}
		p = end;
	}

	while (*p) {
		if (*p == '$') {
			const char *start = p + 1, *end;
			char *name, *value;

			if (*start == '(' || *start == '{') {
				char close = (*start == '(') ? ')' : '}';

				end = strchr(start + 1, close);
				if (end == NULL) {
					out = wstrappend(out, p);
					break;
				}
				name = wstrndup(start + 1, (size_t)(end - start - 1));
				p = end + 1;
			} else {
				end = start;
				while (*end && (isalnum((unsigned char)*end) || *end == '_'))
					end++;
				if (end == start) {
					out = wstrappend(out, "$");
					p++;
					continue;
				}
				name = wstrndup(start, (size_t)(end - start));
				p = end;
			}
			value = getenv(name);
			if (value)
				out = wstrappend(out, value);
			wfree(name);
		} else {
			char buf[2];

			buf[0] = *p++;
			buf[1] = 0;
			out = wstrappend(out, buf);
		}
	}
	return out ? out : wstrdup("");
}

static Bool isReadable(const char *path)
{
	return access(path, F_OK) == 0;
}

char *wfindfile(const char *paths, const char *file)
{
	char *expanded, *fullpath;
	const char *p;

	if (file == NULL)
		return NULL;

	if (*file == '/' || *file == '~' || *file == '$' || paths == NULL || *paths == 0) {
		expanded = wexpandpath(file);
		if (isReadable(expanded))
			return expanded;
		wfree(expanded);
		return NULL;
	}

	p = paths;
	while (*p) {
		const char *end = strchr(p, ':');
		char *dir;
		size_t len = end ? (size_t)(end - p) : strlen(p);

		if (len > 0) {
			char *tmp;

			dir = wstrndup(p, len);
			tmp = wexpandpath(dir);
			wfree(dir);
			fullpath = wstrprintf("%s/%s", tmp, file);
			wfree(tmp);
			if (isReadable(fullpath))
				return fullpath;
			wfree(fullpath);
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
	return NULL;
}

char *wfindfileinlist(char *const *path_list, const char *file)
{
	int i;

	if (file == NULL)
		return NULL;
	if (*file == '/' || *file == '~' || path_list == NULL)
		return wfindfile(NULL, file);
	for (i = 0; path_list[i] != NULL; i++) {
		char *found = wfindfile(path_list[i], file);

		if (found)
			return found;
	}
	return NULL;
}

char *wfindfileinarray(void *array, const char *file)
{
	WMPropList *paths = array;
	int i;

	if (file == NULL)
		return NULL;
	if (*file == '/' || *file == '~' || paths == NULL || !WMIsPLArray(paths))
		return wfindfile(NULL, file);
	for (i = 0; i < WMGetPropListItemCount(paths); i++) {
		WMPropList *item = WMGetFromPLArray(paths, i);
		char *found;

		if (!WMIsPLString(item))
			continue;
		found = wfindfile(WMGetFromPLString(item), file);
		if (found)
			return found;
	}
	return NULL;
}

static char *configSubdir = NULL;
static char *userConfigPath = NULL;
static char *userDataPath = NULL;
static char *systemConfigPath = NULL;

static const char *subdir(void)
{
	return configSubdir ? configSubdir : "waymaker";
}

void wsetconfigsubdir(const char *name)
{
	wfree(configSubdir);
	configSubdir = (name && *name) ? wstrdup(name) : NULL;
	wfree(userConfigPath);
	wfree(userDataPath);
	wfree(systemConfigPath);
	userConfigPath = userDataPath = systemConfigPath = NULL;
}

/* An XDG variable is only valid when it holds an absolute path. */
static const char *xdgVariable(const char *name)
{
	const char *value = getenv(name);

	if (value && value[0] == '/')
		return value;
	return NULL;
}

char *wxdguserdir(WXDGKind kind, const char *sub)
{
	WMArray *dirs = wxdgsearchpath(kind, sub);
	char *dir = wstrdup(WMGetFromArray(dirs, 0));

	WMFreeArray(dirs);
	return dir;
}

char *wxdgfindfile(WXDGKind kind, const char *rel)
{
	WMArray *dirs = wxdgsearchpath(kind, rel);
	char *found = NULL, *path;
	int i;

	for (i = 0; found == NULL && i < (int)WMGetArrayItemCount(dirs); i++) {
		path = WMGetFromArray(dirs, i);
		if (access(path, R_OK) == 0)
			found = wstrdup(path);
	}
	WMFreeArray(dirs);
	return found;
}

char *wfileuri(const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	const unsigned char *p;
	char *out = wmalloc(strlen("file://") + 3 * strlen(path) + 1), *o = out;

	o += sprintf(o, "file://");
	for (p = (const unsigned char *)path; *p; p++) {
		if (isalnum(*p) || strchr("/-_.~", *p)) {
			*o++ = (char)*p;
		} else {
			*o++ = '%';
			*o++ = hex[*p >> 4];
			*o++ = hex[*p & 15];
		}
	}
	*o = 0;
	return out;
}

char *wpathfromfileuri(const char *uri)
{
	const char *s;
	char *out, *o;

	if (strncmp(uri, "file://", 7) != 0)
		return NULL;
	/* file:///path, or file://host/path: the host is this computer */
	s = strchr(uri + 7, '/');
	if (s == NULL)
		s = "/";
	out = o = wmalloc(strlen(s) + 1);
	for (; *s; s++) {
		if (s[0] == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
			char hex[3] = { s[1], s[2], 0 };

			*o++ = (char)strtol(hex, NULL, 16);
			s += 2;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
	return out;
}

WMArray *wxdgsearchpath(WXDGKind kind, const char *sub)
{
	static const char *const homes[] = { "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME" };
	static const char *const defaults[] = { ".local/share", ".config", ".local/state", ".cache" };
	WMArray *list = WMCreateArrayWithDestructor(8, wfree);
	const char *home = xdgVariable(homes[kind]);
	const char *dirs = getenv(kind == WXDGData ? "XDG_DATA_DIRS" : "XDG_CONFIG_DIRS");
	const char *tail = sub && *sub ? sub : "", *sep = sub && *sub ? "/" : "";
	const char *p;

	if (home)
		WMAddToArray(list, wstrprintf("%s%s%s", home, sep, tail));
	else
		WMAddToArray(list, wstrprintf("%s/%s%s%s", wgethomedir(), defaults[kind], sep, tail));
	if (kind == WXDGState || kind == WXDGCache)
		return list;	/* the user's only */
	if (dirs == NULL || *dirs == 0)
		dirs = kind == WXDGData ? "/usr/local/share:/usr/share" : "/etc/xdg";
	for (p = dirs; *p; p += *p == ':') {
		size_t n = strcspn(p, ":");

		if (n > 0 && p[0] == '/') {
			char *dir = wstrndup(p, n);

			WMAddToArray(list, wstrprintf("%s%s%s", dir, sep, tail));
			wfree(dir);
		}
		p += n;
	}
	return list;
}

const char *wuserconfigpath(void)
{
	if (userConfigPath == NULL) {
		const char *base = xdgVariable("XDG_CONFIG_HOME");

		if (base)
			userConfigPath = wstrprintf("%s/%s", base, subdir());
		else
			userConfigPath = wstrprintf("%s/.config/%s", wgethomedir(), subdir());
	}
	return userConfigPath;
}

const char *wuserdatapath(void)
{
	if (userDataPath == NULL) {
		const char *base = xdgVariable("XDG_DATA_HOME");

		if (base)
			userDataPath = wstrprintf("%s/%s", base, subdir());
		else
			userDataPath = wstrprintf("%s/.local/share/%s", wgethomedir(), subdir());
	}
	return userDataPath;
}

const char *wsystemconfigpath(void)
{
	if (systemConfigPath == NULL) {
		const char *dirs = xdgVariable("XDG_CONFIG_DIRS");

		if (dirs) {
			size_t len = strcspn(dirs, ":");
			char *first = wstrndup(dirs, len);

			systemConfigPath = wstrprintf("%s/%s", first, subdir());
			wfree(first);
		} else {
			systemConfigPath = wstrprintf("/etc/xdg/%s", subdir());
		}
	}
	return systemConfigPath;
}

char *wdefaultspathfordomain(const char *domain)
{
	return wstrprintf("%s/%s", wuserconfigpath(), domain);
}

char *wglobaldefaultspathfordomain(const char *domain)
{
	return wstrprintf("%s/%s", wsystemconfigpath(), domain);
}

void wcloseinherited(int keep)
{
	DIR *d = opendir("/proc/self/fd");
	struct dirent *e;
	long most = sysconf(_SC_OPEN_MAX);
	int fd, fds[256], n;

	if (d == NULL) {
		for (fd = 3; fd < (most > 0 && most < 65536 ? most : 65536); fd++)
			if (fd != keep)
				close(fd);
		return;
	}
	/* a part at a time: closed, the folder read again from its beginning */
	do {
		rewinddir(d);
		for (n = 0; n < 256 && (e = readdir(d)) != NULL;) {
			fd = atoi(e->d_name);
			if (fd > 2 && fd != keep && fd != dirfd(d))
				fds[n++] = fd;
		}
		for (fd = 0; fd < n; fd++)
			close(fds[fd]);
	} while (n == 256);
	closedir(d);
}

Bool wmkdirhier(const char *path)
{
	char *buf;
	size_t i, len;
	struct stat st;

	if (stat(path, &st) == 0)
		return S_ISDIR(st.st_mode) ? True : False;

	buf = wstrdup(path);
	len = strlen(buf);
	for (i = 1; i <= len; i++) {
		if (buf[i] == '/' || buf[i] == 0) {
			char saved = buf[i];

			buf[i] = 0;
			if (stat(buf, &st) != 0) {
				if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
					wsyserror("could not create directory %s", buf);
					wfree(buf);
					return False;
				}
			} else if (!S_ISDIR(st.st_mode)) {
				wwarning("%s is not a directory", buf);
				wfree(buf);
				return False;
			}
			buf[i] = saved;
		}
	}
	wfree(buf);
	return True;
}

static Bool removeTree(const char *path)
{
	struct stat st;
	DIR *dir;
	struct dirent *ent;
	Bool ok = True;

	if (lstat(path, &st) != 0)
		return False;
	if (!S_ISDIR(st.st_mode))
		return unlink(path) == 0;

	dir = opendir(path);
	if (dir == NULL)
		return False;
	while ((ent = readdir(dir)) != NULL) {
		char *child;

		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		child = wstrprintf("%s/%s", path, ent->d_name);
		if (!removeTree(child))
			ok = False;
		wfree(child);
	}
	closedir(dir);
	if (rmdir(path) != 0)
		ok = False;
	return ok;
}

Bool wrmdirhier(const char *path)
{
	const char *roots[2];
	int i;

	/* refuse to delete anything outside of the user's config or data tree */
	roots[0] = wuserconfigpath();
	roots[1] = wuserdatapath();
	if (strstr(path, "/../") == NULL) {
		for (i = 0; i < 2; i++) {
			size_t len = strlen(roots[i]);

			if (strncmp(path, roots[i], len) == 0 && (path[len] == '/' || path[len] == 0))
				return removeTree(path);
		}
	}
	wwarning("refusing to remove %s: outside of %s and %s", path, roots[0], roots[1]);
	return False;
}

void wusleep(unsigned int usec)
{
	struct timespec ts, rem;

	ts.tv_sec = usec / 1000000;
	ts.tv_nsec = (long)(usec % 1000000) * 1000;
	while (nanosleep(&ts, &rem) != 0 && errno == EINTR)
		ts = rem;
}

long wgetmilliseconds(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
