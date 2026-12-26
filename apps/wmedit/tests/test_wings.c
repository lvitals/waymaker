/*
 * test_wings.c -- wmedit, the window, on libwings' headless backend: the
 * text painted, the keys typed and their shortcuts, the menu bar, the
 * status bar, Find, closing a document with unsaved changes
 *
 * Set WMEDIT_SNAPSHOT=file.png to save the screen of the first test.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../src/wings/wmedit.h"
#include "testui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char plat_name[] = "wmedit";
const char *const plat_options[] = { 0 };

static int quits;
static char dir[] = "/tmp/wmedit-wings-XXXXXX";

static void quit(void)
{
	quits++;
}

static char *text(void)
{
	char *s = malloc(buf_len() + 1);

	buf_copy(0, buf_len(), s);
	s[buf_len()] = 0;
	return s;
}

static void checkText(const char *want, int line)
{
	char *t = text();

	if (strcmp(t, want) != 0)
		fprintf(stderr, "line %d: \"%s\", expected \"%s\"\n", line, t, want);
	CHECK(strcmp(t, want) == 0);
	free(t);
}
#define CHECK_TEXT(s) checkText(s, __LINE__)

/* the idle work and the timers run: what the program does between events */
static void settle(void)
{
	int i;

	for (i = 0; i < 20; i++)
		WMProcessEvents(tScreen, 5);
	WMFlushScreen(tScreen);
}

static void closeAll(void)
{
	while (docs)
		doc_close();	/* not asked: the test's */
	app_update_now();
}

/* a new document, empty, in the window */
static void fresh(void)
{
	closeAll();
	doc_new();
	app_update_now();
	WMSetFocusToView(EVView(editor));
	settle();
}

static void key(unsigned keysym, const char *text, unsigned state)
{
	tKey(NULL, keysym, text, state);
	settle();
}

/* a key, a text queued for a modal panel (its own loop reads them) */
static void queueKey(unsigned keysym, const char *text)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = keysym;
	if (text)
		strncpy(ev.text, text, sizeof(ev.text) - 1);
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
}

static void queueText(const char *s)
{
	char one[2] = { 0, 0 };

	for (; *s; s++) {
		one[0] = *s;
		queueKey((unsigned char)*s, one);
	}
}

/* the pixels of the screen over a view (its subviews' too) that are not rgb */
static int countNot(WMView *view, unsigned long rgb)
{
	RImage *img;
	WMPoint at = WMGetViewScreenPosition(view);
	WMSize size = WMGetViewSize(view);
	int x, y, n = 0, bpp;

	WMFlushScreen(tScreen);
	img = WMHeadlessSnapshotScreen(WMScreenBackend(tScreen));
	if (img == NULL)
		return -1;
	bpp = img->format == RRGBAFormat ? 4 : 3;
	for (y = at.y; y < at.y + (int)size.height && y < img->height; y++)
		for (x = at.x; x < at.x + (int)size.width && x < img->width; x++) {
			unsigned char *p = img->data + ((size_t)y * (size_t)img->width + (size_t)x) * (size_t)bpp;

			if (((unsigned long)p[0] << 16 | (unsigned long)p[1] << 8 | p[2]) != rgb)
				n++;
		}
	RReleaseImage(img);
	return n;
}

/* the text painted: more ink on the text area with it typed (on a line
 * that is not the cursor's, whose band is painted all along) */
static void testPainted(void)
{
	struct palette pal;
	int empty, typed;

	fresh();
	app_palette(&pal);
	empty = countNot(EVView(editor), pal.back);
	tType(NULL, "int main(void) { return 0; }");
	key(WK_Return, "\r", 0);
	typed = countNot(EVView(editor), pal.back);
	CHECK(empty >= 0);
	CHECK(typed > empty + 100);
	CHECK_TEXT("int main(void) { return 0; }\n");
	if (getenv("WMEDIT_SNAPSHOT"))
		tSnapshot(tScreen, getenv("WMEDIT_SNAPSHOT"));
}

/* keys: typed text, the text's own (Return, BackSpace, Ctrl+A), the
 * window's (Ctrl+N, a new document) */
static void testKeys(void)
{
	fresh();
	tType(NULL, "abc");
	key(WK_Return, "\r", 0);
	tType(NULL, "de");
	key(WK_BackSpace, NULL, 0);
	settle();
	CHECK_TEXT("abc\nd");
	CHECK(buf_dirty(B));
	key('a', "a", ControlMask);
	CHECK(has_sel());
	CHECK_INT((int)sel_begin(), 0);
	CHECK_INT((int)sel_end(), 5);
	key('z', "z", ControlMask);	/* undo */
	CHECK_TEXT("abc\nde");
	CHECK_INT(ndocs, 1);
	key('n', "n", ControlMask);
	CHECK_INT(ndocs, 2);
	CHECK_TEXT("");
}

/* the title: the name, a dot while there are unsaved changes */
static void testTitle(void)
{
	char *title;

	fresh();
	title = WMGetWindowTitle(win);
	CHECK(title && strncmp(title, "\xe2\x97\x8f", 3) != 0 && strstr(title, "wmedit"));
	tType(NULL, "x");
	settle();
	title = WMGetWindowTitle(win);
	CHECK(title && strncmp(title, "\xe2\x97\x8f ", 4) == 0);
}

/* the menu bar: Alt and a title's letter, F10; a shortcut that is not the
 * text's (Ctrl+F) goes to the window; letters with no Alt to the text */
static void testMenus(void)
{
	WMEvent ev;

	fresh();
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = 'e';
	ev.state = Mod1Mask;
	CHECK(menus_key(&ev));
	settle();
	key(WK_Escape, NULL, 0);
	ev.keysym = 'q';
	ev.state = 0;
	strcpy(ev.text, "q");
	CHECK(!menus_key(&ev));
	ev.keysym = 'f';
	ev.state = ControlMask;
	strcpy(ev.text, "f");
	CHECK(menus_key(&ev));
	settle();
	CHECK(findbar_shown());
	findbar_hide();
	settle();
}

/* Find: the selection taken, looked for as it is typed, Return the next,
 * Escape closed and the text focused again */
static void testFind(void)
{
	fresh();
	tType(NULL, "one two one two");
	settle();
	key(WK_Home, NULL, 0);
	key('f', "f", ControlMask);
	CHECK(findbar_shown());
	tType(NULL, "two");
	settle();
	CHECK(has_sel());
	CHECK_INT((int)sel_begin(), 4);
	key(WK_Return, "\r", 0);
	CHECK_INT((int)sel_begin(), 12);
	key(WK_Escape, NULL, 0);
	CHECK(!findbar_shown());
	tType(NULL, "!");	/* the text has the keys again: in place of the selection */
	settle();
	CHECK_TEXT("one two one !");
}

/* closing with unsaved changes: asked; Cancel keeps it, Save writes it */
static void testClose(void)
{
	char path[64];
	FILE *f;
	char got[32] = "";

	closeAll();
	snprintf(path, sizeof(path), "%s/close.txt", dir);
	f = fopen(path, "w");
	fputs("old\n", f);
	fclose(f);
	CHECK(doc_open(path));
	app_update_now();
	WMSetFocusToView(EVView(editor));
	settle();
	key(WK_End, NULL, 0);
	tType(NULL, "er");
	settle();
	app_action(A_CLOSE);
	settle();
	CHECK_INT(ndocs, 1);	/* asked, not closed */
	key(WK_Escape, NULL, 0);	/* Cancel */
	CHECK_INT(ndocs, 1);
	CHECK(buf_dirty(B));
	app_action(A_CLOSE);
	settle();
	key(WK_Return, "\r", 0);	/* Save */
	CHECK_INT(ndocs, 0);
	f = fopen(path, "r");
	if (f) {
		if (!fgets(got, sizeof(got), f))
			got[0] = 0;
		fclose(f);
	}
	CHECK(strcmp(got, "older\n") == 0);
	unlink(path);
}

/* File > Open: the file panel, a name typed; the document opened (the
 * panel's names freed once: they are the array's) */
static void testOpen(void)
{
	char path[64];
	FILE *f;

	closeAll();
	snprintf(path, sizeof(path), "%s/open.txt", dir);
	f = fopen(path, "w");
	fputs("opened\n", f);
	fclose(f);
	strcpy(project_dir, dir);
	WMGetOpenPanel(tScreen);	/* made before the keys are queued: they are its */
	queueText("open.txt");
	queueKey(WK_Return, "\r");
	ask_open();
	settle();
	CHECK_INT(ndocs, 1);
	CHECK(D->path && strcmp(D->path, path) == 0);
	CHECK_TEXT("opened\n");
	closeAll();
	unlink(path);
}

/* the item of a menu titled title (as the catalog has it): NULL, none */
static WMMenuItem *itemTitled(WMMenu *m, const char *title)
{
	int i;

	for (i = 0; i < WMGetMenuItemCount(m); i++) {
		WMMenuItem *item = WMGetMenuItemAt(m, i);

		if (!WMMenuItemIsSeparator(item) && strcmp(WMGetMenuItemTitle(item), _(title)) == 0)
			return item;
	}
	return NULL;
}

static void choose(WMMenuItem *item)
{
	WMGetMenuItemAction(item)(item, WMGetMenuItemData(item));
	settle();
}

/* the menus of the bar fit a screen: what is reached for less in
 * submenus (Edit > Selection, View > Theme), the options checked there */
static void testMenuGroups(void)
{
	WMMenuBar *bar = menus_bar();
	WMMenu *edit = WMGetMenuBarMenuAt(bar, MENU_EDIT), *view = WMGetMenuBarMenuAt(bar, MENU_VIEW);
	WMMenuItem *sel, *theme, *light;
	int m;

	fresh();
	for (m = 0; m < WMGetMenuBarMenuCount(bar); m++)
		CHECK(WMGetMenuItemCount(WMGetMenuBarMenuAt(bar, m)) <= 24);
	CHECK(itemTitled(edit, "Undo") != NULL);
	CHECK(itemTitled(edit, "Expand Selection") == NULL);
	sel = itemTitled(edit, "Selection");
	CHECK(sel && WMGetMenuItemSubmenu(sel));
	if (sel && WMGetMenuItemSubmenu(sel))
		CHECK(itemTitled(WMGetMenuItemSubmenu(sel), "Expand Selection") != NULL);
	theme = itemTitled(view, "Theme");
	CHECK(theme && WMGetMenuItemSubmenu(theme));
	if (theme == NULL || WMGetMenuItemSubmenu(theme) == NULL)
		return;
	light = itemTitled(WMGetMenuItemSubmenu(theme), "Light Theme");
	CHECK(light != NULL);
	if (light == NULL)
		return;
	choose(light);
	CHECK_INT(settings_theme(), THEME_LIGHT);
	app_action(A_THEMESYS);
	settle();
	CHECK_INT(settings_theme(), THEME_SYSTEM);
}

/* a key at the window, as the display gives it: its key hook sees it first */
static void winKey(unsigned keysym, const char *text, unsigned state)
{
	tKey(win, keysym, text, state);
	settle();
}

/* the zoom: of the window, all of it (the menus open at its zoom); Ctrl
 * and + - 0 with the text focused and with the find bar, the View menu's
 * items, Ctrl and the wheel; kept in the settings */
static void testZoom(void)
{
	WMMenu *view = WMGetMenuBarMenuAt(menus_bar(), MENU_VIEW);
	int px;

	fresh();
	app_zoom(0);
	settle();
	px = WMFontPixelSize(EVFont(editor));
	CHECK(WMGetWindowZoom(win) == 1.0);
	winKey('=', "=", ControlMask);
	CHECK(WMGetWindowZoom(win) > 1.0);
	CHECK(settings_zoom() > 100);
	CHECK_INT(WMFontPixelSize(EVFont(editor)), px);	/* the font as it was: zoomed with the rest */
	findbar_show(False);
	settle();
	winKey('-', "-", ControlMask);
	winKey('-', "-", ControlMask);
	CHECK(WMGetWindowZoom(win) < 1.0);
	CHECK(findbar_shown());
	findbar_hide();
	settle();
	CHECK(itemTitled(view, "Zoom In") != NULL);
	if (itemTitled(view, "Zoom In") == NULL)
		return;
	choose(itemTitled(view, "Zoom In"));
	CHECK(WMGetWindowZoom(win) == 1.0);
	tSend(editor, ButtonPress, 60, 40, Button4, ControlMask);	/* Ctrl and the wheel, up */
	settle();
	CHECK(WMGetWindowZoom(win) > 1.0);
	winKey('0', "0", ControlMask);
	CHECK(WMGetWindowZoom(win) == 1.0);
	CHECK_INT(settings_zoom(), 100);
}

/* the wheel and the scroller move the view, not the cursor: the view
 * stays where they put it */
static void testScroll(void)
{
	pos_t top;
	int i;

	fresh();
	for (i = 0; i < 300; i++)
		text_paste_raw("a line of text\n", 15);
	key(WK_Home, NULL, ControlMask);	/* the cursor and the view at the start */
	CHECK_INT((int)D->top, 0);
	for (i = 0; i < 4; i++) {	/* the wheel, down, over the text */
		tSend(editor, ButtonPress, 60, 40, Button5, 0);
		tSend(editor, ButtonRelease, 60, 40, Button5, 0);
		settle();
	}
	top = D->top;
	CHECK(top > 0);
	CHECK_INT((int)D->cur, 0);	/* the cursor where it was, out of the view */
	app_update_now();
	settle();
	CHECK_INT((int)D->top, (int)top);	/* not brought back to the cursor */
	key(WK_Down, NULL, 0);	/* a key moves the cursor: the view follows it */
	CHECK(D->top < top);
}

/* the status bar: LF switched to CRLF by a click; the indentation's menu
 * over its button, its foot there, at any zoom of the window */
static void testStatusBar(void)
{
	WMWidget *nl = statusbar_widget(SB_NEWLINES), *ind = statusbar_widget(SB_INDENT);
	WMMenu *m = statusbar_indent_menu();
	double zooms[2] = { 1.0, 1.5 };	/* where it fits over the button */
	int i;

	fresh();
	CHECK(!B->crlf);
	tClick(nl, 4, 4);
	settle();
	CHECK(B->crlf);
	CHECK(strcmp(WMGetButtonText((WMButton *)nl), "CRLF") == 0);
	for (i = 0; i < 2; i++) {
		WMPoint at;

		WMSetWindowZoom(win, zooms[i]);
		settle();
		tClick(ind, 4, 4);
		settle();
		CHECK(WMIsMenuVisible(m));
		at = WMGetViewScreenPosition(WMWidgetView(ind));
		CHECK_INT(WMGetViewScreenPosition(WMGetMenuView(m)).y + (int)(WMGetMenuSize(m).height * zooms[i] + 0.5),
			  at.y);
		WMCloseMenu(m);
		settle();
	}
	app_zoom(0);
	settle();
}

/* --- the Explorer at the side ------------------------------------------ */

static void writeFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static int exists(const char *path)
{
	return access(path, F_OK) == 0;
}

static const char *rowName(int r)
{
	WMListItem *item = WMGetListItem(sidebar_list(), r);

	return item ? item->text : "";
}

/* the middle of row r of the side bar's list, as a click has it */
static int rowY(int r)
{
	int h = WMGetListItemHeight(sidebar_list());

	return (r - WMGetListPosition(sidebar_list())) * h + h / 2;
}

/* the menu of row r opened by the right button, with state held (Shift) */
static void rowMenuOpen(int r, unsigned state)
{
	tMotion(sidebar_list(), 40, rowY(r), state);
	tSend(sidebar_list(), ButtonPress, 40, rowY(r), Button3, state);
	settle();
}

/* the menu of row r (the right button, state held), item title chosen */
static void rowMenuWith(int r, const char *title, unsigned state)
{
	WMMenuItem *item;

	rowMenuOpen(r, state);
	CHECK(WMIsMenuVisible(sidebar_menu()));
	item = itemTitled(sidebar_menu(), title);
	CHECK(item != NULL);
	if (item)
		choose(item);
	WMCloseMenu(sidebar_menu());
	settle();
}

static void rowMenu(int r, const char *title)
{
	rowMenuWith(r, title, 0);
}

/* the input panel the side bar opened: text in it, OK */
static void answer(const char *textIn)
{
	WMInputPanel *panel = sidebar_input();

	CHECK(panel != NULL);
	if (panel == NULL)
		return;
	WMSetTextFieldText(panel->text, textIn);
	tClick(panel->defBtn, 4, 4);
	settle();
}

static void testExplorer(void)
{
	char proj[96], path[256], src[128];
	WMView *list, *ev;
	int r;

	closeAll();
	snprintf(proj, sizeof proj, "%s/proj", dir);
	snprintf(src, sizeof src, "%s/src", proj);
	mkdir(proj, 0700);
	mkdir(src, 0700);
	snprintf(path, sizeof path, "%s/main.c", src);
	writeFile(path, "int main(void) { return 0; }\n");
	snprintf(path, sizeof path, "%s/util.h", src);
	writeFile(path, "");
	snprintf(path, sizeof path, "%s/README.md", proj);
	writeFile(path, "# proj\n");
	snprintf(path, sizeof path, "%s/Makefile", proj);
	writeFile(path, "all:\n");
	snprintf(path, sizeof path, "%s/photo.png", proj);
	writeFile(path, "");
	snprintf(path, sizeof path, "%s/.hidden", proj);
	writeFile(path, "");
	CHECK(project_set(proj));

	/* File > Explorer: shown at the left, focused, the folders first, no hidden names */
	CHECK(!settings_explorer());
	app_action(A_EXPLORER);
	settle();
	CHECK(settings_explorer());
	list = WMWidgetView(sidebar_list());
	ev = EVView(editor);
	CHECK(WMGetViewScreenPosition(list).x < WMGetViewScreenPosition(ev).x);
	CHECK(WMGetFocusedView(win) == list);
	CHECK_INT((int)WMWidgetWidth(sidebar_list()), settings_explorer_width());
	/* the project's row first, its files under it */
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 5);
	CHECK(strcmp(rowName(0), "proj") == 0);
	CHECK(strcmp(rowName(1), "src") == 0);
	CHECK(strcmp(rowName(2), "Makefile") == 0);
	CHECK(strcmp(rowName(3), "photo.png") == 0);
	CHECK(strcmp(rowName(4), "README.md") == 0);
	/* a click on the project's row: its files hidden, again: shown */
	tClick(sidebar_list(), 40, rowY(0));
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 1);
	tClick(sidebar_list(), 40, rowY(0));
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 5);
	/* each with its icon: its language's, its kind's */
	CHECK(strcmp(icons_name("main.c", 0, 0), "langs/c") == 0);
	CHECK(strcmp(icons_name("Makefile", 0, 0), "langs/makefile") == 0);
	CHECK(strcmp(icons_name("photo.PNG", 0, 0), "files/image") == 0);
	CHECK(strcmp(icons_name(".gitignore", 0, 0), "files/git") == 0);
	CHECK(strcmp(icons_name("LICENSE", 0, 0), "files/license") == 0);
	CHECK(strcmp(icons_name("notes", 0, 0), "files/file") == 0);
	CHECK(strcmp(icons_name("src", 1, 1), "files/folder-open") == 0);
	if (access("/proc/self/exe", F_OK) == 0) {	/* how the tree's icons are found, not installed */
		CHECK(icons_pixmap("main.c", 0, 0, 16) != NULL);
		CHECK(icons_pixmap("archive.tar.zst", 0, 0, 16) != NULL);
	}

	/* a click on the folder: opened, its files under it; on a file: opened in the editor */
	tClick(sidebar_list(), 40, rowY(1));
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 7);
	CHECK(strcmp(rowName(2), "main.c") == 0);
	tClick(sidebar_list(), 40, rowY(2));
	settle();
	CHECK(docs && D->path && strcmp(path_last(D->path), "main.c") == 0);
	CHECK(WMGetFocusedView(win) == ev);
	/* Left on the folder, from the tree: closed; Left again: to the project's row */
	WMSetFocusToWidget(sidebar_list());
	WMSelectListItem(sidebar_list(), 1);
	tKey(win, WK_Left, NULL, 0);
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 5);
	tKey(win, WK_Left, NULL, 0);
	settle();
	CHECK_INT(WMGetListSelectedItemRow(sidebar_list()), 0);
	WMSelectListItem(sidebar_list(), 1);
	tKey(win, WK_Right, NULL, 0);
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 7);

	/* the search: what matches under the folder, Escape back to the tree */
	WMSetFocusToWidget(sidebar_search());
	tType(win, "util");
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 1);
	CHECK(strcmp(rowName(0), "util.h") == 0);
	tKey(win, WK_Escape, "\033", 0);
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 7);

	/* New File in src: made, opened; Rename: the document follows it */
	rowMenu(1, "New File...");
	answer("new.c");
	snprintf(path, sizeof path, "%s/new.c", src);
	CHECK(exists(path));
	CHECK(docs && D->path && strcmp(D->path, path) == 0);
	r = sidebar_row_of(path);
	CHECK(r > 0);
	rowMenu(r, "Rename...");
	answer("renamed.c");
	CHECK(!exists(path));
	snprintf(path, sizeof path, "%s/renamed.c", src);
	CHECK(exists(path));
	CHECK(docs && D->path && strcmp(D->path, path) == 0);
	/* the menu: Move to Trash, Delete Permanently in its place only while
	 * Shift is held; Open Terminal Here in both */
	rowMenuOpen(sidebar_row_of(path), 0);
	CHECK(itemTitled(sidebar_menu(), "Move to Trash") != NULL);
	CHECK(itemTitled(sidebar_menu(), "Delete Permanently") == NULL);
	CHECK(itemTitled(sidebar_menu(), "Open Terminal Here") != NULL);
	WMCloseMenu(sidebar_menu());
	settle();
	rowMenuOpen(sidebar_row_of(path), ShiftMask);
	CHECK(itemTitled(sidebar_menu(), "Move to Trash") == NULL);
	CHECK(itemTitled(sidebar_menu(), "Delete Permanently") != NULL);
	CHECK(itemTitled(sidebar_menu(), "Open Terminal Here") != NULL);
	WMCloseMenu(sidebar_menu());
	settle();
	/* open with changes not saved: not deleted; saved: Delete Permanently,
	 * once asked, and its tab closed */
	tType(NULL, "x");
	settle();
	rowMenuWith(sidebar_row_of(path), "Delete Permanently", ShiftMask);
	CHECK(sidebar_alert() == NULL);
	CHECK(exists(path));
	while (nerr)
		error_drop();
	CHECK(doc_save(path));
	app_update_now();
	rowMenuWith(sidebar_row_of(path), "Delete Permanently", ShiftMask);
	CHECK(sidebar_alert() != NULL);
	if (sidebar_alert())
		tClick(sidebar_alert()->defBtn, 4, 4);
	settle();
	CHECK(!exists(path));
	CHECK(sidebar_row_of(path) < 0);
	CHECK(!docs || !D->path || strcmp(D->path, path) != 0);

	/* Ctrl+C on a file, Ctrl+V on a folder: a copy there */
	WMSetFocusToWidget(sidebar_list());
	snprintf(path, sizeof path, "%s/photo.png", proj);
	WMSelectListItem(sidebar_list(), sidebar_row_of(path));
	tKey(win, 'c', "c", ControlMask);
	WMSelectListItem(sidebar_list(), 1);
	tKey(win, 'v', "v", ControlMask);
	settle();
	snprintf(path, sizeof path, "%s/photo.png", src);
	CHECK(exists(path));
	CHECK(sidebar_row_of(path) > 0);

	/* a file dragged to a folder: moved into it, not opened; dragged
	 * below the last row: back in the project's folder */
	snprintf(path, sizeof path, "%s/README.md", proj);
	r = sidebar_row_of(path);
	CHECK(r > 1);
	tDrag(sidebar_list(), 40, rowY(r), 40, rowY(1));
	settle();
	CHECK(!exists(path));
	snprintf(path, sizeof path, "%s/README.md", src);
	CHECK(exists(path));
	CHECK(!docs || !D->path || strcmp(D->path, path) != 0);
	r = sidebar_row_of(path);
	CHECK(r > 1);
	tDrag(sidebar_list(), 40, rowY(r), 40, (int)WMWidgetHeight(sidebar_list()) - 2);
	settle();
	CHECK(!exists(path));
	snprintf(path, sizeof path, "%s/README.md", proj);
	CHECK(exists(path));
	/* resting on a folder closed while dragging: opened, and its folder
	 * can be dropped on */
	{
		char deep[PATH_MAX_ + 2], inner[PATH_MAX_ + 2];
		int y, i;

		snprintf(deep, sizeof deep, "%s/deep", src);
		snprintf(inner, sizeof inner, "%s/inner", deep);
		mkdir(deep, 0700);
		mkdir(inner, 0700);
		sidebar_check();
		settle();
		CHECK(sidebar_row_of(deep) > 0);
		CHECK(sidebar_row_of(inner) < 0);
		snprintf(path, sizeof path, "%s/Makefile", proj);
		r = sidebar_row_of(path);
		tPress(sidebar_list(), 40, rowY(r), Button1);
		for (i = 1, y = rowY(r); i <= 8; i++)
			tMotion(sidebar_list(), 40, y + (rowY(sidebar_row_of(deep)) - y) * i / 8, Button1Mask);
		for (i = 0; i < 10; i++)
			settle();
		CHECK(sidebar_row_of(inner) > 0);
		CHECK(exists(path));
		if (getenv("WMEDIT_DRAG_SNAPSHOT"))
			tSnapshot(tScreen, getenv("WMEDIT_DRAG_SNAPSHOT"));
		tMotion(sidebar_list(), 40, rowY(sidebar_row_of(inner)), Button1Mask);
		tRelease(sidebar_list(), 40, rowY(sidebar_row_of(inner)), Button1);
		settle();
		CHECK(!exists(path));
		snprintf(path, sizeof path, "%s/Makefile", inner);
		CHECK(exists(path));
		CHECK(!docs || !D->path || strcmp(D->path, path) != 0);
		/* as it was, for what follows */
		snprintf(deep, sizeof deep, "%s/Makefile", proj);
		CHECK(rename(path, deep) == 0);
		CHECK(rmdir(inner) == 0);
		snprintf(inner, sizeof inner, "%s/deep", src);
		CHECK(rmdir(inner) == 0);
		sidebar_check();
		settle();
	}

	/* the buttons on the project's row: shown while the pointer is over the
	 * Explorer; Collapse closes the folders, New Folder makes one where the
	 * row chosen is, Refresh shows what another program made */
	tMotion((WMWidget *)editor, 60, 40, 0);
	settle();
	CHECK(!sidebar_tools_shown());
	tMotion((WMWidget *)sidebar_list(), 40, rowY(1), 0);
	settle();
	CHECK(sidebar_tools_shown());
	/* on the project's row, at its right */
	CHECK(WMGetViewScreenPosition(WMWidgetView(sidebar_tool(0))).y >= WMGetViewScreenPosition(list).y);
	CHECK(WMGetViewScreenPosition(WMWidgetView(sidebar_tool(3))).y + (int)WMWidgetHeight(sidebar_tool(3)) <=
	      WMGetViewScreenPosition(list).y + WMGetListItemHeight(sidebar_list()));
	CHECK(WMGetViewScreenPosition(WMWidgetView(sidebar_tool(3))).x + (int)WMWidgetWidth(sidebar_tool(3)) <=
	      WMGetViewScreenPosition(list).x + (int)WMWidgetWidth(sidebar_list()));
	if (getenv("WMEDIT_EXPLORER_SNAPSHOT"))
		tSnapshot(tScreen, getenv("WMEDIT_EXPLORER_SNAPSHOT"));
	/* a narrower column: the buttons at its right still, the name cut before them */
	{
		int was = settings_explorer_width();

		settings_set_explorer_width(170);
		app_set_explorer_side(0);
		settle();
		CHECK(WMWidgetIsMapped(sidebar_tool(0)));
		CHECK(WMGetViewPosition(WMWidgetView(sidebar_tool(3))).x + (int)WMWidgetWidth(sidebar_tool(3)) <=
		      (int)WMWidgetWidth(sidebar_list()));
		/* at the narrowest the column can be: still there, after the chevron */
		settings_set_explorer_width(120);
		app_set_explorer_side(0);
		settle();
		CHECK(WMWidgetIsMapped(sidebar_tool(0)));
		CHECK(WMGetViewPosition(WMWidgetView(sidebar_tool(0))).x >= 6 + 16);
		CHECK(WMGetViewPosition(WMWidgetView(sidebar_tool(3))).x + (int)WMWidgetWidth(sidebar_tool(3)) <=
		      (int)WMWidgetWidth(sidebar_list()));
		if (getenv("WMEDIT_NARROW_SNAPSHOT"))
			tSnapshot(tScreen, getenv("WMEDIT_NARROW_SNAPSHOT"));
		settings_set_explorer_width(was);
		app_set_explorer_side(0);
		settle();
		CHECK(WMWidgetIsMapped(sidebar_tool(0)));
		tMotion((WMWidget *)sidebar_list(), 40, rowY(1), 0);
		settle();
	}
	/* scrolled: the project's row stays at the top, its buttons on it */
	{
		unsigned wh = WMWidgetHeight(win);
		int h = WMGetListItemHeight(sidebar_list());

		WMResizeWidget(win, WMWidgetWidth(win), (unsigned)(WMWidgetHeight(win) -
			       WMWidgetHeight(sidebar_list()) + 3 * h));
		settle();
		WMSetListPosition(sidebar_list(), 2);
		settle();
		CHECK(WMGetListPosition(sidebar_list()) > 0);
		CHECK(WMIsListFirstRowStuck(sidebar_list()));
		CHECK_INT(WMGetListRowAtY(sidebar_list(), h / 2), 0);
		CHECK(WMWidgetIsMapped(sidebar_tool(0)));
		CHECK(WMGetViewPosition(WMWidgetView(sidebar_tool(0))).y < h);
		if (getenv("WMEDIT_STICKY_SNAPSHOT"))
			tSnapshot(tScreen, getenv("WMEDIT_STICKY_SNAPSHOT"));
		WMResizeWidget(win, WMWidgetWidth(win), wh);
		WMSetListPosition(sidebar_list(), 0);
		settle();
		tMotion((WMWidget *)sidebar_list(), 40, rowY(1), 0);
		settle();
	}
	snprintf(path, sizeof path, "%s/main.c", src);
	CHECK(doc_open(path));
	app_update_now();
	settle();
	CHECK(sidebar_row_of(path) > 0);
	tClick(sidebar_tool(3), 11, 11);
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 5);
	CHECK(sidebar_row_of(path) < 0);
	/* a click on the active document's tab: its file shown again */
	{
		WMTabBar *bar = tabs_bar();
		int t = WMGetTabBarSelectedItem(bar), y = (int)WMWidgetHeight(bar) / 2;
		WMRect tr = WMGetTabBarItemRect(bar, t);

		tPress((WMWidget *)bar, tr.pos.x + 12, y, Button1);
		tRelease((WMWidget *)bar, tr.pos.x + 12, y, Button1);
		settle();
		CHECK(sidebar_row_of(path) > 0);
		CHECK_INT(WMGetListSelectedItemRow(sidebar_list()), sidebar_row_of(path));
	}
	/* another tab, its file in a folder open already: chosen; back: the first */
	{
		char other[PATH_MAX_ + 2];
		WMTabBar *bar = tabs_bar();
		int y = (int)WMWidgetHeight(bar) / 2, t, i;
		WMRect tr;

		snprintf(other, sizeof other, "%s/util.h", src);
		CHECK(doc_open(other));
		app_update_now();
		settle();
		CHECK_INT(WMGetListSelectedItemRow(sidebar_list()), sidebar_row_of(other));
		for (t = -1, i = 0; i < WMGetTabBarItemCount(bar); i++)
			if (((struct doc *)WMGetTabBarItemData(bar, i))->path &&
			    strcmp(((struct doc *)WMGetTabBarItemData(bar, i))->path, path) == 0)
				t = i;
		CHECK(t >= 0);
		tr = WMGetTabBarItemRect(bar, t);
		tPress((WMWidget *)bar, tr.pos.x + 12, y, Button1);
		tRelease((WMWidget *)bar, tr.pos.x + 12, y, Button1);
		settle();
		CHECK(D->path && strcmp(D->path, path) == 0);
		CHECK_INT(WMGetListSelectedItemRow(sidebar_list()), sidebar_row_of(path));
	}
	tClick(sidebar_tool(3), 11, 11);
	settle();
	CHECK_INT(WMGetListNumberOfRows(sidebar_list()), 5);
	WMSelectListItem(sidebar_list(), 1);
	tClick(sidebar_tool(1), 11, 11);
	settle();
	answer("made");
	snprintf(path, sizeof path, "%s/made", src);
	CHECK(exists(path));
	rmdir(path);
	snprintf(path, sizeof path, "%s/fresh.txt", proj);
	writeFile(path, "");
	tClick(sidebar_tool(2), 11, 11);
	settle();
	CHECK(sidebar_row_of(path) > 0);
	unlink(path);
	tClick(sidebar_tool(2), 11, 11);
	settle();
	tMotion((WMWidget *)editor, 60, 40, 0);
	settle();
	CHECK(!sidebar_tools_shown());

	/* at the right: the editor at the left of it; the width kept as the window grows */
	rowMenu(0, "Explorer at the Right");
	CHECK_INT(settings_explorer_side(), 1);
	CHECK(WMGetViewScreenPosition(list).x > WMGetViewScreenPosition(ev).x);
	WMResizeWidget(win, WMWidgetWidth(win) + 100, WMWidgetHeight(win));
	settle();
	CHECK_INT((int)WMWidgetWidth(sidebar_list()), settings_explorer_width());
	app_set_explorer_side(0);
	settle();
	CHECK(WMGetViewScreenPosition(list).x < WMGetViewScreenPosition(ev).x);

	/* File > Explorer again: hidden, the editor the whole width */
	app_action(A_EXPLORER);
	settle();
	CHECK(!settings_explorer());
	CHECK(!WMWidgetIsMapped(sidebar_list()) || WMGetViewSize(list).width == 0 ||
	      WMGetViewScreenPosition(ev).x == WMGetViewScreenPosition(WMWidgetView(win)).x);
	CHECK(WMGetFocusedView(win) == ev);
	closeAll();
}

static unsigned long rgbOfColor(WMColor *c)
{
	return (unsigned long)(WMRedComponentOfColor(c) >> 8) << 16 |
	       (unsigned long)(WMGreenComponentOfColor(c) >> 8) << 8 | (WMBlueComponentOfColor(c) >> 8);
}

/* the theme on the whole window: the widgets' palette and the menus' colours, not the text alone */
static void testTheme(void)
{
	WMColor *c;
	unsigned long systemBase = rgbOfColor(WMBaseColor(scr));

	app_action(A_THEMEDARK);
	settle();
	CHECK_INT((int)rgbOfColor(WMBaseColor(scr)), (int)palette_dark[PAL_BG]);
	CHECK_INT((int)rgbOfColor(WMTextColor(scr)), (int)palette_dark[PAL_FG]);
	c = WMCreateDefaultsColor(scr, "MenuTextColor", WMBlackColor(scr));
	CHECK_INT((int)rgbOfColor(c), (int)palette_dark[PAL_FG]);
	WMReleaseColor(c);
	c = WMCreateDefaultsTextureColor(scr, "MenuTextBack", WMWhiteColor(scr));
	CHECK(!colour_light(rgbOfColor(c)));	/* a dark menu */
	WMReleaseColor(c);
	app_action(A_THEMELIGHT);
	settle();
	CHECK_INT((int)rgbOfColor(WMBaseColor(scr)), (int)palette_light[PAL_BG]);
	c = WMCreateDefaultsTextureColor(scr, "MenuTextBack", WMBlackColor(scr));
	CHECK(colour_light(rgbOfColor(c)));
	WMReleaseColor(c);
	app_action(A_THEMESYS);
	settle();
	CHECK_INT((int)rgbOfColor(WMBaseColor(scr)), (int)systemBase);
}

/* File > Preferences: a panel of the window at its zoom, its controls
 * setting the settings at once, the settings changed elsewhere shown */
static void testPrefs(void)
{
	WMButton *wrap;
	int was = settings_option(OPT_WRAP);

	app_action(A_PREFS);
	settle();
	CHECK(prefs_window() != NULL);
	CHECK(WMWidgetIsMapped(prefs_window()));
	CHECK(WMGetWindowZoom(prefs_window()) == WMGetWindowZoom(win));
	/* the theme: the popup chooses it, the window takes it */
	CHECK_INT(WMGetPopUpButtonSelectedItem(prefs_theme()), settings_theme());
	WMSetPopUpButtonSelectedItem(prefs_theme(), THEME_LIGHT);
	WMSelectPopUpButtonNextItem(prefs_theme());	/* Dark, its action called */
	settle();
	CHECK_INT(settings_theme(), THEME_DARK);
	CHECK_INT((int)rgbOfColor(WMBaseColor(scr)), (int)palette_dark[PAL_BG]);
	/* a switch: the option of a new document */
	wrap = prefs_option(OPT_WRAP);
	CHECK(wrap != NULL);
	WMPerformButtonClick(wrap);
	settle();
	CHECK_INT(settings_option(OPT_WRAP), !was);
	/* closed (Escape), the option turned back by the menu: shown again as it is */
	tKey(prefs_window(), WK_Escape, "\033", 0);
	settle();
	CHECK(!WMWidgetIsMapped(prefs_window()));
	settings_set_option(OPT_WRAP, was);
	app_action(A_PREFS);
	settle();
	CHECK_INT(WMGetButtonSelected(wrap), was);
	tKey(prefs_window(), WK_Escape, "\033", 0);
	app_action(A_THEMESYS);
	settle();
}

/* the panels of dialogs.c: each asked, answered, its work done */
static void testDialogs(void)
{
	char a[256], b[256];
	WMInputPanel *in;
	WMAlertPanel *al;
	WMList *list;
	struct doc *first;
	int enc;

	closeAll();
	snprintf(a, sizeof a, "%s/dlg-a.txt", dir);
	snprintf(b, sizeof b, "%s/dlg-b.txt", dir);
	writeFile(a, "aaa\nbbb\nccc\n");
	writeFile(b, "x\n");
	/* the errors the tests before left said: answered */
	while ((al = dialogs_alert()) != NULL) {
		tClick(al->defBtn, 4, 4);
		settle();
	}
	CHECK_INT(nerr, 0);

	/* Go to Line: line 3, column 2 */
	CHECK(doc_open(a));
	app_update_now();
	app_action(A_GOTO);
	settle();
	in = dialogs_input();
	CHECK(in != NULL);
	if (in) {
		WMSetTextFieldText(in->text, "3:2");
		tClick(in->defBtn, 4, 4);
		settle();
	}
	CHECK(dialogs_input() == NULL);
	CHECK_INT((int)D->cur, 9);
	/* not a number: said in an alert, OK closes it */
	app_action(A_GOTO);
	settle();
	if ((in = dialogs_input()) != NULL) {
		WMSetTextFieldText(in->text, "here");
		tClick(in->defBtn, 4, 4);
		settle();
	}
	al = dialogs_alert();
	CHECK(al != NULL);
	if (al) {
		tClick(al->defBtn, 4, 4);
		settle();
	}
	CHECK(dialogs_alert() == NULL);
	CHECK_INT(nerr, 0);

	/* Filter Through Command: the selection (all of it) through tr */
	app_action(A_SELALL);
	app_action(A_FILTER);
	settle();
	if ((in = dialogs_input()) != NULL) {
		WMSetTextFieldText(in->text, "tr a-z A-Z");
		tClick(in->defBtn, 4, 4);
		settle();
	}
	CHECK_TEXT("AAA\nBBB\nCCC\n");
	/* cancelled: nothing done */
	app_action(A_FILTER);
	settle();
	if ((in = dialogs_input()) != NULL) {
		WMSetTextFieldText(in->text, "tr A-Z a-z");
		tClick(in->altBtn, 4, 4);
		settle();
	}
	CHECK_TEXT("AAA\nBBB\nCCC\n");

	/* File Changed: Reload reads it again (a document not changed) */
	doc_close();
	CHECK(doc_open(a));
	app_update_now();
	writeFile(a, "new\n");
	CHECK_INT(doc_disk_changed(), DISK_CHANGED);	/* as the check of the files asks it: once */
	ask_reload();
	settle();
	CHECK(dialogs_alert() == NULL);	/* a bar over the text, not a panel */
	CHECK(reloadbar_reload() != NULL);
	if (reloadbar_reload()) {
		tClick(reloadbar_reload(), 4, 4);
		settle();
	}
	CHECK(reloadbar_reload() == NULL);
	CHECK_TEXT("new\n");
	/* Keep: the bar closes, the text as it was */
	writeFile(a, "newer\n");
	CHECK_INT(doc_disk_changed(), DISK_CHANGED);	/* as the check of the files asks it: once */
	ask_reload();
	settle();
	CHECK(reloadbar_keep() != NULL);
	if (reloadbar_keep()) {
		tClick(reloadbar_keep(), 4, 4);
		settle();
	}
	CHECK(reloadbar_keep() == NULL);
	CHECK_TEXT("new\n");
	/* two changed: each asked on its own, the bar with the tab shown */
	writeFile(b, "y\n");
	CHECK(doc_open(b));
	app_update_now();
	writeFile(a, "third\n");
	writeFile(b, "z\n");
	CHECK_INT(doc_disk_changed(), DISK_CHANGED);	/* b, the active one */
	ask_reload();
	app_update_now();
	CHECK(reloadbar_reload() != NULL);
	first = doc_nth(1);	/* a */
	doc_activate(first);
	app_update_now();
	CHECK(reloadbar_reload() == NULL);	/* a: not asked yet */
	CHECK_INT(doc_disk_changed(), DISK_CHANGED);
	ask_reload();
	app_update_now();
	if (reloadbar_reload()) {
		tClick(reloadbar_reload(), 4, 4);
		settle();
	}
	CHECK_TEXT("third\n");
	CHECK(reloadbar_reload() == NULL);
	doc_activate(doc_nth(1));	/* b again: still asked */
	app_update_now();
	CHECK(reloadbar_keep() != NULL);
	if (reloadbar_keep()) {
		tClick(reloadbar_keep(), 4, 4);
		settle();
	}
	CHECK(reloadbar_keep() == NULL);
	CHECK_TEXT("y\n");

	/* Encoding, as the console has it: a new document, the list of
	 * Convert at once; Find: narrows it, Return converts */
	doc_new();
	app_update_now();
	app_action(A_ENCODING);
	settle();
	list = dialogs_choice();
	CHECK(list != NULL);
	CHECK(dialogs_encoding_find() != NULL);
	if (list && dialogs_encoding_find()) {
		CHECK(WMGetListNumberOfRows(list) > 10);
		CHECK_INT(WMGetListSelectedItemRow(list), 0);	/* UTF-8, the current one */
		WMSetFocusToWidget(dialogs_encoding_find());
		tType((WMWidget *)dialogs_encoding_find(), "8859-15");
		settle();
		CHECK(WMGetListNumberOfRows(list) >= 1);
		tKey((WMWidget *)dialogs_encoding_find(), WK_Return, "\r", 0);
		settle();
		enc = B->enc;
		CHECK(enc != ENC_UTF8);
		CHECK(strstr(enc_name(enc), "8859-15") != NULL);
	}
	CHECK(dialogs_choice() == NULL);
	/* a file: a menu over the status bar, Reopen with and Convert to */
	doc_close();
	CHECK(doc_open(a));
	app_update_now();
	app_action(A_ENCODING);
	settle();
	CHECK(dialogs_encoding_menu() != NULL && WMIsMenuVisible(dialogs_encoding_menu()));
	if (dialogs_encoding_menu()) {
		CHECK(WMGetMenuItemEnabled(WMGetMenuItemAt(dialogs_encoding_menu(), 0)));
		WMCloseMenu(dialogs_encoding_menu());
	}
	settle();
	CHECK(dialogs_choice() == NULL);

	/* Go to File: docked over the editor as Open File in Project, the
	 * next document chosen, the one after the active; typed, what matches */
	closeAll();
	CHECK(doc_open(a));
	CHECK(doc_open(b));
	app_update_now();
	first = D;
	app_action(A_GOTOFILE);
	settle();
	CHECK(dialogs_choice() == NULL);
	CHECK(finder_shown());
	CHECK(WMGetViewParent(WMWidgetView(finder_frame())) == WMWidgetView(win));
	CHECK(WMGetFocusedView(win) == WMWidgetView(finder_query_field()));
	CHECK_INT(WMGetListNumberOfRows(finder_list()), 2);
	CHECK(strcmp(WMGetLabelText(finder_count_label()), "2 of 2 files") == 0);
	CHECK_INT(WMGetListSelectedItemRow(finder_list()), 1);
	tKey(win, WK_Return, "\r", 0);
	settle();
	CHECK(!finder_shown());
	CHECK(D != first);
	CHECK(WMGetFocusedView(win) == EVView(editor));
	app_action(A_GOTOFILE);
	settle();
	tType(win, path_last(first->path));
	settle();
	CHECK_INT(WMGetListNumberOfRows(finder_list()), 1);
	CHECK(strcmp(WMGetLabelText(finder_count_label()), "1 of 2 files") == 0);
	tKey(win, WK_Return, "\r", 0);
	settle();
	CHECK(D == first);
	closeAll();
}

/* the tabs: one for each document, the first opened first, the active
 * one selected; two of one name told apart by their folder; a click shows
 * a document, the close button closes it (asked when it has changes); no
 * document, no tabs */
static void testTabs(void)
{
	char a[96], b[96], sub[96], c[128];
	WMTabBar *bar = tabs_bar();
	WMRect r;
	int y;

	closeAll();
	snprintf(a, sizeof a, "%s/tab-a.c", dir);
	snprintf(b, sizeof b, "%s/tab-b.md", dir);
	snprintf(sub, sizeof sub, "%s/tabsub", dir);
	mkdir(sub, 0700);
	snprintf(c, sizeof c, "%s/tab-a.c", sub);
	writeFile(a, "int a;\n");
	writeFile(b, "# b\n");
	writeFile(c, "int c;\n");
	CHECK(doc_open(a));
	CHECK(doc_open(b));
	CHECK(doc_open(c));
	app_update_now();
	settle();
	CHECK(WMWidgetIsMapped(bar));
	CHECK_INT(WMGetTabBarItemCount(bar), 3);
	CHECK(strcmp(WMGetTabBarItemTitle(bar, 0), "tab-a.c") == 0);
	CHECK(strcmp(WMGetTabBarItemTitle(bar, 1), "tab-b.md") == 0);
	CHECK_INT(WMGetTabBarSelectedItem(bar), 2);
	CHECK(WMGetTabBarItemDetail(bar, 0) != NULL);
	CHECK(WMGetTabBarItemDetail(bar, 1) == NULL);
	CHECK(WMGetTabBarItemDetail(bar, 2) && strstr(WMGetTabBarItemDetail(bar, 2), "tabsub"));
	/* the whole path: the tab's tip; in the home, from ~ */
	CHECK(WMGetTabBarItemToolTip(bar, 1) && strcmp(WMGetTabBarItemToolTip(bar, 1), b) == 0);
	{
		char *home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
		char want[128];

		setenv("HOME", dir, 1);
		app_update_now();
		snprintf(want, sizeof want, "~/%s", path_last(b));
		CHECK(WMGetTabBarItemToolTip(bar, 1) && strcmp(WMGetTabBarItemToolTip(bar, 1), want) == 0);
		if (home) {
			setenv("HOME", home, 1);
			free(home);
		} else {
			unsetenv("HOME");
		}
		app_update_now();
	}
	/* over the text, under the menu bar, beside the Explorer */
	CHECK(WMGetViewScreenPosition(WMWidgetView(bar)).y + (int)WMWidgetHeight(bar) <=
	      WMGetViewScreenPosition(EVView(editor)).y);
	if (getenv("WMEDIT_TABS_SNAPSHOT"))
		tSnapshot(tScreen, getenv("WMEDIT_TABS_SNAPSHOT"));
	/* a click on the first: shown, its tab selected, the order kept */
	y = (int)WMWidgetHeight(bar) / 2;
	r = WMGetTabBarItemRect(bar, 0);
	tPress((WMWidget *)bar, r.pos.x + 12, y, Button1);
	tRelease((WMWidget *)bar, r.pos.x + 12, y, Button1);
	settle();
	CHECK(D->path && strcmp(D->path, a) == 0);
	CHECK_INT(WMGetTabBarSelectedItem(bar), 0);
	CHECK(strcmp(WMGetTabBarItemTitle(bar, 1), "tab-b.md") == 0);
	/* changed: a dot; its close button asks, Cancel keeps it */
	tType(NULL, "x");
	settle();
	CHECK(WMGetTabBarItemModified(bar, 0));
	r = WMGetTabBarItemRect(bar, 0);
	tPress((WMWidget *)bar, r.pos.x + (int)r.size.width - 16, y, Button1);
	tRelease((WMWidget *)bar, r.pos.x + (int)r.size.width - 16, y, Button1);
	settle();
	key(WK_Escape, NULL, 0);
	settle();
	CHECK_INT(ndocs, 3);
	/* the middle button on the second: closed (no changes), its tab out */
	r = WMGetTabBarItemRect(bar, 1);
	tPress((WMWidget *)bar, r.pos.x + 12, y, Button2);
	tRelease((WMWidget *)bar, r.pos.x + 12, y, Button2);
	settle();
	CHECK_INT(ndocs, 2);
	CHECK_INT(WMGetTabBarItemCount(bar), 2);
	CHECK(WMGetTabBarItemDetail(bar, 0) != NULL);
	/* the right button on a tab: its menu; Copy Path, the last tab's
	 * Close to the Right off */
	r = WMGetTabBarItemRect(bar, 1);
	tPress((WMWidget *)bar, r.pos.x + 12, y, Button3);
	tRelease((WMWidget *)bar, r.pos.x + 12, y, Button3);
	settle();
	CHECK(tabs_menu() && WMIsMenuVisible(tabs_menu()));
	if (tabs_menu()) {
		WMMenuItem *item = itemTitled(tabs_menu(), "Close to the Right");

		CHECK(item && !WMGetMenuItemEnabled(item));
		item = itemTitled(tabs_menu(), "Copy Path");
		CHECK(item && WMGetMenuItemEnabled(item));
		if (item)
			choose(item);
		CHECK(clip && strcmp(clip, c) == 0);
		WMCloseMenu(tabs_menu());
		settle();
		/* Close Saved on the first (changed): the other one closed, it stays */
		r = WMGetTabBarItemRect(bar, 0);
		tPress((WMWidget *)bar, r.pos.x + 12, y, Button3);
		tRelease((WMWidget *)bar, r.pos.x + 12, y, Button3);
		settle();
		item = itemTitled(tabs_menu(), "Close Saved");
		CHECK(item && WMGetMenuItemEnabled(item));
		if (item)
			choose(item);
		WMCloseMenu(tabs_menu());
		settle();
		CHECK_INT(ndocs, 1);
		CHECK(D->path && strcmp(D->path, a) == 0);
	}
	closeAll();
	settle();
	CHECK_INT(WMGetTabBarItemCount(bar), 0);
	CHECK(!WMWidgetIsMapped(bar));
	unlink(a);
	unlink(b);
	unlink(c);
	rmdir(sub);
}

/* Open File in Project: docked at the top of the window, over the editor
 * (not a window), the count shown beside the query, a click opening */
static void testQuickOpen(void)
{
	char proj[96], path[256];
	WMView *frame;
	WMPoint at, wat;
	int i;

	closeAll();
	snprintf(proj, sizeof proj, "%s/quick", dir);
	mkdir(proj, 0700);
	for (i = 0; i < 3; i++) {
		snprintf(path, sizeof path, "%s/file%d.c", proj, i);
		writeFile(path, "x\n");
	}
	snprintf(path, sizeof path, "%s/other.txt", proj);
	writeFile(path, "y\n");
	CHECK(project_set(proj));
	app_action(A_FINDFILE);
	settle();
	CHECK(finder_shown());
	frame = WMWidgetView(finder_frame());
	CHECK(WMGetViewParent(frame) == WMWidgetView(win));	/* in the window, not one of its own */
	at = WMGetViewScreenPosition(frame);
	wat = WMGetViewScreenPosition(WMWidgetView(win));
	CHECK(at.y >= wat.y + (int)WMWidgetHeight(menus_bar()));	/* under the menu bar */
	CHECK(WMGetViewSize(frame).width <= WMWidgetWidth(win));
	CHECK(WMGetFocusedView(win) == WMWidgetView(finder_query_field()));
	CHECK_INT(WMGetListNumberOfRows(finder_list()), 4);
	CHECK(strcmp(WMGetLabelText(finder_count_label()), "4 of 4 files") == 0);
	/* the count beside the query, wide enough for what it says, inside the frame */
	CHECK((int)WMWidgetWidth(finder_count_label()) >=
	      WMWidthOfString(WMDefaultSystemFont(scr), "4 of 4 files", 12));
	CHECK(WMGetViewPosition(WMWidgetView(finder_count_label())).x + (int)WMWidgetWidth(finder_count_label()) <=
	      (int)WMGetViewSize(frame).width);
	/* a narrower window: it follows */
	WMResizeWidget(win, 500, WMWidgetHeight(win));
	settle();
	CHECK(WMGetViewSize(WMWidgetView(finder_frame())).width <= WMWidgetWidth(win));
	/* typed: what matches; Enter opens it, closed */
	tType(win, "other");
	settle();
	CHECK_INT(WMGetListNumberOfRows(finder_list()), 1);
	CHECK(strcmp(WMGetLabelText(finder_count_label()), "1 of 4 files") == 0);
	tKey(win, WK_Return, "\r", 0);
	settle();
	CHECK(!finder_shown());
	CHECK(docs && D->path && strcmp(path_last(D->path), "other.txt") == 0);
	CHECK(WMGetFocusedView(win) == EVView(editor));
	/* the focus left it (a click in the text): closed */
	app_action(A_FINDFILE);
	settle();
	CHECK(finder_shown());
	WMSetFocusToView(EVView(editor));
	settle();
	CHECK(!finder_shown());
	WMResizeWidget(win, 800, WMWidgetHeight(win));
	closeAll();
}

/* a repository made by hand, as git writes one (no git run): its index
 * with one file, the object of what it keeps, loose (zlib with stored
 * blocks) */
static void putBE32(FILE *f, unsigned long v)
{
	fputc((int)(v >> 24 & 0xff), f);
	fputc((int)(v >> 16 & 0xff), f);
	fputc((int)(v >> 8 & 0xff), f);
	fputc((int)(v & 0xff), f);
}

static void makeRepo(const char *top, const char *name, const char *kept)
{
	unsigned char hash[20];
	char path[512], head[64], body[4096];
	unsigned long a = 1, b = 0;
	size_t n, i, k;
	FILE *f;

	memset(hash, 0x5a, sizeof hash);	/* any name: the index says which */
	snprintf(path, sizeof path, "%s/.git", top);
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%s/.git/objects", top);
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%s/.git/objects/5a", top);
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%s/.git/objects/5a/", top);
	for (i = 1; i < 20; i++)
		strcat(path, "5a");
	k = (size_t)snprintf(head, sizeof head, "blob %zu", strlen(kept)) + 1;
	n = k + strlen(kept);
	memcpy(body, head, k);
	memcpy(body + k, kept, strlen(kept));
	for (i = 0; i < n; i++) {	/* adler32 */
		a = (a + (unsigned char)body[i]) % 65521;
		b = (b + a) % 65521;
	}
	f = fopen(path, "wb");
	fputc(0x78, f);
	fputc(0x01, f);
	fputc(1, f);	/* the last block, stored */
	fputc((int)(n & 0xff), f);
	fputc((int)(n >> 8), f);
	fputc((int)(~n & 0xff), f);
	fputc((int)(~n >> 8 & 0xff), f);
	fwrite(body, 1, n, f);
	putBE32(f, b << 16 | a);
	fclose(f);
	snprintf(path, sizeof path, "%s/.git/index", top);
	f = fopen(path, "wb");
	fwrite("DIRC", 1, 4, f);
	putBE32(f, 2);
	putBE32(f, 1);
	for (i = 0; i < 6; i++)	/* the times, dev, ino: none like the file's */
		putBE32(f, 0);
	putBE32(f, 0100644);
	putBE32(f, 0);
	putBE32(f, 0);
	putBE32(f, (unsigned long)strlen(kept));
	fwrite(hash, 1, 20, f);
	fputc(0, f);
	fputc((int)strlen(name), f);
	fwrite(name, 1, strlen(name), f);
	for (i = 62 + strlen(name); i < ((62 + strlen(name) + 8) & ~(size_t)7); i++)
		fputc(0, f);
	memset(hash, 0, sizeof hash);	/* its own hash: not checked */
	fwrite(hash, 1, 20, f);
	fclose(f);
}

static void removeTree(const char *path)
{
	char cmd[600];

	snprintf(cmd, sizeof cmd, "rm -rf '%s'", path);
	if (system(cmd) != 0)
		fprintf(stderr, "not removed: %s\n", path);
}

/* Open Changes: what the index keeps at the left, the file now at the
 * right, the rows of each beside the other; Esc: the text again */
static void testDiff(void)
{
	char top[300], path[400];
	int i, changed = 0;

	closeAll();
	snprintf(top, sizeof top, "%s/repo", dir);
	mkdir(top, 0755);
	makeRepo(top, "f.c", "int a;\nint b;\nint c;\nint d;\n");
	snprintf(path, sizeof path, "%s/f.c", top);
	writeFile(path, "int a;\nint B;\nint c;\nint d;\nint e;\n");
	snprintf(top + strlen(top), sizeof top - strlen(top), "/");
	CHECK(vcs_open(top));
	CHECK_INT(vcs_status("f.c", 0), VCS_MODIFIED);
	{
		size_t n;
		unsigned char *kept = vcs_blob("f.c", &n);

		CHECK(kept && n == 28 && memcmp(kept, "int a;\nint b;\nint c;\nint d;\n", n) == 0);
		free(kept);
	}
	{	/* the rows: b beside B, e beside a gap */
		struct diff d;
		const char *a = "int a;\nint b;\nint c;\nint d;\n", *b = "int a;\nint B;\nint c;\nint d;\nint e;\n";

		CHECK(diff_make(&d, a, strlen(a), b, strlen(b)));
		CHECK_INT(d.nrows, 5);
		for (i = 0; i < d.nrows; i++)
			changed += d.row[i].changed;
		CHECK_INT(changed, 2);
		CHECK(d.row[1].changed && d.row[1].a == 1 && d.row[1].b == 1);
		CHECK(d.row[4].changed && d.row[4].a == -1 && d.row[4].b == 4);
		CHECK_INT(d.nchanges, 2);
		diff_free(&d);
	}
	WMResizeWidget(win, 780, WMWidgetHeight(win));	/* all of it in the snapshot */
	settle();
	CHECK(diffview_show(path));
	settle();
	CHECK(diffview_shown());
	CHECK(!WMWidgetIsMapped(editor));
	{	/* the divider dragged: the left side wider; the close button closes */
		WMView *v = diffview_view();
		WMPoint at = WMGetViewScreenPosition(v), w = WMGetViewScreenPosition(WMWidgetView(win));
		int d = diffview_divider(), y = (int)WMGetViewSize(v).height / 2;

		CHECK(d > 0);
		at.x -= w.x;	/* from the window's corner */
		at.y -= w.y;
		tDrag(win, at.x + d, at.y + y, at.x + d + 120, at.y + y);
		settle();
		CHECK(diffview_divider() > d + 100);
	}
	if (getenv("WMEDIT_DIFF_SNAPSHOT"))
		tSnapshot(tScreen, getenv("WMEDIT_DIFF_SNAPSHOT"));
	{	/* the file written again: the comparison follows it */
		int adds, dels, k;

		diffview_counts(&adds, &dels);
		CHECK_INT(adds, 2);
		CHECK_INT(dels, 1);
		writeFile(path, "int a;\nint B;\nint c;\nint d;\nint e;\nint f;\n");
		for (k = 0; k < 50 && (diffview_counts(&adds, &dels), adds != 3); k++)
			settle();
		CHECK_INT(adds, 3);
		CHECK_INT(dels, 1);
		/* the index written (as git add does: another file renamed onto it): what it keeps now */
		snprintf(top, sizeof top, "%s/repo", dir);
		makeRepo(top, "f.c", "int a;\nint B;\nint c;\nint d;\nint e;\nint f;\n");
		snprintf(top + strlen(top), sizeof top - strlen(top), "/");
		for (k = 0; k < 50 && (diffview_counts(&adds, &dels), adds != 0); k++)
			settle();
		CHECK_INT(adds, 0);
		CHECK_INT(dels, 0);
		CHECK(diffview_shown());
	}
	key(WK_Escape, "\x1b", 0);
	CHECK(!diffview_shown());
	CHECK(WMWidgetIsMapped(editor));
	{	/* the close button, at the right of the heading */
		WMView *v;
		WMPoint at;

		CHECK(diffview_show(path));
		settle();
		v = diffview_view();
		at = WMGetViewScreenPosition(v);
		at.x -= WMGetViewScreenPosition(WMWidgetView(win)).x;
		at.y -= WMGetViewScreenPosition(WMWidgetView(win)).y;
		tClick(win, at.x + (int)WMGetViewSize(v).width - 12, at.y + 12);
		settle();
		CHECK(!diffview_shown());
	}
	/* Enter: the file opened, at the line chosen (the first change) */
	writeFile(path, "int a;\nint X;\nint c;\nint d;\nint e;\nint f;\n");
	CHECK(diffview_show(path));
	settle();
	key(WK_Return, "\r", 0);
	CHECK(!diffview_shown());
	CHECK(docs && D->path && strcmp(path_last(D->path), "f.c") == 0);
	CHECK_INT((int)buf_lineno(D->cur), 1);
	closeAll();
	snprintf(top, sizeof top, "%s/repo", dir);
	removeTree(top);
}

/* Exit: the documents without changes closed, then the end */
static void testExit(void)
{
	fresh();
	key('n', "n", ControlMask);
	quits = 0;
	app_action(A_EXIT);
	settle();
	CHECK_INT(ndocs, 0);
	CHECK_INT(quits, 1);
}

int main(void)
{
	char cfg[64];

	tOpenScreen();
	if (mkdtemp(dir) == NULL)
		return 1;
	snprintf(cfg, sizeof(cfg), "%s/config", dir);
	setenv("XDG_CONFIG_HOME", cfg, 1);
	app_create(tScreen, quit);
	settle();
	RUN(testPainted);
	RUN(testKeys);
	RUN(testTitle);
	RUN(testMenus);
	RUN(testFind);
	RUN(testClose);
	RUN(testTabs);
	RUN(testOpen);
	RUN(testMenuGroups);
	RUN(testZoom);
	RUN(testScroll);
	RUN(testStatusBar);
	RUN(testExplorer);
	RUN(testDiff);
	RUN(testTheme);
	RUN(testQuickOpen);
	RUN(testPrefs);
	RUN(testDialogs);
	RUN(testExit);
	closeAll();
	tCloseScreen();
	rmdir(cfg);
	rmdir(dir);
	return testsDone();
}
