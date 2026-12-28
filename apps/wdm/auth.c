/*
 * auth.c -- PAM, opened at run time (BSD Authentication on OpenBSD)
 *
 * Nothing is linked: libpam is opened with dlopen when a worker needs it
 * (Linux-PAM, or OpenPAM on the BSDs), its types and constants those of
 * the system's <security/pam_appl.h>. The conversation goes back to the
 * greeter through the worker's callbacks: what PAM says (info, errors)
 * and what it asks (a password hidden, a name shown, a fingerprint
 * reader's "Place your finger..." as info). An expired password is
 * changed in the same conversation. Answers are wiped by PAM
 * when it frees them; ours are wiped too.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "wdm.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__OpenBSD__)

/*
 * OpenBSD has no PAM: BSD Authentication (auth_userokay, the login class's
 * style of login.conf: passwd, a token, yubikey...) checks the password.
 * The services keep their meaning: wdm-password asks it; wdm-autologin and
 * wdm-greeter only check that the account exists (the daemon allows them
 * only for the people the settings name). There are no modules to open a
 * session: setusercontext (worker.c) sets the login class.
 */
#include <bsd_auth.h>
#include <login_cap.h>
#include <pwd.h>

#define MAX_AUTH_ENV 16
#define LOGIN_PROMPT "login:"
#define PASSWORD_PROMPT "Password:"

struct WDMAuth {
	char *service, *user;
	WDMAsk *ask;
	WDMTell *tell;
	void *data;
	char *env[MAX_AUTH_ENV + 1];
	int nenv;
	char *typed;	/* the password checked: for the keyring of the session (wdm_auth_secret) */
};

int wdm_pam_available(void)
{
	return 1;
}

WDMAuth *wdm_auth_begin(const char *service, const char *user, const char *tty, WDMAsk *ask, WDMTell *tell,
			void *data)
{
	WDMAuth *auth = wmalloc(sizeof(*auth));

	(void)tty;
	auth->service = wstrdup(service);
	auth->user = user && *user ? wstrdup(user) : NULL;
	auth->ask = ask;
	auth->tell = tell;
	auth->data = data;
	return auth;
}

int wdm_auth_check(WDMAuth *auth, const char **error)
{
	struct passwd *pw;
	char *password;
	int ok;

	if (auth->user == NULL) {
		auth->user = auth->ask(auth->data, 0, LOGIN_PROMPT);
		if (auth->user == NULL) {
			*error = "cancelled";
			return 0;
		}
	}
	pw = wdm_safe_name(auth->user) ? getpwnam(auth->user) : NULL;
	/* no password for these two: the daemon allows them only to the people the settings name */
	if (strcmp(auth->service, WDM_SERVICE_AUTOLOGIN) == 0 || strcmp(auth->service, WDM_SERVICE_GREETER) == 0) {
		if (pw == NULL)
			*error = "Unknown user";
		return pw != NULL;
	}
	password = auth->ask(auth->data, 1, PASSWORD_PROMPT);
	if (password == NULL) {
		*error = "cancelled";
		return 0;
	}
	/* a name that is no account is asked its password all the same: nothing tells which */
	ok = auth_userokay(auth->user, NULL, NULL, password) != 0 && pw != NULL;
	if (ok)
		auth->typed = password;	/* kept for the keyring until the session starts */
	else {
		wdm_wipe(password);
		free(password);
	}
	if (!ok)
		*error = "Authentication failure";
	return ok;
}

const char *wdm_auth_user(WDMAuth *auth)
{
	return auth->user;
}

void wdm_auth_setenv(WDMAuth *auth, const char *name, const char *value)
{
	if (auth->nenv < MAX_AUTH_ENV)
		auth->env[auth->nenv++] = wstrprintf("%s=%s", name, value ? value : "");
}

void wdm_auth_set_tty(WDMAuth *auth, const char *tty)
{
	(void)auth;
	(void)tty;
}

int wdm_auth_open(WDMAuth *auth, const char **error)
{
	(void)auth;
	(void)error;
	return 1;
}

/* as PAM's: malloc'ed, the caller frees each and the array */
char **wdm_auth_environment(WDMAuth *auth)
{
	char **out = calloc((size_t)auth->nenv + 1, sizeof(char *));
	int i;

	for (i = 0; out && i < auth->nenv; i++)
		out[i] = strdup(auth->env[i]);
	return out;
}

void wdm_auth_close(WDMAuth *auth)
{
	(void)auth;
}

char *wdm_auth_secret(WDMAuth *auth)
{
	return auth->typed ? strdup(auth->typed) : NULL;
}

void wdm_auth_end(WDMAuth *auth)
{
	int i;

	if (auth == NULL)
		return;
	for (i = 0; i < auth->nenv; i++)
		wfree(auth->env[i]);
	if (auth->typed) {
		wdm_wipe(auth->typed);
		free(auth->typed);
	}
	wfree(auth->service);
	if (auth->user) {
		wdm_wipe(auth->user);
		free(auth->user);
	}
	wfree(auth);
}

#else	/* PAM: Linux-PAM, OpenPAM */

#include <dlfcn.h>
#include <security/pam_appl.h>

static const char *const libraries[] = { "libpam.so.0", "libpam.so.6", "libpam.so" };

static struct {
	void *lib;
	int (*start)(const char *, const char *, const struct pam_conv *, pam_handle_t **);
	int (*end)(pam_handle_t *, int);
	int (*authenticate)(pam_handle_t *, int);
	int (*acct_mgmt)(pam_handle_t *, int);
	int (*chauthtok)(pam_handle_t *, int);
	int (*setcred)(pam_handle_t *, int);
	int (*open_session)(pam_handle_t *, int);
	int (*close_session)(pam_handle_t *, int);
	int (*set_item)(pam_handle_t *, int, const void *);
	int (*get_item)(const pam_handle_t *, int, const void **);
	int (*putenv)(pam_handle_t *, const char *);
	char **(*getenvlist)(pam_handle_t *);
	const char *(*strerror)(pam_handle_t *, int);
} pam;

struct WDMAuth {
	pam_handle_t *handle;
	struct pam_conv conv;
	WDMAsk *ask;
	WDMTell *tell;
	void *data;
	int status;
	int credentials, session;
	char *typed;	/* the last hidden answer: the password when PAM keeps no PAM_AUTHTOK */
};

/* a symbol of libpam into its slot: an object pointer and a function pointer of the same size (POSIX dlsym) */
static int bind(void *slot, const char *name)
{
	void *sym = dlsym(pam.lib, name);

	if (sym == NULL)
		return 0;
	memcpy(slot, &sym, sizeof(sym));
	return 1;
}

int wdm_pam_available(void)
{
	size_t i;

	if (pam.lib)
		return 1;
	for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]) && pam.lib == NULL; i++)
		pam.lib = dlopen(libraries[i], RTLD_NOW | RTLD_LOCAL);
	if (pam.lib == NULL) {
		wdm_log("no PAM library (%s)", dlerror());
		return 0;
	}
	if (!bind(&pam.start, "pam_start") || !bind(&pam.end, "pam_end") || !bind(&pam.authenticate, "pam_authenticate") ||
	    !bind(&pam.acct_mgmt, "pam_acct_mgmt") || !bind(&pam.chauthtok, "pam_chauthtok") ||
	    !bind(&pam.setcred, "pam_setcred") || !bind(&pam.open_session, "pam_open_session") ||
	    !bind(&pam.close_session, "pam_close_session") || !bind(&pam.set_item, "pam_set_item") ||
	    !bind(&pam.get_item, "pam_get_item") || !bind(&pam.putenv, "pam_putenv") ||
	    !bind(&pam.getenvlist, "pam_getenvlist") || !bind(&pam.strerror, "pam_strerror")) {
		wdm_log("the PAM library lacks a function");
		dlclose(pam.lib);
		pam.lib = NULL;
		return 0;
	}
	return 1;
}

static void freeResponses(struct pam_response *r, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (r[i].resp) {
			wdm_wipe(r[i].resp);
			free(r[i].resp);
		}
	free(r);
}

static int converse(int n, const struct pam_message **msg, struct pam_response **resp, void *data)
{
	WDMAuth *auth = data;
	struct pam_response *r;
	int i;

	if (n <= 0 || n > PAM_MAX_NUM_MSG)
		return PAM_CONV_ERR;
	r = calloc((size_t)n, sizeof(*r));
	if (r == NULL)
		return PAM_BUF_ERR;
	for (i = 0; i < n; i++) {
		const char *text = msg[i]->msg ? msg[i]->msg : "";
		char *answer;

		switch (msg[i]->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
		case PAM_PROMPT_ECHO_ON:
			answer = auth->ask(auth->data, msg[i]->msg_style == PAM_PROMPT_ECHO_OFF, text);
			if (answer == NULL) {
				freeResponses(r, n);
				return PAM_CONV_ERR;	/* given up: Cancel */
			}
			/* PAM frees it with free(): a copy of its own */
			r[i].resp = strdup(answer);
			if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF) {
				if (auth->typed) {
					wdm_wipe(auth->typed);
					free(auth->typed);
				}
				auth->typed = strdup(answer);
			}
			wdm_wipe(answer);
			free(answer);
			if (r[i].resp == NULL) {
				freeResponses(r, n);
				return PAM_BUF_ERR;
			}
			break;
		case PAM_ERROR_MSG:
			auth->tell(auth->data, 1, text);
			break;
		case PAM_TEXT_INFO:
			auth->tell(auth->data, 0, text);
			break;
		default:
			freeResponses(r, n);
			return PAM_CONV_ERR;
		}
	}
	*resp = r;
	return PAM_SUCCESS;
}

WDMAuth *wdm_auth_begin(const char *service, const char *user, const char *tty, WDMAsk *ask, WDMTell *tell,
			void *data)
{
	WDMAuth *auth;

	if (!wdm_pam_available())
		return NULL;
	auth = wmalloc(sizeof(*auth));
	auth->ask = ask;
	auth->tell = tell;
	auth->data = data;
	auth->conv.conv = converse;
	auth->conv.appdata_ptr = auth;
	auth->status = pam.start(service, user && *user ? user : NULL, &auth->conv, &auth->handle);
	if (auth->status != PAM_SUCCESS) {
		wdm_log("pam_start(%s): %d", service, auth->status);
		wfree(auth);
		return NULL;
	}
	if (tty)
		pam.set_item(auth->handle, PAM_TTY, tty);
	pam.set_item(auth->handle, PAM_RUSER, "");
	return auth;
}

/* sudo run as we are, its input `input` (NULL: none), its output nowhere; its exit status, -1: not run */
static int runSudo(const char *const *args, const char *input)
{
	int in[2], status;
	pid_t pid;

	if (pipe(in) < 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);

		dup2(in[0], STDIN_FILENO);
		if (null >= 0) {
			dup2(null, STDOUT_FILENO);
			dup2(null, STDERR_FILENO);
		}
		close(in[0]);
		close(in[1]);
		execvp("sudo", (char *const *)args);
		_exit(127);
	}
	close(in[0]);
	if (pid < 0) {
		close(in[1]);
		return -1;
	}
	if (input && write(in[1], input, strlen(input)) >= 0)
		(void)!write(in[1], "\n", 1);
	close(in[1]);
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/*
 * wdm --nested runs as you, and the BSDs' pam_unix reads the password's
 * hash only as root (getpwnam gives "*" to anyone else; Linux-PAM asks its
 * setuid unix_chkpwd): the password you typed would never be right. There
 * it is checked by sudo, which asks your own password: true when sudo took
 * it. Not when sudo lets you in without one (NOPASSWD): any password would do.
 * Never on Linux: PAM's answer is right there, and each sudo refused counts for
 * pam_faillock (one wrong password locked the account).
 */
static int nestedPasswordOk(WDMAuth *auth)
{
	static const char *const reset[] = { "sudo", "-k", NULL };
	static const char *const without[] = { "sudo", "-n", "-v", NULL };
	static const char *const with[] = { "sudo", "-S", "-p", "", "-v", NULL };
	struct passwd *pw = getuid() != 0 ? getpwuid(getuid()) : NULL;
	const char *user = wdm_auth_user(auth);
	int ok;

	if (pw == NULL || auth->typed == NULL || user == NULL || strcmp(user, pw->pw_name) != 0 ||
	    pw->pw_passwd == NULL || strcmp(pw->pw_passwd, "*") != 0)
		return 0;	/* root, another account, or a hash PAM could read ("x": Linux) */
	runSudo(reset, NULL);
	if (runSudo(without, NULL) == 0) {
		wdm_log("nested: sudo needs no password here, it cannot check yours");
		runSudo(reset, NULL);
		return 0;
	}
	ok = runSudo(with, auth->typed) == 0;
	runSudo(reset, NULL);	/* nothing left that sudo would let in without asking */
	return ok;
}

int wdm_auth_check(WDMAuth *auth, const char **error)
{
	auth->status = pam.authenticate(auth->handle, 0);
	if (auth->status == PAM_AUTH_ERR && nestedPasswordOk(auth))
		auth->status = PAM_SUCCESS;
	if (auth->status == PAM_SUCCESS) {
		auth->status = pam.acct_mgmt(auth->handle, 0);
		/* the password expired: a new one, in the same conversation */
		if (auth->status == PAM_NEW_AUTHTOK_REQD)
			auth->status = pam.chauthtok(auth->handle, PAM_CHANGE_EXPIRED_AUTHTOK);
	}
	if (auth->status != PAM_SUCCESS) {
		if (error)
			*error = pam.strerror(auth->handle, auth->status);
		return 0;
	}
	return 1;
}

const char *wdm_auth_user(WDMAuth *auth)
{
	const void *user = NULL;

	if (pam.get_item(auth->handle, PAM_USER, &user) != PAM_SUCCESS)
		return NULL;
	return user;
}

void wdm_auth_setenv(WDMAuth *auth, const char *name, const char *value)
{
	char *pair = wstrprintf("%s=%s", name, value ? value : "");

	pam.putenv(auth->handle, pair);
	wfree(pair);
}

void wdm_auth_set_tty(WDMAuth *auth, const char *tty)
{
	if (tty)
		pam.set_item(auth->handle, PAM_TTY, tty);
}

int wdm_auth_open(WDMAuth *auth, const char **error)
{
	auth->status = pam.setcred(auth->handle, PAM_ESTABLISH_CRED);
	if (auth->status == PAM_SUCCESS) {
		auth->credentials = 1;
		auth->status = pam.open_session(auth->handle, 0);
	}
	if (auth->status != PAM_SUCCESS) {
		if (error)
			*error = pam.strerror(auth->handle, auth->status);
		return 0;
	}
	auth->session = 1;
	/* some modules (Kerberos, the keyring) want the credentials again inside the session */
	pam.setcred(auth->handle, PAM_REINITIALIZE_CRED);
	return 1;
}

char **wdm_auth_environment(WDMAuth *auth)
{
	return pam.getenvlist(auth->handle);
}

void wdm_auth_close(WDMAuth *auth)
{
	if (auth->session)
		pam.close_session(auth->handle, 0);
	if (auth->credentials)
		pam.setcred(auth->handle, PAM_DELETE_CRED);
	auth->session = auth->credentials = 0;
}

void wdm_auth_end(WDMAuth *auth)
{
	if (auth == NULL)
		return;
	wdm_auth_close(auth);
	pam.end(auth->handle, auth->status);
	if (auth->typed) {
		wdm_wipe(auth->typed);
		free(auth->typed);
	}
	wfree(auth);
}

char *wdm_auth_secret(WDMAuth *auth)
{
	const void *token = NULL;

	if (pam.get_item(auth->handle, PAM_AUTHTOK, &token) == PAM_SUCCESS && token && *(const char *)token)
		return strdup(token);
	return auth->typed ? strdup(auth->typed) : NULL;
}

#endif
