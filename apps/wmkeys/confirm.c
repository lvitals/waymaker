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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANEL_LETTERS 46
#define ICON_SIZE 48

typedef struct {
	GrantAsked *asked;	/* a grant, or: */
	RunAsked *run;	/* secrets for a command */
	ConfirmDone *done;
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
} c;

static void showFirst(void);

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
	fillChoices(q->run != NULL, q->run && q->run->keep);
	if (q->run && q->run->keep) {
		WMSetWindowTitle(c.win, _("Project Secrets"));
		WMSetLabelText(c.title, _("Keep Secrets of a Project?"));
		text = wstrprintf(_("%s asks to keep these secrets of the project \"%s\":\n%s\n\nThose the project already has "
				    "are replaced: a value changed (an address) could send the others elsewhere.\n\nThe command:\n%s\n\n"
				    "in %s"),
				  q->run->program, q->run->project, q->run->names, q->run->command, q->run->folder);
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
