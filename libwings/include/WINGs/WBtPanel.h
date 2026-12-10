/*
 * WBtPanel.h -- the Bluetooth Settings
 *
 * WINGs widgets over BlueZ: the adapter on or off, visible to other
 * devices under its name, the devices it knows (connected first, their
 * kind and battery) and those a search finds; connect (paired, trusted
 * and connected the first time), disconnect, remove. Everything goes
 * through bluetoothctl (btconf.c), in the background: nothing waits for a
 * device; while it is shown it is BlueZ's agent (D-Bus), what pairing asks.
 *
 * In a window of its own (waybluetooth --settings), or inside a frame of
 * another program (a page of WPrefs): btpanel_embed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WBTPANEL_H_
#define _WBTPANEL_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

/* opens the window on scr (or brings it forward); with quit_on_close the program ends with it */
void btpanel_show(WMScreen *scr, int quit_on_close);
/* a search for devices is running (the tile shows it) */
int btpanel_searching(void);
/* waybluetooth --settings: the window alone, no tile in the Dock */
int btpanel_main(int argc, char **argv);

/* inside host, as netpanel_embed (WNetPanel.h) */
void btpanel_embed(WMScreen *scr, WMWindow *owner, WMWidget *host);
void btpanel_layout(void);
void btpanel_active(int on);
void btpanel_release(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
