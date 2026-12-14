/*
 * broker.h -- wmkeys-broker, the keyring's helper: its parts
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef BROKER_H
#define BROKER_H

#include "wmkeys.h"

#include <stddef.h>
#include <sys/types.h>

/* --- JSON and base64url (json.c) --------------------------------------------------------- */

WMPropList *json_parse(const char *text, size_t len);	/* new, NULL when malformed */
void json_append_string(WMData *out, const char *s);	/* as a JSON string, quoted */
char *base64url_encode(const unsigned char *data, size_t len);	/* new, unpadded */
unsigned char *base64url_decode(const char *s, size_t *len);	/* new (a 0 after it), NULL when malformed */

/* --- HTTPS (https.c): OpenSSL, in a thread of its own ------------------------------------ */

/* the answer: its status and body (wiped once done returns); status 0 with why when none came */
typedef void HttpsDone(int status, const char *body, size_t len, const char *why, void *data);
/* a request to an https: address (http: to this computer's loopback alone); form: a body
 * application/x-www-form-urlencoded, NULL for a GET; bearer: an access token to send */
void https_request(const char *url, const char *form, const char *bearer, HttpsDone *done, void *data);
/* any request (method, header lines each ended by CRLF, a body): the answer's status, its header lines and
 * its body (whole: a stream arrives at once); status 0 with why when none came */
typedef void HttpsRawDone(int status, const char *head, const char *body, size_t len, const char *why, void *data);
void https_send(const char *url, const char *method, const char *headers, const char *body, size_t bodyLen,
		HttpsRawDone *done, void *data);
Bool https_init(void);
/* a value written for a form or a query (new) */
char *url_encode(const char *s);
void random_bytes(unsigned char *out, size_t len);
void sha256(const void *data, size_t len, unsigned char out[32]);
Bool same_bytes(const void *a, const void *b, size_t len);	/* in constant time */
void wipe(void *p, size_t n);
void wipe_string(char *s);	/* wiped and freed */

/* --- the keyring, on the pair wmsecrets gave (keyring.c) --------------------------------- */

/* the answer (a dictionary, released after), or why not */
typedef void KeyringDone(WMPropList *answer, const char *why, void *data);
Bool keyring_open(int fd);	/* the pair's end; False when it is not there */
/* Search, Get, Put, Delete (helper.c of wmsecrets): the keyring unlocked first when it must */
void keyring_ask(const char *op, WMPropList *attributes, const char *label, const unsigned char *secret, size_t len,
		 KeyringDone *done, void *data);
void keyring_send(WMPropList *request, KeyringDone *done, void *data);	/* a request of its own (Export, Import), taken */

/* --- the OAuth providers and accounts (oauth.c) ------------------------------------------ */

WMPropList *oauth_providers(void);	/* name -> its description (the data installed), not to be released */
char *oauth_own_folder(void);	/* $XDG_DATA_HOME/wmkeys/providers (new) */
void oauth_reload_providers(void);	/* read again when next asked (one saved, removed) */
WMPropList *oauth_provider(const char *name);
WMPropList *oauth_profile_scopes(const char *provider, const char *profile);	/* an array, NULL when unknown */

/* a request of the socket answered: its connection's answer given */
typedef void Reply(WMPropList *answer, void *data);

void oauth_import_client(WMPropList *request, Reply *reply, void *data);
void oauth_authorize(WMPropList *request, Reply *reply, void *data);
void oauth_test(WMPropList *request, Reply *reply, void *data);
void oauth_revoke(WMPropList *request, Reply *reply, void *data);
/* a provider described by its issuer (OpenID Connect Discovery): its addresses */
void oauth_discover(WMPropList *request, Reply *reply, void *data);
/* an access token of the account for the profile: from memory while it lasts, else refreshed */
typedef void TokenDone(const char *token, long expiresIn, const char *scopes, const char *why, void *data);
void oauth_access_token(const char *account, const char *profile, TokenDone *done, void *data);

WMPropList *answer_error(const char *why);	/* {Error = why} new */
void notify_person(const char *summary, const char *body);	/* a notification of the session */
void audit(const char *what, const char *grant, const char *agent, const char *account, const char *profile,
	   pid_t pid);
/* secrets of a project stored, given, refused: their names only, never their values */
void audit_secrets(const char *what, const char *project, const char *names, const char *command, pid_t pid);

/* --- grants: what lets an agent ask (broker.c) --------------------------------------------- */

typedef struct {
	char *agent, *account, *profile, *requester;
	pid_t pid;
	int days;	/* 0: until revoked */
} GrantAsked;

/* the person asked on the screen (confirm.c): allowed with these days (-1: refused) */
typedef void ConfirmDone(int days, void *data);
void confirm_grant(GrantAsked *asked, ConfirmDone *done, void *data);
/* secrets of a project asked by a command: what the system says of the program, not what it says */
typedef struct {
	char *program;	/* its path and number */
	char *command;	/* its command line */
	char *folder;	/* the folder it runs in */
	char *project;
	char *names;	/* the names asked, joined by ", " */
	Bool keep;	/* to be kept (replaced when there), not given */
	char *proxyTo;	/* not given: put by the broker into the requests the command sends here, to this address */
	/* keep: what changes, by name (", " joined; NULL: none): new, changed, the same (not written again), in the
	 * keyring but not in what is kept (left as they are) */
	char *made, *changed, *same, *absent;
	char *from;	/* keep: what is kept comes from this keyring file, not a project's */
	Bool show;	/* shown on the screen of wmkeys, not given to a command */
} RunAsked;

/* the person asked on the screen: allowed, and for how many hours the same command in the same
 * folder is not asked again (0: this time only); -1: refused */
void confirm_run(RunAsked *asked, ConfirmDone *done, void *data);

/* a backup made, or restored: the passphrase typed by the person on the screen (never by the program
 * that asks) */
typedef struct {
	char *program, *command, *folder;
	Bool restore;
	Bool foreign;	/* the password of another keyring's file (what: its name), not a backup's passphrase */
	char *what;	/* what it holds, said to the person */
} BackupAsked;

/* the passphrase typed (NULL: refused): True when it opens what it must (the window closes), False
 * to ask again (not the right one) */
typedef Bool PassphraseDone(const char *passphrase, void *data);
void confirm_passphrase(BackupAsked *asked, PassphraseDone *done, void *data);
#define BACKUP_MIN_PASSPHRASE 12	/* letters, at least */
/* the cost of a backup's key made now (Argon2id: operations, memory): libsodium's sensitive one;
 * the broker of the tests makes it small */
void confirm_backup_cost(unsigned long long *ops, size_t *mem);

/* --- a backup sealed by a passphrase (backup.c) ------------------------------------------- */

Bool backup_init(void);	/* libsodium ready */
WMData *backup_seal(const char *plain, size_t len, const char *passphrase, char **why);	/* new; NULL: why */
Bool backup_is(const unsigned char *data, size_t len);
/* what it holds (new); NULL: why said, or why NULL: not the passphrase */
char *backup_open(const unsigned char *data, size_t len, const char *passphrase, char **why);

/* a keyring file of another secrets daemon (keyringfile.c): its items (Label, Attributes, ContentType, Secret; new)
 * and its name (new); NULL: why said, or why NULL: not its password */
Bool keyringfile_is(const unsigned char *data, size_t len);
WMPropList *keyringfile_open(const unsigned char *data, size_t len, const char *password, char **name, char **why);
/* a proxy to an address (https:), the header line given (its secret in it) put into each request sent
 * through it: its address on the loopback (new), until the owner's connection closes; NULL: why said */
char *proxy_open(void *owner, const char *to, const char *header, char **why);
void proxy_close_all(void *owner);

WMScreen *broker_screen(void);	/* the screen, opened the first time; NULL without a display */

#endif
