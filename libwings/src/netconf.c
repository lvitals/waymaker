/*
 * netconf.c -- the network as NetworkManager has it, through nmcli
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WNetConf.h"
#include <WINGs/WCmdRun.h>
#include <WINGs/WUtil.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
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
	if (!read_with(s, general, netconf_parse_general))
		return;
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
	char *out = netconf_run(args, 0, &status);

	memset(d, 0, sizeof(*d));
	if (out && status == 0)
		netconf_parse_details(d, out);
	free(out);
}

