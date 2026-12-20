/* The open documents in tabs, a row over the text, as the window has
 * them: each its name (the end of the folder it is in, dim, when another
 * one open has that name), then a dot while it has unsaved changes, else
 * its close button (×) on the active one and the one under the mouse.
 * The tabs keep an order of their own (the documents' list is the order
 * they were last used in): a document opened, a tab at the end; closed,
 * its tab out; a tab dragged stays where it was put.  A click shows a
 * document; its × (or the middle button) closes it, asked first when it
 * has changes; the wheel scrolls the row when they do not all fit, the
 * active one kept in sight.  The mouse on a tab: its whole path under it
 * (the home as ~).  The right button on a tab, or Shift+F10 in the text:
 * its menu (close it, the others, those at its right, the saved ones,
 * all; its path copied; its file shown in the Explorer, or its folder
 * opened as the project's). */
#include <stdlib.h>
#include <string.h>
#include "console.h"

#define MAXT	256

static struct doc *order[MAXT];	/* the documents, in the order of the tabs */
static int n;
static int scroll;		/* the columns of the row scrolled out at its left */
static int hover = -1, drag = -1;	/* the tab under the mouse, the one dragged */
static int pressx;		/* where the dragged one was taken */
static char dragged;		/* it moved: not a click */
static int tipx, tipy = -1;	/* the path shown: under the tab under the mouse */
static int shownx = -1, showny = -1;	/* where it was drawn last */
static int rowy = -1, rowx1, rowx2;	/* the row, on the whole screen */

/* the place of each tab in the row (before it is scrolled), and its width */
static int tx[MAXT], tw[MAXT];

static void menu_at(int i, int x, int y);

static int
is_open(const struct doc *d)
{
	int i;

	for(i = 0; i < ndocs; i++)
		if(doc_nth(i) == d)
			return 1;
	return 0;
}

/* the tabs as the documents are: closed ones out, new ones at the end
 * (the first opened first) */
static void
sync(void)
{
	int i, j;

	for(i = j = 0; i < n; i++)
		if(is_open(order[i]))
			order[j++] = order[i];
	n = j;
	for(i = ndocs - 1; i >= 0 && n < MAXT; i--) {
		struct doc *d = doc_nth(i);

		for(j = 0; j < n && order[j] != d; j++)
			;
		if(j == n)
			order[n++] = d;
	}
}

/* the end of the folder a document is in, as few parts as tell it from
 * the others open of its name ("" none of that name) */
static void
detail(const struct doc *d, char *out, size_t max)
{
	int i, shared = 0;

	out[0] = 0;
	for(i = 0; i < ndocs; i++)
		if(doc_nth(i) != d && strcmp(doc_nth(i)->name, d->name) == 0)
			shared = 1;
	if(shared)
		doc_tell_apart(d, out, max);
}

static int
width_of(const struct doc *d)
{
	char more[PATH_MAX_];
	int w = 1 + utf8_width(d->name) + 1 + 1 + 1;	/* blank, name, blank, ● or ×, blank */

	detail(d, more, sizeof more);
	if(more[0])
		w += utf8_width(more) + 1;
	return w;
}

static void
layout(void)
{
	int i, x = 0;

	for(i = 0; i < n; i++) {
		tx[i] = x;
		tw[i] = width_of(order[i]);
		x += tw[i] + 1;		/* a line between them */
	}
}

static int
active(void)
{
	int i;

	for(i = 0; docs && i < n; i++)
		if(order[i] == D)
			return i;
	return -1;
}

/* the tab at column x of the row: -1 none; *close: on its × */
static int
tab_at(int x, int *close)
{
	int i;

	*close = 0;
	x += scroll;
	for(i = 0; i < n; i++)
		if(x >= tx[i] && x < tx[i] + tw[i]) {
			*close = x == tx[i] + tw[i] - 2;
			return i;
		}
	return -1;
}

/* tab i shown, then closed as File > Close does (asked when it has changes) */
static void
close_tab(int i)
{
	if(i < 0 || i >= n)
		return;
	if(order[i] != D)
		doc_activate(order[i]);
	st.wants_close = 1;
	ui_again = 1;
}

/* the row of the tabs, from x1 to x2 on row y (of the part of the screen
 * of the text) */
void
draw_tabs(int x1, int y, int x2)
{
	struct mouse *ms = &term_mouse;
	char more[PATH_MAX_];
	int i, a, close, x, w = x2 - x1 + 1, act, total;

	sync();
	layout();
	act = active();
	rowy = y;
	rowx1 = x1 + scr_viewport_x();
	rowx2 = x2 + scr_viewport_x();
	total = n ? tx[n - 1] + tw[n - 1] : 0;
	/* the mouse: over a tab, a click, the middle button, a drag, the wheel */
	if(ui_key == K_MOUSE && ui_mouse_ok() && st.menu < 0 && (ms->y == y || drag >= 0)) {
		i = ms->y == y && ms->x >= x1 && ms->x <= x2 ? tab_at(ms->x - x1, &close) : -1;
		if(ms->kind == M_MOVE) {
			if(i != hover)
				ui_again = 1;
			hover = i;
		} else if(ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN) {
			scroll += ms->kind == M_WHEELUP ? -8 : 8;
			ui_key = 0;
		} else if(ms->kind == M_PRESS && i >= 0 && ms->button == MB_MIDDLE) {
			close_tab(i);
			ui_key = 0;
		} else if(ms->kind == M_PRESS && i >= 0 && ms->button == MB_RIGHT) {
			menu_at(i, ms->x + scr_viewport_x(), y + 1);	/* under the tab, where the click was */
			ui_key = 0;
		} else if(ms->kind == M_PRESS && i >= 0 && ms->button == MB_LEFT) {
			if(close)
				close_tab(i);
			else {
				if(order[i] != D) {
					doc_activate(order[i]);
					rows_stale = 1;
					bar_stale = 1;
				}
				drag = i;
				dragged = 0;
				pressx = ms->x;
				ui_steal(ID_EDITOR);
			}
			ui_key = 0;
		} else if(ms->kind == M_DRAG && drag >= 0) {
			/* past the middle of the one beside: its place taken */
			int to = drag, mid;

			if(ms->x != pressx)
				dragged = 1;
			mid = ms->x - x1 + scroll;
			while(to > 0 && mid < tx[to - 1] + tw[to - 1] / 2)
				to--;
			while(to < n - 1 && mid > tx[to + 1] + tw[to + 1] / 2)
				to++;
			if(to != drag) {
				struct doc *d = order[drag];

				if(to < drag)
					memmove(order + to + 1, order + to, (size_t)(drag - to) * sizeof order[0]);
				else
					memmove(order + drag, order + drag + 1, (size_t)(to - drag) * sizeof order[0]);
				order[to] = d;
				drag = to;
				layout();
				act = active();
			}
			ui_key = 0;
			ui_again = 1;
		} else if(ms->kind == M_RELEASE && drag >= 0) {
			drag = -1;
			ui_key = 0;
		}
	} else if(ui_key == K_MOUSE && ms->kind == M_MOVE && hover >= 0) {
		hover = -1;	/* off the row */
		ui_again = 1;
	}
	/* Shift+F10 in the text (or its changes): the menu of the active tab, under it */
	if(ui_key == (K_SHIFT | K_F10) && act >= 0 && (ui_focus == ID_EDITOR || ui_focus == ID_DIFF) &&
	    st.menu < 0 && !modal_open()) {
		x = tx[act] - scroll;
		menu_at(act, rowx1 + (x < 0 ? 0 : x), y + 1);
		ui_key = 0;
	}
	/* the active one in sight when it changed (not when the wheel moved the row) */
	{
		static struct doc *shown;

		if(act >= 0 && order[act] != shown) {
			shown = order[act];
			if(tx[act] < scroll)
				scroll = tx[act];
			if(tx[act] + tw[act] > scroll + w)
				scroll = tx[act] + tw[act] - w;
		}
	}
	if(scroll > total - w)
		scroll = total - w;
	if(scroll < 0)
		scroll = 0;

	scr_fill(x1, y, x2, y, ' ', S_PANEL);
	tipy = -1;
	for(i = 0; i < n; i++) {
		struct doc *d = order[i];
		int on = i == act;

		x = x1 + tx[i] - scroll;
		if(x > x2 || x + tw[i] < x1)
			continue;
		a = on ? S_TEXT : i == hover ? S_PANEL | F_HOVER : S_PANEL;
		scr_fill(x < x1 ? x1 : x, y, x + tw[i] - 1 > x2 ? x2 : x + tw[i] - 1, y, ' ', a);
		x = scr_text(x + 1, y, d->name, on ? a : a | F_GREY, x2 + 1);
		detail(d, more, sizeof more);
		if(more[0])
			x = scr_text(x + 1, y, more, a | F_GREY, x2 + 1);
		if(x + 1 <= x2) {
			if(buf_dirty(DBUF(d)) && !(i == hover && on))
				scr_text(x + 1, y, "\xe2\x97\x8f", a, x2 + 1);	/* ● */
			else if(on || i == hover)
				scr_text(x + 1, y, "\xc3\x97", a, x2 + 1);	/* × */
		}
		x = x1 + tx[i] - scroll + tw[i];
		if(x >= x1 && x <= x2)
			scr_put(x, y, G_V, S_PANEL | F_GREY);	/* between them */
		if(i == hover && d->path && drag < 0) {
			tipx = x1 + tx[i] - scroll;
			tipy = y + 1;
		}
	}
}

/* the path of the tab under the mouse, under it, over the text: drawn
 * after the text (x0: where the part of the text starts on the screen) */
void
draw_tabs_tip(int x0)
{
	const char *home = getenv("HOME"), *p;
	char tip[PATH_MAX_ + 2];
	int x, w;
	size_t k;

	if(tipy < 0 || hover < 0 || hover >= n || order[hover]->path == 0 || st.menu >= 0 || tabs_menu_open()) {
		if(showny >= 0)		/* gone: the text under it drawn again */
			rows_stale = 1;
		showny = -1;
		return;
	}
	p = order[hover]->path;
	k = home ? strlen(home) : 0;
	while(k > 1 && issep(home[k - 1]))
		k--;
	if(k > 1 && fs_within(p, home)) {
		tip[0] = '~';
		strncpy(tip + 1, p + k, sizeof tip - 2);
		tip[sizeof tip - 1] = 0;
	} else {
		strncpy(tip, p, sizeof tip - 1);
		tip[sizeof tip - 1] = 0;
	}
	w = utf8_width(tip) + 2;
	x = x0 + tipx;
	if(x + w > scr_cols)
		x = scr_cols - w;
	if(x < 0)
		x = 0;
	if(showny >= 0 && (shownx != x || showny != tipy))
		rows_stale = 1;	/* moved: the text it was over drawn again */
	scr_fill(x, tipy, x + w - 1, tipy, ' ', S_FLOAT);
	scr_text(x + 1, tipy, tip, S_FLOAT, scr_cols);
	shownx = x;
	showny = tipy;
}

/* a move of the mouse that matters to the row: onto it, along it, off it */
int
tabs_mouse_matters(int x, int y)
{
	return docs && ((y == rowy && x >= rowx1 && x <= rowx2) || hover >= 0);
}

/* --- the menu of a tab --------------------------------------------------- */

enum {
	TM_CLOSE, TM_OTHERS, TM_RIGHT, TM_SAVED, TM_ALL, TM_S0,
	TM_COPYPATH, TM_COPYREL, TM_COPYNAME, TM_S1,
	TM_REVEAL, TM_FOLDER, TM_COUNT
};
static const struct popitem tm_items[TM_COUNT] = {
	{ N_("Close"), "Ctrl+W" },
	{ N_("Close Others"), "" },
	{ N_("Close to the Right"), "" },
	{ N_("Close Saved"), "" },
	{ N_("Close All"), "" },
	{ "-", "" },
	{ N_("Copy Path"), "" },
	{ N_("Copy Relative Path"), "" },
	{ N_("Copy File Name"), "" },
	{ "-", "" },
	{ N_("Reveal in Explorer"), "" },
	{ N_("Open Containing Folder"), "" },
};
static struct doc *menu_doc;	/* the tab it was opened on */

static struct doc *closing[MAXT];	/* still to close, one after another */
static int nclosing;
static struct doc *asked;	/* the one File > Close is asking about */
static struct doc *kept;	/* shown again once they are closed */

/* the project's folder ("" none), for what is said relative to it */
static void
root_of(char *root)
{
	project_root(root, PATH_MAX_);
}

static int
tm_usable(int i)
{
	char root[PATH_MAX_ + 2];
	int k, t = -1, saved = 0;

	for(k = 0; k < n; k++) {
		saved += !buf_dirty(DBUF(order[k]));
		if(order[k] == menu_doc)
			t = k;
	}
	switch(i) {
	case TM_OTHERS:
		return n > 1;
	case TM_RIGHT:
		return t >= 0 && t < n - 1;
	case TM_SAVED:
		return saved > 0;
	case TM_COPYPATH:
	case TM_FOLDER:
		return menu_doc && menu_doc->path;
	case TM_COPYREL:
	case TM_REVEAL:
		root_of(root);
		return menu_doc && menu_doc->path && root[0] && fs_within(menu_doc->path, root);
	}
	return 1;
}

static struct popmenu tm = { tm_items, TM_COUNT, tm_usable, 0, 0, 0, 0, 0, 0, 0 };

/* the menu of tab i, its corner at x, y */
static void
menu_at(int i, int x, int y)
{
	menu_doc = order[i];
	popmenu_open(&tm, x, y);
}

int
tabs_menu_open(void)
{
	if(tm.open && (menu_doc == 0 || !is_open(menu_doc)))
		tm.open = 0;
	return tm.open;
}

/* the tabs from..to (in their order) closed but keep; saved: only those
 * without changes */
static void
close_tabs(int from, int to, struct doc *keep, int saved)
{
	int i;

	nclosing = 0;
	for(i = from; i <= to && i < n; i++)
		if(order[i] != keep && !(saved && buf_dirty(DBUF(order[i]))))
			closing[nclosing++] = order[i];
	kept = keep ? keep : D;	/* what was shown stays, when it is not closed */
	asked = 0;
	tabs_close_next();
}

void
tabs_close_next(void)
{
	if(st.wants_close)
		return;		/* asked: answered first */
	if(asked) {
		if(is_open(asked))	/* Cancel: nothing more */
			nclosing = 0, kept = 0;
		asked = 0;
	}
	while(nclosing > 0) {
		struct doc *d = closing[0];

		memmove(closing, closing + 1, (size_t)--nclosing * sizeof closing[0]);
		if(!is_open(d))
			continue;
		if(d != D)
			doc_activate(d);
		asked = d;
		st.wants_close = 1;	/* File > Close: asked when it has changes */
		rows_stale = 1;
		bar_stale = 1;
		ui_again = 1;
		return;
	}
	if(kept && is_open(kept) && kept != D) {
		doc_activate(kept);
		rows_stale = 1;
		bar_stale = 1;
		ui_again = 1;
	}
	kept = 0;
}

/* a path to the clipboard, the editor's and the system's; relative: from
 * the project's folder when it is in it */
static void
copy_text(const char *path, int relative)
{
	char root[PATH_MAX_ + 2];
	const char *s = path;

	root_of(root);
	if(relative && root[0] && fs_within(path, root)) {
		s = path + strlen(root);
		while(issep(*s))
			s++;
		if(*s == 0)
			s = ".";
	}
	clip_set(s, (pos_t)strlen(s), 0);
}

static void
tm_do(int a)
{
	struct doc *d = menu_doc;
	char dir[PATH_MAX_ + 2];
	int i;

	for(i = 0; i < n && order[i] != d; i++)
		;
	if(d == 0 || i == n)
		return;
	ui_again = 1;
	switch(a) {
	case TM_CLOSE: close_tabs(i, i, 0, 0); break;
	case TM_OTHERS: close_tabs(0, n - 1, d, 0); break;
	case TM_RIGHT: close_tabs(i + 1, n - 1, d, 0); break;
	case TM_SAVED: close_tabs(0, n - 1, 0, 1); break;
	case TM_ALL: close_tabs(0, n - 1, 0, 0); break;
	case TM_COPYPATH: if(d->path) copy_text(d->path, 0); break;
	case TM_COPYREL: if(d->path) copy_text(d->path, 1); break;
	case TM_COPYNAME: clip_set(d->path ? path_last(d->path) : d->name, (pos_t)strlen(d->path ? path_last(d->path) : d->name), 0); break;
	case TM_REVEAL:
	case TM_FOLDER:
		if(d->path == 0)
			break;
		if(d != D) {
			doc_activate(d);
			rows_stale = 1;
			bar_stale = 1;
		}
		/* the folder it is in: the project's (in a terminal, the
		   folder opened is the one worked in), shown in the Explorer */
		if(a == TM_FOLDER) {
			fs_parent(d->path, dir);
			if(!project_set(dir))	/* an error is said */
				break;
		}
		if(!settings_explorer())
			explorer_toggle();
		explorer_reveal();
		break;
	}
}

/* drawn over the text, after it; the keys and the mouse its own (the
 * pass gave them to it) */
void
draw_tabs_menu(void)
{
	int a;

	if(!tabs_menu_open())
		return;
	if((a = popmenu_input(&tm)) >= 0)
		tm_do(a);
	popmenu_draw(&tm);
}
