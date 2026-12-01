/*
 * test_netconf.c -- waynetwork's settings: nmcli's terse output read
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WNetConf.h>
#include "../../../libwings/tests/test.h"

#include <string.h>

static NetState s;

static void testSplit(void)
{
	char line[] = "*:My\\:Net:AA\\:BB\\:CC:72:WPA2", back[] = "a\\\\b:c";
	char *f[5];

	CHECK_INT(netconf_split(line, f, 5), 5);
	CHECK(strcmp(f[0], "*") == 0);
	CHECK(strcmp(f[1], "My:Net") == 0);
	CHECK(strcmp(f[2], "AA:BB:CC") == 0);
	CHECK(strcmp(f[3], "72") == 0);
	CHECK(strcmp(f[4], "WPA2") == 0);
	CHECK_INT(netconf_split(back, f, 5), 2);
	CHECK(strcmp(f[0], "a\\b") == 0);
}

static void testGeneralAndDevices(void)
{
	char general[] = "disabled:enabled\n";
	char devices[] = "wlp3s0:wifi:connected:Karina_5G\n"
		"lo:loopback:connected (externally):lo\n"
		"p2p-dev-wlp3s0:wifi-p2p:disconnected:\n"
		"enp2s0:ethernet:unavailable:\n";

	memset(&s, 0, sizeof(s));
	netconf_parse_general(&s, general);
	CHECK(s.nmRunning);
	CHECK(!s.wifiEnabled);
	CHECK(s.networking);
	netconf_parse_devices(&s, devices);
	/* the loopback and the P2P device are left out */
	CHECK_INT(s.ndev, 2);
	CHECK(strcmp(s.dev[0].connection, "Karina_5G") == 0);
	CHECK(strcmp(netconf_device_of_type(&s, "ethernet")->name, "enp2s0") == 0);
	CHECK(strcmp(netconf_state_text(&s.dev[1]), "Cable unplugged") == 0);
	CHECK(strcmp(netconf_state_text(&s.dev[0]), "Connected") == 0);
	CHECK(netconf_device_of_type(&s, "wireguard") == NULL);
}

static void testWifiAndSaved(void)
{
	/* two access points of one network, a hidden one, an open one, an enterprise one */
	char wifi[] = " :Home:00\\:11\\:22\\:33\\:44\\:55:40:WPA2\n"
		"*:Home:00\\:11\\:22\\:33\\:44\\:66:35:WPA2\n"
		" :::90:WPA2\n"
		" :Cafe:00\\:11\\:22\\:33\\:44\\:77:80:--\n"
		" :Office:00\\:11\\:22\\:33\\:44\\:88:60:WPA2 802.1X\n";
	char conns[] = "Home:1111-aaaa:802-11-wireless:yes:wlp3s0\n"
		"Cafe old:2222-bbbb:802-11-wireless:no:\n"
		"Wired connection 1:3333-cccc:802-3-ethernet:no:\n"
		"IMA:4444-dddd:vpn:no:\n"
		"wg0:5555-eeee:wireguard:yes:wg0\n";

	memset(&s, 0, sizeof(s));
	netconf_parse_wifi(&s, wifi);
	CHECK_INT(s.nap, 3);
	/* the one in use first, with its access point (not the stronger one) */
	CHECK(strcmp(s.ap[0].ssid, "Home") == 0);
	CHECK(s.ap[0].inUse);
	CHECK_INT(s.ap[0].signal, 35);
	CHECK(strcmp(s.ap[0].bssid, "00:11:22:33:44:66") == 0);
	/* then by signal */
	CHECK(strcmp(s.ap[1].ssid, "Cafe") == 0);
	CHECK(s.ap[1].security[0] == 0);
	CHECK(netconf_is_enterprise(s.ap[2].security));

	netconf_parse_connections(&s, conns);
	CHECK_INT(s.nconn, 5);
	CHECK_INT(s.conn[0].kind, NET_CONN_WIFI);
	CHECK_INT(s.conn[2].kind, NET_CONN_ETHERNET);
	CHECK_INT(s.conn[3].kind, NET_CONN_VPN);
	CHECK_INT(s.conn[4].kind, NET_CONN_VPN);
	CHECK(s.conn[4].active);
	netconf_link_saved(&s);
	CHECK(s.ap[0].saved);
	CHECK(strcmp(s.ap[0].uuid, "1111-aaaa") == 0);
	CHECK(!s.ap[1].saved);	/* "Cafe old" is another name */
}

static void testDetails(void)
{
	char text[] = "GENERAL.HWADDR:5C:C9:D3:95:5B:26\n"
		"CAPABILITIES.SPEED:1000 Mb/s\n"
		"IP4.ADDRESS[1]:192.168.3.8/24\n"
		"IP4.GATEWAY:192.168.3.1\n"
		"IP4.DNS[1]:192.168.3.1\n"
		"IP4.DNS[2]:1.1.1.1\n"
		"IP6.ADDRESS[1]:fe80::1/64\n"
		"IP6.ADDRESS[2]:2804::2/128\n";
	NetDetails d;

	netconf_parse_details(&d, text);
	CHECK(strcmp(d.hwaddr, "5C:C9:D3:95:5B:26") == 0);
	CHECK(strcmp(d.speed, "1000 Mb/s") == 0);
	CHECK(strcmp(d.addr4, "192.168.3.8/24") == 0);
	CHECK(strcmp(d.gateway4, "192.168.3.1") == 0);
	CHECK(strcmp(d.dns, "192.168.3.1, 1.1.1.1") == 0);
	CHECK(strcmp(d.addr6, "2804::2/128") == 0);	/* the link-local one left out */
}

int main(void)
{
	RUN(testSplit);
	RUN(testGeneralAndDevices);
	RUN(testWifiAndSaved);
	RUN(testDetails);
	return testsDone();
}
