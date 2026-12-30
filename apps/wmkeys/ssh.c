/*
 * ssh.c -- the page of the SSH keys
 *
 * The keys of ~/.ssh: each a private key with its public one beside it
 * (NAME and NAME.pub), as OpenSSH reads them. Made (Ed25519, ECDSA,
 * RSA), imported (a private key copied in, its public one derived),
 * shown (its fingerprint and picture), its public key copied or saved,
 * the private one saved elsewhere, its passphrase changed, put on a
 * server (ssh-copy-id: the server's password asked in a window),
 * deleted. All of it by ssh-keygen, the passphrases through the askpass
 * of wmkeys (tools.c).
 *
 * The list is read again when ~/.ssh changes (its events), whatever
 * program changed it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_KEY (64u << 10)

typedef struct {
	char *path;	/* the private key; NULL when only the public one is there */
	char *pub;	/* NAME.pub */
	char *type, *comment;
	char *name;	/* its file's name */
} Key;

static struct {
	Place place;
	WMArray *keys;	/* Key*, the place's rows */
	Key *current;	/* the key of the panel acted on */
	void *watch;	/* ~/.ssh watched: its changes read again */
} ssh;

static void freeKey(void *p)
{
	Key *k = p;

	wfree(k->path);
	wfree(k->pub);
	wfree(k->type);
	wfree(k->comment);
	wfree(k->name);
	wfree(k);
}

static char *sshDir(void)
{
	const char *home = getenv("HOME");

	return wstrprintf("%s/.ssh", home ? home : "");
}

static int byName(const void *a, const void *b)
{
	const Key *x = *(Key *const *)a, *y = *(Key *const *)b;

	return strcmp(x->pub, y->pub);
}

/* the kind of a key as the person reads it */
static const char *kindOf(const char *type)
{
	if (type == NULL)
		return "?";
	if (strcmp(type, "ssh-ed25519") == 0)
		return "Ed25519";
	if (strncmp(type, "ecdsa-", 6) == 0)
		return "ECDSA";
	if (strcmp(type, "ssh-rsa") == 0)
		return "RSA";
	if (strncmp(type, "sk-", 3) == 0)
		return _("security key");
	return type;
}

static void sshRefresh(void)
{
	char *dir = sshDir();
	DIR *d = opendir(dir);
	struct dirent *e;
	int i;

	WMEmptyArray(ssh.keys);
	while (d && (e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		char *pub, *text, *save = NULL, *type, *body, *comment;
		Key *k;
		struct stat st;

		if (n < 5 || strcmp(e->d_name + n - 4, ".pub") != 0 || e->d_name[0] == '.')
			continue;
		pub = wstrprintf("%s/%s", dir, e->d_name);
		if ((text = gui_read_file(pub, MAX_KEY)) == NULL) {
			wfree(pub);
			continue;
		}
		type = strtok_r(text, " \t\r\n", &save);
		body = type ? strtok_r(NULL, " \t\r\n", &save) : NULL;
		comment = body ? strtok_r(NULL, "\r\n", &save) : NULL;
		k = wmalloc(sizeof(Key));
		k->pub = pub;
		k->type = wstrdup(type ? type : "");
		k->comment = wstrdup(comment ? comment : "");
		k->path = wstrndup(pub, strlen(pub) - 4);
		if (stat(k->path, &st) != 0) {
			wfree(k->path);
			k->path = NULL;
		}
		WMAddToArray(ssh.keys, k);
		wfree(text);
	}
	if (d)
		closedir(d);
	wfree(dir);
	WMSortArray(ssh.keys, byName);
	for (i = 0; i < (int)WMGetArrayItemCount(ssh.keys); i++) {
		Key *k = WMGetFromArray(ssh.keys, i);
		const char *name = strrchr(k->pub, '/') + 1;

		k->name = wstrndup(name, strlen(name) - 4);
	}
	view_changed(&ssh.place);
}

static Key *sshKey(void)
{
	return ssh.current;
}

/* a run that only has to work: the list read again, what failed said */
static void ranThenRefresh(int status, const char *output, void *data)
{
	if (status != 0) {
		char *why = tool_why(output);

		gui_error(data, why);
		wfree(why);
	}
	wfree(data);
	sshRefresh();
}

static void cannotStart(const char *title)
{
	gui_error(title, _("The program could not be started: is OpenSSH installed?"));
}

/* --- making a key, as Seahorse's New Secure Shell Key -------------------------------------------- */

static const struct {
	const char *label, *type, *bits;
} kindsOf[] = {
	{ N_("Ed25519"), "ed25519", NULL },
	{ N_("ECDSA 256 bits"), "ecdsa", "256" },
	{ N_("ECDSA 384 bits"), "ecdsa", "384" },
	{ N_("ECDSA 521 bits"), "ecdsa", "521" },
	{ N_("RSA 2048 bits"), "rsa", "2048" },
	{ N_("RSA 3072 bits"), "rsa", "3072" },
	{ N_("RSA 4096 bits"), "rsa", "4096" },
};
#define KINDS ((int)(sizeof(kindsOf) / sizeof(kindsOf[0])))

typedef struct {
	WMPopUpButton *kind;
	WMTextField *comment, *pass, *again;
	WMButton *setUp;
} Making;

typedef struct {
	char *path;
	Bool setUp;
} Made;

static void sshCopyId(WMWidget *w, void *data);

static void keyMade(int status, const char *output, void *data)
{
	Made *m = data;

	if (status != 0) {
		char *why = tool_why(output);

		gui_error(_("Couldn\xe2\x80\x99t generate Secure Shell key"), why);
		wfree(why);
	} else if (m->setUp) {
		/* the computer that is to know it, asked at once */
		static Key made;

		wfree(made.path);
		wfree(made.pub);
		made.path = wstrdup(m->path);
		made.pub = wstrprintf("%s.pub", m->path);
		ssh.current = &made;
		sshCopyId(NULL, NULL);
	}
	sshRefresh();
	wfree(m->path);
	wfree(m);
}

/* the file the key goes in: id_TYPE, or id_TYPE_2... when it is taken */
static char *freeName(const char *dir, const char *type)
{
	struct stat st;
	char *path = wstrprintf("%s/id_%s", dir, type);
	int n = 2;

	while (stat(path, &st) == 0) {
		wfree(path);
		path = wstrprintf("%s/id_%s_%d", dir, type, n++);
	}
	return path;
}

static void madeKey(Form *f, Bool ok, void *data)
{
	Making *m = data;
	char *comment = form_value(m->comment), *pass = form_value(m->pass), *again = form_value(m->again);
	char *dir = sshDir();
	int kind = WMGetPopUpButtonSelectedItem(m->kind);

	(void)f;
	if (kind < 0 || kind >= KINDS)
		kind = 0;
	if (ok && strcmp(pass, again) != 0) {
		gui_error(_("New Secure Shell Key"), _("The passphrases differ."));
	} else if (ok) {
		const char *argv[12], *answers[3];
		Made *made = wmalloc(sizeof(Made));
		int n = 0;

		mkdir(dir, 0700);
		made->path = freeName(dir, kindsOf[kind].type);
		made->setUp = WMGetButtonSelected(m->setUp);
		argv[n++] = "ssh-keygen";
		argv[n++] = "-q";
		argv[n++] = "-t";
		argv[n++] = kindsOf[kind].type;
		if (kindsOf[kind].bits) {
			argv[n++] = "-b";
			argv[n++] = kindsOf[kind].bits;
		}
		argv[n++] = "-C";
		argv[n++] = comment;
		argv[n++] = "-f";
		argv[n++] = made->path;
		argv[n] = NULL;
		answers[0] = pass;
		answers[1] = pass;
		answers[2] = NULL;
		if (!tool_run(argv, NULL, answers, keyMade, made)) {
			cannotStart(_("New Secure Shell Key"));
			wfree(made->path);
			wfree(made);
		}
	}
	memset(pass, 0, strlen(pass));
	memset(again, 0, strlen(again));
	wfree(comment);
	wfree(pass);
	wfree(again);
	wfree(dir);
	wfree(m);
}

static void sshNew(WMWidget *w, void *data)
{
	const char *kinds[KINDS + 1];
	Making *m = wmalloc(sizeof(Making));
	Form *f = form_new(_("New Secure Shell Key"), _("A Secure Shell (SSH) key lets you connect securely to other "
							"computers."));
	int i;

	(void)w;
	(void)data;
	for (i = 0; i < KINDS; i++)
		kinds[i] = _(kindsOf[i].label);
	kinds[KINDS] = NULL;
	m->comment = form_text(f, _("Description:"), "", False);
	WMSetTextFieldPlaceholder(m->comment, _("Your email address, or a reminder of what this key is for."));
	m->kind = form_choice(f, _("Encryption Type:"), kinds, 0);
	m->pass = form_text(f, _("Passphrase:"), "", True);
	m->again = form_text(f, _("Confirm:"), "", True);
	m->setUp = form_check(f, _("Set up a computer to recognize the new key afterwards"), False);
	form_show(f, _("Generate"), madeKey, m);
}

/* --- what is done with one ----------------------------------------------------------------- */

static void shownFingerprint(int status, const char *output, void *data)
{
	char *title = data;

	if (status != 0) {
		char *why = tool_why(output);

		gui_error(title, why);
		wfree(why);
	} else {
		WMAlertPanel *p = WMShowAlertPanel(app.scr, app.win, title, output, _("Close"), NULL, NULL, NULL, NULL);

		(void)p;
	}
	wfree(title);
}

static void sshDetails(WMWidget *w, void *data)
{
	Key *k = sshKey();
	const char *argv[] = { "ssh-keygen", "-l", "-v", "-f", NULL, NULL };

	(void)w;
	(void)data;
	if (k == NULL)
		return;
	argv[4] = k->pub;
	if (!tool_run(argv, NULL, NULL, shownFingerprint, wstrdup(strrchr(k->pub, '/') + 1)))
		cannotStart(_("Details"));
}

static void sshCopyPublic(WMWidget *w, void *data)
{
	Key *k = sshKey();
	char *text, *end;

	(void)w;
	(void)data;
	if (k == NULL || (text = gui_read_file(k->pub, MAX_KEY)) == NULL)
		return;
	for (end = text + strlen(text); end > text && (end[-1] == '\n' || end[-1] == '\r'); end--)
		end[-1] = 0;
	gui_copy(text);
	wfree(text);
}

static Bool copyFile(const char *from, const char *to, mode_t mode)
{
	char *text = gui_read_file(from, MAX_KEY);
	int fd;
	Bool ok;
	size_t len;

	if (text == NULL)
		return False;
	len = strlen(text);
	fd = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	ok = fd >= 0 && write(fd, text, len) == (ssize_t)len;
	if (fd >= 0) {
		fchmod(fd, mode);
		ok = close(fd) == 0 && ok;
	}
	memset(text, 0, len);
	wfree(text);
	return ok;
}

static void sshExport(WMWidget *w, void *data)
{
	Key *k = sshKey();
	Bool private = data != NULL;
	char *to;

	(void)w;
	if (k == NULL || (private && k->path == NULL))
		return;
	to = gui_save_file(private ? _("Save the Private Key") : _("Save the Public Key"), NULL,
			   strrchr(private ? k->path : k->pub, '/') + 1);
	if (to && !copyFile(private ? k->path : k->pub, to, private ? 0600 : 0644))
		gui_error(_("Export"), _("The file could not be written"));
	wfree(to);
}

static void sshPassphrase(WMWidget *w, void *data)
{
	Key *k = sshKey();
	const char *argv[] = { "ssh-keygen", "-p", "-f", NULL, NULL };

	(void)w;
	(void)data;
	if (k == NULL || k->path == NULL)
		return;
	argv[3] = k->path;
	/* its questions (the old passphrase, the new one twice) asked as ssh-keygen words them */
	if (!tool_run(argv, NULL, NULL, ranThenRefresh, wstrdup(_("Change Passphrase"))))
		cannotStart(_("Change Passphrase"));
}

typedef struct {
	char *pub;
	WMTextField *where, *port;
} Copying;

static void copiedToServer(int status, const char *output, void *data)
{
	if (status == 0) {
		WMShowAlertPanel(app.scr, app.win, _("Set Up on a Server"), _("The key was added to the server: ssh signs in "
									     "with it now."), _("OK"), NULL, NULL, NULL, NULL);
		wfree(data);
	} else {
		ranThenRefresh(status, output, data);
	}
}

static void copyAnswered(Form *f, Bool ok, void *data)
{
	Copying *c = data;
	char *where = form_value(c->where), *port = form_value(c->port);

	(void)f;
	if (ok && *where) {
		const char *argv[] = { "ssh-copy-id", "-i", c->pub, "-p", *port ? port : "22", where, NULL };

		if (!tool_run(argv, NULL, NULL, copiedToServer, wstrdup(_("Set Up on a Server"))))
			cannotStart(_("Set Up on a Server"));
	}
	wfree(where);
	wfree(port);
	wfree(c->pub);
	wfree(c);
}

static void sshCopyId(WMWidget *w, void *data)
{
	Key *k = sshKey();
	Copying *c;
	Form *f;

	(void)w;
	(void)data;
	if (k == NULL)
		return;
	c = wmalloc(sizeof(Copying));
	c->pub = wstrdup(k->pub);
	f = form_new(_("Set Up on a Server"), _("The public key is added to the server's authorized keys; its password "
						"is asked once, in a window."));
	c->where = form_text(f, _("Server:"), "", False);
	WMSetTextFieldPlaceholder(c->where, _("user@host"));
	c->port = form_text(f, _("Port:"), "22", False);
	form_show(f, _("Set Up"), copyAnswered, c);
}

static void deleteAnswered(WMAlertPanel *panel, int result, void *data)
{
	char *pub = data;

	(void)panel;
	if (result == WAPRDefault) {
		char *path = wstrndup(pub, strlen(pub) - 4);

		unlink(path);
		unlink(pub);
		wfree(path);
		sshRefresh();
	}
	wfree(pub);
}

static void sshDelete(WMWidget *w, void *data)
{
	Key *k = sshKey();
	char *text;

	(void)w;
	(void)data;
	if (k == NULL)
		return;
	text = wstrprintf(_("The key \"%s\" is deleted, its private half too: the servers that know only it can no "
			    "longer be reached with it."), strrchr(k->pub, '/') + 1);
	WMShowAlertPanel(app.scr, app.win, _("Delete SSH Key"), text, _("Delete"), _("Cancel"), NULL, deleteAnswered,
			 wstrdup(k->pub));
	wfree(text);
}

/* --- importing ------------------------------------------------------------------------------ */

static void derivedPublic(int status, const char *output, void *data)
{
	char *pub = data;
	const char *line = output, *found = NULL;

	/* the public key: the line that starts as one */
	while (line && *line) {
		if (strncmp(line, "ssh-", 4) == 0 || strncmp(line, "ecdsa-", 6) == 0 || strncmp(line, "sk-", 3) == 0)
			found = line;
		line = strchr(line, '\n');
		if (line)
			line++;
	}
	if (status != 0 || found == NULL) {
		char *path = wstrndup(pub, strlen(pub) - 4);
		char *why = tool_why(output);

		unlink(path);	/* not a key we can read: not kept */
		gui_error(_("Import SSH Key"), why);
		wfree(why);
		wfree(path);
	} else {
		size_t len = strcspn(found, "\n");
		char *text = wstrprintf("%.*s\n", (int)len, found);

		if (!gui_write_private(pub, text))
			gui_error(_("Import SSH Key"), _("The file could not be written"));
		chmod(pub, 0644);
		wfree(text);
	}
	wfree(pub);
	sshRefresh();
}

void ssh_import(const char *given)
{
	char *from = given ? wstrdup(given) : gui_open_file(_("Import a Private SSH Key"), NULL), *dir = sshDir(), *to;
	const char *argv[] = { "ssh-keygen", "-y", "-f", NULL, NULL };
	struct stat st;

	if (from == NULL) {
		wfree(dir);
		return;
	}
	mkdir(dir, 0700);
	to = wstrprintf("%s/%s", dir, strrchr(from, '/') ? strrchr(from, '/') + 1 : from);
	if (stat(to, &st) == 0) {
		gui_error(_("Import SSH Key"), _("A key of that name is there already."));
	} else if (!copyFile(from, to, 0600)) {
		gui_error(_("Import SSH Key"), _("The file could not be copied"));
	} else {
		argv[3] = to;
		if (!tool_run(argv, NULL, NULL, derivedPublic, wstrprintf("%s.pub", to)))
			cannotStart(_("Import SSH Key"));
	}
	wfree(from);
	wfree(to);
	wfree(dir);
}

static void sshAgentAdded(int status, const char *output, void *data)
{
	if (status != 0)
		ranThenRefresh(status, output, data);
	else
		wfree(data);
}

static void sshAddToAgent(WMWidget *w, void *data)
{
	Key *k = sshKey();
	const char *argv[] = { "ssh-add", NULL, NULL };

	(void)w;
	(void)data;
	if (k == NULL || k->path == NULL)
		return;
	argv[1] = k->path;
	if (!tool_run(argv, NULL, NULL, sshAgentAdded, wstrdup(_("Add to the Agent"))))
		cannotStart(_("Add to the Agent"));
}

/* --- the place and a key's panel ------------------------------------------------------------------ */

static int sshCount(Place *p)
{
	(void)p;
	return (int)WMGetArrayItemCount(ssh.keys);
}

static void sshRow(Place *p, int i, Row *out)
{
	Key *k = WMGetFromArray(ssh.keys, i);

	(void)p;
	out->icon = "network-server";
	out->title = *k->comment ? k->comment : k->name;
	out->subtitle = *k->comment ? k->name : NULL;
	out->description = k->path ? _("Secure Shell key") : _("Public Secure Shell key");
}

typedef struct {
	Panel *panel;
	Key *key;	/* a copy: the list may be read again meanwhile */
	WMLabel *size, *fingerprint;
	WMButton *remote;
	char *name;	/* the comment as it was: changed when the field is left */
	WMTextField *comment;
} KeyPanel;

typedef struct {
	KeyPanel *kp;
	WMAction *action;
	void *arg;
	Bool closes;
} Act;

static WMArray *acts;	/* Act*, freed with their panel */
static WMArray *keyPanels;	/* KeyPanel*: those open */

static Key *copyKey(Key *k)
{
	Key *c = wmalloc(sizeof(Key));

	c->path = k->path ? wstrdup(k->path) : NULL;
	c->pub = wstrdup(k->pub);
	c->type = wstrdup(k->type);
	c->comment = wstrdup(k->comment);
	c->name = wstrdup(k->name);
	return c;
}

static void keyPanelClosed(void *data)
{
	KeyPanel *kp = data;
	int i;

	for (i = (int)WMGetArrayItemCount(acts) - 1; i >= 0; i--)
		if (((Act *)WMGetFromArray(acts, i))->kp == kp)
			WMDeleteFromArray(acts, i);
	WMRemoveNotificationObserver(kp);
	WMRemoveFromArray(keyPanels, kp);
	if (ssh.current == kp->key)
		ssh.current = NULL;
	freeKey(kp->key);
	wfree(kp->name);
	wfree(kp);
}

/* a button or a menu entry of the panel: the action done on its key */
static void acted(WMWidget *w, void *data)
{
	Act *a = data;
	KeyPanel *kp = a->kp;

	ssh.current = kp->key;
	a->action(w, a->arg);
	if (a->closes)
		panel_close(kp->panel);
}

static Act *newAct(KeyPanel *kp, WMAction *action, void *arg, Bool closes)
{
	Act *a = wmalloc(sizeof(Act));

	a->kp = kp;
	a->action = action;
	a->arg = arg;
	a->closes = closes;
	WMAddToArray(acts, a);
	return a;
}

static WMButton *actButton(WMBox *row, KeyPanel *kp, const char *text, WMAction *action, void *arg, Bool closes)
{
	return panel_button(row, text, acted, newAct(kp, action, arg, closes));
}

static void actItem(KeyPanel *kp, const char *text, WMAction *action, void *arg, Bool closes)
{
	panel_action(kp->panel, text, acted, newAct(kp, action, arg, closes));
}

/* "256 SHA256:... comment (ED25519)": its size and fingerprint shown */
static void described(int status, const char *output, void *data)
{
	KeyPanel *kp = data;
	char size[16] = "", fpr[128] = "";

	if (WMGetFirstInArray(keyPanels, kp) < 0)
		return;	/* closed meanwhile */
	if (status == 0 && sscanf(output, "%15s %127s", size, fpr) == 2) {
		panel_field_set(kp->panel, kp->size, size);
		panel_field_set(kp->panel, kp->fingerprint, fpr);
	}
}

/* --- remote access: the public key in this computer's authorized keys ------------------------------ */

static char *authorizedPath(void)
{
	char *dir = sshDir(), *path = wstrprintf("%s/authorized_keys", dir);

	wfree(dir);
	return path;
}

/* the key's line, its type and base64 (what tells it apart) */
static char *publicLine(Key *k)
{
	char *text = gui_read_file(k->pub, MAX_KEY), *end;

	if (text == NULL)
		return NULL;
	for (end = text + strlen(text); end > text && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '); end--)
		end[-1] = 0;
	return text;
}

static Bool sameKey(const char *a, const char *b)
{
	const char *sa = strchr(a, ' '), *sb = strchr(b, ' ');
	size_t la, lb;

	if (sa == NULL || sb == NULL)
		return False;
	sa++;
	sb++;
	la = strcspn(sa, " \n");
	lb = strcspn(sb, " \n");
	return la == lb && memcmp(sa, sb, la) == 0 && strncmp(a, b, (size_t)(sa - a)) == 0;
}

static Bool authorized(Key *k)
{
	char *path = authorizedPath(), *all = gui_read_file(path, MAX_KEY * 16), *line = publicLine(k), *at, *save = NULL;
	Bool found = False;

	for (at = all ? strtok_r(all, "\n", &save) : NULL; at && line && !found; at = strtok_r(NULL, "\n", &save))
		found = sameKey(at, line);
	wfree(path);
	wfree(all);
	wfree(line);
	return found;
}

static void remoteChosen(WMWidget *w, void *data)
{
	KeyPanel *kp = data;
	char *path = authorizedPath(), *all = gui_read_file(path, MAX_KEY * 16), *line = publicLine(kp->key);
	char *out, *at, *save = NULL;
	Bool on = WMGetButtonSelected(kp->remote);

	(void)w;
	if (line == NULL) {
		gui_error(_("Remote Access"), _("The public key could not be read"));
	} else {
		/* the others' lines kept as they are; this one added or taken away */
		out = wstrdup("");
		for (at = all ? strtok_r(all, "\n", &save) : NULL; at; at = strtok_r(NULL, "\n", &save))
			if (!sameKey(at, line))
				out = wstrappend(wstrappend(out, at), "\n");
		if (on)
			out = wstrappend(wstrappend(out, line), "\n");
		if (!gui_write_private(path, out))
			gui_error(_("Remote Access"), _("The authorized keys could not be written"));
		wfree(out);
	}
	WMSetButtonSelected(kp->remote, authorized(kp->key));
	wfree(path);
	wfree(all);
	wfree(line);
}

/* --- its comment, changed in place ---------------------------------------------------------------- */

static void commentChanged(void *observer, WMNotification *n)
{
	KeyPanel *kp = observer;
	char *text;

	if ((int)(intptr_t)WMGetNotificationClientData(n) != WMReturnTextMovement &&
	    (int)(intptr_t)WMGetNotificationClientData(n) != WMTabTextMovement)
		return;
	text = WMGetTextFieldText(kp->comment);
	if (kp->key->path && strcmp(text, kp->name) != 0) {
		const char *argv[] = { "ssh-keygen", "-c", "-C", text, "-f", kp->key->path, NULL };

		/* the passphrase, when it has one, asked by ssh-keygen in a window */
		if (!tool_run(argv, NULL, NULL, ranThenRefresh, wstrdup(_("Name"))))
			cannotStart(_("Name"));
		wfree(kp->name);
		kp->name = wstrdup(text);
	}
	wfree(text);
}

static void sshOpen(Place *p, int i)
{
	Key *k = WMGetFromArray(ssh.keys, i);
	KeyPanel *kp = wmalloc(sizeof(KeyPanel));
	const char *argv[] = { "ssh-keygen", "-l", "-f", NULL, NULL };
	char *pub;
	WMBox *row;

	(void)p;
	kp->key = copyKey(k);
	kp->name = wstrdup(k->comment);
	kp->panel = panel_new(_("Secure Shell Key"), "network-server", *k->comment ? k->comment : k->name,
			      k->path ? _("Use your SSH key to connect to other computers") : _("Only its public half is here"));
	panel_tab(kp->panel, _("Key"));
	if (k->path) {
		kp->comment = panel_entry(kp->panel, _("Name"), k->comment, False);
		WMAddNotificationObserver(commentChanged, kp, WMTextDidEndEditingNotification, kp->comment);
	} else {
		panel_field(kp->panel, _("Name"), k->comment);
	}
	panel_field(kp->panel, _("Algorithm"), kindOf(k->type));
	kp->size = panel_field(kp->panel, _("Key size"), "");
	panel_field(kp->panel, _("Location"), k->path ? k->path : k->pub);
	kp->fingerprint = panel_field(kp->panel, _("Fingerprint"), "");

	panel_tab(kp->panel, _("Public Key"));
	pub = publicLine(k);
	panel_text(kp->panel, pub ? pub : "", 6);
	wfree(pub);
	row = panel_row(kp->panel);
	WMAddBoxSpace(row, 0, True);
	actButton(row, kp, _("Copy to clipboard"), sshCopyPublic, NULL, False);
	WMMapSubwidgets(row);

	panel_tab(kp->panel, _("Remote Access"));
	kp->remote = panel_switch(kp->panel, _("Allow access remotely with this key"), authorized(k), remoteChosen, kp);
	if (k->path) {
		row = panel_row(kp->panel);
		{
			WMLabel *l = WMCreateLabel(row);

			panel_plain(l);
			WMSetLabelText(l, _("Configure a remote server to accept this key"));
			WMAddBoxWidget(row, l, True, True);
		}
		actButton(row, kp, _("Configure\xe2\x80\xa6"), sshCopyId, NULL, False);
		WMMapSubwidgets(row);
	}

	/* its menu, as Seahorse's: then what OpenSSH can do more */
	if (k->path)
		actItem(kp, _("Change Passphrase"), sshPassphrase, NULL, False);
	actItem(kp, _("Export\xe2\x80\xa6"), sshExport, NULL, False);
	if (k->path) {
		actItem(kp, _("Export Private Key\xe2\x80\xa6"), sshExport, (void *)&ssh, False);
		actItem(kp, _("Add to the Agent"), sshAddToAgent, NULL, False);
	}
	actItem(kp, _("Fingerprint Details"), sshDetails, NULL, False);
	panel_action(kp->panel, NULL, NULL, NULL);
	actItem(kp, _("Delete"), sshDelete, NULL, True);

	if (keyPanels == NULL)
		keyPanels = WMCreateArray(4);
	WMAddToArray(keyPanels, kp);
	panel_on_close(kp->panel, keyPanelClosed, kp);
	panel_show(kp->panel);
	argv[3] = k->pub;
	tool_run(argv, NULL, NULL, described, kp);
}

/* --- the item menu's: as the panel's, on the row's key ----------------------------------------- */

static Key *rowKey;	/* the key the item menu acts on, kept apart from the list */

static void onRow(int i, WMAction *action, void *arg)
{
	Key *k = WMGetFromArray(ssh.keys, i);

	if (k == NULL)
		return;
	if (rowKey)
		freeKey(rowKey);
	rowKey = copyKey(k);
	ssh.current = rowKey;
	action(NULL, arg);
}

static void sshExportItem(Place *p, int i)
{
	(void)p;
	onRow(i, sshExport, NULL);
}

static void sshDeleteItem(Place *p, int i)
{
	(void)p;
	onRow(i, sshDelete, NULL);
}

static void sshRemoteSetup(Place *p, int i)
{
	Key *k = WMGetFromArray(ssh.keys, i);

	(void)p;
	if (k && k->path)
		onRow(i, sshCopyId, NULL);
}

void ssh_new(void)
{
	sshNew(NULL, NULL);
}

static void folderChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)name;
	(void)what;
	(void)data;
	sshRefresh();
}

void ssh_start(void)
{
	char *dir = sshDir();

	ssh.keys = WMCreateArrayWithDestructor(8, freeKey);
	acts = WMCreateArrayWithDestructor(8, wfree);
	ssh.place.section = SECTION_KEYS;
	ssh.place.name = wstrdup(_("OpenSSH Keys"));
	ssh.place.icon = "network-server";
	ssh.place.empty = _("No Secure Shell key yet: + then Secure Shell Key");
	ssh.place.count = sshCount;
	ssh.place.row = sshRow;
	ssh.place.open = sshOpen;
	ssh.place.export_item = sshExportItem;
	ssh.place.delete_item = sshDeleteItem;
	ssh.place.remote_setup = sshRemoteSetup;
	ssh.place.make = ssh_new;
	view_add_place(&ssh.place);
	/* its changes, by whatever program, as they happen */
	mkdir(dir, 0700);
	ssh.watch = WMWatchFolder(dir, folderChanged, NULL);
	wfree(dir);
	sshRefresh();
}
