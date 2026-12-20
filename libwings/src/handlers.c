/*
 * handlers.c -- timers, idle handlers and file descriptor watches
 *
 * The loop is built on poll(2). A toolkit backend registers its own file
 * descriptor (a Wayland socket, for example) as an input handler, so a
 * single loop serves the toolkit and the application.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <errno.h>
#include <poll.h>

typedef struct TimerHandler {
	WMCallback *callback;
	void *clientData;
	long when;	/* absolute, milliseconds */
	int interval;	/* > 0 for persistent timers */
	struct TimerHandler *next;
} TimerHandler;

typedef struct IdleHandler {
	WMCallback *callback;
	void *clientData;
} IdleHandler;

typedef struct InputHandler {
	WMInputProc *callback;
	void *clientData;
	int fd;
	int mask;
} InputHandler;

static TimerHandler *timerList = NULL;	/* sorted by `when` */
/* the timers due, being run (W_CheckTimerHandlers): one deleted meanwhile (its widget destroyed by
 * the one before) is taken out of here and never runs */
static TimerHandler *dueList = NULL;
static WMArray *idleHandlers = NULL;
/* the idle handlers being run, innermost first (a modal loop inside one runs the next ones): one
 * deleted meanwhile is marked, its callback NULL, and skipped */
typedef struct IdleBatch {
	WMArray *handlers;
	struct IdleBatch *outer;
} IdleBatch;
static IdleBatch *runningIdle = NULL;
static WMArray *inputHandlers = NULL;

#define INPUT_POLL_MS 30	/* input handlers' descriptors, for a loop that does not watch them */

static void (*wakeProc)(void *data);
static void *wakeData;

void WMSetEventLoopWakeup(void (*wake)(void *data), void *data)
{
	wakeProc = wake;
	wakeData = data;
}

void W_WakeEventLoop(void)
{
	if (wakeProc)
		wakeProc(wakeData);
}

int WMEventLoopDelay(void)
{
	int next = W_MillisecondsToNextTimer();

	if ((idleHandlers && WMGetArrayItemCount(idleHandlers) > 0) || W_HaveIdleNotifications())
		return 0;
	if (inputHandlers && WMGetArrayItemCount(inputHandlers) > 0 && (next < 0 || next > INPUT_POLL_MS))
		next = INPUT_POLL_MS;
	return next;
}

static void enqueueTimer(TimerHandler *handler)
{
	TimerHandler **link = &timerList;

	while (*link && (*link)->when <= handler->when)
		link = &(*link)->next;
	handler->next = *link;
	*link = handler;
}

static WMHandlerID addTimer(int ms, int interval, WMCallback *callback, void *cdata)
{
	TimerHandler *handler = wmalloc(sizeof(TimerHandler));

	if (ms < 0)
		ms = 0;
	handler->callback = callback;
	handler->clientData = cdata;
	handler->when = wgetmilliseconds() + ms;
	handler->interval = interval;
	enqueueTimer(handler);
	W_WakeEventLoop();
	return handler;
}

WMHandlerID WMAddTimerHandler(int milliseconds, WMCallback *callback, void *cdata)
{
	return addTimer(milliseconds, 0, callback, cdata);
}

WMHandlerID WMAddPersistentTimerHandler(int milliseconds, WMCallback *callback, void *cdata)
{
	return addTimer(milliseconds, milliseconds > 0 ? milliseconds : 1, callback, cdata);
}

static Bool unlinkFrom(TimerHandler **link, TimerHandler *target)
{
	while (*link) {
		if (*link == target) {
			*link = target->next;
			return True;
		}
		link = &(*link)->next;
	}
	return False;
}

/* waiting or due: deleted either way */
static Bool unlinkTimer(TimerHandler *target)
{
	return unlinkFrom(&timerList, target) || unlinkFrom(&dueList, target);
}

static void deleteWithData(TimerHandler **link, void *cdata)
{
	while (*link) {
		TimerHandler *h = *link;

		if (h->clientData == cdata) {
			*link = h->next;
			wfree(h);
		} else {
			link = &h->next;
		}
	}
}

void WMDeleteTimerHandler(WMHandlerID handlerID)
{
	TimerHandler *handler = handlerID;

	if (handler && unlinkTimer(handler))
		wfree(handler);
}

void WMDeleteTimerWithClientData(void *cdata)
{
	deleteWithData(&timerList, cdata);
	deleteWithData(&dueList, cdata);
}

Bool W_HaveTimerHandlers(void)
{
	return timerList != NULL;
}

int W_MillisecondsToNextTimer(void)
{
	long delta;

	if (timerList == NULL)
		return -1;
	delta = timerList->when - wgetmilliseconds();
	if (delta < 0)
		delta = 0;
	return (int)delta;
}

Bool W_CheckTimerHandlers(void)
{
	long now = wgetmilliseconds();
	Bool ran = False;
	/* timers enqueued while running (persistent ones too) wait for the next call */
	TimerHandler **tail = &dueList;

	while (*tail)
		tail = &(*tail)->next;	/* a call inside a callback (a modal loop): after the outer ones */
	while (timerList && timerList->when <= now) {
		TimerHandler *h = timerList;

		timerList = h->next;
		h->next = NULL;
		*tail = h;
		tail = &h->next;
	}
	while (dueList) {
		TimerHandler *h = dueList;

		dueList = h->next;
		h->next = NULL;
		if (h->interval > 0) {
			/* re-arm first so the callback may delete it */
			h->when = now + h->interval;
			enqueueTimer(h);
			h->callback(h->clientData);
		} else {
			WMCallback *cb = h->callback;
			void *data = h->clientData;

			wfree(h);
			cb(data);
		}
		ran = True;
	}
	W_FlushASAPNotificationQueue();
	return ran;
}

WMHandlerID WMAddIdleHandler(WMCallback *callback, void *cdata)
{
	IdleHandler *handler = wmalloc(sizeof(IdleHandler));

	if (idleHandlers == NULL)
		idleHandlers = WMCreateArrayWithDestructor(4, wfree);
	handler->callback = callback;
	handler->clientData = cdata;
	WMAddToArray(idleHandlers, handler);
	W_WakeEventLoop();
	return handler;
}

/* the handlers of the batches running that match (this one, or all with cdata): never called */
static void markRunningIdle(IdleHandler *handler, void *cdata)
{
	IdleBatch *b;
	IdleHandler *h;
	WMArrayIterator iter;

	for (b = runningIdle; b; b = b->outer)
		WM_ITERATE_ARRAY(b->handlers, h, iter)
			if (handler ? h == handler : h->clientData == cdata)
				h->callback = NULL;
}

void WMDeleteIdleHandler(WMHandlerID handlerID)
{
	if (handlerID == NULL)
		return;
	markRunningIdle(handlerID, NULL);
	if (idleHandlers)
		WMRemoveFromArray(idleHandlers, handlerID);
}

void WMDeleteIdleWithClientData(void *cdata)
{
	int i = 0;

	markRunningIdle(NULL, cdata);
	while (idleHandlers && i < WMGetArrayItemCount(idleHandlers)) {
		IdleHandler *h = WMGetFromArray(idleHandlers, i);

		if (h->clientData == cdata)
			WMDeleteFromArray(idleHandlers, i);
		else
			i++;
	}
}

Bool W_CheckIdleHandlers(void)
{
	WMArray *handlers;
	IdleHandler *h;
	IdleBatch batch;
	int i;
	Bool hadNotifications = W_HaveIdleNotifications();

	W_FlushIdleNotificationQueue();

	if (idleHandlers == NULL || WMGetArrayItemCount(idleHandlers) == 0)
		return hadNotifications;

	/* idle handlers run once: take the current list, new ones wait */
	handlers = idleHandlers;
	idleHandlers = WMCreateArrayWithDestructor(4, wfree);
	batch.handlers = handlers;
	batch.outer = runningIdle;
	runningIdle = &batch;
	for (i = 0; i < WMGetArrayItemCount(handlers); i++) {
		h = WMGetFromArray(handlers, i);
		if (h->callback)
			h->callback(h->clientData);
	}
	runningIdle = batch.outer;
	WMFreeArray(handlers);
	return True;
}

WMHandlerID WMAddInputHandler(int fd, int condition, WMInputProc *proc, void *clientData)
{
	InputHandler *handler = wmalloc(sizeof(InputHandler));

	if (inputHandlers == NULL)
		inputHandlers = WMCreateArrayWithDestructor(4, wfree);
	handler->fd = fd;
	handler->mask = condition;
	handler->callback = proc;
	handler->clientData = clientData;
	WMAddToArray(inputHandlers, handler);
	W_WakeEventLoop();
	return handler;
}

void WMDeleteInputHandler(WMHandlerID handlerID)
{
	if (inputHandlers && handlerID)
		WMRemoveFromArray(inputHandlers, handlerID);
}

static Bool handleInput(int timeout)
{
	struct pollfd *fds;
	InputHandler **snapshot;
	int count, i, n;
	Bool ran = False;

	count = WMGetArrayItemCount(inputHandlers);
	if (count <= 0) {
		if (timeout != 0) {
			if (timeout < 0) {
				/* nothing can ever wake us up */
				return False;
			}
			wusleep((unsigned)timeout * 1000u);
		}
		return False;
	}

	fds = wmalloc(sizeof(struct pollfd) * (size_t)count);
	snapshot = wmalloc(sizeof(InputHandler *) * (size_t)count);
	for (i = 0; i < count; i++) {
		InputHandler *h = WMGetFromArray(inputHandlers, i);

		snapshot[i] = h;
		fds[i].fd = h->fd;
		fds[i].events = 0;
		if (h->mask & WIReadMask)
			fds[i].events |= POLLIN;
		if (h->mask & WIWriteMask)
			fds[i].events |= POLLOUT;
		if (h->mask & WIExceptMask)
			fds[i].events |= POLLPRI;
		fds[i].revents = 0;
	}

	n = poll(fds, (nfds_t)count, timeout);
	if (n < 0 && errno != EINTR)
		wsyserror("poll() failed");

	for (i = 0; n > 0 && i < count; i++) {
		int mask = 0;

		if (fds[i].revents == 0)
			continue;
		/* the handler may have been removed by an earlier callback */
		if (WMFindInArray(inputHandlers, NULL, snapshot[i]) == WM_NOTFOUND)
			continue;
		if (fds[i].revents & (POLLIN | POLLHUP | POLLERR))
			mask |= WIReadMask;
		if (fds[i].revents & POLLOUT)
			mask |= WIWriteMask;
		if (fds[i].revents & POLLPRI)
			mask |= WIExceptMask;
		if (fds[i].revents & POLLNVAL)
			mask |= WIExceptMask;
		snapshot[i]->callback(snapshot[i]->fd, mask, snapshot[i]->clientData);
		ran = True;
	}
	wfree(fds);
	wfree(snapshot);
	W_FlushASAPNotificationQueue();
	return ran;
}

Bool WHandleEvents(int timeout_ms)
{
	Bool ran;
	int next;

	ran = W_CheckTimerHandlers();
	if (ran)
		timeout_ms = 0;

	if ((idleHandlers && WMGetArrayItemCount(idleHandlers) > 0) || W_HaveIdleNotifications()) {
		/* run idle work only if no input is ready right now (a poll with a
		 * timeout of 0 too: a compositor's event loop calls it that way) */
		if (!handleInput(0))
			return W_CheckIdleHandlers() || ran;
		return True;
	}

	next = W_MillisecondsToNextTimer();
	if (next >= 0 && (timeout_ms < 0 || next < timeout_ms))
		timeout_ms = next;

	if (handleInput(timeout_ms))
		ran = True;
	if (W_CheckTimerHandlers())
		ran = True;
	return ran;
}

void W_ReleaseHandlers(void)
{
	while (timerList) {
		TimerHandler *next = timerList->next;

		wfree(timerList);
		timerList = next;
	}
	WMFreeArray(idleHandlers);
	idleHandlers = NULL;
	WMFreeArray(inputHandlers);
	inputHandlers = NULL;
}
