/*
 * test_language.c -- another language chosen in WPrefs while programs run
 *
 * WMGLOBAL is written in a directory of the test's own; the screen reads
 * it again (WMReloadWidgetPalette, as its watch does when the file changes), posts
 * WMLanguageDidChangeNotification, and the fonts are made again in the
 * objects the widgets hold.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "testui.h"
#include "WINGsP.h"

static char dir[256];
static int languageChanges, fontChanges;

static void writeGlobal(const char *contents)
{
	char path[512];
	FILE *f;

	snprintf(path, sizeof(path), "%s/waymaker/WMGLOBAL", dir);
	f = fopen(path, "w");
	if (f) {
		fputs(contents, f);
		fclose(f);
	}
}

static void languageChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	languageChanges++;
}

static void fontsChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	fontChanges++;
}

static void testSwitch(void)
{
	WMFont *system = WMDefaultSystemFont(tScreen);
	WMFont *sans = WMSystemFontOfSize(tScreen, 20);
	WMFont *large = WMDefaultLargeSystemFont(tScreen);
	int larger = WMFontPixelSize(large) - WMFontPixelSize(system);
	WMLabel *label;
	WMWindow *win = WMCreateWindow(tScreen, "lang");

	WMAddNotificationObserver(languageChanged, NULL, WMLanguageDidChangeNotification, NULL);
	WMAddNotificationObserver(fontsChanged, NULL, WMSystemFontsDidChangeNotification, NULL);
	label = WMCreateLabel(win);
	WMSetLabelText(label, _("Cancel"));
	CHECK_STR(WMGetLanguage(), "");
	CHECK(!WMLanguageIsRightToLeft());

	/* nothing changed: nothing posted */
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(languageChanges, 0);
	CHECK_INT(fontChanges, 0);
	CHECK(larger > 0);
	CHECK_STR(WMGetFontFamily(large), WMGetFontFamily(system));
	WMReleaseFont(large);

	/* WPrefs saves Hebrew */
	writeGlobal("{ Language = he; }\n");
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(languageChanges, 1);
	CHECK_STR(WMGetLanguage(), "he");
	CHECK(WMLanguageIsRightToLeft());
	/* the fonts were made again (the families of the language first), where they were */
	CHECK_INT(fontChanges, 1);
	CHECK(WMDefaultSystemFont(tScreen) == system);
	WMReleaseFont(system);

	/* then Portuguese and a bigger interface font: the same objects, the new size */
	writeGlobal("{ Language = pt_BR; DefaultFontSize = 16; }\n");
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(languageChanges, 2);
	CHECK_STR(WMGetLanguage(), "pt_BR");
	CHECK(!WMLanguageIsRightToLeft());
	CHECK_STR(_("Cancel"), "Cancelar");
	CHECK_INT(WMFontPixelSize(system), 16);
	CHECK_INT(WMFontPixelSize(sans), 20);	/* asked for by size: stays */
	large = WMDefaultLargeSystemFont(tScreen);	/* asked for again: over the new size */
	CHECK_INT(WMFontPixelSize(large), 16 + larger);
	WMReleaseFont(large);

	/* back to the system's */
	writeGlobal("{ }\n");
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(languageChanges, 3);
	CHECK_INT(WMFontPixelSize(system), 12);

	WMRemoveNotificationObserver(NULL);
	WMReleaseFont(system);
	WMReleaseFont(sans);
	WMDestroyWidget(win);
}

/*
 * A login screen: the language chosen on it stays when WMGLOBAL is read
 * again (its watch); another person's theme worn over its own
 * WMGLOBAL (WMSetUDGlobalOverrides), no file written, the language kept.
 */
static void testChosenAndOverrides(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "greeter");
	WMTextField *t = WMCreateTextField(win);
	WMFont *system = WMDefaultSystemFont(tScreen);
	WMPropList *theme;

	WMResizeWidget(win, 200, 100);
	WMResizeWidget(t, 100, 22);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	writeGlobal("{ Language = he; }\n");
	WMReloadWidgetPalette(tScreen);
	CHECK_STR(WMGetLanguage(), "he");

	WMSetLanguage("pt_BR.UTF-8");
	WMReloadWidgetPalette(tScreen);
	CHECK_STR(WMGetLanguage(), "pt_BR");	/* the choice, not WMGLOBAL's */
	CHECK_STR(_("Cancel"), "Cancelar");

	theme = WMCreatePropListFromDescription("{ WidgetBackColor = \"#222226\"; WidgetBaseColor = \"#1d1d20\"; "
						"DefaultFontSize = 18; }");
	WMSetUDGlobalOverrides(WMGetStandardUserDefaults(), theme);
	WMReleasePropList(theme);
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(tPixel(t, 50, 3), 0x1d1d20UL);
	CHECK_INT(WMFontPixelSize(system), 18);
	CHECK_STR(WMGetLanguage(), "pt_BR");
	/* over WMGLOBAL: what the file says besides stays read */
	writeGlobal("{ Language = he; DefaultFontSize = 9; WidgetAccentColor = \"#ff0000\"; }\n");
	WMReloadWidgetPalette(tScreen);
	CHECK_INT(WMFontPixelSize(system), 18);
	CHECK_STR(WMGetLanguage(), "pt_BR");

	/* none again: the login screen's own */
	WMSetUDGlobalOverrides(WMGetStandardUserDefaults(), NULL);
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(tPixel(t, 50, 3), 0xffffffUL);
	CHECK_INT(WMFontPixelSize(system), 9);

	/* the language of the system again: WMGLOBAL's at the next reading */
	WMSetLanguage(NULL);
	WMReloadWidgetPalette(tScreen);
	CHECK_STR(WMGetLanguage(), "he");
	writeGlobal("{ }\n");
	WMReloadWidgetPalette(tScreen);
	WMReleaseFont(system);
	WMDestroyWidget(win);
}

/* the image of a background, as Waymaker and the login screen find it */
static void testTextureImage(void)
{
	WMPropList *t = WMCreatePropListFromDescription("(fpixmap, \"~/wall.jpg\", black)");
	char path[600], *found;
	FILE *f;

	CHECK_STR(WMTextureImageName(t), "~/wall.jpg");
	WMReleasePropList(t);
	t = WMCreatePropListFromDescription("(thgradient, \"tile.png\", 128, red, blue)");
	CHECK_STR(WMTextureImageName(t), "tile.png");
	WMReleasePropList(t);
	t = WMCreatePropListFromDescription("(solid, black)");
	CHECK(WMTextureImageName(t) == NULL);
	WMReleasePropList(t);

	/* ~ is the HOME of the moment: the person's, in the login manager's child */
	setenv("HOME", dir, 1);
	snprintf(path, sizeof(path), "%s/wall.jpg", dir);
	f = fopen(path, "w");
	if (f)
		fclose(f);
	found = WMFindTextureImage("~/wall.jpg");
	CHECK(found != NULL && strcmp(found, path) == 0);
	wfree(found);
	CHECK(WMFindTextureImage("~/nowhere.jpg") == NULL);
	unlink(path);
}

static void countNotification(void *observer, WMNotification *n)
{
	(void)n;
	(*(int *)observer)++;
}

/* the events read until done, or half a second goes by: True when done */
static Bool waitFor(const int *count, int atLeast)
{
	int i;

	for (i = 0; i < 25 && *count < atLeast; i++)
		WHandleEvents(20);
	return *count >= atLeast;
}

static void countOne(void *data)
{
	(*(int *)data)++;
}

static void writeFile(const char *path, const char *contents)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(contents, f);
		fclose(f);
	}
}

/* a file followed by its name: before its folder is there, renamed into place, behind a link, removed */
static void testFilesFollowed(void)
{
	char path[512], other[512], target[512];
	WMArray *paths = WMCreateArray(1);
	W_FilesWatch *w;
	int told = 0, before;

	snprintf(path, sizeof(path), "%s/made/later/file", dir);
	WMAddToArray(paths, path);
	w = W_WatchFiles(paths, countOne, &told);
	WMFreeArray(paths);

	snprintf(other, sizeof(other), "%s/made", dir);
	mkdir(other, 0700);
	snprintf(other, sizeof(other), "%s/made/later", dir);
	mkdir(other, 0700);
	CHECK(waitFor(&told, 1));
	before = told;
	snprintf(other, sizeof(other), "%s/made/later/file.tmp", dir);
	writeFile(other, "a");
	CHECK(!waitFor(&told, before + 1));	/* another file of the folder */
	CHECK(rename(other, path) == 0);
	CHECK(waitFor(&told, before + 1));

	/* a link now: what it leads to is followed */
	snprintf(target, sizeof(target), "%s/target", dir);
	writeFile(target, "b");
	unlink(path);
	CHECK(symlink(target, path) == 0);
	CHECK(waitFor(&told, before + 2));
	before = told;
	writeFile(target, "c");
	CHECK(waitFor(&told, before + 1));
	before = told;

	/* the folder goes, and comes again */
	unlink(path);
	snprintf(other, sizeof(other), "%s/made/later", dir);
	rmdir(other);
	CHECK(waitFor(&told, before + 1));
	waitFor(&told, before + 50);
	before = told;
	mkdir(other, 0700);
	writeFile(path, "d");
	CHECK(waitFor(&told, before + 1));
	W_UnwatchFiles(w);
}

/* a program on Wayland follows WMGLOBAL, and the files of the desktop's theme when it asks for its colors */
static void testLookFollowed(void)
{
	WMBackend *backend = WMCreateHeadlessBackend(320, 200);
	const WMBackendOps *ops = backend->ops;
	WMBackendOps wayland = *ops;
	WMScreen *scr;
	char path[512];
	int palettes = 0;

	wayland.name = "wayland";
	backend->ops = &wayland;
	languageChanges = 0;
	writeGlobal("{ }\n");
	scr = WMCreateScreen(backend);
	WMAddNotificationObserver(languageChanged, NULL, WMLanguageDidChangeNotification, scr);
	WMAddNotificationObserver(countNotification, &palettes, WMPaletteDidChangeNotification, scr);
	writeGlobal("{ Language = he; }\n");
	CHECK(waitFor(&languageChanges, 1));
	CHECK_STR(WMGetLanguage(), "he");

	writeGlobal("{ WidgetColors = gtk; }\n");
	CHECK(waitFor(&palettes, 1));
	palettes = 0;
	snprintf(path, sizeof(path), "%s/gtk-4.0", dir);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/gtk-4.0/gtk.css", dir);
	writeFile(path, "@define-color window_bg_color #112233;\n");
	CHECK(waitFor(&palettes, 1));
	CHECK_INT(scr->gray->red, 0x11 * 257);

	/* no more asked for: its files let go */
	palettes = 0;
	writeGlobal("{ }\n");
	CHECK(waitFor(&palettes, 1));
	palettes = 0;
	writeFile(path, "@define-color window_bg_color #332211;\n");
	CHECK(!waitFor(&palettes, 1));

	WMRemoveNotificationObserver(NULL);
	WMRemoveNotificationObserver(&palettes);
	WMDestroyScreen(scr);
}

/* WMEnableUDPeriodicSynchronization: another program's values read, those set here saved */
static void testDefaultsFollowed(void)
{
	char path[512];
	WMUserDefaults *db;
	WMPropList *saved, *key;
	int changes = 0, i;

	snprintf(path, sizeof(path), "%s/followed", dir);
	writeFile(path, "{ A = 1; }\n");
	db = WMGetDefaultsFromPath(path);
	WMAddNotificationObserver(countNotification, &changes, WMUserDefaultsDidChangeNotification, db);
	WMEnableUDPeriodicSynchronization(db, True);
	writeFile(path, "{ A = 2; }\n");
	CHECK(waitFor(&changes, 1));
	CHECK_INT(WMGetUDIntegerForKey(db, "A"), 2);

	WMSetUDIntegerForKey(db, 3, "B");
	for (i = 0; i < 80; i++)
		WHandleEvents(20);
	saved = WMReadPropListFromFile(path);
	key = WMCreatePLString("B");
	CHECK(saved != NULL && WMGetFromPLDictionary(saved, key) != NULL);
	CHECK_INT(changes, 1);	/* its own save is no change */
	WMReleasePropList(key);
	if (saved)
		WMReleasePropList(saved);

	WMEnableUDPeriodicSynchronization(db, False);
	writeFile(path, "{ A = 4; }\n");
	CHECK(!waitFor(&changes, 2));
	WMRemoveNotificationObserver(&changes);
	WMReleaseUserDefaults(db);
}

int main(void)
{
	char path[512];

	snprintf(dir, sizeof(dir), "/tmp/wings-lang-XXXXXX");
	if (mkdtemp(dir) == NULL)
		return 1;
	snprintf(path, sizeof(path), "%s/waymaker", dir);
	mkdir(path, 0700);
	writeGlobal("{ }\n");
	setenv("WINGS_TEST_CONFIG", dir, 1);
	unsetenv("LANG");
	unsetenv("LC_ALL");
	unsetenv("LC_MESSAGES");
	tOpenScreen();
	RUN(testSwitch);
	RUN(testChosenAndOverrides);
	RUN(testTextureImage);
	RUN(testFilesFollowed);
	RUN(testLookFollowed);
	RUN(testDefaultsFollowed);
	tCloseScreen();
	snprintf(path, sizeof(path), "rm -rf '%s'", dir);
	if (system(path) != 0)
		return 1;
	return testsDone();
}
