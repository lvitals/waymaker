/*
 * netconf.c -- the network as NetworkManager has it, through nmcli, or
 * wpa_supplicant without it (wpa_cli, ifconfig, netstat: the BSDs)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WNetConf.h"
#include <WINGs/WCmdRun.h>
#include <WINGs/WUtil.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void copy(char *dst, size_t size, const char *src)
{
	size_t n = src ? strlen(src) : 0;

	if (n >= size)
		n = size - 1;
	if (n)
		memcpy(dst, src, n);
	dst[n] = 0;
}

int netconf_split(char *line, char **fields, int max)
{
	char *r = line, *w = line;
	int n = 0;

	if (max <= 0)
		return 0;
	fields[n++] = w;
	for (; *r; r++) {
		if (*r == '\\' && (r[1] == ':' || r[1] == '\\')) {
			*w++ = *++r;
			continue;
		}
		if (*r == ':' && n < max) {
			*w++ = 0;
			fields[n++] = w;
			continue;
		}
		*w++ = *r;
	}
	*w = 0;
	return n;
}

/* the next line of text (cut in place), NULL at the end */
static char *next_line(char **text)
{
	char *line = *text, *nl;

	if (line == NULL || *line == 0)
		return NULL;
	nl = strchr(line, '\n');
	if (nl) {
		*nl = 0;
		*text = nl + 1;
	} else {
		*text = line + strlen(line);
	}
	return line;
}

void netconf_parse_general(NetState *s, char *text)
{
	char *line = next_line(&text), *f[2];

	if (line == NULL)
		return;
	if (netconf_split(line, f, 2) == 2) {
		s->wifiEnabled = strcmp(f[0], "enabled") == 0;
		s->networking = strcmp(f[1], "enabled") == 0;
		s->nmRunning = 1;
	}
}

void netconf_parse_devices(NetState *s, char *text)
{
	char *line, *f[4];

	s->ndev = 0;
	while ((line = next_line(&text)) != NULL && s->ndev < NET_MAX_DEVICES) {
		NetDevice *d = &s->dev[s->ndev];

		if (netconf_split(line, f, 4) != 4)
			continue;
		/* the Wi-Fi P2P device and the loopback are no place to connect */
		if (strcmp(f[1], "loopback") == 0 || strcmp(f[1], "wifi-p2p") == 0)
			continue;
		copy(d->name, sizeof(d->name), f[0]);
		copy(d->type, sizeof(d->type), f[1]);
		copy(d->state, sizeof(d->state), f[2]);
		copy(d->connection, sizeof(d->connection), f[3]);
		s->ndev++;
	}
}

static int ap_order(const void *a, const void *b)
{
	const NetAP *x = a, *y = b;

	if (x->inUse != y->inUse)
		return y->inUse - x->inUse;
	if (x->signal != y->signal)
		return y->signal - x->signal;
	return strcmp(x->ssid, y->ssid);
}

void netconf_parse_wifi(NetState *s, char *text)
{
	char *line, *f[5];
	int i;

	s->nap = 0;
	while ((line = next_line(&text)) != NULL) {
		NetAP *ap = NULL;
		int signal, inUse;

		if (netconf_split(line, f, 5) != 5 || f[1][0] == 0)
			continue;	/* a hidden network has no name to show */
		signal = atoi(f[3]);
		inUse = f[0][0] == '*';
		/* one entry a network: its strongest access point, in use if one is */
		for (i = 0; i < s->nap; i++)
			if (strcmp(s->ap[i].ssid, f[1]) == 0) {
				ap = &s->ap[i];
				break;
			}
		if (ap == NULL) {
			if (s->nap >= NET_MAX_APS)
				continue;
			ap = &s->ap[s->nap++];
			memset(ap, 0, sizeof(*ap));
			copy(ap->ssid, sizeof(ap->ssid), f[1]);
			ap->signal = -1;
		}
		if (inUse || (!ap->inUse && signal > ap->signal)) {
			copy(ap->bssid, sizeof(ap->bssid), f[2]);
			copy(ap->security, sizeof(ap->security), strcmp(f[4], "--") == 0 ? "" : f[4]);
			ap->signal = signal;
		}
		ap->inUse |= inUse;
	}
	qsort(s->ap, (size_t)s->nap, sizeof(s->ap[0]), ap_order);
}

static NetConnKind kind_of(const char *type)
{
	if (strcmp(type, "802-11-wireless") == 0 || strcmp(type, "wifi") == 0)
		return NET_CONN_WIFI;
	if (strcmp(type, "802-3-ethernet") == 0 || strcmp(type, "ethernet") == 0)
		return NET_CONN_ETHERNET;
	if (strcmp(type, "vpn") == 0 || strcmp(type, "wireguard") == 0)
		return NET_CONN_VPN;
	return NET_CONN_OTHER;
}

void netconf_parse_connections(NetState *s, char *text)
{
	char *line, *f[5];

	s->nconn = 0;
	while ((line = next_line(&text)) != NULL && s->nconn < NET_MAX_CONNS) {
		NetConn *c = &s->conn[s->nconn];

		if (netconf_split(line, f, 5) != 5)
			continue;
		copy(c->name, sizeof(c->name), f[0]);
		copy(c->uuid, sizeof(c->uuid), f[1]);
		copy(c->type, sizeof(c->type), f[2]);
		c->kind = kind_of(f[2]);
		c->active = strcmp(f[3], "yes") == 0;
		copy(c->device, sizeof(c->device), f[4]);
		s->nconn++;
	}
}

void netconf_link_saved(NetState *s)
{
	int i, j;

	for (i = 0; i < s->nap; i++) {
		NetAP *ap = &s->ap[i];

		ap->saved = 0;
		ap->uuid[0] = 0;
		/* the active one first: several may share the name */
		for (j = 0; j < s->nconn; j++) {
			const NetConn *c = &s->conn[j];

			if (c->kind != NET_CONN_WIFI || strcmp(c->name, ap->ssid) != 0)
				continue;
			if (!ap->saved || c->active) {
				ap->saved = 1;
				copy(ap->uuid, sizeof(ap->uuid), c->uuid);
			}
		}
	}
}

/* adds value to a list in out, ", " between */
static void append(char *out, size_t size, const char *value)
{
	size_t n = strlen(out);

	if (*value == 0 || n + 1 >= size)
		return;
	snprintf(out + n, size - n, "%s%s", n ? ", " : "", value);
}

void netconf_parse_details(NetDetails *d, char *text)
{
	char *line;

	memset(d, 0, sizeof(*d));
	while ((line = next_line(&text)) != NULL) {
		/* "FIELD[n]:value": the values are not escaped here */
		char *value = strchr(line, ':');

		if (value == NULL)
			continue;
		*value++ = 0;
		if (strcmp(value, "--") == 0 || strcmp(value, "unknown") == 0)
			continue;
		if (strcmp(line, "GENERAL.HWADDR") == 0)
			copy(d->hwaddr, sizeof(d->hwaddr), value);
		else if (strcmp(line, "CAPABILITIES.SPEED") == 0)
			copy(d->speed, sizeof(d->speed), value);
		else if (strncmp(line, "IP4.ADDRESS", 11) == 0)
			append(d->addr4, sizeof(d->addr4), value);
		else if (strcmp(line, "IP4.GATEWAY") == 0)
			copy(d->gateway4, sizeof(d->gateway4), value);
		else if (strncmp(line, "IP4.DNS", 7) == 0)
			append(d->dns, sizeof(d->dns), value);
		else if (strncmp(line, "IP6.ADDRESS", 11) == 0 && strncmp(value, "fe80:", 5) != 0 && d->addr6[0] == 0)
			copy(d->addr6, sizeof(d->addr6), value);	/* the first global one */
	}
}

void netconf_parse_profile(NetProfile *p, char *text)
{
	char *line;

	memset(p, 0, sizeof(*p));
	while ((line = next_line(&text)) != NULL) {
		char *value = strchr(line, ':');

		if (value == NULL)
			continue;
		*value++ = 0;
		if (strcmp(value, "--") == 0)
			continue;
		if (strcmp(line, "connection.autoconnect") == 0)
			p->autoconnect = strcmp(value, "yes") == 0;
		else if (strcmp(line, "ipv4.method") == 0)
			copy(p->method, sizeof(p->method), value);
		else if (strcmp(line, "ipv4.addresses") == 0 || strcmp(line, "ipv4.dns") == 0) {
			char *out = line[5] == 'a' ? p->address : p->dns;
			size_t size = line[5] == 'a' ? sizeof(p->address) : sizeof(p->dns);
			char *item;

			for (item = strtok(value, ", "); item; item = strtok(NULL, ", "))
				append(out, size, item);
		} else if (strcmp(line, "ipv4.gateway") == 0)
			copy(p->gateway, sizeof(p->gateway), value);
		else if (strcmp(line, "802-11-wireless-security.key-mgmt") == 0)
			copy(p->keyMgmt, sizeof(p->keyMgmt), value);
	}
}

int netconf_ipv4_list(char *out, size_t size, const char *text, int with_prefix)
{
	const char *p = text ? text : "";
	int n = 0;

	*out = 0;
	for (;;) {
		char item[32], *mask;
		struct in_addr a;
		size_t len;

		p += strspn(p, ", ;\t");
		if (*p == 0)
			return n;
		len = strcspn(p, ", ;\t");
		if (len >= sizeof(item) || strlen(out) + len + 3 > size)
			return -1;
		memcpy(item, p, len);
		item[len] = 0;
		p += len;
		mask = strchr(item, '/');
		if ((mask != NULL) != (with_prefix != 0))
			return -1;
		if (mask) {
			*mask++ = 0;
			if (strlen(mask) < 1 || strlen(mask) > 2 || strspn(mask, "0123456789") != strlen(mask) ||
			    atoi(mask) < 1 || atoi(mask) > 32)
				return -1;
		}
		if (inet_pton(AF_INET, item, &a) != 1)
			return -1;
		if (mask)
			mask[-1] = '/';
		append(out, size, item);
		n++;
	}
}

int netconf_profile_args(const char **args, const char *uuid, const NetProfile *was, const NetProfile *now)
{
	int n = 0, manual = strcmp(now->method, "manual") == 0, methodChanged = strcmp(was->method, now->method) != 0;
	const char *address = was->address, *gateway = was->gateway;

	/* another kind of addresses: the fixed ones go; one that stays keeps what it has */
	if (manual) {
		address = now->address;
		gateway = now->gateway;
	} else if (methodChanged) {
		address = gateway = "";
	}
	args[n++] = "connection";
	args[n++] = "modify";
	args[n++] = "uuid";
	args[n++] = uuid;
	if (was->autoconnect != now->autoconnect) {
		args[n++] = "connection.autoconnect";
		args[n++] = now->autoconnect ? "yes" : "no";
	}
	if (methodChanged) {
		args[n++] = "ipv4.method";
		args[n++] = now->method;
	}
	if (strcmp(was->address, address) != 0) {
		args[n++] = "ipv4.addresses";
		args[n++] = address;
	}
	if (strcmp(was->gateway, gateway) != 0) {
		args[n++] = "ipv4.gateway";
		args[n++] = gateway;
	}
	if (strcmp(was->dns, now->dns) != 0) {
		args[n++] = "ipv4.dns";
		args[n++] = now->dns;
		/* those typed are used, not the router's beside them */
		args[n++] = "ipv4.ignore-auto-dns";
		args[n++] = now->dns[0] ? "yes" : "no";
	}
	args[n] = NULL;
	return n > 4 ? n : 0;
}

const char *netconf_password_problem(const char *keyMgmt, const char *password)
{
	size_t n = strlen(password), i;

	/* nmcli's editor reads a line and takes the spaces around it off: a control character
	 * would be another command, a space at an end lost */
	for (i = 0; i < n; i++)
		if ((unsigned char)password[i] < 32 || password[i] == 127)
			return N_("The password has a character that cannot be used.");
	if (n && (password[0] == ' ' || password[n - 1] == ' '))
		return N_("The password cannot begin or end with a space here.");
	if (strcmp(keyMgmt, "sae") == 0)	/* WPA3 takes any length */
		return n >= 1 && n <= 128 ? NULL : N_("The password is too long.");
	if (n == 64 && strspn(password, "0123456789abcdefABCDEF") == 64)
		return NULL;	/* the key itself */
	return n >= 8 && n <= 63 ? NULL : N_("The password has 8 to 63 characters.");
}

int netconf_is_enterprise(const char *security)
{
	return security && strstr(security, "802.1X") != NULL;
}

const NetDevice *netconf_device_of_type(const NetState *s, const char *type)
{
	int i;

	for (i = 0; i < s->ndev; i++)
		if (strcmp(s->dev[i].type, type) == 0)
			return &s->dev[i];
	return NULL;
}

const char *netconf_state_text(const NetDevice *d)
{
	static const struct {
		const char *state, *text;
	} names[] = {
		{ "connected", N_("Connected") },
		{ "disconnected", N_("Disconnected") },
		{ "unavailable", N_("Unavailable") },
		{ "unmanaged", N_("Not managed by NetworkManager") },
		{ "deactivating", N_("Disconnecting") },
		{ "connecting", N_("Connecting") },
		{ "connected (externally)", N_("Connected (externally)") },
		{ "connected (site only)", N_("Connected (no Internet)") },
		{ "connected (local only)", N_("Connected (local only)") },
	};
	size_t i;

	if (d == NULL)
		return "";
	if (strcmp(d->type, "ethernet") == 0 && strcmp(d->state, "unavailable") == 0)
		return N_("Cable unplugged");
	if (strncmp(d->state, "connecting", 10) == 0)
		return N_("Connecting");
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (strcmp(d->state, names[i].state) == 0)
			return names[i].text;
	return d->state;
}

/* --- nmcli --------------------------------------------------------------- */

char *netconf_run(const char *const *args, int want_err, int *status)
{
	return cmd_run("nmcli", args, want_err, status);
}

static int wpa_read(NetState *s);
static void wpa_read_details(NetDetails *d, const char *iface);
/* the one that answered last: the details asked of it */
static NetBackend lastBackend;

int netconf_read_profile(NetProfile *p, const char *uuid)
{
	const char *args[] = { "-t", "-e", "no", "-f", "connection.autoconnect,ipv4.method,ipv4.addresses,ipv4.gateway,"
			       "ipv4.dns,802-11-wireless-security.key-mgmt", "connection", "show", "uuid", uuid, NULL };
	int status;
	char *out = netconf_run(args, 0, &status);
	int ok = out && status == 0;

	memset(p, 0, sizeof(*p));
	if (ok)
		netconf_parse_profile(p, out);
	free(out);
	return ok && p->method[0];
}

int netconf_set_wifi_password(const char *uuid, const char *password)
{
	const char *args[] = { "connection", "edit", "uuid", uuid, NULL };
	char input[512], *out;
	int status, n, ok;

	/* the caller's netconf_password_problem says more; a line of its own never */
	if (strpbrk(password, "\r\n"))
		return 0;
	/* flags 0: kept by NetworkManager, as the networks nmcli connects to */
	n = snprintf(input, sizeof(input), "set 802-11-wireless-security.psk-flags 0\n"
		     "set 802-11-wireless-security.psk %s\nsave persistent\nquit\n", password);
	if (n < 0 || (size_t)n >= sizeof(input))
		return 0;
	out = cmd_run_input("nmcli", args, input, 1, &status);
	memset(input, 0, sizeof(input));
	/* it ends with 0 even when it could not save; its output repeats what it read, the
	 * password too: looked at, never shown */
	ok = out && status == 0 && strstr(out, "successfully updated") != NULL;
	if (out)
		memset(out, 0, strlen(out));
	free(out);
	return ok;
}

/* runs it and hands its output to parse, when it worked */
static int read_with(NetState *s, const char *const *args, void (*parse)(NetState *, char *))
{
	int status;
	char *out = netconf_run(args, 0, &status);

	if (out && status == 0)
		parse(s, out);
	free(out);
	return out && status == 0;
}

void netconf_read(NetState *s)
{
	static const char *const general[] = { "-t", "-f", "WIFI,NETWORKING", "general", NULL };
	static const char *const devices[] = { "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", NULL };
	/* the list NetworkManager has: no scan here (that takes seconds), the Rescan button asks one */
	static const char *const wifi[] = { "-t", "-f", "IN-USE,SSID,BSSID,SIGNAL,SECURITY", "device", "wifi",
					    "list", "--rescan", "no", NULL };
	static const char *const conns[] = { "-t", "-f", "NAME,UUID,TYPE,ACTIVE,DEVICE", "connection", "show",
					     NULL };

	memset(s, 0, sizeof(*s));
	if (!read_with(s, general, netconf_parse_general)) {
		/* no NetworkManager: wpa_supplicant (the BSDs, a Linux without it) */
		memset(s, 0, sizeof(*s));
		wpa_read(s);
		lastBackend = s->backend;
		return;
	}
	s->backend = lastBackend = NET_BACKEND_NM;
	read_with(s, devices, netconf_parse_devices);
	if (s->wifiEnabled && netconf_device_of_type(s, "wifi"))
		read_with(s, wifi, netconf_parse_wifi);
	read_with(s, conns, netconf_parse_connections);
	netconf_link_saved(s);
}

void netconf_read_details(NetDetails *d, const char *iface)
{
	const char *args[] = { "-t", "-f", "GENERAL.HWADDR,CAPABILITIES.SPEED,IP4.ADDRESS,IP4.GATEWAY,IP4.DNS,IP6.ADDRESS",
			       "device", "show", iface, NULL };
	int status;
	char *out;

	if (lastBackend == NET_BACKEND_WPA) {
		wpa_read_details(d, iface);
		return;
	}
	out = netconf_run(args, 0, &status);
	memset(d, 0, sizeof(*d));
	if (out && status == 0)
		netconf_parse_details(d, out);
	free(out);
}

/* --- wpa_supplicant, ifconfig, netstat ---------------------------------------- */

/* the device of a name, added (of type) when missing; NULL when there is no room */
static NetDevice *device_named(NetState *s, const char *name, const char *type)
{
	int i;

	for (i = 0; i < s->ndev; i++)
		if (strcmp(s->dev[i].name, name) == 0)
			return &s->dev[i];
	if (s->ndev >= NET_MAX_DEVICES)
		return NULL;
	memset(&s->dev[s->ndev], 0, sizeof(s->dev[0]));
	copy(s->dev[s->ndev].name, sizeof(s->dev[0].name), name);
	copy(s->dev[s->ndev].type, sizeof(s->dev[0].type), type);
	return &s->dev[s->ndev++];
}

/* the interfaces that are no place to connect: the loopback and the pseudo ones */
static int pseudo_interface(const char *groups)
{
	static const char *const kinds[] = { "lo", "tap", "tun", "bridge", "epair", "pflog", "pfsync", "enc", "gif",
					     "gre", "vm-switch", "wg", NULL };
	int i;

	for (i = 0; kinds[i]; i++) {
		const char *p = groups;
		size_t n = strlen(kinds[i]);

		while ((p = strstr(p, kinds[i])) != NULL) {
			if ((p == groups || p[-1] == ' ') && (p[n] == 0 || p[n] == ' '))
				return 1;
			p += n;
		}
	}
	return 0;
}

/*
 * One interface of ifconfig -a: "name: flags=...<UP,...>", then its lines
 * indented. Ethernet: "media: Ethernet", Wi-Fi: "groups: wlan" (its media
 * says Ethernet too: IEEE 802.11 Wireless Ethernet).
 */
typedef struct {
	char name[32];
	int up, wifi, ethernet, inet, carrier, nocarrier, pseudo;
} IfBlock;

static void if_line(IfBlock *b, const char *line)
{
	while (*line == ' ' || *line == '\t')
		line++;
	if (strncmp(line, "media: ", 7) == 0) {
		if (strstr(line, "802.11"))
			b->wifi = 1;
		else if (strstr(line, "Ethernet"))
			b->ethernet = 1;
	} else if (strncmp(line, "groups: ", 8) == 0) {
		if (strstr(line, "wlan"))
			b->wifi = 1;
		b->pseudo |= pseudo_interface(line + 8);
	} else if (strncmp(line, "inet ", 5) == 0) {
		b->inet = 1;
	} else if (strncmp(line, "status: ", 8) == 0) {
		/* active (a cable), associated (Wi-Fi); no carrier, no network */
		if (strncmp(line + 8, "no ", 3) == 0)
			b->nocarrier = 1;
		else
			b->carrier = 1;
	}
}

static void if_done(NetState *s, const IfBlock *b)
{
	NetDevice *d;

	if (b->name[0] == 0 || b->pseudo || strncmp(b->name, "lo", 2) == 0 || !(b->wifi || b->ethernet))
		return;
	if ((d = device_named(s, b->name, b->wifi ? "wifi" : "ethernet")) == NULL)
		return;
	if (b->wifi) {
		/* wpa_supplicant tells more (netconf_parse_wpa_status) */
		copy(d->state, sizeof(d->state), !b->up ? "unavailable" : b->carrier && b->inet ? "connected" : "disconnected");
		if (b->up)
			s->wifiEnabled = 1;
	} else if (b->nocarrier || !b->up) {
		copy(d->state, sizeof(d->state), b->nocarrier ? "unavailable" : "disconnected");
	} else {
		copy(d->state, sizeof(d->state), b->inet ? "connected" : "disconnected");
	}
}

void netconf_parse_ifconfig(NetState *s, char *text)
{
	IfBlock b;
	char *line;

	memset(&b, 0, sizeof(b));
	while ((line = next_line(&text)) != NULL) {
		if (*line != ' ' && *line != '\t') {
			char *colon = strchr(line, ':');

			if_done(s, &b);
			memset(&b, 0, sizeof(b));
			if (colon == NULL)
				continue;
			*colon = 0;
			copy(b.name, sizeof(b.name), line);
			b.up = strstr(colon + 1, "<UP") != NULL || strstr(colon + 1, ",UP") != NULL;
			continue;
		}
		if_line(&b, line);
	}
	if_done(s, &b);
}

/* netmask 0xffffff00 -> 24 */
static int prefix_of(const char *mask)
{
	unsigned long m = strtoul(mask, NULL, 16);
	int n = 0;

	while (m & 0x80000000UL) {
		n++;
		m = (m << 1) & 0xffffffffUL;
	}
	return n;
}

void netconf_parse_ifconfig_details(NetDetails *d, const char *iface, char *text)
{
	char *line;
	int mine = 0;
	size_t n = strlen(iface);

	memset(d, 0, sizeof(*d));
	while ((line = next_line(&text)) != NULL) {
		char a[64], b[64], value[sizeof(a) + sizeof(b)];

		if (*line != ' ' && *line != '\t') {
			mine = strncmp(line, iface, n) == 0 && line[n] == ':';
			continue;
		}
		if (!mine)
			continue;
		while (*line == ' ' || *line == '\t')
			line++;
		if (sscanf(line, "ether %31s", a) == 1 || sscanf(line, "lladdr %31s", a) == 1 ||
		    sscanf(line, "address: %31s", a) == 1) {
			copy(d->hwaddr, sizeof(d->hwaddr), a);
		} else if (sscanf(line, "inet %47s netmask %47s", a, b) == 2) {
			snprintf(value, sizeof(value), "%s/%d", a, strncmp(b, "0x", 2) == 0 ? prefix_of(b) : 0);
			append(d->addr4, sizeof(d->addr4), value);
		} else if (sscanf(line, "inet6 %63s prefixlen %47s", a, b) == 2) {
			if (strncmp(a, "fe80:", 5) != 0 && d->addr6[0] == 0) {	/* the first global one */
				snprintf(value, sizeof(value), "%s/%s", a, b);
				copy(d->addr6, sizeof(d->addr6), value);
			}
		} else if (strncmp(line, "media: Ethernet", 15) == 0) {
			/* "media: Ethernet autoselect (1000baseT <full-duplex>)": what it runs at */
			const char *p = strchr(line, '(');
			int mbit;

			if (p && sscanf(p + 1, "%dbase", &mbit) == 1 && mbit > 0) {
				snprintf(d->speed, sizeof(d->speed), "%d Mb/s", mbit);
			} else if (p && sscanf(p + 1, "%dGbase", &mbit) == 1 && mbit > 0) {
				snprintf(d->speed, sizeof(d->speed), "%d Mb/s", mbit * 1000);
			}
		}
	}
}

void netconf_parse_gateway(NetDetails *d, const char *iface, char *text)
{
	char *line;

	while ((line = next_line(&text)) != NULL) {
		char dest[64], gw[64], flags[16], netif[32];

		/* Destination Gateway Flags Netif [Expire] */
		if (sscanf(line, "%63s %63s %15s %31s", dest, gw, flags, netif) == 4 && strcmp(dest, "default") == 0 &&
		    strcmp(netif, iface) == 0 && strchr(flags, 'G')) {
			copy(d->gateway4, sizeof(d->gateway4), gw);
			return;
		}
	}
}

void netconf_parse_resolv(NetDetails *d, char *text)
{
	char *line;

	while ((line = next_line(&text)) != NULL) {
		char ns[64];

		if (sscanf(line, "nameserver %63s", ns) == 1)
			append(d->dns, sizeof(d->dns), ns);
	}
}

void netconf_wpa_unescape(char *text)
{
	char *r = text, *w = text;

	while (*r) {
		if (*r != '\\' || r[1] == 0) {
			*w++ = *r++;
			continue;
		}
		r++;
		switch (*r) {
		case 'x':
			if (isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
				char hex[3] = { r[1], r[2], 0 };

				*w++ = (char)strtol(hex, NULL, 16);
				r += 3;
				continue;
			}
			*w++ = 'x';
			break;
		case 'n': *w++ = '\n'; break;
		case 'r': *w++ = '\r'; break;
		case 't': *w++ = '\t'; break;
		case 'e': *w++ = '\033'; break;
		default: *w++ = *r; break;	/* \\ \" */
		}
		r++;
	}
	*w = 0;
}

int netconf_wpa_signal(int level)
{
	if (level > 0)
		return level > 100 ? 100 : level;
	/* -100 dBm nothing, -50 dBm all */
	level = 2 * (level + 100);
	return level < 0 ? 0 : level > 100 ? 100 : level;
}

/* adds a word to out, a space between */
static void append_word(char *out, size_t size, const char *word)
{
	size_t n = strlen(out);

	snprintf(out + n, size - n, "%s%s", n ? " " : "", word);
}

void netconf_wpa_security(char *out, size_t size, const char *flags)
{
	int wpa1 = strstr(flags, "[WPA-") != NULL, wpa2 = strstr(flags, "[WPA2-") != NULL || strstr(flags, "[RSN-") != NULL;
	int wpa3 = strstr(flags, "SAE") != NULL, eap = strstr(flags, "-EAP") != NULL;

	out[0] = 0;
	if (wpa2 && wpa3 && !strstr(flags, "PSK"))
		wpa2 = 0;	/* SAE only: WPA3 */
	if (wpa1)
		append_word(out, size, "WPA1");
	if (wpa2)
		append_word(out, size, "WPA2");
	if (wpa3)
		append_word(out, size, "WPA3");
	if (!wpa1 && !wpa2 && !wpa3 && strstr(flags, "[WEP]"))
		append_word(out, size, "WEP");
	if (eap && out[0])
		append_word(out, size, "802.1X");
}

void netconf_parse_wpa_status(NetState *s, const char *iface, char *text, char *bssid, size_t size)
{
	char *line, ssid[128] = "", state[32] = "", ip[64] = "";
	NetDevice *d = device_named(s, iface, "wifi");

	if (bssid && size)
		bssid[0] = 0;
	while ((line = next_line(&text)) != NULL) {
		char *eq = strchr(line, '=');

		if (eq == NULL)
			continue;
		*eq++ = 0;
		if (strcmp(line, "wpa_state") == 0)
			copy(state, sizeof(state), eq);
		else if (strcmp(line, "ssid") == 0)
			copy(ssid, sizeof(ssid), eq);
		else if (strcmp(line, "ip_address") == 0)
			copy(ip, sizeof(ip), eq);
		else if (strcmp(line, "bssid") == 0 && bssid)
			copy(bssid, size, eq);
	}
	netconf_wpa_unescape(ssid);
	if (d == NULL)
		return;
	copy(d->type, sizeof(d->type), "wifi");
	d->connection[0] = 0;
	if (strcmp(state, "INTERFACE_DISABLED") == 0) {
		copy(d->state, sizeof(d->state), "unavailable");
		return;
	}
	s->wifiEnabled = 1;
	if (strcmp(state, "COMPLETED") == 0) {
		/* on the network; without an address yet DHCP still asks for one */
		int addressed = ip[0] || strcmp(d->state, "connected") == 0;

		copy(d->state, sizeof(d->state), addressed ? "connected" : "connecting (getting IP configuration)");
		copy(d->connection, sizeof(d->connection), ssid);
	} else if (strcmp(state, "ASSOCIATING") == 0 || strcmp(state, "ASSOCIATED") == 0 ||
		   strcmp(state, "AUTHENTICATING") == 0 || strcmp(state, "4WAY_HANDSHAKE") == 0 ||
		   strcmp(state, "GROUP_HANDSHAKE") == 0) {
		copy(d->state, sizeof(d->state), "connecting");
	} else {
		/* DISCONNECTED, INACTIVE, SCANNING (looking for a network it knows) */
		copy(d->state, sizeof(d->state), "disconnected");
		if (bssid && size)
			bssid[0] = 0;
	}
}

void netconf_parse_wpa_scan(NetState *s, const char *bssidInUse, char *text)
{
	char *line;
	int i;

	s->nap = 0;
	while ((line = next_line(&text)) != NULL) {
		/* bssid TAB frequency TAB signal level TAB flags TAB ssid */
		char *f[5], *p = line;
		NetAP *ap = NULL;
		int n = 0, signal, inUse;

		while (n < 5) {
			f[n++] = p;
			if (n == 5 || (p = strchr(p, '\t')) == NULL)
				break;
			*p++ = 0;
		}
		if (n != 5 || strchr(f[0], ':') == NULL)
			continue;	/* the heading */
		netconf_wpa_unescape(f[4]);
		if (f[4][0] == 0)
			continue;	/* a hidden network has no name to show */
		signal = netconf_wpa_signal(atoi(f[2]));
		inUse = bssidInUse && *bssidInUse && strcasecmp(f[0], bssidInUse) == 0;
		for (i = 0; i < s->nap; i++)
			if (strcmp(s->ap[i].ssid, f[4]) == 0) {
				ap = &s->ap[i];
				break;
			}
		if (ap == NULL) {
			if (s->nap >= NET_MAX_APS)
				continue;
			ap = &s->ap[s->nap++];
			memset(ap, 0, sizeof(*ap));
			copy(ap->ssid, sizeof(ap->ssid), f[4]);
			ap->signal = -1;
		}
		if (inUse || (!ap->inUse && signal > ap->signal)) {
			copy(ap->bssid, sizeof(ap->bssid), f[0]);
			netconf_wpa_security(ap->security, sizeof(ap->security), f[3]);
			ap->signal = signal;
		}
		ap->inUse |= inUse;
	}
	qsort(s->ap, (size_t)s->nap, sizeof(s->ap[0]), ap_order);
}

void netconf_parse_wpa_networks(NetState *s, const char *iface, char *text)
{
	char *line;

	s->nconn = 0;
	while ((line = next_line(&text)) != NULL && s->nconn < NET_MAX_CONNS) {
		/* network id TAB ssid TAB bssid TAB flags */
		char *f[4], *p = line;
		NetConn *c = &s->conn[s->nconn];
		int n = 0;

		while (n < 4) {
			f[n++] = p;
			if (n == 4 || (p = strchr(p, '\t')) == NULL)
				break;
			*p++ = 0;
		}
		if (n < 2 || !isdigit((unsigned char)f[0][0]))
			continue;	/* the heading */
		netconf_wpa_unescape(f[1]);
		if (f[1][0] == 0)
			continue;	/* one added and never named */
		memset(c, 0, sizeof(*c));
		copy(c->name, sizeof(c->name), f[1]);
		copy(c->uuid, sizeof(c->uuid), f[0]);
		copy(c->type, sizeof(c->type), "wifi");
		c->kind = NET_CONN_WIFI;
		c->active = n == 4 && strstr(f[3], "[CURRENT]") != NULL;
		c->failed = n == 4 && strstr(f[3], "[TEMP-DISABLED]") != NULL;
		if (c->active)
			copy(c->device, sizeof(c->device), iface);
		s->nconn++;
	}
}

/* "48:4b:d4:a5:27:a8": a BSSID */
static int is_bssid(const char *p)
{
	int i;

	for (i = 0; i < 17; i++)
		if (i % 3 == 2 ? p[i] != ':' : !isxdigit((unsigned char)p[i]))
			return 0;
	return p[17] == ' ' || p[17] == '\t' || p[17] == 0;
}

void netconf_parse_ifconfig_scan(NetState *s, const char *bssidInUse, char *text)
{
	char *line;
	int i;

	while ((line = next_line(&text)) != NULL) {
		/* SSID (padded to the longest), BSSID, CHAN, RATE, S:N, INT, CAPS, then the elements (RSN, WPA...) */
		char *b = line, *end, bssid[24], rate[16], caps[16], ssid[128], security[48] = "", *ie;
		int chan, sig, noise, interval, rsn = 0, wpa1 = 0, n;
		NetAP *ap = NULL;

		while (*b && !is_bssid(b))
			b++;
		if (*b == 0 || sscanf(b, "%23s %d %15s %d:%d %d %15s%n", bssid, &chan, rate, &sig, &noise, &interval, caps,
				      &n) != 7)
			continue;	/* the heading */
		for (end = b; end > line && (end[-1] == ' ' || end[-1] == '\t'); end--)
			;
		*end = 0;
		copy(ssid, sizeof(ssid), line);
		if (ssid[0] == 0 || (ssid[0] == '0' && ssid[1] == 'x' && ssid[2] && strspn(ssid + 2, "0123456789abcdefABCDEF") == strlen(ssid + 2)))
			continue;	/* hidden; or a name ifconfig shows in hex (not ASCII), cut short: none to join by */
		for (ie = strtok(b + n, " \t"); ie; ie = strtok(NULL, " \t")) {
			rsn |= strcmp(ie, "RSN") == 0;
			wpa1 |= strcmp(ie, "WPA") == 0;
		}
		if (wpa1)
			append_word(security, sizeof(security), "WPA1");
		if (rsn)
			append_word(security, sizeof(security), "WPA2");
		if (!wpa1 && !rsn && strchr(caps, 'P'))
			append_word(security, sizeof(security), "WEP");	/* privacy without WPA */
		for (i = 0; i < s->nap; i++)
			if (strcmp(s->ap[i].ssid, ssid) == 0) {
				ap = &s->ap[i];
				break;
			}
		sig = netconf_wpa_signal(sig);
		if (ap == NULL) {
			if (s->nap >= NET_MAX_APS)
				continue;
			ap = &s->ap[s->nap++];
			memset(ap, 0, sizeof(*ap));
			copy(ap->ssid, sizeof(ap->ssid), ssid);
			copy(ap->security, sizeof(ap->security), security);	/* wpa_supplicant's, when it has it, says more */
			ap->signal = -1;
		}
		if (bssidInUse && *bssidInUse && strcasecmp(bssid, bssidInUse) == 0) {
			copy(ap->bssid, sizeof(ap->bssid), bssid);
			ap->inUse = 1;
			if (sig > ap->signal)
				ap->signal = sig;
		} else if (!ap->inUse && sig > ap->signal) {
			copy(ap->bssid, sizeof(ap->bssid), bssid);
			ap->signal = sig;
		}
	}
	qsort(s->ap, (size_t)s->nap, sizeof(s->ap[0]), ap_order);
}

/* where wpa_supplicant keeps its control sockets */
static const char *const wpaDirs[] = { "/var/run/wpa_supplicant", "/run/wpa_supplicant", NULL };
static char wpaDir[64];

int netconf_wpa_iface(char *iface, size_t size)
{
	int i;

	for (i = 0; wpaDirs[i]; i++) {
		DIR *d = opendir(wpaDirs[i]);
		struct dirent *e;
		int found = 0;

		if (d == NULL)
			continue;
		while (!found && (e = readdir(d)) != NULL) {
			char path[320];
			struct stat st;

			snprintf(path, sizeof(path), "%s/%s", wpaDirs[i], e->d_name);
			/* the socket of an interface (not p2p-dev-..., the Wi-Fi Direct one) */
			if (e->d_name[0] == '.' || strncmp(e->d_name, "p2p-", 4) == 0 || stat(path, &st) != 0 ||
			    !S_ISSOCK(st.st_mode))
				continue;
			copy(iface, size, e->d_name);
			copy(wpaDir, sizeof(wpaDir), wpaDirs[i]);
			found = 1;
		}
		closedir(d);
		if (found)
			return 1;
	}
	return 0;
}

char *netconf_wpa_run(const char *iface, const char *const *args, int *status)
{
	const char *argv[16];
	char *out;
	int n = 0, i;

	if (wpaDir[0] == 0) {
		char any[32];

		netconf_wpa_iface(any, sizeof(any));
	}
	argv[n++] = "-p";
	argv[n++] = wpaDir[0] ? wpaDir : wpaDirs[0];
	argv[n++] = "-i";
	argv[n++] = iface;
	for (i = 0; args[i] && n < (int)(sizeof(argv) / sizeof(argv[0])) - 1; i++)
		argv[n++] = args[i];
	argv[n] = NULL;
	out = cmd_run("wpa_cli", argv, 0, status);
	/* it says FAIL (and exits 0); a socket it may not use: "Failed to connect" */
	if (out && *status == 0 && (strncmp(out, "FAIL", 4) == 0 || strstr(out, "Failed to connect")))
		*status = 1;
	return out;
}

/* one wpa_cli command; 0 and why when it did not work */
static int wpa_do(const char *iface, const char *const *args, char *why, size_t whySize)
{
	int status = 1;
	char *out = netconf_wpa_run(iface, args, &status);

	if (status != 0 && why && whySize) {
		if (out == NULL)
			copy(why, whySize, N_("wpa_cli did not run"));
		else if (strstr(out, "Failed to connect"))
			copy(why, whySize, N_("wpa_supplicant's control socket is not this user's to use"));
		else
			copy(why, whySize, N_("wpa_supplicant refused it"));
	}
	free(out);
	return status == 0;
}

/* a value of wpa_supplicant's file: "text" quoted, as it reads it to its last quote */
static void quoted(char *out, size_t size, const char *text)
{
	snprintf(out, size, "\"%s\"", text);
}

/* the SSID in hex: any byte of it (UTF-8, quotes) as it is */
static void hex_of(char *out, size_t size, const char *text)
{
	size_t n = 0;

	for (; *text && n + 3 <= size; text++, n += 2)
		snprintf(out + n, size - n, "%02x", (unsigned char)*text);
	out[n < size ? n : size - 1] = 0;
}

/* saves the networks in wpa_supplicant's file: 0 when it does not let (no update_config=1) */
static int wpa_save(const char *iface)
{
	const char *args[] = { "save_config", NULL };

	return wpa_do(iface, args, NULL, 0);
}

int netconf_wpa_connect(const char *iface, char *id, size_t idSize, const char *ssid, const char *security,
			const char *password, int hidden, char *why, size_t whySize)
{
	int isNew = id[0] == 0, wep = security && strcmp(security, "WEP") == 0, saved;
	char value[300];

	if (why && whySize)
		why[0] = 0;
	if (isNew) {
		/* a new network: added, named, its kind of key; open, WEP, WPA3 alone, else WPA1/WPA2 */
		const char *add[] = { "add_network", NULL };
		const char *keyMgmt = security == NULL || *security == 0 || wep ? "NONE" :
			strstr(security, "WPA3") && !strstr(security, "WPA2") && !strstr(security, "WPA1") ? "SAE" : "WPA-PSK";
		int status = 1;
		char *out = netconf_wpa_run(iface, add, &status);

		if (out == NULL || status != 0 || !isdigit((unsigned char)out[0])) {
			if (why && whySize)
				copy(why, whySize, out == NULL ? N_("wpa_cli did not run") : strstr(out, "Failed to connect") ?
				     N_("wpa_supplicant's control socket is not this user's to use") : N_("wpa_supplicant did not add it"));
			free(out);
			return 0;
		}
		out[strspn(out, "0123456789")] = 0;
		copy(id, idSize, out);
		free(out);
		hex_of(value, sizeof(value), ssid);
		{
			const char *name[] = { "set_network", id, "ssid", value, NULL };
			const char *keys[] = { "set_network", id, "key_mgmt", keyMgmt, NULL };

			if (!wpa_do(iface, name, why, whySize) || !wpa_do(iface, keys, why, whySize))
				goto undo;
		}
		if (strcmp(keyMgmt, "SAE") == 0) {
			const char *args[] = { "set_network", id, "ieee80211w", "2", NULL };

			wpa_do(iface, args, NULL, 0);	/* WPA3 wants protected frames */
		}
		if (hidden) {
			const char *args[] = { "set_network", id, "scan_ssid", "1", NULL };

			wpa_do(iface, args, NULL, 0);
		}
	}
	if (password && *password) {
		const char *args[] = { "set_network", id, wep ? "wep_key0" : strstr(security ? security : "", "WPA3") &&
				       !strstr(security, "WPA2") ? "sae_password" : "psk", value, NULL };

		quoted(value, sizeof(value), password);
		if (!wpa_do(iface, args, why, whySize)) {
			if (why && whySize && !wep)
				copy(why, whySize, N_("wpa_supplicant does not take that password (8 to 63 characters)"));
			goto undo;
		}
	}
	{
		const char *enable[] = { "enable_network", id, NULL };

		wpa_do(iface, enable, NULL, 0);
	}
	/* saved before it is chosen: choosing one turns the others off for now, not in the file */
	saved = wpa_save(iface);
	{
		const char *select[] = { "select_network", id, NULL };

		if (!wpa_do(iface, select, why, whySize))
			return 0;
	}
	return saved ? 1 : 2;
undo:
	if (isNew) {
		/* a new one half made is not left behind */
		const char *remove[] = { "remove_network", id, NULL };

		wpa_do(iface, remove, NULL, 0);
		id[0] = 0;
	}
	return 0;
}

int netconf_wpa_forget(const char *iface, const char *id, char *why, size_t whySize)
{
	const char *args[] = { "remove_network", id, NULL };

	if (!wpa_do(iface, args, why, whySize))
		return 0;
	wpa_save(iface);
	return 1;
}

int netconf_wpa_command(const char *iface, const char *command, char *why, size_t whySize)
{
	const char *args[] = { command, NULL };
	int status = 1;
	char *out;

	if (strcmp(command, "scan") != 0)
		return wpa_do(iface, args, why, whySize);
#if defined(__FreeBSD__) || defined(__DragonFly__)
	{
		/* on a network: FreeBSD's drivers never say such a scan ended, and wpa_supplicant waits
		 * for it for good (then it joins no other network); the kernel looks by itself meanwhile */
		const char *st[] = { "status", NULL };
		char *now = netconf_wpa_run(iface, st, &status);
		int on = now && status == 0 && strstr(now, "wpa_state=COMPLETED") != NULL;

		free(now);
		if (on)
			return 1;
	}
#endif
	/* FAIL-BUSY: a scan goes on already (on FreeBSD it may never say it ended: the list
	 * comes from the kernel too, netconf_parse_ifconfig_scan) */
	out = netconf_wpa_run(iface, args, &status);
	if (out && strncmp(out, "FAIL-BUSY", 9) == 0)
		status = 0;
	free(out);
	return status == 0 || wpa_do(iface, args, why, whySize);
}

#define STUCK_SCAN_S 30	/* a scan takes seconds: one going on longer is stuck */
#define KEPT_APS_S 120	/* the networks seen last: shown so long while a reading has none */

int netconf_parse_wpa_works(char *text)
{
	char *line;

	while ((line = next_line(&text)) != NULL) {
		/* type@iface:freq:started:seconds */
		const char *last = strrchr(line, ':');

		if (strncmp(line, "scan@", 5) == 0 && last && atof(last + 1) > STUCK_SCAN_S)
			return 1;
	}
	return 0;
}

/* reads it all from wpa_supplicant and the system: 0 when wpa_supplicant does not answer */
static int wpa_read(NetState *s)
{
	static const char *const ifconfig[] = { "-a", NULL };
	static const char *const status[] = { "status", NULL };
	static const char *const scan[] = { "scan_results", NULL };
	static const char *const networks[] = { "list_networks", NULL };
	char iface[32], bssid[24] = "", *out;
	int st;

	if (!netconf_wpa_iface(iface, sizeof(iface)))
		return 0;
	if ((out = netconf_wpa_run(iface, status, &st)) == NULL || st != 0) {
		free(out);
		return 0;
	}
	s->backend = NET_BACKEND_WPA;
	s->networking = 1;
	{
		char *ifs = cmd_run("ifconfig", ifconfig, 0, &st);

		if (ifs && st == 0)
			netconf_parse_ifconfig(s, ifs);
		free(ifs);
	}
	netconf_parse_wpa_status(s, iface, out, bssid, sizeof(bssid));
	free(out);
	if ((out = netconf_wpa_run(iface, scan, &st)) != NULL && st == 0)
		netconf_parse_wpa_scan(s, bssid, out);
	free(out);
#if defined(__FreeBSD__) || defined(__DragonFly__)
	/* what the kernel saw (net80211's cache, any user may read it): wpa_supplicant's own list
	 * may hold only the network it is on, its scans stuck busy */
	{
		const char *list[] = { iface, "list", "scan", NULL };

		if ((out = cmd_run("ifconfig", list, 0, &st)) != NULL && st == 0)
			netconf_parse_ifconfig_scan(s, bssid, out);
		free(out);
	}
#endif
	{
		const char *works[] = { "radio_work", "show", NULL };

		if ((out = netconf_wpa_run(iface, works, &st)) != NULL && st == 0)
			s->scanStuck = netconf_parse_wpa_works(out);
		free(out);
	}
	{
		/* none in a reading (between two networks, a scan that did not come): those seen last */
		static NetAP kept[NET_MAX_APS];
		static int nkept;
		static time_t keptAt;
		time_t now = time(NULL);
		int i;

		if (s->nap > 0) {
			memcpy(kept, s->ap, sizeof(kept));
			nkept = s->nap;
			keptAt = now;
		} else if (s->wifiEnabled && nkept > 0 && now - keptAt < KEPT_APS_S) {
			memcpy(s->ap, kept, sizeof(kept));
			s->nap = nkept;
			for (i = 0; i < s->nap; i++)
				s->ap[i].inUse = 0;
		}
	}
	if ((out = netconf_wpa_run(iface, networks, &st)) != NULL && st == 0)
		netconf_parse_wpa_networks(s, iface, out);
	free(out);
	netconf_link_saved(s);
	return 1;
}

static void wpa_read_details(NetDetails *d, const char *iface)
{
	static const char *const ifconfig[] = { "-a", NULL };
	static const char *const netstat[] = { "-rn", "-f", "inet", NULL };
	int st;
	char *out = cmd_run("ifconfig", ifconfig, 0, &st);
	FILE *f;

	memset(d, 0, sizeof(*d));
	if (out && st == 0)
		netconf_parse_ifconfig_details(d, iface, out);
	free(out);
	if ((out = cmd_run("netstat", netstat, 0, &st)) != NULL && st == 0)
		netconf_parse_gateway(d, iface, out);
	free(out);
	if ((f = fopen("/etc/resolv.conf", "r")) != NULL) {
		char text[4096];
		size_t n = fread(text, 1, sizeof(text) - 1, f);

		text[n] = 0;
		fclose(f);
		netconf_parse_resolv(d, text);
	}
}
