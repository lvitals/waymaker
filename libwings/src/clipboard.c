/*
 * clipboard.c -- the clipboard for a program without a window (WClipboard.h)
 *
 * A Wayland connection of its own (libwings' wire, no libwayland): the
 * first seat, and its data device of ext-data-control-v1, else of
 * zwlr-data-control-v1 (the same requests and events, in the same
 * order). The compositor tells each offer (its types) then which is the
 * clipboard's and which the primary selection's; an offer neither holds
 * any more is let go. A source of ours writes the caller's bytes to each
 * pipe it is sent, until it is cancelled (another program copied); marked
 * secret, it says so to whoever asks for the mark; once, it goes after
 * the first paste.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WClipboard.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <WINGs/WUtil.h>
#include "wlwire.h"

/* the requests and events, the same in both protocols */
enum { MANAGER_CREATE_SOURCE, MANAGER_GET_DEVICE, MANAGER_DESTROY };
enum { DEVICE_SET_SELECTION, DEVICE_DESTROY, DEVICE_SET_PRIMARY };
enum { DEVICE_DATA_OFFER, DEVICE_SELECTION, DEVICE_FINISHED, DEVICE_PRIMARY };
enum { SOURCE_OFFER, SOURCE_DESTROY };
enum { SOURCE_SEND, SOURCE_CANCELLED };
enum { OFFER_RECEIVE, OFFER_DESTROY };

/* the mark of a secret (a password manager's): its value "secret" */
static const char secretHint[] = "x-kde-passwordManagerHint";

typedef struct Offer {
	uint32_t id;
	char **types;
	int count;
	struct Offer *next;
} Offer;

typedef struct Source {
	uint32_t id;	/* 0: none */
	const unsigned char *data;
	size_t size;
	int flags;
} Source;

struct WMClipboard {
	WLConnection *conn;
	uint32_t registry, manager, seat, device;
	uint32_t managerVersion;
	int ext;	/* ext-data-control-v1, else zwlr's */
	Offer *offers;	/* told, not let go */
	Offer *current[2];	/* the clipboard's, the primary selection's */
	unsigned changes[2];
	Source source[2];
	int finished;	/* the device gone (its seat) */
};

/* ------------------------------------------------------------------ */
/* The offers                                                         */
/* ------------------------------------------------------------------ */

static Offer *offerOf(WMClipboard *c, uint32_t id)
{
	Offer *o;

	for (o = c->offers; o; o = o->next)
		if (o->id == id)
			return o;
	return NULL;
}

static void offerFree(WMClipboard *c, Offer *o)
{
	Offer **p;
	int i;

	for (p = &c->offers; *p; p = &(*p)->next)
		if (*p == o) {
			*p = o->next;
			break;
		}
	if (!wl_conn_error(c->conn)) {
		wl_conn_send(c->conn, o->id, OFFER_DESTROY, "");
		wl_conn_forget(c->conn, o->id);
	}
	for (i = 0; i < o->count; i++)
		wfree(o->types[i]);
	wfree(o->types);
	wfree(o);
}

/* the offers neither selection holds: let go */
static void offersPrune(WMClipboard *c)
{
	Offer *o = c->offers, *next;

	for (; o; o = next) {
		next = o->next;
		if (o != c->current[0] && o != c->current[1])
			offerFree(c, o);
	}
}

static void offerHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WMClipboard *c = data;
	Offer *o = offerOf(c, id);
	const char *type;

	if (o == NULL || opcode != 0)	/* offer(mime_type) */
		return;
	if ((type = wl_arg_string(args)) == NULL)
		return;
	o->types = wrealloc(o->types, sizeof(char *) * (size_t)(o->count + 1));
	o->types[o->count++] = wstrdup(type);
}

static void deviceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WMClipboard *c = data;
	int which;

	(void)id;
	switch (opcode) {
	case DEVICE_DATA_OFFER: {
		Offer *o = wmalloc(sizeof(Offer));

		memset(o, 0, sizeof(*o));
		o->id = wl_arg_uint(args);
		o->next = c->offers;
		c->offers = o;
		wl_conn_set_handler(c->conn, o->id, offerHandler, c);
		return;
	}
	case DEVICE_SELECTION:
	case DEVICE_PRIMARY:
		which = opcode == DEVICE_PRIMARY;
		c->current[which] = offerOf(c, wl_arg_uint(args));	/* 0: empty */
		c->changes[which]++;
		offersPrune(c);
		return;
	case DEVICE_FINISHED:
		c->finished = 1;
		c->current[0] = c->current[1] = NULL;
		offersPrune(c);
		return;
	}
}

/* ------------------------------------------------------------------ */
/* Our sources                                                        */
/* ------------------------------------------------------------------ */

static void sourceDrop(WMClipboard *c, int which)
{
	Source *s = &c->source[which];

	if (s->id == 0)
		return;
	if (!wl_conn_error(c->conn)) {
		wl_conn_send(c->conn, s->id, SOURCE_DESTROY, "");
		wl_conn_forget(c->conn, s->id);
	}
	memset(s, 0, sizeof(*s));
}

/* the bytes into the pipe, to its end (or the reader gone) */
static void writeAll(int fd, const unsigned char *data, size_t size)
{
	size_t done = 0;
	ssize_t n;

	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
	while (done < size) {
		n = write(fd, data + done, size - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		done += (size_t)n;
	}
}

static void sourceHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WMClipboard *c = data;
	int which = c->source[1].id == id, fd;
	Source *s = &c->source[which];

	if (s->id != id)
		return;
	if (opcode == SOURCE_SEND) {
		const char *type = wl_arg_string(args);
		int mark = (s->flags & WMClipboardSecret) && type && strcmp(type, secretHint) == 0;

		fd = wl_arg_fd(args);
		if (fd >= 0) {	/* the one form, under each of its types; the mark its own */
			if (mark)
				writeAll(fd, (const unsigned char *)"secret", 6);
			else
				writeAll(fd, s->data, s->size);
			close(fd);
		}
		if ((s->flags & WMClipboardOnce) && !mark) {	/* pasted: taken off */
			sourceDrop(c, which);
			wl_conn_send(c->conn, c->device, which ? DEVICE_SET_PRIMARY : DEVICE_SET_SELECTION, "o", 0);
			wl_conn_flush(c->conn);
		}
	} else if (opcode == SOURCE_CANCELLED) {
		sourceDrop(c, which);
	}
}

/* ------------------------------------------------------------------ */
/* The connection                                                     */
/* ------------------------------------------------------------------ */

static uint32_t bind(WMClipboard *c, uint32_t name, const char *iface, uint32_t version)
{
	uint32_t id = wl_conn_new_id(c->conn, NULL, NULL);

	wl_conn_send(c->conn, c->registry, 0, "usun", name, iface, version, id);
	return id;
}

static void registryHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	WMClipboard *c = data;
	uint32_t name, version;
	const char *iface;

	(void)id;
	if (opcode != 0)	/* global(name, interface, version) */
		return;
	name = wl_arg_uint(args);
	iface = wl_arg_string(args);
	version = wl_arg_uint(args);
	if (iface == NULL)
		return;
	if (strcmp(iface, "ext_data_control_manager_v1") == 0 && !c->ext) {
		c->ext = 1;
		c->managerVersion = 1;
		c->manager = bind(c, name, iface, 1);	/* the zwlr one, if bound first, stays unused */
	} else if (strcmp(iface, "zwlr_data_control_manager_v1") == 0 && c->manager == 0) {
		c->managerVersion = version < 2 ? version : 2;
		c->manager = bind(c, name, iface, c->managerVersion);
	} else if (strcmp(iface, "wl_seat") == 0 && c->seat == 0) {
		c->seat = bind(c, name, iface, 1);
	}
}

WMClipboard *WMOpenClipboard(const char **error)
{
	WMClipboard *c = wmalloc(sizeof(WMClipboard));

	memset(c, 0, sizeof(*c));
	c->conn = wl_conn_open(NULL);
	if (c->conn == NULL) {
		*error = N_("no Wayland compositor (WAYLAND_DISPLAY)");
		wfree(c);
		return NULL;
	}
	c->registry = wl_conn_new_id(c->conn, registryHandler, c);
	wl_conn_send(c->conn, 1, 1, "n", c->registry);	/* wl_display.get_registry */
	if (wl_conn_roundtrip(c->conn) < 0) {
		*error = N_("the compositor closed the connection");
		WMCloseClipboard(c);
		return NULL;
	}
	if (c->manager == 0 || c->seat == 0) {
		*error = N_("the compositor does not let programs without a window use the clipboard "
			    "(ext-data-control, wlr-data-control)");
		WMCloseClipboard(c);
		return NULL;
	}
	c->device = wl_conn_new_id(c->conn, deviceHandler, c);
	wl_conn_send(c->conn, c->manager, MANAGER_GET_DEVICE, "no", c->device, c->seat);
	/* the offers on it now, then which they are */
	if (wl_conn_roundtrip(c->conn) < 0 || wl_conn_roundtrip(c->conn) < 0) {
		*error = N_("the compositor closed the connection");
		WMCloseClipboard(c);
		return NULL;
	}
	return c;
}

void WMCloseClipboard(WMClipboard *c)
{
	if (c == NULL)
		return;
	sourceDrop(c, 0);
	sourceDrop(c, 1);
	c->current[0] = c->current[1] = NULL;
	offersPrune(c);
	if (!wl_conn_error(c->conn)) {
		if (c->device)
			wl_conn_send(c->conn, c->device, DEVICE_DESTROY, "");
		if (c->manager)
			wl_conn_send(c->conn, c->manager, MANAGER_DESTROY, "");
		wl_conn_flush(c->conn);
	}
	wl_conn_close(c->conn);
	wfree(c);
}

int WMClipboardFd(WMClipboard *c)
{
	return wl_conn_fd(c->conn);
}

int WMClipboardDispatch(WMClipboard *c, int block)
{
	int n;

	if (wl_conn_flush(c->conn) < 0)
		return -1;
	n = wl_conn_dispatch(c->conn, block);
	if (n < 0 || wl_conn_error(c->conn) || wl_conn_flush(c->conn) < 0)
		return -1;
	return n;
}

int WMClipboardHasPrimary(WMClipboard *c)
{
	return c->ext || c->managerVersion >= 2;
}

/* ------------------------------------------------------------------ */
/* What is on it                                                      */
/* ------------------------------------------------------------------ */

unsigned WMClipboardChanges(WMClipboard *c, int primary)
{
	return c->changes[primary != 0];
}

int WMClipboardTypeCount(WMClipboard *c, int primary)
{
	Offer *o = c->current[primary != 0];

	return o ? o->count : 0;
}

const char *WMClipboardType(WMClipboard *c, int primary, int i)
{
	Offer *o = c->current[primary != 0];

	return o && i >= 0 && i < o->count ? o->types[i] : NULL;
}

int WMClipboardReceive(WMClipboard *c, int primary, const char *type)
{
	Offer *o = c->current[primary != 0];
	int fds[2], i;

	if (o == NULL || type == NULL)
		return -1;
	for (i = 0; i < o->count && strcmp(o->types[i], type) != 0; i++)
		;
	if (i == o->count || pipe(fds) != 0)
		return -1;
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	wl_conn_send(c->conn, o->id, OFFER_RECEIVE, "sh", type, fds[1]);
	close(fds[1]);	/* sent: the writer's alone */
	if (wl_conn_flush(c->conn) < 0) {
		close(fds[0]);
		return -1;
	}
	return fds[0];
}

/* ------------------------------------------------------------------ */
/* Put on it                                                          */
/* ------------------------------------------------------------------ */

int WMClipboardOffer(WMClipboard *c, int primary, const char *const *types, const void *data, size_t size,
		     int flags)
{
	int which = primary != 0, i;
	Source *s = &c->source[which];

	if (c->finished || (which && !WMClipboardHasPrimary(c)) || types == NULL || types[0] == NULL)
		return 0;
	sourceDrop(c, which);
	s->id = wl_conn_new_id(c->conn, sourceHandler, c);
	s->data = data;
	s->size = size;
	s->flags = flags;
	wl_conn_send(c->conn, c->manager, MANAGER_CREATE_SOURCE, "n", s->id);
	for (i = 0; types[i]; i++)
		wl_conn_send(c->conn, s->id, SOURCE_OFFER, "s", types[i]);
	if (flags & WMClipboardSecret)
		wl_conn_send(c->conn, s->id, SOURCE_OFFER, "s", secretHint);
	wl_conn_send(c->conn, c->device, which ? DEVICE_SET_PRIMARY : DEVICE_SET_SELECTION, "o", s->id);
	return wl_conn_roundtrip(c->conn) >= 0 && !wl_conn_error(c->conn);
}

int WMClipboardOwned(WMClipboard *c, int primary)
{
	return c->source[primary != 0].id != 0;
}

int WMClipboardClear(WMClipboard *c, int primary)
{
	int which = primary != 0;

	if (c->finished || (which && !WMClipboardHasPrimary(c)))
		return 0;
	sourceDrop(c, which);
	wl_conn_send(c->conn, c->device, which ? DEVICE_SET_PRIMARY : DEVICE_SET_SELECTION, "o", 0);
	return wl_conn_roundtrip(c->conn) >= 0 && !wl_conn_error(c->conn);
}
