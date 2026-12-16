/*
 * testui.h -- helpers for driving widgets through the headless backend
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_TESTUI_H
#define WINGS_TESTUI_H

#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static WMScreen *tScreen;

static inline WMScreen *tOpenScreen(void)
{
	/* no installed fonts unless a test asks for them: results do not depend on the machine */
	if (getenv("WINGS_TEST_FONTS") == NULL) {
		setenv("XDG_DATA_HOME", "/nonexistent", 1);
		setenv("XDG_DATA_DIRS", "/nonexistent", 1);
	}
	/* nor the user's defaults: WMGLOBAL may hold a theme's colors (WidgetBackColor...);
	 * WINGS_TEST_CONFIG: a directory of the test's own */
	setenv("XDG_CONFIG_HOME", getenv("WINGS_TEST_CONFIG") ? getenv("WINGS_TEST_CONFIG") : "/nonexistent", 1);
	setenv("XDG_CONFIG_DIRS", "/nonexistent", 1);
	WMInitializeApplication("WINGsTest", NULL, NULL);
	/* the drawings checked are the classic look's: the soft look (the default when unset) only where a test asks */
	if (WMGetStandardUserDefaults())
		WMSetUDStringForKey(WMGetStandardUserDefaults(), "classic", "InterfaceStyle");
	tScreen = WMCreateScreen(WMCreateHeadlessBackend(800, 600));
	WMSetBalloonEnabled(tScreen, False);
	return tScreen;
}

/* an icon of the Waymaker icons of this tree (../themes), by its path there: the tests read
 * nothing installed */
static inline const char *tThemeIcon(const char *path)
{
	static char file[4096];
	char cwd[2048];

	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return path;
	snprintf(file, sizeof(file), "%s/../themes/share/icons/Waymaker/%s", cwd, path);
	return file;
}

static inline void tCloseScreen(void)
{
	WMReleaseApplication();
	tScreen = NULL;
}

/* position of a widget inside its top level */
static inline WMPoint tPos(WMWidget *w)
{
	WMView *view = WMWidgetView(w), *top = WMGetViewTopLevel(view);
	WMPoint p = WMGetViewScreenPosition(view), t = WMGetViewPosition(top);

	p.x -= t.x;
	p.y -= t.y;
	return p;
}

static inline void tSend(WMWidget *w, int type, int x, int y, unsigned button, unsigned state)
{
	WMEvent ev;
	WMPoint p = tPos(w);

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = WMGetViewTopLevel(WMWidgetView(w));
	ev.x = p.x + x;
	ev.y = p.y + y;
	ev.button = button;
	ev.state = state;
	WMHandleEvent(&ev);
}

static inline void tMotion(WMWidget *w, int x, int y, unsigned state)
{
	tSend(w, MotionNotify, x, y, 0, state);
}

static inline void tPress(WMWidget *w, int x, int y, unsigned button)
{
	tMotion(w, x, y, 0);
	tSend(w, ButtonPress, x, y, button, 0);
}

static inline void tRelease(WMWidget *w, int x, int y, unsigned button)
{
	tSend(w, ButtonRelease, x, y, button, Button1Mask << (button - 1));
}

static inline void tClick(WMWidget *w, int x, int y)
{
	tPress(w, x, y, Button1);
	tRelease(w, x, y, Button1);
}

static inline void tDrag(WMWidget *w, int x0, int y0, int x1, int y1)
{
	int i;

	tPress(w, x0, y0, Button1);
	for (i = 1; i <= 8; i++)
		tMotion(w, x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8, Button1Mask);
	tRelease(w, x1, y1, Button1);
}

/* keys go to the window with keyboard focus (or `window` if given) */
static inline void tKey(WMWidget *window, unsigned keysym, const char *text, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.window = window ? WMGetViewTopLevel(WMWidgetView(window)) : NULL;
	ev.keysym = keysym;
	ev.state = state;
	if (text)
		snprintf(ev.text, sizeof(ev.text), "%s", text);
	WMHandleEvent(&ev);
	ev.type = KeyRelease;
	WMHandleEvent(&ev);
}

/* types UTF-8 text, one key event per character */
static inline void tType(WMWidget *window, const char *text)
{
	while (*text) {
		char buf[8];
		int n = wutf8_next(text, strlen(text));
		unsigned cp;

		wutf8_decode(text, strlen(text), &cp);
		memcpy(buf, text, (size_t)n);
		buf[n] = 0;
		tKey(window, cp < 0x100 ? cp : 0x01000000 + cp, buf, 0);
		text += n;
	}
}

/* repaint, then read a pixel of a widget, as 0xRRGGBB (alpha dropped) */
static inline unsigned long tPixel(WMWidget *w, int x, int y)
{
	WMView *view = WMWidgetView(w);
	WMSurface *s = W_ViewSurface(view);
	WMPoint p = tPos(w);

	WMFlushScreen(WMWidgetScreen(w));
	return (unsigned long)(WMHeadlessPixel(s, p.x + x, p.y + y) & 0xffffff);
}

/* number of pixels of a widget that differ from `rgb` */
static inline int tCountNot(WMWidget *w, unsigned long rgb)
{
	unsigned x, y;
	int n = 0;

	WMFlushScreen(WMWidgetScreen(w));
	for (y = 0; y < WMWidgetHeight(w); y++)
		for (x = 0; x < WMWidgetWidth(w); x++)
			if (tPixel(w, (int)x, (int)y) != rgb)
				n++;
	return n;
}

static inline void tSnapshot(WMScreen *scr, const char *file)
{
	RImage *img;

	WMFlushScreen(scr);
	img = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	if (img) {
		RSaveImage(img, file, "PNG");
		RReleaseImage(img);
	}
}

#define GRAY 0xaeaaaeUL
#define WHITE 0xffffffUL
#define BLACK 0x000000UL
#define DARK 0x515551UL

#endif
