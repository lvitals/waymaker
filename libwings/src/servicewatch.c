/*
 * servicewatch.c -- a service of the system bus followed
 *
 * What a service has is read by the programs that come with it (nmcli,
 * bluetoothctl); when to read it again is told by its signals. What they
 * say is not looked at: one of them, or a hundred (a scan's), is a reason
 * to read once.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "servicewatch.h"

#include <WINGs/WINGs.h>

#include <string.h>

#define BUS "org.freedesktop.DBus"
#define SETTLE_MS 200	/* the signals of one change come together */

struct W_ServiceWatch {
	WMDBus *bus;
	WMHandlerID input, timer;
	int restMs;
	Bool told;
	long lastTold;
	void (*changed)(void *data);
	void *data;
};

static void tell(void *data)
{
	W_ServiceWatch *w = data;

	w->timer = NULL;
	w->told = True;
	w->lastTold = wgetmilliseconds();
	w->changed(w->data);
}

static void somethingChanged(W_ServiceWatch *w)
{
	long wait = SETTLE_MS;

	if (w->timer)
		return;
	if (w->told) {
		long rest = w->restMs - (wgetmilliseconds() - w->lastTold);

		if (rest > wait)
			wait = rest < w->restMs ? rest : w->restMs;
	}
	w->timer = WMAddTimerHandler((int)wait, tell, w);
}

static void disconnect(W_ServiceWatch *w)
{
	WMDeleteInputHandler(w->input);
	w->input = NULL;
	WMDBusClose(w->bus);
	w->bus = NULL;
}

static void readable(int fd, int mask, void *data)
{
	W_ServiceWatch *w = data;

	(void)fd;
	(void)mask;
	do {
		WMDBusMessage *m = WMDBusRead(w->bus);

		if (m == NULL) {
			disconnect(w);	/* the bus is gone, and the service with it */
			somethingChanged(w);
			return;
		}
		if (WMDBusMessageIsSignal(m)) {
			const char *sender = WMDBusMessageSender(m), *member = WMDBusMessageMember(m);

			/* the bus' own to us (NameAcquired) say nothing of the service */
			if (sender == NULL || strcmp(sender, BUS) != 0 || (member && strcmp(member, "NameOwnerChanged") == 0))
				somethingChanged(w);
		}
		WMDBusFreeMessage(m);
	} while (WMDBusQueued(w->bus));
}

static void match(WMDBus *bus, const char *format, const char *service)
{
	char *rule = wstrprintf(format, service);
	WMPropList *r = WMCreatePLString(rule), *args = WMCreatePLArray(r, NULL);

	WMDBusCall(bus, BUS, "/org/freedesktop/DBus", BUS, "AddMatch", "s", args);
	WMReleasePropList(args);
	WMReleasePropList(r);
	wfree(rule);
}

W_ServiceWatch *W_WatchService(const char *service, int restMs, void (*changed)(void *data), void *data)
{
	WMDBus *bus = WMDBusOpenSystem();
	W_ServiceWatch *w;

	if (bus == NULL)
		return NULL;
	match(bus, "type='signal',sender='%s'", service);
	match(bus, "type='signal',sender='" BUS "',member='NameOwnerChanged',arg0='%s'", service);
	w = wmalloc(sizeof(*w));
	w->bus = bus;
	w->restMs = restMs;
	w->changed = changed;
	w->data = data;
	w->input = WMAddInputHandler(WMDBusFD(bus), WIReadMask, readable, w);
	return w;
}

void W_UnwatchService(W_ServiceWatch *w)
{
	if (w == NULL)
		return;
	if (w->timer)
		WMDeleteTimerHandler(w->timer);
	if (w->bus)
		disconnect(w);
	wfree(w);
}
