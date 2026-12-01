/*
 * osd.c -- the on-screen display of the media keys
 *
 * Shown only by the media keys (mediakeys.c), nothing else calls it: the
 * volume, microphone, screen or keyboard brightness changed from the
 * keyboard shows for a moment a capsule at the bottom of the monitor under
 * the pointer: the symbol of what changed, a bar of the level and its
 * percentage, drawn by libwings (frame_osd_buffer). A new change replaces
 * what shows and starts the time again; then it fades out. The same place
 * counts down the seconds before a screenshot (osd_countdown, asked by
 * wmshot through shot.c); that one is gone at once when it ends, so the
 * picture taken right after does not catch it fading.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#define OSD_SHOW_MS 1500	/* how long it stays */
#define OSD_FADE_STEPS 10
#define OSD_FADE_MS 16

static struct {
	struct wlr_scene_buffer *node;
	struct wl_event_source *timer;
	int fade;	/* steps of the fade out done (0: showing) */
	int countdown;	/* seconds left; 0: a level shows, not a countdown */
	struct wm_server *server;
} osd;

static void osd_remove(void)
{
	if (osd.node) {
		wlr_scene_node_destroy(&osd.node->node);
		osd.node = NULL;
	}
}

static void place(struct wlr_buffer *buffer, int w, int h);

static int osd_tick(void *data)
{
	(void)data;
	if (osd.node == NULL)
		return 0;
	if (osd.countdown > 0) {
		struct wlr_buffer *buffer;
		int w, h;

		if (--osd.countdown == 0) {
			osd_remove();
			return 0;
		}
		buffer = frame_countdown_buffer(osd.countdown, &w, &h);
		if (buffer)
			place(buffer, w, h);
		wl_event_source_timer_update(osd.timer, 1000);
		return 0;
	}
	osd.fade++;
	if (osd.fade >= OSD_FADE_STEPS) {
		osd_remove();
		return 0;
	}
	wlr_scene_buffer_set_opacity(osd.node, 1.0f - (float)osd.fade / OSD_FADE_STEPS);
	wl_event_source_timer_update(osd.timer, OSD_FADE_MS);
	return 0;
}

/* the buffer shown centered, a seventh of the monitor under the pointer above its bottom */
static void place(struct wlr_buffer *buffer, int w, int h)
{
	struct wm_server *server = osd.server;
	struct wlr_output *o = wlr_output_layout_output_at(server->output_layout, server->cursor->x,
							   server->cursor->y);
	struct wlr_box out;

	if (o == NULL) {
		wlr_buffer_drop(buffer);
		return;
	}
	wlr_output_layout_get_box(server->output_layout, o, &out);
	if (osd.node == NULL)
		osd.node = wlr_scene_buffer_create(server->overlay, buffer);
	else
		wlr_scene_buffer_set_buffer(osd.node, buffer);
	wlr_buffer_drop(buffer);
	if (osd.node == NULL)
		return;
	wlr_scene_node_raise_to_top(&osd.node->node);
	wlr_scene_buffer_set_opacity(osd.node, 1.0f);
	wlr_scene_node_set_position(&osd.node->node, out.x + (out.width - w) / 2, out.y + out.height - out.height / 7 - h);
	if (osd.timer == NULL)
		osd.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), osd_tick, NULL);
}

void osd_countdown(struct wm_server *server, int seconds)
{
	struct wlr_buffer *buffer;
	int w, h;

	osd.server = server;
	if (seconds <= 0) {
		osd_hide();
		return;
	}
	buffer = frame_countdown_buffer(seconds, &w, &h);
	if (buffer == NULL)
		return;
	osd.countdown = seconds;
	osd.fade = 0;
	place(buffer, w, h);
	if (osd.timer)
		wl_event_source_timer_update(osd.timer, 1000);
}

void osd_hide(void)
{
	osd.countdown = 0;
	osd_remove();
	if (osd.timer)
		wl_event_source_timer_update(osd.timer, 0);
}

void osd_show(struct wm_server *server, enum wm_osd_kind kind, int percent, bool muted)
{
	struct wlr_buffer *buffer;
	int w, h;

	osd.server = server;
	buffer = frame_osd_buffer(kind, percent, muted, &w, &h);
	if (buffer == NULL)
		return;
	osd.countdown = 0;
	osd.fade = 0;
	place(buffer, w, h);
	if (osd.timer)
		wl_event_source_timer_update(osd.timer, OSD_SHOW_MS);
}
