/*
 * wfileops.c -- what the file panel does to files: copy, move, delete,
 * move to the Trash, a free name for a copy
 *
 * Copies keep the permissions and the times of what is copied, symbolic
 * links stay links (not what they point to); a folder is copied with all
 * that is in it. A move is a rename, or on another file system a copy
 * then the first removed. Each returns NULL when done, else why not (the
 * error of the system, or a text of its own already translated).
 *
 * The Trash is the freedesktop.org one, so that every file manager shows
 * what was moved there and puts it back: the item is renamed into
 * TRASH/files, and TRASH/info/NAME.trashinfo says where it was and when.
 * TRASH is the home's ($XDG_DATA_HOME/Trash) for what is on the file
 * system of the home, else one at the top of the file system of the item
 * ($top/.Trash/$uid when the administrator made $top/.Trash, sticky, not a
 * link; else $top/.Trash-$uid). The .trashinfo is made first, exclusively:
 * the name taken in the Trash is then this program's.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* realpath() and S_ISVTX are of the X/Open part of POSIX */
#define _XOPEN_SOURCE 700
#include "WINGsP.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEPTH 256

static const char *sysError(void)
{
	return strerror(errno);
}

static Bool exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

static char *join(const char *dir, const char *name)
{
	return wstrprintf("%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
}

/* --- delete ------------------------------------------------------------- */

static const char *deleteTree(const char *path, int depth)
{
	struct stat st;
	const char *why = NULL;

	if (lstat(path, &st) != 0)
		return sysError();
	if (!S_ISDIR(st.st_mode))
		return unlink(path) == 0 ? NULL : sysError();
	if (depth > MAX_DEPTH)
		return _("The folders go too deep");
	{
		DIR *dir = opendir(path);
		struct dirent *ent;

		if (dir == NULL)
			return sysError();
		while (why == NULL && (ent = readdir(dir)) != NULL) {
			char *child;

			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
				continue;
			child = join(path, ent->d_name);
			why = deleteTree(child, depth + 1);
			wfree(child);
		}
		closedir(dir);
	}
	if (why == NULL && rmdir(path) != 0)
		why = sysError();
	return why;
}

const char *W_FileDelete(const char *path)
{
	return deleteTree(path, 0);
}

/* --- copy --------------------------------------------------------------- */

static void keepTimes(const char *path, const struct stat *st)
{
	struct timespec times[2];

	times[0] = st->st_atim;
	times[1] = st->st_mtim;
	utimensat(AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW);
}

static const char *copyRegular(const char *from, const char *to, const struct stat *st)
{
	char buf[65536];
	const char *why = NULL;
	int in, out;

	if ((in = open(from, O_RDONLY)) < 0)
		return sysError();
	if ((out = open(to, O_WRONLY | O_CREAT | O_EXCL, st->st_mode & 07777)) < 0) {
		why = sysError();
		close(in);
		return why;
	}
	for (;;) {
		ssize_t n = read(in, buf, sizeof(buf)), done = 0;

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			why = sysError();
		if (n <= 0)
			break;
		while (done < n && why == NULL) {
			ssize_t w = write(out, buf + done, (size_t)(n - done));

			if (w < 0 && errno != EINTR)
				why = sysError();
			else if (w > 0)
				done += w;
		}
		if (why)
			break;
	}
	close(in);
	if (close(out) != 0 && why == NULL)
		why = sysError();
	if (why)
		unlink(to);
	else
		keepTimes(to, st);
	return why;
}

static const char *copyTree(const char *from, const char *to, int depth)
{
	struct stat st;
	const char *why = NULL;

	if (depth > MAX_DEPTH)
		return _("The folders go too deep");
	if (lstat(from, &st) != 0)
		return sysError();
	if (S_ISLNK(st.st_mode)) {
		char target[4096];
		ssize_t n = readlink(from, target, sizeof(target) - 1);

		if (n < 0)
			return sysError();
		target[n] = 0;
		return symlink(target, to) == 0 ? NULL : sysError();
	}
	if (S_ISREG(st.st_mode))
		return copyRegular(from, to, &st);
	if (!S_ISDIR(st.st_mode))
		return _("Only files, folders and links can be copied");
	/* writable while it is filled, its own permissions at the end */
	if (mkdir(to, (st.st_mode & 07777) | 0700) != 0)
		return sysError();
	{
		DIR *dir = opendir(from);
		struct dirent *ent;

		if (dir == NULL)
			return sysError();
		while (why == NULL && (ent = readdir(dir)) != NULL) {
			char *a, *b;

			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
				continue;
			a = join(from, ent->d_name);
			b = join(to, ent->d_name);
			why = copyTree(a, b, depth + 1);
			wfree(a);
			wfree(b);
		}
		closedir(dir);
	}
	chmod(to, st.st_mode & 07777);
	keepTimes(to, &st);
	return why;
}

/* inside: path is folder or something in it */
Bool W_FileIsInside(const char *path, const char *folder)
{
	char *a = realpath(path, NULL), *b = realpath(folder, NULL);
	Bool in = False;

	if (a && b) {
		size_t n = strlen(b);

		in = strncmp(a, b, n) == 0 && (a[n] == '/' || a[n] == 0 || strcmp(b, "/") == 0);
	}
	free(a);
	free(b);
	return in;
}

const char *W_FileCopy(const char *from, const char *to)
{
	const char *why;
	struct stat st;

	if (exists(to))
		return _("An item with that name already exists");
	if (lstat(from, &st) == 0 && S_ISDIR(st.st_mode)) {
		/* the copy would be inside what is copied, again and again */
		char *parent = wstrdup(to), *slash = strrchr(parent, '/');

		if (slash && slash != parent)
			*slash = 0;
		else if (slash)
			slash[1] = 0;
		if (W_FileIsInside(parent, from)) {
			wfree(parent);
			return _("A folder cannot be copied into itself");
		}
		wfree(parent);
	}
	why = copyTree(from, to, 0);
	if (why && exists(to))
		deleteTree(to, 0);	/* made here and not whole: none of it kept */
	return why;
}

const char *W_FileMove(const char *from, const char *to)
{
	const char *why;
	struct stat st;

	if (strcmp(from, to) == 0)
		return NULL;
	if (exists(to))
		return _("An item with that name already exists");
	if (lstat(from, &st) == 0 && S_ISDIR(st.st_mode)) {
		char *parent = wstrdup(to), *slash = strrchr(parent, '/');

		if (slash && slash != parent)
			*slash = 0;
		else if (slash)
			slash[1] = 0;
		if (W_FileIsInside(parent, from)) {
			wfree(parent);
			return _("A folder cannot be moved into itself");
		}
		wfree(parent);
	}
	if (rename(from, to) == 0)
		return NULL;
	if (errno != EXDEV)
		return sysError();
	/* another file system: a copy, then the first removed */
	if ((why = W_FileCopy(from, to)) != NULL)
		return why;
	if (deleteTree(from, 0) != NULL)
		return _("Copied, but the original could not be removed completely");
	return NULL;
}

/*
 * A name not taken in dir for a copy of name: "notes (copy).txt", then
 * "notes (copy 2).txt"...; a folder or a name without an extension keeps
 * it whole before the parenthesis. New string.
 */
char *W_FileFreeName(const char *dir, const char *name, Bool isDir)
{
	const char *dot = isDir ? NULL : strrchr(name, '.');
	size_t stem;
	int i;

	if (dot == name)
		dot = NULL;	/* a hidden file without an extension */
	stem = dot ? (size_t)(dot - name) : strlen(name);
	for (i = 1; i < 10000; i++) {
		char *candidate, *path;

		if (i == 1)
			candidate = wstrprintf("%.*s (%s)%s", (int)stem, name, _("copy"), dot ? dot : "");
		else
			candidate = wstrprintf("%.*s (%s %d)%s", (int)stem, name, _("copy"), i, dot ? dot : "");
		path = join(dir, candidate);
		if (!exists(path)) {
			wfree(path);
			return candidate;
		}
		wfree(path);
		wfree(candidate);
	}
	return wstrdup(name);
}

/* --- the Trash ----------------------------------------------------------- */

/* dir and its parents made (0700); True when it is a folder */
static Bool makeFolders(const char *dir)
{
	char *copy = wstrdup(dir), *p;
	struct stat st;
	Bool ok;

	for (p = copy + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			if (mkdir(copy, 0700) != 0 && errno != EEXIST) {
				wfree(copy);
				return False;
			}
			*p = '/';
		}
	ok = (mkdir(copy, 0700) == 0 || errno == EEXIST) && stat(copy, &st) == 0 && S_ISDIR(st.st_mode);
	wfree(copy);
	return ok;
}

/* the top of the file system of path (device dev): the highest folder above it still on dev */
static char *mountTop(const char *path, dev_t dev)
{
	char *top = wstrdup(path), *slash;
	struct stat st;

	while ((slash = strrchr(top, '/')) != NULL) {
		if (slash == top) {
			if (stat("/", &st) == 0 && st.st_dev == dev)
				top[1] = 0;
			break;
		}
		*slash = 0;
		if (stat(top, &st) != 0 || st.st_dev != dev) {
			*slash = '/';
			break;
		}
	}
	return top;
}

/* the URI path of the Trash Info (%XX for what is not plain) */
static char *escapePath(const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	const unsigned char *p;
	char *out = wmalloc(strlen(path) * 3 + 1), *o = out;

	for (p = (const unsigned char *)path; *p; p++) {
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
		    strchr("/-_.~!$&'()*+,;=:@", *p)) {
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

/* the Trash for an item at abs on dev; *relativeTo the folder its Path is written from (NULL: absolute) */
static char *trashFor(const char *abs, dev_t dev, char **relativeTo)
{
	char *home = wxdguserdir(WXDGData, "Trash");
	char *top, *trash;
	struct stat st;

	*relativeTo = NULL;
	if (makeFolders(home) && stat(home, &st) == 0 && st.st_dev == dev)
		return home;
	wfree(home);
	top = mountTop(abs, dev);
	trash = wstrprintf("%s%s.Trash", top, strcmp(top, "/") == 0 ? "" : "/");
	if (lstat(trash, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
		char *mine = wstrprintf("%s/%lu", trash, (unsigned long)getuid());

		wfree(trash);
		if (makeFolders(mine)) {
			*relativeTo = top;
			return mine;
		}
		wfree(mine);
	} else {
		wfree(trash);
	}
	trash = wstrprintf("%s%s.Trash-%lu", top, strcmp(top, "/") == 0 ? "" : "/", (unsigned long)getuid());
	if (makeFolders(trash)) {
		*relativeTo = top;
		return trash;
	}
	wfree(trash);
	wfree(top);
	return NULL;
}

const char *W_FileTrash(const char *path)
{
	return W_FileTrashTo(path, NULL);
}

/* the same, *where (when given) the item's path in the Trash's files: new, NULL when it did not go */
const char *W_FileTrashTo(const char *path, char **where)
{
	char *abs, *trash, *top = NULL, *base, *files, *infoDir;
	char *info = NULL, *dest = NULL, *text, *uri, when[32];
	const char *why = NULL, *rel;
	struct stat st;
	struct tm tm;
	time_t now;
	int fd = -1, i;

	if (where)
		*where = NULL;
	/* the folder of the item whole (its own name kept: a link is trashed, not what it points to) */
	{
		char *dir = wstrdup(path), *slash = strrchr(dir, '/'), *real;

		if (slash == NULL || slash[1] == 0) {
			wfree(dir);
			return _("This item cannot be moved to the Trash");
		}
		*slash = 0;
		real = realpath(*dir ? dir : "/", NULL);
		if (real == NULL) {
			wfree(dir);
			return sysError();
		}
		abs = join(real, slash + 1);
		free(real);
		wfree(dir);
	}
	if (lstat(abs, &st) != 0) {
		wfree(abs);
		return sysError();
	}
	trash = trashFor(abs, st.st_dev, &top);
	if (trash == NULL) {
		wfree(abs);
		return _("There is no Trash on the disk of this item");
	}
	if (strncmp(abs, trash, strlen(trash)) == 0 && (abs[strlen(trash)] == '/' || abs[strlen(trash)] == 0)) {
		why = _("It is already in the Trash");
		goto out;
	}
	files = wstrprintf("%s/files", trash);
	infoDir = wstrprintf("%s/info", trash);
	if (!makeFolders(files) || !makeFolders(infoDir)) {
		wfree(files);
		wfree(infoDir);
		why = _("The Trash cannot be made");
		goto out;
	}
	base = strrchr(abs, '/') + 1;
	for (i = 1; i < 10000 && fd < 0; i++) {
		char *name = i == 1 ? wstrdup(base) : wstrprintf("%s.%d", base, i);

		wfree(info);
		wfree(dest);
		info = wstrprintf("%s/%s.trashinfo", infoDir, name);
		dest = wstrprintf("%s/%s", files, name);
		wfree(name);
		if (exists(dest))
			continue;
		fd = open(info, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd < 0 && errno != EEXIST)
			break;
	}
	wfree(files);
	wfree(infoDir);
	if (fd < 0) {
		why = errno != EEXIST ? sysError() : _("No name is free in the Trash");
		goto out;
	}
	now = time(NULL);
	localtime_r(&now, &tm);
	strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S", &tm);
	if (top) {
		size_t n = strlen(top);

		rel = strcmp(top, "/") == 0 ? abs + 1 : abs + n + 1;
	} else {
		rel = abs;
	}
	uri = escapePath(rel);
	text = wstrprintf("[Trash Info]\nPath=%s\nDeletionDate=%s\n", uri, when);
	wfree(uri);
	if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
		why = sysError();
		close(fd);
		unlink(info);
	} else if (close(fd) != 0) {
		why = sysError();
		unlink(info);
	} else if (rename(abs, dest) != 0) {
		why = sysError();
		unlink(info);
	} else if (where) {
		*where = wstrdup(dest);
	}
	wfree(text);
out:
	wfree(info);
	wfree(dest);
	wfree(trash);
	wfree(top);
	wfree(abs);
	return why;
}

/* --- the Trash: which, every one, emptied --------------------------------- */

/* a folder of the Trash: TRASH/files and TRASH/info in it */
static Bool isTrash(const char *dir)
{
	char *files = join(dir, "files"), *info = join(dir, "info");
	struct stat a, b;
	Bool ok = lstat(files, &a) == 0 && S_ISDIR(a.st_mode) && lstat(info, &b) == 0 && S_ISDIR(b.st_mode);

	wfree(files);
	wfree(info);
	return ok;
}

/* the Trash at the top of a file system (top/.Trash/$uid, else top/.Trash-$uid): NULL when none */
static char *topTrash(const char *top)
{
	char *t = wstrprintf("%s%s.Trash/%lu", top, strcmp(top, "/") == 0 ? "" : "/", (unsigned long)getuid());

	if (isTrash(t))
		return t;
	wfree(t);
	t = wstrprintf("%s%s.Trash-%lu", top, strcmp(top, "/") == 0 ? "" : "/", (unsigned long)getuid());
	if (isTrash(t))
		return t;
	wfree(t);
	return NULL;
}

/*
 * The Trash whose items path is among: path is TRASH/files or in it, for
 * the home's Trash or one at the top of a file system. NULL when it is not.
 */
char *W_FileTrashOf(const char *path)
{
	char *copy, *p;

	if (path == NULL || *path != '/')
		return NULL;
	copy = wstrdup(path);
	for (p = copy + strlen(copy); p > copy; p--) {
		/* each ".../files" above path: its parent a Trash of ours? */
		if (*p == '/' || *p == 0) {
			char save = *p;

			*p = 0;
			if (p - copy >= 6 && strcmp(p - 6, "/files") == 0) {
				char *trash = wstrndup(copy, (size_t)(p - copy - 6));
				char *home = wxdguserdir(WXDGData, "Trash");
				Bool mine = strcmp(trash, home) == 0;

				wfree(home);
				if (!mine) {
					/* top/.Trash/$uid or top/.Trash-$uid */
					const char *base = strrchr(trash, '/');
					char uid[32], dashed[40];

					snprintf(uid, sizeof(uid), "%lu", (unsigned long)getuid());
					snprintf(dashed, sizeof(dashed), ".Trash-%s", uid);
					if (base && strcmp(base + 1, dashed) == 0)
						mine = True;
					else if (base && strcmp(base + 1, uid) == 0 && base - trash >= 7 &&
						 strncmp(base - 7, "/.Trash", 7) == 0)
						mine = True;
				}
				if (mine && isTrash(trash)) {
					wfree(copy);
					return trash;
				}
				wfree(trash);
			}
			*p = save;
		}
	}
	wfree(copy);
	return NULL;
}

/* an unescaped mount point of the mount table (\040 for a space...) */
static void unescapeMount(char *s)
{
	char *o = s;

	while (*s) {
		if (s[0] == '\\' && s[1] >= '0' && s[1] <= '7' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
			*o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
			s += 4;
		} else {
			*o++ = *s++;
		}
	}
	*o = 0;
}

/*
 * Every Trash there is: the home's, then those at the top of the mounted
 * file systems (the system's table of mounts, when it has one to read).
 * An array of paths, NULL when there is none.
 */
static WMArray *trashes(Bool servers)
{
	WMArray *all = WMCreateArrayWithDestructor(4, wfree);
	char *home = wxdguserdir(WXDGData, "Trash");
	FILE *f;

	if (isTrash(home))
		WMAddToArray(all, home);
	else
		wfree(home);
	if ((f = fopen("/proc/self/mounts", "r")) != NULL) {
		char line[4096];

		while (fgets(line, sizeof(line), f)) {
			char *dir = strchr(line, ' '), *end, *trash;
			unsigned i;
			Bool seen = False;

			if (dir == NULL || (end = strchr(++dir, ' ')) == NULL)
				continue;
			*end = 0;
			unescapeMount(dir);
			if (!servers) {
				/* of a server: to look in it is to wait for the network */
				char *mount = W_RemoteMountOf(dir);

				wfree(mount);
				if (mount)
					continue;
			}
			if ((trash = topTrash(dir)) == NULL)
				continue;
			for (i = 0; i < (unsigned)WMGetArrayItemCount(all); i++)
				if (strcmp(WMGetFromArray(all, i), trash) == 0)
					seen = True;
			if (seen)
				wfree(trash);
			else
				WMAddToArray(all, trash);
		}
		fclose(f);
	}
	if (WMGetArrayItemCount(all) == 0) {
		WMFreeArray(all);
		return NULL;
	}
	return all;
}

WMArray *W_FileTrashes(void)
{
	return trashes(True);
}

/* those of this computer: not those of the servers mounted */
WMArray *W_FileTrashesHere(void)
{
	return trashes(False);
}

/* how many items the Trash of the file system mounted on top holds */
int W_FileTrashItems(const char *top)
{
	char *trash = topTrash(top), *files;
	struct dirent *ent;
	DIR *d;
	int n = 0;

	if (trash == NULL)
		return 0;
	files = join(trash, "files");
	if ((d = opendir(files)) != NULL) {
		while ((ent = readdir(d)) != NULL)
			if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
				n++;
		closedir(d);
	}
	wfree(files);
	wfree(trash);
	return n;
}

/* what is in dir deleted, dir kept */
static const char *emptyFolder(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *ent;
	const char *why = NULL;

	if (d == NULL)
		return errno == ENOENT ? NULL : sysError();
	while ((ent = readdir(d)) != NULL) {
		char *child;
		const char *err;

		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		child = join(dir, ent->d_name);
		/* the first error told, the rest still deleted */
		if ((err = deleteTree(child, 0)) != NULL && why == NULL)
			why = err;
		wfree(child);
	}
	closedir(d);
	return why;
}

/*
 * A Trash emptied: its items deleted for good, then what said where they
 * came from (TRASH/info), and the sizes the specification lets file
 * managers keep (TRASH/directorysizes). The folders stay.
 */
const char *W_FileEmptyTrash(const char *trash)
{
	char *files = join(trash, "files"), *info = join(trash, "info"), *sizes = join(trash, "directorysizes");
	const char *why = emptyFolder(files), *more = emptyFolder(info);

	if (why == NULL)
		why = more;
	if (unlink(sizes) != 0 && errno != ENOENT && why == NULL)
		why = sysError();
	wfree(files);
	wfree(info);
	wfree(sizes);
	return why;
}

/*
 * An item of a Trash deleted for good: what is in TRASH/files and its
 * TRASH/info/NAME.trashinfo, so that no other file manager shows it still
 */
const char *W_FileDeleteFromTrash(const char *path)
{
	const char *why = deleteTree(path, 0);

	if (why == NULL)
		W_FileTrashInfoGone(path);
	return why;
}

/*
 * A path deleted: when it was an item of a Trash, what said where it came
 * from goes too, so that no other file manager shows it still. An item
 * straight in TRASH/files has its own info; what is inside one does not.
 */
void W_FileTrashInfoGone(const char *path)
{
	char *trash = W_FileTrashOf(path);

	if (trash) {
		char *files = join(trash, "files");
		size_t n = strlen(files);

		if (strncmp(path, files, n) == 0 && path[n] == '/' && strchr(path + n + 1, '/') == NULL) {
			char *info = wstrprintf("%s/info/%s.trashinfo", trash, path + n + 1);

			unlink(info);
			wfree(info);
		}
		wfree(files);
		wfree(trash);
	}
}

/*
 * A Trash after its items were deleted one by one (a job, which may have
 * been cancelled or found some it could not delete): the info of items no
 * longer there deleted, the sizes the specification lets file managers
 * keep (TRASH/directorysizes) too. What is still there keeps its info.
 */
void W_FileTidyTrash(const char *trash)
{
	char *files = join(trash, "files"), *info = join(trash, "info"), *sizes = join(trash, "directorysizes");
	static const char suffix[] = ".trashinfo";
	DIR *d = opendir(info);
	struct dirent *ent;

	while (d && (ent = readdir(d)) != NULL) {
		size_t n = strlen(ent->d_name);

		if (n > sizeof(suffix) - 1 && strcmp(ent->d_name + n - (sizeof(suffix) - 1), suffix) == 0) {
			char *item = wstrprintf("%s/%.*s", files, (int)(n - (sizeof(suffix) - 1)), ent->d_name);

			if (!exists(item)) {
				char *gone = join(info, ent->d_name);

				unlink(gone);
				wfree(gone);
			}
			wfree(item);
		}
	}
	if (d)
		closedir(d);
	unlink(sizes);
	wfree(files);
	wfree(info);
	wfree(sizes);
}

/* --- the Trash: where an item came from, put back there --------------------- */

static int hexValue(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* %XX of a Trash Info's Path made bytes again: new */
static char *unescapePath(const char *s)
{
	char *out = wmalloc(strlen(s) + 1), *o = out;

	while (*s) {
		int hi, lo;

		if (s[0] == '%' && (hi = hexValue(s[1])) >= 0 && (lo = hexValue(s[2])) >= 0) {
			*o++ = (char)(hi * 16 + lo);
			s += 3;
		} else {
			*o++ = *s++;
		}
	}
	*o = 0;
	return out;
}

/*
 * An item straight in a Trash's files folder: the Trash, and its name
 * there (pointing into path). NULL when path is not one.
 */
static char *trashItem(const char *path, const char **name)
{
	char *trash = W_FileTrashOf(path), *files;
	size_t n;

	if (trash == NULL)
		return NULL;
	files = join(trash, "files");
	n = strlen(files);
	if (strncmp(path, files, n) != 0 || path[n] != '/' || path[n + 1] == 0 || strchr(path + n + 1, '/')) {
		wfree(files);
		wfree(trash);
		return NULL;
	}
	*name = path + n + 1;
	wfree(files);
	return trash;
}

/*
 * Where an item of a Trash was (its .trashinfo's Path, made absolute: a
 * Trash at the top of a file system writes it from there) and when it
 * was moved there (DeletionDate, local time). False when it says nothing.
 */
Bool W_FileTrashInfo(const char *path, char **origin, time_t *when)
{
	const char *name;
	char *trash = trashItem(path, &name), *info, line[8192];
	FILE *f;
	Bool inGroup = False;

	*origin = NULL;
	*when = 0;
	if (trash == NULL)
		return False;
	info = wstrprintf("%s/info/%s.trashinfo", trash, name);
	f = fopen(info, "r");
	wfree(info);
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (line[0] == '[') {
				inGroup = strcmp(line, "[Trash Info]") == 0;
			} else if (inGroup && strncmp(line, "Path=", 5) == 0 && *origin == NULL) {
				char *p = unescapePath(line + 5);

				if (*p == '/') {
					*origin = p;
				} else {
					/* relative: from the top of the file system, the folder over .Trash-$uid or .Trash/$uid */
					char *top = wstrdup(trash), *slash = strrchr(top, '/');

					if (slash && strncmp(slash + 1, ".Trash-", 7) != 0) {
						*slash = 0;	/* $uid */
						slash = strrchr(top, '/');
					}
					if (slash)
						*slash = 0;	/* .Trash or .Trash-$uid */
					*origin = wstrprintf("%s/%s", *top ? top : "", p);
					wfree(top);
					wfree(p);
				}
			} else if (inGroup && strncmp(line, "DeletionDate=", 13) == 0) {
				struct tm tm;

				memset(&tm, 0, sizeof(tm));
				if (sscanf(line + 13, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
					   &tm.tm_min, &tm.tm_sec) == 6) {
					tm.tm_year -= 1900;
					tm.tm_mon -= 1;
					tm.tm_isdst = -1;
					*when = mktime(&tm);
				}
			}
		}
		fclose(f);
	}
	wfree(trash);
	return *origin != NULL;
}

/*
 * An item of a Trash put back where it was: the folders on the way made
 * again when gone, never over something there now; its .trashinfo gone.
 */
const char *W_FileRestore(const char *path)
{
	const char *name, *why;
	char *trash = trashItem(path, &name), *origin, *dir, *slash;
	time_t when;

	if (trash == NULL)
		return _("It is not in the Trash");
	if (!W_FileTrashInfo(path, &origin, &when)) {
		wfree(trash);
		return _("The Trash does not say where it was");
	}
	if (exists(origin)) {
		wfree(trash);
		wfree(origin);
		return _("An item with that name already exists");
	}
	dir = wstrdup(origin);
	if ((slash = strrchr(dir, '/')) != NULL && slash != dir) {
		*slash = 0;
		/* the folders as any made by the person, not the Trash's own (0700) */
		if (!wmkdirhier(dir)) {
			why = sysError();
			wfree(dir);
			wfree(trash);
			wfree(origin);
			return why;
		}
	}
	wfree(dir);
	why = W_FileMove(path, origin);
	if (why == NULL) {
		char *info = wstrprintf("%s/info/%s.trashinfo", trash, name);

		unlink(info);
		wfree(info);
	}
	wfree(trash);
	wfree(origin);
	return why;
}
