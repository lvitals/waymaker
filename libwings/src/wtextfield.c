/*
 * wtextfield.c -- WMTextField: single line text entry
 *
 * Text is UTF-8; positions in the API are byte offsets that always fall on
 * character boundaries. Editing keys: arrows (Shift extends, Control moves
 * by word), Home/End, BackSpace/Delete (Control: word), Control-A select
 * all, Control-C/X/V clipboard, Control-K kill to end, Control-U kill to
 * start. Selecting text owns the primary selection; the middle button
 * pastes it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "bidi.h"
#include "grapheme.h"
#include "shape.h"

static WMSize preferredSize(WMWidget *w);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, NULL };

#include <ctype.h>
#include <stdint.h>

#define DEFAULT_WIDTH 60
#define DEFAULT_HEIGHT 20
#define CURSOR_BLINK_ON_DELAY 600
#define CURSOR_BLINK_OFF_DELAY 300
#define TEXT_MARGIN 3
#define ICON_PAD 4	/* an icon of the field (WMSetTextFieldIcon): this much at each side of it */

const char *WMTextDidChangeNotification = "WMTextDidChangeNotification";
const char *WMTextDidBeginEditingNotification = "WMTextDidBeginEditingNotification";
const char *WMTextDidEndEditingNotification = "WMTextDidEndEditingNotification";

typedef struct W_TextField {
	W_Class widgetClass;
	W_View *view;

	char *text;
	int textLen;	/* bytes */
	int bufferSize;

	int viewPosition;	/* first byte shown */
	int cursorPosition;	/* byte offset */
	WMRange selection;	/* count may be negative (anchor at position) */

	WMFont *font;
	char *placeholder;	/* shown dimmed while the field is empty (a hint: "Search") */
	WMTextFieldDelegate *delegate;
	WMAction *action;	/* WMSetTextFieldAction: each change */
	void *clientData;
	WMHandlerID timerID;	/* cursor blink */
	struct W_TextField *nextField;
	struct W_TextField *prevField;
	struct {
		WMPixmap *pixmap;
		WMAction *action;
		void *clientData;
	} icons[2];	/* WTFIconStart, WTFIconEnd */
	int pressedIcon;	/* the icon a click began on, -1: none */

	struct {
		WMAlignment alignment;
		unsigned int bordered:1;
		unsigned int beveled:1;
		unsigned int enabled:1;
		unsigned int focused:1;
		unsigned int cursorOn:1;
		unsigned int secure:1;
		unsigned int notIllegalMovement:1;
		unsigned int pointerGrabbed:1;
		unsigned int waitingSelection:1;
	} flags;
} TextField;

static void paintTextField(WMView *view, WMPainter *p, void *data);

/* --- helpers ----------------------------------------------------------- */

static void notify(TextField *tPtr, const char *name, intptr_t movement)
{
	WMNotification *notif = WMCreateNotification(name, tPtr, (void *)movement);

	if (tPtr->delegate) {
		if (name == WMTextDidBeginEditingNotification && tPtr->delegate->didBeginEditing)
			tPtr->delegate->didBeginEditing(tPtr->delegate, notif);
		else if (name == WMTextDidChangeNotification && tPtr->delegate->didChange)
			tPtr->delegate->didChange(tPtr->delegate, notif);
		else if (name == WMTextDidEndEditingNotification && tPtr->delegate->didEndEditing)
			tPtr->delegate->didEndEditing(tPtr->delegate, notif);
	}
	if (name == WMTextDidChangeNotification && tPtr->action)
		tPtr->action(tPtr, tPtr->clientData);
	WMPostNotification(notif);
	WMReleaseNotification(notif);
}

static void redisplay(TextField *tPtr)
{
	W_InvalidateView(tPtr->view);
}

/* the string as displayed (bullets for secure fields): byte offsets of the
 * display string equal those of the text for non-secure fields only, so
 * secure fields convert through character counts */
static char *displayText(TextField *tPtr, int *len)
{
	if (!tPtr->flags.secure) {
		*len = tPtr->textLen;
		return tPtr->text;
	} else {
		size_t chars = wutf8_length(tPtr->text), i;
		char *s = wmalloc(chars * 3 + 1);

		for (i = 0; i < chars; i++)
			memcpy(s + i * 3, "\xe2\x80\xa2", 3);	/* bullet */
		*len = (int)(chars * 3);
		return s;
	}
}

/*
 * A secure field shows a disc for each letter, drawn (not a glyph of the
 * font, a dot of a few pixels): of a size that reads, after the height of
 * the font, round at any zoom; this far apart.
 */
#define BULLET_ADVANCE 0.62	/* of the font's height */
#define BULLET_RADIUS 0.2

static int bulletAdvance(TextField *tPtr)
{
	int a = (int)(WMFontHeight(tPtr->font) * BULLET_ADVANCE + 0.5);

	return a > 6 ? a : 6;
}

/* x position (relative to the text origin) of byte offset `pos` */
static int widthUpTo(TextField *tPtr, int from, int pos)
{
	if (!tPtr->flags.secure)
		return WMWidthOfString(tPtr->font, tPtr->text + from, pos - from);
	{
		char save = tPtr->text[pos];
		size_t chars;

		tPtr->text[pos] = 0;
		chars = wutf8_length(tPtr->text + from);
		tPtr->text[pos] = save;
		return (int)chars * bulletAdvance(tPtr);
	}
}

/* the discs of a secure field from the letter at viewPosition, from x */
static void paintBullets(TextField *tPtr, WMPainter *p, WMColor *color, int x, int y, int fh)
{
	int n = (int)wutf8_length(tPtr->text + tPtr->viewPosition), i, adv = bulletAdvance(tPtr);
	double r = fh * BULLET_RADIUS, cy = y + fh / 2.0;

	if (r < 2)
		r = 2;
	for (i = 0; i < n; i++) {
		double cx = x + i * adv + adv / 2.0;

		WMPaintCapsule(p, color, cx, cy, cx, cy, r);
	}
}

/* the room an icon of the field takes at its side, 0 without one */
static int iconSlot(TextField *tPtr, int where)
{
	return tPtr->icons[where].pixmap ? (int)WMGetPixmapSize(tPtr->icons[where].pixmap).width + 2 * ICON_PAD : 0;
}

/* the icon at x, -1: the text */
static int iconAt(TextField *tPtr, int x)
{
	int border = tPtr->flags.bordered ? 1 : 0, w = (int)tPtr->view->size.width;

	if (tPtr->icons[WTFIconStart].pixmap && x < border + iconSlot(tPtr, WTFIconStart))
		return WTFIconStart;
	if (tPtr->icons[WTFIconEnd].pixmap && x >= w - border - iconSlot(tPtr, WTFIconEnd))
		return WTFIconEnd;
	return -1;
}

static int textAreaWidth(TextField *tPtr)
{
	return (int)tPtr->view->size.width - 2 * TEXT_MARGIN - (tPtr->flags.bordered ? 2 : 0) -
		iconSlot(tPtr, WTFIconStart) - iconSlot(tPtr, WTFIconEnd);
}

/* the characters as a reader sees them (grapheme clusters): what the cursor moves over and the
 * keys delete, a letter with its accents, a flag, an emoji of several */
static int nextChar(TextField *tPtr, int pos)
{
	if (pos >= tPtr->textLen)
		return tPtr->textLen;
	return pos + wutf8_next_grapheme(tPtr->text + pos, (size_t)(tPtr->textLen - pos));
}

static int prevChar(TextField *tPtr, int pos)
{
	if (pos <= 0)
		return 0;
	return pos - wutf8_prev_grapheme(tPtr->text, (size_t)pos);
}

static Bool isWordByte(char c)
{
	return isalnum((unsigned char)c) || (unsigned char)c >= 0x80 || c == '_';
}

static int nextWord(TextField *tPtr, int pos)
{
	while (pos < tPtr->textLen && !isWordByte(tPtr->text[pos]))
		pos = nextChar(tPtr, pos);
	while (pos < tPtr->textLen && isWordByte(tPtr->text[pos]))
		pos = nextChar(tPtr, pos);
	return pos;
}

static int prevWord(TextField *tPtr, int pos)
{
	while (pos > 0 && !isWordByte(tPtr->text[prevChar(tPtr, pos)]))
		pos = prevChar(tPtr, pos);
	while (pos > 0 && isWordByte(tPtr->text[prevChar(tPtr, pos)]))
		pos = prevChar(tPtr, pos);
	return pos;
}

/* scrolls so that the cursor is visible */
static void ensureCursorVisible(TextField *tPtr)
{
	int area = textAreaWidth(tPtr);

	if (tPtr->cursorPosition < tPtr->viewPosition) {
		tPtr->viewPosition = tPtr->cursorPosition;
		return;
	}
	while (tPtr->viewPosition < tPtr->cursorPosition &&
	       widthUpTo(tPtr, tPtr->viewPosition, tPtr->cursorPosition) > area)
		tPtr->viewPosition = nextChar(tPtr, tPtr->viewPosition);
	/* when text was deleted, show as much as fits */
	while (tPtr->viewPosition > 0 &&
	       widthUpTo(tPtr, prevChar(tPtr, tPtr->viewPosition), tPtr->textLen) <= area)
		tPtr->viewPosition = prevChar(tPtr, tPtr->viewPosition);
}

/* Hebrew or Arabic in the text shown: drawn in its visual order, the caret placed in it (bidi.c) */
static Bool bidiShown(TextField *tPtr)
{
	return !tPtr->flags.secure && W_BidiNeeded(tPtr->text + tPtr->viewPosition, tPtr->textLen - tPtr->viewPosition);
}

/* where the caret at byte pos is, from the text origin: in the text as shaped and drawn (shape.c),
 * inside a ligature at its part */
static int caretX(TextField *tPtr, int pos)
{
	if (!tPtr->flags.secure)
		return W_BidiCaretX(tPtr->font, tPtr->text + tPtr->viewPosition, tPtr->textLen - tPtr->viewPosition,
				    pos - tPtr->viewPosition);
	return widthUpTo(tPtr, tPtr->viewPosition, pos);
}

static int textStartX(TextField *tPtr)
{
	int border = (tPtr->flags.bordered ? 1 : 0) + iconSlot(tPtr, WTFIconStart);
	int tw, area = textAreaWidth(tPtr);
	WMAlignment alignment = tPtr->flags.alignment;

	if (tPtr->viewPosition > 0)
		return border + TEXT_MARGIN;
	tw = widthUpTo(tPtr, 0, tPtr->textLen);
	if (tw >= area)
		return border + TEXT_MARGIN;
	/* text written from right to left starts at the right */
	if (alignment == WALeft && !tPtr->flags.secure &&
	    W_BidiParagraphLevel(tPtr->text, tPtr->textLen > 0 ? tPtr->textLen : 0) == 1)
		alignment = WARight;
	switch (alignment) {
	case WARight:
		return border + TEXT_MARGIN + area - tw;
	case WACenter:
		return border + TEXT_MARGIN + (area - tw) / 2;
	default:
		return border + TEXT_MARGIN;
	}
}

static int positionAtX(TextField *tPtr, int x)
{
	int pos = tPtr->viewPosition, px = textStartX(tPtr);

	if (!tPtr->flags.secure)	/* a caret of the text as drawn, at a cluster's start */
		return W_GraphemeStart(tPtr->text, tPtr->textLen,
				       pos + W_BidiOffsetAtX(tPtr->font, tPtr->text + pos, tPtr->textLen - pos, x - px));
	while (pos < tPtr->textLen) {
		int next = nextChar(tPtr, pos), w = widthUpTo(tPtr, pos, next);

		if (px + w / 2 > x)
			break;
		px += w;
		pos = next;
	}
	return pos;
}

static void normalizeSelection(WMRange *r, int *start, int *end)
{
	if (r->count >= 0) {
		*start = r->position;
		*end = r->position + r->count;
	} else {
		*start = r->position + r->count;
		*end = r->position;
	}
}

static Bool hasSelection(TextField *tPtr)
{
	return tPtr->selection.count != 0;
}

/* --- selection ownership --------------------------------------------- */

static WMData *convertPrimary(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	TextField *tPtr = cdata;
	int start, end;

	(void)view;
	(void)sel;
	(void)mime;
	if (tPtr->flags.secure)
		return NULL;
	normalizeSelection(&tPtr->selection, &start, &end);
	return WMCreateDataWithBytes(tPtr->text + start, (unsigned)(end - start));
}

static void lostPrimary(WMView *view, WMSelectionType sel, void *cdata)
{
	TextField *tPtr = cdata;

	(void)view;
	(void)sel;
	if (hasSelection(tPtr)) {
		tPtr->selection.count = 0;
		redisplay(tPtr);
	}
}

static WMSelectionProcs primaryProcs = { convertPrimary, lostPrimary, NULL };

static void ownPrimary(TextField *tPtr)
{
	if (hasSelection(tPtr) && !tPtr->flags.secure)
		WMCreateSelectionHandler(tPtr->view, WMSelectionPrimary, &primaryProcs, tPtr);
}

/* --- editing ---------------------------------------------------------- */

static void ensureBuffer(TextField *tPtr, int extra)
{
	if (tPtr->textLen + extra + 1 > tPtr->bufferSize) {
		tPtr->bufferSize = tPtr->textLen + extra + 1 + 32;
		tPtr->text = wrealloc(tPtr->text, (size_t)tPtr->bufferSize);
	}
}

static void insertText(TextField *tPtr, const char *text, int position)
{
	int len;

	if (text == NULL)
		return;
	len = (int)strlen(text);
	if (position < 0 || position > tPtr->textLen)
		position = tPtr->textLen;
	ensureBuffer(tPtr, len);
	memmove(tPtr->text + position + len, tPtr->text + position,
		(size_t)(tPtr->textLen - position + 1));
	memcpy(tPtr->text + position, text, (size_t)len);
	tPtr->textLen += len;
	if (tPtr->cursorPosition >= position)
		tPtr->cursorPosition += len;
}

static void deleteRange(TextField *tPtr, int start, int end)
{
	if (start < 0)
		start = 0;
	if (end > tPtr->textLen)
		end = tPtr->textLen;
	if (end <= start)
		return;
	memmove(tPtr->text + start, tPtr->text + end, (size_t)(tPtr->textLen - end + 1));
	tPtr->textLen -= end - start;
	if (tPtr->cursorPosition > end)
		tPtr->cursorPosition -= end - start;
	else if (tPtr->cursorPosition > start)
		tPtr->cursorPosition = start;
	if (tPtr->viewPosition > tPtr->textLen)
		tPtr->viewPosition = tPtr->textLen;
}

static Bool deleteSelection(TextField *tPtr)
{
	int start, end;

	if (!hasSelection(tPtr))
		return False;
	normalizeSelection(&tPtr->selection, &start, &end);
	deleteRange(tPtr, start, end);
	tPtr->cursorPosition = start;
	tPtr->selection.position = start;
	tPtr->selection.count = 0;
	return True;
}

static void textChanged(TextField *tPtr)
{
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
	notify(tPtr, WMTextDidChangeNotification, 0);
}

/* --- cursor blink ------------------------------------------------------ */

static void blinkCursor(void *data)
{
	TextField *tPtr = data;

	tPtr->flags.cursorOn = !tPtr->flags.cursorOn;
	tPtr->timerID = WMAddTimerHandler(tPtr->flags.cursorOn ? CURSOR_BLINK_ON_DELAY :
					  CURSOR_BLINK_OFF_DELAY, blinkCursor, tPtr);
	redisplay(tPtr);
}

static void stopBlink(TextField *tPtr)
{
	if (tPtr->timerID) {
		WMDeleteTimerHandler(tPtr->timerID);
		tPtr->timerID = NULL;
	}
}

static void restartBlink(TextField *tPtr)
{
	stopBlink(tPtr);
	tPtr->flags.cursorOn = 1;
	if (tPtr->flags.focused && tPtr->flags.enabled)
		tPtr->timerID = WMAddTimerHandler(CURSOR_BLINK_ON_DELAY, blinkCursor, tPtr);
}

/* --- painting --------------------------------------------------------- */

static void paintTextField(WMView *view, WMPainter *p, void *data)
{
	TextField *tPtr = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height;
	int border = tPtr->flags.bordered ? 1 : 0;
	int fh = (int)WMFontHeight(tPtr->font), ty = (h - fh) / 2, tx;
	int dlen, start, end, vpos;
	char *dtext;

	/* the palette's base, or the color it was given (WMSetWidgetBackgroundColor) */
	WMPaintFillRect(p, view->backColor ? view->backColor : scr->base, border, border, (unsigned)(w - 2 * border),
			(unsigned)(h - 2 * border));
	{
		/* the text between the icons */
		int left = border + 1 + iconSlot(tPtr, WTFIconStart);
		int width = w - 2 * border - 2 - iconSlot(tPtr, WTFIconStart) - iconSlot(tPtr, WTFIconEnd);

		WMPainterPushClip(p, left, border, (unsigned)(width > 0 ? width : 0), (unsigned)(h - 2 * border));
	}

	tx = textStartX(tPtr);
	dtext = displayText(tPtr, &dlen);
	if (tPtr->flags.secure) {
		/* byte offset of viewPosition in the bullet string */
		char save = tPtr->text[tPtr->viewPosition];

		tPtr->text[tPtr->viewPosition] = 0;
		vpos = (int)wutf8_length(tPtr->text) * 3;
		tPtr->text[tPtr->viewPosition] = save;
	} else {
		vpos = tPtr->viewPosition;
	}

	if (hasSelection(tPtr)) {
		int sx, ex;

		normalizeSelection(&tPtr->selection, &start, &end);
		if (start < tPtr->viewPosition)
			start = tPtr->viewPosition;
		if (end > start) {
			/* NeXT's gray on white; with a theme the accent, faint enough for the text */
			WMColor *sel = WMIsColorEqualToColor(scr->selected, scr->base) ? WMRetainColor(scr->gray) :
				WMCreateRGBColor(scr, (unsigned short)((scr->base->red * 3u + scr->selected->red * 2u) / 5u),
						 (unsigned short)((scr->base->green * 3u + scr->selected->green * 2u) / 5u),
						 (unsigned short)((scr->base->blue * 3u + scr->selected->blue * 2u) / 5u), True);

			if (bidiShown(tPtr)) {
				/* in visual order the selected letters may lie apart: each glyph of them marked */
				W_ShapedLine line;
				int k;

				W_ShapeLine(tPtr->font, tPtr->text + tPtr->viewPosition, tPtr->textLen - tPtr->viewPosition, &line);
				for (k = 0; k < line.count; k++) {
					const W_ShapedGlyph *g = &line.glyphs[k];
					int off = tPtr->viewPosition + g->offset;

					if (off < end && off + g->length > start)
						WMPaintFillRect(p, sel, tx + g->x, ty, (unsigned)g->advance, (unsigned)fh);
				}
				W_FreeShapedLine(&line);
			} else {
				sx = tx + caretX(tPtr, start);
				ex = tx + caretX(tPtr, end);
				WMPaintFillRect(p, sel, sx, ty, (unsigned)(ex - sx), (unsigned)fh);
			}
			WMReleaseColor(sel);
		}
	}
	if (tPtr->textLen == 0 && tPtr->placeholder)
		WMPaintString(p, tPtr->font, scr->disabledText, tx, ty, tPtr->placeholder, -1);
	else if (tPtr->flags.secure)
		paintBullets(tPtr, p, tPtr->flags.enabled ? scr->text : scr->disabledText, tx, ty, fh);
	else
		WMPaintString(p, tPtr->font, tPtr->flags.enabled ? scr->text : scr->disabledText, tx, ty,
			      dtext + vpos, dlen - vpos);
	if (dtext != tPtr->text)
		wfree(dtext);

	if (tPtr->flags.focused && tPtr->flags.enabled && tPtr->flags.cursorOn &&
	    W_FocusedViewIsKey(view)) {
		int cx = tx + caretX(tPtr, tPtr->cursorPosition);

		WMPaintLine(p, scr->text, cx, ty, cx, ty + fh - 1);
	}
	WMPainterPopClip(p);

	/* the icons over the field's background, at its start and its end */
	if (tPtr->icons[WTFIconStart].pixmap) {
		WMSize is = WMGetPixmapSize(tPtr->icons[WTFIconStart].pixmap);

		WMPaintPixmap(p, tPtr->icons[WTFIconStart].pixmap, border + ICON_PAD, (h - (int)is.height) / 2);
	}
	if (tPtr->icons[WTFIconEnd].pixmap) {
		WMSize is = WMGetPixmapSize(tPtr->icons[WTFIconEnd].pixmap);

		WMPaintPixmap(p, tPtr->icons[WTFIconEnd].pixmap, w - border - ICON_PAD - (int)is.width,
			      (h - (int)is.height) / 2);
	}

	if (tPtr->flags.bordered) {
		if (tPtr->flags.beveled)
			W_PaintBezel(p, view, W_BezelField, 0, 0, (unsigned)w, (unsigned)h, WRSunken);
		else
			WMPaintRect(p, scr->black, 0, 0, (unsigned)w, (unsigned)h);
	}
}

/* --- clipboard -------------------------------------------------------- */

static void pasteCallback(WMView *view, WMSelectionType sel, const char *mime, WMData *data,
			  void *cdata)
{
	TextField *tPtr = cdata;
	char *text, *p;

	(void)view;
	(void)sel;
	(void)mime;
	tPtr->flags.waitingSelection = 0;
	if (data == NULL || !tPtr->flags.enabled)
		return;
	text = wstrndup(WMDataBytes(data), WMGetDataLength(data));
	/* a single line: newlines become spaces */
	for (p = text; *p; p++)
		if (*p == '\n' || *p == '\r' || *p == '\t')
			*p = ' ';
	deleteSelection(tPtr);
	insertText(tPtr, text, tPtr->cursorPosition);
	wfree(text);
	textChanged(tPtr);
}

static void paste(TextField *tPtr, WMSelectionType sel)
{
	if (tPtr->flags.waitingSelection)
		return;
	tPtr->flags.waitingSelection = 1;
	WMRequestSelection(tPtr->view, sel, "text/plain;charset=utf-8", pasteCallback, tPtr);
}

static void copySelection(TextField *tPtr)
{
	int start, end;
	char *s;

	if (!hasSelection(tPtr) || tPtr->flags.secure)
		return;
	normalizeSelection(&tPtr->selection, &start, &end);
	s = wstrndup(tPtr->text + start, (size_t)(end - start));
	WMSetSelectionText(tPtr->view, WMSelectionClipboard, s);
	wfree(s);
}

/* --- focus ------------------------------------------------------------ */

static void endEditing(TextField *tPtr, intptr_t movement)
{
	notify(tPtr, WMTextDidEndEditingNotification, movement);
}

static void gotFocus(TextField *tPtr)
{
	if (tPtr->flags.focused)
		return;
	tPtr->flags.focused = 1;
	W_ViewTextInput(tPtr->view, True);	/* a virtual keyboard may come */
	restartBlink(tPtr);
	redisplay(tPtr);
	notify(tPtr, WMTextDidBeginEditingNotification, 0);
}

static void lostFocus(TextField *tPtr)
{
	if (!tPtr->flags.focused)
		return;
	tPtr->flags.focused = 0;
	W_ViewTextInput(tPtr->view, False);
	stopBlink(tPtr);
	redisplay(tPtr);
	if (!tPtr->flags.notIllegalMovement)
		endEditing(tPtr, WMIllegalTextMovement);
	tPtr->flags.notIllegalMovement = 0;
}

void W_TextFieldGotFocus(WMTextField *tPtr)
{
	gotFocus(tPtr);
}

static void moveFocusTo(TextField *tPtr, TextField *other, intptr_t movement)
{
	tPtr->flags.notIllegalMovement = 1;
	endEditing(tPtr, movement);
	if (other && other->view->flags.mapped) {
		W_SetFocusOfTopLevel(W_TopLevelOfView(other->view), other->view);
		WMSelectTextFieldRange(other, wmkrange(0, other->textLen));
	} else {
		W_FocusNext(tPtr->view, movement == WMBacktabTextMovement);
	}
	tPtr->flags.notIllegalMovement = 0;
}

/* --- keyboard --------------------------------------------------------- */

static void moveCursor(TextField *tPtr, int newPos, Bool extend)
{
	if (extend) {
		if (!hasSelection(tPtr))
			tPtr->selection.position = tPtr->cursorPosition;
		tPtr->selection.count = newPos - tPtr->selection.position;
		ownPrimary(tPtr);
	} else {
		tPtr->selection.position = newPos;
		tPtr->selection.count = 0;
	}
	tPtr->cursorPosition = newPos;
	ensureCursorVisible(tPtr);
	restartBlink(tPtr);
	redisplay(tPtr);
}

static void handleKey(TextField *tPtr, WMEvent *event)
{
	unsigned ks = event->keysym, state = event->state;
	Bool ctrl = (state & ControlMask) != 0, shift = (state & ShiftMask) != 0;
	int start, end;

	/* Alt with the arrows does not edit text: the window's (back, forward, the folder above) */
	if ((state & Mod1Mask) && !ctrl && (ks == WK_Left || ks == WK_Right || ks == WK_Up || ks == WK_Down ||
					    ks == WK_KP_Left || ks == WK_KP_Right || ks == WK_KP_Up ||
					    ks == WK_KP_Down || ks == WK_Home)) {
		WMRelayToNextResponder(tPtr->view, event);
		return;
	}
	switch (ks) {
	case WK_Tab:
	case WK_ISO_Left_Tab:
		if (ctrl)
			break;
		if (shift || ks == WK_ISO_Left_Tab)
			moveFocusTo(tPtr, tPtr->prevField, WMBacktabTextMovement);
		else
			moveFocusTo(tPtr, tPtr->nextField, WMTabTextMovement);
		return;
	case WK_Return:
	case WK_KP_Enter:
		endEditing(tPtr, WMReturnTextMovement);
		/* the window may have a default button for Return */
		WMRelayToNextResponder(tPtr->view, event);
		return;
	case WK_Escape:
		endEditing(tPtr, WMEscapeTextMovement);
		WMRelayToNextResponder(tPtr->view, event);
		return;
	case WK_Up:
	case WK_KP_Up:
		endEditing(tPtr, WMUpTextMovement);
		return;
	case WK_Down:
	case WK_KP_Down:
		endEditing(tPtr, WMDownTextMovement);
		return;
	case WK_Left:
	case WK_KP_Left:
		if (!shift && hasSelection(tPtr)) {
			normalizeSelection(&tPtr->selection, &start, &end);
			moveCursor(tPtr, start, False);
		} else {
			moveCursor(tPtr, ctrl ? prevWord(tPtr, tPtr->cursorPosition) :
				   prevChar(tPtr, tPtr->cursorPosition), shift);
		}
		return;
	case WK_Right:
	case WK_KP_Right:
		if (!shift && hasSelection(tPtr)) {
			normalizeSelection(&tPtr->selection, &start, &end);
			moveCursor(tPtr, end, False);
		} else {
			moveCursor(tPtr, ctrl ? nextWord(tPtr, tPtr->cursorPosition) :
				   nextChar(tPtr, tPtr->cursorPosition), shift);
		}
		return;
	case WK_Home:
	case WK_KP_Home:
		moveCursor(tPtr, 0, shift);
		return;
	case WK_End:
	case WK_KP_End:
		moveCursor(tPtr, tPtr->textLen, shift);
		return;
	case WK_BackSpace:
		if (!tPtr->flags.enabled)
			return;
		if (!deleteSelection(tPtr)) {
			int to = tPtr->cursorPosition;
			int from = ctrl ? prevWord(tPtr, to) : prevChar(tPtr, to);

			if (from == to)
				return;
			deleteRange(tPtr, from, to);
		}
		textChanged(tPtr);
		return;
	case WK_Insert:	/* the clipboard's other keys: Ctrl+Insert copies, Shift+Insert pastes */
		if (ctrl && !shift)
			copySelection(tPtr);
		else if (shift && !ctrl && tPtr->flags.enabled)
			paste(tPtr, WMSelectionClipboard);
		return;
	case WK_Delete:
	case WK_KP_Delete:
		if (!tPtr->flags.enabled)
			return;
		if (shift && !ctrl && hasSelection(tPtr)) {	/* Shift+Delete cuts */
			copySelection(tPtr);
			deleteSelection(tPtr);
			textChanged(tPtr);
			return;
		}
		if (!deleteSelection(tPtr)) {
			int from = tPtr->cursorPosition;
			int to = ctrl ? nextWord(tPtr, from) : nextChar(tPtr, from);

			if (from == to)
				return;
			deleteRange(tPtr, from, to);
		}
		textChanged(tPtr);
		return;
	default:
		break;
	}

	if (ctrl && !(state & Mod1Mask)) {
		switch (ks) {
		case 'a':
		case 'A':
			WMSelectTextFieldRange(tPtr, wmkrange(0, tPtr->textLen));
			return;
		case 'c':
		case 'C':
			copySelection(tPtr);
			return;
		case 'x':
		case 'X':
			if (tPtr->flags.enabled && hasSelection(tPtr)) {
				copySelection(tPtr);
				deleteSelection(tPtr);
				textChanged(tPtr);
			}
			return;
		case 'v':
		case 'V':
			if (tPtr->flags.enabled)
				paste(tPtr, WMSelectionClipboard);
			return;
		case 'k':
		case 'K':
			if (tPtr->flags.enabled && tPtr->cursorPosition < tPtr->textLen) {
				deleteRange(tPtr, tPtr->cursorPosition, tPtr->textLen);
				textChanged(tPtr);
			}
			return;
		case 'u':
		case 'U':
			if (tPtr->flags.enabled && tPtr->cursorPosition > 0) {
				deleteRange(tPtr, 0, tPtr->cursorPosition);
				textChanged(tPtr);
			}
			return;
		default:
			WMRelayToNextResponder(tPtr->view, event);
			return;
		}
	}

	/* printable text */
	if (event->text[0] && (unsigned char)event->text[0] >= 0x20 && event->text[0] != 0x7f &&
	    !(state & Mod1Mask)) {
		if (!tPtr->flags.enabled)
			return;
		deleteSelection(tPtr);
		insertText(tPtr, event->text, tPtr->cursorPosition);
		tPtr->selection.position = tPtr->cursorPosition;
		tPtr->selection.count = 0;
		restartBlink(tPtr);
		textChanged(tPtr);
		return;
	}
	WMRelayToNextResponder(tPtr->view, event);
}

/* --- mouse ------------------------------------------------------------ */

static void handleTextFieldActionEvents(WMEvent *event, void *data)
{
	TextField *tPtr = data;
	static int anchor;
	int pos;

	switch (event->type) {
	case KeyPress:
		if (tPtr->flags.focused)
			handleKey(tPtr, event);
		break;

	case TextInput:	/* the text an input method wrote (what it composes is not shown) */
		if (tPtr->flags.focused && tPtr->flags.enabled && event->detail == WMTextInputCommit &&
		    event->string && *event->string) {
			deleteSelection(tPtr);
			insertText(tPtr, event->string, tPtr->cursorPosition);
			tPtr->selection.position = tPtr->cursorPosition;
			tPtr->selection.count = 0;
			restartBlink(tPtr);
			textChanged(tPtr);
		}
		break;

	case ButtonPress:
		if (event->button == Button2) {
			if (tPtr->flags.enabled) {
				W_SetFocusOfTopLevel(W_TopLevelOfView(tPtr->view), tPtr->view);
				tPtr->cursorPosition = positionAtX(tPtr, event->x);
				tPtr->selection.position = tPtr->cursorPosition;
				tPtr->selection.count = 0;
				paste(tPtr, WMSelectionPrimary);
			}
			break;
		}
		if (event->button != Button1)
			break;
		/* on a clickable icon: its action when the button comes up over it */
		pos = iconAt(tPtr, event->x);
		if (pos >= 0 && tPtr->icons[pos].action) {
			tPtr->pressedIcon = pos;
			break;
		}
		if (tPtr->delegate && tPtr->delegate->shouldBeginEditing && !tPtr->flags.focused &&
		    !tPtr->delegate->shouldBeginEditing(tPtr->delegate, tPtr))
			break;
		W_SetFocusOfTopLevel(W_TopLevelOfView(tPtr->view), tPtr->view);
		pos = positionAtX(tPtr, event->x);
		if (WMIsDoubleClick(event)) {
			/* select the word under the pointer */
			int s = pos, e = pos;

			while (s > 0 && isWordByte(tPtr->text[prevChar(tPtr, s)]))
				s = prevChar(tPtr, s);
			while (e < tPtr->textLen && isWordByte(tPtr->text[e]))
				e = nextChar(tPtr, e);
			WMSelectTextFieldRange(tPtr, wmkrange(s, e - s));
			tPtr->cursorPosition = e;
			break;
		}
		if (event->state & ShiftMask) {
			moveCursor(tPtr, pos, True);
		} else {
			moveCursor(tPtr, pos, False);
			anchor = pos;
		}
		tPtr->flags.pointerGrabbed = 1;
		break;

	case MotionNotify:
		if (tPtr->flags.pointerGrabbed) {
			int x = event->x;

			/* dragging past an edge scrolls */
			if (x < 0 && tPtr->viewPosition > 0)
				tPtr->viewPosition = prevChar(tPtr, tPtr->viewPosition);
			pos = positionAtX(tPtr, x);
			tPtr->selection.position = anchor;
			tPtr->selection.count = pos - anchor;
			tPtr->cursorPosition = pos;
			ensureCursorVisible(tPtr);
			redisplay(tPtr);
		}
		break;

	case ButtonRelease:
		if (tPtr->pressedIcon >= 0) {
			int icon = tPtr->pressedIcon;

			tPtr->pressedIcon = -1;
			if (event->button == Button1 && iconAt(tPtr, event->x) == icon && tPtr->icons[icon].action)
				tPtr->icons[icon].action(tPtr, tPtr->icons[icon].clientData);
			break;
		}
		if (tPtr->flags.pointerGrabbed) {
			tPtr->flags.pointerGrabbed = 0;
			ownPrimary(tPtr);
		}
		break;

	case FocusIn:
		gotFocus(tPtr);
		break;
	case FocusOut:
		lostFocus(tPtr);
		break;
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	TextField *tPtr = data;

	if (event->type == DestroyNotify) {
		stopBlink(tPtr);
		if (tPtr->nextField && tPtr->nextField->prevField == tPtr)
			tPtr->nextField->prevField = NULL;
		if (tPtr->prevField && tPtr->prevField->nextField == tPtr)
			tPtr->prevField->nextField = NULL;
		WMReleaseFont(tPtr->font);
		if (tPtr->icons[WTFIconStart].pixmap)
			WMReleasePixmap(tPtr->icons[WTFIconStart].pixmap);
		if (tPtr->icons[WTFIconEnd].pixmap)
			WMReleasePixmap(tPtr->icons[WTFIconEnd].pixmap);
		wfree(tPtr->placeholder);
		wfree(tPtr->text);
		wfree(tPtr);
	}
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

/* a wider field shows again the text scrolled out at the left */
static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	ensureCursorVisible(view->self);
}

static W_ViewDelegate textFieldDelegate = { NULL, NULL, didResize, NULL, NULL };

WMTextField *WMCreateTextField(WMWidget *parent)
{
	TextField *tPtr = wmalloc(sizeof(TextField));

	tPtr->widgetClass = WC_TextField;
	tPtr->view = W_CreateView(W_VIEW(parent));
	tPtr->view->self = tPtr;
	tPtr->view->measure = &measureProcs;
	tPtr->view->delegate = &textFieldDelegate;
	tPtr->view->flags.acceptsFocus = 1;
	tPtr->view->flags.handlesTab = 1;
	tPtr->view->cursor = WCText;
	W_SetViewBackgroundColor(tPtr->view, tPtr->view->screen->base);

	tPtr->pressedIcon = -1;
	tPtr->bufferSize = 32;
	tPtr->text = wmalloc((size_t)tPtr->bufferSize);
	tPtr->flags.enabled = 1;
	tPtr->flags.bordered = 1;
	tPtr->flags.beveled = 1;
	tPtr->flags.alignment = WALeft;
	tPtr->font = WMRetainFont(tPtr->view->screen->normalFont);

	WMSetViewPaintProc(tPtr->view, paintTextField, tPtr);
	WMCreateEventHandler(tPtr->view, StructureNotifyMask, handleEvents, tPtr);
	WMCreateEventHandler(tPtr->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask |
			     KeyPressMask | FocusChangeMask | TextInputMask, handleTextFieldActionEvents, tPtr);
	W_ResizeView(tPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	return tPtr;
}

void WMInsertTextFieldText(WMTextField *tPtr, const char *text, int position)
{
	if (text == NULL)
		return;
	if (position < 0 || position > tPtr->textLen)
		position = tPtr->textLen;
	insertText(tPtr, text, position);
	tPtr->selection.position = tPtr->cursorPosition;
	tPtr->selection.count = 0;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
}

void WMDeleteTextFieldRange(WMTextField *tPtr, WMRange range)
{
	if (range.count < 0) {
		range.position += range.count;
		range.count = -range.count;
	}
	deleteRange(tPtr, range.position, range.position + range.count);
	tPtr->selection.position = tPtr->cursorPosition;
	tPtr->selection.count = 0;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
}

char *WMGetTextFieldText(WMTextField *tPtr)
{
	return wstrdup(tPtr->text);
}

void WMSetTextFieldText(WMTextField *tPtr, const char *text)
{
	tPtr->textLen = 0;
	tPtr->text[0] = 0;
	tPtr->cursorPosition = 0;
	tPtr->viewPosition = 0;
	tPtr->selection.position = 0;
	tPtr->selection.count = 0;
	if (text)
		insertText(tPtr, text, 0);
	if (tPtr->cursorPosition > tPtr->textLen)
		tPtr->cursorPosition = tPtr->textLen;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
}

void WMSetTextFieldAlignment(WMTextField *tPtr, WMAlignment alignment)
{
	tPtr->flags.alignment = alignment;
	redisplay(tPtr);
}

void WMSetTextFieldBordered(WMTextField *tPtr, Bool bordered)
{
	tPtr->flags.bordered = bordered ? 1 : 0;
	redisplay(tPtr);
	W_InvalidateLayout(tPtr->view);
}

void WMSetTextFieldBeveled(WMTextField *tPtr, Bool flag)
{
	tPtr->flags.beveled = flag ? 1 : 0;
	redisplay(tPtr);
}

void WMSetTextFieldSecure(WMTextField *tPtr, Bool flag)
{
	tPtr->flags.secure = flag ? 1 : 0;
	redisplay(tPtr);
}

void WMSetTextFieldPlaceholder(WMTextField *tPtr, const char *text)
{
	wfree(tPtr->placeholder);
	tPtr->placeholder = text && *text ? wstrdup(text) : NULL;
	redisplay(tPtr);
}

const char *WMGetTextFieldPlaceholder(WMTextField *tPtr)
{
	return tPtr->placeholder;
}

Bool WMGetTextFieldEditable(WMTextField *tPtr)
{
	return tPtr->flags.enabled;
}

void WMSetTextFieldEditable(WMTextField *tPtr, Bool flag)
{
	tPtr->flags.enabled = flag ? 1 : 0;
	if (!flag)
		stopBlink(tPtr);
	redisplay(tPtr);
}

void WMSelectTextFieldRange(WMTextField *tPtr, WMRange range)
{
	if (range.position < 0)
		range.position = 0;
	if (range.position > tPtr->textLen)
		range.position = tPtr->textLen;
	if (range.position + range.count > tPtr->textLen)
		range.count = tPtr->textLen - range.position;
	tPtr->selection = range;
	tPtr->cursorPosition = range.position + range.count;
	ensureCursorVisible(tPtr);
	ownPrimary(tPtr);
	redisplay(tPtr);
}

void WMSetTextFieldIcon(WMTextField *tPtr, WMTextFieldIconPosition where, WMPixmap *icon, WMAction *action,
			void *clientData)
{
	if (where != WTFIconStart && where != WTFIconEnd)
		return;
	if (icon)
		WMRetainPixmap(icon);
	if (tPtr->icons[where].pixmap)
		WMReleasePixmap(tPtr->icons[where].pixmap);
	tPtr->icons[where].pixmap = icon;
	tPtr->icons[where].action = icon ? action : NULL;
	tPtr->icons[where].clientData = clientData;
	if (tPtr->pressedIcon == (int)where)
		tPtr->pressedIcon = -1;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
	W_InvalidateLayout(tPtr->view);
}

WMRange WMGetTextFieldSelectedRange(WMTextField *tPtr)
{
	WMRange r;
	int start, end;

	normalizeSelection(&tPtr->selection, &start, &end);
	r.position = start;
	r.count = end - start;
	return r;
}

void WMSetTextFieldCursorPosition(WMTextField *tPtr, unsigned int position)
{
	int pos = (int)position > tPtr->textLen ? tPtr->textLen : (int)position;

	/* keep it on a character boundary */
	while (pos > 0 && pos < tPtr->textLen && ((unsigned char)tPtr->text[pos] & 0xC0) == 0x80)
		pos--;
	tPtr->cursorPosition = pos;
	tPtr->selection.position = pos;
	tPtr->selection.count = 0;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
}

unsigned WMGetTextFieldCursorPosition(WMTextField *tPtr)
{
	return (unsigned)tPtr->cursorPosition;
}

void WMSetTextFieldNextTextField(WMTextField *tPtr, WMTextField *next)
{
	tPtr->nextField = next;
	if (next)
		next->prevField = tPtr;
}

void WMSetTextFieldPrevTextField(WMTextField *tPtr, WMTextField *prev)
{
	tPtr->prevField = prev;
	if (prev)
		prev->nextField = tPtr;
}

void WMSetTextFieldFont(WMTextField *tPtr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(tPtr->font);
	tPtr->font = font;
	ensureCursorVisible(tPtr);
	redisplay(tPtr);
	W_InvalidateLayout(tPtr->view);
}

WMFont *WMGetTextFieldFont(WMTextField *tPtr)
{
	return tPtr->font;
}

void WMSetTextFieldDelegate(WMTextField *tPtr, WMTextFieldDelegate *delegate)
{
	tPtr->delegate = delegate;
}

void WMSetTextFieldAction(WMTextField *tPtr, WMAction *action, void *clientData)
{
	tPtr->action = action;
	tPtr->clientData = clientData;
}

WMTextFieldDelegate *WMGetTextFieldDelegate(WMTextField *tPtr)
{
	return tPtr->delegate;
}

/* room for about twenty letters; a field usually expands with its row */
static WMSize preferredSize(WMWidget *w)
{
	TextField *tPtr = (TextField *)w;
	WMFont *font = tPtr->font ? tPtr->font : tPtr->view->screen->normalFont;
	int letters = WMLettersWidth(font, WMFieldLetters), border = tPtr->flags.bordered ? 1 : 0;
	int text = tPtr->text ? WMWidthOfString(font, tPtr->text, tPtr->textLen) : 0;
	int place = tPtr->placeholder ? WMWidthOfString(font, tPtr->placeholder, (int)strlen(tPtr->placeholder)) : 0;
	WMSize size;

	/* the text clear of the border by TEXT_MARGIN at each side (textStartX), room for the cursor */
	size.width = (unsigned)(WMAX(letters, WMIN(WMAX(text, place), 3 * letters)) + 2 * (border + TEXT_MARGIN) +
				2 * W_LINE_PAD + iconSlot(tPtr, WTFIconStart) + iconSlot(tPtr, WTFIconEnd));
	size.height = (unsigned)((int)WMFontHeight(font) + WMFieldPadding);
	/* an icon taller than the text: room for it */
	{
		int where;

		for (where = WTFIconStart; where <= WTFIconEnd; where++)
			if (tPtr->icons[where].pixmap &&
			    WMGetPixmapSize(tPtr->icons[where].pixmap).height + 2 * (unsigned)border + 2 > size.height)
				size.height = WMGetPixmapSize(tPtr->icons[where].pixmap).height + 2 * (unsigned)border + 2;
	}
	return size;
}

/* the screen reader (accessibility.c): a field whose text is not said */
Bool W_TextFieldIsSecure(WMTextField *tPtr)
{
	return tPtr->flags.secure != 0;
}
