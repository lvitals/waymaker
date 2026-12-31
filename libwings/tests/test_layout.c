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
#define W_ButtonHeightForWidthForTest(b) W_PreferredHeightForWidth((b), (int)WMGetViewSize(WMWidgetView(b)).width)

static WMSize sizeOf(WMWidget *w)
{
	return WMGetViewSize(WMWidgetView(w));
}

/* the system font is handed retained: released after it is read */
static int textWidth(const char *text)
{
	WMFont *font = WMDefaultSystemFont(tScreen);
	int width = WMWidthOfString(font, text, (int)strlen(text));

	WMReleaseFont(font);
	return width;
}

static int systemFontHeight(void)
{
	WMFont *font = WMDefaultSystemFont(tScreen);
	int height = (int)WMFontHeight(font);

	WMReleaseFont(font);
	return height;
}

static void testButtonFitsItsText(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush), *sw = WMCreateButton(win, WBTSwitch);
	WMPixmap *arrow;
	WMSize p, q;

	WMSetButtonText(b, "Take Screenshot");
	p = WMGetWidgetPreferredSize(b);
	CHECK((int)p.width >= textWidth("Take Screenshot") + 11);	/* the inset of the painter: one line */
	CHECK((int)p.height >= systemFontHeight());
	/* an image beside the text: more room */
	arrow = WMGetSystemPixmap(tScreen, WSIReturnArrow);	/* retained: the button keeps its own */
	WMSetButtonImage(b, arrow);
	WMReleasePixmap(arrow);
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
	CHECK((int)p.height >= systemFontHeight());
	WMDestroyWidget(win);
}

/* a widget of a program measures itself through procs of its own: as wide as it is tall, wider
 * than it is tall at a narrow width, and laid out by a box at that size */
static WMSize squarePreferred(WMWidget *w)
{
	(void)w;
	return wmksize(30, 30);
}

static int squareHeightForWidth(WMWidget *w, int width)
{
	(void)w;
	return 900 / (width > 0 ? width : 1);
}

static const WMMeasureProcs squareProcs = { NULL, squarePreferred, squareHeightForWidth };

static void testOwnMeasureProcs(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMWidget *area = WMCreateDrawingArea(content), *plain = WMCreateDrawingArea(content);

	CHECK(!W_WidgetMeasures(area));
	WMSetWidgetMeasureProcs(area, &squareProcs);
	CHECK(W_WidgetMeasures(area));
	CHECK_INT(WMGetWidgetPreferredSize(area).width, 30);
	CHECK_INT(WMGetWidgetHeightForWidth(area, 10), 90);
	WMSetWidgetPreferredSize(area, 15, 0);	/* one side given: the other at that width */
	CHECK_INT(WMGetWidgetPreferredSize(area).height, 60);
	WMSetWidgetPreferredSize(area, 0, 0);
	WMAddBoxWidget(content, area, False, False);
	WMAddBoxWidget(content, plain, False, False);
	WMResizeWidget(win, 300, 200);
	WMRealizeWidget(win);
	WMMapWidget(win);
	CHECK_INT(sizeOf(area).height, 30);
	CHECK(!W_WidgetMeasures(plain));
	WMDestroyWidget(win);
}

/* what a widget takes in a box is the widget's own: set before or after it is added, read along
 * and across the box, kept when the box turns */
static WMPoint posIn(WMWidget *w)
{
	return WMGetViewPosition(WMWidgetView(w));
}

static void testLayoutParams(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *row = WMAddBoxRow(content, False);
	WMButton *a = WMCreateButtonWithText(row, WBTMomentaryPush, "A", NULL, NULL);
	WMButton *b = WMCreateButtonWithText(row, WBTMomentaryPush, "B", NULL, NULL);
	WMButton *c = WMCreateButtonWithText(row, WBTMomentaryPush, "C", NULL, NULL);
	int rowW, rowH;

	WMSetLayoutExpand(b, True, False);
	WMAddBoxChild(row, a);
	WMAddBoxChild(row, b);
	WMAddBoxChildAtEnd(row, c);
	WMResizeWidget(win, 400, 200);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);	/* the window's box shown: what changes in it is laid out at once */
	WMMapWidget(win);
	rowW = (int)sizeOf(row).width;
	/* b takes the room left, c at the far end */
	CHECK_INT(posIn(c).x + (int)sizeOf(c).width, rowW);
	CHECK_INT((int)sizeOf(b).width, rowW - (int)sizeOf(a).width - (int)sizeOf(c).width - 2 * WMDefaultSpacing);
	/* changed once in the box: laid out again at once */
	WMSetLayoutMaxSize(b, 100, 0);
	CHECK_INT(sizeOf(b).width, 100);
	/* c taller: the row with it; across it a in its own height at the bottom, b filling it */
	WMSetLayoutSize(c, WMLayoutNatural, 60);
	rowH = (int)sizeOf(row).height;
	CHECK_INT(rowH, 60);
	CHECK_INT(sizeOf(c).height, 60);
	WMSetLayoutAlign(a, WMLayoutAlignDefault, WMLayoutAlignEnd);
	WMSetLayoutAlign(b, WMLayoutAlignDefault, WMLayoutAlignFill);
	CHECK(sizeOf(a).height < 60);
	CHECK_INT(posIn(a).y + (int)sizeOf(a).height, rowH);
	CHECK_INT(sizeOf(b).height, 60);
	/* turned into a column: what was along it stays along it, what was across stays across */
	WMSetBoxHorizontal(row, False);
	CHECK_INT(sizeOf(c).width, 60);
	CHECK_INT(sizeOf(b).width, sizeOf(row).width);	/* it filled the row across: the column now */
	CHECK_INT(posIn(a).x + (int)sizeOf(a).width, (int)sizeOf(row).width);
	WMDestroyWidget(win);
}

/* a grid: cells in order, a column as wide as its widest, the room left to the column that
 * expands, a widget spanning columns, one in the cell it was given */
/* what a widget at its largest cannot take goes to the others that expand, wherever it is */
static void testMaxGivesBack(void)
{
	int first;

	for (first = 0; first < 2; first++) {
		WMWindow *win = WMCreateWindow(tScreen, "t");
		WMBox *row = WMCreateRowBox(win);
		WMLabel *full = WMCreateLabel(row), *some = WMCreateLabel(row), *open = WMCreateLabel(row);

		WMSetBoxSpacing(row, 0);
		if (first)
			WMAddBoxWidget(row, open, True, True);
		WMAddBoxWidget(row, full, True, True);
		WMAddBoxWidget(row, some, True, True);
		if (!first)
			WMAddBoxWidget(row, open, True, True);
		WMSetLayoutSize(full, 50, WMLayoutNatural);
		WMSetLayoutMaxSize(full, 50, 0);	/* there from the start */
		WMSetLayoutSize(some, 50, WMLayoutNatural);
		WMSetLayoutSize(open, 50, WMLayoutNatural);
		WMResizeWidget(row, 400, 30);
		WMRelayoutBox(row);
		CHECK_INT(sizeOf(full).width, 50);
		CHECK_INT(sizeOf(some).width, 175);
		CHECK_INT(sizeOf(open).width, 175);
		WMSetLayoutMaxSize(some, 70, 0);	/* reached on the way */
		WMRelayoutBox(row);
		CHECK_INT(sizeOf(full).width, 50);
		CHECK_INT(sizeOf(some).width, 70);
		CHECK_INT(sizeOf(open).width, 280);
		/* all at their largest: the room left stays empty */
		WMSetLayoutMaxSize(open, 60, 0);
		WMRelayoutBox(row);
		CHECK_INT(sizeOf(open).width, 60);
		WMDestroyWidget(win);
	}
}

static void testGrid(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *grid = WMCreateGridBox(content, 2);
	WMLabel *k1 = WMCreateLabelWithText(grid, "Name"), *k2 = WMCreateLabelWithText(grid, "A longer key");
	WMTextField *v1 = WMCreateTextField(grid), *v2 = WMCreateTextField(grid);
	WMButton *wide = WMCreateButtonWithText(grid, WBTMomentaryPush, "Across both", NULL, NULL);
	WMButton *corner = WMCreateButtonWithText(grid, WBTMomentaryPush, "X", NULL, NULL);
	int col1;

	WMAddBoxChild(grid, k1);
	WMSetLayoutExpand(v1, True, False);
	WMSetLayoutAlign(v1, WMLayoutAlignFill, WMLayoutAlignDefault);
	WMAddBoxChild(grid, v1);
	WMAddBoxChild(grid, k2);
	WMSetLayoutAlign(v2, WMLayoutAlignFill, WMLayoutAlignDefault);
	WMAddBoxChild(grid, v2);
	WMSetLayoutCell(wide, 0, 2, 2, 1);
	WMSetLayoutAlign(wide, WMLayoutAlignFill, WMLayoutAlignFill);
	WMAddBoxChild(grid, wide);
	WMSetLayoutCell(corner, 1, 4, 1, 1);
	WMAddBoxChild(grid, corner);
	WMAddBoxWidget(content, grid, True, True);
	WMResizeWidget(win, 500, 300);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMRelayoutWindow(win);
	/* the keys in the first column, the fields after the widest key, lined up */
	CHECK_INT(posIn(k1).x, 0);
	CHECK_INT(posIn(k2).x, 0);
	col1 = posIn(v1).x;
	CHECK_INT(posIn(v2).x, col1);
	CHECK(col1 >= textWidth("A longer key"));
	/* the second column takes the room left (v1 expands), both fields fill it */
	CHECK_INT(col1 + (int)sizeOf(v1).width, (int)sizeOf(grid).width);
	CHECK_INT(sizeOf(v2).width, sizeOf(v1).width);
	/* a key at its own size, centered up and down in its row */
	CHECK((int)sizeOf(k1).width < col1);
	CHECK_INT(posIn(k1).y + (int)sizeOf(k1).height / 2, posIn(v1).y + (int)sizeOf(v1).height / 2);
	/* the button across both columns, under the rows */
	CHECK_INT(posIn(wide).x, 0);
	CHECK_INT(sizeOf(wide).width, sizeOf(grid).width);
	CHECK(posIn(wide).y > posIn(v2).y);
	/* the one given row 4: row 3 empty takes no room, it is in the second column */
	CHECK_INT(posIn(corner).x, col1);
	CHECK_INT(posIn(corner).y, posIn(wide).y + (int)sizeOf(wide).height + WMDefaultSpacing);
	/* the grid measures itself: wide enough for its keys and fields */
	CHECK((int)WMGetWidgetPreferredSize(grid).width >= textWidth("A longer key") + (int)WMGetWidgetPreferredSize(v1).width);
	WMDestroyWidget(win);
}

/* a box that wraps in a column, its widgets drawing areas 50 x 20 */
static WMBox *wrapOf(WMWidget **w, int count, WMBox *content, Bool expand)
{
	WMBox *wrap = WMCreateWrapBox(content);
	int i;

	WMSetBoxSpacing(wrap, 10);
	for (i = 0; i < count; i++) {
		w[i] = WMCreateDrawingArea(wrap);
		WMSetWidgetPreferredSize(w[i], 50, 20);
		WMAddBoxWidget(wrap, w[i], expand, False);
	}
	WMAddBoxWidget(content, wrap, False, True);
	return wrap;
}

static void setWidth(WMWindow *win, WMBox *content, unsigned width)
{
	WMResizeWidget(win, 1000, 400);
	WMResizeWidget(content, width, 400);
	WMRelayoutBox(content);
}

static void testWrap(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateColumnBox(win), *wrap;
	WMWidget *w[5], *after = WMCreateDrawingArea(content);

	wrap = wrapOf(w, 5, content, False);
	WMSetWidgetPreferredSize(after, 10, 10);
	WMAddBoxWidget(content, after, False, False);
	WMRealizeWidget(win);
	WMMapWidget(content);
	WMMapWidget(win);
	/* 3 of 50 and their spaces: 170 just fits; one less does not */
	setWidth(win, content, 170);
	CHECK_INT(posIn(w[2]).x, 120);
	CHECK_INT(posIn(w[2]).y, 0);
	CHECK_INT(posIn(w[3]).x, 0);
	CHECK_INT(posIn(w[3]).y, 30);
	CHECK_INT(sizeOf(wrap).height, 50);
	CHECK_INT(posIn(after).y, 50 + WMDefaultSpacing);	/* what follows under all the lines */
	setWidth(win, content, 169);
	CHECK_INT(posIn(w[2]).y, 30);
	CHECK_INT(sizeOf(wrap).height, 80);
	CHECK_INT(WMGetWidgetHeightForWidth(wrap, 1000), 20);
	/* narrower than a widget: one a line, inside the box */
	setWidth(win, content, 40);
	CHECK_INT(sizeOf(w[1]).width, 40);
	CHECK_INT(posIn(w[1]).y, 30);
	/* one hidden: no hole; one taller: its line only */
	setWidth(win, content, 170);
	WMUnmapWidget(w[1]);
	WMSetWidgetPreferredSize(w[0], 50, 40);
	setWidth(win, content, 170);
	CHECK_INT(posIn(w[2]).x, 60);
	CHECK_INT(posIn(w[2]).y, 10);	/* centered in its line */
	CHECK_INT(posIn(w[4]).y, 50);
	/* the last line in the middle */
	WMSetLayoutAlign(w[4], WMLayoutAlignCenter, WMLayoutAlignDefault);
	setWidth(win, content, 170);
	CHECK_INT(posIn(w[4]).x, 60);
	/* one that expands takes what is left of its line */
	WMSetLayoutExpand(w[3], True, False);
	setWidth(win, content, 190);
	CHECK_INT(sizeOf(w[3]).width, 70);
	/* one destroyed: the others close up */
	WMDestroyWidget(w[0]);
	WMRelayoutBox(content);
	CHECK_INT(posIn(w[2]).x, 0);
	WMDestroyWidget(win);
}

/* all alike in columns; expanding, they share the width, still alike */
static void testWrapHomogeneous(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateColumnBox(win), *wrap;
	WMWidget *w[5];
	int i;

	wrap = wrapOf(w, 5, content, False);
	WMSetBoxHomogeneous(wrap, True);
	WMSetWidgetPreferredSize(w[1], 60, 30);
	WMRealizeWidget(win);
	WMMapWidget(content);
	WMMapWidget(win);
	setWidth(win, content, 215);	/* 3 columns of 60 */
	for (i = 0; i < 5; i++) {
		CHECK_INT(sizeOf(w[i]).width, 60);
		CHECK_INT(posIn(w[i]).x, i % 3 * 70);
	}
	CHECK_INT(sizeOf(wrap).height, 70);
	for (i = 0; i < 5; i++)
		WMSetLayoutExpand(w[i], True, False);
	setWidth(win, content, 216);
	for (i = 0; i < 5; i++)
		CHECK_INT(sizeOf(w[i]).width, 65);	/* (216 - 20) / 3, one pixel between the columns */
	CHECK_INT(posIn(w[0]).x, 0);
	CHECK_INT(posIn(w[2]).x + 65, 216);
	WMDestroyWidget(win);
}

/* a widget over the others, in its place as it or its parent gets another size */
static void testAlignsInParent(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMFrame *frame = WMCreateFrame(win);
	WMWidget *mark = WMCreateDrawingArea(frame);

	WMResizeWidget(frame, 200, 100);
	WMResizeWidget(mark, 20, 10);
	WMSetViewAlignsInParent(WMWidgetView(mark), WMLayoutAlignEnd, WMLayoutAlignEnd, 0, 0, 5, 7);
	CHECK_INT(posIn(mark).x, 175);
	CHECK_INT(posIn(mark).y, 83);
	WMResizeWidget(frame, 300, 200);
	CHECK_INT(posIn(mark).x, 275);
	WMResizeWidget(mark, 40, 10);
	CHECK_INT(posIn(mark).x, 255);
	CHECK_INT(posIn(mark).y, 183);
	/* in the middle of what the offsets leave; larger than it: from its start */
	WMSetViewAlignsInParent(WMWidgetView(mark), WMLayoutAlignCenter, WMLayoutAlignCenter, 100, 0, 0, 0);
	CHECK_INT(posIn(mark).x, 130);
	CHECK_INT(posIn(mark).y, 145);
	WMResizeWidget(mark, 40, 150);
	CHECK_INT(posIn(mark).y, 100);
	CHECK_INT(sizeOf(mark).height, 150);
	/* the whole room instead */
	WMSetViewExpandsToParent(WMWidgetView(mark), 1, 1, 1, 1);
	CHECK_INT(sizeOf(mark).width, 298);
	WMDestroyWidget(win);
}

/* a widget moved to another box is no longer laid out by the one it left */
static void testReparentLeavesBox(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *a = WMAddBoxRow(content, False), *b = WMAddBoxRow(content, False);
	WMButton *one = WMCreateButtonWithText(a, WBTMomentaryPush, "One", NULL, NULL);
	WMButton *two = WMCreateButtonWithText(a, WBTMomentaryPush, "Two", NULL, NULL);
	unsigned before;

	WMAddBoxWidget(a, one, False, False);
	WMAddBoxWidget(a, two, False, False);
	WMResizeWidget(win, 400, 200);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	before = WMGetWidgetPreferredSize(a).width;
	WMAddBoxWidget(b, one, False, False);
	CHECK(WMGetWidgetPreferredSize(a).width < before);
	CHECK_INT(posIn(two).x, 0);	/* it closed up */
	CHECK_INT(posIn(one).x, 0);	/* the first of the other row */
	WMDestroyWidget(win);
}

/* layout by invalidation: a setter only queues; the flush lays out where a size changed, once,
 * and what a layout changes asks for no other */
static int probeMeasured;

static WMSize probePreferred(WMWidget *w)
{
	(void)w;
	probeMeasured++;
	return wmksize(20, 20);
}

static const WMMeasureProcs probeProcs = { NULL, probePreferred, NULL };

static void cutToFit(WMWidget *w, void *data)
{
	char text[64];
	int letters = (int)WMGetViewSize(WMWidgetView(w)).width / 8;

	(void)data;
	snprintf(text, sizeof(text), "%.*s", WMIN(letters, 60), "a text cut to the width it gets, again and again");
	WMSetLabelText((WMLabel *)w, text);
}

/* a column of names across two frames, each in a page of its own size: as wide as the widest, followed when one
 * changes, narrower when it is destroyed, one left on its own with NULL */
static void testSameWidth(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *page, *other, *top, *bottom;
	WMWidget *fixed = WMCreateDrawingArea(content), *fixed2 = WMCreateDrawingArea(content);
	WMLabel *a, *b, *c;

	WMSetWidgetPreferredSize(fixed, 420, 120);
	WMSetWidgetPreferredSize(fixed2, 420, 120);
	WMAddBoxWidget(content, fixed, False, False);
	WMAddBoxWidget(content, fixed2, False, False);
	page = WMCreateColumnBox(fixed);
	WMSetViewExpandsToParent(WMWidgetView(page), 0, 0, 0, 0);
	other = WMCreateColumnBox(fixed2);
	WMSetViewExpandsToParent(WMWidgetView(other), 0, 0, 0, 0);
	top = WMAddBoxFrame(page, "One", False);
	bottom = WMAddBoxFrame(other, "Two", False);
	a = WMCreateLabelWithText(top, "A");
	b = WMCreateLabelWithText(bottom, "A longer name");
	c = WMCreateLabelWithText(bottom, "C");
	WMAddBoxWidget(top, a, False, False);
	WMAddBoxWidget(bottom, b, False, False);
	WMAddBoxWidget(bottom, c, False, False);
	WMSetLayoutSameWidth(b, a);
	WMSetLayoutSameWidth(c, a);
	WMMapWidget(page);
	WMMapWidget(other);
	WMResizeWidget(win, 500, 300);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(a).width, WMGetWidgetPreferredSize(b).width);
	CHECK_INT(sizeOf(c).width, sizeOf(b).width);
	/* one longer, in another frame: all of them at the flush */
	WMSetLabelText(c, "The longest name of the three");
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(a).width, WMGetWidgetPreferredSize(c).width);
	CHECK_INT(sizeOf(b).width, sizeOf(a).width);
	/* destroyed: the others as wide as the widest of them */
	WMDestroyWidget(c);
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(a).width, WMGetWidgetPreferredSize(b).width);
	/* on its own again: its own width */
	WMSetLayoutSameWidth(a, NULL);
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(a).width, WMGetWidgetPreferredSize(a).width);
	CHECK_INT(sizeOf(b).width, WMGetWidgetPreferredSize(b).width);
	WMDestroyWidget(win);
}

/* a box in a holder of its own size (a page): a text made longer in it laid out at the flush, no WMRelayoutBox */
static void testBoxInFixedHolder(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *page;
	WMWidget *fixed = WMCreateDrawingArea(content);
	WMLabel *l;
	unsigned before;

	WMSetWidgetPreferredSize(fixed, 300, 100);
	WMAddBoxWidget(content, fixed, False, False);
	page = WMCreateColumnBox(fixed);
	WMSetViewExpandsToParent(WMWidgetView(page), 0, 0, 0, 0);
	l = WMCreateLabelWithText(page, "Short");
	WMAddBoxWidget(page, l, False, False);
	WMMapWidget(l);
	WMMapWidget(page);
	WMResizeWidget(win, 400, 200);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	before = sizeOf(l).width;
	WMSetLabelText(l, "A text much longer than it was");
	WMFlushScreen(tScreen);
	CHECK(sizeOf(l).width > before);
	CHECK_INT(sizeOf(l).width, WMGetWidgetPreferredSize(l).width);
	WMDestroyWidget(win);
}

/* in a parent given its size (or one that places its children itself): a child's change measures nothing */
static void testFixedParentIgnoresChildren(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMWidget *fixed = WMCreateDrawingArea(content);
	WMWidget *probe = WMCreateDrawingArea(fixed);
	int measured;

	WMSetWidgetPreferredSize(fixed, 120, 80);
	WMAddBoxWidget(content, fixed, False, False);
	WMSetWidgetMeasureProcs(probe, &probeProcs);
	WMResizeWidget(win, 200, 150);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	measured = probeMeasured;
	W_InvalidateLayout(WMWidgetView(probe));
	CHECK(!WMWidgetView(probe)->flags.layoutQueued);
	WMFlushScreen(tScreen);
	CHECK_INT(probeMeasured, measured);
	WMDestroyWidget(win);
}

/*
 * A part hidden or shown: its window laid out again at the flush, no
 * WMRelayoutWindow. One of one size follows it both ways; another only grows
 * (larger than it needs, nothing is laid out again).
 */
static void testShownGrowsWindow(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMLabel *top = WMCreateLabelWithText(content, "Always here");
	WMLabel *extra = WMCreateLabelWithText(content, "Shown when asked");
	WMWidget *probe = WMCreateDrawingArea(content);
	unsigned full;
	int measured;

	WMSetWidgetPreferredSize(extra, 80, 300);	/* taller than the window is without it */
	WMSetWidgetMeasureProcs(probe, &probeProcs);
	WMAddBoxWidget(content, top, False, False);
	WMAddBoxWidget(content, extra, False, False);
	WMAddBoxWidget(content, probe, False, False);
	WMSetWindowFixedSize(win, True);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	full = sizeOf(win).height;
	CHECK(full >= 300);
	WMUnmapWidget(extra);
	CHECK_INT(sizeOf(win).height, full);	/* only queued */
	WMFlushScreen(tScreen);
	CHECK(sizeOf(win).height + 300 <= full);
	WMMapWidget(extra);
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(win).height, full);
	/* not of one size: hidden, it keeps its size, laid out once */
	WMSetWindowFixedSize(win, False);
	WMFlushScreen(tScreen);
	WMUnmapWidget(extra);
	WMFlushScreen(tScreen);
	CHECK_INT(sizeOf(win).height, full);
	measured = probeMeasured;
	WMFlushScreen(tScreen);
	CHECK_INT(probeMeasured, measured);
	WMDestroyWidget(win);
}

static void testLayoutByInvalidation(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *row = WMAddBoxRow(content, False);
	WMLabel *l = WMCreateLabelWithText(row, "Short");
	WMLabel *cut = WMCreateLabelWithText(content, "x");
	WMWidget *probe = WMCreateDrawingArea(row);
	unsigned before;
	int measured;

	WMSetWidgetMeasureProcs(probe, &probeProcs);
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(row, probe, False, False);
	WMAddBoxWidget(content, cut, False, True);
	WMResizeWidget(win, 200, 150);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	before = sizeOf(l).width;
	/* a longer text: laid out at the flush, no WMRelayoutWindow; the window grows to hold it */
	WMSetLabelText(l, "A much, much longer text than it had before it");
	CHECK_INT(sizeOf(l).width, before);	/* only queued */
	WMFlushScreen(tScreen);
	CHECK(sizeOf(l).width > before);
	CHECK_INT(sizeOf(l).width, WMGetWidgetPreferredSize(l).width);
	CHECK(sizeOf(win).width >= (unsigned)textWidth("A much, much longer text than it had before it"));
	/* a text of the same size: nothing laid out again */
	measured = probeMeasured;
	WMSetLabelText(l, "A much, much longer text than it had before ti");
	CHECK_INT(WMGetWidgetPreferredSize(l).width, sizeOf(l).width);	/* the same letters */
	probeMeasured = measured;
	WMFlushScreen(tScreen);
	CHECK_INT(probeMeasured, measured);
	/* a label that cuts its text to the width it gets: laid out, then nothing more */
	WMSetWidgetResizeAction(cut, cutToFit, NULL);
	WMResizeWidget(win, 420, 150);
	WMFlushScreen(tScreen);
	measured = probeMeasured;
	WMFlushScreen(tScreen);
	WMFlushScreen(tScreen);
	CHECK_INT(probeMeasured, measured);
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

/* --- the parts most windows are made of ---------------------------------- */

static void testHomogeneousGrid(void)
{
	static const char *texts[] = { "1", "Long label", "3", "4", "5" };
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMWidget *keys[5];
	WMSize a, s;
	WMPoint p0, p4;
	int i;

	for (i = 0; i < 5; i++)
		keys[i] = WMCreateButtonWithText(content, WBTMomentaryPush, texts[i], NULL, NULL);
	WMAddBoxGrid(content, keys, 5, 2, True);
	WMResizeWidget(win, 300, 300);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMRelayoutWindow(win);
	/* every key as large as the others, the long label's included */
	a = sizeOf(keys[0]);
	for (i = 1; i < 5; i++) {
		s = sizeOf(keys[i]);
		CHECK_INT(s.width, a.width);
		CHECK_INT(s.height, a.height);
	}
	CHECK((int)a.width >= textWidth("Long label"));
	/* the last row alone: its key under the first column */
	p0 = tPos(keys[0]);
	p4 = tPos(keys[4]);
	CHECK_INT(p4.x, p0.x);
	CHECK(p4.y > p0.y);
	/* the room shared: larger, they grow alike */
	WMResizeWidget(win, 500, 400);
	CHECK(sizeOf(keys[0]).width > a.width);
	CHECK_INT(sizeOf(keys[1]).width, sizeOf(keys[0]).width);
	WMDestroyWidget(win);
}

static void testFormLabelsLinedUp(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMTextField *a = WMCreateTextField(content), *b = WMCreateTextField(content);
	WMBox *ra, *rb;

	ra = WMAddFormRow(content, "N", (WMWidget *)a, True);
	rb = WMAddFormRow(content, "A longer label", (WMWidget *)b, True);
	(void)ra;
	(void)rb;
	WMResizeWidget(win, 400, 200);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMRelayoutWindow(win);
	/* the fields start at the same place, after the widest label */
	CHECK_INT(tPos(a).x, tPos(b).x);
	CHECK(tPos(a).x >= textWidth("A longer label"));
	/* and they expand to the right */
	CHECK_INT(tPos(a).x + (int)sizeOf(a).width, tPos(b).x + (int)sizeOf(b).width);
	WMDestroyWidget(win);
}

/* the label of a form row: the first thing made in it */
static WMLabel *formLabel(WMBox *row)
{
	return (WMLabel *)((W_View *)WMGetFromArray(W_VIEW(row)->children, 0))->self;
}

/*
 * The form's contract, its criteria: one column for every label (a long
 * one, an empty one), fields of their own widths, a row that takes more
 * after its field, another row between, a resize and a label made longer
 * keep them lined up.
 */
static void testFormContract(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *ra, *rc, *between;
	WMTextField *a = WMCreateTextField(content), *b = WMCreateTextField(content);
	WMPopUpButton *kind = WMCreatePopUpButton(content), *more = WMCreatePopUpButton(content);
	WMButton *sw = WMCreateButtonWithText(content, WBTSwitch, "Remember", NULL, NULL);
	int x, wa, wb;

	WMAddPopUpButtonItem(kind, "One");
	WMAddPopUpButtonItem(more, "Another");
	ra = WMAddFormRow(content, "N", (WMWidget *)a, True);
	WMAddBoxWidget(ra, more, False, False);	/* a second widget in its content column */
	between = WMAddBoxRow(content, False);	/* not a form row: the labels lined up across it */
	WMAddBoxWidget(between, WMCreateLabelWithText(between, "Between"), False, False);
	rc = WMAddFormRow(content, "A much longer label", (WMWidget *)kind, False);
	WMAddFormRow(content, "", (WMWidget *)sw, False);	/* an incomplete row: no label */
	WMAddFormRow(content, "Bee", (WMWidget *)b, True);
	WMResizeWidget(win, 420, 220);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);

	x = tPos(a).x;
	CHECK(x >= textWidth("A much longer label"));
	CHECK_INT(tPos(kind).x, x);
	CHECK_INT(tPos(sw).x, x);
	CHECK_INT(tPos(b).x, x);
	/* their own widths: the ones that do not expand as wide as they need, the second widget after the field */
	CHECK_INT(sizeOf(kind).width, WMGetWidgetPreferredSize(kind).width);
	CHECK(tPos(more).x >= tPos(a).x + (int)sizeOf(a).width);
	CHECK(sizeOf(b).width > sizeOf(a).width);	/* a shares its row with the pop-up */
	/* wider: still lined up, the ones that expand take the room, the others keep their width */
	wa = (int)sizeOf(a).width;
	wb = (int)sizeOf(b).width;
	WMResizeWidget(win, 620, 220);
	WMFlushScreen(tScreen);
	CHECK_INT(tPos(a).x, x);
	CHECK_INT(tPos(b).x, x);
	CHECK_INT((int)sizeOf(a).width, wa + 200);
	CHECK_INT((int)sizeOf(b).width, wb + 200);
	CHECK_INT(sizeOf(kind).width, WMGetWidgetPreferredSize(kind).width);
	/* a label longer (another language): every field moves after it at the flush */
	WMSetLabelText(formLabel(rc), "A label much, much longer than before");
	WMFlushScreen(tScreen);
	CHECK(tPos(a).x >= textWidth("A label much, much longer than before"));
	CHECK_INT(tPos(kind).x, tPos(a).x);
	CHECK_INT(tPos(sw).x, tPos(a).x);
	CHECK_INT(tPos(b).x, tPos(a).x);
	WMDestroyWidget(win);
}

static void testFrameAndDialogButtons(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win), *frame, *row;
	WMButton *sw, *cancel, *ok;
	WMSize need;

	frame = WMAddBoxFrame(content, "Options", False);
	sw = WMCreateButtonWithText(frame, WBTSwitch, "An option", NULL, NULL);
	WMAddBoxWidget(frame, sw, False, True);
	row = WMAddDialogButtons(content, "Cancel", NULL, "OK", NULL, NULL);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMRelayoutWindow(win);
	/* the switch inside the frame, under its title */
	CHECK(tPos(sw).y > systemFontHeight());
	need = WMGetWidgetPreferredSize(WMWidgetView(frame)->parent->self);
	CHECK((int)need.width > (int)WMGetWidgetPreferredSize(sw).width);
	/* the two buttons, as wide as each other, OK last at the right */
	CHECK_INT(WMGetArrayItemCount(WMWidgetView(row)->children), 3);	/* the spring and two */
	cancel = ((W_View *)WMGetFromArray(WMWidgetView(row)->children, 1))->self;
	ok = ((W_View *)WMGetFromArray(WMWidgetView(row)->children, 2))->self;
	CHECK_INT(sizeOf(cancel).width, sizeOf(ok).width);
	CHECK((int)sizeOf(ok).width >= WMMinButtonWidth);
	CHECK(tPos(ok).x > tPos(cancel).x);
	WMDestroyWidget(win);
}

static int resizes;

static void countResize(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	resizes++;
}

static void testResizeAction(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");

	WMResizeWidget(win, 200, 100);
	WMRealizeWidget(win);
	WMMapWidget(win);
	resizes = 0;
	WMSetWidgetResizeAction(win, countResize, NULL);
	WMResizeWidget(win, 300, 150);
	CHECK_INT(resizes, 1);
	WMResizeWidget(win, 300, 150);	/* the same size: nothing */
	CHECK_INT(resizes, 1);
	WMSetWindowZoom(win, 2.0);	/* another zoom: told too */
	CHECK(resizes >= 2);
	WMDestroyWidget(win);
}

static int changes;

static void countChange(WMWidget *self, void *data)
{
	(void)data;
	CHECK(self != NULL);
	changes++;
}

static void testTextFieldAction(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMTextField *t = WMCreateTextField(win);

	WMResizeWidget(t, 200, 22);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(t);
	changes = 0;
	WMSetTextFieldAction(t, countChange, NULL);
	tType(win, "ab");
	CHECK_INT(changes, 2);
	WMDestroyWidget(win);
}

/* -snapshot FILE WxH taken out of the arguments; the window drawn to FILE at that size */
static void testApplicationSnapshot(void)
{
	char file[] = "tests/snapshot.png";
	char *argv[] = { "prog", "first", "-snapshot", file, "300x200", "last", NULL };
	int argc = 6;
	WMScreen *scr = WMOpenApplicationScreen(&argc, argv);
	WMWindow *win;
	RImage *img;

	CHECK(scr != NULL);
	CHECK_INT(argc, 3);
	CHECK_STR(argv[1], "first");
	CHECK_STR(argv[2], "last");
	CHECK(argv[3] == NULL);
	CHECK_STR(WMGetScreenSnapshotFile(scr), file);
	win = WMCreateWindow(scr, "t");
	WMAddBoxWidget(WMCreateWindowBox(win), WMCreateLabelWithText(win, "Hello"), False, False);
	CHECK_INT(WMRunWindow(win), 0);
	img = RLoadImage(file, 0);
	CHECK(img != NULL);
	if (img) {
		CHECK_INT(img->width, 300);
		CHECK_INT(img->height, 200);
		RReleaseImage(img);
	}
	unlink(file);
	WMDestroyScreen(scr);
}

static void testIndicatorsMeasure(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMProgressIndicator *pi = WMCreateProgressIndicator(win);
	WMColorWell *cw = WMCreateColorWell(win);
	WMScrollView *sv = WMCreateScrollView(win);
	WMText *text = WMCreateText(win);
	WMFont *font = WMDefaultSystemFont(tScreen);	/* retained */
	WMSize p, q;

	/* the named metrics, whatever size they were given to be placed by hand */
	WMResizeWidget(pi, 300, 40);
	p = WMGetWidgetPreferredSize(pi);
	CHECK_INT(p.width, WMProgressLength);
	CHECK_INT(p.height, WMProgressThickness);
	p = WMGetWidgetPreferredSize(cw);
	CHECK_INT(p.width, WMColorWellWidth);
	CHECK_INT(p.height, WMColorWellHeight);
	/* rows and lines of the font; a scroller beside the content (not over it) adds its width */
	p = WMGetWidgetPreferredSize(sv);
	CHECK((int)p.width >= WMLettersWidth(font, WMListLetters));
	CHECK((int)p.height >= WMListVisibleRows * (int)WMFontHeight(font));
	WMSetScrollViewHasVerticalScroller(sv, True);
	q = WMGetWidgetPreferredSize(sv);
	CHECK(q.width >= p.width);
	p = WMGetWidgetPreferredSize(text);
	CHECK((int)p.width >= WMLettersWidth(font, WMWrapMeasureLetters));
	CHECK((int)p.height >= WMTextVisibleLines * (int)WMFontHeight(font));
	WMShowTextRuler(text, True);
	CHECK(WMGetWidgetPreferredSize(text).height > p.height);
	/* a size of one's own still wins */
	WMSetWidgetPreferredSize(pi, 80, 10);
	CHECK_INT(WMGetWidgetPreferredSize(pi).width, 80);
	WMReleaseFont(font);
	WMDestroyWidget(win);
}

/*
 * The cost of a layout: each widget measured a fixed number of times per
 * pass, however deep its boxes, however many widgets were added or joined
 * one width group (leaves that count what they are asked).
 */
static long countedPreferred, countedHeights;

static WMSize countingPreferred(WMWidget *w)
{
	(void)w;
	countedPreferred++;
	return wmksize(30, 20);
}

static int countingHeightForWidth(WMWidget *w, int width)
{
	(void)w;
	(void)width;
	countedHeights++;
	return 20;
}

static const WMMeasureProcs countingProcs = { NULL, countingPreferred, countingHeightForWidth };

#define COUNTED_LEAVES 10
#define MEASURES_PER_LEAF 3	/* per pass: what it is (the natural size) and its height at its width, with room */

static WMWidget *countingLeaf(WMBox *box)
{
	WMWidget *a = WMCreateDrawingArea(box);

	WMSetWidgetMeasureProcs(a, &countingProcs);
	WMAddBoxWidget(box, a, False, True);
	return a;
}

/* a tab view in the box, one page of a column box: the column */
static WMBox *addTabPage(WMBox *box)
{
	WMTabView *tabs = WMCreateTabView(box);
	WMTabViewItem *item = WMCreateTabViewItemWithIdentifier(1);
	WMBox *page = WMCreateColumnBox(tabs);

	WMSetTabViewItemView(item, WMWidgetView(page));
	WMSetTabViewItemLabel(item, "page");
	WMAddItemInTabView(tabs, item);
	WMAddBoxWidget(box, tabs, True, True);
	return page;
}

/*
 * Containers `depth` deep, the leaves in the innermost: rows, columns,
 * frames, tab pages and a grid in turn; the window shown
 */
static WMWindow *nestedWindow(int depth, WMWidget **leaves, int count)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *box = WMCreateWindowBox(win);
	int i;

	for (i = 0; i < depth; i++) {
		switch (i % 4) {
		case 0:
			box = WMAddBoxRow(box, True);
			break;
		case 1:
			box = WMAddBoxColumn(box, True);
			break;
		case 2:
			box = WMAddBoxFrame(box, "frame", True);
			break;
		default:
			box = addTabPage(box);
			break;
		}
	}
	if (depth > 1) {
		WMBox *grid = WMCreateGridBox(box, 2);

		WMAddBoxWidget(box, grid, True, True);
		box = grid;
	}
	for (i = 0; i < count; i++)
		leaves[i] = countingLeaf(box);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	return win;
}

static void testMeasuredOncePerPass(void)
{
	static const int depths[] = { 1, 8 };
	WMWidget *leaves[COUNTED_LEAVES];
	size_t d;

	for (d = 0; d < sizeof(depths) / sizeof(depths[0]); d++) {
		WMWindow *win = nestedWindow(depths[d], leaves, COUNTED_LEAVES);

		/* the window made larger */
		countedPreferred = countedHeights = 0;
		WMResizeWidget(win, 700, 500);
		WMRelayoutWindow(win);
		CHECK(countedPreferred <= MEASURES_PER_LEAF * COUNTED_LEAVES);
		CHECK(countedHeights <= MEASURES_PER_LEAF * COUNTED_LEAVES);
		/* one leaf needs another size: laid out at the flush */
		countedPreferred = countedHeights = 0;
		WMSetWidgetPreferredSize(leaves[0], 0, 0);
		WMFlushScreen(tScreen);
		CHECK(countedPreferred <= MEASURES_PER_LEAF * COUNTED_LEAVES);
		CHECK(countedHeights <= MEASURES_PER_LEAF * COUNTED_LEAVES);
		WMDestroyWidget(win);
	}
}

#define BUILT_LEAVES 200

static void testBuiltInOnePass(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *box = WMCreateWindowBox(win);
	int i;

	/* made while hidden: laid out when it shows, not at each widget added */
	countedPreferred = countedHeights = 0;
	for (i = 0; i < BUILT_LEAVES; i++)
		countingLeaf(box);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	CHECK(countedPreferred <= MEASURES_PER_LEAF * BUILT_LEAVES);
	CHECK(countedHeights <= MEASURES_PER_LEAF * BUILT_LEAVES);
	WMDestroyWidget(win);
}

#define GROUP_LEAVES 100

static void testSameWidthGroupLinear(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *box = WMCreateWindowBox(win);
	WMWidget *first = NULL;
	int i;

	for (i = 0; i < GROUP_LEAVES; i++) {
		WMBox *row = WMAddBoxRow(box, False);
		WMWidget *a = countingLeaf(row);

		if (first)
			WMSetLayoutSameWidth(a, first);
		else
			first = a;
	}
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	countedPreferred = countedHeights = 0;
	WMResizeWidget(win, 700, 4000);
	WMRelayoutWindow(win);
	CHECK(countedPreferred <= MEASURES_PER_LEAF * GROUP_LEAVES);
	CHECK(countedHeights <= MEASURES_PER_LEAF * GROUP_LEAVES);
	WMDestroyWidget(win);
}

/*
 * What a widget shows follows from the size it has, not from the sizes it
 * went through: a split view made narrow and then wide again shares its
 * length as it did (each pane its part, not what its least left it)
 */
static void testSplitKeepsItsShares(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMSplitView *split = WMCreateSplitView(content);
	WMWidget *a = WMCreateDrawingArea(split), *b = WMCreateDrawingArea(split);
	int wa, wb;

	WMSetSplitViewVertical(split, True);
	WMAddSplitViewSubview(split, WMWidgetView(a));
	WMAddSplitViewSubview(split, WMWidgetView(b));
	WMSetWidgetPreferredSize(split, 200, 100);
	WMAddBoxWidget(content, split, True, True);
	WMRealizeWidget(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	WMResizeWidget(win, 30, 30);	/* narrower than the panes' least */
	WMFlushScreen(tScreen);
	WMResizeWidget(win, 600, 300);
	WMFlushScreen(tScreen);
	wa = (int)sizeOf(a).width;
	wb = (int)sizeOf(b).width;
	CHECK(wa > 100 && wb > 100);
	CHECK(wa - wb <= 1 && wb - wa <= 1);	/* an equal share each, as when they were added */
	WMDestroyWidget(win);
}

/* a widget of a box destroyed, not hidden first (its view destroyed): the box closes up at the flush */
static void testDestroyedClosesUp(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMBox *content = WMCreateWindowBox(win);
	WMLabel *a = WMCreateLabelWithText(content, "first");
	WMLabel *b = WMCreateLabelWithText(content, "second");
	WMLabel *c = WMCreateLabelWithText(content, "third");
	int before;

	WMAddBoxWidget(content, a, False, False);
	WMAddBoxWidget(content, b, False, False);
	WMAddBoxWidget(content, c, False, False);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
	before = WMGetViewPosition(WMWidgetView(c)).y;
	WMDestroyView(WMWidgetView(b));
	WMFlushScreen(tScreen);
	CHECK(WMGetViewPosition(WMWidgetView(c)).y < before);
	CHECK_INT(WMGetViewPosition(WMWidgetView(c)).y,
		  WMGetViewPosition(WMWidgetView(a)).y + (int)sizeOf(a).height + WMDefaultSpacing);
	WMDestroyWidget(win);
}

#define FADE_W 120
#define FADE_H 60

static void paintFaded(WMView *top, WMView *fading, float opacity, double scale, uint32_t *px)
{
	WMPainter p;
	unsigned w = W_ScaledLength(FADE_W, scale), h = W_ScaledLength(FADE_H, scale), i;

	for (i = 0; i < w * h; i++)
		px[i] = 0xff405060u;
	WMSetViewOpacity(fading, opacity);
	W_InitPainterForScaledImage(&p, tScreen, px, FADE_W, FADE_H, w, scale);
	W_PaintViewTree(top, &p);
}

/*
 * A panel fading is one picture: halfway, each pixel is halfway between
 * the panel not there and there, also where its widgets lie over one
 * another (not each of them half transparent, those under it showing).
 */
static void testViewOpacity(void)
{
	static const double scales[] = { 1.0, 1.5, 2.0 };
	WMWindow *win = WMCreateWindow(tScreen, "fade");
	WMColor *back = WMCreateRGBColor(tScreen, 0x4000, 0x5000, 0x9000, True);
	WMFrame *panel, *inner;
	WMButton *button;
	size_t size = 4 * FADE_W * FADE_H, i;
	uint32_t *gone = wmalloc(size * 4), *half = wmalloc(size * 4), *whole = wmalloc(size * 4);
	unsigned k, c;

	WMResizeWidget(win, FADE_W, FADE_H);
	WMSetWidgetBackgroundColor(win, back);
	panel = WMCreateFrame(win);
	WMResizeWidget(panel, 100, 50);
	WMMoveWidget(panel, 10, 5);
	WMSetFrameRelief(panel, WRRaised);
	inner = WMCreateFrame(panel);
	WMResizeWidget(inner, 80, 36);
	WMMoveWidget(inner, 10, 7);
	button = WMCreateButton(inner, WBTMomentaryPush);
	WMResizeWidget(button, 60, 24);
	WMMoveWidget(button, 10, 6);
	WMSetButtonText(button, "OK");
	WMRealizeWidget(win);
	WMMapSubwidgets(inner);
	WMMapSubwidgets(panel);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	for (k = 0; k < sizeof(scales) / sizeof(scales[0]); k++) {
		int wrong = 0, changed = 0;

		memset(gone, 0, size * 4);
		memset(half, 0, size * 4);
		memset(whole, 0, size * 4);
		paintFaded(WMWidgetView(win), WMWidgetView(panel), 0, scales[k], gone);
		paintFaded(WMWidgetView(win), WMWidgetView(panel), 0.5f, scales[k], half);
		paintFaded(WMWidgetView(win), WMWidgetView(panel), 1, scales[k], whole);
		for (i = 0; i < size; i++) {
			changed += gone[i] != whole[i];
			for (c = 0; c < 32; c += 8) {
				int a = (int)(gone[i] >> c & 0xff), b = (int)(whole[i] >> c & 0xff), h = (int)(half[i] >> c & 0xff);

				if (abs(2 * h - a - b) > 3) {
					wrong++;
					break;
				}
			}
		}
		CHECK(changed > 1000);
		CHECK_INT(wrong, 0);
	}
	wfree(gone);
	wfree(half);
	wfree(whole);
	WMReleaseColor(back);
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();
	RUN(testViewOpacity);
	RUN(testButtonFitsItsText);
	RUN(testOwnSize);
	RUN(testOwnMeasureProcs);
	RUN(testLayoutParams);
	RUN(testMaxGivesBack);
	RUN(testGrid);
	RUN(testWrap);
	RUN(testWrapHomogeneous);
	RUN(testAlignsInParent);
	RUN(testReparentLeavesBox);
	RUN(testLayoutByInvalidation);
	RUN(testShownGrowsWindow);
	RUN(testFixedParentIgnoresChildren);
	RUN(testBoxInFixedHolder);
	RUN(testSameWidth);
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
	RUN(testHomogeneousGrid);
	RUN(testFormLabelsLinedUp);
	RUN(testFormContract);
	RUN(testFrameAndDialogButtons);
	RUN(testResizeAction);
	RUN(testTextFieldAction);
	RUN(testApplicationSnapshot);
	RUN(testIndicatorsMeasure);
	RUN(testMeasuredOncePerPass);
	RUN(testBuiltInOnePass);
	RUN(testSameWidthGroupLinear);
	RUN(testSplitKeepsItsShares);
	RUN(testDestroyedClosesUp);
	tCloseScreen();
	return testsDone();
}
