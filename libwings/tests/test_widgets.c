/*
 * test_widgets.c -- scroller, list, text field, pop up button, box,
 * slider, progress indicator, scroll view, split view, tab view, browser,
 * the on-screen display of a level
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"

#include <stdint.h>
#include <stdlib.h>
#include <time.h>

static WMWindow *win;

static void newWindow(unsigned w, unsigned h)
{
	win = WMCreateWindow(tScreen, "test");
	WMResizeWidget(win, w, h);
}

static void showWindow(void)
{
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
}

static void closeWindow(void)
{
	WMDestroyWidget(win);
	win = NULL;
}

/* --- scroller ------------------------------------------------------------- */

static int scrollerHits;
static WMScrollerPart lastPart;

static void scrollerAction(WMWidget *w, void *data)
{
	(void)data;
	scrollerHits++;
	lastPart = WMGetScrollerHitPart(w);
}

static void testScroller(void)
{
	WMScroller *s;

	newWindow(200, 200);
	s = WMCreateScroller(win);
	WMMoveWidget(s, 10, 10);
	WMResizeWidget(s, 30, 150);	/* the width is forced to 20 */
	CHECK_INT(WMWidgetWidth(s), 20);
	WMSetScrollerArrowsPosition(s, WSAMaxEnd);
	WMSetScrollerAction(s, scrollerAction, NULL);
	showWindow();

	/* fully visible: nothing reacts */
	scrollerHits = 0;
	tClick(s, 10, 30);
	CHECK_INT(scrollerHits, 0);

	WMSetScrollerParameters(s, 0.0f, 0.25f);
	/* decrement and increment arrows at the bottom */
	tClick(s, 10, 150 - 18 - 9);
	CHECK_INT(lastPart, WSDecrementLine);
	tClick(s, 10, 150 - 9);
	CHECK_INT(lastPart, WSIncrementLine);
	/* the slot below the knob pages */
	tClick(s, 10, 100);
	CHECK_INT(lastPart, WSIncrementPage);

	/* drag the knob to the bottom */
	tDrag(s, 10, 10, 10, 140);
	CHECK(WMGetScrollerValue(s) > 0.99f);
	tDrag(s, 10, 100, 10, 0);
	CHECK(WMGetScrollerValue(s) < 0.01f);

	/* wheel */
	tPress(s, 10, 50, Button5);
	CHECK_INT(lastPart, WSIncrementWheel);
	WMSetScrollerParameters(s, 2.0f, 0.5f);
	CHECK(WMGetScrollerValue(s) == 1.0f);
	closeWindow();
}

/* modern: the knob held with the pointer in the selection's color, its own again once let go */
static void testModernScrollerHeld(void)
{
	WMScroller *s;
	WMColor *sel;
	unsigned long selected, idle;

	newWindow(300, 100);
	s = WMCreateScroller(win);
	WMSetScrollerStyle(s, WSModernStyle);
	WMResizeWidget(s, 200, 14);	/* horizontal: wider than tall */
	WMMoveWidget(s, 10, 40);
	WMSetScrollerParameters(s, 0.0f, 0.5f);
	showWindow();
	sel = WMSelectedColor(WMWidgetScreen(s));
	selected = WMColorPixel(sel) & 0xffffff;
	WMReleaseColor(sel);
	idle = tPixel(s, 40, 7);	/* in the knob, the first half */
	CHECK(idle != selected);
	tPress(s, 40, 7, Button1);
	CHECK_INT(tPixel(s, 40, 7), selected);
	tMotion(s, 60, 7, Button1Mask);
	CHECK_INT(tPixel(s, 60, 7), selected);	/* dragged: still */
	tRelease(s, 60, 7, Button1);
	CHECK(tPixel(s, 60, 7) != selected);
	closeWindow();
}

/* --- list ----------------------------------------------------------------- */

static int listActions, listDoubles;

static void listAction(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	listActions++;
}

static void listDouble(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	listDoubles++;
}

static int reFrom = -1, reTo = -1, reCalls;
static Bool reInto;

static void listReordered(WMList *l, int from, int to, Bool into, void *data)
{
	(void)l;
	(void)data;
	reFrom = from;
	reTo = to;
	reInto = into;
	reCalls++;
}

/* rows dragged to a gap or into a row (WMSetListReorderable) */
static void testListReorder(void)
{
	WMList *l;
	char buf[32];
	int i, rowH, actions;

	newWindow(300, 300);
	l = WMCreateList(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 150, 200);
	for (i = 0; i < 6; i++) {
		snprintf(buf, sizeof(buf), "row %d", i);
		WMAddListItem(l, buf);
	}
	WMSetListAction(l, listAction, NULL);
	WMSetListReorderable(l, listReordered, NULL, True);
	showWindow();
	rowH = WMGetListItemHeight(l);
	/* row 1 dragged to the top edge of row 4: the gap before it */
	reCalls = 0;
	actions = listActions;
	tDrag(l, 60, 3 + rowH * 1 + rowH / 2, 60, 3 + rowH * 4 + 1);
	CHECK_INT(reCalls, 1);
	CHECK_INT(reFrom, 1);
	CHECK_INT(reTo, 4);
	CHECK(!reInto);
	CHECK_INT(listActions, actions);	/* a drag is not a click */
	/* into the middle of row 3 */
	tDrag(l, 60, 3 + rowH * 5 + rowH / 2, 60, 3 + rowH * 3 + rowH / 2);
	CHECK_INT(reCalls, 2);
	CHECK_INT(reFrom, 5);
	CHECK_INT(reTo, 3);
	CHECK(reInto);
	/* where it was: nothing; below the last row: the end */
	tDrag(l, 60, 3 + rowH * 2 + rowH / 2, 60, 3 + rowH * 2 + rowH - 1);
	CHECK_INT(reCalls, 2);
	tDrag(l, 60, 3 + rowH * 0 + rowH / 2, 60, 3 + rowH * 6 + 4);
	CHECK_INT(reCalls, 3);
	CHECK_INT(reTo, 6);
	CHECK(!reInto);
	/* a click still selects */
	tClick(l, 60, 3 + rowH * 2 + 2);
	CHECK_INT(WMGetListSelectedItemRow(l), 2);
	CHECK_INT(reCalls, 3);
	closeWindow();
}

/* a list drawn by its user: the list paints each row's background and selection
 * first (the whole row in a bordered list, a band inset from the edges in a
 * flat one), the proc only what is inside */
static int userDrawCalls;

static void drawNothing(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	(void)l;
	(void)index;
	(void)p;
	(void)text;
	(void)state;
	(void)rect;
	userDrawCalls++;
}

static void testListUserDrawnBackground(void)
{
	WMList *l, *flat;
	int i;

	newWindow(400, 200);
	l = WMCreateList(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 150, 150);
	flat = WMCreateList(win);
	WMMoveWidget(flat, 200, 10);
	WMResizeWidget(flat, 150, 150);
	WMSetListFlat(flat, True);
	for (i = 0; i < 4; i++) {
		WMAddListItem(l, "row");
		WMAddListItem(flat, "row");
	}
	WMSetListUserDrawProc(l, drawNothing);
	WMSetListUserDrawItemHeight(l, 20);
	WMSetListUserDrawProc(flat, drawNothing);
	WMSetListUserDrawItemHeight(flat, 20);
	WMSelectListItem(l, 1);
	WMSelectListItem(flat, 1);
	showWindow();
	CHECK(userDrawCalls > 0);
	/* the classic palette: rows on the face, the selected one white */
	CHECK_INT(tPixel(l, 100, 3 + 20 * 0 + 10), GRAY);
	CHECK_INT(tPixel(l, 100, 3 + 20 * 1 + 10), WHITE);
	CHECK_INT(tPixel(l, 21, 3 + 20 * 1 + 10), WHITE);
	/* flat: the selection inset from the edges */
	CHECK_INT(tPixel(flat, 75, 20 * 1 + 10), WHITE);
	CHECK_INT(tPixel(flat, 1, 20 * 1 + 10), GRAY);
	CHECK_INT(tPixel(flat, 75, 20 * 1), GRAY);
	{
		WMColor *ink = WMListItemTextColor(tScreen, WLDSSelected), *text = WMTextColor(tScreen);

		CHECK(ink != NULL);
		CHECK_INT(WMColorPixel(ink) & 0xffffff, 0);	/* black on white, as NeXT's */
		WMReleaseColor(ink);
		ink = WMListItemTextColor(tScreen, 0);
		CHECK(WMColorPixel(ink) == WMColorPixel(text));
		WMReleaseColor(ink);
		WMReleaseColor(text);
	}
	closeWindow();
}

/* the first row kept at the top while the others scroll under it
 * (WMSetListFirstRowSticky): painted there, clicked there, a row moved to
 * by the keys shown under it */
static int stickyTopY;

static void drawStickyRow(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	(void)l;
	(void)p;
	(void)text;
	(void)state;
	if (index == 0)
		stickyTopY = rect->pos.y;
}

static void testListStickyFirstRow(void)
{
	WMList *l;
	int i, h = 20;

	newWindow(300, 300);
	l = WMCreateList(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 150, 6 * h);
	WMSetListFlat(l, True);
	WMSetListUserDrawProc(l, drawStickyRow);
	WMSetListUserDrawItemHeight(l, (unsigned short)h);
	for (i = 0; i < 30; i++)
		WMAddListItem(l, "row");
	WMSetListFirstRowSticky(l, True);
	showWindow();
	CHECK(!WMIsListFirstRowStuck(l));	/* not scrolled: in its own place */
	WMSetListPosition(l, 5);
	stickyTopY = -1;
	tPixel(l, 1, 1);	/* painted */
	CHECK(WMIsListFirstRowStuck(l));
	CHECK_INT(stickyTopY, 0);
	/* the top: the first row; under it the rows scrolled */
	CHECK_INT(WMGetListRowAtY(l, h / 2), 0);
	CHECK_INT(WMGetListRowAtY(l, h + h / 2), 6);
	tClick(l, 60, h / 2);
	CHECK_INT(WMGetListSelectedItemRow(l), 0);
	CHECK_INT(WMGetListPosition(l), 5);	/* in sight already: not scrolled */
	/* up from the first row seen: shown under the first, not hidden by it */
	WMSetFocusToWidget(l);
	tClick(l, 60, h + h / 2);
	CHECK_INT(WMGetListSelectedItemRow(l), 6);
	tKey(win, WK_Up, NULL, 0);
	CHECK_INT(WMGetListSelectedItemRow(l), 5);
	CHECK_INT(WMGetListPosition(l), 4);
	CHECK_INT(WMGetListRowAtY(l, h + h / 2), 5);
	/* not sticky: the top row the one scrolled to */
	WMSetListFirstRowSticky(l, False);
	CHECK(!WMIsListFirstRowStuck(l));
	CHECK_INT(WMGetListRowAtY(l, h / 2), 4);
	closeWindow();
}

/* the rows made again from the data: what was chosen kept by identity, the scroll kept, told once
 * and only when the selection changed */
static int selectionNotices;

static void countSelection(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	selectionNotices++;
}

static void refill(WMList *l, const char *const *texts, int count, void **data)
{
	int i;

	WMBeginListUpdate(l);
	WMClearList(l);
	for (i = 0; i < count; i++)
		WMAddListItem(l, texts[i])->clientData = data ? data[i] : NULL;
	WMEndListUpdate(l);
}

static void testListUpdate(void)
{
	static const char *const abcd[] = { "a", "b", "c", "d" }, *const dcb[] = { "d", "c", "b" };
	static const char *const ab[] = { "a", "b" }, *const renamed[] = { "x", "y" };
	static int one, two;
	void *keys[] = { &one, &two };
	WMList *l;
	char buf[32];
	int i;

	newWindow(300, 300);
	l = WMCreateList(win);
	WMResizeWidget(l, 150, 100);
	WMAddNotificationObserver(countSelection, &selectionNotices, WMListSelectionDidChangeNotification, l);
	showWindow();

	/* the row chosen found where it is now, no notice: the selection is the same */
	refill(l, abcd, 4, NULL);
	WMSelectListItem(l, 2);
	selectionNotices = 0;
	refill(l, dcb, 3, NULL);
	CHECK_INT(WMGetListSelectedItemRow(l), 1);
	CHECK(strcmp(WMGetListSelectedItem(l)->text, "c") == 0);
	CHECK_INT(selectionNotices, 0);
	/* gone: no longer chosen, told once */
	refill(l, ab, 2, NULL);
	CHECK_INT(WMGetListSelectedItemRow(l), -1);
	CHECK_INT(selectionNotices, 1);
	/* known by its data when it has some: renamed, still the one chosen */
	refill(l, ab, 2, keys);
	WMSelectListItem(l, 1);
	selectionNotices = 0;
	refill(l, renamed, 2, keys);
	CHECK(strcmp(WMGetListSelectedItem(l)->text, "y") == 0);
	CHECK_INT(selectionNotices, 0);
	/* what the program chooses during the update stands */
	WMBeginListUpdate(l);
	WMClearList(l);
	WMAddListItem(l, "x");
	WMAddListItem(l, "y");
	WMSelectListItem(l, 0);
	CHECK_INT(selectionNotices, 0);	/* nothing told during it */
	WMEndListUpdate(l);
	CHECK_INT(WMGetListSelectedItemRow(l), 0);
	CHECK_INT(selectionNotices, 1);
	/* known by its key alone: two of one name told apart; gone, its name does not stand for it */
	WMBeginListUpdate(l);
	WMClearList(l);
	WMSetListItemKey(WMAddListItem(l, "vpn"), "u1");
	WMSetListItemKey(WMAddListItem(l, "vpn"), "u2");
	WMEndListUpdate(l);
	WMSelectListItem(l, 1);
	selectionNotices = 0;
	WMBeginListUpdate(l);
	WMClearList(l);
	WMSetListItemKey(WMAddListItem(l, "vpn"), "u2");
	WMSetListItemKey(WMAddListItem(l, "vpn"), "u1");
	WMEndListUpdate(l);
	CHECK_INT(WMGetListSelectedItemRow(l), 0);
	CHECK_INT(selectionNotices, 0);
	WMBeginListUpdate(l);
	WMClearList(l);
	WMSetListItemKey(WMAddListItem(l, "vpn"), "u3");
	WMEndListUpdate(l);
	CHECK_INT(WMGetListSelectedItemRow(l), -1);
	CHECK_INT(selectionNotices, 1);
	/* several chosen, all kept */
	WMSetListAllowMultipleSelection(l, True);
	refill(l, abcd, 4, NULL);
	WMSelectListItem(l, 0);
	WMSelectListItem(l, 3);
	refill(l, dcb, 3, NULL);
	CHECK_INT(WMGetArrayItemCount(WMGetListSelectedItems(l)), 1);	/* a is gone, d kept */
	CHECK(strcmp(WMGetListSelectedItem(l)->text, "d") == 0);
	WMSetListAllowMultipleSelection(l, False);
	/* scrolled down: kept where it was */
	WMBeginListUpdate(l);
	WMClearList(l);
	for (i = 0; i < 40; i++) {
		snprintf(buf, sizeof(buf), "row %02d", i);
		WMAddListItem(l, buf);
	}
	WMEndListUpdate(l);
	WMSetListPosition(l, 10);
	WMBeginListUpdate(l);
	WMClearList(l);
	for (i = 0; i < 40; i++) {
		snprintf(buf, sizeof(buf), "row %02d", i);
		WMAddListItem(l, buf);
	}
	WMEndListUpdate(l);
	CHECK_INT(WMGetListPosition(l), 10);
	WMRemoveNotificationObserver(&selectionNotices);
	WMDestroyWidget(win);
}

static void testList(void)
{
	WMList *l;
	char buf[32];
	int i, rowH;

	newWindow(300, 300);
	l = WMCreateList(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 150, 150);
	for (i = 0; i < 40; i++) {
		snprintf(buf, sizeof(buf), "item %02d", i);
		WMAddListItem(l, buf);
	}
	WMSetListAction(l, listAction, NULL);
	WMSetListDoubleAction(l, listDouble, NULL);
	showWindow();
	rowH = WMGetListItemHeight(l);

	CHECK_INT(WMGetListNumberOfRows(l), 40);
	CHECK_INT(WMFindRowOfListItemWithTitle(l, "item 07"), 7);

	listActions = 0;
	tClick(l, 60, 2 + rowH * 3 + 2);
	CHECK_INT(WMGetListSelectedItemRow(l), 3);
	CHECK_INT(listActions, 1);
	/* selected rows are painted white */
	CHECK_INT(tPixel(l, 100, 2 + rowH * 3 + 4), WHITE);

	/* double click */
	listDoubles = 0;
	tClick(l, 60, 2 + rowH * 3 + 2);
	CHECK_INT(listDoubles, 1);

	/* keyboard */
	WMSetFocusToWidget(l);
	tKey(win, WK_Down, NULL, 0);
	CHECK_INT(WMGetListSelectedItemRow(l), 4);
	tKey(win, WK_End, NULL, 0);
	CHECK_INT(WMGetListSelectedItemRow(l), 39);
	CHECK(WMGetListPosition(l) > 0);
	tKey(win, WK_Home, NULL, 0);
	CHECK_INT(WMGetListSelectedItemRow(l), 0);
	CHECK_INT(WMGetListPosition(l), 0);
	/* type-ahead: letters and digits jump to the first match */
	WMInsertListItem(l, 10, "banana");
	WMInsertListItem(l, 11, "bandana");
	tType(win, "band");
	CHECK_INT(WMGetListSelectedItemRow(l), 11);
	WMRemoveListItem(l, 11);
	WMRemoveListItem(l, 10);

	/* wheel scrolls */
	tPress(l, 60, 50, Button5);
	CHECK(WMGetListPosition(l) > 0);

	/* multiple selection */
	WMSetListAllowMultipleSelection(l, True);
	WMSetListPosition(l, 0);
	tClick(l, 60, 2 + rowH * 1 + 2);
	{
		WMEvent ev;

		memset(&ev, 0, sizeof(ev));
		tMotion(l, 60, 2 + rowH * 4 + 2, 0);
		tSend(l, ButtonPress, 60, 2 + rowH * 4 + 2, Button1, ShiftMask);
		tSend(l, ButtonRelease, 60, 2 + rowH * 4 + 2, Button1, ShiftMask | Button1Mask);
	}
	CHECK_INT(WMGetArrayItemCount(WMGetListSelectedItems(l)), 4);
	tSend(l, ButtonPress, 60, 2 + rowH * 2 + 2, Button1, ControlMask);
	tSend(l, ButtonRelease, 60, 2 + rowH * 2 + 2, Button1, ControlMask | Button1Mask);
	CHECK_INT(WMGetArrayItemCount(WMGetListSelectedItems(l)), 3);
	WMSelectAllListItems(l);
	CHECK_INT(WMGetArrayItemCount(WMGetListSelectedItems(l)), 40);

	/* drag-selection extends the range */
	tDrag(l, 60, 2 + rowH * 0 + 2, 60, 2 + rowH * 5 + 2);
	CHECK_INT(WMGetArrayItemCount(WMGetListSelectedItems(l)), 6);

	/* removal and sorting */
	WMRemoveListItem(l, 0);
	CHECK_INT(WMGetListNumberOfRows(l), 39);
	WMInsertListItem(l, 0, "zzz");
	WMSortListItems(l);
	CHECK_STR(WMGetListItem(l, 39)->text, "zzz");
	WMClearList(l);
	CHECK_INT(WMGetListNumberOfRows(l), 0);
	CHECK(WMGetListSelectedItem(l) == NULL);
	closeWindow();
}

/* --- text field ---------------------------------------------------------- */

static int changes, ends;
static intptr_t lastMovement;

static void tfChanged(void *self, WMNotification *n)
{
	(void)self;
	(void)n;
	changes++;
}

static void tfEnded(void *self, WMNotification *n)
{
	(void)self;
	ends++;
	lastMovement = (intptr_t)WMGetNotificationClientData(n);
}

static void testTextField(void)
{
	WMTextField *t, *t2;
	char *s;
	int token;

	newWindow(300, 100);
	t = WMCreateTextField(win);
	WMMoveWidget(t, 10, 10);
	WMResizeWidget(t, 200, 22);
	t2 = WMCreateTextField(win);
	WMMoveWidget(t2, 10, 40);
	WMSetTextFieldNextTextField(t, t2);
	WMSetTextFieldNextTextField(t2, t);
	WMAddNotificationObserver(tfChanged, &token, WMTextDidChangeNotification, t);
	WMAddNotificationObserver(tfEnded, &token, WMTextDidEndEditingNotification, t);
	showWindow();

	tClick(t, 5, 5);
	CHECK(WMGetFocusedView(win) == WMWidgetView(t));
	changes = 0;
	tType(win, "Olá, mundo");
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "Olá, mundo");
	wfree(s);
	CHECK_INT(changes, 10);
	CHECK_INT(WMGetTextFieldCursorPosition(t), (int)strlen("Olá, mundo"));

	/* cursor movement is by character, not byte */
	tKey(win, WK_Home, NULL, 0);
	tKey(win, WK_Right, NULL, 0);
	tKey(win, WK_Right, NULL, 0);
	tKey(win, WK_Right, NULL, 0);
	CHECK_INT(WMGetTextFieldCursorPosition(t), 4);	/* "Olá" is 4 bytes */
	tKey(win, WK_BackSpace, NULL, 0);
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "Ol, mundo");
	wfree(s);

	/* and by what a reader takes for a character: an e with a combining accent, a flag */
	WMSetTextFieldText(t, "ae\xcc\x81\xf0\x9f\x87\xa7\xf0\x9f\x87\xb7z");
	tKey(win, WK_Home, NULL, 0);
	tKey(win, WK_Right, NULL, 0);
	tKey(win, WK_Right, NULL, 0);
	CHECK_INT(WMGetTextFieldCursorPosition(t), 4);
	tKey(win, WK_Right, NULL, 0);
	CHECK_INT(WMGetTextFieldCursorPosition(t), 12);
	tKey(win, WK_BackSpace, NULL, 0);	/* the whole flag */
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Delete, NULL, 0);	/* the e and its accent */
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "az");
	wfree(s);
	WMSetTextFieldText(t, "Ol, mundo");

	/* selection with Shift, replace by typing */
	tKey(win, WK_End, NULL, 0);
	tKey(win, WK_Left, NULL, ShiftMask | ControlMask);
	CHECK_INT(WMGetTextFieldSelectedRange(t).count, 5);
	tType(win, "gente");
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "Ol, gente");
	wfree(s);

	/* clipboard */
	tKey(win, 'a', "a", ControlMask);
	tKey(win, 'c', "c", ControlMask);
	tKey(win, WK_End, NULL, 0);
	tKey(win, 'v', "v", ControlMask);
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "Ol, genteOl, gente");
	wfree(s);
	tKey(win, 'u', "u", ControlMask);
	s = WMGetTextFieldText(t);
	CHECK_STR(s, "");
	wfree(s);

	/* an input method: what it composes is not the text yet; what it writes is */
	{
		WMEvent ev;

		memset(&ev, 0, sizeof(ev));
		ev.type = TextInput;
		ev.window = WMWidgetView(win);
		ev.detail = WMTextInputPreedit;
		ev.string = "\xe3\x81\xab";
		WMHandleEvent(&ev);
		s = WMGetTextFieldText(t);
		CHECK_STR(s, "");
		wfree(s);
		ev.detail = WMTextInputCommit;
		ev.string = "\xe6\x97\xa5\xe6\x9c\xac";
		WMHandleEvent(&ev);
		s = WMGetTextFieldText(t);
		CHECK_STR(s, "\xe6\x97\xa5\xe6\x9c\xac");
		wfree(s);
		tKey(win, 'u', "u", ControlMask);
	}

	/* the placeholder: drawn while empty, gone once there is text, never the text itself */
	{
		int bare, hinted;

		bare = tCountNot(t, WHITE);
		WMSetTextFieldPlaceholder(t, "Search");
		CHECK_STR(WMGetTextFieldPlaceholder(t), "Search");
		hinted = tCountNot(t, WHITE);
		CHECK(hinted > bare);
		s = WMGetTextFieldText(t);
		CHECK_STR(s, "");
		wfree(s);
		WMSetTextFieldPlaceholder(t, NULL);
		CHECK(WMGetTextFieldPlaceholder(t) == NULL);
		CHECK_INT(tCountNot(t, WHITE), bare);
	}

	/* long text scrolls; the cursor stays visible */
	WMSetTextFieldText(t, "a very long piece of text that certainly does not fit in two hundred pixels");
	WMSetTextFieldCursorPosition(t, 1000);
	s = WMGetTextFieldText(t);
	CHECK_INT(WMGetTextFieldCursorPosition(t), (int)strlen(s));
	wfree(s);

	/* Tab moves to the next field and reports the movement */
	ends = 0;
	tKey(win, WK_Tab, "\t", 0);
	CHECK(WMGetFocusedView(win) == WMWidgetView(t2));
	CHECK_INT(lastMovement, WMTabTextMovement);
	CHECK_INT(ends, 1);

	/* secure fields hide the text but keep it */
	WMSetTextFieldSecure(t2, True);
	tType(win, "secret");
	s = WMGetTextFieldText(t2);
	CHECK_STR(s, "secret");
	wfree(s);
	{
		/* a disc for each letter, about 2/5 of the font's height across: the dots read */
		int fh = (int)WMFontHeight(WMGetTextFieldFont(t2)), y, x, tallest = 0, columns = 0;
		unsigned h = WMWidgetHeight(t2);

		for (x = 2; x < (int)WMWidgetWidth(t2) - 2; x++) {
			int n = 0;

			for (y = 2; y < (int)h - 2; y++)
				if ((tPixel(t2, x, y) & 0xff) < 0x80)	/* ink (black), its edges smoothed */
					n++;
			if (n >= fh - 2)
				continue;	/* the caret */
			if (n > tallest)
				tallest = n;
			if (n > 0)
				columns++;
		}
		CHECK(tallest * 5 >= fh * 2 - 5);
		CHECK(columns >= 6 * (fh * 2 / 5 - 2));
	}

	/* not editable: typing does nothing */
	WMSetTextFieldEditable(t2, False);
	tType(win, "x");
	s = WMGetTextFieldText(t2);
	CHECK_STR(s, "secret");
	wfree(s);

	/* double click selects a word */
	WMSetTextFieldText(t, "one two three");
	tClick(t, 5, 5);
	tClick(t, 5 + WMWidthOfString(WMGetTextFieldFont(t), "one tw", 6), 5);
	tSend(t, ButtonPress, 5 + WMWidthOfString(WMGetTextFieldFont(t), "one tw", 6), 5, Button1, 0);
	tSend(t, ButtonRelease, 5, 5, Button1, Button1Mask);
	CHECK_INT(WMGetTextFieldSelectedRange(t).position, 4);
	CHECK_INT(WMGetTextFieldSelectedRange(t).count, 3);

	/* the primary selection follows */
	{
		char *p = WMHeadlessFetchSelection(WMScreenBackend(tScreen), WMSelectionPrimary,
						   "text/plain");

		CHECK_STR(p, "two");
		wfree(p);
	}
	WMRemoveNotificationObserver(&token);
	closeWindow();
}

/* --- pop up button ---------------------------------------------------- */

static int popActions;

static void popAction(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	popActions++;
}

static void testPopUpButton(void)
{
	WMPopUpButton *p;
	WMSurface *menu;
	WMBackend *b = WMScreenBackend(tScreen);
	int surfaces;

	newWindow(200, 200);
	WMSetWindowInitialPosition(win, 100, 100);
	p = WMCreatePopUpButton(win);
	WMMoveWidget(p, 20, 80);
	WMResizeWidget(p, 120, 20);
	WMAddPopUpButtonItem(p, "First");
	WMAddPopUpButtonItem(p, "Second");
	WMAddPopUpButtonItem(p, "Third");
	WMSetPopUpButtonItemEnabled(p, 2, False);
	WMSetPopUpButtonSelectedItem(p, 0);
	WMSetPopUpButtonAction(p, popAction, NULL);
	showWindow();
	surfaces = WMHeadlessSurfaceCount(b);

	/* press: the menu opens with the selected item over the button */
	tPress(p, 10, 10, Button1);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	menu = WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10);
	CHECK(menu != NULL && menu->kind == WMSurfacePopup);
	CHECK_INT(WMHeadlessSurfaceCount(b), surfaces + 1);
	/* drag to the second item and release */
	tMotion(p, 10, 10 + 20, Button1Mask);
	tRelease(p, 10, 10 + 20, Button1);
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 1);
	CHECK_INT(popActions, 1);

	/* disabled items cannot be picked */
	tPress(p, 10, 10, Button1);
	tMotion(p, 10, 10 + 20, Button1Mask);
	tRelease(p, 10, 10 + 20, Button1);
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 1);

	/* click to open, click to pick */
	tClick(p, 10, 10);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	{
		WMEvent ev;
		WMSurface *m = WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10);

		memset(&ev, 0, sizeof(ev));
		ev.window = m->view;
		ev.x = 10;
		ev.y = 5;	/* "First" */
		ev.type = MotionNotify;
		WMHandleEvent(&ev);
		ev.type = ButtonPress;
		ev.button = Button1;
		WMHandleEvent(&ev);
		ev.type = ButtonRelease;
		ev.state = Button1Mask;
		WMHandleEvent(&ev);
	}
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 0);

	/* keyboard and wheel */
	WMSetFocusToWidget(p);
	tKey(win, WK_Down, NULL, 0);
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 1);
	tKey(win, WK_Down, NULL, 0);	/* the third is disabled */
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 1);
	tPress(p, 5, 5, Button4);
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 0);

	WMRemovePopUpButtonItem(p, 0);
	CHECK_INT(WMGetPopUpButtonNumberOfItems(p), 2);
	CHECK_STR(WMGetPopUpButtonItem(p, 0), "Second");

	/* pull down menus keep their caption */
	WMSetPopUpButtonPullsDown(p, True);
	WMSetPopUpButtonText(p, "Actions");
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), -1);
	closeWindow();
	CHECK_INT(WMHeadlessSurfaceCount(b), surfaces - 1);
}

/* an event on the open menu of a pop up button, at a point of it */
static void menuEvent(WMSurface *m, int type, int x, int y, unsigned button)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.window = m->view;
	ev.type = type;
	ev.x = x;
	ev.y = y;
	ev.button = button;
	ev.state = type == ButtonRelease && button == Button1 ? Button1Mask : 0;
	WMHandleEvent(&ev);
}

/* a menu taller than its window: as many rows as the window holds, scrolled by the keys, the wheel and its arrows */
static void testPopUpButtonScrolls(void)
{
	WMPopUpButton *p;
	WMSurface *m;
	WMBackend *b = WMScreenBackend(tScreen);
	int i, rows;
	char title[32];

	newWindow(200, 200);
	WMSetWindowInitialPosition(win, 100, 100);
	p = WMCreatePopUpButton(win);
	WMMoveWidget(p, 20, 80);
	WMResizeWidget(p, 120, 20);
	for (i = 0; i < 100; i++) {
		snprintf(title, sizeof(title), "Item %d", i);
		WMAddPopUpButtonItem(p, title);
	}
	WMSetPopUpButtonSelectedItem(p, 50);
	showWindow();

	/* opened: inside its window (200 high at 100), the selected item over the button */
	tClick(p, 10, 10);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	m = WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10);
	CHECK(m != NULL && m->kind == WMSurfacePopup);
	CHECK(WMGetViewSize(m->view).height <= 200);
	CHECK(WMGetViewScreenPosition(m->view).y >= 100);
	CHECK(WMGetViewScreenPosition(m->view).y + (int)WMGetViewSize(m->view).height <= 300);
	rows = (int)WMGetViewSize(m->view).height / 20;
	CHECK(rows >= 3 && rows < 100);
	/* the row over the button is the selected one: clicked, it stays chosen */
	menuEvent(m, ButtonRelease, 10, 100 + 80 + 10 - WMGetViewScreenPosition(m->view).y, Button1);
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 50);

	/* the keys: End goes to the last item, scrolled into sight */
	WMSetFocusToWidget(p);
	tKey(win, WK_Return, NULL, 0);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	tKey(win, WK_End, NULL, 0);
	tKey(win, WK_Return, NULL, 0);
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 99);

	/* opened at the end: its last row is the last item, its first an arrow up */
	tKey(win, WK_Return, NULL, 0);
	m = WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10);
	CHECK(m != NULL);
	/* a click on the arrow keeps it open */
	menuEvent(m, ButtonRelease, 10, 5, Button1);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	/* the wheel up a notch: three rows; the second row then shows item 100 - rows + 1 - 3 */
	menuEvent(m, ButtonPress, 10, 25, Button4);
	menuEvent(m, ButtonRelease, 10, 25, Button1);
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 100 - rows + 1 - 3);

	/* the pointer held on the arrow down scrolls: the last row then shows a later item */
	{
		int before = WMGetPopUpButtonSelectedItem(p), y;

		tKey(win, WK_Return, NULL, 0);
		m = WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10);
		CHECK(m != NULL);
		y = rows * 20 - 5;
		menuEvent(m, MotionNotify, 10, y, 0);
		for (i = 0; i < 10; i++) {
			struct timespec step = { 0, 60 * 1000000L };

			nanosleep(&step, NULL);
			W_CheckTimerHandlers();
		}
		menuEvent(m, MotionNotify, 10, y - 20, 0);
		menuEvent(m, ButtonRelease, 10, y - 20, Button1);
		CHECK(WMGetPopUpButtonSelectedItem(p) > before);
	}
	closeWindow();
}

/* --- box, slider, progress, color well ----------------------------------- */

static void testBox(void)
{
	WMBox *box;
	WMFrame *a, *b, *c;

	newWindow(300, 100);
	box = WMCreateBox(win);
	WMSetBoxHorizontal(box, True);
	WMSetBoxBorderWidth(box, 5);
	WMResizeWidget(box, 300, 100);
	a = WMCreateFrame(box);
	b = WMCreateFrame(box);
	c = WMCreateFrame(box);
	WMAddBoxSubview(box, WMWidgetView(a), False, True, 50, 0, 10);
	WMAddBoxSubview(box, WMWidgetView(b), True, True, 20, 0, 0);
	WMAddBoxSubviewAtEnd(box, WMWidgetView(c), False, True, 40, 0, 0);
	showWindow();
	CHECK_INT(WMGetViewPosition(WMWidgetView(a)).x, 5);
	CHECK_INT(WMWidgetWidth(a), 50);
	CHECK_INT(WMWidgetHeight(a), 90);
	CHECK_INT(WMGetViewPosition(WMWidgetView(b)).x, 65);
	CHECK_INT(WMGetViewPosition(WMWidgetView(c)).x, 300 - 5 - 40);
	/* b takes the rest */
	CHECK_INT(WMWidgetWidth(b), 290 - 50 - 10 - 40);
	WMResizeWidget(box, 400, 100);
	CHECK_INT(WMWidgetWidth(b), 390 - 50 - 10 - 40);
	closeWindow();
}

static int sliderActions;

static void sliderAction(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	sliderActions++;
}

static void testSliderAndProgress(void)
{
	WMSlider *s;
	WMProgressIndicator *p;

	newWindow(300, 100);
	s = WMCreateSlider(win);
	WMMoveWidget(s, 10, 10);
	WMResizeWidget(s, 202, 16);
	WMSetSliderMinValue(s, 0);
	WMSetSliderMaxValue(s, 100);
	WMSetSliderValue(s, 0);
	WMSetSliderAction(s, sliderAction, NULL);
	p = WMCreateProgressIndicator(win);
	WMMoveWidget(p, 10, 50);
	showWindow();

	sliderActions = 0;
	tClick(s, 150, 8);
	CHECK(WMGetSliderValue(s) > 60);
	CHECK(sliderActions >= 1);
	tDrag(s, 150, 8, 0, 8);
	CHECK_INT(WMGetSliderValue(s), 0);
	WMSetFocusToWidget(s);
	tKey(win, WK_Right, NULL, 0);
	CHECK_INT(WMGetSliderValue(s), 5);
	WMSetSliderValue(s, 1000);
	CHECK_INT(WMGetSliderValue(s), 100);

	WMSetProgressIndicatorValue(p, 50);
	CHECK_INT(WMGetProgressIndicatorValue(p), 50);
	WMSetProgressIndicatorValue(p, 500);
	CHECK_INT(WMGetProgressIndicatorValue(p), 100);
	WMSetProgressIndicatorValue(p, 50);
	/* the bar (solid, darker than the track) is drawn up to the value only */
	{
		uint32_t left = tPixel(p, 60, 5), right = tPixel(p, 200, 5), far = tPixel(p, 240, 5);
		unsigned lumL = ((left >> 16) & 0xff) + ((left >> 8) & 0xff) + (left & 0xff);
		unsigned lumR = ((right >> 16) & 0xff) + ((right >> 8) & 0xff) + (right & 0xff);

		CHECK(lumL + 60 < lumR);
		CHECK(tPixel(p, 30, 5) == left);
		CHECK(far == right);
	}
	closeWindow();
}

/*
 * A slider of five values (gamma 0..4), a mark for each: the knob goes to
 * the mark nearest the pointer, so a value comes once the pointer is past
 * half the way to it; the arrow keys go mark to mark; the marks are drawn.
 */
static void testSliderTickMarks(void)
{
	WMSlider *s;
	int x, span = 202 - 2 - 20, step = span / 4;
	uint32_t onMark, offMark;

	newWindow(300, 100);
	s = WMCreateSlider(win);
	WMMoveWidget(s, 10, 10);
	WMResizeWidget(s, 202, 16);
	WMSetSliderMinValue(s, 0);
	WMSetSliderMaxValue(s, 4);
	WMSetSliderNumberOfTickMarks(s, 5);
	WMSetSliderAllowsTickMarkValuesOnly(s, True);
	CHECK_INT(WMGetSliderNumberOfTickMarks(s), 5);
	WMSetSliderValue(s, 0);
	showWindow();

	/* a little more than half way to mark 1: already 1; a little less: still 0 */
	x = 1 + 10 + step / 2;
	tDrag(s, 11, 8, x + 3, 8);
	CHECK_INT(WMGetSliderValue(s), 1);
	tDrag(s, x + 3, 8, x - 3, 8);
	CHECK_INT(WMGetSliderValue(s), 0);
	/* on mark 3 */
	tClick(s, 1 + 10 + 3 * step, 8);
	CHECK_INT(WMGetSliderValue(s), 3);
	WMSetFocusToWidget(s);
	tKey(win, WK_Right, NULL, 0);
	CHECK_INT(WMGetSliderValue(s), 4);
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Left, NULL, 0);
	CHECK_INT(WMGetSliderValue(s), 2);
	/* the value set is that of the nearest mark */
	WMSetSliderMaxValue(s, 100);
	WMSetSliderValue(s, 30);
	CHECK_INT(WMGetSliderValue(s), 25);
	WMSetSliderMaxValue(s, 4);
	WMSetSliderValue(s, 4);
	/* mark 1 is drawn at the edge of the track, where the knob is not; between two marks, nothing */
	/* drawn up from the bottom of the track only, not down from its top */
	onMark = tPixel(s, 1 + 10 + step, 13);
	offMark = tPixel(s, 1 + 10 + step + step / 2, 13);
	CHECK(onMark != offMark);
	CHECK(tPixel(s, 1 + 10 + step, 3) == tPixel(s, 1 + 10 + step + step / 2, 3));
	closeWindow();
}

/*
 * A drag whose release came to none of our windows (let go outside): the
 * next motion, no button held, ends it. The knob stays where it was, and a
 * click elsewhere goes there, not to the slider.
 */
static int otherClicks;

static void otherClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	otherClicks++;
}

/*
 * A detent at 50 (one pixel a value): the knob holds there while the pointer
 * is near, every value around is still reached, and it is marked on the track.
 */
static void testSliderDetent(void)
{
	WMSlider *s;
	int x, mid = 1 + 10 + 50, last, skipped = 0;
	uint32_t onMark, offMark;

	newWindow(300, 100);
	s = WMCreateSlider(win);
	WMMoveWidget(s, 10, 10);
	WMResizeWidget(s, 122, 16);	/* 100 pixels of travel */
	WMSetSliderRange(s, 0, 100);
	WMSetSliderDetent(s, 50);
	WMSetSliderValue(s, 0);
	showWindow();
	onMark = tPixel(win, 10 + mid, 18);
	offMark = tPixel(win, 10 + mid + 20, 18);
	CHECK(onMark != offMark);

	tPress(s, 11, 8, Button1);
	for (x = 11, last = 0; x <= 111; x++) {
		tMotion(s, x, 8, Button1Mask);
		if (WMGetSliderValue(s) > last + 2 || WMGetSliderValue(s) < last)
			skipped++;
		last = WMGetSliderValue(s);
		if (x >= mid - 5 && x <= mid + 5)
			CHECK_INT(last, 50);
		else
			CHECK(last != 50);
	}
	CHECK_INT(skipped, 0);
	CHECK_INT(last, 100);
	tMotion(s, mid + 20, 8, Button1Mask);
	CHECK_INT(WMGetSliderValue(s), 70);	/* away from it, under the pointer */
	WMRemoveSliderDetent(s);
	tMotion(s, mid + 3, 8, Button1Mask);
	CHECK_INT(WMGetSliderValue(s), 53);
	tRelease(s, mid + 3, 8, Button1);
	closeWindow();
}

static void testSliderReleaseLost(void)
{
	WMSlider *s;
	WMButton *other;

	newWindow(300, 100);
	s = WMCreateSlider(win);
	WMMoveWidget(s, 10, 10);
	WMResizeWidget(s, 202, 16);
	WMSetSliderMinValue(s, 0);
	WMSetSliderMaxValue(s, 4);
	WMSetSliderNumberOfTickMarks(s, 5);
	WMSetSliderAllowsTickMarkValuesOnly(s, True);
	WMSetSliderValue(s, 0);
	other = WMCreateButton(win, WBTMomentaryPush);
	WMMoveWidget(other, 10, 50);
	WMResizeWidget(other, 80, 24);
	WMSetButtonAction(other, otherClicked, NULL);
	showWindow();

	tPress(s, 150, 8, Button1);
	tMotion(s, 180, 8, Button1Mask);
	CHECK_INT(WMGetSliderValue(s), 4);
	/* no release: the pointer moves, no button held */
	tMotion(s, 20, 8, 0);
	tMotion(s, 30, 8, 0);
	CHECK_INT(WMGetSliderValue(s), 4);
	otherClicks = 0;
	tClick(other, 20, 10);
	CHECK_INT(otherClicks, 1);
	CHECK_INT(WMGetSliderValue(s), 4);
	closeWindow();
}

static void testColorWell(void)
{
	WMColorWell *a, *b;
	WMColor *red = WMCreateRGBColor(tScreen, 0xffff, 0, 0, True);

	newWindow(300, 100);
	a = WMCreateColorWell(win);
	b = WMCreateColorWell(win);
	WMMoveWidget(a, 10, 10);
	WMMoveWidget(b, 100, 10);
	WMSetColorWellColor(a, red);
	showWindow();
	CHECK_INT(tPixel(a, 30, 15), 0xff0000);
	/* drag the color to the other well */
	tDrag(a, 30, 15, 120, 15);
	CHECK(WMIsColorEqualToColor(WMGetColorWellColor(b), red));
	/* a click presses it in and opens the panel; the panel closed, it pops back up */
	{
		unsigned up = tPixel(b, 4, 4), down;

		tClick(b, 30, 15);
		down = tPixel(b, 4, 4);
		CHECK(down != up);
		WMCloseColorPanel(WMGetColorPanel(tScreen));
		CHECK_INT(tPixel(b, 4, 4), up);
	}
	WMReleaseColor(red);
	closeWindow();
}

/* --- scroll view and split view ------------------------------------------- */

static void testScrollView(void)
{
	WMScrollView *sv;
	WMFrame *content;
	WMRect r;

	newWindow(300, 300);
	sv = WMCreateScrollView(win);
	WMMoveWidget(sv, 10, 10);
	WMResizeWidget(sv, 200, 150);
	WMSetScrollViewHasVerticalScroller(sv, True);
	WMSetScrollViewHasHorizontalScroller(sv, True);
	content = WMCreateFrame(win);
	WMResizeWidget(content, 600, 900);
	WMSetScrollViewContentView(sv, WMWidgetView(content));
	showWindow();

	r = WMGetScrollViewVisibleRect(sv);
	CHECK_INT(r.pos.y, 0);
	CHECK(WMGetScrollerKnobProportion(WMGetScrollViewVerticalScroller(sv)) < 0.5f);
	WMScrollViewScrollPoint(sv, wmkpoint(100, 300));
	r = WMGetScrollViewVisibleRect(sv);
	CHECK_INT(r.pos.x, 100);
	CHECK_INT(r.pos.y, 300);
	/* cannot scroll past the end */
	WMScrollViewScrollPoint(sv, wmkpoint(10000, 10000));
	r = WMGetScrollViewVisibleRect(sv);
	CHECK_INT(r.pos.x, 600 - (int)r.size.width);
	CHECK_INT(r.pos.y, 900 - (int)r.size.height);
	/* the wheel scrolls */
	WMScrollViewScrollPoint(sv, wmkpoint(0, 0));
	tPress(sv, 100, 50, Button5);
	CHECK(WMGetScrollViewVisibleRect(sv).pos.y > 0);
	closeWindow();
}

static void testSplitView(void)
{
	WMSplitView *sp;
	WMFrame *a, *b;
	int before;

	newWindow(300, 200);
	sp = WMCreateSplitView(win);
	WMResizeWidget(sp, 300, 200);
	WMSetSplitViewVertical(sp, True);
	a = WMCreateFrame(win);
	b = WMCreateFrame(win);
	WMAddSplitViewSubview(sp, WMWidgetView(a));
	WMAddSplitViewSubview(sp, WMWidgetView(b));
	showWindow();
	CHECK_INT(WMGetSplitViewSubviewsCount(sp), 2);
	CHECK_INT(WMWidgetWidth(a) + WMWidgetWidth(b) + WMGetSplitViewDividerThickness(sp), 300);
	before = (int)WMWidgetWidth(a);
	tDrag(sp, before + 4, 100, before + 54, 100);
	CHECK_INT((int)WMWidgetWidth(a), before + 50);
	CHECK_INT(WMWidgetWidth(a) + WMWidgetWidth(b) + 8, 300);
	WMResizeWidget(sp, 400, 200);
	CHECK_INT(WMWidgetWidth(a) + WMWidgetWidth(b) + 8, 400);
	/* a side bar's width: set, the other takes the rest */
	WMSetSplitViewSubviewSize(sp, 0, 120);
	CHECK_INT((int)WMWidgetWidth(a), 120);
	CHECK_INT(WMGetSplitViewSubviewSize(sp, 0), 120);
	CHECK_INT((int)WMWidgetWidth(b), 400 - 120 - 8);
	WMSetSplitViewSubviewSize(sp, 1, 100);	/* the second one: at the right */
	CHECK_INT((int)WMWidgetWidth(b), 100);
	CHECK_INT((int)WMWidgetWidth(a), 400 - 100 - 8);
	WMSetSplitViewSubviewSize(sp, 0, 1000);	/* too wide: the other keeps a little */
	CHECK((int)WMWidgetWidth(b) >= 1);
	CHECK_INT(WMWidgetWidth(a) + WMWidgetWidth(b) + 8, 400);
	/* thin dividers: a line in a grip of 5; the pointer over it: the resize cursor */
	WMSetSplitViewThinDividers(sp, True);
	CHECK_INT(WMGetSplitViewDividerThickness(sp), 5);
	WMSetSplitViewSubviewSize(sp, 0, 150);
	CHECK_INT(WMWidgetWidth(a) + WMWidgetWidth(b) + 5, 400);
	tMotion(sp, 152, 100, 0);
	CHECK(WMHeadlessCursor(WMScreenBackend(tScreen)) == WCResizeH);
	tMotion(b, 20, 100, 0);
	CHECK(WMHeadlessCursor(WMScreenBackend(tScreen)) != WCResizeH);
	tDrag(sp, 152, 100, 182, 100);
	CHECK_INT((int)WMWidgetWidth(a), 180);
	closeWindow();
}

/* --- tab view ------------------------------------------------------------- */

static void testTabView(void)
{
	WMTabView *tv;
	WMFrame *f1, *f2;
	WMTabViewItem *i1, *i2;

	newWindow(300, 200);
	tv = WMCreateTabView(win);
	WMMoveWidget(tv, 10, 10);
	WMResizeWidget(tv, 280, 180);
	f1 = WMCreateFrame(win);
	f2 = WMCreateFrame(win);
	i1 = WMAddTabViewItemWithView(tv, WMWidgetView(f1), 1, "One");
	i2 = WMAddTabViewItemWithView(tv, WMWidgetView(f2), 2, "Two");
	showWindow();

	CHECK(WMGetSelectedTabViewItem(tv) == i1);
	CHECK(WMWidgetIsMapped(f1));
	CHECK(!WMWidgetIsMapped(f2));
	CHECK(WMTabViewItemAtPoint(tv, 8 + 52 + 20, 8) == i2);
	tClick(tv, 8 + 52 + 20, 8);
	CHECK(WMGetSelectedTabViewItem(tv) == i2);
	CHECK(!WMWidgetIsMapped(f1));
	CHECK(WMWidgetIsMapped(f2));
	WMSelectPreviousTabViewItem(tv);
	CHECK_INT(WMGetTabViewItemIdentifier(WMGetSelectedTabViewItem(tv)), 1);
	CHECK_INT(WMGetTabViewItemCount(tv), 2);
	WMRemoveTabViewItem(tv, i1);
	WMDestroyTabViewItem(i1);
	CHECK(WMGetSelectedTabViewItem(tv) == i2);
	closeWindow();
}

/* more tabs than fit: they scroll to show the selected one, and the
 * partial tabs at the ends scroll them back */
static void testTabViewOverflow(void)
{
	static const char *labels[] = { "General", "Appearance", "Keyboard", "Mouse",
					"Workspaces", "Advanced", "Sound" };
	WMTabView *tv;
	WMTabViewItem *items[7];
	int i;

	newWindow(300, 200);
	tv = WMCreateTabView(win);
	WMMoveWidget(tv, 10, 10);
	WMResizeWidget(tv, 200, 150);
	for (i = 0; i < 7; i++)
		items[i] = WMAddTabViewItemWithView(tv, WMWidgetView(WMCreateFrame(win)), i, labels[i]);
	showWindow();

	/* the first tab starts after the left partial tab */
	CHECK(WMTabViewItemAtPoint(tv, 5, 10) == NULL);
	CHECK(WMTabViewItemAtPoint(tv, 40, 10) == items[0]);
	WMSelectLastTabViewItem(tv);
	CHECK(WMTabViewItemAtPoint(tv, 40, 10) != items[0]);
	/* scrolled to the end: the left partial tab brings the first one back */
	for (i = 0; i < 7; i++)
		tClick(tv, 5, 10);
	CHECK(WMTabViewItemAtPoint(tv, 40, 10) == items[0]);
	CHECK(WMGetSelectedTabViewItem(tv) == items[6]);
	/* wide enough again: no partial tabs */
	WMResizeWidget(tv, 900, 150);
	CHECK(WMTabViewItemAtPoint(tv, 20, 10) == items[0]);
	closeWindow();
}

/* --- browser -------------------------------------------------------------- */

static void fillColumn(WMBrowserDelegate *self, WMBrowser *b, int column, WMList *list)
{
	char *path = WMGetBrowserPathToColumn(b, column - 1);

	(void)self;
	(void)list;
	if (column == 0) {
		WMInsertBrowserItem(b, 0, -1, "etc", True);
		WMInsertBrowserItem(b, 0, -1, "usr", True);
		WMInsertBrowserItem(b, 0, -1, "README", False);
	} else if (strcmp(path, "/usr") == 0) {
		WMInsertBrowserItem(b, column, -1, "bin", True);
		WMInsertBrowserItem(b, column, -1, "lib", True);
	} else if (strcmp(path, "/usr/lib") == 0) {
		WMInsertBrowserItem(b, column, -1, "libc.so", False);
	} else if (strcmp(path, "/etc") == 0) {
		WMInsertBrowserItem(b, column, -1, "hosts", False);
	}
	wfree(path);
}

static int zoomClicks;

static void zoomClick(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	zoomClicks++;
}

static void zoomKey(WMWindow *win, unsigned keysym)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.window = WMWidgetView(win);
	ev.keysym = keysym;
	ev.state = ControlMask;
	WMHandleEvent(&ev);
}

/* a pointer event at surface coordinates (what the backend sends) */
static void zoomPointer(WMWindow *win, int type, int x, int y, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMWidgetView(win);
	ev.x = x;
	ev.y = y;
	ev.button = type == MotionNotify ? 0 : Button1;
	ev.state = state;
	WMHandleEvent(&ev);
}

/*
 * A window zoomed (large text): the list of a pop-up button is as large
 * as the window, under its button, and the entry clicked is the one seen
 * there, also when the list was first shown at another zoom.
 */
static void menuClick(WMSurface *m, int x, int y)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.window = m->view;
	ev.x = x;
	ev.y = y;
	ev.type = MotionNotify;
	WMHandleEvent(&ev);
	ev.type = ButtonPress;
	ev.button = Button1;
	WMHandleEvent(&ev);
	ev.type = ButtonRelease;
	ev.state = Button1Mask;
	WMHandleEvent(&ev);
}

static void testPopUpButtonZoomed(void)
{
	WMPopUpButton *p;
	WMSurface *menu;
	WMBackend *b = WMScreenBackend(tScreen);

	newWindow(300, 300);
	WMSetWindowInitialPosition(win, 100, 100);
	p = WMCreatePopUpButton(win);
	WMMoveWidget(p, 20, 80);
	WMResizeWidget(p, 120, 20);
	WMAddPopUpButtonItem(p, "First");
	WMAddPopUpButtonItem(p, "Second");
	WMAddPopUpButtonItem(p, "Third");
	WMSetPopUpButtonSelectedItem(p, 0);
	showWindow();
	/* shown once at 1, then the window at 2 */
	tClick(p, 10, 10);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	menuClick(WMHeadlessSurfaceAt(b, 100 + 20 + 10, 100 + 80 + 10), 10, 5);
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	WMSetWindowZoomResizesWindow(win, True);
	WMSetWindowZoom(win, 2.0);
	WMFlushScreen(tScreen);
	tClick(p, 10, 10);
	CHECK(WMIsPopUpButtonMenuVisible(p));
	/* the list at the button's place on the screen, of its size there: 3 entries of 40 pixels */
	menu = WMHeadlessSurfaceAt(b, 100 + 40 + 10, 100 + 160 + 10);
	CHECK(menu != NULL && menu->kind == WMSurfacePopup);
	if (menu) {
		CHECK_INT(menu->width, 240);
		CHECK_INT(menu->height, 120);
		/* the middle of the second entry, in the pixels of the surface */
		menuClick(menu, 20, 60);
	}
	CHECK(!WMIsPopUpButtonMenuVisible(p));
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 1);
	/* the third, opened over the second now selected */
	tClick(p, 10, 10);
	menu = WMHeadlessSurfaceAt(b, 100 + 40 + 10, 100 + 160 + 10);
	if (menu)
		menuClick(menu, 20, 100);
	CHECK_INT(WMGetPopUpButtonSelectedItem(p), 2);
	closeWindow();
}

/*
 * A symbolic icon: its shape in the ink of the text of the theme at the
 * moment it is painted (dark on a light face, light on a dark one, at once
 * when the theme changes), drawn again at the zoom of the window: twice as
 * many pixels of ink across at 2, not the same ones stretched.
 */
static int inkPixels(WMWidget *w, double zoom, unsigned long *extreme, Bool light)
{
	WMSurface *s = W_ViewSurface(WMWidgetView(w));
	WMPoint p = tPos(w);
	int x, y, n = 0, sw = (int)(WMWidgetWidth(w) * zoom), sh = (int)(WMWidgetHeight(w) * zoom);
	unsigned long face = WMHeadlessPixel(s, p.x + 1, p.y + 1) & 0xffffff;

	WMFlushScreen(tScreen);
	*extreme = face;
	for (y = 0; y < sh; y++)
		for (x = 0; x < sw; x++) {
			unsigned long px = WMHeadlessPixel(s, p.x + x, p.y + y) & 0xffffff;
			unsigned lum = (unsigned)(((px >> 16) & 0xff) + ((px >> 8) & 0xff) + (px & 0xff));
			unsigned best = (unsigned)(((*extreme >> 16) & 0xff) + ((*extreme >> 8) & 0xff) + (*extreme & 0xff));

			if (px != face)
				n++;
			if (light ? lum > best : lum < best)
				*extreme = px;
		}
	return n;
}

static void testSymbolicIcon(void)
{
	WMPixmap *pix = WMCreateSymbolicIconPixmap(tScreen, tThemeIcon("symbolic/devices/input-keyboard-symbolic.svg"), 20);
	WMLabel *l;
	WMPropList *theme;
	unsigned long ink;
	int at1, at2;

	CHECK(pix != NULL);
	if (pix == NULL)
		return;
	CHECK_INT(WMGetPixmapSize(pix).width, 20);
	newWindow(100, 60);
	l = WMCreateLabel(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 24, 24);
	WMSetLabelImagePosition(l, WIPImageOnly);
	WMSetLabelImage(l, pix);
	WMReleasePixmap(pix);
	showWindow();
	at1 = inkPixels(l, 1.0, &ink, False);
	CHECK(at1 > 20);
	CHECK(ink == 0);	/* black on the gray of the default palette */
	/* a dark theme: the same icon light, without being made again by the program */
	theme = WMCreatePropListFromDescription("{ WidgetBackColor = \"#222226\"; WidgetTextColor = \"#f0f0f0\"; }");
	WMSetUDGlobalOverrides(WMGetStandardUserDefaults(), theme);
	WMReleasePropList(theme);
	WMReloadWidgetTheme(tScreen);
	inkPixels(l, 1.0, &ink, True);
	CHECK_INT(ink, 0xf0f0f0UL);
	WMSetUDGlobalOverrides(WMGetStandardUserDefaults(), NULL);
	WMReloadWidgetTheme(tScreen);
	/* large text: drawn at the device's resolution */
	WMSetWindowZoomResizesWindow(win, True);
	WMSetWindowZoom(win, 2.0);
	at2 = inkPixels(l, 2.0, &ink, False);
	CHECK(at2 > 3 * at1);
	CHECK(ink == 0);
	closeWindow();
}

/* a panel at the zoom of its window: kept when it is resized, followed when the window zooms */
static void testPanelZoom(void)
{
	WMWindow *owner = WMCreateWindow(tScreen, "owner"), *panel;
	WMEvent ev;

	WMResizeWidget(owner, 400, 300);
	WMRealizeWidget(owner);
	WMMapWidget(owner);
	WMSetWindowZoom(owner, 1.5);
	panel = WMCreatePanelForWindow(owner, "panel");
	WMResizeWidget(panel, 200, 100);
	WMRealizeWidget(panel);
	WMMapWidget(panel);
	WMFlushScreen(tScreen);
	CHECK(WMGetWindowZoom(panel) > 1.49 && WMGetWindowZoom(panel) < 1.51);
	/* the compositor resized it (its edge dragged): the zoom stays */
	memset(&ev, 0, sizeof(ev));
	ev.type = ConfigureNotify;
	ev.window = WMWidgetView(panel);
	ev.width = 450;
	ev.height = 240;
	WMHandleEvent(&ev);
	WMFlushScreen(tScreen);
	CHECK(WMGetWindowZoom(panel) > 1.49 && WMGetWindowZoom(panel) < 1.51);
	CHECK_INT((int)WMWidgetWidth(panel), 300);
	/* the window zoomed again: the panel with it */
	WMSetWindowZoom(owner, 2.0);
	WMFlushScreen(tScreen);
	CHECK(WMGetWindowZoom(panel) > 1.99 && WMGetWindowZoom(panel) < 2.01);
	WMDestroyWidget(panel);
	WMDestroyWidget(owner);
	WMFlushScreen(tScreen);
}

static void testZoom(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "zoom");
	WMButton *b = WMCreateButton(win, WBTMomentaryPush);
	WMSurface *s;

	/* the window grows: view units stay, the surface doubles */
	WMResizeWidget(win, 200, 100);
	WMMoveWidget(b, 100, 50);
	WMResizeWidget(b, 50, 30);
	WMSetButtonAction(b, zoomClick, NULL);
	WMSetWindowZoomResizesWindow(win, True);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	s = W_ViewSurface(WMWidgetView(win));
	zoomKey(win, 0x2b);	/* Ctrl + */
	CHECK(WMGetWindowZoom(win) > 1.05 && WMGetWindowZoom(win) < 1.15);
	WMSetWindowZoom(win, 2.0);
	WMFlushScreen(tScreen);
	CHECK_INT(WMWidgetWidth(win), 200);
	CHECK_INT(s->width, 400);
	CHECK_INT(s->height, 200);
	/* pointer coordinates are divided by the zoom */
	zoomClicks = 0;
	zoomPointer(win, MotionNotify, 250, 130, 0);
	zoomPointer(win, ButtonPress, 250, 130, 0);
	zoomPointer(win, ButtonRelease, 250, 130, Button1Mask);
	CHECK_INT(zoomClicks, 1);
	zoomPointer(win, ButtonPress, 130, 70, 0);	/* (65, 35): outside the button */
	zoomPointer(win, ButtonRelease, 130, 70, Button1Mask);
	CHECK_INT(zoomClicks, 1);
	/* root coordinates are surface units */
	CHECK_INT(WMGetViewScreenPosition(WMWidgetView(b)).x - WMGetViewPosition(WMWidgetView(win)).x, 200);
	zoomKey(win, 0x30);	/* Ctrl 0 */
	CHECK(WMGetWindowZoom(win) == 1.0);
	CHECK_INT(s->width, 200);

	/* the window keeps its size: the content gets less room */
	WMSetWindowZoomResizesWindow(win, False);
	WMSetWindowMinSize(win, 80, 40);
	WMSetWindowZoom(win, 2.0);
	CHECK_INT(WMWidgetWidth(win), 100);
	CHECK_INT(WMWidgetHeight(win), 50);
	CHECK_INT(s->width, 200);
	zoomKey(win, 0x2d);	/* Ctrl - */
	CHECK(WMGetWindowZoom(win) > 1.7 && WMGetWindowZoom(win) < 1.8);
	WMSetWindowZoom(win, 4.0);	/* the window never grows: the content gets the zoom that fits */
	CHECK_INT(s->width, 200);
	CHECK_INT(s->height, 100);
	CHECK(WMGetWindowZoom(win) > 2.45 && WMGetWindowZoom(win) <= 2.5);
	CHECK_INT(WMWidgetWidth(win), 80);
	CHECK(WMWidgetHeight(win) >= 40);
	WMFlushScreen(tScreen);
	/* maximized: the size the compositor gives is kept exactly, the zoom fits it */
	{
		WMEvent ev;

		memset(&ev, 0, sizeof(ev));
		ev.type = ConfigureNotify;
		ev.window = WMWidgetView(win);
		ev.width = 401;
		ev.height = 157;
		ev.detail = WMConfigureExact;
		WMHandleEvent(&ev);
		CHECK_INT(s->width, 401);
		CHECK_INT(s->height, 157);
		CHECK(WMWidgetHeight(win) >= 40 && WMWidgetWidth(win) >= 80);
		/* a larger place: back at the zoom asked for */
		ev.width = 800;
		ev.height = 400;
		WMHandleEvent(&ev);
		CHECK(WMGetWindowZoom(win) == 4.0);
		CHECK_INT(s->width, 800);
		CHECK_INT(WMWidgetWidth(win), 200);
		/* zooming a maximized window: its size stays */
		zoomKey(win, 0x2d);
		CHECK_INT(s->width, 800);
		CHECK_INT(s->height, 400);
		ev.detail = 0;
		WMHandleEvent(&ev);
	}

	/* disabled: the keys reach the widgets */
	WMSetWindowZoom(win, 1.0);
	WMSetWindowZoomEnabled(win, False);
	zoomKey(win, 0x2b);
	CHECK(WMGetWindowZoom(win) == 1.0);
	/* a focused view that handles the keys itself (a terminal) keeps them */
	WMSetWindowZoomEnabled(win, True);
	{
		WMTextField *tf = WMCreateTextField(win);

		WMMapWidget(tf);
		WMSetViewHandlesZoomKeys(WMWidgetView(tf), True);
		WMSetFocusToWidget(tf);
		zoomKey(win, 0x2b);
		CHECK(WMGetWindowZoom(win) == 1.0);
		WMSetViewHandlesZoomKeys(WMWidgetView(tf), False);
		zoomKey(win, 0x2b);
		CHECK(WMGetWindowZoom(win) > 1.0);
	}
	WMDestroyWidget(win);
}

static void testBrowser(void)
{
	WMBrowserDelegate delegate;
	WMBrowser *b;
	WMList *col0;
	char *path, *rest;
	int rowH;

	memset(&delegate, 0, sizeof(delegate));
	delegate.createRowsForColumn = fillColumn;
	newWindow(400, 300);
	b = WMCreateBrowser(win);
	WMMoveWidget(b, 10, 10);
	WMResizeWidget(b, 380, 250);
	WMSetBrowserMaxVisibleColumns(b, 2);
	WMSetBrowserDelegate(b, &delegate);
	showWindow();
	WMLoadBrowserColumnZero(b);
	CHECK_INT(WMGetBrowserNumberOfColumns(b), 1);

	/* clicking a branch opens the next column */
	col0 = WMGetBrowserListInColumn(b, 0);
	rowH = WMGetListItemHeight(col0);
	tClick(col0, 60, 2 + rowH * 1 + 2);	/* usr */
	CHECK_INT(WMGetBrowserNumberOfColumns(b), 2);
	path = WMGetBrowserPath(b);
	CHECK_STR(path, "/usr");
	wfree(path);

	rest = WMSetBrowserPath(b, "/usr/lib/libc.so");
	CHECK(rest == NULL);
	CHECK_INT(WMGetBrowserNumberOfColumns(b), 3);
	CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 1);
	path = WMGetBrowserPath(b);
	CHECK_STR(path, "/usr/lib/libc.so");
	wfree(path);

	/* a wrong path stops where it fails */
	rest = WMSetBrowserPath(b, "/etc/nothere");
	CHECK_STR(rest, "nothere");
	path = WMGetBrowserPath(b);
	CHECK_STR(path, "/etc");
	wfree(path);

	/* keyboard Left goes back a column */
	WMSetBrowserPath(b, "/usr/lib");
	WMSetFocusToWidget(WMGetBrowserListInColumn(b, 1));
	tKey(win, WK_Left, NULL, 0);
	path = WMGetBrowserPath(b);
	CHECK_STR(path, "/usr");
	wfree(path);
	closeWindow();
}

static void waitMs(int ms)
{
	int i;

	for (i = 0; i < ms / 5; i++)
		WMProcessEvents(tScreen, 5);
}

/* the browser's own scroller over the columns, hidden until the pointer reaches it */
static void testBrowserOverlay(void)
{
	WMBrowserDelegate delegate;
	WMBrowser *b;
	WMList *list;
	uint32_t hidden;

	memset(&delegate, 0, sizeof(delegate));
	delegate.createRowsForColumn = fillColumn;
	newWindow(400, 300);
	b = WMCreateBrowser(win);
	WMResizeWidget(b, 380, 250);
	WMSetBrowserMaxVisibleColumns(b, 2);
	WMSetBrowserDelegate(b, &delegate);
	showWindow();
	WMLoadBrowserColumnZero(b);
	list = WMGetBrowserListInColumn(b, 0);
	/* the columns reach the bottom */
	CHECK_INT(WMGetViewPosition(WMWidgetView(list)).y + (int)WMWidgetHeight(list), 250);
	/* a column more than fits: still hidden, once its line went */
	WMSetBrowserPath(b, "/usr/lib/libc.so");
	CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 1);
	waitMs(2500);
	hidden = tPixel(b, 100, 236);
	CHECK_INT(hidden, tPixel(b, 100, 225));
	/* the pointer at the bottom brings it in; away from it, it goes */
	tMotion(b, 100, 243, 0);
	waitMs(400);
	CHECK(tPixel(b, 100, 236) != hidden);
	tMotion(b, 100, 100, 0);
	waitMs(3000);
	CHECK_INT(tPixel(b, 100, 236), hidden);
	/* the wheel sideways: over a column, the scroller at its right, a title, the browser's own */
	{
		int w = (int)WMWidgetWidth(list), y[] = { 100, 100, 5, 243 }, x[] = { 60, w - 5, 60, 60 }, i;
		char *path;

		for (i = 0; i < 4; i++) {
			tPress(b, x[i], y[i], 6);
			tRelease(b, x[i], y[i], 6);
			CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 0);
			tPress(b, x[i], y[i], 6);	/* no further */
			CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 0);
			tPress(b, x[i], y[i], 7);
			CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 1);
			tPress(b, x[i], y[i], 7);
			CHECK_INT(WMGetBrowserFirstVisibleColumn(b), 1);
		}
		path = WMGetBrowserPath(b);	/* only scrolled: nothing else chosen */
		CHECK_STR(path, "/usr/lib/libc.so");
		wfree(path);
	}
	/* back to what fits: the pointer at the bottom brings nothing in */
	WMSetBrowserPath(b, "/usr");
	tMotion(b, 100, 243, 0);
	waitMs(400);
	CHECK_INT(tPixel(b, 100, 236), hidden);
	closeWindow();
}

static int scrollerNotes;

static void scrollerNoted(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	scrollerNotes++;
}

/* ScrollerStyle changed in WMGLOBAL: the open scrollers take it, but not one the program styled itself */
static void testSystemScrollerStyle(void)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMWindow *win = WMCreateWindow(tScreen, "scrollers");
	WMScrollView *view;
	WMScroller *alone, *own;

	CHECK(ud != NULL);
	if (ud == NULL)
		return;
	WMResizeWidget(win, 200, 200);
	view = WMCreateScrollView(win);
	WMResizeWidget(view, 150, 150);
	WMSetScrollViewHasVerticalScroller(view, True);
	alone = WMCreateScroller(win);
	own = WMCreateScroller(win);
	WMSetScrollerStyle(own, WSClassicStyle);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	CHECK(WMGetDefaultScrollerStyle(tScreen) == WSClassicStyle);
	CHECK(WMGetScrollerStyle(alone) == WSClassicStyle);
	CHECK(WMGetScrollerStyle(WMGetScrollViewVerticalScroller(view)) == WSClassicStyle);

	WMAddNotificationObserver(scrollerNoted, &scrollerNotes, WMScrollerDefaultsDidChangeNotification, tScreen);
	WMSetUDStringForKey(ud, "modern", "ScrollerStyle");
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(scrollerNotes, 1);
	CHECK(WMGetScrollerStyle(alone) == WSModernStyle);
	CHECK(WMGetScrollerStyle(WMGetScrollViewVerticalScroller(view)) == WSModernStyle);	/* inside a widget */
	CHECK(WMGetScrollerStyle(own) == WSClassicStyle);
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(scrollerNotes, 1);	/* nothing changed: no notification */

	/* the side and the showing: a scroll view's in its column at the left, then over the content at the right */
	{
		WMScroller *vs = WMGetScrollViewVerticalScroller(view);

		CHECK(WMGetScrollerOverlay(vs));
		CHECK(WMGetViewPosition(WMWidgetView(vs)).x > 75);
		WMSetUDStringForKey(ud, "left", "ScrollerPosition");
		WMSetUDStringForKey(ud, "always", "ScrollerVisibility");
		WMReloadWidgetTheme(tScreen);
		CHECK_INT(scrollerNotes, 2);
		CHECK(!WMGetScrollerOverlay(vs));
		CHECK(WMGetViewPosition(WMWidgetView(vs)).x < 5);
		CHECK_INT(WMWidgetWidth(vs), 20);
		WMRemoveUDObjectForKey(ud, "ScrollerPosition");
		WMRemoveUDObjectForKey(ud, "ScrollerVisibility");
		WMReloadWidgetTheme(tScreen);
		CHECK_INT(scrollerNotes, 3);
		CHECK(WMGetScrollerOverlay(vs));
		CHECK(WMGetViewPosition(WMWidgetView(vs)).x > 75);
	}

	WMRemoveUDObjectForKey(ud, "ScrollerStyle");
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(scrollerNotes, 4);
	CHECK(WMGetScrollerStyle(alone) == WSClassicStyle);
	WMRemoveNotificationObserver(&scrollerNotes);
	WMDestroyWidget(win);
}

static void testOverlayScroller(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "overlay");
	WMScroller *s;

	WMResizeWidget(win, 200, 200);
	s = WMCreateScroller(win);
	WMSetScrollerOverlay(s, True);
	WMSetScrollerThickness(s, 10);	/* below the classic minimum */
	WMSetScrollerFadeTimes(s, 40, 60);
	WMResizeWidget(s, 10, 200);
	WMMoveWidget(s, 186, 0);
	WMSetScrollerParameters(s, 0.5f, 0.25f);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	/* the classic knob keeps its shape: 14 pixels at least; modern may be thinner */
	CHECK_INT(WMWidgetWidth(s), 14);
	WMSetScrollerStyle(s, WSModernStyle);
	WMSetScrollerThickness(s, 10);
	CHECK_INT(WMWidgetWidth(s), 10);
	WMSetScrollerStyle(s, WSClassicStyle);
	CHECK_INT(WMWidgetWidth(s), 14);
	/* hidden: the window shows through */
	CHECK_INT(tPixel(s, 0, 0), GRAY);
	/* the pointer at the edge fades it in */
	tSend(s, EnterNotify, 5, 50, 0, 0);
	waitMs(20);
	CHECK(tPixel(s, 0, 0) != GRAY && tPixel(s, 0, 0) != BLACK);	/* half way */
	waitMs(60);
	CHECK_INT(tPixel(s, 0, 0), BLACK);	/* the classic border, opaque */
	/* its owner laying it out again (a click scrolled): still shown */
	WMSetScrollerOverlay(s, True);
	waitMs(5);
	CHECK_INT(tPixel(s, 0, 0), BLACK);
	/* leaving: it stays a moment, then fades out */
	tSend(s, LeaveNotify, 5, 50, 0, 0);
	waitMs(30);
	CHECK_INT(tPixel(s, 0, 0), BLACK);
	waitMs(150);
	CHECK_INT(tPixel(s, 0, 0), GRAY);
	/* scrolling the content shows its line for a moment, not the whole scroller */
	WMFlashScroller(s);
	waitMs(55);
	CHECK(tPixel(s, 10, 100) != GRAY);
	CHECK_INT(tPixel(s, 0, 0), GRAY);
	CHECK_INT(tPixel(s, 10, 20), GRAY);	/* only where the knob is */
	waitMs(250);
	CHECK_INT(tPixel(s, 10, 100), GRAY);
	/* so does the pointer moving over the content */
	tMotion(win, 50, 100, 0);
	waitMs(55);
	CHECK(tPixel(s, 10, 100) != GRAY);
	CHECK_INT(tPixel(s, 0, 0), GRAY);
	waitMs(250);
	CHECK_INT(tPixel(s, 10, 100), GRAY);
	/* nothing to scroll: never shown */
	WMSetScrollerParameters(s, 0, 1);
	tSend(s, EnterNotify, 5, 50, 0, 0);
	waitMs(80);
	CHECK_INT(tPixel(s, 0, 0), GRAY);
	/* as the system's lists show theirs: thin; shown, it stays shown when set again */
	WMSetScrollerParameters(s, 0.5f, 0.25f);
	WMSetScrollerShownAsSystem(s, True);
	CHECK(WMGetScrollerOverlay(s));
	CHECK_INT(WMWidgetWidth(s), WMScrollerOverlayWidth);
	tSend(s, LeaveNotify, 5, 50, 0, 0);	/* the pointer was left over it */
	tSend(s, EnterNotify, 5, 50, 0, 0);
	waitMs(200);
	CHECK(tPixel(s, 0, 0) != GRAY);
	WMSetScrollerShownAsSystem(s, True);
	waitMs(5);
	CHECK(tPixel(s, 0, 0) != GRAY);
	WMSetScrollerShownAsSystem(s, False);	/* in a column */
	CHECK(!WMGetScrollerOverlay(s));
	CHECK_INT(WMWidgetWidth(s), W_GetScrollerWidth());
	WMDestroyWidget(win);
}


/* --- a label whose text can be chosen and copied --------------------------------- */

static char *clipboardText(WMSelectionType sel)
{
	WMData *d = W_ConvertSelection(tScreen, sel, "text/plain;charset=utf-8");
	char *s;

	if (d == NULL)
		return NULL;
	s = wstrndup(WMDataBytes(d), (size_t)WMGetDataLength(d));
	WMReleaseData(d);
	return s;
}

static void testSelectableLabel(void)
{
	WMLabel *l, *other;

	int x0, x3, i;
	unsigned long before[40], after[40];
	char *s;

	newWindow(300, 80);
	l = WMCreateLabel(win);
	other = WMCreateLabel(win);
	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 200, 18);
	WMMoveWidget(other, 10, 40);
	WMResizeWidget(other, 200, 18);
	WMSetLabelFont(l, WMSystemFontOfSize(tScreen, 12));
	WMReleaseFont(WMGetLabelFont(l));	/* the label holds it */
	WMSetLabelText(l, "192.168.1.5/24");
	WMSetLabelText(other, "fe80::1");
	showWindow();
	for (i = 0; i < 40; i++)
		before[i] = tPixel(l, 4 + i, 9);

	/* not selectable: a drag chooses nothing */
	tDrag(l, 2, 9, 150, 9);
	CHECK(WMGetLabelSelectedText(l) == NULL);

	WMSetLabelSelectable(l, True);
	WMSetLabelSelectable(other, True);
	for (i = 0; i < 40; i++)
		CHECK_INT(tPixel(l, 4 + i, 9), before[i]);	/* it looks the same */

	/* a drag from the start to past the third character chooses "192" */
	x0 = 4;
	x3 = 4 + WMWidthOfString(WMGetLabelFont(l), "192", 3);
	tDrag(l, x0 - 2, 9, x3, 9);
	s = WMGetLabelSelectedText(l);
	CHECK_STR(s, "192");
	wfree(s);
	/* shown behind the text */
	for (i = 0; i < 40 && tPixel(l, 4 + i, 9) == before[i]; i++)
		;
	CHECK(i < 40);

	/* Ctrl C: to the clipboard; the primary selection has it already */
	tKey(win, 'c', NULL, ControlMask);
	s = clipboardText(WMSelectionClipboard);
	CHECK_STR(s, "192");
	wfree(s);
	s = clipboardText(WMSelectionPrimary);
	CHECK_STR(s, "192");
	wfree(s);

	/* a double click: all of it */
	tClick(l, 20, 9);
	tClick(l, 20, 9);
	s = WMGetLabelSelectedText(l);
	CHECK_STR(s, "192.168.1.5/24");
	wfree(s);

	/* one label at a time: choosing in another clears the first */
	WMSelectLabelText(other, wmkrange(0, 4));
	CHECK(WMGetLabelSelectedText(l) == NULL);
	s = WMGetLabelSelectedText(other);
	CHECK_STR(s, "fe80");
	wfree(s);
	/* the same text again (a refresh) keeps it; another text clears it */
	WMSetLabelText(other, "fe80::1");
	s = WMGetLabelSelectedText(other);
	CHECK_STR(s, "fe80");
	wfree(s);
	WMSetLabelText(other, "fe80::2");
	CHECK(WMGetLabelSelectedText(other) == NULL);

	/* nothing chosen: Ctrl C copies all of it */
	WMSetFocusToWidget(other);
	tKey(win, 'c', NULL, ControlMask);
	s = clipboardText(WMSelectionClipboard);
	CHECK_STR(s, "fe80::2");
	wfree(s);
	for (i = 0; i < 40; i++)
		after[i] = tPixel(l, 4 + i, 9);
	for (i = 0; i < 40; i++)
		CHECK_INT(after[i], before[i]);
	closeWindow();
}

/* --- a maximized window keeps its size when zoomed ------------------------------- */

static void testZoomConstrained(void)
{
	WMWindow *w = WMCreateWindow(tScreen, "zoom");
	WMSurface *s;
	WMEvent ev;

	WMResizeWidget(w, 200, 100);
	WMSetWindowZoomResizesWindow(w, True);
	WMRealizeWidget(w);
	WMMapWidget(w);
	s = W_ViewSurface(WMWidgetView(w));
	/* floating: it grows */
	zoomKey(w, 0x2b);
	CHECK(s->width > 200);
	zoomKey(w, 0x2d);	/* Ctrl - back */
	CHECK_INT(s->width, 200);
	zoomKey(w, 0x2d);	/* and smaller */
	CHECK(s->width < 200);
	zoomKey(w, 0x30);	/* Ctrl 0 */
	CHECK_INT(s->width, 200);
	CHECK(WMGetWindowZoom(w) == 1.0);

	/* maximized: the compositor sets its size, the content reflows */
	memset(&ev, 0, sizeof(ev));
	ev.type = ConfigureNotify;
	ev.window = WMWidgetView(w);
	ev.width = 600;
	ev.height = 400;
	ev.detail = WMConfigureExact;
	WMHandleEvent(&ev);
	CHECK_INT(WMWidgetWidth(w), 600);
	zoomKey(w, 0x2b);
	CHECK_INT(s->width, 600);
	CHECK(WMWidgetWidth(w) < 600);
	zoomKey(w, 0x30);
	CHECK_INT(s->width, 600);
	CHECK_INT(WMWidgetWidth(w), 600);
	WMDestroyWidget(w);
}
/*
 * The display of a level without a style: the menu titles' classic look,
 * a black capsule (clear outside its rounded ends) with the level in white.
 */
static void testOSD(void)
{
	WMFont *font = WMBoldSystemFontOfSize(tScreen, 15);
	WMSize s = WMOSDSize(tScreen, font);
	uint32_t *px = calloc((size_t)s.width * s.height, 4);
	WMPainter *p;
	int w = (int)s.width, h = (int)s.height, bar0 = 18 + 24 + 14, x, white = 0;

	CHECK(px != NULL && w > h && h >= 52);
	if (px == NULL)
		return;
	p = WMCreateImagePainter(tScreen, px, s.width, s.height, s.width, 1.0);
	WMPaintOSD(p, tScreen, font, WMOSDVolume, 50, False, w, h);
	WMDestroyPainter(p);
	/* the corners outside the capsule: nothing */
	CHECK_INT((int)(px[0] >> 24), 0);
	CHECK_INT((int)(px[(size_t)(h - 1) * w + w - 1] >> 24), 0);
	/* the body: opaque black (MenuTitleBack's classic) between the symbol and the bar */
	CHECK_INT((int)(px[(size_t)4 * w + w / 2]), (int)0xff000000);
	/* the bar filled in white up to about half its length, not at its end */
	for (x = bar0; x < w; x++)
		if ((px[(size_t)(h / 2) * w + x] & 0xffffff) == 0xffffff)
			white++;
	CHECK(white > 60 && white < 120);
	free(px);
	WMReleaseFont(font);
}

/* a window of one size: that of its box, smaller too when its content goes; the compositor told min == max */
static void testFixedSizeWindow(void)
{
	WMWindow *w = WMCreateWindow(tScreen, "fixed");
	WMBox *box = WMCreateWindowBox(w);
	WMLabel *a = WMCreateLabel(box), *b = WMCreateLabel(box);
	WMSurface *s;
	unsigned twoRows;

	WMSetLabelText(a, "first");
	WMSetLabelText(b, "second");
	WMAddBoxWidget(box, a, False, True);
	WMAddBoxWidget(box, b, False, True);
	WMResizeWidget(w, 500, 400);	/* more than it needs: taken back */
	WMSetWindowFixedSize(w, True);
	WMRealizeWidget(w);
	WMMapSubwidgets(w);
	WMMapWidget(w);
	s = W_ViewSurface(WMWidgetView(w));
	CHECK(WMWidgetHeight(w) < 400 && WMWidgetWidth(w) < 500);
	CHECK(s->fixedSize);
	CHECK(s->minWidth > 0 && s->minWidth == s->maxWidth && s->minHeight == s->maxHeight);
	twoRows = WMWidgetHeight(w);
	/* a row gone: it gets shorter, no room left empty */
	WMRemoveBoxSubview(box, WMWidgetView(b));
	WMDestroyWidget(b);
	WMRelayoutWindow(w);
	CHECK(WMWidgetHeight(w) < twoRows);
	CHECK(s->minHeight == s->maxHeight && s->maxHeight < twoRows);
	/* a size from elsewhere not taken */
	WMResizeWidget(w, 900, 900);
	CHECK(WMWidgetWidth(w) < 900 && WMWidgetHeight(w) < twoRows);
	/* zoom (Ctrl + - 0): the window grows and shrinks with what it shows, still of one size */
	{
		unsigned sw = s->width, sh = s->height;

		zoomKey(w, 0x2b);	/* Ctrl + */
		CHECK(WMGetWindowZoom(w) > 1.0);
		CHECK(s->width > sw && s->height > sh);
		CHECK(s->minWidth == s->maxWidth && s->minWidth == s->width && s->minHeight == s->maxHeight &&
		      s->minHeight == s->height);
		zoomKey(w, 0x30);	/* Ctrl 0 */
		CHECK_INT(s->width, sw);
		CHECK_INT(s->height, sh);
		zoomKey(w, 0x2d);	/* Ctrl - */
		CHECK(WMGetWindowZoom(w) < 1.0);
		CHECK(s->width < sw && s->height < sh);
		CHECK(s->minWidth == s->maxWidth && s->minWidth == s->width && s->minHeight == s->height);
		zoomKey(w, 0x30);
		/* a small screen: not grown past the room the compositor has */
		s->boundsWidth = (int)sw + 10;
		s->boundsHeight = (int)sh + 200;
		zoomKey(w, 0x2b);
		zoomKey(w, 0x2b);
		CHECK(s->width <= sw + 10 && s->height <= sh + 200);
		s->boundsWidth = s->boundsHeight = 0;
		zoomKey(w, 0x30);
		CHECK_INT(s->width, sw);
	}
	WMDestroyWidget(w);
}

int main(void)
{
	tOpenScreen();
	RUN(testScroller);
	RUN(testModernScrollerHeld);
	RUN(testList);
	RUN(testListUpdate);
	RUN(testListUserDrawnBackground);
	RUN(testListReorder);
	RUN(testListStickyFirstRow);
	RUN(testTextField);
	RUN(testPopUpButton);
	RUN(testPopUpButtonScrolls);
	RUN(testPopUpButtonZoomed);
	RUN(testSymbolicIcon);
	RUN(testBox);
	RUN(testSliderAndProgress);
	RUN(testSliderTickMarks);
	RUN(testSliderDetent);
	RUN(testSliderReleaseLost);
	RUN(testColorWell);
	RUN(testScrollView);
	RUN(testSplitView);
	RUN(testTabView);
	RUN(testTabViewOverflow);
	RUN(testBrowser);
	RUN(testBrowserOverlay);
	RUN(testOverlayScroller);
	RUN(testSystemScrollerStyle);
	RUN(testZoom);
	RUN(testPanelZoom);
	RUN(testZoomConstrained);
	RUN(testFixedSizeWindow);
	RUN(testSelectableLabel);
	RUN(testOSD);
	tCloseScreen();
	return testsDone();
}
