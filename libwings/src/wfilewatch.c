/*
 * wfilewatch.c -- the changes of a folder as they happen
 *
 * A folder watched tells who watches it each entry added, removed or
 * changed, and when it goes itself, so that a view follows it without
 * reading it again. One inotify descriptor for the program, read between
 * the events; a folder watched by several views is watched once. Where
 * the system has no inotify nothing is watched (W_WatchFolder gives NULL)
 * and the views are read again by the person (F5).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <WINGs/WDesktop.h>	/* WMWatchFolder, WMUnwatchFolder: exported */

#ifdef W_HAVE_INOTIFY
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>
#endif

struct W_FolderWatch {
	int wd;
	char *dir;
	W_FolderChangeProc *proc;
	void *data;
};

#ifdef W_HAVE_INOTIFY

static int notifyFd = -1;
static WMHandlerID notifyHandler;
static WMArray *watches;	/* W_FolderWatch*, several for one wd when several watch a folder */

static void deliver(int wd, unsigned mask, const char *name)
{
	int i;

	/* a copy: a watcher may stop watching (or start) in its proc */
	WMArray *now = WMCreateArray(4);
	W_FolderWatch *w;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(watches, w, iter)
		if (w->wd == wd)
			WMAddToArray(now, w);
	for (i = 0; i < (int)WMGetArrayItemCount(now); i++) {
		int what;

		w = WMGetFromArray(now, i);
		if (WMFindInArray(watches, NULL, w) == WM_NOTFOUND)
			continue;	/* gone meanwhile */
		if (mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT))
			what = W_FOLDER_GONE;
		else if (mask & (IN_CREATE | IN_MOVED_TO))
			what = W_FOLDER_ADDED;
		else if (mask & (IN_DELETE | IN_MOVED_FROM))
			what = W_FOLDER_REMOVED;
		else
			what = W_FOLDER_CHANGED;
		if (what != W_FOLDER_GONE && (name == NULL || *name == 0))
			continue;
		w->proc(w->dir, what == W_FOLDER_GONE ? NULL : name, what, w->data);
	}
	WMFreeArray(now);
}

static void readEvents(int fd, int mask, void *data)
{
	/* aligned as the events are */
	union {
		struct inotify_event ev;
		char bytes[4096];
	} buf;
	ssize_t n;

	(void)mask;
	(void)data;
	while ((n = read(fd, buf.bytes, sizeof(buf.bytes))) > 0) {
		char *p = buf.bytes;

		while (p < buf.bytes + n) {
			struct inotify_event *ev = (struct inotify_event *)(void *)p;

			if (!(ev->mask & IN_Q_OVERFLOW))
				deliver(ev->wd, ev->mask, ev->len ? ev->name : NULL);
			p += sizeof(struct inotify_event) + ev->len;
		}
	}
}

W_FolderWatch *W_WatchFolder(const char *dir, W_FolderChangeProc *proc, void *data)
{
	W_FolderWatch *w;
	int wd;

	if (dir == NULL || proc == NULL)
		return NULL;
	if (notifyFd < 0) {
		notifyFd = inotify_init();
		if (notifyFd < 0)
			return NULL;
		fcntl(notifyFd, F_SETFL, fcntl(notifyFd, F_GETFL) | O_NONBLOCK);
		fcntl(notifyFd, F_SETFD, FD_CLOEXEC);
		notifyHandler = WMAddInputHandler(notifyFd, WIReadMask, readEvents, NULL);
		watches = WMCreateArray(8);
	}
	/* the same folder: the same wd, which inotify gives again */
	wd = inotify_add_watch(notifyFd, dir,
			       IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_CLOSE_WRITE |
				       IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
	if (wd < 0)
		return NULL;
	w = wmalloc(sizeof(W_FolderWatch));
	w->wd = wd;
	w->dir = wstrdup(dir);
	w->proc = proc;
	w->data = data;
	WMAddToArray(watches, w);
	return w;
}

void W_UnwatchFolder(W_FolderWatch *w)
{
	W_FolderWatch *other;
	WMArrayIterator iter;
	Bool shared = False;

	if (w == NULL || watches == NULL)
		return;
	WMRemoveFromArray(watches, w);
	WM_ITERATE_ARRAY(watches, other, iter)
		if (other->wd == w->wd)
			shared = True;
	/* the last one of the folder: inotify stops watching it */
	if (!shared)
		inotify_rm_watch(notifyFd, w->wd);
	wfree(w->dir);
	wfree(w);
	if (WMGetArrayItemCount(watches) == 0) {
		WMDeleteInputHandler(notifyHandler);
		notifyHandler = NULL;
		close(notifyFd);
		notifyFd = -1;
		WMFreeArray(watches);
		watches = NULL;
	}
}

/* what came already read and given out: for the tests, which wait for no event loop */
void W_ReadFolderChanges(void)
{
	if (notifyFd >= 0)
		readEvents(notifyFd, 0, NULL);
}

#else

W_FolderWatch *W_WatchFolder(const char *dir, W_FolderChangeProc *proc, void *data)
{
	(void)dir;
	(void)proc;
	(void)data;
	return NULL;
}

void W_UnwatchFolder(W_FolderWatch *w)
{
	(void)w;
}

void W_ReadFolderChanges(void)
{
}

#endif

W_FolderWatch *WMWatchFolder(const char *dir, void (*proc)(const char *dir, const char *name, int what, void *data),
			     void *data)
{
	return W_WatchFolder(dir, proc, data);
}

void WMUnwatchFolder(W_FolderWatch *watch)
{
	W_UnwatchFolder(watch);
}
