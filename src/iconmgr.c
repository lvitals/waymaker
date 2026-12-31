/*
 * iconmgr.c -- dockapps in the Dock: zwlmaker_icon_manager_v1
 *
 * The protocol: a client
 * gives a wl_surface the role of a toplevel icon; the compositor answers
 * its first commit, without a buffer, with the size of the icon
 * (configure), the client acknowledges it and then draws. Waymaker shows
 * that surface as the content of a tile of the Dock, as Window Maker shows
 * a dockapp's icon window: the tile is kept in WMState with the command
 * that started the program, started again with the session, and moves,
 * hides and leaves the Dock as every other tile (dock.c).
 *
 * The two interfaces are declared here by hand, as wayland-scanner would
 * write them, so the build needs no generator (as nested.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wlr/util/log.h>

/* --- the protocol ----------------------------------------------------------- */

static const struct wl_interface toplevel_icon_interface;

/* only its name is compared when a request carries one (wl_interface_equal) */
static const struct wl_interface xdg_toplevel_stub = { "xdg_toplevel", 1, 0, NULL, 0, NULL };

static const struct wl_interface *icon_types[] = {
	&toplevel_icon_interface,
	&xdg_toplevel_stub,
	&wl_surface_interface,
	NULL,
	NULL,
	NULL,
};

static const struct wl_message manager_requests[] = {
	{ "destroy", "", NULL },
	{ "get_toplevel_icon", "n?oo", icon_types },
};

static const struct wl_interface manager_interface = {
	"zwlmaker_icon_manager_v1", 1, 2, manager_requests, 0, NULL,
};

static const struct wl_message icon_requests[] = {
	{ "destroy", "", NULL },
	{ "ack_configure", "u", icon_types + 3 },
};

static const struct wl_message icon_events[] = {
	{ "configure", "iiu", icon_types + 3 },
};

static const struct wl_interface toplevel_icon_interface = {
	"zwlmaker_toplevel_icon_v1", 1, 2, icon_requests, 1, icon_events,
};

struct manager_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*get_toplevel_icon)(struct wl_client *client, struct wl_resource *resource, uint32_t id,
				  struct wl_resource *toplevel, struct wl_resource *surface);
};

struct icon_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*ack_configure)(struct wl_client *client, struct wl_resource *resource, uint32_t serial);
};

#define ICON_CONFIGURE 0
#define ICON_ERROR_UNCONFIGURED 1

/* --- the icons -------------------------------------------------------------- */

struct icon {
	struct wl_list link;	/* iconmgr.icons */
	struct wl_resource *resource;
	struct wl_client *client;
	struct wlr_surface *surface;
	struct wl_listener commit, surface_destroy, tree_destroy;
	struct wlr_scene_tree *tree;	/* the surface in the scene, on its tile */
	struct tile *tile;
	uint32_t serial;	/* of the configure waiting for its ack; 0: none */
	bool acked;
	int size;	/* the size last configured */
};

static struct {
	struct wm_server *server;
	struct wl_global *global;
	struct wl_list icons;
} iconmgr;

/* the content of a tile: all of it but its bevel (60 for a 64 pixel tile), as big as
 * the Workspaces Dock's own picture; 56 looked smaller than the Clip */
int iconmgr_content_size(int tile)
{
	return tile * 60 / 64;
}

/* what the icon's tile gives it, in its dock on its monitor */
static int size_wanted(const struct icon *icon)
{
	return iconmgr_content_size(dock_size_of_tile(icon->tile));
}

static void send_configure(struct icon *icon)
{
	icon->size = size_wanted(icon);
	icon->serial = wl_display_next_serial(iconmgr.server->display);
	wl_resource_post_event(icon->resource, ICON_CONFIGURE, icon->size, icon->size, icon->serial);
}

/* the tile shows the surface no more */
static void drop_tree(struct icon *icon)
{
	if (icon->tile)
		dock_dockapp_content(icon->tile, NULL);
	if (icon->tree) {
		wl_list_remove(&icon->tree_destroy.link);
		wlr_scene_node_destroy(&icon->tree->node);
		icon->tree = NULL;
	}
}

/* the client is gone or gave up its icon: the tile stays, as not running */
static void icon_end(struct icon *icon)
{
	if (icon->surface == NULL && icon->tile == NULL)
		return;
	drop_tree(icon);
	if (icon->surface) {
		wl_list_remove(&icon->commit.link);
		wl_list_remove(&icon->surface_destroy.link);
		icon->surface = NULL;
	}
	reopen_forget(icon);
	if (icon->tile) {
		dock_dockapp_detach(icon->tile);
		icon->tile = NULL;
	}
}

static void tree_destroyed(struct wl_listener *listener, void *data)
{
	struct icon *icon = wl_container_of(listener, icon, tree_destroy);

	(void)data;
	wl_list_remove(&icon->tree_destroy.link);
	icon->tree = NULL;
	if (icon->tile)
		dock_dockapp_content(icon->tile, NULL);
}

static void surface_commit(struct wl_listener *listener, void *data)
{
	struct icon *icon = wl_container_of(listener, icon, commit);

	(void)data;
	if (icon->surface->buffer == NULL) {
		/* the first commit, without a buffer: the size of the icon */
		send_configure(icon);
		return;
	}
	if (!icon->acked) {
		wl_resource_post_error(icon->resource, ICON_ERROR_UNCONFIGURED,
				       "a buffer committed before the configure sequence");
		return;
	}
	dock_mirror_redraw();	/* its copies on the other monitors (DockMonitor = Every) */
	if (icon->tree == NULL && icon->tile) {
		icon->tree = wlr_scene_subsurface_tree_create(iconmgr.server->dock, icon->surface);
		if (icon->tree == NULL)
			return;
		icon->tree_destroy.notify = tree_destroyed;
		wl_signal_add(&icon->tree->node.events.destroy, &icon->tree_destroy);
		dock_dockapp_content(icon->tile, icon->tree);
	}
}

static void surface_destroyed(struct wl_listener *listener, void *data)
{
	struct icon *icon = wl_container_of(listener, icon, surface_destroy);

	(void)data;
	icon_end(icon);
}

static void icon_resource_destroyed(struct wl_resource *resource)
{
	struct icon *icon = wl_resource_get_user_data(resource);

	icon_end(icon);
	wl_list_remove(&icon->link);
	free(icon);
}

static void icon_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);
}

static void icon_ack_configure(struct wl_client *client, struct wl_resource *resource, uint32_t serial)
{
	struct icon *icon = wl_resource_get_user_data(resource);

	(void)client;
	if (serial == icon->serial) {
		icon->acked = true;
		icon->serial = 0;
	}
}

static const struct icon_impl icon_implementation = {
	.destroy = icon_destroy,
	.ack_configure = icon_ack_configure,
};

/* --- who the client is: the program and the command that started it -------- */

/* "a b" for an argument with blanks or quotes, so sh -c gets it back */
static void append_arg(char *out, size_t size, const char *arg)
{
	size_t n = strlen(out);
	bool quote = *arg == 0 || strpbrk(arg, " \t\"'\\$`") != NULL;
	const char *p;

	if (n && n + 1 < size)
		out[n++] = ' ';
	if (quote && n + 1 < size)
		out[n++] = '\'';
	for (p = arg; *p && n + 5 < size; p++) {
		if (*p == '\'') {
			memcpy(out + n, "'\\''", 4);
			n += 4;
		} else {
			out[n++] = *p;
		}
	}
	if (quote && n + 1 < size)
		out[n++] = '\'';
	out[n < size ? n : size - 1] = 0;
}

/*
 * The command line of a process: /proc/PID/cmdline where there is one
 * (Linux), else what POSIX ps(1) tells.
 */
static bool command_of(pid_t pid, char *out, size_t size)
{
	char path[64], buf[4096];
	FILE *fp;
	size_t n, i;

	out[0] = 0;
	snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
	fp = fopen(path, "r");
	if (fp) {
		n = fread(buf, 1, sizeof(buf) - 1, fp);
		fclose(fp);
		buf[n] = 0;
		for (i = 0; i < n; i += strlen(buf + i) + 1)
			append_arg(out, size, buf + i);
		if (out[0])
			return true;
	}
	snprintf(path, sizeof(path), "ps -o args= -p %ld", (long)pid);
	fp = popen(path, "r");
	if (fp == NULL)
		return false;
	if (fgets(out, (int)size, fp) == NULL)
		out[0] = 0;
	pclose(fp);
	n = strlen(out);
	while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
		out[--n] = 0;
	return out[0] != 0;
}

/* the program of a command: its first word without the directory */
static void program_of(const char *command, char *out, size_t size)
{
	const char *start = command, *end, *p;
	bool quoted = *start == '\'';

	if (quoted)
		start++;
	for (end = start; *end && (quoted ? *end != '\'' : *end != ' '); end++)
		;
	for (p = start; p < end; p++)
		if (*p == '/')
			start = p + 1;
	snprintf(out, size, "%.*s", (int)(end - start), start);
}

/* --- the manager ------------------------------------------------------------ */

static void manager_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);
}

static void get_toplevel_icon(struct wl_client *client, struct wl_resource *resource, uint32_t id,
			      struct wl_resource *toplevel, struct wl_resource *surface_resource)
{
	struct icon *icon = calloc(1, sizeof(*icon));
	char command[1024], name[256];
	pid_t pid = 0;

	(void)toplevel;	/* the icon of a window or a dockapp alone: both a tile */
	if (icon == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	icon->resource = wl_resource_create(client, &toplevel_icon_interface, wl_resource_get_version(resource), id);
	if (icon->resource == NULL) {
		free(icon);
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(icon->resource, &icon_implementation, icon, icon_resource_destroyed);
	wl_list_insert(&iconmgr.icons, &icon->link);
	icon->client = client;
	icon->surface = wlr_surface_from_resource(surface_resource);
	icon->commit.notify = surface_commit;
	wl_signal_add(&icon->surface->events.commit, &icon->commit);
	icon->surface_destroy.notify = surface_destroyed;
	wl_signal_add(&icon->surface->events.destroy, &icon->surface_destroy);

	wl_client_get_credentials(client, &pid, NULL, NULL);
	if (pid <= 0 || !command_of(pid, command, sizeof(command)))
		snprintf(command, sizeof(command), "dockapp");
	program_of(command, name, sizeof(name));
	icon->tile = dock_dockapp_attach(name, command, icon);
	reopen_watch(icon, icon->tile, pid);
	wlr_log(WLR_INFO, "dockapp %s (pid %ld) in the Dock", name, (long)pid);
}

static const struct manager_impl manager_implementation = {
	.destroy = manager_destroy,
	.get_toplevel_icon = get_toplevel_icon,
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

void iconmgr_init(struct wm_server *server)
{
	iconmgr.server = server;
	wl_list_init(&iconmgr.icons);
	iconmgr.global = wl_global_create(server->display, &manager_interface, 1, NULL, bind_manager);
	if (iconmgr.global == NULL)
		wlr_log(WLR_ERROR, "iconmgr: cannot create zwlmaker_icon_manager_v1");
}

/* the tile was freed under the icon (dock.c) */
void iconmgr_forget_tile(struct icon *icon)
{
	drop_tree(icon);
	icon->tile = NULL;
}

/* Close in the tile's menu: the program goes, as Window Maker kills a dockapp */
void iconmgr_close(struct icon *icon)
{
	wl_client_destroy(icon->client);
}

/* the tiles may have another size (another monitor, another dock): each dockapp whose does is told */
void iconmgr_resize_all(void)
{
	struct icon *icon;

	if (iconmgr.icons.next == NULL)
		return;	/* the docks laid out at start, before iconmgr_init: no dockapp yet */
	wl_list_for_each(icon, &iconmgr.icons, link)
		if (icon->surface && icon->size > 0 && icon->size != size_wanted(icon))	/* (0: not told any yet) */
			send_configure(icon);
}

/* --- zwaymaker_dockapp_pointer_v1: where the pointer is, for the dockapps ---- */

/*
 * Waymaker's own small protocol (protocols/waymaker-dockapp-pointer-v1.xml):
 * a dockapp that follows the pointer (wayeyes) asks for it on its icon's
 * surface and is told the position of the pointer relative to that surface
 * wherever it is, as X tells every client with XQueryPointer. Only the
 * surfaces shown on a tile of the Dock or the Clip are told, so no window
 * learns where the pointer goes.
 */

static const struct wl_interface dockapp_pointer_interface;

static const struct wl_interface *dockapp_pointer_types[] = {
	&dockapp_pointer_interface,
	&wl_surface_interface,
	NULL,
	NULL,
};

static const struct wl_message pointer_manager_requests[] = {
	{ "destroy", "", NULL },
	{ "get_pointer", "no", dockapp_pointer_types },
};

static const struct wl_interface pointer_manager_interface = {
	"zwaymaker_dockapp_pointer_manager_v1", 1, 2, pointer_manager_requests, 0, NULL,
};

static const struct wl_message dockapp_pointer_requests[] = {
	{ "destroy", "", NULL },
};

static const struct wl_message dockapp_pointer_events[] = {
	{ "motion", "ff", dockapp_pointer_types + 2 },
};

static const struct wl_interface dockapp_pointer_interface = {
	"zwaymaker_dockapp_pointer_v1", 1, 1, dockapp_pointer_requests, 1, dockapp_pointer_events,
};

struct pointer_manager_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
	void (*get_pointer)(struct wl_client *client, struct wl_resource *resource, uint32_t id,
			    struct wl_resource *surface);
};

struct dockapp_pointer_impl {
	void (*destroy)(struct wl_client *client, struct wl_resource *resource);
};

#define DOCKAPP_POINTER_MOTION 0

struct tracker {
	struct wl_list link;	/* trackers */
	struct wl_resource *resource;
	struct wlr_surface *surface;	/* NULL once it is gone */
	struct wl_listener surface_destroy;
	double x, y;	/* what it was told last */
	bool told;
};

static struct wl_list trackers;

static void tracker_surface_destroyed(struct wl_listener *listener, void *data)
{
	struct tracker *t = wl_container_of(listener, t, surface_destroy);

	(void)data;
	wl_list_remove(&t->surface_destroy.link);
	t->surface = NULL;
}

static void tracker_resource_destroyed(struct wl_resource *resource)
{
	struct tracker *t = wl_resource_get_user_data(resource);

	if (t->surface)
		wl_list_remove(&t->surface_destroy.link);
	wl_list_remove(&t->link);
	free(t);
}

static void tracker_destroy(struct wl_client *client, struct wl_resource *resource)
{
	(void)client;
	wl_resource_destroy(resource);
}

static const struct dockapp_pointer_impl tracker_implementation = {
	.destroy = tracker_destroy,
};

static void get_pointer(struct wl_client *client, struct wl_resource *resource, uint32_t id,
			struct wl_resource *surface)
{
	struct tracker *t = calloc(1, sizeof(*t));

	if (t == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	t->resource = wl_resource_create(client, &dockapp_pointer_interface, wl_resource_get_version(resource), id);
	if (t->resource == NULL) {
		free(t);
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(t->resource, &tracker_implementation, t, tracker_resource_destroyed);
	t->surface = wlr_surface_from_resource(surface);
	t->surface_destroy.notify = tracker_surface_destroyed;
	wl_signal_add(&t->surface->events.destroy, &t->surface_destroy);
	wl_list_insert(&trackers, &t->link);
}

static const struct pointer_manager_impl pointer_manager_implementation = {
	.destroy = manager_destroy,
	.get_pointer = get_pointer,
};

static void bind_pointer_manager(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *resource = wl_resource_create(client, &pointer_manager_interface, version, id);

	(void)data;
	if (resource == NULL) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(resource, &pointer_manager_implementation, NULL, NULL);
}

void iconmgr_pointer_init(struct wm_server *server)
{
	wl_list_init(&trackers);
	if (wl_global_create(server->display, &pointer_manager_interface, 1, NULL, bind_pointer_manager) == NULL)
		wlr_log(WLR_ERROR, "iconmgr: cannot create zwaymaker_dockapp_pointer_manager_v1");
}

/* the dockapps on a visible tile that asked are told where the pointer is */
static void pointer_tell(double lx, double ly)
{
	struct tracker *t;

	wl_list_for_each(t, &trackers, link) {
		struct icon *icon;
		int x, y;

		if (t->surface == NULL)
			continue;
		wl_list_for_each(icon, &iconmgr.icons, link) {
			if (icon->surface != t->surface || icon->tile == NULL || icon->tree == NULL)
				continue;
			if (!wlr_scene_node_coords(&icon->tree->node, &x, &y))
				break;	/* a hidden Dock: nothing to see */
			if (t->told && t->x == lx - x && t->y == ly - y)
				break;
			t->x = lx - x;
			t->y = ly - y;
			t->told = true;
			wl_resource_post_event(t->resource, DOCKAPP_POINTER_MOTION, wl_fixed_from_double(t->x),
					       wl_fixed_from_double(t->y));
			break;
		}
	}
}

/*
 * A mouse reports up to a thousand times a second, the screen shows some
 * sixty pictures: the dockapps are told at most once a frame of the
 * fastest monitor, the last place the pointer went, so they do not wake
 * and draw for pictures nobody sees.
 */
static struct wl_event_source *pointerTimer;
static bool pointerTiming;	/* told less than a frame ago: the next moves wait for the timer */
static bool pointerWaiting;	/* moved since the dockapps were last told */
static double pointerX, pointerY;

static int frame_interval_ms(void)
{
	struct wm_output *o;
	int mhz = 0;

	wl_list_for_each(o, &iconmgr.server->outputs, link)
		if (o->wlr_output->enabled && o->wlr_output->refresh > mhz)
			mhz = o->wlr_output->refresh;
	return mhz > 0 ? (1000000 + mhz - 1) / mhz : 16;
}

static int pointer_timer(void *data)
{
	(void)data;
	if (!pointerWaiting) {
		pointerTiming = false;
		return 0;
	}
	pointerWaiting = false;
	pointer_tell(pointerX, pointerY);
	wl_event_source_timer_update(pointerTimer, frame_interval_ms());
	return 0;
}

/* the pointer moved to lx, ly: the first move told at once, the next ones with the frames */
void iconmgr_pointer(double lx, double ly)
{
	if (trackers.next == NULL || wl_list_empty(&trackers))
		return;
	pointerX = lx;
	pointerY = ly;
	if (pointerTiming) {
		pointerWaiting = true;
		return;
	}
	pointer_tell(lx, ly);
	if (pointerTimer == NULL)
		pointerTimer = wl_event_loop_add_timer(wl_display_get_event_loop(iconmgr.server->display),
						       pointer_timer, NULL);
	if (pointerTimer && wl_event_source_timer_update(pointerTimer, frame_interval_ms()) == 0)
		pointerTiming = true;
}

/* the window is the dockapp's own (waycalendar's month): the same client */
bool iconmgr_owns(struct icon *icon, struct wlr_surface *surface)
{
	return icon && surface && surface->resource &&
	       wl_resource_get_client(surface->resource) == icon->client;
}
