/*
 * nested.c -- the desktop around a nested Waymaker
 *
 * Nested in GNOME or KDE, the keys of their shell (Alt+Tab, Super, Alt+F4,
 * ...) would never reach Waymaker: the host compositor takes them first.
 * Like virtual machines and remote desktops, Waymaker asks the host to let
 * them through while its window has the keyboard
 * (zwp_keyboard_shortcuts_inhibit_manager_v1); GNOME asks the user once.
 *
 * The two interfaces of the protocol are declared here by hand, as
 * wayland-scanner would write them, so the build needs no generator.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <string.h>
#include <wayland-client.h>
#include <wlr/backend/multi.h>
#include <wlr/backend/wayland.h>
#include <wlr/util/log.h>

#define MAX_SURFACES 16

/* --- keyboard-shortcuts-inhibit-unstable-v1, client side --- */

static const struct wl_interface inhibitor_interface;

static const struct wl_interface *inhibit_types[] = {
	&inhibitor_interface,
	&wl_surface_interface,
	&wl_seat_interface,
};

static const struct wl_message manager_requests[] = {
	{ "destroy", "", NULL },
	{ "inhibit_shortcuts", "noo", inhibit_types },
};

static const struct wl_interface manager_interface = {
	"zwp_keyboard_shortcuts_inhibit_manager_v1", 1, 2, manager_requests, 0, NULL,
};

static const struct wl_message inhibitor_requests[] = {
	{ "destroy", "", NULL },
};

static const struct wl_message inhibitor_events[] = {
	{ "active", "", NULL },
	{ "inactive", "", NULL },
};

static const struct wl_interface inhibitor_interface = {
	"zwp_keyboard_shortcuts_inhibitor_v1", 1, 1, inhibitor_requests, 2, inhibitor_events,
};

/* --- the host ------------------------------------------------------------- */

static struct {
	struct wlr_backend *wl;	/* the wayland backend inside the multi backend */
	struct wl_registry *registry;
	struct wl_proxy *manager;
	struct wl_seat *seat;
	struct wl_surface *surfaces[MAX_SURFACES];
	bool inhibited[MAX_SURFACES];
	int count;
} host;

static void inhibit_all(void)
{
	int i;

	if (host.manager == NULL || host.seat == NULL)
		return;
	for (i = 0; i < host.count; i++) {
		if (host.inhibited[i])
			continue;
		wl_proxy_marshal_flags(host.manager, 1, &inhibitor_interface, wl_proxy_get_version(host.manager), 0,
				       NULL, host.surfaces[i], host.seat);
		host.inhibited[i] = true;
	}
	wl_display_flush(wlr_wl_backend_get_remote_display(host.wl));
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *iface,
			    uint32_t version)
{
	(void)data;
	(void)version;
	if (strcmp(iface, manager_interface.name) == 0 && host.manager == NULL) {
		host.manager = wl_registry_bind(registry, name, &manager_interface, 1);
		wlr_log(WLR_INFO, "nested: asking the host to pass its shortcuts (Alt+Tab...) to Waymaker");
	} else if (strcmp(iface, "wl_seat") == 0 && host.seat == NULL) {
		host.seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
	}
	inhibit_all();
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static void find_wl(struct wlr_backend *backend, void *data)
{
	(void)data;
	if (wlr_backend_is_wl(backend))
		host.wl = backend;
}

void nested_init(struct wm_server *server)
{
	struct wl_display *remote;

	if (wlr_backend_is_multi(server->backend))
		wlr_multi_for_each_backend(server->backend, find_wl, NULL);
	else if (wlr_backend_is_wl(server->backend))
		host.wl = server->backend;
	if (host.wl == NULL)
		return;	/* on a TTY, or nested in a session without Wayland */
	remote = wlr_wl_backend_get_remote_display(host.wl);
	host.registry = wl_display_get_registry(remote);
	wl_registry_add_listener(host.registry, &registry_listener, NULL);
	wl_display_flush(remote);
}

/* a new nested window: its surface on the host */
void nested_add_output(struct wlr_output *output)
{
	if (!wlr_output_is_wl(output) || host.count >= MAX_SURFACES)
		return;
	wlr_wl_output_set_title(output, "Waymaker");
	wlr_wl_output_set_app_id(output, "waymaker");
	host.surfaces[host.count++] = wlr_wl_output_get_surface(output);
	if (host.wl)
		inhibit_all();
}
