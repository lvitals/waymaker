# 10. Dockapps, docks and effects

## Dockapps — `WDockApp.h`

A dockapp is a small live picture in a tile of the Dock (a clock, a CPU
graph, the battery), as in Window Maker. On Waymaker (and any compositor
with `zwlmaker_icon_manager_v1`) its surface becomes the content of a tile,
sized by the compositor; elsewhere it is a small window. The host does
everything else: it opens the screen, repaints, runs the timer, passes the
pointer and quits with Escape or Q.

A dockapp is a `DockAppSpec` and its callbacks:

```c
#include <WINGs/WDockApp.h>

static void draw(DockApp *app, Canvas *cv, void *data)
{
	double w = canvas_width(cv), h = canvas_height(cv);

	canvas_clear(cv, 0xff202830u);                       /* 0xAARRGGBB, straight */
	canvas_ellipse_ring(cv, w / 2, h / 2, w / 2 - 4, h / 2 - 4, 3, 3, 0xff3a4a5au);
	canvas_bezel(cv, 0, 0, w, h, 1, 0);                  /* the sunken display */
}

static void overlay(DockApp *app, WMPainter *p, unsigned width, unsigned height, void *data)
{
	WMScreen *scr = dockapp_screen(app);
	WMFont *font = WMBoldSystemFontOfSize(scr, 18);
	WMColor *fill = WMWhiteColor(scr), *outline = WMBlackColor(scr);

	dockapp_outlined_string(p, font, fill, outline, 8, 8, "42");
	WMReleaseFont(font);
	WMReleaseColor(fill);
	WMReleaseColor(outline);
}

static void tick(DockApp *app, void *data)
{
	dockapp_redraw(app);
}

int main(int argc, char **argv)
{
	DockAppSpec spec;

	memset(&spec, 0, sizeof(spec));
	spec.name = "WayExample";           /* app_id: the Dock keeps the tile by it */
	spec.title = N_("Example");         /* shown in the session's language */
	spec.draw = draw;
	spec.overlay = overlay;
	spec.tick = tick;
	spec.interval_ms = 1000;
	spec.align_second = 1;              /* on the full second */
	return dockapp_run(&argc, argv, &spec);
}
```

| Field of `DockAppSpec` | Meaning |
|---|---|
| `name`, `title` | app_id; title in English marked `N_()` |
| `width`, `height` | 0: `DOCKAPP_SIZE` (the compositor may choose another) |
| `window` | an ordinary resizable window instead of a tile |
| `draw(app, cv, data)` | the picture, on a `Canvas` of the tile's size |
| `overlay(app, painter, w, h, data)` | text over it in libwings fonts |
| `pointer(app, x, y, data)` | the pointer, `x`, `y` from 0 to 1 (beyond: outside) |
| `button(app, b, x, y, data)` | a button pressed (1 left, 2 middle, 3 right) |
| `tick(app, data)`, `interval_ms`, `align_second` | the timer |
| `data` | the program's |

Functions: `dockapp_run`, `dockapp_redraw`, `dockapp_quit`,
`dockapp_screen`, `dockapp_output_count`, `dockapp_outlined_string`.
[`libwings/examples/dockapp.c`](../../../libwings/examples/dockapp.c) is the
smallest complete one; `apps/dockapps/` holds Waymaker's.

### A window of the dockapp's own — `DockWindow`

A calendar, a detailed graph: a window drawn on a canvas as the dockapp is.
Closing it hides it; in the Dock it belongs to the dockapp's tile.

```c
DockWindowSpec ws;
memset(&ws, 0, sizeof(ws));
ws.name = "WayExampleDetails";
ws.title = N_("Details");
ws.width = 320;
ws.height = 200;
ws.resizable = 1;
ws.draw = drawDetails;                 /* paints every pixel */
DockWindow *w = dockwindow_create(app, &ws);
dockwindow_show(w);
```

`DockWindowSpec` also takes `fullscreen`, `button`, `key`, `drag`,
`content_size` (a picture larger than the window scrolls), `max_zoom`,
`list_scroll`. Functions: `dockwindow_create`,
`dockwindow_create_on_output`, `dockwindow_show`, `dockwindow_hide`,
`dockwindow_destroy`, `dockwindow_visible`, `dockwindow_redraw`,
`dockwindow_redraw_rect` and `dockwindow_partial` (an animation: only a part drawn again),
`dockwindow_size`, `dockwindow_zoom`, `dockwindow_set_list`,
`dockwindow_list_room`, `dockwindow_set_selection`.

### The canvas — `WCanvas.h`

Anti-aliased 2D drawing without cairo, into premultiplied ARGB32 pixels.
Colors are given straight as `0xAARRGGBB`.

| Function | Purpose |
|---|---|
| `canvas_create`, `canvas_destroy`, `canvas_clear`, `canvas_get` | the buffer |
| `canvas_move_to`, `canvas_line_to`, `canvas_close_path`, `canvas_rectangle`, `canvas_ellipse` | a path of closed contours |
| `canvas_fill(cv, argb)`, `canvas_clear_path` | filled with the non-zero rule |
| `canvas_fill_rect`, `canvas_line`, `canvas_ellipse_ring`, `canvas_bezel` | shortcuts |
| `canvas_set_scale(cv, k, ox, oy)`, `canvas_width`, `canvas_height` | a layout made for one size drawn sharp at another |
| `canvas_zoom`, `canvas_frame_width`, `canvas_frame_height` | the zoom and the window around |
| `canvas_to_rgba` | RGBA bytes (an `RImage`) |

### Joining the list of dockapps — `WDockApps.h`

WPrefs and the Dock offer the dockapps that are installed and can work on
this computer. A dockapp made apart from Waymaker joins them with a desktop
entry in `~/.local/share/waymaker/dockapps/` or
`/usr/share/waymaker/dockapps/`, named after its program:

```ini
[Desktop Entry]
Type=Application
Name=Example
Comment=What it shows; what a click does
Exec=wayexample
Icon=wayexample
X-Waymaker-Needs=battery
```

`X-Waymaker-Needs` is `proc`, `battery`, `sound` or `bluetooth` (optional).
Functions: `WMDockAppCount`, `WMDockAppAt`, `WMDockAppFind`,
`WMDockAppCheck` (available, not installed, cannot run here and why),
`WMRescanDockApps`, `WMProgramInstalled`, `WMProgramRunning`, and the
`WMHas…` checks of [chapter 9](09-desktop-and-system.md#batteries-and-lights--wpowersupplyh-wbacklighth).

## The look of the docks — `WDock.h`

Programs that show docks or launchers draw the same tiles as Waymaker:

| Function | Draws |
|---|---|
| `WMPaintDockTile(scr, pixels, size, stride, icon, flags)` | a tile: `WMTileHover`, `WMTilePressed`, `WMTileNotRunning` (three dots), `WMTileRunningMark`, `WMTileRunningDot`, `WMTileActive`, `WMTileOutline`, `WMTileDimmed`... |
| `WMPaintClipTile(scr, pixels, size, stride, &clip)` | the Clip (`WMClipClassic` paper clip or `WMClipGrid` workspaces) |
| `WMPaintIconOutline` | a dark line around a pale icon |
| `WMCreateClipIconPixmap`, `WMCreateDockLogoPixmap`, `WMCreateWorkspaceGridPixmap` | their pictures at any size |
| `WMDockIconSize(tileSize)` | the icon's room on a tile |

## Animations — `WEffects.h`

The motion of the effects without a display: each is a small state stepped
frame by frame; whoever shows it draws the frame and waits its delay.

| Effect | Functions |
|---|---|
| iconification (Zoom, Twist, Flip, random) | `WMIconifyAnimationStart`, `WMIconifyAnimationStep`, `WMIconifyStyleFromName`, `WMIconifyStyleName`, `WMWindowBirthBox` |
| shapes of a frame | `WMEffectShapeBounds`, `WMEffectDrawShape`, `WMEffectShapePieces`, `WMEffectDrawPiece` |
| kaboom of an icon (Explode, Spread, Bounce, Dissolve, Zoom, Fall, Fade, Twist) | `WMKaboomStart`, `WMKaboomStartStyle`, `WMKaboomStep`, `WMKaboomPieceX`, `WMKaboomDrawTwist`, `WMKaboomStyleFromName` |
| bounce of a starting appicon | `WMBounceDirectionFor`, `WMBounceStart`, `WMBounceStep` |
| a mark coming in and out (Slide, Fade, Pulse, Nudge) | `WMMarkEffectFromName`, `WMMarkEffectDuration`, `WMMarkEffectAt` |
| a panel sliding in and out | `WMRevealStyleFromName`, `WMRevealDuration`, `WMRevealAt` |
| speeds and easing | `WMIconSlideSteps`, `WMIconSlideAt`, `WMAnimationSpeedScale`, `WMShadeDuration`, `WMDockSlideStep`, `WMEaseInOut`, `WMEaseOut` |
| a hot corner's ripple | `WMDrawCornerRipple` |

```c
WMIconifyAnimation a;
WMEffectShape shape;

if (WMIconifyAnimationStart(&a, WMIconifyZoom, windowBox, iconBox, NULL))
	while (WMIconifyAnimationStep(&a, &shape)) {
		draw(&shape);              /* WMEffectDrawShape into a buffer */
		wait(a.delay);             /* from a timer, never sleeping in the loop */
	}
```
