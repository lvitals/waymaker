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
 *   X-Waymaker-Domain=WMDoom     (optional: its defaults domain, where its look is kept)
 *   X-Waymaker-Looks=colors;digits  (optional: what of its look WPrefs offers; it reads
 *                                it with dockapp_look() of WDockApp.h)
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
	WMNeedProc,	/* the processor, the memory, the network: Linux's /proc, FreeBSD's sysctl */
	WMNeedBattery,
	WMNeedSoundServer,	/* pactl */
	WMNeedBluetooth	/* bluetoothctl and an adapter */
} WMDockAppNeed;

/* the faces of a dockapp: what it shows, as a watch's */
typedef struct WMDockAppFace {
	const char *name;	/* the value of its faceKey: Both */
	const char *title;	/* N_() */
} WMDockAppFace;

enum {
	WMDockLookColors = 1,	/* a palette, or colors of the user's own */
	WMDockLookDigits = 2	/* the style of its digits */
};

typedef struct {
	const char *program;	/* what runs it: wayclock */
	const char *title;	/* N_(): translated where shown */
	const char *description;	/* N_() */
	const char *icon;	/* its icon (apps/dockapps/data/icons): the program's name */
	WMDockAppNeed need;
	const char *command;	/* the whole command (Exec of a dockapp of the folder), NULL: program */
	Bool external;	/* from the dockapps folder: title and description already in the user's language */
	/* its look (WDockLook.h): chosen in WPrefs › Desktop › Dockapps and its tile's menu in the Dock */
	const char *domain;	/* its defaults domain (WayClock), where the look is kept; NULL: none */
	unsigned looks;	/* what can be chosen: WMDockLookColors, WMDockLookDigits */
	const char *faceKey;	/* the key of the face it shows (View); NULL: it has one */
	const struct WMDockAppFace *faces;	/* its faces, the first the default */
	int nfaces;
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
/* the system's disk or the home folder (path; NULL: $HOME) on one that can fill up: written to, of a size
 * (not a read-only system, nor a pseudo file system); statvfs, as POSIX has it */
Bool WMIsWritableDisk(const char *path);
Bool WMHasWritableDisk(void);
Bool WMHasSoundServerClient(void);	/* pactl */
Bool WMHasSoundSettings(void);	/* pactl, or OSS's mixers on FreeBSD (audio.c) */
Bool WMHasNetworkManagerClient(void);	/* nmcli */
Bool WMHasNetworkSettings(void);	/* nmcli, or wpa_supplicant's control socket (the BSDs) */
Bool WMHasPowerProfiles(void);	/* a power profiles service answers on the system bus (WMReadPowerProfiles) */

/* tests: a directory standing for / and the PATH (NULL: the system's) */
void W_SetDockAppsRoot(const char *root, const char *path);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
