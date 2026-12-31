/*
 * wfilepanel.c -- open and save panels
 *
 * A column browser over the file system (directories are branches,
 * hidden files are skipped, files can be filtered by extension), a name
 * field with completion, and the Home / New folder / Delete buttons of
 * the WINGs panel. OK accepts the name typed or selected; for open panels
 * it must exist and be of an allowed kind. Rows show the folder and file
 * type icons of the icon theme; the header shows the current directory;
 * the panel lays itself out again when resized.
 *
 * The directory in the header is a location bar: a click on it (or
 * Control+L) turns it into a text field holding the path, selected, to
 * copy or to replace (a path pasted, typed, ~ or a file:// URI); Return goes
 * there, a file's folder with the file chosen, Escape or a click elsewhere
 * leaves it as it was. A path that does not exist is told in an alert.
 * Two buttons at the right of the header show the entries as the columns
 * of the browser or as a grid of large icons of the folder being viewed;
 * the browser stays the model of both (what is chosen, deleted, dragged).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* d_type of readdir (not POSIX): used where the system has it, stat elsewhere */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#define _XOPEN_SOURCE 700	/* S_IFREG and the others */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define PWIDTH 560		/* default size */
#define PHEIGHT 440
#define MIN_WIDTH 380
#define MIN_HEIGHT 340
#define COLUMN_MIN 180		/* a browser column is at least this wide */
#define TOOL_BUTTON 28		/* the view buttons and the tool bar: square, a picture each */
#define PROP_ICON 64		/* the file's icon in its Properties, at its own size */
#define PROP_ICON_ROOM 4	/* around it: its outline */
#define PROP_ICON_OUTLINE 1.0f	/* the outline the docks give the programs' icons */
#define BODY_MIN_W 300		/* the files' place: the least it shrinks to */
#define BODY_MIN_H 70
#define ROW_MIN_HEIGHT 20
#define ICON_SIZE 16
#define VIEW_BUTTON 28		/* the list and grid buttons */
#define VIEW_ICON 16
/* the outline of the icons on a light folder: stronger than the menus' (pale files on white) */
#define FILE_ICON_OUTLINE 1.6f
#define GRID_ICON 48		/* the icons of the grid at the normal size, and in Properties */
#define GRID_CELL_EXTRA 64	/* a cell of the grid: its icon and this much, for the name */
#define GROUP_GAP 8		/* above the title of a group (the first one too) */
#define GROUP_LINE 1		/* the line under it */
#define GRID_PAD 6
#define ROW_PAD 6		/* a row: its line of text and this much */
#define LIST_ROW_EXTRA 4	/* a row of the list view: a little taller than a column's */
#define CELL_INSET 4		/* what a row or a cell shows, clear of its edges */
#define CELL_PAD 8		/* the text of a list column, clear of its borders */
#define ICON_GAP 6		/* between a row's icon and its name */
#define SEL_INSET_X 2		/* the tint of a row chosen: inside the row by this */
#define SEL_INSET_Y 1
#define SEL_RADIUS 5		/* and its corners this round */
#define GRID_SEL_INSET 3	/* the tint of a cell chosen in the grid */
#define GRID_SEL_RADIUS 10
#define GRID_NAME_GAP 4		/* between a cell's icon and its name */
#define GRID_NAME_LINES 3	/* the name: at most so many lines */
#define GRID_BOTTOM 8		/* under the name */
#define SORT_ARROW 8		/* the arrow of the column sorted by (shown with the pointer over the title) */
#define SORT_ARROW_GAP 6	/* between the title and it */
#define SORT_ARROW_EDGE 14	/* between it and the border at its right (where the border is taken: GRIP_W) */
#define HEADER_PAD 4		/* the list's titles: their line of text and this much (half above) */
#define SIZE_COL_MIN 90		/* the Size column: at least this wide */
#define TYPE_COL_MIN 100	/* the Type column */
#define COL_SLACK 14		/* a column: a little more than its sample text */
#define MAX_COLUMNS 8		/* the column view shows at most this many */
#define DRAG_ICON 48		/* the icon on the card under the pointer while dragging */
#define DIVIDER_W 5		/* the dividers: between the panes of a split window, at the right of the places */
#define PANE_MIN 300		/* a pane is at least this wide while the window has room */
#define SPLIT_RATIO_MIN 0.15	/* the divider stays between these shares of the width */
#define SPLIT_RATIO_MAX 0.85
#define PLACES_SCROLLER_W 14	/* as the other overlay scrollers */
#define PLACES_W 180		/* the sidebar */
#define ZOOM_SLIDER_W 130	/* the zoom in the status line: long, easy to take, as tall as its line */
#define ZOOM_SLIDER_H 16
#define ZOOM_SLIDER_UNITS 1000	/* the slider's values: fine, for a knob that follows the pointer */
#define PLACES_PAD 8		/* its rows' text and icons clear of its edges */
#define PLACES_ICON 16
#define PATH_PAD 6	/* the text of a button of the path, clear of its edges */
#define PATH_ARROW 14	/* between two buttons: the arrow */
#define PATH_INSET 2	/* a button, clear of the top and bottom of the path */
#define ITEMS_UNKNOWN (-1)	/* a folder's items: not counted, */
#define ITEMS_ASKED (-3)	/* to count (countItems) */
#define COUNT_BUDGET_MS 8	/* counted so long at a time between the events */
#define UNDO_STEPS 64	/* the operations that can be undone */
#define RECENT_MAX 200	/* the recent files shown */
#define SEARCH_MAX 5000	/* what a search finds, at most */
#define SEARCH_CONTENT_BYTES (1024 * 1024)	/* the start of a file a search by content reads */
#define RENAME_PREVIEW 3	/* the new names shown while renaming many */
#define PREVIEW_W 240	/* the preview's width */
#define PREVIEW_PAD 10	/* what it shows, clear of its edges */
#define PREVIEW_LINES 40	/* of a text, of a folder */
#define PREVIEW_BYTES 8192	/* of a text, read */
#define PREVIEW_IMAGE_BYTES (64 * 1024 * 1024)	/* a larger image is not read for it */
#define THUMB_MIN 48	/* the grid's icons this large or more: thumbnails */
#define TAB_PAD 6	/* a tab's title, clear of its edges */
#define TAB_INSET 2	/* the tab shown, inside its place */
#define TAB_MAX_W 220	/* a tab no wider */
#define TAB_CLOSE_W 18	/* its x at its right */
#define PLACES_FREE_MIN_FONT 9	/* the free space of a disk in the sidebar: its font no smaller */
#define READ_CACHE 8	/* the folders read last, kept for the other views of the same folder */
#define READ_CACHE_MS 2000	/* for so long at most */
#define EMBLEM_MIN 10	/* the emblems over an icon: no smaller, */
#define EMBLEM_SHARE 40	/* else this percent of the icon */
#define DRAG_CARD_PAD 8		/* around what the card shows */
#define DRAG_CARD_MAX_W 220	/* and at most this wide: a long name elided */
#define DRAG_THRESHOLD 6	/* a press moved this far: a drag */
#define MENU_OFFSET 20		/* the context menu from the keyboard: this far into the view */
#define PANEL_ICON 48		/* the panel's icon (when the program has none) */

/* the columns of the list view, and what the entries are sorted by */
enum { COL_NAME, COL_SIZE, COL_TYPE, COL_MODIFIED, COL_COUNT };

/* what the entries are grouped by, under a title each */
enum { GROUP_NONE, GROUP_NAME, GROUP_SIZE, GROUP_TYPE, GROUP_MODIFIED };

/* the sizes of the icons, from the smallest: the zoom of each view (Ctrl+wheel, Ctrl+plus/minus) */
/* steps close together: the slider goes through them smoothly */
static const int gridZooms[] = { 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192 };
static const int listZooms[] = { 16, 20, 22, 24, 32, 40, 48 };
#define GRID_ZOOMS ((int)(sizeof(gridZooms) / sizeof(gridZooms[0])))
#define LIST_ZOOMS ((int)(sizeof(listZooms) / sizeof(listZooms[0])))
#define GRID_ZOOM_NORMAL 2	/* 48 */
#define LIST_ZOOM_NORMAL 0

/* a line of cells of the list or the grid, and a group's title over its lines */
typedef struct {
	int first, count, y, h;	/* its entries (in their order), its top and its height (the grid: that of its longest name) */
} ViewLine;

typedef struct {
	int first, count, y;	/* the entries of the group and the top of its title */
} ViewGroup;

struct W_FilePanel {
	WMWindow *win;
	WMWidget *pathLabel;	/* the path, a button for each folder of it (clicked after them: the location bar) */
	char *pathShown;	/* the folder it shows */
	int pathHover;	/* the button the pointer is on (-1: none) */
	WMTextField *pathField;	/* the location bar being edited */
	WMButton *viewButton;	/* one for the three views: a click the next one, its picture the one shown */
	WMPixmap *viewPixmaps[3];	/* list, grid, columns */
	int visibleColumns;	/* of the column view: the others scrolled to */
	WMScrollView *gridScroll;
	WMView *gridView;
	WMArray *gridEntries;	/* FileEntry*: the folder viewed in the grid */
	char *gridDir;
	char *filter;	/* typed in the folder view: only the names that have it shown (NULL: all) */
	char *browserPath;	/* where the column view goes when it is shown again (the folder view's choice) */
	/*
	 * A listing that is no folder (found by a search, the recent files): its
	 * paths, shown with "/" as the folder (an entry's name its path without the
	 * first "/"), what the path shows, the folder it came from
	 */
	WMArray *virtualPaths;
	char *virtualTitle;
	char *virtualBase;
	Bool virtualRecent;	/* the listing is the recent files (their place chosen) */
	/*
	 * The Network page, over the files while shown (a file manager's): the
	 * servers remembered and those of the local network, and the address
	 * of one to connect to, given part by part, its password with it
	 */
	Bool networkShown;
	WMBox *netPage;
	WMList *netList;
	WMMenu *netMenu;	/* of a server of the list */
	WMArray *netServers;	/* struct NetServer*: the rows of netList */
	struct W_RemoteBrowser *netBrowser;
	WMPopUpButton *netType;	/* the line: the kind, the address, the settings, Connect */
	WMTextField *netHost, *netPort;
	WMButton *netSettingsButton, *netConnect;
	WMBox *netSettings;	/* over the line: user, password, folder, gateway..., shown by the gear */
	WMLabel *netFolderTitle;	/* the folder; SMB: the share */
	WMTextField *netUser, *netPassword, *netFolder, *netName;
	WMTextField *netJump;	/* SSH: the computers the server is reached through (ssh -J) */
	WMTextField *netOptions;	/* SSH: options of ssh, as typed after it (-i key -o Name=value) */
	WMBox *netJumpRow, *netOptionsRow;	/* shown for SSH only */
	WMButton *netRemember, *netKeep;	/* the server in the places; its password in the keyring */
	char *netLookupURI;	/* the server whose password is being looked for in the keyring */
	WMLabel *netStatus;	/* what to do, what happens, what went wrong */
	WMLabel *netCount;	/* over the servers: still searching, or none */
	WMHandlerID netSplitHandler;	/* what was pasted in the server's field, about to be put in the fields */
	char *netEditing;	/* the address of the server being edited: the fields are saved, not connected to */
	Bool netNamed;	/* the name in its field is of the server chosen, not typed for another one */
	int netHostLength;	/* the text of the server's field when it last changed: a paste is known by its growth */
	unsigned netSerial;	/* another one: the answer of the connection begun before is no longer wanted */
	Bool netFilling;	/* the fields being set from a server: not read back meanwhile */
	Bool netRevealed;	/* the password shown as typed (the eye at the end of its field) */
	Bool netSearching;	/* the network just asked */
	WMHandlerID netSearchTimer;
	struct W_RemoteProbe *netProbe;	/* the server looked for before connecting */
	char *netProbeURI;
	char *chosenDevice;	/* the disk of the places clicked, not mounted (yet): chosen there, NULL: none */
	char *chosenAt;	/* what was viewed and chosen then: something else is, the disk no longer */
	char *openingServer;	/* the server of the places being opened: chosen there until the Network page is left */
	struct Search *search;	/* the search going on (NULL: none, or done) */
	unsigned searchMode:1;	/* the location bar takes what to look for */
	W_FolderWatch *watch;	/* the folder viewed, its changes as they happen */
	char *watchDir;
	W_RemoteWatch *remoteWatch;	/* the same on a server that tells its changes */
	W_RemoteAsk *refreshAsk;	/* the folder of a server being read again, in the background */
	Bool refreshAgain;	/* it changed meanwhile */
	Bool remoteLive;	/* the server tells the changes of the folder viewed */
	W_RemoteAsk *openAsk;	/* the folder of a server about to be shown, being read */
	char *openDir, *openChosen;	/* where it is, the entry chosen in it then */
	W_RemoteCheck *openCheck;	/* whether its server is there, asked meanwhile */
	char *openWhy;	/* what was wrong with it, as told by that; NULL nothing, or not yet */
	Bool openFailed, refreshFailed;
	WMArray *listing, *listingComing;	/* the folder of a server viewed as it was told (char *, W_RemoteListed's) */
	char *listingDir;	/* which one; its entries are made of it, the mount not asked */
	char *refreshChosen;	/* the entry to be chosen once the folder is read again */
	W_RemoteAsk *typeAsk;	/* the types of files of a server, by what they hold, being read */
	WMArray *typeNames;
	WMHandlerID typeHandler;
	W_RemoteAsk *countAsk;	/* the items of the folders of a server being counted */
	WMArray *countNames;	/* their names */
	WMHandlerID changedHandler;	/* the view laid out again once the changes that came are in */
	WMHandlerID countHandler;	/* the items of the folders in sight being counted */
	WMHandlerID statHandler;	/* the sizes and dates of the folder viewed being read */
	Bool changedRead;	/* the column view: read again then */
	int gridSelected;	/* -1: none */
	int gridColumns, gridCellW, gridCellH;	/* a cell; its height with a name of the most lines */
	WMButton *backButton, *forwardButton;
	char *trail;	/* the deepest folder opened on the way of the one viewed: where forward goes */
	char *pathTyped;	/* the location bar: what was typed, without the completion */
	char *pathCompletion;	/* what it was completed to (NULL: none) */
	WMHandlerID pathTabHandler;
	WMView *header;	/* the list's column titles */
	WMView *grips[COL_COUNT - 1];	/* on the borders between the titles: dragged, a column wider or narrower */
	int colW[COL_COUNT];	/* Name (the rest of the width), Size, Type, Modified */
	int sortKey;	/* COL_NAME... */
	Bool sortDescending;
	Bool foldersFirst;
	int groupBy;	/* GROUP_NONE... */
	int gridZoom, listZoom;	/* in gridZooms, listZooms */
	ViewLine *lines;	/* the folder view laid out: its lines of cells, from the top */
	int lineCount, lineCap;
	ViewGroup *groups;	/* and the groups' titles (none without grouping) */
	int groupCount, groupCap;
	WMButton *menuButton;	/* the menu of the view: zoom, sort, groups, hidden files */
	WMMenu *viewMenu;
	WMLabel *statusLabel;	/* what the folder has, what is chosen */
	char *statusBefore, *statusName, *statusAfter;	/* its text: the name is cut in its middle to leave room for the others */
	const void *dropTarget;	/* the entry (a folder) of the view a drag is over: shown so */
	WMArray *dropPaths;	/* dropped on the panel: what, where, and where the menu asking opens */
	char *dropDir;
	int dropX, dropY;
	WMHandlerID dropHandler;
	int zoomWanted;	/* the slider's last value, put on once the events in wait are read */
	WMHandlerID zoomHandler;
	WMMenu *dropMenu;
	WMBox *toolBar;
	WMBox *panes;	/* a file manager's window: its panes side by side (Split) */
	WMFilePanel *split;	/* the second pane, when split */
	WMFilePanel *owner;	/* a second pane: the panel whose window it is in */
	WMButton *splitButton;
	WMWidget *divider;	/* between the panes: dragged, one wider and the other narrower */
	double splitRatio;	/* the first pane's share of the width */
	Bool draggingDivider;
	Bool columnsAfter;	/* a listing that is no folder put the list on: the columns again after it */
	char *viewDir;	/* the folder whose remembered view was put on (a file manager's) */
	WMBox *mainRow;	/* the places beside the files */
	WMWidget *tabBar;	/* the tabs, shown when there are two or more */
	WMArray *tabs;	/* struct Tab*: what each one shows (NULL: one, the panel) */
	int tab;	/* the one shown */
	int tabHover;	/* the one under the pointer (-1: none) */
	WMWidget *previewArea;	/* at the right of the files: what is chosen, seen (a file manager's) */
	Bool previewShown;
	char *previewPath;	/* what it shows */
	WMPixmap *previewImage;	/* an image, fitted */
	char *previewText;	/* the first lines of a text, the entries of a folder */
	WMWidget *placesArea;	/* the sidebar: the places, the bookmarks */
	WMScroller *placesScroller;	/* at their side, over them or in its column, as the system's (ScrollerVisibility) */
	struct Place *places;
	int placeCount;
	int placeTarget;	/* the place a drag is over (-1: none) */
	int placesScroll;	/* the places scrolled by this much (the wheel), more of them than room */
	time_t bookmarksTime;	/* of the bookmarks file read */
	WMMenu *placesMenu;
	int placesMenuFor;
	Bool placesShown;
	int placesW;	/* the sidebar's width (its divider dragged) */
	WMWidget *placesDivider;
	Bool draggingPlaces;
	Bool applyingView;	/* putting it on: not remembered again meanwhile */
	WMSlider *zoomSlider;
	int dragGrip;	/* the border being dragged (-1: none) */
	int headerHover;	/* the title the pointer is over: its sort arrow shown (-1: none) */
	int dragStartX, dragStartW[COL_COUNT];
	int anchor;	/* where Shift extends the choice from */
	int pressX, pressY, pressIndex;	/* a press in the folder view: a drag may start from it */
	Bool banding;	/* a selection rectangle dragged from an empty place of the view */
	Bool bandAdd;	/* with Control: added to what was chosen */
	int bandX0, bandY0, bandX1, bandY1;	/* its corners, in the view */
	Bool *bandBefore;	/* what was chosen when it began */
	int bandCount;	/* of how many entries: they may change meanwhile */
	WMMenu *menu;	/* the right button's */
	int menuCount;	/* the entries it is for (0: the folder viewed) */
	int pendingOp;	/* a menu entry's work, done once the menu is closed */
	WMHandlerID pendingHandler;
	WMFrame *line;
	WMLabel *nameLabel;
	WMBrowser *browser;
	WMButton *okButton;
	WMButton *cancelButton;
	WMButton *homeButton;
	WMButton *emptyTrashButton;	/* in the tool bar while a Trash is viewed */
	WMButton *newFolderButton;	/* after the location: a folder made in the one viewed */
	WMArray *templates;	/* the paths of the New Document menu, while it is shown */
	WMArray *actions;	/* the paths of the Actions menu, while it is shown */
	char *pendingTemplate;	/* the one chosen there */
	WMView *accessoryView;
	WMBox *content;	/* the rows of the panel (libwings' boxes) */
	WMBox *accessoryRow;	/* where an accessory view shows, centered */
	WMFrame *body;	/* where the files show: the list, the grid or the columns */
	WMBox *bodyBox;	/* the list's column titles over the list or the grid; or the columns */
	WMWidget *headerArea;	/* the drawing of the column titles (header is its view) */
	WMFrame *pathHolder;	/* the path, or the field that edits it, in the same place */
	WMTextField *fileField;
	char *proposedName;	/* the name this run began with (a download's), NULL when none */
	WMBox *nameRow, *buttonRow;	/* the name; the status, the zoom, Cancel and OK */
	WMFilePanelOpenProc *openProc;	/* a file manager's window: what opens files */
	void *openData;
	char **fileTypes;
	WMBrowserDelegate delegate;
	struct {
		unsigned int canExit:1;
		unsigned int canceled:1;
		unsigned int done:1;
		unsigned int filtered:1;
		unsigned int canChooseFiles:1;
		unsigned int canChooseDirectories:1;
		unsigned int autoCompletion:1;
		unsigned int showAllFiles:1;
		unsigned int canFreeFileTypes:1;
		unsigned int fileMustExist:1;
		unsigned int panelType:1;	/* 0 open, 1 save */
		unsigned int multiple:1;	/* several files of a folder chosen at once */
		unsigned int throughHidden:1;	/* the path shown goes through a hidden folder: shown */
		unsigned int grid:1;	/* the grid of icons instead of the browser */
		unsigned int editingPath:1;	/* the location bar is a text field */
		unsigned int goingToPath:1;	/* the path typed being gone to (an alert may come) */
		unsigned int rows:1;	/* the folder view as a list of rows, not a grid of icons */
		unsigned int menuForFolder:1;	/* the menu opened on no entry: for the folder, none chosen */
		unsigned int manager:1;	/* a file manager's window (WMCreateFileManagerPanel) */
	} flags;
};

static Bool isDirectory(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* a save panel's name is what is saved, wherever the folders lead: choosing one leaves it */
static Bool keepsName(WMFilePanel *panel)
{
	return panel->flags.panelType == 1 && !panel->flags.canChooseDirectories;
}

/* another folder, or nothing chosen: the name of what was chosen goes */
static void clearName(WMFilePanel *panel)
{
	if (!keepsName(panel))
		WMSetTextFieldText(panel->fileField, NULL);
}

/* the keys to the name field; a file manager's window has none: to the files */
static void focusFiles(WMFilePanel *panel)
{
	int col;
	WMList *list;

	if (!panel->flags.manager) {
		WMSetFocusToWidget(panel->fileField);
		return;
	}
	if (panel->flags.grid) {
		WMSetFocusToView(panel->gridView);
		return;
	}
	col = WMGetBrowserSelectedColumn(panel->browser);
	if (col < 0)
		col = WMAX(0, WMGetBrowserNumberOfColumns(panel->browser) - 1);
	list = WMGetBrowserListInColumn(panel->browser, col);
	if (list)
		WMSetFocusToWidget(list);
}

static Bool hasAllowedType(WMFilePanel *panel, const char *name)
{
	const char *ext;
	int i;

	if (panel->fileTypes == NULL)
		return True;
	ext = strrchr(name, '.');
	if (ext == NULL)
		return False;
	ext++;
	for (i = 0; panel->fileTypes[i]; i++)
		if (strcasecmp(ext, panel->fileTypes[i]) == 0)
			return True;
	return False;
}

static int compareNames(const void *a, const void *b)
{
	const WMListItem *x = *(const WMListItem *const *)a, *y = *(const WMListItem *const *)b;

	return strcmp(x->text, y->text);
}

/* --- the types of the files and their icons ------------------------------- */

/* a type kept for the life of the program (takes it): the entries and the rows point to it */
static const char *internType(char *type)
{
	static WMHashTable *types;
	char *kept;

	if (type == NULL)
		return NULL;
	if (types == NULL)
		types = WMCreateHashTable(WMStringPointerHashCallbacks);
	if ((kept = WMHashGet(types, type)) != NULL) {
		wfree(type);
		return kept;
	}
	WMHashInsert(types, type, type);
	return type;
}

/*
 * The type of an entry by what the file system says of it and its name: a
 * folder or a special file (inode/...), else by its name (the globs of
 * shared-mime-info). NULL for a file whose name says nothing: its first
 * bytes say it, read when it is shown (typeOfFile).
 */
static const char *typeByMode(const char *name, mode_t mode)
{
	const char *type;

	if (S_ISDIR(mode))
		return "inode/directory";
	if (S_ISFIFO(mode))
		return "inode/fifo";
	if (S_ISSOCK(mode))
		return "inode/socket";
	if (S_ISCHR(mode))
		return "inode/chardevice";
	if (S_ISBLK(mode))
		return "inode/blockdevice";
	if ((type = internType(WMMimeTypeOfName(name))) != NULL)
		return type;
	if (S_ISLNK(mode))
		return "inode/symlink";	/* a link to nothing */
	return S_ISREG(mode) ? NULL : "application/octet-stream";
}

/* the type of the file at path, its first bytes read when its name says nothing */
static const char *typeOfFile(const char *path)
{
	return internType(WMMimeTypeOfFile(path));
}

/* the icons the themes give the home and the XDG user folders (user-dirs.dirs) */
static const struct {
	const char *dir, *icon;
} userFolders[] = {
	{ "DESKTOP", "user-desktop" }, { "DOCUMENTS", "folder-documents" }, { "DOWNLOAD", "folder-download" },
	{ "MUSIC", "folder-music" }, { "PICTURES", "folder-pictures" }, { "VIDEOS", "folder-videos" },
	{ "TEMPLATES", "folder-templates" }, { "PUBLICSHARE", "folder-publicshare" }
};
#define USER_FOLDERS (sizeof(userFolders) / sizeof(userFolders[0]))

static char *userFolderPaths[USER_FOLDERS];
static Bool userFoldersRead;

/* user-dirs.dirs changed: read again when next asked */
static void forgetUserFolders(void)
{
	size_t i;

	for (i = 0; i < USER_FOLDERS; i++) {
		wfree(userFolderPaths[i]);
		userFolderPaths[i] = NULL;
	}
	userFoldersRead = False;
}

/* the icon name of the folder at path when it is the home or a user folder, else NULL */
static const char *userFolderIcon(const char *path)
{
	const char *home = wgethomedir();
	size_t i;

	if (path == NULL)
		return NULL;
	if (strcmp(path, home) == 0)
		return "user-home";
	if (!userFoldersRead) {
		userFoldersRead = True;
		for (i = 0; i < USER_FOLDERS; i++) {
			char *dir = WMUserDirectory(userFolders[i].dir, NULL);
			size_t n = strlen(dir);

			while (n > 1 && dir[n - 1] == '/')
				dir[--n] = 0;
			/* the specification: a folder set to the home is not used */
			if (strcmp(dir, home) == 0)
				wfree(dir);
			else
				userFolderPaths[i] = dir;
		}
	}
	for (i = 0; i < USER_FOLDERS; i++)
		if (userFolderPaths[i] && strcmp(userFolderPaths[i], path) == 0)
			return userFolders[i].icon;
	return NULL;
}

static double luminance(unsigned r, unsigned g, unsigned b)
{
	return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

/*
 * An icon of one gray (what themes draw at the small sizes: a page, a
 * terminal's prompt) as dark as a dark palette's face is lost on it: its
 * grays turned over, the dark light and the light dark, so that it shows and
 * keeps its drawing. Icons in color, or light enough, are kept.
 */
static WMPixmap *readableOnFace(WMScreen *scr, WMPixmap *pix)
{
	RColor face = WMGetRColorFromColor(scr->gray), text = WMGetRColorFromColor(scr->text);
	RImage *img = pix ? pix->image : NULL, *copy;
	double faceL = luminance(face.red, face.green, face.blue), sum = 0;
	long opaque = 0, gray = 0, i, n;
	WMPixmap *out;

	if (img == NULL || img->format != RRGBAFormat || faceL >= luminance(text.red, text.green, text.blue))
		return pix;	/* a light palette: the outline of W_PaintIconOverBack does it */
	n = (long)img->width * img->height;
	for (i = 0; i < n; i++) {
		const unsigned char *d = img->data + i * 4;

		if (d[3] < 64)
			continue;
		opaque++;
		if (WMAX(d[0], WMAX(d[1], d[2])) - WMIN(d[0], WMIN(d[1], d[2])) < 48)
			gray++;	/* a gray, or nearly (a bluish one) */
		sum += luminance(d[0], d[1], d[2]);
	}
	if (opaque == 0 || gray * 100 < opaque * 90 || sum / opaque - faceL > 90)
		return pix;	/* in color, or light enough over the face */
	if ((copy = RCloneImage(img)) == NULL)
		return pix;
	/* light where it was dark and dark where it was light: its drawing kept (the gear on a page) */
	for (i = 0; i < n; i++) {
		unsigned char *d = copy->data + i * 4;

		d[0] = (unsigned char)(255 - d[0]);
		d[1] = (unsigned char)(255 - d[1]);
		d[2] = (unsigned char)(255 - d[2]);
	}
	out = WMCreatePixmapFromRImage(scr, copy, 0);
	WMSetPixmapOutlined(out, pix->outlined);
	if (out)
		out->inInk = pix->inInk;
	RReleaseImage(copy);
	if (out == NULL)
		return pix;
	WMReleasePixmap(pix);
	return out;
}

/* the icon of that name at size, kept by the screen until the theme changes; NULL: none */
static WMPixmap *namedIcon(WMScreen *scr, const char *name, int size)
{
	char key[256];
	void *pix = NULL, *k;

	if (scr->fileIcons == NULL)
		scr->fileIcons = WMCreateHashTable(WMStringHashCallbacks);
	{
		/* the palette's light or dark in the key: the icons of one are not the other's */
		RColor face = WMGetRColorFromColor(scr->gray), text = WMGetRColorFromColor(scr->text);

		snprintf(key, sizeof(key), "%d %s %d", size, name,
			 luminance(face.red, face.green, face.blue) < luminance(text.red, text.green, text.blue));
	}
	if (WMHashGetItemAndKey(scr->fileIcons, key, &pix, &k))
		return pix;
	pix = readableOnFace(scr, WMCreatePixmapFromIconName(scr, name, size));
	WMHashInsert(scr->fileIcons, key, pix);
	return pix;
}

/*
 * The icon name of a file of type at size: of a user folder's own
 * (folderIcon), its type's names (WMMimeTypeIconNames) and the generic one,
 * the one the theme in use draws at that size (WMChooseIconName), so that a
 * theme that has only some of them shows its own rather than its parent's
 */
static const char *typeIconName(WMScreen *scr, const char *type, const char *folderIcon, int size)
{
	WMArray *names;
	char *name, key[512];

	if (type == NULL)
		type = "application/octet-stream";
	if (scr->fileIconNames == NULL)
		scr->fileIconNames = WMCreateHashTable(WMStringHashCallbacks);
	snprintf(key, sizeof(key), "%d %s %s", size, type, folderIcon ? folderIcon : "");
	if ((name = WMHashGet(scr->fileIconNames, key)) != NULL)
		return name;
	names = WMMimeTypeIconNames(type);
	if (folderIcon)
		WMInsertInArray(names, 0, wstrdup(folderIcon));
	WMAddToArray(names, wstrdup(strcmp(type, "inode/directory") == 0 ? "folder" : "text-x-generic"));
	name = WMChooseIconName(names, size, 1);
	WMFreeArray(names);
	if (name == NULL)
		name = wstrdup(strcmp(type, "inode/directory") == 0 ? "folder" : "text-x-generic");
	WMHashInsert(scr->fileIconNames, key, name);
	return name;
}

/* the icon of a file of type at size: a user folder's own (folderIcon), else its type's, as the theme has them */
static WMPixmap *fileIcon(WMScreen *scr, const char *type, const char *folderIcon, int size)
{
	return namedIcon(scr, typeIconName(scr, type, folderIcon, size), size);
}

/* a row of the columns keeps in its clientData a user folder's icon name or its type */
static Bool isUserFolderIcon(const void *data)
{
	size_t i;

	if (data && strcmp(data, "user-home") == 0)
		return True;
	for (i = 0; i < USER_FOLDERS; i++)
		if (data == userFolders[i].icon)
			return True;
	return False;
}

/* what a type is, for the Type column: its comment, else the type itself */
static const char *typeText(const char *type)
{
	const char *comment;

	if (type == NULL)
		return _("File");
	if (strcmp(type, "inode/directory") == 0)
		return _("Folder");
	comment = WMMimeTypeComment(type);
	return comment ? comment : type;
}

/* names, the name field and the buttons: easier to read than the system font */
static WMFont *panelFont(WMScreen *scr)
{
	if (scr->filePanelFont == NULL)
		scr->filePanelFont = WMDefaultLargeSystemFont(scr);
	return scr->filePanelFont ? scr->filePanelFont : scr->normalFont;
}

static unsigned short rowHeight(WMScreen *scr)
{
	return (unsigned short)WMAX(ROW_MIN_HEIGHT, (int)WMFontHeight(panelFont(scr)) + ROW_PAD);
}

/*
 * File names are bytes: those that are not UTF-8 (old Latin-1 names) are
 * shown with each such byte as the Latin-1 character, instead of U+FFFD.
 * Only the display changes; the name the panel returns keeps its bytes.
 */
static char *displayName(const char *name)
{
	size_t len = strlen(name), i = 0, o = 0;
	char *out = wmalloc(len * 2 + 1);

	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(name + i, len - i, &cp);
		Bool real = n == 3 && (unsigned char)name[i] == 0xEF && (unsigned char)name[i + 1] == 0xBF &&
			(unsigned char)name[i + 2] == 0xBD;

		if (n <= 0)
			break;
		if (cp == 0xFFFD && !real) {
			/* an invalid byte: the Latin-1 character with that code */
			o += (size_t)wutf8_encode((unsigned char)name[i], out + o);
			i++;
			continue;
		}
		memcpy(out + o, name + i, (size_t)n);
		o += (size_t)n;
		i += (size_t)n;
	}
	out[o] = 0;
	return out;
}

/*
 * What is chosen, as the GTK 4 themes show it in lists and grids: the
 * selection color of the theme a quarter over the background, the text in
 * its own color (not the selection's text color over the full selection
 * color). The same rule whatever the theme, light or dark, and its colors.
 */
static uint32_t selectionTint(WMScreen *scr, WMColor *back)
{
	RColor s = WMGetRColorFromColor(scr->selected), b = WMGetRColorFromColor(back);
	unsigned r = (s.red + 3u * b.red + 2) / 4, g = (s.green + 3u * b.green + 2) / 4;
	unsigned bl = (s.blue + 3u * b.blue + 2) / 4;

	return 0xff000000u | (r << 16) | (g << 8) | bl;
}

/* the folder a drag would go into: the selection's own color, stronger than the tint of the chosen ones */
static uint32_t dropTint(WMScreen *scr)
{
	return W_ColorToPixel(scr->selected) | 0xff000000u;
}

/* a rectangle with round corners of radius r, smooth at any scale */
static void paintRoundRect(WMPainter *p, uint32_t color, int x, int y, int w, int h, int r)
{
	r = WMIN(r, WMIN(w, h) / 2);
	if (r <= 0) {
		W_PaintSetRect(p, x, y, (unsigned)WMAX(0, w), (unsigned)WMAX(0, h), color);
		return;
	}
	W_PaintSetRect(p, x + r, y, (unsigned)(w - 2 * r), (unsigned)h, color);
	W_PaintSetRect(p, x, y + r, (unsigned)r, (unsigned)(h - 2 * r), color);
	W_PaintSetRect(p, x + w - r, y + r, (unsigned)r, (unsigned)(h - 2 * r), color);
	/* the corners: discs whose quarters outside the rectangles are the round */
	W_PaintCapsule(p, color, x + r, y + r, x + r, y + r, r);
	W_PaintCapsule(p, color, x + w - r, y + r, x + w - r, y + r, r);
	W_PaintCapsule(p, color, x + r, y + h - r, x + r, y + h - r, r);
	W_PaintCapsule(p, color, x + w - r, y + h - r, x + w - r, y + h - r, r);
}

/* rows: icon, name and, for directories, the branch arrow */
static WMFilePanel *panelOfList(WMView *view, int *column);
static char *directoryOfColumn(WMBrowser *bPtr, int column);
static char *joinPath(const char *dir, const char *name);
static void paintName(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *name);

static void paintFileItem(WMList *lPtr, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(lPtr);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	int tx = x + CELL_INSET, width;
	WMPixmap *icon;

	if (state & WLDSSelected) {
		/* over the list's own selection: the tint, the text in the color of the text */
		WMView *view = WMWidgetView(lPtr);

		W_PaintSetRect(p, x, y, (unsigned)w, (unsigned)h, W_ColorToPixel(view->backColor));
		paintRoundRect(p, selectionTint(scr, view->backColor), x + SEL_INSET_X, y + SEL_INSET_Y, w - 2 * SEL_INSET_X, h - 2 * SEL_INSET_Y, SEL_RADIUS);
		state &= ~WLDSSelected;
	}
	{
		WMListItem *item = WMGetListItem(lPtr, index);
		const char *kind = item ? item->clientData : NULL;

		if (item && kind == NULL && !(state & WLDSIsBranch)) {
			/* its first bytes read now that it is shown */
			int column = 0;
			WMFilePanel *panel = panelOfList(WMWidgetView(lPtr), &column);

			if (panel) {
				char *dir = directoryOfColumn(panel->browser, column), *full = joinPath(dir, item->text);

				item->clientData = (void *)(kind = typeOfFile(full));
				wfree(full);
				wfree(dir);
			}
		}

		if (isUserFolderIcon(kind))
			icon = fileIcon(scr, "inode/directory", kind, ICON_SIZE);
		else
			icon = fileIcon(scr, kind ? kind : (state & WLDSIsBranch) ? "inode/directory" : NULL, NULL,
					ICON_SIZE);
	}
	{
		if (icon)
			W_PaintIconOverBack(scr, p, icon, NULL, WMWidgetView(lPtr)->backColor, FILE_ICON_OUTLINE,
					    x + CELL_INSET, y + (h - ICON_SIZE) / 2);
		tx += ICON_SIZE + W_IMAGE_GAP;
	}
	width = x + w - tx - CELL_INSET;
	if (state & WLDSIsBranch) {
		width -= W_BRANCH_ARROW_SIZE + CELL_INSET + W_ListLineRoom(lPtr);
		W_PaintBranchArrow(p, W_ListItemTextColor(scr, state & ~WLDSDisabled),
				   x + w - W_BRANCH_ARROW_SIZE - CELL_INSET - W_ListLineRoom(lPtr), y + (h - W_BRANCH_ARROW_SIZE) / 2);
	}
	if (text) {
		char *shown = displayName(text);

		WMPainterPushClip(p, tx, y, (unsigned)WMAX(1, width), (unsigned)h);
		paintName(p, panelFont(scr), W_ListItemTextColor(scr, state),
			  tx, y + (h - (int)WMFontHeight(panelFont(scr))) / 2, width, shown);
		WMPainterPopClip(p);
		wfree(shown);
	}
	if (state & WLDSFocused)
		W_PaintFocusRect(p, x, y, (unsigned)w, (unsigned)h);
}

/* --- browser delegate ------------------------------------------------- */

static char *directoryOfColumn(WMBrowser *bPtr, int column)
{
	char *path = WMGetBrowserPathToColumn(bPtr, column - 1);

	if (path == NULL || *path == 0) {
		wfree(path);
		return wstrdup("/");
	}
	return path;
}

static void registerPanel(WMFilePanel *panel);
static void acceptDrops(WMView *view);
static WMDragSourceProcs fileDragProcs;
static void listContextEvents(WMEvent *event, void *data);

/* an entry of a folder as the panel offers it */
typedef struct {
	char *name;	/* the bytes of the file system */
	char *shown;	/* displayName */
	Bool isDir;
	Bool marked;	/* chosen in the folder view */
	off_t size;
	time_t mtime;
	Bool typeAsked;	/* its type, by what it holds, is being read on its server */
	long items;	/* a folder's entries, counted when shown (ITEMS_UNKNOWN, ITEMS_ASKED: not yet; -2 not readable) */
	const char *type;	/* its MIME type; NULL: its first bytes not read yet (entryType) */
	const char *folderIcon;	/* the home's or a user folder's icon name, else NULL */
	int groupRank;	/* the order of its group, then group (when grouped) */
	const char *group;	/* the title of its group when it is a text of its own (a type, a letter) */
	int emblems;	/* EMBLEM_LINK...: worked out when first painted (-1: not yet) */
	Bool statted;	/* size and mtime known (readdir said what it is; stat when shown, sorted by, or later) */
	WMPixmap *thumb;	/* its thumbnail at thumbSize, in the grid (NULL: its icon) */
	int thumbSize;	/* minus the size: asked, none yet (not asked again before it is made) */
} FileEntry;

/* the small marks over an icon: what it is, what the person may do with it */
enum { EMBLEM_LINK = 1, EMBLEM_UNREADABLE = 2, EMBLEM_READONLY = 4 };

static void freeEntry(void *data)
{
	FileEntry *e = data;

	wfree(e->name);
	wfree(e->shown);
	if (e->thumb)
		WMReleasePixmap(e->thumb);
	wfree(e);
}

static int compareEntries(const void *a, const void *b)
{
	const FileEntry *x = *(const FileEntry *const *)a, *y = *(const FileEntry *const *)b;

	return strcmp(x->name, y->name);
}

static char *joinPath(const char *dir, const char *name)
{
	return wstrprintf("%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
}

/* the mode readdir's d_type says (0: it does not: a link, unknown) */
static mode_t modeOfDType(int dtype)
{
#ifdef DT_DIR
	switch (dtype) {
	case DT_DIR:
		return S_IFDIR;
	case DT_REG:
		return S_IFREG;
	case DT_FIFO:
		return S_IFIFO;
	case DT_SOCK:
		return S_IFSOCK;
	case DT_CHR:
		return S_IFCHR;
	case DT_BLK:
		return S_IFBLK;
	default:
		break;
	}
#else
	(void)dtype;
#endif
	return 0;
}

/*
 * The entry of name in path as the panel shows it; NULL when it does not
 * (hidden, not of the types asked). dtype: readdir's d_type (-1 not
 * known): what it is without a stat, its size and date later (statEntry)
 */
static FileEntry *makeEntry(WMFilePanel *panel, const char *path, const char *name, int dtype)
{
	char *full;
	FileEntry *e;
	Bool isDir, statted;
	struct stat st;
	mode_t mode = modeOfDType(dtype);

	if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return NULL;
	if (name[0] == '.' && !panel->flags.showAllFiles && !panel->flags.throughHidden)
		return NULL;
	full = joinPath(path, name);
	memset(&st, 0, sizeof(st));
	statted = mode == 0;
	if (statted) {
		if (stat(full, &st) != 0 && lstat(full, &st) != 0)
			memset(&st, 0, sizeof(st));	/* gone meanwhile */
		mode = st.st_mode;
	}
	isDir = S_ISDIR(mode);
	if (!isDir && !hasAllowedType(panel, name)) {
		wfree(full);
		return NULL;
	}
	e = wmalloc(sizeof(FileEntry));
	e->type = typeByMode(name, mode);
	e->folderIcon = isDir ? userFolderIcon(full) : NULL;
	wfree(full);
	e->name = wstrdup(name);
	e->shown = displayName(name);
	e->isDir = isDir;
	e->size = st.st_size;
	e->mtime = st.st_mtime;
	e->statted = statted;
	e->items = ITEMS_UNKNOWN;
	e->typeAsked = False;
	e->emblems = -1;
	return e;
}

/* the size and date of an entry of the folder viewed, when not known yet */
static void statEntry(WMFilePanel *panel, FileEntry *e)
{
	char *full;
	struct stat st;

	if (e->statted || panel->gridDir == NULL)
		return;
	e->statted = True;
	full = joinPath(panel->gridDir, e->name);
	if (stat(full, &st) == 0 || lstat(full, &st) == 0) {
		e->size = st.st_size;
		e->mtime = st.st_mtime;
	}
	wfree(full);
}

/* are all the entries of the folder viewed statted */
static Bool allStatted(WMFilePanel *panel)
{
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;

	for (i = 0; i < n; i++)
		if (!((FileEntry *)WMGetFromArray(panel->gridEntries, i))->statted)
			return False;
	return True;
}

static void statAll(WMFilePanel *panel)
{
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;

	for (i = 0; i < n; i++)
		statEntry(panel, WMGetFromArray(panel->gridEntries, i));
}

static void updateStatus(WMFilePanel *panel);

/* the entries not statted yet, a few milliseconds at a time between the events; the status line when done */
static void statRest(void *data)
{
	WMFilePanel *panel = data;
	long start = wgetmilliseconds();
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;

	panel->statHandler = NULL;
	for (i = 0; i < n; i++) {
		FileEntry *e = WMGetFromArray(panel->gridEntries, i);

		if (e->statted)
			continue;
		if (wgetmilliseconds() - start > COUNT_BUDGET_MS) {
			panel->statHandler = WMAddIdleHandler(statRest, panel);
			return;
		}
		statEntry(panel, e);
	}
	updateStatus(panel);
}

static void statLater(WMFilePanel *panel)
{
	if (panel->statHandler == NULL && !allStatted(panel))
		panel->statHandler = WMAddIdleHandler(statRest, panel);
}

/*
 * The folders read last, so that the views of one folder read it once (the
 * column of the browser, then the list or the grid of the same folder):
 * kept while the folder has not changed and for a moment only, the
 * entries of each panel its own (its hidden files, its types)
 */
typedef struct {
	char *path;
	WMFilePanel *panel;
	Bool hidden;
	struct timespec mtime;	/* of the folder */
	long long readAt;	/* wgetmilliseconds */
	WMArray *entries;
} ReadFolder;

static ReadFolder readFolders[READ_CACHE];

static void freshFromServer(WMFilePanel *panel, const char *dir);
static void typesLater(WMFilePanel *panel);
static void goTo(WMFilePanel *panel, const char *path, const char *chosen);
static void forgetDevice(WMFilePanel *panel);
static Bool hasListing(WMFilePanel *panel, const char *dir);
static void reloadListed(WMFilePanel *panel);
static void stopOpening(WMFilePanel *panel);
static void selectByName(WMFilePanel *panel, const char *dir, const char *name);
static void errorAlert(WMFilePanel *panel, const char *fmt, const char *a, const char *b);
static Bool onServer(const char *path);
static int sameText(const void *item, const void *cdata);

static void forgetRead(ReadFolder *r)
{
	wfree(r->path);
	if (r->entries)
		WMFreeArray(r->entries);
	memset(r, 0, sizeof(*r));
}

/* every folder read forgotten: read again (F5, a change seen, an operation of the panel) */
static void forgetReadFolders(void)
{
	int i;

	for (i = 0; i < READ_CACHE; i++)
		forgetRead(&readFolders[i]);
}

static FileEntry *copyEntry(const FileEntry *e)
{
	FileEntry *c = wmalloc(sizeof(FileEntry));

	*c = *e;
	c->name = wstrdup(e->name);
	c->shown = wstrdup(e->shown);
	c->marked = False;
	c->group = NULL;	/* given again when sorted */
	c->thumb = NULL;
	c->thumbSize = 0;
	c->groupRank = 0;
	return c;
}

static WMArray *copyEntries(WMArray *entries)
{
	WMArray *out = WMCreateArrayWithDestructor((int)WMGetArrayItemCount(entries) + 1, freeEntry);
	WMArrayIterator iter;
	FileEntry *e;

	WM_ITERATE_ARRAY(entries, e, iter)
		WMAddToArray(out, copyEntry(e));
	return out;
}

/* the entries of dir (a folder of a server) are known, as they were told */
static Bool hasListing(WMFilePanel *panel, const char *dir)
{
	return panel->listing && panel->listingDir && dir && strcmp(panel->listingDir, dir) == 0;
}

/* the entries of the listing the panel shows, sorted by name: nothing asked */
static WMArray *listedEntries(WMFilePanel *panel)
{
	WMArray *entries = WMCreateArrayWithDestructor((int)WMGetArrayItemCount(panel->listing) + 1, freeEntry);
	WMArrayIterator iter;
	char *text;

	WM_ITERATE_ARRAY(panel->listing, text, iter) {
		unsigned long mode;
		long long size, mtime;
		int may;
		char *name = W_RemoteListed(text, &mode, &size, &mtime, &may);
		FileEntry *e;

		if (name == NULL)
			continue;
		if ((name[0] == '.' && !panel->flags.showAllFiles && !panel->flags.throughHidden) ||
		    (!S_ISDIR((mode_t)mode) && !hasAllowedType(panel, name))) {
			wfree(name);
			continue;
		}
		e = wmalloc(sizeof(FileEntry));
		e->type = typeByMode(name, mode ? (mode_t)mode : S_IFREG);
		e->name = name;
		e->shown = displayName(name);
		e->isDir = S_ISDIR((mode_t)mode);
		e->size = (off_t)size;
		e->mtime = (time_t)mtime;
		e->statted = True;
		e->items = ITEMS_UNKNOWN;
		e->emblems = (may & 1 ? EMBLEM_LINK : 0) | (may & 2 ? EMBLEM_UNREADABLE : 0) | (may & 4 ? EMBLEM_READONLY : 0);
		WMAddToArray(entries, e);
	}
	WMSortArray(entries, compareEntries);
	return entries;
}

static void dropListing(WMFilePanel *panel)
{
	if (panel->listing)
		WMFreeArray(panel->listing);
	panel->listing = NULL;
	wfree(panel->listingDir);
	panel->listingDir = NULL;
}

/* what was being told of a folder, now all of it: the listing of dir */
static void takeListing(WMFilePanel *panel, const char *dir)
{
	char *own = wstrdup(dir);

	dropListing(panel);
	panel->listing = panel->listingComing;
	panel->listingComing = NULL;
	panel->listingDir = own;
}

/* a listing about to be told */
static void newListing(WMFilePanel *panel)
{
	if (panel->listingComing)
		WMFreeArray(panel->listingComing);
	panel->listingComing = WMCreateArrayWithDestructor(64, wfree);
}

/* what is known of the entries (items, types) of old given to those that are the same still */
static void keepKnown(WMFilePanel *panel, WMArray *old)
{
	int i, n = (int)WMGetArrayItemCount(old), count = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;

	WMSortArray(old, compareEntries);
	for (i = 0; i < count; i++) {
		FileEntry *e = WMGetFromArray(panel->gridEntries, i), *was = NULL;
		int lo = 0, hi = n - 1, mid, order;

		while (lo <= hi && was == NULL) {
			mid = (lo + hi) / 2;
			order = strcmp(((FileEntry *)WMGetFromArray(old, mid))->name, e->name);
			if (order == 0)
				was = WMGetFromArray(old, mid);
			else if (order < 0)
				lo = mid + 1;
			else
				hi = mid - 1;
		}
		if (was == NULL || e->mtime != was->mtime || e->size != was->size || e->isDir != was->isDir)
			continue;
		e->items = was->items;
		if (e->type == NULL) {
			e->type = was->type;
			e->typeAsked = was->typeAsked;
		}
	}
}

/* the entries of a folder the panel shows, sorted by name; NULL when it cannot be read */
static WMArray *readEntries(WMFilePanel *panel, const char *path)
{
	DIR *dir;
	struct dirent *ent;
	WMArray *entries;
	struct stat st;
	long long now = wgetmilliseconds();
	int i, oldest = 0;
	Bool hidden = panel->flags.showAllFiles || panel->flags.throughHidden;

	if (stat(path, &st) != 0)
		return NULL;
	for (i = 0; i < READ_CACHE; i++) {
		ReadFolder *r = &readFolders[i];

		if (r->path && r->panel == panel && r->hidden == hidden && strcmp(r->path, path) == 0 &&
		    r->mtime.tv_sec == st.st_mtim.tv_sec && r->mtime.tv_nsec == st.st_mtim.tv_nsec &&
		    now - r->readAt < READ_CACHE_MS)
			return copyEntries(r->entries);
		if (readFolders[i].readAt < readFolders[oldest].readAt)
			oldest = i;
	}
	if ((dir = opendir(path)) == NULL)
		return NULL;
	entries = WMCreateArrayWithDestructor(32, freeEntry);
	while ((ent = readdir(dir)) != NULL) {
#ifdef DT_DIR
		FileEntry *e = makeEntry(panel, path, ent->d_name, ent->d_type);
#else
		FileEntry *e = makeEntry(panel, path, ent->d_name, -1);
#endif

		if (e)
			WMAddToArray(entries, e);
	}
	closedir(dir);
	WMSortArray(entries, compareEntries);
	{
		ReadFolder *r = &readFolders[oldest];

		forgetRead(r);
		r->path = wstrdup(path);
		r->panel = panel;
		r->hidden = hidden;
		r->mtime = st.st_mtim;
		r->readAt = now;
		r->entries = copyEntries(entries);
	}
	return entries;
}

/*
 * A folder of a server gone into: read from the server, not from what its
 * mount keeps. Not those above it nor the one viewed: they are read again
 * when gone into, when asked (F5) or when the server tells they changed.
 */
static void freshFromServer(WMFilePanel *panel, const char *dir)
{
	char *mount = W_RemoteMountOf(dir);
	size_t n = strlen(dir);

	if (mount == NULL)
		return;
	if (hasListing(panel, dir)) {
		/* told by the server, for this */
	} else if (panel->watchDir == NULL || strncmp(panel->watchDir, dir, n) != 0 ||
	    (panel->flags.grid ? panel->watchDir[n] != 0 : panel->watchDir[n] != 0 && panel->watchDir[n] != '/')) {
		W_RemoteForget(dir);
		forgetReadFolders();
	}
	wfree(mount);
}

static void fillColumn(WMBrowserDelegate *self, WMBrowser *bPtr, int column, WMList *list)
{
	WMFilePanel *panel = self->data;
	char *path = directoryOfColumn(bPtr, column);
	WMArray *entries;
	WMArrayIterator iter;
	FileEntry *e;

	if (!panel->flags.grid)
		freshFromServer(panel, path);
	entries = readEntries(panel, path);

	if (entries == NULL) {
		wsyserror("could not read directory %s", path);
		wfree(path);
		return;
	}
	WM_ITERATE_ARRAY(entries, e, iter) {
		WMListItem *item = WMInsertBrowserItem(bPtr, column, -1, e->name, e->isDir);

		/* for paintFileItem: types and icon names are kept for good; a type its name does not
		 * say (NULL) found when its row is painted, not for every file of the folder now */
		if (item)
			item->clientData = (void *)(e->folderIcon ? e->folderIcon : e->type);
	}
	WMFreeArray(entries);
	WMSortBrowserColumnWithComparer(bPtr, column, compareNames);
	wfree(path);
	WMSetListUserDrawProc(list, paintFileItem);
	registerPanel(panel);
	if (!WMWidgetView(list)->flags.draggable) {
		WMSetViewDraggable(WMWidgetView(list), &fileDragProcs, NULL);
		acceptDrops(WMWidgetView(list));
		WMCreateEventHandler(WMWidgetView(list), ButtonPressMask, listContextEvents, panel);
	}
	WMSetListUserDrawItemHeight(list, rowHeight(WMWidgetScreen(bPtr)));
}

/* --- dragging files out of the panel ----------------------------------------- */

/*
 * The selected entries of a column can be dragged, to another program too
 * (the compositor carries the drag on): text/uri-list (file:// URIs, as
 * file managers give them) and their paths as text.
 */
static WMArray *allPanels;	/* WMFilePanel*: those made, for the drags between them */

static void registerPanel(WMFilePanel *panel)
{
	if (allPanels == NULL)
		allPanels = WMCreateArray(4);
	if (WMFindInArray(allPanels, NULL, panel) == WM_NOTFOUND)
		WMAddToArray(allPanels, panel);
}

static void unregisterPanel(WMFilePanel *panel)
{
	if (allPanels)
		WMRemoveFromArray(allPanels, panel);
}

/* the panel and column of a list being dragged */
static WMFilePanel *panelOfList(WMView *view, int *column)
{
	int i, c;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *panel = WMGetFromArray(allPanels, i);

		for (c = 0; c < WMGetBrowserNumberOfColumns(panel->browser); c++) {
			WMList *list = WMGetBrowserListInColumn(panel->browser, c);

			if (list && WMWidgetView(list) == view) {
				*column = c;
				return panel;
			}
		}
	}
	return NULL;
}

static WMArray *dragTypes(WMView *self)
{
	WMArray *types = WMCreateArrayWithDestructor(2, wfree);

	(void)self;
	WMAddToArray(types, wstrdup("text/uri-list"));
	WMAddToArray(types, wstrdup("text/plain;charset=utf-8"));
	return types;
}

static WMDragOperationType dragOperation(WMView *self)
{
	(void)self;
	return WDOperationCopy;
}

static WMArray *chosenPaths(WMFilePanel *panel);
static void openInManager(WMFilePanel *panel);

/* the panel whose folder view is view */
static WMFilePanel *panelOfView(WMView *view)
{
	int i;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++)
		if (((WMFilePanel *)WMGetFromArray(allPanels, i))->gridView == view)
			return WMGetFromArray(allPanels, i);
	return NULL;
}

/* the paths dragged: the rows chosen in a column of the browser, or the entries of the folder view */
static WMArray *draggedPaths(WMView *view)
{
	int column = 0;
	WMFilePanel *panel = panelOfList(view, &column);
	WMArray *paths;

	if (panel == NULL) {
		panel = panelOfView(view);
		return panel ? chosenPaths(panel) : NULL;
	}
	paths = WMCreateArrayWithDestructor(4, wfree);
	{
		WMArray *items = WMGetListSelectedItems(WMGetBrowserListInColumn(panel->browser, column));
		char *dir = directoryOfColumn(panel->browser, column);
		WMArrayIterator iter;
		WMListItem *item;

		WM_ITERATE_ARRAY(items, item, iter)
			WMAddToArray(paths, wstrprintf("%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", item->text));
		wfree(dir);
	}
	return paths;
}

static WMData *dragData(WMView *self, char *type)
{
	WMArray *paths = draggedPaths(self);
	WMArrayIterator iter;
	char *full, *out = wstrdup("");
	size_t len = 0;
	Bool uris = strcmp(type, "text/uri-list") == 0;
	WMData *data;

	if (paths == NULL) {
		wfree(out);
		return NULL;
	}
	WM_ITERATE_ARRAY(paths, full, iter) {
		if (uris) {
			char *uri = wfileuri(full);
			size_t n = strlen(uri);

			out = wrealloc(out, len + n + 3);
			memcpy(out + len, uri, n);
			memcpy(out + len + n, "\r\n", 3);
			len += n + 2;
			wfree(uri);
		} else {
			out = wrealloc(out, len + strlen(full) + 2);
			if (len > 0)
				out[len++] = '\n';
			strcpy(out + len, full);
			len += strlen(full);
		}
	}
	WMFreeArray(paths);
	data = WMCreateDataWithBytes(out, len);
	wfree(out);
	return data;
}

/* an image of the premultiplied ARGB pixels a painter drew: new */
static RImage *imageOfPixels(const uint32_t *pixels, int w, int h)
{
	RImage *img = RCreateImage((unsigned)w, (unsigned)h, True);
	int i;

	for (i = 0; img && i < w * h; i++) {
		uint32_t px = pixels[i];
		unsigned al = px >> 24;
		unsigned char *d = img->data + (size_t)i * 4;

		d[0] = (unsigned char)(al ? ((px >> 16) & 0xff) * 255 / al : 0);
		d[1] = (unsigned char)(al ? ((px >> 8) & 0xff) * 255 / al : 0);
		d[2] = (unsigned char)(al ? (px & 0xff) * 255 / al : 0);
		d[3] = (unsigned char)al;
	}
	return img;
}

static void paintElided(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int maxW, const char *s);
static char *countText(int n, const char *one, const char *many);
static const char *userFolderIcon(const char *path);
static const char *baseName(const char *path);

/*
 * What follows the pointer: a card in the tint of the chosen entries with
 * the icon of the first one taken and its name, or how many they are.
 */
static void dragBegan(WMView *self, WMPoint *point)
{
	WMScreen *scr = self->screen;
	WMArray *paths = draggedPaths(self);
	WMFont *font = panelFont(scr);
	WMPixmap *icon, *card;
	const char *first, *type;
	char *label;
	int n, textW, w, h, fh = (int)WMFontHeight(font);
	uint32_t *pixels;
	WMPainter *p;
	RImage *img;

	(void)point;
	if (paths == NULL || (n = (int)WMGetArrayItemCount(paths)) == 0) {
		if (paths)
			WMFreeArray(paths);
		return;
	}
	first = WMGetFromArray(paths, 0);
	type = typeOfFile(first);
	icon = fileIcon(scr, type, isDirectory(first) ? userFolderIcon(first) : NULL, DRAG_ICON);
	label = n == 1 ? displayName(baseName(first)) : countText(n, N_("1 item"), N_("%d items"));
	WMFreeArray(paths);
	textW = WMWidthOfString(font, label, (int)strlen(label));
	w = WMIN(DRAG_CARD_MAX_W, WMAX(DRAG_ICON, textW) + 2 * DRAG_CARD_PAD);
	h = DRAG_CARD_PAD + DRAG_ICON + GRID_NAME_GAP + fh + DRAG_CARD_PAD;
	pixels = wmalloc((size_t)w * (size_t)h * 4);	/* zeroed: transparent */
	p = WMCreateImagePainter(scr, pixels, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	if (p) {
		int tw = WMIN(textW, w - 2 * DRAG_CARD_PAD);

		paintRoundRect(p, selectionTint(scr, scr->base), 0, 0, w, h, GRID_SEL_RADIUS);
		if (icon) {
			WMSize is = WMGetPixmapSize(icon);

			WMPaintPixmap(p, icon, (w - (int)is.width) / 2, DRAG_CARD_PAD + (DRAG_ICON - (int)is.height) / 2);
		}
		paintElided(p, font, scr->text, (w - tw) / 2, DRAG_CARD_PAD + DRAG_ICON + GRID_NAME_GAP, tw, label);
		WMDestroyPainter(p);
	}
	img = imageOfPixels(pixels, w, h);
	wfree(pixels);
	wfree(label);
	card = img ? WMCreatePixmapFromRImage(scr, img, 0) : NULL;
	if (img)
		RReleaseImage(img);
	if (card) {
		WMSetViewDragImage(self, card);
		WMReleasePixmap(card);
	}
}

static WMDragSourceProcs fileDragProcs = {
	dragTypes, dragOperation, NULL, NULL, dragBegan, NULL, dragData,
};

/* --- what is dropped on the panel ----------------------------------------------- */

/*
 * Files dropped on a folder of the view, or on the view (its folder):
 * moved or copied there, as the menu that opens at the drop asks (the
 * other pane of a split window, another window of the program).
 */
static char *transfer(WMFilePanel *panel, WMArray *paths, const char *dir, Bool move);
static void reloadPanel(WMFilePanel *panel);
static char *parentOf(const char *path);

static WMArray *dropDataTypes(WMView *self, WMDragOperationType request, WMArray *sourceTypes)
{
	WMArray *types = WMCreateArrayWithDestructor(1, wfree);

	(void)self;
	(void)request;
	(void)sourceTypes;
	WMAddToArray(types, wstrdup("text/uri-list"));
	return types;
}

static int gridEntryAt(WMFilePanel *panel, int x, int y);
static FileEntry *entryAt(WMFilePanel *panel, int i);

/* the folder of the view under a drag, shown as the one it would go into (NULL: the view's own) */
static void showDropTarget(WMFilePanel *panel, FileEntry *target)
{
	if (panel->dropTarget != target) {
		panel->dropTarget = target;
		W_InvalidateView(panel->gridView);
	}
}

static WMDragOperationType dropOperation(WMView *self, WMDragOperationType request, WMArray *sourceTypes)
{
	WMFilePanel *panel = panelOfView(self);

	(void)sourceTypes;
	if (panel) {
		WMPoint at = WMGetDragLocationInView(self);
		int i = gridEntryAt(panel, at.x, at.y);

		showDropTarget(panel, i >= 0 && entryAt(panel, i)->isDir && !entryAt(panel, i)->marked ? entryAt(panel, i) : NULL);
	}
	return request == WDOperationNone ? WDOperationNone : WDOperationCopy;	/* the menu asks which */
}

static void dropConcluded(WMView *self)
{
	WMFilePanel *panel = panelOfView(self);

	if (panel)
		showDropTarget(panel, NULL);
}

/* the paths of a text/uri-list (file:// URIs only): new */
static WMArray *pathsOfURIList(WMData *data)
{
	WMArray *paths = WMCreateArrayWithDestructor(4, wfree);
	unsigned len = data ? WMGetDataLength(data) : 0;
	char *text = wmalloc(len + 1), *line, *save = NULL;

	if (len)
		memcpy(text, WMDataBytes(data), len);
	text[len] = 0;
	for (line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
		char *path = line[0] == '#' ? NULL : wpathfromfileuri(line);

		if (path)
			WMAddToArray(paths, path);
	}
	wfree(text);
	return paths;
}

/* every panel showing a folder again: what was moved left one and came into another */
static void reloadPanels(void)
{
	int i;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);

		if (WMWidgetIsMapped(p->win))
			reloadPanel(p);
	}
}

enum { DROP_MOVE, DROP_COPY, DROP_LINK, DROP_NEW_FOLDER };

static char *askName(WMFilePanel *panel, const char *title, const char *prompt, const char *initial);
static char *freshName(const char *dir, const char *base);
static void errorAlert(WMFilePanel *panel, const char *fmt, const char *a, const char *b);
static void trashChanged(void);
static const char *baseName(const char *path);

/* links in dir to each path (a free name when one is taken) */
static void undoBegin(const char *title);
static void undoRecord(int kind, const char *a, const char *b);
static void undoEnd(void);
enum { UNDO_MOVE, UNDO_TRASH, UNDO_CREATE };

static void linkInto(WMFilePanel *panel, WMArray *paths, const char *dir)
{
	WMArrayIterator iter;
	char *path;

	undoBegin(_("Link"));
	WM_ITERATE_ARRAY(paths, path, iter) {
		char *dest = joinPath(dir, baseName(path));
		struct stat st;

		if (lstat(dest, &st) == 0) {
			char *free = W_FileFreeName(dir, baseName(path), isDirectory(path));

			wfree(dest);
			dest = joinPath(dir, free);
			wfree(free);
		}
		if (symlink(path, dest) != 0)
			errorAlert(panel, _("Can not create %s: %s"), dest, strerror(errno));
		else
			undoRecord(UNDO_CREATE, dest, NULL);
		wfree(dest);
	}
	undoEnd();
}

/* what was dropped: moved, copied or linked where it was dropped, or moved to a new folder there */
static void finishDrop(WMFilePanel *panel, int how)
{
	WMArray *paths = panel->dropPaths;
	char *dir = panel->dropDir, *last = NULL;

	panel->dropPaths = NULL;
	panel->dropDir = NULL;
	if (paths && dir) {
		if (how == DROP_LINK) {
			linkInto(panel, paths, dir);
		} else if (how == DROP_NEW_FOLDER) {
			char *initial = freshName(dir, _("New Folder"));
			char *name = askName(panel, _("Move to New Folder"), _("Name of the new folder:"), initial);

			wfree(initial);
			if (name) {
				char *folder = joinPath(dir, name);

				undoBegin(_("Move to New Folder"));
				if (mkdir(folder, 0777) != 0) {
					errorAlert(panel, _("Can not create %s: %s"), folder, strerror(errno));
				} else {
					undoRecord(UNDO_CREATE, folder, NULL);
					last = transfer(panel, paths, folder, True);
				}
				undoEnd();
				wfree(folder);
				wfree(name);
			}
		} else {
			last = transfer(panel, paths, dir, how == DROP_MOVE);
		}
		wfree(last);
		reloadPanels();
	}
	if (paths)
		WMFreeArray(paths);
	wfree(dir);
}

static void dropMenuAction(WMWidget *w, void *data)
{
	finishDrop(data, (int)(intptr_t)WMGetMenuItemRepresentedObject((WMMenuItem *)w));
}

static void dropCancel(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	if (panel->dropPaths)
		WMFreeArray(panel->dropPaths);
	panel->dropPaths = NULL;
	wfree(panel->dropDir);
	panel->dropDir = NULL;
}

/*
 * Once the drag is over: with Shift moved, with Control copied, with both
 * linked, at once; else the menu at the drop asks (those keys beside its
 * entries).
 */
static void askDrop(void *data)
{
	WMFilePanel *panel = data;
	static const struct {
		const char *title, *icon, *shortcut;
		int how;
	} entries[] = {
		{ N_("Move Here"), "go-jump", "Shift", DROP_MOVE },
		{ N_("Copy Here"), "edit-copy", "Ctrl", DROP_COPY },
		{ N_("Link Here"), "insert-link", "Ctrl+Shift", DROP_LINK },
		{ N_("Move to New Folder..."), "folder-new", NULL, DROP_NEW_FOLDER },
	};
	unsigned mods = W_DragDropState(WMWidgetScreen(panel->win)) & (ShiftMask | ControlMask);
	WMMenuItem *item;
	size_t i;

	panel->dropHandler = NULL;
	if (mods == ShiftMask || mods == ControlMask || mods == (ShiftMask | ControlMask)) {
		finishDrop(panel, mods == ShiftMask ? DROP_MOVE : mods == ControlMask ? DROP_COPY : DROP_LINK);
		return;
	}
	if (panel->dropMenu == NULL)
		panel->dropMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
	WMRemoveAllMenuItems(panel->dropMenu);
	for (i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
		if (entries[i].how == DROP_NEW_FOLDER)
			WMAddMenuSeparator(panel->dropMenu);
		item = WMAddMenuItem(panel->dropMenu, _(entries[i].title), dropMenuAction, panel);
		WMSetMenuItemRepresentedObject(item, (void *)(intptr_t)entries[i].how);
		WMSetMenuItemIconName(panel->dropMenu, item, entries[i].icon);
		if (entries[i].shortcut)
			WMSetMenuItemShortcut(item, entries[i].shortcut);
	}
	WMAddMenuSeparator(panel->dropMenu);
	item = WMAddMenuItem(panel->dropMenu, _("Cancel"), dropCancel, panel);
	WMSetMenuItemIconName(panel->dropMenu, item, "process-stop");
	WMSetMenuItemShortcut(item, "Esc");
	WMPopUpMenuFromView(panel->dropMenu, WMWidgetView(panel->body), panel->dropX, panel->dropY);
}

static void dropped(WMView *self, WMArray *dropData, WMArray *operations, WMPoint *at)
{
	int column = 0;
	WMFilePanel *panel = panelOfList(self, &column);
	WMArray *paths;
	WMPoint root = WMGetViewScreenPosition(self);
	char *dir = NULL, *path;
	WMArrayIterator iter;
	Bool elsewhere = False;

	(void)operations;
	if (panel) {
		/* a column of the browser: the folder of the row under it, else the column's */
		WMList *list = WMGetBrowserListInColumn(panel->browser, column);
		int row = WMGetListRowAtY(list, at->y);
		/* the folder the column shows (not with the row chosen in it, as the path to the next one is) */
		char *columnDir = directoryOfColumn(panel->browser, column);
		WMListItem *item = row >= 0 ? WMGetListItem(list, row) : NULL;

		dir = item && item->isBranch ? joinPath(columnDir, item->text) : wstrdup(columnDir);
		wfree(columnDir);
	} else if ((panel = panelOfView(self)) != NULL && panel->gridDir) {
		int i = gridEntryAt(panel, at->x, at->y);

		dir = i >= 0 && entryAt(panel, i)->isDir ? joinPath(panel->gridDir, entryAt(panel, i)->name) :
			wstrdup(panel->gridDir);
	}
	if (panel == NULL || dir == NULL || WMGetArrayItemCount(dropData) == 0) {
		wfree(dir);
		return;
	}
	paths = pathsOfURIList(WMGetFromArray(dropData, 0));
	/* nothing to do when they all are there already, or one is dropped on itself */
	WM_ITERATE_ARRAY(paths, path, iter) {
		char *parent = parentOf(path);

		if (strcmp(path, dir) == 0 || W_FileIsInside(dir, path)) {
			elsewhere = False;
			wfree(parent);
			break;
		}
		if (strcmp(parent, dir) != 0)
			elsewhere = True;
		wfree(parent);
	}
	if (!elsewhere) {
		WMFreeArray(paths);
		wfree(dir);
		return;
	}
	if (panel->dropPaths)
		WMFreeArray(panel->dropPaths);
	wfree(panel->dropDir);
	panel->dropPaths = paths;
	panel->dropDir = dir;
	panel->dropX = root.x + at->x;
	panel->dropY = root.y + at->y;
	if (panel->dropHandler == NULL)
		panel->dropHandler = WMAddIdleHandler(askDrop, panel);
}

static WMDragDestinationProcs fileDropProcs = {
	NULL, dropDataTypes, dropOperation, NULL, dropped, dropConcluded
};

/* a view of the panel takes what is dropped on it */
static void acceptDrops(WMView *view)
{
	WMArray *types = WMCreateArrayWithDestructor(1, wfree);

	WMAddToArray(types, wstrdup("text/uri-list"));
	WMRegisterViewForDraggedTypes(view, types);
	WMFreeArray(types);
	WMSetViewDragDestinationProcs(view, &fileDropProcs);
}

static char *columnTitle(WMBrowserDelegate *self, WMBrowser *bPtr, int column)
{
	static char title[256];
	char *path = directoryOfColumn(bPtr, column), *slash;

	(void)self;
	slash = strrchr(path, '/');
	wstrlcpy(title, slash && slash[1] ? slash + 1 : "/", sizeof(title));
	wfree(path);
	return title;
}

/* --- helpers ---------------------------------------------------------- */

static char *currentDirectory(WMFilePanel *panel)
{
	char *path = WMGetBrowserPath(panel->browser);
	WMListItem *item;
	int col = WMGetBrowserNumberOfColumns(panel->browser) - 1;

	if (path == NULL || *path == 0) {
		wfree(path);
		return wstrdup("/");
	}
	/* a selected file: its directory */
	item = WMGetBrowserSelectedItemInColumn(panel->browser, col);
	if (item && !item->isBranch) {
		char *slash = strrchr(path, '/');

		if (slash == path)
			slash[1] = 0;
		else if (slash)
			*slash = 0;
	}
	return path;
}

/* the folder being looked at: the grid's, else the browser's */
static char *viewDirectory(WMFilePanel *panel)
{
	if (panel->flags.grid && panel->gridDir)
		return wstrdup(panel->gridDir);
	return currentDirectory(panel);
}

static void layout(WMFilePanel *panel);
static void noteDirectory(WMFilePanel *panel);
static void updateStatus(WMFilePanel *panel);
static void showZoom(WMFilePanel *panel);
static void rememberView(WMFilePanel *panel);
static void zoomBy(WMFilePanel *panel, int delta);

static void applyFolderView(WMFilePanel *panel, const char *dir, Bool first);
static void checkBookmarks(WMFilePanel *panel);
static void showTrashButton(WMFilePanel *panel);
static void watchViewed(WMFilePanel *panel);

static void showDirectory(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel), *shown;

	/* out of a search or the recent files: the columns again, as they were */
	if (panel->columnsAfter && panel->virtualPaths == NULL && !panel->applyingView) {
		panel->columnsAfter = False;
		panel->applyingView = True;
		WMSetFilePanelView(panel, WFPColumnView);
		panel->applyingView = False;
		wfree(dir);
		dir = viewDirectory(panel);
	}
	/* a file manager's window: the sort, the groups... this folder had; the window's first: the last view chosen */
	if (panel->flags.manager && !panel->applyingView && panel->virtualPaths == NULL &&
	    (panel->viewDir == NULL || strcmp(panel->viewDir, dir) != 0)) {
		Bool first = panel->viewDir == NULL;

		wfree(panel->viewDir);
		panel->viewDir = wstrdup(dir);
		applyFolderView(panel, dir, first);
		wfree(dir);
		dir = viewDirectory(panel);
	}
	shown = displayName(dir);

	wfree(panel->pathShown);
	panel->pathShown = wstrdup(dir);
	panel->pathHover = -1;
	W_InvalidateView(WMWidgetView(panel->pathLabel));
	if (panel->flags.manager) {
		/* the folder's name in the title bar */
		const char *slash = strrchr(shown, '/');
		const char *name = slash && slash[1] ? slash + 1 : shown;

		WMSetWindowTitle(panel->win, panel->virtualTitle ? panel->virtualTitle : name);
	}
	wfree(shown);
	wfree(dir);
	noteDirectory(panel);
	updateStatus(panel);
	showTrashButton(panel);
	watchViewed(panel);
	if (panel->tabs)
		W_InvalidateView(WMWidgetView(panel->tabBar));	/* its title: the folder's */
	if (panel->placesShown) {
		checkBookmarks(panel);
		W_InvalidateView(WMWidgetView(panel->placesArea));	/* the folder viewed chosen there */
	}
}

static void browserClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	int col = WMGetBrowserSelectedColumn(w);
	WMListItem *item = WMGetBrowserSelectedItemInColumn(w, col);

	panel->flags.menuForFolder = 0;
	showDirectory(panel);
	layout(panel);	/* a column more or less */
	if (item && (!item->isBranch || panel->flags.canChooseDirectories))
		WMSetTextFieldText(panel->fileField, item->text);
	else
		clearName(panel);
}

static void browserDoubleClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	int col = WMGetBrowserSelectedColumn(w);
	WMListItem *item = WMGetBrowserSelectedItemInColumn(w, col);

	if (item && !item->isBranch)
		WMFilePanelConfirm(panel);
}

/* completes the name field from the entries of the current directory */
static void completeName(WMFilePanel *panel)
{
	char *text = WMGetTextFieldText(panel->fileField);
	int col = WMGetBrowserNumberOfColumns(panel->browser) - 1;
	WMList *list;
	int i, n, len = (int)strlen(text);

	if (len == 0 || strchr(text, '/')) {
		wfree(text);
		return;
	}
	if (WMGetBrowserSelectedItemInColumn(panel->browser, col) &&
	    !WMGetBrowserSelectedItemInColumn(panel->browser, col)->isBranch && col > 0)
		col--;
	list = WMGetBrowserListInColumn(panel->browser, col);
	if (list == NULL) {
		wfree(text);
		return;
	}
	n = WMGetListNumberOfRows(list);
	for (i = 0; i < n; i++) {
		WMListItem *item = WMGetListItem(list, i);

		if (strncmp(item->text, text, (size_t)len) == 0) {
			WMSetListPosition(list, i);
			if ((int)strlen(item->text) > len) {
				WMSetTextFieldText(panel->fileField, item->text);
				WMSelectTextFieldRange(panel->fileField,
						       wmkrange(len, (int)strlen(item->text) - len));
			}
			break;
		}
	}
	wfree(text);
}

static void textChanged(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;

	(void)notif;
	if (panel->flags.autoCompletion)
		completeName(panel);
}

/* --- the folder view: a grid of icons, or a list of rows with columns ------------ */

/*
 * The browser is not shown: the entries of the folder viewed are, as a
 * grid of large icons or as a list of rows (name, size, type, date) under
 * column titles. A click on a title sorts by that column (again: the other
 * way), folders before files; the borders between the titles are dragged
 * to make a column wider or narrower, the name taking the rest of the
 * width. Control+click adds or takes away an entry, Shift+click chooses
 * from the last one clicked to this one. The browser stays the model of
 * what is chosen: one entry chosen is chosen there too.
 */

#define COL_MIN 50
#define NAME_MIN 120
#define GRIP_W 13		/* the border of two titles: this wide to take with the pointer */

static void stopTyping(WMFilePanel *panel)
{
	W_RemoteAskCancel(panel->typeAsk);
	panel->typeAsk = NULL;
	if (panel->typeNames)
		WMFreeArray(panel->typeNames);
	panel->typeNames = NULL;
	if (panel->typeHandler)
		WMDeleteIdleHandler(panel->typeHandler);
	panel->typeHandler = NULL;
}

static void typesLater(WMFilePanel *panel);

static Bool typed(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	WMFilePanel *panel = data;
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;
	Bool more = False;

	(void)a;
	(void)value;
	if (over) {
		stopTyping(panel);
		for (i = 0; i < n; i++) {
			FileEntry *e = WMGetFromArray(panel->gridEntries, i);

			more = more || (e->typeAsked && e->type == NULL);
		}
		if (more)
			typesLater(panel);	/* those that came in sight meanwhile */
		updateStatus(panel);
		return False;
	}
	if (panel->typeNames == NULL || index < 0 || index >= (int)WMGetArrayItemCount(panel->typeNames))
		return True;
	for (i = 0; i < n; i++) {
		FileEntry *e = WMGetFromArray(panel->gridEntries, i);

		if (strcmp(e->name, WMGetFromArray(panel->typeNames, index)) == 0)
			e->type = internType(wstrdup(text ? text : "application/octet-stream"));
	}
	W_InvalidateView(panel->gridView);
	return True;
}

/* the files whose type was asked for, their first bytes read by another process */
static void askTypes(void *data)
{
	WMFilePanel *panel = data;
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;
	WMArray *paths;

	panel->typeHandler = NULL;
	if (panel->typeAsk || panel->gridDir == NULL)
		return;	/* when it is over */
	paths = WMCreateArrayWithDestructor(16, wfree);
	panel->typeNames = WMCreateArrayWithDestructor(16, wfree);
	for (i = 0; i < n; i++) {
		FileEntry *e = WMGetFromArray(panel->gridEntries, i);

		if (e->typeAsked && e->type == NULL) {
			WMAddToArray(paths, joinPath(panel->gridDir, e->name));
			WMAddToArray(panel->typeNames, wstrdup(e->name));
		}
	}
	if (WMGetArrayItemCount(paths) > 0)
		panel->typeAsk = W_RemoteAskStart(W_REMOTE_ASK_TYPE, paths, False, typed, panel);
	if (panel->typeAsk == NULL)
		stopTyping(panel);
	WMFreeArray(paths);
}

static void typesLater(WMFilePanel *panel)
{
	if (panel->typeHandler == NULL && panel->typeAsk == NULL)
		panel->typeHandler = WMAddIdleHandler(askTypes, panel);
}

/* the type of an entry of the folder viewed, its first bytes read the first time it is asked */
static const char *entryType(WMFilePanel *panel, FileEntry *e)
{
	if (e->type == NULL && panel->gridDir) {
		char *path = joinPath(panel->gridDir, e->name);

		if (panel->virtualPaths == NULL && onServer(path)) {
			/* read in the background: until it is told, a file */
			wfree(path);
			if (!e->typeAsked) {
				e->typeAsked = True;
				typesLater(panel);
			}
			return "application/octet-stream";
		}
		e->type = typeOfFile(path);
		wfree(path);
	}
	return e->type;
}

/* the sort of the folder view: folders first, then by the column chosen */
static int sortKeyNow;
static Bool sortDescendingNow;
static WMFilePanel *sortPanelNow;

/* the first letter of a name, in capitals: the title of its group by name ("#" for a sign, "0-9") */
static const char *initialOf(const char *name)
{
	unsigned cp = 0;
	char buf[8];
	int n = wutf8_decode(name, strlen(name), &cp);

	if (n <= 0 || cp < '0')
		return "#";
	if (cp <= '9')
		return "0\xe2\x80\x93" "9";
	if (cp >= 'a' && cp <= 'z')
		cp -= 'a' - 'A';
	else if (cp >= 0xe0 && cp <= 0xfe && cp != 0xf7)
		cp -= 0x20;	/* the letters with accents of Latin-1 */
	else if (cp < 'A' || (cp > 'Z' && cp < 0xc0))
		return "#";
	n = wutf8_encode(cp, buf);
	buf[WMAX(0, n)] = 0;
	return internType(wstrdup(buf));
}

/* the groups by size, from the smallest; folders first */
enum { SIZE_FOLDERS, SIZE_EMPTY, SIZE_TINY, SIZE_SMALL, SIZE_MEDIUM, SIZE_LARGE, SIZE_HUGE };
/* the groups by date, from the newest; then a year each (DATE_YEARS + how many years ago) */
enum { DATE_TODAY, DATE_YESTERDAY, DATE_WEEK, DATE_MONTH, DATE_YEAR, DATE_YEARS };

static int dateGroup(time_t when, time_t now)
{
	struct tm t, n;
	time_t midnight;

	if (localtime_r(&when, &t) == NULL || localtime_r(&now, &n) == NULL)
		return DATE_TODAY;
	n.tm_hour = n.tm_min = n.tm_sec = 0;
	midnight = mktime(&n);
	if (when >= midnight)
		return DATE_TODAY;
	if (when >= midnight - 24 * 3600)
		return DATE_YESTERDAY;
	if (when >= midnight - 6 * 24 * 3600)
		return DATE_WEEK;
	if (t.tm_year == n.tm_year && t.tm_mon == n.tm_mon)
		return DATE_MONTH;
	if (t.tm_year == n.tm_year)
		return DATE_YEAR;
	return DATE_YEARS + (n.tm_year - t.tm_year);
}

static const char *entryType(WMFilePanel *panel, FileEntry *e);

/* the group of each entry, as the panel groups them */
static void assignGroups(WMFilePanel *panel)
{
	time_t now = time(NULL);
	int i, n = panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;

	for (i = 0; i < n; i++) {
		FileEntry *e = WMGetFromArray(panel->gridEntries, i);

		e->groupRank = 0;
		e->group = NULL;
		switch (panel->groupBy) {
		case GROUP_NAME:
			e->group = initialOf(e->shown);
			e->groupRank = strcmp(e->group, "#") == 0 ? 0 : (unsigned char)e->group[0] <= '9' ? 1 : 2;
			break;
		case GROUP_SIZE:
			e->groupRank = e->isDir ? SIZE_FOLDERS : e->size == 0 ? SIZE_EMPTY : e->size < 10000 ? SIZE_TINY :
				e->size < 1000000 ? SIZE_SMALL : e->size < 100000000 ? SIZE_MEDIUM :
				e->size < 1000000000 ? SIZE_LARGE : SIZE_HUGE;
			break;
		case GROUP_TYPE:
			e->groupRank = e->isDir ? 0 : 1;
			if (!e->isDir)
				e->group = typeText(entryType(panel, e));
			break;
		case GROUP_MODIFIED:
			e->groupRank = dateGroup(e->mtime, now);
			break;
		default:
			break;
		}
	}
}

/* the title of the group of an entry; buf for one made here */
static const char *groupTitle(WMFilePanel *panel, const FileEntry *e, char *buf, size_t size)
{
	switch (panel->groupBy) {
	case GROUP_NAME:
		return e->group;
	case GROUP_SIZE: {
		static const char *const sizes[] = {
			N_("Folders"), N_("Empty"), N_("Tiny (under 10 kB)"), N_("Small (under 1 MB)"),
			N_("Medium (under 100 MB)"), N_("Large (under 1 GB)"), N_("Huge (1 GB or more)")
		};

		return _(sizes[e->groupRank]);
	}
	case GROUP_TYPE:
		return e->isDir ? _("Folders") : e->group;
	case GROUP_MODIFIED: {
		static const char *const dates[] = {
			N_("Today"), N_("Yesterday"), N_("Earlier this week"), N_("Earlier this month"),
			N_("Earlier this year")
		};
		struct tm t;

		if (e->groupRank < DATE_YEARS)
			return _(dates[e->groupRank]);
		if (localtime_r(&e->mtime, &t) == NULL)
			return "";
		snprintf(buf, size, "%d", t.tm_year + 1900);
		return buf;
	}
	default:
		return "";
	}
}

static int compareForView(const void *a, const void *b)
{
	FileEntry *x = *(FileEntry *const *)a, *y = *(FileEntry *const *)b;
	int r = 0;

	/* the groups in their order, whatever the sort */
	if (sortPanelNow->groupBy != GROUP_NONE) {
		if (x->groupRank != y->groupRank)
			return x->groupRank < y->groupRank ? -1 : 1;
		if (x->group && y->group && x->group != y->group && (r = strcoll(x->group, y->group)) != 0)
			return r;
	}
	if (sortPanelNow->foldersFirst && x->isDir != y->isDir)
		return x->isDir ? -1 : 1;
	switch (sortKeyNow) {
	case COL_SIZE:
		if (x->isDir != y->isDir)
			r = x->isDir ? -1 : 1;
		else if (!x->isDir)
			r = x->size < y->size ? -1 : x->size > y->size;
		break;
	case COL_TYPE:
		r = strcoll(typeText(entryType(sortPanelNow, x)), typeText(entryType(sortPanelNow, y)));
		if (r == 0) {
			const char *ex = strrchr(x->name, '.'), *ey = strrchr(y->name, '.');

			r = strcasecmp(ex ? ex : "", ey ? ey : "");
		}
		break;
	case COL_MODIFIED:
		r = x->mtime < y->mtime ? -1 : x->mtime > y->mtime;
		break;
	default:
		break;
	}
	if (r == 0) {
		r = strcasecmp(x->shown, y->shown);
		if (r == 0)
			r = strcmp(x->name, y->name);
	}
	return sortDescendingNow ? -r : r;
}

static void layoutGrid(WMFilePanel *panel);

static void sortEntries(WMFilePanel *panel)
{
	FileEntry *current = panel->gridSelected >= 0 && panel->gridEntries ?
		WMGetFromArray(panel->gridEntries, panel->gridSelected) : NULL;

	if (panel->gridEntries == NULL)
		return;
	/* sorted or grouped by size or date: those of every entry, now */
	if (panel->sortKey == COL_SIZE || panel->sortKey == COL_MODIFIED || panel->groupBy == GROUP_SIZE ||
	    panel->groupBy == GROUP_MODIFIED)
		statAll(panel);
	sortKeyNow = panel->sortKey;
	sortDescendingNow = panel->sortDescending;
	sortPanelNow = panel;
	assignGroups(panel);
	WMSortArray(panel->gridEntries, compareForView);
	if (current)
		panel->gridSelected = WMFindInArray(panel->gridEntries, NULL, current);
	panel->anchor = panel->gridSelected;
}

static int entryCount(WMFilePanel *panel)
{
	return panel->gridEntries ? (int)WMGetArrayItemCount(panel->gridEntries) : 0;
}

static FileEntry *entryAt(WMFilePanel *panel, int i)
{
	return WMGetFromArray(panel->gridEntries, i);
}

static int markedCount(WMFilePanel *panel)
{
	int i, n = entryCount(panel), c = 0;

	for (i = 0; i < n; i++)
		c += entryAt(panel, i)->marked ? 1 : 0;
	return c;
}

/* the size of the icons of the grid and of the list, as zoomed */
static int gridIconSize(WMFilePanel *panel)
{
	return gridZooms[panel->gridZoom];
}

static int listIconSize(WMFilePanel *panel)
{
	return listZooms[panel->listZoom];
}

static WMFilePanel *livePanel(WMFilePanel *panel);

/* every Trash: the info of items no longer there deleted (W_FileTidyTrash) */
static void tidyTrashes(void)
{
	WMArray *all = W_FileTrashes();
	WMArrayIterator iter;
	char *trash;

	if (all == NULL)
		return;
	WM_ITERATE_ARRAY(all, trash, iter)
		W_FileTidyTrash(trash);
	WMFreeArray(all);
}

/* a thumbnail made: the grid painted again, which asks for it */
static void thumbnailReady(const char *path, void *data)
{
	WMFilePanel *panel = livePanel(data);
	const char *slash = strrchr(path, '/');
	int i, n;

	if (panel == NULL || slash == NULL || panel->gridDir == NULL)
		return;
	/* its entry asks again (and gets it) when painted */
	n = entryCount(panel);
	for (i = 0; i < n; i++) {
		FileEntry *e = entryAt(panel, i);

		if (e->thumbSize < 0 && strcmp(e->name, slash + 1) == 0)
			e->thumbSize = 0;
	}
	W_InvalidateView(panel->gridView);
}

/*
 * The picture of an entry in the grid: its thumbnail (the Thumbnail
 * Managing Standard's, made in the background when there is none) from
 * THUMB_MIN pixels, else the icon of its type
 */
static WMPixmap *gridIcon(WMFilePanel *panel, FileEntry *e)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	int size = gridIconSize(panel);

	if (!e->isDir && size >= THUMB_MIN && panel->gridDir) {
		if (e->thumb && e->thumbSize == size)
			return e->thumb;
		if (e->thumbSize == -size)
			return fileIcon(scr, entryType(panel, e), e->folderIcon, size);	/* asked already */
		{
			char *path = joinPath(panel->gridDir, e->name);
			RImage *img = W_Thumbnail(path, entryType(panel, e), size, thumbnailReady, panel);

			wfree(path);
			if (img) {
				/* fitted in the icon's square, its proportions kept */
				int w = img->width, h = img->height;

				if (w > size || h > size) {
					double k = (double)size / (double)WMAX(w, h);
					RImage *small = RSmoothScaleImage(img, (unsigned)WMAX(1, (int)(w * k)), (unsigned)WMAX(1, (int)(h * k)));

					RReleaseImage(img);
					img = small;
				}
				if (img) {
					if (e->thumb)
						WMReleasePixmap(e->thumb);
					e->thumb = WMCreatePixmapFromRImage(scr, img, 0);
					e->thumbSize = size;
					RReleaseImage(img);
					if (e->thumb)
						return e->thumb;
				}
			} else {
				e->thumbSize = -size;
			}
		}
	}
	return fileIcon(scr, entryType(panel, e), e->folderIcon, size);
}

static int gridPad(WMFilePanel *panel)
{
	return panel->flags.rows ? 0 : GRID_PAD;
}

static int listRowHeight(WMFilePanel *panel)
{
	return WMAX((int)rowHeight(WMWidgetScreen(panel->win)) + LIST_ROW_EXTRA, listIconSize(panel) + 2 * ROW_PAD);
}

/* the title of a group: a line of the panel's bold font, the gap above it and a line under it */
static int groupTitleHeight(WMFilePanel *panel)
{
	return GROUP_GAP + (int)WMFontHeight(panelFont(WMWidgetScreen(panel->win))) + ROW_PAD + GROUP_LINE;
}

/* the width of the visible part of the folder view */
static int viewWidth(WMFilePanel *panel)
{
	return (int)WMGetScrollViewVisibleRect(panel->gridScroll).size.width;
}

/* the name column: what the others leave */
static int nameWidth(WMFilePanel *panel)
{
	return WMAX(NAME_MIN, viewWidth(panel) - panel->colW[COL_SIZE] - panel->colW[COL_TYPE] -
		    panel->colW[COL_MODIFIED]);
}

/* x of the left of column c in the rows (and the titles above them) */
static int columnX(WMFilePanel *panel, int c)
{
	int x = 0, i;

	for (i = 0; i < c; i++)
		x += i == COL_NAME ? nameWidth(panel) : panel->colW[i];
	return x;
}

/* the column titles over the rows, their borders where the grips are */
static void layoutHeader(WMFilePanel *panel)
{
	WMPoint content = WMGetViewScreenPosition(panel->gridView), header = WMGetViewScreenPosition(panel->header);
	int off = content.x - header.x, k, h = (int)panel->header->size.height;

	for (k = 0; k < 3; k++) {
		W_MoveView(panel->grips[k], off + columnX(panel, k + 1) - GRIP_W / 2, 0);
		W_ResizeView(panel->grips[k], GRIP_W, (unsigned)h);
	}
	W_InvalidateView(panel->header);
}

static int lineHeight(WMFilePanel *panel, int first, int count);

/*
 * The entries in lines of cells for the width of the view (one per line
 * in the list), under the title of their group when they are grouped; the
 * view as tall as all of them. The lines and the titles are kept in order
 * of their tops, for the painting, the pointer and the keys.
 */
static void layoutGrid(WMFilePanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
	int n = entryCount(panel), pad = gridPad(panel), i, y, cols;
	int icon = gridIconSize(panel), cellMin = icon + GRID_CELL_EXTRA;
	int w = WMAX(cellMin, (int)vis.size.width);

	if (panel->flags.rows) {
		panel->gridColumns = 1;
		panel->gridCellW = (int)vis.size.width;
		panel->gridCellH = listRowHeight(panel);
	} else {
		panel->gridColumns = WMAX(1, (w - 2 * pad) / cellMin);
		panel->gridCellW = (w - 2 * pad) / panel->gridColumns;
		panel->gridCellH = GRID_PAD + icon + GRID_NAME_GAP + GRID_NAME_LINES * (int)WMFontHeight(panelFont(scr)) + GRID_BOTTOM;
	}
	cols = panel->gridColumns;
	panel->lineCount = panel->groupCount = 0;
	y = pad;
	for (i = 0; i < n;) {
		int end = i + 1, k;

		if (panel->groupBy != GROUP_NONE) {
			FileEntry *first = entryAt(panel, i);

			/* the entries of its group: the same rank and title */
			while (end < n && entryAt(panel, end)->groupRank == first->groupRank &&
			       entryAt(panel, end)->group == first->group)
				end++;
			if (panel->groupCount == panel->groupCap) {
				panel->groupCap = panel->groupCap ? 2 * panel->groupCap : 16;
				panel->groups = wrealloc(panel->groups, sizeof(ViewGroup) * (size_t)panel->groupCap);
			}
			panel->groups[panel->groupCount].first = i;
			panel->groups[panel->groupCount].count = end - i;
			panel->groups[panel->groupCount].y = y;
			panel->groupCount++;
			y += groupTitleHeight(panel);
		} else {
			end = n;
		}
		for (k = i; k < end; k += cols) {
			if (panel->lineCount == panel->lineCap) {
				panel->lineCap = panel->lineCap ? 2 * panel->lineCap : 64;
				panel->lines = wrealloc(panel->lines, sizeof(ViewLine) * (size_t)panel->lineCap);
			}
			panel->lines[panel->lineCount].first = k;
			panel->lines[panel->lineCount].count = WMIN(cols, end - k);
			panel->lines[panel->lineCount].y = y;
			panel->lineCount++;
			panel->lines[panel->lineCount - 1].h = lineHeight(panel, k, WMIN(cols, end - k));
			y += panel->lines[panel->lineCount - 1].h;
		}
		i = end;
	}
	WMResizeView(panel->gridView, (unsigned)WMAX(1, (int)vis.size.width), (unsigned)WMAX((int)vis.size.height, y + pad));
	WMSetScrollViewLineScroll(panel->gridScroll, panel->flags.rows ? panel->gridCellH : panel->gridCellH / 2);
	if (panel->flags.rows)
		layoutHeader(panel);
	W_InvalidateView(panel->gridView);
}

/* the first line whose bottom is under y (lineCount when none) */
static int lineAtOrAfter(WMFilePanel *panel, int y)
{
	int lo = 0, hi = panel->lineCount;

	while (lo < hi) {
		int mid = (lo + hi) / 2;

		if (panel->lines[mid].y + panel->lines[mid].h <= y)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

/* the line an entry is on (-1: none) */
static int lineOfEntry(WMFilePanel *panel, int index)
{
	int lo = 0, hi = panel->lineCount - 1;

	if (index < 0 || panel->lineCount == 0)
		return -1;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;

		if (panel->lines[mid].first <= index)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

/* the longest start of s (whole characters) at most maxW wide */
static int fittingBytes(WMFont *font, const char *s, int len, int maxW)
{
	int fit = 0, i = 0;

	while (i < len) {
		unsigned cp;
		int n = wutf8_decode(s + i, (size_t)(len - i), &cp);

		if (n <= 0 || WMWidthOfString(font, s, i + n) > maxW)
			break;
		i += n;
		fit = i;
	}
	return fit;
}

static void paintCentered(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w,
			  const char *s, int len)
{
	int tw = WMWidthOfString(font, s, len);

	WMPaintString(p, font, color, x + WMAX(0, (w - tw) / 2), y, s, len);
}

static const char ellipsis[] = "\xe2\x80\xa6";

/* on one line at most w wide: cut with an ellipsis at its end when longer */
static void paintElided(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *s)
{
	int len = (int)strlen(s);

	if (w <= 0)
		return;
	if (WMWidthOfString(font, s, len) <= w) {
		WMPaintString(p, font, color, x, y, s, len);
	} else {
		int cut = fittingBytes(font, s, len, w - WMWidthOfString(font, ellipsis, 3));
		char *line = wmalloc((size_t)cut + 4);

		memcpy(line, s, (size_t)cut);
		memcpy(line + cut, ellipsis, 4);
		WMPaintString(p, font, color, x, y, line, cut + 3);
		wfree(line);
	}
}

/* a name on one line at most w wide: its middle cut when longer, its ending kept */
static void paintName(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *name)
{
	char *line;

	if (w <= 0)
		return;
	line = W_ElidedMiddle(font, name, w);
	WMPaintString(p, font, color, x, y, line, (int)strlen(line));
	wfree(line);
}

/*
 * The bytes of name on its next line, at most w wide: up to the last space
 * or dash that fits, else as much as fits (a long word is broken)
 */
static int nameLineBytes(WMFont *font, const char *name, int len, int w)
{
	int fit = fittingBytes(font, name, len, w), i;

	if (fit == len)
		return len;
	if (fit == 0)
		return WMAX(1, wutf8_next_grapheme(name, (size_t)len));
	if (name[fit] == ' ')
		return fit;
	for (i = fit; i > 0; i--)
		if (name[i - 1] == ' ' || name[i - 1] == '-')
			return i;
	return fit;
}

/*
 * A name under its icon, on up to GRID_NAME_LINES lines, the last one with
 * its middle cut when the rest is longer: the ending is always seen. The
 * number of lines; p NULL: only counted
 */
static int paintGridName(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *name)
{
	int lh = (int)WMFontHeight(font), lines = 0;

	do {
		int len = (int)strlen(name);

		if (++lines == GRID_NAME_LINES) {
			if (p) {
				char *last = W_ElidedMiddle(font, name, w);

				paintCentered(p, font, color, x, y, w, last, (int)strlen(last));
				wfree(last);
			}
			break;
		}
		len = nameLineBytes(font, name, len, w);
		if (p) {
			int shown = len;

			while (shown > 0 && name[shown - 1] == ' ')
				shown--;
			paintCentered(p, font, color, x, y, w, name, shown);
		}
		name += len;
		while (*name == ' ')
			name++;
		y += lh;
	} while (*name);
	return lines;
}

/* the height of an entry's cell of the grid that it takes: less than the cell when its name has fewer lines */
static int entryHeight(WMFilePanel *panel, FileEntry *e)
{
	WMFont *font = panelFont(WMWidgetScreen(panel->win));
	int lines = paintGridName(NULL, font, NULL, 0, 0, panel->gridCellW - 2 * CELL_INSET, e->shown);

	return panel->gridCellH - (GRID_NAME_LINES - lines) * (int)WMFontHeight(font);
}

/* the height of a line of the view: a row's, or that of the tallest of its cells */
static int lineHeight(WMFilePanel *panel, int first, int count)
{
	int i, h = 0;

	if (panel->flags.rows)
		return panel->gridCellH;
	for (i = first; i < first + count && h < panel->gridCellH; i++)
		h = WMAX(h, entryHeight(panel, entryAt(panel, i)));
	return h;
}

/* 1.2 kB, 3.4 MB...; under a thousand, in bytes */
static char *shortSize(double bytes)
{
	static const char *const units[] = { "kB", "MB", "GB", "TB" };
	int u = -1;

	if (bytes < 1000)
		return wstrprintf(_("%.0f bytes"), bytes);
	while (bytes >= 1000 && u < 3) {
		bytes /= 1000;
		u++;
	}
	return wstrprintf("%.1f %s", bytes, units[u]);
}

/* the entries of a folder, counted once (hidden ones as the view shows them) */
static long folderItems(WMFilePanel *panel, const char *path);

/* path is on a server mounted: what is asked of it waits for the network */
static Bool onServer(const char *path)
{
	char *mount = W_RemoteMountOf(path);

	wfree(mount);
	return mount != NULL;
}

static void countLater(WMFilePanel *panel);

static void stopCounting(WMFilePanel *panel)
{
	W_RemoteAskCancel(panel->countAsk);
	panel->countAsk = NULL;
	if (panel->countNames)
		WMFreeArray(panel->countNames);
	panel->countNames = NULL;
}

/* the items of a folder of a server told: in its entry, if it is still there */
static Bool counted(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	WMFilePanel *panel = data;
	int i, n = entryCount(panel);

	(void)text;
	(void)a;
	if (over) {
		stopCounting(panel);
		updateStatus(panel);
		for (i = 0; i < n; i++)
			if (entryAt(panel, i)->items == ITEMS_ASKED) {
				countLater(panel);	/* those that came in sight meanwhile */
				break;
			}
		return False;
	}
	if (panel->countNames == NULL || index < 0 || index >= (int)WMGetArrayItemCount(panel->countNames))
		return True;
	for (i = 0; i < n; i++)
		if (strcmp(entryAt(panel, i)->name, WMGetFromArray(panel->countNames, index)) == 0)
			entryAt(panel, i)->items = value < 0 ? -2 : (long)value;
	W_InvalidateView(panel->gridView);
	return True;
}

/* the same on a server: counted by another process, the window never waiting for the network */
static void countOnServer(WMFilePanel *panel)
{
	WMArray *paths;
	int i, n = entryCount(panel);

	if (panel->countAsk)
		return;	/* when it is over */
	paths = WMCreateArrayWithDestructor(16, wfree);
	panel->countNames = WMCreateArrayWithDestructor(16, wfree);
	for (i = 0; i < n; i++)
		if (entryAt(panel, i)->items == ITEMS_ASKED) {
			WMAddToArray(paths, joinPath(panel->gridDir, entryAt(panel, i)->name));
			WMAddToArray(panel->countNames, wstrdup(entryAt(panel, i)->name));
		}
	if (WMGetArrayItemCount(paths) > 0)
		panel->countAsk = W_RemoteAskStart(W_REMOTE_ASK_COUNT, paths,
						   panel->flags.showAllFiles || panel->flags.throughHidden, counted, panel);
	if (panel->countAsk == NULL)
		stopCounting(panel);
	WMFreeArray(paths);
}

/* the folders whose items were asked for, counted a few milliseconds at a time, painted when done */
static void countItems(void *data)
{
	WMFilePanel *panel = data;
	long start = wgetmilliseconds();
	int i, n = entryCount(panel);
	Bool more = False;

	panel->countHandler = NULL;
	if (panel->gridDir && onServer(panel->gridDir)) {
		countOnServer(panel);
		return;
	}
	for (i = 0; i < n; i++) {
		FileEntry *e = entryAt(panel, i);

		if (e->items != ITEMS_ASKED)
			continue;
		if (wgetmilliseconds() - start > COUNT_BUDGET_MS) {
			more = True;
			break;
		}
		{
			char *path = joinPath(panel->gridDir, e->name);

			e->items = folderItems(panel, path);
			wfree(path);
		}
	}
	W_InvalidateView(panel->gridView);
	if (more)
		panel->countHandler = WMAddIdleHandler(countItems, panel);
}

static void countLater(WMFilePanel *panel)
{
	if (panel->countHandler == NULL)
		panel->countHandler = WMAddIdleHandler(countItems, panel);
}

static long folderItems(WMFilePanel *panel, const char *path)
{
	DIR *d = opendir(path);
	struct dirent *ent;
	long n = 0;

	if (d == NULL)
		return -2;
	while ((ent = readdir(d)) != NULL)
		if (ent->d_name[0] != '.' || ((panel->flags.showAllFiles || panel->flags.throughHidden) &&
					      strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0))
			n++;
	closedir(d);
	return n;
}

/* an entry of the list: its row at y */
/* the emblems of an entry of the folder viewed: a link, not readable, not writable */
static int entryEmblems(WMFilePanel *panel, FileEntry *e)
{
	if (e->emblems < 0) {
		char *path = joinPath(panel->gridDir, e->name);
		struct stat st;

		e->emblems = 0;
		if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode))
			e->emblems |= EMBLEM_LINK;
		if (access(path, R_OK) != 0)
			e->emblems |= EMBLEM_UNREADABLE;
		else if (access(path, W_OK) != 0)
			e->emblems |= EMBLEM_READONLY;
		wfree(path);
	}
	return e->emblems;
}

/*
 * The emblems over the bottom right corner of an icon of size at x, y (the
 * icon theme's emblem-symbolic-link, emblem-unreadable, emblem-readonly),
 * from the right one beside the other
 */
static void paintEmblems(WMFilePanel *panel, WMPainter *p, FileEntry *e, int x, int y, int size)
{
	static const struct {
		int flag;
		const char *icon;
	} emblems[] = {
		{ EMBLEM_LINK, "emblem-symbolic-link" },
		{ EMBLEM_UNREADABLE, "emblem-unreadable" },
		{ EMBLEM_READONLY, "emblem-readonly" },
	};
	WMScreen *scr = WMWidgetScreen(panel->win);
	int flags = entryEmblems(panel, e), es = WMAX(EMBLEM_MIN, size * EMBLEM_SHARE / 100), right = x + size;
	size_t i;

	for (i = 0; i < sizeof(emblems) / sizeof(emblems[0]); i++) {
		WMPixmap *pix;

		if (!(flags & emblems[i].flag) || (pix = namedIcon(scr, emblems[i].icon, es)) == NULL)
			continue;
		{
			WMSize ps = WMGetPixmapSize(pix);

			WMPaintPixmap(p, pix, right - (int)ps.width, y + size - (int)ps.height);
			right -= (int)ps.width;
		}
	}
}

static void paintRow(WMFilePanel *panel, WMView *view, WMPainter *p, uint32_t tint, FileEntry *e, int y)
{
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	int rh = panel->gridCellH, fh = (int)WMFontHeight(font), ty = y + (rh - fh) / 2, icon = listIconSize(panel);
	int nameW = nameWidth(panel), x1 = columnX(panel, COL_SIZE), x2 = columnX(panel, COL_TYPE);
	int x3 = columnX(panel, COL_MODIFIED);
	WMColor *text = W_ListItemTextColor(scr, 0);
	WMPixmap *pix = fileIcon(scr, entryType(panel, e), e->folderIcon, icon);
	char *s, when[32];
	struct tm tm;

	statEntry(panel, e);	/* its size and date shown */

	if (e->marked || e == panel->dropTarget)
		paintRoundRect(p, e == panel->dropTarget ? dropTint(view->screen) : tint, SEL_INSET_X, y + SEL_INSET_Y,
			       (int)view->size.width - 2 * SEL_INSET_X, rh - 2 * SEL_INSET_Y, SEL_RADIUS);
	if (pix) {
		WMSize ps = WMGetPixmapSize(pix);

		W_PaintIconOverBack(scr, p, pix, NULL, view->backColor, FILE_ICON_OUTLINE,
				    CELL_PAD + (icon - (int)ps.width) / 2, y + (rh - (int)ps.height) / 2);
	}
	paintEmblems(panel, p, e, CELL_PAD, y + (rh - icon) / 2, icon);
	paintName(p, font, text, CELL_PAD + icon + ICON_GAP, ty, nameW - (CELL_PAD + icon + ICON_GAP) - CELL_PAD, e->shown);
	if (e->isDir) {
		/* counted between the events, not while painting: a slow disk does not stop the window */
		if (e->items == ITEMS_UNKNOWN) {
			e->items = ITEMS_ASKED;
			countLater(panel);
		}
		s = e->items < 0 ? wstrdup("") : e->items == 1 ? wstrdup(_("1 item")) :
			wstrprintf(_("%ld items"), e->items);
	} else {
		s = shortSize((double)e->size);
	}
	paintElided(p, font, text, x1 + CELL_PAD, ty, panel->colW[COL_SIZE] - 2 * CELL_PAD, s);
	wfree(s);
	paintElided(p, font, text, x2 + CELL_PAD, ty, panel->colW[COL_TYPE] - 2 * CELL_PAD,
		    typeText(entryType(panel, e)));
	when[0] = 0;
	if (e->mtime && localtime_r(&e->mtime, &tm))
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
	paintElided(p, font, text, x3 + CELL_PAD, ty, panel->colW[COL_MODIFIED] - 2 * CELL_PAD, when);
}

/* an entry of the grid: its cell at x, y */
static void paintCell(WMFilePanel *panel, WMView *view, WMPainter *p, uint32_t tint, FileEntry *e, int x, int y)
{
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	int cw = panel->gridCellW, ch = panel->gridCellH, icon = gridIconSize(panel);
	WMPixmap *pix = gridIcon(panel, e);

	if (e->marked || e == panel->dropTarget)
		paintRoundRect(p, e == panel->dropTarget ? dropTint(view->screen) : tint, x + GRID_SEL_INSET, y + GRID_SEL_INSET,
			       cw - 2 * GRID_SEL_INSET, entryHeight(panel, e) - 2 * GRID_SEL_INSET, GRID_SEL_RADIUS);
	if (pix) {
		WMSize s = WMGetPixmapSize(pix);

		W_PaintIconOverBack(scr, p, pix, NULL, view->backColor, FILE_ICON_OUTLINE,
				    x + (cw - (int)s.width) / 2, y + GRID_PAD + (icon - (int)s.height) / 2);
	}
	paintEmblems(panel, p, e, x + (cw - icon) / 2, y + GRID_PAD, icon);
	WMPainterPushClip(p, x + CELL_INSET, y, (unsigned)WMAX(1, cw - 2 * CELL_INSET), (unsigned)ch);
	paintGridName(p, font, W_ListItemTextColor(scr, 0), x + CELL_INSET,
		      y + GRID_PAD + icon + GRID_NAME_GAP, cw - 2 * CELL_INSET, e->shown);
	WMPainterPopClip(p);
}

/* the title of a group at y: its name and how many it has, a line under them */
static void paintGroupTitle(WMFilePanel *panel, WMView *view, WMPainter *p, const ViewGroup *g)
{
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr), *bold = WMBoldSystemFontOfSize(scr, font->pixelSize);
	int pad = CELL_PAD + gridPad(panel), h = groupTitleHeight(panel), fh = (int)WMFontHeight(font);
	char buf[32], *text;
	const char *title = groupTitle(panel, entryAt(panel, g->first), buf, sizeof(buf));

	text = wstrprintf("%s (%d)", title ? title : "", g->count);
	paintElided(p, bold ? bold : font, W_ListItemTextColor(scr, 0), pad, g->y + GROUP_GAP + (h - GROUP_GAP - GROUP_LINE - fh) / 2,
		    (int)view->size.width - 2 * pad, text);
	wfree(text);
	if (bold)
		WMReleaseFont(bold);
	WMPaintFillRect(p, scr->disabledText, pad, g->y + h - GROUP_LINE, (unsigned)WMAX(1, (int)view->size.width - 2 * pad), GROUP_LINE);
}

static void paintGrid(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
	int n = entryCount(panel), pad = gridPad(panel), l, g, top = vis.pos.y, bottom = vis.pos.y + (int)vis.size.height;
	uint32_t tint;

	tint = selectionTint(scr, view->backColor);
	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	if (n == 0) {
		const char *empty = _("This folder is empty");

		paintCentered(p, font, scr->disabledText, 0, GRID_PAD + 2 * (int)WMFontHeight(font),
			      (int)view->size.width, empty, (int)strlen(empty));
		return;
	}
	if (panel->gridCellW <= 0 || panel->gridCellH <= 0)
		return;
	if (panel->banding) {
		/* the selection rectangle: a veil of the selection's color under the entries */
		RColor c = WMGetRColorFromColor(scr->selected);
		unsigned a = 0x50;
		uint32_t veil = a << 24 | (uint32_t)(c.red * a / 255) << 16 | (uint32_t)(c.green * a / 255) << 8 |
			(uint32_t)(c.blue * a / 255);

		W_PaintBlendRect(p, WMIN(panel->bandX0, panel->bandX1), WMIN(panel->bandY0, panel->bandY1),
				 (unsigned)abs(panel->bandX1 - panel->bandX0) + 1, (unsigned)abs(panel->bandY1 - panel->bandY0) + 1, veil);
	}
	for (g = 0; g < panel->groupCount; g++)
		if (panel->groups[g].y < bottom && panel->groups[g].y + groupTitleHeight(panel) > top)
			paintGroupTitle(panel, view, p, &panel->groups[g]);
	/* only the lines in sight: a folder may have thousands of entries */
	for (l = lineAtOrAfter(panel, top); l < panel->lineCount && panel->lines[l].y < bottom; l++) {
		const ViewLine *line = &panel->lines[l];
		int k;

		for (k = 0; k < line->count; k++) {
			FileEntry *e = entryAt(panel, line->first + k);

			if (panel->flags.rows)
				paintRow(panel, view, p, tint, e, line->y);
			else
				paintCell(panel, view, p, tint, e, pad + k * panel->gridCellW, line->y);
		}
	}
	if (panel->banding)
		WMPaintRect(p, scr->selected, WMIN(panel->bandX0, panel->bandX1), WMIN(panel->bandY0, panel->bandY1),
			    (unsigned)abs(panel->bandX1 - panel->bandX0), (unsigned)abs(panel->bandY1 - panel->bandY0));
}

/* the titles of the columns, the one sorted by with an arrow */
static void paintHeader(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	const char *titles[COL_COUNT];
	WMPoint content = WMGetViewScreenPosition(panel->gridView), header = WMGetViewScreenPosition(view);
	int off = content.x - header.x, c, h = (int)view->size.height, fh = (int)WMFontHeight(font);

	titles[COL_NAME] = _("Name");
	titles[COL_SIZE] = _("Size");
	titles[COL_TYPE] = _("Type");
	titles[COL_MODIFIED] = _("Modified");
	/* a line under the titles */
	WMPaintFillRect(p, scr->disabledText, 0, h - 1, view->size.width, 1);
	for (c = 0; c < COL_COUNT; c++) {
		int x = off + columnX(panel, c), w = c == COL_NAME ? nameWidth(panel) : panel->colW[c];
		int textW = w - 2 * CELL_PAD;

		/*
		 * The arrow over the title the pointer is on, clear of the border
		 * at its right (taken there to make the column wider): the order
		 * of the column sorted by, else the one a click gives, fainter
		 */
		if (c == panel->headerHover) {
			Bool sorted = c == panel->sortKey;

			textW -= SORT_ARROW + SORT_ARROW_GAP + SORT_ARROW_EDGE - CELL_PAD;
			W_PaintTriangle(p, sorted ? W_ListItemTextColor(scr, 0) : scr->disabledText,
					x + w - SORT_ARROW_EDGE - SORT_ARROW, (h - SORT_ARROW) / 2, SORT_ARROW,
					sorted && panel->sortDescending ? 1 : 0);
		}
		WMPainterPushClip(p, x, 0, (unsigned)WMAX(1, w), (unsigned)h);
		paintElided(p, font, W_ListItemTextColor(scr, 0), x + CELL_PAD, (h - fh) / 2, textW, titles[c]);
		WMPainterPopClip(p);
		/* the border, where it is dragged */
		if (c > 0)
			WMPaintFillRect(p, scr->disabledText, x, CELL_INSET, 1, (unsigned)WMAX(1, h - 2 * CELL_INSET));
	}
}

/* the title at x of the header (-1: none) */
static int headerColumnAt(WMFilePanel *panel, int x)
{
	WMPoint content = WMGetViewScreenPosition(panel->gridView), header = WMGetViewScreenPosition(panel->header);
	int c;

	x -= content.x - header.x;
	if (x < 0)
		return -1;
	for (c = COL_COUNT - 1; c > 0 && x < columnX(panel, c); c--)
		;
	return c;
}

static void setHeaderHover(WMFilePanel *panel, int c)
{
	if (c != panel->headerHover) {
		panel->headerHover = c;
		W_InvalidateView(panel->header);
	}
}

static void headerEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int c;

	if (event->type == MotionNotify || event->type == EnterNotify) {
		setHeaderHover(panel, headerColumnAt(panel, event->x));
		return;
	}
	if (event->type == LeaveNotify) {
		setHeaderHover(panel, -1);
		return;
	}
	if (event->type != ButtonPress || event->button != Button1 || (c = headerColumnAt(panel, event->x)) < 0)
		return;
	/* the same column again: the other way */
	if (c == panel->sortKey)
		panel->sortDescending = !panel->sortDescending;
	else
		panel->sortDescending = False;
	panel->sortKey = c;
	sortEntries(panel);
	W_InvalidateView(panel->header);
	W_InvalidateView(panel->gridView);
	rememberView(panel);
}

/*
 * The border after column k dragged by dx from where it was: the column at
 * its left wider (what the columns at its right give, from the nearest,
 * down to their least), or narrower (the one at its right taking it). The
 * name has the rest of the width: dragging its border changes the others.
 */
/* the least a column of the list is: its title in full (and the arrow of the sort) */
static int colMin(WMFilePanel *panel, int c)
{
	static const char *const titles[COL_COUNT] = { N_("Name"), N_("Size"), N_("Type"), N_("Modified") };
	WMFont *font = panelFont(WMWidgetScreen(panel->win));
	const char *t = _(titles[c]);
	int w = WMWidthOfString(font, t, (int)strlen(t)) + CELL_PAD + SORT_ARROW + SORT_ARROW_GAP + SORT_ARROW_EDGE;

	return WMAX(c == COL_NAME ? NAME_MIN : COL_MIN, w);
}

static void resizeColumns(WMFilePanel *panel, int k, int dx)
{
	int *w = panel->colW, *sw = panel->dragStartW, j;
	int startName = WMAX(colMin(panel, COL_NAME), viewWidth(panel) - sw[1] - sw[2] - sw[3]);

	for (j = 1; j < COL_COUNT; j++)
		w[j] = sw[j];
	if (dx > 0) {
		int left = dx;

		for (j = k + 1; j < COL_COUNT && left > 0; j++) {
			int take = WMIN(left, sw[j] - colMin(panel, j));

			if (take > 0) {
				w[j] -= take;
				left -= take;
			}
		}
		if (k > COL_NAME)
			w[k] += dx - left;
	} else if (dx < 0) {
		int room = k == COL_NAME ? startName - colMin(panel, COL_NAME) : sw[k] - colMin(panel, k);
		int give = WMIN(-dx, WMAX(0, room));

		if (k > COL_NAME)
			w[k] -= give;
		w[k + 1] += give;
	}
	layoutHeader(panel);
	W_InvalidateView(panel->gridView);
}

static char *shortSize(double bytes);
static const char *entryType(WMFilePanel *panel, FileEntry *e);
static void rememberColumns(WMFilePanel *panel);

/* column c of the list as wide as the longest it shows (its title at least) */
static void fitColumn(WMFilePanel *panel, int c)
{
	WMFont *font = panelFont(WMWidgetScreen(panel->win));
	int i, n = entryCount(panel), w = colMin(panel, c);

	if (c == COL_SIZE || c == COL_MODIFIED)
		statAll(panel);	/* what every row shows */

	for (i = 0; i < n; i++) {
		FileEntry *e = entryAt(panel, i);
		char *s = NULL;
		const char *t = NULL;

		if (c == COL_SIZE)
			s = e->isDir ? (e->items == 1 ? wstrdup(_("1 item")) : wstrprintf(_("%ld items"), WMAX(0, e->items))) :
				shortSize((double)e->size);
		else if (c == COL_TYPE)
			t = typeText(entryType(panel, e));
		else
			t = "0000-00-00 00:00";
		if (s)
			t = s;
		w = WMAX(w, WMWidthOfString(font, t, (int)strlen(t)) + 2 * CELL_PAD);
		wfree(s);
	}
	panel->colW[c] = w;
	layoutHeader(panel);
	W_InvalidateView(panel->gridView);
}

static void gripEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int k;

	for (k = 0; k < COL_COUNT - 1 && panel->grips[k] != event->view; k++)
		;
	if (k == COL_COUNT - 1)
		return;
	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1)
			break;
		if (WMIsDoubleClick(event) && k > COL_NAME) {
			/* the column at its left as wide as what it shows */
			fitColumn(panel, k);
			rememberColumns(panel);
			break;
		}
		panel->dragGrip = k;
		panel->dragStartX = event->x_root;
		memcpy(panel->dragStartW, panel->colW, sizeof(panel->colW));
		break;
	case MotionNotify:
		if (panel->dragGrip == k)
			resizeColumns(panel, k, event->x_root - panel->dragStartX);
		break;
	case ButtonRelease:
		if (panel->dragGrip == k)
			rememberColumns(panel);
		panel->dragGrip = -1;
		break;
	default:
		break;
	}
}

/* needle in name, the case of ASCII letters not counting */
static Bool hasText(const char *name, const char *needle)
{
	size_t n = strlen(needle);

	for (; *name; name++)
		if (strncasecmp(name, needle, n) == 0)
			return True;
	return n == 0;
}

/* the entries without the text typed taken away */
static void applyFilter(WMFilePanel *panel)
{
	int i;

	if (panel->filter == NULL || panel->gridEntries == NULL)
		return;
	for (i = (int)WMGetArrayItemCount(panel->gridEntries) - 1; i >= 0; i--)
		if (!hasText(((FileEntry *)WMGetFromArray(panel->gridEntries, i))->shown, panel->filter))
			WMDeleteFromArray(panel->gridEntries, i);
}

static WMArray *virtualEntries(WMFilePanel *panel);

static void loadGrid(WMFilePanel *panel, const char *dir)
{
	if (!panel->virtualPaths)
		freshFromServer(panel, dir);
	if (!panel->virtualPaths && hasListing(panel, dir)) {
		WMArray *old = panel->gridEntries;

		panel->gridEntries = listedEntries(panel);
		if (old && panel->gridDir && strcmp(panel->gridDir, dir) == 0)
			keepKnown(panel, old);
		if (old)
			WMFreeArray(old);
		goto read;
	}
	if (panel->gridEntries)
		WMFreeArray(panel->gridEntries);
	/* a listing that is no folder: its paths, not the root's entries */
	panel->gridEntries = panel->virtualPaths && strcmp(dir, "/") == 0 ? virtualEntries(panel) : readEntries(panel, dir);
read:
	/* another folder: all of it */
	if (panel->filter && (panel->gridDir == NULL || strcmp(panel->gridDir, dir) != 0)) {
		wfree(panel->filter);
		panel->filter = NULL;
	}
	applyFilter(panel);
	if (panel->gridDir != dir) {
		wfree(panel->gridDir);
		panel->gridDir = wstrdup(dir);
	}
	panel->gridSelected = -1;
	panel->anchor = -1;
	panel->dropTarget = NULL;
	sortEntries(panel);
	WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(0, 0));
	layoutGrid(panel);
	updateStatus(panel);
	statLater(panel);
}

static int gridEntryAt(WMFilePanel *panel, int x, int y)
{
	int pad = gridPad(panel), l, col;
	const ViewLine *line;

	if (panel->gridCellW <= 0 || panel->gridCellH <= 0 || x < pad)
		return -1;
	l = lineAtOrAfter(panel, y);
	if (l >= panel->lineCount || panel->lines[l].y > y)
		return -1;	/* below them, or on a group's title */
	line = &panel->lines[l];
	col = (x - pad) / panel->gridCellW;
	return col < line->count ? line->first + col : -1;
}

/* the browser follows the view: one entry chosen is chosen there, else the folder */
static void syncBrowser(WMFilePanel *panel)
{
	FileEntry *one = NULL;
	int i, n = entryCount(panel), count = 0;
	char *path;

	for (i = 0; i < n; i++)
		if (entryAt(panel, i)->marked) {
			one = entryAt(panel, i);
			count++;
		}
	path = count == 1 ? joinPath(panel->gridDir, one->name) : wstrdup(panel->gridDir);
	/*
	 * The columns, hidden, follow when they are shown again: set now, each
	 * click would read the folder chosen (and the types of its files) again
	 */
	wfree(panel->browserPath);
	panel->browserPath = path;
	updateStatus(panel);
	if (count == 1 && (!one->isDir || panel->flags.canChooseDirectories))
		WMSetTextFieldText(panel->fileField, one->name);
	else
		clearName(panel);
	W_InvalidateView(panel->gridView);
}

static void clearMarks(WMFilePanel *panel)
{
	int i, n = entryCount(panel);

	for (i = 0; i < n; i++)
		entryAt(panel, i)->marked = False;
}

/* one entry chosen (-1: none) */
static void selectGridEntry(WMFilePanel *panel, int index)
{
	clearMarks(panel);
	if (index >= 0 && index < entryCount(panel))
		entryAt(panel, index)->marked = True;
	panel->gridSelected = index;
	panel->anchor = index;
	syncBrowser(panel);
}

/* from the anchor to index, chosen (added to what is, with add) */
static void selectRange(WMFilePanel *panel, int index, Bool add)
{
	int i, from = panel->anchor >= 0 ? panel->anchor : index;

	if (index < 0)
		return;
	if (!add)
		clearMarks(panel);
	for (i = WMIN(from, index); i <= WMAX(from, index); i++)
		entryAt(panel, i)->marked = True;
	panel->gridSelected = index;
	syncBrowser(panel);
}

static void toggleEntry(WMFilePanel *panel, int index)
{
	if (index < 0)
		return;
	entryAt(panel, index)->marked = !entryAt(panel, index)->marked;
	panel->gridSelected = index;
	panel->anchor = index;
	syncBrowser(panel);
}

/* the cell of an entry in sight (the title of its group too, for its first line) */
static void showGridEntry(WMFilePanel *panel, int index)
{
	WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
	int l = lineOfEntry(panel, index), y, pad = gridPad(panel), g;

	if (l < 0)
		return;
	y = panel->lines[l].y;
	for (g = 0; g < panel->groupCount; g++)
		if (panel->groups[g].first == panel->lines[l].first)
			y = panel->groups[g].y;
	if (y - pad < vis.pos.y)
		WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(0, WMAX(0, y - pad)));
	else if (panel->lines[l].y + panel->lines[l].h > vis.pos.y + (int)vis.size.height)
		WMScrollViewScrollPoint(panel->gridScroll,
					wmkpoint(0, panel->lines[l].y + panel->lines[l].h + pad - (int)vis.size.height));
}

/* the entry `lines` lines above (negative) or below cur, in its column or the last of a shorter line */
static int entryLinesAway(WMFilePanel *panel, int cur, int lines)
{
	int l = lineOfEntry(panel, cur), to, col;

	if (l < 0)
		return 0;
	col = cur - panel->lines[l].first;
	to = WMAX(0, WMIN(panel->lineCount - 1, l + lines));
	return panel->lines[to].first + WMIN(col, panel->lines[to].count - 1);
}

static void popUpContextMenu(WMFilePanel *panel, WMView *view, int rootX, int rootY, Bool shift);

/* Return or a double click on an entry: into a folder, a file chosen */
/* the folder of a server about to be shown no longer wanted */
static void stopOpening(WMFilePanel *panel)
{
	W_RemoteAskCancel(panel->openAsk);
	panel->openAsk = NULL;
	W_RemoteCheckCancel(panel->openCheck);
	panel->openCheck = NULL;
	wfree(panel->openWhy);
	panel->openWhy = NULL;
	wfree(panel->openDir);
	wfree(panel->openChosen);
	panel->openDir = panel->openChosen = NULL;
}

static void setDirectory(WMFilePanel *panel, const char *path);
static void stopRefreshing(WMFilePanel *panel);
static void stopCounting(WMFilePanel *panel);
static void refreshFromServer(WMFilePanel *panel);

static void showGone(WMFilePanel *panel, const char *path, const char *chosen)
{
	WMSetFilePanelDirectory(panel, path);
	if (chosen && panel->flags.grid) {
		/* the one left shown chosen, its name not taken as the answer */
		selectByName(panel, path, chosen);
		clearName(panel);
	}
}

static char *locationOf(const char *path);
static void rememberServer(const char *uri, const char *label, Bool add);
static void disconnectServer(WMFilePanel *panel, const char *mount, Bool gone);
static char *placeOfMount(WMFilePanel *panel, const char *mount, char **uri);
static WMFilePanel *livePanel(WMFilePanel *panel);

/* what was left for the folder that could not be opened goes on */
static void openingFailed(WMFilePanel *panel)
{
	updateStatus(panel);
	W_InvalidateView(WMWidgetView(panel->placesArea));
	if (panel->gridDir && onServer(panel->gridDir) && panel->virtualPaths == NULL)
		refreshFromServer(panel);
}

/*
 * The server of the folder being opened can not be reached: why is told,
 * and it is disconnected, or forgotten too, when the person says so (it may
 * be the network only, and the mount goes on by itself when it is back).
 */
static void openChecked(const char *why, int kind, void *data)
{
	WMFilePanel *panel = data;
	char *mount, *uri, *label, *msg;
	int answer;

	panel->openCheck = NULL;
	if (why == NULL || panel->openDir == NULL)
		return;
	if ((kind != W_REMOTE_NOHOST && kind != W_REMOTE_GATEWAY) || WMGetArrayItemCount(panel->listingComing) > 0) {
		/* the mount may be let in all the same (a password): told if it is not */
		panel->openWhy = wstrdup(why);
		return;
	}
	mount = W_RemoteMountOf(panel->openDir);
	uri = locationOf(mount);
	label = placeOfMount(panel, mount, &uri);
	stopOpening(panel);
	openingFailed(panel);
	msg = wstrprintf(_("%s can not be reached.\n\n%s.\n\nDisconnecting loses what was not sent to it yet. Forget also "
			   "takes it, and its password, off the servers remembered."), label ? label : uri, why);
	answer = WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "network-server-unreachable",
					     _("Server not reached"), msg, _("Disconnect"), _("Forget"), _("Cancel"));
	wfree(msg);
	/* Cancel the other button, the one Escape pushes: never Forget */
	if ((answer == WAPRDefault || answer == WAPRAlternate) && livePanel(panel)) {
		disconnectServer(panel, mount, True);
		if (answer == WAPRAlternate) {
			W_SecretForget(uri, NULL, NULL);
			rememberServer(uri, NULL, False);
		}
	}
	wfree(mount);
	wfree(uri);
	wfree(label);
}

/* an entry of the folder told, or that it is all of it: shown, the window having asked nothing of the server */
static Bool opened(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	WMFilePanel *panel = data;
	char *dir, *chosen, *why;

	(void)a;
	(void)index;
	if (!over) {
		if (text)
			WMAddToArray(panel->listingComing, wstrdup(text));
		else
			panel->openFailed = value != 0;
		return True;
	}
	dir = panel->openDir;
	chosen = panel->openChosen;
	why = panel->openWhy;
	panel->openDir = panel->openChosen = panel->openWhy = NULL;
	stopOpening(panel);
	if (panel->openFailed) {
		openingFailed(panel);
		errorAlert(panel, _("Can not open %s: %s"), dir, why ? why : _("The server does not give it"));
	} else {
		takeListing(panel, dir);
		if (panel->flags.grid) {
			setDirectory(panel, dir);
			if (chosen) {
				selectByName(panel, dir, chosen);
				clearName(panel);
			}
		} else {
			showGone(panel, dir, chosen);
		}
	}
	wfree(dir);
	wfree(chosen);
	wfree(why);
	return False;
}

/*
 * A folder gone into by the person (chosen: the entry chosen in it then,
 * may be NULL). One of a server is told by it first, in the background,
 * the window going on meanwhile; another one asked for takes its place,
 * the same one again does not begin it again. What else was being read
 * of the folder left gives way.
 */
static void goTo(WMFilePanel *panel, const char *path, const char *chosen)
{
	char *mount = W_RemoteMountOf(path);
	WMArray *one;
	size_t n = strlen(path);

	if (mount == NULL || !panel->flags.manager) {
		wfree(mount);
		stopOpening(panel);
		showGone(panel, path, chosen);
		return;
	}
	wfree(mount);
	while (n > 1 && path[n - 1] == '/')
		n--;
	if (panel->openAsk && panel->openDir && strlen(panel->openDir) == n && strncmp(panel->openDir, path, n) == 0)
		return;	/* being opened */
	stopOpening(panel);
	stopRefreshing(panel);
	stopCounting(panel);
	stopTyping(panel);
	newListing(panel);
	panel->openDir = wstrndup(path, n);
	panel->openChosen = chosen ? wstrdup(chosen) : NULL;
	panel->openFailed = True;
	one = WMCreateArray(1);
	WMAddToArray(one, panel->openDir);
	panel->openAsk = W_RemoteAskStart(W_REMOTE_ASK_LIST, one, False, opened, panel);
	WMFreeArray(one);
	if (panel->openAsk == NULL) {
		stopOpening(panel);
		showGone(panel, path, chosen);
		return;
	}
	{
		/* whether the server is there at all: the mount is long in saying so */
		char *uri = locationOf(panel->openDir);
		W_Remote *r = W_RemoteParse(uri);

		if (r)
			panel->openCheck = W_RemoteCheckStart(r, openChecked, panel);
		W_RemoteFree(r);
		wfree(uri);
	}
	updateStatus(panel);
}

static void openGridEntry(WMFilePanel *panel, int index)
{
	FileEntry *e = entryAt(panel, index);

	if (e->isDir) {
		char *path = joinPath(panel->gridDir, e->name);

		goTo(panel, path, NULL);
		wfree(path);
	} else {
		WMFilePanelConfirm(panel);
	}
}

/* the text typed narrowed to (NULL: the whole folder again), the first of what is left chosen */
static void setFilter(WMFilePanel *panel, const char *text)
{
	char *dir = wstrdup(panel->gridDir);

	wfree(panel->filter);
	panel->filter = text && *text ? wstrdup(text) : NULL;
	loadGrid(panel, dir);
	wfree(dir);
	if (entryCount(panel) > 0) {
		selectGridEntry(panel, 0);
		showGridEntry(panel, 0);
	}
	syncBrowser(panel);
	W_InvalidateView(panel->gridView);
	updateStatus(panel);
}

/*
 * Typing in the folder view: the names that have what was typed (the
 * case not counting); Backspace takes back a letter, Escape gives the
 * folder back. True when the key was this.
 */
static void goUp(WMFilePanel *panel);

static Bool filterKey(WMFilePanel *panel, WMEvent *event)
{
	const unsigned char *t = (const unsigned char *)event->text;

	if (event->state & (ControlMask | Mod1Mask | Mod4Mask))
		return False;
	if (panel->filter && event->keysym == WK_Escape) {
		setFilter(panel, NULL);
		return True;
	}
	if (panel->virtualPaths && event->keysym == WK_Escape) {
		/* out of a search or the recent files */
		goUp(panel);
		return True;
	}
	if (panel->filter && event->keysym == WK_BackSpace) {
		/* a letter back: the last UTF-8 character */
		char *f = wstrdup(panel->filter);
		size_t n = strlen(f);

		while (n > 0 && ((unsigned char)f[--n] & 0xc0) == 0x80)
			;
		f[n] = 0;
		setFilter(panel, f);
		wfree(f);
		return True;
	}
	/* a character (not a key that moves, nor Return, Tab, Delete) */
	if (t[0] < 0x20 || t[0] == 0x7f || panel->gridDir == NULL)
		return False;
	{
		char *f = wstrconcat(panel->filter ? panel->filter : "", (const char *)t);

		setFilter(panel, f);
		wfree(f);
	}
	return True;
}

static void gridKey(WMFilePanel *panel, WMEvent *event)
{
	int n = entryCount(panel);
	int cur = panel->gridSelected, next = -2;
	WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
	int rowsInSight = WMAX(1, lineAtOrAfter(panel, vis.pos.y + (int)vis.size.height) - lineAtOrAfter(panel, vis.pos.y));
	Bool shift = (event->state & ShiftMask) != 0;

	if ((event->state & ControlMask) && !(event->state & (Mod1Mask | Mod4Mask)) &&
	    (event->keysym == 'a' || event->keysym == 'A')) {
		int i;

		/* Control+A: all of them */
		for (i = 0; i < n; i++)
			entryAt(panel, i)->marked = True;
		syncBrowser(panel);
		return;
	}
	if (event->state & (ControlMask | Mod1Mask | Mod4Mask)) {
		WMRelayToNextResponder(panel->gridView, event);
		return;
	}
	if (filterKey(panel, event))
		return;
	switch (event->keysym) {
	case WK_Left:
	case WK_KP_Left:
		if (!panel->flags.rows)
			next = cur < 0 ? 0 : cur - 1;
		break;
	case WK_Right:
	case WK_KP_Right:
		if (!panel->flags.rows)
			next = cur < 0 ? 0 : cur + 1;
		break;
	case WK_Up:
	case WK_KP_Up:
		next = cur < 0 ? 0 : entryLinesAway(panel, cur, -1);
		break;
	case WK_Down:
	case WK_KP_Down:
		next = cur < 0 ? 0 : entryLinesAway(panel, cur, 1);
		break;
	case WK_Page_Up:
	case WK_KP_Page_Up:
		next = cur < 0 ? 0 : entryLinesAway(panel, cur, -rowsInSight);
		break;
	case WK_Page_Down:
	case WK_KP_Page_Down:
		next = cur < 0 ? 0 : entryLinesAway(panel, cur, rowsInSight);
		break;
	case WK_Home:
	case WK_KP_Home:
		next = 0;
		break;
	case WK_End:
	case WK_KP_End:
		next = n - 1;
		break;
	case WK_Return:
	case WK_KP_Enter:
		if (cur >= 0) {
			openGridEntry(panel, cur);
			return;
		}
		break;
	default:
		break;
	}
	if (next == -2) {
		WMRelayToNextResponder(panel->gridView, event);
		return;
	}
	if (n > 0 && next >= 0 && next < n && next != cur) {
		if (shift)
			selectRange(panel, next, False);
		else
			selectGridEntry(panel, next);
		showGridEntry(panel, next);
	}
}

/*
 * The entry whose icon or name is at x, y (-1: none): a press anywhere
 * else in the view (between the cells, past a name, under the entries)
 * draws a selection rectangle
 */
static int entryHitAt(WMFilePanel *panel, int x, int y)
{
	int i = gridEntryAt(panel, x, y), l, col, cx, icon;
	FileEntry *e;
	WMFont *font = panelFont(WMWidgetScreen(panel->win));
	const ViewLine *line;

	if (i < 0)
		return -1;
	e = entryAt(panel, i);
	if (panel->flags.rows) {
		int end = CELL_PAD + listIconSize(panel) + ICON_GAP + WMWidthOfString(font, e->shown, (int)strlen(e->shown)) + CELL_PAD;

		return x < WMIN(end, nameWidth(panel)) ? i : -1;
	}
	l = lineOfEntry(panel, i);
	line = &panel->lines[l];
	col = i - line->first;
	cx = gridPad(panel) + col * panel->gridCellW;
	icon = gridIconSize(panel);
	/* the icon */
	if (x >= cx + (panel->gridCellW - icon) / 2 && x < cx + (panel->gridCellW + icon) / 2 && y >= line->y + GRID_PAD &&
	    y < line->y + GRID_PAD + icon)
		return i;
	{
		/* the name under it, as wide as its text */
		int tw = WMIN(WMWidthOfString(font, e->shown, (int)strlen(e->shown)), panel->gridCellW - 2 * CELL_INSET);

		if (x >= cx + (panel->gridCellW - tw) / 2 && x < cx + (panel->gridCellW + tw) / 2 &&
		    y >= line->y + GRID_PAD + icon && y < line->y + entryHeight(panel, e) - GRID_BOTTOM / 2)
			return i;
	}
	return -1;
}

/* the entries the selection rectangle touches chosen (and those chosen before, with Control) */
static void markBand(WMFilePanel *panel)
{
	int x0 = WMIN(panel->bandX0, panel->bandX1), x1 = WMAX(panel->bandX0, panel->bandX1);
	int y0 = WMIN(panel->bandY0, panel->bandY1), y1 = WMAX(panel->bandY0, panel->bandY1);
	int n = entryCount(panel), i, l, pad = gridPad(panel), first = -1;

	for (i = 0; i < n; i++)
		entryAt(panel, i)->marked = panel->bandAdd && panel->bandBefore && i < panel->bandCount && panel->bandBefore[i];
	for (l = lineAtOrAfter(panel, y0); l < panel->lineCount && panel->lines[l].y <= y1; l++) {
		const ViewLine *line = &panel->lines[l];
		int k;

		for (k = 0; k < line->count; k++) {
			/* a row of the list: all of it; a cell of the grid: its icon and its name, not the room around */
			int cx0 = 0, cx1 = (int)panel->gridView->size.width, cy0 = line->y, cy1 = line->y + line->h;

			if (!panel->flags.rows) {
				FileEntry *e = entryAt(panel, line->first + k);
				WMFont *font = panelFont(WMWidgetScreen(panel->win));
				int icon = gridIconSize(panel);
				int tw = WMIN(WMWidthOfString(font, e->shown, (int)strlen(e->shown)), panel->gridCellW - 2 * CELL_INSET);
				int wide = WMAX(icon, tw), cx = pad + k * panel->gridCellW;

				cx0 = cx + (panel->gridCellW - wide) / 2;
				cx1 = cx0 + wide;
				cy0 = line->y + GRID_PAD;
				cy1 = line->y + entryHeight(panel, e) - GRID_BOTTOM;
			}

			if (x1 >= cx0 && x0 < cx1 && y1 >= cy0 && y0 < cy1) {
				entryAt(panel, line->first + k)->marked = True;
				if (first < 0)
					first = line->first + k;
			}
		}
	}
	panel->gridSelected = first;
	updateStatus(panel);
	W_InvalidateView(panel->gridView);
}

/* a selection rectangle from x, y: what was chosen forgotten unless Control is held */
static void beginBand(WMFilePanel *panel, WMEvent *event)
{
	int n = entryCount(panel), i;

	W_DragForgetPress(WMWidgetScreen(panel->win));	/* a rectangle, not a drag of what is chosen */
	panel->banding = True;
	panel->bandAdd = (event->state & ControlMask) != 0;
	panel->bandX0 = panel->bandX1 = event->x;
	panel->bandY0 = panel->bandY1 = event->y;
	wfree(panel->bandBefore);
	panel->bandBefore = wmalloc(sizeof(Bool) * (size_t)WMAX(1, n));
	panel->bandCount = n;
	for (i = 0; i < n; i++)
		panel->bandBefore[i] = entryAt(panel, i)->marked;
	panel->pressIndex = -1;
	panel->anchor = -1;
	markBand(panel);
}

/* the rectangle follows the pointer; past the top or the bottom the view scrolls after it */
static void moveBand(WMFilePanel *panel, WMEvent *event)
{
	WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
	int y = event->y, most = (int)panel->gridView->size.height - (int)vis.size.height;

	panel->bandX1 = WMAX(0, WMIN(event->x, (int)panel->gridView->size.width - 1));
	panel->bandY1 = WMAX(0, WMIN(y, (int)panel->gridView->size.height - 1));
	if (y < vis.pos.y)
		WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(vis.pos.x, WMAX(0, y)));
	else if (y > vis.pos.y + (int)vis.size.height)
		WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(vis.pos.x, WMAX(0, WMIN(y - (int)vis.size.height, most))));
	markBand(panel);
}

static void endBand(WMFilePanel *panel)
{
	panel->banding = False;
	wfree(panel->bandBefore);
	panel->bandBefore = NULL;
	syncBrowser(panel);	/* the browser and the name field follow what is chosen */
}

static void gridEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int index;

	if (event->type == ButtonPress && panel->chosenDevice) {
		/* back to the files: no disk of the places chosen */
		forgetDevice(panel);
		updateStatus(panel);
	}
	if (event->type == KeyPress) {
		gridKey(panel, event);
		return;
	}
	if (event->type == MotionNotify && panel->banding) {
		if (event->state & Button1Mask)
			moveBand(panel, event);
		else
			endBand(panel);
		return;
	}
	if (event->type == MotionNotify) {
		/* an entry pressed and moved: dragged out (to another program too) */
		if ((event->state & Button1Mask) && panel->pressIndex >= 0 &&
		    abs(event->x - panel->pressX) + abs(event->y - panel->pressY) > DRAG_THRESHOLD) {
			panel->pressIndex = -1;
			WMDragImageFromView(panel->gridView, event);
		}
		return;
	}
	if (event->type == ButtonRelease) {
		panel->pressIndex = -1;
		if (panel->banding) {
			/* not moved: no rectangle, a click in the row */
			Bool click = abs(event->x - panel->bandX0) + abs(event->y - panel->bandY0) <= DRAG_THRESHOLD;

			index = panel->flags.rows && click ? gridEntryAt(panel, panel->bandX0, panel->bandY0) : -1;
			if (index >= 0 && panel->bandAdd) {
				/* as it was before the press, this one the other way */
				Bool was = index < panel->bandCount && panel->bandBefore[index];

				entryAt(panel, index)->marked = !was;
				panel->gridSelected = panel->anchor = index;
			}
			endBand(panel);
			if (index >= 0 && !panel->bandAdd)
				selectGridEntry(panel, index);
			W_InvalidateView(panel->gridView);
		}
		return;
	}
	if (event->type == ButtonPress && (event->button == Button4 || event->button == Button5)) {
		/* Control: the icons larger or smaller; else scrolled, a few lines a notch */
		if (event->state & ControlMask) {
			zoomBy(panel, event->button == Button4 ? 1 : -1);
		} else {
			WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);
			int step = W_WHEEL_LINES * (panel->flags.rows ? panel->gridCellH : panel->gridCellH / 2);
			int y = vis.pos.y + (event->button == Button4 ? -step : step);

			y = WMAX(0, WMIN(y, (int)panel->gridView->size.height - (int)vis.size.height));
			WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(vis.pos.x, y));
		}
		return;
	}
	if (event->type != ButtonPress || (event->button != Button1 && event->button != Button3))
		return;
	WMSetFocusToView(panel->gridView);
	index = gridEntryAt(panel, event->x, event->y);
	if (event->button == Button3) {
		/* the menu of what is chosen (the entry under the pointer if it is not), or of the folder */
		if (index < 0 || !entryAt(panel, index)->marked)
			selectGridEntry(panel, index);
		popUpContextMenu(panel, panel->gridView, event->x_root, event->y_root, (event->state & ShiftMask) != 0);
		return;
	}
	if (event->button == Button1 && entryHitAt(panel, event->x, event->y) < 0 && !(event->state & ShiftMask)) {
		if (panel->flags.rows && !(event->state & ControlMask) && WMIsDoubleClick(event) && index >= 0 &&
		    index == panel->gridSelected) {
			openGridEntry(panel, index);	/* the list: anywhere in its row */
			return;
		}
		/* a press on no entry: a selection rectangle (a click alone chooses the row of the list, of the grid nothing) */
		beginBand(panel, event);
		return;
	}
	if (event->state & ControlMask) {
		toggleEntry(panel, index);
		return;
	}
	if (event->state & ShiftMask) {
		selectRange(panel, index, False);
		return;
	}
	if (WMIsDoubleClick(event) && index >= 0 && index == panel->gridSelected) {
		openGridEntry(panel, index);
		return;
	}
	/* a press on one of several chosen keeps them, for a drag of all */
	if (index < 0 || !entryAt(panel, index)->marked || markedCount(panel) < 2)
		selectGridEntry(panel, index);
	else
		panel->gridSelected = index;
	panel->pressIndex = index;
	panel->pressX = event->x;
	panel->pressY = event->y;
}

/* the view shows the folder the browser is in, its file chosen */
static void syncGridFromBrowser(WMFilePanel *panel)
{
	int col = WMGetBrowserNumberOfColumns(panel->browser) - 1;
	WMListItem *item = col >= 0 ? WMGetBrowserSelectedItemInColumn(panel->browser, col) : NULL;
	char *dir = currentDirectory(panel);

	loadGrid(panel, dir);
	wfree(dir);
	if (item && !item->isBranch && panel->gridEntries) {
		int i, n = entryCount(panel);

		for (i = 0; i < n; i++)
			if (strcmp(entryAt(panel, i)->name, item->text) == 0) {
				entryAt(panel, i)->marked = True;
				panel->gridSelected = panel->anchor = i;
				showGridEntry(panel, i);
				break;
			}
	}
}

/* --- list and grid buttons ---------------------------------------------- */

/*
 * Their pictures are SVG documents drawn in the color of the text of the
 * palette, again when it changes: rows with a bullet each, four squares.
 */
static const char listViewSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><g fill='%s'>"
	"<rect x='1' y='2' width='2.5' height='2.5' rx='0.6'/><rect x='5' y='2.25' width='10' height='2' rx='1'/>"
	"<rect x='1' y='6.75' width='2.5' height='2.5' rx='0.6'/><rect x='5' y='7' width='10' height='2' rx='1'/>"
	"<rect x='1' y='11.5' width='2.5' height='2.5' rx='0.6'/><rect x='5' y='11.75' width='10' height='2' rx='1'/>"
	"</g></svg>";
static const char gridViewSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><g fill='%s'>"
	"<rect x='1.5' y='1.5' width='5.5' height='5.5' rx='1.2'/><rect x='9' y='1.5' width='5.5' height='5.5' rx='1.2'/>"
	"<rect x='1.5' y='9' width='5.5' height='5.5' rx='1.2'/><rect x='9' y='9' width='5.5' height='5.5' rx='1.2'/>"
	"</g></svg>";

static const char columnsViewSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><g fill='%s'>"
	"<rect x='1' y='2' width='4' height='12' rx='1'/><rect x='6' y='2' width='4' height='12' rx='1'/>"
	"<rect x='11' y='2' width='4' height='12' rx='1'/>"
	"</g></svg>";

/* arrows: back, forward */
#define ARROW_SVG(path) \
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><g fill='none' stroke='%s'" \
	" stroke-width='2' stroke-linecap='round' stroke-linejoin='round'><path d='" path "'/></g></svg>"
static const char backSVG[] = ARROW_SVG("M13 8H3.5M7.5 3.5L3 8l4.5 4.5");
static const char forwardSVG[] = ARROW_SVG("M3 8h9.5M8.5 3.5L13 8l-4.5 4.5");
static const char homeSVG[] = ARROW_SVG("M2 7.5L8 2.5l6 5M3.75 6.25V13.5h3.25V10h2v3.5h3.25V6.25");
static const char menuSVG[] = ARROW_SVG("M2.5 4h11M2.5 8h11M2.5 12h11");
static const char splitSVG[] = ARROW_SVG("M1.5 2.5h13v11h-13zM8 2.5v11");
static const char newFolderSVG[] = ARROW_SVG("M1.5 4V13h8M1.5 4V2.5h4.5l1.5 1.5h7V8M12 9.5v5M9.5 12h5");
#undef ARROW_SVG

typedef struct {
	const char *svg;
	uint32_t color;	/* the one it was drawn in */
	RImage *image;
} ViewIcon;

static RImage *renderViewIcon(const char *svg, uint32_t color)
{
	char hex[8], *doc;
	RImage *img;

	snprintf(hex, sizeof(hex), "#%06x", (unsigned)(color & 0xffffff));
	doc = wstrprintf(svg, hex);
	img = RRenderSVG(doc, strlen(doc), VIEW_ICON, VIEW_ICON);
	wfree(doc);
	return img;
}

static void drawViewIcon(WMPainter *p, int x, int y, void *data)
{
	ViewIcon *icon = data;
	uint32_t color = p->screen ? W_ColorToPixel(p->screen->text) : 0xff000000u;

	if (icon->image == NULL || icon->color != color) {
		if (icon->image)
			RReleaseImage(icon->image);
		icon->image = renderViewIcon(icon->svg, color);
		icon->color = color;
	}
	WMPaintRImage(p, icon->image, x, y);
}

static WMPixmap *viewIconPixmap(WMScreen *scr, ViewIcon *icon)
{
	RImage *img = renderViewIcon(icon->svg, W_ColorToPixel(scr->text));
	WMPixmap *pix;

	if (img == NULL)
		return NULL;
	pix = WMCreatePixmapFromRImage(scr, img, 0);
	RReleaseImage(img);
	if (pix) {
		pix->draw = drawViewIcon;
		pix->drawData = icon;
	}
	return pix;
}

static void showViewMode(WMFilePanel *panel)
{
	Bool list = panel->flags.grid && panel->flags.rows, grid = panel->flags.grid && !panel->flags.rows;

	{
		int v = list ? 0 : grid ? 1 : 2;
		static const char *const next[3] = {
			N_("List view: click for the grid (Ctrl+1, Ctrl+2, Ctrl+3)"),
			N_("Grid view: click for the columns (Ctrl+1, Ctrl+2, Ctrl+3)"),
			N_("Column view: click for the list (Ctrl+1, Ctrl+2, Ctrl+3)")
		};

		WMSetButtonImage(panel->viewButton, panel->viewPixmaps[v]);
		WMSetButtonAltImage(panel->viewButton, panel->viewPixmaps[v]);
		WMSetBalloonTextForView(_(next[v]), WMWidgetView(panel->viewButton));
	}
	if (panel->flags.grid) {
		WMUnmapWidget(panel->browser);
		WMMapWidget(panel->gridScroll);
	} else {
		if (panel->browserPath || panel->gridDir) {
			/* what the folder view chose, when it is still of the folder it views; else that folder */
			char *path = panel->browserPath;
			size_t n = panel->gridDir ? strlen(panel->gridDir) : 0;

			panel->browserPath = NULL;
			if (path == NULL || panel->gridDir == NULL || strncmp(path, panel->gridDir, n) != 0 ||
			    (path[n] != 0 && path[n] != '/')) {
				wfree(path);
				path = panel->gridDir ? wstrdup(panel->gridDir) : NULL;
			}
			if (path)
				WMSetBrowserPath(panel->browser, path);
			wfree(path);
		}
		WMUnmapWidget(panel->gridScroll);
		WMMapWidget(panel->browser);
	}
	if (list)
		W_MapView(panel->header);
	else
		W_UnmapView(panel->header);
	showZoom(panel);
}

void WMSetFilePanelView(WMFilePanel *panel, WMFilePanelView view)
{
	Bool wasFolderView = panel->flags.grid;

	if (!panel->applyingView)
		panel->columnsAfter = False;	/* chosen meanwhile: it stays */
	if (view == WFPColumnView && panel->virtualPaths) {
		/* the columns show folders: the one the listing came from */
		char *base = wstrdup(panel->virtualBase);

		WMSetFilePanelDirectory(panel, base);
		wfree(base);
	}
	panel->flags.grid = view != WFPColumnView;
	panel->flags.rows = view == WFPListView;
	rememberView(panel);
	showViewMode(panel);
	layout(panel);
	if (panel->flags.grid && !wasFolderView)
		syncGridFromBrowser(panel);	/* what the browser shows, now in the view */
	else if (panel->flags.grid)
		showGridEntry(panel, panel->gridSelected);
	showDirectory(panel);
}

WMFilePanelView WMGetFilePanelView(WMFilePanel *panel)
{
	return !panel->flags.grid ? WFPColumnView : panel->flags.rows ? WFPListView : WFPGridView;
}

void WMSetFilePanelGridView(WMFilePanel *panel, Bool flag)
{
	WMSetFilePanelView(panel, flag ? WFPGridView : WFPListView);
}

Bool WMGetFilePanelGridView(WMFilePanel *panel)
{
	return WMGetFilePanelView(panel) == WFPGridView;
}

void WMSetFilePanelVisibleColumns(WMFilePanel *panel, int count)
{
	panel->visibleColumns = WMAX(1, WMIN(MAX_COLUMNS, count));
	layout(panel);
}

static void viewButtonClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	WMFilePanelView v = WMGetFilePanelView(panel);

	(void)w;
	/* list, grid, columns, list... */
	WMSetFilePanelView(panel, v == WFPListView ? WFPGridView : v == WFPGridView ? WFPColumnView : WFPListView);
}

/* --- the location bar ---------------------------------------------------- */

/* %XX of a file:// URI back to bytes */
static char *normalizePath(const char *base, const char *path);

/* what was typed or pasted as a path from the root: ~, a file:// URI, relative to the folder viewed */
static char *typedPath(WMFilePanel *panel, const char *text)
{
	const char *start = text, *end = text + strlen(text);
	char *trimmed, *path, *base, *full;

	while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r')
		start++;
	while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r'))
		end--;
	trimmed = wstrndup(start, (size_t)(end - start));
	if (strncmp(trimmed, "file://", 7) == 0) {
		path = wpathfromfileuri(trimmed);
	} else if (trimmed[0] == '~' || trimmed[0] == '$') {
		path = wexpandpath(trimmed);
	} else {
		path = wstrdup(trimmed);
	}
	wfree(trimmed);
	if (*path == 0) {
		wfree(path);
		return NULL;
	}
	base = viewDirectory(panel);
	full = normalizePath(base, path);
	wfree(base);
	wfree(path);
	return full;
}

static void swallowKeys(WMEvent *event, void *data);
static void acceptCompletionLater(void *data);

static void endPathEditing(WMFilePanel *panel)
{
	if (!panel->flags.editingPath)
		return;
	panel->flags.editingPath = 0;
	WMUnmapWidget(panel->pathField);
	WMMapWidget(panel->pathLabel);
	showDirectory(panel);
	focusFiles(panel);
}

void WMFilePanelEditLocation(WMFilePanel *panel)
{
	char *dir;

	if (panel->flags.editingPath)
		return;
	dir = viewDirectory(panel);
	panel->flags.editingPath = 1;
	WMSetTextFieldText(panel->pathField, dir);
	wfree(panel->pathTyped);
	panel->pathTyped = wstrdup(dir);
	wfree(panel->pathCompletion);
	panel->pathCompletion = NULL;
	WMUnmapWidget(panel->pathLabel);
	WMMapWidget(panel->pathField);
	WMSetFocusToWidget(panel->pathField);
	/* all of it chosen: copied as it is, or replaced by what is typed or pasted */
	WMSelectTextFieldRange(panel->pathField, wmkrange(0, (int)strlen(dir)));
	wfree(dir);
}

/* icon: the name of the picture of what went wrong */
static void pathError(WMFilePanel *panel, const char *icon, const char *title, const char *msg)
{
	WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, icon, title, msg, _("OK"), NULL, NULL);
	/* back to the text, as it was, to correct it */
	WMSetFocusToWidget(panel->pathField);
}

/* Return in the location bar: there, a file's folder with the file chosen */
static void showServer(WMFilePanel *panel, const char *uri, const char *label);

static void goToTypedPath(WMFilePanel *panel)
{
	char *text = WMGetTextFieldText(panel->pathField), *path, *msg;
	struct stat st;
	W_Remote *server = W_RemoteParse(text);

	if (server) {
		/* a server's address (sftp://, smb://...): on the Network page, connected to from there */
		char *uri = W_RemoteToURI(server);

		W_RemoteFree(server);
		wfree(text);
		endPathEditing(panel);
		showServer(panel, uri, NULL);
		wfree(uri);
		return;
	}
	path = typedPath(panel, text);
	wfree(text);
	if (path == NULL) {
		endPathEditing(panel);
		return;
	}
	panel->flags.goingToPath = 1;
	if (stat(path, &st) != 0) {
		int err = errno;

		if (err == ENOENT || err == ENOTDIR) {
			msg = wstrprintf(_("The location \"%s\" does not exist."), path);
			pathError(panel, "folder-not-found", _("Location not found"), msg);
		} else {
			msg = wstrprintf(_("Can not open %s: %s"), path, strerror(err));
			pathError(panel, "folder-error", _("Error"), msg);
		}
		wfree(msg);
	} else if (S_ISDIR(st.st_mode)) {
		if (access(path, R_OK | X_OK) != 0) {
			msg = wstrprintf(_("Can not open %s: %s"), path, strerror(errno));
			pathError(panel, "folder-error", _("Error"), msg);
			wfree(msg);
		} else {
			endPathEditing(panel);
			goTo(panel, path, NULL);
		}
	} else {
		/* its folder, the file chosen in it as by a click */
		endPathEditing(panel);
		WMSetFilePanelDirectory(panel, path);
		WMSetTextFieldText(panel->fileField, strrchr(path, '/') + 1);
	}
	panel->flags.goingToPath = 0;
	wfree(path);
}

static void startSearch(WMFilePanel *panel, const char *what);

static void pathEditingEnded(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	if (!panel->flags.editingPath || panel->flags.goingToPath)
		return;
	switch (movement) {
	case WMReturnTextMovement:
		if (panel->searchMode) {
			char *what = WMGetTextFieldText(panel->pathField);

			panel->searchMode = 0;
			endPathEditing(panel);
			startSearch(panel, what);
			wfree(what);
		} else {
			goToTypedPath(panel);
		}
		break;
	case WMUpTextMovement:
	case WMDownTextMovement:
		break;
	case WMTabTextMovement:
		/* Tab takes the folder completed and goes on in it (the focus comes back once it has moved) */
		if (panel->pathCompletion) {
			if (panel->pathTabHandler == NULL)
				panel->pathTabHandler = WMAddIdleHandler(acceptCompletionLater, panel);
			break;
		}
		endPathEditing(panel);
		break;
	default:
		/* Escape, a click elsewhere: the path as it was */
		panel->searchMode = 0;
		endPathEditing(panel);
		break;
	}
}

/* --- completion of the location bar ------------------------------------------- */

/*
 * While a path is typed, the name being typed is completed with the first
 * folder (by name) of its folder that starts with it, the rest selected:
 * typing on replaces it (and completes again), Backspace takes it away,
 * Right, End, "/" or Tab take it ("/" and Tab with a "/" to go on in it),
 * Return goes there. Hidden folders only for a name typed with its dot.
 */

static void setPathText(WMFilePanel *panel, const char *text, int selectFrom)
{
	int len = (int)strlen(text);

	WMSetTextFieldText(panel->pathField, text);
	if (selectFrom >= 0 && selectFrom < len)
		WMSelectTextFieldRange(panel->pathField, wmkrange(selectFrom, len - selectFrom));
	else
		WMSetTextFieldCursorPosition(panel->pathField, (unsigned)len);
}

/* the completion taken, with a "/" after it: the next name is typed in it */
static void acceptCompletion(WMFilePanel *panel)
{
	char *text;

	if (panel->pathCompletion == NULL)
		return;
	text = wstrprintf("%s/", panel->pathCompletion);
	wfree(panel->pathCompletion);
	panel->pathCompletion = NULL;
	setPathText(panel, text, -1);
	wfree(panel->pathTyped);
	panel->pathTyped = text;
}

static void acceptCompletionLater(void *data)
{
	WMFilePanel *panel = data;

	panel->pathTabHandler = NULL;
	if (!panel->flags.editingPath)
		return;
	WMSetFocusToWidget(panel->pathField);
	acceptCompletion(panel);
}

/* the folder of what is typed: ~, relative to the folder viewed */
static char *folderOfTyped(WMFilePanel *panel, const char *part)
{
	char *expanded = part[0] == '~' || part[0] == '$' ? wexpandpath(part) : wstrdup(part);
	char *base = viewDirectory(panel), *path;

	path = normalizePath(base, *expanded ? expanded : ".");
	wfree(expanded);
	wfree(base);
	return path;
}

/* the first folder of dir (by name) whose name starts with prefix; NULL: none */
static char *matchingFolder(const char *dir, const char *prefix, Bool anyCase)
{
	DIR *d = opendir(dir);
	struct dirent *ent;
	size_t n = strlen(prefix);
	char *best = NULL;

	if (d == NULL)
		return NULL;
	while ((ent = readdir(d)) != NULL) {
		char *full;

		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		if (ent->d_name[0] == '.' && prefix[0] != '.')
			continue;
		if ((anyCase ? strncasecmp(ent->d_name, prefix, n) : strncmp(ent->d_name, prefix, n)) != 0)
			continue;
		if (best && strcmp(ent->d_name, best) >= 0)
			continue;
		full = joinPath(dir, ent->d_name);
		if (isDirectory(full)) {
			wfree(best);
			best = wstrdup(ent->d_name);
		}
		wfree(full);
	}
	closedir(d);
	return best;
}

static void pathTextChanged(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;
	char *text, *slash, *dirPart, *dir, *found;
	const char *prefix, *typed = panel->pathTyped ? panel->pathTyped : "";
	size_t len, typedLen = strlen(typed);

	(void)notif;
	if (!panel->flags.editingPath || panel->searchMode)	/* what is looked for is no path to complete */
		return;
	text = WMGetTextFieldText(panel->pathField);
	len = strlen(text);
	/* "/" typed over a completion: it is taken */
	if (panel->pathCompletion && len == typedLen + 1 && text[len - 1] == '/' &&
	    strncmp(text, typed, typedLen) == 0) {
		wfree(text);
		acceptCompletion(panel);
		return;
	}
	wfree(panel->pathCompletion);
	panel->pathCompletion = NULL;
	wfree(panel->pathTyped);
	panel->pathTyped = wstrdup(text);
	/* only when it grew at its end: not after Backspace, nor in the middle */
	if (len <= typedLen || WMGetTextFieldCursorPosition(panel->pathField) != len ||
	    strncmp(text, "file://", 7) == 0) {
		wfree(text);
		return;
	}
	slash = strrchr(text, '/');
	prefix = slash ? slash + 1 : text;
	if (*prefix == 0) {
		wfree(text);
		return;
	}
	dirPart = slash ? wstrndup(text, (size_t)(slash - text + 1)) : wstrdup("");
	dir = folderOfTyped(panel, dirPart);
	found = matchingFolder(dir, prefix, False);
	if (found == NULL)
		found = matchingFolder(dir, prefix, True);
	if (found && strcmp(found, prefix) != 0 && strlen(found) >= strlen(prefix)) {
		char *completed = wstrprintf("%s%s", dirPart, found);

		/* what was typed in the case of the folder's name, the rest chosen */
		setPathText(panel, completed, (int)len);
		panel->pathCompletion = completed;
	}
	wfree(found);
	wfree(dir);
	wfree(dirPart);
	wfree(text);
}

/* a click on the path: edit it; the keys the location bar passes on (Return, Escape) stop here,
 * not at the OK or Cancel buttons of the panel */
/* --- the path, a button for each folder ----------------------------------------------- */

typedef struct {
	char *path;	/* the folder it goes to */
	char *label;
	int x, w;
} PathPart;

/*
 * The buttons of the path shown, from the left: the file system ("/"), or
 * the home for what is in it, then each folder; when they do not fit, the
 * first ones folded into one ("\xe2\x80\xa6") that goes to the deepest of them.
 * Returns their count; free with freePathParts.
 */
static int pathParts(WMFilePanel *panel, PathPart **out)
{
	WMFont *font = panelFont(WMWidgetScreen(panel->win));
	const char *home = wgethomedir(), *dir = panel->pathShown ? panel->pathShown : "/";
	size_t hn = strlen(home);
	PathPart *parts = NULL;
	int n = 0, i, total, room = (int)WMWidgetView(panel->pathLabel)->size.width - PATH_PAD;
	const char *p;

	if (panel->virtualTitle) {
		/* a listing that is no folder: its title, which goes back to the folder it came from */
		parts = wmalloc(sizeof(PathPart));
		parts[0].path = wstrdup(panel->virtualBase);
		parts[0].label = wstrdup(panel->virtualTitle);
		parts[0].x = 0;
		parts[0].w = WMWidthOfString(font, parts[0].label, (int)strlen(parts[0].label)) + 2 * PATH_PAD;
		*out = parts;
		return 1;
	}
	/* the first: the home, or the root */
	if (hn > 1 && strncmp(dir, home, hn) == 0 && (dir[hn] == 0 || dir[hn] == '/')) {
		parts = wrealloc(parts, sizeof(PathPart) * (size_t)(n + 1));
		parts[n].path = wstrdup(home);
		parts[n++].label = wstrdup(_("Home"));
		p = dir + hn;
	} else {
		parts = wrealloc(parts, sizeof(PathPart) * (size_t)(n + 1));
		parts[n].path = wstrdup("/");
		parts[n++].label = wstrdup("/");
		p = dir;
	}
	while (*p) {
		const char *start, *end;

		while (*p == '/')
			p++;
		if (*p == 0)
			break;
		start = p;
		end = strchr(start, '/');
		if (end == NULL)
			end = start + strlen(start);
		parts = wrealloc(parts, sizeof(PathPart) * (size_t)(n + 1));
		parts[n].path = wstrndup(dir, (size_t)(end - dir));
		{
			char *name = wstrndup(start, (size_t)(end - start));

			parts[n++].label = displayName(name);
			wfree(name);
		}
		p = end;
	}
	/* their widths; the first ones folded while they do not fit (the last always shown) */
	for (i = 0; i < n; i++)
		parts[i].w = WMWidthOfString(font, parts[i].label, (int)strlen(parts[i].label)) + 2 * PATH_PAD;
	for (;;) {
		total = 0;
		for (i = 0; i < n; i++)
			total += parts[i].w + (i ? PATH_ARROW : 0);
		if (total <= room || n <= 2)
			break;
		/* the second one into the first: "..." standing for both */
		wfree(parts[0].label);
		wfree(parts[0].path);
		parts[0].label = wstrdup("\xe2\x80\xa6");
		parts[0].path = parts[1].path;
		parts[0].w = WMWidthOfString(font, parts[0].label, (int)strlen(parts[0].label)) + 2 * PATH_PAD;
		wfree(parts[1].label);
		memmove(&parts[1], &parts[2], sizeof(PathPart) * (size_t)(n - 2));
		n--;
	}
	for (i = 0, total = 0; i < n; i++) {
		parts[i].x = total;
		total += parts[i].w + PATH_ARROW;
	}
	*out = parts;
	return n;
}

static void freePathParts(PathPart *parts, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		wfree(parts[i].path);
		wfree(parts[i].label);
	}
	wfree(parts);
}

/* the button at x (-1: none, past the last one: the place to click to type a location) */
static int pathPartAt(WMFilePanel *panel, int x)
{
	PathPart *parts;
	int n = pathParts(panel, &parts), i, at = -1;

	for (i = 0; i < n; i++)
		if (x >= parts[i].x && x < parts[i].x + parts[i].w)
			at = i;
	freePathParts(parts, n);
	return at;
}

static void paintPath(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	PathPart *parts;
	int n = pathParts(panel, &parts), i, h = (int)view->size.height, fh = (int)WMFontHeight(font);
	WMColor *text = W_ListItemTextColor(scr, 0);

	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	for (i = 0; i < n; i++) {
		if (i == panel->pathHover)
			paintRoundRect(p, selectionTint(scr, view->backColor), parts[i].x, PATH_INSET, parts[i].w,
				       h - 2 * PATH_INSET, SEL_RADIUS);
		WMPaintString(p, font, i == n - 1 ? text : (scr->secondaryText ? scr->secondaryText : text),
			      parts[i].x + PATH_PAD, (h - fh) / 2, parts[i].label, (int)strlen(parts[i].label));
		if (i < n - 1)
			W_PaintBranchArrow(p, scr->disabledText, parts[i].x + parts[i].w + (PATH_ARROW - W_BRANCH_ARROW_SIZE) / 2,
					   (h - W_BRANCH_ARROW_SIZE) / 2);
	}
	freePathParts(parts, n);
}

/*
 * The path's events: a click on a button goes to its folder, after the
 * last one the location bar; the pointer on a button shows it
 */
static void swallowKeys(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int at;

	if (event->type == MotionNotify || event->type == LeaveNotify) {
		at = event->type == LeaveNotify ? -1 : pathPartAt(panel, event->x);
		if (at != panel->pathHover) {
			panel->pathHover = at;
			W_InvalidateView(WMWidgetView(panel->pathLabel));
		}
		return;
	}
	if (event->type != ButtonPress || event->button != Button1)
		return;
	at = pathPartAt(panel, event->x);
	if (at < 0) {
		WMFilePanelEditLocation(panel);
	} else {
		PathPart *parts;
		int n = pathParts(panel, &parts);

		if (at < n - 1 || panel->virtualTitle) {
			char *path = wstrdup(parts[at].path);

			freePathParts(parts, n);
			goTo(panel, path, NULL);
			wfree(path);
			focusFiles(panel);
			return;
		}
		freePathParts(parts, n);
		WMFilePanelEditLocation(panel);	/* the folder viewed: its location typed */
	}
}

static WMFilePanel *makeFilePanel(WMScreen *scr, const char *name, const char *title);
static WMFilePanel *makePanel(WMScreen *scr, const char *name, const char *title, WMFilePanel *owner);
static void splitClick(WMWidget *w, void *data);
static void paintDivider(WMView *view, WMPainter *p, void *data);
static void updatePlacesScroller(WMFilePanel *panel);

/* --- back and forward: up to the root, down again the way it came -------------- */

/*
 * Back is the folder above, up to the root; forward goes down again
 * through the folders that were opened, one at a time: the trail is the
 * deepest folder opened, kept while the folder viewed is on its way (one
 * of the folders it is in); another folder opened starts a new trail.
 */

/* dir is trail, or a folder trail is in */
static Bool onTrail(const char *dir, const char *trail)
{
	size_t n = strlen(dir);

	if (strcmp(dir, "/") == 0)
		return True;
	return strncmp(trail, dir, n) == 0 && (trail[n] == 0 || trail[n] == '/');
}

static void updateNavButtons(WMFilePanel *panel)
{
	char *dir;

	if (panel->backButton == NULL)
		return;
	dir = viewDirectory(panel);
	WMSetButtonEnabled(panel->backButton, strcmp(dir, "/") != 0);
	WMSetButtonEnabled(panel->forwardButton, panel->trail && strcmp(panel->trail, dir) != 0 &&
			   onTrail(dir, panel->trail));
	wfree(dir);
}

/* the folder viewed now: on the trail, or the start of a new one */
static void noteDirectory(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel);

	if (panel->trail == NULL || !onTrail(dir, panel->trail)) {
		wfree(panel->trail);
		panel->trail = dir;
	} else {
		wfree(dir);
	}
	updateNavButtons(panel);
}

/* a new trail from the folder viewed */
static void clearHistory(WMFilePanel *panel)
{
	wfree(panel->trail);
	panel->trail = NULL;
	noteDirectory(panel);
}

static void selectByName(WMFilePanel *panel, const char *dir, const char *name);

/* back: the folder above, the one left chosen in it */
static void goUp(WMFilePanel *panel)
{
	char *dir, *parent, *slash;

	if (panel->virtualPaths) {
		/* out of a search or the recent files: the folder it came from */
		char *base = wstrdup(panel->virtualBase);

		WMSetFilePanelDirectory(panel, base);
		wfree(base);
		return;
	}
	dir = viewDirectory(panel);
	if (strcmp(dir, "/") == 0) {
		wfree(dir);
		return;
	}
	parent = wstrdup(dir);
	slash = strrchr(parent, '/');
	if (slash == parent)
		slash[1] = 0;
	else if (slash)
		*slash = 0;
	goTo(panel, parent, panel->flags.grid ? strrchr(dir, '/') + 1 : NULL);
	wfree(parent);
	wfree(dir);
}

/* forward: one folder down the trail */
static void goDown(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel), *next, *end;
	size_t n = strcmp(dir, "/") == 0 ? 1 : strlen(dir) + 1;

	if (panel->trail == NULL || strcmp(panel->trail, dir) == 0 || !onTrail(dir, panel->trail)) {
		wfree(dir);
		return;
	}
	next = wstrdup(panel->trail);
	end = strchr(next + n, '/');
	if (end)
		*end = 0;
	goTo(panel, next, NULL);
	wfree(next);
	wfree(dir);
}

static void travel(WMFilePanel *panel, Bool back)
{
	if (back)
		goUp(panel);
	else
		goDown(panel);
}

static void navClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	travel(panel, w == panel->backButton);
}

/* --- the folder viewed, followed as it changes ------------------------------------ */

static WMFilePanel *livePanel(WMFilePanel *panel);

/* the changes that came, in the view: sorted, laid out, painted once */
static void changesIn(void *data)
{
	WMFilePanel *panel = data;
	int i, n;

	panel->changedHandler = NULL;
	if (panel->changedRead) {
		panel->changedRead = False;
		reloadPanel(panel);
		return;
	}
	/* what is chosen by where it now is: entries came and went */
	panel->gridSelected = -1;
	n = entryCount(panel);
	for (i = 0; i < n && panel->gridSelected < 0; i++)
		if (entryAt(panel, i)->marked)
			panel->gridSelected = i;
	sortEntries(panel);
	layoutGrid(panel);
	W_InvalidateView(panel->gridView);
	updateStatus(panel);
}

static void changesLater(WMFilePanel *panel)
{
	if (panel->changedHandler == NULL)
		panel->changedHandler = WMAddIdleHandler(changesIn, panel);
}

/* the entry named so in the folder view, -1 none */
static int entryNamed(WMFilePanel *panel, const char *name)
{
	int i, n = entryCount(panel);

	for (i = 0; i < n; i++)
		if (strcmp(entryAt(panel, i)->name, name) == 0)
			return i;
	return -1;
}

/*
 * An entry of the folder view taken away: laid out at once, the lines of
 * the view count the entries (one added waits: it comes after them)
 */
static void dropEntry(WMFilePanel *panel, int at)
{
	if (panel->dropTarget == entryAt(panel, at))
		panel->dropTarget = NULL;
	WMDeleteFromArray(panel->gridEntries, at);
	if (panel->changedHandler) {
		WMDeleteIdleHandler(panel->changedHandler);
		panel->changedHandler = NULL;
	}
	changesIn(panel);
}

/*
 * An entry of the folder viewed added, removed or changed: that one made
 * again (or taken away), not the folder read; the folder gone: the
 * nearest folder above it that is still there
 */
static void folderChanged(const char *dir, const char *name, int what, void *data)
{
	WMFilePanel *panel = livePanel(data);
	int at;

	if (panel == NULL)
		return;
	forgetReadFolders();
	if (what == W_FOLDER_GONE) {
		char *up = wstrdup(dir);

		while (!isDirectory(up) && strcmp(up, "/") != 0) {
			char *parent = parentOf(up);

			wfree(up);
			up = parent;
		}
		WMSetFilePanelDirectory(panel, up);
		wfree(up);
		return;
	}
	if (!panel->flags.grid || panel->gridDir == NULL || strcmp(panel->gridDir, dir) != 0 || panel->gridEntries == NULL) {
		panel->changedRead = True;	/* the columns: read again */
		changesLater(panel);
		return;
	}
	if (hasListing(panel, dir)) {
		refreshFromServer(panel);	/* changed from here: told by the server as it is now */
		return;
	}
	at = entryNamed(panel, name);
	if (what == W_FOLDER_REMOVED) {
		if (at >= 0)
			dropEntry(panel, at);
		return;
	} else {
		FileEntry *e = makeEntry(panel, dir, name, -1);

		if (e && panel->filter && !hasText(e->shown, panel->filter)) {
			freeEntry(e);
			e = NULL;
		}
		if (at >= 0 && e == NULL) {
			dropEntry(panel, at);
			return;
		} else if (at >= 0) {
			/* changed: what it is now, chosen still if it was */
			FileEntry *old = entryAt(panel, at);

			e->marked = old->marked;
			if (panel->dropTarget == old)
				panel->dropTarget = e;
			freeEntry(WMReplaceInArray(panel->gridEntries, at, e));
		} else if (e) {
			WMAddToArray(panel->gridEntries, e);
		}
	}
	changesLater(panel);
}

static W_Remote *serverAt(const char *path);
static void refreshFromServer(WMFilePanel *panel);
static void wantSpace(const char *mount);

/* the servers that do not tell their changes (no inotifywait there), until connected again */
static WMArray *quietServers;

static void stopRemoteWatch(WMFilePanel *panel)
{
	W_RemoteWatchStop(panel->remoteWatch);
	panel->remoteWatch = NULL;
	panel->remoteLive = False;
	stopRefreshing(panel);
	stopCounting(panel);
	stopTyping(panel);
}

/* a folder of a server being read again no longer wanted */
static void stopRefreshing(WMFilePanel *panel)
{
	W_RemoteAskCancel(panel->refreshAsk);
	panel->refreshAsk = NULL;
	panel->refreshAgain = False;
	wfree(panel->refreshChosen);
	panel->refreshChosen = NULL;
}

/* the folder viewed told again by its server: the view follows, what was counted kept */
static Bool refreshed(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	WMFilePanel *panel = data;
	Bool again = panel->refreshAgain;
	char *chosen;

	(void)a;
	(void)index;
	if (!over) {
		if (text)
			WMAddToArray(panel->listingComing, wstrdup(text));
		else
			panel->refreshFailed = value != 0;
		return True;
	}
	chosen = panel->refreshChosen;
	panel->refreshChosen = NULL;
	stopRefreshing(panel);
	if (!panel->refreshFailed && panel->gridDir) {
		takeListing(panel, panel->gridDir);
		reloadListed(panel);
		if (chosen)
			selectByName(panel, panel->gridDir, chosen);
	}
	wfree(chosen);
	if (again)
		refreshFromServer(panel);
	return False;
}

/*
 * The folder viewed changed on its server: told again by it in the
 * background, then shown. What changes meanwhile is told once, after; while
 * another folder is being opened this one is let be.
 */
static void refreshFromServer(WMFilePanel *panel)
{
	WMArray *one;

	if (panel->refreshAsk) {
		panel->refreshAgain = True;
		return;
	}
	if (panel->openAsk)
		return;
	if (!panel->flags.grid) {
		W_RemoteForget(panel->watchDir);
		reloadPanel(panel);
		return;
	}
	if (panel->gridDir == NULL)
		return;
	newListing(panel);
	panel->refreshFailed = True;
	one = WMCreateArray(1);
	WMAddToArray(one, panel->gridDir);
	panel->refreshAsk = W_RemoteAskStart(W_REMOTE_ASK_LIST, one, False, refreshed, panel);
	WMFreeArray(one);
}

static void serverTold(W_RemoteWatch *w, int what, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	if (what == W_REMOTE_WATCH_READY || what == W_REMOTE_WATCH_CHANGED) {
		/* ready: what changed between the reading and now, too */
		panel->remoteLive = True;
		refreshFromServer(panel);
		updateStatus(panel);
		return;
	}
	if (what == W_REMOTE_WATCH_NONE && panel->watchDir) {
		char *mount = W_RemoteMountOf(panel->watchDir);

		if (quietServers == NULL)
			quietServers = WMCreateArrayWithDestructor(2, wfree);
		if (mount)
			WMAddToArray(quietServers, mount);
	}
	W_RemoteWatchStop(panel->remoteWatch);
	panel->remoteWatch = NULL;
	panel->remoteLive = False;
	updateStatus(panel);
}

/* the folder of a server viewed: its changes told by the server, where it can */
static void watchOnServer(WMFilePanel *panel, const char *dir)
{
	char *mount = W_RemoteMountOf(dir);
	W_Remote *r;

	if (mount == NULL)
		return;
	wantSpace(mount);
	if (panel->flags.manager && !(quietServers && WMFindInArray(quietServers, sameText, mount) != WM_NOTFOUND) &&
	    (r = serverAt(dir)) != NULL) {
		panel->remoteWatch = W_RemoteWatchStart(r, serverTold, panel);
		W_RemoteFree(r);
	}
	wfree(mount);
}

/* the folder viewed watched, the one before not any more */
static void watchViewed(WMFilePanel *panel)
{
	char *dir;

	if (panel->virtualPaths) {
		/* no folder: nothing to watch */
		stopRemoteWatch(panel);
		W_UnwatchFolder(panel->watch);
		panel->watch = NULL;
		wfree(panel->watchDir);
		panel->watchDir = NULL;
		return;
	}
	dir = viewDirectory(panel);
	if (panel->watchDir && strcmp(panel->watchDir, dir) == 0) {
		wfree(dir);
		return;
	}
	W_UnwatchFolder(panel->watch);
	wfree(panel->watchDir);
	panel->watch = W_WatchFolder(dir, folderChanged, panel);
	panel->watchDir = dir;
	stopRemoteWatch(panel);
	watchOnServer(panel, dir);
}

/* --- a listing that is no folder: found by a search, the recent files ------------------ */

static int compareStrings(const void *a, const void *b);

static int sameText(const void *item, const void *cdata)
{
	return strcmp(item, cdata) == 0;
}

/* the entries of the paths of the listing, each shown by its name */
static WMArray *virtualEntries(WMFilePanel *panel)
{
	WMArray *entries = WMCreateArrayWithDestructor((int)WMGetArrayItemCount(panel->virtualPaths) + 1, freeEntry);
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(panel->virtualPaths, path, iter) {
		FileEntry *e = path[0] == '/' && path[1] ? makeEntry(panel, "/", path + 1, -1) : NULL;

		if (e) {
			wfree(e->shown);
			e->shown = displayName(baseName(path));
			WMAddToArray(entries, e);
		}
	}
	return entries;
}

static void stopSearch(WMFilePanel *panel);

/* back to folders: the listing forgotten (its search stopped) */
static void hideNetwork(WMFilePanel *panel);

static void leaveVirtual(WMFilePanel *panel)
{
	stopSearch(panel);
	hideNetwork(panel);
	if (panel->virtualPaths)
		WMFreeArray(panel->virtualPaths);
	panel->virtualPaths = NULL;
	wfree(panel->virtualTitle);
	panel->virtualTitle = NULL;
	wfree(panel->virtualBase);
	panel->virtualBase = NULL;
	panel->virtualRecent = False;
}

/* the listing shown (paths taken), in the list or the grid; base: where Back, Escape and the columns go */
static void showVirtual(WMFilePanel *panel, const char *title, const char *base, WMArray *paths)
{
	char *keep = wstrdup(base);

	leaveVirtual(panel);
	if (!panel->flags.grid) {
		/* for this listing only: no choice of the person's */
		Bool applying = panel->applyingView;

		panel->applyingView = True;
		WMSetFilePanelView(panel, WFPListView);
		panel->applyingView = applying;
		panel->columnsAfter = True;
	}
	panel->virtualPaths = paths;
	panel->virtualTitle = wstrdup(title);
	panel->virtualBase = keep;
	wfree(panel->filter);
	panel->filter = NULL;
	loadGrid(panel, "/");
	syncBrowser(panel);
	showDirectory(panel);
	layout(panel);
	W_InvalidateView(panel->gridView);
}

/* a path found added to the listing as it comes */
static void addVirtual(WMFilePanel *panel, const char *path)
{
	FileEntry *e = path[0] == '/' && path[1] ? makeEntry(panel, "/", path + 1, -1) : NULL;

	WMAddToArray(panel->virtualPaths, wstrdup(path));
	if (e == NULL)
		return;
	wfree(e->shown);
	e->shown = displayName(baseName(path));
	if (panel->gridEntries)
		WMAddToArray(panel->gridEntries, e);
	else
		freeEntry(e);
	changesLater(panel);
}

/*
 * The recent files (recently-used.xbel of $XDG_DATA_HOME, the file the
 * programs share): those still there, the last used first
 */
static WMArray *recentFiles(void)
{
	char *path = wxdguserdir(WXDGData, "recently-used.xbel"), *text = NULL, *p;
	WMArray *found = WMCreateArrayWithDestructor(32, wfree), *out;
	FILE *f = fopen(path, "r");
	size_t len = 0, cap = 0, n;
	int i;

	wfree(path);
	if (f) {
		char buf[8192];

		while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
			if (len + n + 1 > cap) {
				cap = (len + n + 1) * 2;
				text = wrealloc(text, cap);
			}
			memcpy(text + len, buf, n);
			len += n;
		}
		fclose(f);
	}
	if (text)
		text[len] = 0;
	/* <bookmark href="file:///..." ... modified="2026-11-28T20:00:00Z">: "modified href" to sort them */
	for (p = text; p && (p = strstr(p, "<bookmark ")) != NULL; p++) {
		char *end = strchr(p, '>'), *href, *mod, *uri, *file;
		char stamp[64] = "";

		if (end == NULL)
			break;
		*end = 0;
		href = strstr(p, " href=\"");
		mod = strstr(p, " modified=\"");
		if (href) {
			char *close = strchr(href + 7, '"');

			if (close) {
				uri = wstrndup(href + 7, (size_t)(close - href - 7));
				if (mod)
					snprintf(stamp, sizeof(stamp), "%.*s", (int)strcspn(mod + 11, "\""), mod + 11);
				file = wpathfromfileuri(uri);
				if (file && access(file, F_OK) == 0)
					WMAddToArray(found, wstrprintf("%s %s", stamp, file));
				wfree(file);
				wfree(uri);
			}
		}
		*end = '>';
		p = end;
	}
	wfree(text);
	/* the latest first (the dates are ISO 8601: they sort as text) */
	WMSortArray(found, compareStrings);
	out = WMCreateArrayWithDestructor((int)WMGetArrayItemCount(found) + 1, wfree);
	for (i = (int)WMGetArrayItemCount(found) - 1; i >= 0 && (int)WMGetArrayItemCount(out) < RECENT_MAX; i--) {
		const char *line = WMGetFromArray(found, i), *file = strchr(line, ' ');

		if (file && WMFindInArray(out, sameText, (void *)(file + 1)) == WM_NOTFOUND)
			WMAddToArray(out, wstrdup(file + 1));
	}
	WMFreeArray(found);
	return out;
}

static void showRecent(WMFilePanel *panel)
{
	char *base = panel->virtualBase ? wstrdup(panel->virtualBase) : viewDirectory(panel);

	showVirtual(panel, _("Recent"), base, recentFiles());
	panel->virtualRecent = True;
	W_InvalidateView(WMWidgetView(panel->placesArea));
	wfree(base);
}

/*
 * A search: what is looked for (words all in the name, the case not
 * counting; type:, size:>N, size:<N with k M G, after: and before: a date
 * YYYY-MM-DD, content: a text in the file), in the folder it began in and
 * all those inside it, walked a few milliseconds at a time between the
 * events, what is found shown as it comes
 */
typedef struct Search {
	WMArray *words;	/* char* */
	char *type, *content, *query;
	off_t minSize, maxSize;	/* -1: not asked */
	time_t after, before;	/* 0: not asked */
	WMArray *dirs;	/* the folders still to walk */
	int found;
	WMHandlerID handler;
} Search;

/* "10M", "512k", "3": bytes */
static off_t sizeOfText(const char *s)
{
	double v = atof(s);
	const char *u = s + strspn(s, "0123456789.");

	switch (*u) {
	case 'k':
	case 'K':
		v *= 1024;
		break;
	case 'm':
	case 'M':
		v *= 1024 * 1024;
		break;
	case 'g':
	case 'G':
		v *= 1024.0 * 1024 * 1024;
		break;
	default:
		break;
	}
	return (off_t)v;
}

/* "YYYY-MM-DD": the start of that day, local time; 0 when not a date */
static time_t dateOfText(const char *s)
{
	struct tm tm;

	memset(&tm, 0, sizeof(tm));
	if (sscanf(s, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3)
		return 0;
	tm.tm_year -= 1900;
	tm.tm_mon -= 1;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

static void freeSearch(Search *q)
{
	if (q == NULL)
		return;
	if (q->handler)
		WMDeleteIdleHandler(q->handler);
	WMFreeArray(q->words);
	if (q->dirs)
		WMFreeArray(q->dirs);
	wfree(q->type);
	wfree(q->content);
	wfree(q->query);
	wfree(q);
}

static Search *parseSearch(const char *text)
{
	Search *q = wmalloc(sizeof(Search));
	char *copy = wstrdup(text), *word, *save = NULL;

	q->words = WMCreateArrayWithDestructor(4, wfree);
	q->minSize = q->maxSize = -1;
	q->query = wstrdup(text);
	for (word = strtok_r(copy, " \t", &save); word; word = strtok_r(NULL, " \t", &save)) {
		if (strncmp(word, "type:", 5) == 0 && word[5])
			q->type = wstrdup(word + 5);
		else if (strncmp(word, "size:>", 6) == 0)
			q->minSize = sizeOfText(word + 6);
		else if (strncmp(word, "size:<", 6) == 0)
			q->maxSize = sizeOfText(word + 6);
		else if (strncmp(word, "after:", 6) == 0)
			q->after = dateOfText(word + 6);
		else if (strncmp(word, "before:", 7) == 0)
			q->before = dateOfText(word + 7);
		else if (strncmp(word, "content:", 8) == 0 && word[8])
			q->content = wstrdup(word + 8);
		else
			WMAddToArray(q->words, wstrdup(word));
	}
	wfree(copy);
	return q;
}

/* the file at path has text (the case of ASCII letters not counting), within its first bytes */
static Bool fileHasText(const char *path, const char *text)
{
	int fd = open(path, O_RDONLY);
	size_t n = strlen(text), have = 0;
	char *buf;
	ssize_t got;
	Bool found = False;

	if (fd < 0)
		return False;
	buf = wmalloc(SEARCH_CONTENT_BYTES + 1);
	while (have < SEARCH_CONTENT_BYTES && (got = read(fd, buf + have, SEARCH_CONTENT_BYTES - have)) > 0)
		have += (size_t)got;
	close(fd);
	buf[have] = 0;
	if (memchr(buf, 0, have) == NULL) {	/* text only */
		size_t i;

		for (i = 0; i + n <= have && !found; i++)
			found = strncasecmp(buf + i, text, n) == 0;
	}
	wfree(buf);
	return found;
}

/* an entry (its name, its stat) is what is looked for */
static Bool searchMatches(Search *q, const char *path, const char *name, const struct stat *st)
{
	WMArrayIterator iter;
	char *word;

	WM_ITERATE_ARRAY(q->words, word, iter)
		if (!hasText(name, word))
			return False;
	if (q->type) {
		const char *t = S_ISDIR(st->st_mode) ? "inode/directory" : typeOfFile(path);

		if (t == NULL || !hasText(t, q->type))
			return False;
	}
	if (q->minSize >= 0 && (S_ISDIR(st->st_mode) || st->st_size <= q->minSize))
		return False;
	if (q->maxSize >= 0 && (S_ISDIR(st->st_mode) || st->st_size >= q->maxSize))
		return False;
	if (q->after && st->st_mtime < q->after)
		return False;
	if (q->before && st->st_mtime >= q->before)
		return False;
	if (q->content && (!S_ISREG(st->st_mode) || !fileHasText(path, q->content)))
		return False;
	return True;
}

/* folders walked a few milliseconds at a time; the rest the next time the events leave room */
static void searchSome(void *data)
{
	WMFilePanel *panel = data;
	Search *q = panel->search;
	long start = wgetmilliseconds();

	q->handler = NULL;
	while (WMGetArrayItemCount(q->dirs) > 0 && q->found < SEARCH_MAX) {
		char *dir = WMPopFromArray(q->dirs);
		DIR *d = opendir(dir);
		struct dirent *ent;

		while (d && (ent = readdir(d)) != NULL) {
			char *path;
			struct stat st;

			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
				continue;
			if (ent->d_name[0] == '.' && !panel->flags.showAllFiles)
				continue;
			path = joinPath(dir, ent->d_name);
			/* the folders inside, not those links lead to (no loops, no other disks by them) */
			if (lstat(path, &st) == 0) {
				if (S_ISDIR(st.st_mode))
					WMAddToArray(q->dirs, wstrdup(path));
				if (searchMatches(q, path, ent->d_name, &st)) {
					addVirtual(panel, path);
					q->found++;
				}
			}
			wfree(path);
		}
		if (d)
			closedir(d);
		wfree(dir);
		if (wgetmilliseconds() - start > COUNT_BUDGET_MS)
			break;
	}
	if (WMGetArrayItemCount(q->dirs) > 0 && q->found < SEARCH_MAX)
		q->handler = WMAddIdleHandler(searchSome, panel);
	else {
		WMFreeArray(q->dirs);
		q->dirs = NULL;	/* done */
	}
	updateStatus(panel);
}

static void stopSearch(WMFilePanel *panel)
{
	freeSearch(panel->search);
	panel->search = NULL;
}

/* what was typed looked for in the folder viewed (the one a listing came from) and those inside it */
static void startSearch(WMFilePanel *panel, const char *what)
{
	char *base, *title;
	Search *q;

	if (what == NULL || *what == 0)
		return;
	base = panel->virtualBase ? wstrdup(panel->virtualBase) : viewDirectory(panel);
	q = parseSearch(what);
	title = wstrprintf(_("Search: %s"), what);
	showVirtual(panel, title, base, WMCreateArrayWithDestructor(32, wfree));
	wfree(title);
	q->dirs = WMCreateArrayWithDestructor(64, wfree);
	WMAddToArray(q->dirs, wstrdup(base));
	panel->search = q;
	q->handler = WMAddIdleHandler(searchSome, panel);
	wfree(base);
	updateStatus(panel);
}

/* Ctrl+F: the location bar takes what to look for */
static void editSearch(WMFilePanel *panel)
{
	const char *last = panel->search ? panel->search->query : "";

	WMFilePanelEditLocation(panel);
	panel->searchMode = 1;
	/* the last search, chosen: typing replaces it, Return looks again */
	WMSetTextFieldText(panel->pathField, last);
	WMSelectTextFieldRange(panel->pathField, wmkrange(0, (int)strlen(last)));
}

/* the status of a listing that is no folder: searching, found */
static char *virtualStatus(WMFilePanel *panel)
{
	int n = panel->virtualPaths ? (int)WMGetArrayItemCount(panel->virtualPaths) : 0;

	if (panel->search && panel->search->dirs)
		return wstrprintf(_("Searching\xe2\x80\xa6 %d found"), n);
	if (panel->search)
		return n == 1 ? wstrdup(_("1 found")) : wstrprintf(_("%d found"), n);
	if (panel->networkShown) {
		n = panel->netServers ? (int)WMGetArrayItemCount(panel->netServers) : 0;
		return n == 1 ? wstrdup(_("1 server")) : wstrprintf(_("%d servers"), n);
	}
	return n == 1 ? wstrdup(_("1 recent file")) : wstrprintf(_("%d recent files"), n);
}

/* --- reading again, hidden files ------------------------------------------- */

/* the folders shown read again (after a change in them), what was chosen kept when it still is */
static void reloadNow(WMFilePanel *panel)
{
	char *path = WMGetBrowserPath(panel->browser);
	char *gridDir = panel->gridDir ? wstrdup(panel->gridDir) : NULL;
	WMArray *chosen = WMCreateArrayWithDestructor(4, wfree);
	int i, n = entryCount(panel);

	forgetReadFolders();	/* read again from the disk */

	for (i = 0; panel->flags.grid && i < n; i++)
		if (entryAt(panel, i)->marked)
			WMAddToArray(chosen, wstrdup(entryAt(panel, i)->name));
	/* the columns, when shown (the folder view's are set as they are shown again) */
	if (!panel->flags.grid)
		WMSetBrowserPath(panel->browser, path && *path ? path : "/");
	if (panel->flags.grid) {
		if (gridDir && (hasListing(panel, gridDir) || isDirectory(gridDir))) {
			WMRect vis = WMGetScrollViewVisibleRect(panel->gridScroll);

			loadGrid(panel, gridDir);
			/* what was chosen chosen again, where the view was */
			n = entryCount(panel);
			for (i = 0; i < n; i++) {
				char *name;
				WMArrayIterator iter;

				WM_ITERATE_ARRAY(chosen, name, iter)
					if (strcmp(name, entryAt(panel, i)->name) == 0) {
						entryAt(panel, i)->marked = True;
						panel->gridSelected = panel->anchor = i;
					}
			}
			WMScrollViewScrollPoint(panel->gridScroll, vis.pos);
			syncBrowser(panel);
		} else {
			syncGridFromBrowser(panel);
		}
	}
	showDirectory(panel);
	layout(panel);
	WMFreeArray(chosen);
	wfree(gridDir);
	wfree(path);
}

/* the view made again of the listing its server told */
static void reloadListed(WMFilePanel *panel)
{
	reloadNow(panel);
}

/* the folder viewed read again: one of a server told again by it, in the background */
static void reloadPanel(WMFilePanel *panel)
{
	if (panel->flags.grid && panel->flags.manager && panel->virtualPaths == NULL && panel->gridDir &&
	    onServer(panel->gridDir) && !(panel->applyingView && hasListing(panel, panel->gridDir)))
		refreshFromServer(panel);
	else
		reloadNow(panel);
}

static void setShowHidden(WMFilePanel *panel, Bool flag)
{
	panel->flags.showAllFiles = flag ? 1 : 0;
	reloadPanel(panel);
	rememberView(panel);
}

void WMSetFilePanelShowsHiddenFiles(WMFilePanel *panel, Bool flag)
{
	setShowHidden(panel, flag);
}

Bool WMGetFilePanelShowsHiddenFiles(WMFilePanel *panel)
{
	return panel->flags.showAllFiles;
}

/* an entry of dir chosen by its name, in the view shown */
static void selectByName(WMFilePanel *panel, const char *dir, const char *name)
{
	if (panel->refreshAsk && panel->flags.grid && panel->gridDir && strcmp(panel->gridDir, dir) == 0) {
		/* being told again by its server: chosen then, it may not be there yet */
		char *own = wstrdup(name);

		wfree(panel->refreshChosen);
		panel->refreshChosen = own;
	}
	if (panel->flags.grid && panel->gridDir && strcmp(panel->gridDir, dir) == 0 && panel->gridEntries) {
		int i, n = (int)WMGetArrayItemCount(panel->gridEntries);

		for (i = 0; i < n; i++)
			if (strcmp(((FileEntry *)WMGetFromArray(panel->gridEntries, i))->name, name) == 0) {
				selectGridEntry(panel, i);
				showGridEntry(panel, i);
				return;
			}
	} else if (!panel->flags.grid) {
		char *path = joinPath(dir, name);

		if (WMSetBrowserPath(panel->browser, path) == NULL) {
			WMListItem *item;
			int col = WMGetBrowserSelectedColumn(panel->browser);

			item = col >= 0 ? WMGetBrowserSelectedItemInColumn(panel->browser, col) : NULL;
			if (item && (!item->isBranch || panel->flags.canChooseDirectories))
				WMSetTextFieldText(panel->fileField, item->text);
			showDirectory(panel);
			layout(panel);
		}
		wfree(path);
	}
}

/* --- what the operations act on ----------------------------------------------- */

/* the paths of the entries chosen (none: the folder viewed is what an operation is for) */
static WMArray *chosenPaths(WMFilePanel *panel)
{
	WMArray *paths = WMCreateArrayWithDestructor(4, wfree);

	if (panel->flags.menuForFolder && !panel->flags.grid)
		return paths;
	if (panel->flags.grid) {
		int i, n = entryCount(panel);

		for (i = 0; i < n; i++)
			if (entryAt(panel, i)->marked)
				WMAddToArray(paths, joinPath(panel->gridDir, entryAt(panel, i)->name));
	} else {
		int col = WMGetBrowserSelectedColumn(panel->browser);
		WMList *list = col >= 0 ? WMGetBrowserListInColumn(panel->browser, col) : NULL;

		if (list) {
			WMArray *items = WMGetListSelectedItems(list);
			char *dir = directoryOfColumn(panel->browser, col + 1);
			WMArrayIterator iter;
			WMListItem *item;

			WM_ITERATE_ARRAY(items, item, iter)
				WMAddToArray(paths, joinPath(dir, item->text));
			wfree(dir);
		}
	}
	return paths;
}

static const char *baseName(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash && slash[1] ? slash + 1 : path;
}

static char *parentOf(const char *path)
{
	char *dir = wstrdup(path), *slash = strrchr(dir, '/');

	if (slash == dir)
		slash[1] = 0;
	else if (slash)
		*slash = 0;
	return dir;
}

static void errorAlert(WMFilePanel *panel, const char *fmt, const char *path, const char *why)
{
	char *shown = displayName(path), *msg = wstrprintf(fmt, shown, why);

	WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "document-error", _("Error"), msg, _("OK"),
				    NULL, NULL);
	wfree(msg);
	wfree(shown);
}

/* --- clipboard: cut, copy, paste ---------------------------------------------- */

/*
 * The paths cut or copied, for every panel of the program, offered on the
 * clipboard as the other file managers exchange them: COPIED_FILES_TYPE
 * ("copy" or "cut", then a file:// URI a line), text/uri-list, and the
 * paths as text. Forgotten when another program takes the clipboard.
 */
#define COPIED_FILES_TYPE "x-special/gnome-copied-files"

static WMArray *clipPaths;
static Bool clipCut;

static const char *const clipTypes[] = {
	COPIED_FILES_TYPE, "text/uri-list", "text/plain;charset=utf-8", "text/plain", "UTF8_STRING", NULL
};

/* each path as a file:// URI after head, each followed by sep (the last too when last): new */
static char *clipText(const char *head, Bool uris, const char *sep, Bool last)
{
	char *text = wstrdup(head ? head : "");
	int i, n = clipPaths ? (int)WMGetArrayItemCount(clipPaths) : 0;

	for (i = 0; i < n; i++) {
		char *item = uris ? wfileuri(WMGetFromArray(clipPaths, i)) : wstrdup(WMGetFromArray(clipPaths, i));
		char *more = wstrprintf("%s%s%s", text, item, i < n - 1 || last ? sep : "");

		wfree(item);
		wfree(text);
		text = more;
	}
	return text;
}

static WMData *convertClip(WMView *view, WMSelectionType selection, const char *mime, void *cdata)
{
	char *text;
	WMData *data;

	(void)view;
	(void)selection;
	(void)cdata;
	if (clipPaths == NULL)
		return NULL;
	if (strcmp(mime, COPIED_FILES_TYPE) == 0)
		text = clipText(clipCut ? "cut\n" : "copy\n", True, "\n", False);
	else if (strcmp(mime, "text/uri-list") == 0)
		text = clipText(NULL, True, "\r\n", True);
	else
		text = clipText(NULL, False, "\n", False);
	data = WMCreateDataWithBytes(text, (unsigned)strlen(text));
	wfree(text);
	return data;
}

static void clipLost(WMView *view, WMSelectionType selection, void *cdata)
{
	(void)view;
	(void)selection;
	(void)cdata;
	if (clipPaths)
		WMFreeArray(clipPaths);
	clipPaths = NULL;
}

static void setClipboard(WMFilePanel *panel, Bool cut)
{
	WMArray *paths = chosenPaths(panel);
	WMSelectionProcs procs;

	if (WMGetArrayItemCount(paths) == 0) {
		WMFreeArray(paths);
		return;
	}
	memset(&procs, 0, sizeof(procs));
	procs.convertSelection = convertClip;
	procs.selectionLost = clipLost;
	/* taken first: our own list, owned before, is let go by it */
	WMCreateSelectionHandlerWithTypes(WMWidgetView(panel->win), WMSelectionClipboard, &procs, NULL, clipTypes);
	if (clipPaths)
		WMFreeArray(clipPaths);
	clipPaths = paths;
	clipCut = cut;
}


/* --- undo and redo ------------------------------------------------------------- */

/*
 * What the operations of the program did, to be undone (Ctrl+Z) and done
 * again (Ctrl+Shift+Z), one history for every window as the clipboard is.
 * A step is what one operation did, its actions in order:
 *   UNDO_MOVE    a moved (renamed) to b: undone b back to a
 *   UNDO_TRASH   a went to the Trash, b its place there: undone restored
 *   UNDO_CREATE  a was made (a copy, a new folder or file, a link): undone
 *                to the Trash (b), done again restored from there
 * Nothing is ever deleted for good by undoing: what was made goes to the Trash.
 */
typedef struct {
	int kind;
	char *a, *b;
} UndoAction;

typedef struct {
	char *title;	/* "Move", "Copy"...: Undo Move */
	WMArray *actions;	/* UndoAction* */
} UndoStep;

static WMArray *undoSteps, *redoSteps;	/* UndoStep*, the last at the end */
static UndoStep *recording;	/* the step of the operation being done */
static int recordingDepth;	/* operations inside it (a move into a new folder: the folder, the move) */

static void freeUndoAction(void *data)
{
	UndoAction *u = data;

	wfree(u->a);
	wfree(u->b);
	wfree(u);
}

static void freeUndoStep(void *data)
{
	UndoStep *s = data;

	wfree(s->title);
	WMFreeArray(s->actions);
	wfree(s);
}

/* an operation begins: what it does is recorded under its title (already translated) */
static void undoBegin(const char *title)
{
	recordingDepth++;
	if (recording)
		return;	/* inside another one: one step for both */
	recording = wmalloc(sizeof(UndoStep));
	recording->title = wstrdup(title);
	recording->actions = WMCreateArrayWithDestructor(4, freeUndoAction);
}

static void undoRecord(int kind, const char *a, const char *b)
{
	UndoAction *u;

	if (recording == NULL || a == NULL)
		return;
	u = wmalloc(sizeof(UndoAction));
	u->kind = kind;
	u->a = wstrdup(a);
	u->b = b ? wstrdup(b) : NULL;
	WMAddToArray(recording->actions, u);
}

/* the operation done: its step on the history (none when it did nothing); what was undone can not be redone now */
static void undoEnd(void)
{
	UndoStep *step = recording;

	if (--recordingDepth > 0)
		return;	/* the operation it is part of goes on */
	recordingDepth = 0;
	recording = NULL;
	if (step == NULL)
		return;
	if (WMGetArrayItemCount(step->actions) == 0) {
		freeUndoStep(step);
		return;
	}
	if (undoSteps == NULL)
		undoSteps = WMCreateArrayWithDestructor(16, freeUndoStep);
	if (WMGetArrayItemCount(undoSteps) >= UNDO_STEPS)
		WMDeleteFromArray(undoSteps, 0);
	WMAddToArray(undoSteps, step);
	if (redoSteps)
		WMEmptyArray(redoSteps);
}

/* one action done (forward) or undone; NULL when it was, else why not */
static const char *undoApply(UndoAction *u, Bool forward)
{
	const char *why;
	char *where = NULL;
	Bool toTrash = (u->kind == UNDO_TRASH) == forward;

	if (u->kind == UNDO_MOVE)
		return forward ? W_FileMove(u->a, u->b) : W_FileMove(u->b, u->a);
	if (!toTrash)
		return u->b ? W_FileRestore(u->b) : _("It is not in the Trash");
	why = W_FileTrashTo(u->a, &where);
	if (why == NULL) {
		wfree(u->b);
		u->b = where;
	}
	return why;
}

/* the last step undone (undo) or done again: its actions the other way, the last first when undoing */
static void undoStep(WMFilePanel *panel, Bool undo)
{
	WMArray *from = undo ? undoSteps : redoSteps, **to = undo ? &redoSteps : &undoSteps;
	UndoStep *step;
	int i, n;

	if (from == NULL || WMGetArrayItemCount(from) == 0) {
		WMBell(WMWidgetScreen(panel->win));
		return;
	}
	step = WMPopFromArray(from);	/* not freed: it moves to the other history */
	n = (int)WMGetArrayItemCount(step->actions);
	for (i = 0; i < n; i++) {
		UndoAction *u = WMGetFromArray(step->actions, undo ? n - 1 - i : i);
		const char *why = undoApply(u, !undo);

		if (why)
			errorAlert(panel, undo ? _("Can not undo for %s: %s") : _("Can not redo for %s: %s"),
				   undo && u->kind == UNDO_MOVE ? u->b : u->a, why);
	}
	if (*to == NULL)
		*to = WMCreateArrayWithDestructor(16, freeUndoStep);
	WMAddToArray(*to, step);
	reloadPanels();
	trashChanged();
}

/* the title of what Ctrl+Z (or Ctrl+Shift+Z) would do, NULL when nothing */
static const char *undoTitle(Bool undo)
{
	WMArray *a = undo ? undoSteps : redoSteps;

	return a && WMGetArrayItemCount(a) > 0 ? ((UndoStep *)WMGetFromArray(a, WMGetArrayItemCount(a) - 1))->title : NULL;
}


/*
 * The paths copied or moved into dir: a copy into its own folder takes a
 * free name ("name (copy).ext"); a name taken otherwise is asked about.
 * The name of the last one done, for it to be chosen (NULL: none).
 */
/* a job of the panel's ended: what it did on the history (one step), its errors told, what it made chosen */
typedef struct {
	WMFilePanel *panel;
	char *title;
	char *dir;	/* where it made things: the last one chosen there */
	char *created;	/* a command's: what it makes (an archive, a folder of what was in one) */
	Bool tidyTrash;	/* the Trash emptied: the info of what went, deleted at its end */
} JobContext;

static WMFilePanel *livePanel(WMFilePanel *panel);

static void jobDone(W_FileJob *job, void *data)
{
	JobContext *c = data;
	WMFilePanel *panel = livePanel(c->panel);
	int i, n = W_FileJobActionCount(job);

	undoBegin(c->title);
	if (c->created && W_FileJobErrors(job) == 0 && !W_FileJobCancelled(job) && access(c->created, F_OK) == 0)
		undoRecord(UNDO_CREATE, c->created, NULL);
	for (i = 0; i < n; i++) {
		int kind;
		const char *a, *b;

		W_FileJobAction(job, i, &kind, &a, &b);
		undoRecord(kind == W_JOB_ACT_MOVE ? UNDO_MOVE : kind == W_JOB_ACT_TRASH ? UNDO_TRASH : UNDO_CREATE, a, b);
	}
	undoEnd();
	if (c->tidyTrash)
		tidyTrashes();
	if (panel && W_FileJobErrors(job) > 0) {
		char *more = W_FileJobErrors(job) > 1 ? wstrprintf(_("%s (and %d more)"), W_FileJobFirstError(job),
								  W_FileJobErrors(job) - 1) : wstrdup(W_FileJobFirstError(job));

		WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "document-error", _("Error"), more,
					    _("OK"), NULL, NULL);
		wfree(more);
	}
	reloadPanels();
	trashChanged();
	if (panel && c->dir && W_FileJobLastName(job) && !W_FileJobCancelled(job))
		selectByName(panel, c->dir, W_FileJobLastName(job));
	else if (panel && c->dir && c->created && access(c->created, F_OK) == 0)
		selectByName(panel, c->dir, baseName(c->created));
	wfree(c->title);
	wfree(c->dir);
	wfree(c->created);
	wfree(c);
}

/* a job of the panel's: in the background when it takes time (W_FileJobStart) */
static void panelJobWith(WMFilePanel *panel, int kind, WMArray *paths, const char *dir, const char *title,
			 Bool tidyTrash)
{
	JobContext *c = wmalloc(sizeof(JobContext));

	c->panel = panel;
	c->title = wstrdup(title);
	c->dir = dir ? wstrdup(dir) : NULL;
	c->tidyTrash = tidyTrash;
	W_FileJobStart(WMWidgetScreen(panel->win), kind, paths, dir, title, jobDone, c);
}

static void panelJob(WMFilePanel *panel, int kind, WMArray *paths, const char *dir, const char *title)
{
	panelJobWith(panel, kind, paths, dir, title, False);
}

/*
 * Copied or moved into dir, as a job: what is quick done now, the rest
 * in the background; an item over another one asked about by the job. The
 * last one made is chosen when it ends (jobDone): NULL here.
 */
static char *transfer(WMFilePanel *panel, WMArray *paths, const char *dir, Bool move)
{
	panelJob(panel, move ? W_JOB_MOVE : W_JOB_COPY, paths, dir, move ? _("Move") : _("Copy"));
	return NULL;
}

/* a paste asked of the clipboard: where it goes, and which of its types is being asked */
typedef struct {
	WMFilePanel *panel;	/* the pane it was asked from: still there when the data comes? */
	char *dir;
	int stage;	/* 0: COPIED_FILES_TYPE, 1: text/uri-list */
} PasteRequest;

/*
 * The paths of the clipboard's data: COPIED_FILES_TYPE's "copy" or "cut"
 * line (*cut) then its URIs; text/uri-list's URIs (its # lines are
 * comments). Only file:// URIs: new, NULL when none.
 */
static WMArray *clipboardPaths(WMData *data, Bool withAction, Bool *cut)
{
	unsigned len = data ? WMGetDataLength(data) : 0;
	char *text, *line, *next;
	WMArray *paths;
	Bool first = True;

	*cut = False;
	if (len == 0)
		return NULL;
	text = wmalloc(len + 1);
	WMGetDataBytes(data, text);
	text[len] = 0;
	paths = WMCreateArrayWithDestructor(4, wfree);
	for (line = text; line && *line; line = next) {
		char *path;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		line[strcspn(line, "\r")] = 0;
		if (withAction && first) {
			first = False;
			if (strcmp(line, "cut") == 0 || strcmp(line, "copy") == 0) {
				*cut = strcmp(line, "cut") == 0;
				continue;
			}
		}
		if (*line == '#' || *line == 0)
			continue;
		if ((path = wpathfromfileuri(line)) != NULL)
			WMAddToArray(paths, path);
	}
	wfree(text);
	if (WMGetArrayItemCount(paths) == 0) {
		WMFreeArray(paths);
		return NULL;
	}
	return paths;
}

/* panel, when it is still one of the program's (a window closed while the clipboard answered) */
static WMFilePanel *livePanel(WMFilePanel *panel)
{
	int i;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++)
		if (WMGetFromArray(allPanels, i) == panel)
			return panel;
	return NULL;
}

static void pasteReceived(WMView *view, WMSelectionType selection, const char *mime, WMData *data, void *cdata)
{
	PasteRequest *req = cdata;
	WMFilePanel *panel = livePanel(req->panel);
	Bool cut = False;
	WMArray *paths = clipboardPaths(data, req->stage == 0, &cut);
	char *last;

	(void)mime;
	if (paths == NULL && req->stage == 0 && panel) {
		/* not as file managers exchange them: as a list of URIs */
		req->stage = 1;
		WMRequestSelection(view, selection, "text/uri-list", pasteReceived, req);
		return;
	}
	if (panel == NULL || paths == NULL) {
		if (panel)
			WMBell(WMWidgetScreen(panel->win));
		if (paths)
			WMFreeArray(paths);
		wfree(req->dir);
		wfree(req);
		return;
	}
	last = transfer(panel, paths, req->dir, cut);
	if (cut) {
		/* moved: nothing left to paste; ours let go of */
		if (clipPaths && WMGetSelectionOwnerView(WMWidgetScreen(panel->win), WMSelectionClipboard))
			WMDeleteSelectionHandler(WMGetSelectionOwnerView(WMWidgetScreen(panel->win), WMSelectionClipboard),
						 WMSelectionClipboard);
		clipLost(NULL, WMSelectionClipboard, NULL);
	}
	reloadPanels();
	if (last)
		selectByName(panel, req->dir, last);
	wfree(last);
	WMFreeArray(paths);
	wfree(req->dir);
	wfree(req);
}

/* what the clipboard has, ours or another program's, into dir */
static void pasteInto(WMFilePanel *panel, const char *dir)
{
	PasteRequest *req = wmalloc(sizeof(PasteRequest));
	WMFilePanel *top = panel->owner ? panel->owner : panel;

	req->panel = panel;
	req->dir = wstrdup(dir);
	WMRequestSelection(WMWidgetView(top->win), WMSelectionClipboard, COPIED_FILES_TYPE, pasteReceived, req);
}

static void paste(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel);

	pasteInto(panel, dir);
	wfree(dir);
}

static void transferTo(WMFilePanel *panel, Bool move)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMArray *paths = chosenPaths(panel);
	WMFilePanel *chooser;
	char *start, *dir = NULL;

	if (WMGetArrayItemCount(paths) == 0) {
		WMFreeArray(paths);
		return;
	}
	chooser = makeFilePanel(scr, "chooseFolderPanel", move ? _("Move To") : _("Copy To"));
	chooser->flags.fileMustExist = 1;
	chooser->flags.canChooseDirectories = 1;
	chooser->flags.canChooseFiles = 0;
	chooser->flags.showAllFiles = panel->flags.showAllFiles;
	chooser->flags.grid = 1;
	chooser->flags.rows = 1;
	WMSetFilePanelOKButtonText(chooser, _("Select"));
	start = viewDirectory(panel);
	if (WMRunModalFilePanelForDirectory(chooser, panel->win, start, NULL, NULL))
		dir = WMGetFilePanelFileName(chooser);
	WMFreeFilePanel(chooser);
	wfree(start);
	if (dir) {
		char *last = transfer(panel, paths, dir, move);

		reloadPanel(panel);
		wfree(last);
		wfree(dir);
	}
	WMFreeArray(paths);
}

/* --- new, rename, trash, delete --------------------------------------------- */

/* base, else "base 2", "base 3"... free in dir: new string */
static char *freshName(const char *dir, const char *base)
{
	int i;

	for (i = 1; i < 10000; i++) {
		char *name = i == 1 ? wstrdup(base) : wstrprintf("%s %d", base, i);
		char *path = joinPath(dir, name);
		struct stat st;

		if (lstat(path, &st) != 0) {
			wfree(path);
			return name;
		}
		wfree(path);
		wfree(name);
	}
	return wstrdup(base);
}

/* a name asked for something in dir: NULL when cancelled or not a name */
static char *askName(WMFilePanel *panel, const char *title, const char *prompt, const char *initial)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	char *name = WMRunInputPanel(scr, panel->win, title, prompt, initial, _("OK"), _("Cancel"));

	if (name && (*name == 0 || strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)) {
		if (*name)
			WMRunAlertPanelWithIconName(scr, panel->win, "document-name-invalid", _("Error"),
						    _("A name cannot contain \"/\", nor be \".\" or \"..\"."), _("OK"), NULL, NULL);
		wfree(name);
		return NULL;
	}
	return name;
}

static void newItem(WMFilePanel *panel, Bool folder)
{
	char *dir = viewDirectory(panel), *initial, *name, *path;

	initial = freshName(dir, folder ? _("New Folder") : _("New File"));
	name = askName(panel, folder ? _("New Folder") : _("New File"),
		       folder ? _("Name of the new folder:") : _("Name of the new file:"), initial);
	wfree(initial);
	if (name) {
		Bool ok;

		path = joinPath(dir, name);
		if (folder) {
			ok = mkdir(path, 0777) == 0;
		} else {
			int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);

			ok = fd >= 0;
			if (ok)
				close(fd);
		}
		if (!ok) {
			errorAlert(panel, _("Can not create %s: %s"), path, strerror(errno));
		} else {
			undoBegin(folder ? _("New Folder") : _("New File"));
			undoRecord(UNDO_CREATE, path, NULL);
			undoEnd();
			reloadPanel(panel);
			selectByName(panel, dir, name);
		}
		wfree(path);
		wfree(name);
	}
	wfree(dir);
}

static void renameMany(WMFilePanel *panel, WMArray *paths);

static void renameChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	char *path, *dir, *name;

	if (WMGetArrayItemCount(paths) > 1) {
		renameMany(panel, paths);	/* several: find and replace, numbering */
		WMFreeArray(paths);
		return;
	}
	if (WMGetArrayItemCount(paths) != 1) {
		WMFreeArray(paths);
		return;
	}
	path = WMGetFromArray(paths, 0);
	dir = parentOf(path);
	name = askName(panel, _("Rename"), _("New name:"), baseName(path));
	if (name && strcmp(name, baseName(path)) != 0) {
		char *dest = joinPath(dir, name);
		struct stat st;

		if (lstat(dest, &st) == 0)
			errorAlert(panel, _("Can not rename %s: %s"), path, _("An item with that name already exists"));
		else if (rename(path, dest) != 0)
			errorAlert(panel, _("Can not rename %s: %s"), path, strerror(errno));
		else {
			undoBegin(_("Rename"));
			undoRecord(UNDO_MOVE, path, dest);
			undoEnd();
			reloadPanel(panel);
			selectByName(panel, dir, name);
		}
		wfree(dest);
	}
	wfree(name);
	wfree(dir);
	WMFreeArray(paths);
}

/* --- renaming many at once -------------------------------------------------------- */

typedef struct {
	WMFilePanel *panel;
	WMArray *paths;
	WMTextField *find, *replace, *base, *start;
	WMButton *number;
	WMLabel *preview;
	WMButton *okButton;
	Bool done, ok;
} RenameMany;

/* "a.tar.gz": where what ends it begins (".gz"; a name starting with a dot has none there) */
static const char *extensionOf(const char *name)
{
	const char *dot = strrchr(name, '.');

	return dot && dot != name ? dot : name + strlen(name);
}

/* every find in s replaced: new */
static char *replaced(const char *s, const char *find, const char *with)
{
	size_t fn = strlen(find), wn = strlen(with);
	char *out = wstrdup(""), *more;
	const char *at;

	if (fn == 0)
		return wstrdup(s);
	while ((at = strstr(s, find)) != NULL) {
		more = wmalloc(strlen(out) + (size_t)(at - s) + wn + 1);
		sprintf(more, "%s%.*s%s", out, (int)(at - s), s, with);
		wfree(out);
		out = more;
		s = at + fn;
	}
	more = wstrconcat(out, s);
	wfree(out);
	return more;
}

/* the new name of the i-th of n (its old one name): find and replace, then numbered, its ending kept */
static char *newNameOf(RenameMany *r, const char *name, int i, int n)
{
	char *find = WMGetTextFieldText(r->find), *with = WMGetTextFieldText(r->replace), *out;

	out = replaced(name, find, with);
	if (WMGetButtonSelected(r->number)) {
		char *base = WMGetTextFieldText(r->base), *startText = WMGetTextFieldText(r->start);
		int start = atoi(startText), digits = 1, last = start + n - 1;
		const char *ext = extensionOf(out);
		char *numbered;

		while (last >= 10) {
			last /= 10;
			digits++;
		}
		numbered = wstrprintf("%s%s%0*d%s", *base ? base : "", *base ? " " : "", digits, start + i, ext);
		wfree(out);
		out = numbered;
		wfree(base);
		wfree(startText);
	}
	wfree(find);
	wfree(with);
	return out;
}

/* what the first ones become, under the fields */
static void showRenamePreview(RenameMany *r)
{
	int i, n = (int)WMGetArrayItemCount(r->paths);
	char *text = wstrdup("");

	for (i = 0; i < n && i < RENAME_PREVIEW; i++) {
		char *now = newNameOf(r, baseName(WMGetFromArray(r->paths, i)), i, n);
		char *more = wstrprintf("%s%s%s \xe2\x86\x92 %s", text, i ? "\n" : "", baseName(WMGetFromArray(r->paths, i)), now);

		wfree(now);
		wfree(text);
		text = more;
	}
	if (n > RENAME_PREVIEW) {
		char *more = wstrprintf("%s\n\xe2\x80\xa6", text);

		wfree(text);
		text = more;
	}
	WMSetLabelText(r->preview, text);
	wfree(text);
}

static void renameFieldChanged(void *observer, WMNotification *notif)
{
	(void)notif;
	showRenamePreview(observer);
}

static void renameNumberClick(WMWidget *w, void *data)
{
	(void)w;
	showRenamePreview(data);
}

static void renameManyDone(WMWidget *w, void *data)
{
	RenameMany *r = data;

	r->ok = w != NULL && w == (WMWidget *)r->okButton;
	r->done = True;
	WMBreakModalLoop(WMWidgetScreen(r->panel->win));
}

static WMTextField *renameRow(WMBox *content, WMFont *font, const char *label, int keyW, const char *text)
{
	WMBox *row = WMCreateRowBox(content);
	WMLabel *l = WMCreateLabel(row);
	WMTextField *f;

	WMSetLabelFont(l, font);
	WMSetLabelTextAlignment(l, WARight);
	WMSetLabelText(l, label);
	WMSetWidgetPreferredSize(l, (unsigned)keyW, 0);
	WMAddBoxWidget(row, l, False, False);
	f = WMCreateTextField(row);
	WMSetTextFieldFont(f, font);
	WMSetTextFieldText(f, text);
	WMSetWidgetPreferredSize(f, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
	WMAddBoxWidget(row, f, True, True);
	WMAddBoxWidget(content, row, False, True);
	return f;
}

/* the names of the items: what is found replaced, then numbered when asked; all or none at a time */
static void applyRenameMany(RenameMany *r)
{
	int i, n = (int)WMGetArrayItemCount(r->paths);
	char **news = wmalloc(sizeof(char *) * (size_t)n), **temps = wmalloc(sizeof(char *) * (size_t)n);
	char *dir = parentOf(WMGetFromArray(r->paths, 0)), *last = NULL;
	Bool clash = False;

	for (i = 0; i < n; i++) {
		char *name = newNameOf(r, baseName(WMGetFromArray(r->paths, i)), i, n);
		char *target = joinPath(dir, name);
		struct stat st;
		int k;

		/* never over what is there and is not one of them, nor two on one name, nor a name that is none */
		if (*name == 0 || strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
			clash = True;
		for (k = 0; k < i; k++)
			if (strcmp(news[k], target) == 0)
				clash = True;
		if (lstat(target, &st) == 0) {
			Bool ours = False;

			for (k = 0; k < n; k++)
				if (strcmp(WMGetFromArray(r->paths, k), target) == 0)
					ours = True;
			if (!ours)
				clash = True;
		}
		news[i] = target;
		temps[i] = NULL;
		wfree(name);
	}
	if (clash) {
		errorAlert(r->panel, _("Can not rename %s: %s"), dir, _("Two of them would have the same name, or a name of another item"));
	} else {
		/* through names of their own first: a and b swapped, a chain a to b to c */
		undoBegin(_("Rename"));
		for (i = 0; i < n; i++) {
			char *tmp = W_FileFreeName(dir, ".renaming", False);

			temps[i] = joinPath(dir, tmp);
			wfree(tmp);
			if (rename(WMGetFromArray(r->paths, i), temps[i]) != 0) {
				errorAlert(r->panel, _("Can not rename %s: %s"), WMGetFromArray(r->paths, i), strerror(errno));
				wfree(temps[i]);
				temps[i] = NULL;
			}
		}
		for (i = 0; i < n; i++) {
			if (temps[i] == NULL)
				continue;
			if (rename(temps[i], news[i]) != 0) {
				errorAlert(r->panel, _("Can not rename %s: %s"), WMGetFromArray(r->paths, i), strerror(errno));
				rename(temps[i], WMGetFromArray(r->paths, i));	/* back */
			} else if (strcmp(WMGetFromArray(r->paths, i), news[i]) != 0) {
				undoRecord(UNDO_MOVE, WMGetFromArray(r->paths, i), news[i]);
				wfree(last);
				last = wstrdup(baseName(news[i]));
			}
		}
		undoEnd();
	}
	for (i = 0; i < n; i++) {
		wfree(news[i]);
		wfree(temps[i]);
	}
	wfree(news);
	wfree(temps);
	reloadPanel(r->panel);
	if (last)
		selectByName(r->panel, dir, last);
	wfree(last);
	wfree(dir);
}

static void renameManyKey(WMEvent *event, void *data)
{
	if (event->type == KeyPress && event->keysym == WK_Escape)
		renameManyDone(NULL, data);
}

/* several items renamed at once: find and replace in their names, numbered (their endings kept) */
static void renameMany(WMFilePanel *panel, WMArray *paths)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMFont *font = panelFont(scr);
	RenameMany r;
	WMWindow *win;
	WMBox *content, *row;
	WMButton *cancel, *ok;
	int keyW;
	char *stem;

	memset(&r, 0, sizeof(r));
	r.panel = panel;
	r.paths = paths;
	keyW = WMAX(WMWidthOfString(font, _("Find:"), -1), WMWidthOfString(font, _("Replace with:"), -1));
	keyW = WMAX(keyW, WMWidthOfString(font, _("Name:"), -1));
	keyW = WMAX(keyW, WMWidthOfString(font, _("First number:"), -1)) + 2 * W_TEXT_INSET;
	win = WMCreatePanelForWindow(panel->win, "renameManyPanel");
	WMSetWindowTitle(win, _("Rename"));
	content = WMCreateWindowBox(win);
	WMSetBoxSpacing(content, WMSmallSpacing);
	r.find = renameRow(content, font, _("Find:"), keyW, "");
	r.replace = renameRow(content, font, _("Replace with:"), keyW, "");
	r.number = WMCreateButton(content, WBTSwitch);
	WMSetButtonFont(r.number, font);
	WMSetButtonText(r.number, _("Number them"));
	WMSetButtonAction(r.number, renameNumberClick, &r);
	WMAddBoxWidget(content, r.number, False, True);
	/* the name they are numbered after: the first one's, without its ending */
	stem = wstrdup(baseName(WMGetFromArray(paths, 0)));
	stem[extensionOf(stem) - stem] = 0;
	r.base = renameRow(content, font, _("Name:"), keyW, stem);
	wfree(stem);
	r.start = renameRow(content, font, _("First number:"), keyW, "1");
	r.preview = WMCreateLabel(content);
	WMSetLabelFont(r.preview, font);
	WMSetLabelWraps(r.preview, True);
	WMAddBoxWidget(content, r.preview, False, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(cancel, font);
	WMSetButtonText(cancel, _("Cancel"));
	WMSetButtonAction(cancel, renameManyDone, &r);
	WMAddBoxWidget(row, cancel, False, False);
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(ok, font);
	WMSetButtonText(ok, _("Rename"));
	WMSetButtonAction(ok, renameManyDone, &r);
	r.okButton = ok;
	WMSetButtonKeyEquivalent(ok, WK_Return, 0);
	WMSetWidgetPreferredSize(cancel, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(cancel)), 0);
	WMSetWidgetPreferredSize(ok, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(ok)), 0);
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMSetWindowCloseAction(win, renameManyDone, &r);
	WMCreateEventHandler(WMWidgetView(win), KeyPressMask, renameManyKey, &r);
	WMAddNotificationObserver(renameFieldChanged, &r, WMTextDidChangeNotification, r.find);
	WMAddNotificationObserver(renameFieldChanged, &r, WMTextDidChangeNotification, r.replace);
	WMAddNotificationObserver(renameFieldChanged, &r, WMTextDidChangeNotification, r.base);
	WMAddNotificationObserver(renameFieldChanged, &r, WMTextDidChangeNotification, r.start);
	showRenamePreview(&r);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(r.find);
	while (!r.done)
		WMRunModalLoop(scr, WMWidgetView(win));
	WMRemoveNotificationObserver(&r);
	WMUnmapWidget(win);
	if (r.ok)
		applyRenameMany(&r);
	WMDestroyWidget(win);
}

/* after what was chosen went away: the folder it was in, read again */
static void chosenGone(WMFilePanel *panel, const char *dir)
{
	if (panel->flags.grid) {
		reloadPanel(panel);
		WMSetBrowserPath(panel->browser, panel->gridDir);
		panel->gridSelected = -1;
	} else {
		WMSetBrowserPath(panel->browser, (char *)dir);
		showDirectory(panel);
		layout(panel);
	}
	clearName(panel);
}

static void deleteChosen(WMFilePanel *panel);

/* in a Trash: what was chosen there is deleted for good, it has no Trash to go to */
static Bool viewingTrash(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel), *trash = W_FileTrashOf(dir);

	wfree(dir);
	wfree(trash);
	return trash != NULL;
}

static void rebuildAllPlaces(void);

/*
 * The Trash changed (an item moved there, deleted from it, all of it
 * emptied): the places show whether it is empty, the windows viewing it
 * their files and whether there is anything to empty
 */
static int serverTrashItems(void);
static void wantServerTrashes(void);

static void trashChanged(void)
{
	int i;

	wantServerTrashes();
	rebuildAllPlaces();
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++)
		showTrashButton(WMGetFromArray(allPanels, i));
}

/* how many items every Trash holds: those of the servers as they were told last */
static int trashItemCount(void)
{
	WMArray *all = W_FileTrashesHere();
	WMArrayIterator iter;
	char *trash;
	int n = serverTrashItems();

	if (all == NULL)
		return n;
	WM_ITERATE_ARRAY(all, trash, iter) {
		char *files = wstrprintf("%s/files", trash);
		DIR *d = opendir(files);
		struct dirent *ent;

		wfree(files);
		if (d == NULL)
			continue;
		while ((ent = readdir(d)) != NULL)
			if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
				n++;
		closedir(d);
	}
	WMFreeArray(all);
	return n;
}

/*
 * Every Trash emptied (the home's and those of the mounted file systems,
 * as the specification has it: what the Trash place shows), once asked
 */
static void emptyTrash(WMFilePanel *panel)
{
	WMArray *all;
	WMArrayIterator iter;
	char *trash, *msg;
	int n = trashItemCount();

	if (n == 0)
		return;
	msg = n == 1 ? wstrdup(_("The item in the Trash will be deleted for good.")) :
		       wstrprintf(_("The %d items in the Trash will be deleted for good."), n);
	if (WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "user-trash-empty", _("Empty Trash"), msg,
					_("Empty Trash"), _("Cancel"), NULL) == WAPRDefault && (all = W_FileTrashes()) != NULL) {
		/* what is in each TRASH/files, deleted as a job: in the background, its progress shown when it takes
		 * time; the info of what went deleted with it, the rest when it ends (jobDone) */
		WMArray *paths = WMCreateArrayWithDestructor(64, wfree);

		WM_ITERATE_ARRAY(all, trash, iter) {
			char *files = wstrprintf("%s/files", trash);
			DIR *d = opendir(files);
			struct dirent *ent;

			while (d && (ent = readdir(d)) != NULL)
				if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
					WMAddToArray(paths, wstrprintf("%s/%s", files, ent->d_name));
			if (d)
				closedir(d);
			wfree(files);
		}
		WMFreeArray(all);
		if (WMGetArrayItemCount(paths) > 0) {
			panelJobWith(panel, W_JOB_DELETE, paths, NULL, _("Empty Trash"), True);
		} else {
			tidyTrashes();
			reloadPanels();
			trashChanged();
		}
		WMFreeArray(paths);
	}
	wfree(msg);
}

static void emptyTrashClick(WMWidget *w, void *data)
{
	(void)w;
	emptyTrash(data);
}

/* the tool bar's Empty Trash: a file manager's, while a Trash is viewed; usable when it holds something */
static void showTrashButton(WMFilePanel *panel)
{
	Bool shown = panel->flags.manager && viewingTrash(panel);

	if (panel->newFolderButton) {
		/* a folder made where there is one, writable: not in a search, the recent files or a Trash */
		char *dir = viewDirectory(panel);

		WMSetButtonEnabled(panel->newFolderButton,
				   panel->virtualPaths == NULL && !viewingTrash(panel) && access(dir, W_OK) == 0);
		wfree(dir);
	}
	if (panel->emptyTrashButton == NULL)
		return;
	if (shown != (WMWidgetIsMapped(panel->emptyTrashButton) != 0)) {
		if (shown)
			WMMapWidget(panel->emptyTrashButton);
		else
			WMUnmapWidget(panel->emptyTrashButton);
	}
	if (shown) {
		int n = trashItemCount();

		WMSetButtonImage(panel->emptyTrashButton,
				 namedIcon(WMWidgetScreen(panel->win), n ? "user-trash-full" : "user-trash", PLACES_ICON));
		WMSetButtonEnabled(panel->emptyTrashButton, n > 0);
	}
}

static void trashChosen(WMFilePanel *panel)
{
	WMArray *paths;

	if (viewingTrash(panel)) {
		deleteChosen(panel);
		return;
	}
	paths = chosenPaths(panel);
	if (WMGetArrayItemCount(paths) > 0)
		panelJob(panel, W_JOB_TRASH, paths, NULL, _("Move to Trash"));
	WMFreeArray(paths);
}

static void deleteChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	char *msg;
	int n = (int)WMGetArrayItemCount(paths);

	if (n == 0) {
		WMFreeArray(paths);
		return;
	}
	if (n == 1) {
		char *shown = displayName(baseName(WMGetFromArray(paths, 0)));

		msg = wstrprintf(_("Permanently delete \"%s\"?"), shown);
		wfree(shown);
	} else {
		msg = wstrprintf(_("Permanently delete the %d selected items?"), n);
	}
	if (WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "edit-delete-permanently",
					_("Delete Permanently"), msg, _("Delete"), _("Cancel"), NULL) != WAPRDefault) {
		/* kept */
	} else {
		/* in the background when it takes time; an item of a Trash takes what said where it came from with it */
		panelJob(panel, W_JOB_DELETE, paths, NULL, _("Delete Permanently"));
	}
	wfree(msg);
	WMFreeArray(paths);
}

/* items of a Trash put back where they were (the folders on the way made again) */
static void restoreChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	WMArrayIterator iter;
	char *path, *dir = NULL;

	undoBegin(_("Restore"));
	WM_ITERATE_ARRAY(paths, path, iter) {
		char *origin = NULL;
		time_t when;
		Bool known = W_FileTrashInfo(path, &origin, &when);
		const char *why = W_FileRestore(path);

		if (why)
			errorAlert(panel, _("Can not restore %s: %s"), path, why);
		else if (known)
			undoRecord(UNDO_CREATE, origin, NULL);	/* undone: to the Trash again */
		wfree(origin);
		if (dir == NULL)
			dir = parentOf(path);
	}
	undoEnd();
	if (dir)
		chosenGone(panel, dir);
	wfree(dir);
	WMFreeArray(paths);
	reloadPanels();	/* the folders it went back to */
	trashChanged();
}

/* an item of a Trash: where it came from and when it went there, new; NULL when not one */
static char *trashedText(const char *path)
{
	char *origin, *shown, *text, when[32];
	time_t t;
	struct tm tm;

	if (!W_FileTrashInfo(path, &origin, &t))
		return NULL;
	when[0] = 0;
	if (t && localtime_r(&t, &tm))
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
	{
		char *parent = parentOf(origin);

		shown = displayName(parent);
		wfree(parent);
	}
	text = *when ? wstrprintf(_("from %s, deleted %s"), shown, when) : wstrprintf(_("from %s"), shown);
	wfree(shown);
	wfree(origin);
	return text;
}

/* --- properties ----------------------------------------------------------------- */

static char *sizeText(double bytes)
{
	static const char *const units[] = { "kB", "MB", "GB", "TB" };
	int u = -1;
	double v = bytes;

	if (bytes < 1000)
		return wstrprintf(_("%.0f bytes"), bytes);
	while (v >= 1000 && u < 3) {
		v /= 1000;
		u++;
	}
	return wstrprintf("%.1f %s (%.0f %s)", v, units[u], bytes, _("bytes"));
}

typedef struct {
	double bytes;
	long files, folders;
	struct timespec end;
	Bool partial;	/* stopped before the end: too long */
} Usage;

static Bool pastDeadline(const struct timespec *end)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec > end->tv_sec || (now.tv_sec == end->tv_sec && now.tv_nsec > end->tv_nsec);
}

static void measure(const char *path, Usage *u, int depth)
{
	DIR *dir;
	struct dirent *ent;

	if (u->partial || depth > 128 || (dir = opendir(path)) == NULL)
		return;
	while ((ent = readdir(dir)) != NULL && !u->partial) {
		char *child;
		struct stat st;

		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		child = joinPath(path, ent->d_name);
		if (lstat(child, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				u->folders++;
				measure(child, u, depth + 1);
			} else {
				u->files++;
				u->bytes += (double)st.st_size;
			}
		}
		wfree(child);
		if ((u->files + u->folders) % 256 == 0 && pastDeadline(&u->end))
			u->partial = True;
	}
	closedir(dir);
}

static char *timeText(time_t t)
{
	char buf[64];
	struct tm tm;

	if (localtime_r(&t, &tm) == NULL || strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm) == 0)
		return wstrdup("?");
	return wstrdup(buf);
}

static const char *kindText(const char *path, const struct stat *st, Bool link)
{
	if (link && st == NULL)
		return _("Broken link");
	if (S_ISDIR(st->st_mode))
		return link ? _("Link to a folder") : _("Folder");
	return typeText(typeOfFile(path));
}

static void closeProperties(WMWidget *w, void *data)
{
	(void)w;
	*(Bool *)data = True;
	WMBreakModalLoop(WMWidgetScreen(w));
}

#define PROP_ROWS 12
#define PROP_NAME_LARGER 2	/* its name, this much larger than the panel's text */

static void propertiesKey(WMEvent *event, void *data)
{
	if (event->keysym == WK_Escape) {
		*(Bool *)data = True;
		WMBreakModalLoop(WMWidgetScreen(WMWidgetOfView(event->view)));
	}
}

/* the icon of Properties in the middle of its place, over the panel's back with its outline */
static void paintPropertiesIcon(WMView *view, WMPainter *p, void *data)
{
	WMPixmap *icon = data;
	WMSize s;

	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	if (icon == NULL)
		return;
	s = WMGetPixmapSize(icon);
	W_PaintIconOverBack(view->screen, p, icon, NULL, view->backColor, PROP_ICON_OUTLINE,
			    ((int)view->size.width - (int)s.width) / 2, ((int)view->size.height - (int)s.height) / 2);
}

/*
 * What Properties lets the owner change: the permissions (who may read,
 * write, run or enter), the group (one the person is in), the program
 * that opens the type
 */
typedef struct {
	WMFilePanel *panel;
	WMWindow *win;
	char *path;
	char *type;	/* a file's: its program shown; NULL a folder */
	WMButton *bits[9];	/* 0400 down to 0001 */
	WMLabel *mode;	/* "-rw-r--r-- (0644)" */
	WMPopUpButton *groups;
	gid_t *gids;
	int ngids;
	WMLabel *opensWith;
} PropsEdit;

/* the permissions as text: "drwxr-xr-x (0755)": new */
static char *modeText(const struct stat *st, Bool link)
{
	static const char rwx[] = "rwxrwxrwx";
	char mode[11];
	int i;

	mode[0] = S_ISDIR(st->st_mode) ? 'd' : link ? 'l' : '-';
	for (i = 0; i < 9; i++)
		mode[1 + i] = (st->st_mode & (0400 >> i)) ? rwx[i] : '-';
	mode[10] = 0;
	return wstrprintf("%s (%04o)", mode, (unsigned)(st->st_mode & 07777));
}

static void permissionClick(WMWidget *w, void *data)
{
	PropsEdit *e = data;
	struct stat st;
	mode_t mode;
	int i;

	(void)w;
	if (stat(e->path, &st) != 0)
		return;
	mode = st.st_mode & ~(mode_t)0777;
	for (i = 0; i < 9; i++)
		if (WMGetButtonSelected(e->bits[i]))
			mode |= (mode_t)(0400 >> i);
	if (chmod(e->path, mode) != 0) {
		errorAlert(e->panel, _("Can not change the permissions of %s: %s"), e->path, strerror(errno));
		for (i = 0; i < 9; i++)
			WMSetButtonSelected(e->bits[i], (st.st_mode & (0400 >> i)) != 0);
	} else if (stat(e->path, &st) == 0) {
		char *text = modeText(&st, False);

		WMSetLabelText(e->mode, text);
		wfree(text);
	}
}

static void groupChosen(WMWidget *w, void *data)
{
	PropsEdit *e = data;
	int i = WMGetPopUpButtonSelectedItem(e->groups);

	(void)w;
	if (i >= 0 && i < e->ngids && chown(e->path, (uid_t)-1, e->gids[i]) != 0)
		errorAlert(e->panel, _("Can not change the group of %s: %s"), e->path, strerror(errno));
}

/* the program the type opens with, its name: new */
static char *opensWithText(const char *type)
{
	WMDesktopEntry *app = type ? WMDefaultApplicationForMimeType(type) : NULL;

	return app ? wstrdup(WMDesktopEntryName(app)) : wstrdup(_("No program"));
}

static void changeProgram(WMWidget *w, void *data)
{
	PropsEdit *e = data;
	WMArray *paths = WMCreateArrayWithDestructor(1, wfree);
	char *text;

	(void)w;
	WMAddToArray(paths, wstrdup(e->path));
	/* the panel of the programs: the one chosen may be made the type's default there */
	WMRunOpenWithPanel(WMWidgetScreen(e->win), e->win, paths);
	WMFreeArray(paths);
	text = opensWithText(e->type);
	WMSetLabelText(e->opensWith, text);
	wfree(text);
}

/* a row of Properties: its name, then what the caller adds */
static WMBox *propsRow(WMBox *content, WMFont *font, const char *key, int keyW)
{
	WMBox *row = WMCreateRowBox(content);
	WMLabel *label = WMCreateLabel(row);

	WMSetBoxSpacing(row, WMLargeSpacing);
	WMSetLabelFont(label, font);
	WMSetLabelTextAlignment(label, WARight);
	WMSetLabelText(label, key);
	WMSetWidgetPreferredSize(label, (unsigned)keyW + 2 * W_TEXT_INSET, 0);
	WMAddBoxWidget(row, label, False, False);
	return row;
}

/*
 * The rows that change something, under the facts: who may do what (the
 * owner, root: switches), the group (a choice of the person's groups),
 * the program of a file's type
 */
static void addPropsEdits(PropsEdit *e, WMBox *content, WMFont *font, int keyW, const struct stat *st)
{
	static const char *const who[3] = { N_("Owner may:"), N_("Group may:"), N_("Others may:") };
	Bool mine = st->st_uid == getuid() || getuid() == 0;
	int k, i;

	if (mine) {
		for (k = 0; k < 3; k++) {
			WMBox *row = propsRow(content, font, _(who[k]), keyW);

			for (i = 0; i < 3; i++) {
				static const char *const what[3] = { N_("Read"), N_("Write"), N_("Run") };
				WMButton *b = WMCreateButton(row, WBTSwitch);
				int bit = k * 3 + i;

				WMSetButtonFont(b, font);
				/* a folder's x: going into it */
				WMSetButtonText(b, i == 2 && S_ISDIR(st->st_mode) ? _("Enter") : _(what[i]));
				WMSetButtonSelected(b, (st->st_mode & (0400 >> bit)) != 0);
				WMSetButtonAction(b, permissionClick, e);
				WMSetWidgetPreferredSize(b, (unsigned)WMGetButtonPreferredWidth(b), 0);
				WMAddBoxWidget(row, b, False, False);
				e->bits[bit] = b;
			}
			WMAddBoxSpace(row, 0, True);
			WMAddBoxWidget(content, row, False, True);
		}
		/* the groups the person is in: the file given to one of them */
		{
			int n = getgroups(0, NULL);

			if (n >= 0) {
				e->gids = wmalloc(sizeof(gid_t) * (size_t)(n + 1));
				n = getgroups(n, e->gids);
				if (n >= 0) {
					Bool hasPrimary = False;

					for (i = 0; i < n; i++)
						hasPrimary = hasPrimary || e->gids[i] == getgid();
					if (!hasPrimary)
						e->gids[n++] = getgid();
					e->ngids = n;
				}
			}
			if (e->ngids > 1) {
				WMBox *row = propsRow(content, font, _("Change group:"), keyW);

				e->groups = WMCreatePopUpButton(row);
				for (i = 0; i < e->ngids; i++) {
					struct group *gr = getgrgid(e->gids[i]);
					char *name = gr ? wstrdup(gr->gr_name) : wstrprintf("%lu", (unsigned long)e->gids[i]);

					WMAddPopUpButtonItem(e->groups, name);
					wfree(name);
					if (e->gids[i] == st->st_gid)
						WMSetPopUpButtonSelectedItem(e->groups, i);
				}
				WMSetPopUpButtonAction(e->groups, groupChosen, e);
				WMAddBoxWidget(row, e->groups, False, False);
				WMAddBoxSpace(row, 0, True);
				WMAddBoxWidget(content, row, False, True);
			}
		}
	}
	if (e->type) {
		WMBox *row = propsRow(content, font, _("Opens with:"), keyW);
		WMButton *change = WMCreateButton(row, WBTMomentaryPush);
		char *text = opensWithText(e->type);

		e->opensWith = WMCreateLabel(row);
		WMSetLabelFont(e->opensWith, font);
		WMSetLabelText(e->opensWith, text);
		wfree(text);
		WMAddBoxWidget(row, e->opensWith, True, True);
		WMSetButtonFont(change, font);
		WMSetButtonText(change, _("Change..."));
		WMSetButtonAction(change, changeProgram, e);
		WMSetWidgetPreferredSize(change, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(change)), 0);
		WMAddBoxWidget(row, change, False, False);
		WMAddBoxWidget(content, row, False, True);
	}
}

static void showProperties(WMFilePanel *panel, const char *path)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMFont *font = panelFont(scr), *bold;
	const char *keys[PROP_ROWS];
	char *values[PROP_ROWS];
	struct stat lst, st;
	Bool isLink, broken, done = False;
	int rows = 0, i, keyW = 0, valueW = 0;
	WMWindow *win;
	WMBox *content, *row;
	WMLabel *label;
	WMButton *close;
	WMPixmap *icon;
	PropsEdit edit;
	int modeRow = -1;

	memset(&edit, 0, sizeof(edit));
	if (lstat(path, &lst) != 0) {
		errorAlert(panel, _("Can not open %s: %s"), path, strerror(errno));
		return;
	}
	isLink = S_ISLNK(lst.st_mode);
	broken = isLink && stat(path, &st) != 0;
	if (!isLink)
		st = lst;

	keys[rows] = _("Type:");
	values[rows++] = wstrdup(kindText(path, broken ? NULL : &st, isLink));
	keys[rows] = _("Location:");
	{
		char *parent = parentOf(path);

		values[rows++] = displayName(strcmp(path, "/") == 0 ? "" : parent);
		wfree(parent);
	}
	if (isLink) {
		char target[4096];
		ssize_t n = readlink(path, target, sizeof(target) - 1);

		target[n > 0 ? n : 0] = 0;
		keys[rows] = _("Link to:");
		values[rows++] = displayName(target);
	}
	if (!broken && S_ISDIR(st.st_mode)) {
		Usage u;
		char *size;

		memset(&u, 0, sizeof(u));
		clock_gettime(CLOCK_MONOTONIC, &u.end);
		u.end.tv_sec += 2;	/* a large tree: what was counted in two seconds */
		measure(path, &u, 0);
		size = sizeText(u.bytes);
		keys[rows] = _("Contents:");
		values[rows++] = wstrprintf(_("%s%ld items (%ld folders, %ld files), %s"),
					    u.partial ? _("at least ") : "", u.files + u.folders, u.folders,
					    u.files, size);
		wfree(size);
	} else if (!broken) {
		keys[rows] = _("Size:");
		values[rows++] = sizeText((double)st.st_size);
	}
	{
		/* an item of the Trash: where it was, when it went there */
		char *origin;
		time_t when;

		if (W_FileTrashInfo(path, &origin, &when)) {
			keys[rows] = _("Original location:");
			{
				char *parent = parentOf(origin);

				values[rows++] = displayName(parent);
				wfree(parent);
			}
			wfree(origin);
			if (when) {
				keys[rows] = _("Deleted:");
				values[rows++] = timeText(when);
			}
		}
	}
	keys[rows] = _("Modified:");
	values[rows++] = timeText(lst.st_mtime);
	keys[rows] = _("Accessed:");
	values[rows++] = timeText(lst.st_atime);
	keys[rows] = _("Permissions:");
	modeRow = rows;
	values[rows++] = modeText(broken ? &lst : &st, isLink);
	{
		struct passwd *pw = getpwuid(lst.st_uid);
		struct group *gr = getgrgid(lst.st_gid);

		keys[rows] = _("Owner:");
		values[rows++] = pw ? wstrdup(pw->pw_name) : wstrprintf("%lu", (unsigned long)lst.st_uid);
		keys[rows] = _("Group:");
		values[rows++] = gr ? wstrdup(gr->gr_name) : wstrprintf("%lu", (unsigned long)lst.st_gid);
	}

	/*
	 * In boxes: the icon beside the name, the names of the facts lined up
	 * before their values, Close at the bottom right; as wide as the
	 * longest value needs, within the width of a reasonable panel.
	 */
	win = WMCreatePanelForWindow(panel->win, "filePropertiesPanel");
	WMSetWindowTitle(win, _("Properties"));
	content = WMCreateWindowBox(win);
	WMSetBoxSpacing(content, WMSmallSpacing);
	row = WMCreateRowBox(content);
	WMSetBoxSpacing(row, WMLargeSpacing);
	icon = fileIcon(scr, broken ? "inode/symlink" : typeOfFile(path),
			S_ISDIR(st.st_mode) ? userFolderIcon(path) : NULL, PROP_ICON);
	if (icon)
		WMRetainPixmap(icon);	/* the screen's: kept while the panel shows it */
	{
		/* drawn with the outline the docks give the icons, its own size and not scaled */
		WMWidget *area = WMCreateDrawingArea((WMWidget *)row);

		WMSetWidgetPreferredSize(area, PROP_ICON + 2 * PROP_ICON_ROOM, PROP_ICON + 2 * PROP_ICON_ROOM);
		WMSetViewPaintProc(WMWidgetView(area), paintPropertiesIcon, icon);
		WMAddBoxWidget(row, area, False, False);
	}
	label = WMCreateLabel(row);
	bold = WMBoldSystemFontOfSize(scr, font->pixelSize + PROP_NAME_LARGER);
	WMSetLabelFont(label, bold ? bold : font);
	if (bold)
		WMReleaseFont(bold);
	{
		char *shown = displayName(strcmp(path, "/") == 0 ? "/" : baseName(path));

		WMSetLabelText(label, shown);
		wfree(shown);
	}
	WMSetLabelWraps(label, True);
	WMSetWidgetPreferredSize(label, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
	WMAddBoxWidget(row, label, True, True);
	WMAddBoxWidget(content, row, False, True);
	WMAddBoxSpace(content, WMSmallSpacing, False);

	for (i = 0; i < rows; i++) {
		keyW = WMAX(keyW, WMWidthOfString(font, keys[i], (int)strlen(keys[i])));
		valueW = WMAX(valueW, WMWidthOfString(font, values[i], (int)strlen(values[i])));
	}
	{
		/* the names of the rows that change something too (addPropsEdits) */
		const char *more[] = { _("Owner may:"), _("Group may:"), _("Others may:"), _("Change group:"), _("Opens with:") };

		for (i = 0; i < (int)(sizeof(more) / sizeof(more[0])); i++)
			keyW = WMAX(keyW, WMWidthOfString(font, more[i], (int)strlen(more[i])));
	}
	for (i = 0; i < rows; i++) {
		row = WMCreateRowBox(content);
		WMSetBoxSpacing(row, WMLargeSpacing);
		label = WMCreateLabel(row);
		WMSetLabelFont(label, font);
		WMSetLabelTextAlignment(label, WARight);
		WMSetLabelText(label, keys[i]);
		WMSetWidgetPreferredSize(label, (unsigned)keyW + 2 * W_TEXT_INSET, 0);
		WMAddBoxWidget(row, label, False, False);
		label = WMCreateLabel(row);
		WMSetLabelFont(label, font);
		WMSetLabelText(label, values[i]);
		/* the longest value whole, within the width of a reasonable panel (a long path wraps) */
		WMSetLabelWraps(label, True);
		WMSetWidgetPreferredSize(label, (unsigned)WMIN(valueW + 2 * W_TEXT_INSET,
							   WMLettersWidth(font, WMWrapMeasureLetters)), 0);
		WMAddBoxWidget(row, label, True, True);
		WMAddBoxWidget(content, row, False, True);
		wfree(values[i]);
		if (i == modeRow)
			edit.mode = label;	/* changed with the switches */
	}
	if (!broken && !isLink) {
		edit.panel = panel;
		edit.win = win;
		edit.path = (char *)path;
		edit.type = S_ISREG(st.st_mode) ? (char *)typeOfFile(path) : NULL;
		addPropsEdits(&edit, content, font, keyW, &st);
	}

	WMAddBoxSpace(content, WMSmallSpacing, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	close = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(close, font);
	WMSetButtonText(close, _("Close"));
	WMSetWidgetPreferredSize(close, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(close)), 0);
	WMSetButtonAction(close, closeProperties, &done);
	WMSetButtonKeyEquivalent(close, WK_Return, 0);
	WMAddBoxWidget(row, close, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMSetWindowCloseAction(win, closeProperties, &done);
	/* Escape closes too */
	WMCreateEventHandler(WMWidgetView(win), KeyPressMask, propertiesKey, &done);

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMRunModalLoop(scr, WMWidgetView(win));
	WMUnmapWidget(win);
	WMDestroyWidget(win);
	if (icon)
		WMReleasePixmap(icon);
	wfree(edit.gids);
}

static void propertiesOfChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);

	if (WMGetArrayItemCount(paths) == 1) {
		showProperties(panel, WMGetFromArray(paths, 0));
	} else if (WMGetArrayItemCount(paths) == 0) {
		char *dir = viewDirectory(panel);

		showProperties(panel, dir);
		wfree(dir);
	}
	WMFreeArray(paths);
}

/* --- compress and extract, by the installed tools --------------------------------------- */

/* a program of that name in PATH */
static Bool inPath(const char *program)
{
	const char *path = getenv("PATH");
	char *copy, *dir, *save = NULL;
	Bool found = False;

	if (path == NULL)
		return False;
	copy = wstrdup(path);
	for (dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
		char *full = joinPath(*dir ? dir : ".", program);

		found = access(full, X_OK) == 0;
		wfree(full);
	}
	wfree(copy);
	return found;
}

/*
 * The archives made: what their names end with and the programs they
 * need (tar with the compressor its option names, zip), those installed
 */
static const struct {
	const char *ending, *tool, *needs;
} archiveFormats[] = {
	{ ".tar.gz", "tar", "gzip" },
	{ ".tar.xz", "tar", "xz" },
	{ ".tar.zst", "tar", "zstd" },
	{ ".zip", "zip", "zip" },
};
#define ARCHIVE_FORMATS ((int)(sizeof(archiveFormats) / sizeof(archiveFormats[0])))

static Bool formatInstalled(int i)
{
	return inPath(archiveFormats[i].tool) && inPath(archiveFormats[i].needs);
}

/*
 * How an archive (by its MIME type, shared-mime-info's) is taken apart: a
 * tar (whatever compresses it, tar knows), a zip, one file compressed, a
 * 7z or a rar (libarchive's bsdtar, for a zip too when there is no unzip).
 * UNPACK_NONE when it is no archive (tool is NULL) or the program for it
 * (tool) is not installed
 */
enum { UNPACK_NONE, UNPACK_TAR, UNPACK_ZIP, UNPACK_ONE, UNPACK_BSDTAR };

static int unpackKind(const char *path, const char **tool)
{
	const char *type = typeOfFile(path);
	static const struct {
		const char *type, *tool;
	} single[] = {
		{ "application/gzip", "gzip" }, { "application/x-xz", "xz" }, { "application/zstd", "zstd" },
		{ "application/x-bzip2", "bzip2" }, { "application/x-bzip", "bzip2" },
	};
	size_t i;

	*tool = NULL;
	if (type == NULL)
		return UNPACK_NONE;
	/* the tar types first: a .tar.gz is a kind of gzip too */
	if (WMMimeTypeIsA(type, "application/x-tar") || (strncmp(type, "application/x-", 14) == 0 &&
							 strstr(type, "-tar") && strlen(strstr(type, "-tar")) == 4)) {
		*tool = "tar";
		return inPath("tar") ? UNPACK_TAR : UNPACK_NONE;
	}
	if (WMMimeTypeIsA(type, "application/zip")) {
		*tool = "unzip";
		if (inPath("unzip"))
			return UNPACK_ZIP;
		return inPath("bsdtar") ? UNPACK_BSDTAR : UNPACK_NONE;
	}
	if (WMMimeTypeIsA(type, "application/x-7z-compressed") || WMMimeTypeIsA(type, "application/vnd.rar")) {
		*tool = "bsdtar";
		return inPath("bsdtar") ? UNPACK_BSDTAR : UNPACK_NONE;
	}
	for (i = 0; i < sizeof(single) / sizeof(single[0]); i++)
		if (WMMimeTypeIsA(type, single[i].type)) {
			*tool = single[i].tool;
			return inPath(single[i].tool) ? UNPACK_ONE : UNPACK_NONE;
		}
	return UNPACK_NONE;
}

static void commandJob(WMFilePanel *panel, char *const *argv, const char *dir, const char *title, const char *created)
{
	JobContext *c = wmalloc(sizeof(JobContext));

	c->panel = panel;
	c->title = wstrdup(title);
	c->dir = wstrdup(dir);
	c->created = created ? wstrdup(created) : NULL;
	W_FileJobCommand(WMWidgetScreen(panel->win), argv, dir, title, jobDone, c);
}

/* each archive chosen taken apart beside it, in a folder of its name (a file compressed: the file) */
static void extractChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(paths, path, iter) {
		const char *tool;
		int how = unpackKind(path, &tool);
		char *dir = parentOf(path), *stem, *folder = NULL, *name;

		if (how == UNPACK_NONE) {
			errorAlert(panel, _("Can not extract %s: %s"), path,
				   tool ? _("The program for it is not installed") : _("It is not an archive"));
			wfree(dir);
			continue;
		}
		if (how == UNPACK_ONE) {
			char *argv[] = { (char *)tool, "-dk", path, NULL };

			commandJob(panel, argv, dir, _("Extract"), NULL);
			wfree(dir);
			continue;
		}
		/* its name without its endings (".tar.gz" too) */
		stem = wstrdup(baseName(path));
		{
			char *dot = strstr(stem, ".tar.");

			if (dot && dot != stem)
				*dot = 0;
			else if ((dot = strrchr(stem, '.')) != NULL && dot != stem)
				*dot = 0;
		}
		name = freshName(dir, stem);
		folder = joinPath(dir, name);
		if (mkdir(folder, 0777) != 0) {
			errorAlert(panel, _("Can not create %s: %s"), folder, strerror(errno));
		} else if (how == UNPACK_TAR) {
			char *argv[] = { "tar", "-xf", path, "-C", folder, NULL };

			commandJob(panel, argv, dir, _("Extract"), folder);
		} else if (how == UNPACK_BSDTAR) {
			char *argv[] = { "bsdtar", "-xf", path, "-C", folder, NULL };

			commandJob(panel, argv, dir, _("Extract"), folder);
		} else {
			char *argv[] = { "unzip", "-q", path, "-d", folder, NULL };

			commandJob(panel, argv, dir, _("Extract"), folder);
		}
		wfree(name);
		wfree(folder);
		wfree(stem);
		wfree(dir);
	}
	WMFreeArray(paths);
}

/* are all the items chosen archives (Extract Here offered: without the program for one, it says so) */
static Bool chosenAreArchives(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	WMArrayIterator iter;
	char *path;
	Bool all = WMGetArrayItemCount(paths) > 0;

	WM_ITERATE_ARRAY(paths, path, iter) {
		const char *tool = NULL;

		if (!isDirectory(path))
			unpackKind(path, &tool);
		if (tool == NULL)
			all = False;
	}
	WMFreeArray(paths);
	return all;
}

typedef struct {
	WMFilePanel *panel;
	WMTextField *name;
	WMPopUpButton *format;
	int formats[ARCHIVE_FORMATS];	/* the installed ones, in the order of the choice */
	WMButton *okButton;
	Bool done, ok;
} CompressAsk;

static void compressDone(WMWidget *w, void *data)
{
	CompressAsk *q = data;

	q->ok = w != NULL && w == (WMWidget *)q->okButton;
	q->done = True;
	WMBreakModalLoop(WMWidgetScreen(q->panel->win));
}

static void compressKey(WMEvent *event, void *data)
{
	if (event->type == KeyPress && event->keysym == WK_Escape)
		compressDone(NULL, data);
}

/* the items chosen into one archive beside them: its name and its format asked */
static void compressChosen(WMFilePanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMFont *font = panelFont(scr);
	WMArray *paths = chosenPaths(panel);
	CompressAsk q;
	WMWindow *win;
	WMBox *content, *row;
	WMButton *cancel;
	char *dir, *initial;
	int i, n = 0, keyW;

	if (WMGetArrayItemCount(paths) == 0) {
		WMFreeArray(paths);
		return;
	}
	memset(&q, 0, sizeof(q));
	q.panel = panel;
	for (i = 0; i < ARCHIVE_FORMATS; i++)
		if (formatInstalled(i))
			q.formats[n++] = i;
	if (n == 0) {
		errorAlert(panel, _("Can not compress %s: %s"), WMGetFromArray(paths, 0), _("No program for it is installed (tar, zip)"));
		WMFreeArray(paths);
		return;
	}
	dir = parentOf(WMGetFromArray(paths, 0));
	initial = WMGetArrayItemCount(paths) == 1 ? wstrdup(baseName(WMGetFromArray(paths, 0))) : wstrdup(_("Archive"));
	keyW = WMAX(WMWidthOfString(font, _("Name:"), -1), WMWidthOfString(font, _("Format:"), -1)) + 2 * W_TEXT_INSET;
	win = WMCreatePanelForWindow(panel->win, "compressPanel");
	WMSetWindowTitle(win, _("Compress"));
	content = WMCreateWindowBox(win);
	WMSetBoxSpacing(content, WMSmallSpacing);
	q.name = renameRow(content, font, _("Name:"), keyW, initial);
	wfree(initial);
	row = propsRow(content, font, _("Format:"), keyW - 2 * W_TEXT_INSET);
	q.format = WMCreatePopUpButton(row);
	for (i = 0; i < n; i++)
		WMAddPopUpButtonItem(q.format, archiveFormats[q.formats[i]].ending);
	WMSetPopUpButtonSelectedItem(q.format, 0);
	WMAddBoxWidget(row, q.format, False, False);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(content, row, False, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(cancel, font);
	WMSetButtonText(cancel, _("Cancel"));
	WMSetButtonAction(cancel, compressDone, &q);
	WMSetWidgetPreferredSize(cancel, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(cancel)), 0);
	WMAddBoxWidget(row, cancel, False, False);
	q.okButton = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(q.okButton, font);
	WMSetButtonText(q.okButton, _("Compress"));
	WMSetButtonAction(q.okButton, compressDone, &q);
	WMSetButtonKeyEquivalent(q.okButton, WK_Return, 0);
	WMSetWidgetPreferredSize(q.okButton, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(q.okButton)), 0);
	WMAddBoxWidget(row, q.okButton, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMSetWindowCloseAction(win, compressDone, &q);
	WMCreateEventHandler(WMWidgetView(win), KeyPressMask, compressKey, &q);
	WMSetWindowFixedSize(win, True);	/* a name and a format: more room shows nothing more */
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(q.name);
	while (!q.done)
		WMRunModalLoop(scr, WMWidgetView(win));
	WMUnmapWidget(win);
	if (q.ok) {
		int f = q.formats[WMAX(0, WMGetPopUpButtonSelectedItem(q.format))];
		char *name = WMGetTextFieldText(q.name), *file, *archive, **argv;
		int k = 0, count = (int)WMGetArrayItemCount(paths);

		if (*name == 0 || strchr(name, '/')) {
			wfree(name);
			name = wstrdup(_("Archive"));
		}
		file = wstrconcat(name, archiveFormats[f].ending);
		archive = joinPath(dir, file);
		if (access(archive, F_OK) == 0) {
			/* not over what is there: a free name */
			char *free = W_FileFreeName(dir, file, False);

			wfree(archive);
			archive = joinPath(dir, free);
			wfree(free);
		}
		argv = wmalloc(sizeof(char *) * (size_t)(count + 6));
		if (strcmp(archiveFormats[f].tool, "tar") == 0) {
			/* -a: the compressor by the name's ending */
			argv[k++] = "tar";
			argv[k++] = "-caf";
			argv[k++] = archive;
			argv[k++] = "--";
		} else {
			argv[k++] = "zip";
			argv[k++] = "-rqy";
			argv[k++] = archive;
		}
		/* "./name": a name that begins with "-" is no option (zip has no "--") */
		for (i = 0; i < count; i++)
			argv[k++] = wstrconcat("./", baseName(WMGetFromArray(paths, i)));
		argv[k] = NULL;
		commandJob(panel, argv, dir, _("Compress"), archive);
		for (i = 0; i < count; i++)
			wfree(argv[k - count + i]);
		wfree(argv);
		wfree(archive);
		wfree(file);
		wfree(name);
	}
	WMDestroyWidget(win);
	wfree(dir);
	WMFreeArray(paths);
}

/* --- templates, links, the terminal ---------------------------------------------- */

static void menuTemplate(WMWidget *w, void *data);

static int compareStrings(const void *a, const void *b)
{
	return strcoll(*(char *const *)a, *(char *const *)b);
}

/* the files of dir and of its folders (two deep), in order, added to out */
static void templatesIn(WMArray *out, const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *ent;
	WMArray *names;
	int i;

	if (d == NULL)
		return;
	names = WMCreateArrayWithDestructor(8, wfree);
	while ((ent = readdir(d)) != NULL)
		if (ent->d_name[0] != '.')
			WMAddToArray(names, wstrdup(ent->d_name));
	closedir(d);
	WMSortArray(names, compareStrings);
	for (i = 0; i < (int)WMGetArrayItemCount(names); i++) {
		char *path = joinPath(dir, WMGetFromArray(names, i));

		if (isDirectory(path) && depth < 2)
			templatesIn(out, path, depth + 1);
		if (!isDirectory(path) && access(path, R_OK) == 0)
			WMAddToArray(out, path);
		else
			wfree(path);
	}
	WMFreeArray(names);
}

/*
 * The files of the person's templates folder ($XDG_TEMPLATES_DIR, the
 * user-dirs.dirs one; none when it is the home): new, NULL when none
 */
static WMArray *templateFiles(void)
{
	char *dir = WMUserDirectory("TEMPLATES", NULL);
	WMArray *out;
	size_t n = strlen(dir);

	while (n > 1 && dir[n - 1] == '/')
		dir[--n] = 0;
	if (strcmp(dir, wgethomedir()) == 0 || !isDirectory(dir)) {
		wfree(dir);
		return NULL;
	}
	out = WMCreateArrayWithDestructor(8, wfree);
	templatesIn(out, dir, 0);
	wfree(dir);
	if (WMGetArrayItemCount(out) == 0) {
		WMFreeArray(out);
		return NULL;
	}
	return out;
}

/* a template's name in the menu: its file's, without what ends it (".odt") */
static char *templateTitle(const char *path)
{
	char *name = displayName(baseName(path)), *dot = strrchr(name, '.');

	if (dot && dot != name)
		*dot = 0;
	return name;
}

/* New Document: a submenu of the templates, when there are some */
static void addTemplates(WMMenu *menu, WMFilePanel *panel)
{
	WMMenu *sub;
	WMArrayIterator iter;
	char *path;

	if (panel->templates)
		WMFreeArray(panel->templates);
	if ((panel->templates = templateFiles()) == NULL)
		return;
	sub = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
	WM_ITERATE_ARRAY(panel->templates, path, iter) {
		char *title = templateTitle(path);
		WMMenuItem *item = WMAddMenuItem(sub, title, menuTemplate, panel);

		WMSetMenuItemIconName(sub, item, typeIconName(WMWidgetScreen(panel->win), typeOfFile(path), NULL, ICON_SIZE));
		WMSetMenuItemRepresentedObject(item, path);
		wfree(title);
	}
	WMAddMenuSubmenu(menu, _("New Document"), sub);
}

/* the template chosen copied into the folder viewed, under the name asked (its own, free, at first) */
static void newFromTemplate(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel), *initial, *name, *tmpl = panel->pendingTemplate;

	panel->pendingTemplate = NULL;
	if (tmpl == NULL) {
		wfree(dir);
		return;
	}
	initial = W_FileFreeName(dir, baseName(tmpl), False);
	name = askName(panel, _("New Document"), _("Name of the new file:"), initial);
	wfree(initial);
	if (name) {
		char *path = joinPath(dir, name);
		struct stat st;
		const char *why = lstat(path, &st) == 0 ? _("An item with that name already exists") : W_FileCopy(tmpl, path);

		if (why) {
			errorAlert(panel, _("Can not create %s: %s"), path, why);
		} else {
			undoBegin(_("New Document"));
			undoRecord(UNDO_CREATE, path, NULL);
			undoEnd();
			reloadPanel(panel);
			selectByName(panel, dir, name);
		}
		wfree(path);
		wfree(name);
	}
	wfree(tmpl);
	wfree(dir);
}

/* a link to each item chosen, beside it: "Link to NAME" (a free name) */
static void linkChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	WMArrayIterator iter;
	char *path, *dir = viewDirectory(panel), *last = NULL;

	undoBegin(_("Create Link"));
	WM_ITERATE_ARRAY(paths, path, iter) {
		char *base = wstrprintf(_("Link to %s"), baseName(path)), *name = freshName(dir, base);
		char *dest = joinPath(dir, name);

		if (symlink(path, dest) != 0)
			errorAlert(panel, _("Can not create %s: %s"), dest, strerror(errno));
		else {
			undoRecord(UNDO_CREATE, dest, NULL);
			wfree(last);
			last = wstrdup(name);
		}
		wfree(dest);
		wfree(name);
		wfree(base);
	}
	undoEnd();
	reloadPanel(panel);
	if (last)
		selectByName(panel, dir, last);
	wfree(last);
	wfree(dir);
	WMFreeArray(paths);
}

/*
 * A file of the program's own in its folder of data, $XDG_DATA_HOME/waymaker/<App>
 * (where its resources are looked for first): $XDG_CONFIG_HOME/waymaker/<App>
 * is the file of its settings (the user defaults). New.
 */
static char *appDataPath(const char *name)
{
	const char *app = WMGetApplicationName();

	return wstrprintf("%s/%s/%s", wuserdatapath(), app && *app ? app : "WINGs", name);
}

/*
 * The person's actions: the programs (scripts) of the program's folder of
 * data (wmfiles: ~/.local/share/waymaker/wmfiles/actions), in the
 * menu of the right button by their names; one chosen is run in the folder
 * viewed with the paths of what is chosen as its arguments (none: the folder)
 */
static char *actionsPath(void)
{
	return appDataPath("actions");
}

static void menuAction(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	const char *program = WMGetMenuItemRepresentedObject((WMMenuItem *)w);
	WMArray *paths;
	char **argv, *dir;
	int i, n;

	if (program == NULL)
		return;
	paths = chosenPaths(panel);
	dir = viewDirectory(panel);
	if (WMGetArrayItemCount(paths) == 0)
		WMAddToArray(paths, wstrdup(dir));
	n = (int)WMGetArrayItemCount(paths);
	argv = wmalloc(sizeof(char *) * (size_t)(n + 2));
	argv[0] = (char *)program;
	for (i = 0; i < n; i++)
		argv[i + 1] = WMGetFromArray(paths, i);
	argv[n + 1] = NULL;
	if (WMLaunchCommand(argv, dir, False) < 0)
		errorAlert(panel, _("Can not run %s: %s"), program, _("It could not be started"));
	wfree(argv);
	wfree(dir);
	WMFreeArray(paths);
}

/* Actions: a submenu of the person's actions, when there are some */
static void addActions(WMMenu *menu, WMFilePanel *panel)
{
	char *dir = actionsPath();
	DIR *d = opendir(dir);
	struct dirent *ent;
	WMMenu *sub;
	WMArrayIterator iter;
	char *path;

	if (panel->actions)
		WMFreeArray(panel->actions);
	panel->actions = NULL;
	if (d == NULL) {
		wfree(dir);
		return;
	}
	panel->actions = WMCreateArrayWithDestructor(8, wfree);
	while ((ent = readdir(d)) != NULL) {
		char *full;

		if (ent->d_name[0] == '.')
			continue;
		full = joinPath(dir, ent->d_name);
		if (!isDirectory(full) && access(full, X_OK) == 0)
			WMAddToArray(panel->actions, full);
		else
			wfree(full);
	}
	closedir(d);
	wfree(dir);
	if (WMGetArrayItemCount(panel->actions) == 0)
		return;
	WMSortArray(panel->actions, compareStrings);
	sub = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
	WM_ITERATE_ARRAY(panel->actions, path, iter) {
		char *title = templateTitle(path);	/* its name without what ends it (".sh") */
		WMMenuItem *item = WMAddMenuItem(sub, title, menuAction, panel);

		WMSetMenuItemRepresentedObject(item, path);
		wfree(title);
	}
	WMAddMenuSubmenu(menu, _("Actions"), sub);
}

/* the terminal of the person's defaults, in the folder viewed */
static void openTerminal(WMFilePanel *panel)
{
	char *dir = viewDirectory(panel);

	if (WMLaunchTerminal(dir) < 0)
		errorAlert(panel, _("Can not open a terminal in %s: %s"), dir, _("The terminal could not be started"));
	wfree(dir);
}

/* --- tabs ----------------------------------------------------------------------------- */

/*
 * The tabs of a file manager's pane: what each one shows (its folder,
 * where forward goes, what is chosen, how far it is scrolled), one shown
 * at a time in the pane; a bar of them under the tool bar once there are
 * two. Ctrl+T, Ctrl+W, Ctrl+Tab (Ctrl+Page Down) and the bar.
 */
struct Tab {
	char *dir, *trail;
	WMArray *chosen;	/* the names chosen */
	int scrollY;
};

static void freeTab(void *data)
{
	struct Tab *t = data;

	wfree(t->dir);
	wfree(t->trail);
	if (t->chosen)
		WMFreeArray(t->chosen);
	wfree(t);
}

/* what the pane shows now, into the tab shown */
static void saveTab(WMFilePanel *panel)
{
	struct Tab *t;
	int i, n;

	if (panel->tabs == NULL || panel->tab < 0 || panel->tab >= (int)WMGetArrayItemCount(panel->tabs))
		return;
	t = WMGetFromArray(panel->tabs, panel->tab);
	wfree(t->dir);
	t->dir = panel->virtualBase ? wstrdup(panel->virtualBase) : viewDirectory(panel);
	wfree(t->trail);
	t->trail = panel->trail ? wstrdup(panel->trail) : NULL;
	if (t->chosen)
		WMFreeArray(t->chosen);
	t->chosen = WMCreateArrayWithDestructor(4, wfree);
	n = entryCount(panel);
	for (i = 0; panel->flags.grid && i < n; i++)
		if (entryAt(panel, i)->marked)
			WMAddToArray(t->chosen, wstrdup(entryAt(panel, i)->name));
	t->scrollY = panel->flags.grid ? WMGetScrollViewVisibleRect(panel->gridScroll).pos.y : 0;
}

static void showTabBar(WMFilePanel *panel)
{
	Bool shown = panel->tabs && WMGetArrayItemCount(panel->tabs) > 1;

	if (shown != (WMWidgetIsMapped(panel->tabBar) != 0)) {
		if (shown)
			WMMapWidget(panel->tabBar);
		else
			WMUnmapWidget(panel->tabBar);
	}
	W_InvalidateView(WMWidgetView(panel->tabBar));
}

/* tab i shown: its folder, its history, what was chosen, where it was scrolled */
static void showTab(WMFilePanel *panel, int i)
{
	struct Tab *t;
	int k, n;

	if (panel->tabs == NULL || i < 0 || i >= (int)WMGetArrayItemCount(panel->tabs))
		return;
	if (i != panel->tab)
		saveTab(panel);
	panel->tab = i;
	t = WMGetFromArray(panel->tabs, i);
	{
		char *dir = wstrdup(t->dir), *trail = t->trail ? wstrdup(t->trail) : NULL;

		WMSetFilePanelDirectory(panel, dir);
		wfree(panel->trail);
		panel->trail = trail;	/* forward goes where it went in this tab */
		noteDirectory(panel);
		wfree(dir);
	}
	n = entryCount(panel);
	for (k = 0; t->chosen && panel->flags.grid && k < n; k++) {
		char *name;
		WMArrayIterator iter;

		WM_ITERATE_ARRAY(t->chosen, name, iter)
			if (strcmp(name, entryAt(panel, k)->name) == 0) {
				entryAt(panel, k)->marked = True;
				panel->gridSelected = panel->anchor = k;
			}
	}
	if (panel->flags.grid) {
		WMScrollViewScrollPoint(panel->gridScroll, wmkpoint(0, t->scrollY));
		syncBrowser(panel);
	}
	showTabBar(panel);
	focusFiles(panel);
}

/* a tab more, after the one shown, at dir (NULL: the folder shown), and shown */
static void newTab(WMFilePanel *panel, const char *dir)
{
	struct Tab *t = wmalloc(sizeof(struct Tab));

	if (panel->tabs == NULL) {
		/* the pane as it is: the first tab */
		struct Tab *first = wmalloc(sizeof(struct Tab));

		panel->tabs = WMCreateArrayWithDestructor(4, freeTab);
		WMAddToArray(panel->tabs, first);
		panel->tab = 0;
	}
	saveTab(panel);
	t->dir = dir ? wstrdup(dir) : wstrdup(((struct Tab *)WMGetFromArray(panel->tabs, panel->tab))->dir);
	WMInsertInArray(panel->tabs, panel->tab + 1, t);
	panel->tab++;	/* the one before it, saved: showTab must not save the new one over it */
	{
		int i = panel->tab;

		panel->tab = -1;
		showTab(panel, i);
	}
}

/* tab i closed (the last one: the window) */
static void closeTab(WMFilePanel *panel, int i)
{
	int n = panel->tabs ? (int)WMGetArrayItemCount(panel->tabs) : 1;

	if (n <= 1) {
		WMFilePanelCancel(panel->owner ? panel->owner : panel);
		return;
	}
	if (i < 0 || i >= n)
		return;
	if (i == panel->tab) {
		WMDeleteFromArray(panel->tabs, i);
		panel->tab = -1;
		showTab(panel, i < n - 1 ? i : i - 1);
	} else {
		saveTab(panel);
		WMDeleteFromArray(panel->tabs, i);
		if (i < panel->tab)
			panel->tab--;
		showTabBar(panel);
	}
}

/* the tab at x of the bar (-1: none); *onClose: on its "x" */
static int tabAt(WMFilePanel *panel, int x, Bool *onClose)
{
	int n = panel->tabs ? (int)WMGetArrayItemCount(panel->tabs) : 0;
	int w = n > 0 ? WMIN(TAB_MAX_W, (int)WMWidgetView(panel->tabBar)->size.width / n) : 0, i;

	*onClose = False;
	if (w <= 0 || x < 0)
		return -1;
	i = x / w;
	if (i >= n)
		return -1;
	*onClose = x >= (i + 1) * w - TAB_CLOSE_W;
	return i;
}

static void tabEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	Bool onClose;
	int i;

	if (event->type == MotionNotify || event->type == LeaveNotify) {
		i = event->type == LeaveNotify ? -1 : tabAt(panel, event->x, &onClose);
		if (i != panel->tabHover) {
			panel->tabHover = i;
			W_InvalidateView(WMWidgetView(panel->tabBar));
		}
		return;
	}
	if (event->type != ButtonPress || (i = tabAt(panel, event->x, &onClose)) < 0)
		return;
	if (event->button == Button2 || (event->button == Button1 && onClose))
		closeTab(panel, i);
	else if (event->button == Button1 && i != panel->tab)
		showTab(panel, i);
}

static void paintTabs(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	int n = panel->tabs ? (int)WMGetArrayItemCount(panel->tabs) : 0, i, h = (int)view->size.height;
	int w = n > 0 ? WMIN(TAB_MAX_W, (int)view->size.width / n) : 0, fh = (int)WMFontHeight(font);

	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	for (i = 0; i < n; i++) {
		struct Tab *t = WMGetFromArray(panel->tabs, i);
		/* the one shown: its folder now; the others: where they were */
		char *dir = i == panel->tab ? (panel->virtualTitle ? wstrdup(panel->virtualTitle) : viewDirectory(panel)) : wstrdup(t->dir);
		const char *name = strrchr(dir, '/') && strrchr(dir, '/')[1] ? strrchr(dir, '/') + 1 : dir;
		char *shown = displayName(name);
		int x = i * w;

		if (i == panel->tab)
			paintRoundRect(p, selectionTint(scr, view->backColor), x + TAB_INSET, TAB_INSET, w - 2 * TAB_INSET,
				       h - 2 * TAB_INSET, SEL_RADIUS);
		paintElided(p, font, i == panel->tab ? W_ListItemTextColor(scr, 0) : (scr->secondaryText ? scr->secondaryText : W_ListItemTextColor(scr, 0)),
			    x + TAB_PAD, (h - fh) / 2, w - 2 * TAB_PAD - TAB_CLOSE_W, shown);
		/* its "x", where the pointer is (or on the one shown) */
		if (i == panel->tabHover || i == panel->tab)
			paintCentered(p, font, scr->disabledText, x + w - TAB_CLOSE_W, (h - fh) / 2, TAB_CLOSE_W - TAB_INSET,
				      "\xc3\x97", 2);
		if (i > 0)
			WMPaintFillRect(p, scr->disabledText, x, TAB_PAD, 1, (unsigned)WMAX(1, h - 2 * TAB_PAD));
		wfree(shown);
		wfree(dir);
	}
	WMPaintFillRect(p, scr->disabledText, 0, h - 1, view->size.width, 1);
}

/* the one item chosen is a folder (Open in New Tab) */
static Bool chosenIsFolder(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	Bool dir = WMGetArrayItemCount(paths) == 1 && isDirectory(WMGetFromArray(paths, 0));

	WMFreeArray(paths);
	return dir;
}

/* --- the menu of the right button ------------------------------------------- */

enum {
	OP_NONE, OP_OPEN, OP_OPEN_WITH, OP_CUT, OP_COPY, OP_PASTE, OP_COPY_TO, OP_MOVE_TO, OP_NEW_FOLDER, OP_NEW_FILE,
	OP_RENAME, OP_TRASH, OP_DELETE, OP_HIDDEN, OP_PROPERTIES, OP_EMPTY_TRASH, OP_RESTORE, OP_TEMPLATE, OP_LINK, OP_TERMINAL, OP_UNDO, OP_REDO, OP_COMPRESS, OP_EXTRACT, OP_NEW_TAB,
	OP_COPY_LOCATION
};

static void copyLocation(WMFilePanel *panel);
static W_Remote *serverAt(const char *path);
static void openServerTerminal(WMFilePanel *panel, W_Remote *r);

/* a terminal connected to the server of the folder viewed, in that folder there */
static void menuServerTerminal(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	char *dir = viewDirectory(panel);
	W_Remote *r = serverAt(dir);

	(void)w;
	wfree(dir);
	if (r)
		openServerTerminal(panel, r);
	W_RemoteFree(r);
}

static void openChosen(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);

	if (WMGetArrayItemCount(paths) == 1) {
		char *path = WMGetFromArray(paths, 0);

		if (isDirectory(path))
			WMSetFilePanelDirectory(panel, path);
		else
			WMFilePanelConfirm(panel);
	}
	WMFreeArray(paths);
}

/* the files chosen given to the program picked in Open With */
static void openChosenWith(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);

	if (WMGetArrayItemCount(paths) > 0)
		WMRunOpenWithPanel(WMWidgetScreen(panel->win), panel->win, paths);
	WMFreeArray(paths);
}

static void runOp(WMFilePanel *panel, int op)
{
	switch (op) {
	case OP_OPEN:
		openChosen(panel);
		break;
	case OP_OPEN_WITH:
		openChosenWith(panel);
		break;
	case OP_CUT:
		setClipboard(panel, True);
		break;
	case OP_COPY:
		setClipboard(panel, False);
		break;
	case OP_COPY_LOCATION:
		copyLocation(panel);
		break;
	case OP_PASTE:
		paste(panel);
		break;
	case OP_COPY_TO:
		transferTo(panel, False);
		break;
	case OP_MOVE_TO:
		transferTo(panel, True);
		break;
	case OP_NEW_FOLDER:
		newItem(panel, True);
		break;
	case OP_NEW_FILE:
		newItem(panel, False);
		break;
	case OP_RENAME:
		renameChosen(panel);
		break;
	case OP_TRASH:
		trashChosen(panel);
		break;
	case OP_DELETE:
		deleteChosen(panel);
		break;
	case OP_HIDDEN:
		setShowHidden(panel, !panel->flags.showAllFiles);
		break;
	case OP_PROPERTIES:
		propertiesOfChosen(panel);
		break;
	case OP_EMPTY_TRASH:
		emptyTrash(panel);
		break;
	case OP_RESTORE:
		restoreChosen(panel);
		break;
	case OP_TEMPLATE:
		newFromTemplate(panel);
		break;
	case OP_LINK:
		linkChosen(panel);
		break;
	case OP_TERMINAL:
		openTerminal(panel);
		break;
	case OP_UNDO:
	case OP_REDO:
		undoStep(panel, op == OP_UNDO);
		break;
	case OP_COMPRESS:
		compressChosen(panel);
		break;
	case OP_EXTRACT:
		extractChosen(panel);
		break;
	case OP_NEW_TAB: {
		WMArray *paths = chosenPaths(panel);

		if (WMGetArrayItemCount(paths) == 1)
			newTab(panel, WMGetFromArray(paths, 0));
		WMFreeArray(paths);
		break;
	}
	default:
		break;
	}
}

/* the entry's work once the menu has closed: it may open panels of its own */
static void runPendingOp(void *data)
{
	WMFilePanel *panel = data;
	int op = panel->pendingOp;

	panel->pendingOp = OP_NONE;
	panel->pendingHandler = NULL;
	runOp(panel, op);
	panel->flags.menuForFolder = 0;
}

static void menuEntry(WMFilePanel *panel, int op)
{
	panel->pendingOp = op;
	if (panel->pendingHandler == NULL)
		panel->pendingHandler = WMAddIdleHandler(runPendingOp, panel);
}

#define MENU_ACTION(fn, op) \
	static void fn(WMWidget *w, void *data) { (void)w; menuEntry(data, op); }
MENU_ACTION(menuOpen, OP_OPEN)
MENU_ACTION(menuOpenWith, OP_OPEN_WITH)
MENU_ACTION(menuCut, OP_CUT)
MENU_ACTION(menuCopy, OP_COPY)
MENU_ACTION(menuCopyLocation, OP_COPY_LOCATION)
MENU_ACTION(menuPaste, OP_PASTE)
MENU_ACTION(menuCopyTo, OP_COPY_TO)
MENU_ACTION(menuMoveTo, OP_MOVE_TO)
MENU_ACTION(menuNewFolder, OP_NEW_FOLDER)
MENU_ACTION(menuNewFile, OP_NEW_FILE)
MENU_ACTION(menuRename, OP_RENAME)
MENU_ACTION(menuTrash, OP_TRASH)
MENU_ACTION(menuDelete, OP_DELETE)
MENU_ACTION(menuHidden, OP_HIDDEN)
MENU_ACTION(menuProperties, OP_PROPERTIES)
MENU_ACTION(menuEmptyTrash, OP_EMPTY_TRASH)
MENU_ACTION(menuRestore, OP_RESTORE)
MENU_ACTION(menuLink, OP_LINK)
MENU_ACTION(menuTerminal, OP_TERMINAL)
MENU_ACTION(menuUndo, OP_UNDO)
MENU_ACTION(menuRedo, OP_REDO)
MENU_ACTION(menuCompress, OP_COMPRESS)
MENU_ACTION(menuExtract, OP_EXTRACT)
MENU_ACTION(menuNewTab, OP_NEW_TAB)
#undef MENU_ACTION

/* an entry of New Document: its template (the item's represented object) made in the folder viewed */
static void menuTemplate(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	const char *path = WMGetMenuItemRepresentedObject((WMMenuItem *)w);

	if (path == NULL)
		return;
	wfree(panel->pendingTemplate);
	panel->pendingTemplate = wstrdup(path);
	menuEntry(panel, OP_TEMPLATE);
}

static WMMenuItem *addEntry(WMMenu *menu, const char *title, WMAction *action, WMFilePanel *panel,
			    const char *icon, const char *shortcut)
{
	WMMenuItem *item = WMAddMenuItem(menu, title, action, panel);

	if (icon)
		WMSetMenuItemIconName(menu, item, icon);
	if (shortcut)
		WMSetMenuItemShortcut(item, shortcut);
	return item;
}

/* made each time it opens: for the entries chosen, else for the folder viewed */
/* a group of the menu begins: a line between it and the one before (none first, none twice) */
static void menuGroup(WMMenu *menu)
{
	int n = WMGetMenuItemCount(menu);

	if (n > 0 && !WMMenuItemIsSeparator(WMGetMenuItemAt(menu, n - 1)))
		WMAddMenuSeparator(menu);
}

/*
 * The menu of the right button, in groups as the other file managers have
 * it: what Ctrl+Z would undo, opening, making new, the clipboard and the
 * names, the Trash, the terminal and the actions, the archives, the view
 * and the properties
 */
static void fillContextMenu(WMMenu *menu, void *data)
{
	WMFilePanel *panel = data;
	int n = panel->menuCount;
	Bool inTrash = viewingTrash(panel);
	WMMenuItem *item;

	WMRemoveAllMenuItems(menu);
	if (n == 0 && panel->flags.manager && (undoTitle(True) || undoTitle(False))) {
		/* the folder's menu: what Ctrl+Z and Ctrl+Shift+Z would do */
		char *t;

		if (undoTitle(True)) {
			t = wstrprintf(_("Undo %s"), undoTitle(True));
			addEntry(menu, t, menuUndo, panel, "edit-undo", "Ctrl+Z");
			wfree(t);
		}
		if (undoTitle(False)) {
			t = wstrprintf(_("Redo %s"), undoTitle(False));
			addEntry(menu, t, menuRedo, panel, "edit-redo", "Ctrl+Shift+Z");
			wfree(t);
		}
	}

	/* opening */
	menuGroup(menu);
	if (n == 1)
		addEntry(menu, _("Open"), menuOpen, panel, "document-open", NULL);
	if (n == 1 && panel->flags.manager && chosenIsFolder(panel))
		addEntry(menu, _("Open in New Tab"), menuNewTab, panel, "tab-new", NULL);
	if (n > 0 && panel->flags.manager) {
		/* files, no folder among them: another program than their default */
		WMArray *paths = chosenPaths(panel);
		WMArrayIterator iter;
		char *path;
		Bool files = True;

		WM_ITERATE_ARRAY(paths, path, iter)
			if (isDirectory(path))
				files = False;
		WMFreeArray(paths);
		if (files)
			addEntry(menu, _("Open With..."), menuOpenWith, panel, NULL, NULL);
	}

	/* making new */
	menuGroup(menu);
	addEntry(menu, _("New Folder..."), menuNewFolder, panel, "folder-new", "Ctrl+Shift+N");
	addEntry(menu, _("New File..."), menuNewFile, panel, "document-new", NULL);
	if (panel->flags.manager)
		addTemplates(menu, panel);

	/* the clipboard, the names */
	menuGroup(menu);
	if (n > 0) {
		addEntry(menu, _("Cut"), menuCut, panel, "edit-cut", "Ctrl+X");
		addEntry(menu, _("Copy"), menuCopy, panel, "edit-copy", "Ctrl+C");
	}
	/* the path as text (a server's address on a server): of what is chosen, else of the folder */
	if (n > 0 || !panel->virtualPaths)
		addEntry(menu, _("Copy Location"), menuCopyLocation, panel, "edit-copy", "Ctrl+Alt+C");
	item = addEntry(menu, _("Paste"), menuPaste, panel, "edit-paste", "Ctrl+V");
	/* ours, or another program's clipboard: what it holds is known when asked */
	WMSetMenuItemEnabled(item, clipPaths != NULL || WMGetSelectionOwnerView(WMWidgetScreen(panel->win), WMSelectionClipboard) == NULL);
	if (n > 0) {
		addEntry(menu, _("Copy To..."), menuCopyTo, panel, NULL, NULL);
		addEntry(menu, _("Move To..."), menuMoveTo, panel, NULL, NULL);
	}
	if (n >= 1 && !inTrash)
		addEntry(menu, _("Rename..."), menuRename, panel, NULL, "F2");
	if (n > 0 && panel->flags.manager && !inTrash)
		addEntry(menu, n == 1 ? _("Create Link") : _("Create Links"), menuLink, panel, "insert-link", NULL);

	/* the Trash */
	if (n > 0) {
		menuGroup(menu);
		/*
		 * In the Trash already: deleted for good, by Delete too. Elsewhere
		 * Move to Trash, Delete Permanently in its place while Shift is held
		 * (as Shift+Delete): not chosen by a slip.
		 */
		if (inTrash) {
			addEntry(menu, _("Restore"), menuRestore, panel, "edit-undo", NULL);
			addEntry(menu, _("Delete Permanently"), menuDelete, panel, "edit-delete", "Del");
		} else if (WMGetMenuModifiers(menu) & ShiftMask) {
			addEntry(menu, _("Delete Permanently"), menuDelete, panel, "edit-delete", "Shift+Del");
		} else {
			addEntry(menu, _("Move to Trash"), menuTrash, panel, "user-trash", "Del");
		}
	}
	if (inTrash && panel->flags.manager) {
		item = addEntry(menu, _("Empty Trash"), menuEmptyTrash, panel, "user-trash-full", NULL);
		WMSetMenuItemEnabled(item, trashItemCount() > 0);
	}

	/* the terminal, the actions */
	menuGroup(menu);
	if (n == 0 && panel->flags.manager)
		addEntry(menu, _("Open Terminal Here"), menuTerminal, panel, "utilities-terminal", NULL);
	/* on the network only: in a folder of a server (Recent is none, whatever it was opened over) */
	if (n == 0 && panel->flags.manager && !inTrash && !panel->virtualRecent && !panel->networkShown) {
		char *viewed = viewDirectory(panel);
		W_Remote *server = serverAt(viewed);

		if (server && strcmp(server->scheme, "sftp") == 0)
			addEntry(menu, _("Open Terminal on the Server"), menuServerTerminal, panel, "utilities-terminal", NULL);
		W_RemoteFree(server);
		wfree(viewed);
	}
	if (panel->flags.manager && !inTrash)
		addActions(menu, panel);

	/* the archives */
	if (n > 0 && panel->flags.manager && !inTrash) {
		menuGroup(menu);
		if (chosenAreArchives(panel))
			addEntry(menu, _("Extract Here"), menuExtract, panel, "archive-extract", NULL);
		addEntry(menu, _("Compress..."), menuCompress, panel, "archive-insert", NULL);
	}

	/* the view, what it is */
	menuGroup(menu);
	item = addEntry(menu, _("Show Hidden Files"), menuHidden, panel, NULL, "Ctrl+H");
	WMSetMenuItemState(item, panel->flags.showAllFiles ? 1 : 0);
	if (n <= 1)
		addEntry(menu, _("Properties"), menuProperties, panel, "document-properties", "Alt+Return");
}

/* at x, y of view (its coordinates) */
/*
 * At rootX, rootY: where the click was, in the root coordinates of the
 * event (those the popup is placed in: a window zoomed has its views in
 * other units than its surface, the click's own are always right).
 */
static void popUpContextMenu(WMFilePanel *panel, WMView *view, int rootX, int rootY, Bool shift)
{
	WMArray *paths = chosenPaths(panel);

	panel->menuCount = (int)WMGetArrayItemCount(paths);
	WMFreeArray(paths);
	if (panel->menu == NULL) {
		panel->menu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
		WMSetMenuShowsIndicators(panel->menu, True);
		WMSetMenuFillAction(panel->menu, fillContextMenu, panel);
		/* Shift pressed or let go while it is open: Move to Trash and Delete Permanently trade places */
		WMSetMenuRefillsOnModifiers(panel->menu, True);
	}
	WMSetMenuModifiers(panel->menu, shift ? ShiftMask : 0);
	WMPopUpMenuFromView(panel->menu, view, rootX, rootY);
}

/* the right button on a column of the browser: the row under it chosen (when it was not), its menu */
static void listContextEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int column = 0, row;
	WMList *list;

	(void)panel;
	if (event->type != ButtonPress || event->button != Button3)
		return;
	panel = panelOfList(event->view, &column);
	if (panel == NULL || panel->flags.grid)
		return;
	list = WMGetBrowserListInColumn(panel->browser, column);
	row = WMGetListRowAtY(list, event->y);
	panel->flags.menuForFolder = 0;
	if (row >= 0) {
		WMListItem *item = WMGetListItem(list, row);

		if (!item->selected) {
			char *dir = directoryOfColumn(panel->browser, column);

			selectByName(panel, dir, item->text);
			wfree(dir);
		}
	} else {
		/* on no row: the folder of the column */
		char *dir = directoryOfColumn(panel->browser, column);

		WMSetBrowserPath(panel->browser, dir);
		clearName(panel);
		showDirectory(panel);
		layout(panel);
		wfree(dir);
		panel->flags.menuForFolder = 1;
	}
	popUpContextMenu(panel, event->view, event->x_root, event->y_root, (event->state & ShiftMask) != 0);
}

/* --- the status line ------------------------------------------------------------- */

/* "3 folders", "1 file": new */
static char *countText(int n, const char *one, const char *many)
{
	return n == 1 ? wstrdup(_(one)) : wstrprintf(_(many), n);
}

/*
 * The free space of the servers mounted: asked in the background (it is a
 * command run on the server), again when a folder of it is gone into; until
 * it is told, the one told before
 */
typedef struct {
	char *mount;
	long long bytes;	/* -1: not known */
	Bool wanted;	/* to be asked the next time it is shown */
	W_RemoteAsk *ask;
	W_RemoteAsk *trashAsk;	/* the same for the items in its Trash */
	long long trashItems;
	Bool trashWanted;
} ServerSpace;

static WMArray *serverSpaces;

static Bool spaceTold(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	ServerSpace *s = data;
	int i;

	(void)text;
	(void)index;
	if (!over) {
		s->bytes = value;
		return True;
	}
	W_RemoteAskCancel(a);
	s->ask = NULL;
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);

		updateStatus(p);
		W_InvalidateView(WMWidgetView(p->placesArea));
	}
	return False;
}

static ServerSpace *serverSpace(const char *mount)
{
	WMArrayIterator iter;
	ServerSpace *s;

	if (serverSpaces == NULL)
		serverSpaces = WMCreateArray(2);
	WM_ITERATE_ARRAY(serverSpaces, s, iter)
		if (strcmp(s->mount, mount) == 0)
			return s;
	s = wmalloc(sizeof(ServerSpace));
	s->mount = wstrdup(mount);
	s->bytes = -1;
	s->wanted = True;
	s->trashWanted = True;
	WMAddToArray(serverSpaces, s);
	return s;
}

/* the free space of a server to be asked again when it is shown */
static void wantSpace(const char *mount)
{
	serverSpace(mount)->wanted = True;
}

/* the items in the Trash of a server told: the places, the button follow when they are others */
static Bool trashTold(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	ServerSpace *s = data;
	int i;

	(void)index;
	(void)text;
	if (over) {
		W_RemoteAskCancel(a);
		s->trashAsk = NULL;
		return False;
	}
	if (value < 0 || value == s->trashItems)
		return True;
	s->trashItems = value;
	rebuildAllPlaces();
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++)
		showTrashButton(WMGetFromArray(allPanels, i));
	return True;
}

/* the items in the Trash of every server mounted, as told last; asked in the background when they may be others */
static int serverTrashItems(void)
{
	WMArray *mounts = W_RemoteMounts();
	WMArrayIterator iter;
	long long n = 0;
	char *uri;

	WM_ITERATE_ARRAY(mounts, uri, iter) {
		W_Remote *r = W_RemoteParse(uri);
		char *where = r ? W_RemoteMountPoint(r) : NULL;
		ServerSpace *s;

		W_RemoteFree(r);
		if (where == NULL)
			continue;
		s = serverSpace(where);
		if (s->trashWanted && s->trashAsk == NULL) {
			WMArray *one = WMCreateArray(1);

			s->trashWanted = False;
			WMAddToArray(one, where);
			s->trashAsk = W_RemoteAskStart(W_REMOTE_ASK_TRASH, one, False, trashTold, s);
			WMFreeArray(one);
		}
		n += s->trashItems;
		wfree(where);
	}
	WMFreeArray(mounts);
	return (int)n;
}

/* something went to a Trash, or left it: those of the servers to be asked again */
static void wantServerTrashes(void)
{
	WMArrayIterator iter;
	ServerSpace *s;

	if (serverSpaces)
		WM_ITERATE_ARRAY(serverSpaces, s, iter)
			s->trashWanted = True;
}

/* a server about to be unmounted: its free space no longer asked */
static void dropSpace(const char *mount)
{
	ServerSpace *s = serverSpace(mount);

	W_RemoteAskCancel(s->ask);
	s->ask = NULL;
	W_RemoteAskCancel(s->trashAsk);
	s->trashAsk = NULL;
	s->trashWanted = False;
	s->trashItems = 0;
	s->wanted = False;
	s->bytes = -1;
}

/* the bytes free where path is; False: not known, or not yet */
static Bool freeBytes(const char *path, double *bytes)
{
	char *mount = W_RemoteMountOf(path);
	struct statvfs fs;
	ServerSpace *s;

	if (mount == NULL) {
		if (path == NULL || statvfs(path, &fs) != 0 || fs.f_blocks == 0)
			return False;
		*bytes = (double)fs.f_bavail * (double)fs.f_frsize;
		return True;
	}
	s = serverSpace(mount);
	if (s->wanted && s->ask == NULL) {
		WMArray *one = WMCreateArray(1);

		s->wanted = False;
		WMAddToArray(one, mount);
		s->ask = W_RemoteAskStart(W_REMOTE_ASK_FREE, one, False, spaceTold, s);
		WMFreeArray(one);
	}
	wfree(mount);
	*bytes = (double)s->bytes;
	return s->bytes >= 0;
}

/* the free space of the file system of path: new, NULL when not known */
static char *freeText(const char *path)
{
	char *size, *text;
	double bytes;

	if (!freeBytes(path, &bytes))
		return NULL;
	size = shortSize(bytes);
	text = wstrprintf(_("%s free"), size);
	wfree(size);
	return text;
}

/* one entry, after its name: what it is, its size (a folder: its items) and when it changed: new */
static char *entryDetails(const char *type, Bool isDir, long items, off_t size, time_t mtime)
{
	char when[32], *amount, *text;
	struct tm tm;

	when[0] = 0;
	if (mtime && localtime_r(&mtime, &tm))
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tm);
	if (isDir)
		amount = items < 0 ? wstrdup("") : countText((int)items, N_("1 item"), N_("%d items"));
	else
		amount = shortSize((double)size);
	text = wstrprintf(" \xe2\x80\x94 %s%s%s%s%s", typeText(isDir ? "inode/directory" : type),
			  *amount ? ", " : "", amount, *when ? ", " : "", when);
	wfree(amount);
	return text;
}

static char *virtualStatus(WMFilePanel *panel);
static W_Device *deviceOf(const char *object);
static char *viewedNow(WMFilePanel *panel);
static void updatePreview(WMFilePanel *panel);

/* the status in the width it has: a long name gives up its middle, what is said of it stays in sight */
static void showStatus(WMFilePanel *panel)
{
	const char *before = panel->statusBefore ? panel->statusBefore : "", *after = panel->statusAfter ? panel->statusAfter : "";
	WMFont *font = WMWidgetScreen(panel->win)->normalFont;
	char *name, *text;

	name = panel->statusName ? W_ElidedMiddle(font, panel->statusName, (int)WMWidgetWidth(panel->statusLabel) - 2 * W_TEXT_INSET -
						  WMWidthOfString(font, before, (int)strlen(before)) -
						  WMWidthOfString(font, after, (int)strlen(after))) : wstrdup("");
	text = wstrprintf("%s%s%s", before, name, after);
	WMSetLabelText(panel->statusLabel, text);
	wfree(text);
	wfree(name);
}

static void statusResized(void *self, WMNotification *notif)
{
	(void)notif;
	showStatus(self);
}

/* the folder viewed and what is chosen in it, at the bottom */
static void updateStatus(WMFilePanel *panel)
{
	char *text = NULL, *name = NULL, *before = NULL;	/* the name of the one chosen, before text; what is said before both */

	if (panel->statusLabel == NULL)
		return;
	if (panel->flags.grid) {
		int i, n = entryCount(panel), dirs = 0, files = 0, marked = 0;
		double bytes = 0, markedBytes = 0;
		FileEntry *one = NULL;

		for (i = 0; i < n; i++) {
			FileEntry *e = entryAt(panel, i);

			if (e->isDir)
				dirs++;
			else {
				files++;
				bytes += (double)e->size;
			}
			if (e->marked) {
				marked++;
				one = e;
				markedBytes += e->isDir ? 0 : (double)e->size;
			}
		}
		if (marked == 1) {
			statEntry(panel, one);
			if (one->isDir && one->items < 0 && one->items != -2) {
				char *path = joinPath(panel->gridDir, one->name);

				if (!onServer(path)) {
					one->items = folderItems(panel, path);
				} else if (one->items == ITEMS_UNKNOWN) {
					one->items = ITEMS_ASKED;	/* said once it is known */
					countLater(panel);
				}
				wfree(path);
			}
			text = entryDetails(entryType(panel, one), one->isDir, one->items, one->size, one->mtime);
			name = displayName(one->name);
			{
				/* in the Trash: where it was and when it was moved there */
				char *path = joinPath(panel->gridDir, one->name), *from = trashedText(path);

				if (from) {
					char *more = wstrprintf("%s \xe2\x80\x94 %s", text, from);

					wfree(text);
					text = more;
					wfree(from);
				}
				wfree(path);
			}
		} else if (marked > 1) {
			char *size = shortSize(markedBytes), *count = countText(marked, N_("1 chosen"), N_("%d chosen"));

			text = wstrprintf("%s (%s)", count, size);
			wfree(count);
			wfree(size);
		} else {
			char *d = countText(dirs, N_("1 folder"), N_("%d folders")), *f = countText(files, N_("1 file"), N_("%d files"));
			char *space = freeText(panel->gridDir);
			/* their size once every one is known (statRest says it then) */
			char *size = allStatted(panel) ? shortSize(bytes) : NULL;

			text = wstrprintf("%s, %s%s%s%s%s%s", d, f, size ? " (" : "", size ? size : "", size ? ")" : "",
					  space ? " \xe2\x80\x94 " : "", space ? space : "");
			wfree(d);
			wfree(f);
			wfree(size);
			wfree(space);
		}
	} else {
		/* the columns: the file chosen, else the folder's free space */
		int col = WMGetBrowserNumberOfColumns(panel->browser) - 1;
		WMListItem *item = col >= 0 ? WMGetBrowserSelectedItemInColumn(panel->browser, col) : NULL;
		char *dir = currentDirectory(panel);

		if (item && !item->isBranch) {
			char *path = joinPath(dir, item->text);
			struct stat st;

			if (stat(path, &st) == 0) {
				text = entryDetails(typeOfFile(path), False, -1, st.st_size, st.st_mtime);
				name = displayName(item->text);
			}
			wfree(path);
		}
		if (text == NULL)
			text = freeText(dir);
		wfree(dir);
	}
	if (panel->remoteLive && text && panel->virtualPaths == NULL) {
		char *more = wstrprintf("%s \xe2\x80\x94 %s", text, _("live"));

		wfree(text);
		text = more;
	}
	if (panel->networkShown) {
		/* no folder shown: the servers only */
		wfree(text);
		wfree(name);
		text = name = NULL;
	}
	if (panel->flags.grid && panel->virtualTitle) {
		char *what = virtualStatus(panel);

		before = wstrprintf("%s%s", what, text && *text ? " \xe2\x80\x94 " : "");
		wfree(what);
	}
	if (panel->flags.grid && panel->filter) {
		/* narrowed by what was typed: said first */
		char *shown = wstrprintf(_("Names with \xe2\x80\x9c%s\xe2\x80\x9d (Escape: all)"), panel->filter);
		char *more = wstrprintf("%s%s%s", shown, before || (text && *text) ? " \xe2\x80\x94 " : "", before ? before : "");

		wfree(shown);
		wfree(before);
		before = more;
	}
	if (panel->openDir) {
		wfree(text);
		wfree(name);
		wfree(before);
		name = before = NULL;
		text = wstrprintf(_("Opening %s\xe2\x80\xa6"), baseName(panel->openDir));
	}
	if (panel->chosenDevice) {
		char *now = viewedNow(panel);

		if (deviceOf(panel->chosenDevice) == NULL || strcmp(now, panel->chosenAt) != 0) {
			forgetDevice(panel);
		} else if (W_DevicesMissing()) {
			/* a disk chosen that nothing can mount: what to install, while it is */
			wfree(text);
			wfree(name);
			wfree(before);
			name = before = NULL;
			text = wstrdup(_("UDisks2 is missing: install the udisks2 package to mount the disks"));
		}
		wfree(now);
	}
	wfree(panel->statusBefore);
	wfree(panel->statusName);
	wfree(panel->statusAfter);
	panel->statusBefore = before;
	panel->statusName = name;
	panel->statusAfter = text;
	showStatus(panel);
	updatePreview(panel);
}

/* --- the view of each folder, remembered ------------------------------------------- */

/*
 * A file manager's window shows each folder as it was last shown: its
 * sort, groups, icon sizes and hidden files, kept in
 * $XDG_STATE_HOME/libwings/folder-views (a dictionary by path). The last
 * ones chosen are also those of the folders never changed ("Default"), and
 * the size of the window (unsplit) is kept with them. The view (list, grid,
 * columns) is the window's: it stays from folder to folder, the last one
 * chosen the view of the next window.
 */
#define VIEWS_FILE "libwings/folder-views"
#define VIEWS_DEFAULT "Default"
#define VIEWS_SAVE_MS 800	/* written this long after the last change */
#define VIEWS_KEEP 1000	/* past this many folders, those gone are forgotten */

static WMPropList *folderViews;	/* the dictionary, read once */
static WMHandlerID viewsSaveTimer;

static const char *const viewNames[] = { "list", "grid", "columns" };
static const char *const sortNames[COL_COUNT] = { "name", "size", "type", "modified" };
static const char *const groupNames[] = { "none", "name", "size", "type", "modified" };

static char *viewsPath(void)
{
	return wxdguserdir(WXDGState, VIEWS_FILE);
}

static WMPropList *views(void)
{
	if (folderViews == NULL) {
		char *path = viewsPath();

		folderViews = WMReadPropListFromFile(path);
		wfree(path);
		if (folderViews && !WMIsPLDictionary(folderViews)) {
			WMReleasePropList(folderViews);
			folderViews = NULL;
		}
		if (folderViews == NULL)
			folderViews = WMCreatePLDictionary(NULL, NULL);
	}
	return folderViews;
}

static void saveViews(void *data)
{
	char *path = viewsPath(), *slash = strrchr(path, '/');
	WMPropList *keys = WMGetPLDictionaryKeys(views());
	int i, n = WMGetPropListItemCount(keys);

	(void)data;
	viewsSaveTimer = NULL;
	/* too many: the folders that are no more forgotten */
	for (i = 0; n > VIEWS_KEEP && i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);
		const char *dir = WMGetFromPLString(k);

		if (dir[0] == '/' && !isDirectory(dir)) {
			WMRemoveFromPLDictionary(views(), k);
			n--;
		}
	}
	WMReleasePropList(keys);
	if (slash) {
		*slash = 0;
		wmkdirhier(path);
		*slash = '/';
	}
	if (!WMWritePropListToFile(views(), path))
		wwarning("file panel: could not write %s", path);
	wfree(path);
}

static void scheduleSaveViews(void)
{
	if (viewsSaveTimer)
		WMDeleteTimerHandler(viewsSaveTimer);
	viewsSaveTimer = WMAddTimerHandler(VIEWS_SAVE_MS, saveViews, NULL);
}

static void putString(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

static void putInt(WMPropList *dict, const char *key, int value)
{
	char buf[16];

	snprintf(buf, sizeof(buf), "%d", value);
	putString(dict, key, buf);
}

static const char *getString(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(dict, k);

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/* the index of value in names, else fallback */
static int nameIndex(const char *value, const char *const *names, int count, int fallback)
{
	int i;

	for (i = 0; value && i < count; i++)
		if (strcasecmp(value, names[i]) == 0)
			return i;
	return fallback;
}

/* the zoom whose icons are nearest that size */
static int zoomOfSize(const char *value, const int *sizes, int count, int fallback)
{
	int size = value ? atoi(value) : 0, i, best = fallback;

	for (i = 0; size > 0 && i < count; i++)
		if (best < 0 || abs(sizes[i] - size) < abs(sizes[best] - size))
			best = i;
	return best;
}

/* what the panel shows now, as remembered: new */
static WMPropList *describeView(WMFilePanel *panel)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);

	putString(d, "View", viewNames[WMGetFilePanelView(panel)]);
	putString(d, "SortBy", sortNames[panel->sortKey]);
	putString(d, "Descending", panel->sortDescending ? "YES" : "NO");
	putString(d, "FoldersFirst", panel->foldersFirst ? "YES" : "NO");
	putString(d, "GroupBy", groupNames[panel->groupBy]);
	putInt(d, "GridIconSize", gridZooms[panel->gridZoom]);
	putInt(d, "ListIconSize", listZooms[panel->listZoom]);
	putString(d, "HiddenFiles", panel->flags.showAllFiles ? "YES" : "NO");
	return d;
}

/* the view of the folder viewed remembered, and as the view of the others (a file manager's) */
static void rememberView(WMFilePanel *panel)
{
	char *dir;
	WMPropList *d, *k;

	if (!panel->flags.manager || panel->applyingView || panel->virtualPaths)
		return;	/* a search, the recent files: no folder's view */
	dir = viewDirectory(panel);
	d = describeView(panel);
	k = WMCreatePLString(dir);
	WMPutInPLDictionary(views(), k, d);
	WMReleasePropList(k);
	{
		WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *old = WMGetFromPLDictionary(views(), dk);
		WMPropList *copy = WMDeepCopyPropList(d);
		const char *w = old ? getString(old, "WindowWidth") : NULL, *h = old ? getString(old, "WindowHeight") : NULL;

		/* the window's size stays with the default */
		if (w && h) {
			putString(copy, "WindowWidth", w);
			putString(copy, "WindowHeight", h);
		}
		WMPutInPLDictionary(views(), dk, copy);
		WMReleasePropList(copy);
		WMReleasePropList(dk);
	}
	{
		static const char *const windowKeys[] = { "View", "GridIconSize", "ListIconSize" };
		size_t i;

		for (i = 0; i < sizeof(windowKeys) / sizeof(windowKeys[0]); i++) {
			WMPropList *vk = WMCreatePLString(windowKeys[i]);

			WMRemoveFromPLDictionary(d, vk);	/* the window's, not the folder's */
			WMReleasePropList(vk);
		}
	}
	WMReleasePropList(d);
	wfree(dir);
	scheduleSaveViews();
}

/* the size of a file manager's window (one pane) kept for the next one */
static void rememberWindowSize(WMFilePanel *panel)
{
	WMPropList *dk, *d;
	WMSize size;

	if (!panel->flags.manager || panel->owner || panel->split || !WMWidgetIsMapped(panel->win) ||
	    WMIsWindowSizeImposed(panel->win))
		return;
	size = WMGetViewSize(WMWidgetView(panel->win));
	dk = WMCreatePLString(VIEWS_DEFAULT);
	d = WMGetFromPLDictionary(views(), dk);
	if (d == NULL) {
		d = WMCreatePLDictionary(NULL, NULL);
		WMPutInPLDictionary(views(), dk, d);
		WMReleasePropList(d);
	}
	{
		const char *w = getString(d, "WindowWidth"), *h = getString(d, "WindowHeight");

		if (w && h && atoi(w) == (int)size.width && atoi(h) == (int)size.height) {
			WMReleasePropList(dk);
			return;
		}
	}
	putInt(d, "WindowWidth", (int)size.width);
	putInt(d, "WindowHeight", (int)size.height);
	WMReleasePropList(dk);
	scheduleSaveViews();
}

/* a number of the default view, kept for the next windows */
static void putDefaultInt(const char *key, int value)
{
	WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);

	if (d == NULL) {
		d = WMCreatePLDictionary(NULL, NULL);
		WMPutInPLDictionary(views(), dk, d);
		WMReleasePropList(d);
	}
	putInt(d, key, value);
	WMReleasePropList(dk);
	scheduleSaveViews();
}

static int defaultInt(const char *key, int fallback)
{
	WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);
	const char *v = d ? getString(d, key) : NULL;

	WMReleasePropList(dk);
	return v && atoi(v) > 0 ? atoi(v) : fallback;
}

/* the widths of the list's columns kept (a file manager's) */
static void rememberColumns(WMFilePanel *panel)
{
	if (!panel->flags.manager)
		return;
	putDefaultInt("SizeColumnWidth", panel->colW[COL_SIZE]);
	putDefaultInt("TypeColumnWidth", panel->colW[COL_TYPE]);
	putDefaultInt("ModifiedColumnWidth", panel->colW[COL_MODIFIED]);
}

static void resort(WMFilePanel *panel);

/* what is remembered for dir (else the default) put on; first: the window's view too, the last one chosen */
static void applyFolderView(WMFilePanel *panel, const char *dir, Bool first)
{
	WMPropList *k = WMCreatePLString(dir), *d = WMGetFromPLDictionary(views(), k), *dk, *def;
	int view, sortKey, groupBy, gridZoom, listZoom;
	Bool descending, foldersFirst, hidden, changed;
	const char *v;

	WMReleasePropList(k);
	dk = WMCreatePLString(VIEWS_DEFAULT);
	def = WMGetFromPLDictionary(views(), dk);
	WMReleasePropList(dk);
	if (d == NULL)
		d = def;
	if (d == NULL || !WMIsPLDictionary(d))
		return;
	view = (int)WMGetFilePanelView(panel);
	if (first && def && WMIsPLDictionary(def))
		view = nameIndex(getString(def, "View"), viewNames, 3, view);
	sortKey = nameIndex(getString(d, "SortBy"), sortNames, COL_COUNT, panel->sortKey);
	groupBy = nameIndex(getString(d, "GroupBy"), groupNames, 5, panel->groupBy);
	/* the size of the icons is the window's: the same from folder to folder, the last one chosen */
	gridZoom = panel->gridZoom;
	listZoom = panel->listZoom;
	if (first && def && WMIsPLDictionary(def)) {
		gridZoom = zoomOfSize(getString(def, "GridIconSize"), gridZooms, GRID_ZOOMS, gridZoom);
		listZoom = zoomOfSize(getString(def, "ListIconSize"), listZooms, LIST_ZOOMS, listZoom);
	}
	descending = (v = getString(d, "Descending")) ? strcasecmp(v, "YES") == 0 : panel->sortDescending;
	foldersFirst = (v = getString(d, "FoldersFirst")) ? strcasecmp(v, "YES") == 0 : panel->foldersFirst;
	hidden = (v = getString(d, "HiddenFiles")) ? strcasecmp(v, "YES") == 0 : panel->flags.showAllFiles;
	changed = sortKey != panel->sortKey || groupBy != panel->groupBy || gridZoom != panel->gridZoom ||
		listZoom != panel->listZoom || descending != panel->sortDescending || foldersFirst != panel->foldersFirst;
	panel->applyingView = True;
	panel->sortKey = sortKey;
	panel->groupBy = groupBy;
	panel->gridZoom = gridZoom;
	panel->listZoom = listZoom;
	panel->sortDescending = descending;
	panel->foldersFirst = foldersFirst;
	if (hidden != (Bool)panel->flags.showAllFiles) {
		panel->flags.showAllFiles = hidden ? 1 : 0;
		reloadPanel(panel);
		changed = False;	/* read again: sorted as said */
	}
	if (view != (int)WMGetFilePanelView(panel))
		WMSetFilePanelView(panel, (WMFilePanelView)view);
	else if (changed && panel->flags.grid)
		resort(panel);
	showZoom(panel);
	panel->applyingView = False;
}

/* --- the places: the sidebar ------------------------------------------------------ */

/*
 * At the left of the files: the home and the user folders that are
 * (user-dirs.dirs), the Trash, the whole file system, then the program's
 * bookmarks (in its folder of data, "file://URI label" lines
 * as gtk-3.0/bookmarks, begun with those the first time). A click goes there; the folder viewed is shown chosen.
 * Folders dropped on its empty part are bookmarked, files dropped on a
 * place go there (the menu of the drop); a bookmark is removed with the
 * menu of the right button. F9 shows or hides it.
 */
struct Place {
	char *label, *path;	/* path NULL: the title of a group */
	const char *icon;
	Bool bookmark;
	Bool recent;	/* the recent files: no folder */
	char *device;	/* a device's UDisks2 object (its path "" when not mounted) */
	Bool noDisks;	/* in place of the devices: UDisks2 is missing, and nothing else names them */
	char *server;	/* a remembered server's address (its path where it is mounted, "" when not) */
	Bool connect;	/* the Network page */
	Bool freeShown;	/* its free space at the right */
};

/* the program's own, in its folder of data (wmfiles: ~/.local/share/waymaker/wmfiles/bookmarks) */
static char *bookmarksPath(void)
{
	return appDataPath("bookmarks");
}

/*
 * The first time, the program's bookmarks begun with those the other
 * programs share ($XDG_CONFIG_HOME/gtk-3.0/bookmarks): the same lines,
 * "file://URI label"; from then on each file is its own
 */
static void beginBookmarks(void)
{
	char *path = bookmarksPath(), *from, *slash;
	FILE *in, *out;
	char buf[4096];
	size_t n;

	if (access(path, F_OK) == 0) {
		wfree(path);
		return;
	}
	from = wxdguserdir(WXDGConfig, "gtk-3.0/bookmarks");
	in = fopen(from, "r");
	wfree(from);
	if (in == NULL) {
		wfree(path);
		return;
	}
	if ((slash = strrchr(path, '/')) != NULL) {
		*slash = 0;
		wmkdirhier(path);
		*slash = '/';
	}
	if ((out = fopen(path, "w")) != NULL) {
		while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
			fwrite(buf, 1, n, out);
		fclose(out);
	}
	fclose(in);
	wfree(path);
}

/* folders renamed (WMUserDirectoryRename): the bookmarks to them and to what is inside them follow */
void W_BookmarksMoved(WMArray *renames)
{
	char *path = bookmarksPath(), *text = wstrdup(""), *tmp, line[4096];
	FILE *in = fopen(path, "r"), *out;
	Bool changed = False;

	while (in && fgets(line, sizeof(line), in)) {
		size_t n = strcspn(line, " \r\n");
		char *uri = wstrndup(line, n), *dir = wpathfromfileuri(uri), *next;
		WMUserDirectoryRename *r;
		WMArrayIterator iter;
		Bool other = False;

		if (dir)
			WM_ITERATE_ARRAY(renames, r, iter) {
				size_t len = strlen(r->from);

				if (strncmp(dir, r->from, len) == 0 && (dir[len] == '/' || dir[len] == 0)) {
					next = wstrconcat(r->to, dir + len);
					wfree(dir);
					dir = next;
					other = True;
				}
			}
		if (other) {
			wfree(uri);
			uri = wfileuri(dir);
			changed = True;
		}
		next = wstrprintf("%s%s%s", text, uri, line + n);
		wfree(text);
		text = next;
		wfree(uri);
		wfree(dir);
	}
	if (in)
		fclose(in);
	tmp = wstrprintf("%s.new", path);
	if (changed && (out = fopen(tmp, "w")) != NULL) {
		Bool ok = fputs(text, out) >= 0;

		if (fclose(out) != 0 || !ok || rename(tmp, path) != 0)
			unlink(tmp);
	}
	wfree(tmp);
	wfree(text);
	wfree(path);
}

static void rebuildAllPlaces(void);
static WMFilePanel *livePanel(WMFilePanel *panel);
static char *shortSize(double bytes);

/* the free space of a disk, short ("119 GB"): new, NULL when not known */
static char *freeAmount(const char *path)
{
	double b;
	static const char *const units[] = { "kB", "MB", "GB", "TB" };
	int u = -1;

	if (!freeBytes(path, &b))
		return NULL;
	while (b >= 1000 && u < 3) {
		b /= 1000;
		u++;
	}
	return u < 0 ? wstrprintf("%.0f B", b) : wstrprintf("%.0f %s", b, units[u]);
}

static const char *internType(char *type);

static void addPlace(WMFilePanel *panel, char *label, char *path, const char *icon, Bool bookmark)
{
	struct Place *p;

	panel->places = wrealloc(panel->places, sizeof(struct Place) * (size_t)(panel->placeCount + 1));
	p = &panel->places[panel->placeCount++];
	p->label = label;
	p->path = path;
	p->icon = icon;
	p->bookmark = bookmark;
	p->recent = False;
	p->device = NULL;
	p->noDisks = False;
	p->server = NULL;
	p->connect = False;
	p->freeShown = False;
}

static void freePlaces(WMFilePanel *panel)
{
	int i;

	for (i = 0; i < panel->placeCount; i++) {
		wfree(panel->places[i].label);
		wfree(panel->places[i].path);
		wfree(panel->places[i].device);
		wfree(panel->places[i].server);
	}
	wfree(panel->places);
	panel->places = NULL;
	panel->placeCount = 0;
}

/* --- the devices in the sidebar ------------------------------------------------------- */

static W_Device *deviceOf(const char *object)
{
	WMArray *devices = W_Devices();
	int i;

	for (i = 0; object && devices && i < (int)WMGetArrayItemCount(devices); i++) {
		W_Device *d = WMGetFromArray(devices, i);

		if (strcmp(d->object, object) == 0)
			return d;
	}
	return NULL;
}

/* what is viewed and chosen in the panel, to know when it is no longer the same: new */
static char *viewedNow(WMFilePanel *panel)
{
	char *dir, *text;
	int i, marked = 0;

	if (!panel->flags.grid)
		return WMGetBrowserPath(panel->browser);
	dir = viewDirectory(panel);
	for (i = 0; i < entryCount(panel); i++)
		marked += entryAt(panel, i)->marked != 0;
	text = wstrprintf("%d %d %s", marked, marked ? panel->gridSelected : -1, dir);
	wfree(dir);
	return text;
}

/* no disk chosen in the places any more (the status line is the caller's) */
static void forgetDevice(WMFilePanel *panel)
{
	if (panel->chosenDevice == NULL)
		return;
	wfree(panel->chosenDevice);
	wfree(panel->chosenAt);
	panel->chosenDevice = panel->chosenAt = NULL;
	if (panel->placesArea)
		W_InvalidateView(WMWidgetView(panel->placesArea));
}

static void chooseDevice(WMFilePanel *panel, const char *object)
{
	char *chosen = wstrdup(object);

	forgetDevice(panel);
	panel->chosenDevice = chosen;
	panel->chosenAt = viewedNow(panel);
	W_InvalidateView(WMWidgetView(panel->placesArea));
}

/* the devices changed (one came, went, was mounted): every sidebar again */
static void devicesChanged(void *data)
{
	static Bool missing;
	int i;

	(void)data;
	rebuildAllPlaces();
	/* UDisks2 came: no status line says it is missing */
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *panel = WMGetFromArray(allPanels, i);
		Bool came = missing && W_DevicesMissing() == NULL;

		if (came)
			forgetDevice(panel);
		/* the disk chosen may be the one that went */
		if (came || panel->chosenDevice)
			updateStatus(panel);
	}
	missing = W_DevicesMissing() != NULL;
}

/*
 * UDisks2 is missing: said in the status line, whatever was asked of the
 * disk, which is chosen in the places meanwhile (not known there: until the
 * line has something else to say)
 */
static void sayMissing(WMFilePanel *panel, const char *object)
{
	if (deviceOf(object)) {
		chooseDevice(panel, object);
		updateStatus(panel);
		return;
	}
	wfree(panel->statusBefore);
	wfree(panel->statusName);
	wfree(panel->statusAfter);
	panel->statusBefore = wstrdup(_("UDisks2 is missing: install the udisks2 package to mount the disks"));
	panel->statusName = panel->statusAfter = NULL;
	showStatus(panel);
}

/* asked again from the sidebar: still without UDisks2 */
static void disksAsked(const W_DeviceAnswer *answer, void *data)
{
	WMFilePanel *panel = livePanel(data);

	if (panel == NULL || answer->error == NULL)
		return;
	wwarning("file panel: UDisks2: %s", answer->error);
	sayMissing(panel, answer->object);
}

/* mounted: its folder shown; one that would not mount may still be read */
static void deviceMounted(const W_DeviceAnswer *answer, void *data)
{
	WMFilePanel *panel = livePanel(data);
	char *msg;
	int choice;
	W_Device *d;

	if (panel == NULL)
		return;
	if (answer->error && W_DevicesMissing()) {
		d = deviceOf(answer->object);
		if (d && d->mountPoint) {
			/* mounted meanwhile by other means */
			forgetDevice(panel);
			WMSetFilePanelDirectory(panel, d->mountPoint);
		} else {
			sayMissing(panel, answer->object);
		}
		return;
	}
	forgetDevice(panel);
	if (answer->error == NULL) {
		if (answer->mountPoint)
			WMSetFilePanelDirectory(panel, answer->mountPoint);
		return;
	}
	if (!answer->mountFailed || answer->readOnly) {
		errorAlert(panel, _("Can not mount the device%s: %s"), "", answer->error);
		return;
	}
	msg = wstrprintf(_("The device could not be mounted: %s\n\nMounted read-only, its files may still be opened and "
			   "copied, but not changed."), answer->error);
	choice = WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "document-error", _("Error"), msg,
					     _("Mount Read-Only"), _("Cancel"), NULL);
	wfree(msg);
	/* the window may have closed and the device gone meanwhile */
	if (choice == WAPRDefault && livePanel(panel) && (d = deviceOf(answer->object)) != NULL)
		W_DeviceMount(d, True, deviceMounted, panel);
}

/* unmounted (ejected, powered off): a window in it goes to the home */
static void deviceGone(const W_DeviceAnswer *answer, void *data)
{
	WMFilePanel *panel = livePanel(data);

	if (panel == NULL || answer->error == NULL)
		return;
	if (W_DevicesMissing())
		sayMissing(panel, answer->object);
	else
		errorAlert(panel, _("Can not do it to the device%s: %s"), "", answer->error);
}

static W_Device *menuDevice(WMFilePanel *panel)
{
	if (panel->placesMenuFor < 0 || panel->placesMenuFor >= panel->placeCount)
		return NULL;
	return deviceOf(panel->places[panel->placesMenuFor].device);
}

/* a window inside the device about to go: out of it first (its files are not held open) */
static void leaveDevice(W_Device *d)
{
	int i;
	size_t n;

	if (d == NULL || d->mountPoint == NULL)
		return;
	n = strlen(d->mountPoint);
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);
		char *dir = viewDirectory(p);

		if (strncmp(dir, d->mountPoint, n) == 0 && (dir[n] == 0 || dir[n] == '/'))
			WMSetFilePanelDirectory(p, wgethomedir());
		wfree(dir);
	}
}

static void deviceMountEntry(WMWidget *w, void *data)
{
	W_Device *d = menuDevice(data);

	(void)w;
	if (d)
		W_DeviceMount(d, False, deviceMounted, data);
}

static void deviceMountReadOnly(WMWidget *w, void *data)
{
	W_Device *d = menuDevice(data);

	(void)w;
	if (d)
		W_DeviceMount(d, True, deviceMounted, data);
}

static void deviceUnmount(WMWidget *w, void *data)
{
	W_Device *d = menuDevice(data);

	(void)w;
	leaveDevice(d);
	if (d)
		W_DeviceUnmount(d, deviceGone, data);
}

static void deviceEject(WMWidget *w, void *data)
{
	W_Device *d = menuDevice(data);

	(void)w;
	leaveDevice(d);
	if (d && d->mountPoint)
		W_DeviceUnmount(d, deviceGone, data);	/* unmounted first; the eject is asked after it, in order */
	if (d)
		W_DeviceEject(d, deviceGone, data);
}

static void devicePowerOff(WMWidget *w, void *data)
{
	W_Device *d = menuDevice(data);

	(void)w;
	leaveDevice(d);
	if (d && d->mountPoint)
		W_DeviceUnmount(d, deviceGone, data);
	if (d)
		W_DevicePowerOff(d, deviceGone, data);
}

/* --- remote places: other computers' folders, mounted by the FUSE tools ------------------------ */

/* the servers remembered (the program's folder of data: "URI label" lines) */
static char *serversPath(void)
{
	return appDataPath("servers");
}

/* the Remote places: the servers remembered (mounted or not), the Network page */
static void addNetworkPlaces(WMFilePanel *panel)
{
	char *path = serversPath(), line[4096];
	FILE *f = fopen(path, "r");

	addPlace(panel, wstrdup(_("Remote")), NULL, NULL, False);
	while (f && fgets(line, sizeof(line), f)) {
		char *uri = line, *label;
		W_Remote *r;

		line[strcspn(line, "\r\n")] = 0;
		label = strchr(line, ' ');
		if (label)
			*label++ = 0;
		if ((r = W_RemoteParse(uri)) != NULL) {
			char *where = W_RemoteMountPoint(r);
			Bool mounted = W_RemoteMounted(where);

			addPlace(panel, wstrdup(label && *label ? label : r->host), mounted ? where : wstrdup(""), "folder-remote", False);
			if (!mounted)
				wfree(where);
			panel->places[panel->placeCount - 1].server = wstrdup(uri);
			panel->places[panel->placeCount - 1].freeShown = mounted;
			W_RemoteFree(r);
		}
	}
	if (f)
		fclose(f);
	wfree(path);
	{
		/* mounted and not remembered: there to be gone into, and disconnected */
		WMArray *mounts = W_RemoteMounts();
		WMArrayIterator iter;
		char *uri;
		int i;

		WM_ITERATE_ARRAY(mounts, uri, iter) {
			W_Remote *r;

			for (i = 0; i < panel->placeCount; i++)
				if (panel->places[i].server && strcmp(panel->places[i].server, uri) == 0)
					break;
			if (i < panel->placeCount || (r = W_RemoteParse(uri)) == NULL)
				continue;
			addPlace(panel, wstrdup(r->host), W_RemoteMountPoint(r), "folder-remote", False);
			panel->places[panel->placeCount - 1].server = wstrdup(uri);
			panel->places[panel->placeCount - 1].freeShown = True;
			W_RemoteFree(r);
		}
		WMFreeArray(mounts);
	}
	/* the Network page: the servers, connecting to one */
	addPlace(panel, wstrdup(_("Network")), wstrdup(""), "network-workgroup", False);
	panel->places[panel->placeCount - 1].connect = True;
}

/* a server remembered (add; label NULL: the name it had, "": none) or forgotten, the other lines kept as they are */
static void changeServer(const char *old, const char *uri, const char *label, Bool add);

static void rememberServer(const char *uri, const char *label, Bool add)
{
	changeServer(uri, uri, label, add);
}

/* the same, uri taking the place of old; uri is there once */
static void changeServer(const char *old, const char *uri, const char *label, Bool add)
{
	char *path = serversPath(), line[4096], *slash;
	FILE *f = fopen(path, "r");
	WMArray *lines = WMCreateArrayWithDestructor(8, wfree);
	WMArrayIterator iter;
	char *l;
	Bool there = False;

	while (f && fgets(line, sizeof(line), f)) {
		size_t n = strcspn(line, " \r\n");
		Bool was = strlen(old) == n && strncmp(line, old, n) == 0;

		line[strcspn(line, "\r\n")] = 0;
		if (!was && !(strlen(uri) == n && strncmp(line, uri, n) == 0)) {
			WMAddToArray(lines, wstrdup(line));
		} else if (add && !there && (was || strcmp(old, uri) == 0)) {
			/* in its place among them */
			WMAddToArray(lines, label ? wstrprintf("%s %s", uri, label) : wstrprintf("%s%s", uri, line + n));
			there = True;
		}
	}
	if (f)
		fclose(f);
	if (add && !there)
		WMAddToArray(lines, wstrprintf("%s %s", uri, label ? label : ""));
	if ((slash = strrchr(path, '/')) != NULL) {
		*slash = 0;
		wmkdirhier(path);
		*slash = '/';
	}
	if ((f = fopen(path, "w")) != NULL) {
		WM_ITERATE_ARRAY(lines, l, iter)
			fprintf(f, "%s\n", l);
		fclose(f);
	}
	WMFreeArray(lines);
	wfree(path);
	rebuildAllPlaces();
}

/* the servers connected to since the program began (remembered or not): their addresses */
static WMArray *connectedServers;
static WMArray *connectingServers;	/* the addresses being mounted now: each once, whatever is clicked meanwhile */

/* uri is being mounted now (by any window) */
static Bool serverConnecting(const char *uri)
{
	return connectingServers && WMFindInArray(connectingServers, sameText, (void *)uri) != WM_NOTFOUND;
}

/* the address on its server of a path under where it is mounted (NULL: none of them): new */
static char *serverLocationIn(const char *uri, const char *path)
{
	W_Remote *r = W_RemoteParse(uri);
	char *where, *out = NULL;
	size_t n;

	if (r == NULL)
		return NULL;
	where = W_RemoteMountPoint(r);
	n = strlen(where);
	if (strncmp(path, where, n) == 0 && (path[n] == 0 || path[n] == '/')) {
		char *on = wstrprintf("%s%s%s", r->path, strcmp(r->path, "/") == 0 || path[n] == 0 ? "" : "/",
				      path[n] ? path + n + 1 : "");

		out = W_RemoteToURIAt(r, on);	/* the user, domain and options of ssh kept */
		wfree(on);
	}
	wfree(where);
	W_RemoteFree(r);
	return out;
}

/* where a path is, as written: on a server connected to, its address there; else the path itself. New */
static char *locationOf(const char *path)
{
	char *file = serversPath(), line[4096], *out = NULL;
	FILE *f;
	WMArrayIterator iter;
	char *uri;

	{
		WMArray *mounts = W_RemoteMounts();

		WM_ITERATE_ARRAY(mounts, uri, iter)
			if ((out = serverLocationIn(uri, path)) != NULL)
				break;
		WMFreeArray(mounts);
	}
	if (out == NULL && connectedServers)
		WM_ITERATE_ARRAY(connectedServers, uri, iter)
			if ((out = serverLocationIn(uri, path)) != NULL)
				break;
	if (out == NULL && (f = fopen(file, "r")) != NULL) {
		while (out == NULL && fgets(line, sizeof(line), f)) {
			line[strcspn(line, " \r\n")] = 0;
			out = serverLocationIn(line, path);
		}
		fclose(f);
	}
	wfree(file);
	return out ? out : wstrdup(path);
}

/* the server a path is on, the path there: new, NULL when it is on none */
static W_Remote *serverAt(const char *path)
{
	char *where = locationOf(path);
	W_Remote *r = strcmp(where, path) != 0 ? W_RemoteParse(where) : NULL;

	wfree(where);
	return r;
}

/* the terminal of the person's defaults, connected to the server by ssh, in its folder */
static void openServerTerminal(WMFilePanel *panel, W_Remote *r)
{
	char **argv = W_RemoteTerminalCommand(r);
	int i;

	if (argv == NULL)
		errorAlert(panel, _("Can not open a terminal in %s: %s"), r->host, _("ssh is not installed"));
	else if (WMLaunchCommand(argv, wgethomedir(), True) < 0)
		errorAlert(panel, _("Can not open a terminal in %s: %s"), r->host, _("The terminal could not be started"));
	for (i = 0; argv && argv[i]; i++)
		wfree(argv[i]);
	wfree(argv);
}

/* a terminal on the server of the place whose menu is up */
static void placeTerminal(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	W_Remote *r;

	(void)w;
	if (panel->placesMenuFor < 0 || panel->placesMenuFor >= panel->placeCount ||
	    panel->places[panel->placesMenuFor].server == NULL)
		return;
	if ((r = W_RemoteParse(panel->places[panel->placesMenuFor].server)) != NULL)
		openServerTerminal(panel, r);
	W_RemoteFree(r);
}

/*
 * Copy Location: where what is chosen is (the folder viewed when nothing
 * is), as text on the clipboard, a line each: a path, or the address on
 * its server of what is on one (sftp://host/folder/file)
 */
static void copyLocation(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	char *text = NULL, *path;
	WMArrayIterator iter;

	if (WMGetArrayItemCount(paths) == 0 && !panel->virtualPaths)
		WMAddToArray(paths, viewDirectory(panel));
	WM_ITERATE_ARRAY(paths, path, iter) {
		char *where = locationOf(path), *more = wstrprintf("%s%s%s", text ? text : "", text ? "\n" : "", where);

		wfree(where);
		wfree(text);
		text = more;
	}
	WMFreeArray(paths);
	if (text == NULL)
		return;
	/* text now: the files copied before no longer to be pasted */
	if (clipPaths)
		WMFreeArray(clipPaths);
	clipPaths = NULL;
	WMSetSelectionText(WMWidgetView(panel->win), WMSelectionClipboard, text);
	wfree(text);
}

typedef struct {
	WMFilePanel *panel;
	char *uri, *label, *mountPoint;
	Bool remember;
	char *keep;	/* the password, to be kept in the keyring once it worked (NULL: not to be) */
} Connecting;

static void netProblem(WMFilePanel *panel, const char *fmt, const char *uri, const char *why);
static void netSay(WMFilePanel *panel, const char *text);

typedef struct {
	WMFilePanel *panel;
	char *uri;
} Keeping;

/* the password kept in the keyring, or why it could not be (told: it is not, as the person asked) */
static void passwordKept(const char *secret, const char *why, void *data)
{
	Keeping *k = data;
	WMFilePanel *panel = livePanel(k->panel);

	(void)secret;
	if (why && panel)
		errorAlert(panel, _("The password of %s was not kept: %s"), k->uri, why);
	wfree(k->uri);
	wfree(k);
}

static void connected(W_FileJob *job, void *data)
{
	Connecting *c = data;
	WMFilePanel *panel = livePanel(c->panel);
	int at = connectingServers ? WMFindInArray(connectingServers, sameText, c->uri) : WM_NOTFOUND;

	if (at != WM_NOTFOUND)
		WMDeleteFromArray(connectingServers, at);

	if (panel && panel->netConnect) {
		WMSetButtonEnabled(panel->netConnect, True);
		if (panel->networkShown && W_FileJobCancelled(job))
			netSay(panel, _("Cancelled"));
	}
	if (W_RemoteMounted(c->mountPoint)) {
		if (connectedServers == NULL)
			connectedServers = WMCreateArrayWithDestructor(4, wfree);
		if (WMFindInArray(connectedServers, sameText, c->uri) == WM_NOTFOUND)
			WMAddToArray(connectedServers, wstrdup(c->uri));
		W_RemoteNoteMount(c->mountPoint, c->uri);
		wantSpace(c->mountPoint);
		wantServerTrashes();
		if (quietServers)
			while ((at = WMFindInArray(quietServers, sameText, c->mountPoint)) != WM_NOTFOUND)
				WMDeleteFromArray(quietServers, at);
		if (c->remember)
			rememberServer(c->uri, c->label, True);
		else
			rebuildAllPlaces();
		if (c->keep) {	/* it worked: kept for the next time */
			Keeping *k = wmalloc(sizeof(Keeping));

			k->panel = c->panel;
			k->uri = wstrdup(c->uri);
			W_SecretStore(c->uri, c->label ? c->label : c->uri, c->keep, passwordKept, k);
		}
		if (panel)
			goTo(panel, c->mountPoint, NULL);
	} else if (panel && !W_FileJobCancelled(job)) {
		netProblem(panel, _("Can not connect to %s: %s"), c->uri,
			   W_FileJobFirstError(job) ? W_FileJobFirstError(job) : _("It could not be mounted"));
		rmdir(c->mountPoint);	/* the empty folder made for it */
	}
	if (c->keep) {
		memset(c->keep, 0, strlen(c->keep));
		wfree(c->keep);
	}
	wfree(c->uri);
	wfree(c->label);
	wfree(c->mountPoint);
	wfree(c);
}

/*
 * The address mounted (its password given to the tool, never written;
 * keep: kept in the keyring of the session once it worked), then gone into
 */
static void connectTo(WMFilePanel *panel, const char *uri, const char *label, const char *password, Bool remember,
		      Bool keep)
{
	W_Remote *r = W_RemoteParse(uri);
	char *where, *env = NULL, *input = NULL, **argv;
	Connecting *c;
	int i;

	if (r == NULL) {
		netProblem(panel, _("Can not connect to %s: %s"), uri,
			   _("Give an address as sftp://user@host/folder, smb://host/share or davs://host/folder"));
		return;
	}
	where = W_RemoteMountPoint(r);
	W_RemoteClean(where);	/* a mount that died there would be in the way */
	if (W_RemoteMounted(where)) {
		char *known = locationOf(where);

		if (strcmp(known, where) == 0)
			W_RemoteNoteMount(where, uri);
		wfree(known);
		if (remember)
			rememberServer(uri, label, True);
		goTo(panel, where, NULL);
		wfree(where);
		W_RemoteFree(r);
		return;
	}
	if (serverConnecting(uri)) {
		/* being mounted already: gone into once it is, no second mount */
		wfree(where);
		W_RemoteFree(r);
		return;
	}
	argv = W_RemoteMountCommand(r, where, password, &env, &input);
	W_RemoteFree(r);
	if (argv == NULL) {
		netProblem(panel, _("Can not connect to %s: %s"), uri, _("No program for it is installed (sshfs, rclone)"));
		wfree(where);
		return;
	}
	{
		/* its folder made (0700, the person's only) */
		char *p;

		for (p = where + 1; *p; p++)
			if (*p == '/') {
				*p = 0;
				mkdir(where, 0700);
				*p = '/';
			}
		mkdir(where, 0700);
	}
	if (connectingServers == NULL)
		connectingServers = WMCreateArrayWithDestructor(4, wfree);
	WMAddToArray(connectingServers, wstrdup(uri));
	c = wmalloc(sizeof(Connecting));
	c->panel = panel;
	c->uri = wstrdup(uri);
	c->label = label ? wstrdup(label) : NULL;
	c->mountPoint = where;
	c->remember = remember;
	c->keep = keep && password && *password ? wstrdup(password) : NULL;
	W_FileJobCommandWith(WMWidgetScreen(panel->win), argv, NULL, env, input, _("Connect"), connected, c);
	for (i = 0; argv[i]; i++)
		wfree(argv[i]);
	wfree(argv);
	if (env) {
		memset(env, 0, strlen(env));
		wfree(env);
	}
	if (input) {
		memset(input, 0, strlen(input));
		wfree(input);
	}
}

typedef struct {
	WMFilePanel *panel;
	WMScreen *scr;
	char *path;
	Bool gone;	/* its server can not be reached */
} Disconnecting;

static void serverDisconnected(W_FileJob *job, void *data)
{
	Disconnecting *d = data;
	WMFilePanel *panel = livePanel(d->panel);

	if (!W_RemoteMounted(d->path)) {
		W_RemoteNoteMount(d->path, NULL);
		rmdir(d->path);
	} else if (panel && !W_FileJobCancelled(job)) {
		char *where = locationOf(d->path);

		errorAlert(panel, _("Can not disconnect %s: %s"), where, W_FileJobFirstError(job) ? W_FileJobFirstError(job) :
			   _("It is in use"));
		wfree(where);
	}
	rebuildAllPlaces();
	wfree(d->path);
	wfree(d);
}

static void disconnectNow(void *data)
{
	Disconnecting *d = data;
	char **argv = W_RemoteUnmountCommand(d->path, d->gone);
	WMFilePanel *panel = livePanel(d->panel);
	int i;

	if (argv == NULL) {
		if (panel)
			errorAlert(panel, _("Can not disconnect %s: %s"), d->path, _("fusermount is not installed"));
		wfree(d->path);
		wfree(d);
		return;
	}
	W_FileJobCommand(d->scr, argv, NULL, _("Disconnect"), serverDisconnected, d);
	for (i = 0; argv[i]; i++)
		wfree(argv[i]);
	wfree(argv);
}

static void disconnectServer(WMFilePanel *panel, const char *mount, Bool gone)
{
	Disconnecting *d;
	int i;

	char *path = wstrdup(mount);	/* the places, and the list, may be made again meanwhile */

	/* the windows in it out of it first */
	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);
		char *dir = viewDirectory(p);
		size_t n = strlen(path);

		if (strncmp(dir, path, n) == 0 && (dir[n] == 0 || dir[n] == '/'))
			WMSetFilePanelDirectory(p, wgethomedir());
		wfree(dir);
	}
	d = wmalloc(sizeof(Disconnecting));
	d->panel = panel;
	d->path = wstrdup(path);
	d->gone = gone;
	d->scr = WMWidgetScreen(panel->win);
	/* what was being read of it in the background: ended first, the mount is in use meanwhile */
	dropSpace(d->path);
	W_RemoteWhenQuiet(disconnectNow, d);
	wfree(path);
}

/* what the server mounted there is called in the places (*uri: its address, as remembered, in place of the one given): new, NULL */
static char *placeOfMount(WMFilePanel *panel, const char *mount, char **uri)
{
	int i;

	for (i = 0; i < panel->placeCount; i++)
		if (panel->places[i].server && panel->places[i].path && strcmp(panel->places[i].path, mount) == 0) {
			wfree(*uri);
			*uri = wstrdup(panel->places[i].server);
			return wstrdup(panel->places[i].label);
		}
	return NULL;
}

static void serverDisconnect(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	if (panel->placesMenuFor >= 0 && panel->placesMenuFor < panel->placeCount &&
	    panel->places[panel->placesMenuFor].path && *panel->places[panel->placesMenuFor].path)
		disconnectServer(panel, panel->places[panel->placesMenuFor].path, False);
}

/* the server called as the person says (remembered, when it was not); nothing typed: by its own name */
static void renameServer(WMFilePanel *panel, const char *uri, const char *label)
{
	char *name = WMRunInputPanel(WMWidgetScreen(panel->win), panel->win, _("Rename"), _("New name:"), label, _("OK"),
				     _("Cancel")), *start, *end;

	if (name == NULL)
		return;
	for (start = name; isspace((unsigned char)*start); start++)
		;
	for (end = start + strlen(start); end > start && isspace((unsigned char)end[-1]); end--)
		;
	*end = 0;
	rememberServer(uri, start, True);
	wfree(name);
}

static void serverRename(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	char *uri, *label;

	(void)w;
	if (panel->placesMenuFor < 0 || panel->placesMenuFor >= panel->placeCount ||
	    panel->places[panel->placesMenuFor].server == NULL)
		return;
	/* the places may be made again while it is asked */
	uri = wstrdup(panel->places[panel->placesMenuFor].server);
	label = wstrdup(panel->places[panel->placesMenuFor].label);
	renameServer(panel, uri, label);
	wfree(uri);
	wfree(label);
}

static void serverForget(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	if (panel->placesMenuFor >= 0 && panel->placesMenuFor < panel->placeCount && panel->places[panel->placesMenuFor].server) {
		char *uri = wstrdup(panel->places[panel->placesMenuFor].server);

		W_SecretForget(uri, NULL, NULL);	/* its password with it, when one was kept */
		rememberServer(uri, NULL, False);
		wfree(uri);
	}
}

/* --- the Network page: the servers, the address of one to connect to ------------------- */

struct NetServer {
	char *label, *uri;
	Bool remembered;	/* in the servers file (a place) */
	char *mountPoint;	/* where it is mounted, NULL when it is not */
};

static void freeNetServer(void *data)
{
	struct NetServer *s = data;

	wfree(s->label);
	wfree(s->uri);
	wfree(s->mountPoint);
	wfree(s);
}

/* the kinds of server, in the pop-up in this order */
static const struct {
	const char *scheme, *title, *example;	/* example: what the server's field shows empty */
} netKinds[] = {
	{ "sftp", N_("SSH"), N_("Name or address") },
	{ "smb", N_("Windows (SMB)"), N_("Name or address") },
	{ "dav", N_("WebDAV"), N_("Name or address") },
	{ "davs", N_("WebDAV (HTTPS)"), N_("Name or address") },
	{ "ftp", N_("FTP"), N_("Name or address") },
	{ "ftps", N_("FTP (TLS)"), N_("Name or address") },
};
#define NET_KINDS ((int)(sizeof(netKinds) / sizeof(netKinds[0])))
#define NET_ICON 32
#define NET_SEARCH_MS 4000	/* the network asked: "Searching" this long, the servers coming as they answer */

static int netKindOf(const char *scheme)
{
	int i;

	for (i = 0; i < NET_KINDS; i++)
		if (strcmp(netKinds[i].scheme, scheme) == 0)
			return i;
	return 0;
}

/* what is said under the servers: one line (the lines of a tool's message joined) */
static void netTell(WMFilePanel *panel, const char *text, Bool wrong)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	char *line = wstrdup(text), *p;
	WMColor *face = scr->base;
	/* red that reads on the face: darker on a light one, lighter on a dark one */
	Bool dark = (face->red * 3u + face->green * 6u + face->blue) / 10u < 0x8000u;
	WMColor *red;

	for (p = line; *p; p++)
		if (*p == '\n' || *p == '\r' || *p == '\t')
			*p = ' ';
	red = wrong ? WMCreateRGBColor(scr, dark ? 0xff00 : 0xb000, dark ? 0x8000 : 0, dark ? 0x8000 : 0, True) : NULL;
	WMSetLabelTextColor(panel->netStatus, red ? red : scr->text);
	if (red)
		WMReleaseColor(red);
	WMSetLabelText(panel->netStatus, line);
	/* a line or as many as it needs at the page's width; nothing to say, still its line (the page does not jump) */
	WMSetLayoutSize(panel->netStatus, WMLayoutNatural,
			*line ? WMLayoutNatural : (int)WMFontHeight(panelFont(scr)) + 2 * WMTightSpacing);
	wfree(line);
}

static void netSay(WMFilePanel *panel, const char *text)
{
	netTell(panel, text, False);
}

/* what went wrong connecting: on the Network page when it is shown, else asked to be read */
static void netProblem(WMFilePanel *panel, const char *fmt, const char *uri, const char *why)
{
	if (panel->networkShown && panel->netStatus) {
		char *msg = wstrprintf(fmt, uri, why);

		netTell(panel, msg, True);
		wfree(msg);
		WMSetButtonEnabled(panel->netConnect, True);
	} else {
		errorAlert(panel, fmt, uri, why);
	}
}

/*
 * What the line says, read as a whole address (sftp://, smb://, https://...),
 * a share (\\host\share) or a command pasted (ssh, sftp, scp, sshfs, ftp,
 * lftp, smbclient, mount, cadaver), options alone being ssh's for SSH:
 * NULL when it is none, a server's host[:port][/folder] then; the password
 * it gives in *password (new, NULL: none; password may be NULL)
 */
static W_Remote *netLineServer(WMFilePanel *panel, const char *line, char **password)
{
	int kind = WMGetPopUpButtonSelectedItem(panel->netType);
	Bool ssh = kind >= 0 && kind < NET_KINDS && strcmp(netKinds[kind].scheme, "sftp") == 0;

	return W_RemoteParseCommand(line, ssh ? "ssh" : NULL, password);
}

/*
 * The address of the line (new, NULL when no server is given): the kind
 * of the pop-up and what is typed, host[:port][/folder] or user@host...,
 * a whole address (smb://...) or a command of ssh taken as it is; the user, the computers
 * reached through (SSH) and the folder of the settings when the line has
 * none
 */
static char *netAddress(WMFilePanel *panel)
{
	char *text = WMGetTextFieldText(panel->netHost), *start = text, *full, *uri, *user, *folder;
	int kind = WMGetPopUpButtonSelectedItem(panel->netType);
	W_Remote *r;

	while (*start == ' ')
		start++;
	while (*start && isspace((unsigned char)start[strlen(start) - 1]))
		start[strlen(start) - 1] = 0;
	if (*start == 0) {
		wfree(text);
		return NULL;
	}
	if (kind < 0 || kind >= NET_KINDS)
		kind = 0;
	if ((r = netLineServer(panel, start, NULL)) == NULL) {
		if (strpbrk(start, " \t\r\n")) {
			/* words that are no command known: no server's name */
			wfree(text);
			return NULL;
		}
		full = strstr(start, "://") ? wstrdup(start) : wstrprintf("%s://%s", netKinds[kind].scheme, start);
		r = W_RemoteParse(full);
		wfree(full);
	}
	wfree(text);
	if (r == NULL)
		return NULL;
	user = WMGetTextFieldText(panel->netUser);
	folder = WMGetTextFieldText(panel->netFolder);
	if (r->user == NULL && *user) {
		/* SMB: DOMAIN\user, as Windows writes it */
		char *sep = strcmp(r->scheme, "smb") == 0 ? strchr(user, '\\') : NULL;

		if (sep && sep > user && sep[1]) {
			if (r->domain == NULL)
				r->domain = wstrndup(user, (size_t)(sep - user));
			r->user = wstrdup(sep + 1);
		} else {
			r->user = wstrdup(user);
		}
	}
	if (r->options == NULL && strcmp(r->scheme, "sftp") == 0) {
		/* the options typed, read as ssh reads them */
		char *typed = WMGetTextFieldText(panel->netOptions), *line = wstrprintf("ssh %s %s", typed, r->host);
		W_Remote *o = *typed ? W_RemoteParseCommand(line, NULL, NULL) : NULL;

		if (o) {
			r->options = o->options;
			o->options = NULL;
			W_RemoteFree(o);
		}
		wfree(line);
		wfree(typed);
	}
	if (r->jump == NULL && strcmp(r->scheme, "sftp") == 0) {
		char *jump = WMGetTextFieldText(panel->netJump), *j = jump;

		while (*j == ' ')
			j++;
		j[strcspn(j, " \t\r\n")] = 0;
		if (*j)
			r->jump = wstrdup(j);
		wfree(jump);
	}
	if (r->port == 0) {
		char *port = WMGetTextFieldText(panel->netPort);

		r->port = atoi(port);
		wfree(port);
	}
	if (strcmp(r->path, "/") == 0 && *folder) {
		wfree(r->path);
		r->path = folder[0] == '/' ? wstrdup(folder) : wstrprintf("/%s", folder);
	}
	uri = W_RemoteToURI(r);
	W_RemoteFree(r);
	wfree(user);
	wfree(folder);
	return uri;
}

/* the settings (user, password, name, folder, remembered) shown under the line or not */
static void netShowSettings(WMFilePanel *panel, Bool shown)
{
	if (shown)
		WMMapWidget(panel->netSettings);
	else
		WMUnmapWidget(panel->netSettings);
	WMSetButtonSelected(panel->netSettingsButton, shown);
}

/* r as it is said: user@server, the gateways. New */
static char *netName(W_Remote *r)
{
	char *who = r->user ? wstrprintf("%s@%s", r->user, r->host) : wstrdup(r->host), *all;

	if (r->jump == NULL)
		return who;
	all = wstrprintf(_("%s, through %s"), who, r->jump);
	wfree(who);
	return all;
}

/* what is missing or wrong in the fields, and where: new, NULL when they are enough to connect */
static char *netMissing(WMFilePanel *panel, WMTextField **where)
{
	char *host = WMGetTextFieldText(panel->netHost), *port = WMGetTextFieldText(panel->netPort), *uri, *why = NULL, *end;
	W_Remote *r;
	long n = strtol(port, &end, 10);

	*where = panel->netHost;
	if (host[strspn(host, " \t")] == 0) {
		why = wstrdup(_("Server is missing: type its name or address, or choose one in the list"));
	} else if ((uri = netAddress(panel)) == NULL) {
		why = wstrdup(_("Server is not understood: type only its name or address, and the rest in the other fields"));
	} else {
		if (*port && (*end || n < 1 || n > 65535)) {
			why = wstrdup(_("Port is wrong: a number from 1 to 65535, or empty for the usual one"));
			*where = panel->netPort;
		} else if ((r = W_RemoteParse(uri)) != NULL) {
			if (strcmp(r->scheme, "smb") == 0 && r->path[strspn(r->path, "/")] == 0) {
				why = wstrdup(_("Share is missing: type the name of the folder the server shares"));
				*where = panel->netFolder;
			}
			W_RemoteFree(r);
		}
		wfree(uri);
	}
	wfree(host);
	wfree(port);
	return why;
}

/* the field to be filled in or corrected: shown when the gear hides it, then typed in */
static void netGoTo(WMFilePanel *panel, WMTextField *field)
{
	if (field != panel->netHost && field != panel->netPort && !WMWidgetIsMapped(panel->netSettings))
		netShowSettings(panel, True);
	WMSetFocusToWidget(field);
}

static void netHint(WMFilePanel *panel)
{
	WMTextField *where;
	char *text = netMissing(panel, &where), *uri, *name;
	W_Remote *r;

	if (text == NULL && (uri = netAddress(panel)) != NULL) {
		if ((r = W_RemoteParse(uri)) != NULL) {
			name = netName(r);
			text = wstrprintf(panel->netEditing ? _("Editing %s: Save keeps the changes, Esc leaves them") :
					  _("Ready to connect to %s"), name);
			wfree(name);
			W_RemoteFree(r);
		}
		wfree(uri);
	}
	netSay(panel, text ? text : "");
	wfree(text);
}

static void netShowKind(WMFilePanel *panel);

#define NET_EYE_SIZE 16	/* the eye at the end of the password */

static void netEyeClicked(WMWidget *w, void *data);

/*
 * The eye at the end of the password: open, a click shows what is typed;
 * struck through, a click hides it again. A symbolic icon: drawn in the
 * ink of the field's text, so it reads on a light theme as on a dark one,
 * and sharp at any zoom.
 */
static void netShowEye(WMFilePanel *panel)
{
	WMPixmap *eye = WMCreateSymbolicIconPixmap(WMWidgetScreen(panel->win),
						   panel->netRevealed ? "view-conceal-symbolic" : "view-reveal-symbolic",
						   NET_EYE_SIZE);

	WMSetTextFieldIcon(panel->netPassword, WTFIconEnd, eye, eye ? netEyeClicked : NULL, panel);
	if (eye)
		WMReleasePixmap(eye);
	WMSetTextFieldSecure(panel->netPassword, !panel->netRevealed);
	WMSetBalloonTextForView(panel->netRevealed ? _("Hide the password") : _("Show the password"),
				WMWidgetView(panel->netPassword));
}

static void netEyeClicked(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	panel->netRevealed = !panel->netRevealed;
	netShowEye(panel);
	WMSetFocusToWidget(panel->netPassword);
}

/* the password field emptied, and hidden again (the next one typed is not shown) */
static void netClearPassword(WMFilePanel *panel)
{
	WMSetTextFieldText(panel->netPassword, "");
	if (panel->netRevealed) {
		panel->netRevealed = False;
		netShowEye(panel);
	}
}

/* the server's field: user@host as ssh takes it (a user that could not be read back from it: the host alone) */
static void netShowServer(WMFilePanel *panel, const char *host, const char *user)
{
	char *text = user && *user && strpbrk(user, "@:/;%[ \t") == NULL ? wstrprintf("%s@%s", user, host) : wstrdup(host);
	Bool filling = panel->netFilling;

	panel->netFilling = True;
	WMSetTextFieldText(panel->netHost, text);
	WMSelectTextFieldRange(panel->netHost, wmkrange(0, 0));	/* too long for the field: its beginning, the user */
	panel->netHostLength = (int)strlen(text);
	panel->netFilling = filling;
	WMSetBalloonTextForView(*text ? text : _("The name or address of the server. A whole address or a command pasted here "
						  "(ssh, sftp, smbclient...) fills in the fields"), WMWidgetView(panel->netHost));
	wfree(text);
}

/* SSH: the user typed in its field, before the server in the server's, as they are said together */
static void netJoinUser(WMFilePanel *panel)
{
	int kind = WMGetPopUpButtonSelectedItem(panel->netType);
	char *text = WMGetTextFieldText(panel->netHost), *at = strrchr(text, '@'), *host = at ? at + 1 : text;
	char *user = WMGetTextFieldText(panel->netUser);

	/* a server alone there, not a command nor an address not yet put in the fields */
	if (kind >= 0 && kind < NET_KINDS && strcmp(netKinds[kind].scheme, "sftp") == 0 && *host &&
	    strpbrk(text, "/ \t;") == NULL)
		netShowServer(panel, host, user);
	wfree(text);
	wfree(user);
}

/* the line set from an address (a server chosen, one pasted whole): the kind, what follows it, the user */
static void netFill(WMFilePanel *panel, const char *uri, const char *label)
{
	W_Remote *r = W_RemoteParse(uri);
	char port[16] = "", *host;

	if (r == NULL)
		return;
	panel->netFilling = True;
	WMSetPopUpButtonSelectedItem(panel->netType, netKindOf(r->scheme));
	netShowKind(panel);
	host = strchr(r->host, ':') ? wstrprintf("[%s]", r->host) : wstrdup(r->host);
	netShowServer(panel, host, strcmp(r->scheme, "sftp") == 0 ? r->user : NULL);
	wfree(host);
	if (r->port > 0)
		snprintf(port, sizeof(port), "%d", r->port);
	WMSetTextFieldText(panel->netPort, port);
	{
		char *user = r->domain && r->user ? wstrprintf("%s\\%s", r->domain, r->user) : wstrdup(r->user ? r->user : "");

		WMSetTextFieldText(panel->netUser, user);
		wfree(user);
	}
	WMSetTextFieldText(panel->netJump, r->jump ? r->jump : "");
	{
		/* the options of ssh as typed after it: -i file, -o Name=value, in '...' when they have blanks */
		char *text = wstrdup(""), *more;
		int i;

		for (i = 0; r->options && r->options[i]; i++) {
			const char *o = r->options[i];
			Bool identity = strncasecmp(o, "IdentityFile=", 13) == 0;
			const char *shown = identity ? o + 13 : o;
			Bool quoted = strpbrk(shown, " \t'\"") != NULL;

			more = wstrprintf("%s%s%s %s%s%s", text, *text ? " " : "", identity ? "-i" : "-o", quoted ? "'" : "",
					  shown, quoted ? "'" : "");
			wfree(text);
			text = more;
		}
		WMSetTextFieldText(panel->netOptions, text);
		wfree(text);
	}
	/* the folder there; SMB: the share and what is in it */
	WMSetTextFieldText(panel->netFolder, strcmp(r->path, "/") == 0 ? "" : strcmp(r->scheme, "smb") == 0 ? r->path + 1 : r->path);
	WMSetTextFieldText(panel->netName, label ? label : "");
	panel->netNamed = label != NULL;
	netClearPassword(panel);
	panel->netFilling = False;
	W_RemoteFree(r);
	netHint(panel);
}

static void netFieldChanged(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;

	(void)notif;
	if (panel->netFilling)
		return;
	W_RemoteProbeCancel(panel->netProbe);	/* another address: the answer of the last one no longer wanted */
	panel->netProbe = NULL;
	panel->netSerial++;
	WMSetButtonEnabled(panel->netConnect, True);
	netHint(panel);
}

/* the user changed: in the server's field too */
static void netUserChanged(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;

	if (!panel->netFilling)
		netJoinUser(panel);
	netFieldChanged(panel, notif);
}

/*
 * A whole address or a command typed or pasted in the server's field, its
 * parts put in their fields, only the server left there. A command says
 * everything (what it does not name is emptied); user@host:port/folder
 * keeps what was typed for the rest. False: nothing but a server's name.
 */
static Bool netSplit(WMFilePanel *panel)
{
	char *text = WMGetTextFieldText(panel->netHost), *start = text, *password = NULL;
	Bool whole = True;
	W_Remote *r;

	while (isspace((unsigned char)*start))
		start++;
	while (*start && isspace((unsigned char)start[strlen(start) - 1]))
		start[strlen(start) - 1] = 0;
	r = *start ? netLineServer(panel, start, &password) : NULL;
	if (r == NULL && strpbrk(start, "@/:") && strpbrk(start, " \t") == NULL &&
	    (*start == '[' || strchr(start, ':') == strrchr(start, ':'))) {	/* not an IPv6 address alone */
		int kind = WMGetPopUpButtonSelectedItem(panel->netType);
		char *full = wstrprintf("%s://%s", netKinds[WMAX(0, kind)].scheme, start);

		r = W_RemoteParse(full);
		whole = False;
		wfree(full);
		if (r && r->port == 0 && strcmp(r->path, "/") == 0 && r->jump == NULL && r->options == NULL && r->domain == NULL) {
			/* user@server, the user in its field already: as it is to be */
			char *user = WMGetTextFieldText(panel->netUser);

			if (strcmp(r->user ? r->user : "", user) == 0 && strcmp(r->scheme, "sftp") == 0) {
				W_RemoteFree(r);
				r = NULL;
			}
			wfree(user);
		}
	}
	wfree(text);
	if (r) {
		WMTextField *fields[] = { panel->netUser, panel->netJump, panel->netOptions, panel->netPort, panel->netFolder,
					  panel->netPassword };
		char *old[6], *uri = W_RemoteToURI(r), *name = WMGetTextFieldText(panel->netName);
		int i;

		for (i = 0; i < 6; i++)
			old[i] = WMGetTextFieldText(fields[i]);
		/* another server: the name of the one shown before is not its own */
		netFill(panel, uri, *name && !(whole && panel->netNamed) ? name : NULL);
		panel->netFilling = True;
		for (i = 0; i < 6; i++) {
			char *now = WMGetTextFieldText(fields[i]);

			/* the folder typed before is kept: few commands name one */
			if (*now == 0 && *old[i] && (!whole || fields[i] == panel->netFolder))
				WMSetTextFieldText(fields[i], old[i]);
			wfree(now);
		}
		if (password)	/* the one the command gave, never kept in the line */
			WMSetTextFieldText(panel->netPassword, password);
		panel->netFilling = False;
		memset(old[5], 0, strlen(old[5]));
		for (i = 0; i < 6; i++)
			wfree(old[i]);
		if (r->user || r->jump || r->options || r->domain || password || strcmp(r->path, "/") != 0)
			netShowSettings(panel, True);
		netFieldChanged(panel, NULL);
		wfree(uri);
		wfree(name);
		W_RemoteFree(r);
	}
	if (password) {
		memset(password, 0, strlen(password));
		wfree(password);
	}
	return r != NULL;
}

static void netSplitPasted(void *data)
{
	WMFilePanel *panel = data;

	panel->netSplitHandler = NULL;
	if (netSplit(panel)) {
		WMTextField *where;
		char *missing = netMissing(panel, &where);

		/* what is missing is said as it is */
		if (missing == NULL)
			netSay(panel, _("The fields were filled in from what was pasted: check them, then Connect"));
		wfree(missing);
	}
}

/* the server's field changed: what is pasted there goes to the fields at once, what is typed when it is left */
static void netHostChanged(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;
	char *text = WMGetTextFieldText(panel->netHost);
	int n = (int)strlen(text);
	Bool pasted = n > panel->netHostLength + 4;	/* more than a letter (at most 4 bytes) */

	panel->netHostLength = n;
	netFieldChanged(panel, notif);
	if (pasted && !panel->netFilling && strpbrk(text, "@/: \\") && panel->netSplitHandler == NULL)
		panel->netSplitHandler = WMAddIdleHandler(netSplitPasted, panel);
	wfree(text);
}

static void netHostEnded(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;

	if (!panel->netFilling && !netSplit(panel))
		netJoinUser(panel);	/* the server alone typed: with the user there is */
	/* Return in the line: Connect */
	if ((int)(intptr_t)WMGetNotificationClientData(notif) == WMReturnTextMovement)
		WMPerformButtonClick(panel->netConnect);
}

/* Return in another field: Connect */
static void netFieldEnded(void *observer, WMNotification *notif)
{
	WMFilePanel *panel = observer;

	if ((int)(intptr_t)WMGetNotificationClientData(notif) == WMReturnTextMovement)
		WMPerformButtonClick(panel->netConnect);
}

/* the fields of the kind chosen, what each one takes */
static void netShowKind(WMFilePanel *panel)
{
	int kind = WMGetPopUpButtonSelectedItem(panel->netType);

	if (kind < 0 || kind >= NET_KINDS)
		kind = 0;
	{
		Bool ssh = strcmp(netKinds[kind].scheme, "sftp") == 0, smb = strcmp(netKinds[kind].scheme, "smb") == 0;
		WMWidget *only[] = { panel->netJumpRow, panel->netOptionsRow };
		char port[16];
		int i;

		WMSetTextFieldPlaceholder(panel->netHost, _(netKinds[kind].example));
		snprintf(port, sizeof(port), "%d", W_RemoteDefaultPort(netKinds[kind].scheme));
		WMSetTextFieldPlaceholder(panel->netPort, port);
		WMSetTextFieldPlaceholder(panel->netUser, ssh ? _("As root") :
					  smb ? _("Empty: guest") : _("If asked for"));
		WMSetTextFieldPlaceholder(panel->netPassword, ssh ? _("Empty: your SSH key") : _("If asked for"));
		WMSetLabelText(panel->netFolderTitle, smb ? _("Share:") : _("Folder:"));
		WMSetTextFieldPlaceholder(panel->netFolder, smb ? _("Required, as documents") : _("Empty: all of it"));
		/* other computers first, ssh's options: ssh's alone */
		for (i = 0; i < 2; i++) {
			if (ssh)
				WMMapWidget(only[i]);
			else
				WMUnmapWidget(only[i]);
		}
	}
	{
		/* as wide as this kind and its arrow: the server's name has the rest */
		WMScreen *scr = WMWidgetScreen(panel->win);

		WMSetWidgetPreferredSize(panel->netType, (unsigned)(WMWidthOfString(scr->normalFont, _(netKinds[kind].title), -1) +
								    2 * WMControlPadding + TOOL_BUTTON), 0);
	}
}

/*
 * Another kind chosen: the address typed for the last one (its server,
 * user and folder) is not one of this kind, the line is emptied and shows
 * this kind's example
 */
static void netTypeChosen(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	panel->netFilling = True;
	WMSetTextFieldText(panel->netHost, "");
	WMSetTextFieldText(panel->netPort, "");
	panel->netHostLength = 0;
	WMSetTextFieldText(panel->netUser, "");
	WMSetTextFieldText(panel->netJump, "");
	WMSetTextFieldText(panel->netOptions, "");
	WMSetTextFieldText(panel->netFolder, "");
	netClearPassword(panel);
	panel->netFilling = False;
	netShowKind(panel);
	netFieldChanged(panel, NULL);
}

static void netSettingsClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	netShowSettings(panel, WMGetButtonSelected((WMButton *)w) != 0);
	if (WMWidgetIsMapped(panel->netSettings))
		WMSetFocusToWidget(panel->netUser);
}

/* the server of the address, when it is among those listed */
static struct NetServer *netServerOf(WMFilePanel *panel, const char *uri)
{
	WMArrayIterator iter;
	struct NetServer *s;

	WM_ITERATE_ARRAY(panel->netServers, s, iter)
		if (strcmp(s->uri, uri) == 0)
			return s;
	return NULL;
}

/* mounted with the password given (NULL: none, an SSH key), kept in the keyring when asked */
static void netMount(WMFilePanel *panel, const char *uri, const char *password, Bool fromKeyring)
{
	char *name = WMGetTextFieldText(panel->netName), *msg;
	struct NetServer *known = netServerOf(panel, uri);
	W_Remote *r;

	r = W_RemoteParse(uri);
	msg = wstrprintf(_("Mounting the folder of %s\xe2\x80\xa6"), known ? known->label : r ? r->host : uri);
	W_RemoteFree(r);
	netSay(panel, msg);
	wfree(msg);
	WMSetButtonEnabled(panel->netConnect, False);	/* once at a time: again when it is over */
	connectTo(panel, uri, *name ? name : known ? known->label : NULL, password && *password ? password : NULL,
		  WMGetButtonSelected(panel->netRemember) != 0 || (known && known->remembered), !fromKeyring && WMGetButtonSelected(panel->netKeep) != 0);
	panel->netNamed = True;	/* the name typed is this one's now, not the next one's */
	wfree(name);	/* the password typed stays until the page is left: not typed again when it fails */
}

typedef struct {
	WMFilePanel *panel;
	char *uri, *password;
	Bool fromKeyring, lookedUp;	/* the password is the keyring's; the keyring was asked */
	unsigned serial;
} Checking;

static void netCheck(WMFilePanel *panel, const char *uri, const char *password, const char *trust, Bool fromKeyring,
		     Bool lookedUp);
static void netSecretFound(const char *secret, const char *why, void *data);

/* ssh reached the server (its folder mounted then), or said why not: told plainly, what is to be changed chosen */
static void netChecked(W_FileJob *job, void *data)
{
	Checking *c = data;
	WMFilePanel *panel = livePanel(c->panel);
	const char *said = W_FileJobFirstError(job);
	Bool cancelled = W_FileJobCancelled(job);
	W_Remote *r = W_RemoteParse(c->uri);
	char *why, *host, *print;
	int kind;

	if (panel == NULL || !panel->networkShown || panel->netSerial != c->serial) {
		/* another address since, or the page left */
	} else if (cancelled) {
		WMSetButtonEnabled(panel->netConnect, True);
		netSay(panel, _("Cancelled"));
	} else if (said == NULL) {
		netMount(panel, c->uri, c->password, c->fromKeyring);
	} else {
		WMSetButtonEnabled(panel->netConnect, True);
		why = W_RemoteExplain(r, said, &kind, &host, &print);
		if (kind == W_REMOTE_HOSTKEY) {
			char *msg = wstrprintf(_("This is the first connection to %s. Its identity is:\n\n%s\n\nConnect only if it is "
						 "the one you expect."), host, print);

			netSay(panel, why);
			if (WMRunAlertPanelWithIconName(WMWidgetScreen(panel->win), panel->win, "network-server-identity",
							_("Unknown server"), msg, _("Trust and Connect"), _("Cancel"),
							NULL) == WAPRDefault) {
				if (livePanel(panel) && panel->networkShown && panel->netSerial == c->serial)
					netCheck(panel, c->uri, c->password, print, c->fromKeyring, c->lookedUp);
			} else if (livePanel(panel) && panel->networkShown) {
				netTell(panel, _("Not connected: the identity of the server was not accepted"), True);
			}
			wfree(msg);
		} else if (kind == W_REMOTE_DENIED && c->password == NULL && !c->lookedUp) {
			/* no key accepted, no password typed: the one kept in the keyring, if any */
			netSay(panel, _("The server asks for a password: looking for it in the keyring\xe2\x80\xa6"));
			WMSetButtonEnabled(panel->netConnect, False);
			wfree(panel->netLookupURI);
			panel->netLookupURI = wstrdup(c->uri);
			W_SecretLookup(c->uri, netSecretFound, panel);
		} else {
			netTell(panel, why, True);
			netGoTo(panel, kind == W_REMOTE_DENIED ? panel->netPassword : kind == W_REMOTE_GATEWAY ? panel->netJump :
				panel->netHost);
		}
		wfree(why);
		wfree(host);
		wfree(print);
	}
	W_RemoteFree(r);
	if (c->password) {
		memset(c->password, 0, strlen(c->password));
		wfree(c->password);
	}
	wfree(c->uri);
	wfree(c);
}

/* SSH: whether ssh gets to the server and is let in, before its folder is mounted (trust: the identity accepted) */
static void netCheck(WMFilePanel *panel, const char *uri, const char *password, const char *trust, Bool fromKeyring,
		     Bool lookedUp)
{
	W_Remote *r = W_RemoteParse(uri);
	char **argv, *env, *name, *msg;
	Checking *c;
	int i;

	if (password && *password == 0)
		password = NULL;
	if (r == NULL || (argv = W_RemoteCheckCommand(r, password, trust, &env)) == NULL) {
		W_RemoteFree(r);
		netMount(panel, uri, password, fromKeyring);	/* no ssh: the tool's own */
		return;
	}
	name = netName(r);
	msg = wstrprintf(_("Connecting to %s\xe2\x80\xa6"), name);
	netSay(panel, msg);
	wfree(msg);
	wfree(name);
	W_RemoteFree(r);
	WMSetButtonEnabled(panel->netConnect, False);
	c = wmalloc(sizeof(Checking));
	c->panel = panel;
	c->uri = wstrdup(uri);
	c->password = password ? wstrdup(password) : NULL;
	c->fromKeyring = fromKeyring;
	c->lookedUp = lookedUp;
	c->serial = ++panel->netSerial;
	W_FileJobCommandWith(WMWidgetScreen(panel->win), argv, NULL, env ? env : "", NULL, _("Connect"), netChecked, c);
	for (i = 0; argv[i]; i++)
		wfree(argv[i]);
	wfree(argv);
	if (env) {
		memset(env, 0, strlen(env));
		wfree(env);
	}
}

/*
 * The keyring answered: its password used; none kept, the password asked
 * (SSH: no key was accepted), or connected to without one
 */
static void netSecretFound(const char *secret, const char *why, void *data)
{
	WMFilePanel *panel = data;
	char *uri = panel->netLookupURI;
	W_Remote *r;

	(void)why;	/* no keyring: as none kept */
	panel->netLookupURI = NULL;
	if (uri == NULL)
		return;
	WMSetButtonEnabled(panel->netConnect, True);
	r = W_RemoteParse(uri);
	if (secret) {
		WMSetButtonSelected(panel->netKeep, True);
		if (r && strcmp(r->scheme, "sftp") == 0)
			netCheck(panel, uri, secret, NULL, True, True);
		else
			netMount(panel, uri, secret, True);
	} else if (r && strcmp(r->scheme, "sftp") == 0) {
		netTell(panel, r->user ? _("The server did not accept an SSH key of yours: type the password, then Connect") :
			_("The server did not accept an SSH key of yours: type the user and the password, then Connect"), True);
		netGoTo(panel, r->user ? panel->netPassword : panel->netUser);
	} else {
		netMount(panel, uri, NULL, False);	/* without one: the server says whether it lets guests in */
	}
	W_RemoteFree(r);
	wfree(uri);
}

/*
 * The server answered (or not): with a password typed, connected to;
 * else the one kept in the keyring looked for first
 */
static void netProbed(Bool reached, const char *why, void *data)
{
	WMFilePanel *panel = data;
	char *uri = panel->netProbeURI, *msg, *password;

	panel->netProbe = NULL;
	panel->netProbeURI = NULL;
	WMSetButtonEnabled(panel->netConnect, True);
	if (!reached) {
		netProblem(panel, _("Can not reach %s: %s"), uri, why ? why : _("The server does not answer"));
		wfree(uri);
		return;
	}
	password = WMGetTextFieldText(panel->netPassword);
	if (*password) {
		netMount(panel, uri, password, False);
		wfree(uri);
	} else {
		/* none typed: the one kept in the keyring, if any */
		msg = wstrprintf(_("%s answered: looking for its password in the keyring\xe2\x80\xa6"), uri);
		netSay(panel, msg);
		wfree(msg);
		WMSetButtonEnabled(panel->netConnect, False);
		wfree(panel->netLookupURI);
		panel->netLookupURI = uri;
		W_SecretLookup(uri, netSecretFound, panel);
	}
	memset(password, 0, strlen(password));
	wfree(password);
}

static void netSave(WMFilePanel *panel);

/* Connect: gone into when connected already; else the server looked for, then the user and the password */
static void netConnect(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	char *uri, *msg, *missing, *password;
	WMTextField *where;
	struct NetServer *known;
	W_Remote *r;

	if (w)
		netSplit(panel);	/* a command or a whole address still in the server's field */
	uri = netAddress(panel);
	(void)w;
	if ((missing = netMissing(panel, &where)) != NULL || uri == NULL) {
		netTell(panel, missing ? missing : _("Server is missing: type its name or address, or choose one in the list"), True);
		netGoTo(panel, where);
		wfree(missing);
		wfree(uri);
		return;
	}
	if (panel->netEditing) {
		wfree(uri);
		netSave(panel);
		return;
	}
	known = netServerOf(panel, uri);
	if (known && known->mountPoint && W_RemoteMounted(known->mountPoint)) {
		char *where = wstrdup(known->mountPoint), *name = WMGetTextFieldText(panel->netName);

		if (*name && strcmp(name, known->label) != 0)
			rememberServer(uri, name, True);	/* called otherwise now; known is no more */
		wfree(name);
		goTo(panel, where, NULL);
		wfree(where);
		wfree(uri);
		return;
	}
	W_RemoteProbeCancel(panel->netProbe);
	wfree(panel->netProbeURI);
	panel->netProbe = NULL;
	panel->netProbeURI = NULL;
	r = W_RemoteParse(uri);
	if (strcmp(r->scheme, "sftp") == 0) {
		char *at = W_RemoteMountPoint(r);

		W_RemoteClean(at);
		password = WMGetTextFieldText(panel->netPassword);
		if (serverConnecting(uri)) {
			netSay(panel, _("This server is being connected already"));
		} else if (W_RemoteMounted(at)) {
			netMount(panel, uri, password, True);	/* gone into */
			WMSetButtonEnabled(panel->netConnect, True);
		} else {
			netCheck(panel, uri, password, NULL, False, False);
		}
		memset(password, 0, strlen(password));
		wfree(password);
		wfree(at);
		wfree(uri);
		W_RemoteFree(r);
		return;
	}
	msg = wstrprintf(_("Looking for %s\xe2\x80\xa6"), r->host);
	netSay(panel, msg);
	wfree(msg);
	WMSetButtonEnabled(panel->netConnect, False);
	panel->netProbeURI = uri;
	panel->netProbe = W_RemoteProbeStart(r, netProbed, panel);
	W_RemoteFree(r);
}

/* a server of the list chosen: its address in the line */
static void netEndEdit(WMFilePanel *panel);

static void netServerChosen(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	int row = WMGetListSelectedItemRow(panel->netList);
	struct NetServer *s;

	(void)w;
	if (row < 0 || row >= (int)WMGetArrayItemCount(panel->netServers))
		return;
	s = WMGetFromArray(panel->netServers, row);
	netEndEdit(panel);
	netFill(panel, s->uri, s->label);
	WMSetButtonSelected(panel->netRemember, !s->remembered);
}

/* the server chosen in the list; NULL: none */
static struct NetServer *netChosen(WMFilePanel *panel)
{
	int row = WMGetListSelectedItemRow(panel->netList);

	return row >= 0 && row < (int)WMGetArrayItemCount(panel->netServers) ? WMGetFromArray(panel->netServers, row) : NULL;
}

/* the server chosen in the list called otherwise */
static void netRename(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	struct NetServer *s = netChosen(panel);
	char *uri, *label;

	(void)w;
	if (s == NULL)
		return;
	uri = wstrdup(s->uri);
	label = wstrdup(s->label);
	renameServer(panel, uri, label);
	wfree(uri);
	wfree(label);
}

static void netDisconnect(WMWidget *w, void *data)
{
	struct NetServer *s = netChosen(data);

	(void)w;
	if (s && s->mountPoint)
		disconnectServer(data, s->mountPoint, False);
}

static void netOpenTerminal(WMWidget *w, void *data)
{
	struct NetServer *s = netChosen(data);
	W_Remote *r = s ? W_RemoteParse(s->uri) : NULL;

	(void)w;
	if (r)
		openServerTerminal(data, r);
	W_RemoteFree(r);
}

static void netForget(WMWidget *w, void *data)
{
	struct NetServer *s = netChosen(data);
	char *uri;

	(void)w;
	if (s == NULL)
		return;
	uri = wstrdup(s->uri);
	W_SecretForget(uri, NULL, NULL);	/* its password with it, when one was kept */
	rememberServer(uri, NULL, False);
	wfree(uri);
}

/* no server being edited: the button connects again */
static void netEndEdit(WMFilePanel *panel)
{
	if (panel->netEditing == NULL)
		return;
	wfree(panel->netEditing);
	panel->netEditing = NULL;
	WMSetButtonText(panel->netConnect, _("Connect"));
}

/* Escape: no longer edited, nothing changed; the fields as the server is, the gear closed */
static void netCancelEdit(WMFilePanel *panel)
{
	struct NetServer *s = netServerOf(panel, panel->netEditing);
	char *uri = wstrdup(panel->netEditing), *label = s ? wstrdup(s->label) : NULL;

	if (panel->netSplitHandler)	/* what was pasted is not wanted either */
		WMDeleteIdleHandler(panel->netSplitHandler);
	panel->netSplitHandler = NULL;
	netEndEdit(panel);
	netFill(panel, uri, label);
	netShowSettings(panel, False);
	netSay(panel, _("Not edited: nothing was changed"));
	WMSetFocusToWidget(panel->netList);
	wfree(uri);
	wfree(label);
}

/* a server in the fields, all of them shown, to be changed and saved: not connected to */
static void netEdit(WMFilePanel *panel, const char *uri, const char *label)
{
	char *own = wstrdup(uri), *name = wstrdup(label);

	netEndEdit(panel);
	panel->netSerial++;	/* what was being connected from the fields is not of them any more */
	W_RemoteProbeCancel(panel->netProbe);
	panel->netProbe = NULL;
	panel->netEditing = own;
	WMSetButtonText(panel->netConnect, _("Save"));
	WMSetButtonEnabled(panel->netConnect, True);
	netFill(panel, own, name);
	panel->netNamed = False;	/* the name stays with what is being edited, whatever is pasted */
	netShowSettings(panel, True);
	netHint(panel);
	WMSetFocusToWidget(panel->netHost);
	wfree(name);
}

static void netEditChosen(WMWidget *w, void *data)
{
	struct NetServer *s = netChosen(data);

	(void)w;
	if (s)
		netEdit(data, s->uri, s->label);
}

/* what was edited kept: in the place of what it was; its password, when one is typed, in the keyring when asked */
static void netSave(WMFilePanel *panel)
{
	char *uri = netAddress(panel), *name = WMGetTextFieldText(panel->netName), *password, *text;
	struct NetServer *s = netServerOf(panel, panel->netEditing);
	Bool moved = uri && strcmp(uri, panel->netEditing) != 0;
	Keeping *k;
	W_Remote *r = uri ? W_RemoteParse(uri) : NULL;

	if (r && moved && ((s && s->mountPoint && W_RemoteMounted(s->mountPoint)) || serverConnecting(panel->netEditing))) {
		netTell(panel, _("This server is connected: disconnect it to change more than its name"), True);
	} else if (r) {
		password = WMGetTextFieldText(panel->netPassword);
		if (*password && WMGetButtonSelected(panel->netKeep)) {
			k = wmalloc(sizeof(Keeping));
			k->panel = panel;
			k->uri = wstrdup(uri);
			W_SecretStore(uri, *name ? name : uri, password, passwordKept, k);
		}
		memset(password, 0, strlen(password));
		wfree(password);
		if (moved)
			W_SecretForget(panel->netEditing, NULL, NULL);	/* kept for an address that is no more */
		text = wstrprintf(_("%s was saved"), *name ? name : r->host);
		{
			char *old = panel->netEditing;

			panel->netEditing = NULL;
			WMSetButtonText(panel->netConnect, _("Connect"));
			changeServer(old, uri, name, True);
			wfree(old);
		}
		panel->netNamed = True;
		netClearPassword(panel);
		netShowSettings(panel, False);
		netSay(panel, text);
		wfree(text);
	}
	W_RemoteFree(r);
	wfree(uri);
	wfree(name);
}

static void netOpenChosen(WMWidget *w, void *data);

/* the right button on a server of the list: what is done with it */
static void netListPress(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	struct NetServer *s;
	W_Remote *r;
	WMMenuItem *item;
	int row;

	if (event->type != ButtonPress || event->button != Button3)
		return;
	row = WMGetListPosition(panel->netList) + event->y / (int)WMGetListItemHeight(panel->netList);
	if (event->y < 0 || row < 0 || row >= (int)WMGetArrayItemCount(panel->netServers))
		return;
	WMSelectListItem(panel->netList, row);
	netServerChosen(NULL, panel);
	s = netChosen(panel);
	if (panel->netMenu == NULL)
		panel->netMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
	WMRemoveAllMenuItems(panel->netMenu);
	item = WMAddMenuItem(panel->netMenu, s->mountPoint ? _("Open") : _("Connect"), netOpenChosen, panel);
	WMSetMenuItemIconName(panel->netMenu, item, s->mountPoint ? "document-open" : "network-server");
	if (s->mountPoint) {
		item = WMAddMenuItem(panel->netMenu, _("Disconnect"), netDisconnect, panel);
		WMSetMenuItemIconName(panel->netMenu, item, "media-eject");
	}
	r = W_RemoteParse(s->uri);
	if (r && strcmp(r->scheme, "sftp") == 0) {
		item = WMAddMenuItem(panel->netMenu, _("Open Terminal on the Server"), netOpenTerminal, panel);
		WMSetMenuItemIconName(panel->netMenu, item, "utilities-terminal");
	}
	W_RemoteFree(r);
	item = WMAddMenuItem(panel->netMenu, _("Edit..."), netEditChosen, panel);
	WMSetMenuItemIconName(panel->netMenu, item, "document-edit");
	item = WMAddMenuItem(panel->netMenu, _("Rename..."), netRename, panel);
	WMSetMenuItemIconName(panel->netMenu, item, "edit-rename");
	if (s->remembered) {
		item = WMAddMenuItem(panel->netMenu, _("Forget"), netForget, panel);
		WMSetMenuItemIconName(panel->netMenu, item, "list-remove");
	}
	WMPopUpMenuFromView(panel->netMenu, WMWidgetView(panel->netList), event->x_root, event->y_root);
}

/* a server double-clicked: gone into when it is connected, else connected to */
static void netServerOpened(WMWidget *w, void *data)
{
	netServerChosen(w, data);
	netConnect(NULL, data);
}

static void netOpenChosen(WMWidget *w, void *data)
{
	(void)w;
	netServerOpened(NULL, data);
}

/* the kind of a server's address, as the pop-up says it */
static const char *netKindTitle(const char *uri)
{
	W_Remote *r = W_RemoteParse(uri);
	int kind = r ? netKindOf(r->scheme) : 0;

	W_RemoteFree(r);
	return _(netKinds[kind].title);
}

/* a server: its icon, its name and under it its kind and address, at the right whether it is connected */
static void paintNetServer(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	WMFilePanel *panel = WMGetHangedData(list);
	WMScreen *scr = WMWidgetScreen(list);
	struct NetServer *s = panel && index < (int)WMGetArrayItemCount(panel->netServers) ?
		WMGetFromArray(panel->netServers, index) : NULL;
	Bool selected = (state & WLDSSelected) != 0;
	WMColor *main, *dim;
	WMFont *font = panelFont(scr), *bold;
	WMPixmap *icon;
	int x = r->pos.x, y = r->pos.y, h = (int)r->size.height, w = (int)r->size.width, tx, lineH, right;
	char *second;
	const char *state_;

	(void)text;
	WMPaintFillRect(p, WMGetWidgetBackgroundColor(list), x, y, (unsigned)w, (unsigned)h);
	if (s == NULL)
		return;
	if (selected)
		paintRoundRect(p, selectionTint(scr, WMGetWidgetBackgroundColor(list)), x + SEL_INSET_X, y + SEL_INSET_Y,
			       w - 2 * SEL_INSET_X, h - 2 * SEL_INSET_Y, SEL_RADIUS);
	main = WMRetainColor(scr->text);
	dim = WMRetainColor(scr->secondaryText ? scr->secondaryText : scr->disabledText);
	icon = namedIcon(scr, s->mountPoint ? "folder-remote" : "network-server", NET_ICON);
	if (icon) {
		WMSize is = WMGetPixmapSize(icon);

		W_PaintIconOverBack(scr, p, icon, NULL, WMGetWidgetBackgroundColor(list), 1.0f,
				    x + WMControlPadding + (NET_ICON - (int)is.width) / 2, y + (h - (int)is.height) / 2);
	}
	tx = x + 2 * WMControlPadding + NET_ICON;
	/* at the right: connected, remembered, or only found on the network */
	state_ = s->mountPoint ? _("Connected") : s->remembered ? _("Remembered") : _("On this network");
	right = x + w - WMControlPadding - WMWidthOfString(scr->normalFont, state_, -1);
	WMPaintString(p, scr->normalFont, s->mountPoint ? main : dim, right, y + (h - (int)WMFontHeight(scr->normalFont)) / 2,
		      state_, -1);
	bold = WMBoldSystemFontOfSize(scr, font->pixelSize);
	lineH = (int)WMFontHeight(bold ? bold : font);
	paintElided(p, bold ? bold : font, main, tx, y + h / 2 - lineH, right - tx - WMControlPadding, s->label);
	{
		W_Remote *server = W_RemoteParse(s->uri);
		char *name = server ? netName(server) : wstrdup(s->uri);

		second = wstrprintf("%s \xc2\xb7 %s", netKindTitle(s->uri), name);
		wfree(name);
		W_RemoteFree(server);
	}
	paintElided(p, scr->normalFont, dim, tx, y + h / 2 + 1, right - tx - WMControlPadding, second);
	wfree(second);
	if (bold)
		WMReleaseFont(bold);
	WMReleaseColor(main);
	WMReleaseColor(dim);
}

/* the title of the list: how many, or that the network is still being asked */
static void netShowCount(WMFilePanel *panel)
{
	int n = panel->netServers ? (int)WMGetArrayItemCount(panel->netServers) : 0;
	char *text;

	if (panel->netSearching)
		text = wstrdup(_("Searching this network\xe2\x80\xa6"));
	else if (n == 0)
		text = wstrdup(_("No servers yet: none remembered, none found on this network"));
	else
		text = wstrdup("");
	WMSetLabelText(panel->netCount, text);
	wfree(text);
	updateStatus(panel);
}

static void netSearchOver(void *data)
{
	WMFilePanel *panel = data;

	panel->netSearchTimer = NULL;
	panel->netSearching = False;
	netShowCount(panel);
}

/* the rows of the list made again from the servers */
static void netShowServers(WMFilePanel *panel)
{
	WMArrayIterator iter;
	struct NetServer *s;

	WMClearList(panel->netList);
	WM_ITERATE_ARRAY(panel->netServers, s, iter)
		WMAddListItem(panel->netList, s->label);
	netShowCount(panel);
}

/* a server of the local network found: listed, unless it is there already */
static void netFound(W_RemoteService *service, void *data)
{
	WMFilePanel *panel = data;
	struct NetServer *s;

	if (netServerOf(panel, service->uri))
		return;
	s = wmalloc(sizeof(struct NetServer));
	s->label = wstrdup(service->name);
	s->uri = wstrdup(service->uri);
	WMAddToArray(panel->netServers, s);
	WMAddListItem(panel->netList, s->label);
	netShowCount(panel);
}

/* the servers remembered read again (first, connected or not), those found on the network kept after them */
static void netReadServers(WMFilePanel *panel)
{
	char *path = serversPath(), line[4096];
	FILE *f = fopen(path, "r");
	int i, at = 0;

	for (i = (int)WMGetArrayItemCount(panel->netServers) - 1; i >= 0; i--)
		if (((struct NetServer *)WMGetFromArray(panel->netServers, i))->remembered ||
		    ((struct NetServer *)WMGetFromArray(panel->netServers, i))->mountPoint)
			WMDeleteFromArray(panel->netServers, i);
	while (f && fgets(line, sizeof(line), f)) {
		char *uri = line, *label;
		W_Remote *r;

		line[strcspn(line, "\r\n")] = 0;
		label = strchr(line, ' ');
		if (label)
			*label++ = 0;
		if ((r = W_RemoteParse(uri)) != NULL) {
			struct NetServer *s = netServerOf(panel, uri);
			char *where = W_RemoteMountPoint(r);

			if (s)	/* found on the network too: the remembered one shown */
				WMRemoveFromArray(panel->netServers, s);
			s = wmalloc(sizeof(struct NetServer));
			s->label = wstrdup(label && *label ? label : r->host);
			s->uri = wstrdup(uri);
			s->remembered = True;
			if (W_RemoteMounted(where))
				s->mountPoint = where;
			else
				wfree(where);
			WMInsertInArray(panel->netServers, at++, s);
			W_RemoteFree(r);
		}
	}
	if (f)
		fclose(f);
	wfree(path);
	{
		/* mounted and not remembered */
		WMArray *mounts = W_RemoteMounts();
		WMArrayIterator iter;
		char *uri;

		WM_ITERATE_ARRAY(mounts, uri, iter) {
			W_Remote *r = W_RemoteParse(uri);
			struct NetServer *s = netServerOf(panel, uri);

			if (s == NULL && r) {
				s = wmalloc(sizeof(struct NetServer));
				s->label = wstrdup(r->host);
				s->uri = wstrdup(uri);
				WMInsertInArray(panel->netServers, at++, s);
			}
			if (s && s->mountPoint == NULL && r)
				s->mountPoint = W_RemoteMountPoint(r);
			W_RemoteFree(r);
		}
		WMFreeArray(mounts);
	}
	netShowServers(panel);
}

/* a title, then its field, in a row of the settings */
static WMTextField *netField(WMBox *row, WMFont *font, const char *title, int keyW)
{
	WMLabel *l = WMCreateLabel(row);
	WMTextField *f;

	WMSetLabelFont(l, font);
	WMSetLabelTextAlignment(l, WARight);
	WMSetLabelText(l, title);
	WMSetWidgetPreferredSize(l, (unsigned)keyW, 0);
	WMAddBoxWidget(row, l, False, False);
	f = WMCreateTextField(row);
	WMSetTextFieldFont(f, font);
	WMSetWidgetPreferredSize(f, (unsigned)WMLettersWidth(font, WMFieldLetters / 4), 0);
	WMAddBoxWidget(row, f, True, True);
	return f;
}

static WMLabel *netTitle(WMBox *box, const char *text)
{
	WMScreen *scr = WMWidgetScreen(box);
	WMLabel *l = WMCreateLabel(box);
	WMFont *bold = WMBoldSystemFontOfSize(scr, WMFontPixelSize(panelFont(scr)));

	WMSetLabelFont(l, bold ? bold : panelFont(scr));
	if (bold)
		WMReleaseFont(bold);
	WMSetLabelText(l, text);
	WMAddBoxWidget(box, l, False, True);
	return l;
}

/* the settings button: a gear, drawn as the icons of the tool bar */
static const char gearSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><g fill='none' stroke='%s'"
	" stroke-width='1.6' stroke-linecap='round'><circle cx='8' cy='8' r='2.4'/>"
	"<path d='M8 1.5v2.2M8 12.3v2.2M1.5 8h2.2M12.3 8h2.2M3.4 3.4l1.55 1.55M11.05 11.05l1.55 1.55"
	"M3.4 12.6l1.55-1.55M11.05 4.95l1.55-1.55'/></g></svg>";

/*
 *  Servers                                    Searching...
 *  [ the servers                                          ]
 *  (the gear, opened upwards:
 *       User: [            ]   Password: [              ]
 *     Folder: [            ]    Gateway: [              ]
 *       Name: [            ]    Options: [              ]
 *  [] Remember  [] Keep the password)
 *  what is missing, what happens, what went wrong
 *  Server: [Kind v] [ name or address ] Port: [22] [gear] [Connect]
 */
static void makeNetPage(WMFilePanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	WMFont *font = panelFont(scr);
	WMBox *page, *row, *settings;
	int keyW, i;

	page = panel->netPage = WMCreateColumnBox(panel->body);
	WMSetViewExpandsToParent(WMWidgetView(page), 0, 0, 0, 0);
	WMSetBoxBorderWidth(page, WMControlPadding);
	WMSetBoxSpacing(page, WMSmallSpacing);

	/* the servers: remembered, connected, found on the local network */
	row = WMCreateRowBox(page);
	netTitle(row, _("Servers"));
	WMAddBoxSpace(row, WMControlPadding, False);
	/* the rest of the row: its text whole at the right, however long it is in the language */
	panel->netCount = WMCreateLabel(row);
	WMSetLabelFont(panel->netCount, scr->normalFont);
	WMSetLabelTextColor(panel->netCount, scr->secondaryText ? scr->secondaryText : scr->disabledText);
	WMSetLabelTextAlignment(panel->netCount, WARight);
	WMSetWidgetPreferredSize(panel->netCount, 1, 0);
	WMAddBoxWidget(row, panel->netCount, True, True);
	WMAddBoxWidget(page, row, False, True);
	panel->netList = WMCreateList(page);
	WMHangData(panel->netList, panel);
	WMSetListUserDrawProc(panel->netList, paintNetServer);
	WMSetListUserDrawItemHeight(panel->netList, (unsigned short)WMAX(NET_ICON + 2 * WMControlPadding,
									  2 * (int)WMFontHeight(font) + 2 * WMControlPadding));
	WMSetListAction(panel->netList, netServerChosen, panel);
	WMSetListDoubleAction(panel->netList, netServerOpened, panel);
	WMCreateEventHandler(WMWidgetView(panel->netList), ButtonPressMask, netListPress, panel);
	WMSetWidgetPreferredSize(panel->netList, BODY_MIN_W, BODY_MIN_H);
	WMAddBoxWidget(page, panel->netList, True, True);
	WMAddBoxSpace(page, WMSmallSpacing, False);
	keyW = 0;
	{
		const char *const titles[] = { N_("User:"), N_("Password:"), N_("Name:"), N_("Folder:"), N_("Share:"),
					       N_("Gateway:"), N_("Options:") };

		for (i = 0; i < 7; i++)
			keyW = WMAX(keyW, WMWidthOfString(font, _(titles[i]), -1) + 2 * W_TEXT_INSET);
	}

	/* shown by the gear, over the line */
	settings = panel->netSettings = WMCreateColumnBox(page);
	WMSetBoxSpacing(settings, WMSmallSpacing);
	/* who enters, where; SSH: the computers gone through first (ssh -J) */
	row = WMCreateRowBox(settings);
	panel->netUser = netField(row, font, _("User:"), keyW);
	panel->netPassword = netField(row, font, _("Password:"), keyW);
	netShowEye(panel);	/* secure, the eye at its end */
	WMAddBoxWidget(settings, row, False, True);
	row = WMCreateRowBox(settings);
	panel->netFolderTitle = WMCreateLabel(row);
	WMSetLabelFont(panel->netFolderTitle, font);
	WMSetLabelTextAlignment(panel->netFolderTitle, WARight);
	WMSetLabelText(panel->netFolderTitle, _("Folder:"));
	WMSetWidgetPreferredSize(panel->netFolderTitle, (unsigned)keyW, 0);
	WMAddBoxWidget(row, panel->netFolderTitle, False, False);
	panel->netFolder = WMCreateTextField(row);
	WMSetTextFieldFont(panel->netFolder, font);
	WMSetWidgetPreferredSize(panel->netFolder, (unsigned)WMLettersWidth(font, WMFieldLetters / 4), 0);
	WMAddBoxWidget(row, panel->netFolder, True, True);
	panel->netJumpRow = WMCreateRowBox(row);
	panel->netJump = netField(panel->netJumpRow, font, _("Gateway:"), keyW);
	WMSetTextFieldPlaceholder(panel->netJump, _("Optional"));
	WMSetBalloonTextForView(_("The computer gone through to get to the server (ssh -J), as user@gateway.example:2222; "
				  "several: with commas"), WMWidgetView(panel->netJump));
	WMAddBoxWidget(row, panel->netJumpRow, True, True);
	WMAddBoxWidget(settings, row, False, True);

	row = WMCreateRowBox(settings);
	panel->netName = netField(row, font, _("Name:"), keyW);
	WMSetTextFieldPlaceholder(panel->netName, _("In the places"));
	panel->netOptionsRow = WMCreateRowBox(row);
	panel->netOptions = netField(panel->netOptionsRow, font, _("Options:"), keyW);
	WMSetTextFieldPlaceholder(panel->netOptions, _("-i key -o Name=value"));
	WMSetBalloonTextForView(_("Given to ssh as typed after it: -i a key, -o any option of ssh_config"),
				WMWidgetView(panel->netOptions));
	WMAddBoxWidget(row, panel->netOptionsRow, True, True);
	WMAddBoxWidget(settings, row, False, True);

	row = WMCreateRowBox(settings);
	WMAddBoxSpace(row, keyW, False);
	panel->netRemember = WMCreateButton(row, WBTSwitch);
	WMSetButtonFont(panel->netRemember, font);
	WMSetButtonText(panel->netRemember, _("Remember this server in the places"));
	WMSetButtonSelected(panel->netRemember, True);
	WMAddBoxWidget(row, panel->netRemember, False, False);
	WMAddBoxWidget(settings, row, False, True);
	row = WMCreateRowBox(settings);
	WMAddBoxSpace(row, keyW, False);
	/* the keyring of the session (the Secret Service: wmsecrets), never a file of ours */
	panel->netKeep = WMCreateButton(row, WBTSwitch);
	WMSetButtonFont(panel->netKeep, font);
	WMSetButtonText(panel->netKeep, _("Keep the password in the keyring"));
	WMSetBalloonTextForView(_("Kept by the keyring of the session (wmsecrets), opened by your login"),
				WMWidgetView(panel->netKeep));
	WMAddBoxWidget(row, panel->netKeep, False, False);
	WMAddBoxWidget(settings, row, False, True);
	WMAddBoxWidget(page, settings, False, True);

	/* what is missing, what happens, what went wrong */
	panel->netStatus = WMCreateLabel(page);
	WMSetLabelFont(panel->netStatus, font);
	WMSetLabelWraps(panel->netStatus, True);
	WMAddBoxWidget(page, panel->netStatus, False, True);

	/* the server: its kind, its name, its port; the gear, Connect */
	row = WMCreateRowBox(page);
	WMSetBoxSpacing(row, WMSmallSpacing);
	{
		WMLabel *l = WMCreateLabel(row);

		WMSetLabelFont(l, font);
		WMSetLabelTextAlignment(l, WARight);
		WMSetLabelText(l, _("Server:"));
		WMSetWidgetPreferredSize(l, (unsigned)(WMWidthOfString(font, _("Server:"), -1) + 2 * W_TEXT_INSET), 0);
		WMAddBoxWidget(row, l, False, False);
	}
	panel->netType = WMCreatePopUpButton(row);
	for (i = 0; i < NET_KINDS; i++)
		WMAddPopUpButtonItem(panel->netType, _(netKinds[i].title));
	WMSetPopUpButtonSelectedItem(panel->netType, 0);
	WMSetPopUpButtonAction(panel->netType, netTypeChosen, panel);
	WMAddBoxWidget(row, panel->netType, False, True);
	panel->netHost = WMCreateTextField(row);
	WMSetTextFieldFont(panel->netHost, font);
	WMSetBalloonTextForView(_("The name or address of the server. A whole address or a command pasted here "
				  "(ssh, sftp, smbclient...) fills in the fields"), WMWidgetView(panel->netHost));
	WMSetWidgetPreferredSize(panel->netHost, (unsigned)WMLettersWidth(font, WMFieldLetters / 2), 0);	/* it takes the room left */
	WMAddBoxWidget(row, panel->netHost, True, True);
	{
		WMLabel *l = WMCreateLabel(row);

		WMSetLabelFont(l, font);
		WMSetLabelTextAlignment(l, WARight);
		WMSetLabelText(l, _("Port:"));
		WMSetWidgetPreferredSize(l, (unsigned)(WMWidthOfString(font, _("Port:"), -1) + 2 * W_TEXT_INSET), 0);
		WMAddBoxWidget(row, l, False, False);
	}
	panel->netPort = WMCreateTextField(row);
	WMSetTextFieldFont(panel->netPort, font);
	WMSetBalloonTextForView(_("Empty: the usual port of this kind of server"), WMWidgetView(panel->netPort));
	WMSetWidgetPreferredSize(panel->netPort, (unsigned)(WMWidthOfString(font, "65535", -1) + 4 * W_TEXT_INSET), 0);
	WMAddBoxWidget(row, panel->netPort, False, True);
	{
		static ViewIcon gearIcon = { gearSVG, 0, NULL };
		WMPixmap *pix = viewIconPixmap(scr, &gearIcon);

		panel->netSettingsButton = WMCreateButton(row, WBTOnOff);
		WMSetWidgetPreferredSize(panel->netSettingsButton, TOOL_BUTTON, TOOL_BUTTON);
		WMSetButtonImagePosition(panel->netSettingsButton, WIPImageOnly);
		WMSetButtonImage(panel->netSettingsButton, pix);
		WMSetButtonAltImage(panel->netSettingsButton, pix);
		if (pix)
			WMReleasePixmap(pix);
		WMSetButtonAction(panel->netSettingsButton, netSettingsClick, panel);
		WMSetBalloonTextForView(_("More options"), WMWidgetView(panel->netSettingsButton));
		WMAddBoxWidget(row, panel->netSettingsButton, False, False);
	}
	panel->netConnect = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(panel->netConnect, font);
	WMSetButtonText(panel->netConnect, _("Connect"));
	WMSetButtonAction(panel->netConnect, netConnect, panel);
	WMSetWidgetPreferredSize(panel->netConnect,
				 (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(panel->netConnect)), 0);
	WMAddBoxWidget(row, panel->netConnect, False, True);
	WMAddBoxWidget(page, row, False, True);

	panel->netServers = WMCreateArrayWithDestructor(8, freeNetServer);

	{
		/* in the order they are read */
		WMTextField *fields[] = { panel->netHost, panel->netPort, panel->netUser, panel->netPassword, panel->netFolder,
					  panel->netJump, panel->netName, panel->netOptions };

		for (i = 0; i < 8; i++) {
			WMAddNotificationObserver(i == 0 ? netHostChanged : i == 2 ? netUserChanged : netFieldChanged, panel, WMTextDidChangeNotification,
						  fields[i]);
			WMAddNotificationObserver(i == 0 ? netHostEnded : netFieldEnded, panel, WMTextDidEndEditingNotification,
						  fields[i]);
		}
	}
	WMRealizeWidget(page);
	netShowKind(panel);
	WMUnmapWidget(settings);
	WMUnmapWidget(page);
}

/*
 * The Network page shown over the files (Back and Escape go to the folder
 * it was opened from): the line to connect, the servers remembered, those
 * of the local network as they are found
 */
static void showNetwork(WMFilePanel *panel)
{
	char *base;

	if (panel->networkShown) {
		netReadServers(panel);
		return;
	}
	base = panel->virtualBase ? wstrdup(panel->virtualBase) : viewDirectory(panel);
	showVirtual(panel, _("Network"), base, WMCreateArrayWithDestructor(1, wfree));
	wfree(base);
	if (panel->netPage == NULL)
		makeNetPage(panel);
	panel->networkShown = True;
	W_UnmapView(WMWidgetView(panel->bodyBox));
	WMMapWidget(panel->netPage);
	netShowSettings(panel, False);
	WMSetButtonEnabled(panel->netConnect, True);
	panel->netBrowser = W_RemoteBrowse(netFound, panel, True);
	panel->netSearching = panel->netBrowser != NULL;
	if (panel->netSearching)
		panel->netSearchTimer = WMAddTimerHandler(NET_SEARCH_MS, netSearchOver, panel);
	netReadServers(panel);
	netHint(panel);
	W_InvalidateView(WMWidgetView(panel->placesArea));
	showDirectory(panel);
	WMSetFocusToWidget(panel->netHost);
}

/* the network no longer looked at, no server waited for */
static void netStop(WMFilePanel *panel)
{
	W_RemoteBrowseStop(panel->netBrowser);
	panel->netBrowser = NULL;
	W_RemoteProbeCancel(panel->netProbe);
	panel->netProbe = NULL;
	wfree(panel->netProbeURI);
	panel->netProbeURI = NULL;
	panel->netSerial++;
	if (panel->netSplitHandler)
		WMDeleteIdleHandler(panel->netSplitHandler);
	panel->netSplitHandler = NULL;
	W_SecretsCancel(panel);	/* a password looked for: no longer wanted */
	wfree(panel->netLookupURI);
	panel->netLookupURI = NULL;
	if (panel->netSearchTimer)
		WMDeleteTimerHandler(panel->netSearchTimer);
	panel->netSearchTimer = NULL;
	panel->netSearching = False;
}

/* back to the files: the password forgotten */
static void hideNetwork(WMFilePanel *panel)
{
	if (!panel->networkShown)
		return;
	panel->networkShown = False;
	netEndEdit(panel);
	wfree(panel->openingServer);
	panel->openingServer = NULL;
	netStop(panel);
	netClearPassword(panel);
	WMEmptyArray(panel->netServers);
	WMClearList(panel->netList);
	WMUnmapWidget(panel->netPage);
	W_MapView(WMWidgetView(panel->bodyBox));
	W_InvalidateView(WMWidgetView(panel->placesArea));
}

/* a server's address (typed in the location bar, a remembered one not connected): on the Network page, connected to */
static void showServer(WMFilePanel *panel, const char *uri, const char *label)
{
	struct NetServer *s;
	Bool busy;

	/* being reached already (looked for, its password looked up, mounted): shown, not begun again */
	busy = serverConnecting(uri) || (panel->networkShown && ((panel->netProbe && panel->netProbeURI &&
								 strcmp(panel->netProbeURI, uri) == 0) ||
								(panel->netLookupURI && strcmp(panel->netLookupURI, uri) == 0)));
	if (busy && panel->networkShown)
		return;
	showNetwork(panel);
	netEndEdit(panel);
	netFill(panel, uri, label);
	s = netServerOf(panel, uri);
	WMSetButtonSelected(panel->netRemember, s == NULL || !s->remembered);
	if (busy) {
		char *msg = wstrprintf(_("Connecting to %s\xe2\x80\xa6"), uri);

		netSay(panel, msg);
		wfree(msg);
		WMSetButtonEnabled(panel->netConnect, False);
		return;
	}
	netConnect(NULL, panel);
}

/* the server of the place whose menu is up, edited on the Network page */
static void serverEdit(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	char *uri, *label;

	(void)w;
	if (panel->placesMenuFor < 0 || panel->placesMenuFor >= panel->placeCount ||
	    panel->places[panel->placesMenuFor].server == NULL)
		return;
	uri = wstrdup(panel->places[panel->placesMenuFor].server);
	label = wstrdup(panel->places[panel->placesMenuFor].label);
	showNetwork(panel);
	netEdit(panel, uri, label);
	wfree(uri);
	wfree(label);
}

/* the user folders renamed or moved: the places and their icons follow */
static void userFoldersChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)what;
	(void)data;
	if (name == NULL || strcmp(name, "user-dirs.dirs") != 0)
		return;
	forgetUserFolders();
	rebuildAllPlaces();
	reloadPanels();	/* their icons */
}

static void watchUserFolders(void)
{
	static W_FolderWatch *watch;
	char *dir;

	if (watch)
		return;
	dir = wxdguserdir(WXDGConfig, NULL);
	watch = W_WatchFolder(dir, userFoldersChanged, NULL);
	wfree(dir);
}

/* the places made again: the user folders and the bookmarks as they are now */
static void buildPlaces(WMFilePanel *panel)
{
	static const char *const dirs[] = { "DESKTOP", "DOCUMENTS", "DOWNLOAD", "MUSIC", "PICTURES", "VIDEOS" };
	const char *home = wgethomedir();
	char *path = bookmarksPath(), *trash;
	FILE *f;
	struct stat st;
	size_t i;
	Bool titled = False;

	freePlaces(panel);
	watchUserFolders();
	beginBookmarks();
	panel->bookmarksTime = stat(path, &st) == 0 ? st.st_mtime : 0;
	addPlace(panel, wstrdup(_("Places")), NULL, NULL, False);
	addPlace(panel, wstrdup(_("Recent")), wstrdup(""), "document-open-recent", False);
	panel->places[panel->placeCount - 1].recent = True;
	addPlace(panel, wstrdup(_("Home")), wstrdup(home), "user-home", False);
	for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		char *dir = WMUserDirectory(dirs[i], NULL);
		size_t n = strlen(dir);

		while (n > 1 && dir[n - 1] == '/')
			dir[--n] = 0;
		/* the specification: one set to the home is not used */
		if (strcmp(dir, home) == 0 || !isDirectory(dir)) {
			wfree(dir);
			continue;
		}
		addPlace(panel, displayName(baseName(dir)), dir, userFolderIcon(dir), False);
	}
	trash = wxdguserdir(WXDGData, "Trash/files");
	if (isDirectory(trash))
		addPlace(panel, wstrdup(_("Trash")), trash, trashItemCount() ? "user-trash-full" : "user-trash", False);
	else
		wfree(trash);
	addPlace(panel, wstrdup(_("File System")), wstrdup("/"), "drive-harddisk", False);
	panel->places[panel->placeCount - 1].freeShown = True;
	{
		/* the drives and their file systems (UDisks2, or udev without it): mounted or not */
		WMArray *devices = W_Devices();
		int k;

		for (k = 0; devices && k < (int)WMGetArrayItemCount(devices); k++) {
			W_Device *d = WMGetFromArray(devices, k);
			struct Place *pl;

			if (k == 0)
				addPlace(panel, wstrdup(_("Devices")), NULL, NULL, False);
			addPlace(panel, wstrdup(d->label), wstrdup(d->mountPoint ? d->mountPoint : ""), internType(wstrdup(d->icon)), False);
			pl = &panel->places[panel->placeCount - 1];
			pl->device = wstrdup(d->object);
			pl->freeShown = d->mountPoint != NULL;
		}
		if (W_DevicesUnknown()) {
			addPlace(panel, wstrdup(_("Devices")), NULL, NULL, False);
			addPlace(panel, wstrdup(_("UDisks2 is missing")), wstrdup(""), "dialog-warning", False);
			panel->places[panel->placeCount - 1].noDisks = True;
		}
	}
	addNetworkPlaces(panel);
	if ((f = fopen(path, "r")) != NULL) {
		char line[4096];

		while (fgets(line, sizeof(line), f)) {
			char *uri = line, *label, *dir;

			line[strcspn(line, "\r\n")] = 0;
			label = strchr(line, ' ');
			if (label)
				*label++ = 0;
			if ((dir = wpathfromfileuri(uri)) == NULL)
				continue;	/* another scheme (sftp://...): not a folder here */
			if (!titled) {
				addPlace(panel, wstrdup(_("Bookmarks")), NULL, NULL, False);
				titled = True;
			}
			addPlace(panel, label && *label ? wstrdup(label) : displayName(baseName(dir)), dir,
				 isDirectory(dir) ? "folder" : "folder-remote", True);
		}
		fclose(f);
	}
	wfree(path);
	updatePlacesScroller(panel);
}

/* every panel's places again (a bookmark added or removed) */
static void rebuildAllPlaces(void)
{
	int i;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);

		buildPlaces(p);
		W_InvalidateView(WMWidgetView(p->placesArea));
		if (p->networkShown)
			netReadServers(p);
	}
}

/* the places read again when another program changed the bookmarks */
static void checkBookmarks(WMFilePanel *panel)
{
	char *path = bookmarksPath();
	struct stat st;
	time_t t = stat(path, &st) == 0 ? st.st_mtime : 0;

	wfree(path);
	if (panel->places == NULL || t != panel->bookmarksTime) {
		buildPlaces(panel);
		W_InvalidateView(WMWidgetView(panel->placesArea));
	}
}

static int placeHeight(WMScreen *scr, const struct Place *p)
{
	int fh = (int)WMFontHeight(panelFont(scr));

	return p->path ? WMAX(fh, PLACES_ICON) + ROW_PAD + LIST_ROW_EXTRA : fh + WMLargeSpacing;
}

/* the place at y (-1: none) */
static int placeAt(WMFilePanel *panel, int y)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	int i, top = -panel->placesScroll;

	for (i = 0; i < panel->placeCount; i++) {
		int h = placeHeight(scr, &panel->places[i]);

		if (y >= top && y < top + h)
			return i;
		top += h;
	}
	return -1;
}

static void paintPlaces(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr), *bold = WMBoldSystemFontOfSize(scr, scr->normalFont->pixelSize);
	char *current = panel->gridDir && panel->flags.grid ? wstrdup(panel->gridDir) : currentDirectory(panel);
	int i, y = -panel->placesScroll, w = (int)view->size.width, fh = (int)WMFontHeight(font);
	/* the scroller in its own column: the places beside it */
	int column = WMGetScrollerOverlay(panel->placesScroller) ? 0 : (int)WMWidgetWidth(panel->placesScroller);

	WMPaintFillRect(p, scr->sidebar ? scr->sidebar : view->backColor, 0, 0, view->size.width, view->size.height);
	w -= column;
	if (column && W_SCROLLERS_LEFT(scr))
		W_PainterSetOrigin(p, p->ox + column, p->oy);
	for (i = 0; i < panel->placeCount; i++) {
		struct Place *pl = &panel->places[i];
		int h = placeHeight(scr, pl);

		if (pl->path == NULL) {
			WMFont *f = bold ? bold : scr->normalFont;

			paintElided(p, f, scr->secondaryText ? scr->secondaryText : scr->disabledText, PLACES_PAD,
				    y + h - (int)WMFontHeight(f) - WMSmallSpacing, w - 2 * PLACES_PAD, pl->label);
		} else {
			WMPixmap *icon = namedIcon(scr, pl->icon, PLACES_ICON);

			if (i == panel->placeTarget)
				paintRoundRect(p, dropTint(scr), SEL_INSET_X, y + SEL_INSET_Y, w - 2 * SEL_INSET_X, h - 2 * SEL_INSET_Y, SEL_RADIUS);
			else if (panel->chosenDevice ? pl->device && strcmp(pl->device, panel->chosenDevice) == 0 :
				 panel->openingServer ? pl->server && strcmp(pl->server, panel->openingServer) == 0 :
				 panel->virtualPaths ? (pl->recent && panel->virtualRecent) || (pl->connect && panel->networkShown) :
				 strcmp(pl->path, current) == 0)
				paintRoundRect(p, selectionTint(scr, scr->sidebar ? scr->sidebar : view->backColor), SEL_INSET_X,
					       y + SEL_INSET_Y, w - 2 * SEL_INSET_X, h - 2 * SEL_INSET_Y, SEL_RADIUS);
			if (icon == NULL)
				icon = namedIcon(scr, "folder", PLACES_ICON);
			if (icon) {
				WMSize is = WMGetPixmapSize(icon);

				/* on a light sidebar with the line of the docks' icons, as the files beside it */
				W_PaintIconOverBack(scr, p, icon, pl->icon, scr->sidebar ? scr->sidebar : view->backColor, 1.0f,
						    PLACES_PAD + (PLACES_ICON - (int)is.width) / 2, y + (h - (int)is.height) / 2);
			}
			{
				/* a disk's free space at the right, smaller, the name before it */
				char *free = pl->freeShown && *pl->path ? freeAmount(pl->path) : NULL;
				int fw = 0;

				if (free) {
					WMFont *small = WMSystemFontOfSize(scr, WMAX(PLACES_FREE_MIN_FONT, font->pixelSize - 2));
					int sh = (int)WMFontHeight(small);

					fw = WMWidthOfString(small, free, -1) + ICON_GAP;
					WMPaintString(p, small, scr->secondaryText ? scr->secondaryText : scr->disabledText,
						      w - PLACES_PAD - fw + ICON_GAP, y + (h - sh) / 2, free, -1);
					WMReleaseFont(small);
					wfree(free);
				}
				paintElided(p, font, scr->text, PLACES_PAD + PLACES_ICON + ICON_GAP, y + (h - fh) / 2,
					    w - (PLACES_PAD + PLACES_ICON + ICON_GAP) - PLACES_PAD - fw, pl->label);
			}
		}
		y += h;
	}
	if (column && W_SCROLLERS_LEFT(scr))
		W_PainterSetOrigin(p, p->ox - column, p->oy);
	if (bold)
		WMReleaseFont(bold);
	wfree(current);
}

/* the bookmarks file with path added (add) or every line of path taken out */
static void changeBookmark(const char *path, Bool add)
{
	char *file = bookmarksPath(), *slash = strrchr(file, '/');
	WMArray *lines = WMCreateArrayWithDestructor(8, wfree);
	FILE *f = fopen(file, "r");
	char line[4096];
	Bool there = False;

	while (f && fgets(line, sizeof(line), f)) {
		char *dir, *sp;

		line[strcspn(line, "\r\n")] = 0;
		sp = strchr(line, ' ');
		if (sp)
			*sp = 0;
		dir = wpathfromfileuri(line);
		if (sp)
			*sp = ' ';
		if (dir && strcmp(dir, path) == 0) {
			there = True;
			wfree(dir);
			if (!add)
				continue;
		}
		wfree(dir);
		WMAddToArray(lines, wstrdup(line));
	}
	if (f)
		fclose(f);
	if (add && !there)
		WMAddToArray(lines, wfileuri(path));
	if (slash) {
		*slash = 0;
		wmkdirhier(file);
		*slash = '/';
	}
	if ((f = fopen(file, "w")) != NULL) {
		WMArrayIterator iter;
		char *l;

		WM_ITERATE_ARRAY(lines, l, iter)
			fprintf(f, "%s\n", l);
		fclose(f);
	} else {
		wwarning("file panel: could not write %s", file);
	}
	WMFreeArray(lines);
	wfree(file);
	rebuildAllPlaces();
}

static void removeBookmark(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	if (panel->placesMenuFor >= 0 && panel->placesMenuFor < panel->placeCount)
		changeBookmark(panel->places[panel->placesMenuFor].path, False);
}

/* the menu's entry: run once it has closed, for its alert panel */
static void placesEmptyTrash(WMWidget *w, void *data)
{
	(void)w;
	menuEntry(data, OP_EMPTY_TRASH);
}

/* the height of all the places */
static int placesHeight(WMFilePanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	int i, h = 0;

	for (i = 0; i < panel->placeCount; i++)
		h += placeHeight(scr, &panel->places[i]);
	return h;
}

/* the places moved to where they can be, their scroller showing it */
static void updatePlacesScroller(WMFilePanel *panel)
{
	int room = (int)WMWidgetView(panel->placesArea)->size.height, all = placesHeight(panel);
	int most = WMAX(0, all - room);

	panel->placesScroll = WMAX(0, WMIN(most, panel->placesScroll));
	WMSetScrollerParameters(panel->placesScroller, most ? (float)panel->placesScroll / (float)most : 0.0f,
				most ? (float)room / (float)all : 1.0f);
	W_InvalidateView(WMWidgetView(panel->placesArea));
}

static void scrollPlaces(WMFilePanel *panel, int to)
{
	int before = panel->placesScroll;

	panel->placesScroll = to;
	updatePlacesScroller(panel);
	if (panel->placesScroll != before)
		WMFlashScroller(panel->placesScroller);
}

/* a finger drags the places (touch.c): True if they moved */
static Bool touchPlaces(W_View *view, int dx, int dy)
{
	WMFilePanel *panel = view->scrollData;
	int before = panel->placesScroll;

	(void)dx;
	scrollPlaces(panel, before + dy);
	return panel->placesScroll != before;
}

static void placesScrolled(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	int room = (int)WMWidgetView(panel->placesArea)->size.height;
	int line = (int)rowHeight(WMWidgetScreen(panel->win)), to = panel->placesScroll;

	switch (WMGetScrollerHitPart(w)) {
	case WSDecrementLine:
		to -= line;
		break;
	case WSIncrementLine:
		to += line;
		break;
	case WSDecrementPage:
		to -= room;
		break;
	case WSIncrementPage:
		to += room;
		break;
	case WSDecrementWheel:
		to -= W_WHEEL_LINES * line;
		break;
	case WSIncrementWheel:
		to += W_WHEEL_LINES * line;
		break;
	case WSKnob:
		to = (int)(WMGetScrollerValue(w) * (float)WMAX(0, placesHeight(panel) - room) + 0.5f);
		break;
	default:
		return;
	}
	scrollPlaces(panel, to);
}

static void placesResized(void *self, WMNotification *notif)
{
	WMFilePanel *panel = self;
	WMSize size = WMGetViewSize(WMWidgetView(panel->placesArea));

	unsigned t;

	(void)notif;
	/* never wider than tall: it would lie down */
	WMResizeWidget(panel->placesScroller, 0, WMAX(size.height, PLACES_SCROLLER_W));
	t = WMWidgetWidth(panel->placesScroller);	/* its thickness */
	WMMoveWidget(panel->placesScroller, W_SCROLLERS_LEFT(WMWidgetScreen(panel->placesArea)) ? 0 : (int)(size.width - t), 0);
	updatePlacesScroller(panel);
}

/* the places' scroller where and as the system shows them (ScrollerPosition, ScrollerVisibility) */
static void placesScrollerChanged(void *self, WMNotification *notif)
{
	WMFilePanel *panel = self;

	(void)notif;
	W_SetScrollerShown(panel->placesScroller, W_SCROLLERS_OVERLAY(WMWidgetScreen(panel->placesArea)), PLACES_SCROLLER_W);
	placesResized(panel, NULL);
}

static void showRecent(WMFilePanel *panel);

static void placesEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	int i;

	if (event->type != ButtonPress)
		return;
	if (event->button == Button4 || event->button == Button5) {
		/* more places than room: the wheel scrolls them */
		int step = W_WHEEL_LINES * (int)rowHeight(WMWidgetScreen(panel->win));

		scrollPlaces(panel, panel->placesScroll + (event->button == Button4 ? -step : step));
		return;
	}
	i = placeAt(panel, event->y);
	if (i < 0 || panel->places[i].path == NULL)
		return;
	if (event->button == Button1 && panel->chosenDevice) {
		/* another place chosen, or the same again */
		forgetDevice(panel);
		updateStatus(panel);
	}
	if (panel->places[i].noDisks) {
		if (event->button == Button1)
			W_DevicesAskAgain(disksAsked, panel);
	} else if (event->button == Button1 && panel->places[i].recent) {
		showRecent(panel);
		focusFiles(panel);
	} else if (event->button == Button1 && panel->places[i].connect) {
		wfree(panel->openingServer);
		panel->openingServer = NULL;
		showNetwork(panel);
		W_InvalidateView(WMWidgetView(panel->placesArea));
	} else if (event->button == Button1 && panel->places[i].server && *panel->places[i].path == 0) {
		/* not connected: on the Network page, its password asked; chosen in the places at once */
		char *uri = wstrdup(panel->places[i].server), *label = wstrdup(panel->places[i].label);

		showServer(panel, uri, label);
		wfree(panel->openingServer);
		panel->openingServer = wstrdup(uri);
		W_InvalidateView(WMWidgetView(panel->placesArea));
		wfree(uri);
		wfree(label);
	} else if (event->button == Button1 && panel->places[i].device && *panel->places[i].path == 0) {
		/* not mounted: mounted (UDisks2 may ask the person first), then gone into */
		W_Device *d = deviceOf(panel->places[i].device);

		if (d) {
			chooseDevice(panel, d->object);
			W_DeviceMount(d, False, deviceMounted, panel);
		}
	} else if (event->button == Button1) {
		char *path = wstrdup(panel->places[i].path);

		goTo(panel, path, NULL);
		wfree(path);
		focusFiles(panel);
	} else if (event->button == Button3 && panel->places[i].server) {
		WMMenuItem *item;

		panel->placesMenuFor = i;
		if (panel->placesMenu == NULL)
			panel->placesMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
		WMRemoveAllMenuItems(panel->placesMenu);
		if (*panel->places[i].path) {
			item = WMAddMenuItem(panel->placesMenu, _("Disconnect"), serverDisconnect, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "media-eject");
		}
		{
			W_Remote *r = W_RemoteParse(panel->places[i].server);

			if (r && strcmp(r->scheme, "sftp") == 0) {
				item = WMAddMenuItem(panel->placesMenu, _("Open Terminal on the Server"), placeTerminal, panel);
				WMSetMenuItemIconName(panel->placesMenu, item, "utilities-terminal");
			}
			W_RemoteFree(r);
		}
		item = WMAddMenuItem(panel->placesMenu, _("Edit..."), serverEdit, panel);
		WMSetMenuItemIconName(panel->placesMenu, item, "document-edit");
		item = WMAddMenuItem(panel->placesMenu, _("Rename..."), serverRename, panel);
		WMSetMenuItemIconName(panel->placesMenu, item, "edit-rename");
		item = WMAddMenuItem(panel->placesMenu, _("Forget"), serverForget, panel);
		WMSetMenuItemIconName(panel->placesMenu, item, "list-remove");
		WMPopUpMenuFromView(panel->placesMenu, WMWidgetView(panel->placesArea), event->x_root, event->y_root);
	} else if (event->button == Button3 && panel->places[i].device) {
		W_Device *d = deviceOf(panel->places[i].device);
		WMMenuItem *item;

		if (d == NULL)
			return;
		panel->placesMenuFor = i;
		if (panel->placesMenu == NULL)
			panel->placesMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
		WMRemoveAllMenuItems(panel->placesMenu);
		if (d->mountPoint) {
			item = WMAddMenuItem(panel->placesMenu, _("Unmount"), deviceUnmount, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "media-eject");
		} else {
			item = WMAddMenuItem(panel->placesMenu, _("Mount"), deviceMountEntry, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "drive-harddisk");
			item = WMAddMenuItem(panel->placesMenu, _("Mount Read-Only"), deviceMountReadOnly, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "drive-harddisk");
		}
		if (d->ejectable) {
			item = WMAddMenuItem(panel->placesMenu, _("Eject"), deviceEject, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "media-eject");
		}
		if (d->canPowerOff) {
			item = WMAddMenuItem(panel->placesMenu, _("Power Off"), devicePowerOff, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "system-shutdown");
		}
		WMPopUpMenuFromView(panel->placesMenu, WMWidgetView(panel->placesArea), event->x_root, event->y_root);
	} else if (event->button == Button3) {
		char *trash = W_FileTrashOf(panel->places[i].path);
		WMMenuItem *item;

		if (!panel->places[i].bookmark && trash == NULL)
			return;
		panel->placesMenuFor = i;
		if (panel->placesMenu == NULL)
			panel->placesMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
		WMRemoveAllMenuItems(panel->placesMenu);
		if (trash) {
			/* the Trash: emptied from here, without going there */
			item = WMAddMenuItem(panel->placesMenu, _("Empty Trash"), placesEmptyTrash, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "user-trash-full");
			WMSetMenuItemEnabled(item, trashItemCount() > 0);
			wfree(trash);
		}
		if (panel->places[i].bookmark) {
			item = WMAddMenuItem(panel->placesMenu, _("Remove from Bookmarks"), removeBookmark, panel);
			WMSetMenuItemIconName(panel->placesMenu, item, "list-remove");
		}
		WMPopUpMenuFromView(panel->placesMenu, WMWidgetView(panel->placesArea), event->x_root, event->y_root);
	}
}

/* the sidebar's panel */
static WMFilePanel *panelOfPlaces(WMView *view)
{
	int i;

	for (i = 0; allPanels && i < (int)WMGetArrayItemCount(allPanels); i++) {
		WMFilePanel *p = WMGetFromArray(allPanels, i);

		if (WMWidgetView(p->placesArea) == view)
			return p;
	}
	return NULL;
}

static void showPlaceTarget(WMFilePanel *panel, int i)
{
	if (panel->placeTarget != i) {
		panel->placeTarget = i;
		W_InvalidateView(WMWidgetView(panel->placesArea));
	}
}

static WMDragOperationType placeDropOperation(WMView *self, WMDragOperationType request, WMArray *sourceTypes)
{
	WMFilePanel *panel = panelOfPlaces(self);

	(void)sourceTypes;
	if (panel) {
		int i = placeAt(panel, WMGetDragLocationInView(self).y);

		showPlaceTarget(panel, i >= 0 && panel->places[i].path && *panel->places[i].path && !panel->places[i].recent ? i : -1);
	}
	return request == WDOperationNone ? WDOperationNone : WDOperationCopy;
}

static void placeDropConcluded(WMView *self)
{
	WMFilePanel *panel = panelOfPlaces(self);

	if (panel)
		showPlaceTarget(panel, -1);
}

/* on a place: moved or copied there (the menu asks); elsewhere: the folders bookmarked */
static void placeDropped(WMView *self, WMArray *dropData, WMArray *operations, WMPoint *at)
{
	WMFilePanel *panel = panelOfPlaces(self);
	WMArray *paths;
	int i;

	(void)operations;
	if (panel == NULL || WMGetArrayItemCount(dropData) == 0)
		return;
	paths = pathsOfURIList(WMGetFromArray(dropData, 0));
	i = placeAt(panel, at->y);
	if (i >= 0 && (panel->places[i].recent || (panel->places[i].path && *panel->places[i].path == 0))) {
		WMFreeArray(paths);
		return;	/* no folder to go into (the recent files, a device not mounted) */
	}
	if (i >= 0 && panel->places[i].path) {
		WMPoint root = WMGetViewScreenPosition(self);

		if (panel->dropPaths)
			WMFreeArray(panel->dropPaths);
		wfree(panel->dropDir);
		panel->dropPaths = paths;
		panel->dropDir = wstrdup(panel->places[i].path);
		panel->dropX = root.x + at->x;
		panel->dropY = root.y + at->y;
		if (panel->dropHandler == NULL)
			panel->dropHandler = WMAddIdleHandler(askDrop, panel);
		return;
	}
	{
		WMArrayIterator iter;
		char *path;

		WM_ITERATE_ARRAY(paths, path, iter)
			if (isDirectory(path))
				changeBookmark(path, True);
	}
	WMFreeArray(paths);
}

static WMDragDestinationProcs placesDropProcs = {
	NULL, dropDataTypes, placeDropOperation, NULL, placeDropped, placeDropConcluded
};

static void acceptPlaceDrops(WMView *view)
{
	WMArray *types = WMCreateArrayWithDestructor(1, wfree);

	WMAddToArray(types, wstrdup("text/uri-list"));
	WMRegisterViewForDraggedTypes(view, types);
	WMFreeArray(types);
	WMSetViewDragDestinationProcs(view, &placesDropProcs);
}

#define PLACES_MIN_W 100	/* the sidebar dragged no narrower */
#define PLACES_MAX_W 480	/* nor wider */

/* the places as wide as w, within their bounds and leaving the files their room */
static void setPlacesWidth(WMFilePanel *panel, int w)
{
	int room = (int)WMGetViewSize(WMWidgetView(panel->mainRow)).width - DIVIDER_W - BODY_MIN_W;

	w = WMAX(PLACES_MIN_W, WMIN(w, WMIN(PLACES_MAX_W, room)));
	if (w == panel->placesW)
		return;
	panel->placesW = w;
	WMSetWidgetPreferredSize(panel->placesArea, (unsigned)w, BODY_MIN_H);
	WMSetBoxSubviewSize(panel->mainRow, WMWidgetView(panel->placesArea), False, WMBoxNaturalSize);
	layout(panel);
}

/* the line between the places and the files, from top to bottom: the places' color up to it */
static void paintPlacesDivider(WMView *view, WMPainter *p, void *data)
{
	WMScreen *scr = view->screen;
	int x = (int)view->size.width / 2;

	(void)data;
	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	WMPaintFillRect(p, scr->sidebar ? scr->sidebar : view->backColor, 0, 0, (unsigned)x, view->size.height);
	WMPaintFillRect(p, scr->separator ? scr->separator : scr->darkGray, x, 0, 1, view->size.height);
}

/* the divider at the right of the places dragged */
static void placesDividerEvents(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;

	if (event->type == ButtonPress && event->button == Button1) {
		panel->draggingPlaces = True;
	} else if (event->type == ButtonRelease) {
		if (panel->draggingPlaces && panel->flags.manager)
			putDefaultInt("PlacesWidth", panel->placesW);
		panel->draggingPlaces = False;
	} else if (event->type == MotionNotify && panel->draggingPlaces) {
		WMPoint at = WMGetViewScreenPosition(WMWidgetView(panel->placesArea));

		setPlacesWidth(panel, event->x_root - at.x - DIVIDER_W / 2);
	}
}

/* the sidebar shown or hidden (F9, the menu of the view), kept for the next windows */
static void setPlacesShown(WMFilePanel *panel, Bool shown, Bool remember)
{
	WMView *v = WMWidgetView(panel->placesArea);

	panel->placesShown = shown;
	if (shown) {
		checkBookmarks(panel);
		W_MapView(v);
		W_MapView(WMWidgetView(panel->placesDivider));
	} else {
		W_UnmapView(v);
		W_UnmapView(WMWidgetView(panel->placesDivider));
	}
	WMSetWidgetPreferredSize(panel->placesArea, (unsigned)panel->placesW, BODY_MIN_H);
	WMSetBoxSubviewSize(panel->mainRow, v, False, WMBoxNaturalSize);
	WMSetBoxSubviewSize(panel->mainRow, WMWidgetView(panel->placesDivider), False, WMBoxNaturalSize);
	layout(panel);
	if (remember && panel->flags.manager) {
		WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);

		if (d == NULL) {
			d = WMCreatePLDictionary(NULL, NULL);
			WMPutInPLDictionary(views(), dk, d);
			WMReleasePropList(d);
		}
		putString(d, "Places", shown ? "YES" : "NO");
		WMReleasePropList(dk);
		scheduleSaveViews();
	}
}

/* --- the preview: what is chosen, seen ----------------------------------------------------- */

/* the one entry chosen (a new path), NULL when none or several */
static char *previewedPath(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);
	char *one = WMGetArrayItemCount(paths) == 1 ? wstrdup(WMGetFromArray(paths, 0)) : NULL;

	WMFreeArray(paths);
	return one;
}

/* the first bytes of a text, its lines as they are: new, NULL when it is no text */
static char *firstLines(const char *path)
{
	int fd = open(path, O_RDONLY), lines = 0;
	char *buf;
	ssize_t n;
	size_t i;

	if (fd < 0)
		return NULL;
	buf = wmalloc(PREVIEW_BYTES + 1);
	n = read(fd, buf, PREVIEW_BYTES);
	close(fd);
	if (n < 0 || memchr(buf, 0, (size_t)n)) {
		wfree(buf);
		return NULL;
	}
	buf[n] = 0;
	for (i = 0; i < (size_t)n; i++)
		if (buf[i] == '\n' && ++lines >= PREVIEW_LINES) {
			buf[i] = 0;
			break;
		}
	for (i = 0; buf[i]; i++)
		if (buf[i] == '\t' || buf[i] == '\r')
			buf[i] = ' ';
	return buf;
}

/* a folder's first entries, a line each: new */
static char *folderLines(WMFilePanel *panel, const char *path)
{
	WMArray *entries = readEntries(panel, path);
	char *text = wstrdup("");
	int i, n = entries ? (int)WMGetArrayItemCount(entries) : 0;

	for (i = 0; i < n && i < PREVIEW_LINES; i++) {
		FileEntry *e = WMGetFromArray(entries, i);
		char *more = wstrprintf("%s%s%s%s", text, i ? "\n" : "", e->shown, e->isDir ? "/" : "");

		wfree(text);
		text = more;
	}
	if (n > PREVIEW_LINES) {
		char *more = wstrprintf("%s\n\xe2\x80\xa6", text);

		wfree(text);
		text = more;
	}
	if (entries)
		WMFreeArray(entries);
	return text;
}

static void updatePreview(WMFilePanel *panel);

/* a thumbnail asked for by the preview made: shown when it is still of what is chosen */
static void previewThumbnailReady(const char *path, void *data)
{
	WMFilePanel *panel = livePanel(data);

	if (panel && panel->previewPath && strcmp(panel->previewPath, path) == 0) {
		wfree(panel->previewPath);
		panel->previewPath = wstrdup("");	/* made again */
		updatePreview(panel);
	}
}

/* what is chosen, made into what the preview shows (only when that changed) */
static void updatePreview(WMFilePanel *panel)
{
	char *path;
	struct stat st;

	if (panel->previewArea == NULL || !panel->previewShown || panel->openDir)
		return;	/* (a folder being opened: what it shows is about to change) */
	path = previewedPath(panel);
	if ((path == NULL && panel->previewPath == NULL) ||
	    (path && panel->previewPath && strcmp(path, panel->previewPath) == 0)) {
		wfree(path);
		return;
	}
	wfree(panel->previewPath);
	panel->previewPath = path;
	wfree(panel->previewText);
	panel->previewText = NULL;
	if (panel->previewImage)
		WMReleasePixmap(panel->previewImage);
	panel->previewImage = NULL;
	if (path && stat(path, &st) == 0) {
		const char *type = S_ISDIR(st.st_mode) ? "inode/directory" : typeOfFile(path);

		if (S_ISDIR(st.st_mode)) {
			panel->previewText = folderLines(panel, path);
		} else if (type && strncmp(type, "image/", 6) == 0 && st.st_size < PREVIEW_IMAGE_BYTES) {
			RImage *img = RLoadImage(path, 0);

			if (img) {
				/* fitted in the width of the preview, its proportions kept, never larger */
				int room = PREVIEW_W - 2 * PREVIEW_PAD, w = img->width, h = img->height;

				if (w > room || h > room) {
					double k = (double)room / (double)WMAX(w, h);
					RImage *small = RSmoothScaleImage(img, (unsigned)WMAX(1, (int)(w * k)), (unsigned)WMAX(1, (int)(h * k)));

					RReleaseImage(img);
					img = small;
				}
				if (img) {
					panel->previewImage = WMCreatePixmapFromRImage(WMWidgetScreen(panel->win), img, 0);
					RReleaseImage(img);
				}
			}
		} else if (S_ISREG(st.st_mode)) {
			/* a thumbnail when there is one (a document's first page), else its first lines */
			RImage *img = type ? W_Thumbnail(path, type, PREVIEW_W, previewThumbnailReady, panel) : NULL;

			if (img) {
				panel->previewImage = WMCreatePixmapFromRImage(WMWidgetScreen(panel->win), img, 0);
				RReleaseImage(img);
			} else {
				panel->previewText = firstLines(path);
			}
		}
	}
	W_InvalidateView(WMWidgetView(panel->previewArea));
}

static void paintPreview(WMView *view, WMPainter *p, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = view->screen;
	WMFont *font = panelFont(scr);
	int w = (int)view->size.width, y = PREVIEW_PAD, fh = (int)WMFontHeight(font);

	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	WMPaintFillRect(p, scr->disabledText, 0, 0, 1, view->size.height);	/* its border with the files */
	if (panel->previewPath == NULL) {
		const char *none = _("Choose one item to see it here");

		paintCentered(p, font, scr->disabledText, 0, view->size.height / 2, w, none, (int)strlen(none));
		return;
	}
	{
		/* its icon (an image: itself), its name */
		WMPixmap *pix = panel->previewImage;
		char *shown = displayName(baseName(panel->previewPath));

		if (pix == NULL) {
			struct stat st;
			Bool dir = stat(panel->previewPath, &st) == 0 && S_ISDIR(st.st_mode);

			pix = fileIcon(scr, dir ? "inode/directory" : typeOfFile(panel->previewPath),
				       dir ? userFolderIcon(panel->previewPath) : NULL, PROP_ICON);
		}
		if (pix) {
			WMSize ps = WMGetPixmapSize(pix);

			W_PaintIconOverBack(scr, p, pix, NULL, view->backColor, PROP_ICON_OUTLINE, (w - (int)ps.width) / 2, y);
			y += (int)ps.height + PREVIEW_PAD;
		}
		paintElided(p, font, W_ListItemTextColor(scr, 0), PREVIEW_PAD, y, w - 2 * PREVIEW_PAD, shown);
		y += fh + PREVIEW_PAD;
		wfree(shown);
	}
	if (panel->previewText) {
		/* the lines, each cut at the width */
		char *copy = wstrdup(panel->previewText), *line, *next;
		WMColor *ink = scr->secondaryText ? scr->secondaryText : W_ListItemTextColor(scr, 0);

		WMPaintFillRect(p, scr->disabledText, PREVIEW_PAD, y - PREVIEW_PAD / 2, (unsigned)WMAX(1, w - 2 * PREVIEW_PAD), 1);
		for (line = copy; line && y + fh <= (int)view->size.height; line = next) {
			next = strchr(line, '\n');
			if (next)
				*next++ = 0;
			paintElided(p, font, ink, PREVIEW_PAD, y, w - 2 * PREVIEW_PAD, line);
			y += fh;
		}
		wfree(copy);
	}
}

/* the preview shown or not (F11, the menu of the view), kept for the next windows */
static void setPreviewShown(WMFilePanel *panel, Bool shown, Bool remember)
{
	WMView *v = WMWidgetView(panel->previewArea);

	panel->previewShown = shown;
	if (shown)
		W_MapView(v);
	else
		W_UnmapView(v);
	wfree(panel->previewPath);
	panel->previewPath = NULL;
	WMSetBoxSubviewSize(panel->mainRow, v, False, WMBoxNaturalSize);
	layout(panel);
	if (shown) {
		/* not "the same as before": shown again now */
		panel->previewPath = wstrdup("");
		updatePreview(panel);
	}
	if (remember && panel->flags.manager) {
		WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);

		if (d == NULL) {
			d = WMCreatePLDictionary(NULL, NULL);
			WMPutInPLDictionary(views(), dk, d);
			WMReleasePropList(d);
		}
		putString(d, "Preview", shown ? "YES" : "NO");
		WMReleasePropList(dk);
		scheduleSaveViews();
	}
}

/* --- the menu of the view: zoom, sort, groups ------------------------------------- */

static void showZoom(WMFilePanel *panel)
{
	if (panel->zoomSlider == NULL)
		return;
	if (!panel->flags.grid) {
		WMUnmapWidget(panel->zoomSlider);	/* the columns have one size */
		return;
	}
	WMMapWidget(panel->zoomSlider);
	/* in fine units: the knob slides with the pointer, the icons change at each step */
	WMSetSliderMaxValue(panel->zoomSlider, ZOOM_SLIDER_UNITS);
	WMSetSliderValue(panel->zoomSlider, (panel->flags.rows ? panel->listZoom : panel->gridZoom) * ZOOM_SLIDER_UNITS /
			 ((panel->flags.rows ? LIST_ZOOMS : GRID_ZOOMS) - 1));
}

/* the icons of the view shown at that size (an index of its zooms) */
static void setZoom(WMFilePanel *panel, int level)
{
	int *zoom = panel->flags.rows ? &panel->listZoom : &panel->gridZoom;
	int count = panel->flags.rows ? LIST_ZOOMS : GRID_ZOOMS;

	if (!panel->flags.grid)
		return;
	level = WMAX(0, WMIN(count - 1, level));
	if (level != *zoom) {
		*zoom = level;
		layoutGrid(panel);
		showGridEntry(panel, panel->gridSelected);
		rememberView(panel);
	}
	showZoom(panel);
}

static void zoomBy(WMFilePanel *panel, int delta)
{
	setZoom(panel, (panel->flags.rows ? panel->listZoom : panel->gridZoom) + delta);
}

static void zoomNormal(WMFilePanel *panel)
{
	setZoom(panel, panel->flags.rows ? LIST_ZOOM_NORMAL : GRID_ZOOM_NORMAL);
}

/* the slider's last value put on: once for all the moves read together */
static void applyWantedZoom(void *data)
{
	WMFilePanel *panel = data;
	int *zoom = panel->flags.rows ? &panel->listZoom : &panel->gridZoom;
	int count = panel->flags.rows ? LIST_ZOOMS : GRID_ZOOMS, level;

	panel->zoomHandler = NULL;
	if (!panel->flags.grid)
		return;
	level = WMAX(0, WMIN(count - 1, panel->zoomWanted));
	if (level == *zoom)
		return;
	*zoom = level;
	layoutGrid(panel);
	showGridEntry(panel, panel->gridSelected);
	rememberView(panel);
	/* the slider is the person's: not moved back under the pointer */
}

static void zoomSliderMoved(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	{
		int steps = (panel->flags.rows ? LIST_ZOOMS : GRID_ZOOMS) - 1;

		/* the nearest step */
		panel->zoomWanted = (WMGetSliderValue((WMSlider *)w) * steps + ZOOM_SLIDER_UNITS / 2) / ZOOM_SLIDER_UNITS;
	}
	if (panel->zoomHandler == NULL)
		panel->zoomHandler = WMAddIdleHandler(applyWantedZoom, panel);
}

/* the entries sorted and grouped again, the one chosen kept in sight */
static void resort(WMFilePanel *panel)
{
	sortEntries(panel);
	layoutGrid(panel);
	showGridEntry(panel, panel->gridSelected);
	W_InvalidateView(panel->header);
}

/* the menu entries carry what they set: (what << 8) | value */
enum { SET_SORT, SET_ORDER, SET_FOLDERS_FIRST, SET_GROUP, SET_ZOOM, SET_HIDDEN, SET_RELOAD, SET_PLACES, SET_PREVIEW };

static void setPreviewShown(WMFilePanel *panel, Bool shown, Bool remember);

static void viewMenuAction(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	int v = (int)(intptr_t)WMGetMenuItemRepresentedObject((WMMenuItem *)w), value = v & 0xff;

	switch (v >> 8) {
	case SET_SORT:
		panel->sortKey = value;
		resort(panel);
		break;
	case SET_ORDER:
		panel->sortDescending = value != 0;
		resort(panel);
		break;
	case SET_FOLDERS_FIRST:
		panel->foldersFirst = !panel->foldersFirst;
		resort(panel);
		break;
	case SET_GROUP:
		panel->groupBy = value;
		resort(panel);
		break;
	case SET_ZOOM:
		if (value == 1)
			zoomBy(panel, 1);
		else if (value == 2)
			zoomBy(panel, -1);
		else
			zoomNormal(panel);
		break;
	case SET_HIDDEN:
		setShowHidden(panel, !panel->flags.showAllFiles);
		break;
	case SET_RELOAD: {
		/* asked for: a folder of a server read from the server, not from what its mount keeps */
		char *dir = viewDirectory(panel);

		W_RemoteForget(dir);
		wfree(dir);
		reloadPanel(panel);
		return;
	}
	case SET_PLACES:
		setPlacesShown(panel, !panel->placesShown, True);
		return;
	case SET_PREVIEW:
		setPreviewShown(panel, !panel->previewShown, True);
		return;
	default:
		break;
	}
	rememberView(panel);
}

static WMMenuItem *viewEntry(WMMenu *menu, WMFilePanel *panel, const char *title, int what, int value,
			     int state, const char *shortcut)
{
	WMMenuItem *item = WMAddMenuItem(menu, title, viewMenuAction, panel);

	WMSetMenuItemRepresentedObject(item, (void *)(intptr_t)((what << 8) | value));
	WMSetMenuItemState(item, state);
	if (shortcut)
		WMSetMenuItemShortcut(item, shortcut);
	return item;
}

/* made each time it opens, the states of the view in it */
static void fillViewMenu(WMMenu *menu, void *data)
{
	WMFilePanel *panel = data;
	WMScreen *scr = WMGetMenuScreen(menu);
	WMMenu *sort, *group;
	WMMenuItem *item;
	Bool folderView = panel->flags.grid;
	int count = panel->flags.rows ? LIST_ZOOMS : GRID_ZOOMS, zoom = panel->flags.rows ? panel->listZoom : panel->gridZoom;
	int i;
	static const char *const sortNames[] = { N_("Name"), N_("Size"), N_("Type"), N_("Modified") };
	static const struct {
		const char *title;
		int group;
	} groups[] = {
		{ N_("None"), GROUP_NONE }, { N_("Name"), GROUP_NAME }, { N_("Size"), GROUP_SIZE },
		{ N_("Type"), GROUP_TYPE }, { N_("Modified"), GROUP_MODIFIED }
	};

	WMRemoveAllMenuItems(menu);
	item = viewEntry(menu, panel, _("Zoom In"), SET_ZOOM, 1, 0, "Ctrl++");
	WMSetMenuItemIconName(menu, item, "zoom-in");
	WMSetMenuItemEnabled(item, folderView && zoom < count - 1);
	item = viewEntry(menu, panel, _("Zoom Out"), SET_ZOOM, 2, 0, "Ctrl+-");
	WMSetMenuItemIconName(menu, item, "zoom-out");
	WMSetMenuItemEnabled(item, folderView && zoom > 0);
	item = viewEntry(menu, panel, _("Normal Size"), SET_ZOOM, 0, 0, "Ctrl+0");
	WMSetMenuItemIconName(menu, item, "zoom-original");
	WMSetMenuItemEnabled(item, folderView);
	WMAddMenuSeparator(menu);

	sort = WMCreateMenu(scr, NULL);
	WMSetMenuShowsIndicators(sort, True);
	for (i = 0; i < COL_COUNT; i++)
		viewEntry(sort, panel, _(sortNames[i]), SET_SORT, i, panel->sortKey == i, NULL);
	WMAddMenuSeparator(sort);
	viewEntry(sort, panel, _("Ascending"), SET_ORDER, 0, !panel->sortDescending, NULL);
	viewEntry(sort, panel, _("Descending"), SET_ORDER, 1, panel->sortDescending, NULL);
	WMAddMenuSeparator(sort);
	viewEntry(sort, panel, _("Folders First"), SET_FOLDERS_FIRST, 0, panel->foldersFirst, NULL);
	item = WMAddMenuSubmenu(menu, _("Sort By"), sort);
	WMSetMenuItemIconName(menu, item, "view-sort");
	WMSetMenuItemEnabled(item, folderView);

	group = WMCreateMenu(scr, NULL);
	WMSetMenuShowsIndicators(group, True);
	for (i = 0; i < (int)(sizeof(groups) / sizeof(groups[0])); i++)
		viewEntry(group, panel, _(groups[i].title), SET_GROUP, groups[i].group, panel->groupBy == groups[i].group, NULL);
	item = WMAddMenuSubmenu(menu, _("Group By"), group);
	WMSetMenuItemIconName(menu, item, "view-group");
	WMSetMenuItemEnabled(item, folderView);
	WMAddMenuSeparator(menu);

	viewEntry(menu, panel, _("Show Hidden Files"), SET_HIDDEN, 0, panel->flags.showAllFiles, "Ctrl+H");
	viewEntry(menu, panel, _("Show Places"), SET_PLACES, 0, panel->placesShown, "F9");
	if (panel->flags.manager)
		viewEntry(menu, panel, _("Show Preview"), SET_PREVIEW, 0, panel->previewShown, "F11");
	item = viewEntry(menu, panel, _("Reload"), SET_RELOAD, 0, 0, "F5");
	WMSetMenuItemIconName(menu, item, "view-refresh");
}

static void popUpViewMenu(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;
	WMView *view = WMWidgetView(w);
	WMPoint at = WMGetViewScreenPosition(view);

	if (panel->viewMenu == NULL) {
		panel->viewMenu = WMCreateMenu(WMWidgetScreen(panel->win), NULL);
		WMSetMenuShowsIndicators(panel->viewMenu, True);
		WMSetMenuFillAction(panel->viewMenu, fillViewMenu, panel);
	}
	WMPopUpMenuFromView(panel->viewMenu, view, at.x, at.y + (int)view->size.height);
}

/* --- keys --------------------------------------------------------------------- */

/*
 * The keys of the panel (those the focused widget did not take):
 *   Ctrl+L the location bar     Ctrl+H hidden files shown or not
 *   Ctrl+1, Ctrl+2, Ctrl+3 the list, the grid, the columns
 *   Ctrl+plus, Ctrl+minus, Ctrl+0 (and Ctrl+wheel) the icons larger, smaller, of the normal size
 *   Alt+Left, Alt+Up, Backspace back: the folder above   Alt+Right forward
 *   Alt+Home the home folder    F5 read again    F9 the places shown or hidden    F3 a file manager's window split in two panes, or one again
 * and, when the entries have the focus (not a text field):
 *   Ctrl+X, Ctrl+C, Ctrl+V cut, copy, paste   F2 rename
 *   Delete to the Trash   Shift+Delete deleted for good   Ctrl+Shift+N new folder
 *   Alt+Return properties   Shift+F10, Menu the menu of the right button
 */
static void editSearch(WMFilePanel *panel);
static void newTab(WMFilePanel *panel, const char *dir);
static void closeTab(WMFilePanel *panel, int i);
static void showTab(WMFilePanel *panel, int i);

static void panelKeys(WMEvent *event, void *data)
{
	WMFilePanel *panel = data;
	unsigned mods = event->state & (ControlMask | Mod1Mask | Mod4Mask | ShiftMask);
	unsigned ks = event->keysym;
	W_View *focused = WMWidgetView(panel->win)->focusedView;
	Bool inText = focused == WMWidgetView(panel->fileField) || focused == WMWidgetView(panel->pathField);

	if (event->type != KeyPress)
		return;
	if (panel->owner || panel->split) {
		/* a split window: the keys are the pane's that has the focus (the first one's, else) */
		W_View *pane = WMWidgetView(panel->content), *v;
		Bool mine = focused == NULL && panel->owner == NULL;

		for (v = focused; v && !mine; v = v->parent)
			mine = v == pane;
		if (!mine)
			return;
	}
	if (ks >= 'A' && ks <= 'Z')
		ks += 'a' - 'A';
	if (mods == 0 && ks == WK_Escape && panel->networkShown && panel->netEditing) {
		/* from any field of it, or the list */
		if (!inText)
			netCancelEdit(panel);
		return;
	}
	if (mods == ControlMask && ks == 'l')
		WMFilePanelEditLocation(panel);
	else if (mods == ControlMask && ks == 'f' && panel->flags.manager)
		editSearch(panel);
	else if (mods == ControlMask && ks == 't' && panel->flags.manager)
		newTab(panel, NULL);
	else if (mods == ControlMask && ks == 'w' && panel->flags.manager)
		closeTab(panel, panel->tab);
	else if ((mods == ControlMask || mods == (ControlMask | ShiftMask)) && (ks == WK_Tab || ks == 0xfe20) &&
		 panel->tabs && WMGetArrayItemCount(panel->tabs) > 1) {	/* Ctrl+Tab, Ctrl+Shift+Tab (ISO_Left_Tab) */
		int n = (int)WMGetArrayItemCount(panel->tabs);

		showTab(panel, (panel->tab + ((mods & ShiftMask) || ks == 0xfe20 ? n - 1 : 1)) % n);
	} else if (mods == ControlMask && (ks == 0xff56 || ks == 0xff55) && panel->tabs &&
		   WMGetArrayItemCount(panel->tabs) > 1) {	/* Ctrl+Page_Down, Ctrl+Page_Up */
		int n = (int)WMGetArrayItemCount(panel->tabs);

		showTab(panel, (panel->tab + (ks == 0xff55 ? n - 1 : 1)) % n);
	}
	else if ((mods & ~ShiftMask) == ControlMask && (ks == '+' || ks == '=' || ks == 0xffab))	/* KP_Add */
		zoomBy(panel, 1);
	else if (mods == ControlMask && (ks == '-' || ks == 0xffad))	/* KP_Subtract */
		zoomBy(panel, -1);
	else if (mods == ControlMask && (ks == '0' || ks == 0xffb0))	/* KP_0 */
		zoomNormal(panel);
	else if (mods == ControlMask && ks >= '1' && ks <= '3')
		WMSetFilePanelView(panel, ks == '1' ? WFPListView : ks == '2' ? WFPGridView : WFPColumnView);
	else if (mods == ControlMask && ks == 'h')
		setShowHidden(panel, !panel->flags.showAllFiles);
	else if (mods == Mod1Mask && (ks == WK_Left || ks == WK_KP_Left))
		travel(panel, True);
	else if (mods == Mod1Mask && (ks == WK_Right || ks == WK_KP_Right))
		travel(panel, False);
	else if (mods == Mod1Mask && (ks == WK_Up || ks == WK_KP_Up))
		goUp(panel);
	else if (mods == Mod1Mask && ks == WK_Home)
		WMSetFilePanelDirectory(panel, wgethomedir());
	else if (mods == 0 && ks == 0xffc2)	/* F5 */
		reloadPanel(panel);
	else if (mods == 0 && ks == 0xffc6)	/* F9 */
		setPlacesShown(panel, !panel->placesShown, True);
	else if (mods == 0 && ks == 0xffc8 && panel->flags.manager)	/* F11 */
		setPreviewShown(panel, !panel->previewShown, True);
	else if (mods == 0 && ks == 0xffc0 && panel->flags.manager)	/* F3 */
		WMSetFilePanelSplit(panel, panel->owner == NULL && panel->split == NULL);
	else if (inText)
		return;
	else if (mods == 0 && ks == WK_BackSpace)
		goUp(panel);
	else if (mods == ControlMask && ks == 'x')
		setClipboard(panel, True);
	else if (mods == ControlMask && ks == 'c')
		setClipboard(panel, False);
	else if (mods == (ControlMask | Mod1Mask) && ks == 'c')
		copyLocation(panel);
	else if (mods == ControlMask && ks == 'v')
		paste(panel);
	else if (mods == ControlMask && ks == 'z')
		undoStep(panel, True);
	else if (mods == (ControlMask | ShiftMask) && ks == 'z')
		undoStep(panel, False);
	else if (mods == (ControlMask | ShiftMask) && ks == 'n')
		newItem(panel, True);
	else if (mods == 0 && ks == 0xffbf)	/* F2 */
		renameChosen(panel);
	else if (mods == 0 && (ks == WK_Delete || ks == WK_KP_Delete))
		trashChosen(panel);
	else if (mods == ShiftMask && (ks == WK_Delete || ks == WK_KP_Delete))
		deleteChosen(panel);
	else if (mods == Mod1Mask && (ks == WK_Return || ks == WK_KP_Enter))
		propertiesOfChosen(panel);
	else if (mods == 0 && (ks == WK_Return || ks == WK_KP_Enter) && panel->flags.manager && !panel->flags.grid)
		openInManager(panel);	/* the column view; the folder view opens by itself (gridKey) */
	else if ((mods == ShiftMask && ks == 0xffc7) || (mods == 0 && ks == WK_Menu)) {	/* Shift+F10 */
		WMView *view = panel->flags.grid ? panel->gridView : focused;

		if (view) {
			WMPoint at = WMGetViewScreenPosition(view);

			popUpContextMenu(panel, view, at.x + MENU_OFFSET, at.y + MENU_OFFSET, False);
		}
	}
}

/* --- buttons ---------------------------------------------------------- */

static void goHome(WMWidget *w, void *data)
{
	(void)w;
	WMSetFilePanelDirectory(data, wgethomedir());
}

static void newFolderClick(WMWidget *w, void *data)
{
	(void)w;
	newItem(data, True);
}

static void buttonClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	if (w == panel->okButton)
		WMFilePanelConfirm(panel);
	else
		WMFilePanelCancel(panel);
}

/* --- construction ----------------------------------------------------- */

static WMButton *iconButton(WMWidget *parent, WMPixmap *image, WMPixmap *alt, int x, int y,
			    const char *balloon)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);

	(void)x;
	(void)y;
	WMSetWidgetPreferredSize(b, TOOL_BUTTON, TOOL_BUTTON);
	WMSetButtonImagePosition(b, WIPImageOnly);
	WMSetButtonImage(b, image);
	WMSetButtonAltImage(b, alt);
	if (balloon)
		WMSetBalloonTextForView(balloon, WMWidgetView(b));
	return b;
}

/*
 * The rows of the panel are boxes (the header, the name, the buttons); this
 * places what shares the body, the place of the files: the column view, or
 * the list or grid under the list's column titles. Called when the body
 * changes size, and when the view changes (a column more, the titles shown).
 */
/* the list's column titles: a line of the panel's font with its padding (shown for the list only), measured
 * each time the body is (another font: another height) */
static WMSize headerPreferred(WMWidget *w)
{
	WMSize size;

	size.width = 1;
	size.height = (unsigned)WMFontHeight(panelFont(WMWidgetScreen(w))) + HEADER_PAD;
	return size;
}

static const WMMeasureProcs headerMeasure = { NULL, headerPreferred, NULL };

static void layout(WMFilePanel *panel)
{
	WMSize size = WMGetViewSize(WMWidgetView(panel->body));
	int columns;

	/* the column view: the columns asked for (two by default, FilePanelColumns), wide
	 * enough for long names; the others are scrolled to */
	columns = WMAX(1, WMIN(panel->visibleColumns, (int)size.width / COLUMN_MIN));
	if (columns != WMGetBrowserMaxVisibleColumns(panel->browser))
		WMSetBrowserMaxVisibleColumns(panel->browser, columns);
	WMRelayoutBox(panel->bodyBox);
	if (panel->flags.grid)
		layoutGrid(panel);
}

static void rememberWindowSize(WMFilePanel *panel);

static void panelResized(void *self, WMNotification *notif)
{
	(void)notif;
	layout(self);
	rememberWindowSize(self);
}

static void destroyPanelWidgets(void *data)
{
	WMFreeFilePanel(data);
}

/* a button of the panel's row as wide as its text and its icon, the row laid out again: a program's own label
 * ("Send", "Select Folder") and the languages differ in length */
static void fitButton(WMFilePanel *panel, WMButton *button)
{
	WMSetWidgetPreferredSize(button, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(button)), 0);
	if (panel->buttonRow)
		WMRelayoutBox(panel->buttonRow);
}

/* the texts of the panel in the language of the session: made, and when it changes */
static void setTexts(WMFilePanel *panel)
{
	WMSetLabelText(panel->nameLabel, _("Name:"));
	WMSetBalloonTextForView(_("Home (Alt+Home)"), WMWidgetView(panel->homeButton));
	WMSetButtonText(panel->emptyTrashButton, _("Empty Trash"));
	WMSetBalloonTextForView(_("Delete everything in the Trash for good"), WMWidgetView(panel->emptyTrashButton));
	/* as wide as its text and its icon: languages differ */
	WMSetWidgetPreferredSize(panel->emptyTrashButton,
				 (unsigned)(WMWidthOfString(WMWidgetScreen(panel->win)->normalFont, _("Empty Trash"), -1) +
					    PLACES_ICON + 3 * WMControlPadding),
				 TOOL_BUTTON);
	WMSetBalloonTextForView(_("View: zoom, sort, group, hidden files"), WMWidgetView(panel->menuButton));
	WMSetBalloonTextForView(_("Icon size (Ctrl+wheel)"), WMWidgetView(panel->zoomSlider));
	WMSetBalloonTextForView(_("Split: two folders side by side, files dragged between them (F3)"),
				WMWidgetView(panel->splitButton));
	WMSetBalloonTextForView(_("New Folder (Ctrl+Shift+N)"), WMWidgetView(panel->newFolderButton));
	WMSetBalloonTextForView(_("Back: the folder above (Alt+Left)"), WMWidgetView(panel->backButton));
	WMSetBalloonTextForView(_("Forward: the folder opened before (Alt+Right)"), WMWidgetView(panel->forwardButton));
	WMSetBalloonTextForView(_("A folder of the path: click to go there; after them, to type a location (Ctrl+L)"),
				WMWidgetView(panel->pathLabel));
	WMSetButtonText(panel->okButton, _("OK"));
	WMSetButtonText(panel->cancelButton, _("Cancel"));
	fitButton(panel, panel->okButton);
	fitButton(panel, panel->cancelButton);
}

static void languageChanged(void *self, WMNotification *n)
{
	WMFilePanel *panel = self;

	(void)n;
	setTexts(panel);
	/* the title given to a run stays until the next one */
	if (!panel->owner && !WMWidgetIsMapped(panel->win))
		WMSetWindowTitle(panel->win, panel->flags.panelType ? _("Save") : _("Open"));
	WMRelayoutWindow(panel->win);	/* the buttons' texts may be longer */
	layout(panel);
}

/*
 * A panel in a window of its own, or (owner) a second pane in the window
 * of a file manager's panel, beside it.
 */
static WMFilePanel *makePanel(WMScreen *scr, const char *name, const char *title, WMFilePanel *owner)
{
	WMFilePanel *panel = wmalloc(sizeof(WMFilePanel));
	WMBox *header, *row;

	panel->flags.canChooseFiles = 1;
	panel->flags.autoCompletion = 1;
	if (owner) {
		panel->owner = owner;
		panel->win = owner->win;
		panel->content = WMCreateColumnBox(owner->panes);
	} else {
		panel->win = WMCreateWindowWithStyle(scr, name, WMTitledWindowMask | WMResizableWindowMask);
		WMResizeWidget(panel->win, PWIDTH, PHEIGHT);
		WMSetWindowMinSize(panel->win, MIN_WIDTH, MIN_HEIGHT);
		WMSetWindowTitle(panel->win, title);
		/* Control+plus, minus and 0 are the icons' (panelKeys), not the window's zoom */
		WMSetWindowZoomEnabled(panel->win, False);
		/* the panes side by side: one, two when a file manager's window is split */
		panel->panes = WMCreateRowBox(panel->win);
		WMSetBoxSpacing(panel->panes, 0);
		WMSetWindowLayout(panel->win, panel->panes);
		panel->content = WMCreateColumnBox(panel->panes);
	}

	/*
	 * Rows: the tool bar (back, forward, home; the location; a new
	 * folder; the views and the menu of the view), a groove, the files
	 * taking the height, an accessory view when the program gives one,
	 * the name (to open or save), then the status of the folder with the
	 * zoom, and Cancel and OK. Measured from their texts: another
	 * language, a larger font, a long OK of the program's ("Upload")
	 * never cut.
	 */
	/* close to the window's edges and to the other pane: the files take the room */
	WMSetBoxBorderWidth(panel->content, WMSmallSpacing);
	WMSetBoxSpacing(panel->content, WMSmallSpacing);
	WMAddBoxWidget(owner ? owner->panes : panel->panes, panel->content, True, True);
	header = panel->toolBar = WMCreateRowBox(panel->content);
	WMSetBoxSpacing(header, WMSmallSpacing);
	{
		static ViewIcon backIcon = { backSVG, 0, NULL }, forwardIcon = { forwardSVG, 0, NULL };
		static ViewIcon homeIcon = { homeSVG, 0, NULL };
		ViewIcon *icons[3] = { &backIcon, &forwardIcon, &homeIcon };
		WMButton **buttons[3] = { &panel->backButton, &panel->forwardButton, &panel->homeButton };
		int i;

		for (i = 0; i < 3; i++) {
			WMPixmap *pix = viewIconPixmap(scr, icons[i]);

			*buttons[i] = iconButton((WMWidget *)header, pix, pix, 0, 0, NULL);
			WMReleasePixmap(pix);
			WMAddBoxWidget(header, *buttons[i], False, False);
		}
		WMSetButtonAction(panel->backButton, navClick, panel);
		WMSetButtonAction(panel->forwardButton, navClick, panel);
		WMSetButtonAction(panel->homeButton, goHome, panel);
	}

	/* the location: the path, or the field that edits it, in the same place */
	panel->pathHolder = WMCreateFrame(header);
	WMSetFrameRelief(panel->pathHolder, WRSunken);
	WMSetWidgetPreferredSize(panel->pathHolder, (unsigned)WMLettersWidth(panelFont(scr), WMFieldLetters / 2),
				 (unsigned)WMAX(TOOL_BUTTON, (int)WMFontHeight(panelFont(scr)) + WMControlPadding));
	WMAddBoxWidget(header, panel->pathHolder, True, True);
	panel->pathLabel = WMCreateDrawingArea((WMWidget *)panel->pathHolder);
	panel->pathHover = -1;
	WMSetViewPaintProc(WMWidgetView(panel->pathLabel), paintPath, panel);
	WMSetViewExpandsToParent(WMWidgetView(panel->pathLabel), 1, 1, 1, 1);
	WMCreateEventHandler(WMWidgetView(panel->pathLabel),
			     ButtonPressMask | KeyPressMask | PointerMotionMask | LeaveWindowMask, swallowKeys, panel);

	/* the location bar: in place of the path while it is edited */
	panel->pathField = WMCreateTextField(panel->pathHolder);
	WMSetTextFieldFont(panel->pathField, panelFont(scr));
	WMSetViewExpandsToParent(WMWidgetView(panel->pathField), 0, 0, 0, 0);
	WMMapWidget(panel->pathLabel);
	WMSetViewNextResponder(WMWidgetView(panel->pathField), WMWidgetView(panel->pathLabel));
	WMAddNotificationObserver(pathEditingEnded, panel, WMTextDidEndEditingNotification, panel->pathField);
	WMAddNotificationObserver(pathTextChanged, panel, WMTextDidChangeNotification, panel->pathField);

	{
		/* New Folder, after the location: the file manager's and the open and save panels' */
		static ViewIcon newFolderIcon = { newFolderSVG, 0, NULL };
		WMPixmap *pix = viewIconPixmap(scr, &newFolderIcon);

		panel->newFolderButton = iconButton((WMWidget *)header, pix, pix, 0, 0, NULL);
		WMReleasePixmap(pix);
		WMSetButtonAction(panel->newFolderButton, newFolderClick, panel);
		WMAddBoxWidget(header, panel->newFolderButton, False, False);
	}
	{
		/* Split, after the location: a file manager's, shown by makeManager */
		static ViewIcon splitIcon = { splitSVG, 0, NULL };
		WMPixmap *pix = viewIconPixmap(scr, &splitIcon);

		panel->splitButton = WMCreateButton(header, WBTOnOff);
		WMSetWidgetPreferredSize(panel->splitButton, TOOL_BUTTON, TOOL_BUTTON);
		WMSetButtonImagePosition(panel->splitButton, WIPImageOnly);
		WMSetButtonImage(panel->splitButton, pix);
		WMSetButtonAltImage(panel->splitButton, pix);
		WMReleasePixmap(pix);
		WMSetButtonAction(panel->splitButton, splitClick, panel);
		WMAddBoxWidget(header, panel->splitButton, False, False);
	}
	/* shown only while a Trash is viewed (showTrashButton) */
	panel->emptyTrashButton = WMCreateButton(header, WBTMomentaryPush);
	WMSetButtonImagePosition(panel->emptyTrashButton, WIPLeft);
	WMSetButtonAction(panel->emptyTrashButton, emptyTrashClick, panel);
	WMAddBoxWidget(header, panel->emptyTrashButton, False, False);
	{
		static ViewIcon listIcon = { listViewSVG, 0, NULL }, gridIcon = { gridViewSVG, 0, NULL };
		static ViewIcon columnsIcon = { columnsViewSVG, 0, NULL }, menuIcon = { menuSVG, 0, NULL };
		ViewIcon *icons[3] = { &listIcon, &gridIcon, &columnsIcon };
		WMPixmap *pix;
		int i;

		for (i = 0; i < 3; i++)
			panel->viewPixmaps[i] = viewIconPixmap(scr, icons[i]);
		panel->viewButton = iconButton((WMWidget *)header, panel->viewPixmaps[0], panel->viewPixmaps[0], 0, 0, NULL);
		WMSetWidgetPreferredSize(panel->viewButton, VIEW_BUTTON, VIEW_BUTTON);
		WMSetButtonAction(panel->viewButton, viewButtonClick, panel);
		WMAddBoxWidget(header, panel->viewButton, False, False);
		pix = viewIconPixmap(scr, &menuIcon);
		panel->menuButton = iconButton((WMWidget *)header, pix, pix, 0, 0, NULL);
		WMReleasePixmap(pix);
		WMSetButtonAction(panel->menuButton, popUpViewMenu, panel);
		WMAddBoxWidget(header, panel->menuButton, False, False);
	}
	WMAddBoxWidget(panel->content, header, False, True);

	panel->line = WMCreateFrame(panel->content);
	WMSetFrameRelief(panel->line, WRGroove);
	WMResizeWidget(panel->line, 2, 2);
	WMMapWidget(panel->line);
	WMAddBoxSubview(panel->content, WMWidgetView(panel->line), False, True, 2, 2, 0);

	/* the tabs: a file manager's, shown once there are two (Ctrl+T) */
	panel->tabBar = WMCreateDrawingArea((WMWidget *)panel->content);
	panel->tabHover = -1;
	WMSetViewPaintProc(WMWidgetView(panel->tabBar), paintTabs, panel);
	WMSetWidgetPreferredSize(panel->tabBar, 1, (unsigned)WMFontHeight(panelFont(scr)) + 2 * TAB_PAD);
	WMCreateEventHandler(WMWidgetView(panel->tabBar), ButtonPressMask | PointerMotionMask | LeaveWindowMask, tabEvents, panel);
	WMAddBoxWidget(panel->content, panel->tabBar, False, True);

	/* the files: placed inside by layout(), as the view asks */
	/* the places at the left of the files (a file manager's: shown by makeManager) */
	panel->mainRow = WMCreateRowBox(panel->content);
	WMSetBoxSpacing(panel->mainRow, 0);
	panel->placesArea = WMCreateDrawingArea((WMWidget *)panel->mainRow);
	WMSetWidgetPreferredSize(panel->placesArea, PLACES_W, BODY_MIN_H);
	WMSetViewPaintProc(WMWidgetView(panel->placesArea), paintPlaces, panel);
	WMCreateEventHandler(WMWidgetView(panel->placesArea), ButtonPressMask, placesEvents, panel);
	WMWidgetView(panel->placesArea)->flags.handlesWheel = 1;
	acceptPlaceDrops(WMWidgetView(panel->placesArea));
	WMWidgetView(panel->placesArea)->scrollBy = touchPlaces;
	WMWidgetView(panel->placesArea)->scrollData = panel;
	{
		panel->placesScroller = WMCreateScroller(panel->placesArea);
		W_SetScrollerShown(panel->placesScroller, W_SCROLLERS_OVERLAY(scr), PLACES_SCROLLER_W);
		WMSetScrollerAction(panel->placesScroller, placesScrolled, panel);
		WMAddNotificationObserver(placesScrollerChanged, panel, WMScrollerDefaultsDidChangeNotification, scr);
		WMMapWidget(panel->placesScroller);
		WMSetViewNotifySizeChanges(WMWidgetView(panel->placesArea), True);
		WMAddNotificationObserver(placesResized, panel, WMViewSizeDidChangeNotification,
					  WMWidgetView(panel->placesArea));
	}
	panel->placeTarget = -1;
	WMAddBoxWidget(panel->mainRow, panel->placesArea, False, True);
	panel->placesW = PLACES_W;
	{
		/* between the places and the files: dragged, the places wider or narrower */
		WMView *dv;

		panel->placesDivider = WMCreateDrawingArea((WMWidget *)panel->mainRow);
		dv = WMWidgetView(panel->placesDivider);
		WMSetWidgetPreferredSize(panel->placesDivider, DIVIDER_W, 1);
		WMSetViewPaintProc(dv, paintPlacesDivider, panel);
		W_SetViewCursor(dv, WCResizeH);
		WMCreateEventHandler(dv, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, placesDividerEvents, panel);
		WMAddBoxWidget(panel->mainRow, panel->placesDivider, False, True);
	}
	panel->body = WMCreateFrame(panel->mainRow);
	WMSetFrameRelief(panel->body, WRFlat);
	WMSetWidgetPreferredSize(panel->body, BODY_MIN_W, 2 * BODY_MIN_H);
	WMSetViewNotifySizeChanges(WMWidgetView(panel->body), True);
	WMAddBoxWidget(panel->mainRow, panel->body, True, True);
	/* the preview: a file manager's, shown by makeManager when it was the last time (F11) */
	panel->previewArea = WMCreateDrawingArea((WMWidget *)panel->mainRow);
	WMSetViewPaintProc(WMWidgetView(panel->previewArea), paintPreview, panel);
	WMSetWidgetPreferredSize(panel->previewArea, PREVIEW_W, BODY_MIN_H);
	WMAddBoxWidget(panel->mainRow, panel->previewArea, False, True);
	WMAddBoxWidget(panel->content, panel->mainRow, True, True);
	panel->accessoryRow = WMCreateRowBox(panel->content);
	WMAddBoxSpace(panel->accessoryRow, 0, True);
	WMAddBoxWidget(panel->content, panel->accessoryRow, False, True);

	panel->browser = WMCreateBrowser(panel->body);
	panel->delegate.data = panel;
	panel->delegate.createRowsForColumn = fillColumn;
	panel->delegate.titleOfColumn = columnTitle;
	WMSetBrowserDelegate(panel->browser, &panel->delegate);
	WMSetBrowserAction(panel->browser, browserClick, panel);
	WMSetBrowserDoubleAction(panel->browser, browserDoubleClick, panel);
	{
		WMFont *bold = WMBoldSystemFontOfSize(scr, WMFontPixelSize(panelFont(scr)));

		WMSetBrowserTitleFont(panel->browser, bold);
		if (bold)
			WMReleaseFont(bold);
	}

	panel->gridScroll = WMCreateScrollView(panel->body);
	WMSetScrollViewRelief(panel->gridScroll, WRSunken);
	WMSetScrollViewHasVerticalScroller(panel->gridScroll, True);
	panel->gridView = WMCreateView(WMWidgetView(panel->gridScroll), NULL);
	WMSetViewPaintProc(panel->gridView, paintGrid, panel);
	panel->gridView->flags.acceptsFocus = 1;
	panel->gridView->flags.handlesWheel = 1;	/* Control+wheel zooms (gridEvents) */
	WMCreateEventHandler(panel->gridView, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask | KeyPressMask,
			     gridEvents, panel);
	WMSetViewDraggable(panel->gridView, &fileDragProcs, NULL);
	acceptDrops(panel->gridView);
	panel->pressIndex = -1;
	panel->anchor = -1;

	/* the list's column titles, the grips on their borders */
	/* the body: a column, the titles (shown for the list) over the files; the column view instead */
	panel->bodyBox = WMCreateColumnBox(panel->body);
	WMSetBoxSpacing(panel->bodyBox, 0);
	WMSetViewExpandsToParent(WMWidgetView(panel->bodyBox), 0, 0, 0, 0);
	WMMapWidget(panel->bodyBox);
	panel->headerArea = WMCreateDrawingArea((WMWidget *)panel->bodyBox);
	panel->header = WMWidgetView(panel->headerArea);
	WMSetWidgetMeasureProcs(panel->headerArea, &headerMeasure);
	WMSetViewPaintProc(panel->header, paintHeader, panel);
	WMCreateEventHandler(panel->header, ButtonPressMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask,
			     headerEvents, panel);
	panel->headerHover = -1;
	{
		WMFont *font = panelFont(scr);
		int i;

		for (i = 0; i < COL_COUNT - 1; i++) {
			panel->grips[i] = WMCreateView(panel->header, NULL);
			panel->grips[i]->flags.transparent = 1;
			W_SetViewCursor(panel->grips[i], WCResizeH);
			WMCreateEventHandler(panel->grips[i], ButtonPressMask | ButtonReleaseMask | ButtonMotionMask,
					     gripEvents, panel);
			W_MapView(panel->grips[i]);
		}
		panel->colW[COL_SIZE] = WMAX(SIZE_COL_MIN, WMWidthOfString(font, "999.9 MB", 8) + 2 * CELL_PAD + COL_SLACK);
		panel->colW[COL_TYPE] = WMAX(TYPE_COL_MIN, WMWidthOfString(font, "Document", 8) + 2 * CELL_PAD + COL_SLACK);
		panel->colW[COL_MODIFIED] = WMWidthOfString(font, "0000-00-00 00:00", 16) + 2 * CELL_PAD + SORT_ARROW;
	}
	WMAddBoxWidget(panel->bodyBox, panel->headerArea, False, True);
	WMSetWidgetPreferredSize(panel->gridScroll, BODY_MIN_W, BODY_MIN_H);
	WMSetWidgetPreferredSize(panel->browser, BODY_MIN_W, BODY_MIN_H);
	WMAddBoxWidget(panel->bodyBox, panel->gridScroll, True, True);
	WMAddBoxWidget(panel->bodyBox, panel->browser, True, True);
	panel->dragGrip = -1;
	panel->sortKey = COL_NAME;
	panel->foldersFirst = True;
	panel->gridZoom = GRID_ZOOM_NORMAL;
	panel->listZoom = LIST_ZOOM_NORMAL;
	panel->flags.grid = 1;
	panel->flags.rows = 1;
	{
		/* the view and the columns of the column view, from the defaults (WMGLOBAL) */
		WMUserDefaults *ud = WMGetStandardUserDefaults();
		const char *view = ud ? WMGetUDStringForKey(ud, "FilePanelView") : NULL;
		int columns = ud ? WMGetUDIntegerForKey(ud, "FilePanelColumns") : 0;

		panel->visibleColumns = columns > 0 ? WMIN(MAX_COLUMNS, columns) : 2;
		if (view && strcasecmp(view, "grid") == 0)
			panel->flags.rows = 0;
		else if (view && strcasecmp(view, "columns") == 0)
			panel->flags.grid = 0;
	}
	WMSetScrollViewContentView(panel->gridScroll, panel->gridView);
	panel->gridSelected = -1;

	row = panel->nameRow = WMCreateRowBox(panel->content);
	panel->nameLabel = WMCreateLabel(row);
	WMSetLabelFont(panel->nameLabel, panelFont(scr));
	WMAddBoxWidget(row, panel->nameLabel, False, False);
	panel->fileField = WMCreateTextField(row);
	WMSetTextFieldFont(panel->fileField, panelFont(scr));
	WMAddNotificationObserver(textChanged, panel, WMTextDidChangeNotification, panel->fileField);
	WMAddBoxWidget(row, panel->fileField, True, True);
	WMAddBoxWidget(panel->content, row, False, True);

	/* what the folder has (what is chosen), the zoom; Cancel and OK at the right */
	row = panel->buttonRow = WMCreateRowBox(panel->content);
	WMSetBoxSpacing(row, WMSmallSpacing);
	panel->statusLabel = WMCreateLabel(row);
	WMSetLabelFont(panel->statusLabel, scr->normalFont);
	WMSetLabelTextColor(panel->statusLabel, scr->text);
	/* a line of text and little more: the status takes no room from the files */
	WMSetWidgetPreferredSize(panel->statusLabel, 1, (unsigned)WMFontHeight(scr->normalFont) + 2 * WMTightSpacing);
	WMAddBoxWidget(row, panel->statusLabel, True, True);
	WMSetViewNotifySizeChanges(WMWidgetView(panel->statusLabel), True);
	WMAddNotificationObserver(statusResized, panel, WMViewSizeDidChangeNotification, WMWidgetView(panel->statusLabel));
	panel->zoomSlider = WMCreateSlider(row);
	WMSetSliderMinValue(panel->zoomSlider, 0);
	WMSetSliderContinuous(panel->zoomSlider, True);
	WMSetSliderAction(panel->zoomSlider, zoomSliderMoved, panel);
	WMSetWidgetPreferredSize(panel->zoomSlider, ZOOM_SLIDER_W, ZOOM_SLIDER_H);
	WMAddBoxWidget(row, panel->zoomSlider, False, False);

	panel->okButton = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(panel->okButton, panelFont(scr));
	WMSetButtonImageDefault(panel->okButton);
	WMSetButtonImagePosition(panel->okButton, WIPRight);
	WMSetButtonAction(panel->okButton, buttonClick, panel);
	WMSetButtonKeyEquivalent(panel->okButton, WK_Return, 0);

	panel->cancelButton = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonFont(panel->cancelButton, panelFont(scr));
	WMSetButtonAction(panel->cancelButton, buttonClick, panel);
	WMSetButtonKeyEquivalent(panel->cancelButton, WK_Escape, 0);
	WMAddBoxWidget(row, panel->cancelButton, False, False);
	WMAddBoxWidget(row, panel->okButton, False, False);
	WMAddBoxWidget(panel->content, row, False, True);

	setTexts(panel);
	WMRelayoutWindow(panel->win);
	layout(panel);
	WMAddNotificationObserver(panelResized, panel, WMViewSizeDidChangeNotification,
				  WMWidgetView(panel->body));
	WMAddNotificationObserver(languageChanged, panel, WMLanguageDidChangeNotification, NULL);

	WMCreateEventHandler(WMWidgetView(panel->win), KeyPressMask, panelKeys, panel);
	registerPanel(panel);

	if (owner) {
		WMRealizeWidget(panel->content);
		WMMapWidget(panel->content);
		WMMapSubwidgets(panel->content);
	} else {
		WMRealizeWidget(panel->win);
		WMMapSubwidgets(panel->win);
	}
	WMMapSubwidgets(panel->body);	/* the view shown is chosen by showViewMode */
	setPlacesShown(panel, False, False);	/* an open or save panel's: none (a file manager shows them) */
	WMUnmapWidget(panel->pathField);
	WMUnmapWidget(panel->splitButton);	/* an open or save panel's: none */
	WMUnmapWidget(panel->tabBar);
	W_UnmapView(WMWidgetView(panel->previewArea));
	showViewMode(panel);
	focusFiles(panel);
	WMLoadBrowserColumnZero(panel->browser);
	showDirectory(panel);
	W_AddScreenCleanup(scr, destroyPanelWidgets, panel);
	return panel;
}

static WMFilePanel *makeFilePanel(WMScreen *scr, const char *name, const char *title)
{
	return makePanel(scr, name, title, NULL);
}

WMOpenPanel *WMGetOpenPanel(WMScreen *scr)
{
	if (scr->sharedOpenPanel == NULL) {
		WMFilePanel *panel = makeFilePanel(scr, "openFilePanel", _("Open"));

		panel->flags.fileMustExist = 1;
		panel->flags.panelType = 0;
		scr->sharedOpenPanel = panel;
	}
	return scr->sharedOpenPanel;
}

WMSavePanel *WMGetSavePanel(WMScreen *scr)
{
	if (scr->sharedSavePanel == NULL) {
		WMFilePanel *panel = makeFilePanel(scr, "saveFilePanel", _("Save"));

		panel->flags.fileMustExist = 0;
		panel->flags.panelType = 1;
		scr->sharedSavePanel = panel;
	}
	return scr->sharedSavePanel;
}

void WMFreeFilePanel(WMFilePanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);

	if (panel->templates)
		WMFreeArray(panel->templates);
	if (panel->actions)
		WMFreeArray(panel->actions);
	wfree(panel->pendingTemplate);
	wfree(panel->proposedName);
	if (scr->sharedOpenPanel == panel)
		scr->sharedOpenPanel = NULL;
	if (scr->sharedSavePanel == panel)
		scr->sharedSavePanel = NULL;
	if (panel->split)
		WMFreeFilePanel(panel->split);	/* its pane first: in this window */
	W_RemoveScreenCleanup(scr, panel);
	WMRemoveNotificationObserver(panel);
	/* the Network page: the network no longer looked at, before its widgets go */
	netStop(panel);
	wfree(panel->netEditing);
	panel->netEditing = NULL;
	panel->networkShown = False;
	wfree(panel->openingServer);
	panel->openingServer = NULL;
	if (panel->netServers)
		WMFreeArray(panel->netServers);
	panel->netServers = NULL;
	if (panel->owner) {
		/* a pane: its place in the window given back to the other */
		WMDeleteEventHandler(WMWidgetView(panel->win), KeyPressMask, panelKeys, panel);
		panel->owner->split = NULL;
		WMRemoveBoxSubview(panel->owner->panes, WMWidgetView(panel->content));
		WMDestroyWidget(panel->content);
	} else {
		WMUnmapWidget(panel->win);
		WMDestroyWidget(panel->win);
	}
	if (panel->gridEntries)
		WMFreeArray(panel->gridEntries);
	{
		int i;

		for (i = 0; i < READ_CACHE; i++)
			if (readFolders[i].panel == panel)
				forgetRead(&readFolders[i]);
	}
	W_ThumbnailsForget(panel);
	W_DevicesForget(panel);
	wfree(panel->chosenDevice);
	wfree(panel->chosenAt);
	if (panel->tabs)
		WMFreeArray(panel->tabs);
	wfree(panel->filter);
	wfree(panel->browserPath);
	wfree(panel->pathShown);
	wfree(panel->statusBefore);
	wfree(panel->statusName);
	wfree(panel->statusAfter);
	leaveVirtual(panel);
	wfree(panel->previewPath);
	wfree(panel->previewText);
	if (panel->previewImage)
		WMReleasePixmap(panel->previewImage);
	W_UnwatchFolder(panel->watch);
	stopRemoteWatch(panel);
	stopOpening(panel);
	dropListing(panel);
	if (panel->listingComing)
		WMFreeArray(panel->listingComing);
	wfree(panel->watchDir);
	if (panel->changedHandler)
		WMDeleteIdleHandler(panel->changedHandler);
	if (panel->countHandler)
		WMDeleteIdleHandler(panel->countHandler);
	if (panel->statHandler)
		WMDeleteIdleHandler(panel->statHandler);
	wfree(panel->gridDir);
	wfree(panel->trail);
	wfree(panel->pathTyped);
	wfree(panel->pathCompletion);
	if (panel->pathTabHandler)
		WMDeleteIdleHandler(panel->pathTabHandler);
	if (panel->netMenu)
		WMDestroyMenu(panel->netMenu);
	if (panel->menu)
		WMDestroyMenu(panel->menu);
	if (panel->viewMenu)
		WMDestroyMenu(panel->viewMenu);
	if (panel->dropMenu)
		WMDestroyMenu(panel->dropMenu);
	{
		int i;

		for (i = 0; i < 3; i++)
			if (panel->viewPixmaps[i])
				WMReleasePixmap(panel->viewPixmaps[i]);
	}
	if (panel->dropHandler)
		WMDeleteIdleHandler(panel->dropHandler);
	if (panel->zoomHandler)
		WMDeleteIdleHandler(panel->zoomHandler);
	if (panel->dropPaths)
		WMFreeArray(panel->dropPaths);
	wfree(panel->dropDir);
	wfree(panel->lines);
	wfree(panel->groups);
	wfree(panel->bandBefore);
	wfree(panel->viewDir);
	freePlaces(panel);
	if (panel->placesMenu)
		WMDestroyMenu(panel->placesMenu);
	if (panel->pendingHandler)
		WMDeleteIdleHandler(panel->pendingHandler);
	unregisterPanel(panel);	/* no drag of its lists, no drop on them any more */
	if (panel->fileTypes) {
		int i;

		for (i = 0; panel->fileTypes[i]; i++)
			wfree(panel->fileTypes[i]);
		wfree(panel->fileTypes);
	}
	wfree(panel);
}

void WMSetFilePanelCanChooseDirectories(WMFilePanel *panel, Bool flag)
{
	panel->flags.canChooseDirectories = flag ? 1 : 0;
}

void WMSetFilePanelCanChooseFiles(WMFilePanel *panel, Bool flag)
{
	panel->flags.canChooseFiles = flag ? 1 : 0;
}

void WMSetFilePanelAutoCompletion(WMFilePanel *panel, Bool flag)
{
	panel->flags.autoCompletion = flag ? 1 : 0;
}

/* a path from base (when relative), from the root and without "." or ".."
 * in it: the browser only knows paths like that */
static char *normalizePath(const char *base, const char *path)
{
	char *out, *copy, *seg, *next;
	size_t len;

	copy = path[0] == '/' ? wstrdup(path) : wstrprintf("%s/%s", base, path);
	out = wmalloc(strlen(copy) + 2);
	len = 0;
	for (seg = copy; seg; seg = next) {
		next = strchr(seg, '/');
		if (next)
			*next++ = 0;
		if (*seg == 0 || strcmp(seg, ".") == 0)
			continue;
		if (strcmp(seg, "..") == 0) {
			while (len > 0 && out[len - 1] != '/')
				len--;
			if (len > 0)
				len--;
			continue;
		}
		out[len++] = '/';
		strcpy(out + len, seg);
		len += strlen(seg);
	}
	if (len == 0)
		out[len++] = '/';
	out[len] = 0;
	wfree(copy);
	return out;
}

/* a relative path from the current directory of the program */
static char *absolutePath(const char *path)
{
	char cwd[4096];

	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return wstrdup(path);
	return normalizePath(cwd, path);
}

/* a folder or file whose name starts with a dot on the way */
static Bool hasHiddenPart(const char *path)
{
	const char *p;

	for (p = path; (p = strchr(p, '/')) != NULL; p++)
		if (p[1] == '.' && p[2] != 0 && p[2] != '/' && !(p[2] == '.' && (p[3] == 0 || p[3] == '/')))
			return True;
	return False;
}

static void leaveVirtual(WMFilePanel *panel);

/*
 * The folder view at dir, of a server, by its listing: the columns, hidden,
 * go there when they are shown (they would read all the folders above it)
 */
static void setDirectory(WMFilePanel *panel, const char *dir)
{
	leaveVirtual(panel);
	panel->flags.throughHidden = hasHiddenPart(dir);
	wfree(panel->browserPath);
	panel->browserPath = wstrdup(dir);
	clearName(panel);
	loadGrid(panel, dir);
	showDirectory(panel);
	layout(panel);
}

void WMSetFilePanelDirectory(WMFilePanel *panel, const char *path)
{
	char *expanded = wexpandpath(path ? path : "/");
	char *rest;

	stopOpening(panel);
	leaveVirtual(panel);	/* a folder now */
	if (expanded[0] != '/') {
		char *absolute = absolutePath(expanded);

		wfree(expanded);
		expanded = absolute;
	}
	/* a hidden folder gone to (typed in the location bar): its entries shown, hidden ones too */
	panel->flags.throughHidden = hasHiddenPart(expanded);
	rest = WMSetBrowserPath(panel->browser, expanded);
	if (rest)
		wwarning("file panel: could not open %s", expanded);
	clearName(panel);
	if (panel->flags.grid)
		syncGridFromBrowser(panel);
	showDirectory(panel);
	layout(panel);
	wfree(expanded);
}

void WMSetFilePanelFileName(WMFilePanel *panel, const char *name)
{
	WMSetTextFieldText(panel->fileField, name);
}

/* the full path the panel would return right now */
static char *selectedPath(WMFilePanel *panel)
{
	char *name = WMGetTextFieldText(panel->fileField), *dir, *path;

	if (name[0] == '/') {
		path = name;
		return path;
	}
	if (name[0] == '~') {
		path = wexpandpath(name);
		wfree(name);
		return path;
	}
	if (panel->flags.grid && panel->gridDir) {
		/* the folder view: a name is of the folder viewed, none is that folder */
		dir = wstrdup(panel->gridDir);
		path = *name ? joinPath(dir, name) : wstrdup(dir);
		wfree(dir);
		wfree(name);
		return path;
	}
	dir = currentDirectory(panel);
	if (*name == 0) {
		wfree(name);
		return dir;
	}
	{
		/* the typed name replaces a selected folder (its column, empty, after it) or file */
		int col = WMGetBrowserNumberOfColumns(panel->browser) - 1;
		WMListItem *item = WMGetBrowserSelectedItemInColumn(panel->browser, col);

		if (item == NULL && col > 0)
			item = WMGetBrowserSelectedItemInColumn(panel->browser, col - 1);

		/* (a name kept is of the folder viewed, even one called the same) */
		if (item && item->isBranch && !keepsName(panel) && strcmp(item->text, name) == 0) {
			char *slash = strrchr(dir, '/');

			if (slash == dir)
				slash[1] = 0;
			else if (slash)
				*slash = 0;
		}
	}
	path = wstrprintf("%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
	wfree(dir);
	wfree(name);
	return path;
}

char *WMGetFilePanelFileName(WMFilePanel *panel)
{
	return selectedPath(panel);
}

void WMSetFilePanelAllowsMultipleSelection(WMFilePanel *panel, Bool flag)
{
	panel->flags.multiple = flag ? 1 : 0;
	WMSetBrowserAllowMultipleSelection(panel->browser, flag);
}

/* several rows selected in the last column (Shift or Control clicks): their paths, else NULL */
static WMArray *selectedRows(WMFilePanel *panel)
{
	int col = WMGetBrowserSelectedColumn(panel->browser);
	WMList *list;
	WMArray *items;

	if (panel->flags.multiple && panel->flags.grid) {
		WMArray *paths;

		if (markedCount(panel) < 2)
			return NULL;
		paths = chosenPaths(panel);
		return paths;
	}
	if (!panel->flags.multiple || col < 0 || (list = WMGetBrowserListInColumn(panel->browser, col)) == NULL)
		return NULL;
	items = WMGetListSelectedItems(list);
	if (items == NULL || WMGetArrayItemCount(items) < 2)
		return NULL;
	return WMGetBrowserPaths(panel->browser);
}

WMArray *WMGetFilePanelFileNames(WMFilePanel *panel)
{
	WMArray *paths = selectedRows(panel);

	if (paths == NULL) {
		paths = WMCreateArrayWithDestructor(1, wfree);
		WMAddToArray(paths, selectedPath(panel));
	}
	return paths;
}

/* a path the panel may give: an open panel's must exist and be of a kind it takes */
static Bool acceptable(WMFilePanel *panel, const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return False;
	if (S_ISDIR(st.st_mode))
		return panel->flags.canChooseDirectories;
	return panel->flags.canChooseFiles && hasAllowedType(panel, path);
}

/* a file manager's window: one folder chosen is gone into, else what is chosen opened */
static void openInManager(WMFilePanel *panel)
{
	WMArray *paths = chosenPaths(panel);

	if (WMGetArrayItemCount(paths) == 1 && isDirectory(WMGetFromArray(paths, 0)))
		WMSetFilePanelDirectory(panel, WMGetFromArray(paths, 0));
	else if (WMGetArrayItemCount(paths) > 0 && panel->openProc)
		panel->openProc(panel, paths, panel->openData);
	WMFreeArray(paths);
}

void WMFilePanelConfirm(WMFilePanel *panel)
{
	WMArray *several;
	char *path;
	struct stat st;
	Bool exists, ok = True;

	if (panel->flags.manager) {
		openInManager(panel);
		return;
	}
	several = selectedRows(panel);
	path = selectedPath(panel);
	exists = stat(path, &st) == 0;
	if (several == NULL && exists && !S_ISDIR(st.st_mode) && panel->flags.canChooseDirectories
	    && !panel->flags.canChooseFiles) {
		/* a panel that chooses a folder, with a file selected (a folder of comics, one of them clicked):
		 * the folder shown is the one chosen, not nothing at all */
		WMSetTextFieldText(panel->fileField, "");
		wfree(path);
		path = selectedPath(panel);
		exists = stat(path, &st) == 0;
	}

	if (several) {
		WMArrayIterator iter;
		char *one;

		WM_ITERATE_ARRAY(several, one, iter)
			if (!acceptable(panel, one))
				ok = False;
		WMFreeArray(several);
	} else if (panel->flags.fileMustExist) {
		ok = exists && acceptable(panel, path);
	} else if (exists && S_ISDIR(st.st_mode) && !panel->flags.canChooseDirectories) {
		/* a directory typed in a save panel: go into it, the name there the one proposed */
		WMSetFilePanelDirectory(panel, path);
		WMSetTextFieldText(panel->fileField, panel->proposedName);
		ok = False;
	}
	wfree(path);
	if (!ok) {
		WMBell(WMWidgetScreen(panel->win));
		return;
	}
	panel->flags.canceled = 0;
	panel->flags.done = 1;
	WMBreakModalLoop(WMWidgetScreen(panel->win));
}

void WMSetFilePanelOKButtonText(WMFilePanel *panel, const char *text)
{
	WMSetButtonText(panel->okButton, text && *text ? text : _("OK"));
	fitButton(panel, panel->okButton);
}

void WMFilePanelCancel(WMFilePanel *panel)
{
	panel->flags.canceled = 1;
	panel->flags.done = 1;
	WMBreakModalLoop(WMWidgetScreen(panel->win));
}

static void closeWindow(WMWidget *w, void *data)
{
	(void)w;
	WMFilePanelCancel(data);
}

int WMRunModalFilePanelForDirectory(WMFilePanel *panel, WMWindow *owner, const char *path,
				    const char *name, char **fileTypes)
{
	WMScreen *scr = WMWidgetScreen(panel->win);
	int i;

	if (panel->fileTypes) {
		for (i = 0; panel->fileTypes[i]; i++)
			wfree(panel->fileTypes[i]);
		wfree(panel->fileTypes);
		panel->fileTypes = NULL;
	}
	if (fileTypes) {
		for (i = 0; fileTypes[i]; i++)
			;
		panel->fileTypes = wmalloc(sizeof(char *) * (size_t)(i + 1));
		for (i = 0; fileTypes[i]; i++)
			panel->fileTypes[i] = wstrdup(fileTypes[i]);
	}
	WMChangePanelOwner(panel->win, owner);
	WMSetWindowCloseAction(panel->win, closeWindow, panel);
	endPathEditing(panel);
	WMSetFilePanelDirectory(panel, path ? path : wgethomedir());
	clearHistory(panel);
	/* the panel is shared: none of the run before */
	wfree(panel->proposedName);
	panel->proposedName = name ? wstrdup(name) : NULL;
	WMSetTextFieldText(panel->fileField, name);
	panel->flags.done = 0;
	panel->flags.canceled = 1;
	WMMapWidget(panel->win);
	focusFiles(panel);
	WMRunModalLoop(scr, WMWidgetView(panel->win));
	WMUnmapWidget(panel->win);
	return panel->flags.done && !panel->flags.canceled;
}

void WMSetFilePanelAccessoryView(WMFilePanel *panel, WMView *view)
{
	WMView *wview = WMWidgetView(panel->win);

	if (panel->accessoryView)
		WMDestroyView(panel->accessoryView);
	panel->accessoryView = view;
	if (view == NULL)
		return;
	/* above the name field, centered; the panel grows to make room */
	W_ReparentView(view, WMWidgetView(panel->accessoryRow), 0, 0);
	WMResizeWidget(panel->win, wview->size.width, wview->size.height + view->size.height + WMCompactSpacing);
	WMAddBoxSubview(panel->accessoryRow, view, False, False, (int)view->size.width, 0, 0);
	WMAddBoxSpace(panel->accessoryRow, 0, True);
	W_MapView(view);
	WMRelayoutWindow(panel->win);
	layout(panel);
}

WMView *WMGetFilePanelAccessoryView(WMFilePanel *panel)
{
	return panel->accessoryView;
}

WMWindow *WMGetFilePanelWindow(WMFilePanel *panel)
{
	return panel->win;
}

/* a file manager's panel (or its second pane): no name to type, nothing to confirm or cancel */
static void makeManager(WMFilePanel *panel, WMFilePanelOpenProc *open, void *data)
{
	panel->flags.manager = 1;
	panel->flags.fileMustExist = 1;
	panel->flags.multiple = 1;
	panel->flags.canChooseDirectories = 1;
	panel->openProc = open;
	panel->openData = data;
	/* the files take their place */
	WMRemoveBoxSubview(panel->content, WMWidgetView(panel->nameRow));
	WMUnmapWidget(panel->nameRow);
	WMRemoveBoxSubview(panel->buttonRow, WMWidgetView(panel->okButton));
	WMRemoveBoxSubview(panel->buttonRow, WMWidgetView(panel->cancelButton));
	WMUnmapWidget(panel->okButton);
	WMUnmapWidget(panel->cancelButton);
	{
		/* the places, unless hidden the last time (F9) */
		WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);
		const char *v = d ? getString(d, "Places") : NULL;

		WMReleasePropList(dk);
		/* a second pane beside the first: its places are the first one's */
		setPlacesShown(panel, panel->owner == NULL && (v == NULL || strcasecmp(v, "NO") != 0), False);
		v = d ? getString(d, "Preview") : NULL;
		setPreviewShown(panel, v != NULL && strcasecmp(v, "YES") == 0, False);
	}
	/* the devices in the sidebar, as they come and go */
	W_DevicesWatch(devicesChanged, NULL);
	/* and the window can be split in two panes */
	WMMapWidget(panel->splitButton);
	WMSetButtonSelected(panel->splitButton, panel->owner != NULL);
	WMRelayoutWindow(panel->win);
	layout(panel);
}

WMFilePanel *WMCreateFileManagerPanel(WMScreen *scr, WMFilePanelOpenProc *open, void *data)
{
	WMFilePanel *panel = makeFilePanel(scr, "fileManager", _("Files"));

	makeManager(panel, open, data);
	{
		/* the size the last window had */
		WMPropList *dk = WMCreatePLString(VIEWS_DEFAULT), *d = WMGetFromPLDictionary(views(), dk);
		const char *w = d ? getString(d, "WindowWidth") : NULL, *h = d ? getString(d, "WindowHeight") : NULL;

		WMReleasePropList(dk);
		if (w && h && atoi(w) >= MIN_WIDTH && atoi(h) >= MIN_HEIGHT)
			WMResizeWidget(panel->win, (unsigned)atoi(w), (unsigned)atoi(h));
	}
	/* the widths the columns and the places had */
	panel->colW[COL_SIZE] = WMAX(colMin(panel, COL_SIZE), defaultInt("SizeColumnWidth", panel->colW[COL_SIZE]));
	panel->colW[COL_TYPE] = WMAX(colMin(panel, COL_TYPE), defaultInt("TypeColumnWidth", panel->colW[COL_TYPE]));
	panel->colW[COL_MODIFIED] = WMAX(colMin(panel, COL_MODIFIED),
					 defaultInt("ModifiedColumnWidth", panel->colW[COL_MODIFIED]));
	panel->placesW = WMAX(PLACES_MIN_W, WMIN(PLACES_MAX_W, defaultInt("PlacesWidth", PLACES_W)));
	setPlacesShown(panel, panel->placesShown, False);
	layout(panel);
	return panel;
}

/* the first pane as wide as its share of the panes says, each at least PANE_MIN while there is room */
static void applySplit(WMFilePanel *main)
{
	WMSize size = WMGetViewSize(WMWidgetView(main->panes));
	int room = (int)size.width - DIVIDER_W, least, w;

	if (main->split == NULL || room <= 0)
		return;
	least = WMIN(PANE_MIN, room / 2);
	w = (int)(room * main->splitRatio + 0.5);
	w = WMAX(least, WMIN(w, room - least));
	WMSetBoxSubviewSize(main->panes, WMWidgetView(main->content), False, w);
}

static void panesResized(void *self, WMNotification *notif)
{
	(void)notif;
	applySplit(self);
}

/* a groove down the middle of the divider */
static void paintDivider(WMView *view, WMPainter *p, void *data)
{
	WMScreen *scr = view->screen;

	(void)data;
	WMPaintFillRect(p, view->backColor, 0, 0, view->size.width, view->size.height);
	WMPaintFillRect(p, scr->separator ? scr->separator : scr->darkGray, (int)view->size.width / 2,
			WMDefaultSpacing, 1, (unsigned)WMAX(1, (int)view->size.height - 2 * WMDefaultSpacing));
}

/* the divider dragged: the share of the first pane where the pointer is */
static void dividerEvents(WMEvent *event, void *data)
{
	WMFilePanel *main = data;
	WMPoint at = WMGetViewScreenPosition(WMWidgetView(main->panes));
	int room = (int)WMGetViewSize(WMWidgetView(main->panes)).width - DIVIDER_W;

	if (event->type == ButtonPress && event->button == Button1) {
		main->draggingDivider = True;
	} else if (event->type == ButtonRelease) {
		main->draggingDivider = False;
	} else if (event->type == MotionNotify && main->draggingDivider && room > 0) {
		double ratio = (double)(event->x_root - at.x - DIVIDER_W / 2) / room;

		main->splitRatio = WMAX(SPLIT_RATIO_MIN, WMIN(SPLIT_RATIO_MAX, ratio));
		applySplit(main);
	}
}

/*
 * A file manager's window in two panes side by side, or one again: the
 * second opens at the folder of the first, in its view; files dragged from
 * one pane are moved or copied to the other (the menu at the drop asks).
 */
void WMSetFilePanelSplit(WMFilePanel *panel, Bool split)
{
	WMFilePanel *main = panel->owner ? panel->owner : panel;
	WMScreen *scr = WMWidgetScreen(main->win);

	if (!main->flags.manager || (split != False) == (main->split != NULL)) {
		WMSetButtonSelected(panel->splitButton, main->split != NULL);
		return;
	}
	if (split) {
		WMFilePanel *pane;
		WMView *dv;

		main->divider = WMCreateDrawingArea((WMWidget *)main->panes);
		dv = WMWidgetView(main->divider);
		WMSetWidgetPreferredSize(main->divider, DIVIDER_W, 1);
		WMSetViewPaintProc(dv, paintDivider, main);
		W_SetViewCursor(dv, WCResizeH);
		WMCreateEventHandler(dv, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, dividerEvents, main);
		WMAddBoxWidget(main->panes, main->divider, False, True);
		if (main->splitRatio <= 0)
			main->splitRatio = 0.5;
		WMSetViewNotifySizeChanges(WMWidgetView(main->panes), True);
		WMAddNotificationObserver(panesResized, main, WMViewSizeDidChangeNotification, WMWidgetView(main->panes));
		pane = makePanel(scr, NULL, NULL, main);
		WMSize size = WMGetViewSize(WMWidgetView(main->win));
		char *dir = viewDirectory(main);

		main->split = pane;
		makeManager(pane, main->openProc, main->openData);
		pane->flags.showAllFiles = main->flags.showAllFiles;
		pane->sortKey = main->sortKey;
		pane->sortDescending = main->sortDescending;
		pane->foldersFirst = main->foldersFirst;
		pane->groupBy = main->groupBy;
		pane->gridZoom = main->gridZoom;
		pane->listZoom = main->listZoom;
		WMSetFilePanelView(pane, WMGetFilePanelView(main));
		WMSetFilePanelDirectory(pane, dir);
		wfree(dir);
		{
			/*
			 * Room for both: twice as wide, but no wider than the screen has
			 * room for (the compositor's bounds: a small screen keeps the
			 * window inside it, the panes narrower)
			 */
			unsigned bw = 0, bh = 0, want = 2 * size.width, least = 2 * MIN_WIDTH;
			Bool bounded = WMGetWindowBounds(main->win, &bw, &bh);

			if (bounded) {
				want = WMIN(want, bw);
				least = WMIN(least, bw);
			}
			WMSetWindowMinSize(main->win, least, MIN_HEIGHT);
			if ((int)size.width < 2 * MIN_WIDTH + MIN_WIDTH / 2 && want > size.width)
				WMResizeWidget(main->win, want, size.height);
		}
		WMRelayoutWindow(main->win);
		applySplit(main);
		layout(main);
		layout(pane);
		focusFiles(pane);
	} else {
		WMFreeFilePanel(main->split);
		WMRemoveNotificationObserverWithName(main, WMViewSizeDidChangeNotification, WMWidgetView(main->panes));
		if (main->divider) {
			WMRemoveBoxSubview(main->panes, WMWidgetView(main->divider));
			WMDestroyWidget(main->divider);
			main->divider = NULL;
		}
		WMSetBoxSubviewSize(main->panes, WMWidgetView(main->content), True, WMBoxNaturalSize);
		WMSetWindowMinSize(main->win, MIN_WIDTH, MIN_HEIGHT);
		layout(main);
		focusFiles(main);
	}
	WMSetButtonSelected(main->splitButton, main->split != NULL);
}

Bool WMGetFilePanelSplit(WMFilePanel *panel)
{
	return (panel->owner ? panel->owner : panel)->split != NULL;
}

static void splitClick(WMWidget *w, void *data)
{
	WMFilePanel *panel = data;

	(void)w;
	/* the button of the second pane closes it */
	WMSetFilePanelSplit(panel, panel->owner == NULL && panel->split == NULL);
}

void WMShowFilePanelDirectory(WMFilePanel *panel, const char *path)
{
	endPathEditing(panel);
	WMSetFilePanelDirectory(panel, path ? path : wgethomedir());
	clearHistory(panel);
	WMMapWidget(panel->win);
	focusFiles(panel);
}

char *WMGetFilePanelDirectory(WMFilePanel *panel)
{
	return viewDirectory(panel);
}

/* the folder of path and its name, cut at the last slash; False for the root or a name alone */
static Bool splitPath(const char *path, char **dir, const char **name)
{
	const char *slash = strrchr(path, '/');

	if (slash == NULL || slash[1] == 0)
		return False;
	*dir = slash == path ? wstrdup("/") : wstrndup(path, (size_t)(slash - path));
	*name = slash + 1;
	return True;
}

void WMSelectFilePanelPaths(WMFilePanel *panel, WMArray *paths)
{
	char *viewed = viewDirectory(panel);
	int i, n = (int)WMGetArrayItemCount(paths), first = -1;

	if (!panel->flags.grid) {
		/* the browser chooses one */
		for (i = 0; i < n; i++) {
			char *dir;
			const char *name;

			if (!splitPath(WMGetFromArray(paths, i), &dir, &name))
				continue;
			if (strcmp(dir, viewed) == 0) {
				selectByName(panel, dir, name);
				wfree(dir);
				break;
			}
			wfree(dir);
		}
		wfree(viewed);
		return;
	}
	clearMarks(panel);
	for (i = 0; i < n; i++) {
		char *dir;
		const char *name;
		int k, count = entryCount(panel);

		if (!splitPath(WMGetFromArray(paths, i), &dir, &name))
			continue;
		if (strcmp(dir, viewed) == 0)
			for (k = 0; k < count; k++)
				if (strcmp(entryAt(panel, k)->name, name) == 0) {
					entryAt(panel, k)->marked = True;
					if (first < 0)
						first = k;
				}
		wfree(dir);
	}
	wfree(viewed);
	panel->gridSelected = panel->anchor = first;
	syncBrowser(panel);
	showGridEntry(panel, first);
	W_InvalidateView(panel->gridView);
}

void WMShowFilePanelRecentFiles(WMFilePanel *panel)
{
	showRecent(panel);
}

void WMShowFilePanelProperties(WMFilePanel *panel, const char *path)
{
	showProperties(panel, path);
}
