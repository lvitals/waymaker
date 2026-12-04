/*
 * notify.c -- the notifications
 *
 * What the programs and the system have to say for a moment shows as a
 * card at the top right of the monitor under the pointer (past the Dock's
 * column and the panels), the newest on top, a few at most:
 *
 *   org.freedesktop.Notifications (/org/freedesktop/Notifications) on the
 *     session bus: Notify, CloseNotification, GetCapabilities,
 *     GetServerInformation; the signals NotificationClosed and
 *     ActionInvoked. The programs' picture (image-data, image-path,
 *     app_icon, the icon of their desktop-entry), their urgency (a
 *     critical one stays until it is closed), their actions as buttons;
 *     expire_timeout honoured (-1: NotificationTimeout, 6 s).
 *   notify_system: the events of the system (sysevents.c, the monitors
 *     of output.c), one card per kind that replaces the one before;
 *     notify_withdraw takes it away once it is not true any more (the
 *     charger plugged in: no more "battery low").
 *
 * A click on a card runs its default action (if it has one) and closes
 * it, a click on a button runs that action; the right or the middle
 * button only closes it. A name another program already owns (a
 * notification daemon of the user's) is left to it: the system's events
 * are sent to it instead. Without a bus they still show here.
 * DisableNotifications = YES keeps the programs' cards off the screen
 * (the system's still show).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>
#include <wraster.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define BUS_NAME "org.freedesktop.DBus"

#define NOTE_WIDTH 380
#define NOTE_MARGIN 16	/* from the edges of the screen */
#define NOTE_GAP 10	/* between two cards */
#define NOTE_SHOWN 5	/* at most on the screen; the oldest goes */
#define NOTE_ACTIONS 3	/* buttons at most */
#define NOTE_DEFAULT_MS 6000

/* why a card closed (the specification's reasons) */
enum { CLOSED_EXPIRED = 1, CLOSED_DISMISSED = 2, CLOSED_CALL = 3 };

struct note {
	struct wl_list link;	/* nt.notes, the newest first */
	uint32_t id;
	char *app, *summary, *body, *icon;
	RImage *image;
	bool critical;
	bool system;	/* one of notify_system's */
	char *actions[2 * (NOTE_ACTIONS + 1)];	/* key, label...: the default one and the buttons' */
	int nactions;
	bool deflt;	/* it has a "default" action: the click on the card */
	struct wlr_scene_buffer *node;
	int w, h;
	struct wlr_box buttons[NOTE_ACTIONS];	/* in the card */
	struct wl_event_source *timer;
};

static struct {
	struct wm_server *server;
	WMDBus *bus;
	struct wl_event_source *source;
	struct wl_event_source *retry;	/* the connection lost: made again at its time */
	int retry_ms;
	bool owned;	/* the name is ours: the programs' notifications come here */
	uint32_t lastId;
	struct wl_list notes;
	uint32_t pressed;	/* the card a button went down on, 0: none */
	bool hidden;	/* out of the picture while a screenshot is taken (notify_hide) */
	struct {
		uint32_t id;	/* shown (here or by the other daemon), 0: none */
		unsigned serial;	/* the Notify sent to the other daemon, its reply not read yet */
	} sys[NOTE_KINDS];
} nt;

static uint32_t next_id(void)
{
	if (++nt.lastId == 0)
		nt.lastId = 1;
	return nt.lastId;
}

/* --- the cards ------------------------------------------------------------------------ */

static void note_free(struct note *n)
{
	int i;

	wl_list_remove(&n->link);
	if (n->timer)
		wl_event_source_remove(n->timer);
	if (n->node)
		wlr_scene_node_destroy(&n->node->node);
	if (n->image)
		RReleaseImage(n->image);
	for (i = 0; i < 2 * n->nactions; i++)
		free(n->actions[i]);
	free(n->app);
	free(n->summary);
	free(n->body);
	free(n->icon);
	free(n);
}

static struct note *note_find(uint32_t id)
{
	struct note *n;

	wl_list_for_each(n, &nt.notes, link)
		if (n->id == id)
			return n;
	return NULL;
}

static void signal_closed(uint32_t id, int reason)
{
	char a[16], b[16];
	WMPropList *pa, *pb, *args;

	if (!nt.owned)
		return;
	snprintf(a, sizeof(a), "%u", (unsigned)id);
	snprintf(b, sizeof(b), "%d", reason);
	pa = WMCreatePLString(a);
	pb = WMCreatePLString(b);
	args = WMCreatePLArray(pa, pb, NULL);
	WMDBusSignal(nt.bus, PATH, NAME, "NotificationClosed", "uu", args);
	WMReleasePropList(args);
	WMReleasePropList(pa);
	WMReleasePropList(pb);
}

/*
 * A button clicked: first a token of the click (ActivationToken, the
 * specification's 1.2), so that what the program opens for it (a folder, a
 * file) comes forward as the person asked, also a window of a program that
 * runs already; then the action.
 */
static void signal_action(uint32_t id, const char *key)
{
	char a[16], *token;
	WMPropList *pa, *pb, *args;

	if (!nt.owned)
		return;
	snprintf(a, sizeof(a), "%u", (unsigned)id);
	pa = WMCreatePLString(a);
	if ((token = view_launch_token()) != NULL) {
		WMPropList *pt = WMCreatePLString(token);

		args = WMCreatePLArray(pa, pt, NULL);
		WMDBusSignal(nt.bus, PATH, NAME, "ActivationToken", "us", args);
		WMReleasePropList(args);
		WMReleasePropList(pt);
		free(token);
	}
	pb = WMCreatePLString(key);
	args = WMCreatePLArray(pa, pb, NULL);
	WMDBusSignal(nt.bus, PATH, NAME, "ActionInvoked", "us", args);
	WMReleasePropList(args);
	WMReleasePropList(pa);
	WMReleasePropList(pb);
}

/* the monitor the cards go on: the one under the pointer, else the first one */
static bool cards_area(struct wlr_box *box)
{
	struct wm_server *server = nt.server;
	struct wlr_output *o = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
							   server->cursor->y);

	if (o == NULL && !wl_list_empty(&server->outputs)) {
		struct wm_output *first = wl_container_of(server->outputs.next, first, link);

		o = first->wlr_output;
	}
	if (o == NULL)
		return false;
	wlr_output_layout_get_box(server->output_layout, o, box);
	if (wlr_box_empty(box))
		return false;
	dock_usable_area(server, box);
	return true;
}

/* the cards one under the other from the top right corner, the newest first */
static void relayout(void)
{
	struct wlr_box box;
	struct note *n;
	int y;

	if (!cards_area(&box))
		return;
	y = box.y + NOTE_MARGIN;
	wl_list_for_each(n, &nt.notes, link) {
		if (n->node == NULL)
			continue;
		wlr_scene_node_set_position(&n->node->node, box.x + box.width - n->w - NOTE_MARGIN, y);
		wlr_scene_node_raise_to_top(&n->node->node);
		wlr_scene_node_set_enabled(&n->node->node, !nt.hidden);
		y += n->h + NOTE_GAP;
	}
}

void notify_hide(bool hidden)
{
	struct note *n;

	if (nt.notes.next == NULL || nt.hidden == hidden)
		return;
	nt.hidden = hidden;
	wl_list_for_each(n, &nt.notes, link)
		if (n->node)
			wlr_scene_node_set_enabled(&n->node->node, !hidden);
}

static void note_close(struct note *n, int reason)
{
	uint32_t id = n->id;
	int k;

	for (k = 0; k < NOTE_KINDS; k++)
		if (nt.sys[k].id == id)
			nt.sys[k].id = 0;
	if (nt.pressed == id)
		nt.pressed = 0;
	note_free(n);
	if (reason > 0)
		signal_closed(id, reason);
	relayout();
}

static int note_expired(void *data)
{
	struct note *n = note_find((uint32_t)(uintptr_t)data);

	if (n)
		note_close(n, CLOSED_EXPIRED);
	return 0;
}

/* drawn (again), its time started (again): ms 0, it stays */
static void note_paint(struct note *n, int ms)
{
	const char *labels[NOTE_ACTIONS];
	struct wlr_buffer *buffer;
	struct wlr_box area;
	int i, nlabels = 0, w = NOTE_WIDTH;

	for (i = 0; i < n->nactions; i++)
		if (strcmp(n->actions[2 * i], "default") != 0 && nlabels < NOTE_ACTIONS)
			labels[nlabels++] = n->actions[2 * i + 1];
	if (cards_area(&area) && area.width - 2 * NOTE_MARGIN < w)
		w = area.width - 2 * NOTE_MARGIN;
	if (w < 160)
		w = 160;
	buffer = frame_notification_buffer(n->app, n->summary, n->body, n->icon, n->image, n->critical, labels,
					   nlabels, n->buttons, w, &n->h);
	if (buffer == NULL)
		return;
	n->w = w;
	if (n->node == NULL)
		n->node = wlr_scene_buffer_create(nt.server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(n->node, buffer);
	wlr_buffer_drop(buffer);
	if (n->timer == NULL)
		n->timer = wl_event_loop_add_timer(wl_display_get_event_loop(nt.server->display), note_expired,
						   (void *)(uintptr_t)n->id);
	if (n->timer)
		wl_event_source_timer_update(n->timer, ms > 0 ? ms : 0);
}

/* how long a card stays: what the program asked, else NotificationTimeout; a critical one stays */
static int note_time(int asked, bool critical)
{
	int ms = defaults_int("NotificationTimeout", NOTE_DEFAULT_MS);

	if (asked == 0 || (asked < 0 && critical))
		return 0;
	if (asked > 0)
		return asked;
	return ms > 0 ? ms : NOTE_DEFAULT_MS;
}

/* a card shown, or one shown already (replaces) made again */
static uint32_t note_show(uint32_t replaces, const char *app, const char *summary, const char *body,
			  const char *icon, RImage *image, bool critical, char **actions, int nactions, int ms,
			  bool system)
{
	struct note *n = replaces ? note_find(replaces) : NULL;
	int i, count = 0;
	struct note *it, *tmp;

	if (n) {
		for (i = 0; i < 2 * n->nactions; i++)
			free(n->actions[i]);
		free(n->app);
		free(n->summary);
		free(n->body);
		free(n->icon);
		if (n->image)
			RReleaseImage(n->image);
		/* to the top, as a new one */
		wl_list_remove(&n->link);
		wl_list_insert(&nt.notes, &n->link);
	} else {
		n = calloc(1, sizeof(*n));
		if (n == NULL)
			return 0;
		n->id = next_id();
		wl_list_insert(&nt.notes, &n->link);
	}
	n->app = strdup(app ? app : "");
	n->summary = strdup(summary ? summary : "");
	n->body = strdup(body ? body : "");
	n->icon = icon && *icon ? strdup(icon) : NULL;
	n->image = image;
	if (image)
		image->refCount++;
	n->critical = critical;
	n->system = system;
	n->nactions = 0;
	n->deflt = false;
	for (i = 0; i < nactions; i++) {
		bool isDefault = strcmp(actions[2 * i], "default") == 0;

		if (isDefault ? n->deflt : n->nactions - (n->deflt ? 1 : 0) >= NOTE_ACTIONS)
			continue;	/* one default action, a few buttons */
		n->deflt |= isDefault;
		n->actions[2 * n->nactions] = strdup(actions[2 * i]);
		n->actions[2 * n->nactions + 1] = strdup(actions[2 * i + 1]);
		n->nactions++;
	}
	note_paint(n, ms);
	if (critical)
		sound_play("warning");
	/* too many: the oldest that is not critical goes, else the oldest */
	wl_list_for_each(it, &nt.notes, link)
		count++;
	while (count > NOTE_SHOWN) {
		struct note *victim = NULL;

		wl_list_for_each_reverse_safe(it, tmp, &nt.notes, link)
			if (it != n && !it->critical) {
				victim = it;
				break;
			}
		if (victim == NULL)
			victim = wl_container_of(nt.notes.prev, victim, link);
		if (victim == n)
			break;
		note_close(victim, CLOSED_EXPIRED);
		count--;
	}
	relayout();
	return n->id;
}

/* the card under the pointer, and where in it */
static struct note *note_at(struct wm_server *server, int *x, int *y)
{
	struct note *n;

	wl_list_for_each(n, &nt.notes, link) {
		struct wlr_box b;

		if (n->node == NULL || !n->node->node.enabled)
			continue;
		b.x = n->node->node.x;
		b.y = n->node->node.y;
		b.width = n->w;
		b.height = n->h;
		if (wlr_box_contains_point(&b, server->cursor->x, server->cursor->y)) {
			*x = (int)server->cursor->x - b.x;
			*y = (int)server->cursor->y - b.y;
			return n;
		}
	}
	return NULL;
}

/* a click on a card: its action (a button, else the default one) then closed; true when taken */
bool notify_button(struct wm_server *server, uint32_t button, bool pressed)
{
	struct note *n;
	int x, y, i, b = 0;

	if (server->grab_mode != CURSOR_PASSTHROUGH)
		return false;
	n = note_at(server, &x, &y);
	if (pressed) {
		nt.pressed = n ? n->id : 0;
		return n != NULL;
	}
	if (nt.pressed == 0)
		return false;
	if (n == NULL || n->id != nt.pressed) {
		nt.pressed = 0;
		return true;	/* its release, elsewhere: nothing */
	}
	nt.pressed = 0;
	if (button == 0x110) {	/* BTN_LEFT */
		const char *key = n->deflt ? "default" : NULL;

		for (i = 0; i < n->nactions; i++) {
			if (strcmp(n->actions[2 * i], "default") == 0)
				continue;
			if (wlr_box_contains_point(&n->buttons[b], x, y))
				key = n->actions[2 * i];
			b++;
		}
		if (key)
			signal_action(n->id, key);
	}
	note_close(n, CLOSED_DISMISSED);
	return true;
}

/* the monitors changed: the cards where they now go */
void notify_outputs_changed(void)
{
	if (nt.server && !wl_list_empty(&nt.notes))
		relayout();
}

/* --- the calls of the programs ---------------------------------------------------------- */

static const char *arg_string(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static WMPropList *hint(WMPropList *hints, const char *key)
{
	WMPropList *k, *v;

	if (hints == NULL || !WMIsPLDictionary(hints))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(hints, k);
	WMReleasePropList(k);
	return v;
}

static const char *hint_string(WMPropList *hints, const char *key)
{
	WMPropList *v = hint(hints, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

/* image-data (iiibiiay): width, height, rowstride, has alpha, bits per sample, channels, the bytes */
static RImage *hint_image(WMPropList *hints)
{
	static const char *const keys[] = { "image-data", "image_data", "icon_data" };
	WMPropList *v = NULL, *bytes;
	const unsigned char *data;
	int w, h, stride, channels, x, y;
	bool alpha;
	size_t len, k;
	RImage *img;

	for (k = 0; k < sizeof(keys) / sizeof(keys[0]) && v == NULL; k++)
		v = hint(hints, keys[k]);
	if (v == NULL || !WMIsPLArray(v) || WMGetPropListItemCount(v) != 7)
		return NULL;
	w = atoi(arg_string(v, 0) ? arg_string(v, 0) : "0");
	h = atoi(arg_string(v, 1) ? arg_string(v, 1) : "0");
	stride = atoi(arg_string(v, 2) ? arg_string(v, 2) : "0");
	alpha = arg_string(v, 3) && strcmp(arg_string(v, 3), "YES") == 0;
	channels = atoi(arg_string(v, 5) ? arg_string(v, 5) : "0");
	bytes = WMGetFromPLArray(v, 6);
	if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || channels != (alpha ? 4 : 3) ||
	    atoi(arg_string(v, 4) ? arg_string(v, 4) : "0") != 8 || bytes == NULL || !WMIsPLData(bytes))
		return NULL;
	data = WMGetPLDataBytes(bytes);
	len = (size_t)WMGetPLDataLength(bytes);
	if (stride < w * channels || len < (size_t)stride * (size_t)(h - 1) + (size_t)(w * channels))
		return NULL;
	img = RCreateImage((unsigned)w, (unsigned)h, 1);
	if (img == NULL)
		return NULL;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			const unsigned char *s = data + (size_t)y * (size_t)stride + (size_t)(x * channels);
			unsigned char *d = img->data + ((size_t)y * (size_t)w + (size_t)x) * 4;

			d[0] = s[0];
			d[1] = s[1];
			d[2] = s[2];
			d[3] = alpha ? s[3] : 255;
		}
	return img;
}

/* the icon of the program that sent it: its desktop-entry hint */
static const char *entry_icon(WMPropList *hints)
{
	const char *entry = hint_string(hints, "desktop-entry");
	WMDesktopEntry *e = entry && *entry ? WMFindApplication(entry) : NULL;

	return e ? WMDesktopEntryIcon(e) : NULL;
}

/* Notify(app_name, replaces_id, app_icon, summary, body, actions, hints, expire_timeout) -> id */
static void call_notify(WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call), *acts, *hints, *v, *out;
	const char *app, *icon, *summary, *body, *u;
	char *actions[2 * 16];
	int nactions = 0, i, count, timeout;
	uint32_t replaces, id;
	bool critical;
	RImage *image;
	char num[16];

	if (args == NULL || WMGetPropListItemCount(args) != 8) {
		WMDBusReplyError(nt.bus, call, "org.freedesktop.DBus.Error.InvalidArgs", "Notify: susssasa{sv}i");
		if (args)
			WMReleasePropList(args);
		return;
	}
	app = arg_string(args, 0);
	replaces = (uint32_t)strtoul(arg_string(args, 1) ? arg_string(args, 1) : "0", NULL, 10);
	icon = arg_string(args, 2);
	summary = arg_string(args, 3);
	body = arg_string(args, 4);
	acts = WMGetFromPLArray(args, 5);
	hints = WMGetFromPLArray(args, 6);
	timeout = atoi(arg_string(args, 7) ? arg_string(args, 7) : "-1");
	count = acts && WMIsPLArray(acts) ? WMGetPropListItemCount(acts) : 0;
	for (i = 0; i + 1 < count && nactions < 16; i += 2) {
		const char *k = arg_string(acts, i), *l = arg_string(acts, i + 1);

		if (k && l) {
			actions[2 * nactions] = (char *)k;
			actions[2 * nactions + 1] = (char *)l;
			nactions++;
		}
	}
	u = hint_string(hints, "urgency");
	critical = u && atoi(u) >= 2;
	image = hint_image(hints);
	if (image == NULL && hint_string(hints, "image-path"))
		icon = hint_string(hints, "image-path");
	else if (image == NULL && hint_string(hints, "image_path"))
		icon = hint_string(hints, "image_path");
	if ((icon == NULL || *icon == 0) && image == NULL)
		icon = entry_icon(hints);
	if (defaults_bool("DisableNotifications", false)) {
		/* not shown, but answered: the program goes on */
		id = replaces ? replaces : next_id();
	} else {
		id = note_show(replaces && note_find(replaces) && !note_find(replaces)->system ? replaces : 0, app,
			       summary, body, icon, image, critical, actions, nactions, note_time(timeout, critical),
			       false);
	}
	if (image)
		RReleaseImage(image);
	snprintf(num, sizeof(num), "%u", (unsigned)id);
	v = WMCreatePLString(num);
	out = WMCreatePLArray(v, NULL);
	WMDBusReply(nt.bus, call, "u", out);
	WMReleasePropList(out);
	WMReleasePropList(v);
	WMReleasePropList(args);
}

static void call_close(WMDBusMessage *call)
{
	WMPropList *args = WMDBusMessageArguments(call);
	const char *a = arg_string(args, 0);
	struct note *n = a ? note_find((uint32_t)strtoul(a, NULL, 10)) : NULL;

	if (n && !n->system)
		note_close(n, CLOSED_CALL);
	WMDBusReply(nt.bus, call, "", NULL);
	if (args)
		WMReleasePropList(args);
}

static void reply_strings(WMDBusMessage *call, const char *signature, const char *const *values, int n)
{
	WMPropList *out = WMCreatePLArray(NULL);
	int i;

	for (i = 0; i < n; i++) {
		WMPropList *v = WMCreatePLString(values[i]);

		WMAddToPLArray(out, v);
		WMReleasePropList(v);
	}
	WMDBusReply(nt.bus, call, signature, out);
	WMReleasePropList(out);
}

static void call_capabilities(WMDBusMessage *call)
{
	static const char *const caps[] = { "body", "actions", "icon-static", "persistence" };
	WMPropList *list = WMCreatePLArray(NULL), *out;
	size_t i;

	for (i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
		WMPropList *v = WMCreatePLString(caps[i]);

		WMAddToPLArray(list, v);
		WMReleasePropList(v);
	}
	out = WMCreatePLArray(list, NULL);
	WMDBusReply(nt.bus, call, "as", out);
	WMReleasePropList(out);
	WMReleasePropList(list);
}

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" NAME "\">\n"
	"  <method name=\"Notify\"><arg type=\"s\" name=\"app_name\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"replaces_id\" direction=\"in\"/><arg type=\"s\" name=\"app_icon\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"summary\" direction=\"in\"/><arg type=\"s\" name=\"body\" direction=\"in\"/>"
	"<arg type=\"as\" name=\"actions\" direction=\"in\"/><arg type=\"a{sv}\" name=\"hints\" direction=\"in\"/>"
	"<arg type=\"i\" name=\"expire_timeout\" direction=\"in\"/><arg type=\"u\" name=\"id\" direction=\"out\"/>"
	"</method>\n"
	"  <method name=\"CloseNotification\"><arg type=\"u\" name=\"id\" direction=\"in\"/></method>\n"
	"  <method name=\"GetCapabilities\"><arg type=\"as\" name=\"capabilities\" direction=\"out\"/></method>\n"
	"  <method name=\"GetServerInformation\"><arg type=\"s\" name=\"name\" direction=\"out\"/>"
	"<arg type=\"s\" name=\"vendor\" direction=\"out\"/><arg type=\"s\" name=\"version\" direction=\"out\"/>"
	"<arg type=\"s\" name=\"spec_version\" direction=\"out\"/></method>\n"
	"  <signal name=\"NotificationClosed\"><arg type=\"u\" name=\"id\"/><arg type=\"u\" name=\"reason\"/></signal>\n"
	"  <signal name=\"ActionInvoked\"><arg type=\"u\" name=\"id\"/><arg type=\"s\" name=\"action_key\"/></signal>\n"
	" </interface>\n"
	"</node>\n";

static bool is(const char *a, const char *b)
{
	return a && strcmp(a, b) == 0;
}

/* the reply of the other daemon to a Notify of ours: the id it gave, to replace or close it later */
static void other_replied(WMDBusMessage *msg)
{
	unsigned serial = WMDBusMessageReplySerial(msg);
	int k;

	for (k = 0; serial && k < NOTE_KINDS; k++)
		if (nt.sys[k].serial == serial) {
			WMPropList *args = WMDBusMessageIsError(msg) ? NULL : WMDBusMessageArguments(msg);
			const char *a = arg_string(args, 0);

			nt.sys[k].serial = 0;
			nt.sys[k].id = a ? (uint32_t)strtoul(a, NULL, 10) : 0;
			if (args)
				WMReleasePropList(args);
		}
}

static void dispatch(WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);
	bool ours = nt.owned && is(WMDBusMessagePath(msg), PATH) && (iface == NULL || is(iface, NAME));

	if (WMDBusMessageIsSignal(msg))
		return;
	if (!WMDBusMessageIsCall(msg)) {
		other_replied(msg);
		return;
	}
	if (member == NULL)
		return;
	if (ours && strcmp(member, "Notify") == 0)
		call_notify(msg);
	else if (ours && strcmp(member, "CloseNotification") == 0)
		call_close(msg);
	else if (ours && strcmp(member, "GetCapabilities") == 0)
		call_capabilities(msg);
	else if (ours && strcmp(member, "GetServerInformation") == 0) {
		static const char *const info[] = { "Waymaker", "Waymaker", "1.0", "1.2" };

		reply_strings(msg, "ssss", info, 4);
	} else if (is(iface, "org.freedesktop.DBus.Introspectable") && strcmp(member, "Introspect") == 0) {
		const char *const v[] = { introspection };

		reply_strings(msg, "s", v, 1);
	} else if (is(iface, "org.freedesktop.DBus.Peer") && strcmp(member, "Ping") == 0)
		WMDBusReply(nt.bus, msg, "", NULL);
	else
		WMDBusReplyError(nt.bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
}

/* --- the system's events ---------------------------------------------------------------- */

/* sent to the daemon that owns the name: Notify with the id it gave before for that kind */
static void other_notify(enum wm_note_kind kind, enum wm_note_urgency urgency, const char *icon,
			 const char *summary, const char *body)
{
	WMPropList *items[8], *args, *hints, *k, *u, *lv;
	char id[16], level[4];
	int i;

	snprintf(id, sizeof(id), "%u", (unsigned)nt.sys[kind].id);
	snprintf(level, sizeof(level), "%d", (int)urgency);
	k = WMCreatePLString("urgency");
	lv = WMCreatePLString(level);
	u = WMDBusVariant("y", lv);
	WMReleasePropList(lv);
	hints = WMCreatePLDictionary(k, u, NULL);
	items[0] = WMCreatePLString("Waymaker");
	items[1] = WMCreatePLString(id);
	items[2] = WMCreatePLString(icon ? icon : "");
	items[3] = WMCreatePLString(summary ? summary : "");
	items[4] = WMCreatePLString(body ? body : "");
	items[5] = WMCreatePLArray(NULL);
	items[6] = hints;
	items[7] = WMCreatePLString(urgency == NOTE_CRITICAL ? "0" : "-1");
	args = WMCreatePLArray(items[0], items[1], items[2], items[3], items[4], items[5], items[6], items[7], NULL);
	nt.sys[kind].serial = WMDBusCall(nt.bus, NAME, PATH, NAME, "Notify", "susssasa{sv}i", args);
	WMReleasePropList(args);
	for (i = 0; i < 8; i++)
		WMReleasePropList(items[i]);
	WMReleasePropList(k);
	WMReleasePropList(u);
}

/*
 * An event of the system: shown here (or by the daemon of the user's),
 * in place of the one of the same kind before it. A critical one stays
 * until it is clicked or withdrawn.
 */
void notify_system(enum wm_note_kind kind, enum wm_note_urgency urgency, const char *icon, const char *summary,
		   const char *body)
{
	if (nt.server == NULL || (int)kind >= NOTE_KINDS)
		return;
	wlr_log(WLR_INFO, "notify: %s%s%s", summary, body && *body ? ": " : "", body ? body : "");
	if (nt.bus && !nt.owned) {
		other_notify(kind, urgency, icon, summary, body);
		return;
	}
	nt.sys[kind].id = note_show(nt.sys[kind].id, _("System"), summary, body, icon, NULL,
				    urgency == NOTE_CRITICAL, NULL, 0,
				    note_time(urgency == NOTE_LOW ? 4000 : -1, urgency == NOTE_CRITICAL), true);
}

/* what an event said is not true any more: its card goes */
void notify_withdraw(enum wm_note_kind kind)
{
	struct note *n;

	if (nt.server == NULL || (int)kind >= NOTE_KINDS || nt.sys[kind].id == 0)
		return;
	if (nt.bus && !nt.owned) {
		char id[16];
		WMPropList *v, *args;

		snprintf(id, sizeof(id), "%u", (unsigned)nt.sys[kind].id);
		v = WMCreatePLString(id);
		args = WMCreatePLArray(v, NULL);
		WMDBusCall(nt.bus, NAME, PATH, NAME, "CloseNotification", "u", args);
		WMReleasePropList(args);
		WMReleasePropList(v);
		nt.sys[kind].id = 0;
		return;
	}
	n = note_find(nt.sys[kind].id);
	nt.sys[kind].id = 0;
	if (n)
		note_close(n, CLOSED_CALL);
}

/* --- the connection ------------------------------------------------------------------- */

static void stop(void)
{
	if (nt.source)
		wl_event_source_remove(nt.source);
	nt.source = NULL;
	WMDBusClose(nt.bus);
	nt.bus = NULL;
	nt.owned = false;
}

#define RETRY_FIRST_MS 1000
#define RETRY_MOST_MS 30000

static bool connect_bus(void);

static int reconnect(void *data)
{
	(void)data;
	if (nt.bus == NULL && !connect_bus()) {
		/* the bus not there yet (restarted): later, less often */
		nt.retry_ms = nt.retry_ms * 2 > RETRY_MOST_MS ? RETRY_MOST_MS : nt.retry_ms * 2;
		wl_event_source_timer_update(nt.retry, nt.retry_ms);
	}
	return 0;
}

/*
 * The connection lost (a message it could not read, the bus restarted):
 * made again, the name asked again. Given up, the name would be nobody's
 * and every program's notification lost, or, held by another program, it
 * would wait for an answer that never comes.
 */
static void lost(void)
{
	wlr_log(WLR_ERROR, "notify: the session bus is gone, connecting again");
	stop();
	if (nt.server == NULL)
		return;
	if (nt.retry == NULL)
		nt.retry = wl_event_loop_add_timer(wl_display_get_event_loop(nt.server->display), reconnect, NULL);
	nt.retry_ms = RETRY_FIRST_MS;
	if (nt.retry)
		wl_event_source_timer_update(nt.retry, nt.retry_ms);
}

static int readable(int fd, uint32_t mask, void *data)
{
	(void)fd;
	(void)data;
	if (nt.bus == NULL)
		return 0;
	do {
		WMDBusMessage *msg;

		if (!(mask & WL_EVENT_READABLE) && WMDBusQueued(nt.bus) == 0) {
			lost();
			return 0;
		}
		msg = WMDBusRead(nt.bus);
		if (msg == NULL) {
			lost();
			return 0;
		}
		dispatch(msg);
		WMDBusFreeMessage(msg);
		mask = 0;
	} while (nt.bus && WMDBusQueued(nt.bus) > 0);
	return 0;
}

static bool connect_bus(void)
{
	nt.bus = WMDBusOpenSession();
	if (nt.bus == NULL)
		return false;
	nt.owned = WMDBusRequestName(nt.bus, NAME);
	if (!nt.owned)
		wlr_log(WLR_INFO, "notify: %s belongs to another program, the system's events go to it", NAME);
	nt.source = wl_event_loop_add_fd(wl_display_get_event_loop(nt.server->display), WMDBusFD(nt.bus),
					 WL_EVENT_READABLE, readable, NULL);
	/* the system's cards shown by the other daemon: ids of a connection gone */
	for (int k = 0; k < NOTE_KINDS; k++)
		nt.sys[k].serial = 0;
	if (WMDBusQueued(nt.bus) > 0)
		readable(WMDBusFD(nt.bus), WL_EVENT_READABLE, NULL);
	return true;
}

void notify_init(struct wm_server *server)
{
	nt.server = server;
	wl_list_init(&nt.notes);
	if (!connect_bus())
		wlr_log(WLR_INFO, "notify: no session bus, only the system's events show");
}

void notify_finish(void)
{
	if (nt.server == NULL)
		return;
	while (!wl_list_empty(&nt.notes)) {
		struct note *n = wl_container_of(nt.notes.next, n, link);

		note_free(n);
	}
	if (nt.bus)
		stop();
	if (nt.retry)
		wl_event_source_remove(nt.retry);
	nt.retry = NULL;
	nt.server = NULL;
}
