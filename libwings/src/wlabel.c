/*
 * wlabel.c -- WMLabel
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, heightForWidth };

typedef struct W_Label {
	W_Class widgetClass;
	W_View *view;
	char *caption;
	WMColor *textColor;
	WMFont *font;
	WMPixmap *image;
	WMAlignment alignment;
	WMReliefType relief;
	WMImagePosition imagePosition;
	Bool noWrap;
	/* WMSetLabelSelectable: the text chosen with the pointer, byte offsets */
	Bool selectable, dragging;
	int selStart, selEnd, anchor;
} Label;

#define DEFAULT_WIDTH 60
#define DEFAULT_HEIGHT 14

static Bool hasSelection(Label *lPtr);
static void clearSelection(Label *lPtr);
static int textX(Label *lPtr, WMFont *font);
static int textWidthIn(Label *lPtr, int width);
static WMFont *labelFont(Label *lPtr);

/* behind the chosen text, as a text field shows it: the label looks the same otherwise */
static void paintSelection(Label *lPtr, WMPainter *p)
{
	WMScreen *scr = lPtr->view->screen;
	WMFont *font = labelFont(lPtr);
	int start = WMIN(lPtr->selStart, lPtr->selEnd), end = WMAX(lPtr->selStart, lPtr->selEnd);
	int x = textX(lPtr, font), fh = (int)WMFontHeight(font), h = (int)lPtr->view->size.height;
	int sx = x + WMWidthOfString(font, lPtr->caption, start), ex = x + WMWidthOfString(font, lPtr->caption, end);
	WMColor *sel;

	if (WMIsColorEqualToColor(scr->selected, scr->base))
		sel = WMRetainColor(scr->white);	/* NeXT: the gray of a text field is the gray of the panel here */
	else
		sel = WMCreateRGBColor(scr, (unsigned short)((scr->base->red * 3u + scr->selected->red * 2u) / 5u),
				       (unsigned short)((scr->base->green * 3u + scr->selected->green * 2u) / 5u),
				       (unsigned short)((scr->base->blue * 3u + scr->selected->blue * 2u) / 5u), True);
	WMPaintFillRect(p, sel, sx, (h - fh) / 2, (unsigned)(ex - sx), (unsigned)fh);
	WMReleaseColor(sel);
}

static void paintLabel(WMView *view, WMPainter *p, void *data)
{
	Label *lPtr = data;
	WMScreen *scr = view->screen;

	/* one line of text: what is chosen in it */
	if (lPtr->selectable && hasSelection(lPtr) && lPtr->caption && lPtr->noWrap &&
	    lPtr->imagePosition == WIPNoImage && strchr(lPtr->caption, '\n') == NULL)
		paintSelection(lPtr, p);
	W_PaintTextAndImage(p, view, !lPtr->noWrap, lPtr->textColor ? lPtr->textColor : W_ViewTextColor(view),
			    lPtr->font ? lPtr->font : scr->normalFont, lPtr->relief, W_BezelField, lPtr->caption,
			    lPtr->alignment, lPtr->image, lPtr->imagePosition, NULL, 0);
}

static void handleEvents(WMEvent *event, void *data)
{
	Label *lPtr = data;

	if (event->type == DestroyNotify) {
		clearSelection(lPtr);
		wfree(lPtr->caption);
		WMReleaseColor(lPtr->textColor);
		WMReleaseFont(lPtr->font);
		WMReleasePixmap(lPtr->image);
		wfree(lPtr);
	}
}

WMLabel *WMCreateLabel(WMWidget *parent)
{
	Label *lPtr = wmalloc(sizeof(Label));

	lPtr->widgetClass = WC_Label;
	lPtr->view = W_CreateView(W_VIEW(parent));
	lPtr->view->self = lPtr;
	lPtr->view->measure = &measureProcs;
	lPtr->textColor = NULL;	/* the palette's text, or what reads on a color of its own */
	lPtr->alignment = WALeft;
	lPtr->relief = WRFlat;
	lPtr->imagePosition = WIPNoImage;
	lPtr->noWrap = True;
	WMSetViewPaintProc(lPtr->view, paintLabel, lPtr);
	WMCreateEventHandler(lPtr->view, StructureNotifyMask, handleEvents, lPtr);
	W_ResizeView(lPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	return lPtr;
}

WMLabel *WMCreateLabelWithText(WMWidget *parent, const char *text)
{
	WMLabel *l = WMCreateLabel(parent);

	WMSetLabelText(l, text);
	return l;
}

void WMSetLabelWraps(WMLabel *lPtr, Bool flag)
{
	lPtr->noWrap = !flag;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

void WMSetLabelImage(WMLabel *lPtr, WMPixmap *image)
{
	WMRetainPixmap(image);
	WMReleasePixmap(lPtr->image);
	lPtr->image = image;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

WMPixmap *WMGetLabelImage(WMLabel *lPtr)
{
	return lPtr->image;
}

char *WMGetLabelText(WMLabel *lPtr)
{
	return lPtr->caption;
}

void WMSetLabelImagePosition(WMLabel *lPtr, WMImagePosition position)
{
	lPtr->imagePosition = position;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

void WMSetLabelTextAlignment(WMLabel *lPtr, WMAlignment alignment)
{
	lPtr->alignment = alignment;
	W_InvalidateView(lPtr->view);
}

void WMSetLabelRelief(WMLabel *lPtr, WMReliefType relief)
{
	lPtr->relief = relief;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

void WMSetLabelText(WMLabel *lPtr, const char *text)
{
	/* the same text again (a refresh) keeps what is chosen in it */
	if (lPtr->caption && text && strcmp(lPtr->caption, text) == 0)
		return;
	clearSelection(lPtr);
	wfree(lPtr->caption);
	lPtr->caption = text ? wstrdup(text) : NULL;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

WMFont *WMGetLabelFont(WMLabel *lPtr)
{
	return lPtr->font;
}

void WMSetLabelFont(WMLabel *lPtr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(lPtr->font);
	lPtr->font = font;
	W_InvalidateView(lPtr->view);
	W_InvalidateLayout(lPtr->view);
}

void WMSetLabelTextColor(WMLabel *lPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(lPtr->textColor);
	lPtr->textColor = color;
	W_InvalidateView(lPtr->view);
}

/* --- a label whose text can be selected and copied ------------------------------- */

static Label *selectedLabel;	/* the one label with a selection: one at a time, as in a browser */

static Bool hasSelection(Label *lPtr)
{
	return lPtr->selEnd != lPtr->selStart;
}

static void clearSelection(Label *lPtr)
{
	if (hasSelection(lPtr)) {
		lPtr->selStart = lPtr->selEnd = 0;
		W_InvalidateView(lPtr->view);
	}
	if (selectedLabel == lPtr)
		selectedLabel = NULL;
}

/* where the one line of text starts, as W_PaintTextAndImage puts it */
static int textX(Label *lPtr, WMFont *font)
{
	int inset = lPtr->relief == WRFlat ? 0 : W_RELIEF_LEAD, w = textWidthIn(lPtr, (int)lPtr->view->size.width);
	int tw = lPtr->caption ? WMWidthOfString(font, lPtr->caption, (int)strlen(lPtr->caption)) : 0;

	if (lPtr->alignment == WARight)
		return inset + W_TEXT_INSET + w - tw;
	if (lPtr->alignment == WACenter)
		return inset + W_TEXT_INSET + (w - tw) / 2;
	return inset + W_TEXT_INSET;
}

/* the room the text has across a label that wide, as W_PaintTextAndImage gives it */
static int textWidthIn(Label *lPtr, int width)
{
	return width - (lPtr->relief == WRFlat ? 0 : W_RELIEF_SIZE) - 2 * W_TEXT_INSET;
}

unsigned WMGetLabelTextHeight(WMLabel *lPtr, unsigned width)
{
	int border = lPtr->relief == WRFlat ? 0 : W_RELIEF_SIZE;

	if (lPtr->caption == NULL || *lPtr->caption == 0)
		return (unsigned)(WMFontHeight(labelFont(lPtr)) + border);
	return (unsigned)(WMGetTextHeight(labelFont(lPtr), lPtr->caption, WMAX(1, textWidthIn(lPtr, (int)width)),
					  !lPtr->noWrap) + border);
}

static WMFont *labelFont(Label *lPtr)
{
	return lPtr->font ? lPtr->font : lPtr->view->screen->normalFont;
}

/* the byte offset nearest x, on a character's boundary */
static int offsetAtX(Label *lPtr, int x)
{
	WMFont *font = labelFont(lPtr);
	int len = lPtr->caption ? (int)strlen(lPtr->caption) : 0, i, prev = 0, prevW = 0;

	x -= textX(lPtr, font);
	if (x <= 0)
		return 0;
	for (i = 1; i <= len; i++) {
		int w;

		if (i < len && ((unsigned char)lPtr->caption[i] & 0xc0) == 0x80)
			continue;	/* inside a UTF-8 character */
		w = WMWidthOfString(font, lPtr->caption, i);
		if (w >= x)
			return x - prevW < w - x ? prev : i;
		prev = i;
		prevW = w;
	}
	return len;
}

static void selectRange(Label *lPtr, int start, int end)
{
	char *s;

	if (selectedLabel && selectedLabel != lPtr)
		clearSelection(selectedLabel);
	lPtr->selStart = start;
	lPtr->selEnd = end;
	W_InvalidateView(lPtr->view);
	if (!hasSelection(lPtr))
		return;
	selectedLabel = lPtr;
	/* the primary selection, for the middle button elsewhere */
	if (start > end) {
		int t = start;

		start = end;
		end = t;
	}
	s = wstrndup(lPtr->caption + start, (size_t)(end - start));
	WMSetSelectionText(lPtr->view, WMSelectionPrimary, s);
	wfree(s);
}

static void copySelection(Label *lPtr)
{
	int start = WMIN(lPtr->selStart, lPtr->selEnd), end = WMAX(lPtr->selStart, lPtr->selEnd);
	char *s;

	if (lPtr->caption == NULL)
		return;
	if (start == end) {	/* nothing chosen: all of it */
		start = 0;
		end = (int)strlen(lPtr->caption);
	}
	if (start == end)
		return;
	s = wstrndup(lPtr->caption + start, (size_t)(end - start));
	WMSetSelectionText(lPtr->view, WMSelectionClipboard, s);
	wfree(s);
}

static void handleSelectionEvents(WMEvent *event, void *data)
{
	Label *lPtr = data;
	int len = lPtr->caption ? (int)strlen(lPtr->caption) : 0;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1 || len == 0)
			break;
		WMSetFocusToView(lPtr->view);
		if (WMIsDoubleClick(event)) {
			selectRange(lPtr, 0, len);	/* an address is copied whole */
			lPtr->dragging = False;
			break;
		}
		lPtr->anchor = offsetAtX(lPtr, event->x);
		selectRange(lPtr, lPtr->anchor, lPtr->anchor);
		lPtr->dragging = True;
		break;
	case MotionNotify:
		if (lPtr->dragging)
			selectRange(lPtr, lPtr->anchor, offsetAtX(lPtr, event->x));
		break;
	case ButtonRelease:
		if (event->button == Button1)
			lPtr->dragging = False;
		break;
	case KeyPress:
		if ((event->state & ControlMask) && !(event->state & Mod1Mask)) {
			if (event->keysym == 'c' || event->keysym == 'C' || event->keysym == WK_Insert) {
				copySelection(lPtr);
				return;
			}
			if (event->keysym == 'a' || event->keysym == 'A') {
				selectRange(lPtr, 0, len);
				return;
			}
		}
		WMRelayToNextResponder(lPtr->view, event);
		break;
	default:
		break;
	}
}

void WMSetLabelSelectable(WMLabel *lPtr, Bool flag)
{
	if ((flag != 0) == (lPtr->selectable != 0))
		return;
	lPtr->selectable = flag != 0;
	if (flag) {
		WMCreateEventHandler(lPtr->view, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask,
				     handleSelectionEvents, lPtr);
	} else {
		WMDeleteEventHandler(lPtr->view, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask,
				     handleSelectionEvents, lPtr);
		clearSelection(lPtr);
	}
}

Bool WMGetLabelSelectable(WMLabel *lPtr)
{
	return lPtr->selectable;
}

char *WMGetLabelSelectedText(WMLabel *lPtr)
{
	int start = WMIN(lPtr->selStart, lPtr->selEnd), end = WMAX(lPtr->selStart, lPtr->selEnd);

	if (start == end || lPtr->caption == NULL)
		return NULL;
	return wstrndup(lPtr->caption + start, (size_t)(end - start));
}

void WMSelectLabelText(WMLabel *lPtr, WMRange range)
{
	int len = lPtr->caption ? (int)strlen(lPtr->caption) : 0;
	int start = WMAX(0, WMIN(range.position, len)), end = WMAX(start, WMIN(range.position + range.count, len));

	selectRange(lPtr, start, end);
}

/* the text on its lines and the image beside it, inside the relief (W_PaintTextAndImage) */
static WMSize preferredSize(WMWidget *w)
{
	Label *lPtr = (Label *)w;
	WMFont *font = lPtr->font ? lPtr->font : lPtr->view->screen->normalFont;
	int textW = 0, lines = 0, width, height;
	const char *t = lPtr->caption;
	WMSize size;

	while (t && *t) {
		const char *end = strchr(t, '\n');
		int n = end ? (int)(end - t) : (int)strlen(t);

		textW = WMAX(textW, WMWidthOfString(font, t, n));
		lines++;
		t = end ? end + 1 : NULL;
	}
	width = textW + 2 * W_TEXT_INSET;
	height = WMAX(1, lines) * (int)WMFontHeight(font) + 2 * W_LINE_PAD;
	if (!lPtr->noWrap && lPtr->caption) {
		/* a text that wraps: a comfortable measure, as tall as that makes it */
		int measure = WMLettersWidth(font, WMWrapMeasureLetters);

		width = WMIN(width, measure + 2 * W_TEXT_INSET);
		height = WMGetTextHeight(font, lPtr->caption, width - 2 * W_TEXT_INSET, True) + 2 * W_LINE_PAD;
	}
	if (lPtr->image && lPtr->imagePosition != WIPNoImage) {
		int iw = lPtr->image->image->width, ih = lPtr->image->image->height;

		switch (lPtr->imagePosition) {
		case WIPLeft:
		case WIPRight:
			width += iw + W_IMAGE_GAP;
			height = WMAX(height, ih + 2 * W_RELIEF_LEAD);
			break;
		case WIPImageOnly:
		case WIPOverlaps:
			width = WMAX(lPtr->imagePosition == WIPImageOnly ? 0 : width, iw + 2 * W_RELIEF_LEAD);
			height = WMAX(lPtr->imagePosition == WIPImageOnly ? 0 : height, ih + 2 * W_RELIEF_LEAD);
			break;
		default:
			width = WMAX(width, iw + 2 * W_RELIEF_LEAD);
			height += ih;
			break;
		}
	}
	if (lPtr->relief != WRFlat) {
		width += W_RELIEF_SIZE;
		height += W_RELIEF_SIZE;
	}
	size.width = (unsigned)width;
	size.height = (unsigned)height;
	return size;
}

/* a text that wraps, laid in a column of this width: how tall; -1 when it does not wrap */
static int heightForWidth(WMWidget *w, int width)
{
	Label *lPtr = (Label *)w;
	WMFont *font = lPtr->font ? lPtr->font : lPtr->view->screen->normalFont;
	int relief = lPtr->relief != WRFlat ? W_RELIEF_SIZE : 0;
	int inner = width - 2 * W_TEXT_INSET - relief;

	if (lPtr->noWrap || lPtr->caption == NULL || lPtr->imagePosition != WIPNoImage || inner < 1)
		return -1;
	return WMGetTextHeight(font, lPtr->caption, inner, True) + 2 * W_LINE_PAD + relief;
}
