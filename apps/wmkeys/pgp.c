/*
 * pgp.c -- the OpenPGP keys (GnuPG's), the certificates (gpgsm's) and the
 *	    system's trust (p11-kit's)
 *
 * What GnuPG keeps stays GnuPG's: the keys are listed by gpg in its
 * machine-readable mode, and changed by gpg as the person would, its
 * questions answered one by one (--status-fd, --command-fd: as gpgme
 * does for other programs), a passphrase asked for when gpg needs one.
 * Its folder is watched: what another program changes shows at once.
 *
 * As Seahorse: the key's panel shows its names and addresses (each with
 * its signatures), its photos, its subkeys, its trust; each row has its
 * own menu (make primary, sign, delete; change the expiry, revoke...);
 * a key is made, signed, revoked, given a subkey, a name, a photo, in
 * dialogs of their own. The certificates are gpgsm's (the person's own,
 * with their private keys: a request made for one) and the system's
 * authorities (trust list).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <WINGs/WDesktop.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_ARGS 32
#define MAX_KEY_TEXT (1u << 20)

typedef struct {
	char *text;	/* the name and address, or "Photo ID" */
	char validity;
	Bool photo;
	char *hash;	/* what tells it apart (gpg's) */
} Uid;

typedef struct {
	char *fpr, *keyid;
	char validity;
	int length, algo;
	char *curve, *caps;
	long created, expires;
} Sub;

typedef struct {
	char *fpr, *keyid;
	char validity, trust;
	int length, algo;
	char *curve, *caps;
	long created, expires;
	Bool secret;
	WMArray *uids;	/* Uid* */
	WMArray *subs;	/* Sub* */
	char *issuer, *grip;	/* certificates */
	char *uri;	/* the system's trust: its PKCS#11 URI */
} PKey;

typedef enum { KIND_PGP, KIND_X509, KIND_TRUST } Kind;

typedef struct {
	Place place;	/* first: the place is the page */
	Kind kind;
	WMArray *keys;	/* PKey* */
	WMArray *reading;	/* PKey*: the listing being read; the keys shown stay until it is whole */
	WMArray *shown;	/* PKey* (not owned): those the filter keeps, the rows */
	WMArray *texts;	/* char*: what the rows show */
	Bool asking, again;
} Page;

static Page pgp, certs, trusts;

static void freeUid(void *p)
{
	Uid *u = p;

	wfree(u->text);
	wfree(u->hash);
	wfree(u);
}

static void freeSub(void *p)
{
	Sub *s = p;

	wfree(s->fpr);
	wfree(s->keyid);
	wfree(s->curve);
	wfree(s->caps);
	wfree(s);
}

static void freeKey(void *p)
{
	PKey *k = p;

	wfree(k->fpr);
	wfree(k->keyid);
	wfree(k->curve);
	wfree(k->caps);
	wfree(k->issuer);
	wfree(k->grip);
	wfree(k->uri);
	WMFreeArray(k->uids);
	WMFreeArray(k->subs);
	wfree(k);
}

static PKey *newKey(void)
{
	PKey *k = wmalloc(sizeof(PKey));

	k->uids = WMCreateArrayWithDestructor(2, freeUid);
	k->subs = WMCreateArrayWithDestructor(2, freeSub);
	k->caps = wstrdup("");
	return k;
}

static char *gnupgHome(void)
{
	const char *home = getenv("GNUPGHOME"), *user = getenv("HOME");

	return home && *home ? wstrdup(home) : wstrprintf("%s/.gnupg", user ? user : "");
}

/* the line of a program's output that says what went wrong, its status lines skipped (new) */
static char *whyOf(const char *output)
{
	const char *end = output + strlen(output), *start;

	while (end > output) {
		while (end > output && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
			end--;
		start = end;
		while (start > output && start[-1] != '\n')
			start--;
		if (end > start && strncmp(start, "[GNUPG:]", 8) != 0) {
			if (strncmp(start, "gpg: ", 5) == 0 || strncmp(start, "gpgsm: ", 7) == 0)
				start = strchr(start, ' ') + 1;
			return wstrndup(start, (size_t)(end - start));
		}
		end = start;
	}
	return wstrdup(_("It failed"));
}

static void sayWhy(const char *title, const char *output)
{
	char *why = whyOf(output);

	gui_error(title, why);
	wfree(why);
}

/* --- running gpg: once, its passphrase on its input ------------------------------------------------ */

typedef void GpgDone(int status, const char *output, void *data);

typedef struct {
	char *argv[MAX_ARGS + 1];
	char *title;
	char *keyName;	/* said when its passphrase is asked */
	char *input;	/* written after the passphrase (a key imported) */
	Bool asked, passphrase;
	GpgDone *done;
	void *data;
} GpgRun;

static void freeGpgRun(GpgRun *r)
{
	int i;

	for (i = 0; r->argv[i]; i++)
		wfree(r->argv[i]);
	wfree(r->title);
	wfree(r->keyName);
	if (r->input) {
		memset(r->input, 0, strlen(r->input));
		wfree(r->input);
	}
	wfree(r);
}

static void gpgFinished(int status, const char *output, void *data);

static Bool gpgStart(GpgRun *r, const char *passphrase)
{
	char *input = r->passphrase ? wstrprintf("%s\n%s", passphrase ? passphrase : "", r->input ? r->input : "") :
		      wstrdup(r->input ? r->input : "");
	Bool ok = tool_run((const char *const *)r->argv, *input ? input : NULL, NULL, gpgFinished, r);

	memset(input, 0, strlen(input));
	wfree(input);
	return ok;
}

static void passphraseGiven(WMInputPanel *panel, const char *text, void *data)
{
	GpgRun *r = data;

	(void)panel;
	if (text == NULL) {
		freeGpgRun(r);	/* cancelled: nothing said */
		return;
	}
	if (!gpgStart(r, text)) {
		gui_error(r->title, _("GnuPG could not be started"));
		freeGpgRun(r);
	}
}

static void gpgFinished(int status, const char *output, void *data)
{
	GpgRun *r = data;

	if (status != 0 && r->passphrase && !r->asked && strstr(output, "passphrase")) {
		char *text = wstrprintf(_("The passphrase of %s:"), r->keyName ? r->keyName : _("your key"));
		WMInputPanel *panel;

		r->asked = True;
		panel = WMShowInputPanel(app.scr, app.win, r->title, text, "", _("OK"), _("Cancel"), passphraseGiven, r);
		if (panel)
			WMSetTextFieldSecure(panel->text, True);
		wfree(text);
		return;
	}
	if (r->done)
		r->done(status, output, r->data);
	else if (status != 0)
		sayWhy(r->title, output);
	freeGpgRun(r);
}

static void pgpRefresh(Page *p);

static void doneThenRefresh(int status, const char *output, void *data)
{
	Page *p = data;

	if (status != 0)
		sayWhy(p->place.name, output);
	pgpRefresh(p);
}

/* gpg (gpgsm for the certificates) with args, NULL ended; done NULL: what failed is said; keyName:
 * whose passphrase, asked when gpg says it needs one; input written on its input */
static void gpgv(Page *p, const char *title, const char *keyName, const char *input, GpgDone *done, void *data, va_list ap)
{
	GpgRun *r = wmalloc(sizeof(GpgRun));
	const char *a;
	int n = 0;

	r->title = wstrdup(title);
	r->keyName = keyName ? wstrdup(keyName) : NULL;
	r->input = input ? wstrdup(input) : NULL;
	r->done = done;
	r->data = data;
	r->argv[n++] = wstrdup(p->kind == KIND_X509 ? "gpgsm" : "gpg");
	r->argv[n++] = wstrdup("--batch");
	r->argv[n++] = wstrdup("--yes");
	if (keyName) {
		r->passphrase = True;
		r->argv[n++] = wstrdup("--pinentry-mode");
		r->argv[n++] = wstrdup("loopback");
		r->argv[n++] = wstrdup("--passphrase-fd");
		r->argv[n++] = wstrdup("0");
	}
	while ((a = va_arg(ap, const char *)) != NULL && n < MAX_ARGS)
		r->argv[n++] = wstrdup(a);
	r->argv[n] = NULL;
	if (!gpgStart(r, NULL)) {
		gui_error(title, _("GnuPG could not be started: is it installed?"));
		freeGpgRun(r);
	}
}

static void gpg(Page *p, const char *title, const char *keyName, GpgDone *done, void *data, ...)
{
	va_list ap;

	va_start(ap, data);
	gpgv(p, title, keyName, NULL, done, data, ap);
	va_end(ap);
}

static void gpgWithInput(Page *p, const char *title, const char *input, GpgDone *done, void *data, ...)
{
	va_list ap;

	va_start(ap, data);
	gpgv(p, title, NULL, input, done, data, ap);
	va_end(ap);
}

/* --- changing a key: gpg's questions answered as it asks them ------------------------------------- */

typedef struct {
	char *keyword, *answer;
} Step;

typedef struct {
	char *title, *keyName;
	WMArray *steps;	/* Step*: an answer for each question of that keyword, in turn */
	WMArray *passphrases;	/* char*: given in turn when gpg asks for one, before the person is asked */
	Bool aborting;
	GpgDone *done;
	void *data;
	char *fpr;	/* the key changed, its fingerprint among the arguments */
	ToolTalk *talk;
	int asked;	/* passphrases the person gave */
	Bool askFirst;	/* the first passphrase asked of the person, before those given */
} Edit;

static void freeStep(void *p)
{
	Step *s = p;

	wfree(s->keyword);
	if (s->answer) {
		memset(s->answer, 0, strlen(s->answer));
		wfree(s->answer);
	}
	wfree(s);
}

static void wipeFree(void *p)
{
	memset(p, 0, strlen(p));
	wfree(p);
}

static Edit *editNew(const char *title, const char *keyName, GpgDone *done, void *data)
{
	Edit *e = wmalloc(sizeof(Edit));

	e->title = wstrdup(title);
	e->keyName = keyName ? wstrdup(keyName) : NULL;
	e->steps = WMCreateArrayWithDestructor(4, freeStep);
	e->passphrases = WMCreateArrayWithDestructor(2, wipeFree);
	e->done = done;
	e->data = data;
	return e;
}

/* what gpg is answered when it asks keyword (in turn, for the same keyword) */
static void step(Edit *e, const char *keyword, const char *answer)
{
	Step *s = wmalloc(sizeof(Step));

	s->keyword = wstrdup(keyword);
	s->answer = wstrdup(answer);
	WMAddToArray(e->steps, s);
}

static void editPassphrase(Edit *e, const char *passphrase)
{
	WMAddToArray(e->passphrases, wstrdup(passphrase));
}

static void editAskedPerson(WMInputPanel *panel, const char *text, void *data)
{
	Edit *e = data;

	(void)panel;
	e->asked++;
	tool_reply(e->talk, text);	/* NULL: cancelled, gpg stops */
}

static void editAsked(ToolTalk *t, const char *kind, const char *keyword, void *data)
{
	Edit *e = data;
	int i;

	if (strcmp(kind, "GET_HIDDEN") == 0) {
		if (WMGetArrayItemCount(e->passphrases) > 0 && !(e->askFirst && e->asked == 0)) {
			tool_reply(t, WMGetFromArray(e->passphrases, 0));
			WMDeleteFromArray(e->passphrases, 0);
		} else {
			char *text = e->askFirst && e->asked == 0 ?
				     wstrprintf(_("The current passphrase of %s:"), e->keyName ? e->keyName : _("your key")) :
				     e->asked ? wstrprintf(_("Wrong passphrase. The passphrase of %s:"),
							   e->keyName ? e->keyName : _("your key")) :
				     wstrprintf(_("The passphrase of %s:"), e->keyName ? e->keyName : _("your key"));
			WMInputPanel *panel = WMShowInputPanel(app.scr, app.win, e->title, text, "", _("OK"), _("Cancel"),
							       editAskedPerson, e);

			if (panel)
				WMSetTextFieldSecure(panel->text, True);
			wfree(text);
		}
		return;
	}
	for (i = 0; !e->aborting && i < (int)WMGetArrayItemCount(e->steps); i++) {
		Step *s = WMGetFromArray(e->steps, i);

		if (strcmp(s->keyword, keyword) == 0) {
			tool_reply(t, s->answer);
			WMDeleteFromArray(e->steps, i);
			return;
		}
	}
	if (strcmp(kind, "GET_BOOL") == 0) {
		/* a confirmation of what was asked for; not saving what was not finished */
		tool_reply(t, e->aborting && strcmp(keyword, "keyedit.save.okay") == 0 ? "n" : "y");
	} else if (strcmp(keyword, "keyedit.prompt") == 0) {
		/* asked more than was planned: left without saving */
		e->aborting = True;
		tool_reply(t, "quit");
	} else {
		e->aborting = True;
		tool_reply(t, NULL);
	}
}

static void freeEdit(Edit *e)
{
	wfree(e->fpr);
	WMFreeArray(e->steps);
	WMFreeArray(e->passphrases);
	wfree(e->title);
	wfree(e->keyName);
	wfree(e);
}

static void editDone(int status, const char *output, void *data)
{
	Edit *e = data;

	if (e->done)
		e->done(status, output, e->data);
	else if (status != 0 || e->aborting)
		sayWhy(e->title, output);
	if (status == 0 && !e->aborting && e->fpr)
		keyservers_key_changed(e->fpr);
	freeEdit(e);
	pgpRefresh(&pgp);
}

/* gpg run with args (NULL ended), its questions answered by the steps */
static void editRun(Edit *e, ...)
{
	const char *argv[MAX_ARGS + 1], *a;
	va_list ap;
	int n = 0;

	argv[n++] = "gpg";
	argv[n++] = "--no-tty";
	argv[n++] = "--pinentry-mode";
	argv[n++] = "loopback";
	argv[n++] = "--status-fd";
	argv[n++] = "3";
	argv[n++] = "--command-fd";
	argv[n++] = "0";
	va_start(ap, e);
	while ((a = va_arg(ap, const char *)) != NULL && n < MAX_ARGS)
		argv[n++] = a;
	va_end(ap);
	argv[n] = NULL;
	for (n = 0; argv[n] && e->fpr == NULL; n++)
		if (strlen(argv[n]) == 40 && strspn(argv[n], "0123456789ABCDEFabcdef") == 40)
			e->fpr = wstrdup(argv[n]);
	e->talk = tool_talk(argv, editAsked, editDone, e);
	if (e->talk == NULL) {
		gui_error(e->title, _("GnuPG could not be started: is it installed?"));
		freeEdit(e);
	}
}

/* --- where a name or a subkey is in gpg's edit order ---------------------------------------------- */

typedef void IndexFound(int index, void *data);

typedef struct {
	char *match;	/* the name, a subkey's id, or the photo's number ("#2") */
	Bool subkey;
	IndexFound *found;
	void *data;
	char *title;
} Finding;

/* the fields of a line of --with-colons, in place */
static int splitColons(char *line, char **fields, int max)
{
	int n = 0;

	fields[n++] = line;
	for (; *line && n < max; line++)
		if (*line == ':') {
			*line = 0;
			fields[n++] = line + 1;
		}
	return n;
}

/* \xNN of a user id (new) */
static char *unescape(const char *s)
{
	char *out = wmalloc(strlen(s) + 1), *o = out;

	while (*s) {
		if (s[0] == '\\' && s[1] == 'x' && s[2] && s[3]) {
			char hex[3] = { s[2], s[3], 0 };

			*o++ = (char)strtol(hex, NULL, 16);
			s += 4;
		} else {
			*o++ = *s++;
		}
	}
	*o = 0;
	return out;
}

static void editListed(int status, const char *output, void *data)
{
	Finding *f = data;
	char *copy = wstrdup(output), *save = NULL, *line;
	int names = 0, photos = 0, subs = 0, at = -1;
	int photo = f->match[0] == '#' ? atoi(f->match + 1) : 0;

	(void)status;
	for (line = strtok_r(copy, "\n", &save); line && at < 0; line = strtok_r(NULL, "\n", &save)) {
		char *fl[12];
		int n = splitColons(line, fl, 12);

		if (f->subkey && (strcmp(fl[0], "sub") == 0 || strcmp(fl[0], "ssb") == 0)) {
			subs++;
			if (n > 4 && strcmp(fl[4], f->match) == 0)
				at = subs;
		} else if (!f->subkey && (strcmp(fl[0], "uid") == 0 || strcmp(fl[0], "uat") == 0)) {
			names++;
			if (strcmp(fl[0], "uat") == 0) {
				if (++photos == photo)
					at = names;
			} else if (!photo && n > 9) {
				char *text = unescape(fl[9]);

				if (strcmp(text, f->match) == 0)
					at = names;
				wfree(text);
			}
		}
	}
	wfree(copy);
	if (at < 0)
		gui_error(f->title, _("GnuPG no longer has it: the key changed meanwhile."));
	else
		f->found(at, f->data);
	wfree(f->match);
	wfree(f->title);
	wfree(f);
}

/* the number gpg's edit gives a name (match its text, or "#N" the Nth photo) or a subkey (its id) */
static void findIndex(const char *title, const char *fpr, const char *match, Bool subkey, IndexFound *found, void *data)
{
	const char *argv[] = { "gpg", "--no-tty", "--with-colons", "--command-fd", "0", "--edit-key", fpr, NULL };
	Finding *f = wmalloc(sizeof(Finding));

	f->match = wstrdup(match);
	f->subkey = subkey;
	f->found = found;
	f->data = data;
	f->title = wstrdup(title);
	if (!tool_run(argv, "quit\n", NULL, editListed, f)) {
		gui_error(title, _("GnuPG could not be started: is it installed?"));
		wfree(f->match);
		wfree(f->title);
		wfree(f);
	}
}

/* --- the listing ---------------------------------------------------------------------------------- */

static const char *algoName(int algo, const char *curve)
{
	switch (algo) {
	case 1:
	case 2:
	case 3:
		return "RSA";
	case 16:
	case 20:
		return "ElGamal";
	case 17:
		return "DSA";
	case 18:
		return curve && *curve ? curve : "ECDH";
	case 19:
		return curve && *curve ? curve : "ECDSA";
	case 22:
		return curve && *curve ? curve : "EdDSA";
	}
	return _("Unknown");
}

static const char *dateOf(long when)
{
	static char buf[4][16];
	static int which;
	time_t t = (time_t)when;
	struct tm tm;

	if (when <= 0)
		return _("Never");
	which = (which + 1) % 4;
	localtime_r(&t, &tm);
	strftime(buf[which], sizeof(buf[which]), "%Y-%m-%d", &tm);
	return buf[which];
}

static PKey *findIn(WMArray *keys, const char *fpr)
{
	int i;

	for (i = 0; keys && fpr && i < (int)WMGetArrayItemCount(keys); i++) {
		PKey *k = WMGetFromArray(keys, i);

		if (k->fpr && strcmp(k->fpr, fpr) == 0)
			return k;
	}
	return NULL;
}

static PKey *findKey(Page *p, const char *fpr)
{
	return findIn(p->keys, fpr);
}

/* the keys of a listing put in the page; secret: a listing of the person's own, marking them */
static void readListing(Page *p, const char *output, Bool secret)
{
	char *copy = wstrdup(output), *save = NULL, *line;
	PKey *k = NULL;
	Sub *sub = NULL;
	Bool primaryFpr = False;

	for (line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *f[22];
		int n = splitColons(line, f, 22);

		if (n < 10)
			continue;
		if (strcmp(f[0], "pub") == 0 || strcmp(f[0], "sec") == 0 || strcmp(f[0], "crt") == 0 ||
		    strcmp(f[0], "crs") == 0) {
			k = NULL;
			sub = NULL;
			primaryFpr = True;
			if (secret)
				continue;	/* marked by its fingerprint, next */
			k = newKey();
			k->validity = f[1][0];
			k->length = atoi(f[2]);
			k->algo = atoi(f[3]);
			k->keyid = wstrdup(f[4]);
			k->created = atol(f[5]);
			k->expires = atol(f[6]);
			k->trust = n > 8 ? f[8][0] : 0;
			wfree(k->caps);
			k->caps = wstrdup(n > 11 ? f[11] : "");
			k->curve = wstrdup(n > 16 ? f[16] : "");
			k->issuer = n > 9 && p->kind == KIND_X509 && *f[9] ? unescape(f[9]) : NULL;
			k->secret = strcmp(f[0], "crs") == 0;
			WMAddToArray(p->reading, k);
		} else if (strcmp(f[0], "fpr") == 0) {
			if (primaryFpr) {
				primaryFpr = False;
				if (secret) {
					PKey *own = findIn(p->reading, f[9]);

					if (own)
						own->secret = True;
				} else if (k) {
					k->fpr = wstrdup(f[9]);
				}
			} else if (sub && sub->fpr == NULL) {
				sub->fpr = wstrdup(f[9]);
			}
		} else if (strcmp(f[0], "grp") == 0 && k && k->grip == NULL) {
			k->grip = wstrdup(f[9]);
		} else if ((strcmp(f[0], "uid") == 0 || strcmp(f[0], "uat") == 0) && k) {
			Uid *u = wmalloc(sizeof(Uid));

			u->photo = strcmp(f[0], "uat") == 0;
			u->text = u->photo ? wstrdup(_("Photo ID")) : unescape(f[9]);
			u->validity = f[1][0];
			u->hash = wstrdup(n > 7 ? f[7] : "");
			WMAddToArray(k->uids, u);
		} else if ((strcmp(f[0], "sub") == 0 || strcmp(f[0], "ssb") == 0) && k) {
			sub = wmalloc(sizeof(Sub));
			sub->validity = f[1][0];
			sub->length = atoi(f[2]);
			sub->algo = atoi(f[3]);
			sub->keyid = wstrdup(f[4]);
			sub->created = atol(f[5]);
			sub->expires = atol(f[6]);
			sub->caps = wstrdup(n > 11 ? f[11] : "");
			sub->curve = wstrdup(n > 16 ? f[16] : "");
			WMAddToArray(k->subs, sub);
		}
	}
	wfree(copy);
}

/* the system's authorities: trust list's blocks (a URI, then its fields) */
static void readTrust(Page *p, const char *output)
{
	char *copy = wstrdup(output), *save = NULL, *line;
	PKey *k = NULL;

	for (line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *value;

		if (strncmp(line, "pkcs11:", 7) == 0) {
			k = newKey();
			k->uri = wstrdup(line);
			k->fpr = wstrdup(line);
			k->keyid = wstrdup("");
			WMAddToArray(p->reading, k);
			continue;
		}
		while (*line == ' ')
			line++;
		if (k == NULL || (value = strstr(line, ": ")) == NULL)
			continue;
		*value = 0;
		value += 2;
		if (strcmp(line, "label") == 0) {
			Uid *u = wmalloc(sizeof(Uid));

			u->text = wstrdup(value);
			u->hash = wstrdup("");
			WMAddToArray(k->uids, u);
		} else if (strcmp(line, "trust") == 0) {
			k->validity = strcmp(value, "anchor") == 0 ? 'u' : strcmp(value, "distrusted") == 0 ? 'r' : 'f';
		}
	}
	wfree(copy);
}

static void showKeys(Page *p);
static void panelsRefresh(void);

/* the listing read whole: it takes the place of the keys shown */
static void listed(Page *p)
{
	WMArray *old = p->keys;

	p->keys = p->reading;
	p->reading = NULL;
	p->asking = False;
	WMEmptyArray(p->shown);
	showKeys(p);
	if (old)
		WMFreeArray(old);
	panelsRefresh();
}

static void secretListed(int status, const char *output, void *data)
{
	Page *p = data;

	if (status == 0)
		readListing(p, output, True);
	listed(p);
}

static void publicListed(int status, const char *output, void *data)
{
	Page *p = data;

	if (p->reading)
		WMFreeArray(p->reading);
	p->reading = WMCreateArrayWithDestructor(16, freeKey);
	if (status != 0) {
		/* GnuPG without its folder yet, no trust store: nothing, nothing wrong */
		listed(p);
		return;
	}
	if (p->kind == KIND_TRUST) {
		readTrust(p, output);
		listed(p);
		return;
	}
	readListing(p, output, False);
	gpg(p, p->place.name, NULL, secretListed, p, "--with-colons", "--fixed-list-mode", "--list-secret-keys", NULL);
}

static void pgpRefresh(Page *p)
{
	if (p->asking) {
		p->again = True;
		return;
	}
	p->asking = True;
	if (p->kind == KIND_TRUST) {
		const char *argv[] = { "trust", "list", "--filter=ca-anchors", NULL };

		if (!tool_run(argv, NULL, NULL, publicListed, p))
			p->asking = False;
		return;
	}
	gpg(p, p->place.name, NULL, publicListed, p, "--with-colons",
	    p->kind == KIND_X509 ? "--with-keygrip" : "--fixed-list-mode", "--list-keys", NULL);
}

/* --- the places' rows ---------------------------------------------------------------------------- */

static const char *const pgpFilters[] = { N_("Show personal"), N_("Show trusted"), N_("Show any"), NULL };
enum { FILTER_PERSONAL, FILTER_TRUSTED, FILTER_ANY };

static const char *nameOf(PKey *k)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(k->uids); i++) {
		Uid *u = WMGetFromArray(k->uids, i);

		if (!u->photo)
			return u->text;
	}
	return k->keyid;
}

static Bool trusted(PKey *k)
{
	return k->secret || k->validity == 'f' || k->validity == 'u' || k->trust == 'f' || k->trust == 'u' || k->trust == 'm';
}

static Bool kept(Page *p, PKey *k)
{
	if (p->kind != KIND_PGP || p->place.filter == FILTER_ANY)
		return True;
	if (p->place.filter == FILTER_PERSONAL)
		return k->secret;
	return trusted(k);
}

static void showKeys(Page *p)
{
	view_changed(&p->place);
	if (p->again && !p->asking) {
		p->again = False;
		pgpRefresh(p);
	}
}

static int keysCount(Place *place)
{
	Page *p = (Page *)place;
	int i;

	/* the rows as the filter says now */
	WMEmptyArray(p->shown);
	WMEmptyArray(p->texts);
	for (i = 0; p->keys && i < (int)WMGetArrayItemCount(p->keys); i++)
		if (kept(p, WMGetFromArray(p->keys, i)))
			WMAddToArray(p->shown, WMGetFromArray(p->keys, i));
	return (int)WMGetArrayItemCount(p->shown);
}

static const char *keep(WMArray *texts, char *text)
{
	WMAddToArray(texts, text);
	return text;
}

/* a user id's name, address and comment, apart: "Name (comment) <mail>" (new; NULL: none) */
static void splitUid(const char *uid, char **name, char **mail, char **comment)
{
	const char *lt = strrchr(uid, '<'), *gt = lt ? strchr(lt, '>') : NULL;
	const char *end = lt && gt ? lt : uid + strlen(uid), *open, *close;

	while (end > uid && end[-1] == ' ')
		end--;
	*mail = lt && gt ? wstrndup(lt + 1, (size_t)(gt - lt - 1)) : NULL;
	open = memchr(uid, '(', (size_t)(end - uid));
	close = open ? memchr(open, ')', (size_t)(end - open)) : NULL;
	if (comment)
		*comment = open && close ? wstrndup(open + 1, (size_t)(close - open - 1)) : NULL;
	if (open && close) {
		end = open;
		while (end > uid && end[-1] == ' ')
			end--;
	}
	*name = wstrndup(uid, (size_t)(end - uid));
}

static const char *stateOf(PKey *k)
{
	return k->validity == 'r' ? _("Revoked") : k->validity == 'e' ? _("Expired") :
	       strchr(k->caps, 'D') ? _("Disabled") : NULL;
}

static void keysRow(Place *place, int i, Row *out)
{
	Page *p = (Page *)place;
	PKey *k = WMGetFromArray(p->shown, i);
	char *name, *mail;

	if (k == NULL)
		return;
	if (p->kind == KIND_X509) {
		out->icon = "application-certificate";
		out->title = nameOf(k);
		out->subtitle = k->issuer ? keep(p->texts, wstrprintf(_("Issued by %s"), k->issuer)) : NULL;
		out->description = stateOf(k) ? stateOf(k) : k->secret ? _("Personal certificate") : _("Certificate");
		return;
	}
	if (p->kind == KIND_TRUST) {
		out->icon = "application-certificate";
		out->title = nameOf(k);
		out->description = k->validity == 'r' ? _("Distrusted") : _("Certificate authority");
		return;
	}
	splitUid(nameOf(k), &name, &mail, NULL);
	out->icon = k->secret ? "security-high" : "avatar-default";
	out->title = keep(p->texts, name);
	out->subtitle = mail ? keep(p->texts, mail) : k->keyid;
	out->description = stateOf(k) ? stateOf(k) : k->secret ? _("Personal PGP key") : _("PGP key");
}

/* --- an expiry: never, or a day ------------------------------------------------------------------- */

typedef struct {
	WMButton *never;
	WMTextField *date;
} Expiry;

static void expiryFields(Form *f, Expiry *x, long current, Bool never)
{
	char today[16];
	time_t t = current > 0 ? (time_t)current : time(NULL) + 365L * 86400;
	struct tm tm;

	localtime_r(&t, &tm);
	strftime(today, sizeof(today), "%Y-%m-%d", &tm);
	x->never = form_check(f, _("Never expires"), never);
	x->date = form_text(f, _("Expiration date:"), today, False);
	WMSetTextFieldPlaceholder(x->date, _("YYYY-MM-DD"));
}

/* what gpg is given: "never" or the day (new); NULL when the day is not one to come */
static char *expiryValue(Expiry *x, const char *title)
{
	char *date;
	struct tm tm;

	if (WMGetButtonSelected(x->never))
		return wstrdup("never");
	date = form_value(x->date);
	memset(&tm, 0, sizeof(tm));
	if (strptime(date, "%Y-%m-%d", &tm) == NULL || mktime(&tm) <= time(NULL)) {
		gui_error(title, _("The expiration date must be a day to come (YYYY-MM-DD)."));
		wfree(date);
		return NULL;
	}
	return date;
}

/* --- a new key ------------------------------------------------------------------------------------- */

static const char *const genTypes[] = { N_("RSA"), N_("DSA ElGamal"), N_("DSA (sign only)"), N_("RSA (sign only)"),
					N_("ECC (Ed25519 and Curve25519)"), NULL };
enum { GEN_RSA, GEN_DSA_ELGAMAL, GEN_DSA, GEN_RSA_SIGN, GEN_ECC };
static const char *const strengths[] = { "1024", "2048", "3072", "4096", NULL };

typedef struct {
	WMTextField *name, *email, *comment;
	WMPopUpButton *type, *strength;
	Expiry expiry;
	char *uid, *expire;
	int kind, bits;
	WMTextField *pass, *again;
} Making;

static void freeMaking(Making *m)
{
	wfree(m->uid);
	wfree(m->expire);
	wfree(m);
}

static void subkeyMade(int status, const char *output, void *data)
{
	(void)data;
	if (status != 0)
		sayWhy(_("New PGP Key"), output);
}

/* the primary made: the subkey that encrypts added, as its kind says */
static void primaryMade(int status, const char *output, void *data)
{
	Making *m = data;
	const char *at = strstr(output, "KEY_CREATED ");
	char fpr[64] = "", algo[16];

	if (status != 0 || at == NULL || sscanf(at, "KEY_CREATED %*s %63s", fpr) != 1) {
		sayWhy(_("New PGP Key"), output);
	} else if (m->kind == GEN_RSA || m->kind == GEN_DSA_ELGAMAL || m->kind == GEN_ECC) {
		Edit *e = editNew(_("New PGP Key"), m->uid, subkeyMade, NULL);

		if (m->kind == GEN_ECC)
			snprintf(algo, sizeof(algo), "cv25519");
		else
			snprintf(algo, sizeof(algo), "%s%d", m->kind == GEN_RSA ? "rsa" : "elg", m->bits);
		editRun(e, "--quick-add-key", fpr, algo, "encr", m->expire, NULL);
	}
	freeMaking(m);
}

static void passAnswered(Form *f, Bool ok, void *data)
{
	Making *m = data;
	char *pass = form_value(m->pass), *again = form_value(m->again), algo[16];
	Edit *e;

	(void)f;
	if (!ok) {
		freeMaking(m);
	} else if (strcmp(pass, again) != 0) {
		gui_error(_("New PGP Key"), _("The passwords don't match"));
		freeMaking(m);
	} else {
		e = editNew(_("New PGP Key"), m->uid, primaryMade, m);
		editPassphrase(e, pass);
		editPassphrase(e, pass);	/* the subkey's, when gpg asks again */
		if (m->kind == GEN_ECC)
			snprintf(algo, sizeof(algo), "ed25519");
		else
			snprintf(algo, sizeof(algo), "%s%d", m->kind == GEN_RSA || m->kind == GEN_RSA_SIGN ? "rsa" : "dsa", m->bits);
		editRun(e, "--quick-gen-key", m->uid, algo, "cert,sign", m->expire, NULL);
	}
	memset(pass, 0, strlen(pass));
	memset(again, 0, strlen(again));
	wfree(pass);
	wfree(again);
}

static char *uidOf(const char *name, const char *email, const char *comment)
{
	if (*comment)
		return *email ? wstrprintf("%s (%s) <%s>", name, comment, email) : wstrprintf("%s (%s)", name, comment);
	return *email ? wstrprintf("%s <%s>", name, email) : wstrdup(name);
}

static void makeAnswered(Form *f, Bool ok, void *data)
{
	Making *m = data;
	char *name = form_value(m->name), *email = form_value(m->email), *comment = form_value(m->comment);
	int s = WMGetPopUpButtonSelectedItem(m->strength);
	Form *ask;

	(void)f;
	m->kind = WMGetPopUpButtonSelectedItem(m->type);
	m->bits = s >= 0 ? atoi(strengths[s]) : 2048;
	if ((m->kind == GEN_DSA || m->kind == GEN_DSA_ELGAMAL) && m->bits > 3072)
		m->bits = 3072;	/* DSA's longest */
	if (!ok) {
		freeMaking(m);
	} else if (strlen(name) < 5) {
		gui_error(_("New PGP Key"), _("Name must be at least 5 characters long."));
		freeMaking(m);
	} else if ((m->expire = expiryValue(&m->expiry, _("New PGP Key"))) == NULL) {
		freeMaking(m);
	} else {
		m->uid = uidOf(name, email, comment);
		ask = form_new(_("Passphrase for New PGP Key"), _("Enter the passphrase for your new key twice."));
		m->pass = form_text(ask, _("Passphrase:"), "", True);
		m->again = form_text(ask, _("Confirm:"), "", True);
		form_show(ask, _("Create"), passAnswered, m);
	}
	wfree(name);
	wfree(email);
	wfree(comment);
}

void pgp_new(void)
{
	Making *m = wmalloc(sizeof(Making));
	Form *f = form_new(_("New PGP key"), _("A PGP key allows you to encrypt email or files to other people."));
	const char *types[8];
	int i;

	for (i = 0; genTypes[i]; i++)
		types[i] = _(genTypes[i]);
	types[i] = NULL;
	m->name = form_text(f, _("Full Name:"), "", False);
	m->email = form_text(f, _("Email Address:"), "", False);
	m->comment = form_text(f, _("Comment:"), "", False);
	m->type = form_choice(f, _("Encryption Type:"), types, GEN_RSA);
	m->strength = form_choice(f, _("Key Strength (bits):"), strengths, 1);
	expiryFields(f, &m->expiry, 0, True);
	form_show(f, _("Create"), makeAnswered, m);
}

/* --- signing a key, or one of its names ----------------------------------------------------------- */

static int ownKeys(WMArray *out)
{
	int i;

	for (i = 0; pgp.keys && i < (int)WMGetArrayItemCount(pgp.keys); i++) {
		PKey *k = WMGetFromArray(pgp.keys, i);

		if (k->secret && k->validity != 'r' && k->validity != 'e' && strchr(k->caps, 'S'))
			WMAddToArray(out, k);
	}
	return (int)WMGetArrayItemCount(out);
}

typedef struct {
	char *fpr, *uid, *name;	/* uid NULL: all its names */
	WMPopUpButton *checked, *signer;
	WMButton *local, *revocable;
	WMArray *signers;	/* char*: the fingerprints offered */
} Signing;

static void freeSigning(Signing *s)
{
	wfree(s->fpr);
	wfree(s->uid);
	wfree(s->name);
	WMFreeArray(s->signers);
	wfree(s);
}

static void signWith(int index, void *data)
{
	Signing *s = data;
	int who = s->signer ? WMGetPopUpButtonSelectedItem(s->signer) : 0;
	Bool local = WMGetButtonSelected(s->local), revocable = WMGetButtonSelected(s->revocable);
	const char *command = local ? (revocable ? "lsign" : "nrlsign") : (revocable ? "sign" : "nrsign");
	char level[16], select[16];
	Edit *e = editNew(_("Sign Key"), NULL, NULL, NULL);

	snprintf(level, sizeof(level), "%d", WMGetPopUpButtonSelectedItem(s->checked) + 1);
	if (index > 0) {
		snprintf(select, sizeof(select), "uid %d", index);
		step(e, "keyedit.prompt", select);
	}
	step(e, "keyedit.prompt", command);
	step(e, "sign_uid.class", level);
	step(e, "keyedit.prompt", "save");
	editRun(e, "--ask-cert-level", "--local-user", (char *)WMGetFromArray(s->signers, who >= 0 ? who : 0), "--edit-key",
		s->fpr, NULL);
	freeSigning(s);
}

static void signAnswered(Form *f, Bool ok, void *data)
{
	Signing *s = data;

	(void)f;
	if (!ok)
		freeSigning(s);
	else if (s->uid)
		findIndex(_("Sign Key"), s->fpr, s->uid, False, signWith, s);
	else
		signWith(0, s);
}

static void signDialog(PKey *k, const char *uid)
{
	WMArray *own = WMCreateArray(4);
	Signing *s;
	Form *f;
	char *text;
	const char *checked[4], **names;
	int i, n = ownKeys(own);

	if (n == 0) {
		gui_error(_("No keys usable for signing"),
			  _("You have no personal PGP keys that can be used to indicate your trust of this key."));
		WMFreeArray(own);
		return;
	}
	s = wmalloc(sizeof(Signing));
	s->fpr = wstrdup(k->fpr);
	s->uid = uid ? wstrdup(uid) : NULL;
	s->signers = WMCreateArrayWithDestructor(4, wfree);
	text = wstrprintf(_("By signing you indicate your trust that this key belongs to:\n%s\n\n"
			    "Not at all: you believe the key is owned by the person who claims to own it, but you could "
			    "not or did not verify this to be a fact.\nCasually: you have done a casual verification "
			    "(you read the key fingerprint to the owner over the phone).\nVery carefully: you are "
			    "absolutely sure that this key is genuine (a hard to forge photo identification, the email "
			    "address checked)."), uid ? uid : nameOf(k));
	f = form_new(_("Sign Key"), text);
	wfree(text);
	checked[0] = _("Not at all");
	checked[1] = _("Casually");
	checked[2] = _("Very Carefully");
	checked[3] = NULL;
	s->checked = form_choice(f, _("How carefully have you checked this key?"), checked, 0);
	s->local = form_check(f, _("Others may not see this signature"), False);
	s->revocable = form_check(f, _("I can revoke this signature at a later date"), True);
	names = wmalloc(sizeof(char *) * ((size_t)n + 1));
	for (i = 0; i < n; i++) {
		PKey *own1 = WMGetFromArray(own, i);

		names[i] = nameOf(own1);
		WMAddToArray(s->signers, wstrdup(own1->fpr));
	}
	names[n] = NULL;
	s->signer = n > 1 ? form_choice(f, _("Signer:"), names, 0) : NULL;
	wfree(names);
	WMFreeArray(own);
	form_show(f, _("Sign"), signAnswered, s);
}

/* --- revoking a key or a subkey ---------------------------------------------------------------------- */

typedef struct {
	char *fpr, *subkey, *name;	/* subkey NULL: the whole key */
	WMPopUpButton *reason;
	WMTextField *description;
} Revoking;

static void freeRevoking(Revoking *r)
{
	wfree(r->fpr);
	wfree(r->subkey);
	wfree(r->name);
	wfree(r);
}

static void revokeWith(int index, void *data)
{
	Revoking *r = data;
	char code[16], select[16], *description = form_value(r->description), *save = NULL, *line;
	Edit *e = editNew(_("Revoke Key"), r->name, NULL, NULL);

	snprintf(code, sizeof(code), "%d", WMGetPopUpButtonSelectedItem(r->reason));
	if (index > 0) {
		snprintf(select, sizeof(select), "key %d", index);
		step(e, "keyedit.prompt", select);
	}
	step(e, "keyedit.prompt", "revkey");
	step(e, "ask_revocation_reason.code", code);
	for (line = strtok_r(description, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
		if (*line)
			step(e, "ask_revocation_reason.text", line);
	step(e, "ask_revocation_reason.text", "");
	step(e, "keyedit.prompt", "save");
	editRun(e, "--edit-key", r->fpr, NULL);
	wfree(description);
	freeRevoking(r);
}

static void revokeAnswered(Form *f, Bool ok, void *data)
{
	Revoking *r = data;

	(void)f;
	if (!ok)
		freeRevoking(r);
	else if (r->subkey)
		findIndex(_("Revoke Key"), r->fpr, r->subkey, True, revokeWith, r);
	else
		revokeWith(0, r);
}

static void revokeDialog(PKey *k, Sub *sub)
{
	Revoking *r = wmalloc(sizeof(Revoking));
	char *title = wstrprintf(_("Revoke: %s"), sub ? sub->keyid : nameOf(k));
	const char *reasons[5];
	Form *f = form_new(title, sub ? _("The subkey is revoked for good: it should no longer be used.") :
				  _("The key is revoked for good: it should no longer be used. Publish it afterwards so "
				    "that the others know."));

	r->fpr = wstrdup(k->fpr);
	r->subkey = sub ? wstrdup(sub->keyid) : NULL;
	r->name = wstrdup(nameOf(k));
	reasons[0] = _("No reason");
	reasons[1] = _("Compromised");
	reasons[2] = _("Superseded");
	reasons[3] = _("Not Used");
	reasons[4] = NULL;
	r->reason = form_choice(f, _("Reason:"), reasons, 0);
	r->description = form_text(f, _("Description:"), "", False);
	WMSetTextFieldPlaceholder(r->description, _("Optional description of revocation"));
	form_show(f, _("Revoke"), revokeAnswered, r);
	wfree(title);
}

/* --- the expiry of a key or of a subkey ---------------------------------------------------------- */

typedef struct {
	char *fpr, *subfpr, *name;
	Expiry expiry;
} Expiring;

static void expiryAnswered(Form *f, Bool ok, void *data)
{
	Expiring *x = data;
	char *when;

	(void)f;
	if (ok && (when = expiryValue(&x->expiry, _("Change Expiry Date"))) != NULL) {
		Edit *e = editNew(_("Change Expiry Date"), x->name, NULL, NULL);

		if (x->subfpr)
			editRun(e, "--quick-set-expire", x->fpr, when, x->subfpr, NULL);
		else
			editRun(e, "--quick-set-expire", x->fpr, when, NULL);
		wfree(when);
	}
	wfree(x->fpr);
	wfree(x->subfpr);
	wfree(x->name);
	wfree(x);
}

static void expiryDialog(PKey *k, Sub *sub)
{
	Expiring *x = wmalloc(sizeof(Expiring));
	long expires = sub ? sub->expires : k->expires;
	Form *f = form_new(_("Change Expiry Date"), sub ? sub->keyid : nameOf(k));

	x->fpr = wstrdup(k->fpr);
	x->subfpr = sub && sub->fpr ? wstrdup(sub->fpr) : NULL;
	x->name = wstrdup(nameOf(k));
	expiryFields(f, &x->expiry, expires, expires <= 0);
	form_show(f, _("Change"), expiryAnswered, x);
}

/* --- a name, a subkey, a photo added ---------------------------------------------------------------- */

typedef struct {
	char *fpr, *name;
	WMTextField *full, *email, *comment;
	WMPopUpButton *type, *usage, *length;
	Expiry expiry;
} Adding;

static void freeAdding(Adding *a)
{
	wfree(a->fpr);
	wfree(a->name);
	wfree(a);
}

static void uidAnswered(Form *f, Bool ok, void *data)
{
	Adding *a = data;
	char *name = form_value(a->full), *email = form_value(a->email), *comment = form_value(a->comment), *uid;

	(void)f;
	if (ok && strlen(name) < 5) {
		gui_error(_("Add User ID"), _("Must be at least 5 characters long"));
	} else if (ok) {
		Edit *e = editNew(_("Add User ID"), a->name, NULL, NULL);

		uid = uidOf(name, email, comment);
		editRun(e, "--quick-add-uid", a->fpr, uid, NULL);
		wfree(uid);
	}
	wfree(name);
	wfree(email);
	wfree(comment);
	freeAdding(a);
}

static void addUidDialog(PKey *k)
{
	Adding *a = wmalloc(sizeof(Adding));
	Form *f = form_new(_("Add User ID"), _("Create the new user ID"));

	a->fpr = wstrdup(k->fpr);
	a->name = wstrdup(nameOf(k));
	a->full = form_text(f, _("Full Name:"), "", False);
	WMSetTextFieldPlaceholder(a->full, _("Must be at least 5 characters long"));
	a->email = form_text(f, _("Email Address:"), "", False);
	WMSetTextFieldPlaceholder(a->email, _("Optional email address"));
	a->comment = form_text(f, _("Key Comment:"), "", False);
	WMSetTextFieldPlaceholder(a->comment, _("Optional comment describing key"));
	form_show(f, _("Add"), uidAnswered, a);
}

static const char *const subTypes[] = { N_("DSA (sign only)"), N_("ElGamal (encrypt only)"), N_("RSA"),
					N_("Ed25519 (sign only)"), N_("Curve25519 (encrypt only)"), NULL };
enum { SUB_DSA, SUB_ELGAMAL, SUB_RSA, SUB_ED25519, SUB_CV25519 };

static void subkeyAnswered(Form *f, Bool ok, void *data)
{
	static const char *const usages[] = { "default", "sign", "encr" };
	Adding *a = data;
	int type = WMGetPopUpButtonSelectedItem(a->type), usage = WMGetPopUpButtonSelectedItem(a->usage);
	int l = WMGetPopUpButtonSelectedItem(a->length), bits = l >= 0 ? atoi(strengths[l]) : 2048;
	char algo[16], *when;

	(void)f;
	if (ok && (when = expiryValue(&a->expiry, _("Add Subkey"))) != NULL) {
		Edit *e = editNew(_("Add Subkey"), a->name, NULL, NULL);
		const char *use = "default";

		switch (type) {
		case SUB_DSA:
			snprintf(algo, sizeof(algo), "dsa%d", bits > 3072 ? 3072 : bits);
			use = "sign";
			break;
		case SUB_ELGAMAL:
			snprintf(algo, sizeof(algo), "elg%d", bits);
			use = "encr";
			break;
		case SUB_ED25519:
			snprintf(algo, sizeof(algo), "ed25519");
			use = "sign";
			break;
		case SUB_CV25519:
			snprintf(algo, sizeof(algo), "cv25519");
			use = "encr";
			break;
		default:
			snprintf(algo, sizeof(algo), "rsa%d", bits);
			use = usage >= 0 && usage < 3 ? usages[usage] : "default";
			break;
		}
		editRun(e, "--quick-add-key", a->fpr, algo, use, when, NULL);
		wfree(when);
	}
	freeAdding(a);
}

static void addSubkeyDialog(PKey *k)
{
	Adding *a = wmalloc(sizeof(Adding));
	Form *f = form_new(_("Add Subkey"), _("Generate a new subkey"));
	const char *types[8], *uses[4];
	int i;

	a->fpr = wstrdup(k->fpr);
	a->name = wstrdup(nameOf(k));
	for (i = 0; subTypes[i]; i++)
		types[i] = _(subTypes[i]);
	types[i] = NULL;
	uses[0] = _("All Usages");
	uses[1] = _("Sign Only");
	uses[2] = _("Encrypt Only");
	uses[3] = NULL;
	a->type = form_choice(f, _("Key Type:"), types, SUB_RSA);
	a->usage = form_choice(f, _("Key Usage (RSA):"), uses, 0);
	a->length = form_choice(f, _("Key Length:"), strengths, 1);
	expiryFields(f, &a->expiry, 0, True);
	form_show(f, _("Generate"), subkeyAnswered, a);
}

static void addPhoto(PKey *k)
{
	char *path = gui_open_file(_("Add Photo ID"), NULL);
	Edit *e;

	if (path == NULL)
		return;
	e = editNew(_("Add Photo ID"), nameOf(k), NULL, NULL);
	step(e, "keyedit.prompt", "addphoto");
	step(e, "photoid.jpeg.add", path);
	step(e, "keyedit.prompt", "save");
	editRun(e, "--edit-key", k->fpr, NULL);
	wfree(path);
}

/* --- a name deleted, made primary; a subkey deleted ------------------------------------------------- */

typedef struct {
	char *fpr, *what, *name;	/* what: the name, "#N" a photo, a subkey's id */
	Bool subkey;
} Removing;

static void freeRemoving(Removing *r)
{
	wfree(r->fpr);
	wfree(r->what);
	wfree(r->name);
	wfree(r);
}

static void removeWith(int index, void *data)
{
	Removing *r = data;
	char select[16];
	Edit *e = editNew(_("Delete"), r->name, NULL, NULL);

	snprintf(select, sizeof(select), "%s %d", r->subkey ? "key" : "uid", index);
	step(e, "keyedit.prompt", select);
	step(e, "keyedit.prompt", r->subkey ? "delkey" : "deluid");
	step(e, "keyedit.prompt", "save");
	editRun(e, "--edit-key", r->fpr, NULL);
	freeRemoving(r);
}

static void removeAnswered(WMAlertPanel *panel, int result, void *data)
{
	Removing *r = data;

	(void)panel;
	if (result == WAPRDefault)
		findIndex(_("Delete"), r->fpr, r->what, r->subkey, removeWith, r);
	else
		freeRemoving(r);
}

static void removePart(PKey *k, const char *what, const char *shown, Bool subkey)
{
	Removing *r = wmalloc(sizeof(Removing));
	char *text = subkey ? wstrprintf(_("Are you sure you want to permanently delete subkey %s?"), shown) :
		     wstrprintf(_("Are you sure you want to permanently delete the \"%s\" user ID?"), shown);

	r->fpr = wstrdup(k->fpr);
	r->what = wstrdup(what);
	r->name = wstrdup(nameOf(k));
	r->subkey = subkey;
	WMShowAlertPanel(app.scr, app.win, _("Delete"), text, _("Delete"), _("Cancel"), NULL, removeAnswered, r);
	wfree(text);
}

static void makePrimary(PKey *k, const char *uid)
{
	Edit *e = editNew(_("Make Primary"), nameOf(k), NULL, NULL);

	editRun(e, "--quick-set-primary-uid", k->fpr, uid, NULL);
}

/* --- trust ------------------------------------------------------------------------------------------- */

/* gpg's owner trust as the list shows it: Unknown, Never, Marginal, Full, Ultimate */
static int trustIndex(char t)
{
	switch (t) {
	case 'n':
		return 1;
	case 'm':
		return 2;
	case 'f':
		return 3;
	case 'u':
		return 4;
	}
	return 0;
}

static void setOwnerTrust(const char *fpr, int index)
{
	char *line = wstrprintf("%s:%d:\n", fpr, index + 2);

	gpgWithInput(&pgp, _("Owner trust"), line, doneThenRefresh, &pgp, "--import-ownertrust", NULL);
	wfree(line);
}

/* --- passphrase, export, delete -------------------------------------------------------------------- */

typedef struct {
	char *fpr;
	WMTextField *pass, *again;
} Passwd;

static void passwdAnswered(Form *f, Bool ok, void *data)
{
	Passwd *c = data;
	char *pass = form_value(c->pass), *again = form_value(c->again);

	(void)f;
	if (ok && strcmp(pass, again) != 0) {
		gui_error(_("Change Passphrase"), _("The passwords don't match"));
	} else if (ok) {
		/* the current one asked by gpg (or not, when its agent has it); then the new */
		PKey *k = findKey(&pgp, c->fpr);
		Edit *e = editNew(_("Change Passphrase"), k ? nameOf(k) : NULL, NULL, NULL);

		e->askFirst = True;	/* gpg asks the current first: the person gives it */
		editPassphrase(e, pass);
		editRun(e, "--passwd", c->fpr, NULL);
	}
	memset(pass, 0, strlen(pass));
	memset(again, 0, strlen(again));
	wfree(pass);
	wfree(again);
	wfree(c->fpr);
	wfree(c);
}

static void passphraseDialog(PKey *k)
{
	Passwd *c = wmalloc(sizeof(Passwd));
	Form *f = form_new(_("Change Passphrase"), _("Enter new passphrase"));

	c->fpr = wstrdup(k->fpr);
	c->pass = form_text(f, _("New Passphrase:"), "", True);
	c->again = form_text(f, _("Confirm Passphrase:"), "", True);
	form_show(f, _("Change"), passwdAnswered, c);
}

static void secretExported(int status, const char *output, void *data)
{
	char *path = data;

	chmod(path, 0600);
	if (status != 0) {
		unlink(path);
		sayWhy(_("Export"), output);
	}
	wfree(path);
}

static void exportKey(Page *p, PKey *k, Bool secret)
{
	char *name = wstrprintf("%s%s.%s", k->keyid, secret ? "-secret" : "", p->kind == KIND_PGP ? "asc" : "pem");
	char *path = gui_save_file(secret ? _("Export Secret Key") : _("Export"), NULL, name);

	if (path && secret) {
		unlink(path);	/* written anew by gpg; then the person's alone */
		gpg(p, _("Export"), nameOf(k), secretExported, path, "--armor", "--output", path, "--export-secret-keys", k->fpr,
		    NULL);
		path = NULL;
	} else if (path && p->kind == KIND_TRUST) {
		const char *argv[] = { "trust", "extract", "--format=pem-bundle", NULL, NULL, NULL };
		char *filter = wstrprintf("--filter=%s", k->uri);

		argv[3] = filter;
		argv[4] = path;
		unlink(path);
		if (!tool_run(argv, NULL, NULL, doneThenRefresh, p))
			gui_error(_("Export"), _("p11-kit's trust could not be started"));
		wfree(filter);
	} else if (path) {
		gpg(p, _("Export"), NULL, NULL, NULL, "--armor", "--output", path, "--export", k->fpr, NULL);
	}
	wfree(name);
	wfree(path);
}

static void copied(int status, const char *output, void *data)
{
	const char *start = strstr(output, "-----BEGIN"), *end = start ? strstr(start, "-----END") : NULL;

	(void)data;
	if (status != 0 || end == NULL) {
		sayWhy(_("Copy"), output);
		return;
	}
	end = strstr(end + 8, "-----");
	if (end) {
		char *text = wstrndup(start, (size_t)(end + 5 - start));

		gui_copy(text);
		wfree(text);
	}
}

typedef struct {
	Page *page;
	char *fpr;
	Bool secret;
} Deleting;

static void deleteAnswered(WMAlertPanel *panel, int result, void *data)
{
	Deleting *d = data;

	(void)panel;
	if (result == WAPRDefault)
		gpg(d->page, _("Delete"), NULL, doneThenRefresh, d->page,
		    d->secret && d->page->kind == KIND_PGP ? "--delete-secret-and-public-key" : "--delete-keys", d->fpr, NULL);
	wfree(d->fpr);
	wfree(d);
}

static void deleteKey(Page *p, PKey *k)
{
	Deleting *d = wmalloc(sizeof(Deleting));
	char *text = k->secret ?
		     wstrprintf(_("\"%s\" is a private key. Deleted, what was encrypted to it can no longer be read: make "
				  "sure you have a backup."), nameOf(k)) :
		     wstrprintf(_("Are you sure you want to permanently delete \"%s\"?"), nameOf(k));

	d->page = p;
	d->fpr = wstrdup(k->fpr);
	d->secret = k->secret;
	WMShowAlertPanel(app.scr, app.win, _("Delete"), text, _("Delete"), _("Cancel"), NULL, deleteAnswered, d);
	wfree(text);
}

/* --- a key's panel -------------------------------------------------------------------------------- */

typedef struct {
	char *keyid, *name;
	char cls[8];
	Bool revocation;
} Sig;

typedef struct {
	Panel *panel;
	char *fpr;
	WMLabel *banner, *expires, *trustLabel;
	RowList *uids, *sigs, *photos, *subs;
	WMButton *onlyTrusted, *sigTrust, *sign, *revokeSig;
	WMLabel *signState;	/* whether the person signed it */
	WMPopUpButton *ownerTrust;
	WMArray *sigsOf;	/* WMArray* of Sig*, for each of the key's uids in order */
	WMArray *texts;
	WMMenuItem *enable;
	Bool secret, reading, loaded;
	char *photoPath;
} KeyPanel;

static WMArray *keyPanels;	/* KeyPanel*: those open, refreshed as the keys are */

static PKey *panelKey(KeyPanel *kp)
{
	return findKey(&pgp, kp->fpr);
}

static void freeSig(void *p)
{
	Sig *s = p;

	wfree(s->keyid);
	wfree(s->name);
	wfree(s);
}

static void freeSigList(void *p)
{
	WMFreeArray(p);
}

/* the uid shown in row i (the names, not the photos) */
static Uid *uidAt(PKey *k, int row, Bool photo, int *index)
{
	int i, n = 0;

	for (i = 0; k && i < (int)WMGetArrayItemCount(k->uids); i++) {
		Uid *u = WMGetFromArray(k->uids, i);

		if (u->photo == photo && n++ == row) {
			if (index)
				*index = i;
			return u;
		}
	}
	return NULL;
}

static int uidCount(PKey *k, Bool photo)
{
	int i, n = 0;

	for (i = 0; k && i < (int)WMGetArrayItemCount(k->uids); i++)
		if (((Uid *)WMGetFromArray(k->uids, i))->photo == photo)
			n++;
	return n;
}

static Bool ownKeyid(const char *keyid)
{
	int i;

	for (i = 0; pgp.keys && i < (int)WMGetArrayItemCount(pgp.keys); i++) {
		PKey *k = WMGetFromArray(pgp.keys, i);

		if (k->secret && k->keyid && strcmp(k->keyid, keyid) == 0)
			return True;
	}
	return False;
}

static PKey *keyOfKeyid(const char *keyid)
{
	int i;

	for (i = 0; pgp.keys && i < (int)WMGetArrayItemCount(pgp.keys); i++) {
		PKey *k = WMGetFromArray(pgp.keys, i);

		if (k->keyid && strcmp(k->keyid, keyid) == 0)
			return k;
	}
	return NULL;
}

/* the key signed (not revoked) by one of the person's own */
static Bool signedByMe(KeyPanel *kp, PKey *k)
{
	int i, j;

	for (i = 0; kp->sigsOf && i < (int)WMGetArrayItemCount(kp->sigsOf); i++) {
		WMArray *sigs = WMGetFromArray(kp->sigsOf, i);

		for (j = 0; j < (int)WMGetArrayItemCount(sigs); j++) {
			Sig *s = WMGetFromArray(sigs, j);

			if (!s->revocation && strcmp(s->keyid, k->keyid) != 0 && ownKeyid(s->keyid))
				return True;
		}
	}
	return False;
}

static void uidRow(void *data, int index, Row *out)
{
	KeyPanel *kp = data;
	PKey *k = panelKey(kp);
	Uid *u = uidAt(k, index, False, NULL);
	char *name, *mail;

	if (u == NULL)
		return;
	splitUid(u->text, &name, &mail, NULL);
	out->icon = "avatar-default";
	out->title = keep(kp->texts, name);
	out->subtitle = mail ? keep(kp->texts, mail) : NULL;
	out->description = u->validity == 'r' ? _("Revoked") : index == 0 ? _("Primary") : NULL;
}

enum { UID_PRIMARY, UID_SIGN, UID_DELETE };

static void uidChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = WMGetMenuItemRepresentedObject((WMMenuItem *)w);
	PKey *k = kp ? panelKey(kp) : NULL;
	Uid *u = k ? uidAt(k, rows_selected(kp->uids), False, NULL) : NULL;

	if (u == NULL)
		return;
	switch ((int)(intptr_t)data) {
	case UID_PRIMARY:
		makePrimary(k, u->text);
		break;
	case UID_SIGN:
		signDialog(k, u->text);
		break;
	case UID_DELETE:
		removePart(k, u->text, u->text, False);
		break;
	}
}

static void uidMenu(void *data, int index, WMMenu *m)
{
	KeyPanel *kp = data;
	PKey *k = panelKey(kp);
	WMMenuItem *item;

	if (k == NULL)
		return;
	if (k->secret && index > 0) {
		item = WMAddMenuItem(m, _("Make primary"), uidChosen, (void *)(intptr_t)UID_PRIMARY);
		WMSetMenuItemRepresentedObject(item, kp);
	}
	item = WMAddMenuItem(m, _("Sign"), uidChosen, (void *)(intptr_t)UID_SIGN);
	WMSetMenuItemRepresentedObject(item, kp);
	if (k->secret && uidCount(k, False) > 1) {
		item = WMAddMenuItem(m, _("Delete"), uidChosen, (void *)(intptr_t)UID_DELETE);
		WMSetMenuItemRepresentedObject(item, kp);
	}
}

/* the signatures of the name chosen, others' (only those of keys trusted when asked) */
static WMArray *shownSigs(KeyPanel *kp)
{
	static WMArray *shown;
	PKey *k = panelKey(kp);
	int at = -1, i, row = rows_selected(kp->uids);

	if (shown == NULL)
		shown = WMCreateArray(8);
	WMEmptyArray(shown);
	if (k == NULL || kp->sigsOf == NULL)
		return shown;
	if (uidAt(k, row >= 0 ? row : 0, False, &at) == NULL || at >= (int)WMGetArrayItemCount(kp->sigsOf))
		return shown;
	for (i = 0; i < (int)WMGetArrayItemCount(WMGetFromArray(kp->sigsOf, at)); i++) {
		Sig *s = WMGetFromArray(WMGetFromArray(kp->sigsOf, at), i);
		PKey *signer = keyOfKeyid(s->keyid);

		if (strcmp(s->keyid, k->keyid) == 0)
			continue;	/* its own */
		if (WMGetButtonSelected(kp->onlyTrusted) && (signer == NULL || !trusted(signer)))
			continue;
		WMAddToArray(shown, s);
	}
	return shown;
}

static void sigRow(void *data, int index, Row *out)
{
	KeyPanel *kp = data;
	Sig *s = WMGetFromArray(shownSigs(kp), index);

	if (s == NULL)
		return;
	out->title = *s->name ? s->name : s->keyid;
	out->subtitle = s->keyid;
	out->description = s->revocation ? _("Revoked") : strchr(s->cls, 'l') ? _("Local") : NULL;
}

static void showSigs(KeyPanel *kp)
{
	rows_reload(kp->sigs, (int)WMGetArrayItemCount(shownSigs(kp)));
}

static void uidSelected(WMWidget *w, void *data)
{
	(void)w;
	showSigs(data);
}

static void photoRow(void *data, int index, Row *out)
{
	(void)data;
	out->icon = "image-x-generic";
	out->title = _("Photo ID");
	out->description = index == 0 ? _("Primary") : NULL;
}

static void photoChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = WMGetMenuItemRepresentedObject((WMMenuItem *)w);
	PKey *k = kp ? panelKey(kp) : NULL;
	int row = kp ? rows_selected(kp->photos) : -1;
	char what[16];

	(void)data;
	if (k == NULL || row < 0)
		return;
	snprintf(what, sizeof(what), "#%d", row + 1);
	removePart(k, what, _("Photo ID"), False);
}

static void photoMenu(void *data, int index, WMMenu *m)
{
	KeyPanel *kp = data;
	PKey *k = panelKey(kp);

	(void)index;
	if (k && k->secret)
		WMSetMenuItemRepresentedObject(WMAddMenuItem(m, _("Delete"), photoChosen, NULL), kp);
}

static char *usagesOf(const char *caps)
{
	char text[128] = "";

	if (strchr(caps, 's') || strchr(caps, 'S'))
		strcat(text, _("Sign"));
	if (strchr(caps, 'e') || strchr(caps, 'E'))
		strcat(strcat(text, *text ? ", " : ""), _("Encrypt"));
	if (strchr(caps, 'c') || strchr(caps, 'C'))
		strcat(strcat(text, *text ? ", " : ""), _("Certify"));
	if (strchr(caps, 'a') || strchr(caps, 'A'))
		strcat(strcat(text, *text ? ", " : ""), _("Authenticate"));
	return wstrdup(text);
}

static void subRow(void *data, int index, Row *out)
{
	KeyPanel *kp = data;
	PKey *k = panelKey(kp);
	Sub *s = k && index < (int)WMGetArrayItemCount(k->subs) ? WMGetFromArray(k->subs, index) : NULL;
	char *uses;

	if (s == NULL)
		return;
	uses = usagesOf(s->caps);
	out->icon = "dialog-password";
	out->title = s->keyid;
	out->subtitle = keep(kp->texts, wstrprintf(_("%s \xc2\xb7 %s %d \xc2\xb7 Created %s"), uses, algoName(s->algo, s->curve),
						   s->length, dateOf(s->created)));
	out->description = s->validity == 'r' ? _("Revoked") : s->validity == 'e' ? _("Expired") :
			   keep(kp->texts, wstrprintf(_("Expires: %s"), dateOf(s->expires)));
	wfree(uses);
}

enum { SUB_EXPIRY, SUB_REVOKE, SUB_DELETE };

static void subChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = WMGetMenuItemRepresentedObject((WMMenuItem *)w);
	PKey *k = kp ? panelKey(kp) : NULL;
	int row = kp ? rows_selected(kp->subs) : -1;
	Sub *s = k && row >= 0 && row < (int)WMGetArrayItemCount(k->subs) ? WMGetFromArray(k->subs, row) : NULL;

	if (s == NULL)
		return;
	switch ((int)(intptr_t)data) {
	case SUB_EXPIRY:
		expiryDialog(k, s);
		break;
	case SUB_REVOKE:
		revokeDialog(k, s);
		break;
	case SUB_DELETE:
		removePart(k, s->keyid, s->keyid, True);
		break;
	}
}

static void subMenu(void *data, int index, WMMenu *m)
{
	KeyPanel *kp = data;
	PKey *k = panelKey(kp);

	(void)index;
	if (k == NULL || !k->secret)
		return;
	WMSetMenuItemRepresentedObject(WMAddMenuItem(m, _("Change expiration date"), subChosen, (void *)(intptr_t)SUB_EXPIRY), kp);
	WMSetMenuItemRepresentedObject(WMAddMenuItem(m, _("Revoke"), subChosen, (void *)(intptr_t)SUB_REVOKE), kp);
	WMSetMenuItemRepresentedObject(WMAddMenuItem(m, _("Delete"), subChosen, (void *)(intptr_t)SUB_DELETE), kp);
}

/* the signatures of each name, as gpg lists them */
static void sigsListed(int status, const char *output, void *data)
{
	KeyPanel *kp = data;
	char *copy, *save = NULL, *line;
	WMArray *current = NULL;

	kp->reading = False;
	if (WMFindInArray(keyPanels, NULL, kp) < 0)
		return;	/* closed meanwhile */
	if (kp->sigsOf)
		WMFreeArray(kp->sigsOf);
	kp->sigsOf = WMCreateArrayWithDestructor(4, freeSigList);
	if (status == 0) {
		copy = wstrdup(output);
		for (line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
			char *f[16];
			int n = splitColons(line, f, 16);

			if (strcmp(f[0], "uid") == 0 || strcmp(f[0], "uat") == 0) {
				current = WMCreateArrayWithDestructor(4, freeSig);
				WMAddToArray(kp->sigsOf, current);
			} else if (strcmp(f[0], "sub") == 0) {
				current = NULL;
			} else if (current && (strcmp(f[0], "sig") == 0 || strcmp(f[0], "rev") == 0) && n > 10) {
				Sig *s = wmalloc(sizeof(Sig));

				s->keyid = wstrdup(f[4]);
				s->name = unescape(f[9]);
				snprintf(s->cls, sizeof(s->cls), "%s", f[10]);
				s->revocation = strcmp(f[0], "rev") == 0;
				WMAddToArray(current, s);
			}
		}
		wfree(copy);
	}
	panelsRefresh();
}

static void loadSigs(KeyPanel *kp)
{
	if (kp->reading)
		return;
	kp->reading = True;
	gpg(&pgp, _("Signatures"), NULL, sigsListed, kp, "--with-colons", "--fixed-list-mode", "--list-sigs", kp->fpr, NULL);
}

static void photoShown(int status, const char *output, void *data)
{
	KeyPanel *kp = data;

	(void)status;
	(void)output;
	if (WMFindInArray(keyPanels, NULL, kp) >= 0 && access(kp->photoPath, R_OK) == 0)
		panel_picture(kp->panel, kp->photoPath);
}

/* the first photo, written by gpg as its viewer, shown at the top */
static void loadPhoto(KeyPanel *kp)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char *viewer;

	wfree(kp->photoPath);
	kp->photoPath = wstrprintf("%s/waymaker/wmkeys-photo-%s", runtime && *runtime ? runtime : "/tmp", kp->fpr);
	unlink(kp->photoPath);
	viewer = wstrprintf("test -e '%s' || cp %%i '%s'", kp->photoPath, kp->photoPath);
	gpg(&pgp, _("Photo ID"), NULL, photoShown, kp, "--list-options", "show-photos", "--photo-viewer", viewer, "--list-keys",
	    kp->fpr, NULL);
	wfree(viewer);
}

/* what the panel shows, as the key is now */
/* a button of a row shown, or taken out of it (the row closes up) */
static void shownInRow(WMButton *b, Bool shown)
{
	WMView *view = WMWidgetView(b);

	if (shown)
		WMMapWidget(b);
	else
		WMUnmapWidget(b);
	WMSetBoxSubviewSize((WMBox *)WMWidgetOfView(WMGetViewParent(view)), view, False, shown ? WMBoxNaturalSize : 0);
}

static void keyPanelRefresh(KeyPanel *kp)
{
	PKey *k = panelKey(kp);

	if (k == NULL)
		return;
	WMEmptyArray(kp->texts);
	if (k->validity == 'r')
		WMSetLabelText(kp->banner, _("The owner of the key revoked the key. It should no longer be used."));
	else if (k->validity == 'e')
		WMSetLabelText(kp->banner, _("This key expired."));
	else
		WMSetLabelText(kp->banner, NULL);
	WMSetLabelText(kp->expires, dateOf(k->expires));
	if (kp->enable)
		WMSetMenuItemTitle(kp->enable, strchr(k->caps, 'D') ? _("Enable") : _("Disable"));
	rows_reload(kp->uids, uidCount(k, False));
	if (rows_selected(kp->uids) < 0 && uidCount(k, False) > 0)
		WMSelectListItem(rows_list(kp->uids), 0);
	showSigs(kp);
	if (kp->photos)
		rows_reload(kp->photos, uidCount(k, True));
	rows_reload(kp->subs, (int)WMGetArrayItemCount(k->subs));
	if (kp->ownerTrust)
		WMSetPopUpButtonSelectedItem(kp->ownerTrust, trustIndex(k->trust));
	if (kp->sigTrust)
		WMSetButtonSelected(kp->sigTrust, trustIndex(k->trust) >= 2);
	if (kp->sign) {
		Bool mine = signedByMe(kp, k);

		/* only what can be done: sign it, or take the signature back */
		shownInRow(kp->sign, !mine);
		shownInRow(kp->revokeSig, mine);
		WMSetLabelText(kp->signState, mine ? _("You have signed this key") : _("You have not signed this key"));
	}
}

static void panelsRefresh(void)
{
	int i;

	for (i = 0; keyPanels && i < (int)WMGetArrayItemCount(keyPanels); i++)
		keyPanelRefresh(WMGetFromArray(keyPanels, i));
}

enum { ACT_PASSPHRASE, ACT_EXPORT, ACT_EXPORT_SECRET, ACT_COPY, ACT_PUBLISH, ACT_UPDATE, ACT_ENABLE, ACT_REVOKE,
       ACT_DELETE, ACT_EXPIRY, ACT_ADD_UID, ACT_ADD_PHOTO, ACT_ADD_SUBKEY, ACT_SIGN, ACT_REVOKE_SIG };


static void keyAction(KeyPanel *kp, int what)
{
	PKey *k = panelKey(kp);
	Edit *e;

	if (k == NULL)
		return;
	switch (what) {
	case ACT_PASSPHRASE:
		passphraseDialog(k);
		break;
	case ACT_EXPORT:
		exportKey(&pgp, k, False);
		break;
	case ACT_EXPORT_SECRET:
		exportKey(&pgp, k, True);
		break;
	case ACT_COPY:
		gpg(&pgp, _("Copy"), NULL, copied, NULL, "--armor", "--export", k->fpr, NULL);
		break;
	case ACT_PUBLISH:
		keyservers_publish(k->fpr);
		break;
	case ACT_UPDATE:
		keyservers_update(k->fpr);
		break;
	case ACT_ENABLE:
		e = editNew(strchr(k->caps, 'D') ? _("Enable") : _("Disable"), NULL, NULL, NULL);
		step(e, "keyedit.prompt", strchr(k->caps, 'D') ? "enable" : "disable");
		step(e, "keyedit.prompt", "save");
		editRun(e, "--edit-key", k->fpr, NULL);
		break;
	case ACT_REVOKE:
		revokeDialog(k, NULL);
		break;
	case ACT_DELETE:
		deleteKey(&pgp, k);
		break;
	case ACT_EXPIRY:
		expiryDialog(k, NULL);
		break;
	case ACT_ADD_UID:
		addUidDialog(k);
		break;
	case ACT_ADD_PHOTO:
		addPhoto(k);
		break;
	case ACT_ADD_SUBKEY:
		addSubkeyDialog(k);
		break;
	case ACT_SIGN:
		signDialog(k, NULL);
		break;
	case ACT_REVOKE_SIG: {
		WMArray *own = WMCreateArray(4);
		int i, n = ownKeys(own);

		/* each signature of the person's own on it */
		for (i = 0; i < n; i++) {
			PKey *me = WMGetFromArray(own, i);

			e = editNew(_("Revoke key signature"), nameOf(me), NULL, NULL);
			editRun(e, "--quick-revoke-sig", k->fpr, me->fpr, NULL);
		}
		WMFreeArray(own);
		break;
	}
	}
}

typedef struct {
	KeyPanel *kp;
	int what;
} Act;

static WMArray *acts;	/* Act*: freed with their panel */

static Act *act(KeyPanel *kp, int what)
{
	Act *a = wmalloc(sizeof(Act));

	a->kp = kp;
	a->what = what;
	WMAddToArray(acts, a);
	return a;
}

static void actChosen(WMWidget *w, void *data)
{
	Act *a = data;

	(void)w;
	keyAction(a->kp, a->what);
}

static void actButton(WMBox *row, KeyPanel *kp, const char *text, int what)
{
	panel_button(row, text, actChosen, act(kp, what));
}

static WMMenuItem *actItem(KeyPanel *kp, const char *text, int what)
{
	return panel_action(kp->panel, text, actChosen, act(kp, what));
}

static void ownerTrustChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = data;

	(void)w;
	setOwnerTrust(kp->fpr, WMGetPopUpButtonSelectedItem(kp->ownerTrust));
}

static void sigTrustChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = data;

	(void)w;
	/* trusted to sign others' keys: marginal; else unknown (as Seahorse) */
	setOwnerTrust(kp->fpr, WMGetButtonSelected(kp->sigTrust) ? 2 : 0);
}

static void onlyTrustedChosen(WMWidget *w, void *data)
{
	(void)w;
	showSigs(data);
}

static void keyPanelClosed(void *data)
{
	KeyPanel *kp = data;
	int i;

	WMRemoveFromArray(keyPanels, kp);
	for (i = (int)WMGetArrayItemCount(acts) - 1; i >= 0; i--)
		if (((Act *)WMGetFromArray(acts, i))->kp == kp)
			WMDeleteFromArray(acts, i);
	if (kp->photoPath)
		unlink(kp->photoPath);
	wfree(kp->photoPath);
	if (kp->sigsOf)
		WMFreeArray(kp->sigsOf);
	WMFreeArray(kp->texts);
	wfree(kp->fpr);
	wfree(kp);
}

static void openKeyPanel(PKey *k)
{
	KeyPanel *kp = wmalloc(sizeof(KeyPanel));
	char *name, *mail, *comment, *fpr = NULL, *kind;
	const char *levels[6];
	WMBox *row;
	size_t i;

	kp->fpr = wstrdup(k->fpr);
	kp->secret = k->secret;
	kp->texts = WMCreateArrayWithDestructor(8, wfree);
	splitUid(nameOf(k), &name, &mail, &comment);
	kp->panel = panel_new(name, k->secret ? "security-high" : "avatar-default", name, mail ? mail : k->keyid);
	kp->banner = panel_warning(kp->panel, "");
	panel_tab(kp->panel, _("Owner"));
	panel_field(kp->panel, _("Comment"), comment);
	panel_field(kp->panel, _("Key ID"), k->keyid);
	fpr = wmalloc(strlen(k->fpr) * 2 + 1);
	for (i = 0; k->fpr[i]; i++) {
		if (i && i % 4 == 0)
			strcat(fpr, i % 20 == 0 ? "\n" : " ");
		strncat(fpr, k->fpr + i, 1);
	}
	panel_field(kp->panel, _("Fingerprint"), fpr);
	wfree(fpr);
	kind = wstrprintf("%s %d", algoName(k->algo, k->curve), k->length);
	panel_field(kp->panel, _("Type"), kind);
	wfree(kind);
	panel_field(kp->panel, _("Created"), dateOf(k->created));
	kp->expires = panel_field(kp->panel, _("Expires"), dateOf(k->expires));
	if (k->secret) {
		row = panel_row(kp->panel);
		WMAddBoxSpace(row, 0, True);
		actButton(row, kp, _("Change expiration date\xe2\x80\xa6"), ACT_EXPIRY);
		WMMapSubwidgets(row);
	}

	/* its names, each with its signatures */
	panel_tab(kp->panel, _("Names and Signatures"));
	panel_section(kp->panel, _("User IDs"));
	kp->uids = panel_rows(kp->panel, 3, 16, uidRow, uidMenu, kp, NULL);
	WMSetListAction(rows_list(kp->uids), uidSelected, kp);
	row = panel_row(kp->panel);
	{
		WMLabel *l = WMCreateLabel(row);

		WMSetLabelText(l, _("Signatures"));
		WMAddBoxWidget(row, l, True, True);
	}
	kp->onlyTrusted = WMCreateButton(row, WBTSwitch);
	WMSetButtonText(kp->onlyTrusted, _("Only trusted"));
	WMSetButtonAction(kp->onlyTrusted, onlyTrustedChosen, kp);
	WMAddBoxWidget(row, kp->onlyTrusted, False, False);
	WMMapSubwidgets(row);
	kp->sigs = panel_rows(kp->panel, 4, 0, sigRow, NULL, kp, _("No signatures available"));
	if (k->secret) {
		row = panel_row(kp->panel);
		WMAddBoxSpace(row, 0, True);
		actButton(row, kp, _("Add user ID\xe2\x80\xa6"), ACT_ADD_UID);
		WMMapSubwidgets(row);
	}

	/* its photos */
	if (k->secret || uidCount(k, True) > 0) {
		panel_tab(kp->panel, _("Photos"));
		kp->photos = panel_rows(kp->panel, 3, 16, photoRow, photoMenu, kp, _("No photo"));
		if (k->secret) {
			row = panel_row(kp->panel);
			WMAddBoxSpace(row, 0, True);
			actButton(row, kp, _("Add photo\xe2\x80\xa6"), ACT_ADD_PHOTO);
			WMMapSubwidgets(row);
		}
	}

	/* its subkeys */
	panel_tab(kp->panel, _("Subkeys"));
	kp->subs = panel_rows(kp->panel, 5, 16, subRow, subMenu, kp, _("No subkey"));
	if (k->secret) {
		row = panel_row(kp->panel);
		WMAddBoxSpace(row, 0, True);
		actButton(row, kp, _("Add subkey\xe2\x80\xa6"), ACT_ADD_SUBKEY);
		WMMapSubwidgets(row);
	}

	/* its trust */
	panel_tab(kp->panel, _("Trust"));
	panel_section(kp->panel, _("Trust"));
	levels[0] = _("Unknown");
	levels[1] = _("Never");
	levels[2] = _("Marginal");
	levels[3] = _("Full");
	levels[4] = k->secret ? _("Ultimate") : NULL;
	levels[5] = NULL;
	kp->ownerTrust = panel_choice(kp->panel, _("Owner trust"), levels, trustIndex(k->trust), ownerTrustChosen, kp);
	if (!k->secret) {
		/* as Seahorse's: whether its signatures count, then whether the person signed it, with what changes that */
		panel_section(kp->panel, _("Signature"));
		kp->sigTrust = panel_check(kp->panel, _("I trust signatures from this key on other keys"),
					   trustIndex(k->trust) >= 2, sigTrustChosen, kp);
		row = panel_row(kp->panel);
		panel_indent(kp->panel, row);
		kp->signState = WMCreateLabel(row);
		panel_plain(kp->signState);
		WMSetLabelWraps(kp->signState, True);
		WMAddBoxWidget(row, kp->signState, True, True);
		kp->sign = panel_button(row, _("Sign key\xe2\x80\xa6"), actChosen, act(kp, ACT_SIGN));
		kp->revokeSig = panel_button(row, _("Revoke Signature"), actChosen, act(kp, ACT_REVOKE_SIG));
		WMMapSubwidgets(row);
	}

	/* what can be done with it: its menu */
	if (k->secret)
		actItem(kp, _("Change passphrase"), ACT_PASSPHRASE);
	actItem(kp, _("Export public key"), ACT_EXPORT);
	if (k->secret)
		actItem(kp, _("Export secret key"), ACT_EXPORT_SECRET);
	panel_action(kp->panel, NULL, NULL, NULL);
	actItem(kp, _("Copy public key"), ACT_COPY);
	actItem(kp, _("Publish to key servers"), ACT_PUBLISH);
	actItem(kp, _("Update from key servers"), ACT_UPDATE);
	kp->enable = actItem(kp, strchr(k->caps, 'D') ? _("Enable") : _("Disable"), ACT_ENABLE);
	panel_action(kp->panel, NULL, NULL, NULL);
	if (k->secret)
		actItem(kp, _("Revoke key\xe2\x80\xa6"), ACT_REVOKE);
	actItem(kp, _("Delete key"), ACT_DELETE);

	if (keyPanels == NULL)
		keyPanels = WMCreateArray(4);
	WMAddToArray(keyPanels, kp);
	panel_on_close(kp->panel, keyPanelClosed, kp);
	keyPanelRefresh(kp);
	panel_show(kp->panel);
	loadSigs(kp);
	if (uidCount(k, True) > 0)
		loadPhoto(kp);
	wfree(name);
	wfree(mail);
	wfree(comment);
}

/* --- a certificate's panel: as gpgsm describes it ----------------------------------------------------- */

typedef struct {
	Panel *panel;
	Page *page;
	char *fpr, *path;	/* path: the system's, extracted to be read */
} CertPanel;

static const char *const certFields[][2] = {
	{ "Subject", N_("Subject") }, { "aka", N_("Also known as") }, { "Issuer", N_("Issuer") },
	{ "notBefore", N_("Not valid before") }, { "notAfter", N_("Not valid after") },
	{ "sha2_fpr", N_("SHA-256") }, { "sha1_fpr", N_("SHA-1") }, { "md5_fpr", N_("MD5") },
	{ "keyType", N_("Key type") }, { "S/N", N_("Serial number") }, { "keyUsage", N_("Key usage") },
	{ "extKeyUsage", N_("Extended key usage") }, { "chainLength", N_("Chain length") }, { "hashAlgo", N_("Signature") },
};

static void certDescribed(int status, const char *output, void *data)
{
	CertPanel *cp = data;
	const char *sections[] = { N_("Subject"), NULL, N_("Issuer"), N_("Validity timespan"), NULL, N_("Fingerprints"), NULL,
				   NULL, N_("Public key info"), N_("Miscellaneous"), NULL, NULL, NULL, NULL };
	size_t f;

	if (cp->path) {
		unlink(cp->path);
		wfree(cp->path);
		cp->path = NULL;
	}
	if (status != 0) {
		sayWhy(_("Certificate"), output);
		panel_close(cp->panel);
		return;
	}
	for (f = 0; f < sizeof(certFields) / sizeof(certFields[0]); f++) {
		const char *at = output;
		size_t n = strlen(certFields[f][0]);

		if (f == 0 || f == 5)
			panel_tab(cp->panel, f == 0 ? _("General") : _("Details"));
		if (sections[f])
			panel_section(cp->panel, _(sections[f]));
		/* "     key: value", the fields gpgsm writes */
		while ((at = strstr(at, certFields[f][0])) != NULL) {
			const char *start = at;

			at += n;
			while (start > output && start[-1] == ' ')
				start--;
			if ((start == output || start[-1] == '\n') && at[0] == ':' && at[1] == ' ') {
				const char *end = strchr(at, '\n');
				char *value = end ? wstrndup(at + 2, (size_t)(end - at - 2)) : wstrdup(at + 2);

				panel_field(cp->panel, _(certFields[f][1]), value);
				wfree(value);
				break;
			}
		}
	}
	panel_show(cp->panel);
}

typedef struct {
	CertPanel *cp;
	int what;
} CertAct;

enum { CERT_EXPORT, CERT_COPY, CERT_DELETE, CERT_REQUEST };

static void certificateRequestFor(PKey *k);

static void certChosen(WMWidget *w, void *data)
{
	CertAct *a = data;
	PKey *k = findKey(a->cp->page, a->cp->fpr);

	(void)w;
	if (k == NULL)
		return;
	switch (a->what) {
	case CERT_EXPORT:
		exportKey(a->cp->page, k, False);
		break;
	case CERT_COPY:
		if (a->cp->page->kind == KIND_TRUST) {
			const char *argv[] = { "trust", "extract", "--format=pem-bundle", NULL, "/dev/stdout", NULL };
			char *filter = wstrprintf("--filter=%s", k->uri);

			argv[3] = filter;
			tool_run(argv, NULL, NULL, copied, NULL);
			wfree(filter);
		} else {
			gpg(a->cp->page, _("Copy"), NULL, copied, NULL, "--armor", "--export", k->fpr, NULL);
		}
		break;
	case CERT_DELETE:
		deleteKey(a->cp->page, k);
		panel_close(a->cp->panel);
		break;
	case CERT_REQUEST:
		certificateRequestFor(k);
		break;
	}
}

static WMArray *certActs;

static void certPanelClosed(void *data)
{
	CertPanel *cp = data;
	int i;

	for (i = (int)WMGetArrayItemCount(certActs) - 1; i >= 0; i--)
		if (((CertAct *)WMGetFromArray(certActs, i))->cp == cp)
			WMDeleteFromArray(certActs, i);
	if (cp->path) {
		unlink(cp->path);
		wfree(cp->path);
	}
	wfree(cp->fpr);
	wfree(cp);
}

static void certAction(CertPanel *cp, const char *title, int what)
{
	CertAct *a = wmalloc(sizeof(CertAct));

	a->cp = cp;
	a->what = what;
	WMAddToArray(certActs, a);
	panel_action(cp->panel, title, certChosen, a);
}

static void trustExtracted(int status, const char *output, void *data)
{
	CertPanel *cp = data;
	const char *argv[] = { "gpgsm", "--batch", "--show-certs", NULL, NULL };

	if (status != 0) {
		sayWhy(_("Certificate"), output);
		panel_close(cp->panel);
		return;
	}
	/* read from its file, kept in no keyring */
	argv[3] = cp->path;
	if (!tool_run(argv, NULL, NULL, certDescribed, cp)) {
		gui_error(_("Certificate"), _("GnuPG could not be started: is it installed?"));
		panel_close(cp->panel);
	}
}

static void openCertPanel(Page *p, PKey *k)
{
	CertPanel *cp = wmalloc(sizeof(CertPanel));

	cp->page = p;
	cp->fpr = wstrdup(k->fpr);
	cp->panel = panel_new(nameOf(k), "application-certificate", nameOf(k),
			      p->kind == KIND_TRUST ? _("Certificate authority the system trusts") :
			      k->secret ? _("Personal certificate: its private key is here") : _("Certificate"));
	panel_on_close(cp->panel, certPanelClosed, cp);
	certAction(cp, _("Export\xe2\x80\xa6"), CERT_EXPORT);
	certAction(cp, _("Copy"), CERT_COPY);
	if (p->kind == KIND_X509) {
		if (k->secret)
			certAction(cp, _("Request Certificate\xe2\x80\xa6"), CERT_REQUEST);
		panel_action(cp->panel, NULL, NULL, NULL);
		certAction(cp, _("Delete"), CERT_DELETE);
		gpg(p, _("Certificate"), NULL, certDescribed, cp, "--dump-cert", k->fpr, NULL);
	} else {
		const char *runtime = getenv("XDG_RUNTIME_DIR");
		const char *argv[] = { "trust", "extract", "--format=pem-bundle", NULL, NULL, NULL };
		char *filter = wstrprintf("--filter=%s", k->uri);

		cp->path = wstrprintf("%s/waymaker/wmkeys-trust-%ld.pem", runtime && *runtime ? runtime : "/tmp", (long)getpid());
		unlink(cp->path);
		argv[3] = filter;
		argv[4] = cp->path;
		if (!tool_run(argv, NULL, NULL, trustExtracted, cp)) {
			gui_error(_("Certificate"), _("p11-kit's trust could not be started"));
			panel_close(cp->panel);
		}
		wfree(filter);
	}
}

/* --- the places' items: their panel, their menu ---------------------------------------------------- */

static void keysOpen(Place *place, int i)
{
	Page *p = (Page *)place;
	PKey *k = WMGetFromArray(p->shown, i);
	int j;

	if (k == NULL)
		return;
	if (p->kind != KIND_PGP) {
		openCertPanel(p, k);
		return;
	}
	/* a panel of the key already open: not twice */
	for (j = 0; keyPanels && j < (int)WMGetArrayItemCount(keyPanels); j++)
		if (strcmp(((KeyPanel *)WMGetFromArray(keyPanels, j))->fpr, k->fpr) == 0)
			return;
	openKeyPanel(k);
}

static void keysExport(Place *place, int i)
{
	Page *p = (Page *)place;
	PKey *k = WMGetFromArray(p->shown, i);

	if (k)
		exportKey(p, k, False);
}

static void keysDelete(Place *place, int i)
{
	Page *p = (Page *)place;
	PKey *k = WMGetFromArray(p->shown, i);

	if (k)
		deleteKey(p, k);
}

/* --- importing: what a file or a text holds, shown first (as Seahorse's Import Data) ---------------- */

typedef struct {
	Panel *panel;
	char *path, *text;	/* one of them */
	WMArray *keys;	/* PKey*: what it holds */
	WMArray *texts;
} Importing;

static void importingClosed(void *data)
{
	Importing *im = data;

	wfree(im->path);
	if (im->text)
		wipeFree(im->text);
	WMFreeArray(im->keys);
	WMFreeArray(im->texts);
	wfree(im);
}

static void importedRow(void *data, int index, Row *out)
{
	Importing *im = data;
	PKey *k = WMGetFromArray(im->keys, index);
	char *name, *mail;

	if (k == NULL)
		return;
	splitUid(nameOf(k), &name, &mail, NULL);
	out->icon = k->secret ? "security-high" : "avatar-default";
	out->title = keep(im->texts, name);
	out->subtitle = keep(im->texts, wstrprintf("%s%s%s", mail ? mail : "", mail ? " \xc2\xb7 " : "", k->keyid));
	out->description = k->secret ? _("Private key") : _("Public key");
	wfree(mail);
}

static void importAll(WMWidget *w, void *data)
{
	Importing *im = data;

	(void)w;
	if (im->path)
		gpg(&pgp, _("Import"), NULL, doneThenRefresh, &pgp, "--import", im->path, NULL);
	else
		gpgWithInput(&pgp, _("Import"), im->text, doneThenRefresh, &pgp, "--import", NULL);
	panel_close(im->panel);
}

static void importCancel(WMWidget *w, void *data)
{
	Importing *im = data;

	(void)w;
	panel_close(im->panel);
}

static void previewed(int status, const char *output, void *data)
{
	Importing *im = data;
	Page reading;
	RowList *rows;
	WMBox *row;

	memset(&reading, 0, sizeof(reading));
	reading.kind = KIND_PGP;
	reading.reading = im->keys;
	if (status == 0)
		readListing(&reading, output, False);
	if (WMGetArrayItemCount(im->keys) == 0) {
		gui_error(_("Import"), status != 0 ? _("GnuPG could not read it") : _("It holds no OpenPGP key."));
		importingClosed(im);
		return;
	}
	if (strstr(output, "sec:") || strstr(output, "\nsec"))
		((PKey *)WMGetFromArray(im->keys, 0))->secret = True;
	im->panel = panel_new(_("Import Data"), "document-import", _("Import Data"),
			      _("These keys are imported into your keyring: check their fingerprint with their owners before "
				"you trust them."));
	rows = panel_rows(im->panel, WMGetArrayItemCount(im->keys) > 4 ? 4 : (int)WMGetArrayItemCount(im->keys), 32, importedRow,
			  NULL, im, NULL);
	rows_reload(rows, (int)WMGetArrayItemCount(im->keys));
	row = panel_row(im->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Cancel"), importCancel, im);
	panel_button(row, _("Import All"), importAll, im);
	WMMapSubwidgets(row);
	panel_on_close(im->panel, importingClosed, im);
	panel_show(im->panel);
}

static void preview(const char *path, const char *text)
{
	Importing *im = wmalloc(sizeof(Importing));

	im->path = path ? wstrdup(path) : NULL;
	im->text = text ? wstrdup(text) : NULL;
	im->keys = WMCreateArrayWithDestructor(4, freeKey);
	im->texts = WMCreateArrayWithDestructor(4, wfree);
	if (path)
		gpg(&pgp, _("Import"), NULL, previewed, im, "--with-colons", "--import-options", "show-only", "--import", path,
		    NULL);
	else
		gpgWithInput(&pgp, _("Import"), text, previewed, im, "--with-colons", "--import-options", "show-only", "--import",
			     NULL);
}

void pgp_import(const char *path)
{
	preview(path, NULL);
}

void pgp_import_text(const char *text)
{
	preview(NULL, text);
}

void certificate_import(const char *path)
{
	gpg(&certs, _("Import"), NULL, doneThenRefresh, &certs, "--import", path, NULL);
}

void certificate_import_text(const char *text)
{
	gpgWithInput(&certs, _("Import"), text, doneThenRefresh, &certs, "--import", NULL);
}

/* --- a certificate request: a private key (new, or one there) and the request, by gpgsm ----------- */

typedef struct {
	WMTextField *name, *org, *email, *pass, *again;
	WMPopUpButton *length;
	char *grip;	/* the private key there, NULL: a new one */
} Requesting;

static void requestMade(int status, const char *output, void *data)
{
	char *params = data;

	unlink(params);
	wfree(params);
	if (status != 0)
		sayWhy(_("Request Certificate"), output);
	else
		WMShowAlertPanel(app.scr, app.win, _("Request Certificate"),
				 _("The request is saved: give it to the authority that signs certificates, then import the "
				   "certificate it sends back."), _("OK"), NULL, NULL, NULL, NULL);
	pgpRefresh(&certs);
}

static void requestAnswered(Form *f, Bool ok, void *data)
{
	static const char *const lengths[] = { "2048", "3072", "4096" };
	Requesting *q = data;
	char *name = form_value(q->name), *org = form_value(q->org), *email = form_value(q->email);
	char *pass = q->pass ? form_value(q->pass) : wstrdup(""), *again = q->again ? form_value(q->again) : wstrdup("");
	char *out = NULL, *params = NULL, *text, *keyType;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	int len = q->length ? WMGetPopUpButtonSelectedItem(q->length) : 0;

	(void)f;
	if (!ok) {
		/* nothing */
	} else if (*name == 0 || strchr(name, ',') || strchr(org, ',')) {
		gui_error(_("Request Certificate"), _("Give the common name (CN) placed in the certificate request (no "
						      "commas)."));
	} else if (strcmp(pass, again) != 0) {
		gui_error(_("Request Certificate"), _("The passwords don't match"));
	} else if ((out = gui_save_file(_("Create a certificate request file"), NULL, "request.pem")) != NULL) {
		GpgRun *r = wmalloc(sizeof(GpgRun));
		int n = 0;

		/* gpgsm reads what to make from a file of the moment, the person's alone */
		params = wstrprintf("%s/waymaker/wmkeys-request-%ld", runtime && *runtime ? runtime : "/tmp", (long)getpid());
		keyType = q->grip ? wstrprintf("&%s", q->grip) : wstrprintf("RSA\nKey-Length: %s", lengths[len >= 0 && len < 3 ? len : 0]);
		text = wstrprintf("Key-Type: %s\nKey-Usage: sign, encrypt\nName-DN: CN=%s%s%s\n%s%s%s", keyType, name, *org ? ",O=" : "",
				  org, *email ? "Name-Email: " : "", email, *email ? "\n" : "");
		wfree(keyType);
		if (!gui_write_private(params, text)) {
			gui_error(_("Request Certificate"), _("The file could not be written"));
			wfree(r);
		} else {
			r->title = wstrdup(_("Request Certificate"));
			r->passphrase = True;
			r->asked = True;
			r->done = requestMade;
			r->data = params;
			params = NULL;
			r->argv[n++] = wstrdup("gpgsm");
			r->argv[n++] = wstrdup("--batch");
			r->argv[n++] = wstrdup("--yes");
			r->argv[n++] = wstrdup("--armor");
			r->argv[n++] = wstrdup("--pinentry-mode");
			r->argv[n++] = wstrdup("loopback");
			r->argv[n++] = wstrdup("--passphrase-fd");
			r->argv[n++] = wstrdup("0");
			r->argv[n++] = wstrdup("--output");
			r->argv[n++] = wstrdup(out);
			r->argv[n++] = wstrdup("--gen-key");
			r->argv[n++] = wstrdup(r->data);
			r->argv[n] = NULL;
			if (!gpgStart(r, pass)) {
				gui_error(r->title, _("GnuPG could not be started: is it installed?"));
				unlink(r->data);
				wfree(r->data);
				freeGpgRun(r);
			}
		}
		wfree(text);
	}
	memset(pass, 0, strlen(pass));
	memset(again, 0, strlen(again));
	wfree(name);
	wfree(org);
	wfree(email);
	wfree(pass);
	wfree(again);
	wfree(out);
	wfree(params);
	wfree(q->grip);
	wfree(q);
}

static void requestDialog(PKey *k)
{
	Requesting *q = wmalloc(sizeof(Requesting));
	const char *lengths[4];
	Form *f = form_new(k ? _("Request Certificate") : _("New Private Key"),
			   k ? _("Create a certificate request file for this private key.") :
			       _("Create a new private key: used to request a certificate."));

	q->grip = k && k->grip ? wstrdup(k->grip) : NULL;
	q->name = form_text(f, _("Name (CN):"), k ? nameOf(k) : "", False);
	WMSetTextFieldPlaceholder(q->name, _("The common name (CN) placed in the certificate request"));
	q->org = form_text(f, _("Organization:"), "", False);
	q->email = form_text(f, _("Email:"), "", False);
	if (k == NULL) {
		lengths[0] = _("RSA 2048");
		lengths[1] = _("RSA 3072");
		lengths[2] = _("RSA 4096");
		lengths[3] = NULL;
		q->length = form_choice(f, _("Key type:"), lengths, 0);
		q->pass = form_text(f, _("Passphrase:"), "", True);
		q->again = form_text(f, _("Confirm:"), "", True);
	}
	form_show(f, _("Create"), requestAnswered, q);
}

static void certificateRequestFor(PKey *k)
{
	requestDialog(k);
}

void certificate_request(void)
{
	requestDialog(NULL);
}

/* --- for the keyservers (keyservers.c) ------------------------------------------------------------- */

void pgp_changed(void)
{
	pgpRefresh(&pgp);
}

WMArray *pgp_fingerprints(Bool own)
{
	WMArray *out = WMCreateArrayWithDestructor(8, wfree);
	int i;

	for (i = 0; pgp.keys && i < (int)WMGetArrayItemCount(pgp.keys); i++) {
		PKey *k = WMGetFromArray(pgp.keys, i);

		if (k->fpr && (!own || k->secret))
			WMAddToArray(out, wstrdup(k->fpr));
	}
	return out;
}

/* --- the start ------------------------------------------------------------------------------------ */

static void gnupgChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)what;
	(void)data;
	/* the keyrings of GnuPG changed, by whatever program: read again (not its trust database: listing
	 * keys writes it) */
	if (name == NULL || strstr(name, "pubring") || strcmp(name, "private-keys-v1.d") == 0) {
		pgpRefresh(&pgp);
		pgpRefresh(&certs);
	}
}

static void startPage(Page *p, Kind kind, int section, const char *name, const char *icon, const char *empty)
{
	p->kind = kind;
	p->keys = WMCreateArrayWithDestructor(16, freeKey);
	p->shown = WMCreateArray(16);
	p->texts = WMCreateArrayWithDestructor(16, wfree);
	p->place.section = section;
	p->place.name = wstrdup(name);
	p->place.icon = icon;
	p->place.empty = empty;
	p->place.count = keysCount;
	p->place.row = keysRow;
	p->place.open = keysOpen;
	p->place.export_item = keysExport;
	p->place.delete_item = kind == KIND_TRUST ? NULL : keysDelete;
	p->place.make = kind == KIND_PGP ? pgp_new : kind == KIND_X509 ? certificate_request : NULL;
	if (kind == KIND_PGP) {
		p->place.filters = pgpFilters;
		p->place.filter = FILTER_ANY;
	}
	view_add_place(&p->place);
	pgpRefresh(p);
}

void pgp_start(void)
{
	char *home = gnupgHome();

	acts = WMCreateArrayWithDestructor(8, wfree);
	certActs = WMCreateArrayWithDestructor(8, wfree);
	startPage(&pgp, KIND_PGP, SECTION_KEYS, _("GnuPG keys"), "security-high",
		  _("This collection seems to be empty"));
	startPage(&certs, KIND_X509, SECTION_CERTIFICATES, _("Certificates"), "application-certificate",
		  _("This collection seems to be empty"));
	startPage(&trusts, KIND_TRUST, SECTION_CERTIFICATES, _("Default Trust"), "application-certificate",
		  _("This collection seems to be empty"));
	mkdir(home, 0700);
	WMWatchFolder(home, gnupgChanged, NULL);
	wfree(home);
}
