/*
 * toplevelsession.c -- the windows of a program as it left them:
 * xdg-session-management-v1
 *
 * A program asks for a session (xdg_session_manager_v1.get_session), a new
 * one whose identifier it keeps (created) or one it had (restored), and
 * names its windows in it: add_toplevel for a window it opens anew,
 * restore_toplevel for one it opens again, before that window's first
 * commit. A window opened again under a name the session knows comes back
 * where it was, at its size, maximized if it was (its restored event
 * before its first configure), and on the workspace it was on (or on
 * every one) when the program recovers or restores its session; one it
 * launches anew (reason launch) opens on the current workspace, where it
 * was launched. A window that opens on another workspace stays out of
 * sight until that one is shown, without the keyboard (view_mapped); one of a group of arranged windows that
 * its program remakes at once (a title bar of its own turned on or off)
 * takes its place in the group again, selected (arrange.c: the window's
 * session_key).
 *
 * The state of a window is taken when it is hidden or closed, when its
 * session is given up (destroy) and when Waymaker quits; the sessions are
 * kept in $XDG_STATE_HOME/waymaker/sessions (a property list), so they
 * last across the program's runs and Waymaker's. Up to MAX_SESSIONS of
 * them, the one used longest ago forgotten for a new one; remove forgets
 * one at once.
 *
 * The three interfaces are declared here by hand, as wayland-scanner would
 * write them, so the build needs no generator (as iconmgr.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include <WINGs/WUtil.h>

#define MAX_SESSIONS 64
#define MAX_NAMES 256	/* windows named in one session */

/* --- the protocol ----------------------------------------------------------- */

static const struct wl_interface session_interface;
static const struct wl_interface toplevel_session_interface;

/* only its name is compared when a request carries one (wl_interface_equal) */
static const struct wl_interface xdg_toplevel_stub = { "xdg_toplevel", 1, 0, NULL, 0, NULL };

static const struct wl_interface *session_types[] = {
	NULL,
	&session_interface,
	NULL,
	NULL,
	&toplevel_session_interface,
	&xdg_toplevel_stub,
	NULL,
};

static const struct wl_message manager_requests[] = {
	{ "destroy", "", NULL },
	{ "get_session", "nu?s", session_types + 1 },
};

static const struct wl_interface manager_interface = {
	"xdg_session_manager_v1", 1, 2, manager_requests, 0, NULL,
};

static const struct wl_message session_requests[] = {
	{ "destroy", "", NULL },
	{ "remove", "", NULL },
	{ "add_toplevel", "nos", session_types + 4 },
	{ "restore_toplevel", "nos", session_types + 4 },
	{ "remove_toplevel", "s", session_types },
};

static const struct wl_message session_events[] = {
	{ "created", "s", session_types },
	{ "restored", "", NULL },
	{ "replaced", "", NULL },
};

static const struct wl_interface session_interface = {
	"xdg_session_v1", 1, 5, session_requests, 3, session_events,
};

static const struct wl_message toplevel_session_requests[] = {
	{ "destroy", "", NULL },
	{ "rename", "s", session_types },
};

static const struct wl_message toplevel_session_events[] = {
	{ "restored", "", NULL },
};

static const struct wl_interface toplevel_session_interface = {
	"xdg_toplevel_session_v1", 1, 2, toplevel_session_requests, 1, toplevel_session_events,
};

struct manager_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*get_session)(struct wl_client *client, struct wl_resource *resource, uint32_t id, uint32_t reason,
			    const char *session_id);
};

struct session_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*remove)(struct wl_client *client, struct wl_resource *resource);
	void (*add_toplevel)(struct wl_client *client, struct wl_resource *resource, uint32_t id,
			     struct wl_resource *toplevel, const char *name);
	void (*restore_toplevel)(struct wl_client *client, struct wl_resource *resource, uint32_t id,
				 struct wl_resource *toplevel, const char *name);
	void (*remove_toplevel)(struct wl_client *client, struct wl_resource *resource, const char *name);
};

struct toplevel_session_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*rename)(struct wl_client *client, struct wl_resource *resource, const char *name);
};

enum {
	MANAGER_ERROR_IN_USE = 1,
	MANAGER_ERROR_INVALID_SESSION_ID = 2,
	MANAGER_ERROR_INVALID_REASON = 3,
};

enum {
	SESSION_ERROR_NAME_IN_USE = 1,
	SESSION_ERROR_ALREADY_MAPPED = 2,
	SESSION_ERROR_INVALID_NAME = 3,
	SESSION_ERROR_ALREADY_ADDED = 4,
};

enum { REASON_LAUNCH = 1, REASON_RECOVER = 2, REASON_SESSION_RESTORE = 3 };

enum { SESSION_CREATED = 0, SESSION_RESTORED = 1, SESSION_REPLACED = 2 };
#define TOPLEVEL_SESSION_RESTORED 0

/* --- the sessions ----------------------------------------------------------- */

/* a window named in a session */
struct entry {
	struct wl_list link;	/* session.entries */
	struct session *session;
	char *name;
	bool known;	/* its state taken: it can be restored */
	struct wlr_box box;	/* the scene node's position and the window's size, as wm_view.saved */
	bool maximized;
	int workspace;
	bool omnipresent;
	uint64_t key;	/* wm_view.session_key of the windows it names */
	struct wm_view *view;	/* the window it names now; NULL: none */
	struct wl_resource *resource;	/* its xdg_toplevel_session_v1; NULL: none */
	bool restoring;	/* restore_toplevel found its state: given at its first commit */
};

struct session {
	struct wl_list link;	/* tsm.sessions */
	char *id;
	struct wl_list entries;
	struct wl_resource *resource;	/* in use; NULL: kept for a later run */
	uint32_t reason;	/* why it was asked for (REASON_*) */
	long long used;	/* when it was last asked for (seconds): the oldest forgotten first */
};

static struct {
	struct wm_server *server;
	struct wl_list sessions;
	uint64_t keys;	/* the last session_key given */
	bool finished;	/* Waymaker quitting: nothing written any more */
} tsm;

static char *sessions_path(void)
{
	const char *xdg = getenv("XDG_STATE_HOME"), *home = getenv("HOME");

	return xdg && *xdg ? wstrprintf("%s/waymaker/sessions", xdg) :
		wstrprintf("%s/.local/state/waymaker/sessions", home ? home : ".");
}

/* a string the protocol accepts: UTF-8, not empty */
static bool valid_utf8(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;

	if (s == NULL || *s == '\0')
		return false;
	while (*p) {
		int n = *p < 0x80 ? 0 : (*p & 0xe0) == 0xc0 ? 1 : (*p & 0xf0) == 0xe0 ? 2 : (*p & 0xf8) == 0xf0 ? 3 : -1;

		if (n < 0 || (n == 1 && *p < 0xc2))
			return false;
		for (p++; n > 0; n--, p++)
			if ((*p & 0xc0) != 0x80)
				return false;
	}
	return true;
}

/* a new identifier: 32 hexadecimal digits from the system's random source */
static char *new_id(void)
{
	unsigned char bytes[16];
	char id[33];
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC), i;
	bool got = fd >= 0 && read(fd, bytes, sizeof(bytes)) == (ssize_t)sizeof(bytes);

	if (fd >= 0)
		close(fd);
	if (!got) {	/* no random source: the time and a counter, still unique in this run */
		static unsigned count;
		unsigned long long t = (unsigned long long)time(NULL) ^ ((unsigned long long)getpid() << 32);

		for (i = 0; i < 8; i++)
			bytes[i] = (unsigned char)(t >> (i * 8));
		for (i = 8; i < 16; i++)
			bytes[i] = (unsigned char)(++count >> ((i - 8) % 4 * 8));
	}
	for (i = 0; i < 16; i++)
		snprintf(id + i * 2, 3, "%02x", bytes[i]);
	return wstrdup(id);
}

static struct session *find_session(const char *id)
{
	struct session *s;

	wl_list_for_each(s, &tsm.sessions, link)
		if (strcmp(s->id, id) == 0)
			return s;
	return NULL;
}

static struct entry *find_entry(struct session *s, const char *name)
{
	struct entry *e;

	wl_list_for_each(e, &s->entries, link)
		if (strcmp(e->name, name) == 0)
			return e;
	return NULL;
}

/* the entry that names a window now, in any session */
static struct entry *entry_of(struct wm_view *view)
{
	struct session *s;
	struct entry *e;

	wl_list_for_each(s, &tsm.sessions, link)
		wl_list_for_each(e, &s->entries, link)
			if (e->view == view)
				return e;
	return NULL;
}

static struct entry *new_entry(struct session *s, const char *name)
{
	struct entry *e = wmalloc(sizeof(*e));

	memset(e, 0, sizeof(*e));
	e->session = s;
	e->name = wstrdup(name);
	e->key = ++tsm.keys;
	wl_list_insert(s->entries.prev, &e->link);
	return e;
}

/* the window's state now, in its entry */
static void take_state(struct entry *e)
{
	struct wm_view *v = e->view;

	if (v == NULL || !v->mapped || v->fullscreen)
		return;	/* fullscreen: the state before it is kept */
	e->maximized = v->maximized;
	e->workspace = v->workspace;
	e->omnipresent = v->omnipresent;
	if (v->maximized || v->tile != SNAP_NONE) {
		e->box = v->saved;	/* where it goes back to */
	} else {
		e->box = *view_geometry(v);
		e->box.x = v->scene_tree->node.x;
		e->box.y = v->scene_tree->node.y;
	}
	e->known = e->box.width > 0 && e->box.height > 0;
}

/* the entry's xdg_toplevel_session_v1 no longer acts */
static void entry_inert(struct entry *e)
{
	if (e->resource) {
		wl_resource_set_user_data(e->resource, NULL);
		e->resource = NULL;
	}
}

static void free_entry(struct entry *e)
{
	entry_inert(e);
	if (e->view && e->view->session_key == e->key)
		e->view->session_key = 0;
	wl_list_remove(&e->link);
	free(e->name);
	free(e);
}

/* the session no longer in use: its windows' states taken, their objects inert */
static void session_inert(struct session *s)
{
	struct entry *e;

	if (s->resource) {
		wl_resource_set_user_data(s->resource, NULL);
		s->resource = NULL;
	}
	wl_list_for_each(e, &s->entries, link) {
		take_state(e);
		entry_inert(e);
		e->view = NULL;	/* no longer followed */
		e->restoring = false;
	}
}

static void free_session(struct session *s)
{
	struct entry *e, *tmp;

	session_inert(s);
	wl_list_for_each_safe(e, tmp, &s->entries, link)
		free_entry(e);
	wl_list_remove(&s->link);
	free(s->id);
	free(s);
}

/* --- kept on disk ----------------------------------------------------------- */

static void put_string(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

static void put_number(WMPropList *dict, const char *key, long long value)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%lld", value);
	put_string(dict, key, buf);
}

static WMPropList *get(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v;
}

static long long get_number(WMPropList *dict, const char *key)
{
	WMPropList *v = get(dict, key);

	return v && WMIsPLString(v) ? strtoll(WMGetFromPLString(v), NULL, 10) : 0;
}

/* every session as it is now, written to disk */
static void write_sessions(void)
{
	WMPropList *all, *k;
	struct session *s;
	struct entry *e;
	char *path;

	if (tsm.finished || tsm.server == NULL || tsm.server->screenshot)
		return;
	all = WMCreatePLDictionary(NULL, NULL);
	wl_list_for_each(s, &tsm.sessions, link) {
		WMPropList *sd = WMCreatePLDictionary(NULL, NULL), *wins = WMCreatePLDictionary(NULL, NULL);

		wl_list_for_each(e, &s->entries, link) {
			WMPropList *wd;

			take_state(e);
			if (!e->known)
				continue;
			wd = WMCreatePLDictionary(NULL, NULL);
			put_number(wd, "X", e->box.x);
			put_number(wd, "Y", e->box.y);
			put_number(wd, "Width", e->box.width);
			put_number(wd, "Height", e->box.height);
			put_string(wd, "Maximized", e->maximized ? "YES" : "NO");
			put_number(wd, "Workspace", e->workspace);
			put_string(wd, "Omnipresent", e->omnipresent ? "YES" : "NO");
			k = WMCreatePLString(e->name);
			WMPutInPLDictionary(wins, k, wd);
			WMReleasePropList(k);
			WMReleasePropList(wd);
		}
		put_number(sd, "Used", s->used);
		k = WMCreatePLString("Windows");
		WMPutInPLDictionary(sd, k, wins);
		WMReleasePropList(k);
		WMReleasePropList(wins);
		k = WMCreatePLString(s->id);
		WMPutInPLDictionary(all, k, sd);
		WMReleasePropList(k);
		WMReleasePropList(sd);
	}
	path = sessions_path();
	if (!WMWritePropListToFile(all, path))
		wlr_log(WLR_ERROR, "sessions: cannot write %s", path);
	free(path);
	WMReleasePropList(all);
}

static void read_sessions(void)
{
	char *path = sessions_path();
	WMPropList *all = WMReadPropListFromFile(path), *ids;
	int i, j;

	free(path);
	if (all == NULL || !WMIsPLDictionary(all)) {
		if (all)
			WMReleasePropList(all);
		return;
	}
	ids = WMGetPLDictionaryKeys(all);
	for (i = 0; ids && i < WMGetPropListItemCount(ids); i++) {
		WMPropList *key = WMGetFromPLArray(ids, i), *sd, *wins, *names;
		const char *id = WMIsPLString(key) ? WMGetFromPLString(key) : NULL;
		struct session *s;

		if (!valid_utf8(id) || find_session(id))
			continue;
		sd = WMGetFromPLDictionary(all, key);
		s = wmalloc(sizeof(*s));
		memset(s, 0, sizeof(*s));
		s->id = wstrdup(id);
		s->used = get_number(sd, "Used");
		wl_list_init(&s->entries);
		wl_list_insert(tsm.sessions.prev, &s->link);
		wins = get(sd, "Windows");
		names = wins && WMIsPLDictionary(wins) ? WMGetPLDictionaryKeys(wins) : NULL;
		for (j = 0; names && j < WMGetPropListItemCount(names) && j < MAX_NAMES; j++) {
			WMPropList *nk = WMGetFromPLArray(names, j), *wd = WMGetFromPLDictionary(wins, nk), *m;
			const char *name = WMIsPLString(nk) ? WMGetFromPLString(nk) : NULL;
			struct entry *e;

			if (!valid_utf8(name) || find_entry(s, name))
				continue;
			e = new_entry(s, name);
			e->box.x = (int)get_number(wd, "X");
			e->box.y = (int)get_number(wd, "Y");
			e->box.width = (int)get_number(wd, "Width");
			e->box.height = (int)get_number(wd, "Height");
			m = get(wd, "Maximized");
			e->maximized = m && WMIsPLString(m) && strcasecmp(WMGetFromPLString(m), "YES") == 0;
			e->workspace = (int)get_number(wd, "Workspace");
			m = get(wd, "Omnipresent");
			e->omnipresent = m && WMIsPLString(m) && strcasecmp(WMGetFromPLString(m), "YES") == 0;
			e->known = e->box.width > 0 && e->box.height > 0;
		}
		if (names)
			WMReleasePropList(names);
	}
	if (ids)
		WMReleasePropList(ids);
	WMReleasePropList(all);
}

/* room for a new session: the one used longest ago (not in use) forgotten */
static void make_room(void)
{
	struct session *s, *oldest = NULL;
	int n = 0;

	wl_list_for_each(s, &tsm.sessions, link) {
		n++;
		if (s->resource == NULL && (oldest == NULL || s->used < oldest->used))
			oldest = s;
	}
	if (n >= MAX_SESSIONS && oldest)
		free_session(oldest);
}

/* --- xdg_toplevel_session_v1 ------------------------------------------------- */

static void toplevel_session_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);
}

static void toplevel_session_rename(struct wl_client *client, struct wl_resource *resource, const char *name)
{
	struct entry *e = wl_resource_get_user_data(resource), *other;

	(void)client;
	if (e == NULL)
		return;	/* inert */
	if (!valid_utf8(name)) {
		wl_resource_post_error(resource, SESSION_ERROR_INVALID_NAME, "invalid toplevel name");
		return;
	}
	other = find_entry(e->session, name);
	if (other == e)
		return;
	if (other) {
		wl_resource_post_error(resource, SESSION_ERROR_NAME_IN_USE, "toplevel name already in use");
		return;
	}
	free(e->name);
	e->name = wstrdup(name);
	write_sessions();
}

static const struct toplevel_session_impl toplevel_session_implementation = {
	.destroy = toplevel_session_destroy,
	.rename = toplevel_session_rename,
};

/* its object gone: the window still followed by its session */
static void toplevel_session_resource_destroyed(struct wl_resource *resource)
{
	struct entry *e = wl_resource_get_user_data(resource);

	if (e)
		e->resource = NULL;
}

/* --- xdg_session_v1 ---------------------------------------------------------- */

static void session_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);	/* session_resource_destroyed: kept */
}

static void session_remove(struct wl_client *client, struct wl_resource *resource)
{
	struct session *s = wl_resource_get_user_data(resource);

	(void)client;
	if (s) {
		free_session(s);
		write_sessions();
	}
	wl_resource_destroy(resource);
}

/* add_toplevel and restore_toplevel: the window named in the session */
static void name_toplevel(struct wl_client *client, struct wl_resource *resource, uint32_t id,
			  struct wl_resource *toplevel_resource, const char *name, bool restore)
{
	struct session *s = wl_resource_get_user_data(resource);
	struct wlr_xdg_toplevel *toplevel = wlr_xdg_toplevel_from_resource(toplevel_resource);
	struct wm_view *view = toplevel ? view_from_toplevel(toplevel) : NULL;
	struct wl_resource *out;
	struct entry *e;

	out = wl_resource_create(client, &toplevel_session_interface, wl_resource_get_version(resource), id);
	if (out == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(out, &toplevel_session_implementation, NULL, toplevel_session_resource_destroyed);
	if (s == NULL || view == NULL)
		return;	/* the session inert, or the window gone: the object inert too */
	if (!valid_utf8(name)) {
		wl_resource_post_error(resource, SESSION_ERROR_INVALID_NAME, "invalid toplevel name");
		return;
	}
	if ((e = entry_of(view)) && e->session->resource && wl_resource_get_client(e->session->resource) == client) {
		wl_resource_post_error(resource, SESSION_ERROR_ALREADY_ADDED, "toplevel already added to a session");
		return;
	}
	if (restore && toplevel->base->initialized) {
		wl_resource_post_error(resource, SESSION_ERROR_ALREADY_MAPPED, "toplevel restored after its first commit");
		return;
	}
	e = find_entry(s, name);
	if (e && e->view) {
		wl_resource_post_error(resource, SESSION_ERROR_NAME_IN_USE, "toplevel name already in use");
		return;
	}
	if (e == NULL) {
		if (wl_list_length(&s->entries) >= MAX_NAMES) {
			struct entry *first = wl_container_of(s->entries.next, first, link);

			free_entry(first);	/* the one named first makes room */
		}
		e = new_entry(s, name);
	}
	entry_inert(e);	/* a former object of it, left by the program */
	if (!restore)
		e->known = false;	/* a window opened anew: what was kept under its name is not it */
	e->restoring = restore && e->known;
	e->view = view;
	e->resource = out;
	wl_resource_set_user_data(out, e);
	view->session_key = e->key;
}

static void session_add_toplevel(struct wl_client *client, struct wl_resource *resource, uint32_t id,
				 struct wl_resource *toplevel, const char *name)
{
	name_toplevel(client, resource, id, toplevel, name, false);
}

static void session_restore_toplevel(struct wl_client *client, struct wl_resource *resource, uint32_t id,
				     struct wl_resource *toplevel, const char *name)
{
	name_toplevel(client, resource, id, toplevel, name, true);
}

static void session_remove_toplevel(struct wl_client *client, struct wl_resource *resource, const char *name)
{
	struct session *s = wl_resource_get_user_data(resource);
	struct entry *e;

	(void)client;
	if (s == NULL || name == NULL || (e = find_entry(s, name)) == NULL)
		return;
	free_entry(e);
	write_sessions();
}

static const struct session_impl session_implementation = {
	.destroy = session_destroy,
	.remove = session_remove,
	.add_toplevel = session_add_toplevel,
	.restore_toplevel = session_restore_toplevel,
	.remove_toplevel = session_remove_toplevel,
};

/* destroyed, or its program gone: the session kept as it is now, for a later run */
static void session_resource_destroyed(struct wl_resource *resource)
{
	struct session *s = wl_resource_get_user_data(resource);

	if (s == NULL)
		return;
	session_inert(s);
	write_sessions();
}

/* --- xdg_session_manager_v1 -------------------------------------------------- */

static void manager_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);
}

static void manager_get_session(struct wl_client *client, struct wl_resource *resource, uint32_t id, uint32_t reason,
				const char *session_id)
{
	struct wl_resource *out;
	struct session *s = NULL;
	bool found;

	if (reason < REASON_LAUNCH || reason > REASON_SESSION_RESTORE) {
		wl_resource_post_error(resource, MANAGER_ERROR_INVALID_REASON, "invalid reason %u", reason);
		return;
	}
	if (session_id && !valid_utf8(session_id)) {
		wl_resource_post_error(resource, MANAGER_ERROR_INVALID_SESSION_ID, "invalid session identifier");
		return;
	}
	if (session_id)
		s = find_session(session_id);
	if (s && s->resource) {
		if (wl_resource_get_client(s->resource) == client) {
			wl_resource_post_error(resource, MANAGER_ERROR_IN_USE, "session already in use");
			return;
		}
		wl_resource_post_event(s->resource, SESSION_REPLACED);	/* another program takes it over */
		session_inert(s);
	}
	out = wl_resource_create(client, &session_interface, wl_resource_get_version(resource), id);
	if (out == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	found = s != NULL;
	if (s == NULL) {
		make_room();
		s = wmalloc(sizeof(*s));
		memset(s, 0, sizeof(*s));
		do {
			free(s->id);
			s->id = new_id();
		} while (find_session(s->id));
		wl_list_init(&s->entries);
		wl_list_insert(&tsm.sessions, &s->link);
	}
	s->resource = out;
	s->reason = reason;
	s->used = (long long)time(NULL);
	wl_resource_set_implementation(out, &session_implementation, s, session_resource_destroyed);
	if (found)
		wl_resource_post_event(out, SESSION_RESTORED);
	else
		wl_resource_post_event(out, SESSION_CREATED, s->id);
	write_sessions();
}

static const struct manager_impl manager_implementation = {
	.destroy = manager_destroy,
	.get_session = manager_get_session,
};

static void bind_manager(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *resource = wl_resource_create(client, &manager_interface, version, id);

	(void)data;
	if (resource == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(resource, &manager_implementation, NULL, NULL);
}

/* --- the windows ---------------------------------------------------------------- */

void toplevelsession_init(struct wm_server *server)
{
	tsm.server = server;
	wl_list_init(&tsm.sessions);
	if (!server->screenshot)
		read_sessions();
	if (wl_global_create(server->display, &manager_interface, 1, NULL, bind_manager) == NULL)
		wlr_log(WLR_ERROR, "sessions: cannot create xdg_session_manager_v1");
}

/*
 * The window's first commit: restored by its program under a name its
 * session knows, its restored event (before the first configure) and its
 * state in `state`, the workspace with it unless the program was launched
 * anew; false: a window as any other.
 */
bool toplevelsession_restore(struct wm_view *view, struct toplevel_state *state)
{
	struct entry *e = entry_of(view);

	if (e == NULL || !e->restoring)
		return false;
	e->restoring = false;
	if (e->resource)
		wl_resource_post_event(e->resource, TOPLEVEL_SESSION_RESTORED);
	memset(state, 0, sizeof(*state));
	state->box = e->box;
	state->maximized = e->maximized;
	state->with_workspace = e->session->reason != REASON_LAUNCH;
	state->workspace = e->workspace;
	state->omnipresent = e->omnipresent;
	return true;
}

/* hidden or closed: its state kept */
void toplevelsession_view_unmapped(struct wm_view *view)
{
	struct entry *e = entry_of(view);

	if (e) {
		take_state(e);
		write_sessions();
	}
}

/* let go by its client: no longer the window of its name */
void toplevelsession_view_destroyed(struct wm_view *view)
{
	struct entry *e = entry_of(view);

	if (e) {
		e->view = NULL;
		e->restoring = false;
	}
}

/* Waymaker quits: the windows' states written, nothing more as the programs go */
void toplevelsession_finish(void)
{
	write_sessions();
	tsm.finished = true;
}
