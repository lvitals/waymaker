/*
 * main.c -- Waymaker
 *
 *   waymaker [--nested] [--size WxH] [--outputs N] [--mod alt|super]
 *            [-s command]... [--debug]
 *
 * Inside a GNOME, KDE or any other session (WAYLAND_DISPLAY or DISPLAY
 * set) Waymaker opens as a window of that desktop, through the wlroots
 * wayland or x11 backend, with its own socket: what runs inside it uses
 * Waymaker. On a TTY it takes the screen (DRM, libinput).
 *
 * $XDG_CONFIG_HOME/waymaker/autostart runs once it is up, exitscript when
 * it quits (Window Maker's autostart and exitscript).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _DEFAULT_SOURCE	/* syscall() */
#if defined(__linux__)
#define _GNU_SOURCE	/* dladdr, REG_RIP: the crash report */
#endif
#define __BSD_VISIBLE 1	/* syscall: the BSDs hide it from POSIX programs */
#include "waymaker.h"

#include <dirent.h>
#include <dlfcn.h>
#include <link.h>	/* dl_iterate_phdr: the code the crash report looks for on the stack */
#include <signal.h>
#include <stdint.h>
#include <ucontext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__has_include)
#if __has_include(<execinfo.h>)
#include <execinfo.h>	/* glibc's, the BSDs' libexecinfo: where a crash happened */
#define HAVE_BACKTRACE 1
#endif
#endif
#include <wlr/backend/session.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_foreign_v1.h>
#include <wlr/types/wlr_xdg_foreign_v2.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

#define MAX_STARTUP 16

extern char **environ;

/*
 * waymaker --reload and --restart, from inside the session (after make
 * install, a changed configuration): the running Waymaker is found by
 * $XDG_RUNTIME_DIR/waymaker-$WAYLAND_DISPLAY.pid and told by a signal.
 *   SIGUSR1  read the preferences, the style and the menu again now
 *   SIGUSR2  restart: save the state, quit cleanly and run the waymaker
 *            installed now in its place, with the environment it started
 *            with. Wayland clients cannot outlive their compositor: the
 *            programs open close (autostart and the Dock start theirs again)
 *   SIGRTMIN+1  the virtual keyboard shown, or hidden (waymaker --keyboard,
 *            WPrefs' "Show the keyboard"): a tablet without a text field
 *   SIGRTMIN+2  the main menu opened, or closed (waymaker --root-menu, the
 *            command of the Dock's main tile can be it)
 */
static char **startEnv;	/* the environment as it came, for a restart */
static bool restarting;
static char pidPath[512];

static void save_start_env(void)
{
	int n = 0, i;

	while (environ[n])
		n++;
	startEnv = calloc((size_t)n + 1, sizeof(char *));
	for (i = 0; startEnv && i < n; i++)
		startEnv[i] = strdup(environ[i]);
}

static bool pid_path(const char *display, char *path, size_t size)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");

	if (dir == NULL || *dir == 0 || display == NULL || *display == 0 || strchr(display, '/'))
		return false;
	return snprintf(path, size, "%s/waymaker-%s.pid", dir, display) < (int)size;
}

static void write_pid(const char *display)
{
	FILE *f;

	if (!pid_path(display, pidPath, sizeof(pidPath)) || (f = fopen(pidPath, "w")) == NULL) {
		pidPath[0] = 0;
		return;
	}
	fprintf(f, "%ld\n", (long)getpid());
	fclose(f);
}

/* the running Waymaker of this session told to reload or restart */
static int control(int sig, const char *what)
{
	char path[512];
	long pid = 0;
	FILE *f;

	if (!pid_path(getenv("WAYLAND_DISPLAY"), path, sizeof(path)) || (f = fopen(path, "r")) == NULL) {
		fprintf(stderr, "waymaker: no Waymaker running on WAYLAND_DISPLAY=%s\n",
			getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "");
		return 1;
	}
	if (fscanf(f, "%ld", &pid) != 1)
		pid = 0;
	fclose(f);
	if (pid <= 1 || kill((pid_t)pid, sig) != 0) {
		fprintf(stderr, "waymaker: Waymaker (pid %ld) is not running\n", pid);
		return 1;
	}
	printf("waymaker: %s (pid %ld)\n", what, pid);
	return 0;
}

/*
 * A crash: where it happened written to the log (stderr: wdm's
 * ~/.cache/wdm-session.log), then the signal ends us as it would have.
 * A session has no core dump (wdm turns them off), so this is all there
 * is to read afterwards: the instruction that failed, then the return
 * addresses found on the stack, each in its function and library (no
 * unwinder gets past the signal's frame on every system: FreeBSD's stops
 * there). Read with addr2line -f -e waymaker where only an offset is given.
 */
#define CRASH_STACK_WORDS 2048	/* 16 KiB of the stack looked at */
#define CRASH_FRAMES 40
#define CRASH_CODE 64	/* code segments known */

static struct {
	uintptr_t from, to;
} crashCode[CRASH_CODE];
static int crashCodeCount;

static bool crash_is_code(uintptr_t a)
{
	int i;

	for (i = 0; i < crashCodeCount; i++)
		if (a >= crashCode[i].from && a < crashCode[i].to)
			return true;
	return false;
}

static void crash_say(const char *s)
{
	if (write(STDERR_FILENO, s, strlen(s)) < 0)
		return;
}

static void crash_where(uintptr_t a)
{
#ifdef HAVE_BACKTRACE
	void *p = (void *)a;

	backtrace_symbols_fd(&p, 1, STDERR_FILENO);	/* function, offset, library */
#else
	char line[64];

	snprintf(line, sizeof(line), "%p\n", (void *)a);
	crash_say(line);
#endif
}

static void crashed(int sig, siginfo_t *info, void *context)
{
	ucontext_t *uc = context;
	uintptr_t pc = 0, sp = 0;
	char line[128];
	int i, n = 0;

	(void)uc;
#if defined(__FreeBSD__) && defined(__x86_64__)
	pc = (uintptr_t)uc->uc_mcontext.mc_rip;
	sp = (uintptr_t)uc->uc_mcontext.mc_rsp;
#elif defined(__FreeBSD__) && defined(__aarch64__)
	pc = (uintptr_t)uc->uc_mcontext.mc_gpregs.gp_elr;
	sp = (uintptr_t)uc->uc_mcontext.mc_gpregs.gp_sp;
#elif defined(__linux__) && defined(__x86_64__)
	pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
	sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
#elif defined(__linux__) && defined(__aarch64__)
	pc = (uintptr_t)uc->uc_mcontext.pc;
	sp = (uintptr_t)uc->uc_mcontext.sp;
#endif
	snprintf(line, sizeof(line), "waymaker: crashed, signal %d at %p (address %p)\n", sig, (void *)pc,
		 info ? info->si_addr : NULL);
	crash_say(line);
	if (pc)
		crash_where(pc);
	if (sp) {
		/* each word that points into code: the calls that led there (a few older ones left too) */
		crash_say("waymaker: on the stack:\n");
		for (i = 0; i < CRASH_STACK_WORDS && n < CRASH_FRAMES; i++) {
			uintptr_t w = ((const uintptr_t *)sp)[i];

			if (crash_is_code(w)) {
				crash_where(w);
				n++;
			}
		}
	}
	raise(sig);	/* SA_RESETHAND: its default action now */
}

/* the code of the program and of its libraries, known before any crash (dl_iterate_phdr is not for a handler) */
static int crash_note_code(struct dl_phdr_info *info, size_t size, void *data)
{
	int i;

	(void)size;
	(void)data;
	for (i = 0; i < info->dlpi_phnum && crashCodeCount < CRASH_CODE; i++) {
		const ElfW(Phdr) *ph = &info->dlpi_phdr[i];

		if (ph->p_type == PT_LOAD && (ph->p_flags & PF_X)) {
			crashCode[crashCodeCount].from = (uintptr_t)info->dlpi_addr + ph->p_vaddr;
			crashCode[crashCodeCount].to = crashCode[crashCodeCount].from + ph->p_memsz;
			crashCodeCount++;
		}
	}
	return 0;
}

static void report_crashes(void)
{
	static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	struct sigaction sa;
	size_t i;

	dl_iterate_phdr(crash_note_code, NULL);
	memset(&sa, 0, sizeof(sa));
#ifdef sa_sigaction
	sa.sa_sigaction = crashed;
#else
	sa.__sigaction_u.__sa_sigaction = crashed;	/* the BSDs name it so only for XSI programs */
#endif
	sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_NODEFER;
	sigemptyset(&sa.sa_mask);
#ifdef HAVE_BACKTRACE
	{
		void *first = (void *)report_crashes;

		backtrace_symbols_fd(&first, 0, STDERR_FILENO);	/* what it loads loaded now, not inside the handler */
	}
#endif
	for (i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
		sigaction(sigs[i], &sa, NULL);
}

static int reload_signal(int signal, void *data)
{
	(void)signal;
	(void)data;
	wlr_log(WLR_INFO, "reload: preferences, style and menu");
	defaults_reload();
	rootmenu_reload();
	reopen_look();
	return 0;
}

static int keyboard_signal(int signal, void *data)
{
	(void)signal;
	(void)data;
	osk_toggle();
	return 0;
}

static int root_menu_signal(int signal, void *data)
{
	(void)signal;
	dock_root_menu(data);
	return 0;
}

static int restart_signal(int signal, void *data)
{
	(void)signal;
	wlr_log(WLR_INFO, "restart");
	restarting = true;
	wl_display_terminate(data);
	return 0;
}

/* the event loop blocks the signals it reads through a signalfd; programs
 * started from here must not inherit that mask */
static void unblock_signals(void)
{
	sigset_t none;

	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
}

/* the sessions of the programs started here (each its own, by setsid) */
#define MAX_SESSIONS 256
static pid_t sessions[MAX_SESSIONS];
static int nsessions;

/* WMSetLaunchTokenProvider's: the programs libwings starts get a token of ours */
static char *launch_token(void *data)
{
	char *token = view_launch_token(), *copy;

	(void)data;
	if (token == NULL)
		return NULL;
	copy = wstrdup(token);	/* libwings frees it with wfree */
	free(token);
	return copy;
}

/*
 * In a child, before it runs a program: what we have open closed, but its
 * standard ones and keep (-1: none). The program would hold them as long
 * as it runs: the devices of the screen, the sockets of the clients, the
 * connections to the session bus (a name of ours, notifications, stays
 * held by it when we let it go: nobody answers there). Between fork and
 * exec: no malloc, close_range or close only.
 */
void child_close_fds(int keep)
{
#ifdef SYS_close_range
	if (keep < 3) {
		if (syscall(SYS_close_range, 3u, ~0u, 0u) == 0)
			return;
	} else if (syscall(SYS_close_range, (unsigned)keep + 1, ~0u, 0u) == 0) {
		if (keep == 3 || syscall(SYS_close_range, 3u, (unsigned)keep - 1, 0u) == 0)
			return;
	}
#endif
	for (int fd = 3; fd < 65536; fd++)
		if (fd != keep)
			close(fd);
}

pid_t spawn(const char *command)
{
	char *token;
	pid_t pid;

	if (command == NULL || *command == 0)
		return -1;
	/* twice, so the program is not our child (no zombies); its window comes forward by its token */
	token = view_launch_token();
	pid = fork();
	if (pid == 0) {
		setsid();
		unblock_signals();
		if (fork() == 0) {
			if (token) {
				setenv("XDG_ACTIVATION_TOKEN", token, 1);
				setenv("DESKTOP_STARTUP_ID", token, 1);
			}
			child_close_fds(-1);
			execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	free(token);
	if (pid > 0) {
		waitpid(pid, NULL, 0);
		sessions[nsessions++ % MAX_SESSIONS] = pid;
	}
	return pid > 0 ? pid : -1;	/* setsid: the session and its process group are the first child's pid */
}

const char *session_terminal(struct wm_server *server)
{
	static char *line;

	if (server->terminal)
		return server->terminal;
	wfree(line);
	line = WMTerminalCommandLine();
	return line;
}

/*
 * --greeter: the login screen, Waymaker's one program. Our own child, in our
 * process group (wdm ends the group), not a session of its own; when it
 * ends, the compositor ends with it, and wdm decides what comes next.
 */
static int greeter_exited(int signal, void *data)
{
	struct wm_server *server = data;
	int status;

	(void)signal;
	/* only that one: the other children are waited for by who started them */
	if (server->greeter_pid > 0 && waitpid(server->greeter_pid, &status, WNOHANG) == server->greeter_pid) {
		server->greeter_pid = 0;
		wlr_log(WLR_INFO, "the login screen ended: Waymaker too");
		wl_display_terminate(server->display);
	}
	return 0;
}

static void greeter_start(struct wm_server *server, const char *command)
{
	pid_t pid = fork();

	if (pid == 0) {
		unblock_signals();
		child_close_fds(-1);
		execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
		_exit(127);
	}
	if (pid < 0) {
		wlr_log(WLR_ERROR, "the login screen: fork failed");
		wl_display_terminate(server->display);
		return;
	}
	server->greeter_pid = pid;
}

static bool started_here(pid_t sid)
{
	int i, n = nsessions < MAX_SESSIONS ? nsessions : MAX_SESSIONS;

	for (i = 0; i < n; i++)
		if (sessions[i] == sid)
			return true;
	return false;
}

/* WAYLAND_DISPLAY=ours among the NUL separated strings of /proc/PID/environ */
static bool on_our_display(const char *pid, const char *want)
{
	char path[300], buf[65536];
	FILE *f;
	size_t n, i = 0;
	bool found = false;

	snprintf(path, sizeof(path), "/proc/%s/environ", pid);
	f = fopen(path, "rb");
	if (f == NULL)
		return false;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	while (i < n && !found) {
		found = strcmp(buf + i, want) == 0;
		i += strlen(buf + i) + 1;
	}
	return found;
}

/*
 * Waymaker quits: what it started and is still running goes too (the
 * helpers of Electron programs, VS Code, Podman Desktop, outlive the
 * display otherwise). Only processes of a session started here that are
 * on our display: a pid used again by another program is left alone.
 */
static void end_sessions(void)
{
	const char *display = getenv("WAYLAND_DISPLAY");
	char want[256];
	DIR *proc;
	struct dirent *e;

	if (display == NULL || nsessions == 0 || (proc = opendir("/proc")) == NULL)
		return;
	snprintf(want, sizeof(want), "WAYLAND_DISPLAY=%s", display);
	while ((e = readdir(proc)) != NULL) {
		char path[300], stat[1024], *close;
		FILE *f;
		long sid = 0;
		size_t n;

		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
		if ((f = fopen(path, "r")) == NULL)
			continue;
		n = fread(stat, 1, sizeof(stat) - 1, f);
		fclose(f);
		stat[n] = 0;
		/* pid (comm) state ppid pgrp session: after the last ')' */
		close = strrchr(stat, ')');
		if (close == NULL || sscanf(close + 1, " %*c %*d %*d %ld", &sid) != 1)
			continue;
		if (started_here((pid_t)sid) && on_our_display(e->d_name, want))
			kill((pid_t)atol(e->d_name), SIGTERM);
	}
	closedir(proc);
}

/*
 * autostart and exitscript in $XDG_CONFIG_HOME/waymaker, as Window Maker's
 * ~/GNUstep/Library/WindowMaker/autostart and exitscript: programs (shell
 * scripts, usually), run when they are executable. autostart once Waymaker
 * is up, inside its session (WAYLAND_DISPLAY is Waymaker's); exitscript when
 * it quits, its clients still there, Waymaker serving them while it waits
 * for the script, at most EXIT_SCRIPT_WAIT seconds.
 */
#define EXIT_SCRIPT_WAIT 10

static bool session_script(const char *name, char *path, size_t size)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");

	if (xdg && *xdg)
		snprintf(path, size, "%s/waymaker/%s", xdg, name);
	else
		snprintf(path, size, "%s/.config/waymaker/%s", home ? home : ".", name);
	return access(path, X_OK) == 0;
}

/* the script in a session of its own; waited for (exitscript) or not (autostart) */
static pid_t run_script(const char *path, bool detached)
{
	pid_t pid = fork();

	if (pid == 0) {
		setsid();
		unblock_signals();
		/* detached: twice, as spawn(), so it is not our child (no zombies) */
		if (detached && fork() != 0)
			_exit(0);
		child_close_fds(-1);
		execl(path, path, (char *)NULL);
		_exit(127);
	}
	if (pid > 0 && detached)
		waitpid(pid, NULL, 0);
	return pid;
}

static void autostart(void)
{
	char path[1024];
	pid_t sid;

	if (!session_script("autostart", path, sizeof(path)))
		return;
	wlr_log(WLR_INFO, "running %s", path);
	/* what it starts is in its session: ended with the others at the exit */
	sid = run_script(path, true);
	if (sid > 0)
		sessions[nsessions++ % MAX_SESSIONS] = sid;
}

static void exitscript(struct wl_display *display)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	char path[1024];
	pid_t pid;
	int waited;

	if (!session_script("exitscript", path, sizeof(path)))
		return;
	wlr_log(WLR_INFO, "running %s", path);
	if ((pid = run_script(path, false)) <= 0)
		return;
	for (waited = 0; waited < EXIT_SCRIPT_WAIT * 10; waited++) {
		if (waitpid(pid, NULL, WNOHANG) == pid)
			return;
		wl_display_flush_clients(display);
		wl_event_loop_dispatch(loop, 100);
	}
	wlr_log(WLR_ERROR, "%s still running after %d s: left behind", path, EXIT_SCRIPT_WAIT);
}

/*
 * A D-Bus session bus of our own for everything that runs inside. On the
 * desktop's bus, single instance programs (Firefox, Nautilus, the GNOME
 * applications: GApplication) find the copy already running there and
 * open their window on the host desktop instead of inside Waymaker. The
 * daemon starts after WAYLAND_DISPLAY points at us, so the services it
 * activates come up inside too. Returns its pid, or 0.
 */
static pid_t start_session_bus(void)
{
	sigset_t none, old;
	FILE *p;

	/* the daemon must not start with our blocked signals (it would ignore SIGTERM) */
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, &old);
	p = popen("dbus-daemon --session --fork --print-address=1 --print-pid=1 2>/dev/null", "r");
	sigprocmask(SIG_SETMASK, &old, NULL);
	char address[512], pid[32];

	if (p == NULL)
		return 0;
	if (fgets(address, sizeof(address), p) == NULL || fgets(pid, sizeof(pid), p) == NULL) {
		pclose(p);
		wlr_log(WLR_ERROR, "no D-Bus session bus of our own (dbus-daemon): programs share the desktop's");
		return 0;
	}
	pclose(p);
	address[strcspn(address, "\n")] = 0;
	setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
	wlr_log(WLR_INFO, "D-Bus session bus of Waymaker: %s", address);
	return (pid_t)atol(pid);
}

/*
 * The session's bus already there: the environment's, or the user's bus of
 * systemd ($XDG_RUNTIME_DIR/bus). Without one (FreeBSD, Linux without
 * systemd) each program would start a bus of its own (dbus-launch
 * --autolaunch) with its own services: a keyring for each, its unlock
 * asked once per program.
 */
static bool session_bus_present(void)
{
	const char *env = getenv("DBUS_SESSION_BUS_ADDRESS"), *run = getenv("XDG_RUNTIME_DIR");
	char path[1024];

	if (env && *env)
		return true;
	return run && *run && snprintf(path, sizeof(path), "%s/bus", run) < (int)sizeof(path) &&
	       access(path, F_OK) == 0;
}

/*
 * Waymaker as the session (not nested): the services the session's bus
 * and systemd start (the portals: the file chooser a browser opens to send
 * a file, screenshots...) are told this display and this desktop, as a
 * login into another desktop left them its own. The portals already
 * running since then are started again: they read the desktop once, and
 * another desktop's portal, without that desktop's shell, opens nothing.
 * waymaker-portals.conf (data/xdg-desktop-portal) says which ones serve
 * Waymaker.
 *
 * One at a time: systemctl refuses the whole list when one of them is not
 * installed (xdg-desktop-portal-wlr often is not), and then none restarts,
 * the portal left asking the last desktop's for the file chooser, which
 * opens nothing.
 * The backends first (a failed one, its display gone with the last session,
 * may be started again), the portal last: it reads the desktop when it starts.
 */
static void share_environment(void)
{
	spawn("dbus-update-activation-environment --systemd WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE "
	      "XCURSOR_THEME XCURSOR_SIZE 2>/dev/null || systemctl --user import-environment WAYLAND_DISPLAY DISPLAY "
	      "XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XCURSOR_THEME XCURSOR_SIZE 2>/dev/null; "
	      "for u in xdg-desktop-portal-gtk xdg-desktop-portal-gnome xdg-desktop-portal-wlr xdg-desktop-portal; do "
	      "systemctl --user reset-failed $u.service 2>/dev/null; "
	      "systemctl --user try-restart $u.service 2>/dev/null; done");
}

/* the program of that name in PATH, or NULL */
char *find_in_path(const char *name)
{
	const char *path = getenv("PATH");
	char buf[4096];

	while (path && *path) {
		size_t n = strcspn(path, ":");

		if (n > 0 && n + strlen(name) + 2 < sizeof(buf)) {
			memcpy(buf, path, n);
			buf[n] = '/';
			strcpy(buf + n + 1, name);
			if (access(buf, X_OK) == 0)
				return strdup(buf);
		}
		path += n + (path[n] == ':');
	}
	return NULL;
}

/*
 * The session's polkit authentication agent (wmpolkit): without one, what
 * needs an administrator's permission (a new account in WPrefs, pkexec, a
 * disk) is refused at once ("Authentication is required"), nobody asked
 * for the password. Waymaker runs no /etc/xdg/autostart entries, so it is
 * started here. Nested, the desktop outside has its own agent. Another
 * agent already registered for this session (its systemd unit): wmpolkit
 * is refused by polkit and ends.
 */
static void polkit_agent_start(void)
{
	char *agent = find_in_path("wmpolkit");

	if (agent == NULL) {
		wlr_log(WLR_INFO, "wmpolkit not found: no authentication agent");
		return;
	}
	spawn(agent);
	free(agent);
}

/*
 * The session's keyring (wmsecrets): keeps the passwords the programs ask
 * to keep (the freedesktop Secret Service). Through wdm it was opened by
 * the login's password before the session (wmsecrets --login): this one
 * hands it the session and ends; else it is the keyring itself. Another
 * keyring holding the name (its systemd unit, another program): it ends.
 */
static void keyring_start(void)
{
	char *keyring = find_in_path("wmsecrets");

	if (keyring == NULL) {
		wlr_log(WLR_INFO, "wmsecrets not found: no keyring");
		return;
	}
	spawn(keyring);
	free(keyring);
}

/*
 * Programs that keep one copy per user profile: two copies cannot share
 * it, and the one already open on the desktop has it locked (Firefox), or
 * hands every new window to it (Electron and Chromium programs: VS Code,
 * Podman Desktop... their windows would open on the desktop outside, or
 * not at all). Inside a nested Waymaker these names start the real program
 * with a profile of its own (/waymaker/NAME), as a
 * separate instance, so it opens inside: small launchers in a directory
 * put first in PATH (and used for .desktop files naming the full path).
 */
static const struct {
	const char *name, *options;	/* %s: the profile directory */
} profiled[] = {
	{ "firefox", "--new-instance --profile '%s'" },
	{ "firefox-developer-edition", "--new-instance --profile '%s'" },
	{ "librewolf", "--new-instance --profile '%s'" },
	{ "thunderbird", "--new-instance --profile '%s'" },
	{ "code", "--user-data-dir='%s'" },
	{ "code-oss", "--user-data-dir='%s'" },
	{ "codium", "--user-data-dir='%s'" },
	{ "cursor", "--user-data-dir='%s'" },
	{ "podman-desktop", "--user-data-dir='%s'" },
	{ "obsidian", "--user-data-dir='%s'" },
	{ "slack", "--user-data-dir='%s'" },
	{ "discord", "--user-data-dir='%s'" },
	{ "signal-desktop", "--user-data-dir='%s'" },
	{ "chromium", "--user-data-dir='%s'" },
	{ "google-chrome", "--user-data-dir='%s'" },
	{ "google-chrome-stable", "--user-data-dir='%s'" },
	{ "brave", "--user-data-dir='%s'" },
	{ "brave-browser", "--user-data-dir='%s'" },
	{ "microsoft-edge", "--user-data-dir='%s'" },
	{ "vivaldi", "--user-data-dir='%s'" },
};

static char *profile_launchers(void)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR"), *home = getenv("HOME");
	const char *state = getenv("XDG_STATE_HOME");
	char dir[1024], file[1200], stateDir[1024];
	size_t i;
	int made = 0;

	if (runtime == NULL || home == NULL)
		return NULL;
	if (state && *state)
		snprintf(stateDir, sizeof(stateDir), "%s/waymaker", state);
	else
		snprintf(stateDir, sizeof(stateDir), "%s/.local/state/waymaker", home);
	snprintf(dir, sizeof(dir), "%s/waymaker-%ld", runtime, (long)getpid());
	if (mkdir(dir, 0700) != 0)
		return NULL;
	for (i = 0; i < sizeof(profiled) / sizeof(profiled[0]); i++) {
		char *real = find_in_path(profiled[i].name), profile[1200], options[2600];
		FILE *fp;

		if (real == NULL)
			continue;
		snprintf(file, sizeof(file), "%s/%s", dir, profiled[i].name);
		snprintf(profile, sizeof(profile), "%s/%s", stateDir, profiled[i].name);
		snprintf(options, sizeof(options), profiled[i].options, profile);
		fp = fopen(file, "w");
		if (fp) {
			fprintf(fp, "#!/bin/sh\n"
				"# %s inside Waymaker: its own profile, a separate instance\n"
				"mkdir -p '%s'\n"
				"exec '%s' %s \"$@\"\n",
				profiled[i].name, profile, real, options);
			fclose(fp);
			chmod(file, 0755);
			made++;
		}
		free(real);
	}
	if (made == 0) {
		rmdir(dir);
		return NULL;
	}
	{
		const char *old = getenv("PATH");
		size_t n = strlen(dir) + (old ? strlen(old) : 0) + 2;
		char *path = malloc(n);

		if (path) {
			snprintf(path, n, "%s:%s", dir, old ? old : "");
			setenv("PATH", path, 1);
			free(path);
		}
	}
	return strdup(dir);
}

/* the launchers go with us */
static void remove_launchers(char *dir)
{
	char file[1200];
	size_t i;

	if (dir == NULL)
		return;
	for (i = 0; i < sizeof(profiled) / sizeof(profiled[0]); i++) {
		snprintf(file, sizeof(file), "%s/%s", dir, profiled[i].name);
		unlink(file);
	}
	rmdir(dir);
	free(dir);
}

/* SIGTERM, SIGINT (Ctrl+C in the terminal of make run), SIGHUP: a normal exit,
 * so the bus and the launchers of the programs inside go with us */
static int quit_signal(int signal, void *data)
{
	(void)signal;
	wl_display_terminate(data);
	return 0;
}

/* nested, the host compositor closed our connection: its backend is gone, quit */
static void backend_destroyed(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, backend_destroy);

	(void)data;
	/* wlroots wants every listener of the backend gone with it */
	wl_list_remove(&server->backend_destroy.link);
	wl_list_remove(&server->new_output.link);
	wl_list_remove(&server->new_input.link);
	server->backend = NULL;
	wl_display_terminate(server->display);
}

/*
 * The seat lost: seatd hung up (it ended, the logout took the seat back)
 * and wlroots destroyed the session on its own, the DRM and libinput
 * backends with it. The session is ours (wlr_backend_autocreate hands it
 * over): every listener of it gone first, as wlroots asserts, then quit.
 */
static void session_destroyed(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, session_destroy);

	(void)data;
	wl_list_remove(&server->session_destroy.link);
	output_finish();	/* its listener of the terminal shown */
	server->session = NULL;
	wl_display_terminate(server->display);
}

static void usage(FILE *out)
{
	fputs("usage: waymaker [options]\n"
	      "  --nested            run as a window of the current desktop (automatic when\n"
	      "                      WAYLAND_DISPLAY or DISPLAY is set)\n"
	      "  --size WxH          size of the nested window (default 1280x800)\n"
	      "  --outputs N         nested windows, to test several monitors\n"
	      "  --mod alt|super     modifier of the key bindings (alt)\n"
	      "  -s, --startup CMD   run CMD inside Waymaker once it is up (repeatable)\n"
	      "  --terminal CMD      the terminal of Mod+Return (default: the one chosen in WPrefs, wterm)\n"
	      "  --greeter CMD       the compositor of a login screen (wdm): CMD its one\n"
	      "                      program, fullscreen; no Dock, Clip, menus or key\n"
	      "                      bindings, nothing of a session; ends when CMD ends\n"
	      "  --screenshot FILE   off screen: draw, save a PNG after --screenshot-delay MS\n"
	      "                      (default 1500) and quit (tests)\n"
	      "  --script FILE       off screen, driven by a script of input events,\n"
	      "                      programs and screenshots (see src/script.c; - is stdin)\n"
	      "  --shared-dbus       nested: keep the desktop's D-Bus session bus (by default\n"
	      "                      programs inside get their own, so single instance ones\n"
	      "                      such as Firefox and GNOME applications open inside)\n"
	      "  --debug             wlroots debug log (also WAYMAKER_DEBUG=1)\n"
	      "  --reload            tell the Waymaker of this session to read the\n"
	      "                      preferences, the style and the menu again, and to open\n"
	      "                      again the dockapps whose program was replaced\n"
	      "  --restart           tell it to restart with the waymaker installed now\n"
	      "                      (after make install; the open programs close)\n"
	      "  --keyboard          show the virtual keyboard of this session, or hide it\n"
	      "  --root-menu         open the main menu of this session (beside the Dock's\n"
	      "                      main tile when the pointer is on it), or close it\n"
	      "  -h, --help\n"
	      "\n"
	      "keys: Mod+Return terminal, Alt+Tab or Mod+Tab the switch panel (Shift+Tab back,\n"
	      "      Escape cancels), Mod+Shift+Q close,\n"
	      "      Mod+Shift+E quit; Mod+button 1 drag moves, Mod+button 3 drag resizes;\n"
	      "      on a TTY Control+Alt+F1 ... F12 another virtual terminal\n", out);
}

/*
 * The applications menu of the session (the Desktop Menu Specification):
 * XDG_MENU_PREFIX=waymaker- when waymaker-applications.menu is installed,
 * so that Waymaker, WPrefs, alacarte and menulibre read and edit the same
 * menu. A prefix the user set stays.
 */
static void menu_prefix(void)
{
	const char *dirs = getenv("XDG_CONFIG_DIRS"), *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char path[1024], *copy, *dir, *save = NULL;
	bool found;

	if (getenv("XDG_MENU_PREFIX"))
		return;
	if (cfg && *cfg)
		snprintf(path, sizeof(path), "%s/menus/waymaker-applications.menu", cfg);
	else
		snprintf(path, sizeof(path), "%s/.config/menus/waymaker-applications.menu", home ? home : "");
	found = access(path, R_OK) == 0;
	copy = strdup(dirs && *dirs ? dirs : "/etc/xdg");
	for (dir = copy ? strtok_r(copy, ":", &save) : NULL; dir && !found; dir = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof(path), "%s/menus/waymaker-applications.menu", dir);
		found = access(path, R_OK) == 0;
	}
	free(copy);
	if (found)
		setenv("XDG_MENU_PREFIX", "waymaker-", 1);
}

/*
 * The Qt platform theme of the programs inside: KDE's when it is installed,
 * else gtk3. KDE's takes the whole palette from the color scheme of
 * kdeglobals, which WPrefs chooses as the theme, and changes the running
 * programs with it; gtk3 makes a palette of its own from the GTK theme,
 * light with many dark themes, so Dolphin and the other KDE programs drew
 * dark names on the dark background of their color scheme.
 *
 * No directory is named here: those of QT_PLUGIN_PATH, then the qt6/plugins
 * beside the libraries loaded; in their platformthemes a plugin whose name
 * starts with "kde" (any case) is KDE's.
 */
static int has_kde_platform_theme(const char *plugins)
{
	char path[4096];
	DIR *d;
	struct dirent *e;
	int found = 0;

	snprintf(path, sizeof(path), "%s/platformthemes", plugins);
	d = opendir(path);
	if (!d)
		return 0;
	while (!found && (e = readdir(d)))
		found = strncasecmp(e->d_name, "kde", 3) == 0 && strstr(e->d_name, ".so") != NULL;
	closedir(d);
	return found;
}

/*
 * Qt's plugins beside the system's libraries: the directories of the
 * libraries this process has loaded (from the kernel, /proc/self/maps),
 * each with qt6/plugins under it, as Qt is installed (/usr/lib,
 * /usr/lib64, /usr/lib/<triplet>, /usr/local/lib...). No program run.
 */
static int qt_plugins_beside_libraries(void)
{
	FILE *f = fopen("/proc/self/maps", "r");
	char line[4096], seen[16][1024], dir[1024 + 16];
	int nseen = 0, found = 0, i;

	if (!f)
		return 0;
	while (!found && fgets(line, sizeof(line), f)) {
		char *path = strchr(line, '/'), *slash;

		if (!path)
			continue;
		path[strcspn(path, "\n")] = 0;
		if (!strstr(path, ".so") || !(slash = strrchr(path, '/')) || slash - path >= 1024)
			continue;
		*slash = 0;
		for (i = 0; i < nseen && strcmp(seen[i], path) != 0; i++)
			;
		if (i < nseen)
			continue;
		if (nseen < 16)
			snprintf(seen[nseen++], sizeof(seen[0]), "%s", path);
		snprintf(dir, sizeof(dir), "%s/qt6/plugins", path);
		found = has_kde_platform_theme(dir);
	}
	fclose(f);
	return found;
}

static const char *qt_platform_theme(void)
{
	const char *env = getenv("QT_PLUGIN_PATH");
	int found = 0;

	if (env && *env) {
		char *list = strdup(env), *p, *next;

		for (p = list; p && *p && !found; p = next) {
			next = strchr(p, ':');
			if (next)
				*next++ = 0;
			found = has_kde_platform_theme(p);
		}
		free(list);
	}
	if (!found)
		found = qt_plugins_beside_libraries();
	return found ? "kde" : "gtk3";
}

extern const WMCatalog WaymakerCatalogs[];

/*
 * The folders of the person (Documents, Downloads...): wmfiles makes them
 * the first time, and asks whether to rename them when the language is
 * another; it ends at once when there is nothing to do. Only in a session
 * of its own: nested or driven by a script, they are another desktop's.
 */
static bool userFolders;

void user_folders_check(void)
{
	char *wmfiles = userFolders ? find_in_path("wmfiles") : NULL;

	if (wmfiles)
		spawn("wmfiles --user-folders");
	free(wmfiles);
}

int main(int argc, char **argv)
{
	struct wm_server server;
	const char *startup[MAX_STARTUP];
	int nstartup = 0, i, outputs = 1;
	bool debug = getenv("WAYMAKER_DEBUG") != NULL, nested = false, shared_bus = false;
	pid_t bus = 0;
	char *launchers = NULL;
	const char *mod = NULL, *socket, *script = NULL, *greeter = NULL;

	WMAddCatalogs(WaymakerCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--reload") == 0)
			return control(SIGUSR1, "reloading");
		if (strcmp(argv[i], "--restart") == 0)
			return control(SIGUSR2, "restarting");
		if (strcmp(argv[i], "--keyboard") == 0)
			return control(SIGRTMIN + 1, "virtual keyboard shown or hidden");
		if (strcmp(argv[i], "--root-menu") == 0)
			return control(SIGRTMIN + 2, "main menu opened or closed");
	}
	save_start_env();
	memset(&server, 0, sizeof(server));
	server.output_width = 1280;
	server.output_height = 800;
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];

		if (strcmp(a, "--nested") == 0) {
			nested = true;
		} else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
			if (sscanf(argv[++i], "%dx%d", &server.output_width, &server.output_height) != 2) {
				fprintf(stderr, "waymaker: bad size %s\n", argv[i]);
				return 2;
			}
		} else if (strcmp(a, "--outputs") == 0 && i + 1 < argc) {
			outputs = atoi(argv[++i]);
		} else if (strcmp(a, "--mod") == 0 && i + 1 < argc) {
			mod = argv[++i];
		} else if ((strcmp(a, "-s") == 0 || strcmp(a, "--startup") == 0) && i + 1 < argc) {
			if (nstartup < MAX_STARTUP)
				startup[nstartup++] = argv[++i];
		} else if (strcmp(a, "--terminal") == 0 && i + 1 < argc) {
			server.terminal = argv[++i];
		} else if (strcmp(a, "--greeter") == 0 && i + 1 < argc) {
			greeter = argv[++i];
		} else if (strcmp(a, "--screenshot") == 0 && i + 1 < argc) {
			server.screenshot = argv[++i];
		} else if (strcmp(a, "--screenshot-delay") == 0 && i + 1 < argc) {
			server.screenshot_delay = atoi(argv[++i]);
		} else if (strcmp(a, "--script") == 0 && i + 1 < argc) {
			script = argv[++i];
		} else if (strcmp(a, "--shared-dbus") == 0) {
			shared_bus = true;
		} else if (strcmp(a, "--debug") == 0) {
			debug = true;
		} else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			usage(stdout);
			return 0;
		} else {
			fprintf(stderr, "waymaker: unknown option %s\n", a);
			usage(stderr);
			return 2;
		}
	}
	wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);
	report_crashes();
	server.greeter = greeter != NULL;
	if (server.greeter)
		defaults_greeter();	/* before anything reads a preference */
	clock_gettime(CLOCK_MONOTONIC, &server.started);
	if (script && !script_load(&server, script))
		return 2;
	if (server.screenshot || script) {
		/* off screen: the headless backend, a renderer whose buffers can be read */
		setenv("WLR_BACKENDS", "headless", 1);
		if (outputs > 1) {
			char n[16];

			snprintf(n, sizeof(n), "%d", outputs);
			setenv("WLR_HEADLESS_OUTPUTS", n, 1);	/* --outputs off screen too: several monitors in tests */
		}
		/* pixman by default: buffers in memory, the same pixels everywhere;
		 * WLR_RENDERER=gles2 or vulkan to test clients that render on the GPU */
		setenv("WLR_RENDERER", "pixman", 0);
		setenv("WLR_LIBINPUT_NO_DEVICES", "1", 1);
		unsetenv("WAYLAND_DISPLAY");
		unsetenv("DISPLAY");
		if (server.screenshot && server.screenshot_delay <= 0)
			server.screenshot_delay = 1500;
	}
	signal(SIGPIPE, SIG_IGN);

	/* nested inside another desktop: its WAYLAND_DISPLAY or DISPLAY picks the backend */
	server.nested = nested || getenv("WAYLAND_DISPLAY") || getenv("DISPLAY");
	if (server.nested && outputs > 1) {
		char n[16];

		snprintf(n, sizeof(n), "%d", outputs);
		setenv("WLR_WL_OUTPUTS", n, 1);
		setenv("WLR_X11_OUTPUTS", n, 1);
	}
	server.modifier = mod && strcmp(mod, "super") == 0 ? WLR_MODIFIER_LOGO : WLR_MODIFIER_ALT;
	server.session_modifier = server.modifier;

	server.display = wl_display_create();
	{
		struct wl_event_loop *loop = wl_display_get_event_loop(server.display);

		wl_event_loop_add_signal(loop, SIGTERM, quit_signal, server.display);
		wl_event_loop_add_signal(loop, SIGINT, quit_signal, server.display);
		wl_event_loop_add_signal(loop, SIGHUP, quit_signal, server.display);
		wl_event_loop_add_signal(loop, SIGUSR1, reload_signal, NULL);
		wl_event_loop_add_signal(loop, SIGRTMIN + 1, keyboard_signal, NULL);
		wl_event_loop_add_signal(loop, SIGRTMIN + 2, root_menu_signal, &server);
		wl_event_loop_add_signal(loop, SIGUSR2, restart_signal, server.display);
		if (server.greeter)
			wl_event_loop_add_signal(loop, SIGCHLD, greeter_exited, &server);
	}
	server.backend = wlr_backend_autocreate(wl_display_get_event_loop(server.display), &server.session);
	if (server.backend == NULL) {
		wlr_log(WLR_ERROR, "no backend: neither nested nor on a TTY");
		return 1;
	}
	server.backend_destroy.notify = backend_destroyed;
	wl_signal_add(&server.backend->events.destroy, &server.backend_destroy);
	if (server.session) {
		server.session_destroy.notify = session_destroyed;
		wl_signal_add(&server.session->events.destroy, &server.session_destroy);
	}
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (server.renderer == NULL) {
		wlr_log(WLR_ERROR, "no renderer");
		return 1;
	}
	wlr_renderer_init_wl_display(server.renderer, server.display);
	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	if (server.allocator == NULL) {
		wlr_log(WLR_ERROR, "no allocator");
		return 1;
	}
	server.compositor = wlr_compositor_create(server.display, 6, server.renderer);
	wlr_subcompositor_create(server.display);
	wlr_data_device_manager_create(server.display);
	wlr_primary_selection_v1_device_manager_create(server.display);
	wlr_viewporter_create(server.display);
	wlr_fractional_scale_manager_v1_create(server.display, 1);
	wlr_presentation_create(server.display, server.backend, 2);
	{
		/* a window of one client over a window of another: the file chooser
		 * the portal shows, as the dialog of the browser that asked for it */
		struct wlr_xdg_foreign_registry *foreign = wlr_xdg_foreign_registry_create(server.display);

		if (foreign) {
			wlr_xdg_foreign_v2_create(server.display, foreign);
			wlr_xdg_foreign_v1_create(server.display, foreign);
		}
	}
	/* dialogs said to be modal (xdg-dialog): one without its window, an
	 * authentication asked by another program, opens over the middle of
	 * the screen (view.c, place) */
	wlr_xdg_wm_dialog_v1_create(server.display, 1);
	/* screenshots and screen recording: grim, wf-recorder, OBS (through the portal); never of a login screen */
	if (!server.greeter) {
		wlr_screencopy_manager_v1_create(server.display);
		wlr_ext_image_copy_capture_manager_v1_create(server.display, 1);
		wlr_ext_output_image_capture_source_manager_v1_create(server.display, 1);
	}
	/*
	 * The clipboard for programs without a window (wmclip, wl-copy,
	 * clipboard managers): without it they open one for a moment to be
	 * given the focus, and its icon comes and goes in the Dock. Never
	 * under a login screen.
	 */
	if (!server.greeter) {
		wlr_ext_data_control_manager_v1_create(server.display, 1);
		wlr_data_control_manager_v1_create(server.display);
	}

	server.output_layout = wlr_output_layout_create(server.display);
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);
	/* the logical layout of the outputs: grim, slurp, waybar */
	wlr_xdg_output_manager_v1_create(server.display, server.output_layout);
	displays_init(&server);
	{
		/* WorkspaceBack of Window Maker: (solid, "rgb:50/50/75"); under a login screen black */
		const float back[4] = { 0x50 / 255.0f, 0x50 / 255.0f, 0x75 / 255.0f, 1.0f };
		const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

		server.background = wlr_scene_rect_create(&server.scene->tree, 0, 0, server.greeter ? black : back);
	}
	server.backdrop = wlr_scene_tree_create(&server.scene->tree);
	server.layers[0] = wlr_scene_tree_create(&server.scene->tree);	/* layer-shell background */
	server.layers[1] = wlr_scene_tree_create(&server.scene->tree);	/* layer-shell bottom */
	server.windows_bottom = wlr_scene_tree_create(&server.scene->tree);
	server.icons = wlr_scene_tree_create(&server.scene->tree);
	server.menus_low = wlr_scene_tree_create(&server.scene->tree);
	server.windows = wlr_scene_tree_create(&server.scene->tree);
	server.windows_top = wlr_scene_tree_create(&server.scene->tree);
	server.dock = wlr_scene_tree_create(&server.scene->tree);
	server.layers[2] = wlr_scene_tree_create(&server.scene->tree);	/* layer-shell top */
	server.fullscreen = wlr_scene_tree_create(&server.scene->tree);
	server.unmanaged = wlr_scene_tree_create(&server.scene->tree);	/* X11 menus over their windows */
	server.menus = wlr_scene_tree_create(&server.scene->tree);
	server.overlay = wlr_scene_tree_create(&server.scene->tree);
	server.layers[3] = wlr_scene_tree_create(&server.scene->tree);	/* layer-shell overlay */
	layer_init(&server);	/* its popups over the overlay layer */
	if (!server.greeter && !server.screenshot && !script)
		newuser_init();	/* before the theme is read */
	frame_init(&server);
	frame_set_app_icon();
	output_init(&server);
	view_init(&server);
	frame_decoration_init(&server);
	view_activation_init(&server);
	/* the programs libwings starts here (the Dock, the menus) get a token of ours too */
	WMSetLaunchTokenProvider(launch_token, NULL);
	input_init(&server);
	constraint_init(&server);	/* after the seat (input_init) */
	defaults_init(&server);
	touch_init(&server);	/* touchscreens and the touchpad's gestures (after the cursor) */
	osk_init(&server);	/* the virtual keyboard (after the seat and the preferences) */
	imrelay_init(&server);	/* input methods for the text fields osk.c keeps */
	input_apply_mouse(&server);	/* ModifierKey from the start */
	workspace_init(&server);
	winmenu_init(&server);
	rootmenu_init(&server);
	powerkey_apply(&server);	/* the power button, once the session's seat is known */
	mediakeys_init(&server);	/* the brightness jobs, before idle.c dims the screen */
	idle_init(&server);	/* the screen off and the computer suspended when nobody uses it */
	lid_apply(&server);	/* the lid: ours or the system's */
	tile_size_update();
	dock_init(&server);
	preferences_init(&server);
	effects_init(&server);
	shake_init(&server);	/* the pointer enlarged by shaking it (after the preferences) */
	reopen_init(&server);
	iconmgr_init(&server);
	toplevelsession_init(&server);	/* xdg-session-management: the windows of a program as it left them */
	iconmgr_pointer_init(&server);
	clip_init(&server);
	/* the backend's start may already give the pointer and the keys (libinput): what they ask is there */
	notify_init(&server);
	shot_init(&server);
	if (server.greeter) {
		/* nothing of a desktop shows under the login screen, whatever is left of them */
		wlr_scene_node_set_enabled(&server.dock->node, false);
		wlr_scene_node_set_enabled(&server.icons->node, false);
		wlr_scene_node_set_enabled(&server.menus_low->node, false);
	}
	frame_apply_fonts(&server);	/* WindowTitleFont from the start */
	menus_apply_fonts();	/* MenuTitleFont, MenuTextFont: every menu from the start, not once the root menu opens */

	socket = wl_display_add_socket_auto(server.display);
	displays_set_socket(socket);
	if (socket == NULL) {
		wlr_log(WLR_ERROR, "no Wayland socket");
		return 1;
	}
	if (!wlr_backend_start(server.backend)) {
		wlr_log(WLR_ERROR, "the backend did not start");
		return 1;
	}
	output_startup_done(&server);
	nested_init(&server);
	if (!server.greeter) {
		menu_prefix();	/* before the menus are made: the applications menu of the session */
		rootmenu_restore(&server);
		winlist_restore(&server);
	}
	/* what runs inside talks to us */
	setenv("WAYLAND_DISPLAY", socket, 1);
	if (!script && !server.screenshot && !server.greeter)
		write_pid(socket);	/* waymaker --reload, --restart */
	unsetenv("DISPLAY");
	if (!server.greeter)
		xwayland_init(&server);	/* DISPLAY ours: X11 programs (Steam, games, Wine) */
	setenv("XDG_SESSION_TYPE", "wayland", 1);
	{
		/*
		 * Qt programs in the colors WPrefs sets, light or dark. A platform
		 * theme already in the environment is the user's choice, unless a
		 * Waymaker it runs in put it there (make run inside a session,
		 * --restart): that one is chosen again, as this Waymaker would.
		 */
		const char *desktop = getenv("XDG_CURRENT_DESKTOP");
		int inherited = desktop && strcmp(desktop, "Waymaker") == 0;

		setenv("QT_QPA_PLATFORMTHEME", qt_platform_theme(), inherited);
	}
	setenv("XDG_CURRENT_DESKTOP", "Waymaker", 1);
	/* Electron programs on Wayland without flags of their own (VS Code, Podman Desktop...) */
	setenv("ELECTRON_OZONE_PLATFORM_HINT", "auto", 0);
	/* the settings of our own backend (off screen modes) are not for the programs inside */
	unsetenv("WLR_BACKENDS");
	unsetenv("WLR_RENDERER");
	unsetenv("WLR_LIBINPUT_NO_DEVICES");
	/* what the launcher of the host left for its own windows */
	unsetenv("XDG_ACTIVATION_TOKEN");
	unsetenv("DESKTOP_STARTUP_ID");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("GDK_BACKEND");
	if ((server.nested || server.screenshot || script) && !shared_bus)
		bus = start_session_bus();
	else if (!server.nested && !server.screenshot && !script && !server.greeter && !session_bus_present())
		bus = start_session_bus();	/* none given to the session: ours, shared by everything inside */
	else if (!server.nested && !server.screenshot && !script && !server.greeter)
		share_environment();	/* the session's own bus: its services see this desktop */
	if (bus > 0) {
		/* the accessibility bus is started by systemd for the desktop's bus only */
		setenv("NO_AT_BRIDGE", "1", 1);
		setenv("GTK_A11Y", "none", 1);
	}
	screensaver_init(&server);	/* the players asking the screen on through D-Bus: on the bus decided above */
	notify_bus_init();	/* the notifications of the programs, on the same bus */
	shot_bus_init();	/* wmshot's areas and windows, on the same bus */
	if (!server.greeter && !server.screenshot && !(server.nested && shared_bus))
		filemanager_init(&server);	/* "show in folder" by wmfiles when nothing else serves it */
	sysevents_init(&server);	/* the battery, the charger, the disks: told by notify.c */
	sysbus_init(&server);	/* the network, Bluetooth and UPower on the system bus: told by notify.c */
	/* nested, or driven by a script (tests): programs with profiles never touch the user's own */
	if ((server.nested || script) && !shared_bus)
		launchers = profile_launchers();
	WMSetLauncherOverrides(launchers);	/* Exec=/usr/lib/firefox/firefox too */
	wlr_log(WLR_INFO, "Waymaker on WAYLAND_DISPLAY=%s%s, modifier %s", socket,
		server.nested ? " (nested)" : "", server.modifier == WLR_MODIFIER_ALT ? "Alt" : "Super");
	if (server.greeter) {
		/* the login screen alone: nothing of a session starts */
		greeter_start(&server, greeter);
		script_start(&server);	/* tests */
	} else {
		if (!server.nested) {
			polkit_agent_start();	/* before anything may ask for permission */
			keyring_start();	/* before anything may ask for a password kept */
		}
		for (i = 0; i < nstartup; i++)
			spawn(startup[i]);
		userFolders = !server.nested && !server.screenshot && !script;
		user_folders_check();
		if (!server.nested && !server.screenshot && !script)
			mediakeys_sound_restore();
		dock_autolaunch();
		session_restore();	/* the applications of the saved session */
		script_start(&server);
		autostart();
		sound_play("startup");
	}

	wl_display_run(server.display);
	wlr_log(WLR_INFO, "Waymaker: quitting");
	output_finish();
	if (server.greeter_pid > 0)
		kill(server.greeter_pid, SIGTERM);	/* ended from outside: the login screen with us */
	if (!restarting && !server.greeter) {
		session_save_on_exit(&server);	/* before exitscript closes anything */
		exitscript(server.display);
		sound_play("exit");
	}
	script_finish();
	constraint_finish();
	layer_finish();

	if (!server.greeter) {
		rootmenu_save(&server);
		workspace_save(&server);
	}
	toplevelsession_finish();	/* the windows' states written, before their programs go */
	wl_display_destroy_clients(server.display);
	end_sessions();
	if (bus > 0)
		kill(bus, SIGTERM);
	remove_launchers(launchers);
	/* wlroots wants every listener gone before its objects */
	if (server.backend) {
		wl_list_remove(&server.new_output.link);
		wl_list_remove(&server.new_input.link);
	}
	wl_list_remove(&server.new_inhibitor.link);
	wl_list_remove(&server.request_start_drag.link);
	wl_list_remove(&server.start_drag.link);
	xwayland_finish(&server);	/* its windows go before the scene */
	touch_finish();
	imrelay_finish();
	osk_finish();
	powerkey_finish();
	lid_finish();
	sysbus_finish();
	sysevents_finish();
	notify_finish();
	filemanager_finish();
	shot_finish();
	screensaver_finish();
	idle_finish();
	shake_finish();
	wl_list_remove(&server.cursor_motion.link);
	wl_list_remove(&server.cursor_motion_absolute.link);
	wl_list_remove(&server.cursor_button.link);
	wl_list_remove(&server.cursor_axis.link);
	wl_list_remove(&server.cursor_frame.link);
	wl_list_remove(&server.request_set_cursor.link);
	wl_list_remove(&server.request_set_shape.link);
	wl_list_remove(&server.request_set_selection.link);
	wl_list_remove(&server.request_set_primary_selection.link);
	wl_list_remove(&server.new_xdg_toplevel.link);
	wl_list_remove(&server.new_xdg_popup.link);
	wl_list_remove(&server.new_decoration.link);
	wl_list_remove(&server.new_kde_decoration.link);
	wl_list_remove(&server.request_activate.link);
	wl_list_remove(&server.set_toplevel_icon.link);
	wl_list_remove(&server.set_toplevel_tag.link);
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.cursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	if (server.backend) {
		/* NULL first: the outputs destroyed with it see it gone, as when it went on its own */
		struct wlr_backend *backend = server.backend;

		wl_list_remove(&server.backend_destroy.link);
		server.backend = NULL;
		wlr_backend_destroy(backend);
	}
	/* ours, not the backend's: after it (its devices closed), before the display (its event loop) */
	if (server.session) {
		wl_list_remove(&server.session_destroy.link);
		wlr_session_destroy(server.session);
		server.session = NULL;
	}
	wl_display_destroy(server.display);
	if (pidPath[0])
		unlink(pidPath);
	if (restarting && startEnv) {
		/* the waymaker installed now, as this one was started (PATH resolves it again) */
		environ = startEnv;
		unblock_signals();
		execvp(argv[0], argv);
		fprintf(stderr, "waymaker: restart: cannot run %s\n", argv[0]);
		return 1;
	}
	return 0;
}
