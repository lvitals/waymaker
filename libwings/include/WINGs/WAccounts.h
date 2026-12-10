/*
 * WAccounts.h -- the people who use this computer: their accounts, their
 * names and their pictures
 *
 * The accounts of people (not of services) as a login screen lists them,
 * as login screens list them: a uid in the range of people's (1000 and up, as
 * the system's login.defs says; below 60000), a shell one can log in with
 * (not nologin, not false), the full name of the GECOS field. Their pictures
 * where the desktops keep them: AccountsService's icons
 * (/var/lib/AccountsService/icons/NAME), else ~/.face and ~/.face.icon.
 * AccountsService's file of the account (/var/lib/AccountsService/users/NAME)
 * also tells the session and the language last used, and whether the account
 * is hidden from the list (SystemAccount=true).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WACCOUNTS_H_
#define _WACCOUNTS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	char *name;	/* the login name */
	char *realName;	/* the GECOS field's first part, else the login name */
	char *home;
	char *shell;
	long uid, gid;
} WMUserAccount;

/*
 * The accounts of people, sorted by their full names. passwd: a file in the
 * format of /etc/passwd (NULL: the system's accounts, getpwent, so NIS and
 * LDAP too); minUid 0: login.defs' UID_MIN (else 1000).
 * An array of WMUserAccount; WMFreeUserAccounts frees it.
 */
WMArray *WMReadUserAccounts(const char *passwd, long minUid);
void WMFreeUserAccounts(WMArray *accounts);
/* one account by name (any uid; NULL when there is none): WMFreeUserAccount */
WMUserAccount *WMGetUserAccount(const char *passwd, const char *name);
void WMFreeUserAccount(WMUserAccount *account);
/* a shell people log in with: not nologin, not false, not empty */
Bool WMIsLoginShell(const char *shell);
/* UID_MIN of login.defs (1000 without it) */
long WMMinimumPeopleUid(void);

/* the picture of the account: AccountsService's (its file of the account, else
 * asked on the system bus when only root reads that file), ~/.face, ~/.face.icon;
 * NULL: none. New string */
char *WMUserAccountPicture(const WMUserAccount *account);
/* a key of AccountsService's file of the account ([User] Session, XSession, Language, Icon...); new string or NULL */
char *WMUserAccountServiceValue(const char *name, const char *key);

/*
 * The picture drawn at size x size: the account's picture filling it,
 * else its initials on a color of its own (the same color for the same
 * name every time), in the WINGs look: a square, sunken.
 */
WMPixmap *WMCreateUserAccountPixmap(WMScreen *scr, const WMUserAccount *account, int size);

/*
 * A picture of a person from a file (PNG, JPEG, SVG...) at size x size: the
 * middle of the image, square, made smaller or drawn at that size. NULL:
 * not an image. RReleaseImage.
 */
RImage *WMLoadUserPicture(const char *file, int size);
/* that picture as a pixmap, read again from the file at the size it takes at a zoom (sharp) */
WMPixmap *WMCreateUserPicturePixmap(WMScreen *scr, const char *file, int size);

/*
 * The person's own picture set (home/.face, as login screens read it): the
 * middle of the image, square, at WMUserPictureSize, a PNG written at once;
 * image NULL: no picture. False when the image cannot be read or written.
 */
#define WMUserPictureSize 96
Bool WMSetUserAccountPicture(const char *home, const char *image);

/*
 * The pictures a login manager keeps of the accounts (dir/NAME, copied
 * from the people's own when they log in and out, so a login screen that
 * cannot read their homes has them), looked at first; NULL: none.
 */
void WMSetUserPictureFolder(const char *dir);

/* --- changing one's own account ------------------------------------- */

/*
 * The full name and the picture of an account changed through the system's
 * accounts service (org.freedesktop.Accounts on the system bus: its
 * SetRealName and SetIconFile; polkit lets people change their own). The
 * picture is copied by the service where every login screen reads it.
 * False and a reason in error when there is no service or it refused.
 */
Bool WMAccountsServiceAvailable(void);
Bool WMSetAccountRealName(const char *name, const char *realName, char *error, size_t size);
Bool WMSetAccountServicePicture(const char *name, const char *file, char *error, size_t size);
/* another account's password set by an administrator (the accounts service's SetPassword,
 * hashed here as the shadow file keeps it; polkit asks for an administrator) */
Bool WMSetAccountPassword(const char *name, const char *password, char *error, size_t size);

/*
 * Accounts made and removed through the accounts service (CreateUser,
 * DeleteUser): polkit asks an administrator's password through the
 * session's authentication agent. A new account gets its password at once
 * (SetPassword, hashed here with the system's crypt, SHA-512) or, with
 * password NULL, chooses it when it first logs in. administrator: in the
 * group of the administrators (wheel, sudo...), as the service decides.
 */
Bool WMCreateAccount(const char *name, const char *realName, Bool administrator, const char *password, char *error,
		     size_t size);
Bool WMDeleteAccount(long uid, Bool removeFiles, char *error, size_t size);
/* a login name the system takes: small letters, digits, _ and -, a letter first, at most 32 */
Bool WMIsValidAccountName(const char *name);
/*
 * A login name for a full name: its first word in small letters, the
 * accents left out ("Álvaro Vital": "alvaro"), what a login cannot hold
 * dropped. Empty when nothing is left; freed with wfree.
 */
char *WMSuggestAccountName(const char *realName);

/*
 * One's own password changed: the system's passwd program asked through a
 * terminal of its own (a pseudo-terminal), in the C locale, the current
 * password then the new one twice. False and passwd's reason in error
 * (too short, too simple, the current one wrong...).
 */
Bool WMChangeOwnPassword(const char *current, const char *password, char *error, size_t size);
/* tests: the program run instead of passwd (NULL: passwd) */
void W_SetPasswdProgram(const char *program);

/* tests: AccountsService's directory (NULL: /var/lib/AccountsService) and login.defs (NULL: /etc/login.defs) */
void W_SetAccountsServiceRoot(const char *dir, const char *loginDefs);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
