# wdm

The login manager of Waymaker, on libwings: the login screen, PAM, the
sessions. C99 and POSIX, built with make; nothing linked but libc (PAM and
crypt are opened at run time).

```
make                 wdm, wdm-greeter, wdm-config
make check           the tests (PAM is never called by them)
make nested          the login screen in a window of this desktop, your own
                     password, then wterm (make run at the top: then Waymaker)
sudo make install PREFIX=/usr
```

## What runs

| Program | Runs as | Does |
|---|---|---|
| `wdm` | root (`wdm.service`) | the login screen on `FirstVT`, one worker per attempt (PAM), the session started on that terminal, the login screen again after the logout; `wdm --switch` opens another on a free terminal |
| `wdm-greeter` | the user `wdm`, in a session of its own (logind class `greeter`), under a compositor | the login screen: it asks and tells, never decides |
| `wdm-config` | root, through `pkexec` | a person's automatic login turned on or off, the monitor of the login (WPrefs › System › Users) |

The login screen's compositor is Waymaker itself (`waymaker --greeter`):
the login screen its one program, fullscreen on every monitor; no Dock, no
Clip, no menus, no key bindings of a desktop; Control+Alt+F1 ... F12 change
the terminal, as in every Waymaker on a TTY; it ends when the login screen
does. Once someone is authenticated the login fades out, the person's
background alone stays, and the session (Waymaker, or any other of
`wayland-sessions` and, with `xinit`, `xsessions`) starts on a free terminal
of its own. When its compositor has taken that terminal over, the daemon
shows it, from the login screen's picture to the session's without the
console between them (after 20 seconds it is shown anyway). Waymaker
keeps its monitors off until its background is made (the login screen's
picture stays on the screen meanwhile), turns them on with it in their
first frame and says so on `WDM_READY_FD`, a descriptor only a Waymaker
session gets: the login screen and its compositor end then, all of them
(other sessions: a few seconds after they are shown). Leaving Waymaker
(Exit, Mod+Shift+E) goes the other way round: Waymaker says so on the same
descriptor, the login screen is made on its own terminal and shown once
its compositor has it (that compositor's background the login screen's
picture, so its monitors come on with it), and Waymaker ends when its
terminal is no longer shown; after other sessions the login screen's
terminal is shown only once it is ready, never its console. What
stays running is the daemon and the worker holding the person's PAM session
until the logout.

## The login screen

- the people of the computer with their pictures and full names; *Not
  listed?* to type a name (a drawn outline for the one not known yet);
  the list and the password fade one into the other, the screen keyboard
  slides up from the bottom; no list at all with `DisableUserList`;
- the password as PAM asks it, a fingerprint or a smart card when enabled,
  an expired password changed there; Caps Lock said; the eye at the end of the field shows or hides it; back
  to the list after `AllowedFailures` wrong attempts;
- the session, the language (icons at the left of the bar, their menus) and
  the keyboard layout to log in with, each person's last ones first; the layout is the person's own (`KeyboardLayout`
  of their Waymaker), the login screen's keyboard at once;
- the keyboard everywhere: Tab and Shift+Tab between the controls, the
  arrows in the list, Return to choose, Escape back to the list, F12 the
  power menu, F11 the accessibility menu, Super+Space the next layout;
- the bar and the login on the primary monitor (`LoginMonitor = Primary`,
  the default), or on the monitor the pointer (or a finger) goes to,
  whatever the monitors' places, two or four, side by side or one over the
  other (`LoginMonitor = Pointer`); WPrefs › System › Users chooses. A
  monitor plugged in or out meanwhile: the login goes to the primary one;
- the banner, the logo, the computer's name, the clock, the battery (only
  when the computer has one: its level, charging or not), the
  power menu (unless `DisableRestartButtons`): suspend, hibernate, restart
  and power off each asked first in a panel of its own, its icon, Cancel
  and the action, that takes the place of the login (one fades into the
  other; Escape brings the login back); the timed login counting down;
- each person's desktop: the `WorkspaceBack` they see in Waymaker and the
  look of their programs (the widgets' colors, the GTK or Qt theme's when
  `WidgetColors` says so, the system fonts), copied as them each time the
  login screen comes up; the person highlighted in the list (else the one
  who logged in last) is shown at once, background and theme; or
  `Background` for everyone;
- accessibility (libwings' `WAccessibility.h`): high contrast, large text,
  screen reader (`spd-say`, `espeak-ng` or `espeak`), screen keyboard,
  visual alerts, sticky, slow and bounce keys; Super+Alt+S, Super+Alt+8 and
  Super+Alt+K; what is chosen stays for the next time;
- touchscreens: fingers everywhere, the screen keyboard (libwings'
  `WMKeyboardView`) when the screen is touched (`ScreenKeyboard = Touch`),
  always, or never.

## Security

- the login screen runs as `wdm`, never root; its socket is in a directory
  only root enters and accepts only that user (peer credentials);
- each attempt is a worker of its own with PAM inside; the daemon passes
  the conversation on and wipes it;
- the login screen names a session; the daemon reads its command from the
  `.desktop` files itself; timed and automatic logins are checked against
  the settings;
- the login screen's whole session ends before a person's starts;
- a session gets an environment made anew, its own groups and user (checked:
  no way back to root), its descriptors closed, no core dumps;
- what a person shares with the login screen (background, picture, session)
  is read by a child running as them, never by root.

## Settings

`/etc/xdg/waymaker/WDM`, a property list (`data/WDM`, `config.c` lists every
key): `AutomaticLoginEnable`, `AutomaticLogin`, `TimedLoginEnable`,
`TimedLogin`, `TimedLoginDelay`, `WaylandEnable`, `XorgEnable`,
`DefaultSession`, `GreeterUser`, `GreeterCompositor` (`waymaker`, or a
command with `%g` for the greeter: `cage -s -- %g`), `FirstVT`,
`EnableUserSwitching`, `DisableUserList`, `IncludeUsers`, `ExcludeUsers`,
`BannerMessageEnable`, `BannerMessageText`, `BannerMessagePath`, `Logo`,
`Background`, `DisableRestartButtons`, `AllowedFailures`, `UnlockKeyring`
(on: the login's password opens the keyring of the session, wmsecrets,
given to it on a pipe and wiped),
`EnablePasswordAuthentication`, `EnableFingerprintAuthentication`,
`EnableSmartcardAuthentication`, `ClockShowDate`, `ClockShowSeconds`,
`Clock24Hour`, `Language`, `KeyboardLayouts`, `LoginMonitor`, `ScreenKeyboard`,
`HighContrast`, `LargeText`, `ScreenReader`, `VisualAlerts`, `StickyKeys`,
`SlowKeys`, `BounceKeys`, `DefaultPath`, `Debug`.

Each person's own (WPrefs › System › Users): their picture, their full
name, their password, the session they log in to, their automatic login.

## Installing: a service on Linux and the BSDs

`make install` puts the programs in place and the service of the system it
runs on, found by itself (or `INIT=` one of them); it makes the user `wdm`
when it is missing. The daemon makes its directories itself, on every
system. Then the service is enabled as each system does it:

| System | `make install` puts | Enable |
|---|---|---|
| Linux, systemd | `lib/systemd/system/wdm.service`, `lib/sysusers.d/wdm.conf` | `systemctl disable display-manager; systemctl enable wdm` |
| Linux, OpenRC (Alpine, Gentoo, Artix) | `/etc/init.d/wdm` | `rc-update add wdm default` |
| Linux, runit (Void) | `/etc/sv/wdm/run` | `ln -s /etc/sv/wdm /var/service/` |
| FreeBSD, DragonFly | `$PREFIX/etc/rc.d/wdm` (`/etc/rc.d/wdm` for `PREFIX=/usr`) | `sysrc wdm_enable=YES seatd_enable=YES dbus_enable=YES` |
| NetBSD | `/etc/rc.d/wdm` | `wdm=YES` in `/etc/rc.conf` |
| OpenBSD | `/etc/rc.d/wdm` | `rcctl enable wdm` |

```
sudo make install PREFIX=/usr                 # Linux
doas make install PREFIX=/usr/local           # the BSDs
```

What each system does differently, by itself:

| | Linux | FreeBSD, DragonFly, NetBSD | OpenBSD |
|---|---|---|---|
| authentication | Linux-PAM (`data/pam/linux`) | OpenPAM (`data/pam/openpam`) | BSD Authentication (`login.conf` styles) |
| the person's limits and groups | `initgroups` | `setusercontext` (`login.conf`) | `setusercontext` |
| the seat | logind (or elogind) | seatd | seatd |
| `XDG_RUNTIME_DIR` | `pam_systemd` / `pam_elogind` | `pam_xdg`, else made by wdm in `/var/run/xdg` | made by wdm in `/var/run/xdg` |
| terminals | `/dev/ttyN` | `/dev/ttyvN`, `/dev/ttyEN` (NetBSD) | `/dev/ttyCN` |
| state, sockets | `/var/lib/wdm`, `/run/wdm` | `/var/db/wdm`, `/var/run/wdm` | `/var/db/wdm`, `/var/run/wdm` |
| messages | the journal | syslog (`wdm --syslog`) | syslog |

On the BSDs the login screen's compositor takes the seat through seatd: the
user `wdm` is put in seatd's group (`video` on FreeBSD) when it exists.

The Linux PAM files are those of Arch Linux (`system-local-login`);
elsewhere include the system's own (`common-auth`... on Debian). PAM files
are not replaced by a later install.
