/*
 * balloons.c -- Window Maker's balloons over what the compositor draws
 *
 *   AppIconBalloons (NO): the name of the application over its icon
 *     (the Dock, the Workspaces Dock, the icon yard).
 *   WindowTitleBalloons (NO): the whole title over a title bar too
 *     narrow for it.
 *   HelpBalloons (NO): what the Dock's main tile and the Workspaces
 *     Dock do.
 *
 * Shown after the pointer rested half a second, drawn by libwings
 * (WMPaintBalloon) under the thing pointed at, over it at the bottom of
 * the screen; gone when the pointer leaves it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#include <WINGs/WINGs.h>

#define BALLOON_DELAY 500

static struct {
	struct wm_server *server;
	const void *owner;	/* what it is about (a tile, a view) */
	char *text;
	struct wlr_box anchor;
	struct wlr_scene_buffer *node;
	struct wl_event_source *timer;
} bal;

static void remove_node(void)
{
	if (bal.node) {
		wlr_scene_node_destroy(&bal.node->node);
		bal.node = NULL;
	}
}

#define TIP_IN 14	/* how far in from the balloon's corner its point is */

/*
 * Beside what it is about, pointing at its middle: an icon against the
 * right edge of the screen (the Dock) gets it at its left, against the
 * left edge at its right; at the bottom of the screen above it; else
 * under it. Kept on the screen.
 */
static int show_now(void *data)
{
	struct wm_server *server = data;
	struct wlr_output *o;
	struct wlr_box out, a = bal.anchor;
	struct wlr_buffer *buffer;
	int point, tip, w, h, x, y, cx = a.x + a.width / 2, cy = a.y + a.height / 2;
	bool flip = false;
	WMSize s;

	if (bal.text == NULL)
		return 0;
	o = wlr_output_layout_output_at(server->output_layout, cx, cy);
	if (o == NULL)
		return 0;
	wlr_output_layout_get_box(server->output_layout, o, &out);
	if (a.x + a.width >= out.x + out.width - 2 && a.width < out.width / 2)
		point = WMBalloonPointRight;
	else if (a.x <= out.x + 2 && a.width < out.width / 2)
		point = WMBalloonPointLeft;
	else if (a.y + a.height + 60 > out.y + out.height)
		point = WMBalloonPointDown;
	else
		point = WMBalloonPointUp;
	s = WMBalloonSizeForText(frame_screen(), bal.text, point >= WMBalloonPointLeft);
	w = (int)s.width;
	h = (int)s.height;
	if (point == WMBalloonPointRight || point == WMBalloonPointLeft) {
		x = point == WMBalloonPointRight ? a.x - w : a.x + a.width;
		y = cy - TIP_IN;
		if (y + h > out.y + out.height) {
			y = cy + TIP_IN - h;	/* low on the screen: the body goes up from the point */
			flip = true;
		}
		if (y < out.y)
			y = out.y;
		tip = cy - y;
	} else {
		x = cx - TIP_IN;
		if (x + w > out.x + out.width) {
			x = cx + TIP_IN - w;
			flip = true;
		}
		if (x < out.x)
			x = out.x;
		y = point == WMBalloonPointDown ? a.y - h : a.y + a.height;
		tip = cx - x;
	}
	buffer = frame_balloon_buffer(bal.text, point, tip, flip, &w, &h);
	if (buffer == NULL)
		return 0;
	remove_node();
	bal.node = wlr_scene_buffer_create(server->overlay, buffer);
	wlr_buffer_drop(buffer);
	if (bal.node)
		wlr_scene_node_set_position(&bal.node->node, x, y);
	return 0;
}

/* the pointer rests over owner: its balloon after a while (the same owner: nothing changes) */
void balloon_show(struct wm_server *server, const void *owner, const char *text, const struct wlr_box *anchor)
{
	if (owner == bal.owner && owner)
		return;
	balloon_hide(NULL);
	if (owner == NULL || text == NULL || *text == 0)
		return;
	bal.server = server;
	bal.owner = owner;
	bal.text = strdup(text);
	bal.anchor = *anchor;
	if (bal.timer == NULL)
		bal.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), show_now, server);
	wl_event_source_timer_update(bal.timer, BALLOON_DELAY);
}

/* gone: owner's (NULL: whichever shows) */
void balloon_hide(const void *owner)
{
	if (owner && owner != bal.owner)
		return;
	if (bal.timer)
		wl_event_source_timer_update(bal.timer, 0);
	remove_node();
	free(bal.text);
	bal.text = NULL;
	bal.owner = NULL;
}
