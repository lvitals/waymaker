/*
 * output.c -- outputs
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
/* it declares again the typedef of xf86drmMode.h: allowed from C11, a warning of clang in C99 */
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wtypedef-redefinition"
#endif
#include <wlr/backend/drm.h>
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#include <wlr/backend/multi.h>

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/box.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/util/log.h>

#include <WINGs/WUtil.h>

/*
 * A part of an output (its pixels, from its top left corner) as PNG;
 * the whole of it when crop is NULL.
 */
static bool save_part(const void *pixels, int width, int height, size_t stride, uint32_t format,
		      const struct wlr_box *crop, const char *path)
{
	struct wlr_box all = { 0, 0, width, height }, c;

	if (crop == NULL || !wlr_box_intersection(&c, crop, &all))
		c = all;
	return frame_save_png((const unsigned char *)pixels + (size_t)c.y * stride + (size_t)c.x * 4, c.width,
			      c.height, stride, format, path);
}

static bool capture_output(struct wm_server *server, struct wm_output *output, const struct wlr_box *crop,
			   const char *path);

/* the first output rendered once more into a buffer we can read, as PNG */
bool output_save_screenshot(struct wm_server *server, const char *path)
{
	struct wm_output *output;

	if (wl_list_empty(&server->outputs))
		return false;
	output = wl_container_of(server->outputs.prev, output, link);	/* the first one added */
	return capture_output(server, output, NULL, path);
}

/*
 * A box of the layout as PNG (Window Maker's ScreenCaptureKey,
 * WindowCaptureKey, PartialCaptureKey): the output with its middle, the
 * box cut to that output, in its pixels (HiDPI: scaled).
 */
bool output_capture(struct wm_server *server, const struct wlr_box *box, const char *path)
{
	struct wlr_output *wo = wlr_output_layout_output_at(server->output_layout, box->x + box->width / 2.0,
							    box->y + box->height / 2.0);
	struct wm_output *output;
	struct wlr_box ob, crop;
	float scale;

	if (wo == NULL)
		return false;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output != wo)
			continue;
		wlr_output_layout_get_box(server->output_layout, wo, &ob);
		scale = wo->scale > 0 ? wo->scale : 1;
		crop.x = (int)((box->x - ob.x) * scale);
		crop.y = (int)((box->y - ob.y) * scale);
		crop.width = (int)(box->width * scale + 0.5f);
		crop.height = (int)(box->height * scale + 0.5f);
		return capture_output(server, output, &crop, path);
	}
	return false;
}

static bool capture_output(struct wm_server *server, struct wm_output *output, const struct wlr_box *crop,
			   const char *path)
{
	struct wlr_scene_output *scene_output;
	struct wlr_output_state state;
	void *pixels;
	uint32_t format;
	size_t stride;
	bool ok = false;

	scene_output = wlr_scene_get_scene_output(server->scene, output->wlr_output);
	if (scene_output == NULL)
		return false;
	wlr_output_state_init(&state);
	if (wlr_scene_output_build_state(scene_output, &state, NULL) && state.buffer &&
	    wlr_buffer_begin_data_ptr_access(state.buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &pixels, &format,
					     &stride)) {
		ok = save_part(pixels, state.buffer->width, state.buffer->height, stride, format, crop, path);
		wlr_buffer_end_data_ptr_access(state.buffer);
	} else if (state.buffer) {
		/* a GPU buffer: through a texture of the renderer */
		struct wlr_texture *texture = wlr_texture_from_buffer(server->renderer, state.buffer);
		int w = state.buffer->width, h = state.buffer->height;
		void *data = texture ? malloc((size_t)w * (size_t)h * 4) : NULL;

		if (data) {
			struct wlr_texture_read_pixels_options opts = { .data = data, .format = DRM_FORMAT_ARGB8888,
				.stride = (uint32_t)w * 4 };

			if (wlr_texture_read_pixels(texture, &opts))
				ok = save_part(data, w, h, (size_t)w * 4, DRM_FORMAT_ARGB8888, crop, path);
			free(data);
		}
		if (texture)
			wlr_texture_destroy(texture);
		if (!ok)
			wlr_log(WLR_ERROR, "screenshot: the output buffer cannot be read");
	}
	wlr_output_state_finish(&state);
	return ok;
}

/* each picture the monitor takes: the one drawn by the renderer kept, to be sent again */
static void output_commit(struct wl_listener *listener, void *data)
{
	struct wm_output *output = wl_container_of(listener, output, commit);
	struct wlr_output_event_commit *event = data;
	struct wlr_buffer *buffer = event->state->buffer;

	if (!(event->state->committed & WLR_OUTPUT_STATE_BUFFER))
		return;
	/* a client's buffer put on the screen as it is (fullscreen) is not ours to keep */
	if (buffer && output->wlr_output->swapchain && wlr_swapchain_has_buffer(output->wlr_output->swapchain, buffer))
		buffer = wlr_buffer_lock(buffer);
	else
		buffer = NULL;
	wlr_buffer_unlock(output->shown);
	output->shown = buffer;
}

/*
 * A frame with nothing changed in the scene: only the cursor moved (its
 * plane takes the new place with the next picture) or a client asked for
 * a frame without drawing. The picture on the screen goes again as it is,
 * instead of a whole pass of the renderer for the same pixels, the
 * pointer moving up to a frame of every monitor.
 */
static bool output_commit_unchanged(struct wm_output *output, struct wlr_scene_output *scene_output)
{
	struct wlr_output *wo = output->wlr_output;
	struct wlr_output_state state;
	pixman_region32_t none;
	bool ok;

	if (output->shown == NULL || !wlr_scene_output_needs_frame(scene_output) ||
	    !pixman_region32_empty(&scene_output->damage_ring.current) ||
	    wo->swapchain == NULL || !wlr_swapchain_has_buffer(wo->swapchain, output->shown) ||
	    output->shown->width != wo->width || output->shown->height != wo->height)
		return false;
	wlr_output_state_init(&state);
	wlr_output_state_set_buffer(&state, output->shown);
	/* no damage: what the scene still has to draw stays to be drawn */
	pixman_region32_init(&none);
	wlr_output_state_set_damage(&state, &none);
	pixman_region32_fini(&none);
	ok = wlr_output_commit_state(wo, &state);
	wlr_output_state_finish(&state);
	return ok;
}

static void output_frame(struct wl_listener *listener, void *data)
{
	struct wm_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(output->server->scene, output->wlr_output);
	struct timespec now;

	(void)data;
	hiders_scene_changed();	/* a window over a dock's place, or gone from it */
	dock_mirror_sync();	/* the copies of the Dock on the other monitors (DockMonitor = Every) */
	xwayland_sync(output->server);	/* X windows where their frames went */
	if (!output_commit_unchanged(output, scene_output))
		wlr_scene_output_commit(scene_output, NULL);
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
	if (output->server->screenshot) {
		struct wm_server *server = output->server;
		long ms = (now.tv_sec - server->started.tv_sec) * 1000 + (now.tv_nsec - server->started.tv_nsec) / 1000000;

		if (ms < server->screenshot_delay) {
			wlr_output_schedule_frame(output->wlr_output);	/* keep drawing until then */
			return;
		}
		if (output_save_screenshot(server, server->screenshot))
			wlr_log(WLR_INFO, "screenshot: %s", server->screenshot);
		wl_display_terminate(server->display);
	}
}

static void update_background(struct wm_server *server);
static void displays_write_state(struct wm_server *server);
static void apply_config(struct wm_server *server);
static void outputs_changed(struct wm_server *server);
static WMPropList *cfg_get(WMPropList *dict, const char *key);
static const char *cfg_string(WMPropList *dict, const char *key);
static struct wlr_output_mode *find_mode(struct wlr_output *w, const char *text);
static bool holding;	/* at the start: the monitors not on yet (output_startup_done) */
static bool coming;	/* turn_on_unset: the monitors about to come on count as on, where planned */

/* a monitor about to come on, the Dock and the Clip placed for it: its place and size then */
bool output_coming(struct wm_output *o, struct wlr_box *box)
{
	if (!coming || !o->unset || wlr_box_empty(&o->planned))
		return false;
	if (box)
		*box = o->planned;
	return true;
}

static void order_globals(struct wm_server *server);
static struct wm_output *last_primary;	/* the primary monitor when the Displays were applied */

/*
 * The lid closed (lid.c): the laptop's panel off. With another monitor on
 * it leaves the layout as when unplugged, its windows going to the others;
 * alone it stays in it, dark (the computer is usually suspending then),
 * the windows where they were when the lid opens.
 */
static bool lid_closed;


/* the nested backends resize their window this way */
static void output_request_state(struct wl_listener *listener, void *data)
{
	struct wm_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;

	wlr_output_commit_state(output->wlr_output, event->state);
	/* the nested window resized: the background, the dock, the menus follow */
	update_background(output->server);
	embed_output_changed();
	dock_output_changed(output->server);
	clip_output_changed(output->server);
	layer_output_changed(output->server);
	displays_write_state(output->server);
}

/* monitors there are, none of them in the layout: all turned off by Displays */
static bool none_placed(struct wm_server *server)
{
	struct wm_output *o;

	wl_list_for_each(o, &server->outputs, link)
		if (wlr_output_layout_get(server->output_layout, o->wlr_output))
			return false;
	return !wl_list_empty(&server->outputs);
}

static void output_destroy(struct wl_listener *listener, void *data)
{
	struct wm_output *output = wl_container_of(listener, output, destroy);

	(void)data;
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->commit.link);
	wlr_buffer_unlock(output->shown);
	output->shown = NULL;
	wl_list_remove(&output->link);
	if (last_primary == output)
		last_primary = NULL;
	/*
	 * The backend gone first (the session ended at logout, the host of a
	 * nested one closed): its outputs go after it, nothing to lay out or
	 * ask the DRM about any more, Waymaker is quitting. Otherwise, the lid
	 * closed and the other monitor unplugged: the panel back in the layout,
	 * dark; the last one used unplugged: one that Displays turns off comes on
	 */
	if (output->server->backend &&
	    ((lid_closed && !output_is_panel(output->wlr_output)) || none_placed(output->server)))
		apply_config(output->server);
	layer_output_changed(output->server);
	if (output->server->backend)
		displays_write_state(output->server);
	order_globals(output->server);
	notify_output_removed(output->wlr_output);
	/*
	 * Nested, its window closed by the desktop around it (its last output
	 * gone): Waymaker quits as on Ctrl+C, and the programs in it with it,
	 * instead of running on with nothing on the screen. On a TTY a monitor
	 * unplugged is not the end.
	 */
	if (output->server->nested && wl_list_empty(&output->server->outputs)) {
		wlr_log(WLR_INFO, "nested: the window was closed, quitting");
		wl_display_terminate(output->server->display);
	}
	free(output);
}

/* the background covers the union of the outputs */
static void update_background(struct wm_server *server)
{
	struct wlr_box box;

	wlr_output_layout_get_box(server->output_layout, NULL, &box);
	wlr_scene_node_set_position(&server->background->node, box.x, box.y);
	wlr_scene_rect_set_size(server->background, box.width, box.height);
	background_apply(server);	/* WorkspaceBack at the new size */
}

/*
 * A laptop's own panel (eDP, LVDS, DSI) lists only its native mode; smaller
 * ones are offered as GNOME offers them: the native timings with a smaller
 * picture, which the GPU scales up to the panel (its panel fitter). Same
 * refresh rate; a mode the driver refuses is not applied (output.c logs it,
 * WPrefs puts the old one back).
 */
/* a laptop's own panel: the one its lid covers */
bool output_is_panel(struct wlr_output *w)
{
	return wlr_output_is_drm(w) && (strncmp(w->name, "eDP", 3) == 0 || strncmp(w->name, "LVDS", 4) == 0 ||
					strncmp(w->name, "DSI", 3) == 0);
}

static void add_panel_modes(struct wlr_output *w)
{
	static const int common[][2] = {
		{ 3840, 2400 }, { 3840, 2160 }, { 3200, 1800 }, { 2880, 1800 }, { 2560, 1600 }, { 2560, 1440 },
		{ 2048, 1536 }, { 1920, 1200 }, { 1920, 1080 }, { 1680, 1050 }, { 1600, 1200 }, { 1600, 900 },
		{ 1440, 900 }, { 1400, 1050 }, { 1366, 768 }, { 1280, 1024 }, { 1280, 800 }, { 1280, 720 },
		{ 1024, 768 }, { 800, 600 },
	};
	struct wlr_output_mode *native, *m;
	const drmModeModeInfo *info;
	size_t i;

	if (!output_is_panel(w))
		return;
	native = wlr_output_preferred_mode(w);
	if (native == NULL || (info = wlr_drm_mode_get_info(native)) == NULL)
		return;
	for (i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
		drmModeModeInfo mode = *info;
		bool known = false;

		if (common[i][0] > native->width || common[i][1] > native->height ||
		    (common[i][0] == native->width && common[i][1] == native->height))
			continue;
		wl_list_for_each(m, &w->modes, link)
			if (m->width == common[i][0] && m->height == common[i][1])
				known = true;
		if (known)
			continue;
		mode.hdisplay = (uint16_t)common[i][0];
		mode.vdisplay = (uint16_t)common[i][1];
		mode.type = DRM_MODE_TYPE_USERDEF;
		snprintf(mode.name, sizeof(mode.name), "%dx%d", common[i][0], common[i][1]);
		if (wlr_drm_connector_add_mode(w, &mode) == NULL)
			wlr_log(WLR_DEBUG, "output %s: mode %s not added", w->name, mode.name);
	}
}

static void server_new_output(struct wl_listener *listener, void *data)
{
	struct wm_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;
	struct wlr_output_state state;
	struct wlr_output_mode *mode;
	struct wm_output *output;
	struct wlr_output_layout_output *l_output;
	struct wlr_scene_output *scene_output;
	bool on = false;

	wlr_output_init_render(wlr_output, server->allocator, server->renderer);
	add_panel_modes(wlr_output);
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	mode = wlr_output_preferred_mode(wlr_output);
	if (mode)
		wlr_output_state_set_mode(&state, mode);
	else if (server->output_width > 0 && server->output_height > 0)
		/* a nested window: the size asked with --size (the wayland backend takes no
		 * refresh rate; clients time their frames with presentation-time) */
		wlr_output_state_set_custom_mode(&state, server->output_width, server->output_height, 0);
	/* at the start: on once the background is made (output_startup_done), never a screen without it */
	if (!holding)
		on = wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);

	output = calloc(1, sizeof(*output));
	if (output == NULL)
		return;
	/* held at the start, or on a terminal not shown yet: on later, its first frame with its background */
	output->unset = holding || (!on && server->session && !server->session->active);
	output->wlr_output = wlr_output;
	output->server = server;
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	output->commit.notify = output_commit;
	wl_signal_add(&wlr_output->events.commit, &output->commit);
	wl_list_insert(&server->outputs, &output->link);

	l_output = wlr_output_layout_add_auto(server->output_layout, wlr_output);
	scene_output = wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
	if (!holding)
		update_background(server);	/* (held: once, when all are known) */
	embed_output_changed();
	dock_output_changed(server);
	clip_output_changed(server);
	layer_output_changed(server);
	nested_add_output(wlr_output);
	apply_config(server);	/* as the preferences place it */
	notify_output_added(wlr_output);
	wlr_log(WLR_INFO, "output %s: %dx%d", wlr_output->name, wlr_output->width, wlr_output->height);
}

/*
 * The mode a monitor shows now (the login screen's, the console's): one
 * of its modes with these very timings and picture aspect. Taken again
 * when it is the size and rate asked, the kernel keeps the signal as it is
 * (a fastset): a monitor behind HDMI does not go dark for a second to
 * catch a signal that only looks the same (several 1920x1080 at 60 Hz).
 */
static struct wlr_output_mode *screen_mode(struct wlr_output *w)
{
	struct wlr_output_mode *m, *found = NULL;
	drmModeConnector *conn = NULL;
	drmModeEncoder *enc = NULL;
	drmModeCrtc *crtc = NULL;
	int fd;

	if (!wlr_output_is_drm(w) || (fd = wlr_drm_backend_get_non_master_fd(w->backend)) < 0)
		return NULL;
	drmSetClientCap(fd, DRM_CLIENT_CAP_ASPECT_RATIO, 1);	/* the aspect in the flags, as wlroots reads them */
	conn = drmModeGetConnector(fd, wlr_drm_connector_get_id(w));
	if (conn && conn->encoder_id)
		enc = drmModeGetEncoder(fd, conn->encoder_id);
	if (enc && enc->crtc_id)
		crtc = drmModeGetCrtc(fd, enc->crtc_id);
	if (crtc && crtc->mode_valid) {
		/*
		 * The very timings and flags first; then the timings alone (a
		 * driver that does not tell the picture aspect): any GPU, any
		 * monitor, nothing of one maker's
		 */
		int pass;

		for (pass = 0; pass < 2 && found == NULL; pass++)
			wl_list_for_each(m, &w->modes, link) {
				const drmModeModeInfo *a = wlr_drm_mode_get_info(m), *b = &crtc->mode;
				uint32_t mask = pass == 0 ? ~0u : ~(uint32_t)DRM_MODE_FLAG_PIC_AR_MASK;

				if (a && a->clock == b->clock && a->hdisplay == b->hdisplay &&
				    a->hsync_start == b->hsync_start && a->hsync_end == b->hsync_end && a->htotal == b->htotal &&
				    a->vdisplay == b->vdisplay && a->vsync_start == b->vsync_start &&
				    a->vsync_end == b->vsync_end && a->vtotal == b->vtotal && (a->flags & mask) == (b->flags & mask)) {
					found = m;
					break;
				}
			}
	}
	if (crtc)
		drmModeFreeCrtc(crtc);
	if (enc)
		drmModeFreeEncoder(enc);
	if (conn)
		drmModeFreeConnector(conn);
	close(fd);
	return found;
}

/* the same size and rate (the mode list may hold several of them) */
static bool same_mode(const struct wlr_output_mode *a, const struct wlr_output_mode *b)
{
	return a && b && a->width == b->width && a->height == b->height && a->refresh == b->refresh;
}

/*
 * The monitors not on yet (Waymaker started on a terminal not shown yet,
 * as after the login screen): where and how large each will be, as
 * Displays places it (else after the others) in the mode it gives (else
 * the preferred one), its scale. One Displays turns off stays empty.
 */
void output_plan(struct wm_server *server)
{
	WMPropList *all = defaults_get("Displays");
	struct wm_output *o;
	int right = 0, pass;

	/* the right edge of what is placed: the ones on, then the ones Displays places */
	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_box box;

		if (o->unset)
			continue;
		wlr_output_layout_get_box(server->output_layout, o->wlr_output, &box);
		if (box.width > 0 && box.x + box.width > right)
			right = box.x + box.width;
	}
	for (pass = 0; pass < 2; pass++)
		wl_list_for_each_reverse(o, &server->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			WMPropList *cfg;
			const char *e, *x, *y, *scale;
			struct wlr_output_mode *mode;
			char id[256];
			float sc = 1;

			if (!o->unset)
				continue;
			output_id(w, id, sizeof(id));
			cfg = cfg_get(all, id);
			x = cfg_string(cfg, "X");
			y = cfg_string(cfg, "Y");
			if ((pass == 0) != (x && y))
				continue;	/* the ones placed first, the others after them */
			memset(&o->planned, 0, sizeof(o->planned));
			o->planned_mode = NULL;
			o->planned_scale = 1;
			o->planned_kept = false;
			e = cfg_string(cfg, "Enabled");
			if (e && strcasecmp(e, "NO") == 0)
				continue;
			mode = find_mode(w, cfg_string(cfg, "Mode"));
			if (mode == NULL)
				mode = wlr_output_preferred_mode(w);
			if (mode == NULL && (server->output_width <= 0 || server->output_height <= 0))
				continue;
			if (mode) {
				/* the one on the screen when it is this one: no new signal */
				struct wlr_output_mode *now = screen_mode(w);

				if (same_mode(now, mode))
					mode = now;
				o->planned_kept = now != NULL && now == mode;
				wlr_log(WLR_INFO, "output %s: %dx%d@%d, %s", w->name, mode->width, mode->height, mode->refresh,
					now == mode ? "the mode on the screen kept (no new signal)"
					: now ? "another mode than the one on the screen (a new signal)"
					: "no mode known on the screen");
			}
			scale = cfg_string(cfg, "Scale");
			if (scale && atof(scale) >= 0.5 && atof(scale) <= 4)
				sc = (float)atof(scale);
			o->planned_mode = mode;
			o->planned_scale = sc;
			/* no modes (off screen): the size of --size */
			o->planned.width = (int)((mode ? mode->width : server->output_width) / sc + 0.5);
			o->planned.height = (int)((mode ? mode->height : server->output_height) / sc + 0.5);
			o->planned.x = pass == 0 ? atoi(x) : right;
			o->planned.y = pass == 0 ? atoi(y) : 0;
			if (o->planned.x + o->planned.width > right)
				right = o->planned.x + o->planned.width;
		}
}

/*
 * Where a fullscreen window made before the monitors are on will be (the
 * login screen, started meanwhile): the monitor it asks for, else the first
 * one planned. Told so at once, its first picture has the right size.
 */
bool output_planned_box(struct wm_server *server, struct wlr_output *wanted, struct wlr_box *box)
{
	struct wm_output *o;
	bool found = false, planned = false;

	wl_list_for_each(o, &server->outputs, link) {
		if (!o->unset && o->wlr_output->enabled)
			return false;	/* one is on: the window goes by the layout */
		planned |= o->unset && !wlr_box_empty(&o->planned);
	}
	if (!planned)
		output_plan(server);	/* on a terminal not shown yet: not planned so far */
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (!o->unset || wlr_box_empty(&o->planned))
			continue;
		if (!found || o->wlr_output == wanted)
			*box = o->planned;
		found = true;
		if (wanted == NULL || o->wlr_output == wanted)
			break;
	}
	return found;
}

/*
 * Turned on where they were planned, each with its first frame already
 * drawn (its background in it): from the login screen's picture, still on
 * the screen, straight to ours.
 */
#define MAX_OUTPUTS_ON 16

static void turn_on_unset(struct wm_server *server)
{
	struct wm_output *o;
	bool any = false;
	struct wlr_box all = { 0 };

	output_plan(server);
	/* placed first, the color under everything as large as they all will be: the first frames whole */
	wl_list_for_each(o, &server->outputs, link)
		if (o->unset && !wlr_box_empty(&o->planned)) {
			wlr_output_layout_add(server->output_layout, o->wlr_output, o->planned.x, o->planned.y);
			if (wlr_box_empty(&all)) {
				all = o->planned;
			} else {
				int x2 = MAX(all.x + all.width, o->planned.x + o->planned.width);
				int y2 = MAX(all.y + all.height, o->planned.y + o->planned.height);

				all.x = MIN(all.x, o->planned.x);
				all.y = MIN(all.y, o->planned.y);
				all.width = x2 - all.x;
				all.height = y2 - all.y;
			}
		}
	if (!wlr_box_empty(&all)) {
		wlr_scene_node_set_position(&server->background->node, all.x, all.y);
		wlr_scene_rect_set_size(server->background, all.width, all.height);
	}
	/*
	 * The Dock and the Clip placed for the monitors as they will be
	 * (output_coming), before the first frames: those are whole, nothing
	 * moving or appearing a moment after
	 */
	coming = true;
	dock_output_changed(server);
	clip_output_changed(server);
	coming = false;
	{
		/*
		 * All of them in one commit: turned on one after the other, the
		 * second's mode set can take the first one dark again for a moment
		 * (resources the monitors share: the clocks of the GPU)
		 */
		struct wlr_backend_output_state states[MAX_OUTPUTS_ON];
		int n = 0, k;
		bool kept = true;

		wl_list_for_each(o, &server->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			struct wlr_scene_output *so;
			struct wlr_output_state *state;

			if (!o->unset)
				continue;
			o->unset = false;
			any = true;
			if (wlr_box_empty(&o->planned) || n >= MAX_OUTPUTS_ON)
				continue;	/* off (Displays): apply_config sees to it */
			states[n].output = w;
			kept = kept && o->planned_kept;
			state = &states[n].base;
			wlr_output_state_init(state);
			wlr_output_state_set_enabled(state, true);
			if (o->planned_mode)
				wlr_output_state_set_mode(state, o->planned_mode);
			else
				wlr_output_state_set_custom_mode(state, server->output_width, server->output_height, 0);
			if (o->planned_scale != w->scale)
				wlr_output_state_set_scale(state, o->planned_scale);
			so = wlr_scene_get_scene_output(server->scene, w);
			if (so)
				wlr_scene_output_build_state(so, state, NULL);
			n++;
		}
		/*
		 * Each in the mode it shows already: first without a mode set at
		 * all, the kernel only changing the picture (a monitor behind HDMI
		 * keeps its signal: no dark second); refused, it needs one
		 */
		if (n > 0 && kept) {
			bool done;

			for (k = 0; k < n; k++)
				states[k].base.allow_reconfiguration = false;
			done = wlr_backend_commit(server->backend, states, (size_t)n);
			for (k = 0; k < n; k++)
				states[k].base.allow_reconfiguration = true;
			if (done) {
				wlr_log(WLR_INFO, "%d monitor(s) on without a new signal, their background in their first frame", n);
				n = -n;	/* done */
			} else {
				wlr_log(WLR_INFO, "the monitors need a new signal (a mode set)");
			}
		}
		if (n > 0)
			wlr_log(WLR_INFO, "%d monitor(s) on together with a mode set, their background in their first frame", n);
		if (n > 0 && !wlr_backend_commit(server->backend, states, (size_t)n)) {
			wlr_log(WLR_INFO, "the monitors refused to come on together: one after the other");
			for (k = 0; k < n; k++)
				if (!wlr_output_commit_state(states[k].output, &states[k].base))
					wlr_log(WLR_ERROR, "output %s: cannot be turned on", states[k].output->name);
		}
		if (n < 0)
			n = -n;
		for (k = 0; k < n; k++)
			wlr_output_state_finish(&states[k].base);
	}
	if (any) {
		apply_config(server);
		outputs_changed(server);
	}
}

/*
 * The first frames: at the start (and on a terminal not shown yet, once it
 * is) the monitors stay off until the background is made, at the latest
 * a few seconds, and come on with it in their first frame. Meanwhile what
 * was on the screen stays there: after the login screen, its picture.
 * Then the login manager is told (WDM_READY_FD): it ends the login screen.
 * Coming back from another terminal the backend makes the monitors anew
 * instead (new_output).
 */
#define FIRST_FRAME_WAIT_MS 4000

static int ready_fd = -1;	/* the login manager's: told once we are on the screen */
static struct wl_listener session_active;
static struct wm_server *session_active_server;
static struct wl_event_source *first_frame_timer;

static void tell_ready(void)
{
	static bool told;

	if (ready_fd < 0 || told)
		return;
	told = true;
	/* kept open: the logout is said there too (session_logout) */
	if (write(ready_fd, "1", 1) != 1) {
		wlr_log(WLR_INFO, "the login manager is not listening");
		close(ready_fd);
		ready_fd = -1;
	}
}

/*
 * Leaving the session (Exit, Mod+Shift+E). Under wdm: it is told first
 * ("L"), makes the login screen ready on its own terminal and shows it;
 * we end once our terminal is no longer shown: from our desktop straight
 * to the login screen's picture, never a black terminal between them. Not
 * shown after LOGOUT_WAIT_MS: we end anyway. Without wdm: at once.
 */
#define LOGOUT_WAIT_MS 10000

static bool logging_out;
static struct wl_event_source *logout_timer;

static int logout_late(void *data)
{
	struct wm_server *server = data;

	wlr_log(WLR_INFO, "logout: the login screen did not come, ending anyway");
	wl_display_terminate(server->display);
	return 0;
}

void session_logout(struct wm_server *server)
{
	if (logging_out)
		return;
	if (ready_fd < 0 || server->session == NULL || !server->session->active || write(ready_fd, "L", 1) != 1) {
		wl_display_terminate(server->display);
		return;
	}
	logging_out = true;
	logout_timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), logout_late, server);
	if (logout_timer)
		wl_event_source_timer_update(logout_timer, LOGOUT_WAIT_MS);
	else
		wl_display_terminate(server->display);
}

static void stop_first_frame_timer(void)
{
	if (first_frame_timer) {
		wl_event_source_remove(first_frame_timer);
		first_frame_timer = NULL;
	}
}

/* the background made (or late): the monitors on, with it */
static void release(struct wm_server *server)
{
	stop_first_frame_timer();
	holding = false;
	turn_on_unset(server);
	tell_ready();
}

static int first_frame_late(void *data)
{
	wlr_log(WLR_INFO, "the background is late: the monitors on without it");
	release(data);
	return 0;
}

void output_background_ready(struct wm_server *server)
{
	if (first_frame_timer)
		release(server);
}

/* the background being made: the monitors wait for it, not longer than FIRST_FRAME_WAIT_MS */
static void wait_for_background(struct wm_server *server)
{
	if (first_frame_timer)
		return;
	if (background_ready()) {
		release(server);
		return;
	}
	first_frame_timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), first_frame_late, server);
	if (first_frame_timer)
		wl_event_source_timer_update(first_frame_timer, FIRST_FRAME_WAIT_MS);
	else
		release(server);
}

/* the backend started, every monitor known: their background made at once, then on */
void output_startup_done(struct wm_server *server)
{
	if (!holding) {
		tell_ready();
		return;
	}
	if (server->session && !server->session->active)
		return;	/* not shown yet: once it is (session_activated) */
	update_background(server);
	wait_for_background(server);
}

static void session_activated(struct wl_listener *listener, void *data)
{
	struct wm_server *server = session_active_server;

	(void)listener;
	(void)data;
	if (server->session == NULL)
		return;
	if (!server->session->active) {
		/* leaving, and the login screen is shown now: our end */
		if (logging_out)
			wl_display_terminate(server->display);
		return;
	}
	update_background(server);
	wait_for_background(server);
}

/* before the session goes (wlroots wants its listeners gone) */
void output_finish(void)
{
	stop_first_frame_timer();
	if (logout_timer) {
		wl_event_source_remove(logout_timer);
		logout_timer = NULL;
	}
	if (session_active_server) {
		wl_list_remove(&session_active.link);
		session_active_server = NULL;
	}
}

void output_init(struct wm_server *server)
{
	const char *fd = getenv("WDM_READY_FD");

	/* the login manager's word: ours alone, never our programs' */
	if (fd && atoi(fd) > 2 && fcntl(atoi(fd), F_SETFD, FD_CLOEXEC) == 0)
		ready_fd = atoi(fd);
	unsetenv("WDM_READY_FD");
	/* on a real screen the monitors come on with their background (not nested, not off screen) */
	holding = (server->session != NULL && !server->nested) || getenv("WAYMAKER_TEST_HOLD") != NULL;	/* (tests: off screen too) */
	wl_list_init(&server->outputs);
	server->new_output.notify = server_new_output;
	wl_signal_add(&server->backend->events.new_output, &server->new_output);
	if (server->session) {
		session_active_server = server;
		session_active.notify = session_activated;
		wl_signal_add(&server->session->events.active, &session_active);
	}
}

/* --- displays: the monitors as the preferences arrange them -------------------------- */

/*
 * Displays in the Waymaker domain (WPrefs' Displays page writes it), by
 * the identity of each monitor (make, model and serial, so it follows the
 * monitor from one connector to another; the connector's name without
 * them):
 *
 *   Displays = {
 *     "Dell Inc. DELL U2720Q 1234" = { Enabled = YES; Mode = "3840x2160@59997";
 *                                      Scale = "1.5"; Transform = normal; X = 0; Y = 0; };
 *   };
 *
 * Mode is width x height @ refresh in mHz; Transform normal, 90, 180 or
 * 270; X and Y in the logical layout (after scale and rotation). What a
 * monitor without an entry gets: its preferred mode, placed after the
 * others. What is on the screen is written for WPrefs to show, with every
 * mode of every monitor, to $XDG_RUNTIME_DIR/waymaker-displays.
 */

void output_id(struct wlr_output *o, char *buf, size_t size)
{
	snprintf(buf, size, "%s%s%s%s%s", o->make ? o->make : "", o->make && o->model ? " " : "",
		 o->model ? o->model : "", (o->make || o->model) && o->serial ? " " : "", o->serial ? o->serial : "");
	if (buf[0] == 0 || strcmp(buf, "Unknown Unknown") == 0 || strstr(buf, "headless") || strstr(buf, "Wayland"))
		snprintf(buf, size, "%s", o->name);	/* no identity of its own: the connector */
}

/*
 * A monitor named by a key (DockMonitor, ClipMonitor, NewWindowMonitor, a
 * tile's own): by its identity, the make, model and serial its hardware
 * tells (what WPrefs and the menus write), or by its connector ("HDMI-A-1",
 * what older preferences hold).
 */
bool output_named(struct wlr_output *o, const char *value)
{
	char id[256];

	if (value == NULL || *value == 0)
		return false;
	if (strcmp(value, o->name) == 0)
		return true;
	output_id(o, id, sizeof(id));
	return strcmp(value, id) == 0;
}

static const char *const transform_names[] = { "normal", "90", "180", "270" };

static WMPropList *cfg_get(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = dict && WMIsPLDictionary(dict) ? WMGetFromPLDictionary(dict, k) : NULL;

	WMReleasePropList(k);
	return v;
}

static const char *cfg_string(WMPropList *dict, const char *key)
{
	WMPropList *v = cfg_get(dict, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void put(WMPropList *dict, const char *key, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key);

	WMPutInPLDictionary(dict, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static void put_str(WMPropList *dict, const char *key, const char *value)
{
	put(dict, key, WMCreatePLString(value));
}

static void put_int(WMPropList *dict, const char *key, long value)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%ld", value);
	put_str(dict, key, buf);
}

static char socket_name[128];

/* the socket clients reach us by: the file of this Waymaker, not of another one (nested, tests) */
void displays_set_socket(const char *socket)
{
	snprintf(socket_name, sizeof(socket_name), "%s", socket ? socket : "");
}

static char *displays_state_path(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	static char path[1024];

	if (socket_name[0] == 0)
		return NULL;
	snprintf(path, sizeof(path), "%s/waymaker-displays-%s", run && *run ? run : "/tmp", socket_name);
	return path;
}

/*
 * The display connectors of the computer's graphics devices, plugged in or
 * not (the kernel's DRM, as on Linux so on the BSDs): more than one, a
 * monitor can come and go. -1: no device of ours to ask (nested, off screen).
 */
static void count_connectors(struct wlr_backend *backend, void *data)
{
	int *n = data, fd;
	drmModeRes *res;

	if (!wlr_backend_is_drm(backend) || (fd = wlr_drm_backend_get_non_master_fd(backend)) < 0)
		return;
	if ((res = drmModeGetResources(fd)) != NULL) {
		*n = (*n < 0 ? 0 : *n) + res->count_connectors;
		drmModeFreeResources(res);
	}
	close(fd);
}

static int display_connectors(struct wm_server *server)
{
	int n = -1;

	if (server->backend == NULL)
		return n;
	if (wlr_backend_is_multi(server->backend))
		wlr_multi_for_each_backend(server->backend, count_connectors, &n);
	else
		count_connectors(server->backend, &n);
	return n;
}

/* what is on the screen, for WPrefs */
static void output_manager_update(struct wm_server *server);

static void displays_write_state(struct wm_server *server)
{
	WMPropList *list = WMCreatePLArray(NULL);
	struct wm_output *o;

	wl_list_for_each_reverse(o, &server->outputs, link) {
		struct wlr_output *w = o->wlr_output;
		struct wlr_output_layout_output *lo = wlr_output_layout_get(server->output_layout, w);
		WMPropList *d = WMCreatePLDictionary(NULL, NULL), *modes = WMCreatePLArray(NULL);
		struct wlr_output_mode *m;
		char id[256], buf[64];

		output_id(w, id, sizeof(id));
		put_str(d, "Id", id);
		put_str(d, "Name", w->name);
		put_str(d, "Description", w->description ? w->description : w->name);
		put_str(d, "Enabled", w->enabled ? "YES" : "NO");
		put_int(d, "Width", w->width);
		put_int(d, "Height", w->height);
		put_int(d, "Refresh", w->refresh);
		snprintf(buf, sizeof(buf), "%g", w->scale);
		put_str(d, "Scale", buf);
		put_str(d, "Transform", transform_names[w->transform & 3]);
		put_int(d, "X", lo ? lo->x : 0);
		put_int(d, "Y", lo ? lo->y : 0);
		put_str(d, "Primary", o == output_primary(server) ? "YES" : "NO");
		put_int(d, "PhysicalWidth", w->phys_width);
		put_int(d, "PhysicalHeight", w->phys_height);
		wl_list_for_each(m, &w->modes, link) {
			snprintf(buf, sizeof(buf), "%dx%d@%d", m->width, m->height, m->refresh);
			WMAddToPLArray(modes, WMCreatePLString(buf));
			WMReleasePropList(WMGetFromPLArray(modes, WMGetPropListItemCount(modes) - 1));
			if (m->preferred)
				put_str(d, "Preferred", buf);
		}
		put(d, "Modes", modes);
		WMAddToPLArray(list, d);
		WMReleasePropList(d);
	}
	if (displays_state_path()) {
		/* the monitors there are; the connectors they can be plugged in (unknown: not said) */
		WMPropList *state = WMCreatePLDictionary(NULL, NULL);
		int connectors = display_connectors(server);

		put(state, "Monitors", list);
		if (connectors >= 0)
			put_int(state, "Connectors", connectors);
		WMWritePropListToFile(state, displays_state_path());
		WMReleasePropList(state);
	} else {
		WMReleasePropList(list);
	}
	output_manager_update(server);	/* the clients of wlr-output-management see it too */
}

/* the mode of "WxH@mHz": that size, the nearest refresh */
static struct wlr_output_mode *find_mode(struct wlr_output *w, const char *text)
{
	struct wlr_output_mode *m, *best = NULL;
	int width, height, refresh = 0;

	if (text == NULL || sscanf(text, "%dx%d@%d", &width, &height, &refresh) < 2)
		return NULL;
	wl_list_for_each(m, &w->modes, link)
		if (m->width == width && m->height == height &&
		    (best == NULL || abs(m->refresh - refresh) < abs(best->refresh - refresh)))
			best = m;
	return best;
}

/* on and in the layout: a monitor windows can be on */
static bool output_in_use(struct wm_server *server, struct wm_output *o)
{
	return (o->wlr_output->enabled || output_coming(o, NULL)) &&
	       wlr_output_layout_get(server->output_layout, o->wlr_output) != NULL;
}

/*
 * The primary monitor: the one Displays marks Primary = YES (WPrefs'
 * Displays page), else the first one added. The Dock's "first monitor",
 * the windows of a monitor gone and the panels without one go there, and
 * its wl_output is the first clients see (order_globals): what GLFW and
 * SDL call the primary monitor. NULL with no monitor on.
 */
struct wm_output *output_primary(struct wm_server *server)
{
	WMPropList *all = defaults_get("Displays");
	struct wm_output *o, *first = NULL;

	wl_list_for_each_reverse(o, &server->outputs, link) {
		char id[256];
		const char *p;

		if (!output_in_use(server, o))
			continue;
		if (first == NULL)
			first = o;
		output_id(o->wlr_output, id, sizeof(id));
		p = cfg_string(cfg_get(all, id), "Primary");
		if (p && strcasecmp(p, "YES") == 0)
			return o;
	}
	return first;
}

/* the wl_output globals made again by wlroots (a monitor turned on): later than the others */
static unsigned global_counter;

static void track_globals(struct wm_server *server)
{
	struct wm_output *o;

	wl_list_for_each_reverse(o, &server->outputs, link)
		if (o->wlr_output->global != o->seen_global) {
			o->seen_global = o->wlr_output->global;
			o->global_seq = ++global_counter;
		}
}

/*
 * Clients learn the monitors in the order of their globals and take the
 * first as the primary one: the globals of the others are made again after
 * it. Only when the primary is not first already (a client bound to them
 * sees them leave and come back).
 */
static void order_globals(struct wm_server *server)
{
	struct wm_output *p = output_primary(server), *o;
	bool behind = false;

	track_globals(server);
	if (p == NULL || p->wlr_output->global == NULL)
		return;
	wl_list_for_each(o, &server->outputs, link)
		if (o != p && o->wlr_output->global && o->global_seq < p->global_seq)
			behind = true;
	if (!behind)
		return;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (o == p || o->wlr_output->global == NULL)
			continue;
		wlr_output_destroy_global(o->wlr_output);
		wlr_output_create_global(o->wlr_output, server->display);
	}
	track_globals(server);
	wlr_log(WLR_INFO, "output %s: primary, announced first", p->wlr_output->name);
}

/* windows left on a monitor that went away (or moved): onto the primary one */
static void rescue_views(struct wm_server *server)
{
	struct wm_output *primary = output_primary(server);
	struct wm_view *v;
	struct wlr_box b;

	if (primary == NULL)
		return;
	wlr_output_layout_get_box(server->output_layout, primary->wlr_output, &b);
	if (wlr_box_empty(&b))
		return;
	wl_list_for_each(v, &server->views, link) {
		double x = v->scene_tree->node.x + 8, y = v->scene_tree->node.y + 8;

		if (v->mapped && !wlr_output_layout_output_at(server->output_layout, x, y))
			wlr_scene_node_set_position(&v->scene_tree->node, b.x + 40, b.y + 40);
	}
}

static void outputs_changed(struct wm_server *server);

static void apply_config(struct wm_server *server)
{
	WMPropList *all = defaults_get("Displays");
	struct wm_output *o;
	bool changed = false, others = false;
	int enabled = 0;

	/* never every monitor off: the one listed first stays on then */
	wl_list_for_each(o, &server->outputs, link) {
		char id[256];
		const char *e;

		output_id(o->wlr_output, id, sizeof(id));
		e = cfg_string(cfg_get(all, id), "Enabled");
		if (e == NULL || strcasecmp(e, "NO") != 0) {
			enabled++;
			others |= !output_is_panel(o->wlr_output);
		}
	}
	wl_list_for_each_reverse(o, &server->outputs, link) {
		struct wlr_output *w = o->wlr_output;
		char id[256];
		WMPropList *cfg;
		const char *e, *mode, *scale, *transform, *x, *y;
		bool want_on, under_lid = lid_closed && output_is_panel(w), dark;
		struct wlr_output_state state;
		struct wlr_output_mode *m;
		bool commit = false;
		int t;

		if (o->unset)
			continue;	/* not on yet: turn_on_unset places it as planned */
		output_id(w, id, sizeof(id));
		cfg = cfg_get(all, id);
		if (cfg == NULL && !under_lid && !o->lid_off)
			continue;	/* as it came */
		e = cfg_string(cfg, "Enabled");
		want_on = e == NULL || strcasecmp(e, "NO") != 0 || enabled == 0;
		if (!want_on && enabled == 0)
			enabled = 1;
		if (under_lid && others)
			want_on = false;	/* the windows to the other monitors */
		dark = want_on && under_lid;	/* alone: off, kept in the layout */
		o->lid_off = under_lid;
		wlr_output_state_init(&state);
		if (!want_on || dark) {
			/* never turned on since the start it is in the layout all the same: no dock or window goes there */
			if (!want_on && wlr_output_layout_get(server->output_layout, w)) {
				wlr_output_layout_remove(server->output_layout, w);
				changed = true;
			}
			if (w->enabled) {
				wlr_output_state_set_enabled(&state, false);
				commit = true;
			}
		} else {
			if (!w->enabled) {
				wlr_output_state_set_enabled(&state, true);
				/* no mode known for it (off since the start): its preferred one */
				if ((cfg == NULL || (w->current_mode == NULL && find_mode(w, cfg_string(cfg, "Mode")) == NULL)) &&
				    wlr_output_preferred_mode(w))
					wlr_output_state_set_mode(&state, wlr_output_preferred_mode(w));
				o->blanked = false;
				commit = true;
			}
			mode = cfg_string(cfg, "Mode");
			/* another of the same size and rate is not another mode: the signal stays */
			if ((m = find_mode(w, mode)) != NULL && m != w->current_mode && !same_mode(m, w->current_mode)) {
				wlr_output_state_set_mode(&state, m);
				commit = true;
			}
			scale = cfg_string(cfg, "Scale");
			if (scale && atof(scale) >= 0.5 && atof(scale) <= 4 && fabs(atof(scale) - w->scale) > 0.001) {
				wlr_output_state_set_scale(&state, (float)atof(scale));
				commit = true;
			}
			transform = cfg_string(cfg, "Transform");
			for (t = 0; transform && t < 4; t++)
				if (strcmp(transform, transform_names[t]) == 0 && (int)w->transform != t) {
					wlr_output_state_set_transform(&state, (enum wl_output_transform)t);
					commit = true;
				}
		}
		if (commit) {
			if (!wlr_output_commit_state(w, &state))
				wlr_log(WLR_ERROR, "displays: %s refused the configuration", w->name);
			changed = true;
		}
		wlr_output_state_finish(&state);
		/* the place in the layout (logical coordinates) */
		x = cfg_string(cfg, "X");
		y = cfg_string(cfg, "Y");
		if (want_on && (w->enabled || dark)) {
			struct wlr_output_layout_output *lo = wlr_output_layout_get(server->output_layout, w);
			int px = x ? atoi(x) : lo ? lo->x : 0, py = y ? atoi(y) : lo ? lo->y : 0;

			if (lo == NULL || lo->x != px || lo->y != py || commit) {
				struct wlr_scene_output *so = wlr_scene_get_scene_output(server->scene, w);

				/* back from under the lid without a place of its own: after the others */
				if (lo == NULL && (x == NULL || y == NULL))
					lo = wlr_output_layout_add_auto(server->output_layout, w);
				else
					lo = wlr_output_layout_add(server->output_layout, w, px, py);
				if (so == NULL)
					so = wlr_scene_output_create(server->scene, w);
				if (lo && so)
					wlr_scene_output_layout_add_output(server->scene_layout, lo, so);
				changed = true;
			}
		}
	}
	/* another primary monitor: the Dock on "the first monitor" goes there */
	if (output_primary(server) != last_primary) {
		last_primary = output_primary(server);
		changed = true;
	}
	if (changed)
		outputs_changed(server);
	displays_write_state(server);
	order_globals(server);
}

/* the monitors changed: the background, the docks, the panels and the windows follow */
static void outputs_changed(struct wm_server *server)
{
	update_background(server);
	embed_output_changed();
	dock_output_changed(server);
	clip_output_changed(server);
	layer_output_changed(server);
	rescue_views(server);
	view_arrange_fullscreen(server);
}

/*
 * The preferences changed (any of them): Displays applied again only when
 * Displays itself changed, so what wlr-randr or kanshi set stays when the
 * mouse speed is saved.
 */
static char *last_displays;

/* the lid closed or opened: the panel under it off or on again */
void output_lid(struct wm_server *server, bool closed)
{
	if (closed == lid_closed)
		return;
	lid_closed = closed;
	wlr_log(WLR_INFO, "lid %s", closed ? "closed: the panel off" : "opened: the panel on");
	apply_config(server);
}

bool output_lid_closed(void)
{
	return lid_closed;
}

void displays_apply(struct wm_server *server)
{
	WMPropList *all = defaults_get("Displays");
	char *desc = all ? WMGetPropListDescription(all, False) : NULL;

	if ((desc == NULL && last_displays == NULL) ||
	    (desc && last_displays && strcmp(desc, last_displays) == 0)) {
		wfree(desc);
		return;
	}
	wfree(last_displays);
	last_displays = desc;
	apply_config(server);
}

/* --- wlr-output-management: wlr-randr, kanshi, way-displays... ----------------------------- */

static struct wlr_output_manager_v1 *output_manager;
static struct wl_listener output_manager_apply, output_manager_test, output_manager_destroy;
static struct wm_server *manager_server;

/* the heads as they are, sent to the clients of the protocol */
static void output_manager_update(struct wm_server *server)
{
	struct wlr_output_configuration_v1 *config;
	struct wm_output *o;

	if (output_manager == NULL)
		return;
	config = wlr_output_configuration_v1_create();
	if (config == NULL)
		return;
	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(config, o->wlr_output);
		struct wlr_output_layout_output *lo = wlr_output_layout_get(server->output_layout, o->wlr_output);

		if (head == NULL)
			continue;
		head->state.enabled = o->wlr_output->enabled && lo != NULL;
		if (lo) {
			head->state.x = lo->x;
			head->state.y = lo->y;
		}
	}
	wlr_output_manager_v1_set_configuration(output_manager, config);
}

/*
 * A configuration of a client: tried on the backend as a whole, applied
 * when it is asked to and works, the layout as it says. Not saved: the
 * preferences (Displays) stay what WPrefs wrote; kanshi applies its
 * profiles itself when monitors come.
 */
static bool output_manager_configure(struct wm_server *server, struct wlr_output_configuration_v1 *config, bool test)
{
	struct wlr_output_configuration_head_v1 *head;
	struct wlr_backend_output_state *states;
	size_t n = 0, i;
	bool ok, any_on = false;

	wl_list_for_each(head, &config->heads, link)
		any_on |= head->state.enabled;
	if (!any_on)
		return false;	/* every monitor off: nothing left to show the session */
	states = wlr_output_configuration_v1_build_state(config, &n);
	if (states == NULL)
		return false;
	ok = wlr_backend_test(server->backend, states, n);
	if (ok && !test)
		ok = wlr_backend_commit(server->backend, states, n);
	for (i = 0; i < n; i++)
		wlr_output_state_finish(&states[i].base);
	free(states);
	if (!ok || test)
		return ok;
	wl_list_for_each(head, &config->heads, link) {
		struct wlr_output *w = head->state.output;

		if (!head->state.enabled) {
			wlr_output_layout_remove(server->output_layout, w);
		} else {
			struct wlr_output_layout_output *lo =
				wlr_output_layout_add(server->output_layout, w, head->state.x, head->state.y);
			struct wlr_scene_output *so = wlr_scene_get_scene_output(server->scene, w);

			if (so == NULL)
				so = wlr_scene_output_create(server->scene, w);
			if (lo && so)
				wlr_scene_output_layout_add_output(server->scene_layout, lo, so);
		}
	}
	outputs_changed(server);
	displays_write_state(server);
	return true;
}

static void output_manager_request(struct wlr_output_configuration_v1 *config, bool test)
{
	if (output_manager_configure(manager_server, config, test))
		wlr_output_configuration_v1_send_succeeded(config);
	else
		wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);
}

static void output_manager_on_apply(struct wl_listener *listener, void *data)
{
	(void)listener;
	output_manager_request(data, false);
}

static void output_manager_on_test(struct wl_listener *listener, void *data)
{
	(void)listener;
	output_manager_request(data, true);
}

/* with the display, at the end: our listeners go first, as wlroots asks */
static void output_manager_on_destroy(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	wl_list_remove(&output_manager_apply.link);
	wl_list_remove(&output_manager_test.link);
	wl_list_remove(&output_manager_destroy.link);
	output_manager = NULL;
}

void displays_init(struct wm_server *server)
{
	manager_server = server;
	output_manager = wlr_output_manager_v1_create(server->display);
	if (output_manager == NULL)
		return;
	output_manager_apply.notify = output_manager_on_apply;
	wl_signal_add(&output_manager->events.apply, &output_manager_apply);
	output_manager_test.notify = output_manager_on_test;
	wl_signal_add(&output_manager->events.test, &output_manager_test);
	output_manager_destroy.notify = output_manager_on_destroy;
	wl_signal_add(&output_manager->events.destroy, &output_manager_destroy);
}
