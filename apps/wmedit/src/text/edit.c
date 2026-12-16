/* The edits of the active document and the commands at its cursor: the
 * selection, typing, the indentation, the lines moved, the clipboard,
 * undo, the moves; each done at every cursor when there are more. */
#include <stdlib.h>
#include <string.h>
#include "text.h"
#include "../core/mem.h"

#define _(text)	text_tr(text)

pos_t hit = POS_NONE;	/* the start of the last match found */
char *clip;
pos_t cliplen;
char clip_line;
unsigned edit_gen;	/* one more for each change of the text */
char rows_stale = 1;	/* all the rows of the text to be shown again */
char bar_stale = 1;	/* the status bar too */
pos_t edit_low = POS_NONE;	/* the edit since the text was shown: */
pos_t edit_high, edit_delta;	/* from where the text only moved, by */
int edit_lines;		/* the lines the edit added (or took, < 0) */
static pos_t drag = POS_NONE;	/* where a drag of the mouse selects from */

int
has_sel(void)
{
	return D->anchor != POS_NONE && D->anchor != D->cur;
}

pos_t
sel_begin(void)
{
	return has_sel() && D->anchor < D->cur ? D->anchor : D->cur;
}

pos_t
sel_end(void)
{
	return has_sel() && D->anchor > D->cur ? D->anchor : D->cur;
}

char *
sel_text(void)
{
	pos_t a = sel_begin(), n = sel_end() - a;
	char *s;

	if(n == 0 || (s = mem_alloc(n + 1)) == 0)
		return 0;
	buf_copy(a, n, s);
	s[n] = 0;
	return s;
}

/* the next command starts (not while each of the cursors does it) */
static void
begin(void)
{
	if(!mc_batch)
		buf_begin();
}

static void
adjust(pos_t *x, pos_t off, pos_t ndel, pos_t n)
{
	if(*x == POS_NONE || *x < off)
		return;
	if(*x < off + ndel)
		*x = off;
	else
		*x = *x - ndel + n;
}

int
edit(pos_t off, pos_t ndel, const char *s, pos_t n, int kind)
{
	int k;

	if(mc_batch)
		kind = U_OTHER;	/* all the cursors' edits: one undo */
	if(edit_low == POS_NONE) {	/* what the next drawing need not do */
		edit_low = off;
		edit_high = off + n;
		edit_delta = n - ndel;
	} else
		rows_stale = 1;		/* two edits: all of it */
	if(!buf_replace(off, ndel, s, n, D->cur, kind)) {
		error(_("Out of memory"), 0);
		return 0;
	}
	rows_cut(off);
	edit_gen++;
	hl_cut(off);
	/* the lines it added: too many, all of it drawn again */
	if(B->dlines == DL_MANY || B->dlines > 10000 || B->dlines < -10000) {
		edit_lines = 0;
		rows_stale = 1;
	} else
		edit_lines = (int)B->dlines;
	D->pref = -1;
	if(hit != POS_NONE && hit >= off)
		hit = POS_NONE;
	adjust(&D->mark, off, ndel, n);
	jump_adjust(off, ndel, n);
	if(D->nmc && mc_active < 0)
		mc_clear();	/* an edit of one cursor: the others go */
	else
		for(k = 0; k < D->nmc; k++)
			if(k != mc_active) {
				adjust(&D->mc[k].cur, off, ndel, n);
				adjust(&D->mc[k].anchor, off, ndel, n);
			}
	return 1;
}

/* s in place of the selection (or at the cursor); typed: a key */
void
write_text(const char *s, pos_t n, int typed)
{
	pos_t a = D->cur, del = 0, e;

	if(has_sel()) {
		a = sel_begin();
		del = sel_end() - a;
	} else if(typed && D->overtype && n && s[0] != '\n' &&
	    D->cur < buf_lineend(D->cur)) {
		e = buf_next(D->cur);
		del = e - D->cur;
	}
	if(!typed || del)
		begin();
	if(edit(a, del, s, n, typed && !del ? U_TYPE : U_OTHER)) {
		D->cur = a + n;
		D->anchor = POS_NONE;
	}
}

void
delete_range(pos_t a, pos_t e)
{
	if(e <= a)
		return;
	begin();
	if(edit(a, e - a, "", 0, U_OTHER)) {
		D->cur = a;
		D->anchor = POS_NONE;
	}
}

/* the indentation of the line from ls: its bytes and its columns, up to
 * max columns */
int
indent_of(pos_t ls, int max, int *cols)
{
	pos_t i = ls, len = buf_len();
	int col = 0, n;

	for(; i < len; i++) {
		if(BCH(i) == ' ')
			n = col + 1;
		else if(BCH(i) == '\t')
			n = col + B->tabsize - col % B->tabsize;
		else
			break;
		if(n > max)
			break;
		col = n;
	}
	*cols = col;
	return (int)(i - ls);
}

/* the indentation of a new line, or a Tab: cols columns of it */
static int
make_indent(int from, int cols, char *s, int max)
{
	int n = 0, c = from;

	if(B->tabs)
		while(n < max && c + (B->tabsize - c % B->tabsize) <= from + cols) {
			s[n++] = '\t';
			c += B->tabsize - c % B->tabsize;
		}
	while(n < max && c < from + cols) {
		s[n++] = ' ';
		c++;
	}
	return n;
}

static void
newline(void)
{
	char s[1 + 80];
	int cols, n;
	pos_t ls = buf_linestart(has_sel() ? sel_begin() : D->cur);
	pos_t lim = (has_sel() ? sel_begin() : D->cur) - ls;

	if(D->autoindent) {
		n = indent_of(ls, 10000, &cols);
		if((pos_t)n > lim)
			indent_of(ls, col_of(ls, ls + lim), &cols);
	} else
		cols = 0;
	s[0] = '\n';
	n = make_indent(0, cols, s + 1, 80);
	write_text(s, n + 1, 0);
}

static void
indent(int dir)
{
	pos_t s1 = sel_begin(), s2 = sel_end(), l, nlines, ls, last;
	int ic, cc, pc, pcols, n;
	char s[16];

	if(dir > 0 && buf_linestart(s1) == buf_linestart(s2)) {
		ls = buf_linestart(s1);
		cc = (int)(col_of(ls, s1) % B->tabsize);	/* where in its tab stop (a column may be billions) */
		n = B->tabs ? (s[0] = '\t', 1) : make_indent(cc, B->tabsize - cc % B->tabsize, s, 16);
		write_text(s, n, 0);
		return;
	}
	ls = buf_linestart(s1);
	last = buf_linestart(s2);
	if(last > ls && s2 == last)
		last = buf_linestart(s2 - 1);
	nlines = buf_count(ls, last, POS_NONE);	/* the lines after the first */
	begin();
	for(l = 0; l <= nlines; l++, ls = buf_lineend(ls) + 1) {
		ic = indent_of(ls, 10000, &cc);
		if(dir < 0) {
			if(cc == 0)
				continue;
			pc = indent_of(ls, (cc - 1) / B->tabsize * B->tabsize, &pcols);
			if(!edit(ls + pc, ic - pc, "", 0, U_OTHER))
				return;
			adjust(&D->cur, ls + pc, ic - pc, 0);
			adjust(&D->anchor, ls + pc, ic - pc, 0);
		} else {
			if(BCH(ls) == '\n' || ls == buf_len())
				continue;	/* an empty line stays */
			n = make_indent(cc, B->tabsize - cc % B->tabsize, s, 16);
			if(!edit(ls + ic, 0, s, n, U_OTHER))
				return;
			if(D->cur >= ls + ic && !(D->cur == ls + ic && D->cur == s2 && l == nlines && nlines > 0))
				D->cur += n;
			if(D->anchor != POS_NONE && D->anchor >= ls + ic)
				D->anchor += n;
		}
	}
}

static void
backspace(int word)
{
	pos_t ls, i;
	int cols, pc, pcols;

	if(has_sel()) {
		delete_range(sel_begin(), sel_end());
		return;
	}
	if(D->cur == 0)
		return;
	ls = buf_linestart(D->cur);
	for(i = ls; i < D->cur && (BCH(i) == ' ' || BCH(i) == '\t'); i++)
		;
	/* in the indentation: a whole level (or, with the option off, a
	   character, as a space typed is taken) */
	if(i == D->cur && D->cur > ls && D->bsindent) {
		cols = col_of(ls, D->cur);
		pc = word ? 0 : indent_of(ls, (cols - 1) / B->tabsize * B->tabsize, &pcols);
		delete_range(ls + pc, D->cur);
		return;
	}
	delete_range(word ? buf_word(D->cur, -1) : buf_prev(D->cur), D->cur);
}

static void
move_lines(int dir)
{
	pos_t b1 = buf_linestart(sel_begin()), t = sel_end(), e2;
	pos_t a, m, e, n1, n2, shift;
	char *s;
	int nl;

	if(has_sel() && buf_linestart(t) > b1 && t == buf_linestart(t))
		t--;	/* the selection ends at a line start: not that line */
	e2 = buf_lineend(t);	/* the end of the last line moved */
	if(dir < 0 ? b1 == 0 : e2 >= buf_len())
		return;
	a = dir < 0 ? buf_linestart(b1 - 1) : b1;
	m = dir < 0 ? b1 : e2 + 1;
	e = dir < 0 ? e2 : buf_lineend(e2 + 1);
	nl = e < buf_len();	/* the last line moves: it has no newline */
	e += nl;
	n1 = m - a;		/* the first part, and the second */
	n2 = e - m;
	if((s = mem_alloc(e - a + 1)) == 0) {
		error(_("Out of memory"), 0);
		return;
	}
	buf_copy(m, n2, s);
	if(nl)
		buf_copy(a, n1, s + n2);
	else {
		s[n2] = '\n';
		buf_copy(a, n1 - 1, s + n2 + 1);
	}
	begin();
	if(edit(a, e - a, s, e - a, U_OTHER)) {
		shift = dir < 0 ? 0 : n2 + !nl;
		if(dir < 0) {
			D->cur -= n1;
			if(D->anchor != POS_NONE)
				D->anchor -= n1;
		} else {
			D->cur += shift;
			if(D->anchor != POS_NONE)
				D->anchor += shift;
		}
	}
	mem_free(s);
}

void
clip_set(const char *s, pos_t n, int line)
{
	mem_free(clip);
	clip = mem_alloc(n + 1);
	cliplen = clip ? n : 0;
	if(clip) {
		memcpy(clip, s, n);
		clip[n] = 0;
		face_clipboard(clip, n);
	}
	clip_line = (char)line;
}

void
cmd_cut(int cut)
{
	pos_t a, e;
	char *s;
	int line = !has_sel();

	if(D->nmc && mc_active < 0 && mc_cut(cut))
		return;		/* the selections of all the cursors */
	if(line) {
		a = buf_linestart(D->cur);
		e = buf_lineend(D->cur);
		e += e < buf_len();
	} else {
		a = sel_begin();
		e = sel_end();
	}
	if((s = mem_alloc(e - a + 2)) == 0) {
		error(_("Out of memory"), 0);
		return;
	}
	buf_copy(a, e - a, s);
	if(line && (e == a || s[e - a - 1] != '\n'))
		s[e - a] = '\n';	/* the last line: as one with an end */
	clip_set(s, e - a + (line && (e == a || s[e - a - 1] != '\n')), line);
	mem_free(s);
	if(cut)
		delete_range(a, e);
}

void
cmd_paste(void)
{
	pos_t col;

	if(!clip || !cliplen)
		return;
	if(D->nmc && mc_active < 0) {
		mc_paste();	/* at each cursor */
		return;
	}
	if(clip_line && !has_sel()) {
		col = D->cur - buf_linestart(D->cur);
		D->cur -= col;
		write_text(clip, cliplen, 0);
		D->cur += col;
	} else
		write_text(clip, cliplen, 0);
}

/* another program's text: the editor's clipboard (not given back to the
   desktop, it has it), CR LF and CR as LF, then pasted as Paste does */
void
text_paste_clipboard(const char *s, size_t n)
{
	size_t i, k = 0;

	if(!docs || !s || !n)
		return;
	mem_free(clip);
	if((clip = mem_alloc(n + 1)) == 0) {
		cliplen = 0;
		return;
	}
	for(i = 0; i < n; i++) {
		if(s[i] == '\r') {
			clip[k++] = '\n';
			i += i + 1 < n && s[i + 1] == '\n';
		} else
			clip[k++] = s[i];
	}
	clip[k] = 0;
	cliplen = k;
	clip_line = 0;
	cmd_paste();
}

void
cmd_undo(int redo)
{
	pos_t p = buf_undo(redo);

	mc_clear();
	rows_stale = 1;
	rows_forget();
	edit_gen++;
	if(p == POS_NONE)
		return;
	D->cur = p > buf_len() ? buf_len() : p;
	D->anchor = POS_NONE;
	D->pref = -1;
	hit = POS_NONE;
}

void
cmd_selectall(void)
{
	mc_clear();
	D->anchor = 0;
	D->cur = buf_len();
}

/* Delete to the line head/tail, and the cursor mark. */
void
cmd_delete_linepart(int tail)
{
	pos_t a, e;

	if(has_sel()) {
		delete_range(sel_begin(), sel_end());
		return;
	}
	a = tail ? D->cur : buf_linestart(D->cur);
	e = tail ? buf_lineend(D->cur) : D->cur;
	delete_range(a, e);
}

void
cmd_mark(int jump)
{
	if(jump) {
		if(D->mark == POS_NONE)
			return;
		jump_push();
		D->cur = D->mark > buf_len() ? buf_len() : D->mark;
		D->anchor = POS_NONE;
		D->pref = -1;
		cursor_visible();
	} else
		D->mark = D->cur;
}

void
cmd_goto(pos_t line, pos_t col)
{
	pos_t ls = buf_lineoff(line), i;
	pos_t n;

	jump_push();
	for(i = ls, n = 0; n < col && i < buf_len() && BCH(i) != '\n'; n++)
		i = buf_next(i);
	D->cur = i;
	D->anchor = POS_NONE;
	D->pref = -1;
}

/* what was pasted: CR LF and CR are LF */
static void
paste_one(const char *p, size_t n)
{
	size_t i, o = 0;
	char *s;

	if(!p || !n || (s = mem_alloc(n)) == 0)
		return;
	for(i = 0; i < n; i++)
		if(p[i] == '\r') {
			s[o++] = '\n';
			if(i + 1 < n && p[i + 1] == '\n')
				i++;
		} else
			s[o++] = p[i];
	write_text(s, o, 0);
	mem_free(s);
}

static void
vmove_rows(int rows, int shift)
{
	pos_t rs, r;
	int n;

	if(has_sel() && !shift) {
		D->cur = rows < 0 ? sel_begin() : sel_end();
		D->pref = -1;
	}
	rs = row_start(D->cur);
	if(D->pref < 0)
		D->pref = col_of(rs, D->cur);
	for(n = 0; n != rows; n += rows < 0 ? -1 : 1) {
		r = rows < 0 ? row_prev(rs) : row_next(rs);
		if(r == POS_NONE) {
			D->cur = rows < 0 ? 0 : buf_len();
			D->pref = rows < 0 ? 0 : -1;
			return;
		}
		rs = r;
	}
	D->cur = at_col(rs, D->pref);
}

static void
home(void)
{
	pos_t ls = buf_linestart(D->cur), rs = row_start(D->cur), ie;
	int cols;

	ie = ls + indent_of(ls, 10000, &cols);
	if(rs != ls && D->cur != rs)
		D->cur = rs;
	else if(D->cur > ie || D->cur == ls)
		D->cur = ie;
	else
		D->cur = ls;
}

static void
end(void)
{
	pos_t rs = row_start(D->cur), nx, re = row_end(rs, &nx);

	if(nx == re && re > rs)
		re = buf_prev(re);	/* a wrapped row */
	D->cur = D->cur == re ? buf_lineend(D->cur) : re;
}

/* --- the commands at the cursor ------------------------------------------ */

/* a command with its argument, as it is done at each cursor */
struct op {
	int cmd;		/* T_*, or 0: s typed, or pasted */
	rune c;			/* typed */
	const char *s;		/* pasted */
	size_t n;
};

static int
is_move(int c)
{
	return c >= T_LEFT && c <= T_BOTTOM;
}

/* one command at the cursor */
static void
do_one(const struct op *o)
{
	int c = o->cmd & ~T_SELECT, shift = (o->cmd & T_SELECT) != 0, scroll = 1;
	char u[4];

	if(o->cmd == 0) {
		if(o->s)
			paste_one(o->s, o->n);
		else
			write_text(u, (pos_t)utf8_encode(o->c, u), 1);
		cursor_visible();
		return;
	}
	if(is_move(c)) {
		if(shift && (D->anchor == POS_NONE || !has_sel()))
			D->anchor = D->cur;
		switch(c) {
		case T_LEFT:
			D->cur = has_sel() && !shift ? sel_begin() : buf_prev(D->cur);
			break;
		case T_RIGHT:
			D->cur = has_sel() && !shift ? sel_end() : buf_next(D->cur);
			break;
		case T_WORDLEFT:
			D->cur = buf_word(D->cur, -1);
			break;
		case T_WORDRIGHT:
			D->cur = buf_word(D->cur, 1);
			break;
		case T_UP:
		case T_DOWN:
			vmove_rows(c == T_UP ? -1 : 1, shift);
			break;
		case T_PAGEUP:
		case T_PAGEDOWN:
			vmove_rows(c == T_PAGEUP ? -(view_rows - 1) : view_rows - 1, shift);
			break;
		case T_HOME:
			home();
			break;
		case T_END:
			end();
			break;
		case T_TOP:
		case T_BOTTOM:
			if(!shift)
				jump_push();
			D->cur = c == T_TOP ? 0 : buf_len();
			break;
		}
		if(!shift)
			D->anchor = POS_NONE;
		if(c != T_UP && c != T_DOWN && c != T_PAGEUP && c != T_PAGEDOWN)
			D->pref = -1;
		B->merge = 0;
		cursor_visible();
		return;
	}
	switch(c) {
	case T_SCROLLUP:
	case T_SCROLLDOWN:
		scroll_rows(c == T_SCROLLUP ? -1 : 1);
		scroll = 0;
		break;
	case T_BACKSPACE:
	case T_BACKWORD:
		backspace(c == T_BACKWORD);
		break;
	case T_DELETE:
	case T_DELWORD:
		if(has_sel())
			delete_range(sel_begin(), sel_end());
		else
			delete_range(D->cur, c == T_DELETE ? buf_next(D->cur) : buf_word(D->cur, 1));
		break;
	case T_NEWLINE:
		newline();
		break;
	case T_TAB:
	case T_UNTAB:
		indent(c == T_TAB ? 1 : -1);
		break;
	case T_ESCAPE:
		D->anchor = POS_NONE;
		scroll = 0;
		break;
	case T_OVERTYPE:
		D->overtype = !D->overtype;
		bar_stale = 1;
		break;
	case T_SELECTLINE:
		D->anchor = buf_linestart(has_sel() ? sel_begin() : D->cur);
		D->cur = buf_lineend(D->cur);
		D->cur += D->cur < buf_len();
		break;
	case T_LINEUP:
	case T_LINEDOWN:
		move_lines(c == T_LINEUP ? -1 : 1);
		break;
	}
	if(scroll)
		cursor_visible();
}

static void
op_each(int i, const void *arg)
{
	(void)i;
	do_one(arg);
}

/* at the cursor, or at each one: the moves and the edits; the other
 * commands are done once */
static void
do_all(const struct op *o)
{
	int c = o->cmd & ~T_SELECT;

	if(D->nmc && (o->cmd == 0 || is_move(c) || (c >= T_BACKSPACE && c <= T_UNTAB))) {
		mc_each(op_each, o, o->cmd == 0 || c >= T_BACKSPACE);
		return;
	}
	if(D->nmc && c == T_ESCAPE) {
		mc_clear();	/* one cursor again */
		return;
	}
	if(D->nmc && c != T_OVERTYPE && c != T_SCROLLUP && c != T_SCROLLDOWN)
		mc_clear();
	do_one(o);
}

void
text_do(int cmd)
{
	struct op o = { cmd, 0, 0, 0 };

	if(docs)
		do_all(&o);
}

void
text_type(rune c)
{
	struct op o = { 0, c, 0, 0 };

	if(docs)
		do_all(&o);
}

void
text_paste_raw(const char *s, size_t n)
{
	struct op o = { 0, 0, s, n };

	if(docs && s && n)
		do_all(&o);
}

/* --- the mouse ------------------------------------------------------------ */

/* a and b are lines apart: what a click there is, a jump */
#define FAR_LINES	((pos_t)10)
static int
far(pos_t a, pos_t b)
{
	return buf_count(a < b ? a : b, a < b ? b : a, FAR_LINES) >= FAR_LINES;
}

int
text_click(pos_t p, int clicks, int extend, int alt)
{
	drag = POS_NONE;
	if(clicks >= 3) {	/* the line, with its newline */
		D->anchor = buf_linestart(p);
		D->cur = buf_lineend(p);
		D->cur += D->cur < buf_len();
	} else if(clicks == 2) {	/* the word */
		D->anchor = buf_word(buf_next(p), -1);
		if(D->anchor > p)
			D->anchor = p;
		D->cur = buf_word(D->anchor, 1);
	} else if(alt) {
		mc_toggle(p);	/* a cursor more (or less) */
		return 0;
	} else {
		mc_clear();
		if(extend) {
			if(!has_sel())
				D->anchor = D->cur;
		} else {
			D->anchor = p;
			if(far(D->cur, p))
				jump_push();	/* a jump, to come back from */
		}
		D->cur = p;
		drag = D->anchor;
	}
	D->pref = -1;
	B->merge = 0;
	cursor_visible();
	return drag != POS_NONE;
}

void
text_drag(pos_t p)
{
	if(drag == POS_NONE)
		return;
	D->cur = p;
	D->pref = -1;
	cursor_visible();
}

void
text_point(pos_t p)
{
	if(!has_sel() || p < sel_begin() || p >= sel_end()) {
		D->cur = p;
		D->anchor = POS_NONE;
		D->pref = -1;
	}
}
