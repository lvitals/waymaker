# wmcast

The screen shared by the programs of a Waymaker session — a video call, a
browser's "present" — after [xdg-desktop-portal-wlr], written anew in C99
on libwings. No libpipewire, no sd-bus, no libwayland, no slurp.

A program asks xdg-desktop-portal for the screen; the portal asks the
backend `waymaker-portals.conf` names for
`org.freedesktop.impl.portal.ScreenCast`: `xdg-desktop-portal-wmcast`.

```
xdg-desktop-portal-wmcast              the portal (the session bus starts it)
xdg-desktop-portal-wmcast --choose     the panel alone: prints what was chosen
    [--monitors] [--windows] [--cursor] [--app NAME]
xdg-desktop-portal-wmcast --stream     a monitor or a window to PipeWire: prints its node
    monitor NAME | window IDENTIFIER [--cursor] [--fps N]
```

## What the user sees

libwings' panel (`WMRunSourceChooser`, `WINGs/WScreenMap.h`), the map of
wmshot's panel: the monitors as they are placed, each with a miniature of
what it shows, its name and size; the windows on them, the one chosen lit
over the dimmed screens (drawn alone when it is covered or on another
workspace). A click on the map chooses a monitor or a window, a double
click shares it; the lists of monitors and windows (by their title and
icon) choose too. *Include the pointer* draws it in the video. Only what
the program accepts is offered (monitors, windows).

A program that asks to remember the choice (`persist_mode`) gets it back
next time without the panel: the monitor by its name, the window by its
program (`app_id`).

## How it works

- **The bus** (no display): `CreateSession`, `SelectSources`, `Start`,
  `Session.Close`, `Request.Close`; `AvailableSourceTypes` (monitors, and
  windows when the compositor captures them alone), `AvailableCursorModes`
  (hidden, embedded). Each `Start` runs the program again: `--choose` on
  the compositor of the moment, then `--stream`, whose node is the answer.
  A stream whose source is gone (the window closed) closes its session
  (`Session.Closed`).
- **The pixels**: libwings' capture (`WINGs/WCapture.h`, shared with
  wmshot): an ext-image-copy-capture session on the monitor, or on the
  window alone (ext-foreign-toplevel-image-capture-source). A frame comes
  when something changed; a window resized goes on, scaled into the size
  the consumer took.
- **PipeWire** (`pipewire.c`): the native protocol on the daemon's socket
  — SPA PODs, file descriptors as SCM_RIGHTS — and a client-node with one
  output port: raw video, BGRx, the source's size, at most 30 frames a
  second, a variable rate. Each cycle of the driver (the dummy driver when
  nothing else drives) wakes the node through an eventfd, it puts the
  latest frame in the io area of each link and wakes the nodes that wait
  on it. Nothing new: the last frame is sent again every second, so a
  consumer that came late sees it.
- **DMA-BUF, no copy**: when the compositor writes the frames as linear
  dmabufs (XRGB8888, the picture upright), the port offers first BGRx
  with the linear modifier. A consumer that takes it (a browser's WebRTC,
  OBS, GStreamer) gets buffers made here — a memfd each, a dmabuf over it
  (`/dev/udmabuf`) — and the compositor captures straight into them: a
  frame is always asked into a free one, and the cycle only says which
  one is ready. No copy in wmcast, the next frame on its way while the
  last waits for the cycle. A picture that no longer fits (a window
  resized) is copied and scaled into them; a consumer that takes only
  shared memory gets the daemon's buffers, the picture copied into them.

`WMCAST_DEBUG=1` prints the calls of the bus, the state of the node in
the graph and the kind of its buffers; `WMCAST_DMABUF=0` offers shared
memory alone (the copy, to compare).

## Install

`make install` (from the top, or here) puts the program in
`$(PREFIX)/libexec`, its D-Bus service and `wmcast.portal`;
`waymaker-portals.conf` (from `src/`) makes it the screen cast of Waymaker
sessions. Then restart the portal once:
`systemctl --user restart xdg-desktop-portal`.

[xdg-desktop-portal-wlr]: https://github.com/emersion/xdg-desktop-portal-wlr
