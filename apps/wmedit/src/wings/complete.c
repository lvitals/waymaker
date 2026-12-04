/*
 * complete.c -- Complete Word in wmedit: the words of the document that
 * start as the one typed (the text layer's complete.c), a menu under the
 * cursor; the one chosen takes the place of the word typed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdint.h>

static WMMenu *words;

static void taken(void *self, void *data)
{
	(void)self;
	if (complete_open())
		complete_take((int)(intptr_t)data);
	app_update_now();
}

/* the menu closes before the entry chosen runs: the list let go after it */
static void closeWhenIdle(void *data)
{
	(void)data;
	if (complete_open())
		complete_close();
	app_update();
}

static void closed(WMMenu *menu, void *data)
{
	(void)menu;
	(void)data;
	WMAddIdleHandler(closeWhenIdle, NULL);
}

void complete_show(void)
{
	WMPoint at;
	int i;

	if (!complete_open())
		return;
	if (words == NULL) {
		words = WMCreateMenu(scr, NULL);
		WMSetMenuCloseAction(words, closed, NULL);
	}
	WMRemoveAllMenuItems(words);
	for (i = 0; i < complete_count(); i++)
		WMAddMenuItem(words, complete_word(i), taken, (void *)(intptr_t)i);
	WMMenuChanged(words);
	at = EVCursorScreenPosition(editor);
	WMPopUpMenuForKeyboard(words, EVView(editor), at.x, at.y);
}
