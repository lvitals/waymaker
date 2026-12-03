/*
 * xdg-desktop-portal-waymaker -- the file chooser of the programs, from
 * libwings; the screen kept on while they play a video
 *
 * Browsers and the programs of Flatpak and Snap do not show their own
 * dialog to open or save a file: they ask xdg-desktop-portal, which asks
 * the backend the desktop names (waymaker-portals.conf). This is
 * Waymaker's: org.freedesktop.impl.portal.FileChooser on the session bus,
 * answered with the open and save panels of libwings. Nothing else is
 * needed: no GTK, no Qt, no file manager.
 *
 *   OpenFile    the open panel: one file or several (multiple), or a
 *               folder (directory); the filter the program chose
 *               (current_filter, else its first one) shows only those files
 *   SaveFile    the save panel, the name proposed (current_name,
 *               current_file); an existing file replaced only when the
 *               user says so
 *   SaveFiles   a folder chosen: the files proposed go there
 *
 *   Screenshot  wmshot takes it: its panel when the program lets the user
 *               choose (interactive), else every monitor at once; the file
 *               it saved is the answer (uri), none when the user gave up
 *
 *   Inhibit     the screen kept on (idle), or only the computer not
 *               suspended (suspend): GTK programs and those of Flatpak
 *               ask this way while they play a video. Passed on to the
 *               compositor, org.freedesktop.ScreenSaver or
 *               org.freedesktop.PowerManagement.Inhibit (its screensaver.c),
 *               let go when the portal closes the request (the program
 *               asked it, or left); logging out and switching users are
 *               not held back.
 *
 * The bus is served here, without a display: each request opens its panel
 * in a process of its own, which connects to the compositor of the moment
 * (WAYLAND_DISPLAY) and writes the paths chosen back; the call is
 * answered when it ends. A request closed by the portal (the program gave
 * up, org.freedesktop.impl.portal.Request.Close) takes its panel away.
 * Idle for two minutes (no panel open, nothing held), it goes; the bus starts it again when asked
 * (org.freedesktop.impl.portal.desktop.waymaker.service).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUS_NAME "org.freedesktop.impl.portal.desktop.waymaker"
#define OBJECT_PATH "/org/freedesktop/portal/desktop"
#define FILE_CHOOSER "org.freedesktop.impl.portal.FileChooser"
#define INHIBIT "org.freedesktop.impl.portal.Inhibit"
#define SCREENSHOT "org.freedesktop.impl.portal.Screenshot"
#define SCREENSHOT_VERSION "1"
#define REQUEST "org.freedesktop.impl.portal.Request"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define VERSION "4"
#define IDLE_EXIT_MS (120 * 1000)
#define MAX_PENDING 16
#define MAX_HOLDS 64
#define INHIBIT_SUSPEND 4
#define INHIBIT_IDLE 8

enum { OPEN_FILE, SAVE_FILE, SAVE_FILES, SCREENSHOT_TAKE };
enum { RESPONSE_OK = 0, RESPONSE_CANCELLED = 1, RESPONSE_OTHER = 2 };

extern const WMCatalog PortalCatalogs[];

typedef struct {
	WMDBusMessage *call;	/* answered when the panel is done */
	char *handle;	/* the request's object: Close comes to it */
	int kind;
	WMPropList *names;	/* SaveFiles: the names of the files proposed */
	pid_t pid;
	int fd;	/* the paths chosen, each NUL ended */
	char *buf;
	size_t len, cap;
} Pending;

static Pending pending[MAX_PENDING];
static int pendingCount;

/* an Inhibit held: the compositor's cookie for it once it answered */
typedef struct {
	char *handle;	/* the request's object: Close comes to it */
	unsigned serial;	/* of the call to the compositor, until it answers */
	char *cookie;	/* NULL: not answered yet */
	Bool screen;	/* the screen on (ScreenSaver); else only no suspending (PowerManagement) */
	Bool closed;	/* closed before the compositor answered: let go when it does */
} Hold;

static Hold holds[MAX_HOLDS];
static int holdCount;
static int *Argc;
static char **Argv;

/* --- the options ------------------------------------------------------------------ */

static WMPropList *option(WMPropList *options, const char *key)
{
	WMPropList *k, *v;

	if (options == NULL || !WMIsPLDictionary(options))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(options, k);
	WMReleasePropList(k);
	return v;
}

static const char *optionString(WMPropList *options, const char *key)
{
	WMPropList *v = option(options, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static Bool optionBool(WMPropList *options, const char *key)
{
	const char *s = optionString(options, key);

	return s && strcmp(s, "YES") == 0;
}

/* a path given as bytes (ay), NUL ended or not: new, NULL when none */
static char *bytesPath(WMPropList *v)
{
	int n;
	char *s;

	if (v == NULL || !WMIsPLData(v) || (n = WMGetPLDataLength(v)) <= 0)
		return NULL;
	s = wmalloc((size_t)n + 1);
	memcpy(s, WMGetPLDataBytes(v), (size_t)n);
	s[n] = 0;
	if (*s == 0) {
		wfree(s);
		return NULL;
	}
	return s;
}

/* --- the filters: the extensions a filter shows --------------------------------------- */

typedef struct {
	char **items;
	int count, cap;
	Bool any;	/* a pattern that is not an extension: every file */
} Types;

static void addType(Types *t, const char *ext)
{
	int i;

	for (i = 0; i < t->count; i++)
		if (strcasecmp(t->items[i], ext) == 0)
			return;
	if (t->count + 2 > t->cap) {
		t->cap = t->cap ? t->cap * 2 : 16;
		t->items = wrealloc(t->items, sizeof(char *) * (size_t)t->cap);
	}
	t->items[t->count++] = wstrdup(ext);
	t->items[t->count] = NULL;
}

/* "*.png", "*.PNG", "*.[pP][nN][gG]": png; anything else: every file */
static void addGlob(Types *t, const char *glob)
{
	char ext[64];
	size_t n = 0;
	const char *p;

	if (strncmp(glob, "*.", 2) != 0) {
		t->any = True;
		return;
	}
	for (p = glob + 2; *p && n + 1 < sizeof(ext); p++) {
		if (*p == '[') {
			const char *close = strchr(p, ']');

			if (close == NULL || close == p + 1) {
				t->any = True;
				return;
			}
			ext[n++] = p[1];	/* [pP]: one spelling, the case does not count */
			p = close;
		} else if (*p == '*' || *p == '?' || *p == '/') {
			t->any = True;
			return;
		} else {
			ext[n++] = *p;
		}
	}
	ext[n] = 0;
	if (n == 0 || *p) {
		t->any = True;
		return;
	}
	addType(t, ext);
}

/* "image/png", "image/..." (a whole kind): the extensions the MIME database gives them (globs: "type:*.ext") */
static void addMime(Types *t, const char *mime)
{
	const char *dirs = getenv("XDG_DATA_DIRS");
	char *copy = wstrdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share"), *dir, *next;
	size_t mlen = strlen(mime);
	Bool wildcard = mlen >= 2 && strcmp(mime + mlen - 2, "/*") == 0, found = False;

	if (strcmp(mime, "*/*") == 0 || strcmp(mime, "application/octet-stream") == 0) {
		t->any = True;
		wfree(copy);
		return;
	}
	for (dir = copy; dir && !found; dir = next) {
		char path[1024], line[512];
		FILE *f;

		next = strchr(dir, ':');
		if (next)
			*next++ = 0;
		snprintf(path, sizeof(path), "%s/mime/globs", *dir ? dir : "/usr/share");
		if ((f = fopen(path, "r")) == NULL)
			continue;
		while (fgets(line, sizeof(line), f)) {
			char *colon = strchr(line, ':');
			size_t tlen;

			if (line[0] == '#' || colon == NULL)
				continue;
			line[strcspn(line, "\r\n")] = 0;
			tlen = (size_t)(colon - line);
			if (wildcard ? strncmp(line, mime, mlen - 1) == 0 : tlen == mlen && strncmp(line, mime, mlen) == 0) {
				Types one = { NULL, 0, 0, False };

				addGlob(&one, colon + 1);	/* the database's other patterns are left */
				if (one.count)
					addType(t, one.items[0]);
				while (one.count)
					wfree(one.items[--one.count]);
				wfree(one.items);
				found = True;
			}
		}
		fclose(f);
	}
	if (!found)
		t->any = True;	/* a type we cannot tell by name: nothing hidden */
	wfree(copy);
}

/*
 * The extensions the panel shows, NULL for every file: of the filter the
 * program chose (current_filter), else of its first; a filter is
 * (name, [(0, glob) or (1, MIME type)...]).
 */
static char **filterTypes(WMPropList *options)
{
	WMPropList *filter = option(options, "current_filter"), *rules;
	Types t = { NULL, 0, 0, False };
	int i;

	if (filter == NULL || !WMIsPLArray(filter)) {
		WMPropList *filters = option(options, "filters");

		filter = filters && WMIsPLArray(filters) && WMGetPropListItemCount(filters) > 0 ?
				 WMGetFromPLArray(filters, 0) : NULL;
	}
	if (filter == NULL || !WMIsPLArray(filter) || WMGetPropListItemCount(filter) < 2)
		return NULL;
	rules = WMGetFromPLArray(filter, 1);
	for (i = 0; rules && WMIsPLArray(rules) && i < WMGetPropListItemCount(rules) && !t.any; i++) {
		WMPropList *rule = WMGetFromPLArray(rules, i), *kind, *pattern;

		if (!WMIsPLArray(rule) || WMGetPropListItemCount(rule) < 2)
			continue;
		kind = WMGetFromPLArray(rule, 0);
		pattern = WMGetFromPLArray(rule, 1);
		if (!WMIsPLString(kind) || !WMIsPLString(pattern))
			continue;
		if (strcmp(WMGetFromPLString(kind), "1") == 0)
			addMime(&t, WMGetFromPLString(pattern));
		else
			addGlob(&t, WMGetFromPLString(pattern));
	}
	if (t.any || t.count == 0) {
		while (t.count)
			wfree(t.items[--t.count]);
		wfree(t.items);
		return NULL;
	}
	return t.items;
}

/* --- the panel, in a process of its own ------------------------------------------------- */

static Bool writeAll(int fd, const char *s, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, s, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return False;
		s += w;
		n -= (size_t)w;
	}
	return True;
}

static char *directoryOf(const char *path)
{
	char *dir = wstrdup(path), *slash = strrchr(dir, '/');

	if (slash == dir)
		slash[1] = 0;
	else if (slash)
		*slash = 0;
	return dir;
}

/* the exit status: one of the responses; the paths written to out */
static int choose(int kind, const char *parent, const char *title, WMPropList *options, int out)
{
	WMScreen *scr;
	WMFilePanel *panel;
	char **types = kind == SAVE_FILES ? NULL : filterTypes(options);
	char *folder = bytesPath(option(options, "current_folder")), *file, *name = NULL;
	const char *label = optionString(options, "accept_label");
	Bool folders = kind == SAVE_FILES || (kind == OPEN_FILE && optionBool(options, "directory"));
	int result = RESPONSE_OTHER;

	WMInitializeApplication("xdg-desktop-portal-waymaker", Argc, Argv);
	WMAddCatalogs(PortalCatalogs);	/* the texts in the language of the session */
	if ((scr = WMOpenScreen(NULL)) == NULL) {
		wwarning("no Wayland display to show the file chooser on");
		return RESPONSE_OTHER;
	}
	{
		/* its icon, which the question before replacing a file shows too */
		WMPixmap *icon = WMCreatePixmapFromIconName(scr, kind == SAVE_FILE ? "document-save" : "document-open", 64);

		if (icon) {
			WMSetApplicationIconPixmap(scr, icon);
			WMReleasePixmap(icon);
		}
	}
	panel = kind == SAVE_FILE ? WMGetSavePanel(scr) : WMGetOpenPanel(scr);
	if (panel == NULL)
		return RESPONSE_OTHER;
	if (parent && strncmp(parent, "wayland:", 8) == 0)
		/* the window that asked exported itself: the panel is its dialog,
		 * over it, and of its application in the Dock */
		WMSetWindowForeignParent(WMGetFilePanelWindow(panel), parent + 8);
	if (title && *title)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	else if (folders)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), _("Choose a Folder"));
	if (label && *label) {
		/* GTK's mnemonics: "_Open" */
		char *plain = wstrdup(label), *u;

		while ((u = strchr(plain, '_')) != NULL)
			memmove(u, u + 1, strlen(u));
		WMSetFilePanelOKButtonText(panel, plain);
		wfree(plain);
	}
	if (folders) {
		WMSetFilePanelCanChooseDirectories(panel, True);
		WMSetFilePanelCanChooseFiles(panel, False);
	}
	if (kind == OPEN_FILE && optionBool(options, "multiple"))
		WMSetFilePanelAllowsMultipleSelection(panel, True);
	if (kind == SAVE_FILE) {
		const char *proposed = optionString(options, "current_name");

		file = bytesPath(option(options, "current_file"));
		if (file && file[0] == '/') {
			char *slash = strrchr(file, '/');

			if (folder == NULL)
				folder = directoryOf(file);
			if (proposed == NULL)
				proposed = slash + 1;
		}
		if (proposed)
			name = wstrdup(proposed);
		wfree(file);
	}
	for (;;) {
		WMArray *paths;
		WMArrayIterator iter;
		char *path;
		Bool again = False;

		if (!WMRunModalFilePanelForDirectory(panel, NULL, folder, name, types)) {
			result = RESPONSE_CANCELLED;
			break;
		}
		paths = WMGetFilePanelFileNames(panel);
		if (kind == SAVE_FILE && WMGetArrayItemCount(paths) == 1) {
			struct stat st;

			path = WMGetFromArray(paths, 0);
			if (stat(path, &st) == 0) {
				const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
				char *msg = wstrprintf(_("A file named \"%s\" already exists. Replace it?"), base);

				if (WMRunAlertPanelWithIconName(scr, WMGetFilePanelWindow(panel), "document-replace",
								_("Replace File"), msg, _("Replace"), _("Cancel"),
								NULL) != WAPRDefault) {
					/* back to the panel, where it was */
					wfree(folder);
					folder = directoryOf(path);
					wfree(name);
					name = wstrdup(base);
					again = True;
				}
				wfree(msg);
			}
		}
		if (!again) {
			result = RESPONSE_OK;
			WM_ITERATE_ARRAY(paths, path, iter)
				if (!writeAll(out, path, strlen(path) + 1))
					result = RESPONSE_OTHER;
		}
		WMFreeArray(paths);
		if (!again)
			break;
	}
	wfree(folder);
	wfree(name);
	return result;
}

/* --- the requests -------------------------------------------------------------------- */

/* "file://" and the path, the bytes that are not plain written %XX */
static char *fileURI(const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t n = strlen(path);
	char *uri = wmalloc(n * 3 + 8), *o;
	const unsigned char *p;

	strcpy(uri, "file://");
	o = uri + 7;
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
	return uri;
}

static void addString(WMPropList *array, const char *s)
{
	WMPropList *v = WMCreatePLString(s);

	WMAddToPLArray(array, v);
	WMReleasePropList(v);
}

static void reply(WMDBus *bus, Pending *p, int response, WMPropList *uris)
{
	WMPropList *results = WMCreatePLDictionary(NULL, NULL), *args, *code;
	char num[16];

	if (uris && WMGetPropListItemCount(uris) > 0) {
		WMPropList *key = WMCreatePLString("uris");

		WMPutInPLDictionary(results, key, uris);
		WMReleasePropList(key);
	} else if (response == RESPONSE_OK) {
		response = RESPONSE_CANCELLED;	/* nothing chosen */
	}
	snprintf(num, sizeof(num), "%d", response);
	code = WMCreatePLString(num);
	args = WMCreatePLArray(code, results, NULL);
	WMDBusReply(bus, p->call, "ua{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(code);
	WMReleasePropList(results);
}

static void forget(Pending *p)
{
	if (p->fd >= 0)
		close(p->fd);
	WMDBusFreeMessage(p->call);
	wfree(p->handle);
	if (p->names)
		WMReleasePropList(p->names);
	wfree(p->buf);
	*p = pending[--pendingCount];
}

/* wmshot ended: the file it printed (its first line) is the answer; none: the user gave up */
static void screenshotTaken(WMDBus *bus, Pending *p, int response)
{
	WMPropList *results = WMCreatePLDictionary(NULL, NULL), *args, *code;
	char num[16], *path = NULL, *nl;

	if (p->len > 0) {
		path = wmalloc(p->len + 1);
		memcpy(path, p->buf, p->len);
		path[p->len] = 0;
		if ((nl = strchr(path, '\n')) != NULL)
			*nl = 0;
	}
	if (response == RESPONSE_OK && path && path[0] == '/' && access(path, R_OK) == 0) {
		char *uri = fileURI(path);
		WMPropList *key = WMCreatePLString("uri"), *value = WMCreatePLString(uri), *v = WMDBusVariant("s", value);

		WMPutInPLDictionary(results, key, v);
		WMReleasePropList(v);
		WMReleasePropList(value);
		WMReleasePropList(key);
		wfree(uri);
	} else if (response == RESPONSE_OK) {
		response = RESPONSE_CANCELLED;	/* closed without saving */
	}
	wfree(path);
	snprintf(num, sizeof(num), "%d", response);
	code = WMCreatePLString(num);
	args = WMCreatePLArray(code, results, NULL);
	WMDBusReply(bus, p->call, "ua{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(code);
	WMReleasePropList(results);
}

/* Screenshot (handle, app_id, parent_window, options): wmshot run, its output read back */
static void screenshot(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call), *handle, *options;
	Bool interactive;
	Pending *p;
	int fds[2];
	pid_t pid;

	if (args == NULL || WMGetPropListItemCount(args) < 4 || !WMIsPLString(handle = WMGetFromPLArray(args, 0)) ||
	    !WMIsPLDictionary(options = WMGetFromPLArray(args, 3))) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.InvalidArgs", "expected (o, s, s, a{sv})");
		WMDBusFreeMessage(call);
		if (args)
			WMReleasePropList(args);
		return;
	}
	interactive = optionBool(options, "interactive");
	if (pendingCount >= MAX_PENDING || pipe(fds) < 0) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.LimitsExceeded", "too many requests");
		WMDBusFreeMessage(call);
		WMReleasePropList(args);
		return;
	}
	pid = fork();
	if (pid == 0) {
		int i, null = open("/dev/null", O_RDWR);

		dup2(fds[1], 1);
		if (null >= 0)
			dup2(null, 0);
		close(fds[0]);
		close(fds[1]);
		close(WMDBusFD(bus));
		for (i = 0; i < pendingCount; i++)
			close(pending[i].fd);
		/* the path of the file saved on the standard output, nothing when the user gave up */
		if (interactive)
			execlp("wmshot", "wmshot", "--panel", "--exit-on-save", (char *)NULL);
		else
			execlp("wmshot", "wmshot", "--screen", "--save", (char *)NULL);
		_exit(RESPONSE_OTHER);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.Failed", "cannot start wmshot");
		WMDBusFreeMessage(call);
		WMReleasePropList(args);
		return;
	}
	p = &pending[pendingCount++];
	memset(p, 0, sizeof(*p));
	p->call = call;
	p->handle = wstrdup(WMGetFromPLString(handle));
	p->kind = SCREENSHOT_TAKE;
	p->pid = pid;
	p->fd = fds[0];
	WMReleasePropList(args);
}

/* the panel's process ended (its pipe closed): the call answered with what it chose */
static void finished(WMDBus *bus, Pending *p)
{
	WMPropList *uris = WMCreatePLArray(NULL);
	int status = 0, response;
	size_t at = 0;

	while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR)
		;
	response = WIFEXITED(status) ? WEXITSTATUS(status) : RESPONSE_OTHER;
	if (response > RESPONSE_OTHER)
		response = RESPONSE_OTHER;
	if (p->kind == SCREENSHOT_TAKE) {
		screenshotTaken(bus, p, response);
		WMReleasePropList(uris);
		forget(p);
		return;
	}
	while (response == RESPONSE_OK && at < p->len) {
		const char *path = p->buf + at;
		size_t n = strnlen(path, p->len - at);

		if (at + n >= p->len)
			break;	/* not NUL ended: cut short */
		if (p->kind == SAVE_FILES) {
			/* the folder chosen: the files proposed in it */
			int i;

			for (i = 0; p->names && i < WMGetPropListItemCount(p->names); i++) {
				char *one = bytesPath(WMGetFromPLArray(p->names, i)), *full, *uri;
				const char *base;

				if (one == NULL)
					continue;
				base = strrchr(one, '/') ? strrchr(one, '/') + 1 : one;
				full = wstrprintf("%s%s%s", path, strcmp(path, "/") == 0 ? "" : "/", base);
				uri = fileURI(full);
				addString(uris, uri);
				wfree(uri);
				wfree(full);
				wfree(one);
			}
		} else {
			char *uri = fileURI(path);

			addString(uris, uri);
			wfree(uri);
		}
		at += n + 1;
	}
	reply(bus, p, response, uris);
	WMReleasePropList(uris);
	forget(p);
}

/* OpenFile, SaveFile, SaveFiles (handle, app_id, parent_window, title, options) */
static void request(WMDBus *bus, WMDBusMessage *call, int kind)
{
	WMPropList *args = WMDBusMessageArguments(call), *handle, *parent, *title, *options;
	Pending *p;
	int fds[2];
	pid_t pid;

	if (args == NULL || WMGetPropListItemCount(args) < 5 || !WMIsPLString(handle = WMGetFromPLArray(args, 0)) ||
	    !WMIsPLString(title = WMGetFromPLArray(args, 3)) || !WMIsPLDictionary(options = WMGetFromPLArray(args, 4))) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.InvalidArgs", "expected (o, s, s, s, a{sv})");
		WMDBusFreeMessage(call);
		if (args)
			WMReleasePropList(args);
		return;
	}
	if (getenv("WAYMAKER_PORTAL_DEBUG")) {
		char *d = WMGetPropListDescription(args, False);

		fprintf(stderr, "xdg-desktop-portal-waymaker: %s %s\n", WMDBusMessageMember(call), d);
		wfree(d);
	}
	if (pendingCount >= MAX_PENDING || pipe(fds) < 0) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.LimitsExceeded", "too many file choosers open");
		WMDBusFreeMessage(call);
		WMReleasePropList(args);
		return;
	}
	pid = fork();
	if (pid == 0) {
		int i;

		close(fds[0]);
		close(WMDBusFD(bus));
		for (i = 0; i < pendingCount; i++)
			close(pending[i].fd);
		parent = WMGetFromPLArray(args, 2);
		_exit(choose(kind, WMIsPLString(parent) ? WMGetFromPLString(parent) : NULL,
			     WMGetFromPLString(title), options, fds[1]));
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.Failed", "cannot start the file chooser");
		WMDBusFreeMessage(call);
		WMReleasePropList(args);
		return;
	}
	p = &pending[pendingCount++];
	memset(p, 0, sizeof(*p));
	p->call = call;
	p->handle = wstrdup(WMGetFromPLString(handle));
	p->kind = kind;
	p->pid = pid;
	p->fd = fds[0];
	if (kind == SAVE_FILES && (p->names = option(options, "files")) != NULL)
		WMRetainPropList(p->names);
	WMReleasePropList(args);
}

/* --- Inhibit: passed on to the compositor ----------------------------------------------- */

static void callCompositor(WMDBus *bus, Bool screen, const char *member, const char *signature, WMPropList *args,
			   unsigned *serial)
{
	unsigned s = screen ? WMDBusCall(bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
					 "org.freedesktop.ScreenSaver", member, signature, args) :
			      WMDBusCall(bus, "org.freedesktop.PowerManagement", "/org/freedesktop/PowerManagement/Inhibit",
					 "org.freedesktop.PowerManagement.Inhibit", member, signature, args);

	if (serial)
		*serial = s;
}

static void dropHold(int i)
{
	wfree(holds[i].handle);
	wfree(holds[i].cookie);
	holds[i] = holds[--holdCount];
}

/* the compositor's cookie given back: the hold let go */
static void release(WMDBus *bus, Hold *h)
{
	WMPropList *cookie = WMCreatePLString(h->cookie), *args = WMCreatePLArray(cookie, NULL);

	callCompositor(bus, h->screen, "UnInhibit", "u", args, NULL);
	WMReleasePropList(args);
	WMReleasePropList(cookie);
}

/* Inhibit(handle, app_id, window, flags, options): answered at once, the compositor asked */
static void inhibit(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call), *out;
	const char *handle = NULL, *app = NULL, *flags = NULL, *reason = NULL;
	unsigned what;
	Hold *h;

	if (args && WMGetPropListItemCount(args) >= 5) {
		WMPropList *a0 = WMGetFromPLArray(args, 0), *a1 = WMGetFromPLArray(args, 1),
			   *a3 = WMGetFromPLArray(args, 3);

		handle = WMIsPLString(a0) ? WMGetFromPLString(a0) : NULL;
		app = WMIsPLString(a1) ? WMGetFromPLString(a1) : NULL;
		flags = WMIsPLString(a3) ? WMGetFromPLString(a3) : NULL;
		reason = optionString(WMGetFromPLArray(args, 4), "reason");
	}
	if (handle == NULL || flags == NULL) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.InvalidArgs", "Inhibit(o, s, s, u, a{sv})");
		if (args)
			WMReleasePropList(args);
		return;
	}
	what = (unsigned)strtoul(flags, NULL, 10);
	WMDBusReply(bus, call, "", NULL);
	/* logging out and switching users: nothing of ours holds them back */
	if ((what & (INHIBIT_IDLE | INHIBIT_SUSPEND)) && holdCount < MAX_HOLDS) {
		WMPropList *who = WMCreatePLString(app && *app ? app : "portal"),
			   *why = WMCreatePLString(reason ? reason : "");

		out = WMCreatePLArray(who, why, NULL);
		h = &holds[holdCount];
		memset(h, 0, sizeof(*h));
		h->screen = (what & INHIBIT_IDLE) != 0;
		callCompositor(bus, h->screen, "Inhibit", "ss", out, &h->serial);
		if (h->serial) {
			h->handle = wstrdup(handle);
			holdCount++;
		}
		WMReleasePropList(out);
		WMReleasePropList(who);
		WMReleasePropList(why);
	}
	WMReleasePropList(args);
}

/* the compositor's answer to an Inhibit: the cookie kept, or given back at once when closed meanwhile */
static void answered(WMDBus *bus, WMDBusMessage *msg)
{
	unsigned serial = WMDBusMessageReplySerial(msg);
	int i;

	for (i = 0; serial && i < holdCount; i++) {
		WMPropList *args;

		if (holds[i].serial != serial || holds[i].cookie)
			continue;
		args = WMDBusMessageIsError(msg) ? NULL : WMDBusMessageArguments(msg);
		if (args && WMGetPropListItemCount(args) == 1 && WMIsPLString(WMGetFromPLArray(args, 0)))
			holds[i].cookie = wstrdup(WMGetFromPLString(WMGetFromPLArray(args, 0)));
		if (args)
			WMReleasePropList(args);
		if (holds[i].cookie == NULL) {
			dropHold(i);	/* nobody to keep the screen on */
		} else if (holds[i].closed) {
			release(bus, &holds[i]);
			dropHold(i);
		}
		return;
	}
}

/* Request.Close on a request's object: its panel taken away, or its hold let go; the call answered */
static void closeRequest(WMDBus *bus, WMDBusMessage *call)
{
	const char *path = WMDBusMessagePath(call);
	int i;

	for (i = 0; path && i < holdCount; i++) {
		if (strcmp(holds[i].handle, path) != 0)
			continue;
		if (holds[i].cookie == NULL) {
			holds[i].closed = True;	/* let go once the compositor answers */
		} else {
			release(bus, &holds[i]);
			dropHold(i);
		}
		WMDBusReply(bus, call, "", NULL);
		return;
	}

	for (i = 0; path && i < pendingCount; i++) {
		if (strcmp(pending[i].handle, path) != 0)
			continue;
		kill(pending[i].pid, SIGTERM);
		while (waitpid(pending[i].pid, NULL, 0) < 0 && errno == EINTR)
			;
		reply(bus, &pending[i], RESPONSE_OTHER, NULL);
		forget(&pending[i]);
		break;
	}
	WMDBusReply(bus, call, "", NULL);
}

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" FILE_CHOOSER "\">\n"
	"  <method name=\"OpenFile\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"app_id\" direction=\"in\"/><arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"title\" direction=\"in\"/><arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <method name=\"SaveFile\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"app_id\" direction=\"in\"/><arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"title\" direction=\"in\"/><arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <method name=\"SaveFiles\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"app_id\" direction=\"in\"/><arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"title\" direction=\"in\"/><arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <property name=\"version\" type=\"u\" access=\"read\"/>\n"
	" </interface>\n"
	" <interface name=\"" INHIBIT "\">\n"
	"  <method name=\"Inhibit\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"app_id\" direction=\"in\"/><arg type=\"s\" name=\"window\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"flags\" direction=\"in\"/><arg type=\"a{sv}\" name=\"options\" direction=\"in\"/></method>\n"
	" </interface>\n"
	" <interface name=\"" SCREENSHOT "\">\n"
	"  <method name=\"Screenshot\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"app_id\" direction=\"in\"/><arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
	"<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <property name=\"version\" type=\"u\" access=\"read\"/>\n"
	" </interface>\n"
	" <interface name=\"" REQUEST "\"><method name=\"Close\"/></interface>\n"
	"</node>\n";

/* org.freedesktop.DBus.Properties: the version of the interface */
static void properties(WMDBus *bus, WMDBusMessage *call, const char *member)
{
	WMPropList *args = WMDBusMessageArguments(call), *iface = args && WMGetPropListItemCount(args) > 0 ?
								  WMGetFromPLArray(args, 0) : NULL;
	Bool shots = iface && WMIsPLString(iface) && strcmp(WMGetFromPLString(iface), SCREENSHOT) == 0;
	Bool ours = shots || (iface && WMIsPLString(iface) && strcmp(WMGetFromPLString(iface), FILE_CHOOSER) == 0);
	WMPropList *version = WMCreatePLString(shots ? SCREENSHOT_VERSION : VERSION), *v = WMDBusVariant("u", version), *out;

	if (strcmp(member, "GetAll") == 0) {
		WMPropList *all = WMCreatePLDictionary(NULL, NULL);

		if (ours) {
			WMPropList *key = WMCreatePLString("version");

			WMPutInPLDictionary(all, key, v);
			WMReleasePropList(key);
		}
		out = WMCreatePLArray(all, NULL);
		WMDBusReply(bus, call, "a{sv}", out);
		WMReleasePropList(all);
		WMReleasePropList(out);
	} else if (strcmp(member, "Get") == 0 && ours && WMGetPropListItemCount(args) > 1 &&
		   WMIsPLString(WMGetFromPLArray(args, 1)) &&
		   strcmp(WMGetFromPLString(WMGetFromPLArray(args, 1)), "version") == 0) {
		out = WMCreatePLArray(v, NULL);
		WMDBusReply(bus, call, "v", out);
		WMReleasePropList(out);
	} else if (strcmp(member, "Set") == 0) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.PropertyReadOnly", "read only");
	} else {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.UnknownProperty", "no such property");
	}
	WMReleasePropList(version);
	WMReleasePropList(v);
	if (args)
		WMReleasePropList(args);
}

/* a message of the bus; a call taken by a request is kept until it is answered */
static void dispatch(WMDBus *bus, WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);

	if (!WMDBusMessageIsCall(msg) || member == NULL) {
		answered(bus, msg);	/* the compositor's to an Inhibit */
		WMDBusFreeMessage(msg);	/* signals (NameAcquired), replies */
		return;
	}
	if ((iface == NULL || strcmp(iface, INHIBIT) == 0) && strcmp(member, "Inhibit") == 0) {
		inhibit(bus, msg);
		WMDBusFreeMessage(msg);
		return;
	}
	if ((iface == NULL || strcmp(iface, FILE_CHOOSER) == 0) && strcmp(member, "OpenFile") == 0) {
		request(bus, msg, OPEN_FILE);
		return;
	}
	if ((iface == NULL || strcmp(iface, FILE_CHOOSER) == 0) && strcmp(member, "SaveFile") == 0) {
		request(bus, msg, SAVE_FILE);
		return;
	}
	if ((iface == NULL || strcmp(iface, FILE_CHOOSER) == 0) && strcmp(member, "SaveFiles") == 0) {
		request(bus, msg, SAVE_FILES);
		return;
	}
	if ((iface == NULL || strcmp(iface, SCREENSHOT) == 0) && strcmp(member, "Screenshot") == 0) {
		screenshot(bus, msg);
		return;
	}
	if ((iface == NULL || strcmp(iface, REQUEST) == 0) && strcmp(member, "Close") == 0)
		closeRequest(bus, msg);
	else if (iface && strcmp(iface, PROPERTIES) == 0)
		properties(bus, msg, member);
	else if (iface && strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 &&
		 strcmp(member, "Introspect") == 0) {
		WMPropList *xml = WMCreatePLString(introspection), *out = WMCreatePLArray(xml, NULL);

		WMDBusReply(bus, msg, "s", out);
		WMReleasePropList(out);
		WMReleasePropList(xml);
	} else if (iface && strcmp(iface, "org.freedesktop.DBus.Peer") == 0 && strcmp(member, "Ping") == 0)
		WMDBusReply(bus, msg, "", NULL);
	else
		WMDBusReplyError(bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
	WMDBusFreeMessage(msg);
}

/* what a panel's process wrote; at its end, the call answered */
static void readPaths(WMDBus *bus, Pending *p)
{
	char chunk[4096];
	ssize_t r = read(p->fd, chunk, sizeof(chunk));

	if (r < 0 && errno == EINTR)
		return;
	if (r <= 0) {
		finished(bus, p);
		return;
	}
	if (p->len + (size_t)r > p->cap) {
		p->cap = (p->len + (size_t)r) * 2;
		p->buf = wrealloc(p->buf, p->cap);
	}
	memcpy(p->buf + p->len, chunk, (size_t)r);
	p->len += (size_t)r;
}

static long nowMs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

int main(int argc, char **argv)
{
	WMDBus *bus;
	long idleSince = nowMs();

	Argc = &argc;
	Argv = argv;
	if (argc > 1 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
		printf("usage: %s\n\nWaymaker's file chooser for xdg-desktop-portal "
		       "(org.freedesktop.impl.portal.FileChooser),\nits Inhibit (org.freedesktop.impl.portal.Inhibit) and its "
		       "Screenshot (wmshot), "
		       "started by the session bus.\n", argv[0]);
		return 0;
	}
	signal(SIGPIPE, SIG_IGN);
	bus = WMDBusOpenSession();
	if (bus == NULL) {
		fprintf(stderr, "%s: no D-Bus session bus\n", argv[0]);
		return 1;
	}
	if (!WMDBusRequestName(bus, BUS_NAME)) {
		fprintf(stderr, "%s: %s is taken (already running?)\n", argv[0], BUS_NAME);
		return 1;
	}
	for (;;) {
		struct pollfd fds[MAX_PENDING + 1];
		int i, n, timeout = -1;

		fds[0].fd = WMDBusFD(bus);
		fds[0].events = POLLIN;
		for (i = 0; i < pendingCount; i++) {
			fds[i + 1].fd = pending[i].fd;
			fds[i + 1].events = POLLIN;
		}
		if (pendingCount == 0 && holdCount == 0) {
			long left = IDLE_EXIT_MS - (nowMs() - idleSince);

			if (left <= 0)
				break;	/* the bus starts it again when it is asked */
			timeout = (int)left;
		}
		if (WMDBusQueued(bus) > 0)
			timeout = 0;	/* the call that started us, read before the name was ours */
		n = poll(fds, (nfds_t)pendingCount + 1, timeout);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			break;
		/* the panels first, from the last: finished() moves the last into the place of one done */
		for (i = pendingCount; i > 0; i--)
			if (fds[i].revents & (POLLIN | POLLHUP | POLLERR))
				readPaths(bus, &pending[i - 1]);
		if (fds[0].revents & (POLLHUP | POLLERR) && !(fds[0].revents & POLLIN) && WMDBusQueued(bus) == 0)
			break;
		if ((fds[0].revents & POLLIN) || WMDBusQueued(bus) > 0) {
			WMDBusMessage *msg = WMDBusRead(bus);

			if (msg == NULL)
				break;	/* the bus is gone */
			dispatch(bus, msg);
		}
		if ((pendingCount > 0 || holdCount > 0 || n > 0))
			idleSince = nowMs();
	}
	for (int i = 0; i < pendingCount; i++)
		kill(pending[i].pid, SIGTERM);
	WMDBusClose(bus);
	return 0;
}
