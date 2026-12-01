# Waymaker

**Waymaker** is a window manager for **Wayland** **rewritten from scratch in
C99**: a **stacking** (floating) compositor based on Window Maker
(`wmaker-git`) — its design, behaviour and look: dock, clip, appicons,
miniwindows, menus with a title, workspaces, textures, themes and WPrefs —
modernized for current desktops (`.desktop` applications, menus with
icons, icon themes, SVG, HiDPI, UTF-8, installed fonts).

It is not a tiling compositor. It has no taskbar.

## Where the code comes from

Nothing is copied as it is: every file is written anew in ISO C99 and POSIX,
following the project below.

| Source | Version analysed | Role in Waymaker |
|---|---|---|
| `wmaker-git` (Window Maker, `wmaker-crm`) | 0.96.0, commit `558e67f3` | **Base of the window manager**: its logic (frames, menus, dock, clip, workspaces, placement, focus, key bindings), WINGs, wrlib, WPrefs and utilities, rewritten in C99 without X11 |
| `grim` | `grim/` in the workspace | **Base of wmshot's capture**: wlr-screencopy, the monitors turned and scaled into one image, rewritten in C99 on libwings' Wayland wire |
| `swappy` | `swappy/` in the workspace | **Base of wmshot's editor**: its paints (brush, text, shapes, arrow, blur, crop), keys and settings, rewritten in C99 on libwings without GTK or cairo |

The Wayland layer is Waymaker's own, written in C99 on wlroots 0.20: scene
graph, decoration rendering, outputs, input and protocols. Waymaker has no
taskbar and no tray; Window Maker's *switchpanel* is its window switcher.
The volume/brightness OSD is Waymaker's own, drawn by libwings.

## Install

```
make
sudo make install PREFIX=/usr          # /usr: GDM and SDDM list the Waymaker session
sudo make uninstall PREFIX=/usr
```

`make install` puts `waymaker` and its session file
(`share/wayland-sessions/waymaker.desktop`), `wterm` with its `.desktop` file
and icons, and libwings — the widget toolkit of Waymaker — as `libwings.a`,
its headers (`WINGs/WINGs.h`, `WUtil.h`, `WDesktop.h`, `WBackend.h`,
`wraster.h`) and `libwings.pc`. `make uninstall` removes all of it.

To update, `make` and `sudo make install` again: nothing needs to be closed.
Each program is put beside the one installed and renamed over it, so those
being run (the compositor, wdm, the dockapps) are replaced and go on as they
were until they are opened again. The Dock opens the dockapps again by itself
as soon as their program is replaced (one with a window open, once it is
closed); `waymaker --reload` looks at them all too. The end of the installation, and `make
outdated` later (with sudo: those of root too), say which ones they are and
how each is renewed.

### Power mode

WPrefs › Power › Power Mode (Performance, Balanced, Power Saver) and the
power saving of the idle screen talk to a power profiles service on the
system bus: the `org.freedesktop.UPower.PowerProfiles` interface (or
`net.hadess.PowerProfiles`, its older name). Waymaker has its own,
`wmpowerd` ([apps/wmpowerd/](apps/wmpowerd/README.md)), on Linux and the
BSDs alike: it sets the processors (EPP, governors; FreeBSD's
hwpstate_intel, OpenBSD's perfpolicy, NetBSD's frequency) and the
firmware's profile itself, so neither TLP nor power-profiles-daemon is
needed. Only one service may answer for the interface: remove
`power-profiles-daemon` and `tlp-pd` (and TLP, which changes the same
settings on its own) before installing it.

**Arch Linux**

```
sudo pacman -Rns tlp-pd tlp power-profiles-daemon   # those installed
sudo make install PREFIX=/usr
sudo systemctl enable --now wmpowerd.service
```

**Debian**

```
sudo apt purge tlp-pd tlp power-profiles-daemon     # those installed
sudo make install PREFIX=/usr
sudo systemctl enable --now wmpowerd.service
```

**FreeBSD, OpenBSD, NetBSD**

`sudo make install`: the system bus starts `wmpowerd` when a program first
asks for the profile. On FreeBSD stop `powerd` (`sysrc powerd_enable=NO`),
which would change the speed under it.

Check that it answers:

```
busctl get-property org.freedesktop.UPower.PowerProfiles \
    /org/freedesktop/UPower/PowerProfiles org.freedesktop.UPower.PowerProfiles ActiveProfile
```

Changing the mode is allowed (polkit) to root and to the user of the
active session. With no service answering, the Power Mode frame is not
shown and the idle screen keeps the profile in use.

### Screen sharing

Sharing the screen in a browser or a video call (the ScreenCast portal) is
Waymaker's own: `xdg-desktop-portal-wmcast` ([apps/wmcast/](apps/wmcast/README.md)),
which `waymaker-portals.conf` names for
`org.freedesktop.impl.portal.ScreenCast`. The program asks, libwings' panel
shows the monitors as they are placed and the windows on them (wmshot's
map), and the monitor or the window chosen goes to PipeWire, whose
native protocol wmcast speaks itself: nothing else to install but PipeWire
and its session manager.

xdg-desktop-portal reads the list of portals only when it starts: after
`make install`, restart it (or log in again), then reload the page:

```
systemctl --user restart xdg-desktop-portal
```

## Build rules

Everything is ISO **C99** and **POSIX**, built with plain **make**. Libraries
use no external dependency; tools and generators are C99 programs too.
At run time three dockapps call programs of the system, when they are
there (nothing is linked): `wayaudio` runs `pactl` (PulseAudio or
PipeWire), the Network Settings of `waynetwork` run `nmcli`
(NetworkManager) and `waybluetooth` runs `bluetoothctl` (BlueZ); the
compositor's media keys run `pactl` for the volume and, when /sys is not
writable by the user, `busctl` (systemd-logind) for the brightness; see
[apps/dockapps/README.md](apps/dockapps/README.md#runtime-dependencies). WPrefs' Power Mode
talks to the power profiles service on the system bus, Waymaker's
`wmpowerd`; see [Power mode](#power-mode).
Configuration follows the XDG base directories
(`$XDG_CONFIG_HOME/waymaker`, default `~/.config/waymaker`) and keeps Window
Maker's property list file format.

## Components

```
waymaker/
├── libwings/     the widget toolkit: WUtil, wraster and every WINGs widget,
│                 C99 + POSIX, no dependencies; headless and Wayland client
│                 backends, examples and tests                              [done]
├── apps/         the programs of Waymaker, each in a folder of its own; every
│   │             new one goes here
│   ├── wterm/    terminal emulator after rxvt-unicode, on libwings         [done]
│   ├── wmshot/   screenshots after grim and swappy, on libwings: monitors,
│   │             windows, areas, recordings; an editor to draw on them    [done]
│   ├── wmcast/   the screen shared by the programs (ScreenCast portal) after
│   │             xdg-desktop-portal-wlr: libwings' panel, PipeWire's own
│   │             protocol in C99                                         [started]
│   ├── WPrefs/   the preferences, after Window Maker's WPrefs.app, on libwings [started]
│   ├── wdm/      the login manager: the login screen, PAM, the sessions, its
│   │             accessibility and screen keyboard, on libwings             [started]
│   ├── wmpolkit/ the authentication agent of the session (polkit), on libwings [started]
│   ├── wmsecrets/ the keyring of the session (the freedesktop Secret Service):
│   │             opened by the login through wdm, on libwings and libsodium  [done]
│   ├── wmfiles/  the file manager: libwings' file panel as a window, files opened
│   │             by the program of their MIME type                     [started]
│   ├── wmpowerd/ the power profiles service on the system bus (power-profiles-
│   │             daemon's interface): Linux's /sys, the BSDs' sysctl          [done]
│   ├── portal/   xdg-desktop-portal-waymaker: the file chooser, Inhibit and
│   │             Screenshot (wmshot) portals, on libwings               [started]
│   └── dockapps/ dockapps ported from wlmaker: clock, eyes, CPU, memory,
│                 network, battery; on libwings, without cairo          [started]
├── src/          the compositor: its Wayland layer on wlroots, in C99 [started]
├── util/         wdread, wdwrite, setstyle, getstyle, seticons, wmmenugen…  [planned]
└── protocols/    Waymaker's own Wayland protocols (waymaker-dockapp-pointer…) [started]
```

`make` at the top builds libwings, its examples, wterm and the compositor;
`make run` starts Waymaker as a window of the current desktop (GNOME, KDE)
with a wterm inside, `make debug` the same under gdb; `make test` runs
every test suite. See [libwings/README.md](libwings/README.md) for the
toolkit, [apps/wterm/README.md](apps/wterm/README.md) for the terminal and
[apps/wmshot/README.md](apps/wmshot/README.md) for the screenshots.

## Documents

- [docs/01-source-analysis.md](docs/01-source-analysis.md): inventory of both code bases and what is reused
- [docs/02-architecture.md](docs/02-architecture.md): layers, process, event and rendering flow
- [docs/03-libwings.md](docs/03-libwings.md): design of the widget toolkit
- [docs/04-feature-mapping.md](docs/04-feature-mapping.md): each Window Maker feature and how it maps to Wayland
- [docs/05-decisions.md](docs/05-decisions.md): decision records and open questions
