/* The project finder of the console: the files of the project by a fuzzy
 * match of their paths (Alt+P), the lines of their text that match a
 * pattern (Alt+/), or the open documents (Go to File, Ctrl+P: as the
 * window has it, the panel of Open File in Project), each with a preview
 * of the file (the finding itself: text/finder.c, docs_match).  Typing filters what was found, and the walk goes on.
 * Enter opens the one selected (at its line, for a match of the text);
 * Esc closes it.
 *
 *   +- query --------- 12/3456 -+ +- preview ---------------+
 *   | > src/text/finder.c       | | the lines of the file,   |
 *   |   src/text/fuzzy.c        | | highlighted, the line of |
 *   |   ...                     | | a match in the middle    |
 *   +---------------------------+ +--------------------------+
 */
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "../text/project.h"
#include "../lang/syntax.h"

#define PREVIEW_MIN	72	/* narrower: no preview */
#define PREVIEW_LINE	4096	/* the bytes of a line shown, at most */

static int mode;		/* FINDER_FILES, FINDER_TEXT, FINDER_DOCS */
#define DOCS_MAX	1000
static struct doc *dres[DOCS_MAX];	/* Go to File: the documents that match */
static int nd;
static char droot[PATH_MAX_];	/* the project's root, their paths from it */
static struct edl query;
static int sel, top;
static long pv_scroll;		/* lines the wheel moved it, from where it starts */
static int pv_sel = -1;		/* the result it is of: another one starts again */
#define WHEEL_LINES	3



/* --- the console's finder: the query, the list, the preview ------------- */

static int
count(void)
{
	return mode == FINDER_DOCS ? nd : finder_count();
}

/* a result's path as shown: from the project's root */
static const char *
result_path(int i)
{
	return mode == FINDER_DOCS ? doc_shown_path(dres[i], droot) : walk_path(finder_result(i)->file);
}

/* the query changed: the results again, from the files found */
static void
requery(void)
{
	query.s[query.len] = 0;
	if(mode == FINDER_DOCS)
		nd = docs_match(query.s, droot, dres, DOCS_MAX);
	else
		finder_query(query.s);
	sel = top = 0;
	pv_sel = -1;
	rows_stale = 1;
}

void
finder_open(int m)
{
	pos_t a, n;

	mode = m;
	edl_set(&query, "");
	/* a search of the text starts from the selection, if it is a line */
	if(m == FINDER_TEXT && docs && has_sel() && (n = sel_end() - (a = sel_begin())) < 200 &&
	   buf_count(a, a + n, 1) == 0) {
		char s[200];

		buf_copy(a, n, s);
		s[n] = 0;
		edl_set(&query, s);
	}
	if(m == FINDER_DOCS)
		project_root(droot, sizeof droot);
	else
		finder_start(m);
	st.finder = (char)m;
	requery();
	if(m == FINDER_DOCS && nd > 1)
		sel = 1;	/* the one before the active: Enter goes back to it */
	preview_forget();
	ui_steal(ID_FINDER);
}

void
finder_close(void)
{
	finder_stop();
	preview_forget();
	pv_sel = -1;
	st.finder = 0;
	rows_stale = 1;
	ui_again = 1;
}

/* the result selected opened: the file, at the line of a match */
static void
open_selected(void)
{
	if(mode == FINDER_DOCS) {
		if(sel < nd)
			doc_activate(dres[sel]);
	} else
		finder_open_result(sel);	/* the results go with it */
	finder_close();
}


static int
u8len(int c)
{
	return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

/* the line [ls, le) of the preview at row y from x to x2, lexed from
 * state *lex; cur: the line of the match */
static void
preview_line(int x, int y, int x2, pos_t ls, pos_t le, int *lex, int cur)
{
	static char text[PREVIEW_LINE];
	static unsigned char cls[PREVIEW_LINE];
	int n = (int)(le - ls < PREVIEW_LINE ? le - ls : PREVIEW_LINE), i, k, at, x0 = x;
	int tab = preview_buf()->tabsize > 0 ? preview_buf()->tabsize : 4, lang = preview_lang();

	buf_copy(ls, (pos_t)n, text);
	if(syn_has(lang))
		*lex = syn_line(lang, text, n, *lex, cls);
	else
		memset(cls, HL_TEXT, (size_t)n);
	if(cur)
		scr_fill(x, y, x2, y, ' ', S_CURLINE);
	for(i = 0; i < n && x <= x2; i += k) {
		k = u8len((unsigned char)text[i]);
		if(i + k > n)
			k = n - i;
		at = hl_style(cls[i], cur);
		if(text[i] == '\t') {
			do
				scr_put(x++, y, ' ', at);
			while((x - x0) % tab && x <= x2);
		} else if((unsigned char)text[i] < 0x20)
			scr_put(x++, y, ' ', at);
		else
			x = scr_ntext(x, y, text + i, k, at, x2 + 1);
	}
}

/* the file at path, from row y1 to y2: line (mark: marked) in the middle,
 * moved *scroll lines by the wheel */
static void
preview_show(const char *path, int x1, int y1, int x2, int y2, pos_t line, int mark,
    long *scroll)
{
	struct buf *keep = B;
	const char *say = 0;
	pos_t first, ls, le, i;
	int h = y2 - y1 + 1, row, lex = 0, kind;

	kind = preview_load(path);
	if(kind == PV_BINARY)
		say = _("Binary file");
	else if(kind == PV_UNREAD)
		say = _("Cannot read the file");
	if(say) {
		scr_text(x1 + (x2 - x1 + 1 - utf8_width(say)) / 2, y1 + h / 2, say,
		    S_COMMENT, x2 + 1);
		return;
	}
	first = preview_first(line, h, scroll);
	B = preview_buf();
	ls = buf_lineoff(first);
	/* the state of the lexer there: from the start, if not too far */
	if(syn_has(preview_lang()) && ls <= PREVIEW_LEX_BACK)
		for(i = 0; i < ls; i = le + 1) {
			le = buf_lineend(i);
			preview_line(x2 + 1, y1, x2, i, le, &lex, 0);	/* lexed, not shown */
		}
	for(row = 0; row < h && ls <= buf_len(); row++) {
		le = buf_lineend(ls);
		preview_line(x1, y1 + row, x2, ls, le, &lex, mark && first + (pos_t)row == line);
		if(le >= buf_len())
			break;
		ls = le + 1;
	}
	B = keep;
}

/* the file of the result selected, from row y1 to y2: the line of a match
 * in the middle, marked */
static void
draw_preview(int x1, int y1, int x2, int y2)
{
	char path[PATH_MAX_];

	if(count() == 0)
		return;
	if(sel != pv_sel) {	/* another result: as it starts */
		pv_sel = sel;
		pv_scroll = 0;
	}
	if(mode == FINDER_DOCS) {	/* the file as it was saved (untitled: none) */
		if(dres[sel]->path)
			preview_show(dres[sel]->path, x1, y1, x2, y2, 0, 0, &pv_scroll);
		return;
	}
	finder_path(finder_result(sel)->file, path, sizeof path);
	preview_show(path, x1, y1, x2, y2, mode == FINDER_TEXT ? finder_result(sel)->line : 0,
	    mode == FINDER_TEXT, &pv_scroll);
}

void
preview_file(const char *path, int x1, int y1, int x2, int y2, long *scroll)
{
	preview_show(path, x1, y1, x2, y2, 0, 0, scroll);
}


/* --- the list ------------------------------------------------------------ */

/* a result at row y, from x to x2: its folders dim, its name bright, what
 * the query matched marked, then its line; cut at the left (…) when
 * too long */
static void
draw_result(int x, int y, int x2, int i, int cur)
{
	static unsigned char mark[PATH_MAX_];
	const char *p = result_path(i);
	char num[24];
	int n = (int)strlen(p), name, k, j, w, at, room = x2 - x + 1;

	num[0] = 0;
	if(mode == FINDER_TEXT) {
		num[0] = ':';
		udec(num + 1, finder_result(i)->line + 1);
	}
	if(n >= (int)sizeof mark)
		n = (int)sizeof mark - 1;
	if(mode == FINDER_FILES || mode == FINDER_DOCS)
		fz_marks(p, n, mark);
	else
		memset(mark, 0, (size_t)n);
	for(name = n; name > 0 && p[name - 1] != '/'; name--)
		;
	j = 0;
	w = utf8_width(p) + utf8_width(num);
	if(w > room) {		/* the start goes */
		scr_put(x++, y, G_ELLIPSIS, cur ? S_CURLINE : S_TEXT);
		for(; j < n && w > room - 1; j += k) {
			k = u8len((unsigned char)p[j]);
			w -= cwidth((unsigned char)p[j] < 0x80 ? (unsigned char)p[j] : 0x100);
		}
	}
	for(; j < n && x <= x2; j += k) {
		k = u8len((unsigned char)p[j]);
		if(j + k > n)
			k = n - j;
		at = mark[j] ? hl_style(HL_KEYWORD, cur) :
		    j < name ? hl_style(HL_COMMENT, cur) : hl_style(HL_TEXT, cur);
		x = scr_ntext(x, y, p + j, k, at, x2 + 1);
	}
	if(num[0])
		scr_text(x, y, num, hl_style(HL_NUMBER, cur), x2 + 1);
}

/* the keys of the list (the query's line has the others): 1 if one */
static int
list_key(int h)
{
	int s = sel;

	switch(ui_key) {
	case K_UP:
	case K_CTRL | 'P':
		s--;
		break;
	case K_DOWN:
	case K_CTRL | 'N':
		s++;
		break;
	case K_PGUP:
		s -= h - 1;
		break;
	case K_PGDN:
		s += h - 1;
		break;
	case K_CTRL | K_HOME:
		s = 0;
		break;
	case K_CTRL | K_END:
		s = count() - 1;
		break;
	default:
		return 0;
	}
	sel = s >= count() ? count() - 1 : s < 0 ? 0 : s;
	ui_key = 0;
	return 1;
}

/* the mouse on the list (rows y to y + h - 1, columns x to x2) */
static int
list_mouse(int x, int y, int x2, int h)
{
	int row = term_mouse.y - y;

	if(ui_key != K_MOUSE || !ui_mouse_ok() || term_mouse.x < x || term_mouse.x > x2 ||
	   row < 0 || row >= h)
		return 0;
	if(term_mouse.kind == M_WHEELUP || term_mouse.kind == M_WHEELDOWN) {
		sel += term_mouse.kind == M_WHEELUP ? -3 : 3;
		sel = sel >= count() ? count() - 1 : sel < 0 ? 0 : sel;
	} else if(term_mouse.kind == M_PRESS && term_mouse.button == MB_LEFT && top + row < count()) {
		sel = top + row;
		if(term_mouse.clicks == 2)
			return 2;
	}
	ui_key = 0;
	return 1;
}

void
draw_finder(void)
{
	char said[128];
	int mx = scr_cols >= 60 ? scr_cols / 20 : 0, my = scr_rows >= 20 ? scr_rows / 20 + 1 : 0;
	int x1 = mx, y1 = my, x2 = scr_cols - 1 - mx, y2 = scr_rows - 1 - my;
	int lx2 = x2, ly, lh, cw, row, act = 0;

	if(x2 - x1 + 1 >= PREVIEW_MIN)
		lx2 = x1 + (x2 - x1) / 2 - 1;
	ly = y1 + 3 + (mode == FINDER_TEXT);	/* a search of the text: a header */
	lh = y2 - ly;
	if(lh < 1 || lx2 - x1 < 12) {	/* no room */
		finder_close();
		return;
	}
	ui_modal_enter();
	scr_fill(x1, y1, lx2, y2, ' ', S_TEXT);
	scr_frame(x1, y1, lx2, y2, S_TEXT);
	{	/* the project, on the frame: where it looks */
		char name[PATH_MAX_ + 2];
		const char *r = mode == FINDER_DOCS ? droot : walk_root(), *b;
		size_t n = strlen(r);

		while(n > 1 && r[n - 1] == '/')
			n--;
		for(b = r + n; b > r && b[-1] != '/'; b--)
			;
		name[0] = ' ';
		memcpy(name + 1, b, (size_t)(r + n - b));
		strcpy(name + 1 + (r + n - b), " ");
		ui_trunc(x1 + 2, y1, name, S_TEXT, lx2 - 1);
	}
	scr_put(x1, y1 + 2, G_SEPL, S_TEXT);
	scr_fill(x1 + 1, y1 + 2, lx2 - 1, y1 + 2, G_H, S_TEXT);
	scr_put(lx2, y1 + 2, G_SEPR, S_TEXT);

	/* the wheel over the preview scrolls it */
	if(lx2 != x2 && ui_key == K_MOUSE && ui_mouse_ok() && term_mouse.x > lx2 + 1 &&
	   term_mouse.x <= x2 && term_mouse.y >= y1 && term_mouse.y <= y2 &&
	   (term_mouse.kind == M_WHEELUP || term_mouse.kind == M_WHEELDOWN)) {
		pv_scroll += term_mouse.kind == M_WHEELUP ? -WHEEL_LINES : WHEEL_LINES;
		ui_key = 0;
		ui_again = 1;
	}
	/* the keys: the list's, Enter, then the query's */
	if(count() && (list_key(lh) || (act = list_mouse(x1 + 1, ly, lx2 - 1, lh)) != 0))
		ui_again = 1;
	if(ui_key == 13) {
		ui_key = 0;
		act = 2;
	}
	/* the count, at the right of the query */
	said[0] = 0;
	if(mode == FINDER_DOCS) {
		udec(said, (pos_t)nd);
		strcat(said, "/");
		udec(said + strlen(said), (pos_t)ndocs);
	} else if(finder_bad())
		strcpy(said, _("Invalid pattern"));
	else {
		if(finder_busy()) {
			strcpy(said, _("(running)"));
			strcat(said, " ");
		}
		/* as Helix: what is shown of all there is (a search of the
		   text shows all it found) */
		udec(said + strlen(said), (pos_t)finder_count());
		strcat(said, "/");
		udec(said + strlen(said), (pos_t)(mode == FINDER_FILES ? walk_count() : finder_count()));
	}
	cw = utf8_width(said);
	scr_text(lx2 - 1 - cw, y1 + 1, said, mode != FINDER_DOCS && finder_bad() ? S_FAIL : S_COMMENT, lx2);
	ui_steal(ID_FINDER);
	if(ui_edit(ID_FINDER, x1 + 2, y1 + 1, lx2 - x1 - 4 - cw, &query, S_TEXT))
		requery();

	/* the list: the selected one in sight */
	if(sel >= count())
		sel = count() ? count() - 1 : 0;
	if(sel < top)
		top = sel;
	if(sel >= top + lh)
		top = sel - lh + 1;
	if(mode == FINDER_TEXT)
		scr_text(x1 + 3, y1 + 3, count() || query.len ? _("path") :
		    _("A text, or a regular expression"), S_COMMENT, lx2);
	for(row = 0; row < lh && top + row < count(); row++) {
		int cur = top + row == sel;

		if(cur)
			scr_fill(x1 + 1, ly + row, lx2 - 1, ly + row, ' ', S_CURLINE);
		scr_text(x1 + 1, ly + row, cur ? ">" : " ", cur ? S_CURLINE : S_TEXT, lx2);
		draw_result(x1 + 3, ly + row, lx2 - 1, top + row, cur);
	}

	if(lx2 != x2) {		/* the preview (the column between them blank) */
		scr_fill(lx2 + 1, y1, x2, y2, ' ', S_TEXT);
		scr_frame(lx2 + 2, y1, x2, y2, S_TEXT);
		draw_preview(lx2 + 4, y1 + 1, x2 - 2, y2 - 1);
	}
	if(ui_modal_end())
		finder_close();
	else if(act == 2)
		open_selected();
}
