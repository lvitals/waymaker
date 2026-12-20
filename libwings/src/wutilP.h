/*
 * wutilP.h -- private declarations shared by the WUtil sources
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WUTILP_H_
#define _WUTILP_H_

#include <WINGs/WUtil.h>

/* memory.c */
void *W_RetainedAlloc(size_t size);

/* notification.c */
void W_FlushASAPNotificationQueue(void);
void W_FlushIdleNotificationQueue(void);
Bool W_HaveIdleNotifications(void);
void W_ReleaseNotificationCenter(void);
void W_RemoveObservationsOfObject(void *object);

/* handlers.c */
void W_ReleaseHandlers(void);
void W_WakeEventLoop(void);	/* work for the loop of another's (WMSetEventLoopWakeup) */

/* error.c */
void W_VMessage(int level, const char *prefix, const char *fmt, va_list ap);

#endif
