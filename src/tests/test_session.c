/*
 * test_session.c -- the compositor driven by --script, with wterm windows
 *
 * Alt+Tab chooses the window used before (letting Alt go activates it,
 * Escape changes nothing), Mod+drag moves a window, and a window that
 * asked to be maximized before mapping opens on the output, not cascaded;
 * the root menu (right button on the workspace) starts a terminal, the
 * dock starts its application once and then brings its window forward,
 * maximized windows leave the dock's column free; the window menu shades,
 * keeps on top and miniaturizes, the window list brings a window back;
 * windows dragged to the edges and corners snap to halves and quarters;
 * autostart and exitscript run, the pointer protocols are offered, and
 * WindowPlacement center and random place new windows; fullscreen fills
 * the monitor of the window and goes under the window chosen with Alt+Tab,
 * and the primary monitor takes the Dock.
 *
 * The tests run side by side, each in a compositor of its own: TEST_JOBS
 * at once (twice the processors, at most 8, by default; 1: one after the
 * other, in the order of allTests). A script goes on once the window it
 * started is shown (waitwindow), not after a fixed time.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#define __BSD_VISIBLE 1	/* _SC_NPROCESSORS_ONLN: the BSDs hide it from POSIX programs */
#include "../../libwings/tests/test.h"

/* RUN with the name given (from a table) */
#define RUN_AS(fn, name) \
	do { \
		currentTest = (name); \
		currentFailed = 0; \
		testsRun++; \
		(fn)(); \
		if (currentFailed) \
			testsFailed++; \
	} while (0)

#include <wraster.h>

#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_LINES 64

static char out[MAX_LINES][512];
static int lines;

/* the configuration directory of the runs: none, the defaults (a test may give one) */
/*
 * The configuration of the runs: the defaults, but the Workspaces Dock over
 * the windows, its corner not kept free of them (the places below are
 * counted from the corner of the screen). Read only: nothing is kept from
 * one run to the next.
 */
static char plainHome[128];
static const char *configHome = plainHome;
/* more arguments of the runs (--outputs 2) */
static const char *extraArgs = "";

/* a directory and all it holds (the runtime directory: the session bus, the compositor's files) */
static void removeTree(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;

	while (d && (e = readdir(d)) != NULL) {
		char sub[512];
		struct stat st;

		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
		if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode))
			removeTree(sub);
		else
			unlink(sub);
	}
	if (d)
		closedir(d);
	rmdir(path);
}

/* runs a script; its "windows" lines in out[] */
static int run(const char *script)
{
	char path[256], rt[256], cmd[1400];
	FILE *fp;
	int status;

	snprintf(path, sizeof(path), "/tmp/waymaker-test-%ld.wm", (long)getpid());
	snprintf(rt, sizeof(rt), "/tmp/waymaker-test-%ld", (long)getpid());
	mkdir(rt, 0700);
	fp = fopen(path, "w");
	if (fp == NULL)
		return -1;
	fputs(script, fp);
	fclose(fp);
	/* the default settings, English and a runtime directory of our own: nothing of the user's session */
	snprintf(cmd, sizeof(cmd),
		 "LC_ALL=C PATH=../apps/wterm:$PATH XDG_CONFIG_HOME=%s XDG_STATE_HOME=%s XDG_CACHE_HOME=%s XDG_RUNTIME_DIR=%s ./waymaker --size 1024x700 %s --script %s 2>/dev/null",
		 configHome, configHome, configHome, rt, extraArgs, path);
	fp = popen(cmd, "r");
	lines = 0;
	while (fp && lines < MAX_LINES && fgets(out[lines], sizeof(out[0]), fp))
		if (strncmp(out[lines], "window ", 7) == 0 || strncmp(out[lines], "windows ", 8) == 0 ||
		    strncmp(out[lines], "---", 3) == 0)
			lines++;
	status = fp ? pclose(fp) : -1;
	unlink(path);
	removeTree(rt);
	return status;
}

/* the line of the n-th "windows" listing whose stacking index is i */
static const char *window_line(int listing, int i)
{
	int l, seen = 0;
	char want[32];

	snprintf(want, sizeof(want), "window %d ", i);
	for (l = 0; l < lines; l++) {
		if (strncmp(out[l], "---", 3) == 0) {
			seen++;
			continue;
		}
		if (seen == listing && strncmp(out[l], want, strlen(want)) == 0)
			return out[l];
	}
	return "";
}

static int field(const char *line, const char *name)
{
	const char *p = strstr(line, name);

	return p ? atoi(p + strlen(name)) : -1;
}

static void makePlainHome(void)
{
	char dir[200], file[256];
	FILE *fp;

	snprintf(plainHome, sizeof(plainHome), "/tmp/waymaker-test-home-%ld", (long)getpid());
	snprintf(dir, sizeof(dir), "%s/waymaker", plainHome);
	snprintf(file, sizeof(file), "%s/Waymaker", dir);
	mkdir(plainHome, 0700);
	mkdir(dir, 0700);
	fp = fopen(file, "w");
	if (fp) {
		fputs("{ ClipBehaviors = (FloatOnTop); }\n", fp);
		fclose(fp);
	}
	chmod(file, 0400);
	chmod(dir, 0500);
}

static void removePlainHome(void)
{
	char dir[200], file[256];

	snprintf(dir, sizeof(dir), "%s/waymaker", plainHome);
	snprintf(file, sizeof(file), "%s/Waymaker", dir);
	chmod(dir, 0700);
	unlink(file);
	removeTree(plainHome);	/* with what the compositor wrote there */
}

#define TWO_TERMINALS \
	"spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\n" \
	"waitwindow\n" \
	"spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\n" \
	"waitwindow\n" \
	"echo ---\n" \
	"windows\n"

/* what a file holds, its first line (the end of line cut); "" when none */
static const char *fileText(const char *path)
{
	static char buf[256];
	FILE *fp = fopen(path, "r");

	buf[0] = 0;
	if (fp) {
		if (fgets(buf, sizeof(buf), fp) == NULL)
			buf[0] = 0;
		fclose(fp);
	}
	buf[strcspn(buf, "\n")] = 0;
	return buf;
}

/*
 * An input method (tests/imclient) writes into the terminal's text field:
 * the bytes of "日本" reach the program. With the keyboard grabbed the key
 * goes to it, not to the program. A second one is told it is unavailable.
 */
static void testInputMethod(void)
{
	char script[2048], got[64], ims[64];

	snprintf(got, sizeof(got), "/tmp/waymaker-test-im-%ld", (long)getpid());
	snprintf(ims, sizeof(ims), "/tmp/waymaker-test-ims-%ld", (long)getpid());
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -e sh -c 'stty raw -echo; head -c 6 | od -An -tx1 | tr -d \" \\n\" > %s'\n"
		 "wait 1500\n"
		 "spawn ./tests/imclient '\xe6\x97\xa5\xe6\x9c\xac' > %s\n"
		 "wait 300\n"
		 "spawn ./tests/imclient x >> %s\n"
		 "wait 1500\n", got, ims, ims);
	CHECK_INT(run(script), 0);
	CHECK_STR(fileText(got), "e697a5e69cac");
	{
		FILE *fp = fopen(ims, "r");
		char a[32] = "", b[32] = "";

		if (fp) {
			if (fgets(a, sizeof(a), fp) == NULL || fgets(b, sizeof(b), fp) == NULL)
				b[0] = 0;
			fclose(fp);
		}
		CHECK_STR(a, "written\n");
		CHECK_STR(b, "unavailable\n");
	}
	unlink(got);
	unlink(ims);
	/* the keyboard grabbed: the key typed is the input method's, only its text reaches the program */
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -e sh -c 'stty raw -echo; head -c 6 | od -An -tx1 | tr -d \" \\n\" > %s'\n"
		 "wait 1500\n"
		 "spawn ./tests/imclient '\xe6\x97\xa5\xe6\x9c\xac' grab > %s\n"
		 "wait 500\n"
		 "key a\n"
		 "wait 1000\n", got, ims);
	CHECK_INT(run(script), 0);
	CHECK_STR(fileText(got), "e697a5e69cac");
	unlink(got);
	unlink(ims);
}

static void testAltTab(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "keydown Alt_L\nkey Tab\nwait 100\nkeyup Alt_L\nwait 200\necho ---\nwindows\n"
		      "keydown Alt_L\nkey Tab\nkey Escape\nkeyup Alt_L\nwait 200\necho ---\nwindows\n"), 0);
	/* before: the second terminal (6 rows) in front and focused */
	CHECK(strstr(window_line(1, 0), "focused") != NULL);
	{
		int frontW = field(window_line(1, 0), " w="), backW = field(window_line(1, 1), " w=");

		CHECK(frontW > 0 && backW > frontW);
		/* Alt+Tab: the first one comes forward with the focus */
		CHECK_INT(field(window_line(2, 0), " w="), backW);
		CHECK(strstr(window_line(2, 0), "focused") != NULL);
		/* Alt+Tab then Escape: no change */
		CHECK_INT(field(window_line(3, 0), " w="), backW);
		CHECK(strstr(window_line(3, 0), "focused") != NULL);
	}
}

static void testModDrag(void)
{
	/* Mod is Alt when ModifierKey is not set: Alt+button 1 drags from inside the window */
	CHECK_INT(run(TWO_TERMINALS
		      "move 150 150\nkeydown Alt_L\npress\nmove 200 170\nmove 350 260\nrelease\nkeyup Alt_L\n"
		      "wait 100\necho ---\nwindows\n"), 0);
	{
		int x0 = field(window_line(1, 0), " x="), y0 = field(window_line(1, 0), " y=");

		CHECK(x0 >= 0 && y0 >= 0);
		CHECK_INT(field(window_line(2, 0), " x="), x0 + 200);
		CHECK_INT(field(window_line(2, 0), " y="), y0 + 110);
	}
}

static void testRootMenu(void)
{
	/* the menu opens under the pointer, its title at 290: Applications, Terminal */
	CHECK_INT(run("move 400 300\nclick right\nwait 200\nmove 440 340\nwait 100\nclick\nwait 1200\necho ---\nwindows\n"), 0);
	CHECK(strstr(window_line(1, 0), "app_id=wterm") != NULL);
}

/*
 * The window menu (right button on the title): Shade, then Options > Keep
 * on Top, then Miniaturize; the window list (middle button on the
 * workspace) brings the miniaturized window back, unshaded and focused.
 * The front terminal's title is at y 56..80, its menu under it: 23 pixels
 * an entry (15 pixel fonts) (Maximize, Miniaturize, Shade, ..., Options the 11th).
 */
static void testWindowMenuAndList(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "move 150 68\nclick right\nwait 200\nmove 140 137\nwait 100\nclick\nwait 400\necho ---\nwindows\n"
		      "move 150 68\nclick right\nwait 200\nmove 140 321\nwait 300\nmove 300 321\nwait 300\nclick\nwait 400\n"
		      "echo ---\nwindows\n"
		      "move 150 68\nclick right\nwait 200\nmove 140 114\nwait 100\nclick\nwait 400\necho ---\nwindows\n"
		      "move 600 400\nclick middle\nwait 300\nmove 600 442\nwait 100\nclick\nwait 400\necho ---\nwindows\n"), 0);
	CHECK(strstr(window_line(2, 0), " shaded") != NULL);
	CHECK(strstr(window_line(3, 0), " ontop") != NULL);
	CHECK(strstr(window_line(4, 1), " minimized") != NULL);
	CHECK(strstr(window_line(5, 0), " focused") != NULL);
	CHECK(strstr(window_line(5, 0), " minimized") == NULL);
	CHECK(strstr(window_line(5, 0), " shaded") == NULL);
	CHECK(strstr(window_line(5, 0), " ontop") != NULL);
}

static void testDock(void)
{
	/* the fifth tile of the dock (after WPrefs, wmfiles and wmedit), at the right edge: the terminal (not running: started) */
	CHECK_INT(run("move 992 288\nclick\nwait 1200\necho ---\nwindows\nclick\nwait 500\necho ---\nwindows\n"
		      "move 200 44\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n"), 0);
	CHECK(strstr(window_line(1, 0), "app_id=wterm") != NULL);
	/* running: a click brings it forward, no second terminal */
	CHECK(strstr(window_line(2, 0), "app_id=wterm") != NULL);
	CHECK(strstr(window_line(2, 1), "window") == NULL);
	/* maximized by a double click on its title: the dock column stays free */
	CHECK(strstr(window_line(3, 0), "maximized") != NULL);
	CHECK_INT(field(window_line(3, 0), " w="), 1024 - 64);
}

static void usePrefs(const char *text);
static void endPrefs(void);
static void read_text(const char *file, char *text, size_t size);

/*
 * DockWheelCyclesWindows: two terminals, the wheel over the terminal's tile
 * brings the one at the back forward, the other way the front one back; a
 * high resolution wheel goes a window only after a whole notch. Off (the
 * default): the wheel there changes nothing.
 */
static void testDockWheel(void)
{
	static const char *script = "spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		"spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		"move 992 288\nwait 100\nwheel 1\nwait 300\necho ---\nwindows\n"
		"wheel -1\nwait 300\necho ---\nwindows\n"
		"wheel 0.25\nwheel 0.25\nwheel 0.25\nwait 300\necho ---\nwindows\n"
		"wheel 0.25\nwait 300\necho ---\nwindows\n"
		"wheel 1\nwait 50\nwheel 1\nwait 300\necho ---\nwindows\n";
	int w0, w1;

	usePrefs("{ ClipBehaviors = (FloatOnTop); DockWheelCyclesWindows = YES; }\n");
	CHECK_INT(run(script), 0);
	endPrefs();
	w0 = field(window_line(1, 0), " w=");
	w1 = field(window_line(2, 0), " w=");
	CHECK(w0 > 0);
	CHECK(w1 > 0 && w1 != w0);	/* the other one in front */
	CHECK(strstr(window_line(2, 0), "focused") != NULL);
	CHECK_INT(field(window_line(3, 0), " w="), w0);	/* and back */
	CHECK_INT(field(window_line(4, 0), " w="), w0);	/* three quarters of a notch: nothing yet */
	CHECK_INT(field(window_line(5, 0), " w="), w1);	/* the whole notch */
	CHECK_INT(field(window_line(6, 0), " w="), w1);	/* two notches of two windows: around to the same */
	CHECK_INT(run(script), 0);
	CHECK_INT(field(window_line(2, 0), " w="), field(window_line(1, 0), " w="));
}

/*
 * The first turn over the tile in parts (a high resolution wheel, the
 * fingers on a touchpad): a window once they make a notch, not before.
 */
static void testDockWheelParts(void)
{
	int w0;

	usePrefs("{ ClipBehaviors = (FloatOnTop); DockWheelCyclesWindows = YES; }\n");
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "move 992 288\nwait 100\nwheel 0.5\nwait 300\necho ---\nwindows\n"
		      "wheel 0.5\nwait 300\necho ---\nwindows\n"
		      "swipe 30\nwait 300\necho ---\nwindows\nswipe 30\nwait 300\necho ---\nwindows\n"), 0);
	endPrefs();
	w0 = field(window_line(1, 0), " w=");
	CHECK(w0 > 0);
	CHECK_INT(field(window_line(2, 0), " w="), w0);	/* half a notch: nothing yet */
	CHECK(field(window_line(3, 0), " w=") != w0);	/* the whole notch */
	CHECK(field(window_line(4, 0), " w=") != w0);	/* fingers, not far enough */
	CHECK_INT(field(window_line(5, 0), " w="), w0);	/* far enough: back */
}

/*
 * Three terminals on two workspaces: each notch the next one, wherever it
 * is (its workspace shown), all three in turn and around, the other way
 * back the same way.
 */
static void testDockWheelWorkspaces(void)
{
	int i, w[7], ws[7];

	usePrefs("{ ClipBehaviors = (FloatOnTop); DockWheelCyclesWindows = YES; }\n");
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "keydown Alt_L\nkey 2\nkeyup Alt_L\nwait 100\n"
		      "spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\n"
		      "spawn ../apps/wterm/wterm -geometry 50x10 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "move 992 288\nwait 100\n"
		      "wheel 1\nwait 400\necho ---\nwindows\nwheel 1\nwait 400\necho ---\nwindows\n"
		      "wheel 1\nwait 400\necho ---\nwindows\n"
		      "wheel -1\nwait 400\necho ---\nwindows\nwheel -1\nwait 400\necho ---\nwindows\n"
		      "wheel -1\nwait 400\necho ---\nwindows\n"), 0);
	endPrefs();
	for (i = 0; i < 7; i++) {
		const char *focused = "";
		int k;

		/* the focused one of each listing */
		for (k = 0; k < 4; k++)
			if (strstr(window_line(i + 1, k), "focused")) {
				focused = window_line(i + 1, k);
				break;
			}
		w[i] = field(focused, " w=");
		ws[i] = field(focused, " ws=");
	}
	CHECK(w[0] > 0 && w[1] > 0 && w[2] > 0);
	CHECK(w[1] != w[0] && w[2] != w[0] && w[2] != w[1]);	/* each notch another one */
	CHECK_INT(w[3], w[0]);	/* around */
	CHECK(ws[1] == 0 || ws[2] == 0);	/* one of them on the first workspace */
	CHECK_INT(w[4], w[2]);	/* back the same way */
	CHECK_INT(w[5], w[1]);
	CHECK_INT(w[6], w[0]);
}

/*
 * A finger that slides off a docked icon before it was held (DockTouchHoldDelay,
 * 250 ms) neither moves it nor starts it; a tap starts it.
 */
static void testDockTouch(void)
{
	CHECK_INT(run("touchdown 0 992 288\nwait 40\ntouchmove 0 992 332\nwait 40\ntouchmove 0 992 372\nwait 40\ntouchup 0\n"
		      "wait 1200\necho ---\nwindows\n"
		      "tap 992 288\nwait 1200\necho ---\nwindows\n"), 0);
	CHECK(strstr(window_line(1, 0), "app_id=wterm") == NULL);
	CHECK(strstr(window_line(2, 0), "app_id=wterm") != NULL);
}

/*
 * Workspaces: Mod+2 makes the second one and shows only its windows, Mod+1
 * comes back; Mod+Shift+2 sends the focused window there. Kill asks
 * first: Escape keeps the window, Return kills it. Resize/Move from the
 * window menu moves the window with the arrows (the menu at its 15 pixel fonts).
 */
static void testWorkspacesAndKill(void)
{
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "keydown Alt_L\nkey 2\nkeyup Alt_L\nwait 100\n"
		      "spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "keydown Alt_L\nkey 1\nkeyup Alt_L\nwait 100\n"
		      "keydown Alt_L\nkeydown Shift_L\nkey 2\nkeyup Shift_L\nkeyup Alt_L\nwait 100\necho ---\nwindows\n"
		      "keydown Alt_L\nkey 2\nkeyup Alt_L\nwait 100\n"
		      "move 150 44\nclick right\nwait 200\nmove 140 367\nwait 100\nclick\nwait 500\nkey Escape\nwait 300\n"
		      "echo ---\nwindows\n"
		      "move 150 44\nclick right\nwait 200\nmove 140 206\nwait 100\nclick\nwait 300\n"
		      "key Right\nkey Right\nkey Down\nkey Return\nwait 100\necho ---\nwindows\n"
		      "move 150 44\nclick right\nwait 200\nmove 140 367\nwait 100\nclick\nwait 500\nkey Return\nwait 500\n"
		      "echo ---\nwindows\n"), 0);
	/* on the second workspace, the first window waits on the first */
	CHECK(strstr(window_line(1, 0), " ws=1") != NULL);
	CHECK(strstr(window_line(1, 1), " ws=0") != NULL);
	/* the first window sent to the second workspace */
	CHECK(strstr(window_line(2, 0), " ws=1") != NULL);
	CHECK(strstr(window_line(2, 1), " ws=1") != NULL);
	/* Kill, then Escape: both still there */
	CHECK(strstr(window_line(3, 1), "window 1") != NULL);
	{
		int x0 = field(window_line(3, 0), " x="), y0 = field(window_line(3, 0), " y=");

		CHECK_INT(field(window_line(4, 0), " x="), x0 + 20);
		CHECK_INT(field(window_line(4, 0), " y="), y0 + 10);
	}
	/* Kill, then Return: one left */
	CHECK(strstr(window_line(5, 1), "window") == NULL);
	CHECK(strstr(window_line(5, 0), "window 0") != NULL);
}

/*
 * A window dragged by its title bar to the left edge takes the left half
 * (the dock's column left free), dragged away it gets its size back; to a
 * corner a quarter, to the top edge maximized, and a maximized window
 * dragged down is restored under the pointer.
 */
static void testSnap(void)
{
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      /* 1: the left half */
		      "move 250 42\npress\nmove 200 100\nmove 0 350\nwait 300\nrelease\nwait 300\necho ---\nwindows\n"
		      /* 2: out of it */
		      "move 200 10\npress\nmove 300 200\nmove 400 300\nrelease\nwait 300\necho ---\nwindows\n"
		      /* 3: the top left quarter */
		      "move 450 300\npress\nmove 300 150\nmove 0 20\nwait 300\nrelease\nwait 300\necho ---\nwindows\n"
		      /* 4: the bottom right quarter */
		      "move 200 10\npress\nmove 500 400\nmove 1023 699\nwait 300\nrelease\nwait 300\necho ---\nwindows\n"
		      /* 5: the top edge */
		      "move 700 360\npress\nmove 600 200\nmove 500 0\nwait 300\nrelease\nwait 300\necho ---\nwindows\n"
		      /* 6: dragged down */
		      "move 500 10\npress\nmove 500 20\nmove 520 300\nrelease\nwait 300\necho ---\nwindows\n"), 0);
	{
		int w0 = field(window_line(1, 0), " w="), h0 = field(window_line(1, 0), " h=");

		CHECK(w0 > 0 && w0 < 480);
		CHECK_INT(field(window_line(2, 0), " fx="), 0);
		CHECK_INT(field(window_line(2, 0), " y="), 0);
		CHECK_INT(field(window_line(2, 0), " fw="), 478);	/* half of 960, less half of the gap */
		CHECK(field(window_line(2, 0), " h=") > 600);
		CHECK_INT(field(window_line(3, 0), " w="), w0);
		CHECK_INT(field(window_line(3, 0), " h="), h0);
		CHECK_INT(field(window_line(4, 0), " fx="), 0);
		CHECK_INT(field(window_line(4, 0), " y="), 0);
		CHECK_INT(field(window_line(4, 0), " fw="), 478);
		CHECK(field(window_line(4, 0), " h=") < 350);
		CHECK_INT(field(window_line(5, 0), " fx="), 482);
		CHECK_INT(field(window_line(5, 0), " y="), 352);
		CHECK_INT(field(window_line(5, 0), " fw="), 478);
		CHECK(strstr(window_line(6, 0), "maximized") != NULL);
		CHECK(strstr(window_line(7, 0), "maximized") == NULL);
		CHECK_INT(field(window_line(7, 0), " w="), w0);
		/* under the pointer, held where it was in the title bar */
		CHECK_INT(field(window_line(7, 0), " y="), 290);
	}
}

/* two terminals snapped to the halves: a gap between them shows the workspace */
static void testSnapGap(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "move 250 66\npress\nmove 600 200\nmove 1023 350\nwait 300\nrelease\nwait 300\n"
		      "move 300 42\npress\nmove 200 200\nmove 0 350\nwait 300\nrelease\nwait 300\n"
		      "echo ---\nwindows\n"), 0);
	{
		const char *left = window_line(2, 0), *right = window_line(2, 1);

		CHECK_INT(field(left, " fx="), 0);
		CHECK_INT(field(right, " fx=") - (field(left, " fx=") + field(left, " fw=")), 4);
		CHECK_INT(field(right, " fx=") + field(right, " fw="), 960);	/* to the dock's column */
	}
}

/*
 * Two monitors side by side: a window dragged against the edge between them
 * stops there and snaps to the right half of the left one; pushed on, it
 * goes over to the next monitor, not snapped.
 */
static void testSnapBetweenMonitors(void)
{
	extraArgs = "--outputs 2";
	CHECK_INT(run(TWO_TERMINALS
		      "move 250 66\npress\nmove 600 200\nmove 1000 300\nrmove 60 0\nwait 300\nrelease\nwait 300\n"
		      "echo ---\nwindows\n"
		      "move 800 12\npress\nmove 800 200\nmove 1000 300\nrmove 300 0\nwait 300\n"
		      "release\nwait 300\necho ---\nwindows\n"), 0);
	extraArgs = "";
	{
		const char *half = window_line(2, 0), *moved = window_line(3, 0);

		CHECK(strstr(half, "app_id=wterm") != NULL);
		/* the right half of the left monitor, to the dock's column (at the edge between them) */
		CHECK_INT(field(half, " fx=") + field(half, " fw="), 960);
		CHECK_INT(field(half, " y="), 0);
		CHECK(field(half, " h=") > 600);
		/* pushed through: on the right monitor, as it was dragged */
		CHECK(field(moved, " x=") > 1024);
		CHECK(field(moved, " h=") < 300);	/* its size back */
	}
}

/*
 * The Workspaces Dock on another monitor than the Dock (ClipMonitor): an
 * icon dragged from the Dock beside it sticks to it there. Its cells were
 * once checked against the Dock's monitor, so none was free.
 * Off screen, HEADLESS-1 is the right one.
 */
static void writeScript(const char *path, const char *text);

static void testClipOnOtherMonitor(void)
{
	char dir[256], sub[300], prefs[320], state[320], text[4096];
	size_t n = 0;
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-clip-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(state, sizeof(state), "%s/WMState", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); ClipMonitor = \"HEADLESS-1\"; }\n");
	configHome = dir;
	extraArgs = "--outputs 2";
	/* the third tile of the Dock (right edge of the left monitor) to below the Clip
	 * (top left corner of the right monitor) */
	CHECK_INT(run("wait 500\nmove 992 160\npress\nmove 900 200\nmove 1100 120\nmove 1056 96\nwait 300\n"
		      "release\nwait 500\n"), 0);
	configHome = plainHome;
	extraArgs = "";
	text[0] = 0;
	if ((f = fopen(state, "r")) != NULL) {
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
	}
	text[n] = 0;
	{
		const char *clip = strstr(text, "Clip = {");

		CHECK(clip != NULL);
		CHECK(clip && strstr(clip, "Position = \"0,1\"") != NULL);
	}
	unlink(prefs);
	unlink(state);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * Fullscreen fills the monitor the window is on, not the first one: a
 * terminal dragged to the right monitor goes fullscreen there (window menu).
 */
static void testFullscreenOnItsMonitor(void)
{
	extraArgs = "--outputs 2";
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "move 200 40\npress\nmove 600 200\nmove 1300 200\nrmove 10 0\nwait 300\nrelease\nwait 300\n"
		      "echo ---\nwindows\n"
		      "move 1300 200\nclick right\nwait 200\nmove 1290 292\nwait 100\nclick\nwait 400\n"
		      "echo ---\nwindows\n"), 0);
	extraArgs = "";
	CHECK(field(window_line(1, 0), " x=") > 1024);
	CHECK(strstr(window_line(2, 0), " fullscreen") != NULL);
	CHECK_INT(field(window_line(2, 0), " x="), 1024);
	CHECK_INT(field(window_line(2, 0), " w="), 1024);
}

/*
 * A fullscreen window left with Alt+Tab goes under the window chosen: a
 * click on that one keeps the focus there. Back with Alt+Tab, it is over
 * everything again: the same click goes to it.
 */
static void testFullscreenAltTab(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "move 420 40\nclick right\nwait 200\nmove 410 132\nwait 100\nclick\nwait 400\n"
		      "echo ---\nwindows\n"
		      "keydown Alt_L\nkey Tab\nwait 100\nkeyup Alt_L\nwait 300\nmove 257 120\nclick\nwait 200\n"
		      "echo ---\nwindows\n"
		      "keydown Alt_L\nkey Tab\nwait 100\nkeyup Alt_L\nwait 300\nmove 257 120\nclick\nwait 200\n"
		      "echo ---\nwindows\n"), 0);
	/* the first terminal fullscreen, from the top left corner */
	CHECK(strstr(window_line(2, 0), " fullscreen") != NULL);
	CHECK_INT(field(window_line(2, 0), " y="), 0);
	CHECK_INT(field(window_line(2, 0), " h="), 700);
	/* Alt+Tab: the other terminal, in front of it */
	CHECK(strstr(window_line(3, 0), " fullscreen") == NULL);
	CHECK(strstr(window_line(3, 0), " focused") != NULL);
	/* Alt+Tab back: fullscreen over it */
	CHECK(strstr(window_line(4, 0), " fullscreen") != NULL);
	CHECK(strstr(window_line(4, 0), " focused") != NULL);
}

/* the middle of the Workspaces Dock's tile (at the top left corner) in two screenshots: the same */
static int sameClip(const char *one, const char *other)
{
	RImage *a = RLoadImage(one, 0), *b = RLoadImage(other, 0);
	int x, y, same = a != NULL && b != NULL;

	for (y = 8; same && y < 56; y++)
		for (x = 8; same && x < 56; x++) {
			RColor p, q;

			same = RGetPixel(a, x, y, &p) && RGetPixel(b, x, y, &q) &&
				p.red == q.red && p.green == q.green && p.blue == q.blue;
		}
	if (a)
		RReleaseImage(a);
	if (b)
		RReleaseImage(b);
	return same;
}

/*
 * The Workspaces Dock raised and lowered under the pointer (AutoRaiseLower):
 * under a fullscreen window in use, and seen again once that window is left
 * for another, though it still fills the screen behind it.
 */
static void testFullscreenLeftClip(void)
{
	char script[2048], shot[3][64];
	int i;

	for (i = 0; i < 3; i++)
		snprintf(shot[i], sizeof(shot[i]), "/tmp/waymaker-test-clip%d-%ld.png", i, (long)getpid());
	usePrefs("{ ClipBehaviors = (AutoRaiseLower); DbClickFullScreen = YES; }\n");
	snprintf(script, sizeof(script), TWO_TERMINALS
		 "move 600 600\nwait 300\nscreenshot %s\n"
		 "move 200 68\nclick\nwait 60\nclick\nwait 500\nscreenshot %s\necho ---\nwindows\n"
		 "keydown Alt_L\nkey Tab\nwait 100\nkeyup Alt_L\nwait 500\nscreenshot %s\necho ---\nwindows\n",
		 shot[0], shot[1], shot[2]);
	CHECK_INT(run(script), 0);
	endPrefs();
	CHECK(strstr(window_line(2, 0), " fullscreen") != NULL);
	CHECK(!sameClip(shot[0], shot[1]));
	CHECK(strstr(window_line(3, 0), " fullscreen") == NULL);
	CHECK(strstr(window_line(3, 1), " fullscreen") != NULL);
	CHECK(sameClip(shot[0], shot[2]));
	for (i = 0; i < 3; i++)
		unlink(shot[i]);
}

/*
 * The primary monitor (Displays: Primary = YES) takes the Dock: maximized
 * on the other one, a window has the whole width. Off screen, HEADLESS-1
 * is the right one.
 */
static void testPrimaryMonitor(void)
{
	char dir[256], sub[300], prefs[320];

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-primary-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { Primary = YES; }; }; }\n");
	configHome = dir;
	extraArgs = "--outputs 2";
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "move 200 44\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n"), 0);
	configHome = plainHome;
	extraArgs = "";
	CHECK(strstr(window_line(1, 0), "maximized") != NULL);
	CHECK_INT(field(window_line(1, 0), " x="), 0);
	CHECK_INT(field(window_line(1, 0), " w="), 1024);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * A fullscreen window slow to draw (the login screen, a new background):
 * the monitor changes after it was told its size and before it is shown.
 * It fills the monitor as it is now.
 */
static void testFullscreenSlowToDraw(void)
{
	char dir[256], sub[300], prefs[320], script[1024];

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-slow-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); }\n");
	configHome = dir;
	snprintf(script, sizeof(script),
		 "spawn ./tests/sessionclient -x 1 -f 2000\nwait 700\n"
		 "spawn echo '{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { Scale = 2; }; }; }' > %s\n"
		 "wait 2500\necho ---\nwindows\n", prefs);
	CHECK_INT(run(script), 0);
	configHome = plainHome;
	CHECK(strstr(window_line(1, 0), " fullscreen") != NULL);
	CHECK_INT(field(window_line(1, 0), " w="), 512);
	CHECK_INT(field(window_line(1, 0), " h="), 350);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * A fullscreen window opened while the monitors wait for their background
 * (the login screen; here a picture that never ends to be read, a FIFO,
 * until it is let go): told the size its monitor will have at once, and
 * never another.
 */
static void testFullscreenBeforeMonitors(void)
{
	char dir[256], sub[300], prefs[320], fifo[320], sizes[320], text[512], script[1600];
	const char *p;
	int n = 0;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-early-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(fifo, sizeof(fifo), "%s/back.png", dir);
	snprintf(sizes, sizeof(sizes), "%s/sizes", dir);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	CHECK_INT(mkfifo(fifo, 0600), 0);
	snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); WorkspaceBack = (fpixmap, \"%s\", black); }\n", fifo);
	writeScript(prefs, text);
	configHome = dir;
	setenv("WAYMAKER_TEST_HOLD", "1", 1);
	snprintf(script, sizeof(script),
		 "spawn ./tests/sessionclient -x 1 -f 0 > %s\nwait 1000\n"
		 "spawn for i in 1 2 3 4 5 6; do timeout 0.2 sh -c ': > %s'; done\n"
		 "wait 2000\necho ---\nwindows\n", sizes, fifo);
	CHECK_INT(run(script), 0);
	unsetenv("WAYMAKER_TEST_HOLD");
	configHome = plainHome;
	read_text(sizes, text, sizeof(text));
	CHECK(strncmp(text, "size 1024x700\n", 14) == 0);
	for (p = text; (p = strstr(p, "size ")) != NULL; p++, n++)
		CHECK(strncmp(p, "size 1024x700\n", 14) == 0);
	CHECK(n >= 2);	/* told again once the monitor is on */
	CHECK_INT(field(window_line(1, 0), " w="), 1024);
	CHECK_INT(field(window_line(1, 0), " h="), 700);
	unlink(fifo);
	unlink(sizes);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* the color at the middle of a screenshot, -1 without one */
static long middle(const char *file)
{
	RImage *img = RLoadImage(file, 0);
	RColor c;
	long rgb = -1;

	if (img && RGetPixel(img, img->width / 2, img->height / 2, &c))
		rgb = (long)c.red << 16 | (long)c.green << 8 | c.blue;
	if (img)
		RReleaseImage(img);
	return rgb;
}

/*
 * The monitors come on with their background whole: the second one too,
 * though the first is known before it, and with the picture in the cache
 * already (the login after the first) as without. The picture of a monitor
 * not here this time stays in the cache.
 */
static void testBackgroundAtStart(void)
{
	char dir[200], sub[240], prefs[300], picture[300], shot[2][300], text[900], script[900];
	int i;
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-back-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(picture, sizeof(picture), "%s/red.ppm", dir);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	f = fopen(picture, "wb");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fputs("P6\n64 64\n255\n", f);
	for (i = 0; i < 64 * 64; i++)
		fwrite("\xff\0\0", 1, 3, f);
	fclose(f);
	snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); WorkspaceBack = (fpixmap, \"%s\", \"#0000ff\"); Displays = { "
		 "\"HEADLESS-1\" = { X = 1024; Y = 0; }; \"HEADLESS-2\" = { X = 0; Y = 0; Primary = YES; }; }; }\n", picture);
	writeScript(prefs, text);
	for (i = 0; i < 2; i++)
		snprintf(shot[i], sizeof(shot[i]), "%s/shot%d.png", dir, i + 1);
	configHome = dir;
	setenv("WAYMAKER_TEST_HOLD", "lit", 1);	/* on already, as after the login screen */
	/* made now, then read from the cache: looked at as soon as they are on */
	extraArgs = "--outputs 2";
	CHECK_INT(run("wait 1500\n"), 0);
	snprintf(script, sizeof(script), "screenshot %s 1\nscreenshot %s 2\n", shot[0], shot[1]);
	CHECK_INT(run(script), 0);
	for (i = 0; i < 2; i++)
		CHECK_INT(middle(shot[i]), 0xff0000);
	unsetenv("WAYMAKER_TEST_HOLD");
	extraArgs = "";
	configHome = plainHome;
	removeTree(dir);
}

/*
 * A monitor Displays turns off, off already when the session starts (the
 * monitors held until their background is made): not in the layout, a
 * window goes to the other one though the pointer is sent there.
 */
static void testMonitorOffAtStart(void)
{
	char dir[256], sub[300], prefs[320];

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-off-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { Enabled = NO; X = 1024; Y = 0; }; "
		    "\"HEADLESS-2\" = { Enabled = YES; Primary = YES; X = 0; Y = 0; }; }; }\n");
	configHome = dir;
	extraArgs = "--outputs 2";
	setenv("WAYMAKER_TEST_HOLD", "1", 1);
	CHECK_INT(run("wait 500\nmove 1500 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "echo ---\nwindows\n"), 0);
	unsetenv("WAYMAKER_TEST_HOLD");
	configHome = plainHome;
	extraArgs = "";
	CHECK(field(window_line(1, 0), " x=") >= 0);
	CHECK(field(window_line(1, 0), " x=") + field(window_line(1, 0), " w=") <= 1024);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* the preferences of a run of its own directory: prefs its path, home the directory */
static void prefsHome(const char *name, char *home, size_t hsize, char *prefs, size_t psize, const char *text)
{
	char sub[300];

	snprintf(home, hsize, "/tmp/waymaker-test-%s-%ld", name, (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", home);
	snprintf(prefs, psize, "%s/Waymaker", sub);
	mkdir(home, 0700);
	mkdir(sub, 0700);
	writeScript(prefs, text);
}

#define TWO_MONITORS "Displays = { \"HEADLESS-1\" = { X = 0; Y = 0; Primary = YES; }; " \
	"\"HEADLESS-2\" = { X = 1024; Y = 0; }; }; "

/*
 * A monitor unplugged: its window at the same place of the one left; the
 * primary one unplugged, the Dock on the other, its tiles clicked there
 * (WPrefs' opens it). Of three, the middle one gone: the last beside the first.
 */
static void testMonitorUnplugged(void)
{
	char dir[256], prefs[320];

	prefsHome("unplug", dir, sizeof(dir), prefs, sizeof(prefs), "{ ClipBehaviors = (FloatOnTop); " TWO_MONITORS "}\n");
	configHome = dir;
	extraArgs = "--outputs 2";
	CHECK_INT(run("move 1500 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "unplug HEADLESS-2\nwait 400\necho ---\nwindows\n"), 0);
	CHECK(field(window_line(1, 0), " x=") >= 1024);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x=") - 1024);
	CHECK_INT(field(window_line(2, 0), " y="), field(window_line(1, 0), " y="));
	CHECK_INT(run("move 1500 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "unplug HEADLESS-1\nwait 400\nmove 992 286\nclick\nwait 300\necho ---\nwindows\n"
		      "move 200 44\npress\nrmove 200 200\nrelease\nwait 200\necho ---\nwindows\n"), 0);
	CHECK(field(window_line(1, 0), " x=") >= 0 && field(window_line(1, 0), " x=") < 1024);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x=") + 200);
	/*
	 * The one left smaller: a window all but its title bar under its bottom
	 * edge lands where only the one unplugged was, seen on no other (wlroots
	 * aborted: the window entered a monitor being destroyed)
	 */
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { X = 0; Y = 0; Primary = YES; }; "
		    "\"HEADLESS-2\" = { X = 1024; Y = 0; Scale = 2; }; }; }\n");
	CHECK_INT(run("move 1200 100\nspawn ../apps/wterm/wterm -geometry 30x5 -e sleep 30\nwaitwindow\n"
		      "move 1200 38\npress\nrmove 0 100\nrmove 0 100\nrmove 0 100\nrmove 0 6\nrelease\nwait 200\n"
		      "echo ---\nwindows\nunplug HEADLESS-1\nwait 400\necho ---\nwindows\n"), 0);
	CHECK(field(window_line(1, 0), " y=") > 320);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x=") - 1024);
	extraArgs = "--outputs 3";
	writeScript(prefs, "{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { X = 0; Y = 0; Primary = YES; }; "
		    "\"HEADLESS-2\" = { X = 1024; Y = 0; }; \"HEADLESS-3\" = { X = 2048; Y = 0; }; }; }\n");
	CHECK_INT(run("move 2500 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "unplug HEADLESS-2\nwait 400\necho ---\nwindows\n"), 0);
	CHECK(field(window_line(1, 0), " x=") >= 2048);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x=") - 1024);
	configHome = plainHome;
	extraArgs = "";
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * The monitors change places, and one goes off and on again: the window
 * stays on its monitor, and comes back to it.
 */
static void testMonitorsMoved(void)
{
	char dir[256], prefs[320], script[2048];

	prefsHome("moved", dir, sizeof(dir), prefs, sizeof(prefs), "{ ClipBehaviors = (FloatOnTop); " TWO_MONITORS "}\n");
	configHome = dir;
	extraArgs = "--outputs 2";
	snprintf(script, sizeof(script),
		 "move 1500 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		 "spawn echo '{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { X = 1024; Y = 300; Primary = YES; }; "
		 "\"HEADLESS-2\" = { X = 0; Y = 0; }; }; }' > %s\nwait 1500\necho ---\nwindows\n"
		 "spawn echo '{ ClipBehaviors = (FloatOnTop); Displays = { \"HEADLESS-1\" = { X = 0; Y = 0; Primary = YES; }; "
		 "\"HEADLESS-2\" = { Enabled = NO; }; }; }' > %s\nwait 1500\necho ---\nwindows\n"
		 "spawn echo '{ ClipBehaviors = (FloatOnTop); " TWO_MONITORS "}' > %s\nwait 1500\necho ---\nwindows\n",
		 prefs, prefs, prefs);
	CHECK_INT(run(script), 0);
	CHECK(field(window_line(1, 0), " x=") >= 1024);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x=") - 1024);
	CHECK_INT(field(window_line(3, 0), " x="), field(window_line(1, 0), " x=") - 1024);
	CHECK_INT(field(window_line(4, 0), " x="), field(window_line(1, 0), " x="));
	CHECK_INT(field(window_line(4, 0), " y="), field(window_line(1, 0), " y="));
	configHome = plainHome;
	extraArgs = "";
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * The size of the docks' icons by monitor (MonitorIconSizes): a maximized
 * window leaves the Dock's column, as wide as its tiles. The Dock's monitor
 * unplugged, it takes the size of the other one; none said for it: IconSize.
 * An entry with a size for each dock, as it was once: the Dock's, else the other.
 */
static void testIconSizeByMonitor(void)
{
	static const struct {
		const char *prefs;
		int before, after;
	} runs[] = {
		{ "IconSize = 48; MonitorIconSizes = { \"HEADLESS-1\" = 96; \"HEADLESS-2\" = 40; }; ", 96, 40 },
		{ "IconSize = 48; MonitorIconSizes = { \"HEADLESS-1\" = 96; }; ", 96, 48 },
		{ "IconSize = 48; MonitorIconSizes = { \"HEADLESS-1\" = { Dock = 96; Clip = 32; }; \"HEADLESS-2\" = { Clip = 80; }; }; ", 96, 80 },
		{ "MonitorIconSizes = { \"HEADLESS-2\" = 1000; }; ", 64, 256 },
	};
	int i;

	for (i = 0; i < (int)(sizeof(runs) / sizeof(runs[0])); i++) {
		char dir[256], prefs[320], text[1024], name[32];

		snprintf(name, sizeof(name), "iconsize%d", i);
		snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); " TWO_MONITORS "%s}\n", runs[i].prefs);
		prefsHome(name, dir, sizeof(dir), prefs, sizeof(prefs), text);
		configHome = dir;
		extraArgs = "--outputs 2";
		/* maximized by a double click on its title bar, wherever it was put */
		CHECK_INT(run("move 300 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\nwait 200\n"
			      "move 200 44\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n"
			      "unplug HEADLESS-1\nwait 500\necho ---\nwindows\n"), 0);
		CHECK_INT(field(window_line(1, 0), " w="), 1024 - runs[i].before);
		CHECK_INT(field(window_line(2, 0), " w="), 1024 - runs[i].after);
		configHome = plainHome;
		extraArgs = "";
		unlink(prefs);
		removeTree(dir);	/* with what the compositor wrote there */
	}
}

/*
 * The Dock dragged to a monitor with another size: a window maximized there
 * leaves a column as wide as the tiles of that monitor, put down at once
 * (its size still changing) or held there a while.
 */
static void testDockDraggedTakesSize(void)
{
	int i;

	for (i = 0; i < 2; i++) {
		char dir[256], prefs[320], name[32], script[1024];

		snprintf(name, sizeof(name), "docksize%d", i);
		prefsHome(name, dir, sizeof(dir), prefs, sizeof(prefs), "{ ClipBehaviors = (FloatOnTop); " TWO_MONITORS
			  "MonitorIconSizes = { \"HEADLESS-1\" = 96; \"HEADLESS-2\" = 40; }; }\n");
		configHome = dir;
		extraArgs = "--outputs 2";
		snprintf(script, sizeof(script),
			 "move 1400 300\nspawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\nwait 200\n"
			 "move 1300 44\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n"
			 "move 976 48\npress\nmove 900 60\nmove 1100 60\nmove 1600 40\nmove 2040 20\nwait %d\nrelease\n"
			 "wait 600\necho ---\nwindows\n", i ? 600 : 1);
		CHECK_INT(run(script), 0);
		CHECK_INT(field(window_line(1, 0), " w="), 1024);
		CHECK_INT(field(window_line(2, 0), " w="), 1024 - 40);
		configHome = plainHome;
		extraArgs = "";
		unlink(prefs);
		removeTree(dir);	/* with what the compositor wrote there */
	}
}

/*
 * The Workspaces Dock carried to another monitor, its icons in a column longer
 * than that monitor has room for (or in a row): a column still, or a row,
 * free or against the top; to the top of its own monitor, a row.
 */
static void testClipKeepsItsLine(void)
{
	static const struct {
		const char *icons, *drop, *want, *edge;
	} cases[] = {
		{ "0,", "1400 200", "\"0,8\"", "Edge = None" },
		{ "0,", "1400 20", "\"0,8\"", "Edge = Top" },
		{ "", "1400 200", "\"8,0\"", "Edge = None" },
		{ "0,", "400 20", "\"8,0\"", "Edge = Top" },
	};
	int i, k;

	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
		char dir[256], prefs[320], state[320], text[4096], name[32];
		const char *clip;
		size_t n;
		FILE *f;

		snprintf(name, sizeof(name), "clipline%d", i);
		prefsHome(name, dir, sizeof(dir), prefs, sizeof(prefs), "{ ClipBehaviors = (OnTop); ClipMonitor = \"HEADLESS-1\"; "
			  TWO_MONITORS "MonitorIconSizes = { \"HEADLESS-1\" = 48; \"HEADLESS-2\" = 80; }; }\n");
		snprintf(state, sizeof(state), "%s/waymaker/WMState", dir);
		n = (size_t)snprintf(text, sizeof(text), "{ Clip = { Position = \"300,100\"; Edge = None; Collapsed = NO; Applications = (");
		for (k = 1; k <= 8; k++)
			n += (size_t)snprintf(text + n, sizeof(text) - n, "%s{ Name = i%d; Command = true; Workspace = 0; Position = \"%s%d%s\"; }",
					      k > 1 ? ", " : "", k, cases[i].icons, k, *cases[i].icons ? "" : ",0");
		snprintf(text + n, sizeof(text) - n, "); }; }\n");
		writeScript(state, text);
		configHome = dir;
		extraArgs = "--outputs 2";
		snprintf(text, sizeof(text), "wait 300\nmove 324 124\npress\nmove 500 140\nmove 1015 140\n%s"
			 "move %s\nwait 300\nrelease\nwait 300\n", i < 3 ? "move 1035 140\n" : "", cases[i].drop);
		CHECK_INT(run(text), 0);
		configHome = plainHome;
		extraArgs = "";
		n = 0;
		if ((f = fopen(state, "r")) != NULL) {
			n = fread(text, 1, sizeof(text) - 1, f);
			fclose(f);
		}
		text[n] = 0;
		clip = strstr(text, "Clip = {");
		CHECK(clip != NULL);
		CHECK(clip && strstr(clip, cases[i].want) != NULL);
		CHECK(clip && strstr(clip, cases[i].edge) != NULL);
		removeTree(dir);	/* with what the compositor wrote there */
	}
}

/*
 * The clipboard between two terminals: Ctrl+Shift+A selects the scrollback
 * and the screen, Ctrl+Shift+C copies, Ctrl+Shift+V pastes in the other
 * one, whose program answers each line with twice as much output. A long
 * paste once hung wterm and the program on each other (a blocking write
 * to the pty while its output was not read): every line must arrive.
 */
static void testClipboardPaste(void)
{
	char file[256], script[1600], line[64];
	FILE *f;
	int n = 0;

	snprintf(file, sizeof(file), "/tmp/waymaker-test-paste-%ld", (long)getpid());
	unlink(file);
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -sl 4000 -geometry 40x8 -e sh -c 'seq 1 3000; sleep 30'\nwait 1500\n"
		 "key ctrl+shift+a\nwait 200\nkey ctrl+shift+c\nwait 200\n"
		 "spawn ../apps/wterm/wterm -geometry 40x8 -e sh -c 'stty -echo; while IFS= read -r l; do "
		 "printf \"%%s\\n%%s\\n\" \"$l\" \"$l\"; echo \"$l\" >> %s; done'\nwait 1200\n"
		 "key ctrl+shift+v\nwait 4000\nkey Return\nwait 500\n", file);
	CHECK_INT(run(script), 0);
	f = fopen(file, "r");
	CHECK(f != NULL);
	while (f && fgets(line, sizeof(line), f))
		n++;
	if (f)
		fclose(f);
	unlink(file);
	CHECK_INT(n, 3000);
}

/*
 * The menu of wterm's right button: Escape closes it and is not typed in
 * the terminal (the keys go to the open menu, not to the window that has
 * the keyboard); the focus going to another window closes it too.
 */
static void testTerminalMenuEscape(void)
{
	char file[256], script[1200], text[128] = "";
	FILE *f;

	snprintf(file, sizeof(file), "/tmp/waymaker-test-menu-%ld", (long)getpid());
	unlink(file);
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -geometry 40x8 -e sh -c 'IFS= read -r l; printf \"%%s\" \"$l\" > %s'\nwait 1200\n"
		 "move 200 120\nclick right\nwait 400\nkey Escape\nwait 300\n"
		 "type ok\nkey Return\nwait 500\n", file);
	CHECK_INT(run(script), 0);
	f = fopen(file, "r");
	CHECK(f != NULL);
	if (f) {
		if (fgets(text, sizeof(text), f) == NULL)
			text[0] = 0;
		fclose(f);
	}
	unlink(file);
	CHECK_STR(text, "ok");
}

/* autostart runs inside Waymaker once it is up (its terminal shows), exitscript when it quits */
static void writeScript(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
	chmod(path, 0755);
}

static void testSessionScripts(void)
{
	char dir[256], sub[300], autostart[320], exitscript[320], ended[320], text[600];
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-config-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(autostart, sizeof(autostart), "%s/autostart", sub);
	snprintf(exitscript, sizeof(exitscript), "%s/exitscript", sub);
	snprintf(ended, sizeof(ended), "%s/ended", dir);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	writeScript(autostart, "#!/bin/sh\nexec ../apps/wterm/wterm -geometry 40x8 -e sleep 30\n");
	snprintf(text, sizeof(text), "#!/bin/sh\necho \"$WAYLAND_DISPLAY\" > '%s'\n", ended);
	writeScript(exitscript, text);
	configHome = dir;
	CHECK_INT(run("wait 1200\necho ---\nwindows\n"), 0);
	configHome = plainHome;
	CHECK(strstr(window_line(1, 0), "app_id=wterm") != NULL);
	/* exitscript ran, inside the session */
	f = fopen(ended, "r");
	CHECK(f != NULL);
	if (f) {
		CHECK(fgets(text, sizeof(text), f) != NULL && strncmp(text, "wayland-", 8) == 0);
		fclose(f);
	}
	unlink(autostart);
	unlink(exitscript);
	unlink(ended);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* a CustomShortcuts entry of WPrefs runs its command when its key is pressed */
static void testCustomShortcut(void)
{
	char dir[256], sub[300], prefs[320], done[320];
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-custom-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(done, sizeof(done), "%s/done", dir);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	f = fopen(prefs, "w");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fprintf(f, "{ ClipBehaviors = (FloatOnTop); CustomShortcuts = ({ Name = \"Touch\"; Key = \"Control+Shift+F8\"; Action = SHEXEC;"
		   " Command = \"touch '%s'\"; }); }\n", done);
	fclose(f);
	configHome = dir;
	CHECK_INT(run("wait 600\nkey ctrl+shift+F8\nwait 800\n"), 0);
	configHome = plainHome;
	CHECK(access(done, F_OK) == 0);
	unlink(done);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * Window Maker's other keys (keys.c): THMaximizeKey puts the window on the
 * top half and back, CenterKey centers it, ScreenCaptureKey writes a PNG
 * into $XDG_PICTURES_DIR/Screenshots.
 */
static void testWindowMakerKeys(void)
{
	char dir[256], sub[300], prefs[320], dirs[320], shots[320], text[512];
	FILE *f;
	DIR *d;
	struct dirent *de;
	int pngs = 0;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-keys-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(dirs, sizeof(dirs), "%s/user-dirs.dirs", dir);
	snprintf(shots, sizeof(shots), "%s/pics/Screenshots", dir);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	f = fopen(prefs, "w");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fputs("{ ClipBehaviors = (FloatOnTop); THMaximizeKey = \"Control+Shift+F9\"; CenterKey = \"Control+Shift+F10\";"
	      " ScreenCaptureKey = \"Control+Shift+F11\"; ScreenCaptureCommand = builtin; }\n", f);
	fclose(f);
	f = fopen(dirs, "w");
	if (f) {
		fprintf(f, "XDG_PICTURES_DIR=\"%s/pics\"\n", dir);
		fclose(f);
	}
	configHome = dir;
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "echo ---\nwindows\n"
		      "key ctrl+shift+F9\nwait 300\necho ---\nwindows\n"
		      "key ctrl+shift+F9\nwait 300\necho ---\nwindows\n"
		      "key ctrl+shift+F10\nwait 300\necho ---\nwindows\n"
		      "key ctrl+shift+F11\nwait 600\n"), 0);
	configHome = plainHome;
	{
		const char *before = window_line(1, 0), *top = window_line(2, 0), *back = window_line(3, 0);
		const char *centered = window_line(4, 0);
		int w = field(centered, " w=");

		/* the top half: from the top left, as wide as the screen left of the dock */
		CHECK_INT(field(top, " fx="), 0);
		CHECK_INT(field(top, " y="), 0);
		CHECK_INT(field(top, " fw="), 960);
		CHECK(field(top, " h=") < 350);
		/* pressed again: as it was */
		CHECK_INT(field(back, " x="), field(before, " x="));
		CHECK_INT(field(back, " w="), field(before, " w="));
		/* centered in the 960 pixels the dock leaves */
		CHECK(w > 0 && abs(field(centered, " x=") - (960 - w) / 2) <= 1);
	}
	d = opendir(shots);
	CHECK(d != NULL);
	while (d && (de = readdir(d)) != NULL) {
		size_t n = strlen(de->d_name);

		if (n > 4 && strcmp(de->d_name + n - 4, ".png") == 0) {
			pngs++;
			snprintf(text, sizeof(text), "%s/%s", shots, de->d_name);
			unlink(text);
		}
	}
	if (d)
		closedir(d);
	CHECK_INT(pngs, 1);
	rmdir(shots);
	snprintf(text, sizeof(text), "%s/pics", dir);
	rmdir(text);
	unlink(dirs);
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* the runs after this one read these preferences (a Waymaker file of their own) until endPrefs() */
static char prefsDir[256], prefsSub[300], prefsFile[320];

static void usePrefs(const char *text)
{
	FILE *f;

	snprintf(prefsDir, sizeof(prefsDir), "/tmp/waymaker-test-prefs-%ld", (long)getpid());
	snprintf(prefsSub, sizeof(prefsSub), "%s/waymaker", prefsDir);
	snprintf(prefsFile, sizeof(prefsFile), "%s/Waymaker", prefsSub);
	mkdir(prefsDir, 0700);
	mkdir(prefsSub, 0700);
	f = fopen(prefsFile, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	configHome = prefsDir;
}

static void endPrefs(void)
{
	configHome = plainHome;
	unlink(prefsFile);
	/* the workspaces and the docks of this run: the next one begins without them */
	snprintf(prefsFile, sizeof(prefsFile), "%s/WMState", prefsSub);
	unlink(prefsFile);
	removeTree(prefsDir);	/* with what else the compositor wrote there */
}

/* how many workspaces WMState of the preferences in use keeps (each one a dictionary in Workspaces) */
static int stateWorkspaces(void)
{
	char path[340], text[8192], *p;
	FILE *f;
	size_t n;
	int count = 0;

	snprintf(path, sizeof(path), "%s/WMState", prefsSub);
	f = fopen(path, "r");
	if (f == NULL)
		return -1;
	n = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[n] = 0;
	p = strstr(text, "Workspaces");
	p = p ? strchr(p, '(') : NULL;
	for (; p && *p && *p != ')'; p++)
		count += *p == '{';
	return p ? count : -1;
}

/*
 * A fixed number of workspaces (FixedWorkspaces, by default; 3): Mod+Shift+0
 * and Mod+9 past the last one make none, the window stays. Not fixed:
 * Mod+Shift+7 makes seven, the window goes to the seventh; a second window
 * on the first; WorkspaceTidyUpKey (Alt+Shift+T here) closes them up, the
 * window of the seventh on the second, the others gone; again, nothing to do.
 */
static void testWorkspaceTidyUp(void)
{
	usePrefs("{ ClipBehaviors = (FloatOnTop); }\n");
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "key alt+shift+0\nwait 100\nkey alt+9\nwait 100\necho ---\nwindows\n"), 0);
	CHECK(strstr(window_line(1, 0), " ws=0") != NULL);
	CHECK_INT(stateWorkspaces(), 3);
	endPrefs();
	usePrefs("{ ClipBehaviors = (FloatOnTop); FixedWorkspaces = NO; WorkspaceTidyUpKey = \"Alt+Shift+T\"; }\n");
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "key alt+shift+7\nwait 100\n"
		      "spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "echo ---\nwindows\n"
		      "key alt+shift+t\nwait 200\necho ---\nwindows\n"), 0);
	/* the first on the seventh, the second on the first */
	CHECK(strstr(window_line(1, 0), " ws=0") != NULL);
	CHECK(strstr(window_line(1, 1), " ws=6") != NULL);
	/* closed up: on the first and the second, two workspaces */
	CHECK(strstr(window_line(3, 0), " ws=0") != NULL);
	CHECK(strstr(window_line(3, 1), " ws=1") != NULL);
	CHECK_INT(stateWorkspaces(), 2);
	endPrefs();
}

/*
 * The arrangements (arrange.c) at their own keys. With nothing selected
 * ArrangeSideBySideKey (Alt+Shift+V) and ArrangeCascadeKey (Alt+Shift+C)
 * do nothing: the windows float where they are. SelectAllKey (Alt+Shift+A)
 * selects both, SelectKey (Alt+Shift+S) leaves out the focused one,
 * SelectAllKey both again, and once more none; FocusNextKey
 * (Alt+Shift+Right) focuses the other window, SelectKey selects it alone.
 * SelectAllKey both again and the side by side key puts them in two
 * columns, 2 pixels between them, up to the dock's column; pressed again,
 * they go back. The cascade key then makes them a group, each a step lower
 * and to the right of the other: ArrangeNextKey (Alt+Shift+Right) brings
 * the window behind to the front.
 */
static void testArrange(void)
{
	usePrefs("{ }\n");
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+v\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+c\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+a\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+s\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+a\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+a\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+Right\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+s\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+a\nkey alt+shift+v\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+v\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+c\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+Right\nwait 400\necho ---\nwindows\n"), 0);
	endPrefs();
	{
		const char *a = window_line(10, 0), *b = window_line(10, 1), *t;
		int i;

		/* nothing selected: neither key moves a window */
		for (i = 0; i < 2; i++) {
			int k;

			for (k = 2; k <= 3; k++) {
				CHECK_INT(field(window_line(k, i), " x="), field(window_line(1, i), " x="));
				CHECK_INT(field(window_line(k, i), " y="), field(window_line(1, i), " y="));
				CHECK_INT(field(window_line(k, i), " w="), field(window_line(1, i), " w="));
				CHECK_INT(field(window_line(k, i), " h="), field(window_line(1, i), " h="));
			}
		}

		if (field(a, " fx=") > field(b, " fx=")) {
			t = a;
			a = b;
			b = t;
		}
		/* two halves of the room the docks leave up to the dock's column (960), 2 pixels between
		 * them; the terminal's width a whole number of its cells */
		CHECK_INT(field(b, " fx=") - field(a, " fx="), (960 - field(a, " fx=") + 2) / 2);
		CHECK(field(b, " fx=") + field(b, " fw=") <= 960);
		CHECK_INT(field(a, " y="), field(b, " y="));
		for (i = 0; i < 2; i++) {	/* back */
			CHECK_INT(field(window_line(11, i), " x="), field(window_line(1, i), " x="));
			CHECK_INT(field(window_line(11, i), " y="), field(window_line(1, i), " y="));
		}
		for (i = 0; i < 2; i++) {
			CHECK(strstr(window_line(4, i), " selected") != NULL);
			CHECK((strstr(window_line(5, i), " selected") != NULL) == (strstr(window_line(5, i), " focused") == NULL));
			CHECK(strstr(window_line(6, i), " selected") != NULL);
			CHECK(strstr(window_line(7, i), " selected") == NULL);
			/* the focus to the other window, which alone is selected */
			CHECK((strstr(window_line(8, i), " focused") != NULL) == (strstr(window_line(7, i), " focused") == NULL));
			CHECK((strstr(window_line(9, i), " selected") != NULL) == (strstr(window_line(8, i), " focused") != NULL));
		}
		/* both selected, cascaded as a group: each a step from the other; rotated, the window
		 * behind in front, at the front's place, focused; the front one behind */
		a = window_line(12, 0);
		b = window_line(12, 1);
		CHECK(field(a, " y=") != field(b, " y="));
		CHECK_INT(abs(field(a, " fx=") - field(b, " fx=")), abs(field(a, " y=") - field(b, " y=")));
		for (i = 0; i < 2; i++) {
			CHECK(strstr(window_line(12, i), " selected") != NULL);
			CHECK_INT(field(window_line(12, i), " color="), 0);	/* GroupSelectionColors NO: the theme's */
		}
		CHECK_INT(field(window_line(13, 0), " y="), field(window_line(12, 0), " y="));
		CHECK_INT(field(window_line(13, 1), " y="), field(window_line(12, 1), " y="));
		CHECK(strstr(window_line(13, 0), " focused") != NULL);
	}
}

/*
 * A selected window's sides grow inward, over its edge. The title changed
 * by its program (a spinner in it) repaints the title bar: the sides stay
 * over the window, not hidden under it until its next frame.
 */
static void testSelectedSidesOverTitle(void)
{
	char shotFile[256], script[1024];
	RImage *img;
	int fx, y, i;

	snprintf(shotFile, sizeof(shotFile), "/tmp/waymaker-test-sides-%ld.png", (long)getpid());
	unlink(shotFile);
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -bg white -geometry 40x8 -e sh -c 'sleep 1.5; printf \"\\\\033]0;T\\\\007\"; sleep 30'\n"
		 "wait 900\nkey alt+shift+a\nwait 1500\nscreenshot %s\necho ---\nwindows\n", shotFile);
	CHECK_INT(run(script), 0);
	CHECK(strstr(window_line(1, 0), "\"T\"") != NULL);	/* the title changed */
	CHECK(strstr(window_line(1, 0), " selected") != NULL);
	fx = field(window_line(1, 0), " fx=");
	y = field(window_line(1, 0), " y=") + 100;
	img = RLoadImage(shotFile, 0);
	CHECK(img != NULL);
	if (img) {
		/* the columns inside the frame's side: the outline's, not the white of the terminal */
		for (i = 1; i <= 2; i++) {
			RColor c;

			RGetPixel(img, fx + i, y, &c);
			CHECK(c.red != 255 || c.green != 255 || c.blue != 255);
		}
		RReleaseImage(img);
	}
	unlink(shotFile);
}

/*
 * A maximized window selected (SelectAllKey, with another one not
 * maximized): it has no sides nor resize bar, its outline is drawn inside
 * it, along its left and right edges and its bottom, the title bar's
 * outline above. Unselected again: the terminal's own white there.
 */
static void testSelectedMaximizedOutline(void)
{
	char shotFile[2][256], script[2048];
	int k;

	for (k = 0; k < 2; k++) {
		snprintf(shotFile[k], sizeof(shotFile[k]), "/tmp/waymaker-test-maxsel-%ld-%d.png", (long)getpid(), k);
		unlink(shotFile[k]);
	}
	usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; }\n");
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -bg white -geometry 40x8 -e sleep 30\nwait 600\n"
		 "spawn ../apps/wterm/wterm -bg white -geometry 40x8 -e sleep 30\nwait 600\n"
		 "key alt+shift+m\nwait 600\nkey alt+shift+a\nwait 400\nscreenshot %s\necho ---\nwindows\n"
		 "key alt+shift+a\nwait 400\nscreenshot %s\necho ---\nwindows\n", shotFile[0], shotFile[1]);
	CHECK_INT(run(script), 0);
	endPrefs();
	for (k = 0; k < 2; k++) {
		const char *m = strstr(window_line(1 + k, 0), " maximized") ? window_line(1 + k, 0) : window_line(1 + k, 1);
		int fx = field(m, " fx="), fw = field(m, " fw="), y = field(m, " y="), fh = field(m, " fh=");
		RImage *img = RLoadImage(shotFile[k], 0);
		int i;

		CHECK(strstr(m, " maximized") != NULL);
		CHECK((strstr(window_line(1 + k, 0), " selected") != NULL) == (k == 0));
		CHECK((strstr(window_line(1 + k, 1), " selected") != NULL) == (k == 0));
		CHECK(img != NULL);
		if (img == NULL)
			continue;
		for (i = 0; i < 3; i++) {
			int at[3][2] = { { fx + i, y + fh / 2 }, { fx + fw - 1 - i, y + fh / 2 }, { fx + fw / 2, y + fh - 1 - i } };
			int e;

			for (e = 0; e < 3; e++) {
				RColor c;
				int white;

				RGetPixel(img, at[e][0], at[e][1], &c);
				white = c.red == 255 && c.green == 255 && c.blue == 255;
				CHECK(white == (k == 1));	/* selected: the outline's color, not the terminal's white */
			}
		}
		RReleaseImage(img);
		unlink(shotFile[k]);
	}
}

/*
 * The cascade filled and turned: each window goes to its new step with the
 * size of that step at once, when its program has drawn it. Right after the
 * key, every window is at one of the steps with that step's size (where it
 * was, or already where it goes), never at a new place with its old size.
 * ArrangeAnimationTime 0: no sliding between them.
 */
static void testCascadeFilledTurnWhole(void)
{
	int i, k;

	usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; ArrangeAnimationTime = 0; }\n");
	CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\n"
		      "key alt+shift+m\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+Right\necho ---\nwindows\nwait 400\necho ---\nwindows\n"), 0);
	endPrefs();
	for (i = 0; i < 2; i++) {
		const char *now = window_line(3, i);
		int step = 0;

		for (k = 0; k < 2; k++) {
			const char *s = window_line(2, k);

			if (field(now, " x=") == field(s, " x=") && field(now, " y=") == field(s, " y=") &&
			    field(now, " w=") == field(s, " w=") && field(now, " h=") == field(s, " h="))
				step = 1;
		}
		CHECK(step);
		/* drawn: the steps as before, turned */
		CHECK_INT(field(window_line(4, i), " x="), field(window_line(2, i), " x="));
		CHECK_INT(field(window_line(4, i), " w="), field(window_line(2, i), " w="));
	}
}

/*
 * Turned, the windows of a cascade slide to their new places
 * (ArrangeAnimationTime, 100 ms by default): a moment after the key each is
 * between where it was and where it goes, then there. DisableAnimations:
 * there at once.
 */
static void testCascadeSlide(void)
{
	static const char *const prefs[] = { "{ }\n", "{ DisableAnimations = YES; }\n" };
	int k, i;

	for (k = 0; k < 2; k++) {
		usePrefs(prefs[k]);
		CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
			      "key alt+shift+Right\nwait 30\necho ---\nwindows\nwait 400\necho ---\nwindows\n"), 0);
		endPrefs();
		for (i = 0; i < 2; i++) {
			/* listing 2: the stack turned, window i now where window 1 - i was */
			int from = field(window_line(2, 1 - i), " y="), to = field(window_line(4, i), " y=");
			int mid = field(window_line(3, i), " y=");

			CHECK(from != to);
			if (k == 0)
				CHECK(mid != from && mid != to && (mid - from) * (to - mid) > 0);	/* on its way */
			else
				CHECK_INT(mid, to);	/* at once */
			CHECK_INT(to, field(window_line(2, i), " y="));	/* the steps as before */
		}
	}
}

/*
 * The Dock carried from the right edge to the left one: a group side by
 * side fills the room it leaves, its two halves up to the right edge now;
 * a filled cascade reaches the new far corner, its steps where they were.
 */
static void testGroupFollowsDock(void)
{
	static const char *const keys[] = { "key alt+shift+v\nwait 400\n",
					    "key alt+shift+c\nwait 400\nkey alt+shift+m\nwait 400\n" };
	char script[1024];
	int k, i;

	for (k = 0; k < 2; k++) {
		usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; }\n");
		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\n%secho ---\nwindows\n"
			 "move 992 32\npress\nmove 900 40\nmove 500 40\nmove 40 40\nmove 20 40\nrelease\nwait 600\n"
			 "echo ---\nwindows\n", keys[k]);
		CHECK_INT(run(script), 0);
		endPrefs();
		for (i = 0; i < 2; i++) {
			const char *was = window_line(2, i), *now = window_line(3, i);

			CHECK(field(now, " w=") > field(was, " w="));	/* the Dock's column theirs */
			CHECK_INT(field(now, " y="), field(was, " y="));
			if (k == 1)
				CHECK_INT(field(now, " x="), field(was, " x="));	/* the steps kept */
		}
		/* the room up to the right edge (1024) filled */
		CHECK(field(window_line(3, 0), " fx=") + field(window_line(3, 0), " fw=") == 1024 ||
		      field(window_line(3, 1), " fx=") + field(window_line(3, 1), " fw=") == 1024);
	}
}

/*
 * Three windows cascaded as a group: ArrangePrevKey (Alt+Shift+Left)
 * brings the one at the back to the front, the others a step back, each
 * place where it was; ArrangeNextKey (Alt+Shift+Right) turns them back.
 */
static void testCascadePrevNext(void)
{
	int i;

	CHECK_INT(run("spawn ../apps/wterm/wterm -T A -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "spawn ../apps/wterm/wterm -T B -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "spawn ../apps/wterm/wterm -T C -geometry 40x8 -e sleep 30\nwaitwindow\n"
		      "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+Left\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+Right\nwait 400\necho ---\nwindows\n"), 0);
	for (i = 0; i < 3; i++) {
		/* each place as it was, the windows turned */
		CHECK_INT(field(window_line(2, i), " x="), field(window_line(1, i), " x="));
		CHECK_INT(field(window_line(2, i), " y="), field(window_line(1, i), " y="));
		/* turned back: as cascaded */
		CHECK(strncmp(strchr(window_line(3, i), '"'), strchr(window_line(1, i), '"'), 3) == 0);
	}
	/* the back one in front, focused; the others a step back */
	CHECK(strncmp(strchr(window_line(2, 0), '"'), strchr(window_line(1, 2), '"'), 3) == 0);
	CHECK(strncmp(strchr(window_line(2, 1), '"'), strchr(window_line(1, 0), '"'), 3) == 0);
	CHECK(strncmp(strchr(window_line(2, 2), '"'), strchr(window_line(1, 1), '"'), 3) == 0);
	CHECK(strstr(window_line(2, 0), " focused") != NULL);
}

/* the stacking index of the window titled `title` in a listing; -1: none */
static int titled(int listing, const char *title)
{
	char want[16];
	int i;

	snprintf(want, sizeof(want), "\"%s\"", title);
	for (i = 0; i < 3; i++)
		if (strstr(window_line(listing, i), want))
			return i;
	return -1;
}

/*
 * Three windows side by side as a group: one miniaturized (MiniaturizeKey,
 * Alt+M), the other two share the room, half each, still a group; brought
 * back by the switcher (Alt+Tab twice, the miniaturized one last in it),
 * the three columns again, each where it was. A cascade the same:
 * the two left at its first two steps, the third back at its own.
 */
static void testArrangeMiniaturized(void)
{
	static const char *const keys[] = { "v", "c" };
	char script[2048];
	int k, i;

	for (k = 0; k < 2; k++) {
		int a, b, c, step;

		snprintf(script, sizeof(script),
			 "spawn ../apps/wterm/wterm -T A -geometry 40x8 -e sleep 30\nwaitwindow\n"
			 "spawn ../apps/wterm/wterm -T B -geometry 40x8 -e sleep 30\nwaitwindow\n"
			 "spawn ../apps/wterm/wterm -T C -geometry 40x8 -e sleep 30\nwaitwindow\n"
			 "key alt+shift+a\nkey alt+shift+%s\nwait 400\necho ---\nwindows\n"
			 "key alt+m\nwait 600\necho ---\nwindows\n"
			 "keydown Alt_L\nkey Tab\nkey Tab\nwait 100\nkeyup Alt_L\nwait 800\necho ---\nwindows\n",
			 keys[k]);
		CHECK_INT(run(script), 0);
		c = titled(2, "C");
		CHECK(strstr(window_line(2, c), " minimized") != NULL);
		a = titled(2, "A");
		b = titled(2, "B");
		for (i = 0; i < 3; i++)	/* still a group: none let go */
			CHECK(strstr(window_line(2, i), " selected") != NULL);
		if (k == 0) {
			/* two columns, half the room each, the first where the first was */
			CHECK_INT(field(window_line(2, a), " fx="), field(window_line(1, titled(1, "A")), " fx="));
			CHECK_INT(field(window_line(2, a), " fw="), field(window_line(2, b), " fw="));
			CHECK(field(window_line(2, a), " fw=") > field(window_line(1, titled(1, "A")), " fw="));
			CHECK(field(window_line(2, b), " fx=") > field(window_line(2, a), " fx=") + field(window_line(2, a), " fw="));
		} else {
			/* the first two steps of the cascade */
			step = abs(field(window_line(1, 0), " y=") - field(window_line(1, 1), " y="));
			CHECK(step > 0);
			CHECK_INT(abs(field(window_line(2, a), " y=") - field(window_line(2, b), " y=")), step);
			CHECK_INT(field(window_line(2, a), " y=") < field(window_line(2, b), " y=") ?
				  field(window_line(2, a), " y=") : field(window_line(2, b), " y="),
				  field(window_line(1, 2), " y="));
		}
		/* back: the three where the arrangement put them */
		for (i = 0; i < 3; i++) {
			const char *name = i == 0 ? "A" : i == 1 ? "B" : "C";
			int was = titled(1, name), now = titled(3, name);

			CHECK(strstr(window_line(3, now), " minimized") == NULL);
			CHECK(strstr(window_line(3, now), " selected") != NULL);
			if (k == 0) {
				CHECK_INT(field(window_line(3, now), " fx="), field(window_line(1, was), " fx="));
				CHECK_INT(field(window_line(3, now), " fw="), field(window_line(1, was), " fw="));
			}
		}
		if (k == 1) {	/* the same steps; C, brought back, in front */
			for (i = 0; i < 3; i++)
				CHECK_INT(field(window_line(3, i), " y="), field(window_line(1, i), " y="));
			CHECK_INT(titled(3, "C"), 0);
		}
	}
}

/*
 * A window of a cascade group gone fullscreen (a video in a browser) and
 * back (WindowMenuKey, Fullscreen), clicked meanwhile (the video's controls):
 * the group is still one, the window back
 * at its step; the cascade's key brings both back where they were.
 */
static void testCascadeFullscreen(void)
{
	/* the window menu's Fullscreen; Leave Fullscreen with Shade disabled over it */
	const char *enter = "key ctrl+Escape\nwait 300\nkey Down\nkey Down\nkey Down\nkey Return\nwait 400\n";
	const char *leave = "key ctrl+Escape\nwait 300\nkey Down\nkey Down\nkey Return\nwait 400\n";
	char script[1024];

	snprintf(script, sizeof(script),
		 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
		 "%secho ---\nwindows\nmove 500 400\nclick\nwait 200\n%secho ---\nwindows\n"
		 "key alt+shift+c\nwait 400\necho ---\nwindows\n", enter, leave);
	CHECK_INT(run(script), 0);
	{
		int i;

		CHECK(strstr(window_line(3, 0), " fullscreen") != NULL);
		/* back from fullscreen: each window at its step and size, still selected */
		for (i = 0; i < 2; i++) {
			const char *was = window_line(2, i), *now = window_line(4, i);

			CHECK(strstr(now, " fullscreen") == NULL);
			CHECK(strstr(now, " selected") != NULL);
			CHECK_INT(field(now, " x="), field(was, " x="));
			CHECK_INT(field(now, " y="), field(was, " y="));
			CHECK_INT(field(now, " w="), field(was, " w="));
			CHECK_INT(field(now, " h="), field(was, " h="));
		}
		/* still a group: the cascade's key, both back where they were */
		for (i = 0; i < 2; i++)
			CHECK((field(window_line(5, i), " x=") == field(window_line(1, 0), " x=") &&
			       field(window_line(5, i), " y=") == field(window_line(1, 0), " y=")) ||
			      (field(window_line(5, i), " x=") == field(window_line(1, 1), " x=") &&
			       field(window_line(5, i), " y=") == field(window_line(1, 1), " y=")));
	}
}

/*
 * A window of a cascade group (both selected, SelectAllKey) maximized
 * (MaximizeKey, Alt+Shift+M here) maximizes
 * the cascade: the window in front fills the room, from the first step,
 * the one behind it too; neither is maximized alone. ArrangeNextKey
 * turns it filled, each window the size of its new step; maximized again,
 * the cascade as it was; the cascade's key brings both back.
 */
static void testCascadeMaximized(void)
{
	usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; }\n");
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+m\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+Right\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+m\nwait 400\necho ---\nwindows\n"
		      "key alt+shift+c\nwait 400\necho ---\nwindows\n"), 0);
	endPrefs();
	{
		const char *front = window_line(2, 0), *back = window_line(2, 1);
		int i;

		/* filled: both larger, at the first step; the one in front the whole room */
		for (i = 0; i < 2; i++) {
			CHECK(strstr(window_line(3, i), "maximized") == NULL);
			CHECK_INT(field(window_line(3, i), " x="), field(window_line(2, 1), " x="));
			CHECK_INT(field(window_line(3, i), " y="), field(window_line(2, 1), " y="));
			CHECK(field(window_line(3, i), " w=") > field(window_line(2, i), " w="));
			CHECK(field(window_line(3, i), " h=") > field(window_line(2, i), " h="));
		}
		CHECK_INT(field(window_line(3, 0), " w="), field(window_line(3, 1), " w="));
		CHECK_INT(field(window_line(3, 0), " h="), field(window_line(3, 1), " h="));
		/* turned filled: each window at its new step with that step's size */
		for (i = 0; i < 2; i++) {
			CHECK_INT(field(window_line(4, i), " x="), field(window_line(3, i), " x="));
			CHECK_INT(field(window_line(4, i), " y="), field(window_line(3, i), " y="));
			CHECK_INT(field(window_line(4, i), " w="), field(window_line(3, i), " w="));
			CHECK_INT(field(window_line(4, i), " h="), field(window_line(3, i), " h="));
		}
		/* maximized again: the cascade's steps and size */
		CHECK_INT(field(window_line(5, 0), " y="), field(front, " y="));
		CHECK_INT(field(window_line(5, 1), " y="), field(back, " y="));
		CHECK_INT(field(window_line(5, 0), " w="), field(front, " w="));
		CHECK_INT(field(window_line(5, 1), " w="), field(back, " w="));
		/* the cascade's key: both back where they were */
		for (i = 0; i < 2; i++)
			CHECK((field(window_line(6, i), " x=") == field(window_line(1, 0), " x=") &&
			       field(window_line(6, i), " y=") == field(window_line(1, 0), " y=")) ||
			      (field(window_line(6, i), " x=") == field(window_line(1, 1), " x=") &&
			       field(window_line(6, i), " y=") == field(window_line(1, 1), " y=")));
	}
	/* by the mouse: a double click on the title of the window in front fills the cascade, the
	 * one in front the whole room */
	{
		char script[512];
		int x = field(window_line(2, 0), " x=") + 60, y = field(window_line(2, 0), " y=") + 8, i;
		int step = field(window_line(2, 0), " y=") - field(window_line(2, 1), " y=");

		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\n"
			 "move %d %d\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n", x, y);
		CHECK_INT(run(script), 0);
		for (i = 0; i < 2; i++)
			CHECK(strstr(window_line(2, i), "maximized") == NULL);
		CHECK_INT(field(window_line(2, 0), " x="), field(window_line(2, 1), " x="));
		CHECK_INT(field(window_line(2, 0), " y="), field(window_line(2, 1), " y="));
		CHECK(field(window_line(2, 0), " w=") >= field(window_line(2, 1), " w="));
		CHECK(field(window_line(2, 0), " h=") > field(window_line(1, 0), " h="));
		(void)step;
	}
	/* a double click on the title of the window behind: the first click brings it to the front
	 * (slid away from the pointer), the second fills the cascade, that window the whole room */
	{
		char script[512];
		int x = field(window_line(2, 1), " x=") + 120, y = field(window_line(2, 1), " y=") + 8, i;

		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
			 "move %d %d\nclick\nwait 60\nclick\nwait 400\necho ---\nwindows\n", x, y);
		CHECK_INT(run(script), 0);
		for (i = 0; i < 2; i++)
			CHECK(strstr(window_line(3, i), "maximized") == NULL);
		/* the one in front at the first step, larger: the whole room */
		CHECK_INT(field(window_line(3, 0), " x="), field(window_line(2, 1), " x="));
		CHECK_INT(field(window_line(3, 0), " y="), field(window_line(2, 1), " y="));
		CHECK(field(window_line(3, 0), " w=") > field(window_line(2, 0), " w="));
		CHECK(field(window_line(3, 0), " h=") > field(window_line(2, 0), " h="));
	}
	/* filled, a click on the title of the window behind brings it to the front step: each window
	 * at the place and size of its step, none rounded down to its rows by the click */
	{
		char script[512];
		int i;

		usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; }\n");
		CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\n"
			      "key alt+shift+m\nwait 400\necho ---\nwindows\n"), 0);
		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\n"
			 "key alt+shift+m\nwait 400\necho ---\nwindows\n"
			 "move %d %d\nclick\nwait 400\necho ---\nwindows\n",
			 field(window_line(2, 1), " x=") + 60, field(window_line(2, 1), " y=") + 8);
		CHECK_INT(run(script), 0);
		endPrefs();
		for (i = 0; i < 2; i++) {
			CHECK_INT(field(window_line(3, i), " x="), field(window_line(2, i), " x="));
			CHECK_INT(field(window_line(3, i), " y="), field(window_line(2, i), " y="));
			CHECK_INT(field(window_line(3, i), " w="), field(window_line(2, i), " w="));
			CHECK_INT(field(window_line(3, i), " h="), field(window_line(2, i), " h="));
		}
	}
	/* no group: the selection undone after the cascade, the window maximized alone, the other
	 * where the cascade put it */
	usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; }\n");
	CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
				    "key alt+shift+a\nkey alt+shift+m\nwait 400\necho ---\nwindows\n"), 0);
	endPrefs();
	CHECK(strstr(window_line(3, 0), "maximized") != NULL);
	CHECK(strstr(window_line(3, 1), "maximized") == NULL);
	CHECK_INT(field(window_line(3, 1), " y="), field(window_line(2, 1), " y="));
	CHECK_INT(field(window_line(3, 1), " w="), field(window_line(2, 1), " w="));
}

/*
 * A cascade held by its window in front: Alt and the first button drag it
 * whole, Alt and the third button resize every window of it to the same
 * size, a step apart as before; ArrangeNextKey still turns it afterwards.
 * Dragged by the title bar, the window in front goes alone.
 */
static void testCascadeGroup(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"
		      "move 300 300\nkeydown Alt_L\npress\nmove 320 310\nmove 400 350\nrelease\nkeyup Alt_L\n"
		      "wait 200\necho ---\nwindows\n"
		      "move 400 350\nkeydown Alt_L\npress right\nmove 420 370\nmove 500 450\nrelease right\nkeyup Alt_L\n"
		      "wait 800\necho ---\nwindows\n"
		      "key alt+shift+Right\nwait 400\necho ---\nwindows\n"), 0);
	{
		int i, step = field(window_line(2, 1), " y=") - field(window_line(2, 0), " y=");

		CHECK(step != 0);
		for (i = 0; i < 2; i++) {	/* moved together */
			CHECK_INT(field(window_line(3, i), " x="), field(window_line(2, i), " x=") + 100);
			CHECK_INT(field(window_line(3, i), " y="), field(window_line(2, i), " y=") + 50);
		}
		/* resized together: one size, the same step */
		CHECK(field(window_line(4, 0), " w=") != field(window_line(3, 0), " w=") ||
		      field(window_line(4, 0), " h=") != field(window_line(3, 0), " h="));
		CHECK_INT(field(window_line(4, 0), " w="), field(window_line(4, 1), " w="));
		CHECK_INT(field(window_line(4, 0), " h="), field(window_line(4, 1), " h="));
		CHECK_INT(field(window_line(4, 1), " y=") - field(window_line(4, 0), " y="), step);
		CHECK_INT(field(window_line(4, 1), " x=") - field(window_line(4, 0), " x="),
			  field(window_line(3, 1), " x=") - field(window_line(3, 0), " x="));
		/* still a cascade: turned, the front place the same */
		CHECK_INT(field(window_line(5, 0), " y="), field(window_line(4, 0), " y="));
		CHECK_INT(field(window_line(5, 1), " y="), field(window_line(4, 1), " y="));
	}
	/* the title bar of the window in front, the group undone and the selection with it: that
	 * window alone */
	{
		char script[512];
		int x = field(window_line(2, 0), " x=") + 60, y = field(window_line(2, 0), " y=") + 8, i;
		int bx[2], by[2];

		for (i = 0; i < 2; i++) {
			bx[i] = field(window_line(2, i), " x=");
			by[i] = field(window_line(2, i), " y=");
		}
		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\nkey alt+shift+a\nkey alt+shift+a\n"
			 "move %d %d\npress\nmove %d %d\nmove %d %d\nrelease\nwait 200\necho ---\nwindows\n",
			 x, y, x + 20, y + 10, x + 100, y + 50);
		CHECK_INT(run(script), 0);
		CHECK_INT(field(window_line(2, 0), " x="), bx[0] + 100);
		CHECK_INT(field(window_line(2, 0), " y="), by[0] + 50);
		CHECK_INT(field(window_line(2, 1), " x="), bx[1]);
		CHECK_INT(field(window_line(2, 1), " y="), by[1]);
	}
	/* the resize bar of the window in front, 80 pixels up: both windows shorter, the step kept;
	 * ArrangeNextKey after it leaves their size alone */
	{
		char script[512];
		int step, x, y, h0;

		CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\necho ---\nwindows\n"), 0);
		step = field(window_line(2, 0), " y=") - field(window_line(2, 1), " y=");
		x = field(window_line(2, 0), " fx=") + field(window_line(2, 0), " fw=") / 2;
		y = field(window_line(2, 0), " y=") + step + field(window_line(2, 0), " h=") + 3;
		h0 = field(window_line(2, 0), " h=");
		snprintf(script, sizeof(script),
			 TWO_TERMINALS "key alt+shift+a\nkey alt+shift+c\nwait 400\n"
			 "move %d %d\npress\nmove %d %d\nmove %d %d\nrelease\nwait 800\necho ---\nwindows\n"
			 "key alt+shift+Right\nwait 600\necho ---\nwindows\n",
			 x, y, x, y - 10, x, y - 80);
		CHECK_INT(run(script), 0);
		CHECK(field(window_line(2, 0), " h=") < h0 - 40);
		CHECK_INT(field(window_line(2, 1), " h="), field(window_line(2, 0), " h="));
		CHECK_INT(field(window_line(2, 0), " y=") - field(window_line(2, 1), " y="), step);
		CHECK_INT(field(window_line(3, 0), " h="), field(window_line(2, 0), " h="));
		CHECK_INT(field(window_line(3, 1), " h="), field(window_line(2, 0), " h="));
		CHECK_INT(field(window_line(3, 0), " w="), field(window_line(2, 0), " w="));
	}
}

/*
 * Two groups side by side: of four terminals, two selected (SelectKey,
 * FocusNextKey, Alt+Shift+N here: Alt+Shift+Right turns a group) make a cascade, the other two selected are put side by
 * side over it, each group with its own arrangement and selection color.
 * A window of the cascade raised (RaiseKey, Alt+Shift+U here) brings both
 * of its windows in front of the other group's, turned until it is the one
 * in front; SelectAllKey on it undoes that group alone (its windows in
 * the theme's selection color). The terminal's
 * tile in the dock brings the groups forward in turn, the cascade still one.
 */
#define FOUR_TERMINALS \
	"spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n" \
	"spawn ../apps/wterm/wterm -geometry 30x6 -e sleep 30\nwaitwindow\n" \
	"spawn ../apps/wterm/wterm -geometry 35x7 -e sleep 30\nwaitwindow\n" \
	"spawn ../apps/wterm/wterm -geometry 25x5 -e sleep 30\nwaitwindow\necho ---\nwindows\n" \
	"key alt+shift+s\nkey alt+shift+n\nkey alt+shift+s\nkey alt+shift+c\nwait 400\necho ---\nwindows\n" \
	"key alt+shift+n\nkey alt+shift+s\nkey alt+shift+n\nkey alt+shift+s\nkey alt+shift+v\nwait 400\n" \
	"echo ---\nwindows\n"

static void testTwoGroups(void)
{
	static const char *const right = "key alt+shift+n\n";
	char script[2048];
	int i, n, rights = -1;

	usePrefs("{ RaiseKey = \"Alt+Shift+U\"; FocusNextKey = \"Alt+Shift+N\"; GroupSelectionColors = YES; }\n");
	/* which press of FocusNextKey reaches a window of the cascade (under the other group) */
	CHECK_INT(run(FOUR_TERMINALS "key alt+shift+n\nwait 100\necho ---\nwindows\n"
		      "key alt+shift+n\nwait 100\necho ---\nwindows\n"
		      "key alt+shift+n\nwait 100\necho ---\nwindows\n"
		      "key alt+shift+n\nwait 100\necho ---\nwindows\n"), 0);
	/* each group its own arrangement: side by side on top, the cascade under it */
	for (i = 0; i < 4; i++)
		CHECK(strstr(window_line(3, i), " selected") != NULL);
	CHECK_INT(field(window_line(3, 0), " y="), field(window_line(3, 1), " y="));
	CHECK(field(window_line(3, 2), " y=") != field(window_line(3, 3), " y="));
	CHECK_INT(field(window_line(3, 2), " w="), field(window_line(3, 3), " w="));
	/* each group its own selection color, the theme's at another hue: two of them, apart */
	CHECK(field(window_line(3, 0), " color=") > 0);
	CHECK_INT(field(window_line(3, 0), " color="), field(window_line(3, 1), " color="));
	CHECK(field(window_line(3, 2), " color=") > 0);
	CHECK_INT(field(window_line(3, 2), " color="), field(window_line(3, 3), " color="));
	CHECK(field(window_line(3, 0), " color=") != field(window_line(3, 2), " color="));
	/* the same sequence every time: the first group made (the cascade) its first color, the next the second */
	CHECK_INT(field(window_line(3, 2), " color="), 1);
	CHECK_INT(field(window_line(3, 0), " color="), 2);
	for (n = 0; n < 4 && rights < 0; n++)
		for (i = 2; i < 4; i++)
			if (strstr(window_line(4 + n, i), " focused"))
				rights = n + 1;
	CHECK(rights > 0);
	if (rights > 0) {
		snprintf(script, sizeof(script), FOUR_TERMINALS "%s%s%s%skey alt+shift+u\nwait 200\necho ---\nwindows\n"
			 "key alt+shift+a\nwait 200\necho ---\nwindows\n",
			 right, rights > 1 ? right : "", rights > 2 ? right : "", rights > 3 ? right : "");
		CHECK_INT(run(script), 0);
		/* the cascade's two in front, the side by side ones behind them */
		CHECK(strstr(window_line(4, 0), " focused") != NULL);
		CHECK(field(window_line(4, 0), " y=") != field(window_line(4, 1), " y="));
		CHECK_INT(field(window_line(4, 0), " w="), field(window_line(4, 1), " w="));
		CHECK_INT(field(window_line(4, 2), " y="), field(window_line(4, 3), " y="));
		/* SelectAllKey on it: its group undone, still selected in the theme's color (none of its own);
		 * the other group still selected, of its color */
		for (i = 0; i < 2; i++) {
			CHECK(strstr(window_line(5, i), " selected") != NULL);
			CHECK_INT(field(window_line(5, i), " color="), 0);
			CHECK(strstr(window_line(5, 2 + i), " selected") != NULL);
			CHECK(field(window_line(5, 2 + i), " color=") > 0);
		}
	}
	/* the terminal's tile in the dock, clicked again and again: the groups in front in turn, the
	 * cascade a cascade (the terminal in front of it, the other a step behind), the window on top
	 * focused */
	CHECK_INT(run(FOUR_TERMINALS "move 992 288\nclick\nwait 400\necho ---\nwindows\n"
		      "click\nwait 400\necho ---\nwindows\nclick\nwait 400\necho ---\nwindows\n"
		      "click\nwait 400\necho ---\nwindows\n"), 0);
	{
		int cascades = 0, sides = 0;

		for (n = 4; n < 8; n++) {
			const char *a = window_line(n, 0), *b = window_line(n, 1);

			CHECK(strstr(a, " focused") != NULL);
			CHECK_INT(field(a, " color="), field(b, " color="));
			if (field(a, " y=") == field(b, " y=")) {
				sides++;
			} else {
				cascades++;
				CHECK(field(a, " y=") > field(b, " y="));	/* in front: the lower step */
				CHECK_INT(field(a, " w="), field(b, " w="));
			}
			if (n > 4)	/* the other group each time */
				CHECK(field(a, " color=") != field(window_line(n - 1, 0), " color="));
		}
		CHECK_INT(cascades, 2);
		CHECK_INT(sides, 2);
	}
	/* ShuffleGroupColorsKey (Alt+Shift+K), twice: the focused window's group (on top) the next color
	 * each time, the other group's as it was, never the same */
	CHECK_INT(run(FOUR_TERMINALS "key alt+shift+k\nwait 200\necho ---\nwindows\n"
		      "key alt+shift+k\nwait 200\necho ---\nwindows\n"), 0);
	for (n = 4; n < 6; n++) {
		CHECK(field(window_line(n, 0), " color=") > 0);
		CHECK(field(window_line(n, 2), " color=") > 0);
		CHECK_INT(field(window_line(n, 0), " color="), field(window_line(n, 1), " color="));
		CHECK_INT(field(window_line(n, 2), " color="), field(window_line(n, 3), " color="));
		CHECK(field(window_line(n, 0), " color=") != field(window_line(n, 2), " color="));
		CHECK(field(window_line(n, 0), " color=") != field(window_line(n - 1, 0), " color="));
		CHECK(strstr(window_line(n, 0), " focused") != NULL);
		CHECK_INT(field(window_line(n, 2), " color="), field(window_line(n - 1, 2), " color="));
	}
	endPrefs();
}

/*
 * Side by side, the two windows held with Alt: the first button carries
 * the left one over the right, they change places; the third button by the
 * left one's right edge moves the line between them, the right one
 * narrower, both still filling the room up to the dock's column.
 */
static void testGridGroup(void)
{
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+a\nkey alt+shift+v\nwait 600\necho ---\nwindows\n"
		      "move 200 300\nkeydown Alt_L\npress\nmove 220 300\nmove 700 300\nrelease\nkeyup Alt_L\n"
		      "wait 600\necho ---\nwindows\n"
		      "move 400 300\nkeydown Alt_L\npress right\nmove 420 300\nmove 600 300\nrelease right\nkeyup Alt_L\n"
		      "wait 800\necho ---\nwindows\n"), 0);
	{
		const char *l2 = window_line(2, 0), *r2 = window_line(2, 1), *l4 = window_line(4, 0), *r4 = window_line(4, 1);
		const char *t;

		if (field(l2, " fx=") > field(r2, " fx=")) {
			t = l2;
			l2 = r2;
			r2 = t;
		}
		/* changed places: the window carried (raised by the click, the first line) at the right
		 * place, the other at the left one */
		CHECK_INT(field(window_line(3, 0), " fx="), field(r2, " fx="));
		CHECK_INT(field(window_line(3, 1), " fx="), field(l2, " fx="));
		if (field(l4, " fx=") > field(r4, " fx=")) {
			t = l4;
			l4 = r4;
			r4 = t;
		}
		/* the line moved 200 pixels right, 2 pixels between them, the room still filled */
		CHECK(abs(field(l4, " fw=") - (field(l2, " fw=") + 200)) <= 2);
		CHECK_INT(field(r4, " fx=") - (field(l4, " fx=") + field(l4, " fw=")), 2);
		CHECK_INT(field(r4, " fx=") + field(r4, " fw="), 960);
	}
}

/*
 * Side by side by the keys: the focused window (the second, at the right)
 * ArrangeMoveLeftKey (Alt+Shift+Left) carries to the left place, the other
 * coming to the right; ArrangeGrowKey (Alt+Shift+plus) makes it wider, the
 * other narrower, the room still filled; ArrangeShrinkKey (Alt+Shift+minus)
 * gives that back; FocusWindowRightKey (Alt+Right) focuses the window at
 * the right.
 */
static void testGridKeys(void)
{
	usePrefs("{ ArrangeAnimationTime = 0; }\n");
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+a\nkey alt+shift+v\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+Left\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+plus\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+minus\nwait 600\necho ---\nwindows\n"
		      "key alt+Right\nwait 200\necho ---\nwindows\n"), 0);
	endPrefs();
	{
		const char *f2, *o2, *f, *o;
		int s, i;

		/* the focused one at the right */
		f2 = strstr(window_line(2, 0), " focused") ? window_line(2, 0) : window_line(2, 1);
		o2 = f2 == window_line(2, 0) ? window_line(2, 1) : window_line(2, 0);
		CHECK(field(f2, " fx=") > field(o2, " fx="));
		for (s = 3; s <= 5; s++) {
			f = strstr(window_line(s, 0), " focused") ? window_line(s, 0) : window_line(s, 1);
			o = f == window_line(s, 0) ? window_line(s, 1) : window_line(s, 0);
			/* at the left place now, the other at the right one; the room still filled */
			CHECK_INT(field(f, " fx="), field(o2, " fx="));
			CHECK_INT(field(o, " fx=") + field(o, " fw="), 960);
			CHECK_INT(field(o, " fx=") - (field(f, " fx=") + field(f, " fw=")), 2);
			if (s == 4)	/* wider: a twentieth of the room, give or take the terminal's cells */
				CHECK(field(f, " fw=") > field(o2, " fw=") + 20);
			if (s != 4)
				CHECK(abs(field(f, " fw=") - field(o2, " fw=")) <= 16);
		}
		/* the focus to the window at the right */
		for (i = 0; i < 2; i++)
			if (strstr(window_line(6, i), " focused"))
				CHECK(field(window_line(6, i), " fx=") > field(o2, " fx="));
		CHECK(strstr(window_line(6, 0), " focused") || strstr(window_line(6, 1), " focused"));
	}
}

/*
 * A cascade by the keys: cascaded, its steps fill the room, the window at
 * the last step reaching the far corner; ArrangeShrinkKey (Alt+Shift+minus)
 * makes both windows smaller, still of one size, each at its step;
 * ArrangeGrowKey (Alt+Shift+plus) gives that back.
 */
static void testCascadeResizeKeys(void)
{
	int i, right = 0;

	usePrefs("{ ArrangeAnimationTime = 0; }\n");
	CHECK_INT(run(TWO_TERMINALS
		      "key alt+shift+a\nkey alt+shift+c\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+minus\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+plus\nwait 600\necho ---\nwindows\n"), 0);
	endPrefs();
	for (i = 0; i < 2; i++) {
		const char *a = window_line(2, i);

		if (field(a, " fx=") + field(a, " fw=") > right)
			right = field(a, " fx=") + field(a, " fw=");
	}
	/* the far corner reached, give or take the terminal's cells */
	CHECK(right <= 960 && right >= 960 - 24);
	for (i = 0; i < 2; i++) {
		const char *a = window_line(2, i), *b = window_line(3, i), *c = window_line(4, i);

		/* smaller by a twentieth of the room, give or take the terminal's cells; at the same step */
		CHECK(field(b, " w=") < field(a, " w=") - 20);
		CHECK(field(b, " h=") < field(a, " h=") - 10);
		CHECK_INT(field(b, " x="), field(a, " x="));
		CHECK_INT(field(b, " y="), field(a, " y="));
		CHECK(abs(field(c, " w=") - field(a, " w=")) <= 16);
		CHECK(abs(field(c, " h=") - field(a, " h=")) <= 24);
	}
	CHECK(abs(field(window_line(3, 0), " w=") - field(window_line(3, 1), " w=")) <= 16);
}

/*
 * Three windows in a grid: the larger one at the bottom; ArrangeGridSideKey
 * (Alt+Shift+R) once, the incomplete row turned to a column at the left,
 * one window its whole height, the other two one over the other at the
 * right; again, at the top, one window the whole width over the other two
 * side by side.
 */
static void testGridSide(void)
{
	int s;

	usePrefs("{ ArrangeAnimationTime = 0; }\n");
	CHECK_INT(run(TWO_TERMINALS "spawn ../apps/wterm/wterm -geometry 35x7 -e sleep 30\nwaitwindow\n"
		      "key alt+shift+a\nkey alt+shift+g\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+r\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+r\nwait 600\necho ---\nwindows\n"), 0);
	endPrefs();
	for (s = 0; s < 3; s++) {
		int column = s == 1;	/* at the left: heights differ; at the bottom and the top: widths */
		const char *w[3];
		int big = -1, i;

		for (i = 0; i < 3; i++)
			w[i] = window_line(2 + s, i);
		for (i = 0; i < 3; i++)
			if (column ? field(w[i], " h=") > field(w[(i + 1) % 3], " h=") + 40
				   : field(w[i], " fw=") > field(w[(i + 1) % 3], " fw=") + 40)
				big = i;
		CHECK(big >= 0);
		if (big < 0)
			continue;
		{
			const char *a = w[(big + 1) % 3], *b = w[(big + 2) % 3];

			if (s == 0) {	/* at the bottom, the two over it in one row */
				CHECK(field(w[big], " y=") > field(a, " y="));
				CHECK_INT(field(a, " y="), field(b, " y="));
			} else if (s == 1) {	/* at the left, the two at its right in one column */
				CHECK(field(w[big], " fx=") < field(a, " fx="));
				CHECK_INT(field(a, " fx="), field(b, " fx="));
				CHECK(field(a, " y=") != field(b, " y="));
			} else {	/* at the top, the two under it in one row */
				CHECK(field(w[big], " y=") < field(a, " y="));
				CHECK_INT(field(a, " y="), field(b, " y="));
				CHECK(field(a, " fx=") != field(b, " fx="));
			}
		}
	}
}

/* the two windows of a listing, left one first */
static void left_first(int listing, const char **l, const char **r)
{
	*l = window_line(listing, 0);
	*r = window_line(listing, 1);
	if (field(*l, " fx=") > field(*r, " fx=")) {
		const char *t = *l;

		*l = *r;
		*r = t;
	}
}

/*
 * A window of a side by side group maximized (MaximizeKey) fills the room
 * by itself, the other where it was; maximized no more, both as the group
 * had them, still of it (its color).
 */
static void testGridMaximized(void)
{
	const char *l2, *r2, *l4, *r4;

	usePrefs("{ MaximizeKey = \"Alt+Shift+M\"; ArrangeAnimationTime = 0; GroupSelectionColors = YES; }\n");
	CHECK_INT(run(TWO_TERMINALS "key alt+shift+a\nkey alt+shift+v\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+m\nwait 600\necho ---\nwindows\n"
		      "key alt+shift+m\nwait 600\necho ---\nwindows\n"), 0);
	endPrefs();
	left_first(2, &l2, &r2);
	left_first(4, &l4, &r4);
	/* maximized: the focused one (on top) wider than its place */
	CHECK(field(window_line(3, 0), " w=") > field(r2, " w=") + 100);
	CHECK_INT(field(l4, " fx="), field(l2, " fx="));
	CHECK_INT(field(l4, " fw="), field(l2, " fw="));
	CHECK_INT(field(r4, " fx="), field(r2, " fx="));
	CHECK_INT(field(r4, " fw="), field(r2, " fw="));
	CHECK_INT(field(r4, " y="), field(r2, " y="));
	CHECK(field(l4, " color=") > 0);
	CHECK_INT(field(l4, " color="), field(r4, " color="));
}

/*
 * The two windows selected, dragged together with Alt until the right edge
 * of the pair is 10 pixels from the room's (the dock's column at 960):
 * GroupAttraction (16 by default) pulls them to it; 0, they stay there.
 */
static void testGroupAttraction(void)
{
	static const char *const prefs[] = { "{ }\n", "{ GroupAttraction = 0; }\n" };
	char script[1200];
	int right = 0, px, py, dx, k, i;

	CHECK_INT(run(TWO_TERMINALS), 0);
	for (i = 0; i < 2; i++) {
		const char *w = window_line(1, i);

		if (field(w, " fx=") + field(w, " fw=") > right)
			right = field(w, " fx=") + field(w, " fw=");
	}
	px = field(window_line(1, 0), " x=") + 30;	/* inside the window on top */
	py = field(window_line(1, 0), " y=") + 30;
	dx = 950 - right;
	snprintf(script, sizeof(script),
		 TWO_TERMINALS "key alt+shift+a\nwait 200\nmove %d %d\nkeydown Alt_L\npress\nmove %d %d\n"
			       "move %d %d\nrelease\nkeyup Alt_L\nwait 400\necho ---\nwindows\n",
		 px, py, px + 6, py, px + dx, py);
	for (k = 0; k < 2; k++) {
		int now = 0;

		usePrefs(prefs[k]);
		CHECK_INT(run(script), 0);
		endPrefs();
		for (i = 0; i < 2; i++) {
			const char *w = window_line(2, i);

			if (field(w, " fx=") + field(w, " fw=") > now)
				now = field(w, " fx=") + field(w, " fw=");
		}
		CHECK_INT(now, k == 0 ? 960 : 950);
	}
}

/*
 * FocusMode sloppy: the pointer over the window behind gives it the
 * keyboard without raising it; RaiseDelay raises it after a while.
 */
static void testSloppyFocus(void)
{
	int bx, by, bw, fx, fy;
	char script[1200];

	CHECK_INT(run(TWO_TERMINALS), 0);
	/* the window behind (wider): a point of it right of the one in front */
	bx = field(window_line(1, 1), " x=");
	by = field(window_line(1, 1), " y=");
	bw = field(window_line(1, 1), " w=");
	fx = field(window_line(1, 0), " x=") + field(window_line(1, 0), " w=");
	fy = field(window_line(1, 0), " y=");
	CHECK(bx + bw - 6 > fx || by + 30 < fy);
	snprintf(script, sizeof(script), TWO_TERMINALS "move %d %d\nwait 300\necho ---\nwindows\nwait 700\necho ---\nwindows\n",
		 bx + bw - 6 > fx ? bx + bw - 6 : bx + 20, bx + bw - 6 > fx ? by + 60 : by + 22);
	usePrefs("{ ClipBehaviors = (FloatOnTop); FocusMode = sloppy; RaiseDelay = 500; }\n");
	CHECK_INT(run(script), 0);
	endPrefs();
	/* focused where it is: still second in the stack */
	CHECK_INT(field(window_line(2, 1), " w="), bw);
	CHECK(strstr(window_line(2, 1), "focused") != NULL);
	/* after RaiseDelay: on top */
	CHECK_INT(field(window_line(3, 0), " w="), bw);
	CHECK(strstr(window_line(3, 0), "focused") != NULL);
}

/*
 * Window Handling: OpaqueMove NO moves an outline, the window goes there
 * at the release; EdgeResistance holds it at the left edge of the screen;
 * WindowPlacement smart puts the second window clear of the first.
 */
static void testWindowHandling(void)
{
	char script[1600];
	int x0, y0, px, py;

	usePrefs("{ ClipBehaviors = (FloatOnTop); OpaqueMove = NO; EdgeResistance = 40; WindowPlacement = smart; }\n");
	CHECK_INT(run(TWO_TERMINALS), 0);
	{
		const char *first = window_line(1, 1), *second = window_line(1, 0);

		/* smart: the second one clear of the first */
		CHECK(field(second, " x=") >= field(first, " x=") + field(first, " w=") ||
		      field(second, " y=") >= field(first, " y=") + field(first, " h="));
		x0 = field(second, " x=");
		y0 = field(second, " y=");
	}
	px = x0 + 40;
	py = y0 + 60;
	snprintf(script, sizeof(script), TWO_TERMINALS
		 "move %d %d\nkeydown Alt_L\npress\nmove %d %d\nmove %d %d\nwait 100\necho ---\nwindows\n"
		 "release\nkeyup Alt_L\nwait 100\necho ---\nwindows\n"
		 "keydown Alt_L\npress\nmove %d %d\nmove %d %d\nrelease\nkeyup Alt_L\nwait 100\necho ---\nwindows\n",
		 px, py, px - 50, py + 20, px - 100, py + 80, px - 100 - 50, py + 80, px - 100 - x0 - 30, py + 80);
	CHECK_INT(run(script), 0);
	endPrefs();
	/* while dragging: where it was */
	CHECK_INT(field(window_line(2, 0), " x="), x0);
	CHECK_INT(field(window_line(2, 0), " y="), y0);
	/* let go: where the outline was */
	CHECK_INT(field(window_line(3, 0), " x="), x0 - 100);
	CHECK_INT(field(window_line(3, 0), " y="), y0 + 80);
	/* pushed 30 pixels past the left edge (less than 40): held at it */
	CHECK_INT(field(window_line(4, 0), " fx="), 0);
}

/* HotCorners: the pointer resting in the top left corner runs its action, once */
/*
 * --greeter: the login screen's compositor. Its one program in the middle,
 * Mod+drag moving nothing, a right click on the workspace opening no menu
 * (no window comes from it); and when that program ends, Waymaker ends
 * too, long before the script would have.
 */
static void testGreeter(void)
{
	const char *saved = extraArgs;
	time_t start;
	int x0, y0;

	extraArgs = "--greeter '../apps/wterm/wterm -geometry 40x8 -e sleep 30'";
	CHECK_INT(run("wait 900\necho ---\nwindows\n"
		      "move 512 350\nkeydown Alt_L\npress\nmove 560 380\nmove 700 450\nrelease\nkeyup Alt_L\n"
		      "move 20 680\nclick right\nwait 300\nkey alt+Return\nwait 600\necho ---\nwindows\n"), 0);
	x0 = field(window_line(1, 0), " x=");
	y0 = field(window_line(1, 0), " y=");
	CHECK(x0 > 0 && y0 > 0);
	CHECK_INT(field(window_line(2, 0), " x="), x0);
	CHECK_INT(field(window_line(2, 0), " y="), y0);
	CHECK(*window_line(2, 1) == 0);	/* nothing else opened: no menu, no terminal */

	extraArgs = "--greeter true";
	start = time(NULL);
	CHECK_INT(run("wait 8000\n"), 0);
	CHECK(time(NULL) - start < 6);
	extraArgs = saved;
}

/* a login manager that says nothing: the login screen connects to it and shows */
static pid_t silentDaemon(const char *path)
{
	struct sockaddr_un addr;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	pid_t pid;

	if (strlen(path) >= sizeof(addr.sun_path))
		return -1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path));
	unlink(path);
	if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		int c = accept(fd, NULL, NULL);

		(void)c;
		sleep(60);
		_exit(0);
	}
	close(fd);
	return pid;
}

/* where the login is: its window's x in a listing; -1: not there */
static int loginAt(int listing)
{
	int i;

	for (i = 0; i < 4; i++)
		if (strstr(window_line(listing, i), "\"Login\""))
			return field(window_line(listing, i), " x=");
	return -1;
}

/*
 * The login on the primary monitor from the start, whichever of the two it
 * is, at the left or at the right, the monitors dark until then (at boot:
 * announced all at once as they come on) or lit (after a session). The
 * other one with the background alone.
 */
static void testLoginMonitorAtStart(void)
{
	static const char *const holds[] = { "dark", "lit" };
	const char *saved = extraArgs;
	char dir[128], args[900], file[200], text[300];
	int i;

	if (access("../apps/wdm/wdm-greeter", X_OK) != 0)
		return;	/* not built */
	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-start-%ld", (long)getpid());
	for (i = 0; i < 8; i++) {
		int first = i & 1, right = (i >> 1) & 1, x = right ? 1024 : 0, k, other = -1;
		pid_t pid;

		mkdir(dir, 0700);
		snprintf(file, sizeof(file), "%s/WDM", dir);
		writeScript(file, "{ LoginMonitor = Primary; }\n");
		snprintf(file, sizeof(file), "%s/passwd", dir);
		writeScript(file, "ana:x:1000:1000:Ana Souza:/home/ana:/bin/bash\n");
		snprintf(file, sizeof(file), "%s/socket", dir);
		pid = silentDaemon(file);
		CHECK(pid > 0);
		snprintf(text, sizeof(text), "{ \"HEADLESS-%d\" = { X = %d; Y = 0; Primary = YES; }; \"HEADLESS-%d\" = { X = %d; Y = 0; }; }\n",
			 first ? 1 : 2, x, first ? 2 : 1, 1024 - x);
		snprintf(file, sizeof(file), "%s/displays", dir);
		writeScript(file, text);
		setenv("WAYMAKER_DISPLAYS", file, 1);
		setenv("WAYMAKER_TEST_HOLD", holds[i >> 2], 1);
		snprintf(args, sizeof(args), "--outputs 2 --greeter 'env WDM_SOCKET=%s/socket WDM_CONFIG=%s/WDM WDM_STATE=%s "
			 "WDM_PASSWD=%s/passwd XDG_CACHE_HOME=%s ../apps/wdm/wdm-greeter'", dir, dir, dir, dir, dir);
		extraArgs = args;
		CHECK_INT(run("wait 1200\necho ---\nwindows\n"), 0);
		extraArgs = saved;
		unsetenv("WAYMAKER_TEST_HOLD");
		unsetenv("WAYMAKER_DISPLAYS");
		CHECK_INT(loginAt(1), x);
		for (k = 0; k < 2; k++)
			if (strstr(window_line(1, k), "\"wdm-background\""))
				other = field(window_line(1, k), " x=");
		CHECK_INT(other, 1024 - x);
		if (pid > 0) {
			kill(pid, SIGTERM);
			waitpid(pid, NULL, 0);
		}
		removeTree(dir);
	}
}

/*
 * The login screen (wdm-greeter) and its monitors: the primary one, at the
 * left, plugged in after it came up: the login goes there. The pointer on
 * the other one, back and there again: with LoginMonitor = Pointer the
 * login follows it, with Primary it stays. The primary one unplugged: on the
 * one left. A background on the other monitor always.
 */
static void testLoginMonitor(void)
{
	static const char *const settings[] = { "Primary", "Pointer" };
	const char *saved = extraArgs;
	char dir[128], args[900], file[200], text[200];
	int i;

	if (access("../apps/wdm/wdm-greeter", X_OK) != 0)
		return;	/* not built */
	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-login-%ld", (long)getpid());
	for (i = 0; i < 2; i++) {
		pid_t pid;

		mkdir(dir, 0700);
		snprintf(file, sizeof(file), "%s/WDM", dir);
		snprintf(text, sizeof(text), "{ LoginMonitor = %s; }\n", settings[i]);
		writeScript(file, text);
		snprintf(file, sizeof(file), "%s/passwd", dir);
		writeScript(file, "ana:x:1000:1000:Ana Souza:/home/ana:/bin/bash\n");
		snprintf(file, sizeof(file), "%s/displays", dir);
		writeScript(file, "{ \"HEADLESS-1\" = { X = 1024; Y = 0; }; \"HEADLESS-2\" = { X = 0; Y = 0; Primary = YES; }; }\n");
		snprintf(file, sizeof(file), "%s/socket", dir);
		pid = silentDaemon(file);
		CHECK(pid > 0);
		setenv("WAYMAKER_TEST_HOLD", "1", 1);
		snprintf(file, sizeof(file), "%s/displays", dir);
		setenv("WAYMAKER_DISPLAYS", file, 1);
		snprintf(args, sizeof(args), "--greeter 'env WDM_SOCKET=%s/socket WDM_CONFIG=%s/WDM WDM_STATE=%s WDM_PASSWD=%s/passwd "
			 "XDG_CACHE_HOME=%s ../apps/wdm/wdm-greeter'", dir, dir, dir, dir, dir);
		extraArgs = args;
		CHECK_INT(run("wait 1500\necho ---\nwindows\nplug\nwait 1500\necho ---\nwindows\n"
			      "move 1500 300\nwait 600\necho ---\nwindows\nmove 500 300\nwait 600\necho ---\nwindows\n"
			      "move 1500 300\nwait 600\necho ---\nwindows\nunplug HEADLESS-2\nwait 600\necho ---\nwindows\n"), 0);
		extraArgs = saved;
		unsetenv("WAYMAKER_TEST_HOLD");
		unsetenv("WAYMAKER_DISPLAYS");
		CHECK_INT(loginAt(1), 0);
		CHECK_INT(loginAt(2), 0);
		CHECK(strstr(window_line(2, 1), " x=1024 ") != NULL);	/* the background, on the one that is not primary */
		CHECK_INT(loginAt(3), i == 0 ? 0 : 1024);
		CHECK_INT(loginAt(4), 0);
		CHECK_INT(loginAt(5), i == 0 ? 0 : 1024);
		CHECK_INT(loginAt(6), 0);
		CHECK(*window_line(6, 1) == 0);
		if (pid > 0) {
			kill(pid, SIGTERM);
			waitpid(pid, NULL, 0);
		}
		removeTree(dir);
	}
}

static void testHotCorners(void)
{
	char text[700], done[300];
	FILE *f;
	int lines = 0;

	snprintf(done, sizeof(done), "/tmp/waymaker-test-corner-%ld", (long)getpid());
	snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); HotCorners = YES; HotCornerDelay = 200; HotCornerActions = "
		 "(\"echo x >> '%s'\", None, None, None); }\n", done);
	usePrefs(text);
	CHECK_INT(run("move 500 300\nwait 300\nmove 1 1\nmove 0 0\nwait 600\nmove 2 1\nwait 400\n"
		      "move 500 300\nwait 100\n"), 0);
	endPrefs();
	f = fopen(done, "r");
	CHECK(f != NULL);
	while (f && fgets(text, sizeof(text), f))
		lines++;
	if (f)
		fclose(f);
	CHECK_INT(lines, 1);	/* once while it stayed in the corner */
	unlink(done);
}

/*
 * Two monitors, HotCornerMonitors = Every: the corners on the edge between
 * them run their action too, the pointer flicked at them from any side (it
 * is held there), straight or aslant; and the outer ones of the second.
 */
static void testHotCornersMonitors(void)
{
	static const struct { const char *moves, *corners; } flicks[] = {
		{ "move 1300 1\nrmove -600 0\n", "0" },
		{ "move 1200 170\nrmove -600 -600\n", "0" },
		{ "move 1200 520\nrmove -600 600\n", "2" },
		{ "move 800 170\nrmove 600 -600\n", "1" },
		{ "move 800 520\nrmove 600 600\n", "3" },
		{ "move 1900 100\nrmove 600 -600\n", "1" },
		{ "move 1900 600\nrmove 600 600\n", "3" },
		/* the same corner of both monitors, one right after the other */
		{ "move 1 1\nwait 500\nmove 1025 1\n", "00" },
		/* its action ran: pushed on it goes over */
		{ "move 1300 1\nrmove -600 0\nwait 500\nrmove -300 0\nwait 100\nrmove -300 0\n", "0" },
		/* away from the corners: straight over, none */
		{ "move 1300 350\nrmove -600 0\n", "" },
	};
	char text[1200], script[300], done[200];
	size_t i, n;
	FILE *f;

	snprintf(done, sizeof(done), "/tmp/waymaker-test-corners-%ld", (long)getpid());
	snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); HotCornerDelay = 200; HotCornerMonitors = Every; "
		 "HotCornerActions = (\"printf 0 >> '%s'\", \"printf 1 >> '%s'\", \"printf 2 >> '%s'\", \"printf 3 >> '%s'\"); }\n",
		 done, done, done, done);
	extraArgs = "--outputs 2";
	for (i = 0; i < sizeof(flicks) / sizeof(flicks[0]); i++) {
		char ran[32] = "";

		usePrefs(text);
		snprintf(script, sizeof(script), "move 500 350\nwait 200\n%swait 600\n", flicks[i].moves);
		CHECK_INT(run(script), 0);
		endPrefs();
		if ((f = fopen(done, "r")) != NULL) {
			n = fread(ran, 1, sizeof(ran) - 1, f);
			ran[n] = 0;
			fclose(f);
		}
		unlink(done);
		CHECK_STR(ran, flicks[i].corners);
	}
	extraArgs = "";
}

/*
 * A window dragged by its title bar to the top left corner (the workspace
 * map there by default) and let go over the second workspace of the map:
 * it goes there, back where it was. Then its miniature carried back to the
 * first workspace from the map, opened again from the corner.
 */
static void testDragToWorkspaceMap(void)
{
	/* with WindowSnapping the corners are the window's: the map opens for one only without it (hotcorners.c) */
	usePrefs("{ ClipBehaviors = (FloatOnTop); HotCornerDelay = 200; WindowSnapping = NO; WorkspaceCount = 2; }\n");
	/* to the second of two workspaces and back; the map, 1024x700, two cells: the second at
	 * x 519..699, y about 277..400 */
	CHECK_INT(run("keydown Alt_L\nkey 2\nkeyup Alt_L\nwait 100\nkeydown Alt_L\nkey 1\nkeyup Alt_L\n"
		      "spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"
		      "move 250 42\npress\nmove 200 100\nmove 1 1\nmove 0 0\nwait 500\n"
		      "move 400 300\nmove 600 330\nwait 100\nrelease\nwait 300\necho ---\nwindows\n"
		      /* the map still open: the window's miniature in the second cell, to the first */
		      "move 560 295\npress\nmove 530 295\nmove 400 300\nwait 100\nrelease\nwait 300\n"
		      "key Escape\nwait 100\necho ---\nwindows\n"), 0);
	endPrefs();
	{
		const char *before = window_line(1, 0), *after = window_line(2, 0), *back = window_line(3, 0);

		CHECK_INT(field(before, " ws="), 0);
		CHECK_INT(field(after, " ws="), 1);
		CHECK_INT(field(after, " x="), field(before, " x="));
		CHECK_INT(field(after, " y="), field(before, " y="));
		CHECK_INT(field(back, " ws="), 0);
	}
}

/* WorkspaceBorder: a maximized window leaves the border free */
static void testWorkspaceBorder(void)
{
	usePrefs("{ ClipBehaviors = (FloatOnTop); WorkspaceBorder = AllDirections; WorkspaceBorderSize = 20; MaximizeKey = \"Control+Shift+F3\"; }\n");
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\nkey ctrl+shift+F3\nwait 300\n"
		      "echo ---\nwindows\n"), 0);
	endPrefs();
	CHECK(strstr(window_line(1, 0), "maximized") != NULL);
	CHECK_INT(field(window_line(1, 0), " x="), 20);
	CHECK_INT(field(window_line(1, 0), " y="), 20);
}

/* SaveSessionOnExit: the applications that run are written down when Waymaker quits */
static void testSaveSession(void)
{
	char path[400], text[512] = "";
	FILE *f;

	usePrefs("{ ClipBehaviors = (FloatOnTop); SaveSessionOnExit = YES; }\n");
	snprintf(path, sizeof(path), "%s/waymaker/session", prefsDir);
	CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n"), 0);
	f = fopen(path, "r");
	CHECK(f != NULL);
	if (f) {
		size_t n = fread(text, 1, sizeof(text) - 1, f);

		text[n] = 0;
		fclose(f);
	}
	CHECK(strstr(text, "wterm") != NULL);
	unlink(path);
	endPrefs();
}

/* an entry of the wterm of this tree, in the preferences' folder made the user's data: the
 * session opens again what has one, and Waymaker may not be installed */
static void useTerminalEntry(void)
{
	char path[400], cwd[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/applications", prefsDir);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/applications/wterm.desktop", prefsDir);
	if (getcwd(cwd, sizeof(cwd)) == NULL || (f = fopen(path, "w")) == NULL)
		return;
	fprintf(f, "[Desktop Entry]\nType=Application\nName=WTerm\nExec=\"%s/../apps/wterm/wterm\"\n", cwd);
	fclose(f);
	setenv("XDG_DATA_HOME", prefsDir, 1);
}

/*
 * The Exit panel's "Save the session" (ExitKey): checked and confirmed,
 * the applications that run are written down there and SaveSessionOnExit
 * kept on; the next run opens them again and the panel starts checked:
 * unchecked and confirmed, the session is forgotten and the choice kept off.
 */
static void testExitSaveSession(void)
{
	char path[400], text[512];
	/* the switch's text at the left of the panel (the built-in fonts), Return the panel's Exit */
	static const char *leave = "key alt+shift+e\nwait 600\nmove 400 423\nclick\nwait 200\nkey Return\nwait 1000\n";
	char script[512], *dataHome = getenv("XDG_DATA_HOME") ? strdup(getenv("XDG_DATA_HOME")) : NULL;

	usePrefs("{ ClipBehaviors = (FloatOnTop); ExitKey = \"Mod+Shift+E\"; }\n");
	useTerminalEntry();
	snprintf(path, sizeof(path), "%s/waymaker/session", prefsDir);
	snprintf(script, sizeof(script), "spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\n%s", leave);
	CHECK_INT(run(script), 0);
	read_text(path, text, sizeof(text));
	CHECK(strstr(text, "wterm") != NULL);
	read_text(prefsFile, text, sizeof(text));
	CHECK(strstr(text, "SaveSessionOnExit = YES") != NULL);
	/* opened again; the switch checked: a click unchecks it */
	snprintf(script, sizeof(script), "wait 1500\necho ---\nwindows\n%s", leave);
	CHECK_INT(run(script), 0);
	CHECK(strstr(window_line(1, 0), "app_id=wterm") != NULL);
	CHECK(access(path, F_OK) != 0);
	read_text(prefsFile, text, sizeof(text));
	CHECK(strstr(text, "SaveSessionOnExit = NO") != NULL);
	if (dataHome)
		setenv("XDG_DATA_HOME", dataHome, 1);
	else
		unsetenv("XDG_DATA_HOME");
	free(dataHome);
	endPrefs();
}

/*
 * Waymaker nested in Waymaker: its window closed with the X of its title
 * bar (moved from under the Clip first), it quits instead of running on
 * with nothing on the screen.
 */
static void testNestedWindowClosed(void)
{
	char pidFile[256], outFile[256], script[1600], text[32] = "";
	FILE *f;

	snprintf(pidFile, sizeof(pidFile), "/tmp/waymaker-test-nested-%ld.pid", (long)getpid());
	snprintf(outFile, sizeof(outFile), "/tmp/waymaker-test-nested-%ld.out", (long)getpid());
	snprintf(script, sizeof(script),
		 "spawn sh -c 'echo $$ > %s; exec ./waymaker -s \"sleep 30\" > /dev/null 2>&1'\n"
		 "wait 2500\n"
		 "move 400 12\nwait 200\npress\nmove 400 100\nmove 420 212\nwait 200\nrelease\nwait 300\n"
		 "move 12 212\nwait 300\npress\nwait 200\nrelease\nwait 2000\n"
		 "spawn sh -c 'if kill -0 $(cat %s) 2>/dev/null; then echo alive > %s; else echo gone > %s; fi'\n"
		 "wait 500\n", pidFile, pidFile, outFile, outFile);
	CHECK_INT(run(script), 0);
	f = fopen(outFile, "r");
	if (f) {
		if (fgets(text, sizeof(text), f) == NULL)
			text[0] = 0;
		fclose(f);
	}
	CHECK(strncmp(text, "gone", 4) == 0);
	f = fopen(pidFile, "r");
	if (f) {
		long pid = 0;

		if (fscanf(f, "%ld", &pid) == 1 && pid > 0 && kill((pid_t)pid, 0) == 0)
			kill((pid_t)pid, SIGTERM);	/* this test's own instance only, by its pid */
		fclose(f);
	}
	unlink(pidFile);
	unlink(outFile);
}

/* MarkSetKey then a key names the window; FocusPrevKey sends it under; MarkJumpKey and the key bring it back */
static void testMarksAndFocus(void)
{
	char dir[256], sub[300], prefs[320];
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-marks-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	f = fopen(prefs, "w");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fputs("{ ClipBehaviors = (FloatOnTop); MarkSetKey = \"Control+Shift+F5\"; FocusPrevKey = \"Control+Shift+F6\";"
	      " MarkJumpKey = \"Control+Shift+F7\"; KeepOnTopKey = \"Control+Shift+F4\";"
	      " CirculateRaise = YES; }\n", f);
	fclose(f);
	configHome = dir;
	CHECK_INT(run(TWO_TERMINALS
		      "key ctrl+shift+F5\nkey m\nkey ctrl+shift+F6\nwait 300\necho ---\nwindows\n"
		      "key ctrl+shift+F7\nkey m\nwait 300\necho ---\nwindows\n"
		      "key ctrl+shift+F4\nwait 200\necho ---\nwindows\n"), 0);
	configHome = plainHome;
	{
		int small = field(window_line(1, 0), " w=");

		/* FocusPrev: the other one in front with the focus */
		CHECK(field(window_line(2, 0), " w=") != small);
		CHECK(strstr(window_line(2, 0), "focused") != NULL);
		/* the mark m: the first one back in front */
		CHECK_INT(field(window_line(3, 0), " w="), small);
		CHECK(strstr(window_line(3, 0), "focused") != NULL);
		/* KeepOnTop */
		CHECK(strstr(window_line(4, 0), "ontop") != NULL);
	}
	unlink(prefs);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* the protocols Waymaker serves, as a client sees them (tests/wlglobals) */
static void testGlobals(void)
{
	char file[256], script[400], text[4096];
	size_t n = 0;
	FILE *f;

	snprintf(file, sizeof(file), "/tmp/waymaker-test-globals-%ld", (long)getpid());
	snprintf(script, sizeof(script), "spawn ./tests/wlglobals > %s\nwait 800\n", file);
	CHECK_INT(run(script), 0);
	f = fopen(file, "r");
	CHECK(f != NULL);
	if (f) {
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
	}
	text[n] = 0;
	unlink(file);
	CHECK(strstr(text, "xdg_wm_base ") != NULL);
	CHECK(strstr(text, "zwp_pointer_constraints_v1 ") != NULL);
	CHECK(strstr(text, "zwp_relative_pointer_manager_v1 ") != NULL);
	CHECK(strstr(text, "zwlr_layer_shell_v1 ") != NULL);
	CHECK(strstr(text, "zwlr_screencopy_manager_v1 ") != NULL);
	CHECK(strstr(text, "ext_image_copy_capture_manager_v1 ") != NULL);
	CHECK(strstr(text, "zxdg_output_manager_v1 ") != NULL);
	CHECK(strstr(text, "zwp_keyboard_shortcuts_inhibit_manager_v1 ") != NULL);
	CHECK(strstr(text, "xdg_session_manager_v1 ") != NULL);
}

/* a file a client of the tests wrote, in text (empty when there is none) */
static void read_text(const char *file, char *text, size_t size)
{
	FILE *f = fopen(file, "r");
	size_t n = 0;

	if (f) {
		n = fread(text, 1, size - 1, f);
		fclose(f);
	}
	text[n] = 0;
}

/*
 * xdg-session-management: a window moved, its program quit; run again with
 * the identifier of its session (tests/sessionclient), the window restored
 * under the same name comes back where it was, told so (its restored event).
 */
static void testSessionRestore(void)
{
	char first[256], second[256], script[1024], text[512];

	snprintf(first, sizeof(first), "/tmp/waymaker-test-session-%ld-1", (long)getpid());
	snprintf(second, sizeof(second), "/tmp/waymaker-test-session-%ld-2", (long)getpid());
	snprintf(script, sizeof(script),
		 "spawn ./tests/sessionclient -t S1 -q 2500 > %s\nwait 800\n"
		 "move 150 100\nkeydown Alt_L\npress\nrmove 200 150\nrelease\nkeyup Alt_L\nwait 300\n"
		 "echo ---\nwindows\nwait 2000\n"
		 "spawn ./tests/sessionclient -t S2 -s $(sed -n 's/^created //p' %s) > %s\nwait 800\n"
		 "echo ---\nwindows\n", first, first, second);
	CHECK_INT(run(script), 0);
	read_text(first, text, sizeof(text));
	CHECK(strncmp(text, "created ", 8) == 0);
	read_text(second, text, sizeof(text));
	CHECK(strstr(text, "restored\n") == text);	/* the session */
	CHECK(strstr(text, "toplevel restored") != NULL);	/* the window */
	unlink(first);
	unlink(second);
	CHECK(strstr(window_line(1, 0), "\"S1\"") != NULL);
	CHECK(strstr(window_line(2, 0), "\"S2\"") != NULL);
	CHECK(field(window_line(1, 0), " x=") > 200);	/* moved from where it opened */
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x="));
	CHECK_INT(field(window_line(2, 0), " y="), field(window_line(1, 0), " y="));
	CHECK_INT(field(window_line(2, 0), " w="), field(window_line(1, 0), " w="));
	CHECK_INT(field(window_line(2, 0), " h="), field(window_line(1, 0), " h="));
}

/*
 * xdg-session-management and workspaces: a window opened on the second
 * workspace, its program quit; back on the first, the program restoring
 * its session gets the window on the second one again, out of sight and
 * without the keyboard (the window shown keeps it), launched anew (reason
 * launch) as recovered or restored (session_restore).
 */
static void testSessionWorkspace(void)
{
	char first[256], script[1400];

	snprintf(first, sizeof(first), "/tmp/waymaker-test-session-ws-%ld", (long)getpid());
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -T A -geometry 40x8 -e sleep 30\nwaitwindow\n"
		 "keydown Alt_L\nkey 2\nkeyup Alt_L\nwait 100\n"
		 "spawn ./tests/sessionclient -t S1 -q 1500 > %s\nwait 800\necho ---\nwindows\nwait 1000\n"
		 "keydown Alt_L\nkey 1\nkeyup Alt_L\nwait 100\n"
		 "spawn ./tests/sessionclient -t S2 -R 3 -s $(sed -n 's/^created //p' %s) -q 1500\nwait 800\n"
		 "echo ---\nwindows\nwait 1000\n"
		 "spawn ./tests/sessionclient -t S3 -R 1 -s $(sed -n 's/^created //p' %s)\nwait 800\n"
		 "echo ---\nwindows\n", first, first, first);
	CHECK_INT(run(script), 0);
	unlink(first);
	CHECK(strstr(window_line(1, 0), "\"S1\"") != NULL);
	CHECK(strstr(window_line(1, 0), " ws=1") != NULL);
	/* restored: on the second workspace, the first one's window still focused */
	CHECK(strstr(window_line(2, 0), "\"S2\"") != NULL);
	CHECK(strstr(window_line(2, 0), " ws=1") != NULL);
	CHECK(strstr(window_line(2, 0), " focused") == NULL);
	CHECK(strstr(window_line(2, 1), " focused") != NULL);
	CHECK_INT(field(window_line(2, 0), " x="), field(window_line(1, 0), " x="));
	/* launched anew: there too */
	CHECK(strstr(window_line(3, 0), "\"S3\"") != NULL);
	CHECK(strstr(window_line(3, 0), " ws=1") != NULL);
	CHECK(strstr(window_line(3, 0), " focused") == NULL);
	CHECK(strstr(window_line(3, 1), " focused") != NULL);
	CHECK_INT(field(window_line(3, 0), " x="), field(window_line(1, 0), " x="));
	CHECK_INT(field(window_line(3, 0), " y="), field(window_line(1, 0), " y="));
}

/*
 * xdg-session-management: a window miniaturized (Alt+M) when its program
 * quit comes back miniaturized, out of sight, the window shown keeping
 * the keyboard; brought back (Alt+Tab), at its place.
 */
static void testSessionMinimized(void)
{
	char first[256], script[1024];

	snprintf(first, sizeof(first), "/tmp/waymaker-test-session-min-%ld", (long)getpid());
	snprintf(script, sizeof(script),
		 "spawn ../apps/wterm/wterm -T A -geometry 40x8 -e sleep 30\nwaitwindow\n"
		 "spawn ./tests/sessionclient -t S1 -q 1500 > %s\nwait 600\nkey alt+m\nwait 300\n"
		 "echo ---\nwindows\nwait 1000\n"
		 "spawn ./tests/sessionclient -t S2 -s $(sed -n 's/^created //p' %s)\nwait 800\n"
		 "echo ---\nwindows\n"
		 "keydown Alt_L\nkey Tab\nwait 100\nkeyup Alt_L\nwait 800\necho ---\nwindows\n", first, first);
	CHECK_INT(run(script), 0);
	unlink(first);
	CHECK(strstr(window_line(1, 1), "\"S1\"") != NULL);
	CHECK(strstr(window_line(1, 1), " minimized") != NULL);
	/* restored miniaturized: A keeps the keyboard */
	CHECK(strstr(window_line(2, 1), "\"S2\"") != NULL);
	CHECK(strstr(window_line(2, 1), " minimized") != NULL);
	CHECK(strstr(window_line(2, 0), " focused") != NULL);
	/* brought back where it was */
	CHECK(strstr(window_line(3, 0), "\"S2\"") != NULL);
	CHECK(strstr(window_line(3, 0), " minimized") == NULL);
	CHECK(strstr(window_line(3, 0), " focused") != NULL);
	CHECK_INT(field(window_line(3, 0), " x="), field(window_line(1, 1), " x="));
	CHECK_INT(field(window_line(3, 0), " y="), field(window_line(1, 1), " y="));
}

/*
 * Two windows of the same program in a cascade group, each remade at once
 * by its program (as GTK does when a title bar of its own is turned on or
 * off): each restored under its name in its session takes its place in
 * the group again, selected, the four steps as they were. A window of no
 * session remade: the same, by the client and the app_id.
 */
static void testSessionRemadeInGroup(void)
{
	static const char *const flags[] = { "", "-x 1" };
	char script[1024];
	int k, i, j;

	for (k = 0; k < 2; k++) {
		snprintf(script, sizeof(script),
			 "spawn ../apps/wterm/wterm -T A -geometry 40x8 -e sleep 30\nwaitwindow\n"
			 "spawn ./tests/sessionclient -t S1 -r 3000 %s\nwait 600\n"
			 "spawn ./tests/sessionclient -t S2 -r %s %s\nwait 600\n"
			 "spawn ../apps/wterm/wterm -T C -geometry 40x8 -e sleep 30\nwaitwindow\n"
			 "key alt+shift+a\nkey alt+shift+c\nwait 500\necho ---\nwindows\n"
			 "wait 3500\necho ---\nwindows\n",
			 flags[k], k == 0 ? "3000" : "2400", flags[k]);
		CHECK_INT(run(script), 0);
		for (i = 0; i < 4; i++) {
			int same = 0;

			CHECK(strstr(window_line(2, i), " selected") != NULL);
			for (j = 0; j < 4; j++)	/* the same steps, whichever window is at each */
				if (field(window_line(2, i), " y=") == field(window_line(1, j), " y=") ||
				    field(window_line(2, i), " y=") == field(window_line(1, j), " y=") - 1 ||
				    field(window_line(2, i), " y=") == field(window_line(1, j), " y=") + 1)
					same = 1;
			CHECK(same);
		}
		for (j = 0, i = 0; i < 4; i++)	/* both remade windows among them */
			if (strstr(window_line(2, i), "\"S1\"") || strstr(window_line(2, i), "\"S2\""))
				j++;
		CHECK_INT(j, 2);
		CHECK(window_line(2, 4)[0] == 0);	/* no fifth window */
	}
}

/* WindowPlacement: center puts a new window in the middle of the usable area, random anywhere inside it */
static void testPlacement(void)
{
	char dir[256], sub[300], file[320];
	const char *modes[2] = { "center", "random" };
	int i;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-place-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(file, sizeof(file), "%s/Waymaker", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	for (i = 0; i < 2; i++) {
		char text[128];
		const char *w;
		int x, y, width;

		snprintf(text, sizeof(text), "{ ClipBehaviors = (FloatOnTop); WindowPlacement = %s; }\n", modes[i]);
		writeScript(file, text);
		configHome = dir;
		CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"), 0);
		configHome = plainHome;
		w = window_line(1, 0);
		x = field(w, " x=");
		y = field(w, " y=");
		width = field(w, " w=");
		CHECK(width > 0);
		/* 1024 wide, less the dock's column of 64 */
		if (i == 0)
			CHECK_INT(x, (960 - width) / 2);
		CHECK(x >= 0 && x + width <= 960 && y >= 0 && y < 700);
	}
	unlink(file);
	removeTree(dir);	/* with what the compositor wrote there */
}

/*
 * The Workspaces Dock fixed to a side, Always on Top: a strip along each
 * side it is against is kept free, both in a corner, with icons or not.
 * Float on Top (the Dock and the Clip): none, the Dock's column neither;
 * nothing said (Auto Raise & Lower) and no icons, the strip along the side
 * it is fixed to only. A
 * window placed in the center goes to the middle of what is left.
 */
static void testClipKeepsPlace(void)
{
	static const struct {
		const char *prefs, *clip, *apps;
		int left, top, right;
	} cases[6] = {
		{ "ClipBehaviors = (OnTop);", "Position = \"0,0\"; Edge = Left;", "\"1,0\"", 64, 64, 64 },
		{ "ClipBehaviors = (OnTop);", "Position = \"400,0\"; Edge = Top;", "\"0,3\"", 0, 64, 64 },
		{ "ClipBehaviors = (OnTop);", "Position = \"400,0\"; Edge = Top;", "\"1,0\"", 0, 64, 64 },
		/* Float on Top, both docks: over the windows, nothing kept free */
		{ "ClipBehaviors = (FloatOnTop); DockBehavior = FloatOnTop;", "Position = \"0,0\"; Edge = Left;", "\"1,0\"",
		  0, 0, 0 },
		/* nothing said: Auto Raise & Lower in the corner, no icons: the side it is fixed to */
		{ "", "Position = \"0,0\"; Edge = Left;", NULL, 64, 0, 64 },
		{ "", "", NULL, 64, 0, 64 },
	};
	char dir[256], sub[300], prefs[320], state[320];
	int i;

	snprintf(dir, sizeof(dir), "/tmp/waymaker-test-clipplace-%ld", (long)getpid());
	snprintf(sub, sizeof(sub), "%s/waymaker", dir);
	snprintf(prefs, sizeof(prefs), "%s/Waymaker", sub);
	snprintf(state, sizeof(state), "%s/WMState", sub);
	mkdir(dir, 0700);
	mkdir(sub, 0700);
	for (i = 0; i < 6; i++) {
		char text[1024];
		const char *w;
		int x, y, width, height, top = cases[i].top;

		/* every case: a column of two under it, the third icon where the case puts it */
		snprintf(text, sizeof(text),
			 "{ Clip = { %s Collapsed = NO; Applications = (\n"
			 "  { Name = one; Command = true; Workspace = 0; Position = \"0,1\"; },\n"
			 "  { Name = two; Command = true; Workspace = 0; Position = \"0,2\"; },\n"
			 "  { Name = three; Command = true; Workspace = 0; Position = %s; }\n"
			 "); }; }\n", cases[i].clip, cases[i].apps ? cases[i].apps : "\"0,1\"");
		if (cases[i].apps == NULL)
			snprintf(text, sizeof(text), "{ Clip = { %s }; }\n", cases[i].clip);
		writeScript(state, text);
		snprintf(text, sizeof(text), "{ WindowPlacement = center; %s }\n", cases[i].prefs);
		writeScript(prefs, text);
		configHome = dir;
		CHECK_INT(run("spawn ../apps/wterm/wterm -geometry 40x8 -e sleep 30\nwaitwindow\necho ---\nwindows\n"), 0);
		configHome = plainHome;
		w = window_line(1, 0);
		x = field(w, " x=");
		y = field(w, " y=");
		width = field(w, " w=");
		height = field(w, " h=");
		CHECK(width > 0 && height > 0);
		/* 1024 wide less the Dock's column on the right and the strip on the left;
		 * 700 high less the strip on top (y is the frame's, h the client's: its title
		 * bar, under a tile high, between) */
		CHECK_INT(x, cases[i].left + (1024 - cases[i].right - cases[i].left - width) / 2);
		CHECK(y >= top + (700 - top - height - 64) / 2 && y <= top + (700 - top - height) / 2);
	}
	unlink(prefs);
	unlink(state);
	removeTree(dir);	/* with what the compositor wrote there */
}

/* every test, in the order they run with TEST_JOBS=1 */
static const struct {
	void (*fn)(void);
	const char *name;
} allTests[] = {
	{ testInputMethod, "testInputMethod" },
	{ testAltTab, "testAltTab" },
	{ testGreeter, "testGreeter" },
	{ testLoginMonitor, "testLoginMonitor" },
	{ testLoginMonitorAtStart, "testLoginMonitorAtStart" },
	{ testBackgroundAtStart, "testBackgroundAtStart" },
	{ testModDrag, "testModDrag" },
	{ testRootMenu, "testRootMenu" },
	{ testDock, "testDock" },
	{ testDockWheel, "testDockWheel" },
	{ testDockWheelParts, "testDockWheelParts" },
	{ testDockWheelWorkspaces, "testDockWheelWorkspaces" },
	{ testDockTouch, "testDockTouch" },
	{ testWindowMenuAndList, "testWindowMenuAndList" },
	{ testWorkspacesAndKill, "testWorkspacesAndKill" },
	{ testWorkspaceTidyUp, "testWorkspaceTidyUp" },
	{ testSnap, "testSnap" },
	{ testSnapGap, "testSnapGap" },
	{ testSnapBetweenMonitors, "testSnapBetweenMonitors" },
	{ testClipOnOtherMonitor, "testClipOnOtherMonitor" },
	{ testSessionScripts, "testSessionScripts" },
	{ testCustomShortcut, "testCustomShortcut" },
	{ testWindowMakerKeys, "testWindowMakerKeys" },
	{ testMarksAndFocus, "testMarksAndFocus" },
	{ testArrange, "testArrange" },
	{ testCascadeGroup, "testCascadeGroup" },
	{ testCascadeMaximized, "testCascadeMaximized" },
	{ testCascadeFullscreen, "testCascadeFullscreen" },
	{ testCascadePrevNext, "testCascadePrevNext" },
	{ testArrangeMiniaturized, "testArrangeMiniaturized" },
	{ testSessionRestore, "testSessionRestore" },
	{ testSessionWorkspace, "testSessionWorkspace" },
	{ testSessionMinimized, "testSessionMinimized" },
	{ testExitSaveSession, "testExitSaveSession" },
	{ testSessionRemadeInGroup, "testSessionRemadeInGroup" },
	{ testCascadeFilledTurnWhole, "testCascadeFilledTurnWhole" },
	{ testCascadeSlide, "testCascadeSlide" },
	{ testGroupFollowsDock, "testGroupFollowsDock" },
	{ testSelectedSidesOverTitle, "testSelectedSidesOverTitle" },
	{ testSelectedMaximizedOutline, "testSelectedMaximizedOutline" },
	{ testTwoGroups, "testTwoGroups" },
	{ testGridGroup, "testGridGroup" },
	{ testGridKeys, "testGridKeys" },
	{ testCascadeResizeKeys, "testCascadeResizeKeys" },
	{ testGridSide, "testGridSide" },
	{ testGridMaximized, "testGridMaximized" },
	{ testGroupAttraction, "testGroupAttraction" },
	{ testSloppyFocus, "testSloppyFocus" },
	{ testWindowHandling, "testWindowHandling" },
	{ testHotCorners, "testHotCorners" },
	{ testHotCornersMonitors, "testHotCornersMonitors" },
	{ testDragToWorkspaceMap, "testDragToWorkspaceMap" },
	{ testWorkspaceBorder, "testWorkspaceBorder" },
	{ testSaveSession, "testSaveSession" },
	{ testNestedWindowClosed, "testNestedWindowClosed" },
	{ testGlobals, "testGlobals" },
	{ testPlacement, "testPlacement" },
	{ testClipKeepsPlace, "testClipKeepsPlace" },
	{ testFullscreenOnItsMonitor, "testFullscreenOnItsMonitor" },
	{ testFullscreenAltTab, "testFullscreenAltTab" },
	{ testFullscreenLeftClip, "testFullscreenLeftClip" },
	{ testPrimaryMonitor, "testPrimaryMonitor" },
	{ testFullscreenBeforeMonitors, "testFullscreenBeforeMonitors" },
	{ testFullscreenSlowToDraw, "testFullscreenSlowToDraw" },
	{ testMonitorOffAtStart, "testMonitorOffAtStart" },
	{ testMonitorUnplugged, "testMonitorUnplugged" },
	{ testMonitorsMoved, "testMonitorsMoved" },
	{ testIconSizeByMonitor, "testIconSizeByMonitor" },
	{ testDockDraggedTakesSize, "testDockDraggedTakesSize" },
	{ testClipKeepsItsLine, "testClipKeepsItsLine" },
	{ testClipboardPaste, "testClipboardPaste" },
	{ testTerminalMenuEscape, "testTerminalMenuEscape" },
};

/*
 * How many tests run at once (TEST_JOBS; else twice the processors, at
 * most 8): each in a compositor of its own, mostly waiting for it, its
 * files named by the process running it.
 */
static int testJobs(void)
{
	const char *env = getenv("TEST_JOBS");
	long n = env && *env ? atol(env) : 2 * sysconf(_SC_NPROCESSORS_ONLN);

	if (env == NULL || *env == 0)
		n = n > 8 ? 8 : n;
	return n < 1 ? 1 : (int)n;
}

/* a worker: the tests whose numbers it reads, its counts written back at the end */
static void testWorker(int next, int results)
{
	int i, counts[2];

	makePlainHome();
	while (read(next, &i, sizeof(i)) == (ssize_t)sizeof(i))
		RUN_AS(allTests[i].fn, allTests[i].name);
	removePlainHome();
	counts[0] = testsRun;
	counts[1] = testsFailed;
	if (write(results, counts, sizeof(counts)) != (ssize_t)sizeof(counts))
		_exit(2);
	_exit(0);
}

int main(void)
{
	if (access("./waymaker", X_OK) != 0 || access("../apps/wterm/wterm", X_OK) != 0) {
		printf("tests/test_session.c: waymaker or wterm not built, skipped\n");
		return 0;
	}
	/* the menus at the places the clicks below know: the built-in fonts, whatever is installed */
	setenv("WINGS_FONTS", "builtin", 1);
	{
		int n = (int)(sizeof(allTests) / sizeof(allTests[0])), jobs = testJobs(), next[2], results[2], i;

		if (jobs > n)
			jobs = n;
		/* the numbers of the tests in a pipe the workers share: each takes the next one free */
		if (pipe(next) != 0 || pipe(results) != 0) {
			perror("pipe");
			return 1;
		}
		for (i = 0; i < n; i++)
			if (write(next[1], &i, sizeof(i)) != (ssize_t)sizeof(i))
				return 1;
		close(next[1]);
		fflush(stdout);
		fflush(stderr);
		for (i = 0; i < jobs; i++) {
			pid_t pid = fork();

			if (pid == 0) {
				close(results[0]);
				testWorker(next[0], results[1]);
			}
			if (pid < 0) {
				perror("fork");
				return 1;
			}
		}
		close(next[0]);
		close(results[1]);
		for (i = 0; i < jobs; i++) {
			int counts[2];

			if (read(results[0], counts, sizeof(counts)) == (ssize_t)sizeof(counts)) {
				testsRun += counts[0];
				testsFailed += counts[1];
			}
		}
		while (wait(NULL) > 0)
			;
		if (testsRun != n) {
			fprintf(stderr, "  tests/test_session.c: %d of %d tests ran\n", testsRun, n);
			testsFailed++;
		}
	}
	return testsDone();
}
