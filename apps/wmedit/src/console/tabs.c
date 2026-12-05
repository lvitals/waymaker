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
 * (the home as ~). */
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

	if(tipy < 0 || hover < 0 || hover >= n || order[hover]->path == 0 || st.menu >= 0) {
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
