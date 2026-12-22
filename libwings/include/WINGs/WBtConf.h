/*
 * WBtConf.h -- Bluetooth as BlueZ has it, through bluetoothctl
 *
 * What waybluetooth shows and changes: the adapter (on, visible to other
 * devices, searching) and the devices (paired, trusted, connected, their
 * kind and battery). bluetoothctl is run without a shell (cmdrun.c); its
 * text is read here, so the tests check it against samples. No library:
 * libbluetooth stays out (D-Bus only tells when to read again).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WBTCONF_H_
#define _WBTCONF_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#define BT_MAX_DEVICES 48

typedef struct BtDevice {
	char addr[20];	/* 5C:C9:D3:95:5B:27 */
	char name[128];	/* its alias (the name it gives, or the one given to it) */
	char icon[48];	/* freedesktop icon name: audio-headset, input-mouse... */
	int paired, trusted, connected, blocked;
	int battery;	/* percent, -1 when it does not tell */
} BtDevice;

typedef struct BtState {
	int present;	/* bluetoothctl answered and there is an adapter */
	int powered, discoverable, pairable, discovering;
	int rfkilled;	/* off by rfkill (a key, airplane mode) */
	char addr[20], alias[128];
	BtDevice dev[BT_MAX_DEVICES];
	int ndev;
} BtState;

/* bluetoothctl show */
void bt_parse_show(BtState *s, char *text);
/* bluetoothctl devices [Paired|Connected]: "Device ADDR NAME" lines; the others left as they are */
void bt_parse_devices(BtState *s, char *text);
/* bluetoothctl info ADDR */
void bt_parse_info(BtDevice *d, char *text);
/* connected first, then paired, then by name; unnamed ones nobody set up left out */
void bt_tidy(BtState *s);
/* what the icon says the device is: "Headset", "Mouse"... */
const char *bt_kind(const char *icon);
/* an address of bluetoothctl (six hex pairs): what may be passed back to it */
int bt_valid_addr(const char *addr);

/* everything: the adapter, every device it knows and their state */
void bt_read(BtState *s);
/* the adapter and the connected devices only (the tile, every few seconds) */
void bt_read_summary(BtState *s);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
