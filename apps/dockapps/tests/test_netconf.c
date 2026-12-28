/*
 * test_netconf.c -- waynetwork's settings: nmcli's terse output read
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCmdRun.h>
#include <WINGs/WNetConf.h>
#include "test.h"

#include <stdlib.h>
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

/* --- wpa_supplicant (FreeBSD): ifconfig -a, netstat -rn, wpa_cli -------------------- */

static char ifconfigA[] =
	"em0: flags=8802<BROADCAST,SIMPLEX,MULTICAST> metric 0 mtu 1500\n"
	"\toptions=4e524bb<RXCSUM,TXCSUM,VLAN_MTU>\n"
	"\tether 00:26:2d:fa:50:db\n"
	"\tmedia: Ethernet autoselect\n"
	"\tstatus: no carrier\n"
	"lo0: flags=1008049<UP,LOOPBACK,RUNNING,MULTICAST,LOWER_UP> metric 0 mtu 16384\n"
	"\tinet 127.0.0.1 netmask 0xff000000\n"
	"\tgroups: lo\n"
	"tap0: flags=8843<UP,BROADCAST,RUNNING,SIMPLEX,MULTICAST> metric 0 mtu 1500\n"
	"\tether 58:9c:fc:00:00:01\n"
	"\tgroups: tap\n"
	"\tmedia: Ethernet autoselect\n"
	"\tstatus: active\n"
	"re0: flags=8843<UP,BROADCAST,RUNNING,SIMPLEX,MULTICAST> metric 0 mtu 1500\n"
	"\tether 00:11:22:33:44:55\n"
	"\tinet 10.0.0.5 netmask 0xffffff00 broadcast 10.0.0.255\n"
	"\tmedia: Ethernet autoselect (1000baseT <full-duplex>)\n"
	"\tstatus: active\n"
	"wlan0: flags=8843<UP,BROADCAST,RUNNING,SIMPLEX,MULTICAST> metric 0 mtu 1500\n"
	"\tether 58:94:6b:09:17:24\n"
	"\tinet 192.168.3.24 netmask 0xffffff00 broadcast 192.168.3.255\n"
	"\tinet6 fe80::5a94:6bff:fe09:1724%wlan0 prefixlen 64 scopeid 0x3\n"
	"\tinet6 2804:13a8:8238:5b00:5a94:6bff:fe09:1724 prefixlen 64 autoconf pltime 3600 vltime 7200\n"
	"\tgroups: wlan\n"
	"\tssid Karina channel 11 (2462 MHz 11g ht/20) bssid d0:b4:5d:a2:6e:34\n"
	"\tparent interface: iwn0\n"
	"\tmedia: IEEE 802.11 Wireless Ethernet MCS mode 11ng\n"
	"\tstatus: associated\n";

static void testWpaDevices(void)
{
	char text[sizeof(ifconfigA)];

	memcpy(text, ifconfigA, sizeof(text));
	memset(&s, 0, sizeof(s));
	netconf_parse_ifconfig(&s, text);
	/* the loopback and the tap left out; the Wi-Fi one is not Ethernet though its media says so */
	CHECK_INT(s.ndev, 3);
	CHECK(strcmp(s.dev[0].name, "em0") == 0 && strcmp(s.dev[0].type, "ethernet") == 0);
	CHECK(strcmp(netconf_state_text(&s.dev[0]), "Cable unplugged") == 0);
	CHECK(strcmp(s.dev[1].state, "connected") == 0);
	CHECK(strcmp(netconf_device_of_type(&s, "wifi")->name, "wlan0") == 0);
	CHECK(s.wifiEnabled);
}

static void testWpaStatus(void)
{
	char text[sizeof(ifconfigA)];
	char status[] = "bssid=d0:b4:5d:a2:6e:34\nfreq=0\nssid=Caf\\xc3\\xa9 \\\"2\\\"\nid=0\nmode=station\n"
		"key_mgmt=WPA2-PSK\nwpa_state=COMPLETED\nip_address=192.168.3.24\n";
	char scanning[] = "wpa_state=SCANNING\n";
	char bssid[24];

	memcpy(text, ifconfigA, sizeof(text));
	memset(&s, 0, sizeof(s));
	netconf_parse_ifconfig(&s, text);
	netconf_parse_wpa_status(&s, "wlan0", status, bssid, sizeof(bssid));
	CHECK_INT(s.ndev, 3);
	CHECK(strcmp(s.dev[2].state, "connected") == 0);
	CHECK(strcmp(s.dev[2].connection, "Caf\xc3\xa9 \"2\"") == 0);
	CHECK(strcmp(bssid, "d0:b4:5d:a2:6e:34") == 0);
	/* looking for a network it knows: not connected, no BSSID in use */
	netconf_parse_wpa_status(&s, "wlan0", scanning, bssid, sizeof(bssid));
	CHECK(strcmp(s.dev[2].state, "disconnected") == 0);
	CHECK(bssid[0] == 0);
	/* a Linux without NetworkManager (and without ifconfig): the device from wpa_supplicant alone */
	memset(&s, 0, sizeof(s));
	netconf_parse_wpa_status(&s, "wlp3s0", scanning, NULL, 0);
	CHECK_INT(s.ndev, 1);
	CHECK(strcmp(s.dev[0].type, "wifi") == 0);
}

static void testWpaScanAndNetworks(void)
{
	char scan[] = "bssid / frequency / signal level / flags / ssid\n"
		"d0:b4:5d:a2:6e:34\t2462\t-58\t[WPA2-PSK-CCMP][WPS][ESS]\tKarina\n"
		"d0:b4:5d:a2:6e:35\t5180\t-40\t[WPA2-PSK-CCMP][ESS]\tKarina\n"
		"aa:bb:cc:00:00:01\t2412\t-70\t[ESS]\tCaf\\xc3\\xa9\n"
		"aa:bb:cc:00:00:02\t2437\t-80\t[WPA2-EAP-CCMP][ESS]\tOffice\n"
		"aa:bb:cc:00:00:03\t2437\t-30\t[WPA2-PSK-CCMP][ESS]\t\n";
	char networks[] = "network id / ssid / bssid / flags\n"
		"0\tKarina\tany\t[CURRENT]\n"
		"1\t\tany\t\n"
		"2\tCaf\\xc3\\xa9\tany\t[TEMP-DISABLED]\n";
	char sec[48];

	memset(&s, 0, sizeof(s));
	netconf_parse_wpa_scan(&s, "d0:b4:5d:a2:6e:34", scan);
	/* one entry a network, the hidden one left out; the one in use first, with its access point */
	CHECK_INT(s.nap, 3);
	CHECK(strcmp(s.ap[0].ssid, "Karina") == 0 && s.ap[0].inUse);
	CHECK(strcmp(s.ap[0].bssid, "d0:b4:5d:a2:6e:34") == 0);
	CHECK_INT(s.ap[0].signal, 84);
	CHECK(strcmp(s.ap[0].security, "WPA2") == 0);
	CHECK(strcmp(s.ap[1].ssid, "Caf\xc3\xa9") == 0 && s.ap[1].security[0] == 0);
	CHECK(netconf_is_enterprise(s.ap[2].security));

	netconf_parse_wpa_networks(&s, "wlan0", networks);
	/* the one never named left out */
	CHECK_INT(s.nconn, 2);
	CHECK(s.conn[0].active && strcmp(s.conn[0].device, "wlan0") == 0);
	CHECK(strcmp(s.conn[1].uuid, "2") == 0 && s.conn[1].failed && !s.conn[1].active);
	netconf_link_saved(&s);
	CHECK(s.ap[0].saved && strcmp(s.ap[0].uuid, "0") == 0);
	CHECK(s.ap[1].saved && strcmp(s.ap[1].uuid, "2") == 0);
	CHECK(!s.ap[2].saved);

	netconf_wpa_security(sec, sizeof(sec), "[WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][ESS]");
	CHECK(strcmp(sec, "WPA1 WPA2") == 0);
	netconf_wpa_security(sec, sizeof(sec), "[WPA2-SAE-CCMP][ESS]");
	CHECK(strcmp(sec, "WPA3") == 0);
	netconf_wpa_security(sec, sizeof(sec), "[WPA2-PSK+SAE-CCMP][ESS]");
	CHECK(strcmp(sec, "WPA2 WPA3") == 0);
	netconf_wpa_security(sec, sizeof(sec), "[WEP][ESS]");
	CHECK(strcmp(sec, "WEP") == 0);
	CHECK_INT(netconf_wpa_signal(-100), 0);
	CHECK_INT(netconf_wpa_signal(-20), 100);
	CHECK_INT(netconf_wpa_signal(70), 70);
}

static void testWpaDetails(void)
{
	char text[sizeof(ifconfigA)];
	char netstat[] = "Routing tables\n\nInternet:\n"
		"Destination        Gateway            Flags         Netif Expire\n"
		"default            192.168.3.1        UGS           wlan0\n"
		"127.0.0.1          link#2             UH              lo0\n";
	char resolv[] = "# local_unbound\nnameserver 127.0.0.1\n# nameserver 192.168.3.1\nnameserver ::1\n";
	NetDetails d;

	memcpy(text, ifconfigA, sizeof(text));
	netconf_parse_ifconfig_details(&d, "wlan0", text);
	CHECK(strcmp(d.hwaddr, "58:94:6b:09:17:24") == 0);
	CHECK(strcmp(d.addr4, "192.168.3.24/24") == 0);
	CHECK(strcmp(d.addr6, "2804:13a8:8238:5b00:5a94:6bff:fe09:1724/64") == 0);	/* not the link-local one */
	CHECK(d.speed[0] == 0);
	netconf_parse_gateway(&d, "wlan0", netstat);
	CHECK(strcmp(d.gateway4, "192.168.3.1") == 0);
	netconf_parse_resolv(&d, resolv);
	CHECK(strcmp(d.dns, "127.0.0.1, ::1") == 0);

	memcpy(text, ifconfigA, sizeof(text));
	netconf_parse_ifconfig_details(&d, "re0", text);
	CHECK(strcmp(d.speed, "1000 Mb/s") == 0);
	CHECK(strcmp(d.addr4, "10.0.0.5/24") == 0);
	/* the default route goes elsewhere: no gateway of its own */
	{
		char again[sizeof(netstat)];

		memcpy(again, netstat, sizeof(again));
		netconf_parse_gateway(&d, "re0", again);
		CHECK(d.gateway4[0] == 0);
	}
}

static void testIfconfigScan(void)
{
	/* wpa_supplicant's own list holds the network it is on (its scans stuck busy); the kernel saw more */
	char scan[] = "bssid / frequency / signal level / flags / ssid\n"
		"d0:b4:5d:a2:6e:34\t2462\t-58\t[WPA2-EAP-CCMP][ESS]\tKarina\n";
	char list[] = "SSID/MESH ID                      BSSID              CHAN RATE    S:N     INT CAPS\n"
		"PERIQUITO_2.4                     48:4b:d4:a5:27:a8    1   54M  -81:-95   100 EP   RSN BSSLOAD HTCAP WPS WME\n"
		"DIRECT-BC-HP DeskJet 2900 series  f0:4e:a4:e0:b9:bd    6   54M  -76:-95   100 EPS  RSN HTCAP WPA WME WPS\n"
		"Karina                            d0:b4:5d:a2:6e:34   11   54M  -59:-95   100 EPS  RSN HTCAP WME\n"
		"#CLARO-WIFI                       02:3a:ef:5e:c1:01    9   54M  -68:-95   100 ES   HTCAP WME\n"
		"Old                               02:3a:ef:5e:c1:09    9   54M  -68:-95   100 EP   HTCAP\n"
		"0x5961735f5                       78:e9:cf:a9:c9:4f    1   54M  -83:-95   100 EP   RSN HTCAP\n"
		"                                  fa:95:22:cc:fa:5b   11   54M  -74:-95   100 EPS  RSN\n";
	int i;

	memset(&s, 0, sizeof(s));
	netconf_parse_wpa_scan(&s, "d0:b4:5d:a2:6e:34", scan);
	netconf_parse_ifconfig_scan(&s, "d0:b4:5d:a2:6e:34", list);
	/* the hidden one and the one shown in hex, cut short, left out; Karina once */
	CHECK_INT(s.nap, 5);
	CHECK(strcmp(s.ap[0].ssid, "Karina") == 0 && s.ap[0].inUse);
	/* wpa_supplicant's kind of key kept: it says 802.1X, the kernel's list does not */
	CHECK(netconf_is_enterprise(s.ap[0].security));
	for (i = 0; i < s.nap; i++) {
		if (strcmp(s.ap[i].ssid, "DIRECT-BC-HP DeskJet 2900 series") == 0)
			CHECK(strcmp(s.ap[i].security, "WPA1 WPA2") == 0 && s.ap[i].signal == 48);
		else if (strcmp(s.ap[i].ssid, "#CLARO-WIFI") == 0)
			CHECK(s.ap[i].security[0] == 0);
		else if (strcmp(s.ap[i].ssid, "Old") == 0)
			CHECK(strcmp(s.ap[i].security, "WEP") == 0);
		else
			CHECK(strcmp(s.ap[i].ssid, "Karina") == 0 || strcmp(s.ap[i].ssid, "PERIQUITO_2.4") == 0);
	}
}

static void testWpaWorks(void)
{
	char stuck[] = "scan@wlan0:0:1:63.351816\n", fresh[] = "scan@wlan0:0:1:2.5\nconnect@wlan0:2462:1:40.2\n", none[] = "";

	CHECK(netconf_parse_wpa_works(stuck));
	CHECK(!netconf_parse_wpa_works(fresh));	/* a scan of seconds; a connection is no scan */
	CHECK(!netconf_parse_wpa_works(none));
}

static void testProfile(void)
{
	char text[] = "connection.autoconnect:yes\nipv4.method:manual\nipv4.addresses:192.168.0.10/24, 10.0.0.2/8\n"
		"ipv4.gateway:192.168.0.1\nipv4.dns:1.1.1.1,8.8.8.8\n802-11-wireless-security.key-mgmt:wpa-psk\n";
	NetProfile was, now;
	const char *args[NET_PROFILE_ARGS];

	netconf_parse_profile(&was, text);
	CHECK(was.autoconnect);
	CHECK(strcmp(was.method, "manual") == 0);
	CHECK(strcmp(was.address, "192.168.0.10/24, 10.0.0.2/8") == 0);
	CHECK(strcmp(was.gateway, "192.168.0.1") == 0);
	CHECK(strcmp(was.dns, "1.1.1.1, 8.8.8.8") == 0);
	CHECK(strcmp(was.keyMgmt, "wpa-psk") == 0);

	now = was;
	CHECK_INT(netconf_profile_args(args, "u", &was, &now), 0);
	now.autoconnect = 0;	/* only that */
	CHECK_INT(netconf_profile_args(args, "u", &was, &now), 6);
	CHECK(strcmp(args[3], "u") == 0);
	CHECK(strcmp(args[4], "connection.autoconnect") == 0 && strcmp(args[5], "no") == 0);
	CHECK(args[6] == NULL);
	/* automatic: the fixed addresses go, the name servers of the network come back */
	strcpy(now.method, "auto");
	now.dns[0] = 0;
	CHECK_INT(netconf_profile_args(args, "u", &was, &now), 16);
	CHECK(strcmp(args[8], "ipv4.addresses") == 0 && args[9][0] == 0);
	CHECK(strcmp(args[10], "ipv4.gateway") == 0 && args[11][0] == 0);
	CHECK(strcmp(args[14], "ipv4.ignore-auto-dns") == 0 && strcmp(args[15], "no") == 0);
	/* automatic with an address of its own beside: left alone */
	strcpy(was.method, "auto");
	now = was;
	now.address[0] = 0;
	CHECK_INT(netconf_profile_args(args, "u", &was, &now), 0);
}

static void testIpv4List(void)
{
	char out[64];

	CHECK_INT(netconf_ipv4_list(out, sizeof(out), " 1.1.1.1  8.8.8.8,9.9.9.9 ", 0), 3);
	CHECK(strcmp(out, "1.1.1.1, 8.8.8.8, 9.9.9.9") == 0);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "", 0), 0);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "192.168.0.10/24", 1), 1);
	CHECK(strcmp(out, "192.168.0.10/24") == 0);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "192.168.0.10", 1), -1);	/* no mask */
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "192.168.0.10/33", 1), -1);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "192.168.0.10/", 1), -1);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "192.168.0.300", 0), -1);
	CHECK_INT(netconf_ipv4_list(out, sizeof(out), "1.1.1.1/8", 0), -1);
	CHECK_INT(netconf_ipv4_list(out, 12, "1.1.1.1 8.8.8.8", 0), -1);	/* no room */
}

static void testPassword(void)
{
	CHECK(netconf_password_problem("wpa-psk", "12345678") == NULL);
	CHECK(netconf_password_problem("wpa-psk", "1234567") != NULL);
	CHECK(netconf_password_problem("wpa-psk", "a, b;c:d#\\\"") == NULL);
	CHECK(netconf_password_problem("sae", "abc") == NULL);
	CHECK(netconf_password_problem("sae", "") != NULL);
	/* another command for nmcli, and what it would not keep as typed */
	CHECK(netconf_password_problem("wpa-psk", "12345678\nremove connection") != NULL);
	CHECK(netconf_password_problem("wpa-psk", "1234\t5678") != NULL);
	CHECK(netconf_password_problem("wpa-psk", " 12345678") != NULL);
	CHECK(netconf_password_problem("wpa-psk", "12345678 ") != NULL);
}

static void testRunInput(void)
{
	static char big[5000];
	int status = -1;
	char *out = cmd_run_input("cat", NULL, "a\nb", 0, &status);

	CHECK_INT(status, 0);
	CHECK(out && strcmp(out, "a\nb") == 0);
	free(out);
	out = cmd_run_input("waymaker-no-such-program", NULL, "x", 0, &status);	/* no SIGPIPE */
	CHECK_INT(status, 127);
	free(out);
	memset(big, 'x', sizeof(big) - 1);
	CHECK(cmd_run_input("cat", NULL, big, 0, &status) == NULL);
}

int main(void)
{
	RUN(testProfile);
	RUN(testIpv4List);
	RUN(testPassword);
	RUN(testRunInput);
	RUN(testSplit);
	RUN(testGeneralAndDevices);
	RUN(testWifiAndSaved);
	RUN(testDetails);
	RUN(testWpaDevices);
	RUN(testWpaStatus);
	RUN(testWpaScanAndNetworks);
	RUN(testWpaDetails);
	RUN(testIfconfigScan);
	RUN(testWpaWorks);
	return testsDone();
}
