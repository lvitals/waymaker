/*
 * test_panels.c -- alert, input, generic, file, font and color panels
 *
 * Modal panels run their own loop; the input they need is queued in the
 * headless backend before the panel starts. Events queued with no window
 * go to the window with keyboard focus, which is the panel.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define __BSD_VISIBLE 1	/* INADDR_LOOPBACK: the BSDs hide it from POSIX programs */
#include "testui.h"
#include "WINGsP.h"


#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static void queueKey(unsigned keysym, const char *text)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = keysym;
	if (text)
		strncpy(ev.text, text, sizeof(ev.text) - 1);
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
}

static void queueKeyWith(unsigned keysym, unsigned state)
{
	WMEvent ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.keysym = keysym;
	ev.state = state;
	WMHeadlessQueueEvent(WMScreenBackend(tScreen), &ev);
}

static void queueControlL(void)
{
	queueKeyWith('l', ControlMask);
}

static void queueText(const char *s)
{
	char buf[2] = { 0, 0 };

	for (; *s; s++) {
		buf[0] = *s;
		queueKey((unsigned char)*s, buf);
	}
}

static void quiet(int level, const char *msg)
{
	(void)level;
	(void)msg;
}

static void testAlertPanel(void)
{
	int r;
	WMAlertPanel *panel;

	queueKey(WK_Return, "\r");
	r = WMRunAlertPanel(tScreen, NULL, "Title", "A message for the user.", "OK", "Cancel", NULL);
	CHECK_INT(r, WAPRDefault);

	queueKey(WK_Escape, NULL);
	r = WMRunAlertPanel(tScreen, NULL, "Title", "Escape picks the alternate.", "OK", "Cancel", NULL);
	CHECK_INT(r, WAPRAlternate);

	queueKey(WK_Escape, NULL);
	r = WMRunAlertPanel(tScreen, NULL, "Title", "Escape picks other.", "OK", "Cancel", "Other");
	CHECK_INT(r, WAPROther);

	/* no input at all: the headless loop ends, the result stays WAPRError */
	{
		wmessage_hook *old = wsetmessagehook(quiet);

		r = WMRunAlertPanel(tScreen, NULL, "Title", NULL, "OK", NULL, NULL);
		wsetmessagehook(old);
	}
	CHECK_INT(r, WAPRError);

	/* clicking the buttons */
	panel = WMCreateAlertPanel(tScreen, NULL, "Title", "Click", "OK", "Cancel", NULL);
	WMMapWidget(panel->win);
	CHECK(WMGetButtonText(panel->defBtn) != NULL);
	tClick(panel->altBtn, 5, 5);
	CHECK_INT(panel->result, WAPRAlternate);
	CHECK(tCountNot(panel->mLbl, GRAY) > 0);
	WMDestroyAlertPanel(panel);

	/* a long title widens the panel; the message keeps clear of the sides and fits */
	{
		const char *title = "Restore System Configuration";
		const char *msg = "Every change to the applications menu, by WPrefs, alacarte or menulibre, is undone.";
		WMFont *big = WMBoldSystemFontOfSize(tScreen, 24);
		WMFont *normal = WMDefaultSystemFont(tScreen);
		int tw = WMWidthOfString(big, title, -1);

		WMReleaseFont(big);
		panel = WMCreateAlertPanel(tScreen, NULL, title, msg, "Restore", "Cancel", NULL);
		WMMapWidget(panel->win);
		CHECK((int)WMWidgetWidth(panel->tLbl) >= tw + 8);
		CHECK(WMGetViewPosition(WMWidgetView(panel->mLbl)).x > 0);
		CHECK(WMGetViewPosition(WMWidgetView(panel->mLbl)).x + (int)WMWidgetWidth(panel->mLbl) <
		      (int)WMWidgetWidth(panel->win));
		CHECK((int)WMWidgetHeight(panel->mLbl) >=
		      WMGetTextHeight(normal, msg, (int)WMWidgetWidth(panel->mLbl) - 8, True));
		WMReleaseFont(normal);
		WMDestroyAlertPanel(panel);
	}
}

static void testInputPanel(void)
{
	char *s;

	/* the default text is selected, typing replaces it */
	queueText("typed");
	queueKey(WK_Return, "\r");
	s = WMRunInputPanel(tScreen, NULL, "Name", "Enter a name", "default", "OK", "Cancel");
	CHECK_STR(s, "typed");
	wfree(s);

	queueKey(WK_Escape, NULL);
	s = WMRunInputPanel(tScreen, NULL, "Name", "Enter a name", "default", "OK", "Cancel");
	CHECK(s == NULL);

	/* a password: discs, the eye at the end of the field; taken back, a plain field again */
	{
		WMInputPanel *panel = WMCreateInputPanel(tScreen, NULL, "Wi-Fi", "The password", "", "Connect",
							 "Cancel");

		CHECK(!W_TextFieldIsSecure(panel->text));
		WMSetInputPanelSecret(panel, True);
		CHECK(panel->secret && !panel->revealed);
		CHECK(W_TextFieldIsSecure(panel->text));
		WMSetInputPanelSecret(panel, False);
		CHECK(!panel->secret);
		CHECK(!W_TextFieldIsSecure(panel->text));
		WMDestroyInputPanel(panel);
	}
}

static void testGenericPanel(void)
{
	WMGenericPanel *panel = WMCreateGenericPanel(tScreen, NULL, "Generic", "Apply", "Cancel");
	WMButton *inside = WMCreateButton(panel->content, WBTSwitch);

	WMMapWidget(inside);
	WMMapWidget(panel->win);
	CHECK(WMWidgetWidth(panel->content) > 100);
	queueKey(WK_Return, "\r");
	WMRunModalLoop(tScreen, WMWidgetView(panel->win));
	CHECK_INT(panel->result, WAPRDefault);
	WMDestroyGenericPanel(panel);
}

static char dir[256];

static void makeTree(void)
{
	char *p;
	FILE *f;

	snprintf(dir, sizeof(dir), "/tmp/wings-panel-%ld", (long)getpid());
	mkdir(dir, 0755);
	p = wstrprintf("%s/sub", dir);
	mkdir(p, 0755);
	wfree(p);
	p = wstrprintf("%s/notes.txt", dir);
	f = fopen(p, "w");
	if (f)
		fclose(f);
	wfree(p);
	p = wstrprintf("%s/image.png", dir);
	f = fopen(p, "w");
	if (f)
		fclose(f);
	wfree(p);
}

static void queueTwoEscapes(void *data)
{
	(void)data;
	queueKey(WK_Escape, NULL);
	queueKey(WK_Escape, NULL);
}

static void queueTwoReturns(void *data)
{
	(void)data;
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
}

static void testFilePanel(void)
{
	WMOpenPanel *op = WMGetOpenPanel(tScreen);
	WMSavePanel *sp;
	char *name, *expect, *types[] = { "txt", NULL };
	int ok;

	makeTree();
	CHECK(WMGetOpenPanel(tScreen) == op);

	/* typing an existing name and Return */
	queueText("notes.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/notes.txt", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);

	/* filtered types: image.png is not offered and cannot be opened */
	queueText("image.png");
	queueKey(WK_Return, "\r");
	queueKey(WK_Escape, NULL);
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, types);
	CHECK(!ok);

	/* auto completion fills the rest of the name */
	queueText("not");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK(name && strstr(name, "notes.txt") != NULL);
	wfree(name);

	/* a directory is entered, not chosen */
	queueText("sub");
	queueKey(WK_Return, "\r");
	queueKey(WK_Escape, NULL);
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(!ok);

	/* several allowed, one typed: the list of the one; the OK button with the program's text */
	WMSetFilePanelAllowsMultipleSelection(op, True);
	WMSetFilePanelOKButtonText(op, "Upload");
	queueText("notes.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	{
		WMArray *names = WMGetFilePanelFileNames(op);

		expect = wstrprintf("%s/notes.txt", dir);
		CHECK(WMGetArrayItemCount(names) == 1);
		CHECK_STR(WMGetFromArray(names, 0), expect);
		WMFreeArray(names);
		wfree(expect);
	}
	WMSetFilePanelAllowsMultipleSelection(op, False);
	WMSetFilePanelOKButtonText(op, NULL);

	/* folders only: a folder typed is chosen; a file chosen (a folder of comics, one of them clicked) gives
	 * the folder shown, never nothing */
	WMSetFilePanelCanChooseDirectories(op, True);
	WMSetFilePanelCanChooseFiles(op, False);
	queueText("notes.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, dir);
	wfree(name);
	queueText("sub");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/sub", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);
	WMSetFilePanelCanChooseDirectories(op, False);
	WMSetFilePanelCanChooseFiles(op, True);

	/* save panels accept new names */
	sp = WMGetSavePanel(tScreen);
	queueText("new-file.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(sp, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(sp);
	expect = wstrprintf("%s/new-file.txt", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);

	/* the name proposed (a download's) stays when the folder is another, in the columns and in the list */
	for (ok = 0; ok < 2; ok++) {
		int grid = WMGetFilePanelGridView(sp);

		WMSetFilePanelGridView(sp, ok);
		queueControlL();
		expect = wstrprintf("%s/sub", dir);
		queueText(expect);
		queueKey(WK_Return, "\r");
		queueKey(WK_Return, "\r");
		CHECK(WMRunModalFilePanelForDirectory(sp, NULL, dir, "song.mp3", NULL));
		wfree(expect);
		name = WMGetFilePanelFileName(sp);
		expect = wstrprintf("%s/sub/song.mp3", dir);
		CHECK_STR(name, expect);
		wfree(name);
		wfree(expect);
		/* gone into from the program, and up again */
		WMSetFilePanelDirectory(sp, dir);
		name = WMGetFilePanelFileName(sp);
		expect = wstrprintf("%s/song.mp3", dir);
		CHECK_STR(name, expect);
		wfree(name);
		wfree(expect);
		WMSetFilePanelGridView(sp, grid);
	}
	/* the location bar (Control+L): a folder typed and Return goes into it; a folder may be chosen */
	WMSetFilePanelCanChooseDirectories(op, True);
	queueControlL();
	expect = wstrprintf("%s/sub", dir);
	queueText(expect);
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);
	WMSetFilePanelCanChooseDirectories(op, False);

	/* a file pasted as a file:// URI: its folder, the file chosen */
	queueControlL();
	expect = wstrprintf("file://%s/notes.txt", dir);
	queueText(expect);
	wfree(expect);
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, "/", NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/notes.txt", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);

	/* a path that does not exist: told (the alert's OK), the bar left with Escape, the panel too */
	queueControlL();
	queueText("/no/such/place");
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
	/* after the alert: its loop takes the keys queued with it */
	WMAddTimerHandler(50, queueTwoEscapes, NULL);
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(!ok);

	/* the grid of icons: the browser stays the model, a name typed is opened the same */
	CHECK(!WMGetFilePanelGridView(op));
	WMSetFilePanelGridView(op, True);
	CHECK(WMGetFilePanelGridView(op));
	queueText("notes.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/notes.txt", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);
	/* a relative path in the location bar: from the folder viewed */
	WMSetFilePanelCanChooseDirectories(op, True);
	queueControlL();
	queueText("sub");
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/sub", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);
	WMSetFilePanelCanChooseDirectories(op, False);
	WMSetFilePanelGridView(op, False);

	/* the column view (two folders side by side), the list again: a name typed is opened the same */
	CHECK(WMGetFilePanelView(op) == WFPListView);
	WMSetFilePanelView(op, WFPColumnView);
	WMSetFilePanelVisibleColumns(op, 2);
	CHECK(WMGetFilePanelView(op) == WFPColumnView && !WMGetFilePanelGridView(op));
	queueText("notes.txt");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	expect = wstrprintf("%s/notes.txt", dir);
	CHECK_STR(name, expect);
	wfree(name);
	wfree(expect);
	WMSetFilePanelView(op, WFPListView);

	/* Control+H: hidden files shown, again: not */
	CHECK(!WMGetFilePanelShowsHiddenFiles(op));
	queueKeyWith('h', ControlMask);
	queueKey(WK_Escape, NULL);
	WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(WMGetFilePanelShowsHiddenFiles(op));
	queueKeyWith('h', ControlMask);
	queueKey(WK_Escape, NULL);
	WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(!WMGetFilePanelShowsHiddenFiles(op));

	/* back (Alt+Left) and forward (Alt+Right), the folder chosen with Return and no name */
	WMSetFilePanelCanChooseDirectories(op, True);
	queueControlL();
	expect = wstrprintf("%s/sub", dir);
	queueText(expect);
	queueKey(WK_Return, "\r");
	queueKeyWith(WK_Left, Mod1Mask);
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, dir);
	wfree(name);
	queueControlL();
	queueText(expect);
	queueKey(WK_Return, "\r");
	queueKeyWith(WK_Left, Mod1Mask);
	queueKeyWith(WK_Right, Mod1Mask);
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, expect);
	wfree(name);
	/* the trail: back twice up to the folder above dir, forward twice down again to sub */
	queueControlL();
	queueText(expect);
	queueKey(WK_Return, "\r");
	queueKeyWith(WK_Left, Mod1Mask);
	queueKeyWith(WK_Left, Mod1Mask);
	queueKeyWith(WK_Right, Mod1Mask);
	queueKeyWith(WK_Right, Mod1Mask);
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, expect);
	wfree(name);
	/* back twice: /tmp */
	queueControlL();
	queueText(expect);
	queueKey(WK_Return, "\r");
	queueKeyWith(WK_Left, Mod1Mask);
	queueKeyWith(WK_Left, Mod1Mask);
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, dir, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, "/tmp");
	wfree(name);

	/* the location bar completes the folder typed: "s" is sub, Return goes there */
	queueControlL();
	{
		char *typed = wstrprintf("%s/s", dir);

		queueText(typed);
		wfree(typed);
	}
	queueKey(WK_Return, "\r");
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, "/", NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, expect);
	wfree(name);
	/* Tab takes the completion and goes on in it ("sub/"); Return later, the focus back */
	queueControlL();
	{
		char *typed = wstrprintf("%s/s", dir);

		queueText(typed);
		wfree(typed);
	}
	queueKey(WK_Tab, "\t");
	WMAddTimerHandler(50, queueTwoReturns, NULL);
	ok = WMRunModalFilePanelForDirectory(op, NULL, "/", NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, expect);
	wfree(name);

	/* Alt+Up: the folder above */
	queueKeyWith(WK_Up, Mod1Mask);
	queueKey(WK_Return, "\r");
	ok = WMRunModalFilePanelForDirectory(op, NULL, expect, NULL, NULL);
	CHECK(ok);
	name = WMGetFilePanelFileName(op);
	CHECK_STR(name, dir);
	wfree(name);
	wfree(expect);
	WMSetFilePanelCanChooseDirectories(op, False);

	{
		char *cmd = wstrprintf("rm -rf '%s'", dir);

		if (system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", dir);
		wfree(cmd);
	}
}

static Bool isFile(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

static void writeFile(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* what the panel does to files: copy, move, free names, the Trash, delete */
static void testFileOperations(void)
{
	char base[256], *a, *b, *c, *name, *trash, *info, *oldData = getenv("XDG_DATA_HOME");
	FILE *f;
	char line[512];
	Bool found = False;

	snprintf(base, sizeof(base), "/tmp/wings-ops-%ld", (long)getpid());
	mkdir(base, 0755);
	a = wstrprintf("%s/tree", base);
	mkdir(a, 0755);
	b = wstrprintf("%s/tree/inner.txt", base);
	writeFile(b, "hello");
	wfree(b);
	b = wstrprintf("%s/tree/link", base);
	CHECK(symlink("inner.txt", b) == 0);
	wfree(b);

	/* a folder copied whole, its link a link */
	b = wstrprintf("%s/tree2", base);
	CHECK(W_FileCopy(a, b) == NULL);
	c = wstrprintf("%s/tree2/inner.txt", base);
	CHECK(isFile(c));
	wfree(c);
	{
		struct stat st;

		c = wstrprintf("%s/tree2/link", base);
		CHECK(lstat(c, &st) == 0 && S_ISLNK(st.st_mode));
		wfree(c);
	}
	/* a name taken is not overwritten; a folder not into itself */
	CHECK(W_FileCopy(a, b) != NULL);
	c = wstrprintf("%s/tree/sub", base);
	CHECK(W_FileCopy(a, c) != NULL);
	CHECK(!isFile(c));
	CHECK(W_FileMove(a, c) != NULL);
	wfree(c);

	/* free names for copies ("copy" in the language of the session): inner (copy).txt, inner (copy 2).txt */
	name = W_FileFreeName(a, "inner.txt", False);
	CHECK(strncmp(name, "inner (", 7) == 0 && strcmp(name + strlen(name) - 5, ").txt") == 0);
	c = wstrprintf("%s/%s", a, name);
	writeFile(c, "");
	wfree(c);
	wfree(name);
	name = W_FileFreeName(a, "inner.txt", False);
	CHECK(strncmp(name, "inner (", 7) == 0 && strcmp(name + strlen(name) - 7, " 2).txt") == 0);
	wfree(name);
	name = W_FileFreeName(base, "tree", True);
	CHECK(strncmp(name, "tree (", 6) == 0 && name[strlen(name) - 1] == ')');
	wfree(name);

	/* moved: there, not here */
	c = wstrprintf("%s/moved", base);
	CHECK(W_FileMove(b, c) == NULL);
	CHECK(!isFile(b) && isFile(c));

	/* the Trash of the home ($XDG_DATA_HOME here): the item and its .trashinfo */
	trash = wstrprintf("%s/data", base);
	setenv("XDG_DATA_HOME", trash, 1);
	wfree(trash);
	CHECK(W_FileTrash(c) == NULL);
	CHECK(!isFile(c));
	trash = wstrprintf("%s/data/Trash/files/moved", base);
	CHECK(isFile(trash));
	wfree(trash);
	info = wstrprintf("%s/data/Trash/info/moved.trashinfo", base);
	f = fopen(info, "r");
	CHECK(f != NULL);
	if (f) {
		while (fgets(line, sizeof(line), f))
			if (strncmp(line, "Path=", 5) == 0 && strstr(line, "/moved"))
				found = True;
		fclose(f);
	}
	CHECK(found);
	wfree(info);
	/* the same name again: another name in the Trash */
	writeFile(c, "");
	CHECK(W_FileTrash(c) == NULL);
	trash = wstrprintf("%s/data/Trash/files/moved.2", base);
	CHECK(isFile(trash));
	/* an item of the Trash known as one, and the Trash it is in; a folder outside it not */
	{
		char *home = wstrprintf("%s/data/Trash", base), *of = W_FileTrashOf(trash);
		WMArray *all = W_FileTrashes();

		CHECK(of && strcmp(of, home) == 0);
		wfree(of);
		/* where it came from and when; put back there, its info gone, never over what is there */
		{
			char *origin = NULL;
			time_t when = 0;

			CHECK(W_FileTrashInfo(trash, &origin, &when));
			CHECK(origin && strlen(origin) > 6 && strcmp(origin + strlen(origin) - 6, "/moved") == 0);
			CHECK(when > 0 && when <= time(NULL));
			CHECK(W_FileRestore(trash) == NULL);
			CHECK(!isFile(trash) && origin && isFile(origin));
			info = wstrprintf("%s/info/moved.2.trashinfo", home);
			CHECK(!isFile(info));
			wfree(info);
			CHECK(W_FileRestore(trash) != NULL);	/* not in the Trash any more */
			CHECK(origin && W_FileTrash(origin) == NULL);	/* again, for what follows */
			wfree(origin);
		}
		CHECK(W_FileTrashOf(base) == NULL);
		CHECK(all && WMGetArrayItemCount(all) >= 1 && strcmp(WMGetFromArray(all, 0), home) == 0);
		if (all)
			WMFreeArray(all);
		/* deleted for good from the Trash: its info too */
		CHECK(W_FileDeleteFromTrash(trash) == NULL);
		CHECK(!isFile(trash));
		info = wstrprintf("%s/info/moved.2.trashinfo", home);
		CHECK(!isFile(info));
		wfree(info);
		/* emptied: nothing in files nor info, the folders kept */
		CHECK(W_FileEmptyTrash(home) == NULL);
		info = wstrprintf("%s/files/moved", home);
		CHECK(!isFile(info));
		wfree(info);
		info = wstrprintf("%s/info/moved.trashinfo", home);
		CHECK(!isFile(info));
		wfree(info);
		info = wstrprintf("%s/files", home);
		CHECK(isFile(info));
		wfree(info);
		wfree(home);
	}
	wfree(trash);
	if (oldData)
		setenv("XDG_DATA_HOME", oldData, 1);
	else
		unsetenv("XDG_DATA_HOME");

	/* deleted for good, all of it */
	CHECK(W_FileDelete(a) == NULL);
	CHECK(!isFile(a));
	CHECK(W_FileDelete(base) == NULL);
	CHECK(!isFile(base));
	wfree(a);
	wfree(b);
	wfree(c);
}

/*
 * The clipboard as other file managers exchange it: copied, it holds
 * "copy" and the URIs; what another program put there ("cut" and its
 * URIs, or a list of URIs) is pasted from it
 */
static void testClipboard(void)
{
	char base[256], *a, *b, *x, *y, *text, *want, *uri;
	WMFilePanel *fm;
	WMArray *paths = WMCreateArrayWithDestructor(1, wfree);
	WMBackend *be = WMScreenBackend(tScreen);

	snprintf(base, sizeof(base), "/tmp/wings-clip-%ld", (long)getpid());
	mkdir(base, 0755);
	a = wstrprintf("%s/a", base);
	b = wstrprintf("%s/b", base);
	mkdir(a, 0755);
	mkdir(b, 0755);
	x = wstrprintf("%s/x.txt", a);
	y = wstrprintf("%s/y.txt", a);
	writeFile(x, "x");
	writeFile(y, "y");

	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMShowFilePanelDirectory(fm, a);
	WMAddToArray(paths, wstrdup(x));
	WMSelectFilePanelPaths(fm, paths);
	tKey(WMGetFilePanelWindow(fm), 'c', "c", ControlMask);
	text = WMHeadlessFetchSelection(be, WMSelectionClipboard, "x-special/gnome-copied-files");
	uri = wfileuri(x);
	want = wstrprintf("copy\n%s", uri);
	CHECK_STR(text, want);
	wfree(text);
	wfree(want);
	text = WMHeadlessFetchSelection(be, WMSelectionClipboard, "text/uri-list");
	want = wstrprintf("%s\r\n", uri);
	CHECK_STR(text, want);
	wfree(text);
	wfree(want);
	wfree(uri);

	/* another program's: y cut there, pasted (moved) here */
	uri = wfileuri(y);
	want = wstrprintf("cut\n%s\n", uri);
	WMHeadlessSetExternalSelection(be, WMSelectionClipboard, "x-special/gnome-copied-files", want);
	wfree(want);
	wfree(uri);
	WMShowFilePanelDirectory(fm, b);
	tKey(WMGetFilePanelWindow(fm), 'v', "v", ControlMask);
	want = wstrprintf("%s/y.txt", b);
	CHECK(isFile(want) && !isFile(y));
	wfree(want);

	/* a list of URIs only: copied */
	uri = wfileuri(x);
	want = wstrprintf("# a comment\r\n%s\r\n", uri);
	WMHeadlessSetExternalSelection(be, WMSelectionClipboard, "text/uri-list", want);
	wfree(want);
	wfree(uri);
	tKey(WMGetFilePanelWindow(fm), 'v', "v", ControlMask);
	want = wstrprintf("%s/x.txt", b);
	CHECK(isFile(want) && isFile(x));
	wfree(want);

	WMFreeFilePanel(fm);
	WMFreeArray(paths);
	CHECK(W_FileDelete(base) == NULL);
	wfree(a);
	wfree(b);
	wfree(x);
	wfree(y);
}

/* the view is the window's: the same from folder to folder, also after a search; the sort is each folder's */
static void testViewStays(void)
{
	char base[256], *a, *b;
	WMFilePanel *fm;

	snprintf(base, sizeof(base), "/tmp/wings-view-%ld", (long)getpid());
	mkdir(base, 0755);
	a = wstrprintf("%s/a", base);
	b = wstrprintf("%s/b", base);
	mkdir(a, 0755);
	mkdir(b, 0755);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMShowFilePanelDirectory(fm, a);
	WMSetFilePanelView(fm, WFPListView);
	WMSetFilePanelDirectory(fm, b);
	CHECK(WMGetFilePanelView(fm) == WFPListView);
	WMSetFilePanelView(fm, WFPGridView);
	WMSetFilePanelDirectory(fm, a);
	CHECK(WMGetFilePanelView(fm) == WFPGridView);
	WMSetFilePanelView(fm, WFPColumnView);
	WMSetFilePanelDirectory(fm, b);
	CHECK(WMGetFilePanelView(fm) == WFPColumnView);
	WMSetFilePanelDirectory(fm, a);
	CHECK(WMGetFilePanelView(fm) == WFPColumnView);
	/* the recent files are listed; the columns again after them */
	WMShowFilePanelRecentFiles(fm);
	CHECK(WMGetFilePanelView(fm) == WFPListView);
	WMSetFilePanelDirectory(fm, b);
	CHECK(WMGetFilePanelView(fm) == WFPColumnView);
	/* back to the folder it came from too */
	WMShowFilePanelRecentFiles(fm);
	WMSetFilePanelDirectory(fm, b);
	CHECK(WMGetFilePanelView(fm) == WFPColumnView);
	/* a view chosen meanwhile stays */
	WMShowFilePanelRecentFiles(fm);
	WMSetFilePanelView(fm, WFPGridView);
	WMSetFilePanelDirectory(fm, a);
	CHECK(WMGetFilePanelView(fm) == WFPGridView);
	WMSetFilePanelView(fm, WFPColumnView);
	WMFreeFilePanel(fm);
	/* the next window: the last one chosen */
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMShowFilePanelDirectory(fm, b);
	CHECK(WMGetFilePanelView(fm) == WFPColumnView);
	WMSetFilePanelView(fm, WFPListView);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
	wfree(a);
	wfree(b);
}

/* typing in a folder: the names that have it, the first chosen; Backspace, Escape */
static void testTypeAhead(void)
{
	char base[256], *path, *name;
	static const char *const names[] = { "apple.txt", "banana.txt", "Cherry.txt" };
	WMFilePanel *fm;
	size_t i;

	snprintf(base, sizeof(base), "/tmp/wings-find-%ld", (long)getpid());
	mkdir(base, 0755);
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		path = wstrprintf("%s/%s", base, names[i]);
		writeFile(path, "");
		wfree(path);
	}
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMSetFilePanelView(fm, WFPListView);
	WMShowFilePanelDirectory(fm, base);
	tType(WMGetFilePanelWindow(fm), "an");
	name = WMGetFilePanelFileName(fm);
	CHECK(name && strstr(name, "banana.txt"));
	wfree(name);
	tType(WMGetFilePanelWindow(fm), "x");	/* "anx": none */
	name = WMGetFilePanelFileName(fm);
	CHECK(name == NULL || strstr(name, ".txt") == NULL);
	wfree(name);
	tKey(WMGetFilePanelWindow(fm), WK_BackSpace, NULL, 0);
	name = WMGetFilePanelFileName(fm);
	CHECK(name && strstr(name, "banana.txt"));
	wfree(name);
	tKey(WMGetFilePanelWindow(fm), WK_Escape, NULL, 0);
	tType(WMGetFilePanelWindow(fm), "CH");	/* the case does not count */
	name = WMGetFilePanelFileName(fm);
	CHECK(name && strstr(name, "Cherry.txt"));
	wfree(name);
	tKey(WMGetFilePanelWindow(fm), WK_Escape, NULL, 0);
	name = WMGetFilePanelFileName(fm);
	CHECK(name && strstr(name, "apple.txt"));	/* the folder whole again, the first chosen */
	wfree(name);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
}

/* the name chosen in the folder view, when the view has it: NULL when it does not */
static char *chooseIn(WMFilePanel *fm, const char *path)
{
	WMArray *paths = WMCreateArrayWithDestructor(1, wfree);
	char *name;

	WMAddToArray(paths, wstrdup(path));
	WMSelectFilePanelPaths(fm, paths);
	WMFreeArray(paths);
	name = WMGetFilePanelFileName(fm);
	if (name && strcmp(name, path) != 0) {
		wfree(name);
		name = NULL;
	}
	return name;
}

/* changes made by others seen as they happen: an entry added, removed, the folder itself gone */
static void testFolderChanges(void)
{
	char base[256], *dir, *path, *name;
	WMFilePanel *fm;
	int i;

	snprintf(base, sizeof(base), "/tmp/wings-watch-%ld", (long)getpid());
	mkdir(base, 0755);
	dir = wstrprintf("%s/inner", base);
	mkdir(dir, 0755);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMSetFilePanelView(fm, WFPListView);
	WMShowFilePanelDirectory(fm, dir);
	path = wstrprintf("%s/new.txt", dir);
	CHECK((name = chooseIn(fm, path)) == NULL);
	writeFile(path, "made by another program");
	for (i = 0; i < 5; i++) {
		W_ReadFolderChanges();
		WMProcessEvents(tScreen, 10);
	}
	name = chooseIn(fm, path);
	CHECK(name != NULL);	/* there without F5 */
	wfree(name);
	unlink(path);
	W_ReadFolderChanges();
	CHECK((name = chooseIn(fm, path)) == NULL);
	wfree(path);
	/* the folder gone: the one above it */
	rmdir(dir);
	W_ReadFolderChanges();
	name = WMGetFilePanelDirectory(fm);
	CHECK_STR(name, base);
	wfree(name);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
	wfree(dir);
}

/*
 * A folder of 100 000 entries: shown at once, scrolled and clicked without
 * waiting (the limits generous: a slow machine is not a failure, a view
 * that reads every entry at each step is)
 */
static void testLargeFolder(void)
{
	char base[256], path[300];
	WMFilePanel *fm;
	WMWidget *win;
	long t;
	int i, n = 100000;

	snprintf(base, sizeof(base), "/tmp/wings-large-%ld", (long)getpid());
	mkdir(base, 0755);
	for (i = 0; i < n; i++) {
		int fd;

		snprintf(path, sizeof(path), "%s/file-%06d.txt", base, i);
		if ((fd = open(path, O_WRONLY | O_CREAT, 0644)) >= 0)
			close(fd);
	}
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMSetFilePanelView(fm, WFPListView);
	WMResizeWidget(win, 760, 500);
	t = wgetmilliseconds();
	WMShowFilePanelDirectory(fm, base);
	WMProcessEvents(tScreen, 0);
	CHECK(wgetmilliseconds() - t < 3000);
	t = wgetmilliseconds();
	for (i = 0; i < 20; i++)
		tSend(win, ButtonPress, 400, 200, Button5, 0);
	CHECK(wgetmilliseconds() - t < 1000);
	t = wgetmilliseconds();
	tClick(win, 400, 200);
	CHECK(wgetmilliseconds() - t < 200);
	{
		char *name = WMGetFilePanelFileName(fm);

		CHECK(name && strstr(name, "/file-"));	/* a row of the folder chosen */
		wfree(name);
	}
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
}

/* Ctrl+Z, Ctrl+Shift+Z: a copy undone (to the Trash) and done again, a trip to the Trash undone and redone */
static void testUndo(void)
{
	char base[256], *a, *copy = NULL, *oldData = getenv("XDG_DATA_HOME"), *data;
	WMFilePanel *fm;
	WMWidget *win;
	WMArray *paths = WMCreateArrayWithDestructor(1, wfree);
	DIR *d;
	struct dirent *ent;

	snprintf(base, sizeof(base), "/tmp/wings-undo-%ld", (long)getpid());
	mkdir(base, 0755);
	data = wstrprintf("%s/data", base);
	mkdir(data, 0755);
	if (oldData)
		oldData = wstrdup(oldData);
	setenv("XDG_DATA_HOME", data, 1);
	a = wstrprintf("%s/a.txt", base);
	writeFile(a, "a");
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMSetFilePanelView(fm, WFPListView);
	WMShowFilePanelDirectory(fm, base);
	WMAddToArray(paths, wstrdup(a));
	WMSelectFilePanelPaths(fm, paths);
	tKey(win, 'c', "c", ControlMask);
	tKey(win, 'v', "v", ControlMask);	/* a copy beside it, under a free name */
	if ((d = opendir(base)) != NULL) {
		while ((ent = readdir(d)) != NULL)
			if (strncmp(ent->d_name, "a (", 3) == 0)
				copy = wstrprintf("%s/%s", base, ent->d_name);
		closedir(d);
	}
	CHECK(copy != NULL);
	tKey(win, 'z', "z", ControlMask);
	CHECK(copy && !isFile(copy) && isFile(a));	/* undone: the copy gone (to the Trash), a kept */
	tKey(win, 'z', "Z", ControlMask | ShiftMask);
	CHECK(copy && isFile(copy));	/* done again */
	WMSelectFilePanelPaths(fm, paths);
	tKey(win, WK_Delete, NULL, 0);
	CHECK(!isFile(a));
	tKey(win, 'z', "z", ControlMask);
	CHECK(isFile(a));	/* back from the Trash */
	tKey(win, 'z', "Z", ControlMask | ShiftMask);
	CHECK(!isFile(a));
	tKey(win, 'z', "z", ControlMask);
	CHECK(isFile(a));
	WMFreeFilePanel(fm);
	WMFreeArray(paths);
	if (oldData) {
		setenv("XDG_DATA_HOME", oldData, 1);
		wfree(oldData);
	} else {
		unsetenv("XDG_DATA_HOME");
	}
	CHECK(W_FileDelete(base) == NULL);
	wfree(a);
	wfree(copy);
	wfree(data);
}

/* what a search shown in fm found, all of it chosen: a new array of their paths */
static WMArray *searchFor(WMFilePanel *fm, const char *what)
{
	WMWidget *win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMArray *names;
	int i;

	tKey(win, 'f', "f", ControlMask);
	tType(win, what);
	tKey(win, WK_Return, "\r", 0);
	for (i = 0; i < 50; i++)
		WMProcessEvents(tScreen, 5);
	tKey(win, 'a', "a", ControlMask);
	names = WMGetFilePanelFileNames(fm);
	if (names == NULL) {
		char *one = WMGetFilePanelFileName(fm);

		names = WMCreateArrayWithDestructor(1, wfree);
		if (one && strstr(one, "/wings-search-"))
			WMAddToArray(names, one);
		else
			wfree(one);
	}
	return names;
}

static Bool hasName(WMArray *names, const char *end)
{
	int i;

	for (i = 0; names && i < (int)WMGetArrayItemCount(names); i++) {
		const char *n = WMGetFromArray(names, i);

		if (strlen(n) >= strlen(end) && strcmp(n + strlen(n) - strlen(end), end) == 0)
			return True;
	}
	return False;
}

/* Ctrl+F: in the folder and those inside it, by name, by content, by size; Escape: the folder again */
static void testSearch(void)
{
	char base[256], *path, *dir;
	WMFilePanel *fm;
	WMArray *found;

	snprintf(base, sizeof(base), "/tmp/wings-search-%ld", (long)getpid());
	mkdir(base, 0755);
	path = wstrprintf("%s/a", base);
	mkdir(path, 0755);
	wfree(path);
	path = wstrprintf("%s/a/b", base);
	mkdir(path, 0755);
	wfree(path);
	path = wstrprintf("%s/a/needle-one.txt", base);
	writeFile(path, "hello world");
	wfree(path);
	path = wstrprintf("%s/a/b/other.txt", base);
	writeFile(path, "a needle inside the text");
	wfree(path);
	path = wstrprintf("%s/Needle.png", base);
	writeFile(path, "");
	wfree(path);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMSetFilePanelAllowsMultipleSelection(fm, True);
	WMSetFilePanelView(fm, WFPListView);
	WMShowFilePanelDirectory(fm, base);

	found = searchFor(fm, "needle");
	CHECK(found && WMGetArrayItemCount(found) == 2);	/* the case not counting, folders inside too */
	CHECK(hasName(found, "/a/needle-one.txt") && hasName(found, "/Needle.png"));
	WMFreeArray(found);
	found = searchFor(fm, "content:inside");
	CHECK(found && WMGetArrayItemCount(found) == 1 && hasName(found, "/a/b/other.txt"));
	WMFreeArray(found);
	found = searchFor(fm, "needle size:>3");
	CHECK(found && WMGetArrayItemCount(found) == 1 && hasName(found, "/needle-one.txt"));
	WMFreeArray(found);
	tKey(WMGetFilePanelWindow(fm), WK_Escape, NULL, 0);
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, base);	/* the folder searched in */
	wfree(dir);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
}

/* the recent files: those of recently-used.xbel still there, %XX in their URIs; Escape: the folder before */
static void testRecent(void)
{
	char base[256], *data, *a, *xbel, *text, *dir, *oldData = getenv("XDG_DATA_HOME");
	WMFilePanel *fm;
	WMArray *names;

	snprintf(base, sizeof(base), "/tmp/wings-recent-%ld", (long)getpid());
	mkdir(base, 0755);
	data = wstrprintf("%s/data", base);
	mkdir(data, 0755);
	if (oldData)
		oldData = wstrdup(oldData);
	setenv("XDG_DATA_HOME", data, 1);
	a = wstrprintf("%s/a b.txt", base);
	writeFile(a, "a");
	xbel = wstrprintf("%s/recently-used.xbel", data);
	text = wstrprintf("<?xml version=\"1.0\"?>\n<xbel version=\"1.0\">\n"
			  "  <bookmark href=\"file://%s/a%%20b.txt\" added=\"2026-01-01T00:00:00Z\" modified=\"2026-01-02T00:00:00Z\">\n"
			  "  </bookmark>\n"
			  "  <bookmark href=\"file://%s/gone.txt\" modified=\"2026-01-03T00:00:00Z\"/>\n"
			  "</xbel>\n", base, base);
	writeFile(xbel, text);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMSetFilePanelAllowsMultipleSelection(fm, True);
	WMShowFilePanelDirectory(fm, base);
	WMShowFilePanelRecentFiles(fm);
	tKey(WMGetFilePanelWindow(fm), 'a', "a", ControlMask);
	names = WMGetFilePanelFileNames(fm);
	if (names == NULL) {
		char *one = WMGetFilePanelFileName(fm);

		names = WMCreateArrayWithDestructor(1, wfree);
		if (one)
			WMAddToArray(names, one);
	}
	CHECK(WMGetArrayItemCount(names) == 1 && strcmp(WMGetFromArray(names, 0), a) == 0);	/* not the one gone */
	WMFreeArray(names);
	tKey(WMGetFilePanelWindow(fm), WK_Escape, NULL, 0);
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, base);
	wfree(dir);
	WMFreeFilePanel(fm);
	if (oldData) {
		setenv("XDG_DATA_HOME", oldData, 1);
		wfree(oldData);
	} else {
		unsetenv("XDG_DATA_HOME");
	}
	CHECK(W_FileDelete(base) == NULL);
	wfree(data);
	wfree(a);
	wfree(xbel);
	wfree(text);
}

/* F2 on several: what is found replaced in their names (the dialog typed in), undone in one step */
static void testRenameMany(void)
{
	char base[256], *p1, *p2, *n1, *n2;
	WMFilePanel *fm;
	WMArray *paths = WMCreateArrayWithDestructor(2, wfree);

	snprintf(base, sizeof(base), "/tmp/wings-rename-%ld", (long)getpid());
	mkdir(base, 0755);
	p1 = wstrprintf("%s/img-1.txt", base);
	p2 = wstrprintf("%s/img-2.txt", base);
	n1 = wstrprintf("%s/photo-1.txt", base);
	n2 = wstrprintf("%s/photo-2.txt", base);
	writeFile(p1, "1");
	writeFile(p2, "2");
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	WMSetFilePanelAllowsMultipleSelection(fm, True);
	WMSetFilePanelView(fm, WFPListView);
	WMShowFilePanelDirectory(fm, base);
	WMAddToArray(paths, wstrdup(p1));
	WMAddToArray(paths, wstrdup(p2));
	WMSelectFilePanelPaths(fm, paths);
	queueText("img");
	queueKey(WK_Tab, "\t");
	queueText("photo");
	queueKey(WK_Return, "\r");
	tKey(WMGetFilePanelWindow(fm), 0xffbf, NULL, 0);	/* F2 */
	CHECK(isFile(n1) && isFile(n2) && !isFile(p1) && !isFile(p2));
	tKey(WMGetFilePanelWindow(fm), 'z', "z", ControlMask);
	CHECK(isFile(p1) && isFile(p2) && !isFile(n1) && !isFile(n2));	/* both back, one step */
	WMFreeFilePanel(fm);
	WMFreeArray(paths);
	CHECK(W_FileDelete(base) == NULL);
	wfree(p1);
	wfree(p2);
	wfree(n1);
	wfree(n2);
}

static int jobsEnded;

static void countJobDone(W_FileJob *job, void *data)
{
	(void)job;
	(void)data;
	jobsEnded++;
}


/*
 * A delete as a job: a folder deleted item by item (what is in it first),
 * so that a large one does not stop the windows; an item of a Trash takes
 * its info with it. The Trash tidied after: the info of what is gone and
 * directorysizes deleted, what is still there kept.
 */
static void testDeleteJob(void)
{
	char base[256], *data, *home, *dir, *p, *kept, *oldData = getenv("XDG_DATA_HOME");
	WMArray *paths = WMCreateArrayWithDestructor(2, wfree);
	W_FileJob *job;

	snprintf(base, sizeof(base), "/tmp/wings-delete-%ld", (long)getpid());
	mkdir(base, 0755);
	data = wstrprintf("%s/data", base);
	mkdir(data, 0755);
	if (oldData)
		oldData = wstrdup(oldData);
	setenv("XDG_DATA_HOME", data, 1);

	/* a tree of 3 folders of 200 files each, and a file beside it, both to the Trash */
	dir = wstrprintf("%s/tree", base);
	mkdir(dir, 0755);
	for (int d = 0; d < 3; d++) {
		char *sub = wstrprintf("%s/sub%d", dir, d);

		mkdir(sub, 0755);
		for (int i = 0; i < 200; i++) {
			p = wstrprintf("%s/f%d", sub, i);
			writeFile(p, "data");
			wfree(p);
		}
		wfree(sub);
	}
	kept = wstrprintf("%s/kept", base);
	writeFile(kept, "kept");
	CHECK(W_FileTrash(dir) == NULL);
	CHECK(W_FileTrash(kept) == NULL);
	home = wstrprintf("%s/Trash", data);
	p = wstrprintf("%s/directorysizes", home);
	writeFile(p, "");
	wfree(p);
	p = wstrprintf("%s/info/gone.trashinfo", home);	/* the info of an item no longer there */
	writeFile(p, "[Trash Info]\n");
	wfree(p);

	/* the tree deleted from the Trash: every file counted, its info gone with it */
	WMAddToArray(paths, wstrprintf("%s/files/tree", home));
	jobsEnded = 0;
	job = W_FileJobStart(tScreen, W_JOB_DELETE, paths, NULL, "Delete", countJobDone, NULL);
	(void)job;
	W_FileJobsFinish();
	CHECK(jobsEnded == 1 && W_FileJobCount() == 0);
	p = wstrprintf("%s/files/tree", home);
	CHECK(!isFile(p));
	wfree(p);
	p = wstrprintf("%s/info/tree.trashinfo", home);
	CHECK(!isFile(p));
	wfree(p);

	/* tidied: the orphan info and the sizes go, the item still there keeps its own */
	W_FileTidyTrash(home);
	p = wstrprintf("%s/info/gone.trashinfo", home);
	CHECK(!isFile(p));
	wfree(p);
	p = wstrprintf("%s/directorysizes", home);
	CHECK(!isFile(p));
	wfree(p);
	p = wstrprintf("%s/info/kept.trashinfo", home);
	CHECK(isFile(p));
	wfree(p);
	p = wstrprintf("%s/files/kept", home);
	CHECK(isFile(p));
	wfree(p);

	W_FileDelete(base);
	if (oldData) {
		setenv("XDG_DATA_HOME", oldData, 1);
		wfree(oldData);
	} else {
		unsetenv("XDG_DATA_HOME");
	}
	WMFreeArray(paths);
	wfree(home);
	wfree(kept);
	wfree(dir);
	wfree(data);
}
/* jobs: an item over another waits for its answer (replace: the old one to the Trash), two folders merged, for all; a command */
static void testFileJobs(void)
{
	char base[256], *a, *b, *p, *oldData = getenv("XDG_DATA_HOME"), *data;
	WMArray *paths = WMCreateArrayWithDestructor(2, wfree);
	W_FileJob *job;

	snprintf(base, sizeof(base), "/tmp/wings-jobs-%ld", (long)getpid());
	mkdir(base, 0755);
	data = wstrprintf("%s/data", base);
	mkdir(data, 0755);
	if (oldData)
		oldData = wstrdup(oldData);
	setenv("XDG_DATA_HOME", data, 1);
	a = wstrprintf("%s/a", base);
	b = wstrprintf("%s/b", base);
	mkdir(a, 0755);
	mkdir(b, 0755);
	p = wstrprintf("%s/x.txt", a);
	writeFile(p, "new");
	wfree(p);
	p = wstrprintf("%s/x.txt", b);
	writeFile(p, "old");
	wfree(p);

	/* x.txt over x.txt: the job waits for the answer, the rest goes on */
	p = wstrprintf("%s/x.txt", a);
	WMAddToArray(paths, p);
	jobsEnded = 0;
	job = W_FileJobStart(tScreen, W_JOB_COPY, paths, b, "Copy", countJobDone, NULL);
	CHECK(job != NULL && jobsEnded == 0 && W_FileJobCount() == 1);
	CHECK(W_FileJobAnswer(W_JOB_REPLACE, False));
	W_FileJobsFinish();
	CHECK(jobsEnded == 1 && W_FileJobCount() == 0);
	{
		char line[16] = "";
		FILE *f;

		p = wstrprintf("%s/x.txt", b);
		f = fopen(p, "r");
		if (f) {
			if (fgets(line, sizeof(line), f) == NULL)
				line[0] = 0;
			fclose(f);
		}
		CHECK_STR(line, "new");	/* replaced */
		wfree(p);
		p = wstrprintf("%s/Trash/files/x.txt", data);
		CHECK(isFile(p));	/* the old one in the Trash */
		wfree(p);
	}

	/* a folder over a folder: merged, what is in both asked (kept both, for all) */
	{
		char *src = wstrprintf("%s/dir", a), *dst = wstrprintf("%s/dir", b), *q;

		mkdir(src, 0755);
		mkdir(dst, 0755);
		q = wstrprintf("%s/only-new", src);
		writeFile(q, "1");
		wfree(q);
		q = wstrprintf("%s/both", src);
		writeFile(q, "2");
		wfree(q);
		q = wstrprintf("%s/both", dst);
		writeFile(q, "3");
		wfree(q);
		WMEmptyArray(paths);
		WMAddToArray(paths, wstrdup(src));
		W_FileJobStart(tScreen, W_JOB_COPY, paths, b, "Copy", countJobDone, NULL);
		CHECK(W_FileJobAnswer(W_JOB_MERGE, False));
		W_FileJobsFinish();	/* what waits is answered: the next question gets "skip"... */
		q = wstrprintf("%s/only-new", dst);
		CHECK(isFile(q));	/* merged into the one there */
		wfree(q);
		wfree(src);
		wfree(dst);
	}

	/* a command as a job, in its folder */
	{
		char *argv[] = { "sh", "-c", "echo made > made.txt", NULL };

		jobsEnded = 0;
		W_FileJobCommand(tScreen, argv, base, "Make", countJobDone, NULL);
		W_FileJobsFinish();
		CHECK(jobsEnded == 1);
		p = wstrprintf("%s/made.txt", base);
		CHECK(isFile(p));
		wfree(p);
	}

	WMFreeArray(paths);
	if (oldData) {
		setenv("XDG_DATA_HOME", oldData, 1);
		wfree(oldData);
	} else {
		unsetenv("XDG_DATA_HOME");
	}
	CHECK(W_FileDelete(base) == NULL);
	wfree(a);
	wfree(b);
	wfree(data);
}

static int thumbsReady;

static void thumbReady(const char *path, void *data)
{
	(void)path;
	(void)data;
	thumbsReady++;
}

/* the Thumbnail Managing Standard: MD5 of the URI, made in the background, cached with Thumb::MTime */
/* a reader of the program's: files named *.test, drawn as a red page of 300 x 400 scaled to fit */
static int readerDraws;

static Bool testReads(const char *path, const char *type)
{
	size_t n = strlen(path);

	(void)type;
	return n > 5 && strcmp(path + n - 5, ".test") == 0;
}

static RImage *testDraw(const char *path, int pixels)
{
	RImage *image = RCreateImage((unsigned)(pixels * 3 / 4), (unsigned)pixels, False);
	RColor red = { 200, 0, 0, 255 };

	(void)path;
	readerDraws++;
	if (image)
		RClearImage(image, &red);
	return image;
}

static const WMThumbnailReader testReader = { testReads, testDraw };

static void testThumbnails(void)
{
	char base[256], *img, *cache, *uri, *md5, *file, *mt, *old = getenv("XDG_CACHE_HOME");
	RImage *pic, *t;
	struct stat st;

	md5 = W_MD5Hex("");
	CHECK_STR(md5, "d41d8cd98f00b204e9800998ecf8427e");
	wfree(md5);
	md5 = W_MD5Hex("file:///home/jens/photos/me.png");	/* the standard's example */
	CHECK_STR(md5, "c6ee772d9e49320e97ec29a7eb5b1697");
	wfree(md5);

	snprintf(base, sizeof(base), "/tmp/wings-thumbs-%ld", (long)getpid());
	mkdir(base, 0755);
	cache = wstrprintf("%s/cache", base);
	if (old)
		old = wstrdup(old);
	setenv("XDG_CACHE_HOME", cache, 1);
	img = wstrprintf("%s/picture.png", base);
	pic = RCreateImage(400, 200, True);
	CHECK(pic != NULL && RSaveImage(pic, img, "PNG"));
	RReleaseImage(pic);

	thumbsReady = 0;
	CHECK(W_Thumbnail(img, "image/png", 64, thumbReady, NULL) == NULL);	/* asked: made in the background */
	W_ThumbnailsFinish();
	CHECK(thumbsReady == 1);
	t = W_Thumbnail(img, "image/png", 64, thumbReady, NULL);
	CHECK(t && t->width == 128 && t->height == 64);	/* the normal size, its proportions kept */
	if (t)
		RReleaseImage(t);
	uri = wfileuri(img);
	md5 = W_MD5Hex(uri);
	file = wstrprintf("%s/thumbnails/normal/%s.png", cache, md5);
	CHECK(stat(file, &st) == 0 && (st.st_mode & 0777) == 0600);
	mt = RPNGText(file, "Thumb::MTime");
	{
		struct stat ist;

		CHECK(stat(img, &ist) == 0 && mt && strtoll(mt, NULL, 10) == (long long)ist.st_mtime);
	}
	free(mt);
	mt = RPNGText(file, "Thumb::URI");
	CHECK(mt && strcmp(mt, uri) == 0);
	free(mt);

	/* a file of a format of the program's: its reader draws it (no thumbnailer is installed here) */
	{
		char *book = wstrprintf("%s/book.test", base);
		FILE *f = fopen(book, "w");

		CHECK(f != NULL);
		if (f) {
			fputs("a book", f);
			fclose(f);
		}
		WMAddThumbnailReader(&testReader);
		WMAddThumbnailReader(&testReader);	/* added once */
		thumbsReady = readerDraws = 0;
		CHECK(W_Thumbnail(book, "application/x-test-book", 64, thumbReady, NULL) == NULL);
		W_ThumbnailsFinish();
		CHECK(thumbsReady == 1);
		CHECK_INT(readerDraws, 1);
		t = W_Thumbnail(book, "application/x-test-book", 64, thumbReady, NULL);
		CHECK(t && t->width == 96 && t->height == 128);	/* the normal size, the reader's proportions */
		if (t) {
			CHECK(t->data[((size_t)64 * (size_t)t->width + 48) * (t->format == RRGBAFormat ? 4 : 3)] == 200);
			RReleaseImage(t);
		}
		CHECK_INT(readerDraws, 1);	/* kept: not drawn again */
		wfree(book);
	}

	if (old) {
		setenv("XDG_CACHE_HOME", old, 1);
		wfree(old);
	} else {
		unsetenv("XDG_CACHE_HOME");
	}
	CHECK(W_FileDelete(base) == NULL);
	wfree(img);
	wfree(cache);
	wfree(uri);
	wfree(md5);
	wfree(file);
}

/* tabs: Ctrl+T on the folder shown, each its own folder, Ctrl+Tab between them, Ctrl+W */
static void testTabs(void)
{
	char base[256], *sub, *dir;
	WMFilePanel *fm;
	WMWidget *win;

	snprintf(base, sizeof(base), "/tmp/wings-tabs-%ld", (long)getpid());
	mkdir(base, 0755);
	sub = wstrprintf("%s/sub", base);
	mkdir(sub, 0755);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMShowFilePanelDirectory(fm, base);
	tKey(win, 't', "t", ControlMask);
	WMShowFilePanelDirectory(fm, sub);	/* the second tab goes into sub */
	tKey(win, WK_Tab, "\t", ControlMask);
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, base);	/* the first one where it was */
	wfree(dir);
	tKey(win, WK_Tab, "\t", ControlMask);
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, sub);
	wfree(dir);
	tKey(win, 'w', "w", ControlMask);	/* that one closed: the other shown */
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, base);
	wfree(dir);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
	wfree(sub);
}

static WMPropList *plDict(const char *k1, WMPropList *v1, ...)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);
	const char *k = k1;
	WMPropList *v = v1;
	va_list ap;

	va_start(ap, v1);
	while (k) {
		WMPropList *key = WMCreatePLString(k);

		WMPutInPLDictionary(d, key, v);
		WMReleasePropList(key);
		WMReleasePropList(v);
		k = va_arg(ap, const char *);
		if (k)
			v = va_arg(ap, WMPropList *);
	}
	va_end(ap);
	return d;
}

/* UDisks2's objects read: its file systems not of the system, their drives, where they are mounted */
static void testDevices(void)
{
	static const char mount[] = "/run/media/me/USB";
	WMPropList *usbFs, *usbBlock, *usb, *sysBlock, *sysFs, *sys, *drive, *objects, *points;
	WMArray *list;
	W_Device *d;

	points = WMCreatePLArray(WMCreatePLDataWithBytes((const unsigned char *)mount, sizeof(mount)), NULL);
	usbFs = plDict("MountPoints", points, NULL);
	usbBlock = plDict("HintSystem", WMCreatePLString("NO"), "HintIgnore", WMCreatePLString("NO"), "IdLabel", WMCreatePLString("USB"),
			  "Size", WMCreatePLString("16000000000"), "Drive", WMCreatePLString("/drives/usb"), NULL);
	usb = plDict("org.freedesktop.UDisks2.Block", usbBlock, "org.freedesktop.UDisks2.Filesystem", usbFs, NULL);
	sysBlock = plDict("HintSystem", WMCreatePLString("YES"), "IdLabel", WMCreatePLString("root"), NULL);
	sysFs = plDict("MountPoints", WMCreatePLArray(NULL), NULL);
	sys = plDict("org.freedesktop.UDisks2.Block", sysBlock, "org.freedesktop.UDisks2.Filesystem", sysFs, NULL);
	drive = plDict("org.freedesktop.UDisks2.Drive", plDict("Removable", WMCreatePLString("YES"), "Ejectable", WMCreatePLString("YES"),
							       "CanPowerOff", WMCreatePLString("YES"), NULL), NULL);
	objects = plDict("/block_devices/sdc1", usb, "/block_devices/sda1", sys, "/drives/usb", drive, NULL);
	list = W_DevicesFromObjects(objects);
	CHECK(WMGetArrayItemCount(list) == 1);	/* the system's not shown */
	d = WMGetArrayItemCount(list) ? WMGetFromArray(list, 0) : NULL;
	CHECK(d && strcmp(d->label, "USB") == 0 && d->mountPoint && strcmp(d->mountPoint, mount) == 0);
	CHECK(d && d->removable && d->ejectable && d->canPowerOff && strcmp(d->icon, "drive-removable-media") == 0);
	CHECK(d && d->drive && strcmp(d->drive, "/drives/usb") == 0);
	WMFreeArray(list);
	WMReleasePropList(objects);
}

/* remote addresses: read, their folder, the command that mounts them (no password on its line) */
static void testRemote(void)
{
	W_Remote *r = W_RemoteParse("sftp://me@host.example:2222/srv/my%20data");
	char *where, *env = NULL, *input = NULL, **argv, *old = getenv("XDG_RUNTIME_DIR");
	int i;

	CHECK(r && strcmp(r->scheme, "sftp") == 0 && strcmp(r->user, "me") == 0 && strcmp(r->host, "host.example") == 0);
	CHECK(r && r->port == 2222 && strcmp(r->path, "/srv/my data") == 0);
	if (old)
		old = wstrdup(old);
	setenv("XDG_RUNTIME_DIR", "/run/user/test", 1);
	where = r ? W_RemoteMountPoint(r) : NULL;
	CHECK(where && strncmp(where, "/run/user/test/libwings/mounts/sftp-me@host.example_srv_my_data", 62) == 0);
	CHECK(where && strchr(where + strlen("/run/user/test/libwings/mounts/"), '/') == NULL);	/* one folder */
	argv = r ? W_RemoteMountCommand(r, where, "secret", &env, &input) : NULL;
	if (argv) {
		/* sshfs or rclone, whichever is installed: never the password on the line */
		for (i = 0; argv[i]; i++)
			CHECK(strstr(argv[i], "secret") == NULL);
		CHECK((input && strstr(input, "secret")) || (env && strncmp(env, "RCLONE_SFTP_PASS=", 17) == 0));
		if (strcmp(argv[0], "rclone") == 0)
			CHECK(strstr(argv[2], "host=host.example") && strstr(argv[2], "user=me") && strstr(argv[2], "port=2222"));
		for (i = 0; argv[i]; i++)
			wfree(argv[i]);
		wfree(argv);
	}
	wfree(env);
	wfree(input);
	wfree(where);
	W_RemoteFree(r);
	r = W_RemoteParse("smb://server/share/folder");
	CHECK(r && strcmp(r->scheme, "smb") == 0 && r->user == NULL && strcmp(r->path, "/share/folder") == 0);
	W_RemoteFree(r);
	CHECK(W_RemoteParse("http://host/") == NULL && W_RemoteParse("sftp:///nohost") == NULL);
	/* FTP: by rclone, TLS asked for ftps */
	r = W_RemoteParse("ftps://me@files.example:2121/pub");
	CHECK(r && strcmp(r->scheme, "ftps") == 0 && r->port == 2121 && strcmp(r->path, "/pub") == 0);
	argv = r ? W_RemoteMountCommand(r, "/tmp/x", "secret", &env, &input) : NULL;
	if (argv) {
		CHECK(strcmp(argv[0], "rclone") == 0 && strstr(argv[2], ":ftp,host=files.example") &&
		      strstr(argv[2], "explicit_tls=true") && strstr(argv[2], "port=2121"));
		CHECK(env == NULL || strncmp(env, "RCLONE_FTP_PASS=", 16) == 0);
		for (i = 0; argv[i]; i++)
			wfree(argv[i]);
		wfree(argv);
	}
	wfree(env);
	wfree(input);
	env = input = NULL;
	W_RemoteFree(r);
	/* an address made from its parts, read back the same */
	where = W_RemoteURI("sftp", "me too", "host", 0, "/my data");
	CHECK_STR(where, "sftp://me%20too@host/my%20data");
	r = W_RemoteParse(where);
	CHECK(r && strcmp(r->user, "me too") == 0 && strcmp(r->path, "/my data") == 0);
	wfree(where);
	where = r ? W_RemoteToURI(r) : NULL;
	CHECK_STR(where, "sftp://me%20too@host/my%20data");
	wfree(where);
	W_RemoteFree(r);
	where = W_RemoteURI("smb", NULL, "10.0.0.2", 4450, "");
	CHECK_STR(where, "smb://10.0.0.2:4450");
	wfree(where);
	/* reached through another computer: a connection parameter of the user part, read back the same */
	r = W_RemoteParse("sftp://root;proxyjump=dev%40gateway.example%3A2222@inner/var/www");
	CHECK(r && strcmp(r->user, "root") == 0 && r->jump && strcmp(r->jump, "dev@gateway.example:2222") == 0 &&
	      strcmp(r->host, "inner") == 0 && strcmp(r->path, "/var/www") == 0);
	where = r ? W_RemoteToURI(r) : NULL;
	CHECK_STR(where, "sftp://root;proxyjump=dev%40gateway.example%3A2222@inner/var/www");
	wfree(where);
	if (r) {
		char **argv = W_RemoteMountCommand(r, "/tmp/m", NULL, &env, &input);
		Bool jumped = False;

		for (i = 0; argv && argv[i]; i++) {
			if (strcmp(argv[i], "ProxyJump=dev@gateway.example:2222") == 0)
				jumped = True;	/* sshfs */
			if (strcmp(argv[i], "-p") == 0)
				jumped = False;	/* no port given: none forced */
		}
		if (env && strstr(env, "RCLONE_SFTP_SSH=ssh -J dev@gateway.example:2222 -l root inner"))
			jumped = True;	/* rclone, through the system's ssh */
		CHECK(argv == NULL || jumped);
		for (i = 0; argv && argv[i]; i++)
			wfree(argv[i]);
		wfree(argv);
		wfree(env);
		wfree(input);
		env = input = NULL;
	}
	W_RemoteFree(r);
	/* a command of ssh, as typed in a terminal: its parts */
	r = W_RemoteParseCommand("ssh -J dev@gateway.example:2222 root@inner", "ssh", NULL);
	CHECK(r && strcmp(r->user, "root") == 0 && strcmp(r->host, "inner") == 0 && r->jump &&
	      strcmp(r->jump, "dev@gateway.example:2222") == 0 && r->port == 0);
	W_RemoteFree(r);
	r = W_RemoteParseCommand("/usr/bin/ssh -4A -p2200 -l me -o 'ProxyJump=a,b' inner ls -l", "ssh", NULL);
	CHECK(r && strcmp(r->user, "me") == 0 && strcmp(r->host, "inner") == 0 && r->port == 2200 && r->jump &&
	      strcmp(r->jump, "a,b") == 0);
	W_RemoteFree(r);
	r = W_RemoteParseCommand("-i key.pem -o Port=2201 ssh://ann@inner:2202", "ssh", NULL);
	CHECK(r && strcmp(r->user, "ann") == 0 && strcmp(r->host, "inner") == 0 && r->port == 2202 && r->jump == NULL);
	W_RemoteFree(r);
	CHECK(W_RemoteParseCommand("ssh -J gw", "ssh", NULL) == NULL);	/* no destination */
	/* the commands of the other kinds, pasted: their server, user, port, password */
	{
		char *pw = NULL;

		r = W_RemoteParseCommand("sftp -P 2200 -J gw me@inner:/srv/data", NULL, NULL);
		CHECK(r && strcmp(r->scheme, "sftp") == 0 && strcmp(r->user, "me") == 0 && r->port == 2200 &&
		      strcmp(r->jump, "gw") == 0 && strcmp(r->path, "/srv/data") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("scp -P 2201 ./local.txt me@inner:/tmp/", NULL, NULL);
		CHECK(r && strcmp(r->host, "inner") == 0 && r->port == 2201 && strcmp(r->path, "/tmp/") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("sshfs me@inner:/srv /mnt/x -o ProxyJump=gw,port=2202", NULL, NULL);
		CHECK(r && strcmp(r->jump, "gw") == 0 && r->port == 2202 && strcmp(r->path, "/srv") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("ftp files.example 2121", NULL, NULL);
		CHECK(r && strcmp(r->scheme, "ftp") == 0 && strcmp(r->host, "files.example") == 0 && r->port == 2121);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("lftp -u ann,s3cret -p 2121 ftps://files.example/pub", NULL, &pw);
		CHECK(r && strcmp(r->scheme, "ftps") == 0 && strcmp(r->user, "ann") == 0 && r->port == 2121 &&
		      strcmp(r->path, "/pub") == 0 && pw && strcmp(pw, "s3cret") == 0);
		W_RemoteFree(r);
		wfree(pw);
		r = W_RemoteParseCommand("smbclient //nas/Public -U WORK\\\\ann%pw -p 4450 -D docs", NULL, &pw);
		CHECK(r && strcmp(r->scheme, "smb") == 0 && strcmp(r->host, "nas") == 0 && strcmp(r->user, "ann") == 0 &&
		      r->port == 4450 && strcmp(r->path, "/Public/docs") == 0 && pw && strcmp(pw, "pw") == 0);
		W_RemoteFree(r);
		wfree(pw);
		r = W_RemoteParseCommand("smbclient --user=bob --port 445 //nas/share", NULL, NULL);
		CHECK(r && strcmp(r->user, "bob") == 0 && r->port == 445 && strcmp(r->path, "/share") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("\\\\nas\\My Share\\sub dir", NULL, NULL);
		CHECK(r && strcmp(r->scheme, "smb") == 0 && strcmp(r->host, "nas") == 0 && strcmp(r->path, "/My Share/sub dir") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("sudo-less mount -t cifs //nas/share /mnt -o username=ann,password=x,port=446", NULL, NULL);
		CHECK(r == NULL);	/* another program first: nothing read */
		r = W_RemoteParseCommand("mount -t cifs //nas/share /mnt -o username=ann,password=x,port=446", NULL, &pw);
		CHECK(r && strcmp(r->scheme, "smb") == 0 && strcmp(r->user, "ann") == 0 && r->port == 446 && pw &&
		      strcmp(pw, "x") == 0);
		W_RemoteFree(r);
		wfree(pw);
		r = W_RemoteParseCommand("cadaver https://ann:p%40ss@dav.example:8443/remote.php/dav", NULL, &pw);
		CHECK(r && strcmp(r->scheme, "davs") == 0 && strcmp(r->user, "ann") == 0 && r->port == 8443 &&
		      strcmp(r->path, "/remote.php/dav") == 0 && pw && strcmp(pw, "p@ss") == 0);
		W_RemoteFree(r);
		wfree(pw);
		r = W_RemoteParseCommand("http://dav.example/files", NULL, NULL);
		CHECK(r && strcmp(r->scheme, "dav") == 0 && strcmp(r->path, "/files") == 0);
		W_RemoteFree(r);
		/* a plain host: none of those, the kind of the pop-up says */
		CHECK(W_RemoteParseCommand("nas/share", NULL, NULL) == NULL);
		CHECK(W_RemoteParseCommand("root@inner", "ssh", NULL) == NULL);
	}
	/* options of ssh and the domain of SMB: kept in the address, read back the same, given to the mount */
	{
		char *pw = NULL;

		r = W_RemoteParseCommand("sudo -u me X=1 ssh -i '/k s/id' -o ServerAliveInterval=30 me@inner", NULL, NULL);
		CHECK(r && r->options && strcmp(r->options[0], "IdentityFile=/k s/id") == 0 &&
		      strcmp(r->options[1], "ServerAliveInterval=30") == 0 && r->options[2] == NULL);
		where = r ? W_RemoteToURI(r) : NULL;
		CHECK_STR(where, "sftp://me;IdentityFile=%2Fk%20s%2Fid,ServerAliveInterval=30@inner");
		W_RemoteFree(r);
		r = W_RemoteParse(where);
		wfree(where);
		CHECK(r && r->options && strcmp(r->options[0], "IdentityFile=/k s/id") == 0 && r->jump == NULL);
		if (r) {
			char **argv = W_RemoteMountCommand(r, "/tmp/m", NULL, &env, &input);
			Bool given = False;

			for (i = 0; argv && argv[i]; i++)
				given |= strcmp(argv[i], "IdentityFile=/k s/id") == 0;	/* sshfs */
			given |= env && strstr(env, "-o \"IdentityFile=/k s/id\"") != NULL;	/* rclone's ssh */
			CHECK(argv == NULL || given);
			for (i = 0; argv && argv[i]; i++)
				wfree(argv[i]);
			wfree(argv);
			wfree(env);
			wfree(input);
			env = input = NULL;
		}
		W_RemoteFree(r);
		/* sshfs -o: FUSE's options left, ssh's kept */
		r = W_RemoteParseCommand("sshfs -o reconnect,allow_other,ServerAliveInterval=15 me@inner:/srv /mnt", NULL, NULL);
		CHECK(r && (r->options == NULL || (strcmp(r->options[0], "ServerAliveInterval=15") == 0 && r->options[1] == NULL)));
		W_RemoteFree(r);
		r = W_RemoteParseCommand("smbclient //nas/P -U 'CORP\\ann%pw'", NULL, &pw);
		CHECK(r && strcmp(r->domain, "CORP") == 0 && strcmp(r->user, "ann") == 0 && pw && strcmp(pw, "pw") == 0);
		where = r ? W_RemoteToURI(r) : NULL;
		CHECK_STR(where, "smb://CORP;ann@nas/P");
		W_RemoteFree(r);
		wfree(pw);
		r = W_RemoteParse(where);
		wfree(where);
		CHECK(r && strcmp(r->domain, "CORP") == 0 && strcmp(r->user, "ann") == 0);
		W_RemoteFree(r);
		r = W_RemoteParseCommand("sudo mount -t cifs //nas/s /mnt -o workgroup=W,user=u", NULL, NULL);
		CHECK(r && strcmp(r->domain, "W") == 0 && strcmp(r->user, "u") == 0);
		W_RemoteFree(r);
		/* IPv6 */
		r = W_RemoteParseCommand("scp f me@[fe80::1]:/tmp/", NULL, NULL);
		CHECK(r && strcmp(r->host, "fe80::1") == 0 && strcmp(r->path, "/tmp/") == 0);
		where = r ? W_RemoteToURI(r) : NULL;
		CHECK_STR(where, "sftp://me@[fe80::1]/tmp/");
		W_RemoteFree(r);
		r = W_RemoteParse(where);
		wfree(where);
		CHECK(r && strcmp(r->host, "fe80::1") == 0);
		W_RemoteFree(r);
		r = W_RemoteParse("davs://[::1]:8443/dav");
		CHECK(r && strcmp(r->host, "::1") == 0 && r->port == 8443);
		W_RemoteFree(r);
	}
	/* no user, only the jump */
	r = W_RemoteParse("sftp://;proxyjump=gw@inner");
	CHECK(r && r->user == NULL && r->jump && strcmp(r->jump, "gw") == 0 && strcmp(r->host, "inner") == 0);
	W_RemoteFree(r);
	if (old) {
		setenv("XDG_RUNTIME_DIR", old, 1);
		wfree(old);
	} else {
		unsetenv("XDG_RUNTIME_DIR");
	}
}

/* what ssh says told plainly, the check and the terminal's commands, what a dead mount leaves */
static void testRemoteConnect(void)
{
	W_Remote *r = W_RemoteParse("sftp://root;proxyjump=dev%40gw%3A2222@inner/var/my%20www");
	char *why, *host, *print, **argv, *env;
	int kind, i;
	static const struct {
		const char *said;
		int kind;
	} cases[] = {
		{ "dev@gw: Permission denied (publickey).\r\nConnection closed by UNKNOWN port 65535\n", W_REMOTE_GATEWAY },
		{ "welcome\nroot@inner: Permission denied (publickey,password).\n", W_REMOTE_DENIED },
		{ "channel 0: open failed: connect failed: Name or service not known\nstdio forwarding failed\n", W_REMOTE_NOHOST },
		{ "channel 0: open failed: administratively prohibited: open failed\nstdio forwarding failed\n", W_REMOTE_NOHOST },
		{ "ssh: Could not resolve hostname gw: Name or service not known\n", W_REMOTE_GATEWAY },
		{ "ssh: connect to host gw port 2222: Connection refused\n", W_REMOTE_NOHOST },
		{ "subsystem request failed on channel 0\n", W_REMOTE_OTHER },
	};

	CHECK(r != NULL);
	if (r == NULL)
		return;
	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
		why = W_RemoteExplain(r, cases[i].said, &kind, &host, &print);
		CHECK_INT(kind, cases[i].kind);
		CHECK(why && *why && host == NULL && print == NULL);
		wfree(why);
	}
	why = W_RemoteExplain(r, "x\nwings-askpass-hostkey gw SHA256:abc+/1\nHost key verification failed.\n", &kind, &host, &print);
	CHECK_INT(kind, W_REMOTE_HOSTKEY);
	CHECK_STR(host, "gw");
	CHECK_STR(print, "SHA256:abc+/1");
	wfree(why);
	wfree(host);
	wfree(print);
	argv = W_RemoteTerminalCommand(r);	/* NULL: no ssh here */
	if (argv) {
		for (i = 0; argv[i + 1]; i++)
			;
		CHECK_STR(argv[i], "cd '/var/my www'; exec \"$SHELL\" -l");
		CHECK_STR(argv[i - 1], "inner");
		for (i = 0; argv[i]; i++)
			wfree(argv[i]);
		wfree(argv);
	}
	argv = W_RemoteCheckCommand(r, "secret", NULL, &env);
	if (argv) {
		for (i = 0; argv[i]; i++) {
			CHECK(strstr(argv[i], "secret") == NULL);	/* never on the line */
			wfree(argv[i]);
		}
		wfree(argv);
	}
	wfree(env);
	W_RemoteFree(r);
	r = W_RemoteParse("smb://nas/share");
	CHECK(W_RemoteTerminalCommand(r) == NULL);
	W_RemoteFree(r);
}

static int asksTold, asksOver;
static long long askValue[4];
static char askText[64];

static Bool askTold(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data)
{
	(void)a;
	(void)data;
	if (over) {
		asksOver++;
		return False;
	}
	asksTold++;
	if (index >= 0 && index < 4)
		askValue[index] = value;
	if (text)
		snprintf(askText, sizeof(askText), "%s", text);
	return True;
}

/* what is asked in the background: answered in order, then over; cancelled, nothing more is told */
static void testRemoteAsk(void)
{
	WMArray *paths = WMCreateArrayWithDestructor(4, wfree);
	char base[256], file[300], *mount;
	W_RemoteAsk *a;
	FILE *f;
	int i;

	snprintf(base, sizeof(base), "/tmp/wings-ask-%ld", (long)getpid());
	snprintf(file, sizeof(file), "%s/plain", base);
	mkdir(base, 0755);
	if ((f = fopen(file, "w")) != NULL) {
		fputs("hello\n", f);
		fclose(f);
	}
	WMAddToArray(paths, wstrdup(base));
	WMAddToArray(paths, wstrdup("/nonexistent/x"));
	a = W_RemoteAskStart(W_REMOTE_ASK_COUNT, paths, False, askTold, NULL);
	CHECK(a != NULL);
	for (i = 0; i < 200 && !asksOver; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_INT(asksTold, 2);
	CHECK_INT(asksOver, 1);
	CHECK_INT((int)askValue[0], 1);
	CHECK_INT((int)askValue[1], -1);
	W_RemoteAskCancel(a);
	WMEmptyArray(paths);
	WMAddToArray(paths, wstrdup(file));
	a = W_RemoteAskStart(W_REMOTE_ASK_TYPE, paths, False, askTold, NULL);
	for (i = 0; i < 200 && asksOver < 2; i++)
		WMProcessEvents(tScreen, 10);
	CHECK_STR(askText, "text/plain");
	W_RemoteAskCancel(a);
	{
		/* a folder told: each entry, its name whatever it has in it */
		char odd[300], *name;
		unsigned long mode;
		long long size, mtime;
		int may;

		snprintf(odd, sizeof(odd), "%s/a b:%%\xc3\xa9\n", base);
		unlink(file);
		CHECK((f = fopen(odd, "w")) != NULL);
		if (f) {
			fputs("12345", f);
			fclose(f);
		}
		WMEmptyArray(paths);
		WMAddToArray(paths, wstrdup(base));
		asksTold = asksOver = 0;
		a = W_RemoteAskStart(W_REMOTE_ASK_LIST, paths, False, askTold, NULL);
		for (i = 0; i < 200 && !asksOver; i++)
			WMProcessEvents(tScreen, 10);
		W_RemoteAskCancel(a);
		CHECK_INT(asksTold, 2);	/* it, and that it is all */
		CHECK_INT((int)askValue[0], 0);
		name = W_RemoteListed(askText, &mode, &size, &mtime, &may);
		CHECK(name && strcmp(name, strrchr(odd, '/') + 1) == 0);
		CHECK(name && size == 5 && S_ISREG(mode) && may == 0);
		wfree(name);
		CHECK(W_RemoteListed("x", &mode, &size, &mtime, &may) == NULL && W_RemoteListed(NULL, &mode, &size, &mtime, &may) == NULL);
	}
	asksTold = 0;
	a = W_RemoteAskStart(W_REMOTE_ASK_COUNT, paths, False, askTold, NULL);
	W_RemoteAskCancel(a);
	for (i = 0; i < 10; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(asksTold, 0);
	WMFreeArray(paths);
	CHECK(W_FileDelete(base) == NULL);
	CHECK(W_RemoteMountOf("/usr/share") == NULL && W_RemoteMountOf(NULL) == NULL);
	mount = W_RemoteMountOf("/usr");
	CHECK(mount == NULL);
	{
		W_Remote *r = W_RemoteParse("sftp://u@h/x");
		char *on = W_RemoteMountPoint(r), *in = wstrprintf("%s/a/b", on);

		mount = W_RemoteMountOf(in);
		CHECK(mount && strcmp(mount, on) == 0);
		wfree(mount);
		wfree(in);
		wfree(on);
		W_RemoteFree(r);
	}
}

/* --- the servers of the local network (multicast DNS answers) --- */

static int putName(unsigned char *p, const char *name)
{
	int o = 0;

	while (*name) {
		size_t n = strcspn(name, ".");

		p[o++] = (unsigned char)n;
		memcpy(p + o, name, n);
		o += (int)n;
		name += n;
		if (*name == '.')
			name++;
	}
	p[o++] = 0;
	return o;
}

static int putRecord(unsigned char *p, const char *name, int type, const unsigned char *data, int len)
{
	int o = putName(p, name);

	p[o++] = 0;
	p[o++] = (unsigned char)type;
	p[o++] = 0x80;
	p[o++] = 1;
	memset(p + o, 0, 3);
	p[o + 3] = 120;	/* TTL */
	o += 4;
	p[o++] = (unsigned char)(len >> 8);
	p[o++] = (unsigned char)len;
	memcpy(p + o, data, (size_t)len);
	return o + len;
}

static WMArray *foundServers;

static void serverFound(W_RemoteService *s, void *data)
{
	(void)data;
	WMAddToArray(foundServers, wstrprintf("%s|%s|%s", s->name, s->scheme, s->uri));
}

/* an answer with the PTR, SRV, TXT and A of a WebDAV server, another with an SSH one told in two kinds */
static void testRemoteBrowse(void)
{
	unsigned char msg[1500], rd[256];
	int o, n;
	W_RemoteBrowser *b;

	foundServers = WMCreateArrayWithDestructor(4, wfree);
	b = W_RemoteBrowse(serverFound, NULL, False);
	memset(msg, 0, 12);
	msg[2] = 0x84;	/* an answer, authoritative */
	msg[7] = 4;	/* four answers */
	o = 12;
	{
		/* the instance "My.NAS": one label with a dot in it */
		unsigned char lab[64];
		int k = 0;

		lab[k++] = 6;
		memcpy(lab + k, "My.NAS", 6);
		k += 6;
		k += putName(lab + k, "_webdav._tcp.local");
		memcpy(rd, lab, (size_t)k);
		n = k;
		o += putRecord(msg + o, "_webdav._tcp.local", 12, rd, n);
		/* SRV: priority, weight, port 8080, target nas.local */
		memset(rd, 0, 4);
		rd[4] = 8080 >> 8;
		rd[5] = 8080 & 255;
		n = 6 + putName(rd + 6, "nas.local");
		memcpy(msg + o, lab, (size_t)k);
		o += k;
		msg[o++] = 0; msg[o++] = 33; msg[o++] = 0x80; msg[o++] = 1;
		memset(msg + o, 0, 4); o += 4;
		msg[o++] = 0; msg[o++] = (unsigned char)n;
		memcpy(msg + o, rd, (size_t)n);
		o += n;
		/* TXT: path=/files */
		memcpy(msg + o, lab, (size_t)k);
		o += k;
		msg[o++] = 0; msg[o++] = 16; msg[o++] = 0x80; msg[o++] = 1;
		memset(msg + o, 0, 4); o += 4;
		msg[o++] = 0; msg[o++] = 12;
		msg[o++] = 11;
		memcpy(msg + o, "path=/files", 11);
		o += 11;
	}
	rd[0] = 192; rd[1] = 168; rd[2] = 1; rd[3] = 20;
	o += putRecord(msg + o, "nas.local", 1, rd, 4);
	W_RemoteBrowserRead(b, msg, o);
	W_RemoteBrowserUpdate(b, False);
	CHECK_INT(WMGetArrayItemCount(foundServers), 1);
	if (WMGetArrayItemCount(foundServers) == 1)
		CHECK_STR(WMGetFromArray(foundServers, 0), "My.NAS|dav|dav://192.168.1.20:8080/files");

	/* SSH and SFTP of the same host: one server; its address not yet known, then known */
	memset(msg, 0, 12);
	msg[2] = 0x84;
	msg[7] = 4;
	o = 12;
	n = putName(rd, "box._ssh._tcp.local");
	o += putRecord(msg + o, "_ssh._tcp.local", 12, rd, n);
	n = putName(rd, "box._sftp-ssh._tcp.local");
	o += putRecord(msg + o, "_sftp-ssh._tcp.local", 12, rd, n);
	memset(rd, 0, 6);
	rd[5] = 22;
	n = 6 + putName(rd + 6, "box.local");
	o += putRecord(msg + o, "box._ssh._tcp.local", 33, rd, n);
	o += putRecord(msg + o, "box._sftp-ssh._tcp.local", 33, rd, n);
	W_RemoteBrowserRead(b, msg, o);
	W_RemoteBrowserUpdate(b, False);
	CHECK_INT(WMGetArrayItemCount(foundServers), 1);	/* box.local's address asked, not known */
	memset(msg, 0, 12);
	msg[2] = 0x84;
	msg[7] = 1;
	rd[0] = 10; rd[1] = 0; rd[2] = 0; rd[3] = 7;
	o = 12 + putRecord(msg + 12, "box.local", 1, rd, 4);
	W_RemoteBrowserRead(b, msg, o);
	W_RemoteBrowserUpdate(b, False);
	CHECK_INT(WMGetArrayItemCount(foundServers), 2);
	if (WMGetArrayItemCount(foundServers) == 2)
		CHECK_STR(WMGetFromArray(foundServers, 1), "box|sftp|sftp://10.0.0.7");
	/* a broken answer (a name pointing at itself) read without harm */
	memset(msg, 0, 12);
	msg[2] = 0x84;
	msg[7] = 1;
	msg[12] = 0xc0;
	msg[13] = 12;
	W_RemoteBrowserRead(b, msg, 14);
	W_RemoteBrowseStop(b);
	WMFreeArray(foundServers);
}

static int probeAnswers, probeReached;

static void probeDone(Bool reached, const char *why, void *data)
{
	(void)why;
	(void)data;
	probeAnswers++;
	probeReached = reached;
}

/* whether a server answers: a port listened on here does, a closed one does not; told once */
static void testRemoteProbe(void)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0), i;
	struct sockaddr_in a;
	socklen_t len = sizeof(a);
	char *uri;
	W_Remote *r;
	W_RemoteProbe *p;

	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(fd, 1) == 0);
	getsockname(fd, (struct sockaddr *)&a, &len);
	uri = wstrprintf("sftp://127.0.0.1:%d/", ntohs(a.sin_port));
	r = W_RemoteParse(uri);
	probeAnswers = 0;
	W_RemoteProbeStart(r, probeDone, NULL);
	for (i = 0; i < 200 && probeAnswers == 0; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(probeAnswers, 1);
	CHECK(probeReached);
	W_RemoteFree(r);
	wfree(uri);
	close(fd);	/* the port closed: refused */
	uri = wstrprintf("sftp://127.0.0.1:%d/", ntohs(a.sin_port));
	r = W_RemoteParse(uri);
	probeAnswers = 0;
	W_RemoteProbeStart(r, probeDone, NULL);
	for (i = 0; i < 200 && probeAnswers == 0; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(probeAnswers, 1);
	CHECK(!probeReached);
	/* cancelled: never told */
	probeAnswers = 0;
	p = W_RemoteProbeStart(r, probeDone, NULL);
	W_RemoteProbeCancel(p);
	for (i = 0; i < 20; i++)
		WMProcessEvents(tScreen, 5);
	CHECK_INT(probeAnswers, 0);
	W_RemoteFree(r);
	wfree(uri);
}

/* Copy Location (Ctrl+Alt+C): the folder viewed as text on the clipboard, the files copied before let go */
static void testCopyLocation(void)
{
	char base[256], *text;
	WMFilePanel *fm;
	WMWidget *win;
	WMData *d;

	snprintf(base, sizeof(base), "/tmp/wings-location-%ld", (long)getpid());
	mkdir(base, 0755);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMShowFilePanelDirectory(fm, base);
	tKey(win, 'c', "c", ControlMask | Mod1Mask);
	d = W_ConvertSelection(tScreen, WMSelectionClipboard, "text/plain;charset=utf-8");
	text = d ? wstrndup(WMDataBytes(d), (size_t)WMGetDataLength(d)) : NULL;
	CHECK_STR(text, base);
	wfree(text);
	if (d)
		WMReleaseData(d);
	/* no files to paste in it */
	CHECK(W_ConvertSelection(tScreen, WMSelectionClipboard, "text/uri-list") == NULL ||
	      WMGetDataLength(W_ConvertSelection(tScreen, WMSelectionClipboard, "text/uri-list")) > 0);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
}

/* a server's address typed in the location bar: the Network page, in the window, the address in its fields */
static void testNetworkPage(void)
{
	char base[256], *title, *dir;
	WMFilePanel *fm;
	WMWidget *win;

	snprintf(base, sizeof(base), "/tmp/wings-network-%ld", (long)getpid());
	mkdir(base, 0755);
	fm = WMCreateFileManagerPanel(tScreen, NULL, NULL);
	win = (WMWidget *)WMGetFilePanelWindow(fm);
	WMShowFilePanelDirectory(fm, base);
	tKey(win, 'l', "l", ControlMask);
	tType(win, "sftp://me@127.0.0.1:1/srv");	/* local: no name looked up, refused at once */
	tKey(win, WK_Return, "\r", 0);
	/* the page's title, not the folder's (in the language of the session) */
	title = WMGetWindowTitle((WMWindow *)win);
	CHECK(title && strcmp(title, strrchr(base, '/') + 1) != 0);
	/* Back: the folder it was opened from */
	tKey(win, WK_Left, NULL, Mod1Mask);
	dir = WMGetFilePanelDirectory(fm);
	CHECK_STR(dir, base);
	wfree(dir);
	title = WMGetWindowTitle((WMWindow *)win);
	CHECK_STR(title, strrchr(base, '/') + 1);
	WMFreeFilePanel(fm);
	CHECK(W_FileDelete(base) == NULL);
}

static int fontActions;

static void fontAction(void *panel, void *data)
{
	(void)panel;
	(void)data;
	fontActions++;
}

static void testFontPanel(void)
{
	WMFontPanel *fp = WMGetFontPanel(tScreen);
	WMFont *font;
	char *name;

	WMShowFontPanel(fp);
	WMSetFontPanelAction(fp, fontAction, NULL);
	WMSetFontPanelFont(fp, "Mono:bold:pixelsize=14");
	font = WMGetFontPanelFont(fp);
	CHECK(font != NULL);
	CHECK_INT(WMFontPixelSize(font), 14);
	CHECK_INT(WMWidthOfString(font, "iii", 3), WMWidthOfString(font, "WWW", 3));
	WMReleaseFont(font);
	name = WMGetFontPanelFontName(fp);
	CHECK_STR(name, "Mono:pixelsize=14:bold");
	wfree(name);
	fontActions = 0;
	tKey(WMGetFontPanelWindow(fp), WK_Return, "\r", 0);
	CHECK_INT(fontActions, 1);

	/* maximized: the buttons follow the bottom right corner */
	WMResizeWidget(WMGetFontPanelWindow(fp), 800, 600);
	tClick(WMGetFontPanelWindow(fp), 800 - 45, 600 - 20);
	CHECK_INT(fontActions, 2);
	WMResizeWidget(WMGetFontPanelWindow(fp), 320, 270);
	tClick(WMGetFontPanelWindow(fp), 320 - 45, 270 - 20);
	CHECK_INT(fontActions, 3);
	WMHideFontPanel(fp);
}

static int colorActions;

static void colorAction(void *panel, void *data)
{
	(void)panel;
	(void)data;
	colorActions++;
}

/* the wheel of the color panel: the largest square view in it; its center, in the window */
/* the side of the wheel: the largest square view in the window */
static int wheelSide(WMWindow *w)
{
	WMView *top = WMWidgetView(w);
	WMSize size = WMGetViewSize(top);
	int x, y, best = 0;

	for (y = 0; y < (int)size.height; y += 8)
		for (x = 0; x < (int)size.width; x += 8) {
			WMView *v = WMViewAtPoint(top, x, y);
			WMSize vs = WMGetViewSize(v);

			if (v != top && vs.width == vs.height && (int)vs.width > best)
				best = (int)vs.width;
		}
	return best;
}

static WMPoint wheelCenter(WMWindow *w)
{
	WMView *top = WMWidgetView(w), *best = NULL;
	WMSize size = WMGetViewSize(top);
	WMPoint at = { 0, 0 }, tp = WMGetViewScreenPosition(top);
	int x, y;

	for (y = 0; y < (int)size.height; y += 8)
		for (x = 0; x < (int)size.width; x += 8) {
			WMView *v = WMViewAtPoint(top, x, y);
			WMSize vs = WMGetViewSize(v);

			if (v != top && vs.width == vs.height && vs.width >= 100 &&
			    (best == NULL || vs.width > WMGetViewSize(best).width))
				best = v;
		}
	if (best) {
		WMPoint p = WMGetViewScreenPosition(best);

		at.x = p.x - tp.x + (int)WMGetViewSize(best).width / 2 - 1;
		at.y = p.y - tp.y + (int)WMGetViewSize(best).height / 2 - 1;
	}
	return at;
}

static void testColorPanel(void)
{
	WMColorPanel *cp = WMGetColorPanel(tScreen);
	WMColor *c = WMCreateRGBColor(tScreen, 0x1111, 0x8888, 0xffff, True);
	WMColor *got;

	WMShowColorPanel(cp);
	WMSetColorPanelAction(cp, colorAction, NULL);
	WMSetColorPanelColor(cp, c);
	got = WMGetColorPanelColor(cp);
	CHECK_INT(WMRedComponentOfColor(got) >> 8, 0x11);
	CHECK_INT(WMBlueComponentOfColor(got) >> 8, 0xff);
	WMReleaseColor(c);

	CHECK_INT(WMGetColorPanelPickerMode(cp), WMWheelModeColorPanel);
	WMSetColorPanelPickerMode(cp, WMRGBModeColorPanel);
	CHECK_INT(WMGetColorPanelPickerMode(cp), WMRGBModeColorPanel);
	WMFlushScreen(tScreen);

	/* the wheel: clicking its center gives a gray (no saturation) */
	WMSetColorPanelPickerMode(cp, WMWheelModeColorPanel);
	colorActions = 0;
	{
		WMWindow *w = WMGetColorPanelWindow(cp);
		WMPoint c = wheelCenter(w);
		WMView *wheel = WMViewAtPoint(WMWidgetView(w), c.x, c.y);
		WMEvent ev;

		memset(&ev, 0, sizeof(ev));
		ev.window = WMWidgetView(w);
		ev.x = c.x;
		ev.y = c.y;
		ev.type = MotionNotify;
		WMHandleEvent(&ev);
		ev.type = ButtonPress;
		ev.button = Button1;
		WMHandleEvent(&ev);
		ev.type = ButtonRelease;
		ev.state = Button1Mask;
		WMHandleEvent(&ev);
		CHECK(wheel != WMWidgetView(w));
	}
	CHECK_INT(colorActions, 1);
	got = WMGetColorPanelColor(cp);
	CHECK(abs((int)(WMRedComponentOfColor(got) >> 8) - (int)(WMBlueComponentOfColor(got) >> 8)) < 8);

	/* from black: the wheel shows the hues, a click on one gives it at full brightness, not black */
	{
		WMColor *black = WMCreateRGBColor(tScreen, 0, 0, 0, True);
		WMWindow *w = WMGetColorPanelWindow(cp);
		WMEvent ev;

		WMSetColorPanelColor(cp, black);
		WMReleaseColor(black);
		memset(&ev, 0, sizeof(ev));
		ev.window = WMWidgetView(w);
		ev.x = wheelCenter(w).x + 80;	/* right of the center: red */
		ev.y = wheelCenter(w).y;
		ev.type = MotionNotify;
		WMHandleEvent(&ev);
		ev.type = ButtonPress;
		ev.button = Button1;
		WMHandleEvent(&ev);
		ev.type = ButtonRelease;
		ev.state = Button1Mask;
		WMHandleEvent(&ev);
		got = WMGetColorPanelColor(cp);
		CHECK((WMRedComponentOfColor(got) >> 8) > 0xe0);
		CHECK((WMGreenComponentOfColor(got) >> 8) < 0x80);
	}

	/* the window larger: the wheel as large as its area lets it at the flush, still a square */
	{
		WMWindow *w = WMGetColorPanelWindow(cp);
		WMSize was = WMGetViewSize(WMWidgetView(w));
		int side = wheelSide(w);

		WMResizeWidget(w, was.width + 120, was.height + 120);
		WMFlushScreen(tScreen);
		CHECK(side >= 100);
		CHECK(wheelSide(w) > side);
		WMResizeWidget(w, was.width, was.height);
		WMFlushScreen(tScreen);
		CHECK_INT(wheelSide(w), side);
	}

	/* a color well follows the panel while active */
	{
		WMWindow *w = WMCreateWindow(tScreen, "well");
		WMColorWell *well = WMCreateColorWell(w);
		WMColor *green = WMCreateRGBColor(tScreen, 0, 0xffff, 0, True);

		WMRealizeWidget(w);
		WMMapSubwidgets(w);
		WMMapWidget(w);
		tClick(well, 3, 3);	/* the border activates it */
		WMSetColorPanelColor(cp, green);
		/* only user changes are forwarded: simulate one through the RGB mode */
		WMSetColorPanelPickerMode(cp, WMRGBModeColorPanel);
		WMPostNotificationName(WMColorPanelColorChangedNotification, cp, NULL);
		CHECK(WMIsColorEqualToColor(WMGetColorWellColor(well), green));
		WMReleaseColor(green);
		WMDestroyWidget(w);
	}

	/* the color list mode */
	WMSetColorPanelPickerMode(cp, WMColorListModeColorPanel);
	WMCloseColorPanel(cp);
}

static void testIconChooser(void)
{
	char *s;

	/* the name given is in the field; typing adds to it, Return gives it */
	queueText("-x");
	queueKey(WK_Return, "\r");
	s = WMRunIconChooserPanel(tScreen, NULL, "Icon", "folder");
	CHECK(s != NULL);
	if (s)
		CHECK_STR(s, "folder-x");
	wfree(s);
	/* Escape: none */
	queueKey(WK_Escape, NULL);
	s = WMRunIconChooserPanel(tScreen, NULL, "Icon", "folder");
	CHECK(s == NULL);
}

/* a name wider than its place: its middle cut, its start and its ending kept, no character broken */
static void testElidedMiddle(void)
{
	WMFont *font = tScreen->normalFont;
	const char *name = "relat\xc3\xb3rio_\xc3\xa7\xc3\xa3\xc3\xa7\xc3\xa3\xc3\xa7\xc3\xa3_2026_final.csv";
	int whole = WMWidthOfString(font, name, -1), w;
	char *s = W_ElidedMiddle(font, name, whole);

	CHECK_STR(s, name);
	wfree(s);
	for (w = whole - 1; w > whole / 3; w--) {
		const char *cut;
		size_t i, tail;

		s = W_ElidedMiddle(font, name, w);
		CHECK(WMWidthOfString(font, s, -1) <= w);
		cut = strstr(s, "\xe2\x80\xa6");
		CHECK(cut != NULL);
		if (cut) {
			tail = strlen(cut + 3);
			CHECK(strncmp(s, name, (size_t)(cut - s)) == 0 && cut > s);
			CHECK(strcmp(name + strlen(name) - tail, cut + 3) == 0 && tail >= 4);
		}
		for (i = 0; s[i];) {
			unsigned cp;
			int n = wutf8_decode(s + i, strlen(s + i), &cp);

			CHECK(cp != 0xFFFD);
			i += (size_t)WMAX(1, n);
		}
		wfree(s);
	}
	s = W_ElidedMiddle(font, name, 0);
	CHECK_STR(s, "\xe2\x80\xa6");
	wfree(s);
}

int main(void)
{
	/* the views of the folders in a directory of the test's own, not the person's */
	char state[] = "/tmp/wings-state-XXXXXX";

	if (mkdtemp(state) == NULL)
		return 1;
	setenv("XDG_STATE_HOME", state, 1);
	tOpenScreen();
	RUN(testAlertPanel);
	RUN(testInputPanel);
	RUN(testGenericPanel);
	RUN(testFilePanel);
	RUN(testElidedMiddle);
	RUN(testFileOperations);
	RUN(testClipboard);
	RUN(testViewStays);
	RUN(testTypeAhead);
	RUN(testFolderChanges);
	RUN(testLargeFolder);
	RUN(testUndo);
	RUN(testSearch);
	RUN(testRecent);
	RUN(testRenameMany);
	RUN(testFileJobs);
	RUN(testDeleteJob);
	RUN(testThumbnails);
	RUN(testTabs);
	RUN(testDevices);
	RUN(testRemote);
	RUN(testRemoteConnect);
	RUN(testRemoteAsk);
	RUN(testRemoteBrowse);
	RUN(testRemoteProbe);
	RUN(testCopyLocation);
	RUN(testNetworkPage);
	RUN(testFontPanel);
	RUN(testColorPanel);
	RUN(testIconChooser);
	tCloseScreen();
	W_FileDelete(state);
	return testsDone();
}
