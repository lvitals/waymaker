/*
 * wfontpanel.c -- the font panel
 *
 * Preview field on top, then three lists as in WINGs: family, typeface
 * and size (with a field for any size). "Set" applies the font (calls the
 * action; a double click in a list too), "Revert" goes back to the font the
 * panel was given.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define SAMPLE_H 60	/* the sample text: at least this tall */
#define SIZE_LETTERS 4	/* the size field: room for this many digits */
#define PWIDTH 320
#define PHEIGHT 270
#define DEFAULT_SIZE 12	/* a font named with no size */
#define STYLE_COUNT 4	/* normal, bold, italic, bold italic */

const char *WMFontPanelFontChangedNotification = "WMFontPanelFontChangedNotification";

struct W_FontPanel {
	WMWindow *win;
	WMTextField *sampleT;
	WMLabel *famL, *typL, *sizL;
	WMList *famLs, *typLs, *sizLs;
	WMTextField *sizT;
	WMButton *setB, *revertB;
	WMAction2 *action;
	void *data;
	char *revertName;
	Bool sampleEdited;	/* the sample typed over: kept in another language */
};

static const char *styleNames[] = { N_("Regular"), N_("Bold"), N_("Italic"), N_("Bold Italic") };

static int selectedStyle(WMFontPanel *panel)
{
	WMListItem *item = WMGetListSelectedItem(panel->typLs);

	return item ? (int)(intptr_t)item->clientData : 0;
}

static int selectedSize(WMFontPanel *panel)
{
	char *s = WMGetTextFieldText(panel->sizT);
	int size = atoi(s);

	wfree(s);
	return size > 0 ? size : DEFAULT_SIZE;
}

static char *currentFontName(WMFontPanel *panel)
{
	WMListItem *fam = WMGetListSelectedItem(panel->famLs);
	int style = selectedStyle(panel);

	return wstrprintf("%s:pixelsize=%d%s%s", fam ? fam->text : "Sans", selectedSize(panel),
			  (style & WFBold) ? ":bold" : "", (style & WFItalic) ? ":italic" : "");
}

static void updateSample(WMFontPanel *panel)
{
	char *name = currentFontName(panel);
	WMFont *font = WMCreateFont(WMWidgetScreen(panel->win), name);

	if (font) {
		WMSetTextFieldFont(panel->sampleT, font);
		WMReleaseFont(font);
	}
	wfree(name);
}

static void fillTypefaces(WMFontPanel *panel)
{
	WMListItem *fam = WMGetListSelectedItem(panel->famLs);
	int keep = selectedStyle(panel), style, row = 0;

	WMClearList(panel->typLs);
	for (style = 0; style < STYLE_COUNT; style++) {
		WMArray *sizes = WMGetAvailableFontSizes(fam ? fam->text : "Sans", (WMFontStyle)style);

		if (WMGetArrayItemCount(sizes) > 0) {
			WMListItem *item = WMAddListItem(panel->typLs, _(styleNames[style]));

			item->clientData = (void *)(intptr_t)style;
			if (style == keep)
				row = WMGetListNumberOfRows(panel->typLs) - 1;
		}
		WMFreeArray(sizes);
	}
	WMSelectListItem(panel->typLs, row);
}

/* the texts of the panel in the language of the session: made, and when it changes */
static void setTexts(WMFontPanel *panel)
{
	WMSetWindowTitle(panel->win, _("Font Panel"));
	if (!panel->sampleEdited) {
		WMSetTextFieldText(panel->sampleT, _("The quick brown fox jumps over the lazy dog"));
		panel->sampleEdited = False;	/* set here, not typed */
	}
	WMSetLabelText(panel->famL, _("Family"));
	WMSetLabelText(panel->typL, _("Typeface"));
	WMSetLabelText(panel->sizL, _("Size"));
	WMSetButtonText(panel->revertB, _("Revert"));
	WMSetButtonText(panel->setB, _("Set"));
	WMRelayoutWindow(panel->win);	/* the texts of another language measured again */
}

static void sampleTyped(void *self, WMNotification *n)
{
	(void)n;
	((WMFontPanel *)self)->sampleEdited = True;
}

static void languageChanged(void *self, WMNotification *n)
{
	WMFontPanel *panel = self;

	(void)n;
	setTexts(panel);
	fillTypefaces(panel);	/* the names of the styles */
}

static void fillSizes(WMFontPanel *panel)
{
	WMListItem *fam = WMGetListSelectedItem(panel->famLs);
	WMArray *sizes = WMGetAvailableFontSizes(fam ? fam->text : "Sans",
						 (WMFontStyle)selectedStyle(panel));
	void *s;
	WMArrayIterator iter;
	char buf[16];
	int current = selectedSize(panel);

	WMClearList(panel->sizLs);
	WM_ITERATE_ARRAY(sizes, s, iter) {
		snprintf(buf, sizeof(buf), "%d", (int)(intptr_t)s);
		WMAddListItem(panel->sizLs, buf);
		if ((int)(intptr_t)s == current)
			WMSelectListItem(panel->sizLs, WMGetListNumberOfRows(panel->sizLs) - 1);
	}
	WMFreeArray(sizes);
}

static void familyClick(WMWidget *w, void *data)
{
	(void)w;
	fillTypefaces(data);
	fillSizes(data);
	updateSample(data);
}

static void typefaceClick(WMWidget *w, void *data)
{
	(void)w;
	fillSizes(data);
	updateSample(data);
}

static void sizeClick(WMWidget *w, void *data)
{
	WMFontPanel *panel = data;
	WMListItem *item = WMGetListSelectedItem(w);

	if (item)
		WMSetTextFieldText(panel->sizT, item->text);
	updateSample(panel);
}

static void sizeTyped(void *observer, WMNotification *notif)
{
	WMFontPanel *panel = observer;
	int i, size = selectedSize(panel);

	(void)notif;
	for (i = 0; i < WMGetListNumberOfRows(panel->sizLs); i++)
		if (atoi(WMGetListItem(panel->sizLs, i)->text) == size)
			WMSelectListItem(panel->sizLs, i);
	updateSample(panel);
}

static void setClick(WMWidget *w, void *data)
{
	WMFontPanel *panel = data;

	(void)w;
	if (panel->action)
		panel->action(panel, panel->data);
	WMPostNotificationName(WMFontPanelFontChangedNotification, panel, NULL);
}

static void revertClick(WMWidget *w, void *data)
{
	WMFontPanel *panel = data;

	(void)w;
	if (panel->revertName)
		WMSetFontPanelFont(panel, panel->revertName);
}

static WMLabel *titleLabel(WMWidget *parent, const char *text)
{
	WMLabel *l = WMCreateLabel(parent);
	WMScreen *scr = WMWidgetScreen(parent);

	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WACenter);
	WMSetLabelRelief(l, WRSunken);
	WMSetWidgetBackgroundColor(l, scr->darkGray);
	WMSetLabelTextColor(l, scr->white);
	{
		WMFont *bold = WMDefaultBoldSystemFont(scr);

		WMSetLabelFont(l, bold);
		WMReleaseFont(bold);
	}
	return l;
}

static void freeShared(void *data)
{
	WMFreeFontPanel(data);
}

static void closeAction(WMWidget *w, void *data)
{
	(void)w;
	WMHideFontPanel(data);
}

WMFontPanel *WMGetFontPanel(WMScreen *scr)
{
	WMFontPanel *panel;
	WMBox *content, *row, *col;
	WMArray *families;
	char *fam;
	WMArrayIterator iter;

	if (scr->sharedFontPanel)
		return scr->sharedFontPanel;
	panel = wmalloc(sizeof(WMFontPanel));
	panel->win = WMCreateWindowWithStyle(scr, "fontPanel", WMTitledWindowMask |
					     WMClosableWindowMask | WMResizableWindowMask);
	WMResizeWidget(panel->win, PWIDTH, PHEIGHT);
	WMSetWindowTitle(panel->win, _("Font Panel"));
	WMSetWindowCloseAction(panel->win, closeAction, panel);
	content = WMCreateWindowBox(panel->win);
	WMSetBoxBorderWidth(content, WMCompactSpacing);
	WMSetBoxSpacing(content, WMCompactSpacing);

	/* the sample across the panel, as tall as a large font needs, whatever font it shows */
	panel->sampleT = WMCreateTextField(content);
	WMSetTextFieldText(panel->sampleT, _("The quick brown fox jumps over the lazy dog"));
	WMSetTextFieldAlignment(panel->sampleT, WACenter);
	WMSetWidgetPreferredSize(panel->sampleT, (unsigned)WMLettersWidth(scr->normalFont, WMFieldLetters), SAMPLE_H);
	WMAddBoxWidget(content, panel->sampleT, False, True);

	/* three columns: the family and the typeface share the room, the size as wide as its title */
	row = WMCreateRowBox(content);
	WMSetBoxSpacing(row, WMSmallSpacing);
	col = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, WMTightSpacing);
	panel->famL = titleLabel((WMWidget *)col, _("Family"));
	WMAddBoxWidget(col, panel->famL, False, True);
	panel->famLs = WMCreateList(col);
	WMSetListAction(panel->famLs, familyClick, panel);
	WMSetListDoubleAction(panel->famLs, setClick, panel);	/* a double click: Set */
	WMAddBoxWidget(col, panel->famLs, True, True);
	WMAddBoxWidget(row, col, True, True);

	col = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, WMTightSpacing);
	panel->typL = titleLabel((WMWidget *)col, _("Typeface"));
	WMAddBoxWidget(col, panel->typL, False, True);
	panel->typLs = WMCreateList(col);
	WMSetListAction(panel->typLs, typefaceClick, panel);
	WMSetListDoubleAction(panel->typLs, setClick, panel);
	WMAddBoxWidget(col, panel->typLs, True, True);
	WMAddBoxWidget(row, col, True, True);

	col = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, WMTightSpacing);
	panel->sizL = titleLabel((WMWidget *)col, _("Size"));
	WMAddBoxWidget(col, panel->sizL, False, True);
	panel->sizT = WMCreateTextField(col);
	WMSetTextFieldText(panel->sizT, "12");
	WMSetWidgetPreferredSize(panel->sizT, (unsigned)WMLettersWidth(scr->normalFont, SIZE_LETTERS) + 2 * WMFieldPadding, 0);
	WMAddNotificationObserver(sizeTyped, panel, WMTextDidChangeNotification, panel->sizT);
	WMAddBoxWidget(col, panel->sizT, False, True);
	panel->sizLs = WMCreateList(col);
	WMSetListAction(panel->sizLs, sizeClick, panel);
	WMSetListDoubleAction(panel->sizLs, setClick, panel);
	WMAddBoxWidget(col, panel->sizLs, True, True);
	WMAddBoxWidget(row, col, False, True);
	WMAddBoxWidget(content, row, True, True);

	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	panel->revertB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(panel->revertB, _("Revert"));
	WMSetButtonAction(panel->revertB, revertClick, panel);
	WMAddBoxWidget(row, panel->revertB, False, False);
	panel->setB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(panel->setB, _("Set"));
	WMSetButtonImageDefault(panel->setB);
	WMSetButtonImagePosition(panel->setB, WIPRight);
	WMSetButtonAction(panel->setB, setClick, panel);
	WMSetButtonKeyEquivalent(panel->setB, WK_Return, 0);
	WMAddBoxWidget(row, panel->setB, False, False);
	WMAddBoxWidget(content, row, False, True);

	families = WMGetAvailableFontFamilies();
	WM_ITERATE_ARRAY(families, fam, iter) {
		WMAddListItem(panel->famLs, fam);
	}
	WMFreeArray(families);

	setTexts(panel);
	WMAddNotificationObserver(sampleTyped, panel, WMTextDidChangeNotification, panel->sampleT);
	WMAddNotificationObserver(languageChanged, panel, WMLanguageDidChangeNotification, NULL);
	WMRealizeWidget(panel->win);
	WMMapSubwidgets(panel->win);
	scr->sharedFontPanel = panel;
	W_AddScreenCleanup(scr, freeShared, panel);
	WMSetFontPanelFont(panel, "Sans:pixelsize=12");
	return panel;
}

void WMFreeFontPanel(WMFontPanel *panel)
{
	WMScreen *scr = WMWidgetScreen(panel->win);

	if (scr->sharedFontPanel == panel)
		scr->sharedFontPanel = NULL;
	W_RemoveScreenCleanup(scr, panel);
	WMRemoveNotificationObserver(panel);
	WMUnmapWidget(panel->win);
	WMDestroyWidget(panel->win);
	wfree(panel->revertName);
	wfree(panel);
}

void WMShowFontPanel(WMFontPanel *panel)
{
	WMMapWidget(panel->win);
}

void WMHideFontPanel(WMFontPanel *panel)
{
	WMUnmapWidget(panel->win);
}

void WMSetFontPanelAction(WMFontPanel *panel, WMAction2 *action, void *data)
{
	panel->action = action;
	panel->data = data;
}

void WMSetFontPanelFont(WMFontPanel *panel, const char *fontName)
{
	WMFont *font = WMCreateFont(WMWidgetScreen(panel->win), fontName);
	const char *family;
	int i, style;
	char buf[16];

	if (font == NULL)
		return;
	if (panel->revertName != fontName) {
		wfree(panel->revertName);
		panel->revertName = wstrdup(fontName);
	}
	family = font->family;
	style = font->face->style & 3;
	for (i = 0; i < WMGetListNumberOfRows(panel->famLs); i++)
		if (strcasecmp(WMGetListItem(panel->famLs, i)->text, family) == 0)
			WMSelectListItem(panel->famLs, i);
	snprintf(buf, sizeof(buf), "%d", font->pixelSize);
	WMSetTextFieldText(panel->sizT, buf);
	WMClearList(panel->typLs);
	fillTypefaces(panel);
	for (i = 0; i < WMGetListNumberOfRows(panel->typLs); i++)
		if ((int)(intptr_t)WMGetListItem(panel->typLs, i)->clientData == style)
			WMSelectListItem(panel->typLs, i);
	fillSizes(panel);
	WMSetTextFieldFont(panel->sampleT, font);
	WMReleaseFont(font);
	WMRelayoutWindow(panel->win);	/* the typefaces and sizes of this family: their columns measured */
}

WMFont *WMGetFontPanelFont(WMFontPanel *panel)
{
	char *name = currentFontName(panel);
	WMFont *font = WMCreateFont(WMWidgetScreen(panel->win), name);

	wfree(name);
	return font;
}

char *WMGetFontPanelFontName(WMFontPanel *panel)
{
	return currentFontName(panel);
}

WMWindow *WMGetFontPanelWindow(WMFontPanel *panel)
{
	return panel->win;
}
