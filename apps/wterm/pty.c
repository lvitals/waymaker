/*
 * pty.c -- pseudo terminal and the child process
 *
 * posix_openpt / grantpt / unlockpt / ptsname, then fork: the child
 * starts a session, opens the slave, makes it its controlling terminal
 * (TIOCSCTTY) and execs the command. The window size is set with the
 * TIOCSWINSZ ioctl, the interface every Unix terminal uses (standardized
 * as tcsetwinsize() in POSIX.1-2024).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "pty.h"

#include <errno.h>
#include <fcntl.h>
#include <langinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

int pty_spawn(char *const argv[], const char *termName, const char *cwd, Bool loginShell,
	      int cols, int rows, int width, int height, pid_t *pid)
{
	int master, slave;
	char *slaveName;
	pid_t child;

	master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master < 0)
		return -1;
	if (grantpt(master) != 0 || unlockpt(master) != 0 || (slaveName = ptsname(master)) == NULL) {
		close(master);
		return -1;
	}
	slaveName = strdup(slaveName);
	fcntl(master, F_SETFD, FD_CLOEXEC);
	pty_set_size(master, cols, rows, width, height);

	child = fork();
	if (child < 0) {
		free(slaveName);
		close(master);
		return -1;
	}
	if (child == 0) {
		struct termios t;
		char *shell = NULL;
		const char *program;
		char *argv0;

		setsid();
		slave = open(slaveName, O_RDWR);
		if (slave < 0)
			_exit(127);
#ifdef TIOCSCTTY
		/* the controlling terminal from now on: Linux makes it so at the open,
		 * the BSDs only by this ioctl (without it sudo and ssh find no /dev/tty) */
		ioctl(slave, TIOCSCTTY, 0);
#endif
		close(master);
		if (tcgetattr(slave, &t) == 0) {
			/* sane defaults; ERASE is DEL as rxvt-unicode sends it */
			t.c_cc[VERASE] = 0x7f;
			t.c_iflag |= ICRNL | IXON;
			t.c_oflag |= OPOST | ONLCR;
			t.c_lflag |= ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN;
			tcsetattr(slave, TCSANOW, &t);
		}
		dup2(slave, 0);
		dup2(slave, 1);
		dup2(slave, 2);
		if (slave > 2)
			close(slave);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		setenv("TERM", termName, 1);
		setenv("COLORTERM", "truecolor", 1);
		unsetenv("COLUMNS");
		unsetenv("LINES");
		/* the terminal speaks UTF-8: in a locale of other characters (none set, C) the shell
		 * takes the bytes of a ç for Meta keys, so the characters are UTF-8 ones */
		if (strcmp(nl_langinfo(CODESET), "UTF-8") != 0 && (getenv("LC_ALL") == NULL || !*getenv("LC_ALL")))
			setenv("LC_CTYPE", "C.UTF-8", 1);
		if (cwd && chdir(cwd) != 0)
			perror(cwd);
		if (argv && argv[0]) {
			execvp(argv[0], argv);
			perror(argv[0]);
			_exit(127);
		}
		shell = getenv("SHELL");
		program = shell && *shell ? shell : "/bin/sh";
		/* a login shell gets "-name" as argv[0] */
		if (loginShell) {
			const char *base = strrchr(program, '/');

			argv0 = malloc(strlen(program) + 2);
			argv0[0] = '-';
			strcpy(argv0 + 1, base ? base + 1 : program);
		} else {
			argv0 = (char *)program;
		}
		execl(program, argv0, (char *)NULL);
		perror(program);
		_exit(127);
	}
	free(slaveName);
	*pid = child;
	return master;
}

void pty_set_size(int master, int cols, int rows, int width, int height)
{
	struct winsize ws;

	memset(&ws, 0, sizeof(ws));
	ws.ws_col = (unsigned short)cols;
	ws.ws_row = (unsigned short)rows;
	ws.ws_xpixel = (unsigned short)width;
	ws.ws_ypixel = (unsigned short)height;
#ifdef TIOCSWINSZ
	ioctl(master, TIOCSWINSZ, &ws);
#else
	tcsetwinsize(master, &ws);	/* POSIX.1-2024 */
#endif
}

/*
 * Whether a program waits for the terminal's answers: it asks with the
 * line discipline out of canonical mode or without echo, to read them as
 * they come. In canonical mode with echo (the shell running a command,
 * cat of a binary file) an answer would be shown and then read as a
 * line typed, a command.
 */
Bool pty_reads_answers(int master)
{
	struct termios t;

	if (tcgetattr(master, &t) != 0)
		return True;
	return !((t.c_lflag & ICANON) && (t.c_lflag & ECHO));
}
