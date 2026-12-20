/* File > Explorer (Ctrl+E): the project's folder as a tree in a column
 * at a side of the text, as the window's side bar has it: shown or
 * hidden (the settings keep it, the window's too), the text beside it.
 * Its heading, a search of the names under the folder (Search:), the
 * project's row (its chevron: all of it closed or open; at its right,
 * while the mouse is over the column, New File, New Folder, Refresh,
 * Collapse Folders) and under it the folders and files, the active
 * document's shown.
 *
 *   Up, Down, PgUp, PgDn, Home, End   choose
 *   Enter, a click   a folder: opened or closed; a file: opened in the
 *           editor, the keys to it
 *   Right   a folder opened (again: to its first); a file opened, the keys
 *           still here   Left  closed (again: to the folder it is in)
 *   Up above the first found, Left: back to the search
 *   Ctrl+D  Open Changes: a modified file beside what git keeps of it
 *   Alt+O   Set as Project Folder
 *   F2  Rename   Del  Move to Trash   Shift+Del  Delete Permanently
 *           (in the menu: Delete Permanently in place of Move to Trash
 *           while Shift is held)
 *   Ctrl+X  Cut   Ctrl+C  Copy   Ctrl+V  Paste
 *   Alt+Enter  Properties    F5  Read again    Alt+H  Hidden
 *   Alt+C   Collapse All
 *   Shift+F10  the menu of the one chosen (the right button: of the one
 *           under the mouse)
 *   Esc     the search emptied; nothing typed: back to the text
 *
 * The search looks in all that is under the folder (a folder at a time,
 * while the editor is idle: the nearest first), by a fuzzy match of the
 * path, the best first.  What asks for a name (a new file or folder, a
 * new name, where to copy or move to) asks it in the field of the search:
 * Enter does it, Esc does not.  The border between it and the text is
 * dragged by the mouse. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "../text/project.h"
#include "../core/mem.h"

#define PREVIEW_MIN	72	/* narrower: no preview */
#define WHEEL		3
#define SPLIT_MIN	14	/* the narrowest the tree or the preview is */
#define FOUND_MAX	300000	/* the search: the most entries found */
#define SLICE		30	/* ms: the search's walk, a turn */
#define HIST_MAX	32

static struct tree T;		/* the folder shown, its rows, the search */
static int sel, top, hov = -1;
static char stale;		/* the rows made again */
static char keep[PATH_MAX_];	/* to be chosen once they are */
static struct edl query;

enum { ASK_NONE, ASK_NEWDIR, ASK_RENAME, ASK_COPYTO, ASK_MOVETO, ASK_NEWFILE, ASK_PASTE };
static int ask;			/* the field asks for a name */
static struct edl answer;
static char ask_path[PATH_MAX_];	/* of what: the folder of a new one, or
					   what is renamed, copied, moved */
static char ask_dir[PATH_MAX_];	/* a copy pasted: the folder it goes to */

static char *xdel;		/* Shift+Del: what is asked to be deleted for good */
static char *xclip;		/* Cut or Copy: the path; Paste takes it */
static char xcut;

static char props;		/* Properties is shown */
#define PROPS_MAX	9
static const char *plabel[PROPS_MAX];	/* in the language of the session */
static char pvalue[PROPS_MAX][PATH_MAX_ + 32];
static int nprops;

static struct popmenu xm;	/* its menu (the right button, Shift+F10) */
static int cm_row;		/* what it is of (-1: the folder shown) */
static char cm_forever;		/* Shift held: Delete Permanently in place of
				   Move to Trash */
static char cm_shift_up;	/* opened by Shift+F10: Shift followed once
				   it is let go */

static struct tnode *follow;	/* chosen: stays chosen while more are found */

static char rootClosed;		/* the project's row closed: its files not shown */
static char followed[PATH_MAX_];	/* the active document, last shown */
static unsigned gen;		/* project_gen of the root shown */
static int width = -1;		/* its columns (the border dragged); -1: as it opens */
static char resizing;		/* the border is dragged */
static int tool_hover = -1;	/* the button under the mouse, -1 none */
static int mx_last = -1, my_last = -1;	/* where the mouse was last */
static int cx1, cy1, cx2, cy2;	/* the column, as drawn last */

int
explorer_busy(void)
{
	return settings_explorer() && T.root && T.walking && query.len > 0 && !ask;
}

void
explorer_work(void)
{
	tree_walk(&T, SLICE, term_keyready);
	follow = sel > 0 && sel < T.nrows ? T.rows[sel] : 0;	/* stays chosen */
	stale = 1;
	ui_again = 1;
}

static void
rebuild(void)
{
	int searching, r;

	query.s[query.len] = 0;
	searching = query.len > 0;
	tree_rows(&T, query.s, 0);
	stale = 0;
	if(keep[0]) {
		if((r = tree_row_of(&T, keep)) >= 0)
			sel = r;
		keep[0] = 0;
	} else if(follow) {	/* more found: the one chosen kept */
		for(r = 0; r < T.nrows && T.rows[r] != follow; r++)
			;
		sel = r < T.nrows ? r : 0;
	} else if(searching)	/* the best */
		sel = 0;
	follow = 0;
	if(sel >= T.nrows)
		sel = T.nrows - 1;
	if(sel < 0)
		sel = 0;
	hov = -1;
}

/* the folder shown is now dir */
static void
set_root(const char *dir)
{
	if(!tree_set_root(&T, dir))
		return;		/* said why */
	hov = -1;
	edl_set(&query, "");
	sel = top = 0;
	followed[0] = 0;
	stale = 1;
}

/* the folder shown or what is in it changed: read again, path (if any)
 * chosen and seen */
void
explorer_changed(void)
{
	if(T.root) {
		if(!keep[0] && sel < T.nrows && T.rows[sel])
			tree_path(T.rows[sel], keep);
		hov = -1;
		tree_reload(&T);	/* the rows: none until made again */
		stale = 1;
	}
	ui_again = 1;
}

static void
changed_to(const char *path)
{
	explorer_changed();
	if(path) {
		tree_reveal(&T, path);
		strcpy(keep, path);
	}
}

/* the project's folder, read again when it is another */
static void
follow_project(void)
{
	char root[PATH_MAX_ + 2];

	if(T.root && gen == project_gen)
		return;
	gen = project_gen;
	project_root(root, sizeof root);
	if(T.root && strcmp(root, T.root->name) == 0)
		return;
	tree_free(&T);
	set_root(root);
	rootClosed = 0;
}

int
explorer_focused(void)
{
	return ui_focus == ID_X_LIST || ui_focus == ID_X_NAME;
}

/* File > Explorer: shown (the keys to it) or hidden (to the text) */
void
explorer_toggle(void)
{
	if(!settings_explorer()) {
		settings_set_explorer(1);
		gen = project_gen - 1;	/* the project's folder read as it is now */
		follow_project();
		ui_steal(ID_X_LIST);
	} else {
		explorer_close();
		settings_set_explorer(0);
		if(docs)
			ui_steal(ID_EDITOR);
	}
	rows_stale = 1;
	bar_stale = 1;
	ui_again = 1;
}

/* the active document's file chosen in the tree (a tab's Reveal in
 * Explorer), the keys to it */
void
explorer_reveal(void)
{
	if(!settings_explorer())
		return;
	edl_set(&query, "");
	followed[0] = 0;	/* shown again, chosen */
	stale = 1;
	ui_steal(ID_X_LIST);
	ui_again = 1;
}

void
explorer_focus(void)
{
	if(settings_explorer())
		ui_steal(ID_X_LIST);
}

void
explorer_close(void)
{
	mem_free(xdel);
	xdel = 0;
	ask = ASK_NONE;
	xm.open = props = 0;
	edl_set(&query, "");
	stale = 1;
	ui_again = 1;
}

/* its columns: as wide as dragged, else a quarter of the screen; the text
 * keeps some room */
int
explorer_width(void)
{
	int w = width >= 0 ? width : scr_cols / 4;

	if(w < 20)
		w = 20;
	if(w > 60)
		w = 60;
	if(w > scr_cols - 30)
		w = scr_cols - 30;
	return w < 8 ? 0 : w;
}

int
explorer_menu_open(void)
{
	return settings_explorer() && xm.open;
}

int
explorer_over_text(void)
{
	return settings_explorer() && (xm.open || props || xdel);
}

/* a move of the mouse that matters to it: over it, onto it or off it */
int
explorer_mouse_matters(int x, int y)
{
	int in = x >= cx1 && x <= cx2 + 1 && y >= cy1 && y <= cy2;
	int was = mx_last >= cx1 && mx_last <= cx2 + 1 && my_last >= cy1 && my_last <= cy2;

	return settings_explorer() && (in || was || resizing);
}

/* --- what is done to them ------------------------------------------------- */

/* the path of row r (-1: the folder shown): 0 for .., or none */
static int
row_path(int r, char *out)
{
	if(r < 0) {
		strcpy(out, T.root->name);
		return 2;
	}
	if(r >= T.nrows || T.rows[r] == 0)
		return 0;
	tree_path(T.rows[r], out);
	return 1;
}

/* the folder of row r: itself, or the one it is in */
static void
row_folder(int r, char *out)
{
	char path[PATH_MAX_ + 2];

	if(r >= 0 && r < T.nrows && T.rows[r] && T.rows[r]->dir)
		tree_path(T.rows[r], out);
	else if(r >= 0 && r < T.nrows && T.rows[r]) {
		tree_path(T.rows[r], path);
		fs_parent(path, out);
	} else
		strcpy(out, T.root->name);
}

static void
why(const char *what, const char *reason, const char *path)
{
	char msg[200];

	strcpy(msg, _(what));
	strcat(msg, " (");
	strncat(msg, reason, 120);
	strcat(msg, "): ");
	error(msg, path);
}

/* from copied or moved to to (a name, not a folder to put it in); a copy
 * onto itself is given a free name */
static int
transfer(const char *from, const char *to, int move)
{
	char done[PATH_MAX_ + 2];

	if(!fs_transfer(from, to, move, done)) {
		changed_to(0);	/* what is there now */
		return 0;
	}
	changed_to(done[0] ? done : 0);
	return 1;
}

static void
do_paste(int r)
{
	char dir[PATH_MAX_ + 2], to[PATH_MAX_ + 2];

	if(xclip == 0) {
		error(_("Cut or copy a file or a folder first (Ctrl+X, Ctrl+C)"), 0);
		return;
	}
	if(file_kind(xclip) == 0) {
		error(_("It is no longer there: "), xclip);
		mem_free(xclip);
		xclip = 0;
		return;
	}
	row_folder(r, dir);
	path_join(to, dir, path_last(xclip));
	path_normalize(to);
	if(xcut && strcmp(to, xclip) == 0)
		return;		/* where it is */
	if(!xcut && file_kind(to) != 0) {	/* the name taken: asked, as New
						   File does, the free one at first */
		if(!fs_copy_name(to, to)) {
			error(_("No name is free for a copy of "), xclip);
			return;
		}
		strcpy(ask_path, xclip);
		strcpy(ask_dir, dir);
		edl_set(&answer, path_last(to));
		ask = ASK_PASTE;
		xm.open = 0;
		ui_steal(ID_X_NAME);
		return;
	}
	if(transfer(xclip, to, xcut) && xcut) {
		mem_free(xclip);	/* moved: no more to paste */
		xclip = 0;
	}
}

static void
do_clip(int r, int cut)
{
	char path[PATH_MAX_ + 2];

	if(row_path(r, path) != 1) {
		error(_("Choose a file or a folder in the tree"), 0);
		return;
	}
	mem_free(xclip);
	xclip = mem_strdup(path);
	xcut = (char)cut;
}

static void
do_trash(int r)
{
	char path[PATH_MAX_ + 2];

	if(row_path(r, path) != 1) {
		error(_("Choose a folder or a file in the tree to move to the Trash"), 0);
		return;
	}
	if(fs_trash_refused(path))
		return;
	mem_free(st.trash);
	st.trash = mem_strdup(path);	/* dialogs.c asks, Yes: explorer_changed */
}

/* Shift+Del: row r deleted for good, once Yes is said (draw_delete) */
static void
do_delete(int r)
{
	char path[PATH_MAX_ + 2];

	if(row_path(r, path) != 1) {
		error(_("Choose a folder or a file in the tree to delete"), 0);
		return;
	}
	if(fs_trash_refused(path))	/* the project, the home, what is open */
		return;
	mem_free(xdel);
	xdel = mem_strdup(path);
}

/* the question before it: Yes deletes, No does not */
static void
draw_delete(void)
{
	static char line[PATH_MAX_ + 160];
	const char *msg[2], *fail;
	int dir = file_kind(xdel) == 2, r;

	snprintf(line, sizeof line, dir ? _("Delete the folder \"%s\" and all that is in it permanently?") :
		 _("Delete the file \"%s\" permanently?"), path_last(xdel));
	msg[0] = line;
	msg[1] = _("It does not go to the Trash: it cannot be undone.");
	r = msgbox(_("Delete Permanently"), msg, 2, MB_YESNO, S_ALERT);
	if(r < 0)
		return;
	if(r == 0 && !fs_trash_refused(xdel)) {	/* again: things may have changed */
		if((fail = plat_delete(xdel)) != 0)
			why(N_("Cannot delete"), fail, xdel);
		else
			doc_close_within(xdel);	/* its tabs: what they showed is gone */
		if(xclip && fs_within(xclip, xdel)) {	/* gone: nothing to paste */
			mem_free(xclip);
			xclip = 0;
		}
		explorer_changed();
	}
	mem_free(xdel);
	xdel = 0;
	ui_steal(ID_X_LIST);
	ui_again = 1;
}

/* the field asks for a name: what for (k), of row r */
static void
ask_begin(int k, int r)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2];
	size_t n;

	if(k == ASK_NEWDIR) {
		row_folder(r, ask_path);
		edl_set(&answer, "");
	} else if(k == ASK_NEWFILE) {	/* the editor's name, to be changed */
		row_folder(r, ask_path);
		fs_untitled(ask_path, dir);
		edl_set_chosen(&answer, dir);
	} else {
		if(row_path(r, path) != 1) {
			error(_("Choose a file or a folder in the tree"), 0);
			return;
		}
		strcpy(ask_path, path);
		if(k == ASK_RENAME)
			edl_set(&answer, path_last(path));
		else {	/* the folder it is in, to be changed */
			fs_parent(path, dir);
			n = strlen(dir);
			if(n && !issep(dir[n - 1]))
				dir[n++] = path_sep, dir[n] = 0;
			edl_set(&answer, dir);
		}
	}
	ask = k;
	xm.open = 0;
	ui_steal(ID_X_NAME);
}

/* Enter in the field: done (0: the field asks again) */
static int
ask_done(void)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2];
	const char *name, *r;

	answer.s[answer.len] = 0;
	name = answer.s;
	switch(ask) {
	case ASK_NEWDIR:
		if(*name == 0)
			return 1;
		if(fs_bad_name(name))
			return 0;
		path_join(path, ask_path, name);
		path_normalize(path);
		if((r = dir_make(path)) != 0) {
			why(N_("Cannot make the folder"), r, path);
			return 0;
		}
		changed_to(path);
		return 1;
	case ASK_NEWFILE:
		if(*name == 0)
			return 1;
		if(fs_bad_name(name))
			return 0;
		path_join(path, ask_path, name);
		path_normalize(path);
		if(!fs_make_file(path))
			return 0;
		changed_to(path);
		diffview_hide();
		if(doc_open(path)) {	/* a new file: written in at once (an error is said) */
			strcpy(followed, path);
			ui_steal(ID_EDITOR);
			cursor_visible();
		}
		return 1;
	case ASK_PASTE:
		if(*name == 0)
			return 1;
		if(fs_bad_name(name))
			return 0;
		if(file_kind(ask_path) == 0) {
			error(_("It is no longer there: "), ask_path);
			return 1;
		}
		path_join(path, ask_dir, name);
		path_normalize(path);
		if(strcmp(path, ask_path) != 0 && file_kind(path) != 0) {
			error(_("There is one of that name already: "), path);
			return 0;
		}
		return transfer(ask_path, path, 0);
	case ASK_RENAME:
		if(*name == 0 || strcmp(name, path_last(ask_path)) == 0)
			return 1;
		if(fs_bad_name(name))
			return 0;
		fs_parent(ask_path, dir);
		path_join(path, dir, name);
		path_normalize(path);
		return transfer(ask_path, path, 1);
	case ASK_COPYTO:
	case ASK_MOVETO:
		if(*name == 0)
			return 1;
		/* ~/ the home; relative: to the folder shown */
		if(name[0] == '~' && (name[1] == 0 || issep(name[1])) && getenv("HOME"))
			path_join(path, getenv("HOME"), name[1] ? name + 2 : "");
		else
			path_join(path, T.root->name, name);
		path_normalize(path);
		if(file_kind(path) == 2) {	/* a folder: into it */
			strcpy(dir, path);
			path_join(path, dir, path_last(ask_path));
			path_normalize(path);
		} else {
			fs_parent(path, dir);
			if(file_kind(dir) != 2) {
				error(_("No such folder: "), dir);
				return 0;
			}
		}
		return transfer(ask_path, path, ask == ASK_MOVETO);
	}
	return 1;
}

static void
prop(const char *label, const char *value)
{
	size_t n = strlen(value);

	if(nprops >= PROPS_MAX)
		return;
	if(n >= sizeof pvalue[0])
		n = sizeof pvalue[0] - 1;
	plabel[nprops] = label;
	memcpy(pvalue[nprops], value, n);
	pvalue[nprops][n] = 0;
	nprops++;
}

static void
do_props(int r)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], v[PATH_MAX_ + 64], size[64];
	struct file_info fi;
	pos_t files, dirs, bytes;
	int whole;

	if(row_path(r, path) == 0)
		return;
	if(!file_info(path, &fi)) {
		error(_("Cannot read: "), path);
		return;
	}
	nprops = 0;
	prop(_("Name"), path[rootlen(path)] ? path_last(path) : path);
	prop(_("Kind"), fi.kind == 2 ? (fi.link ? _("Link to a folder") : _("Folder")) :
	    fi.kind == 1 ? (fi.link ? _("Link to a file") : _("File")) : _("Other"));
	fs_parent(path, dir);
	prop(_("Location"), dir);
	if(fi.link)
		prop(_("Points to"), fi.target);
	if(fi.kind == 2) {	/* "> ": more, too many to count */
		whole = dir_usage(path, &files, &dirs, &bytes, 2000);
		fs_size_text(bytes, size);
		snprintf(v, sizeof v, "%s%s, %lu %s, %lu %s", whole ? "" : "> ", size,
		    (unsigned long)files, _("files"), (unsigned long)dirs, _("folders"));
		prop(_("Size"), v);
	} else if(fi.kind == 1) {
		fs_size_text(fi.size, v);
		prop(_("Size"), v);
	}
	prop(_("Modified"), fi.modified);
	prop(_("Permissions"), fi.mode);
	prop(_("Owner"), fi.owner);
	props = 1;
}

/* a folder of the tree opened or closed (Right, Left, its arrow) */
static void
toggle(int r)
{
	struct tnode *n;

	if(r < 0 || r >= T.nrows || (n = T.rows[r]) == 0 || !n->dir || n->up == 0)
		return;
	n->open = !n->open;
	stale = 1;
	tree_path(n, keep);
}

/* one found by the search shown in the tree: the search emptied, the
 * folders down to it opened */
static void
show_in_tree(int r)
{
	char path[PATH_MAX_ + 2];

	if(r < 0 || r >= T.nrows || T.rows[r] == 0)
		return;
	tree_path(T.rows[r], path);
	edl_set(&query, "");
	tree_reveal(&T, path);
	strcpy(keep, path);
	stale = 1;
}

/* the file of row r opened in the editor (the text, not its changes), the
 * keys to it; keep: they stay here, to go on choosing */
static void
open_file(int r, int keep)
{
	char path[PATH_MAX_ + 2];

	if(r < 0 || r >= T.nrows || T.rows[r] == 0 || T.rows[r]->dir)
		return;
	tree_path(T.rows[r], path);
	diffview_hide();
	if(doc_open(path)) {	/* an error is said */
		strcpy(followed, path);	/* shown already */
		if(!keep)
			ui_steal(ID_EDITOR);
		cursor_visible();
	}
}

/* a row taken (Enter, a click, Open): a folder opened or closed (one
 * found by the search: shown in the tree); a file opened in the editor,
 * the keys to it */
static void
activate(int r)
{
	struct tnode *n;

	if(r < 0 || r >= T.nrows || (n = T.rows[r]) == 0)
		return;
	if(n->dir) {
		if(n->up == 0)
			show_in_tree(r);
		else
			toggle(r);
		return;
	}
	open_file(r, 0);
}

/* Collapse All: every folder closed; the one chosen, or the folder of the
 * folder shown it is in, stays chosen */
static void
collapse_all(void)
{
	struct tnode *n = sel < T.nrows ? T.rows[sel] : 0;

	if(query.len) {		/* back to the tree */
		edl_set(&query, "");
		n = 0;
	}
	while(n && n->up && n->up != T.root)
		n = n->up;
	if(n && n->up)
		tree_path(n, keep);
	tree_collapse(&T);
	stale = 1;
	ui_again = 1;
}

/* Set as Project Folder: the folder of row r (-1: the one shown) is the
 * project's (Open Project Folder, Alt+P, Alt+/ look there) */
static void
set_project(int r)
{
	char path[PATH_MAX_ + 2];

	if(row_path(r, path) == 0 || file_kind(path) != 2)
		return;
	project_set(path);	/* an error is said */
}

/* --- the menu (the right button, Shift+F10) ------------------------------ */

/* as the window's side bar has it (popmenu.c) */
enum { C_OPEN, C_CHANGES, C_S0, C_NEWFILE, C_NEWDIR, C_S1, C_CUT, C_COPY, C_PASTE, C_S2, C_COPYPATH,
	C_COPYREL, C_S3, C_RENAME, C_COPYTO, C_MOVETO, C_TRASH, C_DELETE, C_S4, C_PROJECT, C_TERMINAL, C_REVEAL,
	C_COLLAPSE, C_HIDDEN, C_IGNORED, C_RIGHT, C_S5, C_PROPS, C_COUNT };
static const struct popitem cm_items[C_COUNT] = {
	{ N_("Open"), "Enter" },
	{ N_("Open Changes"), "Ctrl+D" },
	{ "-", "" },
	{ N_("New File..."), "" },
	{ N_("New Folder..."), "" },
	{ "-", "" },
	{ N_("Cut"), "Ctrl+X" },
	{ N_("Copy"), "Ctrl+C" },
	{ N_("Paste"), "Ctrl+V" },
	{ "-", "" },
	{ N_("Copy Path"), "" },
	{ N_("Copy Relative Path"), "" },
	{ "-", "" },
	{ N_("Rename..."), "F2" },
	{ N_("Copy To..."), "" },
	{ N_("Move To..."), "" },
	{ N_("Move to Trash"), "Del" },
	{ N_("Delete Permanently"), "Shift+Del" },
	{ "-", "" },
	{ N_("Set as Project Folder"), "" },
	{ N_("Open Terminal Here"), "" },
	{ N_("Reveal Active File"), "" },
	{ N_("Collapse All"), "" },
	{ N_("Show Hidden Files"), "" },
	{ N_("Show Ignored Files"), "" },
	{ N_("Explorer at the Right"), "" },
	{ "-", "" },
	{ N_("Properties"), "Alt+Enter" },
};

/* the items checked: on now */
static int
cm_checked(int i)
{
	return i == C_HIDDEN ? show_hidden != 0 : i == C_IGNORED ? show_ignored != 0 : i == C_RIGHT ? settings_explorer_side() == 1 : 0;
}

/* Copy Path, Copy Relative Path (from the project's folder): to the
 * clipboard, the editor's and the system's */
static void
copy_path(int r, int relative)
{
	char path[PATH_MAX_ + 2];
	const char *p = path;
	size_t n;

	if(row_path(r, path) == 0)
		return;
	n = strlen(T.root->name);
	if(relative && fs_within(path, T.root->name)) {
		p = path + n;
		while(issep(*p))
			p++;
		if(*p == 0)
			p = ".";
	}
	clip_set(p, (pos_t)strlen(p), 0);
}

/* a file git has, modified (a new one: nothing to compare) */
static int
has_changes(int r)
{
	return r >= 0 && r < T.nrows && T.rows[r] && !T.rows[r]->dir && T.rows[r]->vcs == VCS_MODIFIED;
}

static int
cm_usable(int i)
{
	int thing = cm_row >= 0 && cm_row < T.nrows && T.rows[cm_row];

	switch(i) {
	case C_NEWDIR:
	case C_NEWFILE:
	case C_COLLAPSE:
	case C_HIDDEN:
	case C_IGNORED:
	case C_RIGHT:
	case C_COPYPATH:
	case C_COPYREL:
	case C_TERMINAL:	/* the folder of the row, or the one shown */
		return 1;
	case C_CHANGES:
		return has_changes(cm_row);
	case C_REVEAL:
		return docs && D->path && T.root && fs_within(D->path, T.root->name);
	case C_PASTE:
		return xclip != 0;
	case C_PROPS:
		return cm_row < 0 || thing;
	case C_PROJECT:		/* a folder, or the one shown */
		return cm_row < 0 || (thing && T.rows[cm_row]->dir);
	}
	return thing;
}

/* Move to Trash, or Delete Permanently in its place while Shift is held
 * (as Shift+Del): not chosen by a slip */
static int
cm_shown(int i)
{
	return i == C_TRASH ? !cm_forever : i == C_DELETE ? cm_forever : 1;
}

static struct popmenu xm = { cm_items, C_COUNT, cm_usable, cm_checked, 0, 0, 0, 0, 0, cm_shown };

/* Shift held or not (pressed or let go while it is open): the one shown
 * of the two, the focus on it if it was on the other */
static void
cm_shift(int held)
{
	held = held != 0;
	if(cm_shift_up) {	/* the Shift of Shift+F10: not for the menu */
		if(held)
			return;
		cm_shift_up = 0;
	}
	if(held == cm_forever)
		return;
	cm_forever = (char)held;
	if(xm.sel == (held ? C_TRASH : C_DELETE))
		xm.sel = held ? C_DELETE : C_TRASH;
	ui_again = 1;
}

/* the menu of row r at x, y; shift: Shift held as it opens (by the
 * mouse; -1: by Shift+F10, Shift followed once it is let go) */
static void
cm_open(int r, int x, int y, int shift)
{
	cm_row = r;
	cm_forever = shift > 0;
	cm_shift_up = shift < 0;
	popmenu_open(&xm, x, y);
}

/* Open Terminal Here: the person's shell in the folder of row r, in
 * place of the editor; exit in it, back here */
static void
open_terminal(int r)
{
	char dir[PATH_MAX_ + 2];

	row_folder(r, dir);
	if(!term_shell(dir))
		error(_("The terminal could not be started"), 0);
	scr_redraw();	/* the screen was the shell's: all of it sent again */
}

/* the changes of row r's file, in place of the text */
static void
open_changes(int r)
{
	char path[PATH_MAX_ + 2];

	if(!has_changes(r))
		return;
	tree_path(T.rows[r], path);
	if(diffview_show(path))	/* an error is said */
		strcpy(followed, path);
}

static void
cm_do(int i)
{
	int r = cm_row;

	ui_again = 1;
	switch(i) {
	case C_OPEN: activate(r); break;
	case C_CHANGES: open_changes(r); break;
	case C_PROJECT: set_project(r); break;
	case C_TERMINAL: open_terminal(r); break;
	case C_NEWFILE: ask_begin(ASK_NEWFILE, r); break;
	case C_NEWDIR: ask_begin(ASK_NEWDIR, r); break;
	case C_CUT: do_clip(r, 1); break;
	case C_COPY: do_clip(r, 0); break;
	case C_PASTE: do_paste(r); break;
	case C_COPYTO: ask_begin(ASK_COPYTO, r); break;
	case C_MOVETO: ask_begin(ASK_MOVETO, r); break;
	case C_RENAME: ask_begin(ASK_RENAME, r); break;
	case C_TRASH: do_trash(r); break;
	case C_DELETE: do_delete(r); break;
	case C_COLLAPSE: collapse_all(); break;
	case C_PROPS: do_props(r); break;
	case C_COPYPATH: copy_path(r, 0); break;
	case C_COPYREL: copy_path(r, 1); break;
	case C_REVEAL:
		edl_set(&query, "");
		followed[0] = 0;	/* shown again, chosen */
		break;
	case C_HIDDEN:
		show_hidden = !show_hidden;
		settings_find_changed();
		explorer_changed();
		break;
	case C_IGNORED:
		show_ignored = !show_ignored;
		settings_find_changed();
		explorer_changed();
		break;
	case C_RIGHT:
		settings_set_explorer_side(!settings_explorer_side());
		rows_stale = 1;
		bar_stale = 1;
		break;
	}
}

/* --- the dialog ---------------------------------------------------------- */

static void
draw_props(void)
{
	static const int okid[] = { ID_OK };
	const char *ok[1];
	int w = 30, lw = 0, i, x, y, h = nprops + 5, r;

	ok[0] = _("OK");
	for(i = 0; i < nprops; i++)
		if(utf8_width(plabel[i]) + 1 > lw)
			lw = utf8_width(plabel[i]) + 1;	/* its colon */
	for(i = 0; i < nprops; i++)
		if(lw + 1 + utf8_width(pvalue[i]) + 6 > w)
			w = lw + 1 + utf8_width(pvalue[i]) + 6;
	w = dialog_width(w);
	ui_modal_begin(_("Properties"), w, h, S_FLOAT, &x, &y);
	for(i = 0; i < nprops; i++) {
		scr_put(scr_text(x + 3, y + 2 + i, plabel[i], S_FLOAT | F_DIM, x + w - 3), y + 2 + i, ':',
		    S_FLOAT | F_DIM);
		ui_trunc(x + 3 + lw + 1, y + 2 + i, pvalue[i], S_FLOAT, x + w - 3);
	}
	r = buttons(x + 1, y + h - 2, w - 2, ok, 0, okid, 1, S_FLOAT);
	if(ui_modal_end() || r >= 0) {
		props = 0;
		ui_steal(ID_X_LIST);
		ui_again = 1;
	}
}

static int
u8len(int c)
{
	return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

/* one found by the search: its path from the folder shown, its folders
 * dim, what the query matched underlined */
static void
draw_hit(const struct tnode *n, int x, int y, int x2, int at)
{
	static unsigned char mark[PATH_MAX_];
	const char *p = tree_rel(&T, n);
	int len = (int)strlen(p), name, j, k, a, room;

	if(len >= (int)sizeof mark)
		len = (int)sizeof mark - 1;
	fz_marks(p, len, mark);
	name = (int)(path_last(p) - p);
	if(n->dir)
		scr_put(x, y, G_SCROLLRIGHT, at | F_GREY);
	x += 2;
	/* too long: its start goes (the name is what is looked for) */
	room = x2 - x + 1 - n->dir;
	j = 0;
	if(room > 1 && utf8_width(p) > room) {
		scr_put(x++, y, G_ELLIPSIS, at | F_GREY);
		while(j < len && utf8_width(p + j) > room - 1)
			j += u8len((unsigned char)p[j]);
	}
	for(; j < len && x <= x2; j += k) {
		k = u8len((unsigned char)p[j]);
		if(j + k > len)
			k = len - j;
		a = (j < name ? at | F_GREY : at) | (mark[j] ? F_UNDER : 0);
		x = scr_ntext(x, y, p + j, k, a, x2 + 1);
	}
	if(n->dir && x <= x2)
		scr_put(x, y, path_sep, at);
}

static void
draw_row(int r, int x1, int y, int x2, int at)
{
	char path[PATH_MAX_ + 2];
	struct tnode *n = T.rows[r];
	int x, cut = 0;

	if(n && xclip && xcut) {
		tree_path(n, path);
		cut = strcmp(path, xclip) == 0;
	}
	if(cut)
		at |= F_GREY;	/* cut: greyed until pasted */
	else if(n && n->vcs && STYLE(at) == S_PANEL)	/* what git says of it, but on the row chosen */
		at |= n->vcs == VCS_UNTRACKED ? F_NEW : F_MODIFIED;
	if(n && n->up == 0) {	/* found by the search */
		draw_hit(n, x1, y, x2, at);
		return;
	}
	if(n == 0) {
		scr_text(x1 + 2, y, "..", at, x2 + 1);
		return;
	}
	x = x1 + n->depth * 2;
	if(x > x2)
		return;
	if(n->ignored)	/* what .gitignore leaves out: greyed */
		at |= F_GREY;
	if(n->dir)
		scr_put(x, y, n->open ? G_SCROLLDOWN : G_SCROLLRIGHT, at);
	x = ui_trunc(x + 2, y, n->name, at, x2);
	if(n->dir && x <= x2)
		scr_put(x, y, path_sep, at);
}

/* the buttons on the project's row, while the mouse is over the column:
 * icons two cells wide, the icons of Waymaker Mono (U+100000...: the left
 * half, then the right one; data/fonts of libwings); what each does in
 * the heading while the mouse is on it */
enum { T_NEWFILE, T_NEWDIR, T_REFRESH, T_COLLAPSE, T_COUNT };
static const char *const tool_icon[T_COUNT] = {
	"\xf4\x80\x80\x80\xf4\x80\x80\x81", "\xf4\x80\x80\x82\xf4\x80\x80\x83",	/* U+100000 100001, 100002 100003 */
	"\xf4\x80\x80\x84\xf4\x80\x80\x85", "\xf4\x80\x80\x86\xf4\x80\x80\x87",	/* U+100004 100005, 100006 100007 */
};
static const char *const tool_tip[T_COUNT] = {
	N_("New File..."), N_("New Folder..."), N_("Refresh Explorer"), N_("Collapse Folders in Explorer")
};
#define TOOL_W	2	/* an icon's cells */
static int tool_x0;		/* where the first is, as laid out last */

/* the buttons from the right of x1..x2, a blank between two: where they
 * start; -1: no room for them after the chevron */
static int
tools_layout(int x1, int x2)
{
	int x = x2 - (T_COUNT * (TOOL_W + 1) - 1) + 1;

	tool_x0 = x;
	return x >= x1 + 3 ? x : -1;
}

/* the button at column x (its icon, the blank after it): -1 none */
static int
tool_at(int x)
{
	int b = x >= tool_x0 ? (x - tool_x0) / (TOOL_W + 1) : -1;

	return b < T_COUNT ? b : -1;
}

static void
tool_do(int t)
{
	int r = sel < T.nrows && !rootClosed ? sel : -1;

	switch(t) {
	case T_NEWFILE: ask_begin(ASK_NEWFILE, r); break;
	case T_NEWDIR: ask_begin(ASK_NEWDIR, r); break;
	case T_REFRESH: explorer_changed(); break;
	case T_COLLAPSE: collapse_all(); break;
	}
	ui_again = 1;
}

/* the active document shown in the tree (the folders down to it opened),
 * chosen, when it changes */
static void
follow_doc(void)
{
	if(!docs || !D->path || strcmp(D->path, followed) == 0 || query.len || !T.root ||
	   !fs_within(D->path, T.root->name))
		return;
	strcpy(followed, D->path);
	rootClosed = 0;
	tree_reveal(&T, D->path);
	strcpy(keep, D->path);
	stale = 1;
}

/* the column from (x1, y1) to (x2, y2), the border at bx (a column of its
 * own, between it and the text) */
void
draw_explorer(int x1, int y1, int x2, int y2, int bx)
{
	static const char *const ask_label[] = { "", N_("New folder:"), N_("New name:"),
		N_("Copy to:"), N_("Move to:"), N_("New file:"), N_("Paste as:") };
	int lh, i, r, at, lf, inlist, nav, act = -1, ly, over, empty, searching, fx, tx, in, focus;
	struct mouse *ms = &term_mouse;
	struct edl *field;
	char count[48];
	kcode k;

	follow_project();
	if(T.root == 0) {
		scr_fill(x1, y1, x2, y2, ' ', S_PANEL);
		return;
	}
	cx1 = x1;
	cy1 = y1;
	cx2 = x2;
	cy2 = y2;
	follow_doc();
	if(stale)
		rebuild();
	over = st.trash || nerr || props || xdel || st.menu >= 0;	/* asked over it, a menu */
	focus = explorer_focused();
	ly = y1 + 3;		/* the tree: under the heading, the field, the project */
	lh = y2 - ly + 1;
	if(lh < 1)
		lh = 1;

	/* the border: dragged by the mouse (a press on it, moved, let go) */
	if(ui_key == K_MOUSE && ui_mouse_ok() && !xm.open && !over) {
		if(ms->kind == M_PRESS && ms->button == MB_LEFT && ms->x == bx && ms->y >= y1 && ms->y <= y2) {
			resizing = 1;
			ui_key = 0;
		} else if(resizing && ms->kind == M_DRAG) {
			width = bx < x1 ? scr_cols - 1 - ms->x : ms->x;
			ui_key = 0;
			ui_again = 1;
			rows_stale = 1;
			bar_stale = 1;
		} else if(resizing && ms->kind == M_RELEASE) {
			resizing = 0;
			ui_key = 0;
		}
	}
	if(ui_key == K_MOUSE) {
		mx_last = ms->x;
		my_last = ms->y;
	}
	in = mx_last >= x1 && mx_last <= x2 && my_last >= y1 && my_last <= y2 && !over;

	k = over || modal_open() ? 0 : ui_key;
	if(k == K_MOUSE)
		k = 0;
	if(xm.open && !over) {
		cm_shift(term_shift());	/* each pass: Shift alone comes as K_NONE */
		if((i = popmenu_input(&xm)) >= 0)
			cm_do(i);
		k = 0;
	}
	if(!focus)
		k = 0;
	/* the list has the focus and a character is typed: to the field */
	if(ui_focus == ID_X_LIST && k >= ' ' && k < 0x110000 && k != 127)
		ui_steal(ID_X_NAME);
	lf = ui_focus == ID_X_LIST;
	inlist = focus;
	empty = lf || (ui_focus == ID_X_NAME && !ask && query.len == 0);
	nav = inlist && !ask;
	searching = query.len > 0;
	if(ask && (k == 27 || (k == 13 && ui_focus == ID_X_NAME))) {
		if(k == 27 || ask_done()) {
			ask = ASK_NONE;
			if(ui_focus == ID_X_NAME)	/* not gone to a file opened */
				ui_steal(ID_X_LIST);
		}
		ui_key = 0;
		k = 0;
	}
	if(k == 0)
		;
	else if(k == (K_CTRL | 'H') || k == (K_ALT | 'H') || k == (K_ALT | 'h')) {
		show_hidden = !show_hidden;
		settings_find_changed();
		explorer_changed();
	} else if(k == K_F5)
		explorer_changed();
	else if(!ask && (k == (K_ALT | 'C') || k == (K_ALT | 'c')))
		collapse_all();
	else if(!ask && k == (K_ALT | 13))
		do_props(sel);
	else if(!ask && inlist && k == (K_CTRL | 'D') && (searching || !rootClosed))
		open_changes(sel);
	else if(!ask && k == 27 && searching) {	/* the search emptied first */
		edl_set(&query, "");
		stale = 1;
	} else if(!ask && k == 27) {	/* back to the text */
		if(docs)
			ui_steal(ID_EDITOR);
	} else if(!ask && (k == (K_ALT | 'O') || k == (K_ALT | 'o')))
		set_project(sel < T.nrows && T.rows[sel] && T.rows[sel]->dir ? sel : -1);
	else if(!ask && k == (K_SHIFT | K_F10)) {
		cm_open(T.nrows && !rootClosed ? sel : -1, x1 + 4 + (sel < T.nrows && T.rows[sel] ?
		    T.rows[sel]->depth * 2 : 0), ly + sel - top + 1, -1);
	} else if(!ask && k == K_F2 && inlist)
		ask_begin(ASK_RENAME, sel);
	else if(empty && !ask && k == K_DEL)
		do_trash(sel);
	else if(empty && !ask && k == (K_SHIFT | K_DEL))
		do_delete(sel);
	else if(inlist && !ask && k == (K_CTRL | 'C'))
		do_clip(sel, 0);
	else if(inlist && !ask && k == (K_CTRL | 'X'))
		do_clip(sel, 1);
	else if(inlist && !ask && (k == (K_CTRL | 'V') || (k == K_PASTE && xclip)))
		do_paste(sel);
	else if(nav && lf && searching && ((k == K_UP && sel <= 0) || k == K_LEFT))
		ui_steal(ID_X_NAME);	/* above the first found, or Left: back to the search */
	else if(nav && (k == K_UP || k == K_DOWN || k == K_PGUP || k == K_PGDN)) {
		sel += k == K_UP ? -1 : k == K_DOWN ? 1 : k == K_PGUP ? -(lh - 1) : lh - 1;
		hov = -1;
	} else if(nav && empty && (k == K_HOME || k == K_END))
		sel = k == K_HOME ? 0 : T.nrows - 1;
	else if(nav && k == K_RIGHT && sel < T.nrows && T.rows[sel] && !T.rows[sel]->dir &&
	    (lf || query.cur == query.len))
		open_file(sel, 1);	/* a file: opened, the keys still here */
	else if(nav && searching && k == K_RIGHT && sel < T.nrows && T.rows[sel] &&
	    (lf || query.cur == query.len))
		show_in_tree(sel);
	else if(nav && empty && !searching && k == K_RIGHT && sel < T.nrows && T.rows[sel] &&
	    T.rows[sel]->dir) {
		if(!T.rows[sel]->open)
			toggle(sel);
		else if(sel + 1 < T.nrows && T.rows[sel + 1] && T.rows[sel + 1]->up == T.rows[sel])
			sel++;
	} else if(nav && empty && !searching && k == K_LEFT && sel < T.nrows && T.rows[sel]) {
		if(T.rows[sel]->dir && T.rows[sel]->open)
			toggle(sel);
		else if(T.rows[sel]->up != T.root)	/* to the folder it is in */
			for(r = sel - 1; r >= 0; r--)
				if(T.rows[r] == T.rows[sel]->up) {
					sel = r;
					break;
				}
	} else if(nav && k == 13)
		act = sel;
	else
		k = 0;
	if(k)
		ui_key = 0;
	if(stale)
		rebuild();

	scr_fill(x1, y1, x2, y2, ' ', S_PANEL);
	/* the border, a line from the top to the status bar */
	for(i = y1; i <= y2; i++)
		scr_put(bx, i, G_V, resizing ? S_SELECTION : S_PANEL | F_GREY);
	/* the heading, small and dim; a button under the mouse: what it does */
	scr_text(x1 + 1, y1, tool_hover >= 0 && in ? _(tool_tip[tool_hover]) : _("EXPLORER"), S_PANEL | F_GREY, x2 + 1);

	/* the field: the search, or what is asked */
	fx = x1 + 1;
	if(ask) {
		scr_text(fx, y1 + 1, _(ask_label[ask]), S_PANEL, x2 + 1);
		fx += utf8_width(_(ask_label[ask])) + 1;
	}
	count[0] = 0;
	if(searching && !ask && T.walking)
		strcpy(count, "\xe2\x80\xa6");	/* … still looking */
	field = ask ? &answer : &query;
	if(fx < x2 - 2) {
		int fw = x2 - fx + (count[0] ? -1 : 1);

		if(ui_edit(ID_X_NAME, fx, y1 + 1, fw, field, S_TEXT) && !ask) {
			stale = 1;
			rebuild();
			searching = query.len > 0;
		}
		if(!ask && query.len == 0 && ui_focus != ID_X_NAME)
			scr_text(fx, y1 + 1, _("Search files"), S_TEXT | F_GREY, fx + fw);
		if(count[0])
			scr_text(x2, y1 + 1, count, S_PANEL | F_GREY, x2 + 1);
	}

	/* the project's row: its chevron and its name; at its right, the
	   buttons while the mouse is over the column */
	tx = tools_layout(x1, x2 - 1);	/* where the buttons start, -1 none */
	if(!searching) {
		int y = y1 + 2, b;

		if(ui_key == K_MOUSE && ui_mouse_ok() && !xm.open && !over && ms->y == y && ms->x >= x1 && ms->x <= x2) {
			b = in && tx >= 0 ? tool_at(ms->x) : -1;
			if(b != tool_hover)
				ui_again = 1;
			tool_hover = b;
			if(ms->kind == M_PRESS && ms->button == MB_LEFT) {
				if(b >= 0)
					tool_do(b);
				else {	/* the chevron, the name: all of it closed or open */
					rootClosed = !rootClosed;
					stale = 1;
				}
				if(!ask)	/* a name asked: the field keeps the focus */
					ui_steal(ID_X_LIST);
				ui_key = 0;
			} else if(ms->kind == M_PRESS && ms->button == MB_RIGHT) {
				ui_steal(ID_X_LIST);
				cm_open(-1, ms->x, ms->y, term_shift());
				ui_key = 0;
			}
		} else if(ui_key == K_MOUSE && ms->y != y && tool_hover >= 0) {
			tool_hover = -1;
			ui_again = 1;
		}
		scr_put(x1 + 1, y, rootClosed ? G_SCROLLRIGHT : G_SCROLLDOWN, S_PANEL);
		/* the name up to the buttons (cut with an ellipsis), whole without them */
		if(in && tx >= 0) {
			if(tx - 2 >= x1 + 3)
				ui_trunc(x1 + 3, y, project_name, S_PANEL, tx - 2);
			for(b = 0; b < T_COUNT; b++)
				scr_text(tx + b * (TOOL_W + 1), y, tool_icon[b],
				    b == tool_hover ? S_PANEL | F_HOVER : S_PANEL, x2 + 1);
		} else
			ui_trunc(x1 + 3, y, project_name, S_PANEL, x2);
	} else
		ly = y1 + 2, lh++;

	/* the tree: the one chosen in sight */
	r = rootClosed && !searching ? 0 : T.nrows;
	if(sel >= T.nrows)
		sel = T.nrows - 1;
	if(sel < 0)
		sel = 0;
	if(k) {	/* moved by the keys: in sight */
		if(sel < top)
			top = sel;
		if(sel >= top + lh)
			top = sel - lh + 1;
	}
	if(top > r - lh)
		top = r - lh;
	if(top < 0)
		top = 0;
	lf = ui_focusable(ID_X_LIST, W_LIST, x1, ly, x2);
	if(ui_key == K_MOUSE && ui_mouse_ok() && !xm.open && !over) {
		int inl = ms->x >= x1 && ms->x <= x2 && ms->y >= ly && ms->y < ly + lh;

		i = inl ? top + ms->y - ly : -1;
		if(i >= r)
			i = -1;
		if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			if(hov != i)
				ui_again = 1;
			hov = i;
		} else if(inl && (ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN)) {
			top += ms->kind == M_WHEELUP ? -WHEEL : WHEEL;
			if(top > r - lh)
				top = r - lh;
			if(top < 0)
				top = 0;
			ui_key = 0;
			ui_again = 1;
		} else if(inl && ms->kind == M_PRESS && ms->button == MB_RIGHT) {
			if(i >= 0)
				sel = i;
			ui_steal(ID_X_LIST);
			cm_open(i, ms->x, ms->y, term_shift());	/* on no row: the project's folder */
			ui_key = 0;
		} else if(inl && ms->kind == M_PRESS && ms->button == MB_LEFT) {
			if(i >= 0) {
				sel = i;
				act = i;	/* a folder: opened or closed; a file: opened */
			}
			ui_steal(ID_X_LIST);
			ui_key = 0;
		}
	}
	if(stale)
		rebuild();
	for(i = 0; i < lh; i++) {
		int row = top + i;

		at = row == sel && row < r ? (lf || ui_focus == ID_X_NAME ? S_SELECTION : S_SELBLUR) :
		    row == hov && row < r ? S_PANEL | F_HOVER : S_PANEL;
		scr_fill(x1, ly + i, x2, ly + i, ' ', at);
		if(row < r)
			draw_row(row, x1 + 1 + (searching ? 0 : 2), ly + i, x2, at);
	}
	if(searching && T.nrows == 0)
		scr_text(x1 + 1, ly, T.walking ? _("Looking...") : _("Nothing matches"), S_PANEL | F_GREY, x2 + 1);
	if(xm.open && !over)
		popmenu_draw(&xm);
	if(props)
		draw_props();
	if(xdel)
		draw_delete();
	if(act >= 0)
		activate(act);
	if(stale)
		ui_again = 1;
}
