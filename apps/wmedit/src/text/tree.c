/* A folder as a tree (project.h, tree_*): its folders opened and closed,
 * read when opened, in order (the folders first, then by name in any
 * case); the rows it shows; a search of all that is under it, a folder
 * at a time, by a fuzzy match of the path.  And what is done to files
 * and folders, with no screen (fs_*): copied or moved under a free name,
 * a new file, a name checked; the documents follow what is moved.
 *
 * The Explorer of both modes is made of it: wmed's (console/explorer.c)
 * and wmedit's side bar (wings/sidebar.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "project.h"
#include "../core/mem.h"
#include "../lang/lang.h"

#define _(text)	text_tr(text)

#define FOUND_MAX	300000	/* the search: the most entries found */
#define SEARCH_ROWS	1000	/* the search: the most rows, the best */

/* --- the nodes ----------------------------------------------------------- */

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* the folders first, then by name (any case, then as bytes) */
static int
order(int adir, const char *a, int bdir, const char *b)
{
	const char *p = a, *q = b;

	if(adir != bdir)
		return adir ? -1 : 1;
	for(; *p && lower((unsigned char)*p) == lower((unsigned char)*q); p++, q++)
		;
	if(lower((unsigned char)*p) != lower((unsigned char)*q))
		return lower((unsigned char)*p) - lower((unsigned char)*q);
	return strcmp(a, b);
}

static int
by_order(const void *a, const void *b)
{
	const struct tnode *x = *(struct tnode *const *)a, *y = *(struct tnode *const *)b;

	return order(x->dir, x->name, y->dir, y->name);
}

/* the kid of n of that name and kind, -1 if none (they are in order) */
static int
find_kid(const struct tnode *n, const char *name, int dir)
{
	int lo = 0, hi = n->nkid - 1, m, c;

	while(lo <= hi) {
		m = (lo + hi) / 2;
		c = order(dir, name, n->kid[m]->dir, n->kid[m]->name);
		if(c == 0)
			return m;
		if(c < 0)
			hi = m - 1;
		else
			lo = m + 1;
	}
	return -1;
}

static struct tnode *
node_new(struct tnode *up, const char *name, int dir)
{
	size_t n = strlen(name);
	struct tnode *p = malloc(sizeof *p + n);

	if(p == 0)
		return 0;
	memset(p, 0, sizeof *p);
	p->up = up;
	p->dir = (char)dir;
	p->depth = up ? up->depth + 1 : -1;
	memcpy(p->name, name, n + 1);
	return p;
}

static void
node_free(struct tnode *n)
{
	int i;

	if(n == 0)
		return;
	for(i = 0; i < n->nkid; i++)
		node_free(n->kid[i]);
	free(n->kid);
	free(n);
}

void
tree_path(const struct tnode *n, char *out)
{
	char up[PATH_MAX_ + 2];

	if(n->up == 0) {
		strcpy(out, n->name);
		return;
	}
	tree_path(n->up, up);
	path_join(out, up, n->name);
}

/* a folder of the repository (rel from its folder, ended by a '/') not in
 * its index: new to git only when something in it is not left out (ig:
 * the rules of the folders it is in; its own, added a while) */
static int
untracked_in(struct ignore *ig, const char *repo, const char *rel)
{
	size_t used = ig->used;
	int n = ig->n;
	char path[PATH_MAX_ + 2], name[PATH_MAX_ + 2], kid[PATH_MAX_ + 2];
	int isdir, any = 0;

	if(strlen(repo) + strlen(rel) + 1 > sizeof path)
		return 0;
	strcpy(path, repo);
	strcat(path, rel);
	ignore_folder(ig, repo, rel);
	if(dir_open(path)) {
		while(!any && dir_next(name, PATH_MAX_, &isdir)) {
			if(strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || strcmp(name, ".git") == 0 ||
			   strlen(rel) + strlen(name) + 1 > sizeof kid)
				continue;
			strcpy(kid, rel);
			strcat(kid, name);
			any = !ignore_match(ig, kid, isdir);
		}
		dir_close();
	}
	ig->used = used;	/* its own rules taken off */
	ig->n = n;
	return any;
}

/* the entries of folder n that .gitignore (or .ignore, .git/info/exclude)
 * leave out, from the root's folder down to n's, and .git: marked (a
 * folder's, all that is in it), but those git tracks; what git says of
 * each (new, modified), and of the folders n is in */
static void
mark_ignored(struct tnode *n)
{
	struct tnode *chain[256], *r;
	struct ignore ig;
	char root[PATH_MAX_ + 2], repo[PATH_MAX_ + 2], rel[PATH_MAX_ + 2], kid[PATH_MAX_ + 2];
	size_t len, cut;
	int depth = 0, i, found, worst = VCS_CLEAN;

	for(r = n; r && depth < 256; r = r->up)
		chain[depth++] = r;
	if(r)		/* too deep: none */
		return;
	r = chain[depth - 1];
	len = strlen(r->name);
	if(len + 2 > sizeof root)
		return;
	memcpy(root, r->name, len + 1);
	if(len == 0 || root[len - 1] != '/')
		strcat(root, "/");
	memset(&ig, 0, sizeof ig);
	/* the repository the root is in (.git above it): its rules, from its
	   own folder down to the root's */
	strcpy(repo, root);
	for(cut = strlen(repo) - 1; cut > 0; ) {
		char probe[PATH_MAX_ + 8];

		memcpy(probe, repo, cut + 1);
		strcpy(probe + cut + 1, ".git");
		if(file_kind(probe) != 0)
			break;
		while(cut > 0 && repo[cut - 1] != '/')	/* the folder above */
			cut--;
		if(cut > 0)
			cut--;
	}
	found = cut > 0;
	if(cut == 0)		/* none: the root's own rules */
		cut = strlen(root) - 1;
	repo[cut + 1] = 0;
	strcpy(rel, root + cut + 1);	/* the root from the repository's folder */
	if(found && !vcs_open(repo))
		found = 0;
	ignore_folder(&ig, repo, "");
	for(i = 0; rel[i]; i++)
		if(rel[i] == '/') {
			char c = rel[i + 1];

			rel[i + 1] = 0;
			ignore_folder(&ig, repo, rel);
			rel[i + 1] = c;
		}
	for(i = depth - 2; i >= 0; i--) {	/* the folders under the root, down to n */
		if(strlen(rel) + strlen(chain[i]->name) + 2 > sizeof rel)
			break;
		strcat(rel, chain[i]->name);
		strcat(rel, "/");
		ignore_folder(&ig, repo, rel);
	}
	for(i = 0; i < n->nkid; i++) {
		struct tnode *k = n->kid[i];

		if(strlen(rel) + strlen(k->name) + 1 > sizeof kid)
			continue;
		strcpy(kid, rel);
		strcat(kid, k->name);
		k->excluded = (char)(n->excluded || strcmp(k->name, ".git") == 0 ||
				     ignore_match(&ig, kid, k->dir));
		k->vcs = (char)(found ? vcs_status(kid, k->dir) : VCS_CLEAN);
		if(k->vcs == VCS_UNTRACKED && k->dir && !k->excluded) {
			strcat(kid, "/");
			if(!untracked_in(&ig, repo, kid))
				k->vcs = VCS_CLEAN;	/* empty, or all of it left out: git does not show it */
		}
		k->ignored = (char)(k->excluded && (!found || k->vcs == VCS_UNTRACKED || strcmp(k->name, ".git") == 0));
		if(k->ignored)
			k->vcs = VCS_CLEAN;
		if(k->vcs > worst)
			worst = k->vcs;
	}
	ignore_free(&ig);
	for(r = n; r && worst > VCS_CLEAN; r = r->up)	/* the folders it is in show it */
		if(r->vcs < worst)
			r->vcs = (char)worst;
}

/* the entries of folder n read (again): the ones it had kept, with what
 * was open in them */
void
tree_load(struct tnode *n)
{
	char path[PATH_MAX_ + 2], name[PATH_MAX_ + 2];
	struct tnode **kid = 0, **k, *p;
	int nk = 0, cap = 0, isdir, i;

	n->loaded = 1;
	tree_path(n, path);
	if(dir_open(path)) {
		while(dir_next(name, PATH_MAX_, &isdir)) {
			if(strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
				continue;
			if(name[0] == '.' && !show_hidden)
				continue;
			if((i = find_kid(n, name, isdir)) >= 0 && !n->kid[i]->kept) {
				p = n->kid[i];
				p->kept = 1;
			} else if((p = node_new(n, name, isdir)) == 0)
				break;
			if(nk == cap) {
				cap = cap ? cap * 2 : 64;
				if((k = realloc(kid, (size_t)cap * sizeof *kid)) == 0) {
					if(!p->kept)
						free(p);
					break;
				}
				kid = k;
			}
			kid[nk++] = p;
		}
		dir_close();
	}
	for(i = 0; i < n->nkid; i++)	/* those that are gone */
		if(!n->kid[i]->kept)
			node_free(n->kid[i]);
	free(n->kid);
	for(i = 0; i < nk; i++)
		kid[i]->kept = 0;
	if(nk > 1)
		qsort(kid, (size_t)nk, sizeof *kid, by_order);
	n->kid = kid;
	n->nkid = nk;
	mark_ignored(n);
	if(!show_ignored) {	/* what .gitignore leaves out, not shown */
		for(i = nk = 0; i < n->nkid; i++)
			if(n->kid[i]->ignored)
				node_free(n->kid[i]);
			else
				n->kid[nk++] = n->kid[i];
		n->nkid = nk;
	}
}

/* the folders open read again; those closed, when they are opened */
static void
reload(struct tnode *n)
{
	int i;

	if(!n->dir || !n->loaded)
		return;
	if(n->up && !n->open) {
		n->loaded = 0;
		return;
	}
	tree_load(n);
	for(i = 0; i < n->nkid; i++)
		reload(n->kid[i]);
}

/* --- the rows ------------------------------------------------------------ */

static void
add_row(struct tree *t, struct tnode *n, int match)
{
	struct tnode **r;
	unsigned char *m;

	if(t->nrows == t->rowcap) {
		int cap = t->rowcap ? t->rowcap * 2 : 256;

		r = realloc(t->rows, (size_t)cap * sizeof *t->rows);
		if(r)
			t->rows = r;
		m = realloc(t->match, (size_t)cap);
		if(m)
			t->match = m;
		if(r == 0 || m == 0)
			return;
		t->rowcap = cap;
	}
	t->match[t->nrows] = (unsigned char)match;
	t->rows[t->nrows++] = n;
}

/* the rows of what is in n (the search: what matches, and the folders it
 * is in): 1 if one */
static int
build(struct tree *t, struct tnode *n, int searching)
{
	int i, at, m, any = 0;
	struct tnode *k;

	for(i = 0; i < n->nkid; i++) {
		k = n->kid[i];
		at = t->nrows;
		m = !searching || fz_score(k->name, (int)strlen(k->name)) >= 0;
		add_row(t, k, m);
		if(k->dir && k->open) {
			if(!k->loaded)
				tree_load(k);
			if(build(t, k, searching))
				any = 1;	/* its rows stay, and it with them */
			else if(!m)
				t->nrows = at;
		} else if(!m)
			t->nrows = at;
		any |= m;
	}
	return any;
}

/* --- the search ---------------------------------------------------------- */

/* what was found let go (the rows that show it with it) */
static void
search_free(struct tree *t)
{
	int i;

	t->nrows = 0;
	for(i = 0; i < t->nfound; i++)
		node_free(t->found[i]);
	t->nfound = t->scored = 0;
	for(i = t->qhead; i < t->qn; i++)
		free(t->queue[i]);
	t->qhead = t->qn = 0;
	t->walking = t->full = 0;
	t->wstale = 1;
	t->built = -1;
}

static void
queue_push(struct tree *t, const char *path)
{
	char **q, *p;

	if(t->qn == t->qcap) {
		if(t->qhead > 0) {	/* the room of those read */
			memmove(t->queue, t->queue + t->qhead, (size_t)(t->qn - t->qhead) * sizeof *t->queue);
			t->qn -= t->qhead;
			t->qhead = 0;
		}
		if(t->qn == t->qcap) {
			int cap = t->qcap ? t->qcap * 2 : 256;

			if((q = realloc(t->queue, (size_t)cap * sizeof *t->queue)) == 0)
				return;
			t->queue = q;
			t->qcap = cap;
		}
	}
	if((p = malloc(strlen(path) + 1)) == 0)
		return;
	strcpy(p, path);
	t->queue[t->qn++] = p;
}

static void
found_add(struct tree *t, const char *path, int dir)
{
	struct tnode **f, *n;
	int *sc;

	if(t->nfound >= FOUND_MAX) {
		t->full = 1;
		t->walking = 0;
		return;
	}
	if(t->nfound == t->foundcap) {
		int cap = t->foundcap ? t->foundcap * 2 : 1024;

		f = realloc(t->found, (size_t)cap * sizeof *t->found);
		if(f)
			t->found = f;
		sc = realloc(t->score, (size_t)cap * sizeof *t->score);
		if(sc)
			t->score = sc;
		if(f == 0 || sc == 0) {
			t->walking = 0;
			return;
		}
		t->foundcap = cap;
	}
	if((n = node_new(0, path, dir)) == 0)
		return;
	n->depth = 0;
	n->idx = t->nfound;
	t->found[t->nfound++] = n;
}

static void
search_start(struct tree *t)
{
	search_free(t);
	queue_push(t, t->root->name);
	t->walking = 1;
	t->wstale = 0;
}

/* the next folder read: what is in it found, its folders to be read
 * (a link to a folder is not: the walk never loops) */
static void
search_dir(struct tree *t)
{
	char name[PATH_MAX_], path[PATH_MAX_ + 2], *dir = t->queue[t->qhead++];
	int kind, isdir;

	if(dir_open(dir)) {
		while(t->walking && (kind = dir_entry(name, sizeof name)) != DK_END) {
			if(strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
				continue;
			if(name[0] == '.' && !show_hidden)
				continue;
			path_join(path, dir, name);
			isdir = kind == DK_DIR || (kind == DK_OTHER && file_kind(path) == 2);
			found_add(t, path, isdir);
			if(kind == DK_DIR)
				queue_push(t, path);
		}
		dir_close();
	}
	free(dir);
	if(t->qhead >= t->qn)
		t->walking = 0;
}

int
tree_walk(struct tree *t, long ms, int (*stop)(void))
{
	long t0 = plat_ms();

	while(t->walking && !(stop && stop()) && plat_ms() - t0 < ms)
		search_dir(t);
	return t->walking;
}

const char *
tree_rel(const struct tree *t, const struct tnode *n)
{
	const char *p = n->name + strlen(t->root->name);

	if(n->up)	/* a node of the tree: its own name */
		return n->name;
	while(issep(*p))
		p++;
	return p;
}

/* the better first; then the shorter path; then the nearer, as found */
static const int *sort_score;

static int
by_score(const void *a, const void *b)
{
	const struct tnode *x = *(struct tnode *const *)a, *y = *(struct tnode *const *)b;
	size_t lx, ly;

	if(sort_score[x->idx] != sort_score[y->idx])
		return sort_score[x->idx] > sort_score[y->idx] ? -1 : 1;
	lx = strlen(x->name);
	ly = strlen(y->name);
	if(lx != ly)
		return lx < ly ? -1 : 1;
	return x->idx - y->idx;
}

/* the best k of rows[0..n) first, in no order (k < n) */
static void
best_first(struct tnode **rows, int n, int k)
{
	int lo = 0, hi = n - 1, i, j;
	struct tnode *pivot, *x;

	while(lo < hi) {
		pivot = rows[lo + (hi - lo) / 2];
		i = lo;
		j = hi;
		while(i <= j) {
			while(by_score(&rows[i], &pivot) < 0)
				i++;
			while(by_score(&rows[j], &pivot) > 0)
				j--;
			if(i <= j) {
				x = rows[i];
				rows[i++] = rows[j];
				rows[j--] = x;
			}
		}
		if(k <= j)
			hi = j;
		else if(k >= i)
			lo = i;
		else
			return;
	}
}

/* the rows of the search: what matches, the best first (SEARCH_ROWS at
 * most); made again only when the query or what was found changed */
static void
search_rows(struct tree *t, const char *query)
{
	const char *r;
	int i, narrower;

	if(t->wstale)
		search_start(t);
	if(strcmp(t->lastq, query) != 0) {
		/* more of the same query: only what matched may still match */
		narrower = t->lastq[0] && strncmp(query, t->lastq, strlen(t->lastq)) == 0;
		strncpy(t->lastq, query, sizeof t->lastq - 1);
		t->lastq[sizeof t->lastq - 1] = 0;
		fz_set(query);
		for(i = 0; i < t->scored; i++)
			if(!narrower || t->score[i] >= 0) {
				r = tree_rel(t, t->found[i]);
				t->score[i] = fz_score(r, (int)strlen(r));
			}
		t->built = -1;
	} else if(t->built == t->nfound && t->scored == t->nfound) {
		t->nrows = t->nbuilt;	/* as they were */
		return;
	}
	fz_set(query);
	for(; t->scored < t->nfound; t->scored++) {
		r = tree_rel(t, t->found[t->scored]);
		t->score[t->scored] = fz_score(r, (int)strlen(r));
	}
	t->nrows = 0;
	for(i = 0; i < t->nfound; i++)
		if(t->score[i] >= 0)
			add_row(t, t->found[i], 1);
	sort_score = t->score;
	if(t->nrows > SEARCH_ROWS) {
		best_first(t->rows, t->nrows, SEARCH_ROWS);
		t->nrows = SEARCH_ROWS;
	}
	if(t->nrows > 1)
		qsort(t->rows, (size_t)t->nrows, sizeof *t->rows, by_score);
	t->built = t->nfound;
	t->nbuilt = t->nrows;
}

void
tree_rows(struct tree *t, const char *query, int dotdot)
{
	t->nrows = 0;
	if(t->root == 0)
		return;
	if(query && query[0]) {
		search_rows(t, query);
		return;
	}
	t->built = -1;
	/* not at the root of all: .. first, if asked */
	if(dotdot && t->root->name[rootlen(t->root->name)] != 0)
		add_row(t, 0, 1);
	if(!t->root->loaded)
		tree_load(t->root);
	build(t, t->root, 0);
}

int
tree_row_of(const struct tree *t, const char *path)
{
	char p[PATH_MAX_ + 2];
	int r;

	for(r = 0; r < t->nrows; r++)
		if(t->rows[r]) {
			tree_path(t->rows[r], p);
			if(strcmp(p, path) == 0)
				return r;
		}
	return -1;
}

/* --- the tree ------------------------------------------------------------ */

int
tree_set_root(struct tree *t, const char *dir)
{
	char path[PATH_MAX_ + 2];
	struct tnode *n;

	strcpy(path, dir);
	path_normalize(path);
	if(path[0] == 0)
		path[0] = path_sep, path[1] = 0;
	if(file_kind(path) != 2) {
		error(_("No such folder: "), path);
		return 0;
	}
	if((n = node_new(0, path, 1)) == 0) {
		error(_("Out of memory"), 0);
		return 0;
	}
	search_free(t);	/* the search was of the one before */
	node_free(t->root);
	t->root = n;
	t->root->open = 1;
	return 1;
}

void
tree_free(struct tree *t)
{
	search_free(t);
	node_free(t->root);
	free(t->rows);
	free(t->match);
	free(t->found);
	free(t->score);
	free(t->queue);
	memset(t, 0, sizeof *t);
	t->wstale = 1;
	t->built = -1;
}

void
tree_reload(struct tree *t)
{
	if(t->root == 0)
		return;
	t->nrows = 0;	/* their nodes may go: none until made again */
	t->built = -1;
	vcs_pass();	/* the files looked at again */
	t->root->vcs = VCS_CLEAN;
	reload(t->root);
	if(t->nfound || t->walking)
		search_free(t);	/* the search: looked for again */
}

void
tree_reveal(struct tree *t, const char *path)
{
	char name[PATH_MAX_];
	const char *s, *e;
	struct tnode *n = t->root;
	int i;

	if(n == 0 || !fs_within(path, n->name))
		return;
	s = path + strlen(n->name);
	for(;;) {
		while(issep(*s))
			s++;
		if(*s == 0)
			break;
		for(e = s; *e && !issep(*e); e++)
			;
		memcpy(name, s, (size_t)(e - s));
		name[e - s] = 0;
		if(!n->loaded)
			tree_load(n);
		if((i = find_kid(n, name, 1)) < 0 && (i = find_kid(n, name, 0)) < 0)
			break;
		n = n->kid[i];
		if(*e && n->dir)
			n->open = 1;
		s = e;
	}
}

void
tree_set_open(struct tnode *n, int open)
{
	if(!n->dir)
		return;
	n->open = (char)(open != 0);
	if(n->open && !n->loaded)
		tree_load(n);
}

static void
close_all(struct tnode *n)
{
	int i;

	for(i = 0; i < n->nkid; i++)
		if(n->kid[i]->dir) {
			n->kid[i]->open = 0;
			close_all(n->kid[i]);
		}
}

void
tree_collapse(struct tree *t)
{
	if(t->root)
		close_all(t->root);
}

/* --- files and folders --------------------------------------------------- */

int
fs_within(const char *path, const char *dir)
{
	size_t n = strlen(dir);

	while(n > rootlen(dir) && issep(dir[n - 1]))
		n--;
	if(strncmp(path, dir, n) != 0)
		return 0;
	return path[n] == 0 || issep(path[n]) || n == rootlen(dir);
}

void
fs_parent(const char *path, char *out)
{
	size_t n;

	strcpy(out, path);
	n = (size_t)(path_last(out) - out);
	while(n > rootlen(out) && issep(out[n - 1]))
		n--;
	out[n] = 0;
}

void
fs_docs_moved(const char *from, const char *to)
{
	size_t n = strlen(from), k = strlen(to), r;
	struct doc *d;
	char *p;

	for(d = docs; d; d = d->next)
		if(d->path && fs_within(d->path, from)) {
			r = strlen(d->path + n);
			if((p = mem_alloc(k + r + 1)) == 0)
				continue;
			memcpy(p, to, k);
			memcpy(p + k, d->path + n, r + 1);
			mem_free(d->path);
			d->path = p;
			strncpy(d->name, path_last(p), sizeof d->name - 1);
			d->name[sizeof d->name - 1] = 0;
			d->lang = (unsigned char)lang_detect(p);
			d->b.stamp = file_stamp(p);
			bar_stale = rows_stale = 1;
		}
}

/* what is not to be moved: said, 1 */
static int
move_refused(const char *path)
{
	char cwd[PATH_MAX_];
	const char *home = getenv("HOME");

	plat_cwd(cwd, sizeof cwd);
	if(fs_within(cwd, path)) {
		error(_("The project's folder is in it: "), path);
		return 1;
	}
	if(home && fs_within(home, path)) {
		error(_("The home folder is in it: "), path);
		return 1;
	}
	return 0;
}

int
fs_bad_name(const char *name)
{
	const char *p;

	for(p = name; *p; p++)
		if(issep(*p))
			break;
	if(*name == 0 || *p || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
		error(_("Not a name for a file or a folder: "), name);
		return 1;
	}
	return 0;
}

static void
why(const char *what, const char *reason, const char *path)
{
	char msg[260];

	snprintf(msg, sizeof msg, "%s (%.120s): ", what, reason);
	error(msg, path);
}

int
fs_trash_refused(const char *path)
{
	char cwd[PATH_MAX_];
	const char *home = getenv("HOME");
	struct doc *d;

	if(file_kind(path) != 2) {	/* a file: open, with no changes not saved */
		for(d = docs; d; d = d->next)
			if(d->path && strcmp(d->path, path) == 0 && buf_dirty(&d->b)) {
				error(_("The file has changes not saved: "), path);
				return 1;
			}
		return 0;
	}
	plat_cwd(cwd, sizeof cwd);
	if(fs_within(cwd, path)) {
		error(_("The project's folder is in it: "), path);
		return 1;
	}
	if(home && fs_within(home, path)) {
		error(_("The home folder is in it: "), path);
		return 1;
	}
	for(d = docs; d; d = d->next)
		if(d->path && fs_within(d->path, path) && buf_dirty(&d->b)) {
			error(_("A file with changes not saved is in it: "), d->path);
			return 1;
		}
	return 0;
}

void
fs_size_text(pos_t n, char *out)
{
	static const char *const unit[] = { "KB", "MB", "GB", "TB" };
	char d[32];
	pos_t v = n, frac = 0;
	int u = -1, len, i, o = 0;

	while(v >= 1024 && u < 3) {
		frac = v % 1024 * 10 / 1024;
		v /= 1024;
		u++;
	}
	out[0] = 0;
	if(u >= 0) {
		udec(out, v);
		strcat(out, ".");
		udec(out + strlen(out), frac);
		strcat(out, " ");
		strcat(out, unit[u]);
		strcat(out, " (");
	}
	len = udec(d, n);
	o = (int)strlen(out);
	for(i = 0; i < len; i++) {	/* the thousands apart */
		if(i && (len - i) % 3 == 0)
			out[o++] = ',';
		out[o++] = d[i];
	}
	out[o] = 0;
	strcat(out, " ");
	strcat(out, n == 1 ? _("byte") : _("bytes"));
	if(u >= 0)
		strcat(out, ")");
}

int
fs_copy_name(const char *was, char *out)
{
	char path[PATH_MAX_ + 2], num[16];
	const char *name, *dot;
	size_t stem;
	int i;

	strcpy(path, was);	/* out may be was */
	name = path_last(path);
	dot = strrchr(name, '.');
	if(dot == 0 || dot == name || file_kind(path) == 2)
		dot = name + strlen(name);
	stem = (size_t)(dot - path);
	for(i = 1; i < 1000; i++) {
		if(stem + strlen(dot) + 20 >= PATH_MAX_)
			return 0;
		memcpy(out, path, stem);
		strcpy(out + stem, " (copy");
		if(i > 1) {
			num[0] = ' ';
			udec(num + 1, (pos_t)i);
			strcat(out, num);
		}
		strcat(out, ")");
		strcat(out, dot);
		if(file_kind(out) == 0)
			return 1;
	}
	return 0;
}

int
fs_transfer(const char *from, const char *to, int move, char *done)
{
	char dst[PATH_MAX_ + 2];
	const char *r;

	strcpy(dst, to);
	if(done)
		done[0] = 0;
	if(strcmp(from, dst) == 0) {
		if(move)
			return 1;	/* there already */
		if(!fs_copy_name(from, dst)) {
			error(_("No name is free for a copy of "), from);
			return 0;
		}
	}
	if(fs_within(dst, from)) {
		error(move ? _("A folder cannot be moved into itself: ") :
		    _("A folder cannot be copied into itself: "), from);
		return 0;
	}
	if(file_kind(dst) != 0) {
		error(_("There is one of that name already: "), dst);
		return 0;
	}
	if(move && move_refused(from))
		return 0;
	if((r = move ? plat_move(from, dst) : plat_copy(from, dst)) != 0) {
		why(move ? _("Cannot move") : _("Cannot copy"), r, from);
		return 0;
	}
	if(move)
		fs_docs_moved(from, dst);
	if(done)
		strcpy(done, dst);
	return 1;
}

void
fs_untitled(const char *dir, char *out)
{
	char path[PATH_MAX_ + 2];
	int i;

	for(i = 1; i < 10000; i++) {
		strcpy(out, "Untitled-");
		udec(out + strlen(out), (pos_t)i);
		strcat(out, ".txt");
		path_join(path, dir, out);
		if(file_kind(path) == 0)
			return;
	}
}

int
fs_make_file(const char *path)
{
	int h;

	if(file_kind(path) != 0) {
		error(_("There is one of that name already: "), path);
		return 0;
	}
	if((h = file_open(path, 1)) < 0 || file_close(h) != 0) {
		error(_("Cannot make the file: "), path);
		return 0;
	}
	return 1;
}
