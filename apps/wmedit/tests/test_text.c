/*
 * test_text.c -- the text layer with no screen: the commands at the
 * cursor, the selection, the indentation, the lines moved, the clipboard,
 * undo, more cursors, the rows of Word Wrap, find and replace, the
 * brackets, Expand Selection, Complete Word, Filter Through Command, the
 * jumps, the settings
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/text/text.h"
#include "../src/text/project.h"

const char plat_name[] = "test_text";
const char *const plat_options[] = { 0 };

/* what a mode gives the text layer: here, counted */
static int agains, clips, settings_read;

void face_again(void)
{
	agains++;
}

void face_clipboard(const char *s, size_t n)
{
	(void)s;
	(void)n;
	clips++;
}

int face_paste(void)
{
	return 0;	/* the editor's own clipboard */
}

void face_settings(void)
{
	settings_read++;
}

static int failed, checks;

#define CHECK(c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_TEXT(s) do { char *t_ = text(); checks++; if (strcmp(t_, s) != 0) { failed++; \
	fprintf(stderr, "%s:%d: text \"%s\", expected \"%s\"\n", __FILE__, __LINE__, t_, s); } free(t_); } while (0)

static char *text(void)
{
	char *s = malloc(buf_len() + 1);

	buf_copy(0, buf_len(), s);
	s[buf_len()] = 0;
	return s;
}

static void type(const char *s)
{
	while (*s) {
		int n;
		rune c = utf8_decode(s, (int)strlen(s), &n);

		text_type(c);
		s += n;
	}
}

/* a new document holding s, the cursor at its start */
static void fresh(const char *s)
{
	while (docs)
		doc_close();
	doc_new();
	D->autoindent = 1;
	D->wrap = 0;
	B->tabs = 1;
	B->tabsize = 4;
	write_text(s, strlen(s), 0);
	D->cur = 0;
	D->anchor = POS_NONE;
	buf_begin();
}

static void write_file(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");

	fputs(s, f);
	fclose(f);
}

static void testTyping(void)
{
	fresh("");
	type("hello");
	CHECK_TEXT("hello");
	CHECK(D->cur == 5);
	text_do(T_HOME);
	type("> ");
	CHECK_TEXT("> hello");
	text_do(T_END);
	text_do(T_BACKSPACE);
	CHECK_TEXT("> hell");
	text_do(T_WORDLEFT);
	text_do(T_DELWORD);
	CHECK_TEXT("> ");
	/* UTF-8 typed: one character, its bytes */
	type("é");
	CHECK_TEXT("> é");
	text_do(T_LEFT);
	CHECK(D->cur == 2);
	/* overtype */
	text_do(T_OVERTYPE);
	type("x");
	CHECK_TEXT("> x");
	text_do(T_OVERTYPE);
}

static void testSelection(void)
{
	fresh("one two three");
	text_do(T_WORDRIGHT | T_SELECT);
	CHECK(has_sel());
	CHECK(sel_begin() == 0 && sel_end() == 3);	/* to the end of the word */
	type("1");
	CHECK_TEXT("1 two three");
	text_do(T_END);
	text_do(T_HOME | T_SELECT);
	CHECK(sel_end() - sel_begin() == strlen("1 two three"));
	text_do(T_ESCAPE);
	CHECK(!has_sel());
	cmd_selectall();
	CHECK(sel_begin() == 0 && sel_end() == buf_len());
	/* a click, a double click (the word), a triple one (the line) */
	fresh("alpha beta\ngamma\n");
	text_click(7, 1, 0, 0);
	CHECK(D->cur == 7 && !has_sel());
	text_click(7, 2, 0, 0);
	CHECK(sel_begin() == 6 && sel_end() == 10);
	text_click(7, 3, 0, 0);
	CHECK(sel_begin() == 0 && sel_end() == 11);
	/* a click and a drag: the selection from the click */
	CHECK(text_click(2, 1, 0, 0));
	text_drag(13);
	CHECK(sel_begin() == 2 && sel_end() == 13);
	/* Shift and a click: to there */
	text_click(0, 1, 0, 0);
	text_click(5, 1, 1, 0);
	CHECK(sel_begin() == 0 && sel_end() == 5);
}

static void testIndentation(void)
{
	/* Enter keeps the indentation */
	fresh("\tif (x)");
	text_do(T_END);
	text_do(T_NEWLINE);
	CHECK_TEXT("\tif (x)\n\t");
	/* Backspace in the indentation: a whole level */
	D->bsindent = 1;
	type("\t");
	CHECK_TEXT("\tif (x)\n\t\t");
	text_do(T_BACKSPACE);
	CHECK_TEXT("\tif (x)\n\t");
	/* Tab and Shift+Tab on lines selected */
	fresh("a\nb\nc\n");
	cmd_selectall();
	text_do(T_TAB);
	CHECK_TEXT("\ta\n\tb\n\tc\n");
	text_do(T_UNTAB);
	CHECK_TEXT("a\nb\nc\n");
	/* with spaces */
	fresh("x");
	B->tabs = 0;
	text_do(T_TAB);
	CHECK_TEXT("    x");
}

static void testLines(void)
{
	fresh("1\n2\n3\n");
	text_do(T_LINEDOWN);
	CHECK_TEXT("2\n1\n3\n");
	CHECK(buf_linestart(D->cur) == 2);
	text_do(T_LINEUP);
	CHECK_TEXT("1\n2\n3\n");
	/* the line copied without a selection; pasted above the cursor's line */
	text_do(T_DOWN);
	cmd_cut(0);
	CHECK(clip_line && cliplen == 2 && memcmp(clip, "2\n", 2) == 0);
	CHECK(clips > 0);
	text_do(T_DOWN);
	cmd_paste();
	CHECK_TEXT("1\n2\n2\n3\n");
	cmd_cut(1);
	CHECK_TEXT("1\n2\n2\n");
	cmd_undo(0);
	CHECK_TEXT("1\n2\n2\n3\n");
	cmd_undo(1);
	CHECK_TEXT("1\n2\n2\n");
	cmd_delete_linepart(1);
	text_do(T_TOP);
	text_do(T_END | T_SELECT);
	CHECK(sel_end() == 1);
	text_do(T_SELECTLINE);
	CHECK(sel_begin() == 0 && sel_end() == 2);
	/* another program's text: at the cursor, not as a line, CR LF as LF,
	   and not given back to the desktop */
	fresh("ab\n");
	text_do(T_RIGHT);
	{
		int before = clips;

		text_paste_clipboard("x\r\ny\rz", 6);
		CHECK_TEXT("ax\ny\nzb\n");
		CHECK(clips == before && !clip_line);
	}
}

static void testCursors(void)
{
	fresh("foo bar foo baz foo\n");
	/* Ctrl+D: the word, then its next matches */
	mc_next();
	CHECK(has_sel() && sel_end() - sel_begin() == 3);
	mc_next();
	mc_next();
	CHECK(D->nmc == 2);
	type("x");
	CHECK_TEXT("x bar x baz x\n");
	CHECK(D->nmc == 2);
	/* each cursor moves, deletes, as one undo */
	text_do(T_BACKSPACE);
	CHECK_TEXT(" bar  baz \n");
	cmd_undo(0);
	CHECK_TEXT("x bar x baz x\n");
	CHECK(D->nmc == 0);	/* an undo: one cursor again */
	/* a cursor a line below; Esc: one again */
	fresh("ab\ncd\n");
	mc_vertical(1);
	CHECK(D->nmc == 1);
	type("-");
	CHECK_TEXT("-ab\n-cd\n");
	text_do(T_ESCAPE);
	CHECK(D->nmc == 0);
	/* Alt+Click: a cursor more (the document's goes there, the one it
	   had stays), again: none */
	fresh("abc\n");
	text_click(2, 1, 0, 1);
	CHECK(D->nmc == 1);
	CHECK(D->cur == 2 && mc_at(0) == 2);
	text_click(2, 1, 0, 1);
	CHECK(D->nmc == 0);
}

static void testRows(void)
{
	pos_t next;

	fresh("aaaa bbbb cccc dddd\nshort\n");
	D->wrap = 1;
	view_cols = 10;
	view_rows = 5;
	rows_forget();
	/* the long line wraps at the spaces */
	CHECK(row_end(0, &next) == 10 && next == 10);
	CHECK(row_next(10) == 20);
	CHECK(row_start(12) == 10);
	CHECK(col_of(10, 12) == 2);
	CHECK(at_col(10, 3) == 13);
	/* Down goes by the rows, at the same column */
	D->cur = 2;
	text_do(T_DOWN);
	CHECK(D->cur == 12);
	/* without it: the line, columns of tabs */
	D->wrap = 0;
	rows_forget();
	fresh("\tx");
	CHECK(col_of(0, 1) == 4);
	CHECK(at_col(0, 4) == 1);
	CHECK(charw(0, 2) == 2);
	/* a wide character: two columns */
	fresh("\xe4\xb8\xad" "a");
	CHECK(col_of(0, 3) == 2);
}

static void testFind(void)
{
	fresh("cat hat bat\n");
	strcpy(find.needle, "hat");
	find.regex = find.mcase = find.wword = 0;
	search_execute(SEARCH);
	CHECK(!find.fail && sel_begin() == 4 && sel_end() == 7);
	strcpy(find.repl, "HAT");
	search_execute(REPLACE);
	CHECK_TEXT("cat HAT bat\n");
	/* a regular expression, its group in the replacement */
	strcpy(find.needle, "([a-z])at");
	strcpy(find.repl, "<$1>");
	find.regex = 1;
	find.mcase = 1;	/* not HAT */
	search_execute(REPLACE_ALL);
	CHECK_TEXT("<c> HAT <b>\n");
	/* nothing: said */
	strcpy(find.needle, "zzz");
	find.regex = 0;
	search_execute(SEARCH);
	CHECK(find.fail);
	/* not an expression */
	strcpy(find.needle, "(");
	find.regex = 1;
	search_execute(SEARCH);
	CHECK(find.fail);
	find.regex = 0;
	find.mcase = 0;
}

static void testBlocks(void)
{
	pos_t a, b;

	fresh("f(a[1], {b});\n");
	D->lang = (unsigned char)lang_find("c");
	D->cur = 1;
	match_update();
	match_get(&a, &b);
	CHECK(a == 1 && b == 11);
	CHECK(in_match(11) && !in_match(5));
	cmd_gomatch();
	CHECK(D->cur == 11);
	/* Expand Selection: the word, its brackets, the inside of the
	   parentheses, the parentheses; Shrink: back the way it came */
	D->cur = 4;
	D->anchor = POS_NONE;
	cmd_expand(1);
	CHECK(sel_begin() == 4 && sel_end() == 5);
	cmd_expand(1);
	CHECK(sel_begin() == 3 && sel_end() == 6);
	cmd_expand(1);
	CHECK(sel_begin() == 2 && sel_end() == 11);
	cmd_expand(1);
	CHECK(sel_begin() == 1 && sel_end() == 12);
	cmd_expand(0);
	cmd_expand(0);
	CHECK(sel_begin() == 3 && sel_end() == 6);
	/* the indent guides of a blank line in a block: the lesser around it */
	fresh("\t\ta\n\n\tb\n");
	CHECK(guide_cols(4) == 4);
}


/* the class of the first byte of the line at ls, the view's top there */
static int classAtTop(pos_t ls)
{
	D->top = ls;
	if (!hl_prepare(1))
		return -1;
	hl_line(ls, hl_state(ls), ls);
	return hl_class(ls);
}

/* the state a line starts in comes from all the text before it: a fenced
 * block opened far above the view and closed just above it is closed
 * there, wherever the view is; an edit above the view changes it, an undo
 * changes it back */
static void testHighlightState(void)
{
	static const char filler[] = "code\n";
	const size_t fillers = 20000;	/* a block longer than any window of the text before the view */
	size_t size = fillers * (sizeof(filler) - 1) + 32, at = 0, i;
	char *s = malloc(size);
	pos_t title;

	at += (size_t)sprintf(s + at, "```\n");
	for (i = 0; i < fillers; i++)
		at += (size_t)sprintf(s + at, "%s", filler);
	at += (size_t)sprintf(s + at, "```\n");
	title = (pos_t)at;
	sprintf(s + at, "# Title\n");
	fresh(s);
	free(s);
	D->syntax = 1;
	D->lang = (unsigned char)lang_find("markdown");
	CHECK(classAtTop(title) == HL_KEYWORD);
	CHECK(classAtTop(title / 2) == HL_STRING);
	CHECK(classAtTop(title) == HL_KEYWORD);
	/* a fence opened at the start: all after it is code */
	edit(0, 0, "```\n", 4, U_OTHER);
	CHECK(classAtTop(title + 4) == HL_STRING);
	cmd_undo(0);
	CHECK(classAtTop(title) == HL_KEYWORD);
}
static void testComplete(void)
{
	fresh("alphabet alpine al");
	text_do(T_BOTTOM);
	complete_start();
	CHECK(complete_open());
	CHECK(complete_count() == 2);
	CHECK(strcmp(complete_prefix(), "al") == 0);
	CHECK(strcmp(complete_word(0), "alpine") == 0);	/* the nearest first */
	type("ph");	/* narrowed as it is typed */
	complete_follow();
	CHECK(complete_open() && complete_count() == 1);
	CHECK(strcmp(complete_word(0), "alphabet") == 0);
	complete_take(0);
	CHECK_TEXT("alphabet alpine alphabet");
	CHECK(!complete_open());
	fresh("unique un");
	text_do(T_BOTTOM);
	complete_start();
	CHECK(!complete_open());
	CHECK_TEXT("unique unique");	/* the only one: put in */
}

static void testFilter(void)
{
	fresh("b\na\nc\n");
	cmd_selectall();
	filter_run("sort");
	CHECK_TEXT("a\nb\nc\n");
	CHECK(has_sel());
	cmd_undo(0);
	CHECK_TEXT("b\na\nc\n");
	nerr = 0;
	filter_run("exit 3");
	CHECK(nerr == 1);
	error_drop();
	CHECK(nerr == 0);
}

static void testJumps(void)
{
	fresh("1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n");
	cmd_goto(10, 0);
	CHECK(buf_lineno(D->cur) == 10);
	jump_go(-1);
	CHECK(D->cur == 0);
	jump_go(1);
	CHECK(buf_lineno(D->cur) == 10);
	cmd_mark(0);
	text_do(T_TOP);
	cmd_mark(1);
	CHECK(buf_lineno(D->cur) == 10);
}

static void testDocuments(const char *dir)
{
	char path[256];

	while (docs)
		doc_close();
	snprintf(path, sizeof(path), "%s/a.py", dir);
	write_file(path, "print(1)\n");
	CHECK(doc_open(path));
	CHECK(strcmp(lang_name(D->lang), "Python") == 0 || D->lang != 0);
	CHECK(strcmp(D->name, "a.py") == 0);
	type("# ");
	CHECK(buf_dirty(B));
	snprintf(path, sizeof(path), "%s/b.py", dir);
	CHECK(doc_save(path));
	CHECK(!buf_dirty(B) && strcmp(D->name, "b.py") == 0);
	CHECK(doc_disk_changed() == DISK_SAME);
	/* another program writes it: told once, read again when asked */
	sleep(1);
	write_file(path, "changed\n");
	CHECK(doc_disk_changed() == DISK_CHANGED);
	CHECK(doc_disk_changed() == DISK_SAME);
	doc_reload(path);
	CHECK_TEXT("changed\n");
	/* a folder is not opened */
	nerr = 0;
	CHECK(!doc_open(dir));
	CHECK(nerr == 1);
	error_drop();
	/* untitled ones are numbered */
	doc_new();
	CHECK(strcmp(D->name, "Untitled-1.txt") == 0);
	CHECK(ndocs == 2);
}

static void testSettings(const char *dir)
{
	char path[512], *s;
	FILE *f;
	long n;
	int was;

	settings_load();
	fresh("x");
	was = D->wrap;
	settings_toggle(OPT_WRAP);
	CHECK(D->wrap == !was);
	CHECK(*doc_option(D, OPT_WRAP) == D->wrap);
	settings_set_theme(THEME_DARK);
	CHECK(settings_theme() == THEME_DARK);
	snprintf(path, sizeof(path), "%s/config/waymaker/wmedit/settings.json", dir);
	f = fopen(path, "r");
	CHECK(f != NULL);
	if (f) {
		s = calloc(1, 8192);
		n = (long)fread(s, 1, 8191, f);
		fclose(f);
		CHECK(n > 0 && strstr(s, "\"theme\": 2") != NULL);
		CHECK(strstr(s, was ? "\"word_wrap\": false" : "\"word_wrap\": true") != NULL);
		free(s);
	}
	/* a new document takes them */
	doc_new();
	CHECK(D->wrap == !was);
	/* the setters of Preferences: kept in the file, given to the documents */
	settings_set_tab_width(3);
	CHECK(settings_tab_width() == 3);
	settings_set_tab_width(9);	/* out of range: left as it was */
	CHECK(settings_tab_width() == 3);
	settings_set_expand_tabs(1);
	CHECK(settings_expand_tabs() == 1);
	doc_new();
	CHECK(!B->tabs && B->tabsize == 3);
	settings_set_expand_tabs(0);
	CHECK(B->tabs && B->tabsize == 3);
	settings_set_ruler(80);
	CHECK(settings_ruler() == 80);
	settings_set_font("JetBrains Mono:Bold");
	CHECK(strcmp(settings_font(), "JetBrains Mono:Bold") == 0);
	settings_set_option(OPT_SHOWTABS, 1);
	CHECK(settings_option(OPT_SHOWTABS) == 1 && D->showtabs == 1);
	doc_new();
	CHECK(D->showtabs == 1);
	settings_set_option(OPT_SHOWTABS, 0);
	CHECK(settings_option(OPT_SHOWTABS) == 0 && D->showtabs == 0);
	f = fopen(path, "r");
	CHECK(f != NULL);
	if (f) {
		s = calloc(1, 8192);
		n = (long)fread(s, 1, 8191, f);
		fclose(f);
		CHECK(strstr(s, "\"tab_width\": 3") != NULL);
		CHECK(strstr(s, "\"ruler_column\": 80") != NULL);
		CHECK(strstr(s, "\"font\": \"JetBrains Mono:Bold\"") != NULL);
		CHECK(strstr(s, "\"expand_tabs\": false") != NULL);
		free(s);
	}
	/* read back as they were written */
	settings_load();
	CHECK(settings_tab_width() == 3 && settings_ruler() == 80 && !settings_expand_tabs());
	/* the file saved from the editor: read again, the mode told */
	settings_read = 0;
	settings_saved(path);
	CHECK(settings_read == 1);
}

static void touch(const char *dir, const char *name)
{
	char path[512];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((f = fopen(path, "w")) != NULL)
		fclose(f);
}

static const char *rowName(struct tree *t, int r)
{
	return r < t->nrows && t->rows[r] ? t->rows[r]->name : "";
}

/* the Explorer's tree: the folders first, then the names in any case; a
 * folder opened, a path revealed, a search; copies and moves, the
 * documents following what moved */
static void testTree(const char *dir)
{
	struct tree t;
	char root[256], path[PATH_MAX_ + 2], to[PATH_MAX_ + 2], done[PATH_MAX_ + 2];

	memset(&t, 0, sizeof(t));
	snprintf(root, sizeof(root), "%s/tree", dir);
	mkdir(root, 0700);
	snprintf(path, sizeof(path), "%s/src", root);
	mkdir(path, 0700);
	touch(root, "b.txt");
	touch(root, "A.md");
	touch(root, ".hidden");
	touch(path, "main.c");
	CHECK(tree_set_root(&t, root));
	tree_rows(&t, NULL, 0);
	CHECK(t.nrows == 3);	/* src, A.md, b.txt: not .hidden */
	CHECK(strcmp(rowName(&t, 0), "src") == 0 && t.rows[0]->dir);
	CHECK(strcmp(rowName(&t, 1), "A.md") == 0);
	CHECK(strcmp(rowName(&t, 2), "b.txt") == 0);
	tree_set_open(t.rows[0], 1);
	tree_rows(&t, NULL, 0);
	CHECK(t.nrows == 4 && strcmp(rowName(&t, 1), "main.c") == 0 && t.rows[1]->depth == 1);
	tree_collapse(&t);
	tree_rows(&t, NULL, 0);
	CHECK(t.nrows == 3);
	snprintf(path, sizeof(path), "%s/src/main.c", root);
	tree_reveal(&t, path);
	tree_rows(&t, NULL, 0);
	CHECK(tree_row_of(&t, path) == 1);
	/* the search: under the root, by the path */
	tree_rows(&t, "main", 0);
	while (tree_walk(&t, 100, NULL))
		;
	tree_rows(&t, "main", 0);
	CHECK(t.nrows == 1 && strcmp(tree_rel(&t, t.rows[0]), "src/main.c") == 0);
	/* a copy onto itself: a free name; a move: the document follows */
	snprintf(path, sizeof(path), "%s/b.txt", root);
	CHECK(fs_transfer(path, path, 0, done));
	snprintf(to, sizeof(to), "%s/b (copy).txt", root);
	CHECK(strcmp(done, to) == 0);
	CHECK(doc_open(path));
	snprintf(to, sizeof(to), "%s/src/b.txt", root);
	CHECK(fs_transfer(path, to, 1, done));
	CHECK(strcmp(D->path, to) == 0 && strcmp(D->name, "b.txt") == 0);
	doc_close();
	CHECK(!fs_transfer(root, to, 1, NULL));	/* into itself: refused */
	CHECK(fs_bad_name("a/b") && fs_bad_name("..") && !fs_bad_name("ok.txt"));
	fs_untitled(root, done);
	CHECK(strcmp(done, "Untitled-1.txt") == 0);
	path_join(path, root, done);
	CHECK(fs_make_file(path) && !fs_make_file(path));
	nerr = 0;	/* the errors said on purpose */
	tree_reload(&t);
	tree_rows(&t, NULL, 0);
	CHECK(tree_row_of(&t, path) >= 0);
	tree_free(&t);
	CHECK(t.root == NULL && t.nrows == 0);
}

/* a folder opened as the project, in a repository: the project is that
 * folder (Open Project Folder), not the repository above it */
static void testProjectFolder(const char *dir)
{
	char repo[PATH_MAX_], git[PATH_MAX_], sub[PATH_MAX_], root[PATH_MAX_], want[PATH_MAX_ + 2];
	unsigned gen = project_gen;

	path_join(repo, dir, "repo");
	path_join(git, repo, ".git");
	path_join(sub, repo, "sub");
	mkdir(repo, 0700);
	mkdir(git, 0700);
	mkdir(sub, 0700);
	CHECK(project_set(sub));
	CHECK(project_gen != gen);
	project_root(root, sizeof root);
	snprintf(want, sizeof want, "%s/", sub);
	CHECK(strcmp(root, want) == 0);
	CHECK(strcmp(project_name, "sub") == 0);
	rmdir(sub);
	rmdir(git);
	rmdir(repo);
}

/* what .gitignore leaves out, marked in the tree: the repository's rules
 * above the project's folder too, a folder's for what is in it */
static void testTreeIgnored(const char *dir)
{
	char repo[PATH_MAX_], p[PATH_MAX_], sub[PATH_MAX_], build[PATH_MAX_];
	struct tree t;
	FILE *f;
	int r;

	path_join(repo, dir, "ign");
	path_join(sub, repo, "app");
	path_join(build, sub, "build");
	mkdir(repo, 0700);
	path_join(p, repo, ".git");
	mkdir(p, 0700);
	mkdir(sub, 0700);
	mkdir(build, 0700);
	path_join(p, repo, ".gitignore");
	if ((f = fopen(p, "w")) != NULL) {
		fputs("*.o\nbuild/\n", f);
		fclose(f);
	}
	path_join(p, sub, "x.c");
	fclose(fopen(p, "w"));
	path_join(p, sub, "x.o");
	fclose(fopen(p, "w"));
	path_join(p, build, "out.c");
	fclose(fopen(p, "w"));
	memset(&t, 0, sizeof t);
	CHECK(tree_set_root(&t, sub));
	tree_rows(&t, "", 0);
	CHECK(t.nrows == 3);	/* build, x.c, x.o */
	for (r = 0; r < t.nrows; r++) {
		const char *name = t.rows[r]->name;

		CHECK(t.rows[r]->ignored == (strcmp(name, "x.c") != 0));
	}
	path_join(p, build, "out.c");
	tree_reveal(&t, p);
	tree_rows(&t, "", 0);
	r = tree_row_of(&t, p);
	CHECK(r >= 0 && t.rows[r]->ignored);	/* in a folder left out */
	tree_free(&t);
}

/* a file of one line of 40 MB (no newline): its ends found in bounded
 * steps, the columns far in it, the rows with Word Wrap from the block a
 * place is in, the brackets around the cursor: none reads the line whole */
static void testLongLine(const char *dir)
{
	char path[PATH_MAX_];
	pos_t len = (pos_t)40 << 20, e, nx, rs;
	FILE *f;
	char *chunk;
	int i, steps;

	path_join(path, dir, "long.txt");
	if ((f = fopen(path, "w")) == NULL || (chunk = malloc(1 << 20)) == NULL)
		return;
	for (i = 0; i < 1 << 20; i++)
		chunk[i] = (char)('a' + i % 26);
	chunk[100] = '(';
	for (i = 0; i < 40; i++)
		fwrite(chunk, 1, 1 << 20, f);
	fclose(f);
	free(chunk);
	while (docs)
		doc_close();
	CHECK(doc_open(path));
	CHECK(buf_len() == len);
	D->wrap = 0;
	/* bounded: not found within 1 MB */
	CHECK(buf_lineend_near(0, (pos_t)1 << 20) == POS_NONE);
	CHECK(buf_linestart_near(len, (pos_t)1 << 20) == POS_NONE);
	/* as shown: its first part, its end looked for in steps */
	rows_partial = POS_NONE;
	e = row_end_shown(0, &nx);
	CHECK(nx == POS_NONE && e > 0 && e < len);
	CHECK(rows_partial == 0);
	rows_stale = 0;
	for (steps = 0; rows_step(); steps++)
		;
	CHECK(rows_partial == POS_NONE && rows_stale);
	CHECK(steps < 10);
	CHECK(buf_lineend(0) == len);
	CHECK(buf_linestart(len) == 0);	/* learnt from the end found */
	/* the column at its end: its bytes (all ASCII here: exact) */
	CHECK(col_of(0, len) == (int)len);
	CHECK(col_of(0, len - 7) == (int)(len - 7));
	/* an edit far in it: its end known again by the step after it */
	D->cur = len - 3;
	text_type('x');
	CHECK(buf_len() == len + 1);
	CHECK(buf_lineend(0) == len + 1);
	cmd_undo(0);
	CHECK(buf_len() == len);
	/* brackets: the window around the cursor alone */
	D->cur = 100;
	match_update();
	D->cur = len / 2;
	match_update();
	/* Word Wrap: a row starts at each 64 KB block of it */
	D->wrap = 1;
	view_cols = 80;
	rs = row_start(len - 10);
	CHECK(rs >= len - 65536 && rs <= len - 10);
	rs = row_start((pos_t)3 * 65536 + 5);
	CHECK(rs == (pos_t)3 * 65536);
	CHECK(row_start((pos_t)3 * 65536 - 1) < (pos_t)3 * 65536);
	D->wrap = 0;
	doc_close();
	unlink(path);
}

int main(void)
{
	char dir[] = "/tmp/wmedit-text-XXXXXX", cfg[64];

	if (mkdtemp(dir) == NULL)
		return 1;
	snprintf(cfg, sizeof(cfg), "%s/config", dir);
	setenv("XDG_CONFIG_HOME", cfg, 1);
	testTyping();
	testSelection();
	testIndentation();
	testLines();
	testCursors();
	testRows();
	testFind();
	testBlocks();
	testHighlightState();
	testComplete();
	testFilter();
	testJumps();
	testDocuments(dir);
	testSettings(dir);
	testTree(dir);
	testProjectFolder(dir);
	testTreeIgnored(dir);
	testLongLine(dir);
	printf("%-30s %d checks, %d failed\n", __FILE__, checks, failed);
	return failed != 0;
}
