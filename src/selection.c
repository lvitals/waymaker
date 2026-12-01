/*
 * selection.c -- reading what a client offers: the selection, a drag
 *
 * The text of the primary selection (or the clipboard) for the %s of a
 * menu command, the file list of a drag dropped on a tile of the dock for
 * its %d: the client writes it into a pipe; the compositor reads the pipe
 * from its event loop, never waiting for the client, and gives up after
 * READ_MS.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_seat.h>

#define READ_MS 2000
#define READ_MAX (1 << 20)

struct reading {
	int fd;
	char *text;
	size_t len;
	struct wl_event_source *source, *timer;
	void (*done)(const char *text, void *data);
	void *data;
};

static void finish(struct reading *r)
{
	if (r->source)
		wl_event_source_remove(r->source);
	if (r->timer)
		wl_event_source_remove(r->timer);
	close(r->fd);
	r->done(r->text ? r->text : "", r->data);
	free(r->text);
	free(r);
}

static int readable(int fd, uint32_t mask, void *data)
{
	struct reading *r = data;
	char buf[4096];
	ssize_t n;

	(void)mask;
	n = read(fd, buf, sizeof(buf));
	if (n > 0 && r->len + (size_t)n < READ_MAX) {
		char *t = realloc(r->text, r->len + (size_t)n + 1);

		if (t) {
			memcpy(t + r->len, buf, (size_t)n);
			r->len += (size_t)n;
			t[r->len] = 0;
			r->text = t;
		}
		return 0;
	}
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	finish(r);	/* the end, an error, or too much */
	return 0;
}

static int timeout(void *data)
{
	finish(data);
	return 0;
}

/* the best of the offered types: UTF-8 text, then plain text */
static const char *pick(struct wl_array *types, const char *const *wanted)
{
	int i;
	char **t;

	for (i = 0; wanted[i]; i++)
		wl_array_for_each(t, types)
			if (strcmp(*t, wanted[i]) == 0)
				return *t;
	return NULL;
}

static int open_pipe(struct wm_server *server, struct reading **out, void (*done)(const char *, void *), void *data,
		     int *write_end)
{
	struct reading *r = calloc(1, sizeof(*r));
	int fds[2];

	if (r == NULL || pipe(fds) != 0) {
		free(r);
		return -1;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	r->fd = fds[0];
	r->done = done;
	r->data = data;
	r->source = wl_event_loop_add_fd(wl_display_get_event_loop(server->display), r->fd, WL_EVENT_READABLE,
					 readable, r);
	r->timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), timeout, r);
	wl_event_source_timer_update(r->timer, READ_MS);
	*out = r;
	*write_end = fds[1];
	return 0;
}

static const char *const text_types[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING",
					  NULL };

/* the text of the primary selection, or of the clipboard; done gets "" when there is none */
void selection_read_text(struct wm_server *server, void (*done)(const char *text, void *data), void *data)
{
	struct wlr_primary_selection_source *ps = server->seat->primary_selection_source;
	struct wlr_data_source *ds = server->seat->selection_source;
	const char *type = ps ? pick(&ps->mime_types, text_types) : NULL;
	struct reading *r;
	int w;

	if (type == NULL)
		ps = NULL;
	if (ps == NULL)
		type = ds ? pick(&ds->mime_types, text_types) : NULL;
	if (type == NULL || open_pipe(server, &r, done, data, &w) != 0) {
		done("", data);
		return;
	}
	if (ps)
		wlr_primary_selection_source_send(ps, type, w);	/* it closes w */
	else
		wlr_data_source_send(ds, type, w);
	wl_display_flush_clients(server->display);
}

/* the files a drag carries (text/uri-list), as the source writes them */
void selection_read_uris(struct wm_server *server, struct wlr_data_source *source,
			 void (*done)(const char *text, void *data), void *data)
{
	static const char *const uri_types[] = { "text/uri-list", NULL };
	const char *type = source ? pick(&source->mime_types, uri_types) : NULL;
	struct reading *r;
	int w;

	if (type == NULL || open_pipe(server, &r, done, data, &w) != 0) {
		done("", data);
		return;
	}
	wlr_data_source_send(source, type, w);
	wl_display_flush_clients(server->display);
}
