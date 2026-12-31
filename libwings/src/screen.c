/*
 * screen.c -- application, screen and the event loops
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>
#include <WINGs/WAccessibility.h>

#include <stddef.h>

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static WMScreen *defaultScreen = NULL;
static char *resourcePath = NULL;

WMScreen *W_DefaultScreen(void)
{
	return defaultScreen;
}

/* --- the palette -------------------------------------------------------- */

/*
 * From the defaults (the application domain, then WMGLOBAL, where WPrefs
 * writes them with the theme):
 *   WidgetBackColor          the face of windows and widgets; without it
 *                            the NeXT gray and its black and white edges
 *   WidgetTextColor          (black or white, whichever reads on the face)
 *   WidgetBaseColor          text fields (white; a shade under a dark face)
 *   WidgetSelectedColor      chosen rows (the accent; white on the NeXT gray)
 *   WidgetSelectedTextColor  (white; on the NeXT gray the one that reads)
 *   WidgetAccentColor        (#3584e4)
 * The edges of the reliefs come from the face: softer than NeXT's, and
 * lighter than the face rather than white on a dark one.
 *
 *   WidgetColors = gtk | qt | desktop
 *                            the six colors above taken from the GTK or
 *                            the Qt theme of the desktop instead
 *                            (desktopcolors.c), followed as it changes;
 *                            only the colors, the shapes stay WINGs'
 */
#define HIGH_CONTRAST_DIM 0.4f	/* high contrast: dimmed text, between the ink and the face */

static WMDesktopColors desktopColors;
static Bool useDesktopColors, followDesktopColors;

static Bool paletteColor(WMUserDefaults *ud, const char *key, RColor *c)
{
	static const struct {
		const char *key;
		size_t offset;
	} fromDesktop[] = {
		{ "WidgetBackColor", offsetof(WMDesktopColors, window) },
		{ "WidgetTextColor", offsetof(WMDesktopColors, windowText) },
		{ "WidgetBaseColor", offsetof(WMDesktopColors, base) },
		{ "WidgetSelectedColor", offsetof(WMDesktopColors, selected) },
		{ "WidgetSelectedTextColor", offsetof(WMDesktopColors, selectedText) },
		{ "WidgetAccentColor", offsetof(WMDesktopColors, accent) },
	};
	const char *v = NULL;
	size_t i;

	if (useDesktopColors)
		for (i = 0; i < sizeof(fromDesktop) / sizeof(fromDesktop[0]); i++)
			if (strcmp(fromDesktop[i].key, key) == 0)
				v = (const char *)&desktopColors + fromDesktop[i].offset;
	if (v == NULL)
		v = ud ? WMGetUDStringForKey(ud, key) : NULL;
	return v && *v && RParseColor(v, c);
}

/* WidgetColors: the colors of the GTK or Qt theme, read again at each reload */
static void readDesktopColors(WMUserDefaults *ud)
{
	const char *v = ud ? WMGetUDStringForKey(ud, "WidgetColors") : NULL;

	followDesktopColors = v && (strcasecmp(v, "gtk") == 0 || strcasecmp(v, "qt") == 0 ||
				    strcasecmp(v, "desktop") == 0 || strcasecmp(v, "auto") == 0);
	useDesktopColors = followDesktopColors && WMGetDesktopColors(v, &desktopColors);
}

static RColor mixRGB(RColor a, RColor b, float t)
{
	RColor c;

	c.red = (unsigned char)(a.red + (b.red - a.red) * t + 0.5f);
	c.green = (unsigned char)(a.green + (b.green - a.green) * t + 0.5f);
	c.blue = (unsigned char)(a.blue + (b.blue - a.blue) * t + 0.5f);
	c.alpha = 255;
	return c;
}

/* the lightness of a color, as the eye has it (0 to 255) */
static int lightnessRGB(RColor c)
{
	return (c.red * 299 + c.green * 587 + c.blue * 114) / 1000;
}

/* c moved toward black on a light face (white on a dark one) until it stands apart from it */
static RColor apartFrom(RColor c, RColor face)
{
	const RColor W = { 255, 255, 255, 255 }, B = { 0, 0, 0, 255 };
	Bool lightFace = lightnessRGB(face) > 128;
	int i;

	for (i = 0; i < 10 && abs(lightnessRGB(c) - lightnessRGB(face)) < 70; i++)
		c = mixRGB(c, lightFace ? B : W, 0.15f);
	return c;
}

static void setPaletteColor(WMScreen *scr, WMColor **slot, RColor c)
{
	if (*slot == NULL) {
		*slot = WMCreateRGBColor(scr, (unsigned short)(c.red * 257), (unsigned short)(c.green * 257),
					 (unsigned short)(c.blue * 257), True);
		return;
	}
	(*slot)->red = (unsigned short)(c.red * 257);
	(*slot)->green = (unsigned short)(c.green * 257);
	(*slot)->blue = (unsigned short)(c.blue * 257);
	(*slot)->alpha = 0xffff;
}

/*
 * The palette of the defaults (WidgetColors and the Widget*Color keys), in
 * high contrast or flashing when asked: True when it is a theme's, not
 * NeXT's gray. Reads no screen: what a program without one would show.
 */
Bool W_ReadPalette(Bool highContrast, Bool flashing, W_Palette *p)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	const RColor W = { 255, 255, 255, 255 }, B = { 0, 0, 0, 255 };
	RColor back, text, base, sel, selText, accent, light, dark, shadow, dim, control, mark, knob, separator, sidebar;
	Bool themed;

	readDesktopColors(ud);
	Bool ownAccent = paletteColor(ud, "WidgetAccentColor", &accent);

	if (!ownAccent)
		accent = (RColor){ 0x35, 0x84, 0xe4, 255 };
	if (!paletteColor(ud, "WidgetBackColor", &back)) {
		/* WINGs' own */
		themed = False;
		back = (RColor){ 0xae, 0xaa, 0xae, 255 };
		light = base = sel = W;
		shadow = text = selText = B;
		/* a style of that look may choose the color of the chosen rows */
		if (paletteColor(ud, "WidgetSelectedColor", &sel)) {
			selText = sel.red * 299 + sel.green * 587 + sel.blue * 114 < 128 * 1000 ? W : B;
			/* its accent the same color, unless it chooses one: one tone for what is chosen; apart
			 * from the face, where it is drawn on it (a light selection darker on the gray) */
			if (!ownAccent)
				accent = apartFrom(sel, back);
		}
		paletteColor(ud, "WidgetSelectedTextColor", &selText);
		dark = dim = (RColor){ 0x51, 0x55, 0x51, 255 };
		control = back;
		mark = B;
		knob = back;
		separator = mixRGB(back, dark, 0.33f);
		sidebar = mixRGB(back, dark, 0.11f);
	} else {
		Bool isDark = back.red * 299 + back.green * 587 + back.blue * 114 < 128 * 1000;

		themed = True;

		if (!paletteColor(ud, "WidgetTextColor", &text))
			text = isDark ? W : B;
		if (!paletteColor(ud, "WidgetBaseColor", &base))
			base = isDark ? mixRGB(back, B, 0.2f) : W;
		if (!paletteColor(ud, "WidgetSelectedColor", &sel))
			sel = accent;
		if (!paletteColor(ud, "WidgetSelectedTextColor", &selText))
			selText = W;
		/* edges that show: a light edge lighter than the buttons, which stand a shade apart */
		control = isDark ? mixRGB(back, W, 0.09f) : mixRGB(back, B, 0.06f);
		light = isDark ? mixRGB(back, W, 0.25f) : W;
		dark = mixRGB(back, B, isDark ? 0.25f : 0.28f);
		shadow = mixRGB(back, B, isDark ? 0.55f : 0.5f);
		dim = mixRGB(text, back, 0.55f);
		mark = isDark ? mixRGB(control, W, 0.75f) : mixRGB(control, B, 0.7f);
		/* the knob stands out as NeXT's on its stippled slot: a lighter gray on a dark theme, a darker one on a light theme */
		knob = isDark ? mixRGB(back, W, 0.35f) : mixRGB(back, B, 0.22f);
		/* toward the text: it shows on a light face and on a dark one */
		separator = mixRGB(back, text, 0.22f);
		sidebar = mixRGB(back, shadow, isDark ? 0.25f : 0.08f);
	}
	/*
	 * High contrast (WMSetHighContrast): black on white, every edge black,
	 * the choices in black; the shapes stay. Flashing (WMFlashScreen): the
	 * same turned around for a moment.
	 */
	if (highContrast || flashing) {
		RColor face = flashing ? B : W, ink = flashing ? W : B;

		themed = True;
		back = base = light = control = selText = face;
		text = sel = accent = dark = shadow = mark = knob = separator = ink;
		dim = mixRGB(ink, face, HIGH_CONTRAST_DIM);
		sidebar = face;
	}
	p->back = back;
	p->light = light;
	p->dark = dark;
	p->shadow = shadow;
	p->text = text;
	p->dim = dim;
	p->base = base;
	p->selected = sel;
	p->selectedText = selText;
	p->accent = accent;
	p->control = control;
	p->mark = mark;
	p->knob = knob;
	p->separator = separator;
	p->sidebar = sidebar;
	p->secondaryText = mixRGB(text, back, 0.35f);
	return themed;
}

/* True when the colors changed */
static Bool loadPalette(WMScreen *scr)
{
	W_Palette p;
	char *key;

	scr->themed = W_ReadPalette(scr->highContrast, scr->flashing, &p);
	if (scr->nextWhite == NULL) {
		setPaletteColor(scr, &scr->nextWhite, (RColor){ 255, 255, 255, 255 });
		setPaletteColor(scr, &scr->nextDarkGray, (RColor){ 0x51, 0x55, 0x51, 255 });
		setPaletteColor(scr, &scr->nextBlack, (RColor){ 0, 0, 0, 255 });
	}
	key = wstrprintf("%s%s%02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x",
			 scr->highContrast ? "hc " : "", scr->flashing ? "flash " : "", p.back.red, p.back.green, p.back.blue,
			 p.text.red, p.text.green, p.text.blue, p.base.red, p.base.green, p.base.blue, p.selected.red,
			 p.selected.green, p.selected.blue, p.selectedText.red, p.selectedText.green, p.selectedText.blue,
			 p.accent.red, p.accent.green, p.accent.blue);
	if (scr->paletteKey && strcmp(scr->paletteKey, key) == 0) {
		wfree(key);
		return False;
	}
	wfree(scr->paletteKey);
	scr->paletteKey = key;
	setPaletteColor(scr, &scr->gray, p.back);
	setPaletteColor(scr, &scr->white, p.light);
	setPaletteColor(scr, &scr->darkGray, p.dark);
	setPaletteColor(scr, &scr->black, p.shadow);
	setPaletteColor(scr, &scr->text, p.text);
	setPaletteColor(scr, &scr->disabledText, p.dim);
	setPaletteColor(scr, &scr->base, p.base);
	setPaletteColor(scr, &scr->selected, p.selected);
	setPaletteColor(scr, &scr->selectedText, p.selectedText);
	setPaletteColor(scr, &scr->accent, p.accent);
	setPaletteColor(scr, &scr->control, p.control);
	setPaletteColor(scr, &scr->mark, p.mark);
	setPaletteColor(scr, &scr->knob, p.knob);
	setPaletteColor(scr, &scr->separator, p.separator);
	setPaletteColor(scr, &scr->sidebar, p.sidebar);
	setPaletteColor(scr, &scr->secondaryText, p.secondaryText);
	return True;
}

const char *WMLanguageDidChangeNotification = "WMLanguageDidChangeNotification";
const char *WMSystemFontsDidChangeNotification = "WMSystemFontsDidChangeNotification";
const char *WMScreenOutputsDidChangeNotification = "WMScreenOutputsDidChangeNotification";
const char *WMPaletteDidChangeNotification = "WMPaletteDidChangeNotification";
const char *WMApplicationIconDidChangeNotification = "WMApplicationIconDidChangeNotification";
const char *WMScrollerDefaultsDidChangeNotification = "WMScrollerDefaultsDidChangeNotification";

/* ScrollerStyle, ScrollerPosition, ScrollerVisibility (WMGLOBAL or the application domain): True when they changed */
static Bool loadScrollerDefaults(WMScreen *scr)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	const char *style = ud ? WMGetUDStringForKey(ud, "ScrollerStyle") : NULL;
	const char *side = ud ? WMGetUDStringForKey(ud, "ScrollerPosition") : NULL;
	const char *shown = ud ? WMGetUDStringForKey(ud, "ScrollerVisibility") : NULL;
	int oldStyle = scr->scrollerStyle;
	Bool oldLeft = scr->scrollersLeft, oldAlways = scr->scrollersAlways;

	/* unset: as InterfaceStyle */
	scr->scrollerStyle = (style && *style ? strcasecmp(style, "modern") == 0 : scr->look.soft) ? WSModernStyle : WSClassicStyle;
	scr->scrollersLeft = side && strcasecmp(side, "left") == 0;
	scr->scrollersAlways = shown && strcasecmp(shown, "always") == 0;
	return scr->scrollerStyle != oldStyle || scr->scrollersLeft != oldLeft || scr->scrollersAlways != oldAlways;
}

/* icons on the disk watched (Wayland programs), what they changed waiting to be drawn */
static WMHandlerID iconsTimer, iconsHandler;

static void watchLook(WMScreen *scr);

static void reloadLook(WMScreen *scr, Bool withLanguage)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	W_View *top;
	WMArrayIterator iter;
	Bool colors, language, fonts, look;

	if (ud)
		W_ReloadGlobalDefaults(ud);
	look = W_LoadLookDefaults(scr);
	if (loadScrollerDefaults(scr)) {
		W_RestyleScrollers(scr);	/* every window's in the new style, not only the next ones */
		WMPostNotificationName(WMScrollerDefaultsDidChangeNotification, scr, NULL);
	}
	if (look) {
		W_ReleaseDecorations(scr);	/* TitleBarStyle unset follows it: read again */
		WMPostNotificationName(WMInterfaceStyleDidChangeNotification, scr, NULL);
	}
	colors = loadPalette(scr);
	if (scr->lookWatch)
		watchLook(scr);	/* another theme, other files */
	/* another icon theme (a dark palette's dark icons): the icons made again as for new colors */
	if (W_ReloadIconThemeName()) {
		colors = True;
		if (iconsHandler)
			WMWatchIconFolders();	/* the new theme's */
	}
	language = withLanguage && WMReloadLanguage();
	fonts = W_RefreshFonts(scr);	/* the language too: the families of its letters */
	if (!colors && !language && !fonts && !look)
		return;
	if (colors) {
		W_RecolorSystemPixmaps(scr);
		W_ReleaseFileIcons(scr);
		WMPostNotificationName(WMPaletteDidChangeNotification, scr, NULL);
	}
	/* the texts first: the program sets them again in the new language, sized for its fonts */
	if (language)
		WMPostNotificationName(WMLanguageDidChangeNotification, scr, NULL);
	if (fonts)
		WMPostNotificationName(WMSystemFontsDidChangeNotification, scr, NULL);
	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		W_RedisplayView(top);
	}
}

void WMReloadWidgetPalette(WMScreen *scr)
{
	reloadLook(scr, True);
}

/* the colors and the fonts read again (WMSetUDGlobalOverrides), the language left as the program set it */
void WMReloadWidgetTheme(WMScreen *scr)
{
	reloadLook(scr, False);
}

/* the palette made again now (high contrast, a flash): the windows repainted in it */
void W_ApplyPalette(WMScreen *scr)
{
	W_View *top;
	WMArrayIterator iter;

	if (!loadPalette(scr))
		return;
	W_RecolorSystemPixmaps(scr);
	W_ReleaseFileIcons(scr);
	WMPostNotificationName(WMPaletteDidChangeNotification, scr, NULL);
	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		W_RedisplayView(top);
	}
}

void WMReloadIcons(WMScreen *scr)
{
	W_View *top;
	WMArrayIterator iter;

	WMForgetIconThemes();
	W_RecolorSystemPixmaps(scr);
	W_ReleaseFileIcons(scr);
	WMPostNotificationName(WMPaletteDidChangeNotification, scr, NULL);
	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		W_RedisplayView(top);
	}
}

/* icons installed or replaced: drawn again when the files have stopped changing */

static void iconsSettled(void *data)
{
	iconsTimer = NULL;
	WMReloadIcons(data);
	WMWatchIconFolders();	/* the folders made meanwhile */
}

static void iconsChanged(int fd, int mask, void *data)
{
	(void)fd;
	(void)mask;
	if (!WMReadIconChanges())
		return;
	if (iconsTimer)
		WMDeleteTimerHandler(iconsTimer);
	iconsTimer = WMAddTimerHandler(WM_ICONS_SETTLE_MS, iconsSettled, data);
}

/* running programs follow a theme, fonts or a language chosen in WPrefs, and the desktop's theme */

static void lookChanged(void *data)
{
	WMReloadWidgetPalette(data);
}

static Bool samePaths(WMArray *a, WMArray *b)
{
	int i, n = (int)WMGetArrayItemCount(a);

	if (n != (int)WMGetArrayItemCount(b))
		return False;
	for (i = 0; i < n; i++)
		if (strcmp(WMGetFromArray(a, i), WMGetFromArray(b, i)) != 0)
			return False;
	return True;
}

/* the files the look was read from watched: WMGLOBAL, and those of the desktop's theme that it asks for */
static void watchLook(WMScreen *scr)
{
	WMArray *files = WMCreateArrayWithDestructor(8, wfree);
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	WMAddToArray(files, wdefaultspathfordomain("WMGLOBAL"));
	if (ud == NULL || WMGetUDStringForKey(ud, "IconTheme") == NULL)
		W_AddIconThemeSources(files);
	if (followDesktopColors) {
		const char *path;
		WMArrayIterator iter;

		WM_ITERATE_ARRAY(W_DesktopColorsSources(), path, iter)
			WMAddToArray(files, wstrdup(path));
	}
	if (scr->lookFiles && samePaths(files, scr->lookFiles)) {
		WMFreeArray(files);
		return;
	}
	W_UnwatchFiles(scr->lookWatch);
	WMFreeArray(scr->lookFiles);
	scr->lookFiles = files;
	scr->lookWatch = W_WatchFiles(files, lookChanged, scr);
}

/* --- application ------------------------------------------------------- */

void WMInitializeApplication(const char *applicationName, int *argc, char **argv)
{
	int i;

	if (applicationName == NULL && argv && argv[0]) {
		const char *slash = strrchr(argv[0], '/');

		applicationName = slash ? slash + 1 : argv[0];
	}
	WMSetApplicationName(applicationName ? applicationName : "WINGsApplication");

	/* the only option the toolkit itself understands */
	if (argc && argv) {
		for (i = 1; i < *argc; i++) {
			if (strcmp(argv[i], "--wings-resource-path") == 0 && i + 1 < *argc) {
				int k;

				WMSetResourcePath(argv[i + 1]);
				for (k = i; k + 2 <= *argc; k++)
					argv[k] = argv[k + 2];
				*argc -= 2;
				i--;
			}
		}
	}
}

void WMReleaseApplication(void)
{
	if (defaultScreen)
		WMDestroyScreen(defaultScreen);
	W_ReleaseHandlers();
	W_ReleaseNotificationCenter();
	wfree(resourcePath);
	resourcePath = NULL;
	WMSetApplicationName(NULL);
}

void WMSetResourcePath(const char *path)
{
	wfree(resourcePath);
	resourcePath = path ? wstrdup(path) : NULL;
}

char *WMGetApplicationName(void)
{
	return (char *)WMApplicationName();
}

/*
 * Looks for <resource>.<ext> in: the resource path, the application's
 * data directory ($XDG_DATA_HOME/waymaker/<App>) and the system data
 * directories ($XDG_DATA_DIRS/waymaker/<App>).
 */
char *WMPathForResourceOfType(const char *resource, const char *ext)
{
	char *name, *found = NULL, *dir;
	const char *app = WMApplicationName();

	name = ext && *ext ? wstrprintf("%s.%s", resource, ext) : wstrdup(resource);
	if (resourcePath)
		found = wfindfile(resourcePath, name);
	if (found == NULL && app) {
		dir = wstrprintf("%s/%s", wuserdatapath(), app);
		found = wfindfile(dir, name);
		wfree(dir);
	}
	if (found == NULL && app) {
		/* the system's data folders (the user's is wuserdatapath's, above) */
		char *sub = wstrprintf("waymaker/%s", app);
		WMArray *dirs = wxdgsearchpath(WXDGData, sub);
		int i;

		for (i = 1; i < (int)WMGetArrayItemCount(dirs) && found == NULL; i++)
			found = wfindfile(WMGetFromArray(dirs, i), name);
		WMFreeArray(dirs);
		wfree(sub);
	}
	wfree(name);
	return found;
}

/* --- screen ---------------------------------------------------------- */

typedef struct W_Cleanup {
	W_CleanupProc *proc;
	void *data;
} W_Cleanup;

void W_AddScreenCleanup(WMScreen *scr, W_CleanupProc *proc, void *data)
{
	W_Cleanup *c = wmalloc(sizeof(W_Cleanup));

	c->proc = proc;
	c->data = data;
	WMAddToArray(scr->cleanups, c);
}

void W_RemoveScreenCleanup(WMScreen *scr, void *data)
{
	int i;

	if (scr->cleanups == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(scr->cleanups); i++) {
		W_Cleanup *c = WMGetFromArray(scr->cleanups, i);

		if (c->data == data) {
			WMDeleteFromArray(scr->cleanups, i);
			wfree(c);
			return;
		}
	}
}

WMScreen *WMCreateScreen(WMBackend *backend)
{
	WMScreen *scr;

	if (backend == NULL)
		return NULL;
	if (WMApplicationName() == NULL)
		WMSetApplicationName("WINGsApplication");

	scr = wmalloc(sizeof(W_Screen));
	scr->backend = backend;
	backend->screen = scr;
	scr->tabViewType = WTTopTabsBevelBorder;	/* NeXT's */
	backend->ops->getScreenSize(backend, &scr->width, &scr->height);

	/* the colors of WINGs/widgets.c, or of the theme */
	loadPalette(scr);
	if (backend->ops->name && strcmp(backend->ops->name, "wayland") == 0)
		watchLook(scr);
	if (scr->lookWatch && iconsHandler == NULL) {
		int fd = WMWatchIconFolders();

		if (fd >= 0)
			iconsHandler = WMAddInputHandler(fd, WIReadMask, iconsChanged, scr);
	}

	scr->topLevels = WMCreateArray(8);
	scr->cleanups = WMCreateArray(4);
	W_InitFonts(scr);
	{
		WMUserDefaults *ud = WMGetStandardUserDefaults();

		W_LoadLookDefaults(scr);
		loadScrollerDefaults(scr);
		/* UIZoom = 1.25; the zoom of new windows, and of Ctrl 0 */
		scr->defaultZoom = ud && WMGetUDObjectForKey(ud, "UIZoom") ? WMGetUDFloatForKey(ud, "UIZoom") : 1.0;
		if (scr->defaultZoom < 0.5 || scr->defaultZoom > 4.0)
			scr->defaultZoom = 1.0;
	}
	W_InitSystemPixmaps(scr);
	W_InitBalloons(scr);

	if (defaultScreen == NULL)
		defaultScreen = scr;
	return scr;
}

WMScreen *WMCreateSimpleApplicationScreen(WMBackend *backend)
{
	return WMCreateScreen(backend);
}

void WMDestroyScreen(WMScreen *scr)
{
	if (scr == NULL)
		return;
	/* shared panels and other registered objects, newest first */
	while (WMGetArrayItemCount(scr->cleanups) > 0) {
		W_Cleanup *c = WMPopFromArray(scr->cleanups);

		c->proc(c->data);
		wfree(c);
	}
	WMFreeArray(scr->cleanups);
	scr->cleanups = NULL;

	/* destroy the remaining windows, newest first */
	while (WMGetArrayItemCount(scr->topLevels) > 0) {
		W_View *top = WMGetFromArray(scr->topLevels, WMGetArrayItemCount(scr->topLevels) - 1);

		if (top->self)
			WMDestroyWidget(top->self);
		else
			W_DestroyView(top);
		if (WMGetArrayItemCount(scr->topLevels) > 0 &&
		    WMGetFromArray(scr->topLevels, WMGetArrayItemCount(scr->topLevels) - 1) == top)
			WMRemoveFromArray(scr->topLevels, top);
	}
	W_ReleaseDrag(scr);
	W_ReleaseBalloons(scr);
	wfree(scr->snapshotFile);
	{
		int i;

		for (i = 0; i < 2; i++)
			wfree(scr->selection[i].fixedText);
	}
	W_ReleaseSystemPixmaps(scr);
	W_ReleaseDecorations(scr);
	W_ReleaseFonts(scr);
	WMReleasePixmap(scr->applicationIconPixmap);
	RReleaseImage(scr->applicationIconImage);
	WMReleaseColor(scr->white);
	WMReleaseColor(scr->black);
	WMReleaseColor(scr->gray);
	WMReleaseColor(scr->darkGray);
	WMReleaseColor(scr->text);
	WMReleaseColor(scr->disabledText);
	WMReleaseColor(scr->base);
	WMReleaseColor(scr->selected);
	WMReleaseColor(scr->selectedText);
	WMReleaseColor(scr->accent);
	WMReleaseColor(scr->control);
	WMReleaseColor(scr->mark);
	WMReleaseColor(scr->knob);
	WMReleaseColor(scr->separator);
	WMReleaseColor(scr->sidebar);
	WMReleaseColor(scr->secondaryText);
	WMReleaseColor(scr->nextWhite);
	WMReleaseColor(scr->nextDarkGray);
	WMReleaseColor(scr->nextBlack);
	if (scr->menuTitleFont)
		WMReleaseFont(scr->menuTitleFont);
	if (scr->menuFont)
		WMReleaseFont(scr->menuFont);
	wfree(scr->paletteKey);
	W_UnwatchFiles(scr->lookWatch);
	WMFreeArray(scr->lookFiles);
	WMFreeArray(scr->topLevels);
	if (scr->backend) {
		scr->backend->screen = NULL;
		if (scr->backend->ops->destroy)
			scr->backend->ops->destroy(scr->backend);
	}
	if (defaultScreen == scr)
		defaultScreen = NULL;
	wfree(scr);
}

WMBackend *WMScreenBackend(WMScreen *scr)
{
	return scr->backend;
}

unsigned int WMScreenWidth(WMScreen *scr)
{
	return scr->width;
}

unsigned int WMScreenHeight(WMScreen *scr)
{
	return scr->height;
}

int WMScreenOutputCount(WMScreen *scr)
{
	WMBackend *b = WMScreenBackend(scr);

	return b && b->ops->outputCount ? b->ops->outputCount(b) : 1;
}

WMRect WMGetScreenAreaAt(WMScreen *scr, int x, int y)
{
	WMBackend *b = WMScreenBackend(scr);
	WMRect area;

	if (b && b->ops->outputArea && b->ops->outputArea(b, x, y, &area) && area.size.width > 0 &&
	    area.size.height > 0)
		return area;
	area.pos.x = area.pos.y = 0;
	area.size.width = scr->width;
	area.size.height = scr->height;
	return area;
}

int WMScreenDepth(WMScreen *scr)
{
	(void)scr;
	return 32;
}

void WMBell(WMScreen *scr)
{
	if (scr->visualBell)
		WMFlashScreen(scr);
	if (scr->backend->ops->bell)
		scr->backend->ops->bell(scr->backend);
}

/* --- application icon -------------------------------------------------- */

void WMSetApplicationIconImage(WMScreen *scr, RImage *image)
{
	RRetainImage(image);
	RReleaseImage(scr->applicationIconImage);
	scr->applicationIconImage = image;
	WMReleasePixmap(scr->applicationIconPixmap);
	scr->applicationIconPixmap = image ? WMCreatePixmapFromRImage(scr, image, 0) : NULL;
	WMSetPixmapOutlined(scr->applicationIconPixmap, True);
	WMPostNotificationName(WMApplicationIconDidChangeNotification, scr, NULL);
}

RImage *WMGetApplicationIconImage(WMScreen *scr)
{
	return scr->applicationIconImage;
}

void WMSetApplicationIconPixmap(WMScreen *scr, WMPixmap *icon)
{
	WMRetainPixmap(icon);
	WMReleasePixmap(scr->applicationIconPixmap);
	scr->applicationIconPixmap = icon;
	RReleaseImage(scr->applicationIconImage);
	scr->applicationIconImage = icon ? RRetainImage(icon->image) : NULL;
	WMPostNotificationName(WMApplicationIconDidChangeNotification, scr, NULL);
}

WMPixmap *WMGetApplicationIconPixmap(WMScreen *scr)
{
	return scr->applicationIconPixmap ? scr->applicationIconPixmap : scr->defaultObjectIcon;
}

WMPixmap *WMCreateApplicationIconBlendedPixmap(WMScreen *scr, const RColor *color)
{
	RImage *image = scr->applicationIconImage;
	RColor gray = { 0xae, 0xaa, 0xae, 255 };

	if (image == NULL)
		image = scr->defaultObjectIcon ? scr->defaultObjectIcon->image : NULL;
	if (image == NULL)
		return NULL;
	return WMCreateBlendedPixmapFromRImage(scr, image, color ? color : &gray);
}

/* --- loops ------------------------------------------------------------- */

void WMFlushScreen(WMScreen *scr)
{
	W_View *top;
	WMArrayIterator iter;

	if (scr == NULL)
		return;
	W_RunLayout(scr);	/* the sizes first: what moves is painted where it goes */
	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		W_FlushTopLevel(top);
	}
}

Bool WMScreenPending(WMScreen *scr)
{
	if (scr->backend->ops->pendingEvents)
		return scr->backend->ops->pendingEvents(scr->backend) > 0;
	return False;
}

Bool WMProcessEvents(WMScreen *scr, int timeout_ms)
{
	Bool did = False;
	int wait = timeout_ms;

	WMFlushScreen(scr);
	if (W_HaveTimerHandlers()) {
		int next = W_MillisecondsToNextTimer();

		if (wait < 0 || (next >= 0 && next < wait))
			wait = next;
	}
	if (scr->backend->ops->dispatch && scr->backend->ops->dispatch(scr->backend, 0))
		did = True;
	if (!did) {
		/* timers, idle handlers and file descriptors (where a real
		 * backend registers its connection) */
		if (WHandleEvents(wait))
			did = True;
	} else {
		WHandleEvents(0);
	}
	WMFlushScreen(scr);
	return did;
}

/* True when the backend says no input can ever arrive (see pendingEvents). */
static Bool starved(WMScreen *scr)
{
	return scr->backend->ops->pendingEvents != NULL &&
		scr->backend->ops->pendingEvents(scr->backend) == 0;
}

void WMScreenMainLoop(WMScreen *scr)
{
	scr->mainLoop = True;
	while (scr->mainLoop) {
		if (!WMProcessEvents(scr, -1) && starved(scr) && !W_HaveTimerHandlers())
			break;
	}
}

void WMBreakMainLoop(WMScreen *scr)
{
	scr->mainLoop = False;
}

void WMQuitAction(WMWidget *self, void *clientData)
{
	(void)clientData;
	WMBreakMainLoop(WMWidgetScreen(self));
}

/* --- a program: its screen, its window run or drawn to a file --------------- */

/* "640x480": True, the two numbers set */
static Bool parseSize(const char *s, unsigned *w, unsigned *h)
{
	char *end;
	unsigned long a, b;

	if (s == NULL || *s < '0' || *s > '9')
		return False;
	a = strtoul(s, &end, 10);
	if (*end != 'x' || end[1] < '0' || end[1] > '9')
		return False;
	b = strtoul(end + 1, &end, 10);
	if (*end || a == 0 || b == 0 || a > 32768 || b > 32768)
		return False;
	*w = (unsigned)a;
	*h = (unsigned)b;
	return True;
}

WMScreen *WMOpenApplicationScreen(int *argc, char **argv)
{
	const char *file = NULL;
	unsigned w = 0, h = 0;
	WMScreen *scr;
	int i, k, taken;

	for (i = 1; argc && argv && i < *argc; i++) {
		if (strcmp(argv[i], "-snapshot") != 0 || i + 1 >= *argc)
			continue;
		file = argv[i + 1];
		taken = 2 + (i + 2 < *argc && parseSize(argv[i + 2], &w, &h));
		for (k = i; k + taken <= *argc; k++)
			argv[k] = argv[k + taken];
		*argc -= taken;
		break;
	}
	if (file == NULL)
		return WMOpenScreen(NULL);
	/* room for the largest window asked for: the windows are drawn alone, the screen only for menus */
	scr = WMCreateScreen(WMCreateHeadlessBackend(WMAX(1280, w), WMAX(1024, h)));
	if (scr) {
		scr->snapshotFile = wstrdup(file);
		scr->snapshotWidth = w;
		scr->snapshotHeight = h;
	}
	return scr;
}

const char *WMGetScreenSnapshotFile(WMScreen *scr)
{
	return scr ? scr->snapshotFile : NULL;
}

RImage *WMSnapshotWindow(WMWindow *win)
{
	W_View *view = W_VIEW(win);

	if (view->surface == NULL)
		return NULL;
	W_SettleLayout(view);	/* drawn without being shown: laid out as it would show */
	WMFlushScreen(view->screen);
	return WMHeadlessSnapshotSurface(view->surface);
}

RImage *WMSnapshotScreen(WMScreen *scr)
{
	if (scr->backend->ops->name == NULL || strcmp(scr->backend->ops->name, "headless") != 0)
		return NULL;	/* a real display: its pixels are the compositor's */
	WMFlushScreen(scr);
	return WMHeadlessSnapshotScreen(scr->backend);
}

#define SNAPSHOT_GAP 10	/* between the images of one snapshot */

Bool WMSaveScreenSnapshot(WMScreen *scr, RImage **images, int count)
{
	RColor gap = { 0x50, 0x50, 0x60, 255 };
	RImage *all = NULL;
	int i, n = 0, width = 0, height = 0, x = 0;
	Bool ok = False;

	for (i = 0; i < count; i++)
		if (images[i]) {
			width += (n++ ? SNAPSHOT_GAP : 0) + (int)images[i]->width;
			height = WMAX(height, (int)images[i]->height);
		}
	if (n == 1) {
		for (i = 0; images[i] == NULL; i++)
			;
		all = images[i];
		images[i] = NULL;
	} else if (n > 1 && (all = RCreateImage((unsigned)width, (unsigned)height, False)) != NULL) {
		RClearImage(all, &gap);
		for (i = 0; i < count; i++)
			if (images[i]) {
				RCombineArea(all, images[i], 0, 0, images[i]->width, images[i]->height, x, 0);
				x += (int)images[i]->width + SNAPSHOT_GAP;
			}
	}
	if (all && scr->snapshotFile)
		ok = RSaveImage(all, scr->snapshotFile, "PNG");
	if (!ok)
		werror("could not write %s", scr->snapshotFile ? scr->snapshotFile : "the snapshot");
	if (all)
		RReleaseImage(all);
	for (i = 0; i < count; i++)
		if (images[i])
			RReleaseImage(images[i]);
	return ok;
}

void WMShowWindow(WMWindow *win)
{
	W_View *view = W_VIEW(win);
	WMScreen *scr = view->screen;

	if (view->flags.mapped)
		return;
	WMRealizeWidget(win);	/* measured: as large as its content needs */
	if (scr->snapshotWidth)
		WMResizeWidget(win, scr->snapshotWidth, scr->snapshotHeight);	/* never below that */
	WMMapSubwidgets(win);
	WMMapWidget(win);
}

int WMRunWindow(WMWindow *win)
{
	WMScreen *scr = W_VIEW(win)->screen;
	RImage *img;

	WMShowWindow(win);
	if (scr->snapshotFile == NULL) {
		WMScreenMainLoop(scr);
		return 0;
	}
	img = WMSnapshotWindow(win);
	return WMSaveScreenSnapshot(scr, &img, 1) ? 0 : 1;
}

void WMRunModalLoop(WMScreen *scr, WMView *view)
{
	WMView *oldModal = scr->modalView;
	Bool oldLoop = scr->modalLoop;

	scr->modalView = view;
	scr->modalLoop = True;
	scr->modalDepth++;
	W_RetainView(view);
	while (scr->modalLoop) {
		if (!WMProcessEvents(scr, -1) && starved(scr)) {
			wwarning("modal loop has no event source left; leaving it");
			break;
		}
	}
	W_ReleaseView(view);
	scr->modalDepth--;
	scr->modalView = oldModal;
	scr->modalLoop = oldLoop;
	WMFlushScreen(scr);
}

void WMBreakModalLoop(WMScreen *scr)
{
	scr->modalLoop = False;
}

void WMScreenSizeChanged(WMScreen *scr)
{
	if (scr && scr->backend && scr->backend->ops->getScreenSize)
		scr->backend->ops->getScreenSize(scr->backend, &scr->width, &scr->height);
}
