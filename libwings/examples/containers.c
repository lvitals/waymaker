/*
 * containers.c -- the container widgets of libwings in a tab view
 *
 * The "Containers" window of the gallery, working. Three pages:
 *
 *   Browser      a browser of a small tree of folders and files, a list
 *                of workspaces and a scroll view whose content tells what
 *                is selected in them
 *   Appearance   a split view (drag the divider) with a list of styles
 *                and a preview of the one selected
 *   Keyboard     the shortcuts of a few actions: pick one in the list and
 *                type its keys in the field
 *
 * The line under the tabs follows the last selection; the pages follow
 * the size of the window.
 *
 *   containers                  on Wayland
 *   containers -snapshot FILE   the three pages, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_W 520
#define WIN_H 410

typedef struct Node {
	const char *name;
	const struct Node *children;	/* NULL for a file, ends with a NULL name */
} Node;

static const Node music[] = { { "Bach", NULL }, { "Coltrane", NULL }, { "Satie", NULL }, { NULL, NULL } };
static const Node themes[] = { { "Blue.themed", NULL }, { "Steel.themed", NULL }, { NULL, NULL } };
static const Node library[] = { { "Themes", themes }, { "README", NULL }, { "notes.txt", NULL },
				{ "todo.txt", NULL }, { NULL, NULL } };
static const Node documents[] = { { "Library", library }, { "letter.txt", NULL }, { "report.txt", NULL },
				  { NULL, NULL } };
static const Node apps[] = { { "Calculator.app", NULL }, { "Terminal.app", NULL }, { "WPrefs.app", NULL },
			     { NULL, NULL } };
static const Node root[] = { { "Applications", apps }, { "Documents", documents }, { "Library", library },
			     { "Music", music }, { "README", NULL }, { "notes.txt", NULL }, { "todo.txt", NULL },
			     { NULL, NULL } };

typedef struct Style {
	const char *name;
	const char *back, *text;
} Style;

static const Style styles[] = {
	{ "NeXT", "black", "white" },
	{ "Window Maker", "#525a73", "white" },
	{ "Steel", "#8c9aa6", "black" },
	{ "Ocean", "#205080", "#e0f0ff" },
	{ "Forest", "#2f5a32", "#f0f0d0" },
	{ "Sand", "#d8c8a0", "#302010" },
	{ "Rose", "#a04060", "white" },
};
#define NSTYLES (int)(sizeof(styles) / sizeof(styles[0]))

static const char *actions[] = {
	"Root menu", "Window list", "Close window", "Miniaturize", "Maximize", "Shade",
	"Next window", "Previous window", "Next workspace", "Previous workspace", "Run command",
};
#define NACTIONS (int)(sizeof(actions) / sizeof(actions[0]))
static char shortcuts[NACTIONS][64] = {
	"F12", "F11", "Mod4+Q", "Mod4+M", "Mod4+Up", "Mod4+S",
	"Alt+Tab", "Alt+Shift+Tab", "Control+Right", "Control+Left", "Mod4+R",
};

static WMScreen *scr;
static WMWindow *win;
static WMTabView *tabs;
static WMBrowser *browser;
static WMList *workspaces, *styleList, *actionList;
static WMLabel *details, *preview, *status, *shortcutLabel, *hint;
static WMTextField *keyField;
static WMFrame *browserFrame, *appearanceFrame, *keyboardFrame;
static WMScrollView *detailsView;
static WMSplitView *split;

static void setStatus(const char *text)
{
	WMSetLabelText(status, text);
}

static void fillColumn(WMBrowserDelegate *self, WMBrowser *b, int column, WMList *list)
{
	const Node *nodes = root;
	int i;

	(void)self;
	(void)list;
	if (column > 0) {
		WMListItem *parent = WMGetBrowserSelectedItemInColumn(b, column - 1);

		if (parent == NULL || parent->clientData == NULL)
			return;
		nodes = parent->clientData;
	}
	for (i = 0; nodes[i].name; i++) {
		WMListItem *item = WMInsertBrowserItem(b, column, -1, nodes[i].name, nodes[i].children != NULL);

		item->clientData = (void *)nodes[i].children;
	}
}

static char *columnTitle(WMBrowserDelegate *self, WMBrowser *b, int column)
{
	WMListItem *parent;

	(void)self;
	if (column == 0)
		return "/";
	parent = WMGetBrowserSelectedItemInColumn(b, column - 1);
	return parent ? parent->text : NULL;
}

static void showDetails(void)
{
	char *path = WMGetBrowserPath(browser);
	WMListItem *ws = WMGetListSelectedItem(workspaces);
	char *s = wstrprintf("Browser path: %s\n\nWorkspace: %s\n\nThis label is the content of a scroll "
			     "view, larger than the view: its scrollers show which part of it is visible "
			     "and move it.", path && *path ? path : "(none)", ws ? ws->text : "(none)");

	WMSetLabelText(details, s);
	wfree(s);
	wfree(path);
}

static void browserClicked(WMWidget *self, void *data)
{
	char *path = WMGetBrowserPath((WMBrowser *)self);
	char *s = wstrprintf("Selected %s", path);

	(void)data;
	setStatus(s);
	showDetails();
	wfree(s);
	wfree(path);
}

static void workspaceClicked(WMWidget *self, void *data)
{
	WMListItem *item = WMGetListSelectedItem((WMList *)self);

	(void)data;
	if (item) {
		char *s = wstrprintf("Switched to %s", item->text);

		setStatus(s);
		wfree(s);
	}
	showDetails();
}

static void styleClicked(WMWidget *self, void *data)
{
	int row = WMGetListSelectedItemRow((WMList *)self);
	WMColor *back, *text;
	char *s;

	(void)data;
	if (row < 0)
		return;
	back = WMCreateNamedColor(scr, styles[row].back, True);
	text = WMCreateNamedColor(scr, styles[row].text, True);
	WMSetWidgetBackgroundColor(preview, back);
	WMSetLabelTextColor(preview, text);
	WMReleaseColor(back);
	WMReleaseColor(text);
	s = wstrprintf("%s\n\nthe title bar of the focused window", styles[row].name);
	WMSetLabelText(preview, s);
	wfree(s);
	s = wstrprintf("Style %s", styles[row].name);
	setStatus(s);
	wfree(s);
}

static void actionClicked(WMWidget *self, void *data)
{
	int row = WMGetListSelectedItemRow((WMList *)self);

	(void)data;
	if (row < 0)
		return;
	WMSetTextFieldText(keyField, shortcuts[row]);
	WMSetFocusToWidget(keyField);
}

static void keyChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	int row = WMGetListSelectedItemRow(actionList);
	char *text, *s;

	(void)self;
	(void)notif;
	if (row < 0)
		return;
	text = WMGetTextFieldText(keyField);
	snprintf(shortcuts[row], sizeof(shortcuts[row]), "%s", text);
	s = wstrprintf("%s: %s", actions[row], *text ? text : "no shortcut");
	setStatus(s);
	wfree(s);
	wfree(text);
}

static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

static WMFrame *makePage(int id, const char *label)
{
	WMFrame *page = WMCreateFrame(win);

	WMSetFrameRelief(page, WRFlat);
	WMAddTabViewItemWithView(tabs, WMWidgetView(page), id, label);
	return page;
}

static void browserPage(WMFrame *page)
{
	static WMBrowserDelegate delegate;
	char buf[32];
	int i;

	browser = WMCreateBrowser(page);
	delegate.createRowsForColumn = fillColumn;
	delegate.titleOfColumn = columnTitle;
	WMSetBrowserDelegate(browser, &delegate);
	WMSetBrowserAction(browser, browserClicked, NULL);
	WMLoadBrowserColumnZero(browser);

	workspaces = WMCreateList(page);
	for (i = 0; i < 12; i++) {
		snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
		WMAddListItem(workspaces, buf);
	}
	WMSetListAction(workspaces, workspaceClicked, NULL);

	detailsView = WMCreateScrollView(page);
	WMSetScrollViewRelief(detailsView, WRSunken);
	WMSetScrollViewHasVerticalScroller(detailsView, True);
	WMSetScrollViewHasHorizontalScroller(detailsView, True);
	details = WMCreateLabel(page);
	WMResizeWidget(details, 330, 180);
	WMSetLabelWraps(details, True);
	WMSetLabelTextAlignment(details, WALeft);
	WMSetScrollViewContentView(detailsView, WMWidgetView(details));
	WMMapSubwidgets(page);
}

static void appearancePage(WMFrame *page)
{
	int i;

	split = WMCreateSplitView(page);
	WMSetSplitViewVertical(split, True);
	styleList = WMCreateList(page);
	for (i = 0; i < NSTYLES; i++)
		WMAddListItem(styleList, styles[i].name);
	WMSetListAction(styleList, styleClicked, NULL);
	preview = WMCreateLabel(page);
	WMSetLabelRelief(preview, WRSunken);
	WMSetLabelWraps(preview, True);
	WMSetLabelTextAlignment(preview, WACenter);
	WMAddSplitViewSubview(split, WMWidgetView(styleList));
	WMAddSplitViewSubview(split, WMWidgetView(preview));
	WMMapSubwidgets(page);
}

static void keyboardPage(WMFrame *page)
{
	static WMTextFieldDelegate delegate = { NULL, NULL, keyChanged, NULL, NULL, NULL };
	int i;

	actionList = WMCreateList(page);
	for (i = 0; i < NACTIONS; i++)
		WMAddListItem(actionList, actions[i]);
	WMSetListAction(actionList, actionClicked, NULL);

	shortcutLabel = WMCreateLabel(page);
	WMSetLabelText(shortcutLabel, "Shortcut:");
	keyField = WMCreateTextField(page);
	WMSetTextFieldDelegate(keyField, &delegate);

	hint = WMCreateLabel(page);
	WMSetLabelWraps(hint, True);
	WMSetLabelTextAlignment(hint, WALeft);
	WMSetLabelText(hint, "Modifiers: Control, Shift, Alt, Mod4; joined to the key with +, "
		       "e.g. Mod4+Return.");
	WMMapSubwidgets(page);
}

/* the pages take the size the tab view gives them; the browser shows a
 * column more every 220 pixels */
static void layout(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));
	int w = (int)size.width, h = (int)size.height, pw, ph, bh, lw, y;

	WMMoveWidget(tabs, 10, 10);
	WMResizeWidget(tabs, (unsigned)(w - 20), (unsigned)(h - 50));
	WMMoveWidget(status, 10, h - 32);
	WMResizeWidget(status, (unsigned)(w - 20), 22);

	size = WMGetViewSize(WMWidgetView(browserFrame));
	pw = (int)size.width;
	ph = (int)size.height;
	bh = (ph - 24) * 58 / 100;
	WMSetBrowserMaxVisibleColumns(browser, WMAX(2, (pw - 16) / 220));
	WMMoveWidget(browser, 8, 8);
	WMResizeWidget(browser, (unsigned)(pw - 16), (unsigned)bh);
	y = bh + 16;
	lw = (pw - 28) / 2;
	WMMoveWidget(workspaces, 8, y);
	WMResizeWidget(workspaces, (unsigned)lw, (unsigned)(ph - y - 8));
	WMMoveWidget(detailsView, lw + 20, y);
	WMResizeWidget(detailsView, (unsigned)(pw - lw - 28), (unsigned)(ph - y - 8));

	size = WMGetViewSize(WMWidgetView(appearanceFrame));
	WMMoveWidget(split, 8, 8);
	WMResizeWidget(split, size.width - 16, size.height - 16);

	size = WMGetViewSize(WMWidgetView(keyboardFrame));
	pw = (int)size.width;
	ph = (int)size.height;
	lw = (pw - 28) * 55 / 100;
	WMMoveWidget(actionList, 8, 8);
	WMResizeWidget(actionList, (unsigned)lw, (unsigned)(ph - 16));
	WMMoveWidget(shortcutLabel, lw + 20, 8);
	WMResizeWidget(shortcutLabel, (unsigned)(pw - lw - 28), 20);
	WMMoveWidget(keyField, lw + 20, 30);
	WMResizeWidget(keyField, (unsigned)(pw - lw - 28), 22);
	WMMoveWidget(hint, lw + 20, 64);
	WMResizeWidget(hint, (unsigned)(pw - lw - 28), 90);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	layout();
}

static void snapshot(const char *file)
{
	RImage *shots[3], *all;
	int i, x = 0;

	WMSetBrowserPath(browser, "/Documents/Library");
	browserClicked(browser, NULL);
	WMSelectListItem(workspaces, 2);
	workspaceClicked(workspaces, NULL);
	WMSelectListItem(styleList, 1);
	styleClicked(styleList, NULL);
	WMSelectListItem(actionList, 6);
	actionClicked(actionList, NULL);
	for (i = 0; i < 3; i++) {
		WMSelectTabViewItemAtIndex(tabs, i);
		WMFlushScreen(scr);
		shots[i] = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	}
	all = RCreateImage(WIN_W * 3 + 20, WIN_H, False);
	if (all) {
		RColor bg = { 0x50, 0x50, 0x60, 255 };

		RClearImage(all, &bg);
		for (i = 0; i < 3; i++) {
			if (shots[i]) {
				RCombineArea(all, shots[i], 0, 0, WIN_W, WIN_H, x, 0);
				RReleaseImage(shots[i]);
			}
			x += WIN_W + 10;
		}
		if (!RSaveImage(all, file, "PNG"))
			fprintf(stderr, "could not write %s\n", file);
		RReleaseImage(all);
	}
}

int main(int argc, char **argv)
{
	const char *snap = NULL;

	WMInitializeApplication("Containers", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "containers");
	WMSetWindowTitle(win, "Containers");
	WMSetWindowCloseAction(win, quit, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);
	WMSetWindowMinSize(win, WIN_W, WIN_H);

	tabs = WMCreateTabView(win);
	WMResizeWidget(tabs, WIN_W - 20, WIN_H - 50);
	browserPage(browserFrame = makePage(1, "Browser"));
	appearancePage(appearanceFrame = makePage(2, "Appearance"));
	keyboardPage(keyboardFrame = makePage(3, "Keyboard"));

	status = WMCreateLabel(win);
	WMSetLabelRelief(status, WRSunken);
	layout();
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	showDetails();
	WMSelectListItem(styleList, 0);
	styleClicked(styleList, NULL);
	setStatus("Pick something in a page.");

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		snapshot(snap);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
