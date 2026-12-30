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
#include "servicewatch.h"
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
#define REST_MS 4000	/* NetworkManager read again when it says something changed, no sooner than this after the last time */
#define WPA_POLL_MS 2000	/* wpa_supplicant tells nobody but its own clients: read again this often while shown */
#define WPA_WAIT_POLLS 15	/* a connection it goes on with: so many readings to get there */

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
	WMButton *wConnect, *wDisconnect, *wForget, *wHidden, *wEdit, *wRescan;
	struct details wifiDetails;

	/* wired */
	WMList *wiredList;
	WMLabel *wiredInfo;	/* "No wired adapter" */
	struct details wiredDetails;
	WMButton *eConnect, *eDisconnect, *eEdit;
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
	W_ServiceWatch *watch;	/* NetworkManager, while the panel is shown */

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
	char pendingSecurity[48];

	/* wpa_supplicant: read again while shown; the network it was asked to join, watched */
	WMHandlerID pollTimer;
	int following;
	char wpaId[16];
	int wpaWait;
	int wpaUnsaved;	/* that network not kept in wpa_supplicant.conf (no update_config=1): said once it is on */
} np;

/* Edit: the settings of a saved connection, in a panel over the window */
static struct {
	WMWindow *win;	/* NULL when closed */
	WMButton *autoconnect;
	WMPopUpButton *method;
	WMTextField *address, *gateway, *dns, *password;	/* password NULL without one to change */
	WMLabel *info;
	char uuid[40], name[128];
	NetProfile was, now;
	char newPassword[132];	/* until the rest is saved */
	int ipChanged;
} ed;

static void refresh(void);
static void update_buttons(void);
static void update_tabs(void);

/* --- small things ---------------------------------------------------------- */

static void copy(char *dst, size_t size, const char *src)
{
	if (dst != src)	/* what is pending asked again: snprintf may not copy onto itself */
		snprintf(dst, size, "%s", src ? src : "");
}

static void set_status(const char *fmt, const char *arg)
{
	char text[300];

	snprintf(text, sizeof(text), fmt, arg ? arg : "");
	if (np.status)
		WMSetLabelText(np.status, text);
}

/* wpa_supplicant, not NetworkManager: its socket answers at once, what it does after is read again */
static int wpa(void)
{
	return np.st.backend == NET_BACKEND_WPA;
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
static void saved_connect(void);

static void unanswered_answer(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result == WAPRDefault)
		saved_connect();
	else if (result == WAPROther)
		ask_wifi_password(np.pendingName, np.pendingUuid, np.pendingHidden);
}

/*
 * A saved network that did not get there. NetworkManager says "Secrets were
 * required" whenever the keys were not agreed on, for a wrong password as for
 * an access point that let us in and then said nothing (after a suspend, a
 * router of its own stuck): the password kept may well be right, so another
 * one is asked only when the person says so.
 */
static void saved_unanswered(void)
{
	char msg[400];

	snprintf(msg, sizeof(msg), _("\"%s\" did not finish connecting. The access point may have stopped answering "
				     "(restarting it helps), or its password may have changed."), np.pendingName);
	set_status(_("Could not connect: %s"), _("the network did not answer"));
	WMSetAlertPanelIconName(WMShowAlertPanel(np.scr, np.owner, _("Wi-Fi Network"), msg, _("Try Again"), _("Cancel"),
						 _("Change Password..."), unanswered_answer, NULL),
				"network-wireless-encrypted");
}

static void connected_done(int status, char *out, void *data)
{
	char why[200];

	(void)data;
	if (status == 0) {
		set_status(_("Connected to %s"), np.pendingName);
		return;
	}
	if (needs_secrets(out) && np.pendingSsid[0] && np.pendingUuid[0]) {
		saved_unanswered();
		return;
	}
	/* a new network that wants its password */
	if (needs_secrets(out) && np.pendingSsid[0]) {
		set_status(_("%s asks for its password"), np.pendingSsid);
		ask_wifi_password(np.pendingSsid, np.pendingUuid, np.pendingHidden);
		return;
	}
	error_text(why, sizeof(why), out);
	set_status(_("Could not connect: %s"), why);
}

/*
 * wpa_supplicant joins a network: the saved one uuid (its id), else a new one
 * of ssid. It answers at once and goes on by itself: whether it got there,
 * or turned the network off for a wrong password, the readings tell
 * (wpa_watch).
 */
static void stuck_status(void)
{
	const NetDevice *dev = wifi_device();

	set_status(_("wpa_supplicant cannot look for networks (its scan is stuck): it joins no other until "
		     "restarted, as root: service netif restart %s"), dev ? dev->name : "wlan0");
}

static void wpa_join(const char *ssid, const char *uuid, const char *password, int hidden)
{
	const NetDevice *dev = wifi_device();
	char why[200];
	int r;

	/* stuck, it would leave the network it is on and find no other: the one there is kept */
	if (np.st.scanStuck && dev && strcmp(dev->state, "connected") == 0) {
		stuck_status();
		return;
	}
	if (ssid != np.pendingName)
		copy(np.pendingName, sizeof(np.pendingName), ssid);
	np.pendingSsid[0] = 0;	/* asked once: a wrong one is said, not asked again at once */
	copy(np.wpaId, sizeof(np.wpaId), uuid ? uuid : "");
	r = netconf_wpa_connect(dev ? dev->name : "", np.wpaId, sizeof(np.wpaId), np.pendingName, np.pendingSecurity,
				password, hidden, why, sizeof(why));
	np.wpaWait = 0;
	if (r == 0) {
		set_status(_("Could not connect: %s"), _(why));
		refresh();
		return;
	}
	np.wpaWait = WPA_WAIT_POLLS;
	np.wpaUnsaved = r == 2;
	refresh();
	if (r == 2)
		set_status(_("Connecting to %s (not kept: wpa_supplicant.conf needs update_config=1)"), np.pendingName);
	else
		set_status(_("Connecting to %s"), np.pendingName);
}

/* after a reading: the network wpa_supplicant was asked to join, there or given up on */
static void wpa_watch(void)
{
	const NetDevice *dev = wifi_device();
	int i;

	if (np.wpaWait <= 0 || !wpa())
		return;
	for (i = 0; i < np.st.nconn; i++) {
		const NetConn *c = &np.st.conn[i];

		if (strcmp(c->uuid, np.wpaId) != 0)
			continue;
		if (c->active && dev && strcmp(dev->state, "connected") == 0) {
			np.wpaWait = 0;
			/* on it, but gone at the next start of wpa_supplicant: not said only while connecting */
			if (np.wpaUnsaved)
				set_status(_("Connected to %s (not kept: wpa_supplicant.conf needs update_config=1)"),
					   np.pendingName);
			else
				set_status(_("Connected to %s"), np.pendingName);
			return;
		}
		if (c->failed) {
			/* turned off for a while: the password was wrong (or the network did not answer) */
			np.wpaWait = 0;
			set_status(_("%s asks for its password"), np.pendingName);
			ask_wifi_password(np.pendingName, np.wpaId, 0);
			return;
		}
	}
	if (--np.wpaWait == 0) {
		if (np.st.scanStuck)
			stuck_status();
		else
			set_status(_("Could not connect: %s"), _("the network did not answer"));
	}
}

static void connect_with_password(const char *ssid, const char *uuid, const char *password, int hidden)
{
	const NetDevice *dev = wifi_device();
	const char *args[16];
	int n = 0;

	if (wpa()) {
		/* a hidden one: its kind of key is not known, a password says WPA */
		if (hidden)
			copy(np.pendingSecurity, sizeof(np.pendingSecurity), password && *password ? "WPA2" : "");
		wpa_join(ssid, uuid, password, hidden);
		return;
	}

	/* ssid may be np.pendingSsid, emptied below: nmcli was given "" for the name
	 * ("No network with SSID '' found") */
	if (ssid != np.pendingName)
		copy(np.pendingName, sizeof(np.pendingName), ssid);
	ssid = np.pendingName;
	np.pendingSsid[0] = 0;	/* asked once: a wrong one is said, not asked again at once */
	if (uuid && *uuid) {
		/* saved: its password changed, kept in the connection (it is not asked again) */
		const char *problem = netconf_password_problem(strstr(np.pendingSecurity, "WPA3") ? "sae" : "wpa-psk",
							       password ? password : "");

		if (problem || !netconf_set_wifi_password(uuid, password)) {
			set_status(_("Could not save the password: %s"),
				   problem ? _(problem) : _("NetworkManager did not keep it"));
			return;
		}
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
	if (panel) {
		WMSetInputPanelSecret(panel, True);
		/* the waves and the padlock (the Waymaker icons have it) */
		(void)(WMSetInputPanelIconName(panel, "network-wireless-encrypted") ||
		       WMSetInputPanelIconName(panel, "dialog-password"));
	}
}

static void advanced_answer(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result == WAPRDefault)
		launch("nm-connection-editor");
}

/* the saved network np.pendingUuid, with what NetworkManager keeps of it */
static void saved_connect(void)
{
	const NetDevice *dev = wifi_device();
	const char *args[] = { "connection", "up", "uuid", np.pendingUuid, dev ? "ifname" : NULL, dev ? dev->name : NULL,
			       NULL };

	job_start(_("Connecting to %s"), np.pendingName, args, connected_done);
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
	copy(np.pendingSecurity, sizeof(np.pendingSecurity), ap->security);
	np.pendingHidden = 0;
	if (wpa() && (ap->saved || ap->security[0] == 0)) {
		wpa_join(ap->ssid, ap->saved ? ap->uuid : "", NULL, 0);
		return;
	}
	if (ap->saved) {
		saved_connect();
		return;
	}
	if (netconf_is_enterprise(ap->security)) {
		/* a user name, a certificate: the connection editor asks them */
		WMSetAlertPanelIconName(WMShowAlertPanel(np.scr, np.owner, _("Enterprise Network"),
							 wpa() ? _("This network needs a user name and a certificate (WPA 802.1X). "
							 "Set it up in wpa_supplicant's file, /etc/wpa_supplicant.conf.") :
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
	if (dev && wpa()) {
		char why[200];

		np.wpaWait = 0;
		if (netconf_wpa_command(dev->name, "disconnect", why, sizeof(why)))
			set_status("%s", _("Done"));
		else
			set_status(_("It did not work: %s"), _(why));
		refresh();
	} else if (dev) {
		job_start(_("Disconnecting %s"), dev->connection, args, simple_done);
	}
}

static void forget_answer(WMAlertPanel *panel, int result, void *data)
{
	const char *args[] = { "connection", "delete", "uuid", np.pendingUuid, NULL };

	(void)panel;
	(void)data;
	if (result != WAPRDefault || np.pendingUuid[0] == 0)
		return;
	if (wpa()) {
		const NetDevice *dev = wifi_device();
		char why[200];

		if (netconf_wpa_forget(dev ? dev->name : "", np.pendingUuid, why, sizeof(why)))
			set_status("%s", _("Done"));
		else
			set_status(_("It did not work: %s"), _(why));
		refresh();
		return;
	}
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
	if (pw) {
		WMSetInputPanelSecret(pw, True);
		(void)(WMSetInputPanelIconName(pw, "network-wireless-encrypted") ||
		       WMSetInputPanelIconName(pw, "dialog-password"));
	}
}

static void wifi_hidden(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	WMSetInputPanelIconName(WMShowInputPanel(np.scr, np.owner, _("Hidden Network"),
						 _("The name (SSID) of the hidden network:"), "", _("Next"), _("Cancel"),
						 hidden_name_done, NULL), "network-wireless");
}

static void scan_done(int status, char *out, void *data)
{
	simple_done(status, out, data);
	if (status == 0)
		set_status("%s", _("Looking for networks..."));	/* NetworkManager tells when they come */
}

static void wifi_rescan(WMWidget *self, void *data)
{
	const char *args[] = { "device", "wifi", "rescan", NULL };

	(void)self;
	(void)data;
	if (wpa()) {
		const NetDevice *dev = wifi_device();
		char why[200];

		/* what it finds comes in the next readings */
		if (dev && netconf_wpa_command(dev->name, "scan", why, sizeof(why)))
			set_status("%s", _("Looking for networks..."));
		else if (dev)
			set_status(_("It did not work: %s"), _(why));
		return;
	}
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

/* --- the settings of a saved connection ------------------------------------------ */

enum { METHOD_AUTO, METHOD_MANUAL, METHOD_OTHER };	/* the items of the pop-up button */

/* the saved connection of a wired device: the one on it, else the only one there is */
static const NetConn *wired_conn(const NetDevice *d)
{
	const NetConn *only = NULL;
	int i, n = 0;

	if (d == NULL)
		return NULL;
	for (i = 0; i < np.shown.nconn; i++) {
		const NetConn *c = &np.shown.conn[i];

		if (c->kind != NET_CONN_ETHERNET)
			continue;
		if (c->active && strcmp(c->device, d->name) == 0)
			return c;
		if (!c->active) {
			only = c;
			n++;
		}
	}
	return n == 1 ? only : NULL;
}

static void edit_close(void *data)
{
	(void)data;
	memset(ed.newPassword, 0, sizeof(ed.newPassword));
	if (ed.win)
		WMDestroyWidget(ed.win);
	ed.win = NULL;
}

/* from a button of the panel itself: closed once its action is over */
static void edit_cancel(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	WMAddTimerHandler(0, edit_close, NULL);
}

static void edit_info(const char *text)
{
	if (ed.win == NULL) {
		set_status("%s", text);
		return;
	}
	WMSetLabelText(ed.info, text);
	WMRelayoutWindow(ed.win);
}

/* the fixed addresses are typed only when they are fixed */
static void edit_method_changed(WMWidget *self, void *data)
{
	int manual = WMGetPopUpButtonSelectedItem(ed.method) == METHOD_MANUAL;

	(void)self;
	(void)data;
	WMSetTextFieldEditable(ed.address, manual);
	WMSetTextFieldEditable(ed.gateway, manual);
}

static void edit_applied(int status, char *out, void *data)
{
	char why[200];

	(void)data;
	if (status == 0) {
		set_status("%s", _("Done"));
		return;
	}
	error_text(why, sizeof(why), out);
	set_status(_("Saved, but not in use until it connects again: %s"), why);
}

/* the settings are saved: the password, then in use at once when the connection is on */
static void edit_saved(void)
{
	const char *device = NULL;
	int i, password = ed.newPassword[0] != 0;

	if (password && !netconf_set_wifi_password(ed.uuid, ed.newPassword)) {
		memset(ed.newPassword, 0, sizeof(ed.newPassword));
		ed.was = ed.now;	/* the rest is saved already */
		edit_info(_("NetworkManager did not keep the password."));
		return;
	}
	memset(ed.newPassword, 0, sizeof(ed.newPassword));
	WMAddTimerHandler(0, edit_close, NULL);	/* its Save button may be what called */
	for (i = 0; i < np.st.nconn; i++)
		if (np.st.conn[i].active && strcmp(np.st.conn[i].uuid, ed.uuid) == 0)
			device = np.st.conn[i].device;
	if (device && *device && ed.ipChanged) {
		/* in place, without leaving the network; a new password needs it joined again */
		const char *reapply[] = { "device", "reapply", device, NULL };
		const char *up[] = { "connection", "up", "uuid", ed.uuid, NULL };

		job_start(_("Applying the settings of %s"), ed.name, password ? up : reapply, edit_applied);
		return;
	}
	set_status(device && password ? _("Saved: the password is used the next time it connects") : _("Done"), NULL);
}

static void edit_modified(int status, char *out, void *data)
{
	char why[200], text[260];

	(void)data;
	if (status == 0) {
		edit_saved();
		return;
	}
	memset(ed.newPassword, 0, sizeof(ed.newPassword));
	error_text(why, sizeof(why), out);
	snprintf(text, sizeof(text), _("It did not work: %s"), why);
	edit_info(text);
}

/* a list field into out: as it was when nobody touched it (it may have what is not typed here) */
static int edit_list(WMTextField *field, char *out, size_t size, const char *was, int with_prefix)
{
	char *text = WMGetTextFieldText(field);
	int n = 1;

	if (text && strcmp(text, was) == 0)
		copy(out, size, was);
	else
		n = netconf_ipv4_list(out, size, text, with_prefix);
	wfree(text);
	return n;
}

static void edit_save(WMWidget *self, void *data)
{
	const char *args[NET_PROFILE_ARGS];
	const char *problem = NULL;
	int method = WMGetPopUpButtonSelectedItem(ed.method);

	(void)self;
	(void)data;
	if (cmdjob_busy()) {
		edit_info(_("Wait: another change is being made."));
		return;
	}
	ed.now = ed.was;
	ed.now.autoconnect = WMGetButtonSelected(ed.autoconnect) == 1;
	if (method != METHOD_OTHER)
		copy(ed.now.method, sizeof(ed.now.method), method == METHOD_MANUAL ? "manual" : "auto");
	if (method == METHOD_MANUAL) {
		if (edit_list(ed.address, ed.now.address, sizeof(ed.now.address), ed.was.address, 1) < 1 ||
		    ed.now.address[0] == 0)
			problem = _("Type the address with its mask, as 192.168.0.10/24.");
		else if (edit_list(ed.gateway, ed.now.gateway, sizeof(ed.now.gateway), ed.was.gateway, 0) < 0 ||
			 strchr(ed.now.gateway, ','))
			problem = _("The gateway is one address, as 192.168.0.1.");
	}
	if (problem == NULL && edit_list(ed.dns, ed.now.dns, sizeof(ed.now.dns), ed.was.dns, 0) < 0)
		problem = _("The DNS servers are addresses, as 1.1.1.1, 8.8.8.8.");
	if (problem == NULL && ed.password) {
		char *text = WMGetTextFieldText(ed.password);

		if (text && *text) {
			const char *why = netconf_password_problem(ed.was.keyMgmt, text);

			if (why)
				problem = _(why);
			else
				copy(ed.newPassword, sizeof(ed.newPassword), text);
		}
		if (text)
			memset(text, 0, strlen(text));
		wfree(text);
	}
	if (problem) {
		edit_info(problem);
		return;
	}
	ed.ipChanged = strcmp(ed.was.method, ed.now.method) != 0 || strcmp(ed.was.address, ed.now.address) != 0 ||
		       strcmp(ed.was.gateway, ed.now.gateway) != 0 || strcmp(ed.was.dns, ed.now.dns) != 0;
	if (netconf_profile_args(args, ed.uuid, &ed.was, &ed.now) == 0)
		edit_saved();	/* the password alone, or nothing */
	else if (!job_start(_("Saving %s"), ed.name, args, edit_modified))
		memset(ed.newPassword, 0, sizeof(ed.newPassword));
}

static WMTextField *edit_field(WMBox *box, const char *name, const char *text)
{
	WMTextField *f = WMCreateTextField(box);

	WMSetTextFieldText(f, text);
	WMAddFormRow(box, name, f, True);
	return f;
}

static void edit_open(const char *uuid, const char *name)
{
	WMBox *box;
	char title[200];
	int method;

	edit_close(NULL);
	memset(&ed, 0, sizeof(ed));
	copy(ed.uuid, sizeof(ed.uuid), uuid);
	copy(ed.name, sizeof(ed.name), name);
	if (!netconf_read_profile(&ed.was, uuid)) {
		set_status(_("Could not read the settings of %s"), name);
		return;
	}
	ed.win = WMCreatePanelForWindow(np.owner, "connectionSettings");
	snprintf(title, sizeof(title), _("Settings of %s"), name);
	WMSetWindowTitle(ed.win, title);
	box = WMCreateWindowBox(ed.win);
	ed.autoconnect = WMCreateButton(box, WBTSlideSwitch);
	WMSetButtonText(ed.autoconnect, _("Connect automatically"));
	WMSetButtonSelected(ed.autoconnect, ed.was.autoconnect);
	WMAddBoxWidget(box, ed.autoconnect, False, True);
	/* only a network with a password of its own (not open, WEP or 802.1X) */
	if (strcmp(ed.was.keyMgmt, "wpa-psk") == 0 || strcmp(ed.was.keyMgmt, "sae") == 0) {
		ed.password = edit_field(box, _("New password"), "");
		WMSetTextFieldSecure(ed.password, True);
		WMSetTextFieldPlaceholder(ed.password, _("Not changed"));
	}
	ed.method = WMCreatePopUpButton(box);
	WMAddPopUpButtonItem(ed.method, _("Automatic (DHCP)"));
	WMAddPopUpButtonItem(ed.method, _("Fixed address"));
	method = strcmp(ed.was.method, "manual") == 0 ? METHOD_MANUAL :
		strcmp(ed.was.method, "auto") == 0 ? METHOD_AUTO : METHOD_OTHER;
	if (method == METHOD_OTHER)	/* shared, disabled: kept, by NetworkManager's name */
		WMAddPopUpButtonItem(ed.method, ed.was.method);
	WMSetPopUpButtonSelectedItem(ed.method, method);
	WMSetPopUpButtonAction(ed.method, edit_method_changed, NULL);
	WMAddFormRow(box, "IPv4", ed.method, True);
	ed.address = edit_field(box, _("IPv4 address"), ed.was.address);
	WMSetTextFieldPlaceholder(ed.address, "192.168.0.10/24");
	ed.gateway = edit_field(box, _("Gateway"), ed.was.gateway);
	ed.dns = edit_field(box, _("DNS"), ed.was.dns);
	WMSetTextFieldPlaceholder(ed.dns, _("From the network"));
	WMSetTextFieldNextTextField(ed.address, ed.gateway);
	WMSetTextFieldNextTextField(ed.gateway, ed.dns);
	ed.info = WMCreateLabel(box);
	WMSetLabelWraps(ed.info, True);
	WMAddBoxWidget(box, ed.info, False, True);
	WMAddDialogButtons(box, _("Cancel"), edit_cancel, _("Save"), edit_save, NULL);
	WMSetWindowCloseAction(ed.win, edit_cancel, NULL);
	edit_method_changed(NULL, NULL);
	WMRealizeWidget(ed.win);
	WMMapSubwidgets(ed.win);
	WMMapWidget(ed.win);
}

static void wifi_edit(WMWidget *self, void *data)
{
	const NetAP *ap = selected_ap();

	(void)self;
	(void)data;
	if (ap && ap->saved)
		edit_open(ap->uuid, ap->ssid);
}

static void wired_edit(WMWidget *self, void *data)
{
	const NetConn *c = wired_conn(selected_wired());

	(void)self;
	(void)data;
	if (c)
		edit_open(c->uuid, c->name);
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
		if (panel) {
			WMSetInputPanelSecret(panel, True);
			/* the shield and the padlock */
			(void)(WMSetInputPanelIconName(panel, "network-vpn") ||
			       WMSetInputPanelIconName(panel, "dialog-password"));
		}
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

	WMSetLabelText(np.wiredInfo, d == NULL && np.nwired == 0 ? _("No wired adapter") :
		       wpa() ? _("The wired connections are the system's to set up (/etc/rc.conf).") : "");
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
	const NetDevice *wd = wifi_device(), *wired = selected_wired();
	const NetConn *vc = selected_vpn();
	int up = np.st.backend != NET_BACKEND_NONE, busy = np.job.pid != 0;
	int wifiOn = up && np.st.wifiEnabled && wd;
	/* without NetworkManager the radio and the wired devices are the system's (rc.conf, root) */
	int nm = np.st.backend == NET_BACKEND_NM;
	static int editor = -1;

	if (editor < 0)
		editor = cmd_have("nm-connection-editor");

	if (np.host == NULL)
		return;	/* the page it was in is gone */

	WMSetButtonEnabled(np.radio, nm && wd && !busy);
	WMSetButtonEnabled(np.wConnect, wifiOn && ap && !ap->inUse && !busy);
	WMSetButtonEnabled(np.wDisconnect, wifiOn && strncmp(wd->state, "connected", 9) == 0 && !busy);
	WMSetButtonEnabled(np.wForget, up && ap && ap->saved && !busy);
	WMSetButtonEnabled(np.wHidden, wifiOn && !busy);
	WMSetButtonEnabled(np.wRescan, wifiOn && !busy);
	WMSetButtonEnabled(np.wEdit, nm && ap && ap->saved && !busy);
	WMSetButtonEnabled(np.eEdit, nm && wired_conn(wired) != NULL && !busy);
	WMSetButtonEnabled(np.eConnect, nm && wired && strncmp(wired->state, "connected", 9) != 0 &&
			   strcmp(wired->state, "unavailable") != 0 && !busy);
	WMSetButtonEnabled(np.eDisconnect, nm && wired && strncmp(wired->state, "connected", 9) == 0 && !busy);
	WMSetButtonEnabled(np.vConnect, up && vc && !vc->active && !busy);
	WMSetButtonEnabled(np.vDisconnect, up && vc && vc->active && !busy);
	WMSetButtonEnabled(np.vImport, up && !busy);
	WMSetButtonEnabled(np.vRemove, up && vc && !busy);
	WMSetButtonEnabled(np.advanced, nm && editor);
}

/*
 * The lists again, the same row chosen as before and the same scroll
 * (WMBeginListUpdate): a network and a device known by their names, a VPN by
 * its uuid (two of them may have one name).
 */
static void fill_lists(void)
{
	Bool wiredChosen = selected_wired() != NULL;
	int i;

	np.shown = np.st;
	np.haveShown = 1;

	WMBeginListUpdate(np.wifiList);
	WMClearList(np.wifiList);
	for (i = 0; i < np.shown.nap; i++)
		WMAddListItem(np.wifiList, np.shown.ap[i].ssid);
	WMEndListUpdate(np.wifiList);

	WMBeginListUpdate(np.wiredList);
	WMClearList(np.wiredList);
	np.nwired = 0;
	for (i = 0; i < np.shown.ndev; i++) {
		if (strcmp(np.shown.dev[i].type, "ethernet") != 0)
			continue;
		np.wiredDev[np.nwired++] = i;
		WMAddListItem(np.wiredList, np.shown.dev[i].name);
	}
	WMEndListUpdate(np.wiredList);
	if (!wiredChosen && np.nwired > 0)
		WMSelectListItem(np.wiredList, 0);	/* the first one, when none was chosen */

	WMBeginListUpdate(np.vpnList);
	WMClearList(np.vpnList);
	np.nvpn = 0;
	for (i = 0; i < np.shown.nconn; i++) {
		if (np.shown.conn[i].kind != NET_CONN_VPN)
			continue;
		np.vpnConn[np.nvpn++] = i;
		WMSetListItemKey(WMAddListItem(np.vpnList, np.shown.conn[i].name), np.shown.conn[i].uuid);
	}
	WMEndListUpdate(np.vpnList);
}

static void poll_tick(void *data);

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
	if (np.st.backend == NET_BACKEND_NONE) {
		char iface[32];

		if (netconf_wpa_iface(iface, sizeof(iface)))
			set_status("%s", _("wpa_supplicant does not answer: its control socket is not this user's to use "
					   "(ctrl_interface_group)"));
		else
#ifdef __linux__
			set_status("%s", _("NetworkManager is not running (nmcli did not answer)"));
#else
			set_status("%s", _("wpa_supplicant is not running (no Wi-Fi set up in /etc/rc.conf)"));
#endif
	} else if (!np.st.networking) {
		set_status("%s", _("Networking is turned off"));
	} else if (wpa() && np.st.scanStuck && np.wpaWait == 0 && wifi_device() &&
		   strcmp(wifi_device()->state, "connected") != 0) {
		stuck_status();
	}
	update_buttons();
	wpa_watch();
	/* wpa_supplicant: read again while shown */
	if (np.following && wpa() && np.pollTimer == NULL)
		np.pollTimer = WMAddTimerHandler(WPA_POLL_MS, poll_tick, NULL);
}

static void poll_tick(void *data)
{
	(void)data;
	np.pollTimer = NULL;
	if (np.following && np.job.pid == 0)
		refresh();
}

static void service_changed(void *data)
{
	(void)data;
	if (np.job.pid == 0)	/* else read when the job ends */
		refresh();
}

static void follow_service(int on)
{
	np.following = on;
	if (!on) {
		W_UnwatchService(np.watch);
		np.watch = NULL;
		if (np.pollTimer)
			WMDeleteTimerHandler(np.pollTimer);
		np.pollTimer = NULL;
	} else if (np.watch == NULL) {
		np.watch = W_WatchService("org.freedesktop.NetworkManager", REST_MS, service_changed, NULL);
	}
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
	follow_service(0);
	WMUnmapWidget(np.win);
}

static void advanced(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	launch("nm-connection-editor");
}

/* --- the window ------------------------------------------------------------------ */

static WMButton *button(WMWidget *parent, const char *text, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);

	WMSetButtonText(b, text);
	/* 84 at least, wider when its text needs it (another language) */
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(b)), BUTTON_H);
	WMSetButtonAction(b, action, NULL);
	return b;
}

static WMList *list(WMWidget *parent, WMListDrawProc *draw, WMAction *dbl)
{
	WMList *l = WMCreateList(parent);

	WMSetListUserDrawProc(l, draw);
	WMSetListUserDrawItemHeight(l, ROW_H);
	WMSetListAction(l, selection_changed, NULL);
	WMSetListDoubleAction(l, dbl, NULL);
	return l;
}

static WMLabel *label(WMWidget *parent, WMFont *font)
{
	WMLabel *l = WMCreateLabel(parent);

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

		dt->key[i] = label((WMWidget *)row, np.bold);
		WMSetLabelWraps(dt->key[i], False);
		WMSetWidgetPreferredSize(dt->key[i], (unsigned)detailKeyW, DETAIL_ROW_H);
		WMAddBoxWidget(row, dt->key[i], False, False);
		dt->value[i] = label((WMWidget *)row, np.font);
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
static WMBox *wifiButtons, *wifiRescanRow;	/* the Wi-Fi buttons; Edit's and Rescan's own row when narrow */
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
		/* Edit and Rescan beside the others while the six fit, under them at the right when not */
		WMButton *const all[] = { np.wConnect, np.wDisconnect, np.wForget, np.wHidden, np.wEdit, np.wRescan };
		int i, n = (int)(sizeof(all) / sizeof(all[0]));
		int need = (n - 1) * WMCompactSpacing + 2 * WMDefaultSpacing + 2 * PAGE_INSET;
		int alone;

		for (i = 0; i < n; i++)
			need += (int)WMGetWidgetPreferredSize(all[i]).width;
		alone = need > (int)WMWidgetWidth(np.host) - (np.win ? 2 * WMPanelMargin : 0);
		if (alone != rescanAlone) {
			WMRemoveBoxSubview(alone ? wifiButtons : wifiRescanRow, WMWidgetView(np.wEdit));
			WMRemoveBoxSubview(alone ? wifiButtons : wifiRescanRow, WMWidgetView(np.wRescan));
			WMAddBoxWidget(alone ? wifiRescanRow : wifiButtons, np.wEdit, False, False);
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
	np.radio = WMCreateButton(f, WBTSlideSwitch);
	WMSetButtonText(np.radio, _("Wi-Fi"));
	WMSetButtonAction(np.radio, radio_toggle, NULL);
	WMAddBoxWidget(row, np.radio, False, False);
	np.wifiState = label(f, np.bold);
	WMSetLabelTextAlignment(np.wifiState, WARight);
	WMSetWidgetPreferredSize(np.wifiState, (unsigned)WMLettersWidth(np.font, STATE_LETTERS), 0);
	WMAddBoxWidget(row, np.wifiState, True, True);
	WMAddBoxWidget(box, row, False, True);
	np.wifiList = list(f, draw_wifi, wifi_connect);
	WMSetWidgetPreferredSize(np.wifiList, (unsigned)WMLettersWidth(np.font, WMListLetters), listHeight);
	WMAddBoxWidget(box, np.wifiList, np.win != NULL, True);
	np.wConnect = button(f, _("Connect"), wifi_connect);
	np.wDisconnect = button(f, _("Disconnect"), wifi_disconnect);
	np.wForget = button(f, _("Forget"), wifi_forget);
	np.wHidden = button(f, _("Hidden..."), wifi_hidden);
	np.wEdit = button(f, _("Edit..."), wifi_edit);
	np.wRescan = button(f, _("Rescan"), wifi_rescan);
	{
		WMButton *const left[] = { np.wConnect, np.wDisconnect, np.wForget, np.wHidden };

		wifiButtons = button_row(box, left, (int)(sizeof(left) / sizeof(left[0])), np.wEdit);
		WMAddBoxWidget(wifiButtons, np.wRescan, False, False);
		/* a row of their own, at the right, when the six do not fit side by side (relayout) */
		wifiRescanRow = WMCreateRowBox(box);
		WMSetBoxSpacing(wifiRescanRow, WMCompactSpacing);
		WMAddBoxSpace(wifiRescanRow, 0, True);
		WMAddBoxWidget(box, wifiRescanRow, False, True);
		rescanAlone = 0;
	}
	details_create(&np.wifiDetails, (WMWidget *)f, box);

	/* wired: the devices, connected or not, their addresses */
	f = page(_("Ethernet"), NETPANEL_WIRED);
	box = np.pageBox[NETPANEL_WIRED];
	np.wiredList = list(f, draw_wired, wired_connect);
	WMSetWidgetPreferredSize(np.wiredList, (unsigned)WMLettersWidth(np.font, WMListLetters),
				 np.win ? WIRED_LIST_H : WMConnectionListHeight);
	WMAddBoxWidget(box, np.wiredList, False, True);
	np.eConnect = button(f, _("Connect"), wired_connect);
	np.eDisconnect = button(f, _("Disconnect"), wired_disconnect);
	np.eEdit = button(f, _("Edit..."), wired_edit);
	{
		WMButton *const left[] = { np.eConnect, np.eDisconnect, np.eEdit };

		button_row(box, left, 3, NULL);
	}
	np.wiredInfo = label(f, np.font);
	WMSetWidgetPreferredSize(np.wiredInfo, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(box, np.wiredInfo, False, True);
	details_create(&np.wiredDetails, (WMWidget *)f, box);

	/* VPN: NetworkManager's VPNs and WireGuard */
	f = page("VPN", NETPANEL_VPN);
	box = np.pageBox[NETPANEL_VPN];
	np.vpnList = list(f, draw_vpn, vpn_connect);
	WMSetWidgetPreferredSize(np.vpnList, (unsigned)WMLettersWidth(np.font, WMListLetters), listHeight);
	WMAddBoxWidget(box, np.vpnList, np.win != NULL, True);
	np.vConnect = button(f, _("Connect"), vpn_connect);
	np.vDisconnect = button(f, _("Disconnect"), vpn_disconnect);
	np.vImport = button(f, _("Import..."), vpn_import);
	np.vRemove = button(f, _("Remove"), vpn_remove);
	{
		WMButton *const left[] = { np.vConnect, np.vDisconnect, np.vImport, np.vRemove };

		button_row(box, left, (int)(sizeof(left) / sizeof(left[0])), NULL);
	}
	np.vpnInfo = label(f, np.small);
	WMSetWidgetPreferredSize(np.vpnInfo, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(box, np.vpnInfo, False, True);

	/* below: what happens, the connection editor, close */
	bottom = WMCreateRowBox(np.hostBox);
	WMSetBoxSpacing(bottom, WMDefaultSpacing);
	np.status = label((WMWidget *)bottom, np.small);
	WMSetWidgetPreferredSize(np.status, (unsigned)WMLettersWidth(np.font, INFO_LETTERS), 0);
	WMAddBoxWidget(bottom, np.status, True, True);
	np.advanced = button((WMWidget *)bottom, _("Advanced..."), advanced);
	WMSetWidgetPreferredSize(np.advanced, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(np.advanced)), BUTTON_H);
	WMSetBalloonTextForView(_("Every setting of every connection (nm-connection-editor)"),
				WMWidgetView(np.advanced));
	WMAddBoxWidget(bottom, np.advanced, False, False);
	np.close = np.win ? button((WMWidget *)bottom, _("Close"), close_window) : NULL;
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
	follow_service(1);	/* before the first look: nothing missed between */
	refresh();
	select_tab(tab);
	/* the networks in reach now, looked for when the settings open */
	if (np.st.wifiEnabled && wifi_device() && np.job.pid == 0)
		wifi_rescan(NULL, NULL);
	np.scanned = 1;
	WMMapWidget(np.win);
	WMRaiseWidget(np.win);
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
		follow_service(0);
		return;
	}
	follow_service(1);	/* before the first look: nothing missed between */
	refresh();
	if (!np.scanned && np.st.wifiEnabled && wifi_device() && np.job.pid == 0) {
		wifi_rescan(NULL, NULL);
		np.scanned = 1;
	}
}

void netpanel_release(void)
{
	if (np.win)
		return;
	netpanel_active(0);
	edit_close(NULL);
	np.host = NULL;
	np.tabs = NULL;
	np.status = NULL;
	np.advanced = NULL;
	np.wifiList = np.wiredList = np.vpnList = NULL;
}
