/*
 * dialogs.c -- what wmedit asks with libwings' panels: the file panels
 * (Open, Save As, Open Project Folder), the input panels (Go to Line,
 * Filter), the alerts (the file changed on the disk, the errors), the
 * encoding (a menu over the status bar, the list of the encodings)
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
		    WMRunAlertPanelWithIconName(scr, win, "dialog-warning", _("Replace File"),
						_("A file with that name already exists. Replace it?"),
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
	WMSetInputPanelIconName(asking, "go-jump");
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
	WMSetInputPanelIconName(asking, "utilities-terminal");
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
	WMSetAlertPanelIconName(alerting, "view-refresh");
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
	WMSetAlertPanelIconName(alerting, "dialog-error");
}

/* ------------------------------------------------------------------ */
/* The encoding (as the console has it)                               */
/* ------------------------------------------------------------------ */

/*
 * The button of the status bar (and File > Encoding) opens a menu over it
 * with two actions; each opens the list of the encodings (Find: narrows
 * it, a fuzzy match, the best first) and the one chosen is applied:
 *
 *   Reopen with Encoding   the file read again in it (a file saved, with
 *                          no changes)
 *   Convert to Encoding    the text kept, written in it at the next save
 *
 * An untitled document has nothing to read again: no menu, the list of
 * Convert opens at once.
 */

enum { ENC_REOPEN, ENC_CONVERT };

static struct {
	WMWindow *panel;
	WMTextField *find;
	WMList *list;
	int kind;		/* ENC_REOPEN, ENC_CONVERT */
	int encs[ENC_LIST_MAX], n;	/* the ones listed */
} ep;

static WMMenu *encMenu;

static void encDestroy(void *data)
{
	WMWindow *panel = data;

	WMDestroyWidget(panel);
}

/* hidden now, destroyed when the program is idle: not from within the
 * handlers of its own widgets (Return in Find:, a double click) */
static void encClose(void)
{
	if (ep.panel == NULL)
		return;
	WMUnmapWidget(ep.panel);
	WMAddIdleHandler(encDestroy, ep.panel);
	ep.panel = NULL;
	ep.find = NULL;
	ep.list = NULL;
	WMSetFocusToView(EVView(editor));
}

/* the list again for what Find: says, the current encoding chosen if it
 * is there (else the best) */
static void encFill(void)
{
	char *q = WMGetTextFieldText(ep.find);
	int i, at = 0;

	ep.n = enc_match(q ? q : "", ep.encs, ENC_LIST_MAX);
	WMClearList(ep.list);
	for (i = 0; i < ep.n; i++) {
		WMAddListItem(ep.list, enc_name(ep.encs[i]));
		if (docs && ep.encs[i] == B->enc && !(q && *q))
			at = i;
	}
	if (ep.n > 0) {
		WMSelectListItem(ep.list, at);
		WMSetListPosition(ep.list, at > 3 ? at - 3 : 0);
	}
	free(q);
}

/* the one chosen applied: read again in it, or written in it */
static void encPick(void)
{
	int row = ep.list ? WMGetListSelectedItemRow(ep.list) : -1, kind = ep.kind, e;

	if (row < 0 || row >= ep.n || docs == 0)
		return;
	e = ep.encs[row];
	encClose();
	if (kind == ENC_REOPEN)
		doc_reopen(e);	/* an error is said */
	else
		doc_convert(e);	/* written so at the next save */
	app_update();
}

static void encChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	encFill();
}

static void encEnded(WMTextFieldDelegate *self, WMNotification *notif)
{
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	(void)self;
	if (movement == WMReturnTextMovement)
		encPick();
	else if (movement == WMEscapeTextMovement)
		encClose();
}

static WMTextFieldDelegate encDelegate = { NULL, NULL, encChanged, encEnded, NULL, NULL };

/* Up, Down, Page Up and Page Down in Find: through the list */
static void encKey(WMEvent *e, void *data)
{
	int row, page = 8;

	(void)data;
	if (e->type != KeyPress || ep.list == NULL || ep.n == 0)
		return;	/* (closed by Return, before this handler) */
	row = WMGetListSelectedItemRow(ep.list);
	switch (e->keysym) {
	case WK_Up:
		row = row > 0 ? row - 1 : ep.n - 1;
		break;
	case WK_Down:
		row = row + 1 < ep.n ? row + 1 : 0;
		break;
	case WK_Page_Up:
		row = row > page ? row - page : 0;
		break;
	case WK_Page_Down:
		row = row + page < ep.n ? row + page : ep.n - 1;
		break;
	default:
		return;
	}
	WMSelectListItem(ep.list, row);
	if (row < WMGetListPosition(ep.list) || row >= WMGetListPosition(ep.list) + page)
		WMSetListPosition(ep.list, row > 3 ? row - 3 : 0);
}

static void encDouble(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	encPick();
}

static void encButton(WMWidget *w, void *data)
{
	(void)w;
	if ((int)(intptr_t)data)
		encPick();
	else
		encClose();
}

static void encClosed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	encClose();
}

/* the list of the encodings, for Reopen (ENC_REOPEN) or Convert */
static void encOpen(int kind)
{
	WMBox *box, *row, *buttons;
	WMLabel *label;
	WMButton *b;
	int cw, ch;

	encClose();
	if (docs == 0)
		return;
	ep.kind = kind;
	ep.panel = WMCreatePanelForWindow(win, "encoding");
	WMSetWindowTitle(ep.panel, kind == ENC_REOPEN ? _("Reopen with Encoding…") : _("Convert to Encoding…"));
	WMSetWindowCloseAction(ep.panel, encClosed, NULL);
	box = WMCreateColumnBox(ep.panel);
	WMSetBoxBorderWidth(box, WMDefaultSpacing);
	WMSetBoxSpacing(box, WMDefaultSpacing);
	WMSetWindowLayout(ep.panel, box);
	{	/* the header of a panel: its icon and its title, as an alert has them */
		WMBox *head = WMCreateRowBox(box);
		WMLabel *icon = WMCreateLabel(head), *title = WMCreateLabel(head);
		/* wmedit's own: a page, a letter of one script and of another, arrows between */
		WMPixmap *pix = icons_own("dialogs/encoding", WMPanelIconSize);
		WMFont *bold = WMBoldSystemFontOfSize(scr, WMPanelTitlePixels);

		WMSetBoxSpacing(head, WMLargeSpacing);
		WMSetLabelImagePosition(icon, WIPImageOnly);
		if (pix) {
			WMSetLabelImage(icon, pix);
			WMReleasePixmap(pix);
		} else {
			WMSetLabelImage(icon, WMGetApplicationIconPixmap(scr));
		}
		WMSetWidgetPreferredSize(icon, WMPanelIconSize, WMPanelIconSize);
		WMAddBoxWidget(head, icon, False, False);
		WMSetLabelText(title, kind == ENC_REOPEN ? _("Reopen with Encoding…") : _("Convert to Encoding…"));
		WMSetLabelTextAlignment(title, WALeft);
		if (bold) {
			WMSetLabelFont(title, bold);
			WMReleaseFont(bold);
		}
		WMAddBoxWidget(head, title, True, False);
		WMAddBoxWidget(box, head, False, True);
		WMMapSubwidgets(head);
	}
	row = WMCreateRowBox(box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	WMAddBoxWidget(box, row, False, True);
	label = WMCreateLabel(row);
	WMSetLabelText(label, _("Find:"));
	WMAddBoxWidget(row, label, False, False);
	ep.find = WMCreateTextField(row);
	WMSetTextFieldDelegate(ep.find, &encDelegate);
	WMCreateEventHandler(WMWidgetView(ep.find), KeyPressMask, encKey, NULL);
	WMAddBoxWidget(row, ep.find, True, True);
	WMMapSubwidgets(row);
	ep.list = WMCreateList(box);
	WMSetListDoubleAction(ep.list, encDouble, NULL);
	WMAddBoxWidget(box, ep.list, True, True);
	buttons = WMCreateRowBox(box);
	WMSetBoxSpacing(buttons, WMDefaultSpacing);
	WMAddBoxWidget(box, buttons, False, True);
	WMAddBoxSpace(buttons, 0, True);
	b = WMCreateButton(buttons, WBTMomentaryPush);
	WMSetButtonText(b, _("Cancel"));
	WMSetButtonAction(b, encButton, (void *)0);
	WMSetButtonKeyEquivalent(b, WK_Escape, 0);
	WMAddBoxWidget(buttons, b, False, False);
	b = WMCreateButton(buttons, WBTMomentaryPush);
	WMSetButtonText(b, kind == ENC_REOPEN ? _("Reopen") : _("Convert"));
	WMSetButtonAction(b, encButton, (void *)1);
	WMAddBoxWidget(buttons, b, False, False);
	WMMapSubwidgets(buttons);
	WMMapSubwidgets(box);
	WMMapWidget(box);
	encFill();
	EVCellSize(editor, &cw, &ch);
	WMResizeWidget(ep.panel, (unsigned)(44 * cw), (unsigned)(22 * ch));
	WMRealizeWidget(ep.panel);
	WMMapWidget(ep.panel);
	WMSetFocusToWidget(ep.find);
}

static void encChosen(void *self, void *data)
{
	(void)self;
	encOpen((int)(intptr_t)data);
}

/* as it opens: Reopen only for a file saved, with no changes */
static void encMenuFill(WMMenu *m, void *data)
{
	(void)data;
	WMSetMenuItemEnabled(WMGetMenuItemAt(m, 0), docs && D->path && !buf_dirty(B));
}

void ask_encoding(void)
{
	WMWidget *button = statusbar_widget(SB_ENCODING);
	WMView *v;
	WMPoint at;

	if (docs == 0)
		return;
	if (D->path == NULL || button == NULL) {	/* untitled: nothing to read again */
		encOpen(ENC_CONVERT);
		return;
	}
	if (encMenu == NULL) {
		encMenu = WMCreateMenu(scr, NULL);
		WMAddMenuItem(encMenu, _("Reopen with Encoding…"), encChosen, (void *)(intptr_t)ENC_REOPEN);
		WMAddMenuItem(encMenu, _("Convert to Encoding…"), encChosen, (void *)(intptr_t)ENC_CONVERT);
		WMSetMenuFillAction(encMenu, encMenuFill, NULL);
	}
	v = WMWidgetView(button);
	at = WMGetViewScreenPosition(v);
	WMPopUpMenuAbove(encMenu, v, at.x, at.y);	/* over the button, at any zoom */
}

/* the parts asking now, for the tests: the list of the encodings, its
 * Find:, the menu over the status bar (NULL: none shown) */
WMList *dialogs_choice(void)
{
	return ep.list;
}

WMTextField *dialogs_encoding_find(void)
{
	return ep.find;
}

WMMenu *dialogs_encoding_menu(void)
{
	return encMenu;
}

/* Go to File: the open documents, in the quick open docked over the
 * editor (finder.c) */
void ask_gotofile(void)
{
	finder_show(FINDER_DOCS);
}
