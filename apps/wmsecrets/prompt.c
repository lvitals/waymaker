/*
 * prompt.c -- the keyring's password asked: a window of libwings
 *
 * Shown when a program needs what is locked (a Secret Service prompt):
 * the password of the keyring (its new one, typed twice, the first time;
 * the account's former one, once, after it changed), Cancel and Unlock.
 * A wrong password says so and asks again. The screen is opened the
 * first time a prompt is shown (the login's daemon has none before the
 * session gives it its display), and kept.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "wmsecrets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANEL_LETTERS 34	/* the window's width, in letters: the message wraps */
#define ICON_SIZE 48
#define ERROR_RED 0xc000, 0x1800, 0x1800

WMScreen *prompt_screen;	/* the main loop waits on it once it is open */

static struct {
	WMWindow *win;
	WMBox *box;
	WMLabel *title, *message, *info;
	WMTextField *field, *again;
	WMButton *ok, *cancel;
	int kind;
	PromptDone *done;
	void *data;
	WMColor *red;
} p;

Bool prompt_available(void)
{
	const char *display = getenv("WAYLAND_DISPLAY");

	if (prompt_screen)
		return True;
	if (display == NULL || *display == 0)
		return False;
	prompt_screen = WMOpenScreen(NULL);
	return prompt_screen != NULL;
}

static void wipeField(WMTextField *f)
{
	char *t;

	if (f == NULL)
		return;
	t = WMGetTextFieldText(f);
	store_wipe(t, strlen(t));
	wfree(t);
	WMSetTextFieldText(f, "");
}

static void tell(const char *text, Bool error)
{
	WMSetLabelText(p.info, text);
	WMSetLabelTextColor(p.info, error ? p.red : WMSecondaryTextColor(prompt_screen));
	/* shown only with something to say: no empty line under the fields */
	if (text && *text)
		WMMapWidget(p.info);
	else
		WMUnmapWidget(p.info);
	WMRelayoutWindow(p.win);	/* its line as tall as the text now */
}

/* Unlock: the password given (the new one: the same typed twice, not empty) */
static void accept(WMWidget *w, void *data)
{
	char *password = WMGetTextFieldText(p.field);
	PromptDone *done = p.done;

	(void)w;
	(void)data;
	if (done == NULL) {
		store_wipe(password, strlen(password));
		wfree(password);
		return;
	}
	if (p.kind == PROMPT_CREATE) {
		char *again = WMGetTextFieldText(p.again);
		Bool same = strcmp(password, again) == 0;

		store_wipe(again, strlen(again));
		wfree(again);
		if (*password == 0 || !same) {
			tell(*password == 0 ? _("Choose a password for the keyring.") : _("The two passwords are not the same."), True);
			store_wipe(password, strlen(password));
			wfree(password);
			wipeField(p.again);
			WMSetFocusToWidget(*password ? p.again : p.field);
			return;
		}
	}
	WMSetButtonEnabled(p.ok, False);
	tell(_("Unlocking\xe2\x80\xa6"), False);
	WMFlushScreen(prompt_screen);
	done(password, p.data);	/* the key made from it takes a moment */
	store_wipe(password, strlen(password));
	wfree(password);
}

static void dismiss(WMWidget *w, void *data)
{
	PromptDone *done = p.done;

	(void)w;
	(void)data;
	if (done)
		done(NULL, p.data);
}

static void fieldEnded(struct WMTextFieldDelegate *self, WMNotification *notification)
{
	(void)self;
	if ((int)(intptr_t)WMGetNotificationClientData(notification) == WMReturnTextMovement)
		WMPerformButtonClick(p.ok);
}

static WMTextFieldDelegate fieldDelegate = { NULL, NULL, NULL, fieldEnded, NULL, NULL };

static void make(void)
{
	WMScreen *scr = prompt_screen;
	WMFont *font = WMDefaultSystemFont(scr);
	WMBox *row, *text;
	WMLabel *icon;
	WMPixmap *pix;

	p.win = WMCreateWindowWithStyle(scr, "wmsecrets", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowLevel(p.win, WMModalPanelWindowLevel);
	WMSetWindowCloseAction(p.win, dismiss, NULL);
	p.box = WMCreateWindowBox(p.win);
	row = WMCreateRowBox(p.box);
	icon = WMCreateLabel(row);
	WMSetLabelImagePosition(icon, WIPImageOnly);
	WMSetWidgetPreferredSize(icon, ICON_SIZE, ICON_SIZE);
	if ((pix = WMCreatePixmapFromIconName(scr, "dialog-password", ICON_SIZE)) != NULL) {
		WMSetLabelImage(icon, pix);
		WMReleasePixmap(pix);
	}
	WMAddBoxWidget(row, icon, False, False);
	text = WMCreateColumnBox(row);
	p.title = WMCreateLabel(text);
	WMSetLabelFont(p.title, WMBoldSystemFontOfSize(scr, WMPanelTitlePixels));
	WMAddBoxWidget(text, p.title, False, True);
	p.message = WMCreateLabel(text);
	WMSetLabelWraps(p.message, True);
	WMSetWidgetPreferredSize(p.message, (unsigned)WMLettersWidth(font, PANEL_LETTERS), 0);
	WMAddBoxWidget(text, p.message, False, True);
	WMAddBoxWidget(row, text, True, True);
	WMMapSubwidgets(text);
	WMAddBoxWidget(p.box, row, False, True);

	p.field = WMCreateTextField(p.box);
	WMSetTextFieldSecure(p.field, True);
	WMSetTextFieldDelegate(p.field, &fieldDelegate);
	WMAddBoxWidget(p.box, p.field, False, True);
	p.again = WMCreateTextField(p.box);
	WMSetTextFieldSecure(p.again, True);
	WMSetTextFieldDelegate(p.again, &fieldDelegate);
	WMAddBoxWidget(p.box, p.again, False, True);
	p.info = WMCreateLabel(p.box);
	WMSetLabelWraps(p.info, True);
	WMSetWidgetPreferredSize(p.info, 1, 0);	/* wrapped at the window's width: a long message makes it taller, not wider */
	p.red = WMCreateRGBColor(scr, ERROR_RED, True);
	WMAddBoxWidget(p.box, p.info, False, True);

	row = WMCreateRowBox(p.box);
	WMAddBoxSpace(row, 0, True);
	p.cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(p.cancel, _("Cancel"));
	WMSetButtonAction(p.cancel, dismiss, NULL);
	WMSetButtonKeyEquivalent(p.cancel, WK_Escape, 0);
	WMAddBoxWidget(row, p.cancel, False, False);
	p.ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonImageDefault(p.ok);
	WMSetButtonAction(p.ok, accept, NULL);
	WMAddBoxWidget(row, p.ok, False, False);
	WMAddBoxWidget(p.box, row, False, True);
	WMMapSubwidgets(row);
	/* one size, that of what it asks: fitted again as its lines change (a second field, a message) */
	WMSetWindowFixedSize(p.win, True);
	WMSetWindowLayout(p.win, p.box);
	WMRealizeWidget(p.win);
	WMMapSubwidgets(p.box);
	WMMapWidget(p.box);
	WMReleaseFont(font);
}

void prompt_show(int kind, PromptDone *done, void *data)
{
	if (!prompt_available()) {
		if (done)
			done(NULL, data);
		return;
	}
	if (p.win == NULL)
		make();
	p.kind = kind;
	p.done = done;
	p.data = data;
	wipeField(p.field);
	wipeField(p.again);
	tell("", False);
	WMSetButtonEnabled(p.ok, True);
	if (kind == PROMPT_CREATE) {
		WMSetWindowTitle(p.win, _("New Keyring"));
		WMSetLabelText(p.title, _("New Keyring"));
		WMSetLabelText(p.message, _("A program wants to keep a password. Choose the password of the keyring that "
					    "will keep them; it is asked when the keyring is locked."));
		WMSetTextFieldPlaceholder(p.field, _("Password"));
		WMSetTextFieldPlaceholder(p.again, _("The same password again"));
		WMMapWidget(p.again);
		WMSetButtonText(p.ok, _("Create"));
	} else {
		WMSetWindowTitle(p.win, _("Unlock Keyring"));
		WMSetLabelText(p.title, _("Unlock Keyring"));
		WMSetLabelText(p.message, kind == PROMPT_OLD ?
			       _("The keyring is still locked with your former password. Type it once: the keyring "
				 "is then locked with the password of your login.") :
			       _("A program wants a password kept in the keyring. Type the password of the keyring."));
		WMSetTextFieldPlaceholder(p.field, _("Password"));
		WMUnmapWidget(p.again);
		WMSetButtonText(p.ok, _("Unlock"));
	}
	WMSetWindowLayout(p.win, p.box);
	WMMapWidget(p.win);
	WMSetFocusToWidget(p.field);
}

void prompt_wrong(void)
{
	if (p.win == NULL)
		return;
	wipeField(p.field);
	tell(_("The password is not right."), True);
	WMSetButtonEnabled(p.ok, True);
	WMSetFocusToWidget(p.field);
}

void prompt_close(void)
{
	p.done = NULL;
	p.data = NULL;
	if (p.win == NULL)
		return;
	wipeField(p.field);
	wipeField(p.again);
	WMUnmapWidget(p.win);
}
