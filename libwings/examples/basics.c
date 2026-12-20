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
 *   basics                        on Wayland
 *   basics -snapshot FILE [WxH]   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>
#include <stdlib.h>

static const char *focusModes[] = { "Click to focus", "Focus follows mouse", "Sloppy" };
static const char *places[] = { "Clip", "Dock", "Drawer" };

static WMButton *radios[3], *opaque, *animations, *mixed;
static WMTextField *name;
static WMPopUpButton *place;
static WMSlider *level;
static WMProgressIndicator *meter;
static WMColorWell *well;
static WMLabel *summary;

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

/* the settings in this format: the summary and what OK prints */
static char *settings(const char *format)
{
	char *text = WMGetTextFieldText(name);
	char *color = WMGetColorRGBDescription(WMGetColorWellColor(well));
	char *s = wstrprintf(format, focusModes[focusMode()], triState(opaque), triState(animations),
			     triState(mixed), text, places[WMGetPopUpButtonSelectedItem(place)],
			     WMGetSliderValue(level), color);

	wfree(color);
	wfree(text);
	return s;
}

static void changed(WMWidget *self, void *data)
{
	char *s = settings("%s; opaque move %s, animations %s, mixed state %s. \"%s\" in the %s, "
			   "level %d%%, color %s.");

	(void)self;
	(void)data;
	WMSetProgressIndicatorValue(meter, WMGetSliderValue(level));
	WMSetLabelText(summary, s);
	wfree(s);
}

static void ok(WMWidget *self, void *data)
{
	char *s = settings("FocusMode = \"%s\";\nOpaqueMove = %s;\nAnimations = %s;\nMixedState = %s;\n"
			   "Name = \"%s\";\nPlace = %s;\nLevel = %d;\nColor = \"%s\";\n");

	(void)self;
	(void)data;
	fputs(s, stdout);
	wfree(s);
	exit(0);
}

static void cancel(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(1);
}

static WMButton *option(WMBox *frame, WMButtonType type, const char *text, int state)
{
	WMButton *b = WMCreateButtonWithText(frame, type, text, changed, NULL);

	WMSetButtonSelected(b, state);
	WMAddBoxWidget(frame, b, False, True);
	return b;
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content, *row, *frame, *column;
	WMColor *c;
	int i;

	WMInitializeApplication("Basics", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	win = WMCreateWindow(scr, "basics");
	WMSetWindowTitle(win, "Basics");
	WMSetWindowCloseAction(win, cancel, NULL);
	content = WMCreateWindowBox(win);

	/* two frames side by side */
	row = WMAddBoxRow(content, False);
	frame = WMAddBoxFrame(row, "Focus Mode", True);
	for (i = 0; i < 3; i++) {
		radios[i] = option(frame, WBTRadio, focusModes[i], i == 0);
		WMGroupButtons(radios[0], radios[i]);
	}
	frame = WMAddBoxFrame(row, "Options", True);
	opaque = option(frame, WBTSwitch, "Opaque move", 1);
	animations = option(frame, WBTSwitch, "Animations", 0);
	mixed = option(frame, WBTTriState, "Mixed state", -1);

	/* the name, and where */
	name = WMCreateTextField(content);
	WMSetTextFieldText(name, "Waymaker — ação");
	WMSetTextFieldAction(name, changed, NULL);
	place = WMCreatePopUpButton(content);
	WMAddPopUpButtonItems(place, places, 3);
	WMSetPopUpButtonSelectedItem(place, 1);
	WMSetPopUpButtonAction(place, changed, NULL);
	row = WMAddFormRow(content, "Name:", (WMWidget *)name, True);
	WMAddBoxWidget(row, place, False, False);

	/* the slider over the meter it drives, the color at their right */
	row = WMAddBoxRow(content, False);
	column = WMAddBoxColumn(row, True);
	level = WMCreateSlider(column);
	WMSetSliderRange(level, 0, 100);
	WMSetSliderValue(level, 30);
	WMSetSliderAction(level, changed, NULL);
	WMAddBoxWidget(column, level, False, True);
	meter = WMCreateProgressIndicator(column);
	WMAddBoxWidget(column, meter, False, True);
	well = WMCreateColorWell(row);
	c = WMCreateNamedColor(scr, "slate blue", True);
	WMSetColorWellColor(well, c);
	WMReleaseColor(c);
	WMSetColorWellAction(well, changed, NULL);
	WMAddBoxWidget(row, well, False, True);	/* as tall as the slider and the meter */

	/* the summary takes the height left */
	summary = WMCreateLabel(content);
	WMSetLabelRelief(summary, WRSunken);
	WMSetLabelWraps(summary, True);
	WMAddBoxWidget(content, summary, True, True);
	WMAddDialogButtons(content, "Cancel", cancel, "OK", ok, NULL);

	changed(NULL, NULL);
	WMSetFocusToWidget(name);
	return WMRunWindow(win);
}
