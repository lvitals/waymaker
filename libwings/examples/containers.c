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
 *   containers                        on Wayland
 *   containers -snapshot FILE [WxH]   the three pages, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>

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
static WMLabel *details, *preview, *status;
static WMTextField *keyField;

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

static void keyChanged(WMWidget *self, void *data)
{
	int row = WMGetListSelectedItemRow(actionList);
	char *text, *s;

	(void)self;
	(void)data;
	if (row < 0)
		return;
	text = WMGetTextFieldText(keyField);
	snprintf(shortcuts[row], sizeof(shortcuts[row]), "%s", text);
	s = wstrprintf("%s: %s", actions[row], *text ? text : "no shortcut");
	setStatus(s);
	wfree(s);
	wfree(text);
}

/* the browser shows a column more every 220 pixels */
static void browserResized(WMWidget *self, void *data)
{
	(void)data;
	WMSetBrowserMaxVisibleColumns((WMBrowser *)self, WMAX(2, (int)WMWidgetWidth(self) / 220));
}

static void browserPage(WMBox *page)
{
	static WMBrowserDelegate delegate;
	WMScrollView *detailsView;
	WMBox *row;
	char buf[32];
	int i;

	browser = WMCreateBrowser(page);
	delegate.createRowsForColumn = fillColumn;
	delegate.titleOfColumn = columnTitle;
	WMSetBrowserDelegate(browser, &delegate);
	WMSetBrowserAction(browser, browserClicked, NULL);
	WMLoadBrowserColumnZero(browser);
	WMSetWidgetPreferredSize(browser, 380, 170);
	WMSetWidgetResizeAction(browser, browserResized, NULL);
	WMAddBoxWidget(page, browser, True, True);

	/* the workspaces and the details of what is selected, half the width each */
	row = WMAddBoxRow(page, True);
	WMSetBoxHomogeneous(row, True);
	workspaces = WMCreateList(row);
	for (i = 0; i < 12; i++) {
		snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
		WMAddListItem(workspaces, buf);
	}
	WMSetListAction(workspaces, workspaceClicked, NULL);
	WMAddBoxWidget(row, workspaces, True, True);

	detailsView = WMCreateScrollView(row);
	WMSetScrollViewRelief(detailsView, WRSunken);
	WMSetScrollViewHasVerticalScroller(detailsView, True);
	WMSetScrollViewHasHorizontalScroller(detailsView, True);
	details = WMCreateLabel(row);
	WMResizeWidget(details, 330, 180);
	WMSetLabelWraps(details, True);
	WMSetLabelTextAlignment(details, WALeft);
	WMSetScrollViewContentView(detailsView, WMWidgetView(details));
	WMAddBoxWidget(row, detailsView, True, True);
}

static void appearancePage(WMBox *page)
{
	WMSplitView *split = WMCreateSplitView(page);
	int i;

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
	WMMapSubwidgets(split);
	WMSetWidgetPreferredSize(split, 300, 200);
	WMAddBoxWidget(page, split, True, True);
}

static void keyboardPage(WMBox *page)
{
	WMBox *row = WMAddBoxRow(page, True), *column;
	WMLabel *hint;
	int i;

	actionList = WMCreateList(row);
	for (i = 0; i < NACTIONS; i++)
		WMAddListItem(actionList, actions[i]);
	WMSetListAction(actionList, actionClicked, NULL);
	WMAddBoxWidget(row, actionList, True, True);

	column = WMAddBoxColumn(row, True);
	WMAddBoxWidget(column, WMCreateLabelWithText(column, "Shortcut:"), False, True);
	keyField = WMCreateTextField(column);
	WMSetTextFieldAction(keyField, keyChanged, NULL);
	WMAddBoxWidget(column, keyField, False, True);
	hint = WMCreateLabelWithText(column, "Modifiers: Control, Shift, Alt, Mod4; joined to the key with +, "
				     "e.g. Mod4+Return.");
	WMSetLabelWraps(hint, True);
	WMSetLabelTextAlignment(hint, WALeft);
	/* as wide as the field over it, as tall as it wraps there */
	WMSetWidgetPreferredSize(hint, (unsigned)WMLettersWidth(WMGetLabelFont(hint), WMFieldLetters), 0);
	WMAddBoxWidget(column, hint, False, True);
}

/* the three pages side by side */
static int snapshot(void)
{
	RImage *shots[3];
	int i;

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
		shots[i] = WMSnapshotWindow(win);
	}
	return WMSaveScreenSnapshot(scr, shots, 3) ? 0 : 1;
}

int main(int argc, char **argv)
{
	WMBox *content;

	WMInitializeApplication("Containers", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	win = WMCreateWindow(scr, "containers");
	WMSetWindowTitle(win, "Containers");
	WMSetWindowCloseAction(win, WMQuitAction, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);
	content = WMCreateWindowBox(win);

	tabs = WMCreateTabView(content);
	browserPage(WMAddTabViewPage(tabs, 1, "Browser"));
	appearancePage(WMAddTabViewPage(tabs, 2, "Appearance"));
	keyboardPage(WMAddTabViewPage(tabs, 3, "Keyboard"));
	WMAddBoxWidget(content, tabs, True, True);
	status = WMCreateLabel(content);
	WMSetLabelRelief(status, WRSunken);
	WMAddBoxWidget(content, status, False, True);

	showDetails();
	WMSelectListItem(styleList, 0);
	styleClicked(styleList, NULL);
	setStatus("Pick something in a page.");
	if (WMGetScreenSnapshotFile(scr) == NULL)
		return WMRunWindow(win);
	WMShowWindow(win);
	return snapshot();
}
