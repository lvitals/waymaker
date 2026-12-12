#include <string.h>
#include "screen.h"
#include "../core/utf8.h"
#include "../core/mem.h"

int scr_cols, scr_rows;

/* A part of the screen drawn as if it were all of it (scr_viewport): the
 * columns from ox, scr_cols of them; the whole is full columns wide */
static int ox, full;

/* The cells change only when what is put differs, and each row keeps the
 * columns that changed since the last flush.  A cell may change and change
 * back within a frame (a row filled, then its text written again): what
 * the terminal shows is kept too (shown), and only the cells that differ
 * from it are sent. */
static cell_t *ch, *sch;
static attr_t *sat;
static short *lo, *hi;		/* the columns changed in each row */
static size_t *rowoff;		/* where each row starts */
static attr_t *at;
/* the cells that take typed text (scr_input), until drawn over; and the
   mouse, at a cell of the whole screen (-1: not known) */
static unsigned char *input;
static int px = -1, py = -1;
#define ROW(y)		(ch + rowoff[y])

int
scr_init(int cols, int rows)
{
	size_t n = (size_t)cols * rows;

	int y;

	mem_free(ch);
	mem_free(lo);
	mem_free(rowoff);
	mem_free(at);
	mem_free(sch);
	mem_free(sat);
	mem_free(input);
	scr_cols = full = cols;
	ox = 0;
	scr_rows = rows;
	lo = mem_alloc(2 * rows * sizeof(short));
	rowoff = mem_alloc(rows * sizeof(size_t));
	ch = mem_alloc(n * sizeof(cell_t));
	at = mem_alloc(n * sizeof(attr_t));
	sch = mem_alloc(n * sizeof(cell_t));
	sat = mem_alloc(n * sizeof(attr_t));
	input = mem_alloc(n);
	if(!ch || !at || !lo || !rowoff || !sch || !sat || !input)
		return 0;
	for(n = 0; n < (size_t)cols * rows; n++) {
		ch[n] = ' ';
		at[n] = S_TEXT;
		input[n] = 0;
	}
	hi = lo + rows;
	for(y = 0, n = 0; y < rows; y++, n += cols)
		rowoff[y] = n;
	scr_redraw();
	return 1;
}

void
scr_redraw(void)
{
	int y;
	size_t i, n = (size_t)full * (size_t)scr_rows;

	for(i = 0; sch && i < n; i++)	/* what is shown: unknown, all of it sent */
		sch[i] = (cell_t)-1;

	for(y = 0; y < scr_rows; y++) {
		lo[y] = 0;
		hi[y] = (short)(full - 1);
	}
}

void
scr_viewport(int x, int w)
{
	if(x < 0)
		x = 0;
	if(x > full)
		x = full;
	if(w > full - x)
		w = full - x;
	ox = x;
	scr_cols = w > 0 ? w : 0;
}

void
scr_viewport_end(void)
{
	ox = 0;
	scr_cols = full;
}

int
scr_viewport_x(void)
{
	return ox;
}

/* the columns x1 to x2 of row y changed */
static void
changed(int x1, int x2, int y)
{
	if(x1 < lo[y])
		lo[y] = (short)x1;
	if(x2 > hi[y])
		hi[y] = (short)x2;
}

void
scr_scroll(int x1, int x2, int y1, int y2, int k)
{
	int y, n = x2 - x1 + 1, from, to, step;

	if(k == 0 || y2 - y1 + 1 <= (k < 0 ? -k : k))
		return;
	x1 += ox;
	x2 += ox;
	/* row by row, columns x1 to x2 (the scrollbar past them stays) */
	from = k > 0 ? y1 : y2;
	to = k > 0 ? y2 - k + 1 : y1 - k - 1;
	step = k > 0 ? 1 : -1;
	for(y = from; y != to; y += step) {
		memmove(ROW(y) + x1, ROW(y + k) + x1, (size_t)n * sizeof(cell_t));
		memmove(at + rowoff[y] + x1, at + rowoff[y + k] + x1, (size_t)n * sizeof(attr_t));
		memmove(input + rowoff[y] + x1, input + rowoff[y + k] + x1, (size_t)n);
	}
	for(y = y1; y <= y2; y++) {	/* changed(x1, x2, y), not called */
		if(lo[y] > x1)
			lo[y] = (short)x1;
		if(hi[y] < x2)
			hi[y] = (short)x2;
	}
}

static void
set(size_t i, int x, int y, cell_t c, int a)
{
	input[i] = 0;	/* drawn over: what it is now says */
	if(ch[i] == c && at[i] == a)
		return;
	ch[i] = c;
	at[i] = (attr_t)a;
	changed(x, x, y);
}


void
scr_put(int x, int y, rune c, int a)
{
	rune v = c;

	if((unsigned)x >= (unsigned)scr_cols || (unsigned)y >= (unsigned)scr_rows)
		return;
	if(v < ' ' && v >= G_LAST)
		v = G_CONTROL;
	int X = x + ox;		/* the column on the whole screen */
	size_t i = rowoff[y] + X;

	if(ch[i] == CELL_WIDE && X > 0 && v != CELL_WIDE)
		set(i - 1, X - 1, y, ' ', at[i - 1]);	/* half of a wide one: it goes */
	if(X + 1 < full && ch[i + 1] == CELL_WIDE)
		set(i + 1, X + 1, y, ' ', at[i + 1]);
	if(cwidth(v) == 2) {
		if(x + 1 >= scr_cols)
			v = ' ';
		else {
			if(X + 2 < full && ch[i + 2] == CELL_WIDE)
				set(i + 2, X + 2, y, ' ', at[i + 2]);
			set(i + 1, X + 1, y, CELL_WIDE, a);
		}
	}
	set(i, X, y, (cell_t)v, a);
}

/* the next character of s, and its bytes */

int
scr_ntext(int x, int y, const char *s, int n, int a, int lim)
{
	int i = 0, len, w, cx = x;
	rune c;

	while(i < n) {
		c = utf8_decode(s + i, n - i, &len);
		w = cwidth(c);
		if(cx + w > lim)
			break;
		if(w)
			scr_put(cx, y, c, a);
		cx += w;
		i += len;
	}
	return cx;
}

int
scr_text(int x, int y, const char *s, int a, int lim)
{
	return scr_ntext(x, y, s, (int)strlen(s), a, lim);
}


void
scr_fill(int x1, int y1, int x2, int y2, rune c, int a)
{
	int x, y, any, xa = x1 < 0 ? 0 : x1, xb = x2 >= scr_cols ? scr_cols - 1 : x2;
	cell_t v = c < ' ' && c >= G_LAST ? G_CONTROL : (cell_t)c, *q;
	attr_t *r;

	if(cwidth(c) != 1) {
		for(y = y1; y <= y2; y++)
			for(x = x1; x <= x2; x++)
				scr_put(x, y, c, a);
		return;
	}
	if(xa > xb)
		return;
	xa += ox;		/* the columns on the whole screen */
	xb += ox;
	for(y = y1 < 0 ? 0 : y1; y <= y2 && y < scr_rows; y++) {
		int b = xb;

		memset(input + rowoff[y] + xa, 0, (size_t)(xb - xa + 1));
		q = ch + rowoff[y] + xa;
		r = at + rowoff[y] + xa;
		for(x = xa, any = 0; x <= b; x++, q++, r++)
			if(*q != v || *r != a) {
				if(*q == CELL_WIDE && x > 0 && x == xa)
					q[-1] = ' ', changed(x - 1, x - 1, y);
				*q = v;
				*r = (attr_t)a;
				any = 1;
			}
		if(b + 1 < full && *q == CELL_WIDE)
			*q = ' ', any = 1, b++;
		if(any)
			changed(xa, b, y);
	}
}

void
scr_frame(int x1, int y1, int x2, int y2, int a)
{
	int x, y;

	for(x = x1 + 1; x < x2; x++) {
		scr_put(x, y1, G_H, a);
		scr_put(x, y2, G_H, a);
	}
	for(y = y1 + 1; y < y2; y++) {
		scr_put(x1, y, G_V, a);
		scr_put(x2, y, G_V, a);
	}
	scr_put(x1, y1, G_TL, a);
	scr_put(x2, y1, G_TR, a);
	scr_put(x1, y2, G_BL, a);
	scr_put(x2, y2, G_BR, a);
}

void
scr_attr(int x1, int y1, int x2, int y2, int keep, int add)
{
	int x, y;
	size_t i;

	for(y = y1 < 0 ? 0 : y1; y <= y2 && y < scr_rows; y++)
		for(x = x1 < 0 ? 0 : x1; x <= x2 && x < scr_cols; x++) {
			i = rowoff[y] + x + ox;
			set(i, x + ox, y, ch[i], (at[i] & keep) | add);
		}
}

void
scr_input(int x1, int y1, int x2, int y2)
{
	int y;

	if(x1 < 0)
		x1 = 0;
	if(x2 >= scr_cols)
		x2 = scr_cols - 1;
	if(y1 < 0)
		y1 = 0;
	if(y2 >= scr_rows)
		y2 = scr_rows - 1;
	if(x1 > x2)
		return;
	for(y = y1; y <= y2; y++)
		memset(input + rowoff[y] + x1 + ox, 1, (size_t)(x2 - x1 + 1));
}

void
scr_pointer(int x, int y)
{
	px = x;
	py = y;
	if((unsigned)x < (unsigned)full && (unsigned)y < (unsigned)scr_rows)
		term_pointer(input[rowoff[y] + x]);
}

void
scr_flush(void)
{
	int y, x;
	size_t i;

	for(y = 0; y < scr_rows; y++) {
		int a, b, e;

		if(lo[y] > hi[y])
			continue;
		i = rowoff[y];
		/* the runs of cells that differ from what is shown (a few the
		   same between two: one run, as moving there costs as much) */
		for(x = lo[y]; x <= hi[y]; ) {
			if(ch[i + x] == sch[i + x] && at[i + x] == sat[i + x]) {
				x++;
				continue;
			}
			a = x;
			for(e = b = x; e <= hi[y] && e - b <= 6; e++)
				if(ch[i + e] != sch[i + e] || at[i + e] != sat[i + e])
					b = e;
			if(ch[i + a] == CELL_WIDE && a > 0)
				a--;	/* from the character itself */
			if(b + 1 < full && ch[i + b + 1] == CELL_WIDE)
				b++;	/* a wide one whole */
			term_write(a, y, ch + i + a, at + i + a, b - a + 1);
			memcpy(sch + i + a, ch + i + a, (size_t)(b - a + 1) * sizeof(cell_t));
			memcpy(sat + i + a, at + i + a, (size_t)(b - a + 1) * sizeof(attr_t));
			x = b + 1;
		}
		lo[y] = (short)full;
		hi[y] = -1;
	}
	if(px >= 0)	/* what is under the mouse may have changed */
		scr_pointer(px, py);
	/* sent with the cursor (term_cursor): one frame */
}
