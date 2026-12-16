/* Two texts compared a line at a time (E. Myers, "An O(ND) Difference
 * Algorithm and Its Variations", 1986): the lines both have kept in
 * order, the others removed from the first or added in the second.  The
 * lines the two start and end with set apart first; when the rest takes
 * more than DIFF_MAX edits it is all said changed.  The rows: a line of
 * each beside the other, a gap where one has none. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "project.h"

#define DIFF_MAX	3000	/* the most edits looked for */

/* the lines of a text: where each starts, how long (its newline, a \r
 * before it, not counted) */
static int
split(struct diff_text *t)
{
	size_t i, start = 0;
	int n = 0, cap = 0;

	t->nlines = 0;
	t->start = 0;
	t->len = 0;
	t->hash = 0;
	for(i = 0; i <= t->n; i++) {
		if(i < t->n && t->s[i] != '\n')
			continue;
		if(i == t->n && start == i && n > 0)	/* a newline at the end: no line after it */
			break;
		if(i == t->n && t->n == 0)
			break;
		if(n == cap) {
			size_t *s, *l;
			unsigned *h;

			cap = cap ? cap * 2 : 256;
			s = realloc(t->start, (size_t)cap * sizeof *s);
			if(s)
				t->start = s;
			l = realloc(t->len, (size_t)cap * sizeof *l);
			if(l)
				t->len = l;
			h = realloc(t->hash, (size_t)cap * sizeof *h);
			if(h)
				t->hash = h;
			if(s == 0 || l == 0 || h == 0)
				return 0;
		}
		t->start[n] = start;
		t->len[n] = i - start;
		if(t->len[n] > 0 && t->s[i - 1] == '\r')
			t->len[n]--;
		{
			unsigned h = 2166136261u;
			size_t k;

			for(k = 0; k < t->len[n]; k++)
				h = (h ^ (unsigned char)t->s[start + k]) * 16777619u;
			t->hash[n] = h;
		}
		n++;
		start = i + 1;
	}
	t->nlines = n;
	return 1;
}

static int
same(const struct diff_text *a, int i, const struct diff_text *b, int j)
{
	return a->hash[i] == b->hash[j] && a->len[i] == b->len[j] &&
	       memcmp(a->s + a->start[i], b->s + b->start[j], a->len[i]) == 0;
}

static int
add_row(struct diff *d, int a, int b, int changed)
{
	if(d->nrows == d->cap) {
		int cap = d->cap ? d->cap * 2 : 256;
		struct diff_row *r = realloc(d->row, (size_t)cap * sizeof *r);

		if(r == 0)
			return 0;
		d->row = r;
		d->cap = cap;
	}
	d->row[d->nrows].a = a;
	d->row[d->nrows].b = b;
	d->row[d->nrows].changed = (char)changed;
	d->nrows++;
	if(changed && (d->nrows == 1 || !d->row[d->nrows - 2].changed))
		d->nchanges++;
	return 1;
}

/* the lines of a[lo..ahi) and b[blo..bhi) marked: del[i] removed from a,
 * ins[j] added in b; 0 if it took too many edits (all of them marked) */
static int
myers(const struct diff_text *a, int alo, int ahi, const struct diff_text *b, int blo, int bhi,
      char *del, char *ins)
{
	int n = ahi - alo, m = bhi - blo, max = n + m, d, k, x, y, found = -1;
	int *v, **trace;

	if(max > DIFF_MAX)
		max = DIFF_MAX;
	v = malloc((size_t)(2 * max + 3) * sizeof *v);
	trace = calloc((size_t)max + 1, sizeof *trace);
	if(v == 0 || trace == 0)
		goto fail;
	v += max + 1;
	v[1] = 0;
	for(d = 0; d <= max && found < 0; d++) {
		for(k = -d; k <= d; k += 2) {
			if(k == -d || (k != d && v[k - 1] < v[k + 1]))
				x = v[k + 1];
			else
				x = v[k - 1] + 1;
			y = x - k;
			while(x < n && y < m && same(a, alo + x, b, blo + y))
				x++, y++;
			v[k] = x;
			if(x >= n && y >= m)
				found = d;
		}
		if((trace[d] = malloc((size_t)(2 * d + 1) * sizeof **trace)) == 0)
			goto fail;
		memcpy(trace[d], v - d, (size_t)(2 * d + 1) * sizeof **trace);
	}
	if(found < 0)
		goto fail;
	x = n;
	y = m;
	for(d = found; d > 0; d--) {	/* back from the end: each edit */
		int *pv = trace[d - 1] + (d - 1), pk, px, py;

		k = x - y;
		pk = (k == -d || (k != d && pv[k - 1] < pv[k + 1])) ? k + 1 : k - 1;
		px = pv[pk];
		py = px - pk;
		if(pk == k + 1)
			ins[blo + py] = 1;	/* down: a line of b */
		else
			del[alo + px] = 1;	/* right: a line of a */
		x = px;
		y = py;
	}
	for(d = 0; d <= max; d++)
		free(trace[d]);
	free(trace);
	free(v - (max + 1));
	return 1;
fail:
	if(trace)
		for(d = 0; d <= max; d++)
			free(trace[d]);
	free(trace);
	if(v)
		free(v - (max + 1));
	memset(del + alo, 1, (size_t)n);
	memset(ins + blo, 1, (size_t)m);
	return 0;
}

int
diff_make(struct diff *d, const char *as, size_t an, const char *bs, size_t bn)
{
	struct diff_text *a = &d->a, *b = &d->b;
	char *del = 0, *ins = 0;
	int pre = 0, ahi, bhi, i, j, ok = 0;

	memset(d, 0, sizeof *d);
	a->s = as;
	a->n = an;
	b->s = bs;
	b->n = bn;
	if(!split(a) || !split(b))
		goto out;
	del = calloc((size_t)a->nlines + 1, 1);
	ins = calloc((size_t)b->nlines + 1, 1);
	if(del == 0 || ins == 0)
		goto out;
	while(pre < a->nlines && pre < b->nlines && same(a, pre, b, pre))
		pre++;
	ahi = a->nlines;
	bhi = b->nlines;
	while(ahi > pre && bhi > pre && same(a, ahi - 1, b, bhi - 1))
		ahi--, bhi--;
	d->whole = !myers(a, pre, ahi, b, pre, bhi, del, ins);
	for(i = j = 0; i < a->nlines || j < b->nlines; ) {
		int na = 0, nb = 0, r;

		if(i < a->nlines && j < b->nlines && !del[i] && !ins[j]) {
			if(!add_row(d, i++, j++, 0))
				goto out;
			continue;
		}
		while(i + na < a->nlines && del[i + na])	/* a change: removed beside added */
			na++;
		while(j + nb < b->nlines && ins[j + nb])
			nb++;
		if(na == 0 && nb == 0)	/* not to be: the rest of one side */
			na = a->nlines - i, nb = b->nlines - j;
		for(r = 0; r < na || r < nb; r++)
			if(!add_row(d, r < na ? i + r : -1, r < nb ? j + r : -1, 1))
				goto out;
		i += na;
		j += nb;
	}
	ok = 1;
out:
	free(del);
	free(ins);
	if(!ok)
		diff_free(d);
	return ok;
}

void
diff_free(struct diff *d)
{
	free(d->a.start);
	free(d->a.len);
	free(d->a.hash);
	free(d->b.start);
	free(d->b.len);
	free(d->b.hash);
	free(d->row);
	memset(d, 0, sizeof *d);
}
