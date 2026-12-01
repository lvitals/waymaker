/*
 * wlwire.h -- the Wayland wire protocol, client side
 *
 * A Wayland connection is a Unix stream socket carrying messages:
 *   uint32 object id; uint32 (size << 16 | opcode); arguments...
 * with file descriptors passed as SCM_RIGHTS ancillary data. This module
 * implements that framing and the object id bookkeeping; wayland.c speaks
 * the interfaces on top of it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_WLWIRE_H
#define W_WLWIRE_H

#include <stddef.h>
#include <stdint.h>

typedef struct WLConnection WLConnection;

typedef struct {
	const uint32_t *p, *end;
	WLConnection *conn;
	int error;
} WLArgs;

/* handler of the events of an object */
typedef void WLEventHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args);

/* connects to $WAYLAND_DISPLAY (or `name`) in $XDG_RUNTIME_DIR; NULL on failure */
WLConnection *wl_conn_open(const char *name);
void wl_conn_close(WLConnection *c);
int wl_conn_fd(WLConnection *c);
int wl_conn_error(WLConnection *c);	/* non zero once the connection failed */
const char *wl_conn_error_message(WLConnection *c);

/* object ids */
uint32_t wl_conn_new_id(WLConnection *c, WLEventHandler *handler, void *data);
void wl_conn_set_handler(WLConnection *c, uint32_t id, WLEventHandler *handler, void *data);
void wl_conn_forget(WLConnection *c, uint32_t id);	/* after a destructor request */

/*
 * Queues a request. Format characters: 'u' uint32, 'i' int32, 'f' fixed
 * (int, already 24.8), 's' string (may be NULL), 'o' object id, 'n' new id
 * (uint32 already allocated), 'a' array (const void *, size_t), 'h' fd.
 */
void wl_conn_send(WLConnection *c, uint32_t id, unsigned opcode, const char *fmt, ...);
int wl_conn_flush(WLConnection *c);	/* 0 ok, -1 error */

/* reads what is available (blocking if `block`) and dispatches events;
 * returns the number of events dispatched, -1 on error */
int wl_conn_dispatch(WLConnection *c, int block);
/* reads what has arrived, without blocking; non zero when an event of
 * object `id` with `opcode` is waiting to be dispatched */
int wl_conn_event_waiting(WLConnection *c, uint32_t id, unsigned opcode);
/* sends wl_display.sync and dispatches until it is answered */
int wl_conn_roundtrip(WLConnection *c);

/* argument readers for event handlers */
uint32_t wl_arg_uint(WLArgs *a);
int32_t wl_arg_int(WLArgs *a);
double wl_arg_fixed(WLArgs *a);
const char *wl_arg_string(WLArgs *a);	/* valid during the handler */
const void *wl_arg_array(WLArgs *a, size_t *size);
int wl_arg_fd(WLArgs *a);	/* the caller owns the fd */

#endif
