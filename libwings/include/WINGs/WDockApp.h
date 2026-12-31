/*
 * WDockApp.h -- the host a dockapp runs in, for any program
 *
 * A dockapp draws its picture on a Canvas and, over it, text with libwings
 * fonts. The host opens the libwings screen and a dockapp window
 * (WMCreateDockAppWindow): on Waymaker (or any compositor
 * offering zwlmaker_icon_manager_v1), its surface is the content of a tile of the
 * Dock, sized by the compositor (56 pixels in a 64 pixel tile); elsewhere
 * it is a small window. The host repaints it when asked, runs the
 * dockapp's timer and passes the pointer on. Escape or Q quits.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCKAPP_H_
#define _WDOCKAPP_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WCanvas.h>
#include <WINGs/WDockLook.h>

#include <WINGs/WINGs.h>

#define DOCKAPP_SIZE 60	/* the content of a 64 pixel tile of the Dock (all but its bevel) */

typedef struct DockApp DockApp;

typedef struct DockAppSpec {
	const char *name;	/* application name and app_id, e.g. "WayClock" */
	const char *title;	/* in English, N_("Clock"): shown in the language of the session, which may change */
	unsigned width, height;	/* 0: DOCKAPP_SIZE (the compositor may choose another) */
	int window;	/* an ordinary resizable window instead of a tile of the Dock */

	/* draws the picture; the canvas has the size of the window */
	void (*draw)(DockApp *app, Canvas *cv, void *data);
	/* optional: draws over the picture (text), in window coordinates */
	void (*overlay)(DockApp *app, WMPainter *p, unsigned width, unsigned height,
			void *data);
	/* optional: the pointer moved, x and y from 0 to 1 over the dockapp, beyond
	 * outside it (in the Dock of Waymaker the pointer anywhere) */
	void (*pointer)(DockApp *app, double x, double y, void *data);
	/* optional: a button pressed on the dockapp (1 left, 2 middle, 3 right), x and y from 0 to 1 */
	void (*button)(DockApp *app, unsigned button, double x, double y, void *data);
	/* optional: called every interval_ms (on the full second with align_second) */
	void (*tick)(DockApp *app, void *data);
	int interval_ms;
	int align_second;

	void *data;
	/*
	 * optional: its defaults domain ($XDG_CONFIG_HOME/waymaker/<name>) changed on
	 * disk, WPrefs or the Dock's menu chose another look or face: read again
	 * what it keeps there (WMSynchronizeUserDefaults has the file read again).
	 * dockapp_look() is already the new look, the picture is drawn again after
	 */
	void (*settings_changed)(DockApp *app, void *data);
} DockAppSpec;

/*
 * runs the dockapp until it quits; returns the exit status. With
 * WMDOCKAPP_RENDER=DIR in its environment it draws its previews instead (the
 * cards of WPrefs' Appearance): one tick, then draw for each line of
 * DIR/looks ("SIZE;Palette=...;Digits=...;View=..."), into DIR/N.argb,
 * on no display and saving nothing; "done" on its output
 */
int dockapp_run(int *argc, char **argv, const DockAppSpec *spec);
/* asks for a repaint */
void dockapp_redraw(DockApp *app);
void dockapp_quit(DockApp *app);
WMScreen *dockapp_screen(DockApp *app);
/*
 * the look chosen for the dockapp (WDockLook.h): its palette and digits,
 * kept in its defaults domain (named after spec->name) and followed as it
 * changes; the default before dockapp_run and for the tests
 */
const WMDockLook *dockapp_look(void);
/* the screen of the dockapp running, whose system font draws the look's Text digits; NULL before dockapp_run */
WMScreen *dockapp_look_screen(void);
/* the defaults of its domain, shared with the host (it reads them again when they change) */
WMUserDefaults *dockapp_defaults(const char *name);

/*
 * A window of the dockapp's own (wayclock's calendar of the month): a
 * canvas drawn as the dockapp's, its buttons and keys. Closing it hides it;
 * it cannot be minimized: in the Dock it belongs to the dockapp's tile, a
 * click there brings it back.
 */
typedef struct DockWindow DockWindow;

typedef struct DockWindowSpec {
	const char *name;	/* app_id of the window */
	const char *title;	/* in English (N_): shown in the language of the session */
	unsigned width, height;	/* at first, and the smallest */
	int resizable;	/* the picture follows the size; fixed otherwise */
	int fullscreen;	/* the whole screen, no frame (width and height only until it is shown) */
	void (*draw)(DockWindow *w, Canvas *cv, void *data);	/* paints every pixel (not cleared before) */
	/* optional: x and y in pixels of the canvas; true when taken (a wheel not taken scrolls) */
	int (*button)(DockWindow *w, unsigned button, int x, int y, void *data);
	/* optional: a key (WK_Left...); true when taken. Escape not taken hides the window */
	int (*key)(DockWindow *w, unsigned keysym, void *data);
	void *data;
	/* optional: the pointer moved with the left button held (pressed on the window),
	 * x and y in pixels of the canvas; released: the button let go there */
	void (*drag)(DockWindow *w, int x, int y, int released, void *data);
	/*
	 * optional: the size what it shows needs (view units), for the window
	 * full_w x full_h, avail_w x avail_h of it left beside the scrollers, at
	 * zoom; more than avail: a scroller, the picture that large (the canvas
	 * tells the window around it: frameWidth, frameHeight). NULL: the picture
	 * is the window's size, never scrolled.
	 */
	void (*content_size)(DockWindow *w, unsigned full_w, unsigned full_h, unsigned avail_w, unsigned avail_h,
			     double zoom, unsigned *need_w, unsigned *need_h, void *data);
	/*
	 * optional: the largest zoom that still changes the picture of width x
	 * height (pixels of the canvas); Ctrl + stops there and the drawing gets
	 * no more. NULL: the steps of libwings, up to 4.
	 */
	double (*max_zoom)(DockWindow *w, unsigned width, unsigned height, void *data);
	/* optional: the list of dockwindow_set_list moved (its scroller, the wheel over it): first is the
	 * first row to show now */
	void (*list_scroll)(DockWindow *w, int first, void *data);
} DockWindowSpec;

DockWindow *dockwindow_create(DockApp *app, const DockWindowSpec *spec);
/* a fullscreen window (spec->fullscreen) on the monitor output, from 1 */
DockWindow *dockwindow_create_on_output(DockApp *app, const DockWindowSpec *spec, int output);
/* the monitors of the screen */
int dockapp_output_count(DockApp *app);
void dockwindow_show(DockWindow *w);
void dockwindow_hide(DockWindow *w);
void dockwindow_destroy(DockWindow *w);
int dockwindow_visible(DockWindow *w);
void dockwindow_redraw(DockWindow *w);
/*
 * only a part of the picture changed (an animation), in pixels of the canvas:
 * draw is called with dockwindow_partial() true and the picture as it was
 * left, to draw that part alone. When all of it is to be drawn (also a new
 * size, a zoom) dockwindow_partial() is false
 */
void dockwindow_redraw_rect(DockWindow *w, double x, double y, double width, double height);
int dockwindow_partial(DockWindow *w);
/* its size now */
void dockwindow_size(DockWindow *w, unsigned *width, unsigned *height);
/* the zoom of its content (Ctrl + / Ctrl - / Ctrl 0), as canvas_zoom() of its canvas: no more than max_zoom */
double dockwindow_zoom(DockWindow *w);
/*
 * A list in the picture that shows visible of its total rows from first on:
 * a scroller at the side of its panel the system's (ScrollerPosition) is on
 * (x, y, width, height in pixels of the canvas), over it and hidden until the
 * pointer comes near or the list moves, or always shown (ScrollerVisibility),
 * and the wheel over the panel moves it (spec->list_scroll). Called from the
 * drawing, drawn again when those change; all rows visible: no scroller.
 */
void dockwindow_set_list(DockWindow *w, double x, double y, double width, double height, int first, int visible,
			 int total);
/* the room at the side of the list's panel its scroller takes, a gap before the text included
 * (pixels of the canvas): the text keeps out of it when the list scrolls */
double dockwindow_list_room(DockWindow *w);
/* that side is the left (else the right) */
int dockwindow_list_left(DockWindow *w);
/* what Ctrl C copies in it (and the primary selection); NULL: nothing */
void dockwindow_set_selection(DockWindow *w, const char *text);

/* text with a one pixel outline, as the graphs' labels */
void dockapp_outlined_string(WMPainter *p, WMFont *font, WMColor *fill, WMColor *outline,
			     int x, int y, const char *text);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
