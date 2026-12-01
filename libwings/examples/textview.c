/*
 * textview.c -- a small text editor on the text widget of libwings
 *
 * The "Text" window of the gallery, working: a WMText with its ruler and a
 * vertical scroller, under a bar of controls: the ruler, editable or read
 * only, the monospace font, the alignment of the paragraphs, the font
 * panel, and bold, italic and red for the selected text (fonts and colors
 * are kept per block). Font... (Ctrl+T) changes the font of the selection,
 * or of the whole text when nothing is selected.
 *
 * The ruler works on the paragraphs of the selection (or the one with the
 * cursor), rewrapping them while a marker is dragged: the triangle above
 * the scale indents the first line, the one below the other lines, the
 * solid square under it moves both, the triangle at the right and the
 * borders of the scale's part in the color of the page are the margins, and a click in
 * the scale adds a tab stop (drag it off the ruler to remove it).
 *
 * Files are plain text: Open... (Ctrl+O) reads one, Save (Ctrl+S) writes
 * it back (asking for a name the first time) and Save As... writes it
 * under another; the title marks unsaved changes, and opening another file
 * or closing the window asks before losing them. Without a file it starts
 * with a short document. The window resizes and zooms.
 *
 *   textview [FILE]                   on Wayland
 *   textview -snapshot PNG [FILE]     the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_W 760
#define WIN_H 380
#define BAR_H 34

static WMScreen *scr;
static WMWindow *win;
static WMText *text;
static WMButton *openB, *save, *saveAs, *ruler, *editable, *mono, *fontB, *bold, *italic, *red;
static WMPopUpButton *align;
static char *fileName;	/* NULL: not saved yet */
static Bool modified;

static char *readFile(const char *path)
{
	FILE *f = fopen(path, "rb");
	char *buf = NULL;
	size_t len = 0, cap = 0, n;

	if (f == NULL)
		return NULL;
	do {
		if (cap - len < 4096) {
			cap = cap ? cap * 2 : 8192;
			buf = wrealloc(buf, cap + 1);
		}
		n = fread(buf + len, 1, cap - len, f);
		len += n;
	} while (n > 0);
	fclose(f);
	buf[len] = 0;
	return buf;
}

static void setModified(Bool flag)
{
	const char *slash = fileName ? strrchr(fileName, '/') : NULL;
	char *title = wstrprintf("%s%s — Text", flag ? "* " : "",
				 fileName ? (slash ? slash + 1 : fileName) : "Untitled");

	modified = flag;
	WMSetWindowTitle(win, title);
	wfree(title);
}

/* the text of a file, without the carriage returns of DOS line ends */
static void loadText(const char *content)
{
	char *plain = wstrdup(content), *o = plain;
	const char *i;

	for (i = content; *i; i++)
		if (!(*i == '\r' && i[1] == '\n'))
			*o++ = *i;
	*o = 0;
	WMClearText(text);
	WMAppendTextStream(text, plain);
	WMSelectTextRange(text, wmkrange(0, 0));
	wfree(plain);
}

static Bool writeFile(const char *path)
{
	char *s = WMGetTextStream(text);
	FILE *f = fopen(path, "wb");
	Bool ok = f != NULL && fputs(s, f) != EOF;

	if (f != NULL && fclose(f) != 0)
		ok = False;
	wfree(s);
	if (!ok) {
		char *msg = wstrprintf("Could not write %s: %s.", path, strerror(errno));

		WMRunAlertPanel(scr, win, "Save", msg, "OK", NULL, NULL);
		wfree(msg);
	}
	return ok;
}

/* the folder of the file, for the panels */
static char *fileFolder(void)
{
	const char *slash = fileName ? strrchr(fileName, '/') : NULL;

	if (slash == NULL)
		return wstrdup(".");
	return slash == fileName ? wstrdup("/") : wstrndup(fileName, (size_t)(slash - fileName));
}

static Bool saveAsFile(void)
{
	WMSavePanel *panel = WMGetSavePanel(scr);
	char *folder = fileFolder(), *name = NULL;
	const char *slash = fileName ? strrchr(fileName, '/') : NULL;
	Bool ok = False;

	if (WMRunModalFilePanelForDirectory(panel, win, folder,
					    fileName ? (slash ? slash + 1 : fileName) : "Untitled.txt", NULL))
		name = WMGetFilePanelFileName(panel);
	if (name && *name && writeFile(name)) {
		wfree(fileName);
		fileName = name;
		name = NULL;
		setModified(False);
		ok = True;
	}
	wfree(name);
	wfree(folder);
	return ok;
}

static Bool saveFile(void)
{
	if (fileName == NULL)
		return saveAsFile();
	if (!writeFile(fileName))
		return False;
	setModified(False);
	return True;
}

/* unsaved changes: saved, dropped, or kept with nothing done (False) */
static Bool mayDiscard(const char *what)
{
	char *msg;
	int answer;

	if (!modified)
		return True;
	msg = wstrprintf("Save the changes to %s before %s?", fileName ? fileName : "the text", what);
	answer = WMRunAlertPanel(scr, win, "Text", msg, "Save", "Don't Save", "Cancel");
	wfree(msg);
	if (answer == WAPRDefault)
		return saveFile();
	return answer == WAPRAlternate;
}

static void openFile(void)
{
	WMOpenPanel *panel = WMGetOpenPanel(scr);
	char *folder = fileFolder(), *name = NULL, *content;

	if (!mayDiscard("opening another file")) {
		wfree(folder);
		return;
	}
	if (WMRunModalFilePanelForDirectory(panel, win, folder, NULL, NULL))
		name = WMGetFilePanelFileName(panel);
	wfree(folder);
	if (name == NULL || *name == 0) {
		wfree(name);
		return;
	}
	content = readFile(name);
	if (content == NULL) {
		char *msg = wstrprintf("Could not read %s: %s.", name, strerror(errno));

		WMRunAlertPanel(scr, win, "Open", msg, "OK", NULL, NULL);
		wfree(msg);
		wfree(name);
		return;
	}
	loadText(content);
	wfree(content);
	wfree(fileName);
	fileName = name;
	setModified(False);
}

static void fileAction(WMWidget *self, void *data)
{
	(void)data;
	if (self == (WMWidget *)openB)
		openFile();
	else if (self == (WMWidget *)save)
		saveFile();
	else
		saveAsFile();
}

static void layout(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));

	WMMoveWidget(text, 0, BAR_H);
	WMResizeWidget(text, size.width, size.height > BAR_H ? size.height - BAR_H : 1);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	layout();
}

static Bool textChanged(WMTextDelegate *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (!modified)
		setModified(True);
	return True;
}

static void toggled(WMWidget *self, void *data)
{
	(void)data;
	if (self == (WMWidget *)ruler)
		WMShowTextRuler(text, WMGetButtonSelected(ruler));
	else if (self == (WMWidget *)editable)
		WMSetTextEditable(text, WMGetButtonSelected(editable));
	else if (self == (WMWidget *)mono)
		WMSetTextUsesMonoFont(text, WMGetButtonSelected(mono));
}

static void alignChanged(WMWidget *self, void *data)
{
	static const WMAlignment alignments[] = { WALeft, WACenter, WARight, WAJustified };

	(void)data;
	WMSetTextAlignment(text, alignments[WMGetPopUpButtonSelectedItem((WMPopUpButton *)self)]);
}

static void styleSelection(WMWidget *self, void *data)
{
	(void)data;
	if (WMGetTextSelectedRange(text).count == 0)
		return;
	if (self == (WMWidget *)red) {
		WMColor *c = WMCreateNamedColor(scr, "firebrick", True);

		WMSetTextSelectionColor(text, c);
		WMReleaseColor(c);
	} else {
		/* the same family and size, bold or italic switched on or off */
		WMFont *f = WMGetTextSelectionFont(text);
		WMFontStyle style = WMGetFontStyle(f) ^ (self == (WMWidget *)bold ? WFBold : WFItalic);
		WMFont *nf = WMCopyFontWithStyle(scr, f, style);

		if (nf) {
			WMSetTextSelectionFont(text, nf);
			WMReleaseFont(nf);
		}
	}
	setModified(True);
}

/* the font of the panel for the selection, or the whole text and what is typed next */
static void fontChosen(void *self, void *data)
{
	WMFont *f = WMGetFontPanelFont(self);
	WMRange sel = WMGetTextSelectedRange(text);

	(void)data;
	if (f == NULL)
		return;
	if (sel.count == 0) {
		char *all = WMGetTextStream(text);
		unsigned insert = WMGetTextInsertionPoint(text);

		WMSetTextDefaultFont(text, f);
		WMSelectTextRange(text, wmkrange(0, (int)strlen(all)));
		WMSetTextSelectionFont(text, f);
		WMSetTextInsertionPoint(text, insert);
		wfree(all);
	} else {
		WMSetTextSelectionFont(text, f);
	}
	WMReleaseFont(f);
	setModified(True);
}

static void showFontPanel(WMWidget *self, void *data)
{
	WMFontPanel *panel = WMGetFontPanel(scr);

	(void)self;
	(void)data;
	WMSetFontPanelFont(panel, WMGetFontName(WMGetTextSelectionFont(text)));
	WMSetFontPanelAction(panel, fontChosen, NULL);
	WMShowFontPanel(panel);
}

static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (mayDiscard("closing"))
		exit(0);
}

static WMButton *barButton(WMButtonType type, int *x, unsigned w, const char *label, WMAction *action)
{
	WMButton *b = WMCreateButton(win, type);

	WMMoveWidget(b, *x, 6);
	WMResizeWidget(b, w, 22);
	WMSetButtonText(b, label);
	WMSetButtonAction(b, action, NULL);
	*x += (int)w + 4;
	return b;
}

static void demo(void)
{
	WMFont *f = WMBoldSystemFontOfSize(scr, 16);
	WMColor *c = WMCreateNamedColor(scr, "firebrick", True);

	WMAppendTextStream(text, "Waymaker");
	WMSelectTextRange(text, wmkrange(0, 8));
	WMSetTextSelectionFont(text, f);
	WMSetTextSelectionColor(text, c);
	WMAppendTextStream(text, "A stacking Wayland compositor with the look and behaviour of Window "
			   "Maker. This text view wraps paragraphs between the ruler margins, keeps "
			   "fonts and colors per block and can hold images and widgets.");
	WMAppendTextStream(text, "Tabs\tline\tup\tat\tstops.");
	WMAppendTextStream(text, "Select some words and give them another font with Font..., or make "
			   "them bold, italic or red; drag the markers of the ruler to indent and "
			   "rewrap the paragraph under the cursor: the solid square moves the whole "
			   "paragraph.");
	WMSelectTextRange(text, wmkrange(0, 0));
	WMReleaseFont(f);
	WMReleaseColor(c);
}

int main(int argc, char **argv)
{
	static WMTextDelegate delegate;
	const char *snap = NULL;
	int x = 8, i = 1;

	WMInitializeApplication("TextView", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0) {
		snap = argv[2];
		i = 3;
	}
	if (i < argc)
		fileName = wstrdup(argv[i++]);
	if (i < argc) {
		fprintf(stderr, "usage: %s [-snapshot PNG] [FILE]\n", argv[0]);
		return 1;
	}
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "textview");
	WMSetWindowCloseAction(win, quit, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);
	WMSetWindowMinSize(win, 720, 200);

	openB = barButton(WBTMomentaryPush, &x, 60, "Open...", fileAction);
	WMSetButtonKeyEquivalent(openB, 'o', ControlMask);
	save = barButton(WBTMomentaryPush, &x, 46, "Save", fileAction);
	WMSetButtonKeyEquivalent(save, 's', ControlMask);
	saveAs = barButton(WBTMomentaryPush, &x, 70, "Save As...", fileAction);
	x += 8;
	ruler = barButton(WBTSwitch, &x, 60, "Ruler", toggled);
	WMSetButtonSelected(ruler, 1);
	editable = barButton(WBTSwitch, &x, 76, "Editable", toggled);
	WMSetButtonSelected(editable, 1);
	mono = barButton(WBTSwitch, &x, 60, "Mono", toggled);
	align = WMCreatePopUpButton(win);
	WMMoveWidget(align, x, 6);
	WMResizeWidget(align, 90, 22);
	WMAddPopUpButtonItem(align, "Left");
	WMAddPopUpButtonItem(align, "Center");
	WMAddPopUpButtonItem(align, "Right");
	WMAddPopUpButtonItem(align, "Justified");
	WMSetPopUpButtonSelectedItem(align, 0);
	WMSetPopUpButtonAction(align, alignChanged, NULL);
	x += 98;
	fontB = barButton(WBTMomentaryPush, &x, 60, "Font...", showFontPanel);
	WMSetButtonKeyEquivalent(fontB, 't', ControlMask);
	bold = barButton(WBTMomentaryPush, &x, 46, "Bold", styleSelection);
	italic = barButton(WBTMomentaryPush, &x, 46, "Italic", styleSelection);
	red = barButton(WBTMomentaryPush, &x, 40, "Red", styleSelection);

	text = WMCreateText(win);
	WMSetTextHasVerticalScroller(text, True);
	WMSetTextHasRuler(text, True);
	WMShowTextRuler(text, True);
	WMSetTextEditable(text, True);
	layout();
	if (fileName) {
		char *content = readFile(fileName);

		/* a file not there yet is a new one, written by the first Save */
		if (content == NULL && errno != ENOENT) {
			perror(fileName);
			return 1;
		}
		if (content)
			loadText(content);
		wfree(content);
	} else {
		demo();
	}
	setModified(False);
	delegate.didChange = textChanged;
	WMSetTextDelegate(text, &delegate);

	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMAddNotificationObserver(resized, NULL, WMWindowZoomDidChangeNotification, win);

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(text);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snap);
			return 1;
		}
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
