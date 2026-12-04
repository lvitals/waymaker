/* The project finder: the files of the project by a fuzzy match of their
 * paths, or the lines of their text that match a pattern.  The project is
 * the repository the project's folder is in (the first folder above it
 * with a .git), else that folder.  Its files are found a step at a time
 * (walk.c) while the editor is idle, matched as they come (fuzzy.c), or
 * searched on threads (scan.c); the results are kept in order as they
 * come.  Nothing here draws (project.h). */
#include <stdlib.h>
#include <string.h>
#include "project.h"

#define SLICE		40	/* ms: the work of one turn */
#define RESORT		250	/* ms: the order, while matching */
#define WAIT		30	/* ms: for the threads' results, nothing else to do */
#define STEP_ENTRIES	256	/* of the walk, between two looks at the clock */
#define STEP_PATHS	8192	/* matched, the same */
#define RESULTS_MAX	1000000

static int mode;		/* FINDER_FILES, FINDER_TEXT; FINDER_NONE: closed */
static struct result *res, *merged;	/* merged: for sort_results */
static int nres, rescap, nsorted;	/* nsorted: the first ones, in order */
static int looked;		/* the files of the walk matched (or searched) */
static char words;		/* the query has words: the results are scored */
static char unsorted;		/* results came since they were sorted */
static long sorted_at;
static char searching;		/* FINDER_TEXT: a pattern is being looked for */
static const char *bad;		/* the pattern is not one: why */

void
finder_path(int file, char *out, int max)
{
	const char *r = walk_root(), *p = walk_path(file);
	size_t a = strlen(r), b = strlen(p);

	if(a + b + 1 > (size_t)max) {
		out[0] = 0;
		return;
	}
	memcpy(out, r, a);
	memcpy(out + a, p, b + 1);
}

static void
add(int file, int score, int len, pos_t line, pos_t col)
{
	struct result *n;

	if(nres >= RESULTS_MAX)
		return;
	if(nres == rescap) {
		rescap = rescap ? rescap * 2 : 1024;
		if((n = realloc(res, (size_t)rescap * sizeof *res)) == 0) {
			rescap = nres;
			return;
		}
		res = n;
	}
	res[nres].file = file;
	res[nres].score = score;
	res[nres].len = len;
	res[nres].line = line;
	res[nres++].col = col;
}

/* the better first; then the shorter path; then as the walk found them */
static int
by_score(const void *a, const void *b)
{
	const struct result *x = a, *y = b;

	if(x->score != y->score)
		return x->score > y->score ? -1 : 1;
	if(x->len != y->len)
		return x->len < y->len ? -1 : 1;
	return x->file - y->file;
}

/* the results in order: those come since the last time sorted, then
 * merged with the others (in order already) */
static void
sort_results(void)
{
	struct result *m;
	int i = 0, j = nsorted, k = 0;

	qsort(res + nsorted, (size_t)(nres - nsorted), sizeof *res, by_score);
	if(nsorted > 0 && nsorted < nres) {
		/* as large as res: the two swap */
		if((m = realloc(merged, (size_t)rescap * sizeof *m)) == 0) {
			qsort(res, (size_t)nres, sizeof *res, by_score);	/* the slow way */
		} else {
			merged = m;
			while(i < nsorted && j < nres)
				m[k++] = by_score(&res[i], &res[j]) <= 0 ? res[i++] : res[j++];
			while(i < nsorted)
				m[k++] = res[i++];
			while(j < nres)
				m[k++] = res[j++];
			merged = res;	/* the two swap: no copy */
			res = m;
		}
	}
	nsorted = nres;
	unsorted = 0;
	sorted_at = plat_ms();
}

static void
text_hit(int file, pos_t line, pos_t col)
{
	add(file, 0, 0, line, col);
}

void
finder_query(const char *query)
{
	nres = nsorted = 0;
	looked = 0;
	unsorted = 0;
	bad = 0;
	if(mode == FINDER_FILES)
		words = fz_set(query) > 0;
	else
		searching = (char)scan_start(query, &bad);
}

/* some work: the walk, and the files found matched or searched */
static void
work(void)
{
	const char *p;
	char path[PATH_MAX_];
	pos_t n;
	int sc;

	if(!walk_done())
		walk_step(STEP_ENTRIES);
	if(mode == FINDER_FILES) {
		for(n = 0; looked < walk_count() && n < STEP_PATHS; looked++, n++) {
			int len;

			p = walk_path(looked);
			len = (int)strlen(p);
			if((sc = fz_score(p, len)) >= 0) {
				add(looked, sc, len, 0, 0);
				unsorted = words;
			}
		}
		if(unsorted && ((walk_done() && looked == walk_count()) ||
		    plat_ms() - sorted_at > RESORT))
			sort_results();
		return;
	}
	/* the files found to the threads, as many as they take; what they
	   found back */
	if(!searching)
		return;
	for(; looked < walk_count(); looked++) {
		finder_path(looked, path, sizeof path);
		if(!scan_feed(looked, path))
			break;
	}
	scan_take(text_hit, 0);
}

int
finder_busy(void)
{
	return mode != FINDER_NONE && (!walk_done() || unsorted ||
	    (mode == FINDER_FILES && looked < walk_count()) ||
	    (mode == FINDER_TEXT && searching && (scan_busy() || looked < walk_count())));
}

void
finder_work(int (*key_waits)(void))
{
	long t0 = plat_ms();

	do {
		work();
		/* the walk done, the files given (or the queue full): woken by a
		   result, or by room in the queue */
		if(mode == FINDER_TEXT && searching && walk_done())
			scan_take(text_hit, WAIT);
	} while(finder_busy() && !key_waits() && plat_ms() - t0 < SLICE);
}

void
finder_start(int m)
{
	char root[PATH_MAX_];

	finder_stop();
	mode = m;
	project_root(root, sizeof root);
	walk_start(root);
	finder_query("");
}

void
finder_stop(void)
{
	if(mode == FINDER_NONE)
		return;
	scan_stop();		/* the threads ended first */
	walk_stop();
	free(res);
	free(merged);
	res = merged = 0;
	nres = rescap = nsorted = 0;
	searching = 0;
	mode = FINDER_NONE;
}

int
finder_mode(void)
{
	return mode;
}

int
finder_count(void)
{
	return nres;
}

const struct result *
finder_result(int i)
{
	return &res[i];
}

const char *
finder_bad(void)
{
	return bad;
}

int
finder_open_result(int i)
{
	char path[PATH_MAX_];
	struct result r;
	int m = mode;

	if(i < 0 || i >= nres)
		return 0;
	r = res[i];
	finder_path(r.file, path, sizeof path);
	finder_stop();
	if(!doc_open(path))
		return 0;
	if(m == FINDER_TEXT)
		cmd_goto(r.line, r.col);
	cursor_visible();
	return 1;
}
