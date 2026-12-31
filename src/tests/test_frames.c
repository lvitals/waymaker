/*
 * test_frames.c -- the compositor off screen, read back from a screenshot
 *
 * Starts waymaker with the headless backend and a wterm inside, waits for
 * its --screenshot and checks what it shows: Window Maker's background,
 * the frame of the focused window (black title bar, the close button at
 * the left), the resize bar, the soft shadow around it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "../../libwings/tests/test.h"

#include <wraster.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char shot[256];

static unsigned rgb(RImage *img, int x, int y)
{
	RColor c;

	RGetPixel(img, x, y, &c);
	return (unsigned)c.red << 16 | (unsigned)c.green << 8 | c.blue;
}

static void testFramedWindow(void)
{
	pid_t pid;
	int status;
	RImage *img;
	int x, y, titleTop = -1, title = 0, resize = -1, shadowTop = -1, button = -1;

	snprintf(shot, sizeof(shot), "/tmp/waymaker-test-%ld.png", (long)getpid());
	unlink(shot);
	pid = fork();
	if (pid == 0) {
		/* the default settings, whatever the user configured */
		setenv("XDG_CONFIG_HOME", "/nonexistent", 1);
		if (freopen("/dev/null", "w", stderr) == NULL)
			_exit(127);
		execl("./waymaker", "./waymaker", "--size", "800x600", "--screenshot", shot, "--screenshot-delay", "2000",
		      "-s", "../apps/wterm/wterm -geometry 50x10 -e sleep 10", (char *)NULL);
		_exit(127);
	}
	CHECK(pid > 0);
	if (pid <= 0)
		return;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	img = RLoadImage(shot, 0);
	CHECK(img != NULL);
	if (img == NULL)
		return;
	CHECK_INT(img->width, 800);
	CHECK_INT(img->height, 600);
	/* WorkspaceBack of Window Maker in the empty corner */
	CHECK_INT(rgb(img, 790, 590), 0x505075);
	/*
	 * the window: cascaded at 32, 32 from the free space; the Clip in the top
	 * left corner, fixed to the left side, Auto Raise & Lower by default and
	 * without icons, keeps a tile free along that side only (dock.c:
	 * clip_insets), so 32 + 64 in x, 32 in y; its title bar starts there,
	 * black when focused; the soft look's shadow (WindowShadow) above it
	 */
	for (y = 0; y < 200 && titleTop < 0; y++) {
		if (shadowTop < 0 && rgb(img, 200, y) != 0x505075)
			shadowTop = y;
		if (rgb(img, 200, y) == 0x000000)
			titleTop = y;
	}
	CHECK_INT(titleTop, 32);
	CHECK(shadowTop >= 0 && shadowTop < titleTop);	/* the shadow over the title bar */
	for (y = titleTop; y < titleTop + 60; y++)
		if (rgb(img, 200, y) == 0x000000)
			title++;
	CHECK(title >= 18);	/* the title bar, 25 pixels by default, minus its relief */
	/* the close button at the left of the title bar (TitleBarStyle: a round
	 * one by default): not of the title's colour, in its first tile */
	for (x = 32 + 64; x < 32 + 64 + 30 && button < 0; x++)
		if (rgb(img, x, titleTop + 12) != 0x000000)
			button = x;
	CHECK(button >= 0);
	/* the gray resize bar under the window */
	for (y = 599; y > titleTop && resize < 0; y--)
		if (rgb(img, 200, y) == 0xaeaaae)
			resize = y;
	CHECK(resize > titleTop + 100);
	for (x = 0; x < 3; x++)
		CHECK(rgb(img, 200, resize - x) != 0x505075);
	RReleaseImage(img);
	unlink(shot);
}

/* the rows a window takes at x = 200 (its frame with it), on the screen of
 * a waymaker with these preferences (a folder for XDG_CONFIG_HOME): 0 if
 * none was seen */
static int windowRows(const char *config)
{
	pid_t pid;
	int status, y, top = -1, bottom = -1;
	RImage *img;

	snprintf(shot, sizeof(shot), "/tmp/waymaker-test-%ld.png", (long)getpid());
	unlink(shot);
	pid = fork();
	if (pid == 0) {
		setenv("XDG_CONFIG_HOME", config, 1);
		if (freopen("/dev/null", "w", stderr) == NULL)
			_exit(127);
		execl("./waymaker", "./waymaker", "--size", "800x600", "--screenshot", shot, "--screenshot-delay", "2000",
		      "-s", "../apps/wterm/wterm -geometry 50x10 -e sleep 10", (char *)NULL);
		_exit(127);
	}
	if (pid <= 0)
		return 0;
	waitpid(pid, &status, 0);
	img = RLoadImage(shot, 0);
	unlink(shot);
	if (img == NULL)
		return 0;
	for (y = 0; y < img->height; y++)
		if (rgb(img, 200, y) != 0x505075) {
			if (top < 0)
				top = y;
			bottom = y;
		}
	RReleaseImage(img);
	return top < 0 ? 0 : bottom - top + 1;
}

/* WMWindowAttributes: "*" without title bar, resize bar and sides takes
 * the frame away (the window alone, shorter by both bars) */
static void testWindowAttributes(void)
{
	char dir[] = "/tmp/waymaker-attr-XXXXXX", sub[300], file[340];
	int framed, bare;
	FILE *f;

	if (mkdtemp(dir) == NULL)
		return;
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	mkdir(sub, 0700);
	framed = windowRows(dir);
	snprintf(file, sizeof(file), "%s/WMWindowAttributes", sub);
	f = fopen(file, "w");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fputs("{ \"*\" = { NoTitlebar = YES; NoResizebar = YES; NoBorder = YES; }; }\n", f);
	fclose(f);
	bare = windowRows(dir);
	CHECK(framed > 0 && bare > 0);
	CHECK(bare < framed - 20);	/* the title bar and the resize bar gone */
	unlink(file);
	rmdir(sub);
	rmdir(dir);
}

int main(void)
{
	if (access("./waymaker", X_OK) != 0 || access("../apps/wterm/wterm", X_OK) != 0) {
		printf("tests/test_frames.c: waymaker or wterm not built, skipped\n");
		return 0;
	}
	/* the pictures of the backgrounds: not among the user's, nor in their place */
	setenv("XDG_CACHE_HOME", "/nonexistent", 1);
	RUN(testFramedWindow);
	RUN(testWindowAttributes);
	return testsDone();
}
