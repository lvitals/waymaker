/*
 * test_broker.c -- an agent's way to an account, from end to end
 *
 * On a dbus-daemon of its own: the wmsecrets of the tree ($WMSECRETS)
 * with the broker of the tests (tests/wmkeys-broker-test: the person
 * always allows), a provider of the test's on the loopback (its token
 * endpoint, its revocation, an API), and this program as the browser
 * ($BROWSER: it answers the authorization page as the provider would).
 *
 * The client imported, a profile authorized (PKCE, state, the account
 * read from the ID token), a grant asked for and given, an access token
 * taken with it and never the refresh token; a forged grant, a profile
 * not authorized, a provider not known: refused. The API reached with
 * the token. Revoked: at the provider, and the grant worthless. The log
 * of what the agents took holds no secret.
 *
 * Skipped where there is no dbus-daemon or no wmsecrets built.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#define __BSD_VISIBLE 1	/* INADDR_LOOPBACK: the BSDs hide it from POSIX programs */
#include "../broker.h"
#include "test.h"

#include <arpa/inet.h>
#include <errno.h>
#include <openssl/evp.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ACCOUNT "me@example.com"
#define CODE "the-code"
#define REFRESH "rt-secret-1"

static char work[256], runDir[300], keyring[300], address[400], serverLog[320];
static char self[PATH_MAX], broker[PATH_MAX + 32], wmsecrets[PATH_MAX];
static pid_t busPid = -1, serverPid = -1;
static int port;

static void pause_ms(int ms)
{
	struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&t, NULL);
}

static void appendFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "a");

	if (f) {
		fputs(text, f);
		fputc('\n', f);
		fclose(f);
	}
}

static char *readAll(const char *path)
{
	FILE *f = fopen(path, "r");
	char *text = wmalloc(1 << 16);
	size_t n = 0;

	if (f) {
		n = fread(text, 1, (1 << 16) - 1, f);
		fclose(f);
	}
	text[n] = 0;
	return text;
}

/* %XX and + of a query, in place */
static void urlDecode(char *s)
{
	char *o = s;

	for (; *s; s++) {
		if (*s == '%' && s[1] && s[2]) {
			char hex[3] = { s[1], s[2], 0 };

			*o++ = (char)strtol(hex, NULL, 16);
			s += 2;
		} else {
			*o++ = *s == '+' ? ' ' : *s;
		}
	}
	*o = 0;
}

/* the value of name in query (new, decoded), NULL when not there */
static char *param(const char *query, const char *name)
{
	size_t n = strlen(name);
	const char *p = query;

	while (p && *p) {
		if (strncmp(p, name, n) == 0 && p[n] == '=') {
			char *v = wstrndup(p + n + 1, strcspn(p + n + 1, "& \r\n"));

			urlDecode(v);
			return v;
		}
		p = strchr(p, '&');
		if (p)
			p++;
	}
	return NULL;
}

/* --- the browser: the provider's page answered as the person allowing it would ------------ */

static int browserMain(const char *url)
{
	const char *query = strchr(url, '?');
	char *redirect = query ? param(query + 1, "redirect_uri") : NULL;
	char *state = query ? param(query + 1, "state") : NULL, request[1024];
	struct sockaddr_in addr;
	int fd, p;

	appendFile(getenv("WMKEYS_TEST_BROWSER"), url);
	if (redirect == NULL || state == NULL || sscanf(redirect, "http://127.0.0.1:%d", &p) != 1)
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)p);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		return 1;
	snprintf(request, sizeof(request), "GET /?state=%s&code=" CODE " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", state);
	if (write(fd, request, strlen(request)) < 0)
		return 1;
	while (read(fd, request, sizeof(request)) > 0)
		;
	close(fd);
	return 0;
}

/* --- the provider ------------------------------------------------------------------------- */

static void respond(int fd, int status, const char *body)
{
	char head[256];

	snprintf(head, sizeof(head), "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
		 "Connection: close\r\n\r\n", status, strlen(body));
	if (write(fd, head, strlen(head)) < 0 || write(fd, body, strlen(body)) < 0)
		return;
}

static void serve(int fd)
{
	char buf[16384], *body, *line, *idToken, *payload;
	size_t have = 0;
	ssize_t n;
	long length = 0;

	/* the head, then as much body as it says */
	for (;;) {
		n = read(fd, buf + have, sizeof(buf) - 1 - have);
		if (n <= 0)
			break;
		have += (size_t)n;
		buf[have] = 0;
		if ((body = strstr(buf, "\r\n\r\n")) != NULL) {
			char *cl = strstr(buf, "Content-Length: ");

			length = cl ? atol(cl + 16) : 0;
			if ((long)(have - (size_t)(body + 4 - buf)) >= length)
				break;
		}
	}
	buf[have] = 0;
	body = strstr(buf, "\r\n\r\n");
	body = body ? body + 4 : buf + have;
	line = wstrndup(buf, strcspn(buf, "\r\n"));
	{
		char *entry = wstrprintf("%s %s%s", line, body, strstr(buf, "Bearer at-") ? " BEARER" : "");

		appendFile(serverLog, entry);
		wfree(entry);
	}
	if (strncmp(line, "POST /token", 11) == 0 && strstr(body, "grant_type=authorization_code")) {
		Bool ok = strstr(body, "code=" CODE) && strstr(body, "code_verifier=") && strstr(body, "client_secret=cs-1");

		payload = base64url_encode((const unsigned char *)"{\"email\":\"" ACCOUNT "\"}", strlen("{\"email\":\"" ACCOUNT "\"}"));
		idToken = wstrprintf("{\"access_token\":\"at-1\",\"expires_in\":3600,\"refresh_token\":\"" REFRESH "\","
				     "\"scope\":\"s.read\",\"id_token\":\"eyJhbGciOiJub25lIn0.%s.sig\"}", payload);
		respond(fd, ok ? 200 : 400, ok ? idToken : "{\"error\":\"invalid_request\"}");
		wfree(idToken);
		wfree(payload);
	} else if (strncmp(line, "POST /token", 11) == 0 && strstr(body, "grant_type=refresh_token")) {
		if (strstr(body, "refresh_token=" REFRESH))
			respond(fd, 200, "{\"access_token\":\"at-2\",\"expires_in\":3600}");
		else
			respond(fd, 400, "{\"error\":\"invalid_grant\"}");
	} else if (strncmp(line, "POST /revoke", 12) == 0) {
		respond(fd, 200, "{}");
	} else if (strncmp(line, "POST /v1/echo?x=1 ", 18) == 0) {
		/* what came through the proxy: its Authorization lines and its body */
		char *out = wstrdup("auth="), *at = buf, *t;

		while ((at = strstr(at, "\r\nAuthorization: ")) != NULL && at < body) {
			at += 17;
			t = wstrprintf("%s[%.*s]", out, (int)strcspn(at, "\r"), at);
			wfree(out);
			out = t;
		}
		t = wstrprintf("%s body=%s", out, body);
		respond(fd, 200, t);
		wfree(t);
		wfree(out);
	} else if (strncmp(line, "GET /api", 8) == 0) {
		respond(fd, strstr(buf, "Bearer at-") ? 200 : 401, "{}");
	} else {
		respond(fd, 404, "{}");
	}
	wfree(line);
	close(fd);
}

static Bool startProvider(void)
{
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 8) < 0 ||
	    getsockname(fd, (struct sockaddr *)&addr, &len) < 0)
		return False;
	port = ntohs(addr.sin_port);
	serverPid = fork();
	if (serverPid == 0) {
		for (;;) {
			int c = accept(fd, NULL, NULL);

			if (c >= 0)
				serve(c);
		}
	}
	close(fd);
	return serverPid > 0;
}

static void writeProvider(void)
{
	char dir[400], path[480], *text;

	snprintf(dir, sizeof(dir), "%s/data", work);
	mkdir(dir, 0700);
	snprintf(dir, sizeof(dir), "%s/data/wmkeys", work);
	mkdir(dir, 0700);
	snprintf(dir, sizeof(dir), "%s/data/wmkeys/providers", work);
	mkdir(dir, 0700);
	snprintf(path, sizeof(path), "%s/test.oauth", dir);
	text = wstrprintf("{ Name = Test; ClientKey = installed;"
			  " AuthorizationURL = \"https://accounts.example.com/auth\";"
			  " TokenURL = \"http://127.0.0.1:%d/token\"; RevocationURL = \"http://127.0.0.1:%d/revoke\";"
			  " TestURL = \"http://127.0.0.1:%d/api\"; IdentityScopes = (openid, email);"
			  " AuthorizationParameters = { access_type = offline; };"
			  " Profiles = { read = { Description = \"Read\"; Scopes = (\"s.read\"); };"
			  " write = { Scopes = (\"s.write\"); }; }; }", port, port, port);
	appendFile(path, text);
	wfree(text);
}

/* --- the session: a bus, wmsecrets with the broker of the tests ------------------------------------ */

static Bool startBus(void)
{
	char socket[320], arg[sizeof(address) + 16];
	struct stat st;
	int i;

	snprintf(socket, sizeof(socket), "%s/bus", work);
	snprintf(address, sizeof(address), "unix:path=%s", socket);
	snprintf(arg, sizeof(arg), "--address=%s", address);
	busPid = fork();
	if (busPid == 0) {
		execlp("dbus-daemon", "dbus-daemon", "--session", "--nofork", arg, (char *)NULL);
		_exit(127);
	}
	for (i = 0; i < 400 && stat(socket, &st) != 0; i++)
		pause_ms(5);
	setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
	return stat(socket, &st) == 0;
}

/* wmsecrets with argv, input on its input; its exit status */
static int runSecrets(const char *input, const char *const *argv)
{
	int in[2], status = -1, i;
	pid_t pid;

	if (pipe(in) != 0)
		return -2;
	pid = fork();
	if (pid == 0) {
		dup2(in[0], 0);
		close(in[0]);
		close(in[1]);
		execv(wmsecrets, (char *const *)argv);
		_exit(127);
	}
	close(in[0]);
	if (input && write(in[1], input, strlen(input)) < 0)
		status = -3;
	close(in[1]);
	for (i = 0; i < 1000; i++) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			return WIFEXITED(status) ? WEXITSTATUS(status) : -4;
		pause_ms(10);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return -5;
}

static Bool startSession(void)
{
	const char *login[] = { "wmsecrets", "--login", "--keyring", keyring, "--helper", broker, NULL };
	const char *session[] = { "wmsecrets", "--keyring", keyring, NULL };
	char control[400];
	struct stat st;
	int i;

	if (!startBus() || runSecrets("pw", login) != 0)
		return False;
	snprintf(control, sizeof(control), "%s/wmsecrets/control", runDir);
	for (i = 0; i < 1000 && stat(control, &st) != 0; i++)
		pause_ms(10);
	return runSecrets(NULL, session) == 0;
}

/* --- asking the broker ------------------------------------------------------------------------ */

static char why[512];

/* the request (taken) asked; its answer (new), NULL with why */
static WMPropList *ask(WMPropList *request)
{
	char *w = NULL;
	WMPropList *answer = proto_ask(request, &w);

	WMReleasePropList(request);
	snprintf(why, sizeof(why), "%s", w ? w : "");
	wfree(w);
	return answer;
}

static int count(const char *text, const char *what)
{
	int n = 0;

	for (; (text = strstr(text, what)) != NULL; text++)
		n++;
	return n;
}

static void testAgentsWay(void)
{
	WMPropList *a;
	char *grant = NULL, *forged, *log, *path;

	CHECK(startSession());

	/* what the window lists */
	a = ask(pl_dict("Op", "Providers", NULL));
	CHECK(a != NULL && pl_get(pl_get(a, "Providers"), "test") != NULL);
	if (a)
		WMReleasePropList(a);

	/* a provider of the person's: kept, listed as theirs, removed; only https */
	{
		WMPropList *p = pl_dict("Name", "Other", "AuthorizationURL", "https://other.example/auth", "TokenURL",
					"https://other.example/token", NULL), *r = pl_dict("Op", "SaveProvider", "Id", "other", NULL);

		pl_put(r, "Provider", WMDeepCopyPropList(p));
		a = ask(r);
		CHECK(a != NULL);
		if (a)
			WMReleasePropList(a);
		a = ask(pl_dict("Op", "Providers", NULL));
		CHECK(a != NULL && pl_get_str(pl_get(pl_get(a, "Providers"), "other"), "Own") &&
		      strcmp(pl_get_str(pl_get(pl_get(a, "Providers"), "other"), "Own"), "YES") == 0);
		if (a)
			WMReleasePropList(a);
		a = ask(pl_dict("Op", "SaveProvider", "Id", "../evil", "Remove", "YES", NULL));
		CHECK(a == NULL && *why);
		a = ask(pl_dict("Op", "SaveProvider", "Id", "other", "Remove", "YES", NULL));
		CHECK(a != NULL);
		if (a)
			WMReleasePropList(a);
		a = ask(pl_dict("Op", "Providers", NULL));
		CHECK(a != NULL && pl_get(pl_get(a, "Providers"), "other") == NULL);
		if (a)
			WMReleasePropList(a);
		pl_put_str(p, "TokenURL", "http://other.example/token");
		r = pl_dict("Op", "SaveProvider", "Id", "other", NULL);
		pl_put(r, "Provider", p);
		a = ask(r);
		CHECK(a == NULL && *why);
	}

	/* the client: refused when it is not one, kept when it is */
	a = ask(pl_dict("Op", "ImportClient", "Account", ACCOUNT, "Provider", "test", "Json", "{\"web\": {}}", NULL));
	CHECK(a == NULL && *why);
	a = ask(pl_dict("Op", "ImportClient", "Account", ACCOUNT, "Provider", "nowhere", "Json", "{}", NULL));
	CHECK(a == NULL);
	a = ask(pl_dict("Op", "ImportClient", "Account", ACCOUNT, "Provider", "test", "Testing", "yes", "Json",
			"{\"installed\": {\"client_id\": \"cid-1\", \"client_secret\": \"cs-1\"}}", NULL));
	CHECK(a != NULL);
	if (a)
		WMReleasePropList(a);

	/* an agent before anything is authorized: refused */
	a = ask(pl_dict("Op", "RequestGrant", "Agent", "bot", "Account", ACCOUNT, "Profile", "read", NULL));
	CHECK(a == NULL);

	/* authorized in the "browser": PKCE and state on the page, the code exchanged */
	a = ask(pl_dict("Op", "Authorize", "Account", ACCOUNT, "Profile", "read", NULL));
	CHECK(a != NULL);
	if (a == NULL)
		fprintf(stderr, "  authorize: %s\n", why);
	else
		WMReleasePropList(a);
	snprintf(why, sizeof(why), "%s/browser", work);
	log = readAll(why);
	CHECK(strstr(log, "code_challenge_method=S256") && strstr(log, "code_challenge=") && strstr(log, "access_type=offline"));
	CHECK(strstr(log, "scope=openid") && strstr(log, "s.read") && strstr(log, "login_hint=me%40example.com"));
	wfree(log);

	/* a grant asked for (allowed: the broker of the tests) */
	a = ask(pl_dict("Op", "RequestGrant", "Agent", "bot", "Account", ACCOUNT, "Profile", "read", "Days", "1", NULL));
	CHECK(a != NULL && pl_get_str(a, "Grant") && strncmp(pl_get_str(a, "Grant"), GRANT_PREFIX ".", 5) == 0);
	if (a) {
		grant = wstrdup(pl_get_str(a, "Grant") ? pl_get_str(a, "Grant") : "");
		WMReleasePropList(a);
	}
	if (grant == NULL || *grant == 0) {
		wfree(grant);
		return;
	}

	/* the agent's token: the one in memory, no refresh; the refresh token never given */
	a = ask(pl_dict("Op", "Token", "Grant", grant, NULL));
	CHECK(a != NULL);
	if (a) {
		CHECK_STR(pl_get_str(a, "Token"), "at-1");
		CHECK_STR(pl_get_str(a, "Account"), ACCOUNT);
		CHECK(strstr(WMGetPropListDescription(a, False), REFRESH) == NULL);
		WMReleasePropList(a);
	}
	log = readAll(serverLog);
	CHECK_INT(count(log, "grant_type=refresh_token"), 0);
	wfree(log);

	/* a grant forged from the real one (its secret changed): refused */
	forged = wstrdup(grant);
	forged[strlen(forged) - 1] = forged[strlen(forged) - 1] == 'A' ? 'B' : 'A';
	a = ask(pl_dict("Op", "Token", "Grant", forged, NULL));
	CHECK(a == NULL);
	a = ask(pl_dict("Op", "Token", "Grant", "wmk1.nothing.here", NULL));
	CHECK(a == NULL);
	a = ask(pl_dict("Op", "Token", "Grant", "not-a-grant", NULL));
	CHECK(a == NULL);
	wfree(forged);

	/* the API reached with the token */
	a = ask(pl_dict("Op", "Test", "Account", ACCOUNT, "Profile", "read", "Provider", "test", NULL));
	CHECK(a != NULL && pl_get_str(a, "Test") && strcmp(pl_get_str(a, "Test"), "200") == 0);
	if (a)
		WMReleasePropList(a);

	/* revoked: at the provider (the refresh token), the grant no longer worth anything */
	a = ask(pl_dict("Op", "Revoke", "Account", ACCOUNT, "Profile", "read", NULL));
	CHECK(a != NULL);
	if (a)
		WMReleasePropList(a);
	log = readAll(serverLog);
	CHECK(strstr(log, "POST /revoke") && strstr(log, "token=" REFRESH));
	wfree(log);
	a = ask(pl_dict("Op", "Token", "Grant", grant, NULL));
	CHECK(a == NULL);

	/* the log: who took what, and no secret */
	path = wstrprintf("%s/state/waymaker/wmkeys.log", work);
	log = readAll(path);
	CHECK(strstr(log, "token") && strstr(log, "bot") && strstr(log, "granted") && strstr(log, "refused"));
	CHECK(strstr(log, "at-1") == NULL && strstr(log, REFRESH) == NULL && strstr(log, strrchr(grant, '.') + 1) == NULL);
	wfree(log);
	wfree(path);
	memset(grant, 0, strlen(grant));
	wfree(grant);
}

/* the values given to a command for these names: the answer (new), NULL with why */
static WMPropList *askSecrets(const char *project, const char *n1, const char *n2, const char *n3)
{
	WMPropList *r = pl_dict("Op", "RunSecrets", "Project", project, NULL), *names = WMCreatePLArray(NULL);
	const char *all[3] = { n1, n2, n3 };
	int i;

	for (i = 0; i < 3; i++)
		if (all[i]) {
			WMPropList *n = pl_str(all[i]);

			WMAddToPLArray(names, n);
			WMReleasePropList(n);
		}
	pl_put(r, "Names", names);
	return ask(r);
}

static WMPropList *keepSecrets(const char *project, const char *k1, const char *v1, const char *k2, const char *v2)
{
	WMPropList *r = pl_dict("Op", "PutSecrets", "Project", project, NULL);

	pl_put(r, "Secrets", pl_dict(k1, v1, k2, v2, NULL));
	return ask(r);
}

/* a project's variables: kept sealed, given to a command once allowed, each project its own */
static void testProjectSecrets(void)
{
	WMPropList *a, *s;
	char *log, *path;

	a = keepSecrets("demo", "API_KEY", "k-123", "DB_PASS", "p w\"x");
	CHECK(a != NULL && pl_get_str(a, "Count") && strcmp(pl_get_str(a, "Count"), "2") == 0);
	if (a)
		WMReleasePropList(a);

	a = askSecrets("demo", "API_KEY", "DB_PASS", "NOPE");
	s = pl_get(a, "Secrets");
	CHECK(a != NULL && pl_get_str(s, "API_KEY") && strcmp(pl_get_str(s, "API_KEY"), "k-123") == 0);
	CHECK(pl_get_str(s, "DB_PASS") && strcmp(pl_get_str(s, "DB_PASS"), "p w\"x") == 0);
	CHECK(pl_get(a, "Missing") && WMGetPropListItemCount(pl_get(a, "Missing")) == 1 && pl_get_str(s, "NOPE") == NULL);
	if (a)
		WMReleasePropList(a);

	/* replaced, not doubled */
	a = keepSecrets("demo", "API_KEY", "k-456", NULL, NULL);
	CHECK(a != NULL);
	if (a)
		WMReleasePropList(a);
	a = askSecrets("demo", "API_KEY", NULL, NULL);
	CHECK(a != NULL && strcmp(pl_get_str(pl_get(a, "Secrets"), "API_KEY") ? pl_get_str(pl_get(a, "Secrets"), "API_KEY") : "", "k-456") == 0);
	if (a)
		WMReleasePropList(a);

	/* another project has its own: none of demo's */
	a = askSecrets("other", "API_KEY", NULL, NULL);
	CHECK(a != NULL && pl_get_str(pl_get(a, "Secrets"), "API_KEY") == NULL);
	if (a)
		WMReleasePropList(a);

	/* refused by the person; names that are not variables'; nothing given */
	a = askSecrets("refused", "API_KEY", NULL, NULL);
	CHECK(a == NULL && *why);
	a = askSecrets("demo", "1X", NULL, NULL);
	CHECK(a == NULL);
	a = keepSecrets("demo", "A B", "x", NULL, NULL);
	CHECK(a == NULL);

	/* the log names them, never their values */
	path = wstrprintf("%s/state/waymaker/wmkeys.log", work);
	log = readAll(path);
	CHECK(strstr(log, "stored project=\"demo\"") && strstr(log, "given project=\"demo\"") && strstr(log, "refused project"));
	CHECK(strstr(log, "k-123") == NULL && strstr(log, "k-456") == NULL);
	wfree(log);
	wfree(path);

	/* the command line: a project's secrets imported from its file (not changed), a command given
	 * them; what is not a secret left to the file */
	{
		char wm[PATH_MAX + 16], proj[300], env[320], out[320], cmd[2400], *text;
		const char *written = "TOKEN=t-789\nPORT=8080\nBASE=http://x/${TOKEN}";

		snprintf(wm, sizeof(wm), "%s", self);
		*strrchr(wm, '/') = 0;
		snprintf(wm + strlen(wm), sizeof(wm) - strlen(wm), "/../wmkeys");
		snprintf(proj, sizeof(proj), "%s/proj", work);
		mkdir(proj, 0700);
		snprintf(env, sizeof(env), "%s/vars.env", proj);
		snprintf(out, sizeof(out), "%s/out", work);
		appendFile(env, written);
		snprintf(cmd, sizeof(cmd),
			 "cd %s && %s import-env --project cli --secret 'TOK*' vars.env >/dev/null && "
			 "%s run -- sh -c 'printf %%s \"$TOKEN:${PORT:-none}\" > %s'",
			 proj, wm, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		/* the secret from the keyring, the other value from the file */
		CHECK_STR(text, "t-789:8080");
		wfree(text);
		/* from elsewhere, by its folder: the names put for the command (podman run -e NAME ...) */
		snprintf(cmd, sizeof(cmd), "cd %s && %s run --folder %s --pass -e -- sh -c 'printf \"%%s \" \"$@\" > %s' sh {}", work, wm,
			 proj, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK_STR(text, "-e PORT -e TOKEN ");
		wfree(text);
		/* only those asked for */
		snprintf(cmd, sizeof(cmd), "cd %s && %s run --only 'TOK*' --pass -e -- sh -c 'printf \"%%s \" \"$@\" > %s' sh {}", proj, wm,
			 out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK_STR(text, "-e TOKEN ");
		wfree(text);
		/* --pass with no place for the names */
		snprintf(cmd, sizeof(cmd), "cd %s && %s run --pass -e -- true 2>/dev/null", proj, wm);
		CHECK(WEXITSTATUS(system(cmd)) == 1);
		/* the names, no value */
		snprintf(cmd, sizeof(cmd), "%s vars --folder %s > %s", wm, proj, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK(strstr(text, "TOKEN") && strstr(text, "PORT") && strstr(text, "t-789") == NULL && strstr(text, "8080") == NULL);
		wfree(text);
		snprintf(cmd, sizeof(cmd), "%s vars --names --folder %s > %s", wm, proj, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK(strstr(text, "TOKEN\n") && strstr(text, "PORT\n") && strstr(text, "t-789") == NULL);
		wfree(text);
		/* a value with slashes and a colon (an address), typed in */
		snprintf(cmd, sizeof(cmd), "cd %s && printf 'http://localhost:3050/\\n' | %s set-secret ADDRESS_URL && %s run --only ADDRESS_URL -- sh -c 'printf %%s \"$ADDRESS_URL\" > %s'",
			 proj, wm, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK_STR(text, "http://localhost:3050/");
		wfree(text);
		/* no value typed: nothing kept */
		snprintf(cmd, sizeof(cmd), "cd %s && printf '\\n' | %s set-secret EMPTY_ONE 2>/dev/null", proj, wm);
		CHECK(system(cmd) != 0);
		/* import-env --only: that variable alone, the others as they were */
		appendFile(env, "\nTOKEN_NEW=n-1");
		snprintf(cmd, sizeof(cmd), "cd %s && %s import-env --only TOKEN_NEW > %s", proj, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK(strstr(text, ": TOKEN_NEW\n") != NULL);
		wfree(text);
		snprintf(cmd, sizeof(cmd), "cd %s && %s run --only TOKEN_NEW -- sh -c 'printf %%s \"$TOKEN_NEW\" > %s'", proj, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK_STR(text, "n-1");
		wfree(text);
		/* update-env: what changed said, by name */
		appendFile(env, "\nTOKEN_NEW=n-2");
		snprintf(cmd, sizeof(cmd), "cd %s && %s update-env > %s", proj, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		/* updated, alone: "(1): TOKEN_NEW", in any language */
		CHECK(strstr(text, "(1): TOKEN_NEW\n") != NULL);
		CHECK(count(text, "TOKEN_NEW") >= 2 && strstr(text, "n-2") == NULL);
		wfree(text);
		snprintf(cmd, sizeof(cmd), "cd %s && %s run --only TOKEN_NEW -- sh -c 'printf %%s \"$TOKEN_NEW\" > %s'", proj, wm, out);
		CHECK(system(cmd) == 0);
		text = readAll(out);
		CHECK_STR(text, "n-2");
		wfree(text);
		snprintf(cmd, sizeof(cmd), "cd %s && %s update-env > /dev/null 2>&1", work, wm);
		CHECK(system(cmd) != 0);
		/* an example file: the secrets it leaves empty typed in (--fill), the file not the project's after */
		{
			char proj3[300], ex[320], *conf;

			snprintf(proj3, sizeof(proj3), "%s/proj3", work);
			mkdir(proj3, 0700);
			snprintf(ex, sizeof(ex), "%s/.env.example", proj3);
			appendFile(ex, "FILL_A=\nFILL_B=example");
			snprintf(cmd, sizeof(cmd), "cd %s && printf 'v-a\\n' | %s import-env --project three --fill .env.example >/dev/null && "
				 "%s run -- sh -c 'printf %%s \"$FILL_A:$FILL_B\" > %s'", proj3, wm, wm, out);
			CHECK(system(cmd) == 0);
			text = readAll(out);
			CHECK_STR(text, "v-a:example");
			wfree(text);
			conf = wstrprintf("%s/config/wmkeys/projects", work);
			text = readAll(conf);
			CHECK(strstr(text, "three") && strstr(text, ".env.example") == NULL);
			wfree(text);
			wfree(conf);
		}
		/* from the folder above two projects: the variables of both, a name in both given once (the first) */
		{
			char proj2[300], env2[320];

			snprintf(proj2, sizeof(proj2), "%s/proj2", work);
			mkdir(proj2, 0700);
			snprintf(env2, sizeof(env2), "%s/.env", proj2);
			appendFile(env2, "OTHER=o-1\nTOKEN=t-999");
			snprintf(cmd, sizeof(cmd), "cd %s && %s import-env --project two >/dev/null", proj2, wm);
			CHECK(system(cmd) == 0);
			snprintf(cmd, sizeof(cmd), "cd %s && %s run -- sh -c 'printf %%s \"$TOKEN:$OTHER:$PORT\" > %s' 2>/dev/null", work,
				 wm, out);
			CHECK(system(cmd) == 0);
			text = readAll(out);
			CHECK_STR(text, "t-789:o-1:8080");
			wfree(text);
			snprintf(cmd, sizeof(cmd), "cd %s && %s vars --names > %s 2>/dev/null", work, wm, out);
			CHECK(system(cmd) == 0);
			text = readAll(out);
			/* each name once */
			CHECK(count(text, "TOKEN\n") == 1 && count(text, "PORT\n") == 1 && count(text, "OTHER\n") == 1);
			wfree(text);
		}
		/* the project's folder as it was: its file, nothing added */
		text = readAll(env);
		CHECK(strncmp(text, written, strlen(written)) == 0);
		wfree(text);
		snprintf(cmd, sizeof(cmd), "test \"$(ls -A %s)\" = vars.env", proj);
		CHECK(system(cmd) == 0);
	}
}

/* a backup: the keyring and the files of the keys, sealed; restored, both back as they were */
static void testBackup(void)
{
	char wm[PATH_MAX + 16], home[300], key[340], file[320], cmd[2400], *text;
	WMPropList *a;

	snprintf(wm, sizeof(wm), "%s", self);
	*strrchr(wm, '/') = 0;
	snprintf(wm + strlen(wm), sizeof(wm) - strlen(wm), "/../wmkeys");
	snprintf(home, sizeof(home), "%s/home", work);
	snprintf(key, sizeof(key), "%s/.ssh", home);
	mkdir(home, 0700);
	mkdir(key, 0700);
	snprintf(key, sizeof(key), "%s/.ssh/id_test", home);
	appendFile(key, "PRIVATE-KEY-BYTES");
	chmod(key, 0600);
	snprintf(file, sizeof(file), "%s/kept.wmkb", work);

	snprintf(cmd, sizeof(cmd), "%s backup %s >/dev/null", wm, file);
	CHECK(system(cmd) == 0);
	text = readAll(file);
	CHECK(strncmp(text, "WMKEYSBACKUP", 12) == 0);
	CHECK(strstr(text, "k-456") == NULL && strstr(text, "PRIVATE-KEY") == NULL);
	wfree(text);
	/* not written over one there */
	CHECK(system(cmd) != 0);
	/* by parts: the SSH files alone; a part that is none, and a project with nothing, refused */
	{
		char parts[340];

		snprintf(parts, sizeof(parts), "%s/ssh-only.wmkb", work);
		snprintf(cmd, sizeof(cmd), "%s backup --parts ssh %s >/dev/null", wm, parts);
		CHECK(system(cmd) == 0);
		snprintf(cmd, sizeof(cmd), "%s backup --parts nope %s/x.wmkb >/dev/null 2>&1", wm, work);
		CHECK(system(cmd) != 0);
		snprintf(cmd, sizeof(cmd), "%s backup --parts projects --project no-such %s/y.wmkb >/dev/null 2>&1", wm, work);
		CHECK(system(cmd) != 0);
		snprintf(cmd, sizeof(cmd), "%s backup --parts projects --project demo %s/demo.wmkb >/dev/null", wm, work);
		CHECK(system(cmd) == 0);
	}

	/* lost: a secret changed, the key gone; restored */
	a = keepSecrets("demo", "API_KEY", "changed", NULL, NULL);
	if (a)
		WMReleasePropList(a);
	unlink(key);
	snprintf(cmd, sizeof(cmd), "%s restore %s >/dev/null", wm, file);
	CHECK(system(cmd) == 0);
	text = readAll(key);
	CHECK_STR(text, "PRIVATE-KEY-BYTES\n");
	wfree(text);
	{
		struct stat st;

		CHECK(stat(key, &st) == 0 && (st.st_mode & 0777) == 0600);
	}
	a = askSecrets("demo", "API_KEY", NULL, NULL);
	CHECK(a != NULL && pl_get_str(pl_get(a, "Secrets"), "API_KEY") &&
	      strcmp(pl_get_str(pl_get(a, "Secrets"), "API_KEY"), "k-456") == 0);
	if (a)
		WMReleasePropList(a);

	/* a byte changed: not opened (the passphrase "not right", then refused) */
	{
		int fd = open(file, O_RDWR);
		unsigned char c = 0;

		CHECK(fd >= 0 && pread(fd, &c, 1, 100) == 1);
		c ^= 1;
		CHECK(pwrite(fd, &c, 1, 100) == 1);
		close(fd);
	}
	CHECK(system(cmd) != 0);
	snprintf(cmd, sizeof(cmd), "printf 'not a backup' > %s/x && %s restore %s/x 2>/dev/null >/dev/null", work, wm, work);
	CHECK(system(cmd) != 0);
}

/* the command run through the proxy: a request to the address it was given ($BASE), with a key of its
 * own that must not go on; what it got written out */
static int proxyClient(void)
{
	const char *base = getenv("BASE");
	char request[1024], answer[4096], code[64];
	struct sockaddr_in addr;
	size_t have = 0;
	ssize_t n;
	int fd, p;

	printf("BASE=%s\n", base ? base : "");
	if (base == NULL || sscanf(base, "http://127.0.0.1:%d/%63s", &p, code) != 2)
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)p);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		return 1;
	snprintf(request, sizeof(request), "POST /%s/echo?x=1 HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer fake\r\n"
		 "Content-Length: 5\r\n\r\nhello", code);
	if (write(fd, request, strlen(request)) < 0)
		return 1;
	while ((n = read(fd, answer + have, sizeof(answer) - 1 - have)) > 0)
		have += (size_t)n;
	answer[have] = 0;
	close(fd);
	printf("%s\n", answer);
	return 0;
}

/* an address of the proxy asked for directly: its answer's status line */
static int statusOf(const char *url)
{
	char request[512], answer[256] = "";
	char code[64];
	struct sockaddr_in addr;
	int fd, p, status = 0;

	if (sscanf(url, "http://127.0.0.1:%d/%63s", &p, code) != 2)
		return -1;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)p);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		return -1;
	snprintf(request, sizeof(request), "GET /%s/echo HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", code);
	if (write(fd, request, strlen(request)) > 0 && read(fd, answer, sizeof(answer) - 1) > 0)
		sscanf(answer, "HTTP/1.1 %d", &status);
	close(fd);
	return status;
}

/* a secret used through the proxy: the server gets it, the command gets only an address, which ends
 * with it */
static void testProxy(void)
{
	char wm[PATH_MAX + 16], cmd[PATH_MAX * 2 + 512], out[8192] = "", *base;
	FILE *f;
	size_t have = 0, n;

	/* shown on the window, as the person allows it */
	{
		WMPropList *a = ask(pl_dict("Op", "ShowSecret", "Project", "demo", "Name", "API_KEY", NULL));

		CHECK(a != NULL && pl_get_str(pl_get(a, "Secrets"), "API_KEY") &&
		      strcmp(pl_get_str(pl_get(a, "Secrets"), "API_KEY"), "k-456") == 0);
		if (a)
			WMReleasePropList(a);
		a = ask(pl_dict("Op", "ShowSecret", "Project", "demo", "Name", "bad name", NULL));
		CHECK(a == NULL);
	}
	snprintf(wm, sizeof(wm), "%s", self);
	*strrchr(wm, '/') = 0;
	snprintf(wm + strlen(wm), sizeof(wm) - strlen(wm), "/../wmkeys");
	snprintf(cmd, sizeof(cmd), "WMKEYS_TEST_PROXY=1 %s proxy --project demo --secret API_KEY --to http://127.0.0.1:%d/v1/ "
		 "--url-variable BASE -- %s", wm, port, self);
	f = popen(cmd, "r");
	CHECK(f != NULL);
	while (f && (n = fread(out + have, 1, sizeof(out) - 1 - have, f)) > 0)
		have += n;
	out[have] = 0;
	CHECK(f && pclose(f) == 0);
	/* the server got the secret, once, and not the command's own key */
	CHECK(strstr(out, "auth=[Bearer k-456] body=hello") != NULL);
	CHECK(strstr(out, "fake") == NULL);
	/* the command was given an address, not the secret */
	base = strstr(out, "BASE=");
	CHECK(base && strncmp(base, "BASE=http://127.0.0.1:", 22) == 0);
	if (base) {
		char url[256];

		sscanf(base + 5, "%255s", url);
		CHECK(strstr(url, "k-456") == NULL);
		/* gone with the command */
		CHECK(statusOf(url) == 404);
	}
	/* not a secret of the project; not an address allowed; a header with no place for it */
	snprintf(cmd, sizeof(cmd), "%s proxy --project demo --secret NOPE --to http://127.0.0.1:%d/ --url-variable B -- true "
		 "2>/dev/null", wm, port);
	CHECK(system(cmd) != 0);
	snprintf(cmd, sizeof(cmd), "%s proxy --project demo --secret API_KEY --to http://example.org/ --url-variable B -- true "
		 "2>/dev/null", wm);
	CHECK(system(cmd) != 0);
	snprintf(cmd, sizeof(cmd), "%s proxy --project demo --secret API_KEY --to http://127.0.0.1:%d/ --header 'X-Key: k' "
		 "--url-variable B -- true 2>/dev/null", wm, port);
	CHECK(system(cmd) != 0);
}

/* a backup sent over the network to a computer that awaits it, restored there */
static void testSendReceive(void)
{
	char wm[PATH_MAX + 16], cmd[PATH_MAX + 256], line[512] = "", key[340], *text;
	FILE *f;
	int p = 0;
	WMPropList *a;

	snprintf(wm, sizeof(wm), "%s", self);
	*strrchr(wm, '/') = 0;
	snprintf(wm + strlen(wm), sizeof(wm) - strlen(wm), "/../wmkeys");
	snprintf(key, sizeof(key), "%s/home/.ssh/id_test", work);
	snprintf(cmd, sizeof(cmd), "timeout 60 %s receive", wm);
	f = popen(cmd, "r");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	/* the line ends with :PORT, in any language */
	if (fgets(line, sizeof(line), f) == NULL || strrchr(line, ':') == NULL || sscanf(strrchr(line, ':') + 1, "%d", &p) != 1)
		p = 0;
	CHECK(p > 0);
	/* lost here: sent again from "the other computer" */
	unlink(key);
	a = keepSecrets("demo", "API_KEY", "changed-again", NULL, NULL);
	if (a)
		WMReleasePropList(a);
	snprintf(cmd, sizeof(cmd), "%s send --keyring-only 127.0.0.1:%d >/dev/null", wm, p);
	CHECK(p > 0 && system(cmd) == 0);
	while (fgets(line, sizeof(line), f) != NULL)
		;
	CHECK(pclose(f) == 0);
	a = askSecrets("demo", "API_KEY", NULL, NULL);
	CHECK(a != NULL && pl_get_str(pl_get(a, "Secrets"), "API_KEY") &&
	      strcmp(pl_get_str(pl_get(a, "Secrets"), "API_KEY"), "changed-again") == 0);
	if (a)
		WMReleasePropList(a);
	/* --keyring-only: no file sent */
	text = readAll(key);
	CHECK(text == NULL || *text == 0);
	wfree(text);
	/* nothing awaits: not sent */
	snprintf(cmd, sizeof(cmd), "%s send --keyring-only 127.0.0.1:%d >/dev/null 2>&1", wm, p);
	CHECK(system(cmd) != 0);
}

/* --- another keyring's file -------------------------------------------------------------------- */

typedef struct {
	unsigned char *b;
	size_t n, size;
} Buf;

static void put(Buf *b, const void *p, size_t n)
{
	if (b->n + n > b->size) {
		b->size = (b->n + n) * 2 + 64;
		b->b = wrealloc(b->b, b->size);
	}
	memcpy(b->b + b->n, p, n);
	b->n += n;
}

static void put32(Buf *b, unsigned v)
{
	unsigned char c[4] = { (unsigned char)(v >> 24), (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v };

	put(b, c, 4);
}

static void putStr(Buf *b, const char *s)
{
	if (s == NULL) {
		put32(b, 0xffffffffu);
		return;
	}
	put32(b, (unsigned)strlen(s));
	put(b, s, strlen(s));
}

/* a keyring file as the other daemons write it (version 0): two items, sealed by the password */
static void writeKeyringFile(const char *path, const char *password)
{
	Buf head = { 0 }, items = { 0 }, plain = { 0 };
	unsigned char salt[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, digest[32], key[16], iv[16], md5[16], *sealed;
	unsigned int n = 0, i, iterations = 3;
	int out = 0, last = 0;
	EVP_CIPHER_CTX *c;
	FILE *f;

	put(&head, "GnomeKeyring\n\r\0\n", 16);
	put(&head, "\0\0\0\0", 4);
	putStr(&head, "login");
	put32(&head, 0), put32(&head, 0), put32(&head, 0), put32(&head, 0);	/* its times */
	put32(&head, 0);	/* flags */
	put32(&head, 0);	/* lock timeout */
	put32(&head, iterations);
	put(&head, salt, 8);
	for (i = 0; i < 4; i++)
		put32(&head, 0);
	put32(&head, 2);
	/* the header's items: id, type, hashed attributes (none here) */
	put32(&head, 1), put32(&head, 1), put32(&head, 0);
	put32(&head, 2), put32(&head, 0), put32(&head, 0);

	/* the items sealed: a network password, and one of a program's with a number attribute */
	putStr(&items, "Mail of ana");
	putStr(&items, "m-1");
	put32(&items, 0), put32(&items, 0), put32(&items, 0), put32(&items, 0);
	putStr(&items, NULL);
	for (i = 0; i < 4; i++)
		put32(&items, 0);
	put32(&items, 2);
	putStr(&items, "user"), put32(&items, 0), putStr(&items, "ana");
	putStr(&items, "server"), put32(&items, 0), putStr(&items, "mail.example");
	put32(&items, 1);	/* an access list: flags, name, path, reserved, reserved */
	put32(&items, 7), putStr(&items, "mail"), putStr(&items, "/usr/bin/mail"), putStr(&items, NULL), put32(&items, 0);

	putStr(&items, "Token of the app");
	putStr(&items, "a-2");
	put32(&items, 0), put32(&items, 0), put32(&items, 0), put32(&items, 0);
	putStr(&items, NULL);
	for (i = 0; i < 4; i++)
		put32(&items, 0);
	put32(&items, 2);
	putStr(&items, "xdg:schema"), put32(&items, 0), putStr(&items, "org.example.App");
	putStr(&items, "id"), put32(&items, 1), put32(&items, 7);
	put32(&items, 0);
	while ((items.n + 16) % 16)
		put(&items, "", 1);

	EVP_Digest(items.b, items.n, md5, &n, EVP_md5(), NULL);
	put(&plain, md5, 16);
	put(&plain, items.b, items.n);
	EVP_Digest(NULL, 0, digest, &n, EVP_sha256(), NULL);
	{
		EVP_MD_CTX *md = EVP_MD_CTX_new();

		EVP_DigestInit_ex(md, EVP_sha256(), NULL);
		EVP_DigestUpdate(md, password, strlen(password));
		EVP_DigestUpdate(md, salt, 8);
		EVP_DigestFinal_ex(md, digest, &n);
		for (i = 1; i < iterations; i++) {
			EVP_DigestInit_ex(md, EVP_sha256(), NULL);
			EVP_DigestUpdate(md, digest, n);
			EVP_DigestFinal_ex(md, digest, &n);
		}
		EVP_MD_CTX_free(md);
	}
	memcpy(key, digest, 16);
	memcpy(iv, digest + 16, 16);
	sealed = wmalloc(plain.n);
	c = EVP_CIPHER_CTX_new();
	EVP_EncryptInit_ex(c, EVP_aes_128_cbc(), NULL, key, iv);
	EVP_CIPHER_CTX_set_padding(c, 0);
	EVP_EncryptUpdate(c, sealed, &out, plain.b, (int)plain.n);
	EVP_EncryptFinal_ex(c, sealed + out, &last);
	EVP_CIPHER_CTX_free(c);
	put32(&head, (unsigned)plain.n);
	put(&head, sealed, plain.n);
	f = fopen(path, "w");
	fwrite(head.b, 1, head.n, f);
	fclose(f);
	wfree(sealed);
	wfree(head.b);
	wfree(items.b);
	wfree(plain.b);
}

/* another keyring's file brought in: its items new, then the same; another password's, refused */
static void testImportKeyring(void)
{
	char wm[PATH_MAX + 16], file[320], other[320], out[320], cmd[2400], *text;

	snprintf(wm, sizeof(wm), "%s", self);
	*strrchr(wm, '/') = 0;
	snprintf(wm + strlen(wm), sizeof(wm) - strlen(wm), "/../wmkeys");
	snprintf(file, sizeof(file), "%s/login.keyring", work);
	snprintf(other, sizeof(other), "%s/other.keyring", work);
	snprintf(out, sizeof(out), "%s/out", work);
	/* the password the broker of the tests types */
	writeKeyringFile(file, "correct horse battery staple");
	writeKeyringFile(other, "another password");
	snprintf(cmd, sizeof(cmd), "LC_ALL=C LANGUAGE=C %s import-keyring %s > %s", wm, file, out);
	CHECK(system(cmd) == 0);
	text = readAll(out);
	CHECK(strstr(text, "New (2):") && strstr(text, "Mail of ana") && strstr(text, "Token of the app"));
	CHECK(strstr(text, "m-1") == NULL && strstr(text, "a-2") == NULL);
	wfree(text);
	/* again: nothing new, nothing changed */
	CHECK(system(cmd) == 0);
	text = readAll(out);
	CHECK(strstr(text, "Already the same (2):") && strstr(text, "New") == NULL);
	wfree(text);
	snprintf(cmd, sizeof(cmd), "%s import-keyring %s >/dev/null 2>&1", wm, other);
	CHECK(system(cmd) != 0);
	snprintf(cmd, sizeof(cmd), "%s import-keyring %s/out >/dev/null 2>&1", wm, work);
	CHECK(system(cmd) != 0);
}

int main(int argc, char **argv)
{
	const char *built = getenv("WMSECRETS");
	char cmd[400], path[PATH_MAX];

	if (getenv("WMKEYS_TEST_BROWSER") && argc > 1)
		return browserMain(argv[argc - 1]);
	if (getenv("WMKEYS_TEST_PROXY"))
		return proxyClient();
	if (realpath(argv[0], self) == NULL)
		return 1;
	snprintf(path, sizeof(path), "%s", self);
	*strrchr(path, '/') = 0;
	snprintf(broker, sizeof(broker), "%s/wmkeys-broker-test", path);
	if (built == NULL || realpath(built, wmsecrets) == NULL || access(wmsecrets, X_OK) != 0) {
		printf("%-28s skipped: no wmsecrets built ($WMSECRETS)\n", __FILE__);
		return 0;
	}
	if (system("command -v dbus-daemon >/dev/null 2>&1") != 0) {
		printf("%-28s skipped: no dbus-daemon\n", __FILE__);
		return 0;
	}
	WMInitializeApplication("test_broker", NULL, NULL);
	snprintf(work, sizeof(work), "/tmp/wmkeys-broker-%ld", (long)getpid());
	mkdir(work, 0700);
	snprintf(runDir, sizeof(runDir), "%s/run", work);
	mkdir(runDir, 0700);
	snprintf(keyring, sizeof(keyring), "%s/keyring", work);
	snprintf(serverLog, sizeof(serverLog), "%s/provider", work);
	snprintf(path, sizeof(path), "%s/data", work);
	setenv("XDG_DATA_HOME", path, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
	snprintf(path, sizeof(path), "%s/state", work);
	setenv("XDG_STATE_HOME", path, 1);
	snprintf(path, sizeof(path), "%s/config", work);
	setenv("XDG_CONFIG_HOME", path, 1);
	setenv("XDG_RUNTIME_DIR", runDir, 1);
	snprintf(path, sizeof(path), "%s/home", work);
	setenv("HOME", path, 1);
	unsetenv("GNUPGHOME");
	setenv("BROWSER", self, 1);
	snprintf(path, sizeof(path), "%s/browser", work);
	setenv("WMKEYS_TEST_BROWSER", path, 1);
	setenv("WMSECRETS_TEST_FAST", "1", 1);
	unsetenv("WAYLAND_DISPLAY");
	signal(SIGPIPE, SIG_IGN);
	if (!startProvider()) {
		printf("%-28s skipped: no loopback port\n", __FILE__);
		return 0;
	}
	writeProvider();
	RUN(testAgentsWay);
	RUN(testProjectSecrets);
	RUN(testBackup);
	RUN(testProxy);
	RUN(testSendReceive);
	RUN(testImportKeyring);
	if (serverPid > 0) {
		kill(serverPid, SIGTERM);
		waitpid(serverPid, NULL, 0);
	}
	if (busPid > 0) {
		kill(busPid, SIGTERM);
		waitpid(busPid, NULL, 0);
	}
	snprintf(cmd, sizeof(cmd), "rm -rf %s", work);
	if (system(cmd) != 0)
		fprintf(stderr, "could not remove %s\n", work);
	return testsDone();
}
