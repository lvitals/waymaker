/*
 * worker.c -- the session of a person (or of the greeter) made
 *
 * In the child that becomes the session, as root until the end:
 *
 *   - a session of its own (setsid), the virtual terminal its controlling
 *     terminal; core dumps off (the memory of a login holds secrets);
 *   - an environment made anew, nothing of the daemon's: HOME, USER,
 *     LOGNAME, SHELL, PATH (the login class's on the BSDs, else
 *     DefaultPath), what PAM gives (XDG_RUNTIME_DIR of pam_systemd...),
 *     XDG_SESSION_TYPE, XDG_SESSION_CLASS,
 *     XDG_SESSION_DESKTOP, XDG_CURRENT_DESKTOP, DESKTOP_SESSION, XDG_SEAT,
 *     XDG_VTNR, LANG, XKB_DEFAULT_LAYOUT;
 *   - the person's groups, group and user, checked: no way back to root;
 *   - stdout and stderr to ~/.cache/wdm-session.log (as X's
 *     .xsession-errors), the last session's kept as wdm-session.log.old:
 *     a session that failed and was logged in again still tells why;
 *   - the command through the person's login shell (their profile read),
 *     inside dbus-run-session when there is no session bus already
 *     (systemd's user bus is one); an X session through xinit, with an
 *     authority file of its own (MIT-MAGIC-COOKIE-1) and no TCP.
 *
 * The desktop's background and theme are copied for the login screen by a
 * child that runs as the person: root never opens a file of the person's
 * choosing.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* the system's own interfaces: glibc's on Linux (initgroups), all of a BSD's by default (setusercontext) */
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "wdm.h"

#include <WINGs/WAccounts.h>
#include <WINGs/WCmdRun.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#if defined(__OpenBSD__)
#include <util.h>	/* login(3), logout(3): OpenBSD keeps utmp, not utmpx */
#include <utmp.h>
#else
#include <utmpx.h>
#endif
#if defined(__FreeBSD__) || defined(__DragonFly__) || defined(__NetBSD__) || defined(__OpenBSD__)
#include <login_cap.h>	/* setusercontext: the login class of login.conf */
#define HAVE_LOGIN_CAP 1
#endif

#define MAX_ENV 128
#define SESSION_LOG ".cache/wdm-session.log"
#define LOG_MODE 0600
#define CACHE_MODE 0700
#define SHARED_MODE 0644	/* the greeter reads what is shared */
#define MAX_BACKGROUND_BYTES (64L * 1024 * 1024)
#define BACKGROUND_IMAGE "background-image"
#define USER_DEFAULTS ".config/waymaker/Waymaker"
#define BACKGROUND_KEY "WorkspaceBack"
#define COOKIE_BYTES 16
#define COOKIE_NAME "MIT-MAGIC-COOKIE-1"
#define XAUTH_FAMILY_LOCAL 256
#define MAX_X_DISPLAY 64
#define X_LOCK "/tmp/.X%d-lock"
#define XAUTHORITY_FILE "wdm-Xauthority"
#define DEFAULT_SHELL "/bin/sh"

typedef struct {
	char *vars[MAX_ENV];
	int n;
} Env;

static void envSet(Env *env, const char *name, const char *value)
{
	size_t len = strlen(name);
	int i;

	if (value == NULL)
		return;
	for (i = 0; i < env->n; i++)
		if (strncmp(env->vars[i], name, len) == 0 && env->vars[i][len] == '=') {
			wfree(env->vars[i]);
			env->vars[i] = wstrprintf("%s=%s", name, value);
			return;
		}
	if (env->n + 1 < MAX_ENV)
		env->vars[env->n++] = wstrprintf("%s=%s", name, value);
	env->vars[env->n] = NULL;
}

static void envPut(Env *env, const char *pair)
{
	const char *eq = strchr(pair, '=');
	char *name;

	if (eq == NULL || eq == pair)
		return;
	name = wstrndup(pair, (size_t)(eq - pair));
	envSet(env, name, eq + 1);
	wfree(name);
}

static const char *envGet(Env *env, const char *name)
{
	size_t len = strlen(name);
	int i;

	for (i = 0; i < env->n; i++)
		if (strncmp(env->vars[i], name, len) == 0 && env->vars[i][len] == '=')
			return env->vars[i] + len + 1;
	return NULL;
}

#ifdef HAVE_LOGIN_CAP
/*
 * What the login class sets (login.conf path=, lang=, charset=), as
 * login(1) gives it: setusercontext sets the environment of wdm's own
 * process, not the session's. Without its path no /sbin nor /usr/sbin
 * (ifconfig, wpa_cli, apm); without its language no LANG, the C locale:
 * the shell takes the UTF-8 of a ç typed for two Meta keys. The language
 * chosen on the login screen, or PAM's, comes over it; its path over
 * DefaultPath.
 */
static void loginClassEnvironment(Env *env, const struct passwd *pw)
{
	login_cap_t *lc = login_getpwclass(pw);
	const char *path, *lang, *charset, *current;

	if (lc == NULL)
		return;
	path = login_getpath(lc, "path", NULL);
	current = envGet(env, "PATH");
	if (path && *path && (current == NULL || strcmp(current, wdm_string("DefaultPath")) == 0)) {
		/* "~/bin": in the person's home, as setusercontext makes it */
		size_t home = strlen(pw->pw_dir), size = 1, i;
		char *full, *w;

		for (i = 0; path[i]; i++)
			size += path[i] == '~' ? home : 1;
		if ((full = wmalloc(size)) != NULL) {
			for (w = full, i = 0; path[i]; i++) {
				if (path[i] == '~' && (i == 0 || path[i - 1] == ':')) {
					memcpy(w, pw->pw_dir, home);
					w += home;
				} else {
					*w++ = path[i];
				}
			}
			*w = 0;
			envSet(env, "PATH", full);
			wfree(full);
		}
	}
	lang = login_getcapstr(lc, "lang", NULL, NULL);
	charset = login_getcapstr(lc, "charset", NULL, NULL);
	if (lang && *lang && envGet(env, "LANG") == NULL)
		envSet(env, "LANG", lang);
	if (charset && *charset && envGet(env, "MM_CHARSET") == NULL)
		envSet(env, "MM_CHARSET", charset);
	login_close(lc);
}
#endif

static void fail(const char *what)
{
	wdm_log("session: %s: %s", what, strerror(errno));
	_exit(1);
}

/*
 * The person, for good: groups, group, user; root is never got back. On
 * the BSDs through setusercontext, which also sets what their login class
 * says (login.conf: limits, umask, priority). session: the session's own
 * process, which sets the login name (setlogin), not a helper of the
 * daemon's.
 */
static void becomeUser(const struct passwd *pw, int session)
{
#ifdef HAVE_LOGIN_CAP
	unsigned flags = LOGIN_SETALL & ~(unsigned)(LOGIN_SETENV | LOGIN_SETPATH);

	if (!session)
		flags &= ~(unsigned)LOGIN_SETLOGIN;
	if (setusercontext(NULL, (struct passwd *)pw, pw->pw_uid, flags) != 0)
		fail("setusercontext");
#else
	(void)session;
	if (initgroups(pw->pw_name, pw->pw_gid) != 0)
		fail("initgroups");
	if (setgid(pw->pw_gid) != 0)
		fail("setgid");
	if (setuid(pw->pw_uid) != 0)
		fail("setuid");
#endif
	if (pw->pw_uid != 0 && (setuid(0) == 0 || getuid() != pw->pw_uid || geteuid() != pw->pw_uid))
		fail("dropping root");
}

#define RUNTIME_MODE 0700
#define RUNTIME_BASE_MODE 0755

/* WDM_RUNTIME_DIR/UID, the person's and only theirs; NULL when it cannot be made safely */
static char *runtimeDir(const struct passwd *pw)
{
	char *dir = wstrprintf("%s/%lu", WDM_RUNTIME_DIR, (unsigned long)pw->pw_uid);
	struct stat st;

	wmkdirhier(WDM_RUNTIME_DIR);
	chmod(WDM_RUNTIME_DIR, RUNTIME_BASE_MODE);
	if (mkdir(dir, RUNTIME_MODE) != 0 && errno != EEXIST)
		goto bad;
	/* never a link, never someone else's */
	if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || chown(dir, pw->pw_uid, pw->pw_gid) != 0 ||
	    chmod(dir, RUNTIME_MODE) != 0)
		goto bad;
	return dir;
bad:
	wfree(dir);
	return NULL;
}

static void noCoreDumps(void)
{
	struct rlimit none = { 0, 0 };

	setrlimit(RLIMIT_CORE, &none);
}

/* every descriptor from first on closed (the daemon's sockets, other sessions') */
static void closeOthers(int first)
{
	long max = sysconf(_SC_OPEN_MAX), fd;

	for (fd = first; fd < max; fd++)
		close((int)fd);
}

static void sessionLog(const struct passwd *pw)
{
	char *dir = wstrprintf("%s/.cache", pw->pw_dir), *path = wstrprintf("%s/%s", pw->pw_dir, SESSION_LOG);
	char *old = wstrprintf("%s.old", path);
	int fd;

	mkdir(dir, CACHE_MODE);
	rename(path, old);	/* as the person: the session before, kept (a link is moved, not followed) */
	wfree(old);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, LOG_MODE);
	if (fd < 0)
		fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		dup2(fd, STDOUT_FILENO);
		dup2(fd, STDERR_FILENO);
		close(fd);
	}
	wfree(dir);
	wfree(path);
}

/* --- X ------------------------------------------------------------------------------ */

static int freeDisplay(void)
{
	int n;

	for (n = 0; n < MAX_X_DISPLAY; n++) {
		char lock[64];

		snprintf(lock, sizeof(lock), X_LOCK, n);
		if (access(lock, F_OK) != 0)
			return n;
	}
	return -1;
}

static void putShort(FILE *f, unsigned v)
{
	fputc((int)((v >> 8) & 0xff), f);
	fputc((int)(v & 0xff), f);
}

static void putCounted(FILE *f, const unsigned char *data, size_t len)
{
	putShort(f, (unsigned)len);
	fwrite(data, 1, len, f);
}

/* an authority file (Xau format) for display: one cookie for this host, read as the person */
static int writeXauthority(const char *path, int display)
{
	unsigned char cookie[COOKIE_BYTES];
	char host[256], number[16];
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC), ok;
	FILE *f;

	if (fd < 0 || read(fd, cookie, sizeof(cookie)) != (ssize_t)sizeof(cookie)) {
		if (fd >= 0)
			close(fd);
		return 0;
	}
	close(fd);
	if (gethostname(host, sizeof(host)) != 0)
		snprintf(host, sizeof(host), "localhost");
	host[sizeof(host) - 1] = 0;
	snprintf(number, sizeof(number), "%d", display);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, LOG_MODE);
	f = fd >= 0 ? fdopen(fd, "wb") : NULL;
	if (f == NULL) {
		if (fd >= 0)
			close(fd);
		wdm_wipe_mem(cookie, sizeof(cookie));
		return 0;
	}
	putShort(f, XAUTH_FAMILY_LOCAL);
	putCounted(f, (const unsigned char *)host, strlen(host));
	putCounted(f, (const unsigned char *)number, strlen(number));
	putCounted(f, (const unsigned char *)COOKIE_NAME, strlen(COOKIE_NAME));
	putCounted(f, cookie, sizeof(cookie));
	wdm_wipe_mem(cookie, sizeof(cookie));
	ok = fclose(f) == 0;
	return ok;
}

/* --- the session ---------------------------------------------------------------------- */

static void unlockKeyring(WDMAuth *auth, Env *env);

void wdm_exec_session(const WDMLaunch *l, WDMAuth *auth)
{
	struct passwd *pw = getpwnam(l->user);
	Env env = { { NULL }, 0 };
	char **pamEnv, vt[16], *command, *loginName, *shellArg;
	const char *base;
	const char *shell, *runtime;
	int i;

	if (pw == NULL)
		fail("no such user");
	noCoreDumps();
	if (setsid() < 0)
		fail("setsid");
	if (l->ttyfd >= 0) {
		/* the terminal of the session: its controlling terminal, its input */
		ioctl(l->ttyfd, TIOCSCTTY, 0);
		dup2(l->ttyfd, STDIN_FILENO);
		if (l->ttyfd != STDIN_FILENO)
			close(l->ttyfd);
	} else {
		int fd = open("/dev/null", O_RDONLY);

		if (fd >= 0 && fd != STDIN_FILENO) {
			dup2(fd, STDIN_FILENO);
			close(fd);
		}
	}
	signal(SIGCHLD, SIG_DFL);
	signal(SIGPIPE, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	signal(SIGINT, SIG_DFL);

	/* the greeter's user has no shell of its own (nologin), the login screen runs under /bin/sh */
	if ((l->sessionClass && strcmp(l->sessionClass, "greeter") == 0) || pw->pw_shell == NULL || *pw->pw_shell == 0)
		shell = DEFAULT_SHELL;
	else
		shell = pw->pw_shell;
	envSet(&env, "HOME", pw->pw_dir);
	envSet(&env, "USER", pw->pw_name);
	envSet(&env, "LOGNAME", pw->pw_name);
	envSet(&env, "SHELL", shell);
	envSet(&env, "PATH", wdm_string("DefaultPath"));
	if (auth && (pamEnv = wdm_auth_environment(auth)) != NULL) {
		for (i = 0; pamEnv[i]; i++) {
			envPut(&env, pamEnv[i]);
			free(pamEnv[i]);
		}
		free(pamEnv);
	}
#ifdef HAVE_LOGIN_CAP
	loginClassEnvironment(&env, pw);
#endif
	/* the runtime directory: logind's or pam_xdg's, else made here as they make it */
	if (envGet(&env, "XDG_RUNTIME_DIR") == NULL) {
		char *dir = runtimeDir(pw);

		if (dir)
			envSet(&env, "XDG_RUNTIME_DIR", dir);
		wfree(dir);
	}
	envSet(&env, "XDG_SESSION_TYPE", l->type == WDM_X11 ? "x11" : "wayland");
	envSet(&env, "XDG_SESSION_CLASS", l->sessionClass);
	if (l->sessionId && *l->sessionId) {
		envSet(&env, "XDG_SESSION_DESKTOP", l->sessionId);
		envSet(&env, "DESKTOP_SESSION", l->sessionId);
	}
	if (l->desktopNames && *l->desktopNames)
		envSet(&env, "XDG_CURRENT_DESKTOP", l->desktopNames);
	if (l->vt > 0) {
		snprintf(vt, sizeof(vt), "%d", l->vt);
		envSet(&env, "XDG_SEAT", "seat0");
		envSet(&env, "XDG_VTNR", vt);
	}
	if (l->language && *l->language)
		envSet(&env, "LANG", l->language);
	if (l->layout && *l->layout)
		envSet(&env, "XKB_DEFAULT_LAYOUT", l->layout);
	for (i = 0; l->extraEnv && l->extraEnv[i]; i++)
		envPut(&env, l->extraEnv[i]);
	if (l->readyFd >= 0)
		envSet(&env, WDM_READY_FD_ENV, "3");	/* the descriptor kept below */

	becomeUser(pw, 1);
	if (chdir(pw->pw_dir) != 0 && chdir("/") != 0)
		fail("chdir");
	sessionLog(pw);
	if (l->sessionClass && strcmp(l->sessionClass, "user") == 0)
		unlockKeyring(auth, &env);

	/* the session bus: systemd's user bus when there is one, else a bus of the session's own */
	runtime = envGet(&env, "XDG_RUNTIME_DIR");
	{
		char *bus = runtime ? wstrprintf("%s/bus", runtime) : NULL;
		int haveBus = bus && access(bus, F_OK) == 0;
		const char *dbus = !haveBus && cmd_have("dbus-run-session") ? "dbus-run-session -- " : "";

		wfree(bus);
		if (l->type == WDM_X11) {
			int display = freeDisplay();
			char *auth = wstrprintf("%s/%s", runtime ? runtime : pw->pw_dir, XAUTHORITY_FILE);
			char number[16];

			if (display < 0 || !writeXauthority(auth, display))
				fail("X authority");
			snprintf(number, sizeof(number), ":%d", display);
			envSet(&env, "XAUTHORITY", auth);
			/* the command from the variable, never pasted into quotes: xinit runs the server, then it */
			envSet(&env, "WDM_SESSION_EXEC", l->exec);
			command = wstrprintf("exec xinit /bin/sh -c 'eval \"exec %s$WDM_SESSION_EXEC\"' -- %s %s vt%d -keeptty "
					     "-auth \"$XAUTHORITY\" -nolisten tcp -novtswitch",
					     dbus, cmd_have("X") ? "X" : "Xorg", number, l->vt > 0 ? l->vt : 1);
			wfree(auth);
		} else {
			command = wstrprintf("exec %s%s", dbus, l->exec);
		}
	}
	/* the one the session tells it is on the screen with: descriptor 3, the others closed */
	if (l->readyFd >= 0 && l->readyFd != 3) {
		dup2(l->readyFd, 3);
		close(l->readyFd);
	}
	closeOthers(l->readyFd >= 0 ? 4 : 3);
	/* the login shell: "-bash" reads the profile */
	base = strrchr(shell, '/');
	loginName = wstrprintf("-%s", base ? base + 1 : shell);
	shellArg = command;
	{
		char *argv[] = { loginName, "-c", shellArg, NULL };

		execve(shell, argv, env.vars);
	}
	fail("exec");
}

/* --- the keyring of the session ------------------------------------------------------------ */

/* a program in the folders of path (the session's PATH): its file, new; NULL when none has it */
static char *inPath(const char *path, const char *name)
{
	char *copy, *dir, *save = NULL, *found = NULL;

	if (path == NULL)
		return NULL;
	copy = wstrdup(path);
	for (dir = strtok_r(copy, ":", &save); dir && found == NULL; dir = strtok_r(NULL, ":", &save)) {
		char *full = wstrprintf("%s/%s", dir, name);

		if (*dir == '/' && access(full, X_OK) == 0)
			found = full;
		else
			wfree(full);
	}
	wfree(copy);
	return found;
}

/*
 * The keyring of the session (wmsecrets) opened by the login's password:
 * "wmsecrets --login" run as the person, in the session's environment,
 * before the session; the password written on its input (never in the
 * environment, nor in a file), then wiped here. It reads it to the end,
 * then leaves a process of its own that waits for the session.
 */
static void unlockKeyring(WDMAuth *auth, Env *env)
{
	char *prog, *secret;
	int in[2];
	pid_t pid;

	if (auth == NULL || !wdm_bool("UnlockKeyring") || (prog = inPath(envGet(env, "PATH"), "wmsecrets")) == NULL)
		return;
	secret = wdm_auth_secret(auth);
	if (secret == NULL || pipe(in) != 0) {
		if (secret) {
			wdm_wipe(secret);
			free(secret);
		}
		wfree(prog);
		return;
	}
	pid = fork();
	if (pid == 0) {
		char *argv[] = { "wmsecrets", "--login", NULL };

		dup2(in[0], STDIN_FILENO);
		closeOthers(STDERR_FILENO + 1);	/* the session's log kept: its messages there */
		execve(prog, argv, env->vars);
		_exit(127);
	}
	close(in[0]);
	if (pid > 0) {
		const char *p = secret;
		size_t left = strlen(secret);

		while (left > 0) {
			ssize_t w = write(in[1], p, left);

			if (w < 0 && errno == EINTR)
				continue;
			if (w <= 0)
				break;
			p += w;
			left -= (size_t)w;
		}
	}
	close(in[1]);
	wdm_wipe(secret);
	free(secret);
	if (pid > 0)
		waitpid(pid, NULL, 0);
	wfree(prog);
}

/* --- utmpx ----------------------------------------------------------------------------- */

#if defined(__OpenBSD__)
/* OpenBSD's utmp: login(3) at the start, logout(3) of the line at the end */
void wdm_utmp(const char *user, int vt, pid_t pid, int login)
{
	struct utmp ut;
	char line[sizeof(ut.ut_line) + 1];

	(void)pid;
	if (vt > 0)
		snprintf(line, sizeof(line), "ttyC%x", vt - 1);
	else
		snprintf(line, sizeof(line), "wdm");
	if (!login) {
		logout(line);
		logwtmp(line, "", "");
		return;
	}
	memset(&ut, 0, sizeof(ut));
	strncpy(ut.ut_line, line, sizeof(ut.ut_line));
	strncpy(ut.ut_name, user, sizeof(ut.ut_name));
	ut.ut_time = time(NULL);
	login(&ut);
}
#else
void wdm_utmp(const char *user, int vt, pid_t pid, int login)
{
	struct utmpx ut;
	struct timeval tv;
	char line[sizeof(ut.ut_line) + 1];

	memset(&ut, 0, sizeof(ut));
	if (vt > 0)
		snprintf(line, sizeof(line), "tty%d", vt);
	else
		snprintf(line, sizeof(line), "wdm");
	strncpy(ut.ut_line, line, sizeof(ut.ut_line));
	{
		/* the id: the end of the line, as login and agetty make it (not NUL ended) */
		size_t len = strlen(line), idLen = sizeof(ut.ut_id);

		memcpy(ut.ut_id, line + (len > idLen ? len - idLen : 0), len < idLen ? len : idLen);
	}
	strncpy(ut.ut_user, user, sizeof(ut.ut_user));
	ut.ut_pid = pid;
	ut.ut_type = login ? USER_PROCESS : DEAD_PROCESS;
	gettimeofday(&tv, NULL);
	ut.ut_tv.tv_sec = tv.tv_sec;
	ut.ut_tv.tv_usec = tv.tv_usec;
	setutxent();
	pututxline(&ut);
	endutxent();
}
#endif

/* --- what the person shares with the login screen ------------------------------------- */

/*
 * Read by a child that runs as the person (root never opens a file of the
 * person's choosing), sent through a pipe in sections ("NAME LENGTH\n" and
 * the bytes), written by root where the greeter reads them:
 *
 *   texture   the WorkspaceBack the desktop shows: the person's, else
 *             Waymaker's own (users/NAME/Background)
 *   image     its picture, found as Waymaker finds it: ~, PixmapPath, the
 *             themes' folders (users/NAME/background-image)
 *   theme     what every libwings program of the person wears (their
 *             WMGLOBAL): the widgets' colors (those of the GTK or Qt theme
 *             when WidgetColors says so, read as the person), the system
 *             fonts, the scrollers (users/NAME/Theme)
 *   face      ~/.face, the picture of the person (faces/NAME)
 *   session   the session chosen in WPrefs › Users (users/NAME/State)
 *   displays  the monitors as the desktop arranges them (Displays of the
 *             Waymaker domain): the login screen's compositor places them so
 *             after this person logged in (users/NAME/Displays)
 *   power     what the power button does (PowerButtonAction of the
 *             Waymaker domain, Interactive when not set): the login screen's
 *             compositor does the same after this person logged in
 *             (users/NAME/Power)
 *
 * What is not there any more is removed: the login screen never shows an
 * old background or theme.
 */
#define SECTION_TEXTURE "texture"
#define SECTION_IMAGE "image"
#define SECTION_THEME "theme"
#define SECTION_FACE "face"
#define SECTION_SESSION "session"
#define SECTION_DISPLAYS "displays"
#define SECTION_KEYBOARD "keyboard"
#define SECTION_POWER "power"
#define DESKTOP_POWER_BUTTON "Interactive"	/* Waymaker's PowerButtonAction when none is set */
#define MAX_XKB_NAME 255
#define MAX_SECTION_HEADER 64
#define USER_PREFERENCES ".config/waymaker/WDMUser"
#define USER_GLOBAL ".config/waymaker/WMGLOBAL"
#define DESKTOP_DOMAIN "Waymaker"	/* the compositor's domain: its PixmapPath */
#define DESKTOP_BACKGROUND "(solid, \"rgb:50/50/75\")"	/* Waymaker's WorkspaceBack when none is set */
#define FACE_FILE ".face"
#define FACES_DIR "faces"
#define MAX_FACE_BYTES (4L * 1024 * 1024)

/* the keys of WMGLOBAL that make the look of a libwings program */
static const char *const themeKeys[] = {
	"WidgetBackColor", "WidgetTextColor", "WidgetBaseColor", "WidgetSelectedColor", "WidgetSelectedTextColor",
	"WidgetAccentColor", "SystemFont", "BoldSystemFont", "MonospaceFont", "DefaultFontSize", "ScrollerStyle",
	"ScrollerPosition", "ScrollerVisibility", "InterfaceStyle", "InterfaceCornerScale", NULL,
};

static void sendSection(int out, const char *name, const char *data, size_t len)
{
	char head[MAX_SECTION_HEADER];

	snprintf(head, sizeof(head), "%s %lu\n", name, (unsigned long)len);
	if (write(out, head, strlen(head)) < 0 || (len && write(out, data, len) != (ssize_t)len))
		_exit(1);
}

/* a file of the person's, at most max bytes, as a section */
static void sendFile(int out, const char *name, const char *path, long max)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	char *data = NULL;
	size_t len = 0, cap = 0;
	ssize_t n;

	if (fd < 0)
		return;
	for (;;) {
		if (len + BUFSIZ > cap) {
			cap = cap ? cap * 2 : BUFSIZ * 4;
			data = wrealloc(data, cap);
		}
		n = read(fd, data + len, cap - len);
		if (n <= 0)
			break;
		len += (size_t)n;
		if ((long)len > max) {
			close(fd);
			wfree(data);
			return;	/* too large: not shared */
		}
	}
	close(fd);
	if (len > 0)
		sendSection(out, name, data, len);
	wfree(data);
}

static WMPropList *readValue(const char *path, const char *key)
{
	WMPropList *pl = WMReadPropListFromFile(path), *k, *v = NULL;

	if (pl && WMIsPLDictionary(pl)) {
		k = WMCreatePLString(key);
		v = WMGetFromPLDictionary(pl, k);
		if (v)
			WMRetainPropList(v);
		WMReleasePropList(k);
	}
	if (pl)
		WMReleasePropList(pl);
	return v;
}

static void putString(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

/* the person's look of libwings programs, as their WMGLOBAL makes it; NULL: theirs is the default */
static WMPropList *personTheme(const struct passwd *pw)
{
	char *path = wstrprintf("%s/%s", pw->pw_dir, USER_GLOBAL);
	WMPropList *global = WMReadPropListFromFile(path), *theme, *k, *v;
	WMDesktopColors colors;
	int i;

	wfree(path);
	if (global == NULL || !WMIsPLDictionary(global)) {
		if (global)
			WMReleasePropList(global);
		return NULL;
	}
	theme = WMCreatePLDictionary(NULL, NULL);
	for (i = 0; themeKeys[i]; i++) {
		k = WMCreatePLString(themeKeys[i]);
		v = WMGetFromPLDictionary(global, k);
		if (v && WMIsPLString(v))
			WMPutInPLDictionary(theme, k, v);
		WMReleasePropList(k);
	}
	/* WidgetColors = gtk | qt | desktop: the colors of that theme, read here (the login screen cannot) */
	k = WMCreatePLString("WidgetColors");
	v = WMGetFromPLDictionary(global, k);
	WMReleasePropList(k);
	if (v && WMIsPLString(v) && WMGetDesktopColors(WMGetFromPLString(v), &colors)) {
		putString(theme, "WidgetBackColor", colors.window);
		putString(theme, "WidgetTextColor", colors.windowText);
		putString(theme, "WidgetBaseColor", colors.base);
		putString(theme, "WidgetSelectedColor", colors.selected);
		putString(theme, "WidgetSelectedTextColor", colors.selectedText);
		putString(theme, "WidgetAccentColor", colors.accent);
	}
	WMReleasePropList(global);
	if (WMGetPropListItemCount(theme) == 0) {
		WMReleasePropList(theme);
		return NULL;
	}
	return theme;
}

/* the XKB names of a keymap: letters, digits and _ - + , ( ) : only */
static int xkbName(const char *s)
{
	if (s == NULL || strlen(s) > MAX_XKB_NAME)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("_-+,():", *s))
			return 0;
	return 1;
}

/* KeyboardLayout and KeyboardVariant of the person's Waymaker as { Layout; Variant; }; NULL: none set */
static WMPropList *personKeyboard(const char *defaults)
{
	WMPropList *layout = readValue(defaults, "KeyboardLayout"), *variant = readValue(defaults, "KeyboardVariant");
	WMPropList *keyboard = NULL;

	if (layout && WMIsPLString(layout) && *WMGetFromPLString(layout) && xkbName(WMGetFromPLString(layout))) {
		keyboard = WMCreatePLDictionary(NULL, NULL);
		putString(keyboard, "Layout", WMGetFromPLString(layout));
		if (variant && WMIsPLString(variant) && xkbName(WMGetFromPLString(variant)))
			putString(keyboard, "Variant", WMGetFromPLString(variant));
	}
	if (layout)
		WMReleasePropList(layout);
	if (variant)
		WMReleasePropList(variant);
	return keyboard;
}

/* the image file of the texture, as the desktop finds it (its PixmapPath first); new string or NULL */
static char *backgroundImage(WMPropList *texture)
{
	const char *name = WMTextureImageName(texture);

	return name ? WMFindTextureImage(name) : NULL;
}

/* in the child, as the person */
static void sendShared(const struct passwd *pw, int out)
{
	char *path = wstrprintf("%s/%s", pw->pw_dir, USER_DEFAULTS);
	WMPropList *texture = readValue(path, BACKGROUND_KEY), *session, *theme;

	wfree(path);
	/* the person's own places, not the daemon's: ~, $XDG_CONFIG_HOME, the defaults of the desktop */
	setenv("HOME", pw->pw_dir, 1);
	setenv("USER", pw->pw_name, 1);
	setenv("LOGNAME", pw->pw_name, 1);
	unsetenv("XDG_CONFIG_HOME");
	unsetenv("XDG_DATA_HOME");
	unsetenv("XDG_CACHE_HOME");
	unsetenv("GTK_THEME");
	unsetenv("QT_QPA_PLATFORMTHEME");
	unsetenv("QT_STYLE_OVERRIDE");
	setenv("XDG_CURRENT_DESKTOP", "Waymaker", 1);
	WMSetApplicationName(DESKTOP_DOMAIN);
	if (texture == NULL || !(WMIsPLArray(texture) || WMIsPLString(texture))) {
		if (texture)
			WMReleasePropList(texture);
		texture = WMCreatePropListFromDescription(DESKTOP_BACKGROUND);
	}
	if (texture) {
		char *desc = WMGetPropListDescription(texture, False), *file = backgroundImage(texture);

		sendSection(out, SECTION_TEXTURE, desc, strlen(desc));
		wfree(desc);
		if (file)
			sendFile(out, SECTION_IMAGE, file, MAX_BACKGROUND_BYTES);
		wfree(file);
	}
	path = wstrprintf("%s/%s", pw->pw_dir, USER_DEFAULTS);
	{
		WMPropList *displays = readValue(path, "Displays");

		if (displays && WMIsPLDictionary(displays)) {
			char *desc = WMGetPropListDescription(displays, False);

			sendSection(out, SECTION_DISPLAYS, desc, strlen(desc));
			wfree(desc);
		}
		if (displays)
			WMReleasePropList(displays);
	}
	{
		/* the keyboard of the person's Waymaker: the login screen types as it does */
		WMPropList *keyboard = personKeyboard(path);

		if (keyboard) {
			char *desc = WMGetPropListDescription(keyboard, False);

			sendSection(out, SECTION_KEYBOARD, desc, strlen(desc));
			wfree(desc);
			WMReleasePropList(keyboard);
		}
	}
	{
		/* the power button of the person's Waymaker: the login screen's does the same */
		WMPropList *action = readValue(path, "PowerButtonAction");
		const char *name = action && WMIsPLString(action) ? wdm_power_button_action(WMGetFromPLString(action)) : NULL;

		if (name == NULL)
			name = DESKTOP_POWER_BUTTON;
		sendSection(out, SECTION_POWER, name, strlen(name));
		if (action)
			WMReleasePropList(action);
	}
	wfree(path);
	theme = personTheme(pw);
	if (theme) {
		char *desc = WMGetPropListDescription(theme, False);

		sendSection(out, SECTION_THEME, desc, strlen(desc));
		wfree(desc);
		WMReleasePropList(theme);
	}
	path = wstrprintf("%s/%s", pw->pw_dir, FACE_FILE);
	sendFile(out, SECTION_FACE, path, MAX_FACE_BYTES);
	wfree(path);
	path = wstrprintf("%s/%s", pw->pw_dir, USER_PREFERENCES);
	session = readValue(path, "Session");
	wfree(path);
	if (session && WMIsPLString(session) && wdm_safe_name(WMGetFromPLString(session)))
		sendSection(out, SECTION_SESSION, WMGetFromPLString(session), strlen(WMGetFromPLString(session)));
	_exit(0);
}

/* written where the greeter reads, never through a link */
/* the file holds these very bytes already */
static int sameContent(const char *path, const char *data, size_t len)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC), same = 0;
	struct stat st;

	if (fd < 0)
		return 0;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (size_t)st.st_size == len) {
		char buf[BUFSIZ];
		size_t done = 0;
		ssize_t n;

		same = 1;
		while (same && done < len && (n = read(fd, buf, sizeof(buf))) > 0) {
			same = (size_t)n <= len - done && memcmp(buf, data + done, (size_t)n) == 0;
			done += (size_t)n;
		}
		same = same && done == len;
	}
	close(fd);
	return same;
}

/*
 * Written only when it changed: its date stays, and with it what the
 * login screen and its compositor made of it (the background drawn at the
 * screen's size, in their caches, named by the file's date)
 */
static int writeShared(const char *path, const char *data, size_t len)
{
	int fd;
	size_t done = 0;

	if (sameContent(path, data, len)) {
		chmod(path, SHARED_MODE);
		return 1;
	}
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, SHARED_MODE);

	if (fd < 0)
		return 0;
	fchmod(fd, SHARED_MODE);
	while (done < len) {
		ssize_t n = write(fd, data + done, len - done);

		if (n <= 0)
			break;
		done += (size_t)n;
	}
	close(fd);
	return done == len;
}

/*
 * A texture whose picture was not copied: what it shows without it (its
 * color, its gradient), so the login screen never opens a path the person
 * wrote.
 */
static WMPropList *withoutImage(WMPropList *texture)
{
	const char *type = WMGetFromPLString(WMGetFromPLArray(texture, 0));
	int n = WMGetPropListItemCount(texture);
	WMPropList *kind, *a, *b, *out;

	if (type[0] == 't' || type[0] == 'T') {
		/* (thgradient, file, opacity, from, to): (hgradient, from, to) */
		char gradient[16];

		snprintf(gradient, sizeof(gradient), "%cgradient", type[1]);
		kind = WMCreatePLString(gradient);
		a = n > 3 ? WMRetainPropList(WMGetFromPLArray(texture, 3)) : WMCreatePLString("gray");
		b = n > 4 ? WMRetainPropList(WMGetFromPLArray(texture, 4)) : WMCreatePLString("black");
		out = WMCreatePLArray(kind, a, b, NULL);
		WMReleasePropList(b);
	} else {
		/* (fpixmap, file, color): (solid, color) */
		kind = WMCreatePLString("solid");
		a = n > 2 ? WMRetainPropList(WMGetFromPLArray(texture, 2)) : WMCreatePLString("black");
		out = WMCreatePLArray(kind, a, NULL);
	}
	WMReleasePropList(kind);
	WMReleasePropList(a);
	return out;
}

/* the sections read from the child: name, length, bytes; at most max in all */
static char *readAll(int fd, size_t *size, size_t max)
{
	char *data = NULL;
	size_t len = 0, cap = 0;
	ssize_t n;

	for (;;) {
		if (len + BUFSIZ > cap) {
			cap = cap ? cap * 2 : BUFSIZ * 4;
			data = wrealloc(data, cap);
		}
		n = read(fd, data + len, cap - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		len += (size_t)n;
		if (len > max)
			break;
	}
	*size = len;
	return data;
}

/* the section of that name: its bytes and length; NULL when absent */
static const char *section(const char *data, size_t len, const char *name, size_t *out)
{
	size_t pos = 0;

	while (pos < len) {
		const char *nl = memchr(data + pos, '\n', len - pos);
		char head[MAX_SECTION_HEADER], key[MAX_SECTION_HEADER];
		unsigned long n;

		if (nl == NULL || (size_t)(nl - data - pos) >= sizeof(head))
			return NULL;
		memcpy(head, data + pos, (size_t)(nl - data - pos));
		head[nl - data - pos] = 0;
		if (sscanf(head, "%63s %lu", key, &n) != 2)
			return NULL;
		pos = (size_t)(nl - data) + 1;
		if (n > len - pos)
			return NULL;
		if (strcmp(key, name) == 0) {
			*out = n;
			return data + pos;
		}
		pos += n;
	}
	return NULL;
}

void wdm_share_with_greeter(const char *user)
{
	struct passwd *pw = getpwnam(user);
	int fds[2];
	pid_t pid;
	char *data, *dir;
	size_t len = 0, n;
	const char *s;

	if (pw == NULL || !wdm_safe_name(user))
		return;
	/* not root (wdm --nested): only one's own, read as oneself */
	if (getuid() != 0 && pw->pw_uid != getuid())
		return;
	if (pipe(fds) != 0)
		return;
	pid = fork();
	if (pid == 0) {
		close(fds[0]);
		noCoreDumps();
		if (getuid() == 0)
			becomeUser(pw, 0);
		sendShared(pw, fds[1]);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return;
	}
	data = readAll(fds[0], &len, (size_t)(MAX_BACKGROUND_BYTES + MAX_FACE_BYTES + BUFSIZ));
	close(fds[0]);
	waitpid(pid, NULL, 0);
	dir = len > 0 ? wdm_user_dir(user, 1) : NULL;	/* nothing read (no home): what was shared stays */
	if (dir == NULL || data == NULL) {
		wfree(dir);
		wfree(data);
		return;
	}
	chmod(dir, SHARED_MODE | S_IXUSR | S_IXGRP | S_IXOTH);
	/* the background, its picture beside it and the texture pointing at the copy */
	{
		char *bgPath = wstrprintf("%s/%s", dir, WDM_USER_BACKGROUND), *imgPath = wstrprintf("%s/%s", dir, BACKGROUND_IMAGE);
		char *text = (s = section(data, len, SECTION_TEXTURE, &n)) != NULL ? wstrndup(s, n) : NULL;
		WMPropList *texture = text ? WMCreatePropListFromDescription(text) : NULL;
		const char *img;
		size_t imgLen;
		int imageKept = 0;

		if (texture && WMTextureImageName(texture) && (img = section(data, len, SECTION_IMAGE, &imgLen)) != NULL &&
		    writeShared(imgPath, img, imgLen)) {
			WMPropList *file = WMCreatePLString(imgPath);

			WMDeleteFromPLArray(texture, 1);
			WMInsertInPLArray(texture, 1, file);
			WMReleasePropList(file);
			imageKept = 1;
		}
		if (!imageKept) {
			unlink(imgPath);	/* no picture now: not the old one */
			if (texture && WMTextureImageName(texture)) {
				WMPropList *plain = withoutImage(texture);

				WMReleasePropList(texture);
				texture = plain;
			}
		}
		if (texture) {
			char *desc = WMGetPropListDescription(texture, False);

			writeShared(bgPath, desc, strlen(desc));
			wfree(desc);
			WMReleasePropList(texture);
		} else {
			unlink(bgPath);
		}
		wfree(text);
		wfree(bgPath);
		wfree(imgPath);
	}
	/* the theme of the person's programs: the login screen wears it while the person is chosen */
	{
		char *themePath = wstrprintf("%s/%s", dir, WDM_USER_THEME);

		if ((s = section(data, len, SECTION_THEME, &n)) != NULL) {
			char *text = wstrndup(s, n);
			WMPropList *theme = WMCreatePropListFromDescription(text);

			if (theme && WMIsPLDictionary(theme))
				writeShared(themePath, s, n);
			else
				unlink(themePath);
			if (theme)
				WMReleasePropList(theme);
			wfree(text);
		} else {
			unlink(themePath);
		}
		wfree(themePath);
	}
	/* the monitors as the person arranged them: the login screen's after their login */
	{
		char *displaysPath = wstrprintf("%s/%s", dir, WDM_USER_DISPLAYS);

		if ((s = section(data, len, SECTION_DISPLAYS, &n)) != NULL) {
			char *text = wstrndup(s, n);
			WMPropList *displays = WMCreatePropListFromDescription(text);

			if (displays && WMIsPLDictionary(displays))
				writeShared(displaysPath, s, n);
			else
				unlink(displaysPath);
			if (displays)
				WMReleasePropList(displays);
			wfree(text);
		} else {
			unlink(displaysPath);
		}
		wfree(displaysPath);
	}
	/* the keyboard of the person's Waymaker: the layout the login screen takes for them */
	{
		char *keyboardPath = wstrprintf("%s/%s", dir, WDM_USER_KEYBOARD);
		WMPropList *keyboard = NULL;

		if ((s = section(data, len, SECTION_KEYBOARD, &n)) != NULL) {
			char *text = wstrndup(s, n);

			keyboard = WMCreatePropListFromDescription(text);
			wfree(text);
		}
		if (keyboard && WMIsPLDictionary(keyboard)) {
			char *desc = WMGetPropListDescription(keyboard, False);

			writeShared(keyboardPath, desc, strlen(desc));
			wfree(desc);
		} else {
			unlink(keyboardPath);
		}
		if (keyboard)
			WMReleasePropList(keyboard);
		wfree(keyboardPath);
	}
	/* the power button of the person's Waymaker: the login screen's after their login */
	{
		char *powerPath = wstrprintf("%s/%s", dir, WDM_USER_POWER);
		char *text = (s = section(data, len, SECTION_POWER, &n)) != NULL ? wstrndup(s, n) : NULL;
		const char *name = wdm_power_button_action(text);

		if (name) {
			WMPropList *power = WMCreatePLDictionary(NULL, NULL);
			char *desc;

			putString(power, "PowerButtonAction", name);
			desc = WMGetPropListDescription(power, False);
			writeShared(powerPath, desc, strlen(desc));
			wfree(desc);
			WMReleasePropList(power);
		} else {
			unlink(powerPath);
		}
		wfree(text);
		wfree(powerPath);
	}
	/* the picture of the person */
	{
		char *faces = wstrprintf("%s/%s", wdm_state_dir(), FACES_DIR), *facePath = wstrprintf("%s/%s", faces, user);

		mkdir(faces, SHARED_MODE | S_IXUSR | S_IXGRP | S_IXOTH);
		if ((s = section(data, len, SECTION_FACE, &n)) != NULL)
			writeShared(facePath, s, n);
		else
			unlink(facePath);	/* no picture now */
		wfree(faces);
		wfree(facePath);
	}
	/* the session chosen in the preferences, the one at the next login */
	if ((s = section(data, len, SECTION_SESSION, &n)) != NULL) {
		char *session = wstrndup(s, n);

		if (wdm_safe_name(session))
			wdm_set_user_state(user, session, NULL, NULL);
		wfree(session);
	}
	wdm_wipe_mem(data, len);
	wfree(data);
	wfree(dir);
}

/*
 * Every person the login screen lists, read again before it shows: what
 * they changed while logged in elsewhere (or before wdm copied a theme at
 * all) is what it shows, the background and the theme of each one as the
 * desktop has them now.
 */
void wdm_share_all_with_greeter(void)
{
	WMArray *accounts = WMReadUserAccounts(getenv("WDM_PASSWD"), 0);
	int i;

	for (i = 0; accounts && i < WMGetArrayItemCount(accounts); i++) {
		WMUserAccount *a = WMGetFromArray(accounts, i);

		if (wdm_list_has("ExcludeUsers", a->name) ||
		    (*wdm_string("IncludeUsers") && !wdm_list_has("IncludeUsers", a->name)))
			continue;
		wdm_share_with_greeter(a->name);
	}
	if (accounts)
		WMFreeUserAccounts(accounts);
}
