# 02 — Architecture

## 1. Layers

```
┌───────────────────────────────────────────────────────────────────┐
│ WPrefs.app · util/ · third party applications using libwings      │  client processes
└──────────────┬────────────────────────────────────────────────────┘
               │ libwings ("client" backend: wire protocol, wl_shm, xdg-shell)
═══════════════╪═════════════════ Wayland protocol ═════════════════
               ▼
┌───────────────────────────────────────────────────────────────────┐
│ waymaker (compositor)                                             │
│ ┌───────────────────────────────────────────────────────────────┐ │
│ │ WM logic (port of wmaker/src)                                 │ │
│ │ window · framewin · menu · dock · appicon · workspace ·       │ │
│ │ placement · stacking · switchpanel · winspector · defaults    │ │
│ └───────┬───────────────────────────────┬───────────────────────┘ │
│         │ libwings ("embedded" backend) │                         │
│ ┌───────▼──────────────┐   ┌────────────▼──────────────────────┐  │
│ │ libwings             │   │ wl/ (Wayland layer, wlroots 0.20) │  │
│ │ widgets · painter    │   │ server · output · input · xdg ·   │  │
│ │ WUtil · wraster      │   │ layer · lock · xwayland · scene   │  │
│ └──────────────────────┘   └────────────┬──────────────────────┘  │
│                                         ▼                         │
│                          wlroots 0.20 · pixman · xkbcommon        │
└───────────────────────────────────────────────────────────────────┘
```

Dependency rules:

- `libwings` (with its WUtil and wraster parts) depends only on libc,
  libm and the two engines below. It does **not** depend on wlroots or
  any Wayland library.
- The engines are libraries of their own, in their own trees, and know
  nothing of libwings: **Sextant** (`libsextant/`, the web engine: HTML,
  XML, the DOM, CSS, layout, the graphics context) on the C library
  alone, and **Quill** (`libquill/`, the document engine: documents,
  books, archives) on the C library and Sextant. What depends on the
  system they ask of a platform (`SXPlatform`) they are given. libwings
  is the toolkit alone and knows neither: each library has its own API
  and one responsibility, and a program that needs the engines links
  them beside libwings and composes them (wmfiles: Quill's thumbnails
  in the file panel; `libquill/examples/docview/` and
  `libsextant/examples/wmbrowser/`). Each tree checks its own layers and
  exports (`make check-layers`, `make check-exports`):

```
 programs ──► libwings.so ─────────────────────────────────► libc
          ├─► libquill.so ──► libsextant.so ──► libc
          └─► libsextant.so
```
- Only `src/wl/` includes wlroots headers. The WM logic talks to `src/wl/`
  through a small C API.

## 2. Process and event loop

One process, one thread, one loop: the `wl_event_loop` of the `wl_display`.
The WUtil timers and fd handlers (`WMAddTimerHandler`, `WMAddInputHandler`,
used by the WM and the toolkit) are registered in that loop by the embedded
backend, replacing the `poll(2)` loop libwings uses on its own.

Defaults files are watched with inotify, as in Window Maker, and reloaded
live. There is no control protocol between WPrefs and the compositor: WPrefs
writes `$XDG_CONFIG_HOME/waymaker/WindowMaker` and the compositor reloads it.

## 3. Scene graph

```
scene root
├── background        (WorkspaceBack per output/workspace)
├── layer: background (layer-shell)
├── layer: bottom
├── WMDesktopLevel
├── WMSunkenLevel
├── WMNormalLevel     ← ordinary windows; each window is its own tree:
│     └── window tree
│           ├── frame: titlebar (buffer) · buttons (buffers) · resizebar (buffer)
│           └── surface tree (client xdg_surface)
├── WMFloatingLevel
├── WMDockLevel       ← dock, clip, drawers, appicons, miniwindows
├── WMSubmenuLevel / WMMainMenuLevel
├── WMStatusLevel
├── layer: top
├── WMFullscreenLevel
├── WMModalLevel      ← modal panels (alerts)
├── WMPopUpLevel      ← balloons, switchpanel, geomview
├── layer: overlay
├── WMScreensaverLevel
└── session lock
```

The levels come from the enum in `src/WindowMaker.h` (`WMBackLevel` to
`WMOuterSpaceLevel`); ordering lives in `src/stacking.c`. `XRestackWindows`
becomes `wlr_scene_node_reparent` + `wlr_scene_node_place_above/below`.

## 4. Rendering

Everything that belongs to Window Maker (decorations, menus, icons, dock,
panels) is drawn on the CPU and handed over as a `wlr_buffer`:

```
theme texture (WTexture)
  → wraster RImage (gradient / pixmap / tile)          [cached per size]
  → libwings painter (reliefs, text, icons, same buffer)
  → premultiplied ARGB8888 buffer → wlr_scene_buffer_set_buffer()
```

- **Cache:** title bar and resize bar textures are cached by (texture,
  width, height, scale). Resizing a window only regenerates them when the
  width changes.
- **Fractional scale:** each buffer is made at the output scale and the node
  uses `wlr_scene_buffer_set_dest_size` for its logical size.
- **Animations:** CPU frames (`RRotateImage`, `RScaleImage`) from a snapshot
  of the window, or an animated `dest_size` for the simple zoom.

Client content does not go through the CPU: wlroots composes it on the GPU.

## 5. Window identity (replacing `WM_CLASS`)

Window Maker groups by `WM_INSTANCE.WM_CLASS`. In Waymaker:

| Origin | Appicon key |
|---|---|
| native xdg-toplevel | `app_id` (e.g. `org.gnome.Nautilus` → instance `Nautilus`, class `org.gnome`) |
| XWayland | original `WM_CLASS` |

`WMWindowAttributes` keeps the `instance.class` format; for Wayland clients
the instance is the `app_id` and the class is `Wayland`. Old themes and
attributes keep working for X applications.

## 6. Directory layout

```
waymaker/
├── Makefile          top level (F0)
├── libwings/         toolkit: WUtil, wraster, widgets, panels, backends   [done]
│   ├── include/      WINGs/WUtil.h, WINGs/WINGs.h, WINGs/WBackend.h, wraster.h
│   ├── src/          library sources (headless backend included)
│   ├── tests/        make check
│   ├── examples/     gallery
│   └── tools/        genfont.c, genrgb.c
├── src/
│   ├── wl/           server, output, input, xdg, layer, lock, xwayland, decoration
│   └── *.c           WM logic (window, framewin, menu, dock, …)
├── WPrefs.app/
├── util/
├── protocol/         XMLs + waymaker-dockapp-v1.xml
├── data/             themes, pixmaps, menus, default WMGLOBAL
└── tests/
```
