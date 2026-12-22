/*
 * servicewatch.h -- a service of the system bus followed: private to libwings
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _SERVICEWATCH_H_
#define _SERVICEWATCH_H_

typedef struct W_ServiceWatch W_ServiceWatch;

/*
 * changed called when service (org.bluez...) signals something, starts or
 * leaves: once for the signals that come together, and never sooner than
 * restMs after the time before. NULL without a system bus.
 */
W_ServiceWatch *W_WatchService(const char *service, int restMs, void (*changed)(void *data), void *data);
void W_UnwatchService(W_ServiceWatch *watch);

#endif
