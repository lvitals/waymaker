/*
 * loader.c -- fetches on threads, their answers on the event loop (loader.h)
 *
 * A load is the window thread's from its start to its end but for the
 * time a thread fetches it: the thread reads only its URL, writes only
 * its answer, then writes the load's address into a pipe and touches it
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

#define MAX_THREADS 6		/* at once, as browsers open to one server */

struct Load {
	char *url;
	LoadDone *done;
	void *data;
	int cancelled, started, threadless;	/* threadless: no thread could be made: its failure comes through the pipe too */
	/* the answer, written by the thread */
	unsigned char *bytes;
	size_t size;
	FetchInfo info;
	const char *error;
	Load *next;		/* waiting */
};

static int pipeFds[2] = { -1, -1 };
static Load *waiting, *lastWaiting;
static int running;

static void freeLoad(Load *load)
{
	wfree(load->url);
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
	if (!load->threadless)
		running--;
	if (!load->cancelled) {
		/* done keeps the bytes and the info */
		unsigned char *bytes = load->bytes;
		FetchInfo info = load->info;

		load->bytes = NULL;
		memset(&load->info, 0, sizeof(load->info));
		load->done(load->url, bytes, load->size, &info, load->error, load->data);
	}
	freeLoad(load);
	startWaiting();
}

static void startWaiting(void)
{
	while (waiting && running < MAX_THREADS) {
		Load *load = waiting;
		pthread_attr_t attributes;
		pthread_t thread;
		int made;

		waiting = load->next;
		if (waiting == NULL)
			lastWaiting = NULL;
		load->next = NULL;
		load->started = 1;
		pthread_attr_init(&attributes);
		pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
		made = pthread_create(&thread, &attributes, fetchThread, load) == 0;
		pthread_attr_destroy(&attributes);
		if (made) {
			running++;
		} else {
			load->threadless = 1;
			load->error = "no thread can be made to read it";
			post(load);
		}
	}
}

Load *LoadInBackground(const char *url, LoadDone *done, void *data)
{
	Load *load;

	if (pipeFds[0] < 0) {
		if (pipe(pipeFds) != 0)
			return NULL;
		fcntl(pipeFds[0], F_SETFD, FD_CLOEXEC);
		fcntl(pipeFds[1], F_SETFD, FD_CLOEXEC);
		WMAddInputHandler(pipeFds[0], WIReadMask, answered, NULL);
	}
	load = wmalloc(sizeof(Load));
	load->url = wstrdup(url);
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
