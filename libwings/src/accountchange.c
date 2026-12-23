/*
 * accountchange.c -- one's own account changed: the full name and the
 * picture through the system's accounts service, the password through
 * passwd (WAccounts.h)
 *
 * The accounts service (org.freedesktop.Accounts) is asked on the system
 * bus: FindUserByName gives the account's object, SetRealName and
 * SetIconFile change it; polkit lets an active session change its own.
 *
 * The password is passwd's to change: it is run on a pseudo-terminal of
 * its own (posix_openpt), as a person at a terminal would, in the C locale
 * so that its prompts can be told by their words: the current password,
 * the new one, the new one again. A prompt asked a second time means it
 * refused the answer (the current one wrong, the new one too simple), and
 * what it said before asking again is the reason.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "WINGsP.h"
#include <WINGs/WAccounts.h>
#include "xkbmap.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define ACCOUNTS "org.freedesktop.Accounts"
#define ACCOUNTS_PATH "/org/freedesktop/Accounts"
#define ACCOUNTS_USER "org.freedesktop.Accounts.User"
#define PASSWD_TIMEOUT_MS 15000	/* passwd silent this long: given up */
typedef enum { ASK_CURRENT, ASK_NEW, ASK_AGAIN } Ask;
#define OUTPUT_MAX 2048

/* --- the accounts service ------------------------------------------------------ */

static void setError(char *error, size_t size, const char *text)
{
	if (error && size)
		snprintf(error, size, "%s", text ? text : "");
}

/* a call and its reply's arguments (new), NULL with the reason */
static WMPropList *call(WMDBus *bus, const char *path, const char *iface, const char *member, const char *signature,
			WMPropList *args, char *error, size_t size)
{
	unsigned serial = WMDBusCallInteractive(bus, ACCOUNTS, path, iface, member, signature, args);

	if (serial == 0) {
		setError(error, size, _("The accounts service could not be asked."));
		return NULL;
	}
	for (;;) {
		WMDBusMessage *msg = WMDBusRead(bus);
		WMPropList *out;

		if (msg == NULL) {
			setError(error, size, _("The system bus is gone."));
			return NULL;
		}
		if (WMDBusMessageReplySerial(msg) != serial) {
			WMDBusFreeMessage(msg);
			continue;
		}
		out = WMDBusMessageArguments(msg);
		if (WMDBusMessageIsError(msg)) {
			WMPropList *first = out && WMGetPropListItemCount(out) > 0 ? WMGetFromPLArray(out, 0) : NULL;

			setError(error, size, first && WMIsPLString(first) ? WMGetFromPLString(first)
									  : _("The accounts service refused it."));
			if (out)
				WMReleasePropList(out);
			WMDBusFreeMessage(msg);
			return NULL;
		}
		WMDBusFreeMessage(msg);
		return out ? out : WMCreatePLArray(NULL);
	}
}

/* the account's object on the bus, new string */
static char *userPath(WMDBus *bus, const char *name, char *error, size_t size)
{
	WMPropList *args = WMCreatePLArray(WMCreatePLString(name), NULL);
	WMPropList *out = call(bus, ACCOUNTS_PATH, ACCOUNTS, "FindUserByName", "s", args, error, size);
	char *path = NULL;

	WMReleasePropList(args);
	if (out && WMGetPropListItemCount(out) > 0 && WMIsPLString(WMGetFromPLArray(out, 0)))
		path = wstrdup(WMGetFromPLString(WMGetFromPLArray(out, 0)));
	if (out)
		WMReleasePropList(out);
	return path;
}

static Bool setOnUser(const char *name, const char *member, const char *value, char *error, size_t size)
{
	WMDBus *bus = WMDBusOpenSystem();
	char *path;
	Bool ok = False;

	if (bus == NULL) {
		setError(error, size, _("There is no system bus."));
		return False;
	}
	path = userPath(bus, name, error, size);
	if (path) {
		WMPropList *args = WMCreatePLArray(WMCreatePLString(value), NULL);
		WMPropList *out = call(bus, path, ACCOUNTS_USER, member, "s", args, error, size);

		ok = out != NULL;
		if (out)
			WMReleasePropList(out);
		WMReleasePropList(args);
		wfree(path);
	}
	WMDBusClose(bus);
	return ok;
}

Bool WMAccountsServiceAvailable(void)
{
	WMDBus *bus = WMDBusOpenSystem();
	char *path, *me = getenv("USER");
	Bool ok;

	if (bus == NULL)
		return False;
	path = me ? userPath(bus, me, NULL, 0) : NULL;
	ok = path != NULL;
	wfree(path);
	WMDBusClose(bus);
	return ok;
}

Bool WMSetAccountRealName(const char *name, const char *realName, char *error, size_t size)
{
	if (name == NULL || realName == NULL || strchr(realName, ':') || strchr(realName, '\n')) {
		setError(error, size, _("A name cannot hold a colon or a new line."));
		return False;
	}
	return setOnUser(name, "SetRealName", realName, error, size);
}

/*
 * The accounts service copies the file as it is, and every login screen
 * reads it: a picture in another format than PNG or JPEG (an SVG of the
 * pictures offered) is given as a PNG, its middle square at this size.
 */
#define SERVICE_PICTURE_SIZE 256

Bool WMSetAccountServicePicture(const char *name, const char *file, char *error, size_t size)
{
	const char *format = file && *file ? RGetImageFileFormat(file) : NULL;
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char *png = NULL;
	RImage *img;
	Bool ok;
	int fd;

	if (name == NULL)
		return False;
	if (format && strcmp(format, "PNG") != 0 && strcmp(format, "JPEG") != 0 &&
	    (img = WMLoadUserPicture(file, SERVICE_PICTURE_SIZE)) != NULL) {
		png = wstrprintf("%s/picture-XXXXXX", dir && *dir ? dir : "/tmp");
		fd = mkstemp(png);
		if (fd >= 0) {
			close(fd);
			chmod(png, 0644);	/* the service reads it */
		}
		if (fd < 0 || !RSaveImage(img, png, "PNG")) {
			if (fd >= 0)
				unlink(png);
			wfree(png);
			png = NULL;
		}
		RReleaseImage(img);
	}
	/* an empty file name: no picture */
	ok = setOnUser(name, "SetIconFile", png ? png : file ? file : "", error, size);
	if (png) {
		unlink(png);	/* copied by the service */
		wfree(png);
	}
	return ok;
}

/* --- the password ------------------------------------------------------------------- */

static char *passwdProgram;

void W_SetPasswdProgram(const char *program)
{
	wfree(passwdProgram);
	passwdProgram = program ? wstrdup(program) : NULL;
}

/* the last line passwd wrote that is not a prompt: its reason */
static void lastLine(const char *out, char *error, size_t size)
{
	const char *end = out + strlen(out), *start;

	while (end > out && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
		end--;
	start = end;
	while (start > out && start[-1] != '\n')
		start--;
	if (error && size)
		snprintf(error, size, "%.*s", (int)(end - start), start);
}

/* the output ends with a prompt waiting for an answer */
static Bool prompting(const char *out)
{
	size_t n = strlen(out);

	while (n > 0 && out[n - 1] == ' ')
		n--;
	return n > 0 && out[n - 1] == ':';
}

/* what a prompt asks: the new password again, the new one, else the current one */
static Ask promptKind(const char *out)
{
	const char *line = strrchr(out, '\n');
	char lower[OUTPUT_MAX];
	size_t i;

	line = line ? line + 1 : out;
	for (i = 0; line[i] && i + 1 < sizeof(lower); i++)
		lower[i] = (char)tolower((unsigned char)line[i]);
	lower[i] = 0;
	if (strstr(lower, "retype") || strstr(lower, "again") || strstr(lower, "re-enter") || strstr(lower, "repeat"))
		return ASK_AGAIN;
	if (strstr(lower, "new"))
		return ASK_NEW;
	return ASK_CURRENT;
}

Bool WMChangeOwnPassword(const char *current, const char *password, char *error, size_t size)
{
	char out[OUTPUT_MAX];
	int master, status = 0, asked[ASK_AGAIN + 1] = { 0 };
	size_t len = 0;
	pid_t pid;
	Bool refused = False;

	setError(error, size, "");
	master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0 || ptsname(master) == NULL) {
		if (master >= 0)
			close(master);
		setError(error, size, _("No terminal for passwd."));
		return False;
	}
	pid = fork();
	if (pid == 0) {
		int slave;
		struct termios t;

		setsid();
		slave = open(ptsname(master), O_RDWR);
		if (slave < 0)
			_exit(127);
#ifdef TIOCSCTTY
		ioctl(slave, TIOCSCTTY, 0);	/* its controlling terminal on the BSDs too */
#endif
		/* the passwords typed are not written back */
		if (tcgetattr(slave, &t) == 0) {
			t.c_lflag &= ~(tcflag_t)ECHO;
			tcsetattr(slave, TCSANOW, &t);
		}
		dup2(slave, 0);
		dup2(slave, 1);
		dup2(slave, 2);
		if (slave > 2)
			close(slave);
		close(master);
		setenv("LC_ALL", "C", 1);
		setenv("LANG", "C", 1);
		if (passwdProgram)
			execl(passwdProgram, passwdProgram, (char *)NULL);
		else
			execlp("passwd", "passwd", (char *)NULL);
		_exit(127);
	}
	if (pid < 0) {
		close(master);
		setError(error, size, _("passwd could not be run."));
		return False;
	}
	out[0] = 0;
	for (;;) {
		struct pollfd p = { master, POLLIN, 0 };
		const char *answer;
		Ask kind;
		ssize_t n;

		if (poll(&p, 1, PASSWD_TIMEOUT_MS) <= 0) {
			setError(error, size, _("passwd did not answer."));
			refused = True;
			break;
		}
		n = read(master, out + len, sizeof(out) - len - 1);
		if (n <= 0)
			break;	/* it ended (EIO on Linux once the other side closed) */
		len += (size_t)n;
		out[len] = 0;
		if (!prompting(out))
			continue;
		kind = promptKind(out);
		if (asked[kind]) {
			/* asked again: refused; what it said before asking is why */
			char *prompt = strrchr(out, '\n');

			if (prompt)
				*prompt = 0;
			lastLine(out, error, size);
			if (error && size && *error == 0)
				setError(error, size, kind == ASK_CURRENT ? _("The current password is wrong.")
									  : _("The new password was refused."));
			refused = True;
			break;
		}
		asked[kind] = 1;
		if (kind == ASK_NEW)
			asked[ASK_AGAIN] = 0;	/* a new one asked anew: it is retyped again */
		answer = kind == ASK_CURRENT ? current : password;
		if (write(master, answer, strlen(answer)) < 0 || write(master, "\n", 1) < 0) {
			refused = True;
			break;
		}
		len = 0;
		out[0] = 0;
	}
	if (refused)
		kill(pid, SIGTERM);
	close(master);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!refused && WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return True;
	if (error && size && *error == 0) {
		lastLine(out, error, size);
		if (*error == 0)
			setError(error, size, _("The password was not changed."));
	}
	return False;
}

/* --- accounts made and removed ------------------------------------------------------- */

#define MAX_ACCOUNT_NAME 32
#define ACCOUNT_STANDARD 0	/* AccountsService's account types */
#define ACCOUNT_ADMINISTRATOR 1
#define SALT_LENGTH 16
#define SALT_PREFIX "$6$"	/* SHA-512, which every crypt knows */
#define SALT_CHARS "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"

Bool WMIsValidAccountName(const char *name)
{
	size_t i;

	if (name == NULL || !(name[0] >= 'a' && name[0] <= 'z'))
		return False;
	for (i = 0; name[i]; i++)
		if (i >= MAX_ACCOUNT_NAME ||
		    !((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_' || name[i] == '-'))
			return False;
	return True;
}

/*
 * The ASCII letter a Latin letter is written on, from X's keysym names: an
 * accented letter is named after it (aacute, Ccedilla, scaron, oslash),
 * and it is a letter when another name of its other case exists (Aacute).
 * 0: not a Latin letter (a sign, another script, whose names have a _).
 */
static int latinBase(unsigned int ucs)
{
	unsigned long sym = 0;
	int i, j;

	if (ucs < 0x80)
		return isalpha((int)ucs) ? tolower((int)ucs) : 0;
	if (ucs <= 0xff) {
		sym = ucs;
	} else {
		for (i = 0; i < W_KeysymUcsCount && sym == 0; i++)
			if (W_KeysymUcsTable[i].ucs == ucs)
				sym = W_KeysymUcsTable[i].sym;
		if (sym == 0)
			return 0;
	}
	for (i = 0; i < W_KeysymNameCount; i++) {
		const char *name = W_KeysymNames[i].name;

		if (W_KeysymNames[i].sym != sym || strchr(name, '_') || !isalpha((unsigned char)name[0]) || name[1] == 0)
			continue;
		for (j = 0; j < W_KeysymNameCount; j++)
			if (strcasecmp(W_KeysymNames[j].name, name) == 0 && strcmp(W_KeysymNames[j].name, name) != 0)
				return tolower((unsigned char)name[0]);
	}
	return 0;
}

char *WMSuggestAccountName(const char *realName)
{
	char *login = wmalloc(MAX_ACCOUNT_NAME + 1);
	size_t len = realName ? strlen(realName) : 0, at = 0, n = 0;

	while (at < len && n < MAX_ACCOUNT_NAME) {
		unsigned int ucs;
		int bytes = wutf8_decode(realName + at, len - at, &ucs), c;

		if (bytes <= 0)
			break;
		at += (size_t)bytes;
		if (ucs == ' ' || ucs == '\t' || ucs == 0xa0) {
			if (n > 0)
				break;	/* the first word only */
			continue;
		}
		c = latinBase(ucs);
		if (c == 0 && n > 0 && ((ucs >= '0' && ucs <= '9') || ucs == '_' || ucs == '-'))
			c = (int)ucs;	/* after a letter: a login's first is one */
		if (c)
			login[n++] = (char)c;
	}
	login[n] = 0;
	return login;
}

/* the system's crypt, opened at run time (libxcrypt or libcrypt); NULL: none */
static char *(*cryptFunction(void))(const char *, const char *)
{
	static const char *const libraries[] = { "libcrypt.so.2", "libcrypt.so.1", "libcrypt.so" };
	static char *(*fn)(const char *, const char *);
	size_t i;

	for (i = 0; fn == NULL && i < sizeof(libraries) / sizeof(libraries[0]); i++) {
		void *lib = dlopen(libraries[i], RTLD_NOW | RTLD_LOCAL), *sym;

		if (lib && (sym = dlsym(lib, "crypt")) != NULL)
			memcpy(&fn, &sym, sizeof(sym));
	}
	return fn;
}

/* the password hashed as /etc/shadow keeps it, a random salt; new string or NULL */
static char *hashPassword(const char *password)
{
	char *(*cr)(const char *, const char *) = cryptFunction();
	unsigned char random[SALT_LENGTH];
	char salt[sizeof(SALT_PREFIX) + SALT_LENGTH + 1];
	const char *hash;
	int fd = open("/dev/urandom", O_RDONLY), i;

	if (cr == NULL || fd < 0 || read(fd, random, sizeof(random)) != (ssize_t)sizeof(random)) {
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	close(fd);
	snprintf(salt, sizeof(salt), "%s", SALT_PREFIX);
	for (i = 0; i < SALT_LENGTH; i++)
		salt[strlen(SALT_PREFIX) + (size_t)i] = SALT_CHARS[random[i] % (sizeof(SALT_CHARS) - 1)];
	salt[strlen(SALT_PREFIX) + SALT_LENGTH] = '$';
	salt[strlen(SALT_PREFIX) + SALT_LENGTH + 1] = 0;
	hash = cr(password, salt);
	return hash && hash[0] == '$' ? wstrdup(hash) : NULL;
}

Bool WMCreateAccount(const char *name, const char *realName, Bool administrator, const char *password, char *error,
		     size_t size)
{
	WMDBus *bus;
	WMPropList *args, *out;
	char type[8], *path = NULL;
	Bool ok = False;

	if (!WMIsValidAccountName(name)) {
		setError(error, size, _("A login name: small letters, digits, _ and -, a letter first."));
		return False;
	}
	if ((bus = WMDBusOpenSystem()) == NULL) {
		setError(error, size, _("There is no system bus."));
		return False;
	}
	snprintf(type, sizeof(type), "%d", administrator ? ACCOUNT_ADMINISTRATOR : ACCOUNT_STANDARD);
	args = WMCreatePLArray(WMCreatePLString(name), WMCreatePLString(realName ? realName : ""), WMCreatePLString(type),
			       NULL);
	out = call(bus, ACCOUNTS_PATH, ACCOUNTS, "CreateUser", "ssi", args, error, size);
	WMReleasePropList(args);
	if (out && WMGetPropListItemCount(out) > 0 && WMIsPLString(WMGetFromPLArray(out, 0)))
		path = wstrdup(WMGetFromPLString(WMGetFromPLArray(out, 0)));
	if (out)
		WMReleasePropList(out);
	if (path && password && *password) {
		char *hash = hashPassword(password);

		if (hash == NULL) {
			setError(error, size, _("The account was made, but its password could not be set (no crypt)."));
		} else {
			args = WMCreatePLArray(WMCreatePLString(hash), WMCreatePLString(""), NULL);
			out = call(bus, path, ACCOUNTS_USER, "SetPassword", "ss", args, error, size);
			ok = out != NULL;
			if (out)
				WMReleasePropList(out);
			WMReleasePropList(args);
			wfree(hash);
		}
	} else if (path) {
		/* no password now: chosen at the first login */
		args = WMCreatePLArray(WMCreatePLString("1"), NULL);
		out = call(bus, path, ACCOUNTS_USER, "SetPasswordMode", "i", args, error, size);
		ok = out != NULL;
		if (out)
			WMReleasePropList(out);
		WMReleasePropList(args);
	}
	wfree(path);
	WMDBusClose(bus);
	return ok;
}

Bool WMSetAccountPassword(const char *name, const char *password, char *error, size_t size)
{
	WMDBus *bus;
	WMPropList *args, *out;
	char *path, *hash;
	Bool ok = False;

	if (name == NULL || password == NULL || *password == 0) {
		setError(error, size, _("Type a password."));
		return False;
	}
	if ((hash = hashPassword(password)) == NULL) {
		setError(error, size, _("The password could not be set (no crypt)."));
		return False;
	}
	if ((bus = WMDBusOpenSystem()) == NULL) {
		setError(error, size, _("There is no system bus."));
		wfree(hash);
		return False;
	}
	path = userPath(bus, name, error, size);
	if (path) {
		/* hashed here: the service writes it to the shadow file as it is */
		args = WMCreatePLArray(WMCreatePLString(hash), WMCreatePLString(""), NULL);
		out = call(bus, path, ACCOUNTS_USER, "SetPassword", "ss", args, error, size);
		ok = out != NULL;
		if (out)
			WMReleasePropList(out);
		WMReleasePropList(args);
		wfree(path);
	}
	memset(hash, 0, strlen(hash));
	wfree(hash);
	WMDBusClose(bus);
	return ok;
}

Bool WMDeleteAccount(long uid, Bool removeFiles, char *error, size_t size)
{
	WMDBus *bus = WMDBusOpenSystem();
	WMPropList *args, *out;
	char id[32];

	if (bus == NULL) {
		setError(error, size, _("There is no system bus."));
		return False;
	}
	snprintf(id, sizeof(id), "%ld", uid);
	args = WMCreatePLArray(WMCreatePLString(id), WMCreatePLString(removeFiles ? "YES" : "NO"), NULL);
	out = call(bus, ACCOUNTS_PATH, ACCOUNTS, "DeleteUser", "xb", args, error, size);
	WMReleasePropList(args);
	if (out)
		WMReleasePropList(out);
	WMDBusClose(bus);
	return out != NULL;
}
