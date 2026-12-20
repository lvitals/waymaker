/*
 * test_termview.c -- the terminal widget on the headless backend
 *
 * Runs real programs on a pty and checks what the widget shows and what
 * it sends back for keys and the mouse. Set WTERM_SNAPSHOT=file.png to
 * save the screen of the first test.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../termview.h"
#include "../vt.h"
#include "testui.h"
#include <WINGs/WDesktop.h>

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static WMWindow *win;

/* as main.c: a zoom changes only the size hints, never the window */
static void zoomed(TermView *tv, unsigned width, unsigned height, void *data)
{
	(void)tv;
	(void)width;
	(void)height;
	(void)data;
}

static const char *testZoomReset = "Ctrl+0 Super+r";	/* a binding as the configuration file gives it */

static Bool autoHide;
static Bool overlay;

static TermView *start(char **cmd, int cols, int rows)
{
	TermConfig cfg;
	TermView *tv;
	unsigned w, h;

	memset(&cfg, 0, sizeof(cfg));
	cfg.cols = cols;
	cfg.rows = rows;
	cfg.saveLines = 100;
	cfg.scrollBar = True;
	cfg.border = 2;
	cfg.hold = True;
	cfg.scrollBarAutoHide = autoHide;
	cfg.scrollBarPinned = !overlay;
	cfg.scrollBarRight = overlay;
	cfg.scrollBarFadeTime = 40;
	cfg.scrollBarHideDelay = 300;
	cfg.boldIsBright = True;
	cfg.keys[TV_ZOOM_RESET] = testZoomReset;
	cfg.command = cmd;
	cfg.termName = "xterm-256color";
	win = WMCreateWindow(tScreen, "wterm");
	tv = TVCreate(win, &cfg);
	TVSetResizeAction(tv, zoomed, win);
	TVSizeForCells(tv, cols, rows, &w, &h);
	WMResizeWidget(win, w, h);
	WMSetViewExpandsToParent(TVView(tv), 0, 0, 0, 0);
	WMRealizeWidget(win);
	WMMapView(TVView(tv));
	WMMapWidget(win);
	WMSetFocusToView(TVView(tv));
	if (!TVStart(tv))
		return NULL;
	return tv;
}

/* the text of a row of the emulator, trailing blanks cut */
static const char *rowText(TermView *tv, int r)
{
	static char buf[512];
	VTLine *l = vt_line(TVTerminal(tv), r);
	int x, n = 0;

	for (x = 0; l && x < l->width && n < 500; x++) {
		if (l->cells[x].attr & VT_WIDE_CONT)
			continue;
		n += wutf8_encode(l->cells[x].ch ? l->cells[x].ch : ' ', buf + n);
	}
	while (n > 0 && buf[n - 1] == ' ')
		n--;
	buf[n] = 0;
	return buf;
}

/* runs the loop until row r shows `text` or three seconds pass */
static Bool waitFor(TermView *tv, int r, const char *text)
{
	int i;

	for (i = 0; i < 300; i++) {
		WMProcessEvents(tScreen, 10);
		if (strcmp(rowText(tv, r), text) == 0)
			return True;
	}
	fprintf(stderr, "row %d is \"%s\", wanted \"%s\"\n", r, rowText(tv, r), text);
	return False;
}

static void keyEvent(int type, unsigned keysym, const char *text, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.keysym = keysym;
	ev.state = state;
	strcpy(ev.text, text);
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
	WMProcessEvents(tScreen, 0);
}

static void key(unsigned keysym, const char *text, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = keysym;
	ev.state = state;
	strcpy(ev.text, text);
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
	WMProcessEvents(tScreen, 0);
}

static unsigned long pixelAt(TermView *tv, int x, int y)
{
	WMSurface *s = W_ViewSurface(WMGetViewTopLevel(TVView(tv)));

	WMFlushScreen(tScreen);
	return (unsigned long)(WMHeadlessPixel(s, x, y) & 0xffffff);
}

static void testOutput(void)
{
	char *cmd[] = { "/bin/sh", "-c",
		"printf 'hello\\n\\033[1;31mred\\033[0m \\303\\247\\303\\243 \\347\\225\\214 "
		"\\342\\224\\214\\342\\224\\200\\342\\224\\220\\n\\033[42m  \\033[0m\\n'; "
		"echo \"$TERM\"", NULL };
	TermView *tv = start(cmd, 40, 8);
	int cw, ch;
	const char *snap = getenv("WTERM_SNAPSHOT");

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	TVCellSize(tv, &cw, &ch);
	CHECK(waitFor(tv, 3, "xterm-256color"));
	CHECK_STR(rowText(tv, 0), "hello");
	CHECK_STR(rowText(tv, 1), "red çã 界 ┌─┐");
	/* default colors: light gray on black; the green cells; the red text */
	CHECK_INT(pixelAt(tv, 20 + 2 + 30 * cw, 2 + ch / 2), BLACK);
	CHECK_INT(pixelAt(tv, 20 + 2 + cw / 2, 2 + 2 * ch + ch / 2), 0x00cd00);
	{
		int x, y, red = 0;

		for (y = 2 + ch; y < 2 + 2 * ch; y++)
			for (x = 22; x < 22 + 3 * cw; x++)
				if (pixelAt(tv, x, y) == 0xff0000)	/* bold red is bright */
					red++;
		CHECK(red > 10);
	}
	/* the box drawing line joins across the cell */
	{
		int x0 = 22 + 11 * cw, y = 2 + ch + ch / 2, x, ink = 0;

		for (x = x0; x < x0 + cw; x++)
			if (pixelAt(tv, x, y) != BLACK)
				ink++;
		CHECK_INT(ink, cw);
	}
	if (snap)
		tSnapshot(tScreen, snap);
	WMDestroyWidget(win);
}

static void testKeys(void)
{
	/* od shows the bytes the keys send */
	char *cmd[] = { "/bin/sh", "-c", "stty raw -echo; head -c 22 | od -An -c | tr -d '\\n' | tr -s ' '", NULL };
	TermView *tv = start(cmd, 80, 6);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	WMProcessEvents(tScreen, 100);
	key('a', "a", 0);
	key(WK_Up, "", 0);	/* ESC [ A */
	key(WK_Up, "", ControlMask);	/* ESC [ 1 ; 5 A */
	key(WK_BackSpace, "\b", 0);	/* DEL */
	key('x', "x", Mod1Mask);	/* ESC x */
	key(WK_F1 + 4, "", 0);	/* ESC [ 1 5 ~ */
	key(WK_Tab, "\t", ShiftMask);	/* ESC [ Z */
	key('c', "\003", ControlMask);	/* ^C, raw */
	CHECK(waitFor(tv, 0, " a 033 [ A 033 [ 1 ; 5 A 177 033 x 033 [ 1 5 ~ 033 [ Z 003"));
	WMDestroyWidget(win);
}

/* the kitty keyboard protocol, once the program asks for it (flags 27:
 * Esc, Alt, Ctrl told apart, the keys let go, all keys so, their text) */
static void testKittyKeys(void)
{
	char *cmd[] = { "/bin/sh", "-c", "stty raw -echo; printf '\\033[>27u'; head -c 40 | tr '\\033' E", NULL };
	TermView *tv = start(cmd, 80, 6);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	WMProcessEvents(tScreen, 200);
	keyEvent(KeyPress, WK_Alt_L, "", 0);		/* E[57443u */
	keyEvent(KeyPress, 'x', "x", Mod1Mask);		/* E[120;3;120u */
	keyEvent(KeyRelease, WK_Alt_L, "", Mod1Mask);	/* E[57443;3:3u */
	keyEvent(KeyPress, WK_Escape, "", 0);		/* E[27u */
	keyEvent(KeyPress, WK_Up, "", 0);		/* E[A, as without it */
	CHECK(waitFor(tv, 0, "E[57443uE[120;3;120uE[57443;3:3uE[27uE[A"));
	WMDestroyWidget(win);
}

static void testScrollback(void)
{
	char *cmd[] = { "/bin/sh", "-c", "seq 1 30", NULL };
	TermView *tv = start(cmd, 20, 5);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 3, "30"));
	CHECK(vt_scrollback_count(TVTerminal(tv)) >= 26);
	CHECK_STR(rowText(tv, -1), "26");
	/* Shift+Page_Up scrolls the view back (no input reaches the program) */
	key(WK_Page_Up, "", ShiftMask);
	WMDestroyWidget(win);
}

static void testUnicodeZoomAndScale(void)
{
	/* decomposed é, Greek, Cyrillic, arrows, braille; italic */
	char *cmd[] = { "/bin/sh", "-c",
		"printf 'e\\314\\201 \\316\\273 \\320\\226 \\342\\207\\222 \\342\\243\\277 \\033[3mit\\033[0m\\n'", NULL };
	TermView *tv = start(cmd, 30, 4);
	WMSurface *s;
	VTLine *l;
	unsigned w0, h0;
	int size0, cw0, ch0, cw, ch;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 0, "e λ Ж ⇒ ⣿ it"));
	l = vt_line(TVTerminal(tv), 0);
	CHECK_INT(l->cells[0].ch, 'e');
	CHECK_INT(l->cells[0].comb, 0x301);
	CHECK(l->cells[10].attr & VT_ITALIC);

	/* Ctrl + grows the font: the window keeps its size, fewer cells fit; Ctrl 0 goes back */
	size0 = TVFontSize(tv);
	TVCellSize(tv, &cw0, &ch0);
	w0 = WMWidgetWidth(win);
	h0 = WMWidgetHeight(win);
	key('+', "+", ControlMask | ShiftMask);
	key('=', "=", ControlMask);
	CHECK(TVFontSize(tv) > size0 + 1);
	TVCellSize(tv, &cw, &ch);
	CHECK(cw > cw0 && ch > ch0);
	CHECK_INT(WMWidgetWidth(win), w0);
	CHECK_INT(WMWidgetHeight(win), h0);
	CHECK(vt_cols(TVTerminal(tv)) < 30);
	CHECK(vt_rows(TVTerminal(tv)) < 4);
	key('0', "0", ControlMask);
	CHECK_INT(TVFontSize(tv), size0);
	CHECK_INT(vt_cols(TVTerminal(tv)), 30);
	CHECK_INT(vt_rows(TVTerminal(tv)), 4);
	CHECK_INT(WMWidgetWidth(win), w0);
	CHECK_INT(WMWidgetHeight(win), h0);
	key('-', "-", ControlMask);
	CHECK(TVFontSize(tv) < size0);
	/* the configured binding resets too */
	key('r', "r", Mod4Mask);
	CHECK_INT(TVFontSize(tv), size0);
	key('-', "-", ControlMask);
	CHECK(vt_cols(TVTerminal(tv)) > 30);
	CHECK_INT(WMWidgetWidth(win), w0);
	key('0', "0", ControlMask);

	/* HiDPI: twice the device pixels, same logical layout */
	WMHeadlessSetScale(WMScreenBackend(tScreen), 2.0);
	WMFlushScreen(tScreen);
	s = W_ViewSurface(TVView(tv));
	CHECK_INT(s->pixelWidth, 2 * w0);
	CHECK_INT(s->pixelHeight, 2 * h0);
	CHECK_INT(vt_cols(TVTerminal(tv)), 30);
	{
		/* the λ cell has ink in device pixels at 2x */
		int x, y, ink = 0;

		TVCellSize(tv, &cw, &ch);
		for (y = 2 * 2; y < 2 * (2 + ch); y++)
			for (x = 2 * (22 + 2 * cw); x < 2 * (22 + 3 * cw); x++)
				if ((s->pixels[(size_t)y * s->stride + (size_t)x] & 0xffffff) != 0)
					ink++;
		CHECK(ink > 20);
	}
	if (getenv("WTERM_SNAPSHOT2")) {
		RImage *img = WMHeadlessSnapshotSurface(s);

		RSaveImage(img, getenv("WTERM_SNAPSHOT2"), "PNG");
		RReleaseImage(img);
	}
	WMHeadlessSetScale(WMScreenBackend(tScreen), 1.0);
	WMDestroyWidget(win);
}


/* the scroller column: black when hidden, the classic gray when shown */
static Bool scrollerVisible(TermView *tv)
{
	return pixelAt(tv, 10, 20) != BLACK;
}

static void testScrollerAutoHide(void)
{
	/* lines into the scrollback, then a full screen program, then back */
	char *cmd[] = { "/bin/sh", "-c",
		"sleep 0.3; seq 1 20; sleep 0.3; printf '\\033[?1049h\\033[HEDITOR'; sleep 0.3; printf '\\033[?1049l'; "
		"echo done; sleep 2", NULL };
	TermView *tv;
	int i;

	autoHide = True;
	tv = start(cmd, 20, 5);
	autoHide = False;
	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	WMProcessEvents(tScreen, 100);
	CHECK(!scrollerVisible(tv));	/* nothing to scroll yet */
	CHECK(waitFor(tv, 3, "20"));
	CHECK(scrollerVisible(tv));
	CHECK(waitFor(tv, 0, "EDITOR"));
	CHECK(!scrollerVisible(tv));	/* the editor gets no scroll bar */
	CHECK(waitFor(tv, 3, "done"));
	CHECK(scrollerVisible(tv));
	for (i = 0; i < 5; i++)
		WMProcessEvents(tScreen, 10);
	WMDestroyWidget(win);
}


/* pixels of the right edge strip that are not the black background */
static int stripInk(TermView *tv, int w)
{
	int x, y, n = 0, h = (int)WMGetViewSize(WMWidgetView(win)).height;

	for (y = 1; y < h - 1; y++)
		for (x = w - 9; x < w - 1; x++)
			if (pixelAt(tv, x, y) != BLACK)
				n++;
	return n;
}

static void testOverlayScrollBar(void)
{
	/* the scroll bar over the text: no column taken, hidden until needed */
	char *cmd[] = { "/bin/sh", "-c", "seq 1 30; sleep 3", NULL };
	TermView *tv;
	int cw, ch, i;
	unsigned w, h;

	overlay = True;
	tv = start(cmd, 20, 5);
	overlay = False;
	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	TVCellSize(tv, &cw, &ch);
	TVSizeForCells(tv, 20, 5, &w, &h);
	CHECK_INT(w, (unsigned)(20 * cw + 4));	/* only the border: no scroll bar column */
	CHECK(waitFor(tv, 3, "30"));
	/* the right edge shows text background while hidden */
	CHECK_INT(stripInk(tv, (int)w), 0);
	/* scrolling back shows its thin line, not the whole bar, then it fades out */
	key(WK_Page_Up, "", ShiftMask);
	for (i = 0; i < 40; i++)
		WMProcessEvents(tScreen, 5);
	i = stripInk(tv, (int)w);
	CHECK(i > 0 && i < 4 * 39);	/* the line: the slot and the knob would fill the strip */
	if (getenv("WTERM_SNAPSHOT3"))
		tSnapshot(tScreen, getenv("WTERM_SNAPSHOT3"));
	for (i = 0; i < 300; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(stripInk(tv, (int)w), 0);
	WMDestroyWidget(win);
}

static void motion(int x, int y)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = MotionNotify;
	ev.window = WMWidgetView(win);
	ev.x = x;
	ev.y = y;
	WMHandleEvent(&ev);
	WMProcessEvents(tScreen, 0);
}

static void testHoverReports(void)
{
	/* menus of full screen programs (cedit, mc) follow the pointer with mode 1003 */
	char *cmd[] = { "/bin/sh", "-c",
		"stty raw -echo; printf '\\033[?1003h\\033[?1006h'; head -c 20 | od -An -c | tr -d '\\n' | tr -s ' '",
		NULL };
	TermView *tv = start(cmd, 60, 4);
	int cw, ch, i;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	for (i = 0; i < 30; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(vt_mouse_mode(TVTerminal(tv)), VT_MOUSE_ANY);
	TVCellSize(tv, &cw, &ch);
	/* no button held: reported, once per cell */
	motion(22 + 2 * cw + 1, 2 + ch + 1);
	motion(22 + 2 * cw + 2, 2 + ch + 2);
	motion(22 + 5 * cw + 1, 2 + ch + 1);
	CHECK(waitFor(tv, 0, " 033 [ < 3 5 ; 3 ; 2 M 033 [ < 3 5 ; 6 ; 2 M"));
	WMDestroyWidget(win);
}

static void rightButton(int type, unsigned state, int x, int y)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMWidgetView(win);
	ev.x = x;
	ev.y = y;
	ev.button = Button3;
	ev.state = state;
	WMHandleEvent(&ev);
	WMProcessEvents(tScreen, 0);
}

static void testShiftRightReported(void)
{
	/* a program that takes the mouse: Shift with the right button is its
	 * own (its menu changes with Shift), told with Shift's bit */
	char *cmd[] = { "/bin/sh", "-c",
		"stty raw -echo; printf '\\033[?1000h\\033[?1006h'; head -c 18 | od -An -c | tr -d '\\n' | tr -s ' '",
		NULL };
	TermView *tv = start(cmd, 60, 4);
	int cw, ch, i;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	for (i = 0; i < 30; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(vt_mouse_mode(TVTerminal(tv)), VT_MOUSE_NORMAL);
	TVCellSize(tv, &cw, &ch);
	rightButton(ButtonPress, ShiftMask, 22 + 2 * cw + 1, 2 + ch + 1);
	rightButton(ButtonRelease, ShiftMask | Button3Mask, 22 + 2 * cw + 1, 2 + ch + 1);
	CHECK(waitFor(tv, 0, " 033 [ < 6 ; 3 ; 2 M 033 [ < 6 ; 3 ; 2 m"));
	WMDestroyWidget(win);
}

static void testPasteImage(void)
{
	char *cmd[] = { "/bin/sh", "-c",
		"stty -echo; echo ready; read f; echo \"${f##*.}\"; cat \"$f\"; echo; cat", NULL };
	TermView *tv = start(cmd, 60, 6);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 0, "ready"));
	/* no PNG: the next type offered; a path pasted, the file holds the image */
	WMHeadlessSetExternalSelection(WMScreenBackend(tScreen), WMSelectionClipboard, "image/jpeg", "pixels");
	key('V', "", ControlMask | ShiftMask);
	key(WK_Return, "\r", 0);
	CHECK(waitFor(tv, 1, "jpg"));
	CHECK(waitFor(tv, 2, "pixels"));
	WMDestroyWidget(win);
}

/* the Preferences window: another font, colors and no scroll bar while it runs, the window as large */
static void testApplyConfig(void)
{
	char *cmd[] = { "/bin/sh", "-c", "echo applied", NULL };
	TermView *tv = start(cmd, 40, 6);
	TermConfig cfg;
	int cw0, ch0, cw, ch;
	unsigned w0, h0;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 0, "applied"));
	TVCellSize(tv, &cw0, &ch0);
	w0 = WMWidgetWidth(win);
	h0 = WMWidgetHeight(win);
	memset(&cfg, 0, sizeof(cfg));
	cfg.font = "monospace:pixelsize=22";
	cfg.background = "#102030";
	cfg.scrollBar = False;
	cfg.border = 2;
	cfg.boldIsBright = True;
	TVApplyConfig(tv, &cfg);
	WMProcessEvents(tScreen, 10);
	TVCellSize(tv, &cw, &ch);
	CHECK(cw > cw0);
	CHECK(ch > ch0);
	CHECK_INT(WMWidgetWidth(win), w0);
	CHECK_INT(WMWidgetHeight(win), h0);
	CHECK_STR(rowText(tv, 0), "applied");
	/* no scroll bar: the text starts at the left edge, the new background behind it */
	CHECK_INT(pixelAt(tv, 1, (int)h0 - 2), 0x102030);
	CHECK_INT(pixelAt(tv, (int)w0 - 2, (int)h0 - 2), 0x102030);
	WMDestroyWidget(win);
}

static int scrollerNotes;

static void scrollerNoted(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	scrollerNotes++;
}

/* scrollBarSystem: the side, style and showing of WMGLOBAL's, not the terminal's own; followed when they change */
static void testSystemScrollBar(void)
{
	char *cmd[] = { "/bin/sh", "-c", "echo system", NULL };
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	TermView *tv = start(cmd, 40, 6);
	TermConfig cfg;
	unsigned w0, h0;

	CHECK(tv != NULL && ud != NULL);
	if (tv == NULL || ud == NULL)
		return;
	CHECK(waitFor(tv, 0, "system"));
	w0 = WMWidgetWidth(win);
	h0 = WMWidgetHeight(win);
	CHECK(!WMDefaultScrollersOnLeft(tScreen));
	CHECK(!WMDefaultScrollersAlwaysShown(tScreen));
	CHECK(WMGetDefaultScrollerStyle(tScreen) == WSClassicStyle);

	/* the system's: over the text at the right; the terminal's own (pinned at the left) ignored */
	memset(&cfg, 0, sizeof(cfg));
	cfg.background = "#102030";
	cfg.scrollBar = True;
	cfg.scrollBarSystem = True;
	cfg.scrollBarPinned = True;
	cfg.scrollBarRight = False;
	cfg.border = 2;
	TVApplyConfig(tv, &cfg);
	WMProcessEvents(tScreen, 10);
	CHECK_INT(pixelAt(tv, 1, (int)h0 - 2), 0x102030);

	/* WPrefs sets them always shown at the left: a notification, the bar in its column at the left */
	WMAddNotificationObserver(scrollerNoted, &scrollerNotes, WMScrollerDefaultsDidChangeNotification, tScreen);
	WMSetUDStringForKey(ud, "left", "ScrollerPosition");
	WMSetUDStringForKey(ud, "always", "ScrollerVisibility");
	WMSetUDStringForKey(ud, "modern", "ScrollerStyle");
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(scrollerNotes, 1);
	CHECK(WMDefaultScrollersOnLeft(tScreen));
	CHECK(WMDefaultScrollersAlwaysShown(tScreen));
	CHECK(WMGetDefaultScrollerStyle(tScreen) == WSModernStyle);
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(scrollerNotes, 1);	/* nothing changed: no notification */
	TVApplyConfig(tv, &cfg);
	WMProcessEvents(tScreen, 10);
	CHECK(pixelAt(tv, 1, (int)h0 - 2) != 0x102030);
	CHECK_INT(pixelAt(tv, (int)w0 - 2, (int)h0 - 2), 0x102030);

	/* the terminal's own again: pinned at the left as cfg says, whatever the system's */
	cfg.scrollBarSystem = False;
	cfg.scrollBarRight = True;
	TVApplyConfig(tv, &cfg);
	WMProcessEvents(tScreen, 10);
	CHECK_INT(pixelAt(tv, 1, (int)h0 - 2), 0x102030);
	CHECK(pixelAt(tv, (int)w0 - 2, (int)h0 - 2) != 0x102030);

	WMRemoveNotificationObserver(&scrollerNotes);
	WMRemoveUDObjectForKey(ud, "ScrollerPosition");
	WMRemoveUDObjectForKey(ud, "ScrollerVisibility");
	WMRemoveUDObjectForKey(ud, "ScrollerStyle");
	WMReloadWidgetTheme(tScreen);
	CHECK(!WMDefaultScrollersOnLeft(tScreen));
	WMDestroyWidget(win);
}

/* text with SGR 5 shows and hides; the text next to it stays */
static void testBlinkingText(void)
{
	char *cmd[] = { "/bin/sh", "-c", "printf '\\033[5mX\\033[0m Y\\nend\\n'", NULL };
	TermView *tv = start(cmd, 20, 4);
	int cw, ch, i, shown = 0, hidden = 0, yAlways = 1;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	TVCellSize(tv, &cw, &ch);
	CHECK(waitFor(tv, 1, "end"));
	for (i = 0; i < 30; i++) {
		int x, y, inkX = 0, inkY = 0;

		WMProcessEvents(tScreen, 50);
		for (y = 2; y < 2 + ch; y++)
			for (x = 0; x < cw; x++) {
				if (pixelAt(tv, 22 + x, y) != BLACK)
					inkX++;
				if (pixelAt(tv, 22 + 2 * cw + x, y) != BLACK)
					inkY++;
			}
		if (inkX)
			shown++;
		else
			hidden++;
		if (!inkY)
			yAlways = 0;
	}
	CHECK(shown > 0);
	CHECK(hidden > 0);
	CHECK(yAlways);
	WMDestroyWidget(win);
}

/* a key with what the backend tells of it: the key without Shift, a repeat */
static void fullKeyEvent(int type, unsigned keysym, unsigned base, const char *text, unsigned state, int detail)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.keysym = keysym;
	ev.baseKeysym = base;
	ev.state = state;
	ev.detail = detail;
	strcpy(ev.text, text);
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
	WMProcessEvents(tScreen, 0);
}

/* each flag of the kitty keyboard protocol: all of them, then disambiguate alone */
static void testKittyFlags(void)
{
	char *all[] = { "/bin/sh", "-c", "stty raw -echo; printf '\\033[>31u'; head -c 63 | tr '\\033' E", NULL };
	char *one[] = { "/bin/sh", "-c", "stty raw -echo; printf '\\033[>1u'; head -c 11 | tr '\\033' E", NULL };
	TermView *tv = start(all, 80, 6);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	WMProcessEvents(tScreen, 200);
	fullKeyEvent(KeyPress, '!', '1', "!", ShiftMask, 0);		/* E[49:33;2;33u: the key, shifted */
	fullKeyEvent(KeyPress, 'a', 'a', "a", 0, WMKeyRepeated);	/* E[97;1:2;97u: a repeat */
	fullKeyEvent(KeyPress, WK_Up, WK_Up, "", 0, WMKeyRepeated);	/* E[1;1:2A */
	fullKeyEvent(KeyPress, 0xffb1, 0xff9c, "1", 0, 0);		/* E[57400;1;49u: KP_1 */
	fullKeyEvent(KeyPress, 0x1008ff13, 0x1008ff13, "", 0, 0);	/* E[57439u: the volume up */
	fullKeyEvent(KeyRelease, 'a', 'a', "", 0, 0);			/* E[97;1:3u */
	CHECK(waitFor(tv, 0, "E[49:33;2;33uE[97;1:2;97uE[1;1:2AE[57400;1;49uE[57439uE[97;1:3u"));
	WMDestroyWidget(win);

	tv = start(one, 80, 6);
	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	WMProcessEvents(tScreen, 200);
	fullKeyEvent(KeyPress, 'a', 'a', "a", 0, WMKeyRepeated);	/* a: text as without it */
	fullKeyEvent(KeyPress, WK_Up, WK_Up, "", 0, WMKeyRepeated);	/* E[A: no events asked */
	fullKeyEvent(KeyPress, '!', '1', "!", ShiftMask | Mod1Mask, 0);	/* E[49;4u: no shifted key asked */
	fullKeyEvent(KeyPress, 0xffb1, 0xff9c, "1", 0, 0);		/* 1: the keypad's own code only for all keys */
	CHECK(waitFor(tv, 0, "aE[AE[49;4u"));
	WMDestroyWidget(win);
}

/* the links of OSC 8 and those found in the text, across a wrapped line */
static void testLinks(void)
{
	char *cmd[] = { "/bin/sh", "-c",
			"printf '\\033]8;;https://example.org/osc\\033\\\\here\\033]8;;\\033\\\\ "
			"(see https://example.org/a_long/path?q=1). mailto:me@example.org, done'; sleep 5", NULL };
	TermView *tv = start(cmd, 20, 4);
	char *u;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	/* "here (see https://ex" / "ample.org/a_long/pat" / "h?q=1). mailto:me@ex" / "ample.org, done" */
	CHECK(waitFor(tv, 3, "ample.org, done"));
	u = TVLinkAtCell(tv, 0, 2);
	CHECK_STR(u ? u : "", "https://example.org/osc");
	free(u);
	CHECK(TVLinkAtCell(tv, 0, 4) == NULL);	/* the blank after it */
	u = TVLinkAtCell(tv, 0, 10);		/* on three rows of a wrapped line */
	CHECK_STR(u ? u : "", "https://example.org/a_long/path?q=1");
	free(u);
	u = TVLinkAtCell(tv, 2, 4);
	CHECK_STR(u ? u : "", "https://example.org/a_long/path?q=1");
	free(u);
	CHECK(TVLinkAtCell(tv, 2, 5) == NULL);	/* the bracket opened before it */
	CHECK(TVLinkAtCell(tv, 2, 6) == NULL);	/* the sentence's end */
	u = TVLinkAtCell(tv, 3, 8);
	CHECK_STR(u ? u : "", "mailto:me@example.org");
	free(u);
	CHECK(TVLinkAtCell(tv, 3, 9) == NULL);	/* the comma after it */
	WMDestroyWidget(win);
}

static void button(int type, int x, int y, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMWidgetView(win);
	ev.button = Button1;
	ev.state = state;
	ev.x = x;
	ev.y = y;
	WMHandleEvent(&ev);
	WMProcessEvents(tScreen, 0);
}

static void motionState(int x, int y, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = MotionNotify;
	ev.window = WMWidgetView(win);
	ev.x = x;
	ev.y = y;
	ev.state = state;
	WMHandleEvent(&ev);
	WMProcessEvents(tScreen, 0);
}

static void writeFile(const char *dir, const char *name, const char *text, mode_t mode)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
		chmod(path, mode);
	}
}

/*
 * The hand over a link only with Ctrl held; Ctrl and a click open it with
 * the program of its scheme (mimeapps.list), the launcher standing in for
 * the full path of its Exec (as a nested session's Firefox)
 */
static void testOpenLink(void)
{
	char *cmd[] = { "/bin/sh", "-c", "printf 'see https://example.org/x ok'; sleep 5", NULL };
	char dir[] = "/tmp/wterm-test-XXXXXX", sub[160], opened[160], buf[256] = "";
	TermView *tv;
	FILE *f;
	int cw, ch, i, x, y;

	if (mkdtemp(dir) == NULL)
		return;
	snprintf(sub, sizeof(sub), "%s/applications", dir);
	mkdir(sub, 0700);
	snprintf(sub, sizeof(sub), "%s/launchers", dir);
	mkdir(sub, 0700);
	snprintf(opened, sizeof(opened), "%s/opened", dir);
	writeFile(dir, "applications/test-browser.desktop",
		  "[Desktop Entry]\nType=Application\nName=Browser\nExec=/nonexistent/test-browser %u\n"
		  "MimeType=x-scheme-handler/https;\n", 0644);
	writeFile(dir, "mimeapps.list", "[Default Applications]\nx-scheme-handler/https=test-browser.desktop\n", 0644);
	snprintf(buf, sizeof(buf), "#!/bin/sh\necho \"$1\" > %s\n", opened);
	writeFile(dir, "launchers/test-browser", buf, 0755);
	buf[0] = 0;
	setenv("XDG_CONFIG_HOME", dir, 1);
	setenv("XDG_CONFIG_DIRS", "/nonexistent", 1);
	setenv("XDG_DATA_HOME", "/nonexistent", 1);
	setenv("XDG_DATA_DIRS", dir, 1);
	WMSetLauncherOverrides(sub);

	tv = start(cmd, 30, 3);
	CHECK(tv != NULL);
	if (tv != NULL) {
		TVCellSize(tv, &cw, &ch);
		CHECK(waitFor(tv, 0, "see https://example.org/x ok"));
		x = 22 + 6 * cw + 1;
		y = 2 + ch / 2;
		motionState(x, y, 0);
		CHECK_INT(WMHeadlessCursor(WMScreenBackend(tScreen)), WCText);		/* no Ctrl: text */
		motionState(x, y, ControlMask);
		CHECK_INT(WMHeadlessCursor(WMScreenBackend(tScreen)), WCPointer);	/* Ctrl: the hand */
		keyEvent(KeyRelease, WK_Control_L, "", ControlMask);
		CHECK_INT(WMHeadlessCursor(WMScreenBackend(tScreen)), WCText);		/* let go */
		keyEvent(KeyPress, WK_Control_L, "", 0);
		CHECK_INT(WMHeadlessCursor(WMScreenBackend(tScreen)), WCPointer);	/* held, not moved */
		motionState(22 + 1 * cw + 1, y, ControlMask);
		CHECK_INT(WMHeadlessCursor(WMScreenBackend(tScreen)), WCText);		/* off the link */
		button(ButtonPress, x, y, ControlMask);
		button(ButtonRelease, x, y, ControlMask);
		for (i = 0; i < 300 && (f = fopen(opened, "r")) == NULL; i++)
			WMProcessEvents(tScreen, 10);
		if (f) {
			for (i = 0; i < 100 && fgets(buf, sizeof(buf), f) == NULL; i++) {
				WMProcessEvents(tScreen, 10);
				clearerr(f);
			}
			fclose(f);
		}
		CHECK_STR(buf, "https://example.org/x\n");
		WMDestroyWidget(win);
	}
	WMSetLauncherOverrides(NULL);
	unlink(opened);
	snprintf(buf, sizeof(buf), "rm -rf '%s'", dir);
	if (system(buf) != 0)
		fprintf(stderr, "%s left behind\n", dir);
}

static void typeText(const char *s)
{
	char one[2] = { 0, 0 };

	for (; *s; s++) {
		one[0] = *s;
		key((unsigned char)*s, one, 0);
	}
	WMProcessEvents(tScreen, 10);
}

/* what the search selected: the PRIMARY selection the view owns */
static Bool selectionIs(const char *want)
{
	char *got = WMHeadlessFetchSelection(WMScreenBackend(tScreen), WMSelectionPrimary, "text/plain");
	Bool same = got && strcmp(got, want) == 0;

	if (!same)
		fprintf(stderr, "selection \"%s\", wanted \"%s\"\n", got ? got : "(none)", want);
	free(got);
	return same;
}

/* a selection is of its text: it goes up with it as lines are written below, and its
 * highlight goes once the text is gone; what was copied stays */
static void testSelectionFollowsText(void)
{
	char *cmd[] = { "/bin/sh", "-c",
			"echo aaa; echo bbb; read x; echo 1; echo 2; echo 3; read x; printf '\\033[3J'; sleep 5", NULL };
	TermView *tv = start(cmd, 20, 4);
	int cw, ch;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 1, "bbb"));
	TVCellSize(tv, &cw, &ch);
	button(ButtonPress, 22 + cw / 2, 2 + ch + ch / 2, 0);	/* past the scroll bar on the left */
	motionState(22 + 2 * cw + cw / 2, 2 + ch + ch / 2, Button1Mask);
	button(ButtonRelease, 22 + 2 * cw + cw / 2, 2 + ch + ch / 2, Button1Mask);
	CHECK(TVCellSelected(tv, 1, 0) && TVCellSelected(tv, 1, 2));
	CHECK(selectionIs("bbb"));
	key(WK_Return, "\r", 0);
	CHECK(waitFor(tv, 2, "3"));	/* aaa, bbb and the empty row gone up: bbb on row -2 */
	CHECK_STR(rowText(tv, -2), "bbb");
	CHECK(TVCellSelected(tv, -2, 0) && TVCellSelected(tv, -2, 2));
	CHECK(!TVCellSelected(tv, 1, 0));
	/* the scrollback erased: no text, no highlight */
	key(WK_Return, "\r", 0);
	for (cw = 0; cw < 300 && vt_scrollback_count(TVTerminal(tv)) > 0; cw++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(vt_scrollback_count(TVTerminal(tv)), 0);
	CHECK(!TVCellSelected(tv, -2, 0) && !TVCellSelected(tv, 1, 0));
	CHECK(selectionIs("bbb"));
	WMDestroyWidget(win);
}

/* Ctrl+Shift+F: found as typed, up from the bottom, across a wrap, any case; Escape closes */
static void testFind(void)
{
	char *cmd[] = { "/bin/sh", "-c",
			"i=1; while [ $i -le 30 ]; do echo \"line $i\"; i=$((i+1)); done; "
			"echo 'the Alpha wraps around here'; echo end; sleep 5", NULL };
	TermView *tv = start(cmd, 20, 5);
	int i;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	CHECK(waitFor(tv, 3, "end"));
	key('F', "", ControlMask | ShiftMask);
	CHECK(TVFindShown(tv));
	typeText("line 1");	/* the last one up from the bottom: line 19 */
	CHECK(selectionIs("line 1"));
	CHECK(vt_line(TVTerminal(tv), -12)->cells[5].ch == '1');	/* "line 19" in the scrollback, now in sight */
	for (i = 0; i < 6; i++)
		key(WK_BackSpace, "", 0);
	typeText("ROUND H");	/* "...arou" / "nd here": across the wrap, any case */
	CHECK(selectionIs("round h"));
	typeText("x");
	CHECK(selectionIs("round h"));	/* not found: the selection as it was */
	key(WK_Escape, "", 0);
	CHECK(!TVFindShown(tv));
	WMDestroyWidget(win);
}

static char newWindowDir[256];

static void newWindowAsked(TermView *tv, const char *dir, void *data)
{
	(void)tv;
	(void)data;
	snprintf(newWindowDir, sizeof(newWindowDir), "%s", dir ? dir : "(none)");
}

/* OSC 133: from prompt to prompt, a command's output selected; OSC 7: a new window in the shell's folder */
static void testShellMarks(void)
{
	char *cmd[] = { "/bin/sh", "-c",
			"p() { printf '\\033]133;A\\007$ \\033]133;B\\007%s\\r\\n\\033]133;C\\007' \"$1\"; }; "
			"p one; i=1; while [ $i -le 8 ]; do echo \"one $i\"; i=$((i+1)); done; "
			"p two; echo 'two out'; echo; echo; echo; echo; "
			"printf '\\033]7;file:///tmp/x\\007\\033]133;A\\007$ '; sleep 5", NULL };
	TermView *tv = start(cmd, 20, 5);

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	/* 0 "$ one", 1-8 "one 1".."one 8", 9 "$ two", 10 "two out", 11-14 blank, 15 "$ ":
	 * the screen shows 11 to 15, 11 rows scrolled back */
	CHECK(waitFor(tv, 4, "$"));
	CHECK_INT(TVScrolledBack(tv), 0);
	key(WK_Up, "", ControlMask | ShiftMask);		/* the prompt of two at the top */
	CHECK_INT(TVScrolledBack(tv), 2);
	key(WK_Up, "", ControlMask | ShiftMask);		/* the one of one */
	CHECK_INT(TVScrolledBack(tv), 11);
	key(WK_Up, "", ControlMask | ShiftMask);		/* none before it: there still */
	CHECK_INT(TVScrolledBack(tv), 11);
	CHECK(TVSelectCommandOutput(tv, 3));	/* "one 3": the output of one, the prompt of two left out */
	CHECK(selectionIs("one 1\none 2\none 3\none 4\none 5\none 6\none 7\none 8"));
	CHECK(!TVSelectCommandOutput(tv, 0));	/* a prompt */
	key(WK_Down, "", ControlMask | ShiftMask);
	CHECK_INT(TVScrolledBack(tv), 2);
	CHECK(TVSelectCommandOutput(tv, 1));	/* "two out", the blank lines after it left out */
	CHECK(selectionIs("two out"));
	key(WK_Down, "", ControlMask | ShiftMask);		/* the last one, on the screen: the bottom */
	CHECK_INT(TVScrolledBack(tv), 0);
	TVSetNewWindowAction(tv, newWindowAsked, NULL);
	key('N', "", ControlMask | ShiftMask);
	CHECK_STR(newWindowDir, "/tmp/x");
	WMDestroyWidget(win);
}

static void textInput(int detail, const char *text, int cursor)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = TextInput;
	ev.window = WMWidgetView(win);
	ev.detail = detail;
	ev.string = text;
	ev.cursorBegin = ev.cursorEnd = cursor;
	WMHandleEvent(&ev);
	WMProcessEvents(tScreen, 0);
}

/* an input method: told the cursor's cell, its text composed shown only, the text written typed */
static void testInputMethod(void)
{
	char *cmd[] = { "/bin/sh", "-c", "stty raw -echo; printf 'ab'; head -c 6 | od -An -tx1 | tr -d ' \\n'", NULL };
	TermView *tv = start(cmd, 20, 3);
	int cw, ch, r[4];

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	TVCellSize(tv, &cw, &ch);
	CHECK(waitFor(tv, 0, "ab"));
	CHECK(WMHeadlessTextInput(WMScreenBackend(tScreen), r));
	CHECK_INT(r[0], 22 + 2 * cw);	/* the cell after "ab" (the scroll bar and the border before) */
	CHECK_INT(r[2], cw);
	CHECK_INT(r[3], ch);
	textInput(WMTextInputPreedit, "\xe3\x81\xab\xe3\x81\xbb", 6);	/* "にほ" being composed: not the program's */
	textInput(WMTextInputCommit, "\xe6\x97\xa5\xe6\x9c\xac", -1);	/* "日本" written */
	textInput(WMTextInputPreedit, "", -1);
	CHECK(waitFor(tv, 0, "abe697a5e69cac"));
	WMDestroyWidget(win);
}

static void b64(const unsigned char *in, size_t n, char *out)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;

	for (i = 0; i < n; i += 3) {
		unsigned v = (unsigned)in[i] << 16 | (i + 1 < n ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);

		*out++ = t[v >> 18 & 63];
		*out++ = t[v >> 12 & 63];
		*out++ = i + 1 < n ? t[v >> 6 & 63] : '=';
		*out++ = i + 2 < n ? t[v & 63] : '=';
	}
	*out = 0;
}

/* the kitty protocol's PNG (f=100) and zlib (o=z), read by libwings */
static void testKittyFormats(void)
{
	char *cmd[] = { "/bin/sh", "-c", "sleep 5", NULL };
	TermView *tv = start(cmd, 20, 4);
	RImage *img = RCreateImage(3, 2, False);
	unsigned char *png, z[64];
	size_t pngLen, i;
	char *buf, data[64];
	int w, h, cw, ch;
	const uint32_t *px;
	unsigned long a = 1, b = 0;
	static const unsigned char green[12] = { 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0 };

	CHECK(tv != NULL && img != NULL);
	if (tv == NULL || img == NULL)
		return;
	for (i = 0; i < 6; i++) {	/* yellow */
		img->data[i * 3] = 255;
		img->data[i * 3 + 1] = 255;
		img->data[i * 3 + 2] = 0;
	}
	png = RSavePNGToMemory(img, &pngLen);
	RReleaseImage(img);
	buf = malloc(pngLen * 2 + 64);
	strcpy(buf, "\033_Ga=T,f=100;");
	b64(png, pngLen, buf + strlen(buf));
	strcat(buf, "\033\\");
	vt_write(TVTerminal(tv), buf, strlen(buf));
	px = vt_image(TVTerminal(tv), vt_line(TVTerminal(tv), 0)->cells[0].image, &w, &h, &cw, &ch);
	CHECK_INT(w, 3);
	CHECK_INT(h, 2);
	CHECK_INT(px ? px[0] : 0, 0xffffff00);
	free(png);
	free(buf);
	/* RGB of 2 x 2, as a zlib stream of one block stored as it is */
	z[0] = 0x78;
	z[1] = 0x01;
	z[2] = 0x01;	/* the last block, stored */
	z[3] = 12;
	z[4] = 0;
	z[5] = (unsigned char)~12;
	z[6] = 0xff;
	memcpy(z + 7, green, 12);
	for (i = 0; i < 12; i++) {
		a = (a + green[i]) % 65521;
		b = (b + a) % 65521;
	}
	z[19] = (unsigned char)(b >> 8);
	z[20] = (unsigned char)b;
	z[21] = (unsigned char)(a >> 8);
	z[22] = (unsigned char)a;
	b64(z, 23, data);
	buf = malloc(256);
	snprintf(buf, 256, "\033[2;1H\033_Ga=T,f=24,o=z,s=2,v=2;%s\033\\", data);
	vt_write(TVTerminal(tv), buf, strlen(buf));
	free(buf);
	px = vt_image(TVTerminal(tv), vt_line(TVTerminal(tv), 1)->cells[0].image, &w, &h, &cw, &ch);
	CHECK_INT(w, 2);
	CHECK_INT(px ? px[3] : 0, 0xff00ff00);
	WMDestroyWidget(win);
}

/* wterm -show on the pty: the picture read by libwings, sent with the kitty
 * protocol, scaled down to the terminal's width; a file not read told */
static void testShowPictures(void)
{
	char dir[] = "/tmp/wterm-test-XXXXXX", file[160];
	char *cmd[] = { "./wterm", "-show", file, "/nonexistent.png", NULL };
	RImage *img;
	TermView *tv;
	const uint32_t *px = NULL;
	int i, j, r, w = 0, h = 0, cw = 0, ch = 0;

	if (mkdtemp(dir) == NULL)
		return;
	snprintf(file, sizeof(file), "%s/wide.png", dir);
	img = RCreateImage(1000, 50, True);
	CHECK(img != NULL);
	if (img == NULL)
		return;
	for (i = 0; i < 1000 * 50; i++) {	/* red, half transparent */
		img->data[i * 4] = 255;
		img->data[i * 4 + 1] = 0;
		img->data[i * 4 + 2] = 0;
		img->data[i * 4 + 3] = 128;
	}
	CHECK(RSaveImage(img, file, "PNG"));
	RReleaseImage(img);

	tv = start(cmd, 80, 6);
	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	for (i = 0; i < 300 && px == NULL; i++) {
		WMProcessEvents(tScreen, 10);
		px = vt_image(TVTerminal(tv), vt_line(TVTerminal(tv), 0)->cells[0].image, &w, &h, &cw, &ch);
	}
	CHECK(px != NULL);
	CHECK_INT(w, 80 * cw);
	CHECK_INT(h, 50 * 80 * cw / 1000);
	CHECK_INT(px ? px[0] : 0, 0x80800000);
	/* below the picture, in the language of the session: the file named */
	for (i = 0, r = -1; i < 300 && r < 0; i++) {
		WMProcessEvents(tScreen, 10);
		for (j = 0; j < 6 && r < 0; j++)
			if (strstr(rowText(tv, j), "/nonexistent.png"))
				r = j;
	}
	CHECK(r >= (h + ch - 1) / ch);
	CHECK(r >= 0 && strncmp(rowText(tv, r), "wterm: ", 7) == 0);
	WMDestroyWidget(win);
	unlink(file);
	rmdir(dir);
}

/* a frame of mode 2026 is painted when it ends; a part of a row painted
 * meanwhile (the cursor's cell) leaves the row to paint */
static void testSynchronizedFrame(void)
{
	char *cmd[] = { "/bin/sh", "-c", "printf '\\033[?2026habc'; sleep 1; printf '\\033[?2026l'; sleep 5", NULL };
	TermView *tv = start(cmd, 20, 4);
	int cw, ch, i;

	CHECK(tv != NULL);
	if (tv == NULL)
		return;
	TVCellSize(tv, &cw, &ch);
	CHECK(waitFor(tv, 0, "abc"));
	CHECK_INT(vt_synchronized(TVTerminal(tv)), 1);
	/* before the frame's time is over (SYNC_TIMEOUT) */
	WMRedisplayViewRect(TVView(tv), (int)WMGetViewSize(TVView(tv)).width - 2 - 2 * cw, 2, (unsigned)cw,
			    (unsigned)ch);	/* a cell of the text (the scroll bar is on the left) */
	for (i = 0; i < 3; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(vt_line(TVTerminal(tv), 0)->dirty, 1);
	for (i = 0; i < 300 && vt_synchronized(TVTerminal(tv)); i++)
		WMProcessEvents(tScreen, 10);
	for (i = 0; i < 5; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(vt_line(TVTerminal(tv), 0)->dirty, 0);
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();
	RUN(testOutput);
	RUN(testKeys);
	RUN(testKittyKeys);
	RUN(testKittyFlags);
	RUN(testSynchronizedFrame);
	RUN(testLinks);
	RUN(testOpenLink);
	RUN(testFind);
	RUN(testSelectionFollowsText);
	RUN(testShellMarks);
	RUN(testInputMethod);
	RUN(testKittyFormats);
	RUN(testShowPictures);
	RUN(testPasteImage);
	RUN(testHoverReports);
	RUN(testShiftRightReported);
	RUN(testScrollback);
	RUN(testUnicodeZoomAndScale);
	RUN(testScrollerAutoHide);
	RUN(testOverlayScrollBar);
	RUN(testApplyConfig);
	RUN(testSystemScrollBar);
	RUN(testBlinkingText);
	tCloseScreen();
	return testsDone();
}
