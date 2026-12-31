/*
 * test_desktop.c -- desktop entries, the applications menu, icon themes,
 * SVG rendering and Window Maker menus, on a private data directory
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"
#include "WINGsP.h"

#include <WINGs/WDesktop.h>
#include <WINGs/WDockApps.h>
#include <WINGs/WBacklight.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char root[256];

static void writeFile(const char *rel, const char *text)
{
	char path[512];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void makeDir(const char *rel)
{
	char path[512];

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	mkdir(path, 0700);
}

static void setup(void)
{
	char path[512];

	snprintf(root, sizeof(root), "/tmp/wings-desktop-XXXXXX");
	if (mkdtemp(root) == NULL)
		return;
	makeDir("share");
	makeDir("share/applications");
	makeDir("share/applications/kde");
	makeDir("share/desktop-directories");
	makeDir("share/icons");
	makeDir("share/icons/testtheme");
	makeDir("share/icons/testtheme/16x16");
	makeDir("share/icons/testtheme/48x48");
	makeDir("share/icons/testtheme/scalable");
	makeDir("share/icons/hicolor");
	makeDir("share/icons/hicolor/scalable");
	writeFile("share/applications/editor.desktop",
		  "[Desktop Entry]\nType=Application\nName=Text Editor\nName[pt_BR]=Editor de Texto\n"
		  "Name[pt]=Editor\nComment=Edit\\sfiles\nIcon=accessories-text-editor\n"
		  "Exec=editor --new-window %F\nCategories=GTK;Utility;TextEditor;\nKeywords=text;plain;\n"
		  "StartupWMClass=EditorWin\n\n[Desktop Action new]\nName=New\nExec=editor --new\n");
	writeFile("share/applications/kde/painter.desktop",
		  "[Desktop Entry]\nType=Application\nName=Painter\nIcon=painter\n"
		  "Exec=\"/opt/my painter/paint\" --file=%f %i %c %%\nCategories=Graphics;Utility;\n");
	writeFile("share/applications/hidden.desktop",
		  "[Desktop Entry]\nType=Application\nName=Hidden\nExec=x\nNoDisplay=true\n");
	writeFile("share/applications/kdeonly.desktop",
		  "[Desktop Entry]\nType=Application\nName=KDE Only\nExec=x\nOnlyShowIn=KDE;\n");
	writeFile("share/applications/missing.desktop",
		  "[Desktop Entry]\nType=Application\nName=Missing\nExec=x\nTryExec=no-such-program-here\n");
	writeFile("share/applications/shell.desktop",
		  "[Desktop Entry]\nType=Application\nName=Shell Tool\nExec=top\nTerminal=true\n");
	writeFile("share/applications/printers.desktop",
		  "[Desktop Entry]\nType=Application\nName=Printers\nExec=printers\n"
		  "Categories=System;Settings;Printing;HardwareSettings;\n");
	writeFile("share/applications/monitor.desktop",
		  "[Desktop Entry]\nType=Application\nName=Monitor\nExec=monitor\nCategories=System;\n");
	writeFile("share/desktop-directories/Utility.directory",
		  "[Desktop Entry]\nType=Directory\nName=Accessories\nName[pt_BR]=Acessórios\nIcon=applications-utilities\n");
	writeFile("share/icons/testtheme/index.theme",
		  "[Icon Theme]\nName=Test\nInherits=hicolor\nDirectories=16x16,48x48,scalable\n\n"
		  "[16x16]\nSize=16\nContext=Applications\nType=Fixed\n\n[48x48]\nSize=48\nContext=Applications\nType=Fixed\n\n"
		  "[scalable]\nSize=48\nMinSize=8\nMaxSize=512\nType=Scalable\n");
	writeFile("share/icons/hicolor/index.theme",
		  "[Icon Theme]\nName=Hicolor\nDirectories=scalable\n\n[scalable]\nSize=48\nContext=Places\nMinSize=1\nMaxSize=512\nType=Scalable\n");
	/* icons: PNG for the fixed sizes, SVG for the scalable ones */
	{
		RImage *img = RCreateImage(16, 16, 1);
		RColor c = { 200, 0, 0, 255 };

		RClearImage(img, &c);
		snprintf(path, sizeof(path), "%s/share/icons/testtheme/16x16/accessories-text-editor.png", root);
		RSaveImage(img, path, "PNG");
		RReleaseImage(img);
		img = RCreateImage(48, 48, 1);
		c.red = 0;
		c.green = 200;
		RClearImage(img, &c);
		snprintf(path, sizeof(path), "%s/share/icons/testtheme/48x48/accessories-text-editor.png", root);
		RSaveImage(img, path, "PNG");
		RReleaseImage(img);
	}
	writeFile("share/icons/hicolor/scalable/painter.svg",
		  "<?xml version=\"1.0\"?>\n<!-- a test icon -->\n"
		  "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\" width=\"16\" height=\"16\">\n"
		  "<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\">"
		  "<stop offset=\"0\" stop-color=\"#0000ff\"/><stop offset=\"1\" stop-color=\"#ffffff\"/></linearGradient>"
		  "<style>.dot { fill: #ff0000 }</style></defs>\n"
		  "<rect x=\"0\" y=\"0\" width=\"16\" height=\"8\" fill=\"url(#g)\"/>\n"
		  "<circle class=\"dot\" cx=\"8\" cy=\"12\" r=\"3\"/>\n"
		  "<path d=\"M1 15 h 3 v-2 z\" fill=\"lime\" stroke=\"black\" stroke-width=\"0\"/>\n"
		  "<g opacity=\"0.5\"><rect x=\"12\" y=\"10\" width=\"4\" height=\"4\" fill=\"#000\"/></g>\n"
		  "</svg>\n");
	snprintf(path, sizeof(path), "%s/share", root);
	setenv("XDG_DATA_HOME", path, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
	setenv("HOME", root, 1);
	setenv("XDG_CONFIG_HOME", root, 1);
	setenv("XDG_CURRENT_DESKTOP", "Waymaker:GNOME", 1);
	setenv("LANG", "pt_BR.UTF-8", 1);
	unsetenv("LC_ALL");
	unsetenv("LC_MESSAGES");
	setenv("PATH", "/usr/bin:/bin", 1);
	setenv("WINGS_TEST_FONTS", "1", 1);	/* keep our XDG_DATA_HOME */
}

/* XDG_PICTURES_DIR from user-dirs.dirs, $HOME expanded; the fallback when missing */
static void testUserDirectory(void)
{
	char dir[256], file[300], *home = getenv("HOME") ? wstrdup(getenv("HOME")) : NULL;
	char *xdg = getenv("XDG_CONFIG_HOME") ? wstrdup(getenv("XDG_CONFIG_HOME")) : NULL, *p;
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/wings-userdirs-%ld", (long)getpid());
	snprintf(file, sizeof(file), "%s/user-dirs.dirs", dir);
	mkdir(dir, 0700);
	f = fopen(file, "w");
	CHECK(f != NULL);
	if (f) {
		fputs("# comment\nXDG_PICTURES_DIR=\"$HOME/Imagens\"\nXDG_MUSIC_DIR=\"/srv/music\"\n", f);
		fclose(f);
	}
	setenv("XDG_CONFIG_HOME", dir, 1);
	setenv("HOME", "/home/someone", 1);
	p = WMUserDirectory("PICTURES", "Pictures");
	CHECK_STR(p, "/home/someone/Imagens");
	wfree(p);
	p = WMUserDirectory("MUSIC", "Music");
	CHECK_STR(p, "/srv/music");
	wfree(p);
	p = WMUserDirectory("VIDEOS", "Videos");
	CHECK_STR(p, "/home/someone/Videos");
	wfree(p);
	unlink(file);
	rmdir(dir);
	if (xdg)
		setenv("XDG_CONFIG_HOME", xdg, 1);
	else
		unsetenv("XDG_CONFIG_HOME");
	if (home)
		setenv("HOME", home, 1);
	wfree(xdg);
	wfree(home);
}

/* the person's folders made in a language, renamed to another: the person's own names and files stay */
static void testUserDirectoryNames(void)
{
	char dir[256], file[300], text[2048] = "", *home = wstrdup(getenv("HOME")), *xdg = wstrdup(getenv("XDG_CONFIG_HOME"));
	char *lang = wstrdup(WMGetLanguage()), *p, *dirs = getenv("XDG_CONFIG_DIRS") ? wstrdup(getenv("XDG_CONFIG_DIRS")) : NULL;
	WMArray *renames, *failed;
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/wings-usernames-%ld", (long)getpid());
	mkdir(dir, 0700);
	setenv("HOME", dir, 1);
	setenv("XDG_CONFIG_HOME", dir, 1);
	setenv("XDG_CONFIG_DIRS", "/nonexistent", 1);
	WMSetLanguage("pt_BR");
	CHECK(WMSetUpUserDirectories());
	CHECK(!WMSetUpUserDirectories());	/* once */
	p = WMUserDirectory("DESKTOP", NULL);
	snprintf(file, sizeof(file), "%s/\xc3\x81rea de trabalho", dir);
	CHECK_STR(p, file);
	CHECK(access(p, F_OK) == 0);
	wfree(p);
	CHECK(WMUserDirectoryRenames() == NULL);	/* the same language */
	/* one of the person's own, one inside a folder, one whose new name is taken */
	snprintf(file, sizeof(file), "%s/Documentos/nota.txt", dir);
	if ((f = fopen(file, "w")) != NULL)
		fclose(f);
	snprintf(file, sizeof(file), "%s/Pictures", dir);
	mkdir(file, 0700);
	snprintf(file, sizeof(file), "%s/Pictures/a", dir);
	mkdir(file, 0700);
	snprintf(file, sizeof(file), "%s/Imagens/b", dir);
	mkdir(file, 0700);
	snprintf(file, sizeof(file), "%s/user-dirs.dirs", dir);
	if ((f = fopen(file, "a")) != NULL) {
		fputs("XDG_MUSIC_DIR=\"$HOME/Minhas\"\nXDG_NOTES_DIR=\"$HOME/Documentos/a\\$b\"\n", f);
		fclose(f);
	}
	if ((f = fopen(file, "r")) != NULL) {
		size_t n = fread(text, 1, sizeof(text) - 1, f);

		text[n] = 0;
		fclose(f);
	}
	if ((p = strstr(text, "XDG_MUSIC_DIR")) != NULL) {	/* the first one out: the person's */
		char *end = strchr(p, '\n') + 1;

		if ((f = fopen(file, "w")) != NULL) {
			fprintf(f, "%.*s%s", (int)(p - text), text, end);
			fclose(f);
		}
	}
	WMSetLanguage("en_US");
	renames = WMUserDirectoryRenames();
	CHECK(renames != NULL);
	if (renames) {
		CHECK_INT((int)WMGetArrayItemCount(renames), 6);	/* Downloads the same, the music the person's */
		failed = WMRenameUserDirectories(renames);
		CHECK_INT((int)WMGetArrayItemCount(failed), 1);	/* Pictures: both have files */
		WMFreeArray(failed);
		WMFreeArray(renames);
	}
	snprintf(file, sizeof(file), "%s/Documents/nota.txt", dir);
	CHECK(access(file, F_OK) == 0);
	snprintf(file, sizeof(file), "%s/Imagens/b", dir);
	CHECK(access(file, F_OK) == 0);
	p = WMUserDirectory("PICTURES", NULL);
	snprintf(file, sizeof(file), "%s/Imagens", dir);
	CHECK_STR(p, file);
	wfree(p);
	p = WMUserDirectory("MUSIC", NULL);
	snprintf(file, sizeof(file), "%s/Minhas", dir);
	CHECK_STR(p, file);
	wfree(p);
	p = WMUserDirectory("NOTES", NULL);
	snprintf(file, sizeof(file), "%s/Documents/a$b", dir);
	CHECK_STR(p, file);
	wfree(p);
	CHECK(WMUserDirectoryRenames() == NULL);	/* answered */
	/* back, the names kept */
	WMSetLanguage("ja");
	renames = WMUserDirectoryRenames();
	CHECK(renames != NULL);
	if (renames)
		WMFreeArray(renames);
	WMKeepUserDirectoryNames();
	CHECK(WMUserDirectoryRenames() == NULL);
	setenv("HOME", home, 1);
	setenv("XDG_CONFIG_HOME", xdg, 1);
	if (dirs)
		setenv("XDG_CONFIG_DIRS", dirs, 1);
	else
		unsetenv("XDG_CONFIG_DIRS");
	WMSetLanguage(*lang ? lang : "en");
	snprintf(text, sizeof(text), "rm -rf '%s'", dir);
	CHECK_INT(system(text), 0);
	wfree(lang);
	wfree(home);
	wfree(xdg);
	wfree(dirs);
}

static void testKeyFiles(void)
{
	WMDesktopEntry *e = WMFindApplication("editor.desktop");
	char **argv;
	char *files[] = { "/tmp/a b.txt", "/tmp/c.txt" };

	CHECK(e != NULL);
	if (e == NULL)
		return;
	/* the most specific language: pt_BR before pt */
	CHECK_STR(WMDesktopEntryName(e), "Editor de Texto");
	CHECK_STR(WMDesktopEntryComment(e), "Edit files");	/* \s */
	CHECK_STR(WMDesktopEntryCategories(e)[1], "Utility");
	CHECK_STR(WMDesktopEntryKeywords(e)[0], "text");
	CHECK_STR(WMKeyFileString(WMDesktopEntryKeyFile(e), "Desktop Action new", "Exec"), "editor --new");
	argv = WMDesktopEntryCommand(e, files, 2);
	CHECK_STR(argv[0], "editor");
	CHECK_STR(argv[1], "--new-window");
	CHECK_STR(argv[2], "/tmp/a b.txt");	/* %F: one argument per file, spaces kept */
	CHECK_STR(argv[3], "/tmp/c.txt");
	CHECK(argv[4] == NULL);
	WMFreeStringList(argv);
	/* quoting, %f inside an argument, %i, %c, %% */
	e = WMFindApplication("kde-painter.desktop");	/* subdirectories prefix the ID */
	CHECK(e != NULL);
	if (e) {
		argv = WMDesktopEntryCommand(e, files, 1);
		CHECK_STR(argv[0], "/opt/my painter/paint");
		CHECK_STR(argv[1], "--file=/tmp/a b.txt");
		CHECK_STR(argv[2], "--icon");
		CHECK_STR(argv[3], "painter");
		CHECK_STR(argv[4], "Painter");
		CHECK_STR(argv[5], "%");
		WMFreeStringList(argv);
	}
	/* by StartupWMClass and by a short app_id */
	CHECK(WMFindApplication("EditorWin") == WMFindApplication("editor.desktop"));
	CHECK(WMFindApplication("editor") == WMFindApplication("editor.desktop"));
}

static void testVisibilityAndMenu(void)
{
	WMArray *cats = WMGetApplicationCategories();
	int i, j, total = 0;
	Bool utility = False;

	CHECK(!WMDesktopEntryShouldShow(WMFindApplication("hidden.desktop")));
	CHECK(!WMDesktopEntryShouldShow(WMFindApplication("kdeonly.desktop")));	/* OnlyShowIn=KDE */
	CHECK(!WMDesktopEntryShouldShow(WMFindApplication("missing.desktop")));	/* TryExec */
	CHECK(WMDesktopEntryShouldShow(WMFindApplication("shell.desktop")));
	CHECK(WMDesktopEntryTerminal(WMFindApplication("shell.desktop")));
	for (i = 0; i < WMGetArrayItemCount(cats); i++) {
		WMAppCategory *c = WMGetFromArray(cats, i);

		total += WMGetArrayItemCount(c->entries);
		if (strcmp(c->category, "Utility") == 0) {
			utility = True;
			/* the name of the .directory file, localized; sorted entries */
			CHECK_STR(c->name, "Acessórios");
			CHECK_INT(WMGetArrayItemCount(c->entries), 2);
			CHECK_STR(WMDesktopEntryName(WMGetFromArray(c->entries, 0)), "Editor de Texto");
			CHECK_STR(WMDesktopEntryName(WMGetFromArray(c->entries, 1)), "Painter");
		}
		if (strcmp(c->category, "Settings") == 0) {	/* System and Settings: in Settings only */
			CHECK_INT(WMGetArrayItemCount(c->entries), 1);
			CHECK_STR(WMDesktopEntryName(WMGetFromArray(c->entries, 0)), "Printers");
		}
		if (strcmp(c->category, "System") == 0) {
			CHECK_INT(WMGetArrayItemCount(c->entries), 1);
			CHECK_STR(WMDesktopEntryName(WMGetFromArray(c->entries, 0)), "Monitor");
		}
		if (strcmp(c->category, "Other") == 0)
			for (j = 0; j < WMGetArrayItemCount(c->entries); j++)
				CHECK_STR(WMDesktopEntryName(WMGetFromArray(c->entries, j)), "Shell Tool");
	}
	CHECK(utility);
	/* Painter is in Graphics and Utility; Editor in Utility; Shell Tool in Other;
	 * Printers in Settings; Monitor in System */
	CHECK_INT(total, 6);
}

/* of several names, the one the theme in use draws, before one its parent has (even at the exact size) */
static void testChooseIconName(void)
{
	WMArray *names = WMCreateArrayWithDestructor(4, wfree);
	char *n;

	WMSetIconThemeName("testtheme");
	WMAddToArray(names, wstrdup("painter"));	/* only in hicolor, at any size */
	WMAddToArray(names, wstrdup("accessories-text-editor"));	/* testtheme's: 16 and 48 */
	n = WMChooseIconName(names, 48, 1);
	CHECK(n && strcmp(n, "accessories-text-editor") == 0);
	wfree(n);
	n = WMChooseIconName(names, 32, 1);	/* not 32 in testtheme: its closest still */
	CHECK(n && strcmp(n, "accessories-text-editor") == 0);
	wfree(n);
	WMDeleteFromArray(names, 1);
	WMInsertInArray(names, 0, wstrdup("no-such-icon-at-all"));
	n = WMChooseIconName(names, 32, 1);	/* none in the theme: the parent's */
	CHECK(n && strcmp(n, "painter") == 0);
	wfree(n);
	WMDeleteFromArray(names, 1);
	CHECK(WMChooseIconName(names, 32, 1) == NULL);
	WMFreeArray(names);
}

static void testIconTheme(void)
{
	char *f;

	WMSetIconThemeName("testtheme");
	/* the exact size, the closest, the parent theme, the generic fallback */
	f = WMFindIconFile("accessories-text-editor", 16, 1);
	CHECK(f && strstr(f, "16x16/accessories-text-editor.png"));
	free(f);
	f = WMFindIconFile("accessories-text-editor", 40, 1);
	CHECK(f && strstr(f, "48x48/accessories-text-editor.png"));
	free(f);
	f = WMFindIconFile("painter", 64, 1);
	CHECK(f && strstr(f, "hicolor/scalable/painter.svg"));
	free(f);
	f = WMFindIconFile("painter-symbolic-thing", 32, 1);	/* "painter-symbolic" -> "painter" */
	CHECK(f && strstr(f, "painter.svg"));
	free(f);
	CHECK(WMFindIconFile("no-such-icon", 16, 1) == NULL);
	/* an answer is remembered until the icons are forgotten (their folders changed): then found again */
	writeFile("share/icons/hicolor/scalable/no-such-icon.svg",
		  "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 4 4'><rect width='4' height='4'/></svg>");
	CHECK(WMFindIconFile("no-such-icon", 16, 1) == NULL);
	WMForgetIconThemes();
	WMSetIconThemeName("testtheme");
	f = WMFindIconFile("no-such-icon", 16, 1);
	CHECK(f && strstr(f, "hicolor/scalable/no-such-icon.svg"));
	free(f);
	{
		char gone[512];

		snprintf(gone, sizeof(gone), "%s/share/icons/hicolor/scalable/no-such-icon.svg", root);
		unlink(gone);
		WMForgetIconThemes();
		WMSetIconThemeName("testtheme");
		CHECK(WMFindIconFile("no-such-icon", 16, 1) == NULL);
	}
	/* another theme: its own answer, not the one remembered for this one */
	WMSetIconThemeName("hicolor");
	f = WMFindIconFile("accessories-text-editor", 16, 1);
	CHECK(f == NULL || strstr(f, "testtheme") == NULL);
	free(f);
	WMSetIconThemeName("testtheme");
	f = WMFindIconFile("accessories-text-editor", 16, 1);
	CHECK(f && strstr(f, "testtheme/16x16/accessories-text-editor.png"));
	free(f);
	/* the icons there are, for the icon chooser: by the Context of their directories, each once */
	{
		WMArray *a = WMListIconContexts();

		CHECK_INT(WMGetArrayItemCount(a), 2);
		CHECK_STR(WMGetFromArray(a, 0), "Applications");
		CHECK_STR(WMGetFromArray(a, 1), "Places");
		WMFreeArray(a);
		a = WMListIconNames("Applications");
		CHECK_INT(WMGetArrayItemCount(a), 1);
		CHECK_STR(WMGetFromArray(a, 0), "accessories-text-editor");
		WMFreeArray(a);
		a = WMListIconNames(NULL);	/* /usr/share/pixmaps too */
		{
			int i, found = 0;

			for (i = 0; i < WMGetArrayItemCount(a); i++)
				if (strcmp(WMGetFromArray(a, i), "painter") == 0 ||
				    strcmp(WMGetFromArray(a, i), "accessories-text-editor") == 0)
					found++;
			CHECK_INT(found, 2);
		}
		WMFreeArray(a);
		a = WMListIconNames("Places");
		CHECK_INT(WMGetArrayItemCount(a), 1);
		WMFreeArray(a);
	}
}

static void testSVG(void)
{
	char *f = WMFindIconFile("painter", 64, 1);
	RImage *img = f ? RLoadImageAtSize(f, 64, 64) : NULL;
	RColor c;

	free(f);
	CHECK(img != NULL);
	if (img == NULL)
		return;
	CHECK_INT(img->width, 64);
	CHECK_INT(img->height, 64);
	/* the gradient: blue at the left, white at the right */
	RGetPixel(img, 1, 10, &c);
	CHECK(c.blue > 200 && c.red < 30 && c.alpha == 255);
	RGetPixel(img, 62, 10, &c);
	CHECK(c.red > 220 && c.green > 220 && c.blue > 220);
	/* the class from the <style> sheet: a red dot */
	RGetPixel(img, 32, 48, &c);
	CHECK(c.red > 240 && c.green < 20 && c.alpha == 255);
	/* transparent where nothing is drawn; antialiased edge of the circle */
	RGetPixel(img, 20, 60, &c);
	CHECK_INT(c.alpha, 0);
	/* the half transparent group */
	RGetPixel(img, 56, 48, &c);
	CHECK(c.alpha > 100 && c.alpha < 150);
	RReleaseImage(img);
}

static int picked;

/* the chosen entry blinks before it runs (Window Maker's MENU_BLINK): the timers run */
static void waitTimers(int ms)
{
	struct timespec t0, t;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	do {
		WMProcessEvents(tScreen, 10);
		clock_gettime(CLOCK_MONOTONIC, &t);
	} while ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000 < ms);
}

static void pickAction(void *item, void *data)
{
	(void)item;
	picked = (int)(intptr_t)data;
}

static void motionAt(WMMenu *m, int x, int y, int type)
{
	WMEvent ev;
	WMPoint p = WMGetViewScreenPosition(WMGetMenuView(m));

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMGetMenuView(m);
	ev.x = x;
	ev.y = y;
	ev.x_root = p.x + x;
	ev.y_root = p.y + y;
	ev.button = type == MotionNotify ? 0 : Button1;
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
}

static WMMenu *edSelMenu, *edFrom, *edTo;
static int edSelIndex = -2, edIndex, edAt, edMoves;
static WMMenu *edRebuild;	/* set: a move makes the menus again and chooses the entry, as WPrefs does */

static void editorSelected(WMMenuEditor *e, WMMenu *menu, int index, void *data)
{
	(void)e;
	(void)data;
	edSelMenu = menu;
	edSelIndex = index;
}

static void editorMoved(WMMenuEditor *e, WMMenu *from, int index, WMMenu *to, int at, void *data)
{
	(void)e;
	(void)data;
	edFrom = from;
	edIndex = index;
	edTo = to;
	edAt = at;
	edMoves++;
	if (edRebuild) {
		WMSetMenuEditorMenu(e, edRebuild);
		WMMenuEditorSelect(e, from, index);
	}
}

static WMMenu *edRefused;	/* a menu that takes nothing dragged */

static Bool editorTakes(WMMenuEditor *e, WMMenu *from, int index, WMMenu *to, void *data)
{
	(void)e;
	(void)from;
	(void)index;
	(void)data;
	return to != edRefused;
}

/* WMMenuEditor: the menus drawn as on the screen, chosen, opened and moved by dragging */
static void testMenuEditor(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "editor");
	WMMenuEditor *ed = WMCreateMenuEditor(win);
	WMMenu *root = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub");
	WMFont *bold = WMDefaultBoldSystemFont(tScreen), *normal = WMDefaultSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, ih = (int)WMFontHeight(normal) + 6, sx = 8 + 110 + 2, sy;

	WMReleaseFont(bold);
	WMReleaseFont(normal);
	WMResizeWidget(win, 500, 400);
	WMResizeWidget(ed, 500, 400);
	WMAddMenuItem(sub, "X", NULL, NULL);
	WMAddMenuItem(sub, "Y", NULL, NULL);
	WMAddMenuItem(root, "A", NULL, NULL);
	WMAddMenuItem(root, "B", NULL, NULL);
	WMAddMenuSubmenu(root, "Sub", sub);
	WMAddMenuItem(root, "C", NULL, NULL);
	WMSetMenuEditorSelectAction(ed, editorSelected, NULL);
	WMSetMenuEditorMoveAction(ed, editorMoved, NULL);
	WMSetMenuEditorMenu(ed, root);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	/* drawn as a menu: its title bar black (the classic look, no theme here), at the margin */
	CHECK_INT(tPixel(ed, 8 + 3, 8 + 3), BLACK);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 1);
	/* a click chooses an entry */
	tClick(ed, 20, 8 + th + ih + ih / 2);
	CHECK(edSelMenu == root);
	CHECK_INT(edSelIndex, 1);
	/* the entry with a submenu opens it, beside the menu, its title level with the entry */
	tClick(ed, 20, 8 + th + 2 * ih + ih / 2);
	CHECK_INT(edSelIndex, 2);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 2);
	sy = 8 + 2 * ih;
	CHECK_INT(tPixel(ed, sx + 3, sy + 3), BLACK);
	/* the title chosen: index -1 */
	tClick(ed, sx + 20, sy + 3);
	CHECK(edSelMenu == sub);
	CHECK_INT(edSelIndex, -1);
	/* A dragged between X and Y of the submenu */
	edMoves = 0;
	tDrag(ed, 20, 8 + th + ih / 2, sx + 20, sy + th + ih - 1);
	CHECK_INT(edMoves, 1);
	CHECK(edFrom == root && edTo == sub);
	CHECK_INT(edIndex, 0);
	CHECK_INT(edAt, 1);
	/* C dragged onto the root's title: its top */
	tDrag(ed, 20, 8 + th + 3 * ih + ih / 2, 20, 8 + 3);
	CHECK_INT(edMoves, 2);
	CHECK(edFrom == root && edTo == root);
	CHECK_INT(edIndex, 3);
	CHECK_INT(edAt, 0);
	/* B dragged where it is: no move */
	tDrag(ed, 20, 8 + th + ih + ih / 2, 24, 8 + th + ih + ih - 2);
	CHECK_INT(edMoves, 2);
	/* carried away from the menus: a copy follows the pointer, its place hollow; let go there, no move */
	{
		int by = 8 + th + ih + ih / 2, gx = 300 - 12 + 14, gy = 300 - ih / 2;
		unsigned long place = tPixel(ed, 60, by), back = tPixel(ed, gx + 20, gy + ih / 2);

		tPress(ed, 20, by, Button1);
		tMotion(ed, 160, 200, Button1Mask);
		tMotion(ed, 300, 300, Button1Mask);
		WMFlushScreen(tScreen);
		CHECK(tPixel(ed, gx + 20, gy + ih / 2) != back);	/* the copy */
		CHECK(tPixel(ed, 60, by) != place);	/* the hollow place */
		tRelease(ed, 300, 300, Button1);
		WMFlushScreen(tScreen);
		CHECK_INT(edMoves, 2);
		CHECK_INT(tPixel(ed, gx + 20, gy + ih / 2), back);	/* the copy gone */
		CHECK_INT(tPixel(ed, 60, by), place);
	}
	/* an entry with a submenu: pressed, it does not open (a drag may start); a click opens it */
	WMSetMenuEditorMenu(ed, root);
	tPress(ed, 20, 8 + th + 2 * ih + ih / 2, Button1);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 1);
	tRelease(ed, 20, 8 + th + 2 * ih + ih / 2, Button1);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 2);
	/* dragged, and chosen again in the menus made again: its submenu stays closed */
	WMSetMenuEditorMenu(ed, root);
	edRebuild = root;
	tDrag(ed, 20, 8 + th + 2 * ih + ih / 2, 20, 8 + th + 4 * ih - 2);
	edRebuild = NULL;
	CHECK_INT(edMoves, 3);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 1);
	CHECK_INT(WMGetMenuEditorSelectedIndex(ed), 2);
	/* a menu that does not take the entry: dimmed while it is carried, nothing dropped in it */
	WMSetMenuEditorAcceptAction(ed, editorTakes, NULL);
	edRefused = sub;
	WMSetMenuEditorMenu(ed, root);
	tClick(ed, 20, 8 + th + 2 * ih + ih / 2);	/* Sub opened */
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 2);
	{
		int ay = 8 + th + ih / 2, xy = sy + th + ih / 2;
		unsigned long subEntry = tPixel(ed, sx + 60, xy), subTitle = tPixel(ed, sx + 60, sy + 3);
		unsigned long rootEntry = tPixel(ed, 60, 8 + th + 3 * ih + ih / 2);

		tPress(ed, 20, ay, Button1);
		tMotion(ed, 20, ay + 20, Button1Mask);
		tMotion(ed, sx + 20, xy + ih / 2 - 1, Button1Mask);
		WMFlushScreen(tScreen);
		CHECK(tPixel(ed, sx + 60, xy) != subEntry);	/* Sub dimmed */
		CHECK(tPixel(ed, sx + 60, sy + 3) != subTitle);
		CHECK_INT(tPixel(ed, 60, 8 + th + 3 * ih + ih / 2), rootEntry);	/* C, in the root, lit */
		tRelease(ed, sx + 20, xy + ih / 2 - 1, Button1);
		WMFlushScreen(tScreen);
		CHECK_INT(edMoves, 3);	/* not moved */
		CHECK_INT(tPixel(ed, sx + 60, xy), subEntry);
	}
	WMSetMenuEditorAcceptAction(ed, NULL, NULL);
	edRefused = NULL;
	/* smaller than its menus: the wheel scrolls them (Shift: sideways), the scrollers over them */
	WMSetMenuEditorMenu(ed, root);
	WMResizeWidget(ed, 90, 60);
	WMFlushScreen(tScreen);
	CHECK_INT(tPixel(ed, 8 + 3, 8 + 3), BLACK);
	tSend(ed, ButtonPress, 30, 30, Button5, 0);
	tSend(ed, ButtonRelease, 30, 30, Button5, 0);
	WMFlushScreen(tScreen);
	CHECK(tPixel(ed, 8 + 3, 8 + 3) != BLACK);	/* the title went up */
	tSend(ed, ButtonPress, 30, 30, Button4, 0);
	tSend(ed, ButtonPress, 30, 30, Button4, ShiftMask);
	WMFlushScreen(tScreen);
	CHECK_INT(tPixel(ed, 8 + 3, 8 + 3), BLACK);	/* back */
	CHECK(tPixel(ed, 3, 8 + 3) != BLACK);	/* the margin at its left */
	tSend(ed, ButtonPress, 30, 30, Button5, ShiftMask);
	WMFlushScreen(tScreen);
	CHECK_INT(tPixel(ed, 3, 8 + 3), BLACK);	/* moved left: its title over the margin */
	WMResizeWidget(ed, 500, 400);
	/* a long submenu scrolled to its end: a click on its last entry chooses it and leaves it there */
	{
		WMMenu *top = WMCreateMenu(tScreen, "Top"), *longMenu = WMCreateMenu(tScreen, "Long");
		char t[16];
		int i, y;

		for (i = 0; i < 20; i++) {
			snprintf(t, sizeof(t), "Item %d", i);
			WMAddMenuItem(longMenu, t, NULL, NULL);
		}
		WMAddMenuSubmenu(top, "Long", longMenu);
		WMSetMenuEditorMenu(ed, top);
		WMResizeWidget(ed, 300, 150);
		tClick(ed, 20, 8 + th + ih / 2);	/* opens Long beside it */
		CHECK_INT(WMGetMenuEditorOpenCount(ed), 2);
		for (i = 0; i < 20; i++)
			tSend(ed, ButtonPress, sx + 20, 60, Button5, 0);
		y = 150 - 8 - ih / 2;	/* the last entry, at the bottom of the editor */
		tClick(ed, sx + 20, y);
		CHECK(edSelMenu == longMenu);
		CHECK_INT(edSelIndex, 19);
		tClick(ed, sx + 20, y);	/* still under the pointer */
		CHECK_INT(edSelIndex, 19);
		/* chosen by the program: scrolled to it */
		WMMenuEditorSelect(ed, longMenu, 0);
		tClick(ed, sx + 20, 8 + th + ih / 2);
		CHECK_INT(edSelIndex, 0);
		WMResizeWidget(ed, 500, 400);
		WMSetMenuEditorMenu(ed, root);
		WMDestroyMenu(top);
	}
	/* the program chooses: the chain to it opened */
	WMSetMenuEditorMenu(ed, root);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 1);
	WMMenuEditorSelect(ed, sub, 1);
	CHECK_INT(WMGetMenuEditorOpenCount(ed), 2);
	CHECK(WMGetMenuEditorSelectedMenu(ed) == sub);
	CHECK_INT(WMGetMenuEditorSelectedIndex(ed), 1);
	/* a new menu set before the old one goes */
	{
		WMMenu *other = WMCreateMenu(tScreen, "Other");

		WMAddMenuItem(other, "Z", NULL, NULL);
		WMSetMenuEditorMenu(ed, other);
		WMDestroyMenu(root);
		WMFlushScreen(tScreen);
		CHECK_INT(WMGetMenuEditorOpenCount(ed), 1);
		WMDestroyWidget(win);
		WMDestroyMenu(other);
	}
}

static void testMenu(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menu");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub");
	WMMenuItem *it;
	int th;

	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(sub, "Leaf", pickAction, (void *)(intptr_t)7);
	it = WMAddMenuSubmenu(menu, "Open", sub);
	CHECK(WMSetMenuItemIconName(menu, it, "accessories-text-editor"));	/* PNG of the theme */
	it = WMAddMenuItem(menu, "Painter", pickAction, (void *)(intptr_t)3);
	CHECK(WMSetMenuItemIconName(menu, it, "painter"));	/* SVG */
	WMAddMenuSeparator(menu);
	WMAddMenuItem(menu, "Quit", pickAction, (void *)(intptr_t)9);
	CHECK_INT(WMGetMenuItemCount(menu), 4);
	WMPopUpMenu(menu, win, 300, 200);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(menu));
	{
		WMFont *bold = WMDefaultBoldSystemFont(tScreen);

		th = (int)WMFontHeight(bold) + 6;
		WMReleaseFont(bold);
	}
	/* the title bar is black, the first entry gray */
	CHECK_INT(WMHeadlessPixel(W_ViewSurface(WMGetMenuView(menu)), 3, 3) & 0xffffff, 0);
	CHECK_INT(WMHeadlessPixel(W_ViewSurface(WMGetMenuView(menu)), 60, th + 6) & 0xffffff, GRAY);
	/* the pointer over "Open" shows the submenu to the right */
	motionAt(menu, 40, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	CHECK(WMGetViewScreenPosition(WMGetMenuView(sub)).x >= 300 + (int)WMGetViewSize(WMGetMenuView(menu)).width - 2);
	/* a click on the leaf runs its action and closes the chain */
	motionAt(sub, 20, th + 5, MotionNotify);
	motionAt(sub, 20, th + 5, ButtonRelease);
	waitTimers(400);
	CHECK_INT(picked, 7);
	CHECK(!WMIsMenuVisible(menu));
	CHECK(!WMIsMenuVisible(sub));
	WMDestroyMenu(menu);	/* the submenu with it */
	WMDestroyWidget(win);
}

/*
 * The menus of a window whose zoom changed (large text turned on): as
 * large as the window, also one shown before at another zoom; the entry clicked is the one under the
 * pointer; one opened at the right edge stays whole on the screen.
 */
static void testMenuZoomChanged(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menu-zoom");
	WMMenu *menu = WMCreateMenu(tScreen, "Zoom");
	WMSurface *s;
	WMSize size;
	int y;

	WMResizeWidget(win, 200, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(menu, "One", pickAction, (void *)(intptr_t)1);
	WMAddMenuItem(menu, "Two", pickAction, (void *)(intptr_t)2);
	WMAddMenuItem(menu, "Three", pickAction, (void *)(intptr_t)3);
	WMAddMenuItem(menu, "Four", pickAction, (void *)(intptr_t)4);
	WMPopUpMenu(menu, win, 100, 100);
	WMFlushScreen(tScreen);
	picked = 0;
	motionAt(menu, 20, W_MenuItemTop(menu, 0) + 2, MotionNotify);
	motionAt(menu, 20, W_MenuItemTop(menu, 0) + 2, ButtonRelease);
	waitTimers(400);
	CHECK_INT(picked, 1);
	CHECK(!WMIsMenuVisible(menu));

	WMSetWindowZoomResizesWindow(win, True);
	WMSetWindowZoom(win, 2.0);
	WMPopUpMenu(menu, win, 100, 100);
	WMFlushScreen(tScreen);
	s = W_ViewSurface(WMGetMenuView(menu));
	size = WMGetViewSize(WMGetMenuView(menu));
	CHECK(s != NULL);
	if (s) {
		CHECK_INT(s->width, 2 * size.width);
		CHECK_INT(s->height, 2 * size.height);
	}
	/* the middle of the third entry, in the pixels of the surface */
	y = 2 * (W_MenuItemTop(menu, 2) + W_MenuItemHeight(menu, 2) / 2);
	picked = 0;
	motionAt(menu, 20, y, MotionNotify);
	motionAt(menu, 20, y, ButtonRelease);
	waitTimers(400);
	CHECK_INT(picked, 3);

	/* at the right edge: moved in by its size on the screen */
	WMPopUpMenu(menu, win, 790, 100);
	WMFlushScreen(tScreen);
	if (s)
		CHECK(WMGetViewScreenPosition(WMGetMenuView(menu)).x + (int)s->width <= 800);

	/* opened low (a click at the foot of a window): over the point, its foot at the pointer, not
	 * moved up only until it fits (its top far from the pointer) */
	{
		WMRect area = WMGetScreenAreaAt(tScreen, 100, 100);
		int low = area.pos.y + (int)area.size.height - 5;

		WMPopUpMenu(menu, win, 100, low);
		WMFlushScreen(tScreen);
		if (s)
			CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(menu)).y + (int)s->height, low);
	}
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/* the entries as Shift is held: "Delete for Good" (wider) while it is, "Trash" else */
static void shiftFill(WMMenu *menu, void *data)
{
	(void)data;
	WMRemoveAllMenuItems(menu);
	WMAddMenuItem(menu, "Open", pickAction, (void *)(intptr_t)1);
	if (WMGetMenuModifiers(menu) & ShiftMask)
		WMAddMenuItem(menu, "Delete for Good, Wider Than the Others", pickAction, (void *)(intptr_t)3);
	else
		WMAddMenuItem(menu, "Trash", pickAction, (void *)(intptr_t)2);
}

static void menuModifierKey(WMMenu *m, int type, unsigned keysym)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMGetMenuView(m);
	ev.keysym = keysym;
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
}

/*
 * A menu made again as Shift is pressed and let go while it is open (one
 * entry turned into another, its width kept), opened with Shift held from
 * the click; the entry under the pointer is the one run.
 */
static void testMenuModifiers(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menu-shift");
	WMMenu *menu = WMCreateMenu(tScreen, NULL);
	unsigned width;
	int y;

	WMResizeWidget(win, 200, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMSetMenuFillAction(menu, shiftFill, NULL);
	WMSetMenuRefillsOnModifiers(menu, True);
	WMPopUpMenu(menu, win, 100, 100);
	WMFlushScreen(tScreen);
	CHECK_STR(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 1)), "Trash");
	/* as wide already as with the longer entry */
	width = WMGetViewSize(WMGetMenuView(menu)).width;
	menuModifierKey(menu, KeyPress, WK_Shift_L);
	CHECK_INT(WMGetViewSize(WMGetMenuView(menu)).width, width);
	CHECK_INT(WMGetMenuModifiers(menu), ShiftMask);
	CHECK_INT(WMGetMenuItemCount(menu), 2);
	CHECK_STR(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 1)), "Delete for Good, Wider Than the Others");
	CHECK(WMIsMenuVisible(menu));
	menuModifierKey(menu, KeyRelease, WK_Shift_L);
	CHECK_STR(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 1)), "Trash");
	CHECK_INT(WMGetViewSize(WMGetMenuView(menu)).width, width);
	/* Shift again: the entry chosen is the one shown */
	menuModifierKey(menu, KeyPress, WK_Shift_R);
	y = W_MenuItemTop(menu, 1) + 2;
	picked = 0;
	motionAt(menu, 20, y, MotionNotify);
	motionAt(menu, 20, y, ButtonRelease);
	waitTimers(400);
	CHECK_INT(picked, 3);
	CHECK(!WMIsMenuVisible(menu));

	/* opened with Shift held (the click's): made with it at once */
	WMSetMenuModifiers(menu, ShiftMask);
	WMPopUpMenu(menu, win, 100, 100);
	WMFlushScreen(tScreen);
	CHECK_STR(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 1)), "Delete for Good, Wider Than the Others");
	WMCloseMenu(menu);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

static void sendTo(WMView *v, int type, int x, int y)
{
	WMEvent ev;
	WMPoint p = WMGetViewScreenPosition(v);

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = v;
	ev.x = x;
	ev.y = y;
	ev.x_root = p.x + x;
	ev.y_root = p.y + y;
	ev.button = type == MotionNotify ? 0 : Button1;
	ev.state = type == ButtonPress ? 0 : Button1Mask;
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
}

/* the mapped torn off menu surface, if any */
static WMSurface *tornSurface(void)
{
	WMBackend *b = WMScreenBackend(tScreen);
	int i;

	for (i = 0; i < WMHeadlessSurfaceCount(b); i++) {
		WMSurface *s = WMHeadlessGetSurface(b, i);

		if (s->kind == WMSurfaceMenu && s->mapped)
			return s;
	}
	return NULL;
}

static void testTearOff(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "tear");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub");
	WMSurface *torn;
	WMPoint before, after;
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, i;

	WMReleaseFont(bold);
	picked = 0;
	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(sub, "Leaf", pickAction, (void *)(intptr_t)5);
	WMAddMenuSubmenu(menu, "Open", sub);
	WMPopUpMenu(menu, win, 300, 200);
	WMFlushScreen(tScreen);
	motionAt(menu, 40, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	CHECK(tornSurface() == NULL);
	/* dragging the title of the submenu tears it off */
	before = WMGetViewScreenPosition(WMGetMenuView(sub));
	sendTo(WMGetMenuView(sub), ButtonPress, 10, 4);
	sendTo(WMGetMenuView(sub), MotionNotify, 10 + 40, 4 + 30);
	torn = tornSurface();
	CHECK(torn != NULL);
	CHECK(!WMIsMenuVisible(menu));
	CHECK(!WMIsMenuVisible(sub));
	if (torn == NULL)
		return;
	/* it follows the pointer while the button is held */
	sendTo(WMGetMenuView(sub), MotionNotify, 10 + 60, 4 + 50);
	after = WMGetViewScreenPosition(torn->view);
	CHECK_INT(after.x, before.x + 60);
	CHECK_INT(after.y, before.y + 50);
	sendTo(WMGetMenuView(sub), ButtonRelease, 10 + 60, 4 + 50);
	/* the title of the copy carries a close button; the title stays black */
	CHECK_INT(WMHeadlessPixel(torn, 3, 3) & 0xffffff, 0);
	/* picking an entry runs it and keeps the menu */
	sendTo(torn->view, MotionNotify, 20, th + 5);
	sendTo(torn->view, ButtonRelease, 20, th + 5);
	waitTimers(400);
	CHECK_INT(picked, 5);
	CHECK(tornSurface() == torn);
	/* dragging the title of a torn menu moves it */
	before = WMGetViewScreenPosition(torn->view);
	sendTo(torn->view, ButtonPress, 10, 4);
	sendTo(torn->view, MotionNotify, 30, 14);
	sendTo(torn->view, ButtonRelease, 30, 14);
	after = WMGetViewScreenPosition(torn->view);
	CHECK_INT(after.x, before.x + 20);
	CHECK_INT(after.y, before.y + 10);
	/* the round close button: its x shows with the pointer over it, not beside it nor once it left */
	{
		WMUserDefaults *ud = WMGetStandardUserDefaults();
		int size = th - 6, cx = (int)torn->width - 4 - size / 2, cy = 3 + size / 2;
		uint32_t plain;

		WMSetUDStringForKey(ud, "modern", "TitleBarStyle");
		WMReloadDecorationStyle(tScreen);
		WMRedisplayView(torn->view);
		sendTo(torn->view, MotionNotify, 10, 4);
		plain = WMHeadlessPixel(torn, cx, cy);
		sendTo(torn->view, MotionNotify, cx, cy);
		CHECK(WMHeadlessPixel(torn, cx, cy) != plain);
		sendTo(torn->view, MotionNotify, 10, 4);
		CHECK_INT(WMHeadlessPixel(torn, cx, cy), plain);
		sendTo(torn->view, MotionNotify, cx, cy);
		CHECK(WMHeadlessPixel(torn, cx, cy) != plain);
		sendTo(torn->view, LeaveNotify, -5, cy);
		CHECK_INT(WMHeadlessPixel(torn, cx, cy), plain);
		WMRemoveUDObjectForKey(ud, "TitleBarStyle");
		WMReloadDecorationStyle(tScreen);
	}
	/* the close button removes it: pushed in while held, closed at the release */
	sendTo(torn->view, ButtonPress, (int)torn->width - 8, th / 2);
	CHECK(tornSurface() == torn);
	sendTo(torn->view, ButtonRelease, (int)torn->width - 8, th / 2);
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 5);	/* idle handlers run when the loop may wait */
	CHECK(tornSurface() == NULL);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/*
 * The release of a tear-off drag lost (the compositor moved the copy), then
 * the copy closed: the menu it came from, opened again, must not reach the
 * freed copy, and its entries work.
 */
static void testTearOffReleaseLost(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "lost");
	WMMenu *menu = WMCreateMenu(tScreen, "Root");
	WMSurface *torn;
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, i;

	WMReleaseFont(bold);
	picked = 0;
	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(menu, "Leaf", pickAction, (void *)(intptr_t)7);
	WMPopUpMenu(menu, win, 300, 200);
	WMFlushScreen(tScreen);
	sendTo(WMGetMenuView(menu), ButtonPress, 10, 4);
	sendTo(WMGetMenuView(menu), MotionNotify, 10 + 40, 4 + 30);
	torn = tornSurface();
	CHECK(torn != NULL);
	if (torn == NULL)
		return;
	/* no release back on the menu: the copy is closed by its button */
	sendTo(torn->view, ButtonPress, (int)torn->width - 8, th / 2);
	sendTo(torn->view, ButtonRelease, (int)torn->width - 8, th / 2);
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 5);
	CHECK(tornSurface() == NULL);
	WMPopUpMenu(menu, win, 300, 200);
	WMFlushScreen(tScreen);
	motionAt(menu, 20, th + 5, MotionNotify);
	motionAt(menu, 20, th + 5, ButtonRelease);
	waitTimers(400);
	CHECK_INT(picked, 7);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/*
 * A torn off menu moved with its submenu open, by its title or by the
 * compositor (WMMoveView, as the embedded backend does): the submenu, and
 * the submenu of that one, go with it.
 */
static void testTornMenuMovesSubmenus(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "moving");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub"),
		*deep = WMCreateMenu(tScreen, "Deep"), *copy;
	WMPoint m0, s0, d0, m1, s1, d1;
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6;

	WMReleaseFont(bold);
	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(deep, "Leaf", NULL, NULL);
	WMAddMenuSubmenu(sub, "Deeper", deep);
	WMAddMenuSubmenu(menu, "Open", sub);
	copy = WMTearOffMenu(menu, 100, 100);
	CHECK(copy != NULL);
	if (copy == NULL)
		return;
	WMFlushScreen(tScreen);
	motionAt(copy, 40, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	motionAt(sub, 40, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(deep));
	m0 = WMGetViewScreenPosition(WMGetMenuView(copy));
	s0 = WMGetViewScreenPosition(WMGetMenuView(sub));
	d0 = WMGetViewScreenPosition(WMGetMenuView(deep));
	/* moved by the compositor */
	WMMoveView(WMGetMenuView(copy), m0.x + 70, m0.y + 40);
	m1 = WMGetViewScreenPosition(WMGetMenuView(copy));
	s1 = WMGetViewScreenPosition(WMGetMenuView(sub));
	d1 = WMGetViewScreenPosition(WMGetMenuView(deep));
	CHECK_INT(m1.x - m0.x, 70);
	CHECK_INT(s1.x - s0.x, 70);
	CHECK_INT(s1.y - s0.y, 40);
	CHECK_INT(d1.x - d0.x, 70);
	CHECK_INT(d1.y - d0.y, 40);
	CHECK(WMIsMenuVisible(sub));
	/* dragged by its title (the toolkit moves it) */
	sendTo(WMGetMenuView(copy), ButtonPress, 10, 4);
	sendTo(WMGetMenuView(copy), MotionNotify, 10 - 30, 4 + 20);
	sendTo(WMGetMenuView(copy), ButtonRelease, 10 - 30, 4 + 20);
	if (WMIsMenuVisible(sub)) {
		WMPoint s2 = WMGetViewScreenPosition(WMGetMenuView(sub)),
			m2 = WMGetViewScreenPosition(WMGetMenuView(copy));

		CHECK_INT(s2.x - s1.x, m2.x - m1.x);
		CHECK_INT(s2.y - s1.y, m2.y - m1.y);
	}
	WMDestroyMenu(copy);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/* the pointer at rx, ry of the screen, as the backend gives it to the top level `top` */
static void pointerAt(WMView *top, int type, int rx, int ry)
{
	static unsigned long when = 1000000;
	WMEvent ev;
	WMPoint p = WMGetViewScreenPosition(top);

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = top;
	ev.time = (when += 1000);	/* two presses never a double click */
	ev.x = rx - p.x;
	ev.y = ry - p.y;
	ev.x_root = rx;
	ev.y_root = ry;
	ev.button = type == MotionNotify ? 0 : Button1;
	ev.state = type == ButtonPress ? 0 : Button1Mask;
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
}

/*
 * WMSetMenusTearOffInside (a login screen): the copy torn off is a view of
 * the window, it follows the pointer exactly as the title is dragged off
 * and as it is dragged again, never past the window's edges; one copy of
 * a menu at most, its owner told.
 */
static int tornTold;

static void toldTorn(WMMenu *menu, Bool torn, void *data)
{
	(void)menu;
	(void)data;
	tornTold += torn ? 1 : -1;
}

static void testMenusTearOffInside(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "inside");
	WMMenu *menu = WMCreateMenu(tScreen, "Menu"), *copy;
	WMView *top = WMWidgetView(win), *mv, *cv;
	WMPoint m0, c0, c1;
	WMSize size;
	int i, rx, ry;

	WMSetMenusTearOffInside(tScreen, True);
	WMResizeWidget(win, 400, 300);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(menu, "One", NULL, NULL);
	WMAddMenuItem(menu, "Two", NULL, NULL);
	WMSetMenuTearOffAction(menu, toldTorn, NULL);
	tornTold = 0;
	WMPopUpMenu(menu, win, 50, 50);
	mv = WMGetMenuView(menu);
	CHECK(mv != NULL);
	if (mv == NULL)
		goto out;
	m0 = WMGetViewScreenPosition(mv);
	/* the title pressed and dragged off in steps: the copy follows */
	rx = m0.x + 20;
	ry = m0.y + 4;
	pointerAt(mv, ButtonPress, rx, ry);
	for (i = 1; i <= 8; i++)
		pointerAt(mv, MotionNotify, rx + i * 5, ry + i * 3);
	pointerAt(mv, ButtonRelease, rx + 40, ry + 24);
	copy = WMGetTornOffCopy(menu);
	CHECK(copy != NULL);
	CHECK_INT(tornTold, 1);
	CHECK(!WMIsMenuVisible(menu));
	if (copy == NULL)
		goto out;
	cv = WMGetMenuView(copy);
	CHECK(cv->parent == top && !cv->flags.topLevel);	/* a view of the window, not a surface */
	c0 = WMGetViewScreenPosition(cv);
	CHECK_INT(c0.x, m0.x + 40);
	CHECK_INT(c0.y, m0.y + 24);
	/* dragged again by its title */
	rx = c0.x + 20;
	ry = c0.y + 4;
	pointerAt(top, ButtonPress, rx, ry);
	for (i = 1; i <= 10; i++)
		pointerAt(top, MotionNotify, rx + i * 7, ry + i * 4);
	pointerAt(top, ButtonRelease, rx + 70, ry + 40);
	c1 = WMGetViewScreenPosition(cv);
	CHECK_INT(c1.x, c0.x + 70);
	CHECK_INT(c1.y, c0.y + 40);
	/* toward the corner: stops at the window's edges */
	rx = c1.x + 20;
	ry = c1.y + 4;
	pointerAt(top, ButtonPress, rx, ry);
	pointerAt(top, MotionNotify, 399, 299);
	pointerAt(top, ButtonRelease, 399, 299);
	c1 = WMGetViewScreenPosition(cv);
	size = WMGetViewSize(cv);
	CHECK_INT(c1.x, 400 - (int)size.width);
	CHECK_INT(c1.y, 300 - (int)size.height);
	/* torn off again: the copy there stays the only one */
	CHECK(WMTearOffMenu(menu, 10, 10) == copy);
	CHECK_INT(tornTold, 1);
	WMDestroyMenu(copy);
	CHECK_INT(tornTold, 0);
	CHECK(WMGetTornOffCopy(menu) == NULL);
out:
	WMSetMenusTearOffInside(tScreen, False);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/*
 * A menu torn off keeps its size, whatever makes it wide (its title, the
 * keys at the right, a width held); torn off again it is another copy, all
 * of them saved and restored, those there already not made twice.
 */
static int tornCount(void)
{
	WMPropList *state = WMGetTornOffMenusState();
	int n = WMGetPropListItemCount(state);

	WMReleasePropList(state);
	return n;
}

static void testTearOffAgain(void)
{
	static const char *const entries[][2] = { { "A", NULL }, { "Some longer entry", "Super+Shift+Return" } };
	WMWindow *win = WMCreateWindow(tScreen, "again");
	WMMenu *menu, *sub, *deep, *c1, *c2, *c3;
	WMPropList *state;
	WMSize s0, s1;
	int i;

	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	for (i = 0; i < 2; i++) {
		WMMenuItem *it;

		menu = WMCreateMenu(tScreen, "A title wider than its entry");
		it = WMAddMenuItem(menu, entries[i][0], NULL, NULL);
		if (entries[i][1])
			WMSetMenuItemShortcut(it, entries[i][1]);
		WMPopUpMenu(menu, win, 100, 100);
		s0 = WMGetViewSize(WMGetMenuView(menu));
		c1 = WMTearOffMenu(menu, 100, 100);
		s1 = WMGetViewSize(WMGetMenuView(c1));
		CHECK_INT(s1.width, s0.width);
		CHECK_INT(s1.height, s0.height);
		WMDestroyMenu(menu);	/* its copies too */
		CHECK_INT(tornCount(), 0);
	}
	menu = WMCreateMenu(tScreen, "Root");
	sub = WMCreateMenu(tScreen, "Sub");
	deep = WMCreateMenu(tScreen, "Deep");
	WMAddMenuItem(deep, "Leaf", NULL, NULL);
	WMAddMenuSubmenu(sub, "Deep", deep);
	WMAddMenuSubmenu(menu, "Sub", sub);
	WMSetMenuTearOffAction(sub, toldTorn, NULL);
	tornTold = 0;
	WMPopUpMenu(menu, win, 300, 200);
	motionAt(menu, 40, (int)WMGetViewSize(WMGetMenuView(menu)).height - 8, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	c1 = WMTearOffMenu(sub, 10, 10);
	WMPopUpMenu(menu, win, 300, 200);
	motionAt(menu, 40, (int)WMGetViewSize(WMGetMenuView(menu)).height - 8, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	c2 = WMTearOffMenu(sub, 200, 10);
	CHECK(c1 != c2);
	CHECK(WMIsMenuVisible(c1) && WMIsMenuVisible(c2));
	/* one more from the submenu of a copy */
	motionAt(c2, 40, (int)WMGetViewSize(WMGetMenuView(c2)).height - 8, MotionNotify);
	CHECK(WMIsMenuVisible(deep));
	c3 = WMTearOffMenu(deep, 400, 10);
	CHECK(c3 != c1 && c3 != c2);
	CHECK_INT(tornCount(), 3);
	/* saved: all there, none made twice */
	state = WMGetTornOffMenusState();
	WMRestoreTornOffMenus(menu, state);
	CHECK_INT(tornCount(), 3);
	/* one closed: that one alone comes back; the action hears of the last one only */
	CHECK_INT(tornTold, 2);
	WMDestroyMenu(c1);
	CHECK_INT(tornTold, 2);
	CHECK(WMIsMenuVisible(c2));
	WMRestoreTornOffMenus(menu, state);
	CHECK_INT(tornCount(), 3);
	WMDestroyMenu(c2);
	WMDestroyMenu(c3);
	while (WMGetTornOffCopy(sub))
		WMDestroyMenu(WMGetTornOffCopy(sub));
	CHECK_INT(tornTold, 2);	/* three torn off, the last one gone told once */
	CHECK_INT(tornCount(), 0);
	/* all of them back after a restart */
	WMRestoreTornOffMenus(menu, state);
	CHECK_INT(tornCount(), 3);
	WMReleasePropList(state);
	WMDestroyMenu(menu);
	CHECK_INT(tornCount(), 0);
	WMDestroyWidget(win);
}

/*
 * A menu torn off has no entry lit once the pointer left it; with a submenu
 * open its entry stays lit, until a click elsewhere closes that.
 */
static void testTornUnselected(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "unselected");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub"), *copy;
	WMView *v;
	WMSurface *s;
	uint32_t plain, lit, plainSub;
	int w, h, one, two;

	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(menu, "One", NULL, NULL);
	WMAddMenuItem(sub, "Leaf", NULL, NULL);
	WMAddMenuSubmenu(menu, "Sub", sub);
	WMPopUpMenu(menu, win, 300, 200);
	copy = WMTearOffMenu(menu, 300, 200);
	WMFlushScreen(tScreen);
	v = WMGetMenuView(copy);
	s = tornSurface();
	CHECK(s != NULL);
	if (s == NULL)
		return;
	w = (int)WMGetViewSize(v).width;
	h = (int)WMGetViewSize(v).height;
	two = h - 8;
	one = two - (h - 8) / 3;
	plain = WMHeadlessPixel(s, w / 2, one);
	plainSub = WMHeadlessPixel(s, w / 2, two);
	sendTo(v, MotionNotify, w / 2, one);
	lit = WMHeadlessPixel(s, w / 2, one);
	CHECK(lit != plain);
	sendTo(v, LeaveNotify, -20, one);
	CHECK_INT(WMHeadlessPixel(s, w / 2, one), plain);
	/* the submenu open: its entry lit though the pointer is not on it */
	sendTo(v, MotionNotify, w / 2, two);
	CHECK(WMIsMenuVisible(sub));
	sendTo(v, LeaveNotify, -20, two);
	CHECK(WMIsMenuVisible(sub));
	CHECK_INT(WMHeadlessPixel(s, w / 2, two), lit);
	sendTo(WMGetMenuView(sub), ButtonPress, -250, -150);
	CHECK(!WMIsMenuVisible(sub));
	CHECK(WMIsMenuVisible(copy));
	CHECK_INT(WMHeadlessPixel(s, w / 2, two), plainSub);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/*
 * A window zoomed (a login screen's large text): its menus drawn at its
 * zoom, the entry under the pointer the one chosen, the title dragged with
 * the pointer, torn off inside the window or not.
 */
static int zoomChosen;

static void chooseZoomed(WMWidget *w, void *data)
{
	(void)w;
	zoomChosen = (int)(intptr_t)data;
}

static void testMenuZoomed(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "zoomed");
	WMMenu *menu = WMCreateMenu(tScreen, "Menu"), *copy;
	WMFont *bold = WMDefaultBoldSystemFont(tScreen), *font = WMDefaultSystemFont(tScreen);
	double z = 1.5;
	int th = (int)WMFontHeight(bold) + 6, ih = (int)WMFontHeight(font) + 6, inside, i;
	WMView *top = WMWidgetView(win), *mv, *cv;
	WMPoint p, c0, c1;

	WMReleaseFont(bold);
	WMResizeWidget(win, 300, 200);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMSetWindowZoom(win, z);
	for (i = 1; i <= 3; i++)
		WMAddMenuItem(menu, i == 1 ? "One" : i == 2 ? "Two" : "Three", chooseZoomed, (void *)(intptr_t)i);
	for (inside = 0; inside <= 1; inside++) {
		WMSetMenusTearOffInside(tScreen, inside);
		WMPopUpMenu(menu, win, 20, 20);
		mv = WMGetMenuView(menu);
		CHECK(mv != NULL);
		if (mv == NULL)
			break;
		p = WMGetViewScreenPosition(mv);
		/* the middle of the second entry, in the screen's pixels: the entries are z apart */
		zoomChosen = 0;
		pointerAt(mv, MotionNotify, p.x + (int)(20 * z), p.y + (int)((th + ih + ih / 2) * z));
		pointerAt(mv, ButtonPress, p.x + (int)(20 * z), p.y + (int)((th + ih + ih / 2) * z));
		pointerAt(mv, ButtonRelease, p.x + (int)(20 * z), p.y + (int)((th + ih + ih / 2) * z));
		waitTimers(400);	/* it blinks before it runs */
		CHECK_INT(zoomChosen, 2);
		/* torn off by its title dragged 30, 18 screen pixels: there exactly */
		WMPopUpMenu(menu, win, 20, 20);
		p = WMGetViewScreenPosition(mv);
		pointerAt(mv, ButtonPress, p.x + 30, p.y + 4);
		for (i = 1; i <= 6; i++)
			pointerAt(mv, MotionNotify, p.x + 30 + i * 5, p.y + 4 + i * 3);
		pointerAt(mv, ButtonRelease, p.x + 60, p.y + 22);
		copy = WMGetTornOffCopy(menu);
		CHECK(copy != NULL);
		if (copy == NULL)
			break;
		cv = WMGetMenuView(copy);
		c0 = WMGetViewScreenPosition(cv);
		CHECK(abs(c0.x - (p.x + 30)) <= 1);
		CHECK(abs(c0.y - (p.y + 18)) <= 1);
		/* dragged again: follows the pointer, not faster nor slower */
		pointerAt(inside ? top : cv, ButtonPress, c0.x + 30, c0.y + 4);
		for (i = 1; i <= 6; i++)
			pointerAt(inside ? top : cv, MotionNotify, c0.x + 30 + i * 6, c0.y + 4 + i * 4);
		pointerAt(inside ? top : cv, ButtonRelease, c0.x + 66, c0.y + 28);
		c1 = WMGetViewScreenPosition(cv);
		CHECK(abs(c1.x - (c0.x + 36)) <= 1);
		CHECK(abs(c1.y - (c0.y + 24)) <= 1);
		WMDestroyMenu(copy);
	}
	WMSetMenusTearOffInside(tScreen, False);
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/* a key to a menu, as the compositor sends it to the menu that has the keyboard */
static void keyTo(WMMenu *m, unsigned keysym, const char *text)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.window = WMGetMenuView(m);
	ev.keysym = keysym;
	if (text)
		snprintf(ev.text, sizeof(ev.text), "%s", text);
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
}

/* WMTabBar: a click selects a tab, the close button asks to close it, a
 * tab dragged past the middle of the next moves after it */
static int tabPicked = -1, tabClosed = -1, tabFrom = -1, tabTo = -1;

static void tabPick(WMTabBar *bar, int i, void *data)
{
	(void)bar;
	(void)data;
	tabPicked = i;
}

static void tabClose(WMTabBar *bar, int i, void *data)
{
	(void)bar;
	(void)data;
	tabClosed = i;
}

static void tabMove(WMTabBar *bar, int from, int to, void *data)
{
	(void)bar;
	(void)data;
	tabFrom = from;
	tabTo = to;
}

static void testTabBar(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "tabbar");
	WMTabBar *bar;
	WMRect r0, r1;
	int y;

	WMResizeWidget(win, 600, 200);
	bar = WMCreateTabBar(win);
	WMAddTabBarItem(bar, "LICENSE");
	WMAddTabBarItem(bar, "Makefile");
	WMAddTabBarItem(bar, "README.md");
	WMSetTabBarItemData(bar, 2, win);
	WMSelectTabBarItem(bar, 2);
	WMSetTabBarAction(bar, tabPick, NULL);
	WMSetTabBarCloseAction(bar, tabClose, NULL);
	WMSetTabBarMoveAction(bar, tabMove, NULL);
	WMResizeWidget(bar, 600, WMGetWidgetPreferredSize(bar).height);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	CHECK_INT(WMGetTabBarItemCount(bar), 3);
	CHECK_INT(WMFindTabBarItemWithData(bar, win), 2);
	y = (int)WMWidgetHeight(bar) / 2;
	r0 = WMGetTabBarItemRect(bar, 0);
	r1 = WMGetTabBarItemRect(bar, 1);
	/* a click: selected */
	tPress(bar, r0.pos.x + 12, y, Button1);
	tRelease(bar, r0.pos.x + 12, y, Button1);
	CHECK_INT(tabPicked, 0);
	CHECK_INT(WMGetTabBarSelectedItem(bar), 0);
	/* its close button: asked, not removed */
	tPress(bar, r0.pos.x + (int)r0.size.width - 16, y, Button1);
	tRelease(bar, r0.pos.x + (int)r0.size.width - 16, y, Button1);
	CHECK_INT(tabClosed, 0);
	CHECK_INT(WMGetTabBarItemCount(bar), 3);
	/* dragged past the middle of the next: after it, still selected */
	tPress(bar, r0.pos.x + 12, y, Button1);
	tMotion(bar, r0.pos.x + 30, y, Button1Mask);
	tMotion(bar, r1.pos.x + (int)r1.size.width - 4, y, Button1Mask);
	tRelease(bar, r1.pos.x + (int)r1.size.width - 4, y, Button1);
	CHECK_INT(tabFrom, 0);
	CHECK_INT(tabTo, 1);
	CHECK(strcmp(WMGetTabBarItemTitle(bar, 1), "LICENSE") == 0);
	CHECK_INT(WMGetTabBarSelectedItem(bar), 1);
	/* a tab's tip: in a balloon while the pointer rests on it; none on a tab without one */
	WMSetBalloonEnabled(tScreen, True);
	WMSetBalloonDelay(tScreen, 5);
	WMSetTabBarItemToolTip(bar, 0, "/home/someone/Makefile");
	CHECK(strcmp(WMGetTabBarItemToolTip(bar, 0), "/home/someone/Makefile") == 0);
	r0 = WMGetTabBarItemRect(bar, 0);
	r1 = WMGetTabBarItemRect(bar, 2);
	tMotion(bar, r0.pos.x + 12, y, 0);
	waitTimers(100);
	CHECK(WMIsBalloonVisible(tScreen));
	tMotion(bar, r1.pos.x + 12, y, 0);
	WMFlushScreen(tScreen);
	CHECK(!WMIsBalloonVisible(tScreen));
	waitTimers(100);
	CHECK(!WMIsBalloonVisible(tScreen));
	WMSetBalloonEnabled(tScreen, False);
	/* removed: the others move down */
	WMRemoveTabBarItem(bar, 0);
	CHECK_INT(WMGetTabBarSelectedItem(bar), 0);
	CHECK_INT(WMFindTabBarItemWithData(bar, win), 1);
	WMDestroyWidget(win);
}

/* WMMenuBar: a click opens a title's menu (again: closes it), the pointer
 * moving to another title with one open opens that one; Alt and the marked
 * letter, F10, Left and Right from the keyboard */
static void testMenuBar(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menubar");
	WMMenuBar *bar;
	WMMenu *file = WMCreateMenu(tScreen, NULL), *edit = WMCreateMenu(tScreen, NULL), *view = WMCreateMenu(tScreen, NULL);
	WMSize size;
	WMEvent ev;
	int editX;

	WMResizeWidget(win, 400, 200);
	bar = WMCreateMenuBar(win);
	WMAddMenuItem(file, "Open", pickAction, (void *)(intptr_t)1);
	WMAddMenuItem(edit, "Undo", pickAction, (void *)(intptr_t)2);
	WMAddMenuItem(view, "Zoom", pickAction, (void *)(intptr_t)3);
	WMAddMenuBarMenu(bar, "&File", file);
	WMAddMenuBarMenu(bar, "&Edit", edit);
	WMAddMenuBarMenu(bar, "&View", view);
	size = WMGetWidgetPreferredSize(bar);
	CHECK(size.width > 0 && size.height > 0);
	WMResizeWidget(bar, 400, size.height);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	CHECK_INT(WMGetMenuBarMenuCount(bar), 3);
	CHECK(WMGetMenuBarMenuAt(bar, 1) == edit);

	/* the click on the first title: its menu under the bar */
	tPress(bar, 5, 5, Button1);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(file));
	CHECK_INT(WMGetMenuBarOpenMenu(bar), 0);
	CHECK(WMGetViewScreenPosition(WMGetMenuView(file)).y >=
	      WMGetViewScreenPosition(WMWidgetView(bar)).y + (int)size.height);
	/* the pointer moved onto the next title: that menu instead */
	editX = (int)size.width / 2;
	tMotion(bar, editX, 5, 0);
	WMFlushScreen(tScreen);
	CHECK(!WMIsMenuVisible(file));
	CHECK(WMIsMenuVisible(edit));
	CHECK_INT(WMGetMenuBarOpenMenu(bar), 1);
	/* a click on it again: closed */
	tPress(bar, editX, 5, Button1);
	WMFlushScreen(tScreen);
	CHECK(!WMIsMenuVisible(edit));
	CHECK_INT(WMGetMenuBarOpenMenu(bar), -1);

	/* the window zoomed: the menu under the bar still, at the bar's height on the screen */
	WMSetWindowZoom(win, 2.0);
	WMFlushScreen(tScreen);
	tPress(bar, 5, 5, Button1);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(file));
	CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(file)).y,
		  WMGetViewScreenPosition(WMWidgetView(bar)).y + 2 * (int)WMWidgetHeight(bar));
	tPress(bar, 5, 5, Button1);
	WMFlushScreen(tScreen);
	CHECK(!WMIsMenuVisible(file));
	/* a menu opened over a point (a status bar's): its foot there, at any zoom */
	{
		WMPoint at = WMGetViewScreenPosition(WMWidgetView(bar));

		at.y += 150;
		WMPopUpMenuAbove(view, WMWidgetView(bar), at.x, at.y);
		WMFlushScreen(tScreen);
		CHECK(WMIsMenuVisible(view));
		CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(view)).y +
			  (int)(WMGetMenuSize(view).height * 2), at.y);
		WMCloseMenu(view);
		WMSetWindowZoom(win, 1.0);
		WMPopUpMenuAbove(view, WMWidgetView(bar), at.x, at.y);
		WMFlushScreen(tScreen);
		CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(view)).y + (int)WMGetMenuSize(view).height, at.y);
		WMCloseMenu(view);
		WMFlushScreen(tScreen);
	}

	/* Alt+V: View, Right goes round to File, Left back to View */
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = 'v';
	ev.state = Mod1Mask;
	CHECK(WMMenuBarHandleKey(bar, &ev));
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(view));
	keyTo(view, WK_Right, NULL);
	CHECK(!WMIsMenuVisible(view));
	CHECK(WMIsMenuVisible(file));
	keyTo(file, WK_Left, NULL);
	CHECK(WMIsMenuVisible(view));
	/* Escape: closed, no title open */
	keyTo(view, WK_Escape, NULL);
	CHECK(!WMIsMenuVisible(view));
	CHECK_INT(WMGetMenuBarOpenMenu(bar), -1);
	/* a letter with no Alt is not the bar's; F10 opens the first, Enter runs its entry */
	ev.state = 0;
	CHECK(!WMMenuBarHandleKey(bar, &ev));
	ev.keysym = WK_F10;
	CHECK(WMMenuBarHandleKey(bar, &ev));
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(file));
	picked = 0;
	keyTo(file, WK_Return, NULL);
	waitTimers(400);
	CHECK_INT(picked, 1);
	CHECK(!WMIsMenuVisible(file));
	CHECK_INT(WMGetMenuBarOpenMenu(bar), -1);
	/* a title turned off: skipped by the keys, not opened by a click */
	WMSetMenuBarMenuEnabled(bar, 1, False);
	tPress(bar, editX, 5, Button1);
	WMFlushScreen(tScreen);
	CHECK(!WMIsMenuVisible(edit));
	CHECK(WMMenuBarHandleKey(bar, &ev));
	keyTo(file, WK_Right, NULL);
	CHECK(WMIsMenuVisible(view));
	keyTo(view, WK_Escape, NULL);

	WMDestroyWidget(win);
	WMDestroyMenu(file);
	WMDestroyMenu(edit);
	WMDestroyMenu(view);
}

/* the dark pixels of a menu shown (its text), closed again */
static int menuInk(WMMenu *menu, WMWindow *win)
{
	WMSurface *s;
	WMSize size;
	int x, y, n = 0;

	WMPopUpMenuForKeyboard(menu, WMWidgetView(win), 10, 10);
	WMFlushScreen(tScreen);
	s = W_ViewSurface(WMGetMenuView(menu));
	size = WMGetMenuSize(menu);
	for (y = 0; y < (int)size.height; y++)
		for (x = 0; x < (int)size.width; x++)
			if ((WMHeadlessPixel(s, x, y) & 0xffffff) < 0x404040)
				n++;
	WMCloseMenu(menu);
	WMFlushScreen(tScreen);
	return n;
}

/* the letter of an entry (WMSetMenuItemMnemonic): underlined, and with the
 * menu open that key chooses the entry; a letter of none still goes to the
 * next entry that starts with it */
static void testMenuMnemonic(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "mnemonic");
	WMMenu *menu = WMCreateMenu(tScreen, NULL);
	WMMenuItem *save, *saveAs, *off;

	WMResizeWidget(win, 300, 200);
	save = WMAddMenuItem(menu, "Save", pickAction, (void *)(intptr_t)1);
	saveAs = WMAddMenuItem(menu, "Save As", pickAction, (void *)(intptr_t)2);
	off = WMAddMenuItem(menu, "Close", pickAction, (void *)(intptr_t)3);
	WMSetMenuItemMnemonic(save, 0);
	WMSetMenuItemMnemonic(saveAs, 5);	/* the A */
	WMSetMenuItemMnemonic(off, 0);
	WMSetMenuItemEnabled(off, False);
	CHECK_INT(WMGetMenuItemMnemonic(saveAs), 5);
	WMSetMenuItemMnemonic(off, 40);	/* past its title: none */
	CHECK_INT(WMGetMenuItemMnemonic(off), -1);
	WMSetMenuItemMnemonic(off, 0);
	WMRealizeWidget(win);
	WMMapWidget(win);

	/* the A of Save As underlined: more of the text's ink than without it */
	{
		int with, without;

		without = (WMSetMenuItemMnemonic(saveAs, -1), menuInk(menu, win));
		with = (WMSetMenuItemMnemonic(saveAs, 5), menuInk(menu, win));
		CHECK(with > without);
	}
	WMPopUpMenuForKeyboard(menu, WMWidgetView(win), 10, 10);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(menu));
	/* A: Save As chosen, not Save */
	picked = 0;
	keyTo(menu, 'a', "a");
	waitTimers(400);
	CHECK_INT(picked, 2);
	CHECK(!WMIsMenuVisible(menu));
	/* an entry turned off: its letter does nothing */
	WMPopUpMenuForKeyboard(menu, WMWidgetView(win), 10, 10);
	WMFlushScreen(tScreen);
	picked = 0;
	keyTo(menu, 'c', "c");
	waitTimers(400);
	CHECK_INT(picked, 0);
	CHECK(WMIsMenuVisible(menu));
	/* with Control it is not the entry's */
	{
		WMEvent ev;

		memset(&ev, 0, sizeof(ev));
		ev.type = KeyPress;
		ev.window = WMGetMenuView(menu);
		ev.keysym = 's';
		ev.state = ControlMask;
		strcpy(ev.text, "s");
		WMHandleEvent(&ev);
		waitTimers(400);
		CHECK_INT(picked, 0);
	}
	keyTo(menu, 's', "s");
	waitTimers(400);
	CHECK_INT(picked, 1);
	WMDestroyWidget(win);
	WMDestroyMenu(menu);
}

/* Window Maker's behaviour: submenus to the left at the edge, the keyboard,
 * torn off menus saved and restored, shading */
/* Window Maker's Menu Preferences: AlignSubmenus, ViKeyMenus (WMSetMenuBehaviour) */
static void testMenuPreferences(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menuprefs");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub");

	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(menu, "First", pickAction, (void *)(intptr_t)1);
	WMAddMenuItem(menu, "Second", pickAction, (void *)(intptr_t)2);
	WMAddMenuSubmenu(menu, "Third", sub);
	WMAddMenuItem(sub, "Leaf", pickAction, (void *)(intptr_t)3);

	/* AlignSubmenus: the submenu's top level with its menu's, not with the entry */
	WMSetMenuBehaviour(True, True, 3, True, False);
	WMPopUpMenu(menu, win, 100, 100);
	WMFlushScreen(tScreen);
	keyTo(menu, WK_Down, NULL);
	keyTo(menu, WK_Down, NULL);
	keyTo(menu, WK_Down, NULL);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(sub));
	CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(sub)).y, WMGetViewScreenPosition(WMGetMenuView(menu)).y);
	keyTo(menu, WK_Escape, NULL);

	/* ViKeyMenus: j down, k up; off, a letter jumps to its entry instead */
	WMSetMenuBehaviour(True, True, 3, False, True);
	picked = 0;
	WMPopUpMenuForKeyboard(menu, WMWidgetView(win), 100, 100);
	WMFlushScreen(tScreen);
	keyTo(menu, 'j', "j");
	keyTo(menu, WK_Return, NULL);
	waitTimers(400);
	CHECK_INT(picked, 2);
	WMSetMenuBehaviour(True, True, 3, False, False);
	WMDestroyMenu(menu);	/* and its submenu */
	WMDestroyWidget(win);
}

static void testMenuBehaviour(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "menus");
	WMMenu *menu = WMCreateMenu(tScreen, "Root"), *sub = WMCreateMenu(tScreen, "Sub"),
		*deep = WMCreateMenu(tScreen, "Deep");
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, x;
	WMSize size;
	WMSurface *torn;
	WMPropList *state;

	WMReleaseFont(bold);
	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(deep, "Bottom", pickAction, (void *)(intptr_t)11);
	WMAddMenuSubmenu(sub, "Deeper", deep);
	WMAddMenuItem(sub, "Leaf", pickAction, (void *)(intptr_t)5);
	WMAddMenuSubmenu(menu, "Open", sub);
	WMAddMenuItem(menu, "Terminal", pickAction, (void *)(intptr_t)8);

	/* at the right edge of the screen (800 wide): submenus open to the left, and theirs too */
	size = WMGetMenuSize(menu);
	x = 800 - (int)size.width - 4;
	WMPopUpMenu(menu, win, x, 100);
	WMFlushScreen(tScreen);
	motionAt(menu, 20, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	CHECK(WMGetViewScreenPosition(WMGetMenuView(sub)).x < x);
	motionAt(sub, 20, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(deep));
	CHECK(WMGetViewScreenPosition(WMGetMenuView(deep)).x < WMGetViewScreenPosition(WMGetMenuView(sub)).x);
	keyTo(deep, WK_Escape, NULL);
	CHECK(!WMIsMenuVisible(menu));

	/* the keyboard: the first entry selected, a letter goes to its entry, Return runs it */
	picked = 0;
	WMPopUpMenuForKeyboard(menu, WMWidgetView(win), 100, 100);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuVisible(sub));	/* "Open", the first entry, shows its submenu */
	keyTo(sub, 't', "t");
	CHECK(!WMIsMenuVisible(sub));
	keyTo(menu, WK_Return, NULL);
	waitTimers(400);
	CHECK_INT(picked, 8);
	CHECK(!WMIsMenuVisible(menu));

	/* torn off menus are saved with the path of titles down to them, and come back */
	WMTearOffMenu(sub, 150, 160);
	WMFlushScreen(tScreen);
	torn = tornSurface();
	CHECK(torn != NULL);
	state = WMGetTornOffMenusState();
	CHECK_INT(WMGetPropListItemCount(state), 1);
	if (torn) {
		/* its close button: right of the title */
		sendTo(torn->view, ButtonPress, (int)torn->width - 8, th / 2);
		sendTo(torn->view, ButtonRelease, (int)torn->width - 8, th / 2);
		WMProcessEvents(tScreen, 0);
		WMFlushScreen(tScreen);
		CHECK(tornSurface() == NULL);
	}
	WMRestoreTornOffMenus(menu, state);
	WMReleasePropList(state);
	WMFlushScreen(tScreen);
	torn = tornSurface();
	CHECK(torn != NULL);
	if (torn) {
		WMPoint p = WMGetViewScreenPosition(torn->view);
		unsigned full = torn->height;

		CHECK_INT(p.x, 150);
		CHECK_INT(p.y, 160);
		/* a double click on its title shades it to the title bar, another one back */
		sendTo(torn->view, ButtonPress, 10, 4);
		sendTo(torn->view, ButtonRelease, 10, 4);
		sendTo(torn->view, ButtonPress, 10, 4);
		sendTo(torn->view, ButtonRelease, 10, 4);
		WMFlushScreen(tScreen);
		CHECK_INT(torn->height, (unsigned)th);
		sendTo(torn->view, ButtonPress, 10, 4);
		sendTo(torn->view, ButtonRelease, 10, 4);
		sendTo(torn->view, ButtonPress, 10, 4);
		sendTo(torn->view, ButtonRelease, 10, 4);
		WMFlushScreen(tScreen);
		CHECK_INT(torn->height, full);
	}
	WMDestroyMenu(menu);
	WMDestroyWidget(win);
}

/*
 * A menu that changes (a window list): entries removed and added, a state
 * column; its torn off copy follows WMMenuChanged, and the copy is saved
 * with the title of its own root, so another root menu does not take it.
 * Submenus open beside their entry, not over the black edge of the menu.
 */
static void testMenuChanges(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "changes");
	WMMenu *list = WMCreateMenu(tScreen, "List"), *other = WMCreateMenu(tScreen, "Other"),
		*sub = WMCreateMenu(tScreen, "Sub"), *copy;
	WMPropList *state, *entry, *key;
	WMMenuItem *item;
	unsigned h1, h3, plain, marked;
	int i;

	WMResizeWidget(win, 100, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMAddMenuItem(list, "One", pickAction, (void *)(intptr_t)1);
	copy = WMTearOffMenu(list, 300, 200);
	WMFlushScreen(tScreen);
	CHECK(WMIsMenuTornOff(copy));
	h1 = WMGetMenuSize(copy).height;

	WMRemoveAllMenuItems(list);
	CHECK_INT(WMGetMenuItemCount(list), 0);
	for (i = 0; i < 3; i++)
		WMAddMenuItem(list, i == 0 ? "One" : i == 1 ? "Two" : "Three", pickAction, (void *)(intptr_t)i);
	item = WMGetMenuItemAt(list, 1);
	WMSetMenuItemState(item, 1);
	WMSetMenuShowsIndicators(list, True);
	WMMenuChanged(list);
	WMFlushScreen(tScreen);
	h3 = WMGetMenuSize(copy).height;
	CHECK_INT(WMGetMenuItemCount(copy), 3);
	CHECK(h3 > h1);
	CHECK_INT(WMGetMenuItemState(WMGetMenuItemAt(copy, 1)), 1);
	WMAddMenuItem(list, "An entry long enough to set the width", NULL, NULL);
	WMSetMenuShowsIndicators(list, False);
	plain = WMGetMenuSize(list).width;
	WMSetMenuShowsIndicators(list, True);
	marked = WMGetMenuSize(list).width;
	CHECK(marked > plain);	/* the column of the check marks */
	WMRemoveMenuItemAt(list, 3);
	WMRemoveMenuItemAt(list, 0);
	WMMenuChanged(list);
	CHECK_INT(WMGetMenuItemCount(copy), 2);

	/* saved with the title of its root: restoring another root menu leaves it */
	state = WMGetTornOffMenusState();
	entry = NULL;
	key = WMCreatePLString("Menu");
	for (i = 0; i < WMGetPropListItemCount(state); i++) {
		WMPropList *d = WMGetFromPLArray(state, i), *v = WMGetFromPLDictionary(d, key);

		if (v && strcmp(WMGetFromPLString(v), "List") == 0)
			entry = d;
	}
	WMReleasePropList(key);
	CHECK(entry != NULL);
	{
		int before = WMHeadlessSurfaceCount(WMScreenBackend(tScreen)), after;

		WMRestoreTornOffMenus(other, state);
		after = WMHeadlessSurfaceCount(WMScreenBackend(tScreen));
		CHECK_INT(after, before);
	}
	WMReleasePropList(state);
	WMDestroyMenu(copy);

	/* a submenu beside its entry: its left side over the menu's right one, one line of the frame between them */
	WMAddMenuItem(sub, "Leaf", pickAction, NULL);
	WMAddMenuSubmenu(other, "Open", sub);
	WMPopUpMenu(other, win, 10, 10);
	WMFlushScreen(tScreen);
	motionAt(other, 20, (int)WMGetMenuSize(other).height - 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(sub)).x, 10 + (int)WMGetMenuSize(other).width - 1);
	WMCloseMenu(other);
	WMDestroyMenu(other);
	WMDestroyMenu(list);
	WMDestroyWidget(win);
}

/*
 * A menu from Window Maker's WMRootMenu format: entries and their
 * commands, SHORTCUT, ICON, a submenu, a SEPARATOR, OPEN_MENU of a
 * directory (its programs) and of a command, a submenu the program gives
 * (WINDOWS_MENU); Mod+double click lowers a torn off menu and it is saved
 * so; an alert panel without a modal loop answers through its callback.
 */
static char ranCommand[64], ranParameter[128];
static WMMenu *programMenu;

static void menuRun(const char *command, const char *parameter, void *data)
{
	(void)data;
	snprintf(ranCommand, sizeof(ranCommand), "%s", command);
	snprintf(ranParameter, sizeof(ranParameter), "%s", parameter ? parameter : "");
}

static WMMenu *menuSubmenu(const char *command, void *data)
{
	(void)data;
	return strcmp(command, "WINDOWS_MENU") == 0 ? programMenu : NULL;
}

static int alertResult = -100;
static int shortcuts;

static void countShortcut(WMMenuItem *item, const char *key, void *data)
{
	(void)item;
	(void)data;
	if (strcmp(key, "Mod1+r") == 0)
		shortcuts++;
}

static void alertDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	alertResult = result;
}

static void testMenuFile(void)
{
	static const WMMenuCommands commands = { menuRun, menuSubmenu, NULL };
	char text[1024], dir[300], path[400];
	WMPropList *def, *state;
	WMMenu *menu, *bin, *gen;
	WMMenuItem *item;
	FILE *fp;

	snprintf(dir, sizeof(dir), "%s/bin", root);
	mkdir(dir, 0755);
	snprintf(path, sizeof(path), "%s/tool", dir);
	fp = fopen(path, "w");
	if (fp) {
		fputs("#!/bin/sh\n", fp);
		fclose(fp);
	}
	chmod(path, 0755);
	snprintf(path, sizeof(path), "%s/notes.txt", dir);	/* not a program: left out */
	fp = fopen(path, "w");
	if (fp)
		fclose(fp);
	programMenu = WMCreateMenu(tScreen, "Window List");
	snprintf(text, sizeof(text),
		 "(\"Root\", (\"Run\", SHORTCUT, \"Mod1+r\", EXEC, \"xterm -e top\"),"
		 " (\"Sub\", ICON, \"folder\", (\"Inner\", SHEXEC, \"a | b\")), SEPARATOR,"
		 " (\"Bin\", OPEN_MENU, \"%s\"),"
		 " (\"Gen\", OPEN_MENU, \"| echo '(x, (One, EXEC, one), (Two, EXIT))'\"),"
		 " (\"Gone\", HIDDEN, YES, EXEC, \"gone\"), (\"GoneSub\", ICON, \"x\", HIDDEN, YES, (\"In\", EXIT)),"
		 " (\"Windows\", WINDOWS_MENU), (\"Quit\", EXIT))", dir);
	def = WMCreatePropListFromDescription(text);
	CHECK(def != NULL);
	menu = WMCreateMenuFromPropList(tScreen, def, &commands);
	WMReleasePropList(def);
	CHECK(menu != NULL);
	if (menu == NULL)
		return;
	CHECK_INT(WMGetMenuItemCount(menu), 7);	/* HIDDEN YES: kept in the file, not shown */
	CHECK(strcmp(WMGetMenuTitle(menu), "Root") == 0);
	item = WMGetMenuItemAt(menu, 0);
	CHECK(WMGetMenuItemShortcut(item) && strcmp(WMGetMenuItemShortcut(item), "Mod1+r") == 0);
	WMPerformMenuItem(item);
	CHECK(strcmp(ranCommand, "EXEC") == 0 && strcmp(ranParameter, "xterm -e top") == 0);
	CHECK(WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, 1)) != NULL);
	CHECK(WMMenuItemIsSeparator(WMGetMenuItemAt(menu, 2)));
	CHECK(WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, 5)) == programMenu);
	WMPerformMenuItem(WMGetMenuItemAt(menu, 6));
	CHECK(strcmp(ranCommand, "EXIT") == 0);
	shortcuts = 0;
	WMForEachMenuShortcut(menu, countShortcut, NULL);
	CHECK_INT(shortcuts, 1);
	/* the icon an entry shows: its own, its command's, its program's */
	{
		char b[64];

		CHECK_STR(WMMenuEntryIconName("folder", "EXIT", NULL, b, sizeof(b)), "folder");
		CHECK_STR(WMMenuEntryIconName(NULL, "EXIT", NULL, b, sizeof(b)), "system-log-out");
		CHECK_STR(WMMenuEntryIconName("", "EXEC", "/usr/bin/top -d 1", b, sizeof(b)), "top");
		CHECK(WMMenuEntryIconName(NULL, "SEPARATOR", NULL, b, sizeof(b)) == NULL);
	}

	/* OPEN_MENU: made when it opens */
	bin = WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, 3));
	gen = WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, 4));
	CHECK_INT(WMGetMenuItemCount(bin), 0);
	WMPopUpMenu(bin, NULL, 10, 10);
	CHECK_INT(WMGetMenuItemCount(bin), 1);
	if (WMGetMenuItemCount(bin) == 1) {
		CHECK(strcmp(WMGetMenuItemTitle(WMGetMenuItemAt(bin, 0)), "tool") == 0);
		WMPerformMenuItem(WMGetMenuItemAt(bin, 0));
		CHECK(strcmp(ranCommand, "SHEXEC") == 0 && strstr(ranParameter, "/bin/tool") != NULL);
	}
	WMCloseMenu(bin);
	WMPopUpMenu(gen, NULL, 10, 10);
	CHECK_INT(WMGetMenuItemCount(gen), 2);
	WMCloseMenu(gen);

	/* Mod+double click on a torn off menu's title: lowered, and saved so */
	{
		WMMenu *torn = WMTearOffMenu(menu, 300, 300);
		WMEvent ev;
		WMPropList *k, *d, *v;
		int n;

		WMFlushScreen(tScreen);
		for (n = 0; n < 2; n++) {
			memset(&ev, 0, sizeof(ev));
			ev.type = ButtonPress;
			ev.window = WMGetMenuView(torn);
			ev.x = 10;
			ev.y = 4;
			ev.x_root = 310;
			ev.y_root = 304;
			ev.button = Button1;
			ev.state = Mod1Mask;
			ev.time = 1000 + (unsigned long)n * 100;
			WMHandleEvent(&ev);
			ev.type = ButtonRelease;
			ev.state |= Button1Mask;
			WMHandleEvent(&ev);
		}
		state = WMGetTornOffMenusState();
		k = WMCreatePLString("Lowered");
		d = NULL;
		for (n = 0; n < WMGetPropListItemCount(state); n++) {
			v = WMGetFromPLDictionary(WMGetFromPLArray(state, n), k);
			if (v && strcmp(WMGetFromPLString(v), "Yes") == 0)
				d = v;
		}
		WMReleasePropList(k);
		CHECK(d != NULL);
		WMReleasePropList(state);
	}
	/* the copies go with the menu */
	WMDestroyMenu(menu);
	state = WMGetTornOffMenusState();
	CHECK_INT(WMGetPropListItemCount(state), 0);
	WMReleasePropList(state);
	WMDestroyMenu(programMenu);

	/* an alert panel without a modal loop: Return is the default button */
	{
		WMAlertPanel *panel = WMShowAlertPanel(tScreen, NULL, "Kill", "Sure?", "Yes", "No", NULL, alertDone, NULL);
		WMEvent ev;

		WMFlushScreen(tScreen);
		memset(&ev, 0, sizeof(ev));
		ev.type = KeyPress;
		ev.window = WMWidgetView(panel->win);
		ev.keysym = WK_Return;
		WMHandleEvent(&ev);
		waitTimers(50);
		CHECK_INT(alertResult, WAPRDefault);
	}
}

/*
 * A submenu opened to the left over the root menu (the screen ended on the
 * right) gets the pointer there, being on top; a click on the title of a
 * menu (no drag) tears it off where it is, as Window Maker does.
 */
static void testMenuOverlapAndTitleClick(void)
{
	WMMenu *root = WMCreateMenu(tScreen, "R"), *sub = WMCreateMenu(tScreen, "S"), *deep = WMCreateMenu(tScreen, "D");
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, rw;
	WMPoint rp, dp;
	WMPropList *state;

	WMReleaseFont(bold);
	WMAddMenuItem(deep, "Deep one", pickAction, (void *)(intptr_t)31);
	WMAddMenuItem(deep, "Deep two", pickAction, (void *)(intptr_t)32);
	WMAddMenuSubmenu(sub, "Deeper", deep);
	WMAddMenuSubmenu(root, "Open", sub);
	WMAddMenuItem(root, "Other", pickAction, (void *)(intptr_t)30);
	rw = (int)WMGetMenuSize(root).width;
	/* R, then S to its right, then no room for D on the right of S: D to the left, over R */
	WMPopUpMenu(root, NULL, 800 - 2 * rw - 20, 100);
	WMFlushScreen(tScreen);
	motionAt(root, 20, th + 5, MotionNotify);
	motionAt(sub, 20, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(deep));
	rp = WMGetViewScreenPosition(WMGetMenuView(root));
	dp = WMGetViewScreenPosition(WMGetMenuView(deep));
	CHECK(dp.x < rp.x + rw);	/* it covers the root menu */
	{
		/* the pointer over "Deep two", where the root's "Other" is under it */
		WMEvent ev;
		int x = rp.x + 10 - dp.x, y = th + (int)WMGetMenuSize(root).height - th - 5;

		memset(&ev, 0, sizeof(ev));
		ev.type = MotionNotify;
		ev.window = WMGetMenuView(deep);
		ev.x = x;
		ev.y = y;
		ev.x_root = dp.x + x;
		ev.y_root = dp.y + y;
		WMHandleEvent(&ev);
		ev.type = ButtonRelease;
		ev.button = Button1;
		WMHandleEvent(&ev);
		waitTimers(400);
		CHECK_INT(picked, 32);
	}

	/* a click on the title: torn off in place */
	WMPopUpMenu(root, NULL, 100, 100);
	WMFlushScreen(tScreen);
	sendTo(WMGetMenuView(root), ButtonPress, 10, 4);
	sendTo(WMGetMenuView(root), ButtonRelease, 10, 4);
	WMFlushScreen(tScreen);
	CHECK(!WMIsMenuVisible(root));
	state = WMGetTornOffMenusState();
	CHECK_INT(WMGetPropListItemCount(state), 1);
	WMReleasePropList(state);
	CHECK(tornSurface() != NULL);
	if (tornSurface())
		CHECK_INT(WMGetViewScreenPosition(tornSurface()->view).x, 100);
	WMDestroyMenu(root);
}

/*
 * Two monitors side by side (400 + 400): a menu opened near the edge between
 * them stays on the monitor of the click, and its submenus too.
 */
static void testMenuTwoMonitors(void)
{
	const WMRect outputs[2] = { { { 0, 0 }, { 400, 600 } }, { { 400, 0 }, { 400, 600 } } };
	WMBackend *b = WMScreenBackend(tScreen);
	WMMenu *root = WMCreateMenu(tScreen, "Workspaces Dock"), *sub = WMCreateMenu(tScreen, "Position");
	WMFont *bold = WMDefaultBoldSystemFont(tScreen);
	int th = (int)WMFontHeight(bold) + 6, rw, sw;
	WMRect area;
	WMPoint p, sp;

	WMReleaseFont(bold);
	WMAddMenuItem(sub, "Somewhere on the left side", pickAction, (void *)(intptr_t)41);
	WMAddMenuSubmenu(root, "Position", sub);
	WMAddMenuItem(root, "Hide Icons", pickAction, (void *)(intptr_t)40);
	WMHeadlessSetOutputs(b, outputs, 2);

	area = WMGetScreenAreaAt(tScreen, 410, 10);
	CHECK_INT(area.pos.x, 400);
	CHECK_INT((int)area.size.width, 400);
	area = WMGetScreenAreaAt(tScreen, 900, 10);	/* outside: the nearest */
	CHECK_INT(area.pos.x, 400);

	rw = (int)WMGetMenuSize(root).width;
	sw = (int)WMGetMenuSize(sub).width;
	/* a click at the left edge of the right monitor: all of it on the right one */
	WMPopUpMenuAtPoint(root, NULL, 402, 100);
	WMFlushScreen(tScreen);
	p = WMGetViewScreenPosition(WMGetMenuView(root));
	CHECK_INT(p.x, 400);
	WMCloseMenu(root);
	/* at the right edge of the left monitor: all of it on the left one */
	WMPopUpMenuAtPoint(root, NULL, 398, 100);
	WMFlushScreen(tScreen);
	p = WMGetViewScreenPosition(WMGetMenuView(root));
	CHECK_INT(p.x, 400 - rw);
	/* its submenu opens to the left, not onto the right monitor (the sides overlap by a line) */
	motionAt(root, 20, th + 5, MotionNotify);
	CHECK(WMIsMenuVisible(sub));
	sp = WMGetViewScreenPosition(WMGetMenuView(sub));
	CHECK_INT(sp.x, 400 - rw - sw + 1);
	WMCloseMenu(root);
	/* asked at a corner on the right monitor: kept on it */
	WMPopUpMenuFromView(root, NULL, 790, 100);
	WMFlushScreen(tScreen);
	p = WMGetViewScreenPosition(WMGetMenuView(root));
	CHECK_INT(p.x, 800 - rw);
	CHECK(p.x >= 400);
	WMCloseMenu(root);

	WMHeadlessSetOutputs(b, NULL, 0);
	area = WMGetScreenAreaAt(tScreen, 410, 10);
	CHECK_INT(area.pos.x, 0);
	CHECK_INT((int)area.size.width, 800);
	WMDestroyMenu(root);
}

/* Window Maker's old text menus: MENU/END, SHORTCUT, comments, #include, #define, #ifdef */
static void testTextMenu(void)
{
	static const WMMenuCommands commands = { menuRun, NULL, NULL };
	char path[400], inc[400];
	WMMenu *menu, *sub;
	FILE *fp;

	snprintf(inc, sizeof(inc), "%s/more.menu", root);
	fp = fopen(inc, "w");
	if (fp) {
		fputs("\"Included\" EXEC included\n", fp);
		fclose(fp);
	}
	snprintf(path, sizeof(path), "%s/old.menu", root);
	fp = fopen(path, "w");
	if (fp) {
		fputs("/*\n * a comment\n */\n#define TERM xterm -sb\n#define HAVE_X\n"
		      "\"Applications\" MENU\n"
		      "  \"Info\" MENU\n"
		      "    \"Info Panel\" INFO_PANEL // a comment\n"
		      "  \"Info\" END\n"
		      "  \"XTerm\" SHORTCUT Mod1+x EXEC TERM\n"
		      "  \"Long\" SHEXEC echo one \\\n    two\n"
		      "#ifdef HAVE_X\n  Yes EXEC yes\n#else\n  No EXEC no\n#endif\n"
		      "#ifndef HAVE_X\n  Never EXEC never\n#endif\n"
		      "#include \"more.menu\"\n"
		      "  Exit EXIT\n"
		      "\"Applications\" END\n", fp);
		fclose(fp);
	}
	menu = WMCreateMenuFromFile(tScreen, path, &commands);
	CHECK(menu != NULL);
	if (menu == NULL)
		return;
	CHECK(strcmp(WMGetMenuTitle(menu), "Applications") == 0);
	/* Info, XTerm, Long, Yes, Included, Exit */
	CHECK_INT(WMGetMenuItemCount(menu), 6);
	sub = WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, 0));
	CHECK(sub != NULL && WMGetMenuItemCount(sub) == 1);
	CHECK(WMGetMenuItemShortcut(WMGetMenuItemAt(menu, 1)) &&
	      strcmp(WMGetMenuItemShortcut(WMGetMenuItemAt(menu, 1)), "Mod1+x") == 0);
	WMPerformMenuItem(WMGetMenuItemAt(menu, 1));
	CHECK(strcmp(ranParameter, "xterm -sb") == 0);
	WMPerformMenuItem(WMGetMenuItemAt(menu, 2));
	CHECK(strcmp(ranCommand, "SHEXEC") == 0 && strstr(ranParameter, "one") && strstr(ranParameter, "two"));
	CHECK(strcmp(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 3)), "Yes") == 0);
	CHECK(strcmp(WMGetMenuItemTitle(WMGetMenuItemAt(menu, 4)), "Included") == 0);
	WMDestroyMenu(menu);
}

/* a launcher of the same name stands in for a program a .desktop file starts by its full path */
static void testLauncherOverrides(void)
{
	char dir[400], path[500], out[500], de[500];
	WMDesktopEntry *e;
	FILE *fp;
	int i;

	snprintf(dir, sizeof(dir), "%s/launchers", root);
	mkdir(dir, 0755);
	snprintf(out, sizeof(out), "%s/launched.txt", root);
	snprintf(path, sizeof(path), "%s/fakebrowser", dir);
	fp = fopen(path, "w");
	if (fp) {
		fprintf(fp, "#!/bin/sh\necho \"$@\" > '%s'\n", out);
		fclose(fp);
	}
	chmod(path, 0755);
	snprintf(de, sizeof(de), "%s/fake.desktop", root);
	fp = fopen(de, "w");
	if (fp) {
		fputs("[Desktop Entry]\nType=Application\nName=Fake\nExec=/nonexistent/bin/fakebrowser --page %u\n", fp);
		fclose(fp);
	}
	e = WMReadDesktopEntry(de, "fake.desktop");
	CHECK(e != NULL);
	if (e == NULL)
		return;
	WMSetLauncherOverrides(dir);
	CHECK(WMLaunchDesktopEntry(e, NULL, 0) > 0);
	WMSetLauncherOverrides(NULL);
	for (i = 0; i < 100 && access(out, R_OK) != 0; i++)
		waitTimers(20);
	CHECK(access(out, R_OK) == 0);
	WMFreeDesktopEntry(e);
}

/* Window Maker's textures: solid, gradients, multi and interwoven gradients, colors alone */
static void testTextures(void)
{
	static const char *const texts[] = {
		"(solid, \"rgb:50/50/75\")", "(hgradient, black, white)", "(mvgradient, red, green, blue)",
		"(igradient, red, blue, 2, white, black, 3)", "\"#ff0000\"", "(function, lib, f)",
	};
	int i;

	for (i = 0; i < 6; i++) {
		WMPropList *t = WMCreatePropListFromDescription(texts[i]);
		RImage *img = t ? WMRenderTexture(t, 40, 20) : NULL;

		if (i == 5) {
			CHECK(img == NULL);	/* plugins are not ours */
		} else {
			CHECK(img != NULL);
			if (img) {
				int bpp = img->format == RRGBAFormat ? 4 : 3;
				unsigned char *first = img->data, *last = img->data + (size_t)(40 * 20 - 1) * bpp;

				CHECK_INT(img->width, 40);
				CHECK_INT(img->height, 20);
				if (i == 0)
					CHECK(first[0] == 0x50 && first[1] == 0x50 && first[2] == 0x75);
				if (i == 1)
					CHECK(first[0] < 20 && last[0] > 235);	/* black at the left, white at the right */
				if (i == 4)
					CHECK(first[0] == 255 && first[1] == 0);
				RReleaseImage(img);
			}
		}
		if (t)
			WMReleasePropList(t);
	}
}

/* a dconf database (GVDB) with string keys under /org/gnome/desktop/interface/ */
static void writeDconf(const char *const *keys, const char *const *values, int n)
{
	unsigned char buf[2048];
	size_t items = 24 + 8 + 4, strings, end, at;
	char path[512];
	FILE *f;
	int i;

	memset(buf, 0, sizeof(buf));
	strings = items + (size_t)(n + 1) * 24;
	at = strings;
	memcpy(buf, "GVariant", 8);
	/* item 0: the directory, the parent of the others */
	{
		const char *dir = "/org/gnome/desktop/interface/";
		unsigned char *it = buf + items;
		size_t kl = strlen(dir);

		it[4] = it[5] = it[6] = it[7] = 0xff;
		it[8] = (unsigned char)at;
		it[9] = (unsigned char)(at >> 8);
		it[12] = (unsigned char)kl;
		it[14] = 'L';
		memcpy(buf + at, dir, kl);
		at += kl;
	}
	for (i = 0; i < n; i++) {
		unsigned char *it = buf + items + (size_t)(i + 1) * 24;
		size_t kl = strlen(keys[i]), vl = strlen(values[i]);

		it[8] = (unsigned char)at;
		it[9] = (unsigned char)(at >> 8);
		it[12] = (unsigned char)kl;
		it[14] = 'v';
		memcpy(buf + at, keys[i], kl);
		at += kl;
		it[16] = (unsigned char)at;
		it[17] = (unsigned char)(at >> 8);
		memcpy(buf + at, values[i], vl);
		at += vl + 2;	/* "value\0" then "\0" */
		buf[at++] = 's';
		it[20] = (unsigned char)at;
		it[21] = (unsigned char)(at >> 8);
	}
	end = strings;	/* the hash table ends with its items */
	buf[16] = 24;
	buf[20] = (unsigned char)end;
	buf[21] = (unsigned char)(end >> 8);
	buf[24 + 4] = 1;	/* one bucket, no bloom filter */
	makeDir("dconf");
	snprintf(path, sizeof(path), "%s/dconf/user", root);
	f = fopen(path, "wb");
	if (f) {
		fwrite(buf, 1, at, f);
		fclose(f);
	}
}

static void testDesktopColors(void)
{
	WMDesktopColors c;
	const char *keys[] = { "gtk-theme", "color-scheme", "accent-color" };
	const char *adw[] = { "Adwaita", "prefer-dark", "teal" };
	const char *own[] = { "Mytheme", "default", "teal" };
	char path[512];

	unsetenv("GTK_THEME");
	unsetenv("QT_QPA_PLATFORMTHEME");
	unsetenv("QT_STYLE_OVERRIDE");
	setenv("XDG_CONFIG_DIRS", "/nonexistent", 1);
	setenv("XDG_CONFIG_HOME", root, 1);	/* testui.h points it away */

	/* nothing configured: Adwaita and Breeze */
	CHECK(WMGetDesktopColors("gtk", &c));
	CHECK_STR(c.window, "#fafafb");
	CHECK(!c.dark);
	CHECK(WMGetDesktopColors("qt", &c));
	CHECK_STR(c.window, "#eff0f1");
	CHECK(!WMGetDesktopColors("motif", &c));
	CHECK_STR(WMDesktopToolkit(), "gtk");

	/* GNOME's settings in dconf: dark Adwaita with the teal accent */
	writeDconf(keys, adw, 3);
	CHECK(WMGetDesktopColors("gtk", &c));
	CHECK_STR(c.window, "#222226");
	CHECK_STR(c.accent, "#2190a4");
	CHECK_STR(c.selected, "#2190a4");
	CHECK(c.dark);

	/* a theme with its own colors, named references, rgba over the face, an @import */
	makeDir("share/themes");
	makeDir("share/themes/Mytheme");
	makeDir("share/themes/Mytheme/gtk-3.0");
	writeFile("share/themes/Mytheme/gtk-3.0/gtk.css",
		  "/* @define-color theme_bg_color #000000; */\n"
		  "@import url(\"colors.css\");\n"
		  "@define-color theme_fg_color rgba(0, 0, 0, 0.5);\n"
		  "@define-color theme_base_color @my_base;\n");
	writeFile("share/themes/Mytheme/gtk-3.0/colors.css",
		  "@define-color my_base #fefefe;\n@define-color theme_bg_color #e0e0e0;\n"
		  "@define-color theme_selected_bg_color #aa3300;\n");
	writeDconf(keys, own, 3);
	CHECK(WMGetDesktopColors("gtk", &c));
	CHECK_STR(c.source, "gtk:Mytheme");
	CHECK_STR(c.window, "#e0e0e0");
	CHECK_STR(c.windowText, "#707070");
	CHECK_STR(c.base, "#fefefe");
	CHECK_STR(c.selected, "#aa3300");
	CHECK_STR(c.accent, "#aa3300");	/* the theme's, not GNOME's */

	/* the user's gtk.css comes last */
	makeDir("gtk-4.0");
	writeFile("gtk-4.0/gtk.css", "@define-color accent_bg_color #123456;\n");
	CHECK(WMGetDesktopColors("gtk", &c));
	CHECK_STR(c.accent, "#123456");
	snprintf(path, sizeof(path), "%s/gtk-4.0/gtk.css", root);
	unlink(path);

	/* GTK_THEME wins */
	setenv("GTK_THEME", "Adwaita:dark", 1);
	CHECK(WMGetDesktopColors("gtk", &c));
	CHECK_STR(c.window, "#222226");
	unsetenv("GTK_THEME");

	/* KDE: kdeglobals, and the desktop is Qt's */
	writeFile("kdeglobals", "[General]\nColorScheme=BreezeDark\nAccentColor=61,174,233\n\n"
				"[Colors:Window]\nBackgroundNormal=49,54,59\nForegroundNormal=252,252,252\n\n"
				"[Colors:View]\nBackgroundNormal=35,38,41\n\n"
				"[Colors:Selection]\nBackgroundNormal=61,174,233\nForegroundNormal=255,255,255\n");
	setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
	CHECK_STR(WMDesktopToolkit(), "qt");
	CHECK(WMGetDesktopColors("desktop", &c));
	CHECK_STR(c.source, "kde:BreezeDark");
	CHECK_STR(c.window, "#31363b");
	CHECK_STR(c.base, "#232629");
	CHECK(c.dark);
	setenv("XDG_CURRENT_DESKTOP", "Waymaker:GNOME", 1);

	/* qt6ct with a custom palette (#aarrggbb, QPalette's order) */
	makeDir("qt6ct");
	snprintf(path, sizeof(path), "[Appearance]\ncustom_palette=true\ncolor_scheme_path=%s/qt6ct/my.conf\n", root);
	writeFile("qt6ct/qt6ct.conf", path);
	writeFile("qt6ct/my.conf",
		  "[ColorScheme]\nactive_colors=#ff101010, #ffcccccc, #ffffffff, #ffcacaca, #ff9f9f9f, #ffb8b8b8, "
		  "#ff202020, #ffffffff, #ff000000, #fff8f8f8, #ffdddddd, #ff767676, #ff308cc6, #fffefefe, "
		  "#ff0000ff, #ffff00ff, #fff5f5f5, #ff000000, #ffffffdc, #ff000000, #ff808080, #ff11aa22\n");
	setenv("QT_QPA_PLATFORMTHEME", "qt6ct", 1);
	CHECK(WMGetDesktopColors("qt", &c));
	CHECK_STR(c.source, "qt6ct:my.conf");
	CHECK_STR(c.window, "#dddddd");
	CHECK_STR(c.windowText, "#101010");
	CHECK_STR(c.base, "#f8f8f8");
	CHECK_STR(c.selected, "#308cc6");
	CHECK_STR(c.accent, "#11aa22");

	/* Kvantum: a dark variant inside its theme's folder */
	unsetenv("QT_QPA_PLATFORMTHEME");
	setenv("QT_STYLE_OVERRIDE", "kvantum", 1);
	makeDir("Kvantum");
	makeDir("Kvantum/KvTest");
	writeFile("Kvantum/kvantum.kvconfig", "[General]\ntheme=KvTestDark\n");
	writeFile("Kvantum/KvTest/KvTestDark.kvconfig",
		  "[GeneralColors]\nwindow.color=#2a2a2a\nbase.color=#202020\ntext.color=#eeeeee\n"
		  "highlight.color=#5577aa\nhighlight.text.color=#ffffff\n");
	CHECK(WMGetDesktopColors("qt", &c));
	CHECK_STR(c.source, "kvantum:KvTestDark");
	CHECK_STR(c.window, "#2a2a2a");
	CHECK_STR(c.windowText, "#eeeeee");
	CHECK_STR(c.selected, "#5577aa");
	unsetenv("QT_STYLE_OVERRIDE");

}


/* --- the applications menu of the Desktop Menu Specification (xdgmenu.c) --- */

static WMAppMenuNode *child(WMAppMenuNode *menu, const char *id)
{
	int i;

	for (i = 0; menu && i < menu->count; i++)
		if (menu->items[i]->id && strcmp(menu->items[i]->id, id) == 0)
			return menu->items[i];
	return NULL;
}

/* the names of a menu's items, a separator "-", a hidden one "(h)" */
static char *names(WMAppMenuNode *menu)
{
	static char buf[512];
	int i;

	buf[0] = 0;
	for (i = 0; menu && i < menu->count; i++) {
		WMAppMenuNode *n = menu->items[i];

		strncat(buf, i ? "," : "", sizeof(buf) - strlen(buf) - 1);
		strncat(buf, n->kind == WMAppMenuSeparator ? "-" : n->name ? n->name : "?", sizeof(buf) - strlen(buf) - 1);
		if (!n->visible)
			strncat(buf, "(h)", sizeof(buf) - strlen(buf) - 1);
	}
	return buf;
}

/* without a .menu file: a submenu for each main category, Other last */
static void testAppMenuBuiltin(void)
{
	WMAppMenuNode *t = WMReadApplicationsMenu(False);

	CHECK_STR(t->id, "Applications");
	/* Accessories (its .directory, localized), Graphics (the built-in name, translated), then Other */
	CHECK_STR(names(t), "Acessórios,Configurações,Gráficos,Sistema,Outros");
	/* in System and Settings: in Settings only */
	CHECK_STR(names(child(t, "Settings")), "Printers");
	CHECK_STR(names(child(t, "System")), "Monitor");
	CHECK_STR(names(child(t, "Utility")), "Editor de Texto,Painter");
	CHECK_STR(names(child(t, "Graphics")), "Painter");
	CHECK_STR(names(child(t, "Other")), "Shell Tool");	/* only what no other menu took */
	CHECK_STR(child(t, "Utility") ? child(t, "Utility")->icon : "", "applications-utilities");
	WMFreeApplicationsMenu(t);
	/* Waymaker's waymaker-applications.menu (XDG_MENU_PREFIX=waymaker-) is the same menu */
	{
		FILE *in = fopen("../src/data/waymaker-applications.menu", "r");
		char text[8192], dirs[600], before[512];
		size_t n = in ? fread(text, 1, sizeof(text) - 1, in) : 0;
		const char *old = getenv("XDG_CONFIG_DIRS");

		if (in) {
			fclose(in);
			text[n] = 0;
			makeDir("shipped");
			makeDir("shipped/menus");
			writeFile("shipped/menus/waymaker-applications.menu", text);
			t = WMReadApplicationsMenu(False);
			snprintf(before, sizeof(before), "%s|%s", names(t), names(child(t, "Utility")));
			WMFreeApplicationsMenu(t);
			snprintf(dirs, sizeof(dirs), "%s/shipped", root);
			setenv("XDG_CONFIG_DIRS", dirs, 1);
			setenv("XDG_MENU_PREFIX", "waymaker-", 1);
			t = WMReadApplicationsMenu(False);
			snprintf(text, sizeof(text), "%s|%s", names(t), names(child(t, "Utility")));
			CHECK_STR(text, before);
			WMFreeApplicationsMenu(t);
			unsetenv("XDG_MENU_PREFIX");
			if (old)
				setenv("XDG_CONFIG_DIRS", old, 1);
			else
				unsetenv("XDG_CONFIG_DIRS");
		}
	}
}

static char saved[4][512];
static const char *const xdgVars[4] = { "XDG_DATA_HOME", "XDG_DATA_DIRS", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS" };

/* a system (sys, etc) and a user (user, cfg) side of their own, with a system menu */
static void menuWorld(Bool on)
{
	char path[600];
	int i;

	if (!on) {
		for (i = 0; i < 4; i++) {
			if (saved[i][0])
				setenv(xdgVars[i], saved[i], 1);
			else
				unsetenv(xdgVars[i]);
		}
		return;
	}
	for (i = 0; i < 4; i++)
		snprintf(saved[i], sizeof(saved[i]), "%s", getenv(xdgVars[i]) ? getenv(xdgVars[i]) : "");
	makeDir("sys");
	makeDir("sys/applications");
	makeDir("sys/desktop-directories");
	makeDir("etc");
	makeDir("etc/menus");
	makeDir("user");
	makeDir("cfg");
	writeFile("sys/applications/editor.desktop",
		  "[Desktop Entry]\nType=Application\nName=Editor\nName[pt_BR]=Editor\nExec=editor\nCategories=Utility;\n");
	writeFile("sys/applications/painter.desktop",
		  "[Desktop Entry]\nType=Application\nName=Painter\nExec=paint\nCategories=Graphics;Utility;\n");
	writeFile("sys/applications/shell.desktop",
		  "[Desktop Entry]\nType=Application\nName=Shell\nExec=top\nTerminal=true\n");
	writeFile("sys/applications/quiet.desktop",
		  "[Desktop Entry]\nType=Application\nName=Quiet\nExec=q\nNoDisplay=true\n");
	writeFile("sys/desktop-directories/Tools.directory",
		  "[Desktop Entry]\nType=Directory\nName=Tools\nIcon=tools-icon\n");
	writeFile("etc/menus/applications.menu",
		  "<!DOCTYPE Menu PUBLIC \"-//freedesktop//DTD Menu 1.0//EN\" \"menu.dtd\">\n"
		  "<Menu><Name>Applications</Name><DefaultAppDirs/><DefaultDirectoryDirs/>\n"
		  " <!-- Utility, but not what Graphics has -->\n"
		  " <Menu><Name>Tools</Name><Directory>Tools.directory</Directory>\n"
		  "  <Include><And><Category>Utility</Category><Not><Category>Graphics</Category></Not></And>"
		  "<Filename>shell.desktop</Filename></Include>\n"
		  "  <Layout><Filename>shell.desktop</Filename><Separator/><Merge type=\"menus\"/>"
		  "<Merge type=\"files\"/></Layout>\n"
		  " </Menu>\n"
		  " <Menu><Name>Art</Name><Include><Category>Graphics</Category></Include></Menu>\n"
		  " <Menu><Name>Gone</Name><Include><All/></Include><Deleted/></Menu>\n"
		  " <Menu><Name>Rest</Name><OnlyUnallocated/><Include><All/></Include></Menu>\n"
		  " <MergeFile>extra.menu</MergeFile>\n"
		  " <Move><Old>Art</Old><New>Tools/Art</New></Move>\n"
		  "</Menu>\n");
	writeFile("etc/menus/extra.menu",
		  "<Menu><Name>Extra</Name><Menu><Name>Tools</Name>"
		  "<Exclude><Filename>editor.desktop</Filename></Exclude></Menu></Menu>\n");
	snprintf(path, sizeof(path), "%s/user", root);
	setenv("XDG_DATA_HOME", path, 1);
	snprintf(path, sizeof(path), "%s/sys", root);
	setenv("XDG_DATA_DIRS", path, 1);
	snprintf(path, sizeof(path), "%s/cfg", root);
	setenv("XDG_CONFIG_HOME", path, 1);
	snprintf(path, sizeof(path), "%s/etc", root);
	setenv("XDG_CONFIG_DIRS", path, 1);
}

static void testAppMenuSpec(void)
{
	WMAppMenuNode *t, *tools;

	menuWorld(True);
	t = WMReadApplicationsMenu(False);
	/* Gone deleted; Art moved into Tools; Rest has what no menu took */
	CHECK_STR(names(t), "Rest,Tools");
	tools = child(t, "Tools");
	CHECK_STR(tools ? tools->icon : "", "tools-icon");
	/* the Layout: shell, a separator, the menus, the files (editor excluded by the merged file) */
	CHECK_STR(names(tools), "Shell,-,Art");
	CHECK_STR(names(child(tools, "Art")), "Painter");
	CHECK_STR(names(child(t, "Rest")), "Editor");	/* Quiet is NoDisplay */
	WMFreeApplicationsMenu(t);
	/* for editing: the hidden ones too */
	t = WMReadApplicationsMenu(True);
	CHECK_STR(names(child(t, "Tools")), "Shell,-,Art,Editor(h)");
	CHECK_STR(names(child(t, "Rest")), "Editor,Quiet(h)");
	WMFreeApplicationsMenu(t);
	menuWorld(False);
}

static Bool fileHas(const char *rel, const char *text)
{
	char path[600], buf[8192];
	FILE *f;
	size_t n;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	f = fopen(path, "r");
	if (f == NULL)
		return False;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	buf[n] = 0;
	fclose(f);
	return strstr(buf, text) != NULL;
}

static Bool exists(const char *rel)
{
	char path[600];

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	return access(path, F_OK) == 0;
}

/* each edit as alacarte makes it, read back */
static void testAppMenuEdit(void)
{
	WMAppMenuNode *t, *n;

	menuWorld(True);
	/* hiding: an Exclude in the user's menu, which merges the system's */
	t = WMReadApplicationsMenu(True);
	CHECK(WMAppMenuSetVisible(child(child(t, "Tools"), "shell.desktop"), False));
	WMFreeApplicationsMenu(t);
	CHECK(fileHas("cfg/menus/applications.menu", "<MergeFile type=\"parent\">"));
	CHECK(fileHas("cfg/menus/applications.menu", "<Exclude>"));
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(child(t, "Tools")), "Art");
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	CHECK_STR(names(child(t, "Tools")), "Shell(h),-,Art,Editor(h)");
	CHECK(WMAppMenuSetVisible(child(child(t, "Tools"), "shell.desktop"), True));
	WMFreeApplicationsMenu(t);
	/* a new menu, empty: only the editor shows it */
	t = WMReadApplicationsMenu(True);
	CHECK(WMAppMenuNewMenu(t, -1, "folder", "My Apps", "mine"));
	WMFreeApplicationsMenu(t);
	CHECK(exists("user/desktop-directories/My-Apps.directory"));
	t = WMReadApplicationsMenu(False);
	CHECK(child(t, "My-Apps") == NULL);
	WMFreeApplicationsMenu(t);
	/* two launchers and a separator in it */
	t = WMReadApplicationsMenu(True);
	n = child(t, "My-Apps");
	CHECK_STR(n ? n->name : "", "My Apps");
	CHECK(n && WMAppMenuNewEntry(n, -1, "hello-icon", "Hello", "Says hello", "hello --loud", False));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	n = child(t, "My-Apps");
	CHECK(n && WMAppMenuNewSeparator(n, 0));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	n = child(t, "My-Apps");
	CHECK(n && WMAppMenuNewEntry(n, 0, NULL, "World", NULL, "world", True));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(child(t, "My-Apps")), "World,-,Hello");
	n = child(child(t, "My-Apps"), "Hello.desktop");
	CHECK_STR(n ? n->exec : "", "hello --loud");
	CHECK_STR(n ? n->comment : "", "Says hello");
	CHECK(n && !n->terminal);
	WMFreeApplicationsMenu(t);
	/* moved to the top: the Layout written in the new order */
	t = WMReadApplicationsMenu(True);
	CHECK(WMAppMenuMove(child(child(t, "My-Apps"), "Hello.desktop"), child(t, "My-Apps"), 0));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	CHECK_STR(names(child(t, "My-Apps")), "Hello,World,-");
	/* the separator back between them */
	n = child(t, "My-Apps");
	CHECK(n && n->count == 3 && WMAppMenuMove(n->items[2], n, 1));
	WMFreeApplicationsMenu(t);
	/* properties: a copy of the system file in the user's applications */
	t = WMReadApplicationsMenu(True);
	CHECK_STR(names(child(t, "My-Apps")), "Hello,-,World");
	n = child(child(t, "Rest"), "editor.desktop");
	CHECK(n && WMAppMenuEditEntry(n, "ed-icon", "Writer", "Writes", "editor -w", False));
	n = child(child(t, "My-Apps"), "Hello.desktop");
	CHECK(n && !WMAppMenuCanRevert(n));	/* only the user has it */
	WMFreeApplicationsMenu(t);
	CHECK(fileHas("user/applications/editor.desktop", "Name=Writer"));
	CHECK(!fileHas("user/applications/editor.desktop", "Name[pt_BR]"));
	t = WMReadApplicationsMenu(False);
	n = child(child(t, "Rest"), "editor.desktop");
	CHECK_STR(n ? n->name : "", "Writer");
	CHECK_STR(n ? n->icon : "", "ed-icon");
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	n = child(child(t, "Rest"), "editor.desktop");
	CHECK(n && WMAppMenuCanRevert(n));
	CHECK(n && WMAppMenuRevert(n));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(child(t, "Rest")), "Editor");
	/* a menu renamed (its .directory copied), then back */
	CHECK(child(t, "Tools") && WMAppMenuEditMenu(child(t, "Tools"), "tools-icon", "Utilities", NULL));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(t), "Rest,Utilities,My Apps");	/* the new menu where it was put: last */
	CHECK(child(t, "Tools") && WMAppMenuCanRevert(child(t, "Tools")));
	CHECK(child(t, "Tools") && WMAppMenuRevert(child(t, "Tools")));
	WMFreeApplicationsMenu(t);
	/* an entry into another menu, a menu into another */
	t = WMReadApplicationsMenu(True);
	n = child(child(child(t, "Tools"), "Art"), "painter.desktop");
	CHECK(n && WMAppMenuMove(n, child(t, "My-Apps"), -1));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(True);
	CHECK(child(t, "My-Apps") && WMAppMenuMove(child(t, "My-Apps"), child(t, "Tools"), 0));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(t), "Rest,Tools");
	CHECK_STR(names(child(t, "Tools")), "My Apps,Shell");	/* Art is empty now, no separator last */
	CHECK_STR(names(child(child(t, "Tools"), "My-Apps")), "Hello,-,World,Painter");
	WMFreeApplicationsMenu(t);
	/* deleted: an entry hidden for good, a menu Deleted */
	t = WMReadApplicationsMenu(True);
	n = child(child(child(t, "Tools"), "My-Apps"), "World.desktop");
	CHECK(n && WMAppMenuDelete(n));
	CHECK(child(t, "Rest") && WMAppMenuDelete(child(t, "Rest")));
	WMFreeApplicationsMenu(t);
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(t), "Tools");
	CHECK_STR(names(child(child(t, "Tools"), "My-Apps")), "Hello,-,Painter");
	/* the system's again: the user's .menu gone */
	CHECK(WMAppMenuRestoreSystem(t));
	WMFreeApplicationsMenu(t);
	CHECK(!exists("cfg/menus/applications.menu"));
	t = WMReadApplicationsMenu(False);
	CHECK_STR(names(t), "Rest,Tools");
	CHECK_STR(names(child(t, "Tools")), "Shell,-,Art");
	WMFreeApplicationsMenu(t);
	/* noticed: a new application changes the stamp */
	{
		unsigned long before = WMApplicationsMenuStamp();

		writeFile("sys/applications/new.desktop", "[Desktop Entry]\nType=Application\nName=New\nExec=n\n");
		CHECK(WMApplicationsMenuStamp() != before);
	}
	menuWorld(False);
}

/* a file with its text in a tree standing for / */
static void putFile(const char *root, const char *path, const char *text, int mode)
{
	char file[600], dir[600], *slash;
	FILE *f;

	snprintf(file, sizeof(file), "%s%s", root, path);
	snprintf(dir, sizeof(dir), "%s", file);
	for (slash = dir + strlen(root) + 1; (slash = strchr(slash, '/')) != NULL; slash++) {
		*slash = 0;
		mkdir(dir, 0700);
		*slash = '/';
	}
	f = fopen(file, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	chmod(file, (mode_t)mode);
}

/* the dockapps offered: installed and able to work on that computer */
static void testDockApps(void)
{
	char root[256], cmd[400];
	const WMDockAppInfo *clock = WMDockAppFind("wayclock"), *bt = WMDockAppFind("/usr/bin/waybluetooth --x");
	const WMDockAppInfo *bat = WMDockAppFind("waybattery"), *net = WMDockAppFind("waynetgraph --interval 2");
	const char *why;
	char *oldHome, *oldDirs;

	snprintf(root, sizeof(root), "/tmp/wings-dockapps-%ld", (long)getpid());
	mkdir(root, 0700);
	/* the dockapps folder: none of this computer's */
	oldHome = getenv("XDG_DATA_HOME") ? wstrdup(getenv("XDG_DATA_HOME")) : NULL;
	oldDirs = getenv("XDG_DATA_DIRS") ? wstrdup(getenv("XDG_DATA_DIRS")) : NULL;
	snprintf(cmd, sizeof(cmd), "%s/home", root);
	setenv("XDG_DATA_HOME", cmd, 1);
	snprintf(cmd, sizeof(cmd), "%s/usr/share", root);
	setenv("XDG_DATA_DIRS", cmd, 1);
	WMRescanDockApps();
	CHECK(WMDockAppCount() == 10);
	CHECK(clock != NULL && bt != NULL && bat != NULL);
	CHECK(net != NULL && strcmp(net->program, "waynetwork") == 0);	/* the old name */
	CHECK(WMDockAppFind("firefox") == NULL);
	putFile(root, "/bin/wayclock", "", 0755);
	putFile(root, "/bin/waybluetooth", "", 0755);
	putFile(root, "/bin/waybattery", "", 0755);
	W_SetDockAppsRoot(root, "/bin");
	CHECK(WMDockAppCheck(clock, &why) == WMDockAppAvailable && why == NULL);
	CHECK(WMDockAppCheck(WMDockAppFind("wayeyes"), &why) == WMDockAppNotInstalled && why != NULL);
	/* no adapter, no bluetoothctl: not offered */
	CHECK(WMDockAppCheck(bt, &why) == WMDockAppCannotRun);
	CHECK(why && strcmp(why, "Needs bluetoothctl (BlueZ)") == 0);
	putFile(root, "/bin/bluetoothctl", "", 0755);
	CHECK(WMDockAppCheck(bt, &why) == WMDockAppCannotRun && !WMHasBluetooth());
	putFile(root, "/sys/class/bluetooth/hci0/type", "", 0644);
	CHECK(WMDockAppCheck(bt, NULL) == WMDockAppAvailable && WMHasBluetooth());
	/* a mouse's battery is not the computer's */
	putFile(root, "/sys/class/power_supply/hidpp_battery_0/type", "Battery\n", 0644);
	putFile(root, "/sys/class/power_supply/hidpp_battery_0/scope", "Device\n", 0644);
	CHECK(!WMHasBattery() && WMDockAppCheck(bat, NULL) == WMDockAppCannotRun);
	putFile(root, "/sys/class/power_supply/BAT0/type", "Battery\n", 0644);
	CHECK(WMHasBattery() && WMDockAppCheck(bat, NULL) == WMDockAppAvailable);
	CHECK(!WMHasSoundServerClient() && !WMHasNetworkManagerClient());
	/* a dockapp made apart joins them with its file in waymaker/dockapps, the user's hiding the system's */
	putFile(root, "/usr/share/waymaker/dockapps/wmdoom.desktop",
		"[Desktop Entry]\nType=Application\nName=Doom\nComment=The marine\nExec=wmdoom --wad x\n"
		"Icon=wmdoom\n", 0644);
	putFile(root, "/usr/share/waymaker/dockapps/wmother.desktop",
		"[Desktop Entry]\nName=Other\nExec=wmother\nX-Waymaker-Needs=battery\n", 0644);
	putFile(root, "/home/waymaker/dockapps/wmother.desktop", "[Desktop Entry]\nName=Other\nExec=wmother\nHidden=true\n",
		0644);
	putFile(root, "/usr/share/waymaker/dockapps/wayclock.desktop", "[Desktop Entry]\nName=Clock\nExec=wayclock\n", 0644);
	WMRescanDockApps();
	CHECK(WMDockAppCount() == 11);
	{
		const WMDockAppInfo *doom = WMDockAppFind("/usr/bin/wmdoom");

		CHECK(doom != NULL && doom->external && strcmp(doom->title, "Doom") == 0);
		CHECK(doom && strcmp(doom->command, "wmdoom --wad x") == 0 && strcmp(doom->icon, "wmdoom") == 0);
		CHECK(WMDockAppFind("wmother") == NULL);
		CHECK(WMDockAppCheck(doom, NULL) == WMDockAppNotInstalled);
		putFile(root, "/bin/wmdoom", "", 0755);
		CHECK(WMDockAppCheck(doom, NULL) == WMDockAppAvailable);
	}
	/* running: by the name the kernel keeps */
	putFile(root, "/proc/4242/comm", "waybattery\n", 0644);
	putFile(root, "/proc/77/comm", "waybatteryx\n", 0644);
	CHECK(WMProgramRunning("waybattery") == 4242);
	CHECK(WMProgramRunning("wayclock") == 0);
	W_SetDockAppsRoot(NULL, NULL);
	if (oldHome)
		setenv("XDG_DATA_HOME", oldHome, 1);
	else
		unsetenv("XDG_DATA_HOME");
	if (oldDirs)
		setenv("XDG_DATA_DIRS", oldDirs, 1);
	else
		unsetenv("XDG_DATA_DIRS");
	wfree(oldHome);
	wfree(oldDirs);
	WMRescanDockApps();
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	CHECK(system(cmd) == 0);
}

/* the screen's light (the firmware's before the GPU's) and the keyboard's, in percent */
static void testBacklight(void)
{
	char root[256], cmd[400], device[64], value[16];
	FILE *f;
	int max = 0;

	snprintf(root, sizeof(root), "/tmp/wings-backlight-%ld", (long)getpid());
	mkdir(root, 0700);
	W_SetBacklightRoot(root);
	CHECK(WMLightGet(WMLightScreen) == -1 && !WMLightSet(WMLightScreen, 50));
	putFile(root, "/sys/class/backlight/intel_backlight/type", "raw\n", 0644);
	putFile(root, "/sys/class/backlight/intel_backlight/max_brightness", "1000\n", 0644);
	putFile(root, "/sys/class/backlight/intel_backlight/brightness", "250\n", 0644);
	putFile(root, "/sys/class/backlight/acpi_video0/type", "firmware\n", 0644);
	putFile(root, "/sys/class/backlight/acpi_video0/max_brightness", "20\n", 0644);
	putFile(root, "/sys/class/backlight/acpi_video0/brightness", "10\n", 0644);
	CHECK(WMLightFind(WMLightScreen, device, sizeof(device), &max) && strcmp(device, "acpi_video0") == 0 && max == 20);
	CHECK_INT(WMLightGet(WMLightScreen), 50);
	CHECK(WMLightSet(WMLightScreen, 75));
	CHECK_INT(WMLightGet(WMLightScreen), 75);
	CHECK(WMLightSet(WMLightScreen, 0));	/* never black */
	snprintf(cmd, sizeof(cmd), "%s/sys/class/backlight/acpi_video0/brightness", root);
	f = fopen(cmd, "r");
	CHECK(f && fgets(value, sizeof(value), f) && atoi(value) == 1);
	if (f)
		fclose(f);
	CHECK(WMLightSteps(WMLightKeyboard) == 0);
	putFile(root, "/sys/class/leds/tpacpi::kbd_backlight/max_brightness", "2\n", 0644);
	putFile(root, "/sys/class/leds/tpacpi::kbd_backlight/brightness", "0\n", 0644);
	CHECK_INT(WMLightSteps(WMLightKeyboard), 2);
	CHECK(WMLightSet(WMLightKeyboard, 50) && WMLightGet(WMLightKeyboard) == 50);
	CHECK(WMLightSet(WMLightKeyboard, 0) && WMLightGet(WMLightKeyboard) == 0);	/* the keyboard may go dark */
	W_SetBacklightRoot(NULL);
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	CHECK(system(cmd) == 0);
}

/* --- the power profiles on the system bus (dbus.c) ------------------------------ */

/*
 * A bus of its own for the test: a child process on a unix socket speaks the
 * bus' side of the protocol (the authentication, Hello) and a power profiles
 * service's (Properties.Get of ActiveProfile and Profiles, Set), little
 * endian as the client writes.
 */
typedef struct {
	unsigned char d[4096];
	size_t n;
} FakeOut;

static void fbPut(FakeOut *o, const void *p, size_t n)
{
	memcpy(o->d + o->n, p, n);
	o->n += n;
}

static void fbPad(FakeOut *o, size_t a)
{
	while (o->n % a)
		o->d[o->n++] = 0;
}

static void fbU32(FakeOut *o, uint32_t v)
{
	fbPad(o, 4);
	fbPut(o, &v, 4);
}

static void fbStr(FakeOut *o, const char *s)
{
	fbU32(o, (uint32_t)strlen(s));
	fbPut(o, s, strlen(s) + 1);
}

static void fbSig(FakeOut *o, const char *s)
{
	unsigned char n = (unsigned char)strlen(s);

	fbPut(o, &n, 1);
	fbPut(o, s, strlen(s) + 1);
}

/* a method return to serial, its body of signature sig written by body() */
static void fbReply(int fd, uint32_t serial, const char *sig, void (*body)(FakeOut *, const char *), const char *arg)
{
	FakeOut o;
	unsigned char head[4] = { 'l', 2, 0, 1 }, code;
	uint32_t fields, len;
	size_t start;

	o.n = 0;
	fbPut(&o, head, 4);
	fbU32(&o, 0);
	fbU32(&o, 1000 + serial);
	fbU32(&o, 0);
	code = 5;	/* REPLY_SERIAL */
	fbPut(&o, &code, 1);
	fbSig(&o, "u");
	fbU32(&o, serial);
	if (*sig) {
		fbPad(&o, 8);
		code = 8;	/* SIGNATURE */
		fbPut(&o, &code, 1);
		fbSig(&o, "g");
		fbSig(&o, sig);
	}
	fields = (uint32_t)(o.n - 16);
	memcpy(o.d + 12, &fields, 4);
	fbPad(&o, 8);
	start = o.n;
	if (body)
		body(&o, arg);
	len = (uint32_t)(o.n - start);
	memcpy(o.d + 4, &len, 4);
	(void)!write(fd, o.d, o.n);
}

static void fbString(FakeOut *o, const char *s)
{
	fbStr(o, s);
}

static void fbVariantString(FakeOut *o, const char *s)
{
	fbSig(o, "s");
	fbStr(o, s);
}

/* Profiles: aa{sv}, each with its Profile and a Driver beside (a value to skip) */
static void fbProfiles(FakeOut *o, const char *unused)
{
	static const char *const names[] = { "power-saver", "balanced", "performance" };
	size_t outer, i;

	(void)unused;
	fbSig(o, "aa{sv}");
	fbU32(o, 0);
	outer = o->n;
	for (i = 0; i < 3; i++) {
		size_t lenAt, start;
		uint32_t n;

		fbU32(o, 0);
		lenAt = o->n - 4;
		fbPad(o, 8);
		start = o->n;
		fbPad(o, 8);
		fbStr(o, "Driver");
		fbSig(o, "u");
		fbU32(o, 7);
		fbPad(o, 8);
		fbStr(o, "Profile");
		fbSig(o, "s");
		fbStr(o, names[i]);
		n = (uint32_t)(o->n - start);
		memcpy(o->d + lenAt, &n, 4);
	}
	{
		uint32_t n = (uint32_t)(o->n - outer);

		memcpy(o->d + outer - 4, &n, 4);
	}
}

static Bool fbRead(int fd, void *p, size_t n)
{
	unsigned char *c = p;

	while (n > 0) {
		ssize_t r = read(fd, c, n);

		if (r <= 0)
			return False;
		c += r;
		n -= (size_t)r;
	}
	return True;
}

/* the strings of a message: its member and the strings of its body, in order */
static const char *fbNextString(const unsigned char *m, size_t len, size_t *pos)
{
	uint32_t n;

	*pos = (*pos + 3) & ~(size_t)3;
	if (*pos + 4 > len)
		return NULL;
	memcpy(&n, m + *pos, 4);
	*pos += 4;
	if (*pos + n + 1 > len)
		return NULL;
	*pos += n + 1;
	return (const char *)m + *pos - n - 1;
}

static void fakeBus(int listener, const char *active)
{
	char profile[32], line[256];
	int fd = accept(listener, NULL, NULL);
	size_t n = 0;

	snprintf(profile, sizeof(profile), "%s", active);
	if (fd < 0)
		_exit(1);
	for (;;) {
		/* the NUL byte, AUTH ... OK, BEGIN */
		if (read(fd, line + n, 1) != 1)
			_exit(1);
		if (line[n] == '\n') {
			line[n + 1] = 0;
			if (strncmp(line, "AUTH", 4) == 0 || (line[0] == 0 && strncmp(line + 1, "AUTH", 4) == 0))
				(void)!write(fd, "OK 0123456789abcdef0123456789abcdef\r\n", 37);
			else if (strncmp(line, "BEGIN", 5) == 0)
				break;
			n = 0;
		} else if (++n >= sizeof(line) - 1)
			_exit(1);
	}
	for (;;) {
		unsigned char fixed[16], *m;
		uint32_t bodyLen, serial, fieldsLen;
		size_t total, pos, body;
		const char *member = NULL, *iface, *prop, *value;

		if (!fbRead(fd, fixed, 16))
			_exit(0);
		memcpy(&bodyLen, fixed + 4, 4);
		memcpy(&serial, fixed + 8, 4);
		memcpy(&fieldsLen, fixed + 12, 4);
		total = 16 + ((fieldsLen + 7u) & ~7u) + bodyLen;
		m = malloc(total);
		memcpy(m, fixed, 16);
		if (!fbRead(fd, m + 16, total - 16))
			_exit(1);
		body = total - bodyLen;
		/* the fields: (code, signature, value); the member's code is 3 */
		for (pos = 16; pos < 16 + fieldsLen;) {
			unsigned char code, slen;
			char type;

			pos = (pos + 7) & ~(size_t)7;
			code = m[pos++];
			slen = m[pos++];
			type = (char)m[pos];
			pos += slen + 1;
			if (type == 'g') {
				pos += m[pos] + 2u;
			} else if (type == 'u') {
				pos = ((pos + 3) & ~(size_t)3) + 4;
			} else {
				const char *v = fbNextString(m, total, &pos);

				if (code == 3)
					member = v;
			}
		}
		pos = body;
		if (member && strcmp(member, "Hello") == 0) {
			fbReply(fd, serial, "s", fbString, ":1.1");
		} else if (member && strcmp(member, "Get") == 0) {
			iface = fbNextString(m, total, &pos);
			prop = fbNextString(m, total, &pos);
			(void)iface;
			if (prop && strcmp(prop, "ActiveProfile") == 0)
				fbReply(fd, serial, "v", fbVariantString, profile);
			else
				fbReply(fd, serial, "v", fbProfiles, NULL);
		} else if (member && strcmp(member, "Set") == 0) {
			iface = fbNextString(m, total, &pos);
			prop = fbNextString(m, total, &pos);
			pos += m[pos] + 2u;	/* the variant's signature, "s" */
			value = fbNextString(m, total, &pos);
			if (value)
				snprintf(profile, sizeof(profile), "%s", value);
			fbReply(fd, serial, "", NULL, NULL);
		} else {
			fbReply(fd, serial, "", NULL, NULL);
		}
		free(m);
	}
}

static void testPowerProfiles(void)
{
	char path[108], address[160];
	struct sockaddr_un addr;
	unsigned offered = 0;
	WMPowerProfile active = WMPowerProfileSaver;
	int listener, i;
	pid_t child;

	/* no bus at that address: no service, at once */
	setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent/waymaker-test-bus", 1);
	CHECK(!WMReadPowerProfiles(&offered, &active));
	CHECK(!WMSetPowerProfile(WMPowerProfileSaver));
	CHECK(!WMHasPowerProfiles());
	CHECK_STR(WMPowerProfileName(WMPowerProfileSaver), "power-saver");
	CHECK(WMPowerProfileName(WMPowerProfileCount) == NULL);

	/* a service: what it offers and the one in use, changed, read again (three connections) */
	snprintf(path, sizeof(path), "/tmp/wmtest-bus-%ld", (long)getpid());
	unlink(path);
	listener = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	CHECK(listener >= 0 && bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(listener, 4) == 0);
	child = fork();
	if (child == 0) {
		/* one connection after the other, the profile kept by the parent's checks below */
		const char *profiles[] = { "balanced", "balanced", "performance" };

		for (i = 0; i < 3; i++) {
			pid_t one = fork();

			if (one == 0)
				fakeBus(listener, profiles[i]);
			waitpid(one, NULL, 0);
		}
		_exit(0);
	}
	snprintf(address, sizeof(address), "unix:path=%s", path);
	setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);
	CHECK(WMReadPowerProfiles(&offered, &active));
	CHECK_INT((int)offered, 7);
	CHECK_INT((int)active, WMPowerProfileBalanced);
	CHECK(WMSetPowerProfile(WMPowerProfilePerformance));
	CHECK(WMReadPowerProfiles(NULL, &active));
	CHECK_INT((int)active, WMPowerProfilePerformance);
	waitpid(child, NULL, 0);
	close(listener);
	unlink(path);
	unsetenv("DBUS_SYSTEM_BUS_ADDRESS");
}

/* the sessions of a display manager: wayland-sessions and xsessions (WMReadDesktopSessions) */
static void writeSession(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void testDesktopSessions(void)
{
	char cwd[1024], dirs[2200], *saved = getenv("XDG_DATA_DIRS") ? strdup(getenv("XDG_DATA_DIRS")) : NULL;
	const WMDesktopSession *s;
	WMArray *list;
	char *clean;

	CHECK(getcwd(cwd, sizeof(cwd)) != NULL);
	mkdir("tests/sessions.tmp", 0755);
	mkdir("tests/sessions.tmp/a", 0755);
	mkdir("tests/sessions.tmp/a/wayland-sessions", 0755);
	mkdir("tests/sessions.tmp/a/xsessions", 0755);
	mkdir("tests/sessions.tmp/b", 0755);
	mkdir("tests/sessions.tmp/b/wayland-sessions", 0755);
	writeSession("tests/sessions.tmp/a/wayland-sessions/waymaker.desktop",
		     "[Desktop Entry]\nName=Waymaker\nExec=waymaker\nDesktopNames=Waymaker;wlroots\n");
	writeSession("tests/sessions.tmp/a/wayland-sessions/sway.desktop", "[Desktop Entry]\nName=Sway\nExec=sway\nHidden=true\n");
	writeSession("tests/sessions.tmp/a/wayland-sessions/gone.desktop",
		     "[Desktop Entry]\nName=Gone\nExec=gone\nTryExec=/nonexistent/gone\n");
	writeSession("tests/sessions.tmp/b/wayland-sessions/sway.desktop", "[Desktop Entry]\nName=Sway again\nExec=sway\n");
	writeSession("tests/sessions.tmp/b/wayland-sessions/gnome.desktop",
		     "[Desktop Entry]\nName=GNOME\nExec=gnome-session %U\nDesktopNames=GNOME\n");
	writeSession("tests/sessions.tmp/a/xsessions/gnome.desktop", "[Desktop Entry]\nName=GNOME on Xorg\nExec=gnome-session\n");
	/* relative directories are skipped */
	snprintf(dirs, sizeof(dirs), "%s/tests/sessions.tmp/a:tests/sessions.tmp/b:%s/tests/sessions.tmp/b", cwd, cwd);
	setenv("XDG_DATA_DIRS", dirs, 1);
	list = WMReadDesktopSessions(True, True);
	/* GNOME, GNOME on Xorg, Waymaker; sway hidden by the first directory, gone without its program */
	CHECK_INT(WMGetArrayItemCount(list), 3);
	s = WMFindDesktopSession(list, "waymaker");
	CHECK(s && strcmp(s->desktopNames, "Waymaker:wlroots") == 0 && !s->x11);
	s = WMFindDesktopSession(list, "gnome");
	CHECK(s && strcmp(s->exec, "gnome-session") == 0 && !s->x11);
	s = WMFindDesktopSession(list, "gnome-xorg");
	CHECK(s && s->x11 && strcmp(s->name, "GNOME on Xorg") == 0);
	CHECK(WMFindDesktopSession(list, "sway") == NULL);
	CHECK(WMFindDesktopSession(list, "gone") == NULL);
	WMFreeDesktopSessions(list);
	list = WMReadDesktopSessions(True, False);
	CHECK_INT(WMGetArrayItemCount(list), 2);
	WMFreeDesktopSessions(list);
	clean = WMDesktopExecWithoutFieldCodes("prog --open %f 100%% %U");
	CHECK_STR(clean, "prog --open  100%");
	wfree(clean);
	if (saved) {
		setenv("XDG_DATA_DIRS", saved, 1);
		free(saved);
	} else {
		unsetenv("XDG_DATA_DIRS");
	}
}

int main(void)
{
	char cmd[300];

	setup();
	tOpenScreen();
	/* the tests measure menus in the toolkit's fonts, not the 15 pixels of the session's */
	{
		WMFont *bold = WMDefaultBoldSystemFont(tScreen), *normal = WMDefaultSystemFont(tScreen);

		WMSetMenuDefaultFonts(tScreen, bold, normal);
		WMReleaseFont(bold);
		WMReleaseFont(normal);
	}
	RUN(testUserDirectory);
	RUN(testUserDirectoryNames);
	RUN(testDockApps);
	RUN(testPowerProfiles);
	RUN(testBacklight);
	RUN(testKeyFiles);
	RUN(testVisibilityAndMenu);
	RUN(testAppMenuBuiltin);
	RUN(testAppMenuSpec);
	RUN(testAppMenuEdit);
	RUN(testIconTheme);
	RUN(testChooseIconName);
	RUN(testSVG);
	RUN(testMenu);
	RUN(testMenuZoomChanged);
	RUN(testMenuModifiers);
	RUN(testMenuEditor);
	RUN(testTearOff);
	RUN(testTearOffReleaseLost);
	RUN(testTearOffAgain);
	RUN(testTornUnselected);
	RUN(testTornMenuMovesSubmenus);
	RUN(testMenusTearOffInside);
	RUN(testMenuZoomed);
	RUN(testMenuBehaviour);
	RUN(testMenuPreferences);
	RUN(testMenuBar);
	RUN(testTabBar);
	RUN(testMenuMnemonic);
	RUN(testMenuChanges);
	RUN(testMenuFile);
	RUN(testMenuOverlapAndTitleClick);
	RUN(testMenuTwoMonitors);
	RUN(testTextMenu);
	RUN(testLauncherOverrides);
	RUN(testTextures);
	RUN(testDesktopColors);
	RUN(testDesktopSessions);
	tCloseScreen();
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	if (root[0] && system(cmd) != 0)
		fprintf(stderr, "could not remove %s\n", root);
	return testsDone();
}
