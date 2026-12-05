/*
 * test_editor.c -- the editor drawn off screen, with and without every tool used once
 *
 * Runs ./wmshot --file on a picture made here, --snapshot writing the
 * window as a PNG (libwings' headless backend, no compositor needed).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <wraster.h>
#include "../../../libwings/tests/test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int differ(RImage *a, RImage *b)
{
	size_t i, n, count = 0;

	if (a->width != b->width || a->height != b->height)
		return 1 << 30;
	n = (size_t)a->width * (size_t)a->height * (a->format == RRGBAFormat ? 4 : 3);
	for (i = 0; i < n; i++)
		count += a->data[i] != b->data[i];
	return (int)count;
}

static void testSnapshots(void)
{
	RImage *in = RCreateImage(400, 300, 1), *plain, *painted;
	int x, y;

	for (y = 0; y < 300; y++)
		for (x = 0; x < 400; x++) {
			unsigned char *p = in->data + ((size_t)y * 400 + (size_t)x) * 4;

			p[0] = (unsigned char)(x * 255 / 400);
			p[1] = (unsigned char)(y * 255 / 300);
			p[2] = 160;
			p[3] = 255;
		}
	CHECK(RSaveImage(in, "tests/in.png", "PNG"));
	CHECK_INT(system("./wmshot --file tests/in.png --snapshot tests/plain.png"), 0);
	CHECK_INT(system("./wmshot --file tests/in.png --snapshot tests/painted.png --demo-paints"), 0);
	plain = RLoadImage("tests/plain.png", 0);
	painted = RLoadImage("tests/painted.png", 0);
	CHECK(plain != NULL);
	CHECK(painted != NULL);
	if (plain && painted) {
		CHECK(plain->width >= 400);
		CHECK(differ(plain, painted) > 1000);	/* the paints show */
	}
	if (plain)
		RReleaseImage(plain);
	if (painted)
		RReleaseImage(painted);
	RReleaseImage(in);
}

/* zoomed in, the picture fills the view; without the buttons, the view is taller */
static void testZoomAndPanel(void)
{
	RImage *plain, *zoomed, *bare;

	CHECK_INT(system("./wmshot --file tests/in.png --snapshot tests/plain.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_ZOOM=1 ./wmshot --file tests/in.png --snapshot tests/zoomed.png"), 0);
	CHECK_INT(system("./wmshot --file tests/in.png --no-decorations --snapshot tests/bare.png"), 0);
	plain = RLoadImage("tests/plain.png", 0);
	zoomed = RLoadImage("tests/zoomed.png", 0);
	bare = RLoadImage("tests/bare.png", 0);
	CHECK(plain && zoomed && bare);
	if (plain && zoomed) {
		RColor c;

		CHECK(differ(plain, zoomed) > 1000);
		/* fitted, the left edge of the view is the dark back; zoomed, the picture's blue */
		RGetPixel(plain, 12, plain->height / 2, &c);
		CHECK(c.blue < 80);
		RGetPixel(zoomed, 12, zoomed->height / 2, &c);
		CHECK(c.blue > 120);
	}
	if (plain && bare)
		CHECK(differ(plain, bare) > 1000);	/* the rows of buttons gone */
	if (plain)
		RReleaseImage(plain);
	if (zoomed)
		RReleaseImage(zoomed);
	if (bare)
		RReleaseImage(bare);
}

/* a crop applied with Return: the view shows the part alone; undone twice, the screenshot as taken */
static void testApplyCrop(void)
{
	RImage *plain, *cut, *back;

	CHECK_INT(system("./wmshot --file tests/in.png --snapshot tests/plain.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_CROP=apply ./wmshot --file tests/in.png --snapshot tests/cut.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_CROP=undo ./wmshot --file tests/in.png --snapshot tests/back.png"), 0);
	plain = RLoadImage("tests/plain.png", 0);
	cut = RLoadImage("tests/cut.png", 0);
	back = RLoadImage("tests/back.png", 0);
	CHECK(plain && cut && back);
	if (plain && cut) {
		RColor a, b;

		/* the middle of the view: the middle of the picture, then of its right quarter (redder) */
		RGetPixel(plain, plain->width / 2, plain->height / 2, &a);
		RGetPixel(cut, cut->width / 2, cut->height / 2, &b);
		CHECK(a.red > 100 && a.red < 160);
		CHECK(b.red > 200);
	}
	if (plain && back)
		CHECK_INT(differ(plain, back), 0);
	if (plain)
		RReleaseImage(plain);
	if (cut)
		RReleaseImage(cut);
	if (back)
		RReleaseImage(back);
}

static int brightAt(RImage *img, int x, int y)
{
	RColor c;

	RGetPixel(img, x, y, &c);
	return c.red + c.green + c.blue > 3 * 90;
}

/*
 * The columns of the picture in the middle row of a snapshot: where it is
 * not the dark back, inside that back (the window's light sides left out)
 */
static int pictureWidth(RImage *img)
{
	int x, y = img->height / 2, left = 0, right = img->width - 1, n = 0;

	while (left < img->width && brightAt(img, left, y))
		left++;
	while (right >= 0 && brightAt(img, right, y))
		right--;
	for (x = left; x <= right; x++)
		n += brightAt(img, x, y);
	return n;
}

/*
 * The crop's handles: its left edge dragged to the middle of the picture,
 * then the crop moved to its left edge: applied, the left half shown.
 */
static void testCropHandles(void)
{
	RImage *plain, *cut, *marked;

	CHECK_INT(system("./wmshot --file tests/in.png --snapshot tests/plain.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_CROP=handles ./wmshot --file tests/in.png --snapshot tests/handles.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_CROP=marked ./wmshot --file tests/in.png --snapshot tests/marked.png"), 0);
	plain = RLoadImage("tests/plain.png", 0);
	cut = RLoadImage("tests/handles.png", 0);
	marked = RLoadImage("tests/marked.png", 0);
	CHECK(plain && cut && marked);
	if (plain && cut) {
		RColor c;
		int all = pictureWidth(plain), half = pictureWidth(cut);

		CHECK(all > 300);
		CHECK(half > all / 2 - 8 && half < all / 2 + 8);	/* half of it */
		RGetPixel(cut, cut->width / 2, cut->height / 2, &c);
		CHECK(c.red < 110);	/* the left half: less red than the middle of the whole */
	}
	if (plain && marked)
		CHECK(differ(plain, marked) > 1000);	/* the mark and its handles */
	if (plain)
		RReleaseImage(plain);
	if (cut)
		RReleaseImage(cut);
	if (marked)
		RReleaseImage(marked);
}

/* a crop applied, the crop tool again: the whole picture, the crop to adjust; adjusted, cut again */
static void testCropReopened(void)
{
	RImage *plain, *reopen, *readjust;

	CHECK_INT(system("WMSHOT_TEST_CROP=reopen ./wmshot --file tests/in.png --snapshot tests/reopen.png"), 0);
	CHECK_INT(system("WMSHOT_TEST_CROP=readjust ./wmshot --file tests/in.png --snapshot tests/readjust.png"), 0);
	plain = RLoadImage("tests/plain.png", 0);
	reopen = RLoadImage("tests/reopen.png", 0);
	readjust = RLoadImage("tests/readjust.png", 0);
	CHECK(plain && reopen && readjust);
	if (plain && reopen) {
		RColor c;

		/* as wide as the whole picture, its left part darkened */
		RGetPixel(plain, plain->width / 2 - 100, plain->height / 2, &c);
		CHECK(c.red + c.green + c.blue > 3 * 90);
		CHECK(differ(plain, reopen) > 1000);
		RGetPixel(reopen, reopen->width / 2 + 160, reopen->height / 2, &c);
		CHECK(c.red > 180);	/* the crop, not darkened */
	}
	if (plain && readjust) {
		int all = pictureWidth(plain), half = pictureWidth(readjust);

		CHECK(half > all / 2 - 8 && half < all / 2 + 8);
	}
	if (plain)
		RReleaseImage(plain);
	if (reopen)
		RReleaseImage(reopen);
	if (readjust)
		RReleaseImage(readjust);
}

/* the size typed over its number: taken, within its limits; not a number, left as it was */
static void testTypedSize(void)
{
	FILE *f;
	int v = 0;

	CHECK_INT(system("WMSHOT_TEST_SIZE=17:tests/size.out ./wmshot --file tests/in.png --snapshot tests/size.png"), 0);
	f = fopen("tests/size.out", "r");
	CHECK(f && fscanf(f, "%d", &v) == 1);
	CHECK_INT(v, 17);
	if (f)
		fclose(f);
	CHECK_INT(system("WMSHOT_TEST_SIZE=900:tests/size.out ./wmshot --file tests/in.png --snapshot tests/size.png"), 0);
	f = fopen("tests/size.out", "r");
	CHECK(f && fscanf(f, "%d", &v) == 1);
	CHECK_INT(v, 50);
	if (f)
		fclose(f);
	CHECK_INT(system("WMSHOT_TEST_SIZE=abc:tests/size.out ./wmshot --file tests/in.png --snapshot tests/size.png"), 0);
	f = fopen("tests/size.out", "r");
	CHECK(f && fscanf(f, "%d", &v) == 1);
	CHECK(v != 0 && v < 50);	/* the size it had */
	if (f)
		fclose(f);
}

static int fileHas(const char *path, const char *text)
{
	char line[1024];
	FILE *f = fopen(path, "r");
	int found = 0;

	while (f && !found && fgets(line, sizeof(line), f))
		found = strstr(line, text) != NULL;
	if (f)
		fclose(f);
	return found;
}

/*
 * "Screenshot saved" and its Show in Folder button, on a bus of the test's
 * own (dbus-run-session; skipped without it): the file manager is asked to
 * show the file, after wmshot itself has quit.
 */
static void testNotificationButtons(void)
{
	if (system("command -v dbus-run-session >/dev/null 2>&1") != 0) {
		printf("  (no dbus-run-session: the notification's buttons not tried)\n");
		return;
	}
	CHECK(system("mkdir -p tests/config-notify/waymaker && echo '{ Notify = YES; }' > "
		     "tests/config-notify/waymaker/WMShot") == 0);
	CHECK_INT(system("dbus-run-session -- sh -c '"
			 "./tests/fakebus folder tests/bus.log & "
			 "while ! grep -q ready tests/bus.log 2>/dev/null; do sleep 0.05; done; "
			 "LC_ALL=C LANG=C XDG_CONFIG_HOME=tests/config-notify ./wmshot --file tests/in.png --save -o tests/saved.png "
			 ">/dev/null; wait'"), 0);
	CHECK(fileHas("tests/bus.log", "Notify Screenshot saved: saved.png"));
	CHECK(fileHas("tests/bus.log", "ShowItems file://"));
	CHECK(fileHas("tests/bus.log", "/tests/saved.png"));
	/* the folder comes forward with the click's token, also in a file manager that runs already */
	CHECK(fileHas("tests/bus.log", "StartupId fake-token"));
}

/*
 * --ocr through a tesseract of the test's own (it says what it was given), --share through a
 * ShareCommand that writes down the file it was given
 */
static void testOcrAndShare(void)
{
	CHECK(system("mkdir -p tests/bin tests/config-share/waymaker && "
		     "printf '#!/bin/sh\\necho \"WORDS IN $1\"\\nprintf \"\\\\n\\\\f\"\\n' > tests/bin/tesseract && "
		     "chmod +x tests/bin/tesseract") == 0);
	CHECK(system("echo '{ Notify = NO; ShareCommand = \"echo shared %f > tests/shared.out\"; }' > "
		     "tests/config-share/waymaker/WMShot") == 0);
	CHECK_INT(system("PATH=tests/bin:$PATH XDG_CONFIG_HOME=tests/config-share WAYLAND_DISPLAY=wmshot-test-none "
			 "./wmshot --file tests/in.png --ocr > tests/ocr.out 2>/dev/null"), 0);	/* printed, not copied */
	CHECK(fileHas("tests/ocr.out", "WORDS IN "));
	CHECK(fileHas("tests/ocr.out", ".png"));
	CHECK_INT(system("rm -f tests/shared.out; XDG_CONFIG_HOME=tests/config-share ./wmshot --file tests/in.png "
			 "--share -o tests/to-share.png >/dev/null; sleep 0.3"), 0);
	CHECK(fileHas("tests/shared.out", "shared tests/to-share.png"));
}

/* the panel as it was left: its last choice read back from $XDG_STATE_HOME */
static void testPanelRemembers(void)
{
	RImage *fresh, *again;
	FILE *f;

	CHECK(system("rm -rf tests/state && mkdir -p tests/state/waymaker") == 0);
	CHECK_INT(system("XDG_STATE_HOME=tests/state WAYLAND_DISPLAY=wmshot-test-none "
			 "./wmshot --panel --snapshot tests/panel-fresh.png"), 0);
	f = fopen("tests/state/waymaker/WMShotPanel", "w");
	CHECK(f != NULL);
	if (f) {
		fputs("{ Mode = screen; Delay = 3; Cursor = YES; Edit = NO; }\n", f);
		fclose(f);
	}
	CHECK_INT(system("XDG_STATE_HOME=tests/state WAYLAND_DISPLAY=wmshot-test-none "
			 "./wmshot --panel --snapshot tests/panel-again.png"), 0);
	fresh = RLoadImage("tests/panel-fresh.png", 0);
	again = RLoadImage("tests/panel-again.png", 0);
	CHECK(fresh && again);
	if (fresh && again)
		CHECK(differ(fresh, again) > 100);	/* another choice, the delay, the switches */
	if (fresh)
		RReleaseImage(fresh);
	if (again)
		RReleaseImage(again);
}

/* the panel asked to be tiny keeps the size its content needs (nothing cut) */
static void testPanelMinimum(void)
{
	RImage *small, *natural;

	CHECK_INT(system("XDG_STATE_HOME=tests/state WAYLAND_DISPLAY=wmshot-test-none ./wmshot --panel --snapshot tests/panel.png"), 0);
	CHECK_INT(system("WMSHOT_PANEL_SIZE=100x50 XDG_STATE_HOME=tests/state WAYLAND_DISPLAY=wmshot-test-none "
			 "./wmshot --panel --snapshot tests/panel-small.png"), 0);
	natural = RLoadImage("tests/panel.png", 0);
	small = RLoadImage("tests/panel-small.png", 0);
	CHECK(natural != NULL && small != NULL);
	if (natural && small) {
		CHECK(small->width > 200);	/* the buttons' row: "Cancel" and "Take Screenshot" */
		CHECK(small->height > 200);	/* six choices, the delay, the buttons */
		CHECK(small->width <= natural->width);
	}
	if (natural)
		RReleaseImage(natural);
	if (small)
		RReleaseImage(small);
}

/* grim's -t and -q: the format by name or by extension, the quality a smaller file */
static void testFormats(void)
{
	RImage *jpg;
	FILE *f;
	char head[3] = { 0, 0, 0 };
	struct stat hi, lo;

	/* settings of the tests' own: no notification on the desktop of whoever runs them */
	CHECK(system("mkdir -p tests/config/waymaker && echo '{ Notify = NO; }' > tests/config/waymaker/WMShot") == 0);
	setenv("XDG_CONFIG_HOME", "tests/config", 1);

	CHECK_INT(system("./wmshot --file tests/in.png --save -t jpeg -q 95 -o tests/hi.out"), 0);
	CHECK_INT(system("./wmshot --file tests/in.png --save -t jpg -q 20 -o tests/lo.out"), 0);
	CHECK_INT(system("./wmshot --file tests/in.png --save -o tests/out.ppm"), 0);
	CHECK(system("./wmshot --file tests/in.png --save -t gif -o tests/no.out 2>/dev/null") != 0);
	jpg = RLoadImage("tests/hi.out", 0);
	CHECK(jpg != NULL && jpg->width == 400 && jpg->height == 300);
	if (jpg)
		RReleaseImage(jpg);
	CHECK(stat("tests/hi.out", &hi) == 0 && stat("tests/lo.out", &lo) == 0 && lo.st_size < hi.st_size);
	f = fopen("tests/out.ppm", "rb");
	CHECK(f != NULL && fread(head, 1, 2, f) == 2);
	if (f)
		fclose(f);
	CHECK(strcmp(head, "P6") == 0);
}

int main(void)
{
	RUN(testSnapshots);
	RUN(testPanelMinimum);
	RUN(testFormats);
	RUN(testZoomAndPanel);
	RUN(testApplyCrop);
	RUN(testCropHandles);
	RUN(testCropReopened);
	RUN(testTypedSize);
	RUN(testPanelRemembers);
	RUN(testNotificationButtons);
	RUN(testOcrAndShare);
	return testsDone();
}
