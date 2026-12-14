/*
 * keyring.c -- the sealed items, asked of wmsecrets on the pair it gave
 *
 * wmsecrets started the broker with its end of a socket pair as
 * descriptor 4 (helper.c of wmsecrets): each message its length (4
 * bytes, big endian), then a property list. A request carries an Id,
 * its answer the same; they are matched here and handed to their done.
 * A request that finds the keyring locked asks it unlocked (the person
 * types its password in wmsecrets' own prompt), then is sent again,
 * once. The pair closed: wmsecrets is gone, and so is the broker.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "broker.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_MESSAGE (4u << 20)

typedef struct {
	unsigned id;
	WMPropList *request;
	Bool unlocking, again;
	KeyringDone *done;
	void *data;
} Pending;

static struct {
	int fd;
	WMArray *pending;	/* Pending* */
	unsigned nextId;
	unsigned char head[4];
	size_t headHave;
	unsigned char *in;
	size_t have, want;
} k = { .fd = -1 };

static void wipeRequest(WMPropList *request)
{
	WMPropList *secret = pl_get(request, "Secret");

	if (secret && WMIsPLData(secret))
		wipe((void *)WMGetPLDataBytes(secret), (size_t)WMGetPLDataLength(secret));
}

static void freePending(Pending *p)
{
	if (p->request) {
		wipeRequest(p->request);
		WMReleasePropList(p->request);
	}
	wfree(p);
}

static Bool sendMessage(WMPropList *message)
{
	char *text = WMGetPropListDescription(message, False);
	size_t len = strlen(text), at = 0;
	unsigned char head[4] = { (unsigned char)(len >> 24), (unsigned char)(len >> 16), (unsigned char)(len >> 8),
				  (unsigned char)len };
	Bool ok = write(k.fd, head, 4) == 4;

	while (ok && at < len) {
		ssize_t n = write(k.fd, text + at, len - at);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			ok = False;
		else
			at += (size_t)n;
	}
	wipe(text, len);
	wfree(text);
	return ok;
}

/* the request sent with an Id of its own (it is sent again after an unlock with another) */
static void sendPending(Pending *p, WMPropList *request)
{
	char id[16];

	p->id = ++k.nextId;
	snprintf(id, sizeof(id), "%u", p->id);
	pl_put_str(request, "Id", id);
	if (!sendMessage(request)) {
		WMRemoveFromArray(k.pending, p);
		p->done(NULL, _("The keyring does not answer"), p->data);
		freePending(p);
	}
}

static void answered(WMPropList *answer)
{
	const char *idText = pl_get_str(answer, "Id"), *error = pl_get_str(answer, "Error");
	unsigned id = idText ? (unsigned)strtoul(idText, NULL, 10) : 0;
	Pending *p = NULL;
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(k.pending); i++)
		if (((Pending *)WMGetFromArray(k.pending, i))->id == id)
			p = WMGetFromArray(k.pending, i);
	if (p == NULL)
		return;
	if (p->unlocking) {
		/* unlocked (or not): the request itself now */
		p->unlocking = False;
		if (error) {
			WMRemoveFromArray(k.pending, p);
			p->done(NULL, strcmp(error, "Cancelled") == 0 ? _("The keyring stayed locked") : error, p->data);
			freePending(p);
		} else {
			sendPending(p, p->request);
		}
		return;
	}
	if (error && strcmp(error, "Locked") == 0 && !p->again) {
		WMPropList *unlock = pl_dict("Op", "Unlock", NULL);

		p->again = p->unlocking = True;
		sendPending(p, unlock);
		WMReleasePropList(unlock);
		return;
	}
	WMRemoveFromArray(k.pending, p);
	p->done(error ? NULL : answer, error, p->data);
	freePending(p);
}

static void readable(int fd, int mask, void *data)
{
	unsigned char buf[4096];
	ssize_t n;
	size_t at = 0;

	(void)mask;
	(void)data;
	n = read(fd, buf, sizeof(buf));
	if (n < 0 && errno == EINTR)
		return;
	if (n <= 0) {
		/* wmsecrets is gone: the sealed items with it */
		fprintf(stderr, "wmkeys-broker: the keyring is gone\n");
		exit(0);
	}
	while (at < (size_t)n) {
		if (k.want == 0) {
			k.head[k.headHave++] = buf[at++];
			if (k.headHave == 4) {
				k.want = ((size_t)k.head[0] << 24) | ((size_t)k.head[1] << 16) | ((size_t)k.head[2] << 8) | k.head[3];
				k.headHave = 0;
				if (k.want == 0 || k.want > MAX_MESSAGE) {
					fprintf(stderr, "wmkeys-broker: the keyring speaks otherwise\n");
					exit(1);
				}
				k.in = wmalloc(k.want + 1);
				k.have = 0;
			}
		} else {
			size_t take = (size_t)n - at < k.want - k.have ? (size_t)n - at : k.want - k.have;

			memcpy(k.in + k.have, buf + at, take);
			k.have += take;
			at += take;
			if (k.have == k.want) {
				WMPropList *answer;

				k.in[k.want] = 0;
				answer = WMCreatePropListFromDescription((char *)k.in);
				wipe(k.in, k.want);
				wfree(k.in);
				k.in = NULL;
				k.want = k.have = 0;
				if (answer && WMIsPLDictionary(answer))
					answered(answer);
				if (answer) {
					wipeRequest(answer);
					WMReleasePropList(answer);
				}
			}
		}
	}
	wipe(buf, sizeof(buf));
}

Bool keyring_open(int fd)
{
	if (fcntl(fd, F_GETFD) < 0)
		return False;
	k.fd = fd;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	k.pending = WMCreateArray(8);
	WMAddInputHandler(fd, WIReadMask, readable, NULL);
	return True;
}

void keyring_ask(const char *op, WMPropList *attributes, const char *label, const unsigned char *secret, size_t len,
		 KeyringDone *done, void *data)
{
	Pending *p = wmalloc(sizeof(Pending));

	p->request = pl_dict("Op", op, NULL);
	if (attributes)
		pl_put(p->request, "Attributes", WMRetainPropList(attributes));
	pl_put_str(p->request, "Label", label);
	if (secret)
		pl_put(p->request, "Secret", WMCreatePLDataWithBytes(secret, (unsigned)len));
	p->done = done;
	p->data = data;
	if (k.fd < 0) {
		done(NULL, _("The keyring does not answer"), data);
		freePending(p);
		return;
	}
	WMAddToArray(k.pending, p);
	sendPending(p, p->request);
}

/* a request of its own (Export, Import), taken */
void keyring_send(WMPropList *request, KeyringDone *done, void *data)
{
	Pending *p = wmalloc(sizeof(Pending));

	p->request = request;
	p->done = done;
	p->data = data;
	if (k.fd < 0) {
		done(NULL, _("The keyring does not answer"), data);
		freePending(p);
		return;
	}
	WMAddToArray(k.pending, p);
	sendPending(p, p->request);
}
