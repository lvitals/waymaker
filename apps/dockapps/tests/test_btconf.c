/*
 * test_btconf.c -- waybluetooth: bluetoothctl's text read
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WBtConf.h>
#include <WINGs/WCmdRun.h>
#include "../../../libwings/tests/test.h"

#include <string.h>

static BtState s;

static void testShow(void)
{
	char show[] = "Controller 5C:C9:D3:00:00:27 (public)\n"
		"\tManufacturer: 0x001d (29)\n"
		"\tName: ideapad320\n"
		"\tAlias: My Laptop\n"
		"\tPowered: yes\n"
		"\tPowerState: on\n"
		"\tDiscoverable: no\n"
		"\tPairable: yes\n"
		"\tUUID: Audio Sink                (0000110b-0000-1000-8000-00805f9b34fb)\n"
		"\tDiscovering: yes\n";
	char blocked[] = "Controller 5C:C9:D3:00:00:27 (public)\n\tPowered: no\n\tPowerState: off-blocked\n";

	memset(&s, 0, sizeof(s));
	bt_parse_show(&s, show);
	CHECK(s.present);
	CHECK(strcmp(s.addr, "5C:C9:D3:00:00:27") == 0);
	CHECK(strcmp(s.alias, "My Laptop") == 0);
	CHECK(s.powered);
	CHECK(!s.discoverable);
	CHECK(s.pairable);
	CHECK(s.discovering);
	CHECK(!s.rfkilled);
	memset(&s, 0, sizeof(s));
	bt_parse_show(&s, blocked);
	CHECK(!s.powered);
	CHECK(s.rfkilled);
}

static void testDevicesAndInfo(void)
{
	/* a scan's events (colored), a device without a name */
	char devices[] = "\x1b[0;93m[CHG]\x1b[0m Controller 5C:C9:D3:00:00:27 Discovering: yes\n"
		"Device AA:00:00:00:00:5C MX Master 3S\n"
		"Device AA:00:00:00:00:98 AirPods Pro de Leandro\n"
		"Device 11:22:33:44:55:66 11-22-33-44-55-66\n"
		"Device 77:22:33:44:55:66 JBL Flip 5\n";
	char airpods[] = "Device AA:00:00:00:00:98 (public)\n"
		"\tName: AirPods Pro\n"
		"\tAlias: AirPods Pro de Leandro\n"
		"\tIcon: audio-headset\n"
		"\tPaired: yes\n"
		"\tBonded: yes\n"
		"\tTrusted: yes\n"
		"\tBlocked: no\n"
		"\tConnected: yes\n"
		"DBG: cs_proxies is empty\n"
		"\tBREDR.Paired: yes\n"
		"\tBREDR.Connected: no\n"
		"\tLE.Connected: no\n"
		"\tBattery Percentage: 0x5a (90)\n";
	char mouse[] = "Device AA:00:00:00:00:5C (random)\n\tName: MX Master 3S\n\tIcon: input-mouse\n"
		"\tPaired: yes\n\tTrusted: yes\n\tConnected: no\n";

	memset(&s, 0, sizeof(s));
	bt_parse_devices(&s, devices);
	CHECK_INT(s.ndev, 4);
	CHECK_INT(s.dev[0].battery, -1);
	bt_parse_info(&s.dev[1], airpods);
	CHECK(s.dev[1].connected);	/* the device's own key, not BREDR's */
	CHECK(s.dev[1].paired && s.dev[1].trusted && !s.dev[1].blocked);
	CHECK_INT(s.dev[1].battery, 90);
	CHECK(strcmp(bt_kind(s.dev[1].icon), "Headset") == 0);
	bt_parse_info(&s.dev[0], mouse);
	CHECK(strcmp(bt_kind(s.dev[0].icon), "Mouse") == 0);
	CHECK(strcmp(bt_kind("something-else"), "Device") == 0);
	{
		/* removed, it connects by itself again: still to be paired, not connected */
		char keyboard[] = "Device AA:00:00:00:00:18 (random)\n\tName: MX MCHNCL M\n\tIcon: input-keyboard\n"
			"\tPaired: no\n\tBonded: no\n\tTrusted: no\n\tConnected: yes\n\tLE.Connected: yes\n";
		BtDevice k;

		memset(&k, 0, sizeof(k));
		bt_parse_info(&k, keyboard);
		CHECK(!k.connected && !k.paired);
	}

	bt_tidy(&s);
	/* the unnamed one gone; connected, paired, then the others by name */
	CHECK_INT(s.ndev, 3);
	CHECK(strcmp(s.dev[0].name, "AirPods Pro de Leandro") == 0);
	CHECK(strcmp(s.dev[1].name, "MX Master 3S") == 0);
	CHECK(strcmp(s.dev[2].name, "JBL Flip 5") == 0);
}

static void testAddrAndEscapes(void)
{
	char text[] = "\x1b[1;39m[bluetooth]\x1b[0m# \001\002ok";

	CHECK(bt_valid_addr("AA:00:00:00:00:5C"));
	CHECK(!bt_valid_addr("AA:00:00:00:00"));
	CHECK(!bt_valid_addr("AA:00:00:00:00:5C; rm"));
	CHECK(!bt_valid_addr("AA-00-00-00-00-5C"));
	cmd_strip_escapes(text);
	CHECK(strcmp(text, "[bluetooth]# ok") == 0);
}

int main(void)
{
	RUN(testShow);
	RUN(testDevicesAndInfo);
	RUN(testAddrAndEscapes);
	return testsDone();
}
