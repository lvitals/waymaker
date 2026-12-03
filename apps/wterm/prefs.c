/*
 * prefs.c -- the Preferences window of wterm (Preferences... in the menu
 * of the right button)
 *
 * Each change is shown at once in the terminal and kept in the WTerm
 * domain ($XDG_CONFIG_HOME/waymaker/WTerm), so the next windows start
 * with it. "Default" takes the key out of the file: the built-in value
 * (or the one of /etc/xdg/waymaker/WTerm) comes back.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "prefs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>

#define DEFAULT_FONT "monospace:pixelsize=15"
#define WELL_W 44
#define WELL_H 28
#define COLUMN_MAX_LETTERS 70	/* the column of options grows up to about so many letters, then stays centered */
#define MAX_LABELS 24

/* the strings of the configuration this window set: its own copies */
enum { S_FONT, S_FG, S_BG, S_CURSOR, S_STYLE, S_COLOR0, S_COUNT = S_COLOR0 + 16 };

static struct {
	WMScreen *scr;
	TermView *tv;
	TermConfig *cfg;
	WMWindow *win;
	char *owned[S_COUNT];

	WMButton *fontB;
	WMColorWell *fg, *bg, *cursor, *colors[16];
	WMPopUpButton *shape;
	WMButton *blink, *visualBell;
	WMButton *scrollBar, *system, *ttyOutput, *ttyKeypress, *unlimited;
	WMPopUpButton *side, *style, *shown;
	WMTextField *saveLines;
	WMFontPanel *fontPanel;

	WMScrollView *scroll;	/* the options, its scroll bars hidden until the pointer reaches them */
	WMFrame *page;	/* what scrolls: as wide as the view, or the column when it is wider */
	WMBox *column;	/* the options, centered in the page */
	WMLabel *labels[MAX_LABELS];	/* the first column of the rows: all as wide as the widest */
	int nlabels;
	Bool laying;
} pr;

static void setOwned(const char **field, int slot, const char *value)
{
	char *copy = value ? wstrdup(value) : NULL;

	*field = copy;	/* before the database lets go of the string it pointed to */
	wfree(pr.owned[slot]);
	pr.owned[slot] = copy;
}

static void save(void)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (ud)
		WMSaveUserDefaults(ud);
}

static void putString(const char *key, const char *value)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (ud == NULL)
		return;
	if (value)
		WMSetUDStringForKey(ud, value, key);
	else
		WMRemoveUDObjectForKey(ud, key);
}

static void putBool(const char *key, Bool value)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (ud)
		WMSetUDBoolForKey(ud, value, key);
}

static void layoutPage(void);

static void apply(void)
{
	TVApplyConfig(pr.tv, pr.cfg);
	save();
}

/* --- the font ------------------------------------------------------------------ */

static void showFont(void)
{
	WMFont *font = WMCreateFont(pr.scr, pr.cfg->font ? pr.cfg->font : DEFAULT_FONT);
	char text[200];

	if (font == NULL) {
		WMSetButtonText(pr.fontB, pr.cfg->font ? pr.cfg->font : DEFAULT_FONT);
		return;
	}
	snprintf(text, sizeof(text), "%s %d", WMGetFontFamily(font), WMFontPixelSize(font));
	WMSetButtonText(pr.fontB, text);
	WMReleaseFont(font);
}

static void setFont(const char *name)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	setOwned(&pr.cfg->font, S_FONT, name);
	putString("font", name);
	if (ud)
		WMRemoveUDObjectForKey(ud, "fontSize");	/* the size is in font now */
	showFont();
	layoutPage();
	apply();
}

static void fontChosen(void *self, void *data)
{
	char *name = WMGetFontPanelFontName(pr.fontPanel);

	(void)self;
	(void)data;
	if (name && *name)
		setFont(name);
	free(name);
	WMHideFontPanel(pr.fontPanel);
}

static void fontClicked(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (pr.fontPanel == NULL)
		pr.fontPanel = WMGetFontPanel(pr.scr);
	if (pr.fontPanel == NULL)
		return;
	WMSetFontPanelFont(pr.fontPanel, pr.cfg->font ? pr.cfg->font : DEFAULT_FONT);
	WMSetFontPanelAction(pr.fontPanel, fontChosen, NULL);
	WMShowFontPanel(pr.fontPanel);
}

static void fontDefault(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	setFont(NULL);
}

/* --- the colors ---------------------------------------------------------------- */

static void showWell(WMColorWell *well, const char *value, const char *fallback)
{
	WMColor *c = value ? WMCreateNamedColor(pr.scr, value, True) : NULL;

	if (c == NULL)
		c = WMCreateNamedColor(pr.scr, fallback, True);
	WMSetColorWellColor(well, c);
	WMReleaseColor(c);
}

static void showColors(void)
{
	int i;

	showWell(pr.fg, pr.cfg->foreground, "#e5e5e5");
	showWell(pr.bg, pr.cfg->background, "black");
	showWell(pr.cursor, pr.cfg->cursorColor, pr.cfg->foreground ? pr.cfg->foreground : "#e5e5e5");
	for (i = 0; i < 16; i++)
		showWell(pr.colors[i], pr.cfg->colors[i], TVDefaultColors[i]);
}

/* the well's data: the slot of its string */
static void colorChanged(WMWidget *self, void *data)
{
	int slot = (int)(intptr_t)data;
	char *rgb = WMGetColorRGBDescription(WMGetColorWellColor((WMColorWell *)self));
	char key[24];
	const char **field;

	if (rgb == NULL)
		return;
	switch (slot) {
	case S_FG:
		field = &pr.cfg->foreground;
		snprintf(key, sizeof(key), "foreground");
		break;
	case S_BG:
		field = &pr.cfg->background;
		snprintf(key, sizeof(key), "background");
		break;
	case S_CURSOR:
		field = &pr.cfg->cursorColor;
		snprintf(key, sizeof(key), "cursorColor");
		break;
	default:
		field = &pr.cfg->colors[slot - S_COLOR0];
		snprintf(key, sizeof(key), "color%d", slot - S_COLOR0);
		break;
	}
	if (*field == NULL || strcasecmp(*field, rgb) != 0) {
		setOwned(field, slot, rgb);
		putString(key, rgb);
		apply();
	}
	wfree(rgb);
}

static void colorsDefault(WMWidget *self, void *data)
{
	char key[16];
	int i;

	(void)self;
	(void)data;
	setOwned(&pr.cfg->foreground, S_FG, NULL);
	setOwned(&pr.cfg->background, S_BG, NULL);
	setOwned(&pr.cfg->cursorColor, S_CURSOR, NULL);
	putString("foreground", NULL);
	putString("background", NULL);
	putString("cursorColor", NULL);
	for (i = 0; i < 16; i++) {
		setOwned(&pr.cfg->colors[i], S_COLOR0 + i, NULL);
		snprintf(key, sizeof(key), "color%d", i);
		putString(key, NULL);
	}
	showColors();
	apply();
}

static WMColorWell *well(WMBox *row, int slot)
{
	WMColorWell *w = WMCreateColorWell(row);

	WMSetWidgetPreferredSize(w, WELL_W, WELL_H);
	WMSetColorWellAction(w, colorChanged, (void *)(intptr_t)slot);
	WMAddBoxWidget(row, w, False, False);
	return w;
}

/* a name and its well together, the name close to it */
static WMColorWell *namedWell(WMBox *row, const char *text, int slot)
{
	WMBox *pair = WMCreateRowBox(row);
	WMLabel *l = WMCreateLabel(pair);

	WMSetBoxSpacing(pair, WMSmallSpacing);
	WMSetLabelText(l, text);
	WMAddBoxWidget(pair, l, False, False);
	WMAddBoxWidget(row, pair, False, False);
	return well(pair, slot);
}

/* --- switches, choices, the scrollback ------------------------------------------- */

/*
 * The bar's side, style and showing: the system's (Windows in WPrefs),
 * shown but not to be changed here, or the terminal's own; none of them
 * without the bar.
 */
static void showScrollBar(void)
{
	TermConfig *c = pr.cfg;
	Bool sys = c->scrollBarSystem;
	Bool own = c->scrollBar && !sys;

	WMSetPopUpButtonSelectedItem(pr.side, (sys ? !WMDefaultScrollersOnLeft(pr.scr) : c->scrollBarRight) ? 0 : 1);
	WMSetPopUpButtonSelectedItem(pr.style, sys ? WMGetDefaultScrollerStyle(pr.scr) == WSMacStyle :
				     c->scrollStyle && strcmp(c->scrollStyle, "macos") == 0);
	WMSetPopUpButtonSelectedItem(pr.shown, (sys ? WMDefaultScrollersAlwaysShown(pr.scr) : c->scrollBarPinned) ? 1 : 0);
	WMSetButtonEnabled(pr.system, c->scrollBar);
	WMSetPopUpButtonEnabled(pr.side, own);
	WMSetPopUpButtonEnabled(pr.style, own);
	WMSetPopUpButtonEnabled(pr.shown, own);
}

/* changed in WPrefs: the system's shown (the terminal follows them by itself) */
static void systemScrollersChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	if (pr.cfg->scrollBarSystem)
		showScrollBar();
}

static void switched(WMWidget *self, void *data)
{
	const char *key = data;
	Bool on = WMGetButtonSelected((WMButton *)self) != 0;
	TermConfig *c = pr.cfg;

	if (strcmp(key, "cursorBlink") == 0)
		c->cursorBlink = on;
	else if (strcmp(key, "visualBell") == 0)
		c->visualBell = on;
	else if (strcmp(key, "scrollBar") == 0)
		c->scrollBar = on;
	else if (strcmp(key, "scrollBarSystem") == 0)
		c->scrollBarSystem = on;
	else if (strcmp(key, "scrollTtyOutput") == 0)
		c->scrollTtyOutput = on;
	else if (strcmp(key, "scrollTtyKeypress") == 0)
		c->scrollTtyKeypress = on;
	else if (strcmp(key, "unlimitedScrollback") == 0)
		c->unlimitedScrollback = on;
	putBool(key, on);
	if (strcmp(key, "unlimitedScrollback") == 0) {
		/* every line kept: no length to give; only the next windows, as the length */
		WMSetTextFieldEditable(pr.saveLines, !on);
		save();
		return;
	}
	if (strcmp(key, "scrollBar") == 0 || strcmp(key, "scrollBarSystem") == 0)
		showScrollBar();
	apply();
}

/* a switch: at the left edge under the title of its section, or after a row's control */
static WMButton *toggle(WMBox *box, const char *text, const char *key, Bool value)
{
	WMButton *b = WMCreateButton(box, WBTSwitch);

	WMSetButtonText(b, text);
	WMSetButtonSelected(b, value);
	WMSetButtonAction(b, switched, (void *)key);
	WMAddBoxWidget(box, b, False, False);
	return b;
}

static void shapeChosen(WMWidget *self, void *data)
{
	static const char *const names[] = { "block", "underline", "bar" };
	int i = WMGetPopUpButtonSelectedItem((WMPopUpButton *)self);

	(void)data;
	if (i < 0 || i > 2)
		return;
	pr.cfg->cursorShape = i;
	putString("cursorShape", names[i]);
	apply();
}

static void sideChosen(WMWidget *self, void *data)
{
	(void)data;
	pr.cfg->scrollBarRight = WMGetPopUpButtonSelectedItem((WMPopUpButton *)self) == 0;
	putBool("scrollBar_right", pr.cfg->scrollBarRight);
	apply();
}

static void styleChosen(WMWidget *self, void *data)
{
	const char *style = WMGetPopUpButtonSelectedItem((WMPopUpButton *)self) == 1 ? "macos" : "nextstep";

	(void)data;
	setOwned(&pr.cfg->scrollStyle, S_STYLE, style);
	putString("scrollStyle", style);
	apply();
}

static void shownChosen(WMWidget *self, void *data)
{
	(void)data;
	pr.cfg->scrollBarPinned = WMGetPopUpButtonSelectedItem((WMPopUpButton *)self) == 1;
	putBool("scrollBarPinned", pr.cfg->scrollBarPinned);
	apply();
}

/* only the next windows: the scrollback of this one keeps its length */
static void saveLinesEdited(void *observer, WMNotification *n)
{
	char *text = WMGetTextFieldText(pr.saveLines);
	char *end;
	long v = strtol(text ? text : "", &end, 10);
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	char shown[32];

	(void)observer;
	(void)n;
	if (text && *text && *end == '\0' && v >= 0 && v <= 1000000 && ud) {
		pr.cfg->saveLines = (int)v;
		WMSetUDIntegerForKey(ud, (int)v, "saveLines");
		save();
	}
	snprintf(shown, sizeof(shown), "%d", pr.cfg->saveLines);
	WMSetTextFieldText(pr.saveLines, shown);
	wfree(text);
}

/* --- the window ------------------------------------------------------------------ */

/* a section: its title a little larger and bold, a groove across the column under it */
static void heading(WMBox *box, const char *text, Bool first)
{
	WMLabel *l = WMCreateLabel(box);
	WMFont *sys = WMDefaultSystemFont(pr.scr);
	WMFont *bold = WMBoldSystemFontOfSize(pr.scr, sys ? WMFontPixelSize(sys) + 2 : 15);
	WMFrame *line;

	if (!first)
		WMAddBoxSpace(box, WMLargeSpacing, False);
	WMSetLabelText(l, text);
	if (bold)
		WMSetLabelFont(l, bold);
	WMReleaseFont(bold);
	WMReleaseFont(sys);
	WMAddBoxWidget(box, l, False, False);
	line = WMCreateFrame(box);
	WMSetFrameRelief(line, WRGroove);
	WMSetWidgetPreferredSize(line, 1, 2);
	WMAddBoxWidget(box, line, False, True);
	WMAddBoxSpace(box, WMSmallSpacing, False);
}

/* a row of a section: its name at the left edge, as the title, what it sets after */
static WMBox *labeledRow(WMBox *box, const char *text)
{
	WMBox *row = WMCreateRowBox(box);
	WMLabel *l = WMCreateLabel(row);

	WMSetBoxSpacing(row, WMLargeSpacing);
	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WALeft);
	WMAddBoxWidget(row, l, False, False);
	if (pr.nlabels < MAX_LABELS)
		pr.labels[pr.nlabels++] = l;
	WMAddBoxWidget(box, row, False, True);
	return row;
}

/* a name inside a row, before its control, a little apart from the one before */
static void inlineLabel(WMBox *row, const char *text)
{
	WMLabel *l = WMCreateLabel(row);

	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WARight);
	WMAddBoxWidget(row, l, False, False);
}

/* the names of the rows in one column at the left, the controls lined up after it */
static void alignLabels(void)
{
	unsigned widest = 0;
	int i;

	for (i = 0; i < pr.nlabels; i++) {
		WMSetWidgetPreferredSize(pr.labels[i], 0, 0);
		widest = WMAX(widest, WMGetWidgetPreferredSize(pr.labels[i]).width);
	}
	for (i = 0; i < pr.nlabels; i++)
		WMSetWidgetPreferredSize(pr.labels[i], widest, 0);
}

/*
 * The column follows the window: as wide as the window lets it, from what
 * its texts need up to COLUMN_MAX_LETTERS, centered in a wider one (a
 * maximized window); a narrower or shorter window scrolls it, the scroll
 * bars over its edges, shown only as the pointer reaches them.
 */
static void layoutPage(void)
{
	WMRect visible;
	WMSize need;
	WMFont *font;
	int maxW, colW, pageW, colH, m = WMDefaultMargin;

	if (pr.scroll == NULL || pr.laying)
		return;
	pr.laying = True;
	visible = WMGetScrollViewVisibleRect(pr.scroll);
	need = WMGetWidgetPreferredSize(pr.column);
	font = WMDefaultSystemFont(pr.scr);
	maxW = WMAX((int)need.width, WMLettersWidth(font, COLUMN_MAX_LETTERS));
	WMReleaseFont(font);
	colW = WMIN(WMAX((int)visible.size.width - 2 * m, (int)need.width), maxW);
	pageW = WMAX((int)visible.size.width, colW + 2 * m);
	colH = (int)WMGetWidgetHeightForWidth(pr.column, (unsigned)colW);
	if (colH < (int)need.height)
		colH = (int)need.height;
	WMResizeWidget(pr.page, (unsigned)pageW, (unsigned)(colH + 2 * m));
	WMMoveWidget(pr.column, (pageW - colW) / 2, m);
	WMResizeWidget(pr.column, (unsigned)colW, (unsigned)colH);
	WMRelayoutBox(pr.column);
	pr.laying = False;
}

static void scrollResized(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	layoutPage();
}

static WMPopUpButton *choice(WMBox *row, const char *const *items, int count, int selected, WMAction *action)
{
	WMPopUpButton *p = WMCreatePopUpButton(row);
	int i;

	for (i = 0; i < count; i++)
		WMAddPopUpButtonItem(p, items[i]);
	WMSetPopUpButtonSelectedItem(p, selected);
	WMSetPopUpButtonAction(p, action, NULL);
	WMAddBoxWidget(row, p, False, False);
	return p;
}

static void closePrefs(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (pr.fontPanel)
		WMHideFontPanel(pr.fontPanel);
	WMUnmapWidget(pr.win);
}

static void makeWindow(void)
{
	const char *shapes[] = { _("Block"), _("Underline"), _("Bar") };
	const char *sides[] = { _("Right"), _("Left") };
	const char *styles[] = { "NeXTSTEP", "macOS" };
	const char *showings[] = { _("When scrolling, over the text"), _("Always, in its own column") };
	WMBox *outer, *bottom, *col, *row, *wells;
	WMFrame *line;
	WMButton *b;
	WMFont *font;
	WMSize need;
	char text[32];
	int i;

	pr.win = WMCreateWindow(pr.scr, "wterm-preferences");
	WMSetWindowTitle(pr.win, _("WTerm Preferences"));
	WMSetWindowCloseAction(pr.win, closePrefs, NULL);

	/* the options scroll from edge to edge; Close stays under them */
	outer = WMCreateColumnBox(pr.win);
	WMSetBoxSpacing(outer, 0);
	WMSetWindowLayout(pr.win, outer);
	pr.scroll = WMCreateScrollView(outer);
	WMSetScrollViewRelief(pr.scroll, WRFlat);
	WMSetScrollViewHasVerticalScroller(pr.scroll, True);
	WMSetScrollViewHasHorizontalScroller(pr.scroll, True);
	WMSetWidgetPreferredSize(pr.scroll, 240, 160);	/* the smallest: the rest scrolls */
	WMAddBoxWidget(outer, pr.scroll, True, True);
	pr.page = WMCreateFrame(pr.win);
	WMSetFrameRelief(pr.page, WRFlat);
	pr.column = col = WMCreateColumnBox(pr.page);
	WMSetBoxSpacing(col, WMCompactSpacing);
	WMMapWidget(col);

	/* the text */
	heading(col, _("Text"), True);
	row = labeledRow(col, _("Font"));
	pr.fontB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonAction(pr.fontB, fontClicked, NULL);
	WMAddBoxWidget(row, pr.fontB, True, True);
	showFont();
	b = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(b, _("Default"));
	WMSetButtonAction(b, fontDefault, NULL);
	WMAddBoxWidget(row, b, False, False);

	/* the cursor and the bell */
	heading(col, _("Cursor"), False);
	row = labeledRow(col, _("Shape"));
	pr.shape = choice(row, shapes, 3, pr.cfg->cursorShape % 3, shapeChosen);
	pr.blink = toggle(row, _("Blinking"), "cursorBlink", pr.cfg->cursorBlink);
	pr.visualBell = toggle(col, _("Flash the window instead of beeping"), "visualBell", pr.cfg->visualBell);

	/* scrolling */
	heading(col, _("Scrolling"), False);
	pr.scrollBar = toggle(col, _("Scroll bar"), "scrollBar", pr.cfg->scrollBar);
	pr.system = toggle(col, _("As the system's (Windows in WPrefs)"), "scrollBarSystem", pr.cfg->scrollBarSystem);
	row = labeledRow(col, _("Position"));
	pr.side = choice(row, sides, 2, 0, sideChosen);
	inlineLabel(row, _("Style"));
	pr.style = choice(row, styles, 2, 0, styleChosen);
	row = labeledRow(col, _("Show it"));
	pr.shown = choice(row, showings, 2, 0, shownChosen);
	showScrollBar();
	WMAddNotificationObserver(systemScrollersChanged, NULL, WMScrollerDefaultsDidChangeNotification, pr.scr);
	pr.ttyOutput = toggle(col, _("Scroll to the bottom on output"), "scrollTtyOutput", pr.cfg->scrollTtyOutput);
	pr.ttyKeypress = toggle(col, _("Scroll to the bottom on a key press"), "scrollTtyKeypress",
				pr.cfg->scrollTtyKeypress);
	row = labeledRow(col, _("Scrollback lines"));
	pr.saveLines = WMCreateTextField(row);
	snprintf(text, sizeof(text), "%d", pr.cfg->saveLines);
	WMSetTextFieldText(pr.saveLines, text);
	WMSetTextFieldAlignment(pr.saveLines, WARight);
	font = WMDefaultSystemFont(pr.scr);
	WMSetWidgetPreferredSize(pr.saveLines, (unsigned)WMLettersWidth(font, 8), 0);
	WMReleaseFont(font);
	WMAddBoxWidget(row, pr.saveLines, False, False);
	pr.unlimited = toggle(row, _("Unlimited"), "unlimitedScrollback", pr.cfg->unlimitedScrollback);
	WMSetTextFieldEditable(pr.saveLines, !pr.cfg->unlimitedScrollback);
	WMAddNotificationObserver(saveLinesEdited, NULL, WMTextDidEndEditingNotification, pr.saveLines);

	/* the colors */
	heading(col, _("Colors"), False);
	/*
	 * Text, background and cursor in one row, each name next to its well,
	 * centered in the window (a space as wide as Default Colors on the
	 * left balances the button on the right); a line, then the palette.
	 */
	row = WMCreateRowBox(col);
	WMSetBoxSpacing(row, WMLargeSpacing);
	WMAddBoxWidget(col, row, False, True);
	b = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(b, _("Default Colors"));
	WMSetButtonAction(b, colorsDefault, NULL);
	WMAddBoxSpace(row, (int)WMGetWidgetPreferredSize(b).width, False);
	WMAddBoxSpace(row, 0, True);
	pr.fg = namedWell(row, _("Text"), S_FG);
	pr.bg = namedWell(row, _("Background"), S_BG);
	pr.cursor = namedWell(row, _("Cursor"), S_CURSOR);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(row, b, False, False);
	font = WMDefaultSystemFont(pr.scr);
	WMAddBoxSpace(col, (int)WMFontHeight(font), False);
	WMReleaseFont(font);
	row = labeledRow(col, _("Palette"));
	wells = WMCreateColumnBox(row);
	WMSetBoxSpacing(wells, WMSmallSpacing);
	WMAddBoxWidget(row, wells, False, False);
	for (i = 0; i < 16; i++) {
		if (i % 8 == 0) {
			WMBox *r = WMCreateRowBox(wells);

			WMSetBoxSpacing(r, WMSmallSpacing);
			WMAddBoxWidget(wells, r, False, False);
			row = r;
		}
		pr.colors[i] = well(row, S_COLOR0 + i);
	}
	showColors();
	alignLabels();

	/* a groove, then Close at the bottom right, whatever the size of the window */
	line = WMCreateFrame(outer);
	WMSetFrameRelief(line, WRGroove);
	WMSetWidgetPreferredSize(line, 1, 2);
	WMAddBoxWidget(outer, line, False, True);
	bottom = WMCreateRowBox(outer);
	WMSetBoxBorderWidth(bottom, WMDefaultSpacing);
	WMAddBoxSpace(bottom, 0, True);
	b = WMCreateButton(bottom, WBTMomentaryPush);
	WMSetButtonText(b, _("Close"));
	WMSetButtonAction(b, closePrefs, NULL);
	WMSetButtonKeyEquivalent(b, WK_Escape, 0);
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetWidgetPreferredSize(b).width), 0);
	WMAddBoxWidget(bottom, b, False, False);
	WMAddBoxWidget(outer, bottom, False, True);

	WMSetScrollViewContentView(pr.scroll, WMWidgetView(pr.page));
	WMSetViewNotifySizeChanges(WMWidgetView(pr.scroll), True);
	WMAddNotificationObserver(scrollResized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(pr.scroll));

	/* at first as wide as the options need, and some 34 lines of text tall: the rest scrolls */
	need = WMGetWidgetPreferredSize(col);
	font = WMDefaultSystemFont(pr.scr);
	WMResizeWidget(pr.win, need.width + 2 * WMDefaultMargin,
		       (unsigned)WMIN((int)need.height + 2 * WMDefaultMargin, 34 * (int)WMFontHeight(font)) +
		       WMGetWidgetPreferredSize(bottom).height + 2);
	WMReleaseFont(font);
	WMRealizeWidget(pr.win);
	WMMapSubwidgets(pr.win);
	layoutPage();
}

void PrefsShow(WMScreen *scr, TermView *tv, TermConfig *cfg)
{
	pr.tv = tv;
	pr.cfg = cfg;
	pr.scr = scr;
	if (pr.win == NULL)
		makeWindow();
	WMMapWidget(pr.win);
	WMRaiseWidget(pr.win);
}
