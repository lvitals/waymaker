/*
 * findbar.c -- Find and Replace in wmedit: a bar over the text with the
 * fields of what is looked for and what replaces it, the switches of the
 * search (kept in the settings) and its buttons (the search itself: the
 * text layer's search.c). The text is looked for as it is typed; Return
 * goes to the next, Escape closes the bar.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static WMBox *bar, *replaceRow;
static WMTextField *needle, *replacement;
static WMButton *matchCase, *wholeWord, *useRegex;
static WMLabel *result;

/* what the fields hold, to the search */
static void takeFields(void)
{
	char *s = WMGetTextFieldText(needle), *r = WMGetTextFieldText(replacement);

	snprintf(find.needle, sizeof(find.needle), "%s", s ? s : "");
	snprintf(find.repl, sizeof(find.repl), "%s", r ? r : "");
	free(s);
	free(r);
}

static void run(int action)
{
	if (docs == 0)
		return;
	takeFields();
	search_execute(action);
	WMSetLabelText(result, find.fail ? (find.regex ? _("Not found, or not an expression") : _("Not found")) : "");
	WMRelayoutBox(bar);
	app_update_now();
}

static void fieldChanged(WMTextFieldDelegate *self, WMNotification *notif)
{
	(void)self;
	if (WMGetNotificationObject(notif) != needle)
		return;
	hit = POS_NONE;	/* from the cursor again, as it is typed */
	run(SEARCH);
}

static void fieldEnded(WMTextFieldDelegate *self, WMNotification *notif)
{
	int movement = (int)(intptr_t)WMGetNotificationClientData(notif);

	(void)self;
	if (movement == WMEscapeTextMovement)
		findbar_hide();
	else if (movement == WMReturnTextMovement)
		run(WMGetNotificationObject(notif) == replacement ? REPLACE : SEARCH);
}

static WMTextFieldDelegate delegate = { NULL, NULL, fieldChanged, fieldEnded, NULL, NULL };

static void switched(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	find.mcase = (char)WMGetButtonSelected(matchCase);
	find.wword = (char)WMGetButtonSelected(wholeWord);
	find.regex = (char)WMGetButtonSelected(useRegex);
	settings_find_changed();	/* kept for the next time */
	hit = POS_NONE;
	run(SEARCH);
}

static void pushed(WMWidget *w, void *data)
{
	(void)w;
	run((int)(intptr_t)data);
}

static void closePushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	findbar_hide();
}

/* a label and its field, the labels of both fields as wide as the wider:
 * the fields start together. The field asks for the width a field has
 * with no text (it expands with its row), not for that of its text */
static WMTextField *field(WMBox *row, const char *title, const char *other)
{
	WMLabel *l = WMCreateLabel(row);
	WMTextField *f = WMCreateTextField(row);
	WMFont *font = WMDefaultSystemFont(scr);
	int w = WMWidthOfString(font, title, -1), wo = WMWidthOfString(font, other, -1);

	WMSetLabelText(l, title);
	WMSetWidgetPreferredSize(l, (unsigned)(w > wo ? w : wo), 0);
	WMAddBoxWidget(row, l, False, False);
	WMSetWidgetPreferredSize(f, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
	WMAddBoxWidget(row, f, True, True);
	WMSetTextFieldDelegate(f, &delegate);
	WMReleaseFont(font);
	return f;
}

static WMButton *switchButton(WMBox *row, const char *title, char on)
{
	WMButton *b = WMCreateButton(row, WBTSwitch);

	WMSetButtonText(b, title);
	WMSetButtonSelected(b, on);
	WMSetButtonAction(b, switched, NULL);
	WMAddBoxWidget(row, b, False, False);
	return b;
}

static WMButton *pushButton(WMBox *row, const char *title, WMAction *action, int what)
{
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);

	WMSetButtonText(b, title);
	WMSetButtonAction(b, action, (void *)(intptr_t)what);
	WMAddBoxWidget(row, b, False, False);
	return b;
}

static WMBox *newRow(void)
{
	WMBox *row = WMCreateRowBox(bar);

	WMAddBoxWidget(bar, row, False, True);
	return row;
}

/* Find: [what] Find Next, Close
 * Replace: [with] Replace, Replace All (only for Replace)
 * the switches, and what was not found */
WMWidget *findbar_create(WMWidget *parent)
{
	const char *findTitle = _("Find:"), *replaceTitle = _("Replace:");
	WMBox *row;

	bar = WMCreateColumnBox(parent);
	WMSetBoxBorderWidth(bar, WMSmallSpacing);
	WMSetBoxSpacing(bar, WMSmallSpacing);
	row = newRow();
	needle = field(row, findTitle, replaceTitle);
	pushButton(row, _("Find Next"), pushed, SEARCH);
	pushButton(row, _("Close"), closePushed, 0);
	WMMapSubwidgets(row);
	WMMapWidget(row);
	replaceRow = newRow();
	replacement = field(replaceRow, replaceTitle, findTitle);
	pushButton(replaceRow, _("Replace"), pushed, REPLACE);
	pushButton(replaceRow, _("Replace All"), pushed, REPLACE_ALL);
	WMMapSubwidgets(replaceRow);
	row = newRow();
	matchCase = switchButton(row, _("Match Case"), find.mcase);
	wholeWord = switchButton(row, _("Whole Word"), find.wword);
	useRegex = switchButton(row, _("Use Regex"), find.regex);
	WMAddBoxSpace(row, 0, True);
	result = WMCreateLabel(row);	/* nothing found: said here */
	WMAddBoxWidget(row, result, False, False);
	WMMapSubwidgets(row);
	WMMapWidget(row);
	return bar;
}

void findbar_show(Bool replace)
{
	if (docs == 0)
		return;
	if (search_take_selection())
		WMSetTextFieldText(needle, find.needle);
	WMSetButtonSelected(matchCase, find.mcase);
	WMSetButtonSelected(wholeWord, find.wword);
	WMSetButtonSelected(useRegex, find.regex);
	WMSetLabelText(result, "");
	if (replace)
		WMMapWidget(replaceRow);
	else
		WMUnmapWidget(replaceRow);
	WMMapWidget(bar);
	WMSetFocusToWidget(replace && find.needle[0] ? replacement : needle);
}

void findbar_hide(void)
{
	WMUnmapWidget(bar);
	WMRelayoutWindow(win);	/* now: the editor's new height is read at once (app_update_now) */
	WMSetFocusToView(EVView(editor));
	app_update_now();
}

Bool findbar_shown(void)
{
	return bar && WMWidgetIsMapped(bar);
}
