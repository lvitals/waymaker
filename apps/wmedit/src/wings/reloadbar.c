/*
 * reloadbar.c -- File Changed in wmedit: a bar over the text, where the
 * Find bar is, saying that another program changed the file, with Reload
 * (reads it again) and Keep (closes the bar). It asks what the File
 * Changed alert asked, in the window instead of a panel over it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdio.h>

static WMBox *bar;
static WMLabel *message;
static WMButton *reloadButton, *keepButton;

static void hide(void)
{
	WMUnmapWidget(bar);
	WMRelayoutWindow(win);
}

static void reloadPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	hide();
	if (docs && D->path && !buf_dirty(B))
		doc_reload(D->path);
	app_update();
}

static void keepPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	hide();
	app_update();
}

static WMButton *pushButton(const char *title, WMAction *action)
{
	WMButton *b = WMCreateButton(bar, WBTMomentaryPush);

	WMSetButtonText(b, title);
	WMSetButtonAction(b, action, NULL);
	WMAddBoxWidget(bar, b, False, False);
	return b;
}

/* <name> was changed by another program. Do you want to reload it?  Reload  Keep */
WMWidget *reloadbar_create(WMWidget *parent)
{
	bar = WMCreateRowBox(parent);
	WMSetBoxBorderWidth(bar, WMSmallSpacing);
	WMSetBoxSpacing(bar, WMSmallSpacing);
	message = WMCreateLabel(bar);
	WMAddBoxWidget(bar, message, True, True);
	reloadButton = pushButton(_("Reload"), reloadPushed);
	keepButton = pushButton(_("Keep"), keepPushed);
	WMMapSubwidgets(bar);
	return bar;
}

void ask_reload(void)
{
	char msg[sizeof(D->name) + 96];

	if (docs == 0 || D->path == 0 || buf_dirty(B))
		return;
	snprintf(msg, sizeof(msg), _("%s was changed by another program. Do you want to reload it?"), D->name);
	WMSetLabelText(message, msg);
	WMMapWidget(bar);
	WMRelayoutWindow(win);
}

WMButton *reloadbar_reload(void)
{
	return bar && WMWidgetIsMapped(bar) ? reloadButton : NULL;
}

WMButton *reloadbar_keep(void)
{
	return bar && WMWidgetIsMapped(bar) ? keepButton : NULL;
}
