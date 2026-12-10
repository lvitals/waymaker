/*
 * WDesktop.h -- applications and icons as freedesktop.org defines them
 *
 * Desktop Entry Specification (.desktop files), the application menu of
 * the Desktop Menu Specification (by the registered main categories) and
 * the Icon Theme Specification. No GUI here: the widgets that show
 * applications and icons build on it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WDESKTOP_H
#define WINGS_WDESKTOP_H

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <sys/types.h>
#include <WINGs/WUtil.h>

/* ------------------------------------------------------------------ */
/* Key files: the format of .desktop, .directory and index.theme      */
/* ------------------------------------------------------------------ */

typedef struct W_KeyFile WMKeyFile;

WMKeyFile *WMReadKeyFile(const char *path);
void WMFreeKeyFile(WMKeyFile *kf);
/* the value of key in group, escapes resolved; NULL if absent */
const char *WMKeyFileString(WMKeyFile *kf, const char *group, const char *key);
/* the same, in the user's language: key[lang_COUNTRY@MODIFIER], key[lang_COUNTRY]... */
const char *WMKeyFileLocaleString(WMKeyFile *kf, const char *group, const char *key);
Bool WMKeyFileBool(WMKeyFile *kf, const char *group, const char *key, Bool fallback);
int WMKeyFileInt(WMKeyFile *kf, const char *group, const char *key, int fallback);
/* a ';' separated list, as a NULL terminated array (free with WMFreeStringList) */
char **WMKeyFileList(WMKeyFile *kf, const char *group, const char *key);
void WMFreeStringList(char **list);
WMArray *WMKeyFileGroups(WMKeyFile *kf);	/* group names (owned by kf) */

/* ------------------------------------------------------------------ */
/* Desktop entries                                                    */
/* ------------------------------------------------------------------ */

typedef struct W_DesktopEntry WMDesktopEntry;

/* id: the desktop file ID ("org.gnome.Nautilus.desktop"); NULL takes the file name */
WMDesktopEntry *WMReadDesktopEntry(const char *path, const char *id);
void WMFreeDesktopEntry(WMDesktopEntry *entry);

const char *WMDesktopEntryID(WMDesktopEntry *entry);
const char *WMDesktopEntryPath(WMDesktopEntry *entry);
const char *WMDesktopEntryType(WMDesktopEntry *entry);	/* Application, Link, Directory */
const char *WMDesktopEntryName(WMDesktopEntry *entry);	/* localized */
const char *WMDesktopEntryGenericName(WMDesktopEntry *entry);	/* localized, may be NULL */
const char *WMDesktopEntryComment(WMDesktopEntry *entry);	/* localized, may be NULL */
const char *WMDesktopEntryIcon(WMDesktopEntry *entry);	/* a theme name or a path */
const char *WMDesktopEntryExec(WMDesktopEntry *entry);
const char *WMDesktopEntryStartupWMClass(WMDesktopEntry *entry);
Bool WMDesktopEntryTerminal(WMDesktopEntry *entry);
char *const *WMDesktopEntryCategories(WMDesktopEntry *entry);	/* NULL terminated */
char *const *WMDesktopEntryKeywords(WMDesktopEntry *entry);	/* localized */
WMKeyFile *WMDesktopEntryKeyFile(WMDesktopEntry *entry);	/* any other key */
/* to be listed: an application, not hidden, for this desktop, its TryExec found */
Bool WMDesktopEntryShouldShow(WMDesktopEntry *entry);

/*
 * The command line of Exec with its field codes expanded (%f %F %u %U %i
 * %c %k), split by the quoting rules of the specification. files may be
 * NULL. Returns a NULL terminated argv to free with WMFreeStringList.
 */
char **WMDesktopEntryCommand(WMDesktopEntry *entry, char *const *files, int nfiles);
/*
 * Starts the application, detached (its own session), in its Path; with
 * Terminal=true inside the terminal of the person's choice (WMDefaultTerminal).
 * Returns the pid of the started process, -1 on failure.
 */
pid_t WMLaunchDesktopEntry(WMDesktopEntry *entry, char *const *files, int nfiles);
/* the same for a command line (argv NULL ended, argv[0] looked for in PATH), in dir when not NULL */
pid_t WMLaunchCommand(char *const *argv, const char *dir, Bool terminal);
/* the terminal of the person's choice, without a command, in dir */
pid_t WMLaunchTerminal(const char *dir);
/*
 * The terminal of the person's choice: the Terminal user default (a command
 * line), else the first installed one of xdg-terminals.list, else wterm.
 * WMDefaultTerminal: its entry, NULL when it has none; WMTerminalCommandLine:
 * a line for the shell (new string); WMSetDefaultTerminal: this desktop file
 * ID first in the user's xdg-terminals.list, False when not written.
 */
WMDesktopEntry *WMDefaultTerminal(void);
char *WMTerminalCommandLine(void);
Bool WMSetDefaultTerminal(const char *id);
/*
 * What gives each program started an activation token (xdg-activation:
 * its first window comes forward, and the launcher can show it is
 * starting), in XDG_ACTIVATION_TOKEN and DESKTOP_STARTUP_ID: the Wayland
 * backend asks its compositor, a compositor makes its own. provider
 * returns a new string or NULL; NULL provider: none.
 */
void WMSetLaunchTokenProvider(char *(*provider)(void *data), void *data);
/* programs in dir stand in for those of the same name the .desktop files start
 * (WINGS_LAUNCHER_OVERRIDES: the programs started inherit it) */
void WMSetLauncherOverrides(const char *dir);

/* ------------------------------------------------------------------ */
/* The installed applications                                         */
/* ------------------------------------------------------------------ */

/*
 * Every .desktop file of $XDG_DATA_HOME/applications and
 * $XDG_DATA_DIRS/applications, a user file hiding a system one with the
 * same ID. Read on the first call; WMRescanApplications() reads again.
 */
WMArray *WMGetApplications(void);	/* WMDesktopEntry*, all of them */
void WMRescanApplications(void);
/* by desktop file ID, ID without .desktop, StartupWMClass or Wayland app_id */
WMDesktopEntry *WMFindApplication(const char *idOrClass);

/* A category of the applications menu, as KDE and GNOME menus show it. */
typedef struct {
	const char *category;	/* "Graphics" (a main category), or "Other" */
	const char *name;	/* localized, from the .directory file */
	const char *icon;	/* "applications-graphics" */
	WMArray *entries;	/* WMDesktopEntry*, visible ones, sorted by name */
} WMAppCategory;

/* the non empty categories, in the order of the specification; owned by libwings */
WMArray *WMGetApplicationCategories(void);

/* ------------------------------------------------------------------ */
/* File types and their programs (shared-mime-info, MIME Applications */
/* Associations)                                                       */
/* ------------------------------------------------------------------ */

/*
 * The MIME type of the file at path (new string): inode/directory for a
 * folder; else by its name, the globs of shared-mime-info ($XDG_DATA_HOME
 * and $XDG_DATA_DIRS mime/globs2: the heaviest pattern, the longest of
 * those); else by its first bytes, text/plain or application/octet-stream.
 */
char *WMMimeTypeOfFile(const char *path);
/* by bytes alone (the rules of mime/magic, else text or binary): a new string */
char *WMMimeTypeOfBytes(const void *data, size_t size);
/* by the name alone (the globs; no file read): a new string, NULL when the name says nothing */
char *WMMimeTypeOfName(const char *name);
/*
 * The icon names of type, to look for in the icon theme in that order (a
 * new array of new strings): the icon mime/icons gives it, the type with
 * '-' for '/' (image-png), its generic icon (mime/generic-icons), the same
 * for the types it is a kind of, then its media's (image-x-generic)
 */
WMArray *WMMimeTypeIconNames(const char *type);
/* what the type is, in the session's language ("PNG image"): libwings', NULL when unknown */
const char *WMMimeTypeComment(const char *type);

/* the types type is directly a kind of (mime/subclasses; text/plain for any text/...): a new array of new strings */
WMArray *WMMimeParentTypes(const char *type);
/* type is ancestor, or a kind of it however far (a shell script is text/plain) */
Bool WMMimeTypeIsA(const char *type, const char *ancestor);
/* the type of which type is another name (mime/aliases: application/x-pdf, application/pdf), else type: new */
char *WMMimeCanonicalType(const char *type);

/*
 * The application that opens files of type type: the default of the
 * mimeapps.list files ($XDG_CONFIG_HOME, $XDG_CONFIG_DIRS, then the
 * applications folders of $XDG_DATA_HOME and $XDG_DATA_DIRS; the desktop's
 * own <desktop>-mimeapps.list before each), else the first installed one
 * that says it opens it (mimeinfo.cache, the MimeType of the .desktop
 * files), less those Removed Associations takes away; else the same for
 * the type it is a kind of. NULL: none. Owned by libwings' application list.
 */
WMDesktopEntry *WMDefaultApplicationForMimeType(const char *type);

/*
 * Every program that opens files of type, in that order: the default
 * first, then the others of the type, then those of the types it is a
 * kind of. A new array; the entries are libwings'.
 */
WMArray *WMApplicationsForMimeType(const char *type);

/*
 * The program of desktop file ID id made the default of type for the
 * user: its line in [Default Applications] of $XDG_CONFIG_HOME/mimeapps.list
 * (the desktop's own <desktop>-mimeapps.list when that one already gives
 * the type a default), the rest of the file kept. False when not written.
 */
Bool WMSetDefaultApplicationForMimeType(const char *type, const char *id);

/* what changed in a folder watched: the entry named added, removed or changed, or the folder itself gone */
enum { WMFolderAdded, WMFolderRemoved, WMFolderChanged, WMFolderGone };
/* the changes of a folder as they happen (name NULL: the folder itself went); NULL: it cannot be watched */
struct W_FolderWatch;
struct W_FolderWatch *WMWatchFolder(const char *dir,
				    void (*proc)(const char *dir, const char *name, int what, void *data), void *data);
void WMUnwatchFolder(struct W_FolderWatch *watch);

/* forgets the globs and subclasses read (the tests change the folders between two) */
void WMForgetMimeData(void);

/* ------------------------------------------------------------------ */
/* The applications menu (Desktop Menu Specification)                 */
/* ------------------------------------------------------------------ */

/*
 * ${XDG_MENU_PREFIX}applications.menu from $XDG_CONFIG_HOME/menus, else
 * $XDG_CONFIG_DIRS/menus, read as the specification says: Menu, Name,
 * Directory, AppDir, DefaultAppDirs, DirectoryDir, DefaultDirectoryDirs,
 * Include and Exclude with And, Or, Not, Filename, Category and All,
 * MergeFile (path and parent), MergeDir, DefaultMergeDirs,
 * OnlyUnallocated, Deleted, Move, Layout and DefaultLayout (Menuname,
 * Filename, Separator, Merge; not inline). Without a file, a built-in
 * menu: a submenu for each main category, Other for the rest.
 */
typedef enum { WMAppMenuMenu, WMAppMenuEntry, WMAppMenuSeparator } WMAppMenuKind;

typedef struct WMAppMenuNode {
	WMAppMenuKind kind;
	char *id;		/* a menu's Name, an entry's desktop file ID; NULL for a separator */
	char *name, *icon, *comment;	/* localized; a menu's from its .directory; may be NULL */
	char *exec;		/* an entry's Exec */
	Bool terminal;		/* an entry's Terminal */
	char *directory;	/* a menu's .directory file ID, NULL when it has none */
	char *path;		/* the .desktop or .directory file it was read from, NULL when none */
	WMDesktopEntry *entry;	/* an entry's (owned by the tree) */
	Bool visible;		/* not NoDisplay, not excluded: only a tree for editing has others */
	struct WMAppMenuNode *parent;
	struct WMAppMenuNode **items;	/* a menu's, in the order of its Layout */
	int count;
	void *priv;
} WMAppMenuNode;

/*
 * The tree of the menu. forEditing (as alacarte): the hidden entries and
 * menus too (visible False), the empty menus, every separator; else what a
 * menu shows. Free with WMFreeApplicationsMenu.
 */
WMAppMenuNode *WMReadApplicationsMenu(Bool forEditing);
void WMFreeApplicationsMenu(WMAppMenuNode *root);
/* a number that changes when the menu files, the applications or their directories change */
unsigned long WMApplicationsMenuStamp(void);

/*
 * Editing, the way alacarte does (and menulibre reads): the user's
 * $XDG_CONFIG_HOME/menus/${XDG_MENU_PREFIX}applications.menu (merging
 * the system one), copies of .desktop files in $XDG_DATA_HOME/applications
 * and of .directory files in $XDG_DATA_HOME/desktop-directories. Each
 * call writes at once; nodes come from WMReadApplicationsMenu(True), read
 * it again after a change. at: the place among the menu's items, -1 at
 * the end. False when a file could not be written.
 */
Bool WMAppMenuSetVisible(WMAppMenuNode *node, Bool visible);
Bool WMAppMenuEditEntry(WMAppMenuNode *node, const char *icon, const char *name, const char *comment,
			const char *exec, Bool terminal);
Bool WMAppMenuEditMenu(WMAppMenuNode *node, const char *icon, const char *name, const char *comment);
Bool WMAppMenuNewEntry(WMAppMenuNode *menu, int at, const char *icon, const char *name, const char *comment,
		       const char *exec, Bool terminal);
Bool WMAppMenuNewMenu(WMAppMenuNode *menu, int at, const char *icon, const char *name, const char *comment);
Bool WMAppMenuNewSeparator(WMAppMenuNode *menu, int at);
/* an entry hidden for good (Hidden=true), a menu Deleted, a separator taken out */
Bool WMAppMenuDelete(WMAppMenuNode *node);
/* to another place in its menu, or into another menu (entries, separators and menus) */
Bool WMAppMenuMove(WMAppMenuNode *node, WMAppMenuNode *menu, int at);
/* a user copy of a system file: removed, the system one back */
Bool WMAppMenuCanRevert(WMAppMenuNode *node);
Bool WMAppMenuRevert(WMAppMenuNode *node);
/* every user copy of a system file and the user's .menu removed */
Bool WMAppMenuRestoreSystem(WMAppMenuNode *root);

/* the names of the desktop for OnlyShowIn/NotShowIn ($XDG_CURRENT_DESKTOP) */
char *const *WMCurrentDesktops(void);

/* an XDG user directory ("PICTURES", "DOWNLOAD"...) from user-dirs.dirs, else $HOME/fallback; a new string */
char *WMUserDirectory(const char *name, const char *fallback);
/* the first time (no user-dirs.dirs): the user directories made, named in the language of the session;
 * True when they were */
Bool WMSetUpUserDirectories(void);
/*
 * Another language than the one the user directories were named in: those
 * still with the name it gave them, and the one the language of the session
 * gives, an array of WMUserDirectoryRename (WMFreeArray); NULL when none.
 */
typedef struct {
	char *from, *to;	/* whole paths */
} WMUserDirectoryRename;
WMArray *WMUserDirectoryRenames(void);
/* renamed on the disk and in user-dirs.dirs; those that could not be (they are of renames): an array to free */
WMArray *WMRenameUserDirectories(WMArray *renames);
/* left with their names: not asked again in this language */
void WMKeepUserDirectoryNames(void);

/* ------------------------------------------------------------------ */
/* Icon themes                                                        */
/* ------------------------------------------------------------------ */

/*
 * The file of an icon: an absolute path is returned as it is; a name is
 * looked up in the icon theme (IconTheme user default, else the desktop's
 * theme, else Adwaita or breeze, then hicolor) at the closest size for
 * size x scale, then in /usr/share/pixmaps. "a-b-c" falls back to "a-b"
 * and "a". Returns a malloc'ed path or NULL.
 */
char *WMFindIconFile(const char *name, int size, int scale);
/* only that very name (no "a-b" for "a-b-c"); NULL when the theme lacks it */
char *WMFindExactIconFile(const char *name, int size, int scale);
/*
 * Of names in order of preference, the one to draw at size x scale: the
 * first the theme in use has at that size, else one a theme it comes from
 * has, then the closest size so. New, NULL: none of them.
 */
char *WMChooseIconName(WMArray *names, int size, int scale);
const char *WMGetIconThemeName(void);
/* the theme of icons of the toolkit itself (its "-Dark" variant beside it): the last fallback */
const char *WMDefaultIconThemeName(void);
void WMSetIconThemeName(const char *theme);	/* NULL: back to the default */

/* the themes of icons installed (their folders' names, sorted): an array of malloc'ed strings; the name of one, new */
WMArray *WMListIconThemes(void);
char *WMIconThemeTitle(const char *id);
/* what was read of the themes (their files, the one chosen) read again when asked */
void WMForgetIconThemes(void);
WMArray *WMListIconFolders(void);	/* the folders the icons shown come from, of malloc'ed strings */
/*
 * The icons as they change on the disk: a descriptor that is readable when
 * files of those folders changed (-1: this system cannot tell; called again,
 * the folders there are now); WMReadIconChanges empties it, True when
 * something did change. WMReloadIcons (WINGs.h) draws them again.
 */
#define WM_ICONS_SETTLE_MS 200	/* after the last change, the icons drawn again once */
int WMWatchIconFolders(void);
Bool WMReadIconChanges(void);

/*
 * The icons there are, for choosing one: the Context of the theme's
 * directories ("Applications", "Places"...), sorted; and the names of the
 * icons of one of them (NULL: all, the unthemed ones of /usr/share/pixmaps
 * too; WM_ICON_CONTEXT_PIXMAPS: only those), in the theme, its parents and
 * hicolor, each once, sorted. Arrays of malloc'ed strings (freed with them).
 */
#define WM_ICON_CONTEXT_PIXMAPS "Pixmaps"
WMArray *WMListIconContexts(void);
WMArray *WMListIconNames(const char *context);

/* ------------------------------------------------------------------ */
/* The colors of the GTK and Qt themes                                */
/* ------------------------------------------------------------------ */

/*
 * The colors of the theme the user chose for GTK (GTK_THEME, GNOME's
 * dconf settings: gtk-theme, color-scheme and accent-color, settings.ini,
 * the theme's gtk.css and the user's own gtk.css) or for Qt (qt6ct/qt5ct
 * custom palettes, Kvantum, KDE color schemes). Only colors: libwings
 * keeps its shapes and maps these onto the tones of its reliefs
 * (WidgetColors = gtk | qt | desktop in WMGLOBAL).
 */
/* ------------------------------------------------------------------ */
/* Desktop sessions                                                   */
/* ------------------------------------------------------------------ */

/*
 * The sessions one can log in to, as display managers list them: the
 * .desktop files of $XDG_DATA_DIRS/wayland-sessions and xsessions, the
 * first directory that has a name winning, Hidden=true removing it, its
 * TryExec found. An X session with the name of a Wayland one is NAME-xorg.
 * Sorted by their names, in the language of the program.
 */
typedef struct {
	char *id;	/* the file's name: "waymaker"... */
	char *name;	/* localized */
	char *comment;
	char *exec;	/* without its field codes */
	char *desktopNames;	/* DesktopNames, as XDG_CURRENT_DESKTOP wants it: ':' separated */
	Bool x11;	/* an X session (xsessions) */
} WMDesktopSession;

WMArray *WMReadDesktopSessions(Bool wayland, Bool x11);
void WMFreeDesktopSessions(WMArray *sessions);
const WMDesktopSession *WMFindDesktopSession(WMArray *sessions, const char *id);
/* an Exec line without its field codes (%f %U...; %% is %): new string */
char *WMDesktopExecWithoutFieldCodes(const char *exec);

typedef struct {
	char window[8];		/* "#rrggbb": the face of windows */
	char windowText[8];
	char base[8];		/* text fields and lists */
	char selected[8];	/* chosen rows */
	char selectedText[8];
	char accent[8];
	Bool dark;		/* a dark face */
	char source[96];	/* where they came from: "gtk:Adwaita-dark", "kde:BreezeDark"... */
} WMDesktopColors;

/* toolkit: "gtk", "qt", or "desktop" (the toolkit of $XDG_CURRENT_DESKTOP); False if unknown */
Bool WMGetDesktopColors(const char *toolkit, WMDesktopColors *colors);
const char *WMDesktopToolkit(void);	/* "qt" on KDE, LXQt..., else "gtk" */

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
