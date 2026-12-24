/*
 * wdm.h -- the login manager of Waymaker: what its programs share
 *
 *   wdm          the daemon (root): the displays on their virtual terminals,
 *                the greeter of each, the authentication (PAM) and the
 *                sessions; --nested: a test inside the current desktop
 *   wdm-greeter  the login screen, a libwings program run by the daemon in a
 *                session of the greeter's user, under a compositor
 *   wdm-config   a person's automatic login turned on or off (WPrefs › System › Users, through pkexec)
 *
 * They talk in lines of fields separated by tabs (proto.c); the settings are
 * a property list in the domain WDM (config.c); the sessions are the
 * .desktop files of wayland-sessions and xsessions (sessions.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WDM_H
#define WDM_H

#include <stddef.h>
#include <sys/types.h>

#include <WINGs/WUtil.h>
#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

/* --- where things are ------------------------------------------------------ */

/*
 * Where things are on each system: Linux's /var/lib and /run, the BSDs'
 * /var/db and /var/run (hier(7)). Any of them set at build time instead.
 */
#if defined(__linux__)
#define WDM_DEFAULT_STATE "/var/lib/wdm"
#define WDM_DEFAULT_RUN "/run/wdm"
#define WDM_DEFAULT_RUNTIME "/run/user"
#else
#define WDM_DEFAULT_STATE "/var/db/wdm"
#define WDM_DEFAULT_RUN "/var/run/wdm"
#define WDM_DEFAULT_RUNTIME "/var/run/xdg"	/* as pam_xdg makes it */
#endif
#ifndef WDM_STATE_DIR
#define WDM_STATE_DIR WDM_DEFAULT_STATE	/* the greeter's home; users/NAME: what each one chose last */
#endif
#ifndef WDM_RUN_DIR
#define WDM_RUN_DIR WDM_DEFAULT_RUN	/* the sockets */
#endif
#ifndef WDM_RUNTIME_DIR
#define WDM_RUNTIME_DIR WDM_DEFAULT_RUNTIME	/* XDG_RUNTIME_DIR made here when nothing (logind, pam_xdg) made it */
#endif
#ifndef WDM_LIBEXEC_DIR
#define WDM_LIBEXEC_DIR "/usr/local/libexec"	/* wdm-greeter */
#endif

#define WDM_DOMAIN "WDM"	/* the settings: $XDG_CONFIG_DIRS/waymaker/WDM */
#define WDM_GREETER_DOMAIN "WDMGreeter"	/* the greeter's own: the accessibility chosen on it */
#define WDM_CONFIG_ENV "WDM_CONFIG"	/* another settings file (tests, --nested) */
#define WDM_STATE_ENV "WDM_STATE"	/* another state directory (tests, --nested) */
#define WDM_SOCKET_ENV "WDM_SOCKET"	/* the greeter's socket, given by the daemon */
#define WDM_CONTROL_SOCKET "control"	/* in WDM_RUN_DIR: wdm --switch */
#define WDM_USER_STATE "State"	/* users/NAME/State: Session, Language, Layout */
#define WDM_USER_BACKGROUND "Background"	/* users/NAME/Background: the desktop's WorkspaceBack */
#define WDM_USER_THEME "Theme"	/* users/NAME/Theme: the look of the person's libwings programs (WMGLOBAL) */
#define WDM_USER_DISPLAYS "Displays"	/* users/NAME/Displays: the monitors as the desktop places them */
#define WDM_USER_KEYBOARD "Keyboard"	/* users/NAME/Keyboard: { Layout; Variant; } of the person's Waymaker */
#define WDM_USER_POWER "Power"	/* users/NAME/Power: { PowerButtonAction; } of the person's Waymaker */
#define WDM_POWER_BUTTON_ENV "WAYMAKER_POWER_BUTTON"	/* the login screen's compositor: what its power button does */
#define WDM_LAST_USER "LastUser"	/* who logged in last: the background shown first */

/* the PAM services, one per way of signing in (data/pam/) */
#define WDM_SERVICE_PASSWORD "wdm-password"
#define WDM_SERVICE_FINGERPRINT "wdm-fingerprint"
#define WDM_SERVICE_SMARTCARD "wdm-smartcard"
#define WDM_SERVICE_AUTOLOGIN "wdm-autologin"
#define WDM_SERVICE_GREETER "wdm-greeter"

/* --- the settings (config.c) ------------------------------------------------- */

typedef enum { WDM_BOOL, WDM_INT, WDM_STRING } WDMKeyType;

typedef struct {
	const char *key;
	WDMKeyType type;
	const char *fallback;
	int min, max;	/* WDM_INT */
} WDMKey;

extern const WDMKey wdm_keys[];
extern const int wdm_nkeys;

/* the settings read (again): the file of WDM_CONFIG, else the system's */
void wdm_config_load(void);
const char *wdm_config_path(void);	/* static */
const WDMKey *wdm_key(const char *key);
const char *wdm_string(const char *key);	/* never NULL */
int wdm_int(const char *key);
int wdm_bool(const char *key);
/* a comma separated list holds name */
int wdm_list_has(const char *key, const char *name);
/* a value checked against its key's type and range: 1 when good */
int wdm_valid(const char *key, const char *value);

/* --- the state (config.c) ---------------------------------------------------- */

const char *wdm_state_dir(void);	/* static */
/* users/NAME (made when missing); new string; NULL for a name that is not one */
char *wdm_user_dir(const char *user, int create);
/* a key of users/NAME/State, new string or NULL */
char *wdm_user_state(const char *user, const char *key);
void wdm_set_user_state(const char *user, const char *session, const char *language, const char *layout);
char *wdm_last_user(void);
void wdm_set_last_user(const char *user);
/* a login name that can be part of a path: letters, digits, . _ -, not starting with . or - */
int wdm_safe_name(const char *name);
/* a PowerButtonAction of Waymaker (System, Interactive, Suspend, Hibernate, PowerOff, Nothing): its
 * name as written there, NULL for anything else */
const char *wdm_power_button_action(const char *value);
/* the PowerButtonAction the login screen follows: the one who logged in last's, NULL for the system's */
char *wdm_last_power_button_action(void);

/* --- the sessions (sessions.c) ------------------------------------------------- */

typedef enum { WDM_WAYLAND, WDM_X11 } WDMSessionType;

typedef WMDesktopSession WDMSession;

/* the sessions installed (libwings' WMReadDesktopSessions), by name; X ones only with xorg and xinit */
WMArray *wdm_sessions(int wayland, int xorg);
#define wdm_free_sessions WMFreeDesktopSessions
#define wdm_find_session WMFindDesktopSession

/* --- the protocol (proto.c) ---------------------------------------------------- */

#define WDM_MAX_LINE 8192
#define WDM_MAX_FIELDS 16

typedef struct {
	char buf[WDM_MAX_LINE * 2];
	size_t len;
	char line[WDM_MAX_LINE];	/* the last line taken, its fields pointing in it */
} WDMReader;

/* a line of fields (NULL ended); 0 when written */
int wdm_send(int fd, const char *first, ...);
int wdm_sendv(int fd, const char *const *fields, int n);
/* reads what there is: 0, -1 when the other end is gone */
int wdm_read(int fd, WDMReader *r);
/* the next whole line's fields (escapes undone): how many, 0 when none yet */
int wdm_next(WDMReader *r, char **fields, int max);
/* a field escaped into out (tab, newline, backslash): the length, -1 when too long */
int wdm_escape(const char *in, char *out, size_t size);
void wdm_unescape(char *s);

/* the messages */
#define WDM_MSG_BEGIN "BEGIN"	/* greeter: service user */
#define WDM_MSG_ANSWER "ANSWER"	/* greeter: text */
#define WDM_MSG_CANCEL "CANCEL"	/* greeter */
#define WDM_MSG_START "START"	/* greeter: session language layout */
#define WDM_MSG_TIMED "TIMED"	/* greeter: user session language layout */
#define WDM_MSG_POWER "POWER"	/* greeter: one of WDM_POWER_NAMES, done by the daemon */
#define WDM_MSG_PROMPT "PROMPT"	/* worker: text (what is typed shows) */
#define WDM_MSG_SECRET "SECRET"	/* worker: text (what is typed is hidden) */
#define WDM_MSG_INFO "INFO"	/* worker: text */
#define WDM_MSG_ERROR "ERROR"	/* worker: text */
#define WDM_MSG_OK "OK"	/* worker: user (authenticated) */
#define WDM_MSG_FAILED "FAILED"	/* worker: text */
#define WDM_MSG_LAUNCH "LAUNCH"	/* daemon to worker: type exec desktopNames id language layout vt ready */
#define WDM_MSG_STARTED "STARTED"	/* worker: the session runs */
#define WDM_MSG_READY "READY"	/* worker: the session drew its first frames (Waymaker says so) */
#define WDM_MSG_LOGOUT "LOGOUT"	/* worker: the session is leaving: the login screen made ready, then shown */
#define WDM_READY_FD_ENV "WDM_READY_FD"	/* a Waymaker session: written to once it is on the screen */
#define WDM_MSG_SWITCH "SWITCH"	/* wdm --switch: a new login screen */

/* the power actions of WDM_MSG_POWER, in the order of WMPowerAction */
#define WDM_POWER_NAMES { "poweroff", "reboot", "suspend", "hibernate" }

/* --- PAM, opened at run time (auth.c) ---------------------------------------------- */

typedef struct WDMAuth WDMAuth;

/* what the conversation is told and asks: the answer (malloc'ed) or NULL to give up */
typedef char *WDMAsk(void *data, int secret, const char *text);
typedef void WDMTell(void *data, int error, const char *text);

/* 1 when libpam could be opened */
int wdm_pam_available(void);
WDMAuth *wdm_auth_begin(const char *service, const char *user, const char *tty, WDMAsk *ask, WDMTell *tell,
			void *data);
/* authenticate and check the account (a password that expired changed): 1 when good; *error the reason */
int wdm_auth_check(WDMAuth *auth, const char **error);
const char *wdm_auth_user(WDMAuth *auth);	/* as PAM has it now */
/* a variable for the session (before wdm_auth_open: pam_systemd reads XDG_SESSION_*) */
void wdm_auth_setenv(WDMAuth *auth, const char *name, const char *value);
/* the credentials and the session (pam_systemd: XDG_RUNTIME_DIR, logind) */
/* the terminal the session will be on, when not the one the attempt began on */
void wdm_auth_set_tty(WDMAuth *auth, const char *tty);
int wdm_auth_open(WDMAuth *auth, const char **error);
/* the variables PAM gives the session, NULL ended, new */
char **wdm_auth_environment(WDMAuth *auth);
void wdm_auth_close(WDMAuth *auth);
void wdm_auth_end(WDMAuth *auth);
/* the password checked (PAM_AUTHTOK, else what was typed for the hidden question): new, NULL when none */
char *wdm_auth_secret(WDMAuth *auth);

/* a secret wiped before it is freed */
void wdm_wipe(char *s);
void wdm_wipe_mem(void *mem, size_t size);

/* --- the session of a person or of the greeter (worker.c) -------------------------- */

typedef struct {
	const char *user;
	WDMSessionType type;
	const char *exec;	/* a shell command line */
	const char *desktopNames, *sessionId;
	const char *language, *layout;
	const char *sessionClass;	/* "user", "greeter" */
	int vt;	/* 0: none (nested) */
	int ttyfd;	/* the terminal opened (the session's own), -1: none */
	char *const *extraEnv;	/* NAME=value, NULL ended */
	int readyFd;	/* the session tells it is on the screen there (WDM_READY_FD), -1: none */
} WDMLaunch;

/*
 * The child that becomes the session: its environment, its groups and its
 * user, its terminal, then the command through the user's login shell.
 * Never returns.
 */
void wdm_exec_session(const WDMLaunch *launch, WDMAuth *auth);
/* what the person shares with the login screen (the desktop background, the theme, ~/.face, the session chosen), read as them */
void wdm_share_with_greeter(const char *user);
/* the same for every person the login screen lists (before it shows) */
void wdm_share_all_with_greeter(void);
/* a line in utmpx for the session (DEAD_PROCESS when it ends) */
void wdm_utmp(const char *user, int vt, pid_t pid, int login);

/* --- the keyboard of the system (keyboard.c) ------------------------------------------ */

typedef enum { WDM_XKB_LAYOUT, WDM_XKB_MODEL, WDM_XKB_VARIANT, WDM_XKB_OPTIONS } WDMXkb;

/* as localectl set it: vconsole.conf, else the X configuration; new string or NULL */
char *wdm_system_keyboard(WDMXkb which);
/* XKB_DEFAULT_*=... of it added to env (n entries, at most max, NULL ended) */
void wdm_keyboard_env(char **env, int max, int *n);

/* --- virtual terminals (vt.c) -------------------------------------------------- */

int wdm_vt_free(void);	/* a terminal no one uses, -1: none */
int wdm_vt_open(int vt);	/* its file, -1 */
void wdm_vt_activate(int vt);	/* shown, waited for */
void wdm_vt_switch(int vt);	/* shown, not waited for */
int wdm_vt_controlled(int vt);	/* a compositor or an X server has it (VT_PROCESS) */
int wdm_vt_active(void);
int wdm_vt_shared(void);	/* logind: two compositors on the seat at once; seatd: one, bound to the terminal shown */

/* --- logging --------------------------------------------------------------------- */

void wdm_log(const char *fmt, ...);
void wdm_debug(const char *fmt, ...);
extern int wdm_debugging;

#endif
