/*
 * hello.c -- a first libwings application: a window made of boxes, a text
 * field, a pop-up button, a switch, buttons, a timer, a menu, an alert and
 * the user defaults
 *
 *   cc -std=c99 -D_XOPEN_SOURCE=700 -I../../../libwings/include -o hello hello.c \
 *      ../../../libwings/libwings.a -lm
 *   ./hello                     on the Wayland session
 *   ./hello -snapshot out.png   the window rendered to a PNG, no display needed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <string.h>

typedef struct {
	WMScreen *scr;
	WMWindow *win;
	WMTextField *name;
	WMPopUpButton *greeting;
	WMButton *loud;
	WMLabel *clock;
	WMMenu *menu;
} App;

/* the window closed: the main loop ends */
static void closeWindow(WMWidget *w, void *data)
{
	App *app = data;

	(void)w;
	WMBreakMainLoop(app->scr);
}

/* the alert answered (WMShowAlertPanel: no modal loop) */
static void greeted(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result == WAPRDefault)
		wmessage("greeted");
}

static void sayHello(WMWidget *w, void *data)
{
	App *app = data;
	char *name = WMGetTextFieldText(app->name);	/* a new string: ours to free */
	char *item = WMGetPopUpButtonItem(app->greeting, WMGetPopUpButtonSelectedItem(app->greeting));
	char *text = wstrprintf("%s, %s%s", item, *name ? name : "world", WMGetButtonSelected(app->loud) ? "!" : ".");

	(void)w;
	/* remembered for the next run, in ~/.config/waymaker/Hello */
	WMSetUDStringForKey(WMGetStandardUserDefaults(), name, "LastName");
	WMSaveUserDefaults(WMGetStandardUserDefaults());
	WMShowAlertPanel(app->scr, app->win, "Hello", text, "OK", NULL, NULL, greeted, app);
	wfree(text);
	wfree(name);
}

/* every second: the time in the label */
static void tick(void *data)
{
	App *app = data;
	long s = wgetmilliseconds() / 1000;
	char text[32];

	snprintf(text, sizeof(text), "%02ld:%02ld", (s / 60) % 60, s % 60);
	WMSetLabelText(app->clock, text);
}

static void clearName(WMWidget *w, void *data)
{
	App *app = data;

	(void)w;
	WMSetTextFieldText(app->name, "");
}

/* the right button over the window: a menu */
static void pressed(WMEvent *event, void *data)
{
	App *app = data;

	if (event->button == Button3)
		WMPopUpMenuAtPoint(app->menu, WMWidgetView(app->win), event->x_root, event->y_root);
}

int main(int argc, char **argv)
{
	App app;
	WMBox *content, *row;
	WMLabel *label;
	WMButton *ok, *quit;
	char *last;
	const char *snap = argc > 2 && strcmp(argv[1], "-snapshot") == 0 ? argv[2] : NULL;

	memset(&app, 0, sizeof(app));
	WMInitializeApplication("Hello", &argc, argv);
	WMSetApplicationID("hello");	/* the app_id: hello.desktop */
	app.scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(800, 600)) : WMOpenScreen(NULL);
	if (app.scr == NULL) {
		werror("no Wayland display");
		return 1;
	}

	app.win = WMCreateWindow(app.scr, "hello");
	WMSetWindowTitle(app.win, "Hello");
	WMSetWindowCloseAction(app.win, closeWindow, &app);
	content = WMCreateWindowBox(app.win);	/* a column filling the window */

	/* Name: [field ...................] */
	row = WMCreateRowBox(content);
	label = WMCreateLabel(row);
	WMSetLabelText(label, "Name:");
	WMAddBoxWidget(row, label, False, False);
	app.name = WMCreateTextField(row);
	WMSetTextFieldPlaceholder(app.name, "Your name");
	last = WMGetUDStringForKey(WMGetStandardUserDefaults(), "LastName");
	WMSetTextFieldText(app.name, last ? last : "");
	WMAddBoxWidget(row, app.name, True, True);
	WMAddBoxWidget(content, row, False, True);

	/* [Hello v] [x] Loud          00:00 */
	row = WMCreateRowBox(content);
	app.greeting = WMCreatePopUpButton(row);
	WMAddPopUpButtonItem(app.greeting, "Hello");
	WMAddPopUpButtonItem(app.greeting, "Good morning");
	WMSetPopUpButtonSelectedItem(app.greeting, 0);
	WMAddBoxWidget(row, app.greeting, False, False);
	app.loud = WMCreateButton(row, WBTSwitch);
	WMSetButtonText(app.loud, "Loud");
	WMAddBoxWidget(row, app.loud, False, False);
	WMAddBoxSpace(row, 0, True);
	app.clock = WMCreateLabel(row);
	WMSetLabelText(app.clock, "00:00");
	{
		WMColor *dim = WMSecondaryTextColor(app.scr);	/* retained for us */

		WMSetLabelTextColor(app.clock, dim);	/* the label retains it too */
		WMReleaseColor(dim);
	}
	WMAddBoxWidget(row, app.clock, False, False);
	WMAddBoxWidget(content, row, False, True);

	/* the buttons at the bottom right */
	WMAddBoxSpace(content, 0, True);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	quit = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(quit, "Quit");
	WMSetButtonAction(quit, closeWindow, &app);
	WMSetButtonKeyEquivalent(quit, WK_Escape, 0);
	WMAddBoxWidget(row, quit, False, False);
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ok, "Say Hello");
	WMSetButtonImageDefault(ok);	/* the return arrow at its right, Return clicks it */
	WMSetButtonAction(ok, sayHello, &app);
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);

	app.menu = WMCreateMenu(app.scr, "Hello");
	WMAddMenuItem(app.menu, "Clear the Name", clearName, &app);
	WMAddMenuSeparator(app.menu);
	WMAddMenuItem(app.menu, "Quit", closeWindow, &app);
	WMCreateEventHandler(WMWidgetView(app.win), ButtonPressMask, pressed, &app);

	WMAddPersistentTimerHandler(1000, tick, &app);

	WMRealizeWidget(app.win);	/* measured: as large as its content */
	WMMapSubwidgets(app.win);
	WMMapWidget(app.win);
	WMSetFocusToWidget(app.name);

	if (snap) {
		RImage *img;

		WMFlushScreen(app.scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(app.win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(app.scr);
	WMDestroyMenu(app.menu);
	return 0;
}
