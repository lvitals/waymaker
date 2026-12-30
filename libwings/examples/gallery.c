/*
 * gallery.c -- every libwings widget in a few windows, saved as PNG files
 *
 * Runs on the headless backend:  examples/gallery [output-directory]
 * The images serve as a visual reference of the toolkit.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static WMScreen *scr;
static const char *outdir = ".";

/* the picture, to outdir/name.png */
static void saveImage(RImage *img, const char *name)
{
	char *path = wstrprintf("%s/%s.png", outdir, name);

	if (img && RSaveImage(img, path, "PNG"))
		printf("wrote %s\n", path);
	else
		fprintf(stderr, "could not write %s\n", path);
	if (img)
		RReleaseImage(img);
	wfree(path);
}

static void save(WMWindow *win, const char *name)
{
	saveImage(WMSnapshotWindow(win), name);
}

static WMWindow *window(const char *title, unsigned w, unsigned h)
{
	WMWindow *win = WMCreateWindow(scr, title);

	WMResizeWidget(win, w, h);
	WMSetWindowTitle(win, title);
	return win;
}

static void basics(void)
{
	static const char *radios[] = { "Click to focus", "Focus follows mouse", "Sloppy" };
	static const char *places[] = { "Clip", "Dock", "Drawer" };
	WMWindow *win = window("Basics", 420, 330);
	WMBox *content = WMCreateWindowBox(win), *row, *frame, *column;
	WMButton *b, *first = NULL;
	WMTextField *t;
	WMPopUpButton *p;
	WMSlider *s;
	WMProgressIndicator *pi;
	WMColorWell *cw;
	WMLabel *l;
	WMColor *c;
	int i;

	row = WMAddBoxRow(content, False);
	frame = WMAddBoxFrame(row, "Focus Mode", True);
	for (i = 0; i < 3; i++) {
		b = WMCreateButtonWithText(frame, WBTRadio, radios[i], NULL, NULL);
		first = first ? first : b;
		WMGroupButtons(first, b);
		WMSetButtonSelected(b, i == 0);
		WMAddBoxWidget(frame, b, False, True);
	}
	frame = WMAddBoxFrame(row, "Options", True);
	b = WMCreateButtonWithText(frame, WBTSwitch, "Opaque move", NULL, NULL);
	WMSetButtonSelected(b, 1);
	WMAddBoxWidget(frame, b, False, True);
	WMAddBoxWidget(frame, WMCreateButtonWithText(frame, WBTSwitch, "Animations", NULL, NULL), False, True);
	b = WMCreateButtonWithText(frame, WBTSlideSwitch, "Bluetooth", NULL, NULL);
	WMSetButtonSelected(b, True);
	WMAddBoxWidget(frame, b, False, True);
	b = WMCreateButtonWithText(frame, WBTTriState, "Mixed state", NULL, NULL);
	WMSetButtonSelected(b, -1);
	WMAddBoxWidget(frame, b, False, True);

	t = WMCreateTextField(content);
	WMSetTextFieldText(t, "Waymaker — ação");
	p = WMCreatePopUpButton(content);
	WMAddPopUpButtonItems(p, places, 3);
	WMSetPopUpButtonSelectedItem(p, 1);
	WMAddBoxWidget(WMAddFormRow(content, "Name:", (WMWidget *)t, True), p, False, False);

	row = WMAddBoxRow(content, False);
	column = WMAddBoxColumn(row, True);
	s = WMCreateSlider(column);
	WMSetSliderValue(s, 30);
	WMAddBoxWidget(column, s, False, True);
	pi = WMCreateProgressIndicator(column);
	WMSetProgressIndicatorValue(pi, 65);
	WMAddBoxWidget(column, pi, False, True);
	cw = WMCreateColorWell(row);
	c = WMCreateNamedColor(scr, "slate blue", True);
	WMSetColorWellColor(cw, c);
	WMReleaseColor(c);
	WMAddBoxWidget(row, cw, False, True);	/* as tall as the slider and the meter */

	l = WMCreateLabelWithText(content, "A sunken label that wraps its text over more than one line, "
				  "drawn with the built-in FreeSans glyphs.");
	WMSetLabelRelief(l, WRSunken);
	WMSetLabelWraps(l, True);
	WMAddBoxWidget(content, l, True, True);
	WMAddDialogButtons(content, "Cancel", NULL, "OK", NULL, NULL);
	WMShowWindow(win);
	WMSetFocusToWidget(t);
	save(win, "basics");
}

static void fill(WMBrowserDelegate *self, WMBrowser *b, int column, WMList *list)
{
	static const char *dirs[] = { "Applications", "Documents", "Library", "Music", NULL };
	static const char *files[] = { "README", "notes.txt", "todo.txt", NULL };
	int i;

	(void)self;
	(void)list;
	for (i = 0; dirs[i] && column < 2; i++)
		WMInsertBrowserItem(b, column, -1, dirs[i], True);
	for (i = 0; files[i]; i++)
		WMInsertBrowserItem(b, column, -1, files[i], False);
}

static void containers(void)
{
	static WMBrowserDelegate delegate;
	WMWindow *win = window("Containers", 520, 380);
	WMBox *content = WMCreateWindowBox(win), *page, *row;
	WMTabView *tv = WMCreateTabView(content);
	WMBrowser *br;
	WMList *list;
	WMScrollView *sv;
	WMLabel *big;
	char buf[32];
	int i;

	page = WMAddTabViewPage(tv, 1, "Browser");
	WMAddTabViewPage(tv, 2, "Appearance");
	WMAddTabViewPage(tv, 3, "Keyboard");
	WMAddBoxWidget(content, tv, True, True);

	br = WMCreateBrowser(page);
	delegate.createRowsForColumn = fill;
	WMSetBrowserDelegate(br, &delegate);
	WMLoadBrowserColumnZero(br);
	WMSetBrowserPath(br, "/Documents/Library");
	WMSetWidgetPreferredSize(br, 400, 170);
	WMAddBoxWidget(page, br, True, True);

	row = WMAddBoxRow(page, True);
	WMSetBoxHomogeneous(row, True);
	list = WMCreateList(row);
	for (i = 0; i < 30; i++) {
		snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
		WMAddListItem(list, buf);
	}
	WMSelectListItem(list, 2);
	WMAddBoxWidget(row, list, True, True);

	sv = WMCreateScrollView(row);
	WMSetScrollViewHasVerticalScroller(sv, True);
	WMSetScrollViewHasHorizontalScroller(sv, True);
	big = WMCreateLabelWithText(row, "A scroll view holds this large label. Its scrollers show how much "
				    "of the content is visible.");
	WMResizeWidget(big, 500, 400);
	WMSetLabelWraps(big, True);
	WMSetScrollViewContentView(sv, WMWidgetView(big));
	WMAddBoxWidget(row, sv, True, True);
	WMShowWindow(win);
	save(win, "containers");
}

static void text(void)
{
	WMWindow *win = window("Text", 460, 300);
	WMBox *content = WMCreateColumnBox(win);	/* the text to the edges */
	WMText *t = WMCreateText(content);
	WMFont *bold = WMBoldSystemFontOfSize(scr, 16);
	WMColor *red = WMCreateNamedColor(scr, "firebrick", True);

	WMSetWindowLayout(win, content);
	WMAddBoxWidget(content, t, True, True);
	WMSetTextHasVerticalScroller(t, True);
	WMSetTextHasRuler(t, True);
	WMShowTextRuler(t, True);
	WMAppendTextStream(t, "Waymaker");
	WMSelectTextRange(t, wmkrange(0, 8));
	WMSetTextSelectionFont(t, bold);
	WMSetTextSelectionColor(t, red);
	WMAppendTextStream(t, "A stacking Wayland compositor with the look and behaviour of Window "
			   "Maker. This text view wraps paragraphs between the ruler margins, keeps "
			   "fonts and colors per block and can hold images and widgets.");
	WMAppendTextStream(t, "Tabs\tline\tup\tat\tstops.");
	WMSelectTextRange(t, wmkrange(0, 0));
	WMShowWindow(win);
	save(win, "text");
	WMReleaseFont(bold);
	WMReleaseColor(red);
}

/* the icon chooser runs its own loop: drawn from inside it, then closed with Escape */
static void snapIconChooser(void *data)
{
	WMEvent ev;

	(void)data;
	saveImage(WMSnapshotScreen(scr), "iconpanel");
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = WK_Escape;
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);
}

static void snapProperties(void *data);

static void askProperties(void *data)
{
	WMEvent ev;

	(void)data;
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = WK_Tab;	/* off the name field, onto the files */
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);
	ev.keysym = WK_Return;
	ev.state = Mod1Mask;
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);
	WMAddTimerHandler(10, snapProperties, NULL);
}

/* the open panel closed once the Properties are: an Escape queued with theirs reached them, not it */
static void closeOpenPanel(void *data)
{
	(void)data;
	WMFilePanelCancel(WMGetOpenPanel(scr));
}

static void snapProperties(void *data)
{
	WMEvent ev;

	(void)data;
	saveImage(WMSnapshotScreen(scr), "properties");
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = WK_Escape;
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);	/* closes the Properties */
	WMAddTimerHandler(10, closeOpenPanel, NULL);	/* then the panel under them, out of their loop */
}

static void panels(void)
{
	WMAlertPanel *alert = WMCreateAlertPanel(scr, NULL, "Quit", "Close all windows and leave "
						 "the session?", "Quit", "Cancel", NULL);
	WMColorPanel *cp = WMGetColorPanel(scr);
	WMFontPanel *fp = WMGetFontPanel(scr);
	WMColor *c = WMCreateNamedColor(scr, "dark orange", True);

	WMMapWidget(alert->win);
	save(alert->win, "alert");
	WMDestroyAlertPanel(alert);
	WMAddTimerHandler(10, snapIconChooser, NULL);
	wfree(WMRunIconChooserPanel(scr, NULL, "Icon", "folder"));
	/* a long title and message: the panel widens and grows, nothing cut */
	alert = WMCreateAlertPanel(scr, NULL, "Restore System Configuration",
				   "Every change made to the applications menu, by WPrefs, alacarte or menulibre, "
				   "is undone, and the menu comes back as the system ships it.",
				   "Restore", "Show the Changes", "Cancel");
	WMMapWidget(alert->win);
	save(alert->win, "alert-long");
	WMDestroyAlertPanel(alert);
	{
		WMInputPanel *in = WMCreateInputPanel(scr, NULL, "Rename", "The new name of the workspace:",
						      "Workspace 1", "Rename", "Cancel");
		WMGenericPanel *gen = WMCreateGenericPanel(scr, NULL, "Options", "Apply", "Cancel");
		WMBox *options = WMCreateColumnBox(gen->content);

		WMMapWidget(in->win);
		save(in->win, "input");
		WMDestroyInputPanel(in);
		WMSetViewExpandsToParent(WMWidgetView(options), WMPanelMargin, WMPanelMargin, WMPanelMargin,
					 WMPanelMargin);
		WMAddBoxWidget(options, WMCreateButtonWithText(options, WBTSwitch, "An option of the caller",
							       NULL, NULL), False, True);
		WMMapWidget(options);
		WMMapWidget(gen->win);
		save(gen->win, "generic");
		WMDestroyGenericPanel(gen);
	}

	WMSetColorPanelColor(cp, c);
	WMReleaseColor(c);
	WMShowColorPanel(cp);
	save(WMGetColorPanelWindow(cp), "colorpanel-wheel");
	WMSetColorPanelPickerMode(cp, WMRGBModeColorPanel);
	save(WMGetColorPanelWindow(cp), "colorpanel-rgb");

	WMShowFontPanel(fp);
	save(WMGetFontPanelWindow(fp), "fontpanel");

	{
		WMOpenPanel *op = WMGetOpenPanel(scr);

		WMSetFilePanelDirectory(op, "/usr/share");
		WMMapWidget(WMGetFilePanelWindow(op));
		save(WMGetFilePanelWindow(op), "openpanel");
		WMSetFilePanelView(op, WFPGridView);
		save(WMGetFilePanelWindow(op), "openpanel-grid");
		WMSetFilePanelView(op, WFPColumnView);
		save(WMGetFilePanelWindow(op), "openpanel-columns");
		WMSetFilePanelView(op, WFPListView);
		/* Alt+Return in the running panel: the Properties of the folder, drawn from inside their loop */
		WMAddTimerHandler(10, askProperties, NULL);
		WMRunModalFilePanelForDirectory(op, NULL, "/usr/share", NULL, NULL);
	}
}

int main(int argc, char **argv)
{
	WMBackend *backend;

	if (argc > 1)
		outdir = argv[1];
	WMInitializeApplication("Gallery", &argc, argv);
	backend = WMCreateHeadlessBackend(1280, 1024);
	/* gallery DIR SCALE: HiDPI rendering, e.g. 2 or 1.5 */
	if (argc > 2)
		WMHeadlessSetScale(backend, strtod(argv[2], NULL));
	scr = WMCreateScreen(backend);
	basics();
	containers();
	text();
	panels();
	WMReleaseApplication();
	return 0;
}
