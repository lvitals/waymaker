/* File > Explorer (Ctrl+E): a file manager in the editor.  As Open File,
 * the folder shown (Folder:) and a search (Search:); under them the
 * folder as a tree, and at its right a preview of the file under the mouse
 * (or of the one chosen), as Alt+P has it; of a folder, what is in it.
 * It opens on the project's folder each time.
 *
 *   Up, Down, PgUp, PgDn, Home, End   choose
 *   Enter, a double click   a folder: into it (the folder shown); a file:
 *           opened in the editor; ..: the folder above
 *   Right, a click  a folder opened in the tree (Right again: to its first)
 *   Left    closed (again: to the folder it is in)
 *   Backspace, Alt+Up  the folder above (nothing typed)
 *   Alt+Left, Alt+Right  back, forward (the folders shown before)
 *   Alt+Home, [Project Folder]  the project's folder
 *   Alt+O   Set as Project Folder: the folder chosen (a file: the one shown)
 *   Alt+F   New File (empty; the name at first Untitled-N.txt, as the
 *           editor names a new document)
 *   Alt+N   New Folder       F2  Rename        Del  Move to Trash
 *   Shift+Del  Delete Permanently (asked first; not to the Trash); Shift
 *           held, [Trash (Del)] is [Delete Permanently]
 *   Ctrl+X  Cut   Ctrl+C  Copy   Ctrl+V  Paste (into the folder chosen, or
 *           the one the file chosen is in; a copy where its name is taken:
 *           the name asked, as New File, "name (copy).ext" at first)
 *   Alt+Enter  Properties    F5  Read again    Alt+H  Hidden
 *   Alt+C   Collapse All: every folder of the tree closed
 *   Shift+F10  the menu of the one chosen (the right button: of the one
 *           under the mouse; on no row, of the folder shown)
 *   Esc     the search emptied; nothing typed: closed
 *
 * The bar between the tree and the preview (◀ ▶ in its middle) is dragged
 * by the mouse; it opens where it was at first.  Under [Project Folder],
 * dim, the project as the status bar names it: [code].
 *
 * The search looks in all that is under the folder shown (a folder at a
 * time, while the editor is idle: the nearest first), by a fuzzy match of
 * the path, the best first.  Enter takes one (a folder: into it), Right
 * shows it in the tree.  What is typed with a separator at its end is a
 * folder gone into, as in Open File: name/, ~/ the home, / the root.
 *
 * The menu: Open, Set as Project Folder, New File, New Folder, Cut, Copy,
 * Paste, Copy To..., Move To..., Rename..., Move to Trash, Delete
 * Permanently, Collapse All, Properties.  What asks for a name (a new folder, a new name, where to
 * copy or move to) asks it in the field of the search: Enter does it, Esc
 * does not. */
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
static char plabel[PROPS_MAX][16], pvalue[PROPS_MAX][PATH_MAX_ + 32];
static int nprops;

static char cm;			/* the menu is open */
static int cmx, cmy, cmsel, cm_row;	/* cm_row: of what (-1: the folder shown) */
static char cm_drag;		/* the button moved, held, since it opened */

static struct tnode *follow;	/* chosen: stays chosen while more are found */

/* back (0) and forward (1): the folders shown before */
static char hist[2][HIST_MAX][PATH_MAX_];
static int nhist[2];

static int split = -1;		/* the tree's columns (the bar between it and the
				   preview, moved by the mouse); -1: as it opens */
static char splitting;		/* the bar is dragged */

static long pv_scroll;		/* the preview, moved by the wheel */
static char pv_shown[PATH_MAX_];	/* of what: another starts again */

int
explorer_busy(void)
{
	return st.explorer && T.root && T.walking && query.len > 0 && !ask;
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
	tree_rows(&T, query.s, 1);	/* .. first, but at the root of all */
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
	pv_shown[0] = 0;
	stale = 1;
}

static void
hist_push(int w, const char *path)
{
	if(nhist[w] == HIST_MAX) {	/* the oldest goes */
		memmove(hist[w][0], hist[w][1], (HIST_MAX - 1) * sizeof hist[w][0]);
		nhist[w]--;
	}
	strcpy(hist[w][nhist[w]++], path);
}

/* the folder shown is now dir, as asked (Back comes back); select, if
 * any, chosen in it: 0 if it cannot be */
static int
go_to(const char *dir, const char *select)
{
	char was[PATH_MAX_ + 2];
	struct tnode *r0 = T.root;

	strcpy(was, T.root->name);
	set_root(dir);
	if(T.root == r0)
		return 0;	/* said why */
	if(strcmp(T.root->name, was) != 0) {
		hist_push(0, was);
		nhist[1] = 0;
	}
	if(select)
		strcpy(keep, select);
	return 1;
}

/* back (0) or forward (1): the folder it comes from chosen, if it is seen */
static void
go_hist(int w)
{
	char was[PATH_MAX_ + 2], to[PATH_MAX_ + 2];
	struct tnode *r0 = T.root;

	if(nhist[w] == 0)
		return;
	strcpy(to, hist[w][--nhist[w]]);
	strcpy(was, T.root->name);
	set_root(to);
	if(T.root == r0)
		return;
	hist_push(!w, was);
	tree_reveal(&T, was);	/* where it came from, seen (if in it) */
	strcpy(keep, was);
}

/* the folder above the one shown: it is the one chosen there */
static void
go_up(void)
{
	char was[PATH_MAX_ + 2], up[PATH_MAX_ + 2];
	size_t n;

	strcpy(was, T.root->name);
	if(was[rootlen(was)] == 0)
		return;		/* the root of all */
	strcpy(up, was);
	n = (size_t)(path_last(up) - up);
	up[n] = 0;
	go_to(up, was);
}

/* the project's folder (the current one) */
static void
go_project(void)
{
	char cwd[PATH_MAX_];

	plat_cwd(cwd, sizeof cwd);
	go_to(cwd, 0);
}

/* what was typed ends with a separator: that folder gone into (~ the
 * home, nothing before it the root), as Open File has it; 1 if it was */
static int
typed_folder(void)
{
	char name[EDL_MAX], path[PATH_MAX_ + 2];
	const char *home = getenv("HOME");
	int n = query.len - 1;

	memcpy(name, query.s, (size_t)n);
	name[n] = 0;
	if(n == 0)
		path[0] = path_sep, path[1] = 0;
	else if(name[0] == '~' && (name[1] == 0 || issep(name[1])) && home)
		path_join(path, home, name[1] ? name + 2 : "");
	else
		path_join(path, T.root->name, name);
	path_normalize(path);
	if(file_kind(path) != 2)
		return 0;
	return go_to(path, 0);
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
	pv_shown[0] = 0;
	preview_forget();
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

void
explorer_open(void)
{
	char cwd[PATH_MAX_];

	st.explorer = 1;
	edl_set(&query, "");
	ask = ASK_NONE;
	cm = props = 0;
	/* always from the project's folder (the current one) */
	nhist[0] = nhist[1] = 0;
	split = -1;		/* the bar where it is at first */
	splitting = 0;
	plat_cwd(cwd, sizeof cwd);
	tree_free(&T);
	set_root(cwd);
	if(T.root == 0) {
		st.explorer = 0;
		return;
	}
	ui_steal(ID_P_NAME);
	ui_again = 1;
}

void
explorer_close(void)
{
	mem_free(xdel);
	xdel = 0;
	tree_free(&T);
	preview_forget();
	pv_shown[0] = 0;
	ask = ASK_NONE;
	cm = props = 0;
	st.explorer = 0;
	rows_stale = 1;
	ui_again = 1;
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

	strcpy(msg, what);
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
		error("Cut or copy a file or a folder first (Ctrl+X, Ctrl+C)", 0);
		return;
	}
	if(file_kind(xclip) == 0) {
		error("It is no longer there: ", xclip);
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
			error("No name is free for a copy of ", xclip);
			return;
		}
		strcpy(ask_path, xclip);
		strcpy(ask_dir, dir);
		edl_set(&answer, path_last(to));
		ask = ASK_PASTE;
		cm = 0;
		ui_steal(ID_P_NAME);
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
		error("Choose a file or a folder in the tree", 0);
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
		error("Choose a folder or a file in the tree to move to the Trash", 0);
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
		error("Choose a folder or a file in the tree to delete", 0);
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
	static char line[PATH_MAX_ + 80];
	const char *msg[2], *fail;
	int dir = file_kind(xdel) == 2, r;

	strcpy(line, dir ? "Delete the folder \"" : "Delete the file \"");
	strcat(line, path_last(xdel));
	strcat(line, dir ? "\" and all that is in it permanently?" : "\" permanently?");
	msg[0] = line;
	msg[1] = "It does not go to the Trash: it cannot be undone.";
	r = msgbox("Delete Permanently", msg, 2, MB_YESNO, S_ALERT);
	if(r < 0)
		return;
	if(r == 0 && !fs_trash_refused(xdel)) {	/* again: things may have changed */
		if((fail = plat_delete(xdel)) != 0)
			why("Cannot delete", fail, xdel);
		if(xclip && fs_within(xclip, xdel)) {	/* gone: nothing to paste */
			mem_free(xclip);
			xclip = 0;
		}
		explorer_changed();
	}
	mem_free(xdel);
	xdel = 0;
	ui_steal(ID_P_LIST);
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
		edl_set(&answer, dir);
	} else {
		if(row_path(r, path) != 1) {
			error("Choose a file or a folder in the tree", 0);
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
	cm = 0;
	ui_steal(ID_P_NAME);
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
			why("Cannot make the folder", r, path);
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
		return 1;
	case ASK_PASTE:
		if(*name == 0)
			return 1;
		if(fs_bad_name(name))
			return 0;
		if(file_kind(ask_path) == 0) {
			error("It is no longer there: ", ask_path);
			return 1;
		}
		path_join(path, ask_dir, name);
		path_normalize(path);
		if(strcmp(path, ask_path) != 0 && file_kind(path) != 0) {
			error("There is one of that name already: ", path);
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
				error("No such folder: ", dir);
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
	strcpy(plabel[nprops], label);
	memcpy(pvalue[nprops], value, n);
	pvalue[nprops][n] = 0;
	nprops++;
}

static void
do_props(int r)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], v[PATH_MAX_ + 64];
	struct file_info fi;
	pos_t files, dirs, bytes;
	int whole;

	if(row_path(r, path) == 0)
		return;
	if(!file_info(path, &fi)) {
		error("Cannot read: ", path);
		return;
	}
	nprops = 0;
	prop("Name:", path[rootlen(path)] ? path_last(path) : path);
	strcpy(v, fi.kind == 2 ? "Folder" : fi.kind == 1 ? "File" : "Other (a device, a pipe, ...)");
	if(fi.link) {
		strcpy(v, fi.kind == 2 ? "Link to a folder" : fi.kind == 1 ? "Link to a file" :
		    "Link (to nothing)");
	}
	prop("Kind:", v);
	fs_parent(path, dir);
	prop("Location:", dir);
	if(fi.link)
		prop("Points to:", fi.target);
	if(fi.kind == 2) {
		whole = dir_usage(path, &files, &dirs, &bytes, 2000);
		fs_size_text(bytes, v);
		if(!whole)
			strcat(v, ", more: too many to count");
		prop("Size:", v);
		udec(v, files);
		strcat(v, files == 1 ? " file, " : " files, ");
		udec(v + strlen(v), dirs);
		strcat(v, dirs == 1 ? " folder" : " folders");
		prop("Contains:", v);
	} else if(fi.kind == 1) {
		fs_size_text(fi.size, v);
		prop("Size:", v);
	}
	prop("Modified:", fi.modified);
	prop("Permissions:", fi.mode);
	prop("Owner:", fi.owner);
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

/* a row taken (Enter, a double click, Open): .. up; a folder gone into
 * (the folder shown); a file opened in the editor */
static void
activate(int r)
{
	char path[PATH_MAX_ + 2];
	struct tnode *n;

	if(r < 0 || r >= T.nrows)
		return;
	if((n = T.rows[r]) == 0) {
		go_up();
		return;
	}
	tree_path(n, path);
	if(n->dir) {
		go_to(path, 0);
		return;
	}
	if(doc_open(path)) {
		explorer_close();
		cursor_visible();
	}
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
	pv_shown[0] = 0;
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

/* the folder shown is the project's */
static int
is_project(void)
{
	char cwd[PATH_MAX_];

	plat_cwd(cwd, sizeof cwd);
	return fs_within(cwd, T.root->name) && fs_within(T.root->name, cwd);
}

/* --- the menu (the right button, Shift+F10) ------------------------------ */

enum { C_OPEN, C_PROJECT, C_NEWFILE, C_NEWDIR, C_S1, C_CUT, C_COPY, C_PASTE, C_S2, C_COPYTO, C_MOVETO,
	C_RENAME, C_TRASH, C_DELETE, C_S3, C_COLLAPSE, C_PROPS, C_COUNT };
static const struct {
	const char *text, *keys;
	char accel;
} cm_items[C_COUNT] = {
	{ "Open", "Enter", 'O' },
	{ "Set as Project Folder", "Alt+O", 'S' },
	{ "New File" DOTS, "Alt+F", 'F' },
	{ "New Folder" DOTS, "Alt+N", 'N' },
	{ "-", "", 0 },
	{ "Cut", "Ctrl+X", 'T' },
	{ "Copy", "Ctrl+C", 'C' },
	{ "Paste", "Ctrl+V", 'P' },
	{ "-", "", 0 },
	{ "Copy To" DOTS, "", 'Y' },
	{ "Move To" DOTS, "", 'M' },
	{ "Rename" DOTS, "F2", 'R' },
	{ "Move to Trash", "Del", 'H' },
	{ "Delete Permanently", "Shift+Del", 'E' },
	{ "-", "", 0 },
	{ "Collapse All", "Alt+C", 'A' },
	{ "Properties", "Alt+Enter", 'I' },
};

static int
cm_usable(int i)
{
	int thing = cm_row >= 0 && cm_row < T.nrows && T.rows[cm_row];

	switch(i) {
	case C_S1: case C_S2: case C_S3:
		return 0;
	case C_NEWDIR:
	case C_NEWFILE:
	case C_COLLAPSE:
		return 1;
	case C_PASTE:
		return xclip != 0;
	case C_PROPS:
		return cm_row < 0 || thing;
	case C_PROJECT:		/* a folder, or the one shown */
		return cm_row < 0 || (thing && T.rows[cm_row]->dir);
	}
	return thing;
}

static void
cm_open(int r, int x, int y)
{
	cm = 1;
	cm_row = r;
	cm_drag = 0;
	cmx = x;
	cmy = y;
	for(cmsel = 0; cmsel < C_COUNT && !cm_usable(cmsel); cmsel++)
		;
	ui_again = 1;
}

static void
cm_box(int *x, int *y, int *x2, int *y2, int *kx)
{
	int i, tw = 0, kw = 0, w;

	for(i = 0; i < C_COUNT; i++) {
		if(utf8_width(cm_items[i].text) > tw)
			tw = utf8_width(cm_items[i].text);
		if(utf8_width(cm_items[i].keys) > kw)
			kw = utf8_width(cm_items[i].keys);
	}
	w = 1 + 2 + tw + 3 + kw + 1 + 1;
	*x = cmx;
	*y = cmy;
	if(*x + w > scr_cols)
		*x = scr_cols - w;
	if(*y + C_COUNT + 2 > scr_rows)
		*y = cmy - C_COUNT - 1;
	if(*y + C_COUNT + 2 > scr_rows)
		*y = scr_rows - C_COUNT - 2;
	if(*x < 0)
		*x = 0;
	if(*y < 0)
		*y = 0;
	*x2 = *x + w - 1;
	*y2 = *y + C_COUNT + 1;
	*kx = *x + 1 + 2 + tw + 3;
}

static void
cm_do(int i)
{
	int r = cm_row;

	cm = 0;
	ui_again = 1;
	switch(i) {
	case C_OPEN: activate(r); break;
	case C_PROJECT: set_project(r); break;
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
	}
}

/* the keys and the mouse, while it is open: all of them its own */
static void
cm_input(void)
{
	int x, y, x2, y2, kx, i, d;
	kcode k = ui_key;
	struct mouse *ms = &term_mouse;

	if(k == 0)
		return;
	ui_key = 0;
	ui_again = 1;
	cm_box(&x, &y, &x2, &y2, &kx);
	if(k == K_MOUSE) {
		i = ms->x > x && ms->x < x2 && ms->y > y && ms->y < y2 ? ms->y - y - 1 : -1;
		if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			cm_drag |= ms->kind == M_DRAG;
			if(i >= 0 && cm_usable(i))
				cmsel = i;
		} else if(ms->kind == M_PRESS) {
			if(i >= 0 && cm_usable(i))
				cm_do(i);
			else if(i < 0 && !(ms->x >= x && ms->x <= x2 && ms->y >= y && ms->y <= y2))
				cm = 0;	/* elsewhere: it closes */
		} else if(ms->kind == M_RELEASE && cm_drag && i >= 0 && cm_usable(i))
			cm_do(i);	/* the button that opened it, dragged onto one */
		return;
	}
	if(k == 27 || k == (K_SHIFT | K_F10)) {
		cm = 0;
		return;
	}
	if(k == K_UP || k == K_DOWN) {
		d = k == K_UP ? -1 : 1;
		for(i = 0; i < C_COUNT; i++) {
			cmsel = (cmsel + d + C_COUNT) % C_COUNT;
			if(cm_usable(cmsel))
				break;
		}
		return;
	}
	if((k == 13 || k == ' ') && cm_usable(cmsel)) {
		cm_do(cmsel);
		return;
	}
	for(i = 0; i < C_COUNT; i++)
		if(cm_usable(i) && cm_items[i].accel && !(k & (K_CTRL | K_ALT)) &&
		    (K_CODE(k) & ~0x20) == cm_items[i].accel) {
			cm_do(i);
			return;
		}
}

static void
cm_draw(void)
{
	int x, y, x2, y2, kx, i, a;

	cm_box(&x, &y, &x2, &y2, &kx);
	scr_fill(x, y, x2, y2, ' ', S_FLOAT);
	scr_frame(x, y, x2, y2, S_FLOAT);
	for(i = 0; i < C_COUNT; i++) {
		if(cm_items[i].text[0] == '-') {
			scr_put(x, y + 1 + i, G_SEPL, S_FLOAT);
			scr_fill(x + 1, y + 1 + i, x2 - 1, y + 1 + i, G_H, S_FLOAT);
			scr_put(x2, y + 1 + i, G_SEPR, S_FLOAT);
			continue;
		}
		a = !cm_usable(i) ? S_FLOAT | F_DIM : i == cmsel ? S_FOCUS : S_FLOAT;
		scr_fill(x + 1, y + 1 + i, x2 - 1, y + 1 + i, ' ', a);
		ui_accel(x + 3, y + 1 + i, cm_items[i].text, cm_items[i].accel, a, kx - 1);
		scr_text(kx, y + 1 + i, cm_items[i].keys, a, x2);
	}
}

/* --- the dialog ---------------------------------------------------------- */

static void
draw_props(void)
{
	static const char *const ok[] = { "Ok" };
	static const int okid[] = { ID_OK };
	int w = 30, lw = 0, i, x, y, h = nprops + 5, r;

	for(i = 0; i < nprops; i++)
		if(utf8_width(plabel[i]) > lw)
			lw = utf8_width(plabel[i]);
	for(i = 0; i < nprops; i++)
		if(lw + 1 + utf8_width(pvalue[i]) + 6 > w)
			w = lw + 1 + utf8_width(pvalue[i]) + 6;
	w = dialog_width(w);
	ui_modal_begin("Properties", w, h, S_FLOAT, &x, &y);
	for(i = 0; i < nprops; i++) {
		scr_text(x + 3, y + 2 + i, plabel[i], S_FLOAT | F_DIM, x + w - 3);
		ui_trunc(x + 3 + lw + 1, y + 2 + i, pvalue[i], S_FLOAT, x + w - 3);
	}
	r = buttons(x + 1, y + h - 2, w - 2, ok, 0, okid, 1, S_FLOAT);
	if(ui_modal_end() || r >= 0) {
		props = 0;
		ui_steal(ID_P_LIST);
		ui_again = 1;
	}
}

/* the preview of row r, from (x1, y1) to (x2, y2): a file's text, a
 * folder's entries */
static void
draw_view(int r, int x1, int y1, int x2, int y2)
{
	char path[PATH_MAX_ + 2], count[64];
	struct tnode *n;
	int i, h = y2 - y1 + 1, nd = 0, at;

	if(r < 0 || r >= T.nrows || (n = T.rows[r]) == 0)
		return;
	tree_path(n, path);
	if(strcmp(path, pv_shown) != 0) {	/* another: from its start */
		strcpy(pv_shown, path);
		pv_scroll = 0;
	}
	if(!n->dir) {
		preview_file(path, x1, y1, x2, y2, &pv_scroll);
		return;
	}
	if(!n->loaded)
		tree_load(n);
	for(i = 0; i < n->nkid; i++)
		nd += n->kid[i]->dir;
	udec(count, (pos_t)nd);
	strcat(count, nd == 1 ? " folder, " : " folders, ");
	udec(count + strlen(count), (pos_t)(n->nkid - nd));
	strcat(count, n->nkid - nd == 1 ? " file" : " files");
	scr_text(x1, y1, count, S_COMMENT, x2 + 1);
	if(pv_scroll > n->nkid - (h - 2))
		pv_scroll = n->nkid - (h - 2);
	if(pv_scroll < 0)
		pv_scroll = 0;
	for(i = 0; i < h - 2 && pv_scroll + i < n->nkid; i++) {
		struct tnode *k = n->kid[pv_scroll + i];

		at = k->dir ? S_KEYWORD : S_TEXT;
		if(k->dir)
			scr_put(x1, y1 + 2 + i, G_SCROLLRIGHT, S_COMMENT);
		scr_put(ui_trunc(x1 + 2, y1 + 2 + i, k->name, at, x2), y1 + 2 + i,
		    k->dir ? path_sep : ' ', at);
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
		scr_put(x, y, G_SCROLLRIGHT, at | F_DIM);
	x += 2;
	/* too long: its start goes (the name is what is looked for) */
	room = x2 - x + 1 - n->dir;
	j = 0;
	if(room > 1 && utf8_width(p) > room) {
		scr_put(x++, y, G_ELLIPSIS, at | F_DIM);
		while(j < len && utf8_width(p + j) > room - 1)
			j += u8len((unsigned char)p[j]);
	}
	for(; j < len && x <= x2; j += k) {
		k = u8len((unsigned char)p[j]);
		if(j + k > len)
			k = len - j;
		a = (j < name ? at | F_DIM : at) | (mark[j] ? F_UNDER : 0);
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
	int x;

	if(n && xclip && xcut) {	/* cut: greyed until pasted */
		tree_path(n, path);
		if(strcmp(path, xclip) == 0)
			at |= F_DIM;
	}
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
	if(n->dir)
		scr_put(x, y, n->open ? G_SCROLLDOWN : G_SCROLLRIGHT, at);
	x = ui_trunc(x + 2, y, n->name, at, x2);
	if(n->dir && x <= x2)
		scr_put(x, y, path_sep, at);
}

void
draw_explorer(void)
{
	static const char *const hint =
	    "Enter: open (a folder: go in)   Right/Left: expand   Backspace: up   "
	    "Alt+Left/Right: back/forward   right button: menu";
	static const char *const shint =
	    "Enter: open (a folder: go in)   Right: show in the tree   Esc: clear the search";
	static const char *const ask_label[] = { "Search:", "New folder:", "New name:",
		"Copy to:", "Move to:", "New file:", "Paste as:" };
	static const char *const ask_hint[] = { "", "Enter: make the folder   Esc: cancel",
		"Enter: rename   Esc: cancel", "Enter: copy (a folder: into it)   Esc: cancel",
		"Enter: move (a folder: into it)   Esc: cancel",
		"Enter: make the file (empty)   Esc: cancel",
		"Enter: paste the copy   Esc: cancel" };
	int mx = scr_cols >= 60 ? scr_cols / 20 : 0, my = scr_rows >= 20 ? scr_rows / 20 : 0;
	int w = scr_cols - 2 * mx, h = scr_rows - 2 * my;
	int x, y, lw, lh, tx2, px1 = 0, i, r, at, lf, inlist, nav, act = -1, hw, cx, bx;
	int over, view, empty, searching, cw;
	char count[48];
	struct mouse *ms = &term_mouse;
	struct edl *field = ask ? &answer : &query;
	kcode k;

	if(T.root == 0) {
		explorer_close();
		return;
	}
	if(h < 10)
		h = scr_rows < 10 ? scr_rows : 10;
	if(stale)
		rebuild();
	over = st.trash || nerr || props || xdel;	/* asked over it, or an error */
	ui_nograb = over;
	ui_modal_begin("Explorer", w, h, S_FLOAT, &x, &y);
	lh = h - 6;
	tx2 = x + w - 2;	/* the tree from x + 1; the preview after it */
	if(w >= PREVIEW_MIN) {
		/* the bar between them: dragged by the mouse (a press on it,
		   moved, let go); at first two fifths in */
		if(!over && ui_key == K_MOUSE && ui_mouse_ok() && !cm) {
			i = split >= 0 ? x + split : x + w * 2 / 5;
			if(ms->kind == M_PRESS && ms->button == MB_LEFT && ms->x == i + 1 &&
			   ms->y >= y + 3 && ms->y < y + h - 3) {
				splitting = 1;
				ui_key = 0;
			} else if(splitting && ms->kind == M_DRAG) {
				split = ms->x - 1 - x;
				ui_key = 0;
				ui_again = 1;
			} else if(splitting && ms->kind == M_RELEASE) {
				splitting = 0;
				ui_key = 0;
				ui_again = 1;
			}
		}
		tx2 = split >= 0 ? x + split : x + w * 2 / 5;
		if(tx2 < x + SPLIT_MIN)	/* each keeps some room */
			tx2 = x + SPLIT_MIN;
		if(tx2 > x + w - 2 - SPLIT_MIN)
			tx2 = x + w - 2 - SPLIT_MIN;
		if(split >= 0)
			split = tx2 - x;
		px1 = tx2 + 2;
	}
	k = over ? 0 : ui_key;
	if(cm && !over) {
		cm_input();
		k = 0;
		if(!st.explorer) {	/* a file opened */
			ui_modal_end();
			return;
		}
	}
	/* the list has the focus and a character is typed: to the field */
	if(ui_focus == ID_P_LIST && k >= ' ' && k < 0x110000 && k != 127)
		ui_steal(ID_P_NAME);
	lf = ui_focus == ID_P_LIST;
	inlist = lf || ui_focus == ID_P_NAME;
	empty = lf || (ui_focus == ID_P_NAME && !ask && query.len == 0);
	nav = inlist && !ask;
	searching = query.len > 0;
	if(ask && (k == 27 || (k == 13 && ui_focus == ID_P_NAME))) {
		if(k == 27 || ask_done()) {
			ask = ASK_NONE;
			ui_steal(ID_P_LIST);
		}
		ui_key = 0;
		k = 0;
	}
	if(k == 0)
		;
	else if(k == (K_CTRL | 'E')) {	/* the shortcut again: closed */
		explorer_close();
		ui_modal_end();
		return;
	} else if(k == (K_ALT | 'N') || k == (K_ALT | 'n'))
		ask_begin(ASK_NEWDIR, sel);
	else if(k == (K_ALT | 'F') || k == (K_ALT | 'f'))
		ask_begin(ASK_NEWFILE, sel);
	else if(k == (K_CTRL | 'H') || k == (K_ALT | 'H')) {
		show_hidden = !show_hidden;
		settings_find_changed();
		explorer_changed();
	} else if(k == K_F5)
		explorer_changed();
	else if(!ask && (k == (K_ALT | 'C') || k == (K_ALT | 'c')))
		collapse_all();
	else if(!ask && k == (K_ALT | 13))
		do_props(sel);
	else if(!ask && k == 27 && searching) {	/* the search emptied first */
		edl_set(&query, "");
		stale = 1;
	} else if(!ask && k == (K_ALT | K_LEFT))
		go_hist(0);
	else if(!ask && k == (K_ALT | K_RIGHT))
		go_hist(1);
	else if(!ask && (k == (K_ALT | 'O') || k == (K_ALT | 'o')))
		/* the folder chosen; a file, ..: the folder shown */
		set_project(sel < T.nrows && T.rows[sel] && T.rows[sel]->dir ? sel : -1);
	else if(!ask && k == (K_ALT | K_HOME))
		go_project();
	else if(!ask && k == (K_SHIFT | K_F10) && T.nrows) {
		cm_open(sel, x + 4 + (T.rows[sel] ? T.rows[sel]->depth * 2 : 0),
		    y + 3 + sel - top + 1);
	} else if(!ask && k == K_F2 && inlist)
		ask_begin(ASK_RENAME, sel);
	else if(empty && !ask && k == K_DEL)
		do_trash(sel);
	else if(empty && !ask && k == (K_SHIFT | K_DEL))
		do_delete(sel);
	/* the files', the search typed or not.  A paste of text (the window's
	   Ctrl+V when the system's clipboard has another program's text, a
	   terminal's own paste) is Paste too while a file is cut or copied;
	   none is: text into the search */
	else if(inlist && !ask && k == (K_CTRL | 'C'))
		do_clip(sel, 0);
	else if(inlist && !ask && k == (K_CTRL | 'X'))
		do_clip(sel, 1);
	else if(inlist && !ask && (k == (K_CTRL | 'V') || (k == K_PASTE && xclip)))
		do_paste(sel);
	else if(nav && (k == K_UP || k == (K_CTRL | 'P') || k == K_DOWN || k == (K_CTRL | 'N') ||
	    k == K_PGUP || k == K_PGDN)) {
		sel += k == K_UP || k == (K_CTRL | 'P') ? -1 : k == K_DOWN || k == (K_CTRL | 'N') ?
		    1 : k == K_PGUP ? -(lh - 1) : lh - 1;
		hov = -1;
	} else if(nav && empty && (k == K_HOME || k == K_END))
		sel = k == K_HOME ? 0 : T.nrows - 1;
	else if(nav && searching && k == K_RIGHT && sel < T.nrows && T.rows[sel] &&
	    (lf || query.cur == query.len))
		show_in_tree(sel);	/* (in the field: at its end) */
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
	else if(nav && (k == (K_ALT | K_UP) || (k == 8 && !searching)))
		go_up();
	else
		k = 0;
	if(k)
		ui_key = 0;
	if(stale)
		rebuild();

	/* the fields one space after the longer label */
	lw = utf8_width("Folder:");
	if(utf8_width(ask_label[ask]) > lw)
		lw = utf8_width(ask_label[ask]);
	lw++;
	scr_text(x + 2, y + 1, "Folder:", S_FLOAT, x + 2 + lw);
	/* at its right, always: [Project Folder], back to the project's
	   (Alt+Home) */
	i = x + w - 3 - (utf8_width("Project Folder") + 2) + 1;
	if(i < x + 2 + lw + 8)
		i = x + w - 2;	/* no room: the path alone */
	ui_trunc(x + 2 + lw, y + 1, T.root->name, S_FLOAT, i - 2);
	if(i < x + w - 2 && ui_button(ID_X_PROJECT, i, y + 1, "Project Folder", 0, S_FLOAT) &&
	   !ask && !is_project())
		go_project();
	scr_text(x + 2, y + 2, ask_label[ask], S_FLOAT, x + 2 + lw);
	/* under the button, dim: the project, named as the status bar has
	   it ([code]) */
	r = x + w - 3;		/* the last column of the field, or the count */
	if(i < x + w - 2) {
		char name[sizeof project_name + 2];
		int n;

		name[0] = '[';
		strcpy(name + 1, project_name);
		strcat(name, "]");
		/* whole, centred under it: one wider takes room from the field */
		n = i + (x + w - 3 - i + 1 - utf8_width(name)) / 2;
		if(n + utf8_width(name) - 1 > x + w - 3)
			n = x + w - 3 - utf8_width(name) + 1;
		if(n < x + 2 + lw + 2)
			n = x + 2 + lw + 2;
		scr_text(n, y + 2, name, S_FLOAT | F_DIM, x + w - 2);
		r = (n < i ? n : i) - 2;
	}
	/* the search: what it found, at the right of the field */
	count[0] = 0;
	if(searching && !ask) {
		udec(count, (pos_t)T.nrows);
		strcat(count, T.walking ? " found, looking..." : T.full ? " found (too many to look at all)" :
		    " found");
	}
	cw = count[0] ? utf8_width(count) + 1 : 0;
	if(cw && r - cw > x + 2 + lw + 8)
		scr_text(r - cw + 2, y + 2, count, S_FLOAT | F_DIM, r + 1);
	else
		cw = 0;
	field = ask ? &answer : &query;
	if(ui_edit(ID_P_NAME, x + 2 + lw, y + 2, r - cw - (x + 2 + lw) + 1, field, S_FLOAT) && !ask) {
		if(query.len && issep(query.s[query.len - 1]))
			typed_folder();	/* name/: into it */
		stale = 1;
		rebuild();
		searching = query.len > 0;
	}

	/* the tree: the one chosen in sight */
	if(sel >= T.nrows)
		sel = T.nrows - 1;
	if(sel < 0)
		sel = 0;
	if(sel < top)
		top = sel;
	if(sel >= top + lh)
		top = sel - lh + 1;
	if(top > 0 && top > T.nrows - lh)
		top = T.nrows - lh > 0 ? T.nrows - lh : 0;
	lf = ui_focusable(ID_P_LIST, W_LIST, x + 1, y + 3, tx2);
	if(ui_key == K_MOUSE && ui_mouse_ok() && !cm) {
		int in = ms->x > x && ms->x <= tx2 && ms->y >= y + 3 && ms->y < y + 3 + lh;

		i = in ? top + ms->y - (y + 3) : -1;
		if(i >= T.nrows)
			i = -1;
		if(ms->kind == M_PRESS)
			hov = i;
		if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			if(hov != i)
				ui_again = 1;
			hov = i;	/* the preview: of the one under the mouse */
		} else if(in && (ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN)) {
			sel += ms->kind == M_WHEELUP ? -WHEEL : WHEEL;
			ui_key = 0;
		} else if(px1 && ms->x >= px1 && ms->x < x + w - 1 && ms->y >= y + 3 &&
		    ms->y < y + 3 + lh && (ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN)) {
			pv_scroll += ms->kind == M_WHEELUP ? -WHEEL : WHEEL;
			ui_key = 0;
		} else if(in && ms->kind == M_PRESS && ms->button == MB_RIGHT) {
			if(i >= 0)
				sel = i;
			ui_steal(ID_P_LIST);
			cm_open(i, ms->x, ms->y);	/* on no row: the folder shown */
			ui_key = 0;
		} else if(in && ms->kind == M_PRESS && ms->button == MB_LEFT && i >= 0) {
			sel = i;
			ui_steal(ID_P_LIST);
			if(ms->clicks == 2)
				act = i;
			else if(T.rows[i] && T.rows[i]->dir && T.rows[i]->up)
				toggle(i);	/* a folder of the tree: one click */
			ui_key = 0;
		}
		ui_again = 1;
	}
	if(stale)
		rebuild();
	for(i = 0; i < lh; i++) {
		r = top + i;
		at = r == sel && (lf || ui_focus == ID_P_NAME) ? S_FOCUS : r == sel ?
		    S_SELECTION : S_LIST;
		scr_fill(x + 1, y + 3 + i, tx2, y + 3 + i, ' ', at);
		if(r < T.nrows)
			draw_row(r, x + 2, y + 3 + i, tx2, at);
	}
	if(T.nrows == 0)
		scr_text(x + 3, y + 3, !query.len ? "The folder is empty" : T.walking ?
		    "Looking..." : "Nothing matches", S_LIST | F_DIM, tx2);
	if(px1) {		/* the preview */
		for(i = 0; i < lh; i++)
			scr_put(tx2 + 1, y + 3 + i, G_V, splitting ? S_FOCUS : S_FLOAT);
		/* in its middle, one over the other: ◀ ▶, it can be moved */
		if(lh >= 4) {
			scr_put(tx2 + 1, y + 3 + lh / 2 - 1, G_SCROLLLEFT, S_FLOAT | F_DIM);
			scr_put(tx2 + 1, y + 3 + lh / 2, G_SCROLLRIGHT, S_FLOAT | F_DIM);
		}
		scr_fill(px1, y + 3, x + w - 2, y + 3 + lh - 1, ' ', S_TEXT);
		view = hov >= 0 && hov < T.nrows && T.rows[hov] ? hov : sel;
		draw_view(view, px1 + 1, y + 3, x + w - 3, y + 3 + lh - 1);
	}
	scr_text(x + 2, y + h - 3, ask ? ask_hint[ask] : query.len ? shint : hint, S_FLOAT | F_DIM,
	    x + w - 2);
	/* under it, as in Open File: Hidden, [New Folder] [Trash (Del)]
	   [Collapse All] (those that fit); at the right [Open] [Close] */
	hw = utf8_width("Hidden (Alt+H)") + 5;
	cx = x + w - 3 - utf8_width("Close") - 1;
	bx = cx - 3 - utf8_width("Open") - 1;
	if(ui_check(ID_P_HIDDEN, x + 2, y + h - 2, "Hidden (Alt+H)", &show_hidden, S_FLOAT)) {
		settings_find_changed();
		explorer_changed();
	}
	{	/* from the left, as many as fit before [Open] */
		static const char *const bt[] = { "New File", "New Folder", "Trash (Del)",
			"Collapse All" };
		static const int bid[] = { ID_X_NEWFILE, ID_P_NEWDIR, ID_P_TRASH, ID_X_COLLAPSE };
		static const char bacc[] = { 'F', 'N', 0, 'C' };
		/* Shift held: [Trash (Del)] is [Delete Permanently] (Shift+Del) */
		static const char *const perm = "Delete Permanently";
		int b, pressed = -1, bw, shift = term_shift();
		const char *label;

		i = x + 2 + hw + 2;
		for(b = 0; b < 4; b++) {
			label = b == 2 && shift ? perm : bt[b];
			bw = utf8_width(label);
			if(i + bw + 1 >= bx - 2)
				break;
			if(ui_button(bid[b], i, y + h - 2, label, bacc[b], b == 2 && shift ?
			    S_ALERT : S_FLOAT))
				pressed = b;
			i += bw + 4;
		}
		if(pressed == 0)
			ask_begin(ASK_NEWFILE, sel);
		else if(pressed == 1)
			ask_begin(ASK_NEWDIR, sel);
		else if(pressed == 2 && (shift || (term_mouse.mods & K_SHIFT)))
			do_delete(sel);
		else if(pressed == 2)
			do_trash(sel);
		else if(pressed == 3 && !ask)
			collapse_all();
	}
	if(bx > x + 2 + hw && ui_button(ID_P_OPEN, bx, y + h - 2, "Open", 0, S_FLOAT) && !ask)
		act = sel;
	if(cm && !over)
		cm_draw();
	if((cx > x + 2 + hw && ui_button(ID_P_CLOSE, cx, y + h - 2, "Close", 0, S_FLOAT)) |
	    ui_modal_end()) {
		explorer_close();
		return;
	}
	if(props)
		draw_props();
	if(xdel)
		draw_delete();
	if(act >= 0)
		activate(act);
	if(stale)
		ui_again = 1;
}
