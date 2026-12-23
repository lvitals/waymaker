/*
 * wmshot -- the screenshots of Waymaker: grim's capture, swappy's editor, in libwings
 *
 *   wmshot                       a panel: what to capture, the delay, the pointer
 *   wmshot --screen              every monitor
 *   wmshot --monitor [NAME]      one monitor (the one under the pointer)
 *   wmshot --active              the focused window
 *   wmshot --window              a window chosen with a click
 *   wmshot --area                a part dragged with the mouse (a click: the window under it)
 *   wmshot --geometry "X,Y WxH"  that part of the layout (slurp's format)
 *   wmshot --file FILE           an image to draw on ("-": the standard input, PNG)
 *
 * Then the editor opens; --save writes the file at once (grim), --copy puts
 * the image on the clipboard. The areas and windows are asked to Waymaker
 * (src/shot.c); the pixels are taken through wlr-screencopy, so --screen,
 * --monitor NAME and --geometry work on any compositor that has it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCapture.h>
#include "editor.h"
#include "record.h"
#include <WINGs/WWaymaker.h>

#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WINGs.h>
#include <WINGs/WScreenMap.h>
#include <errno.h>
#include <signal.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VERSION "0.1"

typedef enum {
	MODE_PANEL,
	MODE_SCREEN,
	MODE_MONITOR,
	MODE_ACTIVE,
	MODE_WINDOW,
	MODE_AREA,
	MODE_GEOMETRY,
	MODE_FILE,
	MODE_LISTED	/* a window of the panel's list */
} Mode;

typedef struct Request {
	Mode mode;
	const char *arg;	/* the monitor, the geometry, the file */
	unsigned windowId;	/* MODE_LISTED */
	const char *identifier;	/* MODE_LISTED: the window captured alone, where it is */
	ShotBox frame, content;	/* MODE_LISTED: its boxes */
	int delay;	/* seconds */
	int cursor;
} Request;

static ShotConfig config;
static const char *outputFile;
static int saveOnly, copyOnly, pinOnly, ocrOnly, shareToo, printPath;
static const char *recordFile;
static int recordFps = 30;
static double recordSeconds;

static void usage(FILE *f)
{
	fprintf(f, "%s", _(
		"Usage: wmshot [WHAT] [OPTIONS]\n"
		"The screenshots of Waymaker: capture, draw on, save, copy.\n"
		"\n"
		"What (none: a panel to choose):\n"
		"  -s, --screen             every monitor\n"
		"  -m, --monitor [NAME]     one monitor (the one under the pointer)\n"
		"  -a, --active             the focused window\n"
		"  -w, --window             a window chosen with a click\n"
		"  -r, --area               a part dragged with the mouse (a click: the window under it)\n"
		"  -W, --window-id ID       that window of --list-windows, even covered or elsewhere\n"
		"  -g, --geometry 'X,Y WxH' that part of the screen (slurp's format)\n"
		"  -f, --file FILE          draw on an image ('-': PNG on the standard input)\n"
		"  -p, --panel              the panel\n"
		"\n"
		"Options:\n"
		"  -d, --delay SECONDS      wait before capturing\n"
		"  -c, --cursor             the pointer in the picture\n"
		"  -F, --no-frame           a window without its title bar and borders\n"
		"  -S, --save               no editor: saved at once (in SaveDirectory, or -o)\n"
		"  -C, --copy               no editor: put on the clipboard\n"
		"  -o, --output-file FILE   where to save ('-': the standard output)\n"
		"  -t, --type png|jpeg|ppm  the format (else the file's extension, else png)\n"
		"  -q, --quality 1-100      the quality of a JPEG (90)\n"
		"  -D, --no-decorations     the editor without its buttons (Ctrl+B shows them)\n"
		"  -P, --pin                no editor: the picture in a window kept over the others\n"
		"  -R, --record FILE        a recording (ffmpeg: by the extension; else .y4m), Ctrl+C ends it\n"
		"      --fps N              its frames a second (30)\n"
		"      --duration SECONDS   its length (else until stopped)\n"
		"  -T, --ocr                no editor: the text of the picture printed and copied (tesseract)\n"
		"  -U, --share              saved, then given to ShareCommand\n"
		"  -l, --list-outputs       the monitors, and quit\n"
		"  -L, --list-windows       the windows, and quit\n"
		"  -h, --help               this help\n"
		"  -v, --version            the version\n"
		"\n"
		"In the editor: b brush, t text, r rectangle, o ellipse, a arrow, l line,\n"
		"d blur, c crop, h highlighter, n numbered step, p pixelate, v select;\n"
		"R G B C colors; - + = size; f fill; T translucent; O outlined text; F font;\n"
		"x clear; Ctrl+Z undo, Ctrl+Y redo, Ctrl+S save, Ctrl+Shift+S save as,\n"
		"Ctrl+C copy, Ctrl+B the buttons; Ctrl and the wheel zoom, Ctrl+0 fits;\n"
		"Escape or q quits. Settings: $XDG_CONFIG_HOME/waymaker/WMShot.\n"));
}

static void sleepMs(long ms)
{
	struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };

	while (nanosleep(&t, &t) != 0 && errno == EINTR)
		;
}

/* --- capturing ----------------------------------------------------------------------- */

/* the monitor under the pointer, as Waymaker says; else the first one */
static int pointerMonitor(void)
{
	char name[64];
	const char *error = NULL;
	int i;

	if (wm_ask_pointer_output(name, sizeof(name), &error) == WM_ASK_DONE && (i = shot_find_output(name)) >= 0)
		return i;
	return 0;
}

/* the delay, counted down in Waymaker's OSD (on another compositor, only waited) */
static void countdown(int seconds)
{
	const char *ignored = NULL;

	wm_ask_countdown(seconds, &ignored);
	sleepMs(seconds * 1000L + 120);	/* the last second gone from the screen */
}

/*
 * A window drawn alone by the compositor (ext-foreign-toplevel-image-capture-source): its frame
 * and its content at the pixels of the window, cut to the content with --no-frame.
 */
static RImage *windowAlone(const char *identifier, ShotBox frame, ShotBox content, const Request *req,
			   double *scale, const char **error)
{
	RImage *img = shot_capture_window(identifier, req->cursor, error);

	if (img == NULL)
		return NULL;
	*scale = frame.width > 0 ? (double)img->width / frame.width : 1;
	if (wm_ask_without_frame_set() && content.width > 0 && content.height > 0 &&
	    (content.width != frame.width || content.height != frame.height)) {
		int x = (int)((content.x - frame.x) * *scale + 0.5), y = (int)((content.y - frame.y) * *scale + 0.5);
		int cw = (int)(content.width * *scale + 0.5), ch = (int)(content.height * *scale + 0.5);
		RImage *part;

		if (x + cw > img->width)
			cw = img->width - x;
		if (y + ch > img->height)
			ch = img->height - y;
		part = x >= 0 && y >= 0 && cw > 0 && ch > 0 ? RGetSubImage(img, x, y, (unsigned)cw, (unsigned)ch) : NULL;
		if (part) {
			RReleaseImage(img);
			img = part;
		}
	}
	return img;
}

/* *cancelled: the user gave up (Escape) */
static RImage *take(const Request *req, double *scale, int *cancelled, const char **error)
{
	const char *ignored = NULL;
	RImage *img;
	ShotBox box, layout;
	int r = WM_ASK_DONE, i;
	long settle = 0;	/* the compositor draws again what changed before the copy */

	*cancelled = 0;
	if (!shot_connect(error))
		return NULL;
	layout = shot_layout_box();
	/* the interactive ones choose first, then wait */
	if (req->mode != MODE_AREA && req->mode != MODE_WINDOW && req->delay > 0)
		countdown(req->delay);
	switch (req->mode) {
	case MODE_SCREEN:
		box = layout;
		break;
	case MODE_MONITOR:
		i = req->arg ? shot_find_output(req->arg) : pointerMonitor();
		if (i < 0) {
			*error = N_("no monitor of that name (wmshot --list-outputs)");
			return NULL;
		}
		box = shot_output(i)->logical;
		break;
	case MODE_ACTIVE:
		r = wm_ask_active_window(&box, NULL, 0, error);
		break;
	case MODE_WINDOW:
		r = wm_ask_select_window(&box, NULL, 0, error);
		settle = 150;
		break;
	case MODE_AREA:
		r = wm_ask_select_area(&box, error);
		settle = 150;
		break;
	case MODE_LISTED:
		if (req->identifier && *req->identifier && shot_can_capture_windows()) {
			/* drawn alone by the compositor: covered or on another workspace, left there */
			RImage *alone = windowAlone(req->identifier, req->frame, req->content, req, scale, error);

			if (alone)
				return alone;
		}
		r = wm_ask_show_window(req->windowId, &box, error);
		settle = 400;	/* its workspace, its window restored */
		break;
	case MODE_GEOMETRY:
		if (!shot_parse_geometry(req->arg, &box)) {
			*error = N_("the geometry is 'X,Y WxH', as slurp prints it");
			return NULL;
		}
		break;
	default:
		*error = N_("nothing to capture");
		return NULL;
	}
	if (r == WM_ASK_CANCELLED) {
		*cancelled = 1;
		return NULL;
	}
	if (r != WM_ASK_DONE)
		return NULL;
	if ((req->mode == MODE_ACTIVE || req->mode == MODE_WINDOW) && wm_ask_last_window()->identifier[0] &&
	    shot_can_capture_windows()) {
		/* the window alone: what covers it (a menu, a window on top) left out */
		RImage *alone;

		if (req->mode == MODE_WINDOW && req->delay > 0)
			countdown(req->delay);
		alone = windowAlone(wm_ask_last_window()->identifier, wm_ask_last_window()->frame,
				    wm_ask_last_window()->content, req, scale, error);
		if (alone)
			return alone;
	}
	if ((req->mode == MODE_AREA || req->mode == MODE_WINDOW) && req->delay > 0)
		countdown(req->delay);
	else if (settle)
		sleepMs(settle);
	if (!shot_box_intersect(box, layout, &box)) {
		*error = N_("that part is on no monitor");
		return NULL;
	}
	/* the "Screenshot saved" card of the last one out of this one (the tests see the OSD) */
	if (getenv("WMSHOT_TEST_SHOW_ALL")) {
		img = shot_capture(box, req->cursor, scale, error);
		return img;
	}
	if (wm_ask_begin_capture(&ignored) == WM_ASK_DONE)
		sleepMs(60);	/* a frame drawn without it */
	img = shot_capture(box, req->cursor, scale, error);
	wm_ask_end_capture(img != NULL, &ignored);
	return img;
}

static RImage *readStdin(const char **error)
{
	size_t cap = 1 << 20, n = 0;
	unsigned char *buf = malloc(cap);
	RImage *img;
	ssize_t got;

	while (buf && (got = read(0, buf + n, cap - n)) > 0) {
		n += (size_t)got;
		if (n == cap) {
			unsigned char *bigger = realloc(buf, cap * 2);

			if (bigger == NULL)
				break;
			buf = bigger;
			cap *= 2;
		}
	}
	img = buf ? RCreateImageFromPNGData(buf, n) : NULL;
	free(buf);
	if (img == NULL)
		*error = N_("the standard input is not a PNG image");
	return img;
}

/* --- without the editor -------------------------------------------------------------- */

static int finishWithoutEditor(RImage *img)
{
	const char *error = NULL;
	char *path;
	int ok = 1;

	if (ocrOnly) {
		/* the text of the picture on the standard output and on the clipboard */
		char *text = shot_read_text(img, &config, &error);

		if (text == NULL) {
			fprintf(stderr, "wmshot: %s\n", error ? _(error) : _("no text"));
			return 1;
		}
		printf("%s\n", text);
		fflush(stdout);
		if (shot_copy_data((const unsigned char *)text, strlen(text), "text/plain;charset=utf-8", NULL, &error) != 1)
			fprintf(stderr, _("wmshot: the text not copied: %s\n"), error ? _(error) : "?");
		wfree(text);
		if (!saveOnly && !outputFile)
			return 0;
	}
	if (copyOnly) {
		if (shot_copy_png(img, NULL, &error) != 1) {
			fprintf(stderr, _("wmshot: not copied: %s\n"), error ? _(error) : "?");
			ok = 0;
		}
	}
	if (saveOnly || outputFile || shareToo || !copyOnly) {
		path = outputFile ? wstrdup(outputFile) : shot_config_new_path(&config);
		if (!shot_save_image(img, path, &config, &error)) {
			fprintf(stderr, _("wmshot: %s not written: %s\n"), path, error ? _(error) : "?");
			ok = 0;
		} else {
			if (strcmp(path, "-") != 0) {
				printf("%s\n", path);
				fflush(stdout);
				if (config.notify)
					shot_notify_saved(path, img);
				if (shareToo && !shot_share(&config, path, &error)) {
					fprintf(stderr, _("wmshot: not shared: %s\n"), error ? _(error) : "?");
					ok = 0;
				}
			}
		}
		wfree(path);
	}
	return ok ? 0 : 1;
}

/* --- the panel ----------------------------------------------------------------------- */

#define MAX_LISTED 64
#define PANEL_W 880	/* the panel at first, as WPrefs' window */
#define PANEL_H 580
#define MAP_HEIGHT 132	/* the monitors drawn as they are placed: the least, it grows with the window */
#define LIST_ICON 16

enum { P_SCREEN, P_MONITOR, P_ACTIVE, P_LISTED, P_CLICK, P_AREA, P_COUNT };

static const char *const modeNames[P_COUNT] = { "screen", "monitor", "active", "window", "click", "area" };

static struct {
	WMScreen *scr;
	WMWindow *win;
	WMButton *modes[P_COUNT], *takeB, *cancelB, *cursorB, *editB;
	WMPopUpButton *monitors, *windows, *delay;
	WMScreenMap *map;	/* the monitors as they are placed */
	WMShotWindow listed[MAX_LISTED];
	int nlisted;
} panel;

/*
 * The last choice of the panel, kept for the next time:
 * $XDG_STATE_HOME/waymaker/WMShotPanel (~/.local/state), a property list
 * { Mode = area; Monitor = "DP-1"; Window = firefox; Delay = 0;
 *   Cursor = NO; Edit = YES; }. A window is remembered by its app_id.
 */
static char *statePath(void)
{
	const char *xdg = getenv("XDG_STATE_HOME"), *home = getenv("HOME");

	if (xdg && *xdg)
		return wstrprintf("%s/waymaker/WMShotPanel", xdg);
	return wstrprintf("%s/.local/state/waymaker/WMShotPanel", home ? home : ".");
}

static const char *stateString(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void stateSet(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value ? value : "");

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

static void saveChoice(int mode)
{
	char *path = statePath(), *slash, n[16];
	WMPropList *dict = WMCreatePLDictionary(NULL, NULL);
	int i;

	stateSet(dict, "Mode", modeNames[mode]);
	i = WMGetPopUpButtonSelectedItem(panel.monitors);
	stateSet(dict, "Monitor", shot_output(i) ? shot_output(i)->name : "");
	i = WMGetPopUpButtonSelectedItem(panel.windows);
	stateSet(dict, "Window", i >= 0 && i < panel.nlisted ? panel.listed[i].appId : "");
	snprintf(n, sizeof(n), "%d", WMGetPopUpButtonSelectedItem(panel.delay) > 0 ?
				      WMGetPopUpButtonSelectedItem(panel.delay) : 0);
	stateSet(dict, "Delay", n);
	stateSet(dict, "Cursor", WMGetButtonSelected(panel.cursorB) ? "YES" : "NO");
	stateSet(dict, "Edit", WMGetButtonSelected(panel.editB) ? "YES" : "NO");
	slash = strrchr(path, '/');
	if (slash) {
		/* the directories made, one after the other */
		char *p;

		*slash = 0;
		for (p = path + 1; *p; p++)
			if (*p == '/') {
				*p = 0;
				mkdir(path, 0700);
				*p = '/';
			}
		mkdir(path, 0700);
		*slash = '/';
	}
	WMWritePropListToFile(dict, path);
	WMReleasePropList(dict);
	wfree(path);
}

static void restoreChoice(void)
{
	char *path = statePath();
	WMPropList *dict = WMReadPropListFromFile(path);
	const char *v;
	int i;

	wfree(path);
	if (dict == NULL)
		return;
	if ((v = stateString(dict, "Monitor")) && (i = shot_find_output(v)) >= 0)
		WMSetPopUpButtonSelectedItem(panel.monitors, i);
	if ((v = stateString(dict, "Window")) && *v)
		for (i = 0; i < panel.nlisted; i++)
			if (strcmp(panel.listed[i].appId, v) == 0) {
				WMSetPopUpButtonSelectedItem(panel.windows, i);
				break;
			}
	if ((v = stateString(dict, "Delay")) && atoi(v) >= 0 && atoi(v) <= 10)
		WMSetPopUpButtonSelectedItem(panel.delay, atoi(v));
	if ((v = stateString(dict, "Cursor")))
		WMSetButtonSelected(panel.cursorB, strcasecmp(v, "YES") == 0);
	if ((v = stateString(dict, "Edit")))
		WMSetButtonSelected(panel.editB, strcasecmp(v, "YES") == 0);
	if ((v = stateString(dict, "Mode")))
		for (i = 0; i < P_COUNT; i++)
			if (strcmp(v, modeNames[i]) == 0 && WMGetButtonEnabled(panel.modes[i]))
				WMSetButtonSelected(panel.modes[i], True);
	WMReleasePropList(dict);
}

static void panelQuit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

static void openEditor(WMScreen *scr, RImage *img, double scale)
{
	ShotEditorOptions opt = { scale, outputFile, NULL, printPath };

	shot_editor_open(scr, img, &config, &opt);
}

static void panelTake(WMWidget *w, void *data)
{
	Request req;
	RImage *img;
	double scale = 1;
	int cancelled, i, mode, edit;
	const char *error = NULL;

	(void)w;
	(void)data;
	memset(&req, 0, sizeof(req));
	for (mode = 0; mode < P_COUNT && !WMGetButtonSelected(panel.modes[mode]); mode++)
		;
	switch (mode) {
	case P_MONITOR:
		req.mode = MODE_MONITOR;
		i = WMGetPopUpButtonSelectedItem(panel.monitors);
		req.arg = shot_output(i) ? shot_output(i)->name : NULL;
		break;
	case P_ACTIVE:
		req.mode = MODE_ACTIVE;
		break;
	case P_LISTED:
		i = WMGetPopUpButtonSelectedItem(panel.windows);
		if (i < 0 || i >= panel.nlisted)
			return;
		req.mode = MODE_LISTED;
		req.windowId = panel.listed[i].id;
		req.identifier = panel.listed[i].identifier;
		req.frame = panel.listed[i].box;
		req.content = panel.listed[i].content;
		break;
	case P_CLICK:
		req.mode = MODE_WINDOW;
		break;
	case P_AREA:
		req.mode = MODE_AREA;
		break;
	default:
		mode = P_SCREEN;
		req.mode = MODE_SCREEN;
		break;
	}
	req.delay = WMGetPopUpButtonSelectedItem(panel.delay);
	if (req.delay < 0)
		req.delay = 0;
	req.cursor = WMGetButtonSelected(panel.cursorB);
	edit = WMGetButtonSelected(panel.editB);
	saveChoice(mode);
	/* the panel out of the picture: gone from the screen before the copy */
	WMUnmapWidget(panel.win);
	WMFlushScreen(panel.scr);
	sleepMs(350);
	img = take(&req, &scale, &cancelled, &error);
	if (img == NULL) {
		if (!cancelled)
			fprintf(stderr, "wmshot: %s\n", error ? _(error) : _("not captured"));
		WMMapWidget(panel.win);
		return;
	}
	if (!edit)
		exit(finishWithoutEditor(img));
	WMDestroyWidget(panel.win);
	panel.win = NULL;
	openEditor(panel.scr, img, scale);
}

static WMButton *radio(WMWidget *parent, const char *label)
{
	WMButton *b = WMCreateButton(parent, WBTRadio);

	WMSetButtonText(b, label);
	return b;
}

/* a row of the panel: a choice and the list it chooses from, the lists lined up */
static WMBox *choiceRow(WMBox *content, WMButton **choice, WMPopUpButton **list, const char *label)
{
	WMBox *row = WMCreateRowBox(content);

	*choice = radio(row, label);
	*list = WMCreatePopUpButton(row);
	WMAddBoxWidget(row, *choice, False, False);
	WMAddBoxWidget(row, *list, True, False);
	WMAddBoxWidget(content, row, False, True);
	return row;
}

static int chosenMode(void)
{
	int m;

	for (m = 0; m < P_COUNT && !WMGetButtonSelected(panel.modes[m]); m++)
		;
	return m;
}

/* --- the monitors drawn as they are placed (libwings' WScreenMap) ------------------------ */

/*
 * The map lights what the panel chose: the monitor of the list, the window
 * of the list, the active window (in front of the others); every monitor
 * lit for the rest. A click on a window of the map chooses it in the list,
 * a click elsewhere on a monitor chooses the monitor.
 */
static void showChoice(void)
{
	int m = chosenMode(), i;

	if (m == P_MONITOR) {
		WMSetScreenMapChoice(panel.map, WMScreenMapMonitor, WMGetPopUpButtonSelectedItem(panel.monitors));
	} else if (m == P_LISTED) {
		WMSetScreenMapChoice(panel.map, WMScreenMapWindow, WMGetPopUpButtonSelectedItem(panel.windows));
	} else if (m == P_ACTIVE) {
		for (i = 0; i < panel.nlisted && !panel.listed[i].shown; i++)
			;
		WMSetScreenMapChoice(panel.map, i < panel.nlisted ? WMScreenMapWindow : WMScreenMapNothing, i);
	} else {
		WMSetScreenMapChoice(panel.map, WMScreenMapNothing, -1);
	}
}

/* choosing in a list chooses its row */
static void listChosen(WMWidget *w, void *data)
{
	(void)w;
	WMSetButtonSelected(panel.modes[(int)(intptr_t)data], True);
	showChoice();	/* the monitor or the window lit */
}

/* the window alone, asked the first time the map lights it (covered, on another workspace) */
static RImage *windowImage(int w, void *data)
{
	const char *error = NULL;

	(void)data;
	if (!shot_can_capture_windows() || w < 0 || w >= panel.nlisted || !panel.listed[w].identifier[0])
		return NULL;
	return shot_capture_window(panel.listed[w].identifier, 0, &error);
}

/* a click on the map chose a monitor or a window: the lists follow it */
static void mapChosen(WMWidget *w, void *data)
{
	int index;
	WMScreenMapChoice choice = WMGetScreenMapChoice((WMScreenMap *)w, &index);

	(void)data;
	if (choice == WMScreenMapWindow) {
		WMSetPopUpButtonSelectedItem(panel.windows, index);
		WMSetButtonSelected(panel.modes[P_LISTED], True);
	} else if (choice == WMScreenMapMonitor) {
		WMSetPopUpButtonSelectedItem(panel.monitors, index);
		WMSetButtonSelected(panel.modes[P_MONITOR], True);
	}
}

static void modeChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showChoice();	/* what is lit follows the choice */
}

/* --- the icons of the windows --------------------------------------------------------- */

/* the icon of an application by its app_id (its .desktop file, the icon theme), NULL: none */
static WMPixmap *appIcon(WMScreen *scr, const char *appId)
{
	WMDesktopEntry *entry = appId && *appId ? WMFindApplication(appId) : NULL;
	const char *name = entry ? WMDesktopEntryIcon(entry) : NULL;
	char *file = NULL;
	RImage *img;
	WMPixmap *pix;

	if (name && *name)
		file = name[0] == '/' ? wstrdup(name) : WMFindIconFile(name, LIST_ICON, 1);
	if (file == NULL && appId && *appId)
		file = WMFindIconFile(appId, LIST_ICON, 1);
	if (file == NULL)
		return NULL;
	img = RLoadIconAtSize(file, LIST_ICON, LIST_ICON, NULL);
	wfree(file);
	if (img == NULL)
		return NULL;
	if (img->width != LIST_ICON || img->height != LIST_ICON) {
		RImage *scaled = RSmoothScaleImage(img, LIST_ICON, LIST_ICON);

		RReleaseImage(img);
		img = scaled;
		if (img == NULL)
			return NULL;
	}
	pix = WMCreatePixmapFromRImage(scr, img, 0);
	WMSetPixmapOutlined(pix, True);
	RReleaseImage(img);
	return pix;
}

/*
 * The panel is made of rows and columns (libwings' boxes): nothing is
 * placed by coordinates, so it grows with its texts and its font, and
 * follows the window when it is resized.
 */
static void openPanel(WMScreen *scr)
{
	const char *error = NULL;
	WMBox *content, *row;
	WMLabel *l;
	WMSize a, b;
	int i, preselect;
	char text[320];

	panel.scr = scr;
	panel.win = WMCreateWindow(scr, "wmshot");
	WMSetWindowTitle(panel.win, _("Take a Screenshot"));
	WMSetWindowCloseAction(panel.win, panelQuit, NULL);
	content = WMCreateWindowBox(panel.win);
	WMSetBoxSpacing(content, 6);

	panel.modes[P_SCREEN] = radio((WMWidget *)content, _("Every monitor"));
	WMAddBoxWidget(content, panel.modes[P_SCREEN], False, False);

	choiceRow(content, &panel.modes[P_MONITOR], &panel.monitors, _("The monitor"));
	preselect = shot_connect(&error) ? pointerMonitor() : 0;
	for (i = 0; i < shot_output_count(); i++) {
		const ShotOutput *o = shot_output(i);

		snprintf(text, sizeof(text), "%s  %dx%d", o->name[0] ? o->name : "?", o->logical.width, o->logical.height);
		WMAddPopUpButtonItem(panel.monitors, text);
	}
	if (shot_output_count() > 0)
		WMSetPopUpButtonSelectedItem(panel.monitors, preselect);
	else
		WMSetPopUpButtonEnabled(panel.monitors, False);
	WMSetPopUpButtonAction(panel.monitors, listChosen, (void *)(intptr_t)P_MONITOR);

	/* the monitors as they are placed, what they show taken before the panel is on them:
	 * a click chooses one; it takes the room the window grows by */
	panel.map = WMCreateScreenMap((WMWidget *)content);
	WMSetWidgetPreferredSize(panel.map, 200, MAP_HEIGHT);
	WMSetScreenMapWindowImageProc(panel.map, windowImage, NULL);
	WMSetScreenMapAction(panel.map, mapChosen, NULL);
	for (i = 0; i < shot_output_count(); i++) {
		const ShotOutput *o = shot_output(i);
		double scale = 1;

		WMAddScreenMapMonitor(panel.map, o->name, o->logical.x, o->logical.y, o->logical.width, o->logical.height,
				      o->width, o->height, shot_capture(o->logical, 0, &scale, &error));
	}
	if (shot_output_count() > 0)
		WMAddBoxWidget(content, panel.map, True, True);

	panel.modes[P_ACTIVE] = radio((WMWidget *)content, _("The active window"));
	WMAddBoxWidget(content, panel.modes[P_ACTIVE], False, False);

	choiceRow(content, &panel.modes[P_LISTED], &panel.windows, _("The window"));
	panel.nlisted = wm_ask_windows(panel.listed, MAX_LISTED, &error);
	for (i = 0; i < panel.nlisted; i++) {
		WMMenuItem *item;
		WMPixmap *icon;

		snprintf(text, sizeof(text), "%s", panel.listed[i].title[0] ? panel.listed[i].title : panel.listed[i].appId);
		if (strlen(text) > 60)
			strcpy(text + 57, "\xe2\x80\xa6");	/* a long title: the list stays narrow */
		item = WMAddPopUpButtonItem(panel.windows, text);
		if ((icon = appIcon(scr, panel.listed[i].appId)) != NULL) {
			if (item)
				WMSetMenuItemPixmap(item, icon);
		}
		WMAddScreenMapWindow(panel.map, panel.listed[i].box.x, panel.listed[i].box.y, panel.listed[i].box.width,
				     panel.listed[i].box.height, panel.listed[i].shown, icon);	/* the map draws it too */
		if (icon)
			WMReleasePixmap(icon);
	}
	WMSetScreenMapClickable(panel.map, True, panel.nlisted > 0);
	if (panel.nlisted > 0) {
		WMSetPopUpButtonSelectedItem(panel.windows, 0);
	} else {
		WMSetButtonEnabled(panel.modes[P_LISTED], False);
		WMSetPopUpButtonEnabled(panel.windows, False);
	}
	WMSetPopUpButtonAction(panel.windows, listChosen, (void *)(intptr_t)P_LISTED);
	/* the two lists start at the same place */
	a = WMGetWidgetPreferredSize(panel.modes[P_MONITOR]);
	b = WMGetWidgetPreferredSize(panel.modes[P_LISTED]);
	WMSetWidgetPreferredSize(panel.modes[P_MONITOR], WMAX(a.width, b.width), 0);
	WMSetWidgetPreferredSize(panel.modes[P_LISTED], WMAX(a.width, b.width), 0);

	panel.modes[P_CLICK] = radio((WMWidget *)content, _("A window chosen with a click"));
	WMAddBoxWidget(content, panel.modes[P_CLICK], False, False);
	panel.modes[P_AREA] = radio((WMWidget *)content, _("A part dragged with the mouse"));
	WMAddBoxWidget(content, panel.modes[P_AREA], False, False);
	for (i = 0; i < P_COUNT; i++) {
		if (i > 0)
			WMGroupButtons(panel.modes[0], panel.modes[i]);
		WMSetButtonAction(panel.modes[i], modeChosen, NULL);
	}
	WMSetButtonSelected(panel.modes[P_AREA], True);
	if (panel.nlisted < 0) {
		/* not on Waymaker: only what wlr-screencopy alone can do */
		WMSetButtonEnabled(panel.modes[P_ACTIVE], False);
		WMSetButtonEnabled(panel.modes[P_CLICK], False);
		WMSetButtonEnabled(panel.modes[P_AREA], False);
		WMSetButtonSelected(panel.modes[P_MONITOR], True);
	}
	WMAddBoxSpace(content, 6, False);

	row = WMCreateRowBox(content);
	l = WMCreateLabel(row);
	WMSetLabelText(l, _("Delay"));
	WMAddBoxWidget(row, l, False, False);
	panel.delay = WMCreatePopUpButton(row);
	for (i = 0; i <= 10; i++) {
		snprintf(text, sizeof(text), i == 0 ? _("None") : _("%d s"), i);
		WMAddPopUpButtonItem(panel.delay, text);
	}
	WMSetPopUpButtonSelectedItem(panel.delay, 0);
	WMAddBoxWidget(row, panel.delay, False, False);
	WMAddBoxSpace(row, 12, False);
	panel.cursorB = WMCreateButton(row, WBTSwitch);
	WMSetButtonText(panel.cursorB, _("Include the pointer"));
	WMSetButtonSelected(panel.cursorB, config.captureCursor);
	WMAddBoxWidget(row, panel.cursorB, False, False);
	WMAddBoxWidget(content, row, False, True);

	panel.editB = WMCreateButton(content, WBTSwitch);
	WMSetButtonText(panel.editB, _("Open the editor (else saved at once)"));
	WMSetButtonSelected(panel.editB, True);
	WMAddBoxWidget(content, panel.editB, False, False);

	/* the buttons at the bottom right, whatever the size of the window (the map, else a space, takes the rest) */
	WMAddBoxSpace(content, 8, shot_output_count() == 0);
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	panel.cancelB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(panel.cancelB, _("Cancel"));
	WMSetButtonAction(panel.cancelB, panelQuit, NULL);
	WMAddBoxWidget(row, panel.cancelB, False, False);
	panel.takeB = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(panel.takeB, _("Take Screenshot"));
	WMSetButtonAction(panel.takeB, panelTake, NULL);
	WMSetButtonImage(panel.takeB, WMGetSystemPixmap(scr, WSIReturnArrow));
	WMSetButtonAltImage(panel.takeB, WMGetSystemPixmap(scr, WSIHighlightedReturnArrow));
	WMSetButtonImagePosition(panel.takeB, WIPRight);
	WMSetButtonKeyEquivalent(panel.takeB, WK_Return, 0);
	WMAddBoxWidget(row, panel.takeB, False, False);
	/* both as wide as the wider one */
	a = WMGetWidgetPreferredSize(panel.cancelB);
	b = WMGetWidgetPreferredSize(panel.takeB);
	WMSetWidgetPreferredSize(panel.cancelB, WMAX(a.width, b.width), 0);
	WMSetWidgetPreferredSize(panel.takeB, WMAX(a.width, b.width), 0);
	WMAddBoxWidget(content, row, False, True);

	if (!getenv("WMSHOT_TEST_NO_STATE"))
		restoreChoice();
	showChoice();

	/* as large as WPrefs' window at first, larger when the content needs it */
	WMResizeWidget(panel.win, PANEL_W, PANEL_H);
	WMRealizeWidget(panel.win);
	WMMapSubwidgets(panel.win);
	WMMapWidget(panel.win);
}

/* --- the tests: the editor drawn off screen ------------------------------------------- */

static int snapshot(const char *png, RImage *img, int demo)
{
	WMScreen *scr = WMCreateScreen(WMCreateHeadlessBackend(1280, 800));
	RImage *shot;

	if (scr == NULL)
		return 1;
	openEditor(scr, img, 1);
	if (demo) {
		int w = img->width, h = img->height;

		shot_editor_drag(TOOL_RECTANGLE, w * 0.05, h * 0.1, w * 0.35, h * 0.45);
		shot_editor_key('f', "f", 0);
		shot_editor_key('B', "B", ShiftMask);
		shot_editor_drag(TOOL_ELLIPSE, w * 0.45, h * 0.1, w * 0.7, h * 0.4);
		shot_editor_key('f', "f", 0);
		shot_editor_key('G', "G", ShiftMask);
		shot_editor_drag(TOOL_ARROW, w * 0.1, h * 0.9, w * 0.4, h * 0.6);
		shot_editor_drag(TOOL_BRUSH, w * 0.5, h * 0.9, w * 0.9, h * 0.55);
		shot_editor_drag(TOOL_BLUR, w * 0.75, h * 0.05, w * 0.95, h * 0.45);
		shot_editor_key('R', "R", ShiftMask);
		shot_editor_drag(TOOL_LINE, w * 0.05, h * 0.5, w * 0.95, h * 0.5);
		shot_editor_key('t', "t", 0);
		shot_editor_drag(TOOL_TEXT, w * 0.4, h * 0.65, w * 0.4, h * 0.65);
		shot_editor_key('W', "W", ShiftMask);
		shot_editor_key('m', "m", 0);
		shot_editor_key('s', "s", 0);
		shot_editor_key('h', "h", 0);
		shot_editor_key('o', "o", 0);
		shot_editor_key('t', "t", 0);
		shot_editor_key(WK_Escape, "", 0);
		shot_editor_drag(TOOL_HIGHLIGHT, w * 0.38, h * 0.72, w * 0.62, h * 0.72);
		shot_editor_drag(TOOL_STEP, w * 0.15, h * 0.2, w * 0.15, h * 0.2);
		shot_editor_drag(TOOL_STEP, w * 0.55, h * 0.2, w * 0.55, h * 0.2);
		shot_editor_drag(TOOL_PIXELATE, w * 0.05, h * 0.55, w * 0.3, h * 0.8);
		/* the first step chosen and moved, then made blue */
		shot_editor_drag(TOOL_SELECT, w * 0.15, h * 0.2, w * 0.25, h * 0.3);
		shot_editor_key('B', "B", ShiftMask);
		shot_editor_key('b', "b", 0);
		shot_editor_drag(TOOL_CROP, w * 0.02, h * 0.02, w * 0.98, h * 0.98);
	}
	if (getenv("WMSHOT_TEST_ZOOM")) {
		/* zoomed four times on the top left corner */
		int k;

		for (k = 0; k < 6; k++)
			shot_editor_wheel(1, 0, 0, ControlMask);
	}
	if (getenv("WMSHOT_TEST_CROP")) {
		/*
		 * The right quarter marked. "handles": its left edge dragged to the
		 * middle, then all of it moved to the left edge. "marked": left so,
		 * with its handles. Else applied (Return); "undo": then undone twice;
		 * "reopen": the crop tool chosen again; "readjust": its left edge
		 * then dragged to the middle, and Return.
		 */
		const char *how = getenv("WMSHOT_TEST_CROP");
		int w = img->width, h = img->height;

		shot_editor_drag(TOOL_CROP, w * 0.75, 0, w, h);
		if (strcmp(how, "handles") == 0) {
			shot_editor_drag(TOOL_CROP, w * 0.75, h * 0.5, w * 0.5, h * 0.5);
			shot_editor_drag(TOOL_CROP, w * 0.7, h * 0.5, w * 0.1, h * 0.5);
		}
		if (strcmp(how, "marked") != 0)
			shot_editor_key(WK_Return, "\r", 0);
		else
			shot_editor_key('c', "c", 0);	/* the crop tool chosen: the handles shown */
		if (strcmp(how, "reopen") == 0 || strcmp(how, "readjust") == 0) {
			/* applied, then the crop tool again: the whole picture, the crop on it to adjust */
			shot_editor_key('c', "c", 0);
			if (strcmp(how, "readjust") == 0) {
				shot_editor_drag(TOOL_CROP, w * 0.75, h * 0.5, w * 0.5, h * 0.5);
				shot_editor_key(WK_Return, "\r", 0);	/* done: cut to the half again */
			}
		}
		if (strcmp(how, "undo") == 0) {
			shot_editor_key('z', "z", ControlMask);
			shot_editor_key('z', "z", ControlMask);
		}
	}
	if (getenv("WMSHOT_TEST_SIZE")) {
		/* the size typed over its number; written to the file the variable names after a colon */
		char *v = wstrdup(getenv("WMSHOT_TEST_SIZE")), *out = strchr(v, ':');
		FILE *f;

		if (out)
			*out++ = '\0';
		shot_editor_type_size(v, getenv("WMSHOT_TEST_SIZE_OPEN") != NULL);	/* open: still being typed */
		if (out && (f = fopen(out, "w")) != NULL) {
			fprintf(f, "%d\n", shot_editor_size());
			fclose(f);
		}
		wfree(v);
	}
	if (getenv("WMSHOT_TEST_NO_PANEL"))
		shot_editor_key('b', "b", ControlMask);
	shot = shot_editor_snapshot();
	if (shot == NULL || !RSaveImage(shot, png, "PNG")) {
		fprintf(stderr, _("wmshot: %s not written\n"), png);
		return 1;
	}
	RReleaseImage(shot);
	return 0;
}

/* the panel drawn off screen (tests), at its own size and at a larger one */
static int panelSnapshot(const char *png)
{
	WMScreen *scr = WMCreateScreen(WMCreateHeadlessBackend(1280, 800));
	RImage *shot;
	const char *size = getenv("WMSHOT_PANEL_SIZE");	/* "WxH": the window resized first */
	unsigned w, h;

	if (scr == NULL)
		return 1;
	openPanel(scr);
	if (size && sscanf(size, "%ux%u", &w, &h) == 2)
		WMResizeWidget(panel.win, w, h);
	WMFlushScreen(scr);
	shot = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(panel.win)));
	if (shot == NULL || !RSaveImage(shot, png, "PNG")) {
		fprintf(stderr, _("wmshot: %s not written\n"), png);
		return 1;
	}
	RReleaseImage(shot);
	return 0;
}

/* --- recording ---------------------------------------------------------------------- */

static volatile int recordStop;

static void stopRecording(int sig)
{
	(void)sig;
	recordStop = 1;
}

typedef struct RecordSink {
	ShotRecorder *rec;
	const char *error;
} RecordSink;

/* the recorder opened with the size of the first frame */
static int recordFrame(RImage *img, void *data)
{
	RecordSink *sink = data;

	if (sink->rec == NULL) {
		sink->rec = shot_recorder_open(recordFile, img->width, img->height, recordFps, recordSeconds, &sink->error);
		if (sink->rec == NULL)
			return 0;
		fprintf(stderr, _("wmshot: recording %dx%d at %d frames a second into %s (Ctrl+C ends it)\n"),
			img->width & ~1, img->height & ~1, recordFps, recordFile);
	}
	return shot_recorder_frame(img, sink->rec);
}

/* what the request names, recorded: a part of the screen, a monitor, a window */
static int recordRequest(Request *req)
{
	RecordSink sink = { NULL, NULL };
	const char *error = NULL;
	ShotBox box, layout;
	struct sigaction sa;
	int r = WM_ASK_DONE, i, ok;
	const char *identifier = NULL;

	if (!shot_connect(&error)) {
		fprintf(stderr, "wmshot: %s\n", _(error));
		return 1;
	}
	layout = shot_layout_box();
	box = layout;
	switch (req->mode) {
	case MODE_MONITOR:
	case MODE_PANEL:
		i = req->arg ? shot_find_output(req->arg) : pointerMonitor();
		if (i < 0) {
			fprintf(stderr, "%s", _("wmshot: no monitor of that name (wmshot --list-outputs)\n"));
			return 1;
		}
		box = shot_output(i)->logical;
		break;
	case MODE_SCREEN:
		break;
	case MODE_GEOMETRY:
		if (!shot_parse_geometry(req->arg, &box)) {
			fprintf(stderr, "%s", _("wmshot: the geometry is 'X,Y WxH'\n"));
			return 1;
		}
		break;
	case MODE_AREA:
		r = wm_ask_select_area(&box, &error);
		break;
	case MODE_ACTIVE:
		r = wm_ask_active_window(&box, NULL, 0, &error);
		identifier = wm_ask_last_window()->identifier;
		break;
	case MODE_WINDOW:
		r = wm_ask_select_window(&box, NULL, 0, &error);
		identifier = wm_ask_last_window()->identifier;
		break;
	case MODE_LISTED:
		identifier = req->identifier;
		break;
	default:
		fprintf(stderr, "%s", _("wmshot: nothing to record\n"));
		return 1;
	}
	if (r == WM_ASK_CANCELLED)
		return 1;
	if (r != WM_ASK_DONE) {
		fprintf(stderr, "wmshot: %s\n", error ? _(error) : _("not recorded"));
		return 1;
	}
	if (req->delay > 0)
		countdown(req->delay);
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = stopRecording;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	if (identifier && *identifier)
		ok = shot_record_window(identifier, req->cursor, recordFps, recordFrame, &sink, &recordStop, &error);
	else
		ok = shot_record_box(box, req->cursor, recordFps, recordFrame, &sink, &recordStop, NULL, &error);
	if (sink.rec == NULL) {
		fprintf(stderr, "wmshot: %s\n", sink.error ? _(sink.error) : error ? _(error) : _("nothing recorded"));
		return 1;
	}
	if (!shot_recorder_close(sink.rec)) {
		fprintf(stderr, _("wmshot: %s not written\n"), recordFile);
		return 1;
	}
	if (!ok && error)
		fprintf(stderr, "wmshot: %s\n", _(error));
	if (strcmp(recordFile, "-") != 0)
		printf("%s\n", recordFile);
	return 0;
}

/* --- main ---------------------------------------------------------------------------- */

static int isOption(const char *a, const char *s, const char *l)
{
	return strcmp(a, s) == 0 || strcmp(a, l) == 0;
}

extern const WMCatalog WMShotCatalogs[];

int main(int argc, char **argv)
{
	Request req;
	const char *error = NULL, *snap = NULL;
	RImage *img = NULL;
	double scale = 1;
	int i, cancelled = 0, listOutputs = 0, listWindows = 0, demo = 0, removeFile = 0;
	WMScreen *scr;

	memset(&req, 0, sizeof(req));
	req.mode = MODE_PANEL;
	WMAddCatalogs(WMShotCatalogs);	/* the texts in the language of the session */
	shot_set_program(argv[0]);
	/* a pinned picture is its own application: Waymaker keeps its windows on top */
	for (i = 1; i < argc && strcmp(argv[i], "--pin") != 0 && strcmp(argv[i], "-P") != 0; i++)
		;
	WMSetApplicationID(i < argc ? "wmshot-pinned" : "wmshot");
	WMInitializeApplication("WMShot", &argc, argv);
	shot_config_load(&config);
	req.cursor = config.captureCursor;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *next = i + 1 < argc ? argv[i + 1] : NULL;

		if (isOption(a, "-h", "--help")) {
			usage(stdout);
			return 0;
		} else if (isOption(a, "-v", "--version")) {
			printf("wmshot " VERSION "\n");
			return 0;
		} else if (isOption(a, "-s", "--screen")) {
			req.mode = MODE_SCREEN;
		} else if (isOption(a, "-m", "--monitor") || strcmp(a, "--output") == 0) {
			req.mode = MODE_MONITOR;
			if (next && next[0] != '-') {
				req.arg = next;
				i++;
			}
		} else if (isOption(a, "-a", "--active")) {
			req.mode = MODE_ACTIVE;
		} else if (isOption(a, "-w", "--window")) {
			req.mode = MODE_WINDOW;
		} else if (isOption(a, "-W", "--window-id") && next) {
			req.mode = MODE_LISTED;	/* one of --list-windows, captured where it is */
			req.windowId = (unsigned)strtoul(argv[++i], NULL, 10);
		} else if (isOption(a, "-r", "--area")) {
			req.mode = MODE_AREA;
		} else if (isOption(a, "-p", "--panel")) {
			req.mode = MODE_PANEL;
		} else if (isOption(a, "-g", "--geometry") && next) {
			req.mode = MODE_GEOMETRY;
			req.arg = argv[++i];
		} else if (isOption(a, "-f", "--file") && next) {
			req.mode = MODE_FILE;
			req.arg = argv[++i];
		} else if (isOption(a, "-d", "--delay") && next) {
			req.delay = atoi(argv[++i]);
		} else if (isOption(a, "-c", "--cursor")) {
			req.cursor = 1;
		} else if (isOption(a, "-S", "--save")) {
			saveOnly = 1;
		} else if (isOption(a, "-C", "--copy")) {
			copyOnly = 1;
		} else if (isOption(a, "-o", "--output-file") && next) {
			outputFile = argv[++i];
		} else if (isOption(a, "-t", "--type") && next) {
			if (shot_format_named(next) == NULL) {
				fprintf(stderr, _("wmshot: %s: the formats are png, jpeg and ppm\n"), next);
				return 1;
			}
			wfree(config.format);
			config.format = wstrdup(shot_format_named(argv[++i]));
		} else if (isOption(a, "-q", "--quality") && next) {
			config.quality = atoi(argv[++i]);
			if (config.quality < 1 || config.quality > 100) {
				fprintf(stderr, "%s", _("wmshot: the quality is from 1 to 100\n"));
				return 1;
			}
		} else if (isOption(a, "-R", "--record") && next) {
			recordFile = argv[++i];
		} else if (strcmp(a, "--fps") == 0 && next) {
			recordFps = atoi(argv[++i]);
			if (recordFps < 1 || recordFps > 240) {
				fprintf(stderr, "%s", _("wmshot: --fps is from 1 to 240\n"));
				return 1;
			}
		} else if (strcmp(a, "--duration") == 0 && next) {
			recordSeconds = atof(argv[++i]);
		} else if (isOption(a, "-P", "--pin")) {
			pinOnly = 1;
		} else if (isOption(a, "-T", "--ocr")) {
			ocrOnly = 1;
		} else if (isOption(a, "-U", "--share")) {
			shareToo = 1;
		} else if (strcmp(a, "--exit-on-save") == 0) {
			config.earlyExit = 1;	/* the Screenshot portal: the file saved printed, then gone */
			printPath = 1;
		} else if (strcmp(a, "--remove-file") == 0) {
			removeFile = 1;	/* the editor's Pin: the picture it wrote for this wmshot */
		} else if (isOption(a, "-l", "--list-outputs")) {
			listOutputs = 1;
		} else if (isOption(a, "-L", "--list-windows")) {
			listWindows = 1;
		} else if (isOption(a, "-F", "--no-frame")) {
			wm_ask_without_frame(1);	/* the windows without their title bar and borders */
		} else if (isOption(a, "-D", "--no-decorations")) {
			config.showPanel = 0;	/* the editor without its rows of buttons (Ctrl+B shows them) */
		} else if (strcmp(a, "--snapshot") == 0 && next) {
			snap = argv[++i];	/* the tests: the editor as a PNG, headless */
		} else if (strcmp(a, "--demo-paints") == 0) {
			demo = 1;
		} else {
			fprintf(stderr, "wmshot: %s?\n\n", a);
			usage(stderr);
			return 1;
		}
	}

	if (listOutputs) {
		if (!shot_connect(&error)) {
			fprintf(stderr, "wmshot: %s\n", _(error));
			return 1;
		}
		for (i = 0; i < shot_output_count(); i++) {
			const ShotOutput *o = shot_output(i);

			printf("%s\t%d,%d %dx%d\tscale %d\t%s\n", o->name, o->logical.x, o->logical.y, o->logical.width,
			       o->logical.height, o->scale, o->description);
		}
		return 0;
	}
	if (listWindows) {
		WMShotWindow list[256];
		int n = wm_ask_windows(list, 256, &error);

		if (n < 0) {
			fprintf(stderr, "wmshot: %s\n", error ? _(error) : _("no Waymaker"));
			return 1;
		}
		for (i = 0; i < n; i++)
			printf("%u\t%d,%d %dx%d\t%s\t%s\n", list[i].id, list[i].box.x, list[i].box.y, list[i].box.width,
			       list[i].box.height, list[i].appId, list[i].title);
		return 0;
	}

	if (recordFile) {
		WMShotWindow list[256];
		int n = req.mode == MODE_LISTED ? wm_ask_windows(list, 256, &error) : 0, k;

		for (k = 0; k < n; k++)
			if (list[k].id == req.windowId)
				req.identifier = list[k].identifier;
		return recordRequest(&req);
	}
	if (req.mode == MODE_FILE) {
		img = strcmp(req.arg, "-") == 0 ? readStdin(&error) : RLoadImage(req.arg, 0);
		if (removeFile && strcmp(req.arg, "-") != 0)
			unlink(req.arg);
		if (img == NULL) {
			fprintf(stderr, _("wmshot: %s: %s\n"), req.arg, error ? error : RMessageForError(RErrorCode));
			return 1;
		}
		if (img->format != RRGBAFormat) {
			RImage *rgba = RCreateImage((unsigned)img->width, (unsigned)img->height, 1);

			RCombineArea(rgba, img, 0, 0, (unsigned)img->width, (unsigned)img->height, 0, 0);
			{
				/* opaque: RCombineArea leaves the alpha of the empty image */
				size_t k, n = (size_t)img->width * (size_t)img->height;

				for (k = 0; k < n; k++)
					rgba->data[4 * k + 3] = 255;
			}
			RReleaseImage(img);
			img = rgba;
		}
		if (snap)
			return snapshot(snap, img, demo);
	} else if (req.mode == MODE_PANEL && snap) {
		return panelSnapshot(snap);
	} else if (req.mode != MODE_PANEL) {
		WMShotWindow list[256];
		int n = req.mode == MODE_LISTED ? wm_ask_windows(list, 256, &error) : 0, k;

		for (k = 0; k < n; k++)
			if (list[k].id == req.windowId) {
				req.identifier = list[k].identifier;
				req.frame = list[k].box;
				req.content = list[k].content;
			}
		if (req.mode == MODE_LISTED && req.identifier == NULL) {
			fprintf(stderr, _("wmshot: no window %u (wmshot --list-windows)\n"), req.windowId);
			return 1;
		}
		img = take(&req, &scale, &cancelled, &error);
		if (img == NULL) {
			if (cancelled)
				return 1;
			fprintf(stderr, "wmshot: %s\n", error ? _(error) : _("not captured"));
			return 1;
		}
	}
	shot_disconnect();
	wm_ask_close();

	if (img && (saveOnly || copyOnly || ocrOnly || (shareToo && !pinOnly)))
		return finishWithoutEditor(img);

	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fprintf(stderr, "%s", _("wmshot: no Wayland display to open a window on\n"));
		return img ? finishWithoutEditor(img) : 1;
	}
	if (img && pinOnly)
		shot_pin_open(scr, img, scale);
	else if (img)
		openEditor(scr, img, scale);
	else
		openPanel(scr);
	WMScreenMainLoop(scr);
	return 0;
}
