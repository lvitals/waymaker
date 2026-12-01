/*
 * layout.c -- how a libwings window starts: rows and columns, no coordinates
 *
 * The window is a column of rows (WMCreateWindowBox, WMCreateRowBox);
 * each widget is added at the size it needs for what it shows
 * (WMAddBoxWidget), the ones that should take the room left expand, and
 * springs (WMAddBoxSpace) push the buttons to the bottom right. The window
 * follows its size when resized, and never gets smaller than its content:
 * a longer text, another language or a larger font move the widgets
 * instead of cutting them. Start a new window from this one.
 *
 *   layout                      on Wayland
 *   layout -snapshot PNG [WxH]  the window rendered to a PNG (at that size)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

/* a label and what it names, the labels of a form as wide as the widest */
static WMBox *formRow(WMBox *content, WMLabel **label, const char *text, WMWidget *field, Bool expand)
{
	WMBox *row = WMCreateRowBox(content);

	*label = WMCreateLabel(row);
	WMSetLabelText(*label, text);
	WMSetLabelTextAlignment(*label, WARight);
	WMAddBoxWidget(row, *label, False, False);
	WMAddBoxWidget(row, field, expand, expand);
	WMAddBoxWidget(content, row, False, True);
	return row;
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content, *row;
	WMLabel *labels[3];
	WMTextField *name;
	WMPopUpButton *kind;
	WMButton *sw, *cancel, *ok;
	WMSize s;
	unsigned w = 0, h = 0;
	const char *snap = NULL;
	int i;

	WMInitializeApplication("Layout", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0) {
		snap = argv[2];
		if (argc > 3)
			sscanf(argv[3], "%ux%u", &w, &h);
	}
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(1024, 768)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "layout");
	WMSetWindowTitle(win, "A Responsive Window");
	WMSetWindowCloseAction(win, quit, NULL);
	content = WMCreateWindowBox(win);	/* a column with margins: the whole window */

	name = WMCreateTextField(content);
	formRow(content, &labels[0], "Name", (WMWidget *)name, True);
	kind = WMCreatePopUpButton(content);
	WMAddPopUpButtonItem(kind, "A short one");
	WMAddPopUpButtonItem(kind, "One with a longer name");
	WMSetPopUpButtonSelectedItem(kind, 0);
	formRow(content, &labels[1], "Kind", (WMWidget *)kind, False);
	sw = WMCreateButton(content, WBTSwitch);
	WMSetButtonText(sw, "Remember this choice");
	formRow(content, &labels[2], "", (WMWidget *)sw, False);
	/* the labels of the form lined up */
	for (s.width = 0, i = 0; i < 3; i++)
		s.width = WMAX(s.width, WMGetWidgetPreferredSize(labels[i]).width);
	for (i = 0; i < 3; i++)
		WMSetWidgetPreferredSize(labels[i], s.width, 0);

	WMAddBoxSpace(content, 0, True);	/* a spring: the buttons at the bottom */
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);	/* a spring: the buttons at the right */
	cancel = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(cancel, "Cancel");
	WMSetButtonAction(cancel, quit, NULL);
	WMAddBoxWidget(row, cancel, False, False);
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ok, "Apply and Close");
	WMSetButtonImage(ok, WMGetSystemPixmap(scr, WSIReturnArrow));
	WMSetButtonImagePosition(ok, WIPRight);
	WMSetButtonAction(ok, quit, NULL);
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);

	WMRealizeWidget(win);	/* measured: the window as large as its content needs */
	if (w && h)
		WMResizeWidget(win, w, h);	/* never below that */
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
