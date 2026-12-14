/*
 * confirm.c -- the person asked whether an agent may have access
 *
 * A grant is made only when the person allows it on the screen: a
 * window of the broker's own (no other program of the session can
 * press its buttons: the compositor gives input to the person alone),
 * saying which program asks, for which agent, account and profile, and
 * for how long (the person may shorten it, or make it last until
 * revoked). One at a time; the others wait their turn. Without a
 * display, refused.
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
	GrantAsked *asked;
	ConfirmDone *done;
	void *data;
} Question;

static const int choices[] = { 1, 7, 30, 90, 365, 0 };	/* days; 0: until revoked */
#define NCHOICES ((int)(sizeof(choices) / sizeof(choices[0])))

static struct {
	WMWindow *win;
	WMBox *box;
	WMLabel *message;
	WMPopUpButton *days;
	WMButton *allow, *deny;
	WMArray *queue;	/* Question*: the first one shown */
} c;

static void showFirst(void);

static void answer(int days)
{
	Question *q;

	if (c.queue == NULL || WMGetArrayItemCount(c.queue) == 0)
		return;
	q = WMGetFromArray(c.queue, 0);
	WMDeleteFromArray(c.queue, 0);
	WMUnmapWidget(c.win);
	q->done(days, q->data);
	wfree(q);
	showFirst();
}

static void allowed(WMWidget *w, void *data)
{
	int i = WMGetPopUpButtonSelectedItem(c.days);

	(void)w;
	(void)data;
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
	WMLabel *icon, *title;
	WMPixmap *pix;
	char label[64];
	int i;

	c.win = WMCreateWindowWithStyle(scr, "wmkeys-broker", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowTitle(c.win, _("Agent Access"));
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
	title = WMCreateLabel(text);
	WMSetLabelFont(title, WMBoldSystemFontOfSize(scr, WMPanelTitlePixels));
	WMSetLabelText(title, _("Allow an Agent?"));
	WMAddBoxWidget(text, title, False, True);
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
	for (i = 0; i < NCHOICES; i++) {
		if (choices[i] == 0)
			snprintf(label, sizeof(label), "%s", _("until revoked"));
		else if (choices[i] == 1)
			snprintf(label, sizeof(label), "%s", _("1 day"));
		else
			snprintf(label, sizeof(label), _("%d days"), choices[i]);
		WMAddPopUpButtonItem(c.days, label);
	}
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

static void showFirst(void)
{
	Question *q;
	char *text;
	int i, at = 2;

	if (c.queue == NULL || WMGetArrayItemCount(c.queue) == 0)
		return;
	q = WMGetFromArray(c.queue, 0);
	text = wstrprintf(_("%s asks that the agent \"%s\" may use the account %s with the profile \"%s\".\n\nThe agent "
			    "gets short-lived access tokens only, never the account's keys; you can revoke it in wmkeys."),
			  q->asked->requester ? q->asked->requester : _("A program"), q->asked->agent, q->asked->account,
			  q->asked->profile);
	WMSetLabelText(c.message, text);
	wfree(text);
	for (i = 0; i < NCHOICES; i++)
		if (choices[i] == q->asked->days)
			at = i;
	WMSetPopUpButtonSelectedItem(c.days, at);
	WMSetWindowLayout(c.win, c.box);
	WMMapWidget(c.win);
	/* nothing allowed by a key pressed before the window was read: the person clicks */
	WMSetFocusToWidget(c.deny);
}

void confirm_grant(GrantAsked *asked, ConfirmDone *done, void *data)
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
	q->done = done;
	q->data = data;
	WMAddToArray(c.queue, q);
	if (WMGetArrayItemCount(c.queue) == 1)
		showFirst();
}
