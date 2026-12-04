/* The numbers of the lines the view shows: from the top when the lines
 * before it are not counted yet, relative to the line of the cursor, or
 * none (text.h, struct numbering). */
#include <string.h>
#include "text.h"

#define NUM_BUDGET	((pos_t)4 << 20)	/* bytes counted to draw */
struct numbering nm;

static int
digits(pos_t n)
{
	char t[12];

	return udec(t, n);
}

void
numbering(void)
{
	pos_t ls = buf_linestart(D->cur), n;
	int ok;

	nm.known = (char)buf_lineno_try(D->top, NUM_BUDGET, &nm.top);
	if(!nm.known)
		nm.top = 0;
	if(ls >= D->top) {
		ok = buf_count_try(D->top, ls, NUM_BUDGET, &n);
		nm.cur = (long)(nm.top + n);
	} else {
		ok = buf_count_try(ls, D->top, NUM_BUDGET, &n);
		nm.cur = (long)nm.top - (long)n;
	}
	nm.dim = 0;
	if(!D->linenums)
		nm.mode = NUM_NONE;
	else if(!D->relnums && nm.known)
		nm.mode = NUM_ABS;
	else {
		nm.mode = ok ? NUM_REL : NUM_NONE;
		nm.dim = !D->relnums;
	}
}

/* the digits of the margin: the largest number it can show (the line of
 * the top and the rows under it); 0 without line numbers */
int
margin_digits(void)
{
	pos_t m = 0, d;

	if(!D->linenums)
		return 0;
	numbering();
	if(nm.known)
		m = nm.top + (pos_t)view_rows;
	if(nm.mode == NUM_REL) {
		d = (pos_t)(nm.cur - (long)nm.top < 0 ? (long)nm.top - nm.cur : nm.cur - (long)nm.top);
		if(d + (pos_t)view_rows > m)
			m = d + (pos_t)view_rows;
	}
	return digits(m > 99 ? m : 99);
}

int
line_number(pos_t n, char *t)
{
	long d;

	if(nm.mode == NUM_ABS)
		return udec(t, n + 1);
	if((d = (long)n - nm.cur) == 0)
		return udec(t, nm.known ? n + 1 : 0);
	return udec(t, (pos_t)(d < 0 ? -d : d));
}

#define COUNT_MAX	((pos_t)16 << 20)	/* the characters counted at most for a column */

int
cursor_place(char *out)
{
	static struct buf *cb;
	static pos_t cls, coff, ccol;
	static unsigned cgen;
	pos_t ls = buf_linestart(D->cur), line, col;
	int k = 0;

	/* the column, in characters: from where it was last on the same
	   line, if the text did not change */
	if(cb == B && cls == ls && cgen == edit_gen &&
	   (D->cur >= coff ? D->cur - coff : coff - D->cur) < D->cur - ls)
		col = D->cur >= coff ? ccol + buf_chars(coff, D->cur) : ccol - buf_chars(D->cur, coff);
	else if(D->cur - ls > COUNT_MAX)
		col = D->cur - ls;	/* far in a line of gigabytes: its bytes (not counted) */
	else
		col = buf_chars(ls, D->cur);
	cb = B;
	cls = ls;
	coff = D->cur;
	ccol = col;
	cgen = edit_gen;
	/* the line: when counted, or quick to count; else how far the count is */
	if(!D->linenums) {
		memcpy(out, "Col ", 4);
		k = 4;
	} else if(!buf_lineno_try(D->cur, (pos_t)4 << 20, &line)) {
		memcpy(out, "\xe2\x80\xa6", 3);	/* … */
		k = 3 + udec(out + 3, buf_len() ? buf_counted() / (buf_len() / 100 + 1) : 0);
		memcpy(out + k, "%:", 2);
		k += 2;
	} else {
		k = udec(out, line + 1);
		out[k++] = ':';
	}
	k += udec(out + k, col + 1);
	out[k] = 0;
	return k;
}
