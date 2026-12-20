/*
 * notification.c -- notification center and notification queues
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <string.h>

struct W_Notification {
	char *name;
	void *object;
	void *clientData;
	int refCount;
};

typedef struct Observer {
	WMNotificationObserverAction *action;
	void *observer;
	char *name;	/* NULL = any */
	void *object;	/* NULL = any */
	Bool removed;
} Observer;

static WMArray *observers = NULL;
static int postingDepth = 0;

WMNotification *WMCreateNotification(const char *name, void *object, void *clientData)
{
	WMNotification *n = wmalloc(sizeof(WMNotification));

	n->name = wstrdup(name);
	n->object = object;
	n->clientData = clientData;
	n->refCount = 1;
	return n;
}

void WMReleaseNotification(WMNotification *n)
{
	if (n == NULL || --n->refCount > 0)
		return;
	wfree(n->name);
	wfree(n);
}

WMNotification *WMRetainNotification(WMNotification *n)
{
	n->refCount++;
	return n;
}

void *WMGetNotificationClientData(WMNotification *n)
{
	return n->clientData;
}

void *WMGetNotificationObject(WMNotification *n)
{
	return n->object;
}

const char *WMGetNotificationName(WMNotification *n)
{
	return n->name;
}

static void freeObserver(void *data)
{
	Observer *o = data;

	wfree(o->name);
	wfree(o);
}

void WMAddNotificationObserver(WMNotificationObserverAction *action, void *observer,
			       const char *name, void *object)
{
	Observer *o = wmalloc(sizeof(Observer));

	if (observers == NULL)
		observers = WMCreateArrayWithDestructor(16, freeObserver);
	o->action = action;
	o->observer = observer;
	o->name = name ? wstrdup(name) : NULL;
	o->object = object;
	WMAddToArray(observers, o);
}

/* Observers removed while a notification is being posted are only marked;
 * the array is compacted once the outermost post finishes. */
static void purgeRemoved(void)
{
	int i = 0;

	if (observers == NULL || postingDepth > 0)
		return;
	while (i < WMGetArrayItemCount(observers)) {
		Observer *o = WMGetFromArray(observers, i);

		if (o->removed)
			WMDeleteFromArray(observers, i);
		else
			i++;
	}
}

void WMPostNotification(WMNotification *n)
{
	int i, count;

	if (observers == NULL)
		return;
	WMRetainNotification(n);
	postingDepth++;
	/* observers added during the post are not called for it */
	count = WMGetArrayItemCount(observers);
	for (i = 0; i < count; i++) {
		Observer *o = WMGetFromArray(observers, i);

		if (o->removed)
			continue;
		if (o->name && strcmp(o->name, n->name) != 0)
			continue;
		if (o->object && o->object != n->object)
			continue;
		o->action(o->observer, n);
	}
	postingDepth--;
	purgeRemoved();
	WMReleaseNotification(n);
}

void WMRemoveNotificationObserver(void *observer)
{
	WMRemoveNotificationObserverWithName(observer, NULL, NULL);
}

void WMRemoveNotificationObserverWithName(void *observer, const char *name, void *object)
{
	int i;

	if (observers == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(observers); i++) {
		Observer *o = WMGetFromArray(observers, i);

		if (o->observer != observer)
			continue;
		if (name && (o->name == NULL || strcmp(o->name, name) != 0))
			continue;
		if (object && o->object != object)
			continue;
		o->removed = True;
	}
	purgeRemoved();
}

/* what watched this object, which is going away: nothing of its address is told to them again */
void W_RemoveObservationsOfObject(void *object)
{
	int i;

	if (observers == NULL || object == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(observers); i++) {
		Observer *o = WMGetFromArray(observers, i);

		if (o->object == object)
			o->removed = True;
	}
	purgeRemoved();
}

void WMPostNotificationName(const char *name, void *object, void *clientData)
{
	WMNotification *n = WMCreateNotification(name, object, clientData);

	WMPostNotification(n);
	WMReleaseNotification(n);
}

void W_ReleaseNotificationCenter(void)
{
	WMFreeArray(observers);
	observers = NULL;
}

/* --- notification queues ------------------------------------------- */

struct W_NotificationQueue {
	WMArray *asapQueue;
	WMArray *idleQueue;
	struct W_NotificationQueue *next;
};

static WMNotificationQueue *defaultQueue = NULL;
static WMNotificationQueue *queueList = NULL;

static void releaseNotif(void *n)
{
	WMReleaseNotification(n);
}

WMNotificationQueue *WMCreateNotificationQueue(void)
{
	WMNotificationQueue *q = wmalloc(sizeof(WMNotificationQueue));

	q->asapQueue = WMCreateArrayWithDestructor(8, releaseNotif);
	q->idleQueue = WMCreateArrayWithDestructor(8, releaseNotif);
	q->next = queueList;
	queueList = q;
	return q;
}

WMNotificationQueue *WMGetDefaultNotificationQueue(void)
{
	if (defaultQueue == NULL)
		defaultQueue = WMCreateNotificationQueue();
	return defaultQueue;
}

static Bool matches(WMNotification *a, WMNotification *b, unsigned mask)
{
	if ((mask & WNCOnName) && strcmp(a->name, b->name) != 0)
		return False;
	if ((mask & WNCOnSender) && a->object != b->object)
		return False;
	return True;
}

static void dequeueFrom(WMArray *queue, WMNotification *n, unsigned mask)
{
	int i = 0;

	while (i < WMGetArrayItemCount(queue)) {
		if (matches(WMGetFromArray(queue, i), n, mask))
			WMDeleteFromArray(queue, i);
		else
			i++;
	}
}

void WMDequeueNotificationMatching(WMNotificationQueue *q, WMNotification *n, unsigned mask)
{
	if (mask == WNCNotCoalesce)
		mask = WNCOnName | WNCOnSender;
	dequeueFrom(q->asapQueue, n, mask);
	dequeueFrom(q->idleQueue, n, mask);
}

void WMEnqueueNotification(WMNotificationQueue *q, WMNotification *n, WMPostingStyle style)
{
	WMEnqueueCoalesceNotification(q, n, style, WNCOnName | WNCOnSender);
}

void WMEnqueueCoalesceNotification(WMNotificationQueue *q, WMNotification *n,
				   WMPostingStyle style, unsigned mask)
{
	if (mask != WNCNotCoalesce)
		WMDequeueNotificationMatching(q, n, mask);

	switch (style) {
	case WMPostNow:
		WMPostNotification(n);
		WMReleaseNotification(n);
		break;
	case WMPostASAP:
		WMAddToArray(q->asapQueue, n);
		W_WakeEventLoop();
		break;
	case WMPostWhenIdle:
	default:
		WMAddToArray(q->idleQueue, n);
		W_WakeEventLoop();
		break;
	}
}

static void flush(Bool idle)
{
	WMNotificationQueue *q;

	for (q = queueList; q; q = q->next) {
		WMArray *queue = idle ? q->idleQueue : q->asapQueue;

		while (WMGetArrayItemCount(queue) > 0) {
			WMNotification *n = WMGetFromArray(queue, 0);

			WMRetainNotification(n);
			WMDeleteFromArray(queue, 0);
			WMPostNotification(n);
			WMReleaseNotification(n);
		}
	}
}

void W_FlushASAPNotificationQueue(void)
{
	flush(False);
}

void W_FlushIdleNotificationQueue(void)
{
	flush(True);
}

Bool W_HaveIdleNotifications(void)
{
	WMNotificationQueue *q;

	for (q = queueList; q; q = q->next)
		if (WMGetArrayItemCount(q->idleQueue) > 0 || WMGetArrayItemCount(q->asapQueue) > 0)
			return True;
	return False;
}
