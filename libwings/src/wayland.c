/*
 * wayland.c -- the Wayland client backend
 *
 * Speaks the protocol through wlwire.c (no libwayland): wl_compositor,
 * wl_shm, xdg_wm_base, wl_seat, wl_output, wl_data_device_manager and,
 * when the compositor has them, zxdg_decoration_manager_v1,
 * zwp_primary_selection_device_manager_v1 and wp_cursor_shape_manager_v1;
 * zwp_text_input_manager_v3: a text field focused says so, a virtual keyboard comes.
 *
 * When the compositor does not decorate windows (no xdg-decoration, as on
 * GNOME), the backend draws a frame itself: a Window Maker title bar with
 * the miniaturize, maximize and close buttons and a resize bar with grips.
 *
 * Buffers are POSIX shared memory (shm_open + ftruncate + mmap), handed to
 * the compositor as wl_shm pools.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>
#include <WINGs/WCursors.h>
#include "wlwire.h"
#include "xkbmap.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* interface versions we bind */
#define V_COMPOSITOR 6	/* 6: wl_surface.preferred_buffer_scale */
#define V_SHM 1
#define V_SEAT 5
#define V_OUTPUT 2
#define V_WM_BASE 4	/* 3: xdg_popup.reposition (a torn off menu kept over its window, dragged); 4: configure_bounds */
#define V_DATA_DEVICE_MANAGER 3

#define MAX_BUFFERS 3
#define RESIZEBAR_HEIGHT 8

/* evdev button codes */
#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111
#define BTN_MIDDLE 0x112
#define BTN_SIDE 0x113	/* back */
#define BTN_EXTRA 0x114	/* forward */

typedef struct {
	uint32_t buffer, pool;
	unsigned char *data;
	size_t size;
	unsigned width, height;
	Bool busy;
	struct WaylandBackend *wb;
} ShmBuffer;

typedef struct WSurf {
	struct WaylandBackend *wb;
	WMSurface *s;
	uint32_t surface, xdgSurface, xdgToplevel, xdgPopup, decoration;
	uint32_t icon;	/* zwlmaker_toplevel_icon_v1: a dockapp shown as a tile of the Dock */
	uint32_t iconPointer;	/* zwaymaker_dockapp_pointer_v1: the pointer anywhere, for that dockapp */
	uint32_t imported;	/* zxdg_imported_v2 (or v1): the window of another client this one is the dialog of */
	uint32_t dialog;	/* xdg_dialog_v1: a modal panel, placed by the compositor as one */
	uint32_t viewport, fractional;	/* wp_viewport, wp_fractional_scale_v1 */
	uint32_t inhibitor;	/* zwp_keyboard_shortcuts_inhibitor_v1: the compositor's keys come to us */
	int bufferScale;	/* last wl_surface.set_buffer_scale sent */
	Bool configured;
	Bool presentPending;
	uint32_t frameCallback;	/* wl_surface.frame pending: the next commit waits for it */
	Bool damageAll, damaged;
	int dx0, dy0, dx1, dy1;	/* changed area since the last commit, surface coordinates */
	Bool frame;	/* we draw the Window Maker frame */
	Bool activated;
	int pendingW, pendingH;	/* from xdg_toplevel.configure */
	ShmBuffer buffers[MAX_BUFFERS];
	int titleH, resizeH;
	int pressedButton;	/* frame button under a press: 1 mini, 2 close, 3 maximize */
	int hoverButtons;	/* the title bar button under the pointer (WMDecoButton*), 0: none */
	Bool maximized;	/* xdg_toplevel state */
	Bool constrained;	/* maximized, fullscreen or tiled: the size is not ours to choose */
	Bool pendingMove;	/* beginMove before the first configure */
	uint32_t lastTitleClick;	/* time, for double clicks */
	Bool mapped;
	unsigned grabSeq;	/* a menu holding the seat (xdg_popup.grab): the later, the more on top; 0 none */
	int originX, originY;	/* a popup: where its parent's window geometry is, in our root coordinates */
	int placedX, placedY;	/* a popup: where the compositor last put it (its configure), our root coordinates */
	Bool placed;
	unsigned sentAsked;	/* the fullscreenAsked its last set_fullscreen answered */
} WSurf;

typedef struct {
	uint32_t id;
	WMArray *mimeTypes;	/* char* */
	Bool primary;
} Offer;

typedef struct {
	void *request;
	int fd;
	WMData *data;
	WMHandlerID handler;
	struct WaylandBackend *wb;
} Receive;

typedef struct WaylandBackend {
	WMBackend base;
	WLConnection *conn;
	WMHandlerID inputHandler;

	uint32_t registry, compositor, shm, wmBase, seat, pointer, keyboard, touch, output;
	uint32_t wmBaseVersion;
	uint32_t repositionToken;
	uint32_t dataDeviceManager, dataDevice, primaryManager, primaryDevice;
	uint32_t decorationManager, cursorShapeManager, cursorShapeDevice;
	uint32_t viewporter, fractionalManager;	/* fractional scaling */
	uint32_t activation;	/* xdg_activation_v1 */
	uint32_t toplevelIcons;	/* xdg_toplevel_icon_manager_v1 */
	ShmBuffer appIconBuffer;	/* the program's icon, square, for its windows */
	RImage *appIconImage;	/* the picture it was made from (retained) */
	uint32_t inhibitManager;	/* zwp_keyboard_shortcuts_inhibit_manager_v1 */
	uint32_t textInputManager;	/* zwp_text_input_manager_v3 */
	uint32_t textInput;	/* zwp_text_input_v3 of the seat */
	uint32_t textEntered;	/* the surface the compositor's text input entered */
	uint32_t textWanted;	/* the surface whose text field has the focus (0: none) */
	int textRect[4];
	Bool textEnabled;
	/* what the input method sent before its done: applied together */
	char *preedit, *commitText;
	int preeditBegin, preeditEnd;
	Bool preeditSent;	/* a text being composed was shown: an empty one clears it */
	uint32_t iconManager;	/* zwlmaker_icon_manager_v1: dockapps in the Dock */
	uint32_t dockappPointer;	/* zwaymaker_dockapp_pointer_manager_v1 */
	uint32_t importer;	/* zxdg_importer_v2, else zxdg_importer_v1: dialogs of other clients' windows */
	Bool importerV2;
	uint32_t dialogManager;	/* xdg_wm_dialog_v1: modal panels told to the compositor */
	char *startupToken;	/* XDG_ACTIVATION_TOKEN: given back with the first window */
	uint32_t seatName, outputName;
	/* every wl_output (output is the first): fullscreen windows on a chosen one */
#define MAX_OUTPUTS 16
	struct {
		uint32_t id, name;
	} outputs[MAX_OUTPUTS];
	int nOutputs;
	unsigned seatCaps, seatVersion;
	unsigned screenW, screenH;

	WMArray *surfaces;	/* WSurf* */

	/* pointer */
	WSurf *pointerFocus;
	double px, py;
	uint32_t pointerSerial, lastSerial, buttonSerial;
	uint32_t pressSerial;	/* the last click, touch or key pressed: a menu opened by any of them grabs */
	unsigned swallowButtons;	/* the release of a click that closed the menus: not passed on */
	unsigned buttons;
	double axisAcc[2];
	int axisWheel;	/* the last axis_source said a wheel */
	WMCursorShape cursor;
	uint32_t cursorSurface;
	ShmBuffer cursorBuffer;
	WMCursorShape cursorDrawn;	/* the shape in cursorBuffer (no cursor-shape protocol): -1 none yet */
	int cursorHotX, cursorHotY;

	/* touch: the fingers down, on the content (TouchBegin... to the toolkit) or on our frame */
#define MAX_TOUCHES 10
	struct {
		Bool used;
		int32_t id;
		WSurf *ws;	/* NULL: it closed the menus, it does nothing more */
		double x, y;
		Bool frame;	/* on the title bar or a border: the left button there */
	} touches[MAX_TOUCHES];

	/* keyboard */
	W_XkbKeymap *keymap;
	W_XkbComposeState compose;
	WSurf *keyFocus;
	unsigned mods, group;
	int repeatRate, repeatDelay;
	uint32_t repeatKey;
	WMHandlerID repeatTimer;

	/* selections: [0] primary, [1] clipboard */
	Offer *offers[16];
	int nOffers;
	uint32_t currentOffer[2];
	uint32_t source[2];
	uint32_t compositorVersion;
	/* a drag handed over to the compositor (wbStartDrag) */
	uint32_t dragSource, dragIcon;
	uint32_t dndOffer, dndSerial;	/* a drag over our windows: its offer, the serial of its enter */
	WSurf *dndSurf;	/* the window it is over */
	double dndX, dndY;
	ShmBuffer dragBuffer;
	WMArray *receives;
} WaylandBackend;

static WaylandBackend *WB(WMBackend *b)
{
	return (WaylandBackend *)b;
}

static WSurf *wsurf(WMSurface *s)
{
	return s->backendData;
}

static void handleKeyRepeat(void *data);

/* ------------------------------------------------------------------ */
/* Shared memory buffers                                              */
/* ------------------------------------------------------------------ */

static int createShmFile(size_t size)
{
	static unsigned counter = 0;
	char name[64];
	int fd, tries;

	for (tries = 0; tries < 100; tries++) {
		snprintf(name, sizeof(name), "/wings-%ld-%u-%ld", (long)getpid(), counter++,
			 (long)time(NULL));
		fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink(name);
			if (ftruncate(fd, (off_t)size) != 0) {
				close(fd);
				return -1;
			}
			return fd;
		}
		if (errno != EEXIST)
			return -1;
	}
	return -1;
}

static void sendToplevelIcon(struct WaylandBackend *wb, struct WSurf *ws);

static void bufferHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	ShmBuffer *b = data;

	(void)id;
	(void)args;
	if (opcode == 0)	/* release */
		b->busy = False;
}

static void destroyBuffer(WaylandBackend *wb, ShmBuffer *b)
{
	if (b->buffer == 0)
		return;
	wl_conn_send(wb->conn, b->buffer, 0, "");	/* wl_buffer.destroy */
	wl_conn_forget(wb->conn, b->buffer);
	wl_conn_send(wb->conn, b->pool, 1, "");	/* wl_shm_pool.destroy */
	wl_conn_forget(wb->conn, b->pool);
	munmap(b->data, b->size);
	memset(b, 0, sizeof(*b));
}

static Bool createBuffer(WaylandBackend *wb, ShmBuffer *b, unsigned w, unsigned h)
{
	size_t size = (size_t)w * h * 4;
	int fd = createShmFile(size);

	if (fd < 0) {
		wsyserror("could not create a shared memory buffer");
		return False;
	}
	b->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		close(fd);
		b->data = NULL;
		return False;
	}
	b->size = size;
	b->width = w;
	b->height = h;
	b->wb = wb;
	b->pool = wl_conn_new_id(wb->conn, NULL, NULL);
	wl_conn_send(wb->conn, wb->shm, 0, "nhi", b->pool, fd, (int)size);	/* create_pool */
	close(fd);
	b->buffer = wl_conn_new_id(wb->conn, bufferHandler, b);
	/* create_buffer(id, offset, width, height, stride, format ARGB8888 = 0) */
	wl_conn_send(wb->conn, b->pool, 0, "niiiiu", b->buffer, 0, (int)w, (int)h, (int)w * 4, 0u);
	b->busy = False;
	return True;
}

/* a free buffer of the given size */
static ShmBuffer *acquireBuffer(WSurf *ws, unsigned w, unsigned h)
{
	int i;

	for (i = 0; i < MAX_BUFFERS; i++) {
		ShmBuffer *b = &ws->buffers[i];

		if (b->buffer && !b->busy && (b->width != w || b->height != h))
			destroyBuffer(ws->wb, b);
	}
	for (i = 0; i < MAX_BUFFERS; i++) {
		ShmBuffer *b = &ws->buffers[i];

		if (b->buffer && !b->busy)
			return b;
	}
	for (i = 0; i < MAX_BUFFERS; i++) {
		ShmBuffer *b = &ws->buffers[i];

		if (b->buffer == 0)
			return createBuffer(ws->wb, b, w, h) ? b : NULL;
	}
	/*
	 * All busy: the compositor is slow (or its terminal is not shown).
	 * Drawn over the oldest when it has this size; another size made anew,
	 * never rows of one width written into a buffer of another (the
	 * picture slanted, and past the end of the buffer when it is smaller).
	 * A busy wl_shm buffer may be destroyed: the compositor keeps its own
	 * mapping of the pool for as long as it uses it.
	 */
	if (ws->buffers[0].width != w || ws->buffers[0].height != h) {
		destroyBuffer(ws->wb, &ws->buffers[0]);
		if (!createBuffer(ws->wb, &ws->buffers[0], w, h))
			return NULL;
	}
	return &ws->buffers[0];
}

#define FB_MINIATURIZE WMDecoButtonMiniaturize	/* the values of WSurf.pressedButton */
#define FB_CLOSE WMDecoButtonClose
#define FB_MAXIMIZE WMDecoButtonMaximize

/* ------------------------------------------------------------------ */
/* The Window Maker frame (drawn by decoration.c)                     */
/* ------------------------------------------------------------------ */

static void decorationOf(WSurf *ws, WMDecoration *d)
{
	memset(d, 0, sizeof(*d));
	d->title = ws->s->title;
	d->width = ws->s->width;
	d->focused = ws->activated;
	d->maximized = ws->maximized;
	d->hover = ws->hoverButtons != 0;
	d->hoverButton = ws->hoverButtons;
	d->pressed = ws->pressedButton;
	if (ws->s->fixedSize && !ws->maximized)
		d->hidden |= 1u << WMDecoButtonMaximize;	/* one size: nothing to maximize */
}

/* our resize bar: none maximized, fullscreen or tiled, nor on a window of one size */
static int resizeBarHeight(WSurf *ws)
{
	return ws->frame && !ws->constrained && !ws->s->fixedSize ? RESIZEBAR_HEIGHT : 0;
}

static int titleHeight(WaylandBackend *wb)
{
	return WMDecorationTitleHeight(wb->base.screen);
}

/* the button (WMDecoButton*) under a point of the title bar, or 0 */
static int buttonAt(WaylandBackend *wb, WSurf *ws, double px, double py)
{
	WMDecoration d;

	decorationOf(ws, &d);
	switch (WMDecorationTitleArea(wb->base.screen, &d, px, py)) {
	case WMDecoAreaMiniaturize: return FB_MINIATURIZE;
	case WMDecoAreaClose: return FB_CLOSE;
	case WMDecoAreaMaximize: return FB_MAXIMIZE;
	default: return 0;
	}
}

static void paintFrame(WSurf *ws, uint32_t *pixels, unsigned w, unsigned h, unsigned stride,
		       double scale)
{
	WMScreen *scr = ws->wb->base.screen;
	WMDecoration d;

	decorationOf(ws, &d);
	d.width = w;
	WMPaintDecorationTitle(scr, &d, pixels, stride, scale);
	if (ws->resizeH > 0)
		WMPaintDecorationResizeBar(scr, &d, pixels + (size_t)W_ScaledLength(h - (unsigned)ws->resizeH, scale) *
					   stride, stride, scale);
}

/* ------------------------------------------------------------------ */
/* Presenting                                                         */
/* ------------------------------------------------------------------ */

static void commitFrame(WSurf *ws);

/* wl_callback.done: the compositor showed the last frame; send what changed since */
static void frameDone(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)id;
	(void)args;
	if (opcode != 0)
		return;
	ws->frameCallback = 0;
	/* what was held back while the last picture was on its way (surfaceBusy) */
	WMFlushScreen(ws->wb->base.screen);
	if (ws->presentPending)
		commitFrame(ws);
}

static void addDamage(WSurf *ws, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	if (!ws->damaged) {
		ws->dx0 = x;
		ws->dy0 = y;
		ws->dx1 = x + w;
		ws->dy1 = y + h;
		ws->damaged = True;
		return;
	}
	ws->dx0 = WMIN(ws->dx0, x);
	ws->dy0 = WMIN(ws->dy0, y);
	ws->dx1 = WMAX(ws->dx1, x + w);
	ws->dy1 = WMAX(ws->dy1, y + h);
}

/* everything changed: the frame, a new size */
static void commitSurface(WSurf *ws)
{
	ws->damageAll = True;
	commitFrame(ws);
}

/*
 * At most one commit per frame of the output: while the compositor has not
 * shown the last one, changes accumulate and go with the next. Only the
 * changed area is announced, so the compositor redraws only that.
 */
static void commitFrame(WSurf *ws)
{
	WaylandBackend *wb = ws->wb;
	WMSurface *s = ws->s;
	unsigned w = s->width, h = s->height + (unsigned)(ws->titleH + ws->resizeH);
	double scale = s->scale > 0 ? s->scale : 1.0;
	/* the buffer is in device pixels: the logical size times the scale */
	unsigned dw = s->pixelWidth, top = W_ScaledLength((unsigned)ws->titleH, scale);
	unsigned dh = W_ScaledLength(h, scale), rows;
	ShmBuffer *b;
	unsigned y;

	if (ws->surface == 0 || !ws->configured || s->pixels == NULL)
		return;
	if (ws->frameCallback) {
		ws->presentPending = True;
		return;
	}
	if (dh < top + s->pixelHeight)
		dh = top + s->pixelHeight;
	b = acquireBuffer(ws, dw, dh);
	if (b == NULL)
		return;
	if (ws->frame)
		paintFrame(ws, (uint32_t *)(void *)b->data, w, h, dw, scale);
	rows = s->pixelHeight;
	for (y = 0; y < rows; y++)
		memcpy(b->data + ((size_t)(y + top) * dw) * 4, s->pixels + (size_t)y * s->stride,
		       (size_t)dw * 4);
	b->busy = True;
	if (ws->viewport) {
		/* wp_viewport.set_destination: shown at the logical size */
		wl_conn_send(wb->conn, ws->viewport, 2, "ii", (int)w, (int)h);
	} else {
		int bs = (int)scale;

		if (bs < 1 || (double)bs != scale)
			bs = 1;
		if (bs != ws->bufferScale) {
			wl_conn_send(wb->conn, ws->surface, 8, "i", bs);	/* set_buffer_scale */
			ws->bufferScale = bs;
		}
	}
	ws->frameCallback = wl_conn_new_id(wb->conn, frameDone, ws);
	wl_conn_send(wb->conn, ws->surface, 3, "n", ws->frameCallback);	/* frame */
	wl_conn_send(wb->conn, ws->surface, 1, "oii", b->buffer, 0, 0);	/* attach */
	if (ws->damageAll || !ws->damaged)
		wl_conn_send(wb->conn, ws->surface, 2, "iiii", 0, 0, (int)w, (int)h);	/* damage */
	else
		wl_conn_send(wb->conn, ws->surface, 2, "iiii", ws->dx0, ws->dy0, ws->dx1 - ws->dx0,
			     ws->dy1 - ws->dy0);
	ws->damageAll = ws->damaged = False;
	wl_conn_send(wb->conn, ws->surface, 6, "");	/* commit */
	ws->presentPending = False;
	wl_conn_flush(wb->conn);
}

/* ------------------------------------------------------------------ */
/* xdg-shell                                                          */
/* ------------------------------------------------------------------ */

static void sendToolkitEvent(WSurf *ws, int type, int width, int height, int detail)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = ws->s->view;
	ev.width = width;
	ev.height = height;
	ev.detail = detail;
	WMHandleEvent(&ev);
}

static void xdgSurfaceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;
	uint32_t serial;

	if (opcode != 0)	/* configure */
		return;
	serial = wl_arg_uint(args);
	wl_conn_send(ws->wb->conn, id, 4, "u", serial);	/* ack_configure */
	ws->configured = True;
	/*
	 * A move asked before the window was shown (a menu torn off by its
	 * title): sent before its first picture, so the compositor places it
	 * under the pointer as it maps it, not where it places new windows.
	 */
	if (ws->pendingMove && ws->xdgToplevel) {
		ws->pendingMove = False;
		wl_conn_send(ws->wb->conn, ws->xdgToplevel, 5, "ou", ws->wb->seat, ws->wb->buttonSerial);
		wl_conn_flush(ws->wb->conn);
	}
	/*
	 * While the window is being resized configures come with every pointer
	 * motion; when a newer one is already here, only that one is laid out
	 * and painted, so the window keeps up with the pointer.
	 */
	if (ws->xdgToplevel && wl_conn_event_waiting(ws->wb->conn, id, 0))
		return;
	if (ws->pendingW > 0 && ws->pendingH > 0) {
		int cw = ws->pendingW, ch = ws->pendingH - ws->titleH - ws->resizeH;

		ws->pendingW = ws->pendingH = 0;
		if (cw > 0 && ch > 0 && ((unsigned)cw != ws->s->width || (unsigned)ch != ws->s->height))
			sendToolkitEvent(ws, ConfigureNotify, cw, ch, ws->constrained ? WMConfigureExact : 0);
	}
	W_InvalidateView(ws->s->view);
	ws->presentPending = True;
	WMFlushScreen(ws->wb->base.screen);
	if (ws->presentPending)
		commitSurface(ws);
	/*
	 * Startup notification: the launcher shows a busy cursor until the
	 * application hands back the token it was started with, on its first
	 * window; a token given later (WMSetNextWindowActivationToken) raises
	 * and focuses the next window shown.
	 */
	if (ws->wb->startupToken && ws->xdgToplevel && ws->wb->activation) {
		wl_conn_send(ws->wb->conn, ws->wb->activation, 2, "so", ws->wb->startupToken, ws->surface);
		wl_conn_flush(ws->wb->conn);
		wfree(ws->wb->startupToken);
		ws->wb->startupToken = NULL;
	}
}

static void toplevelHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)id;
	if (opcode == 0) {	/* configure(width, height, states) */
		int w = wl_arg_int(args), h = wl_arg_int(args);
		size_t size, i;
		const uint32_t *states = wl_arg_array(args, &size);
		Bool activated = False, maximized = False, constrained = False;

		for (i = 0; i < size / 4; i++) {
			if (states[i] == 4)
				activated = True;
			else if (states[i] == 1)
				maximized = True;
			/* fullscreen and tiled (5-8) fix the size too */
			if (states[i] == 1 || states[i] == 2 || (states[i] >= 5 && states[i] <= 8))
				constrained = True;
		}
		ws->constrained = constrained;
		if (ws->frame) {
			/* no resize bar on a maximized window */
			int rh = resizeBarHeight(ws);

			if (rh != ws->resizeH) {
				ws->resizeH = rh;
				ws->presentPending = True;
			}
		}
		if (activated != ws->activated) {
			ws->activated = activated;
			ws->presentPending = True;
		}
		if (maximized != ws->maximized) {
			ws->maximized = maximized;
			ws->presentPending = True;
		}
		ws->pendingW = w;
		ws->pendingH = h;
	} else if (opcode == 1) {	/* close */
		sendToolkitEvent(ws, ClientMessage, 0, 0, WMWindowCloseRequest);
	} else if (opcode == 2) {	/* configure_bounds(width, height): the room the compositor has */
		ws->s->boundsWidth = wl_arg_int(args);
		ws->s->boundsHeight = wl_arg_int(args);
	}
}

/*
 * zwlmaker_toplevel_icon_v1.configure(width, height, serial): the size of the
 * tile's content. Acknowledged, then the dockapp takes that size and draws.
 */
static void iconHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;
	int w, h;
	uint32_t serial;

	if (opcode != 0)
		return;
	w = wl_arg_int(args);
	h = wl_arg_int(args);
	serial = wl_arg_uint(args);
	wl_conn_send(ws->wb->conn, id, 1, "u", serial);	/* ack_configure */
	ws->configured = True;
	ws->s->docked = True;
	if (w > 0 && h > 0 && ((unsigned)w != ws->s->width || (unsigned)h != ws->s->height))
		sendToolkitEvent(ws, ConfigureNotify, w, h, WMConfigureExact);
	W_InvalidateView(ws->s->view);
	ws->presentPending = True;
	WMFlushScreen(ws->wb->base.screen);
	if (ws->presentPending)
		commitSurface(ws);
}

/* the menu told it is over: a release far away, which closes menus (wmenu.c) */
static void popupDone(WSurf *ws)
{
	WMEvent ev;

	if (ws->s == NULL || ws->s->view == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = ButtonRelease;
	ev.window = ws->s->view;
	ev.x = -10000;
	ev.y = -10000;
	ev.button = Button1;
	ev.state = Button1Mask;
	WMHandleEvent(&ev);
}

static void popupHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)id;
	if (opcode == 0) {
		/*
		 * configure: where the compositor put it, from the parent. It may
		 * have slid or flipped it to keep it on the output (a tall menu low on
		 * the screen): its view goes there too, or the pointer would find the
		 * entries where they are not drawn.
		 */
		int x = wl_arg_int(args), y = wl_arg_int(args);

		ws->s->x = ws->placedX = ws->originX + x;
		ws->s->y = ws->placedY = ws->originY + y;
		ws->placed = True;
		if (ws->s->view) {
			ws->s->view->pos.x = ws->s->x;
			ws->s->view->pos.y = ws->s->y;
		}
	} else if (opcode == 1) {	/* popup_done: a click outside closes menus */
		popupDone(ws);
	}
}

/* the open menu on top that holds the seat (xdg_popup.grab), NULL when none is open */
static WSurf *grabPopup(WaylandBackend *wb)
{
	WSurf *ws, *best = NULL;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(wb->surfaces, ws, iter) {
		if (ws->grabSeq && ws->xdgPopup && (best == NULL || ws->grabSeq > best->grabSeq))
			best = ws;
	}
	return best;
}

/*
 * The menus close, as the compositor's popup_done closes them: the
 * keyboard went to another program, or a click landed on one of our
 * windows outside them. Not every compositor ends the grab itself then.
 */
static void closeGrabPopups(WaylandBackend *wb)
{
	WSurf *ws;

	while ((ws = grabPopup(wb)) != NULL) {
		unsigned seq = ws->grabSeq;

		popupDone(ws);
		if (ws->grabSeq == seq)
			ws->grabSeq = 0;	/* still there: not one of ours to close */
	}
}

/* the window we are the dialog of went away (or the handle was not good): just ours now */
static void importedHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)args;
	if (opcode != 0 || ws->imported != id)	/* destroyed */
		return;
	wl_conn_send(ws->wb->conn, ws->imported, 0, "");	/* destroy */
	wl_conn_forget(ws->wb->conn, ws->imported);
	ws->imported = 0;
	wl_conn_flush(ws->wb->conn);
}

static void decorationHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)id;
	if (opcode == 0) {	/* configure(mode): 1 client side, 2 server side */
		uint32_t mode = wl_arg_uint(args);
		Bool frame = mode == 1;

		if (frame != ws->frame) {
			ws->frame = frame;
			ws->titleH = frame ? titleHeight(ws->wb) : 0;
			ws->resizeH = resizeBarHeight(ws);
			ws->presentPending = True;
		}
	}
}

static WSurf *surfaceById(WaylandBackend *wb, uint32_t id)
{
	WSurf *ws;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(wb->surfaces, ws, iter) {
		if (ws->surface == id)
			return ws;
	}
	return NULL;
}

static WSurf *ownParentWSurf(WMSurface *s)
{
	WMSurface *parent = s->parent;

	if (parent == NULL && s->view && s->view->ownerView)
		parent = W_ViewSurface(s->view->ownerView);
	return parent ? wsurf(parent) : NULL;
}

static Bool mappedRole(WSurf *ws)
{
	return ws && ws->xdgSurface != 0;
}

/*
 * The surface a popup hangs from: its owner's; when that one has no role (a menu opened
 * before it had an owner, an owner closed meanwhile), the window the pointer or the keyboard
 * is in, else any window of ours that is shown: a popup needs a parent.
 */
static WSurf *parentWSurf(WaylandBackend *wb, WMSurface *s)
{
	WSurf *ws = ownParentWSurf(s), *other;
	WMArrayIterator iter;

	if (mappedRole(ws))
		return ws;
	if (mappedRole(wb->pointerFocus) && wb->pointerFocus->s != s)
		return wb->pointerFocus;
	if (mappedRole(wb->keyFocus) && wb->keyFocus->s != s)
		return wb->keyFocus;
	WM_ITERATE_ARRAY(wb->surfaces, other, iter) {
		if (other->s != s && other->xdgToplevel != 0 && mappedRole(other))
			return other;
	}
	return NULL;
}

/* where a popup goes from its parent: at s->x, s->y of our root coordinates; a new xdg_positioner */
static uint32_t popupPositioner(WaylandBackend *wb, WSurf *ws, WSurf *parent)
{
	WMSurface *s = ws->s;
	int rx = s->x - parent->s->x, ry = s->y - parent->s->y + parent->titleH;
	uint32_t positioner = wl_conn_new_id(wb->conn, NULL, NULL);

	ws->originX = parent->s->x;
	ws->originY = parent->s->y - parent->titleH;
	wl_conn_send(wb->conn, wb->wmBase, 1, "n", positioner);
	wl_conn_send(wb->conn, positioner, 1, "ii", (int)WMAX(1u, s->width), (int)WMAX(1u, s->height));
	if (s->anchor.size.width > 0 && s->anchor.size.height > 0) {
		/*
		 * Pointing at a rectangle (a balloon at its view): under it, flipped
		 * over it when the output has no room under, slid along its edges;
		 * the compositor knows where the window is, we do not. Reactive: it
		 * follows the window when that one moves or changes size.
		 */
		wl_conn_send(wb->conn, positioner, 2, "iiii", s->anchor.pos.x - parent->s->x,
			     s->anchor.pos.y - parent->s->y + parent->titleH, (int)s->anchor.size.width,
			     (int)s->anchor.size.height);
		wl_conn_send(wb->conn, positioner, 3, "u", 6u);	/* anchor bottom_left */
		wl_conn_send(wb->conn, positioner, 4, "u", 8u);	/* gravity bottom_right */
		wl_conn_send(wb->conn, positioner, 5, "u", 1u | 2u | 8u);	/* slide x, slide y, flip y */
		wl_conn_send(wb->conn, positioner, 6, "ii", s->anchorOffset, 0);	/* offset */
		if (wb->wmBaseVersion >= 3)
			wl_conn_send(wb->conn, positioner, 7, "");	/* set_reactive */
		return positioner;
	}
	wl_conn_send(wb->conn, positioner, 2, "iiii", rx, ry, 1, 1);	/* anchor rect */
	wl_conn_send(wb->conn, positioner, 3, "u", 5u);	/* anchor top_left */
	wl_conn_send(wb->conn, positioner, 4, "u", 8u);	/* gravity bottom_right */
	/* slide x/y to stay on the output; a menu opened low flips up, a torn off one stays where it is put */
	wl_conn_send(wb->conn, positioner, 5, "u", s->kind == WMSurfaceAttachedMenu ? 1u | 2u : 1u | 2u | 8u);
	return positioner;
}

static void setHints(WSurf *ws)
{
	WaylandBackend *wb = ws->wb;
	WMSurface *s = ws->s;
	int extra = ws->titleH + ws->resizeH;

	if (ws->xdgToplevel == 0)
		return;
	if (resizeBarHeight(ws) != ws->resizeH) {	/* of one size now, or no longer */
		ws->resizeH = resizeBarHeight(ws);
		extra = ws->titleH + ws->resizeH;
		ws->presentPending = True;
	}
	wl_conn_send(wb->conn, ws->xdgToplevel, 2, "s", s->title ? s->title : "");	/* set_title */
	if (s->minWidth || s->minHeight)
		wl_conn_send(wb->conn, ws->xdgToplevel, 8, "ii", (int)s->minWidth,
			     s->minHeight ? (int)s->minHeight + extra : 0);
	if (s->maxWidth || s->maxHeight)
		wl_conn_send(wb->conn, ws->xdgToplevel, 7, "ii", (int)s->maxWidth,
			     s->maxHeight ? (int)s->maxHeight + extra : 0);
}

/* ------------------------------------------------------------------ */
/* Output scale                                                       */
/* ------------------------------------------------------------------ */

static void applyScale(WSurf *ws, double scale)
{
	if (scale <= 0 || scale == ws->s->scale)
		return;
	W_SetSurfaceScale(ws->s, scale);	/* new pixels, full repaint */
	ws->presentPending = True;
}

/* wp_fractional_scale_v1.preferred_scale, in 120ths */
static void fractionalHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	(void)id;
	if (opcode == 0)
		applyScale(data, wl_arg_uint(args) / 120.0);
}

/* wl_surface: enter, leave, preferred_buffer_scale (integer scales) */
static void surfaceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;

	(void)id;
	if (opcode == 2 && ws->fractional == 0)
		applyScale(ws, (double)wl_arg_int(args));
}

/*
 * zwaymaker_dockapp_pointer_v1.motion(x, y): the pointer outside the
 * dockapp; over it, wl_pointer tells the same. A motion to the handlers
 * of the dockapp's window, its coordinates beyond the window's size.
 */
static void iconPointerHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WSurf *ws = data;
	WMEvent ev;
	double x, y;

	(void)id;
	if (opcode != 0 || ws->wb->pointerFocus == ws || ws->s->view == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = MotionNotify;
	ev.window = ws->s->view;
	x = wl_arg_fixed(args);
	y = wl_arg_fixed(args);
	ev.x = x < 0 ? -(int)(1 - x) : (int)x;	/* down, as floor() */
	ev.y = y < 0 ? -(int)(1 - y) : (int)y;
	ev.state = ws->wb->mods & 0xff;
	ev.time = W_CurrentTime();
	/* straight to the window's own handlers: no view is under a pointer
	 * outside, and the pointer's focus and crossings stay where they are */
	ev.view = ws->s->view;
	W_CallEventHandlers(ws->s->view, &ev);
}

static void createRole(WSurf *ws)
{
	WaylandBackend *wb = ws->wb;
	WMSurface *s = ws->s;

	ws->surface = wl_conn_new_id(wb->conn, surfaceHandler, ws);
	wl_conn_send(wb->conn, wb->compositor, 0, "n", ws->surface);	/* create_surface */
	ws->bufferScale = 1;
	if (wb->viewporter && wb->fractionalManager) {
		/* fractional scales: a buffer at the device size, shown at the logical one */
		ws->viewport = wl_conn_new_id(wb->conn, NULL, NULL);
		wl_conn_send(wb->conn, wb->viewporter, 1, "no", ws->viewport, ws->surface);
		ws->fractional = wl_conn_new_id(wb->conn, fractionalHandler, ws);
		wl_conn_send(wb->conn, wb->fractionalManager, 1, "no", ws->fractional, ws->surface);
	}
	if (s->kind == WMSurfaceDockApp && wb->iconManager) {
		/* the content of a tile of the Dock: no frame, no xdg role; the
		 * compositor answers the first commit, without a buffer, with the size */
		ws->frame = False;
		ws->titleH = ws->resizeH = 0;
		ws->configured = False;
		ws->icon = wl_conn_new_id(wb->conn, iconHandler, ws);
		wl_conn_send(wb->conn, wb->iconManager, 1, "noo", ws->icon, 0u, ws->surface);	/* get_toplevel_icon */
		if (wb->dockappPointer && s->followsPointer) {
			/* the pointer wherever it goes (wayeyes) */
			ws->iconPointer = wl_conn_new_id(wb->conn, iconPointerHandler, ws);
			wl_conn_send(wb->conn, wb->dockappPointer, 1, "no", ws->iconPointer, ws->surface);
		}
		wl_conn_send(wb->conn, ws->surface, 6, "");	/* commit, no buffer */
		wl_conn_flush(wb->conn);
		return;
	}
	ws->xdgSurface = wl_conn_new_id(wb->conn, xdgSurfaceHandler, ws);
	wl_conn_send(wb->conn, wb->wmBase, 2, "no", ws->xdgSurface, ws->surface);
	ws->configured = False;

	if (s->kind == WMSurfaceToplevel || s->kind == WMSurfacePanel || s->kind == WMSurfaceMenu ||
	    s->kind == WMSurfaceDockApp) {
		WSurf *parent = s->kind != WMSurfaceToplevel ? ownParentWSurf(s) : NULL;

		ws->xdgToplevel = wl_conn_new_id(wb->conn, toplevelHandler, ws);
		wl_conn_send(wb->conn, ws->xdgSurface, 1, "n", ws->xdgToplevel);
		if (parent && parent->xdgToplevel)
			wl_conn_send(wb->conn, ws->xdgToplevel, 1, "o", parent->xdgToplevel);
		else if (s->foreignParent && wb->importer) {
			/* the dialog of a window of another client: import_toplevel (v2) or
			 * import (v1), then set_parent_of, both opcode 1 */
			ws->imported = wl_conn_new_id(wb->conn, importedHandler, ws);
			wl_conn_send(wb->conn, wb->importer, 1, "ns", ws->imported, s->foreignParent);
			wl_conn_send(wb->conn, ws->imported, 1, "o", ws->surface);
		}
		wl_conn_send(wb->conn, ws->xdgToplevel, 3, "s",
			     WMApplicationID() ? WMApplicationID() : "wings");
		sendToplevelIcon(wb, ws);
		/* a panel, or a window at the level of modal panels (an authentication
		 * asked by another program): a modal dialog, which the compositor
		 * opens over the middle of its window, else of the screen;
		 * get_xdg_dialog, then set_modal */
		if (wb->dialogManager && (s->kind == WMSurfacePanel || s->level == WMModalPanelWindowLevel)) {
			ws->dialog = wl_conn_new_id(wb->conn, NULL, ws);
			wl_conn_send(wb->conn, wb->dialogManager, 1, "no", ws->dialog, ws->xdgToplevel);
			wl_conn_send(wb->conn, ws->dialog, 1, "");
		}
		/* ask for server side decorations; draw our own otherwise; a torn off
		 * menu has its own title bar */
		ws->frame = s->kind != WMSurfaceMenu && !s->fullscreen;
		if (wb->decorationManager && ws->frame) {
			ws->decoration = wl_conn_new_id(wb->conn, decorationHandler, ws);
			wl_conn_send(wb->conn, wb->decorationManager, 1, "no", ws->decoration,
				     ws->xdgToplevel);
			wl_conn_send(wb->conn, ws->decoration, 1, "u", 2u);	/* set_mode server side */
		}
		ws->titleH = ws->frame ? titleHeight(wb) : 0;
		ws->resizeH = resizeBarHeight(ws);
		setHints(ws);
		if (s->fullscreen) {
			/* set_fullscreen: on the output asked for (1, 2...), else where the compositor likes */
			uint32_t out = s->fullscreenOutput > 0 && s->fullscreenOutput <= wb->nOutputs ?
				wb->outputs[s->fullscreenOutput - 1].id : 0u;

			wl_conn_send(wb->conn, ws->xdgToplevel, 11, "o", out);
			ws->sentAsked = s->fullscreenAsked;
		}
	} else {
		/* menus and balloons: popups placed relative to their owner */
		WSurf *parent = parentWSurf(wb, s);
		uint32_t positioner;

		ws->frame = False;
		ws->titleH = ws->resizeH = 0;
		if (parent == NULL || parent->xdgSurface == 0) {
			werror("wayland: popup without a mapped parent");
			return;
		}
		positioner = popupPositioner(wb, ws, parent);
		ws->xdgPopup = wl_conn_new_id(wb->conn, popupHandler, ws);
		wl_conn_send(wb->conn, ws->xdgSurface, 2, "noo", ws->xdgPopup, parent->xdgSurface, positioner);
		wl_conn_send(wb->conn, positioner, 0, "");	/* destroy */
		wl_conn_forget(wb->conn, positioner);
		if (s->kind == WMSurfacePopup && wb->pressSerial) {
			static unsigned grabs;

			/* the keys to it (the arrows, Return, Escape): opened by a click or by a key (F12) */
			wl_conn_send(wb->conn, ws->xdgPopup, 1, "ou", wb->seat, wb->pressSerial);	/* grab */
			ws->grabSeq = ++grabs;
		}
	}
	wl_conn_send(wb->conn, ws->surface, 6, "");	/* initial commit, no buffer */
	wl_conn_flush(wb->conn);
}

static void destroyRole(WSurf *ws)
{
	WaylandBackend *wb = ws->wb;
	int i;

	if (wb->pointerFocus == ws)
		wb->pointerFocus = NULL;
	if (wb->keyFocus == ws)
		wb->keyFocus = NULL;
	for (i = 0; i < MAX_TOUCHES; i++)
		if (wb->touches[i].used && wb->touches[i].ws == ws)
			wb->touches[i].ws = NULL;
	if (ws->inhibitor) {
		wl_conn_send(wb->conn, ws->inhibitor, 0, "");
		wl_conn_forget(wb->conn, ws->inhibitor);
		ws->inhibitor = 0;
	}
	if (ws->decoration) {
		wl_conn_send(wb->conn, ws->decoration, 0, "");
		wl_conn_forget(wb->conn, ws->decoration);
	}
	if (ws->frameCallback) {
		wl_conn_forget(wb->conn, ws->frameCallback);
		ws->frameCallback = 0;
	}
	if (ws->fractional) {
		wl_conn_send(wb->conn, ws->fractional, 0, "");
		wl_conn_forget(wb->conn, ws->fractional);
		ws->fractional = 0;
	}
	if (ws->viewport) {
		wl_conn_send(wb->conn, ws->viewport, 0, "");
		wl_conn_forget(wb->conn, ws->viewport);
		ws->viewport = 0;
	}
	if (ws->imported) {
		wl_conn_send(wb->conn, ws->imported, 0, "");	/* destroy */
		wl_conn_forget(wb->conn, ws->imported);
		ws->imported = 0;
	}
	if (ws->dialog) {
		wl_conn_send(wb->conn, ws->dialog, 0, "");	/* destroy, before its toplevel */
		wl_conn_forget(wb->conn, ws->dialog);
		ws->dialog = 0;
	}
	if (ws->xdgToplevel) {
		wl_conn_send(wb->conn, ws->xdgToplevel, 0, "");
		wl_conn_forget(wb->conn, ws->xdgToplevel);
	}
	if (ws->iconPointer) {
		wl_conn_send(wb->conn, ws->iconPointer, 0, "");	/* destroy */
		wl_conn_forget(wb->conn, ws->iconPointer);
		ws->iconPointer = 0;
	}
	if (ws->icon) {
		wl_conn_send(wb->conn, ws->icon, 0, "");	/* destroy */
		wl_conn_forget(wb->conn, ws->icon);
		ws->icon = 0;
		ws->s->docked = False;
	}
	if (ws->xdgPopup) {
		wl_conn_send(wb->conn, ws->xdgPopup, 0, "");
		wl_conn_forget(wb->conn, ws->xdgPopup);
	}
	if (ws->xdgSurface) {
		wl_conn_send(wb->conn, ws->xdgSurface, 0, "");
		wl_conn_forget(wb->conn, ws->xdgSurface);
	}
	if (ws->surface) {
		wl_conn_send(wb->conn, ws->surface, 0, "");
		wl_conn_forget(wb->conn, ws->surface);
	}
	for (i = 0; i < MAX_BUFFERS; i++)
		destroyBuffer(wb, &ws->buffers[i]);
	ws->decoration = ws->xdgToplevel = ws->xdgPopup = ws->xdgSurface = ws->surface = 0;
	ws->grabSeq = 0;
	ws->configured = False;
	wl_conn_flush(wb->conn);
}

/* ------------------------------------------------------------------ */
/* Backend operations                                                 */
/* ------------------------------------------------------------------ */

static void wbDestroy(WMBackend *b)
{
	WaylandBackend *wb = WB(b);
	int i;

	WMSetLaunchTokenProvider(NULL, NULL);
	WMRemoveNotificationObserver(wb);
	destroyBuffer(wb, &wb->appIconBuffer);
	if (wb->appIconImage)
		RReleaseImage(wb->appIconImage);
	wfree(wb->startupToken);
	wfree(wb->preedit);
	wfree(wb->commitText);
	if (wb->repeatTimer)
		WMDeleteTimerHandler(wb->repeatTimer);
	if (wb->inputHandler)
		WMDeleteInputHandler(wb->inputHandler);
	for (i = 0; i < wb->nOffers; i++) {
		WMFreeArray(wb->offers[i]->mimeTypes);
		wfree(wb->offers[i]);
	}
	if (wb->receives)
		WMFreeArray(wb->receives);
	if (wb->cursorBuffer.buffer)
		destroyBuffer(wb, &wb->cursorBuffer);
	WMFreeArray(wb->surfaces);
	W_XkbFreeKeymap(wb->keymap);
	wl_conn_flush(wb->conn);
	wl_conn_close(wb->conn);
	wfree(wb);
}

static void wbScreenSize(WMBackend *b, unsigned *w, unsigned *h)
{
	*w = WB(b)->screenW;
	*h = WB(b)->screenH;
}

static Bool allocPixels(WMSurface *s, unsigned w, unsigned h)
{
	unsigned pw = W_ScaledLength(w, s->scale), ph = W_ScaledLength(h, s->scale);
	uint32_t *p = calloc(pw && ph ? (size_t)pw * ph : 1, 4);

	if (p == NULL)
		return False;
	free(s->pixels);
	s->pixels = p;
	s->width = w;
	s->height = h;
	s->pixelWidth = pw;
	s->pixelHeight = ph;
	s->stride = pw;
	return True;
}

static Bool wbCreateSurface(WMBackend *b, WMSurface *s)
{
	WSurf *ws = wmalloc(sizeof(WSurf));

	if (!allocPixels(s, s->width, s->height)) {
		wfree(ws);
		return False;
	}
	ws->wb = WB(b);
	ws->s = s;
	s->backendData = ws;
	WMAddToArray(WB(b)->surfaces, ws);
	return True;
}

static void wbDestroySurface(WMBackend *b, WMSurface *s)
{
	WSurf *ws = wsurf(s);

	destroyRole(ws);
	WMRemoveFromArray(WB(b)->surfaces, ws);
	free(s->pixels);
	s->pixels = NULL;
	wfree(ws);
}

static Bool wbResizeSurface(WMBackend *b, WMSurface *s, unsigned w, unsigned h)
{
	WSurf *ws = wsurf(s);

	(void)b;
	if (!allocPixels(s, w, h))
		return False;
	ws->presentPending = True;
	/* popups are repositioned by mapping them again */
	return True;
}

static void wbMoveSurface(WMBackend *b, WMSurface *s, int x, int y)
{
	WaylandBackend *wb = WB(b);
	WSurf *ws = wsurf(s), *parent;

	/* clients cannot place toplevels; popups take it at their next map */
	s->x = x;
	s->y = y;
	/* a torn off menu kept over its window, dragged: moved there at once (xdg_popup.reposition) */
	if (s->kind == WMSurfaceAttachedMenu && ws && ws->xdgPopup && wb->wmBaseVersion >= 3 &&
	    (parent = parentWSurf(wb, s)) != NULL && parent->xdgSurface) {
		uint32_t positioner = popupPositioner(wb, ws, parent);

		wl_conn_send(wb->conn, ws->xdgPopup, 2, "ou", positioner, ++wb->repositionToken);
		wl_conn_send(wb->conn, positioner, 0, "");	/* destroy */
		wl_conn_forget(wb->conn, positioner);
		wl_conn_flush(wb->conn);
		/*
		 * There only once the compositor says so (its configure): until then
		 * the pointer's coordinates are still from where it is, and taking the
		 * place asked for would add each move twice, the menu running away.
		 */
		if (ws->placed) {
			s->x = ws->placedX;
			s->y = ws->placedY;
			if (s->view) {
				s->view->pos.x = ws->placedX;
				s->view->pos.y = ws->placedY;
			}
		}
	}
}

static void wbMapSurface(WMBackend *b, WMSurface *s, Bool mapped)
{
	WSurf *ws = wsurf(s);

	(void)b;
	if (s->kind == WMSurfaceDragIcon)
		return;	/* drag icons need wl_data_device drags: not shown */
	if (mapped && !ws->mapped) {
		ws->mapped = True;
		createRole(ws);
	} else if (!mapped && ws->mapped) {
		ws->mapped = False;
		destroyRole(ws);
	}
}

static void wbRaiseLower(WMBackend *b, WMSurface *s)
{
	(void)b;
	(void)s;	/* the compositor owns the stacking order */
}

static void wbUpdateInfo(WMBackend *b, WMSurface *s)
{
	WSurf *ws = wsurf(s);
	WaylandBackend *wb = ws->wb;

	(void)b;
	setHints(ws);
	/* fullscreen on another monitor now (WMSetWindowFullscreenOutput once shown) */
	if (ws->xdgToplevel && s->fullscreen && s->fullscreenAsked != ws->sentAsked) {
		uint32_t out = s->fullscreenOutput > 0 && s->fullscreenOutput <= wb->nOutputs ?
			wb->outputs[s->fullscreenOutput - 1].id : 0u;

		wl_conn_send(wb->conn, ws->xdgToplevel, 11, "o", out);
		ws->sentAsked = s->fullscreenAsked;
	}
	if (ws->frame && ws->configured)
		commitSurface(ws);
	wl_conn_flush(ws->wb->conn);
}

static void wbPresent(WMBackend *b, WMSurface *s, WMRect damage)
{
	WSurf *ws = wsurf(s);

	(void)b;
	ws->presentPending = True;
	/* the view's damage, below the title bar */
	addDamage(ws, damage.pos.x, damage.pos.y + ws->titleH, (int)damage.size.width, (int)damage.size.height);
	commitFrame(ws);
}

static uint32_t cursorShape(WMCursorShape c)
{
	switch (c) {
	case WCText: return 9;
	case WCPointer: return 4;
	case WCMove: return 13;
	case WCResizeH: return 26;
	case WCResizeV: return 27;
	case WCWait: return 6;
	case WCCrosshair: return 8;
	case WCNotAllowed: return 15;
	default: return 1;
	}
}

/* the CSS name of a shape: its drawing in libwings (WCursors.h) */
static const char *cursorName(WMCursorShape c)
{
	switch (c) {
	case WCText: return "text";
	case WCPointer: return "pointer";
	case WCMove: return "move";
	case WCResizeH: return "ew-resize";
	case WCResizeV: return "ns-resize";
	case WCWait: return "wait";
	case WCCrosshair: return "crosshair";
	case WCNotAllowed: return "not-allowed";
	default: return "default";
	}
}

/*
 * Without cursor-shape the pointer is ours to draw: libwings' cursor of the
 * shape, at the size the session asks (XCURSOR_SIZE, 24), on a surface of
 * its own. The new image is shown before the
 * old buffer goes.
 */
static void ensureCursorImage(WaylandBackend *wb, WMCursorShape c)
{
	const char *env = getenv("XCURSOR_SIZE");
	const char *theme = getenv("XCURSOR_THEME");
	int size = env && atoi(env) >= 8 && atoi(env) <= 256 ? atoi(env) : 24, hx = 0, hy = 0, p;
	int dark = theme && strcmp(theme, "Waymaker-Dark") == 0;	/* the dark themes' cursors */
	ShmBuffer old = wb->cursorBuffer, fresh;
	RImage *img;

	if (wb->cursorBuffer.buffer && wb->cursorDrawn == c)
		return;
	img = WMRenderCursor(cursorName(c), size, 0, dark, &hx, &hy);
	if (img == NULL)
		return;
	memset(&fresh, 0, sizeof(fresh));
	if (!createBuffer(wb, &fresh, (unsigned)img->width, (unsigned)img->height)) {
		RReleaseImage(img);
		return;
	}
	for (p = 0; p < img->width * img->height; p++) {
		const unsigned char *s = img->data + (size_t)p * 4;
		unsigned a = s[3];
		/* premultiplied ARGB8888 */
		uint32_t px = (uint32_t)a << 24 | (uint32_t)(s[0] * a / 255) << 16 | (uint32_t)(s[1] * a / 255) << 8 |
			      (uint32_t)(s[2] * a / 255);

		memcpy(fresh.data + (size_t)p * 4, &px, 4);
	}
	if (wb->cursorSurface == 0) {
		wb->cursorSurface = wl_conn_new_id(wb->conn, NULL, NULL);
		wl_conn_send(wb->conn, wb->compositor, 0, "n", wb->cursorSurface);
	}
	wb->cursorBuffer = fresh;
	wb->cursorDrawn = c;
	wb->cursorHotX = hx;
	wb->cursorHotY = hy;
	wl_conn_send(wb->conn, wb->cursorSurface, 1, "oii", wb->cursorBuffer.buffer, 0, 0);
	wl_conn_send(wb->conn, wb->cursorSurface, 2, "iiii", 0, 0, img->width, img->height);
	wl_conn_send(wb->conn, wb->cursorSurface, 6, "");
	RReleaseImage(img);
	if (old.buffer)
		destroyBuffer(wb, &old);
}

static void applyCursor(WaylandBackend *wb, WMCursorShape c)
{
	if (wb->pointer == 0 || wb->pointerSerial == 0)
		return;
	if (wb->cursorShapeDevice) {
		wl_conn_send(wb->conn, wb->cursorShapeDevice, 1, "uu", wb->pointerSerial, cursorShape(c));
	} else {
		ensureCursorImage(wb, c);
		if (wb->cursorSurface)
			wl_conn_send(wb->conn, wb->pointer, 0, "uoii", wb->pointerSerial, wb->cursorSurface,
				     wb->cursorHotX, wb->cursorHotY);
	}
	wl_conn_flush(wb->conn);
}

static void wbSetCursor(WMBackend *b, WMSurface *s, WMCursorShape c)
{
	WaylandBackend *wb = WB(b);

	(void)s;
	if (wb->cursor == c)
		return;
	wb->cursor = c;
	applyCursor(wb, c);
}

static void inhibitorHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	(void)data;
	(void)id;
	(void)opcode;
	(void)args;	/* active, inactive: nothing to do */
}

/*
 * zwp_text_input_v3: enable with the field's box and commit while a text
 * field has the focus (once the compositor entered its surface), disable
 * when it loses it. The text comes as keys (the virtual keyboard types):
 * the text input's own events are not needed.
 */
static void textSend(WaylandBackend *wb, Bool enable)
{
	if (enable) {
		wl_conn_send(wb->conn, wb->textInput, 1, "");	/* enable */
		wl_conn_send(wb->conn, wb->textInput, 5, "uu", 0u, 0u);	/* set_content_type: normal */
		wl_conn_send(wb->conn, wb->textInput, 6, "iiii", wb->textRect[0], wb->textRect[1], wb->textRect[2],
			     wb->textRect[3]);	/* set_cursor_rectangle */
	} else {
		wl_conn_send(wb->conn, wb->textInput, 2, "");	/* disable */
	}
	wl_conn_send(wb->conn, wb->textInput, 7, "");	/* commit */
	wb->textEnabled = enable;
	wl_conn_flush(wb->conn);
}

/* a TextInput event to the window with the keyboard */
static void sendTextInput(WaylandBackend *wb, int detail, const char *text, int begin, int end)
{
	WMEvent ev;

	if (wb->keyFocus == NULL || wb->keyFocus->s->view == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = TextInput;
	ev.window = wb->keyFocus->s->view;
	ev.time = (unsigned long)wgetmilliseconds();
	ev.detail = detail;
	ev.string = text;
	ev.cursorBegin = begin;
	ev.cursorEnd = end;
	WMHandleEvent(&ev);
}

static void textInputHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	if (opcode == 2) {	/* preedit_string(text, cursor_begin, cursor_end) */
		const char *t = wl_arg_string(args);

		wfree(wb->preedit);
		wb->preedit = wstrdup(t ? t : "");
		wb->preeditBegin = wl_arg_int(args);
		wb->preeditEnd = wl_arg_int(args);
		return;
	}
	if (opcode == 3) {	/* commit_string(text) */
		const char *t = wl_arg_string(args);

		wfree(wb->commitText);
		wb->commitText = t ? wstrdup(t) : NULL;
		return;
	}
	if (opcode == 4)	/* delete_surrounding_text: no surrounding text is ever told */
		return;
	if (opcode == 5) {	/* done(serial): the text written, then the one composed (or none) */
		char *commit = wb->commitText, *pre = wb->preedit;

		wb->commitText = wb->preedit = NULL;
		if (commit)
			sendTextInput(wb, WMTextInputCommit, commit, -1, -1);
		if (pre && *pre) {
			sendTextInput(wb, WMTextInputPreedit, pre, wb->preeditBegin, wb->preeditEnd);
			wb->preeditSent = True;
		} else if (wb->preeditSent) {
			sendTextInput(wb, WMTextInputPreedit, "", -1, -1);
			wb->preeditSent = False;
		}
		wfree(commit);
		wfree(pre);
		return;
	}
	if (opcode == 0) {	/* enter(surface) */
		wb->textEntered = wl_arg_uint(args);
		if (wb->textWanted && wb->textWanted == wb->textEntered)
			textSend(wb, True);
	} else if (opcode == 1) {	/* leave(surface) */
		wb->textEntered = 0;
		wb->textEnabled = False;
	}
}

static void launchTokenDone(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	char **result = data;

	(void)id;
	if (opcode == 0 && *result == NULL) {	/* done(token) */
		const char *token = wl_arg_string(args);

		*result = token ? wstrdup(token) : NULL;
	}
}

/*
 * A token for a program about to be started (WMSetLaunchTokenProvider):
 * asked to the compositor with the click or key that started it and the
 * window it was in, so that the program's window may come forward
 */
static char *launchToken(void *data)
{
	WaylandBackend *wb = data;
	char *result = NULL;
	uint32_t token;

	if (wb->activation == 0)
		return NULL;
	token = wl_conn_new_id(wb->conn, launchTokenDone, &result);
	wl_conn_send(wb->conn, wb->activation, 1, "n", token);	/* get_activation_token */
	if (wb->seat && wb->pressSerial)
		wl_conn_send(wb->conn, token, 0, "uo", wb->pressSerial, wb->seat);	/* set_serial */
	if (wb->keyFocus && wb->keyFocus->surface)
		wl_conn_send(wb->conn, token, 2, "o", wb->keyFocus->surface);	/* set_surface */
	wl_conn_send(wb->conn, token, 3, "");	/* commit: done comes at once */
	wl_conn_roundtrip(wb->conn);
	wl_conn_send(wb->conn, token, 4, "");	/* destroy */
	wl_conn_forget(wb->conn, token);
	wl_conn_flush(wb->conn);
	return result;
}

/*
 * xdg-toplevel-icon: the program's icon (WMSetApplicationIconImage) as the
 * icon of its window, square, premultiplied ARGB; the compositor keeps a
 * copy, the buffer stays until the icon changes
 */
static void sendToplevelIcon(struct WaylandBackend *wb, struct WSurf *ws)
{
	RImage *img = wb->base.screen ? WMGetApplicationIconImage(wb->base.screen) : NULL;
	uint32_t icon;

	if (wb->toplevelIcons == 0 || ws->xdgToplevel == 0 || img == NULL || img->width == 0 || img->height == 0)
		return;
	if (img != wb->appIconImage || wb->appIconBuffer.buffer == 0) {
		int side = img->width > img->height ? img->width : img->height, x, y;
		int ox = (side - img->width) / 2, oy = (side - img->height) / 2;
		int bpp = img->format == RRGBAFormat ? 4 : 3;

		destroyBuffer(wb, &wb->appIconBuffer);
		if (wb->appIconImage)
			RReleaseImage(wb->appIconImage);
		wb->appIconImage = NULL;
		if (!createBuffer(wb, &wb->appIconBuffer, (unsigned)side, (unsigned)side))
			return;
		memset(wb->appIconBuffer.data, 0, wb->appIconBuffer.size);
		for (y = 0; y < img->height; y++)
			for (x = 0; x < img->width; x++) {
				const unsigned char *p = img->data + ((size_t)y * img->width + x) * (size_t)bpp;
				unsigned a = bpp == 4 ? p[3] : 255;
				uint32_t *d = (uint32_t *)(void *)wb->appIconBuffer.data + (size_t)(y + oy) * side + x + ox;

				*d = (uint32_t)a << 24 | (uint32_t)(p[0] * a / 255) << 16 | (uint32_t)(p[1] * a / 255) << 8 |
					(uint32_t)(p[2] * a / 255);
			}
		wb->appIconImage = RRetainImage(img);
	}
	icon = wl_conn_new_id(wb->conn, NULL, NULL);
	wl_conn_send(wb->conn, wb->toplevelIcons, 1, "n", icon);	/* create_icon */
	wl_conn_send(wb->conn, icon, 2, "oi", wb->appIconBuffer.buffer, 1);	/* add_buffer, scale 1 */
	wl_conn_send(wb->conn, wb->toplevelIcons, 2, "oo", ws->xdgToplevel, icon);	/* set_icon */
	wl_conn_send(wb->conn, icon, 0, "");	/* destroy: the compositor has it */
	wl_conn_forget(wb->conn, icon);
}

/* the program's icon set again: every window shows the new one */
static void applicationIconChanged(void *observer, WMNotification *n)
{
	WaylandBackend *wb = observer;
	WMArrayIterator iter;
	WSurf *ws;

	if (WMGetNotificationObject(n) != wb->base.screen)
		return;
	WM_ITERATE_ARRAY(wb->surfaces, ws, iter)
		sendToplevelIcon(wb, ws);
	wl_conn_flush(wb->conn);
}

/* the token another program gave for a window of ours: the next one shown is activated with it */
static void wbSetActivationToken(WMBackend *b, const char *token)
{
	WaylandBackend *wb = b->data;

	wfree(wb->startupToken);
	wb->startupToken = token && *token ? wstrdup(token) : NULL;
}

/* the last commit not shown yet (its wl_surface.frame pending): frameDone flushes then */
static Bool wbSurfaceBusy(WMBackend *b, WMSurface *s)
{
	WSurf *ws = wsurf(s);

	(void)b;
	return ws != NULL && ws->surface != 0 && ws->frameCallback != 0;
}

static void wbTextInput(WMBackend *b, WMSurface *s, Bool active, int x, int y, int width, int height)
{
	WaylandBackend *wb = WB(b);
	WSurf *ws = wsurf(s);

	if (ws == NULL || wb->textInputManager == 0 || wb->seat == 0 || ws->surface == 0)
		return;
	if (wb->textInput == 0) {
		wb->textInput = wl_conn_new_id(wb->conn, textInputHandler, wb);
		wl_conn_send(wb->conn, wb->textInputManager, 1, "no", wb->textInput, wb->seat);	/* get_text_input */
	}
	if (active && wb->textEnabled && wb->textWanted == ws->surface) {
		/* the cursor moved: its box only (enable again would start the composing over) */
		wb->textRect[0] = x;
		wb->textRect[1] = y;
		wb->textRect[2] = width;
		wb->textRect[3] = height;
		wl_conn_send(wb->conn, wb->textInput, 6, "iiii", x, y, width, height);	/* set_cursor_rectangle */
		wl_conn_send(wb->conn, wb->textInput, 7, "");	/* commit */
		wl_conn_flush(wb->conn);
	} else if (active) {
		wb->textWanted = ws->surface;
		wb->textRect[0] = x;
		wb->textRect[1] = y;
		wb->textRect[2] = width;
		wb->textRect[3] = height;
		if (wb->textEntered == ws->surface)
			textSend(wb, True);
		else
			wl_conn_flush(wb->conn);	/* on enter */
	} else if (wb->textWanted == ws->surface) {
		wb->textWanted = 0;
		if (wb->textEnabled)
			textSend(wb, False);
	}
}

/* zwp_keyboard_shortcuts_inhibit_manager_v1.inhibit_shortcuts while capturing a key */
static void wbInhibitShortcuts(WMBackend *b, WMSurface *s, Bool inhibit)
{
	WaylandBackend *wb = WB(b);
	WSurf *ws = wsurf(s);

	if (ws == NULL || wb->inhibitManager == 0 || wb->seat == 0 || ws->surface == 0)
		return;
	if (inhibit && ws->inhibitor == 0) {
		ws->inhibitor = wl_conn_new_id(wb->conn, inhibitorHandler, ws);
		wl_conn_send(wb->conn, wb->inhibitManager, 1, "noo", ws->inhibitor, ws->surface, wb->seat);
	} else if (!inhibit && ws->inhibitor) {
		wl_conn_send(wb->conn, ws->inhibitor, 0, "");
		wl_conn_forget(wb->conn, ws->inhibitor);
		ws->inhibitor = 0;
	}
	wl_conn_flush(wb->conn);
}

static void wbBeginMove(WMBackend *b, WMSurface *s)
{
	WSurf *ws = wsurf(s);

	(void)b;
	if (ws->xdgToplevel == 0 || !ws->configured) {
		ws->pendingMove = True;	/* as soon as the compositor has shown it */
		return;
	}
	/* xdg_toplevel.move(seat, serial of the button press) */
	wl_conn_send(WB(b)->conn, ws->xdgToplevel, 5, "ou", WB(b)->seat, WB(b)->buttonSerial);
	wl_conn_flush(WB(b)->conn);
}

static void wbBell(WMBackend *b)
{
	(void)b;
	/* xdg-system-bell would go here; a terminal bell is enough */
	fputc('\a', stderr);
}

static Bool wbDispatch(WMBackend *b, int timeout_ms)
{
	WaylandBackend *wb = WB(b);
	int n;

	(void)timeout_ms;	/* blocking happens in poll(2) on our fd */
	wl_conn_flush(wb->conn);
	n = wl_conn_dispatch(wb->conn, 0);
	if (n < 0 && wl_conn_error(wb->conn)) {
		werror("wayland: %s", wl_conn_error_message(wb->conn));
		exit(1);
	}
	return n > 0;
}

/* --- selections ----------------------------------------------------------- */

static Offer *findOffer(WaylandBackend *wb, uint32_t id)
{
	int i;

	for (i = 0; i < wb->nOffers; i++)
		if (wb->offers[i]->id == id)
			return wb->offers[i];
	return NULL;
}

static void dropOffer(WaylandBackend *wb, uint32_t id)
{
	int i;

	for (i = 0; i < wb->nOffers; i++)
		if (wb->offers[i]->id == id) {
			Offer *o = wb->offers[i];

			wl_conn_send(wb->conn, o->id, o->primary ? 1 : 2, "");	/* destroy */
			wl_conn_forget(wb->conn, o->id);
			WMFreeArray(o->mimeTypes);
			wfree(o);
			memmove(wb->offers + i, wb->offers + i + 1, sizeof(Offer *) * (size_t)(wb->nOffers - i - 1));
			wb->nOffers--;
			return;
		}
}

static void offerHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;
	Offer *o = findOffer(wb, id);

	if (o && opcode == 0)	/* offer(mime_type) */
		WMAddToArray(o->mimeTypes, wstrdup(wl_arg_string(args)));
}

static void newOffer(WaylandBackend *wb, uint32_t id, Bool primary)
{
	Offer *o;

	if (wb->nOffers == 16) {
		/* the oldest stale one (a drag's offers are never selected): never the
		 * clipboard or the primary selection of now, or pasting gets nothing */
		int i;

		for (i = 0; i < wb->nOffers; i++)
			if (wb->offers[i]->id != wb->currentOffer[WMSelectionClipboard] &&
			    wb->offers[i]->id != wb->currentOffer[WMSelectionPrimary] && wb->offers[i]->id != wb->dndOffer) {
				dropOffer(wb, wb->offers[i]->id);
				break;
			}
	}
	o = wmalloc(sizeof(Offer));
	o->id = id;
	o->primary = primary;
	o->mimeTypes = WMCreateArrayWithDestructor(4, wfree);
	wb->offers[wb->nOffers++] = o;
	wl_conn_set_handler(wb->conn, id, offerHandler, wb);
}

static void selectionEvent(WaylandBackend *wb, int which, uint32_t offer)
{
	uint32_t old = wb->currentOffer[which];

	wb->currentOffer[which] = offer;
	if (old && old != offer)
		dropOffer(wb, old);
}

/* --- what other programs drag over our windows (wl_data_device enter ... drop) --- */

#define DND_COPY 1u
#define DND_MOVE 2u
#define DND_FETCH_MS 3000	/* the source writes its data in this time, else nothing is dropped */

/* the view the drag is over, and where in it (the window's title bar above its content) */
static W_View *dndView(WaylandBackend *wb, int *x, int *y)
{
	WSurf *ws = wb->dndSurf;

	if (ws == NULL || ws->s == NULL || ws->s->view == NULL)
		return NULL;
	*x = (int)wb->dndX;
	*y = (int)wb->dndY - ws->titleH;
	return ws->s->view;
}

/* the destination there tells whether the drag would be taken: accept and the actions said */
static void dndMotion(WaylandBackend *wb)
{
	int x = 0, y = 0;
	W_View *view = dndView(wb, &x, &y);
	WMDragOperationType op = view ? W_DragExternalMotion(wb->base.screen, view, x, y) : WDOperationNone;
	Offer *o = findOffer(wb, wb->dndOffer);

	if (o == NULL)
		return;
	/* accept(serial, mime or NULL), set_actions(actions, preferred) */
	wl_conn_send(wb->conn, o->id, 0, "us", wb->dndSerial, op != WDOperationNone ? "text/uri-list" : NULL);
	if (op != WDOperationNone)
		wl_conn_send(wb->conn, o->id, 4, "uu", DND_COPY | DND_MOVE, DND_COPY);
	else
		wl_conn_send(wb->conn, o->id, 4, "uu", 0u, 0u);
	wl_conn_flush(wb->conn);
}

static void dndEnd(WaylandBackend *wb)
{
	uint32_t offer = wb->dndOffer;

	W_DragExternalLeave(wb->base.screen);
	wb->dndOffer = 0;
	wb->dndSurf = NULL;
	if (offer && offer != wb->currentOffer[WMSelectionClipboard])
		dropOffer(wb, offer);
}

/* the data of the offer dropped, read from the source (ours: from the view it began in) */
static WMData *dndFetch(void *ctx, const char *type)
{
	WaylandBackend *wb = ctx;
	Offer *o = findOffer(wb, wb->dndOffer);
	WMData *data;
	int fds[2];
	char buf[4096];

	if (wb->dragSource)
		return W_DragFetchExternal(wb->base.screen, (char *)type);
	if (o == NULL || pipe(fds) != 0)
		return NULL;
	wl_conn_send(wb->conn, o->id, 1, "sh", type, fds[1]);	/* receive(mime, fd) */
	wl_conn_flush(wb->conn);
	close(fds[1]);
	data = WMCreateDataWithCapacity(1024);
	for (;;) {
		struct pollfd pfd = { fds[0], POLLIN, 0 };
		ssize_t n;

		if (poll(&pfd, 1, DND_FETCH_MS) <= 0)
			break;
		n = read(fds[0], buf, sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		WMAppendDataBytes(data, buf, (unsigned)n);
	}
	close(fds[0]);
	return data;
}

static void dndDrop(WaylandBackend *wb)
{
	int x = 0, y = 0;
	W_View *view = dndView(wb, &x, &y);
	Offer *o = findOffer(wb, wb->dndOffer);
	Bool taken = view && o && W_DragExternalDrop(wb->base.screen, view, x, y, wb->mods & 0xff, dndFetch, wb);

	if (taken && o)
		wl_conn_send(wb->conn, o->id, 3, "");	/* finish */
	wl_conn_flush(wb->conn);
	dndEnd(wb);
}

static void dataDeviceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	switch (opcode) {
	case 0:	/* data_offer(new id) */
		newOffer(wb, wl_arg_uint(args), False);
		break;
	case 1: {	/* enter(serial, surface, x, y, offer or 0) */
		uint32_t serial = wl_arg_uint(args), surface = wl_arg_uint(args);
		double x = wl_arg_fixed(args), y = wl_arg_fixed(args);
		uint32_t offer = wl_arg_uint(args);
		Offer *o;

		if (wb->dndOffer && wb->dndOffer != offer)
			dndEnd(wb);
		wb->dndSerial = serial;
		wb->dndSurf = surfaceById(wb, surface);
		wb->dndX = x;
		wb->dndY = y;
		wb->dndOffer = offer;
		if ((o = findOffer(wb, offer)) != NULL && wb->dndSurf && wb->dndSurf->s && wb->dndSurf->s->view) {
			W_DragExternalEnter(wb->base.screen, wb->dndSurf->s->view, o->mimeTypes);
			dndMotion(wb);
		}
		break;
	}
	case 2:	/* leave */
		dndEnd(wb);
		break;
	case 3:	/* motion(time, x, y) */
		(void)wl_arg_uint(args);
		wb->dndX = wl_arg_fixed(args);
		wb->dndY = wl_arg_fixed(args);
		if (wb->dndOffer)
			dndMotion(wb);
		break;
	case 4:	/* drop */
		if (wb->dndOffer)
			dndDrop(wb);
		break;
	case 5:	/* selection(offer or 0) */
		selectionEvent(wb, WMSelectionClipboard, wl_arg_uint(args));
		break;
	default:
		break;
	}
}

static void primaryDeviceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	if (opcode == 0)
		newOffer(wb, wl_arg_uint(args), True);
	else if (opcode == 1)
		selectionEvent(wb, WMSelectionPrimary, wl_arg_uint(args));
}

static void writeAll(int fd, const void *buf, size_t len)
{
	const char *p = buf;

	while (len > 0) {
		ssize_t n = write(fd, p, len);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return;
		p += n;
		len -= (size_t)n;
	}
}

static void sourceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;
	int which = id == wb->source[WMSelectionPrimary] ? WMSelectionPrimary : WMSelectionClipboard;
	Bool primary = which == WMSelectionPrimary;
	unsigned sendOp = primary ? 0 : 1, cancelOp = primary ? 1 : 2;

	if (opcode == sendOp) {
		const char *mime = wl_arg_string(args);
		char *m = wstrdup(mime ? mime : "text/plain");
		int fd = wl_arg_fd(args);
		WMData *d = W_ConvertSelection(wb->base.screen, (WMSelectionType)which, m);

		if (d) {
			writeAll(fd, WMDataBytes(d), WMGetDataLength(d));
			WMReleaseData(d);
		}
		close(fd);
		wfree(m);
	} else if (opcode == cancelOp) {
		wl_conn_send(wb->conn, id, 1, "");	/* destroy */
		wl_conn_forget(wb->conn, id);
		if (wb->source[which] == id) {
			wb->source[which] = 0;
			W_LoseSelection(wb->base.screen, (WMSelectionType)which);
		}
	}
}

/* --- dragging out of the program (wl_data_device.start_drag) ------------------ */

static void endExternalDrag(WaylandBackend *wb, Bool deposited)
{
	if (wb->dragSource) {
		wl_conn_send(wb->conn, wb->dragSource, 1, "");	/* wl_data_source.destroy */
		wl_conn_forget(wb->conn, wb->dragSource);
		wb->dragSource = 0;
	}
	if (wb->dragIcon) {
		wl_conn_send(wb->conn, wb->dragIcon, 0, "");	/* wl_surface.destroy */
		wl_conn_forget(wb->conn, wb->dragIcon);
		wb->dragIcon = 0;
	}
	destroyBuffer(wb, &wb->dragBuffer);
	wl_conn_flush(wb->conn);
	W_DragExternalEnded(wb->base.screen, deposited);
}

static void dragSourceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	switch (opcode) {
	case 1: {	/* send(mime, fd): the destination wants the data */
		const char *mime = wl_arg_string(args);
		char *m = wstrdup(mime ? mime : "text/plain");
		int fd = wl_arg_fd(args);
		WMData *d = W_DragFetchExternal(wb->base.screen, m);

		if (d) {
			writeAll(fd, WMDataBytes(d), WMGetDataLength(d));
			WMReleaseData(d);
		}
		close(fd);
		wfree(m);
		break;
	}
	case 2:	/* cancelled */
		endExternalDrag(wb, False);
		break;
	case 4:	/* dnd_finished */
		endExternalDrag(wb, True);
		break;
	default:	/* target, dnd_drop_performed, action */
		break;
	}
}

/*
 * The drag goes on in the compositor: a data source offering the types, the
 * drag image as its icon (its hotspot where the pointer took it), started
 * with the serial of the button press that began it.
 */
static Bool wbStartDrag(WMBackend *b, WMSurface *origin, WMArray *types, const uint32_t *pixels, unsigned w,
			unsigned h, int hotX, int hotY)
{
	WaylandBackend *wb = WB(b);
	WSurf *ws = wsurf(origin);
	char *m;
	WMArrayIterator iter;

	if (wb->dataDeviceManager == 0 || wb->dataDevice == 0 || ws == NULL || ws->surface == 0 || wb->dragSource)
		return False;
	wb->dragSource = wl_conn_new_id(wb->conn, dragSourceHandler, wb);
	wl_conn_send(wb->conn, wb->dataDeviceManager, 0, "n", wb->dragSource);	/* create_data_source */
	WM_ITERATE_ARRAY(types, m, iter) {
		wl_conn_send(wb->conn, wb->dragSource, 0, "s", m);	/* offer */
	}
	wl_conn_send(wb->conn, wb->dragSource, 2, "u", 1u);	/* set_actions(copy) */
	if (pixels && w > 0 && h > 0 && createBuffer(wb, &wb->dragBuffer, w, h)) {
		memcpy(wb->dragBuffer.data, pixels, (size_t)w * h * 4);
		wb->dragIcon = wl_conn_new_id(wb->conn, NULL, NULL);
		wl_conn_send(wb->conn, wb->compositor, 0, "n", wb->dragIcon);	/* create_surface */
		if (wb->compositorVersion >= 5) {
			wl_conn_send(wb->conn, wb->dragIcon, 1, "oii", wb->dragBuffer.buffer, 0, 0);
			wl_conn_send(wb->conn, wb->dragIcon, 10, "ii", -hotX, -hotY);	/* offset */
		} else {
			wl_conn_send(wb->conn, wb->dragIcon, 1, "oii", wb->dragBuffer.buffer, -hotX, -hotY);
		}
		wl_conn_send(wb->conn, wb->dragIcon, 2, "iiii", 0, 0, (int)w, (int)h);	/* damage */
		wl_conn_send(wb->conn, wb->dragIcon, 6, "");	/* commit */
	}
	/* start_drag(source, origin, icon, serial) */
	wl_conn_send(wb->conn, wb->dataDevice, 0, "ooou", wb->dragSource, ws->surface, wb->dragIcon, wb->buttonSerial);
	wl_conn_flush(wb->conn);
	return True;
}

static void wbSetSelection(WMBackend *b, WMSelectionType sel, WMArray *mimeTypes)
{
	WaylandBackend *wb = WB(b);
	Bool primary = sel == WMSelectionPrimary;
	uint32_t manager = primary ? wb->primaryManager : wb->dataDeviceManager;
	uint32_t device = primary ? wb->primaryDevice : wb->dataDevice;
	uint32_t src;
	char *m;
	WMArrayIterator iter;

	if (manager == 0 || device == 0)
		return;
	if (wb->source[sel]) {
		uint32_t old = wb->source[sel];

		wb->source[sel] = 0;
		wl_conn_send(wb->conn, old, 1, "");
		wl_conn_forget(wb->conn, old);
	}
	src = wl_conn_new_id(wb->conn, sourceHandler, wb);
	wl_conn_send(wb->conn, manager, 0, "n", src);	/* create source */
	WM_ITERATE_ARRAY(mimeTypes, m, iter) {
		wl_conn_send(wb->conn, src, 0, "s", m);	/* offer */
	}
	wb->source[sel] = src;
	/* set_selection(source, serial): opcode 1 for wl_data_device, 0 for primary */
	wl_conn_send(wb->conn, device, primary ? 0 : 1, "ou", src, wb->lastSerial);
	wl_conn_flush(wb->conn);
}

static void wbClearSelection(WMBackend *b, WMSelectionType sel)
{
	WaylandBackend *wb = WB(b);
	Bool primary = sel == WMSelectionPrimary;
	uint32_t device = primary ? wb->primaryDevice : wb->dataDevice;

	if (wb->source[sel] == 0 || device == 0)
		return;
	wl_conn_send(wb->conn, device, primary ? 0 : 1, "ou", 0u, wb->lastSerial);
	wl_conn_send(wb->conn, wb->source[sel], 1, "");
	wl_conn_forget(wb->conn, wb->source[sel]);
	wb->source[sel] = 0;
	wl_conn_flush(wb->conn);
}

static void finishReceive(Receive *r)
{
	WaylandBackend *wb = r->wb;

	WMDeleteInputHandler(r->handler);
	close(r->fd);
	W_DeliverSelectionData(r->request, WMGetDataLength(r->data) ? r->data : NULL);
	WMReleaseData(r->data);
	WMRemoveFromArray(wb->receives, r);
	wfree(r);
}

static void receiveInput(int fd, int mask, void *data)
{
	Receive *r = data;
	char buf[4096];
	ssize_t n;

	(void)mask;
	n = read(fd, buf, sizeof(buf));
	if (n > 0) {
		WMAppendDataBytes(r->data, buf, (unsigned)n);
		return;
	}
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	finishReceive(r);
}

static const char *pickMime(Offer *o, const char *wanted)
{
	static const char *textTypes[] = {
		"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "STRING", "TEXT", NULL
	};
	char *m;
	WMArrayIterator iter;
	int i;

	WM_ITERATE_ARRAY(o->mimeTypes, m, iter) {
		if (strcasecmp(m, wanted) == 0)
			return m;
	}
	if (strncasecmp(wanted, "text/plain", 10) != 0 && strcmp(wanted, "UTF8_STRING") != 0)
		return NULL;
	/* text: the forms of it in order ("text/plain;charset=UTF-8" too), then any text/plain */
	for (i = 0; textTypes[i]; i++)
		WM_ITERATE_ARRAY(o->mimeTypes, m, iter) {
			if (strcasecmp(m, textTypes[i]) == 0)
				return m;
		}
	WM_ITERATE_ARRAY(o->mimeTypes, m, iter) {
		if (strncasecmp(m, "text/plain", 10) == 0)
			return m;
	}
	return NULL;
}

static Bool wbRequestSelection(WMBackend *b, WMSelectionType sel, const char *mime, void *request)
{
	WaylandBackend *wb = WB(b);
	Offer *o = findOffer(wb, wb->currentOffer[sel]);
	const char *m = o ? pickMime(o, mime) : NULL;
	int fds[2];
	Receive *r;

	if (m == NULL || pipe(fds) != 0) {
		W_DeliverSelectionData(request, NULL);
		return False;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	/* receive(mime, fd): opcode 1 on wl_data_offer, 0 on the primary offer */
	wl_conn_send(wb->conn, o->id, o->primary ? 0 : 1, "sh", m, fds[1]);
	wl_conn_flush(wb->conn);
	close(fds[1]);
	r = wmalloc(sizeof(Receive));
	r->wb = wb;
	r->request = request;
	r->fd = fds[0];
	r->data = WMCreateDataWithCapacity(256);
	r->handler = WMAddInputHandler(fds[0], WIReadMask, receiveInput, r);
	WMAddToArray(wb->receives, r);
	return True;
}

/* ------------------------------------------------------------------ */
/* Seat: pointer                                                      */
/* ------------------------------------------------------------------ */

enum { AREA_CONTENT, AREA_TITLE, AREA_MINI, AREA_MAXIMIZE, AREA_CLOSE, AREA_RESIZE_LEFT, AREA_RESIZE, AREA_RESIZE_RIGHT };

static int frameArea(WSurf *ws, double x, double y)
{
	int th = ws->titleH, ch = (int)ws->s->height;

	if (!ws->frame)
		return AREA_CONTENT;
	if (y < th) {
		switch (buttonAt(ws->wb, ws, x, y)) {
		case FB_MINIATURIZE:
			return AREA_MINI;
		case FB_CLOSE:
			return AREA_CLOSE;
		case FB_MAXIMIZE:
			return AREA_MAXIMIZE;
		default:
			return AREA_TITLE;
		}
	}
	if (y >= th + ch) {
		WMDecoration d;

		decorationOf(ws, &d);
		switch (WMDecorationResizeBarArea(ws->wb->base.screen, &d, x)) {
		case WMDecoAreaResizeLeft:
			return AREA_RESIZE_LEFT;
		case WMDecoAreaResizeRight:
			return AREA_RESIZE_RIGHT;
		default:
			return AREA_RESIZE;
		}
	}
	return AREA_CONTENT;
}

static void sendPointer(WaylandBackend *wb, int type, unsigned button, uint32_t time)
{
	WSurf *ws = wb->pointerFocus;
	WMEvent ev;

	if (ws == NULL || ws->s->view == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = ws->s->view;
	ev.time = time;
	ev.x = (int)wb->px;
	ev.y = (int)wb->py - ws->titleH;
	ev.button = button;
	ev.state = (wb->mods & 0xff) | wb->buttons;
	WMHandleEvent(&ev);
}

static void toggleMaximized(WaylandBackend *wb, WSurf *ws)
{
	/* set_maximized / unset_maximized; the configure that follows resizes */
	wl_conn_send(wb->conn, ws->xdgToplevel, ws->maximized ? 10 : 9, "");
	wl_conn_flush(wb->conn);
}

static void frameButton(WaylandBackend *wb, WSurf *ws, int area, Bool pressed, unsigned button,
			uint32_t time)
{
	static const int buttonArea[4] = { AREA_CONTENT, AREA_MINI, AREA_CLOSE, AREA_MAXIMIZE };

	if (!pressed) {
		int was = ws->pressedButton;

		ws->pressedButton = 0;
		if (was && area == buttonArea[was]) {
			if (was == 1)
				wl_conn_send(wb->conn, ws->xdgToplevel, 13, "");	/* set_minimized */
			else if (was == 3)
				toggleMaximized(wb, ws);
			else
				sendToolkitEvent(ws, ClientMessage, 0, 0, WMWindowCloseRequest);
		}
		if (was)
			commitSurface(ws);
		return;
	}
	switch (area) {
	case AREA_MINI:
		ws->pressedButton = 1;
		commitSurface(ws);
		break;
	case AREA_CLOSE:
		ws->pressedButton = 2;
		commitSurface(ws);
		break;
	case AREA_MAXIMIZE:
		ws->pressedButton = 3;
		commitSurface(ws);
		break;
	case AREA_TITLE:
		if (button == BTN_RIGHT)	/* show_window_menu(seat, serial, x, y) */
			wl_conn_send(wb->conn, ws->xdgToplevel, 4, "ouii", wb->seat, wb->buttonSerial,
				     (int)wb->px, (int)wb->py);
		else if (button == BTN_LEFT && ws->lastTitleClick && time - ws->lastTitleClick < 400) {
			ws->lastTitleClick = 0;	/* double click */
			if (!ws->s->fixedSize)
				toggleMaximized(wb, ws);
		} else if (button == BTN_LEFT) {	/* move(seat, serial) */
			ws->lastTitleClick = time ? time : 1;
			wl_conn_send(wb->conn, ws->xdgToplevel, 5, "ou", wb->seat, wb->buttonSerial);
		}
		break;
	case AREA_RESIZE_LEFT:
	case AREA_RESIZE:
	case AREA_RESIZE_RIGHT: {
		uint32_t edge = area == AREA_RESIZE_LEFT ? 6 : area == AREA_RESIZE_RIGHT ? 10 : 2;

		wl_conn_send(wb->conn, ws->xdgToplevel, 6, "ouu", wb->seat, wb->buttonSerial, edge);
		break;
	}
	default:
		break;
	}
	wl_conn_flush(wb->conn);
}

static void setButtonHover(WSurf *ws, int button)
{
	if (ws->hoverButtons == button)
		return;
	ws->hoverButtons = button;
	if (WMDecorationRepaintsOnHover(ws->wb->base.screen))
		commitSurface(ws);	/* the symbols appear on hover */
}

static void frameCursor(WaylandBackend *wb, WSurf *ws)
{
	int area = frameArea(ws, wb->px, wb->py);
	WMCursorShape c = WCDefault;

	if (area == AREA_RESIZE)
		c = WCResizeV;
	else if (area == AREA_RESIZE_LEFT || area == AREA_RESIZE_RIGHT)
		c = WCResizeH;
	else if (area == AREA_CONTENT)
		c = wb->cursor;
	if (wb->cursorShapeDevice && area != AREA_CONTENT)
		wl_conn_send(wb->conn, wb->cursorShapeDevice, 1, "uu", wb->pointerSerial,
			     area == AREA_RESIZE ? 22u : area == AREA_RESIZE_LEFT ? 24u :
			     area == AREA_RESIZE_RIGHT ? 23u : 1u);
	else
		applyCursor(wb, c);
}

static void pointerHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	switch (opcode) {
	case 0: {	/* enter(serial, surface, x, y) */
		uint32_t serial = wl_arg_uint(args), surface = wl_arg_uint(args);

		wb->pointerSerial = serial;
		wb->lastSerial = serial;
		wb->pointerFocus = surfaceById(wb, surface);
		wb->px = wl_arg_fixed(args);
		wb->py = wl_arg_fixed(args);
		wb->cursor = (WMCursorShape)-1;
		applyCursor(wb, WCDefault);
		wb->cursor = WCDefault;
		if (wb->pointerFocus) {
			WMEvent ev;

			memset(&ev, 0, sizeof(ev));
			ev.type = EnterNotify;
			ev.window = wb->pointerFocus->s->view;
			ev.x = (int)wb->px;
			ev.y = (int)wb->py - wb->pointerFocus->titleH;
			WMHandleEvent(&ev);
		}
		break;
	}
	case 1:	/* leave(serial, surface) */
		if (wb->pointerFocus) {
			WMEvent ev;
			unsigned b;

			/*
			 * Buttons held as the pointer goes: their release would come
			 * to no window of ours, and the view that took the press would
			 * hold the pointer (a slider dragged on by every motion, the
			 * clicks going to it). Released here, where the pointer was.
			 */
			for (b = 1; b <= 5; b++) {
				if (!(wb->buttons & (Button1Mask << (b - 1))))
					continue;
				if (wb->pointerFocus->pressedButton == 0)
					sendPointer(wb, ButtonRelease, b, W_CurrentTime());
				wb->buttons &= ~(Button1Mask << (b - 1));
			}
			setButtonHover(wb->pointerFocus, 0);
			memset(&ev, 0, sizeof(ev));
			ev.type = LeaveNotify;
			ev.window = wb->pointerFocus->s->view;
			WMHandleEvent(&ev);
		}
		wb->pointerFocus = NULL;
		break;
	case 2: {	/* motion(time, x, y) */
		uint32_t time = wl_arg_uint(args);

		wb->px = wl_arg_fixed(args);
		wb->py = wl_arg_fixed(args);
		if (wb->pointerFocus == NULL)
			break;
		if (wb->pointerFocus->frame && wb->buttons == 0)
			frameCursor(wb, wb->pointerFocus);
		if (wb->pointerFocus->frame)
			setButtonHover(wb->pointerFocus, wb->py < wb->pointerFocus->titleH ?
				       buttonAt(wb, wb->pointerFocus, wb->px, wb->py) : 0);
		if (wb->pointerFocus->pressedButton == 0)
			sendPointer(wb, MotionNotify, 0, time);
		break;
	}
	case 3: {	/* button(serial, time, button, state) */
		uint32_t serial = wl_arg_uint(args), time = wl_arg_uint(args);
		uint32_t button = wl_arg_uint(args), state = wl_arg_uint(args);
		/* as X numbers them: the side buttons (back, forward) 8 and 9 */
		unsigned b = button == BTN_LEFT ? 1 : button == BTN_MIDDLE ? 2 : button == BTN_RIGHT ? 3 :
			button == BTN_SIDE ? 8 : button == BTN_EXTRA ? 9 : 0;
		WSurf *ws = wb->pointerFocus;
		int area;

		wb->lastSerial = serial;
		if (state)
			wb->buttonSerial = wb->pressSerial = serial;
		if (!state && b >= 1 && b <= 5)
			wb->buttons &= ~(Button1Mask << (b - 1));	/* (also one released on none of ours) */
		if (ws == NULL || b == 0)
			break;
		/* a click on one of our windows outside the open menus closes them, and only that */
		if (state && !ws->grabSeq && grabPopup(wb)) {
			closeGrabPopups(wb);
			wb->swallowButtons |= 1u << b;
			break;
		}
		if (!state && (wb->swallowButtons & (1u << b))) {
			wb->swallowButtons &= ~(1u << b);
			break;
		}
		area = frameArea(ws, wb->px, wb->py);
		if (ws->pressedButton || (state && area != AREA_CONTENT)) {
			frameButton(wb, ws, area, state != 0, button, time);
			break;
		}
		if (state) {
			sendPointer(wb, ButtonPress, b, time);
			if (b <= 5)
				wb->buttons |= Button1Mask << (b - 1);
		} else {
			sendPointer(wb, ButtonRelease, b, time);
			if (b <= 5)
				wb->buttons &= ~(Button1Mask << (b - 1));
		}
		break;
	}
	case 4: {	/* axis(time, axis, value) */
		uint32_t time = wl_arg_uint(args), axis = wl_arg_uint(args);
		double v = wl_arg_fixed(args);

		/*
		 * A notch of a wheel is 15 (a high resolution wheel: its parts add up to
		 * that): one button each, never one and a half. The fingers and the
		 * rest: one every 10.
		 */
		double step = wb->axisWheel ? 15.0 : 10.0;

		if (axis > 1 || wb->pointerFocus == NULL)
			break;
		wb->axisAcc[axis] += v;
		while (wb->axisAcc[axis] >= step - 0.001 || wb->axisAcc[axis] <= -step + 0.001) {
			unsigned b;

			if (axis == 0)
				b = wb->axisAcc[0] < 0 ? Button4 : Button5;
			else
				b = wb->axisAcc[1] < 0 ? Button6 : Button7;
			wb->axisAcc[axis] += wb->axisAcc[axis] < 0 ? step : -step;
			sendPointer(wb, ButtonPress, b, time);
			sendPointer(wb, ButtonRelease, b, time);
		}
		break;
	}
	case 6: {	/* axis_source(source), before the axis events of its frame; kept until another one */
		uint32_t source = wl_arg_uint(args);
		int wheel = source == 0;	/* WL_POINTER_AXIS_SOURCE_WHEEL */

		if (wheel != wb->axisWheel)
			wb->axisAcc[0] = wb->axisAcc[1] = 0;	/* what the other kind left: not counted */
		wb->axisWheel = wheel;
		break;
	}
	case 7:	/* axis_stop */
		wb->axisAcc[0] = wb->axisAcc[1] = 0;
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Seat: touch                                                        */
/* ------------------------------------------------------------------ */

/*
 * The fingers on our surfaces (wl_touch): on the content, TouchBegin,
 * TouchUpdate, TouchEnd, TouchCancel to the toolkit, which does what they
 * mean (touch.c); on our own title bar and borders, the left button there;
 * a finger on one of our windows outside the open menus closes them, as a
 * click does, and only that.
 */
static void sendTouch(WSurf *ws, int type, int32_t id, double x, double y, uint32_t time)
{
	WMEvent ev;

	if (ws == NULL || ws->s->view == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.window = ws->s->view;
	ev.time = time;
	ev.x = (int)x;
	ev.y = (int)y - ws->titleH;
	ev.touchId = id;
	WMHandleEvent(&ev);
}

static int touchSlot(WaylandBackend *wb, int32_t id)
{
	int i;

	for (i = 0; i < MAX_TOUCHES; i++)
		if (wb->touches[i].used && wb->touches[i].id == id)
			return i;
	return -1;
}

static void touchHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;
	int i;

	(void)id;
	switch (opcode) {
	case 0: {	/* down(serial, time, surface, id, x, y) */
		uint32_t serial = wl_arg_uint(args), time = wl_arg_uint(args), surface = wl_arg_uint(args);
		int32_t tid = wl_arg_int(args);
		double x = wl_arg_fixed(args), y = wl_arg_fixed(args);
		WSurf *ws = surfaceById(wb, surface);
		int area;

		wb->lastSerial = serial;
		wb->buttonSerial = wb->pressSerial = serial;	/* a move, a resize, a menu's grab: as a click's */
		if (touchSlot(wb, tid) >= 0 || ws == NULL)
			break;
		for (i = 0; i < MAX_TOUCHES && wb->touches[i].used; i++)
			;
		if (i == MAX_TOUCHES)
			break;
		wb->touches[i].used = True;
		wb->touches[i].id = tid;
		wb->touches[i].ws = ws;
		wb->touches[i].x = x;
		wb->touches[i].y = y;
		wb->touches[i].frame = False;
		if (!ws->grabSeq && grabPopup(wb)) {
			closeGrabPopups(wb);
			wb->touches[i].ws = NULL;
			break;
		}
		area = frameArea(ws, x, y);
		if (ws->pressedButton || area != AREA_CONTENT) {
			wb->touches[i].frame = True;
			wb->px = x;
			wb->py = y;
			frameButton(wb, ws, area, True, BTN_LEFT, time);
			break;
		}
		sendTouch(ws, TouchBegin, tid, x, y, time);
		break;
	}
	case 1: {	/* up(serial, time, id) */
		uint32_t serial = wl_arg_uint(args), time = wl_arg_uint(args);
		int32_t tid = wl_arg_int(args);

		wb->lastSerial = serial;
		if ((i = touchSlot(wb, tid)) < 0)
			break;
		if (wb->touches[i].ws && wb->touches[i].frame)
			frameButton(wb, wb->touches[i].ws, frameArea(wb->touches[i].ws, wb->touches[i].x, wb->touches[i].y),
				    False, BTN_LEFT, time);
		else if (wb->touches[i].ws)
			sendTouch(wb->touches[i].ws, TouchEnd, tid, wb->touches[i].x, wb->touches[i].y, time);
		wb->touches[i].used = False;
		break;
	}
	case 2: {	/* motion(time, id, x, y) */
		uint32_t time = wl_arg_uint(args);
		int32_t tid = wl_arg_int(args);
		double x = wl_arg_fixed(args), y = wl_arg_fixed(args);

		if ((i = touchSlot(wb, tid)) < 0)
			break;
		wb->touches[i].x = x;
		wb->touches[i].y = y;
		if (wb->touches[i].ws && !wb->touches[i].frame)
			sendTouch(wb->touches[i].ws, TouchUpdate, tid, x, y, time);
		break;
	}
	case 4: {	/* cancel: the compositor took them all */
		WSurf *any = NULL;

		for (i = 0; i < MAX_TOUCHES; i++) {
			WSurf *ws = wb->touches[i].ws;

			if (!wb->touches[i].used)
				continue;
			if (ws && wb->touches[i].frame && ws->pressedButton) {
				ws->pressedButton = 0;
				commitSurface(ws);
			} else if (ws && any == NULL) {
				any = ws;
			}
			wb->touches[i].used = False;
		}
		if (any)
			sendTouch(any, TouchCancel, 0, 0, 0, 0);
		break;
	}
	default:	/* frame: each event is whole already */
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Seat: keyboard                                                     */
/* ------------------------------------------------------------------ */

static void sendKey(WaylandBackend *wb, uint32_t key, Bool pressed, Bool repeated, uint32_t time)
{
	WSurf *ws = wb->keyFocus;
	unsigned long sym;
	WMEvent ev;

	if (ws == NULL || wb->keymap == NULL)
		return;
	/* an open menu takes the keys (Escape, the arrows, Return): the compositor keeps
	 * the keyboard on our window during the grab, not on the menu */
	if (grabPopup(wb) && grabPopup(wb)->s->view)
		ws = grabPopup(wb);
	sym = W_XkbKeysym(wb->keymap, key + 8, wb->mods, wb->group);
	if (sym == 0)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = pressed ? KeyPress : KeyRelease;
	ev.window = ws->s->view;
	ev.time = time;
	ev.keysym = (unsigned)sym;
	/* the first level of the key in the layout in use: what Shift, Caps Lock and AltGr would change */
	ev.baseKeysym = (unsigned)W_XkbKeysym(wb->keymap, key + 8, 0, wb->group);
	ev.detail = repeated ? WMKeyRepeated : 0;
	ev.state = (wb->mods & 0xff) | wb->buttons;
	ev.x = (int)wb->px;
	ev.y = (int)wb->py - ws->titleH;
	if (pressed && !(wb->mods & XKBM_CONTROL)) {
		unsigned long ucs = W_XkbCompose(&wb->compose, sym);

		if (ucs >= 0x20 && ucs != 0x7f) {
			/* a dead key that did not compose comes first ("T: "T) */
			int n = wb->compose.prefix ? wutf8_encode((unsigned)wb->compose.prefix, ev.text) : 0;

			wutf8_encode((unsigned)ucs, ev.text + n);
		} else if (sym >= 0xfe50 && sym <= 0xfe8f)
			return;	/* a dead key waits for the next one */
	} else if (pressed && (wb->mods & XKBM_CONTROL)) {
		/* control characters, as X lookup gives them */
		unsigned long ucs = W_KeysymToUcs(sym);

		if (ucs >= '@' && ucs <= '~')
			ev.text[0] = (char)(ucs & 0x1f);
	}
	WMHandleEvent(&ev);
}

static void handleKeyRepeat(void *data)
{
	WaylandBackend *wb = data;

	wb->repeatTimer = NULL;
	if (wb->repeatKey == 0 || wb->repeatRate <= 0)
		return;
	sendKey(wb, wb->repeatKey, True, True, (uint32_t)wgetmilliseconds());
	wb->repeatTimer = WMAddTimerHandler(1000 / wb->repeatRate, handleKeyRepeat, wb);
}

static void stopRepeat(WaylandBackend *wb)
{
	if (wb->repeatTimer)
		WMDeleteTimerHandler(wb->repeatTimer);
	wb->repeatTimer = NULL;
	wb->repeatKey = 0;
}

/* the keyboard went elsewhere (or away): no key repeats, the menus close, the window is told */
static void keyboardLeft(WaylandBackend *wb)
{
	WMEvent ev;

	stopRepeat(wb);
	closeGrabPopups(wb);
	if (wb->keyFocus) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FocusOut;
		ev.window = wb->keyFocus->s->view;
		WMHandleEvent(&ev);
	}
	wb->keyFocus = NULL;
}

static void keyboardHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	switch (opcode) {
	case 0: {	/* keymap(format, fd, size) */
		uint32_t format = wl_arg_uint(args);
		int fd = wl_arg_fd(args);
		uint32_t size = wl_arg_uint(args);
		char *map;

		if (format == 1 && fd >= 0) {
			map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
			if (map != MAP_FAILED) {
				W_XkbKeymap *km = W_XkbParseKeymap(map, strnlen(map, size));

				munmap(map, size);
				if (km) {
					W_XkbFreeKeymap(wb->keymap);
					wb->keymap = km;
				} else {
					werror("wayland: could not read the keymap");
				}
			}
		}
		if (fd >= 0)
			close(fd);
		break;
	}
	case 1: {	/* enter(serial, surface, keys) */
		uint32_t serial = wl_arg_uint(args), surface = wl_arg_uint(args);
		WMEvent ev;

		wb->lastSerial = serial;
		wb->keyFocus = surfaceById(wb, surface);
		if (wb->keyFocus) {
			memset(&ev, 0, sizeof(ev));
			ev.type = FocusIn;
			ev.window = wb->keyFocus->s->view;
			WMHandleEvent(&ev);
		}
		break;
	}
	case 2:	/* leave(serial, surface) */
		keyboardLeft(wb);
		break;
	case 3: {	/* key(serial, time, key, state) */
		uint32_t serial = wl_arg_uint(args), time = wl_arg_uint(args);
		uint32_t key = wl_arg_uint(args), state = wl_arg_uint(args);
		unsigned long sym;

		wb->lastSerial = serial;
		if (state == 1)
			wb->pressSerial = serial;
		sendKey(wb, key, state == 1, False, time);
		sym = wb->keymap ? W_XkbKeysym(wb->keymap, key + 8, wb->mods, wb->group) : 0;
		if (state == 1 && !W_XkbIsModifierKey(sym) && !(sym >= 0xfe50 && sym <= 0xfe8f) &&
		    wb->repeatRate > 0) {
			stopRepeat(wb);
			wb->repeatKey = key;
			wb->repeatTimer = WMAddTimerHandler(wb->repeatDelay, handleKeyRepeat, wb);
		} else if (state == 0 && key == wb->repeatKey) {
			stopRepeat(wb);
		}
		break;
	}
	case 4: {	/* modifiers(serial, depressed, latched, locked, group) */
		uint32_t serial = wl_arg_uint(args);
		uint32_t dep = wl_arg_uint(args), lat = wl_arg_uint(args), lock = wl_arg_uint(args);

		wb->lastSerial = serial;
		wb->mods = dep | lat | lock;
		wb->group = wl_arg_uint(args);
		break;
	}
	case 5:	/* repeat_info(rate, delay) */
		wb->repeatRate = wl_arg_int(args);
		wb->repeatDelay = wl_arg_int(args);
		break;
	default:
		break;
	}
}

static void seatHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	if (opcode != 0)	/* capabilities */
		return;
	wb->seatCaps = wl_arg_uint(args);
	/*
	 * A keyboard or a touchscreen gone from the seat (the last one
	 * unplugged; every one, for a moment, coming back from another virtual
	 * terminal or from a suspend): the compositor never sends on that
	 * object again. Given back, and a new one asked for when one comes,
	 * else nothing typed would ever arrive again.
	 */
	if (!(wb->seatCaps & 2) && wb->keyboard) {
		keyboardLeft(wb);
		W_XkbFreeKeymap(wb->keymap);
		wb->keymap = NULL;
		wb->mods = 0;
		if (wb->seatVersion >= 3)
			wl_conn_send(wb->conn, wb->keyboard, 0, "");	/* wl_keyboard.release */
		wl_conn_forget(wb->conn, wb->keyboard);
		wb->keyboard = 0;
	}
	if (!(wb->seatCaps & 4) && wb->touch) {
		if (wb->seatVersion >= 3)
			wl_conn_send(wb->conn, wb->touch, 0, "");	/* wl_touch.release */
		wl_conn_forget(wb->conn, wb->touch);
		wb->touch = 0;
	}
	if ((wb->seatCaps & 1) && wb->pointer == 0) {
		wb->pointer = wl_conn_new_id(wb->conn, pointerHandler, wb);
		wl_conn_send(wb->conn, wb->seat, 0, "n", wb->pointer);
		if (wb->cursorShapeManager) {
			wb->cursorShapeDevice = wl_conn_new_id(wb->conn, NULL, NULL);
			wl_conn_send(wb->conn, wb->cursorShapeManager, 1, "no", wb->cursorShapeDevice,
				     wb->pointer);
		}
	}
	if ((wb->seatCaps & 2) && wb->keyboard == 0) {
		wb->keyboard = wl_conn_new_id(wb->conn, keyboardHandler, wb);
		wl_conn_send(wb->conn, wb->seat, 1, "n", wb->keyboard);
	}
	if ((wb->seatCaps & 4) && wb->touch == 0) {	/* a touchscreen: get_touch */
		wb->touch = wl_conn_new_id(wb->conn, touchHandler, wb);
		wl_conn_send(wb->conn, wb->seat, 2, "n", wb->touch);
	}
}

/* ------------------------------------------------------------------ */
/* Globals                                                            */
/* ------------------------------------------------------------------ */

static void wmBaseHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	if (opcode == 0)	/* ping -> pong */
		wl_conn_send(wb->conn, id, 3, "u", wl_arg_uint(args));
}

static void outputHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;

	(void)id;
	if (opcode == 1) {	/* mode(flags, width, height, refresh) */
		uint32_t flags = wl_arg_uint(args);
		int w = wl_arg_int(args), h = wl_arg_int(args);

		if ((flags & 1) && w > 0 && h > 0) {
			wb->screenW = (unsigned)w;
			wb->screenH = (unsigned)h;
		}
	}
}

static uint32_t bindGlobal(WaylandBackend *wb, uint32_t name, const char *iface, uint32_t version,
			   WLEventHandler *handler)
{
	uint32_t id = wl_conn_new_id(wb->conn, handler, wb);

	wl_conn_send(wb->conn, wb->registry, 0, "usun", name, iface, version, id);
	return id;
}

static void registryHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WaylandBackend *wb = data;
	uint32_t name, version;
	const char *iface;

	(void)id;
	if (opcode == 1) {	/* global_remove: an output unplugged */
		int i;

		name = wl_arg_uint(args);
		for (i = 0; i < wb->nOutputs; i++)
			if (wb->outputs[i].name == name) {
				memmove(&wb->outputs[i], &wb->outputs[i + 1], sizeof(wb->outputs[0]) * (size_t)(wb->nOutputs - i - 1));
				wb->nOutputs--;
				WMPostNotificationName(WMScreenOutputsDidChangeNotification, wb->base.screen, NULL);
				break;
			}
		return;
	}
	if (opcode != 0)
		return;
	name = wl_arg_uint(args);
	iface = wl_arg_string(args);
	version = wl_arg_uint(args);
	if (iface == NULL)
		return;
#define MINV(a, b) ((a) < (b) ? (a) : (b))
	if (strcmp(iface, "wl_compositor") == 0)
	{
		wb->compositorVersion = MINV(version, V_COMPOSITOR);
		wb->compositor = bindGlobal(wb, name, iface, wb->compositorVersion, NULL);
	}
	else if (strcmp(iface, "wl_shm") == 0)
		wb->shm = bindGlobal(wb, name, iface, MINV(version, V_SHM), NULL);
	else if (strcmp(iface, "xdg_wm_base") == 0)
	{
		wb->wmBaseVersion = MINV(version, V_WM_BASE);
		wb->wmBase = bindGlobal(wb, name, iface, wb->wmBaseVersion, wmBaseHandler);
	}
	else if (strcmp(iface, "wl_seat") == 0 && wb->seat == 0)
	{
		wb->seatVersion = MINV(version, V_SEAT);
		wb->seat = bindGlobal(wb, name, iface, wb->seatVersion, seatHandler);
	}
	else if (strcmp(iface, "wl_output") == 0) {
		/* the first one gives the size of the screen; every one can take a fullscreen window */
		uint32_t o = bindGlobal(wb, name, iface, MINV(version, V_OUTPUT), wb->output == 0 ? outputHandler : NULL);

		if (wb->output == 0)
			wb->output = o;
		if (wb->nOutputs < MAX_OUTPUTS) {
			wb->outputs[wb->nOutputs].id = o;
			wb->outputs[wb->nOutputs].name = name;
			wb->nOutputs++;
			if (wb->base.screen)	/* not the ones there from the start */
				WMPostNotificationName(WMScreenOutputsDidChangeNotification, wb->base.screen, NULL);
		}
	}
	else if (strcmp(iface, "wl_data_device_manager") == 0)
		wb->dataDeviceManager = bindGlobal(wb, name, iface, MINV(version, V_DATA_DEVICE_MANAGER), NULL);
	else if (strcmp(iface, "zwp_primary_selection_device_manager_v1") == 0)
		wb->primaryManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zxdg_decoration_manager_v1") == 0)
		wb->decorationManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "wp_cursor_shape_manager_v1") == 0)
		wb->cursorShapeManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zwp_text_input_manager_v3") == 0)
		wb->textInputManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zwp_keyboard_shortcuts_inhibit_manager_v1") == 0)
		wb->inhibitManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "xdg_activation_v1") == 0)
		wb->activation = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "xdg_toplevel_icon_manager_v1") == 0)
		wb->toplevelIcons = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "wp_viewporter") == 0)
		wb->viewporter = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "wp_fractional_scale_manager_v1") == 0)
		wb->fractionalManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zwlmaker_icon_manager_v1") == 0)
		wb->iconManager = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zwaymaker_dockapp_pointer_manager_v1") == 0)
		wb->dockappPointer = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "zxdg_importer_v2") == 0 && !wb->importerV2) {
		/* v2 when there is one: the same handles, either version exported them */
		wb->importer = bindGlobal(wb, name, iface, 1, NULL);
		wb->importerV2 = True;
	}
	else if (strcmp(iface, "zxdg_importer_v1") == 0 && wb->importer == 0)
		wb->importer = bindGlobal(wb, name, iface, 1, NULL);
	else if (strcmp(iface, "xdg_wm_dialog_v1") == 0)
		wb->dialogManager = bindGlobal(wb, name, iface, 1, NULL);
#undef MINV
}

static void connectionInput(int fd, int mask, void *data)
{
	WaylandBackend *wb = data;

	(void)fd;
	(void)mask;
	if (wl_conn_dispatch(wb->conn, 1) < 0) {
		werror("wayland: %s", wl_conn_error_message(wb->conn));
		exit(1);
	}
}

static int wbOutputCount(WMBackend *b)
{
	WaylandBackend *wb = (WaylandBackend *)b;

	return wb->nOutputs > 0 ? wb->nOutputs : 1;
}

static const WMBackendOps waylandOps = {
	"wayland",
	wbDestroy,
	wbScreenSize,
	wbCreateSurface,
	wbDestroySurface,
	wbResizeSurface,
	wbMoveSurface,
	wbMapSurface,
	wbRaiseLower,
	wbRaiseLower,
	wbUpdateInfo,
	wbPresent,
	wbSetCursor,
	wbBell,
	wbDispatch,
	NULL,	/* pendingEvents: a live connection */
	wbSetSelection,
	wbClearSelection,
	wbRequestSelection,
	NULL,	/* grabScreenColor: needs screencopy */
	wbBeginMove,
	wbInhibitShortcuts,
	wbStartDrag,
	wbOutputCount,
	NULL,	/* outputArea: surfaces are placed by the compositor (xdg_positioner) */
	wbTextInput,
	wbSetActivationToken,
	wbSurfaceBusy
};

WMBackend *WMCreateWaylandBackend(const char *display)
{
	WaylandBackend *wb;
	WLConnection *conn = wl_conn_open(display);

	if (conn == NULL)
		return NULL;
	wb = wmalloc(sizeof(WaylandBackend));
	wb->base.ops = &waylandOps;
	wb->base.data = wb;
	wb->conn = conn;
	wb->screenW = 1920;
	wb->screenH = 1080;
	wb->surfaces = WMCreateArray(8);
	wb->receives = WMCreateArray(4);
	wb->repeatRate = 25;
	wb->repeatDelay = 600;
	{
		/* the token of the launcher; the children of the application must not reuse it */
		const char *token = getenv("XDG_ACTIVATION_TOKEN");

		if (token == NULL || *token == 0)
			token = getenv("DESKTOP_STARTUP_ID");
		if (token && *token)
			wb->startupToken = wstrdup(token);
		unsetenv("XDG_ACTIVATION_TOKEN");
		unsetenv("DESKTOP_STARTUP_ID");
	}

	/* the programs started from here get a token of the compositor */
	WMSetLaunchTokenProvider(launchToken, wb);
	WMAddNotificationObserver(applicationIconChanged, wb, WMApplicationIconDidChangeNotification, NULL);
	wb->registry = wl_conn_new_id(conn, registryHandler, wb);
	wl_conn_send(conn, 1, 1, "n", wb->registry);	/* get_registry */
	if (wl_conn_roundtrip(conn) < 0 || wb->compositor == 0 || wb->shm == 0 || wb->wmBase == 0) {
		werror("wayland: the compositor lacks wl_compositor, wl_shm or xdg_wm_base");
		wl_conn_close(conn);
		WMFreeArray(wb->surfaces);
		WMFreeArray(wb->receives);
		wfree(wb);
		return NULL;
	}
	/* seat capabilities, output modes, data devices */
	wl_conn_roundtrip(conn);
	if (wb->seat && wb->dataDeviceManager) {
		wb->dataDevice = wl_conn_new_id(conn, dataDeviceHandler, wb);
		wl_conn_send(conn, wb->dataDeviceManager, 1, "no", wb->dataDevice, wb->seat);
	}
	if (wb->seat && wb->primaryManager) {
		wb->primaryDevice = wl_conn_new_id(conn, primaryDeviceHandler, wb);
		wl_conn_send(conn, wb->primaryManager, 1, "no", wb->primaryDevice, wb->seat);
	}
	wl_conn_roundtrip(conn);
	wb->inputHandler = WMAddInputHandler(wl_conn_fd(conn), WIReadMask, connectionInput, wb);
	return &wb->base;
}

WMScreen *WMOpenScreen(const char *display)
{
	WMBackend *b = WMCreateWaylandBackend(display);

	if (b == NULL) {
		werror("could not connect to the Wayland display %s",
		       display ? display : (getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "wayland-0"));
		return NULL;
	}
	return WMCreateScreen(b);
}
