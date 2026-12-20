/*
 * layout.c -- how a libwings window starts: rows and columns, no coordinates
 *
 * The window is a column of rows (WMCreateWindowBox); the rows of a form
 * line their labels up (WMAddFormRow), each widget is added at the size it
 * needs for what it shows, the ones that should take the room left
 * expand, and a spring (WMAddBoxSpace) pushes the buttons that close the
 * dialog (WMAddDialogButtons) to the bottom. The window follows its size
 * when resized, and never gets smaller than its content: a longer text,
 * another language or a larger font move the widgets instead of cutting
 * them. Start a new window from this one.
 *
 *   layout                      on Wayland
 *   layout -snapshot PNG [WxH]  the window rendered to a PNG (at that size)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

static const char *kinds[] = { "A short one", "One with a longer name" };

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content;
	WMPopUpButton *kind;

	WMInitializeApplication("Layout", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	win = WMCreateWindow(scr, "layout");
	WMSetWindowTitle(win, "A Responsive Window");
	WMSetWindowCloseAction(win, WMQuitAction, NULL);
	content = WMCreateWindowBox(win);	/* a column with margins: the whole window */

	WMAddFormRow(content, "Name", (WMWidget *)WMCreateTextField(content), True);
	kind = WMCreatePopUpButton(content);
	WMAddPopUpButtonItems(kind, kinds, 2);
	WMSetPopUpButtonSelectedItem(kind, 0);
	WMAddFormRow(content, "Kind", (WMWidget *)kind, False);
	WMAddFormRow(content, "", (WMWidget *)WMCreateButtonWithText(content, WBTSwitch, "Remember this choice",
								      NULL, NULL), False);

	WMAddBoxSpace(content, 0, True);	/* a spring: the buttons at the bottom */
	WMAddDialogButtons(content, "Cancel", WMQuitAction, "Apply and Close", WMQuitAction, NULL);
	return WMRunWindow(win);
}
