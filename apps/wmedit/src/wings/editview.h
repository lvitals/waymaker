/*
 * editview.h -- the text area of wmedit: a libwings widget showing the
 * active document of the text layer
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMEDIT_EDITVIEW_H
#define WMEDIT_EDITVIEW_H

#include <WINGs/WINGs.h>

#include "../text/text.h"

typedef struct EditView EditView;

EditView *EVCreate(WMWidget *parent);
WMView *EVView(EditView *ev);
/* the text, the view or the options changed: laid out and painted again,
 * the scrollers set */
void EVUpdate(EditView *ev);
/* the font of the text (retained); the system's monospaced one: NULL */
void EVSetFont(EditView *ev, WMFont *font);
WMFont *EVFont(EditView *ev);
/* the colours of the text */
void EVSetPalette(EditView *ev, const struct palette *pal);
/* a command of the menus its keys are (A_*): done by the window */
void EVSetCommandAction(EditView *ev, void (*action)(int command, void *data), void *data);
/* something changed (a key, the mouse): the window shows it */
void EVSetChangeAction(EditView *ev, void (*action)(EditView *ev, void *data), void *data);
/* the right button at x, y of the screen: the window's context menu */
void EVSetContextAction(EditView *ev, void (*action)(EditView *ev, int x, int y, void *data),
			void *data);
/* Ctrl and the wheel: a zoom in (1) or out (-1), the window's to do (its
 * keys, Ctrl + - 0, are the window's: libwings' zoom of a window) */
void EVSetZoomAction(EditView *ev, void (*action)(EditView *ev, int direction, void *data), void *data);
/* where the cursor is on the screen: the bottom left of its character */
WMPoint EVCursorScreenPosition(EditView *ev);
/* a column and a row of the text, in pixels */
void EVCellSize(EditView *ev, int *width, int *height);
/* a key as the text layer tells keys (text.h): its modifiers (KM_*) and
 * its character or KC_* key (0: none of them) */
/* a colour of the palette (0xRRGGBB) */
WMColor *EVCreateColour(WMScreen *scr, unsigned long rgb);
int EVKeyMods(unsigned state);
unsigned long EVKey(unsigned keysym);

#endif
