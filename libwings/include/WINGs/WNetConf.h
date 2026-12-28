/*
 * WNetConf.h -- the network as NetworkManager has it, through nmcli, or
 * wpa_supplicant without it (the BSDs)
 *
 * What waynetwork's Network Settings show and change: the Wi-Fi radio,
 * the networks in reach, the devices (wired, Wi-Fi), the saved
 * connections and the VPNs (NetworkManager's plugins and WireGuard).
 * nmcli is run without a shell; its terse output (-t: fields split by ':',
 * a ':' or '\' inside a field escaped with '\') is read here, so the tests
 * check it against samples. No library: libnm stays out (D-Bus only tells when to read again).
 *
 * Without NetworkManager (FreeBSD, OpenBSD, NetBSD; Linux without it):
 * wpa_supplicant's Wi-Fi through wpa_cli, on its control socket (its group
 * may use it, no root), the interfaces and addresses from ifconfig -a and
 * the default route from netstat -rn. There a saved network is one of
 * wpa_supplicant's (its uuid the network's id), and the wired devices,
 * the radio and the VPNs are the system's (rc.conf) to change.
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
	int failed;	/* wpa_supplicant gave up on it for now (TEMP-DISABLED: a wrong password) */
} NetConn;

typedef enum {
	NET_BACKEND_NONE,	/* nothing answered */
	NET_BACKEND_NM,	/* NetworkManager, nmcli */
	NET_BACKEND_WPA	/* wpa_supplicant, wpa_cli */
} NetBackend;

typedef struct NetState {
	NetBackend backend;
	int nmRunning;	/* nmcli answered */
	int scanStuck;	/* wpa_supplicant's scan never ended (FreeBSD's drivers): no other network to join until it restarts */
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
 * A saved connection's settings, those Edit changes: it connects by itself,
 * its IPv4 addresses. The lists are ", " between.
 */
typedef struct NetProfile {
	int autoconnect;
	char method[24];	/* ipv4.method: auto, manual; disabled, shared, link-local */
	char address[256];	/* 192.168.0.10/24 */
	char gateway[48];
	char dns[256];
	char keyMgmt[24];	/* the Wi-Fi key: "wpa-psk", "sae" (a password); "wpa-eap"...; "" open, wired */
} NetProfile;

/* nmcli -t -e no -f connection.autoconnect,ipv4... connection show uuid UUID */
void netconf_parse_profile(NetProfile *p, char *text);
/* 1 when NetworkManager told them */
int netconf_read_profile(NetProfile *p, const char *uuid);
/*
 * A list of IPv4 addresses as typed (commas or spaces between) into out,
 * ", " between; with_prefix: each with its mask ("/24"). How many there
 * are, -1 when one of them is not an address (or has no mask).
 */
int netconf_ipv4_list(char *out, size_t size, const char *text, int with_prefix);
/*
 * The nmcli arguments that make was into now, only what changed (nothing
 * else of the connection is touched); they point into now and uuid. How
 * many, 0 when nothing changed. NET_PROFILE_ARGS is room for all.
 */
#define NET_PROFILE_ARGS 20
int netconf_profile_args(const char **args, const char *uuid, const NetProfile *was, const NetProfile *now);
/* a password NetworkManager can take for that kind of key: NULL, or why not */
const char *netconf_password_problem(const char *keyMgmt, const char *password);
/* the password of a saved Wi-Fi network, given to nmcli on its standard input (its arguments
 * are for everyone to read). 0 when NetworkManager did not keep it */
int netconf_set_wifi_password(const char *uuid, const char *password);

/*
 * Runs nmcli with args (no shell); its output (stdout, and stderr with
 * want_err) in a new string, NULL when it could not run. *status gets
 * its exit status (127: no nmcli).
 */
char *netconf_run(const char *const *args, int want_err, int *status);
/* reads everything (radio, devices, networks without a new scan, connections): from
 * NetworkManager, else from wpa_supplicant (s->backend says which) */
void netconf_read(NetState *s);
void netconf_read_details(NetDetails *d, const char *iface);

/* --- wpa_supplicant ------------------------------------------------------- */

/* ifconfig -a: the Ethernet and Wi-Fi interfaces, up or not, the cable in or not */
void netconf_parse_ifconfig(NetState *s, char *text);
/* the block of iface in ifconfig -a: its addresses, its hardware address, its speed */
void netconf_parse_ifconfig_details(NetDetails *d, const char *iface, char *text);
/* netstat -rn -f inet: the gateway of the default route, when it goes through iface */
void netconf_parse_gateway(NetDetails *d, const char *iface, char *text);
/* resolv.conf: its name servers */
void netconf_parse_resolv(NetDetails *d, char *text);
/* wpa_cli status of iface: its state and the network it is on, in that device (added when missing);
 * the BSSID it is on back in bssid */
void netconf_parse_wpa_status(NetState *s, const char *iface, char *text, char *bssid, size_t size);
/* wpa_cli scan_results: as netconf_parse_wifi, the one of the BSSID in use on top */
void netconf_parse_wpa_scan(NetState *s, const char *bssidInUse, char *text);
/* ifconfig IFACE list scan (FreeBSD, DragonFly): the networks the kernel saw, added to those
 * there are (netconf_parse_wpa_scan first: its kind of key says more), the one of the BSSID in use on top */
void netconf_parse_ifconfig_scan(NetState *s, const char *bssidInUse, char *text);
/* wpa_cli list_networks: the saved networks (one without a name left out) */
void netconf_parse_wpa_networks(NetState *s, const char *iface, char *text);
/* wpa_cli radio_work show: 1 when a scan has gone on longer than any ends (stuck) */
int netconf_parse_wpa_works(char *text);
/* the text of wpa_supplicant's escapes (\xNN, \\, \"...), in place */
void netconf_wpa_unescape(char *text);
/* a signal in dBm (-58) as 0..100; a value above 0 is taken as a percent already */
int netconf_wpa_signal(int level);
/* "[WPA2-PSK-CCMP][WPS][ESS]" -> "WPA2", "[WPA-EAP-TKIP]" -> "WPA1 802.1X", "" open */
void netconf_wpa_security(char *out, size_t size, const char *flags);

/* the interface wpa_supplicant runs on (its control socket), 0 when none */
int netconf_wpa_iface(char *iface, size_t size);
/* runs wpa_cli on iface (no shell); its answer in a new string, NULL when it could not
 * run; *status 0 only when it ran and did not answer FAIL */
char *netconf_wpa_run(const char *iface, const char *const *args, int *status);
/*
 * Connects to a network: the saved one id (its password changed when one is
 * given), else a new one of ssid (security as netconf_wpa_security tells it,
 * "" open; hidden: looked for by its name), saved in wpa_supplicant's file
 * when it lets (update_config=1). The id of the network back in id. 0 and
 * why when it did not work; 1 when wpa_supplicant goes on with it (whether
 * it got there it tells later); 2 the same, but not saved.
 */
int netconf_wpa_connect(const char *iface, char *id, size_t idSize, const char *ssid, const char *security,
			const char *password, int hidden, char *why, size_t whySize);
/* forgets the saved network id, and saves that */
int netconf_wpa_forget(const char *iface, const char *id, char *why, size_t whySize);
/* one command without arguments ("disconnect", "scan"): 0 and why when it did not work */
int netconf_wpa_command(const char *iface, const char *command, char *why, size_t whySize);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
