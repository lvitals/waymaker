/*
 * basics.c -- a settings form with the basic widgets of libwings
 *
 * The "Basics" window of the gallery, working: radio buttons grouped in a
 * frame, switches and a three state switch, a text field, a pop up button,
 * a slider that drives a progress indicator, a color well (a click opens
 * the color panel) and a sunken label that wraps the summary of the form,
 * kept up to date; the form follows the size of the window. OK (or
 * Return) prints the settings and quits, Cancel (or Escape) quits
 * without them.
 *
 *   basics                  on Wayland
 *   basics -snapshot FILE   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_W 420
#define WIN_H 330

static const char *focusModes[] = { "Click to focus", "Focus follows mouse", "Sloppy" };
static const char *places[] = { "Clip", "Dock", "Drawer" };

static WMScreen *scr;
static WMWindow *win;
static WMButton *radios[3], *opaque, *animations, *mixed;
static WMTextField *name;
static WMPopUpButton *place;
static WMSlider *level;
static WMProgressIndicator *meter;
static WMColorWell *well;
static WMLabel *summary, *nameLabel;
static WMFrame *focusFrame, *optionsFrame;
static WMButton *cancelButton, *okButton;

static int focusMode(void)
{
	int i;

	for (i = 0; i < 3; i++)
		if (WMGetButtonSelected(radios[i]))
			return i;
	return 0;
}

static const char *triState(WMButton *b)
{
	switch (WMGetButtonSelected(b)) {
	case 0:
		return "off";
	case 1:
		return "on";
	default:
		return "mixed";
	}
}

static void updateSummary(void)
{
	char *text = WMGetTextFieldText(name);
	char *color = WMGetColorRGBDescription(WMGetColorWellColor(well));
	char *s = wstrprintf("%s; opaque move %s, animations %s, mixed state %s. \"%s\" in the %s, "
			     "level %d%%, color %s.", focusModes[focusMode()], triState(opaque),
			     triState(animations), triState(mixed), text,
			     places[WMGetPopUpButtonSelectedItem(place)], WMGetSliderValue(level), color);

	WMSetLabelText(summary, s);
	wfree(s);
	wfree(color);
	wfree(text);
}

static void changed(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	updateSummary();
}

static void levelChanged(WMWidget *self, void *data)
{
	(void)data;
	WMSetProgressIndicatorValue(meter, WMGetSliderValue((WMSlider *)self));
	updateSummary();
}

static void nameChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	updateSummary();
}

static void ok(WMWidget *self, void *data)
{
	char *text = WMGetTextFieldText(name);
	char *color = WMGetColorRGBDescription(WMGetColorWellColor(well));

	(void)self;
	(void)data;
	printf("FocusMode = \"%s\";\nOpaqueMove = %s;\nAnimations = %s;\nMixedState = %s;\n"
	       "Name = \"%s\";\nPlace = %s;\nLevel = %d;\nColor = \"%s\";\n",
	       focusModes[focusMode()], triState(opaque), triState(animations), triState(mixed), text,
	       places[WMGetPopUpButtonSelectedItem(place)], WMGetSliderValue(level), color);
	wfree(color);
	wfree(text);
	exit(0);
}

static void cancel(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(1);
}

static WMButton *button(WMWidget *parent, WMButtonType type, int x, int y, unsigned w, const char *text)
{
	WMButton *b = WMCreateButton(parent, type);

	WMMoveWidget(b, x, y);
	WMResizeWidget(b, w, type == WBTMomentaryPush ? 26 : 20);
	WMSetButtonText(b, text);
	WMSetButtonAction(b, changed, NULL);
	return b;
}

/* the frames share the width, the fields stretch, the summary takes the height left */
static void layout(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));
	int w = (int)size.width, h = (int)size.height;
	int half = (w - 30) / 2, fieldW, i;

	WMMoveWidget(focusFrame, 10, 10);
	WMResizeWidget(focusFrame, (unsigned)half, 110);
	for (i = 0; i < 3; i++)
		WMResizeWidget(radios[i], (unsigned)(half - 20), 20);
	WMMoveWidget(optionsFrame, 20 + half, 10);
	WMResizeWidget(optionsFrame, (unsigned)(w - 30 - half), 110);
	WMResizeWidget(opaque, (unsigned)(w - 50 - half), 20);
	WMResizeWidget(animations, (unsigned)(w - 50 - half), 20);
	WMResizeWidget(mixed, (unsigned)(w - 50 - half), 20);

	WMMoveWidget(nameLabel, 10, 132);
	WMMoveWidget(name, 70, 130);
	WMResizeWidget(name, (unsigned)(w - 220), 22);
	WMMoveWidget(place, w - 140, 130);

	fieldW = w - 160;
	WMMoveWidget(level, 10, 170);
	WMResizeWidget(level, (unsigned)fieldW, 16);
	WMMoveWidget(meter, 10, 200);
	WMResizeWidget(meter, (unsigned)fieldW, 16);
	WMMoveWidget(well, w - 130, 165);

	WMMoveWidget(summary, 10, 230);
	WMResizeWidget(summary, (unsigned)(w - 20), (unsigned)(h - 284));
	WMMoveWidget(cancelButton, w - 190, h - 38);
	WMMoveWidget(okButton, w - 95, h - 38);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	layout();
}

static void snapshot(const char *file)
{
	RImage *img;

	WMFlushScreen(scr);
	img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
	if (img == NULL || !RSaveImage(img, file, "PNG"))
		fprintf(stderr, "could not write %s\n", file);
	if (img)
		RReleaseImage(img);
}

int main(int argc, char **argv)
{
	static WMTextFieldDelegate nameDelegate = { NULL, NULL, nameChanged, NULL, NULL, NULL };
	const char *snap = NULL;
	WMFrame *f;
	WMButton *b;
	WMColor *c;
	int i;

	WMInitializeApplication("Basics", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "basics");
	WMSetWindowTitle(win, "Basics");
	WMSetWindowCloseAction(win, cancel, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);
	WMSetWindowMinSize(win, WIN_W, WIN_H);

	f = focusFrame = WMCreateFrame(win);
	WMSetFrameTitle(f, "Focus Mode");
	for (i = 0; i < 3; i++) {
		radios[i] = button(f, WBTRadio, 10, 22 + i * 26, 170, focusModes[i]);
		if (i > 0)
			WMGroupButtons(radios[0], radios[i]);
	}
	WMSetButtonSelected(radios[0], 1);
	WMMapSubwidgets(f);

	f = optionsFrame = WMCreateFrame(win);
	WMSetFrameTitle(f, "Options");
	opaque = button(f, WBTSwitch, 10, 22, 180, "Opaque move");
	WMSetButtonSelected(opaque, 1);
	animations = button(f, WBTSwitch, 10, 48, 180, "Animations");
	mixed = button(f, WBTTriState, 10, 74, 180, "Mixed state");
	WMSetButtonSelected(mixed, -1);
	WMMapSubwidgets(f);

	nameLabel = WMCreateLabel(win);
	WMResizeWidget(nameLabel, 60, 20);
	WMSetLabelText(nameLabel, "Name:");
	name = WMCreateTextField(win);
	WMSetTextFieldText(name, "Waymaker — ação");
	WMSetTextFieldDelegate(name, &nameDelegate);

	place = WMCreatePopUpButton(win);
	WMResizeWidget(place, 130, 22);
	for (i = 0; i < 3; i++)
		WMAddPopUpButtonItem(place, places[i]);
	WMSetPopUpButtonSelectedItem(place, 1);
	WMSetPopUpButtonAction(place, changed, NULL);

	level = WMCreateSlider(win);
	WMSetSliderMinValue(level, 0);
	WMSetSliderMaxValue(level, 100);
	WMSetSliderValue(level, 30);
	WMSetSliderAction(level, levelChanged, NULL);
	meter = WMCreateProgressIndicator(win);
	WMSetProgressIndicatorValue(meter, 30);

	well = WMCreateColorWell(win);
	WMResizeWidget(well, 120, 54);
	c = WMCreateNamedColor(scr, "slate blue", True);
	WMSetColorWellColor(well, c);
	WMReleaseColor(c);
	WMSetColorWellAction(well, changed, NULL);

	summary = WMCreateLabel(win);
	WMSetLabelRelief(summary, WRSunken);
	WMSetLabelWraps(summary, True);

	b = cancelButton = WMCreateButton(win, WBTMomentaryPush);
	WMResizeWidget(b, 85, 26);
	WMSetButtonText(b, "Cancel");
	WMSetButtonAction(b, cancel, NULL);
	WMSetButtonKeyEquivalent(b, WK_Escape, 0);
	b = okButton = WMCreateButton(win, WBTMomentaryPush);
	WMResizeWidget(b, 85, 26);
	WMSetButtonText(b, "OK");
	WMSetButtonImageDefault(b);
	WMSetButtonImagePosition(b, WIPRight);
	WMSetButtonAction(b, ok, NULL);
	WMSetButtonKeyEquivalent(b, WK_Return, 0);

	updateSummary();
	layout();
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(name);
	if (snap) {
		snapshot(snap);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
