/* The commands of the editor, as both modes offer them (text.h): the
 * menus (File, Edit, View and the context menu), each item with its
 * mnemonic and its shortcut; the keys that are commands of the text at
 * the cursors; and what a command does when it needs nothing of a mode
 * (no dialog, no panel). */
#include <string.h>
#include "text.h"

#define SEP	{ "-", 0, 0, A_NONE, 0, 0 }
/* a text the window translates (its catalog, po/): the console shows it as it is */
#ifndef N_
#define N_(text) text
#endif

/* the documents: made and opened, kept, closed; the settings; the end */
static const struct menu_item file_items[] = {
	{ N_("New File"), 'N', 0, A_NEW, KM_CTRL, 'N' },
	{ N_("Open File\xe2\x80\xa6"), 'O', 0, A_OPEN, KM_CTRL, 'O' },
	{ N_("Open Project Folder\xe2\x80\xa6"), 'F', 0, A_OPENFOLDER, KM_ALT, 'O' },
	{ N_("Open File in Project\xe2\x80\xa6"), 'I', 0, A_FINDFILE, KM_ALT, 'P' },
	{ N_("Explorer\xe2\x80\xa6"), 'L', 0, A_EXPLORER, KM_CTRL, 'E' },
	SEP,
	{ N_("Save"), 'S', 1, A_SAVE, KM_CTRL, 'S' },
	{ N_("Save As\xe2\x80\xa6"), 'A', 1, A_SAVEAS, KM_CTRL | KM_SHIFT, 'S' },
	{ N_("Encoding\xe2\x80\xa6"), 'E', 1, A_ENCODING, 0, 0 },
	SEP,
	{ N_("Close File"), 'C', 1, A_CLOSE, KM_CTRL, 'W' },
	SEP,
	{ N_("Preferences"), 'P', 0, A_PREFS, 0, 0 },
	SEP,
	{ N_("Exit"), 'X', 0, A_EXIT, KM_CTRL, 'Q' },
	{ 0, 0, 0, 0, 0, 0 }
};

/* the history; the clipboard and the selection; more cursors; find;
 * delete; the mark; how typing indents */
static const struct menu_item edit_items[] = {
	{ N_("Undo"), 'U', 1, A_UNDO, KM_CTRL, 'Z' },
	{ N_("Redo"), 'R', 1, A_REDO, KM_CTRL, 'Y' },
	SEP,
	{ N_("Cut"), 'T', 1, A_CUT, KM_CTRL, 'X' },
	{ N_("Copy"), 'C', 1, A_COPY, KM_CTRL, 'C' },
	{ N_("Paste"), 'P', 1, A_PASTE, KM_CTRL, 'V' },
	{ N_("Select All"), 'A', 1, A_SELALL, KM_CTRL, 'A' },
	{ N_("Expand Selection"), 'X', 1, A_EXPAND, KM_SHIFT | KM_ALT, KC_RIGHT },
	{ N_("Shrink Selection"), 'H', 1, A_SHRINK, KM_SHIFT | KM_ALT, KC_LEFT },
	SEP,
	{ N_("Add Next Occurrence"), 'N', 1, A_MCNEXT, KM_CTRL, 'D' },
	{ N_("Add Cursor Above"), 'V', 1, A_MCUP, KM_SHIFT | KM_ALT, KC_UP },
	{ N_("Add Cursor Below"), 'B', 1, A_MCDOWN, KM_SHIFT | KM_ALT, KC_DOWN },
	SEP,
	{ N_("Complete Word"), 'W', 1, A_COMPLETE, KM_CTRL, ' ' },
	{ N_("Filter Through Command\xe2\x80\xa6"), 'O', 1, A_FILTER, KM_ALT, '|' },
	SEP,
	{ N_("Find"), 'F', 1, A_FIND, KM_CTRL, 'F' },
	{ N_("Replace"), 'L', 1, A_REPLACE, KM_CTRL, 'R' },
	{ N_("Search in Project\xe2\x80\xa6"), 'G', 0, A_FINDTEXT, KM_ALT, '/' },
	SEP,
	{ N_("Delete to Line Start"), 'S', 1, A_DELHEAD, KM_CTRL | KM_SHIFT, 'H' },
	{ N_("Delete to Line End"), 'E', 1, A_DELTAIL, KM_CTRL | KM_SHIFT, 'G' },
	SEP,
	{ N_("Set Mark"), 'M', 1, A_MARK, KM_ALT, 'M' },
	{ N_("Jump to Mark"), 'J', 1, A_JUMPMARK, KM_ALT, 'J' },
	SEP,
	{ N_("Auto Indent"), 'I', 1, A_AUTOINDENT, 0, 0 },
	{ N_("Backspace Removes a Whole Indent"), 'K', 1, A_BSINDENT, 0, 0 },
	{ 0, 0, 0, 0, 0, 0 }
};

/* where to go; how the text is laid out; the marks of what is not seen;
 * the numbers; the colours */
static const struct menu_item view_items[] = {
	{ N_("Go to File\xe2\x80\xa6"), 'F', 1, A_GOTOFILE, KM_CTRL, 'P' },
	{ N_("Go to Line:Column\xe2\x80\xa6"), 'G', 1, A_GOTO, KM_CTRL, 'G' },
	{ N_("Go to Matching Bracket"), 'M', 1, A_GOMATCH, KM_CTRL, ']' },
	{ N_("Go Back"), 'K', 1, A_BACK, KM_ALT, KC_LEFT },
	{ N_("Go Forward"), 'A', 1, A_FORWARD, KM_ALT, KC_RIGHT },
	{ N_("Focus Statusbar"), 'S', 1, A_STATUS, 0, 0 },
	SEP,
	{ N_("Word Wrap"), 'W', 1, A_WRAP, KM_ALT, 'Z' },
	SEP,
	{ N_("Show Tabs"), 'T', 1, A_SHOWTABS, 0, 0 },
	{ N_("Show Indent Guides"), 'U', 1, A_GUIDES, 0, 0 },
	{ N_("Show Line Ends"), 'E', 1, A_SHOWEOL, 0, 0 },
	{ N_("Show End of File"), 'D', 1, A_SHOWEOF, 0, 0 },
	SEP,
	{ N_("Line Numbers"), 'N', 1, A_LINENUMS, KM_ALT, 'N' },
	{ N_("Relative Line Numbers"), 'R', 1, A_RELNUMS, KM_ALT, 'R' },
	SEP,
	{ N_("Syntax Highlighting"), 'Y', 1, A_SYNTAX, 0, 0 },
	{ N_("Highlight Current Line"), 'C', 1, A_CURLINE, 0, 0 },
	{ N_("Highlight Matching Brackets"), 'B', 1, A_MATCHBR, 0, 0 },
	SEP,
	{ N_("System Theme"), 'H', 0, A_THEMESYS, 0, 0 },
	{ N_("Light Theme"), 'L', 0, A_THEMELIGHT, 0, 0 },
	{ N_("Dark Theme"), 0, 0, A_THEMEDARK, 0, 0 },
	{ 0, 0, 0, 0, 0, 0 }
};

/* the context menu, at the mouse */
static const struct menu_item ctx_items[] = {
	{ N_("Cut"), 'T', 1, A_CUT, KM_CTRL, 'X' },
	{ N_("Copy"), 'C', 1, A_COPY, KM_CTRL, 'C' },
	{ N_("Paste"), 'P', 1, A_PASTE, KM_CTRL, 'V' },
	{ N_("Select All"), 'A', 1, A_SELALL, KM_CTRL, 'A' },
	SEP,
	{ N_("Find"), 'F', 1, A_FIND, KM_CTRL, 'F' },
	{ 0, 0, 0, 0, 0, 0 }
};

const struct menu_item *const menus[MENU_COUNT] = {
	file_items, edit_items, view_items, ctx_items
};
const char *const menu_titles[MENU_BAR] = { N_("File"), N_("Edit"), N_("View") };
const char menu_accels[MENU_BAR] = { 'F', 'E', 'V' };
const char menu_docs[MENU_BAR] = { 0, 1, 1 };

const struct menu_group menu_groups[] = {
	{ MENU_EDIT, N_("Selection"), 'S', { A_EXPAND, A_SHRINK, A_MCNEXT, A_MCUP, A_MCDOWN, A_NONE } },
	{ MENU_EDIT, N_("Delete"), 'D', { A_DELHEAD, A_DELTAIL, A_NONE } },
	{ MENU_EDIT, N_("Mark"), 'M', { A_MARK, A_JUMPMARK, A_NONE } },
	{ MENU_EDIT, N_("Indentation"), 'I', { A_AUTOINDENT, A_BSINDENT, A_NONE } },
	{ MENU_VIEW, N_("Show"), 'H', { A_SHOWTABS, A_GUIDES, A_SHOWEOL, A_SHOWEOF, A_NONE } },
	{ MENU_VIEW, N_("Highlight"), 'L', { A_SYNTAX, A_CURLINE, A_MATCHBR, A_NONE } },
	{ MENU_VIEW, N_("Theme"), 'T', { A_THEMESYS, A_THEMELIGHT, A_THEMEDARK, A_NONE } },
};
const int menu_ngroups = (int)(sizeof menu_groups / sizeof menu_groups[0]);

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* where letter c (any case) is in t, if no menu before took it: -1 none */
static int
free_letter(const char *t, int c, const char *used, int n)
{
	int i;

	if(memchr(used, lower(c), (size_t)n))
		return -1;
	for(i = 0; t[i]; i++)	/* as written first, then either case */
		if(t[i] == c)
			return i;
	for(i = 0; t[i]; i++)
		if(lower((unsigned char)t[i]) == lower(c))
			return i;
	return -1;
}

int
menu_bar_letter(const char *const *titles, int m)
{
	char used[MENU_BAR];
	int i, j, k = -1;
	unsigned char c;

	for(i = 0; i <= m && i < MENU_BAR; i++) {
		k = free_letter(titles[i], menu_accels[i], used, i);
		for(j = 0; k < 0 && titles[i][j]; j++) {
			c = (unsigned char)titles[i][j];
			if(lower(c) >= 'a' && lower(c) <= 'z')
				k = free_letter(titles[i] + j, c, used, i) < 0 ? -1 : j;
		}
		used[i] = (char)(k >= 0 ? lower((unsigned char)titles[i][k]) : 0);
	}
	return k;
}

int
menu_group_of(int m, int a)
{
	int g, i;

	for(g = 0; g < menu_ngroups; g++)
		for(i = 0; menu_groups[g].menu == m && menu_groups[g].actions[i] != A_NONE; i++)
			if(menu_groups[g].actions[i] == a)
				return g;
	return -1;
}

int
menu_item_is_option(int a)
{
	return command_option(a) >= 0 || (a >= A_THEMESYS && a <= A_THEMEDARK);
}

/* the shortcuts no item shows: other keys for the same commands */
static const struct {
	unsigned char mods;
	unsigned long key;
	int action;
} more_keys[] = {
	{ KM_CTRL | KM_SHIFT, 'Z', A_REDO },
	{ KM_CTRL, KC_INS, A_COPY },
	{ KM_SHIFT, KC_INS, A_PASTE },
	{ KM_SHIFT, KC_DEL, A_CUT },
	{ KM_CTRL | KM_SHIFT, 'C', A_COPY },	/* as in a terminal */
	{ KM_CTRL | KM_SHIFT, 'V', A_PASTE },
	{ KM_CTRL | KM_SHIFT, 'X', A_CUT },
	{ KM_SHIFT | KM_ALT, '|', A_FILTER },
	{ KM_SHIFT | KM_ALT, '\\', A_FILTER },
	{ 0, KC_F3, A_FINDNEXT },
};
#define NMORE	(int)(sizeof more_keys / sizeof more_keys[0])

int
menu_item_is_line(const struct menu_item *it)
{
	return it->text[0] == '-' && it->text[1] == 0;
}

static const char *
key_name(unsigned long key, char *one)
{
	static const char *const named[] = {
		"Up", "Down", "Left", "Right", "Home", "End", "PgUp", "PgDn",
		"Ins", "Del", "F3", "Backspace", "Enter", "Tab", "Esc"
	};

	if(key >= KC_UP && key <= KC_ESC)
		return named[key - KC_UP];
	if(key == ' ')
		return "Space";
	one[utf8_encode((rune)key, one)] = 0;
	return one;
}

int
key_text(int mods, unsigned long key, char *out)
{
	char one[8];

	out[0] = 0;
	if(key == 0)
		return 0;
	if(mods & KM_CTRL)
		strcat(out, "Ctrl+");
	if(mods & KM_SHIFT)
		strcat(out, "Shift+");
	if(mods & KM_ALT)
		strcat(out, "Alt+");
	strcat(out, key_name(key, one));
	return (int)strlen(out);
}

/* a key that is the same character whatever Shift: its Shift is not told
 * (Alt+| is Alt+Shift+\ on most keyboards) */
static int
same(int mods, unsigned long key, int m, unsigned long k)
{
	if(key != k)
		return 0;
	if(mods == m)
		return 1;
	return key < KC_UP && !(key >= 'A' && key <= 'Z') && (mods & ~KM_SHIFT) == (m & ~KM_SHIFT);
}

int
command_of_key(int mods, unsigned long key)
{
	const struct menu_item *it;
	int m, i;

	if(key >= 'a' && key <= 'z')
		key -= 'a' - 'A';
	for(i = 0; i < NMORE; i++)	/* first: exact, Shift told */
		if(more_keys[i].key == key && more_keys[i].mods == mods)
			return more_keys[i].action;
	for(m = 0; m < MENU_BAR; m++)
		for(it = menus[m]; it->text; it++)
			if(it->key && same(mods, key, it->mods, it->key))
				return it->action;
	return A_NONE;
}

int
command_in_text(int a)
{
	switch(a) {
	case A_UNDO: case A_REDO: case A_CUT: case A_COPY: case A_PASTE: case A_SELALL:
	case A_WRAP: case A_COMPLETE: case A_GOMATCH: case A_MCNEXT: case A_MCUP:
	case A_MCDOWN: case A_EXPAND: case A_SHRINK:
		return 1;
	}
	return 0;
}

int
command_keeps_cursors(int a)
{
	switch(a) {
	case A_COPY: case A_CUT: case A_PASTE: case A_MCNEXT: case A_MCUP: case A_MCDOWN:
	case A_WRAP:
		return 1;
	}
	return 0;
}

int
key_command(int mods, unsigned long key)
{
	int sel = mods & KM_SHIFT ? T_SELECT : 0;

	switch(mods & ~KM_SHIFT) {
	case 0:
		switch(key) {
		case KC_LEFT: return T_LEFT | sel;
		case KC_RIGHT: return T_RIGHT | sel;
		case KC_UP: return T_UP | sel;
		case KC_DOWN: return T_DOWN | sel;
		case KC_PGUP: return T_PAGEUP | sel;
		case KC_PGDN: return T_PAGEDOWN | sel;
		case KC_HOME: return T_HOME | sel;
		case KC_END: return T_END | sel;
		case KC_TAB: return sel ? T_UNTAB : T_TAB;
		}
		break;
	case KM_CTRL:
		switch(key) {
		case KC_LEFT: return T_WORDLEFT | sel;
		case KC_RIGHT: return T_WORDRIGHT | sel;
		case KC_HOME: return T_TOP | sel;
		case KC_END: return T_BOTTOM | sel;
		}
		break;
	}
	switch(mods) {
	case 0:
		switch(key) {
		case KC_BACKSPACE: return T_BACKSPACE;
		case KC_DEL: return T_DELETE;
		case KC_ENTER: return T_NEWLINE;
		case KC_ESC: return T_ESCAPE;
		case KC_INS: return T_OVERTYPE;
		}
		break;
	case KM_CTRL:
		switch(key) {
		case KC_UP: return T_SCROLLUP;
		case KC_DOWN: return T_SCROLLDOWN;
		case KC_BACKSPACE: return T_BACKWORD;
		case KC_DEL: return T_DELWORD;
		case 'L': case 'l': return T_SELECTLINE;
		}
		break;
	case KM_ALT:
		switch(key) {
		case KC_UP: return T_LINEUP;
		case KC_DOWN: return T_LINEDOWN;
		}
		break;
	}
	return 0;
}

int
command_option(int a)
{
	switch(a) {
	case A_WRAP: return OPT_WRAP;
	case A_AUTOINDENT: return OPT_AUTOINDENT;
	case A_SHOWTABS: return OPT_SHOWTABS;
	case A_SHOWEOL: return OPT_SHOWEOL;
	case A_SHOWEOF: return OPT_SHOWEOF;
	case A_LINENUMS: return OPT_LINENUMS;
	case A_RELNUMS: return OPT_RELNUMS;
	case A_CURLINE: return OPT_CURLINE;
	case A_SYNTAX: return OPT_SYNTAX;
	case A_MATCHBR: return OPT_MATCHBR;
	case A_BSINDENT: return OPT_BSINDENT;
	case A_GUIDES: return OPT_GUIDES;
	}
	return -1;
}

int
command_checked(int a)
{
	int opt = command_option(a);

	if(a >= A_THEMESYS && a <= A_THEMEDARK)
		return settings_theme() == a - A_THEMESYS;
	return docs && opt >= 0 && *doc_option(docs, opt);
}

int
command_do(int a)
{
	if(a >= A_THEMESYS && a <= A_THEMEDARK) {
		settings_set_theme(a - A_THEMESYS);
		face_settings();
		rows_stale = 1;
		bar_stale = 1;
		return 1;
	}
	if(command_option(a) >= 0) {
		if(docs)
			settings_toggle(command_option(a));	/* on or off, and kept */
		return 1;
	}
	if(a == A_NEW) {
		doc_new();
		return 1;
	}
	if(docs == 0)
		return 0;
	switch(a) {
	case A_UNDO: cmd_undo(0); break;
	case A_REDO: cmd_undo(1); break;
	case A_CUT: cmd_cut(1); break;
	case A_COPY: cmd_cut(0); break;
	case A_PASTE: if(!face_paste()) cmd_paste(); break;
	case A_SELALL: cmd_selectall(); break;
	case A_DELHEAD: cmd_delete_linepart(0); break;
	case A_DELTAIL: cmd_delete_linepart(1); break;
	case A_MARK: cmd_mark(0); break;
	case A_JUMPMARK: cmd_mark(1); break;
	case A_FINDNEXT: search_execute(SEARCH); break;
	case A_COMPLETE: complete_start(); break;
	case A_GOMATCH: cmd_gomatch(); break;
	case A_MCNEXT: mc_next(); break;
	case A_MCUP: mc_vertical(-1); break;
	case A_MCDOWN: mc_vertical(1); break;
	case A_BACK: jump_go(-1); break;
	case A_FORWARD: jump_go(1); break;
	case A_EXPAND: cmd_expand(1); break;
	case A_SHRINK: cmd_expand(0); break;
	default:
		return 0;
	}
	cursor_visible();
	return 1;
}
