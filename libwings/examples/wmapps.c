/*
 * wmapps.c -- Waymaker's root menu, in a libwings program
 *
 * The example of libwings' menus: the menu of the session, as the
 * compositor shows it on a right click on the workspace. The same entries
 * (the user's $XDG_CONFIG_HOME/waymaker/WMRootMenu, else Waymaker's own
 * menu: the applications of the system by category with the icons of the
 * theme, a terminal, the session), the same look (the style of the
 * session: MenuStyle, MenuTitleBack, HighlightColor, MenuTitleFont...,
 * which libwings menus read from Waymaker's domain) and the same
 * behaviour: a right click opens it under the pointer, the pointer on the
 * middle of its title, a second one closes it; the entries open their
 * submenus under the pointer, the title tears it off, the keyboard moves
 * in it. The button opens it as from the keyboard, its first entry chosen.
 *
 *   wmapps                 on Wayland
 *   wmapps -snapshot FILE  renders the open menu and a submenu to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static WMMenu *rootMenu;
static WMButton *button;
static WMLabel *hint;

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

/* a command line through the shell, detached from us */
static void spawn(const char *line)
{
	pid_t pid = fork();

	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			execl("/bin/sh", "sh", "-c", line, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
}

/* the commands of WMRootMenu that a program can carry out; the others are the compositor's */
static void run(const char *command, const char *parameter, void *data)
{
	(void)data;
	if ((strcmp(command, "EXEC") == 0 || strcmp(command, "SHEXEC") == 0) && parameter)
		spawn(parameter);
	else if (strcmp(command, "EXIT") == 0 || strcmp(command, "SHUTDOWN") == 0)
		exit(0);
	else
		fprintf(stderr, "wmapps: %s is Waymaker's (the root menu of the compositor)\n", command);
}

static const WMMenuCommands commands = { run, NULL, NULL };

/* Waymaker's menu when the user has none (src/rootmenu.c), without what only the compositor has */
static WMMenu *defaultMenu(WMScreen *scr)
{
	WMDesktopEntry *term = WMFindApplication("wterm");
	char text[1024];
	WMPropList *def;
	WMMenu *menu;

	snprintf(text, sizeof(text),
		 "(\"Waymaker\","
		 " (\"Applications\", APPLICATIONS_MENU),"
		 " (\"Terminal\", ICON, \"utilities-terminal\", EXEC, \"%s\"),"
		 " (\"Exit\", ICON, \"system-shutdown\","
		 "  (\"Exit Menu\", EXIT)))",
		 term ? "wterm" : "xterm");
	def = WMCreatePropListFromDescription(text);
	menu = def ? WMCreateMenuFromPropList(scr, def, &commands) : NULL;
	if (def)
		WMReleasePropList(def);
	return menu ? menu : WMCreateMenu(scr, "Waymaker");
}

static WMMenu *buildRootMenu(WMScreen *scr)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char *path = xdg && *xdg ? wstrprintf("%s/waymaker/WMRootMenu", xdg)
				 : wstrprintf("%s/.config/waymaker/WMRootMenu", home ? home : ".");
	WMMenu *menu = access(path, R_OK) == 0 ? WMCreateMenuFromFile(scr, path, &commands) : NULL;

	wfree(path);
	return menu ? menu : defaultMenu(scr);
}

/* the button: as the root menu key, under the button with its first entry chosen */
static void showMenu(WMWidget *w, void *data)
{
	WMPoint p = WMGetViewScreenPosition(WMWidgetView(button));

	(void)w;
	(void)data;
	if (WMIsMenuVisible(rootMenu))
		WMCloseMenu(rootMenu);
	else
		WMPopUpMenuForKeyboard(rootMenu, WMWidgetView(button), p.x, p.y + (int)WMWidgetHeight(button));
}

/* a right click: under the pointer, the pointer on the middle of the title; a second one closes it */
static void rightClick(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type != ButtonPress || ev->button != Button3)
		return;
	if (WMIsMenuVisible(rootMenu)) {
		WMCloseMenu(rootMenu);
	} else {
		WMSize size = WMGetMenuSize(rootMenu);

		WMPopUpMenuFromView(rootMenu, ev->window, ev->x_root - (int)size.width / 2, ev->y_root - 8);
	}
}

/* the button and its hint stay in the middle of the window */
static void layout(void *self, WMNotification *notif)
{
	WMSize size = WMGetViewSize(WMWidgetView(self));
	int x = ((int)size.width - 220) / 2, y = ((int)size.height - 50) / 2;

	(void)notif;
	WMMoveWidget(button, x, y);
	WMMoveWidget(hint, x, y + 32);
}

static int snapCategory;	/* -snapshot FILE N: the Nth category opened (0, the first) */

static void snapshot(WMScreen *scr, const char *file)
{
	RImage *img;
	WMEvent ev;
	WMPoint p;
	int i;

	showMenu(NULL, NULL);
	WMFlushScreen(scr);
	/* the pointer over "Applications", then over the first category */
	memset(&ev, 0, sizeof(ev));
	ev.type = MotionNotify;
	ev.window = NULL;
	for (i = 0; i < 2; i++) {
		WMMenu *m = i == 0 ? rootMenu : WMGetMenuItemSubmenu(WMGetMenuItemAt(rootMenu, 0));
		int row = i == 0 ? 0 : snapCategory;
		WMView *v = WMGetMenuView(m);

		p = WMGetViewScreenPosition(v);
		ev.window = v;
		ev.x = 30;
		ev.y = (WMGetMenuTitle(m) ? 30 : 10) + row * (int)(WMGetMenuSize(m).height - (WMGetMenuTitle(m) ? 22 : 0)) / (WMGetMenuItemCount(m) > 0 ? WMGetMenuItemCount(m) : 1);	/* the entry */
		ev.x_root = p.x + ev.x;
		ev.y_root = p.y + ev.y;
		WMHandleEvent(&ev);
		WMFlushScreen(scr);
	}
	img = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	if (img) {
		RSaveImage(img, file, "PNG");
		RReleaseImage(img);
	}
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	const char *snap = NULL;

	signal(SIGCHLD, SIG_IGN);	/* the launched programs are not ours to wait for */
	WMInitializeApplication("WMApps", &argc, argv);
	if (argc > 3)
		snapCategory = atoi(argv[3]);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(900, 700)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;
	win = WMCreateWindow(scr, "wmapps");
	WMSetWindowTitle(win, "Root Menu");
	WMSetWindowCloseAction(win, quit, NULL);
	WMResizeWidget(win, 240, 70);
	button = WMCreateButton(win, WBTMomentaryPush);
	WMSetButtonText(button, "Menu");
	WMResizeWidget(button, 220, 24);
	WMSetButtonAction(button, showMenu, NULL);
	hint = WMCreateLabel(win);
	WMSetLabelText(hint, "or a right click here");
	WMSetLabelTextAlignment(hint, WACenter);
	WMResizeWidget(hint, 220, 18);
	layout(win, NULL);
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(layout, win, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMCreateEventHandler(WMWidgetView(win), ButtonPressMask, rightClick, NULL);
	rootMenu = buildRootMenu(scr);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		snapshot(scr, snap);
		WMDestroyMenu(rootMenu);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
