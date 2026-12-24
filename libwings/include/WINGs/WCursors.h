/*
 * WCursors.h -- the pointer's images of Waymaker, drawn by libwings
 *
 * Every cursor of the cursor-shape protocol: the arrow, the hand, the text,
 * the wait, the resize arrows and the others, drawn from vectors at any size: a
 * white body with a dark edge and a soft shadow, the badges in color
 * (help blue, copy green, not-allowed red); for dark themes a black body
 * with a light edge, the colors the same. wait and progress turn
 * (frames). WMWriteCursorTheme writes them as an Xcursor theme (the
 * format compositors and toolkits read), with their older names
 * linked to them; WMRenderCursor gives one image, for a program that
 * draws its own pointer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCURSORS_H_
#define _WCURSORS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <wraster.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the cursors drawn, by their name: 0 .. WMCursorCount() - 1 */
int WMCursorCount(void);
const char *WMCursorName(int index);
/* its frames (1 when it does not move) and the milliseconds each shows */
int WMCursorFrames(const char *name, int *delay);
/*
 * One frame of the cursor of that name, or of an older name linked to
 * it, at size x size pixels, RGBA, dark or light; its hot spot in *hotX,
 * *hotY. NULL: no such cursor.
 */
RImage *WMRenderCursor(const char *name, int size, int frame, int dark, int *hotX, int *hotY);
/* the name an older name stands for; the name itself when it is one */
const char *WMCursorCanonicalName(const char *name);
/*
 * The theme in dir (an icon theme's cursors directory): a file for each
 * cursor at each of the sizes, the other names linked to it. 0 when it
 * could not be written.
 */
int WMWriteCursorTheme(const char *dir, const int *sizes, int nsizes, int dark);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
