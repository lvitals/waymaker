/*
 * netpanel.c -- the Network Settings: Wi-Fi, wired and VPN (WNetPanel.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define STATE_LETTERS 6	/* a state word ("On", "Off"): about this many letters */
#define INFO_LETTERS 12	/* a line of information: at least this many letters, more as there is room */
#define LIST_ROWS 3	/* the networks, the connections: this many rows at least */
#define WIRED_LIST_H 126	/* the wired connections' list: at least this tall */
#define TABS_MIN_W 300	/* the tabs of the panel: the least they shrink to */
#define TABS_MIN_H 220
#define SMALLER_TEXT 2	/* the panel's small text: this much under the user's size */
#define PAGE_COUNT 3	/* Wi-Fi, wired, VPN */
#define PAGE_INSET 2	/* a page's rows inside its tab */
#define ROW_INSET 8	/* what a row of a list shows: clear of its edges */
#define NAME_X 26	/* a row's name, after its dot */
#define SSID_X 36	/* a network's name, after its bars */
#define DOT_R 4	/* the dot of a connection */
#define BARS 4	/* the signal: so many bars */
#define BAR_W 3
#define BAR_GAP 2
#define BAR_MIN_H 4	/* the first bar, the next ones taller by */
#define BAR_GROW 3
#define _XOPEN_SOURCE 700	/* lockf, as the dockapps built it */
#include "WINGs/WNetPanel.h"
#include "WINGs/WNetConf.h"
#include "WINGs/WCmdJob.h"
#include <WINGs/WCmdRun.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define WIN_W 480
#define WIN_H 444
#define ROW_H 30
#define BUTTON_H 26
#define REFRESH_MS 4000
#define AFTER_SCAN_MS 3500	/* a scan asked: the networks it found come a moment later */

/*
 * The addresses of a device, one per row, the names in a column and the
 * values lined up beside them (a paragraph of "Gateway - DNS -" read badly).
 */
enum { D_IPV4, D_GATEWAY, D_DNS, D_IPV6, D_HWADDR, D_SPEED, DETAIL_ROWS };
static int detailKeyW = 112;	/* the widest name, measured in its font */
#define DETAIL_ROW_H 18
#define DETAILS_H (DETAIL_ROWS * DETAIL_ROW_H)

struct details {
	WMLabel *key[DETAIL_ROWS], *value[DETAIL_ROWS];
};

typedef void JobDone(int status, char *out, void *data);

static struct {
	WMScreen *scr;
	WMWindow *win;	/* its own window, NULL inside another program's */
	WMWindow *owner;	/* the window its questions are asked over */
	WMWidget *host;	/* what it is drawn in: win, or the frame it was given */
	WMBox *hostBox;	/* the tabs over the status and the buttons, filling host */
	WMBox *pageBox[PAGE_COUNT];	/* each tab's rows */
	int scanned;	/* inside another program: looked for networks once shown */
	WMTabView *tabs;
	WMTabViewItem *tab[PAGE_COUNT];	/* NETPANEL_WIFI, _WIRED, _VPN; shown when its devices are there */
	int tabShown[PAGE_COUNT];
	int quitOnClose;
	WMFont *font, *bold, *small;

	/* Wi-Fi */
	WMButton *radio;
	WMLabel *wifiState;
	WMList *wifiList;
	WMButton *wConnect, *wDisconnect, *wForget, *wHidden, *wRescan;
	struct details wifiDetails;

	/* wired */
	WMList *wiredList;
	WMLabel *wiredInfo;	/* "No wired adapter" */
	struct details wiredDetails;
	WMButton *eConnect, *eDisconnect;
	int wiredDev[NET_MAX_DEVICES];	/* the device of each row */
	int nwired;

	/* VPN */
	WMList *vpnList;
	WMLabel *vpnInfo;
	WMButton *vConnect, *vDisconnect, *vImport, *vRemove;
	int vpnConn[NET_MAX_CONNS];	/* the connection of each row */
	int nvpn;

	/* below the tabs */
	WMLabel *status;
	WMButton *advanced, *close;

	NetState st, shown;	/* read now, and what the lists show */
	int haveShown;
	WMHandlerID timer, scanTimer;

	/* the nmcli running in the background (one at a time) */
	struct {
		int pid;	/* 1 while one runs */
		JobDone *done;
		char what[160];
		char secrets[256];	/* a passwd-file to remove when it ends */
	} job;

	/* what a password asked for is for */
	char pendingSsid[128], pendingUuid[40], pendingName[128];
	int pendingHidden;
} np;

static void refresh(void);
static void update_buttons(void);
static void update_tabs(void);

/* --- small things ---------------------------------------------------------- */

static void copy(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

static void set_status(const char *fmt, const char *arg)
{
	char text[300];

	snprintf(text, sizeof(text), fmt, arg ? arg : "");
	if (np.status)
		WMSetLabelText(np.status, text);
}

/* nmcli's message, for people: its first line, without "Error: " */
static void error_text(char *out, size_t size, const char *output)
{
	const char *p = output ? output : "";
	const char *e;
	size_t n;

	while (*p == ' ' || *p == '\n')
		p++;
	/* the last "Error:" says why (the first may be a warning) */
	if ((e = strstr(p, "Error: ")) != NULL)
		p = e + 7;
	n = strcspn(p, "\n");
	if (n >= size)
		n = size - 1;
	memcpy(out, p, n);
	out[n] = 0;
	if (n == 0)
		copy(out, size, _("it did not work"));
}

static int needs_secrets(const char *output)
{
	return output && (strstr(output, "Secrets were required") || strstr(output, "secrets") ||
			  strstr(output, "password") || strstr(output, "802-11-wireless-security.psk"));
}

static const NetDevice *wifi_device(void)
{
	return netconf_device_of_type(&np.st, "wifi");
}

static const NetAP *selected_ap(void)
{
	int row = np.wifiList ? WMGetListSelectedItemRow(np.wifiList) : -1;

	return row >= 0 && row < np.shown.nap ? &np.shown.ap[row] : NULL;
}

static const NetDevice *selected_wired(void)
{
	int row = np.wiredList ? WMGetListSelectedItemRow(np.wiredList) : -1;

	return row >= 0 && row < np.nwired ? &np.shown.dev[np.wiredDev[row]] : NULL;
}

static const NetConn *selected_vpn(void)
{
	int row = np.vpnList ? WMGetListSelectedItemRow(np.vpnList) : -1;

	return row >= 0 && row < np.nvpn ? &np.shown.conn[np.vpnConn[row]] : NULL;
}

/* a program of its own, not a child we wait for (nm-connection-editor) */
static void launch(const char *program)
{
	cmd_launch(program, NULL);
}

/* --- nmcli in the background (cmdjob.c) ------------------------------------- */

static void job_ended(int status, char *out, void *data)
{
	JobDone *done = np.job.done;

	(void)data;
	if (np.job.secrets[0]) {
		unlink(np.job.secrets);
		np.job.secrets[0] = 0;
	}
	np.job.done = NULL;
	np.job.pid = 0;
	if (done)
		done(status, out, NULL);
	refresh();
}

/* runs nmcli args in the background; what is shown meanwhile ("Connecting to %s") */
static int job_start(const char *what, const char *arg, const char *const *args, JobDone *done)
{
	if (cmdjob_busy()) {
		set_status(_("Wait: %s"), np.job.what);
		return 0;
	}
	np.job.done = done;
	if (!cmdjob_start("nmcli", args, job_ended, NULL))
		return 0;
	np.job.pid = 1;	/* busy, for what the buttons show */
	snprintf(np.job.what, sizeof(np.job.what), what, arg ? arg : "");
	set_status("%s...", np.job.what);
	update_buttons();
	return 1;
}

/* a passwd-file for nmcli (--ask without a terminal): "setting.key:secret", only ours to read */
static int write_secrets(const char *line)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	int fd;
	size_t n = strlen(line);

	snprintf(np.job.secrets, sizeof(np.job.secrets), "%s/waynetwork-%ld.secrets", dir && *dir ? dir : "/tmp",
		 (long)getpid());
	unlink(np.job.secrets);
	fd = open(np.job.secrets, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0 || write(fd, line, n) != (ssize_t)n || write(fd, "\n", 1) != 1) {
		if (fd >= 0)
			close(fd);
		unlink(np.job.secrets);
		np.job.secrets[0] = 0;
		return 0;
	}
	close(fd);
	return 1;
}

/* --- Wi-Fi ------------------------------------------------------------------- */

static void ask_wifi_password(const char *ssid, const char *uuid, int hidden);

static void connected_done(int status, char *out, void *data)
{
	char why[200];

	(void)data;
	if (status == 0) {
		set_status(_("Connected to %s"), np.pendingName);
		return;
	}
	/* a saved network whose password changed, or a new one that wants it */
	if (needs_secrets(out) && np.pendingSsid[0]) {
		set_status(_("%s asks for its password"), np.pendingSsid);
		ask_wifi_password(np.pendingSsid, np.pendingUuid, np.pendingHidden);
		return;
	}
	error_text(why, sizeof(why), out);
	set_status(_("Could not connect: %s"), why);
}

static void connect_with_password(const char *ssid, const char *uuid, const char *password, int hidden)
{
	const NetDevice *dev = wifi_device();
	const char *args[16];
	int n = 0;

	/* ssid may be np.pendingSsid, emptied below: nmcli was given "" for the name
	 * ("No network with SSID '' found") */
	if (ssid != np.pendingName)
		copy(np.pendingName, sizeof(np.pendingName), ssid);
	ssid = np.pendingName;
	np.pendingSsid[0] = 0;	/* asked once: a wrong one is said, not asked again at once */
	if (uuid && *uuid) {
		/* saved: its password changed, kept in the connection (it is not asked again) */
		const char *modify[] = { "connection", "modify", "uuid", uuid, "802-11-wireless-security.psk", password,
					 NULL };
		int status;
		char *out = netconf_run(modify, 1, &status), why[200];

		if (status != 0) {
			error_text(why, sizeof(why), out);
			set_status(_("Could not save the password: %s"), why);
			free(out);
			return;
		}
		free(out);
		args[n++] = "connection";
		args[n++] = "up";
		args[n++] = "uuid";
		args[n++] = uuid;
	} else {
		args[n++] = "device";
		args[n++] = "wifi";
		args[n++] = "connect";
		args[n++] = ssid;
		if (password && *password) {
			args[n++] = "password";
			args[n++] = password;
		}
		if (dev) {
			args[n++] = "ifname";
			args[n++] = dev->name;
		}
		if (hidden) {
			args[n++] = "hidden";
			args[n++] = "yes";
		}
	}
	args[n] = NULL;
	job_start(_("Connecting to %s"), ssid, args, connected_done);
}

static void password_done(WMInputPanel *panel, const char *text, void *data)
{
	(void)panel;
	(void)data;
	if (text == NULL) {
		set_status("%s", _("Cancelled"));
		return;
	}
	connect_with_password(np.pendingSsid[0] ? np.pendingSsid : np.pendingName, np.pendingUuid, text,
			      np.pendingHidden);
}

static void ask_wifi_password(const char *ssid, const char *uuid, int hidden)
{
	char msg[300];
	WMInputPanel *panel;

	copy(np.pendingSsid, sizeof(np.pendingSsid), ssid);
	copy(np.pendingName, sizeof(np.pendingName), ssid);
	copy(np.pendingUuid, sizeof(np.pendingUuid), uuid);
	np.pendingHidden = hidden;
	snprintf(msg, sizeof(msg), _("Passwords or encryption keys are required to access the Wi-Fi network \"%s\"."),
		 ssid);
	panel = WMShowInputPanel(np.scr, np.owner, _("Wi-Fi Network Authentication"), msg, "", _("Connect"), _("Cancel"),
				 password_done, NULL);
	if (panel)
		WMSetTextFieldSecure(panel->text, True);
}

static void advanced_answer(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result == WAPRDefault)
		launch("nm-connection-editor");
}

static void wifi_connect(WMWidget *self, void *data)
{
	const NetAP *ap = selected_ap();
	const NetDevice *dev = wifi_device();

	(void)self;
	(void)data;
	if (ap == NULL || ap->inUse)
		return;
	copy(np.pendingSsid, sizeof(np.pendingSsid), ap->ssid);
	copy(np.pendingName, sizeof(np.pendingName), ap->ssid);
	copy(np.pendingUuid, sizeof(np.pendingUuid), ap->saved ? ap->uuid : "");
	np.pendingHidden = 0;
	if (ap->saved) {
		const char *args[] = { "connection", "up", "uuid", ap->uuid, dev ? "ifname" : NULL, dev ? dev->name : NULL,
				       NULL };

		job_start(_("Connecting to %s"), ap->ssid, args, connected_done);
		return;
	}
	if (netconf_is_enterprise(ap->security)) {
		/* a user name, a certificate: the connection editor asks them */
		WMSetAlertPanelIconName(WMShowAlertPanel(np.scr, np.owner, _("Enterprise Network"),
							 _("This network needs a user name and a certificate (WPA 802.1X). "
							 "Set it up in the connection editor."),
							 cmd_have("nm-connection-editor") ? _("Open Editor") : _("OK"),
							 cmd_have("nm-connection-editor") ? _("Cancel") : NULL, NULL,
							 advanced_answer, NULL),
					"network-wireless-enterprise");	/* the waves and a certificate */
		return;
	}
	if (ap->security[0] == 0) {
		const char *args[] = { "device", "wifi", "connect", ap->ssid, dev ? "ifname" : NULL,
				       dev ? dev->name : NULL, NULL };

		job_start(_("Connecting to %s"), ap->ssid, args, connected_done);
		return;
	}
	ask_wifi_password(ap->ssid, "", 0);
}

static void simple_done(int status, char *out, void *data)
{
	char why[200];

	(void)data;
	if (status == 0) {
		set_status("%s", _("Done"));
		return;
	}
	error_text(why, sizeof(why), out);
	set_status(_("It did not work: %s"), why);
}

static void wifi_disconnect(WMWidget *self, void *data)
{
	const NetDevice *dev = wifi_device();
	const char *args[] = { "device", "disconnect", dev ? dev->name : "", NULL };

	(void)self;
	(void)data;
	if (dev)
		job_start(_("Disconnecting %s"), dev->connection, args, simple_done);
}

static void forget_answer(WMAlertPanel *panel, int result, void *data)
{
	const char *args[] = { "connection", "delete", "uuid", np.pendingUuid, NULL };

	(void)panel;
	(void)data;
	if (result == WAPRDefault && np.pendingUuid[0])
		job_start(_("Forgetting %s"), np.pendingName, args, simple_done);
}

static void wifi_forget(WMWidget *self, void *data)
{
	const NetAP *ap = selected_ap();
	char msg[300];

	(void)self;
	(void)data;
	if (ap == NULL || !ap->saved)
		return;
	copy(np.pendingUuid, sizeof(np.pendingUuid), ap->uuid);
	copy(np.pendingName, sizeof(np.pendingName), ap->ssid);
	snprintf(msg, sizeof(msg), _("Forget \"%s\"? Its password and settings are removed; "
		   "it will not connect by itself any more."), ap->ssid);
	/* the waves, their key and the red minus (the Waymaker icons have it) */
	WMSetAlertPanelIconName(WMShowAlertPanel(np.scr, np.owner, _("Forget Network"), msg, _("Forget"), _("Cancel"), NULL,
						 forget_answer, NULL), "network-wireless-forget");
}

static void hidden_name_done(WMInputPanel *panel, const char *text, void *data)
{
	WMInputPanel *pw;
	char msg[300];

	(void)panel;
	(void)data;
	if (text == NULL || *text == 0)
		return;
	copy(np.pendingSsid, sizeof(np.pendingSsid), text);
	copy(np.pendingName, sizeof(np.pendingName), text);
	np.pendingUuid[0] = 0;
	np.pendingHidden = 1;
	snprintf(msg, sizeof(msg), _("The password of \"%s\" (empty for an open network)."), text);
	pw = WMShowInputPanel(np.scr, np.owner, _("Hidden Network"), msg, "", _("Connect"), _("Cancel"), password_done, NULL);
	if (pw)
		WMSetTextFieldSecure(pw->text, True);
}

static void wifi_hidden(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	WMShowInputPanel(np.scr, np.owner, _("Hidden Network"), _("The name (SSID) of the hidden network:"), "", _("Next"),
			 _("Cancel"), hidden_name_done, NULL);
}

static void after_scan(void *data)
{
	(void)data;
	np.scanTimer = NULL;
	refresh();
}

static void scan_done(int status, char *out, void *data)
{
	simple_done(status, out, data);
	if (status == 0) {
		set_status("%s", _("Looking for networks..."));
		if (np.scanTimer == NULL)
			np.scanTimer = WMAddTimerHandler(AFTER_SCAN_MS, after_scan, NULL);
	}
}

static void wifi_rescan(WMWidget *self, void *data)
{
	const char *args[] = { "device", "wifi", "rescan", NULL };

	(void)self;
	(void)data;
	job_start(_("%sScanning"), "", args, scan_done);
}

static void radio_toggle(WMWidget *self, void *data)
{
	int on = WMGetButtonSelected(np.radio) == 1;
	const char *args[] = { "radio", "wifi", on ? "on" : "off", NULL };

	(void)self;
	(void)data;
	if (!job_start(on ? _("%sTurning Wi-Fi on") : _("%sTurning Wi-Fi off"), "", args, simple_done))
		WMSetButtonSelected(np.radio, !on);
}

/* --- wired --------------------------------------------------------------------- */

static void wired_connect(WMWidget *self, void *data)
{
	const NetDevice *d = selected_wired();
	const char *args[] = { "device", "connect", d ? d->name : "", NULL };

	(void)self;
	(void)data;
	if (d)
		job_start(_("Connecting %s"), d->name, args, simple_done);
}

static void wired_disconnect(WMWidget *self, void *data)
{
	const NetDevice *d = selected_wired();
	const char *args[] = { "device", "disconnect", d ? d->name : "", NULL };

	(void)self;
	(void)data;
	if (d)
		job_start(_("Disconnecting %s"), d->name, args, simple_done);
}

/* --- VPN ----------------------------------------------------------------------- */

static void vpn_password_done(WMInputPanel *panel, const char *text, void *data)
{
	char line[400];
	const char *args[] = { "connection", "up", "uuid", np.pendingUuid, "passwd-file", np.job.secrets, NULL };

	(void)panel;
	(void)data;
	if (text == NULL || np.job.pid)
		return;
	/* NetworkManager's VPN plugins (OpenVPN, OpenConnect...) take their password as vpn.secrets.password */
	snprintf(line, sizeof(line), "vpn.secrets.password:%s", text);
	if (!write_secrets(line)) {
		set_status("%s", _("Could not keep the password for nmcli"));
		return;
	}
	if (!job_start(_("Connecting to %s"), np.pendingName, args, simple_done)) {
		unlink(np.job.secrets);
		np.job.secrets[0] = 0;
	}
}

static void vpn_done(int status, char *out, void *data)
{
	char why[200], msg[300];
	WMInputPanel *panel;

	(void)data;
	if (status == 0) {
		set_status(_("Connected to %s"), np.pendingName);
		return;
	}
	if (needs_secrets(out)) {
		snprintf(msg, sizeof(msg), _("The VPN \"%s\" asks for its password."), np.pendingName);
		panel = WMShowInputPanel(np.scr, np.owner, _("VPN Authentication"), msg, "", _("Connect"), _("Cancel"),
					 vpn_password_done, NULL);
		if (panel)
			WMSetTextFieldSecure(panel->text, True);
		return;
	}
	error_text(why, sizeof(why), out);
	set_status(_("Could not connect: %s"), why);
}

static void vpn_connect(WMWidget *self, void *data)
{
	const NetConn *c = selected_vpn();
	const char *args[] = { "connection", "up", "uuid", c ? c->uuid : "", NULL };

	(void)self;
	(void)data;
	if (c == NULL || c->active)
		return;
	copy(np.pendingUuid, sizeof(np.pendingUuid), c->uuid);
	copy(np.pendingName, sizeof(np.pendingName), c->name);
	job_start(_("Connecting to %s"), c->name, args, vpn_done);
}

static void vpn_disconnect(WMWidget *self, void *data)
{
	const NetConn *c = selected_vpn();
	const char *args[] = { "connection", "down", "uuid", c ? c->uuid : "", NULL };

	(void)self;
	(void)data;
	if (c && c->active)
		job_start(_("Disconnecting %s"), c->name, args, simple_done);
}

static void vpn_import(WMWidget *self, void *data)
{
	static char *types[] = { "ovpn", "conf", NULL };
	WMOpenPanel *op = WMGetOpenPanel(np.scr);
	const char *home = getenv("HOME");
	char *file;

	(void)self;
	(void)data;
	if (np.job.pid) {
		set_status(_("Wait: %s"), np.job.what);
		return;
	}
	WMSetFilePanelCanChooseFiles(op, True);
	WMSetFilePanelCanChooseDirectories(op, False);
	if (!WMRunModalFilePanelForDirectory(op, np.owner, home ? home : "/", _("Import VPN"), types))
		return;
	file = WMGetFilePanelFileName(op);
	if (file) {
		size_t n = strlen(file);
		/* .conf: WireGuard's; .ovpn: OpenVPN's (its NetworkManager plugin must be there) */
		const char *type = n > 5 && strcmp(file + n - 5, ".conf") == 0 ? "wireguard" : "openvpn";
		const char *args[] = { "connection", "import", "type", type, "file", file, NULL };
		const char *base = strrchr(file, '/');

		job_start(_("Importing %s"), base ? base + 1 : file, args, simple_done);
		free(file);
	}
}

static void vpn_remove_answer(WMAlertPanel *panel, int result, void *data)
{
	const char *args[] = { "connection", "delete", "uuid", np.pendingUuid, NULL };

	(void)panel;
	(void)data;
	if (result == WAPRDefault && np.pendingUuid[0])
		job_start(_("Removing %s"), np.pendingName, args, simple_done);
}

static void vpn_remove(WMWidget *self, void *data)
{
	const NetConn *c = selected_vpn();
	char msg[300];

	(void)self;
	(void)data;
	if (c == NULL)
		return;
	copy(np.pendingUuid, sizeof(np.pendingUuid), c->uuid);
	copy(np.pendingName, sizeof(np.pendingName), c->name);
	snprintf(msg, sizeof(msg), _("Remove the VPN \"%s\" and its settings?"), c->name);
	WMSetAlertPanelIconName(WMShowAlertPanel(np.scr, np.owner, _("Remove VPN"), msg, _("Remove"), _("Cancel"), NULL,
						 vpn_remove_answer, NULL), "network-vpn-remove");	/* the shield and the red minus */
}

/* --- the lists drawn ------------------------------------------------------------- */

static WMColor *ink(int state, int dim)
{
	if (state & WLDSSelected)
		return WMSelectedTextColor(np.scr);
	return dim ? WMDisabledTextColor(np.scr) : WMTextColor(np.scr);
}

static void text_at(WMPainter *p, WMFont *font, WMColor *color, int x, WMRect *r, const char *s)
{
	WMPaintString(p, font, color, x, r->pos.y + ((int)r->size.height - (int)WMFontHeight(font)) / 2, s,
		      (int)strlen(s));
}

/* right aligned, ending at x; returns where it starts */
static int text_right(WMPainter *p, WMFont *font, WMColor *color, int x, WMRect *r, const char *s)
{
	int w = WMWidthOfString(font, s, (int)strlen(s));

	text_at(p, font, color, x - w, r, s);
	return x - w;
}

/* the signal as four bars, as panels of networks draw it */
static void bars(WMPainter *p, int x, int bottom, int signal, int state)
{
	static const int at[BARS] = { 1, 30, 55, 75 };	/* the signal, in percent, each bar lights at */
	WMColor *on = ink(state, 0), *off = ink(state, 1);
	int i;

	for (i = 0; i < BARS; i++) {
		int h = BAR_MIN_H + BAR_GROW * i;

		WMPaintFillRect(p, signal >= at[i] ? on : off, x + i * (BAR_W + BAR_GAP), bottom - h, BAR_W, (unsigned)h);
	}
	WMReleaseColor(on);
	WMReleaseColor(off);
}

/* a dot: lit (the accent) when connected */
static void dot(WMPainter *p, int x, WMRect *r, int lit, int state)
{
	WMColor *c = lit ? ((state & WLDSSelected) ? WMSelectedTextColor(np.scr) : WMAccentColor(np.scr)) :
		WMDisabledTextColor(np.scr);
	double cy = r->pos.y + r->size.height / 2.0;

	WMPaintCapsule(p, c, x + DOT_R, cy, x + DOT_R, cy, DOT_R);
	WMReleaseColor(c);
}

static void draw_wifi(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	const NetAP *ap = index < np.shown.nap ? &np.shown.ap[index] : NULL;
	WMColor *main, *dim;
	int x = r->pos.x, right = r->pos.x + (int)r->size.width - ROW_INSET;
	char tag[80];

	(void)list;
	(void)text;
	if (ap == NULL)
		return;
	main = ink(state, 0);
	dim = ink(state, 1);
	bars(p, x + ROW_INSET, r->pos.y + (int)r->size.height - ROW_INSET, ap->signal, state);
	text_at(p, ap->inUse ? np.bold : np.font, main, x + SSID_X, r, ap->ssid);
	snprintf(tag, sizeof(tag), "%s%s%s", ap->inUse ? _("Connected") : ap->saved ? _("Saved") : "",
		 (ap->inUse || ap->saved) ? "   " : "",
		 ap->security[0] ? (netconf_is_enterprise(ap->security) ? _("Enterprise") : ap->security) : _("Open"));
	text_right(p, np.small, ap->inUse ? main : dim, right, r, tag);
	WMReleaseColor(main);
	WMReleaseColor(dim);
}

static void draw_wired(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	const NetDevice *d = index < np.nwired ? &np.shown.dev[np.wiredDev[index]] : NULL;
	WMColor *main, *dim;
	int x = r->pos.x, lit;

	(void)list;

	(void)text;
	if (d == NULL)
		return;
	main = ink(state, 0);
	dim = ink(state, 1);
	lit = strncmp(d->state, "connected", 9) == 0;
	dot(p, x + ROW_INSET, r, lit, state);
	text_at(p, np.bold, main, x + NAME_X, r, d->connection[0] ? d->connection : d->name);
	{
		char right[120];

		snprintf(right, sizeof(right), "%s   %s", _(netconf_state_text(d)), d->name);
		text_right(p, np.small, lit ? main : dim, x + (int)r->size.width - ROW_INSET, r, right);
	}
	WMReleaseColor(main);
	WMReleaseColor(dim);
}

static void draw_vpn(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	const NetConn *c = index < np.nvpn ? &np.shown.conn[np.vpnConn[index]] : NULL;
	WMColor *main, *dim;
	int x = r->pos.x;

	(void)list;
	char right[80];

	(void)text;
	if (c == NULL)
		return;
	main = ink(state, 0);
	dim = ink(state, 1);
	dot(p, x + ROW_INSET, r, c->active, state);
	text_at(p, np.bold, main, x + NAME_X, r, c->name);
	snprintf(right, sizeof(right), "%s   %s", c->active ? _("Connected") : _("Off"),
		 strcmp(c->type, "wireguard") == 0 ? "WireGuard" : "VPN");
	text_right(p, np.small, c->active ? main : dim, x + (int)r->size.width - ROW_INSET, r, right);
	WMReleaseColor(main);
	WMReleaseColor(dim);
}

/* --- what is shown --------------------------------------------------------------- */

static const char *const detailNames[DETAIL_ROWS] = {
	N_("IPv4 address"), N_("Gateway"), N_("DNS"), N_("IPv6 address"), N_("Hardware address"), N_("Speed")
};

/* the addresses of iface, or nothing (NULL) */
static void details_show(struct details *dt, const char *iface)
{
	NetDetails d;
	const char *v[DETAIL_ROWS];
	int i;

	if (iface)
		netconf_read_details(&d, iface);
	else
		memset(&d, 0, sizeof(d));
	v[D_IPV4] = d.addr4;
	v[D_GATEWAY] = d.gateway4;
	v[D_DNS] = d.dns;
	v[D_IPV6] = d.addr6;
	v[D_HWADDR] = d.hwaddr;
	v[D_SPEED] = d.speed;
	for (i = 0; i < DETAIL_ROWS; i++) {
		/* a speed only when the device tells one */
		int shown = iface != NULL && (i != D_SPEED || v[i][0]);

		WMSetLabelText(dt->key[i], shown ? _(detailNames[i]) : "");
		WMSetLabelText(dt->value[i], shown ? (v[i][0] ? v[i] : "-") : "");
	}
}

static void show_wifi_info(void)
{
	const NetDevice *dev = wifi_device();
	char text[300];

	if (dev == NULL) {
		WMSetLabelText(np.wifiState, _("No Wi-Fi adapter"));
		details_show(&np.wifiDetails, NULL);
		return;
	}
	if (!np.st.wifiEnabled) {
		WMSetLabelText(np.wifiState, _("Wi-Fi is off"));
		details_show(&np.wifiDetails, NULL);
		return;
	}
	if (strncmp(dev->state, "connected", 9) == 0 && dev->connection[0]) {
		snprintf(text, sizeof(text), _("Connected to %s"), dev->connection);
		WMSetLabelText(np.wifiState, text);
		details_show(&np.wifiDetails, dev->name);
	} else {
		WMSetLabelText(np.wifiState, _(netconf_state_text(dev)));
		details_show(&np.wifiDetails, NULL);
	}
}

static void show_wired_info(void)
{
	const NetDevice *d = selected_wired();

	WMSetLabelText(np.wiredInfo, d == NULL && np.nwired == 0 ? _("No wired adapter") : "");
	details_show(&np.wiredDetails, d ? d->name : NULL);
}

static void show_vpn_info(void)
{
	WMSetLabelText(np.vpnInfo, np.nvpn ? "" :
		       _("No VPN yet. Import an OpenVPN (.ovpn) or WireGuard (.conf) file, "
		       "or make one in Advanced."));
}

static void update_buttons(void)
{
	const NetAP *ap = selected_ap();
	const NetDevice *wd = wifi_device(), *ed = selected_wired();
	const NetConn *vc = selected_vpn();
	int up = np.st.nmRunning, busy = np.job.pid != 0;
	int wifiOn = up && np.st.wifiEnabled && wd;

	if (np.host == NULL)
		return;	/* the page it was in is gone */

	WMSetButtonEnabled(np.radio, up && wd && !busy);
	WMSetButtonEnabled(np.wConnect, wifiOn && ap && !ap->inUse && !busy);
	WMSetButtonEnabled(np.wDisconnect, wifiOn && strncmp(wd->state, "connected", 9) == 0 && !busy);
	WMSetButtonEnabled(np.wForget, up && ap && ap->saved && !busy);
	WMSetButtonEnabled(np.wHidden, wifiOn && !busy);
	WMSetButtonEnabled(np.wRescan, wifiOn && !busy);
	WMSetButtonEnabled(np.eConnect, up && ed && strncmp(ed->state, "connected", 9) != 0 &&
			   strcmp(ed->state, "unavailable") != 0 && !busy);
	WMSetButtonEnabled(np.eDisconnect, up && ed && strncmp(ed->state, "connected", 9) == 0 && !busy);
	WMSetButtonEnabled(np.vConnect, up && vc && !vc->active && !busy);
	WMSetButtonEnabled(np.vDisconnect, up && vc && vc->active && !busy);
	WMSetButtonEnabled(np.vImport, up && !busy);
	WMSetButtonEnabled(np.vRemove, up && vc && !busy);
}

/* the lists again, the same row chosen as before (by its name) */
static void fill_lists(void)
{
	char wifiKey[128] = "", wiredKey[32] = "", vpnKey[40] = "";
	const NetAP *ap = selected_ap();
	const NetDevice *ed = selected_wired();
	const NetConn *vc = selected_vpn();
	int i, row;

	if (ap)
		copy(wifiKey, sizeof(wifiKey), ap->ssid);
	if (ed)
		copy(wiredKey, sizeof(wiredKey), ed->name);
	if (vc)
		copy(vpnKey, sizeof(vpnKey), vc->uuid);
	np.shown = np.st;
	np.haveShown = 1;

	WMClearList(np.wifiList);
	row = -1;
	for (i = 0; i < np.shown.nap; i++) {
		WMAddListItem(np.wifiList, np.shown.ap[i].ssid);
		if (strcmp(np.shown.ap[i].ssid, wifiKey) == 0)
			row = i;
	}
	if (row >= 0)
		WMSelectListItem(np.wifiList, row);

	WMClearList(np.wiredList);
	np.nwired = 0;
	row = -1;
	for (i = 0; i < np.shown.ndev; i++) {
		if (strcmp(np.shown.dev[i].type, "ethernet") != 0)
			continue;
		np.wiredDev[np.nwired] = i;
		WMAddListItem(np.wiredList, np.shown.dev[i].name);
		if (strcmp(np.shown.dev[i].name, wiredKey) == 0 || (wiredKey[0] == 0 && row < 0))
			row = np.nwired;	/* the first one, when none was chosen */
		np.nwired++;
	}
	if (row >= 0)
		WMSelectListItem(np.wiredList, row);

	WMClearList(np.vpnList);
	np.nvpn = 0;
	row = -1;
	for (i = 0; i < np.shown.nconn; i++) {
		if (np.shown.conn[i].kind != NET_CONN_VPN)
			continue;
		np.vpnConn[np.nvpn] = i;
		WMAddListItem(np.vpnList, np.shown.conn[i].name);
		if (strcmp(np.shown.conn[i].uuid, vpnKey) == 0)
			row = np.nvpn;
		np.nvpn++;
	}
	if (row >= 0)
		WMSelectListItem(np.vpnList, row);
}

static void refresh(void)
{
	if (np.host == NULL)
		return;
	netconf_read(&np.st);
	if (!np.haveShown || memcmp(&np.st, &np.shown, sizeof(np.st)) != 0)
		fill_lists();
	update_tabs();
	WMSetButtonSelected(np.radio, np.st.wifiEnabled);
	show_wifi_info();
	show_wired_info();
	show_vpn_info();
	if (!np.st.nmRunning)
		set_status("%s", _("NetworkManager is not running (nmcli did not answer)"));
	else if (!np.st.networking)
		set_status("%s", _("Networking is turned off"));
	update_buttons();
}

static void tick(void *data)
{
	(void)data;
	if (np.job.pid == 0)
		refresh();
}

static void selection_changed(WMWidget *self, void *data)
{
	(void)data;
	if (self == np.wiredList)
		show_wired_info();
	update_buttons();
}

static void close_window(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	if (np.quitOnClose)
		exit(EXIT_SUCCESS);
	if (np.timer) {
		WMDeleteTimerHandler(np.timer);
		np.timer = NULL;
	}
	WMUnmapWidget(np.win);
}

static void advanced(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	launch("nm-connection-editor");
}

/* --- the window ------------------------------------------------------------------ */

static WMButton *button(WMWidget *parent, const char *text, int x, int y, int w, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);

	(void)x;
	(void)y;
	(void)w;
	WMSetButtonText(b, text);
	/* 84 at least, wider when its text needs it (another language) */
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(b)), BUTTON_H);
	WMSetButtonAction(b, action, NULL);
	return b;
}

static WMList *list(WMWidget *parent, int x, int y, int w, int h, WMListDrawProc *draw, WMAction *dbl)
{
	WMList *l = WMCreateList(parent);

	WMMoveWidget(l, x, y);
	WMResizeWidget(l, (unsigned)w, (unsigned)h);
	WMSetListUserDrawProc(l, draw);
	WMSetListUserDrawItemHeight(l, ROW_H);
	WMSetListAction(l, selection_changed, NULL);
	WMSetListDoubleAction(l, dbl, NULL);
	return l;
}

static WMLabel *label(WMWidget *parent, int x, int y, int w, int h, WMFont *font)
{
	WMLabel *l = WMCreateLabel(parent);

	WMMoveWidget(l, x, y);
	WMResizeWidget(l, (unsigned)w, (unsigned)h);
	WMSetLabelWraps(l, True);
	WMSetLabelTextAlignment(l, WALeft);
	if (font)
		WMSetLabelFont(l, font);
	return l;
}

static WMFrame *pages[PAGE_COUNT];

static WMFrame *page(const char *name, int id)
{
	WMFrame *f = WMCreateFrame(np.host);

	pages[id] = f;
	WMSetFrameRelief(f, WRFlat);
	np.tab[id] = WMAddTabViewItemWithView(np.tabs, WMWidgetView(f), id, name);
	np.tabShown[id] = 1;
	np.pageBox[id] = WMCreateColumnBox(f);
	WMSetBoxSpacing(np.pageBox[id], WMDefaultSpacing);
	WMSetBoxBorderWidth(np.pageBox[id], WMDefaultSpacing);
	WMSetViewExpandsToParent(WMWidgetView(np.pageBox[id]), 0, PAGE_INSET, PAGE_INSET, 0);
	WMMapWidget(np.pageBox[id]);
	return f;
}

/*
 * A tab per kind of device there is: Wi-Fi with a Wi-Fi adapter, Ethernet
 * with an Ethernet one (a USB adapter plugged in brings it, taken out it
 * goes), VPN while NetworkManager runs. A tab taken out is kept for later.
 */
static void pages_of(const NetState *st, int want[PAGE_COUNT])
{
	int i;

	/* the adapters NetworkManager has: nothing more */
	want[NETPANEL_WIFI] = want[NETPANEL_WIRED] = 0;
	for (i = 0; i < st->ndev; i++) {
		if (strcmp(st->dev[i].type, "wifi") == 0)
			want[NETPANEL_WIFI] = 1;
		else if (strcmp(st->dev[i].type, "ethernet") == 0)
			want[NETPANEL_WIRED] = 1;
	}
	/* VPNs are NetworkManager's: there while it runs */
	want[NETPANEL_VPN] = st->nmRunning != 0;
}

int netpanel_has(int tab)
{
	static NetState st;
	static int read;
	int want[PAGE_COUNT];

	if (tab < 0 || tab > 2)
		return 0;
	if (!read) {
		netconf_read(&st);
		read = 1;
	}
	pages_of(&st, want);
	return want[tab];
}

static void update_tabs(void)
{
	int want[PAGE_COUNT], id, index = 0;

	if (np.win == NULL)
		return;	/* embedded: the program's tabs choose the pages (netpanel_has) */
	pages_of(&np.st, want);
	for (id = 0; id < PAGE_COUNT; id++) {
		if (want[id] && !np.tabShown[id])
			WMInsertItemInTabView(np.tabs, index, np.tab[id]);
		else if (!want[id] && np.tabShown[id])
			WMRemoveTabViewItem(np.tabs, np.tab[id]);
		np.tabShown[id] = want[id];
		index += want[id];
	}
}

/* the tab of that kind, or the first one when it is not there */
static void select_tab(int id)
{
	if (id >= 0 && id < PAGE_COUNT && np.tabShown[id])
		WMSelectTabViewItem(np.tabs, np.tab[id]);
	else
		WMSelectFirstTabViewItem(np.tabs);
}


static void details_create(struct details *dt, WMWidget *parent, WMBox *into)
{
	int i;
	WMBox *rows = WMCreateColumnBox(into);

	for (i = 0; i < DETAIL_ROWS; i++) {
		int w = WMWidthOfString(np.bold, _(detailNames[i]), (int)strlen(_(detailNames[i]))) + 2 * WMTightSpacing;

		if (w > detailKeyW)
			detailKeyW = w;
	}
	(void)parent;
	WMSetBoxSpacing(rows, 0);
	for (i = 0; i < DETAIL_ROWS; i++) {
		WMBox *row = WMCreateRowBox(rows);

		dt->key[i] = label((WMWidget *)row, 0, 0, 1, 1, np.bold);
		WMSetLabelWraps(dt->key[i], False);
		WMSetWidgetPreferredSize(dt->key[i], (unsigned)detailKeyW, DETAIL_ROW_H);
		WMAddBoxWidget(row, dt->key[i], False, False);
		dt->value[i] = label((WMWidget *)row, 0, 0, 1, 1, np.font);
		WMSetLabelWraps(dt->value[i], False);
		WMSetWidgetPreferredSize(dt->value[i], (unsigned)WMLettersWidth(np.font, STATE_LETTERS), DETAIL_ROW_H);
		WMAddBoxWidget(row, dt->value[i], True, False);
		WMAddBoxWidget(rows, row, False, True);
	}
	WMAddBoxWidget(into, rows, False, True);
}




/*
 * Everything placed for the size of the window, whatever it is (resized,
 * maximized): the lists take the room there is, the buttons stay under
 * them, the addresses at the bottom of each tab, the window's buttons in
 * its bottom right corner.
 */
/* the boxes at the host's size; the Ethernet devices a third of the page or so */
static WMBox *wifiButtons, *wifiRescanRow;	/* the Wi-Fi buttons; Rescan's own row when narrow */
static int rescanAlone;

static void relayout(void)
{
	int H = (int)WMWidgetHeight(np.host);

	if (np.hostBox == NULL)
		return;
	if (np.win)	/* its own window: the devices a third of it or so; in a page: below */
		WMSetWidgetPreferredSize(np.wiredList, (unsigned)WMLettersWidth(np.font, WMListLetters),
					 (unsigned)WMAX(WIRED_LIST_H, H / 3));
	{
		/* Rescan beside the others while the five fit, under them at the right when not */
		WMButton *const all[] = { np.wConnect, np.wDisconnect, np.wForget, np.wHidden, np.wRescan };
		int i, n = (int)(sizeof(all) / sizeof(all[0]));
		int need = (n - 1) * WMCompactSpacing + 2 * WMDefaultSpacing + 2 * PAGE_INSET;
		int alone;

		for (i = 0; i < n; i++)
			need += (int)WMGetWidgetPreferredSize(all[i]).width;
		alone = need > (int)WMWidgetWidth(np.host) - (np.win ? 2 * WMPanelMargin : 0);
		if (alone != rescanAlone) {
			WMRemoveBoxSubview(alone ? wifiButtons : wifiRescanRow, WMWidgetView(np.wRescan));
			WMAddBoxWidget(alone ? wifiRescanRow : wifiButtons, np.wRescan, False, False);
			rescanAlone = alone;
		}
	}
	if (np.win)
		WMRelayoutWindow(np.win);
	WMResizeWidget(np.hostBox, WMWidgetWidth(np.host), (unsigned)H);
	WMRelayoutBox(np.hostBox);
	if (np.win == NULL) {
		/* in another program's page: the three lists as tall as each other, at least
		 * WMConnectionListHeight, growing with the page (maximized: more networks) by the room
		 * the tab that needs the most under its list (Wi-Fi: its buttons, its details) leaves */
		WMList *const lists[] = { np.wifiList, np.wiredList, np.vpnList };
		int k, reserve = 0, h;

		for (k = 0; k < PAGE_COUNT && k < 3; k++)
			if (np.pageBox[k] && lists[k])
				reserve = WMAX(reserve, (int)WMGetWidgetPreferredSize(np.pageBox[k]).height -
							(int)WMGetWidgetPreferredSize(lists[k]).height);
		h = WMAX(WMConnectionListHeight, (int)WMGetTabViewContentSize(np.tabs).height - reserve);
		if (h != (int)WMGetWidgetPreferredSize(np.wifiList).height) {
			for (k = 0; k < 3; k++)
				if (lists[k])
					WMSetWidgetPreferredSize(lists[k],
								 (unsigned)WMLettersWidth(np.font, WMListLetters), (unsigned)h);
			for (k = 0; k < PAGE_COUNT; k++)
				if (np.pageBox[k])
					WMRelayoutBox(np.pageBox[k]);
		}
	}
}

static void window_resized(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	relayout();
}

/* the tabs and the buttons, in the language of the session */
/* a row of buttons, the ones after NULL at the right end */
static WMBox *button_row(WMBox *box, WMButton *const *left, int nleft, WMButton *right)
{
	WMBox *row = WMCreateRowBox(box);
	int i;

	WMSetBoxSpacing(row, WMCompactSpacing);
	for (i = 0; i < nleft; i++)
		WMAddBoxWidget(row, left[i], False, False);
	WMAddBoxSpace(row, 0, True);
	if (right)
		WMAddBoxWidget(row, right, False, False);
	WMAddBoxWidget(box, row, False, True);
	return row;
}

/*
 * In libwings' boxes: the tabs over the status, Advanced and Close; in each
 * tab its rows, the list taking the height, the buttons measured from their
 * texts (any language) under it.
 */
static void create_contents(void)
{
	WMFrame *f;
	WMBox *box, *row, *bottom;
	int m = np.win ? WMPanelMargin : 0;
	/* its own window: the lists take the height there is; in another program's page all as tall */
	unsigned listHeight = np.win ? LIST_ROWS * ROW_H : WMConnectionListHeight;

	if (np.win)
		WMSetWindowTitle(np.win, _("Network Settings"));
	np.hostBox = WMCreateColumnBox(np.host);
	WMSetBoxSpacing(np.hostBox, WMDefaultSpacing);
	WMSetBoxBorderWidth(np.hostBox, (unsigned)m);
	WMSetViewExpandsToParent(WMWidgetView(np.hostBox), 0, 0, 0, np.win ? 0 : 0);
	WMMapWidget(np.hostBox);
	np.tabs = WMCreateTabView(np.hostBox);
	/* inside another program its pages are that program's tabs: netpanel_select */
	if (np.win == NULL)
		WMSetTabViewType(np.tabs, WTNoTabsNoBorder);
	WMSetWidgetPreferredSize(np.tabs, TABS_MIN_W, TABS_MIN_H);
	WMAddBoxWidget(np.hostBox, np.tabs, True, True);

	/* Wi-Fi: the radio, the networks, what to do with the one chosen */
	f = page(_("Wi-Fi"), NETPANEL_WIFI);
	box = np.pageBox[NETPANEL_WIFI];
	row = WMCreateRowBox(box);
	np.radio = WMCreateButton(f, WBTSwitch);
	WMSetButtonText(np.radio, _("Wi-Fi"));
	WMSetButtonAction(np.radio, radio_toggle, NULL);
	WMAddBoxWidget(row, np.radio, False, False);
	np.wifiState = label(f, 0, 0, 1, 1, np.bold);
	WMSetLabelTextAlignment(np.wifiState, WARight);
	WMSetWidgetPreferredSize(np.wifiState, (unsigned)WMLettersWidth(np.font, STATE_LETTERS), 0);
	WMAddBoxWidget(row, np.wifiState, True, True);
	WMAddBoxWidget(box, row, False, True);
	np.wifiList = list(f, 0, 0, 1, 1, draw_wifi, wifi_connect);
	WMSetWidgetPreferredSize(np.wifiList, (unsigned)WMLettersWidth(np.font, WMListLetters), listHeight);
	WMAddBoxWidget(box, np.wifiList, np.win != NULL, True);
	np.wConnect = button(f, _("Connect"), 0, 0, 1, wifi_connect);
	np.wDisconnect = button(f, _("Disconnect"), 0, 0, 1, wifi_disconnect);
	np.wForget = button(f, _("Forget"), 0, 0, 1, wifi_forget);
	np.wHidden = button(f, _("Hidden..."), 0, 0, 1, wifi_hidden);
	np.wRescan = button(f, _("Rescan"), 0, 0, 1, wifi_rescan);
	{
		WMButton *const left[] = { np.wConnect, np.wDisconnect, np.wForget, np.wHidden };

		wifiButtons = button_row(box, left, (int)(sizeof(left) / sizeof(left[0])), np.wRescan);
		/* Rescan's own row, at the right, when the five do not fit side by side (relayout) */
		wifiRescanRow = WMCreateRowBox(box);
		WMAddBoxSpace(wifiRescanRow, 0, True);
		WMAddBoxWidget(box, wifiRescanRow, False, True);
		rescanAlone = 0;
	}
	details_create(&np.wifiDetails, (WMWidget *)f, box);

	/* wired: the devices, connected or not, their addresses */
	f = page(_("Ethernet"), NETPANEL_WIRED);
	box = np.pageBox[NETPANEL_WIRED];
	np.wiredList = list(f, 0, 0, 1, 1, draw_wired, wired_connect);
	WMSetWidgetPreferredSize(np.wiredList, (unsigned)WMLettersWidth(np.font, WMListLetters),
				 np.win ? WIRED_LIST_H : WMConnectionListHeight);
	WMAddBoxWidget(box, np.wiredList, False, True);
	np.eConnect = button(f, _("Connect"), 0, 0, 1, wired_connect);
	np.eDisconnect = button(f, _("Disconnect"), 0, 0, 1, wired_disconnect);
	{
		WMButton *const left[] = { np.eConnect, np.eDisconnect };

		button_row(box, left, 2, NULL);
	}
	np.wiredInfo = label(f, 0, 0, 1, 1, np.font);
	WMSetWidgetPreferredSize(np.wiredInfo, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(box, np.wiredInfo, False, True);
	details_create(&np.wiredDetails, (WMWidget *)f, box);

	/* VPN: NetworkManager's VPNs and WireGuard */
	f = page("VPN", NETPANEL_VPN);
	box = np.pageBox[NETPANEL_VPN];
	np.vpnList = list(f, 0, 0, 1, 1, draw_vpn, vpn_connect);
	WMSetWidgetPreferredSize(np.vpnList, (unsigned)WMLettersWidth(np.font, WMListLetters), listHeight);
	WMAddBoxWidget(box, np.vpnList, np.win != NULL, True);
	np.vConnect = button(f, _("Connect"), 0, 0, 1, vpn_connect);
	np.vDisconnect = button(f, _("Disconnect"), 0, 0, 1, vpn_disconnect);
	np.vImport = button(f, _("Import..."), 0, 0, 1, vpn_import);
	np.vRemove = button(f, _("Remove"), 0, 0, 1, vpn_remove);
	{
		WMButton *const left[] = { np.vConnect, np.vDisconnect, np.vImport, np.vRemove };

		button_row(box, left, (int)(sizeof(left) / sizeof(left[0])), NULL);
	}
	np.vpnInfo = label(f, 0, 0, 1, 1, np.small);
	WMSetWidgetPreferredSize(np.vpnInfo, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(box, np.vpnInfo, False, True);

	/* below: what happens, the connection editor, close */
	bottom = WMCreateRowBox(np.hostBox);
	WMSetBoxSpacing(bottom, WMDefaultSpacing);
	np.status = label((WMWidget *)bottom, 0, 0, 1, 1, np.small);
	WMSetWidgetPreferredSize(np.status, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(bottom, np.status, True, True);
	np.advanced = button((WMWidget *)bottom, _("Advanced..."), 0, 0, 1, advanced);
	WMSetWidgetPreferredSize(np.advanced, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(np.advanced)), BUTTON_H);
	WMSetBalloonTextForView(_("Every setting of every connection (nm-connection-editor)"),
				WMWidgetView(np.advanced));
	WMAddBoxWidget(bottom, np.advanced, False, False);
	np.close = np.win ? button((WMWidget *)bottom, _("Close"), 0, 0, 1, close_window) : NULL;
	if (np.close)
		WMAddBoxWidget(bottom, np.close, False, False);
	WMAddBoxWidget(np.hostBox, bottom, False, True);
	WMSetButtonEnabled(np.advanced, cmd_have("nm-connection-editor"));
	relayout();
}

static void map_contents(void)
{
	int i;

	if (np.win)
		WMRealizeWidget(np.win);	/* inside another program: realized with its page */
	WMMapSubwidgets(np.host);
	for (i = 0; i < PAGE_COUNT; i++)
		WMMapSubwidgets(pages[i]);	/* the tab view maps the page itself */
}

/*
 * Another language saved in WPrefs, or other system fonts (libwings posted it): the
 * same window, its tabs and buttons made again in it; the networks shown again.
 */
static WMHandlerID remakeTimer;

static void remake_contents(void *data)
{
	WMTabViewItem *sel;
	int tab;

	(void)data;
	remakeTimer = NULL;
	if (np.win == NULL)
		return;
	sel = WMGetSelectedTabViewItem(np.tabs);
	tab = sel ? WMGetTabViewItemIdentifier(sel) : NETPANEL_WIFI;
	WMDestroyWidget(np.hostBox);	/* the tabs, their pages, the status and the buttons with it */
	np.hostBox = NULL;
	np.status = NULL;
	create_contents();
	map_contents();
	np.haveShown = 0;	/* the lists filled again */
	refresh();
	select_tab(tab);
}

/* the language and the fonts change together: made again once */
static void texts_changed(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	if (remakeTimer == NULL)
		remakeTimer = WMAddTimerHandler(0, remake_contents, NULL);
}

static void make_fonts(void)
{
	if (np.font)
		return;
	/* the user's text size; the small text a step under it */
	{
		WMFont *sys = WMDefaultSystemFont(np.scr);
		int textSize = WMFontPixelSize(sys);

		WMReleaseFont(sys);
		np.font = WMSystemFontOfSize(np.scr, textSize);
		np.bold = WMBoldSystemFontOfSize(np.scr, textSize);
		np.small = WMSystemFontOfSize(np.scr, textSize - SMALLER_TEXT);
	}
}

static void create_window(void)
{
	make_fonts();
	np.win = WMCreateWindow(np.scr, "WayNetSettings");
	np.owner = np.win;
	np.host = (WMWidget *)np.win;
	WMResizeWidget(np.win, WIN_W, WIN_H);
	WMSetWindowMinSize(np.win, WIN_W, WIN_H);	/* larger as wanted: maximized, everything follows */
	WMSetWindowCloseAction(np.win, close_window, NULL);
	create_contents();
	WMSetViewNotifySizeChanges(WMWidgetView(np.win), True);
	WMAddNotificationObserver(window_resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(np.win));
	WMAddNotificationObserver(texts_changed, &np, WMLanguageDidChangeNotification, NULL);
	WMAddNotificationObserver(texts_changed, &np, WMSystemFontsDidChangeNotification, NULL);
	map_contents();
}

void netpanel_show(WMScreen *scr, int tab, int quit_on_close)
{
	np.scr = scr;
	np.quitOnClose = quit_on_close;
	if (np.win == NULL)
		create_window();
	refresh();
	select_tab(tab);
	/* the networks in reach now, looked for when the settings open */
	if (np.st.wifiEnabled && wifi_device() && np.job.pid == 0)
		wifi_rescan(NULL, NULL);
	np.scanned = 1;
	WMMapWidget(np.win);
	WMRaiseWidget(np.win);
	if (np.timer == NULL)
		np.timer = WMAddPersistentTimerHandler(REFRESH_MS, tick, NULL);
}

/* one window at a time: a second waynetwork --settings leaves (launched twice) */
static int single_instance(void)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[512];
	int fd;

	snprintf(path, sizeof(path), "%s/waynetwork-settings.lock", dir && *dir ? dir : "/tmp");
	fd = open(path, O_RDWR | O_CREAT, 0600);
	if (fd < 0)
		return 1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	return lockf(fd, F_TLOCK, 0) == 0;	/* kept open (and locked) while it runs */
}

int netpanel_main(int argc, char **argv)
{
	WMScreen *scr;
	int tab = NETPANEL_WIFI, i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "wired") == 0 || strcmp(argv[i], "ethernet") == 0)
			tab = NETPANEL_WIRED;
		else if (strcmp(argv[i], "vpn") == 0)
			tab = NETPANEL_VPN;
	}
	if (!single_instance()) {
		fprintf(stderr, "waynetwork: the Network Settings are open already\n");
		return EXIT_SUCCESS;
	}
	signal(SIGPIPE, SIG_IGN);
	WMInitializeApplication("WayNetSettings", &argc, argv);
	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fprintf(stderr, "waynetwork: cannot open the display\n");
		return EXIT_FAILURE;
	}
	/* a dockapp's settings: the tabs of the preferences (WPrefs) */
	WMSetDefaultTabViewType(scr, WTTopTabsUnderline);
	netpanel_show(scr, tab, 1);
	WMScreenMainLoop(scr);
	return EXIT_SUCCESS;
}

/* --- inside another program (a page of WPrefs) ------------------------------------ */

void netpanel_embed(WMScreen *scr, WMWindow *owner, WMWidget *host)
{
	if (np.win)
		return;	/* the window of its own is open in this program */
	np.scr = scr;
	np.owner = owner;
	np.host = host;
	np.quitOnClose = 0;
	np.haveShown = 0;
	np.scanned = 0;
	make_fonts();
	create_contents();
	map_contents();
}

void netpanel_select(int tab)
{
	if (np.host && !np.win)
		select_tab(tab);
}

void netpanel_layout(void)
{
	if (np.host && !np.win)
		relayout();
}

void netpanel_active(int on)
{
	if (np.host == NULL || np.win)
		return;
	if (!on) {
		if (np.timer) {
			WMDeleteTimerHandler(np.timer);
			np.timer = NULL;
		}
		return;
	}
	refresh();
	if (!np.scanned && np.st.wifiEnabled && wifi_device() && np.job.pid == 0) {
		wifi_rescan(NULL, NULL);
		np.scanned = 1;
	}
	if (np.timer == NULL)
		np.timer = WMAddPersistentTimerHandler(REFRESH_MS, tick, NULL);
}

void netpanel_release(void)
{
	if (np.win)
		return;
	netpanel_active(0);
	if (np.scanTimer) {
		WMDeleteTimerHandler(np.scanTimer);
		np.scanTimer = NULL;
	}
	np.host = NULL;
	np.tabs = NULL;
	np.status = NULL;
	np.advanced = NULL;
	np.wifiList = np.wiredList = np.vpnList = NULL;
}
