/*
 * wmedit.h -- the graphical mode of Waymaker's text editor: a libwings
 * program on the text layer (text.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMEDIT_H
#define WMEDIT_H

#include <WINGs/WINGs.h>

#include "../text/text.h"
#include "../text/project.h"
#include "editview.h"

extern WMScreen *scr;
extern WMWindow *win;		/* the editor's window */
extern EditView *editor;	/* its text */

/* app.c */
/* the window, shown, on screen; quit: what ends the program (Exit, once
 * all the documents are closed) */
void app_create(WMScreen *screen, void (*quit)(void));
/* the documents changed: the text, the status bar, the title shown again
 * (when the program is idle: many changes, once) */
void app_update(void);
void app_update_now(void);
/* the theme and the font of the settings, applied */
void app_apply_settings(void);
/* the text's size in pixels when the settings give none (the Explorer's too) */
int app_text_px(void);
/* the editor's colours as the theme of the settings says them */
void app_palette(struct palette *pal);
/* work to do while idle (the lines counted, the finder's): started */
void app_work(void);
/* the window zoomed in (1), out (-1), back to its size (0): all of it */
void app_zoom(int step);
/* File > Explorer: the side bar shown (and focused) or hidden; its side
 * (0 the left, 1 the right); each kept in the settings */
void app_set_explorer(int shown);
void app_set_explorer_side(int side);
/* the changes of a file (diffview.c) shown in place of the text, or the text again */
void app_show_diff(Bool shown);
void app_quit(void);

/* actions.c: what the menus and the shortcuts do */
void app_action(int a);
/* the active document closed, asked first when it has unsaved changes;
 * then: done after (not if cancelled) */
void app_close(void (*then)(void));
int app_save(void);		/* the active one: 0 if not saved */

/* menus.c: the bar (File, Edit, View) and the context menu */
WMMenuBar *menus_create(WMWidget *parent);
WMMenuBar *menus_bar(void);
/* a key of the window: a menu (Alt+letter, F10), a shortcut that is not
 * the text's: True when it was */
Bool menus_key(WMEvent *event);
void menus_context(int x, int y);
void menus_update(void);	/* the titles that need a document: on with one */
/* the byte of a title where its letter is (the first one, either case): -1 */
int menus_letter(const char *title, char accel);

/* statusbar.c: the language, the newlines, the encoding, the project,
 * the indentation, the line and column, the name */
WMWidget *statusbar_create(WMWidget *parent);
void statusbar_update(void);
void statusbar_focus(void);	/* View > Focus Statusbar */
enum { SB_LANGUAGE, SB_NEWLINES, SB_ENCODING, SB_INDENT, SB_PLACE, SB_OVERTYPE, SB_PROJECT, SB_FILE };
WMWidget *statusbar_widget(int which);	/* SB_*: a label or a button */
WMMenu *statusbar_indent_menu(void);	/* Tabs, Spaces and the widths */

/* tabs.c: the open documents in tabs over the text */
WMWidget *tabs_create(WMBox *parent);
void tabs_update(void);		/* the documents opened, closed, changed */
WMTabBar *tabs_bar(void);
WMMenu *tabs_menu(void);		/* a tab's, the right button's (NULL: not made yet) */

/* findbar.c: Find and Replace */
WMWidget *findbar_create(WMWidget *parent);
void findbar_show(Bool replace);
void findbar_hide(void);
Bool findbar_shown(void);

/* reloadbar.c: File Changed, a bar over the text */
WMWidget *reloadbar_create(WMWidget *parent);
void ask_reload(void);		/* the file changed on the disk */
void reloadbar_update(void);	/* shown for the active document, if asked about */
WMButton *reloadbar_reload(void);	/* its buttons while it is shown (NULL: not), for the tests */
WMButton *reloadbar_keep(void);

/* dialogs.c: libwings' panels and alerts */
void ask_open(void);
int ask_save_as(void);		/* 0: not saved */
void ask_folder(void);
void ask_goto(void);
void ask_filter(void);
void ask_gotofile(void);
void ask_encoding(void);
void show_errors(void);		/* the errors of the text layer, if any */
/* the panels asking now (NULL: none), for the tests */
WMInputPanel *dialogs_input(void);	/* Go to Line, Filter Through Command */
WMAlertPanel *dialogs_alert(void);	/* Error */
WMList *dialogs_choice(void);	/* the list of the encodings */
WMTextField *dialogs_encoding_find(void);	/* its Find: */
WMMenu *dialogs_encoding_menu(void);	/* Reopen with, Convert to Encoding (NULL: not made yet) */


/* finder.c: Open File in Project, Search in Project, Go to File */
void finder_show(int mode);	/* FINDER_FILES, FINDER_TEXT, FINDER_DOCS */
void finder_idle(void);		/* its work, while the program is idle */
Bool finder_shown(void);
/* the quick open docked at the top: its parts (NULL: not shown), for the tests */
WMFrame *finder_frame(void);
WMTextField *finder_query_field(void);
WMList *finder_list(void);
WMLabel *finder_count_label(void);

/* complete.c: Complete Word, a menu at the cursor */
void complete_show(void);

/* sidebar.c: the Explorer at a side of the window */
WMWidget *sidebar_create(WMWidget *parent);
void sidebar_update(void);	/* the project's folder, the active file shown */
void sidebar_check(void);	/* the folders open read again (now and then) */
Bool sidebar_busy(void);	/* its search walks the folders */
void sidebar_idle(void);
void sidebar_focus(void);
int sidebar_key(WMEvent *event);	/* its keys, before the window's: 1 if one */
WMList *sidebar_list(void);
/* the buttons on the project's row (0 New File... 3 Collapse), shown while the pointer is over it */
WMWidget *sidebar_tool(int i);
Bool sidebar_tools_shown(void);
WMTextField *sidebar_search(void);
WMMenu *sidebar_menu(void);
int sidebar_row_of(const char *path);	/* -1: not shown */
const char *sidebar_root(void);	/* the project's folder, "" when none */
void sidebar_reveal(void);	/* the active document's file chosen in the tree */
WMInputPanel *sidebar_input(void);	/* the panel asking (a name), NULL: none */
WMAlertPanel *sidebar_alert(void);	/* the panel asking (the Trash), NULL: none */

/* diffview.c: a file's changes beside what git's index keeps of it, in
 * place of the text */
WMView *diffview_create(WMWidget *parent);
Bool diffview_show(const char *path);	/* False: not shown (said why) */
void diffview_hide(void);
Bool diffview_shown(void);
void diffview_update(void);	/* another document active: hidden */
void diffview_apply_settings(void);	/* the font and the colours of the text */
void diffview_counts(int *adds, int *dels);	/* the lines added and removed, for the tests */
int diffview_divider(void);	/* the line between the sides, for the tests */
WMView *diffview_view(void);

/* prefs.c: File > Preferences, a panel of the window; its controls for the tests */
void prefs_show(void);
WMWindow *prefs_window(void);	/* NULL: not made yet */
WMPopUpButton *prefs_theme(void);
WMButton *prefs_option(int opt);	/* the switch of an option (OPT_*) */

/* icons.c: the icons of the files, wmedit's own: "files/folder", "langs/c" */
const char *icons_name(const char *name, int dir, int open);
WMPixmap *icons_pixmap(const char *name, int dir, int open, int size);	/* NULL: none found */
/* one of wmedit's own icons ("dialogs/encoding"), sharp at any scale: NULL if none */
WMPixmap *icons_own(const char *name, int size);

#endif
