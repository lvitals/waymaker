/*
 * test_touch.c -- the fingers of a touchscreen (touch.c): taps, dragging
 * and flinging what scrolls, long presses, two fingers, the fingers as they
 * are (TouchMask), the compositor taking them back
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static WMWindow *win;
static char configDir[64];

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

/* a finger on a widget, at x, y inside it */
static void finger(WMWidget *w, int type, int id, int x, int y)
{
	WMEvent ev;
	WMPoint p = tPos(w);

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMGetViewTopLevel(WMWidgetView(w));
	ev.x = p.x + x;
	ev.y = p.y + y;
	ev.touchId = id;
	WMHandleEvent(&ev);
}

/* time passes: the timers of the toolkit run (long presses, flings) */
static void pump(int ms)
{
	long end = wgetmilliseconds() + ms, left;

	while ((left = end - wgetmilliseconds()) > 0)
		WHandleEvents((int)left);
}

/* one finger from y0 to y1, in steps of step pixels every delay ms */
static void drag(WMWidget *w, int id, int x, int y0, int y1, int step, int delay)
{
	int y;

	finger(w, TouchBegin, id, x, y0);
	for (y = y0; step > 0 ? y < y1 : y > y1; y += step) {
		pump(delay);
		finger(w, TouchUpdate, id, x, y + step);
	}
	finger(w, TouchEnd, id, x, y1);
}

/* --- counting what the widgets get ------------------------------------------------------- */

static int actions, rightPresses;

static void countAction(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	actions++;
}

static void countButtons(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type == ButtonPress && ev->button == Button3)
		rightPresses++;
}

static WMList *newList(int rows)
{
	WMList *l = WMCreateList(win);
	char buf[32];
	int i;

	WMMoveWidget(l, 10, 10);
	WMResizeWidget(l, 150, 150);
	for (i = 0; i < rows; i++) {
		snprintf(buf, sizeof(buf), "item %02d", i);
		WMAddListItem(l, buf);
	}
	WMSetListAction(l, countAction, NULL);
	return l;
}

/* --- buttons: a tap clicks, a long press is the right button ------------------------------- */

static void testTapAndLongPress(void)
{
	WMButton *b;

	newWindow(300, 200);
	b = WMCreateButton(win, WBTMomentaryPush);
	WMMoveWidget(b, 20, 20);
	WMResizeWidget(b, 100, 30);
	WMSetButtonAction(b, countAction, NULL);
	WMCreateEventHandler(WMWidgetView(b), ButtonPressMask, countButtons, NULL);
	showWindow();

	actions = rightPresses = 0;
	finger(b, TouchBegin, 1, 50, 15);
	finger(b, TouchEnd, 1, 50, 15);
	CHECK_INT(actions, 1);
	CHECK_INT(rightPresses, 0);

	/* held still: the right button, and the left one does nothing */
	actions = 0;
	finger(b, TouchBegin, 1, 50, 15);
	pump(650);
	finger(b, TouchEnd, 1, 50, 15);
	CHECK_INT(actions, 0);
	CHECK_INT(rightPresses, 1);

	/* the compositor takes the finger back: nothing clicked, and a tap after works */
	actions = 0;
	finger(b, TouchBegin, 1, 50, 15);
	finger(b, TouchCancel, 0, 0, 0);
	CHECK_INT(actions, 0);
	finger(b, TouchBegin, 2, 50, 15);
	finger(b, TouchEnd, 2, 50, 15);
	CHECK_INT(actions, 1);
	closeWindow();
}

/* --- a list: dragged, tapped, held, flung ------------------------------------------------- */

static void testListDrag(void)
{
	WMList *l;
	int rowH;

	newWindow(300, 300);
	l = newList(60);
	showWindow();
	rowH = WMGetListItemHeight(l);

	/* dragged up slowly (0.2 pixels a ms, under a fling): the rows follow, nothing selected, no action */
	actions = 0;
	drag(l, 1, 60, 140, 140 - 4 * rowH - 10, -5, 25);
	pump(150);
	CHECK(WMGetListPosition(l) >= 3);
	CHECK(WMGetListPosition(l) <= 5);
	CHECK_INT(WMGetListSelectedItemRow(l), -1);
	CHECK_INT(actions, 0);

	/* dragged back down: to the top, not past it */
	drag(l, 1, 60, 20, 140, 5, 25);
	pump(150);
	CHECK_INT(WMGetListPosition(l), 0);

	/* a tap selects the row under it */
	finger(l, TouchBegin, 1, 60, 2 + rowH * 2 + 2);
	finger(l, TouchEnd, 1, 60, 2 + rowH * 2 + 2);
	CHECK_INT(WMGetListSelectedItemRow(l), 2);
	CHECK_INT(actions, 1);

	/* held still, then moved: the left button, it selects as the mouse does */
	finger(l, TouchBegin, 1, 60, 2 + rowH * 5 + 2);
	pump(650);
	CHECK_INT(WMGetListSelectedItemRow(l), 5);
	finger(l, TouchEnd, 1, 60, 2 + rowH * 5 + 2);
	CHECK_INT(WMGetListPosition(l), 0);

	/* flung: it goes on after the finger left, and stops */
	drag(l, 1, 60, 140, 40, -20, 8);
	{
		int atRelease = WMGetListPosition(l);

		pump(400);
		CHECK(WMGetListPosition(l) > atRelease);
	}
	closeWindow();
}

/* --- two fingers ----------------------------------------------------------------------------- */

static void twoFingers(WMWidget *w, int x, int y0, int y1)
{
	int y, step = y1 > y0 ? 5 : -5;

	finger(w, TouchBegin, 1, x, y0);
	finger(w, TouchBegin, 2, x + 30, y0);
	for (y = y0; y != y1; y += step) {
		pump(10);
		finger(w, TouchUpdate, 1, x, y + step);
		finger(w, TouchUpdate, 2, x + 30, y + step);
	}
	pump(150);	/* still before they leave: no fling */
	finger(w, TouchEnd, 1, x, y1);
	finger(w, TouchEnd, 2, x + 30, y1);
}

static void testTwoFingers(void)
{
	WMList *l;
	char path[128];
	FILE *f;

	newWindow(300, 300);
	l = newList(60);
	showWindow();

	/* natural (no TouchscreenNaturalScrolling: YES): up, the rows go up */
	actions = 0;
	twoFingers(l, 40, 140, 60);
	CHECK(WMGetListPosition(l) > 0);
	CHECK_INT(WMGetListSelectedItemRow(l), -1);
	CHECK_INT(actions, 0);

	/* NO: the other way, as a wheel; down, the rows go up */
	WMSetListPosition(l, 0);
	snprintf(path, sizeof(path), "%s/waymaker", configDir);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/waymaker/WMGLOBAL", configDir);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs("{\n  TouchscreenNaturalScrolling = NO;\n}\n", f);
		fclose(f);
	}
	twoFingers(l, 40, 140, 60);
	CHECK_INT(WMGetListPosition(l), 0);
	twoFingers(l, 40, 60, 140);
	CHECK(WMGetListPosition(l) > 0);
	/* NO, one finger too: dragged down slowly, the rows go up */
	WMSetListPosition(l, 0);
	drag(l, 1, 60, 20, 140, 5, 25);
	pump(150);
	CHECK(WMGetListPosition(l) > 0);
	unlink(path);
	closeWindow();
}

/* --- a scroll view: its content dragged by pixels ------------------------------------------------ */

static void testScrollView(void)
{
	WMScrollView *sv;
	WMFrame *content;

	newWindow(300, 300);
	sv = WMCreateScrollView(win);
	WMMoveWidget(sv, 10, 10);
	WMResizeWidget(sv, 200, 200);
	WMSetScrollViewHasVerticalScroller(sv, True);
	content = WMCreateFrame(win);
	WMResizeWidget(content, 180, 800);
	WMSetScrollViewContentView(sv, WMWidgetView(content));
	showWindow();

	drag(sv, 1, 100, 150, 50, -5, 25);
	pump(150);
	/* the content went up as far as the finger, less the slop before it dragged at all */
	CHECK(WMGetViewPosition(WMWidgetView(content)).y <= -85);
	CHECK(WMGetViewPosition(WMWidgetView(content)).y >= -105);
	closeWindow();
}

/* --- the fingers as they are --------------------------------------------------------------------- */

static int begins, updates, ends, lastId, lastX;

static void rawTouch(WMEvent *ev, void *data)
{
	(void)data;
	lastId = ev->touchId;
	lastX = ev->x;
	if (ev->type == TouchBegin)
		begins++;
	else if (ev->type == TouchUpdate)
		updates++;
	else if (ev->type == TouchEnd)
		ends++;
}

static void testRawTouches(void)
{
	WMFrame *pad;
	WMButton *b;

	newWindow(300, 300);
	pad = WMCreateFrame(win);
	WMMoveWidget(pad, 10, 10);
	WMResizeWidget(pad, 200, 200);
	/* a button inside: the pad's handler takes its fingers too, as X events propagate */
	b = WMCreateButton(pad, WBTMomentaryPush);
	WMMoveWidget(b, 10, 10);
	WMResizeWidget(b, 60, 30);
	WMSetButtonAction(b, countAction, NULL);
	WMCreateEventHandler(WMWidgetView(pad), TouchMask, rawTouch, NULL);
	showWindow();

	begins = updates = ends = actions = 0;
	finger(pad, TouchBegin, 7, 100, 100);
	finger(pad, TouchBegin, 8, 150, 100);
	finger(pad, TouchUpdate, 7, 110, 100);
	CHECK_INT(lastId, 7);
	CHECK_INT(lastX, 110);
	finger(pad, TouchEnd, 7, 110, 100);
	finger(pad, TouchEnd, 8, 150, 100);
	CHECK_INT(begins, 2);
	CHECK_INT(updates, 1);
	CHECK_INT(ends, 2);

	finger(pad, TouchBegin, 1, 20, 20);
	finger(pad, TouchEnd, 1, 20, 20);
	CHECK_INT(begins, 3);
	CHECK_INT(actions, 0);
	closeWindow();
}

int main(void)
{
	snprintf(configDir, sizeof(configDir), "/tmp/wings-touch-XXXXXX");
	if (mkdtemp(configDir) == NULL)
		return 1;
	setenv("WINGS_TEST_CONFIG", configDir, 1);
	tOpenScreen();
	RUN(testTapAndLongPress);
	RUN(testListDrag);
	RUN(testTwoFingers);
	RUN(testScrollView);
	RUN(testRawTouches);
	tCloseScreen();
	{
		char path[128];

		snprintf(path, sizeof(path), "%s/waymaker", configDir);
		rmdir(path);
		rmdir(configDir);
	}
	return testsDone();
}
