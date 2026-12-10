/*
 * loader.h -- fetches that do not stop the window: FetchURL on threads (loader.c)
 *
 * Each URL is fetched (fetch.h) on a thread of its own, at most
 * MAX_THREADS at once, the others waiting their turn. What comes back
 * is given on the thread of the window, from its event loop (a pipe
 * watched with WMAddInputHandler): done runs there, never on a thread.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_LOADER_H
#define WMBROWSER_LOADER_H

#include "fetch.h"

typedef struct Load Load;

/*
 * What came of a load: bytes (malloc'ed, done's to keep or free; NULL
 * when they could not be read, error then says why) and info (done's to
 * keep or let go with FreeFetchInfo).
 */
typedef void LoadDone(const char *url, unsigned char *bytes, size_t size, FetchInfo *info, const char *error,
		      void *data);

/* url fetched in the background, done told on the event loop; NULL when no thread can be made */
Load *LoadInBackground(const char *url, LoadDone *done, void *data);

/* done will not be told: a load waiting is dropped, one running ends on its thread and its answer is thrown away */
void CancelLoad(Load *load);

#endif
