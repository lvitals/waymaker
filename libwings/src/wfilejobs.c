/*
 * wfilejobs.c -- copy, move, Trash, delete and commands as jobs in the
 * background
 *
 * What takes time with files runs while the windows go on: a queue of
 * jobs, the first one done a few milliseconds at a time between the
 * events (a large file copied in pieces). Its first moment is spent at
 * once, so that what is quick (most of it) is done when it is asked, as
 * before; what is not shows in the File Operations window: what each job
 * is doing, how much is done and how long is left, Pause and Cancel.
 *
 * An item that would go where another one is asks what to do (replace,
 * skip, keep both, merge two folders), once for all when the person says
 * so, in a window that does not stop the others: only that job waits.
 * What is replaced goes to the Trash (deleted where there is none).
 *
 * A move is a rename; across disks a copy, then the first removed. What
 * each job did (moved, made, trashed) is kept for whoever started it (its
 * undo): W_FileJobActions.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* S_ISVTX, realpath are of the X/Open part of POSIX */
#define _XOPEN_SOURCE 700
#include "WINGsP.h"

#include <ctype.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SLICE_MS 15	/* a job's turn between the events */
#define FIRST_SLICE_MS 150	/* its first one, when asked: what is quick is done then */
#define CHUNK (256 * 1024)	/* a piece of a file copied */
#define MAX_DEPTH 256
#define ROW_W 420	/* a job in the File Operations window */
#define UPDATE_MS 100	/* its progress shown so often */
#define SPEED_MS 1000	/* the speed measured over so long, smoothed with the last */
#define NOTIFY_MS 5000	/* a job that took this long: its end told by a notification (the person may be elsewhere) */
#define COMMAND_SHOW_MS 2000	/* a command's window: only once it has taken this long (a quick one, as a mount that fails, no window) */

enum { IT_DIR, IT_FILE, IT_LINK, IT_OTHER, IT_DIR_DONE };
enum { PHASE_COUNT, PHASE_RUN, PHASE_DONE };

typedef struct {
	char *src, *dst;
	int type;
	struct stat st;
} Item;

typedef struct {
	int kind;	/* W_JOB_ACT_* */
	char *a, *b;
} JobAction;

struct W_FileJob {
	WMScreen *scr;
	int kind;
	char *title;
	WMArray *sources;	/* char* */
	char *dest;
	char **argv;	/* W_JOB_COMMAND */
	char *cwd;
	char *env;	/* "NAME=value" for it, NULL none */
	char *stdinText;	/* what it reads, NULL nothing */

	int phase;
	WMArray *countDirs;	/* the folders still to count */
	int counted;	/* the sources counted */
	long totalFiles, doneFiles;
	double totalBytes, doneBytes;
	long startMs, pausedMs, pauseStart;
	long runMs;	/* when it began to copy, after counting (0: not yet) */
	double speed;	/* bytes a second, smoothed; 0: not known yet */
	double sampleBytes;	/* doneBytes at sampleMs */
	long sampleMs;

	int source;	/* the one being done */
	Bool sourceBegun;
	char *topDst;	/* where it goes */
	Bool merging;	/* into a folder that was there */
	WMArray *items;	/* Item*: the one source, in the order to make them */
	int item;
	int inFd, outFd;	/* the file being copied */
	off_t copied;
	Bool sourceFailed;

	int policy;	/* W_JOB_ASK, or what was answered for all */
	Bool waiting;	/* for an answer */
	int answer;	/* what was answered for this one (W_JOB_ASK: none yet) */
	WMWindow *askWin;
	WMButton *askAll;

	Bool paused, cancelled;
	int errors;
	char *firstError;
	WMArray *actions;	/* JobAction* */
	char *lastName;

	pid_t pid;	/* W_JOB_COMMAND */
	int pipeFd;
	WMHandlerID input;

	W_FileJobDone *done;
	void *data;

	/* its row in the window */
	WMBox *row;
	WMLabel *titleLabel, *statusLabel, *fileLabel;
	WMProgressIndicator *bar;
	WMButton *pauseButton, *cancelButton;
	long shownMs;
};

static WMArray *jobs;	/* W_FileJob*: the first one runs */
static WMHandlerID tick;
static WMWindow *jobsWin;
static WMHandlerID showTimer;	/* the window shown once a command takes long */
static WMBox *jobsBox;

static void scheduleTick(void);
static void showJobs(WMScreen *scr);
static void updateRow(W_FileJob *job, Bool now);

/* --- what a job did ------------------------------------------------------------- */

static void freeAction(void *data)
{
	JobAction *a = data;

	wfree(a->a);
	wfree(a->b);
	wfree(a);
}

static void addAction(W_FileJob *job, int kind, const char *a, const char *b)
{
	JobAction *x = wmalloc(sizeof(JobAction));

	x->kind = kind;
	x->a = wstrdup(a);
	x->b = b ? wstrdup(b) : NULL;
	WMAddToArray(job->actions, x);
}

int W_FileJobActionCount(W_FileJob *job)
{
	return (int)WMGetArrayItemCount(job->actions);
}

void W_FileJobAction(W_FileJob *job, int i, int *kind, const char **a, const char **b)
{
	JobAction *x = WMGetFromArray(job->actions, i);

	*kind = x->kind;
	*a = x->a;
	*b = x->b;
}

const char *W_FileJobLastName(W_FileJob *job)
{
	return job->lastName;
}

const char *W_FileJobDest(W_FileJob *job)
{
	return job->dest;
}

int W_FileJobErrors(W_FileJob *job)
{
	return job->errors;
}

const char *W_FileJobFirstError(W_FileJob *job)
{
	return job->firstError;
}

Bool W_FileJobCancelled(W_FileJob *job)
{
	return job->cancelled;
}

static void jobError(W_FileJob *job, const char *what, const char *path, const char *why)
{
	job->errors++;
	if (job->firstError == NULL) {
		char *shown = wstrdup(path ? path : "");

		job->firstError = wstrprintf(what, shown, why);
		wfree(shown);
	}
}

/* --- the items of a source ------------------------------------------------------- */

static void freeItem(void *data)
{
	Item *it = data;

	wfree(it->src);
	wfree(it->dst);
	wfree(it);
}

static char *join(const char *dir, const char *name)
{
	return wstrprintf("%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
}

static const char *lastPart(const char *path)
{
	const char *s = strrchr(path, '/');

	return s && s[1] ? s + 1 : path;
}

/* src (at dst) and what is in it, folders before what they hold, then a mark to give them their permissions */
static void addItems(WMArray *items, const char *src, const char *dst, int depth)
{
	Item *it = wmalloc(sizeof(Item));

	it->src = wstrdup(src);
	it->dst = wstrdup(dst);
	if (lstat(src, &it->st) != 0) {
		it->type = IT_OTHER;
		WMAddToArray(items, it);
		return;
	}
	it->type = S_ISDIR(it->st.st_mode) ? IT_DIR : S_ISREG(it->st.st_mode) ? IT_FILE : S_ISLNK(it->st.st_mode) ? IT_LINK : IT_OTHER;
	WMAddToArray(items, it);
	if (it->type == IT_DIR && depth < MAX_DEPTH) {
		DIR *d = opendir(src);
		struct dirent *ent;
		Item *done;

		while (d && (ent = readdir(d)) != NULL) {
			char *s, *t;

			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
				continue;
			s = join(src, ent->d_name);
			t = join(dst, ent->d_name);
			addItems(items, s, t, depth + 1);
			wfree(s);
			wfree(t);
		}
		if (d)
			closedir(d);
		done = wmalloc(sizeof(Item));
		*done = *it;
		done->src = wstrdup(src);
		done->dst = wstrdup(dst);
		done->type = IT_DIR_DONE;
		WMAddToArray(items, done);
	}
}

/* --- counting, before: how much there is to do ------------------------------------- */

static void countSome(W_FileJob *job, long until)
{
	while (wgetmilliseconds() < until) {
		char *path;
		struct stat st;

		if (WMGetArrayItemCount(job->countDirs) == 0) {
			if (job->counted >= (int)WMGetArrayItemCount(job->sources)) {
				job->phase = PHASE_RUN;
				return;
			}
			path = wstrdup(WMGetFromArray(job->sources, job->counted++));
		} else {
			path = WMPopFromArray(job->countDirs);
		}
		if (lstat(path, &st) == 0) {
			job->totalFiles++;
			if (S_ISREG(st.st_mode))
				job->totalBytes += (double)st.st_size;
			/* the Trash takes a folder whole: one item */
			if (S_ISDIR(st.st_mode) && job->kind != W_JOB_TRASH) {
				DIR *d = opendir(path);
				struct dirent *ent;

				while (d && (ent = readdir(d)) != NULL)
					if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
						WMAddToArray(job->countDirs, join(path, ent->d_name));
				if (d)
					closedir(d);
			}
		}
		wfree(path);
	}
}

/* --- asking what to do with an item that would go over another one ---------------------- */

static void answered(W_FileJob *job, int answer)
{
	if (job->askAll && WMGetButtonSelected(job->askAll))
		job->policy = answer;
	job->answer = answer;
	job->waiting = False;
	if (job->askWin) {
		WMUnmapWidget(job->askWin);
		WMDestroyWidget(job->askWin);
		job->askWin = NULL;
		job->askAll = NULL;
	}
	scheduleTick();
}

#define ANSWER(fn, what) \
	static void fn(WMWidget *w, void *data) { (void)w; answered(data, what); }
ANSWER(answerReplace, W_JOB_REPLACE)
ANSWER(answerSkip, W_JOB_SKIP)
ANSWER(answerKeepBoth, W_JOB_KEEP_BOTH)
ANSWER(answerMerge, W_JOB_MERGE)
#undef ANSWER

static void askClosed(WMWidget *w, void *data)
{
	(void)w;
	answered(data, W_JOB_SKIP);
}

static WMButton *askButton(WMBox *row, WMFont *font, const char *title, WMAction *action, W_FileJob *job)
{
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);

	WMSetButtonFont(b, font);
	WMSetButtonText(b, title);
	WMSetButtonAction(b, action, job);
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(b)), 0);
	WMAddBoxWidget(row, b, False, False);
	return b;
}

/* what to do with dst, there already: a window of its own; the job waits, the rest goes on */
static void ask(W_FileJob *job, const char *dst, Bool folders)
{
	WMScreen *scr = job->scr;
	WMFont *font = scr->normalFont;
	WMBox *content, *row;
	WMLabel *label;
	char *shown = wstrdup(lastPart(dst)), *msg;

	job->waiting = True;
	job->answer = W_JOB_ASK;
	job->askWin = WMCreateWindow(scr, "fileConflict");
	WMSetWindowTitle(job->askWin, _("Item exists"));
	content = WMCreateWindowBox(job->askWin);
	WMSetBoxSpacing(content, WMDefaultSpacing);
	label = WMCreateLabel(content);
	WMSetLabelFont(label, font);
	WMSetLabelWraps(label, True);
	msg = folders ? wstrprintf(_("A folder named \"%s\" already exists there. Merge them (what is in both asked again), replace it, skip this one or keep both?"), shown)
		      : wstrprintf(_("An item named \"%s\" already exists in this folder."), shown);
	WMSetLabelText(label, msg);
	WMSetWidgetPreferredSize(label, (unsigned)WMLettersWidth(font, WMWrapMeasureLetters), 0);
	WMAddBoxWidget(content, label, False, True);
	wfree(msg);
	wfree(shown);
	job->askAll = WMCreateButton(content, WBTSwitch);
	WMSetButtonFont(job->askAll, font);
	WMSetButtonText(job->askAll, _("Do the same for the rest"));
	WMAddBoxWidget(content, job->askAll, False, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	askButton(row, font, _("Skip"), answerSkip, job);
	askButton(row, font, _("Replace"), answerReplace, job);
	if (folders)
		askButton(row, font, _("Merge"), answerMerge, job);
	WMSetButtonKeyEquivalent(askButton(row, font, _("Keep Both"), answerKeepBoth, job), WK_Return, 0);
	WMAddBoxWidget(content, row, False, True);
	WMSetWindowCloseAction(job->askWin, askClosed, job);
	WMRealizeWidget(job->askWin);
	WMMapSubwidgets(job->askWin);
	WMMapWidget(job->askWin);
	updateRow(job, True);
}

/*
 * dst is there: what the policy or the answer says (W_JOB_ASK: asked now,
 * the job waits); for a folder over a folder, merge is one of the answers
 */
static int conflict(W_FileJob *job, const char *dst, Bool folders)
{
	int what;

	if (job->answer != W_JOB_ASK) {
		what = job->answer;
		job->answer = W_JOB_ASK;
	} else {
		what = job->policy;
	}
	if (what == W_JOB_MERGE && !folders)
		what = W_JOB_ASK;	/* merge for all: the files in both still asked */
	if (what == W_JOB_ASK)
		ask(job, dst, folders);
	return what;
}

/* what dst holds out of the way, to the Trash (deleted where there is none) */
static Bool replaceOld(W_FileJob *job, const char *dst)
{
	char *where = NULL;
	const char *why;

	if (W_FileTrashTo(dst, &where) == NULL) {
		addAction(job, W_JOB_ACT_TRASH, dst, where);
		wfree(where);
		return True;
	}
	if ((why = W_FileDelete(dst)) != NULL) {
		jobError(job, _("Can not replace %s: %s"), dst, why);
		return False;
	}
	return True;
}

/* --- doing ------------------------------------------------------------------------ */

static void closeCopy(W_FileJob *job)
{
	if (job->inFd >= 0)
		close(job->inFd);
	if (job->outFd >= 0)
		close(job->outFd);
	job->inFd = job->outFd = -1;
	job->copied = 0;
}

/* a piece of a file copied; True when it is all there */
static Bool copySome(W_FileJob *job, Item *it)
{
	char *buf;
	ssize_t n;

	if (job->inFd < 0) {
		job->inFd = open(it->src, O_RDONLY);
		if (job->inFd < 0) {
			jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
			job->sourceFailed = True;
			return True;
		}
		job->outFd = open(it->dst, O_WRONLY | O_CREAT | O_EXCL, it->st.st_mode & 07777);
		if (job->outFd < 0) {
			jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
			job->sourceFailed = True;
			closeCopy(job);
			return True;
		}
	}
	buf = wmalloc(CHUNK);
	n = read(job->inFd, buf, CHUNK);
	if (n > 0) {
		ssize_t w = 0;

		while (w < n) {
			ssize_t k = write(job->outFd, buf + w, (size_t)(n - w));

			if (k < 0) {
				jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
				job->sourceFailed = True;
				wfree(buf);
				closeCopy(job);
				unlink(it->dst);
				return True;
			}
			w += k;
		}
		job->copied += n;
		job->doneBytes += (double)n;
		wfree(buf);
		return False;
	}
	wfree(buf);
	if (n < 0) {
		jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
		job->sourceFailed = True;
		closeCopy(job);
		unlink(it->dst);
		return True;
	}
	{
		/* its times as they were */
		struct timespec t[2];

		t[0] = it->st.st_atim;
		t[1] = it->st.st_mtim;
		futimens(job->outFd, t);
	}
	closeCopy(job);
	job->doneFiles++;
	return True;
}

/* the items of the source after the one at i whose destination is under prefix: the rest of a skipped folder */
static void skipUnder(W_FileJob *job, const char *prefix)
{
	size_t n = strlen(prefix);

	while (job->item + 1 < (int)WMGetArrayItemCount(job->items)) {
		Item *next = WMGetFromArray(job->items, job->item + 1);

		if (strncmp(next->dst, prefix, n) != 0 || (next->dst[n] != '/' && next->dst[n] != 0))
			break;
		job->item++;
		if (next->type != IT_DIR_DONE)
			job->doneFiles++;
	}
}

/* the destination of the items under from now at to (kept both: the copy under a free name) */
static void renameUnder(W_FileJob *job, const char *from, const char *to)
{
	size_t n = strlen(from);
	int i;

	for (i = job->item; i < (int)WMGetArrayItemCount(job->items); i++) {
		Item *it = WMGetFromArray(job->items, i);

		if (strncmp(it->dst, from, n) == 0 && (it->dst[n] == '/' || it->dst[n] == 0)) {
			char *now = wstrconcat(to, it->dst + n);

			wfree(it->dst);
			it->dst = now;
		}
	}
}

/* an item of a folder being deleted: what is in a folder first, the folder at its end (IT_DIR_DONE) */
static Bool deleteItem(W_FileJob *job, Item *it)
{
	Bool failed = False;

	switch (it->type) {
	case IT_DIR:
		break;
	case IT_DIR_DONE:
		failed = rmdir(it->src) != 0;
		break;
	default:
		failed = unlink(it->src) != 0;
		if (!failed && it->type == IT_FILE)
			job->doneBytes += (double)it->st.st_size;
	}
	/* the first error of the folder told: the folders around it can not go either */
	if (failed && !job->sourceFailed) {
		jobError(job, _("Can not delete %s: %s"), it->src, strerror(errno));
		job->sourceFailed = True;
	}
	if (it->type != IT_DIR_DONE)
		job->doneFiles++;
	return True;
}

/* one step of an item (a file: a piece of it); True when the item is done */
static Bool doItem(W_FileJob *job, Item *it)
{
	struct stat st;

	if (job->kind == W_JOB_DELETE)
		return deleteItem(job, it);
	if (it->type == IT_DIR_DONE) {
		struct timespec t[2];

		chmod(it->dst, it->st.st_mode & 07777);
		t[0] = it->st.st_atim;
		t[1] = it->st.st_mtim;
		utimensat(AT_FDCWD, it->dst, t, 0);
		return True;
	}
	/* what is there already (not at the top: that one was asked about before) */
	if (job->item > 0 && job->inFd < 0 && lstat(it->dst, &st) == 0) {
		Bool folders = it->type == IT_DIR && S_ISDIR(st.st_mode);
		int what = conflict(job, it->dst, folders);

		if (what == W_JOB_ASK)
			return False;	/* waiting */
		if (what == W_JOB_SKIP) {
			job->doneFiles++;
			if (job->kind == W_JOB_MOVE)
				job->sourceFailed = True;	/* not all of it went: the source stays */
			skipUnder(job, it->dst);
			return True;
		}
		if (what == W_JOB_KEEP_BOTH) {
			char *dir = wstrdup(it->dst), *slash = strrchr(dir, '/'), *name, *to;

			*slash = 0;
			name = W_FileFreeName(*dir ? dir : "/", lastPart(it->dst), S_ISDIR(st.st_mode));
			to = join(*dir ? dir : "/", name);
			renameUnder(job, it->dst, to);
			wfree(to);
			wfree(name);
			wfree(dir);
		} else if (what == W_JOB_REPLACE) {
			if (!replaceOld(job, it->dst)) {
				job->sourceFailed = True;
				skipUnder(job, it->dst);
				return True;
			}
		} else if (what == W_JOB_MERGE) {
			job->doneFiles++;
			return True;	/* the folder there: what is in it goes in */
		}
	}
	switch (it->type) {
	case IT_DIR:
		if (mkdir(it->dst, 0700) != 0 && errno != EEXIST) {
			jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
			job->sourceFailed = True;
			skipUnder(job, it->dst);
		}
		job->doneFiles++;
		return True;
	case IT_FILE:
		return copySome(job, it);
	case IT_LINK: {
		char target[4096];
		ssize_t n = readlink(it->src, target, sizeof(target) - 1);

		if (n < 0 || (target[n] = 0, symlink(target, it->dst) != 0)) {
			jobError(job, _("Can not copy %s: %s"), it->src, strerror(errno));
			job->sourceFailed = True;
		}
		job->doneFiles++;
		return True;
	}
	default:
		jobError(job, _("Can not copy %s: %s"), it->src, _("It is not a file nor a folder"));
		job->sourceFailed = True;
		job->doneFiles++;
		return True;
	}
}

/* the source done: what it made, where it went; the next one */
static void sourceDone(W_FileJob *job)
{
	const char *src = WMGetFromArray(job->sources, job->source);

	if (job->kind == W_JOB_DELETE && job->items && !job->sourceFailed)
		W_FileTrashInfoGone(src);
	if (job->items && !job->sourceFailed && job->topDst) {
		if (job->kind == W_JOB_MOVE) {
			/* copied across disks: the first one goes */
			const char *why = W_FileDelete(src);

			if (why)
				jobError(job, _("Can not move %s: %s"), src, why);
			addAction(job, W_JOB_ACT_MOVE, src, job->topDst);
		} else if (!job->merging) {
			addAction(job, W_JOB_ACT_CREATE, job->topDst, NULL);
		}
		wfree(job->lastName);
		job->lastName = wstrdup(lastPart(job->topDst));
	}
	if (job->items)
		WMFreeArray(job->items);
	job->items = NULL;
	job->item = 0;
	wfree(job->topDst);
	job->topDst = NULL;
	job->merging = False;
	job->sourceFailed = False;
	job->sourceBegun = False;
	job->source++;
}

/* the start of a source: where it goes, what is there; False while waiting for an answer */
static Bool beginSource(W_FileJob *job)
{
	const char *src = WMGetFromArray(job->sources, job->source);
	struct stat sst, dst;
	char *to;
	int what;

	if (job->kind == W_JOB_TRASH) {
		char *where = NULL;
		const char *why = W_FileTrashTo(src, &where);

		if (why)
			jobError(job, _("Can not move %s to the Trash: %s"), src, why);
		else
			addAction(job, W_JOB_ACT_TRASH, src, where);
		wfree(where);
		job->doneFiles++;
		job->source++;
		return True;
	}
	if (job->kind == W_JOB_DELETE) {
		/* a file at once; a folder item by item (deleteItem), so that a large one does not stop the windows */
		if (lstat(src, &sst) != 0)
			memset(&sst, 0, sizeof(sst));
		if (S_ISDIR(sst.st_mode)) {
			job->items = WMCreateArrayWithDestructor(32, freeItem);
			addItems(job->items, src, src, 0);
			job->item = 0;
			job->sourceBegun = True;
			return True;
		}
		if (unlink(src) != 0) {
			jobError(job, _("Can not delete %s: %s"), src, strerror(errno));
		} else {
			if (S_ISREG(sst.st_mode))
				job->doneBytes += (double)sst.st_size;
			W_FileTrashInfoGone(src);
		}
		job->doneFiles++;
		job->source++;
		return True;
	}
	/* copy, move: to the folder, under its name */
	if (job->topDst == NULL)
		job->topDst = join(job->dest, lastPart(src));
	to = job->topDst;
	if (lstat(src, &sst) != 0) {
		jobError(job, job->kind == W_JOB_MOVE ? _("Can not move %s: %s") : _("Can not copy %s: %s"), src, strerror(errno));
		job->source++;
		wfree(job->topDst);
		job->topDst = NULL;
		return True;
	}
	if (job->kind == W_JOB_MOVE && strcmp(src, to) == 0) {
		sourceDone(job);	/* there already */
		return True;
	}
	if (S_ISDIR(sst.st_mode) && W_FileIsInside(job->dest, src)) {
		jobError(job, job->kind == W_JOB_MOVE ? _("Can not move %s: %s") : _("Can not copy %s: %s"), src,
			 _("A folder can not go into itself"));
		job->source++;
		wfree(job->topDst);
		job->topDst = NULL;
		return True;
	}
	if (lstat(to, &dst) == 0) {
		Bool folders = S_ISDIR(sst.st_mode) && S_ISDIR(dst.st_mode);

		/* a copy into its own folder: beside it, under a free name */
		what = strcmp(src, to) == 0 ? W_JOB_KEEP_BOTH : conflict(job, to, folders);
		if (what == W_JOB_ASK)
			return False;
		if (what == W_JOB_SKIP) {
			job->source++;
			wfree(job->topDst);
			job->topDst = NULL;
			return True;
		}
		if (what == W_JOB_KEEP_BOTH) {
			char *name = W_FileFreeName(job->dest, lastPart(src), S_ISDIR(sst.st_mode));

			wfree(job->topDst);
			job->topDst = join(job->dest, name);
			wfree(name);
		} else if (what == W_JOB_REPLACE) {
			if (W_FileIsInside(src, to) || !replaceOld(job, to)) {
				if (W_FileIsInside(src, to))
					jobError(job, _("Can not replace %s: %s"), to, _("It contains the item"));
				job->source++;
				wfree(job->topDst);
				job->topDst = NULL;
				return True;
			}
		} else if (what == W_JOB_MERGE) {
			job->merging = True;
		}
	}
	/* a move on one disk: renamed */
	if (job->kind == W_JOB_MOVE && !job->merging && rename(src, job->topDst) == 0) {
		addAction(job, W_JOB_ACT_MOVE, src, job->topDst);
		wfree(job->lastName);
		job->lastName = wstrdup(lastPart(job->topDst));
		job->doneFiles += 1;
		wfree(job->topDst);
		job->topDst = NULL;
		job->source++;
		return True;
	}
	job->items = WMCreateArrayWithDestructor(32, freeItem);
	addItems(job->items, src, job->topDst, 0);
	job->item = 0;
	job->sourceBegun = True;
	return True;
}

/* a turn of the job until `until`; True when it is done */
static Bool runSome(W_FileJob *job, long until)
{
	if (job->phase == PHASE_COUNT) {
		countSome(job, until);
		if (job->phase == PHASE_COUNT)
			return False;
	}
	while (wgetmilliseconds() < until && !job->waiting && !job->paused && !job->cancelled) {
		if (job->items) {
			if (job->item >= (int)WMGetArrayItemCount(job->items)) {
				sourceDone(job);
				continue;
			}
			if (doItem(job, WMGetFromArray(job->items, job->item)))
				job->item++;
			continue;
		}
		if (job->source >= (int)WMGetArrayItemCount(job->sources))
			return True;
		beginSource(job);
	}
	if (job->cancelled) {
		/* a file half copied is no file: it goes */
		if (job->items && job->inFd >= 0) {
			Item *it = WMGetFromArray(job->items, job->item);

			closeCopy(job);
			unlink(it->dst);
		}
		return True;
	}
	return False;
}

/* --- commands ------------------------------------------------------------------------- */

static void commandOutput(int fd, int mask, void *data)
{
	W_FileJob *job = data;
	char buf[4096];
	ssize_t n;

	(void)mask;
	n = read(fd, buf, sizeof(buf) - 1);
	if (n > 0) {
		buf[n] = 0;
		/* what it says last: shown under it, the first error kept (a server's: its greeting comes before) */
		if (job->firstError == NULL || strlen(job->firstError) < (job->env ? 16384 : 400)) {
			char *more = wstrconcat(job->firstError ? job->firstError : "", buf);

			wfree(job->firstError);
			job->firstError = more;
		}
		return;
	}
	WMDeleteInputHandler(job->input);
	job->input = NULL;
	close(fd);
	job->pipeFd = -1;
	scheduleTick();
}

static Bool startCommand(W_FileJob *job)
{
	int fds[2], in[2] = { -1, -1 };

	if (pipe(fds) != 0)
		return False;
	if (job->stdinText && pipe(in) != 0) {
		close(fds[0]);
		close(fds[1]);
		return False;
	}
	job->pid = fork();
	if (job->pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return False;
	}
	if (job->pid == 0) {
		int nul = job->stdinText ? in[0] : open("/dev/null", O_RDONLY);

		if (nul >= 0) {
			dup2(nul, 0);
			close(nul);
		}
		if (job->stdinText)
			close(in[1]);
		if (job->env) {
			char *save = NULL, *var;

			for (var = strtok_r(job->env, "\n", &save); var; var = strtok_r(NULL, "\n", &save))
				putenv(var);
		}
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		close(fds[0]);
		close(fds[1]);
		setpgid(0, 0);	/* its own group: Cancel stops what it started too */
		if (job->cwd && chdir(job->cwd) != 0)
			_exit(127);
		execvp(job->argv[0], job->argv);
		_exit(127);
	}
	close(fds[1]);
	if (job->stdinText) {
		/* what it reads (a password): written, and its input closed */
		ssize_t w = write(in[1], job->stdinText, strlen(job->stdinText));

		(void)w;
		close(in[0]);
		close(in[1]);
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	job->pipeFd = fds[0];
	job->input = WMAddInputHandler(fds[0], WIReadMask, commandOutput, job);
	return True;
}

/* a command's turn: started, or ended (its output read to the end) */
static Bool runCommand(W_FileJob *job)
{
	int status;

	if (job->pid == 0) {
		if (!startCommand(job)) {
			jobError(job, _("Can not run %s: %s"), job->argv[0], strerror(errno));
			return True;
		}
		job->phase = PHASE_RUN;
		return False;
	}
	if (job->cancelled && job->pid > 0) {
		kill(-job->pid, SIGTERM);
		kill(job->pid, SIGTERM);
	}
	if (job->pipeFd >= 0)
		return False;	/* still saying things */
	if (waitpid(job->pid, &status, job->cancelled ? 0 : WNOHANG) == 0)
		return False;
	job->pid = -1;
	if (!job->cancelled && !(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
		job->errors++;
		if (job->firstError) {
			/* what it said, without the line break that ends it */
			size_t n = strlen(job->firstError);

			while (n > 0 && isspace((unsigned char)job->firstError[n - 1]))
				job->firstError[--n] = 0;
			if (n == 0) {
				wfree(job->firstError);
				job->firstError = NULL;
			}
		}
		if (job->firstError == NULL)
			job->firstError = wstrprintf(_("%s ended with an error"), job->argv[0]);
	} else if (!job->cancelled) {
		wfree(job->firstError);	/* what it said: not an error */
		job->firstError = NULL;
	}
	return True;
}

/* --- the queue ------------------------------------------------------------------------- */

static void freeJob(W_FileJob *job)
{
	int i;

	if (job->items)
		WMFreeArray(job->items);
	if (job->countDirs)
		WMFreeArray(job->countDirs);
	WMFreeArray(job->sources);
	WMFreeArray(job->actions);
	wfree(job->dest);
	wfree(job->title);
	wfree(job->topDst);
	wfree(job->lastName);
	wfree(job->firstError);
	wfree(job->cwd);
	if (job->stdinText) {
		memset(job->stdinText, 0, strlen(job->stdinText));	/* a password: not left in memory */
		wfree(job->stdinText);
	}
	if (job->env) {
		memset(job->env, 0, strlen(job->env));
		wfree(job->env);
	}
	for (i = 0; job->argv && job->argv[i]; i++)
		wfree(job->argv[i]);
	wfree(job->argv);
	if (job->input)
		WMDeleteInputHandler(job->input);
	if (job->pipeFd >= 0)
		close(job->pipeFd);
	wfree(job);
}

static void addText(WMPropList *array, const char *text)
{
	WMPropList *s = WMCreatePLString(text);

	WMAddToPLArray(array, s);
	WMReleasePropList(s);
}

/*
 * A job that took long ended: told by a notification of the session
 * (org.freedesktop.Notifications), what was done and where, or its first
 * error. Sent and not waited for; nothing when there is no session bus.
 */
static void notifyEnded(W_FileJob *job)
{
	WMDBus *bus = WMDBusOpenSession();
	WMPropList *args, *list, *hints;
	const char *app = WMApplicationName() ? WMApplicationName() : "libwings";
	char *summary, *body;
	long n = WMIN(job->doneFiles, job->totalFiles);

	if (bus == NULL)
		return;
	if (job->errors > 0) {
		summary = wstrprintf(_("%s finished with errors"), job->title);
		body = wstrdup(job->firstError ? job->firstError : "");
	} else {
		switch (job->kind) {
		case W_JOB_COPY:
			summary = wstrdup(_("Copy finished"));
			body = wstrprintf(_("%ld items copied to %s"), n, job->dest ? job->dest : "");
			break;
		case W_JOB_MOVE:
			summary = wstrdup(_("Move finished"));
			body = wstrprintf(_("%ld items moved to %s"), n, job->dest ? job->dest : "");
			break;
		case W_JOB_TRASH:
			summary = wstrdup(_("Move to Trash finished"));
			body = wstrprintf(_("%ld items moved to the Trash"), n);
			break;
		case W_JOB_DELETE:
			summary = wstrdup(_("Delete finished"));
			body = wstrprintf(_("%ld items deleted"), n);
			break;
		default:
			summary = wstrprintf(_("%s finished"), job->title);
			body = wstrdup(job->cwd ? job->cwd : "");
			break;
		}
	}
	args = WMCreatePLArray(NULL);
	addText(args, app);	/* app_name */
	addText(args, "0");	/* replaces_id */
	addText(args, app);	/* app_icon: the program's own */
	addText(args, summary);
	addText(args, body);
	list = WMCreatePLArray(NULL);	/* actions: none */
	WMAddToPLArray(args, list);
	WMReleasePropList(list);
	hints = WMCreatePLDictionary(NULL, NULL);
	WMAddToPLArray(args, hints);
	WMReleasePropList(hints);
	addText(args, "-1");	/* expire_timeout: the server's */
	WMDBusCall(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
		   "Notify", "susssasa{sv}i", args);
	WMReleasePropList(args);
	WMDBusClose(bus);
	wfree(summary);
	wfree(body);
}

/* the job ended: told, its row gone, the next one's turn */
static void finish(W_FileJob *job)
{
	WMRemoveFromArray(jobs, job);
	if (job->row) {
		WMRemoveBoxSubview(jobsBox, WMWidgetView(job->row));
		WMDestroyWidget(job->row);
		job->row = NULL;
	}
	if (showTimer && WMGetArrayItemCount(jobs) == 0) {
		WMDeleteTimerHandler(showTimer);
		showTimer = NULL;
	}
	if (jobsWin && WMGetArrayItemCount(jobs) == 0) {
		WMUnmapWidget(jobsWin);
		WMDestroyWidget(jobsWin);
		jobsWin = NULL;
		jobsBox = NULL;
	} else if (jobsWin) {
		WMRelayoutWindow(jobsWin);
	}
	if (!job->cancelled && wgetmilliseconds() - job->startMs - job->pausedMs >= NOTIFY_MS)
		notifyEnded(job);
	if (job->done)
		job->done(job, job->data);
	freeJob(job);
}

static void showLater(void *data)
{
	showTimer = NULL;
	showJobs(data);
}

/*
 * The window with the job's row: at once, unless it is a command begun
 * less than COMMAND_SHOW_MS ago with no window up (then once it has)
 */
static void showFor(W_FileJob *job)
{
	long waited = wgetmilliseconds() - job->startMs;

	if (jobsWin || job->kind != W_JOB_COMMAND || waited >= COMMAND_SHOW_MS) {
		showJobs(job->scr);
		return;
	}
	if (showTimer == NULL)
		showTimer = WMAddTimerHandler((int)(COMMAND_SHOW_MS - waited), showLater, job->scr);
}

/* the first job's turn; the next turn when there is more */
static void doTick(void *data)
{
	W_FileJob *job;
	Bool over;

	(void)data;
	tick = NULL;
	if (jobs == NULL || WMGetArrayItemCount(jobs) == 0)
		return;
	job = WMGetFromArray(jobs, 0);
	if (job->paused || job->waiting)
		return;	/* its button or its answer starts it again */
	over = job->kind == W_JOB_COMMAND ? runCommand(job) : runSome(job, wgetmilliseconds() + SLICE_MS);
	if (job->phase == PHASE_RUN && job->runMs == 0)
		job->runMs = job->sampleMs = wgetmilliseconds();	/* counted: the speed from now */
	if (over) {
		finish(job);
		if (jobs && WMGetArrayItemCount(jobs) > 0)
			scheduleTick();
		return;
	}
	showFor(job);
	updateRow(job, False);
	if (job->kind != W_JOB_COMMAND || job->pipeFd < 0)
		scheduleTick();
}

static void scheduleTick(void)
{
	if (tick == NULL)
		tick = WMAddIdleHandler(doTick, NULL);
}

static W_FileJob *newJob(WMScreen *scr, int kind, const char *title, W_FileJobDone *done, void *data)
{
	W_FileJob *job = wmalloc(sizeof(W_FileJob));

	job->scr = scr;
	job->kind = kind;
	job->title = wstrdup(title);
	job->sources = WMCreateArrayWithDestructor(4, wfree);
	job->actions = WMCreateArrayWithDestructor(4, freeAction);
	job->countDirs = WMCreateArrayWithDestructor(16, wfree);
	job->inFd = job->outFd = job->pipeFd = -1;
	job->policy = W_JOB_ASK;
	job->answer = W_JOB_ASK;
	job->done = done;
	job->data = data;
	job->startMs = wgetmilliseconds();
	return job;
}

/*
 * The job in the queue; when it is the only one, its first moment now:
 * what is quick is done (and done told) before this returns
 */
static W_FileJob *enqueue(W_FileJob *job)
{
	if (jobs == NULL)
		jobs = WMCreateArray(4);
	WMAddToArray(jobs, job);
	if (WMGetArrayItemCount(jobs) == 1 && job->kind != W_JOB_COMMAND) {
		if (runSome(job, wgetmilliseconds() + FIRST_SLICE_MS) && !job->waiting) {
			finish(job);
			return NULL;
		}
		if (job->waiting) {
			showJobs(job->scr);
			return job;
		}
	}
	showFor(job);
	scheduleTick();
	return job;
}

W_FileJob *W_FileJobStart(WMScreen *scr, int kind, WMArray *paths, const char *dest, const char *title,
			  W_FileJobDone *done, void *data)
{
	W_FileJob *job = newJob(scr, kind, title, done, data);
	WMArrayIterator iter;
	char *path;

	WM_ITERATE_ARRAY(paths, path, iter)
		WMAddToArray(job->sources, wstrdup(path));
	job->dest = dest ? wstrdup(dest) : NULL;
	/* the Trash: as many steps as items (a folder goes whole); a delete counts what is in the folders first */
	if (kind == W_JOB_TRASH) {
		job->phase = PHASE_RUN;
		job->totalFiles = (long)WMGetArrayItemCount(paths);
	}
	return enqueue(job);
}

W_FileJob *W_FileJobCommand(WMScreen *scr, char *const *argv, const char *dir, const char *title,
			    W_FileJobDone *done, void *data)
{
	return W_FileJobCommandWith(scr, argv, dir, NULL, NULL, title, done, data);
}

/* the same with variables of its environment ("NAME=value" lines) and what it reads (both may be NULL) */
W_FileJob *W_FileJobCommandWith(WMScreen *scr, char *const *argv, const char *dir, const char *env, const char *input,
				const char *title, W_FileJobDone *done, void *data)
{
	W_FileJob *job = newJob(scr, W_JOB_COMMAND, title, done, data);
	int i, n = 0;

	job->env = env ? wstrdup(env) : NULL;
	job->stdinText = input ? wstrdup(input) : NULL;

	while (argv[n])
		n++;
	job->argv = wmalloc(sizeof(char *) * (size_t)(n + 1));
	for (i = 0; i < n; i++)
		job->argv[i] = wstrdup(argv[i]);
	job->cwd = dir ? wstrdup(dir) : NULL;
	return enqueue(job);
}

/* every job to its end now (what the tests wait for; a question answered as it is asked: skip) */
void W_FileJobsFinish(void)
{
	while (jobs && WMGetArrayItemCount(jobs) > 0) {
		W_FileJob *job = WMGetFromArray(jobs, 0);

		if (job->waiting) {
			answered(job, W_JOB_SKIP);
			continue;
		}
		job->paused = False;
		if (tick) {
			WMDeleteIdleHandler(tick);
			tick = NULL;
		}
		if (job->kind == W_JOB_COMMAND) {
			WMProcessEvents(job->scr, 10);
			doTick(NULL);
			continue;
		}
		if (runSome(job, wgetmilliseconds() + 1000))
			finish(job);
	}
}

/* the person's answer for the job waiting, for the tests (W_JOB_REPLACE...): False when none waits */
Bool W_FileJobAnswer(int answer, Bool forAll)
{
	int i;

	for (i = 0; jobs && i < (int)WMGetArrayItemCount(jobs); i++) {
		W_FileJob *job = WMGetFromArray(jobs, i);

		if (job->waiting) {
			if (forAll && job->askAll)
				WMSetButtonSelected(job->askAll, True);
			answered(job, answer);
			return True;
		}
	}
	return False;
}

int W_FileJobCount(void)
{
	return jobs ? (int)WMGetArrayItemCount(jobs) : 0;
}

/* --- the File Operations window -------------------------------------------------------- */

static char *timeLeft(W_FileJob *job)
{
	double left;

	/* by the speed now (counting the files not measured as copying) */
	if (job->phase != PHASE_RUN || job->speed <= 0 || job->totalBytes <= job->doneBytes)
		return NULL;
	left = (job->totalBytes - job->doneBytes) / job->speed;
	if (left < 60)
		return wstrprintf(_("%d s left"), (int)left + 1);
	if (left < 3600)
		return wstrprintf(_("%d min left"), (int)(left / 60) + 1);
	return wstrprintf(_("%d h left"), (int)(left / 3600) + 1);
}

static char *bytesText(double b)
{
	static const char *const units[] = { "kB", "MB", "GB", "TB" };
	int u = -1;

	while (b >= 1000 && u < 3) {
		b /= 1000;
		u++;
	}
	return u < 0 ? wstrprintf("%.0f B", b) : wstrprintf("%.1f %s", b, units[u]);
}

/* the file being done now (its path, valid until the next turn), NULL when none (counting, between them) */
static const char *currentPath(W_FileJob *job)
{
	if (job->phase != PHASE_RUN)
		return NULL;
	if (job->items && job->item >= 0 && job->item < (int)WMGetArrayItemCount(job->items)) {
		Item *it = WMGetFromArray(job->items, job->item);

		return it->type == IT_DIR_DONE ? NULL : it->src;
	}
	if (job->source >= 0 && job->source < (int)WMGetArrayItemCount(job->sources))
		return WMGetFromArray(job->sources, job->source);
	return NULL;
}

/* text at most width wide: its middle given up for "…" when it is wider (a file's name keeps its start and its ending). New */
static char *elidedMiddle(WMFont *font, const char *text, int width)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	int len = (int)strlen(text), keep;

	if (width <= 0 || WMWidthOfString(font, text, len) <= width)
		return wstrdup(text);
	for (keep = len - 1; keep > 1; keep--) {
		int head = keep / 2, tail = keep - head;
		char *out;

		/* whole characters: not inside a UTF-8 sequence */
		while (head > 0 && ((unsigned char)text[head] & 0xc0) == 0x80)
			head--;
		while (tail > 0 && ((unsigned char)text[len - tail] & 0xc0) == 0x80)
			tail--;
		out = wstrprintf("%.*s%s%s", head, text, ellipsis, text + len - tail);
		if (WMWidthOfString(font, out, (int)strlen(out)) <= width)
			return out;
		wfree(out);
	}
	return wstrdup(ellipsis);
}

/* the speed (bytes a second), measured over SPEED_MS and smoothed with the last measure */
static void measureSpeed(W_FileJob *job, long t)
{
	double now;

	if (job->runMs == 0 || job->paused || job->waiting || t - job->sampleMs < SPEED_MS)
		return;
	now = (job->doneBytes - job->sampleBytes) * 1000.0 / (double)(t - job->sampleMs);
	job->speed = job->speed > 0 ? 0.5 * job->speed + 0.5 * now : now;
	job->sampleBytes = job->doneBytes;
	job->sampleMs = t;
}

static void updateRow(W_FileJob *job, Bool now)
{
	char *status, *done, *total, *left, *extra = NULL;
	long t = wgetmilliseconds();
	const char *path;

	if (job->row == NULL || (!now && t - job->shownMs < UPDATE_MS))
		return;
	job->shownMs = t;
	if (job->kind == W_JOB_COMMAND) {
		WMSetLabelText(job->statusLabel, job->paused ? _("Paused") : _("Working\xe2\x80\xa6"));
		return;
	}
	measureSpeed(job, t);
	if (job->waiting)
		status = wstrdup(_("Waiting for an answer"));
	else if (job->phase == PHASE_COUNT)
		status = wstrprintf(_("Counting\xe2\x80\xa6 %ld items"), job->totalFiles);
	else {
		done = bytesText(job->doneBytes);
		total = bytesText(job->totalBytes);
		left = job->paused ? NULL : timeLeft(job);
		/* the speed (bytes copied: not for the Trash nor a delete) and the time left */
		if (job->speed > 0 && !job->paused && job->kind != W_JOB_TRASH && job->kind != W_JOB_DELETE) {
			char *rate = bytesText(job->speed);

			extra = wstrprintf(_("%s/s"), rate);
			wfree(rate);
		}
		if (left) {
			char *both = extra ? wstrprintf("%s, %s", extra, left) : wstrdup(left);

			wfree(extra);
			extra = both;
		}
		status = wstrprintf(_("%ld of %ld items, %s of %s%s%s%s"), WMIN(job->doneFiles, job->totalFiles), job->totalFiles,
				    done, total, extra ? " \xe2\x80\x94 " : "", extra ? extra : "", job->paused ? _(" (paused)") : "");
		wfree(done);
		wfree(total);
		wfree(left);
		wfree(extra);
	}
	WMSetLabelText(job->statusLabel, status);
	/* longer than its place: the window made wide enough (nothing cut) */
	if (jobsWin && WMWidthOfString(job->scr->normalFont, status, (int)strlen(status)) > (int)WMWidgetWidth(job->statusLabel))
		WMRelayoutWindow(jobsWin);
	wfree(status);
	/* the file being done: its name, its middle given up when it is long */
	path = job->waiting ? NULL : currentPath(job);
	if (path) {
		const char *slash = strrchr(path, '/');
		char *name = elidedMiddle(job->scr->normalFont, slash && slash[1] ? slash + 1 : path,
					  (int)WMWidgetWidth(job->fileLabel));

		WMSetLabelText(job->fileLabel, name);
		wfree(name);
	} else {
		WMSetLabelText(job->fileLabel, "");
	}
	{
		double part = job->kind == W_JOB_TRASH || job->kind == W_JOB_DELETE || job->totalBytes <= 0 ?
			(job->totalFiles > 0 ? (double)job->doneFiles / (double)job->totalFiles : 0) :
			job->doneBytes / job->totalBytes;

		WMSetProgressIndicatorValue(job->bar, (int)(WMIN(1.0, part) * 1000));
	}
}

static void pauseClick(WMWidget *w, void *data)
{
	W_FileJob *job = data;

	(void)w;
	job->paused = !job->paused;
	if (job->paused) {
		job->pauseStart = wgetmilliseconds();
	} else {
		job->pausedMs += wgetmilliseconds() - job->pauseStart;
		job->sampleMs = wgetmilliseconds();	/* the pause not measured as slowness */
		job->sampleBytes = job->doneBytes;
		scheduleTick();
	}
	if (job->kind == W_JOB_COMMAND && job->pid > 0)
		kill(-job->pid, job->paused ? SIGSTOP : SIGCONT);
	WMSetButtonText(job->pauseButton, job->paused ? _("Resume") : _("Pause"));
	updateRow(job, True);
}

static void cancelClick(WMWidget *w, void *data)
{
	W_FileJob *job = data;

	(void)w;
	job->cancelled = True;
	if (job->kind == W_JOB_COMMAND && job->pid > 0)
		kill(-job->pid, SIGCONT);
	if (job->waiting)
		answered(job, W_JOB_SKIP);
	if (job != WMGetFromArray(jobs, 0))
		finish(job);	/* not begun: gone */
	else
		scheduleTick();
}

static void addRow(W_FileJob *job)
{
	WMFont *font = job->scr->normalFont;
	WMBox *line;

	job->row = WMCreateColumnBox(jobsBox);
	job->titleLabel = WMCreateLabel(job->row);
	WMSetLabelFont(job->titleLabel, font);
	WMSetLabelText(job->titleLabel, job->title);
	WMAddBoxWidget(job->row, job->titleLabel, False, True);
	line = WMCreateRowBox(job->row);
	job->bar = WMCreateProgressIndicator(line);
	WMSetProgressIndicatorMinValue(job->bar, 0);
	WMSetProgressIndicatorMaxValue(job->bar, 1000);
	WMSetWidgetPreferredSize(job->bar, ROW_W, 0);
	WMAddBoxWidget(line, job->bar, True, True);
	job->pauseButton = WMCreateButton(line, WBTMomentaryPush);
	WMSetButtonFont(job->pauseButton, font);
	WMSetButtonText(job->pauseButton, _("Pause"));
	WMSetButtonAction(job->pauseButton, pauseClick, job);
	WMSetWidgetPreferredSize(job->pauseButton, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(job->pauseButton)), 0);
	WMAddBoxWidget(line, job->pauseButton, False, False);
	job->cancelButton = WMCreateButton(line, WBTMomentaryPush);
	WMSetButtonFont(job->cancelButton, font);
	WMSetButtonText(job->cancelButton, _("Cancel"));
	WMSetButtonAction(job->cancelButton, cancelClick, job);
	WMSetWidgetPreferredSize(job->cancelButton, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(job->cancelButton)), 0);
	WMAddBoxWidget(line, job->cancelButton, False, False);
	WMAddBoxWidget(job->row, line, False, True);
	job->statusLabel = WMCreateLabel(job->row);
	WMSetLabelFont(job->statusLabel, font);
	WMSetLabelText(job->statusLabel, _("Waiting"));
	WMAddBoxWidget(job->row, job->statusLabel, False, True);
	if (job->kind != W_JOB_COMMAND) {
		/* the file being done: as wide as the row, its name shortened in the middle when longer */
		job->fileLabel = WMCreateLabel(job->row);
		WMSetLabelFont(job->fileLabel, font);
		WMSetLabelTextColor(job->fileLabel, job->scr->secondaryText ? job->scr->secondaryText : job->scr->disabledText);
		WMSetWidgetPreferredSize(job->fileLabel, 1, (unsigned)WMFontHeight(font));
		WMAddBoxWidget(job->row, job->fileLabel, False, True);
	}
	WMAddBoxWidget(jobsBox, job->row, False, True);
	WMMapSubwidgets(job->row);
	WMMapSubwidgets(line);
	WMMapWidget(job->row);
}

static void jobsWinClosed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	/* hidden while they go on; shown again with the next turn */
	if (jobsWin)
		WMUnmapWidget(jobsWin);
}

/* the window of the jobs, a row each (made when a job takes longer than its first moment) */
static void showJobs(WMScreen *scr)
{
	int i;
	Bool added = False;

	if (jobs == NULL || WMGetArrayItemCount(jobs) == 0)
		return;
	if (jobsWin == NULL) {
		jobsWin = WMCreateWindow(scr, "fileOperations");
		WMSetWindowTitle(jobsWin, _("File Operations"));
		WMSetWindowCloseAction(jobsWin, jobsWinClosed, NULL);
		jobsBox = WMCreateWindowBox(jobsWin);
		WMSetBoxSpacing(jobsBox, WMLargeSpacing);
		WMMapWidget(jobsBox);	/* the rows are in it: shown with the window */
		WMSetWindowFixedSize(jobsWin, True);	/* as tall as its rows, no more: fitted again as they come and go */
		WMRealizeWidget(jobsWin);
	}
	for (i = 0; i < (int)WMGetArrayItemCount(jobs); i++) {
		W_FileJob *job = WMGetFromArray(jobs, i);

		if (job->row == NULL) {
			addRow(job);
			added = True;
		}
		updateRow(job, added);
	}
	if (added) {
		WMRelayoutWindow(jobsWin);
		WMMapWidget(jobsWin);
	}
}
