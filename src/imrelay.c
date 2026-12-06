/*
 * imrelay.c -- input methods (input-method-v2) for the programs' text
 * fields (text-input-v3)
 *
 * An input method (the keyboard of a language that composes: fcitx5,
 * ibus...) is a client of its own. The text field with the keys (the
 * text-input-v3 enabled on the focused surface, osk.c keeps them)
 * activates it and is told what it composes and what it writes; the
 * input method is told the field's surrounding text and the kind of its
 * content. One at a time: another one is told it is unavailable.
 *
 * While it grabs the keyboard the keys go to it, not to the program
 * (Waymaker's bindings first): it gives back those it does not take
 * through a virtual keyboard (zwp_virtual_keyboard_v1). A virtual
 * keyboard types only for the client that has the input method: no other
 * program types into the windows of another.
 *
 * Its candidates come in a popup surface, shown under the text's cursor
 * (over it when there is no room under it).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdlib.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/util/log.h>

struct ir_popup {
	struct wlr_input_popup_surface_v2 *popup;
	struct wlr_scene_tree *tree;
	struct wl_listener map, unmap, commit, destroy;
	struct wl_list link;
};

struct ir_vkbd {
	struct wlr_virtual_keyboard_v1 *vk;
	struct wl_listener key, modifiers, destroy;
	struct wl_list link;
};

static struct {
	struct wm_server *server;
	struct wlr_input_method_manager_v2 *manager;
	struct wlr_virtual_keyboard_manager_v1 *vkManager;
	struct wlr_input_method_v2 *im;
	struct wlr_input_method_keyboard_grab_v2 *grab;
	struct wlr_text_input_v3 *active;	/* the field with the keys, enabled */
	struct wl_list popups, vkbds;
	struct wl_listener newIM, newVK, imCommit, imGrab, imPopup, imDestroy, grabDestroy;
} ir;

/* --- the text field's side ------------------------------------------------------------- */

/* the field's surrounding text, the kind of its content, the cause of a change: to the input method */
static void send_state(void)
{
	struct wlr_text_input_v3 *t = ir.active;

	if (ir.im == NULL || t == NULL)
		return;
	if (t->active_features & WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT)
		wlr_input_method_v2_send_surrounding_text(ir.im, t->current.surrounding.text ? t->current.surrounding.text : "",
							  t->current.surrounding.cursor, t->current.surrounding.anchor);
	wlr_input_method_v2_send_text_change_cause(ir.im, t->current.text_change_cause);
	if (t->active_features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE)
		wlr_input_method_v2_send_content_type(ir.im, t->current.content_type.hint,
						      t->current.content_type.purpose);
	wlr_input_method_v2_send_done(ir.im);
}

/* the cursor of the field's text on the screen (layout coordinates); false: not known */
static bool caret(struct wlr_box *box)
{
	struct wlr_text_input_v3 *t = ir.active;
	struct wm_view *view;
	int cx, cy;

	if (t == NULL || t->focused_surface == NULL)
		return false;
	wl_list_for_each(view, &ir.server->views, link) {
		if (view_surface(view) != wlr_surface_get_root_surface(t->focused_surface))
			continue;
		if (!wlr_scene_node_coords(&view->content->node, &cx, &cy))
			return false;
		box->x = cx - view_geometry(view)->x + t->current.cursor_rectangle.x;
		box->y = cy - view_geometry(view)->y + t->current.cursor_rectangle.y;
		box->width = t->current.cursor_rectangle.width > 0 ? t->current.cursor_rectangle.width : 1;
		box->height = t->current.cursor_rectangle.height > 0 ? t->current.cursor_rectangle.height : 1;
		return true;
	}
	return false;
}

/* a popup under the cursor of the text, over it when it would leave the monitor; within it sideways */
static void place_popup(struct ir_popup *p)
{
	struct wlr_box c, area;
	struct wlr_surface *s = p->popup->surface;
	int x, y, w = s->current.width, h = s->current.height;

	if (!caret(&c)) {
		wlr_scene_node_set_enabled(&p->tree->node, false);
		return;
	}
	monitor_at(ir.server, c.x, c.y, &area);
	x = c.x;
	y = c.y + c.height;
	if (area.width > 0) {
		if (y + h > area.y + area.height && c.y - h >= area.y)
			y = c.y - h;
		if (x + w > area.x + area.width)
			x = area.x + area.width - w;
		if (x < area.x)
			x = area.x;
	}
	wlr_scene_node_set_position(&p->tree->node, x, y);
	wlr_scene_node_set_enabled(&p->tree->node, s->mapped);
	if (ir.active && ir.active->current.cursor_rectangle.height > 0) {
		/* where the text is, from the popup's corner */
		struct wlr_box r = { c.x - x, c.y - y, c.width, c.height };

		wlr_input_popup_surface_v2_send_text_input_rectangle(p->popup, &r);
	}
}

static void place_popups(void)
{
	struct ir_popup *p;

	wl_list_for_each(p, &ir.popups, link)
		place_popup(p);
}

void imrelay_text_input_enable(struct wlr_text_input_v3 *t)
{
	ir.active = t;
	if (ir.im == NULL)
		return;
	wlr_input_method_v2_send_activate(ir.im);
	send_state();
	place_popups();
}

void imrelay_text_input_commit(struct wlr_text_input_v3 *t)
{
	if (t != ir.active || !t->current_enabled)
		return;
	send_state();
	place_popups();
}

void imrelay_text_input_disable(struct wlr_text_input_v3 *t)
{
	if (t != ir.active)
		return;
	ir.active = NULL;
	if (ir.im) {
		wlr_input_method_v2_send_deactivate(ir.im);
		wlr_input_method_v2_send_done(ir.im);
	}
	place_popups();
}

/* the keyboard went to another surface: the field it left is no longer the one */
void imrelay_focus(struct wlr_surface *surface)
{
	if (ir.active && ir.active->focused_surface != surface)
		imrelay_text_input_disable(ir.active);
}

/* --- the input method's side ------------------------------------------------------------- */

/* what it composed, wrote and deleted: to the field, applied together at done */
static void im_commit(struct wl_listener *listener, void *data)
{
	struct wlr_input_method_v2 *im = ir.im;	/* the signal carries nothing */
	struct wlr_text_input_v3 *t = ir.active;

	(void)listener;
	(void)data;
	if (im == NULL || t == NULL || !t->current_enabled)
		return;
	if (im->current.preedit.text)
		wlr_text_input_v3_send_preedit_string(t, im->current.preedit.text, im->current.preedit.cursor_begin,
						      im->current.preedit.cursor_end);
	if (im->current.commit_text)
		wlr_text_input_v3_send_commit_string(t, im->current.commit_text);
	if (im->current.delete.before_length || im->current.delete.after_length)
		wlr_text_input_v3_send_delete_surrounding_text(t, im->current.delete.before_length,
							       im->current.delete.after_length);
	wlr_text_input_v3_send_done(t);
}

static void grab_destroy(struct wl_listener *listener, void *data)
{
	struct wlr_keyboard *kb;

	(void)listener;
	(void)data;
	wl_list_remove(&ir.grabDestroy.link);
	ir.grab = NULL;
	/* the program has the keys again: its modifiers as they are */
	kb = wlr_seat_get_keyboard(ir.server->seat);
	if (kb)
		wlr_seat_keyboard_notify_modifiers(ir.server->seat, &kb->modifiers);
}

static void im_grab(struct wl_listener *listener, void *data)
{
	struct wlr_input_method_keyboard_grab_v2 *grab = data;

	(void)listener;
	if (ir.grab)
		wlr_input_method_keyboard_grab_v2_destroy(ir.grab);
	ir.grab = grab;
	wlr_input_method_keyboard_grab_v2_set_keyboard(grab, wlr_seat_get_keyboard(ir.server->seat));
	ir.grabDestroy.notify = grab_destroy;
	wl_signal_add(&grab->events.destroy, &ir.grabDestroy);
}

static void popup_map(struct wl_listener *listener, void *data)
{
	struct ir_popup *p = wl_container_of(listener, p, map);

	(void)data;
	place_popup(p);
}

static void popup_unmap(struct wl_listener *listener, void *data)
{
	struct ir_popup *p = wl_container_of(listener, p, unmap);

	(void)data;
	wlr_scene_node_set_enabled(&p->tree->node, false);
}

static void popup_commit(struct wl_listener *listener, void *data)
{
	struct ir_popup *p = wl_container_of(listener, p, commit);

	(void)data;
	if (p->popup->surface->mapped)
		place_popup(p);	/* its size changed: kept within the monitor */
}

static void popup_destroy(struct wl_listener *listener, void *data)
{
	struct ir_popup *p = wl_container_of(listener, p, destroy);

	(void)data;
	wl_list_remove(&p->map.link);
	wl_list_remove(&p->unmap.link);
	wl_list_remove(&p->commit.link);
	wl_list_remove(&p->destroy.link);
	wl_list_remove(&p->link);
	wlr_scene_node_destroy(&p->tree->node);
	free(p);
}

static void im_popup(struct wl_listener *listener, void *data)
{
	struct wlr_input_popup_surface_v2 *popup = data;
	struct ir_popup *p = calloc(1, sizeof(*p));

	(void)listener;
	if (p == NULL)
		return;
	p->popup = popup;
	p->tree = wlr_scene_subsurface_tree_create(ir.server->overlay, popup->surface);
	if (p->tree == NULL) {
		free(p);
		return;
	}
	wlr_scene_node_set_enabled(&p->tree->node, false);
	p->map.notify = popup_map;
	wl_signal_add(&popup->surface->events.map, &p->map);
	p->unmap.notify = popup_unmap;
	wl_signal_add(&popup->surface->events.unmap, &p->unmap);
	p->commit.notify = popup_commit;
	wl_signal_add(&popup->surface->events.commit, &p->commit);
	p->destroy.notify = popup_destroy;
	wl_signal_add(&popup->events.destroy, &p->destroy);
	wl_list_insert(&ir.popups, &p->link);
}

static void im_destroy(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	wl_list_remove(&ir.imCommit.link);
	wl_list_remove(&ir.imGrab.link);
	wl_list_remove(&ir.imPopup.link);
	wl_list_remove(&ir.imDestroy.link);
	ir.im = NULL;
	if (ir.active) {	/* what it was composing goes */
		wlr_text_input_v3_send_preedit_string(ir.active, NULL, 0, 0);
		wlr_text_input_v3_send_done(ir.active);
	}
}

static void new_input_method(struct wl_listener *listener, void *data)
{
	struct wlr_input_method_v2 *im = data;

	(void)listener;
	if (ir.im) {	/* one at a time */
		wlr_input_method_v2_send_unavailable(im);
		return;
	}
	ir.im = im;
	ir.imCommit.notify = im_commit;
	wl_signal_add(&im->events.commit, &ir.imCommit);
	ir.imGrab.notify = im_grab;
	wl_signal_add(&im->events.grab_keyboard, &ir.imGrab);
	ir.imPopup.notify = im_popup;
	wl_signal_add(&im->events.new_popup_surface, &ir.imPopup);
	ir.imDestroy.notify = im_destroy;
	wl_signal_add(&im->events.destroy, &ir.imDestroy);
	wlr_log(WLR_INFO, "an input method came");
	if (ir.active)
		imrelay_text_input_enable(ir.active);
}

/* --- the keyboard ------------------------------------------------------------------------- */

/* a keyboard of the input method's own: it types, its keys never go back to it */
static bool from_input_method(struct wlr_keyboard *kb)
{
	struct wlr_virtual_keyboard_v1 *vk = wlr_input_device_get_virtual_keyboard(&kb->base);

	return vk && ir.im && wl_resource_get_client(vk->resource) == wl_resource_get_client(ir.im->resource);
}

bool imrelay_key(struct wlr_keyboard *kb, struct wlr_keyboard_key_event *event)
{
	if (ir.grab == NULL || from_input_method(kb))
		return false;
	wlr_input_method_keyboard_grab_v2_set_keyboard(ir.grab, kb);
	wlr_input_method_keyboard_grab_v2_send_key(ir.grab, event->time_msec, event->keycode, event->state);
	return true;
}

bool imrelay_modifiers(struct wlr_keyboard *kb, struct wlr_keyboard_modifiers *modifiers)
{
	if (ir.grab == NULL || from_input_method(kb))
		return false;
	wlr_input_method_keyboard_grab_v2_set_keyboard(ir.grab, kb);
	wlr_input_method_keyboard_grab_v2_send_modifiers(ir.grab, modifiers);
	return true;
}

/* a virtual keyboard's keys: to the focused program, only from the input method's client */
static void vk_key(struct wl_listener *listener, void *data)
{
	struct ir_vkbd *v = wl_container_of(listener, v, key);
	struct wlr_keyboard_key_event *event = data;

	if (!v->vk->has_keymap || !from_input_method(&v->vk->keyboard))
		return;
	wlr_seat_set_keyboard(ir.server->seat, &v->vk->keyboard);
	wlr_seat_keyboard_notify_key(ir.server->seat, event->time_msec, event->keycode, event->state);
}

static void vk_modifiers(struct wl_listener *listener, void *data)
{
	struct ir_vkbd *v = wl_container_of(listener, v, modifiers);

	(void)data;
	if (!v->vk->has_keymap || !from_input_method(&v->vk->keyboard))
		return;
	wlr_seat_set_keyboard(ir.server->seat, &v->vk->keyboard);
	wlr_seat_keyboard_notify_modifiers(ir.server->seat, &v->vk->keyboard.modifiers);
}

static void vk_destroy(struct wl_listener *listener, void *data)
{
	struct ir_vkbd *v = wl_container_of(listener, v, destroy);

	(void)data;
	wl_list_remove(&v->key.link);
	wl_list_remove(&v->modifiers.link);
	wl_list_remove(&v->destroy.link);
	wl_list_remove(&v->link);
	free(v);
}

static void new_virtual_keyboard(struct wl_listener *listener, void *data)
{
	struct wlr_virtual_keyboard_v1 *vk = data;
	struct ir_vkbd *v = calloc(1, sizeof(*v));

	(void)listener;
	if (v == NULL)
		return;
	v->vk = vk;
	v->key.notify = vk_key;
	wl_signal_add(&vk->keyboard.events.key, &v->key);
	v->modifiers.notify = vk_modifiers;
	wl_signal_add(&vk->keyboard.events.modifiers, &v->modifiers);
	v->destroy.notify = vk_destroy;
	wl_signal_add(&vk->keyboard.base.events.destroy, &v->destroy);
	wl_list_insert(&ir.vkbds, &v->link);
}

/* --- setup ------------------------------------------------------------------------------- */

void imrelay_init(struct wm_server *server)
{
	ir.server = server;
	wl_list_init(&ir.popups);
	wl_list_init(&ir.vkbds);
	ir.manager = wlr_input_method_manager_v2_create(server->display);
	ir.newIM.notify = new_input_method;
	wl_signal_add(&ir.manager->events.new_input_method, &ir.newIM);
	ir.vkManager = wlr_virtual_keyboard_manager_v1_create(server->display);
	ir.newVK.notify = new_virtual_keyboard;
	wl_signal_add(&ir.vkManager->events.new_virtual_keyboard, &ir.newVK);
}

/* wlroots wants every listener gone before its objects */
void imrelay_finish(void)
{
	struct ir_popup *p, *pt;
	struct ir_vkbd *v, *vt;

	if (ir.server == NULL)
		return;
	wl_list_for_each_safe(p, pt, &ir.popups, link)
		popup_destroy(&p->destroy, NULL);
	wl_list_for_each_safe(v, vt, &ir.vkbds, link)
		vk_destroy(&v->destroy, NULL);
	if (ir.grab)
		wl_list_remove(&ir.grabDestroy.link);
	if (ir.im) {
		wl_list_remove(&ir.imCommit.link);
		wl_list_remove(&ir.imGrab.link);
		wl_list_remove(&ir.imPopup.link);
		wl_list_remove(&ir.imDestroy.link);
	}
	wl_list_remove(&ir.newIM.link);
	wl_list_remove(&ir.newVK.link);
	ir.server = NULL;
}
