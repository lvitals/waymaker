/*
 * statusbar.c -- the status bar of wmedit: the language; the newlines (a
 * button that switches them); the encoding (a button: Reopen with or
 * Convert to another); the indentation (a button: a menu of tabs or
 * spaces and their width); the line and column; OVR (a button that ends
 * it); the project (a button: Open Project Folder); the name of the file
 * (a button: Go to File)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WIDTHS	8	/* the widths of a tab offered */

static WMBox *bar;
static WMLabel *language, *place;
static WMButton *newlines, *encoding, *indent, *overtype, *project, *file;
static WMMenu *indentMenu;

static void setText(WMButton *b, const char *text)
{
	char *was = WMGetButtonText(b);

	if (was && strcmp(was, text) == 0)
		return;
	WMSetButtonText(b, text);
}

static void setLabel(WMLabel *l, const char *text)
{
	char *was = WMGetLabelText(l);

	if (was && strcmp(was, text) == 0)
		return;
	WMSetLabelText(l, text);
}

static void show(WMWidget *w, Bool flag)
{
	if (flag)
		WMMapWidget(w);
	else
		WMUnmapWidget(w);
}

void statusbar_update(void)
{
	char text[PATH_MAX_ + 64];

	show(bar, docs != 0);
	if (docs == 0) {
		WMRelayoutBox(bar);
		return;
	}
	setLabel(language, lang_name(D->lang));
	setText(newlines, B->crlf ? "CRLF" : "LF");
	setText(encoding, enc_name(B->enc));
	snprintf(text, sizeof(text), B->tabs ? _("Tabs: %d") : _("Spaces: %d"), B->tabsize);
	setText(indent, text);
	cursor_place(text);
	setLabel(place, text);
	show(overtype, D->overtype);
	show(project, project_name[0] != 0);
	setText(project, project_name);
	if (ndocs > 1)
		snprintf(text, sizeof(text), "%s%s + %d", buf_dirty(B) ? "\xe2\x97\x8f " : "", D->name, ndocs - 1);
	else
		snprintf(text, sizeof(text), "%s%s", buf_dirty(B) ? "\xe2\x97\x8f " : "", D->name);
	setText(file, text);
	WMRelayoutBox(bar);
	bar_stale = 0;
}

/* ------------------------------------------------------------------ */
/* The buttons                                                        */
/* ------------------------------------------------------------------ */

static void switchNewlines(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (docs)
		doc_newlines(!B->crlf);
	app_update_now();
}

static void chooseEncoding(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	ask_encoding();
}

static void endOvertype(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (docs)
		D->overtype = 0;
	app_update_now();
}

static void openFolder(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	ask_folder();
}

static void gotoFile(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	ask_gotofile();
}

/* the indentation menu: tabs (0) or spaces (1), then a width (2 + n) */
static void indentChosen(void *self, void *data)
{
	int k = (int)(intptr_t)data;

	(void)self;
	if (docs == 0)
		return;
	if (k < 2)
		doc_indent(k == 0, B->tabsize);
	else
		doc_indent(B->tabs, k - 1);
	app_update_now();
}

static void indentRefresh(WMMenu *m, void *data)
{
	int i;

	(void)data;
	if (docs == 0)
		return;
	WMSetMenuItemState(WMGetMenuItemAt(m, 0), B->tabs);
	WMSetMenuItemState(WMGetMenuItemAt(m, 1), !B->tabs);
	for (i = 1; i <= WIDTHS; i++)	/* after the line */
		WMSetMenuItemState(WMGetMenuItemAt(m, 2 + i), B->tabsize == i);
}

static void chooseIndent(WMWidget *w, void *data)
{
	WMView *v = WMWidgetView(w);
	WMPoint at = WMGetViewScreenPosition(v);

	(void)data;
	WMPopUpMenuAbove(indentMenu, v, at.x, at.y);	/* over the button, at any zoom */
}

static WMMenu *makeIndentMenu(void)
{
	WMMenu *m = WMCreateMenu(scr, NULL);
	const char *tabs = _("Indent Using Tabs"), *spaces = _("Indent Using Spaces");
	char text[32];
	int i;

	WMSetMenuItemMnemonic(WMAddMenuItem(m, tabs, indentChosen, (void *)0), menus_letter(tabs, 'T'));
	WMSetMenuItemMnemonic(WMAddMenuItem(m, spaces, indentChosen, (void *)1), menus_letter(spaces, 'S'));
	WMAddMenuSeparator(m);
	for (i = 1; i <= WIDTHS; i++) {
		snprintf(text, sizeof(text), _("Width: %d"), i);
		WMAddMenuItem(m, text, indentChosen, (void *)(intptr_t)(i + 1));
	}
	WMSetMenuShowsIndicators(m, True);
	WMSetMenuFillAction(m, indentRefresh, NULL);
	return m;
}

/* flat; held, lit as a menu's entry, its text where it was (a pushed
 * relief would move it, and wrap a text measured to the pixel) */
static WMButton *button(WMBox *box, WMAction *action)
{
	WMButton *b = WMCreateButton(box, WBTMomentaryLight);

	WMSetButtonBordered(b, False);
	WMSetButtonAction(b, action, NULL);
	WMAddBoxWidget(box, b, False, False);
	return b;
}

static WMLabel *label(WMBox *box)
{
	WMLabel *l = WMCreateLabel(box);

	WMAddBoxWidget(box, l, False, False);
	return l;
}

WMWidget *statusbar_create(WMWidget *parent)
{
	bar = WMCreateRowBox(parent);
	WMSetBoxBorderWidth(bar, WMTightSpacing);
	WMSetBoxSpacing(bar, WMDefaultSpacing);
	language = label(bar);
	newlines = button(bar, switchNewlines);
	encoding = button(bar, chooseEncoding);
	indent = button(bar, chooseIndent);
	place = label(bar);
	overtype = button(bar, endOvertype);
	WMSetButtonText(overtype, "OVR");
	WMAddBoxSpace(bar, 0, True);	/* the project and the file at the right */
	project = button(bar, openFolder);
	file = button(bar, gotoFile);
	indentMenu = makeIndentMenu();
	WMMapSubwidgets(bar);
	return bar;
}

WMWidget *statusbar_widget(int which)
{
	switch (which) {
	case SB_LANGUAGE: return language;
	case SB_NEWLINES: return newlines;
	case SB_ENCODING: return encoding;
	case SB_INDENT: return indent;
	case SB_PLACE: return place;
	case SB_OVERTYPE: return overtype;
	case SB_PROJECT: return project;
	case SB_FILE: return file;
	}
	return NULL;
}

WMMenu *statusbar_indent_menu(void)
{
	return indentMenu;
}

void statusbar_focus(void)
{
	WMSetFocusToWidget(file);
}
