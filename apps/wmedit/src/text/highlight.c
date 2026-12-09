/* The syntax of the rows shown: the state at the start of each line of
 * the view, and the classes of the bytes of a line.
 *
 * A state is what a line starts in: inside a comment, a string, a fenced
 * block of Markdown opened lines before.  It depends on all the text
 * before the line, so it is lexed from the start of the text, once:
 * checkpoints keep the state at a line start about every CHECK_EVERY
 * bytes, and the state of a line is lexed on from the checkpoint before
 * it.  An edit drops only the checkpoints after it (hl_cut); any other
 * change of the text (undo, a reload) all of them. */
#include <stdlib.h>
#include "text.h"

#define ROWS_MAX	256	/* the most rows a view has their states of */
#define LEX_MAX		((pos_t)65536)	/* the most of a line lexed at once */
#define CHECK_EVERY	((pos_t)16384)	/* text between two checkpoints */
static char hl;			/* the rows shown are highlighted */
static struct {			/* the states at line starts, in order */
	pos_t *ls;
	int *st, n, cap;
	struct buf *b;
	unsigned gen;
	int lang;
} ck;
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

/* the checkpoints all dropped */
static void
ck_forget(void)
{
	ck.n = 0;
	ck.b = B;
	ck.gen = edit_gen;
	ck.lang = D->lang;
}

static int
ck_add(pos_t ls, int st)
{
	if(ck.n == ck.cap) {
		int cap = ck.cap ? ck.cap * 2 : 64;
		pos_t *l = realloc(ck.ls, sizeof(pos_t) * (size_t)cap);
		int *s;

		if(l == 0)
			return 0;
		ck.ls = l;
		if((s = realloc(ck.st, sizeof(int) * (size_t)cap)) == 0)
			return 0;
		ck.st = s;
		ck.cap = cap;
	}
	ck.ls[ck.n] = ls;
	ck.st[ck.n++] = st;
	return 1;
}

void
hl_cut(pos_t off)
{
	int lo = 0, hi = ck.n, m;

	/* only checkpoints of the text as it was before this edit are cut */
	if(ck.b != B || ck.gen + 1 != edit_gen) {
		ck.b = 0;
		return;
	}
	/* a line starting at or before off has the same text before it */
	while(lo < hi) {
		m = (lo + hi) / 2;
		if(ck.ls[m] <= off)
			lo = m + 1;
		else
			hi = m;
	}
	ck.n = lo;
	ck.gen = edit_gen;
}

/* the state at the start of the line from ls: lexed on from the
 * checkpoint before it, checkpoints left on the way */
static int
state_at(pos_t ls)
{
	int lo = 0, hi, m, st;
	pos_t a;

	if(ck.b != B || ck.gen != edit_gen || ck.lang != D->lang)
		ck_forget();
	if(ck.n == 0 && !ck_add(0, 0))
		return 0;
	hi = ck.n;
	while(lo < hi) {	/* the last at or before ls */
		m = (lo + hi) / 2;
		if(ck.ls[m] <= ls)
			lo = m + 1;
		else
			hi = m;
	}
	a = ck.ls[lo - 1];
	st = ck.st[lo - 1];
	/* the lexing goes past the last checkpoint: it leaves new ones */
	if(lo == ck.n) {
		pos_t next = a + CHECK_EVERY;

		while(a < ls) {
			st = lex_line_state(a, st);
			a = buf_lineend(a) + 1;
			if(a >= next && a <= ls) {
				if(!ck_add(a, st))
					break;
				next = a + CHECK_EVERY;
			}
		}
	}
	while(a < ls) {
		st = lex_line_state(a, st);
		a = buf_lineend(a) + 1;
	}
	return st;
}

/* the states of the lines shown, the first one's from the checkpoints */
int
hl_prepare(int h)
{
	pos_t ls, a, len = buf_len();
	int st, k;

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
	st = state_at(ls);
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
