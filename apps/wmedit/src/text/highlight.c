/* The syntax of the rows shown: the state at the start of each line of
 * the view, from a window of the text before the top (what is before it is
 * not read), and the classes of the bytes of a line. */
#include <stdlib.h>
#include "text.h"

#define ROWS_MAX	256	/* the most rows a view has their states of */
#define LEX_BACK	((pos_t)65536)	/* lexed before the top, for its state */
#define LEX_MAX		((pos_t)65536)	/* the most of a line lexed at once */
static char hl;			/* the rows shown are highlighted */
static struct {			/* the state at the start of each line shown */
	pos_t ls[ROWS_MAX + 2];
	int st[ROWS_MAX + 2], n;
	struct buf *b;
	pos_t top;
	unsigned gen;
	int lang, h;
} hls;
static struct {			/* the classes of the bytes of one line */
	char *text;
	unsigned char *cls;
	size_t cap;
	pos_t a, b, ls;
	struct buf *buf;
	unsigned gen;
	int lang, st;
} lx;

/* the bytes [a, b) of a line lexed from state st (their classes in lx
 * if keep): the state after them */
static int
lex(pos_t a, pos_t b, int st, int keep)
{
	size_t n = (size_t)(b - a);
	char *t;
	unsigned char *c;

	if(n > lx.cap) {
		if((t = realloc(lx.text, n)) == 0)
			return st;
		lx.text = t;
		if((c = realloc(lx.cls, n)) == 0)
			return st;
		lx.cls = c;
		lx.cap = n;
	}
	buf_copy(a, (pos_t)n, lx.text);
	st = syn_line(D->lang, lx.text, (int)n, st, keep ? lx.cls : 0);
	if(keep) {
		lx.a = a;
		lx.b = b;
	}
	return st;
}

/* the state at the start of the line from ls, lexing on from there */
static int
lex_line_state(pos_t ls, int st)
{
	pos_t e = buf_lineend_near(ls, LEX_MAX);

	return lex(ls, e == POS_NONE ? ls + LEX_MAX : e, st, 0);
}

/* the states of the lines shown, from a window of text before the top:
 * what is before it is not read (a comment open since then is not seen) */
int
hl_prepare(int h)
{
	pos_t ls, a, len = buf_len();
	int st = 0, k;

	hl = D->syntax && syn_has(D->lang);
	if(!hl || (hls.b == B && hls.top == D->top && hls.gen == edit_gen &&
	   hls.lang == D->lang && hls.h == h))
		return hl;
	hls.b = B;
	hls.top = D->top;
	hls.gen = edit_gen;
	hls.lang = D->lang;
	hls.h = h;
	lx.buf = 0;
	ls = buf_linestart(D->top);
	a = ls > LEX_BACK ? buf_linestart(ls - LEX_BACK) : 0;
	if(ls - a > 2 * LEX_BACK)
		a = ls;
	while(a < ls) {
		st = lex_line_state(a, st);
		a = buf_lineend(a) + 1;
	}
	for(k = 0; k <= h && k < ROWS_MAX + 1; k++) {
		hls.ls[k] = ls;
		hls.st[k] = st;
		if(ls >= len)
			break;
		st = lex_line_state(ls, st);
		if((a = line_end_shown(ls)) == POS_NONE)
			break;	/* a long line: the rows after it not shown yet */
		ls = a + 1;
	}
	hls.n = k + 1;
	return 1;
}

/* the state at the start of the line of row rs */
int
hl_state(pos_t rs)
{
	pos_t ls;
	int k;

	if(!hl || rs == POS_NONE)
		return -1;
	ls = buf_linestart(rs);
	for(k = 0; k < hls.n; k++)
		if(hls.ls[k] == ls)
			return hls.st[k];
	return 0;
}

/* the classes of the line from ls (state st) around byte i: in lx */
void
hl_line(pos_t ls, int st, pos_t i)
{
	pos_t e, a;

	if(lx.buf == B && lx.gen == edit_gen && lx.lang == D->lang && lx.ls == ls &&
	   lx.st == st && i >= lx.a && (i < lx.b || lx.b == lx.a))
		return;
	e = buf_lineend_near(ls, LEX_MAX);
	a = ls;
	if(e == POS_NONE) {	/* a long line: a window of it (its end not read) */
		a = i - ls > 4096 ? i - 4096 : ls;
		if((e = buf_lineend_near(a, LEX_MAX)) == POS_NONE)
			e = a + LEX_MAX;
	}
	lex(a, e, st, 1);
	lx.buf = B;
	lx.gen = edit_gen;
	lx.lang = D->lang;
	lx.ls = ls;
	lx.st = st;
}

int
hl_class(pos_t i)
{
	return hl && i >= lx.a && i < lx.b ? lx.cls[i - lx.a] : HL_TEXT;
}
