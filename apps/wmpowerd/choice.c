/*
 * choice.c -- the profile the person chose and the holds programs put on it
 *
 * As power-profiles-daemon: a program may hold performance (a game, a
 * build) or power-saver (a long job on battery) for as long as it needs,
 * by a cookie it gets back; the profile in use is the power saver while
 * one holds it, else performance while one holds that, else the person's.
 * The person choosing a profile lets every hold go (the service does that);
 * a program that leaves the bus lets its own go.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmpowerd.h"

#include <string.h>

#define HOLDS_FIRST_CAPACITY 4

void choice_init(Choice *c, WMPowerProfile chosen)
{
	memset(c, 0, sizeof(*c));
	c->chosen = chosen;
	c->batteryAware = True;
}

static void freeHold(Hold *h)
{
	wfree(h->reason);
	wfree(h->applicationId);
	wfree(h->owner);
}

void choice_free(Choice *c)
{
	int i;

	for (i = 0; i < c->count; i++)
		freeHold(&c->holds[i]);
	wfree(c->holds);
	memset(c, 0, sizeof(*c));
}

static Bool held(const Choice *c, WMPowerProfile profile)
{
	int i;

	for (i = 0; i < c->count; i++)
		if (c->holds[i].profile == profile)
			return True;
	return False;
}

static Bool cookieInUse(const Choice *c, unsigned cookie)
{
	int i;

	for (i = 0; i < c->count; i++)
		if (c->holds[i].cookie == cookie)
			return True;
	return False;
}

WMPowerProfile choice_active(const Choice *c)
{
	if (held(c, WMPowerProfileSaver))
		return WMPowerProfileSaver;
	if (held(c, WMPowerProfilePerformance))
		return WMPowerProfilePerformance;
	return c->chosen;
}

unsigned choice_hold(Choice *c, WMPowerProfile profile, const char *reason, const char *applicationId,
		     const char *owner)
{
	Hold *h;

	if (profile != WMPowerProfilePerformance && profile != WMPowerProfileSaver)
		return 0;
	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : HOLDS_FIRST_CAPACITY;
		c->holds = wrealloc(c->holds, sizeof(Hold) * (size_t)c->capacity);
	}
	/* never 0, which says "no hold"; never one still in use after the counter wraps */
	do {
		c->lastCookie++;
	} while (c->lastCookie == 0 || cookieInUse(c, c->lastCookie));
	h = &c->holds[c->count++];
	h->cookie = c->lastCookie;
	h->profile = profile;
	h->reason = wstrdup(reason ? reason : "");
	h->applicationId = wstrdup(applicationId ? applicationId : "");
	h->owner = wstrdup(owner ? owner : "");
	return h->cookie;
}

Bool choice_release(Choice *c, unsigned cookie, const char *owner)
{
	int i;

	for (i = 0; i < c->count; i++) {
		if (c->holds[i].cookie != cookie)
			continue;
		if (owner && strcmp(c->holds[i].owner, owner) != 0)
			return False;
		freeHold(&c->holds[i]);
		memmove(&c->holds[i], &c->holds[i + 1], sizeof(Hold) * (size_t)(c->count - i - 1));
		c->count--;
		return True;
	}
	return False;
}

unsigned choice_hold_of(const Choice *c, const char *owner)
{
	int i;

	for (i = 0; owner && i < c->count; i++)
		if (strcmp(c->holds[i].owner, owner) == 0)
			return c->holds[i].cookie;
	return 0;
}
