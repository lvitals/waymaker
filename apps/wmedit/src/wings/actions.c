/*
 * actions.c -- what the menus and the shortcuts of wmedit do: the
 * commands that need nothing of the window are the text layer's
 * (command_do); the others ask with libwings' panels, or open a bar
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

int app_save(void)
{
	if (docs == 0)
		return 0;
	if (D->path == 0)
		return ask_save_as();
	return doc_save(D->path);
}

/* ------------------------------------------------------------------ */
/* Closing, asked first                                               */
/* ------------------------------------------------------------------ */

static void (*afterClose)(void);	/* what comes after the document asked about */

static void unsavedDone(WMAlertPanel *panel, int result, void *data)
{
	void (*then)(void) = afterClose;

	(void)panel;
	(void)data;
	afterClose = NULL;
	if (result == WAPROther || docs == 0)	/* Cancel */
		return;
	if (result == WAPRDefault && !app_save())
		return;		/* not saved: it stays */
	doc_close();
	app_update();
	if (then)
		then();
}

void app_close(void (*then)(void))
{
	if (docs == 0)
		return;
	if (!buf_dirty(B)) {
		doc_close();
		app_update();
		if (then)
			then();
		return;
	}
	afterClose = then;
	WMSetAlertPanelIconName(WMShowAlertPanel(scr, win, _("Unsaved Changes"),
						 _("Do you want to save the changes you made?"), _("Save"),
						 _("Don't Save"), _("Cancel"), unsavedDone, NULL),
				"document-save");
}

/* the documents closed one after another, those with changes asked;
 * all of them: the end */
static void exitNext(void)
{
	while (docs && !buf_dirty(B))
		doc_close();
	if (docs == 0) {
		app_quit();
		return;
	}
	app_update_now();
	app_close(exitNext);
}

/* ------------------------------------------------------------------ */
/* The commands                                                       */
/* ------------------------------------------------------------------ */

static void closed(void)
{
	app_update();
}

void app_action(int a)
{
	if (command_do(a)) {	/* nothing asked: done */
		if (a == A_COMPLETE && complete_open())
			complete_show();	/* more than one word: a list */
		app_update_now();
		return;
	}
	switch (a) {
	case A_OPEN:
		ask_open();
		break;
	case A_OPENFOLDER:
		ask_folder();
		break;
	case A_FINDFILE:
		finder_show(FINDER_FILES);
		break;
	case A_FINDTEXT:
		finder_show(FINDER_TEXT);
		break;
	case A_EXPLORER:	/* the side bar, shown or hidden */
		app_set_explorer(!settings_explorer());
		break;
	case A_PREFS:	/* the settings' panel (its Settings File: the file, a document) */
		prefs_show();
		break;
	case A_EXIT:
		exitNext();
		return;
	}
	if (docs == 0) {
		app_update();
		return;
	}
	switch (a) {
	case A_SAVE:
		app_save();
		break;
	case A_SAVEAS:
		ask_save_as();
		break;
	case A_ENCODING:
		ask_encoding();
		break;
	case A_CLOSE:
		app_close(closed);
		break;
	case A_FIND:
		findbar_show(False);
		break;
	case A_REPLACE:
		findbar_show(True);
		break;
	case A_FILTER:
		ask_filter();
		break;
	case A_STATUS:
		statusbar_focus();
		break;
	case A_GOTOFILE:
		ask_gotofile();
		break;
	case A_GOTO:
		ask_goto();
		break;
	}
	app_update();
}
