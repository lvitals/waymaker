/*
 * kbdmove.c -- Resize/Move from the keyboard and Select (Window Maker's
 * wKeyboardMoveResizeWindow() in moveres.c, and the selection of windows)
 *
 * Resize/Move (the window menu, or MoveResizeKey): the arrows (or h j k
 * l) move the window, with Control they resize it, from its bottom right
 * corner; Shift makes the steps of one pixel. Return or Space keeps it
 * there, Escape puts it back. Its position, or its size while resizing,
 * shows under the window.
 *
 * Select (the window menu, or SelectKey): the window is marked, its title
 * bar with a white border; the marked windows move together, and the
 * window menu's Miniaturize, Shade, Close and Move To act on all of them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <xkbcommon/xkbcommon.h>

#define STEP 10

static struct {
	struct wm_view *view;
	int x, y, w, h;	/* where it was: Escape puts it back */
	int curW, curH;	/* the size asked while resizing */
	int nx, ny;	/* where it goes (OpaqueMoveResizeKeyboard off: an outline until Return) */
	bool outline;
	struct wlr_scene_buffer *info;
} kbd;

bool kbdmove_active(void)
{
	return kbd.view != NULL;
}

static void show_info(bool resizing)
{
	struct wm_view *v = kbd.view;
	char text[64];
	struct wlr_buffer *buffer;
	int w, h;

	if (kbd.info) {
		wlr_scene_node_destroy(&kbd.info->node);
		kbd.info = NULL;
	}
	if (v == NULL)
		return;
	if (resizing)
		snprintf(text, sizeof(text), "%d x %d", kbd.curW, kbd.curH);
	else
		snprintf(text, sizeof(text), "%+d %+d", v->scene_tree->node.x, v->scene_tree->node.y);
	buffer = frame_text_buffer(text, "GeometryDisplayFont", 14, &w, &h);
	if (buffer == NULL)
		return;
	kbd.info = wlr_scene_buffer_create(v->server->overlay, buffer);
	wlr_buffer_drop(buffer);
	wlr_scene_node_set_position(&kbd.info->node, v->scene_tree->node.x + (v->frame_width - w) / 2,
				    v->scene_tree->node.y + frame_title_height(v) + 8);
}

void kbdmove_start(struct wm_view *view)
{
	struct wlr_box *geo;

	if (view == NULL || !view->mapped || view->maximized || view->fullscreen)
		return;
	geo = view_geometry(view);
	kbd.view = view;
	kbd.x = view->scene_tree->node.x;
	kbd.y = view->scene_tree->node.y;
	kbd.w = kbd.curW = geo->width;
	kbd.h = kbd.curH = geo->height;
	kbd.nx = kbd.x;
	kbd.ny = kbd.y;
	kbd.outline = !defaults_bool("OpaqueMoveResizeKeyboard", true);
	view_focus(view, view_surface(view));
	show_info(false);
}

static void finish(bool keep)
{
	struct wm_view *v = kbd.view;

	if (v && kbd.outline) {
		moveresize_outline(v->server, NULL);
		if (keep) {
			wlr_scene_node_set_position(&v->scene_tree->node, kbd.nx, kbd.ny);
			if (kbd.curW != kbd.w || kbd.curH != kbd.h)
				view_set_size(v, kbd.curW, kbd.curH);
		}
	} else if (v && !keep) {
		wlr_scene_node_set_position(&v->scene_tree->node, kbd.x, kbd.y);
		if (kbd.curW != kbd.w || kbd.curH != kbd.h)
			view_set_size(v, kbd.w, kbd.h);
	}
	kbd.view = NULL;
	show_info(false);
}

/* every key while it lasts: true (the clients see none) */
bool kbdmove_key(struct wm_server *server, uint32_t mods, xkb_keysym_t sym)
{
	struct wm_view *v = kbd.view;
	int step = (mods & WLR_MODIFIER_SHIFT) ? 1 : STEP, dx = 0, dy = 0;
	bool resize = (mods & WLR_MODIFIER_CTRL) != 0;

	(void)server;
	if (v == NULL)
		return false;
	if (view_fixed_size(v))
		resize = false;	/* one size: moved only */
	switch (sym) {
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
	case XKB_KEY_h:
	case XKB_KEY_H:
		dx = -step;
		break;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
	case XKB_KEY_l:
	case XKB_KEY_L:
		dx = step;
		break;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
	case XKB_KEY_k:
	case XKB_KEY_K:
		dy = -step;
		break;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
	case XKB_KEY_j:
	case XKB_KEY_J:
		dy = step;
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		finish(true);
		return true;
	case XKB_KEY_Escape:
		finish(false);
		return true;
	default:
		return true;	/* the other keys do nothing meanwhile */
	}
	if (resize) {
		kbd.curW = kbd.curW + dx < 40 ? 40 : kbd.curW + dx;
		kbd.curH = kbd.curH + dy < 20 ? 20 : kbd.curH + dy;
		if (!kbd.outline)
			view_set_size(v, kbd.curW, kbd.curH);
	} else if (kbd.outline) {
		kbd.nx += dx;
		kbd.ny += dy;
	} else {
		wlr_scene_node_set_position(&v->scene_tree->node, v->scene_tree->node.x + dx,
					    v->scene_tree->node.y + dy);
	}
	if (kbd.outline) {
		struct wlr_box f = { kbd.nx, kbd.ny, kbd.curW,
			kbd.curH + frame_title_height(v) + frame_resize_height(v) };

		moveresize_outline(v->server, &f);
	}
	show_info(resize);
	return true;
}

void kbdmove_view_gone(struct wm_view *view)
{
	if (kbd.view == view) {
		if (kbd.outline)
			moveresize_outline(view->server, NULL);
		kbd.view = NULL;
		show_info(false);
	}
}

void view_toggle_selected(struct wm_view *view)
{
	view->selected = !view->selected;
	frame_update(view);
}
