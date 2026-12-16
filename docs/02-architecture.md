# 02 — Architecture

## 1. Layers

```
┌───────────────────────────────────────────────────────────────────┐
│ apps/: WPrefs · wterm · wmedit · wmshot · wdm · dockapps · …      │  client processes
│ third party applications using libwings                           │
└──────────────┬────────────────────────────────────────────────────┘
               │ libwings ("client" backend: wire protocol, wl_shm, xdg-shell)
═══════════════╪═════════════════ Wayland protocol ═════════════════
               ▼
┌───────────────────────────────────────────────────────────────────┐
│ waymaker (compositor, src/)                                       │
│ ┌───────────────────────────────────────────────────────────────┐ │
│ │ window management                                             │ │
│ │ view · frame · rootmenu · winmenu · dock · clip · workspace · │ │
│ │ moveresize · snap · switcher · attributes · defaults          │ │
│ └───────┬───────────────────────────────┬───────────────────────┘ │
│         │ libwings ("embedded" backend, │ wlroots 0.20            │
│         │ embed.c)                      │                         │
│ ┌───────▼──────────────┐   ┌────────────▼──────────────────────┐  │
│ │ libwings             │   │ main · output · input · layer ·   │  │
│ │ widgets · painter    │   │ xwayland · scene                  │  │
│ │ WUtil · wraster      │   │                                   │  │
│ └──────────────────────┘   └────────────┬──────────────────────┘  │
│                                         ▼                         │
│                          wlroots 0.20 · pixman · xkbcommon        │
└───────────────────────────────────────────────────────────────────┘
```

Dependency rules:

- `libwings` (with its WUtil and wraster parts) depends only on libc
  and libm. It does **not** depend on wlroots or any Wayland library.
- Only the compositor (`src/`) includes wlroots headers.

## 2. Process and event loop

One process, one thread, one loop: the `wl_event_loop` of the `wl_display`.
The WUtil timers and fd handlers (`WMAddTimerHandler`, `WMAddInputHandler`,
used by the compositor and the toolkit) run from that loop through the
embedded backend (`src/embed.c`), in place of the `poll(2)` loop libwings
uses on its own.

The settings files are watched (inotify where the system has it, looked at
by `stat` otherwise) and read again live. There is no control protocol
between WPrefs and the compositor: WPrefs writes
`$XDG_CONFIG_HOME/waymaker/Waymaker` and the compositor reloads it.

## 3. Scene graph

The trees under the scene root, from the bottom (`src/main.c`):

```
scene root
├── background        WorkspaceBack: a color, a gradient or an image
├── layer: background (layer-shell)
├── layer: bottom
├── windows_bottom    "Keep at bottom"
├── icons             appicons of the icon yard
├── menus_low         torn off menus lowered under the windows
├── windows           ordinary windows; each window is its own tree:
│     └── window tree
│           ├── frame: title bar · buttons · resize bar (buffers)
│           └── surface tree (client xdg_surface or X11 surface)
├── windows_top       "Keep on top"
├── dock              the Dock, the Clip and the appicons
├── layer: top
├── fullscreen        fullscreen windows
├── unmanaged         X11 menus over their windows
├── menus             libwings surfaces: menus, panels (embed.c)
├── overlay           the switch panel
└── layer: overlay
```

A window's level moves its tree between `windows_bottom`, `windows`,
`windows_top` and `fullscreen` (`view_set_level`); stacking inside a level
is `wlr_scene_node_raise_to_top` and `wlr_scene_node_place_above/below`.

## 4. Rendering

Everything Waymaker draws itself (decorations, menus, icons, dock, panels)
is drawn on the CPU and handed over as a `wlr_buffer`:

```
theme texture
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

## 5. Window identity

Appicons group the windows of a program, and window attributes are found by
an `instance.class` key (`src/attributes.c`):

| Window | Class | Instance |
|---|---|---|
| native xdg-toplevel | `app_id` | the `xdg-toplevel-tag-v1` tag, else the title |
| XWayland | `WM_CLASS` class | `WM_CLASS` instance |

The keys are tried as `instance.class`, `class`, `instance`, then `*`.

## 6. Directory layout

```
waymaker/
├── Makefile          top level: builds and tests everything
├── libwings/         toolkit: WUtil, wraster, widgets, panels, backends
│   ├── include/      WINGs/*.h (WINGs.h, WUtil.h, WBackend.h, …), wraster.h
│   ├── src/          library sources (headless and Wayland client backends)
│   ├── tests/        make check
│   ├── examples/     gallery and example programs
│   ├── tools/        generators in C99 (genfont.c, genrgb.c, po2c.c, …)
│   └── data/         fonts and images compiled in
├── src/              the compositor (flat: view.c, frame.c, dock.c, …)
│   └── tests/
├── apps/             WPrefs, wterm, wmedit, wmshot, wdm, dockapps, portal, …
├── protocols/        Waymaker's own protocols (waymaker-dockapp-pointer-v1.xml)
├── themes/           themes, icons and color schemes installed with Waymaker
├── util/             small tools (xpm2svg.c)
└── docs/
```
