/*
 * test_access.c -- accessibility (WAccessibility.h) and the keyboard on the
 * screen as a widget (WMKeyboardView)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WAccessibility.h>
#include <WINGs/WVirtualKeyboard.h>
#include <WINGs/WBackend.h>

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "test.h"
#include "testui.h"

static void sleepMs(int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

static void pump(int ms)
{
	int i;

	for (i = 0; i < ms / 10 + 1; i++) {
		sleepMs(10);
		WMProcessEvents(tScreen, 0);
	}
}

static WMWindow *win;
static WMTextField *field;

static void openField(void)
{
	tOpenScreen();
	win = WMCreateWindow(tScreen, "access");
	WMResizeWidget(win, 600, 400);
	field = WMCreateTextField(win);
	WMMoveWidget(field, 10, 10);
	WMResizeWidget(field, 200, 24);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(field);
}

static char *fieldText(void)
{
	static char buf[256];
	char *t = WMGetTextFieldText(field);

	snprintf(buf, sizeof(buf), "%s", t ? t : "");
	wfree(t);
	return buf;
}

/* black on white, the shapes kept; back as it was */
static void testHighContrast(void)
{
	WMButton *b;
	unsigned long face;

	openField();
	b = WMCreateButton(win, WBTMomentaryPush);
	WMMoveWidget(b, 10, 50);
	WMResizeWidget(b, 100, 30);
	WMSetButtonText(b, "OK");
	WMMapWidget(b);
	face = tPixel(b, 50, 3);
	CHECK(face == GRAY);
	WMSetHighContrast(tScreen, True);
	CHECK(WMGetHighContrast(tScreen));
	CHECK(tPixel(b, 50, 3) == WHITE);
	CHECK(tPixel(b, 98, 15) == BLACK);	/* the dark edge of the relief: black */
	WMSetHighContrast(tScreen, False);
	CHECK(tPixel(b, 50, 3) == GRAY);
	/* the visual bell: the colors turned around for a moment */
	WMSetVisualBell(tScreen, True);
	WMBell(tScreen);
	CHECK(tPixel(b, 50, 3) == BLACK);
	pump(300);
	CHECK(tPixel(b, 50, 3) == GRAY);
	tCloseScreen();
}

/* Shift alone, then a letter: a capital; Control twice: locked */
static void testStickyKeys(void)
{
	openField();
	WMSetStickyKeys(True);
	tKey(win, WK_Shift_L, NULL, 0);
	CHECK(WMGetStickyModifiers() & ShiftMask);
	tType(win, "ab");
	CHECK_STR(fieldText(), "Ab");
	CHECK_INT((int)WMGetStickyModifiers(), 0);
	/* twice: locked until pressed again */
	tKey(win, WK_Shift_L, NULL, 0);
	tKey(win, WK_Shift_L, NULL, 0);
	CHECK(WMGetStickyLockedModifiers() & ShiftMask);
	tType(win, "cd");
	CHECK_STR(fieldText(), "AbCD");
	tKey(win, WK_Shift_L, NULL, 0);
	CHECK_INT((int)WMGetStickyModifiers(), 0);
	tType(win, "e");
	CHECK_STR(fieldText(), "AbCDe");
	WMSetStickyKeys(False);
	tCloseScreen();
}

/* a key held long enough types; a key let go at once does not */
static void testSlowKeys(void)
{
	WMEvent ev;

	openField();
	WMSetSlowKeys(100);
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.window = WMWidgetView(win);
	ev.keysym = 'x';
	strcpy(ev.text, "x");
	WMHandleEvent(&ev);
	ev.type = KeyRelease;
	WMHandleEvent(&ev);	/* too soon */
	pump(200);
	CHECK_STR(fieldText(), "");
	ev.type = KeyPress;
	WMHandleEvent(&ev);
	pump(200);	/* held */
	ev.type = KeyRelease;
	WMHandleEvent(&ev);
	CHECK_STR(fieldText(), "x");
	WMSetSlowKeys(0);
	tCloseScreen();
}

/* the same key again too soon: once */
static void testBounceKeys(void)
{
	openField();
	WMSetBounceKeys(150);
	tType(win, "aa");
	CHECK_STR(fieldText(), "a");
	sleepMs(200);
	tType(win, "a");
	CHECK_STR(fieldText(), "aa");
	tType(win, "b");
	CHECK_STR(fieldText(), "aab");
	WMSetBounceKeys(0);
	tCloseScreen();
}

/* what the screen reader says */
static void testDescribe(void)
{
	WMButton *b, *sw;
	char *s;

	openField();
	WMSetLanguage("en");	/* the words said, whatever the language of the machine */
	WMSetTextFieldSecure(field, True);
	WMSetWidgetAccessibleName(field, "Password");
	s = WMDescribeWidget(field);
	CHECK_STR(s, "Password, secure text field");
	wfree(s);
	b = WMCreateButton(win, WBTMomentaryPush);
	WMSetButtonText(b, "Sign In");
	s = WMDescribeWidget(b);
	CHECK_STR(s, "Sign In, button");
	wfree(s);
	sw = WMCreateButton(win, WBTSwitch);
	WMSetButtonText(sw, "Large Text");
	WMSetButtonSelected(sw, 1);
	s = WMDescribeWidget(sw);
	CHECK_STR(s, "Large Text, check box, checked");
	wfree(s);
	sw = WMCreateButton(win, WBTSlideSwitch);
	WMSetButtonText(sw, "Bluetooth");
	s = WMDescribeWidget(sw);
	CHECK_STR(s, "Bluetooth, switch, off");
	wfree(s);
	/* its knob, then its text clicked; past them nothing */
	WMResizeWidget(sw, 400, 20);
	WMMapWidget(sw);
	tClick(sw, 5, 10);
	CHECK_INT(WMGetButtonSelected(sw), 1);
	tClick(sw, 40, 10);
	CHECK_INT(WMGetButtonSelected(sw), 0);
	tClick(sw, 390, 10);
	CHECK_INT(WMGetButtonSelected(sw), 0);
	/* the focus said aloud, through the program set */
	W_SetSpeechProgram("true");
	CHECK(WMSpeechAvailable());
	WMSetScreenReader(tScreen, True);
	WMMapWidget(b);
	WMSetFocusToWidget(b);
	CHECK_STR(W_LastSpokenText(), "Sign In, button");
	WMSetScreenReader(tScreen, False);
	W_SetSpeechProgram(NULL);
	WMSetLanguage(NULL);
	tCloseScreen();
}

/* a tap on the keyboard's keys types into the focused field */
static void testKeyboardView(void)
{
	WMKeyboardView *kv;
	WMVirtualKeyboard *kb;
	int i, a = -1, back = -1, hide = -1;
	WMRect box;

	openField();
	kv = WMCreateKeyboardView(win, "us");
	WMMoveWidget(kv, 0, 100);
	WMResizeWidget(kv, 600, 260);
	WMMapWidget(kv);
	WMFlushScreen(tScreen);
	kb = WMGetKeyboardViewKeyboard(kv);
	for (i = 0; i < WMVirtualKeyboardKeyCount(kb); i++) {
		if (strcmp(WMVirtualKeyboardKeyLabel(kb, i), "a") == 0)
			a = i;
		if (WMVirtualKeyboardKeyKind(kb, i) == WMVKBackspace)
			back = i;
		if (WMVirtualKeyboardKeyKind(kb, i) == WMVKHide)
			hide = i;
	}
	CHECK(a >= 0 && back >= 0 && hide >= 0);
	box = WMVirtualKeyboardKeyBox(kb, a);
	tClick(kv, box.pos.x + (int)box.size.width / 2, box.pos.y + (int)box.size.height / 2);
	tClick(kv, box.pos.x + (int)box.size.width / 2, box.pos.y + (int)box.size.height / 2);
	CHECK_STR(fieldText(), "aa");
	box = WMVirtualKeyboardKeyBox(kb, back);
	tClick(kv, box.pos.x + (int)box.size.width / 2, box.pos.y + (int)box.size.height / 2);
	CHECK_STR(fieldText(), "a");
	/* the field kept the focus: the keyboard never takes it */
	CHECK(WMGetFocusedView(win) == WMWidgetView(field));
	tCloseScreen();
}

static int hiddenCount;

static void onHide(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	hiddenCount++;
}

static void testKeyboardHide(void)
{
	WMKeyboardView *kv;
	WMVirtualKeyboard *kb;
	WMRect box;
	int i;

	openField();
	kv = WMCreateKeyboardView(win, "br");
	WMResizeWidget(kv, 600, 260);
	WMMoveWidget(kv, 0, 100);
	WMMapWidget(kv);
	WMSetKeyboardViewHideAction(kv, onHide, NULL);
	WMFlushScreen(tScreen);
	kb = WMGetKeyboardViewKeyboard(kv);
	for (i = 0; i < WMVirtualKeyboardKeyCount(kb); i++)
		if (WMVirtualKeyboardKeyKind(kb, i) == WMVKHide)
			break;
	box = WMVirtualKeyboardKeyBox(kb, i);
	tClick(kv, box.pos.x + (int)box.size.width / 2, box.pos.y + (int)box.size.height / 2);
	CHECK_INT(hiddenCount, 1);
	/* ç typed on the Brazilian layout */
	for (i = 0; i < WMVirtualKeyboardKeyCount(kb); i++)
		if (strcmp(WMVirtualKeyboardKeyLabel(kb, i), "\xc3\xa7") == 0)
			break;
	CHECK(i < WMVirtualKeyboardKeyCount(kb));
	box = WMVirtualKeyboardKeyBox(kb, i);
	tClick(kv, box.pos.x + (int)box.size.width / 2, box.pos.y + (int)box.size.height / 2);
	CHECK_STR(fieldText(), "\xc3\xa7");
	tCloseScreen();
}

int main(void)
{
	RUN(testHighContrast);
	RUN(testStickyKeys);
	RUN(testSlowKeys);
	RUN(testBounceKeys);
	RUN(testDescribe);
	RUN(testKeyboardView);
	RUN(testKeyboardHide);
	return testsDone();
}
