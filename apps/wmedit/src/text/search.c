/* Find and replace in the active document: a text, or a regular
 * expression with its groups ($0 to $9) in the replacement. */
#include <string.h>
#include "text.h"
#include "../core/mem.h"
#include "../core/regex.h"

struct find find;

/* --- the matches: plain text, or a regular expression -------------------- */

static struct re *re;		/* the expression, compiled */
static char re_pat[FIND_MAX];
static char re_case = -1;
static pos_t groups[2 * RE_GROUPS];	/* of the last match */

/* the expression of the panel compiled (once): 0 if it is not one */
static int
re_ready(void)
{
	const char *err;

	if(re && re_case == find.mcase && strcmp(re_pat, find.needle) == 0)
		return 1;
	re_free(re);
	re = re_compile(find.needle, !find.mcase, &err);
	strcpy(re_pat, find.needle);
	re_case = find.mcase;
	return re != 0;
}

/* a word ends on each side of [a, b) */
static int
whole(pos_t a, pos_t b)
{
	return (a == 0 || !isword(BCH(a - 1)) || !isword(BCH(a))) &&
	    (b >= buf_len() || b == a || !isword(BCH(b)) || !isword(BCH(b - 1)));
}

/* a match at a: its length */
static int
match_at(pos_t a, pos_t *n)
{
	int flags = (find.mcase ? FIND_CASE : 0) | (find.wword ? FIND_WORD : 0);
	pos_t e;

	if(!find.regex) {
		*n = strlen(find.needle);
		return buf_match(a, find.needle, flags);
	}
	if(!re_ready() || !re_match(re, a, &e, groups) || (find.wword && !whole(a, e)))
		return 0;
	*n = e - a;
	return 1;
}

/* the first match from off (past the end: from the start) */
static int
find_from(pos_t off, int wrap, pos_t *at, pos_t *n)
{
	int flags = (find.mcase ? FIND_CASE : 0) | (find.wword ? FIND_WORD : 0);
	pos_t a, e, from = off, to = buf_len();

	if(!find.regex) {
		*n = strlen(find.needle);
		if(!buf_find(off, find.needle, flags, at))
			return 0;
		return wrap || *at >= off;
	}
	if(!re_ready())
		return 0;
	for(;;) {
		while(re_find(re, from, to, &a, &e, groups)) {
			if(!find.wword || whole(a, e)) {
				*at = a;
				*n = e - a;
				return 1;
			}
			from = a + 1;
		}
		if(!wrap || to == off)
			return 0;
		from = 0;	/* from the start, up to off */
		to = off;
	}
}

/* the replacement of a match: with $0 to $9 (or \1 to \9) as the groups
 * of an expression; mem_alloc'ed, its length at *n */
static char *
replacement(pos_t *n)
{
	const char *r = find.repl, *p;
	pos_t k = 0, g;
	char *s, *o;
	int i, pass;

	if(!find.regex) {
		*n = strlen(r);
		return mem_strdup(r);
	}
	for(pass = 0, s = 0; pass < 2; pass++) {	/* the length, then the bytes */
		o = s;
		k = 0;
		for(p = r; *p; p++) {
			if((*p == '$' || *p == '\\') && p[1] >= '0' && p[1] <= '9' &&
			   groups[2 * (i = p[1] - '0')] != POS_NONE) {
				g = groups[2 * i + 1] - groups[2 * i];
				if(o)
					buf_copy(groups[2 * i], g, o + k);
				k += g;
				p++;
				continue;
			}
			if(*p == '\\' && (p[1] == 'n' || p[1] == 't' || p[1] == '\\')) {
				if(o)
					o[k] = p[1] == 'n' ? '\n' : p[1] == 't' ? '\t' : '\\';
				k++;
				p++;
				continue;
			}
			if(o)
				o[k] = *p;
			k++;
		}
		if(pass == 0 && (s = mem_alloc(k + 1)) == 0)
			return 0;
	}
	s[k] = 0;
	*n = k;
	return s;
}

/* --- find and replace ---------------------------------------------------- */

void
search_execute(int action)
{
	const char *s = find.needle;
	char *r;
	pos_t at, from, off, n = 0, nr;
	long count = 0;

	if(docs == 0)
		return;
	face_again();
	if(s[0] == 0) {		/* nothing to look for */
		if(has_sel())
			D->cur = sel_begin();
		D->anchor = POS_NONE;
		find.fail = 0;
		hit = POS_NONE;
		return;
	}
	if(find.regex && !re_ready()) {	/* not an expression */
		find.fail = 1;
		return;
	}
	if(action == REPLACE_ALL) {
		buf_begin();
		for(off = 0; off <= buf_len() && find_from(off, 0, &at, &n); ) {
			if((r = replacement(&nr)) == 0 || !edit(at, n, r, nr, U_OTHER)) {
				mem_free(r);
				break;
			}
			mem_free(r);
			count++;
			off = at + nr + (n == 0);	/* past an empty match */
		}
		find.fail = count == 0;
		D->anchor = POS_NONE;
		if(D->cur > buf_len())
			D->cur = buf_len();
		cursor_visible();
		return;
	}
	if(action == REPLACE && has_sel() && hit == sel_begin() &&
	   match_at(hit, &n) && sel_end() - hit == n && (r = replacement(&nr)) != 0) {
		at = hit;
		write_text(r, nr, 0);
		mem_free(r);
		hit = POS_NONE;
		D->cur = at + nr;
	}
	if(has_sel() && hit == sel_begin())
		from = sel_end() + (sel_end() == hit);
	else
		from = has_sel() ? sel_begin() : D->cur;
	if(find_from(from, 1, &at, &n)) {
		/* the search starts: where it was, to go back to */
		if(!(has_sel() && hit == sel_begin()) &&
		   buf_linestart(at) != buf_linestart(D->cur))
			jump_push();
		D->anchor = at;
		D->cur = at + n;
		hit = at;
		find.fail = 0;
	} else
		find.fail = 1;
	D->pref = -1;
	cursor_visible();
}


int
search_take_selection(void)
{
	char *s;
	size_t n;

	if(docs == 0 || (s = sel_text()) == 0)
		return 0;
	n = strlen(s);
	if(strchr(s, '\n') || n >= sizeof find.needle) {
		mem_free(s);
		return 0;
	}
	memcpy(find.needle, s, n + 1);
	hit = sel_begin();	/* found already: the next one after it */
	mem_free(s);
	return 1;
}
