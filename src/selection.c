/*
 * selection.c -- reading what a client offers: the selection, a drag; the
 * clipboard kept
 *
 * The text of the primary selection (or the clipboard) for the %s of a
 * menu command, the file list of a drag dropped on a tile of the dock for
 * its %d: the client writes it into a pipe; the compositor reads the pipe
 * from its event loop, never waiting for the client, and gives up when
 * nothing came for READ_MS.
 *
 * The clipboard of Wayland is the program's that copied: gone with it.
 * So what a program puts on the clipboard is read at once (its text, its
 * list of files, its rich text, its image: each form kept in the type the
 * program has it in) and, when the program quits with its copy still on
 * the clipboard, Waymaker offers the same itself, until another program
 * copies. A copy marked secret (a password manager's hint) is never kept.
 * What Waymaker offers takes the serial of the copy it stands for, never a
 * new one: a program asking for the clipboard with the serial of a click
 * made before (a browser letting go of its old copy, then copying anew)
 * would be refused as superseded by a serial of the compositor's.
 * wmshot gives a picture to keep the same way (KeepClipboard, shot.c).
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
#include <wlr/util/log.h>

#define READ_MS 2000
#define TEXT_MAX (1 << 20)	/* a selection read for a command */
#define KEEP_TEXT_MAX (16 << 20)	/* a text, a list, a rich text kept */
#define KEEP_IMAGE_MAX (64 << 20)	/* an image kept */

struct reading {
	int fd;
	unsigned char *bytes;
	size_t len, max;
	bool over;	/* more than max: given up */
	struct wl_event_source *source, *timer;
	void (*done)(const char *text, void *data);	/* a text, "" when none */
	void (*got)(unsigned char *bytes, size_t len, void *data);	/* the bytes (the callee's), NULL when none */
	void *data;
};

static void finish(struct reading *r)
{
	if (r->source)
		wl_event_source_remove(r->source);
	if (r->timer)
		wl_event_source_remove(r->timer);
	close(r->fd);
	if (r->got) {
		if (r->over || r->len == 0) {
			free(r->bytes);
			r->got(NULL, 0, r->data);
		} else {
			r->got(r->bytes, r->len, r->data);
		}
	} else {
		r->done(r->bytes ? (const char *)r->bytes : "", r->data);
		free(r->bytes);
	}
	free(r);
}

static int readable(int fd, uint32_t mask, void *data)
{
	struct reading *r = data;
	char buf[16384];
	ssize_t n;

	(void)mask;
	n = read(fd, buf, sizeof(buf));
	if (n > 0 && r->len + (size_t)n <= r->max) {
		unsigned char *t = realloc(r->bytes, r->len + (size_t)n + 1);

		if (t == NULL) {
			r->over = true;
			finish(r);
			return 0;
		}
		memcpy(t + r->len, buf, (size_t)n);
		r->len += (size_t)n;
		t[r->len] = 0;
		r->bytes = t;
		wl_event_source_timer_update(r->timer, READ_MS);	/* still coming */
		return 0;
	}
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	if (n > 0)
		r->over = true;
	finish(r);	/* the end, an error, or too much */
	return 0;
}

static int timeout(void *data)
{
	finish(data);
	return 0;
}

/* the best of the offered types, in the order wanted */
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

static bool offered(struct wl_array *types, const char *mime)
{
	char **t;

	wl_array_for_each(t, types)
		if (strcmp(*t, mime) == 0)
			return true;
	return false;
}

static struct reading *open_pipe(struct wm_server *server, size_t max, int *write_end)
{
	struct reading *r = calloc(1, sizeof(*r));
	int fds[2];

	if (r == NULL || pipe(fds) != 0) {
		free(r);
		return NULL;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	r->fd = fds[0];
	r->max = max;
	r->source = wl_event_loop_add_fd(wl_display_get_event_loop(server->display), r->fd, WL_EVENT_READABLE,
					 readable, r);
	r->timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), timeout, r);
	wl_event_source_timer_update(r->timer, READ_MS);
	*write_end = fds[1];
	return r;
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
	if (type == NULL || (r = open_pipe(server, TEXT_MAX, &w)) == NULL) {
		done("", data);
		return;
	}
	r->done = done;
	r->data = data;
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

	if (type == NULL || (r = open_pipe(server, TEXT_MAX, &w)) == NULL) {
		done("", data);
		return;
	}
	r->done = done;
	r->data = data;
	wlr_data_source_send(source, type, w);
	wl_display_flush_clients(server->display);
}

/* --- a clipboard of the compositor's own ----------------------------------------------------- */

/*
 * A data source of the compositor's: each of its forms (bytes) under the
 * types it is offered as, written to each client that pastes from the
 * event loop (a client slow to read never stalls the compositor). It
 * lasts until another program takes the clipboard.
 */
struct kept_form {
	unsigned char *data;
	size_t size;
	char **types;	/* NULL ended */
};

struct kept_source {
	struct wlr_data_source base;
	struct kept_form *forms;
	int count;
	int refs;	/* the source and the writes still going */
};

struct kept_write {
	struct kept_source *source;
	struct kept_form *form;
	int fd;
	size_t done;
	struct wl_event_source *event;
};

static struct wm_server *kept_server;

static void copy_drop(void);

static void kept_unref(struct kept_source *k)
{
	int i, j;

	if (--k->refs > 0)
		return;
	for (i = 0; i < k->count; i++) {
		free(k->forms[i].data);
		for (j = 0; k->forms[i].types[j]; j++)
			free(k->forms[i].types[j]);
		free(k->forms[i].types);
	}
	free(k->forms);
	free(k);
}

static void kept_write_end(struct kept_write *w)
{
	if (w->event)
		wl_event_source_remove(w->event);
	close(w->fd);
	kept_unref(w->source);
	free(w);
}

static int kept_writable(int fd, uint32_t mask, void *data)
{
	struct kept_write *w = data;
	ssize_t n;

	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		kept_write_end(w);
		return 0;
	}
	n = write(fd, w->form->data + w->done, w->form->size - w->done);
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	if (n <= 0) {
		kept_write_end(w);
		return 0;
	}
	w->done += (size_t)n;
	if (w->done >= w->form->size)
		kept_write_end(w);
	return 0;
}

static struct kept_form *kept_form_of(struct kept_source *k, const char *mime)
{
	int i, j;

	for (i = 0; i < k->count; i++)
		for (j = 0; k->forms[i].types[j]; j++)
			if (strcmp(k->forms[i].types[j], mime) == 0)
				return &k->forms[i];
	return NULL;
}

static void kept_send(struct wlr_data_source *source, const char *mime_type, int32_t fd)
{
	struct kept_source *k = wl_container_of(source, k, base);
	struct kept_form *form = mime_type ? kept_form_of(k, mime_type) : NULL;
	struct kept_write *w = form ? calloc(1, sizeof(*w)) : NULL;

	if (w == NULL) {
		close(fd);
		return;
	}
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	w->source = k;
	w->form = form;
	w->fd = fd;
	k->refs++;
	w->event = wl_event_loop_add_fd(wl_display_get_event_loop(kept_server->display), fd, WL_EVENT_WRITABLE,
					kept_writable, w);
	if (w->event == NULL)
		kept_write_end(w);
}

static void kept_destroy(struct wlr_data_source *source)
{
	struct kept_source *k = wl_container_of(source, k, base);

	kept_unref(k);
}

static const struct wlr_data_source_impl kept_impl = {
	.send = kept_send,
	.destroy = kept_destroy,
};

static struct kept_source *kept_new(struct wm_server *server)
{
	struct kept_source *k = calloc(1, sizeof(*k));

	if (k == NULL)
		return NULL;
	kept_server = server;
	k->refs = 1;
	wlr_data_source_init(&k->base, &kept_impl);
	return k;
}

/* a form: its bytes (now the source's), offered as each of types (NULL ended) */
static bool kept_add(struct kept_source *k, unsigned char *data, size_t size, const char *const *types)
{
	struct kept_form *forms = realloc(k->forms, sizeof(*forms) * (size_t)(k->count + 1));
	struct kept_form *f;
	int n, i;

	if (forms == NULL) {
		free(data);
		return false;
	}
	k->forms = forms;
	f = &forms[k->count];
	for (n = 0; types[n]; n++)
		;
	f->types = calloc((size_t)n + 1, sizeof(char *));
	if (f->types == NULL) {
		free(data);
		return false;
	}
	for (i = 0; i < n; i++) {
		char **slot;

		f->types[i] = strdup(types[i]);
		if (kept_form_of(k, types[i]) == NULL && (slot = wl_array_add(&k->base.mime_types, sizeof(*slot))))
			*slot = strdup(types[i]);
	}
	f->data = data;
	f->size = size;
	k->count++;
	return true;
}

static void kept_free(struct kept_source *k)
{
	wlr_data_source_destroy(&k->base);	/* the types, then kept_destroy */
}

/* the bytes, of that type, on the clipboard, kept by Waymaker (the data is the callee's); a text
 * offered as each type a text is pasted as too */
bool selection_keep(struct wm_server *server, const char *mime, unsigned char *data, size_t size)
{
	const char *types[8] = { mime, NULL };
	struct kept_source *k = kept_new(server);
	int i, n = 1;
	bool text;

	if (k == NULL) {
		free(data);
		return false;
	}
	if (strcmp(mime, "image/png") == 0)
		types[n++] = "image/x-png";
	/* a text (any text/..., an X11 name of one): also under each of the names a text is pasted as */
	text = strncmp(mime, "text/", 5) == 0;
	for (i = 0; text_types[i]; i++)
		text = text || strcmp(mime, text_types[i]) == 0;
	if (text)
		for (i = 0; text_types[i] && n < 7; i++)
			if (strcmp(mime, text_types[i]) != 0)
				types[n++] = text_types[i];
	if (!kept_add(k, data, size, types)) {
		kept_free(k);
		return false;
	}
	copy_drop();	/* the program's copy let go: not adopted */
	wlr_seat_set_selection(server->seat, &k->base, server->seat->selection_serial);
	return true;
}

/* --- what a program copies, kept for when it quits ------------------------------------------- */

/*
 * The forms read from the program's source as soon as it copies; its
 * source gone while still the clipboard's (the program quit, or closed
 * the window that copied), the copy is put in its place.
 */
struct copy {
	struct wm_server *server;
	struct wlr_data_source *source;	/* NULL: gone */
	struct wl_listener destroy;
	struct kept_source *kept;
	int reading;	/* the forms still coming */
	bool orphan;	/* the source went before they all came */
	bool dropped;	/* another copy came: it goes once its readings end */
};

struct copy_read {
	struct copy *copy;
	char *names[8];	/* the source's names of the form, NULL ended */
};

static struct copy *current;

static void copy_free(struct copy *c)
{
	if (c->source)
		wl_list_remove(&c->destroy.link);
	if (c->kept)
		kept_free(c->kept);
	free(c);
}

/* the program's copy gone and the clipboard empty: Waymaker's in its place */
static void copy_adopt(struct copy *c)
{
	struct kept_source *k = c->kept;

	c->kept = NULL;
	if (k == NULL || k->count == 0 || c->server->seat->selection_source != NULL) {
		if (k)
			kept_free(k);
		return;
	}
	wlr_seat_set_selection(c->server->seat, &k->base, c->server->seat->selection_serial);
	wlr_log(WLR_INFO, "clipboard: kept after its program let it go (%d forms)", k->count);
}

static void copy_got(unsigned char *bytes, size_t len, void *data)
{
	struct copy_read *cr = data;
	struct copy *c = cr->copy;
	int i;

	if (bytes && !c->dropped && c->kept)
		kept_add(c->kept, bytes, len, (const char *const *)cr->names);
	else
		free(bytes);
	for (i = 0; cr->names[i]; i++)
		free(cr->names[i]);
	free(cr);
	if (--c->reading > 0)
		return;
	if (c->dropped) {
		copy_free(c);
		return;
	}
	if (c->orphan) {
		copy_adopt(c);
		current = NULL;
		copy_free(c);
	}
}

/* one form of the source read: under the names given (those of the source's types) */
static void copy_read(struct copy *c, const char *mime, const char *const *names, size_t max)
{
	struct copy_read *cr = calloc(1, sizeof(*cr));
	struct reading *r;
	int w, i, n = 0;

	if (cr == NULL)
		return;
	for (i = 0; names[i] && n < 7; i++)
		if (offered(&c->source->mime_types, names[i]))
			cr->names[n++] = strdup(names[i]);
	if (n == 0 || (r = open_pipe(c->server, max, &w)) == NULL) {
		for (i = 0; i < n; i++)
			free(cr->names[i]);
		free(cr);
		return;
	}
	cr->copy = c;
	r->got = copy_got;
	r->data = cr;
	c->reading++;
	wlr_data_source_send(c->source, mime, w);
}

static void copy_source_destroy(struct wl_listener *listener, void *data)
{
	struct copy *c = wl_container_of(listener, c, destroy);

	(void)data;
	wl_list_remove(&c->destroy.link);
	c->source = NULL;
	/* the clipboard let go of it already (its listener is older than ours):
	 * none, or another program's since */
	if (c->server->seat->selection_source != NULL) {
		current = NULL;
		if (c->reading > 0)
			c->dropped = true;	/* freed once its readings end */
		else
			copy_free(c);
		return;
	}
	if (c->reading > 0) {
		c->orphan = true;	/* adopted once its forms came */
		return;
	}
	current = NULL;
	copy_adopt(c);
	copy_free(c);
}

static void copy_drop(void)
{
	struct copy *c = current;

	current = NULL;
	if (c == NULL)
		return;
	if (c->reading > 0) {
		c->dropped = true;	/* its readings end first */
		if (c->source) {
			wl_list_remove(&c->destroy.link);
			c->source = NULL;
		}
		return;
	}
	copy_free(c);
}

/* a program puts source on the clipboard (NULL: empties it), as it asked
 * (serial); what it copied read at once, to be kept when it quits */
void selection_set(struct wm_server *server, struct wlr_data_source *source, uint32_t serial)
{
	static const char *const uri_names[] = { "text/uri-list", NULL };
	static const char *const html_names[] = { "text/html", NULL };
	struct copy *c;
	const char *mime;
	char **t;

	copy_drop();	/* before the old source goes with the clipboard */
	wlr_seat_set_selection(server->seat, source, serial);
	if (source == NULL || source->impl == &kept_impl || server->seat->selection_source != source)
		return;
	if (offered(&source->mime_types, "x-kde-passwordManagerHint"))
		return;	/* a secret: gone with its program */
	c = calloc(1, sizeof(*c));
	if (c == NULL || (c->kept = kept_new(server)) == NULL) {
		free(c);
		return;
	}
	c->server = server;
	c->source = source;
	c->destroy.notify = copy_source_destroy;
	wl_signal_add(&source->events.destroy, &c->destroy);
	current = c;
	if ((mime = pick(&source->mime_types, text_types)) != NULL)
		copy_read(c, mime, text_types, KEEP_TEXT_MAX);
	if (offered(&source->mime_types, "text/uri-list"))
		copy_read(c, "text/uri-list", uri_names, KEEP_TEXT_MAX);
	if (offered(&source->mime_types, "text/html"))
		copy_read(c, "text/html", html_names, KEEP_TEXT_MAX);
	/* an image: the first of its types the program offers */
	mime = NULL;
	wl_array_for_each(t, &source->mime_types)
		if (strncmp(*t, "image/", 6) == 0) {
			mime = *t;
			break;
		}
	if (mime) {
		const char *names[] = { mime, strcmp(mime, "image/png") == 0 ? "image/x-png" : NULL, NULL };

		copy_read(c, mime, names, KEEP_IMAGE_MAX);
	}
	wl_display_flush_clients(server->display);
}
