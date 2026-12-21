/*
 * app.c -- the window of wmedit, the graphical mode of Waymaker's text
 * editor
 *
 * The window: the menu bar, the find bar (when open), the tabs over the
 * text (the Explorer beside them) and the status bar, in a column. The documents are the text layer's; what it
 * asks of a mode (face_*) is answered here: the clipboard of the
 * desktop, the theme and the font of the settings.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DISK_CHECK	1000	/* ms: the files looked at, changed by others */
#define COUNT_STEP	((pos_t)1 << 20)	/* the bytes of lines counted at a time */

WMScreen *scr;
WMWindow *win;
EditView *editor;

static WMHandlerID updating, idling;
static char *clipboard;		/* what the desktop's clipboard has of the editor */
static size_t clipboardLen;

/* ------------------------------------------------------------------ */
/* What the text layer asks                                           */
/* ------------------------------------------------------------------ */

void face_again(void)
{
	app_update();
}

static WMData *convertClipboard(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	(void)view;
	(void)sel;
	(void)mime;
	(void)cdata;
	return clipboard ? WMCreateDataWithBytes(clipboard, (unsigned)clipboardLen) : NULL;
}

static WMSelectionProcs clipboardProcs = { convertClipboard, NULL, NULL };

void face_clipboard(const char *s, size_t n)
{
	free(clipboard);
	clipboard = malloc(n + 1);
	clipboardLen = clipboard ? n : 0;
	if (clipboard) {
		memcpy(clipboard, s, n);
		clipboard[n] = 0;
	}
	WMCreateSelectionHandler(EVView(editor), WMSelectionClipboard, &clipboardProcs, NULL);
}

static void pasteClipboard(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	(void)view;
	(void)sel;
	(void)mime;
	(void)cdata;
	if (data == NULL || !docs)
		return;	/* nothing on the clipboard, or no text */
	text_paste_clipboard((const char *)WMDataBytes(data), WMGetDataLength(data));
	cursor_visible();
	app_update_now();
}

/* the editor's own clipboard when it is the desktop's (a whole line copied
 * stays a line); else what the desktop's has, asked of its owner */
int face_paste(void)
{
	if (WMGetSelectionOwnerView(scr, WMSelectionClipboard) == EVView(editor))
		return 0;
	WMRequestSelection(EVView(editor), WMSelectionClipboard, "text/plain;charset=utf-8", pasteClipboard, NULL);
	return 1;
}

void face_settings(void)
{
	app_apply_settings();
}

/* ------------------------------------------------------------------ */
/* The theme and the font                                             */
/* ------------------------------------------------------------------ */

static unsigned long rgbOf(WMColor *c)
{
	return (unsigned long)(WMRedComponentOfColor(c) >> 8) << 16 |
		(unsigned long)(WMGreenComponentOfColor(c) >> 8) << 8 | (WMBlueComponentOfColor(c) >> 8);
}

/* the editor's light or dark palette; the system's: the text and the base
 * of the desktop's theme, the syntax of the editor's palette that reads
 * on that base */
void app_palette(struct palette *pal)
{
	unsigned long p[PAL_COUNT];
	int theme = settings_theme();

	if (theme == THEME_SYSTEM) {
		unsigned long base = rgbOf(WMBaseColor(scr));

		memcpy(p, colour_light(base) ? palette_light : palette_dark, sizeof(p));
		p[PAL_FG] = rgbOf(WMTextColor(scr));
		p[PAL_BG] = base;
	} else {
		memcpy(p, theme == THEME_DARK ? palette_dark : palette_light, sizeof(p));
	}
	palette_make(pal, p);
}

/* the font of the settings: a family (or a file), at the size of the
 * settings; the system's monospaced one when none */
/* the size of the text and of the Explorer when none is set: the system's
 * font a quarter larger (two steps of the zoom), the menus and the bars
 * at the system's own */
int app_text_px(void)
{
	WMFont *system = WMDefaultSystemFont(scr);
	int px = system ? WMFontPixelSize(system) : 13;

	if (system)
		WMReleaseFont(system);
	return (px * 5 + 2) / 4;
}

static WMFont *settingsFont(void)
{
	const char *name = settings_font();
	int px = settings_font_size();
	WMFont *font = NULL;
	char spec[PATH_MAX_ + 32];

	if (px <= 0)
		px = app_text_px();
	if (name[0]) {
		snprintf(spec, sizeof(spec), "%s:pixelsize=%d", name, px);
		font = WMCreateFont(scr, spec);
	}
	if (font == NULL)
		font = WMMonospaceFontOfSize(scr, px);
	return font;
}

static void putColour(WMPropList *dict, const char *key, unsigned long rgb)
{
	char text[8];
	WMPropList *k, *v;

	snprintf(text, sizeof text, "#%06lx", rgb & 0xffffff);
	k = WMCreatePLString(key);
	v = WMCreatePLString(text);
	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

/* a texture of Window Maker's style: (solid, "#rrggbb") */
static void putSolid(WMPropList *dict, const char *key, unsigned long rgb)
{
	char text[8];
	WMPropList *k, *a, *e[2];

	snprintf(text, sizeof text, "#%06lx", rgb & 0xffffff);
	e[0] = WMCreatePLString("solid");
	e[1] = WMCreatePLString(text);
	a = WMCreatePLArray(e[0], e[1], NULL);
	k = WMCreatePLString(key);
	WMPutInPLDictionary(dict, k, a);
	WMReleasePropList(k);
	WMReleasePropList(a);
	WMReleasePropList(e[0]);
	WMReleasePropList(e[1]);
}

/*
 * The theme of the settings on the whole window, not the text alone: the
 * Light and Dark ones lay the editor's colours over the desktop's (the
 * bars, the side bar, the panels: libwings' palette; the menus as they
 * open: the keys of Window Maker's style they are drawn in; no file
 * written); the System one leaves the desktop's.
 */
static void themeWidgets(void)
{
	static int laid = -1;	/* the theme laid over: -1 none */
	int theme = settings_theme();
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMPropList *dict, *k, *v;
	const unsigned long *p;
	unsigned long sel;

	if (theme == laid || (theme == THEME_SYSTEM && laid < 0))
		return;
	laid = theme == THEME_SYSTEM ? -1 : theme;
	if (theme == THEME_SYSTEM) {
		WMSetUDGlobalOverrides(ud, NULL);
	} else {
		p = theme == THEME_DARK ? palette_dark : palette_light;
		/* the selector: the palette's blue a little over the base when dark,
		 * light enough for the text over it to read */
		sel = theme == THEME_DARK ? colour_blend(p[PAL_BLUE], p[PAL_BG], 5, 8) : 0xcce4f7;
		dict = WMCreatePLDictionary(NULL, NULL);
		k = WMCreatePLString("WidgetColors");	/* not the GTK or Qt theme's */
		v = WMCreatePLString("none");
		WMPutInPLDictionary(dict, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		/* the face a shade off the text's background, as an editor's bars */
		putColour(dict, "WidgetBackColor", colour_blend(p[PAL_BG], p[PAL_FG], theme == THEME_DARK ? 15 : 14, 16));
		putColour(dict, "WidgetTextColor", p[PAL_FG]);
		putColour(dict, "WidgetBaseColor", p[PAL_BG]);
		putColour(dict, "WidgetAccentColor", p[PAL_BLUE]);
		putColour(dict, "WidgetSelectedColor", sel);
		putColour(dict, "WidgetSelectedTextColor", p[PAL_FG]);
		/* the menus, opened from the bar or by the right button */
		putSolid(dict, "MenuTextBack", colour_blend(p[PAL_BG], p[PAL_FG], theme == THEME_DARK ? 14 : 15, 16));
		putSolid(dict, "MenuTitleBack", colour_blend(p[PAL_BG], p[PAL_FG], 13, 16));
		putColour(dict, "MenuTextColor", p[PAL_FG]);
		putColour(dict, "MenuTitleColor", p[PAL_FG]);
		putColour(dict, "MenuDisabledColor", colour_blend(p[PAL_FG], p[PAL_BG], 9, 16));
		putColour(dict, "HighlightColor", sel);
		putColour(dict, "HighlightTextColor", p[PAL_FG]);
		WMSetUDGlobalOverrides(ud, dict);
		WMReleasePropList(dict);
	}
	WMReloadWidgetTheme(scr);
}

void app_apply_settings(void)
{
	struct palette pal;
	WMFont *font;

	themeWidgets();
	font = settingsFont();
	app_palette(&pal);
	EVSetPalette(editor, &pal);
	if (font) {
		EVSetFont(editor, font);
		WMReleaseFont(font);
	}
	diffview_apply_settings();
	rows_stale = 1;
	bar_stale = 1;
	app_update();
}

static void paletteChanged(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (settings_theme() == THEME_SYSTEM)
		app_apply_settings();
}

/* the zoom of the window, all of it: the text, the menus (they open at the
 * zoom of their window), the bars; kept in the settings as it changes,
 * whatever changed it (the View menu, Ctrl + - 0 of libwings' window, Ctrl
 * and the wheel over the text) */
void app_zoom(int step)
{
	WMSetWindowZoom(win, step == 0 ? 1.0 : WMNextZoomStep(WMGetWindowZoom(win), step));
}

static void zoomChanged(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	settings_set_zoom((int)(WMGetWindowZoom(win) * 100 + 0.5));
}

static void zoomed(EditView *ev, int direction, void *data)
{
	(void)ev;
	(void)data;
	app_zoom(direction);
}

/* ------------------------------------------------------------------ */
/* Showing the changes                                                */
/* ------------------------------------------------------------------ */

static void updateTitle(void)
{
	char title[sizeof(D->name) + 64];

	if (docs == 0) {
		WMSetWindowTitle(win, plat_name);
		return;
	}
	snprintf(title, sizeof(title), "%s%s - %s", buf_dirty(B) ? "\xe2\x97\x8f " : "", D->name, plat_name);
	WMSetWindowTitle(win, title);
	WMSetWindowMiniwindowTitle(win, D->name);
}

void app_update_now(void)
{
	if (updating) {
		WMDeleteIdleHandler(updating);
		updating = NULL;
	}
	diffview_update();
	EVUpdate(editor);
	tabs_update();
	reloadbar_update();
	sidebar_update();
	statusbar_update();
	menus_update();
	updateTitle();
	show_errors();
}

static void updateWhenIdle(void *data)
{
	(void)data;
	updating = NULL;
	app_update_now();
}

void app_update(void)
{
	if (updating == NULL)
		updating = WMAddIdleHandler(updateWhenIdle, NULL);
}

static void changed(EditView *ev, void *data)
{
	(void)ev;
	(void)data;
	app_update_now();
}

static void command(int a, void *data)
{
	(void)data;
	app_action(a);
}

static void context(EditView *ev, int x, int y, void *data)
{
	(void)ev;
	(void)data;
	menus_context(x, y);
}

/* ------------------------------------------------------------------ */
/* Idle work                                                          */
/* ------------------------------------------------------------------ */

/* the lines counted a slice at a time; the finder's walk and search */
static void idleWork(void *data)
{
	Bool more = False;

	(void)data;
	idling = NULL;
	if (docs && D->linenums && !buf_lines_known()) {
		more = buf_count_step(COUNT_STEP);
		if (!more || buf_lines_known())
			app_update();
	}
	finder_idle();	/* its work, or closing it */
	if (finder_shown())
		more = more || finder_busy();
	if (sidebar_busy()) {
		sidebar_idle();
		more = more || sidebar_busy();
	}
	if (more)
		idling = WMAddIdleHandler(idleWork, NULL);
}

void app_work(void)
{
	if (idling == NULL)
		idling = WMAddIdleHandler(idleWork, NULL);
}

/* now and then: a file another program changed, or cut while mapped */
static void checkFiles(void *data)
{
	(void)data;
	file_idle();
	sidebar_check();
	if (file_lost())
		error("Part of a file was lost: another program cut it", 0);
	else if (docs && doc_disk_changed() == DISK_CHANGED)
		ask_reload();
	if (nerr)
		app_update();
	app_work();
}

/* ------------------------------------------------------------------ */
/* The Explorer at a side                                             */
/* ------------------------------------------------------------------ */

static WMSplitView *split;
static WMWidget *side;
static WMBox *pane;	/* the tabs and the text, in a column */
static WMView *diff;	/* a file's changes, in place of the text */
static WMHandlerID keepWidth;

#define SIDE_MIN 120
#define EDITOR_MIN 160

static int sideIndex(void)
{
	return settings_explorer_side() ? 1 : 0;
}

static void constrainSplit(WMSplitView *sp, int index, int *min, int *max)
{
	(void)sp;
	(void)max;
	if (!settings_explorer())
		return;
	*min = index == sideIndex() ? SIDE_MIN : EDITOR_MIN;
}

/* the window resized: the side bar keeps its width, the editor the rest */
static void splitResized(WMSplitView *sp, unsigned w, unsigned h)
{
	(void)w;
	(void)h;
	if (WMGetSplitViewSubviewsCount(sp) > 1)
		WMSetSplitViewSubviewSize(sp, sideIndex(), settings_explorer_width());
	else
		WMAdjustSplitViewSubviews(sp);
}

static void widthKept(void *data)
{
	(void)data;
	keepWidth = NULL;
	if (settings_explorer() && WMGetSplitViewSubviewsCount(split) > 1)
		settings_set_explorer_width(WMGetSplitViewSubviewSize(split, sideIndex()));
}

/* the divider dragged: the width kept once it rests (the settings written once) */
static void dividerMoved(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (keepWidth)
		WMDeleteTimerHandler(keepWidth);
	keepWidth = WMAddTimerHandler(400, widthKept, NULL);
}

/* the side bar where the settings say (or none), the editor beside it */
static void placeSide(void)
{
	while (WMGetSplitViewSubviewsCount(split) > 0)
		WMRemoveSplitViewSubviewAt(split, 0);
	WMUnmapWidget(side);
	if (settings_explorer()) {
		if (sideIndex() == 0)
			WMAddSplitViewSubview(split, WMWidgetView(side));
		WMAddSplitViewSubview(split, WMWidgetView(pane));
		if (sideIndex() == 1)
			WMAddSplitViewSubview(split, WMWidgetView(side));
		WMSetSplitViewSubviewSize(split, sideIndex(), settings_explorer_width());
	} else {
		WMAddSplitViewSubview(split, WMWidgetView(pane));
	}
	sidebar_update();
}

void app_set_explorer(int shown)
{
	settings_set_explorer(shown);
	placeSide();
	if (shown)
		sidebar_focus();
	else
		WMSetFocusToView(EVView(editor));
}

void app_set_explorer_side(int s)
{
	settings_set_explorer_side(s);
	placeSide();
}

void app_show_diff(Bool shown)
{
	if (shown) {
		WMUnmapWidget(editor);
		WMMapView(diff);
	} else {
		WMUnmapView(diff);
		WMMapWidget(editor);
		WMSetFocusToView(EVView(editor));
	}
	/* the one shown in the other's place: the column rearranged as they are mapped */
}

/* ------------------------------------------------------------------ */
/* The window                                                         */
/* ------------------------------------------------------------------ */

static void closeWindow(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	app_action(A_EXIT);
}

static int keyHook(WMEvent *event)
{
	if (event->window != WMWidgetView(win))
		return 0;
	if (event->type == KeyRelease || event->type == FocusOut) {
		menus_key(event);	/* Alt let go: the letters of the bar hidden */
		return 0;
	}
	if (event->type != KeyPress)
		return 0;
	return sidebar_key(event) || menus_key(event);
}

static void (*quitAction)(void);

void app_quit(void)
{
	if (quitAction)
		quitAction();
}

void app_create(WMScreen *screen, void (*quit)(void))
{
	WMBox *box;
	WMWidget *w, *reload;
	int cw, ch;

	scr = screen;
	quitAction = quit;
	{	/* its icon (installed with it), drawn as shapes: sharp in its panels at any scale */
		WMPixmap *icon = WMCreateScalableIconPixmap(scr, "wmedit", WMPanelIconSize);

		if (icon) {
			WMSetApplicationIconPixmap(scr, icon);
			WMReleasePixmap(icon);
		}
	}
	win = WMCreateWindow(scr, "wmedit");
	WMSetWindowCloseAction(win, closeWindow, NULL);
	box = WMCreateColumnBox(win);
	WMSetBoxBorderWidth(box, 0);
	WMSetBoxSpacing(box, 0);
	WMSetWindowLayout(win, box);
	WMAddBoxWidget(box, menus_create(box), False, True);
	w = findbar_create(box);
	WMAddBoxWidget(box, w, False, True);
	reload = reloadbar_create(box);
	WMAddBoxWidget(box, reload, False, True);
	split = WMCreateSplitView(box);
	WMSetSplitViewVertical(split, True);
	WMSetSplitViewThinDividers(split, True);	/* a line, the resize cursor over it */
	WMAddBoxWidget(box, split, True, True);
	side = sidebar_create(split);
	pane = WMCreateColumnBox(split);
	WMSetBoxBorderWidth(pane, 0);
	WMSetBoxSpacing(pane, 0);
	WMAddBoxWidget(pane, tabs_create(pane), False, True);
	editor = EVCreate((WMWidget *)pane);
	WMAddBoxWidget(pane, editor, True, True);
	diff = diffview_create((WMWidget *)pane);
	WMAddBoxSubview(pane, diff, True, True, WMBoxNaturalSize, 0, 0);
	WMSetSplitViewConstrainProc(split, constrainSplit);
	WMSetSplitViewResizeSubviewsProc(split, splitResized);
	WMAddNotificationObserver(dividerMoved, NULL, WMSplitViewDidResizeSubviewsNotification, split);
	WMAddBoxWidget(box, statusbar_create(box), False, True);
	EVSetCommandAction(editor, command, NULL);
	EVSetChangeAction(editor, changed, NULL);
	EVSetContextAction(editor, context, NULL);
	EVSetZoomAction(editor, zoomed, NULL);
	app_apply_settings();
	/* 100 columns by 34 rows at first (the bars take some); as small as a few */
	EVCellSize(editor, &cw, &ch);
	WMSetWidgetPreferredSize(editor, (unsigned)(20 * cw), (unsigned)(4 * ch));
	WMResizeWidget(win, (unsigned)(100 * cw), (unsigned)(34 * ch));
	WMHookEventHandler(keyHook);
	WMAddNotificationObserver(paletteChanged, NULL, WMPaletteDidChangeNotification, scr);
	WMSetWindowZoom(win, settings_zoom() / 100.0);
	WMAddNotificationObserver(zoomChanged, NULL, WMWindowZoomDidChangeNotification, win);
	WMAddPersistentTimerHandler(DISK_CHECK, checkFiles, NULL);
	placeSide();
	WMRealizeWidget(win);
	WMMapSubwidgets(box);
	WMMapSubwidgets(pane);
	WMUnmapView(diff);	/* the changes of a file: when asked for */
	WMMapWidget(pane);
	WMUnmapWidget(w);	/* the find bar: when asked for */
	WMUnmapWidget(reload);	/* File Changed: when another program changed the file */
	WMMapWidget(box);	/* the box itself: else the window shows empty */
	WMMapWidget(win);
	WMSetFocusToView(EVView(editor));
	app_update_now();
	app_work();
}
