/*
 * sidebar.c -- the Explorer at a side of the window (File > Explorer):
 * the project's folder as a tree, as wmed's Explorer has it (tree.c, the
 * same code): the folders first, opened by a click, a file opened in the
 * editor; a search of the names under the project's folder; the actions
 * of wmed's Explorer in its menu (the right button, the Menu key) and on
 * its keys; a row dragged to a folder moved into it (a copy of it under
 * the pointer, the folder lit, a folder closed opened by resting on it);
 * each file with its icon (icons.c).  At the left or the right,
 * as wide as it was dragged (the settings keep both).  On the project's
 * row, at its right, shown while the pointer is over the Explorer, the
 * buttons of an editor's side bar: New File, New Folder, Refresh,
 * Collapse Folders.  That row, with its buttons, stays at the top while
 * the others scroll under it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include "../core/path.h"
#include <WINGs/WDesktop.h>	/* WMLaunchTerminal */
#include "../platform/platform.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define INDENT 12	/* a level of the tree */
#define ICON 16		/* a file's icon, a folder's chevron: in the same place */
#define LEFT 6		/* the project's chevron, from the edge */
#define GAP 6		/* between the icon and the name */

enum {
	SB_OPEN, SB_CHANGES, SB_NEWFILE, SB_NEWFOLDER, SB_CUT, SB_COPY, SB_PASTE, SB_COPYPATH, SB_COPYREL,
	SB_RENAME, SB_TRASH, SB_DELETE, SB_COPYTO, SB_MOVETO, SB_SETPROJECT, SB_COLLAPSE, SB_REVEAL,
	SB_HIDDEN, SB_IGNORED, SB_RIGHT, SB_PROPERTIES, SB_TERMINAL
};

/* what an input panel asks for */
enum { ASK_NEWFILE, ASK_NEWFOLDER, ASK_RENAME, ASK_COPYTO, ASK_MOVETO, ASK_PASTE };

static struct {
	WMBox *box;
	WMLabel *title;
	WMTextField *search;
	WMList *list;
	WMMenu *menu;
	WMFont *font;
	struct tree T;
	char root[PATH_MAX_ + 2];
	unsigned gen;		/* project_gen of the root shown */
	Bool started;
	char query[256];
	Bool rootClosed;	/* the project's row closed: its files not shown */
	WMFont *bold, *small;
	char sel[PATH_MAX_ + 2];	/* the row chosen, by its path ("": none) */
	char followed[PATH_MAX_ + 2];	/* the active document, last shown */
	unsigned sig;		/* of the rows listed: listed again when it changes */
	int listed;
	char *xclip;		/* cut or copied (Ctrl+X, Ctrl+C), to paste */
	Bool xcut;
	int menuRow;		/* the row of the menu: -1 the project's folder */
	char pending[PATH_MAX_ + 2];	/* what a panel acts on */
	WMInputPanel *input;	/* the panel that asks, while it does */
	WMAlertPanel *alert;
	WMWidget *tool[4];	/* the buttons on the project's row */
	int toolHover;		/* the one under the pointer, -1: none */
	Bool toolsShown;	/* the pointer over the Explorer */
} S;

/* ------------------------------------------------------------------ */
/* The rows                                                           */
/* ------------------------------------------------------------------ */

/* the project's row first, but in a search: the tree's rows after it */
static int rowsBefore(void)
{
	return S.query[0] ? 0 : 1;
}

static struct tnode *nodeAt(int r)
{
	r -= rowsBefore();
	return r >= 0 && r < S.T.nrows ? S.T.rows[r] : NULL;
}

/* the row of a path (the project's: its own row), -1: not shown */
static int rowOf(const char *path)
{
	int r;

	if (!S.query[0] && S.T.root) {
		char top[PATH_MAX_ + 2];

		tree_path(S.T.root, top);
		if (strcmp(path, S.root) == 0 || strcmp(path, top) == 0)
			return 0;
	}
	if (!S.query[0] && S.rootClosed)
		return -1;
	r = tree_row_of(&S.T, path);
	return r < 0 ? -1 : r + rowsBefore();
}

static const char *nameOf(const struct tnode *n)
{
	return n->up ? n->name : path_last(n->name);	/* found by the search: a whole path */
}

/* the path of row r (-1 or none: the project's folder) */
static void rowPath(int r, char *out)
{
	struct tnode *n = nodeAt(r);

	if (n)
		tree_path(n, out);
	else
		strcpy(out, S.root);
}

/* the folder of row r: itself, or the one its file is in */
static void rowFolder(int r, char *out)
{
	struct tnode *n = nodeAt(r);
	char path[PATH_MAX_ + 2];

	rowPath(r, path);
	if (n && !n->dir)
		fs_parent(path, out);
	else
		strcpy(out, path);
}

static unsigned signature(void)
{
	unsigned h = 2166136261u;
	const char *s;
	int r;

	for (s = S.query; *s; s++)
		h = (h ^ (unsigned char)*s) * 16777619u;
	for (r = 0; r < S.T.nrows; r++) {
		struct tnode *n = S.T.rows[r];

		if (n == NULL)
			continue;
		if (S.query[0]) {	/* found by the search: kept until it is looked for again */
			h = (h ^ (unsigned)(uintptr_t)n) * 16777619u;
			continue;
		}
		h = (h ^ (unsigned)(n->depth * 4 + n->dir * 2 + n->open)) * 16777619u;
		for (s = n->name; *s; s++)
			h = (h ^ (unsigned char)*s) * 16777619u;
		h = (h ^ '/') * 16777619u;
	}
	return h ^ (unsigned)S.T.nrows ^ (S.rootClosed ? 0x55555555u : 0);
}

static int visibleRows(void)
{
	int h = WMGetListItemHeight(S.list);

	return h > 0 ? (int)WMWidgetHeight(S.list) / h : 1;
}

/* the first row seen whole: under the project's, when that one stays over the others */
static int firstSeen(void)
{
	return WMGetListPosition(S.list) + (WMIsListFirstRowStuck(S.list) ? 1 : 0);
}

/* the list scrolled to show row r at the top: under the project's row, but itself */
static void scrollToTop(int r)
{
	WMSetListPosition(S.list, r > 0 && !S.query[0] ? r - 1 : r);
}

/* row r selected, scrolled to if it is out of sight */
static void selectRow(int r)
{
	int top = firstSeen(), n = visibleRows();

	if (r < 0 || r >= S.listed) {
		WMUnselectAllListItems(S.list);
		return;
	}
	WMSelectListItem(S.list, r);
	rowPath(r, S.sel);
	if ((r < top && !(r == 0 && WMIsListFirstRowStuck(S.list))) || r >= WMGetListPosition(S.list) + n)
		WMSetListPosition(S.list, r - n / 2 < 0 ? 0 : r - n / 2);
}

/* the rows made again; the list again only if they changed; the chosen
 * one kept (by its path) */
static void placeTools(void);
static int toolsLeft(void);

static void fill(void)
{
	int r, top;
	unsigned sig;

	if (S.T.root == NULL || S.list == NULL)
		return;
	tree_rows(&S.T, S.query, 0);
	sig = signature();
	if (sig == S.sig && S.listed == S.T.nrows + rowsBefore()) {
		r = S.sel[0] ? rowOf(S.sel) : -1;	/* the rows the same: the one chosen may not be */
		if (r >= 0 && r != WMGetListSelectedItemRow(S.list))
			selectRow(r);
		WMRedisplayWidget(S.list);
		return;
	}
	S.sig = sig;
	top = WMGetListPosition(S.list);
	WMClearList(S.list);
	WMSetListFirstRowSticky(S.list, !S.query[0]);	/* the project's row, with its buttons */
	if (!S.query[0])	/* the project, its files under it */
		WMAddListItem(S.list, project_name);
	if (S.query[0] || !S.rootClosed)
		for (r = 0; r < S.T.nrows; r++)
			WMAddListItem(S.list, S.T.rows[r] ? nameOf(S.T.rows[r]) : "..");
	S.listed = WMGetListNumberOfRows(S.list);
	WMSetListPosition(S.list, top < S.listed ? top : 0);
	r = S.sel[0] ? rowOf(S.sel) : -1;
	if (r >= 0)
		selectRow(r);
	else if (S.query[0] && S.listed > 0) {
		selectRow(0);	/* the best match: still, as more is found, until one is chosen */
		S.sel[0] = 0;
	}
	placeTools();
}

/* read again from the disk, path (if any) shown and chosen */
static void refreshTo(const char *path)
{
	tree_reload(&S.T);
	if (path && path[0]) {
		tree_reveal(&S.T, path);
		strcpy(S.sel, path);
	}
	S.sig = 0;
	fill();
}

static void setRoot(void)
{
	char root[PATH_MAX_ + 2], title[sizeof project_name];
	int i;

	project_root(root, sizeof root);
	S.gen = project_gen;
	S.started = True;
	(void)i;
	(void)title;
	if (strcmp(root, S.root) == 0 && S.T.root)
		return;
	if (!tree_set_root(&S.T, root))
		return;	/* said */
	strcpy(S.root, root);
	S.sel[0] = 0;
	S.followed[0] = 0;
	S.sig = 0;
	fill();
}

/* ------------------------------------------------------------------ */
/* Drawn                                                              */
/* ------------------------------------------------------------------ */

/* s from x, in w at most: cut, an ellipsis at its end, when it is longer */
static void paintFitting(WMPainter *p, WMFont *font, WMColor *ink, int x, int y, int w, const char *s)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	int len = (int)strlen(s), fit, ew;
	char line[sizeof project_name + 4];

	if (w <= 0)
		return;
	if (WMWidthOfString(font, s, len) <= w) {
		WMPaintString(p, font, ink, x, y, s, len);
		return;
	}
	ew = WMWidthOfString(font, ellipsis, 3);
	if (ew > w)	/* not even the ellipsis: nothing */
		return;
	for (fit = len; fit > 0; fit--)	/* the most of it that fits, at the start of a character */
		if (((unsigned char)s[fit] & 0xc0) != 0x80 && WMWidthOfString(font, s, fit) + ew <= w)
			break;
	if (fit > (int)sizeof line - 4)
		fit = (int)sizeof line - 4;
	memcpy(line, s, (size_t)fit);
	memcpy(line + fit, ellipsis, 4);
	WMPaintString(p, font, ink, x, y, line, fit + 3);
}

/* a folder's chevron in a box ICON wide at x: pointing down when open */
static void chevron(WMPainter *p, WMColor *ink, int x, int cy, Bool open)
{
	double c = x + ICON / 2.0, r = 0.8;

	if (open) {
		WMPaintCapsule(p, ink, c - 3.5, cy - 1.75, c, cy + 1.75, r);
		WMPaintCapsule(p, ink, c, cy + 1.75, c + 3.5, cy - 1.75, r);
	} else {
		WMPaintCapsule(p, ink, c - 1.75, cy - 3.5, c + 1.75, cy, r);
		WMPaintCapsule(p, ink, c + 1.75, cy, c - 1.75, cy + 3.5, r);
	}
}

/*
 * A row as an editor's side bar has it: the project's in bold with its
 * chevron; under it each folder with its chevron, each file with its icon
 * in that place, a level further in each time, lines down from the
 * folders open; what .gitignore leaves out dimmer; what git says of it
 * in the colours of the editor's palette: new green, modified yellow (a
 * folder: what is in it).  In a search: the icon, the name, the folder it
 * is in.
 */
/* the ink of what git says of a row (VCS_*), as the editor's palette has
 * green and yellow on a base as light or as dark as the list's: 0 none */
static WMColor *vcsInk(int vcs, int state)
{
	static WMColor *ink[2][2];
	WMColor *text = WMListItemTextColor(scr, 0);
	int dark, k;

	if (vcs == VCS_CLEAN || (state & WLDSSelected))
		return NULL;
	dark = colour_light((unsigned long)(WMRedComponentOfColor(text) >> 8) << 16 |
			    (unsigned long)(WMGreenComponentOfColor(text) >> 8) << 8 |
			    (WMBlueComponentOfColor(text) >> 8));
	k = vcs == VCS_MODIFIED;
	if (ink[dark][k] == NULL)
		ink[dark][k] = EVCreateColour(scr, (dark ? palette_dark : palette_light)[k ? PAL_YELLOW : PAL_GREEN]);
	return ink[dark][k];
}

static void drawRow(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	struct tnode *n = nodeAt(index), *a;
	WMColor *ink = WMListItemTextColor(scr, state);
	WMColor *dim = WMListItemTextColor(scr, state & WLDSSelected ? state : state | WLDSDisabled);
	WMColor *git;
	int h = (int)rect->size.height, fh = (int)WMFontHeight(S.font), cy = rect->pos.y + h / 2;
	int ty = rect->pos.y + (h - fh) / 2, x = rect->pos.x + LEFT, lvl;
	const char *name;
	WMPixmap *icon;

	(void)l;
	(void)text;
	if (!S.query[0] && index == 0) {	/* the project: its name up to the buttons, if shown */
		int nx = x + ICON + 2, right = S.toolsShown && toolsLeft() > 0 ? toolsLeft() - GAP :
			rect->pos.x + (int)rect->size.width - GAP;

		chevron(p, ink, x, cy, !S.rootClosed);
		paintFitting(p, S.bold, ink, nx, rect->pos.y + (h - (int)WMFontHeight(S.bold)) / 2, right - nx,
			     project_name);
		return;
	}
	if (n == NULL)
		return;
	name = nameOf(n);
	if ((git = vcsInk(n->vcs, state)) != NULL)
		ink = git;
	if (state & WLDSDragged) {	/* carried under the pointer: its icon and its name, no more */
		x = rect->pos.x;
		if ((icon = icons_pixmap(name, n->dir, 0, ICON)) != NULL)
			WMPaintPixmap(p, icon, x, cy - ICON / 2);
		/* outlined in the list's colour: read over the names it passes */
		WMPaintOutlinedString(p, S.font, n->ignored ? dim : ink, WMGetWidgetBackgroundColor(S.list),
				      x + ICON + GAP, ty, name, (int)strlen(name));
		return;
	}
	if (S.query[0]) {
		if ((icon = icons_pixmap(name, n->dir, 0, ICON)) != NULL)
			WMPaintPixmap(p, icon, x, cy - ICON / 2);
		x += ICON + GAP;
		WMPaintString(p, S.font, n->ignored ? dim : ink, x, ty, name, (int)strlen(name));
		{	/* the folder it is in, after it */
			const char *rel = tree_rel(&S.T, n);
			int len = (int)(path_last(rel) - rel);

			while (len > 0 && (rel[len - 1] == '/' || rel[len - 1] == '\\'))
				len--;
			if (len > 0)
				WMPaintString(p, S.font, dim, x + WMWidthOfString(S.font, name, (int)strlen(name)) + 8, ty,
					      rel, len);
		}
		return;
	}
	/* the guides: a line down from each folder it is in */
	for (a = n->up, lvl = n->depth; a && a->up && lvl > 0; a = a->up, lvl--) {
		int gx = rect->pos.x + LEFT + lvl * INDENT + ICON / 2;

		WMPaintLine(p, WMSeparatorColor(scr), gx, rect->pos.y, gx, rect->pos.y + h - 1);
	}
	x += (n->depth + 1) * INDENT;
	if (n->dir)
		chevron(p, n->ignored ? dim : ink, x, cy, n->open);
	else if ((icon = icons_pixmap(name, 0, 0, ICON)) != NULL)
		WMPaintPixmap(p, icon, x, cy - ICON / 2);
	WMPaintString(p, S.font, n->ignored ? dim : ink, x + ICON + GAP, ty, name, (int)strlen(name));
}

/* ------------------------------------------------------------------ */
/* What is done                                                       */
/* ------------------------------------------------------------------ */

static void focusEditor(void)
{
	WMSetFocusToView(EVView(editor));
}

static void setOpen(struct tnode *n, int open)
{
	char path[PATH_MAX_ + 2];

	tree_path(n, path);
	tree_set_open(n, open);
	strcpy(S.sel, path);
	fill();
}

/* a folder opened or closed, a file opened in the editor; found by the
 * search, a folder shown in the tree */
static void activate(int r)
{
	struct tnode *n = nodeAt(r);
	char path[PATH_MAX_ + 2];

	if (r == 0 && !S.query[0]) {	/* the project's row: its files shown or not */
		S.rootClosed = !S.rootClosed;
		strcpy(S.sel, S.root);
		fill();
		return;
	}
	if (n == NULL)
		return;
	tree_path(n, path);
	if (n->dir && S.query[0]) {
		WMSetTextFieldText(S.search, "");
		S.query[0] = 0;
		tree_reveal(&S.T, path);
		strcpy(S.sel, path);
		fill();
		if ((r = rowOf(path)) >= 0 && nodeAt(r))
			setOpen(nodeAt(r), 1);
		WMSetFocusToWidget(S.list);
		return;
	}
	if (n->dir) {
		setOpen(n, !n->open);
		return;
	}
	strcpy(S.sel, path);
	diffview_hide();	/* the text, not its changes */
	strcpy(S.followed, path);	/* shown already */
	if (doc_open(path))	/* an error is said */
		focusEditor();
	app_update();
}

/* the file of row r opened, the focus left in the tree: to go on choosing */
static void openKeeping(int r)
{
	struct tnode *n = nodeAt(r);
	char path[PATH_MAX_ + 2];

	if (n == NULL || n->dir)
		return;
	tree_path(n, path);
	strcpy(S.sel, path);
	strcpy(S.followed, path);	/* shown already */
	doc_open(path);	/* an error is said */
	app_update();
	WMSetFocusToWidget(S.list);
}

static void why(const char *what, const char *reason, const char *path)
{
	char msg[300];

	snprintf(msg, sizeof msg, "%s (%s): ", what, reason);
	error(msg, path);
}

static void ask(int kind, const char *title, const char *msg, const char *text, const char *ok);

static void doPaste(int r)
{
	char dir[PATH_MAX_ + 2], to[PATH_MAX_ + 2], done[PATH_MAX_ + 2];

	if (S.xclip == NULL) {
		error(_("Cut or copy a file or a folder first (Ctrl+X, Ctrl+C)"), 0);
		return;
	}
	if (file_kind(S.xclip) == 0) {
		error(_("It is no longer there: "), S.xclip);
		free(S.xclip);
		S.xclip = NULL;
		return;
	}
	rowFolder(r, dir);
	path_join(to, dir, path_last(S.xclip));
	path_normalize(to);
	if (S.xcut && strcmp(to, S.xclip) == 0)
		return;	/* where it is */
	if (!S.xcut && file_kind(to) != 0) {	/* the name taken: asked, the free one first */
		if (!fs_copy_name(to, to)) {
			error(_("No name is free for a copy of "), S.xclip);
			return;
		}
		strcpy(S.pending, dir);
		ask(ASK_PASTE, _("Paste"), _("A copy named:"), path_last(to), _("Paste"));
		return;
	}
	if (fs_transfer(S.xclip, to, S.xcut, done) && S.xcut) {
		free(S.xclip);	/* moved: no more to paste */
		S.xclip = NULL;
	}
	refreshTo(done);
}

static void inputDone(WMInputPanel *panel, const char *text, void *data)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], done[PATH_MAX_ + 2];
	const char *r;
	int kind = (int)(intptr_t)data;

	(void)panel;
	S.input = NULL;
	done[0] = 0;
	if (text == NULL || text[0] == 0)
		return;
	switch (kind) {
	case ASK_NEWFILE:
	case ASK_NEWFOLDER:
		if (fs_bad_name(text))
			break;
		path_join(path, S.pending, text);
		path_normalize(path);
		if (kind == ASK_NEWFOLDER) {
			if ((r = dir_make(path)) != NULL) {
				why(_("Cannot make the folder"), r, path);
				break;
			}
		} else if (!fs_make_file(path)) {
			break;
		} else if (doc_open(path)) {	/* a new file: written in at once */
			focusEditor();
		}
		strcpy(done, path);
		break;
	case ASK_RENAME:
		if (fs_bad_name(text))
			break;
		fs_parent(S.pending, dir);
		path_join(path, dir, text);
		path_normalize(path);
		if (strcmp(path, S.pending) != 0)
			fs_transfer(S.pending, path, 1, done);
		break;
	case ASK_COPYTO:
	case ASK_MOVETO:
		/* a folder there: into it; from the folder of what is moved */
		fs_parent(S.pending, dir);
		if (text[0] == '/' || text[0] == '~')
			snprintf(path, sizeof path, "%s", text);
		else
			path_join(path, dir, text);
		path_normalize(path);
		if (file_kind(path) == 2) {
			strcpy(dir, path);
			path_join(path, dir, path_last(S.pending));
		}
		fs_transfer(S.pending, path, kind == ASK_MOVETO, done);
		break;
	case ASK_PASTE:
		if (fs_bad_name(text) || S.xclip == NULL)
			break;
		path_join(path, S.pending, text);
		fs_transfer(S.xclip, path, 0, done);
		break;
	}
	refreshTo(done);
	app_update();
}

/* the icon of what is asked: of the theme, else of the Waymaker icons */
static const char *askIcon(int kind)
{
	switch (kind) {
	case ASK_NEWFILE: return "document-new";
	case ASK_NEWFOLDER: return "folder-new";
	case ASK_COPYTO: return "edit-copy";
	case ASK_MOVETO: return "edit-cut";
	case ASK_PASTE: return "edit-paste";
	}
	return NULL;
}

static void ask(int kind, const char *title, const char *msg, const char *text, const char *ok)
{
	S.input = WMShowInputPanel(scr, win, title, msg, text, ok, _("Cancel"), inputDone, (void *)(intptr_t)kind);
	if (kind == ASK_RENAME)	/* a name written again: an editor's pen, or a text editor */
		(void)(WMSetInputPanelIconName(S.input, "edit-rename") ||
		       WMSetInputPanelIconName(S.input, "document-edit") ||
		       WMSetInputPanelIconName(S.input, "accessories-text-editor"));
	else
		WMSetInputPanelIconName(S.input, askIcon(kind));
}

static void trashDone(WMAlertPanel *panel, int result, void *data)
{
	const char *r;
	Bool forever = (Bool)(intptr_t)data;

	(void)panel;
	S.alert = NULL;
	if (result != WAPRDefault || fs_trash_refused(S.pending))	/* again: things change */
		return;
	if ((r = forever ? plat_delete(S.pending) : plat_trash(S.pending)) != NULL)
		why(forever ? _("Cannot delete") : _("Cannot move to the Trash"), r, S.pending);
	else
		doc_close_within(S.pending);	/* its tabs: what they showed is gone */
	refreshTo(NULL);
	app_update();
}

static void askTrash(int r, Bool forever)
{
	char msg[PATH_MAX_ + 160];

	if (nodeAt(r) == NULL) {
		error(_("Choose a file or a folder in the tree"), 0);
		return;
	}
	rowPath(r, S.pending);
	if (fs_trash_refused(S.pending))	/* the project, the home, what is open */
		return;
	snprintf(msg, sizeof msg,
		 forever ? _("Delete \"%s\" for good? It does not go to the Trash: it cannot be undone.")
			 : _("Move \"%s\" to the Trash?"),
		 path_last(S.pending));
	S.alert = WMShowAlertPanel(scr, win, forever ? _("Delete Permanently") : _("Move to Trash"), msg,
			 forever ? _("Delete") : _("Move to Trash"), _("Cancel"), NULL, trashDone,
			 (void *)(intptr_t)forever);
	WMSetAlertPanelIconName(S.alert, forever ? "edit-delete" : "user-trash");
}

static void showProperties(int r)
{
	struct file_info fi;
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], size[64], msg[PATH_MAX_ * 2 + 512];
	int n;

	rowPath(r, path);
	if (!file_info(path, &fi)) {
		error(_("Cannot read: "), path);
		return;
	}
	fs_parent(path, dir);
	n = snprintf(msg, sizeof msg, "%s: %s\n%s: %s\n%s: %s\n", _("Name"), path_last(path), _("Kind"),
		     fi.kind == 2 ? (fi.link ? _("Link to a folder") : _("Folder")) :
		     fi.kind == 1 ? (fi.link ? _("Link to a file") : _("File")) : _("Other"),
		     _("Location"), dir);
	if (fi.link && n < (int)sizeof msg)
		n += snprintf(msg + n, sizeof msg - (size_t)n, "%s: %s\n", _("Points to"), fi.target);
	if (fi.kind == 2) {
		pos_t files = 0, dirs = 0, bytes = 0;
		int all = dir_usage(path, &files, &dirs, &bytes, 300);

		fs_size_text(bytes, size);
		if (n < (int)sizeof msg)
			n += snprintf(msg + n, sizeof msg - (size_t)n, "%s: %s%s, %lu %s, %lu %s\n", _("Size"),
				      all ? "" : "> ", size, (unsigned long)files, _("files"), (unsigned long)dirs,
				      _("folders"));
	} else {
		fs_size_text(fi.size, size);
		if (n < (int)sizeof msg)
			n += snprintf(msg + n, sizeof msg - (size_t)n, "%s: %s\n", _("Size"), size);
	}
	if (n < (int)sizeof msg)
		snprintf(msg + n, sizeof msg - (size_t)n, "%s: %s\n%s: %s\n%s: %s", _("Modified"), fi.modified,
			 _("Permissions"), fi.mode, _("Owner"), fi.owner);
	WMSetAlertPanelIconName(WMShowAlertPanel(scr, win, _("Properties"), msg, _("OK"), NULL, NULL, NULL, NULL),
				"document-properties");
}

static void copyPath(int r, Bool relative)
{
	char path[PATH_MAX_ + 2];
	const char *s = path;

	rowPath(r, path);
	if (relative && fs_within(path, S.root)) {
		s = path + strlen(S.root);
		while (*s == '/' || *s == '\\')
			s++;
		if (*s == 0)
			s = ".";
	}
	clip_set(s, (pos_t)strlen(s), 0);	/* the editor's and the desktop's */
}

/* the active document's file chosen in the tree, its folders opened */
static void reveal(void)
{
	if (S.list == NULL || !settings_explorer() || S.root[0] == 0)
		return;
	if (docs == 0 || D->path == NULL || !fs_within(D->path, S.root))
		return;
	if (S.query[0]) {
		WMSetTextFieldText(S.search, "");
		S.query[0] = 0;
	}
	tree_reveal(&S.T, D->path);
	strcpy(S.sel, D->path);
	strcpy(S.followed, D->path);
	fill();
}

/* the project's folder ("" none), for what is said relative to it */
const char *sidebar_root(void)
{
	return S.root;
}

/* the active document's file chosen in the tree (a tab's Reveal in Explorer) */
void sidebar_reveal(void)
{
	reveal();
}

static void collapseAll(void)
{
	struct tnode *n = nodeAt(WMGetListSelectedItemRow(S.list));

	if (S.query[0]) {
		WMSetTextFieldText(S.search, "");
		S.query[0] = 0;
		n = NULL;
	}
	while (n && n->up && n->up != S.T.root)	/* the top folder it is in stays chosen */
		n = n->up;
	if (n && n->up)
		tree_path(n, S.sel);
	tree_collapse(&S.T);
	fill();
}

static void perform(int a, int r)
{
	char path[PATH_MAX_ + 2];
	struct tnode *n = nodeAt(r);

	switch (a) {
	case SB_OPEN:
		activate(r);
		break;
	case SB_NEWFILE:
	case SB_NEWFOLDER: {
		char name[PATH_MAX_ + 2];

		rowFolder(r, S.pending);
		if (n && n->dir && !n->open)
			setOpen(n, 1);
		if (a == SB_NEWFILE) {
			fs_untitled(S.pending, name);
			ask(ASK_NEWFILE, _("New File"), _("The name of the file:"), path_last(name), _("Create"));
		} else {
			ask(ASK_NEWFOLDER, _("New Folder"), _("The name of the folder:"), "", _("Create"));
		}
		break;
	}
	case SB_CUT:
	case SB_COPY:
		if (n == NULL) {
			error(_("Choose a file or a folder in the tree"), 0);
			break;
		}
		rowPath(r, path);
		free(S.xclip);
		S.xclip = strdup(path);
		S.xcut = a == SB_CUT;
		break;
	case SB_PASTE:
		doPaste(r);
		break;
	case SB_COPYPATH:
	case SB_COPYREL:
		copyPath(r, a == SB_COPYREL);
		break;
	case SB_RENAME:
		if (n == NULL)
			break;
		rowPath(r, S.pending);
		ask(ASK_RENAME, _("Rename"), _("The new name:"), path_last(S.pending), _("Rename"));
		break;
	case SB_TRASH:
	case SB_DELETE:
		askTrash(r, a == SB_DELETE);
		break;
	case SB_COPYTO:
	case SB_MOVETO:
		if (n == NULL)
			break;
		rowPath(r, S.pending);
		ask(a == SB_COPYTO ? ASK_COPYTO : ASK_MOVETO, a == SB_COPYTO ? _("Copy To") : _("Move To"),
		    _("To the folder (or the new path), from the folder it is in:"), "",
		    a == SB_COPYTO ? _("Copy") : _("Move"));
		break;
	case SB_SETPROJECT:
		rowFolder(r, path);
		project_set(path);	/* an error is said; the root follows (sidebar_update) */
		break;
	case SB_COLLAPSE:
		collapseAll();
		break;
	case SB_REVEAL:
		reveal();
		break;
	case SB_CHANGES:
		if (n == NULL || n->dir || n->vcs != VCS_MODIFIED)
			break;
		rowPath(r, path);
		diffview_show(path);	/* an error is said */
		break;
	case SB_HIDDEN:
		show_hidden = (char)!show_hidden;
		refreshTo(NULL);
		break;
	case SB_IGNORED:
		show_ignored = (char)!show_ignored;
		settings_find_changed();
		refreshTo(NULL);
		break;
	case SB_RIGHT:
		app_set_explorer_side(!settings_explorer_side());
		break;
	case SB_PROPERTIES:
		showProperties(r);
		break;
	case SB_TERMINAL:	/* the terminal of the person's defaults, in the folder */
		rowFolder(r, path);
		if (WMLaunchTerminal(path) < 0)
			error(_("The terminal could not be started"), path);
		break;
	}
	app_update();
}

/* ------------------------------------------------------------------ */
/* The menu                                                           */
/* ------------------------------------------------------------------ */

static const struct {
	int action;
	const char *title, *keys, *icon;
} menuItems[] = {
	{ SB_OPEN, N_("Open"), "Enter", "document-open" },
	{ SB_CHANGES, N_("Open Changes"), NULL, NULL },
	{ -1, NULL, NULL, NULL },
	{ SB_NEWFILE, N_("New File..."), NULL, "document-new" },
	{ SB_NEWFOLDER, N_("New Folder..."), NULL, "folder-new" },
	{ -1, NULL, NULL, NULL },
	{ SB_CUT, N_("Cut"), "Ctrl+X", "edit-cut" },
	{ SB_COPY, N_("Copy"), "Ctrl+C", "edit-copy" },
	{ SB_PASTE, N_("Paste"), "Ctrl+V", "edit-paste" },
	{ -1, NULL, NULL, NULL },
	{ SB_COPYPATH, N_("Copy Path"), NULL, NULL },
	{ SB_COPYREL, N_("Copy Relative Path"), NULL, NULL },
	{ -1, NULL, NULL, NULL },
	{ SB_RENAME, N_("Rename..."), "F2", NULL },
	{ SB_COPYTO, N_("Copy To..."), NULL, NULL },
	{ SB_MOVETO, N_("Move To..."), NULL, NULL },
	{ SB_TRASH, N_("Move to Trash"), "Del", "user-trash" },
	{ SB_DELETE, N_("Delete Permanently"), "Shift+Del", "edit-delete" },
	{ -1, NULL, NULL, NULL },
	{ SB_SETPROJECT, N_("Set as Project Folder"), NULL, "folder-open" },
	{ SB_TERMINAL, N_("Open Terminal Here"), NULL, "utilities-terminal" },
	{ SB_REVEAL, N_("Reveal Active File"), NULL, NULL },
	{ SB_COLLAPSE, N_("Collapse All"), NULL, NULL },
	{ SB_HIDDEN, N_("Show Hidden Files"), NULL, NULL },
	{ SB_IGNORED, N_("Show Ignored Files"), NULL, NULL },
	{ SB_RIGHT, N_("Explorer at the Right"), NULL, NULL },
	{ -1, NULL, NULL, NULL },
	{ SB_PROPERTIES, N_("Properties"), "Alt+Enter", "document-properties" },
};

static void menuChosen(WMWidget *w, void *data)
{
	(void)w;
	perform((int)(intptr_t)data, S.menuRow);
}

/*
 * Made as it opens, and again as Shift is pressed or let go while it is
 * open: Move to Trash, Delete Permanently in its place while Shift is
 * held (as Shift+Del), not chosen by a slip; what needs a row, Paste
 * without a file to paste, the checks.
 */
static void menuFill(WMMenu *m, void *data)
{
	Bool row = nodeAt(S.menuRow) != NULL;
	int forever = (WMGetMenuModifiers(m) & ShiftMask) != 0;
	size_t i;

	(void)data;
	WMRemoveAllMenuItems(m);
	for (i = 0; i < sizeof menuItems / sizeof menuItems[0]; i++) {
		WMMenuItem *item;
		int a = menuItems[i].action;

		if (a < 0) {
			WMAddMenuSeparator(m);
			continue;
		}
		if (a == (forever ? SB_TRASH : SB_DELETE))
			continue;
		item = WMAddMenuItem(m, _(menuItems[i].title), menuChosen, (void *)(intptr_t)a);
		if (menuItems[i].keys)
			WMSetMenuItemShortcut(item, menuItems[i].keys);
		if (menuItems[i].icon)
			WMSetMenuItemIconName(m, item, menuItems[i].icon);
		switch (a) {
		case SB_OPEN: case SB_CUT: case SB_COPY: case SB_RENAME: case SB_TRASH: case SB_DELETE:
		case SB_COPYTO: case SB_MOVETO:
			WMSetMenuItemEnabled(item, row);
			break;
		case SB_PASTE:
			WMSetMenuItemEnabled(item, S.xclip != NULL);
			break;
		case SB_CHANGES:	/* a file git has, modified (a new one: nothing to compare) */
			WMSetMenuItemEnabled(item, row && !nodeAt(S.menuRow)->dir && nodeAt(S.menuRow)->vcs == VCS_MODIFIED);
			break;
		case SB_REVEAL:
			WMSetMenuItemEnabled(item, docs && D->path && fs_within(D->path, S.root));
			break;
		case SB_HIDDEN:
			WMSetMenuItemState(item, show_hidden != 0);
			break;
		case SB_IGNORED:
			WMSetMenuItemState(item, show_ignored != 0);
			break;
		case SB_RIGHT:
			WMSetMenuItemState(item, settings_explorer_side() == 1);
			break;
		}
	}
}

static WMMenu *makeMenu(void)
{
	WMMenu *m = WMCreateMenu(scr, NULL);

	WMSetMenuShowsIndicators(m, True);	/* the check of Show Hidden Files, Show Ignored Files, at the Right */
	WMSetMenuFillAction(m, menuFill, NULL);
	WMSetMenuRefillsOnModifiers(m, True);	/* Shift: Move to Trash and Delete Permanently trade places */
	return m;
}

/* the menu of row r (-1: the project's folder), at x, y of the screen;
 * shift: Shift held as it opens */
static void popUpMenu(int r, int x, int y, Bool shift)
{
	S.menuRow = r;
	if (r >= 0)
		selectRow(r);
	WMSetMenuModifiers(S.menu, shift ? ShiftMask : 0);
	WMPopUpMenuFromView(S.menu, WMWidgetView(S.list), x, y);
}

/* ------------------------------------------------------------------ */
/* Events                                                             */
/* ------------------------------------------------------------------ */

static void listClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	activate(WMGetListSelectedItemRow(S.list));
}

/* the folder a row dragged would go into, over row (-1: past the last):
 * a folder's row, a file's folder; -1 none (where it is already, in itself) */
static int dropTarget(WMList *l, int from, int row, void *data)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], up[PATH_MAX_ + 2];

	(void)l;
	(void)data;
	if (nodeAt(from) == NULL)	/* the project's row */
		return -1;
	rowPath(from, path);
	if ((row < 0 || row < rowsBefore()) && !S.query[0])
		strcpy(dir, S.root);
	else if (nodeAt(row) == NULL)
		return -1;
	else
		rowFolder(row, dir);
	fs_parent(path, up);
	if (fs_within(dir, path) || strcmp(dir, up) == 0)
		return -1;
	return rowOf(dir);
}

/* resting on a folder closed while a row is dragged: opened, to go on into
 * the folders in it; where the one dragged is now */
static int dropSpring(WMList *l, int from, int row, void *data)
{
	struct tnode *n = nodeAt(row);
	char path[PATH_MAX_ + 2];

	(void)l;
	(void)data;
	rowPath(from, path);
	strcpy(S.sel, path);	/* the one dragged stays chosen */
	if (row == 0 && !S.query[0] && S.rootClosed) {
		S.rootClosed = False;
		fill();
	} else if (n && n->dir && !n->open && !S.query[0]) {
		tree_set_open(n, 1);
		fill();
	}
	return rowOf(path);
}

/* a row dragged to a folder (dropTarget's): moved into it */
static void rowDragged(WMList *l, int from, int to, Bool into, void *data)
{
	char path[PATH_MAX_ + 2], dir[PATH_MAX_ + 2], dst[PATH_MAX_ + 2], done[PATH_MAX_ + 2];

	(void)l;
	(void)data;
	if (!into || nodeAt(from) == NULL)
		return;
	rowPath(from, path);
	rowPath(to, dir);
	path_join(dst, dir, path_last(path));
	path_normalize(dst);
	if (strcmp(dst, path) == 0)
		return;	/* where it is */
	if (fs_transfer(path, dst, 1, done))
		refreshTo(done);
	app_update();
}

static void listButton(WMEvent *e, void *data)
{
	(void)data;
	if (e->type == ButtonPress && e->button == Button3)
		popUpMenu(WMGetListRowAtY(S.list, e->y), e->x_root, e->y_root, (e->state & ShiftMask) != 0);
}

/* the row chosen by a key (none chosen: the first); above the first in
 * a search, back to it */
static void moveBy(int key, int r)
{
	int page = visibleRows() > 1 ? visibleRows() - 1 : 1, to, n;

	if (S.listed <= 0)
		return;
	switch (key) {
	case WK_Up:
	case WK_KP_Up:
		if (r <= 0 && S.query[0]) {
			WMSetFocusToWidget(S.search);
			return;
		}
		to = r - 1;
		break;
	case WK_Down:
	case WK_KP_Down:
		to = r + 1;
		break;
	case WK_Page_Up:
	case WK_KP_Page_Up:
		to = r - page;
		break;
	case WK_Page_Down:
	case WK_KP_Page_Down:
		to = r + page;
		break;
	case WK_Home:
	case WK_KP_Home:
		to = 0;
		break;
	default:
		to = S.listed - 1;
		break;
	}
	if (r < 0)
		to = 0;
	to = to < 0 ? 0 : to >= S.listed ? S.listed - 1 : to;
	WMSelectListItem(S.list, to);
	rowPath(to, S.sel);
	/* out of sight: scrolled just to it */
	n = visibleRows();
	if (to == 0)
		WMSetListPosition(S.list, 0);
	else if (to < firstSeen())
		scrollToTop(to);
	else if (to >= WMGetListPosition(S.list) + n)
		WMSetListPosition(S.list, to - n + 1);
}

/* the keys of the tree, before the window's shortcuts: 1 if one of them */
int sidebar_key(WMEvent *e)
{
	int r, ctrl, shift, alt;
	struct tnode *n;

	if (S.list == NULL || e->type != KeyPress || WMGetFocusedView(win) != WMWidgetView(S.list))
		return 0;
	r = WMGetListSelectedItemRow(S.list);
	n = nodeAt(r);
	ctrl = (e->state & ControlMask) != 0;
	shift = (e->state & ShiftMask) != 0;
	alt = (e->state & Mod1Mask) != 0;
	switch (e->keysym) {
	case WK_Up:	/* moved by the tree, not the list: its action would open the row */
	case WK_KP_Up:
	case WK_Down:
	case WK_KP_Down:
	case WK_Page_Up:
	case WK_KP_Page_Up:
	case WK_Page_Down:
	case WK_KP_Page_Down:
	case WK_Home:
	case WK_KP_Home:
	case WK_End:
	case WK_KP_End:
		if (ctrl || alt)
			return 0;
		moveBy(e->keysym, r);
		return 1;
	case WK_Right:
	case WK_KP_Right:
		if (n && !n->dir) {	/* a file: opened, the keys still the tree's */
			openKeeping(r);
			return 1;
		}
		if (r == 0 && !S.query[0]) {
			if (S.rootClosed)
				activate(0);
			else if (S.listed > 1)
				selectRow(1);
			return 1;
		}
		if (n && n->dir && !S.query[0]) {
			if (!n->open)
				setOpen(n, 1);
			else if (r + 1 < S.listed && nodeAt(r + 1) && nodeAt(r + 1)->up == n)
				selectRow(r + 1);
		}
		return 1;
	case WK_Left:
	case WK_KP_Left:
		if (S.query[0]) {	/* back to the search */
			WMSetFocusToWidget(S.search);
			return 1;
		}
		if (r == 0 && !S.query[0] && !S.rootClosed)
			activate(0);
		if (n && !S.query[0]) {
			if (n->dir && n->open) {
				setOpen(n, 0);
			} else if (n->up) {	/* the folder it is in (the project's row) */
				char path[PATH_MAX_ + 2];

				tree_path(n->up, path);
				selectRow(rowOf(path));
			}
		}
		return 1;
	case WK_Return:
	case WK_KP_Enter:
		if (alt)
			perform(SB_PROPERTIES, r);
		else
			activate(r);
		return 1;
	case WK_F1 + 1:	/* F2 */
		perform(SB_RENAME, r);
		return 1;
	case WK_Delete:
	case WK_KP_Delete:
		perform(shift ? SB_DELETE : SB_TRASH, r);
		return 1;
	case WK_Escape:
		focusEditor();
		return 1;
	case WK_Menu:
	case WK_F10:
		if (e->keysym == WK_F10 && !shift)
			return 0;
		{
			WMPoint at = WMGetViewScreenPosition(WMWidgetView(S.list));
			double z = WMGetWindowZoom(win);
			int top = WMGetListPosition(S.list), h = WMGetListItemHeight(S.list);

			popUpMenu(r, at.x + (int)(24 * z), at.y + (int)(((r < 0 ? 0 : r - top) + 1) * h * z), False);
		}
		return 1;
	}
	if (ctrl && !alt) {
		switch (e->keysym) {
		case 'c':
		case 'C':
			perform(SB_COPY, r);
			return 1;
		case 'x':
		case 'X':
			perform(SB_CUT, r);
			return 1;
		case 'v':
		case 'V':
			perform(SB_PASTE, r);
			return 1;
		}
	}
	return 0;
}

static void queryChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	char *text = WMGetTextFieldText(S.search);

	(void)self;
	(void)notif;
	snprintf(S.query, sizeof S.query, "%s", text ? text : "");
	free(text);
	if (S.query[0])
		S.sel[0] = 0;	/* the best match chosen */
	fill();
	app_work();	/* the search walks the folders while idle */
}

static void queryEnded(WMTextFieldDelegate *self, WMNotification *notif)
{
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	(void)self;
	if (movement == WMReturnTextMovement) {
		activate(WMGetListSelectedItemRow(S.list));
	} else if (movement == WMEscapeTextMovement) {
		if (S.query[0]) {
			WMSetTextFieldText(S.search, "");
			S.query[0] = 0;
			fill();
		} else {
			focusEditor();
		}
	}
}

static WMTextFieldDelegate searchDelegate = { NULL, NULL, queryChanged, queryEnded, NULL, NULL };

/* Down in the search: to the rows */
static void searchKey(WMEvent *e, void *data)
{
	(void)data;
	if (e->type == KeyPress && (e->keysym == WK_Down || e->keysym == WK_KP_Down) && S.listed > 0) {
		WMSetFocusToWidget(S.list);
		if (WMGetListSelectedItemRow(S.list) < 0)
			selectRow(0);
	}
}

/* ------------------------------------------------------------------ */
/* The side bar                                                       */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* The buttons on the project's row                                   */
/* ------------------------------------------------------------------ */

#define TOOL 22		/* a button's square */
#define TOOL_RIGHT 8	/* the last one from the right edge (the scroller over it) */
#define TOOL_LINE 0.6	/* half the width of the lines drawn */

static const struct {
	int action;
	const char *tip;
} tools[4] = {
	{ SB_NEWFILE, N_("New File...") },
	{ SB_NEWFOLDER, N_("New Folder...") },
	{ -1, N_("Refresh Explorer") },
	{ SB_COLLAPSE, N_("Collapse Folders in Explorer") },
};

static void toolLine(WMPainter *p, WMColor *ink, double ox, double oy, double x0, double y0, double x1, double y1)
{
	WMPaintCapsule(p, ink, ox + x0, oy + y0, ox + x1, oy + y1, TOOL_LINE);
}

/* the pictures, lines in a square of 16 at (ox, oy) */
static void paintTool(WMView *view, WMPainter *p, void *data)
{
	int i = (int)(intptr_t)data, k;
	WMSize size = WMGetViewSize(view);
	double ox = ((int)size.width - 16) / 2.0, oy = ((int)size.height - 16) / 2.0;
	WMColor *ink = WMTextColor(scr);

	if (!S.toolsShown)
		return;
	if (i == S.toolHover) {	/* under the pointer: a soft circle behind it */
		WMColor *c = WMCreateRGBAColor(scr, WMRedComponentOfColor(ink), WMGreenComponentOfColor(ink),
					       WMBlueComponentOfColor(ink), 0x1c00, False);
		double cx = size.width / 2.0, cy = size.height / 2.0;

		WMPaintCapsule(p, c, cx, cy, cx, cy, (size.width < size.height ? size.width : size.height) / 2.0);
		WMReleaseColor(c);
	}
	switch (i) {
	case 0:	/* a page, its corner folded, a plus */
		toolLine(p, ink, ox, oy, 3, 1.5, 8.5, 1.5);
		toolLine(p, ink, ox, oy, 8.5, 1.5, 12, 5);
		toolLine(p, ink, ox, oy, 12, 5, 12, 8);
		toolLine(p, ink, ox, oy, 8.5, 1.5, 8.5, 5);
		toolLine(p, ink, ox, oy, 8.5, 5, 12, 5);
		toolLine(p, ink, ox, oy, 3, 1.5, 3, 14.5);
		toolLine(p, ink, ox, oy, 3, 14.5, 8, 14.5);
		toolLine(p, ink, ox, oy, 9.5, 12, 15, 12);
		toolLine(p, ink, ox, oy, 12.25, 9.25, 12.25, 14.75);
		break;
	case 1:	/* a folder, a plus */
		toolLine(p, ink, ox, oy, 1.5, 3, 6, 3);
		toolLine(p, ink, ox, oy, 6, 3, 7.5, 4.75);
		toolLine(p, ink, ox, oy, 7.5, 4.75, 14.5, 4.75);
		toolLine(p, ink, ox, oy, 14.5, 4.75, 14.5, 8);
		toolLine(p, ink, ox, oy, 1.5, 3, 1.5, 13.5);
		toolLine(p, ink, ox, oy, 1.5, 13.5, 8, 13.5);
		toolLine(p, ink, ox, oy, 9.5, 12, 15, 12);
		toolLine(p, ink, ox, oy, 12.25, 9.25, 12.25, 14.75);
		break;
	case 2: {	/* a circle open at its top right, an arrow at its top */
		double cx = 8, cy = 8.5, r = 5.5, a0 = -M_PI / 5, a1 = 1.5 * M_PI, a, b;

		for (k = 0; k < 24; k++) {
			a = a0 + (a1 - a0) * k / 24;
			b = a0 + (a1 - a0) * (k + 1) / 24;
			toolLine(p, ink, ox, oy, cx + r * cos(a), cy + r * sin(a), cx + r * cos(b), cy + r * sin(b));
		}
		toolLine(p, ink, ox, oy, cx + 1, cy - r, cx - 2, cy - r - 3);
		toolLine(p, ink, ox, oy, cx + 1, cy - r, cx - 2, cy - r + 3);
		break;
	}
	case 3:	/* a square with a minus, another behind it */
		toolLine(p, ink, ox, oy, 4.5, 4.5, 14.5, 4.5);
		toolLine(p, ink, ox, oy, 14.5, 4.5, 14.5, 14.5);
		toolLine(p, ink, ox, oy, 14.5, 14.5, 4.5, 14.5);
		toolLine(p, ink, ox, oy, 4.5, 14.5, 4.5, 4.5);
		toolLine(p, ink, ox, oy, 7, 9.5, 12, 9.5);
		toolLine(p, ink, ox, oy, 1.5, 11.5, 1.5, 1.5);
		toolLine(p, ink, ox, oy, 1.5, 1.5, 11.5, 1.5);
		break;
	}
}

static void toolDone(int i)
{
	int r = WMGetListSelectedItemRow(S.list);

	if (tools[i].action >= 0)
		perform(tools[i].action, r < 0 ? 0 : r);
	else {
		refreshTo(NULL);
		app_update();
	}
}

static void toolEvents(WMEvent *e, void *data)
{
	int i = (int)(intptr_t)data;

	switch (e->type) {
	case EnterNotify:
		S.toolHover = i;
		WMRedisplayWidget(S.tool[i]);
		break;
	case LeaveNotify:
		if (S.toolHover == i)
			S.toolHover = -1;
		WMRedisplayWidget(S.tool[i]);
		break;
	case ButtonRelease:	/* released on it: done */
		if (e->button == Button1 && S.toolsShown && e->x >= 0 && e->y >= 0 &&
		    e->x < (int)WMWidgetWidth(S.tool[i]) && e->y < (int)WMWidgetHeight(S.tool[i]))
			toolDone(i);
		break;
	}
}

/* the buttons shown while the pointer is over the Explorer (any of it) */
static void showTools(Bool shown)
{
	int i;

	if (S.toolsShown == shown)
		return;
	S.toolsShown = shown;
	for (i = 0; i < 4; i++) {
		WMSetBalloonTextForView(shown ? _(tools[i].tip) : NULL, WMWidgetView(S.tool[i]));
		WMRedisplayWidget(S.tool[i]);
	}
	WMRedisplayWidget(S.list);	/* the project's name: cut where they begin, or whole */
}

static void boxCrossed(WMEvent *e, void *data)
{
	(void)data;
	if (e->type == EnterNotify)
		showTools(True);
	else if (e->type == LeaveNotify)
		showTools(False);
}

/* where the buttons start in the list; 0: not shown */
static int toolsLeft(void)
{
	int x = (int)WMWidgetWidth(S.list) - TOOL_RIGHT - 4 * TOOL;

	return S.tool[0] && WMWidgetIsMapped(S.tool[0]) ? x : 0;
}

/* at the right of the project's row, over the list: not in a search (the
 * row stays at the top when the others scroll); the project's
 * name cut before them, as far as it must (at the narrowest, its chevron
 * alone); not over the chevron */
static void placeTools(void)
{
	int i, h, x, y;
	Bool shown;

	if (S.tool[0] == NULL)
		return;
	h = WMGetListItemHeight(S.list);
	x = (int)WMWidgetWidth(S.list) - TOOL_RIGHT - 4 * TOOL;
	shown = !S.query[0] && WMGetListNumberOfRows(S.list) > 0 && x >= LEFT + ICON;
	y = (h - TOOL) / 2;
	for (i = 0; i < 4; i++) {
		WMMoveWidget(S.tool[i], x + i * TOOL, y);
		if (shown != (WMWidgetIsMapped(S.tool[i]) != 0)) {
			if (shown)
				WMMapWidget(S.tool[i]);
			else
				WMUnmapWidget(S.tool[i]);
		}
	}
	WMRedisplayWidget(S.list);	/* the project's name, as far as they leave it */
}

static void listMoved(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	placeTools();
}

static void makeTools(void)
{
	int i;

	for (i = 0; i < 4; i++) {
		S.tool[i] = WMCreateDrawingArea((WMWidget *)S.list);
		WMSetViewTransparent(WMWidgetView(S.tool[i]), True);
		WMSetViewPaintProc(WMWidgetView(S.tool[i]), paintTool, (void *)(intptr_t)i);
		WMCreateEventHandler(WMWidgetView(S.tool[i]), EnterWindowMask | LeaveWindowMask | ButtonPressMask |
				     ButtonReleaseMask, toolEvents, (void *)(intptr_t)i);
		WMResizeWidget(S.tool[i], TOOL, TOOL);
		WMRealizeWidget(S.tool[i]);
	}
	S.toolHover = -1;
	WMSetViewNotifySizeChanges(WMWidgetView(S.list), True);
	WMAddNotificationObserver(listMoved, &S, WMViewSizeDidChangeNotification, WMWidgetView(S.list));
	WMAddNotificationObserver(listMoved, &S, WMListDidScrollNotification, S.list);
	placeTools();
}

/* for the tests: a button on the project's row (0 New File... 3 Collapse), shown or not */
WMWidget *sidebar_tool(int i)
{
	return i >= 0 && i < 4 ? S.tool[i] : NULL;
}

Bool sidebar_tools_shown(void)
{
	return S.toolsShown;
}

WMWidget *sidebar_create(WMWidget *parent)
{
	WMBox *head;
	int fh, px;

	S.box = WMCreateColumnBox(parent);
	WMSetBoxBorderWidth(S.box, 0);
	WMSetBoxSpacing(S.box, 0);
	S.font = WMSystemFontOfSize(scr, app_text_px());	/* as the text's: larger than the menus' */
	fh = (int)WMFontHeight(S.font);
	S.bold = WMBoldSystemFontOfSize(scr, app_text_px());
	/* the heading and the search, a margin around them; the rows from edge to edge */
	head = WMCreateColumnBox(S.box);
	WMSetBoxBorderWidth(head, 6);
	WMSetBoxSpacing(head, 4);
	WMAddBoxWidget(S.box, head, False, True);
	S.title = WMCreateLabel(head);	/* the heading, small and dim, as an editor's side bar has it */
	px = app_text_px() * 2 / 3;	/* the heading: smaller than the rows */
	S.small = WMSystemFontOfSize(scr, px < 9 ? 9 : px);
	WMSetLabelFont(S.title, S.small);
	WMSetLabelText(S.title, _("EXPLORER"));
	WMSetLabelTextColor(S.title, WMSecondaryTextColor(scr));
	WMSetLabelTextAlignment(S.title, WALeft);
	WMSetWidgetPreferredSize(S.title, 10, (unsigned)WMFontHeight(S.small));
	WMAddBoxWidget(head, S.title, False, True);
	S.search = WMCreateTextField(head);
	WMSetTextFieldPlaceholder(S.search, _("Search files"));
	WMSetTextFieldFont(S.search, S.font);
	WMSetTextFieldDelegate(S.search, &searchDelegate);
	WMCreateEventHandler(WMWidgetView(S.search), KeyPressMask, searchKey, NULL);
	WMAddBoxWidget(head, S.search, False, True);
	WMMapSubwidgets(head);
	S.list = WMCreateList(S.box);
	WMSetListFlat(S.list, True);
	WMSetListUserDrawProc(S.list, drawRow);
	WMSetListUserDrawItemHeight(S.list, (unsigned short)((fh > ICON ? fh : ICON) + 6));
	WMSetListAction(S.list, listClicked, NULL);
	WMSetListReorderable(S.list, rowDragged, NULL, True);	/* a file dragged to a folder: moved there */
	WMSetListDropProcs(S.list, dropTarget, dropSpring);
	WMCreateEventHandler(WMWidgetView(S.list), ButtonPressMask, listButton, NULL);
	WMAddBoxWidget(S.box, S.list, True, True);
	WMMapSubwidgets(S.box);
	makeTools();
	WMCreateEventHandler(WMWidgetView(S.box), EnterWindowMask | LeaveWindowMask, boxCrossed, NULL);
	S.menu = makeMenu();
	S.menuRow = -1;
	S.gen = project_gen - 1;	/* the root read at the first update */
	return (WMWidget *)S.box;
}

/* after a change: the project's folder, the active document's file shown */
void sidebar_update(void)
{
	if (S.list == NULL || !settings_explorer())
		return;
	if (!S.started || S.gen != project_gen)
		setRoot();
	if (docs && D->path && strcmp(D->path, S.followed) != 0 && fs_within(D->path, S.root) && !S.query[0]) {
		tree_reveal(&S.T, D->path);
		strcpy(S.sel, D->path);
		strcpy(S.followed, D->path);
		fill();
	}
}

/* now and then: what changed on the disk, in the folders open */
void sidebar_check(void)
{
	if (S.list == NULL || !settings_explorer() || S.T.root == NULL || S.query[0])
		return;
	tree_reload(&S.T);
	fill();
}

Bool sidebar_busy(void)
{
	return S.list && settings_explorer() && S.query[0] && S.T.walking;
}

/* some of the search's walk: what it found listed */
void sidebar_idle(void)
{
	if (!sidebar_busy())
		return;
	tree_walk(&S.T, 15, NULL);
	fill();
}

void sidebar_focus(void)
{
	if (S.list)
		WMSetFocusToWidget(S.list);
}

WMList *sidebar_list(void)
{
	return S.list;
}

WMTextField *sidebar_search(void)
{
	return S.search;
}

WMMenu *sidebar_menu(void)
{
	return S.menu;
}

WMInputPanel *sidebar_input(void)
{
	return S.input;
}

WMAlertPanel *sidebar_alert(void)
{
	return S.alert;
}

/* the row of a path, -1: not shown */
int sidebar_row_of(const char *path)
{
	return rowOf(path);
}
