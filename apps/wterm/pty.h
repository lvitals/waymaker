/*
 * pty.h -- pseudo terminal of wterm
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_PTY_H
#define WTERM_PTY_H

#include <sys/types.h>
#include <WINGs/WUtil.h>

/* starts argv (NULL: $SHELL) on a new pty of cols x rows cells, width x height pixels;
 * returns the master fd or -1 */
int pty_spawn(char *const argv[], const char *termName, const char *cwd, Bool loginShell,
	      int cols, int rows, int width, int height, pid_t *pid);
void pty_set_size(int master, int cols, int rows, int width, int height);
/* the program reads the terminal's answers: the line discipline is not canonical with echo */
Bool pty_reads_answers(int master);

#endif
