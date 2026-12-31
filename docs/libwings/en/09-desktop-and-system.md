# 9. Desktop integration and system services

libwings reads the freedesktop.org files itself and asks the system's own
programs (`pactl`, `nmcli`, `bluetoothctl`, `passwd`...) or its D-Bus
services instead of linking libraries. Nothing here needs more than the C
library.

## Applications — `WDesktop.h`

### Desktop entries

```c
WMDesktopEntry *e = WMFindApplication("wterm");          /* by ID, app_id or StartupWMClass */
if (e) {
	printf("%s: %s\n", WMDesktopEntryName(e), WMDesktopEntryComment(e));
	WMLaunchDesktopEntry(e, NULL, 0);                    /* detached, in its own session */
}
```

| Function | Purpose |
|---|---|
| `WMReadDesktopEntry(path, id)`, `WMFreeDesktopEntry` | one file |
| `WMDesktopEntryName`, `...GenericName`, `...Comment` (localized), `...Icon`, `...Exec`, `...Type`, `...ID`, `...Path`, `...StartupWMClass`, `...Terminal`, `...Categories`, `...Keywords`, `...KeyFile` | its keys |
| `WMDesktopEntryShouldShow` | to be listed (not hidden, for this desktop, its TryExec found) |
| `WMDesktopEntryCommand(e, files, n)` | its argv with the field codes expanded (free with `WMFreeStringList`) |
| `WMLaunchDesktopEntry(e, files, n)` | started, detached; in the terminal when `Terminal=true` |
| `WMLaunchCommand(argv, dir, terminal)`, `WMLaunchTerminal(dir)` | any command, the terminal |
| `WMSetLaunchTokenProvider`, `WMSetLauncherOverrides` | activation tokens, programs standing in for others |
| `WMGetApplications()`, `WMRescanApplications()`, `WMFindApplication(id)` | the installed ones |
| `WMGetApplicationCategories()` | by category, as menus show them (`WMAppCategory`) |
| `WMReadKeyFile`, `WMKeyFileString`, `WMKeyFileLocaleString`, `WMKeyFileBool`, `WMKeyFileInt`, `WMKeyFileList`, `WMKeyFileGroups`, `WMFreeKeyFile` | any file of the `.desktop` format |

### File types and their programs

```c
char *type = WMMimeTypeOfFile(path);                       /* "image/png", new */
WMDesktopEntry *app = WMDefaultApplicationForMimeType(type);
WMArray *all = WMApplicationsForMimeType(type);            /* the default first */
const char *what = WMMimeTypeComment(type);                /* "PNG image" in the session's language */
WMArray *icons = WMMimeTypeIconNames(type);                /* names to look for in the theme */
```

Also `WMMimeTypeOfName` (by the name only), `WMMimeParentTypes`,
`WMMimeTypeIsA(type, "text/plain")`, `WMMimeCanonicalType`,
`WMSetDefaultApplicationForMimeType(type, id)` (writes `mimeapps.list`),
`WMForgetMimeData`. To open files as a file manager does use `WMOpenFiles`
([chapter 5](05-menus-and-panels.md#opening-files-as-a-file-manager-does)).

### The applications menu files

`WMReadApplicationsMenu(forEditing)` reads the menu of the Desktop Menu
Specification into a tree of `WMAppMenuNode`; `WMFreeApplicationsMenu`,
`WMApplicationsMenuStamp` (changes when the files change). Editing as menu
editors do: `WMAppMenuSetVisible`, `WMAppMenuEditEntry`,
`WMAppMenuEditMenu`, `WMAppMenuNewEntry`, `WMAppMenuNewMenu`,
`WMAppMenuNewSeparator`, `WMAppMenuDelete`, `WMAppMenuMove`,
`WMAppMenuCanRevert`, `WMAppMenuRevert`, `WMAppMenuRestoreSystem`.

### Icon themes

`WMFindIconFile(name, size, scale)` (with fallbacks `a-b-c` → `a-b` → `a`),
`WMFindExactIconFile`, `WMGetIconThemeName`, `WMSetIconThemeName`,
`WMListIconContexts`, `WMListIconNames(context)`. To draw an icon use
`WMCreatePixmapFromIconName` ([chapter 6](06-drawing.md#pixmaps-and-icons)).

### Other desktop data

| Function | Purpose |
|---|---|
| `WMUserDirectory("DOWNLOAD", "Downloads")` | the user's named folders (*new*) |
| `WMCurrentDesktops()` | `$XDG_CURRENT_DESKTOP` as a list |
| `WMReadDesktopSessions`, `WMFindDesktopSession`, `WMFreeDesktopSessions`, `WMDesktopExecWithoutFieldCodes` | the sessions one can log in to |
| `WMGetDesktopColors(toolkit, &colors)`, `WMDesktopToolkit()` | the colors of the GTK or Qt theme |

## D-Bus

libwings speaks D-Bus by itself. A **call** (not waited for) and its reply:

```c
WMDBus *bus = WMDBusOpenSession();                    /* or WMDBusOpenSystem() */
WMPropList *args = WMCreatePLArray(NULL);
/* add the arguments as strings, arrays, dictionaries (see below) */
unsigned serial = WMDBusCall(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                             "org.freedesktop.Notifications", "Notify", "susssasa{sv}i", args);
WMReleasePropList(args);
```

Arguments and replies are property lists: strings for strings and numbers
(`"YES"`/`"NO"` for booleans), data for `ay`, arrays for arrays and
structures, dictionaries for `a{..}`; `WMDBusVariant(signature, value)`
makes a variant.

A **service**: put `WMDBusFD(bus)` in an input handler and read the messages:

```c
static void busReadable(int fd, int mask, void *data)
{
	WMDBus *bus = data;
	do {
		WMDBusMessage *m = WMDBusRead(bus);
		if (m == NULL)
			return;                                   /* the bus is gone */
		if (WMDBusMessageIsCall(m) && strcmp(WMDBusMessageMember(m), "Ping") == 0)
			WMDBusReply(bus, m, "s", reply);
		WMDBusFreeMessage(m);
	} while (WMDBusQueued(bus) > 0);
}

if (WMDBusRequestName(bus, "org.example.MyApp"))
	WMAddInputHandler(WMDBusFD(bus), WIReadMask, busReadable, bus);
```

| Function | Purpose |
|---|---|
| `WMDBusOpenSession`, `WMDBusOpenSystem`, `WMDBusClose`, `WMDBusFD`, `WMDBusQueued` | the connection |
| `WMDBusRequestName` | own a name |
| `WMDBusRead`, `WMDBusFreeMessage` | messages (calls, replies, signals) |
| `WMDBusMessageIsCall`, `WMDBusMessageIsSignal`, `WMDBusMessageIsError`, `WMDBusMessageErrorName`, `WMDBusMessagePath`, `WMDBusMessageInterface`, `WMDBusMessageMember`, `WMDBusMessageSender`, `WMDBusMessageSignature`, `WMDBusMessageReplySerial`, `WMDBusMessageArguments` (*new* array), `WMDBusMessageAllowsInteraction` | reading a message |
| `WMDBusReply`, `WMDBusReplyError` | answering a call |
| `WMDBusCall`, `WMDBusCallInteractive` | calling (interactive: polkit may ask a password) |
| `WMDBusSignal` | a signal of the service |
| `WMEmitSessionSignal(path, iface, member, ints, n)` | a quick signal to the session |

## Power and the session

| Function | Purpose |
|---|---|
| `WMPowerActionAvailable(WMPowerOff / WMPowerReboot / WMPowerSuspend / WMPowerHibernate)`, `WMPowerActionCommand` | what the system can do and how |
| `WMReadPowerProfiles(&offered, &active)`, `WMSetPowerProfile`, `WMPowerProfileName` | power profiles (performance, balanced, power saver) |
| `WMInhibitLogind(what, who, why, mode)` | a logind lock (the power key, the lid, sleep): a descriptor, closed to release |

## Accounts — `WAccounts.h`

| Function | Purpose |
|---|---|
| `WMReadUserAccounts(NULL, 0)`, `WMFreeUserAccounts` | the people's accounts (`WMUserAccount`: name, realName, home, shell, uid) |
| `WMGetUserAccount`, `WMFreeUserAccount`, `WMIsLoginShell`, `WMMinimumPeopleUid` | one account |
| `WMUserAccountPicture`, `WMCreateUserAccountPixmap(scr, account, size)` | its picture (or its initials on a color) |
| `WMLoadUserPicture`, `WMCreateUserPicturePixmap`, `WMSetUserAccountPicture`, `WMSetUserPictureFolder` | pictures of people |
| `WMUserAccountServiceValue(name, "Language")` | AccountsService's keys |
| `WMAccountsServiceAvailable`, `WMSetAccountRealName`, `WMSetAccountServicePicture`, `WMSetAccountPassword`, `WMCreateAccount`, `WMDeleteAccount`, `WMIsValidAccountName` | changes through the accounts service (polkit asks) |
| `WMChangeOwnPassword(current, new, error, size)` | through `passwd` |

## Running system programs — `WCmdRun.h`, `WCmdJob.h`

```c
const char *args[] = { "-t", "-f", "DEVICE,STATE", "device", NULL };
int status;
char *out = cmd_run("nmcli", args, 0, &status);    /* no shell; English messages; new */
```

| Function | Purpose |
|---|---|
| `cmd_run(program, args, wantErr, &status)` | runs and returns the output (blocks: short commands only) |
| `cmd_run_input(program, args, input, wantErr, &status)` | the same, `input` on its standard input: a password never goes among the arguments, which every user can read |
| `cmd_have(program)` | found in `PATH` |
| `cmd_launch(program, arg)` | started on its own, not waited for |
| `cmd_strip_escapes(text)` | terminal escapes removed |
| `cmdjob_start(program, args, done, data)`, `cmdjob_busy`, `cmdjob_stop` | in the background: `done(status, output, data)` at the end, the window goes on |

Never put a text typed by the person in a shell command: pass it as an
argument (`cmd_run`, `WMLaunchCommand`) — no quoting to get wrong.

## Sound — `WAudio.h`

```c
AudioState s;
if (audio_read(&s, 1)) {                                  /* 1: the programs too */
	const AudioDevice *out = audio_default(&s, AUDIO_OUTPUT);
	audio_set_volume(AUDIO_OUTPUT, out->name, 60);
}
```

Outputs and inputs (`AudioDevice`: volume, balance, mute, default), the
programs playing and recording (`AudioStream`), the cards and their profiles
(`AudioCard`): `audio_read`, `audio_read_cards`, `audio_default`,
`audio_card_of`, `audio_set_volume`, `audio_set_mute`, `audio_toggle_mute`,
`audio_set_default`, `audio_set_stream_volume`, `audio_toggle_stream_mute`,
`audio_move_stream`, `audio_set_profile`, `audio_set_volume_balance`,
`audio_channel_volumes`; changes as they happen: `audio_subscribe` (a
descriptor to watch), `audio_subscribe_stop`; the level of an input:
`audio_meter_start`, `audio_meter_level`, `audio_meter_stop`; what
an output plays, to draw it: `audio_wave_start`.

## Network — `WNetConf.h`, `WNetPanel.h`

`netconf_read(&state)` reads the Wi-Fi radio, the devices, the networks in
reach and the saved connections (`NetState`); `netconf_read_details`,
`netconf_device_of_type`, `netconf_state_text`, `netconf_is_enterprise`,
`netconf_run`. `netconf_read_profile` and `netconf_profile_args` read and change
a saved connection (connects by itself, fixed IPv4 address, DNS);
`netconf_set_wifi_password` its password. The **Network Settings** as a window or inside a page of
another program:

```c
netpanel_show(scr, NETPANEL_WIFI, 0);         /* a window */
netpanel_embed(scr, ownerWindow, frame);      /* inside a frame */
netpanel_layout();                            /* after the frame changed size */
netpanel_active(1);                           /* the page is shown: keep it up to date */
netpanel_release();                           /* before the frame goes */
```

`netpanel_has(tab)` says whether this computer has Wi-Fi, Ethernet or VPN
(show only what the hardware has); `netpanel_select(tab)` shows one page.

## Bluetooth — `WBtConf.h`, `WBtPanel.h`

`bt_read(&state)`, `bt_read_summary` (`BtState`: the adapter, the devices
with their kind and battery), `bt_kind`, `bt_valid_addr`. The **Bluetooth
Settings**: `btpanel_show`, `btpanel_embed`, `btpanel_layout`,
`btpanel_active`, `btpanel_release`, `btpanel_searching`.

## Batteries and lights — `WPowerSupply.h`, `WBacklight.h`

```c
PowerSupply *ps = power_supply_create(POWER_SUPPLY_DIR);
power_supply_read(ps);
for (size_t i = 0; i < ps->nbatteries; i++)
	printf("%s %llu%%\n", ps->batteries[i].name, (unsigned long long)ps->batteries[i].capacity);
power_supply_destroy(ps);
```

`power_supply_status` (on mains or not), `power_supply_minutes_left` (until
empty, only while it discharges), `battery_status_parse`; without
`/sys` (the BSDs) `power_supply_create_apm`.

`WMLightGet(WMLightScreen)`, `WMLightSet(WMLightKeyboard, 50)`,
`WMLightSteps`, `WMLightFind`: the screen and keyboard backlight.

What this computer has (to offer only what works): `WMHasBattery`,
`WMHasBluetooth`, `WMHasLid`, `WMHasSoundServerClient`,
`WMHasNetworkManagerClient`, `WMHasPowerProfiles`, `WMProgramInstalled`,
`WMProgramRunning` (`WDockApps.h`).

## Screen capture

`WCapture.h` captures the monitors and windows (wlr-screencopy,
ext-image-copy-capture):

```c
const char *error;
if (shot_connect(&error)) {
	double scale;
	RImage *all = shot_capture(shot_layout_box(), 0, &scale, &error);
	RSaveImage(all, "screen.png", "PNG");
	RReleaseImage(all);
	shot_disconnect();
}
```

Also `shot_output_count`, `shot_output`, `shot_find_output`,
`shot_can_capture_windows`, `shot_capture_window`, recordings
(`shot_record_box`, `shot_record_window`) and streams for a program's own
poll loop (`shot_stream_monitor`, `shot_stream_window`, `shot_stream_fd`,
`shot_stream_dispatch`, `shot_stream_image`, `shot_stream_next`, zero copy
`shot_stream_wrap`/`shot_stream_into`), `shot_parse_geometry`.

`WWaymaker.h` asks the Waymaker compositor: `wm_ask_select_area`,
`wm_ask_select_window`, `wm_ask_active_window`, `wm_ask_windows`,
`wm_ask_pointer_output`, `wm_ask_countdown`, `wm_ask_begin_capture`,
`wm_ask_end_capture`, `wm_ask_keep_clipboard`, `wm_ask_keep_on_top`,
`wm_ask_close` (answers `WM_ASK_DONE`, `WM_ASK_CANCELLED`, `WM_ASK_FAILED`).

`WScreenMap.h` draws the monitors as they are placed with their windows
(`WMCreateScreenMap`, `WMAddScreenMapMonitor`, `WMAddScreenMapWindow`,
`WMSetScreenMapChoice`, `WMSetScreenMapAction`...) and runs the panel that
asks which monitor or window to share: `WMRunSourceChooser`.

## On-screen keyboard

`WVirtualKeyboard.h` gives the keys, their layout (`"us"`, `"br"`) and what a
tap sends; a compositor draws it with `WMPaintVirtualKeyboard`. A program
that shows it itself (a kiosk, a login screen) uses the widget:

```c
WMKeyboardView *kv = WMCreateKeyboardView(content, "br");
WMSetKeyboardViewTarget(kv, win);          /* types into the focused view of win */
WMAddBoxWidget(content, kv, False, True);
```

Also `WMSetKeyboardViewLayout`, `WMSetKeyboardViewHideAction`,
`WMResetKeyboardView`, `WMKeyboardViewSend`, and the keyboard model
(`WMCreateVirtualKeyboard`, `WMVirtualKeyboardKeyAt`,
`WMVirtualKeyboardPress`, `WMVirtualKeyboardRelease`...).
