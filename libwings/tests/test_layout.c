/*
 * test_layout.c -- responsive windows: sizes measured from what widgets show,
 * boxes adding them up, windows following their size and never smaller than
 * their content
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"
#include "WINGsP.h"

/* the height the switch needs at its width */
#define W_ButtonHeightForWidthForTest(b) W_ButtonHeightForWidth((b), (int)WMGetViewSize(WMWidgetView(b)).width)

static WMSize sizeOf(WMWidget *w)
{
	return WMGetViewSize(WMWidgetView(w));
}

static int textWidth(const char *text)
{
	WMFont *font = WMDefaultSystemFont(tScreen);

	return WMWidthOfString(font, text, (int)strlen(text));
}

static void testButtonFitsItsText(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush), *sw = WMCreateButton(win, WBTSwitch);
	WMSize p, q;

	WMSetButtonText(b, "Take Screenshot");
	p = WMGetWidgetPreferredSize(b);
	CHECK((int)p.width >= textWidth("Take Screenshot") + 11);	/* the inset of the painter: one line */
	CHECK((int)p.height >= (int)WMFontHeight(WMDefaultSystemFont(tScreen)));
	/* an image beside the text: more room */
	WMSetButtonImage(b, WMGetSystemPixmap(tScreen, WSIReturnArrow));
	WMSetButtonImagePosition(b, WIPRight);
	q = WMGetWidgetPreferredSize(b);
	CHECK(q.width > p.width);
	/* a switch: its mark and its text, no border */
	WMSetButtonText(sw, "Include the pointer");
	p = WMGetWidgetPreferredSize(sw);
	CHECK((int)p.width >= textWidth("Include the pointer") + 16);
	WMDestroyWidget(win);
}

static void testOwnSize(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMLabel *l = WMCreateLabel(win);
	WMSize p;

	WMSetLabelText(l, "abc");
	WMSetWidgetPreferredSize(l, 200, 0);	/* the width given, the height measured */
	p = WMGetWidgetPreferredSize(l);
	CHECK_INT(p.width, 200);
	CHECK((int)p.height >= (int)WMFontHeight(WMDefaultSystemFont(tScreen)));
	WMDestroyWidget(win);
}

static void testPopUpTakesItsLongestItem(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMPopUpButton *pop = WMCreatePopUpButton(win);

	WMAddPopUpButtonItem(pop, "a");
	WMAddPopUpButtonItem(pop, "a much longer item of the list");
	CHECK((int)WMGetWidgetPreferredSize(pop).width > textWidth("a much longer item of the list"));
	WMDestroyWidget(win);
}

/* a row: the label at its size, the field taking the rest, the button at the end */
static void testRow(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *row = WMCreateRowBox(content);
	WMLabel *l = WMCreateLabel(row);
	WMTextField *f = WMCreateTextField(row);
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);
	WMSize win0;

	WMSetLabelText(l, "Name");
	WMSetButtonText(b, "OK");
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(row, f, True, True);
	WMAddBoxWidget(row, b, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMResizeWidget(win, 600, 200);
	WMRelayoutWindow(win);
	CHECK_INT(sizeOf(l).width, WMGetWidgetPreferredSize(l).width);
	CHECK_INT(sizeOf(b).width, WMGetWidgetPreferredSize(b).width);
	/* the margins, the spacing, and the field gets the rest */
	CHECK_INT(WMGetViewPosition(WMWidgetView(b)).x + (int)sizeOf(b).width, 600 - 2 * WMDefaultMargin);
	CHECK_INT(sizeOf(l).width + sizeOf(f).width + sizeOf(b).width + 2 * WMDefaultSpacing,
		  600 - 2 * WMDefaultMargin);
	/* wider: only the field grows */
	win0 = sizeOf(f);
	WMResizeWidget(win, 800, 200);
	CHECK_INT(sizeOf(f).width, win0.width + 200);
	CHECK_INT(sizeOf(b).width, WMGetWidgetPreferredSize(b).width);
	/* the widgets are shown with their box */
	CHECK(WMWidgetIsMapped(l));
	WMDestroyWidget(win);
}

/* the window never smaller than what it holds, even when asked */
static void testWindowMinimum(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMButton *b = WMCreateButton(content, WBTMomentaryPush);
	WMSize need;

	WMSetButtonText(b, "A button with a rather long text in it");
	WMAddBoxWidget(content, b, False, False);
	WMRelayoutWindow(win);
	need = WMGetWidgetPreferredSize(content);
	CHECK((int)need.width >= textWidth("A button with a rather long text in it") + 2 * WMDefaultMargin);
	WMResizeWidget(win, 50, 20);
	CHECK(sizeOf(win).width >= need.width);
	CHECK(sizeOf(win).height >= need.height);
	CHECK_INT(sizeOf(b).width, WMGetWidgetPreferredSize(b).width);	/* not cut */
	/* a longer text: the window grows with it */
	WMSetButtonText(b, "A button with a much, much longer text in it than before");
	WMRelayoutWindow(win);
	CHECK(sizeOf(win).width >= (unsigned)textWidth("A button with a much, much longer text in it than before"));
	WMDestroyWidget(win);
}

/* a spring pushes what follows to the far end; nested boxes add up */
static void testSpringAndNesting(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *row = WMCreateRowBox(content);
	WMButton *ok = WMCreateButton(row, WBTMomentaryPush);
	WMSize r;

	WMAddBoxSpace(content, 0, True);	/* the row at the bottom */
	WMAddBoxSpace(row, 0, True);
	WMSetButtonText(ok, "OK");
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMResizeWidget(win, 500, 300);
	WMRelayoutWindow(win);
	r = WMGetWidgetPreferredSize(row);
	CHECK_INT(r.width, WMGetWidgetPreferredSize(ok).width + WMDefaultSpacing);
	CHECK_INT(tPos(ok).x + (int)sizeOf(ok).width, 500 - WMDefaultMargin);
	/* the row at the bottom */
	CHECK_INT(WMGetViewPosition(WMWidgetView(row)).y + (int)sizeOf(row).height, 300 - WMDefaultMargin);
	WMDestroyWidget(win);
}

/* a column puts what does not fill at its left */
static void testColumnStartsLeft(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMButton *r = WMCreateButton(content, WBTRadio);

	WMSetButtonText(r, "Every monitor");
	WMAddBoxWidget(content, r, False, False);
	WMResizeWidget(win, 500, 300);
	WMRelayoutWindow(win);
	CHECK_INT(WMGetViewPosition(WMWidgetView(r)).x, WMDefaultMargin);
	CHECK_INT(sizeOf(r).width, WMGetWidgetPreferredSize(r).width);
	WMDestroyWidget(win);
}

/* a widget made in another box moves into the one it is added to */
static void testAdopted(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *row = WMCreateRowBox(content);
	WMLabel *l = WMCreateLabel(content);	/* made in the column */
	WMButton *b = WMCreateButton(content, WBTMomentaryPush);

	WMSetLabelText(l, "Label");
	WMSetButtonText(b, "Button");
	WMAddBoxSpace(content, 30, False);
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(row, b, False, False);
	WMAddBoxWidget(content, row, False, True);
	WMResizeWidget(win, 400, 200);
	WMRelayoutWindow(win);
	CHECK(WMWidgetView(l) != NULL);
	CHECK_INT(tPos(l).y, tPos(b).y + ((int)sizeOf(b).height - (int)sizeOf(l).height) / 2);
	CHECK(tPos(l).y >= WMDefaultMargin + 30);	/* below the gap: placed in the row */
	CHECK_INT(tPos(b).x, tPos(l).x + (int)sizeOf(l).width + WMDefaultSpacing);
	WMDestroyWidget(win);
}

/* a frame that fills grows with the window and shrinks back with it */
static void testNoRatchet(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMFrame *line = WMCreateFrame(content);
	WMButton *b = WMCreateButton(content, WBTMomentaryPush);

	WMSetButtonText(b, "OK");
	WMAddBoxSubview(content, WMWidgetView(line), False, True, 2, 2, 0);
	WMAddBoxWidget(content, b, False, False);
	WMResizeWidget(win, 900, 400);
	WMRelayoutWindow(win);
	CHECK_INT(sizeOf(line).width, 900 - 2 * WMDefaultMargin);
	WMResizeWidget(win, 200, 150);
	WMRelayoutWindow(win);
	CHECK_INT(sizeOf(win).width, 200);
	CHECK_INT(sizeOf(line).width, 200 - 2 * WMDefaultMargin);
	WMDestroyWidget(win);
}

/* a text that wraps: wider, fewer lines */
static void testWrappedText(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMLabel *l = WMCreateLabel(content);
	unsigned narrow, wide;

	WMSetLabelWraps(l, True);
	WMSetLabelText(l, "A long message that wraps over several lines when the window is narrow, "
			  "and takes fewer lines when the window is made wider by the user.");
	WMAddBoxWidget(content, l, False, True);
	WMResizeWidget(win, 300, 100);
	WMRelayoutWindow(win);
	narrow = sizeOf(l).height;
	WMResizeWidget(win, 1200, sizeOf(win).height);
	wide = sizeOf(l).height;
	CHECK(wide < narrow);
	CHECK(sizeOf(win).height >= narrow);	/* the minimum: the text at its measure */
	WMDestroyWidget(win);
}

/* a row: its label wraps in the room the control leaves, the row as tall as that; in a titled frame */
static void testRowAndFrameHeightForWidth(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *inside, *row;
	WMFrame *frame = WMCreateFrame(content);
	WMLabel *l;
	WMPopUpButton *p;
	WMButton *sw;
	unsigned wide, narrow;

	WMSetFrameTitle(frame, "Title");
	inside = WMCreateColumnBox(frame);
	WMSetViewExpandsToParent(WMWidgetView(inside), 20, 15, 15, 8);
	WMMapWidget(inside);
	row = WMCreateRowBox(inside);
	l = WMCreateLabel(row);
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, "The distance from the edge of the screen at which a dragged window starts to snap");
	WMAddBoxWidget(row, l, True, True);
	p = WMCreatePopUpButton(row);
	WMAddPopUpButtonItem(p, "One eighth of the screen");
	WMAddBoxWidget(row, p, False, False);
	WMAddBoxWidget(inside, row, False, True);
	sw = WMCreateButton(inside, WBTSwitch);
	WMSetButtonText(sw, "A switch whose text is long enough to need two lines when the frame is narrow, "
			    "and only one when it is wide");
	WMAddBoxWidget(inside, sw, False, True);
	WMAddBoxWidget(content, frame, False, True);

	CHECK(WMGetWidgetPreferredSize(frame).height > 20 + 8);	/* the frame measures its box and its edges */
	WMResizeWidget(win, 1400, 300);
	WMRelayoutWindow(win);
	wide = sizeOf(frame).height;
	WMResizeWidget(win, 500, sizeOf(win).height);
	WMRelayoutWindow(win);
	narrow = sizeOf(frame).height;
	CHECK(narrow > wide);	/* the texts wrapped: the frame grew */
	CHECK((int)sizeOf(l).height >= (int)WMGetLabelTextHeight(l, sizeOf(l).width) - 1);	/* no line cut */
	CHECK((int)sizeOf(sw).height >= W_ButtonHeightForWidthForTest(sw));
	WMDestroyWidget(win);
}

/* a widget hidden takes no room: the others close up, and open again when it shows */
static void testHiddenTakesNoRoom(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMButton *a = WMCreateButton(content, WBTMomentaryPush), *b = WMCreateButton(content, WBTMomentaryPush),
		 *c = WMCreateButton(content, WBTMomentaryPush);
	int yc;

	WMSetButtonText(a, "A");
	WMSetButtonText(b, "B");
	WMSetButtonText(c, "C");
	WMAddBoxWidget(content, a, False, False);
	WMAddBoxWidget(content, b, False, False);
	WMAddBoxWidget(content, c, False, False);
	WMRelayoutWindow(win);
	yc = WMGetViewPosition(WMWidgetView(c)).y;
	WMUnmapWidget(b);
	WMRelayoutWindow(win);
	CHECK_INT(WMGetViewPosition(WMWidgetView(c)).y, WMGetViewPosition(WMWidgetView(b)).y);
	WMMapWidget(b);
	WMRelayoutWindow(win);
	CHECK_INT(WMGetViewPosition(WMWidgetView(c)).y, yc);
	WMDestroyWidget(win);
}

/*
 * What is hidden is laid out when it shows: a page of widgets made while
 * hidden (in a box, or a frame that no box holds) shows them in their
 * places, the rows as tall as what they hold.
 */
static void checkRow(WMBox *row, WMButton *a, WMButton *b)
{
	CHECK_INT(sizeOf(row).height, WMGetWidgetPreferredSize(row).height);
	CHECK_INT(sizeOf(a).height, WMGetWidgetPreferredSize(a).height);
	CHECK_INT(WMGetViewPosition(WMWidgetView(b)).x,
		  WMGetViewPosition(WMWidgetView(a)).x + (int)sizeOf(a).width + WMDefaultSpacing);
}

/* a row put in the column empty, its buttons added after: the column makes room for them */
static WMBox *rowOfTwo(WMBox *column, const char *first, const char *second, WMButton **a, WMButton **b)
{
	WMBox *row = WMCreateRowBox(column);

	WMAddBoxWidget(column, row, False, True);
	*a = WMCreateButton(row, WBTMomentaryPush);
	*b = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(*a, first);
	WMSetButtonText(*b, second);
	WMAddBoxWidget(row, *a, False, False);
	WMAddBoxWidget(row, *b, False, False);
	return row;
}

static void testHiddenLaidOutWhenShown(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *page = WMCreateColumnBox(content), *inFrame, *row;
	WMFrame *frame = WMCreateFrame(win);
	WMButton *a, *b;

	WMResizeWidget(win, 400, 300);
	WMMapWidget(content);	/* shown, as WMMapSubwidgets does */
	WMAddBoxWidget(content, page, True, True);
	WMRelayoutWindow(win);
	WMUnmapWidget(page);
	row = rowOfTwo(page, "First", "Second", &a, &b);
	WMMapWidget(page);
	checkRow(row, a, b);

	/* a frame no box holds, hidden: its box laid out when it shows */
	WMResizeWidget(frame, 300, 200);
	inFrame = WMCreateColumnBox(frame);
	WMSetViewExpandsToParent(WMWidgetView(inFrame), 0, 0, 0, 0);
	WMMapWidget(inFrame);
	row = rowOfTwo(inFrame, "Third", "Fourth", &a, &b);
	WMMapWidget(frame);
	checkRow(row, a, b);
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();
	RUN(testButtonFitsItsText);
	RUN(testOwnSize);
	RUN(testPopUpTakesItsLongestItem);
	RUN(testRow);
	RUN(testWindowMinimum);
	RUN(testSpringAndNesting);
	RUN(testColumnStartsLeft);
	RUN(testAdopted);
	RUN(testNoRatchet);
	RUN(testWrappedText);
	RUN(testRowAndFrameHeightForWidth);
	RUN(testHiddenTakesNoRoom);
	RUN(testHiddenLaidOutWhenShown);
	tCloseScreen();
	return testsDone();
}
