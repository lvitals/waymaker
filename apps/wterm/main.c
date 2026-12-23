/*
 * main.c -- wterm, the terminal emulator of Waymaker
 *
 * Command line options follow rxvt-unicode. Defaults come from the
 * "WTerm" domain of the user defaults ($XDG_CONFIG_HOME/waymaker/WTerm),
 * a property list such as:
 *
 *   {
 *     font = "Mono:pixelsize=15";
 *     foreground = "#d0d0d0";
 *     background = "#1c1c1c";
 *     color4 = "#5f87d7";
 *     saveLines = 5000;
 *     scrollBar = YES;
 *   }
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "prefs.h"
#include "show.h"
#include "termview.h"
#include "vt.h"

#include <WINGs/WDesktop.h>

#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>


static Bool printOnly;	/* -print-config */
static char **showFiles;	/* -show: the pictures, shown in this terminal */

static void usage(FILE *out)
{
	fputs(_("usage: wterm [options] [-e command [args...]]\n"
	      "  -geometry COLSxROWS   size in characters, default 100x30 (also -g)\n"
	      "  -fn FONT              font, e.g. \"Adwaita Mono:pixelsize=15\" or \"monospace:size=11\"\n"
	      "                        (default: the system monospace font, 15 px)\n"
	      "  -fg COLOR, -bg COLOR  foreground and background colors\n"
	      "  -cr COLOR             cursor color\n"
	      "  -color0..15 COLOR     palette entries\n"
	      "  -sl LINES             scrollback lines (default 1000)\n"
	      "  -sb / +sb             show / hide the scroll bar\n"
	      "  -sr / +sr             scroll bar on the right / left\n"
	      "  -sp / +sp             scroll bar pinned in its own column / over the text (default)\n"
	      "  -ss STYLE             scroll bar style: classic (default) or modern\n"
	      "  -si / +si             (do not) scroll to the bottom on output\n"
	      "  -sk / +sk             (do not) scroll to the bottom on a key press\n"
	      "  -b PIXELS             internal border width\n"
	      "  -T, -title TEXT       window title\n"
	      "  -name NAME            application name\n"
	      "  -tn TERM              value of TERM (default xterm-256color)\n"
	      "  -cd DIR               working directory\n"
	      "  -ls / +ls             (do not) start a login shell\n"
	      "  -hold / +hold         (do not) keep the window after the program exits\n"
	      "  -vb / +vb             visual / audible bell\n"
	      "  -bc / +bc             blinking / steady cursor\n"
	      "  -e COMMAND [ARGS]     run COMMAND instead of the shell (must be last)\n"
	      "  -print-config         print every setting as a WTerm configuration file\n"
	      "  -show FILE...         show the pictures in the terminal this runs in (must be last)\n"
	      "  -help, -version\n"), out);
}

static Bool parseGeometry(const char *s, int *cols, int *rows)
{
	int c, r;
	char x;

	if (sscanf(s, "%d%c%d", &c, &x, &r) != 3 || (x != 'x' && x != 'X') || c < 2 || r < 1)
		return False;
	*cols = c;
	*rows = r;
	return True;
}

static char *defString(WMUserDefaults *ud, const char *key)
{
	return ud ? WMGetUDStringForKey(ud, key) : NULL;
}

static void defBool(WMUserDefaults *ud, const char *key, Bool *value)
{
	if (ud && WMGetUDObjectForKey(ud, key))
		*value = WMGetUDBoolForKey(ud, key);
}

static void defInt(WMUserDefaults *ud, const char *key, int *value)
{
	if (ud && WMGetUDObjectForKey(ud, key))
		*value = WMGetUDIntegerForKey(ud, key);
}

static int parseCursorShape(const char *s)
{
	if (strcasecmp(s, "underline") == 0)
		return 1;
	if (strcasecmp(s, "bar") == 0 || strcasecmp(s, "beam") == 0)
		return 2;
	return 0;
}

/* shell = "/usr/bin/fish"; or shell = ("/bin/bash", "--norc"); */
static char **defCommand(WMUserDefaults *ud, const char *key)
{
	WMPropList *pl = WMGetUDObjectForKey(ud, key);
	static char **argv;	/* lives as long as the program, as the database strings */
	int i, n;

	if (pl == NULL)
		return NULL;
	if (WMIsPLString(pl)) {
		argv = wrealloc(argv, 2 * sizeof(char *));
		argv[1] = NULL;
		argv[0] = WMGetFromPLString(pl);
		return argv;
	}
	if (!WMIsPLArray(pl) || (n = WMGetPropListItemCount(pl)) == 0)
		return NULL;
	argv = wrealloc(argv, (size_t)(n + 1) * sizeof(char *));
	argv[n] = NULL;
	for (i = 0; i < n; i++) {
		WMPropList *item = WMGetFromPLArray(pl, i);

		argv[i] = WMIsPLString(item) ? WMGetFromPLString(item) : "";
	}
	return argv;
}

static void loadDefaults(TermConfig *cfg, const char **title)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	char key[16];
	char *s;
	int i, fontSize = 0;

	if (ud == NULL)
		return;
	/* the strings stay owned by the database, which lives until exit */
	if ((s = defString(ud, "font")) != NULL)
		cfg->font = s;
	defInt(ud, "fontSize", &fontSize);
	if ((s = defString(ud, "foreground")) != NULL)
		cfg->foreground = s;
	if ((s = defString(ud, "background")) != NULL)
		cfg->background = s;
	if ((s = defString(ud, "cursorColor")) != NULL)
		cfg->cursorColor = s;
	if ((s = defString(ud, "troughColor")) != NULL)
		cfg->troughColor = s;
	if ((s = defString(ud, "scrollColor")) != NULL)
		cfg->scrollColor = s;
	if ((s = defString(ud, "highlightColor")) != NULL)
		cfg->highlightColor = s;
	if ((s = defString(ud, "highlightTextColor")) != NULL)
		cfg->highlightTextColor = s;
	if ((s = defString(ud, "cursorShape")) != NULL)
		cfg->cursorShape = parseCursorShape(s);
	if ((s = defString(ud, "termName")) != NULL)
		cfg->termName = s;
	if ((s = defString(ud, "title")) != NULL)
		*title = s;
	if ((s = defString(ud, "geometry")) != NULL)
		parseGeometry(s, &cfg->cols, &cfg->rows);
	if ((s = defString(ud, "scrollStyle")) != NULL)
		cfg->scrollStyle = s;
	if ((s = defString(ud, "cutchars")) != NULL)
		cfg->cutChars = s;
	if ((s = defString(ud, "workingDirectory")) != NULL)
		cfg->cwd = s;
	cfg->command = defCommand(ud, "shell");
	for (i = 0; i < 16; i++) {
		snprintf(key, sizeof(key), "color%d", i);
		if ((s = defString(ud, key)) != NULL)
			cfg->colors[i] = s;
	}
	for (i = 0; i < TV_ACTION_COUNT; i++)
		if ((s = defString(ud, TVActionNames[i])) != NULL)
			cfg->keys[i] = s;
	defInt(ud, "saveLines", &cfg->saveLines);
	defInt(ud, "opacity", &cfg->opacity);
	defBool(ud, "unlimitedScrollback", &cfg->unlimitedScrollback);
	defInt(ud, "internalBorder", &cfg->border);
	defInt(ud, "cursorBlinkTime", &cfg->cursorBlinkTime);
	defInt(ud, "wheelScrollLines", &cfg->wheelScrollLines);
	defBool(ud, "scrollBar", &cfg->scrollBar);
	defBool(ud, "scrollBarSystem", &cfg->scrollBarSystem);
	defBool(ud, "scrollBar_right", &cfg->scrollBarRight);
	defBool(ud, "scrollBarAutoHide", &cfg->scrollBarAutoHide);
	defBool(ud, "scrollBarPinned", &cfg->scrollBarPinned);
	defInt(ud, "scrollBarWidth", &cfg->scrollBarWidth);
	defInt(ud, "scrollBarFadeTime", &cfg->scrollBarFadeTime);
	defInt(ud, "scrollBarHideDelay", &cfg->scrollBarHideDelay);
	defBool(ud, "scrollTtyOutput", &cfg->scrollTtyOutput);
	defBool(ud, "scrollTtyKeypress", &cfg->scrollTtyKeypress);
	defBool(ud, "visualBell", &cfg->visualBell);
	defBool(ud, "cursorBlink", &cfg->cursorBlink);
	defBool(ud, "boldIsBright", &cfg->boldIsBright);
	defBool(ud, "loginShell", &cfg->loginShell);
	defBool(ud, "hold", &cfg->hold);
	if (fontSize > 0) {
		/* fontSize goes with the family of font (or the system monospace) */
		static char name[256];
		char *p;

		wstrlcpy(name, cfg->font ? cfg->font : "monospace", sizeof(name));
		/* fontSize replaces a size given in font */
		while ((p = strstr(name, ":pixelsize=")) != NULL || (p = strstr(name, ":size=")) != NULL) {
			char *end = strchr(p + 1, ':');

			memmove(p, end ? end : p + strlen(p), strlen(end ? end : p + strlen(p)) + 1);
		}
		snprintf(name + strlen(name), sizeof(name) - strlen(name), ":pixelsize=%d", fontSize);
		cfg->font = name;
	}
}

/* -print-config: every key with its current value, a complete WTerm file */
static void printConfig(const TermConfig *cfg, const char *title)
{
	static const char *const shapes[] = { "block", "underline", "bar" };
	int i;

	printf("/* ~/.config/waymaker/WTerm -- every setting of wterm (wterm -print-config) */\n{\n");
	printf("  font = \"%s\";\n", cfg->font ? cfg->font : "monospace:pixelsize=15");
	printf("  geometry = \"%dx%d\";\n", cfg->cols, cfg->rows);
	printf("  title = \"%s\";\n", title ? title : "wterm");
	printf("  termName = \"%s\";\n", cfg->termName ? cfg->termName : "xterm-256color");
	printf("  /* shell = \"/bin/bash\";  or  shell = (\"/bin/bash\", \"--norc\"); default: $SHELL */\n");
	printf("  /* workingDirectory = \"~\"; default: the current directory */\n");
	printf("  loginShell = %s;\n  hold = %s;\n", cfg->loginShell ? "YES" : "NO", cfg->hold ? "YES" : "NO");
	printf("  foreground = \"%s\";\n  background = \"%s\";\n", cfg->foreground ? cfg->foreground : "#e5e5e5",
	       cfg->background ? cfg->background : "black");
	printf("  cursorColor = \"%s\";\n", cfg->cursorColor ? cfg->cursorColor : "#e5e5e5");
	printf("  /* highlightColor = \"#3465a4\"; highlightTextColor = \"white\"; default: reverse video */\n");
	for (i = 0; i < 16; i++)
		printf("  color%d = \"%s\";\n", i, cfg->colors[i] ? cfg->colors[i] : TVDefaultColors[i]);
	printf("  boldIsBright = %s;\n", cfg->boldIsBright ? "YES" : "NO");
	printf("  cursorShape = %s;\n", shapes[cfg->cursorShape % 3]);
	printf("  cursorBlink = %s;\n  cursorBlinkTime = %d;\n", cfg->cursorBlink ? "YES" : "NO",
	       cfg->cursorBlinkTime > 0 ? cfg->cursorBlinkTime : 500);
	printf("  visualBell = %s;\n", cfg->visualBell ? "YES" : "NO");
	printf("  saveLines = %d;\n", cfg->saveLines);
	printf("  opacity = %d;   /* the background, in percent: 100 opaque */\n", cfg->opacity);
	printf("  unlimitedScrollback = %s;   /* YES: every line kept, saveLines ignored */\n",
	       cfg->unlimitedScrollback ? "YES" : "NO");
	printf("  scrollBar = %s;\n", cfg->scrollBar ? "YES" : "NO");
	printf("  scrollBarSystem = %s;   /* YES: the side, style and showing of WPrefs (WMGLOBAL), the three below ignored */\n",
	       cfg->scrollBarSystem ? "YES" : "NO");
	printf("  scrollBar_right = %s;\n", cfg->scrollBarRight ? "YES" : "NO");
	printf("  scrollBarPinned = %s;   /* NO: over the text, faded in at the edge; YES: its own column */\n",
	       cfg->scrollBarPinned ? "YES" : "NO");
	printf("  troughColor = \"%s\";   /* behind the knob */\n", cfg->troughColor ? cfg->troughColor : "#555555");
	printf("  /* scrollColor = \"#aeaaae\";  the knob; default: the classic gray */\n");
	printf("  scrollBarWidth = %d;   /* at least 14 in the classic style */\n", cfg->scrollBarWidth > 0 ? cfg->scrollBarWidth :
	       cfg->scrollBarPinned ? 20 : cfg->scrollStyle && strcmp(cfg->scrollStyle, "modern") == 0 ? 10 : 14);
	printf("  scrollBarFadeTime = %d;   /* ms */\n", cfg->scrollBarFadeTime > 0 ? cfg->scrollBarFadeTime : 150);
	printf("  scrollBarHideDelay = %d;  /* ms */\n", cfg->scrollBarHideDelay > 0 ? cfg->scrollBarHideDelay : 800);
	printf("  scrollBarAutoHide = %s;   /* pinned: only when there is scrollback */\n",
	       cfg->scrollBarAutoHide ? "YES" : "NO");
	printf("  scrollStyle = %s;\n", cfg->scrollStyle ? cfg->scrollStyle : "classic");
	printf("  scrollTtyOutput = %s;\n  scrollTtyKeypress = %s;\n", cfg->scrollTtyOutput ? "YES" : "NO",
	       cfg->scrollTtyKeypress ? "YES" : "NO");
	printf("  wheelScrollLines = %d;\n", cfg->wheelScrollLines > 0 ? cfg->wheelScrollLines : 3);
	printf("  internalBorder = %d;\n", cfg->border);
	printf("  cutchars = \"");
	for (i = 0; (cfg->cutChars ? cfg->cutChars : TV_DEFAULT_CUTCHARS)[i]; i++) {
		char c = (cfg->cutChars ? cfg->cutChars : TV_DEFAULT_CUTCHARS)[i];

		if (c == '"' || c == '\\')
			putchar('\\');
		putchar(c);
	}
	printf("\";\n");
	for (i = 0; i < TV_ACTION_COUNT; i++)
		printf("  %s = \"%s\";\n", TVActionNames[i], cfg->keys[i] ? cfg->keys[i] : TVDefaultKeys[i]);
	printf("  /* the title bar, also in WMGLOBAL for every application */\n");
	printf("  TitleBarStyle = classic;\n  TitleBarButtons = \"close:minimize,maximize\";\n");
	printf("  TitleBarFont = \"Sans:bold\";\n  TitleBarFontSize = 14;\n  TitleBarHeight = 25;\n}\n");
}

static const char *needArg(int argc, char **argv, int i)
{
	if (i + 1 >= argc) {
		fprintf(stderr, _("wterm: option %s needs an argument\n"), argv[i]);
		exit(2);
	}
	return argv[i + 1];
}

static void parseArgs(int argc, char **argv, TermConfig *cfg, const char **title)
{
	int i;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		Bool on = a[0] == '-';
		const char *o = a + 1;

		if (a[0] != '-' && a[0] != '+') {
			fprintf(stderr, _("wterm: unknown argument %s\n"), a);
			usage(stderr);
			exit(2);
		}
		if (o[0] == '-')	/* --option works too */
			o++;
		if (strcmp(o, "e") == 0 && on) {
			if (i + 1 >= argc) {
				fputs(_("wterm: -e needs a command\n"), stderr);
				exit(2);
			}
			cfg->command = argv + i + 1;
			if (*title == NULL)
				*title = argv[i + 1];
			return;
		} else if (strcmp(o, "show") == 0 && on) {
			if (i + 1 >= argc) {
				fputs(_("wterm: -show needs a file\n"), stderr);
				exit(2);
			}
			showFiles = argv + i + 1;
			return;
		} else if (strcmp(o, "help") == 0 || strcmp(o, "h") == 0) {
			usage(stdout);
			exit(0);
		} else if (strcmp(o, "print-config") == 0) {
			printOnly = True;
		} else if (strcmp(o, "version") == 0) {
			puts("wterm " WTERM_VERSION);
			exit(0);
		} else if (strcmp(o, "sb") == 0) {
			cfg->scrollBar = on;
		} else if (strcmp(o, "sr") == 0) {
			cfg->scrollBarRight = on;
			cfg->scrollBarSystem = False;	/* given here: the system's no longer */
		} else if (strcmp(o, "sp") == 0) {
			cfg->scrollBarPinned = on;
			cfg->scrollBarSystem = False;
		} else if (strcmp(o, "si") == 0) {
			cfg->scrollTtyOutput = !on;
		} else if (strcmp(o, "sk") == 0) {
			cfg->scrollTtyKeypress = on;
		} else if (strcmp(o, "ls") == 0) {
			cfg->loginShell = on;
		} else if (strcmp(o, "hold") == 0) {
			cfg->hold = on;
		} else if (strcmp(o, "vb") == 0) {
			cfg->visualBell = on;
		} else if (strcmp(o, "bc") == 0) {
			cfg->cursorBlink = on;
		} else if (!on) {
			fprintf(stderr, _("wterm: unknown option %s\n"), a);
			exit(2);
		} else if (strcmp(o, "geometry") == 0 || strcmp(o, "g") == 0) {
			if (!parseGeometry(needArg(argc, argv, i), &cfg->cols, &cfg->rows)) {
				fprintf(stderr, _("wterm: bad geometry %s\n"), argv[i + 1]);
				exit(2);
			}
			i++;
		} else if (strcmp(o, "fn") == 0) {
			const char *f = needArg(argc, argv, i++);

			if (strncmp(f, "xft:", 4) == 0)	/* rxvt-unicode spelling */
				f += 4;
			cfg->font = f;
		} else if (strcmp(o, "fg") == 0) {
			cfg->foreground = needArg(argc, argv, i++);
		} else if (strcmp(o, "bg") == 0) {
			cfg->background = needArg(argc, argv, i++);
		} else if (strcmp(o, "cr") == 0) {
			cfg->cursorColor = needArg(argc, argv, i++);
		} else if (strncmp(o, "color", 5) == 0 && o[5] >= '0' && o[5] <= '9') {
			int n = atoi(o + 5);

			if (n > 15) {
				fprintf(stderr, _("wterm: unknown option %s\n"), a);
				exit(2);
			}
			cfg->colors[n] = needArg(argc, argv, i++);
		} else if (strcmp(o, "ss") == 0) {
			cfg->scrollStyle = needArg(argc, argv, i++);
			if (strcmp(cfg->scrollStyle, "modern") != 0 && strcmp(cfg->scrollStyle, "classic") != 0) {
				fprintf(stderr, "%s", _("wterm: -ss takes classic or modern\n"));
				exit(2);
			}
			cfg->scrollBarSystem = False;
		} else if (strcmp(o, "sl") == 0) {
			cfg->saveLines = atoi(needArg(argc, argv, i++));
			cfg->unlimitedScrollback = False;	/* a length given wins */
		} else if (strcmp(o, "b") == 0) {
			cfg->border = atoi(needArg(argc, argv, i++));
		} else if (strcmp(o, "T") == 0 || strcmp(o, "title") == 0) {
			*title = needArg(argc, argv, i++);
		} else if (strcmp(o, "name") == 0) {
			WMSetApplicationName(needArg(argc, argv, i++));
		} else if (strcmp(o, "tn") == 0) {
			cfg->termName = needArg(argc, argv, i++);
		} else if (strcmp(o, "cd") == 0) {
			cfg->cwd = needArg(argc, argv, i++);
		} else {
			fprintf(stderr, _("wterm: unknown option %s\n"), a);
			usage(stderr);
			exit(2);
		}
	}
}

static void closeWindow(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

/* the resize increments follow the cell size */
static void setGeometryHints(TermView *tv, WMWindow *win)
{
	unsigned w, h, w1, h1;
	int cw, ch;

	TVCellSize(tv, &cw, &ch);
	TVSizeForCells(tv, 1, 1, &w1, &h1);
	TVSizeForCells(tv, 2, 1, &w, &h);
	WMSetWindowBaseSize(win, w1 - (unsigned)cw, h1 - (unsigned)ch);
	WMSetWindowResizeIncrements(win, (unsigned)cw, (unsigned)ch);
	WMSetWindowMinSize(win, w, h);
}

/* after a zoom only the hints change: the window keeps its size */
static void zoomed(TermView *tv, unsigned width, unsigned height, void *data)
{
	(void)width;
	(void)height;
	setGeometryHints(tv, data);
}

static void titleChanged(TermView *tv, const char *title, void *data)
{
	WMWindow *win = data;

	(void)tv;
	WMSetWindowTitle(win, title && *title ? title : "wterm");
	WMSetWindowMiniwindowTitle(win, title && *title ? title : "wterm");
}

/* Preferences... in the menu: the configuration this window started with, edited */
static TermConfig config;

static char *selfPath;	/* this program: its full path when started by one, else its name (PATH) */

/* New Window: this program again, in the folder of the shell when it said it */
static void newWindow(TermView *tv, const char *dir, void *data)
{
	char *argv[4] = { selfPath, NULL, NULL, NULL };

	(void)tv;
	(void)data;
	if (dir) {
		argv[1] = "-cd";
		argv[2] = (char *)dir;
	}
	WMLaunchCommand(argv, dir, False);
}

static void openPreferences(TermView *tv, void *data)
{
	PrefsShow(data, tv, &config);
}

/* the system's scroll bars changed in WPrefs: followed when they are the ones used */
static void scrollersChanged(void *observer, WMNotification *n)
{
	(void)n;
	if (config.scrollBarSystem)
		TVApplyConfig(observer, &config);
}

extern const WMCatalog WTermCatalogs[];

int main(int argc, char **argv)
{
	const char *title = NULL;
	WMScreen *scr;
	WMWindow *win;
	TermView *tv;
	unsigned w, h;

	WMAddCatalogs(WTermCatalogs);	/* the texts in the language of the session */
	memset(&config, 0, sizeof(config));
	config.cols = 100;
	config.rows = 30;
	config.saveLines = 1000;
	config.opacity = 100;
	config.scrollBar = True;
	config.scrollTtyOutput = False;
	config.scrollTtyKeypress = True;
	config.border = 2;
	config.boldIsBright = True;
	config.scrollBarAutoHide = True;
	config.scrollBarRight = True;	/* with the system's not used */
	config.scrollBarSystem = True;

	WMInitializeApplication("WTerm", &argc, argv);
	/* the app_id: the name of wterm.desktop, so desktops show its icon and stop the busy cursor */
	WMSetApplicationID("wterm");
	loadDefaults(&config, &title);
	parseArgs(argc, argv, &config, &title);
	if (printOnly) {
		printConfig(&config, title);
		return 0;
	}
	if (showFiles)
		return showPictures(showFiles);
	if (config.cwd && config.cwd[0] == '~' && getenv("HOME")) {
		static char dir[4096];

		snprintf(dir, sizeof(dir), "%s%s", getenv("HOME"), config.cwd + 1);
		config.cwd = dir;
	}
	if (config.saveLines < 0)
		config.saveLines = 0;
	if (config.border < 0)
		config.border = 0;

	/* ./wterm or /usr/local/bin/wterm: the same one again; wterm: found in PATH again */
	selfPath = strchr(argv[0], '/') ? realpath(argv[0], NULL) : NULL;
	if (selfPath == NULL)
		selfPath = argv[0];
	signal(SIGPIPE, SIG_IGN);
	/* the characters of the session's language: the search folds their case (towlower) */
	setlocale(LC_CTYPE, "");
	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fputs(_("wterm: cannot open the display\n"), stderr);
		return 1;
	}

	win = WMCreateWindow(scr, "wterm");
	WMSetWindowCloseAction(win, closeWindow, NULL);
	tv = TVCreate(win, &config);
	TVSizeForCells(tv, config.cols, config.rows, &w, &h);
	WMResizeWidget(win, w, h);
	WMSetViewExpandsToParent(TVView(tv), 0, 0, 0, 0);
	setGeometryHints(tv, win);
	TVSetResizeAction(tv, zoomed, win);
	titleChanged(tv, title, win);
	TVSetTitleAction(tv, titleChanged, win);

	if (!TVStart(tv)) {
		fputs(_("wterm: cannot create a pseudo terminal\n"), stderr);
		return 1;
	}
	WMRealizeWidget(win);
	WMMapView(TVView(tv));
	WMMapWidget(win);
	WMSetFocusToView(TVView(tv));
	TVSetPreferencesAction(tv, openPreferences, scr);
	TVSetNewWindowAction(tv, newWindow, NULL);
	WMAddNotificationObserver(scrollersChanged, tv, WMScrollerDefaultsDidChangeNotification, scr);
	WMScreenMainLoop(scr);
	return 0;
}
