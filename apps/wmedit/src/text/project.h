/* The project: the files of a tree (walk.c), a fuzzy match of their names
 * (fuzzy.c), and a search of their text (scan.c).  None draws: the modes
 * show them (Open File in Project, Search in Project). */
#ifndef PROJECT_H
#define PROJECT_H

#include "text.h"

/* --- walk.c: the files under a folder, a step at a time ------------------
 *
 * Depth first, each folder in the order of its names (as bytes).  Left
 * out: the hidden names (.git, .cache, .x), what .gitignore and .ignore
 * files (and .git/info/exclude) leave out, and links to folders (a walk
 * never loops).  The paths are relative to the root. */
#define WALK_MAX	1000000		/* the most files kept */

void walk_start(const char *root);	/* root: ended by a '/' */
int walk_step(int budget);		/* up to budget entries: 1 if more */
int walk_done(void);
void walk_stop(void);			/* all of it freed */
int walk_count(void);
const char *walk_path(int i);
const char *walk_root(void);

/* the rules of a .gitignore, for walk.c, and alone for a test: a glob of
 * git (* ? [..] **) over a path, 1 if it matches */
int glob_match(const char *pat, const char *s);

/* the rules of .gitignore files (and .ignore, .git/info/exclude): those of
 * the folders read, the deeper last */
struct ignore_rule {
	size_t pat;		/* in text */
	int base;		/* the length of the folder it is of */
	char neg;		/* !: what it matches is kept */
	char dir;		/* x/: folders only */
	char anchored;		/* a / in it: a path from its folder */
};
struct ignore {
	char *text;
	size_t used, cap;
	struct ignore_rule *rule;
	int n, rcap;
};
void ignore_read(struct ignore *ig, const char *file, int base);	/* a rules file, of the folder of length base */
/* the rules of folder rel (from root, ended by a '/'; "" the root, its .git/info/exclude too) */
void ignore_folder(struct ignore *ig, const char *root, const char *rel);
int ignore_match(const struct ignore *ig, const char *rel, int isdir);	/* rel left out: the last rule says */
void ignore_free(struct ignore *ig);

/* --- fuzzy.c: a query matched against a path ---------------------------
 *
 * The query: words apart by blanks, each matched in turn (all of them
 * must be); the letters of a word in that order, not one next to the
 * other; any case unless the word has a capital (smart case).  A match
 * scores more for letters together, at the start of a word or of a name,
 * and in the name more than in its folders. */
int fz_set(const char *query);		/* its words: 0, everything matches */
int fz_score(const char *s, int n);	/* -1: no match */
/* the bytes of s a match takes: mark[i] = 1 (n bytes of mark) */
void fz_marks(const char *s, int n, unsigned char *mark);

/* --- scan.c: the lines of the files that match, on threads ---------------
 *
 * A pattern is a regular expression of the editor's (regex.h), or a
 * text when it has none of their signs; in any case unless it has a
 * capital.  The files are searched as the editor would open them (their
 * encoding guessed), on a thread for each core, a block at a time; a
 * binary one is left when a zero byte is seen (not UTF-16), as grep does.  All
 * of these are called from the editor's thread. */
int scan_start(const char *pat, const char **err);	/* 0: none (*err: why) */
void scan_cancel(void);		/* the search dropped: no pattern */
int scan_feed(int file, const char *path);	/* a file to search: 0 if
						   too many wait already */
/* the lines found (to hit), waiting for some up to ms if none yet: 1 if
 * there were */
int scan_take(void (*hit)(int file, pos_t line, pos_t col), int ms);
int scan_busy(void);		/* files wait, are searched, or found lines */
void scan_stop(void);		/* the threads ended */

/* --- finder.c: the project's files, or the lines of their text -----------
 *
 * The files of the project (project_root) walked while the editor is
 * idle: matched against a fuzzy query (FINDER_FILES) or searched for a
 * pattern on threads (FINDER_TEXT), the results kept in order. */
enum { FINDER_NONE, FINDER_FILES, FINDER_TEXT };
/* Go to File in the finder's panel: the open documents (docs_match), the
 * modes' own (not walked here) */
#define FINDER_DOCS	(FINDER_TEXT + 1)

/* a result: a file (its index in the walk), with its score (a match of
 * its path) or a line and column (a match of its text) */
struct result {
	int file, score, len;	/* len: of its path */
	pos_t line, col;
};

void finder_start(int mode);	/* a walk from the project's root */
void finder_query(const char *query);	/* the results again, for it */
void finder_stop(void);
int finder_mode(void);		/* FINDER_NONE: stopped */
int finder_count(void);
const struct result *finder_result(int i);
void finder_path(int file, char *out, int max);	/* the full path of a file */
const char *finder_bad(void);	/* the pattern is not one: why; 0 */
int finder_busy(void);		/* work to do while idle */
/* some of it, until key_waits says a key waits (or a slice of time) */
void finder_work(int (*key_waits)(void));
/* result i opened: its file, at its line (a match of the text); the
 * finder stopped: 0 if it could not be */
int finder_open_result(int i);

/* --- preview.c: a file shown as it is, not opened ------------------------ */

enum { PV_NONE, PV_TEXT, PV_BINARY, PV_UNREAD };
/* the bytes before the lines shown lexed (their colours right), at most */
#define PREVIEW_LEX_BACK	((pos_t)256 << 10)
int preview_load(const char *path);	/* kept while it is the one shown: PV_* */
struct buf *preview_buf(void);	/* its text */
int preview_lang(void);
/* the first line shown of h rows with line in the middle, moved *scroll
 * lines by the wheel (kept within the text) */
pos_t preview_first(pos_t line, int h, long *scroll);
void preview_forget(void);	/* the file it read, let go */

/* --- vcs.c: what git keeps of a work tree, from its index ----------------
 *
 * No git run: its index read (again when it changed), the files compared
 * with what it keeps of them. */
enum { VCS_CLEAN, VCS_UNTRACKED, VCS_MODIFIED };	/* the worse, the larger */
/* the work tree of folder top (ended by a '/', a .git in it): its index
 * read, 0 if none */
int vcs_open(const char *top);
void vcs_pass(void);		/* the files looked at again, when asked of */
/* a file or a folder of the work tree opened, rel from its folder:
 * VCS_UNTRACKED when the index has none (of a folder: none under it) */
int vcs_status(const char *rel, int isdir);
/* what the index keeps of file rel (as vcs_status has it), malloc'ed (*n
 * bytes): 0 if none */
unsigned char *vcs_blob(const char *rel, size_t *n);
/* the work tree path is in (a .git in one of its folders): that folder,
 * ended by a '/', in top; 0 if none */
int vcs_top(const char *path, char *top);
/* the index of the work tree vcs_open read (to watch it): "" if none */
const char *vcs_index_path(void);
/* objects.c: an object of the repository (its folder of objects, ended by
 * a '/'), loose or in a pack: its type (1 commit, 2 tree, 3 blob, 4 tag)
 * and its bytes, malloc'ed; 0 if not found or not read */
unsigned char *git_object(const char *objects, const unsigned char *hash, int hlen, int *type, size_t *n);

/* --- diff.c: two texts compared a line at a time -------------------------- */

struct diff_text {
	const char *s;		/* not kept: the caller's */
	size_t n;
	int nlines;
	size_t *start, *len;	/* of each line, its newline not counted */
	unsigned *hash;
};
/* a row: a line of each side (-1: none there, a gap), changed or the same */
struct diff_row {
	int a, b;
	char changed;
};
struct diff {
	struct diff_text a, b;	/* a: the first text (the one kept), b: the second */
	struct diff_row *row;
	int nrows, cap;
	int nchanges;		/* the runs of changed rows */
	char whole;		/* too many edits: the middle all said changed */
};
int diff_make(struct diff *d, const char *a, size_t an, const char *b, size_t bn);	/* 0: no memory */
void diff_free(struct diff *d);

/* --- tree.c: a folder as a tree, and what is done to files ----------------
 *
 * The Explorer of both modes (wmed's, wmedit's side bar).  The folders
 * first, then by name in any case; a folder read when it is opened, read
 * again (tree_reload) with what was open kept open.  The hidden names
 * (.x) only with show_hidden; what .gitignore leaves out only with
 * show_ignored. */
struct tnode {
	struct tnode *up, **kid;	/* kid: of a folder read */
	int nkid, depth;	/* depth: 0 in the root's folder */
	int idx;		/* found by the search: its index */
	char dir, open, loaded, kept;
	char excluded;		/* a rule of .gitignore leaves it out (or what it is in) */
	char ignored;		/* excluded and not tracked by git (or in .git): shown dimmer */
	char vcs;		/* VCS_*: new, modified (a folder: what is in it) */
	char name[1];		/* the root, and what a search found: the whole path */
};

struct tree {
	struct tnode *root;
	struct tnode **rows;	/* those shown (tree_rows); a 0 is .. */
	unsigned char *match;	/* the search: the row matches (else a folder it is in) */
	int nrows, rowcap;
	/* the search: what is under the root, a folder at a time */
	struct tnode **found;
	int *score;
	int nfound, foundcap, scored;
	char **queue;
	int qhead, qn, qcap;
	char walking, wstale, full;
	char lastq[256];
	int built, nbuilt;	/* the search's rows: made from this many found (-1: to be made), so many */
};

int tree_set_root(struct tree *t, const char *dir);	/* 0: not a folder (said) */
void tree_free(struct tree *t);		/* all of it; t empty again */
/* the rows: the folders open, in order (dotdot: .. first, but at the root
 * of all); a query: what matches under the root, the best first, as found
 * so far (tree_walk finds more) */
void tree_rows(struct tree *t, const char *query, int dotdot);
int tree_row_of(const struct tree *t, const char *path);	/* -1: none */
void tree_reload(struct tree *t);	/* read again (the rows: made again) */
void tree_reveal(struct tree *t, const char *path);	/* the folders down to it opened */
void tree_load(struct tnode *n);	/* the entries of folder n read (again) */
void tree_set_open(struct tnode *n, int open);	/* a folder opened (read) or closed */
void tree_collapse(struct tree *t);	/* every folder closed */
void tree_path(const struct tnode *n, char *out);	/* its whole path */
const char *tree_rel(const struct tree *t, const struct tnode *n);	/* from the root */
/* the search's walk for up to ms (or until stop says so): 1 if more */
int tree_walk(struct tree *t, long ms, int (*stop)(void));

int fs_within(const char *path, const char *dir);	/* path is dir or in it */
void fs_parent(const char *path, char *out);	/* the folder it is in */
int fs_bad_name(const char *name);	/* not a name of a file (said): 1 */
/* a free name next to was: "name (copy).ext", "name (copy 2).ext"...: 0 if none */
int fs_copy_name(const char *was, char *out);
/* from copied or moved to to (its new name; onto itself: a copy under a
 * free name); the documents moved with it; done: where it went (or ""):
 * 0 if not (said why) */
int fs_transfer(const char *from, const char *to, int move, char *done);
void fs_untitled(const char *dir, char *out);	/* Untitled-N.txt free in dir */
int fs_make_file(const char *path);	/* empty, none there before: 0 (said) */
void fs_docs_moved(const char *from, const char *to);	/* their paths now */
/* not to go to the Trash nor to be deleted (said): the project's folder,
 * the home, a file open or a folder with one in it */
int fs_trash_refused(const char *path);
void fs_size_text(pos_t n, char *out);	/* "1.5 MB (1,572,864 bytes)" */

#endif
