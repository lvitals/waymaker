/*
 * reopen.c -- the dockapps whose program was replaced, opened again
 *
 * A dockapp installed again while it is in the Dock (make install, a
 * package) goes on as it was; here it is ended and started anew, the rest
 * of the session untouched. Nothing is looked at again and again: the
 * folder of its program tells when a file is put there (inotify), and the
 * old process when it has ended (a pidfd), what it held being free for the
 * new one by then. One with a window open (waycalendar's month, a password
 * being typed) is left until it closes it. waymaker --reload looks at them
 * all too.
 *
 * Only a dockapp whose tile starts that very file: one run from elsewhere,
 * or by an interpreter, is not the one that would be started in its place.
 * Where there is no /proc (the BSDs) nothing is done.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifdef __linux__
#define _GNU_SOURCE	/* syscall */
#endif
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/log.h>

#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

/* a dockapp running: its program as it was when it came */
struct program {
	struct wl_list link;	/* re.programs */
	struct icon *icon;
	struct tile *tile;
	pid_t pid;
	char path[PATH_MAX];
	dev_t dev;
	ino_t ino;
	int watch;	/* of its folder */
	bool writing;	/* the file at path is being written: not yet to be run */
};

/* one ended to be opened again, its process not gone yet */
struct ending {
	struct wl_list link;	/* re.endings */
	struct tile *tile;
	struct wl_event_source *source;
	int fd;
};

static struct {
	struct wm_server *server;
	struct wl_list programs, endings;
	int inotify;
	struct wl_event_source *idle;
	bool waiting;	/* one to be opened again has a window open */
} re = { .inotify = -1 };

/* the file at path is another one than p runs, and can be run */
static bool replaced(struct program *p)
{
	struct stat st;

	return !p->writing && stat(p->path, &st) == 0 && st.st_size > 0 && S_ISREG(st.st_mode) && (st.st_dev != p->dev || st.st_ino != p->ino) &&
		access(p->path, X_OK) == 0;
}

/* the tile starts the program at path: the first word of its command, found as it would be */
static bool starts(struct tile *t, const char *path)
{
	char word[PATH_MAX], real[PATH_MAX], own[PATH_MAX], *found;
	const char *command = dock_tile_command(t);
	size_t n;
	bool same;

	if (command == NULL)
		return false;
	if (*command == '\'' || *command == '"') {
		const char *end = strchr(command + 1, *command);

		n = end ? (size_t)(end - command - 1) : 0;
		command++;
	} else {
		n = strcspn(command, " \t");
	}
	if (n == 0 || n >= sizeof(word))
		return false;
	memcpy(word, command, n);
	word[n] = 0;
	found = strchr(word, '/') ? strdup(word) : find_in_path(word);
	same = found && realpath(found, real) && realpath(path, own) && strcmp(real, own) == 0;
	free(found);
	return same;
}

static void ending_free(struct ending *e)
{
	wl_list_remove(&e->link);
	wl_event_source_remove(e->source);
	close(e->fd);
	free(e);
}

/* the old process is gone: the new one in its place */
static int ended(int fd, uint32_t mask, void *data)
{
	struct ending *e = data;
	struct tile *tile = e->tile;

	(void)fd;
	(void)mask;
	ending_free(e);
	dock_tile_reopen(tile);
	return 0;
}

static void reopen(struct program *p)
{
	struct tile *tile = p->tile;
	struct icon *icon = p->icon;
	struct ending *e = NULL;
	int fd = -1;

	wlr_log(WLR_INFO, "dock: %s was replaced: opened again", p->path);
#ifdef SYS_pidfd_open
	fd = (int)syscall(SYS_pidfd_open, p->pid, 0);
#endif
	if (fd >= 0 && (e = calloc(1, sizeof(*e))) != NULL) {
		e->fd = fd;
		e->tile = tile;
		e->source = wl_event_loop_add_fd(wl_display_get_event_loop(re.server->display), fd, WL_EVENT_READABLE, ended, e);
		if (e->source == NULL) {
			free(e);
			e = NULL;
		}
	}
	if (e) {
		wl_list_insert(&re.endings, &e->link);
	} else if (fd >= 0) {
		close(fd);
	}
	iconmgr_close(icon);	/* p is forgotten by it */
	if (e == NULL)
		dock_tile_reopen(tile);	/* an older kernel: not waited for */
}

static void look(void *data)
{
	struct program *p;
	bool again;

	(void)data;
	re.idle = NULL;
	re.waiting = false;
	do {
		again = false;
		wl_list_for_each(p, &re.programs, link) {
			if (!replaced(p) || !starts(p->tile, p->path))
				continue;
			if (dock_tile_busy(p->tile)) {
				re.waiting = true;
				continue;
			}
			reopen(p);
			again = true;	/* the list changed */
			break;
		}
	} while (again);
}

/* looked at once, after what is going on now */
void reopen_look(void)
{
	if (re.server && re.idle == NULL && !wl_list_empty(&re.programs))
		re.idle = wl_event_loop_add_idle(wl_display_get_event_loop(re.server->display), look, NULL);
}

/* the windows changed: one that waited for its own to close */
void reopen_windows_changed(void)
{
	if (re.waiting)
		reopen_look();
}

static int told(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event)))), *at;
	const struct inotify_event *e;
	struct program *p;
	bool mine = false;
	ssize_t n;

	(void)mask;
	(void)data;
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		for (at = buf; at < buf + n; at += sizeof(*e) + e->len) {
			e = (const struct inotify_event *)at;
			wl_list_for_each(p, &re.programs, link) {
				const char *name = strrchr(p->path, '/');

				if (e->mask & IN_Q_OVERFLOW)
					p->writing = false;
				else if (e->wd == p->watch && e->len && name && strcmp(name + 1, e->name) == 0)
					p->writing = e->mask & IN_MODIFY ? true : e->mask & IN_ATTRIB ? p->writing : false;
				else
					continue;
				mine = true;
			}
		}
	if (mine)
		reopen_look();
	return 0;
}

/* a dockapp came to its tile */
void reopen_watch(struct icon *icon, struct tile *tile, pid_t pid)
{
	struct program *p;
	char exe[64], *end;
	static const char gone[] = " (deleted)";
	struct stat st;
	ssize_t n;

	if (re.server == NULL || tile == NULL || pid <= 0 || (p = calloc(1, sizeof(*p))) == NULL)
		return;
	snprintf(exe, sizeof(exe), "/proc/%ld/exe", (long)pid);
	n = readlink(exe, p->path, sizeof(p->path) - 1);
	if (n <= 0 || stat(exe, &st) != 0) {
		free(p);
		return;
	}
	p->path[n] = 0;
	/* replaced already, between its start and now */
	end = p->path + n - (n > (ssize_t)strlen(gone) ? (ssize_t)strlen(gone) : 0);
	if (strcmp(end, gone) == 0 && access(p->path, F_OK) != 0)
		*end = 0;
	p->icon = icon;
	p->tile = tile;
	p->pid = pid;
	p->dev = st.st_dev;
	p->ino = st.st_ino;
	wl_list_insert(&re.programs, &p->link);
	if (re.inotify >= 0 && (end = strrchr(p->path, '/')) != NULL && end > p->path) {
		*end = 0;
		/* the same folder again: the same watch */
		p->watch = inotify_add_watch(re.inotify, p->path, IN_MOVED_TO | IN_CREATE | IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB |
					     IN_ONLYDIR);
		*end = '/';
	}
	if (replaced(p))
		reopen_look();
}

/* it left its tile */
void reopen_forget(struct icon *icon)
{
	struct program *p, *next;

	if (re.server == NULL)
		return;
	wl_list_for_each_safe(p, next, &re.programs, link)
		if (p->icon == icon) {
			wl_list_remove(&p->link);
			free(p);
		}
}

/* the tile goes */
void reopen_forget_tile(struct tile *tile)
{
	struct program *p, *next;
	struct ending *e, *nextEnding;

	if (re.server == NULL)
		return;
	wl_list_for_each_safe(p, next, &re.programs, link)
		if (p->tile == tile) {
			wl_list_remove(&p->link);
			free(p);
		}
	wl_list_for_each_safe(e, nextEnding, &re.endings, link)
		if (e->tile == tile)
			ending_free(e);
}

void reopen_init(struct wm_server *server)
{
	wl_list_init(&re.programs);
	wl_list_init(&re.endings);
	re.server = server;
	re.inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (re.inotify >= 0)
		wl_event_loop_add_fd(wl_display_get_event_loop(server->display), re.inotify, WL_EVENT_READABLE, told, NULL);
	else
		wlr_log(WLR_INFO, "reopen: no inotify (%s): only waymaker --reload looks", strerror(errno));
}

#else

void reopen_init(struct wm_server *server) { (void)server; }
void reopen_look(void) { }
void reopen_windows_changed(void) { }
void reopen_watch(struct icon *icon, struct tile *tile, pid_t pid) { (void)icon; (void)tile; (void)pid; }
void reopen_forget(struct icon *icon) { (void)icon; }
void reopen_forget_tile(struct tile *tile) { (void)tile; }

#endif
