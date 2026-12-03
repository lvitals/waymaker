/*
 * test_dock.c -- the look of Window Maker's docks (WDock.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WDock.h>
#include <WINGs/WBackend.h>

#include <stdlib.h>

#include "test.h"
#include "testui.h"

#define ALPHA(px) ((int)((px) >> 24))

/* a pixmap drawn into a transparent size x size picture */
static uint32_t *picture_of(WMPixmap *pix, int size)
{
	uint32_t *px = calloc((size_t)size * (size_t)size, 4);
	WMPainter *p = WMCreateImagePainter(tScreen, px, (unsigned)size, (unsigned)size, (unsigned)size, 1.0);

	WMPaintPixmap(p, pix, 0, 0);
	WMDestroyPainter(p);
	return px;
}

/* the middle of what is drawn, in pixels */
static void middle(const uint32_t *px, int size, int *mx, int *my)
{
	int x, y, x0 = size, y0 = size, x1 = -1, y1 = -1;

	for (y = 0; y < size; y++)
		for (x = 0; x < size; x++)
			if (ALPHA(px[y * size + x]) > 40) {
				x0 = x < x0 ? x : x0;
				y0 = y < y0 ? y : y0;
				x1 = x > x1 ? x : x1;
				y1 = y > y1 ? y : y1;
			}
	*mx = (x0 + x1) / 2;
	*my = (y0 + y1) / 2;
}

/* the paper clip at any size, centred */
static void testClipIcon(void)
{
	int sizes[] = { 48, 72, 144 }, i;

	for (i = 0; i < 3; i++) {
		WMPixmap *pix = WMCreateClipIconPixmap(tScreen, sizes[i]);
		uint32_t *px;
		int mx, my;

		CHECK(pix != NULL);
		if (pix == NULL)
			continue;
		CHECK_INT(WMGetPixmapSize(pix).width, sizes[i]);
		px = picture_of(pix, sizes[i]);
		middle(px, sizes[i], &mx, &my);
		CHECK(abs(mx - sizes[i] / 2) <= sizes[i] / 24 + 1);
		CHECK(abs(my - sizes[i] / 2) <= sizes[i] / 24 + 1);
		free(px);
		WMReleasePixmap(pix);
	}
	CHECK(WMCreateClipIconPixmap(tScreen, 0) == NULL);
	CHECK_INT(WMDockIconSize(64), 48);
}

static void testLogo(void)
{
	WMPixmap *pix = WMCreateDockLogoPixmap(tScreen, 48);

	/* no icon theme in the tests: the GNUstep logo */
	CHECK(pix != NULL);
	if (pix)
		WMReleasePixmap(pix);
}

static WMPixmap *white_square(int size)
{
	RImage *img = RCreateImage((unsigned)size, (unsigned)size, 1);
	RColor white = { 255, 255, 255, 255 };
	WMPixmap *pix;

	RClearImage(img, &white);
	pix = WMCreatePixmapFromRImage(tScreen, img, 0);
	RReleaseImage(img);
	return pix;
}

/* a dark line just outside the icon, nothing inside or further out */
static void testIconOutline(void)
{
	uint32_t px[20 * 20];
	WMPixmap *sq = white_square(10);

	memset(px, 0, sizeof(px));
	WMPaintIconOutline(tScreen, px, 20, 20, 20 * 4, sq, 5, 5, 1.0f);
	CHECK(ALPHA(px[10 * 20 + 4]) > 80);	/* left of the icon */
	CHECK((px[10 * 20 + 4] & 0xffffff) == 0);	/* black */
	CHECK(ALPHA(px[4 * 20 + 4]) > 0 && ALPHA(px[4 * 20 + 4]) < ALPHA(px[10 * 20 + 4]));	/* the corner: softer */
	CHECK(ALPHA(px[10 * 20 + 10]) == 0);	/* under the icon: untouched */
	CHECK(ALPHA(px[10 * 20 + 2]) == 0);	/* two pixels out: nothing */
	WMReleasePixmap(sq);
}

/* painted on white as it was made, it differs from itself without the outline */
static Bool hasLine(WMPixmap *pix)
{
	static uint32_t px[2][20 * 20];
	int k, i;

	for (k = 0; k < 2; k++) {
		WMPainter *p = WMCreateImagePainter(tScreen, px[k], 20, 20, 20, 1);

		for (i = 0; i < 20 * 20; i++)
			px[k][i] = 0xffffffffu;
		if (k == 1)
			WMSetPixmapOutlined(pix, False);
		WMPaintPixmap(p, pix, 2, 2);
		WMDestroyPainter(p);
	}
	return memcmp(px[0], px[1], sizeof(px[0])) != 0;
}

/* every icon painted over something light is outlined by the painter, over something dark not */
static void testPaintedOutline(void)
{
	static const uint32_t backs[] = { 0xffffffffu, 0xff202020u };
	static uint32_t px[40 * 40];
	int b, i, scale, flag;

	for (scale = 1; scale <= 2; scale++)
		for (b = 0; b < 2; b++)
			for (flag = 0; flag < 2; flag++) {
				WMPixmap *sq = white_square(10);
				WMPainter *p;

				for (i = 0; i < 40 * 40; i++)
					px[i] = backs[b];
				WMSetPixmapOutlined(sq, flag);
				p = WMCreateImagePainter(tScreen, px, 20, 20, 40, scale);
				WMPaintPixmap(p, sq, 5, 5);
				WMDestroyPainter(p);
				/* just left of the icon: the line; two logical pixels out, nothing */
				CHECK((px[10 * scale * 40 + 5 * scale - 1] != backs[b]) == (flag && b == 0));
				CHECK(px[10 * scale * 40 + 3 * scale] == backs[b]);
				CHECK(px[10 * scale * 40 + 10 * scale] == 0xffffffffu);
				WMReleasePixmap(sq);
			}
	{
		/* the icons have it as they are made; the symbolic ones do not */
		WMPixmap *icon = WMCreatePixmapFromIconName(tScreen, tThemeIcon("scalable/actions/system-shutdown.svg"), 16);
		WMPixmap *sym = WMCreateSymbolicIconPixmap(tScreen, tThemeIcon("symbolic/actions/system-shutdown-symbolic.svg"),
							   16);

		CHECK(icon && hasLine(icon));
		CHECK(sym && !hasLine(sym));
		WMReleasePixmap(icon);
		WMReleasePixmap(sym);
	}
}

/*
 * At IconSize 48 the running marks keep their shape, clear of the tile's
 * relief, and glow along their contour (DockMarkGlow, 40 when not set):
 * the tile just above and beside the mark differs from a tile without it;
 * its top and its relief do not.
 */
static void testRunningGlow(void)
{
	uint32_t a[48 * 48], b[48 * 48];
	int y;

	WMPaintDockTile(tScreen, a, 48, 48 * 4, NULL, 0);
	/* the short line: rows 43 to 45, the relief (46, 47) untouched */
	WMPaintDockTile(tScreen, b, 48, 48 * 4, NULL, WMTileRunningMark);
	for (y = 43; y <= 45; y++)
		CHECK(b[y * 48 + 24] != a[y * 48 + 24]);
	CHECK(b[46 * 48 + 24] == a[46 * 48 + 24]);
	CHECK(b[47 * 48 + 24] == a[47 * 48 + 24]);
	/* its glow: above the line, and beside it */
	CHECK(b[41 * 48 + 24] != a[41 * 48 + 24]);
	CHECK(b[44 * 48 + 17] != a[44 * 48 + 17]);
	/* the top of the tile: no glow */
	CHECK(b[5 * 48 + 24] == a[5 * 48 + 24]);
	/* around a dot too */
	WMPaintDockTile(tScreen, b, 48, 48 * 4, NULL, WMTileRunningDot);
	CHECK(b[(48 - 4) * 48 + 4 + 2] != a[(48 - 4) * 48 + 4 + 2]);
	/* the long line of one not running: no glow */
	WMPaintDockTile(tScreen, b, 48, 48 * 4, NULL, WMTileNotRunningLine);
	CHECK(b[43 * 48 + 24] != a[43 * 48 + 24]);
	CHECK(b[40 * 48 + 24] == a[40 * 48 + 24]);
}

static void testDockTile(void)
{
	uint32_t a[64 * 64], b[64 * 64];
	WMPixmap *sq = white_square(48);

	WMPaintDockTile(tScreen, a, 64, 64 * 4, sq, 0);
	/* opaque, raised: white top left edge, the icon in the middle */
	CHECK(ALPHA(a[32 * 64 + 1]) == 255);
	CHECK((a[0 * 64 + 10] & 0xffffff) == 0xffffff);
	CHECK((a[32 * 64 + 32] & 0xffffff) == 0xffffff);
	/* Window Maker's dots: the first one at (4, 58) */
	WMPaintDockTile(tScreen, b, 64, 64 * 4, sq, WMTileNotRunning);
	CHECK(b[58 * 64 + 4] != a[58 * 64 + 4]);
	CHECK(b[58 * 64 + 14] != a[58 * 64 + 14]);
	/* the outline darkens the tile around the icon */
	WMPaintDockTile(tScreen, b, 64, 64 * 4, sq, WMTileOutline);
	CHECK((b[32 * 64 + 7] & 0xff) < (a[32 * 64 + 7] & 0xff));
	CHECK(b[32 * 64 + 4] == a[32 * 64 + 4]);
	/* pressed: sunken, the top left edge dark */
	WMPaintDockTile(tScreen, b, 64, 64 * 4, NULL, WMTilePressed);
	CHECK((b[0 * 64 + 10] & 0xffffff) != 0xffffff);
	WMReleasePixmap(sq);
}

static void testClipTile(void)
{
	uint32_t classic[64 * 64], grid[64 * 64], big[96 * 96];
	WMClipTile c;

	memset(&c, 0, sizeof(c));
	c.style = WMClipClassic;
	c.count = 4;
	c.workspace = 1;
	c.titleColor.alpha = 255;
	WMPaintClipTile(tScreen, classic, 64, 64 * 4, &c);
	/* the black diagonal of the top right corner */
	CHECK((classic[0 * 64 + 39] & 0xffffff) == 0);
	c.style = WMClipGrid;
	WMPaintClipTile(tScreen, grid, 64, 64 * 4, &c);
	CHECK(memcmp(classic, grid, sizeof(grid)) != 0);
	/* pressed corner: white */
	c.style = WMClipClassic;
	c.pushed = 1;
	WMPaintClipTile(tScreen, classic, 64, 64 * 4, &c);
	CHECK((classic[3 * 64 + 60] & 0xffffff) == 0xffffff);
	/* any size */
	c.pushed = 0;
	WMPaintClipTile(tScreen, big, 96, 96 * 4, &c);
	CHECK(ALPHA(big[95 * 96 + 95]) == 255);
}

/* the workspaces alone: transparent around, the current one filled, more of them smaller */
static void testWorkspaceGrid(void)
{
	RColor c = { 255, 255, 255, 255 };
	WMPixmap *one = WMCreateWorkspaceGridPixmap(tScreen, 64, 0, 1, &c);
	WMPixmap *six = WMCreateWorkspaceGridPixmap(tScreen, 64, 5, 6, &c);

	CHECK(one != NULL);
	CHECK(six != NULL);
	if (one) {
		WMSize s = WMGetPixmapSize(one);

		CHECK(s.width == 64 && s.height == 64);
		WMReleasePixmap(one);
	}
	if (six)
		WMReleasePixmap(six);
	CHECK(WMCreateWorkspaceGridPixmap(tScreen, 0, 0, 1, &c) == NULL);
}

int main(void)
{
	tOpenScreen();
	RUN(testClipIcon);
	RUN(testLogo);
	RUN(testIconOutline);
	RUN(testPaintedOutline);
	RUN(testDockTile);
	RUN(testRunningGlow);
	RUN(testClipTile);
	RUN(testWorkspaceGrid);
	tCloseScreen();
	return testsDone();
}
