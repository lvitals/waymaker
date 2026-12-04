/* The blocks of the text: the bracket or the block at the cursor and its
 * match, Go to Matching Bracket, Expand and Shrink Selection, and how deep
 * the indent guides of a line go. */
#include <stdlib.h>
#include <string.h>
#include "text.h"
#include "../lang/syntax.h"

/* the columns of the blanks the line from ls starts with; *blank: it has
 * nothing else */
static int
indent_cols(pos_t ls, int *blank)
{
	pos_t i, len = buf_len();
	int col = 0, c;

	for(i = ls; i < len && col < 4096; i++) {
		c = BCH(i);
		if(c == ' ')
			col++;
		else if(c == '\t')
			col += B->tabsize - col % B->tabsize;
		else
			break;
	}
	*blank = i >= len || BCH(i) == '\n' || BCH(i) == '\r';
	return col;
}

/* how deep the guides of the line from ls go: its indentation, or (a
 * blank line in a block) that of the lines around it, the lesser */
int
guide_cols(pos_t ls)
{
	pos_t p, len = buf_len();
	int blank, ind = indent_cols(ls, &blank), k, prev = 0, next = 0;

	if(!blank)
		return ind;
	for(p = ls, k = 0; p > 0 && k < 64; k++) {
		p = buf_linestart(p - 1);
		ind = indent_cols(p, &blank);
		if(!blank) {
			prev = ind;
			break;
		}
	}
	for(p = ls, k = 0; k < 64; k++) {
		p = buf_lineend(p);
		if(p >= len)
			break;
		ind = indent_cols(++p, &blank);
		if(!blank) {
			next = ind;
			break;
		}
	}
	return prev < next ? prev : next;
}

/* --- the block at the cursor: where it starts and ends ------------------- */

/* A bracket, or what opens or closes a block in the language (its blocks
 * in langs.c: if ... fi, function ... end, #if ... #endif), at the cursor:
 * it and its match are shown.  The text around the cursor is lexed, so
 * that a keyword is one (not in a string or a comment) and a bracket
 * matches one of its own kind of text (code with code, a string's with
 * its string's). */
#define MATCH_SPAN	((pos_t)65536)	/* looked at on each side */
static struct {
	pos_t a, alen, b, blen;		/* the two, or a POS_NONE */
	struct buf *buf;
	pos_t cur;
	unsigned gen;
	int lang;
	pos_t len;
} bm = { POS_NONE, 0, POS_NONE, 0, 0, POS_NONE, 0, -1, 0 };

struct mdef {	char kind;			/* k, o, p */
	const char *open, *close;
};
struct mtok {
	pos_t at;
	int len, def;
	char open, cls;
};

static int
mword(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
	    c == '_' || c >= 0x80;
}

static int
msame(const char *p, const char *s, int n, int nocase)
{
	int i;

	for(i = 0; i < n; i++)
		if(nocase ? ((p[i] | 32) != (s[i] | 32) || !p[i]) : p[i] != s[i])
			return 0;
	return 1;
}

void
match_update(void)
{
	static char *text;
	static unsigned char *cls;
	static struct mtok *tk;
	static size_t cap, tkcap;
	struct mdef defs[80];
	const struct syn *sy = syns[D->lang < nsyns ? D->lang : 0];
	const char *const *b;
	pos_t lo, hi, len = buf_len(), n, i, ls, e;
	int nd = 0, ntk = 0, k, j, d, st, nocase = (sy->flags & F_NOCASE) != 0, me = -1, wl, lex;
	struct mtok *t, *u;
	char *nt;
	unsigned char *nc;
	struct mtok *ntkp;

	if(bm.buf == B && bm.cur == D->cur && bm.gen == edit_gen && bm.lang == D->lang &&
	   bm.len == len)
		return;
	bm.buf = B;
	bm.len = len;
	bm.cur = D->cur;
	bm.gen = edit_gen;
	bm.lang = D->lang;
	bm.a = bm.b = POS_NONE;
	/* what opens and closes: the language's, and the brackets */
	for(b = sy->blocks; b && b[0] && nd < 70; b += 3, nd++) {
		defs[nd].kind = b[0][0];
		defs[nd].open = b[1];
		defs[nd].close = b[2];
	}
	for(k = 0; k < 3; k++) {
		static const char *const br[3][2] = { { "(", ")" }, { "[", "]" }, { "{", "}" } };

		for(j = 0; j < nd && !(defs[j].kind == 'o' && strcmp(defs[j].open, br[k][0]) == 0); j++)
			;
		if(j == nd) {
			defs[nd].kind = 'o';
			defs[nd].open = br[k][0];
			defs[nd++].close = br[k][1];
		}
	}
	/* the text around the cursor, lexed from a line start (state 0) */
	lo = D->cur > MATCH_SPAN ? D->cur - MATCH_SPAN : 0;
	hi = len - D->cur > MATCH_SPAN ? D->cur + MATCH_SPAN : len;
	/* to the starts and ends of their lines, unless a line is long: then
	 * the window alone (a line of gigabytes is not read whole) */
	if(lo > 0 && (e = buf_linestart_near(lo, MATCH_SPAN)) != POS_NONE)
		lo = e;
	if(hi < len && (e = buf_lineend_near(hi, MATCH_SPAN)) != POS_NONE) {
		hi = e;
		if(hi < len)
			hi++;
	}
	n = hi - lo;
	if(n == 0)
		return;
	if(n > cap) {
		if((nt = realloc(text, n)) == 0)
			return;
		text = nt;
		if((nc = realloc(cls, n)) == 0)
			return;
		cls = nc;
		cap = n;
	}
	buf_copy(lo, n, text);
	lex = syn_has(D->lang);
	for(i = 0, st = 0; i < n; i = ls) {
		for(ls = i; ls < n && text[ls] != '\n'; ls++)
			;
		if(lex)
			st = syn_line(D->lang, text + i, (int)(ls - i), st, cls + i);
		else
			memset(cls + i, HL_TEXT, ls - i);
		if(ls < n)
			cls[ls++] = HL_TEXT;
	}
	/* the tokens of the blocks, in order */
	for(i = 0; i < n; i++) {
		int at_word = mword((unsigned char)text[i]) && (i == 0 || !mword((unsigned char)text[i - 1]));

		for(wl = 0; at_word && i + wl < n && mword((unsigned char)text[i + wl]); wl++)
			;
		for(k = 0; k < nd; k++) {
			for(j = 0; j < 2; j++) {
				const char *w = j ? defs[k].close : defs[k].open;
				int wn = (int)strlen(w);

				if(i + wn > n || !msame(text + i, w, wn, nocase))
					continue;
				if(defs[k].kind == 'k' && (!at_word || wl != wn ||
				    (lex && cls[i] != HL_KEYWORD)))
					continue;
				if(defs[k].kind == 'p' && (i + wn < n && mword((unsigned char)text[i + wn])))
					continue;	/* #if, not #ifdef */
				if(defs[k].kind == 'p' && lex && cls[i] != HL_PREPROC)
					continue;
				if(defs[k].kind == 'o' && lex && (cls[i] == HL_KEYWORD || cls[i] == HL_TYPE))
					continue;
				break;
			}
			if(j < 2)
				break;
		}
		if(k == nd)
			continue;
		if((size_t)ntk == tkcap) {
			tkcap = tkcap ? tkcap * 2 : 1024;
			if((ntkp = realloc(tk, tkcap * sizeof *tk)) == 0)
				return;
			tk = ntkp;
		}
		t = &tk[ntk];
		t->at = lo + i;
		t->len = (int)strlen(j ? defs[k].close : defs[k].open);
		t->def = k;
		t->open = j == 0;
		t->cls = (char)(cls[i] == HL_STRING || cls[i] == HL_COMMENT ? cls[i] : HL_TEXT);
		if(me < 0 && D->cur >= t->at && D->cur < t->at + t->len)
			me = ntk;	/* the one at the cursor */
		ntk++;
		i += t->len - 1;
	}
	if(me < 0)	/* else the one just before it */
		for(k = 0; k < ntk; k++)
			if(tk[k].at + tk[k].len == D->cur)
				me = k;
	if(me < 0)
		return;
	/* its match: the one that closes (opens) it, the others of its kind
	   between counted */
	t = &tk[me];
	{
		const char *cl = defs[t->def].close, *op = defs[t->def].open;
		char kind = defs[t->def].kind;

		d = 1;
		for(k = t->open ? me + 1 : me - 1; k >= 0 && k < ntk; k += t->open ? 1 : -1) {
			u = &tk[k];
			if(defs[u->def].kind != kind || (kind == 'o' && u->cls != t->cls))
				continue;
			if(t->open ? (!u->open && strcmp(defs[u->def].close, cl) == 0) :
			    (u->open && strcmp(defs[u->def].close, cl) == 0))
				d--;
			else if(t->open ? (u->open && strcmp(defs[u->def].close, cl) == 0) :
			    (!u->open && strcmp(defs[u->def].close, cl) == 0))
				d++;
			if(d == 0) {
				bm.a = t->at;
				bm.alen = (pos_t)t->len;
				bm.b = u->at;
				bm.blen = (pos_t)u->len;
				return;
			}
		}
		(void)op;
	}
}

int
in_match(pos_t i)
{
	return (bm.a != POS_NONE && i >= bm.a && i < bm.a + bm.alen) ||
	    (bm.b != POS_NONE && i >= bm.b && i < bm.b + bm.blen);
}

/* Go to Matching Bracket (Ctrl+]): to the other end of the bracket or the
 * block at the cursor, as it is shown */
void
cmd_gomatch(void)
{
	if(docs == 0)
		return;
	match_update();
	if(bm.a == POS_NONE || bm.b == POS_NONE)
		return;
	jump_push();
	D->cur = bm.b;
	D->anchor = POS_NONE;
	D->pref = -1;
	cursor_visible();
}

/* Expand Selection (Shift+Alt+Right) takes the least of what holds the
 * selection: the word, the inside of the quotes, the quotes, the inside
 * of the brackets, the brackets, the line, the lines, all of the text.
 * Shrink Selection (Shift+Alt+Left) goes back the way it came. */
#define EXPANDS	64
static struct {
	struct buf *buf;
	unsigned gen;
	int n;
	pos_t anchor[EXPANDS], cur[EXPANDS];	/* the selections before */
	pos_t a, b;			/* the one made last */
} ex;

/* [a, b) holds [s1, s2) and more: the least so far, in *ba, *bb */
static void
expand_to(pos_t a, pos_t b, pos_t s1, pos_t s2, pos_t *ba, pos_t *bb)
{
	if(a <= s1 && b >= s2 && b - a > s2 - s1 && b - a < *bb - *ba) {
		*ba = a;
		*bb = b;
	}
}

static int
opener(int c)
{
	return c == '(' ? ')' : c == '[' ? ']' : c == '{' ? '}' : 0;
}

/* the bracket after o (which opens) that closes it, POS_NONE if none */
static pos_t
closer(pos_t o, pos_t hi)
{
	int c = BCH(o), e = opener(c), d = 0, ch;
	pos_t i;

	for(i = o + 1; i < hi; i++) {
		ch = BCH(i);
		if(ch == c)
			d++;
		else if(ch == e && d-- == 0)
			return i;
	}
	return POS_NONE;
}

static void
expand(pos_t *ra, pos_t *rb)
{
	const struct syn *sy = syns[D->lang < nsyns ? D->lang : 0];
	const char *quotes = sy->quotes && *sy->quotes ? sy->quotes : "\"'`";
	pos_t s1 = sel_begin(), s2 = sel_end(), len = buf_len(), ba = 0, bb = len;
	pos_t ls, le, i, q, a, b, o, c, lo, hi;
	int k, d[3], ch, cols;

	/* the word */
	for(a = s1; a > 0 && mword(BCH(a - 1)); a--)
		;
	for(b = s2; b < len && mword(BCH(b)); b++)
		;
	for(i = a; i < b && mword(BCH(i)); i++)
		;
	if(i == b && b > a)
		expand_to(a, b, s1, s2, &ba, &bb);
	/* the quotes of the line, paired from its start */
	ls = buf_linestart(s1);
	le = buf_lineend(s1);
	for(i = ls; i < le; i++) {
		ch = BCH(i);
		if(!strchr(quotes, ch) || ch == 0)
			continue;
		for(q = i + 1; q < le && BCH(q) != ch; q++)
			if(BCH(q) == '\\' && q + 1 < le)
				q++;
		if(q == le)
			break;
		expand_to(i + 1, q, s1, s2, &ba, &bb);
		expand_to(i, q + 1, s1, s2, &ba, &bb);
		i = q;
	}
	/* the brackets about it: an opener not closed before s1, and what
	   closes it after s2 */
	lo = s1 > MATCH_SPAN ? s1 - MATCH_SPAN : 0;
	hi = len - s2 > MATCH_SPAN ? s2 + MATCH_SPAN : len;
	d[0] = d[1] = d[2] = 0;
	for(o = s1; o > lo; ) {
		o--;
		ch = BCH(o);
		k = ch == '(' || ch == ')' ? 0 : ch == '[' || ch == ']' ? 1 :
		    ch == '{' || ch == '}' ? 2 : -1;
		if(k < 0)
			continue;
		if(!opener(ch)) {
			d[k]++;
			continue;
		}
		if(d[k] > 0) {
			d[k]--;
			continue;
		}
		if((c = closer(o, hi)) == POS_NONE)
			continue;
		if(c >= s2) {	/* the nearest about it: those further are more */
			expand_to(o + 1, c, s1, s2, &ba, &bb);
			expand_to(o, c + 1, s1, s2, &ba, &bb);
			break;
		}
	}
	/* the line, without its indentation; then the whole lines */
	ls = buf_linestart(s1);
	le = buf_lineend(s2 > s1 && s2 == buf_linestart(s2) ? s2 - 1 : s2);
	if(buf_linestart(s1) == buf_linestart(s2))
		expand_to(ls + indent_of(ls, 10000, &cols), le, s1, s2, &ba, &bb);
	expand_to(ls, le + (le < len), s1, s2, &ba, &bb);
	*ra = ba;
	*rb = bb;
}

void
cmd_expand(int grow)
{
	pos_t a, b;

	if(docs == 0)
		return;
	if(ex.buf != B || ex.gen != edit_gen || !has_sel() || sel_begin() != ex.a ||
	   sel_end() != ex.b)
		ex.n = 0;	/* a selection of another making: from it */
	if(!grow) {
		if(ex.n == 0) {
			D->anchor = POS_NONE;
			return;
		}
		ex.n--;
		D->anchor = ex.anchor[ex.n];
		D->cur = ex.cur[ex.n];
		ex.a = sel_begin();
		ex.b = sel_end();
	} else {
		expand(&a, &b);
		if(has_sel() && a == sel_begin() && b == sel_end())
			return;	/* all of it */
		if(ex.n == EXPANDS) {
			memmove(ex.anchor, ex.anchor + 1, (EXPANDS - 1) * sizeof ex.anchor[0]);
			memmove(ex.cur, ex.cur + 1, (EXPANDS - 1) * sizeof ex.cur[0]);
			ex.n--;
		}
		ex.anchor[ex.n] = D->anchor;
		ex.cur[ex.n++] = D->cur;
		D->anchor = a;
		D->cur = b;
		ex.a = a;
		ex.b = b;
	}
	ex.buf = B;
	ex.gen = edit_gen;
	D->pref = -1;
	cursor_visible();
}

/* nothing matched: the view does not show the matches */
void
match_forget(void)
{
	bm.a = bm.b = POS_NONE;
	bm.buf = 0;
}

void
match_get(pos_t *a, pos_t *b)
{
	*a = bm.a;
	*b = bm.b;
}
