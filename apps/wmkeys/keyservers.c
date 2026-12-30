/*
 * keyservers.c -- the OpenPGP key servers: searched, synchronized, chosen
 *
 * The servers are dirmngr's own (its keyserver option, a list): read and
 * changed through gpgconf, so that gpg, and every program that asks it,
 * use the same ones; dirmngr's default when the person chose none. Where
 * the person's keys are published, and whether they are published again
 * when they change, are wmkeys's (its defaults). Whether gpg fetches a
 * key it lacks to check a signature is gpg's auto-key-retrieve.
 *
 * As Seahorse: Find Remote Keys (the terms, where to search; the keys
 * found, imported), Sync Keys (the changes of the others fetched, the
 * person's keys published) and the Preferences of the servers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PUBLISH_KEY "KeyserverPublishTo"
#define AUTOSYNC_KEY "KeyserverAutoSync"

static struct {
	WMArray *servers;	/* char*: dirmngr's, in its order */
	Bool chosen;	/* the person's (else dirmngr's default) */
	Bool retrieve;	/* gpg's auto-key-retrieve */
	Bool reading;
} ks;

/* --- dirmngr's list, through gpgconf ---------------------------------------------------------------- */

/* gpgconf's escapes (%3a...) undone */
static char *unpercent(const char *s, size_t len)
{
	char *out = wmalloc(len + 1), *o = out;
	size_t i;

	for (i = 0; i < len; i++) {
		if (s[i] == '%' && i + 2 < len + 1 && s[i + 1] && s[i + 2]) {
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

/* a list value of gpgconf: "a,"b (each a string, its quote first) */
static void readList(const char *value, WMArray *into)
{
	while (value && *value) {
		const char *end = strchr(value, ',');
		size_t len = end ? (size_t)(end - value) : strlen(value);

		if (*value == '"') {
			value++;
			len--;
		}
		if (len > 0)
			WMAddToArray(into, unpercent(value, len));
		value = end ? end + 1 : NULL;
	}
}

/* the fields of gpgconf's line for an option: field 7 its default, 9 its value */
static Bool optionLine(const char *output, const char *name, char **fields, int max, char **copy)
{
	size_t n = strlen(name);
	const char *at = output;

	while ((at = strstr(at, name)) != NULL) {
		if ((at == output || at[-1] == '\n') && at[n] == ':') {
			const char *end = strchr(at, '\n');
			char *line = end ? wstrndup(at, (size_t)(end - at)) : wstrdup(at), *p = line;
			int i = 0;

			for (fields[i++] = p; *p && i < max; p++)
				if (*p == ':') {
					*p = 0;
					fields[i++] = p + 1;
				}
			while (i < max)
				fields[i++] = "";
			*copy = line;
			return True;
		}
		at += n;
	}
	return False;
}

static void dirmngrRead(int status, const char *output, void *data)
{
	char *f[12], *line = NULL;

	(void)data;
	ks.reading = False;
	WMEmptyArray(ks.servers);
	ks.chosen = False;
	if (status == 0 && optionLine(output, "keyserver", f, 12, &line)) {
		ks.chosen = *f[9] != 0;
		readList(ks.chosen ? f[9] : f[7], ks.servers);
	}
	wfree(line);
}

static void gpgRead(int status, const char *output, void *data)
{
	char *f[12], *line = NULL;

	(void)data;
	ks.retrieve = status == 0 && optionLine(output, "auto-key-retrieve", f, 12, &line) && atoi(f[9]) > 0;
	wfree(line);
}

static void readSettings(void)
{
	const char *dirmngr[] = { "gpgconf", "--list-options", "dirmngr", NULL };
	const char *gpg[] = { "gpgconf", "--list-options", "gpg", NULL };

	ks.reading = True;
	if (!tool_run(dirmngr, NULL, NULL, dirmngrRead, NULL))
		ks.reading = False;
	tool_run(gpg, NULL, NULL, gpgRead, NULL);
}

/* gpgconf's escapes: what would end a field or a list */
static char *percent(const char *s)
{
	char *out = wmalloc(strlen(s) * 3 + 1), *o = out;

	for (; *s; s++) {
		if (*s == '%' || *s == ':' || *s == ',' || *s == '"' || *s == '\n') {
			sprintf(o, "%%%02x", (unsigned char)*s);
			o += 3;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
	return out;
}

static void changed(int status, const char *output, void *data)
{
	if (status != 0) {
		char *why = tool_why(output);

		gui_error(data, why);
		wfree(why);
	}
	readSettings();
}

/* dirmngr's list written as ks.servers holds it (none: its default again) */
static void writeServers(void)
{
	const char *argv[] = { "gpgconf", "--change-options", "dirmngr", NULL };
	char *input = WMGetArrayItemCount(ks.servers) ? wstrdup("keyserver:0:") : wstrdup("keyserver:16:\n");
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(ks.servers); i++) {
		char *e = percent(WMGetFromArray(ks.servers, i));

		input = wstrappend(wstrappend(input, i ? ",\"" : "\""), e);
		wfree(e);
	}
	if (WMGetArrayItemCount(ks.servers))
		input = wstrappend(input, "\n");
	if (!tool_run(argv, input, NULL, changed, (void *)_("Key Servers")))
		gui_error(_("Key Servers"), _("GnuPG could not be started: is it installed?"));
	wfree(input);
}

static void writeRetrieve(Bool on)
{
	const char *argv[] = { "gpgconf", "--change-options", "gpg", NULL };

	if (!tool_run(argv, on ? "auto-key-retrieve:0:1\n" : "auto-key-retrieve:16:\n", NULL, changed, (void *)_("Key Servers")))
		gui_error(_("Key Servers"), _("GnuPG could not be started: is it installed?"));
}

/* where the person's keys go: one of the servers, or none */
static char *publishTo(void)
{
	char *to = WMGetUDStringForKey(WMGetStandardUserDefaults(), PUBLISH_KEY);

	return to && *to ? to : NULL;
}

static void setPublishTo(const char *url)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	WMSetUDStringForKey(ud, url ? url : "", PUBLISH_KEY);
	WMSynchronizeUserDefaults(ud);
}

static Bool autoSync(void)
{
	return WMGetUDBoolForKey(WMGetStandardUserDefaults(), AUTOSYNC_KEY);
}

void keyservers_start(void)
{
	ks.servers = WMCreateArrayWithDestructor(4, wfree);
	readSettings();
}

/* --- one key: published, updated ------------------------------------------------------------------ */

static void sayOrRefresh(int status, const char *output, void *data)
{
	if (status != 0) {
		char *why = tool_why(output);

		gui_error(data, why);
		wfree(why);
	}
	pgp_changed();
}

static Bool gpgRun(const char *const *argv, const char *title, ToolDone *done)
{
	if (tool_run(argv, NULL, NULL, done, (void *)title))
		return True;
	gui_error(title, _("GnuPG could not be started: is it installed?"));
	return False;
}

static void published(int status, const char *output, void *data)
{
	if (status != 0) {
		sayOrRefresh(status, output, data);
		return;
	}
	WMShowAlertPanel(app.scr, app.win, _("Publish"), _("The key was sent to the key server."), _("OK"), NULL, NULL,
			 NULL, NULL);
}

static void quietlyPublished(int status, const char *output, void *data)
{
	if (status != 0)
		sayOrRefresh(status, output, data);
}

static void sendKey(const char *fpr, ToolDone *done)
{
	char *to = publishTo();
	const char *argv[] = { "gpg", "--batch", "--keyserver", to, "--send-keys", fpr, NULL };

	if (to == NULL) {
		gui_error(_("Publish"), _("No key server has been chosen for publishing: choose one in the Preferences."));
		preferences_show();
		return;
	}
	gpgRun(argv, _("Publish"), done);
}

void keyservers_publish(const char *fpr)
{
	sendKey(fpr, published);
}

void keyservers_update(const char *fpr)
{
	const char *argv[] = { "gpg", "--batch", "--refresh-keys", fpr, NULL };

	gpgRun(argv, _("Update"), sayOrRefresh);
}

void keyservers_key_changed(const char *fpr)
{
	WMArray *own;
	int i;

	if (!autoSync() || publishTo() == NULL)
		return;
	own = pgp_fingerprints(True);
	for (i = 0; i < (int)WMGetArrayItemCount(own); i++)
		if (strcasecmp(WMGetFromArray(own, i), fpr) == 0)
			sendKey(fpr, quietlyPublished);
	WMFreeArray(own);
}

/* --- Find Remote Keys ------------------------------------------------------------------------------- */

typedef struct {
	char *fpr;	/* or the key id the server gave */
	char *uid;	/* the first name */
	char *server;
	int algo, length;
	long created;
	Bool revoked, expired;
} Remote;

typedef struct {
	Panel *panel;
	WMArray *found;	/* Remote* */
	WMArray *texts;
	RowList *rows;
	int pending;	/* servers not answered yet */
	char *why;	/* what the last failure said */
	WMLabel *state;
} Results;

static WMArray *openResults;	/* Results*: those still open */

static void freeRemote(void *p)
{
	Remote *r = p;

	wfree(r->fpr);
	wfree(r->uid);
	wfree(r->server);
	wfree(r);
}

static void resultsClosed(void *data)
{
	Results *rs = data;

	WMRemoveFromArray(openResults, rs);
	WMFreeArray(rs->found);
	WMFreeArray(rs->texts);
	wfree(rs->why);
	wfree(rs);
}

/* a text of a row, kept while the rows are shown */
static const char *kept(Results *rs, char *text)
{
	WMAddToArray(rs->texts, text);
	return text;
}

static void remoteRow(void *data, int index, Row *out)
{
	Results *rs = data;
	Remote *r = WMGetFromArray(rs->found, index);
	const char *lt, *gt;

	if (r == NULL)
		return;
	out->icon = "avatar-default";
	lt = r->uid ? strrchr(r->uid, '<') : NULL;
	gt = lt ? strchr(lt, '>') : NULL;
	if (lt && gt && lt > r->uid) {
		const char *end = lt;

		while (end > r->uid && end[-1] == ' ')
			end--;
		out->title = kept(rs, wstrndup(r->uid, (size_t)(end - r->uid)));
		out->subtitle = kept(rs, wstrndup(lt + 1, (size_t)(gt - lt - 1)));
	} else {
		out->title = r->uid ? r->uid : _("(no name given)");
	}
	out->description = kept(rs, wstrprintf("%s \xc2\xb7 %s", r->fpr + (strlen(r->fpr) > 16 ? strlen(r->fpr) - 16 : 0),
					   r->revoked ? _("Revoked") : r->expired ? _("Expired") : r->server));
}

static void imported(int status, const char *output, void *data)
{
	sayOrRefresh(status, output, data);
	if (status == 0)
		WMShowAlertPanel(app.scr, app.win, _("Import"), _("The key was imported into your keyring: check its "
								  "fingerprint with its owner before you trust it."),
				 _("OK"), NULL, NULL, NULL, NULL);
}

static void importRemote(Remote *r)
{
	const char *argv[] = { "gpg", "--batch", "--keyserver", r->server, "--recv-keys", r->fpr, NULL };

	gpgRun(argv, _("Import"), imported);
}

static void importChosen(WMWidget *w, void *data)
{
	Results *rs = WMGetMenuItemRepresentedObject((WMMenuItem *)w);
	int i = rs ? rows_selected(rs->rows) : -1;

	(void)data;
	if (i >= 0)
		importRemote(WMGetFromArray(rs->found, i));
}

static void remoteMenu(void *data, int index, WMMenu *m)
{
	(void)index;
	WMSetMenuItemRepresentedObject(WMAddMenuItem(m, _("Import"), importChosen, NULL), data);
}

static void importClicked(WMWidget *w, void *data)
{
	Results *rs = data;
	int i = rows_selected(rs->rows);

	(void)w;
	if (i < 0)
		gui_error(_("Import"), _("Choose the key to import first."));
	else
		importRemote(WMGetFromArray(rs->found, i));
}

static void importDouble(WMWidget *w, void *data)
{
	importClicked(w, data);
}

typedef struct {
	Results *rs;
	char *server;
} Asking;

/* "pub:FPR:ALGO:LENGTH:CREATED:EXPIRES:FLAGS", its "uid:NAME:..." after it */
static void searched(int status, const char *output, void *data)
{
	Asking *a = data;
	Results *rs = a->rs;
	char *copy, *save = NULL, *line;
	Remote *r = NULL;

	if (WMFindInArray(openResults, NULL, rs) < 0) {
		wfree(a->server);
		wfree(a);
		return;	/* closed meanwhile */
	}
	if (status != 0) {
		wfree(rs->why);
		rs->why = tool_why(output);
	}
	copy = wstrdup(output);
	for (line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *f[8];
		int n = 0;
		char *p = line;

		for (f[n++] = p; *p && n < 8; p++)
			if (*p == ':') {
				*p = 0;
				f[n++] = p + 1;
			}
		if (strcmp(f[0], "pub") == 0 && n > 1) {
			r = wmalloc(sizeof(Remote));
			r->fpr = wstrdup(f[1]);
			r->server = wstrdup(a->server);
			r->algo = n > 2 ? atoi(f[2]) : 0;
			r->length = n > 3 ? atoi(f[3]) : 0;
			r->created = n > 4 ? atol(f[4]) : 0;
			r->revoked = n > 6 && strchr(f[6], 'r') != NULL;
			r->expired = n > 6 && strchr(f[6], 'e') != NULL;
			WMAddToArray(rs->found, r);
		} else if (strcmp(f[0], "uid") == 0 && n > 1 && r && r->uid == NULL) {
			r->uid = unpercent(f[1], strlen(f[1]));
		}
	}
	wfree(copy);
	rows_reload(rs->rows, (int)WMGetArrayItemCount(rs->found));
	if (--rs->pending == 0) {
		char *text = WMGetArrayItemCount(rs->found) ? wstrprintf(_("%d keys found"), (int)WMGetArrayItemCount(rs->found)) :
			     rs->why ? wstrprintf(_("No keys found: %s"), rs->why) : wstrdup(_("No keys found"));

		panel_field_set(rs->panel, rs->state, text);
		wfree(text);
	}
	wfree(a->server);
	wfree(a);
}

typedef struct {
	WMTextField *terms;
	WMButton **where;	/* one for each server */
	int count;
} Finding;

static void findAnswered(Form *f, Bool ok, void *data)
{
	Finding *fd = data;
	char *terms = form_value(fd->terms), *heading;
	Results *rs;
	WMBox *row;
	int i;

	(void)f;
	if (!ok || *terms == 0) {
		wfree(terms);
		wfree(fd->where);
		wfree(fd);
		return;
	}
	rs = wmalloc(sizeof(Results));
	rs->found = WMCreateArrayWithDestructor(16, freeRemote);
	rs->texts = WMCreateArrayWithDestructor(32, wfree);
	heading = wstrprintf(_("Remote keys containing \xe2\x80\x9c%s\xe2\x80\x9d"), terms);
	rs->panel = panel_new(_("Remote Keys"), "network-server", heading,
			      _("Double click on a key to import it into your local keyring, or choose it and Import."));
	wfree(heading);
	rs->state = panel_field(rs->panel, _("Searching"), _("Asking the key servers\xe2\x80\xa6"));
	rs->rows = panel_rows(rs->panel, 8, 24, remoteRow, remoteMenu, rs, _("No keys found yet"));
	WMSetListDoubleAction(rows_list(rs->rows), importDouble, rs);
	row = panel_row(rs->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Import"), importClicked, rs);
	WMMapSubwidgets(row);
	if (openResults == NULL)
		openResults = WMCreateArray(4);
	WMAddToArray(openResults, rs);
	panel_on_close(rs->panel, resultsClosed, rs);
	panel_show(rs->panel);
	for (i = 0; i < fd->count; i++) {
		const char *server = WMGetFromArray(ks.servers, i);
		const char *argv[] = { "gpg", "--batch", "--with-colons", "--keyserver", server, "--search-keys", terms, NULL };
		Asking *a;

		if (!WMGetButtonSelected(fd->where[i]))
			continue;
		a = wmalloc(sizeof(Asking));
		a->rs = rs;
		a->server = wstrdup(server);
		rs->pending++;
		if (!tool_run(argv, NULL, NULL, searched, a)) {
			rs->pending--;
			wfree(a->server);
			wfree(a);
		}
	}
	if (rs->pending == 0)
		panel_field_set(rs->panel, rs->state, _("No key server was chosen to search"));
	wfree(terms);
	wfree(fd->where);
	wfree(fd);
}

void keyservers_find(void)
{
	Finding *fd;
	Form *f;
	int i;

	if (WMGetArrayItemCount(ks.servers) == 0) {
		gui_error(_("Find Remote Keys"), _("No key server is known: add one in the Preferences."));
		preferences_show();
		return;
	}
	fd = wmalloc(sizeof(Finding));
	fd->count = (int)WMGetArrayItemCount(ks.servers);
	fd->where = wmalloc(sizeof(WMButton *) * (size_t)fd->count);
	f = form_new(_("Find Remote Keys"), _("This will find keys for others on the Internet. These keys can then be "
					      "imported into your local key ring."));
	fd->terms = form_text(f, _("Search terms:"), "", False);
	for (i = 0; i < fd->count; i++) {
		char *label = i == 0 ? wstrprintf(_("Where to search: %s"), (char *)WMGetFromArray(ks.servers, i)) :
			      wstrdup(WMGetFromArray(ks.servers, i));

		fd->where[i] = form_check(f, label, True);
		wfree(label);
	}
	form_show(f, _("Search"), findAnswered, fd);
}

/* --- Sync Keys ------------------------------------------------------------------------------------- */

typedef struct {
	Panel *panel;
} Syncing;

static void syncClosed(void *data)
{
	wfree(data);
}

static void synced(int status, const char *output, void *data)
{
	sayOrRefresh(status, output, data);
}

static void syncClicked(WMWidget *w, void *data)
{
	Syncing *s = data;
	char *to = publishTo();
	const char *refresh[] = { "gpg", "--batch", "--refresh-keys", NULL };
	WMArray *own = pgp_fingerprints(True);
	int i;

	(void)w;
	/* the others' changes fetched; then the person's keys sent where the preferences say */
	gpgRun(refresh, _("Sync Keys"), synced);
	for (i = 0; to && i < (int)WMGetArrayItemCount(own); i++)
		sendKey(WMGetFromArray(own, i), quietlyPublished);
	WMFreeArray(own);
	panel_close(s->panel);
}

static void serversClicked(WMWidget *w, void *data)
{
	Syncing *s = data;

	(void)w;
	panel_close(s->panel);
	preferences_show();
}

static void cancelClicked(WMWidget *w, void *data)
{
	Syncing *s = data;

	(void)w;
	panel_close(s->panel);
}

void keyservers_sync(void)
{
	Syncing *s = wmalloc(sizeof(Syncing));
	WMArray *all = pgp_fingerprints(False);
	int count = (int)WMGetArrayItemCount(all);
	char *heading = wstrprintf(count == 1 ? _("%d key is selected for synchronizing") :
						_("%d keys are selected for synchronizing"), count);
	WMBox *row;

	WMFreeArray(all);
	s->panel = panel_new(_("Sync Keys"), "view-refresh", heading,
			     publishTo() ? _("This will publish the keys in your key ring so they\xe2\x80\x99re available for "
					     "others to use. You\xe2\x80\x99ll also get any changes others have made since you "
					     "received their keys.") :
					   _("This will retrieve any changes others have made since you received their keys. No "
					     "key server has been chosen for publishing, so your keys will not be made available "
					     "to others."));
	wfree(heading);
	row = panel_row(s->panel);
	panel_button(row, _("Key Servers"), serversClicked, s);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Cancel"), cancelClicked, s);
	panel_button(row, _("Sync"), syncClicked, s);
	WMMapSubwidgets(row);
	panel_on_close(s->panel, syncClosed, s);
	panel_show(s->panel);
}

/* --- Preferences ---------------------------------------------------------------------------------- */

typedef struct {
	Panel *panel;
	RowList *rows;
	WMPopUpButton *publish;
	WMArray *choices;	/* char*: the servers the publish choice offers, after "none" */
} Prefs;

static Prefs *prefs;	/* the one open */

static void serverRow(void *data, int index, Row *out)
{
	(void)data;
	out->icon = "network-server";
	out->title = WMGetFromArray(ks.servers, index);
	out->description = strncmp(out->title, "ldap", 4) == 0 ? _("LDAP Key Server") : _("HTTP Key Server");
}

static void removeChosen(WMWidget *w, void *data)
{
	int i = prefs ? rows_selected(prefs->rows) : -1;

	(void)w;
	(void)data;
	if (i < 0)
		return;
	WMDeleteFromArray(ks.servers, i);
	writeServers();
	rows_reload(prefs->rows, (int)WMGetArrayItemCount(ks.servers));
}

static void serverMenu(void *data, int index, WMMenu *m)
{
	(void)data;
	(void)index;
	WMAddMenuItem(m, _("Remove"), removeChosen, NULL);
}

static const char *const kinds[] = { "hkps", "hkp", "ldap", "ldaps", NULL };

typedef struct {
	WMPopUpButton *kind;
	WMTextField *url;
} Adding;

static void addAnswered(Form *f, Bool ok, void *data)
{
	Adding *a = data;
	char *url = form_value(a->url), *full;
	int k = WMGetPopUpButtonSelectedItem(a->kind);

	(void)f;
	if (ok && *url) {
		/* the kind chosen, unless the address says its own */
		full = strstr(url, "://") ? wstrdup(url) : wstrprintf("%s://%s", kinds[k >= 0 ? k : 0], url);
		WMAddToArray(ks.servers, full);
		writeServers();
		if (prefs)
			rows_reload(prefs->rows, (int)WMGetArrayItemCount(ks.servers));
	}
	wfree(url);
	wfree(a);
}

static void addClicked(WMWidget *w, void *data)
{
	Adding *a = wmalloc(sizeof(Adding));
	const char *names[5];
	Form *f = form_new(_("Add Key Server"), _("A key server of OpenPGP: its kind and its address."));

	(void)w;
	(void)data;
	names[0] = _("HTTPS Key Server (hkps)");
	names[1] = _("HTTP Key Server (hkp)");
	names[2] = _("LDAP Key Server");
	names[3] = _("LDAP Key Server over TLS");
	names[4] = NULL;
	a->kind = form_choice(f, _("Key Server Type:"), names, 0);
	a->url = form_text(f, _("URL:"), "", False);
	WMSetTextFieldPlaceholder(a->url, "keys.example.org");
	form_show(f, _("Save"), addAnswered, a);
}

static void publishChosen(WMWidget *w, void *data)
{
	int i = WMGetPopUpButtonSelectedItem(prefs->publish);

	(void)w;
	(void)data;
	setPublishTo(i > 0 && i - 1 < (int)WMGetArrayItemCount(prefs->choices) ? WMGetFromArray(prefs->choices, i - 1) : NULL);
}

static void retrieveChosen(WMWidget *w, void *data)
{
	(void)data;
	writeRetrieve(WMGetButtonSelected(w));
}

static void syncChosen(WMWidget *w, void *data)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	(void)data;
	WMSetUDBoolForKey(ud, WMGetButtonSelected(w), AUTOSYNC_KEY);
	WMSynchronizeUserDefaults(ud);
}

static void prefsClosed(void *data)
{
	Prefs *p = data;

	WMFreeArray(p->choices);
	wfree(p);
	if (prefs == p)
		prefs = NULL;
}

void preferences_show(void)
{
	char *to = publishTo();
	const char **names;
	int i, n, chosen = 0;
	WMBox *row;

	if (prefs)
		return;
	prefs = wmalloc(sizeof(Prefs));
	prefs->panel = panel_new(_("Preferences"), "preferences-system", _("Key Servers"),
				 ks.chosen ? _("The servers GnuPG asks: every program that uses it sees the same.") :
					     _("GnuPG's own servers, until you choose yours."));

	panel_tab(prefs->panel, _("Key Servers"));
	prefs->rows = panel_rows(prefs->panel, 5, 24, serverRow, serverMenu, prefs, _("No key server"));
	rows_reload(prefs->rows, (int)WMGetArrayItemCount(ks.servers));
	row = panel_row(prefs->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Add Keyserver\xe2\x80\xa6"), addClicked, NULL);
	WMMapSubwidgets(row);

	panel_tab(prefs->panel, _("Key Synchronization"));
	n = (int)WMGetArrayItemCount(ks.servers);
	prefs->choices = WMCreateArrayWithDestructor(4, wfree);
	names = wmalloc(sizeof(char *) * ((size_t)n + 3));
	names[0] = _("None: Don\xe2\x80\x99t publish keys");
	for (i = 0; i < n; i++) {
		WMAddToArray(prefs->choices, wstrdup(WMGetFromArray(ks.servers, i)));
		names[i + 1] = WMGetFromArray(prefs->choices, i);
		if (to && strcmp(to, names[i + 1]) == 0)
			chosen = i + 1;
	}
	/* one chosen before, no longer in the list: still where the keys go */
	if (to && chosen == 0) {
		WMAddToArray(prefs->choices, wstrdup(to));
		names[n + 1] = WMGetFromArray(prefs->choices, n);
		chosen = ++n;
	}
	names[n + 1] = NULL;
	prefs->publish = panel_choice(prefs->panel, _("Publish keys to"), names, chosen, publishChosen, NULL);
	wfree(names);
	panel_switch(prefs->panel, _("Automatically retrieve keys from key servers"), ks.retrieve, retrieveChosen, NULL);
	panel_switch(prefs->panel, _("Automatically synchronize modified keys with key servers"), autoSync(), syncChosen, NULL);
	panel_on_close(prefs->panel, prefsClosed, prefs);
	panel_show(prefs->panel);
}
