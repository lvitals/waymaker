/*
 * remote.c -- folders of other computers (SFTP, SMB, WebDAV), mounted by
 * the FUSE tools installed
 *
 * An address (sftp://user@host:port/path, smb://host/share/path,
 * dav://host/path, davs://..., ftp://host/path or ftps://...) mounted on a folder of the person's
 * ($XDG_RUNTIME_DIR/libwings/mounts, the cache's when there is none) by
 * sshfs for SFTP when it is there, else rclone for all of them; unmounted
 * by fusermount. The password, asked by the program, never goes on a
 * command line: sshfs reads it (password_stdin), rclone has it in its
 * environment, obscured as its configuration keeps them (rclone obscure,
 * given it on its input).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define __BSD_VISIBLE 1	/* SOCK_CLOEXEC, SOCK_NONBLOCK, IP_MULTICAST_TTL: the BSDs hide them from POSIX programs */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static Bool sshRoute(W_Remote *r, char **host, int *port, Bool *relayed);
static Bool sshKnows(const char *name, size_t n);
static char *sshConfigOf(W_Remote *r);
static char *askpassProgram;	/* this program, as ssh runs it to ask (NULL: it does not answer) */
static const char *sshGValue(const char *line, const char *key);

static Bool inPath(const char *program)
{
	const char *path = getenv("PATH");
	char *copy, *dir, *save = NULL;
	Bool found = False;

	if (path == NULL)
		return False;
	copy = wstrdup(path);
	for (dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
		char *full = wstrprintf("%s/%s", dir, program);

		found = access(full, X_OK) == 0;
		wfree(full);
	}
	wfree(copy);
	return found;
}

/* the options of ssh of r let go */
static void freeOptions(W_Remote *r)
{
	int i;

	for (i = 0; r->options && r->options[i]; i++)
		wfree(r->options[i]);
	wfree(r->options);
	r->options = NULL;
}

void W_RemoteFree(W_Remote *r)
{
	if (r == NULL)
		return;
	wfree(r->scheme);
	wfree(r->user);
	wfree(r->host);
	wfree(r->path);
	wfree(r->jump);
	freeOptions(r);
	wfree(r->domain);
	wfree(r);
}

/*
 * An option of ssh for r, as -o takes it: Name=value, another value of
 * the same name (its case aside) put in place of the one there
 */
void W_RemoteSetOption(W_Remote *r, const char *name, size_t nameLen, const char *value, size_t valueLen)
{
	char *option = wmalloc(nameLen + valueLen + 2);
	int n = 0;

	memcpy(option, name, nameLen);
	option[nameLen] = '=';
	memcpy(option + nameLen + 1, value, valueLen);
	option[nameLen + 1 + valueLen] = 0;
	for (; r->options && r->options[n]; n++) {
		if (strncasecmp(r->options[n], name, nameLen) == 0 && r->options[n][nameLen] == '=') {
			wfree(r->options[n]);
			r->options[n] = option;
			return;
		}
	}
	r->options = wrealloc(r->options, sizeof(char *) * (size_t)(n + 2));
	r->options[n] = option;
	r->options[n + 1] = NULL;
}

/* %XX made bytes again: new */
static char *unescaped(const char *s, size_t n)
{
	char *out = wmalloc(n + 1), *o = out;
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == '%' && i + 2 < n + 1 && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
			char hex[3] = { s[i + 1], s[i + 2], 0 };

			*o++ = (char)strtol(hex, NULL, 16);
			i += 2;
		} else {
			*o++ = s[i];
		}
	}
	*o = 0;
	return out;
}

/*
 * The connection parameters of the user part of an sftp address,
 * user;name=value,name=value (the SSH URI draft,
 * draft-ietf-secsh-scp-sftp-ssh-uri): options of ssh by their names
 * (ssh_config(5)), ProxyJump the computers it is reached through
 */
static void readParameters(W_Remote *r, const char *s, size_t n)
{
	const char *end = s + n;

	while (s < end) {
		const char *comma = memchr(s, ',', (size_t)(end - s)), *eq;

		if (comma == NULL)
			comma = end;
		eq = memchr(s, '=', (size_t)(comma - s));
		if (eq && eq > s && comma > eq + 1) {
			char *name = unescaped(s, (size_t)(eq - s)), *value = unescaped(eq + 1, (size_t)(comma - eq - 1));

			if (strcasecmp(name, "proxyjump") == 0) {
				wfree(r->jump);
				r->jump = value;
				value = NULL;
			} else {
				W_RemoteSetOption(r, name, strlen(name), value, strlen(value));
			}
			wfree(name);
			wfree(value);
		}
		s = comma + 1;
	}
}

/*
 * scheme://[user[;parameters]@]host[:port][/path]: sftp (ssh), smb
 * (smb://[domain;]user@...), dav (http), davs (https), ftp, ftps (FTP
 * over TLS); the host may be an [IPv6 address]; NULL when it is none of
 * them
 */
W_Remote *W_RemoteParse(const char *uri)
{
	const char *p, *host, *slash, *at, *colon;
	W_Remote *r;
	static const char *const schemes[] = { "sftp", "ssh", "smb", "dav", "davs", "ftp", "ftps", NULL };
	int i;

	if (uri == NULL || (p = strstr(uri, "://")) == NULL)
		return NULL;
	for (i = 0; schemes[i]; i++)
		if ((size_t)(p - uri) == strlen(schemes[i]) && strncasecmp(uri, schemes[i], strlen(schemes[i])) == 0)
			break;
	if (schemes[i] == NULL)
		return NULL;
	r = wmalloc(sizeof(W_Remote));
	r->scheme = wstrdup(strcmp(schemes[i], "ssh") == 0 ? "sftp" : schemes[i]);
	host = p + 3;
	slash = strchr(host, '/');
	if (slash == NULL)
		slash = host + strlen(host);
	at = memchr(host, '@', (size_t)(slash - host));
	if (at) {
		const char *semi = memchr(host, ';', (size_t)(at - host));

		if (semi && strcmp(r->scheme, "sftp") == 0) {
			readParameters(r, semi + 1, (size_t)(at - semi - 1));
			if (semi > host)
				r->user = unescaped(host, (size_t)(semi - host));
		} else if (semi && strcmp(r->scheme, "smb") == 0) {
			/* smb://domain;user@host (the SMB URI draft, draft-crhertel-smb-url) */
			if (semi > host)
				r->domain = unescaped(host, (size_t)(semi - host));
			if (at > semi + 1)
				r->user = unescaped(semi + 1, (size_t)(at - semi - 1));
		} else {
			r->user = unescaped(host, (size_t)(at - host));
		}
		host = at + 1;
	}
	if (*host == '[' && (colon = memchr(host, ']', (size_t)(slash - host))) != NULL) {
		/* [IPv6 address] (RFC 3986): the address without its brackets */
		r->host = wstrndup(host + 1, (size_t)(colon - host - 1));
		if (colon[1] == ':')
			r->port = atoi(colon + 2);
	} else if ((colon = memchr(host, ':', (size_t)(slash - host))) != NULL) {
		r->port = atoi(colon + 1);
		r->host = wstrndup(host, (size_t)(colon - host));
	} else {
		r->host = wstrndup(host, (size_t)(slash - host));
	}
	r->path = *slash ? unescaped(slash, strlen(slash)) : wstrdup("/");
	if (*r->host == 0) {
		W_RemoteFree(r);
		return NULL;
	}
	return r;
}

/*
 * The words of a line as a shell splits them: by blanks, '...' and "..."
 * kept whole, \ taking the character after it. New, ended by NULL.
 */
static char **wordsOf(const char *line)
{
	char **words = wmalloc(sizeof(char *) * (strlen(line) / 2 + 2)), *word = NULL;
	size_t n = 0, len = 0;
	char quote = 0;

	for (;; line++) {
		char c = *line;

		if (c == 0 || (!quote && isspace((unsigned char)c))) {
			if (word) {
				word[len] = 0;
				words[n++] = word;
				word = NULL;
				len = 0;
			}
			if (c == 0)
				break;
			continue;
		}
		if (word == NULL)
			word = wmalloc(strlen(line) + 1);
		if (quote && c == quote) {
			quote = 0;
		} else if (!quote && (c == '\'' || c == '"')) {
			quote = c;
		} else if (c == '\\' && quote != '\'' && line[1]) {
			word[len++] = *++line;
		} else {
			word[len++] = c;
		}
	}
	wfree(word);
	words[n] = NULL;
	return words;
}

static void freeWords(char **words)
{
	int i;

	for (i = 0; words[i]; i++)
		wfree(words[i]);
	wfree(words);
}

/* what a command line says: the server, and the password when it gives one */
typedef struct {
	W_Remote *r;
	char *password;	/* new, NULL: none given */
	const char *positional[16];	/* the words not options, in order */
	int count;
	char *type;	/* mount -t: the kind of file system */
	char *dir;	/* smbclient -D: the folder of the share */
	char *workgroup;	/* smbclient -W: the domain when the user names none */
} Command;

static void setString(char **field, const char *value, size_t n)
{
	wfree(*field);
	*field = n ? wstrndup(value, n) : NULL;
}

/*
 * An option of ssh -o, "Name=value" or "Name value": ProxyJump, Port and
 * User in the parts of the address, the others kept as options of ssh.
 * onlySSH (sshfs -o, where FUSE's options and ssh's are mixed): only the
 * names that are ssh's (ssh_config(5)), as sshfs tells them apart.
 */
static void sshOptionOf(W_Remote *r, const char *option, size_t len, Bool onlySSH)
{
	size_t n = strcspn(option, "= \t");
	const char *value = option + n, *end = option + len;

	if (n > len || n == 0)
		return;
	while (value < end && (*value == '=' || *value == ' ' || *value == '\t'))
		value++;
	if (value >= end)
		return;
	if (n == strlen("ProxyJump") && strncasecmp(option, "ProxyJump", n) == 0) {
		if ((size_t)(end - value) != 4 || strncasecmp(value, "none", 4) != 0)
			setString(&r->jump, value, (size_t)(end - value));
	} else if (n == strlen("Port") && strncasecmp(option, "Port", n) == 0) {
		r->port = atoi(value);
	} else if (n == strlen("User") && strncasecmp(option, "User", n) == 0) {
		setString(&r->user, value, (size_t)(end - value));
	} else if (!onlySSH || sshKnows(option, n)) {
		W_RemoteSetOption(r, option, n, value, (size_t)(end - value));
	}
}

/*
 * The options of a list as FUSE and mount take them, "a=1,b,c=2" (\, a
 * comma of a value), each told to fn
 */
static void eachListed(Command *c, const char *list, void (*fn)(Command *c, const char *item, size_t n))
{
	char *item = wmalloc(strlen(list) + 1);
	size_t n = 0;

	for (;; list++) {
		if (*list == 0 || *list == ',') {
			if (n)
				fn(c, item, n);
			n = 0;
			if (*list == 0)
				break;
		} else if (*list == '\\' && list[1]) {
			item[n++] = *++list;
		} else {
			item[n++] = *list;
		}
		item[n] = 0;
	}
	wfree(item);
}

static void sshfsOption(Command *c, const char *item, size_t n)
{
	sshOptionOf(c->r, item, n, True);
}

/* an option of mount.cifs or of mount -o: the user, the password, the port */
static void mountOption(Command *c, const char *item, size_t n)
{
	const char *eq = memchr(item, '=', n);
	size_t k = eq ? (size_t)(eq - item) : n, vn = eq ? n - k - 1 : 0;

#define IS(name) (k == strlen(name) && strncasecmp(item, name, k) == 0)
	if (eq == NULL)
		return;
	if (IS("domain") || IS("dom") || IS("workgroup"))
		setString(&c->r->domain, eq + 1, vn);
	else if (IS("username") || IS("user"))
		setString(&c->r->user, eq + 1, vn);
	else if (IS("password") || IS("pass"))
		setString(&c->password, eq + 1, vn);
	else if (IS("port"))
		c->r->port = atoi(eq + 1);
#undef IS
}

/*
 * The user of smbclient -U, [DOMAIN\ or DOMAIN/]user[%password]: the
 * domain, the user, and the password after %
 */
static void smbUser(Command *c, const char *arg)
{
	const char *sep = strpbrk(arg, "\\/"), *user = sep ? sep + 1 : arg, *pct = strchr(user, '%');

	if (sep)
		setString(&c->r->domain, arg, (size_t)(sep - arg));
	setString(&c->r->user, user, pct ? (size_t)(pct - user) : strlen(user));
	if (pct)
		setString(&c->password, pct + 1, strlen(pct + 1));
}

/* the options a program has that the address has too: one at a time, the short letter or the long name */
typedef void OptionFn(Command *c, int letter, const char *name, const char *arg);

static void sshOption(Command *c, int letter, const char *name, const char *arg)
{
	(void)name;
	if (letter == 'J')
		setString(&c->r->jump, arg, strlen(arg));
	else if (letter == 'l')
		setString(&c->r->user, arg, strlen(arg));
	else if (letter == 'p')
		c->r->port = atoi(arg);
	else if (letter == 'o')
		sshOptionOf(c->r, arg, strlen(arg), False);
	else if (letter == 'i')
		W_RemoteSetOption(c->r, "IdentityFile", strlen("IdentityFile"), arg, strlen(arg));
}

/* sftp and scp: the port is -P, -l a speed */
static void sftpOption(Command *c, int letter, const char *name, const char *arg)
{
	(void)name;
	if (letter == 'J')
		setString(&c->r->jump, arg, strlen(arg));
	else if (letter == 'P')
		c->r->port = atoi(arg);
	else if (letter == 'o')
		sshOptionOf(c->r, arg, strlen(arg), False);
	else if (letter == 'i')
		W_RemoteSetOption(c->r, "IdentityFile", strlen("IdentityFile"), arg, strlen(arg));
}

static void sshfsOptions(Command *c, int letter, const char *name, const char *arg)
{
	(void)name;
	if (letter == 'p')
		c->r->port = atoi(arg);
	else if (letter == 'o')
		eachListed(c, arg, sshfsOption);
}

static void ftpOption(Command *c, int letter, const char *name, const char *arg)
{
	(void)name;
	if (letter == 'P')
		c->r->port = atoi(arg);
}

/* lftp: -p port, -u user[,password] */
static void lftpOption(Command *c, int letter, const char *name, const char *arg)
{
	(void)name;
	if (letter == 'p') {
		c->r->port = atoi(arg);
	} else if (letter == 'u') {
		const char *comma = strchr(arg, ',');

		setString(&c->r->user, arg, comma ? (size_t)(comma - arg) : strlen(arg));
		if (comma)
			setString(&c->password, comma + 1, strlen(comma + 1));
	}
}

static void smbclientOption(Command *c, int letter, const char *name, const char *arg)
{
	if (letter == 'U' || (name && strcmp(name, "user") == 0))
		smbUser(c, arg);
	else if (letter == 'p' || (name && strcmp(name, "port") == 0))
		c->r->port = atoi(arg);
	else if (letter == 'L' || (name && strcmp(name, "list") == 0))
		c->positional[c->count < 16 ? c->count++ : 15] = arg;	/* the server whose shares are listed */
	else if (letter == 'D' || (name && strcmp(name, "directory") == 0))
		setString(&c->dir, arg, strlen(arg));
	else if (letter == 'W' || (name && strcmp(name, "workgroup") == 0))
		setString(&c->workgroup, arg, strlen(arg));
}

static void mountOptions(Command *c, int letter, const char *name, const char *arg)
{
	if (letter == 'o' || (name && strcmp(name, "options") == 0))
		eachListed(c, arg, mountOption);
	else if (letter == 't' || (name && strcmp(name, "types") == 0))
		setString(&c->type, arg, strlen(arg));
}

static void cadaverOption(Command *c, int letter, const char *name, const char *arg)
{
	(void)c;
	(void)letter;
	(void)name;
	(void)arg;
}

/*
 * The words from i on, as getopt reads them: options (-x, -xVALUE or
 * -x VALUE for the letters of withArgument; --name=value, or --name value
 * for the names of longWithArgument) told to fn, the other words kept as
 * positional (up to most of them); once those are there, the first word
 * that is no option ends the line (the command given to the server).
 * "--" ends the options.
 */
static void scanWords(Command *c, char **words, int i, const char *withArgument, const char *const *longWithArgument,
		      int most, OptionFn *fn)
{
	Bool options = True;

	for (; words[i]; i++) {
		const char *w = words[i];
		size_t k;

		if (!options || w[0] != '-' || w[1] == 0) {
			if (c->count >= most)
				break;
			c->positional[c->count++] = w;
			continue;
		}
		if (strcmp(w, "--") == 0) {
			options = False;
			continue;
		}
		if (w[1] == '-') {
			const char *eq = strchr(w + 2, '=');
			char *name = eq ? wstrndup(w + 2, (size_t)(eq - w - 2)) : wstrdup(w + 2);
			const char *arg = eq ? eq + 1 : NULL;
			int j;

			for (j = 0; arg == NULL && longWithArgument && longWithArgument[j]; j++)
				if (strcmp(longWithArgument[j], name) == 0 && words[i + 1])
					arg = words[++i];
			if (arg)
				fn(c, 0, name, arg);
			wfree(name);
			continue;
		}
		/* letters joined (-4A), the last one's argument after it or in the next word */
		for (k = 1; w[k]; k++) {
			const char *arg;

			if (strchr(withArgument, w[k]) == NULL)
				continue;
			arg = w[k + 1] ? w + k + 1 : words[i + 1] ? words[++i] : NULL;
			if (arg)
				fn(c, w[k], NULL, arg);
			break;
		}
	}
}

/*
 * The kinds of address a URI scheme is (RFC 4918 WebDAV over http and
 * https; the SSH URI draft's ssh and sftp; smb and its older cifs)
 */
static const struct {
	const char *uri, *scheme;
} uriSchemes[] = {
	{ "sftp", "sftp" }, { "ssh", "sftp" }, { "scp", "sftp" },
	{ "smb", "smb" }, { "cifs", "smb" },
	{ "dav", "dav" }, { "webdav", "dav" }, { "http", "dav" },
	{ "davs", "davs" }, { "webdavs", "davs" }, { "https", "davs" },
	{ "ftp", "ftp" }, { "ftps", "ftps" },
};

/* a URI, scheme://[user[:password]@]host[:port][/path]: c->r of its kind, its password apart; False: none */
static Bool fromURI(Command *c, const char *uri)
{
	const char *sep = strstr(uri, "://"), *authority, *at, *colon;
	char *plain;
	W_Remote *r;
	size_t i, n;

	if (sep == NULL)
		return False;
	n = (size_t)(sep - uri);
	for (i = 0; i < sizeof(uriSchemes) / sizeof(uriSchemes[0]); i++)
		if (strlen(uriSchemes[i].uri) == n && strncasecmp(uri, uriSchemes[i].uri, n) == 0)
			break;
	if (i == sizeof(uriSchemes) / sizeof(uriSchemes[0]))
		return False;
	authority = sep + 3;
	n = strcspn(authority, "/");
	at = memchr(authority, '@', n);
	colon = at ? memchr(authority, ':', (size_t)(at - authority)) : NULL;
	if (colon) {
		/* user:password@: the password taken out of the address */
		wfree(c->password);
		c->password = unescaped(colon + 1, (size_t)(at - colon - 1));
		plain = wstrprintf("%s://%.*s%s", uriSchemes[i].scheme, (int)(colon - authority), authority, at);
	} else {
		plain = wstrprintf("%s://%s", uriSchemes[i].scheme, authority);
	}
	r = W_RemoteParse(plain);
	wfree(plain);
	if (r == NULL)
		return False;
	/* what the URI does not say, the options do */
	if (r->user == NULL) {
		r->user = c->r->user;
		c->r->user = NULL;
	}
	if (r->port == 0)
		r->port = c->r->port;
	if (r->jump == NULL) {
		r->jump = c->r->jump;
		c->r->jump = NULL;
	}
	if (r->domain == NULL) {
		r->domain = c->r->domain;
		c->r->domain = NULL;
	}
	if (c->r->options) {
		/* the options given before the URI, those it names itself winning */
		int i;

		for (i = 0; c->r->options[i]; i++) {
			const char *o = c->r->options[i], *eq = strchr(o, '=');
			int j;
			Bool named = False;

			for (j = 0; r->options && r->options[j] && !named; j++)
				named = strncasecmp(r->options[j], o, (size_t)(eq - o)) == 0 && r->options[j][eq - o] == '=';
			if (!named)
				W_RemoteSetOption(r, o, (size_t)(eq - o), eq + 1, strlen(eq + 1));
		}
	}
	W_RemoteFree(c->r);
	c->r = r;
	return True;
}

/*
 * A share as Windows writes it, \\host\share\folder, or as smbclient and
 * mount.cifs do, //host/share/folder: c->r an smb address; False: none
 */
static Bool fromShare(Command *c, const char *word)
{
	const char *host;
	size_t n;
	char *path, *p;

	if (!((word[0] == '\\' && word[1] == '\\') || (word[0] == '/' && word[1] == '/')))
		return False;
	host = word + 2;
	n = strcspn(host, "\\/");
	if (n == 0)
		return False;
	setString(&c->r->scheme, "smb", 3);
	setString(&c->r->host, host, n);
	path = wstrprintf("/%s", host[n] ? host + n + 1 : "");
	for (p = path; *p; p++)
		if (*p == '\\')
			*p = '/';
	while (strlen(path) > 1 && path[strlen(path) - 1] == '/')
		path[strlen(path) - 1] = 0;
	wfree(c->r->path);
	c->r->path = path;
	return True;
}

/*
 * The server of a word: a URI, a share (\\host\share), or [user@]host,
 * with :path after it when hostPath (scp, sftp, sshfs, ftp): only an
 * absolute path kept, the others being of the user's home, which an
 * address does not have. False: no server in it.
 */
static Bool fromWord(Command *c, const char *word, Bool hostPath)
{
	const char *at, *host, *colon;
	size_t n;

	if (word == NULL || *word == 0)
		return False;
	if (strstr(word, "://"))
		return fromURI(c, word);
	if (fromShare(c, word))
		return True;
	if ((at = strstr(word, "@[")) != NULL || word[0] == '[') {
		/* [user@][IPv6 address][:path] */
		const char *open = at ? at + 1 : word, *close = strchr(open, ']');

		if (close == NULL || close == open + 1)
			return False;
		if (at && at > word)
			setString(&c->r->user, word, (size_t)(at - word));
		setString(&c->r->host, open + 1, (size_t)(close - open - 1));
		if (hostPath && close[1] == ':' && close[2] == '/')
			setString(&c->r->path, close + 2, strlen(close + 2));
		return True;
	}
	colon = hostPath ? strchr(word, ':') : NULL;
	n = colon ? (size_t)(colon - word) : strlen(word);
	at = NULL;
	for (host = word; host < word + n; host++)
		if (*host == '@')
			at = host;
	host = at ? at + 1 : word;
	if (host >= word + n || memchr(host, '/', (size_t)(word + n - host)))
		return False;
	if (at && at > word)
		setString(&c->r->user, word, (size_t)(at - word));
	setString(&c->r->host, host, (size_t)(word + n - host));
	if (colon && colon[1] == '/')
		setString(&c->r->path, colon + 1, strlen(colon + 1));
	return True;
}

/* the long options of smbclient and of mount that take a value (smbclient --help, mount(8)) */
static const char *const smbclientLong[] = {
	"message", "ip-address", "list", "tar", "directory", "command", "send-buffer", "timeout", "port",
	"debuglevel", "configfile", "log-basename", "name-resolve", "socket-options", "max-protocol",
	"netbiosname", "workgroup", "user", "authentication-file", "scope", "option", "realm", "use-kerberos",
	"client-protection", NULL
};
static const char *const mountLong[] = { "types", "options", "label", "uuid", "source", "target", "test-opts", NULL };

/*
 * The programs whose command lines are read, the letters of their options
 * that take a value (their manuals: ssh(1), sftp(1), scp(1), sshfs(1),
 * ftp(1), lftp(1), smbclient(1), mount(8), mount.cifs(8), cadaver(1)),
 * how many words not options they take
 */
static const struct {
	const char *program, *scheme;	/* scheme NULL: as the command says (mount -t, a URI) */
	const char *withArgument;
	const char *const *longWithArgument;
	int most;
	OptionFn *option;
} programs[] = {
	{ "ssh", "sftp", "BbcDEeFIiJLlmOoPpQRSWw", NULL, 1, sshOption },
	{ "sftp", "sftp", "BbcDFiJlOoPRSsX", NULL, 1, sftpOption },
	{ "scp", "sftp", "cDFiJlOoPSX", NULL, 16, sftpOption },
	{ "sshfs", "sftp", "op", NULL, 2, sshfsOptions },
	{ "ftp", "ftp", "oPqrsTux", NULL, 2, ftpOption },
	{ "lftp", "ftp", "cefpu", NULL, 1, lftpOption },
	{ "smbclient", "smb", "MILTDcbtpdslROmnWUAi", smbclientLong, 2, smbclientOption },
	{ "mount.cifs", "smb", "o", NULL, 2, mountOptions },
	{ "mount.smb3", "smb", "o", NULL, 2, mountOptions },
	{ "mount.davfs", "dav", "o", NULL, 2, mountOptions },
	{ "mount", NULL, "tOoLUNT", mountLong, 2, mountOptions },
	{ "cadaver", "dav", "rp", NULL, 1, cadaverOption },
};
#define PROGRAMS ((int)(sizeof(programs) / sizeof(programs[0])))

/*
 * The programs that run another one given after them, and the letters of
 * their options that take a value (sudo(8), doas(1), env(1))
 */
static const struct {
	const char *program, *withArgument;
} wrappers[] = {
	{ "sudo", "CDghpRrTtUu" },
	{ "doas", "Cu" },
	{ "env", "uSC" },
};

/* a word NAME=value, as a shell sets a variable for the command after it */
static Bool isAssignment(const char *w)
{
	const char *eq = strchr(w, '=');
	const char *p;

	if (eq == NULL || eq == w || !(isalpha((unsigned char)*w) || *w == '_'))
		return False;
	for (p = w; p < eq; p++)
		if (!isalnum((unsigned char)*p) && *p != '_')
			return False;
	return True;
}

/*
 * The first word of the command itself: the variables set before it
 * (X=1 ssh ...) and the programs that only run it (sudo -u me mount ...)
 * passed over
 */
static int afterWrappers(char **words)
{
	int i = 0;

	for (;;) {
		const char *name;
		size_t k;

		while (words[i] && isAssignment(words[i]))
			i++;
		if (words[i] == NULL)
			return i;
		name = strrchr(words[i], '/') ? strrchr(words[i], '/') + 1 : words[i];
		for (k = 0; k < sizeof(wrappers) / sizeof(wrappers[0]); k++)
			if (strcmp(name, wrappers[k].program) == 0)
				break;
		if (k == sizeof(wrappers) / sizeof(wrappers[0]) || words[i + 1] == NULL)
			return i;
		/* its options, those taking a value with it */
		for (i++; words[i] && words[i][0] == '-' && words[i][1]; i++) {
			const char *w = words[i];
			size_t j;

			if (strcmp(w, "--") == 0) {
				i++;
				break;
			}
			for (j = 1; w[j] && w[1] != '-'; j++) {
				if (strchr(wrappers[k].withArgument, w[j])) {
					if (w[j + 1] == 0 && words[i + 1])
						i++;
					break;
				}
			}
		}
	}
}

/*
 * What a line pasted says of a server (new W_Remote, NULL: no server in
 * it), its password in *password (new, NULL: none; password may be NULL):
 * a command of one of the programs above as typed in a terminal (its
 * name, or its path, first), a URI (ftp://, smb://, https://...), a
 * share (\\host\share); a line of options alone is one of program's (NULL:
 * none).
 */
W_Remote *W_RemoteParseCommand(const char *line, const char *program, char **password)
{
	Command c;
	char **words;
	const char *name;
	int which = -1, i, first = 0;
	Bool found = False;

	if (password)
		*password = NULL;
	while (*line && isspace((unsigned char)*line))
		line++;
	memset(&c, 0, sizeof(c));
	c.r = wmalloc(sizeof(W_Remote));
	c.r->scheme = wstrdup("sftp");
	c.r->path = wstrdup("/");
	/* a share alone, its names maybe with blanks */
	if (line[0] == '\\' && line[1] == '\\') {
		char *share = wstrdup(line);

		while (*share && isspace((unsigned char)share[strlen(share) - 1]))
			share[strlen(share) - 1] = 0;
		found = fromShare(&c, share);
		wfree(share);
		words = NULL;
	} else {
		words = wordsOf(line);
		first = afterWrappers(words);
		if (words[first]) {
			name = strrchr(words[first], '/') ? strrchr(words[first], '/') + 1 : words[first];
			for (i = 0; i < PROGRAMS && which < 0; i++)
				if (strcmp(name, programs[i].program) == 0 && words[first][0] != '-')
					which = i;
			if (which >= 0) {
				first++;
			} else if (first == 0 && words[0][0] == '-' && program) {
				for (i = 0; i < PROGRAMS && which < 0; i++)
					if (strcmp(program, programs[i].program) == 0)
						which = i;
			}
		}
		if (which < 0) {
			/* a URI or a share alone */
			if (first == 0 && words[0] && words[1] == NULL)
				found = strstr(words[0], "://") ? fromURI(&c, words[0]) : fromShare(&c, words[0]);
		} else {
			const char *scheme = programs[which].scheme;

			scanWords(&c, words, first, programs[which].withArgument, programs[which].longWithArgument,
				  programs[which].most, programs[which].option);
			if (scheme == NULL && c.type)	/* mount -t */
				scheme = strncmp(c.type, "smb", 3) == 0 || strcmp(c.type, "cifs") == 0 ? "smb" :
					 strcmp(c.type, "davfs") == 0 ? "dav" : NULL;
			if (scheme)
				setString(&c.r->scheme, scheme, strlen(scheme));
			if (strcmp(programs[which].program, "scp") == 0) {
				/* the copy's remote end: the first word naming a server */
				for (i = 0; i < c.count && !found; i++)
					found = (strstr(c.positional[i], "://") || strchr(c.positional[i], ':')) &&
						fromWord(&c, c.positional[i], True);
			} else if (c.count > 0) {
				found = fromWord(&c, c.positional[0], strcmp(c.r->scheme, "sftp") == 0 || strcmp(c.r->scheme, "ftp") == 0);
				if (found && strcmp(programs[which].program, "ftp") == 0 && c.count > 1 && c.r->port == 0 &&
				    atoi(c.positional[1]) > 0)
					c.r->port = atoi(c.positional[1]);	/* ftp host port: the address's own first */
				if (found && strcmp(programs[which].program, "smbclient") == 0 && c.count > 1 && c.password == NULL)
					c.password = wstrdup(c.positional[1]);	/* smbclient //host/share password */
			}
			if (found && c.workgroup && c.r->domain == NULL)
				c.r->domain = wstrdup(c.workgroup);	/* smbclient -W: the user's own domain first */
			if (found && c.dir && strcmp(c.r->scheme, "smb") == 0) {
				char *path = wstrprintf("%s/%s", c.r->path, c.dir[0] == '/' ? c.dir + 1 : c.dir);

				wfree(c.r->path);
				c.r->path = path;
			}
		}
	}
	if (words)
		freeWords(words);
	wfree(c.type);
	wfree(c.dir);
	wfree(c.workgroup);
	if (!found || c.r->host == NULL || *c.r->host == 0) {
		W_RemoteFree(c.r);
		wfree(c.password);
		return NULL;
	}
	if (strcmp(c.r->scheme, "sftp") != 0) {
		/* computers reached through and options: ssh's alone */
		setString(&c.r->jump, NULL, 0);
		freeOptions(c.r);
	}
	if (strcmp(c.r->scheme, "smb") != 0)
		setString(&c.r->domain, NULL, 0);	/* the domain: smb's alone */
	if (password)
		*password = c.password;
	else
		wfree(c.password);
	return c.r;
}

/* the folder of the mounts: new */
static char *mountsBase(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR");

	return run && *run == '/' ? wstrprintf("%s/libwings/mounts", run) : wxdguserdir(WXDGCache, "libwings/mounts");
}

/* the mount that path is in, or is: new, NULL when it is in none */
char *W_RemoteMountOf(const char *path)
{
	char *base = mountsBase(), *out = NULL;
	size_t n = strlen(base);

	if (path && strncmp(path, base, n) == 0 && path[n] == '/' && path[n + 1])
		out = wstrndup(path, n + 1 + strcspn(path + n + 1, "/"));
	wfree(base);
	return out;
}

static int controlConnect(const char *dir);

/* the folder it is mounted on: a name of its own under the person's run folder: new */
char *W_RemoteMountPoint(W_Remote *r)
{
	char *base = mountsBase();
	char *name = wstrprintf("%s-%s%s%s%s", r->scheme, r->user ? r->user : "", r->user ? "@" : "", r->host, r->path), *p, *out;

	/* one folder: what would make more ("/", spaces) as "_" */
	for (p = name; *p; p++)
		if (*p == '/' || *p == ' ')
			*p = '_';
	while (strlen(name) > 1 && name[strlen(name) - 1] == '_')
		name[strlen(name) - 1] = 0;
	out = wstrprintf("%s/%s", base, name);
	wfree(base);
	wfree(name);
	return out;
}

/*
 * A file system is mounted on dir (its device not its parent's) and its
 * program is there: the kernel answers stat for a while by what it keeps,
 * after the program died. rclone is there when it listens on its socket,
 * the server not asked; of another, statvfs is the program's own answer.
 */
Bool W_RemoteMounted(const char *dir)
{
	struct stat a, b;
	struct statvfs fs;
	char *parent = wstrdup(dir), *slash = strrchr(parent, '/');
	Bool mounted;
	int fd;

	if (slash && slash != parent)
		*slash = 0;
	mounted = stat(dir, &a) == 0 && stat(parent, &b) == 0 && a.st_dev != b.st_dev;
	wfree(parent);
	if (!mounted)
		return False;
	if ((fd = controlConnect(dir)) >= 0) {
		close(fd);
		return True;
	}
	return !(statvfs(dir, &fs) != 0 && (errno == ENOTCONN || errno == ECONNABORTED));
}

/* the obscured form rclone keeps passwords in (rclone obscure -, given it on its input): new, NULL */
static char *obscured(const char *password)
{
	int in[2], out[2];
	pid_t pid;
	char buf[512];
	ssize_t n, have = 0;
	int status;

	if (pipe(in) != 0)
		return NULL;
	if (pipe(out) != 0) {
		close(in[0]);
		close(in[1]);
		return NULL;
	}
	pid = fork();
	if (pid == 0) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		close(in[1]);
		close(out[0]);
		execlp("rclone", "rclone", "obscure", "-", (char *)NULL);
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	if (pid < 0) {
		close(in[1]);
		close(out[0]);
		return NULL;
	}
	if (write(in[1], password, strlen(password)) < 0)
		have = -1;
	close(in[1]);
	while (have >= 0 && (n = read(out[0], buf + have, sizeof(buf) - 1 - (size_t)have)) > 0)
		have += n;
	close(out[0]);
	waitpid(pid, &status, 0);
	if (have <= 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
		return NULL;
	buf[have] = 0;
	buf[strcspn(buf, "\r\n")] = 0;
	return wstrdup(buf);
}

static char **argvOf(const char *first, ...)
{
	va_list ap;
	char **argv = wmalloc(sizeof(char *) * 24);
	const char *s;
	int n = 0;

	va_start(ap, first);
	for (s = first; s && n < 23; s = va_arg(ap, const char *))
		argv[n++] = wstrdup(s);
	va_end(ap);
	argv[n] = NULL;
	return argv;
}

/* a value of a FUSE option (-o name=value): its commas and backslashes escaped, as FUSE reads them. New */
static char *fuseEscaped(const char *s)
{
	char *out = wmalloc(2 * strlen(s) + 1), *o = out;

	for (; *s; s++) {
		if (*s == ',' || *s == '\\')
			*o++ = '\\';
		*o++ = *s;
	}
	*o = 0;
	return out;
}

/*
 * The socket rclone is told on, for the folder mounted on dir: by the
 * folder of the mounts, named by a hash of dir (FNV-1a), short as a socket's
 * path must be. New, NULL when even that is too long.
 */
static char *controlSocketOf(const char *dir)
{
	uint64_t h = 1469598103934665603ULL;	/* FNV-1a, 64 bits */
	char *base = wstrdup(dir), *slash = strrchr(base, '/'), *path;
	const char *p;

	for (p = dir; *p; p++) {
		h ^= (unsigned char)*p;
		h *= 1099511628211ULL;
	}
	if (slash)
		*slash = 0;
	path = wstrprintf("%s/.%016llx.rc", base, (unsigned long long)h);
	wfree(base);
	if (strlen(path) >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
		wfree(path);
		return NULL;
	}
	return path;
}

/* connected to the socket of the program that mounts dir; -1: it does not listen */
static int controlConnect(const char *dir)
{
	char *path = controlSocketOf(dir);
	struct sockaddr_un a;
	int fd = -1;

	if (path && (fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) >= 0) {
		memset(&a, 0, sizeof(a));
		a.sun_family = AF_UNIX;
		strncpy(a.sun_path, path, sizeof(a.sun_path) - 1);
		if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
			close(fd);
			fd = -1;
		}
	}
	wfree(path);
	return fd;
}

static char *escaped(const char *s, const char *keep);

/* method said of path to the program that mounts it, most seconds waited for; False: it can not be told, or refused */
static Bool controlTell(const char *method, const char *path, long seconds)
{
	char *mount = W_RemoteMountOf(path), *dir, *request, answer[64];
	struct timeval most;
	const char *rel;
	size_t have = 0;
	ssize_t got;
	int fd;

	if (mount == NULL)
		return False;
	fd = controlConnect(mount);
	rel = path + strlen(mount);
	wfree(mount);
	if (fd < 0)
		return False;
	most.tv_sec = seconds;
	most.tv_usec = 0;
	while (*rel == '/')
		rel++;
	/* the folder under the mount; none: its root */
	dir = escaped(rel, NULL);
	request = wstrprintf("POST /%s%s%s HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
			     method, *rel ? "?dir=" : "", dir);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &most, sizeof(most));
	if (send(fd, request, strlen(request), MSG_NOSIGNAL) == (ssize_t)strlen(request))
		while (have < sizeof(answer) - 1 && (got = read(fd, answer + have, sizeof(answer) - 1 - have)) > 0)
			have += (size_t)got;
	close(fd);
	answer[have] = 0;
	wfree(dir);
	wfree(request);
	return strncmp(answer, "HTTP/1.1 200", 12) == 0;
}

/*
 * What the mount under which path is keeps of path, and of all in it,
 * forgotten, so that it is read from the server again when asked: rclone
 * told on its socket (its vfs/forget). False when path is under no mount
 * that can be told.
 */
Bool W_RemoteForget(const char *path)
{
	return controlTell("vfs/forget", path, 2);
}

/* a list of words that grows, ended by NULL */
typedef struct {
	char **v;
	int n;
} Words;

static void wordAdd(Words *w, const char *s)
{
	w->v = wrealloc(w->v, sizeof(char *) * (size_t)(w->n + 2));
	w->v[w->n++] = wstrdup(s);
	w->v[w->n] = NULL;
}

static void wordAddTaken(Words *w, char *s)
{
	wordAdd(w, s);
	wfree(s);
}

/* a value of an rclone connection string (:backend,name=value:): in "..." when it has , : ' or ", its " doubled. New */
static char *rcloneValue(const char *s)
{
	char *out, *o;

	if (strpbrk(s, ",:'\"") == NULL)
		return wstrdup(s);
	out = o = wmalloc(2 * strlen(s) + 3);
	*o++ = '"';
	for (; *s; s++) {
		if (*s == '"')
			*o++ = '"';
		*o++ = *s;
	}
	*o++ = '"';
	*o = 0;
	return out;
}

/* words as rclone reads a list of them (a space-separated list, CSV): in "..." when they have a blank or ", " doubled. New */
static char *spaceSeparated(char **words)
{
	char *out = wstrdup(""), *more;
	int i;

	for (i = 0; words[i]; i++) {
		const char *w = words[i];
		char *field, *f;

		if (*w && strpbrk(w, " \t\"") == NULL) {
			field = wstrdup(w);
		} else {
			field = f = wmalloc(2 * strlen(w) + 3);
			*f++ = '"';
			for (; *w; w++) {
				if (*w == '"')
					*f++ = '"';
				*f++ = *w;
			}
			*f++ = '"';
			*f = 0;
		}
		more = wstrprintf("%s%s%s", out, i ? " " : "", field);
		wfree(out);
		wfree(field);
		out = more;
	}
	return out;
}

/* the host as it goes before :path or :port, an IPv6 address in brackets. New */
static char *hostOf(W_Remote *r)
{
	return strchr(r->host, ':') ? wstrprintf("[%s]", r->host) : wstrdup(r->host);
}

/*
 * The command of the system's ssh that reaches r: ssh -J ... -l user -p
 * port -o Name=value ... host (no "--": rclone puts its own options, -s
 * sftp, after the host, ssh reading them there). New words.
 */
static void sshOptionWords(W_Remote *r, Words *w)
{
	char port[16];
	int i;

	wordAdd(w, "ssh");
	if (r->jump) {
		wordAdd(w, "-J");
		wordAdd(w, r->jump);
	}
	if (r->user) {
		wordAdd(w, "-l");
		wordAdd(w, r->user);
	}
	if (r->port > 0) {
		snprintf(port, sizeof(port), "%d", r->port);
		wordAdd(w, "-p");
		wordAdd(w, port);
	}
	for (i = 0; r->options && r->options[i]; i++) {
		wordAdd(w, "-o");
		wordAdd(w, r->options[i]);
	}
}

/*
 * One connection of ssh for all that is done on a server (ssh_config(5),
 * ControlMaster): the gateways and the password gone through once, what
 * comes after begins at once; it ends a while after the last of them. The
 * person's own options come before, and win. A connection that died is
 * noticed (ServerAliveInterval), unless ssh is set for that already.
 */
static void sharedWords(W_Remote *r, Words *w, Bool begin)
{
	char *base, *config, *line, *save = NULL;
	Bool alive = False;

	if (askpassProgram == NULL)
		return;
	base = mountsBase();
	/* ssh makes it under a longer name first, as a socket's path must fit */
	if (strlen(base) + strlen("/.") + 40 + 18 < sizeof(((struct sockaddr_un *)0)->sun_path)) {
		wmkdirhier(base);
		chmod(base, 0700);
		wordAdd(w, "-o");
		wordAdd(w, begin ? "ControlMaster=auto" : "ControlMaster=no");
		wordAdd(w, "-o");
		wordAddTaken(w, wstrprintf("ControlPath=%s/.%%C", base));
		if (begin) {
			wordAdd(w, "-o");
			wordAdd(w, "ControlPersist=60");
		}
	}
	wfree(base);
	config = sshConfigOf(r);
	for (line = config ? strtok_r(config, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
		const char *v = sshGValue(line, "serveraliveinterval");

		if (v && atoi(v) > 0)
			alive = True;
	}
	wfree(config);
	if (!alive) {
		wordAdd(w, "-o");
		wordAdd(w, "ServerAliveInterval=15");
	}
}

static void sshWords(W_Remote *r, Words *w)
{
	sshOptionWords(r, w);
	sharedWords(r, w, True);
	wordAdd(w, r->host);
}

/* --- what ssh asks: answered by the program itself ----------------------------------- */

#define ASKPASS "WINGS_ASKPASS"			/* who the password is for, "user@host" */
#define ASKPASS_SECRET "WINGS_ASKPASS_SECRET"
#define ASKPASS_TRUST "WINGS_ASKPASS_TRUST"	/* the fingerprint the person accepted */
#define ASKPASS_HOSTKEY "wings-askpass-hostkey "	/* said for a key not known: the host, the fingerprint */


/* the fingerprint of a question of ssh (SHA256:...): new, NULL when it has none */
static char *fingerprintOf(const char *text)
{
	const char *at = strstr(text, "SHA256:");

	return at ? wstrndup(at, strcspn(at, ". \t\r\n")) : NULL;
}

/*
 * ssh runs its askpass program with what it asks (ssh(1), SSH_ASKPASS):
 * the password is given only to the server it was typed for, never to one
 * gone through; a key not known is accepted only when it is the one the
 * person was shown, else told on the error output. False: not run by ssh.
 */
Bool WMRunServerAskpass(int argc, char **argv)
{
	const char *who = getenv(ASKPASS), *secret = getenv(ASKPASS_SECRET), *trust = getenv(ASKPASS_TRUST);
	char self[4096];
	ssize_t n;

	if (who == NULL || argc != 2 || getenv("SSH_ASKPASS") == NULL) {
		n = readlink("/proc/self/exe", self, sizeof(self) - 1);
		if (n > 0) {
			self[n] = 0;
			wfree(askpassProgram);
			askpassProgram = wstrdup(self);
		}
		return False;
	}
	if (strstr(argv[1], "fingerprint") && strstr(argv[1], "SHA256:")) {
		char *print = fingerprintOf(argv[1]);
		const char *open = strchr(argv[1], '\''), *close = open ? strchr(open + 1, '\'') : NULL;

		if (trust && strcmp(trust, print) == 0) {
			puts("yes");
		} else {
			fprintf(stderr, "\n%s%.*s %s\n", ASKPASS_HOSTKEY,
				close ? (int)strcspn(open + 1, " '") : 1, close ? open + 1 : "?", print);
			puts("no");
		}
		wfree(print);
		fflush(stdout);
		exit(0);
	}
	if (secret) {
		char *plain = wstrprintf("%s's password", who), *asked = wstrprintf("(%s)", who);
		Bool ours = strncmp(argv[1], plain, strlen(plain)) == 0 || strncmp(argv[1], asked, strlen(asked)) == 0;

		wfree(plain);
		wfree(asked);
		if (ours) {
			puts(secret);
			fflush(stdout);
			exit(0);
		}
	}
	exit(1);
}

/* the variables by which ssh asks this program ("NAME=value" lines, new); NULL: it does not answer */
static char *askpassEnv(W_Remote *r, const char *password, const char *trust)
{
	char *config, *line, *save = NULL, *user = NULL, *host = NULL, *env;

	if (askpassProgram == NULL || access(askpassProgram, X_OK) != 0)
		return NULL;
	if (password && strpbrk(password, "\r\n"))
		password = NULL;
	config = sshConfigOf(r);
	for (line = config ? strtok_r(config, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
		const char *v;

		if ((v = sshGValue(line, "user")) && user == NULL)
			user = wstrdup(v);
		else if ((v = sshGValue(line, "hostname")) && host == NULL)
			host = wstrdup(v);
	}
	/* ssh's own question cuts the user at 30 letters, the host at 128 */
	env = wstrprintf("SSH_ASKPASS=%s\nSSH_ASKPASS_REQUIRE=force\n" ASKPASS "=%.30s@%.128s%s%s%s%s", askpassProgram,
			 user ? user : r->user ? r->user : "", host ? host : r->host,
			 password && *password ? "\n" ASKPASS_SECRET "=" : "", password && *password ? password : "",
			 trust ? "\n" ASKPASS_TRUST "=" : "", trust ? trust : "");
	wfree(config);
	wfree(user);
	wfree(host);
	return env;
}

/*
 * The command that tells whether ssh reaches r and may read its files: the
 * subsystem mounted later, begun and ended at once. What ssh says when it
 * fails is W_RemoteExplain's. NULL: no ssh.
 */
char **W_RemoteCheckCommand(W_Remote *r, const char *password, const char *trust, char **env)
{
	Words w = { NULL, 0 };

	*env = NULL;
	if (strcmp(r->scheme, "sftp") != 0 || !inPath("ssh"))
		return NULL;
	sshOptionWords(r, &w);
	/* not the one that begins the shared connection: ssh silences the gateways then (ControlPersist), and why it failed */
	sharedWords(r, &w, False);
	wordAdd(&w, "-o");
	wordAdd(&w, "ConnectTimeout=15");
	wordAdd(&w, "-o");
	wordAdd(&w, "NumberOfPasswordPrompts=1");
	wordAdd(&w, "-s");
	wordAdd(&w, r->host);
	wordAdd(&w, "sftp");
	*env = askpassEnv(r, password, trust);
	if (*env == NULL) {
		/* nobody to answer: ssh does not ask */
		char *host = w.v[w.n - 2], *sub = w.v[w.n - 1], *s = w.v[w.n - 3];

		w.n -= 3;
		wordAdd(&w, "-o");
		wordAdd(&w, "BatchMode=yes");
		wordAddTaken(&w, s);
		wordAddTaken(&w, host);
		wordAddTaken(&w, sub);
	}
	return w.v;
}

/* s as one word of a shell: new */
static char *shellQuoted(const char *s)
{
	char *out = wmalloc(4 * strlen(s) + 3), *o = out;

	*o++ = '\'';
	for (; *s; s++) {
		if (*s == '\'') {
			memcpy(o, "'\\''", 4);
			o += 4;
		} else {
			*o++ = *s;
		}
	}
	*o++ = '\'';
	*o = 0;
	return out;
}

/*
 * The command of a terminal on the server of r, by the same way its files
 * are reached: in its folder, the home for the root. When ssh itself fails
 * (255) what it said stays to be read. NULL: not by SSH.
 */
char **W_RemoteTerminalCommand(W_Remote *r)
{
	Words w = { NULL, 0 };

	if (strcmp(r->scheme, "sftp") != 0 || !inPath("ssh"))
		return NULL;
	wordAdd(&w, "sh");
	wordAdd(&w, "-c");
	wordAddTaken(&w, wstrprintf("\"$@\"; s=$?; if [ $s -eq 255 ]; then printf '\\n%%s ' \"$0\"; read -r _; fi; exit $s"));
	wordAdd(&w, _("The connection ended. Press Return to close."));
	sshOptionWords(r, &w);
	wordAdd(&w, "-t");
	wordAdd(&w, r->host);
	if (r->path && strcmp(r->path, "/") != 0) {
		char *dir = shellQuoted(r->path);

		wordAddTaken(&w, wstrprintf("cd %s; exec \"$SHELL\" -l", dir));
		wfree(dir);
	}
	return w.v;
}

/* the line of text that has what: new, its blanks at the ends gone; NULL: none */
static char *lineWith(const char *text, const char *what)
{
	const char *at = strstr(text, what), *start, *end;

	if (at == NULL)
		return NULL;
	for (start = at; start > text && start[-1] != '\n' && start[-1] != '\r'; start--)
		;
	end = at + strcspn(at, "\r\n");
	while (start < end && isspace((unsigned char)*start))
		start++;
	while (end > start && isspace((unsigned char)end[-1]))
		end--;
	return wstrndup(start, (size_t)(end - start));
}

/*
 * What the check of r failed for, said to the person (new); *kind: what
 * is to be done about it. *host and *print (new): the computer whose key
 * is not known and its fingerprint (W_REMOTE_HOSTKEY).
 */
char *W_RemoteExplain(W_Remote *r, const char *text, int *kind, char **host, char **print)
{
	char *line, *out, *config, *l, *save = NULL, *end, *resolved = NULL;

	*kind = W_REMOTE_OTHER;
	*host = *print = NULL;
	if ((line = lineWith(text, ASKPASS_HOSTKEY)) != NULL) {
		char *h = line + strlen(ASKPASS_HOSTKEY), *sp = strchr(h, ' ');

		if (sp) {
			*sp = 0;
			*host = wstrdup(h);
			*print = wstrdup(sp + 1);
			*kind = W_REMOTE_HOSTKEY;
			out = wstrprintf(_("The identity of %s is not known yet"), h);
			wfree(line);
			return out;
		}
		wfree(line);
	}
	if (strstr(text, "IDENTIFICATION HAS CHANGED"))
		return wstrdup(_("The identity of the server is not the one known before (known_hosts): it was reinstalled, "
				 "or another computer answers in its place"));
	if ((line = lineWith(text, "Permission denied (")) != NULL) {
		/* "user@host: Permission denied (publickey,password)." */
		Bool target;

		end = strstr(line, ": Permission denied");
		if (end)
			*end = 0;
		config = r->jump ? sshConfigOf(r) : NULL;
		for (l = config ? strtok_r(config, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save))
			if (resolved == NULL && sshGValue(l, "hostname"))
				resolved = wstrdup(sshGValue(l, "hostname"));
		l = strrchr(line, '@');
		target = r->jump == NULL || (l && (strcmp(l + 1, r->host) == 0 || (resolved && strcmp(l + 1, resolved) == 0)));
		if (target) {
			*kind = W_REMOTE_DENIED;
			out = wstrprintf(_("%s was refused: wrong user or password, or no SSH key of yours is accepted there"), line);
		} else {
			*kind = W_REMOTE_GATEWAY;
			out = wstrprintf(_("The gateway refused %s: check its user, and that your SSH key is accepted there"), line);
		}
		wfree(config);
		wfree(resolved);
		wfree(line);
		return out;
	}
	if ((line = lineWith(text, "Could not resolve hostname ")) != NULL) {
		char *h = strstr(line, "hostname ") + strlen("hostname ");

		h[strcspn(h, ": ")] = 0;
		/* a gateway's name, or the server's own */
		*kind = r->jump && strcmp(h, r->host) != 0 ? W_REMOTE_GATEWAY : W_REMOTE_NOHOST;
		out = wstrprintf(_("No computer has the name %s: check how it is written, and the network or VPN"), h);
		wfree(line);
		return out;
	}
	if (r->jump && (line = lineWith(text, "open failed")) != NULL) {
		/* "channel 0: open failed: connect failed: why" */
		char *why = strrchr(line, ':');

		*kind = W_REMOTE_NOHOST;
		/* refused by the gateway itself (RFC 4254, 5.1), which says no more than that */
		if (strstr(line, "administratively prohibited")) {
			wfree(line);
			return wstrprintf(_("The gateway was reached, but it does not let through to %s: the server may not exist any more"),
					  r->host);
		}
		out = wstrprintf(_("The gateway was reached, but it can not reach %s: %s"), r->host, why ? why + 2 : line);
		wfree(line);
		return out;
	}
	if (strstr(text, "subsystem request failed"))
		return wstrdup(_("The server let you in, but it does not offer its files (no SFTP there)"));
	if (strstr(text, "Connection refused") || strstr(text, "timed out") || strstr(text, "No route to host") ||
	    strstr(text, "Network is unreachable")) {
		char *l2 = lineWith(text, "Connection refused");

		if (l2 == NULL)
			l2 = lineWith(text, "timed out");
		if (l2 == NULL)
			l2 = lineWith(text, "No route to host");
		if (l2 == NULL)
			l2 = lineWith(text, "Network is unreachable");
		*kind = W_REMOTE_NOHOST;
		out = wstrprintf(_("No answer: check the server, the port, and the network or VPN (%s)"), l2);
		wfree(l2);
		return out;
	}
	/* anything else: as the tool says it, its last line */
	line = wstrdup(text);
	end = line + strlen(line);
	while (end > line && isspace((unsigned char)end[-1]))
		*--end = 0;
	while (end > line && end[-1] != '\n' && end[-1] != '\r')
		end--;
	out = wstrdup(end);
	wfree(line);
	return out;
}

/* --- the mounts: their addresses, what a broken one leaves --------------------------- */

/* the file that keeps the address of what is mounted on dir, by the folder of the mounts: new */
static char *addressFileOf(const char *dir)
{
	const char *slash = strrchr(dir, '/');

	return wstrprintf("%.*s/.%s.address", (int)(slash ? slash - dir : 0), dir, slash ? slash + 1 : dir);
}

/* uri is mounted on dir (NULL: nothing is any more) */
void W_RemoteNoteMount(const char *dir, const char *uri)
{
	char *file = addressFileOf(dir);
	FILE *f;
	int fd;

	unlink(file);
	if (uri && (fd = open(file, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) >= 0) {
		if ((f = fdopen(fd, "w")) != NULL) {
			fprintf(f, "%s\n", uri);
			fclose(f);
		} else {
			close(fd);
		}
	}
	wfree(file);
}

/* the addresses mounted now, by whatever window: new array of new strings */
WMArray *W_RemoteMounts(void)
{
	WMArray *found = WMCreateArrayWithDestructor(4, wfree);
	W_Remote any;
	char *where, *slash, line[4096];
	struct dirent *e;
	DIR *d;

	memset(&any, 0, sizeof(any));
	any.scheme = any.host = any.path = "x";
	where = W_RemoteMountPoint(&any);
	if ((slash = strrchr(where, '/')) != NULL)
		*slash = 0;
	if ((d = opendir(where)) != NULL) {
		while ((e = readdir(d)) != NULL) {
			size_t n = strlen(e->d_name), tail = strlen(".address");
			char *file;
			FILE *f;

			if (n <= tail || strcmp(e->d_name + n - tail, ".address") != 0)
				continue;
			file = wstrprintf("%s/%s", where, e->d_name);
			if ((f = fopen(file, "r")) != NULL) {
				W_Remote *r;

				line[0] = 0;
				if (fgets(line, sizeof(line), f) == NULL)
					line[0] = 0;
				line[strcspn(line, "\r\n")] = 0;
				fclose(f);
				if ((r = W_RemoteParse(line)) != NULL) {
					char *on = W_RemoteMountPoint(r);

					if (W_RemoteMounted(on))
						WMAddToArray(found, wstrdup(line));
					wfree(on);
					W_RemoteFree(r);
				}
			}
			wfree(file);
		}
		closedir(d);
	}
	wfree(where);
	return found;
}

/*
 * What a mount whose program died left on dir taken away: the folder that
 * answers "not connected", the socket nobody listens on (rclone does not
 * start over one). A mount that works is left alone.
 */
void W_RemoteClean(const char *dir)
{
	char *path;
	struct stat st;
	struct statvfs fs;
	int listens = controlConnect(dir);

	if (listens >= 0) {	/* its program is there: statvfs would wait for the server */
		close(listens);
		return;
	}
	if (statvfs(dir, &fs) != 0 && (errno == ENOTCONN || errno == ECONNABORTED)) {
		const char *tool = inPath("fusermount3") ? "fusermount3" : "fusermount";
		pid_t pid = fork();
		int status;

		if (pid == 0) {
			execlp(tool, tool, "-u", "-z", dir, (char *)NULL);
			_exit(127);
		}
		while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	}
	if (W_RemoteMounted(dir) || (path = controlSocketOf(dir)) == NULL)
		return;
	if (lstat(path, &st) == 0 && S_ISSOCK(st.st_mode)) {
		struct sockaddr_un a;
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

		memset(&a, 0, sizeof(a));
		a.sun_family = AF_UNIX;
		strncpy(a.sun_path, path, sizeof(a.sun_path) - 1);
		if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0 && errno == ECONNREFUSED)
			unlink(path);
		if (fd >= 0)
			close(fd);
	}
	wfree(path);
}

/*
 * The command that mounts r on dir with the password given (may be NULL):
 * its argv, the variables set for it (*env, "NAME=value" lines, NULL when none),
 * what it reads (*input, NULL when nothing); NULL when no tool can.
 * SFTP: sshfs, ssh's options of r given to it (with the ssh
 * configuration's: Port, ProxyJump... when the address has none); else
 * rclone, through the system's ssh when another computer is gone through
 * or options of ssh are given.
 */
char **W_RemoteMountCommand(W_Remote *r, const char *dir, const char *password, char **env, char **input)
{
	char port[16] = "", *host = hostOf(r), *remote, *pass, *user = r->user ? rcloneValue(r->user) : NULL, *h, *ask;
	Bool sftp = strcmp(r->scheme, "sftp") == 0;
	Words w = { NULL, 0 };
	const char *var;
	int i;

	*env = NULL;
	*input = NULL;
	if (r->port > 0)
		snprintf(port, sizeof(port), "%d", r->port);
	/* what ssh asks answered by this program: the password too, whoever is gone through */
	ask = sftp && inPath("ssh") ? askpassEnv(r, password, NULL) : NULL;
	if (sftp && inPath("sshfs")) {
		wordAdd(&w, "sshfs");
		wordAddTaken(&w, wstrprintf("%s%s%s:%s", r->user ? r->user : "", r->user ? "@" : "", host, r->path));
		wordAdd(&w, dir);
		if (ask) {
			*env = ask;
			ask = NULL;
		} else if (password) {
			wordAdd(&w, "-o");
			wordAdd(&w, "password_stdin");
			*input = wstrprintf("%s\n", password);
		}
		if (*port) {
			wordAdd(&w, "-p");
			wordAdd(&w, port);
		}
		if (r->jump) {
			char *value = fuseEscaped(r->jump);

			wordAdd(&w, "-o");
			wordAddTaken(&w, wstrprintf("ProxyJump=%s", value));
			wfree(value);
		}
		for (i = 0; r->options && r->options[i]; i++) {
			/* sshfs gives ssh the options it does not have itself */
			wordAdd(&w, "-o");
			wordAddTaken(&w, fuseEscaped(r->options[i]));
		}
		goto done;
	}
	if (!inPath("rclone"))
		goto done;
	h = rcloneValue(r->host);
	if (sftp) {
		char *sshHost = NULL;
		int sshPort = 0;
		Bool relayed = False;

		/* only whether ssh's configuration goes through another computer wanted: ssh finds the rest itself */
		if (r->jump == NULL && r->options == NULL && ask == NULL && sshRoute(r, &sshHost, &sshPort, &relayed))
			wfree(sshHost);
		if (ask || r->jump || r->options || relayed) {
			Words ssh = { NULL, 0 };

			sshWords(r, &ssh);
			*env = wstrprintf("RCLONE_SFTP_SSH=%s%s%s", (pass = spaceSeparated(ssh.v)), ask ? "\n" : "",
					  ask ? ask : "");
			wfree(pass);
			for (i = 0; i < ssh.n; i++)
				wfree(ssh.v[i]);
			wfree(ssh.v);
			remote = wstrprintf(":sftp:%s", r->path);
			password = NULL;	/* ssh asks, or has its keys */
		} else {
			remote = wstrprintf(":sftp,host=%s%s%s%s%s:%s", h, user ? ",user=" : "", user ? user : "",
					    *port ? ",port=" : "", port, r->path);
		}
		var = "RCLONE_SFTP_PASS";
	} else if (strcmp(r->scheme, "smb") == 0) {
		/* smb://host/share/path: the share and what is in it */
		char *domain = r->domain ? rcloneValue(r->domain) : NULL;

		remote = wstrprintf(":smb,host=%s%s%s%s%s%s%s:%s", h, user ? ",user=" : "", user ? user : "",
				    domain ? ",domain=" : "", domain ? domain : "", *port ? ",port=" : "", port, r->path + 1);
		wfree(domain);
		var = "RCLONE_SMB_PASS";
	} else if (strncmp(r->scheme, "ftp", 3) == 0) {
		/* ftps: TLS asked for at once (explicit, AUTH TLS) */
		remote = wstrprintf(":ftp,host=%s%s%s%s%s%s:%s", h, user ? ",user=" : "", user ? user : "",
				    *port ? ",port=" : "", port, strcmp(r->scheme, "ftps") == 0 ? ",explicit_tls=true" : "",
				    r->path);
		var = "RCLONE_FTP_PASS";
	} else {
		char *url = wstrprintf("%s://%s%s%s%s", strcmp(r->scheme, "davs") == 0 ? "https" : "http", host,
				       *port ? ":" : "", port, r->path), *u = rcloneValue(url);

		remote = wstrprintf(":webdav,url=%s%s%s:", u, user ? ",user=" : "", user ? user : "");
		wfree(url);
		wfree(u);
		var = "RCLONE_WEBDAV_PASS";
	}
	wfree(h);
	wordAdd(&w, "rclone");
	wordAdd(&w, "mount");
	wordAddTaken(&w, remote);
	wordAdd(&w, dir);
	wordAdd(&w, "--daemon");
	if (sftp) {
		/* the connection kept while it is mounted: not made again at the first click after a pause */
		wordAdd(&w, "--sftp-idle-timeout");
		wordAdd(&w, "0");
	}
	wordAdd(&w, "--vfs-cache-mode");
	wordAdd(&w, "writes");
	{
		/* told on a socket of its own to forget what it keeps of a folder (W_RemoteForget) */
		char *socket = controlSocketOf(dir);

		if (socket) {
			wordAdd(&w, "--rc");
			wordAdd(&w, "--rc-no-auth");
			wordAddTaken(&w, wstrprintf("--rc-addr=unix://%s", socket));
			wfree(socket);
		}
	}
	if (password && *password && (pass = obscured(password)) != NULL) {
		*env = wstrprintf("%s=%s", var, pass);
		wfree(pass);
	}
done:
	if (ask) {
		memset(ask, 0, strlen(ask));
		wfree(ask);
	}
	wfree(host);
	wfree(user);
	return w.v;
}

/* the command that unmounts dir (gone: its server is, who uses it still not waited for): new argv, NULL when no fusermount */
char **W_RemoteUnmountCommand(const char *dir, Bool gone)
{
	const char *flags = gone ? "-uz" : "-u";

	if (inPath("fusermount3"))
		return argvOf("fusermount3", flags, dir, NULL);
	if (inPath("fusermount"))
		return argvOf("fusermount", flags, dir, NULL);
	return NULL;
}

/* s with what an address can not hold as it is written %XX (keep: more bytes left as they are): new */
static char *escaped(const char *s, const char *keep)
{
	static const char hex[] = "0123456789ABCDEF";
	char *out = wmalloc(3 * strlen(s) + 1), *o = out;

	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (isalnum(c) || strchr("-._~", c) || (keep && strchr(keep, c))) {
			*o++ = (char)c;
		} else {
			*o++ = '%';
			*o++ = hex[c >> 4];
			*o++ = hex[c & 15];
		}
	}
	*o = 0;
	return out;
}

/*
 * The address of r, its path given: scheme://[user[;parameters]@]host[:port][/path],
 * sftp with the computers reached through and the options of ssh as
 * parameters (ProxyJump=...,IdentityFile=...), smb with the domain
 * (domain;user); all escaped as an address has them (W_RemoteParse reads
 * it back); port 0: the scheme's; path NULL or "": its root. New.
 */
static char *uriOf(W_Remote *r, const char *path)
{
	const char *scheme = r->scheme, *host = r->host;
	char *u = r->user && *r->user ? escaped(r->user, NULL) : NULL, *p, *uri, portText[16] = "", *h;
	int port = r->port;

	if (strcmp(scheme, "sftp") == 0 && ((r->jump && *r->jump) || r->options)) {
		char *params = wstrdup(""), *more;
		int i;

		if (r->jump && *r->jump) {
			char *j = escaped(r->jump, NULL);

			wfree(params);
			params = wstrprintf("proxyjump=%s", j);
			wfree(j);
		}
		for (i = 0; r->options && r->options[i]; i++) {
			const char *eq = strchr(r->options[i], '=');
			char *name = wstrndup(r->options[i], (size_t)(eq - r->options[i])), *n = escaped(name, NULL),
			     *v = escaped(eq + 1, NULL);

			more = wstrprintf("%s%s%s=%s", params, *params ? "," : "", n, v);
			wfree(params);
			params = more;
			wfree(name);
			wfree(n);
			wfree(v);
		}
		more = wstrprintf("%s;%s", u ? u : "", params);
		wfree(params);
		wfree(u);
		u = more;
	} else if (strcmp(scheme, "smb") == 0 && r->domain && *r->domain) {
		char *d = escaped(r->domain, NULL), *both = wstrprintf("%s;%s", d, u ? u : "");

		wfree(d);
		wfree(u);
		u = both;
	}

	if (path == NULL || *path == 0 || strcmp(path, "/") == 0)
		p = wstrdup("");
	else {
		char *e = escaped(path, "/");

		p = path[0] == '/' ? e : wstrprintf("/%s", e);
		if (p != e)
			wfree(e);
	}
	if (port > 0)
		snprintf(portText, sizeof(portText), ":%d", port);
	/* an IPv6 address in brackets (RFC 3986) */
	h = strchr(host, ':') ? wstrprintf("[%s]", host) : wstrdup(host);
	uri = wstrprintf("%s://%s%s%s%s%s", scheme, u ? u : "", u ? "@" : "", h, portText, p);
	wfree(h);
	wfree(u);
	wfree(p);
	return uri;
}

char *W_RemoteURI(const char *scheme, const char *user, const char *host, int port, const char *path)
{
	W_Remote r;

	memset(&r, 0, sizeof(r));
	r.scheme = (char *)scheme;
	r.user = (char *)user;
	r.host = (char *)host;
	r.port = port;
	return uriOf(&r, path);
}

/* the address of r as written (its connection parameters too): new */
char *W_RemoteToURI(W_Remote *r)
{
	return uriOf(r, r->path);
}

/* the address of r with another path (its connection parameters kept): new */
char *W_RemoteToURIAt(W_Remote *r, const char *path)
{
	return uriOf(r, path);
}

/* --- the servers of the local network (DNS-SD over multicast DNS) ------------------------ */

/*
 * Asked on the local network, as RFC 6762 and 6763 have it: the instances
 * of the services that the mount tools reach (PTR of _sftp-ssh._tcp.local
 * and the others), their host and port (SRV), path and user (TXT) and the
 * host's address (A). The questions go to 224.0.0.251:5353 from a port of
 * our own, the unicast answer asked (QU): the answers come back to it.
 * Each server is told once, when its address is known.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#define MDNS_PORT 5353
#define MDNS_GROUP "224.0.0.251"
#define DNS_A 1
#define DNS_PTR 12
#define DNS_TXT 16
#define DNS_SRV 33
#define BROWSE_ASKS 3	/* the questions sent again (lost packets): at once, after 1 s, after 3 s */

static const struct {
	const char *type, *scheme;
} serviceTypes[] = {
	{ "_sftp-ssh._tcp.local", "sftp" },
	{ "_ssh._tcp.local", "sftp" },
	{ "_smb._tcp.local", "smb" },
	{ "_webdav._tcp.local", "dav" },
	{ "_webdavs._tcp.local", "davs" },
	{ "_ftp._tcp.local", "ftp" },
};
#define SERVICE_TYPES ((int)(sizeof(serviceTypes) / sizeof(serviceTypes[0])))

typedef struct {
	char *name;	/* the instance's full name: "My NAS._smb._tcp.local" (its labels as wire text) */
	int type;	/* in serviceTypes */
	char *target;	/* SRV: the host, NULL not yet known */
	int port;
	char *path, *user;	/* TXT */
	Bool told, askedSRV;
} Instance;

struct W_RemoteBrowser {
	int fd;
	WMHandlerID input, timer;
	int asks;
	W_RemoteFound *found;
	void *data;
	WMArray *instances;	/* Instance* */
	WMArray *hosts;	/* "name address" */
	WMArray *askedHosts;	/* names whose A was asked */
};

static int sameHost(const void *item, const void *cdata)
{
	return strcasecmp(item, cdata) == 0;
}

static void freeInstance(void *data)
{
	Instance *in = data;

	wfree(in->name);
	wfree(in->target);
	wfree(in->path);
	wfree(in->user);
	wfree(in);
}

/* a name of the wire put as text: labels joined by ".", a "." or "\" inside a label escaped; -1: broken */
static int readName(const unsigned char *msg, int len, int at, char *out, int outSize)
{
	int o = 0, jumps = 0, end = -1;

	out[0] = 0;
	while (at < len) {
		int n = msg[at];

		if (n == 0) {
			if (end < 0)
				end = at + 1;
			if (o > 0 && out[o - 1] == '.')
				o--;
			out[o] = 0;
			return end;
		}
		if ((n & 0xc0) == 0xc0) {
			if (at + 1 >= len || ++jumps > 16)
				return -1;
			if (end < 0)
				end = at + 2;
			at = ((n & 0x3f) << 8) | msg[at + 1];
			continue;
		}
		if (n & 0xc0 || at + 1 + n > len)
			return -1;
		for (at++; n > 0; n--, at++) {
			char c = (char)msg[at];

			if (o + 3 >= outSize)
				return -1;
			if (c == '.' || c == '\\')
				out[o++] = '\\';
			out[o++] = c;
		}
		out[o++] = '.';
	}
	return -1;
}

/* a name of text (readName's) put on the wire: its length, -1 when it does not fit */
static int writeName(unsigned char *buf, int size, const char *name)
{
	int o = 0;

	while (*name) {
		int start = o++, n = 0;

		while (*name && *name != '.') {
			if (*name == '\\' && name[1])
				name++;
			if (o >= size - 1 || n >= 63)
				return -1;
			buf[o++] = (unsigned char)*name++;
			n++;
		}
		buf[start] = (unsigned char)n;
		if (*name == '.')
			name++;
	}
	if (o >= size)
		return -1;
	buf[o++] = 0;
	return o;
}

/* a question added to a query (the unicast answer asked); False: no room */
static Bool addQuestion(unsigned char *buf, int size, int *len, const char *name, int type)
{
	int n = writeName(buf + *len, size - *len - 4, name);

	if (n < 0)
		return False;
	*len += n;
	buf[(*len)++] = 0;
	buf[(*len)++] = (unsigned char)type;
	buf[(*len)++] = 0x80;	/* QU */
	buf[(*len)++] = 1;	/* IN */
	buf[5]++;	/* QDCOUNT (fewer than 256) */
	return True;
}

static void sendQuery(W_RemoteBrowser *b, unsigned char *buf, int len)
{
	struct sockaddr_in to;

	if (buf[5] == 0)
		return;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_port = htons(MDNS_PORT);
	inet_pton(AF_INET, MDNS_GROUP, &to.sin_addr);
	(void)sendto(b->fd, buf, (size_t)len, 0, (struct sockaddr *)&to, sizeof(to));
}

static Instance *instanceNamed(W_RemoteBrowser *b, const char *name)
{
	WMArrayIterator iter;
	Instance *in;

	WM_ITERATE_ARRAY(b->instances, in, iter)
		if (strcasecmp(in->name, name) == 0)
			return in;
	return NULL;
}

static const char *addressOf(W_RemoteBrowser *b, const char *host)
{
	WMArrayIterator iter;
	char *line;
	size_t n = strlen(host);

	WM_ITERATE_ARRAY(b->hosts, line, iter)
		if (strncasecmp(line, host, n) == 0 && line[n] == ' ')
			return line + n + 1;
	return NULL;
}

/* the type of a full name ending with one of ours (in serviceTypes), -1 none */
static int typeOfName(const char *name, const char **instanceEnd)
{
	int i;
	size_t n = strlen(name);

	for (i = 0; i < SERVICE_TYPES; i++) {
		size_t t = strlen(serviceTypes[i].type);

		if (n > t + 1 && name[n - t - 1] == '.' && strcasecmp(name + n - t, serviceTypes[i].type) == 0) {
			if (instanceEnd)
				*instanceEnd = name + n - t - 1;
			return i;
		}
	}
	return -1;
}

/* the instance's label as shown ("My NAS"): new */
static char *instanceLabel(const char *name)
{
	const char *end = NULL;
	char *out, *o;

	if (typeOfName(name, &end) < 0)
		end = name + strlen(name);
	out = o = wmalloc((size_t)(end - name) + 1);
	for (; name < end; name++) {
		if (*name == '\\' && name + 1 < end)
			name++;
		*o++ = *name;
	}
	*o = 0;
	return out;
}

/* the TXT strings: path= and u= kept */
static void readTXT(Instance *in, const unsigned char *p, int n)
{
	int i = 0;

	while (i < n) {
		int l = p[i++];

		if (i + l > n)
			break;
		if (l > 5 && strncasecmp((const char *)p + i, "path=", 5) == 0) {
			wfree(in->path);
			in->path = wstrndup((const char *)p + i + 5, (size_t)l - 5);
		} else if (l > 2 && strncasecmp((const char *)p + i, "u=", 2) == 0) {
			wfree(in->user);
			in->user = wstrndup((const char *)p + i + 2, (size_t)l - 2);
		}
		i += l;
	}
}

/* the records of an answer read: instances, their hosts and ports, the hosts' addresses */
void W_RemoteBrowserRead(W_RemoteBrowser *b, const unsigned char *msg, int len)
{
	int at, i, count;
	char name[512], data[512];

	if (len < 12 || !(msg[2] & 0x80))	/* answers only */
		return;
	count = ((msg[6] << 8) | msg[7]) + ((msg[8] << 8) | msg[9]) + ((msg[10] << 8) | msg[11]);
	at = 12;
	for (i = 0; i < ((msg[4] << 8) | msg[5]); i++) {	/* the questions, passed */
		if ((at = readName(msg, len, at, name, sizeof(name))) < 0 || at + 4 > len)
			return;
		at += 4;
	}
	for (i = 0; i < count; i++) {
		int type, rdlen, rd;
		Instance *in;

		if ((at = readName(msg, len, at, name, sizeof(name))) < 0 || at + 10 > len)
			return;
		type = (msg[at] << 8) | msg[at + 1];
		rdlen = (msg[at + 8] << 8) | msg[at + 9];
		rd = at + 10;
		at = rd + rdlen;
		if (at > len)
			return;
		switch (type) {
		case DNS_PTR: {
			int t;

			for (t = 0; t < SERVICE_TYPES && strcasecmp(name, serviceTypes[t].type) != 0; t++)
				;
			if (t == SERVICE_TYPES)
				break;
			if (readName(msg, len, rd, data, sizeof(data)) < 0 || typeOfName(data, NULL) != t)
				break;
			if (instanceNamed(b, data) == NULL) {
				in = wmalloc(sizeof(Instance));
				in->name = wstrdup(data);
				in->type = t;
				WMAddToArray(b->instances, in);
			}
			break;
		}
		case DNS_SRV:
			if (rdlen < 7 || (in = instanceNamed(b, name)) == NULL)
				break;
			if (readName(msg, len, rd + 6, data, sizeof(data)) < 0)
				break;
			in->port = (msg[rd + 4] << 8) | msg[rd + 5];
			wfree(in->target);
			in->target = wstrdup(data);
			break;
		case DNS_TXT:
			if ((in = instanceNamed(b, name)) != NULL)
				readTXT(in, msg + rd, rdlen);
			break;
		case DNS_A:
			if (rdlen == 4 && addressOf(b, name) == NULL) {
				char ip[INET_ADDRSTRLEN];

				inet_ntop(AF_INET, msg + rd, ip, sizeof(ip));
				WMAddToArray(b->hosts, wstrprintf("%s %s", name, ip));
			}
			break;
		default:
			break;
		}
	}
}

/*
 * The servers whose address is known told (once; the same address of
 * the same kind of two services, SSH and SFTP, once); what is missing
 * asked: the SRV of an instance, the A of a host. send: the questions
 * go out (False: kept for later, as the tests read answers alone).
 */
void W_RemoteBrowserUpdate(W_RemoteBrowser *b, Bool send)
{
	unsigned char buf[1500];
	int len = 12;
	WMArrayIterator iter;
	Instance *in;

	memset(buf, 0, 12);
	WM_ITERATE_ARRAY(b->instances, in, iter) {
		const char *address = in->target ? addressOf(b, in->target) : NULL;

		if (in->told)
			continue;
		if (in->target == NULL && !in->askedSRV) {
			in->askedSRV = addQuestion(buf, sizeof(buf), &len, in->name, DNS_SRV);
			continue;
		}
		if (in->target && address == NULL) {
			if (WMFindInArray(b->askedHosts, sameHost, in->target) == WM_NOTFOUND &&
			    addQuestion(buf, sizeof(buf), &len, in->target, DNS_A))
				WMAddToArray(b->askedHosts, wstrdup(in->target));
			continue;
		}
		if (address) {
			const char *scheme = serviceTypes[in->type].scheme;
			int defaultPort = W_RemoteDefaultPort(scheme);
			W_RemoteService s;
			WMArrayIterator j;
			Instance *other;
			Bool same = False;

			in->told = True;
			WM_ITERATE_ARRAY(b->instances, other, j)
				if (other != in && other->told && other->target && strcmp(serviceTypes[other->type].scheme, scheme) == 0 &&
				    strcasecmp(other->target, in->target) == 0 && other->port == in->port)
					same = True;
			if (same)
				continue;
			s.name = instanceLabel(in->name);
			s.scheme = wstrdup(scheme);
			s.uri = W_RemoteURI(scheme, in->user, address, in->port == defaultPort ? 0 : in->port, in->path);
			if (b->found)
				b->found(&s, b->data);
			wfree(s.name);
			wfree(s.scheme);
			wfree(s.uri);
		}
	}
	if (send && b->fd >= 0)
		sendQuery(b, buf, len);
}

static void browserInput(int fd, int mask, void *data)
{
	W_RemoteBrowser *b = data;
	unsigned char msg[9000];
	ssize_t n;

	(void)mask;
	while ((n = recv(fd, msg, sizeof(msg), 0)) > 0)
		W_RemoteBrowserRead(b, msg, (int)n);
	W_RemoteBrowserUpdate(b, True);
}

/* the services asked for (again: packets are lost on a network) */
static void browserAsk(void *data)
{
	W_RemoteBrowser *b = data;
	unsigned char buf[512];
	int len = 12, i;

	b->timer = NULL;
	memset(buf, 0, 12);
	for (i = 0; i < SERVICE_TYPES; i++)
		addQuestion(buf, sizeof(buf), &len, serviceTypes[i].type, DNS_PTR);
	sendQuery(b, buf, len);
	if (++b->asks < BROWSE_ASKS)
		b->timer = WMAddTimerHandler(b->asks == 1 ? 1000 : 2000, browserAsk, b);
}

/*
 * The servers of the local network looked for: each one found given to
 * found (its name, kind and address, valid during the call) as it comes,
 * until W_RemoteBrowseStop. NULL when the network can not be asked (no
 * socket); listen: False makes one that only reads what it is given
 * (W_RemoteBrowserRead, W_RemoteBrowserUpdate), for the tests.
 */
W_RemoteBrowser *W_RemoteBrowse(W_RemoteFound *found, void *data, Bool listen)
{
	W_RemoteBrowser *b = wmalloc(sizeof(W_RemoteBrowser));

	b->fd = -1;
	b->found = found;
	b->data = data;
	b->instances = WMCreateArrayWithDestructor(8, freeInstance);
	b->hosts = WMCreateArrayWithDestructor(8, wfree);
	b->askedHosts = WMCreateArrayWithDestructor(8, wfree);
	if (!listen)
		return b;
	b->fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (b->fd < 0) {
		W_RemoteBrowseStop(b);
		return NULL;
	}
	{
		unsigned char ttl = 255;

		setsockopt(b->fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
	}
	b->input = WMAddInputHandler(b->fd, WIReadMask, browserInput, b);
	browserAsk(b);
	return b;
}

void W_RemoteBrowseStop(W_RemoteBrowser *b)
{
	if (b == NULL)
		return;
	if (b->input)
		WMDeleteInputHandler(b->input);
	if (b->timer)
		WMDeleteTimerHandler(b->timer);
	if (b->fd >= 0)
		close(b->fd);
	WMFreeArray(b->instances);
	WMFreeArray(b->hosts);
	WMFreeArray(b->askedHosts);
	wfree(b);
}

/* --- whether a server answers ------------------------------------------------------- */

#include <netdb.h>

#define PROBE_TIMEOUT 5000	/* ms: no answer by then, none */

/* the port a kind of server is reached at when its address names none */
int W_RemoteDefaultPort(const char *scheme)
{
	if (strcmp(scheme, "sftp") == 0)
		return 22;
	if (strcmp(scheme, "smb") == 0)
		return 445;
	if (strcmp(scheme, "dav") == 0)
		return 80;
	if (strcmp(scheme, "davs") == 0)
		return 443;
	return 21;	/* ftp, ftps */
}

struct W_RemoteProbe {
	int fd;
	WMHandlerID input, timer;
	W_RemoteProbeDone *done;
	void *data;
	char *why;	/* what went wrong before it began (told at once, after the call) */
};

static void probeFinish(W_RemoteProbe *p, Bool reached, const char *why)
{
	W_RemoteProbeDone *done = p->done;
	void *data = p->data;
	char *keep = why ? wstrdup(why) : NULL;

	W_RemoteProbeCancel(p);
	done(reached, keep, data);
	wfree(keep);
}

static void probeWritable(int fd, int mask, void *data)
{
	W_RemoteProbe *p = data;
	int err = 0;
	socklen_t len = sizeof(err);

	(void)mask;
	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0)
		err = errno;
	probeFinish(p, err == 0, err ? strerror(err) : NULL);
}

static void probeTimeout(void *data)
{
	W_RemoteProbe *p = data;

	p->timer = NULL;
	if (p->why)
		probeFinish(p, False, p->why);
	else
		probeFinish(p, False, _("The server does not answer"));
}

/* reached through another computer: ssh itself tells whether it is, when it connects */
static void probeRelayed(void *data)
{
	W_RemoteProbe *p = data;

	p->timer = NULL;
	probeFinish(p, True, NULL);
}

/* the value of a line "key value" of ssh -G, NULL when another key or "none" */
static const char *sshGValue(const char *line, const char *key)
{
	size_t n = strlen(key);

	if (strncmp(line, key, n) != 0 || line[n] != ' ' || strcmp(line + n + 1, "none") == 0)
		return NULL;
	return line + n + 1;
}

/*
 * The options ssh would use to reach the server of r (ssh -G, nothing
 * connected): its lines "name value", the names in lower case. New, NULL
 * when ssh does not say.
 */
static char *sshConfigOf(W_Remote *r)
{
	int out[2], status, devnull;
	char portText[16], *text = NULL;
	size_t have = 0, size = 0;
	ssize_t n;
	pid_t pid;

	if (!inPath("ssh") || pipe(out) != 0)
		return NULL;
	snprintf(portText, sizeof(portText), "%d", r->port);
	pid = fork();
	if (pid == 0) {
		Words w = { NULL, 0 };
		int i;

		dup2(out[1], 1);
		close(out[0]);
		if ((devnull = open("/dev/null", O_RDWR)) >= 0) {
			dup2(devnull, 0);
			dup2(devnull, 2);
		}
		wordAdd(&w, "ssh");
		wordAdd(&w, "-G");
		if (r->user) {
			wordAdd(&w, "-l");
			wordAdd(&w, r->user);
		}
		if (r->port > 0) {
			wordAdd(&w, "-p");
			wordAdd(&w, portText);
		}
		for (i = 0; r->options && r->options[i]; i++) {
			wordAdd(&w, "-o");
			wordAdd(&w, r->options[i]);
		}
		wordAdd(&w, "--");
		wordAdd(&w, r->host);
		execvp("ssh", w.v);
		_exit(127);
	}
	close(out[1]);
	if (pid < 0) {
		close(out[0]);
		return NULL;
	}
	for (;;) {
		if (have + 1 >= size) {
			size = size ? size * 2 : 4096;
			text = wrealloc(text, size);
		}
		if ((n = read(out[0], text + have, size - 1 - have)) <= 0)
			break;
		have += (size_t)n;
	}
	close(out[0]);
	waitpid(pid, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || have == 0) {
		wfree(text);
		return NULL;
	}
	text[have] = 0;
	return text;
}

/*
 * Whether name is an option of ssh (a keyword of ssh_config(5)): one of
 * the names ssh -G tells, the ssh installed asked once
 */
static Bool sshKnows(const char *name, size_t n)
{
	static char *names = NULL;	/* "\nname\nname\n...", lower case */
	static Bool asked = False;
	char *key, *at;
	size_t i;

	if (!asked) {
		W_Remote any;
		char *text, *line, *save = NULL;

		asked = True;
		memset(&any, 0, sizeof(any));
		any.host = "localhost";
		if ((text = sshConfigOf(&any)) != NULL) {
			names = wstrdup("\n");
			for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
				char *more = wstrprintf("%s%.*s\n", names, (int)strcspn(line, " "), line);

				wfree(names);
				names = more;
			}
			wfree(text);
		}
	}
	if (names == NULL || n == 0)
		return False;
	key = wmalloc(n + 3);
	key[0] = '\n';
	for (i = 0; i < n; i++)
		key[i + 1] = (char)tolower((unsigned char)name[i]);
	key[n + 1] = '\n';
	key[n + 2] = 0;
	at = strstr(names, key);
	wfree(key);
	return at != NULL;
}

/*
 * How ssh would reach the server of r, as its configuration says (ssh -G:
 * the options it would use, nothing connected): the computer and port
 * (*host new, *port), and whether through another one (ProxyJump,
 * ProxyCommand). False, nothing set, when ssh does not say.
 */
static Bool sshRoute(W_Remote *r, char **host, int *port, Bool *relayed)
{
	char *text = sshConfigOf(r), *line, *save = NULL;
	Bool told = False;

	if (text) {
		*host = NULL;
		*port = 0;
		*relayed = False;
		for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
			const char *v;

			if ((v = sshGValue(line, "hostname")) && *host == NULL)
				*host = wstrdup(v);
			else if ((v = sshGValue(line, "port")))
				*port = atoi(v);
			else if (sshGValue(line, "proxyjump") || sshGValue(line, "proxycommand"))
				*relayed = True;
		}
		told = *host != NULL;
		if (!told)
			*relayed = False;
	}
	wfree(text);
	return told;
}

/*
 * Whether the server of r answers at its port (a connection to it opened
 * and closed): done told once, later, unless cancelled first. The name
 * is resolved at once; the connection waits for the events. For SFTP,
 * the computer and port that ssh's configuration gives; one reached
 * through another computer is left to ssh to reach.
 */
W_RemoteProbe *W_RemoteProbeStart(W_Remote *r, W_RemoteProbeDone *done, void *data)
{
	W_RemoteProbe *p = wmalloc(sizeof(W_RemoteProbe));
	struct addrinfo hints, *ai = NULL;
	char port[16], *host = NULL;
	int rc, sshPort = 0;
	Bool relayed = False;

	p->fd = -1;
	p->done = done;
	p->data = data;
	if (strcmp(r->scheme, "sftp") == 0 && (r->jump || (sshRoute(r, &host, &sshPort, &relayed) && relayed))) {
		wfree(host);
		/* told after the call, as an answer would be */
		p->timer = WMAddTimerHandler(0, probeRelayed, p);
		return p;
	}
	snprintf(port, sizeof(port), "%d", sshPort > 0 ? sshPort : r->port > 0 ? r->port : W_RemoteDefaultPort(r->scheme));
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	rc = getaddrinfo(host ? host : r->host, port, &hints, &ai);
	wfree(host);
	if (rc != 0 || ai == NULL) {
		p->why = wstrdup(rc == EAI_NONAME ? _("No server has this name") : gai_strerror(rc));
	} else if ((p->fd = socket(ai->ai_family, ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, ai->ai_protocol)) < 0) {
		p->why = wstrdup(strerror(errno));
	} else if (connect(p->fd, ai->ai_addr, ai->ai_addrlen) != 0 && errno != EINPROGRESS) {
		p->why = wstrdup(strerror(errno));
	}
	if (ai)
		freeaddrinfo(ai);
	if (p->why) {
		/* told after the call, as an answer would be */
		p->timer = WMAddTimerHandler(0, probeTimeout, p);
		return p;
	}
	p->input = WMAddInputHandler(p->fd, WIWriteMask, probeWritable, p);
	p->timer = WMAddTimerHandler(PROBE_TIMEOUT, probeTimeout, p);
	return p;
}

void W_RemoteProbeCancel(W_RemoteProbe *p)
{
	if (p == NULL)
		return;
	if (p->input)
		WMDeleteInputHandler(p->input);
	if (p->timer)
		WMDeleteTimerHandler(p->timer);
	if (p->fd >= 0)
		close(p->fd);
	wfree(p->why);
	wfree(p);
}

/* --- what is asked of a server without the window waiting for it ------------------------- */

#include <dirent.h>
#include <signal.h>

struct W_RemoteAsk {
	int fd;
	pid_t pid;
	WMHandlerID input;
	char buf[4096];
	size_t have;
	W_RemoteTold *told;
	void *data;
};

/*
 * A folder as it is on its server now: each entry a line, its text
 * "mode:size:mtime:may:name" (the mode of what a link leads to, "may" what
 * is true of it: 1 a link, 2 not read, 4 not written; the name escaped as
 * in an address); then 0, or -1 when it can not be read. All the window
 * shows of it: the window does not ask the mount itself.
 */
static void listFolder(int fd, const char *path)
{
	DIR *d;
	struct dirent *e;
	char line[PIPE_BUF];
	int n;

	controlTell("vfs/refresh", path, 60);
	d = opendir(path);
	while (d && (e = readdir(d)) != NULL) {
		char *full, *name;
		struct stat st, l;
		int may = 0;

		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		full = wstrprintf("%s/%s", path, e->d_name);
		name = escaped(e->d_name, NULL);
		memset(&st, 0, sizeof(st));
		if (lstat(full, &l) == 0 && S_ISLNK(l.st_mode))
			may |= 1;
		if (stat(full, &st) != 0 && lstat(full, &st) != 0)
			memset(&st, 0, sizeof(st));	/* gone meanwhile */
		if (access(full, R_OK) != 0)
			may |= 2;
		else if (access(full, W_OK) != 0)
			may |= 4;
		n = snprintf(line, sizeof(line), "0 1 %lo:%lld:%lld:%d:%s\n", (unsigned long)st.st_mode, (long long)st.st_size,
			     (long long)st.st_mtime, may, name);
		wfree(full);
		wfree(name);
		if (n < (int)sizeof(line) && write(fd, line, (size_t)n) != n)
			_exit(1);
	}
	n = snprintf(line, sizeof(line), "0 %d\n", d ? 0 : -1);
	if (d)
		closedir(d);
	if (write(fd, line, (size_t)n) != n)
		_exit(1);
}

/* a line of listFolder read: its name (new), NULL when it is none */
char *W_RemoteListed(const char *text, unsigned long *mode, long long *size, long long *mtime, int *may)
{
	const char *name = text;
	int i;

	if (text == NULL || sscanf(text, "%lo:%lld:%lld:%d:", mode, size, mtime, may) != 4)
		return NULL;
	for (i = 0; i < 4 && name; i++)
		if ((name = strchr(name, ':')) != NULL)
			name++;
	return name && *name ? unescaped(name, strlen(name)) : NULL;
}

/* the answer for one path: the entries of a folder, the bytes free, its type (*text); -1 none */
static long long answerOf(int what, const char *path, Bool hidden, const char **text)
{
	struct dirent *e;
	struct statvfs fs;
	long long n = 0;
	DIR *d;

	if (what == W_REMOTE_ASK_FREE)
		return statvfs(path, &fs) != 0 || fs.f_blocks == 0 ? -1 : (long long)fs.f_bavail * (long long)fs.f_frsize;
	if (what == W_REMOTE_ASK_TRASH)
		return W_FileTrashItems(path);
	if (what == W_REMOTE_ASK_TYPE) {
		*text = WMMimeTypeOfFile(path);
		return *text ? 0 : -1;
	}
	/* as it is on the server now, what the mount knows of the folders in it kept (rclone's vfs/refresh) */
	if (what == W_REMOTE_ASK_COUNT)
		controlTell("vfs/refresh", path, 60);
	if ((d = opendir(path)) == NULL)
		return -1;
	while ((e = readdir(d)) != NULL)
		if (e->d_name[0] != '.' || (hidden && strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0))
			n++;
	closedir(d);
	return n;
}

#define ASK_READ 2048	/* read at once: what is left of a line before it, and it, hold fewer lines than ASK_LINES */
#define ASK_LINES 1024

static void askReadable(int fd, int mask, void *data)
{
	W_RemoteAsk *a = data;
	W_RemoteTold *told = a->told;
	void *toldData = a->data;
	ssize_t n = read(fd, a->buf + a->have, WMIN(ASK_READ, sizeof(a->buf) - a->have));
	int indexes[ASK_LINES], count = 0, i;
	long long values[ASK_LINES];
	char *texts[ASK_LINES];
	Bool over, wanted = True;

	(void)mask;
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	over = n <= 0;
	a->have += n > 0 ? (size_t)n : 0;
	for (;;) {
		char *nl = memchr(a->buf, '\n', a->have), *end, *rest;
		size_t used;

		if (nl == NULL || count == ASK_LINES)
			break;
		*nl = 0;
		/* the index, the value, the text when there is one */
		indexes[count] = (int)strtol(a->buf, &end, 10);
		values[count] = strtoll(end, &rest, 10);
		if (end != a->buf && rest != end) {
			while (*rest == ' ')
				rest++;
			texts[count++] = *rest ? wstrdup(rest) : NULL;
		}
		used = (size_t)(nl - a->buf) + 1;
		memmove(a->buf, a->buf + used, a->have - used);
		a->have -= used;
	}
	if (over) {
		WMDeleteInputHandler(a->input);
		a->input = NULL;
	}
	/* a may be cancelled by what is told: not used after */
	for (i = 0; i < count; i++) {
		wanted = wanted && told(a, indexes[i], values[i], texts[i], False, toldData);
		wfree(texts[i]);
	}
	if (over && wanted)
		told(a, -1, -1, NULL, True, toldData);
}

/*
 * Each path asked of its server in turn, by a process of its own: told as
 * they come, then that it is over (the one who asked cancels it then, and
 * whenever it is no longer wanted). Each answer in one write: whole lines.
 */
W_RemoteAsk *W_RemoteAskStart(int what, WMArray *paths, Bool hidden, W_RemoteTold *told, void *data)
{
	W_RemoteAsk *a;
	int fds[2];
	pid_t pid;

	if (pipe(fds) != 0)
		return NULL;
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	pid = fork();
	if (pid == 0) {
		int i, n = (int)WMGetArrayItemCount(paths);
		char line[512];

		wcloseinherited(fds[1]);
		signal(SIGPIPE, SIG_DFL);	/* this program ended: so does it */
		for (i = 0; i < n; i++) {
			const char *text = NULL;
			long long value;
			int len;

			if (what == W_REMOTE_ASK_LIST) {
				listFolder(fds[1], WMGetFromArray(paths, i));
				continue;
			}
			value = answerOf(what, WMGetFromArray(paths, i), hidden, &text);
			len = snprintf(line, sizeof(line), "%d %lld %.255s\n", i, value, text ? text : "");

			if (write(fds[1], line, (size_t)len) != len)
				break;
		}
		_exit(0);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return NULL;
	}
	a = wmalloc(sizeof(W_RemoteAsk));
	a->fd = fds[0];
	a->pid = pid;
	a->told = told;
	a->data = data;
	a->input = WMAddInputHandler(a->fd, WIReadMask, askReadable, a);
	return a;
}

static pid_t *endedPids;	/* told to end, not yet seen to have */
static int endedCount;

static void reapEnded(void)
{
	int i, status;

	for (i = 0; i < endedCount;)
		if (waitpid(endedPids[i], &status, WNOHANG) != 0)
			endedPids[i] = endedPids[--endedCount];
		else
			i++;
}

static void ended(pid_t pid)
{
	endedPids = wrealloc(endedPids, sizeof(pid_t) * (size_t)(endedCount + 1));
	endedPids[endedCount++] = pid;
	reapEnded();
}

/*
 * A process told to end may be waiting for the server still, the mount in
 * use until it is answered: its pipe is kept until it is gone (its end
 * read), and who waits for all of them told then
 */
#define QUIET_TIMEOUT 10000	/* ms: a server that does not answer is not waited for longer */

typedef struct {
	void (*proc)(void *data);
	void *data;
	WMHandlerID timer;
} Waiting;

static int endingCount;
static WMArray *waitings;

static void tellWaiting(Waiting *w)
{
	WMRemoveFromArray(waitings, w);
	if (w->timer)
		WMDeleteTimerHandler(w->timer);
	w->proc(w->data);
	wfree(w);
}

static void waitedEnough(void *data)
{
	Waiting *w = data;

	w->timer = NULL;
	tellWaiting(w);
}

static void endingReadable(int fd, int mask, void *data)
{
	W_RemoteAsk *a = data;
	char rest[512];
	ssize_t n = read(fd, rest, sizeof(rest));

	(void)mask;
	if (n > 0 || (n < 0 && (errno == EINTR || errno == EAGAIN)))
		return;
	WMDeleteInputHandler(a->input);
	close(a->fd);
	ended(a->pid);
	wfree(a);
	endingCount--;
	while (endingCount == 0 && waitings && WMGetArrayItemCount(waitings) > 0)
		tellWaiting(WMGetFromArray(waitings, 0));
}

/* proc called when none of those cancelled uses a mount any more: now, or later */
void W_RemoteWhenQuiet(void (*proc)(void *data), void *data)
{
	Waiting *w;

	if (endingCount == 0) {
		proc(data);
		return;
	}
	w = wmalloc(sizeof(Waiting));
	w->proc = proc;
	w->data = data;
	w->timer = WMAddTimerHandler(QUIET_TIMEOUT, waitedEnough, w);
	if (waitings == NULL)
		waitings = WMCreateArray(2);
	WMAddToArray(waitings, w);
}

void W_RemoteAskCancel(W_RemoteAsk *a)
{
	if (a == NULL)
		return;
	if (a->input == NULL) {	/* it was over */
		close(a->fd);
		ended(a->pid);
		wfree(a);
		return;
	}
	WMDeleteInputHandler(a->input);
	kill(a->pid, SIGKILL);
	endingCount++;
	a->input = WMAddInputHandler(a->fd, WIReadMask, endingReadable, a);
}

/* --- whether a server mounted is still there ----------------------------------------------- */

/*
 * ssh asked to reach the server, by the shared connection when there is
 * one: what mounts it only says, after trying for long, that it can not be
 * read. Nothing is asked of the person.
 */
struct W_RemoteCheck {
	int fd;
	pid_t pid;
	WMHandlerID input;
	W_Remote *r;
	char said[8192];
	size_t have;
	W_RemoteCheckDone *done;
	void *data;
};

static void checkReadable(int fd, int mask, void *data)
{
	W_RemoteCheck *c = data;
	W_RemoteCheckDone *done = c->done;
	void *doneData = c->data;
	char *why = NULL, *host = NULL, *print = NULL, rest[512];
	int status = 0, kind = W_REMOTE_OTHER;
	Bool full = c->have >= sizeof(c->said) - 1;
	ssize_t n = full ? read(fd, rest, sizeof(rest)) : read(fd, c->said + c->have, sizeof(c->said) - 1 - c->have);

	(void)mask;
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n > 0) {
		c->have += full ? 0 : (size_t)n;
		return;
	}
	c->said[c->have] = 0;
	while (waitpid(c->pid, &status, 0) < 0 && errno == EINTR)
		;
	c->pid = 0;
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		why = W_RemoteExplain(c->r, c->said, &kind, &host, &print);
	W_RemoteCheckCancel(c);
	done(why, kind, doneData);
	wfree(why);
	wfree(host);
	wfree(print);
}

/* done told once, later, unless cancelled first; NULL: it can not be known (not by SSH) */
W_RemoteCheck *W_RemoteCheckStart(W_Remote *r, W_RemoteCheckDone *done, void *data)
{
	Words w = { NULL, 0 };
	W_RemoteCheck *c;
	W_Remote *own;
	char *uri;
	int fds[2], i;
	pid_t pid;

	reapEnded();
	if (strcmp(r->scheme, "sftp") != 0 || !inPath("ssh"))
		return NULL;
	uri = W_RemoteToURI(r);
	own = W_RemoteParse(uri);
	wfree(uri);
	if (own == NULL)
		return NULL;
	if (pipe(fds) != 0) {
		W_RemoteFree(own);
		return NULL;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	sshOptionWords(r, &w);
	sharedWords(r, &w, False);
	wordAdd(&w, "-o");
	wordAdd(&w, "BatchMode=yes");
	wordAdd(&w, "-o");
	wordAdd(&w, "ConnectTimeout=15");
	wordAdd(&w, "-s");
	wordAdd(&w, r->host);
	wordAdd(&w, "sftp");
	pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDWR);

		dup2(nul, 0);
		dup2(nul, 1);
		dup2(fds[1], 2);
		wcloseinherited(-1);
		signal(SIGPIPE, SIG_DFL);
		setenv("LC_ALL", "C", 1);	/* its words are read */
		execvp(w.v[0], w.v);
		_exit(255);
	}
	close(fds[1]);
	for (i = 0; i < w.n; i++)
		wfree(w.v[i]);
	wfree(w.v);
	if (pid < 0) {
		close(fds[0]);
		W_RemoteFree(own);
		return NULL;
	}
	c = wmalloc(sizeof(W_RemoteCheck));
	c->fd = fds[0];
	c->pid = pid;
	c->r = own;
	c->have = 0;
	c->done = done;
	c->data = data;
	c->input = WMAddInputHandler(c->fd, WIReadMask, checkReadable, c);
	return c;
}

void W_RemoteCheckCancel(W_RemoteCheck *c)
{
	if (c == NULL)
		return;
	WMDeleteInputHandler(c->input);
	close(c->fd);
	if (c->pid > 0) {
		kill(c->pid, SIGTERM);
		ended(c->pid);
	}
	W_RemoteFree(c->r);
	wfree(c);
}

/* --- the changes of a folder of a server, told by the server ------------------------------ */

/*
 * The server's own watcher, inotifywait of inotify-tools, run there by ssh
 * for the folder viewed: nothing is asked again and again, nothing is put
 * on the server. Where there is none (or no command may be run: files
 * only, read only...) it ends, and the folder is as it was when opened.
 */
struct W_RemoteWatch {
	int fd;
	pid_t pid;
	WMHandlerID input;
	char buf[8192];
	size_t have;
	Bool ready;
	W_RemoteChanged *changed;
	void *data;
};

static void watchReadable(int fd, int mask, void *data)
{
	W_RemoteWatch *w = data;
	ssize_t n = read(fd, w->buf + w->have, sizeof(w->buf) - 1 - w->have);
	Bool ready = False, changed = False;
	char *nl;

	(void)mask;
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {
		int status = 0, why = W_REMOTE_WATCH_ENDED;

		WMDeleteInputHandler(w->input);
		w->input = NULL;
		if (w->pid > 0) {
			while (waitpid(w->pid, &status, 0) < 0 && errno == EINTR)
				;
			w->pid = 0;
		}
		/* not there, or not to be run: ssh itself failing is 255 */
		if (!w->ready && WIFEXITED(status) && WEXITSTATUS(status) != 255)
			why = W_REMOTE_WATCH_NONE;
		w->changed(w, why, w->data);
		return;
	}
	w->have += (size_t)n;
	while ((nl = memchr(w->buf, '\n', w->have)) != NULL) {
		size_t used = (size_t)(nl - w->buf) + 1;

		*nl = 0;
		if (strncmp(w->buf, "Watches established", 19) == 0)
			ready = True;
		else if (w->ready && strncmp(w->buf, "wings|", 6) == 0)
			changed = True;
		w->ready = w->ready || ready;
		memmove(w->buf, w->buf + used, w->have - used);
		w->have -= used;
	}
	if (w->have >= sizeof(w->buf) - 1)
		w->have = 0;	/* no line is so long */
	if (ready)
		w->changed(w, W_REMOTE_WATCH_READY, w->data);
	else if (changed)
		w->changed(w, W_REMOTE_WATCH_CHANGED, w->data);
}

/* the folder of r watched (its path), NULL when it can not be */
W_RemoteWatch *W_RemoteWatchStart(W_Remote *r, W_RemoteChanged *changed, void *data)
{
	Words w = { NULL, 0 };
	W_RemoteWatch *watch;
	char *dir;
	int fds[2], i;
	pid_t pid;

	reapEnded();
	if (strcmp(r->scheme, "sftp") != 0 || !inPath("ssh") || pipe(fds) != 0)
		return NULL;
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	sshOptionWords(r, &w);
	sharedWords(r, &w, False);
	wordAdd(&w, "-o");
	wordAdd(&w, "BatchMode=yes");
	wordAdd(&w, "-tt");	/* a terminal of its own: the watcher ends there when ssh does here */
	wordAdd(&w, r->host);
	dir = shellQuoted(r->path && *r->path ? r->path : "/");
	wordAddTaken(&w, wstrprintf("exec env LC_ALL=C inotifywait -m -e create,delete,moved_to,moved_from,close_write,attrib "
				    "--format 'wings|%%e' -- %s", dir));
	wfree(dir);
	pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);

		dup2(nul, 0);
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		wcloseinherited(-1);
		signal(SIGPIPE, SIG_DFL);
		setpgid(0, 0);
		execvp(w.v[0], w.v);
		_exit(255);
	}
	close(fds[1]);
	for (i = 0; i < w.n; i++)
		wfree(w.v[i]);
	wfree(w.v);
	if (pid < 0) {
		close(fds[0]);
		return NULL;
	}
	watch = wmalloc(sizeof(W_RemoteWatch));
	watch->fd = fds[0];
	watch->pid = pid;
	watch->changed = changed;
	watch->data = data;
	watch->input = WMAddInputHandler(watch->fd, WIReadMask, watchReadable, watch);
	return watch;
}

void W_RemoteWatchStop(W_RemoteWatch *w)
{
	if (w == NULL)
		return;
	if (w->input)
		WMDeleteInputHandler(w->input);
	close(w->fd);
	if (w->pid > 0) {
		kill(w->pid, SIGTERM);
		ended(w->pid);
	}
	wfree(w);
}
