/*
 * bidi.h -- the Unicode Bidirectional Algorithm inside libwings (private):
 * the table of classes, and the carets of a text in a font (shape.c). What
 * others use is in WBidi.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_BIDI_H
#define W_BIDI_H

#include <WINGs/WBidi.h>
#include <WINGs/WINGs.h>

typedef struct {
	unsigned lo, hi;
	unsigned char cls;	/* W_BidiClass */
} W_BidiRange;

extern const W_BidiRange W_BidiRanges[];	/* bidiclass.c (tools/genbidi): all but L */
extern const int W_BidiRangeCount;

/* where the caret before byte pos is drawn, from the start of the text, shaped (shape.c) */
int W_BidiCaretX(WMFont *font, const char *text, int length, int pos);
/* the byte offset of the caret position nearest to x */
int W_BidiOffsetAtX(WMFont *font, const char *text, int length, int x);

#endif
