/*
 * oauth.c -- the accounts authorized by OAuth 2.0, kept sealed
 *
 * A provider is a description installed with wmkeys (share/wmkeys/
 * providers/NAME.oauth, or the person's own in $XDG_DATA_HOME/wmkeys/
 * providers): its addresses, the scopes that tell who signed in
 * (OpenID Connect), its profiles (a name, the scopes it asks), what its
 * console's JSON keeps the client under. Nothing of a provider is in
 * the code.
 *
 * The client (the JSON of the provider's console) is a sealed item of
 * the account; each profile authorized is another, its refresh token.
 * Authorizing is RFC 8252's: the browser opened at the provider's page
 * (on the screen; without one, the program $BROWSER names, as on a
 * computer reached by ssh),
 * the answer awaited on this computer's loopback (a port of the moment),
 * PKCE (RFC 7636, S256) and a state of the moment; the code exchanged
 * for the tokens, the account that signed in read from the ID token,
 * and nothing kept when it is not the account asked for.
 *
 * Access tokens (an hour or so) live in the broker's memory only, given
 * to the agents a grant lets ask (broker.c); refreshed when they end.
 * The refresh token and the client's secret never leave the broker.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#define __BSD_VISIBLE 1	/* INADDR_LOOPBACK: the BSDs hide it from POSIX programs */
#include "broker.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef WMKEYS_DATADIR
#define WMKEYS_DATADIR "/usr/local/share/wmkeys"	/* the Makefile says where */
#endif

#define AUTHORIZE_WAIT_MS (10 * 60 * 1000)	/* the person signs in meanwhile */
#define EXPIRY_MARGIN 60	/* seconds: a token this close to its end is refreshed first */
#define MAX_REQUEST 16384	/* what the browser sends back to the loopback */

/* --- the providers ----------------------------------------------------------------------- */

static WMPropList *providers;

static void loadFolder(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		char *path, *name;
		WMPropList *p;

		if (n <= 6 || strcmp(e->d_name + n - 6, ".oauth") != 0)
			continue;
		name = wstrndup(e->d_name, n - 6);
		if (pl_get(providers, name) == NULL) {	/* the person's own first */
			path = wstrprintf("%s/%s", dir, e->d_name);
			p = WMReadPropListFromFile(path);
			if (p && WMIsPLDictionary(p))
				pl_put(providers, name, p);
			else if (p)
				WMReleasePropList(p);
			wfree(path);
		}
		wfree(name);
	}
	closedir(d);
}

/* the folder of the person's own providers (new) */
char *oauth_own_folder(void)
{
	const char *home = getenv("XDG_DATA_HOME");

	return home && *home ? wstrprintf("%s/wmkeys/providers", home) :
	       wstrprintf("%s/.local/share/wmkeys/providers", getenv("HOME") ? getenv("HOME") : "");
}

void oauth_reload_providers(void)
{
	if (providers)
		WMReleasePropList(providers);
	providers = NULL;
}

WMPropList *oauth_providers(void)
{
	const char *dirs = getenv("XDG_DATA_DIRS");
	char *dir;

	if (providers)
		return providers;
	providers = WMCreatePLDictionary(NULL, NULL);
	dir = oauth_own_folder();
	loadFolder(dir);
	wfree(dir);
	loadFolder(WMKEYS_DATADIR "/providers");
	if (dirs && *dirs) {
		char *copy = wstrdup(dirs), *save = NULL, *one;

		for (one = strtok_r(copy, ":", &save); one; one = strtok_r(NULL, ":", &save)) {
			dir = wstrprintf("%s/wmkeys/providers", one);
			loadFolder(dir);
			wfree(dir);
		}
		wfree(copy);
	}
	return providers;
}

WMPropList *oauth_provider(const char *name)
{
	return name ? pl_get(oauth_providers(), name) : NULL;
}

WMPropList *oauth_profile_scopes(const char *provider, const char *profile)
{
	WMPropList *p = pl_get(pl_get(oauth_provider(provider), "Profiles"), profile), *s = pl_get(p, "Scopes");

	return s && WMIsPLArray(s) ? s : NULL;
}

/* the scopes of a profile and those that say who signed in, space separated (new) */
static char *scopeText(const char *provider, const char *profile)
{
	WMPropList *lists[2] = { pl_get(oauth_provider(provider), "IdentityScopes"), oauth_profile_scopes(provider, profile) };
	WMData *out = WMCreateDataWithCapacity(128);
	char zero = 0, *s;
	int k, i;

	for (k = 0; k < 2; k++)
		for (i = 0; lists[k] && WMIsPLArray(lists[k]) && i < WMGetPropListItemCount(lists[k]); i++) {
			WMPropList *v = WMGetFromPLArray(lists[k], i);

			if (!WMIsPLString(v))
				continue;
			if (WMGetDataLength(out))
				WMAppendDataBytes(out, " ", 1);
			WMAppendDataBytes(out, WMGetFromPLString(v), (unsigned)strlen(WMGetFromPLString(v)));
		}
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

WMPropList *answer_error(const char *why)
{
	return pl_dict("Error", why ? why : _("It failed"), NULL);
}

/* --- the state of one request ---------------------------------------------------------------- */

typedef struct Flow Flow;
typedef void FlowStep(Flow *f, WMPropList *answer, const char *why);

struct Flow {
	Reply *reply;
	void *data;
	char *account, *profile, *provider;
	char *clientId, *clientSecret, *refresh;
	Bool testing;
	FlowStep *next;
	/* authorizing */
	int listener;
	WMHandlerID listenInput, deadline;
	char *verifier, *state, *redirect;
	/* an access token */
	TokenDone *tokenDone;
	void *tokenData;
};

static void freeFlow(Flow *f)
{
	wfree(f->account);
	wfree(f->profile);
	wfree(f->provider);
	wfree(f->clientId);
	wipe_string(f->clientSecret);
	wipe_string(f->refresh);
	if (f->listenInput)
		WMDeleteInputHandler(f->listenInput);
	if (f->deadline)
		WMDeleteTimerHandler(f->deadline);
	if (f->listener >= 0)
		close(f->listener);
	wipe_string(f->verifier);
	wfree(f->state);
	wfree(f->redirect);
	wfree(f);
}

static Flow *newFlow(WMPropList *request, Reply *reply, void *data)
{
	Flow *f = wmalloc(sizeof(Flow));

	f->reply = reply;
	f->data = data;
	f->listener = -1;
	f->account = wstrdup(pl_get_str(request, "Account") ? pl_get_str(request, "Account") : "");
	f->profile = wstrdup(pl_get_str(request, "Profile") ? pl_get_str(request, "Profile") : "");
	return f;
}

/* the request answered, the flow forgotten (answer taken) */
static void finish(Flow *f, WMPropList *answer)
{
	f->reply(answer, f->data);
	WMReleasePropList(answer);
	freeFlow(f);
}

static void fail(Flow *f, const char *why)
{
	finish(f, answer_error(why));
}

static void keyringAnswered(WMPropList *answer, const char *why, void *data)
{
	Flow *f = data;

	f->next(f, answer, why);
}

static WMPropList *attrs(const char *kind, const char *account, const char *profile)
{
	WMPropList *d = pl_dict(KIND_ATTRIBUTE, kind, ACCOUNT_ATTRIBUTE, account, NULL);

	if (profile)
		pl_put_str(d, PROFILE_ATTRIBUTE, profile);
	return d;
}

/* the first item of a Get answer: its attributes and its secret's text (new, wiped by the caller) */
static WMPropList *firstItem(WMPropList *answer)
{
	WMPropList *items = pl_get(answer, "Items");

	return items && WMIsPLArray(items) && WMGetPropListItemCount(items) > 0 ? WMGetFromPLArray(items, 0) : NULL;
}

static char *secretText(WMPropList *item)
{
	WMPropList *s = pl_get(item, "Secret");
	char *t;

	if (s == NULL || !WMIsPLData(s))
		return NULL;
	t = wmalloc((size_t)WMGetPLDataLength(s) + 1);
	memcpy(t, WMGetPLDataBytes(s), (size_t)WMGetPLDataLength(s));
	t[WMGetPLDataLength(s)] = 0;
	return t;
}

/* the client of the account read: its id and secret, the provider and whether it is in test mode */
static Bool readClient(Flow *f, WMPropList *item)
{
	char *json = secretText(item);
	WMPropList *all, *inner, *a = pl_get(item, "Attributes");
	const char *key;

	if (json == NULL)
		return False;
	all = json_parse(json, strlen(json));
	wipe_string(json);
	wfree(f->provider);
	f->provider = wstrdup(pl_get_str(a, PROVIDER_ATTRIBUTE) ? pl_get_str(a, PROVIDER_ATTRIBUTE) : "");
	f->testing = pl_get_str(a, TESTING_ATTRIBUTE) && strcmp(pl_get_str(a, TESTING_ATTRIBUTE), "yes") == 0;
	key = pl_get_str(oauth_provider(f->provider), "ClientKey");
	inner = key ? pl_get(all, key) : all;
	/* a public client (RFC 8252 8.5) has no secret: PKCE alone proves it */
	if (inner && pl_get_str(inner, "client_id")) {
		f->clientId = wstrdup(pl_get_str(inner, "client_id"));
		f->clientSecret = pl_get_str(inner, "client_secret") ? wstrdup(pl_get_str(inner, "client_secret")) : NULL;
	}
	if (all)
		WMReleasePropList(all);
	return f->clientId != NULL && oauth_provider(f->provider) != NULL;
}

/* --- access tokens in memory --------------------------------------------------------------- */

typedef struct {
	char *account, *profile, *token, *scopes;
	time_t until;
	Bool refreshing;
	WMArray *waiting;	/* Flow* asking for it while it is refreshed */
} Cached;

static WMArray *cache;

static Cached *cached(const char *account, const char *profile, Bool make)
{
	int i;
	Cached *c;

	if (cache == NULL)
		cache = WMCreateArray(4);
	for (i = 0; i < (int)WMGetArrayItemCount(cache); i++) {
		c = WMGetFromArray(cache, i);
		if (strcmp(c->account, account) == 0 && strcmp(c->profile, profile) == 0)
			return c;
	}
	if (!make)
		return NULL;
	c = wmalloc(sizeof(Cached));
	c->account = wstrdup(account);
	c->profile = wstrdup(profile);
	c->waiting = WMCreateArray(2);
	WMAddToArray(cache, c);
	return c;
}

static void keepToken(const char *account, const char *profile, const char *token, long expiresIn, const char *scopes)
{
	Cached *c = cached(account, profile, True);

	wipe_string(c->token);
	wfree(c->scopes);
	c->token = wstrdup(token);
	c->scopes = wstrdup(scopes ? scopes : "");
	c->until = time(NULL) + (expiresIn > 0 ? expiresIn : 3600);
}

static void forgetToken(const char *account, const char *profile)
{
	Cached *c = cached(account, profile, False);

	if (c) {
		wipe_string(c->token);
		c->token = NULL;
		c->until = 0;
	}
}

/* those waiting for the token told (token NULL: why) */
static void tellWaiting(Cached *c, const char *why)
{
	c->refreshing = False;
	while (WMGetArrayItemCount(c->waiting) > 0) {
		Flow *w = WMGetFromArray(c->waiting, 0);

		WMDeleteFromArray(c->waiting, 0);
		if (why)
			w->tokenDone(NULL, 0, NULL, why, w->tokenData);
		else
			w->tokenDone(c->token, (long)(c->until - time(NULL)), c->scopes, NULL, w->tokenData);
		freeFlow(w);
	}
}

static void refreshed(int status, const char *body, size_t len, const char *why, void *data)
{
	Flow *f = data;
	Cached *c = cached(f->account, f->profile, True);
	WMPropList *json = status ? json_parse(body, len) : NULL;
	const char *token = pl_get_str(json, "access_token"), *error = pl_get_str(json, "error");

	if (status == 200 && token) {
		const char *in = pl_get_str(json, "expires_in");

		keepToken(f->account, f->profile, token, in ? atol(in) : 0, pl_get_str(json, "scope"));
		WMAddToArray(c->waiting, f);
		tellWaiting(c, NULL);
	} else {
		char *text;

		if (error && (strcmp(error, "invalid_grant") == 0 || strcmp(error, "unauthorized_client") == 0)) {
			text = wstrprintf(_("The authorization of %s for \"%s\" was refused by the provider (expired or "
					    "revoked): authorize it again in wmkeys."), f->account, f->profile);
			notify_person(_("An account must be authorized again"), text);
		} else {
			text = wstrdup(why ? why : (error ? error : _("The provider refused it")));
		}
		WMAddToArray(c->waiting, f);
		tellWaiting(c, text);
		wfree(text);
	}
	if (json)
		WMReleasePropList(json);
}

static void refreshWithClient(Flow *f, WMPropList *answer, const char *why)
{
	WMPropList *item = firstItem(answer);
	char *form, *rt, *id, *secret;

	if (why || item == NULL || !readClient(f, item)) {
		Cached *c = cached(f->account, f->profile, True);

		WMAddToArray(c->waiting, f);
		tellWaiting(c, why ? why : _("The account's OAuth client is not in the keyring"));
		return;
	}
	rt = url_encode(f->refresh);
	id = url_encode(f->clientId);
	secret = f->clientSecret ? url_encode(f->clientSecret) : NULL;
	form = wstrprintf("grant_type=refresh_token&refresh_token=%s&client_id=%s%s%s", rt, id, secret ? "&client_secret=" : "",
			  secret ? secret : "");
	wipe_string(rt);
	wfree(id);
	wipe_string(secret);
	https_request(pl_get_str(oauth_provider(f->provider), "TokenURL"), form, NULL, refreshed, f);
	wipe_string(form);
}

static void refreshWithToken(Flow *f, WMPropList *answer, const char *why)
{
	WMPropList *item = firstItem(answer), *json = NULL;
	char *text = item ? secretText(item) : NULL;

	if (text) {
		json = json_parse(text, strlen(text));
		wipe_string(text);
	}
	if (why || json == NULL || pl_get_str(json, "refresh_token") == NULL) {
		Cached *c = cached(f->account, f->profile, True);
		char *t = why ? wstrdup(why) : wstrprintf(_("No token \"%s\" of %s in the keyring: authorize it in wmkeys"),
							   f->profile, f->account);

		if (json)
			WMReleasePropList(json);
		WMAddToArray(c->waiting, f);
		tellWaiting(c, t);
		wfree(t);
		return;
	}
	f->refresh = wstrdup(pl_get_str(json, "refresh_token"));
	wipe((void *)pl_get_str(json, "refresh_token"), strlen(f->refresh));
	WMReleasePropList(json);
	{
		WMPropList *a = attrs(KIND_CLIENT, f->account, NULL);

		f->next = refreshWithClient;
		keyring_ask("Get", a, NULL, NULL, 0, keyringAnswered, f);
		WMReleasePropList(a);
	}
}

void oauth_access_token(const char *account, const char *profile, TokenDone *done, void *data)
{
	Cached *c = cached(account, profile, True);
	Flow *f;

	if (c->token && c->until > time(NULL) + EXPIRY_MARGIN) {
		done(c->token, (long)(c->until - time(NULL)), c->scopes, NULL, data);
		return;
	}
	f = wmalloc(sizeof(Flow));
	f->listener = -1;
	f->account = wstrdup(account);
	f->profile = wstrdup(profile);
	f->tokenDone = done;
	f->tokenData = data;
	if (c->refreshing) {
		WMAddToArray(c->waiting, f);
		return;
	}
	c->refreshing = True;
	{
		WMPropList *a = attrs(KIND_TOKEN, account, profile);

		f->next = refreshWithToken;
		keyring_ask("Get", a, NULL, NULL, 0, keyringAnswered, f);
		WMReleasePropList(a);
	}
}

/* --- the client of an account ------------------------------------------------------------- */

static void clientKept(Flow *f, WMPropList *answer, const char *why)
{
	(void)answer;
	if (why) {
		fail(f, why);
		return;
	}
	finish(f, pl_dict("ClientId", f->clientId, NULL));
}

void oauth_import_client(WMPropList *request, Reply *reply, void *data)
{
	Flow *f = newFlow(request, reply, data);
	const char *json = pl_get_str(request, "Json"), *provider = pl_get_str(request, "Provider"), *key;
	WMPropList *all, *inner, *a;
	char *label;

	if (*f->account == 0 || json == NULL || provider == NULL || oauth_provider(provider) == NULL) {
		fail(f, _("An account, a known provider and the client's JSON are needed"));
		return;
	}
	all = json_parse(json, strlen(json));
	key = pl_get_str(oauth_provider(provider), "ClientKey");
	inner = key ? pl_get(all, key) : all;
	/* its secret is not needed: a public client (RFC 8252 8.5) has none */
	if (inner == NULL || pl_get_str(inner, "client_id") == NULL) {
		if (all)
			WMReleasePropList(all);
		fail(f, _("This JSON has no client_id (the client of a desktop program)"));
		return;
	}
	f->clientId = wstrdup(pl_get_str(inner, "client_id"));
	WMReleasePropList(all);
	a = attrs(KIND_CLIENT, f->account, NULL);
	pl_put_str(a, PROVIDER_ATTRIBUTE, provider);
	pl_put_str(a, CLIENT_ID_ATTRIBUTE, f->clientId);
	pl_put_str(a, TESTING_ATTRIBUTE, pl_get_str(request, "Testing") && strcmp(pl_get_str(request, "Testing"), "yes") == 0 ?
		   "yes" : "no");
	label = wstrprintf(_("OAuth client of %s (%s)"), f->account, provider);
	f->next = clientKept;
	keyring_ask("Put", a, label, (const unsigned char *)json, strlen(json), keyringAnswered, f);
	wfree(label);
	WMReleasePropList(a);
}

/* --- authorizing a profile ------------------------------------------------------------------ */

/* the value of a parameter of a query (new, decoded), NULL when not there */
static char *queryValue(const char *query, const char *name)
{
	size_t n = strlen(name);
	const char *p = query;

	while (p && *p) {
		if (strncmp(p, name, n) == 0 && p[n] == '=') {
			const char *v = p + n + 1, *end = v + strcspn(v, "& \r\n");
			char *out = wmalloc((size_t)(end - v) + 1), *o = out;

			for (; v < end; v++) {
				if (*v == '+') {
					*o++ = ' ';
				} else if (*v == '%' && v + 2 < end + 0 + 1 && v[1] && v[2]) {
					char h[3] = { v[1], v[2], 0 };

					*o++ = (char)strtol(h, NULL, 16);
					v += 2;
				} else {
					*o++ = *v;
				}
			}
			*o = 0;
			return out;
		}
		p = strchr(p, '&');
		if (p)
			p++;
	}
	return NULL;
}

/* the address of the account the ID token says signed in (new), NULL when it does not say */
static char *idTokenEmail(const char *idToken)
{
	const char *dot1 = idToken ? strchr(idToken, '.') : NULL, *dot2 = dot1 ? strchr(dot1 + 1, '.') : NULL;
	char *part, *email = NULL;
	unsigned char *payload;
	size_t len;
	WMPropList *json;

	if (dot2 == NULL)
		return NULL;
	part = wstrndup(dot1 + 1, (size_t)(dot2 - dot1 - 1));
	payload = base64url_decode(part, &len);
	wfree(part);
	if (payload == NULL)
		return NULL;
	json = json_parse((const char *)payload, len);
	wfree(payload);
	if (pl_get_str(json, "email"))
		email = wstrdup(pl_get_str(json, "email"));
	if (json)
		WMReleasePropList(json);
	return email;
}

static void tokenKept(Flow *f, WMPropList *answer, const char *why)
{
	(void)answer;
	if (why) {
		fail(f, why);
		return;
	}
	finish(f, pl_dict("Account", f->account, "Profile", f->profile, NULL));
}

static void exchanged(int status, const char *body, size_t len, const char *why, void *data)
{
	Flow *f = data;
	WMPropList *json = status ? json_parse(body, len) : NULL, *a;
	const char *refresh = pl_get_str(json, "refresh_token"), *access = pl_get_str(json, "access_token");
	char *email = idTokenEmail(pl_get_str(json, "id_token")), *label, when[32];
	WMData *secret;

	if (status != 200 || refresh == NULL || access == NULL) {
		const char *e = pl_get_str(json, "error_description") ? pl_get_str(json, "error_description") : pl_get_str(json, "error");

		fail(f, why ? why : (refresh == NULL && status == 200 ? _("The provider gave no refresh token") :
				     (e ? e : _("The provider refused the authorization"))));
	} else if (email == NULL || strcasecmp(email, f->account) != 0) {
		char *t = wstrprintf(_("Authorized as %s, but the account asked for is %s: nothing was kept."),
				     email ? email : "?", f->account);

		fail(f, t);
		wfree(t);
	} else {
		const char *in = pl_get_str(json, "expires_in"), *granted = pl_get_str(json, "scope");
		char *scopes = granted ? wstrdup(granted) : scopeText(f->provider, f->profile);

		keepToken(f->account, f->profile, access, in ? atol(in) : 0, scopes);
		secret = WMCreateDataWithCapacity(256);
		WMAppendDataBytes(secret, "{\"refresh_token\": ", 18);
		json_append_string(secret, refresh);
		WMAppendDataBytes(secret, "}", 1);
		a = attrs(KIND_TOKEN, f->account, f->profile);
		pl_put_str(a, PROVIDER_ATTRIBUTE, f->provider);
		pl_put_str(a, SCOPES_ATTRIBUTE, scopes);
		snprintf(when, sizeof(when), "%ld", (long)time(NULL));
		pl_put_str(a, AUTHORIZED_ATTRIBUTE, when);
		pl_put_str(a, TESTING_ATTRIBUTE, f->testing ? "yes" : "no");
		label = wstrprintf(_("Token \"%s\" of %s"), f->profile, f->account);
		f->next = tokenKept;
		keyring_ask("Put", a, label, WMDataBytes(secret), WMGetDataLength(secret), keyringAnswered, f);
		wipe((void *)WMDataBytes(secret), WMGetDataLength(secret));
		WMReleaseData(secret);
		WMReleasePropList(a);
		wfree(label);
		wfree(scopes);
	}
	wfree(email);
	if (json) {
		if (refresh)
			wipe((void *)refresh, strlen(refresh));
		WMReleasePropList(json);
	}
}

static const char pageDone[] =
	"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n"
	"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>wmkeys</title></head><body style=\"font-family:sans-serif;"
	"margin:3em\"><h1>%s</h1><p>%s</p></body></html>";

static void browserCame(int fd, int mask, void *data)
{
	Flow *f = data;
	char buf[MAX_REQUEST], *page, *code, *state, *error, *line;
	int conn;
	ssize_t n = 0, got;

	(void)fd;
	(void)mask;
	if ((conn = accept(f->listener, NULL, NULL)) < 0)
		return;
	/* the request line is all that is wanted: it comes at once */
	for (;;) {
		struct pollfd p = { conn, POLLIN, 0 };

		if (poll(&p, 1, 2000) <= 0 || (got = read(conn, buf + n, sizeof(buf) - 1 - (size_t)n)) <= 0)
			break;
		n += got;
		buf[n] = 0;
		if (strstr(buf, "\r\n") || (size_t)n >= sizeof(buf) - 1)
			break;
	}
	buf[n] = 0;
	line = strchr(buf, '?');
	code = line ? queryValue(line + 1, "code") : NULL;
	state = line ? queryValue(line + 1, "state") : NULL;
	error = line ? queryValue(line + 1, "error") : NULL;
	if (code == NULL && error == NULL && state == NULL) {
		/* something else (the browser's icon...): not the answer */
		page = wstrprintf(pageDone, "wmkeys", "");
		if (write(conn, page, strlen(page)) < 0) {
			/* the other end is gone: nothing more to tell it */
		}
		wfree(page);
		close(conn);
		return;
	}
	page = wstrprintf(pageDone, code && state && strcmp(state, f->state) == 0 ? _("Authorized") : _("Not authorized"),
			  _("You can close this page and go back to wmkeys."));
	if (write(conn, page, strlen(page)) < 0) {
		/* the other end is gone: nothing more to tell it */
	}
	wfree(page);
	close(conn);
	wipe(buf, sizeof(buf));
	WMDeleteInputHandler(f->listenInput);
	f->listenInput = NULL;
	WMDeleteTimerHandler(f->deadline);
	f->deadline = NULL;
	close(f->listener);
	f->listener = -1;
	if (code == NULL || state == NULL || strcmp(state, f->state) != 0) {
		char *t = wstrprintf(_("The authorization was not given (%s)"), error ? error : _("another answer came"));

		fail(f, t);
		wfree(t);
	} else {
		char *c = url_encode(code), *r = url_encode(f->redirect), *id = url_encode(f->clientId);
		char *s = f->clientSecret ? url_encode(f->clientSecret) : NULL, *v = url_encode(f->verifier);
		char *form = wstrprintf("grant_type=authorization_code&code=%s&redirect_uri=%s&client_id=%s%s%s&code_verifier=%s", c,
					r, id, s ? "&client_secret=" : "", s ? s : "", v);

		wipe_string(c);
		wfree(r);
		wfree(id);
		wipe_string(s);
		wipe_string(v);
		https_request(pl_get_str(oauth_provider(f->provider), "TokenURL"), form, NULL, exchanged, f);
		wipe_string(form);
	}
	wipe_string(code);
	wfree(state);
	wfree(error);
}

static void authorizeTimedOut(void *data)
{
	Flow *f = data;

	f->deadline = NULL;
	fail(f, _("No authorization came from the browser"));
}

/* the parameters a provider adds to its authorization page (as its documentation says), &-joined (new) */
static char *extraParameters(WMPropList *provider)
{
	WMPropList *d = pl_get(provider, "AuthorizationParameters"), *keys;
	WMData *out = WMCreateDataWithCapacity(64);
	char zero = 0, *s;
	int i;

	keys = d && WMIsPLDictionary(d) ? WMGetPLDictionaryKeys(d) : NULL;
	for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);
		const char *v = pl_get_str(d, WMGetFromPLString(k));
		char *ek = url_encode(WMGetFromPLString(k)), *ev = url_encode(v ? v : "");

		WMAppendDataBytes(out, "&", 1);
		WMAppendDataBytes(out, ek, (unsigned)strlen(ek));
		WMAppendDataBytes(out, "=", 1);
		WMAppendDataBytes(out, ev, (unsigned)strlen(ev));
		wfree(ek);
		wfree(ev);
	}
	if (keys)
		WMReleasePropList(keys);
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

/*
 * the page opened by $BROWSER: its first command (they are :-separated),
 * its words the arguments, %s the address (else the address after them);
 * left to run on its own (its child, not waited for)
 */
static Bool runBrowser(const char *browser, const char *url)
{
	char *command = wstrndup(browser, strcspn(browser, ":")), *save = NULL, *word, *argv[16];
	Bool hasUrl = False;
	int n = 0, status;
	pid_t pid;

	for (word = strtok_r(command, " \t", &save); word && n < 14; word = strtok_r(NULL, " \t", &save)) {
		if (strcmp(word, "%s") == 0) {
			argv[n++] = (char *)url;
			hasUrl = True;
		} else {
			argv[n++] = word;
		}
	}
	if (n == 0) {
		wfree(command);
		return False;
	}
	if (!hasUrl)
		argv[n++] = (char *)url;
	argv[n] = NULL;
	pid = fork();
	if (pid == 0) {
		/* its own child runs it: this one ends at once, nothing left to wait for */
		if (fork() == 0) {
			int fd;

			setsid();
			for (fd = 3; fd < 64; fd++)
				close(fd);
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	wfree(command);
	if (pid < 0)
		return False;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return True;
}

static void authorizeWithClient(Flow *f, WMPropList *answer, const char *why)
{
	WMPropList *item = firstItem(answer), *provider;
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	unsigned char random[32], digest[32];
	char *challenge, *url, *e[6], *scopes, *extra;
	WMScreen *scr;

	if (why || item == NULL || !readClient(f, item)) {
		fail(f, why ? why : _("Import the account's OAuth client first"));
		return;
	}
	provider = oauth_provider(f->provider);
	if (oauth_profile_scopes(f->provider, f->profile) == NULL) {
		fail(f, _("The provider has no such profile"));
		return;
	}
	if ((scr = broker_screen()) == NULL && (getenv("BROWSER") == NULL || *getenv("BROWSER") == 0)) {
		fail(f, _("There is no display to open the browser on (nor $BROWSER)"));
		return;
	}
	/* the answer comes to this computer's loopback, on a port of the moment */
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((f->listener = socket(AF_INET, SOCK_STREAM, 0)) < 0 || bind(f->listener, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
	    listen(f->listener, 4) < 0 || getsockname(f->listener, (struct sockaddr *)&addr, &len) < 0) {
		fail(f, _("No port of this computer to wait for the browser on"));
		return;
	}
	fcntl(f->listener, F_SETFD, FD_CLOEXEC);
	f->redirect = wstrprintf("http://127.0.0.1:%u", (unsigned)ntohs(addr.sin_port));
	random_bytes(random, sizeof(random));
	f->verifier = base64url_encode(random, sizeof(random));
	sha256(f->verifier, strlen(f->verifier), digest);
	challenge = base64url_encode(digest, sizeof(digest));
	random_bytes(random, 16);
	f->state = base64url_encode(random, 16);
	wipe(random, sizeof(random));
	scopes = scopeText(f->provider, f->profile);
	extra = extraParameters(provider);
	e[0] = url_encode(f->clientId);
	e[1] = url_encode(f->redirect);
	e[2] = url_encode(scopes);
	e[3] = url_encode(challenge);
	e[4] = url_encode(f->state);
	e[5] = url_encode(f->account);
	url = wstrprintf("%s?client_id=%s&redirect_uri=%s&response_type=code&scope=%s&code_challenge=%s"
			 "&code_challenge_method=S256&state=%s&login_hint=%s%s",
			 pl_get_str(provider, "AuthorizationURL"), e[0], e[1], e[2], e[3], e[4], e[5], extra);
	f->listenInput = WMAddInputHandler(f->listener, WIReadMask, browserCame, f);
	f->deadline = WMAddTimerHandler(AUTHORIZE_WAIT_MS, authorizeTimedOut, f);
	if (scr ? !WMOpenURI(scr, NULL, url) : !runBrowser(getenv("BROWSER"), url))
		fail(f, _("The browser could not be opened"));
	wfree(url);
	wfree(extra);
	wfree(scopes);
	wfree(challenge);
	for (len = 0; len < 6; len++)
		wfree(e[len]);
}

void oauth_authorize(WMPropList *request, Reply *reply, void *data)
{
	Flow *f = newFlow(request, reply, data);
	WMPropList *a;

	if (*f->account == 0 || *f->profile == 0) {
		fail(f, _("An account and a profile are needed"));
		return;
	}
	a = attrs(KIND_CLIENT, f->account, NULL);
	f->next = authorizeWithClient;
	keyring_ask("Get", a, NULL, NULL, 0, keyringAnswered, f);
	WMReleasePropList(a);
}

/* --- testing, revoking ------------------------------------------------------------------- */

static void tested(int status, const char *body, size_t len, const char *why, void *data)
{
	Flow *f = data;
	char text[32];

	(void)body;
	(void)len;
	snprintf(text, sizeof(text), "%d", status);
	if (status >= 200 && status < 300)
		finish(f, pl_dict("Test", text, NULL));
	else
		fail(f, why ? why : status == 403 ? _("The provider refused: the API is not enabled, or the profile lacks the "
						     "scope") : _("The provider refused the token"));
}

static void testToken(const char *token, long expiresIn, const char *scopes, const char *why, void *data)
{
	Flow *f = data;
	const char *url;
	char in[32];

	if (token == NULL) {
		fail(f, why);
		return;
	}
	url = pl_get_str(oauth_provider(f->provider), "TestURL");
	if (url) {
		https_request(url, NULL, token, tested, f);
		return;
	}
	snprintf(in, sizeof(in), "%ld", expiresIn);
	finish(f, pl_dict("ExpiresIn", in, "Scopes", scopes ? scopes : "", NULL));
}

void oauth_test(WMPropList *request, Reply *reply, void *data)
{
	Flow *f = newFlow(request, reply, data);

	f->provider = wstrdup(pl_get_str(request, "Provider") ? pl_get_str(request, "Provider") : "");
	oauth_access_token(f->account, f->profile, testToken, f);
}

static void revokedGrants(Flow *f, WMPropList *answer, const char *why)
{
	(void)answer;
	if (why)
		fail(f, why);
	else
		finish(f, pl_dict("Revoked", f->profile, NULL));
}

static void revokedToken(Flow *f, WMPropList *answer, const char *why)
{
	WMPropList *a;

	(void)answer;
	if (why) {
		fail(f, why);
		return;
	}
	/* the grants of the profile are worth nothing now */
	a = pl_dict(KIND_ATTRIBUTE, KIND_GRANT, ACCOUNT_ATTRIBUTE, f->account, PROFILE_ATTRIBUTE, f->profile, NULL);
	f->next = revokedGrants;
	keyring_ask("Delete", a, NULL, NULL, 0, keyringAnswered, f);
	WMReleasePropList(a);
}

static void revokedAtProvider(int status, const char *body, size_t len, const char *why, void *data)
{
	Flow *f = data;
	WMPropList *a = attrs(KIND_TOKEN, f->account, f->profile);

	(void)status;
	(void)body;
	(void)len;
	(void)why;	/* deleted here whatever the provider said: the person wants it gone */
	forgetToken(f->account, f->profile);
	f->next = revokedToken;
	keyring_ask("Delete", a, NULL, NULL, 0, keyringAnswered, f);
	WMReleasePropList(a);
}

static void revokeWithToken(Flow *f, WMPropList *answer, const char *why)
{
	WMPropList *item = firstItem(answer), *json = NULL;
	char *text = item ? secretText(item) : NULL, *form;
	const char *url;

	if (text) {
		json = json_parse(text, strlen(text));
		wipe_string(text);
	}
	wfree(f->provider);
	f->provider = wstrdup(item && pl_get_str(pl_get(item, "Attributes"), PROVIDER_ATTRIBUTE) ?
			      pl_get_str(pl_get(item, "Attributes"), PROVIDER_ATTRIBUTE) : "");
	url = pl_get_str(oauth_provider(f->provider), "RevocationURL");
	if (why || json == NULL || pl_get_str(json, "refresh_token") == NULL || url == NULL) {
		if (json)
			WMReleasePropList(json);
		revokedAtProvider(0, "", 0, NULL, f);
		return;
	}
	{
		char *t = url_encode(pl_get_str(json, "refresh_token"));

		form = wstrprintf("token=%s", t);
		wipe_string(t);
	}
	WMReleasePropList(json);
	https_request(url, form, NULL, revokedAtProvider, f);
	wipe_string(form);
}

void oauth_revoke(WMPropList *request, Reply *reply, void *data)
{
	Flow *f = newFlow(request, reply, data);
	WMPropList *a = attrs(KIND_TOKEN, f->account, f->profile);

	f->next = revokeWithToken;
	keyring_ask("Get", a, NULL, NULL, 0, keyringAnswered, f);
	WMReleasePropList(a);
}

/* --- what the person is told, what is kept of what was done --------------------------------- */

void notify_person(const char *summary, const char *body)
{
	static WMDBus *bus;
	WMPropList *args;

	if (bus == NULL && (bus = WMDBusOpenSession()) == NULL)
		return;
	args = WMCreatePLArray(pl_str("wmkeys"), pl_str("0"), pl_str("dialog-password"), pl_str(summary), pl_str(body),
			       WMCreatePLArray(NULL), WMCreatePLDictionary(NULL, NULL), pl_str("-1"), NULL);
	WMDBusCall(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
		   "Notify", "susssasa{sv}i", args);
	WMReleasePropList(args);
}

/* the folder and those above it, made when missing (0700) */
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

static void auditLine(const char *line);

void audit(const char *what, const char *grant, const char *agent, const char *account, const char *profile, pid_t pid)
{
	char *line = wstrprintf("%s grant=%s agent=\"%s\" account=%s profile=%s pid=%ld\n", what, grant ? grant : "-",
				agent ? agent : "-", account ? account : "-", profile ? profile : "-", (long)pid);

	auditLine(line);
	wfree(line);
}

void audit_secrets(const char *what, const char *project, const char *names, const char *command, pid_t pid)
{
	char *line = wstrprintf("%s project=\"%s\" names=\"%s\" command=\"%s\" pid=%ld\n", what, project ? project : "-",
				names ? names : "-", command ? command : "-", (long)pid);

	auditLine(line);
	wfree(line);
}

/* a line of the log, its time before it */
static void auditLine(const char *text)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char *dir = state && *state ? wstrprintf("%s/waymaker", state) : wstrprintf("%s/.local/state/waymaker", home ? home : "");
	char *path = wstrprintf("%s/wmkeys.log", dir), when[32];
	time_t now = time(NULL);
	struct tm tm;
	int fd;

	makeFolders(dir);
	gmtime_r(&now, &tm);
	strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tm);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600)) >= 0) {
		char *line = wstrprintf("%s %s", when, text);

		if (write(fd, line, strlen(line)) < 0) {
			/* the other end is gone: nothing more to tell it */
		}
		wfree(line);
		close(fd);
	}
	wfree(path);
	wfree(dir);
}

/* --- a provider found by its issuer --------------------------------------------------------- */

typedef struct {
	Reply *reply;
	void *data;
} Discovering;

static void discovered(int status, const char *body, size_t len, const char *why, void *data)
{
	Discovering *d = data;
	WMPropList *json = status == 200 ? json_parse(body, len) : NULL, *answer, *scopes;
	const char *auth = pl_get_str(json, "authorization_endpoint"), *token = pl_get_str(json, "token_endpoint");

	if (auth == NULL || token == NULL) {
		answer = answer_error(why ? why : _("The issuer does not describe itself (OpenID Connect Discovery)"));
	} else {
		answer = pl_dict("AuthorizationURL", auth, "TokenURL", token, NULL);
		pl_put_str(answer, "RevocationURL", pl_get_str(json, "revocation_endpoint"));
		pl_put_str(answer, "UserInfoURL", pl_get_str(json, "userinfo_endpoint"));
		pl_put_str(answer, "Issuer", pl_get_str(json, "issuer"));
		scopes = pl_get(json, "scopes_supported");
		if (scopes && WMIsPLArray(scopes))
			pl_put(answer, "Scopes", WMRetainPropList(scopes));
	}
	d->reply(answer, d->data);
	WMReleasePropList(answer);
	if (json)
		WMReleasePropList(json);
	wfree(d);
}

void oauth_discover(WMPropList *request, Reply *reply, void *data)
{
	const char *issuer = pl_get_str(request, "Issuer");
	Discovering *d;
	char *url;
	size_t n;

	if (issuer == NULL || *issuer == 0) {
		WMPropList *e = answer_error(_("An issuer is needed (https://...)"));

		reply(e, data);
		WMReleasePropList(e);
		return;
	}
	d = wmalloc(sizeof(Discovering));
	d->reply = reply;
	d->data = data;
	n = strlen(issuer);
	url = wstrprintf("%.*s/.well-known/openid-configuration", (int)(issuer[n - 1] == '/' ? n - 1 : n), issuer);
	https_request(url, NULL, NULL, discovered, d);
	wfree(url);
}
