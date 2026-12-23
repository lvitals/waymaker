# Waymaker

[![Arch Linux](https://github.com/lvitals/waymaker/actions/workflows/arch.yml/badge.svg?branch=main)](https://github.com/lvitals/waymaker/actions/workflows/arch.yml)
[![Debian](https://github.com/lvitals/waymaker/actions/workflows/debian.yml/badge.svg?branch=main)](https://github.com/lvitals/waymaker/actions/workflows/debian.yml)
[![FreeBSD](https://github.com/lvitals/waymaker/actions/workflows/freebsd.yml/badge.svg?branch=main)](https://github.com/lvitals/waymaker/actions/workflows/freebsd.yml)

**Waymaker** is a window manager for **Wayland**, an independent system
**written from scratch in C99**: a **stacking** (floating) compositor
inspired by Window Maker's way of working — dock, clip, appicons,
miniwindows, menus with a title, workspaces, textures, themes and a
preferences program — made for current desktops
(`.desktop` applications, menus with icons, icon themes, SVG, HiDPI, UTF-8, installed fonts).

It is not a tiling compositor. It has no taskbar.

## Where the code comes from

Every file is Waymaker's own, written in ISO C99 and POSIX; no code of
Window Maker is taken. The compositor is written on wlroots 0.20 (scene
graph, decoration rendering, outputs, input and protocols); the toolkit,
libwings, depends on nothing but libc and libm. Waymaker has no taskbar and
no tray; its switch panel is the window switcher.
The volume/brightness OSD is Waymaker's own, drawn by libwings.

## Install

```
make
sudo make install PREFIX=/usr          # display managers such as GDM and SDDM list the session too
sudo make uninstall PREFIX=/usr        # the same PREFIX (and SYSCONFDIR) as make install
make compile_commands                  # compile_commands.json for the editors (clangd), nothing built
```

Without `PREFIX`, the installation goes to `/usr/local`. wdm, Waymaker's
login screen, still offers the session; only other display managers, which
read `/usr/share/wayland-sessions`, do not list it, and polkit (as most
systems build it) reads its actions only from `/usr/share`. On the BSDs use
`doas` (or `su`) where there is no `sudo`.

`make install` puts the login screen's service for the service manager it
finds (systemd, OpenRC, runit, or the rc.d of FreeBSD, DragonFly, NetBSD and
OpenBSD; `INIT=` chooses one) and says how to enable it:

| Service manager | Enable wdm |
|---|---|
| systemd | `systemctl disable display-manager; systemctl enable wdm` |
| OpenRC | `rc-update add wdm default` |
| runit | `ln -s /etc/sv/wdm /var/service/` |
| FreeBSD, DragonFly | `sysrc wdm_enable=YES seatd_enable=YES dbus_enable=YES` |
| NetBSD | `wdm=YES` in `/etc/rc.conf` |
| OpenBSD | `rcctl enable wdm` |

See [apps/wdm/](apps/wdm/README.md) for the details.

**Where each thing goes.** The programs, the library and their data go
under `PREFIX`: `bin`, `sbin` (wdm), `libexec` (wdm-greeter, wmpowerd, the
portals), `lib` (libwings, the systemd units, sysusers.d), `share`. What the
system reads from its configuration directory goes where it reads it,
whatever `PREFIX` is (a `PREFIX/etc` such as `/usr/local/etc` is read by
none of them on Linux):

| Where | What | Read by |
|---|---|---|
| `/etc/pam.d` (`PAMDIR`) | `wdm-*` | PAM, when wdm logs someone in |
| the bus' `system.d` (`BUSPOLICYDIR`) | `org.waymaker.PowerProfiles.conf` | the system bus (wmpowerd) |
| `SYSCONFDIR` (`/etc`) | `xdg/autostart/wmpolkit.desktop`, `wmsecrets.desktop` | the session, at login |
| `SYSCONFDIR` (`/etc`) | `xdg/menus/waymaker-applications.menu` | the applications menu |
| `SYSCONFDIR` (`/etc`) | `xdg/waymaker/WDM` | wdm's settings |
| `SYSCONFDIR` (`/etc`) | `init.d/wdm` (OpenRC), `sv/wdm` (runit), `rc.d/wdm` (NetBSD, OpenBSD) | the service manager |

The bus' `system.d` is the one its own `system.conf` names: `/etc/dbus-1`
on Linux and OpenBSD, `/usr/local/etc/dbus-1` with the ports of FreeBSD and
DragonFly, `/usr/pkg/etc/dbus-1` with pkgsrc. On FreeBSD and DragonFly, wdm's
rc.d script goes in `/etc/rc.d` with `PREFIX=/usr`, else in `PREFIX/etc/rc.d`,
which rc reads only when it is in `local_startup` (`/usr/local/etc/rc.d` is,
by default): `make install` says so when it is not.

**FreeBSD.** Install in one `PREFIX` only: the rc.d script of another one
(`/usr/local/etc/rc.d/wdm` beside `/etc/rc.d/wdm`) starts its own, older wdm;
`sudo make uninstall PREFIX=/usr/local` removes it. wdm needs seatd and the
system bus, the user `wdm` and the people who log in in the group `video`
(seatd's), and the graphics driver loaded:

```
sudo pkg install seatd dbus
sudo sysrc wdm_enable=YES seatd_enable=YES dbus_enable=YES
sudo sysrc kld_list+=i915kms            # or amdgpu, radeonkms: drm-kmod's driver for the card
sudo pw groupmod video -m wdm,$USER
sudo service dbus start; sudo service seatd start; sudo service wdm start
```

On a ThinkPad, Fn+Home and Fn+End (the brightness) reach no keyboard on
FreeBSD: `acpi_ibm` tells devd, and the compositor reads them there.

```
sudo sysrc kld_list+=acpi_ibm
sudo sh -c 'echo dev.acpi_ibm.0.events=1 >> /etc/sysctl.conf'
sudo kldload acpi_ibm; sudo sysctl dev.acpi_ibm.0.events=1
```

Without systemd there is no session bus at login: Waymaker starts one of its
own, shared by every program of the session.

The PAM files and `WDM` are the administrator's: `make install` does not
write over them, and `make uninstall` leaves them. The others are shared by
the installations in `/usr` and `/usr/local`: `make uninstall` keeps them
while the other one is still there. `DESTDIR` stages everything, as
packages do: `make install PREFIX=/usr DESTDIR=/tmp/pkg`.

`make install` writes over what is in `PREFIX`, whatever put it there:
where Waymaker was installed by the system's package manager, remove that
package first or install in another `PREFIX`.

To update, `make` and `sudo make install` again: nothing needs to be closed.
Each program is put beside the one installed and renamed over it, so those
being run (the compositor, wdm, the dockapps) are replaced and go on as they
were until they are opened again. The Dock opens the dockapps again by itself
as soon as their program is replaced (one with a window open, once it is
closed); `waymaker --reload` looks at them all too. The library they load is
put in first, the same way. The end of the installation, and `make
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

With systemd:

```
sudo make install PREFIX=/usr
sudo systemctl enable --now wmpowerd.service
```

Without systemd (OpenRC, runit, the BSDs), `sudo make install` is enough:
the system bus starts `wmpowerd` when a program first asks for the
profile. On FreeBSD stop `powerd` (`sysrc powerd_enable=NO`), which would
change the speed under it.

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
compositor's media keys run `pactl` for the volume (OSS on the BSDs
without a sound server) and, when /sys is not writable by the user,
`busctl` (systemd-logind) for the brightness (`backlight` on FreeBSD,
`wsconsctl` on OpenBSD and NetBSD); see
[apps/dockapps/README.md](apps/dockapps/README.md#runtime-dependencies). WPrefs' Power Mode
talks to the power profiles service on the system bus, Waymaker's
`wmpowerd`; see [Power mode](#power-mode).
Configuration follows the XDG base directories
(`$XDG_CONFIG_HOME/waymaker`, default `~/.config/waymaker`) and is written in
property lists, the format Window Maker users know.

## Components

```
waymaker/
├── libwings/     the widget toolkit: WUtil, wraster, widgets and panels,
│                 C99 + POSIX, no dependencies; headless and Wayland client
│                 backends, examples and tests                              [done]
├── apps/         the programs of Waymaker, each in a folder of its own; every
│   │             new one goes here
│   ├── wterm/    terminal emulator after rxvt-unicode, on libwings         [done]
│   ├── wmshot/   screenshots after grim and swappy, on libwings: monitors,
│   │             windows, areas, recordings; an editor to draw on them    [done]
│   ├── wmclip/   the clipboard from the command line after wl-clipboard:
│   │             copy, paste, watch, clear; kept by Waymaker, no window   [done]
│   ├── wmcast/   the screen shared by the programs (ScreenCast portal) after
│   │             xdg-desktop-portal-wlr: libwings' panel, PipeWire's own
│   │             protocol in C99                                         [started]
│   ├── WPrefs/   the preferences, on libwings [started]
│   ├── wdm/      the login manager: the login screen, PAM, the sessions, its
│   │             accessibility and screen keyboard, on libwings             [started]
│   ├── wmpolkit/ the authentication agent of the session (polkit), on libwings [started]
│   ├── wmsecrets/ the keyring of the session (the freedesktop Secret Service):
│   │             opened by the login through wdm, on libwings and libsodium  [done]
│   ├── wmfiles/  the file manager: libwings' file panel as a window, files opened
│   │             by the program of their MIME type                     [started]
│   ├── wmedit/   the text editor: wmedit, the window on libwings, and wmed,
│   │             the same editor in a terminal; a piece tree for files of
│   │             any size, 158 languages highlighted, multiple cursors,
│   │             find and replace, the project's Explorer; the default
│   │             editor of text and source files                       [started]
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

`make` at the top builds libwings, its examples, the programs of `apps/`
(wterm, wmfiles, wmedit and the others) and the compositor;
`make run` starts Waymaker as a window of the current desktop (GNOME, KDE)
with a wterm inside, `make debug` the same under gdb; `make test` runs
every test suite. See [libwings/README.md](libwings/README.md) for the
toolkit, [apps/wterm/README.md](apps/wterm/README.md) for the terminal,
[apps/wmedit/README.md](apps/wmedit/README.md) for the text editor (`wmedit`
in a window, `wmed` in a terminal: running it, what it does, its settings)
and [apps/wmshot/README.md](apps/wmshot/README.md) for the screenshots.

## Tests

Each push to `main` and each pull request builds everything and runs `make
test` on Arch Linux, on Debian (forky, the first release with wlroots 0.20)
and on FreeBSD 15.2, in a virtual machine; the badges at the top show how
`main` is doing. The packages each system needs are in its workflow, in
[.github/workflows](.github/workflows).

To run the tests, use a common user (wmpowerd lets root through without
asking polkit, which its test checks) with `XDG_RUNTIME_DIR` set, as any
session has it.

## Documents

- [docs/01-code-base.md](docs/01-code-base.md): the code base, its parts and their size
- [docs/02-architecture.md](docs/02-architecture.md): layers, process, event and rendering flow
- [docs/03-libwings.md](docs/03-libwings.md): design of the widget toolkit
- [docs/04-feature-mapping.md](docs/04-feature-mapping.md): each feature and how it is done on Wayland
- [docs/05-decisions.md](docs/05-decisions.md): decision records and open questions
