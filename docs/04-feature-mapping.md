# 04 — Feature mapping: Window Maker → Waymaker

Each Window Maker feature, where it lives today and what it becomes on Wayland.
Feasibility: ✅ direct · 🟡 needs adaptation · 🔴 needs research or an own protocol.

## Windows and decorations

| Feature | Origin | On Wayland | Phase | Feas. |
|---|---|---|---|---|
| Title bar, buttons, resize bar | `framewin.c` | server side decoration (`xdg-decoration`) in `wlr_scene_buffer` | F3 | ✅ |
| Apps with their own decoration (GTK CSD) | — | ask for SSD; if refused, no frame (as with borderless Motif apps under X) | F3 | 🟡 |
| Textures and themes (`.style`, `.themed`) | `texture.c`, `defaults.c` | identical, through wraster | F1/F3 | ✅ |
| Shade | `actions.c` | clip the window tree at the title bar height; the client is not resized | F5 | ✅ |
| Maximize, vertical/horizontal, halves, *Maximus* | `actions.c` | `xdg_toplevel.configure` with a size | F5 | ✅ |
| Fullscreen | `actions.c` | `set_fullscreen` + `WMFullscreenLevel` | F2 | ✅ |
| Omnipresent, always on top/bottom | `winmenu.c` | scene level + per workspace flag | F5 | ✅ |
| Attribute inspector | `winspector.c` | libwings embedded; key `app_id` or `WM_CLASS` | F5 | ✅ |
| Per window attributes (`instance.class`) | `WMWindowAttributes` | class `app_id`, instance the `xdg-toplevel-tag-v1` tag, else the title; `WM_CLASS` on XWayland | F5 | ✅ |
| No appicon for a window (`NoAppIcon`) | `WMWindowAttributes` | attribute; on XWayland also `_NET_WM_WINDOW_TYPE_SPLASH`, `DOCK`, `NOTIFICATION`… | F5 | ✅ |
| Automatic placement | `placement.c` | same logic; only the geometry calls change | F5 | ✅ |
| Click / sloppy focus, auto-raise | `event.c` | `wlr_seat` events | F3 | ✅ |
| Client sets its own position | X: `XMoveWindow` | **does not exist** on Wayland; the compositor decides | — | — |

## Icons and applications

| Feature | Origin | On Wayland | Phase | Feas. |
|---|---|---|---|---|
| One appicon per application | `appicon.c`, `application.c` | group by `app_id` (+ PID); `WM_CLASS` on XWayland | F5 | ✅ |
| Icon image | `_NET_WM_ICON`, `WMWindowAttributes` | `xdg-toplevel-icon-v1` → `.desktop` + icon theme → user attribute | F5 | ✅ |
| Miniwindow | `icon.c` | minimized `xdg_toplevel`; icon in the icon area | F5 | ✅ |
| Window preview in the miniwindow | `MiniwindowPreviewBalloons` | render the window tree to a texture (`wlr_scene` → `wlr_buffer`) | F5 | 🟡 |
| Hide application | `application.c` | unmap every view of the group | F5 | ✅ |
| Command to relaunch the app | `WM_COMMAND` | `Exec` of the `.desktop` by `app_id`; else `/proc/PID/cmdline` | F6 | 🟡 |
| Dock, Clip, Drawers | `dock.c`, `dockedapp.c` | inside the compositor, in `WMDockLevel` | F6 | ✅ |
| X11 dockapps (wmclock, wmcpuload…) | `icon_window` + `WithdrawnState` | native XWayland (`wlr_xwayland`), handling the case in the xwm | F6 | 🔴 |
| Native Wayland dockapps | — | `waymaker-dockapp-v1` protocol (64×64 surface, "dockapp" role) | F6 | 🔴 |
| Drop a file on a dock icon | `xdnd.c` | `wl_data_device` with an internal target | F6 | 🟡 |

## Menus and navigation

| Feature | Origin | On Wayland | Phase | Feas. |
|---|---|---|---|---|
| Root menu (`WMRootMenu`, `OPEN_MENU`, `EXEC`, `SHEXEC`, `WORKSPACE_MENU`…) | `rootmenu.c`, `menu.c` | internal; click on the background or a shortcut | F5 | ✅ |
| Tear-off, draggable menus | `menu.c` | nodes in `WMMainMenuLevel` | F5 | ✅ |
| Window menu, switch menu | `winmenu.c`, `switchmenu.c` | internal | F5 | ✅ |
| Switchpanel (Alt-Tab) | `switchpanel.c` | libwings embedded in `WMPopUpLevel` | F5 | ✅ |
| Workspaces, names, map | `workspace.c`, `wsmap.c` | internal + `ext-workspace-v1` for tools | F5 | ✅ |
| Per workspace background | `WorkspaceBack`, `wmsetbg` | internal, no external process | F8 | ✅ |
| Hot corners | `HotCorners` | cursor position | F5 | ✅ |
| Global shortcuts | `keybind.h`, `keytree.c` | xkbcommon in the compositor | F5 | ✅ |

## Effects

| Feature | Origin | On Wayland | Phase | Feas. |
|---|---|---|---|---|
| Sliding icons | `IconSlideSpeed` | animate the node position | F7 | ✅ |
| Shade animation | `ShadeSpeed` | animate the clip | F7 | ✅ |
| Miniaturize: Zoom | `IconificationStyle` | animated `dest_size` | F7 | ✅ |
| Miniaturize: Twist / Flip | same | frames made with `RRotateImage` from a snapshot | F7 | 🟡 |
| Ghost window, icon explosion | `superfluous.c` | CPU buffers | F7 | ✅ |
| Opaque or wireframe move/resize | `moveres.c` | wireframe = 4 `wlr_scene_rect` | F7 | ✅ |
| Geometry display | `geomview.c` | libwings embedded | F7 | ✅ |
| Snapping | `WindowSnapping` | `moveres.c` logic | F7 | ✅ |

## Session and system

| Feature | Origin | On Wayland | Phase | Feas. |
|---|---|---|---|---|
| Save/restore session (`WMState`) | `session.c` | dock/clip/workspaces yes; open windows only through `xdg-session-management` (staging) | F6/F10 | 🟡 |
| `autostart`, `exitscript` | `startup.c` | same, in `$XDG_CONFIG_HOME/waymaker` | F9 | ✅ |
| Several monitors (heads) | `xinerama.c`, `randr.c` | `wlr_output_layout` + `wlr-output-management` | F8 | ✅ |
| Screen lock | — | `ext-session-lock-v1` | F8 | ✅ |
| External panels | — | `wlr-layer-shell` | F8 | ✅ |
| Magnifier (`wmagnify`) | `util/` | `screencopy` | F9 | 🟡 |
| Colormaps, `XSendEvent`, visuals | `colormap.c` | **dropped**, they do not exist on Wayland | — | — |
