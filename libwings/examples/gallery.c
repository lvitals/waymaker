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

static void save(WMWindow *win, const char *name)
{
	WMSurface *s = W_ViewSurface(WMWidgetView(win));
	RImage *img;
	char *path = wstrprintf("%s/%s.png", outdir, name);

	WMFlushScreen(scr);
	img = WMHeadlessSnapshotSurface(s);
	if (img && RSaveImage(img, path, "PNG"))
		printf("wrote %s\n", path);
	else
		fprintf(stderr, "could not write %s\n", path);
	if (img)
		RReleaseImage(img);
	wfree(path);
}

static WMWindow *window(const char *title, unsigned w, unsigned h)
{
	WMWindow *win = WMCreateWindow(scr, title);

	WMResizeWidget(win, w, h);
	WMSetWindowTitle(win, title);
	return win;
}

static void show(WMWindow *win)
{
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
}

static void basics(void)
{
	WMWindow *win = window("Basics", 420, 330);
	WMFrame *f = WMCreateFrame(win);
	WMLabel *l;
	WMButton *b;
	WMTextField *t;
	WMPopUpButton *p;
	WMSlider *s;
	WMProgressIndicator *pi;
	WMColorWell *cw;
	WMColor *c;
	int i;
	static const char *radios[] = { "Click to focus", "Focus follows mouse", "Sloppy" };

	WMMoveWidget(f, 10, 10);
	WMResizeWidget(f, 190, 110);
	WMSetFrameTitle(f, "Focus Mode");
	for (i = 0; i < 3; i++) {
		WMButton *r = WMCreateButton(f, WBTRadio);
		static WMButton *first;

		WMMoveWidget(r, 10, 22 + i * 26);
		WMResizeWidget(r, 170, 20);
		WMSetButtonText(r, radios[i]);
		if (i == 0)
			first = r;
		else
			WMGroupButtons(first, r);
		WMSetButtonSelected(r, i == 0);
	}
	WMMapSubwidgets(f);

	f = WMCreateFrame(win);
	WMMoveWidget(f, 210, 10);
	WMResizeWidget(f, 200, 110);
	WMSetFrameTitle(f, "Options");
	b = WMCreateButton(f, WBTSwitch);
	WMMoveWidget(b, 10, 22);
	WMResizeWidget(b, 180, 20);
	WMSetButtonText(b, "Opaque move");
	WMSetButtonSelected(b, 1);
	b = WMCreateButton(f, WBTSwitch);
	WMMoveWidget(b, 10, 48);
	WMResizeWidget(b, 180, 20);
	WMSetButtonText(b, "Animations");
	b = WMCreateButton(f, WBTTriState);
	WMMoveWidget(b, 10, 74);
	WMResizeWidget(b, 180, 20);
	WMSetButtonText(b, "Mixed state");
	WMSetButtonSelected(b, -1);
	WMMapSubwidgets(f);

	l = WMCreateLabel(win);
	WMMoveWidget(l, 10, 132);
	WMResizeWidget(l, 60, 20);
	WMSetLabelText(l, "Name:");
	t = WMCreateTextField(win);
	WMMoveWidget(t, 70, 130);
	WMResizeWidget(t, 200, 22);
	WMSetTextFieldText(t, "Waymaker — ação");

	p = WMCreatePopUpButton(win);
	WMMoveWidget(p, 280, 130);
	WMResizeWidget(p, 130, 22);
	WMAddPopUpButtonItem(p, "Clip");
	WMAddPopUpButtonItem(p, "Dock");
	WMAddPopUpButtonItem(p, "Drawer");
	WMSetPopUpButtonSelectedItem(p, 1);

	s = WMCreateSlider(win);
	WMMoveWidget(s, 10, 170);
	WMResizeWidget(s, 260, 16);
	WMSetSliderValue(s, 30);
	pi = WMCreateProgressIndicator(win);
	WMMoveWidget(pi, 10, 200);
	WMResizeWidget(pi, 260, 16);
	WMSetProgressIndicatorValue(pi, 65);

	cw = WMCreateColorWell(win);
	WMMoveWidget(cw, 290, 165);
	WMResizeWidget(cw, 120, 54);
	c = WMCreateNamedColor(scr, "slate blue", True);
	WMSetColorWellColor(cw, c);
	WMReleaseColor(c);

	l = WMCreateLabel(win);
	WMMoveWidget(l, 10, 230);
	WMResizeWidget(l, 400, 46);
	WMSetLabelRelief(l, WRSunken);
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, "A sunken label that wraps its text over more than one line, "
		       "drawn with the built-in FreeSans glyphs.");

	b = WMCreateButton(win, WBTMomentaryPush);
	WMMoveWidget(b, 230, 292);
	WMResizeWidget(b, 85, 26);
	WMSetButtonText(b, "Cancel");
	b = WMCreateButton(win, WBTMomentaryPush);
	WMMoveWidget(b, 325, 292);
	WMResizeWidget(b, 85, 26);
	WMSetButtonText(b, "OK");
	WMSetButtonImageDefault(b);
	WMSetButtonImagePosition(b, WIPRight);
	show(win);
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
	WMWindow *win = window("Containers", 520, 380);
	WMTabView *tv = WMCreateTabView(win);
	WMFrame *page;
	WMBrowser *br;
	WMList *list;
	static WMBrowserDelegate delegate;
	char buf[32];
	int i;

	WMMoveWidget(tv, 10, 10);
	WMResizeWidget(tv, 500, 360);
	page = WMCreateFrame(win);
	WMSetFrameRelief(page, WRFlat);
	WMAddTabViewItemWithView(tv, WMWidgetView(page), 1, "Browser");
	WMAddTabViewItemWithView(tv, WMWidgetView(WMCreateFrame(win)), 2, "Appearance");
	WMAddTabViewItemWithView(tv, WMWidgetView(WMCreateFrame(win)), 3, "Keyboard");

	br = WMCreateBrowser(page);
	WMMoveWidget(br, 8, 8);
	WMResizeWidget(br, 480, 180);
	delegate.createRowsForColumn = fill;
	WMSetBrowserDelegate(br, &delegate);
	WMLoadBrowserColumnZero(br);
	WMSetBrowserPath(br, "/Documents/Library");

	list = WMCreateList(page);
	WMMoveWidget(list, 8, 196);
	WMResizeWidget(list, 230, 130);
	for (i = 0; i < 30; i++) {
		snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
		WMAddListItem(list, buf);
	}
	WMSelectListItem(list, 2);

	{
		WMScrollView *sv = WMCreateScrollView(page);
		WMLabel *big = WMCreateLabel(page);

		WMMoveWidget(sv, 250, 196);
		WMResizeWidget(sv, 238, 130);
		WMSetScrollViewHasVerticalScroller(sv, True);
		WMSetScrollViewHasHorizontalScroller(sv, True);
		WMResizeWidget(big, 500, 400);
		WMSetLabelWraps(big, True);
		WMSetLabelText(big, "A scroll view holds this large label. Its scrollers show how much "
			       "of the content is visible.");
		WMSetScrollViewContentView(sv, WMWidgetView(big));
	}
	WMMapSubwidgets(page);
	show(win);
	save(win, "containers");
}

static void text(void)
{
	WMWindow *win = window("Text", 460, 300);
	WMText *t = WMCreateText(win);
	WMFont *bold = WMBoldSystemFontOfSize(scr, 16);
	WMColor *red = WMCreateNamedColor(scr, "firebrick", True);

	WMResizeWidget(t, 460, 300);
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
	show(win);
	save(win, "text");
	WMReleaseFont(bold);
	WMReleaseColor(red);
}

/* the icon chooser runs its own loop: drawn from inside it, then closed with Escape */
static void snapIconChooser(void *data)
{
	RImage *img;
	WMEvent ev;
	char *path = wstrprintf("%s/iconpanel.png", outdir);

	(void)data;
	WMFlushScreen(scr);
	img = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	if (img && RSaveImage(img, path, "PNG"))
		printf("wrote %s\n", path);
	if (img)
		RReleaseImage(img);
	wfree(path);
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

static void snapProperties(void *data)
{
	RImage *img;
	WMEvent ev;
	char *path = wstrprintf("%s/properties.png", outdir);

	(void)data;
	WMFlushScreen(scr);
	img = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	if (img && RSaveImage(img, path, "PNG"))
		printf("wrote %s\n", path);
	if (img)
		RReleaseImage(img);
	wfree(path);
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = WK_Escape;
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);	/* closes the Properties */
	WMHeadlessQueueEvent(WMScreenBackend(scr), &ev);	/* and the panel under them */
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
				   "Restore", "Cancel", "Show the Changes");
	WMMapWidget(alert->win);
	save(alert->win, "alert-long");
	WMDestroyAlertPanel(alert);
	{
		WMInputPanel *in = WMCreateInputPanel(scr, NULL, "Rename", "The new name of the workspace:",
						      "Workspace 1", "Rename", "Cancel");
		WMGenericPanel *gen = WMCreateGenericPanel(scr, NULL, "Options", "Apply", "Cancel");
		WMButton *sw = WMCreateButton(gen->content, WBTSwitch);

		WMMapWidget(in->win);
		save(in->win, "input");
		WMDestroyInputPanel(in);
		WMSetButtonText(sw, "An option of the caller");
		WMResizeWidget(sw, 220, 22);
		WMMoveWidget(sw, 10, 10);
		WMMapWidget(sw);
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
