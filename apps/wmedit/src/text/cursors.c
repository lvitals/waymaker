/* More cursors than the document's own: each with its selection, kept in
 * the order of the text; a move or an edit is done at each of them, the
 * edits of all one undo. */
#include <stdlib.h>
#include <string.h>
#include "text.h"
#include "../core/mem.h"

#define _(text)	text_tr(text)

int mc_active = -1;	/* the cursor moving now (-1: none) */
char mc_batch;		/* the edits of all the cursors: one undo */

static pos_t
mlo(const struct mcur *m)
{
	return m->anchor != POS_NONE && m->anchor < m->cur ? m->anchor : m->cur;
}

static pos_t
mhi(const struct mcur *m)
{
	return m->anchor != POS_NONE && m->anchor > m->cur ? m->anchor : m->cur;
}

static int
mc_order(const void *a, const void *b)
{
	pos_t x = mlo(a), y = mlo(b);

	return x < y ? -1 : x > y;
}

static int
mc_room(int n)
{
	struct mcur *p;
	int cap;

	if(n <= D->mccap)
		return 1;
	cap = D->mccap ? D->mccap * 2 : 16;
	while(cap < n)
		cap *= 2;
	if((p = realloc(D->mc, (size_t)cap * sizeof *p)) == 0) {
		error(_("Out of memory"), 0);
		return 0;
	}
	D->mc = p;
	D->mccap = cap;
	return 1;
}

void
mc_clear(void)
{
	if(docs == 0 || D->nmc == 0)
		return;
	D->nmc = 0;
	rows_stale = 1;
	face_again();
}

/* the document's cursor among the others, marked: all in order */
static int
mc_gather(void)
{
	struct mcur *m;

	if(!mc_room(D->nmc + 1))
		return 0;
	m = &D->mc[D->nmc++];
	m->cur = D->cur;
	m->anchor = D->anchor;
	m->pref = D->pref;
	m->prim = 1;
	qsort(D->mc, (size_t)D->nmc, sizeof *D->mc, mc_order);
	return 1;
}

/* the cursors that meet made one; the document's taken out of them */
static void
mc_scatter(void)
{
	struct mcur *m = D->mc, *o;
	int i, n = 0;

	qsort(m, (size_t)D->nmc, sizeof *m, mc_order);
	for(i = 0; i < D->nmc; i++) {
		if(m[i].anchor == m[i].cur)
			m[i].anchor = POS_NONE;
		o = n ? &m[n - 1] : 0;
		if(o && (mlo(&m[i]) < mhi(o) || mlo(&m[i]) == mlo(o) ||
		    (mlo(&m[i]) == mhi(o) && m[i].anchor == POS_NONE && o->anchor == POS_NONE))) {
			if(mhi(&m[i]) > mhi(o)) {	/* one, as wide as both */
				if(o->anchor == POS_NONE || o->cur > o->anchor)
					o->cur = mhi(&m[i]);
				else
					o->anchor = mhi(&m[i]);
			}
			o->prim |= m[i].prim;
			continue;
		}
		m[n++] = m[i];
	}
	for(i = 0; i < n && !m[i].prim; i++)
		;
	if(i == n)
		i = n - 1;
	D->cur = m[i].cur;
	D->anchor = m[i].anchor;
	D->pref = m[i].pref;
	memmove(m + i, m + i + 1, (size_t)(n - i - 1) * sizeof *m);
	D->nmc = n - 1;
	for(i = 0; i < D->nmc; i++)
		D->mc[i].prim = 0;
}

/* op at each cursor, in the order of the text (i: its place in it) */
void
mc_each(void (*op)(int i, const void *arg), const void *arg, int edits)
{
	int i, prim = 0;

	if(!mc_gather())
		return;
	if(edits)
		buf_begin();
	mc_batch = (char)edits;
	for(i = 0; i < D->nmc; i++) {
		mc_active = i;
		D->cur = D->mc[i].cur;
		D->anchor = D->mc[i].anchor;
		D->pref = D->mc[i].pref;
		op(i, arg);
		D->mc[i].cur = D->cur;
		D->mc[i].anchor = D->anchor;
		D->mc[i].pref = D->pref;
		prim |= D->mc[i].prim;
	}
	mc_active = -1;
	mc_batch = 0;
	(void)prim;
	mc_scatter();
	B->merge = 0;
	rows_stale = 1;
	cursor_visible();
}

/* one cursor more, where the document's is; that one to [a, b) */
static void
mc_add(pos_t anchor, pos_t cur)
{
	struct mcur *m;

	if(!mc_room(D->nmc + 1))
		return;
	m = &D->mc[D->nmc++];
	m->cur = D->cur;
	m->anchor = D->anchor;
	m->pref = D->pref;
	m->prim = 0;
	D->anchor = anchor;
	D->cur = cur;
	D->pref = -1;
	if(!mc_gather())
		return;
	mc_scatter();
	rows_stale = 1;
	face_again();
	cursor_visible();
}

void
mc_next(void)
{
	pos_t a, at, n;
	char *s;
	int i;

	if(docs == 0)
		return;
	if(!has_sel()) {	/* the word at the cursor, selected first */
		a = buf_word(buf_next(D->cur), -1);
		if(a > D->cur)
			a = D->cur;
		if(buf_word(a, 1) > a && isword(BCH(a))) {
			D->anchor = a;
			D->cur = buf_word(a, 1);
			while(D->cur > a && !isword(BCH(D->cur - 1)))
				D->cur--;
			cursor_visible();
		}
		return;
	}
	if((s = sel_text()) == 0)
		return;
	n = sel_end() - sel_begin();
	if(strlen(s) == (size_t)n && buf_find(sel_end(), s, FIND_CASE, &at)) {
		for(i = 0; i < D->nmc && !(mlo(&D->mc[i]) == at && mhi(&D->mc[i]) == at + n); i++)
			;
		if(i == D->nmc && at != sel_begin())	/* not one already */
			mc_add(at, at + n);
	}
	mem_free(s);
}

void
mc_vertical(int dir)
{
	pos_t rs, r;
	long col;

	if(docs == 0)
		return;
	rs = row_start(D->cur);
	col = D->pref >= 0 ? D->pref : col_of(rs, D->cur);
	r = dir < 0 ? row_prev(rs) : row_next(rs);
	if(r == POS_NONE)
		return;
	mc_add(POS_NONE, at_col(r, col));
	D->pref = col;
}

/* Alt+Click: a cursor at p, or none there if there was one */
void
mc_toggle(pos_t p)
{
	int i;

	for(i = 0; i < D->nmc; i++)
		if(D->mc[i].cur == p) {
			memmove(D->mc + i, D->mc + i + 1, (size_t)(D->nmc - i - 1) * sizeof *D->mc);
			D->nmc--;
			rows_stale = 1;
			return;
		}
	if(p == D->cur && D->nmc) {	/* the document's: the last other takes it */
		D->nmc--;
		D->cur = D->mc[D->nmc].cur;
		D->anchor = D->mc[D->nmc].anchor;
		D->pref = -1;
		rows_stale = 1;
		return;
	}
	mc_add(POS_NONE, p);
}

/* the cursor at i (2), or i in the selection of another (1), or none */
int
mc_at(pos_t i)
{
	int lo = 0, hi = D->nmc - 1, mid;
	const struct mcur *m;

	while(lo <= hi) {	/* the last that starts at i or before */
		mid = (lo + hi) / 2;
		if(mlo(&D->mc[mid]) <= i)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	if(hi < 0)
		return 0;
	m = &D->mc[hi];
	if(m->cur == i)
		return 2;
	return i < mhi(m) ? 1 : 0;
}

/* copy (cut): the selections of all the cursors, a line each */
static void
op_text(int i, const void *arg)
{
	char **out = (char **)((void **)arg)[0];
	pos_t *n = (pos_t *)((void **)arg)[1];

	if(i > 0)
		(*out)[(*n)++] = '\n';
	if(has_sel()) {
		buf_copy(sel_begin(), sel_end() - sel_begin(), *out + *n);
		*n += sel_end() - sel_begin();
	}
}

static void
op_delete(int i, const void *arg)
{
	(void)i;
	(void)arg;
	if(has_sel())
		delete_range(sel_begin(), sel_end());
}

int
mc_cut(int cut)
{
	pos_t total = 0, n = 0;
	char *s;
	void *args[2];
	int i, any = has_sel();

	for(i = 0; i < D->nmc; i++) {
		total += mhi(&D->mc[i]) - mlo(&D->mc[i]) + 1;
		any |= D->mc[i].anchor != POS_NONE && D->mc[i].anchor != D->mc[i].cur;
	}
	if(!any)
		return 0;	/* no selection: as with one cursor */
	total += sel_end() - sel_begin() + 1;
	if((s = mem_alloc(total)) == 0) {
		error(_("Out of memory"), 0);
		return 1;
	}
	args[0] = &s;
	args[1] = &n;
	mc_each(op_text, args, 0);
	clip_set(s, n, 0);
	mem_free(s);
	if(cut)
		mc_each(op_delete, 0, 1);
	return 1;
}

/* paste: a line of the clipboard to each cursor, when it has as many;
   else all of it to each */
static void
op_paste(int i, const void *arg)
{
	const char *p = clip, *e = clip + cliplen, *q;
	int lines = *(const int *)arg, k;

	if(lines) {
		for(k = 0; k < i && p < e; k++) {
			while(p < e && *p != '\n')
				p++;
			p += p < e;
		}
		for(q = p; q < e && *q != '\n'; q++)
			;
		write_text(p, (pos_t)(q - p), 0);
	} else
		write_text(clip, cliplen, 0);
}

void
mc_paste(void)
{
	pos_t i, parts = 1;
	int lines;

	for(i = 0; i < cliplen; i++)
		if(clip[i] == '\n' && i + 1 < cliplen)
			parts++;
	lines = parts == (pos_t)D->nmc + 1;
	mc_each(op_paste, &lines, 1);
}
