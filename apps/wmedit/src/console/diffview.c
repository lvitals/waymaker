/* Open Changes (the Explorer's menu, Ctrl+D in it): a file's changes,
 * what git's index keeps of it at the left, the file as it is now at the
 * right (the document's text, when it is open with changes not saved),
 * side by side in place of the text, a line of one beside the same line
 * of the other, as the window shows them.  The lines removed on red at the
 * left, those added on green at the right, the part of a line that
 * changed darker; a gap where a side has no line.  In the last column the
 * changes of the whole file, in small: removed at the left of a cell,
 * added at its right, both a whole cell; a click there goes to them.  No
 * git run: the index and its objects read by the text layer (vcs.c,
 * objects.c), the lines compared by diff.c.
 *
 * It follows the file as it changes: the file and git's index looked at
 * when the editor looks at its files, the comparison made again, where
 * it was, when one of them was written (git add, a commit).
 *
 *   Up, Down, PgUp, PgDn, Home, End   move     Left, Right   sideways
 *   F7, Alt+Down   the next change       Shift+F7, Alt+Up   the one before
 *   Ctrl+Left, Ctrl+Right   the line between the sides moved
 *   Enter (a double click)  the text at that line     Esc  closed
 *
 * The line between the sides is dragged by the mouse too; where it is
 * kept while the editor runs.  The × at the right of the heading closes
 * it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "../lang/lang.h"

#define WHEEL		3
#define SIDE_MIN	8	/* the columns of text a side keeps at least */

static struct {
	char shown, first;	/* first: the first change to be shown */
	struct doc *doc;	/* the one compared (open), 0 the file alone */
	struct doc *active;	/* the active document when shown: another, closed */
	char path[PATH_MAX_ + 2];
	char index[PATH_MAX_ + 2];	/* git's index */
	pos_t fstamp, istamp;	/* the file and the index, as compared */
	char *a, *b;		/* the texts: kept by the index, now */
	size_t an, bn;
	struct diff d;
	int *alex, *blex;	/* the state of the lexer at each line's start */
	int lang;
	int top, cur, rows;	/* the first row shown, the row chosen, the rows shown */
	long left;		/* the first column shown */
	int adds, dels;
	int split;		/* the columns of the left side; -1: a half */
	char dragsplit, dragruler;
} V = { .split = -1 };

/* --- the texts ----------------------------------------------------------- */

static void
forget(void)
{
	diff_free(&V.d);
	free(V.a);
	free(V.b);
	free(V.alex);
	free(V.blex);
	V.a = V.b = 0;
	V.alex = V.blex = 0;
	V.an = V.bn = 0;
}

/* the state of the lexer at the start of each line of a side */
static int *
lex_states(const struct diff_text *t)
{
	int *s = malloc(((size_t)t->nlines + 1) * sizeof *s), i, k = 0;

	if(s == 0)
		return 0;
	for(i = 0; i < t->nlines; i++) {
		s[i] = k;
		if(syn_has(V.lang))
			k = syn_line(V.lang, t->s + t->start[i], (int)t->len[i], k, 0);
	}
	s[t->nlines] = k;
	return s;
}

/* the text of document d (all of it), malloc'ed */
static char *
doc_text(struct doc *d, size_t *n)
{
	struct buf *keep = B;
	char *p;

	B = DBUF(d);
	*n = (size_t)buf_len();
	if((p = malloc(*n + 1)) != 0)
		buf_copy(0, (pos_t)*n, p);
	B = keep;
	return p;
}

static char *
file_text(const char *path, size_t *n)
{
	int h = file_open(path, 0), k;
	pos_t size;
	char *p;
	size_t got = 0;

	if(h < 0)
		return 0;
	size = file_size(h);
	if(size == POS_NONE || (p = malloc((size_t)size + 1)) == 0) {
		file_close(h);
		return 0;
	}
	while(got < (size_t)size && (k = file_read(h, p + got, (size_t)size - got > (1 << 20) ? 1 << 20 :
	    (int)((size_t)size - got))) > 0)
		got += (size_t)k;
	file_close(h);
	*n = got;
	return p;
}

static int
binary(const char *s, size_t n)
{
	return memchr(s, 0, n < 8000 ? n : 8000) != 0;
}

/* the texts read and compared: 0 if they could not be (said) */
static int
load(void)
{
	char top[PATH_MAX_ + 2];
	const char *index;
	int i;

	forget();
	if(!vcs_top(V.path, top) || !vcs_open(top)) {
		error(_("Not in a git repository: "), V.path);
		return 0;
	}
	index = vcs_index_path();
	strncpy(V.index, index, sizeof V.index - 1);
	V.index[sizeof V.index - 1] = 0;
	V.istamp = V.index[0] ? file_stamp(V.index) : 0;
	V.fstamp = file_stamp(V.path);
	V.a = (char *)vcs_blob(V.path + strlen(top), &V.an);
	if(V.a == 0 && vcs_status(V.path + strlen(top), 0) != VCS_UNTRACKED) {
		error(_("The version git keeps could not be read: "), V.path);
		return 0;
	}
	if(V.a == 0)		/* new: all of it added */
		V.a = calloc(1, 1);
	/* the document's text when it has changes not saved, else the file's */
	V.b = V.doc && buf_dirty(DBUF(V.doc)) ? doc_text(V.doc, &V.bn) : file_text(V.path, &V.bn);
	if(V.a == 0 || V.b == 0) {
		error(_("The file could not be read: "), V.path);
		forget();
		return 0;
	}
	if(binary(V.a, V.an) || binary(V.b, V.bn)) {
		error(_("A binary file: its changes are not shown: "), V.path);
		forget();
		return 0;
	}
	if(!diff_make(&V.d, V.a, V.an, V.b, V.bn)) {
		error(_("Out of memory"), 0);
		forget();
		return 0;
	}
	V.lang = lang_detect(V.path);
	V.alex = lex_states(&V.d.a);
	V.blex = lex_states(&V.d.b);
	V.adds = V.dels = 0;
	for(i = 0; i < V.d.nrows; i++)
		if(V.d.row[i].changed) {
			V.adds += V.d.row[i].b >= 0;
			V.dels += V.d.row[i].a >= 0;
		}
	return 1;
}

/* --- shown, hidden ------------------------------------------------------- */

int
diffview_show(const char *path)
{
	struct doc *d;

	if(strlen(path) >= sizeof V.path)
		return 0;
	strcpy(V.path, path);
	V.doc = 0;
	for(d = docs; d; d = d->next)	/* open: its text, as it is now */
		if(d->path && strcmp(d->path, path) == 0) {
			V.doc = d;
			break;
		}
	if(V.doc && V.doc != docs)
		doc_activate(V.doc);
	if(!load()) {
		ui_again = 1;
		return 0;
	}
	V.top = V.cur = 0;
	V.left = 0;
	V.first = 1;
	V.shown = 1;
	V.active = docs;
	rows_stale = 1;
	bar_stale = 1;
	ui_steal(ID_DIFF);
	ui_again = 1;
	return 1;
}

void
diffview_hide(void)
{
	if(!V.shown)
		return;
	V.shown = 0;
	V.dragsplit = V.dragruler = 0;
	forget();
	rows_stale = 1;
	bar_stale = 1;
	if(ui_focus == ID_DIFF)
		ui_steal(docs ? ID_EDITOR : ID_NONE);
	ui_again = 1;
}

int
diffview_shown(void)
{
	return V.shown;
}

/* the file or git's index written: compared again, the view where it was */
void
diffview_follow(void)
{
	int top = V.top, cur = V.cur;
	long left = V.left;

	if(!V.shown || (file_stamp(V.path) == V.fstamp && (V.index[0] ? file_stamp(V.index) : 0) == V.istamp))
		return;
	if(!load()) {		/* gone, or not to be read: said */
		diffview_hide();
		return;
	}
	V.left = left;
	V.top = top;
	V.cur = cur < V.d.nrows ? cur : V.d.nrows - 1;
	if(V.cur < 0)
		V.cur = 0;
	ui_again = 1;
}

/* --- moved --------------------------------------------------------------- */

static void
view_to(int top)
{
	int most = V.d.nrows - V.rows;

	if(top > most)
		top = most;
	if(top < 0)
		top = 0;
	V.top = top;
}

/* row r chosen, shown */
static void
choose(int r)
{
	if(r >= V.d.nrows)
		r = V.d.nrows - 1;
	if(r < 0)
		r = 0;
	V.cur = r;
	if(r < V.top)
		view_to(r);
	else if(V.rows > 0 && r >= V.top + V.rows)
		view_to(r - V.rows + 1);
}

/* the next change after the row chosen (dir 1), or the one before (-1):
 * shown with some lines before it */
static void
next_change(int dir)
{
	int r = V.cur, n = V.d.nrows;

	if(n == 0)
		return;
	if(dir > 0) {
		while(r < n && V.d.row[r].changed)	/* past this one */
			r++;
		while(r < n && !V.d.row[r].changed)
			r++;
		if(r >= n)	/* none after: the first */
			for(r = 0; r < n && !V.d.row[r].changed; r++)
				;
	} else {
		while(r > 0 && V.d.row[r].changed)
			r--;
		while(r > 0 && !V.d.row[r].changed)
			r--;
		if(r <= 0 && !V.d.row[0].changed)	/* none before: the last */
			for(r = n - 1; r > 0 && !V.d.row[r].changed; r--)
				;
		while(r > 0 && V.d.row[r - 1].changed)	/* its start */
			r--;
	}
	if(r >= n || !V.d.row[r].changed)
		return;
	V.cur = r;
	view_to(r - V.rows / 3);
}

/* the text, at the line of row r (the nearest one of the file as it is) */
static void
open_at(int r)
{
	int line = 0, k;

	if(V.doc == 0 && !doc_open(V.path))	/* an error is said */
		return;
	for(k = r; k >= 0 && k < V.d.nrows; k--)
		if(V.d.row[k].b >= 0) {
			line = V.d.row[k].b;
			break;
		}
	diffview_hide();
	if(docs) {
		cmd_goto((pos_t)line, 0);
		cursor_visible();
		ui_steal(ID_EDITOR);
	}
}

/* --- drawn --------------------------------------------------------------- */

static int
digits(int n)
{
	int k = 1;

	while(n >= 10)
		n /= 10, k++;
	return k;
}

/* the columns of the left side, of w (the ruler not counted); the line
 * between them after it */
static int
left_width(int w, int g)
{
	int least = g + SIDE_MIN, l = V.split >= 0 ? V.split : (w - 1) / 2;

	if(w - 1 < 2 * least)
		return (w - 1) / 2;
	if(l > w - 1 - least)
		l = w - 1 - least;
	if(l < least)
		l = least;
	return l;
}

/* the bytes of line i of t that differ from line j of u: [*s, *e) */
static void
changed_part(const struct diff_text *t, int i, const struct diff_text *u, int j, size_t *s, size_t *e)
{
	const char *p = t->s + t->start[i], *q = u->s + u->start[j];
	size_t n = t->len[i], m = u->len[j], pre = 0, suf = 0;

	while(pre < n && pre < m && p[pre] == q[pre])
		pre++;
	while(suf < n - pre && suf < m - pre && p[n - 1 - suf] == q[m - 1 - suf])
		suf++;
	while(pre > 0 && ((unsigned char)p[pre] & 0xC0) == 0x80)	/* at the start of a character */
		pre--;
	*s = pre;
	*e = n - suf;
}

/* row r of a side (0 the left, 1 the right) from x0, w columns, at y;
 * nd: the digits of its numbers */
static void
draw_side(int side, int r, int x0, int w, int y, int nd)
{
	static unsigned char *cls;
	static size_t cap;
	const struct diff_row *row = &V.d.row[r];
	const struct diff_text *t = side ? &V.d.b : &V.d.a, *u = side ? &V.d.a : &V.d.b;
	int i = side ? row->b : row->a, j = side ? row->a : row->b, *lex = side ? V.blex : V.alex;
	int ch = row->changed ? (side ? F_ADD : F_DEL) : 0, cur = r == V.cur && !ch, x, lim = x0 + w;
	int tab = B && B->tabsize > 0 ? B->tabsize : 4, len, cw, a, k0;
	size_t k, n, ps = 0, pe = 0;
	const char *s;
	char num[24];
	long col;
	rune c;

	if(i < 0) {		/* a gap: this side has no line there */
		scr_fill(x0, y, lim - 1, y, ' ', S_TRACK);
		return;
	}
	scr_fill(x0, y, lim - 1, y, ' ', (cur ? S_CURLINE : S_TEXT) | ch);
	snprintf(num, sizeof num, "%d", i + 1);
	scr_text(x0 + nd - (int)strlen(num), y, num, (r == V.cur ? S_CURNUM : S_MARGIN) | ch, lim);
	if(row->changed)
		scr_put(x0 + nd, y, side ? '+' : '-', S_MARGIN | ch);
	s = t->s + t->start[i];
	n = t->len[i];
	if(n > cap) {
		unsigned char *p = realloc(cls, n + 64);

		if(p == 0)
			return;
		cls = p;
		cap = n + 64;
	}
	if(syn_has(V.lang) && lex)
		syn_line(V.lang, s, (int)n, lex[i], cls);
	else
		memset(cls, HL_TEXT, n);
	if(row->changed && j >= 0)
		changed_part(t, i, u, j, &ps, &pe);
	else if(row->changed)
		pe = n;		/* all of it, the other side has none */
	x0 += nd + 2;
	for(k = 0, col = 0; k < n; k += (size_t)len) {
		c = utf8_decode(s + k, (int)(n - k), &len);
		k0 = (int)k;
		a = hl_style(cls[k0] < HL_COUNT ? cls[k0] : HL_TEXT, cur) | ch |
		    (ch && k >= ps && k < pe ? F_PART : 0);
		if(c == '\t') {
			long to = col + tab - col % tab;

			for(; col < to; col++)
				if(col >= V.left && (x = x0 + (int)(col - V.left)) < lim)
					scr_put(x, y, ' ', a);
			continue;
		}
		cw = c < ' ' || c == 127 ? 1 : cwidth(c);
		if(cw == 0)
			continue;	/* a mark on the one before it */
		if(col >= V.left) {
			x = x0 + (int)(col - V.left);
			if(x + cw > lim)
				break;
			if(c < ' ' || c == 127)
				scr_put(x, y, G_CONTROL, a);
			else
				scr_ntext(x, y, s + k, len, a, lim);
		}
		col += cw;
	}
}

/* the changes of the whole file, in small, in column x from y, h rows;
 * the rows shown on a shade */
static void
draw_ruler(int x, int y, int h)
{
	int k, r, n = V.d.nrows, from, to, del, add, a;

	for(k = 0; k < h; k++) {
		from = n ? (int)((long)k * n / h) : 0;
		to = n ? (int)((long)(k + 1) * n / h) : 0;
		if(to <= from)
			to = from + 1;
		del = add = 0;
		for(r = from; r < to && r < n; r++)
			if(V.d.row[r].changed) {
				del |= V.d.row[r].a >= 0;
				add |= V.d.row[r].b >= 0;
			}
		a = n > V.rows && from < V.top + V.rows && to > V.top ? S_TRACK : S_TEXT;
		if(from >= n)
			scr_put(x, y + k, ' ', S_TEXT);
		else if(del && add)
			scr_put(x, y + k, 0x2588, a | F_MODIFIED);	/* █ */
		else if(del)
			scr_put(x, y + k, 0x258C, a | F_DEL | F_MARK);	/* ▌ */
		else if(add)
			scr_put(x, y + k, 0x2590, a | F_ADD | F_MARK);	/* ▐ */
		else
			scr_put(x, y + k, ' ', a);
	}
}

/* the heading: the file and what is beside it, the lines removed and
 * added, the × that closes it */
static void
draw_head(int y, int l, int w)
{
	char s[PATH_MAX_ + 64];
	const char *name = path_last(V.path);
	int x;

	scr_fill(0, y, w - 1, y, ' ', S_PANEL);
	snprintf(s, sizeof s, "\xe2\x88\x92%d", V.dels);	/* −N */
	x = l - 1 - utf8_width(s);
	scr_text(x, y, s, S_PANEL | F_DEL | F_MARK, l);
	snprintf(s, sizeof s, "%s (%s)", name, _("Index"));
	ui_trunc(1, y, s, S_PANEL, x - 1);
	scr_put(l, y, G_V, S_PANEL | F_GREY);
	snprintf(s, sizeof s, "+%d", V.adds);
	x = w - 4 - utf8_width(s);
	scr_text(x, y, s, S_PANEL | F_ADD | F_MARK, w - 3);
	snprintf(s, sizeof s, "%s (%s)", name, _("Working Tree"));
	ui_trunc(l + 2, y, s, S_PANEL, x - 1);
	scr_text(w - 2, y, "\xc3\x97", S_PANEL, w);	/* × */
}

/* the keys, while it has the focus */
static void
diff_key(void)
{
	kcode k = ui_key;

	if(ui_focus != ID_DIFF || k == 0 || k == K_MOUSE || k == K_NONE)
		return;
	if(k == K_F7 || k == (K_ALT | K_DOWN))
		next_change(1);
	else if(k == (K_SHIFT | K_F7) || k == (K_ALT | K_UP))
		next_change(-1);
	else if(k == K_UP || k == K_DOWN)
		choose(V.cur + (k == K_UP ? -1 : 1));
	else if(k == K_PGUP || k == K_PGDN)
		choose(V.cur + (k == K_PGUP ? -V.rows : V.rows));
	else if(k == K_HOME || k == (K_CTRL | K_HOME))
		choose(0);
	else if(k == K_END || k == (K_CTRL | K_END))
		choose(V.d.nrows - 1);
	else if(k == K_LEFT)
		V.left = V.left > 4 ? V.left - 4 : 0;
	else if(k == K_RIGHT)
		V.left += 4;
	else if(k == (K_CTRL | K_LEFT) || k == (K_CTRL | K_RIGHT))
		V.split = (V.split >= 0 ? V.split : (scr_cols - 2) / 2) + (k == (K_CTRL | K_LEFT) ? -2 : 2);
	else if(k == 13)
		open_at(V.cur);
	else if(k == 27)
		diffview_hide();
	else
		return;		/* not its own: a shortcut of the editor's */
	ui_key = 0;
	ui_again = 1;
}

/* the mouse: the wheel, a click on a row (twice: the text there), the ×,
 * the line between the sides and the ruler dragged */
static void
diff_mouse(int y, int h, int l, int w)
{
	struct mouse *ms = &term_mouse;
	int in, r;

	if(ui_key != K_MOUSE || !ui_mouse_ok() || st.menu >= 0)
		return;
	in = ms->x >= 0 && ms->x < w && ms->y >= y && ms->y < y + h;
	if(ms->kind == M_RELEASE && (V.dragsplit || V.dragruler)) {
		V.dragsplit = V.dragruler = 0;
		ui_key = 0;
	} else if(ms->kind == M_DRAG && V.dragsplit) {
		V.split = ms->x;
		ui_key = 0;
	} else if(ms->kind == M_DRAG && V.dragruler) {
		if(h > 1)
			view_to((int)((long)(ms->y - y - 1) * V.d.nrows / (h - 1)) - V.rows / 2);
		ui_key = 0;
	} else if(in && (ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN)) {
		if(ms->mods & K_SHIFT)
			V.left = ms->kind == M_WHEELUP ? (V.left > 4 ? V.left - 4 : 0) : V.left + 4;
		else
			view_to(V.top + (ms->kind == M_WHEELUP ? -WHEEL : WHEEL));
		ui_key = 0;
	} else if(in && (ms->kind == M_WHEELLEFT || ms->kind == M_WHEELRIGHT)) {
		V.left = ms->kind == M_WHEELLEFT ? (V.left > 4 ? V.left - 4 : 0) : V.left + 4;
		ui_key = 0;
	} else if(in && ms->kind == M_PRESS) {
		ui_steal(ID_DIFF);
		ui_key = 0;
		ui_again = 1;
		if(ms->button != MB_LEFT)
			return;
		if(ms->y == y) {
			if(ms->x >= w - 2)
				diffview_hide();	/* the × */
			return;
		}
		if(ms->x == l) {
			V.dragsplit = 1;
			return;
		}
		if(ms->x == w - 1) {
			V.dragruler = 1;
			if(h > 1)
				view_to((int)((long)(ms->y - y - 1) * V.d.nrows / (h - 1)) - V.rows / 2);
			return;
		}
		r = V.top + ms->y - y - 1;
		if(r >= V.d.nrows)
			return;
		if(r == V.cur && ms->clicks >= 2)
			open_at(r);
		else
			choose(r);
	}
	if(ui_key == 0)
		ui_again = 1;
}

void
draw_diff(int y, int h)
{
	int w = scr_cols, tw = w - 1, nd, g, l, k, r;

	if(docs != V.active) {	/* another document shown, or this one closed */
		diffview_hide();
		return;
	}
	ui_focusable(ID_DIFF, W_EDIT, -1, -1, -1);
	if(h < 2 || tw < 8) {
		if(drawing)
			scr_fill(0, y, w - 1, y + h - 1, ' ', S_TEXT);
		return;
	}
	V.rows = h - 1;
	nd = digits(V.d.a.nlines > V.d.b.nlines ? V.d.a.nlines : V.d.b.nlines);
	g = nd + 2;		/* the number, the sign, a blank */
	l = left_width(tw, g);
	if(V.first) {		/* the first change in sight */
		V.first = 0;
		next_change(1);
		if(V.d.nrows > 0 && !V.d.row[V.cur].changed)
			V.cur = 0;
	}
	diff_key();
	if(!V.shown)
		return;
	diff_mouse(y, h, l, w);
	if(!V.shown)
		return;
	l = left_width(tw, g);
	if(V.split >= 0)
		V.split = l;	/* kept where it can be */
	view_to(V.top);
	if(!drawing)
		return;
	draw_head(y, l, w);
	for(k = 0; k < V.rows; k++) {
		r = V.top + k;
		if(r >= V.d.nrows) {
			scr_fill(0, y + 1 + k, tw - 1, y + 1 + k, ' ', S_TEXT);
			scr_put(l, y + 1 + k, G_V, S_TEXT | F_GREY);
			continue;
		}
		draw_side(0, r, 0, l, y + 1 + k, nd);
		draw_side(1, r, l + 1, tw - l - 1, y + 1 + k, nd);
		scr_put(l, y + 1 + k, G_V, V.dragsplit ? S_SELECTION : S_TEXT | F_GREY);
	}
	if(V.d.nrows == 0)
		scr_text((w - utf8_width(_("No changes"))) / 2, y + 2, _("No changes"), S_COMMENT, w);
	draw_ruler(tw, y + 1, V.rows);
}
