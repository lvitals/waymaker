/*
 * wopenwith.c -- opening files: by their programs, the Open With panel, programs
 * and launchers run when asked; the icon of a program or of a window
 *
 * The programs that open the type of the files chosen (WDesktop.h's
 * WMApplicationsForMimeType: the default first), or every program shown
 * in the menus; the one chosen started with the files, and made the
 * default of the type when asked (WMSetDefaultApplicationForMimeType).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROW_ICON 24		/* the icon of a program in the list */
#define ROW_PAD 6		/* a row: its icon and this much above and below */
#define LIST_LETTERS 34		/* the list as wide as so many letters */
#define LIST_ROWS 8		/* and as tall as so many rows */

static const char *baseName(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash && slash[1] ? slash + 1 : path;
}

/* --- the icon of a program ---------------------------------------------------------- */

WMPixmap *WMCreatePixmapForApplication(WMScreen *scr, struct W_DesktopEntry *entry, int size)
{
	const char *name = entry ? WMDesktopEntryIcon(entry) : NULL;
	RImage *img, *scaled;
	WMPixmap *pix;

	if (name == NULL || *name == 0)
		return NULL;
	if (name[0] != '/')
		return WMCreatePixmapFromIconName(scr, name, size);
	/* a file of its own, not a name of the theme: fitted in size x size, its proportions kept */
	img = RLoadIconAtSize(name, size, size, NULL);
	if (img == NULL)
		return NULL;
	if (img->width > size || img->height > size || (img->width != size && img->height != size)) {
		int w = size, h = size;

		if (img->width > img->height)
			h = WMAX(1, img->height * size / img->width);
		else
			w = WMAX(1, img->width * size / img->height);
		scaled = RSmoothScaleImage(img, (unsigned)w, (unsigned)h);
		RReleaseImage(img);
		if ((img = scaled) == NULL)
			return NULL;
	}
	pix = WMCreatePixmapFromRImage(scr, img, 0);
	WMSetPixmapOutlined(pix, True);
	RReleaseImage(img);
	return pix;
}

/*
 * The icon of the program of a window by its app_id: its .desktop file's,
 * else the theme's of the app_id itself (as given, then in lower case: a
 * reverse-DNS app_id is often the icon's name in capitals)
 */
WMPixmap *WMCreatePixmapForAppId(WMScreen *scr, const char *appId, int size)
{
	WMDesktopEntry *entry;
	WMPixmap *pix = NULL;
	char *lower;
	size_t i;

	if (appId == NULL || *appId == 0)
		return NULL;
	entry = WMFindApplication(appId);
	if (entry)
		pix = WMCreatePixmapForApplication(scr, entry, size);
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(scr, appId, size);
	if (pix)
		return pix;
	lower = wstrdup(appId);
	for (i = 0; lower[i]; i++)
		lower[i] = (char)tolower((unsigned char)lower[i]);
	if (strcmp(lower, appId) != 0)
		pix = WMCreatePixmapFromIconName(scr, lower, size);
	wfree(lower);
	return pix;
}

/* --- a list of programs ---------------------------------------------------------------------- */

/* by its ID: the programs may be read again (WMRescanApplications) while the list shows */
typedef struct {
	char *id;
	WMPixmap *icon;	/* made when the row is first painted */
	Bool loaded;
} Row;

typedef struct {
	WMScreen *scr;
	WMWindow *win;
	WMList *list;
	WMButton *all, *always, *open;
	WMArray *recommended;	/* WMDesktopEntry*: those of the type, the default first */
	WMArray *rows;	/* Row* of the list, in its order */
	char *type;	/* the type of every file, NULL when they differ */
	WMArray *paths;
	Bool done, launched;
} OpenWith;

static void freeRow(void *data)
{
	Row *r = data;

	if (r->icon)
		WMReleasePixmap(r->icon);
	wfree(r->id);
	wfree(r);
}

static void paintRow(WMList *lPtr, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(lPtr);
	WMListItem *item = WMGetListItem(lPtr, index);
	Row *r = item ? item->clientData : NULL;
	WMFont *font = scr->normalFont;
	int x = rect->pos.x + ROW_PAD, h = (int)rect->size.height;

	if (r && !r->loaded) {
		r->loaded = True;
		r->icon = WMCreatePixmapForApplication(scr, WMFindApplication(r->id), ROW_ICON);
		if (r->icon == NULL)
			r->icon = WMCreatePixmapFromIconName(scr, "application-x-executable", ROW_ICON);
	}
	if (r && r->icon)
		WMPaintPixmap(p, r->icon, x, rect->pos.y + (h - ROW_ICON) / 2);
	x += ROW_ICON + ROW_PAD;
	if (text)
		WMPaintString(p, font, WMListItemTextColor(scr, state), x,
			      rect->pos.y + (h - (int)WMFontHeight(font)) / 2, text, -1);
	if (state & WLDSFocused)
		W_PaintFocusRect(p, rect->pos.x, rect->pos.y, rect->size.width, rect->size.height);
}

WMArray *WMCreateApplicationRows(void)
{
	return WMCreateArrayWithDestructor(32, freeRow);
}

void WMSetListShowsApplications(WMList *list)
{
	int fh = (int)WMFontHeight(WMWidgetScreen(list)->normalFont);

	WMSetListUserDrawProc(list, paintRow);
	WMSetListUserDrawItemHeight(list, (unsigned short)(WMAX(ROW_ICON, fh) + ROW_PAD));
}

void WMAddListApplication(WMList *list, WMArray *rows, WMDesktopEntry *e, const char *title)
{
	Row *r = wmalloc(sizeof(Row));
	WMListItem *item = WMAddListItem(list, title ? title : WMDesktopEntryName(e));

	r->id = wstrdup(WMDesktopEntryID(e));
	item->clientData = r;
	WMAddToArray(rows, r);
}

const char *WMApplicationRowID(WMArray *rows, int row)
{
	return row >= 0 && row < (int)WMGetArrayItemCount(rows) ? ((Row *)WMGetFromArray(rows, row))->id : NULL;
}

/* --- the panel ---------------------------------------------------------------------- */

static int byName(const void *a, const void *b)
{
	WMDesktopEntry *x = *(WMDesktopEntry *const *)a, *y = *(WMDesktopEntry *const *)b;

	return strcasecmp(WMDesktopEntryName(x), WMDesktopEntryName(y));
}

static void addRow(OpenWith *ow, WMDesktopEntry *e)
{
	WMAddListApplication(ow->list, ow->rows, e, NULL);
}

/* those of the type; with "every program", the others after them, by name */
static void fill(OpenWith *ow)
{
	WMArrayIterator iter;
	WMDesktopEntry *e;

	WMClearList(ow->list);
	WMEmptyArray(ow->rows);
	WM_ITERATE_ARRAY(ow->recommended, e, iter)
		addRow(ow, e);
	if (WMGetButtonSelected(ow->all)) {
		WMArray *others = WMCreateArray(64);

		WM_ITERATE_ARRAY(WMGetApplications(), e, iter)
			if (WMDesktopEntryShouldShow(e) && WMFindInArray(ow->recommended, NULL, e) == WM_NOTFOUND)
				WMAddToArray(others, e);
		WMSortArray(others, byName);
		WM_ITERATE_ARRAY(others, e, iter)
			addRow(ow, e);
		WMFreeArray(others);
	}
	if (WMGetArrayItemCount(ow->rows) > 0)
		WMSelectListItem(ow->list, 0);
	WMSetButtonEnabled(ow->open, WMGetArrayItemCount(ow->rows) > 0);
}

static void launch(OpenWith *ow)
{
	int row = WMGetListSelectedItemRow(ow->list), n = (int)WMGetArrayItemCount(ow->paths), i;
	const char *id = WMApplicationRowID(ow->rows, row);
	WMDesktopEntry *entry = id ? WMFindApplication(id) : NULL;
	char **files;

	if (entry == NULL)
		return;
	files = wmalloc(sizeof(char *) * (size_t)(n + 1));
	for (i = 0; i < n; i++)
		files[i] = WMGetFromArray(ow->paths, i);
	if (WMLaunchDesktopEntry(entry, files, n) < 0) {
		char *msg = wstrprintf(_("%s could not be started."), WMDesktopEntryName(entry));

		WMRunAlertPanelWithIconName(ow->scr, ow->win, "application-start-error", _("Open With"), msg, _("OK"), NULL,
					    NULL);
		wfree(msg);
	} else {
		ow->launched = True;
		if (ow->type && WMGetButtonSelected(ow->always) &&
		    !WMSetDefaultApplicationForMimeType(ow->type, WMDesktopEntryID(entry)))
			WMRunAlertPanelWithIconName(ow->scr, ow->win, "default-application-error", _("Open With"),
						    _("The program could not be made the default: the settings were not written."),
						    _("OK"), NULL, NULL);
		ow->done = True;
		WMBreakModalLoop(ow->scr);
	}
	wfree(files);
}

static void openClicked(WMWidget *w, void *data)
{
	(void)w;
	launch(data);
}

static void cancel(WMWidget *w, void *data)
{
	OpenWith *ow = data;

	(void)w;
	ow->done = True;
	WMBreakModalLoop(ow->scr);
}

static void allClicked(WMWidget *w, void *data)
{
	(void)w;
	fill(data);
}

static void keys(WMEvent *event, void *data)
{
	if (event->type == KeyPress && event->keysym == WK_Escape)
		cancel(NULL, data);
}

Bool WMRunOpenWithPanel(WMScreen *scr, WMWindow *owner, WMArray *paths)
{
	OpenWith ow;
	WMBox *content, *row;
	WMLabel *label;
	WMButton *cancelButton;
	WMFont *font = scr->normalFont;
	int i, n = paths ? (int)WMGetArrayItemCount(paths) : 0;
	char *text;

	if (n == 0)
		return False;
	memset(&ow, 0, sizeof(ow));
	ow.scr = scr;
	ow.paths = paths;
	ow.rows = WMCreateApplicationRows();
	/* the type of the files: one for all of them, else none to make a default of */
	ow.type = WMMimeTypeOfFile(WMGetFromArray(paths, 0));
	for (i = 1; i < n && ow.type; i++) {
		char *other = WMMimeTypeOfFile(WMGetFromArray(paths, i));

		if (strcmp(other, ow.type) != 0) {
			wfree(ow.type);
			ow.type = NULL;
		}
		wfree(other);
	}
	{
		char *first = WMMimeTypeOfFile(WMGetFromArray(paths, 0));

		ow.recommended = WMApplicationsForMimeType(first);
		wfree(first);
	}

	ow.win = owner ? WMCreatePanelForWindow(owner, "openWithPanel") : WMCreateWindow(scr, "openWithPanel");
	WMSetWindowTitle(ow.win, _("Open With"));
	content = WMCreateWindowBox(ow.win);

	label = WMCreateLabel(content);
	text = n == 1 ? wstrprintf(_("Open \"%s\" with:"), baseName(WMGetFromArray(paths, 0))) :
		wstrprintf(_("Open %d files with:"), n);
	WMSetLabelText(label, text);
	wfree(text);
	WMSetLabelWraps(label, True);
	WMAddBoxWidget(content, label, False, True);

	ow.list = WMCreateList(content);
	WMSetListShowsApplications(ow.list);
	WMSetListDoubleAction(ow.list, openClicked, &ow);
	WMSetWidgetPreferredSize(ow.list, (unsigned)WMLettersWidth(font, LIST_LETTERS),
				 (unsigned)(LIST_ROWS * (WMAX(ROW_ICON, (int)WMFontHeight(font)) + ROW_PAD)));
	WMAddBoxWidget(content, ow.list, True, True);

	ow.all = WMCreateButton(content, WBTSwitch);
	WMSetButtonText(ow.all, _("Show every program"));
	WMSetButtonAction(ow.all, allClicked, &ow);
	WMAddBoxWidget(content, ow.all, False, True);
	ow.always = WMCreateButton(content, WBTSwitch);
	text = ow.type ? wstrprintf(_("Always use it for files of type %s"), ow.type) :
		wstrdup(_("Always use it for files of this type"));
	WMSetButtonText(ow.always, text);
	wfree(text);
	WMSetButtonEnabled(ow.always, ow.type != NULL);
	WMAddBoxWidget(content, ow.always, False, True);

	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	cancelButton = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(cancelButton, _("Cancel"));
	WMSetButtonAction(cancelButton, cancel, &ow);
	WMAddBoxWidget(row, cancelButton, False, False);
	ow.open = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ow.open, _("Open"));
	WMSetButtonImageDefault(ow.open);
	WMSetButtonImagePosition(ow.open, WIPRight);
	WMSetButtonAction(ow.open, openClicked, &ow);
	WMSetButtonKeyEquivalent(ow.open, WK_Return, 0);
	WMAddBoxWidget(row, ow.open, False, False);
	WMAddBoxWidget(content, row, False, True);

	/* nothing for the type: every program at once */
	WMSetButtonSelected(ow.all, WMGetArrayItemCount(ow.recommended) == 0);
	fill(&ow);

	WMSetWindowCloseAction(ow.win, cancel, &ow);
	WMCreateEventHandler(WMWidgetView(ow.win), KeyPressMask, keys, &ow);
	WMRelayoutWindow(ow.win);
	WMRealizeWidget(ow.win);
	WMMapSubwidgets(ow.win);
	WMMapWidget(ow.win);
	WMSetFocusToWidget(ow.list);
	while (!ow.done)
		WMRunModalLoop(scr, WMWidgetView(ow.win));
	WMUnmapWidget(ow.win);
	WMDestroyWidget(ow.win);
	WMFreeArray(ow.rows);
	WMFreeArray(ow.recommended);
	wfree(ow.type);
	return ow.launched;
}

/* --- opening files ------------------------------------------------------------------ */

static Bool isExecutable(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0111) && access(path, X_OK) == 0;
}

static char *folderOf(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash == NULL ? wstrdup(".") : slash == path ? wstrdup("/") : wstrndup(path, (size_t)(slash - path));
}

static void cannotStart(WMScreen *scr, WMWindow *owner, const char *name)
{
	char *msg = wstrprintf(_("%s could not be started."), name);

	WMRunAlertPanelWithIconName(scr, owner, "application-start-error", _("Open"), msg, _("OK"), NULL, NULL);
	wfree(msg);
}

/* a launcher (.desktop file): its program started, or its link opened, when the person says so; False: not one */
static Bool openLauncher(WMScreen *scr, WMWindow *owner, const char *path)
{
	WMDesktopEntry *e = WMReadDesktopEntry(path, NULL);
	const char *type = e ? WMDesktopEntryType(e) : NULL;
	Bool handled = False;

	if (type && strcmp(type, "Application") == 0 && WMDesktopEntryExec(e)) {
		char *msg = wstrprintf(_("\"%s\" is a launcher of %s. Run it?"), baseName(path), WMDesktopEntryName(e));

		handled = True;
		if (WMRunAlertPanelWithIconName(scr, owner, "application-run", _("Run Launcher"), msg, _("Run"), _("Cancel"),
						NULL) == WAPRDefault &&
		    WMLaunchDesktopEntry(e, NULL, 0) < 0)
			cannotStart(scr, owner, WMDesktopEntryName(e));
		wfree(msg);
	} else if (type && strcmp(type, "Link") == 0) {
		const char *url = WMKeyFileString(WMDesktopEntryKeyFile(e), "Desktop Entry", "URL");
		const char *colon = url ? strchr(url, ':') : NULL;

		if (colon) {
			/* the program of its scheme (x-scheme-handler/https...) */
			char *scheme = wstrndup(url, (size_t)(colon - url)), *handler = wstrconcat("x-scheme-handler/", scheme);
			WMDesktopEntry *app = WMDefaultApplicationForMimeType(handler);
			char *files[2] = { (char *)url, NULL };

			handled = True;
			if (app == NULL || WMLaunchDesktopEntry(app, files, 1) < 0)
				cannotStart(scr, owner, url);
			wfree(scheme);
			wfree(handler);
		}
	}
	if (e)
		WMFreeDesktopEntry(e);
	return handled;
}

/* an executable file: run (a script: or shown) when the person says so; False: to be opened as a document */
static Bool openExecutable(WMScreen *scr, WMWindow *owner, const char *path, const char *type)
{
	char *argv[2] = { (char *)path, NULL }, *dir, *msg;
	int answer;

	if (!isExecutable(path))
		return False;
	if (WMMimeTypeIsA(type, "text/plain")) {
		msg = wstrprintf(_("\"%s\" is an executable text file. Run it, or display its contents?"), baseName(path));
		answer = WMRunAlertPanelWithIconName(scr, owner, "text-x-script-run", _("Run or Display"), msg, _("Run"),
						     _("Show Contents"), _("Cancel"));
		wfree(msg);
		if (answer == WAPRAlternate)
			return False;	/* displayed: opened by the program of its type */
	} else {
		msg = wstrprintf(_("\"%s\" is a program. Run it?"), baseName(path));
		answer = WMRunAlertPanelWithIconName(scr, owner, "application-run", _("Run Program"), msg, _("Run"),
						     _("Cancel"), NULL);
		wfree(msg);
	}
	if (answer == WAPRDefault) {
		dir = folderOf(path);
		if (WMLaunchCommand(argv, dir, False) < 0)
			cannotStart(scr, owner, baseName(path));
		wfree(dir);
	}
	return True;
}

Bool WMOpenURI(WMScreen *scr, WMWindow *owner, const char *uri)
{
	char *path = wpathfromfileuri(uri), *msg;
	const char *colon = strchr(uri, ':');
	WMDesktopEntry *app = NULL;

	if (path) {
		WMArray *paths = WMCreateArray(1);

		WMAddToArray(paths, path);
		WMOpenFiles(scr, owner, paths);
		WMFreeArray(paths);
		wfree(path);
		return True;
	}
	if (colon) {
		/* the program of its scheme (x-scheme-handler/https... in mimeapps.list) */
		char *scheme = wstrndup(uri, (size_t)(colon - uri)), *handler = wstrconcat("x-scheme-handler/", scheme);
		char *files[2] = { (char *)uri, NULL };

		app = WMDefaultApplicationForMimeType(handler);
		wfree(scheme);
		wfree(handler);
		if (app && WMLaunchDesktopEntry(app, files, 1) >= 0)
			return True;
	}
	msg = wstrprintf(app ? _("The program of %s could not be started.") : _("No program opens %s."), uri);
	WMRunAlertPanelWithIconName(scr, owner, "dialog-error", _("Open Link"), msg, _("OK"), NULL, NULL);
	wfree(msg);
	return False;
}

void WMOpenFiles(WMScreen *scr, WMWindow *owner, WMArray *paths)
{
	int n = paths ? (int)WMGetArrayItemCount(paths) : 0, i, j;
	WMDesktopEntry **apps = wmalloc(sizeof(WMDesktopEntry *) * (size_t)WMAX(1, n));
	Bool *done = wmalloc(sizeof(Bool) * (size_t)WMAX(1, n));

	for (i = 0; i < n; i++) {
		const char *path = WMGetFromArray(paths, i);
		char *type = WMMimeTypeOfFile(path);

		if (strcmp(type, "application/x-desktop") == 0 && openLauncher(scr, owner, path)) {
			done[i] = True;
		} else if (openExecutable(scr, owner, path, type)) {
			done[i] = True;
		} else if ((apps[i] = WMDefaultApplicationForMimeType(type)) == NULL) {
			/* no program for its type: one chosen (and made its default, if wished) */
			WMArray *one = WMCreateArray(1);

			WMAddToArray(one, (void *)path);
			WMRunOpenWithPanel(scr, owner, one);
			WMFreeArray(one);
			done[i] = True;
		}
		wfree(type);
	}
	/* those of one program given to it at once */
	for (i = 0; i < n; i++) {
		char **files;
		int count = 0;

		if (done[i])
			continue;
		files = wmalloc(sizeof(char *) * (size_t)(n + 1));
		for (j = i; j < n; j++)
			if (!done[j] && apps[j] == apps[i]) {
				files[count++] = WMGetFromArray(paths, j);
				done[j] = True;
			}
		if (WMLaunchDesktopEntry(apps[i], files, count) < 0)
			cannotStart(scr, owner, WMDesktopEntryName(apps[i]));
		wfree(files);
	}
	wfree(apps);
	wfree(done);
}
