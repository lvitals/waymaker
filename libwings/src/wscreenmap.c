/*
 * wscreenmap.c -- the monitors drawn as they are placed, their windows on them
 *
 * The map of WScreenMap.h: each monitor a bezel around a miniature of what
 * it shows, its name and its size under it, the rows of monitors with a
 * line of names under each. What is chosen is lit and the rest dimmed:
 * the dimmed miniature is made once per size, its light multiplied down.
 * A window chosen is drawn over the dimmed screen: its part of the bright
 * miniature when it is on the screen, else the image of it alone (asked
 * once, the first time it is lit), else a box with a title bar and its
 * icon. Without miniatures every window is such a box, the one at the
 * back first.
 *
 * And the panel that asks which monitor or window to share, around it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WScreenMap.h>
#include <WINGs/WDesktop.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAP_MARGIN 6
#define MAP_GAP 4	/* between two monitors side by side */
#define MINI_MAX 640	/* the miniatures kept at most this wide or tall */
#define DIM 0.32	/* what is left of a dimmed miniature's light */

typedef struct Miniature {
	RImage *full;	/* at most MINI_MAX, NULL: none */
	RImage *lit, *dim;	/* at the size drawn now */
	int failed;	/* a window's: not to be asked again */
} Miniature;

typedef struct MapMonitor {
	char *name;
	int x, y, width, height;
	int pixelWidth, pixelHeight;
	Miniature mini;
} MapMonitor;

typedef struct MapWindow {
	int x, y, width, height;
	Bool shown;
	WMPixmap *icon;
	Miniature mini;
} MapWindow;

struct W_ScreenMap {
	/* these two fields must come first, in this order */
	W_Class widgetClass;
	W_View *view;

	MapMonitor *monitors;
	int nmonitors;
	MapWindow *windows;
	int nwindows;

	WMScreenMapChoice choice;
	int index;
	Bool clickMonitors, clickWindows;

	WMScreenMapWindowImageProc *imageProc;
	void *imageData;
	WMAction *action, *doubleAction;
	void *actionData, *doubleData;
};

/* --- the miniatures ------------------------------------------------------------------- */

static RImage *shrink(RImage *img)
{
	double k;
	RImage *small;

	if (img == NULL || (img->width <= MINI_MAX && img->height <= MINI_MAX))
		return img;
	k = fmin((double)MINI_MAX / img->width, (double)MINI_MAX / img->height);
	small = RSmoothScaleImage(img, (unsigned)WMAX(1, img->width * k), (unsigned)WMAX(1, img->height * k));
	RReleaseImage(img);
	return small;
}

/* the miniature at w x h, lit or dimmed, made again when the size changed */
static RImage *miniAt(Miniature *m, int w, int h, int dim)
{
	RImage **at = dim ? &m->dim : &m->lit;

	if (m->full == NULL || w < 1 || h < 1)
		return NULL;
	if (*at && ((int)(*at)->width != w || (int)(*at)->height != h)) {
		RReleaseImage(*at);
		*at = NULL;
	}
	if (*at == NULL) {
		*at = RSmoothScaleImage(m->full, (unsigned)w, (unsigned)h);
		if (*at && dim) {
			int n = (*at)->width * (*at)->height, step = (*at)->format == RRGBAFormat ? 4 : 3, i;
			unsigned char *d = (*at)->data;

			for (i = 0; i < n; i++, d += step) {
				d[0] = (unsigned char)(d[0] * DIM);
				d[1] = (unsigned char)(d[1] * DIM);
				d[2] = (unsigned char)(d[2] * DIM);
			}
		}
	}
	return *at;
}

static void freeMiniature(Miniature *m)
{
	if (m->full)
		RReleaseImage(m->full);
	if (m->lit)
		RReleaseImage(m->lit);
	if (m->dim)
		RReleaseImage(m->dim);
	memset(m, 0, sizeof(*m));
}

/* the window alone, asked the first time it is lit */
static Miniature *windowMiniature(WMScreenMap *map, int w)
{
	Miniature *m = &map->windows[w].mini;

	if (m->full == NULL && !m->failed) {
		if (map->imageProc)
			m->full = shrink(map->imageProc(w, map->imageData));
		m->failed = m->full == NULL;
	}
	return m->full ? m : NULL;
}

/* --- the places ------------------------------------------------------------------------ */

/* how many rows of monitors are above this one: a line of names under each row */
static int rowsAbove(WMScreenMap *map, int i)
{
	const MapMonitor *o = &map->monitors[i];
	int j, n = 0;

	for (j = 0; j < map->nmonitors; j++) {
		const MapMonitor *a = &map->monitors[j];

		if (a->y + a->height <= o->y)
			n++;
	}
	return n;
}

static int nameLine(WMScreen *scr)
{
	WMFont *f = WMDefaultBoldSystemFont(scr);
	int h = f ? (int)WMFontHeight(f) + 4 : 16;

	if (f)
		WMReleaseFont(f);
	return h;
}

static void layoutBox(WMScreenMap *map, int *x, int *y, int *w, int *h)
{
	int i, x1 = 0, y1 = 0, x2 = 0, y2 = 0;

	for (i = 0; i < map->nmonitors; i++) {
		const MapMonitor *o = &map->monitors[i];

		if (i == 0 || o->x < x1)
			x1 = o->x;
		if (i == 0 || o->y < y1)
			y1 = o->y;
		if (i == 0 || o->x + o->width > x2)
			x2 = o->x + o->width;
		if (i == 0 || o->y + o->height > y2)
			y2 = o->y + o->height;
	}
	*x = x1;
	*y = y1;
	*w = x2 - x1;
	*h = y2 - y1;
}

/* the scale and the place of the layout in the map, a line of names under each row of monitors */
static double mapPlace(WMScreenMap *map, int *ox, int *oy)
{
	WMSize size = WMGetViewSize(map->view);
	int ax, ay, aw, ah, rows = 0, i, line = nameLine(map->view->screen);
	double k;

	layoutBox(map, &ax, &ay, &aw, &ah);
	for (i = 0; i < map->nmonitors; i++)
		rows = WMAX(rows, rowsAbove(map, i) + 1);
	if (aw <= 0 || ah <= 0 || (int)size.width <= 2 * MAP_MARGIN ||
	    (int)size.height <= 2 * MAP_MARGIN + rows * line)
		return 0;
	k = fmin((size.width - 2.0 * MAP_MARGIN) / aw, (size.height - 2.0 * MAP_MARGIN - rows * line) / ah);
	*ox = (int)(size.width - aw * k) / 2 - (int)(ax * k);
	*oy = (int)(size.height - ah * k - rows * line) / 2 - (int)(ay * k);
	return k;
}

/* a monitor's box in the map (its bezel), a gap left between neighbours */
static WMRect monitorBox(WMScreenMap *map, int i, double k, int ox, int oy, int line)
{
	const MapMonitor *o = &map->monitors[i];
	WMRect r;
	int gap = MAP_GAP / 2;

	r.pos.x = ox + (int)lround(o->x * k) + gap;
	r.pos.y = oy + (int)lround(o->y * k) + gap + rowsAbove(map, i) * line;
	r.size.width = (unsigned)WMAX(6, (int)lround(o->width * k) - 2 * gap);
	r.size.height = (unsigned)WMAX(6, (int)lround(o->height * k) - 2 * gap);
	return r;
}

/* its screen, inside the bezel */
static WMRect screenBox(WMRect r)
{
	int b = WMAX(2, WMIN(5, (int)r.size.height / 20));

	r.pos.x += b;
	r.pos.y += b;
	r.size.width = (unsigned)WMAX(1, (int)r.size.width - 2 * b);
	r.size.height = (unsigned)WMAX(1, (int)r.size.height - 2 * b - WMAX(1, b / 2));
	return r;
}

/* a window's box on a monitor's screen in the map */
static WMRect onScreen(WMScreenMap *map, int i, WMRect s, const MapWindow *w)
{
	const MapMonitor *o = &map->monitors[i];
	double kx = (double)s.size.width / WMAX(1, o->width), ky = (double)s.size.height / WMAX(1, o->height);
	WMRect r;

	r.pos.x = s.pos.x + (int)lround((w->x - o->x) * kx);
	r.pos.y = s.pos.y + (int)lround((w->y - o->y) * ky);
	r.size.width = (unsigned)WMAX(1, lround(w->width * kx));
	r.size.height = (unsigned)WMAX(1, lround(w->height * ky));
	return r;
}

/* --- the drawing ----------------------------------------------------------------------- */

/* a color between two, t of the way from a to b */
static WMColor *mixColor(WMScreen *scr, WMColor *a, WMColor *b, double t)
{
	RColor ca = WMGetRColorFromColor(a), cb = WMGetRColorFromColor(b);

	return WMCreateRGBColor(scr, (unsigned short)((ca.red + (cb.red - ca.red) * t) * 257),
				(unsigned short)((ca.green + (cb.green - ca.green) * t) * 257),
				(unsigned short)((ca.blue + (cb.blue - ca.blue) * t) * 257), True);
}

/* a window without a miniature: its box, a title bar, its icon; dimmed toward the screen */
static void paintWindowBox(WMPainter *p, const MapWindow *w, WMRect r, Bool dim, WMColor *screen)
{
	WMScreen *scr = WMPainterScreen(p);
	WMColor *base = WMBaseColor(scr), *text = WMTextColor(scr), *edge = WMSeparatorColor(scr);
	WMColor *body = dim ? mixColor(scr, base, screen, 0.6) : WMRetainColor(base);
	WMColor *bar = mixColor(scr, body, text, dim ? 0.12 : 0.22);
	WMColor *line = dim ? mixColor(scr, edge, screen, 0.6) : WMRetainColor(edge);
	int tb = WMIN(10, WMAX(2, (int)r.size.height / 8));

	WMPaintFillRect(p, body, r.pos.x, r.pos.y, r.size.width, r.size.height);
	WMPaintFillRect(p, bar, r.pos.x, r.pos.y, r.size.width, (unsigned)tb);
	WMPaintRect(p, line, r.pos.x, r.pos.y, r.size.width, r.size.height);
	if (w->icon) {
		WMSize is = WMGetPixmapSize(w->icon);

		if ((int)r.size.width > (int)is.width + 4 && (int)r.size.height > (int)is.height + tb + 4) {
			if (dim)
				WMPainterSetOpacity(p, 0.45f);
			WMPaintPixmap(p, w->icon, r.pos.x + ((int)r.size.width - (int)is.width) / 2,
				      r.pos.y + tb + ((int)r.size.height - tb - (int)is.height) / 2);
			if (dim)
				WMPainterSetOpacity(p, 1.0f);
		}
	}
	WMReleaseColor(base);
	WMReleaseColor(text);
	WMReleaseColor(edge);
	WMReleaseColor(body);
	WMReleaseColor(bar);
	WMReleaseColor(line);
}

static void paintMap(WMView *view, WMPainter *p, void *data)
{
	WMScreenMap *map = data;
	WMScreen *scr = WMPainterScreen(p);
	WMColor *text = WMTextColor(scr), *dimText = WMSecondaryTextColor(scr), *shadow = WMShadowColor(scr);
	WMColor *accent = WMAccentColor(scr), *black = WMBlackColor(scr), *base = WMBaseColor(scr);
	/* the bezels darker than the theme's shadow (a gray on a light theme); the chosen one's the accent, darker */
	WMColor *bezel = mixColor(scr, shadow, black, 0.4), *bezelOn = mixColor(scr, accent, black, 0.25);
	WMColor *desk = mixColor(scr, base, shadow, 0.35), *deskDim = mixColor(scr, desk, black, 1 - DIM);
	WMFont *bold = WMDefaultBoldSystemFont(scr), *font = WMDefaultSystemFont(scr);
	int i, w, ox = 0, oy = 0, line = nameLine(scr);
	int lit = map->choice == WMScreenMapWindow ? map->index : -1;
	double k = mapPlace(map, &ox, &oy);

	(void)view;
	for (i = 0; k > 0 && i < map->nmonitors; i++) {
		const MapMonitor *o = &map->monitors[i];
		WMRect r = monitorBox(map, i, k, ox, oy, line), s = screenBox(r);
		Bool chosen = map->choice == WMScreenMapMonitor && i == map->index;
		/* dimmed: a window is lit, or another monitor is chosen */
		Bool dim = lit >= 0 || (map->choice == WMScreenMapMonitor && !chosen);
		RImage *mini = miniAt(&map->monitors[i].mini, (int)s.size.width, (int)s.size.height, dim);
		char size[32];
		int nw, sw2, tx, ty = r.pos.y + (int)r.size.height + 2;

		WMPaintFillRect(p, chosen ? bezelOn : bezel, r.pos.x, r.pos.y, r.size.width, r.size.height);
		WMPainterPushClip(p, s.pos.x, s.pos.y, s.size.width, s.size.height);
		if (mini) {
			WMPaintRImage(p, mini, s.pos.x, s.pos.y);
		} else {
			/* the windows as boxes, the one at the back first */
			WMPaintFillRect(p, dim ? deskDim : desk, s.pos.x, s.pos.y, s.size.width, s.size.height);
			for (w = map->nwindows - 1; w >= 0; w--)
				if (map->windows[w].shown && w != lit)
					paintWindowBox(p, &map->windows[w], onScreen(map, i, s, &map->windows[w]), dim,
						       dim ? deskDim : desk);
		}
		/* the window lit, over what covers it */
		if (lit >= 0) {
			const MapWindow *lw = &map->windows[lit];
			WMRect wr = onScreen(map, i, s, lw);
			/* on the screen: its part of the miniature lit, at the place and size it has
			 * there; covered or elsewhere: drawn alone in its box */
			Miniature *wm = mini && lw->shown ? NULL : windowMiniature(map, lit);
			RImage *alone = wm ? miniAt(wm, (int)wr.size.width, (int)wr.size.height, 0) : NULL;

			if (mini && lw->shown) {
				RImage *bright = miniAt(&map->monitors[i].mini, (int)s.size.width, (int)s.size.height, 0);

				WMPainterPushClip(p, wr.pos.x, wr.pos.y, wr.size.width, wr.size.height);
				if (bright)
					WMPaintRImage(p, bright, s.pos.x, s.pos.y);
				WMPainterPopClip(p);
			} else if (alone) {
				WMPaintRImage(p, alone, wr.pos.x, wr.pos.y);
			} else if (!mini) {
				paintWindowBox(p, lw, wr, False, desk);
			}
		}
		WMPainterPopClip(p);

		/* its name and its size under it, the size left out when there is no room */
		snprintf(size, sizeof(size), "  %d\xc3\x97%d", o->pixelWidth ? o->pixelWidth : o->width,
			 o->pixelHeight ? o->pixelHeight : o->height);
		if (bold == NULL || font == NULL)
			continue;
		nw = WMWidthOfString(bold, o->name, (int)strlen(o->name));
		sw2 = WMWidthOfString(font, size, (int)strlen(size));
		if (nw + sw2 > (int)r.size.width)
			sw2 = 0;
		tx = r.pos.x + WMAX(0, ((int)r.size.width - nw - sw2) / 2);
		WMPainterPushClip(p, r.pos.x, ty, r.size.width, (unsigned)line);
		WMPaintString(p, bold, chosen ? accent : text, tx, ty, o->name, (int)strlen(o->name));
		if (sw2)
			WMPaintString(p, font, dimText, tx + nw, ty + ((int)WMFontHeight(bold) - (int)WMFontHeight(font)) / 2,
				      size, (int)strlen(size));
		WMPainterPopClip(p);
	}
	if (bold)
		WMReleaseFont(bold);
	if (font)
		WMReleaseFont(font);
	WMReleaseColor(text);
	WMReleaseColor(dimText);
	WMReleaseColor(shadow);
	WMReleaseColor(accent);
	WMReleaseColor(black);
	WMReleaseColor(base);
	WMReleaseColor(bezel);
	WMReleaseColor(bezelOn);
	WMReleaseColor(desk);
	WMReleaseColor(deskDim);
}

/* --- the events ------------------------------------------------------------------------ */

/* the window resized: the monitors drawn again at their new size */
static void mapResized(void *observer, WMNotification *n)
{
	WMScreenMap *map = observer;

	(void)n;
	WMRedisplayView(map->view);
}

static void destroyMap(WMScreenMap *map)
{
	int i;

	WMRemoveNotificationObserver(map);
	for (i = 0; i < map->nmonitors; i++) {
		wfree(map->monitors[i].name);
		freeMiniature(&map->monitors[i].mini);
	}
	for (i = 0; i < map->nwindows; i++) {
		if (map->windows[i].icon)
			WMReleasePixmap(map->windows[i].icon);
		freeMiniature(&map->windows[i].mini);
	}
	wfree(map->monitors);
	wfree(map->windows);
	wfree(map);
}

/* a click on a window chooses it; elsewhere on a monitor, the monitor */
static void mapEvents(WMEvent *ev, void *data)
{
	WMScreenMap *map = data;
	int i, w, ox, oy, line;
	double k;

	if (ev->type == DestroyNotify) {
		destroyMap(map);
		return;
	}
	if (ev->type != ButtonPress || ev->button != Button1 || (k = mapPlace(map, &ox, &oy)) <= 0)
		return;
	line = nameLine(map->view->screen);
	for (i = 0; i < map->nmonitors; i++) {
		WMRect r = monitorBox(map, i, k, ox, oy, line), s = screenBox(r);
		WMScreenMapChoice choice = WMScreenMapNothing;
		int index = -1;

		if (ev->x < r.pos.x || ev->y < r.pos.y || ev->x >= r.pos.x + (int)r.size.width ||
		    ev->y >= r.pos.y + (int)r.size.height)
			continue;
		/* the one in front first, as the list has them */
		for (w = 0; w < map->nwindows && map->clickWindows; w++) {
			WMRect wr = onScreen(map, i, s, &map->windows[w]);

			if (map->windows[w].shown && ev->x >= wr.pos.x && ev->y >= wr.pos.y &&
			    ev->x < wr.pos.x + (int)wr.size.width && ev->y < wr.pos.y + (int)wr.size.height) {
				choice = WMScreenMapWindow;
				index = w;
				break;
			}
		}
		if (choice == WMScreenMapNothing && map->clickMonitors) {
			choice = WMScreenMapMonitor;
			index = i;
		}
		if (choice == WMScreenMapNothing)
			return;
		WMSetScreenMapChoice(map, choice, index);
		if (map->action)
			map->action(map, map->actionData);
		if (WMIsDoubleClick(ev) && map->doubleAction)
			map->doubleAction(map, map->doubleData);
		return;
	}
}

/* --- the widget ------------------------------------------------------------------------ */

WMScreenMap *WMCreateScreenMap(WMWidget *parent)
{
	static int widgetClass;
	WMScreenMap *map = wmalloc(sizeof(WMScreenMap));

	memset(map, 0, sizeof(*map));
	if (widgetClass == 0)
		widgetClass = W_RegisterUserWidget();
	map->widgetClass = (W_Class)widgetClass;
	map->view = W_CreateView(W_VIEW(parent));
	map->view->self = map;
	map->clickMonitors = map->clickWindows = True;
	map->index = -1;
	WMSetViewPaintProc(map->view, paintMap, map);
	WMCreateEventHandler(map->view, ButtonPressMask | StructureNotifyMask, mapEvents, map);
	WMSetViewNotifySizeChanges(map->view, True);
	WMAddNotificationObserver(mapResized, map, WMViewSizeDidChangeNotification, map->view);
	return map;
}

int WMAddScreenMapMonitor(WMScreenMap *map, const char *name, int x, int y, int width, int height,
			  int pixelWidth, int pixelHeight, RImage *miniature)
{
	MapMonitor *m;

	map->monitors = wrealloc(map->monitors, sizeof(MapMonitor) * (size_t)(map->nmonitors + 1));
	m = &map->monitors[map->nmonitors];
	memset(m, 0, sizeof(*m));
	m->name = wstrdup(name && *name ? name : "?");
	m->x = x;
	m->y = y;
	m->width = width;
	m->height = height;
	m->pixelWidth = pixelWidth;
	m->pixelHeight = pixelHeight;
	m->mini.full = shrink(miniature);
	WMRedisplayView(map->view);
	return map->nmonitors++;
}

int WMAddScreenMapWindow(WMScreenMap *map, int x, int y, int width, int height, Bool shown, WMPixmap *icon)
{
	MapWindow *w;

	map->windows = wrealloc(map->windows, sizeof(MapWindow) * (size_t)(map->nwindows + 1));
	w = &map->windows[map->nwindows];
	memset(w, 0, sizeof(*w));
	w->x = x;
	w->y = y;
	w->width = width;
	w->height = height;
	w->shown = shown;
	w->icon = icon ? WMRetainPixmap(icon) : NULL;
	WMRedisplayView(map->view);
	return map->nwindows++;
}

int WMGetScreenMapMonitorCount(WMScreenMap *map)
{
	return map->nmonitors;
}

int WMGetScreenMapWindowCount(WMScreenMap *map)
{
	return map->nwindows;
}

void WMSetScreenMapWindowImageProc(WMScreenMap *map, WMScreenMapWindowImageProc *proc, void *data)
{
	map->imageProc = proc;
	map->imageData = data;
}

void WMSetScreenMapClickable(WMScreenMap *map, Bool monitors, Bool windows)
{
	map->clickMonitors = monitors;
	map->clickWindows = windows;
}

void WMSetScreenMapChoice(WMScreenMap *map, WMScreenMapChoice choice, int index)
{
	if ((choice == WMScreenMapMonitor && (index < 0 || index >= map->nmonitors)) ||
	    (choice == WMScreenMapWindow && (index < 0 || index >= map->nwindows)))
		choice = WMScreenMapNothing;
	map->choice = choice;
	map->index = choice == WMScreenMapNothing ? -1 : index;
	WMRedisplayView(map->view);
}

WMScreenMapChoice WMGetScreenMapChoice(WMScreenMap *map, int *index)
{
	if (index)
		*index = map->index;
	return map->choice;
}

void WMSetScreenMapAction(WMScreenMap *map, WMAction *action, void *data)
{
	map->action = action;
	map->actionData = data;
}

void WMSetScreenMapDoubleAction(WMScreenMap *map, WMAction *action, void *data)
{
	map->doubleAction = action;
	map->doubleData = data;
}

/* --- the panel that asks what to share ------------------------------------------------- */

#define CHOOSER_W 620
#define CHOOSER_H 520
#define MAP_LEAST 160
#define LIST_ICON 16

enum { KIND_MONITOR, KIND_WINDOW };

typedef struct Chooser {
	WMScreen *scr;
	WMWindow *win;
	WMButton *kinds[2], *cursorB, *shareB, *cancelB;
	WMPopUpButton *monitors, *windows;
	WMScreenMap *map;
	int allow;
	Bool done, shared;
} Chooser;

/* the icon of an application by its app_id (its .desktop file, the icon theme), NULL: none */
static WMPixmap *appIcon(WMScreen *scr, const char *appId)
{
	return WMCreatePixmapForAppId(scr, appId, LIST_ICON);
}

/* the map lights what the lists and the choice say */
static void chooserShowChoice(Chooser *c)
{
	if (WMGetButtonSelected(c->kinds[KIND_WINDOW]))
		WMSetScreenMapChoice(c->map, WMScreenMapWindow, WMGetPopUpButtonSelectedItem(c->windows));
	else
		WMSetScreenMapChoice(c->map, WMScreenMapMonitor, WMGetPopUpButtonSelectedItem(c->monitors));
	WMSetButtonEnabled(c->shareB, WMGetScreenMapChoice(c->map, NULL) != WMScreenMapNothing);
}

static void kindChosen(WMWidget *w, void *data)
{
	(void)w;
	chooserShowChoice(data);
}

/* choosing in a list chooses its kind */
static void listChosen(WMWidget *w, void *data)
{
	Chooser *c = data;

	WMSetButtonSelected(c->kinds[(WMPopUpButton *)w == c->windows ? KIND_WINDOW : KIND_MONITOR], True);
	chooserShowChoice(c);
}

/* a click on the map: the lists follow it */
static void mapChosen(WMWidget *w, void *data)
{
	Chooser *c = data;
	int index;
	WMScreenMapChoice choice = WMGetScreenMapChoice((WMScreenMap *)w, &index);

	if (choice == WMScreenMapWindow) {
		WMSetPopUpButtonSelectedItem(c->windows, index);
		WMSetButtonSelected(c->kinds[KIND_WINDOW], True);
	} else if (choice == WMScreenMapMonitor) {
		WMSetPopUpButtonSelectedItem(c->monitors, index);
		WMSetButtonSelected(c->kinds[KIND_MONITOR], True);
	}
	WMSetButtonEnabled(c->shareB, choice != WMScreenMapNothing);
}

static void chooserAnswer(Chooser *c, Bool shared)
{
	if (c->done)
		return;
	c->done = True;
	c->shared = shared;
	WMBreakModalLoop(c->scr);
}

static void shareClicked(WMWidget *w, void *data)
{
	(void)w;
	chooserAnswer(data, True);
}

static void cancelClicked(WMWidget *w, void *data)
{
	(void)w;
	chooserAnswer(data, False);
}

/* a double click on the map shares what it chose */
static void mapDoubleClicked(WMWidget *w, void *data)
{
	(void)w;
	if (WMGetScreenMapChoice(((Chooser *)data)->map, NULL) != WMScreenMapNothing)
		chooserAnswer(data, True);
}

static void chooserKeys(WMEvent *ev, void *data)
{
	if (ev->type == KeyPress && ev->keysym == WK_Escape)
		chooserAnswer(data, False);
}

/* a row of the panel: a choice and the list it chooses from */
static WMBox *choiceRow(WMBox *content, WMButton **choice, WMPopUpButton **list, const char *label)
{
	WMBox *row = WMCreateRowBox(content);

	*choice = WMCreateButton(row, WBTRadio);
	WMSetButtonText(*choice, label);
	*list = WMCreatePopUpButton(row);
	WMAddBoxWidget(row, *choice, False, False);
	WMAddBoxWidget(row, *list, True, False);
	WMAddBoxWidget(content, row, False, True);
	return row;
}

WMSourceChoice WMRunSourceChooser(WMScreen *scr, const char *title, const char *appName,
				  const WMSourceMonitor *monitors, int nmonitors,
				  const WMSourceWindow *windows, int nwindows, int allow,
				  WMScreenMapChoice preselect, int preselectIndex, Bool cursor,
				  WMScreenMapWindowImageProc *windowImage, void *data)
{
	Chooser c;
	WMSourceChoice answer;
	WMBox *content, *row;
	WMLabel *l;
	WMSize a, b;
	WMPixmap *pix;
	char text[320];
	int i, placed = nmonitors;	/* the monitors on the map: the windows are placed on them */

	memset(&c, 0, sizeof(c));
	memset(&answer, 0, sizeof(answer));
	answer.kind = WMScreenMapNothing;
	answer.index = -1;
	if (!(allow & WMSourceAllowWindows))
		nwindows = 0;
	if (!(allow & WMSourceAllowMonitors))
		nmonitors = 0;
	if (nmonitors == 0 && nwindows == 0) {
		for (i = 0; i < placed; i++)
			if (monitors[i].miniature)
				RReleaseImage(monitors[i].miniature);
		return answer;
	}
	c.scr = scr;
	c.allow = allow;
	c.win = WMCreateWindow(scr, "wmcast");
	WMSetWindowTitle(c.win, title ? title : _("Share the Screen"));
	WMSetWindowCloseAction(c.win, cancelClicked, &c);
	content = WMCreateWindowBox(c.win);
	WMSetBoxSpacing(content, 6);

	l = WMCreateLabel(content);
	if (appName && *appName)
		snprintf(text, sizeof(text), _("%s wants to share your screen. Choose what to share:"), appName);
	else
		snprintf(text, sizeof(text), "%s", _("Choose what to share:"));
	WMSetLabelText(l, text);
	WMSetLabelWraps(l, True);
	WMAddBoxWidget(content, l, False, True);

	/* the monitors */
	choiceRow(content, &c.kinds[KIND_MONITOR], &c.monitors, _("A monitor"));
	for (i = 0; i < nmonitors; i++) {
		const WMSourceMonitor *o = &monitors[i];

		snprintf(text, sizeof(text), "%s  %dx%d", o->name ? o->name : "?",
			 o->pixelWidth ? o->pixelWidth : o->width, o->pixelHeight ? o->pixelHeight : o->height);
		if (strlen(text) > 60)
			strcpy(text + 57, "\xe2\x80\xa6");
		WMAddPopUpButtonItem(c.monitors, text);
	}

	/* the map, between the two lists: it takes the room the window grows by */
	c.map = WMCreateScreenMap((WMWidget *)content);
	WMSetWidgetPreferredSize(c.map, 200, MAP_LEAST);
	WMSetScreenMapClickable(c.map, nmonitors > 0, nwindows > 0);
	WMSetScreenMapWindowImageProc(c.map, windowImage, data);
	WMSetScreenMapAction(c.map, mapChosen, &c);
	WMSetScreenMapDoubleAction(c.map, mapDoubleClicked, &c);
	/* every monitor on the map, even when only windows are offered */
	for (i = 0; i < placed; i++) {
		const WMSourceMonitor *o = &monitors[i];

		WMAddScreenMapMonitor(c.map, o->name, o->x, o->y, o->width, o->height, o->pixelWidth, o->pixelHeight,
				      o->miniature);
	}
	WMAddBoxWidget(content, c.map, True, True);

	/* the windows */
	choiceRow(content, &c.kinds[KIND_WINDOW], &c.windows, _("A window"));
	for (i = 0; i < nwindows; i++) {
		const WMSourceWindow *w = &windows[i];
		WMMenuItem *item;

		snprintf(text, sizeof(text), "%s", w->title && *w->title ? w->title : (w->appId ? w->appId : "?"));
		if (strlen(text) > 60)
			strcpy(text + 57, "\xe2\x80\xa6");	/* a long title: the list stays narrow */
		item = WMAddPopUpButtonItem(c.windows, text);
		pix = appIcon(scr, w->appId);
		if (pix && item)
			WMSetMenuItemPixmap(item, pix);
		WMAddScreenMapWindow(c.map, w->x, w->y, w->width, w->height, w->shown, pix);
		if (pix)
			WMReleasePixmap(pix);
	}
	WMGroupButtons(c.kinds[KIND_MONITOR], c.kinds[KIND_WINDOW]);
	for (i = 0; i < 2; i++)
		WMSetButtonAction(c.kinds[i], kindChosen, &c);
	WMSetPopUpButtonAction(c.monitors, listChosen, &c);
	WMSetPopUpButtonAction(c.windows, listChosen, &c);
	if (nmonitors == 0) {
		WMSetButtonEnabled(c.kinds[KIND_MONITOR], False);
		WMSetPopUpButtonEnabled(c.monitors, False);
	} else {
		WMSetPopUpButtonSelectedItem(c.monitors, 0);
	}
	if (nwindows == 0) {
		WMSetButtonEnabled(c.kinds[KIND_WINDOW], False);
		WMSetPopUpButtonEnabled(c.windows, False);
	} else {
		WMSetPopUpButtonSelectedItem(c.windows, 0);
	}
	/* the two lists start at the same place */
	a = WMGetWidgetPreferredSize(c.kinds[KIND_MONITOR]);
	b = WMGetWidgetPreferredSize(c.kinds[KIND_WINDOW]);
	WMSetWidgetPreferredSize(c.kinds[KIND_MONITOR], WMAX(a.width, b.width), 0);
	WMSetWidgetPreferredSize(c.kinds[KIND_WINDOW], WMAX(a.width, b.width), 0);

	c.cursorB = WMCreateButton(content, WBTSwitch);
	WMSetButtonText(c.cursorB, _("Include the pointer"));
	WMSetButtonSelected(c.cursorB, cursor);
	WMAddBoxWidget(content, c.cursorB, False, False);

	/* the buttons at the bottom right */
	WMAddBoxSpace(content, 8, False);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	c.cancelB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.cancelB, _("Cancel"));
	WMSetButtonAction(c.cancelB, cancelClicked, &c);
	WMAddBoxWidget(row, c.cancelB, False, False);
	c.shareB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(c.shareB, _("Share"));
	WMSetButtonAction(c.shareB, shareClicked, &c);
	pix = WMGetSystemPixmap(scr, WSIReturnArrow);
	WMSetButtonImage(c.shareB, pix);
	if (pix)
		WMReleasePixmap(pix);
	pix = WMGetSystemPixmap(scr, WSIHighlightedReturnArrow);
	WMSetButtonAltImage(c.shareB, pix);
	if (pix)
		WMReleasePixmap(pix);
	WMSetButtonImagePosition(c.shareB, WIPRight);
	WMSetButtonKeyEquivalent(c.shareB, WK_Return, 0);
	WMAddBoxWidget(row, c.shareB, False, False);
	a = WMGetWidgetPreferredSize(c.cancelB);
	b = WMGetWidgetPreferredSize(c.shareB);
	WMSetWidgetPreferredSize(c.cancelB, WMAX(a.width, b.width), 0);
	WMSetWidgetPreferredSize(c.shareB, WMAX(a.width, b.width), 0);
	WMAddBoxWidget(content, row, False, True);
	WMCreateEventHandler(WMWidgetView(c.win), KeyPressMask, chooserKeys, &c);

	/* what was chosen at first: the one asked, else the first kind allowed */
	if (preselect == WMScreenMapWindow && preselectIndex >= 0 && preselectIndex < nwindows) {
		WMSetPopUpButtonSelectedItem(c.windows, preselectIndex);
		WMSetButtonSelected(c.kinds[KIND_WINDOW], True);
	} else if (preselect == WMScreenMapMonitor && preselectIndex >= 0 && preselectIndex < nmonitors) {
		WMSetPopUpButtonSelectedItem(c.monitors, preselectIndex);
		WMSetButtonSelected(c.kinds[KIND_MONITOR], True);
	} else {
		WMSetButtonSelected(c.kinds[nmonitors > 0 ? KIND_MONITOR : KIND_WINDOW], True);
	}
	chooserShowChoice(&c);

	WMResizeWidget(c.win, CHOOSER_W, CHOOSER_H);
	WMRealizeWidget(c.win);
	WMMapSubwidgets(c.win);
	WMMapWidget(c.win);
	WMRunModalLoop(scr, WMWidgetView(c.win));

	if (c.shared) {
		answer.kind = WMGetScreenMapChoice(c.map, &answer.index);
		answer.cursor = WMGetButtonSelected(c.cursorB);
	}
	WMDestroyWidget(c.win);
	return answer;
}
