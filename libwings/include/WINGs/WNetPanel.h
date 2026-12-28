/*
 * WNetPanel.h -- the Network Settings: Wi-Fi, wired and VPN
 *
 * WINGs widgets over NetworkManager: the Wi-Fi radio, the networks in
 * reach (connect, with a password when they ask one; disconnect; forget;
 * a hidden network; rescan), the wired devices (connect, disconnect, their
 * addresses), the settings of a saved network or wired connection (connect
 * by itself, a fixed IPv4 address, DNS, a new Wi-Fi password), the VPNs (connect, disconnect, import an OpenVPN or WireGuard
 * file, remove) and nm-connection-editor for the rest (802.1X, IPv6,
 * routes). Everything goes through nmcli (netconf.c), in the
 * background: nothing waits for a connection to come up.
 *
 * In a window of its own (waynetwork --settings), or inside a frame of
 * another program (a page of WPrefs): netpanel_embed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WNETPANEL_H_
#define _WNETPANEL_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

/* the tabs, for netpanel_show */
enum { NETPANEL_WIFI, NETPANEL_WIRED, NETPANEL_VPN };

/*
 * Opens the window on scr (or brings it forward), on that tab. With
 * quit_on_close the program ends when it is closed (waynetwork
 * --settings); otherwise it hides, and opens again as it was.
 */
void netpanel_show(WMScreen *scr, int tab, int quit_on_close);

/* waynetwork --settings [wifi|wired|vpn]: the window alone, no tile in the Dock */
int netpanel_main(int argc, char **argv);

/*
 * Inside host (a frame of owner, the window its questions are asked over):
 * the pages and the buttons, no Close. netpanel_layout places them for the
 * host's size (after it changed); netpanel_active reads the network and
 * keeps reading it while on (the page shown), looking for networks when it
 * comes on; netpanel_release forgets the widgets before the host goes (they
 * go with it; another language: made again by netpanel_embed).
 */
void netpanel_embed(WMScreen *scr, WMWindow *owner, WMWidget *host);
void netpanel_layout(void);
/*
 * The pages this computer has, as the window shows its tabs: Wi-Fi with a
 * Wi-Fi adapter, Ethernet with an Ethernet one, VPN while NetworkManager
 * runs; nothing when it does not. Asks NetworkManager once.
 */
int netpanel_has(int tab);
/* embedded, the pages have no tabs of their own: the program's tabs show one (NETPANEL_WIFI...) */
void netpanel_select(int tab);
void netpanel_active(int on);
void netpanel_release(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
