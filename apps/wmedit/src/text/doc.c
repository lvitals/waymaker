/* The documents: opened, saved, closed, read again; the errors to say;
 * the project's folder. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "text.h"
#include "project.h"
#include "../core/path.h"
#include "../core/mem.h"

#define _(text)	text_tr(text)

int ndocs;
char no_line_numbers;
char *errors[ERR_MAX];
int nerr;
char project_dir[PATH_MAX_];

static const char *
as_is(const char *msgid)
{
	return msgid;
}

const char *(*text_tr)(const char *msgid) = as_is;

void
error(const char *msg, const char *name)
{
	size_t n = strlen(msg), k = name ? strlen(name) : 0;
	char *s;

	if((s = mem_alloc(n + k + 1)) == 0)
		return;
	memcpy(s, msg, n);
	if(k)
		memcpy(s + n, name, k);
	s[n + k] = 0;
	if(nerr == ERR_MAX)	/* the oldest goes */
		error_drop();
	errors[nerr++] = s;
	face_again();
}

void
error_drop(void)
{
	int i;

	if(nerr == 0)
		return;
	mem_free(errors[0]);
	for(i = 1; i < nerr; i++)
		errors[i - 1] = errors[i];
	nerr--;
}

/* --- the documents ------------------------------------------------------- */

struct doc *docs;

static void
set_path(const char *path)
{
	char *p = mem_strdup(path);

	if(p == 0)
		return;
	mem_free(D->path);
	D->path = p;
	strncpy(D->name, path_last(p), sizeof D->name - 1);
	D->name[sizeof D->name - 1] = 0;
}

/* once, when the file is opened or saved: not while typing. */
static void
doc_language(void)
{
	D->lang = (unsigned char)lang_detect(D->path ? D->path : D->name);
	bar_stale = 1;
}

/* a new document, active, with an empty text: 0 without memory */
static int
doc_add(void)
{
	rows_stale = 1;
	struct doc *d = mem_alloc(sizeof *d);

	if(d == 0) {
		error(_("Out of memory"), 0);
		return 0;
	}
	memset(d, 0, sizeof *d);
	d->next = docs;
	docs = d;
	B = &d->b;
	ndocs++;
	buf_init();
	D->anchor = POS_NONE;
	D->mark = POS_NONE;
	D->pref = -1;
	settings_apply(D);
	face_again();
	return 1;
}

void
doc_new(void)
{
	int n = 0;
	char *p;
	struct doc *o;

	for(o = docs; o; o = o->next)
		if(o->counter > n)
			n = o->counter;
	if(!doc_add())
		return;
	D->counter = n + 1;
	strcpy(D->name, "Untitled-");
	p = D->name + strlen(D->name);
	if(D->counter >= 10)
		*p++ = (char)('0' + D->counter / 10 % 10);
	*p++ = (char)('0' + D->counter % 10);
	strcpy(p, ".txt");
	doc_language();
}

int
doc_open(const char *path)
{
	int r, kind = file_kind(path);
	struct doc *d;

	for(d = docs; d; d = d->next)
		if(d->path && strcmp(d->path, path) == 0) {
			doc_activate(d);
			return 1;
		}
	if(kind == 2) {
		error(_("Is a directory: "), path);
		return 0;
	}
	/* a pristine Untitled one gives its place */
	if(docs && !D->path && !buf_dirty(B) && buf_len() == 0)
		doc_close();
	jump_push();	/* where it was in the one it leaves */
	if(!doc_add())
		return 0;
	set_path(path);
	if(kind == 1) {
		r = buf_load(path, ENC_AUTO);
		if(r == B_NOFILE) {
			error(_("Cannot open "), path);
			doc_close();
			return 0;
		}
		if(r == B_NOMEM)
			error(_("Out of memory, the file was cut: "), path);
	}
	doc_language();
	return 1;
}

void
doc_close(void)
{
	rows_stale = 1;
	if(docs == 0)
		return;
	jump_forget(D);
	buf_free();
	mem_free(D->path);
	mem_free(D->mc);
	ndocs--;
	{
		struct doc *d = docs;

		docs = d->next;
		mem_free(d);
		B = docs ? &docs->b : 0;
	}
	face_again();
}

/* d first in docs, the active one (no jump: not the user's going there) */
static void
to_front(struct doc *d)
{
	struct doc **pp;

	for(pp = &docs; *pp && *pp != d; pp = &(*pp)->next)
		;
	if(*pp == 0 || d == docs)
		return;
	*pp = d->next;
	d->next = docs;
	docs = d;
	B = &d->b;
}

void
doc_close_within(const char *path)
{
	struct doc *d, *was = docs;
	int closed;

	do {
		closed = 0;
		for(d = docs; d; d = d->next)
			if(d->path && fs_within(d->path, path)) {
				if(d == was)
					was = 0;
				to_front(d);
				doc_close();
				closed = 1;
				break;
			}
	} while(closed);
	if(was)	/* the one that was active, if it stays */
		to_front(was);
	rows_stale = 1;
	face_again();
}

void
doc_activate(struct doc *d)
{
	struct doc **pp;

	rows_stale = 1;
	for(pp = &docs; *pp && *pp != d; pp = &(*pp)->next)
		;
	if(*pp == 0 || d == docs)
		return;
	jump_push();	/* where it was in the one it leaves */
	*pp = d->next;
	d->next = docs;
	docs = d;
	B = &d->b;
	face_again();
}

int
doc_save(const char *path)
{
	int r = buf_save(path);

	if(r == B_ENCODE) {	/* nothing written: the character shown */
		char msg[240], line[24];
		pos_t at = buf_bad;

		line[udec(line, buf_lineno(at) + 1)] = 0;
		snprintf(msg, sizeof msg, _("Line %s has a character not in %s (selected), not saved: "),
			 line, enc_name(B->enc));
		error(msg, path);
		jump_push();
		mc_clear();
		D->anchor = at;
		D->cur = buf_next(at);
		D->pref = -1;
		cursor_visible();
		return 0;
	}
	if(r != B_OK) {
		error(_("Cannot write "), path);
		return 0;
	}
	if(D->path == 0 || strcmp(D->path, path))
		set_path(path);
	doc_language();
	face_again();
	settings_saved(path);	/* the preferences: taken at once */
	return 1;
}

void
doc_reload(const char *path)
{
	struct doc *d;
	struct buf *keep = B;
	int r;

	for(d = docs; d; d = d->next)
		if(d->path && strcmp(d->path, path) == 0 && !buf_dirty(&d->b)) {
			int was = d->b.enc;

			B = &d->b;
			/* one of the others chosen stays: it is never guessed */
			r = buf_load(path, ENC_EXT(was) ? was : ENC_AUTO);
			/* an 8-bit one chosen stays: they cannot be told apart */
			if(r == B_OK && ENC_8BIT(was) && ENC_8BIT(B->enc) && B->enc != was)
				r = buf_load(path, was);
			if(r == B_OK) {
				if(d->cur > buf_len())
					d->cur = buf_len();
				d->anchor = POS_NONE;
				if(d->top > buf_len())
					d->top = 0;
				d->warned = 0;
			}
			B = keep;
			rows_stale = 1;
			edit_gen++;
		}
}

/* a folder opened as the project (Open Project Folder): the root as it
 * was chosen, not the repository above it */
static int project_chosen;

/* the repository the project's folder (the current one) is in: .git
 * above it; or that folder itself (one chosen: always): ended by a '/' */
void
project_root(char *root, int max)
{
	char probe[PATH_MAX_ + 8];
	int n;

	plat_cwd(root, max);
	if(project_chosen)
		return;
	for(n = (int)strlen(root); n > 1; ) {
		memcpy(probe, root, (size_t)n);
		strcpy(probe + n, ".git");
		if(file_kind(probe) != 0) {
			root[n] = 0;
			return;
		}
		for(n--; n > 0 && root[n - 1] != '/'; n--)	/* the folder above */
			;
	}
	plat_cwd(root, max);
}

char project_name[64];
unsigned project_gen;

void
project_update(void)
{
	char root[PATH_MAX_];
	const char *b;
	size_t n;

	project_root(root, sizeof root);
	n = strlen(root);
	while(n > 1 && root[n - 1] == path_sep)
		n--;
	for(b = root + n; b > root && b[-1] != path_sep; b--)
		;
	if(n == 1)	/* the root of all: / */
		b = root;
	n = (size_t)(root + n - b);
	if(n >= sizeof project_name)
		n = sizeof project_name - 1;
	memcpy(project_name, b, n);
	project_name[n] = 0;
	project_gen++;
	bar_stale = 1;
}

int
project_set(const char *dir)
{
	char path[PATH_MAX_];
	size_t n = strlen(dir);

	if(n + 2 > sizeof path || !plat_chdir(dir)) {
		error(_("Cannot work in the folder "), dir);
		return 0;
	}
	memcpy(path, dir, n + 1);
	if(n == 0 || path[n - 1] != path_sep) {	/* ended by its separator */
		path[n] = path_sep;
		path[n + 1] = 0;
	}
	strcpy(project_dir, path);
	project_chosen = 1;
	project_update();
	return 1;
}

/* the active document read again from its file, in enc: 0 if it could
 * not be (an error was shown) */
int
doc_reopen(int enc)
{
	int r;

	if(D->path == 0) {
		error(_("Not saved yet: "), D->name);
		return 0;
	}
	if(buf_dirty(B)) {
		error(_("Save or undo the changes before reopening: "), D->path);
		return 0;
	}
	r = buf_load(D->path, enc);
	if(r == B_NOFILE) {
		error(_("Cannot open "), D->path);
		return 0;
	}
	if(r == B_NOMEM)
		error(_("Out of memory, the file was cut: "), D->path);
	mc_clear();
	jump_forget(D);
	if(D->cur > buf_len())
		D->cur = buf_len();
	D->cur = buf_linestart(D->cur);
	D->anchor = POS_NONE;
	D->mark = POS_NONE;
	D->top = buf_linestart(D->top > buf_len() ? 0 : D->top);
	D->warned = 0;
	rows_stale = 1;
	edit_gen++;
	face_again();
	return 1;
}

int
doc_disk_changed(void)
{
	pos_t stamp;

	if(docs == 0 || D->path == 0 || B->stamp == 0 ||
	   (stamp = file_stamp(D->path)) == B->stamp || stamp == D->warned)
		return DISK_SAME;
	D->warned = stamp;	/* once for each change */
	if(stamp == 0) {
		error(_("Deleted by another program (save to keep it): "), D->path);
		return DISK_DELETED;
	}
	if(buf_dirty(B)) {
		error(_("Changed on the disk by another program; the unsaved changes here are kept (save to overwrite it): "),
		      D->path);
		return DISK_CHANGED_DIRTY;
	}
	return DISK_CHANGED;
}

struct doc *
doc_nth(int i)
{
	struct doc *d = docs;

	while(d && i-- > 0)
		d = d->next;
	return d;
}

/* the last n parts of folder dir (fewer if it has fewer): where they
 * start; *all: they are all of it */
static const char *
last_parts(const char *dir, int n, int *all)
{
	const char *p = dir + strlen(dir);

	while(p > dir && issep(p[-1]))
		p--;
	while(n-- > 0) {
		while(p > dir && !issep(p[-1]))
			p--;
		if(n > 0) {
			if(p == dir)
				break;
			while(p > dir && issep(p[-1]))
				p--;
		}
	}
	*all = p == dir;
	return p;
}

static size_t
part_len(const char *p)
{
	size_t n = strlen(p);

	while(n > 0 && issep(p[n - 1]))
		n--;
	return n;
}

void
doc_tell_apart(const struct doc *d, char *out, size_t max)
{
	char dir[PATH_MAX_], other[PATH_MAX_];
	const char *mine, *theirs;
	int i, n, all, oall, same;
	size_t k;

	out[0] = 0;
	if(d->path == 0 || max < 8)
		return;
	fs_parent(d->path, dir);
	for(n = 1;; n++) {
		mine = last_parts(dir, n, &all);
		same = 0;
		for(i = 0; i < ndocs && !same; i++) {
			const struct doc *o = doc_nth(i);

			if(o == d || o->path == 0 || strcmp(o->name, d->name) != 0)
				continue;
			fs_parent(o->path, other);
			theirs = last_parts(other, n, &oall);
			same = part_len(mine) == part_len(theirs) && strncmp(mine, theirs, part_len(mine)) == 0;
		}
		if(!same || all)
			break;
	}
	k = 0;
	if(!all) {
		memcpy(out, "\xe2\x80\xa6", 3);	/* … */
		out[3] = path_sep;
		k = 4;
	}
	n = (int)part_len(mine);
	if(k + (size_t)n >= max)
		n = (int)(max - k - 1);
	memcpy(out + k, mine, (size_t)n);
	out[k + n] = 0;
}

const char *
doc_shown_path(const struct doc *d, const char *root)
{
	size_t n = root ? strlen(root) : 0;
	const char *p;

	if(d->path == 0)
		return d->name;
	if(n > 0 && fs_within(d->path, root)) {
		p = d->path + n;
		while(issep(*p))
			p++;
		return p;
	}
	return d->path;
}

int
docs_match(const char *query, const char *root, struct doc **out, int max)
{
	int i, j, k = 0, sc, all = !fz_set(query);
	int *score = mem_alloc((size_t)(max > 0 ? max : 1) * sizeof(int));
	const char *p;
	struct doc *d;

	if(score == 0)
		return 0;
	for(i = 0; i < ndocs && k < max; i++) {
		d = doc_nth(i);
		p = doc_shown_path(d, root);
		sc = all ? 0 : fz_score(p, (int)strlen(p));
		if(sc < 0)
			continue;
		for(j = k; j > 0 && score[j - 1] < sc; j--) {	/* the best first, else in order */
			score[j] = score[j - 1];
			out[j] = out[j - 1];
		}
		score[j] = sc;
		out[j] = d;
		k++;
	}
	mem_free(score);
	return k;
}

static int enc_score[ENC_LIST_MAX], enc_all[ENC_LIST_MAX], enc_nall;

static int
by_enc_score(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;

	if(enc_score[x] != enc_score[y])
		return enc_score[x] > enc_score[y] ? -1 : 1;
	return x - y;	/* as listed */
}

int
enc_match(const char *query, int *out, int max)
{
	int idx[ENC_LIST_MAX], i, n = 0;
	const char *name;

	if(enc_nall == 0)
		enc_nall = enc_list(enc_all, ENC_LIST_MAX);
	if(query == 0 || query[0] == 0 || !fz_set(query)) {
		for(i = 0; i < enc_nall; i++)
			idx[n++] = i;
	} else {
		for(i = 0; i < enc_nall; i++) {
			name = enc_name(enc_all[i]);
			if((enc_score[i] = fz_score(name, (int)strlen(name))) >= 0)
				idx[n++] = i;
		}
		qsort(idx, (size_t)n, sizeof *idx, by_enc_score);
	}
	for(i = 0; i < n && i < max; i++)
		out[i] = enc_all[idx[i]];
	return i;
}

void
doc_convert(int enc)
{
	if(B->enc == enc)
		return;
	B->enc = (char)enc;
	B->nobom = 0;
	buf_touch();
	bar_stale = 1;
}

void
doc_newlines(int crlf)
{
	if(B->crlf == !!crlf)
		return;
	B->crlf = (char)!!crlf;
	buf_touch();
	bar_stale = 1;
}

int
goto_parse(const char *s, pos_t *line, pos_t *col)
{
	pos_t v[2] = { 0, 1 };
	int i = 0, digits = 0;
	const char *p;

	for(p = s; *p; p++) {
		if(*p >= '0' && *p <= '9') {
			v[i] = v[i] * 10 + (pos_t)(*p - '0');
			digits++;
		} else if(*p == ':' && i == 0 && digits) {
			i = 1;
			v[1] = 0;
			digits = 0;
		} else if(*p != ' ')
			return 0;
	}
	if(!digits || v[0] < 1 || v[1] < 1)
		return 0;
	*line = v[0] - 1;
	*col = v[1] - 1;
	return 1;
}

void
doc_indent(int tabs, int width)
{
	if(width < 1 || width > 16)
		return;
	B->tabs = (char)!!tabs;
	if(B->tabsize != width) {
		B->tabsize = (char)width;
		rows_forget();	/* the columns of the tabs moved */
		rows_stale = 1;
	}
	bar_stale = 1;
}
