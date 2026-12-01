/*
 * waynetwork.c -- the network in the Dock, and its settings
 *
 * Once waynetgraph; now the graph
 * and its numbers in wayclock's segments, a window with everything
 * (monapp.c, monface.c, sysmon.c), and the Network Settings (netpanel.c):
 * Wi-Fi, wired and VPN through NetworkManager's nmcli.
 *
 *   waynetwork                         the tile (a click: the monitor,
 *                                      the middle button: the settings)
 *   waynetwork --settings [wired|vpn]  the settings alone (a key binding, a menu)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "monapp.h"
#include <WINGs/WNetPanel.h>

#include <WINGs/WUtil.h>
#include <string.h>

static void settings(WMScreen *scr)
{
	netpanel_show(scr, NETPANEL_WIFI, 0);
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	int i;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */
	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "--settings") == 0)
			return netpanel_main(argc, argv);
	monapp_set_middle_click(settings);
	return monapp_run(argc, argv, MON_NET);
}
