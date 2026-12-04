/*
 * fakebus.c -- a notification server and a file manager for the tests, on a private bus
 *
 *   fakebus ACTION LOG     (under dbus-run-session)
 *
 * Owns org.freedesktop.Notifications and org.freedesktop.FileManager1:
 * Notify is answered with the id 7, its summary and body written to LOG,
 * then the button ACTION is pressed: the token of the click first
 * (ActivationToken 7 fake-token), then ActionInvoked 7 ACTION; ShowItems
 * writes its first URI and its startup id to LOG and ends it. Ends by
 * itself after 5 s.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = args && i < WMGetPropListItemCount(args) ? WMGetFromPLArray(args, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

int main(int argc, char **argv)
{
	WMDBus *bus = WMDBusOpenSession();
	time_t end = time(NULL) + 5;
	FILE *log;

	if (argc < 3 || bus == NULL)
		return 1;
	if (!WMDBusRequestName(bus, "org.freedesktop.Notifications") ||
	    !WMDBusRequestName(bus, "org.freedesktop.FileManager1"))
		return 1;
	log = fopen(argv[2], "w");
	if (log == NULL)
		return 1;
	fprintf(log, "ready\n");
	fflush(log);
	while (time(NULL) < end) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		WMDBusMessage *m;
		WMPropList *args;
		const char *member;

		if (WMDBusQueued(bus) == 0 && poll(&pfd, 1, 200) <= 0)
			continue;
		if ((m = WMDBusRead(bus)) == NULL)
			break;
		member = WMDBusMessageMember(m);
		if (!WMDBusMessageIsCall(m) || member == NULL) {
			WMDBusFreeMessage(m);
			continue;
		}
		args = WMDBusMessageArguments(m);
		if (strcmp(member, "Notify") == 0) {
			WMPropList *id = WMCreatePLString("7"), *out = WMCreatePLArray(id, NULL);
			WMPropList *key = WMCreatePLString(argv[1]), *signal = WMCreatePLArray(id, key, NULL);
			WMPropList *token = WMCreatePLString("fake-token"), *tokenSignal = WMCreatePLArray(id, token, NULL);

			fprintf(log, "Notify %s: %s\n", argString(args, 3), argString(args, 4));
			fflush(log);
			WMDBusReply(bus, m, "u", out);
			WMDBusSignal(bus, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActivationToken",
				     "us", tokenSignal);
			WMDBusSignal(bus, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActionInvoked",
				     "us", signal);
			WMReleasePropList(tokenSignal);
			WMReleasePropList(token);
			WMReleasePropList(signal);
			WMReleasePropList(key);
			WMReleasePropList(out);
			WMReleasePropList(id);
		} else if (strcmp(member, "ShowItems") == 0) {
			WMPropList *uris = args && WMGetPropListItemCount(args) > 0 ? WMGetFromPLArray(args, 0) : NULL;

			fprintf(log, "ShowItems %s\n", uris && WMIsPLArray(uris) ? argString(uris, 0) : "?");
			fprintf(log, "StartupId %s\n", argString(args, 1));
			fflush(log);
			WMDBusReply(bus, m, "", NULL);
			if (args)
				WMReleasePropList(args);
			WMDBusFreeMessage(m);
			break;
		} else {
			WMDBusReplyError(bus, m, "org.freedesktop.DBus.Error.UnknownMethod", member);
		}
		if (args)
			WMReleasePropList(args);
		WMDBusFreeMessage(m);
	}
	fclose(log);
	WMDBusClose(bus);
	return 0;
}
