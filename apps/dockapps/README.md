# apps — the dockapps of Waymaker

Small 64 × 64 programs for the Dock, ported from the `apps/` of
[wlmaker](https://github.com/phkaeser/wlmaker) and from classic dockapps
to C99 on libwings. They need only a C99 compiler, libc and `make`: no cairo,
libbase, libwayland, xkbcommon or cmake.

| Program | Original | Shows |
|---|---|---|
| `wayclock` | `wlmclock` | a dial with a seconds hand and the time as HH:MM in large seven segment digits, centred; `--seconds` shows HH:MM:SS (kept as ShowSeconds in `~/.config/waymaker/WayClock`). A click on the dial shows it alone, and the next click shows both again; clicks on the digits add the seconds, then show the digits alone, the digits alone with the seconds, and both again without the seconds (kept as View and ShowSeconds) |
| `wayeyes` | `wlmeyes` | two eyes in the Dock that follow the pointer across the screen (`--window` with `--width`, `--height` for a window) |
| `waycpugraph` | `wlmcpugraph` | total CPU history, a bar per core, the total in digits; a click opens a window: model, load, tasks, uptime, temperature, every core (use, clock) and the programs using the most CPU |
| `waymemgraph` | `wlmmemgraph` | RAM (used, buffers, cache) and swap bars, used of total, the use in digits; the window: every part of memory, swap, history, the programs holding the most |
| `waynetwork` (was `waynetgraph`) | `wlmnetgraph` | received/sent graph and rates of the default route interface, its name; a click opens the monitor window: every interface (state, Wi-Fi SSID and signal, address, link speed, traffic) and the programs with connections. The middle button (or `waynetwork --settings [wired\|vpn]`, alone, for a key binding or a menu) opens the **Network Settings**, as GNOME's through NetworkManager: Wi-Fi on/off, the networks in reach (connect, asking the password; disconnect; forget; hidden network; rescan), wired devices (connect, disconnect, addresses), the settings of a saved network or wired connection (Edit: connect automatically, fixed IPv4 address, gateway, DNS, a new Wi-Fi password), VPNs and WireGuard (connect, asking the password; disconnect; import an `.ovpn` or `.conf`; remove), and `nm-connection-editor` for the rest (802.1X, IPv6, routes). Through `nmcli` |
| `waybattery` | `wlmbattery` | charge, charging or not, time left (averaged), mains power (AC when full on mains), in wayclock's seven segment display; a click shows the time left in the large digits, negative until empty (kept as ShowTime in `~/.config/waymaker/WayBattery`) |
| `waycalendar` | new | the weekday, the day large and the month, in large heavy segments (the year in the month); a click opens the month (ISO weeks, Sundays in amber, today lit), `<< < > >>`, the arrow keys, Page Up/Down and the wheel go through months and years, Home back to today; names from the locale (`--monday`) |
| `waymatrix` | `wmMatrix` 0.2, `cmatrix` | cmatrix's rain of "The Matrix" in wayclock's fourteen segment glyphs; slower in the Dock; a double click fills the screen (a discreet "ESC TO EXIT"), Escape freezes it with "SYSTEM FAILURE" and closes; `-a`, `-k` as cmatrix's, `-c`/`-cr` commands, `-sml`/`-med`/`-lrg` |
| `wayaudio` | new | the default output and input volume beside a speaker and a microphone, the output in large digits (MUTE in red); the wheel turns it up and down, the middle button mutes, a click opens the mixer: every output and input (a dot makes it the default), mute, volume (a click on the bar sets it, the wheel turns it), every program playing or recording with its volume, mute and device (a click moves it to the next); below, the sound of the default output as it plays (spectrum, oscilloscope, wave, mirror, curve: the wheel or the arrows change it). Through `pactl` (PulseAudio or PipeWire), `pactl subscribe` for changes, `parec` for the graph (only while the mixer is open) |
| `waybluetooth` | new | the Bluetooth rune (dim when off, amber while searching), the device connected and its battery, or the state (ON, OFF, LINK), in wayclock's segments; the middle button turns Bluetooth on or off; a click (or `waybluetooth --settings`, alone) opens the **Bluetooth Settings**, as GNOME's: on/off, visible under its name, the devices (connected first, their kind and battery), Search (20 s), Set Up (pair, trust, connect), Connect, Disconnect, Remove. Through `bluetoothctl` |

## Looks

Every dockapp but wayeyes has a look, chosen in WPrefs › Desktop ›
Dockapps (Appearance...) or from its tile's menu in the Dock (Appearance...,
which runs `WPrefs dockapps PROGRAM`): a palette among twelve (the cyan VFD it
had, amber, a red LED, green phosphor, ice, violet, graphite, a green LCD,
paper; the theme's colors, and its accent on a light or a dark face, which
bring the system font with them unless the digits are chosen too) or three colors of one's own; the style of
the digits and letters (segments, a dot matrix, the system font of the
theme, fine rounded strokes), on the tile and in its windows (the month,
the monitors, the mixer) alike; for the clock its
face (the dial and the time, the dial, a clean dial as a watch's, the time,
with the seconds, the time and the date). Each choice shows at once: it is
kept in the dockapp's domain (`~/.config/waymaker/WayClock`: Palette,
Digits, LitColor, BackColor, AccentColor, View) and the dockapp follows
the file as the system tells it changed. Every card WPrefs shows is the dockapp
itself: run with `WMDOCKAPP_RENDER=DIR`, the libwings host draws it once
for each look listed in `DIR/looks`, on no display, without saving them,
and quits (`WDockApp.h`). The palettes, the digits and the segments are
libwings' (`WDockLook.h`, `WSegment.h`), so a dockapp made apart can have
a look too
(`X-Waymaker-Domain` and `X-Waymaker-Looks=colors;digits` in its desktop
entry, `dockapp_look()` in its drawing).

## Runtime dependencies

The dockapps link nothing but libwings and libc: Waymaker stays
self-contained. Three of them run a program of the system, without a shell, for what they show and change:

| Program | Needs | Package (Arch / Debian) | Without it |
|---|---|---|---|
| `wayaudio` | `pactl` (and `parec`), with PulseAudio or PipeWire's `pipewire-pulse` running | `libpulse` / `pulseaudio-utils` | no devices: the tile shows no volume |
| `waynetwork` (Network Settings) | `nmcli`, with NetworkManager running | `networkmanager` / `network-manager` | the settings say NetworkManager is not running; the graph and the monitor window still work (they read `/proc` and `/sys`) |
| `waynetwork` (Advanced...) | `nm-connection-editor`, optional | `nm-connection-editor` / `network-manager-gnome` | the Advanced button is disabled |
| `waynetwork` (Import... of an `.ovpn`) | NetworkManager's OpenVPN plugin, optional | `networkmanager-openvpn` / `network-manager-openvpn` | only WireGuard `.conf` files import |
| `waybluetooth` | `bluetoothctl`, with `bluetoothd` running; `rfkill` optional (to turn on an adapter a key blocked) | `bluez-utils` / `bluez` | the tile shows ----, the settings say there is no adapter |

The graphs take `--interval SECS`, `--bezel-margin N`, `--color-mode
heat|alpha` (CPU and network), `--font SPEC` and `--no-label` (memory and
network); `--help` lists them. Escape or Q in a dockapp's window quits it; in the windows a dockapp opens, Ctrl + / Ctrl - / Ctrl 0 zoom the text, the window keeping its size, and the content follows the window when it is resized or maximized.

```
make            # builds libwings first (the top Makefile gives its tree)
make check      # the tests
make install PREFIX=/usr/local
```

Installed again while they are in the Dock, they are opened again by
Waymaker (src/reopen.c): the kernel tells that the file was replaced, and
when the old process has ended.

## How they are made

They are built on the dockapp API of libwings (`WINGs/WDockApp.h`: the
host, the tile or window, repaint, timer, pointer, buttons, windows of a
dockapp's own; `WINGs/WCanvas.h`: anti-aliased drawing in place of cairo;
`WINGs/WCmdRun.h`: programs run without a shell); what is here is each
dockapp's own.

| File | Role |
|---|---|
| `look.h` | the colors of the displays, from the look chosen for each dockapp (`WDockLook.h` of libwings) |
| `sysmon.c`, `monface.c`, `monapp.c` | `/proc` and `/sys` readers (CPU, memory, network, programs), the monitors' tiles and windows, their host |
| `audioface.c` | wayaudio's tile and mixer (the sound itself: `WAudio.h` of libwings, pactl's JSON read, its commands run without a shell) |
| `audiowave.c` | the graphs of the sound playing in wayaudio's mixer: the samples, their spectrum, the five drawings |
| `batterytext.c`, `batteryface.c` | the picture of waybattery |

What WPrefs shows too is in libwings, shared: nmcli's and bluetoothctl's output read and the Network and Bluetooth Settings (`WNetConf.h`, `WNetPanel.h`, `WBtConf.h`, `WBtPanel.h`: a window of their own here, a page in WPrefs), `/sys/class/power_supply` (`WPowerSupply.h`), a program run in the background (`WCmdJob.h`), the sound (`WAudio.h`) and the list of these dockapps with what each needs (`WDockApps.h`: the Dock does not start one this computer cannot run, WPrefs › Desktop › Dockapps starts and stops them).
| `clockface.c`, `eyes.c` | the pictures of wayclock and wayeyes |
| `calface.c` | dates (Gregorian, ISO weeks), the locale's names and the pictures of waycalendar |
| `matrixrain.c` | the rain of waymatrix (cmatrix's scrolling), its hint and SYSTEM FAILURE |
| `data/icons/` | the icon of each dockapp (WPrefs' Dockapps page, the Dock): a square tile as the Dock's in the theme's colors, in it the dockapp's display with what it shows, in its cyan and amber |

Text is drawn with libwings fonts. The readers take an open file or a
directory, so `tests/` checks them against samples, and the pictures
against known pixels.

## Dockapps made apart from Waymaker

A dockapp of another project (built on libwings' dockapp API) shows in
WPrefs › Desktop › Dockapps, beside these, when it installs a file of its
own in the dockapps folder of the Waymaker ecosystem:
`$PREFIX/share/waymaker/dockapps/<program>.desktop` (any of
`$XDG_DATA_DIRS`, or `~/.local/share/waymaker/dockapps` for the user alone,
which hides a system file of the same name):

```ini
[Desktop Entry]
Type=Application
Name=Doom
Name[pt_BR]=Doom
Comment=The marine's face; a click starts the game
Exec=wmdoom
Icon=wmdoom
# optional, what it needs to be of use: proc, battery, sound, bluetooth
X-Waymaker-Needs=
# optional, its look chosen in WPrefs (WDockLook.h): its defaults domain, and what of it
X-Waymaker-Domain=WMDoom
X-Waymaker-Looks=colors;digits
```

`Exec` is the command WPrefs' Start runs; `Icon` a theme icon (installed in
`hicolor`) or a path; `Hidden=true` leaves it out. The Dock checks the same
needs before starting it (`WDockApps.h`).

## Where they stand

- In Waymaker and wlmaker they live in the Dock through
  `zwlmaker_icon_manager_v1`; elsewhere they are small windows. In
  Waymaker, wayeyes is also told where the pointer is anywhere
  (`zwaymaker_dockapp_pointer_v1`).
- CPU, memory and network are read from Linux's `/proc` and `/sys`; on the
  BSDs these three exit with an error until `sysctl` readers are added (and
  are not offered there: WPrefs and the Dock check it, `WDockApps.h`). The
  battery is `/sys`'s on Linux and apm(8)'s on the BSDs. `wayclock`,
  `wayeyes`, `waycalendar` and `waymatrix` run everywhere.
- Drawn at the logical size: on a HiDPI output the picture is scaled up.
