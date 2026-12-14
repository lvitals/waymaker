/*
 * gui.c -- the keyrings, the accounts, the agents; what the pages share
 *
 * Passwords: a place for each keyring of the Secret Service (WSecrets.h:
 * wmsecrets, or any keyring of the standard), its items in rows; an item
 * opened shows its panel (its name and password, shown or copied,
 * changed; its attributes; deleted). A keyring's own menu unlocks or
 * locks it, makes it the default, changes its password, deletes it.
 *
 * Accounts and Agents: the sealed items (their secrets the broker's
 * alone; the window sees their attributes). An account is the OAuth
 * client of a provider and the profiles authorized with it: imported,
 * authorized in the browser, tested, revoked. An agent's access is a
 * grant of one account and profile, asked for (the person allows it in
 * the broker's own window), revoked; the log of what the agents took.
 *
 * Everything is asked without waiting: the answers come in the main
 * loop; the keyring's signals refresh what is shown.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define FIELD_LETTERS 36
#define FORM_LABEL_MAX 26	/* letters: a longer name of a field wraps */
#define MAX_JSON (256u << 10)

App app;

/* --- what the pages share ------------------------------------------------------------------ */

void gui_error(const char *title, const char *why)
{
	WMShowAlertPanel(app.scr, app.win, title, why ? why : _("It failed"), _("OK"), NULL, NULL, NULL, NULL);
}

static char *clip;	/* what is on the clipboard while it is ours */

static WMData *convertClip(WMView *view, WMSelectionType selection, const char *type, void *cdata)
{
	(void)view;
	(void)selection;
	(void)type;
	(void)cdata;
	return clip ? WMCreateDataWithBytes(clip, (unsigned)strlen(clip)) : NULL;
}

static void lostClip(WMView *view, WMSelectionType selection, void *data)
{
	(void)view;
	(void)selection;
	(void)data;
	if (clip) {
		memset(clip, 0, strlen(clip));	/* a password: gone once another copy took its place */
		wfree(clip);
	}
	clip = NULL;
}

void gui_copy(const char *text)
{
	static const char *const types[] = { "text/plain;charset=utf-8", "text/plain", "UTF8_STRING", NULL };
	static WMSelectionProcs procs = { convertClip, lostClip, NULL };

	lostClip(NULL, WMSelectionClipboard, NULL);
	clip = wstrdup(text);
	WMCreateSelectionHandlerWithTypes(WMWidgetView(app.win), WMSelectionClipboard, &procs, NULL, types);
}

char *gui_read_file(const char *path, size_t max)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	char *text;
	size_t have = 0;

	if (fd < 0)
		return NULL;
	text = wmalloc(max + 1);
	for (;;) {
		ssize_t n = read(fd, text + have, max - have);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		have += (size_t)n;
		if (have == max)
			break;
	}
	close(fd);
	text[have] = 0;
	return text;
}

Bool gui_write_private(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	size_t len = strlen(text);
	Bool ok;

	if (fd < 0)
		return False;
	fchmod(fd, 0600);
	ok = write(fd, text, len) == (ssize_t)len;
	return close(fd) == 0 && ok;
}

char *gui_open_file(const char *title, const char *folder)
{
	WMOpenPanel *panel = WMGetOpenPanel(app.scr);

	if (panel == NULL)
		return NULL;
	/* the title on its window; no name proposed: a file is chosen */
	if (title)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	if (WMRunModalFilePanelForDirectory(panel, app.win, folder ? folder : getenv("HOME"), NULL, NULL))
		return WMGetFilePanelFileName(panel);
	return NULL;
}

char *gui_choose_folder(const char *title)
{
	WMOpenPanel *panel = WMGetOpenPanel(app.scr);
	char *path = NULL;

	if (panel == NULL)
		return NULL;
	if (title)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	/* folders only, this once: the panel is shared, files chosen again after */
	WMSetFilePanelCanChooseDirectories(panel, True);
	WMSetFilePanelCanChooseFiles(panel, False);
	if (WMRunModalFilePanelForDirectory(panel, app.win, getenv("HOME"), NULL, NULL))
		path = WMGetFilePanelFileName(panel);
	WMSetFilePanelCanChooseFiles(panel, True);
	WMSetFilePanelCanChooseDirectories(panel, False);
	return path;
}

char *gui_save_file(const char *title, const char *folder, const char *name)
{
	WMSavePanel *panel = WMGetSavePanel(app.scr);

	if (panel == NULL)
		return NULL;
	/* the title on its window, the name proposed in its field */
	if (title)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	if (WMRunModalFilePanelForDirectory(panel, app.win, folder ? folder : getenv("HOME"), name, NULL))
		return WMGetFilePanelFileName(panel);
	return NULL;
}

const char *gui_date(long when)
{
	static char buf[4][32];
	static int which;
	time_t t = (time_t)when;
	struct tm tm;

	if (when <= 0)
		return "-";
	which = (which + 1) % 4;
	localtime_r(&t, &tm);
	strftime(buf[which], sizeof(buf[which]), "%Y-%m-%d %H:%M", &tm);
	return buf[which];
}

/* --- forms: a few fields asked in a window ------------------------------------------------- */

struct Form {
	WMWindow *win;
	WMBox *box;
	WMButton *ok, *cancel;
	FormDone *done;
	void *data;
	WMArray *secure;	/* the secure fields: wiped when it closes */
	WMArray *labels;	/* WMLabel*: the names of its fields, and the empty ones its checks begin with */
};

static void formClose(Form *f, Bool ok)
{
	int i;

	f->done(f, ok, f->data);
	for (i = 0; i < (int)WMGetArrayItemCount(f->secure); i++)
		WMSetTextFieldText(WMGetFromArray(f->secure, i), "");
	WMFreeArray(f->secure);
	WMFreeArray(f->labels);
	WMUnmapWidget(f->win);
	WMDestroyWidget(f->win);
	wfree(f);
}

static void formOk(WMWidget *w, void *data)
{
	(void)w;
	formClose(data, True);
}

static void formCancel(WMWidget *w, void *data)
{
	(void)w;
	formClose(data, False);
}

Form *form_new(const char *title, const char *message)
{
	Form *f = wmalloc(sizeof(Form));

	f->win = WMCreateWindowWithStyle(app.scr, "wmkeys-form", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowTitle(f->win, title);
	WMSetWindowCloseAction(f->win, formCancel, f);
	f->box = WMCreateWindowBox(f->win);
	f->secure = WMCreateArray(2);
	f->labels = WMCreateArray(6);
	{
		/* the program's icon beside what is asked, as its panels and alerts have it */
		WMBox *head = WMCreateRowBox(f->box);
		WMLabel *icon = WMCreateLabel(head), *l;
		WMPixmap *pix = WMCreatePixmapFromIconName(app.scr, "wmkeys", 48);

		WMSetLabelImagePosition(icon, WIPImageOnly);
		WMSetWidgetPreferredSize(icon, 48, 48);
		if (pix) {
			WMSetLabelImage(icon, pix);
			WMReleasePixmap(pix);
		}
		WMAddBoxWidget(head, icon, False, False);
		l = WMCreateLabel(head);
		WMSetLabelWraps(l, True);
		WMSetLabelText(l, message ? message : title);
		WMSetWidgetPreferredSize(l, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), FIELD_LETTERS + 8), 0);
		WMAddBoxWidget(head, l, True, True);
		WMMapSubwidgets(head);
		WMAddBoxWidget(f->box, head, False, True);
	}
	return f;
}

static WMBox *formRow(Form *f, const char *label)
{
	WMBox *row = WMCreateRowBox(f->box);
	WMLabel *l = WMCreateLabel(row);

	WMSetLabelText(l, label);
	WMSetLabelTextAlignment(l, WARight);
	WMSetLabelWraps(l, True);
	WMAddToArray(f->labels, l);
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(f->box, row, False, True);
	return row;
}

WMTextField *form_text(Form *f, const char *label, const char *value, Bool secure)
{
	WMBox *row = formRow(f, label);
	WMTextField *t = WMCreateTextField(row);

	WMSetTextFieldSecure(t, secure);
	WMSetTextFieldText(t, value ? value : "");
	WMSetWidgetPreferredSize(t, (unsigned)WMLettersWidth(WMDefaultSystemFont(app.scr), FIELD_LETTERS), 0);
	WMAddBoxWidget(row, t, True, True);
	WMMapSubwidgets(row);
	if (secure)
		WMAddToArray(f->secure, t);
	return t;
}

WMPopUpButton *form_choice(Form *f, const char *label, const char *const *items, int selected)
{
	WMBox *row = formRow(f, label);
	WMPopUpButton *p = WMCreatePopUpButton(row);
	int i;

	for (i = 0; items && items[i]; i++)
		WMAddPopUpButtonItem(p, items[i]);
	if (i > 0)
		WMSetPopUpButtonSelectedItem(p, selected >= 0 && selected < i ? selected : 0);
	WMAddBoxWidget(row, p, True, True);
	WMMapSubwidgets(row);
	return p;
}

WMButton *form_check(Form *f, const char *label, Bool on)
{
	/* under the fields, past their labels */
	WMBox *row = WMCreateRowBox(f->box);
	WMLabel *indent = WMCreateLabel(row);
	WMButton *b;

	WMAddBoxWidget(row, indent, False, False);
	WMAddToArray(f->labels, indent);
	b = WMCreateButton(row, WBTSwitch);
	WMSetButtonText(b, label);
	WMSetButtonSelected(b, on);
	WMAddBoxWidget(row, b, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(f->box, row, False, True);
	return b;
}

/* the names of the fields as wide as the longest (a longer one than FORM_LABEL_MAX letters wraps), nothing cut */
static void formAlign(Form *f)
{
	WMFont *font = WMDefaultSystemFont(app.scr);
	int i, width = 0, most = WMLettersWidth(font, FORM_LABEL_MAX);

	for (i = 0; i < (int)WMGetArrayItemCount(f->labels); i++) {
		WMLabel *l = WMGetFromArray(f->labels, i);
		char *text = WMGetLabelText(l);

		/* as it would be by itself, its margins too */
		WMSetWidgetPreferredSize(l, 0, 0);
		if (text && *text)
			width = WMAX(width, WMIN(most, (int)WMGetWidgetPreferredSize(l).width));
	}
	for (i = 0; i < (int)WMGetArrayItemCount(f->labels); i++) {
		WMLabel *l = WMGetFromArray(f->labels, i);

		WMSetWidgetPreferredSize(l, (unsigned)width, 0);
		WMSetBoxSubviewSize((WMBox *)WMWidgetOfView(WMGetViewParent(WMWidgetView(l))), WMWidgetView(l), False,
				    width);
	}
	WMReleaseFont(font);
}

void form_show(Form *f, const char *okText, FormDone *done, void *data)
{
	WMBox *row = WMCreateRowBox(f->box);
	formAlign(f);

	f->done = done;
	f->data = data;
	WMAddBoxSpace(row, 0, True);
	f->cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(f->cancel, _("Cancel"));
	WMSetButtonAction(f->cancel, formCancel, f);
	WMSetButtonKeyEquivalent(f->cancel, WK_Escape, 0);
	WMAddBoxWidget(row, f->cancel, False, False);
	f->ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(f->ok, okText);
	WMSetButtonAction(f->ok, formOk, f);
	WMSetButtonImageDefault(f->ok);
	WMAddBoxWidget(row, f->ok, False, False);
	WMAddBoxWidget(f->box, row, False, True);
	WMMapSubwidgets(row);
	WMSetWindowLayout(f->win, f->box);
	WMRealizeWidget(f->win);
	WMMapSubwidgets(f->box);
	WMMapWidget(f->box);
	WMMapWidget(f->win);
}

char *form_value(WMTextField *t)
{
	return WMGetTextFieldText(t);
}

/* --- the broker, without waiting ------------------------------------------------------------ */

typedef struct {
	int fd;
	LineReader in;
	WMHandlerID input;
	BrokerDone *done;
	void *data;
} Call;

static void callReadable(int fd, int mask, void *data)
{
	Call *c = data;
	Bool closed = False;
	WMPropList *answer = proto_read(&c->in, &closed);

	(void)fd;
	(void)mask;
	if (answer == NULL && !closed)
		return;
	WMDeleteInputHandler(c->input);
	proto_reader_free(&c->in);
	close(c->fd);
	if (answer == NULL)
		c->done(NULL, _("The keyring's helper did not answer"), c->data);
	else if (pl_get_str(answer, "Error"))
		c->done(NULL, pl_get_str(answer, "Error"), c->data);
	else
		c->done(answer, NULL, c->data);
	if (answer)
		WMReleasePropList(answer);
	wfree(c);
}

void broker_call(WMPropList *request, BrokerDone *done, void *data)
{
	char *path = keys_socket_path();
	struct sockaddr_un addr;
	Call *c;
	int fd = -1;

	if (path && strlen(path) < sizeof(addr.sun_path) && (fd = socket(AF_UNIX, SOCK_STREAM, 0)) >= 0) {
		memset(&addr, 0, sizeof(addr));
		addr.sun_family = AF_UNIX;
		memcpy(addr.sun_path, path, strlen(path) + 1);
		if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || !proto_write(fd, request)) {
			close(fd);
			fd = -1;
		}
	}
	wfree(path);
	if (fd < 0) {
		done(NULL, helper_why(), data);
		return;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	c = wmalloc(sizeof(Call));
	c->fd = fd;
	c->done = done;
	c->data = data;
	proto_reader_init(&c->in, fd);
	c->input = WMAddInputHandler(fd, WIReadMask, callReadable, c);
}

static const char *attr(WMSecretItem *it, const char *key)
{
	return pl_get_str(it->attributes, key);
}

static const char *attrOr(WMSecretItem *it, const char *key, const char *otherwise)
{
	const char *v = attr(it, key);

	return v ? v : otherwise;
}

static Bool sealed(WMSecretItem *it)
{
	return attr(it, WMSecretSealedAttribute) != NULL;
}

static WMSecretItem *copyItem(WMSecretItem *it)
{
	WMSecretItem *c = wmalloc(sizeof(WMSecretItem));

	c->path = wstrdup(it->path);
	c->collection = wstrdup(it->collection);
	c->label = wstrdup(it->label);
	c->attributes = WMDeepCopyPropList(it->attributes);
	c->locked = it->locked;
	c->created = it->created;
	c->modified = it->modified;
	return c;
}

static void doneOrSay(const char *why, void *data)
{
	if (why)
		gui_error(data ? data : _("Keyring"), why);
}

/* --- the keyrings ---------------------------------------------------------------------------------- */

typedef struct {
	Place place;
	char *path;
	Bool isDefault;
	long created;
	WMArray *items;	/* WMSecretItem*, its rows */
	WMArray *rows;	/* char*: the texts of the rows, kept while shown */
} Keyring;

static struct {
	WMArray *keyrings;	/* Keyring* */
	Bool asking, again;
} kr;

static void keyringsRefresh(void);
static void sealedRefresh(void);

/* the kind of an item, by the schema it was made with */
static const char *kindOf(WMSecretItem *it)
{
	const char *schema = attr(it, "xdg:schema");

	if (schema == NULL || strcmp(schema, "org.freedesktop.Secret.Generic") == 0 || strcmp(schema, "org.waymaker.Password") == 0)
		return _("Password or secret");
	if (strstr(schema, "NetworkPassword") || strcmp(schema, "org.waymaker.Server") == 0)
		return _("Network password");
	if (strstr(schema, "Note"))
		return _("Stored note");
	if (strstr(schema, "ChainedKeyring"))
		return _("Keyring password");
	if (strstr(schema, "EncryptionKey"))
		return _("Encryption key password");
	if (strstr(schema, "PkPassword") || strstr(schema, "PrivateKey"))
		return _("Key storage password");
	if (strstr(schema, "Network") || strstr(schema, "nm-") || strstr(schema, "NetworkManager"))
		return _("Network credentials");
	return strrchr(schema, '.') ? strrchr(schema, '.') + 1 : schema;
}

/* who the password is of: the attribute that says so, when one does */
static const char *userOf(WMSecretItem *it)
{
	static const char *const keys[] = { "user", "username", "account", "login", "email", "uri", "server", "host", NULL };
	int i;

	for (i = 0; keys[i]; i++)
		if (attr(it, keys[i]) && *attr(it, keys[i]))
			return attr(it, keys[i]);
	return NULL;
}

static int keyringCount(Place *p)
{
	Keyring *k = (Keyring *)p;

	return (int)WMGetArrayItemCount(k->items);
}

static void keyringRow(Place *p, int i, Row *out)
{
	Keyring *k = (Keyring *)p;
	WMSecretItem *it = WMGetFromArray(k->items, i);

	out->icon = "dialog-password";
	out->title = *it->label ? it->label : _("(no name)");
	out->subtitle = userOf(it);
	out->description = kindOf(it);
}

/* --- a password's panel ----------------------------------------------------------------------- */

typedef struct {
	Panel *panel;
	WMSecretItem *it;
	WMTextField *label, *secret;
	WMButton *show;
	Bool loaded;
} ItemPanel;

static void itemPanelClosed(void *data)
{
	ItemPanel *ip = data;

	if (ip->secret)
		WMSetTextFieldText(ip->secret, "");
	WMFreeSecretItem(ip->it);
	wfree(ip);
}

static void secretLoaded(const unsigned char *secret, size_t len, const char *type, const char *why, void *data)
{
	ItemPanel *ip = data;
	char *text;

	(void)type;
	if (secret == NULL) {
		gui_error(_("Password"), why);
		return;
	}
	text = wstrndup((const char *)secret, len);
	WMSetTextFieldText(ip->secret, text);
	memset(text, 0, len);
	wfree(text);
	ip->loaded = True;
}

static void showClicked(WMWidget *w, void *data)
{
	ItemPanel *ip = data;

	(void)w;
	WMSetTextFieldSecure(ip->secret, !WMGetButtonSelected(ip->show));
}

static void copyClicked(WMWidget *w, void *data)
{
	ItemPanel *ip = data;
	char *text = WMGetTextFieldText(ip->secret);

	(void)w;
	gui_copy(text);
	memset(text, 0, strlen(text));
	wfree(text);
}

static void saveClicked(WMWidget *w, void *data)
{
	ItemPanel *ip = data;
	char *label = WMGetTextFieldText(ip->label), *secret = WMGetTextFieldText(ip->secret);

	(void)w;
	if (strcmp(label, ip->it->label) != 0)
		WMSecretsSetLabel(ip->it->path, label, doneOrSay, NULL);
	if (ip->loaded)
		WMSecretsSetSecret(ip->it->path, (const unsigned char *)secret, strlen(secret), NULL, doneOrSay, NULL);
	memset(secret, 0, strlen(secret));
	wfree(secret);
	wfree(label);
	panel_close(ip->panel);
}

static void deleteAnswered(WMAlertPanel *alert, int result, void *data)
{
	char *path = data;

	(void)alert;
	if (result == WAPRDefault)
		WMSecretsDelete(path, doneOrSay, NULL);
	wfree(path);
}

static void askDelete(const char *title, const char *text, const char *path)
{
	WMShowAlertPanel(app.scr, app.win, title, text, _("Delete"), _("Cancel"), NULL, deleteAnswered, wstrdup(path));
}

static void deleteClicked(WMWidget *w, void *data)
{
	ItemPanel *ip = data;
	char *text = wstrprintf(_("\"%s\" is deleted from the keyring, for good."), ip->it->label);

	(void)w;
	askDelete(_("Delete Password"), text, ip->it->path);
	wfree(text);
	panel_close(ip->panel);
}

/* what the password is used for, as Seahorse tells it: a network's or a website's, or saved */
static Bool networkUse(WMSecretItem *it)
{
	const char *schema = attr(it, "xdg:schema");

	return schema && (strstr(schema, "NetworkPassword") || strcmp(schema, "org.waymaker.Server") == 0);
}

static Bool webUse(WMSecretItem *it)
{
	const char *protocol = attr(it, "protocol");

	return networkUse(it) && protocol && (strcmp(protocol, "http") == 0 || strcmp(protocol, "https") == 0);
}

static void itemCopySecret(WMWidget *w, void *data)
{
	copyClicked(w, data);
}

static void keyringOpen(Place *p, int i)
{
	Keyring *k = (Keyring *)p;
	WMSecretItem *it = WMGetFromArray(k->items, i);
	ItemPanel *ip = wmalloc(sizeof(ItemPanel));
	WMPropList *keys;
	WMBox *row;
	int a;

	ip->it = copyItem(it);
	ip->panel = panel_new(_("Password"), "dialog-password", *it->label ? it->label : _("(no name)"), kindOf(it));
	panel_action(ip->panel, _("Copy secret"), itemCopySecret, ip);
	panel_action(ip->panel, NULL, NULL, NULL);
	panel_action(ip->panel, _("Delete Secret"), deleteClicked, ip);

	panel_tab(ip->panel, _("Key"));
	ip->label = panel_entry(ip->panel, _("Description"), it->label, False);
	ip->secret = panel_entry(ip->panel, _("Password"), "", True);
	/* against the field, as Seahorse's: its key shows it (pressed: shown), then Copy */
	row = panel_joined(ip->secret);
	ip->show = WMCreateButton(row, WBTToggle);
	{
		WMPixmap *pix = WMCreatePixmapFromIconName(app.scr, "view-reveal-symbolic", 16);

		if (pix) {
			WMSetButtonImage(ip->show, pix);
			WMSetButtonImagePosition(ip->show, WIPImageOnly);
			WMReleasePixmap(pix);
		} else {
			WMSetButtonText(ip->show, _("Show password"));
		}
	}
	WMSetBalloonTextForView(_("Show password"), WMWidgetView(ip->show));
	WMSetButtonAction(ip->show, showClicked, ip);
	WMAddBoxWidget(row, ip->show, False, False);
	panel_button(row, _("Copy"), copyClicked, ip);
	WMMapSubwidgets(row);
	panel_field(ip->panel, _("Use"), webUse(it) ? _("Access a website") :
					 networkUse(it) ? _("Access a network share or resource") : _("Saved password or login"));
	panel_field(ip->panel, _("Type"), networkUse(it) ? _("Network Credentials") : _("Password"));
	if (networkUse(it)) {
		panel_field(ip->panel, _("Server"), attr(it, "server"));
		panel_field(ip->panel, _("Login"), attr(it, "user"));
	}

	panel_tab(ip->panel, _("Details"));
	keys = it->attributes ? WMGetPLDictionaryKeys(it->attributes) : NULL;
	for (a = 0; keys && a < WMGetPropListItemCount(keys); a++) {
		const char *name = WMGetFromPLString(WMGetFromPLArray(keys, a));

		panel_field(ip->panel, name, attr(it, name));
	}
	if (keys)
		WMReleasePropList(keys);
	panel_field(ip->panel, _("Created"), gui_date(it->created));
	panel_field(ip->panel, _("Modified"), gui_date(it->modified));

	panel_tabs_end(ip->panel);
	row = panel_row(ip->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Save"), saveClicked, ip);
	WMMapSubwidgets(row);
	panel_on_close(ip->panel, itemPanelClosed, ip);
	panel_show(ip->panel);
	WMSecretsGetSecret(it->path, secretLoaded, ip);
}

/* --- a keyring's own menu ------------------------------------------------------------------------ */

enum { KR_UNLOCK, KR_LOCK, KR_DEFAULT, KR_PASSWORD, KR_DELETE };

static void keyringChosen(WMWidget *w, void *data)
{
	Keyring *k = (Keyring *)view_current();
	char *text;

	(void)w;
	if (k == NULL || k->place.section != SECTION_PASSWORDS)
		return;
	switch ((int)(intptr_t)data) {
	case KR_UNLOCK:
		WMSecretsUnlock(k->path, doneOrSay, NULL);
		break;
	case KR_LOCK:
		WMSecretsLock(k->path, doneOrSay, NULL);
		break;
	case KR_DEFAULT:
		WMSecretsSetDefault(k->path, doneOrSay, NULL);
		break;
	case KR_PASSWORD:
		WMSecretsChangePassword(k->path, doneOrSay, NULL);
		break;
	case KR_DELETE:
		text = wstrprintf(_("The keyring \"%s\" is deleted, with every password in it."), k->place.name);
		askDelete(_("Delete Keyring"), text, k->path);
		wfree(text);
		break;
	}
}

static void keyringMenu(Place *p, WMMenu *m)
{
	Keyring *k = (Keyring *)p;

	if (p->locked)
		WMAddMenuItem(m, _("Unlock"), keyringChosen, (void *)(intptr_t)KR_UNLOCK);
	else
		WMAddMenuItem(m, _("Lock"), keyringChosen, (void *)(intptr_t)KR_LOCK);
	if (!k->isDefault)
		WMAddMenuItem(m, _("Set as Default"), keyringChosen, (void *)(intptr_t)KR_DEFAULT);
	WMAddMenuItem(m, _("Change Password"), keyringChosen, (void *)(intptr_t)KR_PASSWORD);
	WMAddMenuSeparator(m);
	WMAddMenuItem(m, _("Delete"), keyringChosen, (void *)(intptr_t)KR_DELETE);
}

static Keyring *keyringOf(const char *path)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(kr.keyrings); i++) {
		Keyring *k = WMGetFromArray(kr.keyrings, i);

		if (strcmp(k->path, path) == 0)
			return k;
	}
	return NULL;
}

static void itemsFound(WMArray *items, const char *why, void *data)
{
	int i;

	(void)why;
	(void)data;
	for (i = 0; i < (int)WMGetArrayItemCount(kr.keyrings); i++) {
		Keyring *k = WMGetFromArray(kr.keyrings, i);

		WMEmptyArray(k->items);
	}
	for (i = 0; items && i < (int)WMGetArrayItemCount(items); i++) {
		WMSecretItem *it = WMGetFromArray(items, i);
		Keyring *k = keyringOf(it->collection);

		if (k == NULL && strncmp(it->collection, "/org/freedesktop/secrets/aliases/", 33) == 0) {
			int j;

			for (j = 0; j < (int)WMGetArrayItemCount(kr.keyrings); j++)
				if (((Keyring *)WMGetFromArray(kr.keyrings, j))->isDefault)
					k = WMGetFromArray(kr.keyrings, j);
		}
		/* the sealed ones are the accounts' and the agents' */
		if (k && !sealed(it)) {
			WMAddToArray(k->items, it);
			WMReplaceInArray(items, i, NULL);
		}
	}
	if (items)
		WMFreeArray(items);
	for (i = 0; i < (int)WMGetArrayItemCount(kr.keyrings); i++)
		view_changed(WMGetFromArray(kr.keyrings, i));
	kr.asking = False;
	if (kr.again) {
		kr.again = False;
		keyringsRefresh();
	}
}

static void freeKeyring(Keyring *k)
{
	view_remove_place(&k->place);
	wfree(k->place.name);
	wfree(k->path);
	WMFreeArray(k->items);
	wfree(k);
}


/* --- the item menu's: its secret copied, the item deleted ---------------------------------------- */

static void secretCopied(const unsigned char *secret, size_t len, const char *type, const char *why, void *data)
{
	char *text;

	(void)type;
	(void)data;
	if (secret == NULL) {
		gui_error(_("Copy secret"), why);
		return;
	}
	text = wstrndup((const char *)secret, len);
	gui_copy(text);
	memset(text, 0, len);
	wfree(text);
}

static void keyringCopy(Place *p, int i)
{
	WMSecretItem *it = WMGetFromArray(((Keyring *)p)->items, i);

	if (it)
		WMSecretsGetSecret(it->path, secretCopied, NULL);
}

static void keyringDelete(Place *p, int i)
{
	WMSecretItem *it = WMGetFromArray(((Keyring *)p)->items, i);
	char *text;

	if (it == NULL)
		return;
	text = wstrprintf(_("Are you sure you want to permanently delete \"%s\"?"), *it->label ? it->label : _("(no name)"));
	askDelete(_("Delete Password"), text, it->path);
	wfree(text);
}

/* --- a keyring's properties, as Seahorse's -------------------------------------------------------- */

typedef struct KeyringPanel KeyringPanel;

typedef struct {
	KeyringPanel *kp;
	int what;
} KeyringAct;

struct KeyringPanel {
	Panel *panel;
	char *path;
	WMTextField *name;
	KeyringAct acts[4];
};

static void keyringPanelClosed(void *data)
{
	KeyringPanel *kp = data;

	wfree(kp->path);
	wfree(kp);
}

enum { KP_DEFAULT, KP_PASSWORD, KP_LOCK, KP_RENAME };

static void keyringActed(WMWidget *w, void *data)
{
	KeyringAct *a = data;
	char *name;

	(void)w;
	switch (a->what) {
	case KP_DEFAULT:
		WMSecretsSetDefault(a->kp->path, doneOrSay, NULL);
		break;
	case KP_PASSWORD:
		WMSecretsChangePassword(a->kp->path, doneOrSay, NULL);
		break;
	case KP_LOCK: {
		Keyring *k = keyringOf(a->kp->path);

		if (k && k->place.locked)
			WMSecretsUnlock(a->kp->path, doneOrSay, NULL);
		else
			WMSecretsLock(a->kp->path, doneOrSay, NULL);
		break;
	}
	case KP_RENAME:
		name = WMGetTextFieldText(a->kp->name);
		if (*name)
			WMSecretsSetLabel(a->kp->path, name, doneOrSay, NULL);
		wfree(name);
		break;
	}
	panel_close(a->kp->panel);
}

static void keyringProperties(Place *p)
{
	Keyring *k = (Keyring *)p;
	KeyringPanel *kp = wmalloc(sizeof(KeyringPanel));
	WMBox *row;
	int i;

	kp->path = wstrdup(k->path);
	kp->panel = panel_new(_("Keyring"), "folder", k->place.name,
			      k->place.locked ? _("Locked") : _("Unlocked"));
	for (i = 0; i < 4; i++) {
		kp->acts[i].kp = kp;
		kp->acts[i].what = i;
	}
	row = panel_row(kp->panel);
	WMAddBoxSpace(row, 0, True);
	if (!k->isDefault)
		panel_button(row, _("Set as default"), keyringActed, &kp->acts[KP_DEFAULT]);
	panel_button(row, _("Change Password"), keyringActed, &kp->acts[KP_PASSWORD]);
	panel_button(row, k->place.locked ? _("Unlock") : _("Lock"), keyringActed, &kp->acts[KP_LOCK]);
	WMMapSubwidgets(row);
	kp->name = panel_entry(kp->panel, _("Name"), k->place.name, False);
	panel_field(kp->panel, _("Created on"), k->created ? gui_date(k->created) : _("Unknown"));
	panel_field(kp->panel, _("Default"), k->isDefault ? _("Yes: new passwords are kept in it") : _("No"));
	row = panel_row(kp->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Rename"), keyringActed, &kp->acts[KP_RENAME]);
	WMMapSubwidgets(row);
	panel_on_close(kp->panel, keyringPanelClosed, kp);
	panel_show(kp->panel);
}
static void collectionsFound(WMArray *collections, const char *why, void *data)
{
	int i, j;

	(void)why;
	(void)data;
	if (collections == NULL) {
		kr.asking = False;
		return;
	}
	/* the keyrings gone, forgotten */
	for (i = (int)WMGetArrayItemCount(kr.keyrings) - 1; i >= 0; i--) {
		Keyring *k = WMGetFromArray(kr.keyrings, i);
		Bool there = False;

		for (j = 0; j < (int)WMGetArrayItemCount(collections); j++)
			if (strcmp(((WMSecretCollection *)WMGetFromArray(collections, j))->path, k->path) == 0)
				there = True;
		if (!there) {
			WMDeleteFromArray(kr.keyrings, i);
			freeKeyring(k);
		}
	}
	/* the others as they are now, the new ones added */
	for (j = 0; j < (int)WMGetArrayItemCount(collections); j++) {
		WMSecretCollection *c = WMGetFromArray(collections, j);
		Keyring *k = keyringOf(c->path);
		Bool made = k == NULL;

		if (made) {
			k = wmalloc(sizeof(Keyring));
			k->path = wstrdup(c->path);
			k->items = WMCreateArrayWithDestructor(16, (void (*)(void *))WMFreeSecretItem);
			k->place.section = SECTION_PASSWORDS;
			k->place.icon = "folder";
			k->place.count = keyringCount;
			k->place.row = keyringRow;
			k->place.open = keyringOpen;
			k->place.menu = keyringMenu;
			k->place.copy_secret = keyringCopy;
			k->place.delete_item = keyringDelete;
			k->place.properties = keyringProperties;
			k->place.make = password_new;
			WMAddToArray(kr.keyrings, k);
		}
		wfree(k->place.name);
		k->place.name = wstrdup(*c->label ? c->label : strrchr(c->path, '/') + 1);
		k->place.locked = c->locked;
		k->place.empty = c->locked ? _("Locked: unlock it (its menu) to see its passwords") : _("This keyring is empty");
		k->isDefault = c->isDefault;
		k->created = c->created;
		if (made)
			view_add_place(&k->place);
		else
			view_changed(&k->place);
	}
	WMFreeArray(collections);
	WMSecretsSearch(NULL, itemsFound, NULL);
}

static void keyringsRefresh(void)
{
	if (kr.asking) {
		kr.again = True;
		return;
	}
	kr.asking = True;
	WMSecretsGetCollections(collectionsFound, NULL);
}

static void keyringChanged(const char *path, void *data)
{
	(void)path;
	(void)data;
	keyringsRefresh();
	sealedRefresh();
}

/* --- making them -------------------------------------------------------------------------------- */

static void keyringMade(const char *path, const char *why, void *data)
{
	(void)path;
	(void)data;
	if (why)
		gui_error(_("New Keyring"), why);
}

static void keyringNamed(WMInputPanel *panel, const char *text, void *data)
{
	(void)panel;
	(void)data;
	if (text && *text)
		WMSecretsCreateCollection(text, NULL, keyringMade, NULL);
}

void keyring_new(void)
{
	WMShowInputPanel(app.scr, app.win, _("New Keyring"), _("A name for the new keyring (its password is asked "
							       "next):"), "", _("Create"), _("Cancel"), keyringNamed, NULL);
}

typedef struct {
	WMPopUpButton *keyring;
	WMTextField *label, *secret, *user, *where;
	WMArray *paths;	/* char*: the keyrings offered */
} Adding;

static void passwordSaved(const char *path, const char *why, void *data)
{
	(void)path;
	(void)data;
	if (why)
		gui_error(_("New Password"), why);
}

static void passwordAnswered(Form *f, Bool ok, void *data)
{
	Adding *a = data;

	(void)f;
	if (ok) {
		char *label = form_value(a->label), *secret = form_value(a->secret), *user = form_value(a->user);
		char *where = form_value(a->where);
		int i = WMGetPopUpButtonSelectedItem(a->keyring);
		WMPropList *attrs = pl_dict("xdg:schema", "org.freedesktop.Secret.Generic", NULL);

		if (*user)
			pl_put_str(attrs, "user", user);
		if (*where)
			pl_put_str(attrs, "server", where);
		WMSecretsCreateItem(i >= 0 && i < (int)WMGetArrayItemCount(a->paths) ? WMGetFromArray(a->paths, i) : NULL,
				    *label ? label : _("Password"), attrs, (const unsigned char *)secret, strlen(secret), NULL, False,
				    passwordSaved, NULL);
		WMReleasePropList(attrs);
		memset(secret, 0, strlen(secret));
		wfree(label);
		wfree(secret);
		wfree(user);
		wfree(where);
	}
	WMFreeArray(a->paths);
	wfree(a);
}

void password_new(void)
{
	Adding *a = wmalloc(sizeof(Adding));
	Form *f = form_new(_("New Password"), _("A password or a secret, kept in a keyring."));
	Place *current = view_current();
	const char **names;
	int i, n = (int)WMGetArrayItemCount(kr.keyrings), at = 0;

	a->paths = WMCreateArrayWithDestructor(4, wfree);
	names = wmalloc(sizeof(char *) * ((size_t)n + 1));
	for (i = 0; i < n; i++) {
		Keyring *k = WMGetFromArray(kr.keyrings, i);

		names[i] = k->place.name;
		WMAddToArray(a->paths, wstrdup(k->path));
		if (&k->place == current || (current == NULL && k->isDefault))
			at = i;
	}
	names[n] = NULL;
	a->keyring = form_choice(f, _("Keyring:"), names, at);
	wfree(names);
	a->label = form_text(f, _("Description:"), "", False);
	a->secret = form_text(f, _("Password:"), "", True);
	a->user = form_text(f, _("User:"), "", False);
	a->where = form_text(f, _("Where:"), "", False);
	WMSetTextFieldPlaceholder(a->where, _("a site, a server (optional)"));
	form_show(f, _("Add"), passwordAnswered, a);
}

/* --- the accounts and the agents (sealed) ------------------------------------------------------- */

static struct {
	Place accounts, agents, projects;
	WMArray *clients, *tokens, *grants;
	WMArray *secrets;	/* WMSecretItem*: the secrets of projects */	/* WMSecretItem* */
	WMArray *projectPlaces;	/* ProjectPlace*: a place for each project */
	Bool projectsShown;	/* the place that says there is none, in the sidebar */
	WMArray *accountRows;	/* WMSecretItem* (not owned): the accounts' rows, each client then its profiles */
	WMArray *texts;	/* char*: the texts the rows show */
	WMPropList *providers;	/* the broker's Providers */
	Bool asking, again;
} ac;

static WMSecretItem *accountRow(int i)
{
	return i >= 0 && i < (int)WMGetArrayItemCount(ac.accountRows) ? WMGetFromArray(ac.accountRows, i) : NULL;
}

static const char *keep(char *text)
{
	WMAddToArray(ac.texts, text);
	return text;
}

static const char *providerName(const char *provider)
{
	const char *name = pl_get_str(pl_get(ac.providers, provider), "Name");

	return name ? name : provider ? provider : "?";
}

static int testingDays(const char *provider)
{
	const char *days = pl_get_str(pl_get(ac.providers, provider), "TestingDays");

	return days ? atoi(days) : 0;
}

static int accountsCount(Place *p)
{
	(void)p;
	return (int)WMGetArrayItemCount(ac.accountRows);
}

static void accountsRow(Place *p, int i, Row *out)
{
	WMSecretItem *it = accountRow(i);
	const char *kind = attr(it, KIND_ATTRIBUTE);
	Bool testing = strcmp(attrOr(it, TESTING_ATTRIBUTE, "no"), "yes") == 0;

	(void)p;
	if (strcmp(kind, KIND_CLIENT) == 0) {
		out->icon = "avatar-default";
		out->title = attrOr(it, ACCOUNT_ATTRIBUTE, "?");
		out->subtitle = keep(testing ? wstrprintf(_("%s, in test mode"), providerName(attr(it, PROVIDER_ATTRIBUTE))) :
				     wstrdup(providerName(attr(it, PROVIDER_ATTRIBUTE))));
		out->description = _("OAuth client");
	} else {
		long when = atol(attrOr(it, AUTHORIZED_ATTRIBUTE, "0"));
		int days = testingDays(attr(it, PROVIDER_ATTRIBUTE));

		out->icon = "dialog-password";
		out->sealed = True;
		out->title = keep(wstrprintf(_("Profile \"%s\""), attrOr(it, PROFILE_ATTRIBUTE, "?")));
		out->subtitle = attrOr(it, ACCOUNT_ATTRIBUTE, "");
		if (testing && days > 0 && when > 0) {
			long left = when + days * 86400L - (long)time(NULL);

			out->description = left <= 0 ? _("expired: authorize again") :
					   keep(wstrprintf(_("expires in %ld h"), left / 3600));
		} else {
			out->description = keep(wstrprintf(_("authorized %s"), gui_date(when)));
		}
	}
}

static int agentsCount(Place *p)
{
	(void)p;
	return ac.grants ? (int)WMGetArrayItemCount(ac.grants) : 0;
}

static void agentsRow(Place *p, int i, Row *out)
{
	WMSecretItem *g = WMGetFromArray(ac.grants, i);
	const char *exp = attr(g, EXPIRES_ATTRIBUTE);

	(void)p;
	out->icon = "system-users";
	out->sealed = True;
	out->title = attrOr(g, AGENT_ATTRIBUTE, "?");
	out->subtitle = keep(wstrprintf("%s \xe2\x80\x94 %s", attrOr(g, ACCOUNT_ATTRIBUTE, "?"), attrOr(g, PROFILE_ATTRIBUTE, "?")));
	if (exp == NULL || strcmp(exp, "never") == 0)
		out->description = _("until revoked");
	else if (atol(exp) < (long)time(NULL))
		out->description = _("expired");
	else
		out->description = keep(wstrprintf(_("until %s"), gui_date(atol(exp))));
}

/* --- the secrets of projects: a place for each project, by its folder; their names, and their values
 * only when the person asks and allows it on the screen ------------------------------------------- */

typedef struct {
	Place place;	/* first: the place is the project */
	char *name;	/* as the keyring has it, no environment */
	char *folder;	/* where wmkeys knows it (~ for the home), "" when nowhere */
	WMArray *items;	/* WMSecretItem* of ac.secrets, not owned */
	Bool added;	/* in the sidebar */
} ProjectPlace;

static void secretsOpen(Place *p, int i);

/* "name/environment": the project and its environment apart */
static char *projectOf(WMSecretItem *it, const char **env)
{
	const char *full = attrOr(it, PROJECT_ATTRIBUTE, "?"), *slash = strchr(full, '/');

	*env = slash ? slash + 1 : NULL;
	return slash ? wstrndup(full, (size_t)(slash - full)) : wstrdup(full);
}

/* a folder written for the person: the home as ~ */
static char *folderShown(const char *dir)
{
	const char *home = getenv("HOME");
	size_t n = home ? strlen(home) : 0;

	if (n > 1 && strncmp(dir, home, n) == 0 && (dir[n] == '/' || dir[n] == 0))
		return wstrprintf("~%s", dir + n);
	return wstrdup(dir);
}

/* the folders of a project, joined (new; "" when wmkeys knows none) */
static char *foldersOf(const char *name)
{
	WMPropList *folders = project_folders(name);
	char *out = wstrdup(""), *one, *t;
	int i;

	for (i = 0; i < WMGetPropListItemCount(folders); i++) {
		one = folderShown(WMGetFromPLString(WMGetFromPLArray(folders, i)));
		t = wstrprintf("%s%s%s", out, i ? ", " : "", one);
		wfree(out);
		wfree(one);
		out = t;
	}
	WMReleasePropList(folders);
	return out;
}

static int secretsCount(Place *p)
{
	ProjectPlace *pp = (ProjectPlace *)p;

	return p == &ac.projects || pp->items == NULL ? 0 : (int)WMGetArrayItemCount(pp->items);
}

static WMSecretItem *secretAt(Place *p, int i)
{
	ProjectPlace *pp = (ProjectPlace *)p;

	return i >= 0 && i < secretsCount(p) ? WMGetFromArray(pp->items, i) : NULL;
}

static void secretsRow(Place *p, int i, Row *out)
{
	WMSecretItem *s = secretAt(p, i);
	const char *env;
	char *project = projectOf(s, &env);

	out->icon = "dialog-password";
	out->sealed = True;
	out->title = attrOr(s, NAME_ATTRIBUTE, "?");
	out->subtitle = env ? keep(wstrprintf(_("environment %s"), env)) : _("every environment");
	out->description = s->modified ? keep(wstrprintf(_("changed %s"), gui_date(s->modified))) : NULL;
	wfree(project);
}

static void secretsDelete(Place *p, int i)
{
	WMSecretItem *s = secretAt(p, i);
	char *text;

	if (s == NULL)
		return;
	text = wstrprintf(_("The commands of the project \"%s\" will no longer get %s."), attrOr(s, PROJECT_ATTRIBUTE, "?"),
			  attrOr(s, NAME_ATTRIBUTE, "?"));
	askDelete(_("Delete Secret"), text, s->path);
	wfree(text);
}

/* the whole project removed from wmkeys: every secret of it (all its environments) deleted from the
 * keyring, its folders forgotten; the folders and their files themselves untouched */
static void removeProject(ProjectPlace *pp)
{
	char *text, *name, *why = NULL;
	WMArray *paths;
	int i, n = secretsCount(&pp->place);

	text = wstrprintf(_("The %d secrets of the project \"%s\" are deleted from the keyring, in every environment, and "
			    "wmkeys forgets its folder%s%s.\n\nThe folder and its files are not touched. Commands run there no "
			    "longer get these secrets; a backup made before still has them."),
			  n, pp->name, *pp->folder ? " " : "", pp->folder);
	if (WMRunAlertPanel(app.scr, app.win, _("Remove Project"), text, _("Remove"), _("Cancel"), NULL) != WAPRDefault) {
		wfree(text);
		return;
	}
	wfree(text);
	/* the paths first: the place changes as the keyring says each is gone */
	paths = WMCreateArrayWithDestructor(n, wfree);
	for (i = 0; i < n; i++)
		WMAddToArray(paths, wstrdup(((WMSecretItem *)WMGetFromArray(pp->items, i))->path));
	name = wstrdup(pp->name);
	for (i = 0; i < (int)WMGetArrayItemCount(paths); i++)
		WMSecretsDelete(WMGetFromArray(paths, i), doneOrSay, (void *)(intptr_t)_("Remove Project"));
	WMFreeArray(paths);
	if (!project_forget(name, &why)) {
		gui_error(_("Remove Project"), why);
		wfree(why);
	}
	wfree(name);
}

static void removeProjectChosen(WMWidget *w, void *data)
{
	(void)w;
	removeProject(data);
}

/* a project's properties: its name, the place found by it when asked (the place may be gone by then) */
typedef struct {
	Panel *panel;
	char *name;
} ProjectAsked;

static void projectAskedClosed(void *data)
{
	ProjectAsked *pa = data;

	wfree(pa->name);
	wfree(pa);
}

static void removeProjectClicked(WMWidget *w, void *data)
{
	ProjectAsked *pa = data;
	ProjectPlace *found = NULL;
	int i;

	(void)w;
	for (i = 0; i < (int)WMGetArrayItemCount(ac.projectPlaces) && found == NULL; i++)
		if (strcmp(((ProjectPlace *)WMGetFromArray(ac.projectPlaces, i))->name, pa->name) == 0)
			found = WMGetFromArray(ac.projectPlaces, i);
	panel_close(pa->panel);
	if (found)
		removeProject(found);
}

/* --- a project imported from its files, or brought up to date with them: the files chosen, their
 * variables listed, edited or added (an example file's filled in here), then the broker's window says
 * what changes and the person allows it --------------------------------------------------------------- */

typedef struct {
	char *name, *value;
	char *from;	/* the file it was read from; NULL: added here */
	Bool keep;	/* kept in the keyring */
	Bool edited;	/* changed or added here: it stays when the files chosen change */
	char *about;	/* its row's line under the name */
} ImportVar;

typedef struct {
	Panel *panel;
	char *root;	/* the project's folder */
	Bool update;
	WMTextField *name, *env;
	WMArray *files;	/* char*: the files of variables of the folder */
	WMArray *checks;	/* WMButton*: each file's */
	WMButton *useFiles;	/* the files chosen kept as the project's, for later updates */
	WMArray *vars;	/* ImportVar* */
	RowList *rows;
	WMTextField *varName, *varValue;
	WMButton *show, *keep;
	WMLabel *summary;
	int at;	/* the variable in the fields, -1: none */
} ProjectImport;

/* what goes when the person says so */
typedef struct {
	Project *p;
	char *name;
	Bool update;
	WMPropList *empty;	/* names to keep with no value: not kept, said */
} Keeping;

static void freeImportVar(void *data)
{
	ImportVar *v = data;

	if (v->value) {
		memset(v->value, 0, strlen(v->value));
		wfree(v->value);
	}
	wfree(v->name);
	wfree(v->from);
	wfree(v->about);
	wfree(v);
}

/* a variable's name: a letter or _, then letters, digits, _ */
static Bool variableNamed(const char *s)
{
	if (s == NULL || !((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || *s == '_'))
		return False;
	for (s++; *s; s++)
		if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_'))
			return False;
	return True;
}

/* the project as the panel says it: its folder, environment and name; its files too when withFiles (new) */
static Project *importingProject(ProjectImport *im, Bool withFiles)
{
	char *env = WMGetTextFieldText(im->env), *name = WMGetTextFieldText(im->name);
	Project *p = project_find(im->root, *env ? env : NULL);
	int i;

	if (*name)
		project_set_name(p, name);
	if (withFiles) {
		WMPropList *files = WMCreatePLArray(NULL);

		for (i = 0; i < (int)WMGetArrayItemCount(im->checks); i++) {
			if (WMGetButtonSelected(WMGetFromArray(im->checks, i))) {
				WMPropList *f = pl_str(WMGetFromArray(im->files, i));

				WMAddToPLArray(files, f);
				WMReleasePropList(f);
			}
		}
		project_set_files(p, files);
		WMReleasePropList(files);
	}
	wfree(env);
	wfree(name);
	return p;
}

static ImportVar *varNamed(WMArray *vars, const char *name)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(vars); i++)
		if (strcmp(((ImportVar *)WMGetFromArray(vars, i))->name, name) == 0)
			return WMGetFromArray(vars, i);
	return NULL;
}

/* a row of the list: the name, and under it whether it is kept and where it came from; never its value */
static void varRowProc(void *data, int i, Row *out)
{
	ProjectImport *im = data;
	ImportVar *v = WMGetFromArray(im->vars, i);

	wfree(v->about);
	v->about = wstrprintf("%s \xc2\xb7 %s", v->keep ? _("kept in the keyring") : _("left to the files"),
			      v->from ? v->from : _("added here"));
	out->icon = v->keep ? "dialog-password" : "text-x-generic";
	out->title = *v->name ? v->name : _("(no name)");
	out->subtitle = v->about;
	out->description = !*v->value ? _("no value") : v->edited && v->from ? _("edited") : NULL;
}

static void removeVarAt(ProjectImport *im, int i);
static void commitVar(ProjectImport *im);
static void showVar(ProjectImport *im, int i);
static void fillVars(ProjectImport *im);

static void varKeepChosen(WMWidget *w, void *data)
{
	ProjectImport *im = data;
	ImportVar *v = im->at >= 0 ? WMGetFromArray(im->vars, im->at) : NULL;

	(void)w;
	if (v == NULL)
		return;
	v->keep = !v->keep;
	v->edited = True;
	WMSetButtonSelected(im->keep, v->keep);
	fillVars(im);
}

static void varRemoveChosen(WMWidget *w, void *data)
{
	ProjectImport *im = data;

	(void)w;
	removeVarAt(im, im->at);
}

/* a row's menu (its button, a right click): kept or not, removed */
static void varRowMenu(void *data, int i, WMMenu *m)
{
	ProjectImport *im = data;
	ImportVar *v = WMGetFromArray(im->vars, i);

	commitVar(im);
	showVar(im, i);
	WMAddMenuItem(m, v->keep ? _("Leave to the Files") : _("Keep in the Keyring"), varKeepChosen, im);
	WMAddMenuSeparator(m);
	WMAddMenuItem(m, _("Remove"), varRemoveChosen, im);
}

static void importSummary(ProjectImport *im)
{
	int i, keep = 0, empty = 0;
	char *text;

	for (i = 0; i < (int)WMGetArrayItemCount(im->vars); i++) {
		ImportVar *v = WMGetFromArray(im->vars, i);

		keep += v->keep && *v->value;
		empty += v->keep && !*v->value;
	}
	text = wstrprintf(_("%d variables: %d to keep in the keyring, %d to keep still with no value."),
			  (int)WMGetArrayItemCount(im->vars), keep, empty);
	WMSetLabelText(im->summary, text);
	wfree(text);
}

static void fillVars(ProjectImport *im)
{
	rows_reload(im->rows, (int)WMGetArrayItemCount(im->vars));
	if (im->at >= 0 && im->at < (int)WMGetArrayItemCount(im->vars))
		WMSelectListItem(rows_list(im->rows), im->at);
	importSummary(im);
}

/* the fields into the variable they show */
static void commitVar(ProjectImport *im)
{
	ImportVar *v;
	char *name, *value;

	if (im->at < 0 || im->at >= (int)WMGetArrayItemCount(im->vars))
		return;
	v = WMGetFromArray(im->vars, im->at);
	name = WMGetTextFieldText(im->varName);
	value = WMGetTextFieldText(im->varValue);
	if (strcmp(name, v->name) != 0 || strcmp(value, v->value) != 0 || WMGetButtonSelected(im->keep) != v->keep) {
		wfree(v->name);
		v->name = name;
		memset(v->value, 0, strlen(v->value));
		wfree(v->value);
		v->value = value;
		v->keep = WMGetButtonSelected(im->keep);
		v->edited = True;
	} else {
		wfree(name);
		memset(value, 0, strlen(value));
		wfree(value);
	}
}

/* the variable at i in the fields (-1: none) */
static void showVar(ProjectImport *im, int i)
{
	ImportVar *v = i >= 0 && i < (int)WMGetArrayItemCount(im->vars) ? WMGetFromArray(im->vars, i) : NULL;

	im->at = v ? i : -1;
	WMSetTextFieldText(im->varName, v ? v->name : "");
	WMSetTextFieldText(im->varValue, v ? v->value : "");
	WMSetButtonSelected(im->keep, v ? v->keep : False);
	WMSetTextFieldEditable(im->varName, v != NULL);
	WMSetTextFieldEditable(im->varValue, v != NULL);
	WMSetButtonEnabled(im->keep, v != NULL);
}

/* the variables of the files chosen, in their order (a later file's value wins); those edited or added
 * here stay as they are */
static void readVars(ProjectImport *im)
{
	Project *p = importingProject(im, True);
	WMArray *now = WMCreateArrayWithDestructor(32, freeImportVar);
	WMPropList *files = project_files(p);
	int i, j;

	commitVar(im);
	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		const char *file = WMGetFromPLString(WMGetFromPLArray(files, i));
		char *path = project_file_path(p, file), *why = NULL;
		EnvFile *f = env_read(path, &why);

		for (j = 0; j < env_count(f); j++) {
			ImportVar *v = varNamed(now, env_name(f, j));

			if (v == NULL) {
				v = wmalloc(sizeof(ImportVar));
				v->name = wstrdup(env_name(f, j));
				v->value = wstrdup("");
				v->keep = project_is_secret(p, v->name);
				WMAddToArray(now, v);
			}
			memset(v->value, 0, strlen(v->value));
			wfree(v->value);
			v->value = wstrdup(env_value(f, j));
			wfree(v->from);
			v->from = wstrdup(file);
		}
		if (f)
			env_free(f);
		wfree(why);
		wfree(path);
	}
	/* what was edited or added here wins */
	for (i = 0; i < (int)WMGetArrayItemCount(im->vars); i++) {
		ImportVar *mine = WMGetFromArray(im->vars, i), *v;

		if (!mine->edited)
			continue;
		if ((v = varNamed(now, mine->name)) != NULL) {
			memset(v->value, 0, strlen(v->value));
			wfree(v->value);
			v->value = wstrdup(mine->value);
			v->keep = mine->keep;
			v->edited = True;
		} else {
			v = wmalloc(sizeof(ImportVar));
			v->name = wstrdup(mine->name);
			v->value = wstrdup(mine->value);
			v->from = mine->from ? wstrdup(mine->from) : NULL;
			v->keep = mine->keep;
			v->edited = True;
			WMAddToArray(now, v);
		}
	}
	WMReleasePropList(files);
	project_free(p);
	WMFreeArray(im->vars);
	im->vars = now;
	im->at = -1;
	fillVars(im);
	showVar(im, -1);
}

static void importChecked(WMWidget *w, void *data)
{
	(void)w;
	readVars(data);
}

static void varChosen(WMWidget *w, void *data)
{
	ProjectImport *im = data;
	int row = rows_selected(im->rows);

	(void)w;
	commitVar(im);
	showVar(im, row);
	fillVars(im);
}

/* what the fields say kept now, so the list says it too */
static void varApplied(WMWidget *w, void *data)
{
	ProjectImport *im = data;

	(void)w;
	commitVar(im);
	fillVars(im);
}

static void varShowClicked(WMWidget *w, void *data)
{
	ProjectImport *im = data;

	(void)w;
	WMSetTextFieldSecure(im->varValue, !WMGetButtonSelected(im->show));
}

static void addVarClicked(WMWidget *w, void *data)
{
	ProjectImport *im = data;
	ImportVar *v = wmalloc(sizeof(ImportVar));

	(void)w;
	commitVar(im);
	v->name = wstrdup("");
	v->value = wstrdup("");
	v->keep = True;
	v->edited = True;
	WMAddToArray(im->vars, v);
	showVar(im, (int)WMGetArrayItemCount(im->vars) - 1);
	fillVars(im);
	WMSetFocusToWidget(im->varName);
}

static void removeVarAt(ProjectImport *im, int i)
{
	if (i < 0 || i >= (int)WMGetArrayItemCount(im->vars))
		return;
	WMDeleteFromArray(im->vars, i);
	showVar(im, -1);
	fillVars(im);
}

static void removeVarClicked(WMWidget *w, void *data)
{
	ProjectImport *im = data;

	(void)w;
	removeVarAt(im, im->at);
}

static void importingClosed(void *data)
{
	ProjectImport *im = data;

	WMSetTextFieldText(im->varValue, "");
	WMFreeArray(im->vars);
	WMFreeArray(im->files);
	WMFreeArray(im->checks);
	wfree(im->root);
	wfree(im);
}

static void wipeValuesOf(WMPropList *values)
{
	WMPropList *keys = WMGetPLDictionaryKeys(values);
	int i;

	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		char *v = WMGetFromPLString(WMGetFromPLDictionary(values, WMGetFromPLArray(keys, i)));

		if (v)
			memset(v, 0, strlen(v));
	}
	WMReleasePropList(keys);
	WMReleasePropList(values);
}

/* a list of names for the person: its heading and the names, nothing when it has none (new) */
static char *namesSaid(const char *heading, WMPropList *names)
{
	char *out, *t;
	int i;

	if (names == NULL || !WMIsPLArray(names) || WMGetPropListItemCount(names) == 0)
		return wstrdup("");
	out = wstrprintf("%s (%d):", heading, WMGetPropListItemCount(names));
	for (i = 0; i < WMGetPropListItemCount(names); i++) {
		t = wstrprintf("%s %s", out, WMGetFromPLString(WMGetFromPLArray(names, i)));
		wfree(out);
		out = t;
	}
	t = wstrprintf("%s\n", out);
	wfree(out);
	return t;
}

static void keptCame(WMPropList *answer, const char *why, void *data)
{
	Keeping *k = data;
	char *made, *changed, *same, *absent, *empty, *text, *saving = NULL;
	const char *title = k->update ? _("Update the Project") : _("Import a Project");

	if (answer == NULL) {
		if (why)
			gui_error(title, why);
	} else {
		if (!project_save(k->p, &saving)) {
			gui_error(title, saving);
			wfree(saving);
		}
		made = namesSaid(_("New"), pl_get(answer, "Made"));
		changed = namesSaid(_("Updated"), pl_get(answer, "Changed"));
		same = namesSaid(_("Already the same"), pl_get(answer, "Same"));
		absent = namesSaid(_("In the keyring, not in the files (left as they are)"), pl_get(answer, "Absent"));
		empty = namesSaid(_("With no value (not kept)"), k->empty);
		text = wstrprintf(_("Project \"%s\":\n\n%s%s%s%s%s\nThe project's files were not changed."), k->name, made,
				  changed, same, absent, empty);
		WMShowAlertPanel(app.scr, app.win, title, text, _("OK"), NULL, NULL, NULL, NULL);
		wfree(text);
		wfree(made);
		wfree(changed);
		wfree(same);
		wfree(absent);
		wfree(empty);
		sealedRefresh();
	}
	project_free(k->p);
	WMReleasePropList(k->empty);
	wfree(k->name);
	wfree(k);
}

static void importClicked(WMWidget *w, void *data)
{
	ProjectImport *im = data;
	WMPropList *secrets = WMCreatePLDictionary(NULL, NULL), *empty = WMCreatePLArray(NULL), *request;
	Keeping *k;
	char *full, *bad = NULL;
	int i;

	(void)w;
	commitVar(im);
	for (i = 0; i < (int)WMGetArrayItemCount(im->vars) && bad == NULL; i++) {
		ImportVar *v = WMGetFromArray(im->vars, i);

		if (!v->keep)
			continue;
		if (!variableNamed(v->name)) {
			bad = wstrprintf(_("\"%s\" is not a variable's name: letters, digits and _, not a digit first."), v->name);
		} else if (!*v->value) {
			WMPropList *n = pl_str(v->name);

			WMAddToPLArray(empty, n);
			WMReleasePropList(n);
		} else {
			pl_put_str(secrets, v->name, v->value);
		}
	}
	if (bad || WMGetPropListItemCount(secrets) == 0) {
		gui_error(im->update ? _("Update the Project") : _("Import a Project"),
			  bad ? bad : _("Nothing to keep: mark a variable to keep and give it a value."));
		wfree(bad);
		wipeValuesOf(secrets);
		WMReleasePropList(empty);
		return;
	}
	k = wmalloc(sizeof(Keeping));
	/* its files the project's only when asked: an example file's values are no update for later */
	k->p = importingProject(im, WMGetButtonSelected(im->useFiles));
	k->update = im->update;
	k->empty = empty;
	full = project_name(k->p);
	k->name = wstrdup(full);
	request = pl_dict("Op", "PutSecrets", "Project", full, NULL);
	pl_put(request, "Secrets", WMRetainPropList(secrets));
	broker_call(request, keptCame, k);
	WMReleasePropList(request);
	wipeValuesOf(secrets);
	wfree(full);
	panel_close(im->panel);
}

/* the panel of a folder's project, in pages: the project and its files; its variables, edited or added.
 * Under them, always seen: how many go, and Import */
static void importPanel(const char *root, Bool update)
{
	ProjectImport *im = wmalloc(sizeof(ProjectImport));
	Project *p = project_find(root, NULL);
	WMPropList *chosen = project_files(p);
	const char *base = strrchr(root, '/');
	char *name = project_name(p);
	WMBox *row;
	int i, j;

	im->root = wstrdup(root);
	im->update = update;
	im->at = -1;
	im->files = project_env_files(root);
	im->checks = WMCreateArray(8);
	im->vars = WMCreateArrayWithDestructor(32, freeImportVar);
	im->panel = panel_new(update ? _("Update the Project") : _("Import a Project"), "folder", name, root);
	panel_on_close(im->panel, importingClosed, im);

	/* the project: its name, its environment, the files its variables come from */
	panel_tab(im->panel, _("Project"));
	im->name = panel_entry(im->panel, _("Project"), name, False);
	WMSetTextFieldPlaceholder(im->name, base && base[1] ? base + 1 : root);
	im->env = panel_entry(im->panel, _("Environment"), "", False);
	WMSetTextFieldPlaceholder(im->env, _("none (dev, test, prod...)"));
	panel_section(im->panel, _("Files of variables"));
	for (i = 0; i < (int)WMGetArrayItemCount(im->files); i++) {
		const char *f = WMGetFromArray(im->files, i);
		Bool on = False;

		for (j = 0; j < WMGetPropListItemCount(chosen); j++)
			on |= strcmp(WMGetFromPLString(WMGetFromPLArray(chosen, j)), f) == 0;
		WMAddToArray(im->checks, panel_check(im->panel, f, on, importChecked, im));
	}
	if (WMGetArrayItemCount(im->files) == 0)
		panel_note(im->panel, _("This folder has no file of variables (.env, .env.*): add the variables in Variables."));
	panel_section(im->panel, _("Later"));
	im->useFiles = panel_check(im->panel, _("Update from these files later"), True, NULL, NULL);
	panel_note(im->panel, _("Off for an example file (.env.example): its values then never come back over the ones "
				"kept. The project's files are never changed."));

	/* its variables: the list, the one chosen edited under it */
	panel_tab(im->panel, _("Variables"));
	im->rows = panel_rows(im->panel, 7, 16, varRowProc, varRowMenu, im, _("No variable: add one."));
	WMSetListAction(rows_list(im->rows), varChosen, im);
	im->varName = panel_entry(im->panel, _("Name"), "", False);
	im->varValue = panel_entry(im->panel, _("Value"), "", True);
	row = panel_joined(im->varValue);
	im->show = WMCreateButton(row, WBTToggle);
	{
		WMPixmap *pix = WMCreatePixmapFromIconName(app.scr, "view-reveal-symbolic", 16);

		if (pix) {
			WMSetButtonImage(im->show, pix);
			WMSetButtonImagePosition(im->show, WIPImageOnly);
			WMReleasePixmap(pix);
		} else {
			WMSetButtonText(im->show, _("Show"));
		}
	}
	WMSetBalloonTextForView(_("Show the value"), WMWidgetView(im->show));
	WMSetButtonAction(im->show, varShowClicked, im);
	WMAddBoxWidget(row, im->show, False, False);
	WMMapSubwidgets(row);
	im->keep = panel_check(im->panel, _("Keep in the keyring"), True, varApplied, im);
	row = panel_row(im->panel);
	panel_button(row, _("Add Variable"), addVarClicked, im);
	panel_button(row, _("Remove"), removeVarClicked, im);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Apply"), varApplied, im);
	WMMapSubwidgets(row);

	/* under the pages: how many go, then the broker's window says what changes */
	panel_tabs_end(im->panel);
	im->summary = panel_note(im->panel, "");
	row = panel_row(im->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, update ? _("Update\xe2\x80\xa6") : _("Import\xe2\x80\xa6"), importClicked, im);
	WMMapSubwidgets(row);
	readVars(im);
	panel_show(im->panel);
	WMReleasePropList(chosen);
	wfree(name);
	project_free(p);
}

/* a folder chosen, its project's panel */
void project_import(void)
{
	char *root = gui_choose_folder(_("The Project's Folder"));

	if (root) {
		importPanel(root, False);
		wfree(root);
	}
}

static void importProjectChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	project_import();
}

/* a project imported already, brought up to date with its files: its first folder's panel */
static void updateProjectChosen(WMWidget *w, void *data)
{
	ProjectPlace *pp = data;
	WMPropList *folders = project_folders(pp->name);

	(void)w;
	if (WMGetPropListItemCount(folders) == 0)
		gui_error(_("Update the Project"), _("wmkeys knows no folder of this project (kept with wmkeys set-secret)."));
	else
		importPanel(WMGetFromPLString(WMGetFromPLArray(folders, 0)), True);
	WMReleasePropList(folders);
}

static void projectMenu(Place *p, WMMenu *m)
{
	WMAddMenuItem(m, _("Update from Its Files\xe2\x80\xa6"), updateProjectChosen, p);
	WMAddMenuItem(m, _("Import a Project\xe2\x80\xa6"), importProjectChosen, NULL);
	WMAddMenuSeparator(m);
	WMAddMenuItem(m, _("Remove Project\xe2\x80\xa6"), removeProjectChosen, p);
}

/* the place that says there is no project yet: a project imported */
static void placeholderMenu(Place *p, WMMenu *m)
{
	(void)p;
	WMAddMenuItem(m, _("Import a Project\xe2\x80\xa6"), importProjectChosen, NULL);
}

static void projectProperties(Place *p)
{
	ProjectPlace *pp = (ProjectPlace *)p;
	Panel *panel = panel_new(_("Project"), "folder", pp->name, *pp->folder ? pp->folder : NULL);
	char count[32];

	snprintf(count, sizeof(count), "%d", secretsCount(p));
	panel_field(panel, _("Project"), pp->name);
	panel_field(panel, _("Folder"), *pp->folder ? pp->folder : _("not known (kept with wmkeys set-secret)"));
	panel_field(panel, _("Secrets"), count);
	panel_note(panel, _("Its secrets go to a command run in its folder: wmkeys run -- COMMAND."));
	{
		WMBox *row = panel_row(panel);

		ProjectAsked *pa = wmalloc(sizeof(ProjectAsked));

		pa->panel = panel;
		pa->name = wstrdup(pp->name);
		panel_on_close(panel, projectAskedClosed, pa);
		panel_button(row, _("Remove Project\xe2\x80\xa6"), removeProjectClicked, pa);
		WMAddBoxSpace(row, 0, True);
		WMMapSubwidgets(row);
	}
	panel_show(panel);
}

static void freeProjectPlace(ProjectPlace *pp)
{
	view_remove_place(&pp->place);
	wfree(pp->place.name);
	wfree(pp->name);
	wfree(pp->folder);
	WMFreeArray(pp->items);
	wfree(pp);
}

/* by folder, then by name: those of one folder side by side */
static int byFolder(const void *a, const void *b)
{
	const ProjectPlace *x = *(ProjectPlace *const *)a, *y = *(ProjectPlace *const *)b;
	int c = strcmp(*x->folder ? x->folder : "\xff", *y->folder ? y->folder : "\xff");

	return c ? c : strcmp(x->name, y->name);
}

/* by project, then by name */
static int bySecret(const void *a, const void *b)
{
	WMSecretItem *x = *(WMSecretItem *const *)a, *y = *(WMSecretItem *const *)b;
	int c = strcmp(attrOr(x, PROJECT_ATTRIBUTE, ""), attrOr(y, PROJECT_ATTRIBUTE, ""));

	return c ? c : strcmp(attrOr(x, NAME_ATTRIBUTE, ""), attrOr(y, NAME_ATTRIBUTE, ""));
}

/* the places of the projects as the secrets are now: those gone removed, the new ones added, in the
 * order of their folders; with none, the place that says how to keep some */
static void projectsChanged(void)
{
	WMArray *now = WMCreateArray(8);
	int i, j;

	WMSortArray(ac.secrets, bySecret);
	for (i = 0; i < (int)WMGetArrayItemCount(ac.secrets); i++) {
		WMSecretItem *s = WMGetFromArray(ac.secrets, i);
		const char *env;
		char *name = projectOf(s, &env);
		ProjectPlace *pp = NULL;

		for (j = 0; j < (int)WMGetArrayItemCount(now) && pp == NULL; j++)
			if (strcmp(((ProjectPlace *)WMGetFromArray(now, j))->name, name) == 0)
				pp = WMGetFromArray(now, j);
		if (pp == NULL) {
			pp = wmalloc(sizeof(ProjectPlace));
			pp->name = wstrdup(name);
			pp->folder = foldersOf(name);
			pp->items = WMCreateArray(8);
			pp->place.section = SECTION_PROJECTS;
			pp->place.name = wstrdup(name);
			pp->place.icon = "folder";
			pp->place.count = secretsCount;
			pp->place.row = secretsRow;
			pp->place.open = secretsOpen;
			pp->place.delete_item = secretsDelete;
			pp->place.properties = projectProperties;
			pp->place.menu = projectMenu;
			pp->place.make = project_import;
			WMAddToArray(now, pp);
		}
		WMAddToArray(pp->items, s);
		wfree(name);
	}
	WMSortArray(now, byFolder);
	/* the places there already keep their place (and the one shown); the others come and go */
	for (i = (int)WMGetArrayItemCount(ac.projectPlaces) - 1; i >= 0; i--) {
		ProjectPlace *old = WMGetFromArray(ac.projectPlaces, i);
		Bool kept = False;

		for (j = 0; j < (int)WMGetArrayItemCount(now) && !kept; j++) {
			ProjectPlace *pp = WMGetFromArray(now, j);

			if (strcmp(pp->name, old->name) == 0 && strcmp(pp->folder, old->folder) == 0) {
				WMFreeArray(old->items);
				old->items = pp->items;
				pp->items = NULL;
				WMReplaceInArray(now, j, old);
				wfree(pp->place.name);
				wfree(pp->name);
				wfree(pp->folder);
				wfree(pp);
				kept = True;
			}
		}
		if (!kept)
			freeProjectPlace(old);
	}
	WMEmptyArray(ac.projectPlaces);
	for (i = 0; i < (int)WMGetArrayItemCount(now); i++) {
		ProjectPlace *pp = WMGetFromArray(now, i);

		WMAddToArray(ac.projectPlaces, pp);
		if (!pp->added) {
			pp->added = True;
			view_add_place(&pp->place);
		} else {
			view_changed(&pp->place);
		}
	}
	WMFreeArray(now);
	if (WMGetArrayItemCount(ac.projectPlaces) && ac.projectsShown) {
		view_remove_place(&ac.projects);
		ac.projectsShown = False;
	} else if (WMGetArrayItemCount(ac.projectPlaces) == 0 && !ac.projectsShown) {
		view_add_place(&ac.projects);
		ac.projectsShown = True;
	} else if (ac.projectsShown) {
		view_changed(&ac.projects);
	}
}

static void sealedFound(WMArray *items, const char *why, void *data)
{
	int i, j;

	(void)why;
	(void)data;
	ac.asking = False;
	WMFreeArray(ac.clients);
	WMFreeArray(ac.tokens);
	WMFreeArray(ac.grants);
	if (ac.secrets)
		WMFreeArray(ac.secrets);
	ac.secrets = WMCreateArrayWithDestructor(8, (void (*)(void *))WMFreeSecretItem);
	ac.clients = WMCreateArrayWithDestructor(4, (void (*)(void *))WMFreeSecretItem);
	ac.tokens = WMCreateArrayWithDestructor(4, (void (*)(void *))WMFreeSecretItem);
	ac.grants = WMCreateArrayWithDestructor(4, (void (*)(void *))WMFreeSecretItem);
	WMEmptyArray(ac.accountRows);
	WMEmptyArray(ac.texts);
	for (i = 0; items && i < (int)WMGetArrayItemCount(items); i++) {
		WMSecretItem *it = WMGetFromArray(items, i);
		const char *kind = attr(it, KIND_ATTRIBUTE);
		WMArray *to = kind == NULL ? NULL : strcmp(kind, KIND_CLIENT) == 0 ? ac.clients :
			      strcmp(kind, KIND_TOKEN) == 0 ? ac.tokens : strcmp(kind, KIND_GRANT) == 0 ? ac.grants :
			      strcmp(kind, KIND_SECRET) == 0 ? ac.secrets : NULL;

		if (to) {
			WMAddToArray(to, it);
			WMReplaceInArray(items, i, NULL);
		}
	}
	if (items)
		WMFreeArray(items);
	for (i = 0; i < (int)WMGetArrayItemCount(ac.clients); i++) {
		WMSecretItem *c = WMGetFromArray(ac.clients, i);

		WMAddToArray(ac.accountRows, c);
		for (j = 0; j < (int)WMGetArrayItemCount(ac.tokens); j++) {
			WMSecretItem *k = WMGetFromArray(ac.tokens, j);

			if (strcmp(attrOr(k, ACCOUNT_ATTRIBUTE, ""), attrOr(c, ACCOUNT_ATTRIBUTE, "")) == 0)
				WMAddToArray(ac.accountRows, k);
		}
	}
	view_changed(&ac.accounts);
	view_changed(&ac.agents);
	projectsChanged();
	if (ac.again) {
		ac.again = False;
		sealedRefresh();
	}
}

static void sealedRefresh(void)
{
	WMPropList *sealedOnly;

	if (ac.asking) {
		ac.again = True;
		return;
	}
	ac.asking = True;
	sealedOnly = pl_dict(WMSecretSealedAttribute, "yes", NULL);
	WMSecretsSearch(sealedOnly, sealedFound, NULL);
	WMReleasePropList(sealedOnly);
}

static Place providersPlace;

static void providersCame(WMPropList *answer, const char *why, void *data)
{
	(void)data;
	if (answer == NULL) {
		/* no helper: the places say why, instead of looking empty (a copy: the next why replaces it) */
		static char *noHelper;

		wfree(noHelper);
		noHelper = wstrdup(why ? why : helper_why());
		ac.accounts.empty = ac.agents.empty = ac.projects.empty = providersPlace.empty = noHelper;
		view_changed(&ac.accounts);
		view_changed(&ac.agents);
		view_changed(&ac.projects);
		view_changed(&providersPlace);
		return;
	}
	if (answer && pl_get(answer, "Providers")) {
		if (ac.providers)
			WMReleasePropList(ac.providers);
		ac.providers = WMRetainPropList(pl_get(answer, "Providers"));
		view_changed(&ac.accounts);
		view_changed(&providersPlace);
	}
}

static void askProviders(void)
{
	WMPropList *r = pl_dict("Op", "Providers", NULL);

	broker_call(r, providersCame, NULL);
	WMReleasePropList(r);
}

static void brokerAnswered(WMPropList *answer, const char *why, void *data)
{
	(void)answer;
	if (why)
		gui_error(data ? data : _("Accounts"), why);
	sealedRefresh();
}

/* the names of a dictionary's keys, NULL ended (new; the strings the array's) */
static const char **namesOf(WMPropList *dict, WMPropList **keysOut)
{
	WMPropList *keys = dict && WMIsPLDictionary(dict) ? WMGetPLDictionaryKeys(dict) : WMCreatePLArray(NULL);
	const char **names = wmalloc(sizeof(char *) * ((size_t)WMGetPropListItemCount(keys) + 1));
	int i;

	for (i = 0; i < WMGetPropListItemCount(keys); i++)
		names[i] = WMGetFromPLString(WMGetFromPLArray(keys, i));
	names[i] = NULL;
	*keysOut = keys;
	return names;
}

/* --- importing a client ----------------------------------------------------------------------- */

typedef struct {
	char *path;	/* the JSON file; NULL: the client given in the form */
	WMTextField *account, *clientId, *clientSecret;
	WMPopUpButton *provider;
	WMButton *testing, *forget;
	WMPropList *keys;
	const char **names;
} Importing;

static void freeImporting(Importing *im)
{
	WMReleasePropList(im->keys);
	wfree(im->names);
	wfree(im->path);
	wfree(im);
}

static void imported(WMPropList *answer, const char *why, void *data)
{
	Importing *im = data;

	(void)answer;
	if (why) {
		gui_error(_("Import Client"), why);
	} else if (im->forget && WMGetButtonSelected(im->forget)) {
		/* kept in the keyring: the file on the disk is a copy of the secret no longer needed */
		struct stat st;
		int fd = open(im->path, O_WRONLY | O_CLOEXEC);

		if (fd >= 0 && fstat(fd, &st) == 0) {
			char zero[512] = { 0 };
			off_t left = st.st_size;

			while (left > 0) {
				size_t n = left < (off_t)sizeof(zero) ? (size_t)left : sizeof(zero);

				if (write(fd, zero, n) <= 0)
					break;
				left -= (off_t)n;
			}
			fsync(fd);
		}
		if (fd >= 0)
			close(fd);
		unlink(im->path);
	}
	freeImporting(im);
	sealedRefresh();
}

/* text as a JSON string, quoted, added to d */
static void jsonString(WMData *d, const char *s)
{
	WMAppendDataBytes(d, "\"", 1);
	for (; *s; s++) {
		if (*s == '"' || *s == '\\')
			WMAppendDataBytes(d, "\\", 1);
		if ((unsigned char)*s >= 0x20)
			WMAppendDataBytes(d, s, 1);
	}
	WMAppendDataBytes(d, "\"", 1);
}

/* the client given in the form, as the JSON a provider's console gives (new; NULL: no ID) */
static char *clientJson(Importing *im)
{
	char *id = form_value(im->clientId), *secret = form_value(im->clientSecret), *out = NULL, zero = 0;
	WMData *d = WMCreateDataWithCapacity(256);

	if (*id) {
		WMAppendDataBytes(d, "{\"client_id\":", 13);
		jsonString(d, id);
		if (*secret) {
			WMAppendDataBytes(d, ",\"client_secret\":", 17);
			jsonString(d, secret);
		}
		WMAppendDataBytes(d, "}", 1);
		WMAppendDataBytes(d, &zero, 1);
		out = wstrdup(WMDataBytes(d));
		memset((void *)WMDataBytes(d), 0, WMGetDataLength(d));
	}
	WMReleaseData(d);
	memset(secret, 0, strlen(secret));
	wfree(secret);
	wfree(id);
	return out;
}

static void importAnswered(Form *f, Bool ok, void *data)
{
	Importing *im = data;
	char *json, *account;
	int p = WMGetPopUpButtonSelectedItem(im->provider);
	WMPropList *r;

	(void)f;
	if (ok && im->path == NULL) {
		if ((json = clientJson(im)) == NULL) {
			gui_error(_("Import Client"), _("Give the client's ID, as its provider shows it."));
			freeImporting(im);
			return;
		}
	} else if (!ok || (json = gui_read_file(im->path, MAX_JSON)) == NULL) {
		if (ok)
			gui_error(_("Import Client"), _("The file can not be read"));
		freeImporting(im);
		return;
	}
	account = form_value(im->account);
	r = pl_dict("Op", "ImportClient", "Account", account, "Provider", p >= 0 && im->names[p] ? im->names[p] : "",
		    "Testing", WMGetButtonSelected(im->testing) ? "yes" : "no", "Json", json, NULL);
	broker_call(r, imported, im);
	WMReleasePropList(r);
	memset(json, 0, strlen(json));
	wfree(json);
	wfree(account);
}

/* an account: from the file of its client, asked */
static void accountNew(void)
{
	account_import(NULL);
}

void account_import(const char *given)
{
	Importing *im;
	Form *f;
	char *path = given ? wstrdup(given) : NULL;
	const char **shown;
	int i;

	if (ac.providers == NULL || WMGetPropListItemCount(ac.providers) == 0) {
		askProviders();
		gui_error(_("OAuth Account"), ac.providers ? _("Describe its provider first (+, OAuth Provider): any provider "
								  "of OAuth 2.0.") :
			  helper_why());
		return;
	}
	im = wmalloc(sizeof(Importing));
	im->path = path;
	im->names = namesOf(ac.providers, &im->keys);
	for (i = 0; im->names[i]; i++)
		;
	shown = wmalloc(sizeof(char *) * ((size_t)i + 1));
	for (i = 0; im->names[i]; i++)
		shown[i] = providerName(im->names[i]);
	shown[i] = NULL;
	f = form_new(_("OAuth Account"), path ? _("The client is kept sealed in the keyring: no program reads it but the keyring's "
						    "helper.") :
		     _("Make a client of a desktop program in the provider's console (or import the JSON it gives, from a "
		       "file). It is kept sealed in the keyring; the account's password is never asked: you allow it in the "
		       "browser."));
	im->account = form_text(f, _("Account:"), "", False);
	WMSetTextFieldPlaceholder(im->account, _("you@example.com"));
	im->provider = form_choice(f, _("Provider:"), shown, 0);
	wfree(shown);
	if (path == NULL) {
		im->clientId = form_text(f, _("Client ID:"), "", False);
		im->clientSecret = form_text(f, _("Client secret:"), "", True);
		WMSetTextFieldPlaceholder(im->clientSecret, _("none for a public client"));
	}
	im->testing = form_check(f, _("Its program is in test mode (its tokens expire soon)"), False);
	if (path)
		im->forget = form_check(f, _("Delete the JSON file once it is kept"), True);
	form_show(f, _("Import"), importAnswered, im);
}

/* --- authorizing a profile ------------------------------------------------------------------- */

typedef struct {
	char *account;
	WMPopUpButton *profile;
	WMPropList *keys;
	const char **names;
} Authorizing;

static void authorized(WMPropList *answer, const char *why, void *data)
{
	(void)answer;
	(void)data;
	if (why)
		gui_error(_("Authorize"), why);
	sealedRefresh();
}

static void authorizeAnswered(Form *f, Bool ok, void *data)
{
	Authorizing *a = data;
	int i = WMGetPopUpButtonSelectedItem(a->profile);

	(void)f;
	if (ok && i >= 0 && a->names[i]) {
		WMPropList *r = pl_dict("Op", "Authorize", "Account", a->account, "Profile", a->names[i], NULL);

		broker_call(r, authorized, NULL);
		WMReleasePropList(r);
	}
	WMReleasePropList(a->keys);
	wfree(a->names);
	wfree(a->account);
	wfree(a);
}

static void authorizeAccount(WMSecretItem *client)
{
	WMPropList *profiles = pl_get(pl_get(ac.providers, attr(client, PROVIDER_ATTRIBUTE)), "Profiles");
	Authorizing *a = wmalloc(sizeof(Authorizing));
	const char **shown;
	char *text;
	Form *f;
	int i;

	a->account = wstrdup(attrOr(client, ACCOUNT_ATTRIBUTE, ""));
	a->names = namesOf(profiles, &a->keys);
	for (i = 0; a->names[i]; i++)
		;
	shown = wmalloc(sizeof(char *) * ((size_t)i + 1));
	for (i = 0; a->names[i]; i++) {
		const char *d = pl_get_str(pl_get(profiles, a->names[i]), "Description");

		shown[i] = d ? keep(wstrprintf("%s \xe2\x80\x94 %s", a->names[i], _(d))) : a->names[i];
	}
	shown[i] = NULL;
	text = wstrprintf(_("The browser opens the provider's page: sign in as %s and allow it. The token goes "
			    "straight to the keyring."), a->account);
	f = form_new(_("Authorize a Profile"), text);
	wfree(text);
	a->profile = form_choice(f, _("Profile:"), shown, 0);
	wfree(shown);
	form_show(f, _("Open the Browser"), authorizeAnswered, a);
}

/* --- an account's panel, a profile's panel, an agent's panel -------------------------------------- */

typedef struct {
	Panel *panel;
	WMSecretItem *it;
} Sealed;

static void sealedClosed(void *data)
{
	Sealed *s = data;

	WMFreeSecretItem(s->it);
	wfree(s);
}

static Sealed *sealedPanel(WMSecretItem *it, const char *title, const char *icon, const char *heading, const char *sub)
{
	Sealed *s = wmalloc(sizeof(Sealed));

	s->it = copyItem(it);
	s->panel = panel_new(title, icon, heading, sub);
	panel_on_close(s->panel, sealedClosed, s);
	return s;
}

static void authorizeClicked(WMWidget *w, void *data)
{
	Sealed *s = data;

	(void)w;
	authorizeAccount(s->it);
	panel_close(s->panel);
}

static void consoleClicked(WMWidget *w, void *data)
{
	Sealed *s = data;
	const char *url = pl_get_str(pl_get(ac.providers, attr(s->it, PROVIDER_ATTRIBUTE)), "ConsoleURL");

	(void)w;
	if (url)
		WMOpenURI(app.scr, app.win, url);
}

static void forgetClientClicked(WMWidget *w, void *data)
{
	Sealed *s = data;
	char *text = wstrprintf(_("The OAuth client of %s is forgotten; its profiles stay until revoked."),
				attrOr(s->it, ACCOUNT_ATTRIBUTE, "?"));

	(void)w;
	askDelete(_("Forget Client"), text, s->it->path);
	wfree(text);
	panel_close(s->panel);
}

static void tested(WMPropList *answer, const char *why, void *data)
{
	(void)answer;
	(void)data;
	if (why)
		gui_error(_("Test"), why);
	else
		WMShowAlertPanel(app.scr, app.win, _("Test"), _("The provider accepted the token."), _("OK"), NULL, NULL, NULL,
				 NULL);
}

static void testClicked(WMWidget *w, void *data)
{
	Sealed *s = data;
	WMPropList *r = pl_dict("Op", "Test", "Account", attrOr(s->it, ACCOUNT_ATTRIBUTE, ""), "Profile",
				attrOr(s->it, PROFILE_ATTRIBUTE, ""), "Provider", attrOr(s->it, PROVIDER_ATTRIBUTE, ""), NULL);

	(void)w;
	broker_call(r, tested, NULL);
	WMReleasePropList(r);
}

static void revokeAnswered(WMAlertPanel *alert, int result, void *data)
{
	WMPropList *r = data;

	(void)alert;
	if (result == WAPRDefault)
		broker_call(r, brokerAnswered, NULL);
	WMReleasePropList(r);
}

static void revokeProfileClicked(WMWidget *w, void *data)
{
	Sealed *s = data;
	char *text = wstrprintf(_("The profile \"%s\" of %s is revoked at the provider and forgotten, with the agents' "
				  "access to it."), attrOr(s->it, PROFILE_ATTRIBUTE, "?"), attrOr(s->it, ACCOUNT_ATTRIBUTE, "?"));

	(void)w;
	WMShowAlertPanel(app.scr, app.win, _("Revoke"), text, _("Revoke"), _("Cancel"), NULL, revokeAnswered,
			 pl_dict("Op", "Revoke", "Account", attrOr(s->it, ACCOUNT_ATTRIBUTE, ""), "Profile",
				 attrOr(s->it, PROFILE_ATTRIBUTE, ""), NULL));
	wfree(text);
	panel_close(s->panel);
}

static void grantForClicked(WMWidget *w, void *data)
{
	Sealed *s = data;

	(void)w;
	panel_close(s->panel);
	grant_new();
}


/* the item menu's Delete: a client forgotten, a profile revoked at its provider */
static void accountsDelete(Place *p, int i)
{
	WMSecretItem *it = accountRow(i);
	char *text;

	(void)p;
	if (it == NULL)
		return;
	if (strcmp(attrOr(it, KIND_ATTRIBUTE, ""), KIND_CLIENT) == 0) {
		text = wstrprintf(_("The OAuth client of %s is forgotten; its profiles stay until revoked."),
				  attrOr(it, ACCOUNT_ATTRIBUTE, "?"));
		askDelete(_("Forget Client"), text, it->path);
	} else {
		text = wstrprintf(_("The profile \"%s\" of %s is revoked at the provider and forgotten, with the agents' "
				    "access to it."), attrOr(it, PROFILE_ATTRIBUTE, "?"), attrOr(it, ACCOUNT_ATTRIBUTE, "?"));
		WMShowAlertPanel(app.scr, app.win, _("Revoke"), text, _("Revoke"), _("Cancel"), NULL, revokeAnswered,
				 pl_dict("Op", "Revoke", "Account", attrOr(it, ACCOUNT_ATTRIBUTE, ""), "Profile",
					 attrOr(it, PROFILE_ATTRIBUTE, ""), NULL));
	}
	wfree(text);
}
static void accountsOpen(Place *p, int i)
{
	WMSecretItem *it = accountRow(i);
	Sealed *s;
	WMBox *row;

	(void)p;
	if (strcmp(attrOr(it, KIND_ATTRIBUTE, ""), KIND_CLIENT) == 0) {
		s = sealedPanel(it, _("Account"), "avatar-default", attrOr(it, ACCOUNT_ATTRIBUTE, "?"),
				_("Its OAuth client is sealed: read by the keyring's helper alone"));
		panel_field(s->panel, _("Provider"), providerName(attr(it, PROVIDER_ATTRIBUTE)));
		panel_field(s->panel, _("Client"), attr(it, CLIENT_ID_ATTRIBUTE));
		panel_field(s->panel, _("Test mode"), strcmp(attrOr(it, TESTING_ATTRIBUTE, "no"), "yes") == 0 ? _("yes") : _("no"));
		panel_field(s->panel, _("Imported"), gui_date(it->created));
		row = panel_row(s->panel);
		panel_button(row, _("Forget"), forgetClientClicked, s);
		WMAddBoxSpace(row, 0, True);
		panel_button(row, _("Provider's Console"), consoleClicked, s);
		panel_button(row, _("Authorize a Profile\xe2\x80\xa6"), authorizeClicked, s);
	} else {
		char *heading = wstrprintf(_("Profile \"%s\""), attrOr(it, PROFILE_ATTRIBUTE, "?"));

		s = sealedPanel(it, _("Profile"), "dialog-password", heading, attrOr(it, ACCOUNT_ATTRIBUTE, ""));
		wfree(heading);
		panel_field(s->panel, _("Scopes"), attr(it, SCOPES_ATTRIBUTE));
		panel_field(s->panel, _("Authorized"), gui_date(atol(attrOr(it, AUTHORIZED_ATTRIBUTE, "0"))));
		panel_field(s->panel, _("Refresh token"), _("sealed: never given to a program"));
		row = panel_row(s->panel);
		panel_button(row, _("Revoke"), revokeProfileClicked, s);
		WMAddBoxSpace(row, 0, True);
		panel_button(row, _("Test"), testClicked, s);
		panel_button(row, _("Agent Access\xe2\x80\xa6"), grantForClicked, s);
	}
	WMMapSubwidgets(row);
	panel_show(s->panel);
}

static void revokeGrantClicked(WMWidget *w, void *data)
{
	Sealed *s = data;
	char *text = wstrprintf(_("The agent \"%s\" can no longer ask for tokens of %s. Tokens it already has end within "
				  "the hour."), attrOr(s->it, AGENT_ATTRIBUTE, "?"), attrOr(s->it, ACCOUNT_ATTRIBUTE, "?"));

	(void)w;
	askDelete(_("Revoke Access"), text, s->it->path);
	wfree(text);
	panel_close(s->panel);
}

static void showLog(void)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char *path = state && *state ? wstrprintf("%s/waymaker/wmkeys.log", state) :
		     wstrprintf("%s/.local/state/waymaker/wmkeys.log", home ? home : "");
	char *all = gui_read_file(path, 1u << 20), *start;
	int lines = 0;

	wfree(path);
	if (all == NULL || *all == 0) {
		gui_error(_("What the Agents Took"), _("No agent has asked for anything yet."));
		wfree(all);
		return;
	}
	for (start = all + strlen(all); start > all; start--)
		if (start[-1] == '\n' && ++lines > 16)
			break;
	WMShowAlertPanel(app.scr, app.win, _("What the Agents Took"), start, _("Close"), NULL, NULL, NULL, NULL);
	wfree(all);
}

static void logClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showLog();
}


/* the item menu's Delete: the agent's access revoked */
static void agentsDelete(Place *p, int i)
{
	WMSecretItem *g = WMGetFromArray(ac.grants, i);
	char *text;

	(void)p;
	if (g == NULL)
		return;
	text = wstrprintf(_("The agent \"%s\" can no longer ask for tokens of %s. Tokens it already has end within the hour."),
			  attrOr(g, AGENT_ATTRIBUTE, "?"), attrOr(g, ACCOUNT_ATTRIBUTE, "?"));
	askDelete(_("Revoke Access"), text, g->path);
	wfree(text);
}
static void agentsOpen(Place *p, int i)
{
	WMSecretItem *g = WMGetFromArray(ac.grants, i);
	const char *exp = attr(g, EXPIRES_ATTRIBUTE);
	char *sub = wstrprintf("%s \xe2\x80\x94 %s", attrOr(g, ACCOUNT_ATTRIBUTE, "?"), attrOr(g, PROFILE_ATTRIBUTE, "?"));
	Sealed *s = sealedPanel(g, _("Agent Access"), "system-users", attrOr(g, AGENT_ATTRIBUTE, "?"), sub);
	WMBox *row;

	(void)p;
	wfree(sub);
	panel_field(s->panel, _("Asked by"), attr(g, REQUESTER_ATTRIBUTE));
	panel_field(s->panel, _("Allowed"), gui_date(atol(attrOr(g, CREATED_ATTRIBUTE, "0"))));
	panel_field(s->panel, _("Until"), exp == NULL || strcmp(exp, "never") == 0 ? _("revoked") : gui_date(atol(exp)));
	panel_field(s->panel, _("Grant"), attr(g, GRANT_ATTRIBUTE));
	row = panel_row(s->panel);
	panel_button(row, _("Revoke"), revokeGrantClicked, s);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("What the Agents Took"), logClicked, s);
	WMMapSubwidgets(row);
	panel_show(s->panel);
}

enum { AG_NEW, AG_LOG, AC_IMPORT };

static void sealedChosen(WMWidget *w, void *data)
{
	(void)w;
	switch ((int)(intptr_t)data) {
	case AG_NEW:
		grant_new();
		break;
	case AG_LOG:
		showLog();
		break;
	case AC_IMPORT:
		account_import(NULL);
		break;
	}
}

typedef struct SecretPanel SecretPanel;

/* a question to the broker for the value: its panel, NULL once the panel is closed */
typedef struct {
	SecretPanel *sp;
	Bool copy;	/* the value then copied, not shown */
} Revealing;

struct SecretPanel {
	Panel *panel;
	WMSecretItem *it;
	WMTextField *value;
	WMButton *show;
	Bool loaded;	/* the value is in the field */
	Revealing *asking;
};

static void secretPanelClosed(void *data)
{
	SecretPanel *sp = data;

	if (sp->asking)
		sp->asking->sp = NULL;
	if (sp->loaded)
		WMSetTextFieldText(sp->value, "");
	WMFreeSecretItem(sp->it);
	wfree(sp);
}

static void valueCame(WMPropList *answer, const char *why, void *data)
{
	Revealing *r = data;
	SecretPanel *sp = r->sp;
	const char *value;

	if (sp == NULL) {
		wfree(r);
		return;
	}
	sp->asking = NULL;
	value = answer ? pl_get_str(pl_get(answer, "Secrets"), attrOr(sp->it, NAME_ATTRIBUTE, "")) : NULL;
	if (value == NULL) {
		WMSetButtonSelected(sp->show, False);
		if (why)
			gui_error(_("Project Secret"), why);
		wfree(r);
		return;
	}
	WMSetTextFieldText(sp->value, value);
	sp->loaded = True;
	if (r->copy) {
		gui_copy(value);
	} else {
		WMSetTextFieldSecure(sp->value, False);
		WMSetButtonSelected(sp->show, True);
	}
	wfree(r);
}

/* the value asked of the broker: the person allows it on the screen */
static void askValue(SecretPanel *sp, Bool copy)
{
	Revealing *r;
	char *project;
	const char *env;
	WMPropList *request;

	if (sp->asking)
		return;
	r = wmalloc(sizeof(Revealing));
	r->sp = sp;
	r->copy = copy;
	sp->asking = r;
	project = projectOf(sp->it, &env);
	request = pl_dict("Op", "ShowSecret", "Project", attrOr(sp->it, PROJECT_ATTRIBUTE, project), "Name",
			  attrOr(sp->it, NAME_ATTRIBUTE, ""), NULL);
	wfree(project);
	broker_call(request, valueCame, r);
	WMReleasePropList(request);
}

static void showValueClicked(WMWidget *w, void *data)
{
	SecretPanel *sp = data;

	(void)w;
	if (!WMGetButtonSelected(sp->show)) {
		WMSetTextFieldSecure(sp->value, True);
		return;
	}
	if (sp->loaded) {
		WMSetTextFieldSecure(sp->value, False);
		return;
	}
	WMSetButtonSelected(sp->show, False);	/* pressed once it came */
	askValue(sp, False);
}

static void copyValueClicked(WMWidget *w, void *data)
{
	SecretPanel *sp = data;
	char *text;

	(void)w;
	if (!sp->loaded) {
		askValue(sp, True);
		return;
	}
	text = WMGetTextFieldText(sp->value);
	gui_copy(text);
	memset(text, 0, strlen(text));
	wfree(text);
}

static void deleteSecretClicked(WMWidget *w, void *data)
{
	SecretPanel *sp = data;
	char *text = wstrprintf(_("The commands of the project \"%s\" will no longer get %s."),
				attrOr(sp->it, PROJECT_ATTRIBUTE, "?"), attrOr(sp->it, NAME_ATTRIBUTE, "?"));

	(void)w;
	askDelete(_("Delete Secret"), text, sp->it->path);
	wfree(text);
	panel_close(sp->panel);
}

static void secretsOpen(Place *p, int i)
{
	WMSecretItem *it = secretAt(p, i);
	SecretPanel *sp;
	const char *env;
	char *project, *folder;
	WMBox *row;

	if (it == NULL)
		return;
	project = projectOf(it, &env);
	folder = foldersOf(project);
	sp = wmalloc(sizeof(SecretPanel));
	sp->it = copyItem(it);
	sp->panel = panel_new(_("Project Secret"), "dialog-password", attrOr(it, NAME_ATTRIBUTE, "?"), project);
	panel_on_close(sp->panel, secretPanelClosed, sp);
	sp->value = panel_entry(sp->panel, _("Value"), "", True);
	WMSetTextFieldEditable(sp->value, False);
	/* bullets while it is sealed: something is there, not yet shown */
	WMSetTextFieldPlaceholder(sp->value, "\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f\xe2\x97\x8f");
	/* against the field: its key shows it (asked of the broker, allowed on the screen), then Copy */
	row = panel_joined(sp->value);
	sp->show = WMCreateButton(row, WBTToggle);
	{
		WMPixmap *pix = WMCreatePixmapFromIconName(app.scr, "view-reveal-symbolic", 16);

		if (pix) {
			WMSetButtonImage(sp->show, pix);
			WMSetButtonImagePosition(sp->show, WIPImageOnly);
			WMReleasePixmap(pix);
		} else {
			WMSetButtonText(sp->show, _("Show"));
		}
	}
	WMSetBalloonTextForView(_("Show the value (you allow it on the screen)"), WMWidgetView(sp->show));
	WMSetButtonAction(sp->show, showValueClicked, sp);
	WMAddBoxWidget(row, sp->show, False, False);
	panel_button(row, _("Copy"), copyValueClicked, sp);
	WMMapSubwidgets(row);
	panel_field(sp->panel, _("Project"), project);
	panel_field(sp->panel, _("Folder"), *folder ? folder : _("not known (kept with wmkeys set-secret)"));
	panel_field(sp->panel, _("Environment"), env ? env : _("every environment"));
	panel_field(sp->panel, _("Kept"), it->created ? gui_date(it->created) : NULL);
	panel_field(sp->panel, _("Changed"), it->modified ? gui_date(it->modified) : NULL);
	panel_note(sp->panel, _("Its value is sealed: it is shown, or given to a command (wmkeys run -- COMMAND), "
				   "only when you allow it on the screen."));
	row = panel_row(sp->panel);
	panel_button(row, _("Delete"), deleteSecretClicked, sp);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	panel_show(sp->panel);
	wfree(folder);
	wfree(project);
}

static void agentsMenu(Place *p, WMMenu *m)
{
	(void)p;
	WMAddMenuItem(m, _("New Agent Access\xe2\x80\xa6"), sealedChosen, (void *)(intptr_t)AG_NEW);
	WMAddMenuItem(m, _("What the Agents Took"), sealedChosen, (void *)(intptr_t)AG_LOG);
}

static void accountsMenu(Place *p, WMMenu *m)
{
	(void)p;
	WMAddMenuItem(m, _("Import an OAuth Client\xe2\x80\xa6"), sealedChosen, (void *)(intptr_t)AC_IMPORT);
}

/* --- a grant for an agent ---------------------------------------------------------------------- */

typedef struct {
	WMTextField *agent;
	WMPopUpButton *profile, *days;
	WMArray *tokens;	/* the token items offered, not owned */
} Granting;

static const int grantDays[] = { 1, 7, 30, 90, 365, 0 };

static void givenAnswered(WMAlertPanel *alert, int result, void *data)
{
	char *grant = data;

	(void)alert;
	if (result == WAPRDefault) {
		gui_copy(grant);
	} else if (result == WAPRAlternate) {
		char *path = gui_save_file(_("Save the Grant"), NULL, "wmkeys-grant");

		if (path && !gui_write_private(path, grant))
			gui_error(_("Save the Grant"), _("The file could not be written"));
		wfree(path);
	}
	memset(grant, 0, strlen(grant));
	wfree(grant);
}

static void grantSaved(WMPropList *answer, const char *why, void *data)
{
	(void)data;
	sealedRefresh();
	if (why) {
		gui_error(_("Agent Access"), why);
		return;
	}
	WMShowAlertPanel(app.scr, app.win, _("Access Allowed"),
			 _("Give the agent this grant (it is shown once). With it the agent asks for an access token:\n\n"
			   "    WMKEYS_GRANT=<grant> wmkeys token\n    wmkeys token --grant-file FILE\n\n"
			   "then calls the provider's API with \"Authorization: Bearer <token>\". The grant is worth nothing "
			   "outside this computer; revoke it here at any time."),
			 _("Copy"), _("Save to a File\xe2\x80\xa6"), _("Close"), givenAnswered, wstrdup(pl_get_str(answer, "Grant")));
}

static void grantAnswered(Form *f, Bool ok, void *data)
{
	Granting *g = data;
	int i = WMGetPopUpButtonSelectedItem(g->profile), d = WMGetPopUpButtonSelectedItem(g->days);

	(void)f;
	if (ok && i >= 0 && i < (int)WMGetArrayItemCount(g->tokens)) {
		WMSecretItem *k = WMGetFromArray(g->tokens, i);
		char *agent = form_value(g->agent), days[16];
		WMPropList *r;

		snprintf(days, sizeof(days), "%d", d >= 0 && d < 6 ? grantDays[d] : 30);
		r = pl_dict("Op", "RequestGrant", "Agent", *agent ? agent : _("agent"), "Account", attrOr(k, ACCOUNT_ATTRIBUTE, ""),
			    "Profile", attrOr(k, PROFILE_ATTRIBUTE, ""), "Days", days, NULL);
		broker_call(r, grantSaved, NULL);
		WMReleasePropList(r);
		wfree(agent);
	}
	WMFreeArray(g->tokens);
	wfree(g);
}

void grant_new(void)
{
	int i, n = ac.tokens ? (int)WMGetArrayItemCount(ac.tokens) : 0;
	const char **names, *dn[7];
	Granting *g;
	Form *f;

	if (n == 0) {
		gui_error(_("Agent Access"), _("Authorize a profile of an account first (+, OAuth Account)."));
		return;
	}
	g = wmalloc(sizeof(Granting));
	g->tokens = WMCreateArray(n);
	names = wmalloc(sizeof(char *) * ((size_t)n + 1));
	for (i = 0; i < n; i++) {
		WMSecretItem *k = WMGetFromArray(ac.tokens, i);

		WMAddToArray(g->tokens, k);
		names[i] = keep(wstrprintf("%s \xe2\x80\x94 %s", attrOr(k, ACCOUNT_ATTRIBUTE, "?"), attrOr(k, PROFILE_ATTRIBUTE, "?")));
	}
	names[n] = NULL;
	dn[0] = _("1 day");
	dn[1] = _("7 days");
	dn[2] = _("30 days");
	dn[3] = _("90 days");
	dn[4] = _("365 days");
	dn[5] = _("until revoked");
	dn[6] = NULL;
	f = form_new(_("New Agent Access"), _("The agent gets short-lived access tokens of this account and profile, "
					      "never its keys. Give it the least profile that does the task."));
	g->agent = form_text(f, _("Agent:"), "", False);
	WMSetTextFieldPlaceholder(g->agent, _("a name: triage, report..."));
	g->profile = form_choice(f, _("Account:"), names, 0);
	g->days = form_choice(f, _("For:"), dn, 2);
	wfree(names);
	form_show(f, _("Ask"), grantAnswered, g);
}

/* --- the providers: the person's own, described here --------------------------------------------- */

static WMPropList *providerKeys;	/* the ids of ac.providers, as the rows */

static int providersCount(Place *p)
{
	(void)p;
	if (providerKeys)
		WMReleasePropList(providerKeys);
	providerKeys = ac.providers ? WMGetPLDictionaryKeys(ac.providers) : NULL;
	return providerKeys ? WMGetPropListItemCount(providerKeys) : 0;
}

static void providersRow(Place *p, int i, Row *out)
{
	const char *id = providerKeys && i < WMGetPropListItemCount(providerKeys) ?
			 WMGetFromPLString(WMGetFromPLArray(providerKeys, i)) : "";
	WMPropList *d = pl_get(ac.providers, id), *profiles = pl_get(d, "Profiles");
	int n = profiles && WMIsPLDictionary(profiles) ? WMGetPropListItemCount(profiles) : 0;

	(void)p;
	out->icon = "network-workgroup";
	out->title = providerName(id);
	out->subtitle = pl_get_str(d, "TokenURL");
	out->description = keep(n == 1 ? wstrdup(_("1 profile")) : wstrprintf(_("%d profiles"), n));
}

typedef struct {
	Panel *panel;
	char *id;	/* NULL: a new one */
	Bool own;
	WMTextField *name, *issuer, *auth, *token, *revoke, *test, *console, *clientKey, *identity, *params, *days;
	WMList *profiles;
	WMPropList *profileDict;	/* name -> {Scopes; Description} */
} Editing;

static void editingClosed(void *data)
{
	Editing *e = data;

	wfree(e->id);
	WMReleasePropList(e->profileDict);
	wfree(e);
}

static void fillProfiles(Editing *e)
{
	WMPropList *keys = WMGetPLDictionaryKeys(e->profileDict);
	int i;

	WMClearList(e->profiles);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		const char *name = WMGetFromPLString(WMGetFromPLArray(keys, i));
		WMPropList *scopes = pl_get(pl_get(e->profileDict, name), "Scopes");
		char *row = wstrprintf("%s  \xe2\x80\x94  %d %s", name, scopes ? WMGetPropListItemCount(scopes) : 0, _("scopes"));

		WMAddListItem(e->profiles, row);
		wfree(row);
	}
	WMReleasePropList(keys);
}

/* words split at spaces and commas: a new array of strings */
static WMPropList *wordsOf(const char *text)
{
	WMPropList *a = WMCreatePLArray(NULL);
	char *copy = wstrdup(text ? text : ""), *save = NULL, *w;

	for (w = strtok_r(copy, " ,\t\n", &save); w; w = strtok_r(NULL, " ,\t\n", &save)) {
		WMPropList *s = WMCreatePLString(w);

		WMAddToPLArray(a, s);
		WMReleasePropList(s);
	}
	wfree(copy);
	return a;
}

static char *wordsText(WMPropList *a)
{
	WMData *out = WMCreateDataWithCapacity(64);
	char zero = 0, *s;
	int i;

	for (i = 0; a && WMIsPLArray(a) && i < WMGetPropListItemCount(a); i++) {
		const char *w = WMGetFromPLString(WMGetFromPLArray(a, i));

		if (i)
			WMAppendDataBytes(out, " ", 1);
		WMAppendDataBytes(out, w, (unsigned)strlen(w));
	}
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

/* name=value; name=value: a new dictionary */
static WMPropList *pairsOf(const char *text)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);
	char *copy = wstrdup(text ? text : ""), *save = NULL, *one;

	for (one = strtok_r(copy, ";&\n", &save); one; one = strtok_r(NULL, ";&\n", &save)) {
		char *eq = strchr(one, '='), *k, *v;

		if (eq == NULL)
			continue;
		*eq = 0;
		k = wtrimspace(one);
		v = wtrimspace(eq + 1);
		if (*k)
			pl_put_str(d, k, v);
		wfree(k);
		wfree(v);
	}
	wfree(copy);
	return d;
}

static char *pairsText(WMPropList *d)
{
	WMPropList *keys = d && WMIsPLDictionary(d) ? WMGetPLDictionaryKeys(d) : NULL;
	WMData *out = WMCreateDataWithCapacity(64);
	char zero = 0, *s;
	int i;

	for (i = 0; keys && i < WMGetPropListItemCount(keys); i++) {
		const char *k = WMGetFromPLString(WMGetFromPLArray(keys, i)), *v = pl_get_str(d, k);
		char *one = wstrprintf("%s%s=%s", i ? "; " : "", k, v ? v : "");

		WMAppendDataBytes(out, one, (unsigned)strlen(one));
		wfree(one);
	}
	if (keys)
		WMReleasePropList(keys);
	WMAppendDataBytes(out, &zero, 1);
	s = wstrdup(WMDataBytes(out));
	WMReleaseData(out);
	return s;
}

static void discoveredAnswer(WMPropList *answer, const char *why, void *data)
{
	Editing *e = data;

	if (why) {
		gui_error(_("Discover"), why);
		return;
	}
	WMSetTextFieldText(e->auth, pl_get_str(answer, "AuthorizationURL"));
	WMSetTextFieldText(e->token, pl_get_str(answer, "TokenURL"));
	if (pl_get_str(answer, "RevocationURL"))
		WMSetTextFieldText(e->revoke, pl_get_str(answer, "RevocationURL"));
	if (pl_get_str(answer, "UserInfoURL") && *WMGetTextFieldText(e->test) == 0)
		WMSetTextFieldText(e->test, pl_get_str(answer, "UserInfoURL"));
}

static void discoverClicked(WMWidget *w, void *data)
{
	Editing *e = data;
	char *issuer = WMGetTextFieldText(e->issuer);
	WMPropList *r = pl_dict("Op", "Discover", "Issuer", issuer, NULL);

	(void)w;
	broker_call(r, discoveredAnswer, e);
	WMReleasePropList(r);
	wfree(issuer);
}

typedef struct {
	Editing *e;
	char *old;	/* the profile changed, NULL: a new one */
	WMTextField *name, *scopes, *description;
} ProfileEditing;

static void profileAnswered(Form *f, Bool ok, void *data)
{
	ProfileEditing *pe = data;
	char *name = form_value(pe->name), *scopes = form_value(pe->scopes), *description = form_value(pe->description);

	(void)f;
	if (ok && *name) {
		WMPropList *d = WMCreatePLDictionary(NULL, NULL), *k;

		if (pe->old) {
			k = pl_str(pe->old);
			WMRemoveFromPLDictionary(pe->e->profileDict, k);
			WMReleasePropList(k);
		}
		pl_put(d, "Scopes", wordsOf(scopes));
		if (*description)
			pl_put_str(d, "Description", description);
		pl_put(pe->e->profileDict, name, d);
		fillProfiles(pe->e);
	}
	wfree(name);
	wfree(scopes);
	wfree(description);
	wfree(pe->old);
	wfree(pe);
}

static void editProfile(Editing *e, const char *old)
{
	ProfileEditing *pe = wmalloc(sizeof(ProfileEditing));
	WMPropList *d = old ? pl_get(e->profileDict, old) : NULL;
	char *scopes = wordsText(pl_get(d, "Scopes"));
	Form *f = form_new(old ? _("Edit Profile") : _("New Profile"),
			   _("A profile is what an agent may be allowed: the scopes asked of the provider (the least that "
			     "does the task)."));

	pe->e = e;
	pe->old = old ? wstrdup(old) : NULL;
	pe->name = form_text(f, _("Name:"), old ? old : "", False);
	WMSetTextFieldPlaceholder(pe->name, _("mail-read"));
	pe->scopes = form_text(f, _("Scopes:"), scopes, False);
	WMSetTextFieldPlaceholder(pe->scopes, _("the scopes, separated by spaces"));
	pe->description = form_text(f, _("Description:"), pl_get_str(d, "Description"), False);
	wfree(scopes);
	form_show(f, old ? _("Save") : _("Add"), profileAnswered, pe);
}

static const char *selectedProfile(Editing *e)
{
	WMListItem *item = WMGetListSelectedItem(e->profiles);
	static char name[256];

	if (item == NULL)
		return NULL;
	snprintf(name, sizeof(name), "%.*s", (int)strcspn(item->text, " "), item->text);
	return name;
}

static void addProfileClicked(WMWidget *w, void *data)
{
	(void)w;
	editProfile(data, NULL);
}

static void editProfileClicked(WMWidget *w, void *data)
{
	Editing *e = data;
	const char *name = selectedProfile(e);

	(void)w;
	if (name)
		editProfile(e, name);
}

static void removeProfileClicked(WMWidget *w, void *data)
{
	Editing *e = data;
	const char *name = selectedProfile(e);

	(void)w;
	if (name) {
		WMPropList *k = pl_str(name);

		WMRemoveFromPLDictionary(e->profileDict, k);
		WMReleasePropList(k);
		fillProfiles(e);
	}
}

static void providerSaved(WMPropList *answer, const char *why, void *data)
{
	(void)answer;
	if (why)
		gui_error(data ? _("Remove Provider") : _("Provider"), why);
	askProviders();
}

/* the id a provider's file is named by: its name, in letters, digits and - (new) */
static char *idOf(const char *name)
{
	char *id = wmalloc(strlen(name) + 1), *o = id;

	for (; *name; name++) {
		char c = *name;

		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
			*o++ = c;
		else if (c >= 'A' && c <= 'Z')
			*o++ = (char)(c - 'A' + 'a');
		else if (o > id && o[-1] != '-')
			*o++ = '-';
	}
	while (o > id && o[-1] == '-')
		o--;
	*o = 0;
	return id;
}

static void saveProviderClicked(WMWidget *w, void *data)
{
	Editing *e = data;
	char *name = WMGetTextFieldText(e->name), *id = e->id ? wstrdup(e->id) : idOf(name), *t;
	WMPropList *d = pl_dict("Name", name, NULL), *r;
	struct {
		WMTextField *field;
		const char *key;
	} fields[] = { { e->issuer, "Issuer" }, { e->auth, "AuthorizationURL" }, { e->token, "TokenURL" },
		       { e->revoke, "RevocationURL" }, { e->test, "TestURL" }, { e->console, "ConsoleURL" },
		       { e->clientKey, "ClientKey" }, { e->days, "TestingDays" } };
	int i;

	(void)w;
	for (i = 0; i < (int)(sizeof(fields) / sizeof(fields[0])); i++) {
		t = WMGetTextFieldText(fields[i].field);
		if (*t)
			pl_put_str(d, fields[i].key, t);
		wfree(t);
	}
	t = WMGetTextFieldText(e->identity);
	pl_put(d, "IdentityScopes", wordsOf(t));
	wfree(t);
	t = WMGetTextFieldText(e->params);
	pl_put(d, "AuthorizationParameters", pairsOf(t));
	wfree(t);
	pl_put(d, "Profiles", WMRetainPropList(e->profileDict));
	r = pl_dict("Op", "SaveProvider", "Id", id, NULL);
	pl_put(r, "Provider", d);
	broker_call(r, providerSaved, NULL);
	WMReleasePropList(r);
	wfree(id);
	wfree(name);
	panel_close(e->panel);
}

static void removeProviderAnswered(WMAlertPanel *alert, int result, void *data)
{
	char *id = data;

	(void)alert;
	if (result == WAPRDefault) {
		WMPropList *r = pl_dict("Op", "SaveProvider", "Id", id, "Remove", "YES", NULL);

		broker_call(r, providerSaved, (void *)1);
		WMReleasePropList(r);
	}
	wfree(id);
}

static void removeProviderClicked(WMWidget *w, void *data)
{
	Editing *e = data;

	(void)w;
	WMShowAlertPanel(app.scr, app.win, _("Remove Provider"),
			 _("The provider is removed; the accounts kept with it can not be authorized again until it is "
			   "described anew."), _("Remove"), _("Cancel"), NULL, removeProviderAnswered, wstrdup(e->id));
	panel_close(e->panel);
}

static void editProvider(const char *id)
{
	Editing *e = wmalloc(sizeof(Editing));
	WMPropList *d = id ? pl_get(ac.providers, id) : NULL, *profiles = pl_get(d, "Profiles");
	WMBox *row;
	char *t;

	e->id = id ? wstrdup(id) : NULL;
	e->own = id == NULL || (pl_get_str(d, "Own") && strcmp(pl_get_str(d, "Own"), "YES") == 0);
	e->profileDict = profiles && WMIsPLDictionary(profiles) ? WMDeepCopyPropList(profiles) : WMCreatePLDictionary(NULL, NULL);
	e->panel = panel_new(_("OAuth Provider"), "network-workgroup", id ? providerName(id) : _("New OAuth Provider"),
			     _("Any provider of OAuth 2.0: give its issuer and Discover fills its addresses (OpenID "
			       "Connect), or write them as its documentation gives them."));
	panel_tab(e->panel, _("Addresses"));
	e->name = panel_entry(e->panel, _("Name"), pl_get_str(d, "Name"), False);
	e->issuer = panel_entry(e->panel, _("Issuer"), pl_get_str(d, "Issuer"), False);
	WMSetTextFieldPlaceholder(e->issuer, "https://accounts.example.com");
	row = panel_row(e->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Discover"), discoverClicked, e);
	WMMapSubwidgets(row);
	e->auth = panel_entry(e->panel, _("Authorization"), pl_get_str(d, "AuthorizationURL"), False);
	e->token = panel_entry(e->panel, _("Token"), pl_get_str(d, "TokenURL"), False);
	e->revoke = panel_entry(e->panel, _("Revocation"), pl_get_str(d, "RevocationURL"), False);
	e->test = panel_entry(e->panel, _("Test address"), pl_get_str(d, "TestURL"), False);
	WMSetTextFieldPlaceholder(e->test, _("an address of its API a token is tried on"));
	e->console = panel_entry(e->panel, _("Console"), pl_get_str(d, "ConsoleURL"), False);
	WMSetTextFieldPlaceholder(e->console, _("where its clients are made"));
	panel_tab(e->panel, _("Clients and sign in"));
	e->clientKey = panel_entry(e->panel, _("Client's key"), pl_get_str(d, "ClientKey"), False);
	WMSetTextFieldPlaceholder(e->clientKey, _("the key of its JSON the client is under, if any"));
	t = wordsText(pl_get(d, "IdentityScopes"));
	e->identity = panel_entry(e->panel, _("Who signed in"), id ? t : "openid email", False);
	wfree(t);
	t = pairsText(pl_get(d, "AuthorizationParameters"));
	e->params = panel_entry(e->panel, _("Parameters"), t, False);
	WMSetTextFieldPlaceholder(e->params, _("name=value; name=value"));
	wfree(t);
	e->days = panel_entry(e->panel, _("Test mode days"), pl_get_str(d, "TestingDays"), False);
	WMSetTextFieldPlaceholder(e->days, _("how long its tokens last in test mode, if they expire"));
	panel_tab(e->panel, _("Profiles"));
	e->profiles = WMCreateList(panel_box(e->panel));
	WMSetWidgetPreferredSize(e->profiles, 1, (unsigned)(WMGetListItemHeight(e->profiles) * 6));
	WMSetListDoubleAction(e->profiles, editProfileClicked, e);
	WMAddBoxWidget(panel_box(e->panel), e->profiles, True, True);
	fillProfiles(e);
	row = panel_row(e->panel);
	panel_button(row, _("Add\xe2\x80\xa6"), addProfileClicked, e);
	panel_button(row, _("Edit\xe2\x80\xa6"), editProfileClicked, e);
	panel_button(row, _("Remove"), removeProfileClicked, e);
	WMMapSubwidgets(row);
	panel_tabs_end(e->panel);
	row = panel_row(e->panel);
	if (id && e->own)
		panel_button(row, _("Remove Provider"), removeProviderClicked, e);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, id ? _("Save") : _("Add"), saveProviderClicked, e);
	WMMapSubwidgets(row);
	panel_on_close(e->panel, editingClosed, e);
	panel_show(e->panel);
}

static void providersOpen(Place *p, int i)
{
	(void)p;
	if (providerKeys && i < WMGetPropListItemCount(providerKeys))
		editProvider(WMGetFromPLString(WMGetFromPLArray(providerKeys, i)));
}

void provider_new(void)
{
	editProvider(NULL);
}

static void providersChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	provider_new();
}

static void providersMenu(Place *p, WMMenu *m)
{
	(void)p;
	WMAddMenuItem(m, _("New OAuth Provider\xe2\x80\xa6"), providersChosen, NULL);
}

/* --- the start ----------------------------------------------------------------------------------- */

void passwords_start(void)
{
	kr.keyrings = WMCreateArray(4);
	ac.accountRows = WMCreateArray(8);
	ac.texts = WMCreateArrayWithDestructor(16, wfree);
	ac.accounts.section = SECTION_ACCOUNTS;
	ac.accounts.name = wstrdup(_("Accounts"));
	ac.accounts.icon = "avatar-default";
	ac.accounts.empty = _("No account yet: + then OAuth Account");
	ac.accounts.count = accountsCount;
	ac.accounts.row = accountsRow;
	ac.accounts.open = accountsOpen;
	ac.accounts.menu = accountsMenu;
	ac.accounts.delete_item = accountsDelete;
	ac.accounts.make = accountNew;
	ac.agents.section = SECTION_ACCOUNTS;
	ac.agents.name = wstrdup(_("Agents"));
	ac.agents.icon = "system-users";
	ac.agents.empty = _("No agent may ask for anything");
	ac.agents.count = agentsCount;
	ac.agents.row = agentsRow;
	ac.agents.open = agentsOpen;
	ac.agents.menu = agentsMenu;
	ac.agents.delete_item = agentsDelete;
	ac.agents.make = grant_new;
	ac.projects.section = SECTION_PROJECTS;
	ac.projects.name = wstrdup(_("Projects"));
	ac.projects.icon = "folder";
	ac.projects.empty = _("No project secret yet: in a project's folder, wmkeys import-env");
	ac.projects.count = secretsCount;
	ac.projects.make = project_import;
	ac.projects.menu = placeholderMenu;
	view_add_place(&ac.accounts);
	view_add_place(&ac.agents);
	view_add_place(&ac.projects);
	ac.projectsShown = True;
	ac.projectPlaces = WMCreateArray(8);
	providersPlace.section = SECTION_ACCOUNTS;
	providersPlace.name = wstrdup(_("Providers"));
	providersPlace.icon = "network-workgroup";
	providersPlace.empty = _("No provider yet: + then OAuth Provider");
	providersPlace.count = providersCount;
	providersPlace.row = providersRow;
	providersPlace.open = providersOpen;
	providersPlace.menu = providersMenu;
	providersPlace.make = provider_new;
	view_add_place(&providersPlace);
	WMSecretsWatch(keyringChanged, &kr);
	keyringsRefresh();
	sealedRefresh();
	askProviders();
}

/* --- backups: the keyring and the files of the keys, sealed in a file by a passphrase the person types
 * on the broker's window (never here, never by a program); restored the same way -------------------- */

#define MAX_BACKUP ((size_t)64 << 20)	/* the broker's longest line */

static void backupCame(WMPropList *answer, const char *why, void *data)
{
	char *path = data, *text, *tmp;
	WMPropList *sealed = answer ? pl_get(answer, "Backup") : NULL;
	int fd = -1;
	Bool ok = False;

	if (sealed && WMIsPLData(sealed)) {
		/* beside it first, then in its place: a backup there already is never half replaced */
		tmp = wstrprintf("%s.part", path);
		fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		ok = fd >= 0 && write(fd, WMGetPLDataBytes(sealed), (size_t)WMGetPLDataLength(sealed)) ==
					(ssize_t)WMGetPLDataLength(sealed) && fsync(fd) == 0;
		if (fd >= 0)
			close(fd);
		ok = ok && rename(tmp, path) == 0;
		if (!ok)
			unlink(tmp);
		wfree(tmp);
	}
	if (ok) {
		text = wstrprintf(_("The backup was written to %s.\n\nKeep its passphrase apart from it: without the passphrase "
				    "nothing can be restored."), path);
		WMShowAlertPanel(app.scr, app.win, _("Back Up"), text, _("OK"), NULL, NULL, NULL, NULL);
		wfree(text);
	} else if (why || sealed) {
		gui_error(_("Back Up"), why ? why : _("The backup could not be written there."));
	}
	wfree(path);
}

/* the parts of a backup chosen in a panel: the keyring's (passwords, accounts and agents, projects, each
 * project apart), the files' (SSH, OpenPGP and certificates, wmkeys' own); then the file, then the
 * passphrase on the broker's window */
typedef struct {
	Panel *panel;
	WMButton *passwords, *accounts, *projects, *ssh, *gnupg, *wmkeys;
	WMArray *projectChecks;	/* WMButton*: each project's */
	WMArray *projectNames;	/* char*: their names */
	PanelBranch *branch;	/* Projects: the projects under it */
} BackupChoice;

static void backupChoiceClosed(void *data)
{
	BackupChoice *bc = data;

	WMFreeArray(bc->projectChecks);
	WMFreeArray(bc->projectNames);
	wfree(bc);
}

/* a project's box follows Projects: all of them on or off */
static void backupProjectsToggled(WMWidget *w, void *data)
{
	BackupChoice *bc = data;
	int i;

	(void)w;
	for (i = 0; i < (int)WMGetArrayItemCount(bc->projectChecks); i++)
		WMSetButtonSelected(WMGetFromArray(bc->projectChecks, i), WMGetButtonSelected(bc->projects));
}

/* a project's box: Projects on while any project is */
static void backupProjectToggled(WMWidget *w, void *data)
{
	BackupChoice *bc = data;
	Bool any = False;
	int i;

	(void)w;
	for (i = 0; i < (int)WMGetArrayItemCount(bc->projectChecks); i++)
		any |= WMGetButtonSelected(WMGetFromArray(bc->projectChecks, i));
	WMSetButtonSelected(bc->projects, any);
}

/* a project listed in the panel, once */
static void addProjectChoice(BackupChoice *bc, const char *name, const char *folder)
{
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(bc->projectNames); i++)
		if (strcmp(WMGetFromArray(bc->projectNames, i), name) == 0)
			return;
	WMAddToArray(bc->projectChecks, panel_leaf(bc->branch, name, folder, True, backupProjectToggled, bc));
	WMAddToArray(bc->projectNames, wstrdup(name));
}

static void addPart(WMPropList *parts, const char *name)
{
	WMPropList *n = pl_str(name);

	WMAddToPLArray(parts, n);
	WMReleasePropList(n);
}

static void backupChosen(WMWidget *w, void *data)
{
	BackupChoice *bc = data;
	WMPropList *request, *parts = WMCreatePLArray(NULL), *projects = WMCreatePLArray(NULL), *files;
	unsigned which = 0;
	int i, skipped = 0, someProjects = 0;
	char *name, *path;

	(void)w;
	if (WMGetButtonSelected(bc->passwords))
		addPart(parts, "passwords");
	if (WMGetButtonSelected(bc->accounts))
		addPart(parts, "accounts");
	for (i = 0; i < (int)WMGetArrayItemCount(bc->projectChecks); i++) {
		if (WMGetButtonSelected(WMGetFromArray(bc->projectChecks, i))) {
			addPart(projects, WMGetFromArray(bc->projectNames, i));
			someProjects++;
		}
	}
	if (someProjects || (WMGetButtonSelected(bc->projects) && WMGetArrayItemCount(bc->projectChecks) == 0))
		addPart(parts, "projects");
	which |= WMGetButtonSelected(bc->ssh) ? KEYS_SSH : 0;
	which |= WMGetButtonSelected(bc->gnupg) ? KEYS_GNUPG : 0;
	which |= WMGetButtonSelected(bc->wmkeys) ? KEYS_WMKEYS : 0;
	if (WMGetPropListItemCount(parts) == 0 && which == 0) {
		gui_error(_("Back Up"), _("Choose at least one part to back up."));
		WMReleasePropList(parts);
		WMReleasePropList(projects);
		return;
	}
	name = backup_file_name();
	path = gui_save_file(_("Back Up Passwords and Keys"), NULL, name);
	wfree(name);
	if (path == NULL) {
		WMReleasePropList(parts);
		WMReleasePropList(projects);
		return;
	}
	files = which ? keys_files(which, &skipped) : WMCreatePLArray(NULL);
	request = pl_dict("Op", "Backup", NULL);
	pl_put(request, "Files", files);
	pl_put(request, "Parts", parts);
	/* all the projects: none named (those made later taken too) */
	if (someProjects && someProjects < (int)WMGetArrayItemCount(bc->projectChecks))
		pl_put(request, "Projects", projects);
	else
		WMReleasePropList(projects);
	broker_call(request, backupCame, path);
	for (i = 0; i < WMGetPropListItemCount(files); i++) {
		WMPropList *d = pl_get(WMGetFromPLArray(files, i), "Data");

		if (d && WMIsPLData(d))
			memset((void *)WMGetPLDataBytes(d), 0, (size_t)WMGetPLDataLength(d));
	}
	WMReleasePropList(request);
	panel_close(bc->panel);
}

void gui_backup(void)
{
	BackupChoice *bc = wmalloc(sizeof(BackupChoice));
	WMBox *row;
	int i;

	bc->projectChecks = WMCreateArray(8);
	bc->projectNames = WMCreateArrayWithDestructor(8, wfree);
	bc->panel = panel_new(_("Back Up"), "document-save", _("Back Up Passwords and Keys"),
			      _("All of it, or the parts chosen: sealed by a passphrase you type on the broker's window"));
	panel_on_close(bc->panel, backupChoiceClosed, bc);
	panel_section(bc->panel, _("The keyring"));
	bc->passwords = panel_check_beside(bc->panel, _("Passwords"), True, NULL, NULL);
	bc->accounts = panel_check_beside(bc->panel, _("Accounts and agents"), True, NULL, NULL);
	bc->projects = panel_branch(bc->panel, _("Projects"), True, False, backupProjectsToggled, bc, &bc->branch);
	/* the projects wmkeys knows by their folders (the keyring locked or not), then those the keyring shows */
	{
		WMPropList *folders = project_under("/");

		for (i = 0; i < WMGetPropListItemCount(folders); i++) {
			const char *dir = WMGetFromPLString(WMGetFromPLArray(folders, i));
			Project *p = project_find(dir, NULL);
			char *name = project_name(p), *shown = folderShown(dir);

			addProjectChoice(bc, name, shown);
			wfree(shown);
			wfree(name);
			project_free(p);
		}
		WMReleasePropList(folders);
	}
	for (i = 0; ac.projectPlaces && i < (int)WMGetArrayItemCount(ac.projectPlaces); i++) {
		ProjectPlace *pp = WMGetFromArray(ac.projectPlaces, i);

		addProjectChoice(bc, pp->name, pp->folder);
	}
	/* how many under the arrow, said by its name */
	if (WMGetArrayItemCount(bc->projectChecks) > 0) {
		char *label = wstrprintf(_("Projects (%d)"), (int)WMGetArrayItemCount(bc->projectChecks));

		WMSetButtonText(bc->projects, label);
		wfree(label);
	}
	if (WMGetArrayItemCount(bc->projectChecks) == 0)
		panel_note(bc->panel, _("No project in sight (the keyring may be locked): marked, every project the keyring has goes."));
	panel_section(bc->panel, _("Files of your keys"));
	bc->ssh = panel_check(bc->panel, _("SSH keys (~/.ssh)"), True, NULL, NULL);
	bc->gnupg = panel_check(bc->panel, _("OpenPGP keys and certificates (GnuPG)"), True, NULL, NULL);
	bc->wmkeys = panel_check(bc->panel, _("wmkeys' settings (projects, providers)"), True, NULL, NULL);
	row = panel_row(bc->panel);
	WMAddBoxSpace(row, 0, True);
	panel_button(row, _("Back Up\xe2\x80\xa6"), backupChosen, bc);
	WMMapSubwidgets(row);
	panel_show(bc->panel);
}

/* the files of a restored backup written back; those there already only when replace */
static void writeFiles(WMPropList *files, Bool replace, int *written, int *kept, int *failed)
{
	const char *home = getenv("HOME");
	int i;

	*written = *kept = *failed = 0;
	for (i = 0; files && WMIsPLArray(files) && i < WMGetPropListItemCount(files); i++) {
		Bool there;

		if (home && *home == '/' && keys_write_back(home, WMGetFromPLArray(files, i), replace, &there))
			(*written)++;
		else if (home && *home == '/' && there)
			(*kept)++;
		else
			(*failed)++;
	}
}

static void wipeFiles(WMPropList *files)
{
	int i;

	for (i = 0; files && WMIsPLArray(files) && i < WMGetPropListItemCount(files); i++) {
		WMPropList *d = pl_get(WMGetFromPLArray(files, i), "Data");

		if (d && WMIsPLData(d))
			memset((void *)WMGetPLDataBytes(d), 0, (size_t)WMGetPLDataLength(d));
	}
}

static void restoreCame(WMPropList *answer, const char *why, void *data)
{
	WMPropList *files = answer ? pl_get(answer, "Files") : NULL;
	int written, kept, failed, n;
	char *text;

	(void)data;
	if (answer == NULL) {
		if (why)
			gui_error(_("Restore"), why);
		return;
	}
	writeFiles(files, False, &written, &kept, &failed);
	if (kept) {
		/* the person says whether those there give way to the backup's */
		text = wstrprintf(_("%d files of your keys are there already (SSH, GnuPG, wmkeys). Replace them with "
				    "those of the backup?"), kept);
		if (WMRunAlertPanel(app.scr, app.win, _("Restore"), text, _("Keep Mine"), _("Replace"), NULL) == WAPRAlternate) {
			int again, still;

			writeFiles(files, True, &again, &still, &n);
			written += again;
			kept = 0;
			failed = n;
		}
		wfree(text);
	}
	text = wstrprintf(_("Keyring: %s items made, %s replaced.\nFiles of your keys: %d written, %d kept as they were, "
			    "%d failed."),
			  pl_get_str(answer, "Made") ? pl_get_str(answer, "Made") : "0",
			  pl_get_str(answer, "Replaced") ? pl_get_str(answer, "Replaced") : "0", written, kept, failed);
	WMShowAlertPanel(app.scr, app.win, _("Restore"), text, _("OK"), NULL, NULL, NULL, NULL);
	wfree(text);
	wipeFiles(files);
	sealedRefresh();
}

void gui_restore(void)
{
	char *path = gui_open_file(_("Restore a Backup"), NULL), *bytes;
	struct stat st;
	WMPropList *request;

	if (path == NULL)
		return;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || (size_t)st.st_size > MAX_BACKUP ||
	    (bytes = gui_read_file(path, (size_t)st.st_size + 1)) == NULL) {
		gui_error(_("Restore"), _("The backup can not be read."));
		wfree(path);
		return;
	}
	request = pl_dict("Op", "Restore", NULL);
	pl_put(request, "Backup", WMCreatePLDataWithBytes((unsigned char *)bytes, (unsigned)st.st_size));
	wfree(bytes);
	wfree(path);
	broker_call(request, restoreCame, NULL);
	WMReleasePropList(request);
}

char *backup_file_name(void)
{
	char host[256] = "", when[32], *s;
	time_t now = time(NULL);

	if (gethostname(host, sizeof(host) - 1) != 0 || *host == 0)
		snprintf(host, sizeof(host), "%s", "computer");
	host[sizeof(host) - 1] = 0;
	/* a name of the network kept to what a file's name takes everywhere */
	for (s = host; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_'))
			*s = '-';
	strftime(when, sizeof(when), "%Y-%m-%d_%H-%M-%S", localtime(&now));
	return wstrprintf("wmkeys-backup-%s-%s.wmkb", host, when);
}

/* --- another secrets daemon's keyring file brought in: chosen here, its password typed on the broker's
 * window, what changes said and allowed there ------------------------------------------------------ */

static void keyringBrought(WMPropList *answer, const char *why, void *data)
{
	char *made, *changed, *same, *text;

	(void)data;
	if (answer == NULL) {
		if (why)
			gui_error(_("Import a Keyring"), why);
		return;
	}
	made = namesSaid(_("New"), pl_get(answer, "Made"));
	changed = namesSaid(_("Updated"), pl_get(answer, "Changed"));
	same = namesSaid(_("Already the same"), pl_get(answer, "Same"));
	text = wstrprintf(_("%s%s%s\nThe keyring file was not changed."), made, changed, same);
	WMShowAlertPanel(app.scr, app.win, _("Import a Keyring"), text, _("OK"), NULL, NULL, NULL, NULL);
	wfree(text);
	wfree(made);
	wfree(changed);
	wfree(same);
	keyringsRefresh();
}

void gui_import_keyring(void)
{
	char *dir = wxdguserdir(WXDGData, "keyrings"), *path, *bytes;
	struct stat st;
	WMPropList *request;

	path = gui_open_file(_("Another Program's Keyring File"), dir && access(dir, R_OK) == 0 ? dir : NULL);
	wfree(dir);
	if (path == NULL)
		return;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || (size_t)st.st_size > MAX_BACKUP ||
	    (bytes = gui_read_file(path, (size_t)st.st_size + 1)) == NULL) {
		gui_error(_("Import a Keyring"), _("The keyring file can not be read."));
		wfree(path);
		return;
	}
	request = pl_dict("Op", "ImportKeyring", "File", path, NULL);
	pl_put(request, "Data", WMCreatePLDataWithBytes((unsigned char *)bytes, (unsigned)st.st_size));
	memset(bytes, 0, (size_t)st.st_size);
	wfree(bytes);
	wfree(path);
	broker_call(request, keyringBrought, NULL);
	WMReleasePropList(request);
}
