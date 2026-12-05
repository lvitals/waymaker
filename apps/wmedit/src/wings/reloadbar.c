/*
 * reloadbar.c -- File Changed in wmedit: a bar over the text, where the
 * Find bar is, saying that another program changed the file, with Reload
 * (reads it again) and Keep (closes the bar). It asks what the File
 * Changed alert asked, in the window instead of a panel over it.
 *
 * Each document changed is asked about on its own: the bar shows the
 * active one's question, and goes when another tab is shown and comes
 * back with its document, until it is answered. A document asked about
 * is left out while it has unsaved changes (Reload could not read it
 * again), as the alert did, and forgotten when it is closed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdio.h>
#include <stdlib.h>

static WMBox *bar;
static WMLabel *message;
static WMButton *reloadButton, *keepButton;
/* the documents asked about, not answered yet */
static struct doc **asked;
static int nasked, askedCap;

static int isOpen(const struct doc *d)
{
	const struct doc *o;

	for (o = docs; o; o = o->next)
		if (o == d)
			return 1;
	return 0;
}

/* still asked: open (the memory of a closed one may be another's now:
 * that one was never told, warned 0), told and not read again */
static int pending(const struct doc *d)
{
	return isOpen(d) && d->path && d->warned != 0;
}

static void forget(const struct doc *d)
{
	int i;

	for (i = 0; i < nasked; i++)
		if (asked[i] == d) {
			asked[i] = asked[--nasked];
			return;
		}
}

static int isAsked(const struct doc *d)
{
	int i;

	for (i = 0; i < nasked; i++)
		if (asked[i] == d)
			return 1;
	return 0;
}

/* the bar: the active document's question, if it has one */
void reloadbar_update(void)
{
	char msg[sizeof(D->name) + 96];
	Bool show;
	int i;

	if (bar == NULL)
		return;
	for (i = 0; i < nasked; )
		if (!pending(asked[i]))
			asked[i] = asked[--nasked];
		else
			i++;
	show = docs && isAsked(D) && !buf_dirty(B);
	if (show) {
		snprintf(msg, sizeof(msg), _("%s was changed by another program. Do you want to reload it?"), D->name);
		WMSetLabelText(message, msg);
	}
	if (show != WMWidgetIsMapped(bar)) {
		if (show)
			WMMapWidget(bar);
		else
			WMUnmapWidget(bar);
		WMRelayoutWindow(win);
	}
}

static void reloadPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (docs) {
		forget(D);
		if (D->path && !buf_dirty(B))
			doc_reload(D->path);
	}
	reloadbar_update();
	app_update();
}

static void keepPushed(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (docs)
		forget(D);
	reloadbar_update();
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

/* the active document changed on the disk: asked in the bar */
void ask_reload(void)
{
	if (docs == 0 || D->path == 0 || buf_dirty(B))
		return;
	if (!isAsked(D)) {
		if (nasked == askedCap) {
			int cap = askedCap ? 2 * askedCap : 8;
			struct doc **n = realloc(asked, (size_t)cap * sizeof(*n));

			if (n == NULL)
				return;
			asked = n;
			askedCap = cap;
		}
		asked[nasked++] = D;
	}
	reloadbar_update();
}

WMButton *reloadbar_reload(void)
{
	return bar && WMWidgetIsMapped(bar) ? reloadButton : NULL;
}

WMButton *reloadbar_keep(void)
{
	return bar && WMWidgetIsMapped(bar) ? keepButton : NULL;
}
