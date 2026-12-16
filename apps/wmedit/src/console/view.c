/* The text area of the console: the margin with the line numbers, the
 * visual rows, the scrollbars, the selection; the keys and the mouse given
 * to the text layer as its commands.  Only the rows that changed are
 * drawn again. */
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "../core/mem.h"

static int margin;		/* the last layout: the columns of the margin */
static int viewx, viewy;	/* the corner of the text */
static char dragging;		/* the mouse selects as it moves */

/* --- the keys ------------------------------------------------------------ */

/* a character typed: no Ctrl, no Alt */
static int
typed(kcode k)
{
	kcode c = K_CODE(k);

	return !(k & (K_CTRL | K_ALT)) && c >= ' ' && c < K_FIRST && c != 127;
}

/* the key k as a command of the text (T_*): 0 if it is none */
static int
text_command(kcode k)
{
	unsigned long key;
	int mods;

	return key_split(k, &mods, &key) ? key_command(mods, key) : 0;
}

/* the key k as a command of the menus that is the text area's: A_NONE */
static int
text_action(kcode k)
{
	unsigned long key;
	int mods, a;

	if(!key_split(k, &mods, &key))
		return A_NONE;
	a = command_of_key(mods, key);
	return command_in_text(a) ? a : A_NONE;
}

/* the keys for the editor that keep the other cursors: copy, cut, paste
 * (each does them all), more cursors, the view */
static int
keeps_cursors(kcode k)
{
	return k == K_PASTE || k == K_MOUSE || k == K_NONE || command_keeps_cursors(text_action(k));
}

/* key k at the cursor: 0 if it is not for the editor */
static int
editor_do(kcode k)
{
	int t = text_command(k), a;
	const char *p;
	size_t n;

	if(t) {
		text_do(t);
		return 1;
	}
	if(typed(k)) {
		text_type(K_CODE(k));
		return 1;
	}
	if(k == K_PASTE) {
		p = term_paste(&n);
		text_paste_raw(p, n);
		cursor_visible();
		return 1;
	}
	if((a = text_action(k)) == A_NONE)
		return 0;	/* not for the editor */
	app_action(a);
	return 1;
}

void
editor_key(void)
{
	kcode k = ui_key;

	if(k == 0 || ui_focus != ID_EDITOR)
		return;
	ui_key = 0;	/* the last pass shows what it did: no other is asked */
	/* a key of no command of the text: one cursor again */
	if(D->nmc && !text_command(k) && !typed(k) && !keeps_cursors(k))
		mc_clear();
	if(!editor_do(k))
		ui_key = k;	/* not for the editor */
}

/* the top as the scrollbar asks at row of it (its middle there) */
static void
thumb_to(int row)
{
	pos_t pos, total, shown;

	bar_measure(&pos, &total, &shown);
	scroll_to((pos_t)ui_scrollbar_at(view_rows, (long)total, (long)shown, row));
}
static char sbdrag;	/* the thumb of the scrollbar is being dragged */
static char hsbdrag;	/* the one of the horizontal scrollbar */
static char hbar;	/* without Word Wrap: the horizontal scrollbar shown */
static long hbar_total = 1;	/* the columns it measures */
static long hb_left = -1, hb_total, hb_margin;	/* as drawn last */

/* what the horizontal bar measures: the widest row shown, or as far as
 * the view is scrolled */
static long
hbar_measure(void)
{
	long max = widest_row(view_rows), at = (long)D->left + view_cols;

	return max > at ? max : at;
}

/* a horizontal bar, in h rows: without Word Wrap, when a row is wider
 * than the window or the view is scrolled sideways */
static int
hbar_needed(int h)
{
	return !D->wrap && h > 3 && (D->left > 0 || widest_row(h) > (long)view_cols);
}

/* the first column shown, kept within what the bar measures */
static void
set_left(long left)
{
	long most = hbar_total - view_cols;

	if(left > most)
		left = most;
	D->left = left > 0 ? left : 0;
}

/* the mouse on the text: a click puts the cursor, a drag selects (and
 * scrolls past the edges), a double click takes a word and a triple one
 * the line, the middle button pastes, the right one opens the context
 * menu, the wheel scrolls */

static void
editor_mouse(void)
{
	struct mouse *ms = &term_mouse;
	pos_t rs = D->top, r, p;
	int y, n, my = ms->y;

	if(ui_key != K_MOUSE || !ui_mouse_ok() || ms->x < 0 || ms->x >= scr_cols ||
	   ms->kind == M_MOVE)
		return;
	if(ms->kind == M_RELEASE) {
		dragging = 0;
		sbdrag = hsbdrag = 0;
		return;
	}
	/* the horizontal scrollbar (the row under the text): an arrow
	   scrolls 4 columns, the track and a drag put the thumb there */
	if(hbar && ((ms->kind == M_PRESS && ms->button == MB_LEFT && my == viewy + view_rows &&
	    ms->x >= margin && ms->x < scr_cols - 1) || (ms->kind == M_DRAG && hsbdrag))) {
		n = ms->x - margin;
		y = scr_cols - 1 - margin;	/* its width */
		if(ms->kind == M_PRESS && n == 0)
			set_left((long)D->left - 4);
		else if(ms->kind == M_PRESS && n == y - 1)
			set_left((long)D->left + 4);
		else if(y >= 3) {
			hsbdrag = 1;
			set_left(ui_scrollbar_at(y, hbar_total, view_cols, n < 1 ? 1 : n > y - 2 ? y - 2 : n));
		}
		ui_key = 0;
		ui_again = 1;
		return;
	}
	/* the wheel sideways, or Shift and the wheel: the columns */
	if(!D->wrap && my >= viewy && my <= viewy + view_rows &&
	   (ms->kind == M_WHEELLEFT || ms->kind == M_WHEELRIGHT ||
	    ((ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN) && (ms->mods & K_SHIFT)))) {
		set_left((long)D->left + (ms->kind == M_WHEELLEFT || ms->kind == M_WHEELUP ? -6 : 6));
		ui_key = 0;
		ui_again = 1;
		return;
	}
	/* the scrollbar (the last column): an arrow scrolls a row; a click
	   on the track puts the thumb there, and a drag carries it (off the
	   bar too, until the button is let go) */
	if((ms->kind == M_PRESS && ms->button == MB_LEFT && ms->x >= scr_cols - 1 &&
	    my >= viewy && my < viewy + view_rows) || (ms->kind == M_DRAG && sbdrag)) {
		n = my - viewy;
		if(ms->kind == M_PRESS && (n == 0 || n == view_rows - 1) && view_rows >= 3)
			scroll_rows(n == 0 ? -1 : 1);
		else if(view_rows >= 3) {
			sbdrag = 1;
			thumb_to(n);
		}
		ui_key = 0;
		ui_again = 1;
		return;
	}
	if(ms->kind == M_DRAG && dragging && (my < viewy || my >= viewy + view_rows)) {
		/* past an edge: the text scrolls under the selection */
		scroll_rows(my < viewy ? -1 : 1);
		my = my < viewy ? viewy : viewy + view_rows - 1;
	} else if(my < viewy || my >= viewy + view_rows)
		return;
	if(ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN) {
		scroll_rows(ms->kind == M_WHEELUP ? -3 : 3);
		ui_key = 0;
		ui_again = 1;
		return;
	}
	if(ms->kind == M_DRAG && !dragging)
		return;
	for(y = viewy; y < my; y++) {
		r = row_next(rs);
		if(r == POS_NONE)
			break;
		rs = r;
	}
	if(y < my && ms->kind == M_PRESS)
		p = buf_len();
	else
		p = at_col(rs, ms->x - viewx + D->left);
	ui_steal(ID_EDITOR);
	if(ms->kind == M_PRESS && ms->button != MB_LEFT) {
		text_point(p);	/* outside the selection: the cursor there first */
		dragging = 0;
		if(ms->button == MB_MIDDLE)
			cmd_paste();
		else {
			st.mx = ms->x;
			st.my = ms->y;
			open_menu(CTX_MENU);
		}
	} else if(ms->kind == M_PRESS)
		dragging = (char)text_click(p, ms->clicks, (ms->mods & K_SHIFT) != 0, (ms->mods & K_ALT) != 0);
	else
		text_drag(p);
	ui_key = 0;
	ui_again = 1;
}

/* --- the drawing --------------------------------------------------------- */

char drawing = 1;	/* this pass shows the text: the last one */

/* What each row of the text area showed: a row the same, before the
 * first byte edited, is not drawn again (a key
 * usually changes one) */
#define SIGMAX		256
struct rowsig {
	pos_t rs, re, nx, line, s1, s2;
	char mv;	/* moved where the margin had no number: drawn */
	int hs;		/* the state of the syntax at its line */
	char cl;	/* drawn as the line of the cursor */
};
static struct rowsig sig[SIGMAX];
static int sig_y, sig_h, sig_left, sig_nd, sig_tab, sig_focus, sig_blank;
static pos_t sig_top, sig_s1, sig_s2, bar_pos, bar_total, bar_shown;
static char sig_mode = -1, sig_known, sig_dim, sig_curline, sig_hl;
static int sig_lang;
static pos_t sig_curls, sig_ma = POS_NONE, sig_mb = POS_NONE;
static int sig_ruler, sig_nmc;
static long sig_cur;
static const struct rowsig sig_none = {	/* matches no row: drawn */
	POS_NONE, POS_NONE, POS_NONE, POS_NONE - 1, POS_NONE, POS_NONE, 0, -2, 0
};

static char hl;			/* this pass highlights the syntax */
static char mcur;		/* the margin is on the line of the cursor */
static pos_t curls;		/* the start of the line of the cursor */

int
hl_style(int i_cls, int cl)
{
	if(i_cls <= HL_TEXT || i_cls >= HL_COUNT)
		return cl ? S_CURLINE : S_TEXT;
	return (cl ? S_CL_KEYWORD : S_KEYWORD) + i_cls - 1;
}

/* the number of line n (as nm counts) at the margin of row y */
static void
margin_num(int y, pos_t n, int nd)
{
	char t[24];
	int k;

	if(nd == 0)
		return;
	if(nm.mode == NUM_NONE) {
		scr_fill(0, y, nd - 1, y, ' ', mcur ? S_CURLINE : S_MARGIN);
		return;
	}
	k = line_number(n, t);
	if(k > nd)
		k = nd;
	scr_fill(0, y, nd - k - 1, y, ' ', mcur ? S_CURLINE : S_MARGIN);
	scr_ntext(nd - k, y, t, k, nm.dim ? S_DOTS : mcur ? S_CURNUM : S_MARGIN, nd);
}

static void
layout(int nd)
{
	margin = nd ? nd + 3 : 0;
	view_cols = scr_cols - margin - 1;
	if(view_cols < 2)
		view_cols = 2;
	viewx = margin;
}

void
draw_editor(int y, int h)
{
	pos_t rs, re, nx, i, s1, s2, line, len, a1, a2;
	int hs, blank0, gind;
	char cl;
	struct rowsig *g;
	char stale;
	int k, from, to;
	int row, x, w, nd, at, focus, sel, h0, mk;
	long col, rcol, gk;	/* columns: billions in a line of gigabytes */
	rune c;

	focus = ui_focus == ID_EDITOR;
	if(docs == 0) {
		scr_fill(0, y, scr_cols - 1, y + h - 1, ' ', S_TEXT);
		return;
	}
	ui_focusable(ID_EDITOR, W_EDIT, -1, -1, -1);
	h0 = h;
	view_rows = h > 0 ? h : 1;
	viewy = y;
	layout(margin_digits());
	/* without Word Wrap, and a row wider than the window (or the view
	   scrolled sideways): the last row is the horizontal scrollbar */
	hbar = hbar_needed(h0);
	if(hbar)
		view_rows = --h;
	editor_mouse();
	editor_key();
	len = buf_len();
	if(D->cur > len)
		D->cur = len;
	if(D->anchor != POS_NONE && D->anchor > len)
		D->anchor = POS_NONE;
	if(D->top > len)
		D->top = len;
	D->top = row_start(D->top);
	/* the margin as wide as the numbers shown: the top may have moved */
	if((nd = margin_digits()) != margin - 3 && (nd || margin)) {
		layout(nd);
		if(!D->wrap && (col = col_of(row_start(D->cur), D->cur)) >= D->left + view_cols)
			D->left = col - view_cols + 1;
	}
	/* the keys moved the view: the bar may come or go */
	if(hbar_needed(h0) != hbar) {
		hbar = !hbar;
		h = hbar ? h0 - 1 : h0;
		view_rows = h > 0 ? h : 1;
	}
	s1 = has_sel() ? sel_begin() : POS_NONE;
	s2 = has_sel() ? sel_end() : POS_NONE;
	if(!drawing)
		return;
	/* the syntax of the lines shown; the line of the cursor highlighted:
	   when the cursor leaves it, two rows change */
	hl = (char)hl_prepare(h);
	curls = buf_linestart(D->cur);
	if(D->guides && edit_low != POS_NONE)	/* the guides of blank lines */
		rows_stale = 1;
	if(D->matchbr)
		match_update();
	else
		match_forget();
	match_get(&a1, &a2);
	if(a1 != sig_ma || a2 != sig_mb) {	/* the match moved: drawn again */
		rows_stale = 1;
		sig_ma = a1;
		sig_mb = a2;
	}
	if((D->curline || sig_curline) && (curls != sig_curls || D->curline != sig_curline))
		rows_stale = 1;
	sig_curls = curls;
	sig_curline = D->curline;
	if((char)(hl && 1) != sig_hl || D->lang != sig_lang)
		rows_stale = 1;
	sig_hl = hl;
	sig_lang = D->lang;
	if(D->nmc || sig_nmc)	/* the other cursors: drawn again, all */
		rows_stale = 1;
	sig_nmc = D->nmc;
	rcol = settings_ruler();	/* the column marked: as the line of the cursor */
	if(rcol != sig_ruler)
		rows_stale = 1;
	sig_ruler = rcol;
	rcol = rcol > 0 ? rcol : -1;
	/* the numbers changed under the rows: relative ones when the cursor
	   leaves its line, ones counted from the top when the top moves */
	if(nd && (nm.mode != sig_mode || nm.known != sig_known || nm.dim != sig_dim ||
	   (nm.mode == NUM_REL && nm.cur != sig_cur) || (!nm.known && D->top != sig_top)))
		rows_stale = 1;
	sig_mode = nm.mode;
	sig_known = nm.known;
	sig_dim = nm.dim;
	sig_cur = nm.cur;
	if(rows_stale || y != sig_y || h != sig_h || D->left != sig_left || nd != sig_nd ||
	   B->tabsize != sig_tab || focus != sig_focus) {
		rows_stale = 1;
		sig_y = y;
		sig_h = h;
		sig_left = D->left;
		sig_nd = nd;
		sig_tab = B->tabsize;
		sig_focus = focus;
	}
	if(rows_stale)
		sig_blank = SIGMAX;
	stale = rows_stale;
	from = 0;
	to = h;
	/* only the cursor moved: the rows are as they were, the cursor is
	   looked for in them */
	if(!rows_stale && edit_low == POS_NONE && D->top == sig_top && s1 == sig_s1 &&
	   s2 == sig_s2) {
		goto found;
	}
	/* the text scrolled k rows: what is shown moves, the new rows are
	   drawn */
	if(!rows_stale && edit_low == POS_NONE && s1 == sig_s1 && s2 == sig_s2 &&
	   h <= SIGMAX && sig[0].rs != POS_NONE) {
		k = 0;
		for(row = 1; row < h && sig[row].rs != POS_NONE; row++)
			if(sig[row].rs == D->top) {
				k = row;	/* down */
				break;
			}
		if(k == 0 && D->top < sig[0].rs)
			for(row = 1, rs = D->top; row < h; row++) {
				if((rs = row_next(rs)) == POS_NONE)
					break;
				if(rs == sig[0].rs) {
					k = -row;	/* up */
					break;
				}
			}
		if(k) {
			from = k > 0 ? h - k : 0;	/* the rows to draw */
			to = k > 0 ? h : -k;
			scr_scroll(0, scr_cols - 2, y, y + h - 1, k);
			/* the scrollbar moved with the rows: redraw it so a moved
			   thumb cannot leave stale cells behind. */
			ui_scrollbar_again();
			if(k > 0)
				for(row = 0; row < h; row++)
					sig[row] = row + k < h ? sig[row + k] : sig_none;
			else
				for(row = h - 1; row >= 0; row--)
					sig[row] = row + k >= 0 ? sig[row + k] : sig_none;
			sig_blank = SIGMAX;
		}
	}
	/* a line went in or out: the text of the rows under it moves on the
	   screen as it is; the margin stays (row n shows line top + n) */
	if(!rows_stale && edit_low != POS_NONE && edit_lines && !D->wrap && D->top == sig_top &&
	   s1 == sig_s1 && s2 == sig_s2 && h <= SIGMAX) {
		for(k = 0; k < h && sig[k].rs != POS_NONE; k++)
			if(sig[k].rs <= edit_low && (sig[k].nx == POS_NONE || edit_low < sig[k].nx))
				break;
		if(k < h - 1 && sig[k].rs != POS_NONE) {
			scr_scroll(margin, scr_cols - 2, y + k + 1, y + h - 1, -edit_lines);
			ui_scrollbar_again();
			/* each row from the one edit_lines up (or down), its
			   number on with the lines; none: drawn.  A row without
			   text before (past its end) gets its number */
			for(row = edit_lines > 0 ? h - 1 : k + 1; row > k && row < h;
			    row += edit_lines > 0 ? -1 : 1) {
				g = sig + row - edit_lines;
				if(row - edit_lines <= k || row - edit_lines >= h || g->rs == POS_NONE)
					memcpy(sig + row, &sig_none, sizeof sig_none);
				else {
					i = sig[row].rs == POS_NONE;
					memcpy(sig + row, g, sizeof sig_none);
					sig[row].line += edit_lines;
					sig[row].mv = (char)i;
				}
			}
			sig_blank = SIGMAX;
		}
	}
	/* the rows that end before the edit: as they were, not looked at */
	if(!rows_stale && from == 0 && edit_low != POS_NONE && D->top == sig_top &&
	   s1 == sig_s1 && s2 == sig_s2)
		for(g = sig; from < h - 1 && from < SIGMAX - 1 && g->rs != POS_NONE &&
		    g->nx != POS_NONE && g->nx <= edit_low && !g->mv; g++)
			from++;
	sig_top = D->top;
	sig_s1 = s1;
	sig_s2 = s2;
	rs = D->top;
	line = nm.known ? nm.top : 0;	/* see numbering */
	if(from > 0) {	/* scrolled up: on from the last row that moved */
		g = sig + from - 1;
		rs = g->nx;
		line = g->line + (g->nx != POS_NONE && g->nx == g->re + 1);
	}
	/* the rows past the text that are blank on the screen: as the last
	   frame left them (one drawn blank in this one says nothing of the
	   rows under it: a scroll moved them) */
	blank0 = sig_blank;
	for(row = from, g = sig + from; row < to; row++, g++) {
		/* the row as it would be: shown already? */
		re = nx = POS_NONE;
		if(rs != POS_NONE && row < SIGMAX && !rows_stale && g->rs != POS_NONE &&
		   rs == g->rs && (edit_low == POS_NONE || (g->nx != POS_NONE && g->nx <= edit_low))) {
			re = g->re;	/* where it ends: as it was */
			nx = g->nx;
		} else if(rs != POS_NONE && row < SIGMAX && !rows_stale && g->rs != POS_NONE &&
		   edit_low != POS_NONE && rs >= edit_high && g->rs + edit_delta == rs) {
			re = g->re + edit_delta;	/* moved by the edit */
			nx = g->nx == POS_NONE ? POS_NONE : g->nx + edit_delta;
		} else if(rs != POS_NONE)
			re = row_end_shown(rs, &nx);	/* a long line: its end looked for when idle */
		else if(!rows_stale && row >= blank0 && blank0 < SIGMAX)
			break;	/* the rows past the text: as they were */
		else if(sig_blank > row)
			sig_blank = row;
		if(s1 < s2 && rs != POS_NONE && s1 <= re && s2 > rs) {
			a1 = s1 > rs ? s1 : rs;
			a2 = s2 < re + 1 ? s2 : re + 1;
		} else
			a1 = a2 = POS_NONE;
		hs = hl_state(rs);
		cl = rs != POS_NONE && D->curline && buf_linestart(rs) == curls;
		if(row < SIGMAX) {
			/* the same row: before the edit, or past it and moved */
			if(!rows_stale && g->line == line && g->s1 == a1 && g->s2 == a2 &&
			   g->hs == hs && g->cl == cl &&
			   ((g->rs == rs && g->re == re && (rs == POS_NONE || edit_low == POS_NONE ||
			     (nx != POS_NONE && nx <= edit_low))) ||
			    (edit_low != POS_NONE && rs != POS_NONE && rs >= edit_high &&
			     g->rs + edit_delta == rs && g->re + edit_delta == re))) {
				g->rs = rs;
				g->re = re;
				g->nx = nx;
				if(g->mv) {	/* moved: its number */
					g->mv = 0;
					mcur = cl;
					margin_num(y + row, line, nd);
				}
				if(focus && rs != POS_NONE && D->cur >= rs && (nx == POS_NONE || D->cur < nx)) {
					ui_cx = (int)(margin + col_of(rs, D->cur) - D->left);
					ui_cy = y + row;
					if(ui_cx >= margin + view_cols || ui_cx < margin)
						ui_cx = -1;
				}
				goto next;
			}
			g->rs = rs;
			g->re = re;
			g->nx = nx;
			g->line = line;
			g->s1 = a1;
			g->s2 = a2;
			g->mv = 0;
			g->hs = hs;
			g->cl = cl;
		}
		if(rs == POS_NONE) {	/* each cell once: a cell put twice is sent */
			if(nd) {
				scr_fill(0, y + row, nd, y + row, ' ', S_MARGIN);
				scr_put(nd + 1, y + row, G_V, S_MARGIN);
			}
			scr_fill(nd ? nd + 2 : 0, y + row, scr_cols - 2, y + row, ' ', S_TEXT);
			continue;
		}
		mcur = cl;
		if(nd) {
			if(rs == 0 || BCH(rs - 1) == '\n')
				margin_num(y + row, line, nd);
			else {
				scr_fill(0, y + row, nd - 2, y + row, ' ', cl ? S_CURLINE : S_MARGIN);
				scr_put(nd - 1, y + row, G_WRAPDOT, S_DOTS);
			}
			scr_put(nd, y + row, ' ', S_MARGIN);
			scr_put(nd + 1, y + row, G_V, S_MARGIN);
			scr_put(nd + 2, y + row, ' ', S_MARGIN);
		}
		/* the indent guides: at each level of the line's indentation
		   (its first row), on its blanks and past its end */
		gind = D->guides && (rs == 0 || BCH(rs - 1) == '\n') ? guide_cols(rs) : 0;
		col = 0;
		i = rs;
		if(!D->wrap && D->left > 0) {	/* from the first column shown */
			long lc;

			i = seek_col(rs, re, D->left, &lc);
			col = lc;
		}
		x = (int)(margin - D->left + col);
		if(hl)
			hl_line(buf_linestart(rs), hs, i);
		for(; i < re && x < margin + view_cols; i = buf_next(i)) {
			c = buf_char(i);
			w = charw(i, col);
			sel = i >= s1 && i < s2;
			mk = D->nmc ? mc_at(i) : 0;
			sel |= mk == 1;
			at = sel ? (focus ? S_SELECTION : S_SELBLUR) :
			    in_match(i) ? S_SELBLUR :	/* the block's start and end */
			    hl_style(hl_class(i),
			    cl || (col <= rcol && col + w > rcol));
			if(c == '\t' || x < margin) {
				/* a tab shown: its first cell, those after, its last */
				int tw = w;

				for(k = 0; w > 0; w--, x++, col++, k++)
					if(x >= margin && x < margin + view_cols)
						scr_put(x, y + row, c == '\t' && D->showtabs ?
						    (k == tw - 1 ? G_TABEND : k == 0 ? G_TABVIEW : G_TABLINE) :
						    c == '\t' && col < gind && col % B->tabsize == 0 ? G_GUIDE : ' ',
						    c == '\t' && !D->showtabs && col < gind && col % B->tabsize == 0 &&
						    !sel ? hl_style(HL_COMMENT, cl || col == rcol) :
						    !sel && col == rcol ? S_CURLINE : at);
				continue;
			}
			if(c == ' ' && col < gind && col % B->tabsize == 0 && x >= margin &&
			   x < margin + view_cols) {
				scr_put(x, y + row, G_GUIDE, sel ? at : hl_style(HL_COMMENT, cl || col == rcol));
				x++;
				col++;
				continue;
			}
			if(c < ' ' || c == 127)
				c = c == 127 ? 0x2421 : 0x2400 + c;
			if(mk == 2)
				at = (at & ~0x1F) | S_TEXT | F_REV;	/* another cursor */
			if(x + w <= margin + view_cols)
				scr_put(x, y + row, c, at);
			x += w;
			col += w;
		}
		if(x < margin)
			x = margin;
		/* another cursor at the end of the line */
		mk = D->nmc && (nx == POS_NONE || nx == re + 1) && mc_at(re) == 2 ? F_REV : 0;
		if(x < margin + view_cols) {
			/* (an empty line in a block: its guide, not its mark) */
			if(D->showeol && nx == re + 1 && !(re == rs && gind > 0 && col == 0))
				scr_put(x++, y + row, G_EOLVIEW, S_DOTS | mk);
			else if(D->showeof && nx == POS_NONE && re == len)
				scr_put(x++, y + row, G_EOFVIEW, S_DOTS | mk);
			else if(mk)
				scr_put(x++, y + row, ' ', S_TEXT | F_REV);
		}
		/* past the end of the text: the selection goes on to the edge
		   when it takes the newline */
		at = re < s2 && re >= s1 && nx != re ? (focus ? S_SELECTION : S_SELBLUR) :
		    cl ? S_CURLINE : S_TEXT;
		if(x < margin + view_cols)
			scr_fill(x, y + row, margin + view_cols - 1, y + row, ' ', at);
		/* the column marked, past the end of the line */
		gk = margin - D->left + rcol;
		if(rcol >= 0 && gk >= x && gk < margin + view_cols && at == S_TEXT)
			scr_put((int)gk, y + row, ' ', S_CURLINE);
		/* a blank line in a block: its guides past its end */
		for(gk = (x - margin + D->left + B->tabsize - 1) / B->tabsize * B->tabsize; gk < gind;
		    gk += B->tabsize)
			if(margin - D->left + gk >= x && margin - D->left + gk < margin + view_cols)
				scr_put((int)(margin - D->left + gk), y + row, G_GUIDE,
				    hl_style(HL_COMMENT, cl || gk == rcol));
		if(focus && D->cur >= rs && (nx == POS_NONE || D->cur < nx)) {
			ui_cx = (int)(margin + col_of(rs, D->cur) - D->left);
			ui_cy = y + row;
			if(ui_cx >= margin + view_cols || ui_cx < margin)
				ui_cx = -1;
		}
next:
		if(rs == POS_NONE)
			continue;
		if(nx != POS_NONE && nx == re + 1) {
			line++;
		}
		/* past the edit, with the same lines after it: the rows that
		   follow only moved, and are as they were on the screen */
		if(!hl && !rows_stale && edit_low != POS_NONE && nx != POS_NONE && nx >= edit_high &&
		   row + 1 < to &&
		   row + 1 < SIGMAX && g[1].rs != POS_NONE && g[1].rs + edit_delta == nx &&
		   g[1].line == line) {
			/* (moved down or up by the lines of the edit: their
			   numbers) */
			for(k = row + 1, g++; k < to && k < SIGMAX && g->rs != POS_NONE; k++, g++) {
				g->rs += edit_delta;
				g->re += edit_delta;
				if(g->nx != POS_NONE)
					g->nx += edit_delta;
				if(g->mv) {
					g->mv = 0;
					margin_num(y + k, g->line, nd);
				}
			}
			if(k >= to || k >= SIGMAX)
				break;
			/* the rows past them (the end of the text came up): on
			   with them as with the others */
			row = k - 1;
			g = sig + row;
			nx = g->nx;
			line = g->line + (nx != POS_NONE && nx == g->re + 1);
		}
		rs = nx;
	}
	rows_stale = 0;
	edit_low = POS_NONE;
found:	/* the cursor in a row not drawn: looked for */
	if(focus && ui_cy < 0)
		for(row = 0, g = sig; row < h && row < SIGMAX && g->rs != POS_NONE; row++, g++)
			if(D->cur >= g->rs && (g->nx == POS_NONE || D->cur < g->nx)) {
				ui_cx = (int)(margin + col_of(g->rs, D->cur) - D->left);
				ui_cy = y + row;
				if(ui_cx >= margin + view_cols || ui_cx < margin)
					ui_cx = -1;
				break;
			}
	if(focus && ui_cx >= 0)
		ui_cbar = has_sel();
	/* the text takes what is typed: the I-beam over it, the arrow over
	   the margin and the bars */
	scr_input(margin, y, margin + view_cols - 1, y + h - 1);
	/* the scrollbar, always, when it moved: by the lines (the rows shown
	   of them), or by the bytes while they are not counted (the bytes
	   shown of them) */
	bar_measure(&line, &a1, &a2);
	if(stale || line != bar_pos || a1 != bar_total || a2 != bar_shown) {
		bar_pos = line;
		bar_total = a1;
		bar_shown = a2;
		if(stale)
			ui_scrollbar_again();
		ui_scrollbar(scr_cols - 1, y, h, (long)line, (long)a1, (long)a2, 1);
	}
	/* the horizontal one: as wide as the widest row shown, at the
	   first column shown */
	if(hbar) {
		hbar_total = hbar_measure();
		if(stale || D->left != hb_left || hbar_total != hb_total || margin != hb_margin) {
			hb_left = D->left;
			hb_total = hbar_total;
			hb_margin = margin;
			if(stale)
				ui_hscrollbar_again();
			if(margin > 0)
				scr_fill(0, y + h, margin - 1, y + h, ' ', S_MARGIN);
			ui_hscrollbar(margin, y + h, scr_cols - 1 - margin, (long)D->left,
			    (long)hbar_total, (long)view_cols);
			scr_put(scr_cols - 1, y + h, ' ', S_TEXT);	/* the corner */
		}
	}
}
