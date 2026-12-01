/*
 * puzzle.c -- the 15 puzzle
 *
 * Port of WINGs/Examples/puzzle.c. The board follows the window: centered,
 * it takes 75% of its shorter side at the default zoom, at any size and
 * maximized. Every step of Ctrl + / Ctrl - (the toolkit zoom, 50% to 400%)
 * makes that share larger or smaller, tiles and numbers together, reaching
 * the whole window only at the largest zoom; the window keeps its size. The numbers take the largest size that
 * fits their tile, measured with the font in use. The title counts the moves.
 *
 *   puzzle                  on Wayland
 *   puzzle -snapshot FILE   the window, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIZE (10 * 10)

static WMWindow *win;
static WMButton *Button[MAX_SIZE];
static signed char Map[MAX_SIZE];
static int Size = 4;
static int MoveCount;
static WMFont *TileFont;
static int TileFontSize;
static int BoardX, BoardY;	/* top left corner of the board */
static int Step = 90;		/* distance between two tiles */

#define WIN_SIZE 480	/* initial window size: room to zoom in */
/* in screen pixels at any zoom: zooming in a board that already fills the
 * window must not take room from the tiles */
#define MARGIN 10	/* around the board */
#define GAP 4		/* between the tiles */
static int Gap = GAP;	/* GAP in view units for the current zoom */
#define FILL 0.75	/* share of the shorter window side the board takes at zoom 1 */
#define MAX_ZOOM 4.0	/* the largest toolkit zoom: the board fills the window */

/*
 * The share of the window the board takes at a zoom: proportional below 1
 * (as small as the zoom asks), and on a logarithmic scale above, so that
 * each step up to the largest zoom still makes the board larger instead of
 * reaching the edges after a few steps.
 */
static double BoardShare(double zoom)
{
	if (zoom <= 1.0)
		return FILL * zoom;
	if (zoom >= MAX_ZOOM)
		return 1.0;
	return FILL + (1.0 - FILL) * log(zoom) / log(MAX_ZOOM);
}

#define MAP(x, y) Map[(x) + (y) * Size]

static Bool CheckWin(void)
{
	int i;

	for (i = 0; i < Size * Size - 1; i++)
		if (Map[i] != i)
			return False;
	return True;
}

static void MoveButton(int button, int x, int y)
{
	WMMoveWidget(Button[button], BoardX + Gap + x * Step, BoardY + Gap + y * Step);
}

static void ShowMoves(void)
{
	char title[64];

	snprintf(title, sizeof(title), "Puzzle \xe2\x80\x94 %i move%s", MoveCount, MoveCount == 1 ? "" : "s");
	WMSetWindowTitle(win, title);
}

/* the board, centered in the window, and its tiles */
static void LayoutTiles(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));
	double zoom = WMGetWindowZoom(win);
	int margin = (int)(MARGIN / zoom + 0.5);
	int avail = (int)WMIN(size.width, size.height) - 2 * margin;
	int i, board, tile, fontSize;
	/* the view is the window divided by the zoom: a share of the view is
	 * the same share of the window */
	double share = BoardShare(zoom);

	Gap = WMAX(1, (int)(GAP / zoom + 0.5));
	Step = WMAX(Gap + 4, ((int)(avail * share) - Gap) / Size);
	board = Step * Size + Gap;
	tile = Step - Gap;
	BoardX = ((int)size.width - board) / 2;
	BoardY = ((int)size.height - board) / 2;
	/* the largest numbers that fit: the widest one, with room for the relief
	 * and the padding of the button, on one line */
	for (fontSize = WMAX(6, tile * 9 / 20);; fontSize--) {
		if (TileFont == NULL || fontSize != TileFontSize) {
			if (TileFont)
				WMReleaseFont(TileFont);
			TileFont = WMBoldSystemFontOfSize(WMWidgetScreen(win), fontSize);
			TileFontSize = fontSize;
		}
		if (fontSize <= 6 || (WMWidthOfString(TileFont, "88", 2) <= tile - 16 &&
				      (int)WMFontHeight(TileFont) <= tile - 8))
			break;
	}
	for (i = 0; i < Size * Size; i++) {
		int b = Map[i];

		if (b < 0)
			continue;
		WMResizeWidget(Button[b], (unsigned)tile, (unsigned)tile);
		WMSetButtonFont(Button[b], TileFont);
		MoveButton(b, i % Size, i / Size);
	}
}

static Bool SlideButton(int button)
{
	int x = 0, y = 0, done = 0;

	for (y = 0; y < Size; y++) {
		for (x = 0; x < Size; x++)
			if (MAP(x, y) == button) {
				done = 1;
				break;
			}
		if (done)
			break;
	}
	if (x > 0 && MAP(x - 1, y) < 0) {
		MAP(x, y) = -1;
		MoveButton(button, x - 1, y);
		MAP(x - 1, y) = (signed char)button;
	} else if (x < Size - 1 && MAP(x + 1, y) < 0) {
		MAP(x, y) = -1;
		MoveButton(button, x + 1, y);
		MAP(x + 1, y) = (signed char)button;
	} else if (y > 0 && MAP(x, y - 1) < 0) {
		MAP(x, y) = -1;
		MoveButton(button, x, y - 1);
		MAP(x, y - 1) = (signed char)button;
	} else if (y < Size - 1 && MAP(x, y + 1) < 0) {
		MAP(x, y) = -1;
		MoveButton(button, x, y + 1);
		MAP(x, y + 1) = (signed char)button;
	} else {
		return False;
	}
	return True;
}

static void ResetGame(void)
{
	int i, x, y, ox, oy;

	MoveCount = 0;
	ShowMoves();
	for (i = 0; i < Size * Size - 1; i++)
		Map[i] = (signed char)i;
	Map[i] = -1;
	ox = x = Size - 1;
	oy = y = Size - 1;
	for (i = 0; i < 1000; i++) {
		int ok = 1;

		switch (rand() % 4) {
		case 0:
			if (x > 0)
				x--;
			else
				ok = 0;
			break;
		case 2:
			if (x < Size - 1)
				x++;
			else
				ok = 0;
			break;
		case 1:
			if (y > 0)
				y--;
			else
				ok = 0;
			break;
		case 3:
			if (y < Size - 1)
				y++;
			else
				ok = 0;
			break;
		}
		if (ok) {
			signed char tmp;

			MoveButton(MAP(x, y), ox, oy);
			tmp = MAP(ox, oy);
			MAP(ox, oy) = MAP(x, y);
			MAP(x, y) = tmp;
			ox = x;
			oy = y;
		}
	}
}

static void buttonClick(WMWidget *w, void *ptr)
{
	char buffer[300];

	if (SlideButton((int)(uintptr_t)ptr)) {
		MoveCount++;
		ShowMoves();
		if (CheckWin()) {
			snprintf(buffer, sizeof(buffer), "You finished the game in %i moves.", MoveCount);
			if (WMRunAlertPanel(WMWidgetScreen(w), win, "You Won!", buffer, "Wee!",
					    "Gah! Lemme retry!", NULL) == WAPRDefault)
				exit(0);
			ResetGame();
		}
	}
}

static void resizeObserver(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	LayoutTiles();
}

static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	const char *snap = NULL;
	int x, y, i;

	WMInitializeApplication("Puzzle", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_SIZE, WIN_SIZE)) : WMOpenScreen(NULL);
	if (scr == NULL)
		exit(1);

	win = WMCreateWindow(scr, "puzzle");
	WMResizeWidget(win, WIN_SIZE, WIN_SIZE);
	WMSetWindowMinSize(win, 120, 120);
	{
		WMColor *board = WMCreateRGBColor(scr, 0x5555, 0x5555, 0x5d5d, True);

		WMSetWidgetBackgroundColor(win, board);
		WMReleaseColor(board);
	}
	WMSetWindowCloseAction(win, quit, NULL);
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resizeObserver, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	/* a zoom at the minimum size changes no view size */
	WMAddNotificationObserver(resizeObserver, NULL, WMWindowZoomDidChangeNotification, win);

	for (i = y = 0; y < Size && i < Size * Size - 1; y++) {
		for (x = 0; x < Size && i < Size * Size - 1; x++) {
			char buf[32];
			WMColor *color;
			RColor col;
			RHSVColor hsv;

			hsv.hue = (unsigned short)(i * 360 / (Size * Size - 1));
			hsv.saturation = 110;
			hsv.value = 235;
			RHSVtoRGB(&hsv, &col);
			color = WMCreateRGBColor(scr, (unsigned short)(col.red << 8), (unsigned short)(col.green << 8),
						 (unsigned short)(col.blue << 8), False);
			MAP(x, y) = (signed char)i;
			Button[i] = WMCreateButton(win, WBTMomentaryLight);
			WMSetWidgetBackgroundColor(Button[i], color);
			WMReleaseColor(color);
			WMSetButtonAction(Button[i], buttonClick, (void *)(uintptr_t)i);
			snprintf(buf, sizeof(buf), "%i", i + 1);
			WMSetButtonText(Button[i], buf);
			WMSetButtonTextAlignment(Button[i], WACenter);
			i++;
		}
	}
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMRealizeWidget(win);
	ResetGame();
	LayoutTiles();
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
