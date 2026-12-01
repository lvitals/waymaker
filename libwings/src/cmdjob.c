/*
 * cmdjob.c -- a program of the system run in the background of a libwings program
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WCmdJob.h"
#include <WINGs/WCmdRun.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <WINGs/WINGs.h>

static struct {
	pid_t pid;
	int fd;
	WMHandlerID input;
	char *buf;
	size_t len, cap;
	CmdJobDone *done;
	void *data;
} job;

int cmdjob_busy(void)
{
	return job.pid != 0;
}

static void finish(void)
{
	CmdJobDone *done = job.done;
	void *data = job.data;
	int status = 1;
	char *out;

	WMDeleteInputHandler(job.input);
	close(job.fd);
	while (waitpid(job.pid, &status, 0) < 0 && errno == EINTR)
		;
	status = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
	out = job.buf ? job.buf : calloc(1, 1);
	job.buf = NULL;
	job.len = job.cap = 0;
	job.pid = 0;
	job.done = NULL;
	if (out)
		cmd_strip_escapes(out);
	if (done)
		done(status, out ? out : "", data);
	free(out);
}

void cmdjob_stop(void)
{
	if (job.pid == 0)
		return;
	kill(job.pid, SIGTERM);
	finish();	/* waits for it: SIGTERM ends bluetoothctl and nmcli at once */
}

static void readable(int fd, int mask, void *data)
{
	ssize_t r;

	(void)mask;
	(void)data;
	if (job.len + 1025 > job.cap) {
		size_t cap = job.cap ? job.cap * 2 : 4096;
		char *b = realloc(job.buf, cap);

		if (b == NULL) {
			finish();
			return;
		}
		job.buf = b;
		job.cap = cap;
	}
	r = read(fd, job.buf + job.len, job.cap - job.len - 1);
	if (r < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (r <= 0) {
		finish();
		return;
	}
	job.len += (size_t)r;
	job.buf[job.len] = 0;
}

int cmdjob_start(const char *program, const char *const *args, CmdJobDone *done, void *data)
{
	char *argv[40];
	int fd[2], i;
	pid_t pid;

	if (job.pid)
		return 0;
	argv[0] = (char *)program;
	for (i = 0; args && args[i] && i < 38; i++)
		argv[i + 1] = (char *)args[i];
	argv[i + 1] = NULL;
	if (pipe(fd) != 0)
		return 0;
	pid = fork();
	if (pid < 0) {
		close(fd[0]);
		close(fd[1]);
		return 0;
	}
	if (pid == 0) {
		int null = open("/dev/null", O_RDONLY);

		dup2(fd[1], 1);
		dup2(fd[1], 2);
		if (null >= 0)
			dup2(null, 0);
		close(fd[0]);
		close(fd[1]);
		cmd_child_env();
		execvp(program, argv);
		_exit(127);
	}
	close(fd[1]);
	fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
	fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	job.pid = pid;
	job.fd = fd[0];
	job.done = done;
	job.data = data;
	job.input = WMAddInputHandler(fd[0], WIReadMask, readable, NULL);
	return 1;
}
