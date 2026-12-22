/*
 * iconwatch.c -- icons installed, replaced or removed, seen as they change
 *
 * One inotify descriptor over the folders of the icons shown (the chosen
 * theme, those it inherits from, hicolor). A program on Wayland redraws by
 * itself (screen.c); a compositor, which has an event loop of its own, polls
 * WMWatchIconFolders' descriptor and calls WMReadIconChanges. Many files
 * change together (an installation): what they changed is drawn once, when
 * they have stopped. Where the system has no inotify nothing is watched.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#ifdef W_HAVE_INOTIFY
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>

static int iconFd = -1;

static void watchFolders(void)
{
	WMArray *dirs = WMListIconFolders();
	WMArrayIterator iter;
	char *dir;

	/* one watched already is watched once */
	WM_ITERATE_ARRAY(dirs, dir, iter)
		inotify_add_watch(iconFd, dir, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
					       IN_ONLYDIR);
	WMFreeArray(dirs);
}

int WMWatchIconFolders(void)
{
	if (iconFd < 0) {
		iconFd = inotify_init();
		if (iconFd < 0)
			return -1;
		fcntl(iconFd, F_SETFL, fcntl(iconFd, F_GETFL) | O_NONBLOCK);
		fcntl(iconFd, F_SETFD, FD_CLOEXEC);
	}
	watchFolders();
	return iconFd;
}

Bool WMReadIconChanges(void)
{
	union {
		struct inotify_event ev;
		char bytes[4096];
	} buf;
	Bool changed = False;
	ssize_t n;

	while (iconFd >= 0 && (n = read(iconFd, buf.bytes, sizeof(buf.bytes))) > 0) {
		char *p = buf.bytes;

		while (p < buf.bytes + n) {
			struct inotify_event *ev = (struct inotify_event *)(void *)p;

			/* a watch that ended says nothing about the files */
			if (!(ev->mask & IN_IGNORED))
				changed = True;
			p += sizeof(struct inotify_event) + ev->len;
		}
	}
	return changed;
}

#else

int WMWatchIconFolders(void)
{
	return -1;
}

Bool WMReadIconChanges(void)
{
	return False;
}

#endif
