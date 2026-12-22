/*
 * WNetConf.h -- the network as NetworkManager has it, through nmcli
 *
 * What waynetwork's Network Settings show and change: the Wi-Fi radio,
 * the networks in reach, the devices (wired, Wi-Fi), the saved
 * connections and the VPNs (NetworkManager's plugins and WireGuard).
 * nmcli is run without a shell; its terse output (-t: fields split by ':',
 * a ':' or '\' inside a field escaped with '\') is read here, so the tests
 * check it against samples. No library: libnm stays out (D-Bus only tells when to read again).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WNETCONF_H_
#define _WNETCONF_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

#define NET_MAX_DEVICES 16
#define NET_MAX_APS 64
#define NET_MAX_CONNS 96

typedef struct NetDevice {
	char name[32];	/* wlp3s0, enp2s0 */
	char type[24];	/* wifi, ethernet, wireguard, loopback... */
	char state[48];	/* connected, disconnected, unavailable, connecting (getting IP configuration)... */
	char connection[128];	/* the connection on it, "" when none */
} NetDevice;

typedef struct NetAP {
	char ssid[128];
	char bssid[24];
	char security[48];	/* "" open, "WPA2", "WPA1 WPA2", "WPA3", "WPA2 802.1X"... */
	int signal;	/* 0..100 */
	int inUse;	/* the network the device is on */
	int saved;	/* a saved connection has its name */
	char uuid[40];	/* that connection */
} NetAP;

typedef enum { NET_CONN_WIFI, NET_CONN_ETHERNET, NET_CONN_VPN, NET_CONN_OTHER } NetConnKind;

typedef struct NetConn {
	char name[128];
	char uuid[40];
	char type[40];	/* 802-11-wireless, 802-3-ethernet, vpn, wireguard... */
	NetConnKind kind;
	int active;
	char device[32];
} NetConn;

typedef struct NetState {
	int nmRunning;	/* nmcli answered */
	int wifiEnabled;	/* the radio */
	int networking;	/* NetworkManager's networking switch */
	NetDevice dev[NET_MAX_DEVICES];
	int ndev;
	NetAP ap[NET_MAX_APS];
	int nap;
	NetConn conn[NET_MAX_CONNS];
	int nconn;
} NetState;

typedef struct NetDetails {
	char hwaddr[24];
	char speed[24];	/* "1000 Mb/s", "" when unknown */
	char addr4[64], gateway4[48], dns[128], addr6[96];
} NetDetails;

/*
 * Splits a terse line in place: fields[] point into line, unescaped ('\:'
 * a ':', '\\' a '\'). Returns how many there are (at most max; the last
 * one keeps the rest).
 */
int netconf_split(char *line, char **fields, int max);

/* nmcli -t -f WIFI,NETWORKING general (or radio): "enabled:enabled" */
void netconf_parse_general(NetState *s, char *text);
/* nmcli -t -f DEVICE,TYPE,STATE,CONNECTION device */
void netconf_parse_devices(NetState *s, char *text);
/* nmcli -t -f IN-USE,SSID,BSSID,SIGNAL,SECURITY device wifi list: one entry a
 * network (the strongest of its access points), hidden ones left out,
 * strongest first, the one in use on top */
void netconf_parse_wifi(NetState *s, char *text);
/* nmcli -t -f NAME,UUID,TYPE,ACTIVE,DEVICE connection show */
void netconf_parse_connections(NetState *s, char *text);
/* after both: the networks with a saved connection of their name */
void netconf_link_saved(NetState *s);
/* nmcli -t -f GENERAL.HWADDR,CAPABILITIES.SPEED,IP4.ADDRESS,IP4.GATEWAY,IP4.DNS,IP6.ADDRESS
 * device show IFACE (IP4.ADDRESS[1]:..., several of each) */
void netconf_parse_details(NetDetails *d, char *text);

/* "WPA2 802.1X", "WPA3 802.1X": an enterprise network (a user, a certificate) */
int netconf_is_enterprise(const char *security);
/* the first device of a type ("wifi", "ethernet"), NULL when none */
const NetDevice *netconf_device_of_type(const NetState *s, const char *type);
/* nmcli's state, for people: "connected" -> "Connected", "unavailable" -> "Cable unplugged"... */
const char *netconf_state_text(const NetDevice *d);

/*
 * Runs nmcli with args (no shell); its output (stdout, and stderr with
 * want_err) in a new string, NULL when it could not run. *status gets
 * its exit status (127: no nmcli).
 */
char *netconf_run(const char *const *args, int want_err, int *status);
/* reads everything (radio, devices, networks without a new scan, connections) */
void netconf_read(NetState *s);
void netconf_read_details(NetDetails *d, const char *iface);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
