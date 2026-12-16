/*
 * WDock.h -- the look of Window Maker's docks, for any program
 *
 * The tiles of the Dock, of the Workspaces Dock (the Clip) and of the
 * appicons drawn into premultiplied ARGB pixels, as Waymaker draws them, so
 * that another dock, a launcher or a test shows the same thing:
 *
 *   WMPaintDockTile    a tile: IconBack of the style (or Window Maker's
 *                      gradient), raised or sunken, the icon in the middle
 *                      with an optional dark outline, Window Maker's dots,
 *                      the running mark
 *   WMPaintClipTile    the Clip: the paper clip (Classic) or the
 *                      workspaces as a grid (Grid), the cut corners with
 *                      their arrows, the workspace's number and name
 *   WMPaintIconOutline a light dark line around an icon's shape, so that a
 *                      pale icon shows on a light tile
 *
 * and the pictures they use: the paper clip and the GNUstep logo of the
 * main tile, as pixmaps of any size. The motion of the docks' effects is
 * in WEffects.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCK_H_
#define _WDOCK_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <stdint.h>

#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* how a tile shows */
enum {
	WMTileHover = 1,	/* lighter: the pointer over it */
	WMTilePressed = 2,	/* sunken, the icon a pixel down: clicked, or its application starting */
	WMTileNotRunning = 4,	/* Window Maker's three dots: docked, not running */
	WMTileRunningMark = 8,	/* a line under the icon: an appicon of a running application */
	WMTileDimmed = 16,	/* the icon half transparent: a tile being dragged */
	WMTileRunningDot = 32,	/* one dot: docked and running */
	WMTileOutline = 128,	/* a dark line around the icon (WMPaintIconOutline) */
	WMTileActive = 256,	/* its application has the focus: its running mark in the accent color (alone: a line around) */
	WMTileRunningOutline = 512,	/* a running application: a line around the icon inside the tile */
	WMTileNotRunningLine = 1024,	/* docked, not running: a long line under the icon (instead of the three dots) */
	/* an outer corner of the dock's whole shape (no tile beside it there, nor the screen's edge):
	 * rounded in the soft look (InterfaceStyle = modern), square in the classic look */
	WMTileRoundTopLeft = 2048,
	WMTileRoundTopRight = 4096,
	WMTileRoundBottomLeft = 8192,
	WMTileRoundBottomRight = 16384
};

/*
 * A size x size tile into pixels (stride in bytes), the icon (NULL: none)
 * in its middle. The tile's edges and dots take tones that show on its
 * back, light or dark, unless the widgets have Window Maker's own gray.
 */
void WMPaintDockTile(WMScreen *scr, uint32_t *pixels, int size, size_t stride, WMPixmap *icon, int flags);

/* the dark line around icon placed at (x, y) of a width x height picture, under where it goes */
void WMPaintIconOutline(WMScreen *scr, uint32_t *pixels, int width, int height, size_t stride, WMPixmap *icon,
			int x, int y, float opacity);

typedef enum {
	WMClipClassic,	/* Window Maker's paper clip */
	WMClipGrid	/* the workspaces as squares, the current one filled */
} WMClipStyle;

typedef struct {
	WMClipStyle style;
	int workspace;	/* the current one, from 0 */
	int count;	/* how many there are (Grid) */
	const char *name;	/* of the current workspace, shown along the bottom when showName */
	Bool showName;
	int pushed;	/* 0, 1: the next workspace's corner held, 2: the previous one's */
	RColor titleColor;	/* the number, the name and the arrows */
	WMFont *font;	/* NULL: the bold system font of 10 pixels */
	int flags;	/* WMTileHover, WMTilePressed */
} WMClipTile;

void WMPaintClipTile(WMScreen *scr, uint32_t *pixels, int size, size_t stride, const WMClipTile *clip);

/* the workspaces as the Grid Clip shows them (one square each, the current one filled), alone: size x size,
 * transparent around, for a picture of how many there are */
WMPixmap *WMCreateWorkspaceGridPixmap(WMScreen *scr, int size, int current, int count, const RColor *color);

/* the paper clip, size x size, sharp at any size (an SVG drawn for it) */
WMPixmap *WMCreateClipIconPixmap(WMScreen *scr, int size);

/* the main tile's picture: the "waymaker" icon (installed with Waymaker), else the GNUstep logo of Window Maker */
WMPixmap *WMCreateDockLogoPixmap(WMScreen *scr, int size);

/* the room an icon takes on a tile of size: 48 of 64 */
int WMDockIconSize(int tileSize);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
