/*
 * test_text.c -- WMText and WMRuler
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"

#include <stdint.h>

static WMWindow *win;
static WMText *text;

static void setup(void)
{
	win = WMCreateWindow(tScreen, "text");
	WMResizeWidget(win, 400, 300);
	text = WMCreateText(win);
	WMMoveWidget(text, 0, 0);
	WMResizeWidget(text, 400, 300);
	WMSetTextHasVerticalScroller(text, True);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(text);
}

static void teardown(void)
{
	WMDestroyWidget(win);
}

static char *stream(void)
{
	return WMGetTextStream(text);
}

static void testAppendAndStream(void)
{
	char *s;

	setup();
	WMAppendTextStream(text, "first line");
	WMAppendTextStream(text, "second\nthird");
	s = stream();
	CHECK_STR(s, "first line\nsecond\nthird");
	wfree(s);
	WMPrependTextStream(text, "zero\n");
	s = stream();
	CHECK_STR(s, "zero\nfirst line\nsecond\nthird");
	wfree(s);
	WMClearText(text);
	s = stream();
	CHECK_STR(s, "");
	wfree(s);
	teardown();
}

static void testEditing(void)
{
	char *s;

	setup();
	tType(win, "Hello");
	tKey(win, WK_Return, "\r", 0);
	tType(win, "wörld");
	s = stream();
	CHECK_STR(s, "Hello\nwörld");
	wfree(s);

	/* BackSpace across a paragraph break joins the paragraphs */
	tKey(win, WK_Home, NULL, 0);
	tKey(win, WK_BackSpace, NULL, 0);
	s = stream();
	CHECK_STR(s, "Hellowörld");
	wfree(s);
	CHECK_INT(WMGetTextInsertionPoint(text), 5);

	/* moving by characters over UTF-8 */
	tKey(win, WK_End, NULL, ControlMask);
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Delete, NULL, 0);	/* the ö */
	s = stream();
	CHECK_STR(s, "Hellowrld");
	wfree(s);

	/* by what a reader takes for a character: an e and its combining accent, an emoji joined by ZWJ */
	tKey(win, WK_End, NULL, ControlMask);
	tType(win, "e\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb!");
	tKey(win, WK_Left, NULL, 0);
	tKey(win, WK_Left, NULL, 0);
	CHECK_INT(WMGetTextInsertionPoint(text), 12);
	tKey(win, WK_BackSpace, NULL, 0);
	s = stream();
	CHECK_STR(s, "Hellowrld\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb!");
	wfree(s);
	tKey(win, WK_Delete, NULL, 0);
	s = stream();
	CHECK_STR(s, "Hellowrld!");
	wfree(s);

	/* select all and replace */
	tKey(win, 'a', "a", ControlMask);
	s = WMGetTextSelectedStream(text);
	CHECK_STR(s, "Hellowrld!");
	wfree(s);
	tType(win, "new");
	s = stream();
	CHECK_STR(s, "new");
	wfree(s);

	/* tabs are inserted */
	tKey(win, WK_Tab, "\t", 0);
	tType(win, "x");
	s = stream();
	CHECK_STR(s, "new\tx");
	wfree(s);

	/* read only text ignores typing */
	WMSetTextEditable(text, False);
	tType(win, "zz");
	s = stream();
	CHECK_STR(s, "new\tx");
	wfree(s);
	teardown();
}

static void testCopyPaste(void)
{
	char *s;

	setup();
	WMAppendTextStream(text, "copy me\nand me");
	WMSelectTextRange(text, wmkrange(5, 7));
	tKey(win, 'c', "c", ControlMask);
	WMSetTextInsertionPoint(text, 0);
	tKey(win, 'v', "v", ControlMask);
	s = stream();
	CHECK_STR(s, "me\nand copy me\nand me");
	wfree(s);
	/* cut */
	WMSelectTextRange(text, wmkrange(0, 3));
	tKey(win, 'x', "x", ControlMask);
	s = stream();
	CHECK_STR(s, "and copy me\nand me");
	wfree(s);
	teardown();
}

static void testWrapAndScroll(void)
{
	int i;
	unsigned before;

	setup();
	for (i = 0; i < 60; i++)
		WMAppendTextStream(text, "lorem ipsum dolor sit amet consectetur adipiscing elit sed do "
				   "eiusmod tempor incididunt ut labore et dolore magna aliqua");
	/* long paragraphs wrap: more lines than paragraphs fit, the text scrolls */
	CHECK(WMScrollText(text, 100));
	CHECK(WMPageText(text, True));
	before = WMGetTextInsertionPoint(text);
	/* clicking puts the insertion point where clicked */
	tClick(text, 60, 10);
	CHECK(WMGetTextInsertionPoint(text) != before);
	/* Ctrl+Home scrolls back to the top */
	tKey(win, WK_Home, NULL, ControlMask);
	CHECK_INT(WMGetTextInsertionPoint(text), 0);
	CHECK(!WMScrollText(text, -10));
	teardown();
}

static void testFind(void)
{
	char *s;

	setup();
	WMAppendTextStream(text, "alpha beta gamma\nBeta again");
	/* searching starts at the insertion point */
	WMSetTextInsertionPoint(text, 0);
	CHECK(WMFindInTextStream(text, "beta", True, True));
	CHECK_INT(WMGetTextSelectedRange(text).position, 6);
	CHECK(WMFindInTextStream(text, "beta", True, False));
	CHECK_INT(WMGetTextSelectedRange(text).position, 17);
	CHECK(!WMFindInTextStream(text, "beta", True, True));
	CHECK(WMFindInTextStream(text, "alpha", False, True));
	CHECK_INT(WMGetTextSelectedRange(text).position, 0);
	CHECK(WMReplaceTextSelection(text, "omega"));
	s = stream();
	CHECK_STR(s, "omega beta gamma\nBeta again");
	wfree(s);
	teardown();
}

static void testAttributes(void)
{
	WMFont *bold = WMBoldSystemFontOfSize(tScreen, 14);
	WMColor *red = WMCreateRGBColor(tScreen, 0xffff, 0, 0, True);
	WMArray *objs;
	void *tb;
	unsigned first = 0, underlined = 0;
	char *s;

	setup();
	WMAppendTextStream(text, "plain bold plain");
	WMSelectTextRange(text, wmkrange(6, 4));
	WMSetTextSelectionFont(text, bold);
	WMSetTextSelectionColor(text, red);
	WMSetTextSelectionUnderlined(text, 1);
	CHECK(WMGetTextSelectionFont(text) == bold);
	CHECK(WMIsColorEqualToColor(WMGetTextSelectionColor(text), red));
	CHECK_INT(WMGetTextSelectionUnderlined(text), 1);
	WMSelectTextRange(text, wmkrange(0, 3));
	CHECK(WMGetTextSelectionFont(text) != bold);
	/* appended text uses the default style, not the style of the last block */
	WMSelectTextRange(text, wmkrange(6, 4));
	WMAppendTextStream(text, "more");
	WMSelectTextRange(text, wmkrange(17, 4));
	CHECK(WMGetTextSelectionFont(text) == WMGetTextDefaultFont(text));
	CHECK_INT(WMGetTextSelectionUnderlined(text), 0);
	WMSelectTextRange(text, wmkrange(16, 5));
	WMReplaceTextSelection(text, "");
	s = stream();
	CHECK_STR(s, "plain bold plain");
	wfree(s);

	/* blocks: a pixmap in its own paragraph */
	{
		WMPixmap *check = WMGetSystemPixmap(tScreen, WSICheckMark);

		tb = WMCreateTextBlockWithPixmap(text, check, "check", NULL, 1, 0);
		WMReleasePixmap(check);
	}
	WMAppendTextBlock(text, tb);
	objs = WMGetTextObjects(text);
	CHECK_INT(WMGetArrayItemCount(objs), 1);
	WMFreeArray(objs);
	WMGetTextBlockProperties(text, tb, &first, NULL, &underlined, NULL, NULL);
	CHECK_INT(first, 1);
	/* objects do not appear in the stream */
	s = stream();
	CHECK_STR(s, "plain bold plain\n");
	wfree(s);
	tb = WMCreateTextBlockWithText(text, "tail", NULL, NULL, 0, 0);
	WMAppendTextBlock(text, tb);
	s = stream();
	CHECK_STR(s, "plain bold plain\ntail");
	wfree(s);

	/* an embedded widget */
	{
		WMButton *b = WMCreateButton(win, WBTMomentaryPush);

		WMSetButtonText(b, "Inside");
		tb = WMCreateTextBlockWithObject(text, b, "button", NULL, 1, 0);
		WMAppendTextBlock(text, tb);
		WMFlushScreen(tScreen);
		CHECK(WMWidgetIsMapped(b));
		objs = WMGetTextObjects(text);
		CHECK_INT(WMGetArrayItemCount(objs), 2);
		WMFreeArray(objs);
	}
	WMReleaseFont(bold);
	WMReleaseColor(red);
	teardown();
}

static void testMonoAndAlignment(void)
{
	char *s;

	setup();
	WMAppendTextStream(text, "iii\nWWW");
	WMSetTextUsesMonoFont(text, True);
	CHECK(WMGetTextUsesMonoFont(text));
	CHECK_INT(WMWidthOfString(WMGetTextDefaultFont(text), "iii", 3),
		  WMWidthOfString(WMGetTextDefaultFont(text), "WWW", 3));
	WMSetTextAlignment(text, WACenter);
	WMSetTextAlignment(text, WARight);
	s = stream();
	CHECK_STR(s, "iii\nWWW");
	wfree(s);
	teardown();
}

static int textChanges;

static Bool didChange(WMTextDelegate *self, WMNotification *n)
{
	(void)self;
	(void)n;
	textChanges++;
	return True;
}

static void testDelegateAndRuler(void)
{
	WMTextDelegate delegate;
	WMRulerMargins *m;

	memset(&delegate, 0, sizeof(delegate));
	delegate.didChange = didChange;
	setup();
	WMSetTextDelegate(text, &delegate);
	textChanges = 0;
	tType(win, "abc");
	CHECK_INT(textChanges, 3);

	WMShowTextRuler(text, True);
	CHECK(WMGetTextRulerShown(text));
	WMFlushScreen(tScreen);
	WMShowTextRuler(text, False);
	CHECK(!WMGetTextRulerShown(text));
	teardown();

	/* a ruler alone */
	win = WMCreateWindow(tScreen, "ruler");
	WMResizeWidget(win, 500, 100);
	{
		WMRuler *r = WMCreateRuler(win);
		WMRulerMargins nm;

		WMResizeWidget(r, 500, 40);
		WMRealizeWidget(win);
		WMMapSubwidgets(win);
		WMMapWidget(win);
		m = WMGetRulerMargins(r);
		CHECK_INT(m->left, 22);
		CHECK_INT(m->first, 42);
		/* drag the first line indent marker 30 pixels */
		tDrag(r, m->first, 5, m->first + 30, 5);
		WMFreeRulerMargins(m);
		m = WMGetRulerMargins(r);
		CHECK_INT(m->first, 72);
		CHECK_INT(WMGetReleasedRulerMargin(r), WRulerFirst);
		/* a click on the scale adds a tab stop */
		tClick(r, 200, 17);
		WMFreeRulerMargins(m);
		m = WMGetRulerMargins(r);
		CHECK(m->tabs && WMGetArrayItemCount(m->tabs) == 1);
		nm = *m;
		nm.body = 50;
		WMSetRulerMargins(r, nm);
		WMFreeRulerMargins(m);
		m = WMGetRulerMargins(r);
		CHECK_INT(m->body, 50);
		WMFreeRulerMargins(m);
	}
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();
	RUN(testAppendAndStream);
	RUN(testEditing);
	RUN(testCopyPaste);
	RUN(testWrapAndScroll);
	RUN(testFind);
	RUN(testAttributes);
	RUN(testMonoAndAlignment);
	RUN(testDelegateAndRuler);
	tCloseScreen();
	return testsDone();
}
