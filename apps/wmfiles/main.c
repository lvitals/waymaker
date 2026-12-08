/*
 * wmfiles -- the file manager of Waymaker, on libwings
 *
 *   wmfiles [FOLDER|FILE|file://URI]...
 *
 * A window per folder given (the home without one; a file: its folder,
 * the file chosen), with the lists, the grid and the columns of libwings'
 * file panel and all it does to files (copy, move, rename, the Trash,
 * properties). Files opened as libwings opens them (WMOpenFiles): by the
 * program their type has by default, several of one program at once;
 * Open With when there is none; programs and launchers run when asked.
 *
 * One process for every window: the first owns BUS_NAME on the session
 * bus, a later one hands it what it was given and leaves. Both names
 * answer org.freedesktop.FileManager1 (ShowFolders, ShowItems,
 * ShowItemProperties), the "show in folder" of the programs; the
 * freedesktop name is taken only when no other file manager has it.
 * --user-folders (the session runs it at login and at another language):
 * the person's folders made or renamed, then gone.
 * Started by the bus (--service) it waits for the call that started it.
 * The last window closed ends it. ROADMAP-FILES.md says what comes next.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WDocument.h>

#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define APP_ICON 64
#define BUS_NAME "org.waymaker.Files"	/* this program's own: one process for every window */
#define FILE_MANAGER "org.freedesktop.FileManager1"
#define FILE_MANAGER_PATH "/org/freedesktop/FileManager1"
#define SERVICE_WAIT_MS 10000	/* started by the bus: gone if no call comes in this time */
#define HANDOVER_WAIT_MS 5000	/* the running one answers in this time, else we go on alone */

extern const WMCatalog WMFilesCatalogs[];

static WMScreen *scr;
static WMDBus *bus;
static WMHandlerID busHandler;
static int windows;

static const char introspection[] =
	"<node><interface name='" FILE_MANAGER "'>"
	"<method name='ShowFolders'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"<method name='ShowItems'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"<method name='ShowItemProperties'><arg type='as' name='URIs' direction='in'/>"
	"<arg type='s' name='StartupId' direction='in'/></method>"
	"</interface></node>";

/* --- opening files ------------------------------------------------------------- */

/* the files opened from a window: by their programs, as libwings opens them (WMOpenFiles) */
static void openFiles(WMFilePanel *panel, WMArray *paths, void *data)
{
	(void)data;
	WMOpenFiles(scr, WMGetFilePanelWindow(panel), paths);
}

/* --- the folders of the person -------------------------------------------------- */

static Bool askingNames, askLater;
static Bool onlyFolders;	/* --user-folders: gone when there is nothing more to ask */
static WMArray *renames;

static void checkUserFolders(WMWindow *owner, Bool again);

static void namesDone(void)
{
	if (onlyFolders && !askingNames && windows == 0)
		exit(0);
}

static void failureRead(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)result;
	(void)data;
	askingNames = False;
	namesDone();
}

static void namesAnswered(WMAlertPanel *panel, int result, void *data)
{
	char *language = data;
	WMArray *failed = NULL;

	(void)panel;
	askingNames = False;
	if (strcmp(language, WMGetLanguage()) != 0)
		;	/* another language meanwhile: asked again, in it */
	else if (result == WAPRDefault)
		failed = WMRenameUserDirectories(renames);
	else if (result == WAPRAlternate)
		WMKeepUserDirectoryNames();
	else
		askLater = True;
	if (failed && WMGetArrayItemCount(failed) > 0) {
		char *msg = wstrdup(_("These folders could not be renamed and stay as they are:"));
		WMUserDirectoryRename *r;
		WMArrayIterator iter;

		WM_ITERATE_ARRAY(failed, r, iter) {
			char *more = wstrprintf("%s\n%s", msg, r->from);

			wfree(msg);
			msg = more;
		}
		askingNames = True;
		WMSetAlertPanelIconName(WMShowAlertPanel(scr, NULL, _("Folder names"), msg, _("OK"), NULL, NULL, failureRead,
							 NULL), "folder-error");
		wfree(msg);
	}
	if (failed)
		WMFreeArray(failed);
	WMFreeArray(renames);
	renames = NULL;
	if (strcmp(language, WMGetLanguage()) != 0)
		checkUserFolders(NULL, True);
	wfree(language);
	namesDone();
}

/*
 * Documents, Downloads... made the first time, in the language of the
 * session; in another language than theirs, whether to rename them is asked
 * (again: the language changed just now, whatever was answered before).
 */
static void checkUserFolders(WMWindow *owner, Bool again)
{
	const char *home = wgethomedir();
	size_t n = strlen(home);
	WMUserDirectoryRename *r;
	WMArrayIterator iter;
	char *msg;

	if (again)
		askLater = False;
	if (askingNames || askLater || scr == NULL)
		return;
	if (renames)
		WMFreeArray(renames);
	renames = WMUserDirectoryRenames();
	if (renames == NULL)
		return;
	msg = wstrdup(_("The language changed. Rename your folders to it?"));
	WM_ITERATE_ARRAY(renames, r, iter) {
		char *more = wstrprintf("%s\n%s \xe2\x86\x92 %s", msg, strncmp(r->from, home, n) == 0 && r->from[n] == '/' ?
					r->from + n + 1 : r->from, strncmp(r->to, home, n) == 0 && r->to[n] == '/' ?
					r->to + n + 1 : r->to);

		wfree(msg);
		msg = more;
	}
	askingNames = True;
	WMSetAlertPanelIconName(WMShowAlertPanel(scr, owner, _("Folder names"), msg, _("Rename"), _("Keep Names"),
						 _("Ask Later"), namesAnswered, wstrdup(WMGetLanguage())), "folder-rename");
	wfree(msg);
}

static void languageChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	checkUserFolders(NULL, True);
}

/* --- the windows ------------------------------------------------------------- */

static void closeWindow(WMWidget *w, void *data)
{
	(void)data;
	WMUnmapWidget(w);
	if (--windows <= 0 && !(onlyFolders && askingNames))
		exit(0);
}

static WMFilePanel *openWindow(const char *folder)
{
	WMFilePanel *panel = WMCreateFileManagerPanel(scr, openFiles, NULL);

	WMSetWindowCloseAction(WMGetFilePanelWindow(panel), closeWindow, NULL);
	WMShowFilePanelDirectory(panel, folder);
	windows++;
	checkUserFolders(WMGetFilePanelWindow(panel), False);
	return panel;
}

/* the folder of path (new string) */
static char *parentOf(const char *path)
{
	const char *slash = strrchr(path, '/');

	if (slash == NULL)
		return wstrdup(".");
	return slash == path ? wstrdup("/") : wstrndup(path, (size_t)(slash - path));
}

static Bool isFolder(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* a window at the folder of each item, the items of one folder chosen in it; properties: theirs shown */
static void showItems(WMArray *paths, Bool properties)
{
	int n = (int)WMGetArrayItemCount(paths), i, j;
	Bool *done = wmalloc(sizeof(Bool) * (size_t)WMAX(1, n));

	for (i = 0; i < n; i++) {
		char *dir;
		WMArray *same;
		WMFilePanel *panel;

		if (done[i])
			continue;
		dir = parentOf(WMGetFromArray(paths, i));
		same = WMCreateArray(4);
		for (j = i; j < n; j++) {
			char *other = parentOf(WMGetFromArray(paths, j));

			if (!done[j] && strcmp(other, dir) == 0) {
				WMAddToArray(same, WMGetFromArray(paths, j));
				done[j] = True;
			}
			wfree(other);
		}
		panel = openWindow(dir);
		WMSelectFilePanelPaths(panel, same);
		if (properties)
			for (j = 0; j < (int)WMGetArrayItemCount(same); j++)
				WMShowFilePanelProperties(panel, WMGetFromArray(same, j));
		WMFreeArray(same);
		wfree(dir);
	}
	wfree(done);
}

static void showFolders(WMArray *paths)
{
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(paths, path, iter)
		openWindow(path);
}

/* --- what was given -------------------------------------------------------------- */

/* an argument as an absolute path: a file:// URI decoded, ~ expanded, from the current folder. New string */
static char *absolutePath(const char *arg)
{
	char *path = wpathfromfileuri(arg), *full;
	char cwd[PATH_MAX];

	if (path == NULL)
		path = wexpandpath(arg);
	if (path[0] == '/' || getcwd(cwd, sizeof(cwd)) == NULL)
		return path;
	full = wstrprintf("%s/%s", cwd, path);
	wfree(path);
	return full;
}

/* the file:// URIs of a FileManager1 call as paths: a new array of new strings */
static WMArray *pathsOfURIs(WMPropList *uris)
{
	WMArray *paths = WMCreateArrayWithDestructor(4, wfree);
	int i, n = uris && WMIsPLArray(uris) ? WMGetPropListItemCount(uris) : 0;

	for (i = 0; i < n; i++) {
		WMPropList *u = WMGetFromPLArray(uris, i);
		char *path = WMIsPLString(u) ? wpathfromfileuri(WMGetFromPLString(u)) : NULL;

		if (path)
			WMAddToArray(paths, path);
	}
	return paths;
}

/* --- the session bus --------------------------------------------------------------- */

static void answer(WMDBusMessage *msg)
{
	const char *member = WMDBusMessageMember(msg), *iface = WMDBusMessageInterface(msg);
	WMPropList *args;
	WMArray *paths;

	if (!WMDBusMessageIsCall(msg) || member == NULL)
		return;	/* signals (NameAcquired), replies */
	if (iface && strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 && strcmp(member, "Introspect") == 0) {
		WMPropList *xml = WMCreatePLString(introspection), *out = WMCreatePLArray(xml, NULL);

		WMDBusReply(bus, msg, "s", out);
		WMReleasePropList(out);
		WMReleasePropList(xml);
		return;
	}
	if ((iface && strcmp(iface, FILE_MANAGER) != 0) ||
	    (strcmp(member, "ShowFolders") != 0 && strcmp(member, "ShowItems") != 0 &&
	     strcmp(member, "ShowItemProperties") != 0)) {
		WMDBusReplyError(bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
		return;
	}
	args = WMDBusMessageArguments(msg);
	paths = pathsOfURIs(args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL);
	WMDBusReply(bus, msg, "", NULL);
	if (args && WMGetPropListItemCount(args) > 1 && WMIsPLString(WMGetFromPLArray(args, 1)))
		/* the caller's startup id: the window opened comes forward */
		WMSetNextWindowActivationToken(scr, WMGetFromPLString(WMGetFromPLArray(args, 1)));
	if (strcmp(member, "ShowFolders") == 0)
		showFolders(paths);
	else
		showItems(paths, strcmp(member, "ShowItemProperties") == 0);
	WMFreeArray(paths);
	if (args)
		WMReleasePropList(args);
}

static void busReadable(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	(void)data;
	do {
		WMDBusMessage *msg = WMDBusRead(bus);

		if (msg == NULL) {
			/*
			 * The bus is gone, or what came could not be read: the windows
			 * stay, alone. The connection closed, its names with it: held,
			 * the calls to them would wait for answers that never come, and
			 * the next wmfiles hands its folders to us in vain.
			 */
			WMDeleteInputHandler(busHandler);
			busHandler = NULL;
			WMDBusClose(bus);
			bus = NULL;
			return;
		}
		answer(msg);
		WMDBusFreeMessage(msg);
	} while (WMDBusQueued(bus) > 0);
}

/* the URIs of paths, as a property list array: new */
static WMPropList *uriList(WMArray *paths)
{
	WMPropList *list = WMCreatePLArray(NULL);
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(paths, path, iter) {
		char *uri = wfileuri(path);
		WMPropList *s = WMCreatePLString(uri);

		WMAddToPLArray(list, s);
		WMReleasePropList(s);
		wfree(uri);
	}
	return list;
}

/* asks the process already running: method(paths); True when it answered */
static Bool handOver(const char *method, WMArray *paths)
{
	/* the token we were started with: the running one's window comes forward with it */
	const char *token = getenv("XDG_ACTIVATION_TOKEN") ? getenv("XDG_ACTIVATION_TOKEN") : getenv("DESKTOP_STARTUP_ID");
	WMPropList *uris = uriList(paths), *id = WMCreatePLString(token ? token : "");
	WMPropList *args = WMCreatePLArray(uris, id, NULL);
	unsigned serial = WMDBusCall(bus, BUS_NAME, FILE_MANAGER_PATH, FILE_MANAGER, method, "ass", args);
	Bool answered = False;

	WMReleasePropList(args);
	WMReleasePropList(uris);
	WMReleasePropList(id);
	while (serial) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		WMDBusMessage *msg;

		if (WMDBusQueued(bus) == 0 && poll(&pfd, 1, HANDOVER_WAIT_MS) <= 0)
			break;
		if ((msg = WMDBusRead(bus)) == NULL)
			break;
		if (WMDBusMessageReplySerial(msg) == serial) {
			answered = !WMDBusMessageIsError(msg);
			WMDBusFreeMessage(msg);
			break;
		}
		WMDBusFreeMessage(msg);
	}
	return answered;
}

static void serviceTimeout(void *data)
{
	(void)data;
	if (windows == 0)
		exit(0);
}

/* --- the program ----------------------------------------------------------------- */

static void usage(const char *prog)
{
	printf(_("usage: %s [FOLDER|FILE|URI]...\n\n"
		 "Waymaker's file manager: a window for each folder (the home without one).\n"), prog);
}

int main(int argc, char **argv)
{
	WMArray *folders = WMCreateArrayWithDestructor(4, wfree), *items = WMCreateArrayWithDestructor(4, wfree);
	Bool service = False;
	int i;

	if (WMRunServerAskpass(argc, argv))
		return 0;
	WMInitializeApplication("wmfiles", &argc, argv);
	WMReadDocumentThumbnails();	/* the covers of the documents libwdoc reads, drawn here */
	WMAddCatalogs(WMFilesCatalogs);
	/* after them: in the language of the session */
	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(argv[0]);
			return 0;
		}
	for (i = 1; i < argc; i++) {
		char *path;

		if (strcmp(argv[i], "--service") == 0) {
			service = True;
			continue;
		}
		if (strcmp(argv[i], "--user-folders") == 0) {
			onlyFolders = True;
			continue;
		}
		path = absolutePath(argv[i]);
		WMAddToArray(isFolder(path) ? folders : items, path);
	}
	WMSetUpUserDirectories();
	if (onlyFolders) {
		WMArray *other = WMUserDirectoryRenames();

		if (other == NULL)
			return 0;
		WMFreeArray(other);
	}
	if (!service && !onlyFolders && WMGetArrayItemCount(folders) == 0 && WMGetArrayItemCount(items) == 0)
		WMAddToArray(folders, wstrdup(wgethomedir()));

	bus = WMDBusOpenSession();
	if (bus && !WMDBusRequestName(bus, BUS_NAME)) {
		/* already running: it asks about the folders, the windows are its */
		Bool ok = (WMGetArrayItemCount(folders) == 0 || handOver("ShowFolders", folders)) &&
			  (WMGetArrayItemCount(items) == 0 || handOver("ShowItems", items));

		if (ok)
			return 0;
		/* it did not answer: on our own, without the bus */
		WMDBusClose(bus);
		bus = NULL;
	}
	if (bus)
		WMDBusRequestName(bus, FILE_MANAGER);	/* when no other file manager has it */

	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fprintf(stderr, "%s: no display\n", argv[0]);
		return 1;
	}
	{
		/* the theme's, else hicolor's (installed with wmfiles) */
		WMPixmap *icon = WMCreatePixmapFromIconName(scr, "wmfiles", APP_ICON);

		if (icon) {
			WMSetApplicationIconPixmap(scr, icon);
			WMReleasePixmap(icon);
		}
	}
	WMAddNotificationObserver(languageChanged, NULL, WMLanguageDidChangeNotification, NULL);
	showFolders(folders);
	showItems(items, False);
	if (onlyFolders)
		checkUserFolders(NULL, False);
	WMFreeArray(folders);
	WMFreeArray(items);
	if (bus) {
		busHandler = WMAddInputHandler(WMDBusFD(bus), WIReadMask, busReadable, NULL);
		if (WMDBusQueued(bus) > 0)
			busReadable(WMDBusFD(bus), WIReadMask, NULL);	/* the call that started us */
	}
	if (service)
		WMAddTimerHandler(SERVICE_WAIT_MS, serviceTimeout, NULL);
	else if (windows == 0 && !askingNames)
		return 0;
	WMScreenMainLoop(scr);
	return 0;
}
