/*
 * WCmdJob.h -- a program of the system run in the background of a libwings program
 *
 * What takes time (connecting to a network, pairing a device, a scan) runs
 * while the window goes on: its output is read as it comes, through
 * libwings' input handlers, and done gets it with the exit status when it
 * ends. One at a time.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCMDJOB_H_
#define _WCMDJOB_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

typedef void CmdJobDone(int status, char *out, void *data);

/* program with args (NULL ended, without argv[0]); stdout and stderr together.
 * 0 when one runs already or it could not start */
int cmdjob_start(const char *program, const char *const *args, CmdJobDone *done, void *data);
int cmdjob_busy(void);
/* the one running ended now (SIGTERM): done gets what it said so far, a status not 0 */
void cmdjob_stop(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
