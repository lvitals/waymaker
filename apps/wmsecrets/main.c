/*
 * wmsecrets -- the keyring of Waymaker's session, on libwings
 *
 * Keeps the passwords of the programs as the freedesktop.org Secret
 * Service has it (org.freedesktop.secrets on the session bus): libsecret,
 * secret-tool, wmfiles... keep theirs here. The items are sealed in one
 * file of the person's (store.c) by a key from the keyring's password;
 * the keyring is unlocked by the login's password when the person signs
 * in through wdm, else its password is asked the first time a program
 * needs it (prompt.c).
 *
 *   wmsecrets                 run in the session (autostart, the systemd
 *                             user unit): hands the session to the login's
 *                             daemon when there is one, else is the daemon
 *   wmsecrets --login         run by wdm before the session: the password
 *                             on its input, the keyring opened with it (made
 *                             with it the first time), then waits for the
 *                             session (control.c)
 *   --keyring FILE            another file than ~/.local/share/waymaker/keyring
 *   --helper PROGRAM          the keyring's helper, the only one given sealed
 *                             items (helper.c), when not the one installed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"

#include <sodium.h>

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <unistd.h>

#define SESSION_WAIT_MS (10 * 60 * 1000)	/* the login's daemon waits this long for its session */

extern const WMCatalog WMSecretsCatalogs[];
extern WMScreen *prompt_screen;

static struct {
	Store *store;
	char *login;	/* the login's password, the keyring sealed with another one */
	int listener;
	WMHandlerID listenInput, waitTimer;
	Bool serving;
	char *helper;	/* --helper: NULL, the one installed */
} m = { .listener = -1 };

static void usage(FILE *f)
{
	fprintf(f, "usage: wmsecrets [--login] [--keyring FILE] [--helper PROGRAM]\n");
}

static void loop(void)
{
	for (;;) {
		if (prompt_screen)
			WMProcessEvents(prompt_screen, -1);
		else
			WHandleEvents(-1);
	}
}

/* the password of the login, from the input: new (locked in memory), NULL when none came */
static char *readPassword(void)
{
	char *buf = sodium_malloc(MAX_PASSWORD + 1);
	size_t have = 0;

	if (buf == NULL)
		return NULL;
	while (have < MAX_PASSWORD) {
		ssize_t n = read(STDIN_FILENO, buf + have, MAX_PASSWORD - have);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		have += (size_t)n;
	}
	buf[have] = 0;
	if (have == 0) {
		sodium_free(buf);
		return NULL;
	}
	return buf;
}

/* the session came: its bus and display taken, the service on it */
static void sessionCame(int fd, int mask, void *data)
{
	int conn = control_accept(m.listener);
	Bool ok;

	(void)fd;
	(void)mask;
	(void)data;
	if (conn < 0)
		return;
	ok = !m.serving && service_start(m.store, m.login) == 1;
	control_answer(conn, ok);
	if (m.login) {
		sodium_free(m.login);	/* given to the service, which keeps its own copy */
		m.login = NULL;
	}
	if (!ok) {
		if (!m.serving)
			exit(1);	/* another keyring holds the name: the session's wmsecrets says so */
		return;
	}
	m.serving = True;
	helper_listen(m.store, m.helper);
	if (m.waitTimer)
		WMDeleteTimerHandler(m.waitTimer);
	m.waitTimer = NULL;
	/* one session: the socket no longer needed */
	WMDeleteInputHandler(m.listenInput);
	close(m.listener);
	m.listener = -1;
	{
		char *path = control_path();

		if (path)
			unlink(path);
		wfree(path);
	}
}

static void noSession(void *data)
{
	(void)data;
	fprintf(stderr, "wmsecrets: no session came for the login's keyring; leaving\n");
	exit(0);
}

static int runLogin(void)
{
	char *password = readPassword();
	pid_t pid;
	int r;

	if (password == NULL) {
		fprintf(stderr, "wmsecrets: --login: no password on the input\n");
		return 1;
	}
	/*
	 * Listening before wdm goes on: the session's wmsecrets may start while
	 * the key is still being made (Argon2id takes seconds on a slow
	 * computer); it then waits in the socket's queue for its answer,
	 * instead of finding no daemon and serving a locked keyring itself.
	 */
	m.listener = control_listen();
	if (m.listener < 0) {
		fprintf(stderr, "wmsecrets: no control socket (XDG_RUNTIME_DIR?)\n");
		sodium_free(password);
		return 1;
	}
	/* wdm goes on at once: the daemon is a process of its own */
	pid = fork();
	if (pid < 0) {
		sodium_free(password);
		return 1;
	}
	if (pid > 0) {
		sodium_free(password);
		return 0;
	}
	setsid();
	r = store_unlock(m.store, password);
	if (r == STORE_OK) {
		sodium_free(password);
	} else {
		/* sealed with another password (the account's changed): the old one asked later, then this one */
		if (r != STORE_WRONG)
			fprintf(stderr, "wmsecrets: the keyring %s can not be read\n", m.store->path);
		m.login = password;
	}
	m.listenInput = WMAddInputHandler(m.listener, WIReadMask, sessionCame, NULL);
	m.waitTimer = WMAddTimerHandler(SESSION_WAIT_MS, noSession, NULL);
	loop();
	return 0;
}

int main(int argc, char **argv)
{
	Bool login = False;
	char *path = NULL;
	int i;

	WMInitializeApplication("wmsecrets", &argc, argv);
	WMAddCatalogs(WMSecretsCatalogs);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--login") == 0) {
			login = True;
		} else if (strcmp(argv[i], "--keyring") == 0 && i + 1 < argc) {
			path = wstrdup(argv[++i]);
		} else if (strcmp(argv[i], "--helper") == 0 && i + 1 < argc) {
			m.helper = wstrdup(argv[++i]);
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			usage(stdout);
			return 0;
		} else {
			usage(stderr);
			return 2;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	{
		/* no core dumps: the memory holds the secrets */
		struct rlimit none = { 0, 0 };

		setrlimit(RLIMIT_CORE, &none);
#ifdef __linux__
		/* nor read by another program of the person (ptrace, /proc/PID/mem): the key and the secrets are in it */
		prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	}
	if (!store_init()) {
		fprintf(stderr, "wmsecrets: libsodium could not start\n");
		return 1;
	}
	if (getenv("WMSECRETS_TEST_FAST"))	/* the tests: a cheap key */
		store_set_limits(crypto_pwhash_OPSLIMIT_MIN, crypto_pwhash_MEMLIMIT_MIN);
	if (path == NULL)
		path = store_default_path();
	m.store = store_open(path);
	wfree(path);
	if (login)
		return runLogin();
	/* the session: the login's daemon serves it when there is one */
	if (control_handoff())
		return 0;
	switch (service_start(m.store, NULL)) {
	case 1:
		break;
	case -1:
		return 0;	/* another keyring serves the session: nothing wrong, nothing to do */
	default:
		return 1;
	}
	m.serving = True;
	helper_listen(m.store, m.helper);
	loop();
	return 0;
}
