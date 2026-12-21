/*
 * wtabview.c -- WMTabView and WMTabViewItem
 *
 * Tabs are the trapezoids of WINGs/wtabview.c (WTTopTabsBevelBorder), or
 * their names in a row with the selected one underlined in the accent
 * (WTTopTabsUnderline). When they do not fit, the side areas scroll the
 * visible range; Control+PageUp/PageDown (and the
 * mouse wheel over the tabs) select the neighbouring tab.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static Bool measuresItself(WMWidget *w);
static const WMMeasureProcs measureProcs = { measuresItself, preferredSize, heightForWidth };

/*
 * Geometry of a tab, left to right: a slanted side of TAB_SLANT pixels,
 * TAB_PADDING of room, the label, TAB_PADDING, the other slanted side.
 * Neighbouring tabs overlap by one slant. The selected tab stands
 * TAB_RAISE pixels above the others and opens into the page below it.
 */
#define TAB_SLANT 10
#define TAB_PADDING 7
#define TAB_TOP_PADDING 3
#define TAB_BOTTOM_PADDING 3
#define TAB_RAISE 2
/* before the first tab and after the last one when all of them fit */
#define SIDE_MARGIN 8
/* when they do not: the visible part of the partial tab that scrolls them, with its arrow */
#define SCROLL_STUB 22
#define ARROW_HALF 4
/* underlined tabs that do not fit: a button at each end, as the scrollers' and the windows' buttons, then a gap */
#define UL_ARROW_BUTTON 24
#define UL_ARROW_GAP 6
#define UL_SCROLL (UL_ARROW_BUTTON + UL_ARROW_GAP)
#define UL_ARROW_SIZE 9	/* the arrow in it: the scrollers' 9 pixels */

/*
 * Underlined tabs: each as wide as its name (in bold, as when selected)
 * and UL_PAD_MAX on each side at most, the room left shared between them;
 * UL_PAD_MIN when it is short. The name centered over the UL_BAR pixels of
 * the accent that mark the selected one, on a separator line.
 */
#define UL_PAD_MIN 4
#define UL_PAD_MAX 16
#define UL_PAD_SEP 8	/* UL_PAD_MIN with the separators */
#define UL_VPAD 10
#define UL_BAR 3
#define TAB_CORNER 3	/* the rounded top corners of a tab, in rows */
#define UL_INSET 2	/* the bar under the chosen tab: inside the tab by this */
#define DEFAULT_SIZE 40	/* until it is placed */

typedef struct W_TabViewItem {
	struct W_TabView *tabView;
	W_View *view;
	char *label;
	int identifier;
	short tabWidth;
	unsigned int enabled:1;
} TabViewItem;

typedef struct W_TabView {
	W_Class widgetClass;
	W_View *view;

	WMArray *items;	/* TabViewItem* */
	int selectedItem;
	int firstVisible;
	int visibleTabs;
	WMFont *font;
	WMFont *boldFont;	/* underlined tabs: the selected one's name */
	WMTabViewDelegate *delegate;
	short tabHeight;
	struct {
		WMTabViewType type;
		unsigned int enabled:1;
		unsigned int dontFitAll:1;
		unsigned int bordered:1;
		unsigned int uniformTabs:1;
		unsigned int pressedArrow:2;
		unsigned int separators:1;	/* underlined: a line between two names */	/* the button held: 1 the left one, 2 the right one */
	} flags;
} TabView;

static void rearrange(TabView *tPtr);

static TabViewItem *itemAt(TabView *tPtr, int i)
{
	return WMGetFromArray(tPtr->items, i);
}

static int itemCount(TabView *tPtr)
{
	return WMGetArrayItemCount(tPtr->items);
}

static Bool underlined(TabView *tPtr)
{
	return tPtr->flags.type == WTTopTabsUnderline;
}

static Bool hasTabs(TabView *tPtr)
{
	return tPtr->flags.type == WTTopTabsBevelBorder || underlined(tPtr);
}

static short tabHeightFor(TabView *tPtr)
{
	if (underlined(tPtr))
		return (short)(UL_VPAD + WMAX(WMFontHeight(tPtr->font), WMFontHeight(tPtr->boldFont)) + UL_VPAD + UL_BAR);
	if (tPtr->flags.type != WTTopTabsBevelBorder)
		return 0;
	return (short)(TAB_RAISE + TAB_TOP_PADDING + WMFontHeight(tPtr->font) + TAB_BOTTOM_PADDING);
}

/* how much neighbouring tabs share: the slant of the bevelled ones */
static int overlap(TabView *tPtr)
{
	return underlined(tPtr) ? 0 : TAB_SLANT;
}

/* the room at each end when the tabs do not fit: the partial tab, or the button and its gap */
static int scrollRoom(TabView *tPtr)
{
	return underlined(tPtr) ? UL_SCROLL : SCROLL_STUB;
}

static int sideOffset(TabView *tPtr)
{
	if (tPtr->flags.dontFitAll)
		return scrollRoom(tPtr);
	return underlined(tPtr) ? 0 : SIDE_MARGIN;
}

static int positionOfTab(TabView *tPtr, int tab)
{
	int i, offs;

	if (tab < tPtr->firstVisible || tab > tPtr->firstVisible + tPtr->visibleTabs)
		return -1;
	offs = sideOffset(tPtr);
	for (i = tPtr->firstVisible; i < tab; i++)
		offs += itemAt(tPtr, i)->tabWidth - overlap(tPtr);
	return offs;
}

/* right edge of the last visible tab */
static int endOfVisibleTabs(TabView *tPtr)
{
	int last = tPtr->firstVisible + tPtr->visibleTabs - 1;

	if (tPtr->visibleTabs <= 0)
		return sideOffset(tPtr);
	return positionOfTab(tPtr, last) + itemAt(tPtr, last)->tabWidth;
}

/* how many tabs from `first` fit with `side` pixels left free at each end; at least one */
static int countVisibleTabs(TabView *tPtr, int first, int side)
{
	int right = (int)tPtr->view->size.width - side, x = side, i, count = 0;

	for (i = first; i < itemCount(tPtr); i++) {
		TabViewItem *item = itemAt(tPtr, i);

		if (x + item->tabWidth > right)
			break;
		x += item->tabWidth - overlap(tPtr);
		count++;
	}
	if (count == 0 && first < itemCount(tPtr))
		count = 1;
	return count;
}

static void setFirstVisible(TabView *tPtr, int first)
{
	tPtr->firstVisible = first;
	tPtr->visibleTabs = countVisibleTabs(tPtr, first, scrollRoom(tPtr));
}

/* scroll the tabs so `index` is visible */
static void scrollToTab(TabView *tPtr, int index)
{
	if (!tPtr->flags.dontFitAll || index < 0)
		return;
	if (index < tPtr->firstVisible)
		setFirstVisible(tPtr, index);
	while (index >= tPtr->firstVisible + tPtr->visibleTabs)
		setFirstVisible(tPtr, tPtr->firstVisible + 1);
}

static void recalcTabWidth(TabView *tPtr)
{
	int i, maxw = 0, n = itemCount(tPtr), extra = 2 * (TAB_SLANT + TAB_PADDING);

	if (underlined(tPtr) && n > 0) {
		int text = 0, pad;

		for (i = 0; i < n; i++) {
			TabViewItem *item = itemAt(tPtr, i);
			int w = item->label ? WMWidthOfString(tPtr->boldFont, item->label, -1) : 0;

			item->tabWidth = (short)w;
			text += w;
			maxw = WMAX(maxw, w);
		}
		pad = ((int)tPtr->view->size.width - (tPtr->flags.uniformTabs ? maxw * n : text)) / (2 * n);
		{
			/* with the lines between them: room on each side of a line, so it does not touch the names */
			int least = tPtr->flags.separators ? UL_PAD_SEP : UL_PAD_MIN;

			pad = pad > UL_PAD_MAX ? UL_PAD_MAX : pad < least ? least : pad;
		}
		for (i = 0; i < n; i++)
			itemAt(tPtr, i)->tabWidth = (short)((tPtr->flags.uniformTabs ? maxw : itemAt(tPtr, i)->tabWidth) + 2 * pad);
	} else {
		for (i = 0; i < n; i++) {
			TabViewItem *item = itemAt(tPtr, i);
			int w = item->label ? WMWidthOfString(tPtr->font, item->label, -1) : 0;

			item->tabWidth = (short)(w + extra);
			maxw = WMAX(maxw, w);
		}
		if (tPtr->flags.uniformTabs)
			for (i = 0; i < n; i++)
				itemAt(tPtr, i)->tabWidth = (short)(maxw + extra);
	}

	if (countVisibleTabs(tPtr, 0, underlined(tPtr) ? 0 : SIDE_MARGIN) < n) {
		int sel = WMAX(0, WMIN(tPtr->selectedItem, n - 1)), first = 0;

		tPtr->flags.dontFitAll = 1;
		/*
		 * From the left as far as the selected one stays in sight: what
		 * shows follows from the width it has now, not from the widths
		 * it had before
		 */
		while (first < sel && first + countVisibleTabs(tPtr, first, scrollRoom(tPtr)) <= sel)
			first++;
		setFirstVisible(tPtr, first);
	} else {
		tPtr->flags.dontFitAll = 0;
		tPtr->firstVisible = 0;
		tPtr->visibleTabs = n;
	}
}

/*
 * How far a tab's left side stands in from its left edge, row by row
 * (0: the top): a short 45-degree corner, the slant, and a flare of the
 * same size where it meets the page. The right side mirrors it. One
 * profile for the fill and the outline, so the edge is one clean pixel.
 */
static int tabInset(int row, int rows)
{
	static const int corner = TAB_CORNER;
	int bottom = rows - 1, from, to, a, b;

	if (row <= corner)
		return TAB_SLANT - row;
	if (row >= bottom - corner)
		return bottom - row;
	/* the slant, from (corner, TAB_SLANT - corner) to (bottom - corner, corner), rounded */
	from = corner;
	to = bottom - corner;
	a = TAB_SLANT - corner;
	b = corner;
	return a + ((b - a) * (row - from) * 2 + (b < a ? -1 : 1) * (to - from)) / (2 * (to - from));
}

static void drawTab(TabView *tPtr, WMPainter *p, int x, int width, Bool selected)
{
	WMScreen *scr = tPtr->view->screen;
	/* the selected one stands higher and covers the top edge of the page; the others end above it */
	int top = selected ? 0 : TAB_RAISE, rows = tPtr->tabHeight - top - (selected ? 0 : 1), r;
	WMColor *back;

	if (rows < 2 * TAB_CORNER + 2 || width < 2 * TAB_SLANT)
		return;
	/* the tabs behind: darker, halfway to the dark edge (NeXT's #848484); the edges
	 * the same for all, as a button's: light top and left, black and a dark inner
	 * shadow on the right */
	if (selected)
		back = WMRetainColor(scr->gray);
	else
		back = WMCreateRGBColor(scr, (unsigned short)((scr->gray->red + scr->darkGray->red) / 2u),
					(unsigned short)((scr->gray->green + scr->darkGray->green) / 2u),
					(unsigned short)((scr->gray->blue + scr->darkGray->blue) / 2u), True);

	for (r = 0; r < rows; r++) {
		int y = top + r, in = tabInset(r, rows), left = x + in, right = x + width - 1 - in;
		/* where the row above ended: the outline joins it without gaps on the steep corner */
		int prevIn = r > 0 ? tabInset(r - 1, rows) : in;
		int span = prevIn - in > 1 ? prevIn - in : 1;

		if (r == 0) {
			WMPaintFillRect(p, scr->white, left, y, (unsigned)(right - left), 1);
			WMPaintFillRect(p, scr->black, right, y, 1, 1);
			continue;
		}
		if (right - left > 2 * span)
			WMPaintFillRect(p, back, left + span, y, (unsigned)(right - left - 2 * span), 1);
		WMPaintFillRect(p, scr->white, left, y, (unsigned)span, 1);
		WMPaintFillRect(p, scr->black, right - span + 1, y, (unsigned)span, 1);
		/* the inner shadow, not on the row where the page begins */
		if (!(selected && r == rows - 1))
			WMPaintFillRect(p, scr->darkGray, right - span, y, 1, 1);
	}
	WMReleaseColor(back);
}

/* the partial tab at one end when the tabs do not fit, pointing where they scroll */
static void drawScrollArrow(TabView *tPtr, WMPainter *p, int cx, int cy, Bool left, Bool active);

static void drawScrollStub(TabView *tPtr, WMPainter *p, Bool left, Bool active)
{
	int w = (int)tPtr->view->size.width;

	/* the slant toward the tabs goes under the neighbouring tab */
	if (left) {
		drawTab(tPtr, p, 0, SCROLL_STUB + TAB_SLANT, False);
	} else {
		int x = endOfVisibleTabs(tPtr) - TAB_SLANT;

		/* a single tab wider than the view leaves no room for it */
		if (w - x < 2 * TAB_SLANT)
			return;
		drawTab(tPtr, p, x, w - x, False);
	}

	drawScrollArrow(tPtr, p, left ? (TAB_SLANT + SCROLL_STUB) / 2 : w - (TAB_SLANT + SCROLL_STUB) / 2,
			TAB_RAISE + (tPtr->tabHeight - TAB_RAISE) / 2, left, active);
}

/* where the button at one end of the underlined tabs is */
static WMRect arrowButtonRect(TabView *tPtr, Bool left)
{
	WMRect r;
	int room = tPtr->tabHeight - UL_BAR, size = WMIN(UL_ARROW_BUTTON, room - 4);

	r.size.width = r.size.height = (unsigned)WMAX(size, 12);
	r.pos.x = left ? 0 : (int)tPtr->view->size.width - (int)r.size.width;
	r.pos.y = (room - (int)r.size.height) / 2;
	return r;
}

/*
 * A button at one end of the underlined tabs, as a push button of the
 * window (its face, its relief, pushed in while held) with the scrollers'
 * arrow; when there is nothing more that way, as a disabled button: its arrow dimmed.
 */
static void drawArrowButton(TabView *tPtr, WMPainter *p, Bool left, Bool active)
{
	WMScreen *scr = tPtr->view->screen;
	WMRect r = arrowButtonRect(tPtr, left);
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray), held, on = active && tPtr->flags.enabled;
	int x = r.pos.x, y = r.pos.y, w = (int)r.size.width, h = (int)r.size.height;
	double xy[6], x0, y0, x1, y1, mid = UL_ARROW_SIZE / 2.0;
	uint32_t ink;

	held = on && tPtr->flags.pressedArrow == (left ? 1 : 2);
	WMPaintFillRect(p, held ? (themed ? scr->gray : scr->white) : (themed ? scr->control : scr->gray),
			x, y, (unsigned)w, (unsigned)h);
	W_PaintBezel(p, tPtr->view, W_BezelKnob, x, y, (unsigned)w, (unsigned)h, held ? WRPushed : WRRaised);
	ink = W_ColorToPixel(!on ? scr->disabledText : themed ? scr->mark : (held ? scr->darkGray : scr->black));
	/* the arrow in the middle, a pixel lower and to the right while held, as a button's text */
	x0 = x + (w - UL_ARROW_SIZE) / 2 + (held ? 1 : 0);
	y0 = y + (h - UL_ARROW_SIZE) / 2 + (held ? 1 : 0);
	x1 = x0 + UL_ARROW_SIZE;
	y1 = y0 + UL_ARROW_SIZE;
	xy[0] = left ? x0 + 1 : x1 - 1;
	xy[1] = y0 + mid;
	xy[2] = left ? x1 - 1 : x0 + 1;
	xy[3] = y0;
	xy[4] = left ? x1 - 1 : x0 + 1;
	xy[5] = y1;
	W_PaintSmoothPolygon(p, xy, 3, ink, ink, y0, y1);
}

/* the underlined tabs that do not fit: a button at each end */
static void drawUnderlineArrows(TabView *tPtr, WMPainter *p)
{
	drawArrowButton(tPtr, p, True, tPtr->firstVisible > 0);
	drawArrowButton(tPtr, p, False, tPtr->firstVisible + tPtr->visibleTabs < itemCount(tPtr));
}

/* a small triangle at (cx, cy) pointing left or right; dimmed when there is nothing that way */
static void drawScrollArrow(TabView *tPtr, WMPainter *p, int cx, int cy, Bool left, Bool active)
{
	WMScreen *scr = tPtr->view->screen;
	int d = left ? -(ARROW_HALF * 3 / 4) : ARROW_HALF * 3 / 4;
	WMPoint arrow[3];

	arrow[0].x = cx + d;
	arrow[0].y = cy;
	arrow[1].x = cx - d;
	arrow[1].y = cy - ARROW_HALF;
	arrow[2].x = cx - d;
	arrow[2].y = cy + ARROW_HALF;
	W_PaintFillPolygon(p, active && tPtr->flags.enabled ? scr->black : scr->disabledText, arrow, 3);
}

static void paintUnderlineTabs(TabView *tPtr, WMPainter *p)
{
	WMScreen *scr = tPtr->view->screen;
	int w = (int)tPtr->view->size.width, th = tPtr->tabHeight, i;

	WMPaintFillRect(p, scr->gray, 0, 0, (unsigned)w, (unsigned)th);
	WMPaintFillRect(p, scr->separator, 0, th - 1, (unsigned)w, 1);
	if (tPtr->flags.dontFitAll)
		drawUnderlineArrows(tPtr, p);
	/* the lines between the names: as tall as the text, in the middle of the room between them */
	if (tPtr->flags.separators) {
		int lh = WMAX(WMFontHeight(tPtr->font), WMFontHeight(tPtr->boldFont)) * 3 / 4;
		int ly = (th - UL_BAR - lh) / 2;

		for (i = tPtr->firstVisible + 1; i < tPtr->firstVisible + tPtr->visibleTabs; i++)
			WMPaintFillRect(p, scr->separator, positionOfTab(tPtr, i), ly, 1, (unsigned)WMAX(lh, 1));
	}
	for (i = tPtr->firstVisible; i < tPtr->firstVisible + tPtr->visibleTabs; i++) {
		TabViewItem *item = itemAt(tPtr, i);
		Bool sel = i == tPtr->selectedItem;
		WMFont *f = sel ? tPtr->boldFont : tPtr->font;
		int x = positionOfTab(tPtr, i), tw;
		WMColor *ink = !tPtr->flags.enabled || !item->enabled ? scr->disabledText : sel ? scr->text : scr->secondaryText;

		if (item->label) {
			tw = WMWidthOfString(f, item->label, -1);
			WMPaintString(p, f, ink, x + (item->tabWidth - tw) / 2,
				      (th - UL_BAR - (int)WMFontHeight(f)) / 2, item->label, -1);
		}
		if (sel)
			WMPaintFillRect(p, tPtr->flags.enabled ? scr->accent : scr->disabledText, x + UL_INSET, th - UL_BAR,
					(unsigned)WMAX(1, item->tabWidth - 2 * UL_INSET), UL_BAR);
	}
}

/*
 * The soft look: the tabs side by side in one rounded strip (the chosen one
 * lighter, raised in its own rounded piece) above a card for the page, at
 * the places of the classic tabs, so pointing at them works the same.
 */
static void paintSoftTabs(TabView *tPtr, WMPainter *p)
{
	WMScreen *scr = tPtr->view->screen;
	int first = tPtr->firstVisible, count = tPtr->visibleTabs, sel = tPtr->selectedItem, i, x0, x1;
	int y = TAB_RAISE, h = tPtr->tabHeight - TAB_RAISE - 1, labelY = TAB_RAISE + TAB_TOP_PADDING;
	uint32_t face = W_ColorToPixel(scr->control), text = W_ColorToPixel(scr->text);
	uint32_t strip = W_MixPixels(face, text, 0.06), line = W_MixPixels(face, text, 0.3);
	double r;

	if (count <= 0 || h <= 0)
		return;
	if (tPtr->flags.dontFitAll) {
		drawScrollStub(tPtr, p, False, first + count < itemCount(tPtr));
		drawScrollStub(tPtr, p, True, first > 0);
	}
	x0 = positionOfTab(tPtr, first);
	x1 = positionOfTab(tPtr, first + count - 1) + itemAt(tPtr, first + count - 1)->tabWidth;
	r = W_BezelRadius(scr, W_BezelTab, (unsigned)(x1 - x0), (unsigned)h);
	W_PaintRoundRect(p, strip, strip, x0, y, x1 - x0, h, r);
	W_PaintRoundRectOutline(p, line, x0, y, x1 - x0, h, r, 1);
	for (i = first; i < first + count; i++) {
		int x = positionOfTab(tPtr, i), tw = itemAt(tPtr, i)->tabWidth;

		if (i == sel) {
			uint32_t lit = W_ColorToPixel(scr->base);

			W_PaintRoundRect(p, lit, lit, x + 1, y + 1, tw - 2, h - 2, WMAX(r - 1, 2));
			W_PaintRoundRectOutline(p, line, x, y, tw, h, r, 1);
		} else if (i > first && i - 1 != sel) {
			/* a thin line between two tabs not chosen */
			W_PaintBlendRect(p, x, y + h / 4, 1, (unsigned)(h / 2), line);
		}
	}
	for (i = first; i < first + count; i++) {
		TabViewItem *item = itemAt(tPtr, i);
		int lw;

		if (!item->label)
			continue;
		lw = WMWidthOfString(tPtr->font, item->label, -1);
		WMPaintString(p, tPtr->font, tPtr->flags.enabled && item->enabled ? scr->text : scr->disabledText,
			      positionOfTab(tPtr, i) + (item->tabWidth - lw) / 2, labelY, item->label, -1);
	}
}

/* the soft look: the page's card over what it holds, its rounded corners not covered */
static void overPaintTabView(WMView *view, WMPainter *p, void *data)
{
	TabView *tPtr = data;
	int w = (int)view->size.width, h = (int)view->size.height, top;

	if (!view->screen->look.soft || underlined(tPtr) || tPtr->flags.type == WTNoTabsNoBorder)
		return;
	top = tPtr->flags.type == WTTopTabsBevelBorder ? tPtr->tabHeight - 1 : 0;
	if (h > top)
		W_PaintBezel(p, view, W_BezelCard, 0, top, (unsigned)w, (unsigned)(h - top),
			     tPtr->flags.type == WTNoTabsLineBorder ? WRSimple : WRGroove);
}

static void paintTabView(WMView *view, WMPainter *p, void *data)
{
	TabView *tPtr = data;
	WMScreen *scr = view->screen;
	int w = (int)view->size.width, h = (int)view->size.height, th = tPtr->tabHeight, i;

	if (scr->look.soft && !underlined(tPtr)) {
		if (tPtr->flags.type == WTTopTabsBevelBorder)
			paintSoftTabs(tPtr, p);
		return;	/* the page: overPaintTabView */
	}
	if (underlined(tPtr)) {
		paintUnderlineTabs(tPtr, p);
	} else if (tPtr->flags.type == WTTopTabsBevelBorder) {
		int first = tPtr->firstVisible, count = tPtr->visibleTabs, sel = tPtr->selectedItem;
		Bool selVisible = sel >= first && sel < first + count;
		int labelY = TAB_RAISE + TAB_TOP_PADDING;

		/* back to front: the scroll stubs, the other tabs (each over its right
		 * neighbour), then the selected one */
		if (tPtr->flags.dontFitAll) {
			drawScrollStub(tPtr, p, False, first + count < itemCount(tPtr));
			drawScrollStub(tPtr, p, True, first > 0);
		}
		for (i = first + count - 1; i >= first; i--)
			if (i != sel)
				drawTab(tPtr, p, positionOfTab(tPtr, i), itemAt(tPtr, i)->tabWidth, False);
		if (selVisible) {
			int px = positionOfTab(tPtr, sel);

			drawTab(tPtr, p, px, itemAt(tPtr, sel)->tabWidth, True);
			WMPaintLine(p, scr->white, 0, th - 1, px, th - 1);
			WMPaintLine(p, scr->white, px + itemAt(tPtr, sel)->tabWidth, th - 1, w - 1, th - 1);
		} else {
			WMPaintLine(p, scr->white, 0, th - 1, w - 1, th - 1);
		}
		for (i = first; i < first + count; i++) {
			TabViewItem *item = itemAt(tPtr, i);
			int lw;

			if (!item->label)
				continue;
			/* centred: with uniform tabs the label can be narrower than the tab */
			lw = WMWidthOfString(tPtr->font, item->label, -1);
			WMPaintString(p, tPtr->font, tPtr->flags.enabled && item->enabled ?
				      scr->text : scr->disabledText,
				      positionOfTab(tPtr, i) + (item->tabWidth - lw) / 2, labelY,
				      item->label, -1);
		}
		/* the page: the top edge comes from the tabs */
		WMPaintLine(p, scr->white, 0, th - 1, 0, h - 1);
		WMPaintLine(p, scr->darkGray, 1, h - 2, w - 2, h - 2);
		WMPaintLine(p, scr->black, 0, h - 1, w - 1, h - 1);
		WMPaintLine(p, scr->darkGray, w - 2, th, w - 2, h - 2);
		WMPaintLine(p, scr->black, w - 1, th - 1, w - 1, h - 1);
	} else if (tPtr->flags.type == WTNoTabsBevelBorder) {
		WMPaintRelief(p, 0, 0, (unsigned)w, (unsigned)h, WRRaised);
	} else if (tPtr->flags.type == WTNoTabsLineBorder) {
		WMPaintRect(p, scr->black, 0, 0, (unsigned)w, (unsigned)h);
	}
}

static int tabAt(TabView *tPtr, int x, int y)
{
	int i, sel = tPtr->selectedItem;

	if (!hasTabs(tPtr) || y < 0 || y >= tPtr->tabHeight)
		return -1;
	if (underlined(tPtr)) {
		for (i = tPtr->firstVisible; i < tPtr->firstVisible + tPtr->visibleTabs; i++) {
			int px = positionOfTab(tPtr, i);

			if (x >= px && x < px + itemAt(tPtr, i)->tabWidth)
				return i;
		}
		return -1;
	}
	/* the selected tab is in front, slants included */
	if (sel >= tPtr->firstVisible && sel < tPtr->firstVisible + tPtr->visibleTabs) {
		int px = positionOfTab(tPtr, sel);

		if (x >= px && x < px + itemAt(tPtr, sel)->tabWidth)
			return sel;
	}
	/* the others stand lower, and meet halfway along their shared slant */
	if (y < TAB_RAISE)
		return -1;
	for (i = tPtr->firstVisible; i < tPtr->firstVisible + tPtr->visibleTabs; i++) {
		int px = positionOfTab(tPtr, i);

		if (x >= px + TAB_SLANT / 2 && x < px + itemAt(tPtr, i)->tabWidth - TAB_SLANT / 2)
			return i;
	}
	return -1;
}

static void handleActionEvents(WMEvent *event, void *data)
{
	TabView *tPtr = data;

	if (!tPtr->flags.enabled)
		return;
	if (event->type == ButtonPress && event->y < tPtr->tabHeight) {
		int i;

		if (event->button == Button4) {
			WMSelectPreviousTabViewItem(tPtr);
			return;
		}
		if (event->button == Button5) {
			WMSelectNextTabViewItem(tPtr);
			return;
		}
		if (event->button != Button1)
			return;
		if (tPtr->flags.dontFitAll) {
			if (event->x < scrollRoom(tPtr)) {
				if (tPtr->firstVisible > 0) {
					setFirstVisible(tPtr, tPtr->firstVisible - 1);
					tPtr->flags.pressedArrow = 1;	/* pushed in until released */
					W_InvalidateView(tPtr->view);
				}
				return;
			}
			if (event->x >= endOfVisibleTabs(tPtr)) {
				if (tPtr->firstVisible + tPtr->visibleTabs < itemCount(tPtr)) {
					setFirstVisible(tPtr, tPtr->firstVisible + 1);
					tPtr->flags.pressedArrow = 2;
					W_InvalidateView(tPtr->view);
				}
				return;
			}
		}
		i = tabAt(tPtr, event->x, event->y);
		if (i >= 0 && itemAt(tPtr, i)->enabled)
			WMSelectTabViewItemAtIndex(tPtr, i);
	} else if (event->type == ButtonRelease && tPtr->flags.pressedArrow) {
		tPtr->flags.pressedArrow = 0;
		W_InvalidateView(tPtr->view);
	} else if (event->type == KeyPress && (event->state & ControlMask)) {
		if (event->keysym == WK_Page_Up)
			WMSelectPreviousTabViewItem(tPtr);
		else if (event->keysym == WK_Page_Down)
			WMSelectNextTabViewItem(tPtr);
		else
			WMRelayToNextResponder(tPtr->view, event);
	} else if (event->type == KeyPress) {
		WMRelayToNextResponder(tPtr->view, event);
	}
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	rearrange(view->self);
}

static W_ViewDelegate tabDelegate = { NULL, NULL, didResize, NULL, NULL };

static void destroyItemList(TabView *tPtr)
{
	int i;

	for (i = 0; i < itemCount(tPtr); i++) {
		TabViewItem *item = itemAt(tPtr, i);

		item->tabView = NULL;
		WMDestroyTabViewItem(item);
	}
	WMFreeArray(tPtr->items);
}

static void handleEvents(WMEvent *event, void *data)
{
	TabView *tPtr = data;

	if (event->type == DestroyNotify) {
		destroyItemList(tPtr);
		WMReleaseFont(tPtr->font);
		WMReleaseFont(tPtr->boldFont);
		wfree(tPtr);
	}
}

static WMFont *boldOf(WMScreen *scr, WMFont *font)
{
	WMFont *bold = WMCopyFontWithStyle(scr, font, WFBold);

	return bold ? bold : WMRetainFont(font);
}

WMTabView *WMCreateTabView(WMWidget *parent)
{
	TabView *tPtr = wmalloc(sizeof(TabView));
	WMScreen *scr = W_VIEW(parent)->screen;

	tPtr->widgetClass = WC_TabView;
	tPtr->view = W_CreateView(W_VIEW(parent));
	tPtr->view->self = tPtr;
	tPtr->view->measure = &measureProcs;
	tPtr->view->delegate = &tabDelegate;
	tPtr->items = WMCreateArray(8);
	tPtr->selectedItem = -1;
	/* the labels of the tabs a little larger than the text of the pages, so they read as titles */
	{
		char *spec = wstrprintf("%s:pixelsize=%d", scr->normalFont->family, WMFontPixelSize(scr->normalFont) + 2);

		tPtr->font = WMCreateFont(scr, spec);
		wfree(spec);
		if (tPtr->font == NULL)
			tPtr->font = WMRetainFont(scr->normalFont);
		tPtr->boldFont = boldOf(scr, tPtr->font);
	}
	tPtr->flags.type = scr->tabViewType;
	tPtr->flags.bordered = 1;
	tPtr->flags.uniformTabs = 0;
	tPtr->flags.enabled = 1;
	tPtr->tabHeight = tabHeightFor(tPtr);
	WMSetViewPaintProc(tPtr->view, paintTabView, tPtr);
	W_SetViewOverPaintProc(tPtr->view, overPaintTabView);
	WMCreateEventHandler(tPtr->view, StructureNotifyMask, handleEvents, tPtr);
	WMCreateEventHandler(tPtr->view, ButtonPressMask | ButtonReleaseMask | KeyPressMask, handleActionEvents, tPtr);
	W_ResizeView(tPtr->view, DEFAULT_SIZE, DEFAULT_SIZE);
	return tPtr;
}

/* the border around the pages: the bevelled kinds, not the underlined one nor the bare one */
static int pageBorder(TabView *tPtr)
{
	return tPtr->flags.type != WTNoTabsNoBorder && !underlined(tPtr) ? 1 : 0;
}

WMSize WMGetTabViewContentSize(WMTabView *tPtr)
{
	int b = pageBorder(tPtr);
	WMSize s;

	s.width = (unsigned)WMAX(1, (int)tPtr->view->size.width - 3 * b);
	s.height = (unsigned)WMAX(1, (int)tPtr->view->size.height - tPtr->tabHeight - 3 * b);
	return s;
}

static void rearrange(TabView *tPtr)
{
	int i, b = pageBorder(tPtr);
	WMSize s = WMGetTabViewContentSize(tPtr);

	recalcTabWidth(tPtr);
	for (i = 0; i < itemCount(tPtr); i++) {
		W_View *v = itemAt(tPtr, i)->view;

		if (v == NULL)
			continue;
		W_MoveView(v, b, tPtr->tabHeight + b);
		W_ResizeView(v, s.width, s.height);
	}
	W_InvalidateView(tPtr->view);
}

void WMSetTabViewType(WMTabView *tPtr, WMTabViewType type)
{
	tPtr->flags.type = type;
	tPtr->tabHeight = tabHeightFor(tPtr);
	rearrange(tPtr);
}

void WMSetTabViewEnabled(WMTabView *tPtr, Bool flag)
{
	tPtr->flags.enabled = flag ? 1 : 0;
	W_InvalidateView(tPtr->view);
}

void WMSetTabViewSeparators(WMTabView *tPtr, Bool flag)
{
	tPtr->flags.separators = flag ? 1 : 0;
	rearrange(tPtr);	/* the room around the lines */
	W_InvalidateView(tPtr->view);
}

Bool WMGetTabViewSeparators(WMTabView *tPtr)
{
	return tPtr->flags.separators ? True : False;
}

void WMSetTabViewFont(WMTabView *tPtr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(tPtr->font);
	WMReleaseFont(tPtr->boldFont);
	tPtr->font = font;
	tPtr->boldFont = boldOf(tPtr->view->screen, font);
	tPtr->tabHeight = tabHeightFor(tPtr);
	rearrange(tPtr);
	W_InvalidateLayout(tPtr->view);
}

void WMSetDefaultTabViewType(WMScreen *scr, WMTabViewType type)
{
	scr->tabViewType = type;
}

int WMGetTabViewTabHeight(WMTabView *tPtr)
{
	return tPtr->tabHeight;
}

void WMAddItemInTabView(WMTabView *tPtr, WMTabViewItem *item)
{
	WMInsertItemInTabView(tPtr, itemCount(tPtr), item);
}

void WMInsertItemInTabView(WMTabView *tPtr, int index, WMTabViewItem *item)
{
	if (index < 0 || index > itemCount(tPtr))
		index = itemCount(tPtr);
	WMInsertInArray(tPtr->items, index, item);
	item->tabView = tPtr;
	if (item->view && item->view->parent != tPtr->view)
		W_ReparentView(item->view, tPtr->view, 0, 0);
	if (tPtr->selectedItem >= index)
		tPtr->selectedItem++;
	rearrange(tPtr);
	if (tPtr->selectedItem < 0)
		WMSelectTabViewItemAtIndex(tPtr, index);
	else if (item->view)
		W_UnmapView(item->view);
	if (tPtr->delegate && tPtr->delegate->didChangeNumberOfItems)
		tPtr->delegate->didChangeNumberOfItems(tPtr->delegate, tPtr);
	W_InvalidateLayout(tPtr->view);
}

void WMRemoveTabViewItem(WMTabView *tPtr, WMTabViewItem *item)
{
	int i = WMFindInArray(tPtr->items, NULL, item);

	if (i == WM_NOTFOUND)
		return;
	WMDeleteFromArray(tPtr->items, i);
	item->tabView = NULL;
	if (item->view)
		W_UnmapView(item->view);
	if (tPtr->selectedItem == i) {
		tPtr->selectedItem = -1;
		if (itemCount(tPtr) > 0)
			WMSelectTabViewItemAtIndex(tPtr, WMIN(i, itemCount(tPtr) - 1));
	} else if (tPtr->selectedItem > i) {
		tPtr->selectedItem--;
	}
	rearrange(tPtr);
	if (tPtr->delegate && tPtr->delegate->didChangeNumberOfItems)
		tPtr->delegate->didChangeNumberOfItems(tPtr->delegate, tPtr);
	W_InvalidateLayout(tPtr->view);
}

WMTabViewItem *WMAddTabViewItemWithView(WMTabView *tPtr, WMView *view, int identifier,
					const char *label)
{
	WMTabViewItem *item = WMCreateTabViewItem(identifier, label);

	WMSetTabViewItemView(item, view);
	WMAddItemInTabView(tPtr, item);
	return item;
}

WMBox *WMAddTabViewPage(WMTabView *tPtr, int identifier, const char *label)
{
	WMFrame *page = WMCreateFrame(tPtr);
	WMBox *column = WMCreateColumnBox(page);

	WMSetFrameRelief(page, WRFlat);
	WMSetViewExpandsToParent(WMWidgetView(column), WMPanelMargin, WMPanelMargin, WMPanelMargin, WMPanelMargin);
	WMMapWidget(column);
	WMAddTabViewItemWithView(tPtr, WMWidgetView(page), identifier, label);
	return column;
}

WMTabViewItem *WMTabViewItemAtPoint(WMTabView *tPtr, int x, int y)
{
	int i = tabAt(tPtr, x, y);

	return i >= 0 ? itemAt(tPtr, i) : NULL;
}

void WMSelectFirstTabViewItem(WMTabView *tPtr)
{
	WMSelectTabViewItemAtIndex(tPtr, 0);
}

void WMSelectLastTabViewItem(WMTabView *tPtr)
{
	WMSelectTabViewItemAtIndex(tPtr, itemCount(tPtr) - 1);
}

void WMSelectNextTabViewItem(WMTabView *tPtr)
{
	if (tPtr->selectedItem < itemCount(tPtr) - 1)
		WMSelectTabViewItemAtIndex(tPtr, tPtr->selectedItem + 1);
}

void WMSelectPreviousTabViewItem(WMTabView *tPtr)
{
	if (tPtr->selectedItem > 0)
		WMSelectTabViewItemAtIndex(tPtr, tPtr->selectedItem - 1);
}

WMTabViewItem *WMGetSelectedTabViewItem(WMTabView *tPtr)
{
	return tPtr->selectedItem >= 0 ? itemAt(tPtr, tPtr->selectedItem) : NULL;
}

void WMSelectTabViewItem(WMTabView *tPtr, WMTabViewItem *item)
{
	int i = WMFindInArray(tPtr->items, NULL, item);

	if (i != WM_NOTFOUND)
		WMSelectTabViewItemAtIndex(tPtr, i);
}

void WMSelectTabViewItemAtIndex(WMTabView *tPtr, int index)
{
	TabViewItem *item, *old;

	if (index < 0 || index >= itemCount(tPtr) || index == tPtr->selectedItem)
		return;
	item = itemAt(tPtr, index);
	if (tPtr->delegate && tPtr->delegate->shouldSelectItem &&
	    !tPtr->delegate->shouldSelectItem(tPtr->delegate, tPtr, item))
		return;
	if (tPtr->delegate && tPtr->delegate->willSelectItem)
		tPtr->delegate->willSelectItem(tPtr->delegate, tPtr, item);
	old = tPtr->selectedItem >= 0 ? itemAt(tPtr, tPtr->selectedItem) : NULL;
	if (old && old->view)
		W_UnmapView(old->view);
	tPtr->selectedItem = index;
	if (item->view)
		W_MapView(item->view);
	scrollToTab(tPtr, index);
	W_InvalidateView(tPtr->view);
	if (tPtr->delegate && tPtr->delegate->didSelectItem)
		tPtr->delegate->didSelectItem(tPtr->delegate, tPtr, item);
}

int WMGetTabViewItemCount(WMTabView *tPtr)
{
	return itemCount(tPtr);
}

WMTabViewItem *WMGetTabViewItemAtIndex(WMTabView *tPtr, int index)
{
	return itemAt(tPtr, index);
}

void WMSetTabViewDelegate(WMTabView *tPtr, WMTabViewDelegate *delegate)
{
	tPtr->delegate = delegate;
}

/* --- items ------------------------------------------------------------- */

WMTabViewItem *WMCreateTabViewItemWithIdentifier(int identifier)
{
	TabViewItem *item = wmalloc(sizeof(TabViewItem));

	item->identifier = identifier;
	item->enabled = 1;
	return item;
}

WMTabViewItem *WMCreateTabViewItem(int identifier, const char *label)
{
	TabViewItem *item = WMCreateTabViewItemWithIdentifier(identifier);

	WMSetTabViewItemLabel(item, label);
	return item;
}

void WMSetTabViewItemEnabled(WMTabViewItem *item, Bool flag)
{
	item->enabled = flag ? 1 : 0;
	if (item->tabView)
		W_InvalidateView(item->tabView->view);
}

int WMGetTabViewItemIdentifier(WMTabViewItem *item)
{
	return item->identifier;
}

void WMSetTabViewItemLabel(WMTabViewItem *item, const char *label)
{
	wfree(item->label);
	item->label = label ? wstrdup(label) : NULL;
	if (item->tabView) {
		rearrange(item->tabView);
		W_InvalidateLayout(item->tabView->view);
	}
}

char *WMGetTabViewItemLabel(WMTabViewItem *item)
{
	return item->label;
}

void WMSetTabViewItemView(WMTabViewItem *item, WMView *view)
{
	item->view = view;
	if (item->tabView && view) {
		if (view->parent != item->tabView->view)
			W_ReparentView(view, item->tabView->view, 0, 0);
		rearrange(item->tabView);
	}
}

WMView *WMGetTabViewItemView(WMTabViewItem *item)
{
	return item->view;
}

void WMDestroyTabViewItem(WMTabViewItem *item)
{
	if (item->tabView)
		WMRemoveTabViewItem(item->tabView, item);
	wfree(item->label);
	/* the view belongs to the widget tree and is destroyed with it */
	wfree(item);
}

/* --- what it needs (layout.c): its largest page, the row of tabs above it -------------------------- */

static WMSize pageNeeds(W_View *v)
{
	return v->self && W_WidgetMeasures(v->self) ? WMGetWidgetPreferredSize(v->self) : v->size;
}

/* the width of the names in a row, nothing scrolled */
static int tabsWidth(TabView *tPtr)
{
	int i, n = itemCount(tPtr), total = 0;

	for (i = 0; i < n; i++) {
		const char *label = itemAt(tPtr, i)->label;

		if (underlined(tPtr))
			total += (label ? WMWidthOfString(tPtr->boldFont, label, -1) : 0) +
				 2 * (tPtr->flags.separators ? UL_PAD_SEP : UL_PAD_MIN);
		else
			total += (label ? WMWidthOfString(tPtr->font, label, -1) : 0) + 2 * (TAB_SLANT + TAB_PADDING) - overlap(tPtr);
	}
	return hasTabs(tPtr) ? total + 2 * (underlined(tPtr) ? 0 : SIDE_MARGIN) + overlap(tPtr) : 0;
}

static WMSize preferredSize(WMWidget *w)
{
	TabView *tPtr = (TabView *)w;
	int i, b = pageBorder(tPtr), width = 0, height = 0;
	WMSize s;

	for (i = 0; i < itemCount(tPtr); i++) {
		W_View *v = itemAt(tPtr, i)->view;

		if (v == NULL)
			continue;
		s = pageNeeds(v);
		width = WMAX(width, (int)s.width);
		height = WMAX(height, (int)s.height);
	}
	s.width = (unsigned)WMAX(tabsWidth(tPtr), width + 3 * b);
	s.height = (unsigned)(height + tPtr->tabHeight + 3 * b);
	return s;
}

/* at this width the pages wrap their texts: as tall as the tallest of them */
static int heightForWidth(WMWidget *w, int width)
{
	TabView *tPtr = (TabView *)w;
	int i, b = pageBorder(tPtr), inner = width - 3 * b, height = 0;

	for (i = 0; i < itemCount(tPtr); i++) {
		W_View *v = itemAt(tPtr, i)->view;
		int h;

		if (v == NULL)
			continue;
		h = v->self && W_WidgetMeasures(v->self) ? W_PreferredHeightForWidth(v->self, inner) : -1;
		height = WMAX(height, h >= 0 ? h : (int)pageNeeds(v).height);
	}
	return height + tPtr->tabHeight + 3 * b;
}

/* it measures itself when each of its pages does (boxes...); else it keeps the size it was given */
static Bool measuresItself(WMWidget *w)
{
	TabView *tPtr = (TabView *)w;
	int i;

	if (itemCount(tPtr) == 0)
		return False;
	for (i = 0; i < itemCount(tPtr); i++) {
		W_View *v = itemAt(tPtr, i)->view;

		if (v == NULL || v->self == NULL || !W_WidgetMeasures(v->self))
			return False;
	}
	return True;
}
