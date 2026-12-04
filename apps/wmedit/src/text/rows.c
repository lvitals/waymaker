/* The rows of the view: the visual rows of the text (a long line wraps at
 * a space when Word Wrap is on), the columns of its characters, and where
 * the view is.  A line of any length is walked from checkpoints. */
#include <stdlib.h>
#include <string.h>
#include "text.h"

int view_cols = 80, view_rows = 20;	/* of the text shown, as the mode laid it out */

/* the columns of the character at i, at column col */
int
charw(pos_t i, long col)
{
	rune c = buf_char(i);

	if(c == '\t')
		return (int)(B->tabsize - col % B->tabsize);
	if(c < ' ' || c == 127)
		return 1;
	return cwidth(c);
}

/* With Word Wrap, a line longer than WRAP_BLOCK wraps in blocks of it:
 * a row starts at each, so the rows near any place of a line of gigabytes
 * are found from the block it is in, not from the start of the line */
#define WRAP_BLOCK	((pos_t)65536)

/* What is shown looks for the end of a line in SHOWN_SCAN bytes at most:
 * a line longer is shown from its first SHOWN_SCAN bytes (as much as fits)
 * while its end is looked for in steps when idle (rows_partial, rows_step):
 * a file of one line of gigabytes is not read whole before it is shown */
#define SHOWN_SCAN	((pos_t)1 << 20)
#define STEP_SCAN	((pos_t)16 << 20)	/* a step: short, the keys answered between */
pos_t rows_partial = POS_NONE;

pos_t
line_end_shown(pos_t ls)
{
	pos_t e = buf_lineend_upto(ls, SHOWN_SCAN);

	if(e == POS_NONE)
		rows_partial = ls;
	return e;
}

int
rows_step(void)
{
	pos_t ls = rows_partial;

	if(ls == POS_NONE || !docs || ls > buf_len()) {
		rows_partial = POS_NONE;
		return 0;
	}
	if(buf_lineend_upto(ls, STEP_SCAN) == POS_NONE)
		return 1;
	rows_partial = POS_NONE;
	rows_stale = 1;
	return 0;
}

pos_t
row_end_shown(pos_t rs, pos_t *next)
{
	pos_t e, len = buf_len();

	if(D->wrap)
		return row_end(rs, next);
	if((e = line_end_shown(rs)) == POS_NONE) {
		*next = POS_NONE;	/* the rows after it: when its end is known */
		return len - rs > SHOWN_SCAN ? rs + SHOWN_SCAN : len;
	}
	*next = e < len ? e + 1 : POS_NONE;
	return e;
}

/* the end of the row from rs (its text), and the start of the next */
pos_t
row_end(pos_t rs, pos_t *next)
{
	pos_t i = rs, len = buf_len(), brk = POS_NONE, ls, lim;
	int col = 0, w, c;

	if(!D->wrap) {
		i = buf_lineend(rs);
		*next = i < len ? i + 1 : POS_NONE;
		return i;
	}
	ls = buf_linestart(rs);
	lim = ls + ((rs - ls) / WRAP_BLOCK + 1) * WRAP_BLOCK;
	while(i < len) {
		if(i >= lim) {	/* a row starts at each block of a long line */
			*next = i;
			return i;
		}
		c = BCH(i);
		if(c == '\n') {
			*next = i + 1;
			return i;
		}
		w = charw(i, col);
		if(col + w > view_cols && col > 0) {
			*next = brk != POS_NONE ? brk : i;
			return *next;
		}
		col += w;
		i = buf_next(i);
		if(c == ' ' || c == '\t')
			brk = i;
	}
	*next = POS_NONE;
	return len;
}

/* --- a long line: checkpoints ------------------------------------------- */

/* Along the line of the cursor, every CKSTEP bytes or more: the column
 * there (without Word Wrap), or the start of a row (with it).  A column
 * or a row is then found from the checkpoint before it, not from the
 * start of the line: moving along a line of any length is fast.  An edit
 * cuts those after it; an undo all of them. */
#define CKSTEP		((pos_t)16384)
/* farther than COUNT_FAR from a checkpoint, a line's columns are its bytes
 * (as row_width has them): a column of a line of gigabytes is not counted
 * from its start; the last CKSTEP before the place are counted */
#define COUNT_FAR	((pos_t)16 << 20)

/* a jump by bytes, from i (at column *col) toward off: to a character's start */
static void
ck_jump(pos_t *i, long *col, pos_t off)
{
	pos_t j = off - CKSTEP;

	while(j > *i && (BCH(j) & 0xC0) == 0x80)
		j--;
	*col += (long)(j - *i);
	*i = j;
}
static struct {
	struct buf *b;
	pos_t ls;
	int tab, wrap, w;
	pos_t *off;
	long *col;
	int n, cap;
} ck;

void
rows_forget(void)
{
	ck.b = 0;
	ck.n = 0;
}

void
rows_cut(pos_t off)
{
	int lo = 0, hi = ck.n, m;

	if(ck.b != B)
		return;
	if(off < ck.ls) {
		rows_forget();
		return;
	}
	while(lo < hi) {	/* the first at or after off */
		m = (lo + hi) / 2;
		if(ck.off[m] < off)
			lo = m + 1;
		else
			hi = m;
	}
	ck.n = lo;
}

/* the checkpoints of the line from ls, as the view is */
static void
ck_line(pos_t ls)
{
	if(ck.b == B && ck.ls == ls && ck.tab == B->tabsize && ck.wrap == D->wrap &&
	   (!D->wrap || ck.w == view_cols))
		return;
	ck.b = B;
	ck.ls = ls;
	ck.tab = B->tabsize;
	ck.wrap = D->wrap;
	ck.w = view_cols;
	ck.n = 0;
}

static void
ck_add(pos_t off, long col)
{
	pos_t *o;
	long *c;
	int cap;

	if(off - (ck.n ? ck.off[ck.n - 1] : ck.ls) < CKSTEP)
		return;
	if(ck.n == ck.cap) {
		cap = ck.cap ? ck.cap * 2 : 64;
		if((o = realloc(ck.off, cap * sizeof *o)) == 0)
			return;
		ck.off = o;
		if((c = realloc(ck.col, cap * sizeof *c)) == 0)
			return;
		ck.col = c;
		ck.cap = cap;
	}
	ck.off[ck.n] = off;
	ck.col[ck.n++] = col;
}

/* the last checkpoint at or before off (by == 0) or column x (by == 1) */
static void
ck_find(int by, pos_t v, pos_t *off, long *col)
{
	int lo = 0, hi = ck.n, m;

	while(lo < hi) {
		m = (lo + hi) / 2;
		if(by ? (pos_t)ck.col[m] <= v : ck.off[m] <= v)
			lo = m + 1;
		else
			hi = m;
	}
	*off = lo ? ck.off[lo - 1] : ck.ls;
	*col = lo ? ck.col[lo - 1] : 0;
}

pos_t
row_start(pos_t off)
{
	pos_t rs = buf_linestart(off), nx, b;
	long c;

	if(!D->wrap)
		return rs;
	ck_line(rs);
	b = rs + (off - rs) / WRAP_BLOCK * WRAP_BLOCK;	/* a row starts there */
	ck_find(0, off, &rs, &c);
	if(b > rs)
		rs = b;
	for(;;) {
		row_end(rs, &nx);
		if(nx == POS_NONE || off < nx)
			return rs;
		rs = nx;
		ck_add(rs, 0);
	}
}

pos_t
row_prev(pos_t rs)
{
	return rs == 0 ? POS_NONE : row_start(rs - 1);
}

pos_t
row_next(pos_t rs)
{
	pos_t nx;

	row_end(rs, &nx);
	return nx;
}

long
col_of(pos_t rs, pos_t off)
{
	pos_t i = rs, n;
	long col = 0;

	if(off > buf_len())	/* past the end: buf_next would not go on */
		off = buf_len();
	if(!D->wrap && rs == buf_linestart(rs)) {	/* from a checkpoint */
		ck_line(rs);
		ck_find(0, off, &i, &col);
	}
	if(off - i > COUNT_FAR) {
		ck_jump(&i, &col, off);
		if(!D->wrap)
			ck_add(i, col);
	}
	while(i < off) {
		/* a column a byte; in steps, a checkpoint after each */
		if((n = buf_plain(i, off - i > CKSTEP ? i + CKSTEP : off)) > 0) {
			i += n;
			col += (long)n;
		} else {
			col += charw(i, (int)col);
			i = buf_next(i);
		}
		if(!D->wrap)
			ck_add(i, col);
	}
	return col;
}

/* the first character of the line from ls that ends past column x: its
 * column at *col (without Word Wrap) */
pos_t
seek_col(pos_t ls, pos_t re, long x, long *col)
{
	pos_t i, n;
	int w;

	ck_line(ls);
	ck_find(1, (pos_t)x, &i, col);
	if(x - *col > (long)COUNT_FAR && re - i > COUNT_FAR) {
		ck_jump(&i, col, re - i > (pos_t)(x - *col) ? i + (pos_t)(x - *col) : re);
		ck_add(i, *col);
	}
	while(i < re) {
		if((n = buf_plain(i, re - i > CKSTEP ? i + CKSTEP : re)) > 0) {
			if(*col + (long)n > x)
				n = (pos_t)(x - *col);
			i += n;
			*col += (long)n;
			if(*col >= x && x >= 0)
				break;
		} else {
			w = charw(i, (int)*col);
			if(*col + w > x)
				break;
			*col += w;
			i = buf_next(i);
		}
		ck_add(i, *col);
	}
	return i;
}

/* the offset at column x of the row from rs */
pos_t
at_col(pos_t rs, long x)
{
	pos_t re, nx, i;
	int col = 0, w;
	long c;

	if(x < 0)	/* left of the text (a click on the line numbers): its start */
		x = 0;
	re = row_end(rs, &nx);
	if(!D->wrap)
		return seek_col(rs, re, x, &c);
	for(i = rs; i < re; i = buf_next(i)) {
		w = charw(i, col);
		if(col + w > x)
			return i;
		col += w;
	}
	if(nx == re && re > rs)	/* a wrapped row: its end is the next */
		return buf_prev(re);
	return re;
}

void
cursor_visible(void)
{
	pos_t rs = row_start(D->cur), r, p, d;
	long col;
	int n;

	if(rs < D->top)
		D->top = rs;
	else if(!D->wrap) {	/* by the newlines between: no line numbers */
		d = buf_count(D->top, rs, (pos_t)view_rows + 4);
		if(d >= (pos_t)view_rows) {
			if(d - view_rows < 4)
				for(p = d - view_rows + 1; p > 0; p--)
					D->top = buf_lineend(D->top) + 1;
			else
				for(D->top = rs, n = 1; n < view_rows && D->top > 0; n++)
					D->top = buf_linestart(D->top - 1);
		}
		(void)r;
	} else {
		r = D->top;
		for(n = 0; n < view_rows && r != POS_NONE; n++) {
			if(r == rs)
				goto seen;
			r = row_next(r);
		}
		D->top = rs;
		for(n = 1; n < view_rows; n++) {
			if((p = row_prev(D->top)) == POS_NONE)
				break;
			D->top = p;
		}
	}
seen:
	if(D->wrap) {
		D->left = 0;
		return;
	}
	col = col_of(rs, D->cur);
	if(col < D->left)
		D->left = col;
	if(col >= D->left + view_cols)
		D->left = col - view_cols + 1;
}

/* the columns of the text from rs to re (a line too long: its bytes) */
long
row_width(pos_t rs, pos_t re)
{
	pos_t i = rs, n;
	long col = 0;

	if(re - rs > ((pos_t)1 << 20))
		return (long)(re - rs);
	while(i < re) {
		if((n = buf_plain(i, re)) > 0) {
			i += n;
			col += (long)n;
		} else {
			col += charw(i, (int)col);
			i = buf_next(i);
		}
	}
	return col;
}

/* the widest of the n rows from the top (with the column after its end) */
long
widest_row(int n)
{
	pos_t rs = D->top, re, len = buf_len();
	long w, max = 0;
	int k;

	for(k = 0; k < n && rs <= len; k++) {
		if((re = line_end_shown(rs)) == POS_NONE) {	/* long: its bytes so far */
			w = (long)(B->le_hi - rs) + 1;
			return w > max ? w : max;
		}
		if((w = row_width(rs, re) + 1) > max)
			max = w;
		if(re >= len)
			break;
		rs = re + 1;
	}
	return max;
}

/* the scrollbar by lines: when they are counted, or few */
int
bar_lines(void)
{
	return buf_len() <= SMALL_TEXT || buf_lines_known();
}

/* what the scrollbar shows: where the top is, of how much, and how much
 * is on the screen; by the lines, or the bytes while they are not counted */
void
bar_measure(pos_t *pos, pos_t *total, pos_t *shown)
{
	pos_t e, re, nx;
	int k;

	if(bar_lines()) {
		*pos = buf_lineno(D->top);
		*total = buf_lines();
		*shown = (pos_t)view_rows;
		return;
	}
	*pos = D->top;
	*total = buf_len();
	for(e = D->top, k = 0; k < view_rows && e != POS_NONE && e < buf_len(); k++) {
		re = row_end_shown(e, &nx);	/* the bytes of the rows shown */
		if((e = nx) == POS_NONE)
			e = re;		/* the last, or a long line's shown part */
		if(nx == POS_NONE)
			break;
	}
	*shown = (e == POS_NONE || e > buf_len() ? buf_len() : e) - D->top;
	if(*shown == 0)
		*shown = 1;
}

/* the top at pos, as bar_measure counts (a scrollbar's thumb moved) */
void
scroll_to(pos_t p)
{
	pos_t pos, total, shown;
	int k;

	bar_measure(&pos, &total, &shown);
	if(bar_lines())
		D->top = buf_lineoff(p);
	else {
		D->top = buf_linestart(p > buf_len() ? buf_len() : p);
		if(p + shown >= buf_len())	/* the end: the last screen of rows */
			for(D->top = buf_linestart(buf_len()), k = 1; k < view_rows && D->top > 0; k++)
				D->top = row_start(D->top - 1);
	}
}

void
scroll_rows(int n)
{
	pos_t r;

	for(; n; n += n < 0 ? 1 : -1) {
		r = n < 0 ? row_prev(D->top) : row_next(D->top);
		if(r == POS_NONE)
			return;
		D->top = r;
	}
}
