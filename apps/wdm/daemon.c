/*
 * daemon.c -- wdm, the login manager of Waymaker
 *
 *   wdm                 the daemon, as root (wdm.service): the login screen
 *                       on FirstVT, the sessions, the login screen again
 *                       after each logout
 *   wdm --switch        another login screen on a free terminal (switching
 *                       user), asked of the daemon running
 *   wdm --nested [-- COMMAND...]
 *                       a test inside the current desktop, as you: the login
 *                       screen in a window, your own password checked by
 *                       PAM, then COMMAND (else the session chosen) runs;
 *                       when it ends, wdm ends (make run)
 *
 * What runs when nobody is logged in: this daemon, and for each screen a
 * greeter process holding the greeter user's PAM session (logind's class
 * "greeter") with the compositor and wdm-greeter under it. Once someone is
 * authenticated the session starts on a terminal of its own while the login
 * screen stays shown, its background alone; the session's compositor
 * takes its terminal over, that terminal is shown (by the session itself,
 * else by us) and the login screen ends, all of it, a moment later: from
 * the login screen's picture to the session's, never the console between
 * them. Other sessions are shown their terminal before they start, as
 * their compositors expect. What stays is this daemon and the worker holding the person's PAM
 * session, waiting for it to end: then the login screen comes back.
 *
 * Security:
 *   - the greeter runs as its own user (GreeterUser), never root, in a
 *     session of its own; its socket accepts only that user (peer
 *     credentials) and is in a directory only root enters;
 *   - each attempt is a worker process of its own, PAM inside it; the
 *     daemon only passes the conversation on, and wipes what it passed;
 *   - the greeter names a session; the daemon looks its command up in the
 *     .desktop files itself; timed and automatic logins are checked
 *     against the settings, not taken from the greeter;
 *   - the greeter is in a session and on a terminal of its own, apart from
 *     the person's, and ends (its whole session) once theirs is shown;
 *     nothing it had is inherited;
 *   - the session's environment is made anew, its descriptors closed,
 *     core dumps off (worker.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* the system's own interfaces: glibc's on Linux (struct ucred, initgroups), all of a BSD's by default */
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "wdm.h"

#include <WINGs/WCmdRun.h>

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define MAX_DISPLAYS 8
#define MAX_POLL (MAX_DISPLAYS * 3 + 2)
#define RUN_DIR_MODE 0711	/* the greeters reach their sockets by name, list nothing */
#define SOCKET_MODE 0600
#define CONTROL_MODE 0666	/* anyone at the console may ask for another login screen */
#define GREETER_HOME_MODE 0750
#define STATE_MODE 0755	/* the state: root's, read by the greeter */
#define CRASH_WINDOW 60	/* seconds: a greeter that dies this often... */
#define MAX_CRASHES 5	/* ...this many times is not started again */
#define STOP_GRACE_MS 3000	/* a greeter asked to end, then killed */
#define POLL_MS 1000
#define HANDOFF_POLL_MS 100	/* a session coming: its terminal looked at this often */
#define HANDOFF_SETTLE_MS 300	/* its compositor took the terminal (and waits to be shown): shown after this */
#define HANDOFF_TIMEOUT_MS 20000	/* shown at the latest after this, ready or not */
#define READY_WAIT_MS 30000	/* the login screen ends at the latest this long after a Waymaker session is shown */
#define READY_POLL_MS 1000	/* the worker listens to Waymaker, and looks whether the session ended */
#define SHOW_TIMEOUT_MS 10000	/* after a logout, the login screen shown at the latest after this */
#define HANDOFF_LINGER_MS 8000	/* the login screen ends this long after: its picture until the session draws (else Waymaker's word) */
#define MAX_TEXT 256
#define GREETER_PROGRAM "wdm-greeter"
#define GREETER_PLACEHOLDER "%g"
#define NESTED_SERVICE_FALLBACK "login"
/*
 * wdm --nested (make run) runs as you, not root: PAM checks no other
 * account's password, and no session starts as another user. Said so,
 * not as if the account were wrong: it signs in at the real screen.
 */
#define NESTED_ONLY_YOU "This test login screen runs without administrator rights: only your account signs in here. The system's other accounts sign in at the computer's login screen."	/* translated by the login screen */
#ifndef WDM_PAM_DIR
#define WDM_PAM_DIR "/etc/pam.d"	/* PAMDIR of the Makefile */
#endif

int wdm_debugging;
static int useSyslog;	/* --syslog: the rc scripts of the BSDs and OpenRC, which keep no journal */

void wdm_log(const char *fmt, ...)
{
	va_list ap;

	if (useSyslog) {
		va_start(ap, fmt);
		vsyslog(LOG_NOTICE, fmt, ap);
		va_end(ap);
		return;
	}
	fputs("wdm: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

void wdm_debug(const char *fmt, ...)
{
	va_list ap;

	if (!wdm_debugging)
		return;
	fputs("wdm (debug): ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

typedef struct {
	int used;
	int vt;
	int initial;	/* the first screen: it stays */
	/* the login screen */
	pid_t greeter;
	int listenFd, greeterFd;
	WDMReader greeterIn;
	char sockPath[sizeof(((struct sockaddr_un *)0)->sun_path)];
	int stopping;	/* asked to end (a session is about to start) */
	long stopAsked;
	int crashes;
	time_t firstCrash;
	/* the attempt, then the session */
	pid_t worker;
	int workerFd;
	WDMReader workerIn;
	char user[MAX_TEXT];
	int authenticated, sessionRunning, startRequested, autoStart;
	char session[MAX_TEXT], language[MAX_TEXT], layout[MAX_TEXT];
	/* the session on a terminal of its own, the login screen shown until it is ready */
	int sessionVt;	/* 0: on vt, the login screen ended first */
	int launched;	/* asked of the worker */
	int expectReady;	/* a Waymaker session: it says when it is on the screen */
	int handoff;	/* HANDOFF_* */
	long handoffAt, controlledAt;
	/* after a logout: the login screen's terminal shown once its compositor has it, never its console */
	int showLater;
	long showAsked, showControlledAt;
	int prepared;	/* made at the session's logout, before it ended: it stays when it does */
	int deferredBegin;	/* its first attempt, asked before the session ended */
	char deferredService[MAX_TEXT], deferredUser[MAX_TEXT];
} Display;

enum { HANDOFF_NONE, HANDOFF_WAITING, HANDOFF_SHOWN };

static struct {
	Display displays[MAX_DISPLAYS];
	int controlFd;
	int signalPipe[2];
	volatile sig_atomic_t quit, reload;
	int nested;
	char **nestedCommand;	/* --nested -- COMMAND... */
	int nestedStatus;
	pid_t nestedSession;
	char greeterPath[1024];
	uid_t greeterUid;
	gid_t greeterGid;
	int autologinDone;
} d = { .controlFd = -1, .signalPipe = { -1, -1 } };

static long nowMs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void onSignal(int sig)
{
	int saved = errno;
	char c = (char)sig;

	if (sig == SIGTERM || sig == SIGINT)
		d.quit = 1;
	else if (sig == SIGHUP)
		d.reload = 1;
	if (d.signalPipe[1] >= 0 && write(d.signalPipe[1], &c, 1) < 0) {
		/* full: a wake up is already there */
	}
	errno = saved;
}

static void setCloexec(int fd)
{
	if (fd >= 0)
		fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);
}

/* the uid of the process at the other end of a Unix socket, -1 when unknown */
static long peerUid(int fd)
{
#if defined(SO_PEERCRED) && defined(__linux__)
	struct ucred cred;
	socklen_t len = sizeof(cred);

	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0)
		return (long)cred.uid;
	return -1;
#else
	uid_t uid;
	gid_t gid;

	if (getpeereid(fd, &uid, &gid) == 0)
		return (long)uid;
	return -1;
#endif
}

/* text from the outside: printable, short, no path tricks */
static int safeToken(const char *s, size_t max)
{
	size_t n = 0;

	if (s == NULL)
		return 0;
	for (; *s; s++, n++)
		if (n >= max || !((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
				  *s == '_' || *s == '-' || *s == '.' || *s == '@' || *s == '+'))
			return 0;
	return 1;
}

static void copyText(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

/* --- the login screen ------------------------------------------------------------- */

static void greeterCommand(char *out, size_t size)
{
	const char *tmpl = wdm_string("GreeterCompositor");
	const char *mark = strstr(tmpl, GREETER_PLACEHOLDER);

	if (mark)
		snprintf(out, size, "%.*s%s%s", (int)(mark - tmpl), tmpl, d.greeterPath, mark + strlen(GREETER_PLACEHOLDER));
	else if (strcmp(tmpl, "waymaker") == 0)
		/* Waymaker as the login screen's compositor: the greeter its one program, nothing of a desktop */
		snprintf(out, size, "waymaker --greeter '%s'", d.greeterPath);
	else
		snprintf(out, size, "%s %s", tmpl, d.greeterPath);
}

static char *askNothing(void *data, int secret, const char *text)
{
	(void)data;
	(void)secret;
	(void)text;
	return NULL;
}

static void tellLog(void *data, int error, const char *text)
{
	(void)data;
	wdm_log("greeter session: %s%s", error ? "error: " : "", text);
}

static volatile sig_atomic_t greeterStop;

static void onGreeterStop(int sig)
{
	(void)sig;
	greeterStop = 1;
}

/* the child that holds the greeter's PAM session and runs its compositor; ends with it */
static void runGreeterSession(Display *dp)
{
	const char *user = wdm_string("GreeterUser");
	char tty[32], command[2048], vt[16], *extra[16];
	WDMAuth *auth;
	WDMLaunch l;
	const char *error = NULL;
	pid_t pid;
	int n = 0, status = 0;
	char *home = wstrprintf("XDG_CONFIG_HOME=%s/.config", wdm_state_dir());

	{
		/* no SA_RESTART: the wait below is interrupted, the session told to end */
		struct sigaction sa;

		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = onGreeterStop;
		sigemptyset(&sa.sa_mask);
		sigaction(SIGTERM, &sa, NULL);
		signal(SIGHUP, SIG_IGN);
		signal(SIGCHLD, SIG_DFL);
	}
	snprintf(tty, sizeof(tty), "tty%d", dp->vt);
	auth = wdm_auth_begin(WDM_SERVICE_GREETER, user, tty, askNothing, tellLog, NULL);
	if (auth == NULL || !wdm_auth_check(auth, &error)) {
		wdm_log("the greeter's user %s cannot log in: %s", user, error ? error : "PAM");
		_exit(1);
	}
	snprintf(vt, sizeof(vt), "%d", dp->vt);
	wdm_auth_setenv(auth, "XDG_SESSION_TYPE", "wayland");
	wdm_auth_setenv(auth, "XDG_SESSION_CLASS", "greeter");
	wdm_auth_setenv(auth, "XDG_SEAT", "seat0");
	wdm_auth_setenv(auth, "XDG_VTNR", vt);
	if (!wdm_auth_open(auth, &error)) {
		wdm_log("the greeter's session: %s", error ? error : "PAM");
		wdm_auth_end(auth);
		_exit(1);
	}
	extra[n++] = wstrprintf("%s=%s", WDM_SOCKET_ENV, dp->sockPath);
	extra[n++] = home;
	if (getenv(WDM_CONFIG_ENV))
		extra[n++] = wstrprintf("%s=%s", WDM_CONFIG_ENV, getenv(WDM_CONFIG_ENV));
	if (getenv(WDM_STATE_ENV))
		extra[n++] = wstrprintf("%s=%s", WDM_STATE_ENV, getenv(WDM_STATE_ENV));
	{
		/* the monitors placed as the one who logged in last has them (Waymaker reads it) */
		char *last = wdm_last_user();

		if (last && wdm_safe_name(last))
			extra[n++] = wstrprintf("WAYMAKER_DISPLAYS=%s/users/%s/%s", wdm_state_dir(), last, WDM_USER_DISPLAYS);
		/*
		 * The compositor's own background the one the login screen shows
		 * first (the settings', else the last one's desktop): the monitors
		 * come on with it, the login screen's window over the same picture
		 */
		if (*wdm_string("Background")) {
			extra[n++] = wstrprintf("WAYMAKER_BACKGROUND=%s", wdm_string("Background"));
		} else if (last && wdm_safe_name(last)) {
			char *path = wstrprintf("%s/users/%s/%s", wdm_state_dir(), last, WDM_USER_BACKGROUND);
			WMPropList *back = WMReadPropListFromFile(path);

			if (back) {
				char *desc = WMGetPropListDescription(back, False);

				extra[n++] = wstrprintf("WAYMAKER_BACKGROUND=%s", desc);
				wfree(desc);
				WMReleasePropList(back);
			}
			wfree(path);
		}
		wfree(last);
	}
	{
		/* the power button as in the Waymaker of the one who logged in last (else the system's) */
		char *action = wdm_last_power_button_action();

		if (action)
			extra[n++] = wstrprintf("%s=%s", WDM_POWER_BUTTON_ENV, action);
		wfree(action);
	}
	wdm_keyboard_env(extra, (int)(sizeof(extra) / sizeof(extra[0])), &n);
	greeterCommand(command, sizeof(command));
	memset(&l, 0, sizeof(l));
	l.user = user;
	l.type = WDM_WAYLAND;
	l.exec = command;
	l.sessionClass = "greeter";
	l.language = wdm_string("Language");
	l.vt = dp->vt;
	l.ttyfd = -1;
	l.readyFd = -1;
	l.extraEnv = extra;
	pid = fork();
	if (pid == 0) {
		l.ttyfd = wdm_vt_open(dp->vt);
		wdm_exec_session(&l, auth);
	}
	while (pid > 0) {
		pid_t r = waitpid(pid, &status, 0);

		if (r == pid)
			break;
		if (r < 0 && errno == EINTR && greeterStop) {
			kill(-pid, SIGTERM);	/* its session: the compositor and the greeter */
			greeterStop = 0;
		} else if (r < 0 && errno != EINTR) {
			break;
		}
	}
	wdm_auth_end(auth);
	_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}

static void closeFd(int *fd)
{
	if (*fd >= 0)
		close(*fd);
	*fd = -1;
}

static int listenSocket(const char *path, mode_t mode, uid_t owner, gid_t group)
{
	struct sockaddr_un addr;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;
	setCloexec(fd);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	copyText(addr.sun_path, sizeof(addr.sun_path), path);
	unlink(path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0) {
		close(fd);
		return -1;
	}
	if (chown(path, owner, group) != 0 || chmod(path, mode) != 0) {
		close(fd);
		unlink(path);
		return -1;
	}
	return fd;
}

static void startGreeter(Display *dp)
{
	pid_t pid;

	wdm_config_load();	/* WPrefs may have changed the settings meanwhile */
	closeFd(&dp->greeterFd);
	closeFd(&dp->listenFd);
	memset(&dp->greeterIn, 0, sizeof(dp->greeterIn));
	snprintf(dp->sockPath, sizeof(dp->sockPath), "%s/greeter-%d", d.nested ? getenv(WDM_STATE_ENV) : WDM_RUN_DIR,
		 dp->vt);
	dp->listenFd = listenSocket(dp->sockPath, SOCKET_MODE, d.greeterUid, d.greeterGid);
	if (dp->listenFd < 0) {
		wdm_log("no socket %s: %s", dp->sockPath, strerror(errno));
		return;
	}
	dp->stopping = 0;
	dp->deferredBegin = 0;
	/* seatd: the session's compositor lets go of the seat first, the login screen's terminal shown now */
	if (dp->showLater && !d.nested && dp->vt > 0 && !wdm_vt_shared()) {
		dp->showLater = 0;
		wdm_vt_activate(dp->vt);
	}
	/* each person's background, theme and keyboard as their desktop has them now (nested: yours) */
	wdm_share_all_with_greeter();
	pid = fork();
	if (pid == 0) {
		if (d.nested) {
			/* as you, in this desktop: the greeter alone, a window */
			char *argv[] = { d.greeterPath, "--nested", NULL };

			setenv(WDM_SOCKET_ENV, dp->sockPath, 1);
			setsid();
			execv(d.greeterPath, argv);
			_exit(127);
		}
		closeFd(&d.controlFd);
		runGreeterSession(dp);
	}
	if (pid < 0) {
		wdm_log("fork: %s", strerror(errno));
		return;
	}
	dp->greeter = pid;
	wdm_debug("greeter %ld on vt %d", (long)pid, dp->vt);
	if (!d.nested && dp->vt > 0) {
		if (dp->showLater) {
			dp->showAsked = nowMs();	/* showStep: once its compositor has the terminal */
			dp->showControlledAt = 0;
		} else {
			wdm_vt_activate(dp->vt);
		}
	}
}

/*
 * The login screen coming back after a logout: its terminal (the first
 * one, with the boot's text on its console) is shown only once its
 * compositor has taken it over, which then comes on with the background
 * already in it. Never ready: shown anyway, after a while.
 */
static void showStep(Display *dp, long now)
{
	if (!dp->showLater)
		return;
	if (dp->greeter <= 0 || wdm_vt_active() == dp->vt) {
		if (dp->greeter <= 0 && !d.quit)
			wdm_vt_switch(dp->vt);
		dp->showLater = 0;
		return;
	}
	if (dp->showControlledAt == 0 && wdm_vt_controlled(dp->vt))
		dp->showControlledAt = now;
	if ((dp->showControlledAt && now - dp->showControlledAt >= HANDOFF_SETTLE_MS) ||
	    now - dp->showAsked >= SHOW_TIMEOUT_MS) {
		wdm_vt_switch(dp->vt);
		dp->showLater = 0;
	}
}

static void stopGreeter(Display *dp)
{
	closeFd(&dp->greeterFd);
	closeFd(&dp->listenFd);
	if (dp->greeter > 0 && !dp->stopping) {
		dp->stopping = 1;
		dp->stopAsked = nowMs();
		kill(d.nested ? -dp->greeter : dp->greeter, SIGTERM);
	}
}

static void toGreeter(Display *dp, const char *const *fields, int n)
{
	if (dp->greeterFd >= 0 && wdm_sendv(dp->greeterFd, fields, n) != 0)
		closeFd(&dp->greeterFd);
}

/* --- the attempt and the session: the worker -------------------------------------- */

typedef struct {
	int fd;
	WDMReader in;
} Conversation;

/*
 * In the worker: a line from the daemon, waited for. Given up (Cancel,
 * another person, another way of signing in) or the daemon gone, the
 * worker ends here, in the middle of PAM's question: no answer at all is
 * not a wrong one, and pam_faillock must not count it (three of them and
 * the account is locked).
 */
static char *waitAnswer(Conversation *c)
{
	char *fields[WDM_MAX_FIELDS];
	int n;

	for (;;) {
		while ((n = wdm_next(&c->in, fields, WDM_MAX_FIELDS)) > 0) {
			if (strcmp(fields[0], WDM_MSG_ANSWER) == 0 && n >= 2)
				return wstrdup(fields[1]);
			if (strcmp(fields[0], WDM_MSG_CANCEL) == 0)
				_exit(0);
		}
		if (wdm_read(c->fd, &c->in) < 0)
			_exit(0);
	}
}

static char *workerAsk(void *data, int secret, const char *text)
{
	Conversation *c = data;

	if (wdm_send(c->fd, secret ? WDM_MSG_SECRET : WDM_MSG_PROMPT, text, NULL) != 0)
		return NULL;
	return waitAnswer(c);
}

static void workerTell(void *data, int error, const char *text)
{
	Conversation *c = data;

	wdm_send(c->fd, error ? WDM_MSG_ERROR : WDM_MSG_INFO, text, NULL);
}

static void nestedRun(const char *exec, char **command)
{
	pid_t pid = fork();

	if (pid == 0) {
		setsid();
		if (command && command[0])
			execvp(command[0], command);
		else
			execl("/bin/sh", "sh", "-c", exec, (char *)NULL);
		_exit(127);
	}
	if (pid > 0) {
		int status = 0;

		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
	}
	_exit(1);
}

/* the worker: PAM for one attempt, then the session it opens, until it ends */
static void runWorker(Display *dp, int fd, const char *service, const char *user)
{
	Conversation c;
	char tty[32], *fields[WDM_MAX_FIELDS];
	const char *error = NULL, *who;
	WDMAuth *auth;
	int n;

	memset(&c, 0, sizeof(c));
	c.fd = fd;
	signal(SIGTERM, SIG_DFL);
	signal(SIGHUP, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);
	snprintf(tty, sizeof(tty), "tty%d", dp->vt);
	/*
	 * A nested test runs as you: PAM cannot check nor change another
	 * one's password (its password chosen at the first login, too),
	 * refused before it is asked, not with an error of PAM's.
	 */
	if (d.nested && user && *user && getpwnam(user) && getpwnam(user)->pw_uid != getuid()) {
		wdm_send(fd, WDM_MSG_FAILED, NESTED_ONLY_YOU, NULL);
		_exit(1);
	}
	auth = wdm_auth_begin(service, user, d.nested ? NULL : tty, workerAsk, workerTell, &c);
	if (auth == NULL) {
		wdm_send(fd, WDM_MSG_FAILED, "Authentication is not available", NULL);
		_exit(1);
	}
	if (!wdm_auth_check(auth, &error)) {
		wdm_send(fd, WDM_MSG_FAILED, error ? error : "", NULL);
		wdm_auth_end(auth);
		_exit(1);
	}
	who = wdm_auth_user(auth);
	if (who == NULL || !wdm_safe_name(who)) {
		wdm_send(fd, WDM_MSG_FAILED, "Unknown user", NULL);
		wdm_auth_end(auth);
		_exit(1);
	}
	if (d.nested && getpwnam(who) && getpwnam(who)->pw_uid != getuid()) {
		wdm_send(fd, WDM_MSG_FAILED, NESTED_ONLY_YOU, NULL);
		wdm_auth_end(auth);
		_exit(1);
	}
	wdm_send(fd, WDM_MSG_OK, who, NULL);
	/* the session to run, or nothing */
	for (;;) {
		while ((n = wdm_next(&c.in, fields, WDM_MAX_FIELDS)) > 0) {
			if (strcmp(fields[0], WDM_MSG_CANCEL) == 0) {
				wdm_auth_end(auth);
				_exit(0);
			}
			if (strcmp(fields[0], WDM_MSG_LAUNCH) == 0 && n >= 7) {
				WDMLaunch l;
				pid_t pid;
				int status = 0, ready[2] = { -1, -1 }, reaped = 0;
				char vt[16];
				/* the terminal of the session: a new one while the login screen stays on its own */
				int sessionVt = n >= 8 && atoi(fields[7]) > 0 ? atoi(fields[7]) : dp->vt;

				memset(&l, 0, sizeof(l));
				l.user = who;
				l.type = strcmp(fields[1], "x11") == 0 ? WDM_X11 : WDM_WAYLAND;
				l.exec = fields[2];
				l.desktopNames = fields[3];
				l.sessionId = fields[4];
				l.language = fields[5];
				l.layout = fields[6];
				l.sessionClass = "user";
				l.vt = d.nested ? 0 : sessionVt;
				l.ttyfd = -1;
				l.readyFd = -1;
				if (d.nested) {
					wdm_send(fd, WDM_MSG_STARTED, NULL);
					wdm_auth_end(auth);
					nestedRun(l.exec, d.nestedCommand);
				}
				snprintf(vt, sizeof(vt), "%d", sessionVt);
				if (sessionVt != dp->vt) {
					snprintf(tty, sizeof(tty), "tty%d", sessionVt);
					wdm_auth_set_tty(auth, tty);	/* logind: the terminal and the VT number agree */
				}
				wdm_auth_setenv(auth, "XDG_SESSION_TYPE", l.type == WDM_X11 ? "x11" : "wayland");
				wdm_auth_setenv(auth, "XDG_SESSION_CLASS", "user");
				wdm_auth_setenv(auth, "XDG_SESSION_DESKTOP", l.sessionId);
				wdm_auth_setenv(auth, "XDG_SEAT", "seat0");
				wdm_auth_setenv(auth, "XDG_VTNR", vt);
				if (!wdm_auth_open(auth, &error)) {
					wdm_log("session of %s: %s", who, error ? error : "PAM");
					wdm_auth_end(auth);
					_exit(1);
				}
				/* Waymaker tells when its first frames are on the screen: the login screen ends then */
				if (n >= 9 && strcmp(fields[8], "1") == 0 && pipe(ready) == 0)
					l.readyFd = ready[1];
				/*
				 * The others are shown their terminal before they start, as
				 * they expect: a compositor started on a terminal not shown
				 * and shown it afterwards can take the switch for a resume
				 * it never paused for, and keep the input it got while
				 * hidden (dead) and a picture that no longer changes.
				 * Waymaker alone starts hidden and is shown once it has the
				 * terminal (handoffStep), the login screen's picture until.
				 */
				if ((l.readyFd < 0 || !wdm_vt_shared()) && sessionVt != dp->vt)
					wdm_vt_activate(sessionVt);	/* seatd: the login screen's compositor lets go of the seat first */
				pid = fork();
				if (pid == 0) {
					if (ready[0] >= 0)
						close(ready[0]);
					l.ttyfd = wdm_vt_open(sessionVt);
					wdm_exec_session(&l, auth);
				}
				if (ready[1] >= 0)
					close(ready[1]);
				if (pid < 0) {
					wdm_auth_end(auth);
					_exit(1);
				}
				wdm_utmp(who, sessionVt, pid, 1);
				wdm_send(fd, WDM_MSG_STARTED, NULL);
				/*
				 * Waymaker's words while it runs: "1" on the screen, "L" leaving
				 * (the login screen made ready first); passed on to the daemon.
				 * Its end (or the session's): nothing more to wait for.
				 */
				while (ready[0] >= 0) {
					struct pollfd p = { ready[0], POLLIN, 0 };
					char byte;
					int r = poll(&p, 1, READY_POLL_MS);

					if (r < 0 && errno != EINTR)
						break;
					if (r > 0) {
						if (read(ready[0], &byte, 1) != 1)
							break;
						if (byte == '1')
							wdm_send(fd, WDM_MSG_READY, NULL);
						else if (byte == 'L')
							wdm_send(fd, WDM_MSG_LOGOUT, NULL);
					}
					if (waitpid(pid, &status, WNOHANG) == pid) {
						reaped = 1;	/* ended: reaped here */
						break;
					}
				}
				if (ready[0] >= 0)
					close(ready[0]);
				close(fd);
				while (!reaped && waitpid(pid, &status, 0) < 0 && errno == EINTR)
					;
				wdm_utmp(who, sessionVt, pid, 0);
				/* the background and the theme as they are now: read by the daemon when the login screen comes back */
				wdm_auth_end(auth);
				_exit(0);
			}
		}
		if (wdm_read(fd, &c.in) < 0) {
			wdm_auth_end(auth);
			_exit(0);
		}
	}
}

static void cancelWorker(Display *dp)
{
	if (dp->worker > 0 && !dp->sessionRunning) {
		if (dp->workerFd >= 0)
			wdm_send(dp->workerFd, WDM_MSG_CANCEL, NULL);
		kill(dp->worker, SIGTERM);
	}
	closeFd(&dp->workerFd);
	dp->authenticated = dp->startRequested = dp->autoStart = dp->launched = dp->expectReady = 0;
	dp->user[0] = 0;
}

static void startWorker(Display *dp, const char *service, const char *user)
{
	int sv[2];
	pid_t pid;

	cancelWorker(dp);
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
		return;
	setCloexec(sv[0]);
	pid = fork();
	if (pid == 0) {
		close(sv[0]);
		closeFd(&d.controlFd);
		closeFd(&dp->listenFd);
		closeFd(&dp->greeterFd);
		runWorker(dp, sv[1], service, user);
	}
	close(sv[1]);
	if (pid < 0) {
		close(sv[0]);
		return;
	}
	dp->worker = pid;
	dp->workerFd = sv[0];
	memset(&dp->workerIn, 0, sizeof(dp->workerIn));
	copyText(dp->user, sizeof(dp->user), user);
	wdm_debug("worker %ld: %s for %s", (long)pid, service, user && *user ? user : "(asked)");
}

/* the command runs Waymaker: "waymaker", "/usr/bin/waymaker --flag" */
static int isWaymaker(const char *exec)
{
	const char *start, *end, *base;

	if (exec == NULL)
		return 0;
	for (start = exec; *start == ' ' || *start == '\t'; start++)
		;
	for (end = start; *end && *end != ' ' && *end != '\t'; end++)
		;
	for (base = end; base > start && base[-1] != '/'; base--)
		;
	return end - base == 8 && strncmp(base, "waymaker", 8) == 0;
}

/* the session's own command, from the .desktop file */
static int launch(Display *dp)
{
	WMArray *sessions = wdm_sessions(wdm_bool("WaylandEnable"), wdm_bool("XorgEnable"));
	const WDMSession *s = wdm_find_session(sessions, dp->session);
	const char *fields[9];
	char vt[16];
	int ok;

	if (s == NULL)
		s = wdm_find_session(sessions, wdm_string("DefaultSession"));
	if (s == NULL && WMGetArrayItemCount(sessions) > 0)
		s = WMGetFromArray(sessions, 0);
	if (s == NULL && !(d.nested && d.nestedCommand)) {
		wdm_log("no session to start for %s", dp->user);
		wdm_free_sessions(sessions);
		return 0;
	}
	fields[0] = WDM_MSG_LAUNCH;
	fields[1] = s && s->x11 ? "x11" : "wayland";
	fields[2] = s ? s->exec : "";
	fields[3] = s ? s->desktopNames : "";
	fields[4] = s ? s->id : "";
	fields[5] = dp->language;
	fields[6] = dp->layout;
	snprintf(vt, sizeof(vt), "%d", dp->sessionVt > 0 ? dp->sessionVt : dp->vt);
	fields[7] = vt;
	/* Waymaker (its command "waymaker ..."): told where to say it is on the screen; the others as they are */
	dp->expectReady = s && isWaymaker(s->exec);
	fields[8] = dp->expectReady ? "1" : "0";
	ok = dp->workerFd >= 0 && wdm_sendv(dp->workerFd, fields, 9) == 0;
	if (ok) {
		dp->launched = 1;
		wdm_log("%s logged in (%s) on vt %s", dp->user, s ? s->id : "command", vt);
	}
	wdm_free_sessions(sessions);
	return ok;
}

/* the session another display already runs for this person, -1 */
static int existingSession(const Display *self, const char *user)
{
	int i;

	for (i = 0; i < MAX_DISPLAYS; i++) {
		const Display *o = &d.displays[i];

		if (o != self && o->used && o->sessionRunning && strcmp(o->user, user) == 0)
			return i;
	}
	return -1;
}

static void requestStart(Display *dp)
{
	int other = d.nested ? -1 : existingSession(dp, dp->user);

	if (other >= 0) {
		/* already logged in elsewhere: that session is shown */
		cancelWorker(dp);
		wdm_vt_activate(d.displays[other].sessionVt > 0 ? d.displays[other].sessionVt : d.displays[other].vt);
		if (!dp->initial) {
			stopGreeter(dp);
			dp->used = 0;
		} else {
			const char *f[] = { WDM_MSG_FAILED, "" };

			toGreeter(dp, f, 2);
		}
		return;
	}
	wdm_set_user_state(dp->user, dp->session, dp->language, dp->layout);
	wdm_set_last_user(dp->user);
	wdm_share_with_greeter(dp->user);
	dp->startRequested = 1;
	dp->sessionVt = 0;
	if (dp->greeter > 0 && !d.nested && dp->vt > 0) {
		/* a terminal of its own: the login screen shown until the session is */
		int vt = wdm_vt_free();

		if (vt > 0 && vt != dp->vt) {
			dp->sessionVt = vt;
			if (launch(dp)) {
				dp->handoff = HANDOFF_WAITING;
				dp->handoffAt = nowMs();
				dp->controlledAt = 0;
			} else {
				dp->sessionVt = 0;
				cancelWorker(dp);
				stopGreeter(dp);	/* a new one, as it was */
			}
			return;
		}
	}
	if (dp->greeter > 0)
		stopGreeter(dp);	/* the session starts once it is all gone */
	else if (!launch(dp))
		cancelWorker(dp);
}

/*
 * The session coming on its terminal: once its compositor has taken it
 * over (and had a moment to show it itself), it is shown; the login screen
 * ends a little after, its picture on the screen until the session draws.
 * Never ready: shown anyway, after a while.
 */
static void handoffStep(Display *dp, long now)
{
	if (dp->handoff == HANDOFF_NONE)
		return;
	if (dp->greeter <= 0) {
		dp->handoff = HANDOFF_NONE;
		return;
	}
	if (dp->handoff == HANDOFF_WAITING) {
		if (wdm_vt_active() == dp->sessionVt) {
			dp->handoff = HANDOFF_SHOWN;
			dp->handoffAt = now;
			return;
		}
		if (dp->controlledAt == 0 && wdm_vt_controlled(dp->sessionVt))
			dp->controlledAt = now;
		if ((dp->controlledAt && now - dp->controlledAt >= HANDOFF_SETTLE_MS) ||
		    now - dp->handoffAt >= HANDOFF_TIMEOUT_MS) {
			wdm_vt_switch(dp->sessionVt);
			dp->handoff = HANDOFF_SHOWN;
			dp->handoffAt = now;
		}
		return;
	}
	if (now - dp->handoffAt >= (dp->expectReady ? READY_WAIT_MS : HANDOFF_LINGER_MS)) {
		dp->handoff = HANDOFF_NONE;
		stopGreeter(dp);
	}
}

/* --- what the greeter says ------------------------------------------------------- */

static const char *serviceFor(const char *method)
{
	if (strcmp(method, "password") == 0 && wdm_bool("EnablePasswordAuthentication"))
		return WDM_SERVICE_PASSWORD;
	if (strcmp(method, "fingerprint") == 0 && wdm_bool("EnableFingerprintAuthentication"))
		return WDM_SERVICE_FINGERPRINT;
	if (strcmp(method, "smartcard") == 0 && wdm_bool("EnableSmartcardAuthentication"))
		return WDM_SERVICE_SMARTCARD;
	return NULL;
}

/* the PAM service of a nested test: ours when installed, else the system's login */
static const char *nestedService(void)
{
	char *path = wstrprintf("%s/%s", WDM_PAM_DIR, WDM_SERVICE_PASSWORD);
	int ours = access(path, R_OK) == 0;

	wfree(path);
	return ours ? WDM_SERVICE_PASSWORD : NESTED_SERVICE_FALLBACK;
}

/* the system's programs: the daemon's PATH may be the one a service manager gives, without /sbin */
#define POWER_PATH "/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/sbin:/usr/local/bin"

/* a session running on another display than dp: not to be ended from a login screen */
static int otherSessionRunning(const Display *dp)
{
	int i;

	for (i = 0; i < MAX_DISPLAYS; i++) {
		const Display *o = &d.displays[i];

		if (o != dp && o->used && o->sessionRunning)
			return 1;
	}
	return 0;
}

/*
 * A power action asked at the login screen, done as root: the greeter's
 * user may not. Never nested (the computer is not the login screen's
 * there); powering off and restarting not when the settings say so, nor
 * while someone else's session runs on another display.
 */
static void powerAsked(const Display *dp, const char *name)
{
	static const char *const names[] = WDM_POWER_NAMES;
	const char *command;
	size_t a;
	pid_t pid;

	for (a = 0; a < sizeof(names) / sizeof(names[0]) && strcmp(names[a], name) != 0; a++)
		;
	if (a == sizeof(names) / sizeof(names[0]) || d.nested)
		return;
	if ((a == WMPowerOff || a == WMPowerReboot) && (wdm_bool("DisableRestartButtons") || otherSessionRunning(dp))) {
		wdm_log("%s refused: %s", name,
			wdm_bool("DisableRestartButtons") ? "DisableRestartButtons" : "another session runs");
		return;
	}
	if ((command = WMPowerActionCommand((WMPowerAction)a)) == NULL) {
		wdm_log("%s: not available on this system", name);
		return;
	}
	wdm_log("%s asked at the login screen: %s", name, command);
	pid = fork();
	if (pid < 0) {
		wdm_log("%s: fork: %s", name, strerror(errno));
	} else if (pid == 0) {
		signal(SIGCHLD, SIG_DFL);
		setenv("PATH", POWER_PATH, 1);
		execl("/bin/sh", "sh", "-c", command, (char *)NULL);
		_exit(127);
	}
}

static void greeterLine(Display *dp, char **f, int n)
{
	if (strcmp(f[0], WDM_MSG_BEGIN) == 0 && n >= 3) {
		const char *service = serviceFor(f[1]);

		if (dp->sessionRunning && service != NULL && (!*f[2] || wdm_safe_name(f[2]))) {
			/* the login screen made at a logout, the session not ended yet: asked once it has */
			copyText(dp->deferredService, sizeof(dp->deferredService), d.nested ? nestedService() : service);
			copyText(dp->deferredUser, sizeof(dp->deferredUser), f[2]);
			dp->deferredBegin = 1;
			return;
		}
		if (service == NULL || (*f[2] && !wdm_safe_name(f[2]))) {
			const char *msg[] = { WDM_MSG_FAILED, "" };

			toGreeter(dp, msg, 2);
			return;
		}
		startWorker(dp, d.nested ? nestedService() : service, f[2]);
	} else if ((strcmp(f[0], WDM_MSG_ANSWER) == 0 && n >= 2) || strcmp(f[0], WDM_MSG_CANCEL) == 0) {
		if (strcmp(f[0], WDM_MSG_CANCEL) == 0)
			dp->deferredBegin = 0;
		if (dp->sessionRunning) {
			/* the login screen made at a logout: the session's worker is not its to cancel */
			if (n >= 2)
				wdm_wipe(f[1]);
			return;
		}
		if (dp->workerFd >= 0 && !dp->authenticated) {
			if (strcmp(f[0], WDM_MSG_CANCEL) == 0)
				cancelWorker(dp);
			else if (wdm_send(dp->workerFd, WDM_MSG_ANSWER, f[1], NULL) != 0)
				cancelWorker(dp);
		} else if (strcmp(f[0], WDM_MSG_CANCEL) == 0) {
			cancelWorker(dp);
		}
		if (n >= 2)
			wdm_wipe(f[1]);
	} else if (strcmp(f[0], WDM_MSG_START) == 0 && n >= 4) {
		if (!dp->authenticated || dp->startRequested || !safeToken(f[1], MAX_TEXT) || !safeToken(f[2], MAX_TEXT) ||
		    !safeToken(f[3], MAX_TEXT))
			return;
		copyText(dp->session, sizeof(dp->session), f[1]);
		copyText(dp->language, sizeof(dp->language), f[2]);
		copyText(dp->layout, sizeof(dp->layout), f[3]);
		requestStart(dp);
	} else if (strcmp(f[0], WDM_MSG_TIMED) == 0 && n >= 5) {
		/* only the person the settings name, only when they say so */
		if (d.nested || !wdm_bool("TimedLoginEnable") || strcmp(f[1], wdm_string("TimedLogin")) != 0 ||
		    !wdm_safe_name(f[1]) || !safeToken(f[2], MAX_TEXT) || !safeToken(f[3], MAX_TEXT) ||
		    !safeToken(f[4], MAX_TEXT))
			return;
		startWorker(dp, WDM_SERVICE_AUTOLOGIN, f[1]);
		copyText(dp->session, sizeof(dp->session), f[2]);
		copyText(dp->language, sizeof(dp->language), f[3]);
		copyText(dp->layout, sizeof(dp->layout), f[4]);
		dp->autoStart = 1;
	} else if (strcmp(f[0], WDM_MSG_POWER) == 0 && n >= 2) {
		powerAsked(dp, f[1]);
	}
}

static void workerLine(Display *dp, char **f, int n)
{
	if (strcmp(f[0], WDM_MSG_OK) == 0 && n >= 2) {
		dp->authenticated = 1;
		copyText(dp->user, sizeof(dp->user), f[1]);
		if (dp->autoStart) {
			requestStart(dp);
			return;
		}
	} else if (strcmp(f[0], WDM_MSG_STARTED) == 0) {
		dp->sessionRunning = 1;
		if (!dp->expectReady)
			closeFd(&dp->workerFd);	/* (Waymaker's word still to come: the worker closes it) */
		return;
	} else if (strcmp(f[0], WDM_MSG_READY) == 0) {
		/* Waymaker on the screen, its background in it: the login screen's picture is no longer needed */
		if (dp->handoff != HANDOFF_NONE && dp->greeter > 0) {
			dp->handoff = HANDOFF_NONE;
			stopGreeter(dp);
		}
		return;	/* (the worker keeps listening: the logout comes the same way) */
	} else if (strcmp(f[0], WDM_MSG_LOGOUT) == 0) {
		/*
		 * Waymaker leaving: the login screen made now, on its own terminal,
		 * and shown once it is ready (showStep); Waymaker ends when its
		 * terminal is no longer shown. Its desktop, then the login screen.
		 */
		if (dp->sessionRunning && dp->greeter <= 0 && dp->initial && !d.nested && dp->sessionVt > 0 &&
		    dp->sessionVt != dp->vt) {
			dp->prepared = 1;
			dp->showLater = 1;
			startGreeter(dp);
		}
		return;
	}
	/* PROMPT, SECRET, INFO, ERROR, FAILED, OK: on to the greeter */
	toGreeter(dp, (const char *const *)f, n);
}

/* --- the displays ----------------------------------------------------------------- */

static Display *newDisplay(int vt, int initial)
{
	int i;

	for (i = 0; i < MAX_DISPLAYS; i++)
		if (!d.displays[i].used) {
			Display *dp = &d.displays[i];

			memset(dp, 0, sizeof(*dp));
			dp->used = 1;
			dp->vt = vt;
			dp->initial = initial;
			dp->listenFd = dp->greeterFd = dp->workerFd = -1;
			return dp;
		}
	return NULL;
}

static void autologin(Display *dp)
{
	const char *user = wdm_string("AutomaticLogin");
	char *session;

	d.autologinDone = 1;
	if (!wdm_safe_name(user) || getpwnam(user) == NULL) {
		wdm_log("automatic login: no user \"%s\"", user);
		startGreeter(dp);
		return;
	}
	startWorker(dp, WDM_SERVICE_AUTOLOGIN, user);
	session = wdm_user_state(user, "Session");
	copyText(dp->session, sizeof(dp->session), session ? session : wdm_string("DefaultSession"));
	wfree(session);
	session = wdm_user_state(user, "Language");
	copyText(dp->language, sizeof(dp->language), session ? session : "");
	wfree(session);
	session = wdm_user_state(user, "Layout");
	copyText(dp->layout, sizeof(dp->layout), session ? session : "");
	wfree(session);
	dp->autoStart = 1;
}

static void workerExited(Display *dp, int status)
{
	int wasRunning = dp->sessionRunning, wasAuthenticated = dp->authenticated, wasLaunched = dp->launched;
	int wasPrepared = dp->prepared, wasVt = dp->sessionVt > 0 ? dp->sessionVt : dp->vt;

	dp->worker = 0;
	closeFd(&dp->workerFd);
	dp->sessionRunning = dp->authenticated = dp->startRequested = dp->launched = dp->expectReady = 0;
	dp->handoff = HANDOFF_NONE;
	dp->sessionVt = 0;
	dp->prepared = 0;
	if (d.nested && wasRunning) {
		d.nestedStatus = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
		d.quit = 1;
		return;
	}
	if (wasRunning || wasLaunched || (wasAuthenticated && dp->greeter == 0) || (dp->autoStart && dp->greeter == 0)) {
		/* logged out (or the session could not start): the login screen again */
		dp->autoStart = 0;
		if (wasRunning)
			wdm_log("%s logged out from vt %d", dp->user, wasVt);
		dp->user[0] = 0;
		/* from the session's terminal straight to the login screen, not through the first one's console */
		if (!(wasPrepared && dp->greeter > 0))
			dp->showLater = wasRunning && !d.nested;
		if (dp->initial || d.nested) {
			if (wasPrepared && dp->greeter > 0) {
				/* made at the logout: there already, shown or about to be; what it asked meanwhile now */
				if (dp->deferredBegin) {
					dp->deferredBegin = 0;
					startWorker(dp, dp->deferredService, dp->deferredUser);
				}
			}
			else if (dp->greeter > 0)
				stopGreeter(dp);	/* still showing (the session ended before it came): a new one after it */
			else
				startGreeter(dp);
		} else {
			if (dp->greeter > 0)
				stopGreeter(dp);
			dp->used = 0;
			for (status = 0; status < MAX_DISPLAYS; status++)
				if (d.displays[status].used && d.displays[status].initial)
					wdm_vt_activate(d.displays[status].vt);
		}
	}
	dp->autoStart = 0;
}

static void greeterExited(Display *dp, int status)
{
	time_t now = time(NULL);

	dp->greeter = 0;
	closeFd(&dp->greeterFd);
	closeFd(&dp->listenFd);
	if (dp->sockPath[0])
		unlink(dp->sockPath);
	if (dp->launched)
		return;	/* the session runs on its own terminal: the login screen is done */
	if (dp->startRequested) {
		if (!launch(dp)) {
			cancelWorker(dp);
			startGreeter(dp);
		}
		return;
	}
	if (d.quit || !dp->used)
		return;
	if (d.nested) {
		d.nestedStatus = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
		d.quit = 1;
		return;
	}
	if (dp->stopping) {
		startGreeter(dp);	/* asked to end (a session that ended before it was shown): a new one */
		return;
	}
	/* it ended by itself: again, unless it keeps failing */
	if (now - dp->firstCrash > CRASH_WINDOW) {
		dp->firstCrash = now;
		dp->crashes = 0;
	}
	if (++dp->crashes >= MAX_CRASHES) {
		wdm_log("the login screen on vt %d keeps failing; not started again", dp->vt);
		return;
	}
	startGreeter(dp);
}

static void reapChildren(void)
{
	pid_t pid;
	int status, i;

	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		if (d.nestedSession == pid)
			continue;
		for (i = 0; i < MAX_DISPLAYS; i++) {
			Display *dp = &d.displays[i];

			if (!dp->used)
				continue;
			if (dp->greeter == pid)
				greeterExited(dp, status);
			else if (dp->worker == pid)
				workerExited(dp, status);
		}
	}
}

static void switchUser(void)
{
	int vt, i, n = 0;
	Display *dp;

	if (!wdm_bool("EnableUserSwitching"))
		return;
	for (i = 0; i < MAX_DISPLAYS; i++)
		n += d.displays[i].used;
	if (n >= MAX_DISPLAYS || (vt = wdm_vt_free()) <= 0)
		return;
	if ((dp = newDisplay(vt, 0)) != NULL)
		startGreeter(dp);
}

static void controlRequest(void)
{
	int fd = accept(d.controlFd, NULL, NULL);
	WDMReader in;
	char *f[WDM_MAX_FIELDS];
	struct pollfd p;

	if (fd < 0)
		return;
	setCloexec(fd);
	memset(&in, 0, sizeof(in));
	p.fd = fd;
	p.events = POLLIN;
	/* one short line, read at once or not at all: the daemon never waits on a stranger */
	if (poll(&p, 1, POLL_MS) == 1 && wdm_read(fd, &in) == 0 && wdm_next(&in, f, WDM_MAX_FIELDS) > 0 &&
	    strcmp(f[0], WDM_MSG_SWITCH) == 0)
		switchUser();
	close(fd);
}

/* --- the greeter's user and the places --------------------------------------------- */

static int prepare(void)
{
	struct passwd *pw;
	char *home;

	if (d.nested) {
		d.greeterUid = getuid();
		d.greeterGid = getgid();
		return 1;
	}
	pw = getpwnam(wdm_string("GreeterUser"));
	if (pw == NULL) {
		wdm_log("no user %s for the login screen (see data/wdm.sysusers)", wdm_string("GreeterUser"));
		return 0;
	}
	d.greeterUid = pw->pw_uid;
	d.greeterGid = pw->pw_gid;
	mkdir(WDM_RUN_DIR, RUN_DIR_MODE);
	if (chown(WDM_RUN_DIR, 0, 0) != 0 || chmod(WDM_RUN_DIR, RUN_DIR_MODE) != 0) {
		wdm_log("%s: %s", WDM_RUN_DIR, strerror(errno));
		return 0;
	}
	/*
	 * Every place made here, on any system (no tmpfiles needed): the state
	 * and what people share, root's and readable by the greeter; the
	 * greeter's own place (its accessibility, its caches), its.
	 */
	wmkdirhier(wdm_state_dir());
	if (chown(wdm_state_dir(), 0, 0) != 0 || chmod(wdm_state_dir(), STATE_MODE) != 0)
		wdm_log("%s: %s", wdm_state_dir(), strerror(errno));
	home = wstrprintf("%s/users", wdm_state_dir());
	mkdir(home, STATE_MODE);
	wfree(home);
	home = wstrprintf("%s/faces", wdm_state_dir());
	mkdir(home, STATE_MODE);
	wfree(home);
	home = wstrprintf("%s/.config", wdm_state_dir());
	mkdir(home, GREETER_HOME_MODE);
	if (chown(home, pw->pw_uid, pw->pw_gid) != 0)
		wdm_log("%s: %s", home, strerror(errno));
	wfree(home);
	home = wstrprintf("%s/.cache", wdm_state_dir());
	mkdir(home, GREETER_HOME_MODE);
	if (chown(home, pw->pw_uid, pw->pw_gid) != 0)
		wdm_log("%s: %s", home, strerror(errno));
	wfree(home);
	return 1;
}

static void findGreeter(const char *argv0)
{
	const char *env = getenv("WDM_GREETER");
	const char *slash = strrchr(argv0, '/');

	if (env && *env && (d.nested || getuid() != 0)) {
		copyText(d.greeterPath, sizeof(d.greeterPath), env);
		return;
	}
	/* nested: the one beside this wdm (the build tree) */
	if (d.nested && slash) {
		snprintf(d.greeterPath, sizeof(d.greeterPath), "%.*s/%s", (int)(slash - argv0), argv0, GREETER_PROGRAM);
		if (access(d.greeterPath, X_OK) == 0)
			return;
	}
	snprintf(d.greeterPath, sizeof(d.greeterPath), "%s/%s", WDM_LIBEXEC_DIR, GREETER_PROGRAM);
}

/* wdm --switch: the daemon is asked for another login screen */
static int askSwitch(void)
{
	struct sockaddr_un addr;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0), ok;

	if (fd < 0)
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", WDM_RUN_DIR, WDM_CONTROL_SOCKET);
	ok = connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && wdm_send(fd, WDM_MSG_SWITCH, NULL) == 0;
	close(fd);
	if (!ok) {
		fprintf(stderr, "wdm: no login manager running\n");
		return 1;
	}
	return 0;
}

static void usage(FILE *f)
{
	fprintf(f, "usage: wdm               the login manager (as root)\n"
		   "       wdm --switch      another login screen (switch user)\n"
		   "       wdm --nested [--size WxH] [-- COMMAND...]\n"
		   "                         a test in this desktop: log in as you, then COMMAND\n"
		   "       wdm --debug       more messages\n"
		   "       wdm --syslog      the messages to syslog (rc scripts)\n");
}

/* --- the loop ------------------------------------------------------------------------- */

static void loop(void)
{
	struct pollfd fds[MAX_POLL];
	Display *owner[MAX_POLL];
	int kind[MAX_POLL];	/* 0 signal, 1 control, 2 listen, 3 greeter, 4 worker */

	while (!d.quit) {
		int n = 0, i, r, timeout = POLL_MS;
		long now = nowMs();

		fds[n].fd = d.signalPipe[0];
		fds[n].events = POLLIN;
		kind[n] = 0;
		owner[n++] = NULL;
		if (d.controlFd >= 0) {
			fds[n].fd = d.controlFd;
			fds[n].events = POLLIN;
			kind[n] = 1;
			owner[n++] = NULL;
		}
		for (i = 0; i < MAX_DISPLAYS; i++) {
			Display *dp = &d.displays[i];

			if (!dp->used)
				continue;
			handoffStep(dp, now);
			showStep(dp, now);
			if (dp->handoff != HANDOFF_NONE || dp->showLater)
				timeout = HANDOFF_POLL_MS;
			/* a greeter that does not end when asked is killed */
			if (dp->stopping && dp->greeter > 0 && now - dp->stopAsked > STOP_GRACE_MS)
				kill(d.nested ? -dp->greeter : dp->greeter, SIGKILL);
			if (dp->listenFd >= 0 && dp->greeterFd < 0) {
				fds[n].fd = dp->listenFd;
				fds[n].events = POLLIN;
				kind[n] = 2;
				owner[n++] = dp;
			}
			if (dp->greeterFd >= 0) {
				fds[n].fd = dp->greeterFd;
				fds[n].events = POLLIN;
				kind[n] = 3;
				owner[n++] = dp;
			}
			if (dp->workerFd >= 0) {
				fds[n].fd = dp->workerFd;
				fds[n].events = POLLIN;
				kind[n] = 4;
				owner[n++] = dp;
			}
		}
		r = poll(fds, (nfds_t)n, timeout);
		if (r < 0 && errno != EINTR)
			break;
		reapChildren();
		if (d.reload) {
			d.reload = 0;
			wdm_config_load();
			wdm_debugging = wdm_debugging || wdm_bool("Debug");
		}
		for (i = 0; r > 0 && i < n; i++) {
			Display *dp = owner[i];
			char *f[WDM_MAX_FIELDS];
			int m;

			if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			switch (kind[i]) {
			case 0: {
				char buf[64];

				if (read(d.signalPipe[0], buf, sizeof(buf)) < 0) {
					/* nothing: the wake up was all */
				}
				break;
			}
			case 1:
				controlRequest();
				break;
			case 2: {
				int fd = accept(dp->listenFd, NULL, NULL);

				if (fd < 0)
					break;
				setCloexec(fd);
				/* only the greeter's user, only one */
				if (peerUid(fd) != (long)d.greeterUid || dp->greeterFd >= 0) {
					wdm_log("refused a connection from uid %ld", peerUid(fd));
					close(fd);
					break;
				}
				dp->greeterFd = fd;
				memset(&dp->greeterIn, 0, sizeof(dp->greeterIn));
				closeFd(&dp->listenFd);	/* no one else after it */
				break;
			}
			case 3:
				if (dp->greeterFd != fds[i].fd)
					break;
				if (wdm_read(dp->greeterFd, &dp->greeterIn) < 0) {
					closeFd(&dp->greeterFd);
					break;
				}
				while (dp->greeterFd >= 0 && (m = wdm_next(&dp->greeterIn, f, WDM_MAX_FIELDS)) > 0)
					greeterLine(dp, f, m);
				break;
			case 4:
				if (dp->workerFd != fds[i].fd)
					break;
				if (wdm_read(dp->workerFd, &dp->workerIn) < 0) {
					closeFd(&dp->workerFd);
					break;
				}
				while (dp->workerFd >= 0 && (m = wdm_next(&dp->workerIn, f, WDM_MAX_FIELDS)) > 0)
					workerLine(dp, f, m);
				break;
			}
		}
	}
}

static void shutdownAll(void)
{
	int i;

	for (i = 0; i < MAX_DISPLAYS; i++) {
		Display *dp = &d.displays[i];

		if (!dp->used)
			continue;
		if (dp->greeter > 0)
			kill(d.nested ? -dp->greeter : dp->greeter, SIGTERM);
		if (dp->worker > 0)
			kill(dp->worker, SIGTERM);
		if (dp->sockPath[0])
			unlink(dp->sockPath);
	}
	if (d.controlFd >= 0) {
		char path[sizeof(((struct sockaddr_un *)0)->sun_path)];

		snprintf(path, sizeof(path), "%s/%s", WDM_RUN_DIR, WDM_CONTROL_SOCKET);
		unlink(path);
	}
	while (wait(NULL) > 0 || errno == EINTR)
		;
}

int main(int argc, char **argv)
{
	struct sigaction sa;
	Display *first;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--switch") == 0)
			return askSwitch();
		if (strcmp(argv[i], "--nested") == 0) {
			d.nested = 1;
		} else if (strcmp(argv[i], "--syslog") == 0) {
			useSyslog = 1;
			openlog("wdm", LOG_PID, LOG_AUTH);
		} else if (strcmp(argv[i], "--debug") == 0) {
			wdm_debugging = 1;
		} else if (strcmp(argv[i], "--") == 0) {
			d.nestedCommand = argv + i + 1;
			break;
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(stdout);
			return 0;
		} else {
			usage(stderr);
			return 2;
		}
	}
	if (!d.nested && getuid() != 0) {
		fprintf(stderr, "wdm: the login manager runs as root (wdm --nested to try it)\n");
		return 1;
	}
	if (d.nested && getenv(WDM_STATE_ENV) == NULL) {
		/* a state of the test's own, never the system's */
		const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
		char *dir = cache && *cache ? wstrprintf("%s/wdm-nested", cache) : wstrprintf("%s/.cache/wdm-nested", home ? home : "/tmp");

		wmkdirhier(dir);
		chmod(dir, S_IRWXU);
		setenv(WDM_STATE_ENV, dir, 1);
		wfree(dir);
	}
	wdm_config_load();
	wdm_debugging = wdm_debugging || wdm_bool("Debug");
	findGreeter(argv[0]);
	if (!prepare())
		return 1;
	if (pipe(d.signalPipe) != 0)
		return 1;
	setCloexec(d.signalPipe[0]);
	setCloexec(d.signalPipe[1]);
	fcntl(d.signalPipe[1], F_SETFL, fcntl(d.signalPipe[1], F_GETFL) | O_NONBLOCK);
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = onSignal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	umask(022);

	if (!d.nested) {
		char path[sizeof(((struct sockaddr_un *)0)->sun_path)];

		snprintf(path, sizeof(path), "%s/%s", WDM_RUN_DIR, WDM_CONTROL_SOCKET);
		d.controlFd = listenSocket(path, CONTROL_MODE, 0, 0);
	}
	first = newDisplay(d.nested ? 0 : wdm_int("FirstVT"), 1);
	if (first == NULL)
		return 1;
	if (!d.nested && wdm_bool("AutomaticLoginEnable") && !d.autologinDone) {
		wdm_vt_activate(first->vt);
		autologin(first);
	} else {
		startGreeter(first);
	}
	loop();
	shutdownAll();
	return d.nested ? d.nestedStatus : 0;
}
