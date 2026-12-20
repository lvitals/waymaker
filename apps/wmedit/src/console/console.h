/* The console mode (wmed): the state of the screen, and what each part of
 * it draws.  The documents are the text layer's (text.h). */
#ifndef CONSOLE_H
#define CONSOLE_H

#include "../text/text.h"
#include "ui.h"
#include "../text/project.h"

#define DOTS		"\xe2\x80\xa6"	/* … */

/* i18n.c: a text in the language of the session (po/, the window's
 * tables); N_() marks one a table keeps, translated where it shows */
const char *tr(const char *msgid);
#ifndef WM_NO_GETTEXT_MACROS
#define _(text)		tr(text)
#define N_(text)	(text)
#endif

/* the widgets that take the focus */
enum {
	ID_NONE, ID_EDITOR, ID_MENU,
	ID_FIND, ID_REPLACE, ID_CASE, ID_WORD, ID_REGEX, ID_REPLALL, ID_CLOSE,
	ID_ST_NL, ID_ST_ENC, ID_ST_INDENT, ID_ST_PROJECT, ID_ST_FILE, ID_ST_OVR,
	ID_IND_TYPE, ID_IND_WIDTH, ID_ENC_CONVERT, ID_ENC_REOPEN,
	ID_OK, ID_YES, ID_NO, ID_CANCEL, ID_GOTO, ID_LIST, ID_G_CLOSE,
	ID_P_NAME, ID_P_LIST, ID_P_SUGGEST, ID_P_HIDDEN, ID_P_FOLDER, ID_P_NEWDIR, ID_P_TRASH, ID_P_SAVE, ID_P_OPEN, ID_P_CLOSE, ID_FILTER, ID_FINDER,
	ID_ENC_FIND, ID_ENC_LIST, ID_X_COLLAPSE, ID_X_PROJECT, ID_X_NEWFILE, ID_X_LIST, ID_X_NAME,
	ID_RB_RELOAD, ID_RB_KEEP, ID_DIFF
};

enum { SEARCH_HIDDEN, SEARCH_FIND, SEARCH_REPLACE };
enum { PICK_NONE, PICK_OPEN, PICK_SAVEAS, PICK_FOLDER };
enum { ENCD_NONE, ENCD_REOPEN, ENCD_CONVERT };	/* st.enc_dialog */

struct state {
	int search, search_focus;
	struct edl needle, repl;	/* the fields of the Find bar */

	int picker;
	char pdir[PATH_MAX_];	/* the folder the file picker shows */
	struct edl pname;
	char *overwrite;	/* the file the warning is about */
	char *trash;		/* the folder to move to the Trash, if Yes */

	int mx, my;	/* where the context menu opens */
	char mdrag;	/* a button held since the menu opened */
	int menu, mitem;	/* the open menu (-1 none), its focused item */
	int mtop;		/* its first item shown, when not all fit */
	int msub, msitem;	/* the submenu open (a group, -1 none), its focused item (-1 none) */
	char msfocus;		/* the keys go to the submenu */

	char wants_save, wants_close, wants_exit, wants_goto;
	char wants_indent, wants_status, wants_filter;
	char wants_enc;		/* the popup of the encoding is open */
	char enc_dialog;	/* the list of the encodings: ENCD_REOPEN, ENCD_CONVERT */
	struct edl enc_needle;	/* what it is narrowed to (Find:) */
	char finder;		/* the project finder: FINDER_FILES, FINDER_TEXT */
	struct edl gototarget;
	char goto_invalid;

	char exit;
};

extern struct state st;

/* main.c */
int modal_open(void);	/* a dialog is over all: the keys and the mouse its own */
void app_action(int a);
/* the key k as the text layer tells keys: its modifiers (KM_*) and its
 * character or KC_* key; 0 if it is none of them */
int key_split(kcode k, int *mods, unsigned long *key);
/* start.c */
int app_start(int argc, char **argv, int *cols, int *rows);


/* view.c: the text area */
extern char drawing;	/* the pass shows the text */
void draw_editor(int y, int h);
void editor_key(void);		/* the keys of the editor, if it has the focus */

/* findbar.c */
void draw_search(int y);

/* wordlist.c: the list of Complete Word (Ctrl+Space) */
void complete_key(void);	/* before the editor: the keys of the list */
void draw_complete(void);	/* after it: the list, at the cursor */

/* filterbox.c: Filter Through Command (Alt+|) */
void draw_filter(void);

/* finder.c: the files of the project (Alt+P), the lines of their text
 * (Alt+/), with a preview */
void finder_open(int mode);
void finder_close(void);
void draw_finder(void);
/* the preview of a file, as the finder has it, from (x1, y1) to (x2, y2);
 * *scroll: lines the wheel moved it */
void preview_file(const char *path, int x1, int y1, int x2, int y2, long *scroll);

/* tabs.c: the open documents in tabs, a row over the text */
void draw_tabs(int x1, int y, int x2);
void draw_tabs_tip(int x0);	/* the path of the tab under the mouse, over the text */
int tabs_mouse_matters(int x, int y);
/* a tab's menu (the right button on it; Shift+F10 in the text: the
 * active one's), over the text: the keys and the mouse its own */
int tabs_menu_open(void);
void draw_tabs_menu(void);
/* the tabs closed from its menu, one after another (those with changes
 * asked, as File > Close asks): the next, when nothing is asked */
void tabs_close_next(void);

/* popmenu.c: a menu that pops up (the Explorer's, a tab's) */
struct popitem {
	const char *text;	/* N_(): shown in the language of the session; "-" a line */
	const char *keys;	/* its shortcut, shown ("" none) */
};
struct popmenu {
	const struct popitem *items;
	int n;
	int (*usable)(int i);	/* it applies now */
	int (*checked)(int i);	/* 0: none has a check */
	int x, y, sel;		/* where it opened; the item focused */
	char open, drag;	/* drag: the button held since it opened moved */
	int (*shown)(int i);	/* 0: none hidden; else 0 for an item not shown
				   now (as wide as with all of them) */
};
void popmenu_open(struct popmenu *m, int x, int y);
/* the key of the pass, while it is open: the item chosen (it closes),
 * -1 none */
int popmenu_input(struct popmenu *m);
void popmenu_draw(const struct popmenu *m);

/* reloadbar.c: File Changed, a row over the text with Reload and Keep;
 * each document asked about on its own, the row the active one's */
void reload_ask(void);		/* the active document changed on the disk */
int reload_shown(void);		/* the active one is asked about: the row shown */
void draw_reload(int y);

/* diffview.c: the Explorer's Open Changes, a file beside what git's
 * index keeps of it, in place of the text */
int diffview_show(const char *path);	/* 0: not shown (said why) */
void diffview_hide(void);
int diffview_shown(void);
void draw_diff(int y, int h);
/* the file and git's index looked at: compared again when they changed */
void diffview_follow(void);

/* explorer.c: File > Explorer (Ctrl+E), the project's folder in a column
 * at a side of the text (settings_explorer: shown; its side) */
void explorer_toggle(void);	/* shown (the keys to it) or hidden */
void explorer_focus(void);
void explorer_reveal(void);	/* the active document's file chosen in it, the keys to it */
int explorer_focused(void);
void explorer_close(void);	/* what it asks, its search, its menu: gone */
int explorer_width(void);	/* its columns (the border not counted) */
int explorer_menu_open(void);	/* its menu: the mouse is its own */
/* its menu or a dialog of it is open: drawn over the text, which is drawn
 * again when it closes */
int explorer_over_text(void);
int explorer_mouse_matters(int x, int y);	/* a move of the mouse to x, y */
void draw_explorer(int x1, int y1, int x2, int y2, int border);
void explorer_changed(void);	/* what it shows changed: read again */
int explorer_busy(void);	/* its search walks the folders: while idle */
void explorer_work(void);	/* some of it, until a key waits */

/* menu.c */
#define NMENUS		MENU_BAR
#define CTX_MENU	MENU_CONTEXT	/* the context menu (the right button) */
extern int menu_x[NMENUS];	/* where each title is */
void draw_menubar(void);
int menu_shortcut(void);	/* Alt+letter and F10 */
int menu_shown(int m);
void open_menu(int m);
void close_menu(void);

/* menus.c */
void draw_menus(void);

/* view.c: the style of a class of the syntax (HL_*), on the line of the
 * cursor or not */
int hl_style(int cls, int curline);

/* status.c */
void draw_statusbar(int y);
void draw_indent_picker(int y);
void draw_enc_picker(int y);
void draw_enc_dialog(void);

/* dialogs.c */
int wrap_text(int x, int y, int w, const char *s, int at);
int buttons(int x0, int y, int w, const char *const *text, const char *accel,
    const int *ids, int n, int at);
int dialog_width(int want);
/* a modal of lines and a set of buttons: the one pressed (the last for
 * ESC), -1 none */
enum { MB_OK, MB_SAVE, MB_YESNO };
int msgbox(const char *title, const char *const *line, int n, int set, int at);
void draw_goto(void);
void draw_unsaved(void);
void draw_errors(void);
void draw_overwrite(void);
void draw_trash(void);
void draw_exit(void);
void draw_save(void);

/* picker.c */
void draw_picker(void);
/* pickfile.c */
#define ENT_MAX		8192
#define NAMES_MAX	262144
extern char *pk_names;
extern unsigned *pk_ents;
extern int pk_n, pk_loaded, pk_sel, pk_top;
extern char pk_making;	/* picker.c: the field asks for a new folder's name */
void picker_open(int kind);
void close_picker(void);
void picker_finish(const char *path);
void picker_trash(const char *path);	/* picker.c: Yes to draw_trash */

#endif
