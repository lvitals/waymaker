/*
 * test_language.c -- another language chosen in WPrefs while programs run
 *
 * WMGLOBAL is written in a directory of the test's own; the screen reads
 * it again (WMReloadWidgetPalette, as its watch does every 2 s), posts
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
 * again (its watch, every 2 s); another person's theme worn over its own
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
	tCloseScreen();
	snprintf(path, sizeof(path), "rm -rf '%s'", dir);
	if (system(path) != 0)
		return 1;
	return testsDone();
}
