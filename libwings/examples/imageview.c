/*
 * imageview.c -- an image viewer written with libwings
 *
 * Shows the images of a folder: their list at the left, the image chosen
 * at the right, fitted to the window (never enlarged) or at a zoom of its
 * own, with scrollers and dragging to move in it. The images are read by
 * wraster (PNG, JPEG, XPM, SVG, PPM/PGM/PBM/PAM), scaled to the pixels of
 * the screen (sharp at any output scale), transparent ones over a
 * checkerboard. Rotation and mirroring change the image shown, not the
 * file. The window resizes and maximizes.
 *
 *   Left, Right, Space, BackSpace   previous or next image (also the list)
 *   Home, End                       first or last image
 *   + - (or Ctrl and the wheel)     zoom in or out
 *   0  1:1         f  fit          r R  rotate right or left    h  mirror
 *   a double click on the image switches between fit and 1:1
 *
 *   imageview [FILE|FOLDER]                 on Wayland (default: the current folder)
 *   imageview -snapshot PNG [FILE|FOLDER]   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define WIN_W 860
#define WIN_H 600
#define LIST_W 240
#define FONT_EXTRA 5	/* the text is this much larger than the system font, like the file panel's */
#define MIN_ZOOM 0.02
#define MAX_ZOOM 32.0
#define CACHE_PIXELS (12 * 1024 * 1024)	/* larger views are scaled per repaint, only what shows */

typedef struct Canvas {
	/* these two fields must come first, in this order */
	int widgetClass;
	WMView *view;
} Canvas;

static WMScreen *scr;
static WMWindow *win;
static WMList *list;
static WMScrollView *scroll;
static Canvas canvas;
static WMLabel *status;
static WMButton *openB, *prevB, *nextB, *fitB, *outB, *oneB, *inB, *leftB, *rightB, *flipB;
static WMColor *backColor, *textColor;
static WMFont *uiFont;		/* the words of the bar, the list, the status and the messages */
static WMFont *symbolFont;	/* the arrows and signs of the bar, a little larger */
static int barH, statusH;	/* from the font */

static char *folder;	/* the folder listed */
static char **files;	/* its images, sorted */
static int fileCount, current = -1;
static RImage *image;	/* the image shown, rotated or mirrored */
static char *loadError;

/* the image halved again and again, made when first needed: a scaled view
 * starts from the smallest one still as large as itself, so that scaling
 * stays fast for large photos (a window being resized repaints often) */
#define MAX_LEVELS 16
static RImage *levels[MAX_LEVELS];

static Bool fit = True;
static double zoom = 1.0;	/* when not fitted */

/* the image at the size of the screen pixels, checkerboard under it, ready to paint */
static uint32_t *cache;
static unsigned cacheW, cacheH;
static Bool cacheQuick;	/* scaled fast, to be done again smoothly */

/* while the window is being resized the image is scaled fast, smoothly once it stops */
#define SMOOTH_DELAY 150
static Bool quick;
static WMHandlerID smoothTimer;

static void layoutCanvas(void);

/* --- the folder ----------------------------------------------------------- */

static Bool isImageName(const char *name)
{
	static const char *const ext[] = { "png", "jpg", "jpeg", "xpm", "svg", "ppm", "pgm", "pbm", "pam",
					   "pnm", NULL };
	const char *dot = strrchr(name, '.');
	int i;

	if (dot == NULL || name[0] == '.')
		return False;
	for (i = 0; ext[i]; i++)
		if (strcasecmp(dot + 1, ext[i]) == 0)
			return True;
	return False;
}

static int compareNames(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void freeFolder(void)
{
	int i;

	for (i = 0; i < fileCount; i++)
		wfree(files[i]);
	wfree(files);
	files = NULL;
	fileCount = 0;
	current = -1;
}

static void readFolder(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;
	int cap = 0, i;

	freeFolder();
	wfree(folder);
	folder = wstrdup(path);
	WMClearList(list);
	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (!isImageName(e->d_name))
			continue;
		if (fileCount == cap) {
			cap = cap ? cap * 2 : 64;
			files = wrealloc(files, (size_t)cap * sizeof(char *));
		}
		files[fileCount++] = wstrdup(e->d_name);
	}
	closedir(d);
	if (fileCount > 1)
		qsort(files, (size_t)fileCount, sizeof(char *), compareNames);
	for (i = 0; i < fileCount; i++)
		WMAddListItem(list, files[i]);
}

/* --- the image ------------------------------------------------------------ */

static void dropCache(void)
{
	wfree(cache);
	cache = NULL;
	cacheW = cacheH = 0;
}

static void dropLevels(void)
{
	int i;

	for (i = 1; i < MAX_LEVELS; i++) {
		if (levels[i])
			RReleaseImage(levels[i]);
		levels[i] = NULL;
	}
	levels[0] = NULL;
}

static void setImage(RImage *img)
{
	dropLevels();
	if (image)
		RReleaseImage(image);
	image = img;
	levels[0] = img;
	dropCache();
}

/* half the size, each pixel the average of four (weighted by their alpha) */
static RImage *halve(RImage *src)
{
	int bpp = src->format == RRGBAFormat ? 4 : 3, w = src->width / 2, h = src->height / 2, x, y, c;
	RImage *dst = RCreateImage((unsigned)w, (unsigned)h, bpp == 4);

	if (dst == NULL)
		return NULL;
	for (y = 0; y < h; y++) {
		const unsigned char *r0 = src->data + (size_t)(2 * y) * (size_t)src->width * (size_t)bpp;
		const unsigned char *r1 = r0 + (size_t)src->width * (size_t)bpp;
		unsigned char *d = dst->data + (size_t)y * (size_t)w * (size_t)bpp;

		for (x = 0; x < w; x++, r0 += 2 * bpp, r1 += 2 * bpp, d += bpp) {
			if (bpp == 3) {
				for (c = 0; c < 3; c++)
					d[c] = (unsigned char)((r0[c] + r0[3 + c] + r1[c] + r1[3 + c] + 2) / 4);
			} else {
				unsigned a = (unsigned)r0[3] + r0[7] + r1[3] + r1[7];

				for (c = 0; c < 3; c++)
					d[c] = a ? (unsigned char)((r0[c] * r0[3] + r0[4 + c] * r0[7] + r1[c] * r1[3] +
								    r1[4 + c] * r1[7] + a / 2) / a) : 0;
				d[3] = (unsigned char)((a + 2) / 4);
			}
		}
	}
	return dst;
}

/* the smallest level at least w x h */
static RImage *levelFor(unsigned w, unsigned h)
{
	int i;

	for (i = 0; i + 1 < MAX_LEVELS; i++) {
		RImage *l = levels[i];

		if (l->width / 2 < (int)w || l->height / 2 < (int)h || l->width < 2 || l->height < 2)
			return l;
		if (levels[i + 1] == NULL && (levels[i + 1] = halve(l)) == NULL)
			return l;
	}
	return levels[MAX_LEVELS - 1];
}

/* the zoom in use: the fitted one shrinks the image into the view, never enlarges it */
static double viewZoom(void)
{
	WMRect r;
	double z;

	if (!fit || image == NULL)
		return zoom;
	r = WMGetScrollViewVisibleRect(scroll);
	z = WMIN((double)r.size.width / image->width, (double)r.size.height / image->height);
	return WMAX(MIN_ZOOM, WMIN(1.0, z));
}

static void showStatus(void)
{
	char *s, *title;

	if (current < 0) {
		s = wstrprintf("No images in %s", folder ? folder : "");
		title = wstrdup("Image Viewer");
	} else if (image == NULL) {
		s = wstrprintf("%s: %s", files[current], loadError ? loadError : "cannot be read");
		title = wstrprintf("%s — Image Viewer", files[current]);
	} else {
		char *path = wstrprintf("%s/%s", folder, files[current]);
		const char *format = RGetImageFileFormat(path);

		s = wstrprintf("%s    %d × %d %s    %d%%%s    %d of %d", files[current], image->width, image->height,
			       format ? format : "", (int)(viewZoom() * 100 + 0.5), fit ? " (fit)" : "",
			       current + 1, fileCount);
		title = wstrprintf("%s — Image Viewer", files[current]);
		wfree(path);
	}
	WMSetLabelText(status, s);
	WMSetWindowTitle(win, title);
	wfree(s);
	wfree(title);
}

static void showFile(int index)
{
	char *path;

	if (index < 0 || index >= fileCount)
		return;
	current = index;
	path = wstrprintf("%s/%s", folder, files[index]);
	setImage(RLoadImage(path, 0));
	wfree(loadError);
	loadError = image ? NULL : wstrdup("not an image this viewer reads");
	wfree(path);
	if (WMGetListSelectedItemRow(list) != index)
		WMSelectListItem(list, index);
	{
		/* keep the row in sight */
		int rows = WMAX(1, ((int)WMWidgetHeight(list) - 4) / WMAX(1, WMGetListItemHeight(list)));
		int top = WMGetListPosition(list);

		if (index < top || index >= top + rows)
			WMSetListPosition(list, WMAX(0, index - rows / 2));
	}
	layoutCanvas();
	WMScrollViewScrollPoint(scroll, wmkpoint(0, 0));
	showStatus();
}

static void openPath(const char *path)
{
	struct stat st;
	char *dir, *slash;
	int i;

	if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
		readFolder(path);
		setImage(NULL);
		if (fileCount > 0)
			showFile(0);
		else
			showStatus();
		return;
	}
	dir = wstrdup(path);
	slash = strrchr(dir, '/');
	if (slash == NULL) {
		wfree(dir);
		dir = wstrdup(".");
	} else if (slash == dir) {
		slash[1] = 0;
	} else {
		*slash = 0;
	}
	readFolder(dir);
	wfree(dir);
	setImage(NULL);
	slash = strrchr(path, '/');
	for (i = 0; i < fileCount; i++)
		if (strcmp(files[i], slash ? slash + 1 : path) == 0)
			break;
	if (i < fileCount)
		showFile(i);
	else if (fileCount > 0)
		showFile(0);
	else
		showStatus();
}

/* --- painting ------------------------------------------------------------- */

/* opaque pixels: the transparent parts of the image over a checkerboard of
 * `square` pixels, whose phase starts at (ox, oy) */
static uint32_t *toPixels(RImage *img, int ox, int oy, int square)
{
	uint32_t *px = wmalloc((size_t)img->width * (size_t)img->height * sizeof(uint32_t));
	int bpp = img->format == RRGBAFormat ? 4 : 3, x, y;
	const unsigned char *s = img->data;

	for (y = 0; y < img->height; y++) {
		for (x = 0; x < img->width; x++, s += bpp) {
			unsigned r = s[0], g = s[1], b = s[2];

			if (bpp == 4 && s[3] < 255) {
				unsigned a = s[3], c = (((x + ox) / square + (y + oy) / square) & 1) ? 0x9a : 0x66;

				r = (r * a + c * (255 - a)) / 255;
				g = (g * a + c * (255 - a)) / 255;
				b = (b * a + c * (255 - a)) / 255;
			}
			px[(size_t)y * (size_t)img->width + (size_t)x] = 0xff000000u | (r << 16) | (g << 8) | b;
		}
	}
	return px;
}

/* the image scaled to w x h: smooth when it shrinks or grows a little, square pixels when it grows a lot */
static RImage *scaleTo(RImage *img, unsigned w, unsigned h)
{
	if ((int)w == img->width && (int)h == img->height)
		return RCloneImage(img);
	if (quick || w >= (unsigned)img->width * 2)
		return RScaleImage(img, w, h);
	return RSmoothScaleImage(img, w, h);
}

static void paintCanvas(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);
	double ds = WMPainterDeviceScale(p), z;
	int x, y, w, h, square;
	unsigned dw, dh;

	(void)data;
	WMPaintFillRect(p, backColor, 0, 0, size.width, size.height);
	if (image == NULL) {
		const char *msg = current < 0 ? "No images here: Open… another folder" : "This file cannot be shown";
		WMPaintText(p, uiFont, textColor, 0, ((int)size.height - (int)WMFontHeight(uiFont)) / 2, (int)size.width,
			    WACenter, False, msg, (int)strlen(msg));
		return;
	}
	z = viewZoom();
	w = (int)(image->width * z + 0.5);
	h = (int)(image->height * z + 0.5);
	x = WMAX(0, ((int)size.width - w) / 2);
	y = WMAX(0, ((int)size.height - h) / 2);
	dw = (unsigned)WMAX(1, (int)(w * ds + 0.5));
	dh = (unsigned)WMAX(1, (int)(h * ds + 0.5));
	square = WMAX(4, (int)(8 * ds + 0.5));

	if ((double)dw * dh <= CACHE_PIXELS) {
		if (cache == NULL || cacheW != dw || cacheH != dh || (cacheQuick && !quick)) {
			RImage *scaled = scaleTo(levelFor(dw, dh), dw, dh);

			dropCache();
			if (scaled == NULL)
				return;
			cache = toPixels(scaled, 0, 0, square);
			cacheW = dw;
			cacheH = dh;
			cacheQuick = quick;
			RReleaseImage(scaled);
		}
		WMPaintDeviceARGB(p, cache, cacheW, cacheH, cacheW, x, y);
	} else {
		/* only the part being repainted, scaled from the part of the image under it */
		WMRect clip = WMPainterGetClip(p);
		int cx0 = WMAX(clip.pos.x, x), cy0 = WMAX(clip.pos.y, y);
		int cx1 = WMIN(clip.pos.x + (int)clip.size.width, x + w);
		int cy1 = WMIN(clip.pos.y + (int)clip.size.height, y + h);
		int sx0, sy0, sx1, sy1;
		RImage *sub, *scaled;
		uint32_t *px;

		if (cx1 <= cx0 || cy1 <= cy0)
			return;
		sx0 = (int)floor((cx0 - x) / z);
		sy0 = (int)floor((cy0 - y) / z);
		sx1 = WMIN(image->width, (int)ceil((cx1 - x) / z));
		sy1 = WMIN(image->height, (int)ceil((cy1 - y) / z));
		if (sx1 <= sx0 || sy1 <= sy0)
			return;
		sub = RGetSubImage(image, sx0, sy0, (unsigned)(sx1 - sx0), (unsigned)(sy1 - sy0));
		if (sub == NULL)
			return;
		dw = (unsigned)WMAX(1, (int)((sx1 - sx0) * z * ds + 0.5));
		dh = (unsigned)WMAX(1, (int)((sy1 - sy0) * z * ds + 0.5));
		scaled = scaleTo(sub, dw, dh);
		RReleaseImage(sub);
		if (scaled == NULL)
			return;
		px = toPixels(scaled, (int)(sx0 * z * ds), (int)(sy0 * z * ds), square);
		WMPaintDeviceARGB(p, px, dw, dh, dw, x + (int)(sx0 * z), y + (int)(sy0 * z));
		wfree(px);
		RReleaseImage(scaled);
	}
}

/* the scroll view's border and scroller thickness, measured once */
static int scrollEdge, scrollBar;
static Bool hasH, hasV;

static void setScrollers(Bool h, Bool v)
{
	if (h != hasH)
		WMSetScrollViewHasHorizontalScroller(scroll, h);
	if (v != hasV)
		WMSetScrollViewHasVerticalScroller(scroll, v);
	hasH = h;
	hasV = v;
}

static void measureScrollView(void)
{
	WMRect bare, full;
	WMSize size = WMGetViewSize(WMWidgetView(scroll));

	setScrollers(False, False);
	bare = WMGetScrollViewVisibleRect(scroll);
	setScrollers(True, True);
	full = WMGetScrollViewVisibleRect(scroll);
	setScrollers(False, False);
	scrollEdge = (int)size.width - (int)bare.size.width;
	scrollBar = (int)bare.size.width - (int)full.size.width;
}

/* fitted, the canvas is the view; zoomed, it holds the whole image and the
 * scrollers, shown only when it is larger than the view, move it */
static void layoutCanvas(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(scroll));
	WMRect r;
	int w = 0, h = 0;

	if (fit || image == NULL) {
		setScrollers(False, False);
	} else {
		int availW = (int)size.width - scrollEdge, availH = (int)size.height - scrollEdge;
		Bool needH, needV;

		w = (int)(image->width * zoom + 0.5);
		h = (int)(image->height * zoom + 0.5);
		needH = w > availW;
		needV = h > availH || (needH && h > availH - scrollBar);
		needH = needH || (needV && w > availW - scrollBar);
		setScrollers(needH, needV);
	}
	r = WMGetScrollViewVisibleRect(scroll);
	WMResizeWidget(&canvas, (unsigned)WMAX((int)r.size.width, w), (unsigned)WMAX((int)r.size.height, h));
	WMRedisplayView(canvas.view);
}

/* a new zoom, the point at the middle of the view staying there */
static void setZoom(Bool toFit, double z)
{
	WMRect r = WMGetScrollViewVisibleRect(scroll);
	WMSize before = WMGetViewSize(canvas.view), after;
	double fx = before.width ? (r.pos.x + r.size.width / 2.0) / before.width : 0.5;
	double fy = before.height ? (r.pos.y + r.size.height / 2.0) / before.height : 0.5;

	fit = toFit;
	zoom = WMAX(MIN_ZOOM, WMIN(MAX_ZOOM, z));
	WMSetButtonSelected(fitB, fit);
	layoutCanvas();
	r = WMGetScrollViewVisibleRect(scroll);
	after = WMGetViewSize(canvas.view);
	WMScrollViewScrollPoint(scroll, wmkpoint((int)(fx * after.width - r.size.width / 2.0),
						 (int)(fy * after.height - r.size.height / 2.0)));
	showStatus();
}

static void zoomBy(double factor)
{
	setZoom(False, viewZoom() * factor);
}

static void transform(int how)
{
	RImage *t;

	if (image == NULL)
		return;
	/* RRotateImage turns counterclockwise */
	t = how == 'h' ? RFlipImage(image, RHorizontalFlip) : RRotateImage(image, how == 'r' ? 270.0f : 90.0f);
	if (t == NULL)
		return;
	setImage(t);
	layoutCanvas();
	showStatus();
}

/* --- input ---------------------------------------------------------------- */

static void buttonPushed(WMWidget *w, void *data)
{
	(void)data;
	if (w == (WMWidget *)openB) {
		WMOpenPanel *panel = WMGetOpenPanel(scr);

		if (WMRunModalFilePanelForDirectory(panel, win, folder ? folder : ".", NULL, NULL)) {
			char *name = WMGetFilePanelFileName(panel);

			if (name && *name)
				openPath(name);
			wfree(name);
		}
	} else if (w == (WMWidget *)prevB) {
		showFile(current - 1);
	} else if (w == (WMWidget *)nextB) {
		showFile(current + 1);
	} else if (w == (WMWidget *)fitB) {
		setZoom(WMGetButtonSelected(fitB), viewZoom());
	} else if (w == (WMWidget *)outB) {
		zoomBy(1 / 1.25);
	} else if (w == (WMWidget *)inB) {
		zoomBy(1.25);
	} else if (w == (WMWidget *)oneB) {
		setZoom(False, 1.0);
	} else if (w == (WMWidget *)leftB) {
		transform('l');
	} else if (w == (WMWidget *)rightB) {
		transform('r');
	} else if (w == (WMWidget *)flipB) {
		transform('h');
	}
}

static void listClicked(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow((WMList *)w);

	(void)data;
	if (row >= 0 && row != current)
		showFile(row);
}

static WMEventHook *nextHook;

static Bool overImage(WMEvent *ev)
{
	WMPoint p = WMGetViewScreenPosition(WMWidgetView(scroll));
	WMSize s = WMGetViewSize(WMWidgetView(scroll));

	return ev->x_root >= p.x && ev->y_root >= p.y && ev->x_root < p.x + (int)s.width &&
	       ev->y_root < p.y + (int)s.height;
}

/* the keys of the viewer, and Ctrl with the wheel over the image, before the widgets see them */
static int hook(WMEvent *ev)
{
	if (ev->window == WMWidgetView(win)) {
		if (ev->type == ButtonPress && (ev->state & ControlMask) && overImage(ev) &&
		    (ev->button == Button4 || ev->button == Button5)) {
			zoomBy(ev->button == Button4 ? 1.25 : 1 / 1.25);
			return 1;
		}
		if (ev->type == KeyPress && !(ev->state & (ControlMask | Mod1Mask | Mod4Mask))) {
			switch (ev->keysym) {
			case WK_Left:
			case WK_BackSpace:
				showFile(current - 1);
				return 1;
			case WK_Right:
			case WK_space:
				showFile(current + 1);
				return 1;
			case WK_Home:
				showFile(0);
				return 1;
			case WK_End:
				showFile(fileCount - 1);
				return 1;
			}
			if (strcmp(ev->text, "+") == 0 || strcmp(ev->text, "=") == 0) {
				zoomBy(1.25);
				return 1;
			} else if (strcmp(ev->text, "-") == 0) {
				zoomBy(1 / 1.25);
				return 1;
			} else if (strcmp(ev->text, "0") == 0) {
				setZoom(False, 1.0);
				return 1;
			} else if (strcmp(ev->text, "f") == 0) {
				setZoom(!fit, viewZoom());
				return 1;
			} else if (strcmp(ev->text, "r") == 0 || strcmp(ev->text, "R") == 0 ||
				   strcmp(ev->text, "h") == 0) {
				transform(ev->text[0] == 'R' ? 'l' : ev->text[0]);
				return 1;
			}
		}
	}
	return nextHook ? nextHook(ev) : 0;
}

/* dragging moves a zoomed image; a double click switches between fit and 1:1 */
static void canvasEvents(WMEvent *ev, void *data)
{
	static int startX, startY;
	static WMPoint startPos;
	static unsigned long lastClick;

	(void)data;
	if (ev->type == ButtonPress && ev->button == Button1) {
		WMRect r = WMGetScrollViewVisibleRect(scroll);

		if (ev->time - lastClick < 300) {
			setZoom(!fit, 1.0);
			lastClick = 0;
			return;
		}
		lastClick = ev->time;
		startX = ev->x_root;
		startY = ev->y_root;
		startPos = r.pos;
	} else if (ev->type == MotionNotify && (ev->state & Button1Mask) && !fit) {
		WMScrollViewScrollPoint(scroll, wmkpoint(startPos.x - (ev->x_root - startX),
							 startPos.y - (ev->y_root - startY)));
	}
}

/* --- the window ----------------------------------------------------------- */

static void layout(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));
	int w = (int)size.width, h = (int)size.height;

	WMMoveWidget(list, 8, barH);
	WMResizeWidget(list, LIST_W, (unsigned)(h - barH - statusH - 14));
	WMMoveWidget(scroll, LIST_W + 16, barH);
	WMResizeWidget(scroll, (unsigned)(w - LIST_W - 24), (unsigned)(h - barH - statusH - 14));
	WMMoveWidget(status, 8, h - statusH - 6);
	WMResizeWidget(status, (unsigned)(w - 16), (unsigned)statusH);
	layoutCanvas();
	showStatus();
}

static void smoothAgain(void *data)
{
	(void)data;
	smoothTimer = NULL;
	quick = False;
	WMRedisplayView(canvas.view);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	quick = True;
	if (smoothTimer)
		WMDeleteTimerHandler(smoothTimer);
	smoothTimer = WMAddTimerHandler(SMOOTH_DELAY, smoothAgain, NULL);
	layout();
}

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

/* the list rows in the larger font */
static void paintRow(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	int x = rect->pos.x, y = rect->pos.y, h = (int)rect->size.height;

	WMColor *ink = WMListItemTextColor(scr, state);

	(void)index;
	(void)l;
	WMPaintString(p, uiFont, ink, x + 6, y + (h - (int)WMFontHeight(uiFont)) / 2, text, (int)strlen(text));
	WMReleaseColor(ink);
}

/* a button of the bar, as wide as its label needs */
static WMButton *barButton(WMButtonType type, int *x, const char *label)
{
	WMButton *b = WMCreateButton(win, type);
	Bool symbol = (unsigned char)label[0] >= 0x80 || strcmp(label, "+") == 0;
	WMFont *font = symbol ? symbolFont : uiFont;
	int h = barH - 12;
	int w = WMWidthOfString(font, label, (int)strlen(label)) + (type == WBTSwitch ? h + 8 : 20);

	WMSetButtonFont(b, font);
	WMMoveWidget(b, *x, 6);
	WMResizeWidget(b, (unsigned)WMAX(w, h + 6), (unsigned)h);
	WMSetButtonText(b, label);
	WMSetButtonAction(b, buttonPushed, NULL);
	*x += WMAX(w, h + 6) + 4;
	return b;
}

int main(int argc, char **argv)
{
	const char *snap = NULL, *path = ".";
	int x = 8, i = 1;

	WMInitializeApplication("ImageView", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0) {
		snap = argv[2];
		i = 3;
	}
	if (i < argc)
		path = argv[i++];
	if (i < argc) {
		fprintf(stderr, "usage: %s [-snapshot PNG] [FILE|FOLDER]\n", argv[0]);
		return 1;
	}
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;
	backColor = WMCreateRGBColor(scr, 0x2e00, 0x2e00, 0x3400, True);
	textColor = WMCreateRGBColor(scr, 0xc000, 0xc000, 0xc800, True);
	uiFont = WMSystemFontOfSize(scr, WMFontPixelSize(WMDefaultSystemFont(scr)) + FONT_EXTRA);
	symbolFont = WMSystemFontOfSize(scr, WMFontPixelSize(uiFont) + 3);
	barH = (int)WMFontHeight(uiFont) + 22;
	statusH = (int)WMFontHeight(uiFont) + 8;

	win = WMCreateWindow(scr, "imageview");
	WMSetWindowCloseAction(win, quit, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);

	openB = barButton(WBTMomentaryPush, &x, "Open...");
	x += 8;
	prevB = barButton(WBTMomentaryPush, &x, "\xe2\x97\x80");
	nextB = barButton(WBTMomentaryPush, &x, "\xe2\x96\xb6");
	x += 8;
	fitB = barButton(WBTSwitch, &x, "Fit");
	WMSetButtonSelected(fitB, True);
	outB = barButton(WBTMomentaryPush, &x, "\xe2\x88\x92");
	oneB = barButton(WBTMomentaryPush, &x, "1:1");
	inB = barButton(WBTMomentaryPush, &x, "+");
	x += 8;
	leftB = barButton(WBTMomentaryPush, &x, "\xe2\x86\xba");
	rightB = barButton(WBTMomentaryPush, &x, "\xe2\x86\xbb");
	flipB = barButton(WBTMomentaryPush, &x, "Mirror");
	WMSetWindowMinSize(win, (unsigned)WMAX(x + 4, LIST_W + 240), (unsigned)(barH + statusH + 200));

	list = WMCreateList(win);
	WMSetListUserDrawProc(list, paintRow);
	WMSetListUserDrawItemHeight(list, (unsigned short)(WMFontHeight(uiFont) + 6));
	WMSetListAction(list, listClicked, NULL);

	scroll = WMCreateScrollView(win);
	WMSetScrollViewRelief(scroll, WRSunken);
	canvas.widgetClass = W_RegisterUserWidget();
	canvas.view = WMCreateView(WMWidgetView(scroll), &canvas);
	WMSetViewPaintProc(canvas.view, paintCanvas, NULL);
	WMCreateEventHandler(canvas.view, ButtonPressMask | ButtonMotionMask, canvasEvents, NULL);
	WMSetScrollViewContentView(scroll, canvas.view);
	measureScrollView();

	status = WMCreateLabel(win);
	WMSetLabelRelief(status, WRSunken);
	WMSetLabelFont(status, uiFont);

	layout();
	openPath(path);
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMAddNotificationObserver(resized, NULL, WMWindowZoomDidChangeNotification, win);
	nextHook = WMHookEventHandler(hook);

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(list);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snap);
			return 1;
		}
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
