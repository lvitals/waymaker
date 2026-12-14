/*
 * tools.c -- the system's own programs for SSH and OpenPGP keys
 *
 * The keys of SSH are OpenSSH's (ssh-keygen, ssh-copy-id), those of
 * OpenPGP GnuPG's (gpg, in its machine-readable mode): what they keep
 * stays theirs, as the other programs of the person read it. Each run
 * is a child of its own, watched from the main loop: its output read as
 * it comes, the child waited for when its output ends; the window goes
 * on meanwhile.
 *
 * A passphrase is never written on a command line (any program of the
 * computer may read those): gpg reads it on its input
 * (--passphrase-fd 0); OpenSSH asks for it through its askpass program,
 * which is wmkeys itself (SSH_ASKPASS, SSH_ASKPASS_REQUIRE=force):
 * started by ssh-keygen, it connects to a socket of the moment
 * ($XDG_RUNTIME_DIR/waymaker, 0600), sends the question, and prints the
 * answer: the passphrases given with the run, in turn, else the person
 * asked in a window (a server's password for ssh-copy-id).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmkeys.h"
#include "gui.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_OUTPUT (4u << 20)
#define MAX_ANSWER 4096

typedef struct {
	pid_t pid;
	int out;
	WMHandlerID outInput;
	WMData *output;
	ToolDone *done;
	void *data;
	/* askpass */
	int listener;
	WMHandlerID listenInput;
	char *socketPath;
	char **answers;	/* the passphrases still to give, NULL ended */
	int next;
} Run;

static void wipeString(char *s)
{
	if (s) {
		volatile char *p = s;

		while (*p)
			*p++ = 0;
		wfree(s);
	}
}

static void freeRun(Run *r)
{
	int i;

	if (r->outInput)
		WMDeleteInputHandler(r->outInput);
	if (r->out >= 0)
		close(r->out);
	if (r->listenInput)
		WMDeleteInputHandler(r->listenInput);
	if (r->listener >= 0)
		close(r->listener);
	if (r->socketPath) {
		unlink(r->socketPath);
		wfree(r->socketPath);
	}
	for (i = 0; r->answers && r->answers[i]; i++)
		wipeString(r->answers[i]);
	wfree(r->answers);
	if (r->output)
		WMReleaseData(r->output);
	wfree(r);
}

static void outputReadable(int fd, int mask, void *data)
{
	Run *r = data;
	char buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));
	int status = -1;
	char zero = 0;

	(void)mask;
	if (n < 0 && errno == EINTR)
		return;
	if (n > 0) {
		if (WMGetDataLength(r->output) < MAX_OUTPUT)
			WMAppendDataBytes(r->output, buf, (unsigned)n);
		return;
	}
	/* the output ended: the child has, or is about to */
	WMDeleteInputHandler(r->outInput);
	r->outInput = NULL;
	while (waitpid(r->pid, &status, 0) < 0 && errno == EINTR)
		;
	WMAppendDataBytes(r->output, &zero, 1);
	r->done(WIFEXITED(status) ? WEXITSTATUS(status) : -1, (const char *)WMDataBytes(r->output), r->data);
	freeRun(r);
}

/* --- askpass ---------------------------------------------------------------------------- */

typedef struct {
	Run *run;
	int fd;
} Asked;

static void answer(int fd, const char *text)
{
	if (text && write(fd, text, strlen(text)) >= 0 && write(fd, "\n", 1) >= 0) {
		/* given: the askpass prints it */
	}
	close(fd);
}

static void personAnswered(WMInputPanel *panel, const char *text, void *data)
{
	Asked *a = data;

	(void)panel;
	answer(a->fd, text);	/* cancelled: closed without an answer, the program gives up */
	wfree(a);
}

static void askpassCame(int fd, int mask, void *data)
{
	Run *r = data;
	char prompt[1024];
	ssize_t n;
	int conn = accept(fd, NULL, NULL);
	struct pollfd p;

	(void)mask;
	if (conn < 0)
		return;
	p.fd = conn;
	p.events = POLLIN;
	n = poll(&p, 1, 2000) > 0 ? read(conn, prompt, sizeof(prompt) - 1) : 0;
	prompt[n > 0 ? n : 0] = 0;
	if (r->answers && r->answers[r->next]) {
		answer(conn, r->answers[r->next++]);
	} else {
		Asked *a = wmalloc(sizeof(Asked));
		WMInputPanel *panel;

		a->run = r;
		a->fd = conn;
		panel = WMShowInputPanel(app.scr, app.win, _("Password"), *prompt ? prompt : _("A password is asked"), "",
					 _("OK"), _("Cancel"), personAnswered, a);
		if (panel)
			WMSetTextFieldSecure(panel->text, True);
	}
}

/* the socket the askpass of this run reaches us on: True when made */
static Bool askpassSocket(Run *r)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	struct sockaddr_un addr;
	unsigned char random[8];
	char *dir;
	int fd, i;

	if (runtime == NULL || *runtime == 0)
		return False;
	dir = wstrprintf("%s/waymaker", runtime);
	mkdir(dir, 0700);
	if ((fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC)) < 0 || read(fd, random, sizeof(random)) != sizeof(random)) {
		if (fd >= 0)
			close(fd);
		wfree(dir);
		return False;
	}
	close(fd);
	r->socketPath = wstrprintf("%s/askpass-%ld-", dir, (long)getpid());
	for (i = 0; i < (int)sizeof(random); i++) {
		char *more = wstrprintf("%s%02x", r->socketPath, random[i]);

		wfree(r->socketPath);
		r->socketPath = more;
	}
	wfree(dir);
	if (strlen(r->socketPath) >= sizeof(addr.sun_path))
		return False;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, r->socketPath, strlen(r->socketPath) + 1);
	if ((r->listener = socket(AF_UNIX, SOCK_STREAM, 0)) < 0)
		return False;
	fcntl(r->listener, F_SETFD, FD_CLOEXEC);
	if (bind(r->listener, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(r->listener, 4) < 0)
		return False;
	chmod(r->socketPath, 0600);
	r->listenInput = WMAddInputHandler(r->listener, WIReadMask, askpassCame, r);
	return True;
}

/* wmkeys run as OpenSSH's askpass: the question sent, the answer printed; 0 when there was one */
int tool_askpass(int argc, char **argv)
{
	const char *path = getenv("WMKEYS_ASKPASS_SOCKET");
	struct sockaddr_un addr;
	char buf[MAX_ANSWER];
	size_t have = 0;
	int fd;

	if (path == NULL || strlen(path) >= sizeof(addr.sun_path))
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path) + 1);
	if ((fd = socket(AF_UNIX, SOCK_STREAM, 0)) < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		return 1;
	if (argc > 1 && write(fd, argv[1], strlen(argv[1])) < 0)
		return 1;
	shutdown(fd, SHUT_WR);
	for (;;) {
		ssize_t n = read(fd, buf + have, sizeof(buf) - 1 - have);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		have += (size_t)n;
		if (have >= sizeof(buf) - 1)
			break;
	}
	close(fd);
	if (have == 0)
		return 1;	/* cancelled */
	if (fwrite(buf, 1, have, stdout) != have)
		return 1;
	memset(buf, 0, sizeof(buf));
	return 0;
}

/* --- running ----------------------------------------------------------------------------- */

static char selfPath[PATH_MAX];

void tool_set_self(const char *argv0)
{
	ssize_t n = readlink("/proc/self/exe", selfPath, sizeof(selfPath) - 1);

	if (n > 0)
		selfPath[n] = 0;
	else if (realpath(argv0, selfPath) == NULL)
		selfPath[0] = 0;
}

Bool tool_run(const char *const *argv, const char *input, const char *const *passphrases, ToolDone *done, void *data)
{
	Run *r = wmalloc(sizeof(Run));
	int out[2], in[2], i, n;
	pid_t pid;

	r->out = r->listener = -1;
	r->done = done;
	r->data = data;
	r->output = WMCreateDataWithCapacity(1024);
	if (passphrases) {
		for (n = 0; passphrases[n]; n++)
			;
		r->answers = wmalloc(sizeof(char *) * ((size_t)n + 1));
		for (i = 0; i < n; i++)
			r->answers[i] = wstrdup(passphrases[i]);
		r->answers[n] = NULL;
	}
	if ((passphrases || strstr(argv[0], "ssh")) && !askpassSocket(r)) {
		freeRun(r);
		return False;
	}
	if (pipe(out) < 0 || pipe(in) < 0) {
		freeRun(r);
		return False;
	}
	pid = fork();
	if (pid < 0) {
		close(out[0]);
		close(out[1]);
		close(in[0]);
		close(in[1]);
		freeRun(r);
		return False;
	}
	if (pid == 0) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		dup2(out[1], 2);
		close(in[0]);
		close(in[1]);
		close(out[0]);
		close(out[1]);
		setsid();	/* no terminal: the passphrases come through askpass or the input */
		if (r->socketPath && *selfPath) {
			setenv("SSH_ASKPASS", selfPath, 1);
			setenv("SSH_ASKPASS_REQUIRE", "force", 1);
			setenv("WMKEYS_ASKPASS_SOCKET", r->socketPath, 1);
		}
		setenv("LC_ALL", "C", 1);	/* the output read as the program writes it, not translated */
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(out[1]);
	close(in[0]);
	if (input) {
		size_t len = strlen(input), at = 0;

		while (at < len) {
			ssize_t w = write(in[1], input + at, len - at);

			if (w <= 0)
				break;
			at += (size_t)w;
		}
	}
	close(in[1]);
	r->pid = pid;
	r->out = out[0];
	fcntl(r->out, F_SETFD, FD_CLOEXEC);
	r->outInput = WMAddInputHandler(r->out, WIReadMask, outputReadable, r);
	return True;
}

/* the last line a program wrote that says what went wrong (new) */
char *tool_why(const char *output)
{
	const char *end = output + strlen(output), *start;

	while (end > output && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
		end--;
	start = end;
	while (start > output && start[-1] != '\n')
		start--;
	return end > start ? wstrndup(start, (size_t)(end - start)) : wstrdup(_("It failed"));
}

/* --- a conversation: the program's questions answered as they come ---------------------------- */

struct ToolTalk {
	pid_t pid;
	int out, status, in;
	WMHandlerID outInput, statusInput;
	WMData *output;	/* what it wrote, then its status lines */
	WMData *line;	/* the status line being read */
	ToolAsked *asked;
	ToolDone *done;
	void *data;
	Bool outDone, statusDone;
};

static void talkFinish(ToolTalk *t)
{
	int status = -1;
	char zero = 0;

	if (!t->outDone || !t->statusDone)
		return;
	if (t->in >= 0)
		close(t->in);
	t->in = -1;
	while (waitpid(t->pid, &status, 0) < 0 && errno == EINTR)
		;
	WMAppendDataBytes(t->output, &zero, 1);
	t->done(WIFEXITED(status) ? WEXITSTATUS(status) : -1, (const char *)WMDataBytes(t->output), t->data);
	WMReleaseData(t->output);
	WMReleaseData(t->line);
	wfree(t);
}

static void talkOutput(int fd, int mask, void *data)
{
	ToolTalk *t = data;
	char buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));

	(void)mask;
	if (n < 0 && errno == EINTR)
		return;
	if (n > 0) {
		if (WMGetDataLength(t->output) < MAX_OUTPUT)
			WMAppendDataBytes(t->output, buf, (unsigned)n);
		return;
	}
	WMDeleteInputHandler(t->outInput);
	close(t->out);
	t->outDone = True;
	talkFinish(t);
}

/* a whole status line: a question asked, or what it says kept with the output */
static void statusLine(ToolTalk *t, char *line)
{
	static const char *const kinds[] = { "GET_LINE ", "GET_BOOL ", "GET_HIDDEN ", NULL };
	int k;

	if (strncmp(line, "[GNUPG:] ", 9) != 0)
		return;
	WMAppendDataBytes(t->output, line, (unsigned)strlen(line));
	WMAppendDataBytes(t->output, "\n", 1);
	line += 9;
	for (k = 0; kinds[k]; k++)
		if (strncmp(line, kinds[k], strlen(kinds[k])) == 0) {
			char kind[16];

			snprintf(kind, sizeof(kind), "%.*s", (int)strlen(kinds[k]) - 1, kinds[k]);
			t->asked(t, kind, line + strlen(kinds[k]), t->data);
			return;
		}
}

static void talkStatus(int fd, int mask, void *data)
{
	ToolTalk *t = data;
	char buf[1024];
	ssize_t n = read(fd, buf, sizeof(buf)), i;

	(void)mask;
	if (n < 0 && errno == EINTR)
		return;
	if (n <= 0) {
		WMDeleteInputHandler(t->statusInput);
		close(t->status);
		t->statusDone = True;
		talkFinish(t);
		return;
	}
	for (i = 0; i < n; i++) {
		if (buf[i] == '\n') {
			char zero = 0;

			WMAppendDataBytes(t->line, &zero, 1);
			statusLine(t, (char *)WMDataBytes(t->line));
			WMSetDataLength(t->line, 0);
		} else if (WMGetDataLength(t->line) < MAX_ANSWER) {
			WMAppendDataBytes(t->line, buf + i, 1);
		}
	}
}

void tool_reply(ToolTalk *t, const char *text)
{
	if (t->in < 0)
		return;
	if (text == NULL) {
		/* cancelled: its input closed, it stops */
		close(t->in);
		t->in = -1;
		return;
	}
	if (write(t->in, text, strlen(text)) < 0 || write(t->in, "\n", 1) < 0) {
		close(t->in);
		t->in = -1;
	}
}

ToolTalk *tool_talk(const char *const *argv, ToolAsked *asked, ToolDone *done, void *data)
{
	ToolTalk *t;
	int out[2], in[2], st[2];
	pid_t pid;

	if (pipe(out) < 0)
		return NULL;
	if (pipe(in) < 0) {
		close(out[0]);
		close(out[1]);
		return NULL;
	}
	if (pipe(st) < 0) {
		close(out[0]);
		close(out[1]);
		close(in[0]);
		close(in[1]);
		return NULL;
	}
	pid = fork();
	if (pid < 0) {
		close(out[0]);
		close(out[1]);
		close(in[0]);
		close(in[1]);
		close(st[0]);
		close(st[1]);
		return NULL;
	}
	if (pid == 0) {
		/* its input the answers (--command-fd 0), its questions on 3 (--status-fd 3) */
		int status = dup(st[1]);

		dup2(in[0], 0);
		dup2(out[1], 1);
		dup2(out[1], 2);
		dup2(status, 3);
		close(status);
		if (in[0] > 3)
			close(in[0]);
		if (in[1] > 3)
			close(in[1]);
		if (out[0] > 3)
			close(out[0]);
		if (out[1] > 3)
			close(out[1]);
		if (st[0] > 3)
			close(st[0]);
		if (st[1] > 3)
			close(st[1]);
		setsid();
		setenv("LC_ALL", "C", 1);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(out[1]);
	close(in[0]);
	close(st[1]);
	t = wmalloc(sizeof(ToolTalk));
	t->pid = pid;
	t->out = out[0];
	t->in = in[1];
	t->status = st[0];
	t->output = WMCreateDataWithCapacity(1024);
	t->line = WMCreateDataWithCapacity(256);
	t->asked = asked;
	t->done = done;
	t->data = data;
	fcntl(t->out, F_SETFD, FD_CLOEXEC);
	fcntl(t->in, F_SETFD, FD_CLOEXEC);
	fcntl(t->status, F_SETFD, FD_CLOEXEC);
	t->outInput = WMAddInputHandler(t->out, WIReadMask, talkOutput, t);
	t->statusInput = WMAddInputHandler(t->status, WIReadMask, talkStatus, t);
	return t;
}
