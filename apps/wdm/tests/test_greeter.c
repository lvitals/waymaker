/*
 * test_greeter.c -- the login screen drawn off screen by ./wdm-greeter
 *
 * Two people of a passwd file of the test, the list and then the password
 * asked of one (the demo's conversation), without a user list, a power
 * action asked, in a small screen: each picture made, of the window's size.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <wraster.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "test.h"

#define STATE "tests/state"
#define WINDOW_W 1024	/* wdm-greeter's window off screen */
#define WINDOW_H 720

static void writeFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void setUp(const char *settings)
{
	mkdir(STATE, 0755);
	writeFile(STATE "/passwd", "ana:x:1000:1000:Ana Souza:/home/ana:/bin/bash\n"
				   "bruno:x:1001:1001:Bruno Lima:/home/bruno:/bin/zsh\n"
				   "svc:x:999:999:Service:/:/usr/bin/nologin\n");
	writeFile(STATE "/WDM", settings);
	setenv("WDM_PASSWD", STATE "/passwd", 1);
	setenv("WDM_CONFIG", STATE "/WDM", 1);
	setenv("WDM_STATE", STATE, 1);
	setenv("WINGS_FONTS", "builtin", 1);
	setenv("XDG_CONFIG_HOME", STATE, 1);	/* no theme of the user's */
	setenv("XDG_DATA_DIRS", STATE, 1);	/* no sessions, no icons: the same picture everywhere */
}

/* the greeter run to a picture: True when it ended well and the picture is the window's */
static int drawn(const char *file, const char *user)
{
	char command[512];
	RImage *img;
	int ok;

	unlink(file);
	snprintf(command, sizeof(command), "./wdm-greeter -snapshot %s 1280x800 %s", file, user ? user : "");
	if (system(command) != 0)
		return 0;
	img = RLoadImage(file, 0);
	ok = img && img->width == WINDOW_W && img->height == WINDOW_H;
	if (img)
		RReleaseImage(img);
	return ok;
}

static void testList(void)
{
	setUp("{ BannerMessageEnable = YES; BannerMessageText = \"Authorized users only.\"; }");
	CHECK(drawn("tests/greeter-list.png", NULL));
}

static void testPassword(void)
{
	setUp("{ EnableFingerprintAuthentication = YES; }");
	CHECK(drawn("tests/greeter-password.png", "ana"));
}

static void testNoList(void)
{
	setUp("{ DisableUserList = YES; Clock24Hour = NO; ClockShowSeconds = YES; }");
	CHECK(drawn("tests/greeter-nolist.png", NULL));
}

/* Suspend asked: its question in the place of the login */
static void testPower(void)
{
	setUp("{ }");
	CHECK(drawn("tests/greeter-power.png", ":suspend"));
}

int main(void)
{
	RUN(testList);
	RUN(testPassword);
	RUN(testNoList);
	RUN(testPower);
	unlink(STATE "/passwd");
	unlink(STATE "/WDM");
	return testsDone();
}
