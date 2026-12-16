/* wmed, the console mode of Waymaker's text editor: what the menus and
 * the shortcuts do, and the passes over the screen. */
#include <string.h>
#include "console.h"
#include "../core/mem.h"

struct state st;

#define COUNT_STEP	((pos_t)1 << 20)	/* the bytes counted between keys */

/* --- what the text layer asks of the console ---------------------------- */

void
face_again(void)
{
	ui_again = 1;
}

void
face_clipboard(const char *s, size_t n)
{
	term_clipboard(s, n);	/* the terminal's (OSC 52) */
	ui_clip = s;		/* what Ctrl+V pastes in an edit line */
	ui_cliplen = n;
}

/* the terminal pastes the desktop's clipboard itself (bracketed paste) */
int
face_paste(void)
{
	return 0;
}

void
face_settings(void)
{
	term_set_theme(settings_theme());
	scr_redraw();
}

/* --- Save and Exit ------------------------------------------------------- */

void
draw_save(void)
{
	st.wants_save = 0;
	if(docs == 0)
		return;
	if(docs->path)
		doc_save(docs->path);
	else
		picker_open(PICK_SAVEAS);	/* no name: Save As */
	ui_again = 1;
}

void
draw_exit(void)
{
	while(docs) {
		if(buf_dirty(B)) {
			st.wants_close = 1;
			return;
		}
		doc_close();
	}
	st.exit = 1;
}

/* --- the commands -------------------------------------------------------- */

void
app_action(int a)
{
	ui_again = 1;
	if(command_do(a))	/* nothing asked: done */
		return;
	switch(a) {
	case A_OPEN:
		picker_open(PICK_OPEN);
		return;
	case A_FINDFILE:
	case A_FINDTEXT:
		finder_open(a == A_FINDFILE ? FINDER_FILES : FINDER_TEXT);
		return;
	case A_OPENFOLDER:
		picker_open(PICK_FOLDER);
		return;
	case A_EXPLORER:	/* the column shown or hidden */
		explorer_toggle();
		return;
	case A_EXIT:
		st.wants_exit = 1;
		return;
	case A_PREFS:	/* opens the settings as a document: none needed before */
		settings_open();
		return;
	}
	if(docs == 0)
		return;
	switch(a) {
	case A_SAVE:
		st.wants_save = 1;
		break;
	case A_SAVEAS:
		picker_open(PICK_SAVEAS);
		break;
	case A_ENCODING:
		st.wants_indent = 0;
		st.wants_enc = 1;
		break;
	case A_CLOSE:
		st.wants_close = 1;
		break;
	case A_FIND:
	case A_REPLACE:
		st.search = a == A_FIND ? SEARCH_FIND : SEARCH_REPLACE;
		st.search_focus = 1;
		break;
	case A_FILTER:
		st.wants_filter = 1;
		break;
	case A_STATUS:
		st.wants_status = 1;
		break;
	case A_GOTOFILE:	/* the panel of Open File in Project, of the open documents */
		finder_open(FINDER_DOCS);
		break;
	case A_GOTO:
		st.wants_goto = 1;
		break;
	}
}

int
key_split(kcode k, int *mods, unsigned long *key)
{
	static const unsigned long named[] = {
		KC_UP, KC_DOWN, KC_LEFT, KC_RIGHT, KC_HOME, KC_END, KC_PGUP, KC_PGDN,
		KC_INS, KC_DEL, KC_F3
	};
	kcode c = K_CODE(k);

	*mods = (k & K_SHIFT ? KM_SHIFT : 0) | (k & K_CTRL ? KM_CTRL : 0) | (k & K_ALT ? KM_ALT : 0);
	if(c >= K_UP && c <= K_F3)
		*key = named[c - K_UP];
	else if(c >= K_FIRST)
		return 0;	/* the mouse, a paste, a new size: no key */
	else if(c == 8 || ((k & K_CTRL) && c == 'H' && !(k & K_SHIFT)))
		*key = KC_BACKSPACE;	/* a terminal sends Ctrl+Backspace as ^H */
	else if(c == 13)
		*key = KC_ENTER;
	else if(c == 9)
		*key = KC_TAB;
	else if(c == 27)
		*key = KC_ESC;
	else
		*key = c >= 'a' && c <= 'z' ? (unsigned long)(c - 'a' + 'A') : (unsigned long)c;
	return 1;
}

/* the command of a shortcut that works wherever the focus is: A_NONE if
 * none (those of the text are the text area's: view.c) */
static int
shortcut(kcode k)
{
	unsigned long key;
	int mods, a;

	if(!key_split(k, &mods, &key))
		return A_NONE;
	a = command_of_key(mods, key);
	return command_in_text(a) ? A_NONE : a;
}

/* --- a pass over the screen ---------------------------------------------- */

int
modal_open(void)
{
	return st.wants_close || st.wants_goto || st.picker ||
	    st.wants_filter || st.finder || st.enc_dialog || nerr;
}


static int
draw(kcode key)
{
	int sh = st.search == SEARCH_REPLACE ? 3 : st.search == SEARCH_FIND ? 2 : 0, a;
	int ex = 0, ew = scr_cols, sx1 = -1, sx2 = -1, border = -1, sw, ty;
	kcode menukey, popkey, xkey, tkey;
	int rb;

	static char over;	/* a menu or a modal was over the text */

	ui_pass(key);
	if(!modal_open() && !tabs_menu_open())
		menu_shortcut();
	if(drawing) {
		if(over)
			rows_stale = 1;
		over = modal_open() || st.menu >= 0 || st.wants_indent || st.wants_enc ||
		    complete_open() || explorer_over_text() || tabs_menu_open() || st.trash || st.overwrite;
		if(over)
			rows_stale = 1;
		if(rows_stale)
			bar_stale = 1;
	}
	/* the bar: drawn, or a menu open, or the mouse on it */
	if(drawing || (st.menu >= 0 && ui_key) ||
	   (ui_key == K_MOUSE && term_mouse.y == 0 && !modal_open()))
		draw_menubar();
	/* a menu open has the mouse first (it is over the rest, drawn after
	   it): what is under it does not see the event */
	menukey = 0;
	if(st.menu >= 0 && ui_key == K_MOUSE && term_mouse.y > 0) {
		menukey = ui_key;
		ui_key = 0;
	}
	/* so too a popup of the status bar (the encoding, the indentation):
	   a click on its buttons is its own, one elsewhere closes it */
	popkey = 0;
	if((st.wants_enc || st.wants_indent) && ui_key == K_MOUSE) {
		popkey = ui_key;
		ui_key = 0;
	}
	if(sh)
		draw_search(1);
	if(st.search == SEARCH_HIDDEN)
		sh = 0;
	/* File Changed, a row under it */
	rb = reload_shown();
	draw_reload(1 + sh);
	/* a tab's menu has the keys and the mouse (it is over the text) */
	tkey = 0;
	if(tabs_menu_open() && ui_key) {
		tkey = ui_key;
		ui_key = 0;
	}
	/* Intermediate focus-settling passes carry no key and draw nothing:
	   the editor is not traversed for them. */
	if(docs && !modal_open() && st.menu < 0 && !diffview_shown())
		complete_key();		/* the list of words has its keys first */
	/* the Explorer at a side (a column, a border), the text beside it */
	if(settings_explorer() && (sw = explorer_width()) > 0) {
		if(settings_explorer_side()) {
			ew = scr_cols - sw - 1;
			border = ew;
			sx1 = ew + 1;
			sx2 = scr_cols - 1;
		} else {
			sx1 = 0;
			sx2 = sw - 1;
			border = sw;
			ex = sw + 1;
			ew = scr_cols - ex;
		}
	}
	ty = 1 + sh + rb;
	/* the Explorer's menu has the mouse first (it is over the text) */
	xkey = 0;
	if(explorer_menu_open() && ui_key == K_MOUSE) {
		xkey = ui_key;
		ui_key = 0;
	}
	if(drawing || ui_key) {	/* the text, in its part of the screen */
		int pcx = ui_cx, pcy = ui_cy, menu = st.menu;

		scr_viewport(ex, ew);
		term_mouse.x -= ex;
		if(docs)	/* the tabs, over it */
			draw_tabs(0, ty, ew - 1);
		if(diffview_shown())	/* a file's changes in its place */
			draw_diff(docs ? ty + 1 : ty, scr_rows - 1 - (docs ? ty + 1 : ty));
		else
			draw_editor(docs ? ty + 1 : ty, scr_rows - 1 - (docs ? ty + 1 : ty));
		term_mouse.x += ex;
		scr_viewport_end();
		if((ui_cx != pcx || ui_cy != pcy) && ui_cx >= 0)
			ui_cx += ex;
		if(st.menu == CTX_MENU && menu != CTX_MENU)
			st.mx += ex;	/* its menu: where the click was */
	}
	if(xkey)
		ui_key = xkey;
	if(sx1 >= 0)	/* each pass: its focus kept */
		draw_explorer(sx1, ty, sx2, scr_rows - 2, border);
	if(tkey)
		ui_key = tkey;
	draw_tabs_menu();
	if(drawing && docs)
		draw_tabs_tip(ex);
	if(drawing && docs)
		draw_complete();
	/* the bar: drawn, or its focus, or the mouse on it (its buttons) */
	if(drawing || (ui_focus >= ID_ST_NL && ui_focus <= ID_ENC_REOPEN) ||
	   (ui_key == K_MOUSE && term_mouse.y == scr_rows - 1))
		draw_statusbar(scr_rows - 1);	/* else it shows nothing new */
	if(popkey)
		ui_key = popkey;
	draw_indent_picker(scr_rows - 1);
	draw_enc_picker(scr_rows - 1);
	if(menukey)
		ui_key = menukey;
	if(drawing || ui_key)
		draw_menus();
	else if(st.menu >= 0)
		ui_steal(ID_MENU);	/* keep focus without laying the menu out again */
	tabs_close_next();	/* a tab's menu closes them one after another */
	if(st.wants_close)
		draw_unsaved();
	if(st.wants_exit)
		draw_exit();
	if(st.wants_goto)
		draw_goto();
	if(st.wants_filter)
		draw_filter();
	if(st.finder)
		draw_finder();
	if(st.enc_dialog)
		draw_enc_dialog();
	if(st.picker)
		draw_picker();
	if(st.overwrite)
		draw_overwrite();
	if(st.trash)
		draw_trash();
	if(st.wants_save)
		draw_save();
	if(nerr)
		draw_errors();
	if(ui_key && ui_key != K_MOUSE && ui_key != K_NONE && !modal_open() &&
	   (a = shortcut(ui_key)) != A_NONE) {
		ui_key = 0;
		app_action(a);
	}
	return ui_end(diffview_shown() ? ID_DIFF : docs ? ID_EDITOR : ID_NONE);
}

int
main(int argc, char **argv)
{
	int cols, rows, i, r;
	int changed;
	kcode key = K_NONE;

	text_tr = tr;	/* the text layer's messages in the user's language */
	r = app_start(argc, argv, &cols, &rows);
	if(r >= 0)
		return r;
	if(!scr_init(cols, rows)) {
		term_close();
		plat_print(plat_name);
		plat_print(_(": out of memory"));
		plat_print("\r\n");
		return 1;
	}
	ui_focus = ID_EDITOR;
	if(docs)
		cursor_visible();
	while(!st.exit) {
		drawing = 0;	/* the text is shown in the last pass only */
		draw(key);
		for(i = 0; i < 4 && ui_again && !st.exit; i++)
			draw(K_NONE);
		if(st.exit)
			break;
		drawing = 1;
		draw(K_NONE);
		/* Flush every incremental update before waiting for a key, so
		   a held arrow never outruns the visible cursor. */
		scr_flush();
		term_cursor(ui_cx, ui_cy, ui_cx >= 0, ui_cbar);
		if(docs)
			term_title(docs->name, buf_dirty(B));
		file_idle();
		/* another program changed the file, or cut it while mapped */
		if(file_lost()) {
			error(_("Part of a file was lost: another program cut it"), 0);
			key = K_NONE;
			continue;
		}
		/* another program changed the file: asked in a row over the
		   text, Reload or Keep (when nothing here is unsaved); else
		   said, the changes here kept */
		if(!modal_open() && (changed = doc_disk_changed()) != DISK_SAME) {
			if(changed == DISK_CHANGED)
				reload_ask();
			key = K_NONE;
			continue;
		}
		/* Open Changes: the file or git's index written, compared again */
		if(diffview_shown()) {
			diffview_follow();
			if(ui_again) {
				key = K_NONE;
				continue;
			}
		}
		/* idle: the finder walks and searches a slice at a time */
		if(finder_busy()) {
			finder_work(term_keyready);
			ui_again = 1;
			if(!term_keyready()) {
				key = K_NONE;
				continue;
			}
		}
		/* idle: the Explorer's search walks the folders, the same */
		if(explorer_busy()) {
			explorer_work();
			if(!term_keyready()) {
				key = K_NONE;
				continue;
			}
		}
		/* idle: the end of a long line shown looked for a step at a
		   time, then the rows after it drawn */
		if(rows_partial != POS_NONE) {
			while(!term_keyready() && rows_step())
				;
			if(!term_keyready()) {
				ui_again = 1;
				key = K_NONE;
				continue;
			}
		}
		/* idle: the lines counted a slice at a time; drawn again every
		   so often (the numbers, the progress), and when all are */
		if(docs && D->linenums && !buf_lines_known()) {
			for(i = 0; i < 32 && !term_keyready() && buf_count_step(COUNT_STEP); i++)
				;
			if(!term_keyready()) {
				key = K_NONE;
				continue;
			}
		}
		do {	/* a move of the mouse matters only to an open menu, and
			   onto a button or off one (its hover); the pointer
			   follows the cell under it */
			key = term_key();
			if(key == K_MOUSE)
				scr_pointer(term_mouse.x, term_mouse.y);
		} while(key == K_MOUSE && term_mouse.kind == M_MOVE && st.menu < 0 && !tabs_menu_open() &&
		    !explorer_mouse_matters(term_mouse.x, term_mouse.y) &&
		    !tabs_mouse_matters(term_mouse.x, term_mouse.y) &&
		    !ui_hover_moved(term_mouse.x, term_mouse.y));
		if(key == K_RESIZE) {	/* a new size: all of it drawn again */
			if(term_size(&cols, &rows) && !scr_init(cols, rows))
				break;
			rows_stale = 1;
			bar_stale = 1;
			ui_scrollbar_again();
			ui_hscrollbar_again();
		}
	}
	term_close();
	return 0;
}
