/*
 * gui.h -- the window of wmkeys: its places, its rows, its panels
 *
 * The window is a sidebar of places (the keyrings, the accounts and the
 * agents, the OpenPGP and SSH keys, the certificates), grouped under
 * their sections, and the items of the place chosen at its right: a row
 * each, its icon, its name, what it is under it, its kind at the right;
 * a field above them finds an item by its name. An item opened (a
 * double click, Enter) shows its panel: what it is and what can be done
 * with it. The + button makes anything wmkeys keeps, or imports it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef GUI_H
#define GUI_H

#include "wmkeys.h"

typedef struct {
	WMScreen *scr;
	WMWindow *win;
} App;

extern App app;

/* --- places (view.c) ------------------------------------------------------------------------ */

enum { SECTION_PASSWORDS, SECTION_ACCOUNTS, SECTION_PROJECTS, SECTION_KEYS, SECTION_CERTIFICATES, SECTION_COUNT };

/* a row as it is shown: the strings borrowed from the place until it changes */
typedef struct {
	const char *icon;	/* the icon theme's name */
	const char *title, *subtitle, *description;
	Bool sealed;	/* a padlock over the icon: only the keyring's helper reads it */
} Row;

typedef struct Place Place;
struct Place {
	int section;
	char *name;	/* in the sidebar and over its items */
	const char *icon;
	Bool locked;	/* a keyring locked: a padlock at its name */
	const char *empty;	/* said when it has no item */
	int (*count)(Place *p);
	void (*row)(Place *p, int index, Row *out);
	void (*open)(Place *p, int index);	/* its panel */
	void (*menu)(Place *p, WMMenu *m);	/* the entries of the place's own menu (its menu button, a right click), NULL: none */
	/* an item's menu (its menu button, a right click), as Seahorse's: Copy secret, Export..., Delete;
	 * Properties (open), Configure Key for Secure Shell...; each NULL is not shown */
	void (*copy_secret)(Place *p, int index);
	void (*export_item)(Place *p, int index);
	void (*delete_item)(Place *p, int index);
	void (*remote_setup)(Place *p, int index);
	void (*properties)(Place *p);	/* the place's own panel, NULL: none */
	void (*make)(void);	/* a new item of its kind, as the + menu makes it (its empty view's button); NULL: none */
	const char *const *filters;	/* its filters, NULL ended, in its menu; NULL: none */
	int filter;
	void *data;
};

void view_add_place(Place *p);
void view_remove_place(Place *p);
void view_changed(Place *p);	/* its rows or its name changed */
void view_select(Place *p);
Place *view_current(void);
/* the window made, its places from the pages (passwords_start...) */
void view_open(void);
/* a file imported as what it holds (OpenPGP, SSH, a certificate, an OAuth client) */
void view_import(const char *path);

/* the pages: their places added, filled as their programs answer */
void passwords_start(void);	/* gui.c: the keyrings, the accounts, the agents */
void ssh_start(void);	/* ssh.c */
void pgp_start(void);	/* pgp.c: the OpenPGP keys and the certificates */

/* what the + button makes (each opens its own form) */
void ssh_new(void);
void ssh_import(const char *path);
void pgp_new(void);
void pgp_import(const char *path);
void certificate_request(void);
void certificate_import(const char *path);
void keyring_new(void);
void password_new(void);
void account_import(const char *path);	/* NULL: the file asked */
void provider_new(void);	/* an OAuth provider of the person's, described */
void grant_new(void);
/* keyservers.c: the servers are dirmngr's (gpgconf), where to publish wmkeys's */
void keyservers_start(void);
void keyservers_find(void);
void keyservers_sync(void);	/* their changes fetched, the keys published where the preferences say */
void preferences_show(void);
void keyservers_publish(const char *fpr);
void keyservers_update(const char *fpr);
void keyservers_key_changed(const char *fpr);	/* one of the person's: published when the preferences say so */
/* pgp.c, for them */
void pgp_changed(void);	/* GnuPG's keys read again */
WMArray *pgp_fingerprints(Bool own);	/* char*, new */
void pgp_import_text(const char *text);	/* what was copied */
void certificate_import_text(const char *text);

/* --- panels: an item's own window (view.c) ------------------------------------------------- */

typedef struct Panel Panel;
/* the window, its heading (an icon, a title, a line under it) */
Panel *panel_new(const char *title, const char *icon, const char *heading, const char *subheading);
void panel_section(Panel *p, const char *title);	/* a bold line over what follows */
WMLabel *panel_field(Panel *p, const char *label, const char *value);	/* a name and its value */
void panel_field_set(Panel *p, WMLabel *field, const char *value);	/* its value changed once shown */
WMTextField *panel_entry(Panel *p, const char *label, const char *value, Bool secure);
WMBox *panel_joined(WMTextField *t);	/* the box of a field: buttons added to it sit against it */
WMBox *panel_row(Panel *p);	/* a row of its own (buttons...) */
WMBox *panel_box(Panel *p);	/* its column: a widget of one's own added in it */
WMButton *panel_button(WMBox *row, const char *text, WMAction *action, void *data);
WMMenuItem *panel_action(Panel *p, const char *title, WMAction *action, void *data);	/* in its menu button; title NULL: a separator */
WMButton *panel_check(Panel *p, const char *label, Bool on, WMAction *action, void *data);
WMButton *panel_switch(Panel *p, const char *label, Bool on, WMAction *action, void *data);
/* a check with an arrow: the checks under it (panel_leaf) shown or hidden; open: shown at first */
typedef struct PanelBranch PanelBranch;
WMButton *panel_branch(Panel *p, const char *label, Bool on, Bool open, WMAction *action, void *data, PanelBranch **branch);
/* a check under a branch, its detail (a folder...) beside it in gray */
WMButton *panel_leaf(PanelBranch *b, const char *label, const char *detail, Bool on, WMAction *action, void *data);
/* a check lined up with the branches' (no arrow of its own) */
WMButton *panel_check_beside(Panel *p, const char *label, Bool on, WMAction *action, void *data);
WMPopUpButton *panel_choice(Panel *p, const char *label, const char *const *items, int selected, WMAction *action,
			    void *data);
WMList *panel_list(Panel *p, int rows);
void panel_text(Panel *p, const char *text, int rows);	/* a text that can be selected (a public key) */
WMLabel *panel_warning(Panel *p, const char *text);
WMLabel *panel_note(Panel *p, const char *text);	/* as a warning, in the gray of what is said in passing */

void panel_picture(Panel *p, const char *path);	/* its icon: a picture of the item */
void panel_heading(Panel *p, const char *heading, const char *subheading);
WMWindow *panel_window(Panel *p);
/* rows as the window's (an icon, a title over a subtitle, a kind), each with its own menu (its menu
 * button, a right click: menu fills it, NULL none) */
typedef struct RowList RowList;
typedef void RowProc(void *data, int index, Row *out);
typedef void RowMenuProc(void *data, int index, WMMenu *m);
RowList *panel_rows(Panel *p, int rows, int iconSize, RowProc *row, RowMenuProc *menu, void *data, const char *empty);
void rows_reload(RowList *rl, int count);
WMList *rows_list(RowList *rl);
int rows_selected(RowList *rl);	/* -1: none */
void panel_on_close(Panel *p, void (*closed)(void *data), void *data);
void panel_tab(Panel *p, const char *title);	/* what follows in a page of its own, its name a tab */
void panel_tabs_end(Panel *p);	/* what follows under the pages */
void panel_indent(Panel *p, WMBox *row);	/* a row of its own begun under the values of the fields */
void panel_plain(WMWidget *w);	/* a widget of one's own in a row of a card: the card's ground shows through it */
void panel_show(Panel *p);
void panel_close(Panel *p);

/* --- what the pages share (gui.c) ------------------------------------------------------------ */

void gui_error(const char *title, const char *why);

/* the files of the person's keys for a backup (SSH, GnuPG, wmkeys' own): {Path from the home, Mode, Data} each
 * (new); those not taken counted */
/* the files of a backup's parts */
enum { KEYS_SSH = 1, KEYS_GNUPG = 2, KEYS_WMKEYS = 4, KEYS_ALL = 7 };
WMPropList *keys_files(unsigned parts, int *skipped);
/* a file of a backup written back under the home, never over one there unless replace (kept said) */
Bool keys_write_back(const char *home, WMPropList *f, Bool replace, Bool *kept);
/* the keyring and the keys sealed in a file by a passphrase typed on the screen; and opened back */
/* the name a backup made now is given: wmkeys-backup-HOST-YYYY-MM-DD_HH-MM-SS.wmkb (new) */
char *backup_file_name(void);
void gui_backup(void);
void gui_restore(void);
void gui_copy(const char *text);	/* on the clipboard */
char *gui_read_file(const char *path, size_t max);	/* new, NULL when it can not be read */
char *gui_open_file(const char *title, const char *folder);	/* new, NULL: cancelled */
char *gui_save_file(const char *title, const char *folder, const char *name);
char *gui_choose_folder(const char *title);	/* a folder chosen (new), NULL: cancelled */
void project_import(void);	/* a folder chosen, its project's variables imported (the Projects place) */
void gui_import_keyring(void);	/* another program's keyring file brought into the keyring */

Bool gui_write_private(const char *path, const char *text);	/* 0600 */
const char *gui_date(long when);	/* static: the date as the person reads it, "-" for none */

/* a few fields asked in a window of their own: done when it closes (ok: the default button) */
typedef struct Form Form;
typedef void FormDone(Form *f, Bool ok, void *data);
Form *form_new(const char *title, const char *message);
WMTextField *form_text(Form *f, const char *label, const char *value, Bool secure);
WMPopUpButton *form_choice(Form *f, const char *label, const char *const *items, int selected);
WMButton *form_check(Form *f, const char *label, Bool on);
void form_show(Form *f, const char *okText, FormDone *done, void *data);
char *form_value(WMTextField *t);	/* new string */

/* a request to the broker, its answer in the main loop (answer NULL: why) */
typedef void BrokerDone(WMPropList *answer, const char *why, void *data);
void broker_call(WMPropList *request, BrokerDone *done, void *data);

/* --- the system's programs (tools.c) ------------------------------------------------------- */

typedef void ToolDone(int status, const char *output, void *data);
/* argv[0] found in PATH; input written on its input; passphrases: what its askpass is given in turn
 * (NULL ended; the person asked for more); False when it could not start */
Bool tool_run(const char *const *argv, const char *input, const char *const *passphrases, ToolDone *done,
	      void *data);
char *tool_why(const char *output);	/* the line that says what went wrong (new) */
/* a conversation: argv run with its answers on its input (--command-fd 0) and its questions on 3
 * (--status-fd 3): asked gets each (kind GET_LINE, GET_BOOL or GET_HIDDEN; keyword what is asked) and
 * answers with tool_reply, at once or later (NULL: cancelled). NULL when it could not start. */
typedef struct ToolTalk ToolTalk;
typedef void ToolAsked(ToolTalk *t, const char *kind, const char *keyword, void *data);
ToolTalk *tool_talk(const char *const *argv, ToolAsked *asked, ToolDone *done, void *data);
void tool_reply(ToolTalk *t, const char *text);
int tool_askpass(int argc, char **argv);	/* wmkeys as OpenSSH's askpass */
void tool_set_self(const char *argv0);

/* the command line (cli.c): its exit status, -1 when the arguments are not a command */
int cli_main(int argc, char **argv);
void core_limit_restore(void);	/* the limit of core files as wmkeys was given it (main.c) */

/* --- a project's variables, their values in the keyring (project.c) ------------------------------- */

/* what wmkeys knows of a project (its own file: nothing is written in the project) */
typedef struct Project Project;
Project *project_find(const char *folder, const char *env);	/* the one the folder is in; a new one when none */
void project_free(Project *p);
const char *project_root(Project *p);
Bool project_known(Project *p);
char *project_name(Project *p);	/* in the keyring: its name, "name/environment" (new) */
/* the folders wmkeys knows the project by, its name as the keyring has it (no environment): an array (new) */
WMPropList *project_folders(const char *name);
/* the folders of a project forgotten by wmkeys (its own file of the projects; the folders themselves untouched) */
Bool project_forget(const char *name, char **why);
/* the folders of the projects wmkeys knows under a folder (itself one, or not), in their order: an array (new) */
WMPropList *project_under(const char *folder);
/* the files of variables of a folder, as they are named (.env, .env.local, .env.test...), sorted (new) */
WMArray *project_env_files(const char *folder);
void project_set_name(Project *p, const char *name);
WMPropList *project_files(Project *p);	/* its files' names, from its folder (new) */
void project_set_files(Project *p, WMPropList *files);
char *project_file_path(Project *p, const char *file);	/* new */
char *project_file_name(Project *p, const char *path);	/* a path given, as the project names it (new) */
Bool project_is_secret(Project *p, const char *name);
void project_add_secret(Project *p, const char *pattern);
void project_keep_secret(Project *p, const char *name);
Bool project_save(Project *p, char **why);	/* why: new */

/* a file of variables, only read */
typedef struct EnvFile EnvFile;
EnvFile *env_read(const char *path, char **why);	/* NULL: why (new) said */
void env_free(EnvFile *f);
WMPropList *env_secrets(EnvFile *f, Project *p);	/* name -> value: the secrets with a value of their own (new) */
WMPropList *env_plain(EnvFile *f, Project *p);	/* the other values (new) */
/* every variable of the file, in its order, empty or naming others as written (an example file's too) */
int env_count(EnvFile *f);
const char *env_name(EnvFile *f, int i);
const char *env_value(EnvFile *f, int i);

#endif
