/*
 * clip.c -- the Workspaces Dock: Window Maker's Clip (dock.c: wClipIconPaint,
 * handleClipChangeWorkspace, handleDockMove, toggleCollapsed, the Clip's menu)
 *
 * A dock for the workspaces: a tile with the number and the name of the
 * current one, at the top left corner of the first output at first and
 * anywhere it is dragged to; near a side of the screen it is fixed to it (its
 * icons then along that side), or fixed from its menu (Position: Left,
 * Right, Top, Bottom, Free). Kept in WMState, Clip = { Position; Edge;
 * Collapsed }.
 * Its top right corner goes to the next workspace, its bottom left corner
 * to the previous one (the arrow turns white while pressed, the change
 * happens on the release over the same corner; with Control, or
 * AdvanceToNewWorkspace, past the last one a new workspace is made; with
 * CycleWorkspaces, the ends wrap around); the wheel over it changes
 * workspace too. Applications dropped beside it stick to it, on any of its
 * four sides or beside another one stuck to it, on Window Maker's grid of
 * tiles (dock.c), one workspace's apart from another's; a double click hides
 * them or shows them again (Collapsed). The right button has its menu: the
 * workspaces, Rename Workspace, the map, its icons hidden or shown, and how
 * it shows on this workspace (as the Dock's: hider.c), hiding toward the
 * nearest side of the screen. Each workspace has its own (ClipBehaviors,
 * an array, one per workspace, the first workspace's first): one not said
 * is raised and lowered under the pointer (AutoRaiseLower).
 * Its menu also has Dynamic Workspaces (DynamicWorkspaces: past the last
 * workspace a new one is made, the empty ones at the end go once left:
 * workspace.c), the icon (ClipIcon: Grid, an SVG of one hollow
 * square per workspace, the current one filled, or Classic, Window Maker's
 * paper clip: frame.c) and Show Workspace Name (ShowClipTitle, off by default; a name
 * too long for the tile is shortened).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wlr/types/wlr_keyboard.h>

#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#define CLIP_BUTTON_SIZE 23
#define TILE_SIZE (clip_tile_size())
#define DRAG_DISTANCE 4

enum { CLIP_IDLE, CLIP_FORWARD, CLIP_REWIND };
enum { ALONG_FREE, ALONG_START, ALONG_CENTER, ALONG_END };

static struct {
	struct wm_server *server;
	struct wlr_scene_buffer *node;
	struct wlr_scene_buffer *ghost;	/* carried beside the Dock: where it goes, dimmed */
	struct wlr_scene_buffer *ghostRing;	/* and a line in the accent around that place */
	struct wlr_box area;	/* the output it is on */
	int px, py;	/* where it is on it */
	int edge;	/* the side it is fixed to, EDGE_NONE: free */
	int align;	/* ALONG_START, ALONG_CENTER, ALONG_END of that side; ALONG_FREE: where it was put */
	bool joined;	/* in a cell of the Dock, as one of its icons: placed, hidden and shown with it (dock.c) */
	bool scrolledOut;	/* joined: its cell of the Dock scrolled out of sight along the Dock's line */
	int joinOffX, joinOffY;	/* how far out the Dock is hidden now */
	bool collapsed;	/* its icons hidden */
	int x0, y0, x1, y1;	/* the cells its icons take on this workspace, itself at 0,0 */
	int pressed;	/* the corner taken by the button, CLIP_IDLE: none */
	int pushed;	/* the corner shown pressed (the pointer still over it) */
	bool hover, down;
	bool taken, moved;	/* pressed away from the corners: maybe moved */
	struct touch_hold hold;	/* pressed with a finger: held before it moves */
	int startX, startY, dx, dy;
	char takeMonitor[64];	/* the monitor it was taken from */
	int carryOffX, carryOffY;	/* carried: over the side to the next monitor (carry_offset) */
	long lastClick;	/* ms: a second click soon after is a double click */
	WMMenu *menu;
	struct hider hider;
	char monitor[64];	/* the connector of the monitor it is on (ClipMonitor) */
	float joinOpacity;	/* joined: as faded as the Dock (against another monitor it fades) */
	struct wl_event_source *moveTimer;	/* ClipMonitor = All: the pointer resting at its side elsewhere */
	char moveTo[64];
	bool autoCollapse;	/* Window Maker's Autocollapse: its icons hidden while the pointer is away */
	int collapseWant;	/* 1 collapsing, 0 expanding after their delay, -1 nothing pending */
	struct wl_event_source *collapseTimer;
	int size;	/* its tiles', apart from the Dock, as its monitor has it (clip_measure) */
} clip = { .size = 64 };

int clip_tile_size(void)
{
	return clip.joined ? dock_tile_size() : clip.size;
}

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* carried, its tile got another size: taken at the same point of it */
static void scale_hold(int from, int to)
{
	if (clip.taken && from > 0) {
		clip.dx = clip.dx * to / from;
		clip.dy = clip.dy * to / from;
	}
}

static struct size_glide glideSize;	/* carried onto a monitor with another size */
static struct wl_event_source *glideSizeTimer;
static double carryX, carryY;	/* where the pointer has it */

bool clip_resizing(void)
{
	return glideSize.on;
}

/* a frame of it; then its picture and its icons painted at the new size, one each time */
static int glide_size_step(void *data)
{
	(void)data;
	if (clip.server == NULL || !clip.taken || !clip.moved) {
		glideSize.on = false;	/* put down: laid out and painted there */
		return 0;
	}
	if (glideSize.on) {
		clip.size = size_glide_step(&glideSize, &clip.dx, &clip.dy);
		clip_motion(carryX, carryY);
		if (!glideSize.on)
			clip_update();
	} else if (dock_paint_stale()) {
		dock_place_tiles();
	} else {
		iconmgr_resize_all();	/* the dockapps on its tiles */
		return 0;
	}
	wl_event_source_timer_update(glideSizeTimer, 16);
	return 0;
}

/* its size on the monitor it is on now; true when it is another one */
static bool measure(void)
{
	int size = tile_size_on(clip.monitor), was = clip.size;

	if (clip.taken && clip.moved && !clip.joined && !defaults_bool("DisableAnimations", false)) {
		if (size != (glideSize.on ? glideSize.to : clip.size)) {
			if (glideSizeTimer == NULL)
				glideSizeTimer = wl_event_loop_add_timer(wl_display_get_event_loop(clip.server->display),
									 glide_size_step, NULL);
			if (glideSizeTimer) {
				size_glide_begin(&glideSize, clip.size, size, clip.dx, clip.dy);
				wl_event_source_timer_update(glideSizeTimer, 16);
			}
		}
		if (glideSize.on)
			return false;	/* glide_size_step takes it there */
	} else {
		glideSize.on = false;
	}
	if (size == was)
		return false;
	clip.size = size;
	if (!clip.joined)
		scale_hold(was, size);
	return !clip.joined;
}

/* Window Maker's getClipButton: which corner, from the tile's top left */
static int corner_at(int px, int py)
{
	int pt = (CLIP_BUTTON_SIZE + 2) * TILE_SIZE / 64;

	if (px < 0 || py < 0 || px >= TILE_SIZE || py >= TILE_SIZE)
		return CLIP_IDLE;
	if (py <= pt - (TILE_SIZE - 1 - px))
		return CLIP_FORWARD;
	if (px <= pt - (TILE_SIZE - 1 - py))
		return CLIP_REWIND;
	return CLIP_IDLE;
}

static bool enabled(void)
{
	return !defaults_bool("DisableClip", false);
}

#define SNAP 24	/* this near a side, dragged: fixed to it */

/* how deep its place with its icons goes in from that side of the screen */
static int depth_from(int edge)
{
	int x0 = clip.collapsed ? 0 : clip.x0, y0 = clip.collapsed ? 0 : clip.y0;
	int x1 = clip.collapsed ? 0 : clip.x1, y1 = clip.collapsed ? 0 : clip.y1;

	switch (edge) {
	case EDGE_LEFT:
		return clip.px + TILE_SIZE * (x1 + 1);
	case EDGE_RIGHT:
		return clip.area.width - clip.px - TILE_SIZE * x0;
	case EDGE_TOP:
		return clip.py + TILE_SIZE * (y1 + 1);
	default:
		return clip.area.height - clip.py - TILE_SIZE * y0;
	}
}

/* its place with its icons against that side of the screen */
static bool against(int edge)
{
	int x0 = clip.collapsed ? 0 : clip.x0, y0 = clip.collapsed ? 0 : clip.y0;
	int x1 = clip.collapsed ? 0 : clip.x1, y1 = clip.collapsed ? 0 : clip.y1;

	switch (edge) {
	case EDGE_LEFT:
		return clip.px + TILE_SIZE * x0 <= 0;
	case EDGE_RIGHT:
		return clip.px + TILE_SIZE * (x1 + 1) >= clip.area.width;
	case EDGE_TOP:
		return clip.py + TILE_SIZE * y0 <= 0;
	default:
		return clip.py + TILE_SIZE * (y1 + 1) >= clip.area.height;
	}
}

/*
 * The side it hides through: free, the nearer of left and right (it fades
 * anyway). Fixed, the side of the screen its place with its icons is
 * against that it leaves soonest: a row of dockapps along the top, the
 * Workspaces Dock in the top right corner, goes up, not right along the
 * row (a train into a tunnel); a column down the right side goes right.
 * Its own side when as short (one tile deep, collapsed).
 */
static int hide_edge(void)
{
	int e, best, depth;

	if (clip.edge == EDGE_NONE)
		return clip.px + TILE_SIZE / 2 < clip.area.width / 2 ? EDGE_LEFT : EDGE_RIGHT;
	best = clip.edge;
	depth = depth_from(best);
	for (e = EDGE_LEFT; e <= EDGE_BOTTOM; e++) {
		int d;

		if (e == clip.edge || !against(e) || (clip.server && edge_shared(clip.server, &clip.area, e)))
			continue;
		d = depth_from(e);
		if (d < depth) {
			best = e;
			depth = d;
		}
	}
	return best;
}

/* its icons go away from that side of the screen (the Clip is at it) */
static bool reaches_away(int edge)
{
	switch (edge) {
	case EDGE_LEFT:
		return clip.x1 > 0;
	case EDGE_RIGHT:
		return clip.x0 < 0;
	case EDGE_TOP:
		return clip.y1 > 0;
	case EDGE_BOTTOM:
		return clip.y0 < 0;
	default:
		return false;
	}
}

/*
 * Fixed to a side in a corner of the screen, its icons along both sides of
 * the corner (an L, dockapps along the top and down the left side): the
 * other side of the corner, the whole L hiding into the corner along the
 * diagonal (one tile each way puts both arms out). EDGE_NONE otherwise.
 */
static int corner_edge(void)
{
	int other = EDGE_NONE;

	if (clip.joined || clip.collapsed || clip.edge == EDGE_NONE)
		return EDGE_NONE;
	if (clip.edge == EDGE_LEFT || clip.edge == EDGE_RIGHT) {
		if (clip.py == 0)
			other = EDGE_TOP;
		else if (clip.py == clip.area.height - TILE_SIZE)
			other = EDGE_BOTTOM;
	} else {
		if (clip.px == 0)
			other = EDGE_LEFT;
		else if (clip.px == clip.area.width - TILE_SIZE)
			other = EDGE_RIGHT;
	}
	if (other == EDGE_NONE || !reaches_away(clip.edge) || !reaches_away(other))
		return EDGE_NONE;
	/* that side against another monitor: it would show there */
	if (clip.server && edge_shared(clip.server, &clip.area, other))
		return EDGE_NONE;
	return other;
}

/* x, y moved off toward that side */
static void shift(int edge, int off, int *x, int *y)
{
	switch (edge) {
	case EDGE_LEFT:
		*x -= off;
		break;
	case EDGE_RIGHT:
		*x += off;
		break;
	case EDGE_TOP:
		*y -= off;
		break;
	case EDGE_BOTTOM:
		*y += off;
		break;
	default:
		break;
	}
}

/* free (not fixed to a side, not joined): it does not slide out of the screen; it fades,
 * and comes back when the pointer rests over its place, not at an edge */
static bool fading(void)
{
	if (clip.joined)
		return false;
	/* fixed to a side against another monitor: sliding out it would show there */
	return clip.edge == EDGE_NONE || (clip.server && edge_shared(clip.server, &clip.area, clip.edge));
}

/* how much of it shows: faded out by the hider when free, else whole */
float clip_opacity(void)
{
	float o;

	if (clip.joined)
		return clip.joinOpacity;
	if (!fading() || clip.hider.distance <= 0)
		return 1.0f;
	o = 1.0f - (float)clip.hider.offset / (float)clip.hider.distance;
	return o < 0.0f ? 0.0f : o > 1.0f ? 1.0f : o;	/* wlroots asserts 0 to 1 */
}

/* its icons in a row along the top or the bottom, else in a column under it */
static bool horizontal(void)
{
	return clip.edge == EDGE_TOP || clip.edge == EDGE_BOTTOM;
}

/* where it is drawn: its place, minus what is out of the screen */
void clip_origin(int *x, int *y)
{
	int off = clip.hider.offset;

	if (fading())
		off = 0;	/* it fades in place */

	*x = clip.area.x + clip.px;
	*y = clip.area.y + clip.py;
	if (clip.joined) {
		*x += clip.joinOffX;	/* hidden with the Dock */
		*y += clip.joinOffY;
		return;
	}
	if (clip_moving()) {
		*x += clip.carryOffX;
		*y += clip.carryOffY;
		return;
	}
	if (off == 0)
		return;
	{
		int other = corner_edge();

		if (other != EDGE_NONE) {
			/* an L in a corner: along the diagonal, out through both sides of the corner
			 * (not hide_edge's, which may be the other arm's side: up twice, the column left in) */
			shift(clip.edge, off, x, y);
			shift(other, off, x, y);
			return;
		}
	}
	shift(hide_edge(), off, x, y);
}

/* where the tile of a cell of its grid is drawn */
void clip_cell_pos(int cx, int cy, int *x, int *y)
{
	clip_origin(x, y);
	*x += TILE_SIZE * cx;
	*y += TILE_SIZE * cy;
}

/* its place on the output when shown (a cell fits there when on the screen) */
void clip_home(int *x, int *y)
{
	*x = clip.area.x + clip.px;
	*y = clip.area.y + clip.py;
}

void clip_monitor_area(struct wlr_box *box)
{
	*box = clip.area;
}

/* its icons in a row (fixed at the top or the bottom) or in a column, where they go by default */
bool clip_horizontal(void)
{
	return horizontal();
}

int clip_edge(void)
{
	return clip.edge;
}

bool clip_collapsed(void)
{
	return clip.collapsed;
}

bool clip_lowered(void)
{
	/* joined, on the Dock's level: under the windows only when the Dock is */
	if (clip.joined)
		return dock_lowered();
	return hider_lowered(&clip.hider);
}

bool clip_enabled(void)
{
	return clip.server && enabled();
}

/* its place with its icons (for what covers it) */
static void place_box(struct wlr_box *box)
{
	box->x = clip.area.x + clip.px;
	box->y = clip.area.y + clip.py;
	int x0 = clip.collapsed ? 0 : clip.x0, y0 = clip.collapsed ? 0 : clip.y0;
	int x1 = clip.collapsed ? 0 : clip.x1, y1 = clip.collapsed ? 0 : clip.y1;

	box->x += TILE_SIZE * x0;
	box->y += TILE_SIZE * y0;
	box->width = TILE_SIZE * (x1 - x0 + 1);
	box->height = TILE_SIZE * (y1 - y0 + 1);
}

/* where it is now, as faded, on its level: its picture as painted */
static void place(void)
{
	int x, y;

	if (clip.node == NULL || !enabled())
		return;
	wlr_scene_node_set_enabled(&clip.node->node, clip_opacity() > 0.0f && !(clip.joined && clip.scrolledOut));
	wlr_scene_buffer_set_opacity(clip.node, clip_opacity());
	wlr_scene_node_reparent(&clip.node->node, clip_lowered() ? clip.server->icons : clip.server->dock);
	clip_origin(&x, &y);
	wlr_scene_node_set_position(&clip.node->node, x, y);
	{
		/* growing or shrinking to another size: the picture scaled */
		int size = clip.node->buffer && clip.node->buffer->width != TILE_SIZE ? TILE_SIZE : 0;

		wlr_scene_buffer_set_dest_size(clip.node, size, size);
	}
}

/*
 * What its picture was drawn for: the same again is only placed. Drawing it
 * (a font loaded, the name laid out) is not done for each move of the pointer
 * while it or the Dock is carried.
 */
static struct {
	bool valid;
	int current, count, pushed, hover, size;
	char *name;
	unsigned paints;
} drawn;

static bool drawn_as(int current, int count, const char *name, int pushed, int hover)
{
	return drawn.valid && drawn.current == current && drawn.count == count && drawn.pushed == pushed &&
		drawn.hover == hover && (drawn.size == TILE_SIZE || (clip.joined ? dock_resizing() : clip_resizing())) && (drawn.name && name ? strcmp(drawn.name, name) == 0 : drawn.name == name);
}

void clip_update(void)
{
	struct wlr_buffer *buffer;
	int current = workspace_current(), count = workspace_count();
	int pushed = clip.pushed == CLIP_FORWARD ? 1 : clip.pushed == CLIP_REWIND ? 2 : 0;
	int hover = (clip.hover ? TILE_HOVER : 0) | dock_clip_corners();	/* its outer corners too: drawn again as they change */
	const char *name = workspace_name(current);

	if (clip.server == NULL)
		return;
	if (!enabled()) {
		if (clip.node)
			wlr_scene_node_set_enabled(&clip.node->node, false);
		return;
	}
	if (clip.node && drawn_as(current, count, name, pushed, hover)) {
		place();
		return;
	}
	buffer = frame_clip_buffer(current, count, name, pushed, hover, TILE_SIZE);
	if (buffer == NULL)
		return;
	free(drawn.name);
	drawn.name = name ? strdup(name) : NULL;
	drawn.valid = name == NULL || drawn.name != NULL;
	drawn.current = current;
	drawn.count = count;
	drawn.pushed = pushed;
	drawn.hover = hover;
	drawn.size = TILE_SIZE;
	drawn.paints++;
	if (clip.node == NULL)
		clip.node = wlr_scene_buffer_create(clip.server->dock, buffer);
	else
		wlr_scene_buffer_set_buffer(clip.node, buffer);
	wlr_buffer_drop(buffer);
	place();
}

struct wlr_buffer *clip_copy_buffer(int size)
{
	return frame_clip_buffer(drawn.current, drawn.count, drawn.name, drawn.pushed, drawn.hover, size);
}

unsigned clip_paints(void)
{
	return drawn.paints;
}

/* drawn again whatever it was drawn for: the colors, its preferences changed */
void clip_repaint(void)
{
	drawn.valid = false;
	clip_update();
}

/* the hider moved it: the icons that stick to it follow */
static void hider_changed(void)
{
	clip_update();
	dock_refresh(clip.server);
}

/* a frame of its slide in or out: it and its icons only moved, nothing painted again */
static void hider_moved(void)
{
	place();
	dock_place_tiles();
}

/* held: pressed on or being moved */
bool clip_held(void)
{
	return clip.down || clip.taken;
}

/* pressed away from its corners: carried by the pointer, maybe */
bool clip_carried(void)
{
	return clip.taken;
}

/* carried, and already on its way */
bool clip_moving(void)
{
	return clip.taken && clip.moved;
}

static bool menu_open(void)
{
	return (clip.menu && WMIsMenuVisible(clip.menu)) || clip_held() || dock_held();
}

static bool covered(void)
{
	/* its tile and its icons' tiles: a window in the empty inside of an L of icons covers none */
	return dock_clip_covered();
}

/* how far out it goes to hide, its icons with it */
static void set_distance(void)
{
	if (fading()) {
		hider_set_distance(&clip.hider, TILE_SIZE);	/* the steps of the fade */
		return;
	}
	{
		int other = corner_edge();

		if (other != EDGE_NONE) {
			/* an L in a corner: along the diagonal, as deep as its icons go into the corner */
			int sx = clip.edge == EDGE_LEFT || other == EDGE_LEFT ? 1 : -1;
			int sy = clip.edge == EDGE_TOP || other == EDGE_TOP ? 1 : -1;
			int d = TILE_SIZE * (1 + dock_clip_corner_depth(sx, sy));

			if (d != clip.hider.distance)
				hider_set_distance(&clip.hider, d);
			return;
		}
	}
	hider_set_distance(&clip.hider, depth_from(hide_edge()));
}

static int clamp_int(int v, int lo, int hi)
{
	return v > hi ? hi : v < lo ? lo : v;
}

/*
 * Fixed to a side at its start, its center or its end (as the Dock): its
 * tile there, its icons along the side counted. Not joined: the Dock places it.
 */
static void align_along(void)
{
	bool v = !horizontal();
	int length = v ? clip.area.height : clip.area.width, cells, lo, hi, along;

	if (clip.joined || clip.edge == EDGE_NONE || clip.align == ALONG_FREE || length <= 0)
		return;
	cells = length / TILE_SIZE > 1 ? length / TILE_SIZE : 1;
	lo = clamp_int(v ? clip.y0 : clip.x0, -(cells - 1), 0);
	hi = clamp_int(v ? clip.y1 : clip.x1, 0, cells - 1);
	if (clip.align == ALONG_START)
		along = -lo * TILE_SIZE;
	else if (clip.align == ALONG_CENTER)
		along = (length - TILE_SIZE * (hi - lo + 1)) / 2 - lo * TILE_SIZE;
	else
		along = length - TILE_SIZE * (hi + 1);
	if (v)
		clip.py = along;
	else
		clip.px = along;
}

static void keep_inside(void)
{
	measure();
	align_along();
	if (clip.px > clip.area.width - TILE_SIZE)
		clip.px = clip.area.width - TILE_SIZE;
	if (clip.py > clip.area.height - TILE_SIZE)
		clip.py = clip.area.height - TILE_SIZE;
	if (clip.px < 0)
		clip.px = 0;
	if (clip.py < 0)
		clip.py = 0;
	/* fixed to a side: against it */
	if (clip.edge == EDGE_LEFT)
		clip.px = 0;
	else if (clip.edge == EDGE_RIGHT)
		clip.px = clip.area.width - TILE_SIZE;
	else if (clip.edge == EDGE_TOP)
		clip.py = 0;
	else if (clip.edge == EDGE_BOTTOM)
		clip.py = clip.area.height - TILE_SIZE;
	set_distance();
}

/* the docks laid out (dock.c): its size as the preferences and its monitor have it now */
void clip_measure(void)
{
	if (clip.server && measure()) {
		keep_inside();
		clip_update();
	}
}

/* --- WMState: Clip = { Position = "x,y"; Collapsed = YES; Applications = (...) } ----- */

static WMPropList *dict_get(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v;
}

static void put_string(WMPropList *dict, const char *key, const char *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

static void save(void)
{
	char *path = state_path(), pos[64];
	WMPropList *state, *d, *k;

	dock_menus_refresh();
	if (path == NULL)
		return;
	state = WMReadPropListFromFile(path);
	if (state == NULL || !WMIsPLDictionary(state)) {
		if (state)
			WMReleasePropList(state);
		state = WMCreatePLDictionary(NULL, NULL);
	}
	/* its applications are dock.c's: the dictionary is kept, these two keys changed */
	d = dict_get(state, "Clip");
	if (d && WMIsPLDictionary(d))
		WMRetainPropList(d);
	else
		d = WMCreatePLDictionary(NULL, NULL);
	snprintf(pos, sizeof(pos), "%d,%d", clip.px, clip.py);
	put_string(d, "Position", pos);
	put_string(d, "Collapsed", clip.collapsed ? "YES" : "NO");
	put_string(d, "AutoCollapse", clip.autoCollapse ? "YES" : "NO");
	put_string(d, "Edge", edge_name(clip.edge));
	put_string(d, "Align", clip.align == ALONG_START ? "Start" : clip.align == ALONG_CENTER ? "Center" :
		   clip.align == ALONG_END ? "End" : "Free");
	k = WMCreatePLString("Clip");
	WMPutInPLDictionary(state, k, d);
	WMReleasePropList(k);
	WMReleasePropList(d);
	WMWritePropListToFile(state, path);
	WMReleasePropList(state);
	free(path);
}

static void load(void)
{
	char *path = state_path();
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *d, *v;

	free(path);
	d = dict_get(state, "Clip");
	v = dict_get(d, "Position");
	if (v && WMIsPLString(v))
		sscanf(WMGetFromPLString(v), "%d,%d", &clip.px, &clip.py);
	v = dict_get(d, "Edge");
	/* never placed yet: in the top left corner, fixed to the left side */
	clip.edge = edge_from_name(v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL,
				   dict_get(d, "Position") ? EDGE_NONE : EDGE_LEFT);
	v = dict_get(d, "Align");
	if (v && WMIsPLString(v)) {
		const char *s = WMGetFromPLString(v);

		clip.align = strcasecmp(s, "Start") == 0 ? ALONG_START : strcasecmp(s, "Center") == 0 ? ALONG_CENTER :
			strcasecmp(s, "End") == 0 ? ALONG_END : ALONG_FREE;
	} else
		clip.align = dict_get(d, "Position") ? ALONG_FREE : ALONG_START;	/* never placed: the top */
	v = dict_get(d, "Collapsed");
	clip.collapsed = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
	v = dict_get(d, "AutoCollapse");
	clip.autoCollapse = v && WMIsPLString(v) && WMGetFromPLString(v)[0] == 'Y';
	if (state)
		WMReleasePropList(state);
}

/* --- the place ------------------------------------------------------------------- */

/* the monitor ClipMonitor names, or the one it is on (All), else the first one */
static const char *wanted_monitor(void)
{
	return monitor_all("ClipMonitor") ? clip.monitor : defaults_string("ClipMonitor", "");
}

/* onto a monitor (by its connector), at the same place on it */
static void go_to(const char *name)
{
	struct wlr_box box;

	if (clip.server == NULL || clip.joined || !monitor_box(clip.server, name, &box, clip.monitor, sizeof(clip.monitor)))
		return;
	if (memcmp(&box, &clip.area, sizeof(box)) == 0)
		return;
	clip.area = box;
	keep_inside();
	clip_update();
	dock_refresh(clip.server);
}

/* dragged onto another monitor: ClipMonitor names it (All: it stays where it was put) */
static void remember_monitor(void)
{
	struct wlr_box box;
	char now[64];
	char id[256];

	if (monitor_all("ClipMonitor"))
		return;
	if (monitor_box(clip.server, defaults_string("ClipMonitor", ""), &box, now, sizeof(now)) &&
	    strcmp(now, clip.monitor) == 0)
		return;
	monitor_identity(clip.server, clip.monitor, id, sizeof(id));
	defaults_set("ClipMonitor", id);
}

/* ClipMonitor = All: the pointer rested at its side on another monitor: it goes there */
static int move_now(void *data)
{
	(void)data;
	if (clip.moveTo[0]) {
		go_to(clip.moveTo);
		clip.moveTo[0] = 0;
		hider_show(&clip.hider);
	}
	return 0;
}

static void follow_pointer(double lx, double ly)
{
	struct wlr_box o;
	const char *name;
	bool want = false;

	if (!monitor_all("ClipMonitor") || clip.joined)
		return;
	name = monitor_at(clip.server, lx, ly, &o);
	if (name && strcmp(name, clip.monitor) != 0) {
		/* at its side there, over the same stretch as here (free: over its place there) */
		int e = hide_edge(), x = o.x + clip.px, y = o.y + clip.py;

		if (clip.edge == EDGE_NONE)
			want = lx >= x && ly >= y && lx < x + TILE_SIZE && ly < y + TILE_SIZE;
		else
			want = edge_touched(&o, e, lx, ly, e == EDGE_TOP || e == EDGE_BOTTOM ? x : y,
					    (e == EDGE_TOP || e == EDGE_BOTTOM ? x : y) + TILE_SIZE);
	}
	if (want && strcmp(clip.moveTo, name) != 0) {
		int rest = defaults_int("DockRevealDelay", 400);

		snprintf(clip.moveTo, sizeof(clip.moveTo), "%s", name);
		wl_event_source_timer_update(clip.moveTimer, rest > 0 ? rest : 1);
	} else if (!want && clip.moveTo[0]) {
		clip.moveTo[0] = 0;
		wl_event_source_timer_update(clip.moveTimer, 0);
	}
}

void clip_output_changed(struct wm_server *server)
{
	if (wl_list_empty(&server->outputs))
		return;
	/* joined, it is where the Dock is (clip_join) */
	if (!clip.joined && !monitor_box(server, wanted_monitor(), &clip.area, clip.monitor, sizeof(clip.monitor)))
		return;
	keep_inside();
	clip_update();
	dock_check_join();	/* the places known now: beside the Dock, joined to it */
}

/* the icon yard leaves the corner when the Workspaces Dock is there and shown */
bool clip_reserves(void)
{
	return clip.server && enabled() && clip.hider.behavior != DOCK_AUTO_HIDE &&
		clip.hider.behavior != DOCK_DODGE && clip.px < TILE_SIZE && clip.py < TILE_SIZE;
}

/*
 * Fixed to a side and shown (Always on Top, Auto Raise & Lower), its place with
 * its icons is kept free of windows as the Dock's column is (dock_usable_area);
 * free, or Float on Top, it floats over them. Joined, the Dock's behavior decides (dock.c).
 */
bool clip_keeps_place(void)
{
	return clip.server && enabled() && clip.edge != EDGE_NONE && !(clip.taken && clip.moved) &&
		(clip.joined || clip.hider.behavior == DOCK_ON_TOP || clip.hider.behavior == DOCK_AUTO_RAISE);
}

/*
 * The same for workspace n, by its own behavior (ClipBehaviors), shown or
 * not: the maximized windows of each workspace fill the room it leaves
 * there, and do not move when another workspace is shown.
 */
bool clip_keeps_place_on(int n)
{
	int behavior = clip_workspace_behavior(n);	/* as set, not as the shown one has it yet */

	return clip.server && enabled() && clip.edge != EDGE_NONE && !(clip.taken && clip.moved) &&
		(clip.joined || behavior == DOCK_ON_TOP || behavior == DOCK_AUTO_RAISE);
}

/* the cells its icons take now (dock.c): its place grows */
void clip_set_extent(int x0, int y0, int x1, int y1)
{
	if (x0 == clip.x0 && y0 == clip.y0 && x1 == clip.x1 && y1 == clip.y1)
		return;
	clip.x0 = x0;
	clip.y0 = y0;
	clip.x1 = x1;
	clip.y1 = y1;
	if (clip.align != ALONG_FREE && clip.edge != EDGE_NONE && !clip.joined)
		keep_inside();	/* at the center or the end of its side: its icons counted again */
	else
		set_distance();
}

/* the pointer over it (not while it is hidden) */
bool clip_at(double lx, double ly)
{
	int x, y;

	/* joined, it shows as the Dock does; else not while out of the screen or faded out */
	if (clip.node == NULL || !enabled() || (!clip.joined && clip.hider.offset >= clip.hider.distance))
		return false;
	if (clip_opacity() <= 0.0f || (clip.joined && clip.scrolledOut))
		return false;
	clip_origin(&x, &y);
	return lx >= x && ly >= y && lx < x + TILE_SIZE && ly < y + TILE_SIZE;
}

/* shown while a tile is carried to it */
void clip_show(void)
{
	hider_show(&clip.hider);
}

/* --- the pointer -------------------------------------------------------------------- */

/* the pointer at a side its place is along, over that stretch */
static bool touches(int e, double lx, double ly)
{
	bool across = e == EDGE_TOP || e == EDGE_BOTTOM;
	struct wlr_box box;

	place_box(&box);
	return edge_touched(&clip.area, e, lx, ly, across ? box.x : box.y,
			    across ? box.x + box.width : box.y + box.height);
}

/* the pointer where it waits hidden: the side it went out through, or is fixed to when it fades */
static bool at_edge(double lx, double ly)
{
	int other;

	if (fading())
		return clip.edge != EDGE_NONE && touches(clip.edge, lx, ly);
	other = corner_edge();
	/* an L in a corner: both sides of the corner bring it */
	if (other != EDGE_NONE && touches(other, lx, ly))
		return true;
	return touches(other != EDGE_NONE ? clip.edge : hide_edge(), lx, ly);
}

struct hider *clip_waits_at(const char *monitor, double x, double y)
{
	if (clip.server == NULL || !enabled() || clip.joined || strcmp(monitor, clip.monitor) != 0 ||
	    !hider_waits(&clip.hider) || !at_edge(x, y))
		return NULL;
	return &clip.hider;
}

/* the pointer moved: the hover light, the pressed corner, the move; true when it is its */
static void autocollapse(bool in);

bool clip_motion(double lx, double ly)
{
	bool over = clip_at(lx, ly);
	int pushed = clip.down ? corner_at((int)lx - clip.area.x - clip.px, (int)ly - clip.area.y - clip.py) : CLIP_IDLE;
	struct wlr_box box;
	bool atEdge, inside;

	if (clip.server == NULL || !enabled())
		return false;
	if (clip.taken) {
		/* pressed away from its corners: dragged, it goes with the pointer (handleDockMove) */
		if (!clip.moved && (abs((int)lx - clip.startX) > DRAG_DISTANCE || abs((int)ly - clip.startY) > DRAG_DISTANCE) &&
		    touch_hold_drag(&clip.hold, (int)lx - clip.startX, (int)ly - clip.startY))
			clip.moved = true;
		if (clip.moved) {
			int rawX, rawY;

			if (clip.joined)
				dock_clip_unjoin();	/* off the Dock while carried: joined again if dropped on it */
			{
				const char *name = monitor_at(clip.server, lx, ly, NULL);
				struct wlr_box box;

				if (name && strcmp(name, clip.monitor) != 0 &&
				    monitor_box(clip.server, name, &box, clip.monitor, sizeof(clip.monitor)))
					clip.area = box;	/* onto another monitor */
				carryX = lx;
				carryY = ly;
				measure();
			}
			clip.px = (int)lx - clip.dx - clip.area.x;
			clip.py = (int)ly - clip.dy - clip.area.y;
			rawX = clip.px;
			rawY = clip.py;
			/* near a side: fixed to it, where it is put along it; away from all: free */
			clip.align = ALONG_FREE;
			clip.edge = edge_carried(&clip.area, clip.px, clip.py, TILE_SIZE, dock_line_axis(true), SNAP);
			keep_inside();
			carry_offset(clip.server, &clip.area, TILE_SIZE, clip.px, clip.py, rawX, rawY, lx, ly,
				     &clip.carryOffX, &clip.carryOffY);
			/* only moved while carried, it and the icons stuck to it: laid out (the place the
			 * windows leave) when put down */
			place();
			dock_clip_moving();	/* its icons as they are around it, all the way */
		}
		return true;
	}
	follow_pointer(lx, ly);
	if (clip.joined)
		goto light;	/* shown and hidden as the Dock is */
	place_box(&box);
	inside = lx >= box.x && ly >= box.y && lx < box.x + box.width && ly < box.y + box.height;
	autocollapse(inside || over);
	atEdge = at_edge(lx, ly);
	hider_motion(&clip.hider, atEdge, fading() && inside, inside, over, clip.server->seat->pointer_state.button_count > 0);
light:
	if (pushed != clip.pressed)
		pushed = CLIP_IDLE;
	if (over != clip.hover) {
		/* HelpBalloons: what it does */
		struct wlr_box tile = { clip.area.x + clip.px, clip.area.y + clip.py, TILE_SIZE, TILE_SIZE };

		if (over && defaults_bool("HelpBalloons", false))
			balloon_show(clip.server, &clip, _("Workspaces dock: its arrows change the workspace, a double click "
				       "hides its icons, the right button its menu"), &tile);
		else
			balloon_hide(&clip);
	}
	if (over != clip.hover || pushed != clip.pushed) {
		clip.hover = over;
		clip.pushed = pushed;
		clip_update();
	}
	return over || clip.down;
}

/*
 * To the next or the previous workspace from its arrows or the wheel: it
 * stays shown however it shows there, until the pointer leaves it.
 */
static void step(int direction, bool make)
{
	int n = workspace_neighbour(direction, make);

	if (n < 0)
		return;
	workspace_switch(clip.server, n);	/* its behavior there set (clip_behavior_sync) */
	hider_hold_shown(&clip.hider);
}

static void toggle_collapsed(void)
{
	clip.collapsed = !clip.collapsed;
	set_distance();	/* its icons hidden: only its tile goes out */
	save();
	dock_refresh(clip.server);
}

/*
 * Autocollapse (its menu): the pointer away ClipAutocollapseDelay (1000 ms)
 * hides its icons, back over it ClipAutoexpandDelay (600 ms) shows them.
 */
static int collapse_now(void *data)
{
	(void)data;
	if (clip.collapseWant == 1 && !clip.collapsed)
		toggle_collapsed();
	else if (clip.collapseWant == 0 && clip.collapsed)
		toggle_collapsed();
	clip.collapseWant = -1;
	return 0;
}

static void autocollapse(bool in)
{
	int want = in ? 0 : 1, delay;

	if (!clip.autoCollapse || clip.collapseTimer == NULL)
		return;
	if ((want == 1) == clip.collapsed) {
		/* already so: nothing to wait for */
		clip.collapseWant = -1;
		wl_event_source_timer_update(clip.collapseTimer, 0);
		return;
	}
	if (clip.collapseWant == want)
		return;
	clip.collapseWant = want;
	delay = defaults_int(want ? "ClipAutocollapseDelay" : "ClipAutoexpandDelay", want ? 1000 : 600);
	wl_event_source_timer_update(clip.collapseTimer, delay > 0 ? delay : 1);
}

static void menu_autocollapse(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	clip.autoCollapse = !clip.autoCollapse;
	clip.collapseWant = -1;
	save();
}

static void menu_rename(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	workspace_rename(clip.server, workspace_current());
}

static void menu_map(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	workspace_map_open(clip.server);
}

static void menu_collapse(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	toggle_collapsed();
}

static void menu_join(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	dock_join(!clip.joined);
}

static void menu_dynamic(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	defaults_set("DynamicWorkspaces", workspace_dynamic() ? "NO" : "YES");
	workspace_prune();
	clip_update();
}

static void menu_title(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	defaults_set("ShowClipTitle", defaults_bool("ShowClipTitle", false) ? "NO" : "YES");
	clip_repaint();
}

/* ClipIcon: Grid (the workspaces as squares, SVG) or Classic (Window Maker's paper clip) */
static void menu_icon(WMWidget *self, void *data)
{
	(void)self;
	defaults_set("ClipIcon", data ? "Grid" : "Classic");
	clip_repaint();
}

static bool set_title(WMMenuItem *item, const char *title)
{
	if (strcmp(WMGetMenuItemTitle(item), title) == 0)
		return false;
	WMSetMenuItemTitle(item, title);
	return true;
}

/* an entry of its menu as things are now: its check mark or its title; true when it changed */
static bool mark_item(WMMenuItem *item)
{
	WMAction *action = WMGetMenuItemAction(item);
	int state;

	if (action == menu_collapse)
		return set_title(item, clip.collapsed ? _("Show Icons") : _("Hide Icons"));
	if (action == menu_autocollapse)
		return set_title(item, clip.autoCollapse ? _("Stop Autocollapsing") : _("Autocollapse"));
	if (action == menu_join)
		return set_title(item, clip.joined ? _("Separate from the Dock") : _("Join the Dock"));
	if (action == menu_icon)
		state = (strcasecmp(defaults_string("ClipIcon", "Grid"), "Grid") == 0) == (WMGetMenuItemData(item) != NULL);
	else if (action == menu_dynamic)
		state = workspace_dynamic();
	else if (action == menu_title)
		state = defaults_bool("ShowClipTitle", false);
	else
		return dock_mark_item(item);
	if (WMGetMenuItemState(item) == state)
		return false;
	WMSetMenuItemState(item, state);
	return true;
}

void clip_menu_refresh(void)
{
	if (clip.menu)
		dock_mark_menu(clip.menu, mark_item);
}

/* the menu, or one of its submenus, torn off and kept on the screen */
static bool has_torn_copy(WMMenu *menu)
{
	int i;

	if (WMGetTornOffCopy(menu))
		return true;
	for (i = 0; i < WMGetMenuItemCount(menu); i++) {
		WMMenu *sub = WMGetMenuItemSubmenu(WMGetMenuItemAt(menu, i));

		/* the workspaces' is shared, not this menu's */
		if (sub && sub != workspace_menu() && has_torn_copy(sub))
			return true;
	}
	return false;
}

static void open_menu(int x, int y)
{
	WMMenuItem *item;

	if (clip.menu && !WMIsMenuVisible(clip.menu) && !has_torn_copy(clip.menu)) {
		WMDestroyMenu(clip.menu);	/* made again: the monitors may have changed */
		clip.menu = NULL;
	}
	if (clip.menu == NULL) {
		clip.menu = WMCreateMenu(frame_screen(), _("Workspaces Dock"));
		item = WMAddMenuItem(clip.menu, _("Workspaces"), NULL, NULL);
		WMSetMenuItemSubmenu(item, workspace_menu());	/* shared with the root menu */
		WMSetMenuItemIconName(clip.menu, item, "user-desktop");
		item = WMAddMenuItem(clip.menu, _("Rename Workspace"), menu_rename, NULL);
		WMSetMenuItemIconName(clip.menu, item, "edit-rename");
		item = WMAddMenuItem(clip.menu, _("Workspace Map"), menu_map, NULL);
		WMSetMenuItemIconName(clip.menu, item, "view-grid");
		WMAddMenuItem(clip.menu, clip.collapsed ? _("Show Icons") : _("Hide Icons"), menu_collapse, NULL);
		WMAddMenuItem(clip.menu, clip.autoCollapse ? _("Stop Autocollapsing") : _("Autocollapse"), menu_autocollapse, NULL);
		WMAddMenuItem(clip.menu, clip.joined ? _("Separate from the Dock") : _("Join the Dock"), menu_join, NULL);
		{
			WMMenu *icon = WMCreateMenu(frame_screen(), _("Icon"));
			WMSetMenuShowsIndicators(icon, True);
			WMAddMenuItem(icon, _("Classic"), menu_icon, NULL);
			WMAddMenuItem(icon, _("Workspace Grid"), menu_icon, (void *)1);
			WMAddMenuSubmenu(clip.menu, _("Icon"), icon);
		}
		WMSetMenuShowsIndicators(clip.menu, True);
		WMAddMenuItem(clip.menu, _("Dynamic Workspaces"), menu_dynamic, NULL);
		WMAddMenuItem(clip.menu, _("Show Workspace Name"), menu_title, NULL);
		dock_add_position_items(clip.menu, true);
		WMAddMenuSeparator(clip.menu);
		dock_add_behavior_items(clip.menu, true);
		clip_menu_refresh();
	}
	if (WMIsMenuVisible(clip.menu))
		WMCloseMenu(clip.menu);
	else {
		/* beside its tile, toward the inside of the screen, as the Dock's menus */
		struct wlr_box box = { 0, 0, TILE_SIZE, TILE_SIZE };

		clip_origin(&box.x, &box.y);
		if (!menu_popup_beside(clip.server, clip.menu, &box, edge_away(clip.edge)))
			WMPopUpMenuAtPoint(clip.menu, NULL, x, y);
	}
	embed_run();
}

/* a button over it (or let go after one went down on it): true when it was its */
bool clip_button(struct wm_server *server, uint32_t button, bool pressed)
{
	int x = (int)server->cursor->x, y = (int)server->cursor->y, cx, cy;
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	bool control = kb && (wlr_keyboard_get_modifiers(kb) & WLR_MODIFIER_CTRL);

	if (!pressed) {
		int corner;

		if (clip.taken) {
			if (clip.moved && glideSize.on) {
				/* put down before it had its new size: it has it now, still under the pointer */
				glideSize.start -= SIZE_GLIDE_MS;
				clip.size = size_glide_step(&glideSize, &clip.dx, &clip.dy);
				clip_motion(carryX, carryY);
			}
			clip.taken = false;
			if (clip.hold.cancelled) {
				clip_show_ghost(false, 0, 0);
				return true;	/* a finger slid off it: neither moved nor clicked */
			}
			if (clip.moved) {
				save();
				dock_clip_dropped(strcmp(clip.monitor, clip.takeMonitor) == 0);	/* on the Dock's line: joined to it */
				if (!clip.joined)
					remember_monitor();
			} else {
				long t = now_ms();

				/* a double click hides its icons, or shows them (Window Maker's toggleCollapsed);
				 * joined to the Dock, everything goes into it, and comes back */
				if (t - clip.lastClick < defaults_int("DoubleClickTime", 250)) {
					if (clip.joined)
						dock_toggle_all_hidden();
					else
						toggle_collapsed();
					t = 0;
				}
				clip.lastClick = t;
			}
			return true;
		}
		if (!clip.down)
			return false;
		corner = clip.pushed;
		clip.down = false;
		clip.pressed = clip.pushed = CLIP_IDLE;
		clip_update();
		if (corner != CLIP_IDLE)
			step(corner == CLIP_FORWARD ? 1 : -1, control);
		return true;
	}
	if (!clip_at(x, y))
		return false;
	clip_origin(&cx, &cy);
	if (button == 0x111) {	/* BTN_RIGHT: its menu */
		open_menu(x, y);
		return true;
	}
	if (button == 0x110) {	/* BTN_LEFT: a corner, else maybe moved */
		int corner = corner_at(x - cx, y - cy);

		if (corner != CLIP_IDLE) {
			clip.down = true;
			clip.pressed = clip.pushed = corner;
			clip_update();
		} else {
			clip.taken = true;
			clip.moved = false;
			snprintf(clip.takeMonitor, sizeof(clip.takeMonitor), "%s", clip.monitor);
			clip.startX = x;
			clip.startY = y;
			clip.dx = x - cx;
			clip.dy = y - cy;
			touch_hold_begin(&clip.hold);
		}
	}
	return true;
}

/* the wheel over it: the next or the previous workspace */
bool clip_axis(struct wm_server *server, double delta)
{
	static double sum;

	if (!clip_at(server->cursor->x, server->cursor->y))
		return false;
	sum += delta;
	if (sum >= 10 || sum <= -10) {
		step(sum > 0 ? 1 : -1, false);
		sum = 0;
	}
	return true;
}

/*
 * Joined to the Dock (dock.c places it in a cell of the Dock, x, y on the
 * screen, and says how far the Dock is out), or apart again.
 */
void clip_join(bool joined, int edge, int x, int y, int offx, int offy, const struct wlr_box *area, float opacity)
{
	int was = clip_tile_size();

	clip.joined = joined;
	clip.joinOpacity = opacity;
	if (joined) {
		if (area) {
			/* the Dock's monitor (looked at each time: another one may have taken the place of one unplugged) */
			const char *name = clip.server ? monitor_at(clip.server, area->x + 1, area->y + 1, NULL) : NULL;

			clip.area = *area;
			if (name)
				snprintf(clip.monitor, sizeof(clip.monitor), "%s", name);
		}
		clip.edge = edge;
		clip.px = x - clip.area.x;
		clip.py = y - clip.area.y;
		clip.joinOffX = offx;
		clip.joinOffY = offy;
	} else {
		clip.size = tile_size_on(clip.monitor);	/* its own size again */
		if (clip.size != was) {
			scale_hold(was, clip.size);
			keep_inside();
		}
		set_distance();
		hider_show(&clip.hider);	/* apart again: shown, until the pointer leaves */
	}
	clip_update();
}

/* joined, its cell of the Dock scrolled out of sight along the Dock's line (dock.c), or in it again */
void clip_join_scrolled(bool out)
{
	out = out && clip.joined;
	if (out == clip.scrolledOut)
		return;
	clip.scrolledOut = out;
	place();
}

/* joined, a frame of the Dock's slide: as far out and as faded as the Dock, only moved */
void clip_join_move(int offx, int offy, float opacity)
{
	if (!clip.joined)
		return;
	clip.joinOffX = offx;
	clip.joinOffY = offy;
	clip.joinOpacity = opacity;
	place();
}

/* apart from the Dock: one tile in from the side (the larger of the two docks'), free */
void clip_step_inside(int edge)
{
	int step = TILE_SIZE > dock_tile_size() ? TILE_SIZE : dock_tile_size();

	clip.px += edge == EDGE_LEFT ? step : edge == EDGE_RIGHT ? -step : 0;
	clip.py += edge == EDGE_TOP ? step : edge == EDGE_BOTTOM ? -step : 0;
	clip.edge = EDGE_NONE;
	keep_inside();
	save();
	clip_update();
}

bool clip_set_collapsed(bool collapsed)
{
	if (clip.collapsed == collapsed)
		return false;
	clip.collapsed = collapsed;
	save();
	return true;
}

/* fixed to a side from its menu, at the place along it it had (its start, if free); or free */
void clip_set_edge(int edge)
{
	if (edge < EDGE_LEFT || edge > EDGE_NONE)
		return;
	clip.edge = edge;
	clip.align = edge == EDGE_NONE ? ALONG_FREE : clip.align == ALONG_FREE ? ALONG_START : clip.align;
	keep_inside();
	save();
	clip_update();
	dock_refresh(clip.server);
}

/* at the start (0), the center (1) or the end (2) of the side it is fixed to, from its menu */
void clip_set_place(int place)
{
	if (clip.edge == EDGE_NONE || place < 0 || place > 2)
		return;
	clip.align = ALONG_START + place;
	clip_set_edge(clip.edge);
}

/* that place along its side, -1: where it was put, or free */
/* the connector of the monitor it is on (joined, the Dock's) */
const char *clip_monitor(void)
{
	return clip.monitor;
}

int clip_place(void)
{
	return clip.edge == EDGE_NONE || clip.align == ALONG_FREE ? -1 : clip.align - ALONG_START;
}

/* ClipBehaviors = (OnTop, DodgeWindows, ...): the workspace's; not said, AutoRaiseLower */
int clip_workspace_behavior(int workspace)
{
	WMPropList *list = defaults_get("ClipBehaviors"), *v;

	if (list && WMIsPLArray(list) && workspace >= 0 && workspace < WMGetPropListItemCount(list) &&
	    (v = WMGetFromPLArray(list, workspace)) != NULL && WMIsPLString(v))
		return dock_behavior_named(WMGetFromPLString(v), DOCK_AUTO_RAISE);
	return DOCK_AUTO_RAISE;
}

/* chosen in its menu for a workspace: ClipBehaviors written, the ones before it as they show now */
void clip_set_workspace_behavior(int workspace, int behavior)
{
	WMPropList *list, *v;
	int i;

	if (workspace < 0)
		return;
	list = WMCreatePLArray(NULL);
	for (i = 0; i <= workspace; i++) {
		v = WMCreatePLString(dock_behavior_name(i == workspace ? behavior : clip_workspace_behavior(i)));
		WMAddToPLArray(list, v);
		WMReleasePropList(v);
	}
	/* the ones after it kept as they are */
	v = defaults_get("ClipBehaviors");
	for (; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++)
		WMAddToPLArray(list, WMGetFromPLArray(v, i));
	defaults_set_plist("ClipBehaviors", list);
	WMReleasePropList(list);
}

/* the current workspace's behavior: true when it changed */
static bool sync_behavior(void)
{
	return hider_set_behavior(&clip.hider, clip_workspace_behavior(workspace_current()));
}

/* another workspace shown: how it shows there */
void clip_behavior_sync(void)
{
	if (clip.server && sync_behavior())
		dock_refresh(clip.server);	/* the icon yard: the corner free or not; the maximized windows */
	dock_menus_refresh();	/* this workspace's behavior checked */
}

void clip_workspace_shown(void)
{
	if (clip.server)
		hider_workspace_shown(&clip.hider);
}

/* ClipBehaviors read again (its menu, WPrefs) */
void clip_apply_behavior(void)
{
	if (clip.server == NULL)
		return;
	if (sync_behavior())
		dock_refresh(clip.server);	/* the icon yard: the corner free or not */
	go_to(wanted_monitor());	/* ClipMonitor changed (its menu, WPrefs) */
}

void clip_init(struct wm_server *server)
{
	clip.server = server;
	clip.edge = EDGE_NONE;
	load();
	clip.joinOpacity = 1.0f;
	clip.moveTimer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), move_now, NULL);
	hider_init(&clip.hider, server, hider_changed, hider_moved, menu_open, covered);
	clip.hider.monitor = clip.monitor;
	clip.hider.raiseKey = "ClipAutoraiseDelay";	/* 600 ms */
	clip.hider.lowerKey = "ClipAutolowerDelay";	/* 1000 ms */
	clip.collapseWant = -1;
	clip.collapseTimer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), collapse_now, NULL);
	clip_output_changed(server);
	clip_apply_behavior();
	dock_check_join();	/* beside the Dock: joined to it */
}

/* Window Maker's ClipRaiseLowerKey */
void clip_raise_lower(void)
{
	if (clip.server)
		hider_raise_lower(&clip.hider);
}

/* joined to the Dock: its node, which the Dock's copies on the other monitors show too */
struct wlr_scene_buffer *clip_joined_node(void)
{
	return clip.server && clip.joined && enabled() ? clip.node : NULL;
}

/* a line in the theme's accent around the place it will take: seen under the Workspaces Dock carried */
static void paint_ring(WMScreen *scr, uint32_t *pixels, size_t stride, void *data)
{
	int size = *(const int *)data;
	WMPainter *p = WMCreateImagePainter(scr, pixels, size, size, (unsigned)(stride / 4), 1.0);

	if (p == NULL)
		return;
	WMPaintRoundRectOutline(p, WMAccentColor(scr), 0, 0, size, size,
				WMInterfaceCornerRadius(scr, WICControl) * size / 64.0, 3);
	WMDestroyPainter(p);
}

/*
 * Carried beside the Dock, the place it will take there (x, y), dimmed, as
 * an icon carried to a dock shows its own (dock.c: show_ghost), over the
 * Workspaces Dock carried (held near that place, it would hide it), with a
 * line in the accent around it; not shown when show is false.
 */
void clip_show_ghost(bool show, int x, int y)
{
	int size = dock_tile_size();	/* the cell's */

	if (!show || clip.node == NULL || clip.node->buffer == NULL) {
		if (clip.ghost) {
			wlr_scene_node_destroy(&clip.ghost->node);
			clip.ghost = NULL;
		}
		if (clip.ghostRing) {
			wlr_scene_node_destroy(&clip.ghostRing->node);
			clip.ghostRing = NULL;
		}
		return;
	}
	if (clip.ghost == NULL) {
		clip.ghost = wlr_scene_buffer_create(clip.node->node.parent, clip.node->buffer);
		if (clip.ghost == NULL)
			return;
		wlr_scene_buffer_set_opacity(clip.ghost, 0.45f);
		wlr_scene_buffer_set_dest_size(clip.ghost, size, size);
		wlr_scene_node_place_above(&clip.ghost->node, &clip.node->node);	/* seen over it, held near */
	}
	if (clip.ghostRing == NULL) {
		struct wlr_buffer *ring = frame_paint_buffer(size, size, paint_ring, &size);

		if (ring) {
			clip.ghostRing = wlr_scene_buffer_create(clip.node->node.parent, ring);
			wlr_buffer_drop(ring);
			if (clip.ghostRing)
				wlr_scene_node_place_above(&clip.ghostRing->node, &clip.ghost->node);
		}
	}
	wlr_scene_node_set_position(&clip.ghost->node, x, y);
	if (clip.ghostRing)
		wlr_scene_node_set_position(&clip.ghostRing->node, x, y);
}
