/*
 * waymaker.h -- the compositor
 *
 * The Wayland layer, in C99 on wlroots: the server, its outputs, its
 * inputs and its views are structs, their functions take the struct,
 * listeners stay as wlroots wants them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_H
#define WAYMAKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <xkbcommon/xkbcommon.h>

enum cursor_mode {
	CURSOR_PASSTHROUGH,
	CURSOR_MOVE,
	CURSOR_RESIZE
};

/* where a window dragged to an edge or a corner of the screen goes (snap.c) */
enum snap_zone {
	SNAP_NONE,
	SNAP_MAXIMIZE,	/* the top edge */
	SNAP_LEFT,
	SNAP_RIGHT,
	SNAP_TOP_LEFT,
	SNAP_TOP_RIGHT,
	SNAP_BOTTOM_LEFT,
	SNAP_BOTTOM_RIGHT,
	/* from the keyboard only (Window Maker's THMaximizeKey ... MaximusKey) */
	SNAP_TOP,	/* the top half */
	SNAP_BOTTOM,
	SNAP_HMAX,	/* as wide as the screen, its height kept */
	SNAP_VMAX,	/* as tall as the screen, its width kept */
	SNAP_MAXIMUS	/* the free space around it, up to the other windows */
};

struct wm_view;
struct wlr_xwayland;
struct wlr_xwayland_surface;

/* Alt+Tab (switcher.c) */
struct wm_switcher {
	bool active;
	uint32_t modifier;	/* the modifier held: letting it go chooses */
	struct wm_view **views;	/* in the order they were last used */
	int count, selected;
	struct wlr_scene_rect *dim;	/* darkens the windows behind the chosen one */
	struct wm_view *lifted;	/* the chosen one, over everything in the overlay while chosen */
	struct wlr_scene_tree *lifted_from;	/* its level (or the fullscreen one) to go back to */
	struct wlr_scene_buffer *panel;
	struct wl_event_source *timer;	/* the fade in */
	int step;
};

struct wm_server {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_scene_rect *background;	/* WorkspaceBack, under everything */
	struct wlr_scene_tree *backdrop;	/* a gradient or an image of WorkspaceBack, over it */
	struct wlr_scene_tree *windows_bottom;	/* the Sunken level: "Keep at bottom" */
	struct wlr_scene_tree *icons;	/* the appicons of the icon yard: under the windows unless NoWindowOverIcons */
	struct wlr_scene_tree *menus_low;	/* torn off menus lowered under the windows */
	struct wlr_scene_tree *windows;	/* Window Maker's Normal level */
	struct wlr_scene_tree *windows_top;	/* the Floating level: "Keep on top" */
	struct wlr_scene_tree *dock;	/* the Dock and the appicons, over the windows */
	struct wlr_scene_tree *fullscreen;	/* fullscreen windows: over the Dock and the Clip, under the menus */
	struct wlr_scene_tree *menus;	/* libwings surfaces: menus, panels (embed.c) */
	struct wlr_scene_tree *overlay;	/* over every window: the switch panel */
	struct wlr_scene_tree *layers[4];	/* wlr-layer-shell: background, bottom, top, overlay (layer.c) */
	struct wm_switcher switcher;
	bool nested;	/* running as a window of another desktop */
	bool greeter;	/* --greeter: the compositor of the login screen (wdm), its one program */
	pid_t greeter_pid;	/* that program: when it ends, so does Waymaker */
	struct wm_view *greeter_view;	/* its first window, the login screen's: the keyboard stays there */

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;	/* wm_output.link */
	struct wl_listener new_output;
	struct wl_listener backend_destroy;	/* nested: the host desktop went away */
	struct wl_listener session_destroy;	/* the seat lost (seatd hung up): the session gone */

	struct wlr_compositor *compositor;
	struct wlr_xdg_shell *xdg_shell;
	struct wlr_xwayland *xwayland;	/* X11 programs (xwayland.c); NULL without Xwayland */
	struct wl_listener xwayland_ready;
	struct wl_listener new_xwayland_surface;
	struct wlr_scene_tree *unmanaged;	/* X11 override redirect windows: menus, tooltips, drags */
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_listener new_decoration;
	struct wlr_server_decoration_manager *kde_decorations;	/* org_kde_kwin_server_decoration: GTK 3 and 4 */
	struct wl_listener new_kde_decoration;
	struct wl_listener request_activate;	/* xdg-activation */
	struct wl_listener set_toplevel_icon;	/* xdg-toplevel-icon */
	struct wl_listener set_toplevel_tag;	/* xdg-toplevel-tag: wm_view.tag */
	struct wlr_keyboard_shortcuts_inhibit_manager_v1 *inhibit;	/* WPrefs capturing a key */
	struct wl_listener new_inhibitor;
	struct wl_list views;	/* wm_view.link, front to back */
	int cascade;

	struct wlr_seat *seat;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wl_list keyboards;
	struct wl_listener new_input;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;
	struct wl_listener request_set_cursor;
	struct wl_listener request_set_shape;
	struct wl_listener request_set_selection;
	struct wl_listener request_set_primary_selection;
	struct wl_listener request_start_drag;	/* drag and drop between clients, and onto the dock */
	struct wl_listener start_drag;
	struct wl_listener drag_icon_destroy;
	struct wlr_scene_tree *drag_icon;	/* follows the pointer while dragging */
	struct wl_listener drag_icon_commit;
	int drag_dx, drag_dy;	/* the hotspot: the icon surface's offsets, added up */
	double implicit_x, implicit_y;	/* the layout position of the surface a button went down on */
	bool selecting;	/* SelectWindows: a rectangle drawn on the workspace */
	double select_x, select_y;
	bool capture_pending;	/* PartialCaptureKey: the next drag on the screen is captured (keys.c) */
	bool selecting_capture;	/* the rectangle drawn now is that one */
	uint32_t swallowed_button;	/* IgnoreFocusClick: the release of the click that focused, not sent */
	struct wm_view *placing;	/* WindowPlacement manual: follows the pointer until a click */

	enum cursor_mode grab_mode;
	struct wm_view *grabbed_view;
	double grab_x, grab_y;
	struct wlr_box grab_geobox;
	uint32_t resize_edges;
	bool grab_restore;	/* a maximized, fullscreen or tiled window: restored once dragged far enough */
	bool grab_loosen;	/* moved: no longer told it is arranged once it really goes (but one of a group) */
	double grab_start_x, grab_start_y;
	uint32_t title_click_time;	/* double clicks on title bars */
	struct wm_view *title_click_view;
	double title_click_x, title_click_y;	/* where the first click was: the window it turned may have slid away */
	struct wm_view *button_view;	/* a frame button is held on it */

	uint32_t modifier;	/* Mod of the key bindings (ModifierKey): WLR_MODIFIER_LOGO, _ALT or _CTRL */
	uint32_t mouse_modifier;	/* held to move and resize windows with the mouse (MouseModifierKey; empty: Mod) */
	uint32_t session_modifier;	/* the one of the session (Alt, --mod): ModifierKey empty */
	const char *terminal;	/* --terminal; NULL: the person's choice (session_terminal) */
	int output_width, output_height;	/* nested window size */
	const char *screenshot;	/* --screenshot: a PNG of the first output, then quit */
	int screenshot_delay;	/* ms after the start */
	struct timespec started;
};

struct wm_output {
	struct wl_list link;
	struct wm_server *server;
	struct wlr_output *wlr_output;
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
	struct wl_listener commit;
	struct wlr_buffer *shown;	/* the picture on the screen, drawn by the renderer: sent again when nothing changed */
	struct wlr_box usable;	/* the box without the panels' exclusive zones (layer.c) */
	struct wlr_box placed;	/* where it was when the windows were last placed on it (output.c); empty: nowhere */
	struct wl_global *seen_global;	/* its wl_output global when last looked (output.c) */
	unsigned global_seq;	/* the look that found it (track_globals): the primary one's the first */
	bool blanked;	/* turned off by idle.c, on again at the next touch of a key */
	bool lid_off;	/* the laptop's panel under its closed lid (lid.c, output.c) */
	bool unset;	/* never turned on: the session was not shown yet (started on another terminal) */
	struct wlr_box planned;	/* unset: where and how large it will be (output_plan); empty: it stays off */
	struct wlr_output_mode *planned_mode;
	float planned_scale;
	bool planned_kept;	/* planned_mode is the one on the screen now (the login screen's) */
};

/* the attributes of a window (attributes.c, Window Maker's WMWindowAttributes) */
enum { ATTR_NO_TITLEBAR, ATTR_NO_RESIZEBAR, ATTR_NO_BORDER, ATTR_NO_APPICON, ATTR_COUNT };

/* a window as its session kept it (toplevelsession.c) */
struct toplevel_state {
	struct wlr_box box;	/* the scene node's position and the window's size, as wm_view.saved */
	bool maximized;
	int workspace;
	bool omnipresent;	/* on every workspace */
	bool minimized;	/* miniaturized: to its icon at once */
};

struct wm_view {
	int last_width, last_height;	/* its size at the last commit: grown past the output, moved back inside */
	struct wl_list link;
	struct wm_server *server;
	struct wlr_xdg_toplevel *toplevel;	/* an xdg-shell window; NULL for an X11 one */
	struct wlr_xwayland_surface *xsurface;	/* an X11 window (xwayland.c); NULL for an xdg-shell one */
	struct wlr_scene_tree *scene_tree;	/* the frame: at its top left corner */
	struct wlr_scene_tree *content;	/* the client's surfaces, under the title bar */
	struct wlr_ext_foreign_toplevel_handle_v1 *ext_handle;	/* the window to capture (shot.c) */
	struct wlr_scene_buffer *title, *resizebar;	/* drawn by libwings */
	struct wlr_scene_rect *sides[4];	/* the frame's sides along the window, outside it: left, right; a
					 * selected maximized window's bottom too (inside it); a selected
					 * window drawing its own frame: its outline inside it, the top too */
	bool sides_over;	/* selected: the sides grown inward, over the window (frame.c) */
	struct wlr_scene_tree *shadow;	/* the soft look: under the frame, its pieces around it (WindowShadow) */
	struct wlr_scene_buffer *shadow_piece[8];
	int shadow_set;	/* the pieces shown: 0 none, 1 an unfocused window's, 2 the focused one's */
	unsigned shadow_gen;	/* of the cache they came from */
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wlr_server_decoration *kde_decoration;	/* when the client speaks KDE's protocol instead */
	bool ssd;	/* the frame is ours */
	char *tag;	/* xdg-toplevel-tag: what the window is to its program ('settings'), a key of its attributes */
	bool attr[ATTR_COUNT];	/* WMWindowAttributes (attributes.c): ATTR_* */
	bool attr_loaded;
	int frame_width;
	struct wlr_box saved;	/* frame position and window size before maximizing */
	struct {	/* sent to another monitor as its own went away: back once that one is (output.c) */
		char output[256];	/* its own monitor's identity; empty: on it */
		char on[256];	/* the monitor it was sent to; empty: there was none */
		int x, y;	/* its place in its own monitor */
		int width, height;	/* the window's size there */
		struct wlr_box saved;	/* as saved, from the monitor's corner */
	} home;
	bool refit;	/* on another monitor or one resized: to be brought whole into it (output.c) */
	bool maximized, fullscreen, minimized, focused, mapped;
	bool shaded;	/* only the title bar */
	bool move_on_map;	/* asked to be moved before it was shown (a torn off menu): under the pointer */
	bool revealing;	/* back from its icon: hidden until the outline gets there (effects.c) */
	enum snap_zone tile;	/* tiled to a half or a quarter of the screen (snap.c); saved keeps the size before */
	struct {	/* the shade animation (ShadeSpeed): the window rolled up or down under the title */
		bool running;
		int shown;	/* the pixels of the window showing now */
		struct timespec started;
		struct wl_event_source *timer;
	} shading;
	int level;	/* -1 kept at bottom, 0 normal, 1 kept on top */
	unsigned order;	/* when it was first mapped: the window list keeps that order */
	struct wlr_box geometry;	/* the window geometry as used (view_geometry) */
	int workspace;	/* where it shows */
	bool omnipresent;	/* on every workspace */
	bool selected;	/* Window Maker's Select: moved and acted on together */
	uint64_t session_key;	/* the name its program gave it in a session (toplevelsession.c); 0: none */
	bool restored_place;	/* restored by its session: shown at restored's place */
	bool restored_workspace;	/* restored by its session: shown on restored_state's workspace */
	struct toplevel_state restored_state;
	int hover_buttons;	/* the title bar button under the pointer (WMDecoButton*), 0: none */
	int pressed_button;	/* WMDecoButton* held down */
	struct {	/* a resize with the pointer (xdg-shell): one configure at a time */
		uint32_t serial;	/* of the last size sent */
		bool queued;	/* a newer size waits for the client to draw that one */
		bool following;	/* the frame placed from the size the client drew */
		uint32_t edges;	/* the edges dragged: the opposite ones stay */
		struct wlr_box anchor;	/* the window geometry at the start, in the layout */
		struct wlr_box want;	/* the size wanted last */
	} rz;
	/* sliding to a new place (an arrangement turned, ArrangeAnimationTime): only the frame moves,
	 * the client draws nothing for it */
	struct {
		bool active;
		int fx, fy, tx, ty;	/* from, to: the scene node's place */
		struct timespec started;
	} slide;
	struct {	/* what the frame buffers show */
		bool valid, focused, maximized, selected, fixed;
		int group;	/* the selection color of its group */
		int width, pressed, hover;
		char *title;
	} painted;
	struct wl_listener set_title;
	struct wl_listener deco_request_mode;
	struct wl_listener deco_destroy;
	struct wl_listener kde_deco_mode;
	struct wl_listener kde_deco_destroy;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
	struct wl_listener request_minimize;
	struct {	/* an X11 window's (xwayland.c) */
		bool unmanaged;	/* override redirect: placed by the client, no frame */
		bool keep_position;	/* the client placed it (USPosition, PPosition) */
		bool mapped_unmanaged;
		struct wlr_scene_tree *surface_tree;	/* its surfaces while mapped, in content (or tree) */
		struct wlr_scene_tree *tree;	/* unmanaged: its place in server->unmanaged */
		int want_width, want_height;	/* the size asked of the client */
		struct wlr_box sent;	/* the last configure sent: x, y in the layout */
		struct wl_listener associate;
		struct wl_listener dissociate;
		struct wl_listener request_configure;
		struct wl_listener request_activate;
		struct wl_listener set_class;
		struct wl_listener set_decorations;
		struct wl_listener set_geometry;
	} x;
};

struct wm_keyboard {
	struct wl_list link;
	struct wm_server *server;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
	/*
	 * A keyboard whose top row is no F keys (the kernel gives its
	 * function_row_physmap): Super + 1 ... = are F1 ... F12.
	 * fkeys: what each of 1 ... = held that way became (0: nothing, > 0 the
	 * F key the client got, < 0 one the compositor took); fkeys_held: how many
	 * are held, the client not seeing Super meanwhile.
	 */
	bool function_row;
	int fkeys[12];
	int fkeys_held;
	uint32_t vt_key;	/* the key of Control+Alt+F<n> held: its release is ours (0: none) */
};

/* output.c */
void output_init(struct wm_server *server);
/* the Displays preference on the monitors (WPrefs); what is on the screen written for it */
void displays_apply(struct wm_server *server);
void displays_set_socket(const char *socket);
/* wlr-output-management-unstable-v1: wlr-randr, kanshi */
void displays_init(struct wm_server *server);
bool output_save_screenshot(struct wm_server *server, const char *path);
bool output_capture(struct wm_server *server, const struct wlr_box *box, const char *path);
struct wm_output *output_primary(struct wm_server *server);
void output_id(struct wlr_output *o, char *buf, size_t size);	/* the hardware identity: make, model, serial */
bool output_named(struct wlr_output *o, const char *value);	/* by that identity or by its connector */

/* frame.c */
void frame_init(struct wm_server *server);
void frame_decoration_init(struct wm_server *server);
void frame_apply_decoration_mode(struct wm_view *view);
/* its frame as its attributes and its program want it now: drawn again, the window placed in it */
void view_frame_changed(struct wm_view *view);

/* attributes.c */
void attributes_load(struct wm_view *view);	/* read for a window as it opens */
bool attributes_bare(struct wm_view *view);	/* no title bar, resize bar nor sides: no frame */
bool attributes_no_appicon(struct wm_view *view);	/* NoAppIcon: no icon of its application in the docks */
void attributes_set(struct wm_view *view, int which, bool on);	/* for its class, kept */
bool xwayland_wants_frame(struct wm_view *view);
bool xwayland_app_window(struct wm_view *view);	/* not a splash, dock, notification...: an application's icon */
void frame_forget_decorations(struct wm_view *view);
void frame_update(struct wm_view *view);
void frame_sides(struct wm_view *view, int height, int rh);
int frame_bottom_height(struct wm_view *view);	/* under the window, shown or not: the resize bar, or a border (one size) */
int frame_side_width(struct wm_view *view);
int frame_title_height(struct wm_view *view);
int frame_resize_height(struct wm_view *view);
int frame_area_at(struct wm_view *view, double lx, double ly);
bool frame_repaints_on_hover(void);
struct wlr_buffer *frame_switcher_buffer(struct wm_view **views, int count, int selected, int max_width,
					 int *width, int *height);
struct W_Screen *frame_screen(void);
struct wlr_buffer *frame_buffer_new(int width, int height, uint32_t **pixels, size_t *stride);
struct wlr_buffer *frame_buffer_from_pixels(const uint32_t *pixels, int width, int height, size_t stride);
struct wlr_buffer *frame_tile_buffer(const char *icon, int flags, int size);
/* a picture drawn by libwings: width x height, painted by paint (the virtual keyboard) */
struct W_Screen;
struct wlr_buffer *frame_paint_buffer(int width, int height,
				      void (*paint)(struct W_Screen *scr, uint32_t *pixels, size_t stride, void *data),
				      void *data);
struct wlr_buffer *frame_clip_buffer(int current, int count, const char *name, int pushed, int flags, int size);
void frame_tiles_forget(void);
void frame_palette_changed(void);
struct RImage;
struct W_Pixmap;
/* xdg-toplevel-icon-v1: the icon a program gives the windows of app_id (name and image NULL: none; image taken) */
void frame_set_client_icon(const char *app_id, const char *name, struct RImage *image);
struct W_Pixmap *frame_client_icon(const char *app_id, int size);
struct RImage *frame_image_from_pixels(const void *data, int width, int height, size_t stride, uint32_t format);
bool frame_save_png(const void *data, int width, int height, size_t stride, uint32_t format, const char *path);

/* view.c */
struct wm_view *view_from_toplevel(struct wlr_xdg_toplevel *toplevel);
/* what xdg-shell and X11 windows both have */
struct wlr_surface *view_surface(struct wm_view *view);
const char *view_app_id(struct wm_view *view);	/* xdg app_id, the class of WM_CLASS */
const char *view_title(struct wm_view *view);
struct wm_view *view_parent(struct wm_view *view);	/* the window a dialog belongs to */
/* one size only (its smallest and largest the same): never resized, maximized nor tiled */
bool view_fixed_size(struct wm_view *view);
struct wl_client *view_client(struct wm_view *view);
void view_set_size(struct wm_view *view, int width, int height);	/* 0, 0: the client picks */
/* a resize with the pointer: the geometry box wanted, sent once the client drew the last one */
void view_resize_to(struct wm_view *view, const struct wlr_box *want);
void view_place_sized(struct wm_view *view, int x, int y, int width, int height, bool slide);	/* moved once it draws that size; slide: there smoothly */
void view_shift(struct wm_view *view, int dx, int dy);	/* its monitor moved in the layout: it with it */
void view_placed(struct wm_view *view, int *x, int *y);	/* where it is, or goes once drawn */
void view_settle_place(struct wm_view *view);	/* the place asked now, its size drawn or not */
void view_resize_done(struct wm_view *view);	/* the button let go: the last size wanted sent */
void view_set_activated(struct wm_view *view, bool activated);
void view_set_resizing(struct wm_view *view, bool resizing);
void view_close(struct wm_view *view);
/* the parts xwayland.c shares with xdg-shell windows */
void view_mapped(struct wm_view *view);
void view_unmapped(struct wm_view *view);
void view_destroyed(struct wm_view *view);
void view_set_maximized(struct wm_view *view, bool maximized);
void view_set_fullscreen(struct wm_view *view, bool fullscreen);
void view_begin_client_grab(struct wm_view *view, enum cursor_mode mode, uint32_t edges);
struct wlr_box *view_geometry(struct wm_view *view);
struct wm_view *view_frame_at(struct wm_server *server, double lx, double ly);
void view_toggle_maximized(struct wm_view *view);
void view_arrange_maximized(struct wm_server *server);
void view_arrange_fullscreen(struct wm_server *server);	/* the monitors changed: fullscreen windows fill theirs again */
void view_arrange_omnipresent(struct wm_server *server);	/* only those on every workspace */
void view_rearrange(struct wm_view *view);	/* a maximized or tiled one: its room again */
void view_minimize(struct wm_view *view);
void view_restore(struct wm_view *view);
void view_toggle_fullscreen(struct wm_view *view);
void view_zone_box(enum snap_zone zone, const struct wlr_box *area, struct wlr_box *out);
void view_tile(struct wm_view *view, enum snap_zone zone, const struct wlr_box *area);
void view_untile(struct wm_view *view);
void view_toggle_tile(struct wm_view *view, enum snap_zone zone);
void view_center(struct wm_view *view);
void view_set_arranged(struct wm_view *view, bool arranged);	/* arrange.c: tiled to its client, no zone */
void view_raise(struct wm_view *view);
void view_lower(struct wm_view *view);
void view_raise_lower(struct wm_view *view);
void view_drag_restore(struct wm_view *view);
struct wlr_box view_frame_box(struct wm_view *view);
void view_set_shaded(struct wm_view *view, bool shaded);
void view_shade_frame(struct wm_view *view);
void view_set_level(struct wm_view *view, int level);
bool view_fullscreen_at(struct wm_server *server, double lx, double ly);
void view_activate(struct wm_view *view);
void view_init(struct wm_server *server);
void view_activation_init(struct wm_server *server);
/* an xdg-activation token for a program started from here: new string, NULL when none */
char *view_launch_token(void);
int view_launches_pending(void);	/* launches from here whose window has not handed back its token */
void view_focus(struct wm_view *view, struct wlr_surface *surface);
void view_focus_in_place(struct wm_view *view);
/* a menu of another program (xdg_popup grab) closes: the focus or a click goes elsewhere */
void view_end_popup_grab(struct wlr_seat *seat, struct wlr_surface *next);
struct wm_view *view_at(struct wm_server *server, double lx, double ly, struct wlr_surface **surface,
			double *sx, double *sy);
/* view_at, and else (framed) the window whose title or resize bar is there: one look at the scene */
struct wm_view *view_hit(struct wm_server *server, double lx, double ly, struct wlr_surface **surface,
			 double *sx, double *sy, struct wm_view **framed);
void view_begin_interactive(struct wm_view *view, enum cursor_mode mode, uint32_t edges);
void view_cycle(struct wm_server *server);
void view_close_focused(struct wm_server *server);

/* xwayland.c -- X11 programs through Xwayland */
void xwayland_init(struct wm_server *server);
void xwayland_finish(struct wm_server *server);
void xwayland_configure(struct wm_view *view);	/* its X window where the frame is */
void xwayland_sync(struct wm_server *server);	/* every X window where its frame is (moved frames) */
void xwayland_activate(struct wm_view *view, bool activated);
void xwayland_apply_cursor(struct wm_server *server);	/* the pointer of the X11 programs, of the theme now */
void xwayland_set_state(struct wm_view *view);	/* _NET_WM_STATE from maximized, fullscreen, minimized */

/* input.c */
void input_init(struct wm_server *server);
void input_add_device(struct wm_server *server, struct wlr_input_device *device);

/* embed.c: the embedded backend of libwings */
/* the event types of libwings (WINGs.h, X values) for embed_pointer() */
#define PRESS_EVENT 4
#define RELEASE_EVENT 5
#define MOTION_EVENT 6
struct W_Screen *embed_create_screen(struct wm_server *server);
void embed_output_changed(void);
void embed_run(void);
bool embed_has_grab(void);
bool embed_pointer(int type, uint32_t code, uint32_t time);
bool embed_axis(bool vertical, double delta);
bool embed_key(xkb_keysym_t sym, const char *text, bool pressed, uint32_t mods, uint32_t time);

/* rootmenu.c */
void rootmenu_init(struct wm_server *server);
void rootmenu_open(struct wm_server *server, int x, int y, bool keyboard);
/* beside a tile, on that side of it (EDGE_LEFT...; EDGE_NONE: the roomiest) */
void rootmenu_open_beside(struct wm_server *server, const struct wlr_box *tile, int side);
/* any menu beside a tile, as the root menu: false when the tile is on no monitor */
struct W_Menu;
bool menu_popup_beside(struct wm_server *server, struct W_Menu *menu, const struct wlr_box *tile, int side);
void menu_origin(struct wm_server *server, int px, int py, int w, int h, int *x, int *y);
void rootmenu_restore(struct wm_server *server);
void rootmenu_save(struct wm_server *server);
void rootmenu_reload(void);
bool rootmenu_shortcut(struct wm_server *server, uint32_t mods, xkb_keysym_t sym);
bool rootmenu_custom_shortcut(struct wm_server *server, uint32_t mods, xkb_keysym_t sym);
void rootmenu_run(const char *command, const char *parameter);

/* shot.c -- what a screenshot program asks (wmshot): areas, windows, on the session bus */
/* its state, before the backend starts (the pointer and the keys ask it from the first event);
 * then the bus, once the session's is decided */
void shot_init(struct wm_server *server);
void shot_bus_init(void);
void shot_finish(void);
bool shot_choosing(void);
bool shot_key(xkb_keysym_t sym);
bool shot_button(bool pressed);
bool shot_area(const struct wlr_box *box);
/* the rectangle of a capture as it is dragged: its size shown beside it (x1 < x0: gone) */
void shot_area_drawn(int x0, int y0, int x1, int y1);
/* the rectangle let go, adjusted by its handles before it is taken: true when it took the event */
bool shot_area_motion(void);
bool shot_area_button(bool pressed, uint32_t time);
/* a choice being made: the pointer a crosshair over everything, the windows not seeing it */
bool shot_pointer(void);
/* the windows as ext-foreign-toplevel-list shows them, each one capturable alone (covered,
 * on another workspace) through ext-image-copy-capture */
void shot_view_mapped(struct wm_view *view);
void shot_view_unmapped(struct wm_view *view);

/* arrange.c -- the windows of a screen put in order together */
enum arrange_mode { ARRANGE_CASCADE, ARRANGE_GRID, ARRANGE_SIDE_BY_SIDE, ARRANGE_STACKED };
void arrange_windows(struct wm_server *server, struct wm_view *focused, enum arrange_mode mode);
void arrange_select_all(struct wm_server *server, struct wm_view *focused);
/* the groups as the menus show them (winmenu.c): as many as there are */
struct arrange_group {
	int id;	/* for arrange_choose_group, its number in the menus (id + 1) */
	enum arrange_mode mode;
	int color;	/* its selection color (WMDecorationGroupColor) */
	int count;	/* its windows */
	bool current;	/* the one windows are added to */
};
int arrange_groups(struct wm_server *server, struct wm_view *focused, struct arrange_group *out, int max);	/* how many */
void arrange_choose_group(struct wm_server *server, int id);	/* windows added to it now; its front window focused */
int arrange_current_group(struct wm_server *server, struct wm_view *focused);	/* its id; -1: no group */
bool arrange_can_add(struct wm_server *server, struct wm_view *view);	/* a current group it is not in */
bool arrange_add(struct wm_server *server, struct wm_view *view);	/* into the current group, selected */
bool arrange_remove(struct wm_view *view);	/* out of its group, deselected, back where it was */
bool arrange_can_remove(struct wm_view *view);	/* of a group, or selected for the next one */
bool arrange_screen_selected(struct wm_server *server, struct wm_view *focused);	/* its monitor's windows of no group */
void arrange_select_screen(struct wm_server *server, struct wm_view *focused, bool select);
enum arrange_direction { ARRANGE_LEFT, ARRANGE_RIGHT, ARRANGE_UP, ARRANGE_DOWN };
bool arrange_rotate(struct wm_server *server, struct wm_view *focused, bool back);	/* back: the other way; false: no group */
bool arrange_move(struct wm_server *server, struct wm_view *focused, enum arrange_direction dir);	/* false: of no grid */
bool arrange_resize(struct wm_server *server, struct wm_view *focused, bool grow);	/* a cascade whole; false: of no group */
void arrange_grid_side(struct wm_server *server, struct wm_view *focused);	/* the grid's larger windows to the next side */
bool arrange_together(struct wm_view *a, struct wm_view *b);	/* the selection carries them together: one group, or none */
bool arrange_raise_group(struct wm_view *view);	/* one of a group raised: the whole group in front */
int arrange_group_color(struct wm_view *view);	/* its group's selection color (WMDecoration.group), 0: none */
void arrange_shuffle_colors(struct wm_view *focused);	/* ShuffleGroupColorsKey: its group another color, none twice */
void arrange_grab_begin(struct wm_view *view);	/* the cascade follows a window dragged or resized */
bool arrange_grabbing(struct wm_view *view);
bool arrange_grouped(struct wm_view *view);	/* one of a group still as it was arranged */
bool arrange_group_area(struct wm_view *view, struct wlr_box *area);	/* the room its group was arranged in; false: in none */
void arrange_area_changed(struct wm_server *server);	/* the room changed (Dock, panels): each group fills the new one */
void arrange_grab_moved(struct wm_view *view, int dx, int dy);
void arrange_grab_resized(struct wm_view *view, const struct wlr_box *geo);
void arrange_grab_end(void);
bool arrange_grid_grab(struct wm_view *view);	/* the grid held: its window alone moves, resized here */
void arrange_leader_drawn(struct wm_view *view);
void arrange_view_gone(struct wm_view *view);
void arrange_view_created(struct wm_view *view);	/* its first commit: the place its program's last window left waits for it */
bool arrange_view_mapped(struct wm_view *view);	/* shown: to that place in the group; false: placed as any other */
void arrange_view_destroyed(struct wm_view *view);
void arrange_view_minimized(struct wm_view *view);	/* miniaturized or back: its group closes up, or makes room */
bool arrange_view_fullscreen(struct wm_view *view);	/* out of fullscreen: back to its place in its group */
bool arrange_toggle_maximized(struct wm_view *view);	/* one of a cascade group: the whole cascade fills the room */

/* keys.c -- the rest of Window Maker's key shortcuts */
bool keys_shortcut(struct wm_server *server, struct wm_view *focused, uint32_t mods, xkb_keysym_t sym);
bool keys_capturing(void);
bool keys_capture(struct wm_server *server, uint32_t mods, xkb_keysym_t sym);
void keys_view_gone(struct wm_view *view);
void keys_focus_step(struct wm_server *server, int direction);
void keys_capture_box(struct wm_server *server, const struct wlr_box *box);

/* moveresize.c -- OpaqueMove, OpaqueResize, MoveDisplay, ResizeDisplay, EdgeResistance, ResizeIncrement */
void moveresize_resist(struct wm_server *server, struct wm_view *view, int *x, int *y);
bool moveresize_move(struct wm_server *server, struct wm_view *view, int x, int y);
bool moveresize_resize(struct wm_server *server, struct wm_view *view, const struct wlr_box *geo);
void moveresize_end(struct wm_server *server);
void moveresize_view_gone(struct wm_view *view);
bool moveresize_wheel(struct wm_view *view, double delta);
void moveresize_outline(struct wm_server *server, const struct wlr_box *frame);

/* hotcorners.c -- HotCorners, HotCornerDelay, HotCornerEdge, HotCornerMonitors, HotCornerActions */
void hotcorners_motion(struct wm_server *server);
/* the pointer held in a hot corner on the edge between two monitors (relative motion) */
void hotcorners_resist(struct wm_server *server, double *dx, double *dy);

/* session.c -- SaveSessionOnExit, SAVE_SESSION, CLEAR_SESSION */
void session_save(struct wm_server *server);
void session_clear(void);
struct WMAlertPanel;
void session_leave_switch(struct WMAlertPanel *panel);	/* "Save the session" in a panel asking before leaving */
void session_leaving(struct wm_server *server, struct WMAlertPanel *panel);	/* that panel confirmed */
void session_save_on_exit(struct wm_server *server);
void session_restore(void);

/* defaults.c: the Waymaker domain (WPrefs) */
void defaults_init(struct wm_server *server);
void defaults_greeter(void);	/* --greeter: the login screen's fixed preferences */
void defaults_reload(void);
struct W_PropList;
struct W_PropList *defaults_get(const char *key);
const char *defaults_string(const char *key, const char *fallback);
bool defaults_bool(const char *key, bool fallback);
int defaults_int(const char *key, int fallback);
void defaults_set(const char *key, const char *value);
void defaults_set_plist(const char *key, struct W_PropList *value);	/* as defaults_set, a property list */
void defaults_store(const char *key, const char *value);
bool defaults_parse_key(struct wm_server *server, const char *text, uint32_t *mods, xkb_keysym_t *sym);
bool defaults_key_matches(struct wm_server *server, const char *text, uint32_t mods, xkb_keysym_t sym);
void defaults_key_label(struct wm_server *server, const char *text, char *buf, size_t size);
bool defaults_binding(struct wm_server *server, const char *name, const char *fallback, uint32_t mods,
		      xkb_keysym_t sym);

/* the preferences applied when they change (defaults.c watches the file) */
void preferences_init(struct wm_server *server);
void preferences_apply(struct wm_server *server);
void background_apply(struct wm_server *server);
bool background_ready(void);	/* the pictures made: nothing being made */
bool output_planned_box(struct wm_server *server, struct wlr_output *wanted, struct wlr_box *box);	/* no monitor on yet: where a fullscreen window will be */
void output_plan(struct wm_server *server);
void output_startup_done(struct wm_server *server);
void session_logout(struct wm_server *server);
void output_finish(void);
bool output_coming(struct wm_output *o, struct wlr_box *box);	/* about to come on (its first frame being made): its box */	/* before the backend and its session are destroyed */	/* Exit: under wdm the login screen shown first, then we end */	/* the backend started: the monitors on with their background */	/* the monitors not on yet: where and how large they will be */
void output_background_ready(struct wm_server *server);	/* background.c: the pictures are there */
void input_apply_mouse(struct wm_server *server);
void input_pointer_refresh(struct wm_server *server);	/* the windows moved under a pointer that did not */
double input_swipe2_scroll(struct wlr_pointer *pointer, bool *natural);	/* 0: a swipe of two is no scrolling */
void input_apply_keyboard(struct wm_server *server);
bool input_edge_flip(struct wm_server *server);
void input_set_cursor(struct wm_server *server, const char *name);	/* by name, only when another */
const char *input_cursor_name(void);	/* NULL: the client's own image */
bool input_cursor_hidden(void);	/* by its client */
struct wlr_surface *input_client_cursor(int32_t *x, int32_t *y);	/* the client's own image, its hot spot */
void input_restore_cursor(struct wm_server *server);	/* the image asked, at its size */
void input_apply_cursor_theme(struct wm_server *server);	/* CursorTheme, CursorSize */

/* shake.c -- ShakeCursor, ShakeCursorSize, ShakeCursorStrokes, ShakeCursorSpeed, ShakeCursorAmplitude */
void shake_init(struct wm_server *server);
void shake_apply(struct wm_server *server);
void shake_finish(void);
void shake_motion(struct wm_server *server, uint32_t time);
bool shake_magnified(void);
void shake_theme_changed(struct wm_server *server);	/* another CursorTheme or CursorSize */
bool shake_show(struct wm_server *server, const char *name);	/* enlarged now: shown so, else false */

/* constraint.c: pointer-constraints and relative-pointer */
void constraint_init(struct wm_server *server);
void constraint_finish(void);
void constraint_motion(uint32_t time_msec, double *dx, double *dy, double dx_unaccel, double dy_unaccel);

/* snap.c: windows dragged to the edges and corners: halves, quarters, maximized */
bool snap_enabled(void);
void snap_motion(struct wm_server *server);
void snap_resist(struct wm_server *server, double *dx, double *dy);
bool snap_release(struct wm_server *server);
void snap_cancel(void);
void frame_apply_fonts(struct wm_server *server);
void frame_shadow_reset(void);	/* the windows' shadows made again from the look of now */
void menus_apply_fonts(void);
void menus_apply_behaviour(void);
void embed_apply_opacity(void);	/* TranslucentMenus on the menus shown */
bool rootmenu_close_open(void);

/* workspace.c */
#define MAX_WORKSPACES 32
struct W_Menu;
void workspace_init(struct wm_server *server);
void workspace_save(struct wm_server *server);
int workspace_count(void);
int workspace_current(void);
int workspace_last(void);
const char *workspace_name(int i);
bool view_on_screen(struct wm_view *view);
void view_update_visibility(struct wm_view *view);
void workspace_focus_top(struct wm_server *server);
void workspace_switch(struct wm_server *server, int n);
void workspace_step(struct wm_server *server, int direction);
int workspace_neighbour(int direction, bool make);
/* sound.c */
void sound_play(const char *event);
void workspace_move_view(struct wm_view *view, int n);
bool workspace_open_on(struct wm_view *view, int n, bool omnipresent);	/* a window being shown */
void workspace_set_omnipresent(struct wm_view *view, bool omnipresent);
struct W_Menu *workspace_menu(void);
void workspace_menu_update(void);
void workspace_language_changed(void);
struct W_Menu *workspace_move_menu(struct wm_view *view);
void workspace_view_gone(struct wm_view *view);
bool workspace_dynamic(void);
bool workspace_tidy_up(void);	/* the unused ones gone, the used ones closed up: false, nothing to do */
bool workspace_fixed(void);	/* FixedWorkspaces: only New and Destroy Last change how many */
void workspace_prune(void);
void workspace_apply_preferences(void);

/* kbdmove.c: Resize/Move from the keyboard, Select */
void kbdmove_start(struct wm_view *view);
bool kbdmove_key(struct wm_server *server, uint32_t mods, xkb_keysym_t sym);
bool kbdmove_active(void);
void kbdmove_view_gone(struct wm_view *view);
void view_toggle_selected(struct wm_view *view);

struct wlr_buffer *frame_text_buffer(const char *text, const char *fontKey, int size, int *width, int *height);
bool frame_title_truncated(struct wm_view *view);
struct wlr_buffer *frame_ripple_buffer(int corner, double t, int size);
struct wlr_buffer *frame_balloon_buffer(const char *text, int point, int tip, bool flip, int *width, int *height);
/* the on-screen display of the media keys (osd.c, mediakeys.c) */
enum wm_osd_kind { OSD_VOLUME, OSD_MICROPHONE, OSD_BRIGHTNESS, OSD_KEYBOARD_LIGHT };
struct wlr_buffer *frame_osd_buffer(enum wm_osd_kind kind, int percent, bool muted, int *width, int *height);
void osd_show(struct wm_server *server, enum wm_osd_kind kind, int percent, bool muted);
struct wlr_buffer *frame_countdown_buffer(int seconds, int *width, int *height);
/* the seconds left before a screenshot, counted down on the monitor under the pointer; 0: gone */
void osd_countdown(struct wm_server *server, int seconds);
/* the OSD gone at once (a screenshot is taken) */
void osd_hide(void);

/* notify.c: notifications, of the programs (org.freedesktop.Notifications) and of the system */
struct RImage;
enum wm_note_kind { NOTE_BATTERY, NOTE_POWER, NOTE_DISPLAY, NOTE_DISK, NOTE_NETWORK, NOTE_VPN, NOTE_BLUETOOTH, NOTE_KINDS };
enum wm_note_urgency { NOTE_LOW, NOTE_NORMAL, NOTE_CRITICAL };
struct wlr_buffer *frame_notification_buffer(const char *app, const char *summary, const char *body,
					     const char *icon, struct RImage *image, bool critical,
					     const char *const *labels, int nlabels, struct wlr_box *buttons, int width,
					     int *height);
void filemanager_init(struct wm_server *server);
void filemanager_finish(void);
/* as shot.c: the notes before the backend starts (a click asks them), the bus after */
void notify_init(struct wm_server *server);
void notify_bus_init(void);
void notify_finish(void);
/* sound: a name of the Sound Theme Specification (power-plug...), NULL: the one of every card */
void notify_system(enum wm_note_kind kind, enum wm_note_urgency urgency, const char *icon, const char *summary,
		   const char *body, const char *sound);
void notify_withdraw(enum wm_note_kind kind);
void notify_keep(enum wm_note_kind kind, int ms);	/* its card up that long from now, more to say in it */
bool notify_shown(enum wm_note_kind kind);	/* its card still there (another daemon's: not known, no) */
bool notify_button(struct wm_server *server, uint32_t button, bool pressed);
void notify_outputs_changed(void);
/* the cards out of the picture while a screenshot is taken (shot.c), and back */
void notify_hide(bool hidden);
void notify_output_added(struct wlr_output *output);
void notify_output_removed(struct wlr_output *output);
void sysevents_init(struct wm_server *server);	/* sysevents.c: the battery, the mains power, the disks */
void sysevents_finish(void);
void sysevents_power_changed(void);	/* the batteries or the charger changed (sysbus.c, the kernel): read again */
void sysbus_init(struct wm_server *server);	/* sysbus.c: the network, Bluetooth and the power on the system bus */
void sysbus_finish(void);
bool mediakeys_press(struct wm_server *server, struct wlr_keyboard *keyboard, uint32_t keycode, xkb_keysym_t sym);
void mediakeys_release(uint32_t keycode);

/* powerkey.c: PowerButtonAction, the logind lock of the power button held while it is not System */
void powerkey_apply(struct wm_server *server);
void powerkey_finish(void);
bool powerkey_press(struct wm_server *server, xkb_keysym_t sym);
bool powerkey_release(xkb_keysym_t sym);	/* true: its press was taken here */
bool logind_running(void);
int logind_block(const char *what, const char *why);	/* a logind lock held: the fd to close, -1 */

/* lid.c: LidCloseAction, the laptop's lid switch */
void lid_add_switch(struct wm_server *server, struct wlr_input_device *device);
void lid_apply(struct wm_server *server);
void lid_finish(void);
/* output.c: the laptop's own panel, off under its closed lid */
bool output_is_panel(struct wlr_output *w);
void output_lid(struct wm_server *server, bool closed);
bool output_lid_closed(void);
void mediakeys_init(struct wm_server *server);
void mediakeys_sound_restore(void);	/* the session's start: the sound devices chosen last */
int mediakeys_screen_percent(void);
void mediakeys_screen_set_percent(int percent);
bool mediakeys_screen_keep(void);	/* idle.c: the light before dimming kept, exactly */
void mediakeys_screen_restore(void);	/* and back */

/* idle.c: the screen dimmed and turned off, the computer suspended, when nobody uses it */
void idle_init(struct wm_server *server);
void idle_apply(void);
void idle_activity(void);
void idle_finish(void);
void idle_hold(bool screen, int delta);	/* D-Bus: the screen kept on, or only suspending held back */
bool idle_screen_off(void);
long idle_seconds(void);	/* since somebody last used the computer */
/* screensaver.c: org.freedesktop.ScreenSaver and PowerManagement.Inhibit on the session bus */
void screensaver_init(struct wm_server *server);
void screensaver_finish(void);

/* balloons.c -- AppIconBalloons, WindowTitleBalloons, HelpBalloons */
void balloon_show(struct wm_server *server, const void *owner, const char *text, const struct wlr_box *anchor);
void balloon_hide(const void *owner);
void frame_set_app_icon(void);
/* the workspace map (workspace.c) */
#define MAP_RECTS 32
struct wm_map_cell {
	const char *name;
	bool current;
	int focused;	/* the index of the focused window's rectangle, -1 */
	int nrects;
	struct wlr_box rects[MAP_RECTS];	/* the frames, relative to the screen the map shows */
	struct wlr_surface *surfaces[MAP_RECTS];	/* their contents (a preview), NULL: none */
	struct wlr_box sources[MAP_RECTS];	/* the window geometry inside the surface */
	int titles[MAP_RECTS];	/* the title bar height above the contents */
};
struct wlr_buffer *frame_workspace_map_buffer(const struct wm_map_cell *cells, int count, int selected,
					      const struct wlr_box *screens, int nscreens, int out_w, int out_h, int max_width, int *width, int *height);
int frame_workspace_map_cell_at(int count, int out_w, int out_h, int max_width, int x, int y);
void frame_workspace_map_cell_box(int count, int out_w, int out_h, int max_width, int cell, struct wlr_box *box);
struct wlr_buffer *frame_workspace_map_window_buffer(struct wlr_surface *surface, const struct wlr_box *src, int title,
						     bool focused, int w, int h);
bool workspace_map_active(void);
void workspace_map_open(struct wm_server *server);
bool workspace_map_key(struct wm_server *server, xkb_keysym_t sym);
bool workspace_map_button(struct wm_server *server, bool pressed);
bool workspace_map_motion(struct wm_server *server);	/* a window of the map carried: true while it is */
void workspace_map_window_moved(struct wm_server *server);	/* a window dragged with the map open */
bool workspace_map_window_drop(struct wm_server *server);	/* let go with the map open: true when it took it */
void workspace_map_view_gone(struct wm_view *view);
void workspace_map_view_shown(struct wm_view *view);	/* mapped with the map open: followed too */
void workspace_rename(struct wm_server *server, int n);

/* winmenu.c: the window menu and the window list */
/* selection.c */
struct wlr_data_source;
void selection_read_text(struct wm_server *server, void (*done)(const char *text, void *data), void *data);
void selection_read_uris(struct wm_server *server, struct wlr_data_source *source,
			 void (*done)(const char *text, void *data), void *data);
void selection_set(struct wm_server *server, struct wlr_data_source *source, uint32_t serial);
bool selection_keep(struct wm_server *server, const char *mime, unsigned char *data, size_t size);

void winmenu_init(struct wm_server *server);
struct W_Font;
void winmenu_set_fonts(struct W_Font *title, struct W_Font *text);
void winmenu_open(struct wm_server *server, struct wm_view *view, int x, bool keyboard);
void winlist_open(struct wm_server *server, int x, int y, bool keyboard);
void winmenu_windows_changed(struct wm_server *server);
void winmenu_language_changed(void);
void winmenu_palette_changed(void);
void winmenu_view_gone(struct wm_server *server, struct wm_view *view);
void winlist_restore(struct wm_server *server);
void winmenu_kill(struct wm_view *view);
struct W_Menu *winlist_menu(void);
struct W_Menu *arrange_menu(void);	/* ARRANGE_MENU of the root menu: Arrange Windows for the focused window */

/* newuser.c */
void newuser_init(void);

/* main.c: the folders of the person (Documents...) made, or renamed to another language if they want */
void user_folders_check(void);

/* dock.c */
char *shell_quote(const char *s);
struct tile;
/* the size of the tiles, as the monitor each dock is on has it (MonitorIconSizes; else IconSize, 64 as Window Maker) */
int dock_tile_size(void);	/* the Dock's and the icon yard's now */
int clip_tile_size(void);	/* the Workspaces Dock's now (joined, the Dock's) */
int dock_size_of_tile(const struct tile *t);
int dock_tile_size_at(double lx, double ly);	/* of the tile of any dock there, 0: none */
/*
 * A dock carried onto a monitor with another size: its tiles grow or shrink to
 * it in SIZE_GLIDE_MS, their pictures only scaled, and are painted at the new
 * size at the end.
 */
#define SIZE_GLIDE_MS 220
struct size_glide {
	bool on;
	int from, to;
	int holdX, holdY;	/* where the pointer took its tile, at the size it started from */
	long start;	/* ms */
};
void size_glide_begin(struct size_glide *g, int from, int to, int holdX, int holdY);
int size_glide_step(struct size_glide *g, int *holdX, int *holdY);	/* the size now; over: g->on false */
bool clip_resizing(void);
bool dock_resizing(void);
bool dock_paint_stale(void);	/* one tile still painted at another size painted again; false: none left */
int tile_size_on(const char *connector);	/* of the docks on that monitor */
void clip_measure(void);
struct wlr_buffer *clip_copy_buffer(int size);	/* its picture as shown now, at another size */
unsigned clip_paints(void);	/* how many times it was drawn: another number, another picture */
void tile_size_update(void);
/* how a tile shows: libwings' WMTile* flags of WDock.h (same values), and TILE_NO_ICON of ours */
enum { TILE_HOVER = 1, TILE_PRESSED = 2, TILE_NOT_RUNNING = 4, TILE_RUNNING_MARK = 8, TILE_DIMMED = 16, TILE_RUNNING_DOT = 32,
       TILE_NO_ICON = 64, TILE_OUTLINE = 128 /* a dark line around the icon (IconOutline) */,
       TILE_ACTIVE = 256 /* its application has the focus (HighlightActiveApp): its mark in the accent */,
       TILE_RUNNING_OUTLINE = 512 /* a running application: a line around the icon */,
       TILE_NOT_RUNNING_LINE = 1024 /* docked, not running: a long line under the icon */,
       /* an outer corner of a dock's shape: rounded in the soft look */
       TILE_ROUND_TOP_LEFT = 2048, TILE_ROUND_TOP_RIGHT = 4096, TILE_ROUND_BOTTOM_LEFT = 8192,
       TILE_ROUND_BOTTOM_RIGHT = 16384 };
int dock_clip_corners(void);	/* the outer corners of the Workspaces Dock's tile (TILE_ROUND_*) */
void dock_init(struct wm_server *server);
enum { DOCK_ON_TOP, DOCK_AUTO_RAISE, DOCK_AUTO_HIDE, DOCK_DODGE, DOCK_FLOAT };	/* FLOAT: on top, its place not kept free */
/* hider.c: how a dock shows */
int dock_behavior(const char *key);	/* DockBehavior, IconYardBehavior */
int dock_behavior_named(const char *name, int fallback);
const char *dock_behavior_name(int behavior);
struct hider {
	struct wm_server *server;
	int behavior;
	bool raised;	/* auto raise: over the windows now */
	bool over;	/* auto raise: a fullscreen window left for another is on its monitor: over it */
	const char *monitor;	/* the connector of the monitor it is on (the dock's own buffer) */
	bool lowered;	/* put under the windows by DockRaiseLowerKey, ClipRaiseLowerKey */
	const char *raiseKey, *lowerKey;	/* auto raise: the delays (the Clip's ClipAutoraiseDelay...), NULL: at once, 400 ms */
	bool raising;	/* the raise delay running */
	struct wl_event_source *raiseTimer;
	bool revealed;	/* brought in by the pointer */
	bool waiting;	/* the pointer at the edge, the reveal delay running */
	int offset, target, distance;	/* how far out now, where it goes, how far out is hidden */
	int from;	/* sliding: where it started from */
	long start;	/* sliding: when it started (CLOCK_MONOTONIC ms) */
	struct wl_event_source *slideTimer, *revealTimer, *hideTimer, *coverTimer;
	bool coverPending;	/* dodging: coverTimer set by a change on the screen */
	void (*changed)(void);	/* placed again */
	void (*moved)(void);	/* a frame of its slide: only moved (nothing painted again) */
	bool (*busy)(void);	/* its menu open: it stays */
	bool (*covered)(void);	/* a window over its place */
};
void hider_init(struct hider *h, struct wm_server *server, void (*changed)(void), void (*moved)(void),
		bool (*busy)(void), bool (*covered)(void));
bool hider_set_behavior(struct hider *h, int behavior);
void hiders_scene_changed(void);	/* the screen drew something new: dodging docks look again */
void hider_set_distance(struct hider *h, int distance);
void hider_show(struct hider *h);
void hider_hold_shown(struct hider *h);
void hider_workspace_shown(struct hider *h);	/* another workspace: as it has it, no slide */
void hider_motion(struct hider *h, bool atEdge, bool overPlace, bool inside, bool overTile, bool buttonHeld);
bool hider_waits(const struct hider *h);
/* a hidden dock waiting for the pointer at that point of that monitor's side, NULL: none */
struct hider *clip_waits_at(const char *monitor, double x, double y);
struct hider *dock_waits_at(const char *monitor, double x, double y);
void docks_resist(struct wm_server *server, double *dx, double *dy);	/* a side between two monitors holds the pointer */
bool hider_lowered(const struct hider *h);
void hider_raise_lower(struct hider *h);
void dock_raise_lower(void);
/* DockMonitor = Every: the Dock on the monitor under the pointer, a copy of it on the others */
bool dock_every(void);
void dock_every_follow(double lx, double ly);
void dock_mirror_sync(void);
void dock_mirror_redraw(void);
/* the Monitor a docked application's new windows open on; NULL: NewWindowMonitor */
const char *dock_window_monitor(struct wm_view *view);
void clip_raise_lower(void);
bool hider_window_over(struct wm_server *server, const struct wlr_box *box);
enum { EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM, EDGE_NONE };	/* a dock's side; NONE: free (the Workspaces Dock) */
const char *edge_name(int edge);
int edge_from_name(const char *name, int fallback);
int edge_away(int edge);	/* the side of a tile its menu opens on, toward the inside */
int edge_nearest(const struct wlr_box *area, double x, double y);
int edge_distance(const struct wlr_box *area, int edge, double x, double y);
int edge_carried(const struct wlr_box *area, int px, int py, int size, int axis, int snap);
void carry_offset(struct wm_server *server, const struct wlr_box *area, int size, int x, int y, int rawX, int rawY,
		  double lx, double ly, int *offX, int *offY);
int dock_line_axis(bool clip);	/* a dock's icons: 1 in a column, -1 in a row, 0 neither */
bool edge_touched(const struct wlr_box *area, int edge, double x, double y, int from, int to);
bool edge_shared(struct wm_server *server, const struct wlr_box *area, int edge);
bool monitor_box(struct wm_server *server, const char *name, struct wlr_box *box, char *found, size_t size);
void monitor_identity(struct wm_server *server, const char *connector, char *buf, size_t size);
const char *monitor_at(struct wm_server *server, double lx, double ly, struct wlr_box *box);
bool monitor_all(const char *key);
void clip_cell_pos(int cx, int cy, int *x, int *y);
void clip_home(int *x, int *y);
/* the box of the monitor it is on (its cells stay inside it) */
void clip_monitor_area(struct wlr_box *box);
bool clip_horizontal(void);
void clip_set_extent(int x0, int y0, int x1, int y1);
struct W_Menu;
struct W_MenuItem;
void dock_add_behavior_items(struct W_Menu *menu, bool clip);
void dock_add_position_items(struct W_Menu *menu, bool clip);
/* what is checked in the docks' menus and in their torn off copies, as it is now */
void dock_menus_refresh(void);
void clip_menu_refresh(void);
bool dock_mark_item(struct W_MenuItem *item);	/* true: it changed */
void dock_mark_menu(struct W_Menu *menu, bool (*mark)(struct W_MenuItem *item));
int clip_edge(void);
void clip_set_edge(int edge);
void clip_set_place(int place);	/* 0 start, 1 center, 2 end of its side */
const char *clip_monitor(void);	/* the connector of the monitor it is on */
int clip_place(void);	/* -1: free, or where it was put along its side */
void clip_join(bool joined, int edge, int x, int y, int offx, int offy, const struct wlr_box *area, float opacity);
void clip_join_move(int offx, int offy, float opacity);
void clip_join_scrolled(bool out);	/* joined: its cell scrolled out of sight along the Dock's line */
void clip_step_inside(int edge);
bool clip_set_collapsed(bool collapsed);
float clip_opacity(void);
void dock_clip_unjoin(void);
void dock_clip_dropped(bool sameMonitor);
void dock_toggle_all_hidden(void);
void dock_join(bool joined);
void dock_check_join(void);
void dock_apply_behavior(void);
void clip_apply_behavior(void);
bool clip_reserves(void);
bool clip_keeps_place(void);
bool clip_keeps_place_on(int workspace);	/* that workspace's ClipBehaviors */
void clip_origin(int *x, int *y);
bool clip_collapsed(void);
bool clip_lowered(void);
bool dock_lowered(void);
/* ClipBehaviors: how the Workspaces Dock shows on each workspace */
int clip_workspace_behavior(int workspace);
void clip_set_workspace_behavior(int workspace, int behavior);
void clip_behavior_sync(void);	/* another workspace shown: its behavior */
void clip_workspace_shown(void);	/* another workspace shown: hidden or shown as there, at once */
bool clip_enabled(void);
/* joined to the Dock: its node (the Dock's copies show it too); else NULL */
struct wlr_scene_buffer *clip_joined_node(void);
void clip_show(void);
/* clip.c */
void clip_init(struct wm_server *server);
void clip_update(void);
void clip_repaint(void);	/* drawn again: the colors, the tile size or its preferences changed */
void clip_output_changed(struct wm_server *server);
bool clip_at(double lx, double ly);
bool clip_motion(double lx, double ly);
bool clip_button(struct wm_server *server, uint32_t button, bool pressed);
bool clip_axis(struct wm_server *server, double delta);
/* the wheel or the touchpad over the Dock or the icons of the Workspaces Dock: they scroll when they do not all fit */
bool dock_axis(struct wm_server *server, double delta, int discrete, bool continuous, bool vertical);
/* --- touch.c: touchscreens and the touchpad's gestures --- */
void touch_init(struct wm_server *server);
void touch_finish(void);
/* the pointer a finger moves where programs take no touches */
struct wlr_pointer;
bool touch_is_pointer(struct wlr_pointer *pointer);
/*
 * What moves when dragged (the Dock, its icons, the Workspaces Dock) and is
 * pressed with a finger: it moves only after the finger stayed still
 * DockTouchHoldDelay ms (250; 0: at once), so that a tap that slips a
 * little is still a tap. Moved before (more than a finger trembles): the
 * press does nothing.
 */
struct touch_hold {
	bool touch;	/* pressed with a finger */
	bool cancelled;	/* moved before it was held long enough */
	long since;	/* ms, when pressed */
};
void touch_hold_begin(struct touch_hold *hold);
/* moved past the distance of a drag (dx, dy from the press): true when it may be dragged now */
bool touch_hold_drag(struct touch_hold *hold, int dx, int dy);
/* the script's touchscreen (tests): what 0 down, 1 motion, 2 up */
void touch_script(int id, int what, double lx, double ly, uint32_t time);

/* --- osk.c: the virtual keyboard --- */
/* imrelay.c: input methods (input-method-v2) for the text fields (text-input-v3, kept by osk.c) */
struct wlr_text_input_v3;
struct wlr_keyboard_key_event;
struct wlr_keyboard_modifiers;
void imrelay_init(struct wm_server *server);
void imrelay_finish(void);
void imrelay_text_input_enable(struct wlr_text_input_v3 *t);
void imrelay_text_input_commit(struct wlr_text_input_v3 *t);
void imrelay_text_input_disable(struct wlr_text_input_v3 *t);
void imrelay_focus(struct wlr_surface *surface);
/* a key or the modifiers of a keyboard taken by the input method grabbing the keyboard: true */
bool imrelay_key(struct wlr_keyboard *kb, struct wlr_keyboard_key_event *event);
bool imrelay_modifiers(struct wlr_keyboard *kb, struct wlr_keyboard_modifiers *modifiers);

void osk_init(struct wm_server *server);
void osk_finish(void);
void osk_apply(void);
bool osk_shown(void);
void osk_toggle(void);
/* the screen touched; a real key or mouse button: what VirtualKeyboard = Touch looks at */
void osk_touched(void);
void osk_physical_input(void);
/* a window tapped (a terminal brings the keyboard), one gone */
void osk_tapped(struct wm_view *view);
void osk_view_gone(struct wm_view *view);
/* fingers on it: true when it takes the finger */
bool osk_touch_down(int id, double lx, double ly, uint32_t time);
void osk_touch_motion(int id, double lx, double ly, uint32_t time);
void osk_touch_up(int id, uint32_t time);
void osk_touch_cancel(int id);
/* the mouse on it: true when it takes the button, the motion */
bool osk_button(struct wm_server *server, uint32_t button, bool pressed);
bool osk_pointer_motion(double lx, double ly);

/* the pointer moved: the marks of tiles out of sight shown over a dock (DockScrollMarks = Hover) */
void dock_marks_pointer(double lx, double ly);
char *state_path(void);	/* $XDG_CONFIG_HOME/waymaker/WMState */
void dock_refresh(struct wm_server *server);
void dock_workspace_shown(void);	/* another workspace shown: hidden or shown as there, at once */
void dock_place_tiles(void);	/* a frame of a dock's slide: its tiles only moved */
void dock_clip_moving(void);	/* the Workspaces Dock carried: its icons turn and follow */
void clip_show_ghost(bool show, int x, int y);	/* the Workspaces Dock carried: where it goes, dimmed */
void dock_repaint_all(void);
void dock_output_changed(struct wm_server *server);
void dock_usable_area(struct wm_server *server, struct wlr_box *box);
/* the same as workspace n leaves it (its Workspaces Dock: its icons, its behavior) */
void dock_usable_area_on(struct wm_server *server, struct wlr_box *box, int workspace);
bool dock_workspace_has_icons(int n);
void dock_workspaces_moved(const int *map, int count);	/* tidied up: map[old] the new one, -1 gone */

/* layer.c -- wlr-layer-shell */
void layer_init(struct wm_server *server);
void layer_finish(void);
void layer_output_changed(struct wm_server *server);
void layer_usable_area(struct wm_server *server, struct wlr_box *box);
bool layer_surface_at(struct wm_server *server, double lx, double ly, struct wlr_surface **surface, double *sx,
		      double *sy);
void layer_clicked(struct wlr_surface *surface);
bool layer_keyboard_exclusive(void);
bool dock_motion(struct wm_server *server, double lx, double ly);
bool dock_tile_at(double lx, double ly);	/* a tile shown under the pointer */
void dock_root_menu(struct wm_server *server);	/* waymaker --root-menu */
/* dockapps: zwlmaker_icon_manager_v1 (iconmgr.c), their surfaces on tiles of the Dock */
struct icon;
struct tile *dock_dockapp_attach(const char *name, const char *command, struct icon *client);
void dock_dockapp_content(struct tile *t, struct wlr_scene_tree *content);
void dock_dockapp_detach(struct tile *t);
void dock_autolaunch(void);
/* the dockapps whose program was replaced (reopen.c) */
const char *dock_tile_command(struct tile *t);
bool dock_tile_busy(struct tile *t);	/* its dockapp has a window open */
void dock_tile_reopen(struct tile *t);
char *find_in_path(const char *name);	/* main.c; malloc'ed, NULL: not there */
void reopen_init(struct wm_server *server);
void reopen_look(void);
void reopen_windows_changed(void);
void reopen_watch(struct icon *icon, struct tile *tile, pid_t pid);
void reopen_forget(struct icon *icon);
void reopen_forget_tile(struct tile *tile);
bool dock_content_at(double lx, double ly, struct wlr_surface **surface, double *sx, double *sy);
bool dock_drag_carrying(void);
void iconmgr_init(struct wm_server *server);
/* toplevelsession.c */
void toplevelsession_init(struct wm_server *server);
bool toplevelsession_restore(struct wm_view *view, struct toplevel_state *state);	/* its first commit */
void toplevelsession_view_unmapped(struct wm_view *view);
void toplevelsession_view_destroyed(struct wm_view *view);
void toplevelsession_finish(void);
int iconmgr_content_size(int tile);	/* of a dockapp's picture on a tile of that size */
void iconmgr_forget_tile(struct icon *icon);
void iconmgr_close(struct icon *icon);
void iconmgr_resize_all(void);
void iconmgr_pointer_init(struct wm_server *server);
void iconmgr_pointer(double lx, double ly);
bool dock_place_near_owner(struct wm_view *view, const struct wlr_box *out, int fw, int fh, int *x, int *y);
bool dock_clip_covered(void);	/* a window over the Workspaces Dock or one of its icons (not the box around them) */
int dock_clip_corner_depth(int sx, int sy);	/* an L in a corner: how deep its icons go into it */
bool iconmgr_owns(struct icon *icon, struct wlr_surface *surface);
bool dock_button(struct wm_server *server, uint32_t button);
bool dock_dragging(void);
bool dock_held(void);	/* being moved, or a tile of it dragged: it does not hide */
bool clip_held(void);
bool dock_carried(void);	/* the Dock carried by its main tile */
bool clip_carried(void);	/* the Workspaces Dock carried */
bool clip_moving(void);	/* carried, and already on its way */
bool dock_icon_box(struct wm_view *view, struct wlr_box *box);	/* its application's tile on the screen */
void dock_app_started(struct wm_view *view);	/* the first window of an application: its icon bounces */
bool dock_app_urgent(struct wm_view *view);	/* a window asks for attention: its icon bounces */
/* effects.c: Window Maker's iconification animations (libwings WEffects.h) */
void effects_init(struct wm_server *server);
bool effects_enabled(void);
bool effects_iconify(const struct wlr_box *from, const struct wlr_box *to, void (*done)(void *data), void *data);
void effects_forget(void *data);
void effects_birth(const struct wlr_box *frame);
struct wlr_data_source;
bool dock_drop(struct wm_server *server, struct wlr_data_source *source, uint32_t time, uint32_t button);
void dock_drag_motion(struct wm_server *server);
void dock_drag_release(struct wm_server *server);

/* switcher.c */
void switcher_step(struct wm_server *server, int direction, uint32_t modifier);
void switcher_finish(struct wm_server *server, bool commit);
void switcher_view_gone(struct wm_server *server, struct wm_view *view);

/* nested.c */
void nested_init(struct wm_server *server);
void nested_add_output(struct wlr_output *output);

/* script.c */
bool script_load(struct wm_server *server, const char *path);
void script_start(struct wm_server *server);
void script_finish(void);

/* main.c */
void child_close_fds(int keep);	/* in a child before exec: ours closed, but 0-2 and keep */
pid_t spawn(const char *command);	/* the session it runs in (its process group); -1: none */
/* the command of the session's terminal: --terminal, else the one chosen (WPrefs, Default Applications) */
const char *session_terminal(struct wm_server *server);

#endif
