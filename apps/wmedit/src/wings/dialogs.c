/*
 * dialogs.c -- what wmedit asks with libwings' panels: the file panels
 * (Open, Save As, Open Project Folder), the input panels (Go to Line,
 * Filter), the alerts (the file changed on the disk, the errors), a list
 * to choose from (the encodings, the open documents)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* The file panels                                                    */
/* ------------------------------------------------------------------ */

static const char *startFolder(void)
{
	return project_dir[0] ? project_dir : ".";
}

void ask_open(void)
{
	WMOpenPanel *panel = WMGetOpenPanel(scr);
	WMArray *names;
	int i;

	WMSetFilePanelCanChooseFiles(panel, True);
	WMSetFilePanelCanChooseDirectories(panel, False);
	WMSetFilePanelAllowsMultipleSelection(panel, True);
	WMSetFilePanelShowsHiddenFiles(panel, show_hidden);
	if (!WMRunModalFilePanelForDirectory(panel, win, startFolder(), NULL, NULL))
		return;
	show_hidden = (char)WMGetFilePanelShowsHiddenFiles(panel);
	names = WMGetFilePanelFileNames(panel);
	/* the array owns its strings: freed with it */
	for (i = 0; names && i < WMGetArrayItemCount(names); i++)
		doc_open(WMGetFromArray(names, i));	/* an error is said */
	if (names)
		WMFreeArray(names);
	app_update();
}

int ask_save_as(void)
{
	WMSavePanel *panel = WMGetSavePanel(scr);
	struct stat st;
	char *path;
	int ok;

	if (docs == 0)
		return 0;
	WMSetFilePanelCanChooseFiles(panel, True);
	WMSetFilePanelCanChooseDirectories(panel, False);
	WMSetFilePanelShowsHiddenFiles(panel, show_hidden);
	for (;;) {
		/* the name proposed: the document's (the panel titles itself) */
		if (!WMRunModalFilePanelForDirectory(panel, win, startFolder(), D->name, NULL))
			return 0;
		path = WMGetFilePanelFileName(panel);
		if (path == NULL)
			return 0;
		if (stat(path, &st) != 0 || (D->path && strcmp(path, D->path) == 0) ||
		    WMRunAlertPanel(scr, win, _("Replace File"), _("A file with that name already exists. Replace it?"),
				    _("Replace"), _("Cancel"), NULL) == WAPRDefault)
			break;
		free(path);	/* not replaced: the panel again */
	}
	show_hidden = (char)WMGetFilePanelShowsHiddenFiles(panel);
	ok = doc_save(path);
	free(path);
	app_update();
	return ok;
}

void ask_folder(void)
{
	WMOpenPanel *panel = WMGetOpenPanel(scr);
	char *path;

	WMSetFilePanelCanChooseFiles(panel, False);
	WMSetFilePanelCanChooseDirectories(panel, True);
	WMSetFilePanelAllowsMultipleSelection(panel, False);
	WMSetFilePanelShowsHiddenFiles(panel, show_hidden);
	if (!WMRunModalFilePanelForDirectory(panel, win, startFolder(), NULL, NULL))
		return;
	path = WMGetFilePanelFileName(panel);
	/* the project's folder in the Explorer, its folders shown */
	if (path && project_set(path) && !settings_explorer())	/* an error is said */
		app_set_explorer(1);
	free(path);
	app_update_now();
}

/* ------------------------------------------------------------------ */
/* Asked in a line                                                    */
/* ------------------------------------------------------------------ */

/* the panel asking now, NULL: none (the tests answer it) */
static WMInputPanel *asking;
static WMAlertPanel *alerting;

WMInputPanel *dialogs_input(void)
{
	return asking;
}

WMAlertPanel *dialogs_alert(void)
{
	return alerting;
}

static void gotoDone(WMInputPanel *panel, const char *text, void *data)
{
	pos_t line, col;

	(void)panel;
	asking = NULL;
	(void)data;
	if (text == NULL || docs == 0)
		return;
	if (!goto_parse(text, &line, &col)) {
		error("Not a line number: ", text);
		app_update();
		return;
	}
	cmd_goto(line, col);
	app_update_now();
}

void ask_goto(void)
{
	char text[32];

	cursor_place(text);
	asking = WMShowInputPanel(scr, win, _("Go to Line"), _("Line, or line:column:"), D->linenums ? text : "", _("Go"),
			 _("Cancel"), gotoDone, NULL);
}

static void filterDone(WMInputPanel *panel, const char *text, void *data)
{
	(void)panel;
	asking = NULL;
	(void)data;
	if (text == NULL || text[0] == 0 || docs == 0)
		return;
	filter_run(text);
	app_update_now();
}

void ask_filter(void)
{
	asking = WMShowInputPanel(scr, win, _("Filter Through Command"),
			 _("The selection is given to the command and replaced by what it writes; with none, what it writes is put in at the cursor:"),
			 "", _("Filter"), _("Cancel"), filterDone, NULL);
}

/* ------------------------------------------------------------------ */
/* Alerts                                                             */
/* ------------------------------------------------------------------ */

static void reloadDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	alerting = NULL;
	(void)data;
	if (result == WAPRDefault && docs && D->path && !buf_dirty(B))
		doc_reload(D->path);
	app_update();
}

void ask_reload(void)
{
	char msg[sizeof(D->name) + 96];

	if (docs == 0 || D->path == 0 || buf_dirty(B))
		return;
	snprintf(msg, sizeof(msg), _("%s was changed by another program. Do you want to reload it?"), D->name);
	alerting = WMShowAlertPanel(scr, win, _("File Changed"), msg, _("Reload"), _("Keep"), NULL, reloadDone, NULL);
}

static Bool errorShown;

static void errorDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)result;
	(void)data;
	alerting = NULL;
	errorShown = False;
	error_drop();
	show_errors();	/* the next, if any */
}

void show_errors(void)
{
	if (errorShown || nerr == 0)
		return;
	errorShown = True;
	alerting = WMShowAlertPanel(scr, win, _("Error"), errors[0], _("OK"), NULL, NULL, errorDone, NULL);
}

/* ------------------------------------------------------------------ */
/* A list to choose from                                              */
/* ------------------------------------------------------------------ */

/* done(row, button): the row chosen and the button (0 the default, 1 the
 * other); not called when cancelled */
typedef void ChooseProc(int row, int button);

static struct {
	WMWindow *panel;
	WMList *list;
	ChooseProc *done;
	int byDefault;		/* the button of Return and a double click */
} chooser;

static void chooserClose(void)
{
	if (chooser.panel == NULL)
		return;
	WMDestroyWidget(chooser.panel);
	chooser.panel = NULL;
	chooser.list = NULL;
}

static void chooserButton(WMWidget *w, void *data)
{
	int button = (int)(intptr_t)data, row = chooser.list ? WMGetListSelectedItemRow(chooser.list) : -1;
	ChooseProc *done = chooser.done;

	(void)w;
	chooserClose();
	if (button >= 0 && row >= 0 && done)
		done(row, button);
	app_update();
}

static void chooserClosed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	chooserClose();
}

static void chooserDouble(WMWidget *w, void *data)
{
	(void)data;
	chooserButton(w, (void *)(intptr_t)chooser.byDefault);
}

static WMButton *chooserPush(WMBox *row, const char *title, int button)
{
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);

	WMSetButtonText(b, title);
	WMSetButtonAction(b, chooserButton, (void *)(intptr_t)button);
	WMAddBoxWidget(row, b, False, False);
	return b;
}

/* a panel of the rows, selected the one at; ok and other the buttons
 * (either NULL: not there; Return pushes ok, else other) */
static void choose(const char *title, const char *const *rows, int n, int at, const char *ok, const char *other,
		   ChooseProc *done)
{
	WMBox *box, *buttons;
	int i, cw, ch;

	chooserClose();
	chooser.done = done;
	chooser.panel = WMCreatePanelForWindow(win, "chooser");
	WMSetWindowTitle(chooser.panel, title);
	WMSetWindowCloseAction(chooser.panel, chooserClosed, NULL);
	box = WMCreateColumnBox(chooser.panel);
	WMSetBoxBorderWidth(box, WMDefaultSpacing);
	WMSetBoxSpacing(box, WMDefaultSpacing);
	WMSetWindowLayout(chooser.panel, box);
	chooser.list = WMCreateList(box);
	WMAddBoxWidget(box, chooser.list, True, True);
	for (i = 0; i < n; i++)
		WMAddListItem(chooser.list, rows[i]);
	if (at >= 0 && at < n)
		WMSelectListItem(chooser.list, at);
	WMSetListDoubleAction(chooser.list, chooserDouble, NULL);
	chooser.byDefault = ok ? 0 : 1;
	buttons = WMCreateRowBox(box);
	WMAddBoxWidget(box, buttons, False, True);
	WMAddBoxSpace(buttons, 0, True);
	WMSetButtonKeyEquivalent(chooserPush(buttons, _("Cancel"), -1), WK_Escape, 0);
	if (other) {
		WMButton *b = chooserPush(buttons, other, 1);

		if (ok == NULL)
			WMSetButtonKeyEquivalent(b, WK_Return, 0);
	}
	if (ok)
		WMSetButtonKeyEquivalent(chooserPush(buttons, ok, 0), WK_Return, 0);
	WMMapSubwidgets(buttons);
	WMMapSubwidgets(box);
	WMMapWidget(box);
	EVCellSize(editor, &cw, &ch);
	WMResizeWidget(chooser.panel, (unsigned)(40 * cw), (unsigned)(20 * ch));
	WMRealizeWidget(chooser.panel);
	WMMapWidget(chooser.panel);
	WMSetFocusToWidget(chooser.list);
}

/* the encodings: Reopen the file read in one, or Convert it (written in
 * it at the next save) */
static int encodings[ENC_LIST_MAX];

static void encodingChosen(int row, int button)
{
	if (docs == 0)
		return;
	if (button == 0)
		doc_reopen(encodings[row]);	/* an error is said */
	else
		doc_convert(encodings[row]);
}

void ask_encoding(void)
{
	const char *names[ENC_LIST_MAX];
	int n, i, at = -1;

	if (docs == 0)
		return;
	n = enc_list(encodings, ENC_LIST_MAX);
	for (i = 0; i < n; i++) {
		names[i] = enc_name(encodings[i]);
		if (encodings[i] == B->enc)
			at = i;
	}
	choose(_("Encoding"), names, n, at, D->path && !buf_dirty(B) ? _("Reopen") : NULL, _("Convert"),
	       encodingChosen);
}

/* Go to File: the open documents, the active one first */
static void fileChosen(int row, int button)
{
	struct doc *d = doc_nth(row);

	(void)button;
	if (d)
		doc_activate(d);
}

/* the list of the panel choosing (Encoding, Go to File), NULL: none */
WMList *dialogs_choice(void)
{
	return chooser.list;
}

void ask_gotofile(void)
{
	const char *names[256];
	int n;

	for (n = 0; n < ndocs && n < 256; n++)
		names[n] = doc_nth(n)->name;
	choose(_("Go to File"), names, n, n > 1 ? 1 : 0, _("Go"), NULL, fileChosen);
}
