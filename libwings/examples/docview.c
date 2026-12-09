/*
 * docview.c -- a viewer and editor of documents written with libwings
 *
 * Opens any document the engine reads (WDocument.h) and shows it in a
 * WMDocumentView (WDocumentView.h): its pages one under the other,
 * scrolled as one, text to select and find, links to follow, and the
 * file opened again when it changes on disk. Nothing here knows a
 * format: a format the library gains is read, edited and written by this
 * program without a change. What a format cannot do
 * (WMDocumentFormatCapabilities) is greyed out. The column at the left
 * is the document's outline, or its pages when it has none.
 *
 *   PageUp PageDown Space     a screen up or down        Home End       first or last page
 *   Left Right                the page before or after    + - 0          zoom in, out, 100%
 *   w  p                      fit the width, fit a whole page in the window
 *   r  Shift+R                turn every page clockwise, anticlockwise
 *   Ctrl+Z  Ctrl+Shift+Z (Ctrl+Y)  undo, redo           Delete         remove the page
 *   Ctrl+F find   F3 Shift+F3 the next or last match      Ctrl+C         copy the text selected
 *   Ctrl+O open   Ctrl+S save   Ctrl+Shift+S save as   Ctrl+N new
 *
 *   docview [FILE]                     on Wayland
 *   docview -snapshot PNG FILE         the window, rendered to a PNG without a display
 *   docview -info FILE                 its format, pages, outline and metadata, on the standard output
 *   docview -convert FILE OUT          FILE saved as OUT, in the format of OUT's extension
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDocument.h>
#include <WINGs/WEngines.h>
#include <WINGs/WDocumentView.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_NAME "Document Viewer"
#define WINDOW_WIDTH 900	/* the first size; the window is resizable and never smaller than its content */
#define WINDOW_HEIGHT 680
#define SIDE_LIST_WIDTH 160	/* the column of the outline, or of page numbers */
#define TOOL_GAP 12		/* between groups of the tool bar */
#define FIND_FIELD_WIDTH 160
#define ZOOM_STEP 1.25		/* each zoom in or out, as the steps of web browsers */
#define OUTLINE_INDENT "    "	/* before an entry of the outline, once for each level under the top */

/* the program's state */
static struct {
	WMScreen *screen;
	WMWindow *window;
	WMList *sideList;
	Bool sideIsOutline;	/* the side list holds the outline's entries, not page numbers */
	WMDocumentView *view;
	WMTextField *findField;
	WMLabel *status;
	WMPopUpButton *newFormat;
	WMButton *saveButton, *saveAsButton, *insertButton, *removeButton, *upButton, *downButton;
	WMButton *propertiesButton, *fitWidthButton, *fitPageButton;
	WMButton *undoButton, *redoButton, *turnLeftButton, *turnRightButton;
	char *notice;		/* said in the status line until the next change: a search without a match */

	const WMDocumentFormat *newFormats[64];	/* the formats that can write, as the pop-up lists them */
	int newFormatCount;
	WMEventHook *nextHook;
} app;

static void showStatus(void);

/* the document shown (the view owns it) */
static WMDocument *document(void)
{
	return app.view ? WMGetDocumentViewDocument(app.view) : NULL;
}

static int pageCount(void)
{
	return document() ? WMDocumentPageCount(document()) : 0;
}

static int currentPage(void)
{
	return WMGetDocumentViewPage(app.view);
}

/* ------------------------------------------------------------------ */
/* Messages                                                           */
/* ------------------------------------------------------------------ */

static void tellError(const char *what, WMDocumentStatus status)
{
	char *message = wstrprintf("%s\n\n%s.", what, _(WMDocumentStatusString(status)));

	if (app.window)
		WMRunAlertPanel(app.screen, app.window, APP_NAME, message, "OK", NULL, NULL);
	else
		fprintf(stderr, "%s\n", message);
	wfree(message);
}

static void setNotice(const char *notice)
{
	wfree(app.notice);
	app.notice = notice ? wstrdup(notice) : NULL;
	showStatus();
}

static char *baseName(const char *path)
{
	const char *slash = strrchr(path, '/');

	return wstrdup(slash ? slash + 1 : path);
}

/* ------------------------------------------------------------------ */
/* What the window shows                                              */
/* ------------------------------------------------------------------ */

/* the row of the side list for the page in sight: the page's own, or the last entry of the outline before it */
static int sideRowOfPage(int page)
{
	WMDocumentOutlineItem item;
	int row = -1;

	if (!app.sideIsOutline)
		return page;
	for (int i = 0; WMGetDocumentOutlineItem(document(), i, &item); i++)
		if (item.page <= page)
			row = i;
	return row;
}

static void showStatus(void)
{
	WMDocument *doc = document();
	char *text, *title, *name = doc && WMGetDocumentPath(doc) ? baseName(WMGetDocumentPath(doc)) : wstrdup("Untitled");
	const char *modified = doc && WMIsDocumentModified(doc) ? " (modified)" : "";
	int row;

	if (doc == NULL) {
		text = wstrdup("Open a document, or make a new one");
		title = wstrdup(APP_NAME);
	} else {
		WMDocumentViewFit fit = WMGetDocumentViewFit(app.view);

		text = wstrprintf("%s%s    %s    page %d of %d    %d%%%s%s%s", name, modified,
				  _(WMDocumentFormatDescription(WMGetDocumentFormat(doc))),
				  pageCount() ? currentPage() + 1 : 0, pageCount(),
				  (int)(WMGetDocumentViewZoom(app.view) * 100 + 0.5),
				  fit == WMDocumentViewFitWidth ? " (width)" : fit == WMDocumentViewFitPage ? " (page)" : "",
				  app.notice ? "    " : "", app.notice ? app.notice : "");
		title = wstrprintf("%s%s — %s", name, modified, APP_NAME);
	}
	WMSetLabelText(app.status, text);
	WMSetWindowTitle(app.window, title);
	WMSetButtonSelected(app.fitWidthButton, WMGetDocumentViewFit(app.view) == WMDocumentViewFitWidth);
	WMSetButtonSelected(app.fitPageButton, WMGetDocumentViewFit(app.view) == WMDocumentViewFitPage);
	row = pageCount() ? sideRowOfPage(currentPage()) : -1;
	if (row >= 0 && WMGetListSelectedItemRow(app.sideList) != row)
		WMSelectListItem(app.sideList, row);
	wfree(text);
	wfree(title);
	wfree(name);
}

/* a button of the history: enabled when there is something to take back or make again, its balloon saying what */
static void historyButton(WMButton *button, const char *verb, const char *what)
{
	char *balloon = what ? wstrprintf("%s %s", verb, what) : NULL;

	WMSetButtonEnabled(button, what != NULL);
	WMSetBalloonTextForView(balloon, WMWidgetView(button));
	wfree(balloon);
}

/* the buttons of what the document's format can do, and of what its history holds */
static void enableActions(void)
{
	WMDocument *doc = document();
	unsigned can = doc ? WMDocumentFormatCapabilities(WMGetDocumentFormat(doc)) : 0;

	historyButton(app.undoButton, "Undo", doc ? _(WMDocumentUndoName(doc)) : NULL);
	historyButton(app.redoButton, "Redo", doc ? _(WMDocumentRedoName(doc)) : NULL);
	WMSetButtonEnabled(app.turnLeftButton, (can & WMDocumentCanEditPages) && pageCount() > 0);
	WMSetButtonEnabled(app.turnRightButton, (can & WMDocumentCanEditPages) && pageCount() > 0);
	WMSetButtonEnabled(app.saveButton, (can & WMDocumentCanWrite) != 0);
	WMSetButtonEnabled(app.saveAsButton, doc != NULL);
	WMSetButtonEnabled(app.insertButton, (can & WMDocumentCanEditPages) != 0);
	WMSetButtonEnabled(app.removeButton, (can & WMDocumentCanEditPages) && pageCount() > 0);
	WMSetButtonEnabled(app.upButton, (can & WMDocumentCanEditPages) && pageCount() > 1);
	WMSetButtonEnabled(app.downButton, (can & WMDocumentCanEditPages) && pageCount() > 1);
	WMSetButtonEnabled(app.propertiesButton, doc != NULL);
}

/* the side list: the outline's entries, indented by level, or the page numbers */
static void fillSideList(void)
{
	WMDocument *doc = document();
	WMDocumentOutlineItem item;

	WMClearList(app.sideList);
	app.sideIsOutline = doc && WMDocumentOutlineCount(doc) > 0;
	if (app.sideIsOutline) {
		for (int i = 0; WMGetDocumentOutlineItem(doc, i, &item); i++) {
			char *row = wstrdup("");

			for (int level = 0; level < item.level; level++)
				row = wstrappend(row, OUTLINE_INDENT);
			row = wstrappend(row, item.title);
			WMAddListItem(app.sideList, row);
			wfree(row);
		}
	} else {
		for (int i = 0; i < pageCount(); i++) {
			char *row = wstrprintf("%d", i + 1);

			WMAddListItem(app.sideList, row);
			wfree(row);
		}
	}
}

/* everything about the document shown again, after it changed or another took its place */
static void refresh(void)
{
	fillSideList();
	enableActions();
	showStatus();
}

/* the document was edited: the view reads its pages again and shows the page showAt */
static void documentChanged(int showAt)
{
	WMDocumentViewDocumentChanged(app.view);
	WMShowDocumentViewPage(app.view, showAt);
	refresh();
}

/* ------------------------------------------------------------------ */
/* Opening, creating, saving                                          */
/* ------------------------------------------------------------------ */

/* the document's changes saved or let go, as the person answers; False: cancelled */
static Bool saveSaveChanges(void);

static void setDocument(WMDocument *doc)
{
	WMSetDocumentViewDocument(app.view, doc);
	setNotice(NULL);
	refresh();
}

static void openFile(const char *path)
{
	WMDocumentStatus status;
	WMDocument *doc;

	if (!saveSaveChanges())
		return;
	doc = WMOpenDocument(path, WMSextantPlatform(), &status);
	if (doc == NULL) {
		char *what = wstrprintf("%s cannot be opened.", path);

		tellError(what, status);
		wfree(what);
		return;
	}
	setDocument(doc);
}

static char *chooseFile(Bool saving, const char *title)
{
	WMFilePanel *panel = saving ? (WMFilePanel *)WMGetSavePanel(app.screen) : (WMFilePanel *)WMGetOpenPanel(app.screen);
	const char *path = document() ? WMGetDocumentPath(document()) : NULL;
	char *folder = NULL, *slash, *name = NULL;

	if (path) {
		folder = wstrdup(path);
		if ((slash = strrchr(folder, '/')) != NULL)
			*slash = 0;
		name = baseName(path);
	}
	WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	if (!WMRunModalFilePanelForDirectory(panel, app.window, folder ? folder : ".", saving ? name : NULL, NULL)) {
		wfree(folder);
		wfree(name);
		return NULL;
	}
	wfree(folder);
	wfree(name);
	return WMGetFilePanelFileName(panel);
}

/* the extensions of the formats that can write, for a message */
static char *writableExtensions(void)
{
	char *list = wstrdup(""), *joined;

	for (int i = 0; i < app.newFormatCount; i++) {
		joined = wstrprintf("%s%s.%s (%s)", list, i ? ", " : "",
				    WMDocumentFormatExtensions(app.newFormats[i])[0],
				    _(WMDocumentFormatDescription(app.newFormats[i])));
		wfree(list);
		list = joined;
	}
	return list;
}

static Bool saveTo(const char *path)
{
	const WMDocumentFormat *format = WMDocumentFormatForFileName(path);
	WMDocumentStatus status;

	if (format == NULL || !(WMDocumentFormatCapabilities(format) & WMDocumentCanWrite)) {
		char *extensions = writableExtensions(), *message = wstrprintf(
			"The name of the file says in which format it is saved. Give it one of these extensions:\n\n%s",
			extensions);

		WMRunAlertPanel(app.screen, app.window, APP_NAME, message, "OK", NULL, NULL);
		wfree(message);
		wfree(extensions);
		return False;
	}
	status = WMSaveDocument(document(), path, format);
	if (status != WMDocumentOK) {
		char *what = wstrprintf("The document cannot be saved as %s.", path);

		tellError(what, status);
		wfree(what);
		return False;
	}
	if (format != WMGetDocumentFormat(document())) {
		/* converted: what the window shows is the new file */
		int page = currentPage();
		WMDocument *saved = WMOpenDocument(path, WMSextantPlatform(), &status);

		if (saved) {
			setDocument(saved);
			WMShowDocumentViewPage(app.view, page);
		}
	} else {
		/* its own file written: the view takes it as read, not as a change to open again */
		WMDocumentViewDocumentChanged(app.view);
	}
	showStatus();
	return True;
}

static Bool saveAs(void)
{
	char *path = chooseFile(True, "Save As");
	Bool saved = path && *path && saveTo(path);

	wfree(path);
	return saved;
}

static Bool save(void)
{
	WMDocument *doc = document();

	if (doc == NULL)
		return False;
	if (WMGetDocumentPath(doc) == NULL || !(WMDocumentFormatCapabilities(WMGetDocumentFormat(doc)) & WMDocumentCanWrite))
		return saveAs();
	return saveTo(WMGetDocumentPath(doc));
}

static Bool saveSaveChanges(void)
{
	int answer;

	if (document() == NULL || !WMIsDocumentModified(document()) || app.window == NULL)
		return True;
	answer = WMRunAlertPanel(app.screen, app.window, APP_NAME, "The document has changes that are not saved.",
				 "Save", "Don't Save", "Cancel");
	if (answer == WAPRDefault)
		return save();
	return answer == WAPRAlternate;
}

static void newDocument(void)
{
	int chosen = WMGetPopUpButtonSelectedItem(app.newFormat);
	WMDocumentStatus status;
	WMDocument *doc;

	if (chosen < 0 || chosen >= app.newFormatCount || !saveSaveChanges())
		return;
	doc = WMCreateDocument(app.newFormats[chosen], WMSextantPlatform(), &status);
	if (doc == NULL) {
		tellError("A new document cannot be made.", status);
		return;
	}
	setDocument(doc);
}

/* ------------------------------------------------------------------ */
/* Editing                                                            */
/* ------------------------------------------------------------------ */

static void insertImages(void)
{
	WMOpenPanel *panel = WMGetOpenPanel(app.screen);
	int at = pageCount() ? currentPage() + 1 : 0, first = at;
	WMArray *names;

	WMSetFilePanelAllowsMultipleSelection(panel, True);
	WMSetWindowTitle(WMGetFilePanelWindow(panel), "Insert Pictures as Pages");
	if (!WMRunModalFilePanelForDirectory(panel, app.window, ".", NULL, NULL)) {
		WMSetFilePanelAllowsMultipleSelection(panel, False);
		return;
	}
	WMSetFilePanelAllowsMultipleSelection(panel, False);
	names = WMGetFilePanelFileNames(panel);
	for (int i = 0; names && i < WMGetArrayItemCount(names); i++) {
		const char *name = WMGetFromArray(names, i);
		WMDocumentStatus status = WMInsertDocumentImageFile(document(), at, name);

		if (status == WMDocumentOK) {
			at++;
		} else {
			char *what = wstrprintf("%s cannot be made a page.", name);

			tellError(what, status);
			wfree(what);
		}
	}
	if (names)
		WMFreeArray(names);
	documentChanged(first);
}

static void removePage(void)
{
	int page = currentPage();
	WMDocumentStatus status = WMRemoveDocumentPage(document(), page);

	if (status != WMDocumentOK)
		tellError("The page cannot be removed.", status);
	documentChanged(page);
}

static void movePage(int by)
{
	int page = currentPage(), to = page + by;
	WMDocumentStatus status;

	if (to < 0 || to >= pageCount())
		return;
	status = WMMoveDocumentPage(document(), page, to);
	if (status != WMDocumentOK)
		tellError("The page cannot be moved.", status);
	documentChanged(to);
}

/* every page turned a quarter, clockwise (1) or anticlockwise (-1): they still read one after the other */
static void turnPages(int quarterTurns)
{
	int page = currentPage();
	WMDocumentStatus status = WMRotateDocument(document(), quarterTurns);

	if (status != WMDocumentOK)
		tellError("The pages cannot be turned.", status);
	documentChanged(page);
}

/* the last edit taken back (or the last undone made again), the page in sight kept where it can be */
static void history(Bool redo)
{
	int page = currentPage();
	WMDocumentStatus status = redo ? WMRedoDocument(document()) : WMUndoDocument(document());

	if (status != WMDocumentOK)
		tellError(redo ? "The edit cannot be made again." : "The edit cannot be undone.", status);
	documentChanged(WMIN(page, pageCount() - 1));
}

/* the properties window: one field per metadata the format keeps */
static int propertiesAnswer;

static void propertiesButton(WMWidget *w, void *data)
{
	(void)w;
	propertiesAnswer = data != NULL;
	WMBreakModalLoop(app.screen);
}

static void editProperties(void)
{
	WMDocument *doc = document();
	const WMDocumentFormat *format = WMGetDocumentFormat(doc);
	Bool editable = (WMDocumentFormatCapabilities(format) & WMDocumentCanEditMetadata) != 0;
	WMWindow *panel = WMCreatePanelForWindow(app.window, "properties");
	WMBox *content = WMCreateWindowBox(panel), *row;
	WMTextField *fields[WMDocumentFieldCount];
	WMLabel *labels[WMDocumentFieldCount];
	WMButton *cancel, *ok;
	unsigned labelWidth = 0;
	int field;

	WMSetWindowTitle(panel, "Properties");
	for (field = 0; field < WMDocumentFieldCount; field++) {
		const char *value;

		fields[field] = NULL;
		labels[field] = NULL;
		if (!WMDocumentFormatHasField(format, (WMDocumentField)field))
			continue;
		row = WMCreateRowBox(content);
		labels[field] = WMCreateLabel(row);
		WMSetLabelText(labels[field], _(WMDocumentFieldLabel((WMDocumentField)field)));
		WMSetLabelTextAlignment(labels[field], WARight);
		WMAddBoxWidget(row, labels[field], False, False);
		fields[field] = WMCreateTextField(row);
		value = WMGetDocumentMetadata(doc, (WMDocumentField)field);
		WMSetTextFieldText(fields[field], value ? value : "");
		WMSetTextFieldEditable(fields[field], editable);
		WMAddBoxWidget(row, fields[field], True, True);
		WMAddBoxWidget(content, row, False, True);
		labelWidth = WMAX(labelWidth, WMGetWidgetPreferredSize(labels[field]).width);
	}
	for (field = 0; field < WMDocumentFieldCount; field++)
		if (labels[field])
			WMSetWidgetPreferredSize(labels[field], labelWidth, 0);

	WMAddBoxSpace(content, 0, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(cancel, editable ? "Cancel" : "Close");
	WMSetButtonAction(cancel, propertiesButton, NULL);
	WMAddBoxWidget(row, cancel, False, False);
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ok, "Apply");
	WMSetButtonImage(ok, WMGetSystemPixmap(app.screen, WSIReturnArrow));
	WMSetButtonImagePosition(ok, WIPRight);
	WMSetButtonImageDefault(ok);
	WMSetButtonAction(ok, propertiesButton, &app);
	if (editable)
		WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);

	WMRealizeWidget(panel);
	WMMapSubwidgets(panel);
	WMMapWidget(panel);
	propertiesAnswer = 0;
	WMRunModalLoop(app.screen, WMWidgetView(panel));

	for (field = 0; propertiesAnswer && field < WMDocumentFieldCount; field++) {
		char *value;
		WMDocumentStatus status;

		if (fields[field] == NULL)
			continue;
		value = WMGetTextFieldText(fields[field]);
		status = WMSetDocumentMetadata(doc, (WMDocumentField)field, value);
		if (status != WMDocumentOK) {
			char *what = wstrprintf("%s: \"%s\" cannot be kept.",
						_(WMDocumentFieldLabel((WMDocumentField)field)), value);

			tellError(what, status);
			wfree(what);
		}
		wfree(value);
	}
	WMUnmapWidget(panel);
	WMDestroyWidget(panel);
	enableActions();
	showStatus();
}

/* ------------------------------------------------------------------ */
/* Find                                                               */
/* ------------------------------------------------------------------ */

/* the next match of the find field's text (the last one before, backwards), case ignored */
static void find(Bool backwards)
{
	char *needle = WMGetTextFieldText(app.findField), *notice;

	if (needle == NULL || *needle == 0) {
		WMClearDocumentViewFind(app.view);
		setNotice(NULL);
	} else if (WMFindInDocumentView(app.view, needle,
					WMDocumentFindIgnoreCase | (backwards ? WMDocumentFindBackwards : 0))) {
		setNotice(NULL);
	} else {
		notice = wstrprintf("\"%s\" not found", needle);
		setNotice(notice);
		wfree(notice);
	}
	wfree(needle);
}

/* Enter in the find field: the next match */
static void findFieldEnded(void *self, WMNotification *notification)
{
	(void)self;
	if ((intptr_t)WMGetNotificationClientData(notification) == WMReturnTextMovement)
		find(False);
}

/* ------------------------------------------------------------------ */
/* What the view tells                                                */
/* ------------------------------------------------------------------ */

/* the file changed on disk while the document has changes of its own: the person says which is kept */
static void fileChangedOnDisk(void)
{
	const char *path = WMGetDocumentPath(document());
	WMDocument *fresh;
	WMDocumentStatus status;

	if (WMRunAlertPanel(app.screen, app.window, APP_NAME,
			    "The file changed on disk. Open it again and lose the changes made here?",
			    "Keep My Changes", "Open Again", NULL) != WAPRAlternate)
		return;
	fresh = WMOpenDocument(path, WMSextantPlatform(), &status);
	if (fresh == NULL) {
		tellError("The file cannot be opened again.", status);
		return;
	}
	{
		int page = currentPage();

		setDocument(fresh);
		WMShowDocumentViewPage(app.view, page);
	}
}

static void viewChanged(WMDocumentView *view, WMDocumentViewEvent event, void *data)
{
	(void)view;
	(void)data;
	switch (event) {
	case WMDocumentViewReloaded:
		refresh();
		break;
	case WMDocumentViewFileChanged:
		fileChangedOnDisk();
		break;
	default:
		showStatus();
		break;
	}
}

static void linkClicked(WMDocumentView *view, const char *uri, void *data)
{
	(void)view;
	(void)data;
	WMOpenURI(app.screen, app.window, uri);
}

/* ------------------------------------------------------------------ */
/* Input                                                              */
/* ------------------------------------------------------------------ */

typedef enum {
	ActionNew, ActionOpen, ActionSave, ActionSaveAs, ActionUndo, ActionRedo, ActionPrevious, ActionNext,
	ActionFitWidth, ActionFitPage, ActionZoomOut, ActionActualSize, ActionZoomIn, ActionTurnLeft, ActionTurnRight,
	ActionInsert, ActionRemove, ActionUp, ActionDown, ActionProperties, ActionFindPrevious, ActionFindNext
} Action;

/* a fit chosen again lets it go: the zoom stays as it is */
static void toggleFit(WMDocumentViewFit fit)
{
	if (WMGetDocumentViewFit(app.view) == fit)
		WMSetDocumentViewZoom(app.view, WMGetDocumentViewZoom(app.view));
	else
		WMSetDocumentViewFit(app.view, fit);
}

static void perform(Action action)
{
	char *path;

	switch (action) {
	case ActionNew:
		newDocument();
		break;
	case ActionOpen:
		if ((path = chooseFile(False, "Open Document")) != NULL && *path)
			openFile(path);
		wfree(path);
		break;
	case ActionSave:
		save();
		break;
	case ActionSaveAs:
		if (document())
			saveAs();
		break;
	case ActionPrevious:
		WMShowDocumentViewPage(app.view, currentPage() - 1);
		break;
	case ActionNext:
		WMShowDocumentViewPage(app.view, currentPage() + 1);
		break;
	case ActionUndo:
		if (document() && WMCanUndoDocument(document()))
			history(False);
		break;
	case ActionRedo:
		if (document() && WMCanRedoDocument(document()))
			history(True);
		break;
	case ActionFitWidth:
		toggleFit(WMDocumentViewFitWidth);
		break;
	case ActionFitPage:
		toggleFit(WMDocumentViewFitPage);
		break;
	case ActionTurnLeft:
		if (document() && pageCount())
			turnPages(-1);
		break;
	case ActionTurnRight:
		if (document() && pageCount())
			turnPages(1);
		break;
	case ActionZoomOut:
		WMSetDocumentViewZoom(app.view, WMGetDocumentViewZoom(app.view) / ZOOM_STEP);
		break;
	case ActionActualSize:
		WMSetDocumentViewZoom(app.view, 1.0);
		break;
	case ActionZoomIn:
		WMSetDocumentViewZoom(app.view, WMGetDocumentViewZoom(app.view) * ZOOM_STEP);
		break;
	case ActionInsert:
		if (document())
			insertImages();
		break;
	case ActionRemove:
		if (document() && pageCount())
			removePage();
		break;
	case ActionUp:
		if (document())
			movePage(-1);
		break;
	case ActionDown:
		if (document())
			movePage(1);
		break;
	case ActionProperties:
		if (document())
			editProperties();
		break;
	case ActionFindPrevious:
		find(True);
		break;
	case ActionFindNext:
		find(False);
		break;
	}
	showStatus();
}

static void buttonPushed(WMWidget *w, void *data)
{
	(void)w;
	perform((Action)(intptr_t)data);
}

/* a row of the side list chosen: its entry of the outline, or its page */
static void sideRowChosen(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow((WMList *)w);
	WMDocumentOutlineItem item;

	(void)data;
	if (row < 0 || row == sideRowOfPage(currentPage()))
		return;
	if (app.sideIsOutline && WMGetDocumentOutlineItem(document(), row, &item))
		WMShowDocumentViewPoint(app.view, item.page, item.x, item.y);
	else if (!app.sideIsOutline)
		WMShowDocumentViewPage(app.view, row);
}

static void copySelection(void)
{
	char *text = WMGetDocumentViewSelection(app.view);

	if (text) {
		WMSetSelectionText(WMWidgetView(app.view), WMSelectionClipboard, text);
		wfree(text);
	}
}

/* the keys of the viewer, before the widgets see them; the find field keeps the ones it types */
static int keyHook(WMEvent *ev)
{
	Bool control = (ev->state & ControlMask) != 0, shift = (ev->state & ShiftMask) != 0;
	Bool finding = WMGetFocusedView(app.window) == WMWidgetView(app.findField);

	if (ev->type != KeyPress || ev->window != WMWidgetView(app.window))
		return app.nextHook ? app.nextHook(ev) : 0;
	if (ev->keysym == WK_F3) {
		perform(shift ? ActionFindPrevious : ActionFindNext);
		return 1;
	}
	if (finding) {
		if (ev->keysym == WK_Escape) {
			WMSetFocusToWidget(app.view);
			return 1;
		}
		return app.nextHook ? app.nextHook(ev) : 0;
	}
	if (control) {
		/* the keysym of a Latin-1 letter is its code (X11 keysyms, appendix A) */
		switch (ev->keysym) {
		case 'o':
			perform(ActionOpen);
			return 1;
		case 's':
		case 'S':
			perform(shift ? ActionSaveAs : ActionSave);
			return 1;
		case 'n':
			perform(ActionNew);
			return 1;
		case 'z':
		case 'Z':
			perform(shift ? ActionRedo : ActionUndo);
			return 1;
		case 'y':
			perform(ActionRedo);
			return 1;
		case 'f':
			WMSetFocusToWidget(app.findField);
			return 1;
		case 'c':
			copySelection();
			return 1;
		}
	} else if (!(ev->state & (Mod1Mask | Mod4Mask))) {
		switch (ev->keysym) {
		case WK_Page_Down:
		case WK_space:
			WMScrollDocumentViewScreens(app.view, 1);
			return 1;
		case WK_Page_Up:
			WMScrollDocumentViewScreens(app.view, -1);
			return 1;
		case WK_Home:
			WMShowDocumentViewPage(app.view, 0);
			return 1;
		case WK_End:
			WMShowDocumentViewPage(app.view, pageCount() - 1);
			return 1;
		case WK_Left:
			perform(ActionPrevious);
			return 1;
		case WK_Right:
			perform(ActionNext);
			return 1;
		case WK_Delete:
			perform(ActionRemove);
			return 1;
		}
		if (strcmp(ev->text, "+") == 0 || strcmp(ev->text, "=") == 0) {
			perform(ActionZoomIn);
			return 1;
		}
		if (strcmp(ev->text, "-") == 0) {
			perform(ActionZoomOut);
			return 1;
		}
		if (strcmp(ev->text, "0") == 0) {
			perform(ActionActualSize);
			return 1;
		}
		if (strcmp(ev->text, "w") == 0) {
			perform(ActionFitWidth);
			return 1;
		}
		if (strcmp(ev->text, "p") == 0) {
			perform(ActionFitPage);
			return 1;
		}
		if (strcmp(ev->text, "r") == 0 || strcmp(ev->text, "R") == 0) {
			perform(shift ? ActionTurnLeft : ActionTurnRight);
			return 1;
		}
	}
	return app.nextHook ? app.nextHook(ev) : 0;
}

/* ------------------------------------------------------------------ */
/* The window                                                         */
/* ------------------------------------------------------------------ */

/* a button of the tool bar */
static WMButton *toolButton(WMBox *bar, WMButtonType type, const char *label, Action action)
{
	WMButton *b = WMCreateButton(bar, type);

	WMSetButtonText(b, label);
	WMSetButtonAction(b, buttonPushed, (void *)(intptr_t)action);
	WMAddBoxWidget(bar, b, False, False);
	return b;
}

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (!saveSaveChanges())
		return;
	exit(0);
}

static void buildWindow(void)
{
	WMBox *content, *bar, *body;

	app.window = WMCreateWindow(app.screen, "docview");
	WMSetWindowCloseAction(app.window, quit, NULL);
	content = WMCreateWindowBox(app.window);

	/* two rows: the document (file, history, its pages), then the view (place, zoom, search) */
	bar = WMCreateRowBox(content);
	app.newFormat = WMCreatePopUpButton(bar);
	for (int i = 0; i < WMDocumentFormatCount() && app.newFormatCount < (int)(sizeof(app.newFormats) /
										    sizeof(app.newFormats[0])); i++) {
		const WMDocumentFormat *f = WMDocumentFormatAt(i);

		if (WMDocumentFormatCapabilities(f) & WMDocumentCanWrite) {
			app.newFormats[app.newFormatCount++] = f;
			WMAddPopUpButtonItem(app.newFormat, _(WMDocumentFormatDescription(f)));
		}
	}
	WMSetPopUpButtonSelectedItem(app.newFormat, 0);
	WMAddBoxWidget(bar, app.newFormat, False, False);
	toolButton(bar, WBTMomentaryPush, "New", ActionNew);
	toolButton(bar, WBTMomentaryPush, "Open...", ActionOpen);
	app.saveButton = toolButton(bar, WBTMomentaryPush, "Save", ActionSave);
	app.saveAsButton = toolButton(bar, WBTMomentaryPush, "Save As...", ActionSaveAs);
	WMAddBoxSpace(bar, TOOL_GAP, False);
	app.undoButton = toolButton(bar, WBTMomentaryPush, "Undo", ActionUndo);
	app.redoButton = toolButton(bar, WBTMomentaryPush, "Redo", ActionRedo);
	WMAddBoxSpace(bar, TOOL_GAP, False);
	app.turnLeftButton = toolButton(bar, WBTMomentaryPush, "\xe2\x86\xba", ActionTurnLeft);
	app.turnRightButton = toolButton(bar, WBTMomentaryPush, "\xe2\x86\xbb", ActionTurnRight);
	WMSetBalloonTextForView("Turn the pages anticlockwise", WMWidgetView(app.turnLeftButton));
	WMSetBalloonTextForView("Turn the pages clockwise", WMWidgetView(app.turnRightButton));
	app.insertButton = toolButton(bar, WBTMomentaryPush, "Insert Pictures...", ActionInsert);
	app.removeButton = toolButton(bar, WBTMomentaryPush, "Remove Page", ActionRemove);
	app.upButton = toolButton(bar, WBTMomentaryPush, "\xe2\x96\xb2", ActionUp);
	app.downButton = toolButton(bar, WBTMomentaryPush, "\xe2\x96\xbc", ActionDown);
	WMSetBalloonTextForView("Move the page up", WMWidgetView(app.upButton));
	WMSetBalloonTextForView("Move the page down", WMWidgetView(app.downButton));
	WMAddBoxSpace(bar, 0, True);
	app.propertiesButton = toolButton(bar, WBTMomentaryPush, "Properties...", ActionProperties);
	WMAddBoxWidget(content, bar, False, True);

	bar = WMCreateRowBox(content);
	WMSetBalloonTextForView("The page before", WMWidgetView(toolButton(bar, WBTMomentaryPush, "\xe2\x97\x80",
									       ActionPrevious)));
	WMSetBalloonTextForView("The page after", WMWidgetView(toolButton(bar, WBTMomentaryPush, "\xe2\x96\xb6",
									      ActionNext)));
	WMAddBoxSpace(bar, TOOL_GAP, False);
	app.fitWidthButton = toolButton(bar, WBTPushOnPushOff, "Width", ActionFitWidth);
	app.fitPageButton = toolButton(bar, WBTPushOnPushOff, "Page", ActionFitPage);
	WMSetBalloonTextForView("Fit the width of the window", WMWidgetView(app.fitWidthButton));
	WMSetBalloonTextForView("Fit a whole page in the window", WMWidgetView(app.fitPageButton));
	toolButton(bar, WBTMomentaryPush, "\xe2\x88\x92", ActionZoomOut);
	toolButton(bar, WBTMomentaryPush, "100%", ActionActualSize);
	toolButton(bar, WBTMomentaryPush, "+", ActionZoomIn);
	WMAddBoxSpace(bar, 0, True);
	app.findField = WMCreateTextField(bar);
	WMSetTextFieldPlaceholder(app.findField, "Find");
	WMSetWidgetPreferredSize(app.findField, FIND_FIELD_WIDTH, 0);
	WMAddNotificationObserver(findFieldEnded, NULL, WMTextDidEndEditingNotification, app.findField);
	WMAddBoxWidget(bar, app.findField, False, False);
	WMSetBalloonTextForView("The match before", WMWidgetView(toolButton(bar, WBTMomentaryPush, "\xe2\x86\x91",
									       ActionFindPrevious)));
	WMSetBalloonTextForView("The match after", WMWidgetView(toolButton(bar, WBTMomentaryPush, "\xe2\x86\x93",
									      ActionFindNext)));
	WMAddBoxWidget(content, bar, False, True);

	body = WMCreateRowBox(content);
	app.sideList = WMCreateList(body);
	WMSetListAction(app.sideList, sideRowChosen, NULL);
	WMSetWidgetPreferredSize(app.sideList, SIDE_LIST_WIDTH, 0);
	WMAddBoxWidget(body, app.sideList, False, True);
	app.view = WMCreateDocumentView(body);
	WMSetDocumentViewAction(app.view, viewChanged, NULL);
	WMSetDocumentViewLinkAction(app.view, linkClicked, NULL);
	WMAddBoxWidget(body, app.view, True, True);
	WMAddBoxWidget(content, body, True, True);

	app.status = WMCreateLabel(content);
	WMSetLabelRelief(app.status, WRSunken);
	WMAddBoxWidget(content, app.status, False, True);
}

static void showWindow(void)
{
	WMRealizeWidget(app.window);
	WMResizeWidget(app.window, WINDOW_WIDTH, WINDOW_HEIGHT);
	WMMapSubwidgets(app.window);
	WMMapWidget(app.window);
	app.nextHook = WMHookEventHandler(keyHook);
}

/* ------------------------------------------------------------------ */
/* Without a window                                                   */
/* ------------------------------------------------------------------ */

static int printInfo(const char *path)
{
	WMDocumentStatus status;
	WMDocument *doc = WMOpenDocument(path, WMSextantPlatform(), &status);
	const WMDocumentFormat *format;
	WMDocumentOutlineItem item;

	if (doc == NULL) {
		fprintf(stderr, "%s: %s\n", path, _(WMDocumentStatusString(status)));
		return 1;
	}
	format = WMGetDocumentFormat(doc);
	printf("format: %s (%s, %s)\npages: %d\n", WMDocumentFormatName(format), _(WMDocumentFormatDescription(format)),
	       WMDocumentFormatMimeType(format), WMDocumentPageCount(doc));
	for (int i = 0; i < WMDocumentFieldCount; i++) {
		const char *value = WMGetDocumentMetadata(doc, (WMDocumentField)i);

		if (value)
			printf("%s: %s\n", _(WMDocumentFieldLabel((WMDocumentField)i)), value);
	}
	for (int i = 0; WMGetDocumentOutlineItem(doc, i, &item); i++)
		printf("outline: %*s%s (page %d)\n", 2 * item.level, "", item.title, item.page + 1);
	for (int i = 0; i < WMDocumentPageCount(doc); i++) {
		WMDocumentSize size;

		if (WMGetDocumentPageSize(doc, i, &size) == WMDocumentOK)
			printf("page %d: %.1f x %.1f pt\n", i + 1, size.width, size.height);
		else
			printf("page %d: cannot be read\n", i + 1);
	}
	WMCloseDocument(doc);
	return 0;
}

static int convert(const char *from, const char *to)
{
	WMDocumentStatus status;
	WMDocument *doc = WMOpenDocument(from, WMSextantPlatform(), &status);
	const WMDocumentFormat *format = WMDocumentFormatForFileName(to);

	if (doc == NULL) {
		fprintf(stderr, "%s: %s\n", from, _(WMDocumentStatusString(status)));
		return 1;
	}
	status = format ? WMSaveDocument(doc, to, format) : WMDocumentErrorFormat;
	WMCloseDocument(doc);
	if (status != WMDocumentOK) {
		fprintf(stderr, "%s: %s\n", to, _(WMDocumentStatusString(status)));
		return 1;
	}
	return 0;
}

static void usage(const char *program)
{
	fprintf(stderr, "usage: %s [FILE]\n       %s -snapshot PNG FILE\n       %s -info FILE\n"
		"       %s -convert FILE OUT\n", program, program, program, program);
}

int main(int argc, char **argv)
{
	const char *snapshot = NULL, *path = NULL;

	WMInitializeApplication("DocView", &argc, argv);
	if (argc == 3 && strcmp(argv[1], "-info") == 0)
		return printInfo(argv[2]);
	if (argc == 4 && strcmp(argv[1], "-convert") == 0)
		return convert(argv[2], argv[3]);
	if (argc == 4 && strcmp(argv[1], "-snapshot") == 0) {
		snapshot = argv[2];
		path = argv[3];
	} else if (argc == 2 && argv[1][0] != '-') {
		path = argv[1];
	} else if (argc != 1) {
		usage(argv[0]);
		return 1;
	}

	app.screen = snapshot ? WMCreateScreen(WMCreateHeadlessBackend(WINDOW_WIDTH, WINDOW_HEIGHT)) : WMOpenScreen(NULL);
	if (app.screen == NULL)
		return 1;
	buildWindow();
	showWindow();
	refresh();
	if (path)
		openFile(path);

	if (snapshot) {
		RImage *image;

		WMFlushScreen(app.screen);
		image = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(app.window)));
		if (image == NULL || !RSaveImage(image, snapshot, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snapshot);
			return 1;
		}
		RReleaseImage(image);
		return 0;
	}
	WMScreenMainLoop(app.screen);
	return 0;
}
