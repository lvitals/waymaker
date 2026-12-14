/*
 * test_frames.c -- the compositor off screen, read back from a screenshot
 *
 * Starts waymaker with the headless backend and a wterm inside, waits for
 * its --screenshot and checks what it shows: Window Maker's background,
 * the frame of the focused window (black title bar, the close button at
 * the left), the resize bar.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "../../libwings/tests/test.h"

#include <wraster.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
	int x, y, titleTop = -1, title = 0, resize = -1;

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
	 * black when focused
	 */
	for (y = 0; y < 200 && titleTop < 0; y++)
		if (rgb(img, 200, y) != 0x505075)
			titleTop = y;
	CHECK_INT(titleTop, 32);
	for (y = titleTop; y < titleTop + 60; y++)
		if (rgb(img, 200, y) == 0x000000)
			title++;
	CHECK(title >= 18);	/* the title bar, 25 pixels by default, minus its relief */
	/* the close button at the left: the NeXTSTEP gray square */
	CHECK_INT(rgb(img, 32 + 64 + 5, titleTop + 4), 0xaeaaae);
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

int main(void)
{
	if (access("./waymaker", X_OK) != 0 || access("../apps/wterm/wterm", X_OK) != 0) {
		printf("tests/test_frames.c: waymaker or wterm not built, skipped\n");
		return 0;
	}
	RUN(testFramedWindow);
	return testsDone();
}
