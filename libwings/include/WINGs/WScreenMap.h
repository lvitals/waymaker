/*
 * WScreenMap.h -- the monitors drawn as they are placed, their windows on them
 *
 * A widget for choosing what to capture or to share: each monitor a bezel
 * around a miniature of what it shows, its name and its size under it,
 * placed as the layout has them. The monitor chosen is lit and the others
 * dimmed; a window chosen is lit over the dimmed screen: its part of the
 * miniature when it is on the screen, else drawn alone (covered, on
 * another workspace) from the image the program gives for it. Without
 * miniatures the windows are drawn as boxes, a title bar and their icon,
 * as they are stacked. The colors are the theme's, so it reads on a dark
 * theme as on a light one.
 *
 * A click on a window chooses it, elsewhere on a monitor the monitor
 * (each when allowed); the action is called then, the double action on a
 * double click. It grows with the box it is in.
 *
 * Coordinates are the layout's, in logical pixels. The windows are given
 * the one in front first.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WSCREENMAP_H_
#define _WSCREENMAP_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

typedef struct W_ScreenMap WMScreenMap;

typedef enum {
	WMScreenMapNothing,	/* nothing chosen: every monitor lit */
	WMScreenMapMonitor,
	WMScreenMapWindow
} WMScreenMapChoice;

/* the image of a window alone, asked the first time it is lit; NULL: none (asked no more) */
typedef RImage *WMScreenMapWindowImageProc(int window, void *data);

WMScreenMap *WMCreateScreenMap(WMWidget *parent);

/* a monitor: where it is in the layout, its mode in pixels of the device (0: the logical
 * size), what it shows (taken by the map, may be NULL); its index */
int WMAddScreenMapMonitor(WMScreenMap *map, const char *name, int x, int y, int width, int height,
			  int pixelWidth, int pixelHeight, RImage *miniature);
/* a window: its box in the layout, shown (on the screen now), its icon (retained, may be
 * NULL); its index */
int WMAddScreenMapWindow(WMScreenMap *map, int x, int y, int width, int height, Bool shown, WMPixmap *icon);
int WMGetScreenMapMonitorCount(WMScreenMap *map);
int WMGetScreenMapWindowCount(WMScreenMap *map);

void WMSetScreenMapWindowImageProc(WMScreenMap *map, WMScreenMapWindowImageProc *proc, void *data);

/* what a click may choose (both at first) */
void WMSetScreenMapClickable(WMScreenMap *map, Bool monitors, Bool windows);

void WMSetScreenMapChoice(WMScreenMap *map, WMScreenMapChoice choice, int index);
/* *index: the monitor's or the window's, -1 for nothing */
WMScreenMapChoice WMGetScreenMapChoice(WMScreenMap *map, int *index);

/* called when a click changed the choice; the double action on a double click (after it) */
void WMSetScreenMapAction(WMScreenMap *map, WMAction *action, void *data);
void WMSetScreenMapDoubleAction(WMScreenMap *map, WMAction *action, void *data);

/*
 * A panel that asks which monitor or window to share (a screen cast): the
 * map above, a list of the monitors and one of the windows (by their
 * title and icon, the one in front first), Cancel and Share. Only the
 * kinds allowed are offered. It runs on its own until it is answered:
 * the program's monitors, windows and images given by the caller.
 */
typedef struct WMSourceMonitor {
	const char *name, *description;
	int x, y, width, height;	/* logical, in the layout */
	int pixelWidth, pixelHeight;
	RImage *miniature;	/* taken; may be NULL */
} WMSourceMonitor;

typedef struct WMSourceWindow {
	const char *title, *appId;
	int x, y, width, height;
	Bool shown;
} WMSourceWindow;

typedef struct WMSourceChoice {
	WMScreenMapChoice kind;	/* WMScreenMapNothing: cancelled */
	int index;
	Bool cursor;	/* the pointer in the picture */
} WMSourceChoice;

#define WMSourceAllowMonitors 1
#define WMSourceAllowWindows 2

/* runs the panel on scr until it is answered; preselect: the kind and index chosen at first
 * (WMScreenMapNothing: the first allowed); title: the window's (NULL: "Share the Screen") */
WMSourceChoice WMRunSourceChooser(WMScreen *scr, const char *title, const char *appName,
				  const WMSourceMonitor *monitors, int nmonitors,
				  const WMSourceWindow *windows, int nwindows, int allow,
				  WMScreenMapChoice preselect, int preselectIndex, Bool cursor,
				  WMScreenMapWindowImageProc *windowImage, void *data);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
