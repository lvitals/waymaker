/*
 * waymakerask.c -- what a program (wmshot, wmcast) asks Waymaker on the session bus (src/shot.c)
 *
 * The compositor's service is org.waymaker.Screenshot.<WAYLAND_DISPLAY>:
 * the areas dragged, the windows clicked, the focused one, the list of
 * windows, the monitor under the pointer; the countdown in its OSD, the
 * notification cards out of the picture while it is copied (and the
 * capture sound once taken), the clipboard kept after wmshot quits. Each
 * call waits for its answer (an area waits for the user to drag it; the
 * others ANSWER_MS at most: the program asking does not hang with it).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WWaymaker.h>

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <WINGs/WINGs.h>

#define NAME_PREFIX "org.waymaker.Screenshot"
#define PATH "/org/waymaker/Screenshot"
#define IFACE "org.waymaker.Screenshot"

#define ANSWER_MS 5000

static WMDBus *bus;
static char service[128];
static char lastError[256];

/* the same name src/shot.c makes from WAYLAND_DISPLAY */
static void makeName(void)
{
	const char *display = getenv("WAYLAND_DISPLAY");
	size_t n = strlen(NAME_PREFIX) + 1;
	char *p;

	snprintf(service, sizeof(service), "%s.%s", NAME_PREFIX, display && *display ? display : "wayland-0");
	for (p = service + n; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
		      *p == '-'))
			*p = '_';
	if (service[n] >= '0' && service[n] <= '9')
		service[n] = '_';
}

/* the call, and its answer: the arguments (new), NULL on an error (*cancelled when the user gave up) */
static WMPropList *call(const char *member, const char *signature, WMPropList *args, int *cancelled,
			const char **error)
{
	unsigned serial;
	Bool chosen = strcmp(member, "SelectArea") == 0 || strcmp(member, "SelectWindow") == 0;	/* by the person */
	long begin = wgetmilliseconds();

	*cancelled = 0;
	if (bus == NULL) {
		bus = WMDBusOpenSession();
		if (bus == NULL) {
			*error = N_("no session bus: Waymaker cannot be asked");
			return NULL;
		}
		makeName();
	}
	serial = WMDBusCall(bus, service, PATH, IFACE, member, signature, args);
	if (serial == 0) {
		*error = N_("the session bus refused the call");
		return NULL;
	}
	for (;;) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		long left = ANSWER_MS - (wgetmilliseconds() - begin);
		WMDBusMessage *msg;
		WMPropList *out;

		if (!chosen && WMDBusQueued(bus) == 0 && (left <= 0 || poll(&pfd, 1, (int)left) <= 0)) {
			*error = N_("Waymaker does not answer");
			return NULL;
		}
		msg = WMDBusRead(bus);
		if (msg == NULL) {
			*error = N_("the session bus is gone");
			return NULL;
		}
		if (WMDBusMessageReplySerial(msg) != serial) {
			WMDBusFreeMessage(msg);
			continue;
		}
		out = WMDBusMessageArguments(msg);
		if (WMDBusMessageIsError(msg)) {
			const char *text = "";

			if (out && WMGetPropListItemCount(out) > 0 && WMIsPLString(WMGetFromPLArray(out, 0)))
				text = WMGetFromPLString(WMGetFromPLArray(out, 0));
			if (strcmp(text, "cancelled") == 0) {
				*cancelled = 1;
			} else {
				snprintf(lastError, sizeof(lastError), "Waymaker: %s",
					 *text ? text : "not running here (no wmshot service on the bus)");
				*error = lastError;
			}
			if (out)
				WMReleasePropList(out);
			WMDBusFreeMessage(msg);
			return NULL;
		}
		WMDBusFreeMessage(msg);
		if (out == NULL)
			*error = N_("Waymaker gave an answer that cannot be read");
		return out;
	}
}

static int intAt(WMPropList *array, int i)
{
	WMPropList *v = array && i < WMGetPropListItemCount(array) ? WMGetFromPLArray(array, i) : NULL;

	return v && WMIsPLString(v) ? atoi(WMGetFromPLString(v)) : 0;
}

static const char *stringAt(WMPropList *array, int i)
{
	WMPropList *v = array && i < WMGetPropListItemCount(array) ? WMGetFromPLArray(array, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

static void readBox(WMPropList *out, int first, ShotBox *box)
{
	box->x = intAt(out, first);
	box->y = intAt(out, first + 1);
	box->width = intAt(out, first + 2);
	box->height = intAt(out, first + 3);
}

/* without the frame: the box of a window's content, when the windows' answers carry it */
static int noFrame;
static WMShotAnswer lastWindow;

const WMShotAnswer *wm_ask_last_window(void)
{
	return &lastWindow;
}

void wm_ask_without_frame(int flag)
{
	noFrame = flag;
}

/* a call that answers a box (and maybe a title, and the content's box) */
static int askBox(const char *member, const char *signature, WMPropList *args, ShotBox *box, char *title,
		  size_t size, const char **error)
{
	int cancelled;
	WMPropList *out = call(member, signature, args, &cancelled, error);

	if (out == NULL)
		return cancelled ? WM_ASK_CANCELLED : WM_ASK_FAILED;
	memset(&lastWindow, 0, sizeof(lastWindow));
	readBox(out, 0, &lastWindow.frame);
	lastWindow.content = lastWindow.frame;
	if (WMGetPropListItemCount(out) >= 9)
		readBox(out, 5, &lastWindow.content);
	snprintf(lastWindow.identifier, sizeof(lastWindow.identifier), "%s", stringAt(out, 9));
	*box = noFrame ? lastWindow.content : lastWindow.frame;
	if (title && size)
		snprintf(title, size, "%s", stringAt(out, 4));
	WMReleasePropList(out);
	if (box->width <= 0 || box->height <= 0)
		return WM_ASK_CANCELLED;
	return WM_ASK_DONE;
}

int wm_ask_select_area(ShotBox *box, const char **error)
{
	return askBox("SelectArea", "", NULL, box, NULL, 0, error);
}

int wm_ask_select_window(ShotBox *box, char *title, size_t size, const char **error)
{
	return askBox("SelectWindow", "", NULL, box, title, size, error);
}

int wm_ask_active_window(ShotBox *box, char *title, size_t size, const char **error)
{
	return askBox("ActiveWindow", "", NULL, box, title, size, error);
}

int wm_ask_without_frame_set(void)
{
	return noFrame;
}

int wm_ask_show_window(unsigned id, ShotBox *box, const char **error)
{
	char n[16];
	WMPropList *v, *args;
	int r;

	snprintf(n, sizeof(n), "%u", id);
	v = WMCreatePLString(n);
	args = WMCreatePLArray(v, NULL);
	r = askBox("ShowWindow", "u", args, box, NULL, 0, error);
	WMReleasePropList(args);
	WMReleasePropList(v);
	return r;
}

int wm_ask_windows(WMShotWindow *list, int max, const char **error)
{
	int cancelled, i, n = 0;
	WMPropList *out = call("Windows", "", NULL, &cancelled, error), *all;

	if (out == NULL)
		return -1;
	all = WMGetPropListItemCount(out) > 0 ? WMGetFromPLArray(out, 0) : NULL;
	for (i = 0; all && WMIsPLArray(all) && i < WMGetPropListItemCount(all) && n < max; i++) {
		WMPropList *row = WMGetFromPLArray(all, i);

		if (!WMIsPLArray(row) || WMGetPropListItemCount(row) < 7)
			continue;
		list[n].id = (unsigned)intAt(row, 0);
		readBox(row, 1, &list[n].box);
		snprintf(list[n].title, sizeof(list[n].title), "%s", stringAt(row, 5));
		snprintf(list[n].appId, sizeof(list[n].appId), "%s", stringAt(row, 6));
		snprintf(list[n].identifier, sizeof(list[n].identifier), "%s", stringAt(row, 7));
		list[n].content = list[n].box;
		if (WMGetPropListItemCount(row) >= 12)
			readBox(row, 8, &list[n].content);
		list[n].shown = WMGetPropListItemCount(row) >= 13 ? intAt(row, 12) != 0 : 1;
		n++;
	}
	WMReleasePropList(out);
	return n;
}

int wm_ask_pointer_output(char *name, size_t size, const char **error)
{
	int cancelled;
	WMPropList *out = call("PointerOutput", "", NULL, &cancelled, error);

	if (out == NULL)
		return WM_ASK_FAILED;
	snprintf(name, size, "%s", stringAt(out, 0));
	WMReleasePropList(out);
	return *name ? WM_ASK_DONE : WM_ASK_FAILED;
}

/* a call with no answer but its success */
static int askNothing(const char *member, const char *signature, WMPropList *args, const char **error)
{
	int cancelled;
	WMPropList *out = call(member, signature, args, &cancelled, error);

	if (out == NULL)
		return WM_ASK_FAILED;
	WMReleasePropList(out);
	return WM_ASK_DONE;
}

int wm_ask_countdown(int seconds, const char **error)
{
	char n[16];
	WMPropList *v, *args;
	int r;

	snprintf(n, sizeof(n), "%d", seconds < 0 ? 0 : seconds);
	v = WMCreatePLString(n);
	args = WMCreatePLArray(v, NULL);
	r = askNothing("Countdown", "u", args, error);
	WMReleasePropList(args);
	WMReleasePropList(v);
	return r;
}

int wm_ask_begin_capture(const char **error)
{
	return askNothing("BeginCapture", "", NULL, error);
}

int wm_ask_end_capture(int taken, const char **error)
{
	WMPropList *v = WMCreatePLString(taken ? "YES" : "NO"), *args = WMCreatePLArray(v, NULL);
	int r = askNothing("EndCapture", "b", args, error);

	WMReleasePropList(args);
	WMReleasePropList(v);
	return r;
}

int wm_ask_keep_clipboard(const char *path, const char *mime, const char **error)
{
	WMPropList *p = WMCreatePLString(path), *m = WMCreatePLString(mime), *args = WMCreatePLArray(p, m, NULL);
	int r = askNothing("KeepClipboard", "ss", args, error);

	WMReleasePropList(args);
	WMReleasePropList(p);
	WMReleasePropList(m);
	return r;
}

int wm_ask_keep_on_top(const char *appId, const char **error)
{
	WMPropList *v = WMCreatePLString(appId), *args = WMCreatePLArray(v, NULL);
	int r = askNothing("KeepOnTop", "s", args, error);

	WMReleasePropList(args);
	WMReleasePropList(v);
	return r;
}

void wm_ask_close(void)
{
	if (bus)
		WMDBusClose(bus);
	bus = NULL;
}
