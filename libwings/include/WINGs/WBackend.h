/*
 * WBackend.h -- display backends of libwings
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * libwings draws every top level view (window, panel, menu, balloon, drag
 * icon) into a WMSurface: a CPU buffer of premultiplied ARGB32 pixels, the
 * layout of WL_SHM_FORMAT_ARGB8888. A backend shows those buffers and feeds
 * input back through WMHandleEvent(). Two kinds are planned:
 *
 *   embedded  the Waymaker compositor puts each surface in its scene graph
 *   client    a Wayland client (wl_shm + xdg-shell)
 *
 * The headless backend below keeps everything in memory. It is complete:
 * tests and tools use it to drive widgets and inspect pixels.
 */
#ifndef _WBACKEND_H_
#define _WBACKEND_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stdint.h>
#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	WMSurfaceToplevel,	/* WMWindow */
	WMSurfacePanel,	/* WMWindow with an owner (transient) */
	WMSurfacePopup,	/* menus: positioned relative to `parent` */
	WMSurfaceTooltip,	/* balloons */
	WMSurfaceDragIcon,
	WMSurfaceMenu,	/* a torn off menu: a toplevel without decorations, above its owner */
	WMSurfaceDockApp,	/* a dockapp: a tile of the Dock (zwlmaker_icon_manager_v1), else a toplevel */
	WMSurfaceAttachedMenu	/* a torn off menu kept over its window (WMSetMenusTearOffInside): placed and
				 * moved by the program, relative to that window, whatever the compositor */
} WMSurfaceKind;

typedef struct WMSurface {
	WMBackend *backend;
	WMView *view;	/* the top level view drawn into it */
	WMSurfaceKind kind;
	struct WMSurface *parent;	/* owner for panels and popups */
	int x, y;	/* screen position (requested; the backend may ignore it) */
	unsigned width, height;	/* logical pixels */
	double scale;	/* device pixels per logical pixel (1 unless the backend sets it) */
	unsigned pixelWidth, pixelHeight;	/* W_ScaledLength() of width and height */
	unsigned stride;	/* in device pixels */
	uint32_t *pixels;	/* premultiplied ARGB32, pixelWidth x pixelHeight, allocated by the backend */
	char *title;
	Bool mapped;
	int level;
	unsigned minWidth, minHeight, maxWidth, maxHeight;
	Bool docked;	/* WMSurfaceDockApp: shown as a tile of the Dock (set by the backend) */
	Bool followsPointer;	/* WMSurfaceDockApp: told where the pointer is outside it too */
	Bool fullscreen;	/* asked for the whole output, without a frame */
	int boundsWidth, boundsHeight;	/* the most the compositor has room for (configure_bounds); 0: not said */
	int fullscreenOutput;	/* the output of a fullscreen surface, from 1; 0: the compositor chooses */
	unsigned fullscreenAsked;	/* one more each time a program asks for that output: asked of the compositor again */
	char *foreignParent;	/* a window of another client this one is the dialog of (an xdg-foreign handle) */
	Bool titled, closable;	/* windows: a title bar (WMTitledWindowMask), a close button in it (WMClosableWindowMask) */
	Bool fixedSize;	/* windows: one size (WMSetWindowFixedSize), its smallest and largest the same; not maximized */
	/*
	 * A popup that points at something (a balloon at its view): that
	 * rectangle, in the root coordinates of x and y; width 0 when none.
	 * The popup goes under it, its left anchorOffset from the anchor's,
	 * over it when there is no room under, slid along to stay on the
	 * output; the backend tells where it went by x and y.
	 */
	WMRect anchor;
	int anchorOffset;
	void *backendData;
} WMSurface;

typedef struct WMBackendOps {
	const char *name;
	void (*destroy)(WMBackend *backend);
	void (*getScreenSize)(WMBackend *backend, unsigned *width, unsigned *height);

	/* allocate surface->pixels for surface->width x surface->height */
	Bool (*createSurface)(WMBackend *backend, WMSurface *surface);
	void (*destroySurface)(WMBackend *backend, WMSurface *surface);
	/* reallocate the buffer; contents need not be preserved */
	Bool (*resizeSurface)(WMBackend *backend, WMSurface *surface, unsigned width,
			      unsigned height);
	void (*moveSurface)(WMBackend *backend, WMSurface *surface, int x, int y);
	void (*mapSurface)(WMBackend *backend, WMSurface *surface, Bool mapped);
	void (*raiseSurface)(WMBackend *backend, WMSurface *surface);
	void (*lowerSurface)(WMBackend *backend, WMSurface *surface);
	void (*updateSurfaceInfo)(WMBackend *backend, WMSurface *surface);	/* title, hints */
	/* new content is in surface->pixels; damage in surface coordinates */
	void (*present)(WMBackend *backend, WMSurface *surface, WMRect damage);
	void (*setCursor)(WMBackend *backend, WMSurface *surface, WMCursorShape cursor);
	void (*bell)(WMBackend *backend);

	/*
	 * Waits up to timeout_ms (-1: forever, 0: poll) for input, delivering
	 * each event with WMHandleEvent(). Returns True if anything was
	 * delivered. A backend with a file descriptor may instead register it
	 * with WMAddInputHandler() and return False here.
	 */
	Bool (*dispatch)(WMBackend *backend, int timeout_ms);
	/*
	 * Number of events ready to be dispatched. NULL for backends tied to a
	 * live connection, where more input may always come. A backend that
	 * implements it and returns 0 can never produce input again by itself,
	 * so a modal loop waiting on it ends instead of blocking forever.
	 */
	int (*pendingEvents)(WMBackend *backend);

	/* data transfer with other clients; NULL when not supported */
	void (*setSelection)(WMBackend *backend, WMSelectionType selection, WMArray *mimeTypes);
	void (*clearSelection)(WMBackend *backend, WMSelectionType selection);
	/* asynchronous: the backend calls W_DeliverSelectionData() when done */
	Bool (*requestSelection)(WMBackend *backend, WMSelectionType selection,
				 const char *mimeType, void *request);

	/* color of the screen at a point (color panel picker); NULL if unsupported */
	Bool (*grabScreenColor)(WMBackend *backend, int x, int y, RColor *color);

	/* lets the compositor move the surface with the pointer (the button is down);
	 * NULL: the toolkit moves it itself */
	void (*beginMove)(WMBackend *backend, WMSurface *surface);

	/* the compositor's own keys go to the surface while inhibit is True (capturing a
	 * key binding: keyboard-shortcuts-inhibit); NULL if unsupported */
	void (*inhibitShortcuts)(WMBackend *backend, WMSurface *surface, Bool inhibit);

	/* a drag: the compositor carries it from its first move (types offered, the
	 * icon as ARGB pixels with its hotspot), shows its icon and gives it to the
	 * windows under it, the program's own too (W_DragExternalEnter...); the toolkit
	 * is asked for the data (W_DragFetchExternal) and told the end
	 * (W_DragExternalEnded). NULL: the drag stays inside the program, its icon a
	 * view of its own */
	Bool (*startDrag)(WMBackend *backend, WMSurface *origin, WMArray *types, const uint32_t *pixels,
			  unsigned width, unsigned height, int hotX, int hotY);

	/* the outputs (monitors) a fullscreen surface can be put on; NULL: one */
	int (*outputCount)(WMBackend *backend);

	/* the box of the output (monitor) at a point of the screen, or the nearest one:
	 * menus and balloons stay on the monitor they open on. NULL or False: the
	 * whole screen is one */
	Bool (*outputArea)(WMBackend *backend, int x, int y, WMRect *area);

	/* a text field of the surface takes the keys (active) at x, y, width x height of the
	 * surface, or no more: text-input-v3, so that a virtual keyboard comes. NULL if
	 * unsupported */
	void (*textInput)(WMBackend *backend, WMSurface *surface, Bool active, int x, int y, int width,
			  int height);
	/* the next toplevel shown asks to be activated with token (xdg_activation_v1); NULL: unsupported */
	void (*setActivationToken)(WMBackend *backend, const char *token);
	/*
	 * The last picture of the surface not shown yet: its next one waits,
	 * the changes adding up, and the backend flushes the screen when the
	 * compositor is ready (so a view changing with every pointer motion is
	 * painted once a frame, not once a motion). NULL: never busy
	 */
	Bool (*surfaceBusy)(WMBackend *backend, WMSurface *surface);
} WMBackendOps;

struct W_Backend {
	const WMBackendOps *ops;
	WMScreen *screen;	/* set by WMCreateScreen */
	void *data;
};

/* Called by a backend whose screen changed size (outputs added, removed, resized). */
void WMScreenSizeChanged(WMScreen *scr);
/* Called by a backend that answers requestSelection (data may be NULL). */
void W_DeliverSelectionData(void *request, WMData *data);
/* Called by a backend when another client asks for our selection. */
WMData *W_ConvertSelection(WMScreen *scr, WMSelectionType selection, const char *mimeType);
/* Called by a backend when another client took the selection. */
void W_LoseSelection(WMScreen *scr, WMSelectionType selection);
/*
 * The Window Maker frame (decoration.c): the title bar with its buttons and
 * the resize bar, as the client side frame of the Wayland backend and the
 * server side frames of the compositor draw them, from the same settings
 * (TitleBarStyle, TitleBarButtons, TitleBarFont, TitleBarFontSize,
 * TitleBarHeight). Coordinates are logical; buffers are device pixels at
 * the given scale.
 */
enum {
	WMDecoButtonNone,
	WMDecoButtonMiniaturize,
	WMDecoButtonClose,
	WMDecoButtonMaximize
};

enum {
	WMDecoAreaContent,
	WMDecoAreaTitle,
	WMDecoAreaMiniaturize,
	WMDecoAreaClose,
	WMDecoAreaMaximize,
	WMDecoAreaResizeLeft,
	WMDecoAreaResize,
	WMDecoAreaResizeRight
};

typedef struct {
	const char *title;
	unsigned width;	/* of the frame */
	Bool focused, maximized;
	Bool hover;	/* the pointer is over the buttons */
	int hoverButton;	/* the one under it (WMDecoButton*): its symbol shows (modern); None with hover: all */
	int pressed;	/* WMDecoButton* held down */
	Bool selected;	/* Window Maker's Select: drawn with a light border (FrameSelectedBorderColor) */
	int group;	/* selected, of a group of windows: its own color (0: the selection color; n: the n-th hue from it) */
	Bool ownerFocused;	/* the window of the focused dialog (PTitleBack, PTitleColor) */
	unsigned hidden;	/* buttons left out, 1 << WMDecoButton* (a panel's title bar has none) */
	Bool sides;	/* the frame has sides along the window (WMDecorationSideWidth): the bars' ends of their color */
} WMDecoration;

int WMDecorationTitleHeight(WMScreen *scr);
void WMSetDecorationFont(WMScreen *scr, const char *name);	/* WindowTitleFont */
void WMReloadDecorationStyle(WMScreen *scr);	/* FTitleBack, UTitleBack, FTitleColor, ResizebarBack, TitleJustify */
int WMDecorationResizeBarHeight(WMScreen *scr);
/* True when hovering the buttons changes them (the modern style) */
Bool WMDecorationRepaintsOnHover(WMScreen *scr);
/* the sides of a frame along the window, outside the bars' width: the bars are drawn that much wider on
 * each side, their outer columns in the color of the sides (FrameBorderColor..., the theme's shadow) */
int WMDecorationSideWidth(WMScreen *scr);
RColor WMDecorationSideColor(WMScreen *scr, const WMDecoration *d);
/* the outline of a selected window, thicker: this many pixels, the side's one and the rest inside it */
int WMDecorationSelectedWidth(WMScreen *scr);
/* the outline color of a selected window of a group (WMDecoration.group > 0): the selection color at
 * another hue, the n-th from it; kept by the library, not to be released */
WMColor *WMDecorationGroupColor(WMScreen *scr, int group);
/* the degrees round the color circle a group's color is from the selection color (0 to 359) */
int WMDecorationGroupHue(int group);
/* a buffer of width x WMDecorationTitleHeight() logical pixels */
void WMPaintDecorationTitle(WMScreen *scr, const WMDecoration *d, uint32_t *pixels, unsigned stride,
			    double scale);
/* a buffer of width x WMDecorationResizeBarHeight() logical pixels */
void WMPaintDecorationResizeBar(WMScreen *scr, const WMDecoration *d, uint32_t *pixels, unsigned stride,
				double scale);
/* the shadow of a window with corners of radius r: size x size, its shape extent pixels in from each side,
 * black falling off from alpha at its edge to nothing at extent; nothing under the shape (painter.c) */
void WMPaintWindowShadow(uint32_t *pixels, int size, size_t stride, int extent, double r, double alpha);
/*
 * A painter on pixels of the caller: premultiplied ARGB32, `stride` pixels a
 * row, a logical size of width x height drawn at `scale` (the buffer is
 * round(width * scale) x round(height * scale)). For compositors and other
 * programs that draw libwings widgets and text into their own buffers.
 */
WMPainter *WMCreateImagePainter(WMScreen *scr, uint32_t *pixels, unsigned width, unsigned height,
				unsigned stride, double scale);
void WMDestroyPainter(WMPainter *painter);
/* tests: the system sessionpower.c looks at (a directory standing for /, PATH, uname's name); NULL: the real one */
void W_SetSessionPowerRoot(const char *root, const char *path, const char *name);

/* the area of the title bar (title or a button) and of the resize bar under a point */
int WMDecorationTitleArea(WMScreen *scr, const WMDecoration *d, double x, double y);
int WMDecorationResizeBarArea(WMScreen *scr, const WMDecoration *d, double x);
/*
 * A layout not saved, for an editor's preview: style "classic" or "modern",
 * buttons as TitleBarButtons ("close:minimize,maximize"); NULL: as configured;
 * size of the round buttons as TitleBarButtonSize, 0: as configured; the
 * title placed as TitleJustify ("left", "center", "right"), NULL: as configured.
 */
void WMPaintDecorationTitlePreview(WMScreen *scr, WMPainter *p, int x, int y, const WMDecoration *d, const char *style,
				   const char *buttons, int size, const char *justify);
int WMDecorationButtonAtPreview(WMScreen *scr, const WMDecoration *d, const char *style, const char *buttons,
				int size, double x, double y);
void WMDecorationButtonMetrics(WMScreen *scr, const char *style, int buttonSize, double *size, double *gap,
			       double *pad);
/* the title does not fit between the buttons */
Bool WMDecorationTitleTruncated(WMScreen *scr, const WMDecoration *d);

/* Surface that holds a top level view (NULL if not realized). */
WMSurface *W_ViewSurface(WMView *view);
/* Device pixels for a logical length at a scale; backends allocate
 * W_ScaledLength(width, scale) x W_ScaledLength(height, scale). */
unsigned W_ScaledLength(unsigned length, double scale);
/* Called by a backend when a surface should be drawn at another scale
 * (HiDPI outputs): the pixels are reallocated and everything repainted. */
void W_SetSurfaceScale(WMSurface *surface, double scale);

/* ------------------------------------------------------------------ */
/* Headless backend                                                   */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Wayland client backend                                             */
/* ------------------------------------------------------------------ */

/* Speaks the Wayland protocol directly (no libwayland). NULL if the
 * display cannot be reached. */
WMBackend *WMCreateWaylandBackend(const char *display);

WMBackend *WMCreateHeadlessBackend(unsigned width, unsigned height);

/* Events queued here are delivered by the next WMProcessEvents(). An
 * event with window == NULL goes to the window with keyboard focus. */
void WMHeadlessQueueEvent(WMBackend *backend, const WMEvent *event);
int WMHeadlessQueuedEvents(WMBackend *backend);

/* Surfaces in stacking order, bottom first. */
int WMHeadlessSurfaceCount(WMBackend *backend);
WMSurface *WMHeadlessGetSurface(WMBackend *backend, int index);
WMSurface *WMHeadlessSurfaceAt(WMBackend *backend, int x, int y);	/* top most mapped */
unsigned WMHeadlessPresentCount(WMBackend *backend, WMSurface *surface);
unsigned WMHeadlessBellCount(WMBackend *backend);
WMCursorShape WMHeadlessCursor(WMBackend *backend);
/* an input method asked for (WMSetViewTextInput), the cursor's box it was told (surface units) */
Bool WMHeadlessTextInput(WMBackend *backend, int rect[4]);

/* Clipboard of "other clients": what they offer and what we published. */
void WMHeadlessSetExternalSelection(WMBackend *backend, WMSelectionType selection,
				    const char *mimeType, const char *text);
char *WMHeadlessFetchSelection(WMBackend *backend, WMSelectionType selection,
			       const char *mimeType);	/* new string, NULL if none */

/* Pixels: 0xAARRGGBB premultiplied. */
uint32_t WMHeadlessPixel(WMSurface *surface, int x, int y);
/* Draws every surface at this scale (HiDPI tests); snapshots are in device pixels. */
void WMHeadlessSetScale(WMBackend *backend, double scale);
/* the outputs (monitors) the screen is made of, for WMGetScreenAreaAt(); 0: one */
void WMHeadlessSetOutputs(WMBackend *backend, const WMRect *outputs, int count);
/* Composes all mapped surfaces into one image of the screen size. */
RImage *WMHeadlessSnapshotScreen(WMBackend *backend);
RImage *WMHeadlessSnapshotSurface(WMSurface *surface);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
