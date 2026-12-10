/*
 * WDockApps.h -- the dockapps of Waymaker, and what this computer has for them
 *
 * Each dockapp of Waymaker (apps/dockapps/) with its name and what it shows, and
 * what it needs to be of use: a battery, a Bluetooth adapter, a sound
 * server, Linux's /proc. What is offered is what is installed (the program
 * in PATH) and can work here: WPrefs lists them so, the Dock does not
 * start one that cannot (a Bluetooth dockapp on a computer without an
 * adapter). The same checks say which settings a computer has (WPrefs
 * shows Network only with nmcli, Bluetooth only with an adapter).
 *
 * A dockapp made apart from Waymaker joins them with a file of its own in
 * the dockapps folder of the Waymaker ecosystem, waymaker/dockapps under
 * $XDG_DATA_HOME (~/.local/share) and each of $XDG_DATA_DIRS
 * (/usr/local/share, /usr/share), the user's hiding a system one of the
 * same name: a desktop entry,
 *
 *   [Desktop Entry]
 *   Type=Application
 *   Name=Doom                    (Name[pt_BR]=... as any desktop entry)
 *   Comment=What it shows; what a click does
 *   Exec=wmdoom                  (the command that starts it)
 *   Icon=wmdoom                  (a theme icon or a path)
 *   X-Waymaker-Needs=proc        (optional: proc, battery, sound, bluetooth)
 *
 * named after its program (wmdoom.desktop). Hidden=true leaves it out.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCKAPPS_H_
#define _WDOCKAPPS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WUtil.h>
#include <sys/types.h>

typedef enum {
	WMNeedNothing,
	WMNeedProc,	/* Linux's /proc (the processor, the memory, the network) */
	WMNeedBattery,
	WMNeedSoundServer,	/* pactl */
	WMNeedBluetooth	/* bluetoothctl and an adapter */
} WMDockAppNeed;

typedef struct {
	const char *program;	/* what runs it: wayclock */
	const char *title;	/* N_(): translated where shown */
	const char *description;	/* N_() */
	const char *icon;	/* its icon (apps/dockapps/data/icons): the program's name */
	WMDockAppNeed need;
	const char *command;	/* the whole command (Exec of a dockapp of the folder), NULL: program */
	Bool external;	/* from the dockapps folder: title and description already in the user's language */
} WMDockAppInfo;

typedef enum {
	WMDockAppAvailable,
	WMDockAppNotInstalled,	/* the program is not in PATH */
	WMDockAppCannotRun	/* this computer lacks what it needs */
} WMDockAppState;

/* the dockapps of Waymaker, then those of the dockapps folder (read on the first call) */
int WMDockAppCount(void);
/* the dockapps folder read again (a dockapp installed since); earlier WMDockAppInfo of it are gone */
void WMRescanDockApps(void);
const WMDockAppInfo *WMDockAppAt(int index);
/* the dockapp a command starts ("waynetwork --interval 2", "/usr/bin/wayclock"), NULL: not ours */
const WMDockAppInfo *WMDockAppFind(const char *command);
/* installed and able to work here; *why (N_(), may be NULL) says what is missing */
WMDockAppState WMDockAppCheck(const WMDockAppInfo *app, const char **why);
/* the program's first word in PATH */
Bool WMProgramInstalled(const char *command);
/* the process of this user running program (by its name), 0 when none */
pid_t WMProgramRunning(const char *program);

/* what this computer has */
Bool WMHasBattery(void);	/* a battery of the computer (not a mouse's) */
Bool WMHasBluetooth(void);	/* bluetoothctl, and an adapter */
Bool WMHasLid(void);	/* a laptop's lid that tells when it closes */
Bool WMHasSoundServerClient(void);	/* pactl */
Bool WMHasNetworkManagerClient(void);	/* nmcli */
Bool WMHasPowerProfiles(void);	/* a power profiles service answers on the system bus (WMReadPowerProfiles) */

/* tests: a directory standing for / and the PATH (NULL: the system's) */
void W_SetDockAppsRoot(const char *root, const char *path);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
