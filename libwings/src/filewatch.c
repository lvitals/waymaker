/*
 * filewatch.c -- files followed by their names
 *
 * A file is followed through its folder (wfilewatch.c), so that one
 * written anew and renamed into place, removed or not made yet is followed
 * too. While its folder is not there the nearest one above is watched, for
 * it to be made; a link is followed to the file it leads to as well. Where
 * folders cannot be watched (no inotify, or no more of it) the files' times
 * are looked at.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* realpath */
#include "WINGsP.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SETTLE_MS 50	/* a program that saves writes several files, or one in steps */
#define LOOK_MS 2000	/* only where folders cannot be watched */

typedef struct {
	struct W_FilesWatch *owner;
	char *path;
	W_FolderWatch *folder;	/* the file's, or the nearest there is */
	char *awaited;	/* what is looked for in it: the file, or the next folder on the way */
	Bool isTarget;	/* where a link among them leads */
} Followed;

struct W_FilesWatch {
	WMArray *files;	/* Followed* */
	void (*changed)(void *data);
	void *data;
	WMHandlerID settle, look;
	long long stamp;	/* of all the files, where they are looked at */
};

static W_FolderChangeProc folderChanged;

/* the nearest folder there is on the way to the file watched; False: none can be */
static Bool follow(Followed *f)
{
	W_FolderWatch *before = f->folder;	/* let go last: the folder is often the same */
	int tries;

	/* again when the next folder came between the look at it and the watch */
	for (tries = 0; tries < 3; tries++) {
		char *dir = wstrdup(f->path), *slash, *next;
		Bool more;

		if (tries > 0)
			W_UnwatchFolder(f->folder);
		f->folder = NULL;
		while (f->folder == NULL && (slash = strrchr(dir, '/')) != NULL) {
			wfree(f->awaited);
			f->awaited = wstrdup(slash + 1);
			*slash = 0;
			f->folder = W_WatchFolder(*dir ? dir : "/", folderChanged, f);
		}
		next = wstrprintf("%s/%s", dir, f->awaited ? f->awaited : "");
		more = f->folder && strcmp(next, f->path) != 0 && access(next, R_OK | X_OK) == 0;
		wfree(next);
		wfree(dir);
		if (!more)
			break;
	}
	W_UnwatchFolder(before);
	return f->folder != NULL;
}

static Bool add(W_FilesWatch *w, const char *path, Bool isTarget)
{
	Followed *f = wmalloc(sizeof(*f));

	f->owner = w;
	f->path = wstrdup(path);
	f->isTarget = isTarget;
	WMAddToArray(w->files, f);
	return follow(f);
}

/* the files the links lead to now, for those they led to before */
static Bool followTargets(W_FilesWatch *w)
{
	Bool all = True;
	int i, n;

	for (i = (int)WMGetArrayItemCount(w->files) - 1; i >= 0; i--)
		if (((Followed *)WMGetFromArray(w->files, i))->isTarget)
			WMDeleteFromArray(w->files, i);
	n = (int)WMGetArrayItemCount(w->files);
	for (i = 0; i < n; i++) {
		const char *path = ((Followed *)WMGetFromArray(w->files, i))->path;
		struct stat st;
		char *target;

		if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode) && (target = realpath(path, NULL)) != NULL) {
			all = add(w, target, True) && all;
			free(target);
		}
	}
	return all;
}

static void settled(void *data)
{
	W_FilesWatch *w = data;

	w->settle = NULL;
	followTargets(w);
	w->changed(w->data);	/* it may stop the watch */
}

static void folderChanged(const char *dir, const char *name, int what, void *data)
{
	Followed *f = data;
	W_FilesWatch *w = f->owner;

	(void)dir;
	if (name && strcmp(name, f->awaited) != 0)
		return;
	/* the folder went, or the next one on the way came */
	if (name == NULL || strcmp(strrchr(f->path, '/') + 1, name) != 0 || what == W_FOLDER_ADDED)
		follow(f);
	if (w->settle == NULL)
		w->settle = WMAddTimerHandler(SETTLE_MS, settled, w);
}

/* a number that changes when a file does */
static long long stampOf(W_FilesWatch *w)
{
	unsigned long long all = 0;
	Followed *f;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(w->files, f, iter) {
		struct stat st;
		unsigned long long one = 0;

		if (stat(f->path, &st) == 0)
			one = (unsigned long long)st.st_mtim.tv_sec * 1000000000ULL + (unsigned long long)st.st_mtim.tv_nsec;
		all = all * 31 + one;
	}
	return (long long)all;
}

static void look(void *data)
{
	W_FilesWatch *w = data;
	long long now = stampOf(w);

	if (now == w->stamp)
		return;
	w->stamp = now;
	w->changed(w->data);
}

static void freeFollowed(void *data)
{
	Followed *f = data;

	W_UnwatchFolder(f->folder);
	wfree(f->awaited);
	wfree(f->path);
	wfree(f);
}

W_FilesWatch *W_WatchFiles(WMArray *paths, void (*changed)(void *data), void *data)
{
	W_FilesWatch *w = wmalloc(sizeof(*w));
	const char *path;
	WMArrayIterator iter;
	Bool all = True;

	w->files = WMCreateArrayWithDestructor(4, freeFollowed);
	w->changed = changed;
	w->data = data;
	WM_ITERATE_ARRAY(paths, path, iter) {
		char here[PATH_MAX], *whole = NULL;

		if (*path != '/' && getcwd(here, sizeof(here)))
			whole = wstrprintf("%s/%s", here, path);
		all = add(w, whole ? whole : path, False) && all;
		wfree(whole);
	}
	all = followTargets(w) && all;
	if (!all) {
		w->stamp = stampOf(w);
		w->look = WMAddPersistentTimerHandler(LOOK_MS, look, w);
	}
	return w;
}

void W_UnwatchFiles(W_FilesWatch *w)
{
	if (w == NULL)
		return;
	if (w->settle)
		WMDeleteTimerHandler(w->settle);
	if (w->look)
		WMDeleteTimerHandler(w->look);
	WMFreeArray(w->files);
	wfree(w);
}
