# wmpowerd

Waymaker's power profiles service: the computer in **Performance**,
**Balanced** or **Power Saver**, on the system bus with
power-profiles-daemon's interface, so WPrefs › System › Power › Power Mode,
the compositor's power saver on low battery and any other program that
speaks that interface work without TLP or power-profiles-daemon.

- both names of the interface, each on its own object:
  `org.freedesktop.UPower.PowerProfiles` (`/org/freedesktop/UPower/PowerProfiles`)
  and `net.hadess.PowerProfiles` (`/net/hadess/PowerProfiles`, before 0.20);
- properties `ActiveProfile` (read and written), `Profiles`,
  `ActiveProfileHolds`, `PerformanceDegraded`, `PerformanceInhibited`,
  `Actions`, `ActionsInfo`, `Version`, `BatteryAware` (read and written);
  methods `HoldProfile`, `ReleaseProfile`, `SetActionEnabled`; signals
  `ProfileReleased` and `PropertiesChanged`; `Introspectable` and `Peer`;
- **holds**: a program may hold performance or power-saver while it needs
  it (the power saver wins over performance); the person choosing a
  profile lets them go, and so does the program leaving the bus;
- **who may change it**: root and the `operator` group (who may shut the
  computer down and suspend it on the BSDs, where no session tracker tells
  polkit who is at the seat: `pw groupmod operator -m USER` on FreeBSD),
  else whom polkit allows, the person of the active session
  (`org.waymaker.powerprofiles.switch-profile`,
  `org.waymaker.powerprofiles.hold-profile`); polkit is asked without
  waiting, so the service keeps answering while its agent asks for a
  password. Without polkit, root and the operator group alone;
- the person's profile and `BatteryAware` kept in `/var/lib/wmpowerd/state`
  (a property list) and put back when it starts;
- on battery (UPower's `OnBattery`) the balanced profile saves more, unless
  `BatteryAware` is off.

## Drivers

As power-profiles-daemon, one CPU driver and one platform driver, the
first that the computer answers to, found by what the system has rather
than by its name:

| Driver | System | What it sets |
|---|---|---|
| `intel_pstate`, `amd_pstate` | Linux | each cpufreq policy's energy performance preference (`performance`, `balance_performance`, `balance_power` on battery, `power`), the governor that lets it be written (`powersave`), each processor's energy bias (0, 6, 8 on battery, 15) where it has one |
| `cpufreq` | Linux | without an EPP (acpi-cpufreq, intel_pstate passive): each policy's governor, `performance`, `schedutil` else `ondemand`, `conservative` else `powersave`; a profile only where a governor of it is there |
| `platform_profile` | Linux | the firmware's profile (`/sys/firmware/acpi/platform_profile`): `performance`, `balanced`, `low-power` else `quiet` else `cool` |
| `hwpstate_intel` | FreeBSD | each processor's `dev.hwpstate_intel.N.epp`: 0, 50, 75 on battery, 100 |
| `perfpolicy` | OpenBSD | `hw.perfpolicy`: `high`, `auto`, `manual` with `hw.setperf=0` |
| `est`, `powernow`, `cpu` | NetBSD | `machdep.*.frequency.target`: the lowest for the power saver; the highest for balanced, or, where the highest is the turbo level (1 MHz over the nominal one), the turbo level for performance and the nominal one for balanced (no performance without it) |
| `cpufreq` | FreeBSD | without `hwpstate_intel` (est, hwpstate_amd, acpi_perf): `dev.cpu.0.freq`, which sets every processor, the levels of `dev.cpu.0.freq_levels` as for NetBSD: the turbo one for performance where there is one, the nominal highest for balanced, the lowest for the power saver |
| `placeholder` | any | where the firmware has no profiles: balanced and power-saver offered, nothing changed, so the programs still know what the person asked for |

Linux's `/sys` is read and written as files, the BSDs' `sysctl(8)` run as
a program by its path (`/sbin/sysctl`: the bus starts the service with no
`PATH`); nothing is linked, and the bus is libwings' own D-Bus. DragonFly
BSD has the placeholder alone, and its `powerd(8)` follows the load.

## Install

Only one service may answer for the interface: remove power-profiles-daemon
and tlp-pd first (`make install` refuses while their activation files are
there). TLP itself changes the same settings on its own when the power
source changes: remove it too, or turn off its CPU and platform settings.

With systemd:

```
make
sudo make install PREFIX=/usr
sudo systemctl enable --now wmpowerd.service
```

Without systemd (OpenRC, runit, the BSDs):

```
make
sudo make install
```

The system bus starts it when a program first asks for the profile. On
FreeBSD stop `powerd` (`sysrc powerd_enable=NO`), which would change the
speed under it.

Installed: `$(PREFIX)/libexec/wmpowerd`; the D-Bus activation files of both
names (`share/dbus-1/system-services`), the bus' policy that lets root own
them (`org.waymaker.PowerProfiles.conf`, in the `system.d` that the system
bus' own `system.conf` names, whatever `PREFIX` is: `/etc/dbus-1` on Linux,
`/usr/local/etc/dbus-1` with FreeBSD's ports, `/usr/pkg/etc/dbus-1` with
pkgsrc; `BUSPOLICYDIR=` gives another), polkit's
actions (`share/polkit-1/actions/org.waymaker.powerprofiles.policy`) and the
systemd unit (`lib/systemd/system/wmpowerd.service`, which conflicts with
`power-profiles-daemon.service` and `tlp-pd.service`).

Check that it answers:

```
busctl get-property org.freedesktop.UPower.PowerProfiles \
    /org/freedesktop/UPower/PowerProfiles org.freedesktop.UPower.PowerProfiles ActiveProfile
```

```
wmpowerd [--state-dir DIR] [--root DIR]
```

`--root` stands a directory for `/` when `/sys` is read and written: the
tests' own.

## Tests

`make check`: `tests/test_wmpowerd` puts every driver on a `/sys` of its
own and on a `sysctl(8)` of its own (`tests/fakesysctl`, its nodes the
files of a directory), and the holds on the person's profile;
`tests/test_service` runs wmpowerd on a bus of its own (where there is a
`dbus-daemon`), the test being both the programs that ask and polkit that
answers: refused, allowed, the profile in `/sys` and in the state, holds
let go by their owner, by a new choice and by a program leaving the bus,
the signals heard, the profile put back on the next start.
