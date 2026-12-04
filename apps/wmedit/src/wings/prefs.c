/*
 * prefs.c -- File > Preferences: a panel of the editor's window, the
 * settings of the text layer (settings.c) set by libwings' controls.  Each
 * control changes its setting at once (kept, as the menus keep theirs);
 * the settings changed elsewhere (the View menu, the zoom) are read again
 * each time it is shown.  "Settings File" opens the file itself, as a
 * document.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the options of a document, in the order shown: their switches */
static const struct {
	int opt;
	const char *text;
} options[] = {
	{ OPT_WRAP, N_("Word wrap") },
	{ OPT_LINENUMS, N_("Line numbers") },
	{ OPT_RELNUMS, N_("Relative line numbers") },
	{ OPT_CURLINE, N_("Highlight the current line") },
	{ OPT_MATCHBR, N_("Highlight matching brackets") },
	{ OPT_SYNTAX, N_("Syntax highlighting") },
	{ OPT_GUIDES, N_("Indent guides") },
	{ OPT_SHOWTABS, N_("Show tabs") },
	{ OPT_SHOWEOL, N_("Show line ends") },
	{ OPT_SHOWEOF, N_("Show the end of the file") },
	{ OPT_AUTOINDENT, N_("Auto indent") },
	{ OPT_BSINDENT, N_("Backspace removes a whole indent") },
};
#define NOPTIONS ((int)(sizeof options / sizeof options[0]))

static struct {
	WMWindow *win;
	WMPopUpButton *theme, *tabs, *side;
	WMButton *font, *expand, *explorer, *option[NOPTIONS];
	WMTextField *ruler;
	WMFontPanel *fontPanel;
	WMLabel *labels[8];
	int nlabels;
} P;

/* --- what the controls set ------------------------------------------------ */

static void changed(void)
{
	app_apply_settings();
	menus_update();
}

static void showFont(void)
{
	char text[256];
	const char *name = settings_font();
	int px = settings_font_size();

	if (px > 0)
		snprintf(text, sizeof text, "%s, %d px", name[0] ? name : _("Monospace"), px);
	else
		snprintf(text, sizeof text, "%s", name[0] ? name : _("Monospace"));
	WMSetButtonText(P.font, text);
}

/* the font panel's choice: "Family:pixelsize=N:bold", kept as the family
 * (and its style) and the size apart */
static void fontChosen(WMWidget *self, void *data)
{
	char *name = WMGetFontPanelFontName(P.fontPanel), *size, *rest;
	int px = 0;

	(void)self;
	(void)data;
	if (name && *name) {
		if ((size = strstr(name, ":pixelsize=")) != NULL) {
			px = atoi(size + 11);
			rest = strchr(size + 1, ':');
			memmove(size, rest ? rest : "", strlen(rest ? rest : "") + 1);
		}
		settings_set_font(name);
		settings_set_font_size(px > 0 ? px : 0);
		showFont();
		changed();
	}
	free(name);
	WMHideFontPanel(P.fontPanel);
}

static void fontClicked(WMWidget *self, void *data)
{
	char spec[300];
	WMFont *font;

	(void)self;
	(void)data;
	if (P.fontPanel == NULL && (P.fontPanel = WMGetFontPanel(scr)) == NULL)
		return;
	if (settings_font()[0]) {
		snprintf(spec, sizeof spec, "%s:pixelsize=%d", settings_font(),
			 settings_font_size() > 0 ? settings_font_size() : 15);
	} else {
		font = WMMonospaceFontOfSize(scr, settings_font_size());
		snprintf(spec, sizeof spec, "Monospace:pixelsize=%d", font ? WMFontPixelSize(font) : 15);
		if (font)
			WMReleaseFont(font);
	}
	WMSetFontPanelFont(P.fontPanel, spec);
	WMSetFontPanelAction(P.fontPanel, fontChosen, NULL);
	WMShowFontPanel(P.fontPanel);
}

static void fontDefault(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	settings_set_font("");
	settings_set_font_size(0);
	showFont();
	changed();
}

static void themeChosen(WMWidget *self, void *data)
{
	(void)data;
	settings_set_theme(WMGetPopUpButtonSelectedItem((WMPopUpButton *)self));
	changed();
}

static void tabsChosen(WMWidget *self, void *data)
{
	(void)data;
	settings_set_tab_width(WMGetPopUpButtonSelectedItem((WMPopUpButton *)self) + 1);
	changed();
}

static void expandClicked(WMWidget *self, void *data)
{
	(void)data;
	settings_set_expand_tabs(WMGetButtonSelected((WMButton *)self));
	changed();
}

static void optionClicked(WMWidget *self, void *data)
{
	settings_set_option(options[(intptr_t)data].opt, WMGetButtonSelected((WMButton *)self));
	changed();
}

static void rulerEdited(void *self, WMNotification *n)
{
	char *text = WMGetTextFieldText(P.ruler), num[16];
	int col = text ? atoi(text) : 0;

	(void)self;
	(void)n;
	free(text);
	settings_set_ruler(col < 0 ? 0 : col);
	snprintf(num, sizeof num, "%d", settings_ruler());
	WMSetTextFieldText(P.ruler, num);
	changed();
}

static void explorerClicked(WMWidget *self, void *data)
{
	(void)data;
	app_set_explorer(WMGetButtonSelected((WMButton *)self));
}

static void sideChosen(WMWidget *self, void *data)
{
	(void)data;
	app_set_explorer_side(WMGetPopUpButtonSelectedItem((WMPopUpButton *)self));
}

static void settingsFile(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	settings_open();
	app_update_now();
}

static void closePrefs(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (P.fontPanel)
		WMHideFontPanel(P.fontPanel);
	WMUnmapWidget(P.win);
}

/* --- the panel -------------------------------------------------------------- */

/* the settings as they are now, in the controls */
static void sync(void)
{
	char num[16];
	int i;

	WMSetPopUpButtonSelectedItem(P.theme, settings_theme());
	showFont();
	WMSetPopUpButtonSelectedItem(P.tabs, settings_tab_width() - 1);
	WMSetButtonSelected(P.expand, settings_expand_tabs());
	snprintf(num, sizeof num, "%d", settings_ruler());
	WMSetTextFieldText(P.ruler, num);
	for (i = 0; i < NOPTIONS; i++)	/* the active document's, else a new one's */
		WMSetButtonSelected(P.option[i], docs ? *doc_option(D, options[i].opt) :
				    settings_option(options[i].opt));
	WMSetButtonSelected(P.explorer, settings_explorer());
	WMSetPopUpButtonSelectedItem(P.side, settings_explorer_side());
}

/* a section: its title bold, a groove under it */
static void heading(WMBox *box, const char *text, Bool first)
{
	WMLabel *l = WMCreateLabel(box);
	WMFont *sys = WMDefaultSystemFont(scr);
	WMFont *bold = WMBoldSystemFontOfSize(scr, sys ? WMFontPixelSize(sys) + 1 : 14);
	WMFrame *line;

	if (!first)
		WMAddBoxSpace(box, WMDefaultSpacing, False);
	WMSetLabelText(l, text);
	if (bold)
		WMSetLabelFont(l, bold);
	WMReleaseFont(bold);
	WMReleaseFont(sys);
	WMSetWidgetPreferredSize(l, 0, 0);
	WMSetWidgetPreferredSize(l, 0, WMGetWidgetPreferredSize(l).height);
	WMAddBoxWidget(box, l, False, False);
	line = WMCreateFrame(box);
	WMSetFrameRelief(line, WRGroove);
	WMSetWidgetPreferredSize(line, 1, 2);
	WMAddBoxWidget(box, line, False, True);
}

/* a row: its name at the left (the names lined up), what it sets after */
static WMBox *labeledRow(WMBox *box, const char *text)
{
	WMBox *row = WMCreateRowBox(box);
	WMLabel *l = WMCreateLabel(row);

	WMSetBoxSpacing(row, WMLargeSpacing);
	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WALeft);
	WMAddBoxWidget(row, l, False, False);
	if (P.nlabels < (int)(sizeof P.labels / sizeof P.labels[0]))
		P.labels[P.nlabels++] = l;
	WMAddBoxWidget(box, row, False, True);
	return row;
}

static void alignLabels(void)
{
	unsigned widest = 0, w;
	int i;

	for (i = 0; i < P.nlabels; i++)
		if ((w = WMGetWidgetPreferredSize(P.labels[i]).width) > widest)
			widest = w;
	for (i = 0; i < P.nlabels; i++)
		WMSetWidgetPreferredSize(P.labels[i], widest, 0);
}

static WMPopUpButton *choice(WMBox *row, const char *const *items, int count, WMAction *action)
{
	WMPopUpButton *p = WMCreatePopUpButton(row);
	int i;

	for (i = 0; i < count; i++)
		WMAddPopUpButtonItem(p, items[i]);
	WMSetPopUpButtonAction(p, action, NULL);
	WMAddBoxWidget(row, p, False, False);
	return p;
}

static WMButton *toggle(WMBox *box, const char *text, WMAction *action, void *data)
{
	WMButton *b = WMCreateButton(box, WBTSwitch);

	WMSetButtonText(b, text);
	WMSetButtonAction(b, action, data);
	WMAddBoxWidget(box, b, False, False);
	return b;
}

static void makePanel(void)
{
	const char *themes[] = { _("System"), _("Light"), _("Dark") };
	const char *sides[] = { _("Left"), _("Right") };
	const char *widths[] = { "1", "2", "3", "4", "5", "6", "7", "8" };
	WMBox *outer, *col, *row, *cols[2], *bottom;
	WMFrame *line;
	WMButton *b;
	WMFont *font;
	int i;

	P.win = WMCreatePanelForWindow(win, "wmedit-preferences");
	WMSetWindowTitle(P.win, _("Preferences"));
	WMSetWindowCloseAction(P.win, closePrefs, NULL);
	outer = WMCreateColumnBox(P.win);
	WMSetBoxSpacing(outer, 0);
	WMSetWindowLayout(P.win, outer);
	col = WMCreateColumnBox(outer);
	WMSetBoxBorderWidth(col, WMDefaultMargin);
	WMSetBoxSpacing(col, WMSmallSpacing);
	WMAddBoxWidget(outer, col, True, True);

	/* how it looks */
	heading(col, _("Appearance"), True);
	row = labeledRow(col, _("Theme"));
	P.theme = choice(row, themes, 3, themeChosen);
	row = labeledRow(col, _("Font"));
	P.font = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonAction(P.font, fontClicked, NULL);
	WMAddBoxWidget(row, P.font, True, True);
	b = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(b, _("Default"));
	WMSetButtonAction(b, fontDefault, NULL);
	WMAddBoxWidget(row, b, False, False);
	row = labeledRow(col, _("Ruler at column"));
	P.ruler = WMCreateTextField(row);
	WMSetTextFieldAlignment(P.ruler, WARight);
	font = WMDefaultSystemFont(scr);
	WMSetWidgetPreferredSize(P.ruler, (unsigned)WMLettersWidth(font, 6), 0);
	WMReleaseFont(font);
	WMAddBoxWidget(row, P.ruler, False, False);
	WMAddNotificationObserver(rulerEdited, NULL, WMTextDidEndEditingNotification, P.ruler);

	/* the indent */
	heading(col, _("Indentation"), False);
	row = labeledRow(col, _("Tab width"));
	P.tabs = choice(row, widths, 8, tabsChosen);
	P.expand = toggle(row, _("Insert spaces"), expandClicked, NULL);

	/* the options of the text, in two columns */
	heading(col, _("Text"), False);
	row = WMCreateRowBox(col);
	WMSetBoxSpacing(row, WMLargeSpacing);
	WMAddBoxWidget(col, row, False, True);
	for (i = 0; i < 2; i++) {
		cols[i] = WMCreateColumnBox(row);
		WMSetBoxSpacing(cols[i], WMSmallSpacing);
		WMAddBoxWidget(row, cols[i], True, True);
	}
	for (i = 0; i < NOPTIONS; i++)
		P.option[i] = toggle(cols[i >= (NOPTIONS + 1) / 2], _(options[i].text), optionClicked,
				     (void *)(intptr_t)i);

	/* the side bar */
	heading(col, _("Explorer"), False);
	row = labeledRow(col, _("Side"));
	P.side = choice(row, sides, 2, sideChosen);
	P.explorer = toggle(row, _("Shown"), explorerClicked, NULL);
	alignLabels();

	/* a groove, then the settings file at the left, Close at the right */
	line = WMCreateFrame(outer);
	WMSetFrameRelief(line, WRGroove);
	WMSetWidgetPreferredSize(line, 1, 2);
	WMAddBoxWidget(outer, line, False, True);
	bottom = WMCreateRowBox(outer);
	WMSetBoxBorderWidth(bottom, WMDefaultSpacing);
	b = WMCreateButton(bottom, WBTMomentaryPush);
	WMSetButtonText(b, _("Settings File"));
	WMSetButtonAction(b, settingsFile, NULL);
	WMAddBoxWidget(bottom, b, False, False);
	WMAddBoxSpace(bottom, 0, True);
	b = WMCreateButton(bottom, WBTMomentaryPush);
	WMSetButtonText(b, _("Close"));
	WMSetButtonAction(b, closePrefs, NULL);
	WMSetButtonKeyEquivalent(b, WK_Escape, 0);
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetWidgetPreferredSize(b).width), 0);
	WMAddBoxWidget(bottom, b, False, False);
	WMAddBoxWidget(outer, bottom, False, True);

	sync();
	WMResizeWidget(P.win, WMGetWidgetPreferredSize(outer).width, WMGetWidgetPreferredSize(outer).height);
	WMRealizeWidget(P.win);
	WMMapSubwidgets(P.win);
}

void prefs_show(void)
{
	if (P.win == NULL)
		makePanel();
	else
		sync();
	WMMapWidget(P.win);
	WMRaiseWidget(P.win);
}

WMWindow *prefs_window(void)
{
	return P.win;
}

WMPopUpButton *prefs_theme(void)
{
	return P.theme;
}

WMButton *prefs_option(int opt)
{
	int i;

	for (i = 0; i < NOPTIONS; i++)
		if (options[i].opt == opt)
			return P.option[i];
	return NULL;
}
