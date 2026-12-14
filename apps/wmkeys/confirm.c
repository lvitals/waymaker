/*
 * confirm.c -- the person asked whether an agent may have access, or a command a project's secrets
 *
 * A grant is made only when the person allows it on the screen: a
 * window of the broker's own (no other program of the session can
 * press its buttons: the compositor gives input to the person alone),
 * saying which program asks, for which agent, account and profile, and
 * for how long (the person may shorten it, or make it last until
 * revoked). A command that asks for the secrets of a project is shown
 * the same way: which program, its command line and its folder (as the
 * system has them, not as it says), the project and the names; allowed
 * this time only, or for some hours for the same command in the same
 * folder. One at a time; the others wait their turn. Without a display,
 * refused.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "broker.h"

#include <sodium.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANEL_LETTERS 46
#define ICON_SIZE 48

typedef struct {
	GrantAsked *asked;	/* a grant, or: */
	RunAsked *run;	/* secrets for a command, or: */
	BackupAsked *backup;	/* a passphrase for a backup */
	ConfirmDone *done;
	PassphraseDone *passDone;
	void *data;
} Question;

static const int choices[] = { 1, 7, 30, 90, 365, 0 };	/* days; 0: until revoked */
#define NCHOICES ((int)(sizeof(choices) / sizeof(choices[0])))
static const int runChoices[] = { 0, 1, 8 };	/* hours the same command is not asked again; 0: this time only */
#define NRUNCHOICES ((int)(sizeof(runChoices) / sizeof(runChoices[0])))

static struct {
	WMWindow *win;
	WMBox *box;
	WMLabel *title, *message;
	WMPopUpButton *days;
	WMButton *allow, *deny;
	WMArray *queue;	/* Question*: the first one shown */
	/* the window of a passphrase */
	WMWindow *pw;
	WMBox *pwBox, *againRow;
	WMLabel *pwTitle, *pwMessage, *pwError;
	WMTextField *pass, *again;
	WMButton *pwAllow, *pwDeny;
} c;

/* what a keep changes, said by kind: the new, the changed (a value changed could send the others elsewhere),
 * the same (not written again), those the files no longer have (left as they are) */
static char *keepText(RunAsked *r)
{
	char *text = r->from ? wstrprintf(_("%s asks to bring into this keyring the items of the keyring \"%s\" (%s).\n"), r->program,
					  r->project, r->from)
			     : wstrprintf(_("%s asks to keep secrets of the project \"%s\".\n"), r->program, r->project), *t;
	const char *kinds[4] = { r->made, r->changed, r->same, r->absent };
	const char *said[4] = { N_("New:"), N_("Changed (the value kept now is replaced):"), N_("The same (not written again):"),
				 N_("In the keyring, not in the files (left as they are):") };
	int i;

	for (i = 0; i < 4; i++) {
		if (kinds[i] == NULL)
			continue;
		t = wstrprintf("%s\n%s\n%s\n", text, _(said[i]), kinds[i]);
		wfree(text);
		text = t;
	}
	if (r->made == NULL && r->changed == NULL && r->same == NULL)
		t = wstrprintf("%s\n%s\n%s\n", text, _("Secrets:"), r->names);
	else
		t = wstrdup(text);
	wfree(text);
	text = wstrprintf(_("%s\nThe command:\n%s\n\nin %s"), t, r->command, r->folder);
	wfree(t);
	return text;
}

static void showFirst(void);
static void showPassphrase(Question *q);
static void passSay(const char *text, Bool error);

static Question *shown(void)
{
	return c.queue && WMGetArrayItemCount(c.queue) ? WMGetFromArray(c.queue, 0) : NULL;
}

static void answer(int days)
{
	Question *q = shown();

	if (q == NULL)
		return;
	WMDeleteFromArray(c.queue, 0);
	WMUnmapWidget(c.win);
	q->done(days, q->data);
	wfree(q);
	showFirst();
}

static void allowed(WMWidget *w, void *data)
{
	int i = WMGetPopUpButtonSelectedItem(c.days);
	Question *q = shown();

	(void)w;
	(void)data;
	if (q && q->run)
		answer(i >= 0 && i < NRUNCHOICES ? runChoices[i] : 0);
	else
		answer(i >= 0 && i < NCHOICES ? choices[i] : 1);
}

static void denied(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	answer(-1);
}

static void make(WMScreen *scr)
{
	WMFont *font = WMDefaultSystemFont(scr);
	WMBox *row, *text;
	WMLabel *icon;
	WMPixmap *pix;

	c.win = WMCreateWindowWithStyle(scr, "wmkeys-broker", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowLevel(c.win, WMModalPanelWindowLevel);
	WMSetWindowCloseAction(c.win, denied, NULL);
	c.box = WMCreateWindowBox(c.win);
	row = WMCreateRowBox(c.box);
	icon = WMCreateLabel(row);
	WMSetLabelImagePosition(icon, WIPImageOnly);
	WMSetWidgetPreferredSize(icon, ICON_SIZE, ICON_SIZE);
	if ((pix = WMCreatePixmapFromIconName(scr, "dialog-password", ICON_SIZE)) != NULL) {
		WMSetLabelImage(icon, pix);
		WMReleasePixmap(pix);
	}
	WMAddBoxWidget(row, icon, False, False);
	text = WMCreateColumnBox(row);
	c.title = WMCreateLabel(text);
	WMSetLabelFont(c.title, WMBoldSystemFontOfSize(scr, WMPanelTitlePixels));
	WMAddBoxWidget(text, c.title, False, True);
	c.message = WMCreateLabel(text);
	WMSetLabelWraps(c.message, True);
	WMSetWidgetPreferredSize(c.message, (unsigned)WMLettersWidth(font, PANEL_LETTERS), 0);
	WMAddBoxWidget(text, c.message, False, True);
	WMAddBoxWidget(row, text, True, True);
	WMMapSubwidgets(text);
	WMAddBoxWidget(c.box, row, False, True);

	row = WMCreateRowBox(c.box);
	{
		WMLabel *l = WMCreateLabel(row);

		WMSetLabelText(l, _("For:"));
		WMAddBoxWidget(row, l, False, False);
	}
	c.days = WMCreatePopUpButton(row);
	WMAddBoxWidget(row, c.days, False, False);
	WMAddBoxSpace(row, 0, True);
	c.deny = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.deny, _("Refuse"));
	WMSetButtonAction(c.deny, denied, NULL);
	WMSetButtonKeyEquivalent(c.deny, WK_Escape, 0);
	WMAddBoxWidget(row, c.deny, False, False);
	c.allow = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.allow, _("Allow"));
	WMSetButtonAction(c.allow, allowed, NULL);
	WMAddBoxWidget(row, c.allow, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(c.box, row, False, True);
	WMSetWindowFixedSize(c.win, True);
	WMSetWindowLayout(c.win, c.box);
	WMRealizeWidget(c.win);
	WMMapSubwidgets(c.box);
	WMMapWidget(c.box);
	WMReleaseFont(font);
}

/* the choices of how long, for the question shown */
static void fillChoices(Bool run, Bool keep)
{
	char label[64];
	int i, n = run ? keep ? 1 : NRUNCHOICES : NCHOICES;

	while (WMGetPopUpButtonNumberOfItems(c.days) > 0)
		WMRemovePopUpButtonItem(c.days, 0);
	for (i = 0; i < n; i++) {
		int v = run ? runChoices[i] : choices[i];

		if (run && v == 0)
			snprintf(label, sizeof(label), "%s", _("this time only"));
		else if (run && v == 1)
			snprintf(label, sizeof(label), "%s", _("1 hour"));
		else if (run)
			snprintf(label, sizeof(label), _("%d hours"), v);
		else if (v == 0)
			snprintf(label, sizeof(label), "%s", _("until revoked"));
		else if (v == 1)
			snprintf(label, sizeof(label), "%s", _("1 day"));
		else
			snprintf(label, sizeof(label), _("%d days"), v);
		WMAddPopUpButtonItem(c.days, label);
	}
}

static void showFirst(void)
{
	Question *q = shown();
	char *text;
	int i, at = 2;

	if (q == NULL)
		return;
	if (q->backup) {
		showPassphrase(q);
		return;
	}
	fillChoices(q->run != NULL, q->run && (q->run->keep || q->run->show));
	if (q->run && q->run->keep) {
		WMSetWindowTitle(c.win, _("Project Secrets"));
		WMSetLabelText(c.title, q->run->made || q->run->changed ? _("Keep Secrets of a Project?") : _("Nothing to Change"));
		text = keepText(q->run);
		at = 0;
	} else if (q->run && q->run->show) {
		WMSetWindowTitle(c.win, _("Project Secrets"));
		WMSetLabelText(c.title, _("Show a Secret?"));
		text = wstrprintf(_("%s asks to show the secret of the project \"%s\" on the screen:\n%s\n\nThe command:\n%s\n\nin %s\n\n"
				    "Allow it only if you asked for it yourself: whoever reads the screen sees it."),
				  q->run->program, q->run->project, q->run->names, q->run->command, q->run->folder);
		at = 0;
	} else if (q->run && q->run->proxyTo) {
		WMSetWindowTitle(c.win, _("Project Secrets"));
		WMSetLabelText(c.title, _("Use a Secret for a Command?"));
		text = wstrprintf(_("%s asks to use the secret of the project \"%s\":\n%s\n\nfor the command:\n%s\n\nin %s\n\n"
				    "The command does not get it: its requests go through wmkeys, which adds it and sends them "
				    "to %s only."),
				  q->run->program, q->run->project, q->run->names, q->run->command, q->run->folder,
				  q->run->proxyTo);
		at = 0;
	} else if (q->run) {
		WMSetWindowTitle(c.win, _("Project Secrets"));
		WMSetLabelText(c.title, _("Give Secrets to a Command?"));
		text = wstrprintf(_("%s asks for the secrets of the project \"%s\":\n%s\n\nfor the command:\n%s\n\nin %s\n\n"
				    "The command gets their values: allow only a command you know."),
				  q->run->program, q->run->project, q->run->names, q->run->command, q->run->folder);
		at = 0;
	} else {
		WMSetWindowTitle(c.win, _("Agent Access"));
		WMSetLabelText(c.title, _("Allow an Agent?"));
		text = wstrprintf(_("%s asks that the agent \"%s\" may use the account %s with the profile \"%s\".\n\nThe "
				    "agent gets short-lived access tokens only, never the account's keys; you can revoke it in "
				    "wmkeys."),
				  q->asked->requester ? q->asked->requester : _("A program"), q->asked->agent,
				  q->asked->account, q->asked->profile);
		for (i = 0; i < NCHOICES; i++)
			if (choices[i] == q->asked->days)
				at = i;
	}
	WMSetLabelText(c.message, text);
	wfree(text);
	WMSetPopUpButtonSelectedItem(c.days, at);
	WMSetWindowLayout(c.win, c.box);
	WMMapWidget(c.win);
	/* nothing allowed by a key pressed before the window was read: the person clicks */
	WMSetFocusToWidget(c.deny);
}

static void ask(GrantAsked *asked, RunAsked *run, ConfirmDone *done, void *data)
{
	WMScreen *scr = broker_screen();
	Question *q;

	if (scr == NULL) {
		done(-1, data);
		return;
	}
	if (c.win == NULL) {
		make(scr);
		c.queue = WMCreateArray(4);
	}
	q = wmalloc(sizeof(Question));
	q->asked = asked;
	q->run = run;
	q->done = done;
	q->data = data;
	WMAddToArray(c.queue, q);
	if (WMGetArrayItemCount(c.queue) == 1)
		showFirst();
}

void confirm_grant(GrantAsked *asked, ConfirmDone *done, void *data)
{
	ask(asked, NULL, done, data);
}

void confirm_run(RunAsked *asked, ConfirmDone *done, void *data)
{
	ask(NULL, asked, done, data);
}

/* --- a passphrase: typed here, on the broker's own window -------------------------------------- */

static void wipeField(WMTextField *t)
{
	char *s = WMGetTextFieldText(t);

	if (s) {
		volatile char *p = s;

		while (*p)
			*p++ = 0;
		wfree(s);
	}
	WMSetTextFieldText(t, "");
}

static void passAnswered(const char *passphrase)
{
	Question *q = shown();

	if (q == NULL)
		return;
	if (passphrase && !q->passDone(passphrase, q->data)) {
		/* not the one: asked again */
		passSay(_("The passphrase is not right."), True);
		wipeField(c.pass);
		WMSetFocusToWidget(c.pass);
		return;
	}
	WMDeleteFromArray(c.queue, 0);
	wipeField(c.pass);
	wipeField(c.again);
	WMUnmapWidget(c.pw);
	if (passphrase == NULL)
		q->passDone(NULL, q->data);
	wfree(q);
	showFirst();
}

/* under the fields: the hint in gray, an error in red; two lines kept for it, the window never cut */
static void passSay(const char *text, Bool error)
{
	WMColor *color = error ? WMCreateRGBColor(WMWidgetScreen(c.pw), 0xc000, 0x1c00, 0x2800, True)
			       : WMSecondaryTextColor(WMWidgetScreen(c.pw));

	WMSetLabelTextColor(c.pwError, color);
	WMReleaseColor(color);
	WMSetLabelText(c.pwError, text);
}

static void passAllowed(WMWidget *w, void *data)
{
	Question *q = shown();
	char *pass = WMGetTextFieldText(c.pass), *again = WMGetTextFieldText(c.again);

	(void)w;
	(void)data;
	if (q && !q->backup->restore && strlen(pass) < BACKUP_MIN_PASSPHRASE) {
		char *t = wstrprintf(_("At least %d letters: a few words you remember."), BACKUP_MIN_PASSPHRASE);

		passSay(t, True);
		wfree(t);
	} else if (q && !q->backup->restore && strcmp(pass, again) != 0) {
		passSay(_("The two are not the same."), True);
	} else if (q) {
		passAnswered(pass);
	}
	wipeField(c.again);
	{
		volatile char *p = pass;

		while (*p)
			*p++ = 0;
		p = again;
		while (*p)
			*p++ = 0;
	}
	wfree(pass);
	wfree(again);
}

static void passDenied(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	passAnswered(NULL);
}

static void makePassphrase(WMScreen *scr)
{
	WMFont *font = WMDefaultSystemFont(scr);
	WMBox *row, *text;
	WMLabel *icon, *l;
	WMPixmap *pix;
	int labelWidth;

	c.pw = WMCreateWindowWithStyle(scr, "wmkeys-broker-passphrase", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowLevel(c.pw, WMModalPanelWindowLevel);
	WMSetWindowCloseAction(c.pw, passDenied, NULL);
	c.pwBox = WMCreateWindowBox(c.pw);
	row = WMCreateRowBox(c.pwBox);
	icon = WMCreateLabel(row);
	WMSetLabelImagePosition(icon, WIPImageOnly);
	WMSetWidgetPreferredSize(icon, ICON_SIZE, ICON_SIZE);
	if ((pix = WMCreatePixmapFromIconName(scr, "document-save", ICON_SIZE)) != NULL) {
		WMSetLabelImage(icon, pix);
		WMReleasePixmap(pix);
	}
	WMAddBoxWidget(row, icon, False, False);
	text = WMCreateColumnBox(row);
	c.pwTitle = WMCreateLabel(text);
	WMSetLabelFont(c.pwTitle, WMBoldSystemFontOfSize(scr, WMPanelTitlePixels));
	WMAddBoxWidget(text, c.pwTitle, False, True);
	c.pwMessage = WMCreateLabel(text);
	WMSetLabelWraps(c.pwMessage, True);
	WMSetWidgetPreferredSize(c.pwMessage, (unsigned)WMLettersWidth(font, PANEL_LETTERS), 0);
	WMAddBoxWidget(text, c.pwMessage, False, True);
	WMAddBoxWidget(row, text, True, True);
	WMMapSubwidgets(text);
	WMMapSubwidgets(row);
	WMAddBoxWidget(c.pwBox, row, False, True);

	labelWidth = WMWidthOfString(font, _("Passphrase:"), (int)strlen(_("Passphrase:")));
	if (WMWidthOfString(font, _("The same again:"), (int)strlen(_("The same again:"))) > labelWidth)
		labelWidth = WMWidthOfString(font, _("The same again:"), (int)strlen(_("The same again:")));
	labelWidth += WMDefaultSpacing;
	row = WMCreateRowBox(c.pwBox);
	l = WMCreateLabel(row);
	WMSetLabelText(l, _("Passphrase:"));
	WMSetWidgetPreferredSize(l, (unsigned)labelWidth, 0);
	WMAddBoxWidget(row, l, False, False);
	c.pass = WMCreateTextField(row);
	WMSetTextFieldSecure(c.pass, True);
	WMAddBoxWidget(row, c.pass, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(c.pwBox, row, False, True);
	c.againRow = WMCreateRowBox(c.pwBox);
	l = WMCreateLabel(c.againRow);
	WMSetLabelText(l, _("The same again:"));
	WMSetWidgetPreferredSize(l, (unsigned)labelWidth, 0);
	WMAddBoxWidget(c.againRow, l, False, False);
	c.again = WMCreateTextField(c.againRow);
	WMSetTextFieldSecure(c.again, True);
	WMAddBoxWidget(c.againRow, c.again, True, True);
	WMMapSubwidgets(c.againRow);
	WMAddBoxWidget(c.pwBox, c.againRow, False, True);
	c.pwError = WMCreateLabel(c.pwBox);
	WMSetLabelWraps(c.pwError, True);
	WMSetWidgetPreferredSize(c.pwError, (unsigned)WMLettersWidth(font, PANEL_LETTERS), WMFontHeight(font) * 2 + 4);
	WMAddBoxWidget(c.pwBox, c.pwError, False, True);

	row = WMCreateRowBox(c.pwBox);
	WMAddBoxSpace(row, 0, True);
	c.pwDeny = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.pwDeny, _("Refuse"));
	WMSetButtonAction(c.pwDeny, passDenied, NULL);
	WMSetButtonKeyEquivalent(c.pwDeny, WK_Escape, 0);
	WMAddBoxWidget(row, c.pwDeny, False, False);
	c.pwAllow = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.pwAllow, _("Allow"));
	WMSetButtonAction(c.pwAllow, passAllowed, NULL);
	WMAddBoxWidget(row, c.pwAllow, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(c.pwBox, row, False, True);
	WMSetWindowFixedSize(c.pw, True);
	WMSetWindowLayout(c.pw, c.pwBox);
	WMRealizeWidget(c.pw);
	WMMapSubwidgets(c.pwBox);
	WMMapWidget(c.pwBox);
	WMReleaseFont(font);
}

static void showPassphrase(Question *q)
{
	BackupAsked *b = q->backup;
	char *text;

	if (c.pw == NULL)
		makePassphrase(broker_screen());
	if (b->foreign) {
		WMSetWindowTitle(c.pw, _("Import a Keyring"));
		WMSetLabelText(c.pwTitle, _("Import a Keyring?"));
		text = wstrprintf(_("%s asks to bring into this keyring the items of the keyring file:\n%s\n\nThe command: %s%s%s\n\n"
				    "Type that keyring's password (often the login's when it was made). Nothing is kept before you "
				    "see what changes; the file is never changed."),
				  b->program, b->what, b->command, b->folder ? _("\nin ") : "", b->folder ? b->folder : "");
		WMUnmapWidget(c.againRow);
	} else if (b->restore) {
		WMSetWindowTitle(c.pw, _("Restore a Backup"));
		WMSetLabelText(c.pwTitle, _("Restore a Backup?"));
		text = wstrprintf(_("%s asks to restore a backup of wmkeys in this keyring: what it holds replaces what "
				    "has the same name.\n\nThe command: %s%s%s\n\nType the backup's passphrase."),
				  b->program, b->command, b->folder ? _("\nin ") : "", b->folder ? b->folder : "");
		WMUnmapWidget(c.againRow);
	} else {
		WMSetWindowTitle(c.pw, _("Make a Backup"));
		WMSetLabelText(c.pwTitle, _("Make a Backup?"));
		text = wstrprintf(_("The backup will hold:\n%s\nAsked by: %s\nThe command: %s%s%s\n\nChoose a passphrase: it alone opens "
				    "the backup, from any computer. Keep it apart from the backup; without it nothing can be "
				    "restored."),
				  b->what, b->program, b->command, b->folder ? _("\nin ") : "", b->folder ? b->folder : "");
		WMMapWidget(c.againRow);
	}
	WMSetBoxSubviewSize(c.pwBox, WMWidgetView(c.againRow), False, b->restore ? 0 : WMBoxNaturalSize);
	WMSetLabelText(c.pwMessage, text);
	wfree(text);
	if (b->restore) {
		passSay("", False);
	} else {
		text = wstrprintf(_("At least %d letters: a few words you remember."), BACKUP_MIN_PASSPHRASE);
		passSay(text, False);
		wfree(text);
	}
	WMSetWindowLayout(c.pw, c.pwBox);
	WMMapWidget(c.pw);
	WMSetFocusToWidget(c.pass);
}

void confirm_passphrase(BackupAsked *asked, PassphraseDone *done, void *data)
{
	WMScreen *scr = broker_screen();
	Question *q;

	if (scr == NULL) {
		done(NULL, data);
		return;
	}
	if (c.queue == NULL) {
		make(scr);
		c.queue = WMCreateArray(4);
	}
	q = wmalloc(sizeof(Question));
	q->backup = asked;
	q->passDone = done;
	q->data = data;
	WMAddToArray(c.queue, q);
	if (WMGetArrayItemCount(c.queue) == 1)
		showFirst();
}

void confirm_backup_cost(unsigned long long *ops, size_t *mem)
{
	*ops = crypto_pwhash_OPSLIMIT_SENSITIVE;
	*mem = crypto_pwhash_MEMLIMIT_SENSITIVE;
}
