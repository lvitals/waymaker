/*
 * wmkeys.h -- the keys and passwords of the session: its parts
 *
 * wmkeys            the window (main.c, gui.c) and the command line (cli.c),
 *                   on libwings alone
 * wmkeys-broker     the keyring's helper (broker.c and the rest), started by
 *                   wmsecrets: the only program given sealed items, and the
 *                   only one of them that links OpenSSL
 *
 * Both speak on the helper's socket ($XDG_RUNTIME_DIR/waymaker/keys): one
 * property list a line each way (proto.c), a request (Op, and what it
 * needs) and its answer (Error when it failed).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMKEYS_H
#define WMKEYS_H

#include <WINGs/WINGs.h>
#include <WINGs/WSecrets.h>

#include <stddef.h>

/* --- the sealed items (their attributes; the secret is the broker's alone) ----------------- */

#define KIND_ATTRIBUTE "waymaker:kind"
#define KIND_CLIENT "oauth-client"	/* an OAuth client (its JSON from the provider's console) */
#define KIND_TOKEN "oauth-token"	/* the refresh token of an account for a profile */
#define KIND_GRANT "agent-grant"	/* what lets an agent ask for access tokens (its hash) */
#define ACCOUNT_ATTRIBUTE "account"
#define PROVIDER_ATTRIBUTE "provider"
#define PROFILE_ATTRIBUTE "profile"
#define SCOPES_ATTRIBUTE "scopes"
#define CLIENT_ID_ATTRIBUTE "client-id"
#define TESTING_ATTRIBUTE "testing"	/* "yes": a client in the provider's test mode (its tokens expire soon: TestingDays) */
#define AUTHORIZED_ATTRIBUTE "authorized"	/* seconds since the epoch */
#define GRANT_ATTRIBUTE "grant"	/* the grant's public id */
#define AGENT_ATTRIBUTE "agent"
#define EXPIRES_ATTRIBUTE "expires"	/* seconds since the epoch, "never" */
#define CREATED_ATTRIBUTE "created"
#define REQUESTER_ATTRIBUTE "requester"	/* the program that asked for it */
#define KIND_SECRET "project-secret"	/* a variable of a project (an API key, a password): given to a command the person allows */
#define PROJECT_ATTRIBUTE "project"
#define NAME_ATTRIBUTE "name"	/* the variable's name */

#define GRANT_PREFIX "wmk1"	/* a grant: wmk1.<id>.<secret>, the secret only its hash kept */

/* the socket of the broker (new), NULL without XDG_RUNTIME_DIR */
char *keys_socket_path(void);

/* --- one property list a line (proto.c) ---------------------------------------------------- */

typedef struct {
	int fd;
	char *buf;
	size_t have, size;
} LineReader;

/* the list written as one line; False when it could not be */
Bool proto_write(int fd, WMPropList *message);
/* what was read: the next message (new) when a whole line came, NULL otherwise; *closed at the end */
WMPropList *proto_read(LineReader *r, Bool *closed);
void proto_reader_init(LineReader *r, int fd);
void proto_reader_free(LineReader *r);
/* a request and its answer, waited for (the command line): NULL with *why when it failed */
WMPropList *proto_ask(WMPropList *request, char **why);
WMPropList *proto_ask_held(WMPropList *request, char **why, int *held);
const char *helper_why(void);	/* why the keyring's helper does not answer: which keyring serves the session */

WMPropList *pl_str(const char *s);
void pl_put(WMPropList *d, const char *key, WMPropList *value);	/* value taken */
void pl_put_str(WMPropList *d, const char *key, const char *value);
WMPropList *pl_get(WMPropList *d, const char *key);
const char *pl_get_str(WMPropList *d, const char *key);
WMPropList *pl_dict(const char *key, const char *value, ...);	/* NULL ended pairs: new */

#endif
