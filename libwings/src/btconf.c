/*
 * btconf.c -- Bluetooth as BlueZ has it, through bluetoothctl
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WBtConf.h"
#include <WINGs/WCmdRun.h>
#include <WINGs/WUtil.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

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

/* "\tKey: value" -> value when the key is it (leading blanks skipped) */
static const char *value_of(const char *line, const char *key)
{
	size_t n = strlen(key);

	while (*line == ' ' || *line == '\t')
		line++;
	if (strncmp(line, key, n) != 0 || line[n] != ':')
		return NULL;
	line += n + 1;
	while (*line == ' ')
		line++;
	return line;
}

static int yes(const char *v)
{
	return v && strncmp(v, "yes", 3) == 0;
}

int bt_valid_addr(const char *a)
{
	int i;

	if (a == NULL || strlen(a) != 17)
		return 0;
	for (i = 0; i < 17; i++)
		if (i % 3 == 2 ? a[i] != ':' : !isxdigit((unsigned char)a[i]))
			return 0;
	return 1;
}

void bt_parse_show(BtState *s, char *text)
{
	char *line;
	const char *v;

	cmd_strip_escapes(text);
	while ((line = next_line(&text)) != NULL) {
		if (strncmp(line, "Controller ", 11) == 0) {
			char addr[20];

			if (sscanf(line + 11, "%19s", addr) == 1 && bt_valid_addr(addr)) {
				copy(s->addr, sizeof(s->addr), addr);
				s->present = 1;
			}
		} else if ((v = value_of(line, "Alias")) != NULL) {
			copy(s->alias, sizeof(s->alias), v);
		} else if ((v = value_of(line, "Powered")) != NULL) {
			s->powered = yes(v);
		} else if ((v = value_of(line, "PowerState")) != NULL) {
			s->rfkilled = strstr(v, "blocked") != NULL;
		} else if ((v = value_of(line, "Discoverable")) != NULL) {
			s->discoverable = yes(v);
		} else if ((v = value_of(line, "Pairable")) != NULL) {
			s->pairable = yes(v);
		} else if ((v = value_of(line, "Discovering")) != NULL) {
			s->discovering = yes(v);
		}
	}
}

static BtDevice *find(BtState *s, const char *addr)
{
	int i;

	for (i = 0; i < s->ndev; i++)
		if (strcmp(s->dev[i].addr, addr) == 0)
			return &s->dev[i];
	return NULL;
}

void bt_parse_devices(BtState *s, char *text)
{
	char *line;

	cmd_strip_escapes(text);
	while ((line = next_line(&text)) != NULL) {
		char addr[20];
		const char *name;
		BtDevice *d;

		if (strncmp(line, "Device ", 7) != 0 || sscanf(line + 7, "%19s", addr) != 1 || !bt_valid_addr(addr))
			continue;
		name = line + 7 + 17;
		while (*name == ' ')
			name++;
		if ((d = find(s, addr)) == NULL) {
			if (s->ndev >= BT_MAX_DEVICES)
				continue;
			d = &s->dev[s->ndev++];
			memset(d, 0, sizeof(*d));
			copy(d->addr, sizeof(d->addr), addr);
			d->battery = -1;
		}
		copy(d->name, sizeof(d->name), name);
	}
}

void bt_parse_info(BtDevice *d, char *text)
{
	char *line;
	const char *v;

	cmd_strip_escapes(text);
	while ((line = next_line(&text)) != NULL) {
		/* "BREDR.Connected:" and the like are a transport's: the plain keys say it for the device */
		if ((v = value_of(line, "Alias")) != NULL)
			copy(d->name, sizeof(d->name), v);
		else if ((v = value_of(line, "Name")) != NULL && d->name[0] == 0)
			copy(d->name, sizeof(d->name), v);
		else if ((v = value_of(line, "Icon")) != NULL)
			copy(d->icon, sizeof(d->icon), v);
		else if ((v = value_of(line, "Paired")) != NULL)
			d->paired = yes(v);
		else if ((v = value_of(line, "Trusted")) != NULL)
			d->trusted = yes(v);
		else if ((v = value_of(line, "Connected")) != NULL)
			d->connected = yes(v);
		else if ((v = value_of(line, "Blocked")) != NULL)
			d->blocked = yes(v);
		else if ((v = value_of(line, "Battery Percentage")) != NULL) {
			/* "0x5a (90)" */
			const char *p = strchr(v, '(');

			d->battery = p ? atoi(p + 1) : (int)strtol(v, NULL, 0);
		}
	}
	/* a link the device opened by itself, not set up here (a keyboard still looking for the
	 * computer it was removed from): not in use, still to be paired */
	if (d->connected && !d->paired && !d->trusted)
		d->connected = 0;
}

/* the name BlueZ gives a device that told none: its address with dashes */
static int unnamed(const BtDevice *d)
{
	int i;

	if (d->name[0] == 0)
		return 1;
	if (strlen(d->name) != 17)
		return 0;
	for (i = 0; i < 17; i++)
		if (i % 3 == 2 ? d->name[i] != '-' && d->name[i] != ':' : !isxdigit((unsigned char)d->name[i]))
			return 0;
	return 1;
}

static int order(const void *a, const void *b)
{
	const BtDevice *x = a, *y = b;

	if (x->connected != y->connected)
		return y->connected - x->connected;
	if (x->paired != y->paired)
		return y->paired - x->paired;
	return strcmp(x->name, y->name);
}

void bt_tidy(BtState *s)
{
	int i, n = 0;

	for (i = 0; i < s->ndev; i++)
		if (s->dev[i].paired || s->dev[i].connected || !unnamed(&s->dev[i]))
			s->dev[n++] = s->dev[i];
	s->ndev = n;
	qsort(s->dev, (size_t)s->ndev, sizeof(s->dev[0]), order);
}

const char *bt_kind(const char *icon)
{
	static const struct {
		const char *icon, *kind;
	} kinds[] = {
		{ "audio-headset", N_("Headset") },
		{ "audio-headphones", N_("Headphones") },
		{ "audio-card", N_("Speaker") },
		{ "audio-speakers", N_("Speaker") },
		{ "input-mouse", N_("Mouse") },
		{ "input-keyboard", N_("Keyboard") },
		{ "input-gaming", N_("Game controller") },
		{ "input-tablet", N_("Tablet") },
		{ "phone", N_("Phone") },
		{ "computer", N_("Computer") },
		{ "video-display", N_("Display") },
		{ "printer", N_("Printer") },
		{ "camera-photo", N_("Camera") },
		{ "camera-video", N_("Camera") },
		{ "network-wireless", N_("Network") },
		{ "modem", N_("Modem") },
	};
	size_t i;

	for (i = 0; icon && i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (strcmp(icon, kinds[i].icon) == 0)
			return kinds[i].kind;
	return N_("Device");
}

/* bluetoothctl args; its output to parse when it worked */
static int ask(const char *const *args, char **out)
{
	int status;

	*out = cmd_run("bluetoothctl", args, 0, &status);
	if (*out && status == 0)
		return 1;
	free(*out);
	*out = NULL;
	return 0;
}

static void read_infos(BtState *s)
{
	int i;

	for (i = 0; i < s->ndev; i++) {
		const char *args[] = { "info", s->dev[i].addr, NULL };
		char *out;

		if (ask(args, &out)) {
			bt_parse_info(&s->dev[i], out);
			free(out);
		}
	}
}

static int read_show(BtState *s)
{
	static const char *const show[] = { "show", NULL };
	char *out;

	memset(s, 0, sizeof(*s));
	if (!ask(show, &out))
		return 0;	/* no bluetoothctl, no bluetoothd, or no adapter */
	bt_parse_show(s, out);
	free(out);
	return s->present;
}

void bt_read(BtState *s)
{
	static const char *const devices[] = { "devices", NULL };
	char *out;

	if (!read_show(s))
		return;
	if (ask(devices, &out)) {
		bt_parse_devices(s, out);
		free(out);
	}
	read_infos(s);
	bt_tidy(s);
}

void bt_read_summary(BtState *s)
{
	static const char *const connected[] = { "devices", "Connected", NULL };
	char *out;

	if (!read_show(s) || !s->powered)
		return;
	if (ask(connected, &out)) {
		bt_parse_devices(s, out);
		free(out);
	}
	read_infos(s);
	bt_tidy(s);
}
