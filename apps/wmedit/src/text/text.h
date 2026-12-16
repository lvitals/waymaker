/* The text layer: the documents and what is done to them, with no screen.
 * Both modes are made on it: the console (wmed) and the window (wmedit).
 *
 * The text is laid out in columns, as a monospaced font or a terminal
 * shows it: a tab to the next stop, a wide character two columns.  The
 * view of the active document is view_cols columns by view_rows rows,
 * which the mode sets as it lays its text out. */
#ifndef TEXT_H
#define TEXT_H

#include "../core/buf.h"
#include "../core/path.h"
#include "../core/utf8.h"
#include "../lang/lang.h"

#define ERR_MAX		10
#define FIND_MAX	1024
/* a text this small has its lines counted at once */
#define SMALL_TEXT	((pos_t)4 << 20)

/* the colours: the system's (the terminal's palette, the desktop's
 * theme), or the editor's own, light or dark */
enum { THEME_SYSTEM, THEME_LIGHT, THEME_DARK };

/* --- the colours (palette.c) --------------------------------------------- */

/* a palette: 16 colours (0xRRGGBB), its foreground and its background */
enum { PAL_BLACK = 0, PAL_RED = 1, PAL_GREEN = 2, PAL_YELLOW = 3, PAL_BLUE = 4,
	PAL_MAGENTA = 5, PAL_CYAN = 6, PAL_WHITE = 7, PAL_BRIGHTBLUE = 12,
	PAL_BRIGHTMAGENTA = 13, PAL_BRIGHTCYAN = 14, PAL_BRIGHTWHITE = 15,
	PAL_FG = 16, PAL_BG = 17, PAL_COUNT = 18 };
extern const unsigned long palette_light[PAL_COUNT], palette_dark[PAL_COUNT];
/* what the text is painted in, made of a palette */
struct palette {
	unsigned long text, back;	/* the text, and under it */
	unsigned long dots;		/* the marks of what is not seen: tabs, ends */
	unsigned long selection, seltext;	/* with the focus */
	unsigned long selblur, selblurtext;	/* without it; a bracket's match */
	unsigned long curline;		/* under the line of the cursor, the ruler */
	unsigned long number, curnumber;	/* the margin's, the cursor's line's */
	unsigned long syntax[HL_COUNT];	/* each class of the syntax */
};
void palette_make(struct palette *p, const unsigned long *pal);
unsigned long colour_blend(unsigned long a, unsigned long b, int num, int den);	/* a takes num/den */
int colour_light(unsigned long c);	/* dark text reads on it */

/* --- what the mode gives the text layer ---------------------------------- */

/* the documents changed: the view shows them again */
void face_again(void);
/* the clipboard was set: the system's too (the terminal's, the desktop's) */
void face_clipboard(const char *s, size_t n);
/* Paste asked: 1 when the mode fetches the desktop's clipboard itself
 * (another program's text, given later to text_paste_clipboard), 0 when
 * the editor's own clipboard is what is pasted */
int face_paste(void);
/* the settings were read again (their file saved): the font, the theme */
void face_settings(void);

/* --- the documents ------------------------------------------------------- */

/* the options of a document, as the View menu turns them on and off */
enum {
	OPT_WRAP, OPT_AUTOINDENT, OPT_SHOWTABS, OPT_SHOWEOL, OPT_SHOWEOF,
	OPT_LINENUMS, OPT_RELNUMS, OPT_CURLINE, OPT_SYNTAX, OPT_MATCHBR,
	OPT_BSINDENT, OPT_GUIDES, OPT_COUNT
};

/* a cursor besides the document's own (Alt+Click, Ctrl+D) */
struct mcur {
	pos_t cur, anchor;
	int pref;
	char prim;	/* while all are moved together: the document's own */
};

struct doc {
	struct doc *next;
	struct buf b;
	char *path;		/* the full name; 0: untitled */
	char name[40];		/* the last part of it */
	int counter;		/* of an untitled one: Untitled-N.txt */
	pos_t cur, anchor;	/* anchor POS_NONE: no selection */
	pos_t mark;		/* the saved cursor position (Alt+M, Alt+J) */
	pos_t top;		/* the start of the first row shown */
	long left, pref;	/* the first column shown; the column of Up and Down
				   (long: a line of gigabytes has billions) */
	char wrap, overtype, autoindent, showtabs, showeol, showeof;
	char linenums;		/* the line numbers shown, and counted */
	char relnums;		/* relative to the line of the cursor */
	char curline;		/* the line of the cursor highlighted */
	char syntax;		/* syntax highlighting */
	char matchbr;		/* the bracket at the cursor and its match shown */
	char bsindent;		/* Backspace in the indentation: a whole level */
	char guides;		/* indent guides */
	unsigned char lang;	/* 0 is plain text */
	pos_t warned;		/* the file as it was when told it changed */
	struct mcur *mc;	/* the other cursors, in the order of the text */
	int nmc, mccap;
};

extern int ndocs;
/* D, the active document; docs, it or 0 when there is none */
extern struct doc *docs;	/* the active one first */
#define D		docs
#define DBUF(d)		(&(d)->b)	/* the text of a document */
extern char no_line_numbers;	/* -n: the documents open without them */

/* doc.c */
/* an error to show: msg, then name (or 0); the oldest go past ERR_MAX */
void error(const char *msg, const char *name);
/* the texts of the text layer in the user's language: the program's own
 * catalog, given at its start (none: as they are, in English) */
extern const char *(*text_tr)(const char *msgid);
extern char *errors[ERR_MAX];
extern int nerr;
void error_drop(void);		/* the first, shown, let go */
void doc_new(void);
int doc_open(const char *path);	/* 0: an error was said */
/* the document of path, if open and not changed: read again */
void doc_reload(const char *path);
int doc_reopen(int enc);	/* the active one, read again in enc */
void doc_close(void);		/* the active one */
/* the documents of path, or of what is in it (it was deleted): closed */
void doc_close_within(const char *path);
void doc_activate(struct doc *d);
struct doc *doc_nth(int i);	/* the i-th of docs (the active one: 0) */
/* what tells d apart from the others open of its name: the last parts of
 * its folder, as few as do ("…/" before them when they are not all of it) */
void doc_tell_apart(const struct doc *d, char *out, size_t max);
/* a document's path as Go to File shows and matches it: from root (the
 * project's) when it is in it, else whole; an untitled one, its name */
const char *doc_shown_path(const struct doc *d, const char *root);
/* Go to File: the open documents whose paths match query (a fuzzy match,
 * as the project's files), the best first, else in their order (the
 * active one first): at most max in out, how many */
int docs_match(const char *query, const char *root, struct doc **out, int max);
/* Reopen with Encoding, Convert to Encoding: the encodings (ENC_*) whose
 * names match query (a fuzzy match), the best first; all of them, as
 * enc_list has them, for none: at most max in out, how many */
int enc_match(const char *query, int *out, int max);
void doc_convert(int enc);	/* the active one written in enc at its next save */
void doc_newlines(int crlf);	/* written with CR LF, or LF */
void doc_indent(int tabs, int width);	/* Tab puts a tab (or spaces) of width columns */
/* "line[:column]", both from 1: from 0 at *line, *col; 0 if it is not one */
int goto_parse(const char *s, pos_t *line, pos_t *col);
int doc_save(const char *path);	/* the active one */
/* the file of the active one changed on the disk (once for each change):
 * DISK_SAME, else what it is now; deleted, or changed while this one
 * was too, is said (an error) */
enum { DISK_SAME, DISK_DELETED, DISK_CHANGED, DISK_CHANGED_DIRTY };
int doc_disk_changed(void);
/* the folder of the project: the one worked in (Open and Save As start
 * there; the project's files are found from it): 0 if it cannot be (an
 * error was said) */
int project_set(const char *dir);
/* the project: the repository of the project's folder (the first folder
 * above it with a .git), or that folder; ended by a separator */
void project_root(char *root, int max);
void project_update(void);	/* the project's folder may have changed */
extern char project_name[64];	/* the last part of project_root */
extern unsigned project_gen;	/* one more each time it changes */
extern char project_dir[PATH_MAX_];	/* where Open, Save As start */

/* the arguments (files, folders, -g, -n, --lex, -h, -v), the documents
 * they name and the settings: -1 when the editor goes on, else the code
 * to exit with (start.c) */
int text_start(int argc, char **argv);

/* --- the view: rows and columns (rows.c) --------------------------------- */

extern int view_cols, view_rows;	/* of the text shown */
int charw(pos_t i, long col);	/* the columns of the character at i, at column col */
/* the end of the row from rs (its text), and the start of the next */
pos_t row_end(pos_t rs, pos_t *next);
/* as shown: a line's end looked for in a bounded scan (POS_NONE: not yet,
 * rows_partial its line, rows_step goes on looking when idle: 1 while not
 * done, rows_stale set when done) */
pos_t row_end_shown(pos_t rs, pos_t *next);
pos_t line_end_shown(pos_t ls);
extern pos_t rows_partial;
int rows_step(void);
pos_t row_start(pos_t off);
pos_t row_prev(pos_t rs);	/* POS_NONE: none */
pos_t row_next(pos_t rs);
long col_of(pos_t rs, pos_t off);	/* the column of off in the row from rs */
/* the first character of the line from ls that ends past column x: its
 * column at *col (without Word Wrap) */
pos_t seek_col(pos_t ls, pos_t re, long x, long *col);
pos_t at_col(pos_t rs, long x);	/* the offset at column x of the row from rs */
void rows_forget(void);		/* the checkpoints of a long line: all go */
void rows_cut(pos_t off);	/* those after off: an edit there */
void cursor_visible(void);	/* the view moved to show the cursor */
long row_width(pos_t rs, pos_t re);	/* the columns of the text from rs to re */
long widest_row(int n);		/* of the n rows from the top, with a column more */
/* the scrollbar by lines: when they are counted, or few */
int bar_lines(void);
/* what a scrollbar shows: where the top is, of how much, and how much is
 * shown; by the lines, or the bytes while they are not counted */
void bar_measure(pos_t *pos, pos_t *total, pos_t *shown);
void scroll_to(pos_t pos);	/* the top at pos, as bar_measure counts */
void scroll_rows(int n);	/* the top n rows down (< 0: up) */

/* --- the edits (edit.c) -------------------------------------------------- */

extern pos_t edit_low, edit_high, edit_delta;	/* the edit since the text was shown */
extern int edit_lines;		/* the lines it added (< 0: took) */
extern unsigned edit_gen;	/* one more for each change of the text */
extern char rows_stale;		/* all the rows of the text to be shown again */
extern char bar_stale;		/* the status bar too */
extern char *clip;		/* the clipboard */
extern pos_t cliplen;
extern char clip_line;		/* a whole line, copied without a selection */
/* the clipboard set to the n bytes of s (line: a whole line); the system's too */
void clip_set(const char *s, pos_t n, int line);
extern pos_t hit;		/* the start of the last match found */

int has_sel(void);
pos_t sel_begin(void);
pos_t sel_end(void);
char *sel_text(void);		/* the selection, 0 if none (mem_free) */
/* the text of [off, off + ndel) replaced by the n bytes of s, as an undo
 * of kind (U_TYPE, U_OTHER): 0 without memory */
int edit(pos_t off, pos_t ndel, const char *s, pos_t n, int kind);
void write_text(const char *s, pos_t n, int typed);
void delete_range(pos_t a, pos_t e);
/* the indentation of the line from ls: its bytes and its columns, up to
 * max columns */
int indent_of(pos_t ls, int max, int *cols);

/* what is done at the cursor, at each of them (text_do); with T_SELECT a
 * move takes the selection along */
enum {
	T_LEFT = 1, T_RIGHT, T_WORDLEFT, T_WORDRIGHT, T_UP, T_DOWN, T_PAGEUP, T_PAGEDOWN,
	T_HOME, T_END, T_TOP, T_BOTTOM,		/* the moves (of the text: T_TOP, T_BOTTOM) */
	T_SCROLLUP, T_SCROLLDOWN,		/* the view a row, the cursor kept */
	T_BACKSPACE, T_BACKWORD, T_DELETE, T_DELWORD, T_NEWLINE, T_TAB, T_UNTAB,
	T_ESCAPE,				/* one cursor again, or no selection */
	T_OVERTYPE, T_SELECTLINE, T_LINEUP, T_LINEDOWN
};
#define T_SELECT	0x100
void text_do(int cmd);
void text_type(rune c);		/* a character typed */
void text_paste_raw(const char *s, size_t n);	/* pasted (CR LF and CR as LF) */
void cmd_undo(int redo);
void cmd_cut(int cut);		/* without a selection: the line */
void cmd_paste(void);
void text_paste_clipboard(const char *s, size_t n);	/* the desktop's clipboard, pasted as Paste does */
void cmd_selectall(void);
void cmd_delete_linepart(int tail);
void cmd_mark(int jump);
void cmd_goto(pos_t line, pos_t col);
/* the mouse put the cursor at p: clicks (1, 2 a word, 3 the line), with
 * Shift (extend) or Alt (a cursor more or less); a drag goes on with
 * text_drag; 1 when a drag selects from there */
int text_click(pos_t p, int clicks, int extend, int alt);
void text_drag(pos_t p);
/* the cursor at p, unless p is in the selection (a menu, a paste there) */
void text_point(pos_t p);

/* --- more cursors (cursors.c) -------------------------------------------- */

/* at the next match of the selection (Ctrl+D), a line above or below
 * (Shift+Alt+Up, Down); one again */
void mc_next(void);
void mc_vertical(int dir);
void mc_clear(void);
void mc_toggle(pos_t p);	/* a cursor at p, or none there if there was one */
/* the cursor at i (2), or i in the selection of another (1), or none */
int mc_at(pos_t i);
/* op at each cursor, in the order of the text (i: its place in it);
 * edits: one undo for all */
void mc_each(void (*op)(int i, const void *arg), const void *arg, int edits);
int mc_cut(int cut);
void mc_paste(void);
extern int mc_active;		/* the cursor moving now, -1 none */
extern char mc_batch;		/* the edits of all: one undo */

/* --- brackets and blocks (blocks.c) -------------------------------------- */

/* the bracket or the block at the cursor and its match */
void match_update(void);
void match_get(pos_t *a, pos_t *b);	/* where they start (POS_NONE: none) */
int in_match(pos_t i);		/* i is in one of them */
void match_forget(void);
void cmd_gomatch(void);		/* to the other end of a bracket, a block */
void cmd_expand(int grow);	/* the selection grown a step, or shrunk */
/* how deep the indent guides of the line from ls go, in columns */
int guide_cols(pos_t ls);

/* --- the syntax of the rows shown (highlight.c) -------------------------- */

/* the states of the lines of the h rows from the top: 1 if the active
 * document is highlighted */
int hl_prepare(int h);
int hl_state(pos_t rs);		/* at the start of the line of row rs; -1 none */
void hl_line(pos_t ls, int st, pos_t i);	/* the line from ls lexed around i */
int hl_class(pos_t i);		/* of byte i of that line (HL_*) */
/* an edit at off: the states of the lines after it lexed again */
void hl_cut(pos_t off);

/* --- the line numbers (numbers.c) ---------------------------------------- */

/* How the margin numbers the rows: absolute numbers when the text before
 * the top is counted (or counting it takes little), else from the top;
 * relative ones need only the newlines between the top and the cursor.
 * Absolute numbers not counted yet show as relative ones, dimmed. */
enum { NUM_ABS, NUM_REL, NUM_NONE };
struct numbering {
	char mode, known, dim;
	pos_t top;	/* the line of the top, when known */
	long cur;	/* the line of the cursor: from the top, or absolute */
};
extern struct numbering nm;
void numbering(void);
int margin_digits(void);	/* the digits of the margin; 0 without numbers */
/* the number line n shows (as nm counts): its digits at t, their count */
int line_number(pos_t n, char *t);
/* where the cursor is, as a status bar says it: "12:5" (line:column from
 * 1), "…42%:5" while the lines are counted, "Col 5" without line numbers;
 * at out (32 bytes): its length */
int cursor_place(char *out);

/* --- the jumps (jumps.c) ------------------------------------------------- */

void jump_push(void);		/* before a jump: where the cursor is */
void jump_go(int dir);		/* back (-1) or forward (1) */
void jump_adjust(pos_t off, pos_t ndel, pos_t n);	/* an edit of D */
void jump_forget(struct doc *d);	/* it closes */

/* --- find and replace (search.c) ----------------------------------------- */

struct find {
	char needle[FIND_MAX], repl[FIND_MAX];
	char mcase, wword, regex;
	char fail;	/* the last search found nothing, or no expression */
};
extern struct find find;
enum { SEARCH, REPLACE, REPLACE_ALL };
void search_execute(int action);
/* the selection, a part of a line, as the text looked for (Find opens with
 * it): 0 if there is none */
int search_take_selection(void);

/* --- Complete Word (complete.c) ------------------------------------------ */

/* the words of the document that start as the one before the cursor, the
 * nearest first: one alone is put in at once */
void complete_start(void);
int complete_open(void);	/* a list of them is offered */
int complete_count(void);
const char *complete_word(int i);
const char *complete_prefix(void);	/* the word typed */
void complete_take(int i);	/* in place of the one typed */
void complete_close(void);
/* after a key: the list narrowed to the word typed (closed when it is
 * gone) */
void complete_follow(void);

/* --- Filter Through Command (filter.c) ----------------------------------- */

/* the selection through cmd, the result in its place (none: at the
 * cursor); an error said when it fails */
void filter_run(const char *cmd);

/* --- the commands, the menus, the keys (commands.c) ---------------------- */

/* what the menus and the shortcuts do */
enum {
	A_NONE, A_NEW, A_OPEN, A_SAVE, A_SAVEAS, A_CLOSE, A_EXIT,
	A_UNDO, A_REDO, A_CUT, A_COPY, A_PASTE, A_FIND, A_REPLACE, A_SELALL,
	A_DELHEAD, A_DELTAIL, A_MARK, A_JUMPMARK,
	A_PREFS, A_STATUS, A_GOTOFILE, A_GOTO, A_WRAP, A_AUTOINDENT, A_SHOWTABS, A_SHOWEOL, A_SHOWEOF,
	A_LINENUMS, A_RELNUMS, A_CURLINE, A_SYNTAX,
	A_MATCHBR, A_BSINDENT, A_GUIDES,
	A_FINDNEXT, A_COMPLETE, A_GOMATCH, A_EXPAND, A_SHRINK,
	A_BACK, A_FORWARD, A_FILTER, A_MCNEXT, A_MCUP, A_MCDOWN, A_ENCODING,
	A_FINDFILE, A_FINDTEXT, A_OPENFOLDER, A_EXPLORER,
	A_THEMESYS, A_THEMELIGHT, A_THEMEDARK	/* in the order of THEME_* */
};

/* a key, as both modes tell it: the modifiers held, and a character
 * (a letter in capitals) or one of the keys named KC_* */
enum { KM_SHIFT = 1, KM_CTRL = 2, KM_ALT = 4 };
enum {
	KC_UP = 0x110000, KC_DOWN, KC_LEFT, KC_RIGHT, KC_HOME, KC_END, KC_PGUP, KC_PGDN,
	KC_INS, KC_DEL, KC_F3, KC_BACKSPACE, KC_ENTER, KC_TAB, KC_ESC
};

/* an item of a menu: a line between groups when its text is "-" */
struct menu_item {
	const char *text;
	char accel, doc;	/* its mnemonic; doc: only with a document */
	unsigned char action;	/* A_* */
	unsigned char mods;	/* its shortcut (key 0: none) */
	unsigned long key;
};
enum { MENU_FILE, MENU_EDIT, MENU_VIEW, MENU_CONTEXT, MENU_COUNT };
#define MENU_BAR	MENU_CONTEXT	/* the menus of the bar: those before it */
extern const struct menu_item *const menus[MENU_COUNT];	/* each ended by a 0 text */
extern const char *const menu_titles[MENU_BAR];
extern const char menu_accels[MENU_BAR];
extern const char menu_docs[MENU_BAR];	/* shown only with a document */
/* the letter of menu m of the bar (Alt and it opens it): where it is in
 * its title, -1 none; titles: those of the bar as shown (translated).
 * Its own (menu_accels) if the title has it and no menu before took it,
 * else the first letter of the title no menu before took: each menu its
 * own letter ("Exibir" after "Editar": X); never one the title has not */
int menu_bar_letter(const char *const *titles, int m);
int menu_item_is_line(const struct menu_item *it);
/* the commands not reached for so often, in a submenu of their menu
 * (made where its first item is), as the window groups them: the menus
 * fit on a screen and the main ones stand out */
struct menu_group {
	int menu;		/* MENU_* */
	const char *title;
	char accel;
	unsigned char actions[6];	/* ended by A_NONE */
};
extern const struct menu_group menu_groups[];
extern const int menu_ngroups;
int menu_group_of(int m, int a);	/* the group of item a of menu m: -1, none */
int menu_item_is_option(int a);	/* checked or not (a check column) */
/* "Ctrl+Shift+S", at out (24 bytes): its length, 0 for no key */
int key_text(int mods, unsigned long key, char *out);
int command_of_key(int mods, unsigned long key);	/* A_*: A_NONE, none */
int command_in_text(int a);	/* only while the text has the focus */
int command_keeps_cursors(int a);	/* the other cursors stay (each does it) */
int key_command(int mods, unsigned long key);	/* a command of the text (T_*), or 0 */
int command_option(int a);	/* the option (OPT_*) an item turns on and off, -1 */
int command_checked(int a);	/* an item that is on */
/* a that needs nothing of the mode, done: 0 when the mode does it (it
 * asks something: a file, a line, a command) */
int command_do(int a);

/* --- the settings (settings.c) ------------------------------------------- */

void settings_load(void);
void settings_apply(struct doc *d);
void settings_toggle(int opt);	/* an option of the active document, kept */
char *doc_option(struct doc *d, int opt);
extern char show_hidden;	/* the file panels show hidden files */
extern char show_ignored;	/* the Explorer shows what .gitignore leaves out */
void settings_find_changed(void);	/* find's options and show_hidden, kept */
int settings_font_size(void);	/* of a window: 0, its default */
const char *settings_font(void);	/* of a window: a file or a family; "" its own */
int settings_ruler(void);	/* the column marked: 0, none */
void settings_set_font_size(int px);
int settings_zoom(void);	/* of a window, all of it: percent (50 to 400) */
void settings_set_zoom(int percent);
int settings_explorer(void);	/* a window's Explorer at its side: shown */
void settings_set_explorer(int shown);
int settings_explorer_side(void);	/* 0 the left, 1 the right */
void settings_set_explorer_side(int side);
int settings_explorer_width(void);	/* in the window's units: 120 to 2000 */
void settings_set_explorer_width(int w);
void settings_set_font(const char *name);	/* "Name", "Name:Style", a file; "" its own */
int settings_tab_width(void);	/* of a text not indented yet: 1 to 8 */
void settings_set_tab_width(int w);
int settings_expand_tabs(void);	/* Tab puts in spaces */
void settings_set_expand_tabs(int on);
void settings_set_ruler(int col);	/* 0: none */
int settings_option(int opt);	/* an option (OPT_*) as a new document takes it */
void settings_set_option(int opt, int on);	/* for the new ones and the active one */
int settings_theme(void);
void settings_set_theme(int theme);	/* kept */
/* the file of the settings, open as a document (made first, with the
 * values, if there is none) */
void settings_open(void);
/* a document saved at path: the settings again, if it is their file */
void settings_saved(const char *path);

#endif
