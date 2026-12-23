/*
 * waybluetooth.c -- Bluetooth in the Dock, and its settings
 *
 * The tile shows the Bluetooth rune (dim when off, amber while searching),
 * the device connected and, in wayclock's segments, its battery or the
 * state (ON, OFF, LINK). Several connected: the wheel goes from one to
 * the next (a dot each over the name, the one shown lit), the one chosen
 * kept while it stays connected. A click opens the Bluetooth Settings
 * (btpanel.c); the middle button turns Bluetooth on or off. Through BlueZ's
 * bluetoothctl, as waynetwork goes through nmcli.
 *
 *   waybluetooth             the tile
 *   waybluetooth --settings  the settings alone (a key binding, a menu)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WBtConf.h>
#include <WINGs/WBtPanel.h>
#include <WINGs/WCmdRun.h>
#include <WINGs/WDockApp.h>
#include "monface.h"

#include <WINGs/WUtil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BtState st;
static char chosen[20];	/* the address of the device shown, "": the first one */

/* the devices connected, and which of them is shown (the one chosen, else the first) */
static int connected_devices(const BtDevice **list, int *shown)
{
	int i, n = 0;

	*shown = 0;
	for (i = 0; i < st.ndev && n < BT_MAX_DEVICES; i++)
		if (st.dev[i].connected) {
			if (strcmp(st.dev[i].addr, chosen) == 0)
				*shown = n;
			list[n++] = &st.dev[i];
		}
	return n;
}

static void draw_tile(DockApp *app, Canvas *cv, void *data)
{
	const BtDevice *list[BT_MAX_DEVICES], *dev;
	int shown, connected = connected_devices(list, &shown);

	(void)app;
	(void)data;
	dev = connected > 0 ? list[shown] : NULL;
	monface_bt_tile(cv, st.present, st.powered, btpanel_searching() || st.discovering, connected, shown,
			dev ? dev->name : NULL, dev ? dev->battery : -1);
}

/* the wheel: the next device connected (down), the one before (up), around */
static void wheel(DockApp *app, int next)
{
	const BtDevice *list[BT_MAX_DEVICES];
	int shown, connected = connected_devices(list, &shown);

	if (connected < 2)
		return;
	shown = (shown + (next ? 1 : connected - 1)) % connected;
	snprintf(chosen, sizeof(chosen), "%s", list[shown]->addr);
	dockapp_redraw(app);
}

static void tick(DockApp *app, void *data)
{
	(void)data;
	bt_read_summary(&st);
	dockapp_redraw(app);
}

static void tile_button(DockApp *app, unsigned button, double x, double y, void *data)
{
	(void)x;
	(void)y;
	(void)data;
	if (button == 4 || button == 5) {
		wheel(app, button == 5);
	} else if (button == 1) {
		btpanel_show(dockapp_screen(app), 0);
	} else if (button == 2 && st.present) {
		const char *args[] = { "power", st.powered ? "off" : "on", NULL };
		int status;

		free(cmd_run("bluetoothctl", args, 0, &status));
		tick(app, NULL);
	}
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--settings") == 0)
			return btpanel_main(argc, argv);
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("%s", _("Usage: waybluetooth [--settings]\n"
			       "Bluetooth in the Dock: the rune (dim when off, amber while searching), the\n"
			       "device shown, its battery or the state; the wheel goes from one device\n"
			       "connected to the next. A click opens the Bluetooth Settings (on/off,\n"
			       "visible, the devices: set up, connect, disconnect, remove, search); the\n"
			       "middle button turns Bluetooth on or off.\n"
			       "  --settings  the settings alone, without a tile\n"
			       "Needs BlueZ's bluetoothctl.\n"));
			return EXIT_SUCCESS;
		}
	}
	bt_read_summary(&st);
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayBluetooth";
	spec.title = N_("Bluetooth");
	spec.draw = draw_tile;
	spec.button = tile_button;
	spec.tick = tick;
	spec.interval_ms = 3000;
	return dockapp_run(&argc, argv, &spec);
}
