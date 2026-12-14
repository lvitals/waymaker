/*
 * broker.c -- wmkeys-broker: what the agents may ask, and nothing more
 *
 * Started by wmsecrets (helper.c there) when a program first reaches
 * $XDG_RUNTIME_DIR/waymaker/keys: that socket is descriptor 3, the pair
 * to the keyring descriptor 4. Each connection sends requests, one
 * property list a line (proto.c), and gets one answer a request:
 *
 *   Token         Grant                     an access token (Token,
 *                                           ExpiresIn, Scopes, Account,
 *                                           Profile): the grant's account
 *                                           and profile, from memory while
 *                                           it lasts, else refreshed
 *   RequestGrant  Agent Account Profile     the person asked on the
 *                 Days                      screen, the program that asks
 *                                           named; allowed: Grant (given
 *                                           once, its hash alone kept)
 *   ImportClient  Account Provider Json     the provider's client kept
 *                 Testing
 *   Authorize     Account Profile           the browser opened, the
 *                                           account authorized, its
 *                                           refresh token kept
 *   Test          Account Profile Provider  a token asked and used
 *   Revoke        Account Profile           revoked at the provider,
 *                                           forgotten with its grants
 *   Providers                               the providers (as on the disk
 *                                           now) and their profiles
 *   SaveProvider  Id Provider | Remove       one of the person's kept in
 *                                           $XDG_DATA_HOME/wmkeys/providers,
 *                                           or removed
 *   Discover      Issuer                    the addresses of an OpenID
 *                                           provider, as it describes them
 *   PutSecrets    Project Secrets           a project's variables (name ->
 *                                           value) kept, sealed, once the
 *                                           person allows it
 *   RunSecrets    Project Names             their values (Secrets, Missing)
 *                                           for the command that asks, once
 *                                           the person allows it
 *   SecretNames   Project                   the names it has (Names), no
 *                                           value
 *   ShowSecret    Project, Name             its value (Secrets) for the window
 *                                           to show, allowed on the screen each
 *                                           time
 *   ImportKeyring Data, File                another keyring's file, opened by
 *                                           its password typed on the screen,
 *                                           what changes allowed there (Made,
 *                                           Changed, Same: labels)
 *   Proxy         Project, Name, To,        an address of this computer (URL)
 *                 Header                    whose requests go to To with the
 *                                           secret put in Header's {}: allowed
 *                                           on the screen, never given; it lasts
 *                                           as long as the connection
 *   Backup        Files, Parts, Projects    the items of the keyring of the
 *                                           parts asked for (passwords,
 *                                           accounts, projects; all when not
 *                                           said; of the projects, those named)
 *                                           and the files, sealed by a
 *                                           passphrase typed on the screen
 *                                           (Backup)
 *   Restore       Backup                    opened by the passphrase typed on
 *                                           the screen: its items kept, its
 *                                           files given (Files, Made,
 *                                           Replaced)
 *
 * An agent is given a grant, never a refresh token or a client's
 * secret: what it holds is worth an access token at a time (an hour or
 * so), from this computer only, until the person revokes it (the item
 * deleted in wmkeys) or it expires. Every token given is written in the
 * log ($XDG_STATE_HOME/waymaker/wmkeys.log): when, which grant, agent,
 * account, profile, the program.
 *
 * The broker can not be read by the other programs of the person
 * (PR_SET_DUMPABLE), nor dumps core.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE	/* struct ucred */
#include "broker.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#define LISTEN_FD 3
#define KEYRING_FD 4
#define MAX_DAYS 3650

extern const WMCatalog WMKeysCatalogs[];

typedef struct {
	int fd;
	LineReader in;
	WMHandlerID input;
	pid_t pid;	/* the program on the other end, 0 when not known */
	int busy;	/* requests not yet answered */
	Bool closed;
} Conn;

typedef struct {
	Conn *conn;
	WMPropList *request;
	char *grantId, *agent, *account, *profile;
	unsigned char hash[32];
	GrantAsked asked;
} Asking;

static WMScreen *screen;
static WMArray *conns;

WMScreen *broker_screen(void)
{
	const char *display = getenv("WAYLAND_DISPLAY");

	if (screen == NULL && display && *display)
		screen = WMOpenScreen(NULL);
	return screen;
}

static void endIfReplaced(void);

static void freeConn(Conn *c)
{
	proxy_close_all(c);
	WMRemoveFromArray(conns, c);
	if (c->input)
		WMDeleteInputHandler(c->input);
	proto_reader_free(&c->in);
	close(c->fd);
	wfree(c);
	endIfReplaced();
}

/* an answer for the connection (taken), when it is still there */
static void reply(WMPropList *answer, void *data)
{
	Conn *c = data;

	if (!c->closed)
		proto_write(c->fd, answer);
	c->busy--;
	if (c->closed && c->busy == 0)
		freeConn(c);
}

static void replyTaken(Conn *c, WMPropList *answer)
{
	reply(answer, c);
	WMReleasePropList(answer);
}

/* --- replaced: a new broker installed over this one ----------------------------------------- */

/* Once its program is replaced (installed anew), the broker ends as soon as no one waits for it:
 * the keyring's helper starts the new one at the next connection, so what is asked is never asked
 * of an older broker that does not know it. The system says so (inotify), nothing is looked at
 * again and again. */

static Bool replaced;

static void endIfReplaced(void)
{
	if (replaced && WMGetArrayItemCount(conns) == 0)
		exit(0);
}

static void programChanged(int fd, int mask, void *data)
{
	char events[4096], exe[PATH_MAX];
	ssize_t n;

	(void)mask;
	(void)data;
	while ((n = read(fd, events, sizeof(events))) > 0)
		;
	n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0) {
		exe[n] = 0;
		/* the program it runs no longer there under its name: replaced, or removed */
		if (strstr(exe, " (deleted)") != NULL) {
			replaced = True;
			endIfReplaced();
		}
	}
}

static void watchProgram(void)
{
	char exe[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	int fd;

	if (n <= 0 || (fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK)) < 0)
		return;
	exe[n] = 0;
	/* the link count changed (the name taken from it), or it moved away */
	if (inotify_add_watch(fd, exe, IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF) < 0) {
		close(fd);
		return;
	}
	WMAddInputHandler(fd, WIReadMask, programChanged, NULL);
}

/* --- grants ---------------------------------------------------------------------------- */

static void freeAsking(Asking *a)
{
	if (a->request)
		WMReleasePropList(a->request);
	wfree(a->grantId);
	wfree(a->agent);
	wfree(a->account);
	wfree(a->profile);
	wfree(a->asked.agent);
	wfree(a->asked.account);
	wfree(a->asked.profile);
	wfree(a->asked.requester);
	wipe(a->hash, sizeof(a->hash));
	wfree(a);
}

static void tokenGiven(const char *token, long expiresIn, const char *scopes, const char *why, void *data)
{
	Asking *a = data;
	char in[32];

	if (token == NULL) {
		audit("refused", a->grantId, a->agent, a->account, a->profile, a->conn->pid);
		replyTaken(a->conn, answer_error(why));
	} else {
		WMPropList *answer;

		snprintf(in, sizeof(in), "%ld", expiresIn);
		answer = pl_dict("Token", token, "ExpiresIn", in, "Scopes", scopes ? scopes : "", "Account", a->account,
				 "Profile", a->profile, NULL);
		audit("token", a->grantId, a->agent, a->account, a->profile, a->conn->pid);
		reply(answer, a->conn);
		wipe((void *)pl_get_str(answer, "Token"), strlen(token));
		WMReleasePropList(answer);
	}
	freeAsking(a);
}

static void grantFound(WMPropList *answer, const char *why, void *data)
{
	Asking *a = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL, *item, *attrs, *secret;
	const char *expires;
	char hex[65];
	int i;

	item = items && WMIsPLArray(items) && WMGetPropListItemCount(items) == 1 ? WMGetFromPLArray(items, 0) : NULL;
	attrs = pl_get(item, "Attributes");
	secret = pl_get(item, "Secret");
	for (i = 0; i < 32; i++)
		snprintf(hex + i * 2, 3, "%02x", a->hash[i]);
	if (why || item == NULL || secret == NULL || !WMIsPLData(secret) || WMGetPLDataLength(secret) != 64 ||
	    !same_bytes(WMGetPLDataBytes(secret), hex, 64)) {
		audit("refused", a->grantId, NULL, NULL, NULL, a->conn->pid);
		replyTaken(a->conn, answer_error(why && strstr(why, "locked") ? why : _("This grant is not valid (revoked?)")));
		freeAsking(a);
		return;
	}
	expires = pl_get_str(attrs, EXPIRES_ATTRIBUTE);
	a->agent = wstrdup(pl_get_str(attrs, AGENT_ATTRIBUTE) ? pl_get_str(attrs, AGENT_ATTRIBUTE) : "");
	a->account = wstrdup(pl_get_str(attrs, ACCOUNT_ATTRIBUTE) ? pl_get_str(attrs, ACCOUNT_ATTRIBUTE) : "");
	a->profile = wstrdup(pl_get_str(attrs, PROFILE_ATTRIBUTE) ? pl_get_str(attrs, PROFILE_ATTRIBUTE) : "");
	if (expires && strcmp(expires, "never") != 0 && atol(expires) < (long)time(NULL)) {
		audit("expired", a->grantId, a->agent, a->account, a->profile, a->conn->pid);
		replyTaken(a->conn, answer_error(_("This grant has expired: ask for another")));
		freeAsking(a);
		return;
	}
	oauth_access_token(a->account, a->profile, tokenGiven, a);
}

/* a grant: wmk1.<id>.<secret>; its id and its secret's hash */
static Bool readGrant(const char *grant, Asking *a)
{
	const char *dot1, *dot2;

	if (grant == NULL || strncmp(grant, GRANT_PREFIX ".", sizeof(GRANT_PREFIX)) != 0)
		return False;
	dot1 = grant + sizeof(GRANT_PREFIX) - 1;
	dot2 = strchr(dot1 + 1, '.');
	if (dot2 == NULL || dot2 == dot1 + 1 || dot2[1] == 0)
		return False;
	a->grantId = wstrndup(dot1 + 1, (size_t)(dot2 - dot1 - 1));
	sha256(dot2 + 1, strlen(dot2 + 1), a->hash);
	return True;
}

static void token(Conn *c, WMPropList *request)
{
	Asking *a = wmalloc(sizeof(Asking));
	WMPropList *attrs;

	a->conn = c;
	if (!readGrant(pl_get_str(request, "Grant"), a)) {
		replyTaken(c, answer_error(_("This is not a grant of wmkeys")));
		freeAsking(a);
		return;
	}
	attrs = pl_dict(KIND_ATTRIBUTE, KIND_GRANT, GRANT_ATTRIBUTE, a->grantId, NULL);
	keyring_ask("Get", attrs, NULL, NULL, 0, grantFound, a);
	WMReleasePropList(attrs);
}

static void grantKept(WMPropList *answer, const char *why, void *data)
{
	Asking *a = data;

	(void)answer;
	if (why) {
		replyTaken(a->conn, answer_error(why));
	} else {
		WMPropList *out = pl_dict("Id", a->grantId, NULL);
		char *grant = pl_get_str(a->request, "Grant") ? wstrdup(pl_get_str(a->request, "Grant")) : NULL;

		pl_put_str(out, "Grant", grant);
		pl_put_str(out, "Expires", pl_get_str(a->request, "Expires"));
		audit("granted", a->grantId, a->asked.agent, a->asked.account, a->asked.profile, a->conn->pid);
		reply(out, a->conn);
		wipe_string(grant);
		WMReleasePropList(out);
	}
	freeAsking(a);
}

/* the person answered: refused, or the grant made and kept (its hash), given once */
static void confirmed(int days, void *data)
{
	Asking *a = data;
	unsigned char id[9], secret[32];
	char *idText, *secretText, *grant, hex[65], when[32], until[32];
	WMPropList *attrs;
	int i;

	if (days < 0) {
		audit("denied", NULL, a->asked.agent, a->asked.account, a->asked.profile, a->conn->pid);
		replyTaken(a->conn, answer_error(_("The person did not allow it")));
		freeAsking(a);
		return;
	}
	random_bytes(id, sizeof(id));
	random_bytes(secret, sizeof(secret));
	idText = base64url_encode(id, sizeof(id));
	secretText = base64url_encode(secret, sizeof(secret));
	wipe(secret, sizeof(secret));
	grant = wstrprintf(GRANT_PREFIX ".%s.%s", idText, secretText);
	sha256(secretText, strlen(secretText), a->hash);
	wipe_string(secretText);
	for (i = 0; i < 32; i++)
		snprintf(hex + i * 2, 3, "%02x", a->hash[i]);
	snprintf(when, sizeof(when), "%ld", (long)time(NULL));
	if (days == 0)
		snprintf(until, sizeof(until), "never");
	else
		snprintf(until, sizeof(until), "%ld", (long)time(NULL) + (long)days * 86400L);
	attrs = pl_dict(KIND_ATTRIBUTE, KIND_GRANT, GRANT_ATTRIBUTE, idText, AGENT_ATTRIBUTE, a->asked.agent,
			ACCOUNT_ATTRIBUTE, a->asked.account, PROFILE_ATTRIBUTE, a->asked.profile, EXPIRES_ATTRIBUTE, until,
			CREATED_ATTRIBUTE, when, REQUESTER_ATTRIBUTE, a->asked.requester ? a->asked.requester : "", NULL);
	a->grantId = idText;
	pl_put_str(a->request, "Grant", grant);
	pl_put_str(a->request, "Expires", until);
	wipe_string(grant);
	{
		char *label = wstrprintf(_("Access of the agent \"%s\" to %s (%s)"), a->asked.agent, a->asked.account,
					 a->asked.profile);

		keyring_ask("Put", attrs, label, (const unsigned char *)hex, 64, grantKept, a);
		wfree(label);
	}
	WMReleasePropList(attrs);
}

static void profileFound(WMPropList *answer, const char *why, void *data)
{
	Asking *a = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL;

	if (why || items == NULL || WMGetPropListItemCount(items) == 0) {
		char *t = wstrprintf(_("The profile \"%s\" of %s is not authorized: authorize it in wmkeys first"),
				     a->asked.profile, a->asked.account);

		replyTaken(a->conn, answer_error(why ? why : t));
		wfree(t);
		freeAsking(a);
		return;
	}
	confirm_grant(&a->asked, confirmed, a);
}

/* what /proc/PID/<what> links to (new), NULL when it can not be read */
static char *procLink(pid_t pid, const char *what)
{
	char link[64], path[4096];
	ssize_t n;

	if (pid <= 0)
		return NULL;
	snprintf(link, sizeof(link), "/proc/%ld/%s", (long)pid, what);
	n = readlink(link, path, sizeof(path) - 1);
	if (n <= 0)
		return NULL;
	path[n] = 0;
	return wstrdup(path);
}

/* the program at the other end of the connection: its path, or its number (new) */
/* the name a process gives itself (/proc/PID/comm): readable even when its executable is not (a process that
 * keeps its memory from others, as wmkeys' window does); NULL when none */
static char *commOf(pid_t pid)
{
	char path[64], name[64] = "";
	FILE *f;

	snprintf(path, sizeof(path), "/proc/%ld/comm", (long)pid);
	if ((f = fopen(path, "r")) == NULL)
		return NULL;
	if (fgets(name, sizeof(name), f) == NULL)
		name[0] = 0;
	fclose(f);
	name[strcspn(name, "\n")] = 0;
	return *name ? wstrdup(name) : NULL;
}

static char *requesterOf(pid_t pid)
{
	char *exe = procLink(pid, "exe"), *out;

	if (pid <= 0)
		return wstrdup(_("an unknown program"));
	if (exe == NULL) {
		/* its own name only: a program may give itself any, so said as such */
		char *name = commOf(pid);

		out = name ? wstrprintf(_("A program named \"%s\" (process %ld; the system does not show its executable)"), name,
					(long)pid)
			   : wstrprintf(_("The program %ld"), (long)pid);
		wfree(name);
		return out;
	}
	out = wstrprintf("%s (%ld)", exe, (long)pid);
	wfree(exe);
	return out;
}

/* its command line, as the system has it (new): each argument with a space or a quote quoted */
static char *commandOf(pid_t pid)
{
	char path[64], buf[16384];
	WMData *out;
	size_t at;
	ssize_t n = -1;
	int fd;
	char *text;

	if (pid > 0) {
		snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
		if ((fd = open(path, O_RDONLY | O_CLOEXEC)) >= 0) {
			n = read(fd, buf, sizeof(buf) - 1);
			close(fd);
		}
	}
	if (n <= 0)
		return wstrdup(_("not known"));
	buf[n] = 0;
	out = WMCreateDataWithCapacity((unsigned)n + 16);
	for (at = 0; at < (size_t)n; at += strlen(buf + at) + 1) {
		const char *arg = buf + at;
		Bool quote = *arg == 0 || strpbrk(arg, " \t\n'\"\\$`") != NULL;

		if (at)
			WMAppendDataBytes(out, " ", 1);
		if (quote) {
			const char *s;

			WMAppendDataBytes(out, "'", 1);
			for (s = arg; *s; s++) {
				if (*s == '\'')
					WMAppendDataBytes(out, "'\\''", 4);
				else
					WMAppendDataBytes(out, s, 1);
			}
			WMAppendDataBytes(out, "'", 1);
		} else {
			WMAppendDataBytes(out, arg, (unsigned)strlen(arg));
		}
	}
	WMAppendDataBytes(out, "", 1);
	text = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return text;
}

static void requestGrant(Conn *c, WMPropList *request)
{
	Asking *a;
	const char *agent = pl_get_str(request, "Agent"), *account = pl_get_str(request, "Account");
	const char *profile = pl_get_str(request, "Profile"), *days = pl_get_str(request, "Days");
	WMPropList *attrs;

	if (agent == NULL || *agent == 0 || account == NULL || profile == NULL) {
		replyTaken(c, answer_error(_("An agent's name, an account and a profile are needed")));
		return;
	}
	a = wmalloc(sizeof(Asking));
	a->conn = c;
	a->request = WMDeepCopyPropList(request);
	a->asked.agent = wstrdup(agent);
	a->asked.account = wstrdup(account);
	a->asked.profile = wstrdup(profile);
	a->asked.pid = c->pid;
	a->asked.requester = requesterOf(c->pid);
	a->asked.days = days ? atoi(days) : 30;
	if (a->asked.days < 0 || a->asked.days > MAX_DAYS)
		a->asked.days = 30;
	attrs = pl_dict(KIND_ATTRIBUTE, KIND_TOKEN, ACCOUNT_ATTRIBUTE, account, PROFILE_ATTRIBUTE, profile, NULL);
	keyring_ask("Search", attrs, NULL, NULL, 0, profileFound, a);
	WMReleasePropList(attrs);
}

/* the providers as they are on the disk now (a provider holds no secret: all of it), each with Own
 * YES when it is the person's (in $XDG_DATA_HOME: changed and removed here) */
static void providers(Conn *c)
{
	WMPropList *all, *out = WMCreatePLDictionary(NULL, NULL), *keys;
	char *own = oauth_own_folder();
	int i;

	oauth_reload_providers();
	all = oauth_providers();
	keys = WMGetPLDictionaryKeys(all);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i), *d = WMDeepCopyPropList(WMGetFromPLDictionary(all, k));
		char *path = wstrprintf("%s/%s.oauth", own, WMGetFromPLString(k));

		pl_put_str(d, "Own", access(path, F_OK) == 0 ? "YES" : "NO");
		wfree(path);
		WMPutInPLDictionary(out, k, d);
		WMReleasePropList(d);
	}
	wfree(own);
	WMReleasePropList(keys);
	{
		WMPropList *answer = WMCreatePLDictionary(NULL, NULL);

		pl_put(answer, "Providers", out);
		replyTaken(c, answer);
	}
}

/* a name a provider's file may have: letters, digits, - _ . (not first) */
static Bool providerId(const char *id)
{
	const char *s;

	if (id == NULL || *id == 0 || *id == '.' || strlen(id) > 64)
		return False;
	for (s = id; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' ||
		      *s == '_' || *s == '.'))
			return False;
	return True;
}

static void makeFolders(const char *path)
{
	char *p = wstrdup(path), *s;

	for (s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0700);
			*s = '/';
		}
	mkdir(p, 0700);
	wfree(p);
}

/* a provider of the person's kept (Id, Provider) or removed (Id alone, Remove YES) */
static void saveProvider(Conn *c, WMPropList *request)
{
	const char *id = pl_get_str(request, "Id"), *auth, *token;
	WMPropList *p = pl_get(request, "Provider");
	char *own = oauth_own_folder(), *path;

	if (!providerId(id)) {
		replyTaken(c, answer_error(_("A provider's name is letters, digits, - _ and .")));
		wfree(own);
		return;
	}
	path = wstrprintf("%s/%s.oauth", own, id);
	if (pl_get_str(request, "Remove")) {
		if (unlink(path) != 0)
			replyTaken(c, answer_error(_("Only the providers you added can be removed")));
		else
			replyTaken(c, pl_dict("Id", id, NULL));
	} else if (p == NULL || !WMIsPLDictionary(p) || (auth = pl_get_str(p, "AuthorizationURL")) == NULL ||
		   (token = pl_get_str(p, "TokenURL")) == NULL || strncmp(auth, "https://", 8) != 0 || strncmp(token, "https://", 8) != 0) {
		replyTaken(c, answer_error(_("A provider needs its authorization and token addresses, both https://")));
	} else {
		WMPropList *kept = WMDeepCopyPropList(p);

		{
			WMPropList *k = pl_str("Own");

			WMRemoveFromPLDictionary(kept, k);
			WMReleasePropList(k);
		}
		makeFolders(own);
		if (WMWritePropListToFile(kept, path))
			replyTaken(c, pl_dict("Id", id, NULL));
		else
			replyTaken(c, answer_error(_("The provider could not be written")));
		WMReleasePropList(kept);
	}
	oauth_reload_providers();
	wfree(path);
	wfree(own);
}

/* --- the secrets of projects ------------------------------------------------------------- */

/* A project's variables (API keys, passwords, addresses) are sealed items: no program of the
 * session reads them on the bus. A command gets them only when the person allows it on the
 * screen, seeing its command line and its folder as the system has them; the same command in the
 * same folder may then go unasked for some hours. Keeping or replacing them is allowed on the
 * screen too: a value replaced (an address) could send the others elsewhere. */

typedef struct {
	char *key;	/* the program, its command line, its folder, the project and the names */
	long until;
} Allowed;

static WMArray *allowedRuns;

typedef struct {
	Conn *conn;
	WMPropList *names;	/* an array of the names asked, or kept */
	WMPropList *values;	/* PutSecrets: name -> value, wiped once kept */
	int at;
	RunAsked asked;
	char *key;
	char *header;	/* Proxy: the header line, {} where the secret goes */
	KeyringDone *found;	/* what is done with the values found (NULL: given) */
	WMPropList *diff;	/* PutSecrets: Made, Changed, Same, Absent (names) */
} Secrets;

/* a variable's name: a letter or _, then letters, digits, _ */
static Bool variableName(const char *s)
{
	if (s == NULL || !((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || *s == '_'))
		return False;
	for (s++; *s; s++)
		if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_'))
			return False;
	return True;
}

static Bool projectName(const char *s)
{
	return s && *s && strlen(s) <= 128 && strpbrk(s, "\n\r\"") == NULL;
}

static void wipeValues(WMPropList *values)
{
	WMPropList *keys = values ? WMGetPLDictionaryKeys(values) : NULL;
	int i;

	for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
		WMPropList *v = WMGetFromPLDictionary(values, WMGetFromPLArray(keys, i));

		if (v && WMIsPLString(v))
			wipe(WMGetFromPLString(v), strlen(WMGetFromPLString(v)));
	}
	if (keys)
		WMReleasePropList(keys);
}

static void freeSecrets(Secrets *s)
{
	if (s->names)
		WMReleasePropList(s->names);
	if (s->values) {
		wipeValues(s->values);
		WMReleasePropList(s->values);
	}
	wfree(s->asked.program);
	wfree(s->asked.command);
	wfree(s->asked.folder);
	wfree(s->asked.project);
	wfree(s->asked.names);
	wfree(s->asked.proxyTo);
	wfree(s->asked.made);
	wfree(s->asked.changed);
	wfree(s->asked.same);
	wfree(s->asked.absent);
	if (s->diff)
		WMReleasePropList(s->diff);
	wfree(s->header);
	wfree(s->key);
	wfree(s);
}

/* the names of the request (an array of variables' names), joined for the person; NULL: not names */
static char *joinedNames(WMPropList *names)
{
	WMData *out;
	char *text;
	int i;

	if (names == NULL || !WMIsPLArray(names) || WMGetPropListItemCount(names) == 0)
		return NULL;
	out = WMCreateDataWithCapacity(256);
	for (i = 0; i < WMGetPropListItemCount(names); i++) {
		WMPropList *n = WMGetFromPLArray(names, i);

		if (!WMIsPLString(n) || !variableName(WMGetFromPLString(n))) {
			WMReleaseData(out);
			return NULL;
		}
		if (i)
			WMAppendDataBytes(out, ", ", 2);
		WMAppendDataBytes(out, WMGetFromPLString(n), (unsigned)strlen(WMGetFromPLString(n)));
	}
	WMAppendDataBytes(out, "", 1);
	text = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return text;
}

/* what the system says of the program that asks, and the question's key */
static Secrets *secretsAsked(Conn *c, const char *project, WMPropList *names)
{
	Secrets *s = wmalloc(sizeof(Secrets));
	char *exe = procLink(c->pid, "exe");

	s->conn = c;
	s->names = WMRetainPropList(names);
	s->asked.project = wstrdup(project);
	s->asked.names = joinedNames(names);
	s->asked.program = requesterOf(c->pid);
	s->asked.command = commandOf(c->pid);
	s->asked.folder = procLink(c->pid, "cwd");
	if (s->asked.folder == NULL)
		s->asked.folder = wstrdup(_("a folder not known"));
	s->key = wstrprintf("%s\n%s\n%s\n%s\n%s", exe ? exe : "", s->asked.command, s->asked.folder, project,
			    s->asked.names);
	wfree(exe);
	return s;
}

static void putNext(Secrets *s);

static void secretKept(WMPropList *answer, const char *why, void *data)
{
	Secrets *s = data;

	(void)answer;
	if (why) {
		replyTaken(s->conn, answer_error(why));
		freeSecrets(s);
		return;
	}
	s->at++;
	putNext(s);
}

/* the next one kept (replaced when there), then the answer */
static void putNext(Secrets *s)
{
	const char *name, *value;
	WMPropList *attrs;
	char *label, count[16];

	if (s->at >= WMGetPropListItemCount(s->names)) {
		audit_secrets("stored", s->asked.project, s->asked.names, s->asked.command, s->conn->pid);
		snprintf(count, sizeof(count), "%d", s->at);
		{
			WMPropList *out = pl_dict("Count", count, NULL);

			if (s->diff)
				WMMergePLDictionaries(out, s->diff, False);
			replyTaken(s->conn, out);
		}
		freeSecrets(s);
		return;
	}
	name = WMGetFromPLString(WMGetFromPLArray(s->names, s->at));
	value = pl_get_str(s->values, name);
	attrs = pl_dict(KIND_ATTRIBUTE, KIND_SECRET, PROJECT_ATTRIBUTE, s->asked.project, NAME_ATTRIBUTE, name, NULL);
	label = wstrprintf("%s (%s)", name, s->asked.project);
	keyring_ask("Put", attrs, label, (const unsigned char *)(value ? value : ""), value ? strlen(value) : 0, secretKept,
		    s);
	wfree(label);
	WMReleasePropList(attrs);
}

static void keepConfirmed(int hours, void *data)
{
	Secrets *s = data;

	if (hours < 0) {
		audit_secrets("keeping refused", s->asked.project, s->asked.names, s->asked.command, s->conn->pid);
		replyTaken(s->conn, answer_error(_("The person did not allow it")));
		freeSecrets(s);
		return;
	}
	putNext(s);
}

/* the names of an array, ", " joined (new); NULL when it has none */
static char *joinedOrNull(WMPropList *names)
{
	return WMGetPropListItemCount(names) ? joinedNames(names) : NULL;
}

/* what the project keeps already, compared with what comes: new, changed, the same, absent; those to
 * write (new and changed) then asked on the screen. The comparison is said to the person only, and to
 * the program once the person allowed it: no program learns a value by trying one. */
static void keptFound(WMPropList *answer, const char *why, void *data)
{
	Secrets *s = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL, *names = WMGetPLDictionaryKeys(s->values);
	WMPropList *made = WMCreatePLArray(NULL), *changed = WMCreatePLArray(NULL), *same = WMCreatePLArray(NULL),
		   *absent = WMCreatePLArray(NULL), *write = WMCreatePLArray(NULL);
	int i, j;

	if (why) {
		replyTaken(s->conn, answer_error(why));
		WMReleasePropList(names);
		WMReleasePropList(made);
		WMReleasePropList(changed);
		WMReleasePropList(same);
		WMReleasePropList(absent);
		WMReleasePropList(write);
		freeSecrets(s);
		return;
	}
	for (i = 0; i < WMGetPropListItemCount(names); i++) {
		WMPropList *name = WMGetFromPLArray(names, i);
		const char *value = pl_get_str(s->values, WMGetFromPLString(name));
		int found = -1;

		for (j = 0; items && WMIsPLArray(items) && j < WMGetPropListItemCount(items) && found < 0; j++) {
			WMPropList *item = WMGetFromPLArray(items, j), *secret = pl_get(item, "Secret");
			const char *has = pl_get_str(pl_get(item, "Attributes"), NAME_ATTRIBUTE);

			if (has && strcmp(has, WMGetFromPLString(name)) == 0)
				found = secret && WMIsPLData(secret) && value && strlen(value) == (size_t)WMGetPLDataLength(secret) &&
						same_bytes(WMGetPLDataBytes(secret), value, strlen(value))
					? 1 : 0;
		}
		if (found < 0)
			WMAddToPLArray(made, name);
		else if (found == 0)
			WMAddToPLArray(changed, name);
		else
			WMAddToPLArray(same, name);
		if (found <= 0)
			WMAddToPLArray(write, name);
	}
	for (j = 0; items && WMIsPLArray(items) && j < WMGetPropListItemCount(items); j++) {
		const char *has = pl_get_str(pl_get(WMGetFromPLArray(items, j), "Attributes"), NAME_ATTRIBUTE);

		if (has && pl_get(s->values, has) == NULL) {
			WMPropList *n = pl_str(has);

			WMAddToPLArray(absent, n);
			WMReleasePropList(n);
		}
	}
	WMReleasePropList(names);
	WMReleasePropList(s->names);
	s->names = write;
	s->diff = WMCreatePLDictionary(NULL, NULL);
	pl_put(s->diff, "Made", made);
	pl_put(s->diff, "Changed", changed);
	pl_put(s->diff, "Same", same);
	pl_put(s->diff, "Absent", absent);
	s->asked.made = joinedOrNull(made);
	s->asked.changed = joinedOrNull(changed);
	s->asked.same = joinedOrNull(same);
	s->asked.absent = joinedOrNull(absent);
	confirm_run(&s->asked, keepConfirmed, s);
}

/* PutSecrets: Project, Secrets (name -> value); what changes shown and allowed on the screen, then the
 * new and changed ones kept (Made, Changed, Same, Absent: names) */
static void putSecrets(Conn *c, WMPropList *request)
{
	const char *project = pl_get_str(request, "Project");
	WMPropList *values = pl_get(request, "Secrets"), *names;
	char *joined = NULL;
	Secrets *s;
	int i;

	if (!projectName(project) || values == NULL || !WMIsPLDictionary(values) ||
	    WMGetPropListItemCount(values) == 0) {
		replyTaken(c, answer_error(_("A project's name and its secrets are needed")));
		return;
	}
	names = WMGetPLDictionaryKeys(values);
	for (i = 0; i < WMGetPropListItemCount(names); i++)
		if (!WMIsPLString(WMGetFromPLDictionary(values, WMGetFromPLArray(names, i))))
			break;
	if (i < WMGetPropListItemCount(names) || (joined = joinedNames(names)) == NULL) {
		WMReleasePropList(names);
		replyTaken(c, answer_error(_("A secret's name is letters, digits and _ (not a digit first), its value a text")));
		return;
	}
	wfree(joined);
	s = secretsAsked(c, project, names);
	WMReleasePropList(names);
	s->values = WMDeepCopyPropList(values);
	s->asked.keep = True;
	{
		WMPropList *attrs = pl_dict(KIND_ATTRIBUTE, KIND_SECRET, PROJECT_ATTRIBUTE, project, NULL);

		keyring_ask("Get", attrs, NULL, NULL, 0, keptFound, s);
		WMReleasePropList(attrs);
	}
}

static void secretsFound(WMPropList *answer, const char *why, void *data)
{
	Secrets *s = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL, *out, *given, *missing;
	int i, j;

	if (why) {
		replyTaken(s->conn, answer_error(why));
		freeSecrets(s);
		return;
	}
	given = WMCreatePLDictionary(NULL, NULL);
	missing = WMCreatePLArray(NULL);
	for (i = 0; i < WMGetPropListItemCount(s->names); i++) {
		WMPropList *name = WMGetFromPLArray(s->names, i);
		const char *wanted = WMGetFromPLString(name);
		Bool found = False;

		for (j = 0; items && WMIsPLArray(items) && j < WMGetPropListItemCount(items) && !found; j++) {
			WMPropList *item = WMGetFromPLArray(items, j), *secret = pl_get(item, "Secret");
			const char *has = pl_get_str(pl_get(item, "Attributes"), NAME_ATTRIBUTE);

			if (has && strcmp(has, wanted) == 0 && secret && WMIsPLData(secret)) {
				char *value = wstrndup((const char *)WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret));
				WMPropList *v = pl_str(value);

				wipe_string(value);
				WMPutInPLDictionary(given, name, v);
				WMReleasePropList(v);
				found = True;
			}
		}
		if (!found)
			WMAddToPLArray(missing, name);
	}
	out = WMCreatePLDictionary(NULL, NULL);
	pl_put(out, "Secrets", given);
	pl_put(out, "Missing", missing);
	audit_secrets(s->asked.show ? "shown" : "given", s->asked.project, s->asked.names, s->asked.command, s->conn->pid);
	reply(out, s->conn);
	wipeValues(pl_get(out, "Secrets"));
	WMReleasePropList(out);
	freeSecrets(s);
}

static void fetchSecrets(Secrets *s)
{
	WMPropList *attrs = pl_dict(KIND_ATTRIBUTE, KIND_SECRET, PROJECT_ATTRIBUTE, s->asked.project, NULL);

	keyring_ask("Get", attrs, NULL, NULL, 0, s->found ? s->found : secretsFound, s);
	WMReleasePropList(attrs);
}

static void runConfirmed(int hours, void *data)
{
	Secrets *s = data;

	if (hours < 0) {
		audit_secrets("refused", s->asked.project, s->asked.names, s->asked.command, s->conn->pid);
		replyTaken(s->conn, answer_error(_("The person did not allow it")));
		freeSecrets(s);
		return;
	}
	if (hours > 0 && !s->asked.show) {
		Allowed *a = wmalloc(sizeof(Allowed));

		a->key = wstrdup(s->key);
		a->until = (long)time(NULL) + hours * 3600L;
		WMAddToArray(allowedRuns, a);
	}
	fetchSecrets(s);
}

/* allowed a while ago for this very command, folder, project and names, and not over */
static Bool allowedStill(const char *key)
{
	long now = (long)time(NULL);
	Bool yes = False;
	int i;

	for (i = (int)WMGetArrayItemCount(allowedRuns) - 1; i >= 0; i--) {
		Allowed *a = WMGetFromArray(allowedRuns, i);

		if (a->until <= now) {
			WMDeleteFromArray(allowedRuns, i);
			wfree(a->key);
			wfree(a);
		} else if (strcmp(a->key, key) == 0) {
			yes = True;
		}
	}
	return yes;
}

/* RunSecrets: Project, Names; their values, once the person allows the command (Secrets, Missing) */
static void runSecrets(Conn *c, WMPropList *request)
{
	const char *project = pl_get_str(request, "Project");
	WMPropList *names = pl_get(request, "Names");
	char *joined;
	Secrets *s;

	if (!projectName(project) || (joined = joinedNames(names)) == NULL) {
		replyTaken(c, answer_error(_("A project's name and the names of its secrets are needed")));
		return;
	}
	wfree(joined);
	if (allowedRuns == NULL)
		allowedRuns = WMCreateArray(4);
	s = secretsAsked(c, project, names);
	if (allowedStill(s->key))
		fetchSecrets(s);
	else
		confirm_run(&s->asked, runConfirmed, s);
}

/* a header line to hold a secret: "Name: ... {} ...", {} once, its name a token (RFC 9110, 5.1) */
static Bool headerForm(const char *h)
{
	const char *colon = h ? strchr(h, ':') : NULL, *s;

	if (colon == NULL || colon == h || strlen(h) > 512 || strpbrk(h, "\r\n") || strstr(h, "{}") == NULL ||
	    strstr(h, "{}") < colon || strstr(strstr(h, "{}") + 2, "{}"))
		return False;
	for (s = h; s < colon; s++)
		if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') ||
		      (*s && strchr("!#$%&'*+-.^_`|~", *s))))
			return False;
	return True;
}

/* an address a proxy may send to: https:, or http: to this computer (RFC 8252's loopback) */
static Bool proxyTarget(const char *to)
{
	return to && strlen(to) <= 1024 && strpbrk(to, " \r\n\"") == NULL &&
	       (strncmp(to, "https://", 8) == 0 || strncmp(to, "http://127.0.0.1:", 17) == 0 || strncmp(to, "http://[::1]:", 13) == 0);
}

static void proxySecretFound(WMPropList *answer, const char *why, void *data)
{
	Secrets *s = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL;
	const char *wanted = WMGetFromPLString(WMGetFromPLArray(s->names, 0));
	char *value = NULL, *line, *url, *at, *failed = NULL;
	int j;

	if (why) {
		replyTaken(s->conn, answer_error(why));
		freeSecrets(s);
		return;
	}
	for (j = 0; items && WMIsPLArray(items) && j < WMGetPropListItemCount(items) && value == NULL; j++) {
		WMPropList *item = WMGetFromPLArray(items, j), *secret = pl_get(item, "Secret");
		const char *has = pl_get_str(pl_get(item, "Attributes"), NAME_ATTRIBUTE);

		if (has && strcmp(has, wanted) == 0 && secret && WMIsPLData(secret))
			value = wstrndup((const char *)WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret));
	}
	if (value == NULL || strpbrk(value, "\r\n") || strlen(value) == 0) {
		char *text = value ? wstrdup(_("The secret can not be put in a header (it has lines)"))
				   : wstrprintf(_("The project \"%s\" has no secret %s"), s->asked.project, wanted);

		if (value) {
			wipe_string(value);
		}
		replyTaken(s->conn, answer_error(text));
		wfree(text);
		freeSecrets(s);
		return;
	}
	at = strstr(s->header, "{}");
	line = wstrprintf("%.*s%s%s", (int)(at - s->header), s->header, value, at + 2);
	wipe_string(value);
	url = proxy_open(s->conn, s->asked.proxyTo, line, &failed);
	wipe_string(line);
	if (url == NULL) {
		replyTaken(s->conn, answer_error(failed));
		wfree(failed);
	} else {
		audit_secrets("used through a proxy", s->asked.project, s->asked.names, s->asked.command, s->conn->pid);
		replyTaken(s->conn, pl_dict("URL", url, NULL));
		wfree(url);
	}
	freeSecrets(s);
}

/* Proxy: Project, Name, To, Header; once the person allows the command, an address of this computer
 * (URL) whose requests are sent to To with Header, the secret in place of its {}: the command never
 * gets it. The address lasts as long as the connection that asked for it. */
static void proxySecret(Conn *c, WMPropList *request)
{
	const char *project = pl_get_str(request, "Project"), *name = pl_get_str(request, "Name"),
		   *to = pl_get_str(request, "To"), *header = pl_get_str(request, "Header");
	WMPropList *names;
	Secrets *s;
	char *key;

	if (!projectName(project) || !variableName(name) || !proxyTarget(to) || !headerForm(header)) {
		replyTaken(c, answer_error(_("A project, a secret's name, an address (https:) and a header with {} are needed")));
		return;
	}
	if (allowedRuns == NULL)
		allowedRuns = WMCreateArray(4);
	{
		WMPropList *n = pl_str(name);

		names = WMCreatePLArray(n, NULL);
		WMReleasePropList(n);
	}
	s = secretsAsked(c, project, names);
	WMReleasePropList(names);
	s->asked.proxyTo = wstrdup(to);
	s->header = wstrdup(header);
	s->found = proxySecretFound;
	key = wstrprintf("%s\n%s\n%s", s->key, to, header);
	wfree(s->key);
	s->key = key;
	if (allowedStill(s->key))
		fetchSecrets(s);
	else
		confirm_run(&s->asked, runConfirmed, s);
}

/* ShowSecret: Project, Name; its value for the window of wmkeys to show, once the person allows it on
 * the screen, each time (Secrets, Missing) */
static void showSecret(Conn *c, WMPropList *request)
{
	const char *project = pl_get_str(request, "Project"), *name = pl_get_str(request, "Name");
	WMPropList *names, *n;
	Secrets *s;

	if (!projectName(project) || !variableName(name)) {
		replyTaken(c, answer_error(_("A project's name and the names of its secrets are needed")));
		return;
	}
	n = pl_str(name);
	names = WMCreatePLArray(n, NULL);
	WMReleasePropList(n);
	s = secretsAsked(c, project, names);
	WMReleasePropList(names);
	s->asked.show = True;
	confirm_run(&s->asked, runConfirmed, s);
}

static void namesFound(WMPropList *answer, const char *why, void *data)
{
	Conn *c = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL, *names = WMCreatePLArray(NULL), *out;
	int i;

	if (why) {
		WMReleasePropList(names);
		replyTaken(c, answer_error(why));
		return;
	}
	for (i = 0; items && WMIsPLArray(items) && i < WMGetPropListItemCount(items); i++) {
		const char *name = pl_get_str(pl_get(WMGetFromPLArray(items, i), "Attributes"), NAME_ATTRIBUTE);

		if (name && variableName(name)) {
			WMPropList *n = pl_str(name);

			WMAddToPLArray(names, n);
			WMReleasePropList(n);
		}
	}
	out = WMCreatePLDictionary(NULL, NULL);
	pl_put(out, "Names", names);
	replyTaken(c, out);
}

/* SecretNames: Project; the names it has in the keyring (Names), never their values */
static void secretNames(Conn *c, WMPropList *request)
{
	const char *project = pl_get_str(request, "Project");
	WMPropList *attrs;

	if (!projectName(project)) {
		replyTaken(c, answer_error(_("A project's name is needed")));
		return;
	}
	attrs = pl_dict(KIND_ATTRIBUTE, KIND_SECRET, PROJECT_ATTRIBUTE, project, NULL);
	keyring_ask("Search", attrs, NULL, NULL, 0, namesFound, c);
	WMReleasePropList(attrs);
}

/* --- backups --------------------------------------------------------------------------- */

/* A backup holds every item of the keyring and the files of the person's keys the program gives
 * (SSH, GnuPG, wmkeys' own). It is sealed here, by a passphrase the person types on the broker's
 * own window: the program that asks gets the sealed bytes only. Restored the same way: the
 * passphrase typed here; the items go to the keyring, the files back to the program, to be
 * written where they were. */

typedef struct {
	Conn *conn;
	WMPropList *files;	/* Backup: those given; Restore: those it holds */
	WMPropList *items;	/* the keyring's (Backup), the backup's (Restore) */
	WMPropList *all;	/* Restore: what the backup holds */
	WMPropList *parts, *projects;	/* Backup: the parts and the projects asked for (NULL: all) */
	unsigned char *sealed;	/* Restore: the backup */
	size_t sealedLen;
	BackupAsked asked;
} Backing;

static void wipeData(WMPropList *d)
{
	if (d && WMIsPLData(d))
		wipe((void *)WMGetPLDataBytes(d), (size_t)WMGetPLDataLength(d));
}

static void wipeAll(WMPropList *list, const char *key)
{
	int i;

	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list); i++)
		wipeData(pl_get(WMGetFromPLArray(list, i), key));
}

static void freeBacking(Backing *b)
{
	if (b->parts)
		WMReleasePropList(b->parts);
	if (b->projects)
		WMReleasePropList(b->projects);
	if (b->items) {
		wipeAll(b->items, "Secret");
		WMReleasePropList(b->items);
	}
	if (b->files) {
		wipeAll(b->files, "Data");
		WMReleasePropList(b->files);
	}
	if (b->all)
		WMReleasePropList(b->all);
	if (b->sealed) {
		wipe(b->sealed, b->sealedLen);
		wfree(b->sealed);
	}
	wfree(b->asked.program);
	wfree(b->asked.command);
	wfree(b->asked.folder);
	wfree(b->asked.what);
	wfree(b);
}

static Backing *backingOf(Conn *c)
{
	Backing *b = wmalloc(sizeof(Backing));

	b->conn = c;
	b->asked.program = requesterOf(c->pid);
	b->asked.command = commandOf(c->pid);
	b->asked.folder = procLink(c->pid, "cwd");
	return b;
}

/* files as a backup holds them: Path (under the person's home, no ..), Mode, Data */
static Bool filesValid(WMPropList *files)
{
	int i;

	if (files == NULL)
		return True;
	if (!WMIsPLArray(files))
		return False;
	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		WMPropList *f = WMGetFromPLArray(files, i);
		const char *path = pl_get_str(f, "Path");

		if (path == NULL || *path == 0 || *path == '/' || strstr(path, "..") || pl_get(f, "Data") == NULL ||
		    !WMIsPLData(pl_get(f, "Data")))
			return False;
	}
	return True;
}

static Bool backupPassed(const char *passphrase, void *data)
{
	Backing *b = data;
	WMPropList *all, *out;
	char when[32], *text, *why = NULL;
	WMData *sealed;

	if (passphrase == NULL) {
		audit_secrets("backup refused", NULL, b->asked.what, b->asked.command, b->conn->pid);
		replyTaken(b->conn, answer_error(_("The person did not allow it")));
		freeBacking(b);
		return True;
	}
	snprintf(when, sizeof(when), "%ld", (long)time(NULL));
	all = pl_dict("Version", "1", "Created", when, NULL);
	pl_put(all, "Items", WMRetainPropList(b->items));
	pl_put(all, "Files", b->files ? WMRetainPropList(b->files) : WMCreatePLArray(NULL));
	text = WMGetPropListDescription(all, False);
	WMReleasePropList(all);
	sealed = backup_seal(text, strlen(text), passphrase, &why);
	wipe(text, strlen(text));
	wfree(text);
	if (sealed == NULL) {
		replyTaken(b->conn, answer_error(why));
		wfree(why);
	} else {
		out = WMCreatePLDictionary(NULL, NULL);
		pl_put(out, "Backup", WMCreatePLData(sealed));
		WMReleaseData(sealed);
		audit_secrets("backup made", NULL, b->asked.what, b->asked.command, b->conn->pid);
		replyTaken(b->conn, out);
	}
	freeBacking(b);
	return True;
}

/* the part of the keyring an item is in: "passwords" (not sealed), "projects" (a project's secret) or
 * "accounts" (the sealed ones of accounts and agents) */
static const char *partOf(WMPropList *item)
{
	WMPropList *attrs = pl_get(item, "Attributes");
	const char *kind = pl_get_str(attrs, KIND_ATTRIBUTE);

	if (pl_get_str(attrs, WMSecretSealedAttribute) == NULL)
		return "passwords";
	return kind && strcmp(kind, KIND_SECRET) == 0 ? "projects" : "accounts";
}

/* a string is one of an array's (an array not given: any is) */
static Bool listed(WMPropList *list, const char *s)
{
	int i;

	if (list == NULL || !WMIsPLArray(list))
		return True;
	for (i = 0; i < WMGetPropListItemCount(list); i++) {
		WMPropList *e = WMGetFromPLArray(list, i);

		if (WMIsPLString(e) && strcmp(WMGetFromPLString(e), s) == 0)
			return True;
	}
	return False;
}

/* the keyring's why, said for the person: a keyring older than the broker, which knows no Export nor Import,
 * is one started before wmkeys was installed again */
static const char *keyringWhy(const char *why)
{
	if (why && strcmp(why, "Unknown operation") == 0)
		return _("The keyring running (wmsecrets) started before this version was installed: sign out and in again, "
			 "or start it again (pkill -x wmsecrets; setsid -f wmsecrets; its password is then asked once)");
	return why;
}

static void exported(WMPropList *answer, const char *why, void *data)
{
	Backing *b = data;
	WMPropList *items = answer ? pl_get(answer, "Items") : NULL;
	int i, passwords = 0, accounts = 0, projects = 0, files = b->files ? WMGetPropListItemCount(b->files) : 0;

	if (why || items == NULL || !WMIsPLArray(items)) {
		replyTaken(b->conn, answer_error(why ? keyringWhy(why) : _("The keyring gave nothing")));
		freeBacking(b);
		return;
	}
	/* the parts asked for only; of the projects, those named (all when none is) */
	b->items = WMCreatePLArray(NULL);
	for (i = 0; i < WMGetPropListItemCount(items); i++) {
		WMPropList *item = WMGetFromPLArray(items, i);
		const char *part = partOf(item);

		if (!listed(b->parts, part))
			continue;
		if (strcmp(part, "projects") == 0) {
			const char *project = pl_get_str(pl_get(item, "Attributes"), PROJECT_ATTRIBUTE);
			char *base = project ? wstrndup(project, strcspn(project, "/")) : wstrdup("");
			Bool wanted = listed(b->projects, base) || (project && listed(b->projects, project));

			wfree(base);
			if (!wanted)
				continue;
			projects++;
		} else if (strcmp(part, "passwords") == 0) {
			passwords++;
		} else {
			accounts++;
		}
		WMAddToPLArray(b->items, item);
	}
	if (WMGetPropListItemCount(b->items) == 0 && files == 0) {
		replyTaken(b->conn, answer_error(_("Nothing to back up in the parts chosen")));
		freeBacking(b);
		return;
	}
	{
		char *lines = wstrdup(""), *t;
		const int counts[4] = { passwords, accounts, projects, files };
		const char *said[4] = { N_("%d passwords"), N_("%d items of accounts and agents"), N_("%d secrets of projects"),
					N_("%d files of your keys (SSH, GnuPG, wmkeys)") };

		for (i = 0; i < 4; i++) {
			char *one;

			if (counts[i] == 0)
				continue;
			one = wstrprintf(_(said[i]), counts[i]);
			t = wstrprintf("%s\xe2\x80\xa2 %s\n", lines, one);
			wfree(one);
			wfree(lines);
			lines = t;
		}
		b->asked.what = lines;
	}
	confirm_passphrase(&b->asked, backupPassed, b);
}

/* Backup: Files; Parts (passwords, accounts, projects; all when not given), Projects (their names; all when
 * not given): those of the keyring and the files, sealed by a passphrase typed on the screen */
static void makeBackup(Conn *c, WMPropList *request)
{
	WMPropList *files = pl_get(request, "Files"), *parts = pl_get(request, "Parts"), *projects = pl_get(request, "Projects");
	Backing *b;

	if (!filesValid(files) || (parts && !WMIsPLArray(parts)) || (projects && !WMIsPLArray(projects))) {
		replyTaken(c, answer_error(_("A backup's files are each a path under your home and its bytes")));
		return;
	}
	b = backingOf(c);
	b->files = files ? WMDeepCopyPropList(files) : NULL;
	b->parts = parts ? WMRetainPropList(parts) : NULL;
	b->projects = projects ? WMRetainPropList(projects) : NULL;
	wipeAll(files, "Data");
	keyring_send(pl_dict("Op", "Export", NULL), exported, b);
}

static void imported(WMPropList *answer, const char *why, void *data)
{
	Backing *b = data;
	WMPropList *out;

	if (why) {
		replyTaken(b->conn, answer_error(keyringWhy(why)));
	} else {
		out = pl_dict("Made", pl_get_str(answer, "Made"), "Replaced", pl_get_str(answer, "Replaced"), NULL);
		pl_put(out, "Files", b->files ? WMRetainPropList(b->files) : WMCreatePLArray(NULL));
		audit_secrets("backup restored", NULL, NULL, b->asked.command, b->conn->pid);
		reply(out, b->conn);
		WMReleasePropList(out);
	}
	freeBacking(b);
}

static Bool restorePassed(const char *passphrase, void *data)
{
	Backing *b = data;
	char *plain, *why = NULL;
	WMPropList *request;

	if (passphrase == NULL) {
		audit_secrets("restore refused", NULL, NULL, b->asked.command, b->conn->pid);
		replyTaken(b->conn, answer_error(_("The person did not allow it")));
		freeBacking(b);
		return True;
	}
	plain = backup_open(b->sealed, b->sealedLen, passphrase, &why);
	if (plain == NULL && why == NULL)
		return False;	/* not the passphrase: asked again */
	if (plain)
		b->all = WMCreatePropListFromDescription(plain);
	if (plain) {
		wipe(plain, strlen(plain));
		wfree(plain);
	}
	if (b->all == NULL || !WMIsPLDictionary(b->all) || !WMIsPLArray(pl_get(b->all, "Items")) ||
	    !filesValid(pl_get(b->all, "Files"))) {
		replyTaken(b->conn, answer_error(why ? why : _("This backup is damaged")));
		wfree(why);
		freeBacking(b);
		return True;
	}
	b->items = WMRetainPropList(pl_get(b->all, "Items"));
	b->files = pl_get(b->all, "Files") ? WMRetainPropList(pl_get(b->all, "Files")) : NULL;
	request = pl_dict("Op", "Import", NULL);
	pl_put(request, "Items", WMRetainPropList(b->items));
	keyring_send(request, imported, b);
	return True;
}

/* Restore: Backup; opened by the passphrase typed on the screen, its items kept, its Files given */
static void restoreBackup(Conn *c, WMPropList *request)
{
	WMPropList *data = pl_get(request, "Backup");
	Backing *b;

	if (data == NULL || !WMIsPLData(data) || !backup_is(WMGetPLDataBytes(data), (size_t)WMGetPLDataLength(data))) {
		replyTaken(c, answer_error(_("This is not a backup of wmkeys")));
		return;
	}
	b = backingOf(c);
	b->sealedLen = (size_t)WMGetPLDataLength(data);
	b->sealed = wmalloc(b->sealedLen);
	memcpy(b->sealed, WMGetPLDataBytes(data), b->sealedLen);
	b->asked.restore = True;
	confirm_passphrase(&b->asked, restorePassed, b);
}

/* --- another keyring's file brought in --------------------------------------------------------- */

/* The file of a keyring another secrets daemon kept (keyringfile.c), opened by its password typed on the
 * broker's window; what it holds compared with what this keyring has (an item the same attributes:
 * the same, or changed), said on the screen, then the new and the changed ones kept. The file itself is
 * never written. */

typedef struct {
	Conn *conn;
	unsigned char *data;
	size_t len;
	WMPropList *items;	/* those of the file */
	WMPropList *write;	/* the new and the changed ones */
	WMPropList *made, *changed, *same;	/* their labels */
	BackupAsked asked;
	RunAsked run;
} Bringing;

static void wipeItems(WMPropList *items)
{
	int i;

	for (i = 0; items && i < WMGetPropListItemCount(items); i++)
		wipeData(pl_get(WMGetFromPLArray(items, i), "Secret"));
}

static void freeBringing(Bringing *b)
{
	if (b->data) {
		wipe(b->data, b->len);
		wfree(b->data);
	}
	if (b->items) {
		wipeItems(b->items);
		WMReleasePropList(b->items);
	}
	if (b->write)
		WMReleasePropList(b->write);
	if (b->made)
		WMReleasePropList(b->made);
	if (b->changed)
		WMReleasePropList(b->changed);
	if (b->same)
		WMReleasePropList(b->same);
	wfree(b->asked.program);
	wfree(b->asked.command);
	wfree(b->asked.folder);
	wfree(b->asked.what);
	wfree(b->run.project);
	wfree(b->run.names);
	wfree(b->run.made);
	wfree(b->run.changed);
	wfree(b->run.same);
	wfree(b);
}

/* labels, ", " joined (new); NULL when there is none */
static char *joinedLabels(WMPropList *labels)
{
	char *out = NULL, *t;
	int i;

	for (i = 0; i < WMGetPropListItemCount(labels); i++) {
		const char *l = WMGetFromPLString(WMGetFromPLArray(labels, i));

		t = out ? wstrprintf("%s, %s", out, *l ? l : _("(no name)")) : wstrdup(*l ? l : _("(no name)"));
		wfree(out);
		out = t;
	}
	return out;
}

static void addLabel(WMPropList *to, WMPropList *item)
{
	const char *label = pl_get_str(item, "Label");
	WMPropList *l = pl_str(label ? label : "");

	WMAddToPLArray(to, l);
	WMReleasePropList(l);
}

static void broughtKept(WMPropList *answer, const char *why, void *data)
{
	Bringing *b = data;
	WMPropList *out;

	(void)answer;
	if (why) {
		replyTaken(b->conn, answer_error(keyringWhy(why)));
	} else {
		out = WMCreatePLDictionary(NULL, NULL);
		pl_put(out, "Made", WMRetainPropList(b->made));
		pl_put(out, "Changed", WMRetainPropList(b->changed));
		pl_put(out, "Same", WMRetainPropList(b->same));
		audit_secrets("keyring brought", b->run.project, NULL, b->asked.command, b->conn->pid);
		replyTaken(b->conn, out);
	}
	freeBringing(b);
}

static void broughtConfirmed(int hours, void *data)
{
	Bringing *b = data;
	WMPropList *request;

	if (hours < 0) {
		replyTaken(b->conn, answer_error(_("The person did not allow it")));
		freeBringing(b);
		return;
	}
	if (WMGetPropListItemCount(b->write) == 0) {
		broughtKept(NULL, NULL, b);
		return;
	}
	request = pl_dict("Op", "Import", NULL);
	pl_put(request, "Items", WMRetainPropList(b->write));
	keyring_send(request, broughtKept, b);
}

/* what the file holds against what this keyring has: an item of the same attributes the same (its secret
 * too) or changed; else new */
static void broughtCompared(WMPropList *answer, const char *why, void *data)
{
	Bringing *b = data;
	WMPropList *have = answer ? pl_get(answer, "Items") : NULL;
	int i, j;

	if (why || have == NULL || !WMIsPLArray(have)) {
		replyTaken(b->conn, answer_error(why ? keyringWhy(why) : _("The keyring gave nothing")));
		freeBringing(b);
		return;
	}
	b->write = WMCreatePLArray(NULL);
	b->made = WMCreatePLArray(NULL);
	b->changed = WMCreatePLArray(NULL);
	b->same = WMCreatePLArray(NULL);
	for (i = 0; i < WMGetPropListItemCount(b->items); i++) {
		WMPropList *item = WMGetFromPLArray(b->items, i), *secret = pl_get(item, "Secret"), *found = NULL;

		for (j = 0; j < WMGetPropListItemCount(have) && found == NULL; j++)
			if (WMIsPropListEqualTo(pl_get(WMGetFromPLArray(have, j), "Attributes"), pl_get(item, "Attributes")))
				found = WMGetFromPLArray(have, j);
		if (found == NULL) {
			addLabel(b->made, item);
			WMAddToPLArray(b->write, item);
		} else {
			WMPropList *now = pl_get(found, "Secret");

			if (now && WMIsPLData(now) && WMGetPLDataLength(now) == WMGetPLDataLength(secret) &&
			    same_bytes(WMGetPLDataBytes(now), WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(now))) {
				addLabel(b->same, item);
			} else {
				addLabel(b->changed, item);
				WMAddToPLArray(b->write, item);
			}
		}
	}
	wipeItems(have);
	b->run.program = b->asked.program;
	b->run.command = b->asked.command;
	b->run.folder = b->asked.folder ? b->asked.folder : (char *)_("a folder not known");
	b->run.keep = True;
	b->run.from = b->asked.what;
	b->run.made = joinedLabels(b->made);
	b->run.changed = joinedLabels(b->changed);
	b->run.same = joinedLabels(b->same);
	{
		WMPropList *all = WMCreatePLArray(NULL);

		for (i = 0; i < WMGetPropListItemCount(b->items); i++)
			addLabel(all, WMGetFromPLArray(b->items, i));
		b->run.names = joinedLabels(all);
		if (b->run.names == NULL)
			b->run.names = wstrdup(_("(none)"));
		WMReleasePropList(all);
	}
	confirm_run(&b->run, broughtConfirmed, b);
}

static Bool keyringPassed(const char *password, void *data)
{
	Bringing *b = data;
	char *name = NULL, *why = NULL;

	if (password == NULL) {
		replyTaken(b->conn, answer_error(_("The person did not allow it")));
		freeBringing(b);
		return True;
	}
	b->items = keyringfile_open(b->data, b->len, password, &name, &why);
	if (b->items == NULL && why == NULL) {
		wfree(name);
		return False;	/* not its password: asked again */
	}
	if (b->items == NULL) {
		replyTaken(b->conn, answer_error(why));
		wfree(why);
		wfree(name);
		freeBringing(b);
		return True;
	}
	b->run.project = name ? name : wstrdup(b->asked.what);
	keyring_send(pl_dict("Op", "Export", NULL), broughtCompared, b);
	return True;
}

/* ImportKeyring: Data (a keyring file's bytes), File (its name, said); opened by its password typed on
 * the screen, what changes said there, then kept (Made, Changed, Same: labels) */
static void importKeyring(Conn *c, WMPropList *request)
{
	WMPropList *data = pl_get(request, "Data");
	const char *file = pl_get_str(request, "File");
	Bringing *b;

	if (data == NULL || !WMIsPLData(data) || !keyringfile_is(WMGetPLDataBytes(data), (size_t)WMGetPLDataLength(data))) {
		replyTaken(c, answer_error(_("This is not a keyring file this broker reads (version 0, AES)")));
		return;
	}
	b = wmalloc(sizeof(Bringing));
	b->conn = c;
	b->len = (size_t)WMGetPLDataLength(data);
	b->data = wmalloc(b->len);
	memcpy(b->data, WMGetPLDataBytes(data), b->len);
	b->asked.program = requesterOf(c->pid);
	b->asked.command = commandOf(c->pid);
	b->asked.folder = procLink(c->pid, "cwd");
	b->asked.restore = True;
	b->asked.foreign = True;
	b->asked.what = wstrdup(file && *file ? file : _("a keyring file"));
	confirm_passphrase(&b->asked, keyringPassed, b);
}

/* --- connections ----------------------------------------------------------------------- */

static void handle(Conn *c, WMPropList *request)
{
	const char *op = pl_get_str(request, "Op");

	c->busy++;
	if (op == NULL)
		replyTaken(c, answer_error(_("No operation")));
	else if (strcmp(op, "Token") == 0)
		token(c, request);
	else if (strcmp(op, "RequestGrant") == 0)
		requestGrant(c, request);
	else if (strcmp(op, "ImportClient") == 0)
		oauth_import_client(request, reply, c);
	else if (strcmp(op, "Authorize") == 0)
		oauth_authorize(request, reply, c);
	else if (strcmp(op, "Test") == 0)
		oauth_test(request, reply, c);
	else if (strcmp(op, "Revoke") == 0)
		oauth_revoke(request, reply, c);
	else if (strcmp(op, "Providers") == 0)
		providers(c);
	else if (strcmp(op, "SaveProvider") == 0)
		saveProvider(c, request);
	else if (strcmp(op, "Discover") == 0)
		oauth_discover(request, reply, c);
	else if (strcmp(op, "PutSecrets") == 0)
		putSecrets(c, request);
	else if (strcmp(op, "RunSecrets") == 0)
		runSecrets(c, request);
	else if (strcmp(op, "SecretNames") == 0)
		secretNames(c, request);
	else if (strcmp(op, "ShowSecret") == 0)
		showSecret(c, request);
	else if (strcmp(op, "Proxy") == 0)
		proxySecret(c, request);
	else if (strcmp(op, "Backup") == 0)
		makeBackup(c, request);
	else if (strcmp(op, "Restore") == 0)
		restoreBackup(c, request);
	else if (strcmp(op, "ImportKeyring") == 0)
		importKeyring(c, request);
	else
		replyTaken(c, answer_error(_("Unknown operation")));
}

static void connReadable(int fd, int mask, void *data)
{
	Conn *c = data;
	Bool closed = False;
	WMPropList *m;

	(void)fd;
	(void)mask;
	while ((m = proto_read(&c->in, &closed)) != NULL) {
		handle(c, m);
		WMReleasePropList(m);
		if (c->closed)
			return;
	}
	if (closed) {
		/* gone: what it waits for is answered to no one */
		WMDeleteInputHandler(c->input);
		c->input = NULL;
		c->closed = True;
		if (c->busy == 0)
			freeConn(c);
	}
}

static void accepted(int fd, int mask, void *data)
{
	int s = accept(fd, NULL, NULL);
	Conn *c;

	(void)mask;
	(void)data;
	if (s < 0)
		return;
	fcntl(s, F_SETFD, FD_CLOEXEC);
	c = wmalloc(sizeof(Conn));
	c->fd = s;
	proto_reader_init(&c->in, s);
#ifdef SO_PEERCRED
	{
		struct ucred cred;
		socklen_t len = sizeof(cred);

		if (getsockopt(s, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0) {
			if (cred.uid != getuid()) {	/* the person's alone (its folder is too) */
				close(s);
				wfree(c);
				return;
			}
			c->pid = cred.pid;
		}
	}
#endif
	WMAddToArray(conns, c);
	c->input = WMAddInputHandler(s, WIReadMask, connReadable, c);
}

int main(int argc, char **argv)
{
	struct rlimit none = { 0, 0 };

	WMInitializeApplication("wmkeys-broker", &argc, argv);
	WMAddCatalogs(WMKeysCatalogs);
	setrlimit(RLIMIT_CORE, &none);
#ifdef __linux__
	/* the tokens in memory are no other program's to read (ptrace, /proc/PID/mem) */
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	signal(SIGPIPE, SIG_IGN);
	if (getenv("WMKEYS_FROM_KEYRING") == NULL || !keyring_open(KEYRING_FD) || fcntl(LISTEN_FD, F_GETFD) < 0) {
		fprintf(stderr, "wmkeys-broker: started by wmsecrets only (it gives the keyring and the socket)\n");
		return 2;
	}
	unsetenv("WMKEYS_FROM_KEYRING");
	fcntl(LISTEN_FD, F_SETFD, FD_CLOEXEC);
	if (!backup_init()) {
		fprintf(stderr, "wmkeys-broker: libsodium could not start\n");
		return 1;
	}
	if (!https_init()) {
		fprintf(stderr, "wmkeys-broker: TLS could not start\n");
		return 1;
	}
	conns = WMCreateArray(8);
	WMAddInputHandler(LISTEN_FD, WIReadMask, accepted, NULL);
	watchProgram();
	for (;;) {
		if (screen)
			WMProcessEvents(screen, -1);
		else
			WHandleEvents(-1);
	}
	return 0;
}
