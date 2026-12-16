/*
 * test_look.c -- InterfaceStyle: the classic look kept to the pixel, the
 * soft look (rounded corners) drawn on the same widgets
 *
 * The classic drawings are fixed by a digest of the screen: a change to
 * them shows here. WINGS_LOOK_PRINT=1 prints the digests to set them again
 * after a change made on purpose.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "testui.h"

#include <WINGs/WDock.h>

#include <stdint.h>
#include <stdlib.h>

/* the digests of the classic look */
#define NEXT_WIDGETS 0xd20b055du
#define NEXT_FOCUSED 0x6178a3cdu
#define NEXT_MENU 0xb3151a04u
#define NEXT_TITLE 0xa7764b09u
#define NEXT_RESIZEBAR 0x23553b9du
#define NEXT_DOCK 0x0a2ef6b2u
#define NEXT_OSD 0x6511bb7du

/* the window that has the keyboard (event.c) */
void W_SetKeyWindow(WMScreen *scr, WMView *top);

static WMWindow *win;
static WMButton *button, *check, *radio;
static WMTextField *field;
static WMPopUpButton *popup;
static WMList *list;
static WMFrame *frame;
static WMSlider *slider;
static WMProgressIndicator *progress;
static WMTabView *tabs;
static WMColorWell *well;

static uint32_t digestPixels(const uint32_t *px, size_t n)
{
	uint32_t h = 2166136261u;
	size_t i;

	for (i = 0; i < n; i++) {
		h ^= px[i];
		h *= 16777619u;
	}
	return h;
}

static uint32_t digestScreen(void)
{
	RImage *img;
	uint32_t h = 2166136261u;
	size_t i, n;

	WMFlushScreen(tScreen);
	img = WMHeadlessSnapshotScreen(WMScreenBackend(tScreen));
	if (img == NULL)
		return 0;
	n = (size_t)img->width * img->height * (img->format == RRGBAFormat ? 4 : 3);
	for (i = 0; i < n; i++) {
		h ^= img->data[i];
		h *= 16777619u;
	}
	RReleaseImage(img);
	return h;
}

static void checkDigest(const char *name, uint32_t got, uint32_t want)
{
	if (getenv("WINGS_LOOK_PRINT")) {
		printf("#define %s 0x%08xu\n", name, got);
		return;
	}
	if (got != want)
		fprintf(stderr, "  %s: 0x%08x, expected 0x%08x\n", name, got, want);
	CHECK(got == want);
}

static void setStyle(const char *style)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();

	if (style)
		WMSetUDStringForKey(ud, style, "InterfaceStyle");
	else
		WMRemoveUDObjectForKey(ud, "InterfaceStyle");
	WMReloadWidgetTheme(tScreen);
}

static void place(void *w, int x, int y, unsigned width, unsigned height)
{
	WMMoveWidget(w, x, y);
	WMResizeWidget(w, width, height);
}

/* one of each widget drawn with a relief, at fixed places */
static void makeWindow(void)
{
	WMTabViewItem *item;
	WMLabel *label;
	int i;

	win = WMCreateWindow(tScreen, "look");
	WMResizeWidget(win, 460, 340);

	button = WMCreateButton(win, WBTMomentaryPush);
	place(button, 10, 10, 90, 24);
	WMSetButtonText(button, "OK");
	WMSetButtonKeyEquivalent(button, WK_Return, 0);	/* the default button: the accent in the soft look */
	check = WMCreateButton(win, WBTSwitch);
	place(check, 110, 10, 100, 20);
	WMSetButtonText(check, "Check");
	WMSetButtonSelected(check, True);
	radio = WMCreateButton(win, WBTRadio);
	place(radio, 220, 10, 100, 20);
	WMSetButtonText(radio, "Radio");
	WMSetButtonSelected(radio, True);

	field = WMCreateTextField(win);
	place(field, 10, 44, 150, 22);
	WMSetTextFieldText(field, "text");
	popup = WMCreatePopUpButton(win);
	place(popup, 170, 44, 120, 22);
	WMAddPopUpButtonItem(popup, "First");
	WMAddPopUpButtonItem(popup, "Second");
	WMSetPopUpButtonSelectedItem(popup, 0);

	list = WMCreateList(win);
	place(list, 10, 76, 150, 110);
	for (i = 0; i < 4; i++) {
		char row[16];

		snprintf(row, sizeof(row), "Row %d", i);
		WMAddListItem(list, row);
	}
	WMSelectListItem(list, 1);

	frame = WMCreateFrame(win);
	place(frame, 170, 76, 150, 110);
	WMSetFrameTitle(frame, "Frame");
	label = WMCreateLabel(frame);
	place(label, 10, 30, 100, 20);
	WMSetLabelText(label, "Inside");

	slider = WMCreateSlider(win);
	place(slider, 10, 196, 150, 16);
	WMSetSliderValue(slider, 40);
	progress = WMCreateProgressIndicator(win);
	place(progress, 170, 196, 150, 16);
	WMSetProgressIndicatorValue(progress, 60);

	tabs = WMCreateTabView(win);
	place(tabs, 10, 222, 310, 100);
	item = WMCreateTabViewItemWithIdentifier(0);
	WMSetTabViewItemLabel(item, "One");
	WMAddItemInTabView(tabs, item);
	item = WMCreateTabViewItemWithIdentifier(1);
	WMSetTabViewItemLabel(item, "Two");
	WMAddItemInTabView(tabs, item);

	well = WMCreateColorWell(win);
	place(well, 330, 10, 60, 40);

	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMFlushScreen(tScreen);
}

static uint32_t digestDecoration(Bool title, Bool focused)
{
	WMDecoration d;
	unsigned w = 300, h = (unsigned)(title ? WMDecorationTitleHeight(tScreen) : WMDecorationResizeBarHeight(tScreen));
	uint32_t *px = wmalloc((size_t)w * h * sizeof(uint32_t)), sum;

	memset(&d, 0, sizeof(d));
	d.title = "Window";
	d.width = w;
	d.focused = focused;
	if (title)
		WMPaintDecorationTitle(tScreen, &d, px, w, 1.0);
	else
		WMPaintDecorationResizeBar(tScreen, &d, px, w, 1.0);
	sum = digestPixels(px, (size_t)w * h);
	wfree(px);
	return sum;
}

static uint32_t dockColumn(const char *file);
static uint32_t osdPicture(const char *file);

/* InterfaceStyle = classic: the drawings of WINGs, to the pixel (and in every letter case) */
static void testClassicKept(void)
{
	const char *styles[] = { "classic", "Classic" };
	int i;

	setStyle(NULL);
	CHECK(WMGetInterfaceStyle(tScreen) == WISSoft);	/* unset: the soft look */
	for (i = 0; i < 2; i++) {
		WMMenu *menu;

		setStyle(styles[i]);
		makeWindow();
		CHECK(WMGetInterfaceStyle(tScreen) == WISClassic);
		checkDigest("NEXT_WIDGETS", digestScreen(), NEXT_WIDGETS);
		W_SetKeyWindow(tScreen, WMWidgetView(win));
		WMSetFocusToWidget(list);
		checkDigest("NEXT_FOCUSED", digestScreen(), NEXT_FOCUSED);
		WMSetFocusToWidget(field);
		W_SetKeyWindow(tScreen, NULL);

		menu = WMCreateMenu(tScreen, "Menu");
		WMAddMenuItem(menu, "Open", NULL, NULL);
		WMAddMenuItem(menu, "Close", NULL, NULL);
		WMPopUpMenu(menu, win, 340, 80);
		checkDigest("NEXT_MENU", digestScreen(), NEXT_MENU);
		WMCloseMenu(menu);
		WMDestroyMenu(menu);

		checkDigest("NEXT_TITLE", digestDecoration(True, True) ^ digestDecoration(True, False), NEXT_TITLE);
		checkDigest("NEXT_RESIZEBAR", digestDecoration(False, True), NEXT_RESIZEBAR);
		checkDigest("NEXT_DOCK", dockColumn(getenv("WINGS_LOOK_DOCK_NEXT")), NEXT_DOCK);
		checkDigest("NEXT_OSD", osdPicture(getenv("WINGS_LOOK_OSD_NEXT")), NEXT_OSD);
		WMDestroyWidget(win);
		if (getenv("WINGS_LOOK_PRINT"))
			break;
	}
}

/*
 * A column of dock tiles over the desktop's color, as the compositor shows
 * them: the clip, the main tile, then tiles in each state; saved to `file`
 * when given. Returns the digest of the column.
 */
/* opaque pixels saved as a PNG (to look at) */
static void savePixels(const char *file, const uint32_t *px, int w, int h)
{
	RImage *img = RCreateImage((unsigned)w, (unsigned)h, False);
	int i;

	for (i = 0; img && i < w * h; i++) {
		img->data[3 * i] = (unsigned char)(px[i] >> 16);
		img->data[3 * i + 1] = (unsigned char)(px[i] >> 8);
		img->data[3 * i + 2] = (unsigned char)px[i];
	}
	if (img) {
		RSaveImage(img, file, "PNG");
		RReleaseImage(img);
	}
}

/* a level shown on the screen (WMPaintOSD) over the desktop's color; saved to `file` when given */
static uint32_t osdPicture(const char *file)
{
	WMFont *font = WMBoldSystemFontOfSize(tScreen, 15);
	WMSize s = WMOSDSize(tScreen, font);
	int w = (int)s.width, h = (int)s.height, i, k;
	uint32_t *px = wmalloc((size_t)w * h * 4), sum;
	WMPainter *p = WMCreateImagePainter(tScreen, px, s.width, s.height, s.width, 1.0);

	memset(px, 0, (size_t)w * h * 4);
	WMPaintOSD(p, tScreen, font, WMOSDVolume, 60, False, w, h);
	WMDestroyPainter(p);
	for (i = 0; i < w * h; i++) {
		uint32_t src = px[i], a = src >> 24, out = 0;

		for (k = 0; k < 24; k += 8)
			out |= (((src >> k) & 0xff) + ((0x50506eu >> k) & 0xff) * (255 - a) / 255) << k;
		px[i] = 0xff000000u | out;
	}
	sum = digestPixels(px, (size_t)w * h);
	if (file)
		savePixels(file, px, w, h);
	wfree(px);
	if (font)
		WMReleaseFont(font);
	return sum;
}

static uint32_t dockColumn(const char *file)
{
	static const int states[] = { WMTileNotRunning, WMTileRunningDot, WMTileRunningMark | WMTileActive, WMTileHover,
				      WMTilePressed | WMTileRunningDot };
	enum { S = 64, N = 7 };
	uint32_t *col = wmalloc((size_t)S * S * N * 4), *tile = wmalloc((size_t)S * S * 4), sum;
	WMPixmap *logo = WMCreateDockLogoPixmap(tScreen, WMDockIconSize(S));
	WMClipTile clip;
	int t, i;

	for (i = 0; i < S * S * N; i++)
		col[i] = 0xff50506eu;	/* the desktop */
	for (t = 0; t < N; t++) {
		memset(tile, 0, (size_t)S * S * 4);
		if (t == 0) {
			memset(&clip, 0, sizeof(clip));
			clip.style = WMClipGrid;
			clip.count = 4;
			clip.titleColor.alpha = 255;
			clip.flags = WMTileRoundTopLeft | WMTileRoundTopRight;	/* the head of the column */
			WMPaintClipTile(tScreen, tile, S, S * 4, &clip);
		} else {
			/* its end: the last tile's outer corners */
			WMPaintDockTile(tScreen, tile, S, S * 4, logo, (t == 1 ? 0 : states[t - 2]) |
					(t == N - 1 ? WMTileRoundBottomLeft | WMTileRoundBottomRight : 0));
		}
		for (i = 0; i < S * S; i++) {
			uint32_t s = tile[i], d = col[t * S * S + i], a = s >> 24, out = 0;
			int k;

			for (k = 0; k < 24; k += 8)
				out |= (((s >> k) & 0xff) + ((d >> k) & 0xff) * (255 - a) / 255) << k;
			col[t * S * S + i] = 0xff000000u | out;
		}
	}
	sum = digestPixels(col, (size_t)S * S * N);
	if (file)
		savePixels(file, col, S, S * N);
	if (logo)
		WMReleasePixmap(logo);
	wfree(col);
	wfree(tile);
	return sum;
}

/* InterfaceStyle = modern: rounded corners in the color behind, the radii from one table */
static void testSoftLook(void)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	unsigned long back;

	setStyle("modern");
	CHECK(WMGetInterfaceStyle(tScreen) == WISSoft);
	CHECK(WMGetDefaultScrollerStyle(tScreen) == WSModernStyle);	/* ScrollerStyle unset: as the interface */
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICSmall), 4);
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICControl), 6);
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICWindow), 10);
	makeWindow();
	back = tPixel(win, 2, 2);
	/* the corners of a button, a field, a list: the window's color, where the classic look has its edges */
	CHECK(tPixel(button, 0, 0) == back);
	CHECK(tPixel(button, (int)WMWidgetWidth(button) - 1, (int)WMWidgetHeight(button) - 1) == back);
	CHECK(tPixel(field, 0, 0) == back);
	CHECK(tPixel(list, 0, 0) == back);
	/* inside the rounding: the border, not the window */
	CHECK(tPixel(button, (int)WMWidgetWidth(button) / 2, 0) != back);
	CHECK(tPixel(field, (int)WMWidgetWidth(field) / 2, 0) != back);
	CHECK(digestScreen() != NEXT_WIDGETS);
	/* the dock: its tiles as in the classic look, side by side; only the outer corners of its ends rounded */
	CHECK(dockColumn(getenv("WINGS_LOOK_DOCK")) != NEXT_DOCK);
	CHECK(osdPicture(getenv("WINGS_LOOK_OSD")) != NEXT_OSD);	/* the panels' colors, the level in the accent */
	{
		uint32_t soft[64 * 64], square[64 * 64];

		memset(soft, 0, sizeof(soft));
		WMPaintDockTile(tScreen, soft, 64, 64 * 4, NULL, WMTileNotRunning);
		CHECK((soft[0] >> 24) == 255 && (soft[64 * 64 - 1] >> 24) == 255);	/* the middle: square */
		memset(square, 0, sizeof(square));
		WMPaintDockTile(tScreen, square, 64, 64 * 4, NULL, WMTileNotRunning | WMTileRoundBottomLeft);
		CHECK((square[64 * 63] >> 24) == 0);	/* the corner named */
		CHECK((square[0] >> 24) == 255 && (square[64 * 64 - 1] >> 24) == 255);	/* the others kept */
		CHECK(square[32 * 64 + 32] == soft[32 * 64 + 32]);
	}
	/* the frame: its outer corners transparent, the top ones on the title bar, the bottom ones on the resize bar */
	{
		WMDecoration d;
		unsigned fw = 200, th = (unsigned)WMDecorationTitleHeight(tScreen), rh = (unsigned)WMDecorationResizeBarHeight(tScreen);
		uint32_t *t = wmalloc((size_t)fw * th * 4), *r = wmalloc((size_t)fw * rh * 4);

		memset(&d, 0, sizeof(d));
		d.title = "Window";
		d.width = fw;
		d.focused = True;
		CHECK(WMDecorationRepaintsOnHover(tScreen));	/* TitleBarStyle unset: the round buttons */
		WMPaintDecorationTitle(tScreen, &d, t, fw, 1.0);
		WMPaintDecorationResizeBar(tScreen, &d, r, fw, 1.0);
		CHECK((t[0] >> 24) == 0 && (t[fw - 1] >> 24) == 0);
		CHECK((t[(th - 1) * fw] >> 24) == 255);	/* the bottom of the title bar meets the window */
		CHECK((t[fw / 2] >> 24) == 255);
		CHECK((r[(rh - 1) * fw] >> 24) == 0 && (r[rh * fw - 1] >> 24) == 0);
		CHECK((r[fw / 2] >> 24) == 255 && (r[0] >> 24) > 240);	/* its top meets the window */
		wfree(t);
		wfree(r);
	}
	W_SetKeyWindow(tScreen, WMWidgetView(win));
	WMSetFocusToWidget(list);
	WMFlushScreen(tScreen);
	{
		WMMenu *menu = WMCreateMenu(tScreen, "Menu"), *sub = WMCreateMenu(tScreen, "Programs");
		WMEvent ev;

		WMAddMenuItem(sub, "Terminal", NULL, NULL);
		WMAddMenuSubmenu(menu, "Programs", sub);
		WMAddMenuItem(menu, "Open", NULL, NULL);
		WMAddMenuSeparator(menu);
		WMAddMenuItem(menu, "Close", NULL, NULL);
		WMPopUpMenu(menu, win, 480, 20);
		/* the pointer on the second entry: it is lit */
		memset(&ev, 0, sizeof(ev));
		ev.type = MotionNotify;
		ev.window = WMGetMenuView(menu);
		ev.x = 30;
		ev.y = (int)WMGetViewSize(WMGetMenuView(menu)).height * 2 / 5 + 4;
		WMHandleEvent(&ev);
		/* a copy torn off beside it: the close button in its title */
		WMTearOffMenu(menu, 480, 220);
		/* the pop up button's list open: the item chosen checked at its left */
		memset(&ev, 0, sizeof(ev));
		ev.type = ButtonPress;
		ev.button = Button1;
		ev.window = WMWidgetView(popup);
		ev.x = 20;
		ev.y = (int)WMWidgetHeight(popup) / 2;
		WMHandleEvent(&ev);
		WMFlushScreen(tScreen);
		if (getenv("WINGS_LOOK_SNAPSHOT"))
			tSnapshot(tScreen, getenv("WINGS_LOOK_SNAPSHOT"));
		WMCloseMenu(menu);
		WMDestroyMenu(menu);
	}
	W_SetKeyWindow(tScreen, NULL);
	WMDestroyWidget(win);

	/* InterfaceCornerScale: every radius larger, out of range ignored */
	WMSetUDFloatForKey(ud, 1.5f, "InterfaceCornerScale");
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICControl), 9);
	{
		/*
		 * The largest corners: the three dots of a dock's end tile where they are on any tile and
		 * whole: every pixel they paint on a tile in the middle opaque on the end tile too (the
		 * corner cut before them)
		 */
		static const int marks[] = { WMTileNotRunning };
		int sizes[] = { 48, 56, 64 }, s, k, i;

		for (s = 0; s < 3; s++) {
			int n = sizes[s];
			size_t bytes = (size_t)n * n * 4;
			uint32_t *bare = wmalloc(bytes), *middle = wmalloc(bytes), *end = wmalloc(bytes);

			for (k = 0; k < 1; k++) {
				Bool same = True;

				memset(bare, 0, bytes);
				memset(middle, 0, bytes);
				memset(end, 0, bytes);
				WMPaintDockTile(tScreen, bare, n, (size_t)n * 4, NULL, 0);
				WMPaintDockTile(tScreen, middle, n, (size_t)n * 4, NULL, marks[k]);
				WMPaintDockTile(tScreen, end, n, (size_t)n * 4, NULL, marks[k] | WMTileRoundBottomLeft);
				for (i = 0; i < n * n; i++)
					if (middle[i] != bare[i] && (end[i] >> 24) != 255) {
						if (same && getenv("WINGS_LOOK_PRINT"))
							fprintf(stderr, "size %d mark %d at %d,%d\n", n, k, i % n, i / n);
						same = False;
					}
				CHECK(same);
			}
			wfree(bare);
			wfree(middle);
			wfree(end);
		}
	}
	WMSetUDFloatForKey(ud, 9.0f, "InterfaceCornerScale");
	WMReloadWidgetTheme(tScreen);
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICControl), 6);
	WMRemoveUDObjectForKey(ud, "InterfaceCornerScale");

	/* back to the classic look: nothing of the soft look left */
	setStyle("classic");
	CHECK(WMGetInterfaceStyle(tScreen) == WISClassic);
	CHECK(WMGetDefaultScrollerStyle(tScreen) == WSClassicStyle);
	CHECK_INT(WMInterfaceCornerRadius(tScreen, WICControl), 0);
}

int main(void)
{
	tOpenScreen();
	RUN(testClassicKept);
	RUN(testSoftLook);
	RUN(testClassicKept);	/* the soft look left no trace */
	tCloseScreen();
	return testsDone();
}
