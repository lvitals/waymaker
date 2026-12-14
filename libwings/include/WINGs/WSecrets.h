/*
 * WSecrets.h -- the keyrings of the session: the freedesktop.org Secret
 * Service, all of it
 *
 * Whichever program serves org.freedesktop.secrets on the session bus
 * (Waymaker's wmsecrets, or another keyring of the standard) is asked,
 * through libwings' own D-Bus: its collections (keyrings), their items
 * (a label, attributes, a secret), made, changed, deleted, locked and
 * unlocked. What is locked is unlocked first, the service asking the
 * person (a prompt: the keyring's password) when it must.
 *
 * Every request answers once, later, in the program's main loop: what
 * was asked for, or why not (a text for the person); without a bus or a
 * service, at once with why. The service gone or started again while a
 * request goes on: begun again once with it; a request whose prompt was
 * shown is told instead (the person would be asked again).
 * WMSecretsCancel forgets the requests of one data (a window closed)
 * before they answer.
 *
 * A path names a collection (.../collection/NAME, .../aliases/default)
 * or an item in one (.../collection/NAME/ID); NULL as a collection: the
 * default one.
 *
 * Waymaker's own service offers more than the standard
 * (org.waymaker.Secrets): the password of a keyring changed, its prompt
 * the service's own. Another service answers WMSecretsChangePassword
 * with why it can not.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WSECRETS_H_
#define _WSECRETS_H_

#include <WINGs/WUtil.h>

#include <stddef.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* the attribute that keeps an item from the programs of the session (wmsecrets): its secret given only
 * to the keyring's own helper (wmkeys' broker), never on the bus; its label and attributes shown */
#define WMSecretSealedAttribute "waymaker:sealed"

typedef struct {
	char *path;
	char *label;
	Bool locked;
	Bool isDefault;	/* the default alias names it */
	long created, modified;	/* seconds since the epoch, 0: not said */
} WMSecretCollection;

typedef struct {
	char *path;
	char *collection;	/* the path of the collection it is in */
	char *label;
	WMPropList *attributes;	/* a dictionary of strings (never NULL) */
	Bool locked;
	long created, modified;
} WMSecretItem;

/* why NULL: done */
typedef void WMSecretsDone(const char *why, void *data);
/* the collections, an array of WMSecretCollection* now the program's (WMFreeArray frees them); NULL with why */
typedef void WMSecretsCollectionsDone(WMArray *collections, const char *why, void *data);
/* the items found, an array of WMSecretItem* now the program's (WMFreeArray frees them); NULL with why */
typedef void WMSecretsItemsDone(WMArray *items, const char *why, void *data);
/* the secret (len bytes, a 0 after them), wiped once done returns; NULL with why */
typedef void WMSecretsValueDone(const unsigned char *secret, size_t len, const char *contentType, const char *why,
				void *data);
/* the path of what was made; NULL with why */
typedef void WMSecretsPathDone(const char *path, const char *why, void *data);

/* the collections of the service, the default one marked */
void WMSecretsGetCollections(WMSecretsCollectionsDone *done, void *data);

/* the items whose attributes include all of these (a dictionary of strings; NULL: every item), in every
 * collection, locked ones too: their label and attributes, never their secret */
void WMSecretsSearch(WMPropList *attributes, WMSecretsItemsDone *done, void *data);

/* the secret of an item, unlocked first */
void WMSecretsGetSecret(const char *item, WMSecretsValueDone *done, void *data);

/* an item made in the collection (NULL: the default one), unlocked first; replace: one of exactly these
 * attributes is given the new label and secret instead. contentType NULL: text/plain */
void WMSecretsCreateItem(const char *collection, const char *label, WMPropList *attributes,
			 const unsigned char *secret, size_t len, const char *contentType, Bool replace,
			 WMSecretsPathDone *done, void *data);

/* the secret of an item replaced, unlocked first */
void WMSecretsSetSecret(const char *item, const unsigned char *secret, size_t len, const char *contentType,
			WMSecretsDone *done, void *data);

/* the label of an item or a collection */
void WMSecretsSetLabel(const char *path, const char *label, WMSecretsDone *done, void *data);

/* the attributes of an item (a dictionary of strings), all of them replaced */
void WMSecretsSetAttributes(const char *item, WMPropList *attributes, WMSecretsDone *done, void *data);

/* an item or a collection deleted */
void WMSecretsDelete(const char *path, WMSecretsDone *done, void *data);

/* a collection or an item unlocked (the person asked when it must), or locked */
void WMSecretsUnlock(const char *path, WMSecretsDone *done, void *data);
void WMSecretsLock(const char *path, WMSecretsDone *done, void *data);

/* a collection made, named label; alias: the alias it is given too (NULL: none) */
void WMSecretsCreateCollection(const char *label, const char *alias, WMSecretsPathDone *done, void *data);

/* the collection the programs keep their passwords in when they name none (its alias "default") */
void WMSecretsSetDefault(const char *collection, WMSecretsDone *done, void *data);

/* the password of a collection changed: the service asks the person for the one it has and the new one
 * (the program never sees them) */
void WMSecretsChangePassword(const char *collection, WMSecretsDone *done, void *data);

/* the requests of data never answered (what they were for is gone) */
void WMSecretsCancel(void *data);

/*
 * The changes of the keyrings, as the service signals them: an item
 * made, changed or deleted (its path), a collection made, changed,
 * deleted, locked or unlocked (its path); path NULL: the service came
 * or went (everything may be other than it was). Each watcher told,
 * until WMSecretsUnwatch(data).
 */
typedef void WMSecretsChanged(const char *path, void *data);
void WMSecretsWatch(WMSecretsChanged *changed, void *data);
void WMSecretsUnwatch(void *data);

/* the collection a path is in or is (new), NULL when it names neither; the item's own part: True */
char *WMSecretsCollectionOf(const char *path);
Bool WMSecretsIsItem(const char *path);

void WMFreeSecretCollection(WMSecretCollection *c);
void WMFreeSecretItem(WMSecretItem *it);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
