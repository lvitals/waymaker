/*
 * test_service.c -- wmsecrets on a dbus-daemon of its own
 *
 * The program itself run as wdm and the session run it: "--login" with
 * the password on its input, then the session's wmsecrets handing it the
 * bus. Asked through libwings' client (src/secrets.c, what wmfiles uses)
 * and by raw calls: a password kept, found, replaced, forgotten; locked,
 * searched locked, a prompt dismissed (no display here); the keyring
 * sealed with another password than the login's; a session without wdm.
 * Skipped where the system has no dbus-daemon.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include <WINGs/WINGs.h>
#include "../../../libwings/src/WINGsP.h"
#include "../../../libwings/tests/test.h"
#include "../wmsecrets.h"

#include <sodium.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAME "org.freedesktop.secrets"
#define BASE "/org/freedesktop/secrets"
#define URI "sftp://me@host.example/srv"

static char work[256], keyring[300], address[400];
static pid_t busPid = -1;

static void pause_ms(int ms)
{
	struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&t, NULL);
}

static Bool startBus(void)
{
	char socket[320], arg[sizeof(address) + 16];
	struct stat st;
	int i;

	snprintf(socket, sizeof(socket), "%s/bus", work);
	unlink(socket);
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

/* the bus ended: the daemon on it leaves with it; libwings' client sees it gone */
static void stopBus(void)
{
	int i;

	if (busPid > 0) {
		kill(busPid, SIGTERM);
		waitpid(busPid, NULL, 0);
	}
	busPid = -1;
	for (i = 0; i < 20; i++)
		WHandleEvents(5);
	pause_ms(100);
}

/* ./wmsecrets with these arguments, what to write on its input (NULL: none); its exit status (-1: still running) */
static int run(const char *input, const char *a1, const char *a2, const char *a3, Bool wait)
{
	int in[2];
	pid_t pid;
	int status = -1, i;

	if (pipe(in) != 0)
		return -2;
	pid = fork();
	if (pid == 0) {
		dup2(in[0], 0);
		close(in[0]);
		close(in[1]);
		execl("./wmsecrets", "wmsecrets", a1, a2, a3, (char *)NULL);
		_exit(127);
	}
	close(in[0]);
	if (input && write(in[1], input, strlen(input)) < 0)
		status = -3;
	close(in[1]);
	if (!wait)
		return -1;
	for (i = 0; i < 1000; i++) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			return WIFEXITED(status) ? WEXITSTATUS(status) : -4;
		pause_ms(10);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return -5;
}

static Bool controlReady(void)
{
	char path[320];
	struct stat st;
	int i;

	snprintf(path, sizeof(path), "%s/run/wmsecrets/control", work);
	for (i = 0; i < 1000 && stat(path, &st) != 0; i++)
		pause_ms(10);
	return stat(path, &st) == 0;
}

/* --- libwings' client ------------------------------------------------------------------ */

static int answers;
static char got[256], why[256];

static void done(const char *secret, const char *error, void *data)
{
	(void)data;
	answers++;
	snprintf(got, sizeof(got), "%s", secret ? secret : "");
	snprintf(why, sizeof(why), "%s", error ? error : "");
}

static void waitAnswer(void)
{
	int i;

	for (i = 0; i < 2000 && answers == 0; i++)
		WHandleEvents(5);
}

/* --- raw calls ------------------------------------------------------------------------- */

static WMDBus *raw;

/* a call and its answer's arguments (new; NULL on an error, *error its name's text) */
static WMPropList *call(const char *path, const char *iface, const char *member, const char *sig, WMPropList *args,
			Bool *isError)
{
	unsigned serial = WMDBusCall(raw, NAME, path, iface, member, sig, args);
	int i;

	*isError = False;
	if (args)
		WMReleasePropList(args);
	for (i = 0; serial && i < 500; i++) {
		WMDBusMessage *m = WMDBusRead(raw);
		WMPropList *out;

		if (m == NULL)
			return NULL;
		if (WMDBusMessageReplySerial(m) != serial) {
			WMDBusFreeMessage(m);
			continue;
		}
		out = WMDBusMessageArguments(m);
		*isError = WMDBusMessageIsError(m);
		WMDBusFreeMessage(m);
		return out;
	}
	return NULL;
}

static int countOf(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLArray(v) ? WMGetPropListItemCount(v) : -1;
}

static const char *stringOf(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

static WMPropList *uriAttrs(void)
{
	WMPropList *k = WMCreatePLString("uri"), *v = WMCreatePLString(URI);
	WMPropList *d = WMCreatePLDictionary(k, v, NULL);

	WMReleasePropList(k);
	WMReleasePropList(v);
	return WMCreatePLArray(d, NULL);
}

/* the Completed signal of a prompt: its dismissed argument ("YES"/"NO"), NULL when none came */
static char *completed(const char *prompt)
{
	int i;

	for (i = 0; i < 200; i++) {
		WMDBusMessage *m = WMDBusRead(raw);

		if (m == NULL)
			return NULL;
		if (WMDBusMessageIsSignal(m) && WMDBusMessageMember(m) && strcmp(WMDBusMessageMember(m), "Completed") == 0 &&
		    WMDBusMessagePath(m) && strcmp(WMDBusMessagePath(m), prompt) == 0) {
			WMPropList *args = WMDBusMessageArguments(m);
			char *d = wstrdup(stringOf(args, 0));

			if (args)
				WMReleasePropList(args);
			WMDBusFreeMessage(m);
			return d;
		}
		WMDBusFreeMessage(m);
	}
	return NULL;
}

/*
 * The encrypted session (dh-ietf1024-sha256-aes128-cbc-pkcs7) as a
 * program opens it: our public key, the service's back, the same key on
 * both sides; a secret sealed in, read back sealed; a secret sealed by
 * another key refused; a public key of 1 refused
 */
static void encryptedSession(void)
{
	unsigned char priv[DH_BYTES], pub[DH_BYTES], shared[DH_BYTES], key[AES_KEY], iv[AES_BLOCK], *sealed, *opened;
	WMPropList *out, *v, *secret, *props, *k, *attrs, *all;
	char *session, *item;
	Bool err;
	size_t n, m;

	dh_keypair(priv, pub);
	out = call(BASE, "org.freedesktop.Secret.Service", "OpenSession", "sv",
		   WMCreatePLArray(WMCreatePLString(DH_ALGORITHM), WMDBusVariant("ay", WMCreatePLDataWithBytes(pub, DH_BYTES)), NULL),
		   &err);
	v = out && !err ? WMGetFromPLArray(out, 0) : NULL;
	CHECK(v && WMIsPLData(v) && WMGetPLDataLength(v) > 0 && WMGetPLDataLength(v) <= DH_BYTES);
	if (v == NULL || !WMIsPLData(v)) {
		if (out)
			WMReleasePropList(out);
		return;
	}
	CHECK(dh_shared(priv, WMGetPLDataBytes(v), (size_t)WMGetPLDataLength(v), shared));
	dh_session_key(shared, key);
	session = wstrdup(stringOf(out, 1));
	WMReleasePropList(out);

	/* a secret sealed by the session's key */
	sealed = aes128_cbc_encrypt(key, (const unsigned char *)"encrypted-pw", 12, iv, &n);
	secret = WMCreatePLArray(WMCreatePLString(session), WMCreatePLDataWithBytes(iv, AES_BLOCK),
				 WMCreatePLDataWithBytes(sealed, (unsigned)n), WMCreatePLString("text/plain"), NULL);
	wfree(sealed);
	k = WMCreatePLString("uri");
	attrs = WMCreatePLDictionary(k, WMCreatePLString("smb://nas/encrypted"), NULL);
	WMReleasePropList(k);
	props = WMCreatePLDictionary(WMCreatePLString("org.freedesktop.Secret.Item.Label"), WMDBusVariant("s", WMCreatePLString("NAS")),
				     WMCreatePLString("org.freedesktop.Secret.Item.Attributes"), WMDBusVariant("a{ss}", attrs), NULL);
	out = call(BASE "/aliases/default", "org.freedesktop.Secret.Collection", "CreateItem", "a{sv}(oayays)b",
		   WMCreatePLArray(props, secret, WMCreatePLString("YES"), NULL), &err);
	CHECK(!err);
	item = wstrdup(stringOf(out, 0));
	if (out)
		WMReleasePropList(out);
	/* read back: sealed on the bus, the IV its parameters */
	out = call(item, "org.freedesktop.Secret.Item", "GetSecret", "o", WMCreatePLArray(WMCreatePLString(session), NULL), &err);
	v = out && !err ? WMGetFromPLArray(out, 0) : NULL;
	CHECK(v && WMIsPLArray(v) && WMGetPropListItemCount(v) == 4);
	if (v && WMIsPLArray(v) && WMGetPropListItemCount(v) == 4) {
		WMPropList *p = WMGetFromPLArray(v, 1), *c = WMGetFromPLArray(v, 2);

		CHECK(WMIsPLData(p) && WMGetPLDataLength(p) == AES_BLOCK && WMIsPLData(c));
		CHECK(WMGetPLDataLength(c) != 12 || memcmp(WMGetPLDataBytes(c), "encrypted-pw", 12) != 0);	/* not as it is */
		opened = WMIsPLData(p) && WMGetPLDataLength(p) == AES_BLOCK ?
			aes128_cbc_decrypt(key, WMGetPLDataBytes(p), WMGetPLDataBytes(c), (size_t)WMGetPLDataLength(c), &m) : NULL;
		CHECK(opened && m == 12 && memcmp(opened, "encrypted-pw", 12) == 0);
		wfree(opened);
	}
	if (out)
		WMReleasePropList(out);
	/* GetSecrets the same */
	out = call(BASE, "org.freedesktop.Secret.Service", "GetSecrets", "aoo",
		   WMCreatePLArray(WMCreatePLArray(WMCreatePLString(item), NULL), WMCreatePLString(session), NULL), &err);
	all = out && !err ? WMGetFromPLArray(out, 0) : NULL;
	CHECK(all && WMIsPLDictionary(all) && WMGetPropListItemCount(all) == 1);
	if (out)
		WMReleasePropList(out);
	/* not whole blocks, or no IV: not sealed by the session, refused */
	sealed = aes128_cbc_encrypt(key, (const unsigned char *)"x", 1, iv, &n);
	secret = WMCreatePLArray(WMCreatePLString(session), WMCreatePLDataWithBytes(iv, AES_BLOCK),
				 WMCreatePLDataWithBytes(sealed, (unsigned)n - 1), WMCreatePLString("text/plain"), NULL);
	out = call(item, "org.freedesktop.Secret.Item", "SetSecret", "(oayays)", WMCreatePLArray(secret, NULL), &err);
	CHECK(err);
	if (out)
		WMReleasePropList(out);
	secret = WMCreatePLArray(WMCreatePLString(session), WMCreatePLDataWithBytes((const unsigned char *)"", 0),
				 WMCreatePLDataWithBytes(sealed, (unsigned)n), WMCreatePLString("text/plain"), NULL);
	wfree(sealed);
	out = call(item, "org.freedesktop.Secret.Item", "SetSecret", "(oayays)", WMCreatePLArray(secret, NULL), &err);
	CHECK(err);
	if (out)
		WMReleasePropList(out);
	/* a public key of 1: refused */
	{
		unsigned char one = 1;

		out = call(BASE, "org.freedesktop.Secret.Service", "OpenSession", "sv",
			   WMCreatePLArray(WMCreatePLString(DH_ALGORITHM), WMDBusVariant("ay", WMCreatePLDataWithBytes(&one, 1)), NULL),
			   &err);
		CHECK(err);
		if (out)
			WMReleasePropList(out);
	}
	/* deleted, not to change what the others count */
	out = call(item, "org.freedesktop.Secret.Item", "Delete", "", NULL, &err);
	CHECK(!err);
	if (out)
		WMReleasePropList(out);
	sodium_memzero(key, sizeof(key));
	wfree(item);
	wfree(session);
}

/* secret-tool (libsecret), which opens the encrypted session first: a password kept, then found */
static void secretTool(void)
{
	char cmd[512], buf[128];
	FILE *f;
	size_t n;

	if (system("command -v secret-tool >/dev/null 2>&1") != 0) {
		printf("  (secret-tool not installed: libsecret not checked)\n");
		return;
	}
	snprintf(cmd, sizeof(cmd), "printf 'from-libsecret' | secret-tool store --label='libsecret test' wmtest yes 2>&1");
	CHECK(system(cmd) == 0);
	f = popen("secret-tool lookup wmtest yes 2>/dev/null", "r");
	n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
	buf[n] = 0;
	if (f)
		pclose(f);
	CHECK_STR(buf, "from-libsecret");
	CHECK(system("secret-tool clear wmtest yes 2>/dev/null") == 0);
}

/* --- the tests ----------------------------------------------------------------------- */

static void testLogin(void)
{
	WMPropList *out, *rule;
	Bool err;
	char *prompt, *d;

	CHECK(startBus());
	/* wdm: the login's password on the input; the daemon waits for the session */
	CHECK_INT(run("loginpw", "--login", "--keyring", keyring, True), 0);
	CHECK(controlReady());
	/* the session's wmsecrets: hands the bus to it, then leaves */
	CHECK_INT(run(NULL, "--keyring", keyring, NULL, True), 0);

	/* wmfiles' client: kept, found, replaced, another not found */
	answers = 0;
	W_SecretStore(URI, "Home server", "pw1", done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(why, "");
	answers = 0;
	W_SecretLookup(URI, done, NULL);
	waitAnswer();
	CHECK_STR(got, "pw1");
	answers = 0;
	W_SecretStore(URI, "Home server", "pw2", done, NULL);
	waitAnswer();
	answers = 0;
	W_SecretLookup(URI, done, NULL);
	waitAnswer();
	CHECK_STR(got, "pw2");
	answers = 0;
	W_SecretLookup("smb://nas/share", done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "");

	/* raw: one item, unlocked; locked: searched as locked; Unlock a prompt, dismissed without a display */
	raw = WMDBusOpenSession();
	CHECK(raw != NULL);
	if (raw == NULL)
		return;
	rule = WMCreatePLArray(WMCreatePLString("type='signal',interface='org.freedesktop.Secret.Prompt'"), NULL);
	WMDBusCall(raw, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", rule);
	WMReleasePropList(rule);
	out = call(BASE, "org.freedesktop.Secret.Service", "SearchItems", "a{ss}", uriAttrs(), &err);
	CHECK(!err && countOf(out, 0) == 1 && countOf(out, 1) == 0);
	if (out)
		WMReleasePropList(out);
	out = call(BASE "/collection/login", "org.freedesktop.DBus.Properties", "Get", "ss",
		   WMCreatePLArray(WMCreatePLString("org.freedesktop.Secret.Collection"), WMCreatePLString("Locked"), NULL), &err);
	CHECK(!err && strcmp(stringOf(out, 0), "NO") == 0);
	if (out)
		WMReleasePropList(out);
	encryptedSession();
	secretTool();
	out = call(BASE, "org.freedesktop.Secret.Service", "Lock", "ao",
		   WMCreatePLArray(WMCreatePLArray(WMCreatePLString(BASE "/collection/login"), NULL), NULL), &err);
	CHECK(!err);
	if (out)
		WMReleasePropList(out);
	out = call(BASE, "org.freedesktop.Secret.Service", "SearchItems", "a{ss}", uriAttrs(), &err);
	CHECK(!err && countOf(out, 0) == 0 && countOf(out, 1) == 1);
	if (out)
		WMReleasePropList(out);
	out = call(BASE, "org.freedesktop.Secret.Service", "Unlock", "ao",
		   WMCreatePLArray(WMCreatePLArray(WMCreatePLString(BASE "/collection/login"), NULL), NULL), &err);
	prompt = wstrdup(stringOf(out, 1));
	CHECK(!err && countOf(out, 0) == 0 && strncmp(prompt, BASE "/prompt/", strlen(BASE "/prompt/")) == 0);
	if (out)
		WMReleasePropList(out);
	out = call(prompt, "org.freedesktop.Secret.Prompt", "Prompt", "s", WMCreatePLArray(WMCreatePLString(""), NULL), &err);
	CHECK(!err);
	if (out)
		WMReleasePropList(out);
	d = completed(prompt);
	CHECK_STR(d, "YES");	/* no display: dismissed */
	wfree(d);
	wfree(prompt);
	/* an algorithm that is not offered */
	out = call(BASE, "org.freedesktop.Secret.Service", "OpenSession", "sv",
		   WMCreatePLArray(WMCreatePLString("rsa-nothing"), WMDBusVariant("s", WMCreatePLString("")), NULL), &err);
	CHECK(err);
	if (out)
		WMReleasePropList(out);
	WMDBusClose(raw);
	raw = NULL;
	stopBus();
}

/* the keyring sealed with "loginpw", the login now another password: served locked, a prompt asked */
static void testPasswordChanged(void)
{
	CHECK(startBus());
	CHECK_INT(run("newpw", "--login", "--keyring", keyring, True), 0);
	CHECK(controlReady());
	CHECK_INT(run(NULL, "--keyring", keyring, NULL, True), 0);
	answers = 0;
	W_SecretLookup(URI, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK_STR(got, "");	/* the prompt dismissed: nothing given */
	CHECK(why[0] != 0);
	stopBus();
}

/* a session without wdm: the session's wmsecrets is the daemon, locked */
static void testWithoutLogin(void)
{
	char path[320];
	int i;

	CHECK(startBus());
	snprintf(path, sizeof(path), "%s/run/wmsecrets/control", work);
	unlink(path);
	CHECK_INT(run(NULL, "--keyring", keyring, NULL, False), -1);
	/* serving: a search answered (locked) */
	answers = 0;
	for (i = 0; i < 100; i++)
		pause_ms(10);
	W_SecretLookup(URI, done, NULL);
	waitAnswer();
	CHECK_INT(answers, 1);
	CHECK(strstr(why, "No keyring") == NULL);	/* a keyring answered */
	stopBus();
}

int main(void)
{
	char cmd[400], run_[300];

	if (system("command -v dbus-daemon >/dev/null 2>&1") != 0) {
		printf("%-30s skipped: no dbus-daemon\n", __FILE__);
		return 0;
	}
	WMInitializeApplication("test_service", NULL, NULL);
	snprintf(work, sizeof(work), "/tmp/wmsecrets-service-%ld", (long)getpid());
	mkdir(work, 0700);
	snprintf(run_, sizeof(run_), "%s/run", work);
	mkdir(run_, 0700);
	snprintf(keyring, sizeof(keyring), "%s/keyring", work);
	setenv("XDG_RUNTIME_DIR", run_, 1);
	setenv("WMSECRETS_TEST_FAST", "1", 1);
	unsetenv("WAYLAND_DISPLAY");
	signal(SIGPIPE, SIG_IGN);
	RUN(testLogin);
	RUN(testPasswordChanged);
	RUN(testWithoutLogin);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", work);
	if (system(cmd) != 0)
		fprintf(stderr, "could not remove %s\n", work);
	return testsDone();
}
