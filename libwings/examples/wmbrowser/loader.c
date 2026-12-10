/*
 * loader.c -- fetches on threads, their answers on the event loop (loader.h)
 *
 * A load is the window thread's from its start to its end but for the
 * time a thread fetches it: the thread reads only its URL and its work,
 * writes only its answer and what the work made, then writes the load's address into a pipe and touches it
 * no more. The window's event loop reads the pipe (WMAddInputHandler),
 * tells done unless the load was cancelled meanwhile, frees it and
 * starts one that waits. Nothing else is shared: cancelled, the queue
 * and the count of threads are the window thread's alone.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "loader.h"

#include <WINGs/WUtil.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PER_SERVER 6		/* fetches at once from one server, as browsers open to one */
#define MAX_THREADS 16		/* fetches at once from all of them */

/*
 * The works (decoding, say) that run at once: the processors but one,
 * at least one, so that the window's thread has one of its own. The
 * fetches, which wait on the network, are not counted.
 */
static int workSlots, workBusy;
static pthread_mutex_t workLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t workFreed = PTHREAD_COND_INITIALIZER;

struct Load {
	char *url;
	const LoadWork *work;
	LoadDone *done;
	void *data;
	void *worked;
	int cancelled, started, threadless;	/* threadless: no thread could be made: its failure comes through the pipe too */
	char *server;		/* the scheme and authority of its URL: what PER_SERVER counts */
	/* the answer, written by the thread */
	unsigned char *bytes;
	size_t size;
	FetchInfo info;
	const char *error;
	Load *next;		/* waiting */
	Load *nextRunning;	/* started, its answer not read yet */
};

static int pipeFds[2] = { -1, -1 };
static Load *waiting, *lastWaiting;
static Load *runningLoads;
static int running;

static void freeLoad(Load *load)
{
	if (load->worked && load->work)
		load->work->drop(load->worked);
	wfree(load->url);
	wfree(load->server);
	free(load->bytes);
	FreeFetchInfo(&load->info);
	wfree(load);
}

/* the load handed back to the window thread: a pointer is fewer bytes than PIPE_BUF, written whole */
static void post(Load *load)
{
	ssize_t w;

	do
		w = write(pipeFds[1], &load, sizeof(load));
	while (w < 0 && errno == EINTR);
}

static void *fetchThread(void *arg)
{
	Load *load = arg;

	load->bytes = FetchURL(load->url, &load->size, &load->info, &load->error);
	if (load->bytes && load->work) {
		pthread_mutex_lock(&workLock);
		while (workBusy >= workSlots)
			pthread_cond_wait(&workFreed, &workLock);
		workBusy++;
		pthread_mutex_unlock(&workLock);
		load->worked = load->work->work(load->bytes, load->size);
		pthread_mutex_lock(&workLock);
		workBusy--;
		pthread_cond_signal(&workFreed);
		pthread_mutex_unlock(&workLock);
	}
	post(load);
	return NULL;
}

static void startWaiting(void);

static void answered(int fd, int mask, void *data)
{
	Load *load;
	ssize_t r;

	(void)mask;
	(void)data;
	r = read(fd, &load, sizeof(load));
	if (r != (ssize_t)sizeof(load))
		return;
	if (!load->threadless) {
		running--;
		for (Load **p = &runningLoads; *p; p = &(*p)->nextRunning)
			if (*p == load) {
				*p = load->nextRunning;
				break;
			}
	}
	if (!load->cancelled) {
		/* done keeps the bytes and the info */
		unsigned char *bytes = load->bytes;
		FetchInfo info = load->info;
		void *worked = load->worked;

		load->bytes = NULL;
		load->worked = NULL;
		memset(&load->info, 0, sizeof(load->info));
		load->done(load->url, bytes, load->size, &info, load->error, worked, load->data);
	}
	freeLoad(load);
	startWaiting();
}

/* the scheme and authority of a URL ("https://host:port"), a new string */
static char *serverOf(const char *url)
{
	const char *s = strstr(url, "://");

	if (s == NULL)
		return wstrdup(url);
	s += 3;
	return wstrndup(url, (size_t)(s - url) + strcspn(s, "/?#"));
}

static int runningFrom(const char *server)
{
	int n = 0;

	for (Load *l = runningLoads; l; l = l->nextRunning)
		n += strcmp(l->server, server) == 0;
	return n;
}

/* the waiting loads started in their order, each when its server has room and all of them have */
static void startWaiting(void)
{
	Load **p = &waiting;

	while (*p && running < MAX_THREADS) {
		Load *load = *p;
		pthread_attr_t attributes;
		pthread_t thread;
		int made;

		if (runningFrom(load->server) >= PER_SERVER) {
			p = &load->next;
			continue;
		}
		*p = load->next;
		if (lastWaiting == load) {
			lastWaiting = NULL;
			for (Load *l = waiting; l; l = l->next)
				lastWaiting = l;
		}
		load->next = NULL;
		load->started = 1;
		pthread_attr_init(&attributes);
		pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
		made = pthread_create(&thread, &attributes, fetchThread, load) == 0;
		pthread_attr_destroy(&attributes);
		if (made) {
			running++;
			load->nextRunning = runningLoads;
			runningLoads = load;
		} else {
			load->threadless = 1;
			load->error = "no thread can be made to read it";
			post(load);
		}
	}
}

Load *LoadInBackground(const char *url, const LoadWork *work, LoadDone *done, void *data)
{
	Load *load;

	if (pipeFds[0] < 0) {
		long processors = sysconf(_SC_NPROCESSORS_ONLN);

		/* set before the first thread is made: read by them under workLock */
		workSlots = processors > 2 ? (int)processors - 1 : 1;
		if (pipe(pipeFds) != 0)
			return NULL;
		fcntl(pipeFds[0], F_SETFD, FD_CLOEXEC);
		fcntl(pipeFds[1], F_SETFD, FD_CLOEXEC);
		WMAddInputHandler(pipeFds[0], WIReadMask, answered, NULL);
	}
	load = wmalloc(sizeof(Load));
	load->url = wstrdup(url);
	load->server = serverOf(url);
	load->work = work;
	load->done = done;
	load->data = data;
	if (lastWaiting)
		lastWaiting->next = load;
	else
		waiting = load;
	lastWaiting = load;
	startWaiting();
	return load;
}

void CancelLoad(Load *load)
{
	Load **p;

	if (load == NULL)
		return;
	if (load->started) {
		load->cancelled = 1;	/* freed when its thread answers */
		return;
	}
	for (p = &waiting; *p; p = &(*p)->next)
		if (*p == load) {
			*p = load->next;
			if (lastWaiting == load) {
				lastWaiting = NULL;
				for (Load *l = waiting; l; l = l->next)
					lastWaiting = l;
			}
			break;
		}
	freeLoad(load);
}
