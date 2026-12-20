# 04 — Features on Wayland

The features of Waymaker's way of working (the ones Window Maker made
familiar), how each is done on Wayland and in which phase.
Feasibility: ✅ direct · 🟡 needs adaptation · 🔴 needs research or an own protocol.

## Windows and decorations

| Feature | On Wayland | Phase | Feas. |
|---|---|---|---|
| Title bar, buttons, resize bar | server side decoration (`xdg-decoration`) in `wlr_scene_buffer` | F3 | ✅ |
| Apps with their own decoration (GTK CSD) | ask for SSD; if refused, no frame | F3 | 🟡 |
| Textures and themes (`.style`, `.themed`) | read by wraster | F1/F3 | ✅ |
| Shade | clip the window tree at the title bar height; the client is not resized | F5 | ✅ |
| Maximize, vertical/horizontal, halves, *Maximus* | `xdg_toplevel.configure` with a size | F5 | ✅ |
| Fullscreen | `set_fullscreen` + the `fullscreen` tree | F2 | ✅ |
| Omnipresent, always on top/bottom | scene level + per workspace flag | F5 | ✅ |
| Attribute inspector | libwings embedded; key `app_id` or `WM_CLASS` | F5 | ✅ |
| Per window attributes (`WMWindowAttributes`, `instance.class`) | class `app_id`, instance the `xdg-toplevel-tag-v1` tag, else the title; `WM_CLASS` on XWayland | F5 | ✅ |
| No appicon for a window (`NoAppIcon`) | attribute; on XWayland also `_NET_WM_WINDOW_TYPE_SPLASH`, `DOCK`, `NOTIFICATION`… | F5 | ✅ |
| Automatic placement | the compositor places new windows | F5 | ✅ |
| Click / sloppy focus, auto-raise | `wlr_seat` events | F3 | ✅ |
| Client sets its own position | **does not exist** on Wayland; the compositor decides | — | — |

## Icons and applications

| Feature | On Wayland | Phase | Feas. |
|---|---|---|---|
| One appicon per application | group by `app_id` (+ PID); `WM_CLASS` on XWayland | F5 | ✅ |
| Icon image | `xdg-toplevel-icon-v1` → `.desktop` + icon theme → user attribute | F5 | ✅ |
| Miniwindow | minimized `xdg_toplevel`; icon in the icon area | F5 | ✅ |
| Window preview in the miniwindow (`MiniwindowPreviewBalloons`) | render the window tree to a texture (`wlr_scene` → `wlr_buffer`) | F5 | 🟡 |
| Hide application | unmap every view of the group | F5 | ✅ |
| Command to relaunch the app | `Exec` of the `.desktop` by `app_id`; else `/proc/PID/cmdline` | F6 | 🟡 |
| Dock, Clip, Drawers | inside the compositor, in the `dock` tree | F6 | ✅ |
| X11 dockapps (wmclock, wmcpuload…) | native XWayland (`wlr_xwayland`), handling the case in the xwm | F6 | 🔴 |
| Native Wayland dockapps | `waymaker-dockapp-v1` protocol (64×64 surface, "dockapp" role) | F6 | 🔴 |
| Drop a file on a dock icon | `wl_data_device` with an internal target | F6 | 🟡 |

## Menus and navigation

| Feature | On Wayland | Phase | Feas. |
|---|---|---|---|
| Root menu (`WMRootMenu`, `OPEN_MENU`, `EXEC`, `SHEXEC`, `WORKSPACE_MENU`…) | internal; click on the background or a shortcut | F5 | ✅ |
| Tear-off, draggable menus | libwings surfaces in the `menus` tree | F5 | ✅ |
| Window menu, switch menu | internal | F5 | ✅ |
| Switchpanel (Alt-Tab) | libwings embedded in the `overlay` tree | F5 | ✅ |
| Workspaces, names, map | internal + `ext-workspace-v1` for tools | F5 | ✅ |
| Per workspace background | internal, no external process | F8 | ✅ |
| Hot corners (`HotCorners`) | cursor position | F5 | ✅ |
| Global shortcuts | xkbcommon in the compositor | F5 | ✅ |

## Effects

| Feature | On Wayland | Phase | Feas. |
|---|---|---|---|
| Sliding icons (`IconSlideSpeed`) | animate the node position | F7 | ✅ |
| Shade animation (`ShadeSpeed`) | animate the clip | F7 | ✅ |
| Miniaturize: Zoom (`IconificationStyle`) | animated `dest_size` | F7 | ✅ |
| Miniaturize: Twist / Flip | frames made with `RRotateImage` from a snapshot | F7 | 🟡 |
| Ghost window, icon explosion | CPU buffers | F7 | ✅ |
| Opaque or wireframe move/resize | wireframe = 4 `wlr_scene_rect` | F7 | ✅ |
| Geometry display | libwings embedded | F7 | ✅ |
| Snapping (`WindowSnapping`) | the move and resize code | F7 | ✅ |

## Session and system

| Feature | On Wayland | Phase | Feas. |
|---|---|---|---|
| Save/restore session (`WMState`) | dock/clip/workspaces yes; open windows through `xdg-session-management-v1` (staging): place, size, maximized and workspace (recovered or restored, not launched anew) of each window its program restores by name, kept in `$XDG_STATE_HOME/waymaker/sessions`; a window remade at once keeps its place in an arranged group | F6/F10 | ✅ |
| `autostart`, `exitscript` | in `$XDG_CONFIG_HOME/waymaker` | F9 | ✅ |
| Several monitors (heads) | `wlr_output_layout` + `wlr-output-management` | F8 | ✅ |
| Screen lock | `ext-session-lock-v1` | F8 | ✅ |
| External panels | `wlr-layer-shell` | F8 | ✅ |
| Magnifier | `screencopy` | F9 | 🟡 |
